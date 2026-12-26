// SPDX-License-Identifier: GPL-3.0-or-later
// vdisk: partitions, file systems and disk images. vsysd starts it for the Disks app; an administrator can also use it
// by hand.
//
//   vdisk list [DISK]                                   partitions and the free space between them
//   vdisk table DISK gpt|mbr                            a new, empty partition table
//   vdisk add DISK START SIZE vecfs|vfat|none LABEL     a new partition; START and SIZE in bytes; START 0: where it
//   fits, both 0: the largest free space vdisk delete DISK NUMBER vdisk format DEVICE vecfs|vfat LABEL                a
//   partition, or a whole disk, which gets a table with one partition vdisk write DISK IMAGE copies a disk image to a
//   disk and reads it back ("-": standard input) vdisk check [-r] DEVICE                             looks for damage;
//   -r repairs VecFS
//
// With -p in front, "add" and "format" encrypt; the passphrase is the first line of standard input. While it works it
// prints "P 0.42 text", at the end "DONE text" or "ERROR text"; lines with "T " in front belong to a report. DISK may
// be a file with a disk image.
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "mkfat.h"
#include "vx.h"

#ifndef VECFS_TOOL
#define VECFS_TOOL "/system/bin/vecfs"
#endif

// n and start in sectors
struct drive {
    int fd;
    char name[64], parent[32];
    bool file, part;
    u32 ss;
    u64 n, start;
};

struct slot {
    int no;
    u64 a, n;
    u8 type[16], mbr;
    char name[37];
};

// lo..hi: sectors for partitions
static struct {
    bool gpt, mbr;
    int np;
    struct slot p[128];
    u8 raw[16384], id[16], first[4096];
    u64 lo, hi;
} T;

static const u8 T_DATA[17] = "VectraOS data 1",
                T_BASIC[16] = { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26,
                    0x99, 0xC7 };
enum { TAB = 16384 };
static char pass[256];

static void step(double at, const char *what) {
    printf("P %.4f %s\n", at, what);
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
    exit(1);
}

#define FAIL(...)          \
    do {                   \
        errno = 0;         \
        fail(__VA_ARGS__); \
    } while (0)
static u32 get32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u32 get16(const u8 *p) { return p[0] | p[1] << 8; }
static u64 get64(const u8 *p) { return get32(p) | (u64)get32(p + 4) << 32; }

static int read_at(int f, void *b, size_t n, u64 at) {
    for (size_t o = 0; o < n;) {
        ssize_t r = pread(f, (char *)b + o, n - o, at + o);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) {
            if (!r) errno = EIO;
            return -1;
        }
        o += r;
    }
    return 0;
}

static u32 crc32(const u8 *p, size_t n) {
    u32 c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return ~c;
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

static struct vx_blkinfo B[128];
static int nb;

static const struct vx_blkinfo *info(const char *name) {
    nb = MAX(0, vx_blklist(B, LEN(B)));
    if (!strncmp(name, "/dev/", 5)) name += 5;
    for (int i = 0; i < nb; i++)
        if (!strcmp(B[i].name, name)) return &B[i];
    return NULL;
}

static void open_drive(struct drive *d, const char *name, bool write) {
    struct stat s;
    const struct vx_blkinfo *b = info(name);
    char p[300];
    memset(d, 0, sizeof(*d));
    if (b) {
        snprintf(d->name, sizeof(d->name), "%s", b->name);
        snprintf(d->parent, sizeof(d->parent), "%s", b->is_part ? b->parent : "");
        d->part = b->is_part;
        d->ss = b->sector_size ? b->sector_size : 512;
        d->n = b->sectors;
        d->start = b->start_lba;
        snprintf(p, sizeof(p), "/dev/%s", b->name);
        if (write && b->readonly) FAIL("This disk is write-protected");
    } else if (!stat(name, &s) && S_ISREG(s.st_mode)) {
        d->file = true;
        d->ss = 512;
        d->n = s.st_size / 512;
        snprintf(p, sizeof(p), "%s", name);
        snprintf(d->name, sizeof(d->name), "%.63s", name);
    } else FAIL("There is no disk %s", name);
    if ((d->fd = open(p, (write ? O_RDWR : O_RDONLY) | O_CLOEXEC)) < 0) fail("The disk cannot be opened");
}

// ---- partition tables ---------------------------------------------------------------------------
static bool gpt_from(struct drive *d, u64 lba) {
    u8 h[4096];
    if (read_at(d->fd, h, d->ss, lba * d->ss) || memcmp(h, "EFI PART", 8)) return false;
    u32 size = get32(h + 12), want = get32(h + 16), n = get32(h + 80), es = get32(h + 84);
    if (size < 92 || size > d->ss || es != 128 || !n || n > 128) return false;
    put32(h + 16, 0);
    if (crc32(h, size) != want || get64(h + 24) != lba) return false;
    memset(T.raw, 0, TAB);
    if (read_at(d->fd, T.raw, (n * es + d->ss - 1) / d->ss * d->ss, get64(h + 72) * d->ss) ||
        crc32(T.raw, n * es) != get32(h + 88))
        return false;
    memcpy(T.id, h + 56, 16);
    return true;
}

static void list_slots(void) {
    T.np = 0;
    static const u8 none[16];
    if (T.gpt)
        for (int i = 0; i < 128; i++) {
            const u8 *e = T.raw + i * 128;
            if (!memcmp(e, none, 16)) continue;
            struct slot *s = &T.p[T.np++];
            memset(s, 0, sizeof(*s));
            s->no = i + 1;
            s->a = get64(e + 32);
            s->n = get64(e + 40) - s->a + 1;
            memcpy(s->type, e, 16);
            for (int k = 0; k < 36; k++) {
                u32 c = get16(e + 56 + k * 2);
                s->name[k] = c >= 32 && c < 127 ? c : c ? '?' : 0;
                if (!c) break;
            }
        }
    else if (T.mbr)
        for (int i = 0; i < 4; i++) {
            const u8 *e = T.first + 446 + i * 16;
            if (!e[4] || !get32(e + 12)) continue;
            struct slot *s = &T.p[T.np++];
            memset(s, 0, sizeof(*s));
            s->no = i + 1;
            s->a = get32(e + 8);
            s->n = get32(e + 12);
            s->mbr = e[4];
        }
    for (int i = 1; i < T.np; i++)
        for (int k = i; k && T.p[k].a < T.p[k - 1].a; k--) {
            struct slot x = T.p[k];
            T.p[k] = T.p[k - 1];
            T.p[k - 1] = x;
        }
}

static void read_table(struct drive *d) {
    // what discs have there is meant for USB sticks
    memset(&T, 0, sizeof(T));
    if (d->n < 64 || !strncmp(d->name, "cd", 2) || !strncmp(d->name, "sr", 2)) return;
    if (read_at(d->fd, T.first, d->ss, 0)) fail("The disk cannot be read");
    bool sig = T.first[510] == 0x55 && T.first[511] == 0xAA, prot = false;
    for (int i = 0; i < 4; i++) prot |= T.first[446 + i * 16 + 4] == 0xEE;
    if (d->file && sig && prot) {
        u8 x[8];
        if (!read_at(d->fd, x, 8, 4096) && !memcmp(x, "EFI PART", 8)) {
            d->ss = 4096;
            d->n /= 8;
            if (read_at(d->fd, T.first, 4096, 0)) fail("The disk cannot be read");
        }
    }
    u64 mb = MIB / d->ss, tab = TAB / d->ss;
    T.lo = mb;
    T.hi = d->n - 1;
    T.gpt = gpt_from(d, 1) || (sig && prot && gpt_from(d, d->n - 1));  // the second copy when the first one is damaged
    if (T.gpt) T.hi = d->n - tab - 2;
    else if (sig && prot) FAIL("The partition table is damaged. Erase the whole disk to use it again");
    else if (sig && (T.first[446 + 4] || T.first[462 + 4] || T.first[478 + 4] || T.first[494 + 4]) &&
        memcmp(T.first + 82, "FAT32", 5) && memcmp(T.first + 54, "FAT", 3)) {
        T.mbr = true;
        T.hi = MIN(T.hi, 0xFFFFFFFEull);
    } else if (sig && T.first[440 + 4] == 0 && T.first[440 + 5] == 0 && memcmp(T.first + 82, "FAT32", 5) &&
        memcmp(T.first + 54, "FAT", 3) && memcmp(T.first + 3, "NTFS", 4) && memcmp(T.first + 3, "EXFAT", 5)) {
        bool empty = true;
        for (int i = 446; i < 510; i++) empty &= !T.first[i];
        if (empty) {
            T.mbr = true;
            T.hi = MIN(T.hi, 0xFFFFFFFEull);
        }
    }
    list_slots();
}

static void rescan(struct drive *d) {
    if (!d->file && vx_rescan(d->name) < 0)
        fail("The new partition table is written, but this disk is still in use. Restart the computer to see it");
}

static void write_table(struct drive *d) {
    u32 ss = d->ss;
    u64 last = d->n - 1, tab = TAB / ss;
    if (T.gpt) {
        for (int i = 0; i < T.np; i++)
            if (T.p[i].a < 2 + tab || T.p[i].a + T.p[i].n - 1 > last - tab - 1)
                FAIL("This partition table is unusual and is left alone");
        for (int k = 1; k >= 0; k--) {  // the copy at the end first
            u8 h[4096] = { 0 };
            memcpy(h, "EFI PART", 8);
            put32(h + 8, 0x10000);
            put32(h + 12, 92);
            put64(h + 24, k ? last : 1);
            put64(h + 32, k ? 1 : last);
            put64(h + 40, 2 + tab);
            put64(h + 48, last - tab - 1);
            memcpy(h + 56, T.id, 16);
            put64(h + 72, k ? last - tab : 2);
            put32(h + 80, 128);
            put32(h + 84, 128);
            put32(h + 88, crc32(T.raw, TAB));
            put32(h + 16, crc32(h, 92));
            if (write_at(d->fd, T.raw, TAB, (k ? last - tab : 2) * ss) || write_at(d->fd, h, ss, (k ? last : 1) * ss))
                fail("The partition table cannot be written");
        }
    }
    if (write_at(d->fd, T.first, ss, 0) || fsync(d->fd)) fail("The partition table cannot be written");
}

static void uuid(u8 *g) {
    if (getrandom(g, 16, 0) != 16) fail("No random numbers");
    g[7] = (g[7] & 15) | 0x40;
    g[8] = (g[8] & 0x3F) | 0x80;
}

static void new_table(struct drive *d, bool gpt) {
    if (d->part) FAIL("A partition cannot have a partition table of its own");
    if (d->n * d->ss < 8 * MIB) FAIL("This disk is too small");
    if (!gpt && d->n > 0xFFFFFFFFull) FAIL("This kind of partition table ends at 2 TB");
    // nothing old may shine through
    u64 mb = MIB / d->ss;
    if (zero(d->fd, 0, MIB) || zero(d->fd, (d->n - mb) * d->ss, MIB)) fail("The disk cannot be written");
    memset(&T, 0, sizeof(T));
    T.gpt = gpt;
    T.mbr = !gpt;
    T.lo = mb;
    T.hi = gpt ? d->n - TAB / d->ss - 2 : MIN(d->n - 1, 0xFFFFFFFEull);
    T.first[510] = 0x55;
    T.first[511] = 0xAA;
    if (gpt) {
        uuid(T.id);
        u8 *p = T.first + 446;
        p[2] = 2;
        p[4] = 0xEE;
        p[5] = p[6] = p[7] = 0xFF;
        put32(p + 8, 1);
        put32(p + 12, MIN(d->n - 1, 0xFFFFFFFFull));
    } else getrandom(T.first + 440, 4, 0);
    write_table(d);
}

struct gap {
    u64 a, n;
};

static int gaps(struct drive *d, struct gap *g, int max) {  // free space in whole megabytes
    u64 mb = MIB / d->ss, at = T.lo;
    int n = 0;
    for (int i = 0; i <= T.np && n < max; i++) {
        u64 end = i < T.np ? T.p[i].a : T.hi + 1, a = (at + mb - 1) / mb * mb, z = end / mb * mb;
        if (z > a && z - a >= 8 * mb) g[n++] = (struct gap){ a, z - a };
        if (i < T.np) at = MAX(at, T.p[i].a + T.p[i].n);
    }
    return n;
}

static void set_kind(struct slot *s, const char *fs, u64 bytes) {
    if (T.gpt) memcpy(T.raw + (s->no - 1) * 128, !strcmp(fs, "vecfs") ? T_DATA : T_BASIC, 16);
    else T.first[446 + (s->no - 1) * 16 + 4] = !strcmp(fs, "vecfs") ? 0x7F : bytes < 66ull * MIB ? 0x0E : 0x0C;
}

static u64 add(struct drive *d, u64 start, u64 size, const char *fs, const char *label) {  // returns the first sector
    struct gap g[130];
    int n = gaps(d, g, LEN(g)), at = -1;
    u64 mb = MIB / d->ss, a, z;
    if (!T.gpt && !T.mbr) FAIL("This disk has no partition table yet");
    for (int i = 0; !start && size && at < 0 && i < n; i++)
        if (g[i].n * d->ss >= size) at = i;
    for (int i = 0; at < 0 && i < n; i++)
        if (!start && !size) {
            at = 0;
            for (int k = 1; k < n; k++)
                if (g[k].n > g[at].n) at = k;
        } else if (start / d->ss + mb > g[i].a && start / d->ss < g[i].a + g[i].n) at = i;
    if (at < 0) FAIL("There is no free space at this place");
    a = MAX(g[at].a, (start / d->ss + mb - 1) / mb * mb);
    z = g[at].a + g[at].n;
    if (size) z = MIN(z, a + (size / d->ss + mb - 1) / mb * mb);
    if (z < a + 8 * mb) FAIL("A partition needs at least 8 MB");
    int no = 0, max = T.gpt ? 128 : 4;
    for (int i = 1; i <= max && !no; i++) {
        bool used = false;
        for (int k = 0; k < T.np; k++) used |= T.p[k].no == i;
        if (!used) no = i;
    }
    if (!no) FAIL(T.gpt ? "The partition table is full" : "This kind of partition table holds four partitions");
    if (T.gpt) {
        u8 *e = T.raw + (no - 1) * 128;
        memset(e, 0, 128);
        uuid(e + 16);
        put64(e + 32, a);
        put64(e + 40, z - 1);
        for (int i = 0; label[i] && i < 35; i++) e[56 + i * 2] = label[i] & 0x80 ? '_' : label[i];
    } else {
        u8 *e = T.first + 446 + (no - 1) * 16;
        memset(e, 0, 16);
        e[1] = 0xFE;
        e[2] = 0xFF;
        e[3] = 0xFF;
        e[5] = 0xFE;
        e[6] = 0xFF;
        e[7] = 0xFF;
        put32(e + 8, a);
        put32(e + 12, z - a);
    }
    set_kind(&(struct slot){ .no = no }, fs, (z - a) * d->ss);
    if (zero(d->fd, a * d->ss, MIB) || zero(d->fd, (z - mb) * d->ss, MIB)) fail("The disk cannot be written");
    list_slots();
    write_table(d);
    return a;
}

// ---- file systems -------------------------------------------------------------------------------
static void wait_for(struct drive *d, u64 start, char *out, size_t n) {  // the name of the partition that begins there
    for (int t = 0; t < 100; t++) {
        info("");
        for (int i = 0; i < nb; i++)
            if (B[i].is_part && !strcmp(B[i].parent, d->name) && B[i].start_lba == start) {
                snprintf(out, n, "%s", B[i].name);
                return;
            }
        usleep(50000);
    }
    FAIL("The new partition did not appear");
}

static void make_vecfs(const char *dev, const char *label) {
    if (run((char *[]){ VECFS_TOOL, "mkfs", "-L", (char *)label, (char *)dev, NULL }))
        FAIL("The file system cannot be created");
}

// d is a partition, or a file with one at `at`
static void make_fs(struct drive *d, u64 at, u64 n, const char *fs, const char *label) {
    if (!strcmp(fs, "none")) return;
    step(0.3, "Creating the file system");
    if (!strcmp(fs, "vfat")) {
        if (*pass) FAIL("Only the file system of VectraOS can be encrypted");
        if (fat_make(d->fd, at * d->ss, n, d->ss, d->start + at, label)) fail("The file system cannot be created");
        return;
    }
    if (strcmp(fs, "vecfs")) FAIL("Unknown file system %s", fs);
    if (d->file && (at || n != d->n)) FAIL("This works on real disks only");
    char dev[80];
    snprintf(dev, sizeof(dev), d->file ? "%s" : "/dev/%s", d->name);
    if (!*pass) {
        make_vecfs(dev, label);
        return;
    }
    step(0.4, "Encrypting");
    if (vx_cryptformat(dev, pass, strlen(pass))) fail("The partition cannot be encrypted");
    if (vx_cryptunlock(dev, pass, strlen(pass), "vdisk-new")) fail("The encrypted partition cannot be opened");
    step(0.7, "Creating the file system");
    int bad = run((char *[]){ VECFS_TOOL, "mkfs", "-L", (char *)label, "/dev/vdisk-new", NULL });
    if (vx_cryptlock("vdisk-new")) fail("The encrypted partition cannot be closed");
    if (bad) FAIL("The file system cannot be created");
}

static void new_fs(struct drive *d, u64 start, const char *fs, const char *label) {
    if (d->file) {
        for (int i = 0; i < T.np; i++)
            if (T.p[i].a == start) make_fs(d, start, T.p[i].n, fs, label);
        return;
    }
    char name[40];
    struct drive p;
    rescan(d);
    wait_for(d, start, name, sizeof(name));
    open_drive(&p, name, true);
    make_fs(&p, 0, p.n, fs, label);
    if (fsync(p.fd)) fail("The disk cannot be written");
    close(p.fd);
}

static void format(struct drive *d, const char *fs, const char *label) {
    if (!d->part) {  // old computers, cameras and televisions want a FAT disk with the old kind of table
        step(0.05, "Writing a new partition table");
        bool gpt = strcmp(fs, "vfat") || d->n > 0xFFFFFFFFull;
        new_table(d, gpt);
        u64 a = add(d, 0, 0, fs, label);
        new_fs(d, a, fs, label);
        return;
    }
    struct drive w;
    open_drive(&w, d->parent, true);
    read_table(&w);
    u64 at = d->start;
    int no = 0;
    for (int i = 0; i < T.np; i++)
        if (T.p[i].a == at) no = T.p[i].no;
    if (no && (T.gpt || T.mbr)) {  // other systems look at the type in the table
        u8 old[16];
        u8 *e = T.gpt ? T.raw + (no - 1) * 128 : T.first + 446 + (no - 1) * 16;
        memcpy(old, e, 16);
        set_kind(&(struct slot){ .no = no }, fs, d->n * d->ss);
        if (memcmp(old, e, 16)) {
            write_table(&w);
            if (vx_rescan(w.name) >= 0) {
                close(d->fd);
                char name[40];
                wait_for(&w, at, name, sizeof(name));
                open_drive(d, name, true);
            }
        }
    }
    close(w.fd);
    if (zero(d->fd, 0, MIB)) fail("The disk cannot be written");
    make_fs(d, 0, d->n, fs, label);
    if (fsync(d->fd)) fail("The disk cannot be written");
}

// ---- writing an image ---------------------------------------------------------------------------
static ssize_t fill(int f, u8 *b, size_t n) {
    size_t o = 0;
    while (o < n) {
        ssize_t r = read(f, b + o, n - o);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return -1;
        if (!r) break;
        o += r;
    }
    return o;
}

static void write_image(struct drive *d, const char *from) {
    int f = strcmp(from, "-") ? open(from, O_RDONLY | O_CLOEXEC) : 0;
    struct stat s;
    if (f < 0 || fstat(f, &s)) fail("The image cannot be opened");
    if (!S_ISREG(s.st_mode) || s.st_size < 512) FAIL("This is not a disk image");
    if (d->part) FAIL("An image is written to a whole disk, not to a partition");
    u64 size = s.st_size, cap = d->n * d->ss, last = 0;
    if (size > cap)
        FAIL("The image (%llu MB) is larger than the disk (%llu MB)", (unsigned long long)(size / MIB),
            (unsigned long long)(cap / MIB));
    static u8 a[MIB], b[MIB];
    u8 *head = calloc(1, MIB);
    if (!head) fail("Not enough memory");
    u32 ss = d->ss;
    if (zero(d->fd, 0, MIB)) fail("The disk cannot be written");
    for (u64 o = 0; o < size; o += MIB) {  // the beginning is written last: a disk that is not finished does not start
        ssize_t n = fill(f, a, MIN((u64)MIB, size - o));
        if (n != (ssize_t)MIN((u64)MIB, size - o)) fail("The image cannot be read");
        size_t w = (n + ss - 1) / ss * ss;
        memset(a + n, 0, w - n);
        if (!o) memcpy(head, a, MIB);
        else if (write_at(d->fd, a, w, o)) fail("The disk cannot be written");
        if (o - last >= 4 * MIB || o + MIB >= size) {
            last = o;
            step(0.6 * (o + n) / size, "Writing");
        }
    }
    // the end of an older partition table
    if (size + 2 * MIB < cap) zero(d->fd, cap / MIB * MIB - MIB, cap - (cap / MIB * MIB - MIB));
    if (fsync(d->fd) || write_at(d->fd, head, (MIN(size, (u64)MIB) + ss - 1) / ss * ss, 0) || fsync(d->fd))
        fail("The disk cannot be written");
    if (lseek(f, 0, SEEK_SET)) fail("The image cannot be read");
    for (u64 o = last = 0; o < size; o += MIB) {
        ssize_t n = fill(f, a, MIN((u64)MIB, size - o));
        if (n <= 0) fail("The image cannot be read");
        if (read_at(d->fd, b, (n + ss - 1) / ss * ss, o)) fail("The disk cannot be read back");
        if (memcmp(a, b, n))
            FAIL("The disk does not hold what was written to it. It is faulty, or smaller than it claims");
        if (o - last >= 4 * MIB || o + MIB >= size) {
            last = o;
            step(0.6 + 0.4 * (o + n) / size, "Checking");
        }
    }
    free(head);
    if (!d->file) vx_rescan(d->name);
}

// ---- checking -----------------------------------------------------------------------------------
static struct {
    int fd;
    u32 ss, spc, res, nfat, roots, fatsz, clusters, rootcl;
    int bits;
    u64 data, rootat;
    u8 *fat, *seen;
    u64 files, dirs, bad;
} F;

__attribute__((format(printf, 1, 2))) static void bad(const char *f, ...) {
    if (F.bad++ >= 20) return;
    char b[400];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof(b), f, a);
    va_end(a);
    for (char *p = b; *p; p++)
        if ((u8)*p < 32) *p = '?';
    printf("T %s\n", b);
}

static u32 next(u32 c) {
    if (F.bits == 32) return get32(F.fat + c * 4ull) & 0x0FFFFFFF;
    if (F.bits == 16) {
        u32 v = get16(F.fat + c * 2);
        return v >= 0xFFF0 ? v | 0x0FFF0000 : v;
    }
    u32 v = get16(F.fat + c + c / 2);
    v = c & 1 ? v >> 4 : v & 0xFFF;
    return v >= 0xFF0 ? v | 0x0FFFF000 : v;
}

static u64 chain(u32 c, const char *name) {  // follows a file through the table, marks its clusters, returns how many
    u64 n = 0;
    while (c >= 2 && c < F.clusters + 2) {
        if (F.seen[c >> 3] >> (c & 7) & 1) {
            bad("“%s” shares space with another file", name);
            return n;
        }
        F.seen[c >> 3] |= 1 << (c & 7);
        n++;
        c = next(c);
    }
    if (c < 0x0FFFFFF8) bad("“%s” ends in the middle", name);
    return n;
}

static void fat_name(const u8 *e, char *o) {
    int n = 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++) o[n++] = e[i] == 5 && !i ? 0xE5 : e[i];
    if (e[8] != ' ') {
        o[n++] = '.';
        for (int i = 8; i < 11 && e[i] != ' '; i++) o[n++] = e[i];
    }
    o[n] = 0;
}

struct todo {
    u32 c;
    char path[200];
};

static int fat_check(struct drive *d) {
    u8 s[4096];
    if (read_at(d->fd, s, d->ss, 0)) fail("The disk cannot be read");
    F.fd = d->fd;
    F.ss = get16(s + 11);
    F.spc = s[13];
    F.res = get16(s + 14);
    F.nfat = s[16];
    F.roots = get16(s + 17);
    u64 total = get16(s + 19) ? get16(s + 19) : get32(s + 32);
    F.fatsz = get16(s + 22) ? get16(s + 22) : get32(s + 36);
    if (F.ss < 512 || F.ss > 4096 || (F.ss & (F.ss - 1)) || !F.spc || (F.spc & (F.spc - 1)) || !F.res || !F.nfat ||
        F.nfat > 4 || !F.fatsz || total > d->n * d->ss / F.ss)
        FAIL("The start of the file system is damaged");
    u64 meta = F.res + (u64)F.nfat * F.fatsz + (F.roots * 32 + F.ss - 1) / F.ss;
    if (meta >= total) FAIL("The start of the file system is damaged");
    F.clusters = (total - meta) / F.spc;
    F.bits = get16(s + 22) == 0 ? 32 : F.clusters < 4085 ? 12 : 16;
    F.data = meta * F.ss;
    F.rootat = (F.res + (u64)F.nfat * F.fatsz) * F.ss;
    F.rootcl = get32(s + 44);
    u64 fb = (u64)F.fatsz * F.ss, cs = (u64)F.spc * F.ss;
    if (((u64)F.clusters + 2) * F.bits / 8 > fb) FAIL("The table of the file system is too short");
    F.fat = malloc(fb + 4);
    F.seen = calloc(1, F.clusters / 8 + 2);
    u8 *dir = malloc(MAX(cs, 32768ull));
    if (!F.fat || !F.seen || !dir) FAIL("Not enough memory to check this disk");
    for (u64 o = 0; o < fb; o += MIB) {
        if (read_at(d->fd, F.fat + o, MIN((u64)MIB, fb - o), F.res * (u64)F.ss + o)) fail("The disk cannot be read");
        step(0.3 * o / fb, "Reading the table");
    }
    static u8 x[MIB];
    for (u32 k = 1; k < F.nfat; k++) {
        bool same = true;
        for (u64 o = 0; o < fb && same; o += MIB) {
            size_t n = MIN((u64)MIB, fb - o);
            if (read_at(d->fd, x, n, F.res * (u64)F.ss + k * fb + o)) fail("The disk cannot be read");
            same = !memcmp(x, F.fat + o, n);
        }
        if (!same) bad("The two copies of the table are different");
    }
    int cap = 64, n = 0;
    struct todo *t = malloc(cap * sizeof(*t));
    if (F.bits == 32) chain(F.rootcl, "/");
    t[n++] = (struct todo){ F.bits == 32 ? F.rootcl : 0, "" };
    while (n) {
        struct todo at = t[--n];
        u32 c = at.c;
        bool end = false;
        F.dirs++;
        if (F.dirs % 64 == 0) step(0.3 + 0.6 * F.dirs / (F.dirs + 500.0), "Looking at folders and files");
        for (u64 k = 0; !end && (c || !k) && k <= F.clusters; k++) {
            u64 len = c ? cs : F.roots * 32;
            if (read_at(d->fd, dir, (len + F.ss - 1) / F.ss * F.ss, c ? F.data + (c - 2) * cs : F.rootat)) {
                bad("Folder “%s” cannot be read", *at.path ? at.path : "/");
                break;
            }
            for (u64 i = 0; i < len; i += 32) {
                u8 *e = dir + i;
                if (!e[0]) {
                    end = true;
                    break;
                }
                if (e[0] == 0xE5 || (e[11] & 15) == 15 || e[11] & 8 || e[0] == '.') continue;
                char nm[16], p[220];
                fat_name(e, nm);
                snprintf(p, sizeof(p), "%.180s/%s", at.path, nm);
                u32 fc = get16(e + 26) | (F.bits == 32 ? get16(e + 20) << 16 : 0), sz = get32(e + 28);
                if (e[11] & 0x10) {
                    if (fc < 2 || fc >= F.clusters + 2) {
                        bad("Folder “%s” begins nowhere", p);
                        continue;
                    }
                    if (F.seen[fc >> 3] >> (fc & 7) & 1) {
                        bad("Folder “%s” is linked twice", p);
                        continue;
                    }
                    chain(fc, p);
                    if (n == cap) {
                        t = realloc(t, (cap *= 2) * sizeof(*t));
                        if (!t) FAIL("Not enough memory");
                    }
                    t[n].c = fc;
                    snprintf(t[n++].path, 200, "%.199s", p);
                } else {
                    F.files++;
                    u64 want = (sz + cs - 1) / cs, got = fc ? chain(fc, p) : 0;
                    if (got != want)
                        bad("“%s” should use %llu blocks but has %llu", p, (unsigned long long)want,
                            (unsigned long long)got);
                }
            }
            if (!c) break;
            c = next(c);
            if (c < 2 || c >= F.clusters + 2) break;
        }
    }
    u64 lost = 0, used = 0;
    for (u32 c = 2; c < F.clusters + 2; c++) {
        u32 v = next(c);
        bool sn = F.seen[c >> 3] >> (c & 7) & 1;
        used += v != 0;
        if (v && v != 0x0FFFFFF7 && !sn) lost++;
    }
    if (lost) bad("%llu MB are marked as used but belong to no file", (unsigned long long)MAX(lost * cs / MIB, 1ull));
    printf("T %llu files and %llu folders, %llu MB used\n", (unsigned long long)F.files, (unsigned long long)F.dirs - 1,
        (unsigned long long)(used * cs / MIB));
    return F.bad != 0;
}

static int check(struct drive *d, bool repair) {
    u8 b[4096];
    step(0.02, "Looking at the disk");
    if (read_at(d->fd, b, d->ss, 0)) fail("The disk cannot be read");
    if (!memcmp(b, "VECCRYPT", 8)) FAIL("Unlock the disk first");
    if (memcmp(b, "VECFS01", 8)) {
        if (b[510] != 0x55 || b[511] != 0xAA || (memcmp(b + 82, "FAT32", 5) && memcmp(b + 54, "FAT1", 4)))
            FAIL("There is no file system here that VectraOS can check");
        if (repair) FAIL("Only the file system of VectraOS can be repaired here");
        return fat_check(d);
    }
    char dev[80];
    snprintf(dev, sizeof(dev), d->file ? "%s" : "/dev/%s", d->name);
    int p[2];
    if (pipe(p)) fail("pipe");
    step(0.1, repair ? "Repairing" : "Checking every file");
    pid_t c = fork();
    if (!c) {
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]);
        execl(VECFS_TOOL, "vecfs", "check", repair ? "-r" : dev, repair ? dev : NULL, NULL);
        _exit(127);
    }
    close(p[1]);
    FILE *f = fdopen(p[0], "r");
    char l[600];
    int n = 0, st = 0;
    while (f && fgets(l, sizeof(l), f)) {
        l[strcspn(l, "\n")] = 0;
        char *t = strstr(l, ": ");
        if (n++ < 24) printf("T %s\n", !strncmp(l, dev, strlen(dev)) && t ? t + 2 : l);
    }
    while (waitpid(c, &st, 0) < 0 && errno == EINTR);
    if (!WIFEXITED(st) || (WEXITSTATUS(st) != 0 && WEXITSTATUS(st) != 1 && WEXITSTATUS(st) != 4))
        FAIL("The check could not be finished");
    return WEXITSTATUS(st) == 4 ? 1 : WEXITSTATUS(st) == 1 ? 2 : 0;
}

// ---- listing ------------------------------------------------------------------------------------
static const char *size(u64 b) {
    static char s[4][24];
    static int k;
    char *o = s[k++ & 3];
    double v = b;
    int u = 0;
    while (v >= 999.5 && u < 5) {
        v /= 1000;
        u++;
    }
    snprintf(
        o, 24, u && v < 10 ? "%.1f %s" : "%.0f %s", v, (const char *[]){ "bytes", "kB", "MB", "GB", "TB", "PB" }[u]);
    return o;
}

static void list(const char *name) {
    struct drive d;
    open_drive(&d, name, false);
    read_table(&d);
    printf("%s: %s, %s\n", d.name, size(d.n * d.ss), T.gpt ? "GPT" : T.mbr ? "MBR" : "no partition table");
    struct gap g[130];
    int n = T.gpt || T.mbr ? gaps(&d, g, LEN(g)) : 0, k = 0;
    for (int i = 0; i <= T.np; i++) {
        u64 end = i < T.np ? T.p[i].a : ~0ull;
        for (; k < n && g[k].a < end; k++)
            printf("  free  start %llu  size %llu  %s\n", (unsigned long long)g[k].a * d.ss,
                (unsigned long long)g[k].n * d.ss, size(g[k].n * d.ss));
        if (i < T.np) {
            char t[40];
            if (T.gpt) vx_guid_str(T.p[i].type, t);
            else snprintf(t, sizeof(t), "%02x", T.p[i].mbr);
            printf("  %-4d  start %llu  size %llu  %s  type %s  %s\n", T.p[i].no, (unsigned long long)T.p[i].a * d.ss,
                (unsigned long long)T.p[i].n * d.ss, size(T.p[i].n * d.ss), t, T.p[i].name);
        }
    }
    close(d.fd);
}

int main(int argc, char **argv) {
    const char *me = argv[0];
    bool crypt = false, repair = false;
    if (argc > 1 && !strcmp(argv[1], "-p")) {
        crypt = true;
        argv++;
        argc--;
    }
    const char *c = argc > 1 ? argv[1] : "";
    struct drive d;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (crypt) {
        size_t n = 0;
        while (n < sizeof(pass) - 1 && read(0, pass + n, 1) == 1 && pass[n] != '\n') n++;
        pass[n] = 0;
        if (n < 1) FAIL("No passphrase");
    }
#define IS(name, args) (!strcmp(c, name) && argc == (args) + 2)
    if (!strcmp(c, "list") && argc <= 3) {
        if (argc == 3) {
            list(argv[2]);
            return 0;
        }
        info("");
        char nm[64][32];
        int n = 0;
        for (int i = 0; i < nb && n < 64; i++)
            if (!B[i].is_part && !*B[i].parent && strcmp(B[i].name, "system")) strcpy(nm[n++], B[i].name);
        for (int i = 0; i < n; i++) list(nm[i]);
        return 0;
    }
    if (IS("check", 1) || (IS("check", 2) && !strcmp(argv[2], "-r"))) {
        repair = argc == 4;
        open_drive(&d, argv[argc - 1], false);
        int r = check(&d, repair);
        puts(r == 2 ? "DONE Damage was found and repaired" : r ? "DONE Damage was found" : "DONE No damage was found");
        return r == 1 ? 4 : 0;
    }
    if (IS("table", 2)) {
        open_drive(&d, argv[2], true);
        new_table(&d, strcmp(argv[3], "mbr") != 0);
        rescan(&d);
        puts("DONE The disk is empty now");
        return 0;
    }
    if (IS("add", 5)) {
        open_drive(&d, argv[2], true);
        read_table(&d);
        u64 a = add(&d, strtoull(argv[3], NULL, 10), strtoull(argv[4], NULL, 10), argv[5], argv[6]);
        new_fs(&d, a, argv[5], argv[6]);
        explicit_bzero(pass, sizeof(pass));
        puts("DONE The new partition is ready");
        return 0;
    }
    if (IS("delete", 2)) {
        open_drive(&d, argv[2], true);
        read_table(&d);
        int no = atoi(argv[3]), i = 0;
        while (i < T.np && T.p[i].no != no) i++;
        if (i == T.np) FAIL("There is no partition %d", no);
        zero(d.fd, T.p[i].a * d.ss, MIN((u64)MIB, T.p[i].n * d.ss));
        memset(T.gpt ? T.raw + (no - 1) * 128 : T.first + 446 + (no - 1) * 16, 0, T.gpt ? 128 : 16);
        list_slots();
        write_table(&d);
        rescan(&d);
        puts("DONE The partition is deleted");
        return 0;
    }
    if (IS("format", 3)) {
        open_drive(&d, argv[2], true);
        format(&d, argv[3], argv[4]);
        explicit_bzero(pass, sizeof(pass));
        puts("DONE The disk is ready");
        return 0;
    }
    if (IS("write", 2)) {
        open_drive(&d, argv[2], true);
        write_image(&d, argv[3]);
        puts("DONE The image is on the disk");
        return 0;
    }
    fprintf(stderr,
        "usage: %s [-p] list [DISK] | table DISK gpt|mbr | add DISK START SIZE vecfs|vfat|none LABEL | delete DISK NUMBER | format DEVICE vecfs|vfat LABEL | write DISK IMAGE | check [-r] DEVICE\n",
        me);
    return 2;
}
