// SPDX-License-Identifier: GPL-3.0-or-later
// init: the first program. Finds the root file system, sets up the directory tree and keeps the services running.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include "tzif.h"
#include "vx.h"

static char cmdline[1024];
static volatile sig_atomic_t stop;  // 0, or the reboot(2) command
static void on_sig(int s) { stop = s == SIGINT || s == SIGHUP ? RB_AUTOBOOT : RB_POWER_OFF; }

static const char *opt(const char *key, char *buf, size_t n) {  // "key=value" from the kernel command line
    size_t k = strlen(key);
    for (char *p = cmdline; *p;) {
        size_t l = strcspn(p, " \n");
        if (l >= k && !strncmp(p, key, k) && (p[k] == '=' || l == k)) {
            size_t v = l > k ? l - k - 1 : 0;
            snprintf(buf, n, "%.*s", (int)v, p + k + 1);
            return buf;
        }
        p += l;
        p += strspn(p, " \n");
    }
    return NULL;
}

static pid_t run(char *const argv[]) {
    pid_t p = fork();
    if (!p) {
        setsid();
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        execv(argv[0], argv);
        fprintf(stderr, "init: cannot start %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    return p;
}

static int run_wait(char *const argv[]) {
    int st = 0;
    pid_t p = run(argv);
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

static void put(const char *path, const char *text) {
    int f = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (f >= 0) {
        write(f, text, strlen(text));
        close(f);
    }
}

static void link_to(const char *target, const char *path) {
    char b[256];
    ssize_t n = readlink(path, b, 255);
    if (n >= 0) {
        b[n] = 0;
        if (!strcmp(b, target)) return;
        unlink(path);
    }
    symlink(target, path);
}

// USB disks take a few seconds to appear: wait before asking for the passphrase
static void wait_part(const char *id) {
    static struct vx_blkinfo b[64];
    char u[40];
    if (strncmp(id, "PARTUUID=", 9)) return;
    for (int t = 0; t < 200; t++, usleep(100000))
        for (int i = 0, n = vx_blklist(b, 64); i < n; i++) {
            vx_guid_str(b[i].part_guid, u);
            if (b[i].is_part && !strcasecmp(u, id + 9)) return;
        }
}

static int mount_root(const char *root) {
    char dev[128], crypt[128];
    mkdir("/newroot", 0755);
    if (opt("crypt", crypt, sizeof(crypt))) {  // the unlock screen asks for the passphrase and maps the device
        wait_part(crypt);
        for (int i = 0; i < 3 && access("/dev/cryptroot", F_OK); i++)
            run_wait((char *[]){ "/system/bin/aura", "--unlock", crypt, NULL });
        root = "/dev/cryptroot";
    }
    snprintf(dev, sizeof(dev), "%s", root);
    for (int i = 0; i < 300; i++) {  // USB disks take a few seconds to appear
        if (!mount(dev, "/newroot", "vecfs", 0, NULL)) goto ok;
        if (errno != ENODEV && errno != ENOENT && errno != ENOTBLK) {
            printf("init: cannot mount %s: %s\n", dev, strerror(errno));
            return -1;
        }
        usleep(100000);
    }
    printf("init: %s did not appear\n", dev);
    return -1;

ok:
    static const char *const move[] = { "dev", "proc", "sys", "system", "run", "tmp" };
    for (int i = 0; i < LEN(move); i++) {
        char a[32], b[48];
        snprintf(a, 32, "/%s", move[i]);
        snprintf(b, 48, "/newroot/%s", move[i]);
        mkdir(b, 0755);
        if (mount(a, b, NULL, MS_MOVE, NULL)) printf("init: cannot move %s: %s\n", a, strerror(errno));
    }
    chdir("/newroot");
    if (mount("/newroot", "/", NULL, MS_MOVE, NULL)) {
        printf("init: cannot switch to the new root: %s\n", strerror(errno));
        return -1;
    }
    chroot(".");
    chdir("/");
    return 0;
}

static void setup_tree(int live) {
    static const char *const dirs[] = { "/etc", "/home", "/root", "/var", "/var/log", "/var/lib", "/mnt", "/packs",
        "/packs/lang", "/packs/extra", "/run/media", "/run/user", "/etc/ssl", "/etc/ssl/certs" };
    umask(022);
    for (int i = 0; i < LEN(dirs); i++) mkdir(dirs[i], 0755);
    chmod("/root", 0700);
    mkdir("/var/tmp", 01777);
    chmod("/var/tmp", 01777);
    link_to("/system/bin", "/bin");
    link_to("/system/bin", "/sbin");
    link_to("/packs/lang/usr", "/usr");
    link_to("/packs/lang/lib", "/lib");
    link_to("/system/share/ca.pem", "/etc/ssl/certs/ca-certificates.crt");
    link_to("/system/share/ca.pem", "/etc/ssl/cert.pem");
    put("/etc/hostname", live ? "vectra-live\n" : "vectra\n");
    put("/etc/hosts", "127.0.0.1 localhost\n");
    put("/etc/passwd",
        live ? "root:x:0:0:root:/root:/bin/sh\nlive:x:1000:1000:Live user:/home/live:/bin/sh\n"
             : "root:x:0:0:root:/root:/bin/sh\n");
    put("/etc/group",
        live ? "root:x:0:\nadmin:x:10:live\nvideo:x:27:live\ninput:x:28:live\naudio:x:29:live\nlive:x:1000:\n"
             : "root:x:0:\nadmin:x:10:\nvideo:x:27:\ninput:x:28:\naudio:x:29:\n");
    // the live user has no password
    if (access("/etc/shadow", F_OK)) {
        put("/etc/shadow", live ? "root:!:::::::\nlive::::::::\n" : "root:!:::::::\n");
        chmod("/etc/shadow", 0600);
    }
    put("/etc/shells", "/bin/sh\n/bin/vsh\n");
    put("/etc/nsswitch.conf", "hosts: files dns\n");
    put("/etc/profile", "# PATH and the places for your own programs are set at the login\nexport LANG=C.UTF-8\n");
    put("/etc/os-release",
        "NAME=\"VectraOS\"\nID=vectra\nPRETTY_NAME=\"VectraOS " VECTRA_VERSION "\"\nVERSION_ID=" VECTRA_VERSION "\n");
    if (live) {
        mkdir("/home/live", 0700);
        chown("/home/live", 1000, 1000);
    }
    chmod("/dev/fb0", 0660);
    chown("/dev/fb0", 0, 27);
    chown("/dev/input/events", 0, 28);
    chmod("/dev/input/events", 0660);
    char h[65] = "";
    int f = open("/etc/hostname", O_RDONLY);
    if (f >= 0) {
        ssize_t n = read(f, h, 64);
        close(f);
        if (n > 0) {
            h[strcspn(h, "\n")] = 0;
            sethostname(h, strlen(h));
        }
    }
    char z[128] = "";
    f = open("/etc/timezone", O_RDONLY);
    if (f >= 0) {
        ssize_t n = read(f, z, 127);
        z[n > 0 ? n : 0] = 0;
        z[strcspn(z, "\n")] = 0;
        close(f);
    } else put("/etc/timezone", "UTC0\n");
    if (access("/etc/localtime", F_OK)) {
        unsigned char b[512];
        int n = tzif_make(*z ? z : "UTC0", b, sizeof(b));
        if (n > 0 && (f = open("/etc/localtime", O_WRONLY | O_CREAT | O_EXCL, 0644)) >= 0) {
            write(f, b, n);
            close(f);
        }
    }
}

struct service {
    const char *name;
    char *argv[5];
    pid_t pid;
    int fails;
    time_t started;
};

static struct service services[4];
static int nsvc;

static void add(const char *name, char *a, char *b) {
    struct service *s = &services[nsvc++];
    *s = (struct service){ .name = name, .argv = { a, b } };
}

static time_t up(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}

static void start(struct service *s) {
    s->started = up();
    s->pid = run(s->argv);
}

int main(void) {
    int c = open("/dev/console", O_RDWR);
    if (c >= 0) {
        dup2(c, 0);
        dup2(c, 1);
        dup2(c, 2);
        if (c > 2) close(c);
    }
    if (getpid() != 1) {
        puts("init is started by the kernel");
        return 1;
    }
    int f = open("/proc/cmdline", O_RDONLY);
    if (f >= 0) {
        read(f, cmdline, sizeof(cmdline) - 1);
        close(f);
    }
    struct sigaction sa = { .sa_handler = on_sig };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    setenv("PATH", "/bin:/usr/bin:/usr/lib/jvm/default/bin", 1);
    setenv("LANG", "C.UTF-8", 1);
    setenv("HOME", "/root", 1);
    setenv("TERM", "linux", 1);
    char v[128];
    int live = !opt("root", v, sizeof(v)) && !opt("crypt", v, sizeof(v)), rescue = 0;
    if (!live && mount_root(opt("root", v, sizeof(v)) ? v : "")) {
        puts("init: starting the live system instead, your files are untouched");
        live = 1;
    }
    setup_tree(live);
    close(open(live ? "/run/live" : "/run/installed", O_CREAT | O_WRONLY, 0644));
    add("vsysd", "/system/bin/vsysd", NULL);
    if (!opt("noacpi", v, sizeof(v))) add("vacpi", "/system/bin/vacpi", NULL);
    if (opt("shell", v, sizeof(v))) rescue = 1;
    else add("aura", "/system/bin/aura", NULL);
    if (rescue || opt("console", v, sizeof(v))) add("shell", "/system/bin/login-shell", NULL);
    for (int i = 0; i < nsvc; i++) start(&services[i]);
    while (!stop) {
        int st;
        pid_t p = waitpid(-1, &st, 0);
        for (int i = 0; p > 0 && i < nsvc; i++) {
            struct service *s = &services[i];
            if (s->pid != p) continue;
            if (WIFEXITED(st) && !WEXITSTATUS(st) && !strcmp(s->name, "vacpi")) {  // nothing to look after here
                s->pid = 0;
                break;
            }
            if (WIFSIGNALED(st)) printf("init: %s was killed by signal %d\n", s->name, WTERMSIG(st));
            if (up() - s->started > 10) s->fails = 0;
            if (++s->fails > 5) {  // a crash loop: leave the user with a shell instead of a flickering screen
                printf("init: %s keeps failing, giving up\n", s->name);
                if (!strcmp(s->name, "aura")) {
                    s->argv[0] = "/system/bin/login-shell";
                    s->name = "shell";
                    s->fails = 0;
                    start(s);
                } else s->pid = 0;
            } else {
                if (s->fails > 1) usleep(300000);
                start(s);
            }
        }
    }
    signal(SIGTERM, SIG_IGN);
    signal(SIGINT, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    kill(-1, SIGTERM);
    kill(-1, SIGCONT);
    for (int i = 0; i < 25; i++) {
        while (waitpid(-1, NULL, WNOHANG) > 0);
        if (waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD) break;
        usleep(100000);
    }
    kill(-1, SIGKILL);
    while (waitpid(-1, NULL, WNOHANG) > 0);
    sync();
    reboot(stop);
    return 1;
}
