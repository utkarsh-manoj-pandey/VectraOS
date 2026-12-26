// SPDX-License-Identifier: GPL-3.0-or-later
// Block devices: registry, GPT/MBR partitions, raw access through /dev, RAM and loop devices, and VecCrypt encryption.
#include "crypto.h"
#include "drivers.h"
#include "fs.h"
#include "vecfs_format.h"

struct list all_blkdevs = LIST_INIT(all_blkdevs);
u64 disk_read_bytes, disk_write_bytes;
static const struct file_ops blk_fops;
static int loop_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w);

int blk_rw(struct blkdev *bd, u64 lba, u32 count, void *buf, bool write) {
    if (bd->dead) return -EIO;
    if (lba + count > bd->sectors || lba + count < lba) return -EIO;
    if (write && bd->readonly) return -EROFS;
    if (bd->parent && !bd->rw) return blk_rw(bd->parent, lba + bd->start, count, buf, write);
    u32 max = bd->max_sectors ? bd->max_sectors : 128;
    if (!bd->parent) {
        if (write) disk_write_bytes += (u64)count * bd->sector_size;
        else disk_read_bytes += (u64)count * bd->sector_size;
    }
    while (count) {
        u32 c = MIN(count, max);
        int e = 0;
        for (int tries = 0; tries < 3; tries++)
            if (!(e = bd->rw(bd, lba, c, (u64)buf, write)) || bd->dead) break;
        if (e) {
            kprintf("%s: I/O error, sector %lu (%s)\n", bd->name, lba, write ? "write" : "read");
            return -EIO;
        }
        lba += c;
        count -= c;
        buf = (u8 *)buf + (u64)c * bd->sector_size;
    }
    return 0;
}

int blk_flush(struct blkdev *bd) {
    if (bd->dead) return -EIO;
    while (bd->parent && !bd->flush) bd = bd->parent;
    return bd->flush && !bd->dead ? bd->flush(bd) : 0;
}

static int blk_bytes(struct blkdev *bd, u64 off, void *ubuf, size_t n, bool write, bool user) {
    u32 ss = bd->sector_size, cap = 64 * KB;
    // physically contiguous
    if (!user && !(off % ss) && !(n % ss) && (u64)ubuf >= boot.hhdm && (u64)ubuf < 0xffffe00000000000UL)
        return blk_rw(bd, off / ss, n / ss, ubuf, write);
    u8 *b = kmalloc(cap);
    int e = 0;
    if (!b) return -ENOMEM;
    while (n && !e) {
        u64 lba = off / ss;
        u32 head = off % ss;
        size_t c = MIN(n, (size_t)cap - head);
        u32 cnt = DIV_ROUND_UP(head + c, ss);
        if (!write || head || (head + c) % ss) e = blk_rw(bd, lba, cnt, b, false);
        if (!e && !write) e = user ? copy_to_user(ubuf, b + head, c) : (memcpy(ubuf, b + head, c), 0);
        if (!e && write) {
            e = user ? copy_from_user(b + head, ubuf, c) : (memcpy(b + head, ubuf, c), 0);
            if (!e) e = blk_rw(bd, lba, cnt, b, true);
        }
        off += c;
        n -= c;
        ubuf = (u8 *)ubuf + c;
    }
    kfree(b);
    return e;
}

int blk_read(struct blkdev *bd, u64 off, void *buf, size_t n) { return blk_bytes(bd, off, buf, n, false, false); }

int blk_write(struct blkdev *bd, u64 off, const void *buf, size_t n) {
    return blk_bytes(bd, off, (void *)buf, n, true, false);
}

// ---- registry -----------------------------------------------------------------------------------
int blkdev_register(struct blkdev *bd) {
    static u32 minor;
    list_init(&bd->link);
    mutex_init(&bd->lock);
    list_add_tail(&all_blkdevs, &bd->link);
    devfs_add(bd->name, S_IFBLK | 0600, make_dev(8, minor++), &blk_fops, bd);
    if (!bd->parent) {
        kprintf("disk: %s: %s, %lu MiB%s\n", bd->name, bd->model, bd->sectors * bd->sector_size / MB,
            bd->readonly ? " (read-only)" : "");
        blkdev_scan_partitions(bd);
    }
    hotplug_notify(HP_BLOCK);
    return 0;
}

// A device lives until it is unregistered and the last file system, mapping and open file on it are gone.
void blkdev_put(struct blkdev *bd) {
    if (bd->dead && !bd->users && !bd->opens && !bd->pins && bd->free) bd->free(bd);
}

bool blkdev_busy(struct blkdev *bd) {
    struct blkdev *p;
    if (bd->users || bd->opens) return true;
    list_for_each(p, &all_blkdevs, link) if (p->parent == bd && blkdev_busy(p)) return true;
    return false;
}

static struct inode *image_of(struct blkdev *bd) {
    while (bd->parent && !bd->rw) bd = bd->parent;
    return bd->rw == loop_rw ? ((struct file *)bd->priv)->inode : NULL;
}

static bool written_to(
    struct blkdev *bd, bool ro) {  // by a file system or a mapping; ro: those that only read do not count
    int readers = 0;
    struct super *s;
    if (ro) list_for_each(s, &all_supers, link) readers += s->bd == bd && s->readonly;
    return readers < bd->users;
}

// Two file systems that know nothing of each other would ruin the disk. This looks at the device itself, its partitions
// and mappings, the disk it is a part of, and other loop devices with the same image. Those that only read get along.
bool blkdev_taken(struct blkdev *bd, bool ro) {
    struct blkdev *b;
    struct inode *image = image_of(bd);
    list_for_each(b, &all_blkdevs, link) {
        bool whole = bd->parent == b && !bd->rw;  // a mapping is a user of the device below, but not in its own way
        if ((b == bd || b->parent == bd || whole || (image && image_of(b) == image)) && written_to(b, ro)) return true;
    }
    return false;
}

void blkdev_unregister(struct blkdev *bd) {
    struct blkdev *p;

again:
    // changes the list
    list_for_each(p, &all_blkdevs, link) if (p->parent == bd) {
        blkdev_unregister(p);
        goto again;
    }
    bd->dead = true;
    devfs_remove(bd->name);
    list_del(&bd->link);
    hotplug_notify(HP_BLOCK);
    blkdev_put(bd);
}

// After a last write, which took its time: a pinned device goes away, unless somebody has begun to use it meanwhile.
static int remove_idle(struct blkdev *bd) {
    bd->pins--;
    int e = bd->dead ? -ENODEV : blkdev_busy(bd) ? -EBUSY : 0;
    if (!e) blkdev_unregister(bd);
    else blkdev_put(bd);
    return e;
}

static void free_part(struct blkdev *bd) { kfree(bd); }

struct blkdev *blkdev_find(const char *n) {
    struct blkdev *b;
    if (!strncmp(n, "/dev/", 5)) n += 5;
    if (!strncmp(n, "PARTUUID=", 9)) {
        list_for_each(b, &all_blkdevs, link) {
            char u[40];
            u8 *g = b->part_guid;
            snprintf(u, sizeof(u), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3], g[2],
                g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
            if (b->partno && !strcasecmp(u, n + 9)) return b;
        }
        return NULL;
    }
    if (!strncmp(n, "LABEL=", 6)) {
        list_for_each(b, &all_blkdevs, link) if (!strcmp(b->label, n + 6)) return b;
        return NULL;
    }
    list_for_each(b, &all_blkdevs, link) if (!strcmp(b->name, n)) return b;
    return NULL;
}

static void add_part(struct blkdev *d, int no, u64 start, u64 n, const u8 *type, const u8 *guid, const char *label) {
    struct blkdev *p = kzalloc(sizeof(*p));
    if (!p) return;
    int l = strlen(d->name);
    snprintf(
        p->name, sizeof(p->name), d->name[l - 1] >= '0' && d->name[l - 1] <= '9' ? "%.20sp%d" : "%.20s%d", d->name, no);
    strlcpy(p->model, d->model, sizeof(p->model));
    p->parent = d;
    p->start = start;
    p->sectors = n;
    p->sector_size = d->sector_size;
    p->max_sectors = d->max_sectors;
    p->readonly = d->readonly;
    p->removable = d->removable;
    p->partno = no;
    p->free = free_part;
    if (type) memcpy(p->type_guid, type, 16);
    if (guid) memcpy(p->part_guid, guid, 16);
    if (label) strlcpy(p->label, label, sizeof(p->label));
    blkdev_register(p);
}

int blkdev_scan_partitions(struct blkdev *bd) {
    struct blkdev *p;
    list_for_each(p, &all_blkdevs, link) if (p->parent == bd && p->users) return -EBUSY;
again:
    list_for_each(p, &all_blkdevs, link) if (p->parent == bd) {
        blkdev_unregister(p);
        goto again;
    }
    u8 *b = kmalloc(16 * KB + 4096);
    if (!b) return -ENOMEM;
    int found = 0;
    u32 ss = bd->sector_size;
    if (bd->sectors < 64 || !strncmp(bd->name, "cd", 2) || !strncmp(bd->name, "sr", 2) || blk_read(bd, 0, b, ss) ||
        b[510] != 0x55 || b[511] != 0xAA)
        goto out;
    u8 *h = kmalloc(ss);
    if (h && !blk_read(bd, ss, h, ss) && !memcmp(h, "EFI PART", 8)) {
        u64 lba = *(u64 *)(h + 72);
        u32 num = *(u32 *)(h + 80), sz = *(u32 *)(h + 84);
        if (sz >= 128 && sz <= 512 && num <= 256 && !blk_read(bd, lba * ss, b, MIN(num * sz, (u32)(16 * KB))))
            for (u32 i = 0; i < num && (i + 1) * sz <= 16 * KB; i++) {
                u8 *e = b + i * sz;
                static const u8 z[16];
                if (!memcmp(e, z, 16)) continue;
                u64 s = *(u64 *)(e + 32), l = *(u64 *)(e + 40);
                char lab[37];
                for (int k = 0; k < 36; k++) lab[k] = e[56 + k * 2];
                lab[36] = 0;
                if (s <= l && l < bd->sectors) {
                    add_part(bd, i + 1, s, l - s + 1, e, e + 16, lab);
                    found++;
                }
            }
    } else {
        for (int i = 0; i < 4; i++) {
            u8 *e = b + 446 + i * 16;
            u32 s = *(u32 *)(e + 8), n = *(u32 *)(e + 12);
            if (e[4] && e[4] != 0xEE && n && (u64)s + n <= bd->sectors && !(s == 0 && n == bd->sectors)) {
                add_part(bd, i + 1, s, n, NULL, NULL, NULL);
                found++;
            }
        }
    }
    kfree(h);

out:
    kfree(b);
    return found;
}

static void take_label(char *to, const u8 *from, int n) {
    if (!to) return;
    n = MIN(n, 39);
    while (n && (from[n - 1] == ' ' || !from[n - 1])) n--;
    if (n) {
        memcpy(to, from, n);
        to[n] = 0;
    }
}

// Name of the file system on a device ("" = unknown). label (40 bytes, may be NULL) is replaced if the file system has
// one.
const char *blkdev_fstype(struct blkdev *bd, char *label) {
    u64 size = bd->sectors * bd->sector_size;
    const char *t = "";
    u8 *b = kmalloc(4096);
    if (!b) return t;
    if (blk_read(bd, 0, b, 4096)) goto out;
    if (!memcmp(b, "VECFS01", 8)) {
        t = "vecfs";
        take_label(label, (u8 *)((struct vecfs_super *)b)->label, strnlen(((struct vecfs_super *)b)->label, 32));
        goto out;
    }
    if (!memcmp(b, "VECCRYPT", 8)) {
        t = "veccrypt";
        goto out;
    }
    if (!memcmp(b + 3, "NTFS", 4)) {
        t = "ntfs";
        goto out;
    }
    if (!memcmp(b + 3, "EXFAT", 5)) {
        t = "exfat";
        goto out;
    }
    if (b[510] == 0x55 && b[511] == 0xAA && (!memcmp(b + 82, "FAT32", 5) || !memcmp(b + 54, "FAT1", 4))) {
        const u8 *l = b + (b[82] == 'F' && b[83] == 'A' ? 71 : 43);
        t = "vfat";
        if (memcmp(l, "NO NAME", 7)) take_label(label, l, 11);
        goto out;
    }
    if (size > 34 * KB && !blk_read(bd, 32 * KB, b, 4096) && !memcmp(b + 1, "CD001", 5)) {
        t = "iso9660";
        take_label(label, b + 40, 32);
        goto out;
    }
    if (size > 4096 && !blk_read(bd, 1024, b, 1024) && b[56] == 0x53 && b[57] == 0xEF) {
        t = "ext";
        take_label(label, b + 120, 16);
    }

out:
    kfree(b);
    return t;
}

// ---- /dev access --------------------------------------------------------------------------------
static ssize_t blk_fread(struct file *f, void *buf, size_t n, s64 *pos) {
    struct blkdev *bd = f->priv;
    u64 size = bd->sectors * bd->sector_size;
    if (*pos < 0) return -EINVAL;
    if ((u64)*pos >= size) return 0;
    n = MIN(n, size - *pos);
    int e = blk_bytes(bd, *pos, buf, n, false, true);
    if (e) return e;
    *pos += n;
    return n;
}

static ssize_t blk_fwrite(struct file *f, const void *buf, size_t n, s64 *pos) {
    struct blkdev *bd = f->priv;
    u64 size = bd->sectors * bd->sector_size;
    if (*pos < 0) return -EINVAL;
    if ((u64)*pos >= size) return -ENOSPC;
    n = MIN(n, size - *pos);
    int e = blk_bytes(bd, *pos, (void *)buf, n, true, true);
    if (e) return e;
    *pos += n;
    return n;
}

static s64 blk_lseek(struct file *f, s64 off, int wh) {
    struct blkdev *bd = f->priv;
    s64 b = wh == SEEK_SET ? 0 : wh == SEEK_CUR ? f->pos : (s64)(bd->sectors * bd->sector_size);
    return b + off < 0 ? -EINVAL : (f->pos = b + off);
}

static long blk_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct blkdev *bd = f->priv;
    switch (cmd) {
    case 0x80081272: return put_user((u64)(bd->sectors * bd->sector_size), (u64 *)arg);
    case 0x1268: return put_user((int)bd->sector_size, (int *)arg);
    case 0x1260: return put_user((u64)(bd->sectors * bd->sector_size / 512), (u64 *)arg);
    case 0x1261: return blk_flush(bd);
    case 0x125F: {
        int e = is_root() ? blkdev_scan_partitions(bd) : -EPERM;
        return e < 0 ? e : 0;
    }
    }
    return -ENOTTY;
}

// Nobody writes past a mounted file system. The whole disk can be opened: tools for partitions need that.
static int blk_open(struct file *f) {
    struct blkdev *bd = f->priv;
    if ((f->flags & O_ACCMODE) != O_RDONLY && written_to(bd, true)) return -EBUSY;
    bd->opens++;
    return 0;
}

static void blk_release(struct file *f) {
    struct blkdev *bd = f->priv;
    bd->opens--;
    blkdev_put(bd);
}

static const struct file_ops blk_fops = { .open = blk_open,
    .release = blk_release,
    .read = blk_fread,
    .write = blk_fwrite,
    .lseek = blk_lseek,
    .ioctl = blk_ioctl };

// ---- RAM and loop devices -----------------------------------------------------------------------
static int ram_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w) {
    u8 *m = (u8 *)bd->priv + lba * bd->sector_size;
    if (w) memcpy(m, (void *)buf, (u64)n * bd->sector_size);
    else memcpy((void *)buf, m, (u64)n * bd->sector_size);
    return 0;
}

struct blkdev *ramdisk_create(const char *name, void *data, u64 size, bool ro) {
    struct blkdev *b = kzalloc(sizeof(*b));
    if (!b) return NULL;
    strlcpy(b->name, name, sizeof(b->name));
    strlcpy(b->model, "RAM disk", sizeof(b->model));
    b->sector_size = 4096;
    b->sectors = size / 4096;
    b->max_sectors = 256;
    b->readonly = ro;
    b->rw = ram_rw;
    b->priv = data;
    blkdev_register(b);
    return b;
}

static int loop_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w) {
    s64 pos = lba * bd->sector_size;
    ssize_t want = (u64)n * bd->sector_size;
    ssize_t r = w ? kernel_write(bd->priv, (void *)buf, want, pos) : kernel_read(bd->priv, (void *)buf, want, pos);
    if (!w && r >= 0 && r < want) {
        memset((u8 *)buf + r, 0, want - r);
        return 0;
    }
    return r == want ? 0 : -EIO;
}

struct blkdev *loop_find(struct inode *image) {
    struct blkdev *b;
    list_for_each(b, &all_blkdevs, link) if (b->rw == loop_rw && image_of(b) == image) return b;
    return NULL;
}

static void loop_free(struct blkdev *bd) {
    file_put(bd->priv);
    kfree(bd);
}

static int loop_level(struct inode *i) {  // images inside images: how many are below this file
    int n = 0;
    for (struct blkdev *b = i->sb ? i->sb->bd : NULL; b;) {
        if (b->rw == loop_rw) {
            i = ((struct file *)b->priv)->inode;
            b = i->sb ? i->sb->bd : NULL;
            n++;
        } else b = b->parent;
    }
    return n;
}

struct blkdev *loop_create(struct file *f, const char *name) {
    if (loop_level(f->inode) > 3) return NULL;  // every level needs its share of the stack
    struct blkdev *b = kzalloc(sizeof(*b));
    char gpt[8] = "";
    if (!b) return NULL;
    if (name) strlcpy(b->name, name, sizeof(b->name));
    else {
        int n = 0;
        do snprintf(b->name, sizeof(b->name), "loop%d", n++);
        while (blkdev_find(b->name));
    }
    const char *base = f->dentry ? f->dentry->name : NULL;
    strlcpy(b->model, base && *base ? base : "Disk image", sizeof(b->model));
    if (f->inode->size >= 8 * KB) kernel_read(f, gpt, 8, 4096);
    b->sector_size = memcmp(gpt, "EFI PART", 8) ? 512 : 4096;  // the image of a disk with large sectors
    b->sectors = f->inode->size / b->sector_size;
    b->max_sectors = 256 * KB / b->sector_size;
    b->readonly = (f->flags & O_ACCMODE) == O_RDONLY;
    b->rw = loop_rw;
    b->priv = file_get(f);
    b->free = loop_free;
    blkdev_register(b);
    return b;
}

long loop_attach(int fd, bool readonly) {
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = -EINVAL;
    if (f->inode && S_ISREG(f->inode->mode) && f->inode->size >= 512 && (f->flags & O_ACCMODE) != O_WRONLY) {
        struct blkdev *b = loop_create(f, NULL);
        r = b ? (long)strtou64(b->name + 4, NULL, 10) : -ENOMEM;
        if (b && readonly) {
            struct blkdev *p;
            b->readonly = true;
            list_for_each(p, &all_blkdevs, link) if (p->parent == b) p->readonly = true;
        }
    }
    file_put(f);
    return r;
}

long loop_detach(int no) {
    char n[16];
    snprintf(n, sizeof(n), "loop%d", no);
    struct blkdev *b = blkdev_find(n);
    if (!b) return -ENODEV;
    if (blkdev_busy(b)) return -EBUSY;
    b->pins++;
    blk_flush(b);
    struct inode *i = ((struct file *)b->priv)->inode;
    if (!b->readonly && i->ops && i->ops->writeback) i->ops->writeback(i);
    return remove_idle(b);
}

// ---- VecCrypt: AES-256-XTS volumes unlocked with an Argon2id-stretched passphrase ---------------
struct crypt_hdr {
    char magic[8];
    u32 version, cipher, mem_kib, passes;
    u8 salt[32], uuid[16];
    u64 payload;
    u8 wrapped[64];  // random volume key, encrypted with the passphrase-derived key
    u8 tag[32];      // keyed BLAKE2b over everything above: detects wrong passphrases and tampering
} __packed;

struct cryptdev {
    struct aes_xts xts;
    struct blkdev *lower;
    u64 off;
    u8 *bounce;
};

static int crypt_kek(struct crypt_hdr *h, const char *pass, size_t len, u8 kek[64]) {
    return argon2id(pass, len, h->salt, 32, h->mem_kib, h->passes, kek, 64);
}

static void crypt_wrap(const u8 kek[64], const u8 in[64], u8 out[64]) {
    u8 ks[64];
    u32 k[8];
    memcpy(k, kek, 32);
    chacha20_block(k, 0, 0x5645435259505431UL, ks);
    for (int i = 0; i < 64; i++) out[i] = in[i] ^ ks[i];
    memset(ks, 0, 64);
}

static int crypt_seal(struct blkdev *bd, struct crypt_hdr *h, const char *pass, size_t len, const u8 key[64]) {
    u8 kek[64];
    random_bytes(h->salt, 32);
    int e = crypt_kek(h, pass, len, kek);
    if (e) return e;
    crypt_wrap(kek, key, h->wrapped);
    blake2b(h->tag, 32, h, offsetof(struct crypt_hdr, tag), kek + 32, 32);
    memset(kek, 0, 64);
    u8 *b = kzalloc(4096);
    if (!b) return -ENOMEM;
    memcpy(b, h, sizeof(*h));
    e = blk_write(bd, 0, b, 4096);
    kfree(b);
    return e ? e : blk_flush(bd);
}

static int crypt_open(struct blkdev *bd, struct crypt_hdr *h, const char *pass, size_t len, u8 key[64]) {
    u8 kek[64], tag[32], diff = 0;
    int e = blk_read(bd, 0, h, sizeof(*h));
    if (e) return e;
    if (memcmp(h->magic, "VECCRYPT", 8) || h->version != 1 || h->mem_kib > 1024 * 1024 || h->passes > 64)
        return -EINVAL;
    if ((e = crypt_kek(h, pass, len, kek))) return e;
    blake2b(tag, 32, h, offsetof(struct crypt_hdr, tag), kek + 32, 32);
    for (int i = 0; i < 32; i++) diff |= tag[i] ^ h->tag[i];  // constant time
    if (!diff) crypt_wrap(kek, h->wrapped, key);
    memset(kek, 0, 64);
    return diff ? -ENOKEY : 0;
}

bool crypt_probe(struct blkdev *bd) {
    char m[8];
    return !blk_read(bd, 0, m, 8) && !memcmp(m, "VECCRYPT", 8);
}

long crypt_format(const char *dev, const char *pass, size_t len) {
    struct blkdev *bd = blkdev_find(dev);
    if (!bd) return -ENODEV;
    if (blkdev_taken(bd, false)) return -EBUSY;
    bd->users++;  // nobody else may use it now, and it stays when somebody pulls it out
    struct crypt_hdr h = { .version = 1, .cipher = 1, .mem_kib = 32768, .passes = 4, .payload = MB };
    u8 key[64];
    memcpy(h.magic, "VECCRYPT", 8);
    random_bytes(h.uuid, 16);
    random_bytes(key, 64);
    int e = crypt_seal(bd, &h, pass, len, key);
    memset(key, 0, 64);
    bd->users--;
    blkdev_put(bd);
    return e;
}

long crypt_change_pass(const char *dev, const char *oldp, const char *newp) {
    struct blkdev *bd = blkdev_find(dev);
    struct crypt_hdr h;
    u8 key[64];
    if (!bd) return -ENODEV;
    bd->pins++;
    int e = crypt_open(bd, &h, oldp, strlen(oldp), key);
    if (!e) e = crypt_seal(bd, &h, newp, strlen(newp), key);
    memset(key, 0, 64);
    bd->pins--;
    blkdev_put(bd);
    return e;
}

static int crypt_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w) {
    struct cryptdev *c = bd->priv;
    u32 per = 4096 / c->lower->sector_size;
    u64 base = c->off / c->lower->sector_size;
    int e = 0;
    if (!w) {
        e = blk_rw(c->lower, base + lba * per, n * per, (void *)buf, false);
        for (u32 i = 0; !e && i < n; i++)
            aes_xts_crypt(&c->xts, lba + i, (u8 *)buf + i * 4096, (u8 *)buf + i * 4096, 4096, false);
        return e;
    }
    mutex_lock(&bd->lock);
    for (u32 i = 0; i < n; i++) aes_xts_crypt(&c->xts, lba + i, (u8 *)buf + i * 4096, c->bounce + i * 4096, 4096, true);
    e = blk_rw(c->lower, base + lba * per, n * per, c->bounce, true);
    mutex_unlock(&bd->lock);
    return e;
}

static void crypt_free(struct blkdev *bd) {
    struct cryptdev *c = bd->priv;
    struct blkdev *lower = c->lower;
    memset(&c->xts, 0, sizeof(c->xts));
    memset(c->bounce, 0, 256 * KB);
    barrier();
    kfree(c->bounce);
    kfree(c);
    kfree(bd);
    lower->users--;
    blkdev_put(lower);
}

long crypt_lock(const char *mapname) {
    struct blkdev *m = blkdev_find(mapname);
    if (!m || m->rw != crypt_rw) return -ENODEV;
    if (blkdev_busy(m)) return -EBUSY;
    m->pins++;
    blk_flush(m);
    return remove_idle(m);
}

static int crypt_flush(struct blkdev *bd) { return blk_flush(((struct cryptdev *)bd->priv)->lower); }

long crypt_unlock(const char *dev, const char *pass, size_t len, const char *mapname) {
    struct blkdev *bd = blkdev_find(dev);
    struct crypt_hdr h;
    u8 key[64];
    if (!bd) return -ENODEV;
    if (blkdev_find(mapname)) return -EEXIST;
    if (blkdev_taken(bd, false)) return -EBUSY;
    bd->users++;  // for the mapping, if there will be one
    struct cryptdev *c = NULL;
    struct blkdev *m = NULL;
    int e = crypt_open(bd, &h, pass, len, key);
    if (!e && blkdev_find(mapname)) e = -EEXIST;
    if (!e) {
        c = kzalloc(sizeof(*c));
        m = kzalloc(sizeof(*m));
        if (!c || !m || !(c->bounce = kmalloc(256 * KB))) e = -ENOMEM;
    }
    if (e) {
        memset(key, 0, 64);
        kfree(c);
        kfree(m);
        bd->users--;
        blkdev_put(bd);
        return e;
    }
    aes_xts_init(&c->xts, key);
    memset(key, 0, 64);
    c->lower = bd;
    c->off = h.payload;
    strlcpy(m->name, mapname, sizeof(m->name));
    strlcpy(m->model, "Encrypted volume", sizeof(m->model));
    m->sector_size = 4096;
    m->sectors = (bd->sectors * bd->sector_size - h.payload) / 4096;
    m->max_sectors = 64;
    m->rw = crypt_rw;
    m->flush = crypt_flush;
    m->priv = c;
    m->parent = bd;
    m->readonly = bd->readonly;
    m->removable = bd->removable;
    m->free = crypt_free;
    return blkdev_register(m);
}
