// SPDX-License-Identifier: GPL-3.0-or-later
// vsysd: the one privileged service. Everything a normal user may ask the system to do goes through here, one packet
// per request, and is checked against who is asking (SO_PEERCRED). Requests and answers are lists of NUL-terminated
// words.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include "tzif.h"
#include "vx.h"

static char msg[4096];
static int live;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static char *slurp(const char *p, char *b, size_t n) {
    int f = open(p, O_RDONLY);
    ssize_t r = f < 0 ? -1 : read(f, b, n - 1);
    if (f >= 0) close(f);
    if (r < 0) return NULL;
    b[r] = 0;
    return b;
}

static int spit(const char *p, const char *s, int mode) {  // replaces the file atomically
    char t[256];
    snprintf(t, sizeof(t), "%s.new", p);
    int f = open(t, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (f < 0) return -1;
    size_t n = strlen(s);
    int ok = write(f, s, n) == (ssize_t)n && fsync(f) == 0;
    close(f);
    if (chmod(t, mode) || !ok || rename(t, p)) {
        unlink(t);
        return -1;
    }
    return 0;
}

static int spit_to(const char *p, const char *s) {  // into a file of the kernel
    int f = open(p, O_WRONLY | O_CLOEXEC), r = f < 0 ? -1 : write(f, s, strlen(s));
    if (f >= 0) close(f);
    if (r < 0) snprintf(msg, sizeof(msg), "%s", strerror(errno));
    return r < 0 ? -1 : 0;
}

// ---- accounts -----------------------------------------------------------------------------------
static int name_ok(const char *n) {
    size_t l = strlen(n);
    if (l < 1 || l > 31 || !islower((u8)n[0])) return 0;
    for (; *n; n++)
        if (!islower((u8)*n) && !isdigit((u8)*n) && *n != '-' && *n != '_') return 0;
    return 1;
}

static int text_ok(const char *n) {
    if (strlen(n) > 63) return 0;
    for (; *n; n++)
        if (*n == ':' || (u8)*n < 32) return 0;
    return 1;
}

struct user {
    char name[32], full[64], home[64];
    int uid;
};

static int user_get(int uid, const char *name, struct user *u) {
    char b[16384], *s;
    if (!slurp("/etc/passwd", b, sizeof(b))) return -1;
    for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
        char *f[7] = { 0 };
        int n = 0;
        while (n < 7 && (f[n] = strsep(&l, ":"))) n++;
        if (n < 7 || (name ? strcmp(f[0], name) : atoi(f[2]) != uid)) continue;
        snprintf(u->name, 32, "%s", f[0]);
        u->uid = atoi(f[2]);
        snprintf(u->full, 64, "%s", f[4]);
        snprintf(u->home, 64, "%s", f[5]);
        return 0;
    }
    return -1;
}

static int in_admin(const char *name) {
    char b[8192], *s;
    if (!strcmp(name, "root")) return 1;
    if (!slurp("/etc/group", b, sizeof(b))) return 0;
    for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s))
        if (!strncmp(l, "admin:", 6)) {
            char *m = strrchr(l, ':') + 1, *t;
            while ((t = strsep(&m, ",")))
                if (!strcmp(t, name)) return 1;
        }
    return 0;
}

static int hash_field(const char *name, char *out, size_t n) {
    char b[8192], *s;
    size_t k = strlen(name);
    if (!slurp("/etc/shadow", b, sizeof(b))) return -1;
    for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s))
        if (!strncmp(l, name, k) && l[k] == ':') {
            snprintf(out, n, "%.*s", (int)strcspn(l + k + 1, ":"), l + k + 1);
            return 0;
        }
    return -1;
}

static void hex(char *o, const u8 *p, int n) {
    for (int i = 0; i < n; i++) sprintf(o + i * 2, "%02x", p[i]);
}

static int make_hash(const char *pw, char *out) {  // "$vx$salt$hash", or empty for no password
    u8 salt[16], h[32];
    char a[33], b[65];
    if (!*pw) {
        *out = 0;
        return 0;
    }
    if (getrandom(salt, 16, 0) != 16 || vx_kdf(pw, strlen(pw), salt, h)) return -1;
    hex(a, salt, 16);
    hex(b, h, 32);
    sprintf(out, "$vx$%s$%s", a, b);
    return 0;
}

static int check_password(const char *name, const char *pw) {  // 1 correct, 0 wrong
    char h[160];
    u8 salt[16], out[32];
    char b[65];
    unsigned v;
    if (hash_field(name, h, sizeof(h)) || *h == '!' || *h == '*') return 0;
    if (!*h) return 1;
    if (strncmp(h, "$vx$", 4) || strlen(h) != 4 + 32 + 1 + 64 || strlen(pw) > 255) return 0;
    for (int i = 0; i < 16; i++) {
        sscanf(h + 4 + i * 2, "%2x", &v);
        salt[i] = v;
    }
    if (vx_kdf(pw, strlen(pw), salt, out)) return 0;
    // constant time
    hex(b, out, 32);
    u8 d = 0;
    for (int i = 0; i < 64; i++) d |= b[i] ^ h[37 + i];
    return d == 0;
}

// replaces, appends or (line NULL) removes "name:..."
static int edit_lines(const char *path, const char *name, const char *line, int mode) {
    static char b[32768], o[33800];
    size_t k = strlen(name), n = 0;
    int done = 0;
    if (!slurp(path, b, sizeof(b))) *b = 0;
    for (char *l = b; *l;) {
        size_t e = strcspn(l, "\n");
        if (!strncmp(l, name, k) && l[k] == ':') {
            if (line) n += sprintf(o + n, "%s\n", line);
            done = 1;
        } else if (e) n += sprintf(o + n, "%.*s\n", (int)e, l);
        l += e + (l[e] == '\n');
    }
    if (!done && line) n += sprintf(o + n, "%s\n", line);
    o[n] = 0;
    int r = spit(path, o, mode);
    memset(b, 0, sizeof(b));
    memset(o, 0, sizeof(o));
    return r;
}

static int set_password(const char *name, const char *pw) {
    char h[160], l[256];
    if (strlen(pw) > 255 || make_hash(pw, h)) return -1;
    snprintf(l, sizeof(l), "%s:%s:::::::", name, h);
    return edit_lines("/etc/shadow", name, l, 0600);
}

static int set_group(const char *group, int gid, const char *name, int on) {
    char b[8192], *s, line[1024] = "", m[900] = "";
    if (!slurp("/etc/group", b, sizeof(b))) *b = 0;
    for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s))
        if (!strncmp(l, group, strlen(group)) && l[strlen(group)] == ':') {
            char *p = strrchr(l, ':') + 1, *t;
            while ((t = strsep(&p, ",")))
                if (*t && strcmp(t, name)) {
                    strcat(m, *m ? "," : "");
                    strcat(m, t);
                }
        }
    if (on) {
        strcat(m, *m ? "," : "");
        strcat(m, name);
    }
    snprintf(line, sizeof(line), "%s:x:%d:%s", group, gid, m);
    return edit_lines("/etc/group", group, line, 0644);
}

static int add_user(const char *name, const char *full, const char *pw, int admin) {
    struct user u;
    char l[256], home[64];
    int uid = 1000;
    if (!name_ok(name) || !text_ok(full) || !user_get(0, name, &u)) return -1;
    while (!user_get(uid, NULL, &u)) uid++;
    snprintf(home, sizeof(home), "/home/%s", name);
    snprintf(l, sizeof(l), "%s:x:%d:%d:%s:%s:/bin/sh", name, uid, uid, full, home);
    if (edit_lines("/etc/passwd", name, l, 0644) || set_password(name, pw)) return -1;
    snprintf(l, sizeof(l), "%s:x:%d:", name, uid);
    edit_lines("/etc/group", name, l, 0644);
    set_group("admin", 10, name, admin);
    set_group("video", 27, name, 1);
    set_group("input", 28, name, 1);
    set_group("audio", 29, name, 1);
    if (mkdir(home, 0700) && errno != EEXIST) return -1;
    chown(home, uid, uid);
    return uid;
}

// ---- network, time, packs, disks ----------------------------------------------------------------
static void write_resolv(void) {
    struct vx_netif n[16];
    int c = vx_netcfg(VX_NET_LIST, n, 16);
    char b[512] = "", old[512];
    int l = 0;
    for (int i = 0; i < c; i++)
        if (n[i].up && n[i].dns && !n[i].loopback) {
            u8 *d = (u8 *)&n[i].dns;
            l += snprintf(b + l, sizeof(b) - l, "nameserver %d.%d.%d.%d\n", d[0], d[1], d[2], d[3]);
        }
    // chosen by the user
    char fixed[256];
    if (slurp("/etc/dns.conf", fixed, sizeof(fixed)) && *fixed) snprintf(b, sizeof(b), "%s", fixed);
    if (!slurp("/etc/resolv.conf", old, sizeof(old)) || strcmp(old, b)) spit("/etc/resolv.conf", b, 0644);
}

static void net_restore(void) {  // "name dhcp" or "name ip mask gateway dns" per line, and the firewall
    char b[2048], *s;
    struct vx_firewall fw = { .enabled = 1 };
    if (slurp("/etc/network.conf", b, sizeof(b)))
        for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
            struct vx_netset n = { .up = 1 };
            char ip[20], m[20], g[20], d[20];
            if (sscanf(l, "%15s %19s %19s %19s %19s", n.name, ip, m, g, d) == 5) {
                inet_pton(AF_INET, ip, &n.ip);
                inet_pton(AF_INET, m, &n.mask);
                inet_pton(AF_INET, g, &n.gateway);
                inet_pton(AF_INET, d, &n.dns);
                vx_netcfg(VX_NET_SET, &n, 0);
            }
        }
    if (slurp("/etc/firewall.conf", b, sizeof(b))) {
        char *p = b;
        fw.enabled = strtoul(p, &p, 10);
        while (fw.nports < 32) {
            char *e;
            long v = strtol(p, &e, 10);
            if (e == p) break;
            fw.ports[fw.nports++] = v;
            p = e;
        }
        vx_netcfg(VX_NET_FW_SET, &fw, 0);
    }
}

static int mounted(const char *at) {
    char b[8192], k[96];
    snprintf(k, sizeof(k), " %s ", at);
    return slurp("/proc/mounts", b, sizeof(b)) && strstr(b, k);
}

// The programs of the language pack look for their settings in /etc. What VectraOS has no file of its own for gets a
// link into the pack; links to something that is gone (another version, a removed pack) are taken away.
static void link_etc(const char *sub) {
    char from[300], to[600], at[600];
    struct dirent *e;
    struct stat s;
    snprintf(from, sizeof(from), "/etc%s", sub);
    DIR *d = opendir(from);
    while (d && (e = readdir(d))) {
        snprintf(at, sizeof(at), "%s/%s", from, e->d_name);
        if (*e->d_name == '.' || lstat(at, &s)) continue;
        if (S_ISDIR(s.st_mode) && !*sub) link_etc(at + 4);  // for example /etc/ssl
        ssize_t n = readlink(at, to, sizeof(to) - 1);
        to[n > 0 ? n : 0] = 0;
        if (!strncmp(to, "/packs/lang/", 12) && access(to, F_OK)) unlink(at);
    }
    if (d) closedir(d);
    snprintf(from, sizeof(from), "/packs/lang/etc%s", sub);
    d = opendir(from);
    while (d && (e = readdir(d))) {
        if (*e->d_name == '.') continue;
        snprintf(to, sizeof(to), "%s/%s", from, e->d_name);
        snprintf(at, sizeof(at), "/etc%s/%s", sub, e->d_name);
        symlink(to, at);  // a file of the system stays
    }
    if (d) closedir(d);
}

static int run(char *const av[]);

static int same_id(void) {  // the data on the disk belongs to this version of the system
    char a[64], b[64];
    return slurp("/system/share/extra.id", a, sizeof(a)) && slurp("/packs/extra.img.id", b, sizeof(b)) && !strcmp(a, b);
}

// The language pack and the data of apps: on the installed disk, or on the live medium
static void find_packs(void) {
    static const struct {
        const char *img, *at, *ready;
    } K[] = { { "langs.img", "/packs/lang", "/run/langs-ready" }, { "extra.img", "/packs/extra", "/run/extra-ready" } };
    struct vx_blkinfo b[64];
    char p[128], q[160];
    int missing = 0;
    for (int k = 0; k < 2; k++) {
        if (mounted(K[k].at)) {
            if (!access(K[k].ready, F_OK)) continue;
        } else {
            static int asked;
            if (k && !live && !same_id() && !asked++)
                run((char *[]){ "vinstall", "--extra", NULL });  // after an update it is on the start partition
            snprintf(q, sizeof(q), "/packs/%s", K[k].img);
            if (mount(q, K[k].at, "vecfs", MS_RDONLY | MS_NOSUID | MS_NODEV, NULL)) {
                missing |= 1 << k;
                continue;
            }
        }
        if (!k) link_etc("");
        close(open(K[k].ready, O_CREAT | O_WRONLY, 0644));
    }
    static char seen[1024];
    char have[1024] = "";
    int n = vx_blklist(b, 64);
    if (!live || !missing) return;  // never from a stick somebody plugs in: programs in it would run as the user
    for (int i = 0; i < n; i++) {
        size_t l = strlen(have);
        snprintf(have + l, sizeof(have) - l, "%s ", b[i].name);
    }
    if (!strcmp(have, seen)) return;  // only something was mounted: our own attempts below would lead here again
    strcpy(seen, have);
    for (int i = 0; i < n && missing; i++)
        if (!strcmp(b[i].fstype, "iso9660") || !strcmp(b[i].fstype, "vfat")) {
            if (*b[i].mountpoint) snprintf(p, sizeof(p), "%s", b[i].mountpoint);
            else {
                snprintf(p, sizeof(p), "/run/medium");
                mkdir(p, 0755);
                snprintf(q, sizeof(q), "/dev/%s", b[i].name);
                if (mount(q, p, b[i].fstype, MS_RDONLY, NULL)) continue;
            }
            int used = 0;
            for (int k = 0; k < 2; k++) {
                snprintf(q, sizeof(q), "%s/packs/%s", p, K[k].img);
                if (!(missing & 1 << k) || access(q, R_OK) ||
                    mount(q, K[k].at, "vecfs", MS_RDONLY | MS_NOSUID | MS_NODEV, NULL))
                    continue;
                missing &= ~(1 << k);
                used = 1;
                if (!k) link_etc("");
                close(open(K[k].ready, O_CREAT | O_WRONLY, 0644));
            }
            if (!used && !*b[i].mountpoint) umount(p);
        }
}

static const struct vx_blkinfo *disk(const char *name) {
    static struct vx_blkinfo b[64];
    int n = vx_blklist(b, 64);
    if (!strncmp(name, "/dev/", 5)) name += 5;
    for (int i = 0; i < n; i++)
        if (!strcmp(b[i].name, name)) return &b[i];
    return NULL;
}

static int mount_disk(const char *name, int uid) {
    const struct vx_blkinfo *b = disk(name);
    char src[48], dir[64], label[24], o[32];
    if (!b) {
        strcpy(msg, "no such disk");
        return -1;
    }
    if (*b->mountpoint) {
        snprintf(msg, sizeof(msg), "%s", b->mountpoint);
        return 0;
    }
    if (!strcmp(b->fstype, "veccrypt")) {
        strcpy(msg, "this disk is encrypted, unlock it with its passphrase");
        return -1;
    }
    if (!*b->fstype) {
        strcpy(msg, "this disk has no file system VectraOS can read");
        return -1;
    }
    int k = 0;
    for (const char *p = b->label; *p && k < 23; p++) label[k++] = isalnum((u8)*p) || *p == '-' || *p == '_' ? *p : '-';
    label[k] = 0;
    snprintf(dir, sizeof(dir), "/run/media/%s", *label ? label : b->name);
    if (mounted(dir)) snprintf(dir, sizeof(dir), "/run/media/%s", b->name);
    mkdir(dir, 0755);
    snprintf(src, sizeof(src), "/dev/%s", b->name);
    snprintf(o, sizeof(o), "uid=%d", uid);
    if (mount(src, dir, b->fstype, MS_NOSUID | MS_NODEV, o) &&
        mount(src, dir, b->fstype, MS_RDONLY | MS_NOSUID | MS_NODEV, o)) {
        snprintf(msg, sizeof(msg), "cannot open the disk: %s", strerror(errno));
        rmdir(dir);
        return -1;
    }
    // a new VecFS drive belongs to the one who opens it first
    struct stat s;
    DIR *d;
    int n = 0;
    if (!strcmp(b->fstype, "vecfs") && !stat(dir, &s) && !s.st_uid && (d = opendir(dir))) {
        while (readdir(d)) n++;
        closedir(d);
        if (n <= 2) chown(dir, uid, uid);
    }
    snprintf(msg, sizeof(msg), "%s", dir);
    return 0;
}

static struct vx_blkinfo all[128];
static int nall;

// where the device, or something on it, is open; NULL when it is free
static const char *used(const char *name, int depth) {
    if (!depth) nall = MAX(0, vx_blklist(all, 128));
    for (int i = 0; i < nall && depth < 5; i++) {
        if (!strcmp(all[i].name, name) && *all[i].mountpoint) return all[i].mountpoint;
        if (!strcmp(all[i].parent, name)) {
            const char *u = used(all[i].name, depth + 1);
            if (u) return u;
            if (!all[i].is_part) return "unlocked";
        }
    }
    return NULL;
}

static const struct vx_blkinfo *free_disk(const char *name, int write) {
    const struct vx_blkinfo *b = disk(name);
    const char *u;
    if (!b || !strcmp(b->name, "system")) {
        strcpy(msg, "no such disk");
        return NULL;
    }
    if (write && b->readonly) {
        strcpy(msg, "this disk is write-protected");
        return NULL;
    }
    if ((u = used(b->name, 0))) {
        snprintf(msg, sizeof(msg),
            !strcmp(u, "/") || !strcmp(u, "/run/medium") ? "VectraOS runs from this disk"
                                                         : "the disk is in use, eject it first");
        return NULL;
    }
    return b;
}

static int open_as(int uid, const char *path, int flags) {  // with the rights of the one who asks
    if (setgroups(0, NULL) || setegid(uid) || seteuid(uid)) {
        seteuid(0);
        setegid(0);
        return -1;
    }
    int f = open(path, flags | O_CLOEXEC), e = errno;
    if (seteuid(0) || setegid(0)) _exit(1);
    errno = e;
    return f;
}

static pid_t job_pid;

// vdisk or vinstall works in the background and reports to /run/disks.log; leave: is unmounted afterwards
static int job(char *const av[], int in, const char *leave) {
    if (job_pid && waitpid(job_pid, NULL, WNOHANG) == 0) {
        strcpy(msg, "another disk is being worked on, wait until it is finished");
        return -1;
    }
    int l = open("/run/disks.log", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (l < 0) return -1;
    if (!(job_pid = fork())) {
        setpgid(0, 0);
        signal(SIGTERM, SIG_IGN);
        int st = 0;
        pid_t p = fork();
        if (!p) {
            char x[40];
            snprintf(x, sizeof(x), "/system/bin/%s", av[0]);
            signal(SIGTERM, SIG_DFL);
            if (in < 0) in = open("/dev/null", O_RDONLY);
            dup2(in, 0);
            dup2(l, 1);
            dup2(l, 2);
            execv(x, av);
            _exit(127);
        }
        if (in >= 0) close(in);
        while (waitpid(p, &st, 0) < 0 && errno == EINTR);
        if (leave) umount(leave);
        if (WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM)
            dprintf(l, "ERROR Stopped. The disk is not finished and has to be erased before it can be used\n");
        else if (!WIFEXITED(st) || (WEXITSTATUS(st) != 0 && WEXITSTATUS(st) != 1 && WEXITSTATUS(st) != 4))
            dprintf(l, "ERROR The program that works on disks stopped unexpectedly\n");
        _exit(0);
    }
    setpgid(job_pid, job_pid);
    close(l);
    return 0;
}

// A start medium with the language pack: an open, checked file (or -1) and the name of the drive. Links on the medium
// are not followed.
static int pack_source(const char **at, char *name, size_t max) {
    struct vx_blkinfo b[64];
    int n = vx_blklist(b, 64);
    struct stat r, s;
    char p[160], m[72];
    *at = NULL;
    for (int i = 0; i < n; i++) {
        if ((strcmp(b[i].fstype, "iso9660") && strcmp(b[i].fstype, "vfat")) || !strcmp(b[i].name, "system")) continue;
        int own = !*b[i].mountpoint;
        const char *dir = own ? "/run/medium" : b[i].mountpoint;
        if (own) {
            mkdir(dir, 0755);
            snprintf(p, sizeof(p), "/dev/%s", b[i].name);
            if (mount(p, dir, b[i].fstype, MS_RDONLY | MS_NOSUID | MS_NODEV, NULL)) continue;
        }
        snprintf(p, sizeof(p), "%s/packs/langs.img", dir);
        int f = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (f >= 0 && !stat(dir, &r) && !fstat(f, &s) && S_ISREG(s.st_mode) && r.st_dev == s.st_dev &&
            pread(f, m, 72, 0) == 72 && !memcmp(m, "VECFS01", 8) && !strncmp(m + 40, "langs", 32)) {
            const struct vx_blkinfo *k = &b[i];
            for (int j = 0; j < n; j++)
                if (!strcmp(b[j].name, k->parent)) k = &b[j];
            snprintf(name, max, "%s", *k->model ? k->model : *b[i].label ? b[i].label : b[i].name);
            if (own) *at = "/run/medium";
            return f;
        }
        if (f >= 0) close(f);
        if (own) umount(dir);
    }
    return -1;
}

// a pipe that holds the passphrase
static int secret(const char *s) {
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return -1;
    dprintf(p[1], "%s\n", s);
    close(p[1]);
    return p[0];
}

static int is_loop(const char *n) { return !strncmp(n, "loop", 4); }

// after unmounting: forgets the key of an encrypted drive and lets go of a disk image
static void close_below(struct vx_blkinfo b) {
    if (*b.parent && !b.is_part) vx_cryptlock(b.name);
    const struct vx_blkinfo *p;
    char top[32];
    snprintf(top, sizeof(top), "%s", b.name);
    while ((p = disk(top)) && *p->parent) snprintf(top, sizeof(top), "%s", p->parent);
    if (!p && *b.parent) {
        snprintf(top, sizeof(top), "%s", b.parent);
        while ((p = disk(top)) && *p->parent) snprintf(top, sizeof(top), "%s", p->parent);
    }
    if (is_loop(top) && !used(top, 0)) vx_loop(1, atoi(top + 4), 0);
}

static int run(char *const av[]) {
    int st;
    pid_t p = fork();
    if (!p) {
        int n = open("/dev/null", O_RDWR);
        dup2(n, 0);
        execv(av[0], av);
        _exit(127);
    }
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// ---- requests -----------------------------------------------------------------------------------
static struct {
    int uid;
    double until, block;
    int fails;
} grants[16];

static void *grant(int uid) {
    int k = 0;
    for (int i = 0; i < 16; i++) {
        if (grants[i].uid == uid) return &grants[i];
        if (grants[i].until < grants[k].until) k = i;
    }
    memset(&grants[k], 0, sizeof(grants[k]));
    grants[k].uid = uid;
    return &grants[k];
}

static int login(const char *name, const char *pw, int uid) {  // slows down guessing
    __typeof__(&grants[0]) g = grant(uid);
    if (now() < g->block) {
        snprintf(msg, sizeof(msg), "too many attempts, wait %d seconds", (int)(g->block - now()) + 1);
        return -1;
    }
    if (check_password(name, pw)) {
        g->fails = 0;
        return 0;
    }
    if (++g->fails >= 5) g->block = now() + MIN(5 << MIN(g->fails - 5, 6), 300);
    strcpy(msg, "wrong password");
    return -1;
}

// The caller may administer the system if it is root, the live user, or an administrator who entered the password in
// the last five minutes.
static int allowed(int uid, const char *me) {
    return uid == 0 || (live && uid == 1000) || (in_admin(me) && ((__typeof__(&grants[0]))grant(uid))->until > now());
}

static const char *const forbidden = "administrator password needed";

static int handle(char **w, int n, int uid) {
    struct user me;
    const char *c = w[0];
    *msg = 0;
#define IS(name, args) (!strcmp(c, name) && n >= (args) + 1)
#define NEED_ADMIN()                  \
    do {                              \
        if (!allowed(uid, me.name)) { \
            strcpy(msg, forbidden);   \
            return -1;                \
        }                             \
    } while (0)
    if (user_get(uid, NULL, &me)) {
        strcpy(msg, "unknown user");
        return -1;
    }
    if (IS("whoami", 0)) {
        snprintf(msg, sizeof(msg), "%s\n%s\n%s\n%d", me.name, me.full, me.home, uid == 0 || in_admin(me.name));
        return 0;
    }
    // the login screen and su run as root; su tells who is trying
    if (IS("login", 2)) return uid ? (strcpy(msg, "not allowed"), -1) : login(w[1], w[2], n > 3 ? atoi(w[3]) : 0);
    if (IS("verify", 1)) return login(me.name, w[1], uid);
    if (IS("authorize", 1)) {
        if (!in_admin(me.name)) {
            strcpy(msg, "this account is not an administrator");
            return -1;
        }
        if (login(me.name, w[1], uid)) return -1;
        ((__typeof__(&grants[0]))grant(uid))->until = now() + 300;
        return 0;
    }
    if (IS("authorized", 0)) return allowed(uid, me.name) ? 0 : -1;
    if (IS("password", 2)) {
        char h[160];
        if (!hash_field(me.name, h, sizeof(h)) && *h && login(me.name, w[1], uid)) return -1;
        if (set_password(me.name, w[2])) {
            strcpy(msg, "cannot save the password");
            return -1;
        }
        return 0;
    }
    if (IS("fullname", 1)) {
        char l[256];
        if (!text_ok(w[1])) return -1;
        snprintf(l, sizeof(l), "%s:x:%d:%d:%s:%s:/bin/sh", me.name, me.uid, me.uid, w[1], me.home);
        return edit_lines("/etc/passwd", me.name, l, 0644);
    }
    if (IS("poweroff", 0) || IS("reboot", 0)) {
        kill(1, *c == 'r' ? SIGINT : SIGTERM);
        return 0;
    }
    if (IS("freecache", 0)) return spit_to("/proc/sys/vm/drop_caches", "1");
    if (IS("cleanlogs", 0)) {  // old messages of the system
        NEED_ADMIN();
        DIR *d = opendir("/var/log");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            int f = *e->d_name == '.' ? -1 : openat(dirfd(d), e->d_name, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
            struct stat s;
            if (f >= 0 && !fstat(f, &s) && S_ISREG(s.st_mode)) ftruncate(f, 0);
            if (f >= 0) close(f);
        }
        if (d) closedir(d);
        return 0;
    }
    if (IS("mount", 1)) {
        const struct vx_blkinfo *b = disk(w[1]);
        if (b && !b->removable && !is_loop(b->name) && !live) NEED_ADMIN();
        return mount_disk(w[1], uid);
    }
    if (IS("unlock", 2)) {  // unlock DEV PASSPHRASE: opens an encrypted drive
        const struct vx_blkinfo *b = disk(w[1]);
        char map[40];
        if (!b || strcmp(b->fstype, "veccrypt")) {
            strcpy(msg, "this drive is not encrypted");
            return -1;
        }
        if (!b->removable && !live) NEED_ADMIN();
        snprintf(map, sizeof(map), "open-%s", b->name);
        if (disk(map)) return mount_disk(map, uid);
        if (vx_cryptunlock(b->name, w[2], strlen(w[2]), map)) {
            snprintf(msg, sizeof(msg), "%s", errno == ENOKEY ? "This passphrase is not right." : strerror(errno));
            return -1;
        }
        if (mount_disk(map, uid)) {
            vx_cryptlock(map);
            return -1;
        }
        return 0;
    }
    if (IS("attach", 1)) {  // attach FILE: opens a disk image, read only
        int f = open_as(uid, w[1], O_RDONLY);
        if (f < 0) {
            snprintf(msg, sizeof(msg), "%s", strerror(errno));
            return -1;
        }
        int k = vx_loop(0, f, 1);
        close(f);
        if (k < 0) {
            strcpy(msg, "This is not a disk image.");
            return -1;
        }
        char top[16];
        snprintf(top, sizeof(top), "loop%d", k);
        nall = MAX(0, vx_blklist(all, 128));
        static struct vx_blkinfo l[128];
        int m = nall;
        memcpy(l, all, sizeof(l));
        for (int i = 0; i < m; i++)
            if (!strcmp(l[i].name, top) || !strcmp(l[i].parent, top))
                if (*l[i].fstype && strcmp(l[i].fstype, "veccrypt") && !mount_disk(l[i].name, uid)) return 0;
        vx_loop(1, k, 0);
        strcpy(msg, "There is nothing in this image that VectraOS can read.");
        return -1;
    }
    if (IS("unmount", 1)) {
        const struct vx_blkinfo *b = disk(w[1]);
        if (!b || strncmp(b->mountpoint, "/run/media/", 11)) {
            strcpy(msg, "not a mounted removable disk");
            return -1;
        }
        char at[64];
        snprintf(at, sizeof(at), "%s", b->mountpoint);
        sync();
        if (umount(at)) {
            snprintf(msg, sizeof(msg), "%s",
                errno == EBUSY ? "a program is still using files on this disk" : strerror(errno));
            return -1;
        }
        struct vx_blkinfo was = *b;
        rmdir(at);
        close_below(was);
        return 0;
    }
    if (IS("network", 2)) {  // network NAME dhcp | NAME off | NAME ip mask gateway dns
        NEED_ADMIN();
        struct vx_netset s = { .up = strcmp(w[2], "off") != 0, .dhcp = !strcmp(w[2], "dhcp") };
        char l[160];
        snprintf(s.name, 16, "%s", w[1]);
        if (s.up && !s.dhcp &&
            (n < 6 || inet_pton(AF_INET, w[2], &s.ip) != 1 || inet_pton(AF_INET, w[3], &s.mask) != 1 ||
                inet_pton(AF_INET, w[4], &s.gateway) != 1 || inet_pton(AF_INET, w[5], &s.dns) != 1)) {
            strcpy(msg, "one of the addresses is not valid");
            return -1;
        }
        if (vx_netcfg(VX_NET_SET, &s, 0) < 0) {
            snprintf(msg, sizeof(msg), "%s", strerror(errno));
            return -1;
        }
        char b[2048], o[2300] = "", *sv;
        if (slurp("/etc/network.conf", b, sizeof(b)))
            for (char *x = strtok_r(b, "\n", &sv); x; x = strtok_r(NULL, "\n", &sv))
                if (strncmp(x, w[1], strlen(w[1])) || x[strlen(w[1])] != ' ') {
                    strcat(o, x);
                    strcat(o, "\n");
                }
        if (s.up && !s.dhcp) {
            snprintf(l, sizeof(l), "%s %s %s %s %s\n", w[1], w[2], w[3], w[4], w[5]);
            strcat(o, l);
        }
        spit("/etc/network.conf", o, 0644);
        write_resolv();
        return 0;
    }
    if (IS("dns", 1)) {
        NEED_ADMIN();
        char b[256] = "", *p = w[1], *t;
        while ((t = strsep(&p, ", "))) {
            struct in_addr a;
            if (*t && inet_pton(AF_INET, t, &a) == 1)
                snprintf(b + strlen(b), sizeof(b) - strlen(b), "nameserver %s\n", t);
            else if (*t) {
                strcpy(msg, "not a valid address");
                return -1;
            }
        }
        spit("/etc/dns.conf", b, 0644);
        write_resolv();
        return 0;
    }
    if (IS("firewall", 1)) {  // firewall 0|1 [port ...]
        NEED_ADMIN();
        struct vx_firewall fw = { .enabled = atoi(w[1]) != 0 };
        char b[300];
        int l = sprintf(b, "%u", fw.enabled);
        for (int i = 2; i < n && fw.nports < 32; i++) {
            int p = atoi(w[i]);
            if (p > 0 && p < 65536) {
                fw.ports[fw.nports++] = p;
                l += sprintf(b + l, " %d", p);
            }
        }
        if (vx_netcfg(VX_NET_FW_SET, &fw, 0) < 0) return -1;
        return spit("/etc/firewall.conf", b, 0644);
    }
    if (IS("time", 1)) {
        NEED_ADMIN();
        struct timeval tv = { .tv_sec = atoll(w[1]) };
        if (tv.tv_sec < 1600000000 || settimeofday(&tv, NULL)) {
            strcpy(msg, "cannot set the clock");
            return -1;
        }
        return 0;
    }
    if (IS("timezone", 1)) {
        NEED_ADMIN();
        unsigned char z[512];
        int k = tzif_make(w[1], z, sizeof(z));
        if (k < 0) {
            strcpy(msg, "not a time zone rule");
            return -1;
        }
        char b[128];
        snprintf(b, sizeof(b), "%s\n", w[1]);
        int f = open("/etc/localtime.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f < 0 || write(f, z, k) != k) {
            if (f >= 0) close(f);
            return -1;
        }
        close(f);
        return rename("/etc/localtime.new", "/etc/localtime") || spit("/etc/timezone", b, 0644) ? -1 : 0;
    }
    if (IS("hostname", 1)) {
        NEED_ADMIN();
        if (!name_ok(w[1])) {
            strcpy(msg, "use small letters, digits and dashes");
            return -1;
        }
        char b[72];
        snprintf(b, sizeof(b), "%s\n", w[1]);
        sethostname(w[1], strlen(w[1]));
        return spit("/etc/hostname", b, 0644);
    }
    if (IS("adduser", 4)) {
        NEED_ADMIN();
        if (add_user(w[1], w[2], w[3], atoi(w[4])) < 0) {
            strcpy(msg, "this name is taken or contains characters that are not allowed");
            return -1;
        }
        return 0;
    }
    if (IS("deluser", 1)) {
        NEED_ADMIN();
        struct user u;
        if (user_get(0, w[1], &u) || u.uid < 1000 || u.uid == uid) {
            strcpy(msg, "this account cannot be removed");
            return -1;
        }
        edit_lines("/etc/passwd", w[1], NULL, 0644);
        edit_lines("/etc/shadow", w[1], NULL, 0600);
        edit_lines("/etc/group", w[1], NULL, 0644);
        // the files in /home stay
        set_group("admin", 10, w[1], 0);
        set_group("video", 27, w[1], 0);
        set_group("input", 28, w[1], 0);
        set_group("audio", 29, w[1], 0);
        return 0;
    }
    if (IS("autologin", 1)) {
        NEED_ADMIN();
        return spit("/etc/autologin", atoi(w[1]) ? me.name : "", 0644);
    }
    // look of the login screen
    if (IS("greeter", 1)) {
        NEED_ADMIN();
        return strlen(w[1]) > 2000 ? -1 : spit("/etc/aura-greeter.conf", w[1], 0644);
    }
    if (IS("disk-format", 3)) {  // disk-format DEV vecfs|vfat LABEL [PASSPHRASE]
        NEED_ADMIN();
        const struct vx_blkinfo *b = free_disk(w[1], 1);
        if (!b) return -1;
        char *pw = n > 4 ? w[4] : "";
        int in = *pw ? secret(pw) : -1;
        int r = *pw ? job((char *[]){ "vdisk", "-p", "format", w[1], w[2], w[3], NULL }, in, NULL)
                    : job((char *[]){ "vdisk", "format", w[1], w[2], w[3], NULL }, -1, NULL);
        if (in >= 0) close(in);
        return r;
    }
    if (IS("disk-add", 5)) {  // disk-add DISK START SIZE vecfs|vfat LABEL [PASSPHRASE]
        NEED_ADMIN();
        if (!free_disk(w[1], 1)) return -1;
        char *pw = n > 6 ? w[6] : "";
        int in = *pw ? secret(pw) : -1;
        int r = *pw ? job((char *[]){ "vdisk", "-p", "add", w[1], w[2], w[3], w[4], w[5], NULL }, in, NULL)
                    : job((char *[]){ "vdisk", "add", w[1], w[2], w[3], w[4], w[5], NULL }, -1, NULL);
        if (in >= 0) close(in);
        return r;
    }
    // disk-delete DISK NUMBER
    if (IS("disk-delete", 2)) {
        NEED_ADMIN();
        return free_disk(w[1], 1) ? job((char *[]){ "vdisk", "delete", w[1], w[2], NULL }, -1, NULL) : -1;
    }
    // disk-check DEV REPAIR
    if (IS("disk-check", 2)) {
        NEED_ADMIN();
        return free_disk(w[1], atoi(w[2])) ? atoi(w[2])
                ? job((char *[]){ "vdisk", "check", "-r", w[1], NULL }, -1, NULL)
                : job((char *[]){ "vdisk", "check", w[1], NULL }, -1, NULL)
                                           : -1;
    }
    if (IS("disk-write", 2)) {  // disk-write DISK FILE: the file becomes the contents of the disk
        NEED_ADMIN();
        if (!free_disk(w[1], 1)) return -1;
        int f = open_as(uid, w[2], O_RDONLY);
        if (f < 0) {
            snprintf(msg, sizeof(msg), "%s", strerror(errno));
            return -1;
        }
        int r = job((char *[]){ "vdisk", "write", w[1], "-", NULL }, f, NULL);
        close(f);
        return r;
    }
    if (IS("disk-stop", 0)) {
        NEED_ADMIN();
        if (job_pid && waitpid(job_pid, NULL, WNOHANG) == 0) kill(-job_pid, SIGTERM);
        return 0;
    }
    if (IS("cryptchange", 3)) {
        NEED_ADMIN();
        if (vx_cryptchpass(w[1], w[2], w[3])) {
            strcpy(msg, errno == ENOKEY ? "wrong passphrase" : strerror(errno));
            return -1;
        }
        return 0;
    }
    if (IS("bootconf", 2)) {  // bootconf KEY VALUE: splash style or resolution in the boot configuration
        NEED_ADMIN();
        if (strcmp(w[1], "splash") && strcmp(w[1], "resolution") && strcmp(w[1], "keymap")) return -1;
        for (char *p = w[2]; *p; p++)
            if (!isalnum((u8)*p) && *p != '-') return -1;
        return run((char *[]){ "/system/bin/vinstall", "--bootconf", w[1], w[2], NULL })
            ? (strcpy(msg, live ? "available after installing VectraOS" : "the boot partition cannot be changed"), -1)
            : 0;
    }
    if (IS("install", 1)) {  // progress is written to /run/install.log
        NEED_ADMIN();
        static pid_t last;
        if (last && waitpid(last, NULL, WNOHANG) == 0) {
            strcpy(msg, "an installation is already running");
            return -1;
        }
        int f = open("/run/install.conf", O_WRONLY | O_CREAT | O_TRUNC, 0600),
            l = open("/run/install.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        write(f, w[1], strlen(w[1]));
        close(f);
        if (!(last = fork())) {
            dup2(l, 1);
            dup2(l, 2);
            int st = 0;
            pid_t p = fork();
            if (!p) {
                execl("/system/bin/vinstall", "vinstall", "--run", "/run/install.conf", NULL);
                _exit(127);
            }
            while (waitpid(p, &st, 0) < 0 && errno == EINTR);
            if (!WIFEXITED(st) || WEXITSTATUS(st) > 1)
                dprintf(1, "ERROR The installation program stopped unexpectedly\n");
            _exit(0);
        }
        close(l);
        return 0;
    }
    if (IS("remount-packs", 0)) {
        find_packs();
        return 0;
    }
    // where the languages are: disk, medium or none; the size on the disk; a medium with them, and the size there
    if (IS("packs", 0)) {
        struct stat s;
        int have = !stat("/packs/langs.img", &s);
        if (live || have) {
            snprintf(msg, sizeof(msg), "%s\n%lld",
                have                         ? "disk"
                    : mounted("/packs/lang") ? "medium"
                                             : "none",
                have ? (long long)s.st_size : 0ll);
            return 0;
        }
        const char *at;
        char from[96] = "";
        long long z = 0;
        if (!job_pid || waitpid(job_pid, NULL, WNOHANG)) {
            int f = pack_source(&at, from, sizeof(from));
            if (f >= 0) {
                fstat(f, &s);
                z = s.st_size;
                close(f);
                if (at) umount(at);
            }
        }
        snprintf(msg, sizeof(msg), "none\n0\n%s\n%lld", from, z);
        return 0;
    }
    if (IS("packs-install", 0)) {  // copies the languages from a start medium to the disk
        NEED_ADMIN();
        if (live) {
            strcpy(msg, "available after installing VectraOS");
            return -1;
        }
        if (job_pid && waitpid(job_pid, NULL, WNOHANG) == 0) {
            strcpy(msg, "a disk is being worked on, wait until it is finished");
            return -1;
        }
        const char *at;
        char from[96];
        int f = pack_source(&at, from, sizeof(from));
        if (f < 0) {
            strcpy(msg, "no start medium with the languages was found");
            return -1;
        }
        int r = job((char *[]){ "vinstall", "--packs", NULL }, f, at);
        close(f);
        return r;
    }
    if (IS("packs-remove", 0)) {
        NEED_ADMIN();
        struct stat s;
        if (live || stat("/packs/langs.img", &s)) {
            strcpy(msg, "the languages are not on this disk");
            return -1;
        }
        if (mounted("/packs/lang") && umount("/packs/lang")) {
            strcpy(msg, errno == EBUSY ? "a program of these languages is still running" : strerror(errno));
            return -1;
        }
        unlink("/run/langs-ready");
        link_etc("");
        if (unlink("/packs/langs.img")) {
            snprintf(msg, sizeof(msg), "%s", strerror(errno));
            return -1;
        }
        sync();
        return 0;
    }
    strcpy(msg, "unknown request");
    return -1;
}

// vsysd --setup DIR: creates the first account of a new installation in DIR (name, full name, password, admin on
// separate lines of standard input)
static int setup(const char *root) {
    static char b[1024];
    size_t k = 0;
    ssize_t n;
    char *w[4], *p = b;
    if (getuid() || chroot(root) || chdir("/")) {
        perror(root);
        return 1;
    }
    umask(022);
    while (k < sizeof(b) - 1 && (n = read(0, b + k, sizeof(b) - 1 - k)) > 0) k += n;
    for (int i = 0; i < 4; i++)
        if (!(w[i] = strsep(&p, "\n"))) return 1;
    if (spit("/etc/passwd", "root:x:0:0:root:/root:/bin/sh\n", 0644) ||
        spit("/etc/group", "root:x:0:\nadmin:x:10:\nvideo:x:27:\ninput:x:28:\naudio:x:29:\n", 0644) ||
        spit("/etc/shadow", "root:!:::::::\n", 0600)) {
        perror("/etc");
        return 1;
    }
    int r = add_user(w[0], w[1], w[2], atoi(w[3])) < 0;
    explicit_bzero(b, sizeof(b));
    return r;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--setup")) return setup(argv[2]);
    signal(SIGPIPE, SIG_IGN);
    umask(022);
    live = !access("/run/live", F_OK);
    int hp = open("/dev/hotplug", O_RDONLY | O_CLOEXEC), s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/run/sys.sock" };
    unlink(a.sun_path);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) || listen(s, 32)) {
        perror("vsysd");
        return 1;
    }
    chmod(a.sun_path, 0666);
    struct vx_hotplug h;
    read(hp, &h, sizeof(h));  // before looking around: a stick that appears meanwhile must wake the loop below
    net_restore();
    write_resolv();
    find_packs();
    for (;;) {
        struct pollfd p[2] = { { s, POLLIN, 0 }, { hp, POLLIN, 0 } };
        poll(p, 2, -1);
        if (p[1].revents) {
            read(hp, &h, sizeof(h));
            write_resolv();
            find_packs();
        }
        if (!(p[0].revents & POLLIN)) continue;
        int c = accept4(s, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0) continue;
        struct ucred u;
        socklen_t ul = sizeof(u);
        static char b[8192], out[4200];
        char *w[40];
        int n = 0;
        struct pollfd q = { c, POLLIN, 0 };
        if (!getsockopt(c, SOL_SOCKET, SO_PEERCRED, &u, &ul) && poll(&q, 1, 2000) > 0) {
            ssize_t r = recv(c, b, sizeof(b) - 1, 0);
            if (r > 0) {
                b[r] = 0;
                for (char *x = b; x < b + r && n < 40; x += strlen(x) + 1) w[n++] = x;
                int e = n ? handle(w, n, u.uid) : -1, l = sprintf(out, "%s", e ? "error" : "ok") + 1;
                l += snprintf(out + l, sizeof(out) - l, "%s", msg);
                send(c, out, l, MSG_NOSIGNAL);
            }
            memset(b, 0, sizeof(b));
        }
        close(c);
    }
}
