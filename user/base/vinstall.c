// SPDX-License-Identifier: GPL-3.0-or-later
// vinstall: puts VectraOS on a disk. The graphical installer collects the answers, vsysd starts this program as root.
//
//   vinstall --run FILE             install as described in FILE ("key=value" lines, see struct conf); progress goes to
//   standard output:
//                                   "P 0.42 text", at the end "DONE" or "ERROR text"
//   vinstall --bootconf KEY VALUE   changes splash, resolution or keymap (for the passphrase) in the boot configuration
//   of the installed system vinstall --mkfat DEVICE LABEL   makes a FAT file system vinstall --packs < FILE puts the
//   language pack on the disk of the installed system
//
// Disk layout: GPT; 1 BIOS boot partition (second stage of Limine), 2 EFI system partition (FAT32: both boot loaders,
// kernel, system image), 3 root file system (VecFS), in a VecCrypt container when encryption was chosen.
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include "mkfat.h"
#include "tzif.h"
#include "vx.h"
#include "../../third_party/limine/limine-bios-hdd.h"

static struct conf {
    char disk[64], pass[256], user[32], full[64], password[256], host[64], tz[96], splash[24];
    int autologin, langs, update;
    char settings[8192];
} C;

static float base, span = 1;
static char target[] = "/run/target", esp[] = "/run/esp";
static char unfinished[200];  // a new file next to the old one, which goes away when something fails

static void step(float at, const char *what) {
    printf("P %.3f %s\n", base + at * span, what);
    fflush(stdout);
}

__attribute__((noreturn, format(printf, 1, 2))) static void fail(const char *f, ...) {
    char b[400];
    int e = errno;
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof(b), f, a);
    va_end(a);
    printf("ERROR %s%s%s\n", b, e ? ": " : "", e ? strerror(e) : "");
    fflush(stdout);
    if (*unfinished) unlink(unfinished);
    umount("/run/target/boot");
    umount(target);
    umount(esp);
    exit(1);
}

static u32 crc32(const u8 *p, size_t n) {
    u32 c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return ~c;
}

static const struct vx_blkinfo *disks(int *n) {
    static struct vx_blkinfo b[128];
    *n = vx_blklist(b, 128);
    if (*n < 0) *n = 0;
    return b;
}

static const char *dev_path(const char *name) {
    static char p[48];
    snprintf(p, sizeof(p), "/dev/%s", name);
    return p;
}

static int run(char *const av[]) {
    int st;
    pid_t p = fork();
    if (!p) {
        int z = open("/dev/null", O_RDWR);
        dup2(z, 0);
        dup2(z, 1);
        execv(av[0], av);
        _exit(127);
    }
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// ---- FAT ----------------------------------------------------------------------------------------
static int mkfat(const char *dev, const char *label) {
    const char *nm = !strncmp(dev, "/dev/", 5) ? dev + 5 : dev;
    int n;
    const struct vx_blkinfo *b = disks(&n), *d = NULL;
    for (int i = 0; i < n; i++)
        if (!strcmp(b[i].name, nm)) d = &b[i];
    if (!d) {
        errno = ENODEV;
        return -1;
    }
    int f = open(dev_path(d->name), O_RDWR);
    if (f < 0) return -1;
    int r = fat_make(f, 0, d->sectors, d->sector_size ? d->sector_size : 512, d->start_lba, label);
    close(f);
    return r;
}

// ---- partitions ---------------------------------------------------------------------------------
static const u8 T_BIOS[16] = { 0x48, 0x61, 0x68, 0x21, 0x49, 0x64, 0x6F, 0x6E, 0x74, 0x4E, 0x65, 0x65, 0x64, 0x45, 0x46,
    0x49 },
                T_ESP[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9,
                    0x3B },
                T_ROOT[16] = "VectraOS root 1";

static void uuid(u8 *g) {
    if (getrandom(g, 16, 0) != 16) fail("No random numbers");
    g[7] = (g[7] & 15) | 0x40;
    g[8] = (g[8] & 0x3F) | 0x80;
}

static void entry(u8 *e, const u8 *type, u64 a, u64 z, const char *name) {
    memcpy(e, type, 16);
    uuid(e + 16);
    put64(e + 32, a);
    put64(e + 40, z);
    for (int i = 0; name[i]; i++) e[56 + i * 2] = name[i];
}

static void partition(const struct vx_blkinfo *d, char out[3][40], char *root_uuid) {
    u32 ss = d->sector_size ? d->sector_size : 512;
    u64 total = d->sectors, mb = MIB / ss, last = total - 1;
    int f = open(dev_path(d->name), O_RDWR);
    if (f < 0) fail("The disk cannot be opened");
    u32 tab = 16384 / ss;
    u64 esp_mb = ss == 4096 ? 300 : 128;
    u64 b0 = 2 + tab, b1 = mb - 1, e0 = mb, e1 = e0 + esp_mb * mb - 1, r0 = e1 + 1,
        r1 = ((last - tab - 1) / mb) * mb - 1;
    if (zero(f, 0, MIB) || zero(f, (total - mb) * ss, MIB) || zero(f, e0 * ss, MIB) || zero(f, r0 * ss, 2 * MIB))
        fail("The disk cannot be written");
    static u8 T[16384], H[4096];
    memset(T, 0, sizeof(T));
    entry(T, T_BIOS, b0, b1, "VectraOS BIOS start");
    entry(T + 128, T_ESP, e0, e1, "VectraOS boot");
    entry(T + 256, T_ROOT, r0, r1, "VectraOS");
    vx_guid_str(T + 256 + 16, root_uuid);
    u8 disk_id[16];
    uuid(disk_id);
    for (int k = 1; k >= 0; k--) {
        memset(H, 0, sizeof(H));
        memcpy(H, "EFI PART", 8);
        put32(H + 8, 0x10000);
        put32(H + 12, 92);
        put64(H + 24, k ? last : 1);
        put64(H + 32, k ? 1 : last);
        put64(H + 40, 2 + tab);
        put64(H + 48, last - tab - 1);
        memcpy(H + 56, disk_id, 16);
        put64(H + 72, k ? last - tab : 2);
        put32(H + 80, 128);
        put32(H + 84, 128);
        put32(H + 88, crc32(T, sizeof(T)));
        put32(H + 16, crc32(H, 92));
        if (write_at(f, T, sizeof(T), (k ? last - tab : 2) * ss) || write_at(f, H, ss, (k ? last : 1) * ss))
            fail("The partition table cannot be written");
    }
    u8 M[4096] = { 0 };
    memcpy(M, binary_limine_hdd_bin_data, 512);
    memset(M + 218, 0, 6);
    memset(M + 440, 0, 70);
    size_t st = sizeof(binary_limine_hdd_bin_data) - 512;
    if (st > (b1 - b0 + 1) * ss) fail("The boot loader does not fit");
    static u8 pad[MIB];
    memset(pad, 0, sizeof(pad));
    memcpy(pad, binary_limine_hdd_bin_data + 512, st);
    if (write_at(f, pad, (st + ss - 1) / ss * ss, b0 * ss)) fail("The boot loader cannot be written");
    put64(M + 0x1A4, b0 * ss);
    u8 *p = M + 446;
    p[0] = 0x80;
    p[1] = 0;
    p[2] = 2;
    p[4] = 0xEE;
    p[5] = p[6] = p[7] = 0xFF;
    put32(p + 8, 1);
    put32(p + 12, MIN(last, 0xFFFFFFFFull));
    M[510] = 0x55;
    M[511] = 0xAA;
    if (write_at(f, M, ss, 0) || fsync(f)) fail("The boot sector cannot be written");
    close(f);
    vx_rescan(d->name);
    const u64 at[3] = { b0, e0, r0 };
    char dn[32];
    snprintf(dn, sizeof(dn), "%s", d->name);
    int have = 0;
    for (int t = 0; t < 100 && have < 3; t++) {
        int n;
        const struct vx_blkinfo *b = disks(&n);
        have = 0;
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < n; i++)
                if (b[i].is_part && !strcmp(b[i].parent, dn) && b[i].start_lba == at[k]) {
                    snprintf(out[k], 40, "/dev/%s", b[i].name);
                    have++;
                }
        if (have < 3) usleep(50000);
    }
    if (have < 3) {
        errno = 0;
        fail("The new partitions did not appear");
    }
}

// ---- files --------------------------------------------------------------------------------------
static u64 copied, to_copy;
static const char *copying;

static void copy(const char *from, const char *to, u64 limit) {
    int i = open(from, O_RDONLY), o = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (i < 0) fail("Cannot read %s", from);
    if (o < 0) fail("Cannot write %s", to);
    static u8 b[MIB];
    ssize_t n;
    u64 done = 0;
    double last = -1;
    while ((!limit || done < limit) && (n = read(i, b, limit ? MIN((u64)MIB, limit - done) : (u64)MIB)) > 0) {
        for (ssize_t w = 0, k; w < n; w += k)
            if ((k = write(o, b + w, n - w)) <= 0) fail("Cannot write %s", to);
        done += n;
        copied += n;
        double at = to_copy ? (double)copied / to_copy : 0;
        if (at - last > 0.004) {
            step(at, copying);
            last = at;
        }
        if (done % (32 * MIB) < MIB) fdatasync(o);
    }
    if (n < 0) fail("Cannot read %s", from);
    if (fsync(o) || close(o)) fail("Cannot write %s", to);
    close(i);
}

static void spit(const char *dir, const char *name, const char *text, int mode) {
    char p[256];
    snprintf(p, sizeof(p), "%s%s", dir, name);
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC, mode);
    size_t n = strlen(text);
    if (f < 0 || write(f, text, n) != (ssize_t)n || fsync(f)) fail("Cannot write %s", name);
    close(f);
}

static void dirs(const char *root, const char *list) {
    char b[600], *s;
    snprintf(b, sizeof(b), "%s", list);
    for (char *d = strtok_r(b, " ", &s); d; d = strtok_r(NULL, " ", &s)) {
        char p[256];
        snprintf(p, sizeof(p), "%s%s", root, d);
        if (mkdir(p, 0755) && errno != EEXIST) fail("Cannot create %s", d);
    }
}

static u64 fsize(const char *p) {
    struct stat s;
    return stat(p, &s) ? 0 : (u64)s.st_size;
}

static const char *find_pack(const char *name) {
    static char both[2][300];
    char *p = both[*name == 'e'], b[8192];
    snprintf(p, sizeof(both[0]), "/packs/%s", name);
    if (fsize(p)) return p;
    int f = open("/proc/mounts", O_RDONLY);
    ssize_t n = f < 0 ? 0 : read(f, b, sizeof(b) - 1);
    if (f >= 0) close(f);
    b[MAX(n, 0)] = 0;
    char *s;
    for (char *l = strtok_r(b, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
        char dev[80], at[160], t[32];
        if (sscanf(l, "%79s %159s %31s", dev, at, t) == 3 && (!strcmp(t, "iso9660") || !strcmp(t, "vfat"))) {
            snprintf(p, sizeof(both[0]), "%s/packs/%s", at, name);
            if (fsize(p)) return p;
        }
    }
    return NULL;
}

static void bootconf_text(char *o, size_t n, const char *root) {
    char c[300];
    snprintf(c, sizeof(c), "%s splash=%s", root, *C.splash ? C.splash : "aurora");
    snprintf(o, n,
        "# Boot configuration of VectraOS. The Settings app changes splash and resolution.\ntimeout: 1\nquiet: yes\n\n/VectraOS\n    protocol: limine\n    path: boot():/boot/vectra.elf\n    kaslr: yes\n    module_path: boot():/boot/system.img\n    module_string: system\n    cmdline: %s\n\n"
        "/VectraOS, showing messages\n    protocol: limine\n    path: boot():/boot/vectra.elf\n    module_path: boot():/boot/system.img\n    module_string: system\n    cmdline: %s verbose splash=text\n\n/VectraOS, text mode for repairs\n    protocol: limine\n    path: boot():/boot/vectra.elf\n    module_path: boot():/boot/system.img\n    module_string: system\n    cmdline: %s shell verbose splash=text\n\n"
        "/VectraOS without the disk\n    protocol: limine\n    path: boot():/boot/vectra.elf\n    module_path: boot():/boot/system.img\n    module_string: system\n    cmdline: splash=%s\n",
        c, root, root, *C.splash ? C.splash : "aurora");
}

static const char *const F[][2] = { { "/system/boot/BOOTX64.EFI", "/run/esp/EFI/BOOT/BOOTX64.EFI" },
    { "/system/boot/BOOTIA32.EFI", "/run/esp/EFI/BOOT/BOOTIA32.EFI" },
    { "/system/boot/limine-bios.sys", "/run/esp/boot/limine-bios.sys" },
    { "/system/boot/vectra.elf", "/run/esp/boot/vectra.elf" } };

static void copy_new(const char *from, const char *to, u64 limit) {
    snprintf(unfinished, sizeof(unfinished), "%s.new", to);
    copy(from, unfinished, limit);
    if ((unlink(to) && errno != ENOENT) || rename(unfinished, to)) fail("Cannot replace %s", to);
    *unfinished = 0;
}

static u64 system_size(void) {
    int n;
    const struct vx_blkinfo *q = disks(&n);
    for (int i = 0; i < n; i++)
        if (!strcmp(q[i].name, "system")) return q[i].sectors * q[i].sector_size;
    errno = 0;
    fail("The system image was not found");
}

// Replaces kernel, system image, boot loaders and (if on the start medium) the languages of an installed VectraOS.
// Accounts, files and settings stay.
static void update(const struct vx_blkinfo *d) {
    int n;
    const struct vx_blkinfo *b = disks(&n), *e = NULL, *r = NULL;
    for (int i = 0; i < n; i++)
        if (b[i].is_part && !strcmp(b[i].parent, d->name)) {
            if (!memcmp(b[i].type_guid, T_ESP, 16)) e = &b[i];
            if (!memcmp(b[i].type_guid, T_ROOT, 16)) r = &b[i];
        }
    errno = 0;
    if (!e || !r) fail("There is no VectraOS on this disk");
    char dev[64];
    const char *langs = C.langs ? find_pack("langs.img") : NULL;
    u64 sz = system_size(), lz = langs ? fsize(langs) : 0;
    snprintf(dev, sizeof(dev), "/dev/%s", r->name);
    mkdir(esp, 0755);
    mkdir(target, 0755);
    if (langs) {
        if (!strcmp(r->fstype, "veccrypt")) {
            if (vx_cryptunlock(dev, C.pass, strlen(C.pass), "newroot")) fail("The encrypted disk cannot be opened");
            strcpy(dev, "/dev/newroot");
        }
        if (mount(dev, target, "vecfs", 0, NULL)) fail("The file system cannot be opened");
        struct statvfs v;
        u64 room = statvfs(target, &v) ? 0 : (u64)v.f_bavail * v.f_frsize, need = lz + 16 * MIB;
        errno = 0;
        if (room < need)
            fail(
                "The new languages need %d MB more on this disk. Update without them, or remove the old ones first in the Languages app",
                (int)((need - room) / 1000000) + 1);
    }
    if (mount(dev_path(e->name), esp, "vfat", 0, NULL)) fail("The start partition cannot be opened");
    if (!fsize("/run/esp/boot/limine.conf")) {
        errno = 0;
        fail("The start partition is not complete. Install VectraOS again");
    }
    static char more[300];
    const char *data = find_pack("extra.img");
    if (data) snprintf(more, sizeof(more), "%s", data);
    to_copy = sz + lz + fsize(more) + 2 * MIB;
    base = 0.02f;
    span = 0.94f;
    copying = "Copying the system";
    for (int i = 0; i < 4; i++) copy_new(F[i][0], F[i][1], 0);
    if (*more) {  // the disk may be encrypted, so the new system puts it into its place
        copy_new(more, "/run/esp/boot/extra.img", 0);
        strcat(more, ".id");
        copy_new(more, "/run/esp/boot/extra.id", 0);
    }
    copy_new("/dev/system", "/run/esp/boot/system.img", sz);
    if (langs) {
        copying = "Copying the programming languages";
        copy_new(langs, "/run/target/packs/langs.img", 0);
    }
    base = 0;
    span = 1;
    step(0.97, "Writing everything to the disk");
    sync();
    if (langs && umount(target)) fail("The file system cannot be closed");
    if (umount(esp)) fail("The start partition cannot be closed");
    step(1, "Finished");
    puts("DONE");
    fflush(stdout);
}

static void install(void) {
    int n;
    const struct vx_blkinfo *b = disks(&n), *d = NULL;
    struct vx_blkinfo disk;
    errno = 0;
    const char *nm = !strncmp(C.disk, "/dev/", 5) ? C.disk + 5 : C.disk;
    for (int i = 0; i < n; i++)
        if (!strcmp(b[i].name, nm)) d = &b[i];
    if (!d || d->is_part) fail("The disk %s was not found", C.disk);
    if (d->readonly) fail("This disk is write-protected");
    disk = *d;
    u64 size = disk.sectors * disk.sector_size;
    for (int i = 0; i < n; i++)
        if ((!strcmp(b[i].name, nm) || !strcmp(b[i].parent, nm)) && *b[i].mountpoint) {
            if (!strncmp(b[i].mountpoint, "/run/media/", 11) && !umount(b[i].mountpoint)) continue;
            errno = 0;
            fail("This disk is in use (%s)", b[i].mountpoint);
        }
    if (C.update) {
        update(&disk);
        return;
    }
    const char *langs = C.langs ? find_pack("langs.img") : NULL;
    u64 lz = langs ? fsize(langs) : 0;
    if (C.langs && !langs) fail("The language pack was not found on the start medium");
    if (size < lz + 700ull * MIB) fail("The disk is too small");
    if (!*C.user) fail("No user name");
    base = 0;
    span = 1;
    step(0.01, "Dividing the disk");
    char part[3][40], id[40], dev[64];
    partition(&disk, part, id);
    step(0.03, "Preparing the start partition");
    if (mkfat(part[1], "VECTRABOOT")) fail("The start partition cannot be formatted");
    snprintf(dev, sizeof(dev), "%s", part[2]);
    if (*C.pass) {
        step(0.05, "Encrypting the disk");
        if (vx_cryptformat(part[2], C.pass, strlen(C.pass))) fail("The disk cannot be encrypted");
        if (vx_cryptunlock(part[2], C.pass, strlen(C.pass), "newroot")) fail("The encrypted disk cannot be opened");
        strcpy(dev, "/dev/newroot");
    }
    step(0.08, "Creating the file system");
    if (run((char *[]){ "/system/bin/vecfs", "mkfs", "-L", "VectraOS", dev, NULL })) {
        errno = 0;
        fail("The file system cannot be created");
    }
    mkdir(esp, 0755);
    mkdir(target, 0755);
    if (mount(part[1], esp, "vfat", 0, NULL)) fail("The start partition cannot be opened");
    if (mount(dev, target, "vecfs", 0, NULL)) fail("The new file system cannot be opened");
    base = 0.10f;
    span = 0.80f;
    u64 sz = system_size();
    static char more[300];
    const char *data = find_pack("extra.img");
    if (data) snprintf(more, sizeof(more), "%s", data);
    to_copy = sz + lz + fsize(more) + 2 * MIB;
    copying = "Copying the system";
    dirs(esp, "/EFI /EFI/BOOT /boot");
    for (int i = 0; i < 4; i++) copy(F[i][0], F[i][1], 0);
    copy("/dev/system", "/run/esp/boot/system.img", sz);
    char root[200], conf[4096];
    const char *km = strstr(C.settings, "keymap=");
    if (km && km != C.settings && km[-1] != '\n') km = NULL;
    snprintf(root, sizeof(root), *C.pass ? "crypt=PARTUUID=%s keymap=%.*s" : "root=PARTUUID=%s", id,
        km ? (int)strspn(km + 7, "abcdefghijklmnopqrstuvwxyz-") : 2, km ? km + 7 : "us");
    bootconf_text(conf, sizeof(conf), root);
    spit(esp, "/boot/limine.conf", conf, 0644);
    dirs(target, "/dev /proc /sys /system /run /tmp /etc /home /root /var /packs /packs/lang /packs/extra");
    if (*more) {
        copy(more, "/run/target/packs/extra.img", 0);
        strcat(more, ".id");
        copy(more, "/run/target/packs/extra.img.id", 0);
    }
    if (langs) {
        copying = "Copying the programming languages";
        copy(langs, "/run/target/packs/langs.img", 0);
    }
    base = 0;
    span = 1;
    step(0.91, "Creating your account");
    char t[256];
    snprintf(t, sizeof(t), "%s\n", *C.host ? C.host : "vectra");
    spit(target, "/etc/hostname", t, 0644);
    snprintf(t, sizeof(t), "%s\n", *C.tz ? C.tz : "UTC0");
    spit(target, "/etc/timezone", t, 0644);
    u8 z[512];
    int zn = tzif_make(*C.tz ? C.tz : "UTC0", z, sizeof(z));
    int f = open("/run/target/etc/localtime", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f >= 0) {
        if (zn > 0) write(f, z, zn);
        close(f);
    }
    int p[2];
    if (pipe(p)) fail("pipe");
    pid_t c = fork();
    if (!c) {
        dup2(p[0], 0);
        close(p[1]);
        execl("/system/bin/vsysd", "vsysd", "--setup", target, NULL);
        _exit(127);
    }
    close(p[0]);
    dprintf(p[1], "%s\n%s\n%s\n1\n", C.user, *C.full ? C.full : C.user, C.password);
    close(p[1]);
    int st;
    while (waitpid(c, &st, 0) < 0 && errno == EINTR);
    errno = 0;
    if (!WIFEXITED(st) || WEXITSTATUS(st)) fail("The account cannot be created");
    if (C.autologin) {
        snprintf(t, sizeof(t), "%s", C.user);
        spit(target, "/etc/autologin", t, 0644);
    }
    if (*C.settings) {
        char h[128];
        snprintf(h, sizeof(h), "/home/%s/.config", C.user);
        dirs(target, h);
        snprintf(h, sizeof(h), "/home/%s/.config/aura", C.user);
        dirs(target, h);
        snprintf(h, sizeof(h), "/home/%s/.config/aura/settings.conf", C.user);
        spit(target, h, C.settings, 0644);
        char *e[] = { "", "/aura", "/aura/settings.conf" };
        for (int i = 0; i < 3; i++) {
            snprintf(h, sizeof(h), "%s/home/%s/.config%s", target, C.user, e[i]);
            if (chown(h, 1000, 1000)) fail("Cannot set the owner");
        }
        spit(target, "/etc/aura-greeter.conf", C.settings, 0644);
    }
    step(0.94, "Writing everything to the disk");
    sync();
    if (umount(target)) fail("The new file system cannot be closed");
    if (umount(esp)) fail("The start partition cannot be closed");
    step(0.97, "Checking the new system");
    if (run((char *[]){ "/system/bin/vecfs", "check", dev, NULL })) {
        errno = 0;
        fail("The check of the new file system found errors");
    }
    if (mount(part[1], esp, "vfat", MS_RDONLY, NULL)) fail("The start partition cannot be read back");
    int a = open("/dev/system", O_RDONLY), e = open("/run/esp/boot/system.img", O_RDONLY);
    static u8 x[MIB], y[MIB];
    for (u64 o = 0; o < sz; o += MIB) {
        ssize_t k = pread(a, x, MIN((u64)MIB, sz - o), o);
        if (k <= 0 || pread(e, y, k, o) != k || memcmp(x, y, k)) {
            errno = 0;
            fail("The copied system is damaged. The disk may be faulty");
        }
    }
    close(a);
    close(e);
    umount(esp);
    step(1, "Finished");
    puts("DONE");
    fflush(stdout);
}

// ---- boot configuration of the running system ---------------------------------------------------
static bool own_esp(
    char *t, size_t max) {  // mounts the start partition this system came from; T gets its configuration
    char cl[1024] = "", *id;
    int f = open("/proc/cmdline", O_RDONLY);
    if (f >= 0) {
        ssize_t k = read(f, cl, sizeof(cl) - 1);
        cl[MAX(k, 0)] = 0;
        close(f);
    }
    id = strstr(cl, "PARTUUID=");
    if (!id) return false;
    id[strcspn(id, " \n")] = 0;
    int n;
    const struct vx_blkinfo *b = disks(&n);
    mkdir(esp, 0755);
    for (int i = 0; i < n; i++) {
        if (memcmp(b[i].type_guid, T_ESP, 16)) continue;
        char dev[48];
        snprintf(dev, sizeof(dev), "/dev/%s", b[i].name);
        if (mount(dev, esp, "vfat", 0, NULL)) continue;
        f = open("/run/esp/boot/limine.conf", O_RDONLY);
        ssize_t k = f < 0 ? 0 : read(f, t, max - 1);
        if (f >= 0) close(f);
        t[MAX(k, 0)] = 0;
        if (strstr(t, id)) return true;
        umount(esp);
    }
    return false;
}

static int bootconf(const char *key, const char *val) {
    static char t[16384], o[20000];
    int f;
    if (own_esp(t, sizeof(t))) {
        size_t w = 0;
        char *s;
        for (char *l = t, *e; l && *l; l = e) {
            e = strchr(l, '\n');
            if (e) *e++ = 0;
            s = l + strspn(l, " ");
            if (!strcmp(key, "resolution") && !strncmp(s, "resolution:", 11)) continue;
            char k[24];
            snprintf(k, sizeof(k), "%s=", key);
            char *sp = strstr(s, k);
            if (strcmp(key, "resolution") && !strncmp(s, "cmdline:", 8) && sp &&
                (!strcmp(key, "keymap") || !strstr(s, "verbose"))) {
                sp += strlen(k);
                w += snprintf(o + w, sizeof(o) - w, "%.*s%s%s\n", (int)(sp - l), l, val, sp + strcspn(sp, " "));
            } else w += snprintf(o + w, sizeof(o) - w, "%s\n", l);
            if (!strcmp(key, "resolution") && !strncmp(s, "protocol:", 9))
                w += snprintf(o + w, sizeof(o) - w, "    resolution: %s\n", val);
            if (w >= sizeof(o) - 400) break;
        }
        f = open("/run/esp/boot/limine.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int r = f < 0 || write(f, o, w) != (ssize_t)w || fsync(f);
        if (f >= 0) close(f);
        if (!r) {
            unlink("/run/esp/boot/limine.conf");
            r = rename("/run/esp/boot/limine.new", "/run/esp/boot/limine.conf");
        }
        sync();
        umount(esp);
        return r != 0;
    }
    return 1;
}

static int extra(void) {  // an update puts the data of the apps next to the system image; here it moves to its place
    static char t[16384];
    if (!own_esp(t, sizeof(t))) return 1;
    int r = 1;
    if (fsize("/run/esp/boot/extra.img") && fsize("/run/esp/boot/extra.id")) {
        umount("/packs/extra");
        unlink("/packs/extra.img.id");
        copy_new("/run/esp/boot/extra.img", "/packs/extra.img", 0);
        copy_new("/run/esp/boot/extra.id", "/packs/extra.img.id", 0);
        r = 0;
    }
    umount(esp);
    return r;
}

#define PACK "/packs/langs.img"

static void packs_stop(int sig) {
    unlink(PACK ".new");
    static const char m[] = "ERROR Stopped\n";
    write(1, m, sizeof(m) - 1);
    _exit(1);
}

// nothing half finished stays; after the end there is no such file any more
static void packs_undo(void) { unlink(PACK ".new"); }

static void packs(void) {
    struct stat s;
    struct statvfs v;
    if (fstat(0, &s) || !S_ISREG(s.st_mode)) fail("The language pack cannot be read");
    signal(SIGTERM, packs_stop);
    packs_undo();
    atexit(packs_undo);
    if (!statvfs("/packs", &v) && (u64)v.f_bavail * v.f_frsize < s.st_size + 64 * MIB) {
        errno = 0;
        fail("There is not enough space on the disk, %d MB are needed", (int)((s.st_size + 64 * MIB) / 1000000));
    }
    to_copy = s.st_size;
    span = 0.98f;
    copying = "Copying the programming languages";
    copy("/dev/stdin", PACK ".new", 0);
    if (copied != (u64)s.st_size) {
        errno = 0;
        fail("The language pack could not be read completely");
    }
    if (rename(PACK ".new", PACK)) fail("Cannot save the language pack");
    sync();
    span = 1;
    step(1, "Finished");
    puts("DONE The languages are installed");
    fflush(stdout);
}

static void set(char *k, char *v) {
#define S(n)                                 \
    if (!strcmp(k, #n)) {                    \
        snprintf(C.n, sizeof(C.n), "%s", v); \
        return;                              \
    }
    S(disk);
    S(pass);
    S(user);
    S(full);
    S(password);
    S(host);
    S(tz);
    S(splash);
#undef S
    if (!strcmp(k, "autologin")) C.autologin = atoi(v);
    else if (!strcmp(k, "langs")) C.langs = atoi(v);
    else if (!strcmp(k, "update")) C.update = atoi(v);
    else if (!strcmp(k, "set")) {
        size_t n = strlen(C.settings);
        snprintf(C.settings + n, sizeof(C.settings) - n, "%s\n", v);
    }
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--mkfat")) {
        if (mkfat(argv[2], argv[3])) {
            perror(argv[2]);
            return 1;
        }
        vx_rescan(argv[2]);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "--bootconf")) return bootconf(argv[2], argv[3]);
    if (argc == 2 && !strcmp(argv[1], "--extra") && !getuid()) {
        umask(022);
        return extra();
    }
    if (argc == 2 && !strcmp(argv[1], "--packs") && !getuid()) {
        umask(022);
        packs();
        return 0;
    }
    if (argc != 3 || strcmp(argv[1], "--run")) {
        fprintf(
            stderr, "usage: vinstall --run FILE | --bootconf splash|resolution|keymap VALUE | --mkfat DEVICE LABEL\n");
        return 2;
    }
    if (getuid()) {
        fprintf(stderr, "vinstall: only the administrator can install\n");
        return 1;
    }
    static char t[20000];
    int f = open(argv[2], O_RDONLY);
    ssize_t n = f < 0 ? -1 : read(f, t, sizeof(t) - 1);
    if (n < 0) fail("Cannot read %s", argv[2]);
    close(f);
    unlink(argv[2]);
    t[n] = 0;
    char *s;
    for (char *l = strtok_r(t, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
        char *e = strchr(l, '=');
        if (e) {
            *e = 0;
            set(l, e + 1);
        }
    }
    explicit_bzero(t, sizeof(t));
    umask(022);
    install();
    explicit_bzero(&C, sizeof(C));
    return 0;
}
