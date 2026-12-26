// SPDX-License-Identifier: GPL-3.0-or-later
// FAT12/16/32 with long file names, for EFI system partitions and removable media. Read and write.
#include "drivers.h"
#include "fs.h"
struct dentry *d_make_root(struct inode *i);
struct page *pagecache_fill(struct inode *i, u64 idx, const void *data);

#define CBLK   4096u
#define NCACHE 128

struct cblk {
    u64 no;
    u8 *data;
    bool valid, dirty;
    u32 used;
};

struct fat {
    struct blkdev *bd;
    struct super *sb;
    int bits;
    bool ro;
    // byte offsets
    u32 bps, csize, nfat, nclus, root_clus, root_len;
    u64 fat_off, fat_len, root_off, data_off, fsinfo;
    u32 hint, freec;
    bool freec_ok;
    u32 uid;
    struct mutex lock;
    struct cblk c[NCACHE];
    u32 tick;
    struct list nodes;
    u64 next_ino;
    int err;
    u32 lc, li, lk;  // last directory position looked up
};

// doff: 8.3 entry, dlfn: first entry of the set
struct fnode {
    struct list link;
    struct inode *i;
    u32 first, dclus, doff, dlfn;
    u32 ci, cc;
    bool gone;
};

#define FS(i) ((struct fat *)(i)->sb->priv)
#define FN(i) ((struct fnode *)(i)->priv)

// ---- metadata cache: FAT and directory sectors in 4 KB pieces, written back by sync -------------
static int cflush(struct fat *f, struct cblk *b) {
    if (!b->valid || !b->dirty) return 0;
    int e = blk_write(f->bd, b->no * CBLK, b->data, MIN((u64)CBLK, f->bd->sectors * f->bd->sector_size - b->no * CBLK));
    if (e) f->err = e;
    b->dirty = false;
    return e;
}

static u8 *cget(struct fat *f, u64 off, bool dirty) {  // pointer to the byte at off
    struct cblk *b = NULL, *old = &f->c[0];
    for (int i = 0; i < NCACHE; i++) {
        if (f->c[i].valid && f->c[i].no == off / CBLK) {
            b = &f->c[i];
            break;
        }
        if (!f->c[i].valid) {
            if (old->valid) old = &f->c[i];
        } else if (old->valid && f->c[i].used < old->used) old = &f->c[i];
    }
    if (!b) {
        b = old;
        cflush(f, b);
        b->valid = false;
        if (!b->data && !(b->data = kmalloc(CBLK))) return NULL;
        b->no = off / CBLK;
        u64 end = f->bd->sectors * f->bd->sector_size;
        if (b->no * CBLK >= end || blk_read(f->bd, b->no * CBLK, b->data, MIN((u64)CBLK, end - b->no * CBLK))) {
            f->err = -EIO;
            return NULL;
        }
        b->valid = true;
        b->dirty = false;
    }
    b->used = ++f->tick;
    b->dirty |= dirty;
    return b->data + off % CBLK;
}

static int rd(struct fat *f, u64 off, void *p, int n) {
    for (int d = 0; d < n;) {
        int c = MIN(n - d, (int)(CBLK - off % CBLK));
        u8 *b = cget(f, off, false);
        if (!b) return -EIO;
        memcpy((u8 *)p + d, b, c);
        d += c;
        off += c;
    }
    return 0;
}

static int wr(struct fat *f, u64 off, const void *p, int n) {
    for (int d = 0; d < n;) {
        int c = MIN(n - d, (int)(CBLK - off % CBLK));
        u8 *b = cget(f, off, true);
        if (!b) return -EIO;
        memcpy(b, (const u8 *)p + d, c);
        d += c;
        off += c;
    }
    return 0;
}

// File contents go straight to the disk. Clusters may be smaller than a cached piece, so a piece with a directory can
// also hold file data: keep it current.
static int dwrite(struct fat *f, u64 off, const void *p, u64 n) {
    for (int i = 0; i < NCACHE; i++) {
        struct cblk *b = &f->c[i];
        u64 s = b->no * CBLK, lo = MAX(s, off), hi = MIN(s + CBLK, off + n);
        if (b->valid && lo < hi) memcpy(b->data + (lo - s), (const u8 *)p + (lo - off), hi - lo);
    }
    return blk_write(f->bd, off, p, n);
}

// ---- cluster chains -----------------------------------------------------------------------------
#define FEND 0x0ffffff8u

static u32 fget(struct fat *f, u32 c) {
    u32 v = 0;
    if (c < 2 || c >= f->nclus + 2) return FEND;
    if (f->bits == 32) {
        if (rd(f, f->fat_off + c * 4, &v, 4)) return FEND;
        v &= 0x0fffffff;
        return v;
    }
    if (f->bits == 16) {
        if (rd(f, f->fat_off + c * 2, &v, 2)) return FEND;
        return v >= 0xfff8 ? FEND : v;
    }
    if (rd(f, f->fat_off + c + c / 2, &v, 2)) return FEND;
    v = c & 1 ? v >> 4 : v & 0xfff;
    return v >= 0xff8 ? FEND : v;
}

static void fset(struct fat *f, u32 c, u32 v) {
    u32 o = 0;
    for (u32 k = 0; k < f->nfat; k++) {
        u64 b = f->fat_off + k * f->fat_len;
        if (f->bits == 32) {
            rd(f, b + c * 4, &o, 4);
            v = (o & 0xf0000000) | (v & 0x0fffffff);
            wr(f, b + c * 4, &v, 4);
        } else if (f->bits == 16) wr(f, b + c * 2, &v, 2);
        else {
            rd(f, b + c + c / 2, &o, 2);
            o = c & 1 ? (o & 0xf) | (v << 4) : (o & 0xf000) | (v & 0xfff);
            wr(f, b + c + c / 2, &o, 2);
        }
    }
}

static u32 falloc(struct fat *f, u32 prev) {
    for (u32 n = 0; n < f->nclus; n++) {
        u32 c = 2 + (f->hint - 2 + n) % f->nclus;
        if (fget(f, c)) continue;
        fset(f, c, 0x0fffffff);
        if (prev) fset(f, prev, c);
        f->hint = c + 1 < f->nclus + 2 ? c + 1 : 2;
        if (f->freec) f->freec--;
        return c;
    }
    return 0;
}

static void ffree(struct fat *f, u32 c) {
    f->lk = 0;
    while (c >= 2 && c < f->nclus + 2) {
        u32 n = fget(f, c);
        fset(f, c, 0);
        f->freec++;
        if (n == c) break;
        c = n;
    }
}

static u64 cpos(struct fat *f, u32 c) { return f->data_off + (u64)(c - 2) * f->csize; }

static u32 seek(struct fat *f, struct fnode *n, u32 idx) {  // idx-th cluster, 0 if the chain is shorter
    u32 c = n->first, i = 0;
    if (!c) return 0;
    if (n->cc && idx >= n->ci) {
        c = n->cc;
        i = n->ci;
    }
    for (; i < idx; i++) {
        c = fget(f, c);
        if (c < 2 || c >= FEND) return 0;
    }
    n->ci = idx;
    n->cc = c;
    return c;
}

static int zero_cluster(struct fat *f, u32 c) {
    static const u8 z[512];
    for (u32 o = 0; o < f->csize; o += 512)
        if (wr(f, cpos(f, c) + o, z, 512)) return -EIO;
    return 0;
}

// ---- directories --------------------------------------------------------------------------------
static u64 dpos(struct fat *f, u32 dclus, u32 off) {               // disk position of a directory byte, 0 at the end
    if (!dclus) return off < f->root_len ? f->root_off + off : 0;  // fixed root directory of FAT12/16
    u32 idx = off / f->csize, c = dclus, i = 0;
    // directories are scanned in order
    if (f->lc == dclus && f->lk && idx >= f->li) {
        c = f->lk;
        i = f->li;
    }
    for (; i < idx; i++) {
        c = fget(f, c);
        if (c < 2 || c >= FEND) return 0;
    }
    f->lc = dclus;
    f->li = idx;
    f->lk = c;
    return cpos(f, c) + off % f->csize;
}

static int utf8_put(char *o, u32 c) {
    if (c < 0x80) {
        o[0] = c;
        return 1;
    }
    if (c < 0x800) {
        o[0] = 0xC0 | c >> 6;
        o[1] = 0x80 | (c & 63);
        return 2;
    }
    if (c < 0x10000) {
        o[0] = 0xE0 | c >> 12;
        o[1] = 0x80 | ((c >> 6) & 63);
        o[2] = 0x80 | (c & 63);
        return 3;
    }
    o[0] = 0xF0 | c >> 18;
    o[1] = 0x80 | ((c >> 12) & 63);
    o[2] = 0x80 | ((c >> 6) & 63);
    o[3] = 0x80 | (c & 63);
    return 4;
}

static int to_utf16(const char *s, int n, u16 *o, int max) {
    int k = 0;
    for (int i = 0; i < n;) {
        u8 b = s[i++];
        u32 c = b;
        int more = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
        if (more) {
            c = b & (0x3f >> more);
            while (more-- && i < n) c = c << 6 | (s[i++] & 63);
        }
        if (k + 2 > max) return -1;
        if (c >= 0x10000) {
            c -= 0x10000;
            o[k++] = 0xD800 | c >> 10;
            o[k++] = 0xDC00 | (c & 0x3ff);
        } else o[k++] = c;
    }
    return k;
}

// one decoded entry
struct dent {
    u8 e[32];
    char name[780];
    int len;
    u32 off, start;
};

static u8 sum8(const u8 *n) {
    u8 s = 0;
    for (int i = 0; i < 11; i++) s = ((s & 1) << 7) + (s >> 1) + n[i];
    return s;
}

// Reads the entry at or after *off. 1: found, 0: end of directory, < 0: error.
static int dnext(struct fat *f, u32 dclus, u32 *off, struct dent *d) {
    u16 lfn[261];
    int have = 0, total = 0;
    u8 csum = 0;
    u32 start = *off;
    for (;; *off += 32) {
        u64 p = dpos(f, dclus, *off);
        if (!p) return 0;
        if (rd(f, p, d->e, 32)) return -EIO;
        if (!d->e[0]) return 0;
        if (d->e[0] == 0xE5) {
            total = 0;
            continue;
        }
        if (d->e[11] == 0x0F) {
            int seq = d->e[0] & 0x1f;
            static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
            if (d->e[0] & 0x40) {
                total = seq;
                have = 0;
                csum = d->e[13];
                start = *off;
                memset(lfn, 0, sizeof(lfn));
            }
            if (seq < 1 || seq > 20 || !total || d->e[13] != csum) {
                total = 0;
                continue;
            }
            for (int i = 0; i < 13; i++) {
                u16 c = d->e[at[i]] | d->e[at[i] + 1] << 8;
                lfn[(seq - 1) * 13 + i] = c == 0xffff ? 0 : c;
            }
            have++;
            continue;
        }
        // volume label
        if (d->e[11] & 8) {
            total = 0;
            continue;
        }
        break;
    }
    d->off = *off;
    *off += 32;
    if (total && have == total && sum8(d->e) == csum) {
        d->len = 0;
        d->start = start;
        for (int i = 0; i < 260 && lfn[i]; i++) {
            u32 c = lfn[i];
            if ((c & 0xfc00) == 0xd800 && (lfn[i + 1] & 0xfc00) == 0xdc00) {
                c = 0x10000 + ((c & 0x3ff) << 10 | (lfn[i + 1] & 0x3ff));
                i++;
            }
            d->len += utf8_put(d->name + d->len, c);
        }
    } else {
        int n = 0;
        d->start = d->off;
        for (int i = 0; i < 8 && d->e[i] != ' '; i++) {
            u8 c = i == 0 && d->e[0] == 5 ? 0xE5 : d->e[i];
            if ((d->e[12] & 8) && c >= 'A' && c <= 'Z') c += 32;
            d->name[n++] = c < 0x80 ? c : '_';
        }
        if (d->e[8] != ' ') {
            d->name[n++] = '.';
            for (int i = 8; i < 11 && d->e[i] != ' '; i++) {
                u8 c = d->e[i];
                if ((d->e[12] & 16) && c >= 'A' && c <= 'Z') c += 32;
                d->name[n++] = c < 0x80 ? c : '_';
            }
        }
        d->len = n;
    }
    d->name[d->len] = 0;
    return 1;
}

static bool same(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return true;
}

static int dfind(struct fat *f, u32 dclus, const char *name, int len, struct dent *d) {
    u32 off = 0;
    int r;
    while ((r = dnext(f, dclus, &off, d)) > 0)
        if (d->len == len && same(d->name, name, len)) return 1;
    return r;
}

static struct timespec from_dos(u16 date, u16 time) {
    int y = 1980 + (date >> 9), m = (date >> 5) & 15, dd = date & 31;
    struct timespec t = { 0 };
    if (!date || !m) return t;
    y -= m <= 2;
    s64 era = y / 400;
    u32 yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + dd - 1,
        doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    t.tv_sec = (era * 146097 + doe - 719468) * 86400 + (time >> 11) * 3600 + ((time >> 5) & 63) * 60 + (time & 31) * 2;
    return t;
}

static void to_dos(s64 t, u16 *date, u16 *time) {
    if (t < 315532800) t = 315532800;
    s64 z = t / 86400 + 719468, era = z / 146097;
    u32 s = t % 86400, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365,
        doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    u32 d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    s64 y = yoe + era * 400 + (m <= 2);
    *date = (y - 1980) << 9 | m << 5 | d;
    *time = (s / 3600) << 11 | (s / 60 % 60) << 5 | (s % 60) / 2;
}

static const struct inode_ops fat_ops;

static struct inode *node(struct super *sb, u32 dclus, struct dent *d) {  // the one inode for a directory entry
    struct fat *f = sb->priv;
    struct fnode *n;
    if (d)
        list_for_each(n, &f->nodes,
            link) if (!n->gone && n->dclus == dclus && n->doff == d->off && n->i->ino != 1) return iget(n->i);
    struct inode *i = inode_new(sb);
    n = kzalloc(sizeof(*n));
    if (!i || !n) {
        kfree(n);
        if (i) iput(i);
        return NULL;
    }
    i->priv = n;
    n->i = i;
    i->ops = &fat_ops;
    i->ino = ++f->next_ino;
    i->uid = i->gid = f->uid;
    i->nlink = 1;
    if (d) {
        bool dir = d->e[11] & 0x10;
        n->first = (d->e[26] | d->e[27] << 8) | (f->bits == 32 ? (u32)(d->e[20] | d->e[21] << 8) << 16 : 0);
        n->dclus = dclus;
        n->doff = d->off;
        n->dlfn = d->start;
        i->mode = dir ? S_IFDIR | 0755 : S_IFREG | (d->e[11] & 1 ? 0555 : 0755);
        if (dir) i->nlink = 2;
        i->size = dir ? 0 : *(u32 *)(d->e + 28);
        i->mtime = i->ctime = i->atime = from_dos(d->e[24] | d->e[25] << 8, d->e[22] | d->e[23] << 8);
    } else {
        i->mode = S_IFDIR | 0755;
        i->nlink = 2;
        n->first = f->root_clus;
    }
    i->blocks = DIV_ROUND_UP(i->size, (u64)f->csize) * (f->csize / 512);
    list_add(&f->nodes, &n->link);
    return i;
}

static int update_entry(struct inode *i) {  // size, first cluster and time of an existing entry
    struct fat *f = FS(i);
    struct fnode *n = FN(i);
    u8 e[32];
    u16 dt, tm;
    if (n->gone || i->ino == 1) return 0;
    u64 p = dpos(f, n->dclus, n->doff);
    if (!p || rd(f, p, e, 32)) return -EIO;
    to_dos(i->mtime.tv_sec, &dt, &tm);
    *(u16 *)(e + 22) = tm;
    *(u16 *)(e + 24) = dt;
    *(u16 *)(e + 18) = dt;
    *(u16 *)(e + 26) = n->first;
    *(u16 *)(e + 20) = f->bits == 32 ? n->first >> 16 : 0;
    *(u32 *)(e + 28) = S_ISDIR(i->mode) ? 0 : i->size;
    if (!S_ISDIR(i->mode)) e[11] = (e[11] & ~1) | (i->mode & 0200 ? 0 : 1) | 0x20;
    return wr(f, p, e, 32);
}

static bool short_ok(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("!#$%&'()-@^_`{}~", c);
}

// Writes a set of long-name entries plus the 8.3 entry e into a directory; returns its position in *off and *start.
static int dinsert(struct fat *f, u32 dclus, const char *name, int len, u8 *e, u32 *off, u32 *start) {
    u16 w[256];
    int wl = to_utf16(name, len, w, 255), dot = -1, b = 0, x = 0;
    bool lossy = false;
    if (wl <= 0 || name[len - 1] == '.' || name[len - 1] == ' ') return -EINVAL;
    for (int i = 0; i < len; i++)
        if ((u8)name[i] < 32 || strchr("\"*/:<>?\\|", name[i])) return -EINVAL;
    memset(e, ' ', 11);
    for (int i = len - 1; i > 0 && dot < 0; i--)
        if (name[i] == '.') dot = i;
    for (int i = 0; i < (dot < 0 ? len : dot); i++) {
        char c = name[i], u = c >= 'a' && c <= 'z' ? c - 32 : c;
        if (u != c) lossy = true;
        if (!short_ok(u)) {
            lossy = true;
            if (u == ' ' || u == '.') continue;
            u = '_';
        }
        if (b < 8) e[b++] = u;
        else lossy = true;
    }
    for (int i = dot + 1; dot >= 0 && i < len; i++) {
        char c = name[i], u = c >= 'a' && c <= 'z' ? c - 32 : c;
        if (u != c) lossy = true;
        if (!short_ok(u)) {
            lossy = true;
            u = '_';
        }
        if (x < 3) e[8 + x++] = u;
        else lossy = true;
    }
    if (!b) {
        e[0] = '_';
        b = 1;
        lossy = true;
    }
    int nl = lossy ? DIV_ROUND_UP(wl, 13) : 0;
    if (lossy)
        for (u32 k = 1; k < 1000000; k++) {  // find a free NAME~N
            char t[10];
            int tl = snprintf(t, sizeof(t), "~%u", k);
            u8 s[11];
            struct dent *d;
            u32 o = 0;
            bool hit = false;
            int r;
            memcpy(s, e, 11);
            memcpy(s + MIN(b, 8 - tl), t, tl);
            if (!(d = kmalloc(sizeof(*d)))) return -ENOMEM;
            while ((r = dnext(f, dclus, &o, d)) > 0)
                if (!memcmp(d->e, s, 11)) {
                    hit = true;
                    break;
                }
            kfree(d);
            if (r < 0) return r;
            if (!hit) {
                memcpy(e, s, 11);
                break;
            }
            // large directories: jump ahead
            if (k == 9) {
                u32 h = 2166136261u;
                for (int i = 0; i < len; i++) h = (h ^ (u8)name[i]) * 16777619u;
                k = 100 + h % 89999;
            }
        }
    int need = nl + 1, run = 0;
    u32 o = 0, at = 0;
    u64 p;
    bool end = false;
    for (;; o += 32) {  // a run of free slots
        p = dpos(f, dclus, o);
        if (!p) {
            if (!dclus) return -ENOSPC;
            u32 last = dclus, nx;
            while ((nx = fget(f, last)) >= 2 && nx < FEND) last = nx;
            u32 c = falloc(f, last);
            if (!c) return -ENOSPC;
            if (zero_cluster(f, c)) return -EIO;
            p = dpos(f, dclus, o);
            if (!p) return -EIO;
            end = true;
        }
        u8 c0;
        if (rd(f, p, &c0, 1)) return -EIO;
        if (!c0) end = true;
        if (end || c0 == 0xE5) {
            if (!run++) at = o;
            if (run == need) break;
        } else run = 0;
        if (o >= 65536 * 32 - 32) return -ENOSPC;
    }
    u8 cs = sum8(e);
    *start = at;
    for (int k = nl; k >= 1; k--, at += 32) {
        static const u8 pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        u8 l[32] = { 0 };
        l[0] = k | (k == nl ? 0x40 : 0);
        l[11] = 0x0F;
        l[13] = cs;
        for (int i = 0; i < 13; i++) {
            int q = (k - 1) * 13 + i;
            u16 c = q < wl ? w[q] : q == wl ? 0 : 0xffff;
            l[pos[i]] = c;
            l[pos[i] + 1] = c >> 8;
        }
        if (wr(f, dpos(f, dclus, at), l, 32)) return -EIO;
    }
    *off = at;
    return wr(f, dpos(f, dclus, at), e, 32);
}

static void dremove(struct fat *f, u32 dclus, u32 start, u32 off) {
    u8 x = 0xE5;
    for (u32 o = start; o <= off; o += 32) {
        u64 p = dpos(f, dclus, o);
        if (p) wr(f, p, &x, 1);
    }
}

// ---- inode operations ---------------------------------------------------------------------------
#define LOCK(i)   mutex_lock(&FS(i)->lock)
#define UNLOCK(i) mutex_unlock(&FS(i)->lock)

static int f_lookup(struct inode *dir, const char *name, int len, struct inode **out) {
    struct dent *d = kmalloc(sizeof(*d));
    int r;
    if (!d) return -ENOMEM;
    LOCK(dir);
    r = dfind(FS(dir), FN(dir)->first, name, len, d);
    if (r > 0) r = (*out = node(dir->sb, FN(dir)->first, d)) ? 0 : -ENOMEM;
    else if (!r) r = -ENOENT;
    UNLOCK(dir);
    kfree(d);
    return r;
}

static int f_create(
    struct inode *dir, const char *name, int len, u32 mode, u64 rdev, const char *target, struct inode **out) {
    struct fat *f = FS(dir);
    struct dent *d;
    u8 e[32] = { 0 };
    u16 dt, tm;
    int r;
    u32 c = 0;
    (void)rdev;
    if (target || (!S_ISDIR(mode) && !S_ISREG(mode))) return -EPERM;
    if (!(d = kzalloc(sizeof(*d)))) return -ENOMEM;
    LOCK(dir);
    to_dos(now_timespec().tv_sec, &dt, &tm);
    if (S_ISDIR(mode)) {
        if (!(c = falloc(f, 0))) {
            r = -ENOSPC;
            goto out;
        }
        if ((r = zero_cluster(f, c))) goto out;
        u32 up = FN(dir)->first;
        if (up == f->root_clus) up = 0;
        for (int k = 0; k < 2; k++) {
            u8 x[32] = { 0 };
            u32 t = k ? up : c;
            memset(x, ' ', 11);
            x[0] = '.';
            if (k) x[1] = '.';
            x[11] = 0x10;
            *(u16 *)(x + 22) = tm;
            *(u16 *)(x + 24) = dt;
            *(u16 *)(x + 26) = t;
            *(u16 *)(x + 20) = t >> 16;
            wr(f, cpos(f, c) + k * 32, x, 32);
        }
    }
    e[11] = S_ISDIR(mode) ? 0x10 : 0x20;
    *(u16 *)(e + 14) = *(u16 *)(e + 22) = tm;
    *(u16 *)(e + 16) = *(u16 *)(e + 18) = *(u16 *)(e + 24) = dt;
    *(u16 *)(e + 26) = c;
    *(u16 *)(e + 20) = c >> 16;
    r = dinsert(f, FN(dir)->first, name, len, e, &d->off, &d->start);
    if (r) {
        if (c) ffree(f, c);
        goto out;
    }
    memcpy(d->e, e, 32);
    r = (*out = node(dir->sb, FN(dir)->first, d)) ? 0 : -ENOMEM;

out:
    UNLOCK(dir);
    kfree(d);
    return r;
}

static bool empty(struct fat *f, u32 clus) {
    struct dent *d = kmalloc(sizeof(*d));
    u32 o = 0;
    bool e = true;
    while (d && dnext(f, clus, &o, d) > 0)
        if (strcmp(d->name, ".") && strcmp(d->name, "..")) {
            e = false;
            break;
        }
    kfree(d);
    return e;
}

static int f_unlink(struct inode *dir, const char *name, int len, struct inode *v) {
    struct fat *f = FS(dir);
    struct fnode *n = FN(v);
    (void)name;
    (void)len;
    LOCK(dir);
    if (S_ISDIR(v->mode) && !empty(f, n->first)) {
        UNLOCK(dir);
        return -ENOTEMPTY;
    }
    dremove(f, n->dclus, n->dlfn, n->doff);
    // clusters go when the last user closes it
    n->gone = true;
    v->nlink = 0;
    UNLOCK(dir);
    return 0;
}

static int f_rename(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *i,
    struct inode *victim) {
    struct fat *f = FS(od);
    struct fnode *n = FN(i);
    u8 e[32];
    u32 off, start;
    int r;
    (void)on;
    (void)ol;
    LOCK(od);
    if (victim) {
        if (S_ISDIR(victim->mode) && !empty(f, FN(victim)->first)) {
            r = -ENOTEMPTY;
            goto out;
        }
        dremove(f, FN(victim)->dclus, FN(victim)->dlfn, FN(victim)->doff);
        FN(victim)->gone = true;
        victim->nlink = 0;
    }
    u64 p = dpos(f, n->dclus, n->doff);
    if (!p || rd(f, p, e, 32)) {
        r = -EIO;
        goto out;
    }
    if ((r = dinsert(f, FN(nd)->first, nn, nl, e, &off, &start))) goto out;
    dremove(f, n->dclus, n->dlfn, n->doff);
    n->dclus = FN(nd)->first;
    n->doff = off;
    n->dlfn = start;
    if (S_ISDIR(i->mode) && od != nd) {
        u32 up = FN(nd)->first == f->root_clus ? 0 : FN(nd)->first;
        u8 x[32];
        u64 q = cpos(f, n->first) + 32;
        rd(f, q, x, 32);
        *(u16 *)(x + 26) = up;
        *(u16 *)(x + 20) = up >> 16;
        wr(f, q, x, 32);
    }

out:
    UNLOCK(od);
    return r;
}

static int f_readdir(struct inode *dir, struct dirctx *c) {
    struct fat *f = FS(dir);
    struct dent *d = kmalloc(sizeof(*d));
    u32 off = c->pos;
    int r;
    if (!d) return -ENOMEM;
    LOCK(dir);
    while ((r = dnext(f, FN(dir)->first, &off, d)) > 0) {
        if (!strcmp(d->name, ".") || !strcmp(d->name, "..")) continue;
        if (c->emit(c, d->name, MIN(d->len, 255), ((u64)FN(dir)->first << 20 | d->off / 32) + 2,
                d->e[11] & 0x10 ? 4 : 8, off)) {
            r = 0;
            break;
        }
        c->pos = off;
    }
    UNLOCK(dir);
    kfree(d);
    return r;
}

static int f_readpage(struct inode *i, u64 idx, struct page *pg) {
    struct fat *f = FS(i);
    struct fnode *n = FN(i);
    u8 *v = page_virt(pg);
    u64 at = idx * 4096;
    int r = 0;
    memset(v, 0, 4096);
    if (at >= i->size) return 0;
    LOCK(i);
    u32 clu = seek(f, n, at / f->csize);
    // Read as much of the contiguous run as is useful, up to 64 KB, and keep the rest as read-ahead.
    u64 want = MIN((u64)64 * KB, ALIGN_UP(i->size, 512) - at), got = f->csize - at % f->csize;
    u32 c = clu;
    if (clu) {
        while (got < want) {
            u32 x = fget(f, c);
            if (x != c + 1) break;
            c = x;
            got += f->csize;
        }
        want = MIN(want, got);
    }
    if (!clu) r = 0;
    else if (want >= 4096) {
        u8 *b = want > 4096 ? kmalloc(64 * KB) : NULL;
        u64 pos = cpos(f, clu) + at % f->csize;
        if (b) {
            want &= ~4095UL;
            r = blk_read(f->bd, pos, b, want);
            if (!r) {
                memcpy(v, b, 4096);
                for (u64 o = 4096; o < want && at + o + 4096 <= i->size; o += 4096)
                    pagecache_fill(i, idx + o / 4096, b + o);
            }
            kfree(b);
        } else r = blk_read(f->bd, pos, v, 4096);
    } else
        for (u64 o = 0; o < 4096 && at + o < i->size && !r;) {  // small or fragmented clusters
            u32 q = seek(f, n, (at + o) / f->csize), l = MIN(4096 - o, f->csize - (at + o) % f->csize);
            if (q) r = blk_read(f->bd, cpos(f, q) + (at + o) % f->csize, v + o, l);
            o += l;
        }
    if (!r && i->size - at < 4096) memset(v + (i->size - at), 0, 4096 - (i->size - at));
    UNLOCK(i);
    return r;
}

static int grow(struct inode *i, u64 size) {  // caller holds the lock
    struct fat *f = FS(i);
    struct fnode *n = FN(i);
    u32 want = DIV_ROUND_UP(size, (u64)f->csize), have = DIV_ROUND_UP(i->size, (u64)f->csize);
    if (size > 0xffffffffUL) return -EFBIG;
    u32 last = have ? seek(f, n, have - 1) : 0;
    for (u32 k = have; k < want; k++) {
        u32 c = falloc(f, last);
        if (!c) {
            if (last) {
                u32 x = fget(f, last);
                if (x < FEND) {
                    fset(f, last, 0x0fffffff);
                    ffree(f, x);
                }
            }
            return -ENOSPC;
        }
        if (!last) n->first = c;
        last = c;
    }
    n->cc = 0;
    return 0;
}

static int wipe(struct inode *i, u64 a, u64 b) {  // FAT has no holes: write zeros
    struct fat *f = FS(i);
    static const u8 z[512];
    int r = 0;
    while (a < b && !r) {
        u32 q = seek(f, FN(i), a / f->csize), l = MIN(MIN(b - a, 512 - a % 512), (u64)f->csize);
        if (!q) return -EIO;
        r = dwrite(f, cpos(f, q) + a % f->csize, z, l);
        a += l;
    }
    return r;
}

static int f_write_begin(struct inode *i, u64 pos, u64 len) {
    LOCK(i);
    int r = 0;
    u64 old = i->size;
    if (pos + len > old) {
        r = grow(i, pos + len);
        if (!r && pos > old) r = wipe(i, old, pos);
    }
    UNLOCK(i);
    return r;
}

static int f_truncate(struct inode *i, u64 size) {
    struct fat *f = FS(i);
    struct fnode *n = FN(i);
    u64 old = i->size;
    int r = 0;
    LOCK(i);
    if (size > old) {
        r = grow(i, size);
        if (!r) r = wipe(i, old, size);
    } else {
        u32 keep = DIV_ROUND_UP(size, (u64)f->csize);
        n->cc = 0;
        if (!keep) {
            ffree(f, n->first);
            n->first = 0;
        } else {
            u32 l = seek(f, n, keep - 1);
            if (l) {
                u32 x = fget(f, l);
                if (x < FEND) {
                    fset(f, l, 0x0fffffff);
                    ffree(f, x);
                }
            }
        }
        n->cc = 0;
    }
    if (!r) {
        i->size = size;
        i->mtime = now_timespec();
        r = update_entry(i);
    }
    UNLOCK(i);
    return r;
}

static int f_writeback(struct inode *i) {
    struct fat *f = FS(i);
    u64 idx = 0;
    struct page *p;
    int r = 0;
    u8 *b;
    if (FN(i)->gone) return 0;
    if (!(b = kmalloc(64 * KB))) return -ENOMEM;
    LOCK(i);
#define NEED(at) MIN(4096UL, ALIGN_UP(i->size - (at), 512))  // bytes of a page that exist on disk
    while (!r && (p = radix_next(&i->pages, &idx))) {
        u64 at = idx * 4096, len = 0;
        if (!(p->flags & PG_DIRTY)) {
            idx++;
            continue;
        }
        if (at >= i->size) {
            page_clean(p);
            idx++;
            continue;
        }
        u32 q = seek(f, FN(i), at / f->csize), c = q;
        u64 run = f->csize - at % f->csize;
        // contiguous bytes on disk
        while (q && run < 64 * KB) {
            u32 x = fget(f, c);
            if (x != c + 1) break;
            c = x;
            run += f->csize;
        }
        while (q && p && (p->flags & PG_DIRTY) && at + len < i->size && len + 4096 <= 64 * KB &&
            len + NEED(at + len) <= run) {
            memcpy(b + len, page_virt(p), 4096);
            page_clean(p);
            len += 4096;
            p = radix_get(&i->pages, idx + len / 4096);
        }
        if (len) r = dwrite(f, cpos(f, q) + at % f->csize, b, MIN(len, ALIGN_UP(i->size - at, 512)));
        else {  // one page spread over scattered clusters
            memcpy(b, page_virt(p), 4096);
            page_clean(p);
            len = 4096;
            for (u64 o = 0; o < NEED(at) && !r;) {
                u32 y = seek(f, FN(i), (at + o) / f->csize);
                u64 l = MIN(NEED(at) - o, f->csize - (at + o) % f->csize);
                r = y ? dwrite(f, cpos(f, y) + (at + o) % f->csize, b + o, l) : -EIO;
                o += l;
            }
        }
        idx += len / 4096;
    }
    if (!r) r = update_entry(i);
    UNLOCK(i);
    kfree(b);
    return r;
}

static void f_evict(struct inode *i) {
    struct fat *f = FS(i);
    struct fnode *n = FN(i);
    if (!n || (i->flags & INO_DIRTY)) return;
    LOCK(i);
    if (n->gone && !i->sb->readonly) ffree(f, n->first);
    list_del(&n->link);
    UNLOCK(i);
    i->priv = NULL;
    kfree(n);
}

static void f_dirty(struct inode *i) { inode_mark_dirty(i); }
static const struct inode_ops fat_ops = { .lookup = f_lookup,
    .create = f_create,
    .unlink = f_unlink,
    .rename = f_rename,
    .readdir = f_readdir,
    .readpage = f_readpage,
    .writeback = f_writeback,
    .write_begin = f_write_begin,
    .truncate = f_truncate,
    .evict = f_evict,
    .dirty = f_dirty };

static int f_sync(struct super *sb) {
    struct fat *f = sb->priv;
    bool any = false;
    f->err = 0;
    mutex_lock(&f->lock);
    for (int i = 0; i < NCACHE; i++) any |= f->c[i].valid && f->c[i].dirty;
    if (any && f->fsinfo && f->freec_ok) {
        u32 v[2] = { f->freec, f->hint };
        wr(f, f->fsinfo + 488, v, 8);
    }
    for (int i = 0; i < NCACHE; i++) cflush(f, &f->c[i]);
    if (any) blk_flush(f->bd);
    mutex_unlock(&f->lock);
    return f->err;
}

static int f_statfs(struct super *sb, struct statfs *st) {
    struct fat *f = sb->priv;
    mutex_lock(&f->lock);
    if (!f->freec_ok) {
        f->freec = 0;
        for (u32 c = 2; c < f->nclus + 2; c++)
            if (!fget(f, c)) f->freec++;
        f->freec_ok = true;
    }
    mutex_unlock(&f->lock);
    st->f_type = 0x4d44;
    st->f_bsize = st->f_frsize = f->csize;
    st->f_blocks = f->nclus;
    st->f_bfree = st->f_bavail = f->freec;
    st->f_namelen = 255;
    return 0;
}

static void f_umount(struct super *sb) {
    struct fat *f = sb->priv;
    if (!sb->readonly) f_sync(sb);
    for (int i = 0; i < NCACHE; i++) kfree(f->c[i].data);
    kfree(f);
    sb->priv = NULL;
}

struct super *fat_mount(struct blkdev *bd, bool ro, const char *opts, int *err) {
    struct super *sb = kzalloc(sizeof(*sb));
    struct fat *f = kzalloc(sizeof(*f));
    u8 *b = kmalloc(512);
    *err = -ENOMEM;
    if (!sb || !f || !b) goto fail;
    *err = -EINVAL;
    if (blk_read(bd, 0, b, 512) || b[510] != 0x55 || b[511] != 0xAA) goto fail;
    f->bps = b[11] | b[12] << 8;
    u32 spc = b[13], rsvd = b[14] | b[15] << 8, rents = b[17] | b[18] << 8, tot = b[19] | b[20] << 8,
        fsz = b[22] | b[23] << 8;
    f->nfat = b[16];
    if (!tot) tot = *(u32 *)(b + 32);
    bool f32 = !fsz;
    if (f32) fsz = *(u32 *)(b + 36);
    if (f->bps < 512 || f->bps > 4096 || (f->bps & (f->bps - 1)) || !spc || (spc & (spc - 1)) || !f->nfat || !fsz ||
        !rsvd)
        goto fail;
    f->csize = f->bps * spc;
    f->fat_off = (u64)rsvd * f->bps;
    f->fat_len = (u64)fsz * f->bps;
    f->root_off = f->fat_off + f->nfat * f->fat_len;
    f->root_len = ALIGN_UP(rents * 32, f->bps);
    f->data_off = f->root_off + f->root_len;
    if (tot <= f->data_off / f->bps) goto fail;
    f->nclus = (tot - f->data_off / f->bps) / spc;
    f->bits = f32 ? 32 : f->nclus < 4085 ? 12 : 16;
    f->nclus = MIN((u64)f->nclus, f->fat_len * 8 / f->bits - 2);
    f->hint = 2;
    if (f32) {
        f->root_clus = *(u32 *)(b + 44);
        u32 fi = b[48] | b[49] << 8;
        if (fi && fi != 0xffff && !blk_read(bd, (u64)fi * f->bps, b, 512) && *(u32 *)b == 0x41615252 &&
            *(u32 *)(b + 484) == 0x61417272) {
            f->fsinfo = (u64)fi * f->bps;
            f->freec = *(u32 *)(b + 488);
            u32 h = *(u32 *)(b + 492);
            f->freec_ok = f->freec <= f->nclus;
            if (h >= 2 && h < f->nclus + 2) f->hint = h;
        }
    }
    if (opts && strstr(opts, "uid=")) f->uid = strtou64(strstr(opts, "uid=") + 4, NULL, 10);
    f->bd = bd;
    f->sb = sb;
    mutex_init(&f->lock);
    list_init(&f->nodes);
    list_init(&sb->inodes);
    list_init(&sb->link);
    sb->fstype = "vfat";
    sb->magic = 0x4d44;
    sb->readonly = ro;
    sb->priv = f;
    sb->sync = f_sync;
    sb->statfs = f_statfs;
    sb->umount = f_umount;
    struct inode *r = node(sb, 0, NULL);
    if (!r || !(sb->root = d_make_root(r))) goto fail;
    kfree(b);
    *err = 0;
    return sb;

fail:
    kfree(sb);
    kfree(f);
    kfree(b);
    return NULL;
}
