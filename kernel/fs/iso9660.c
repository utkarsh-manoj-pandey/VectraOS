// SPDX-License-Identifier: GPL-3.0-or-later
// ISO 9660 with Rock Ridge names, modes and symlinks, or Joliet names. Read-only: used for the live medium and other
// discs.
#include "fs.h"
struct dentry *d_make_root(struct inode *i);
struct page *pagecache_fill(struct inode *i, u64 idx, const void *data);

struct isofs {
    struct blkdev *bd;
    bool joliet, rr;
    int skip;
    struct list nodes;
};

struct inode_iso {
    struct list link;
    struct inode *i;
    u32 lba;
    char *link_to;
};

#define FS(i) ((struct isofs *)(i)->sb->priv)
#define IN(i) ((struct inode_iso *)(i)->priv)

struct rec {
    u32 lba, size, mode;
    bool dir;
    char name[256];
    int len;
    char link[256];
    s64 mtime;
};

static const struct inode_ops iso_ops;

static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static void rock(struct isofs *f, const u8 *s, const u8 *end, struct rec *r, int depth) {
    char *nm = r->name;
    int nl = 0;
    bool named = false;
    u8 *ce = NULL;
    while (s + 4 <= end && s[2] >= 4 && s + s[2] <= end) {
        if (s[0] == 'N' && s[1] == 'M' && !(s[4] & 6)) {
            int l = MIN(s[2] - 5, 255 - nl);
            if (!named) nl = depth ? r->len : 0;
            named = true;
            memcpy(nm + nl, s + 5, l);
            nl += l;
        } else if (s[0] == 'P' && s[1] == 'X') r->mode = le32(s + 4);
        else if (s[0] == 'S' && s[1] == 'L') {
            const u8 *c = s + 5, *e = s + s[2];
            size_t o = strlen(r->link);
            while (c + 2 <= e && c + 2 + c[1] <= e && o < 250) {
                if (o && r->link[o - 1] != '/') r->link[o++] = '/';
                if (c[0] & 8) {
                    r->link[o++] = '/';
                } else if (c[0] & 2) r->link[o++] = '.';
                else if (c[0] & 4) {
                    r->link[o++] = '.';
                    r->link[o++] = '.';
                } else {
                    int l = MIN((size_t)c[1], 254 - o);
                    memcpy(r->link + o, c + 2, l);
                    o += l;
                }
                r->link[o] = 0;
                c += 2 + c[1];
            }
        } else if (s[0] == 'C' && s[1] == 'E' && depth < 3 && !ce) {
            u32 b = le32(s + 4), o = le32(s + 12), l = le32(s + 20);
            if (l <= 2048 && o + l <= 2048 && (ce = kmalloc(2048))) {
                if (blk_read(f->bd, (u64)b * 2048 + o, ce, l)) {
                    kfree(ce);
                    ce = NULL;
                } else {
                    if (named) { r->len = nl; }
                    rock(f, ce, ce + l, r, depth + 1);
                    if (r->len > nl) { nl = r->len; }
                }
            }
        } else if (s[0] == 'S' && s[1] == 'T') break;
        s += s[2];
    }
    if (named && nl) {
        nm[nl] = 0;
        r->len = nl;
    }
    kfree(ce);
}

static bool parse(struct isofs *f, const u8 *p, struct rec *r) {  // false: the "." and ".." records
    int nl = p[32];
    const u8 *n = p + 33;
    memset(r, 0, sizeof(*r));
    r->lba = le32(p + 2);
    r->size = le32(p + 10);
    r->dir = p[25] & 2;
    r->mode = r->dir ? S_IFDIR | 0555 : S_IFREG | 0555;
    if (p[18]) {
        int y = 1900 + p[18], m = p[19];
        y -= m <= 2;
        s64 era = y / 400;
        u32 yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + p[20] - 1;
        r->mtime = (era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468) * 86400 + p[21] * 3600 + p[22] * 60 +
            p[23] - (s8)p[24] * 900;
    }
    if (nl == 1 && n[0] <= 1) return false;
    if (f->joliet)
        for (int i = 0; i + 1 < nl && r->len < 250; i += 2) {
            u32 c = n[i] << 8 | n[i + 1];
            if (c < 0x80) r->name[r->len++] = c;
            else if (c < 0x800) {
                r->name[r->len++] = 0xC0 | c >> 6;
                r->name[r->len++] = 0x80 | (c & 63);
            } else {
                r->name[r->len++] = 0xE0 | c >> 12;
                r->name[r->len++] = 0x80 | ((c >> 6) & 63);
                r->name[r->len++] = 0x80 | (c & 63);
            }
        }
    else {
        for (int i = 0; i < nl && n[i] != ';'; i++) r->name[r->len++] = n[i] >= 'A' && n[i] <= 'Z' ? n[i] + 32 : n[i];
        if (r->len && r->name[r->len - 1] == '.') r->len--;
    }
    if (f->joliet)
        for (int i = 0; i < r->len; i++)
            if (r->name[i] == ';') r->len = i;
    r->name[r->len] = 0;
    if (f->rr) {
        const u8 *s = n + nl + (nl & 1 ? 0 : 1) + f->skip;
        if (s < p + p[0]) rock(f, s, p + p[0], r, 0);
        r->name[MIN(r->len, 255)] = 0;
    }
    return true;
}

static struct inode *node(struct super *sb, struct rec *r) {
    struct isofs *f = sb->priv;
    struct inode_iso *n;
    list_for_each(n, &f->nodes, link) if (n->lba == r->lba && S_ISDIR(n->i->mode) == r->dir &&
        (r->dir || (n->i->size == r->size && !r->link[0] && !n->link_to && r->size))) return iget(n->i);
    struct inode *i = inode_new(sb);
    n = kzalloc(sizeof(*n));
    if (!i || !n) return NULL;
    static u64 ino;
    i->ino = r->lba ? ((u64)r->lba << 1 | r->dir) + 16 : ++ino;
    i->priv = n;
    i->ops = &iso_ops;
    i->mode = r->mode;
    i->nlink = r->dir ? 2 : 1;
    i->size = r->size;
    i->mtime.tv_sec = i->ctime.tv_sec = i->atime.tv_sec = r->mtime;
    i->blocks = DIV_ROUND_UP(i->size, 512UL);
    if (S_ISLNK(r->mode)) {
        n->link_to = kstrdup(r->link);
        i->size = strlen(r->link);
    }
    n->i = i;
    n->lba = r->lba;
    list_add(&f->nodes, &n->link);
    return i;
}

// Calls back for every entry of a directory from byte *pos on; the callback stops the walk by returning true.
static int walk(struct inode *dir, u32 *pos, bool (*fn)(struct rec *r, void *arg, u32 next), void *arg) {
    struct isofs *f = FS(dir);
    u8 *b = kmalloc(2048);
    struct rec *r = kmalloc(sizeof(*r));
    int e = 0;
    u32 cur = ~0u;
    if (!b || !r) {
        e = -ENOMEM;
        goto out;
    }
    while (*pos < dir->size) {
        u32 s = *pos / 2048, o = *pos % 2048;
        if (s != cur) {
            if ((e = blk_read(f->bd, ((u64)IN(dir)->lba + s) * 2048, b, 2048))) break;
            cur = s;
        }
        if (!b[o]) {
            *pos = (s + 1) * 2048;
            continue;
        }
        if (b[o] < 34 || o + b[o] > 2048) {
            e = -EIO;
            break;
        }
        u32 next = *pos + b[o];
        if (parse(f, b + o, r) && fn(r, arg, next)) break;
        *pos = next;
    }

out:
    kfree(b);
    kfree(r);
    return e;
}

struct find {
    const char *name;
    int len;
    struct super *sb;
    struct inode *hit;
    bool found;
};

static bool match(struct rec *r, void *a, u32 next) {
    struct find *q = a;
    (void)next;
    if (r->len != q->len || memcmp(r->name, q->name, q->len)) return false;
    q->hit = node(q->sb, r);
    q->found = true;
    return true;
}

static int i_lookup(struct inode *dir, const char *name, int len, struct inode **out) {
    struct find q = { name, len, dir->sb, NULL, false };
    u32 pos = 0;
    int e = walk(dir, &pos, match, &q);
    if (e) return e;
    if (!q.found) return -ENOENT;
    return (*out = q.hit) ? 0 : -ENOMEM;
}

static bool emit(struct rec *r, void *a, u32 next) {
    struct dirctx *c = a;
    if (c->emit(c, r->name, r->len, ((u64)r->lba << 1 | r->dir) + 16, (r->mode & S_IFMT) >> 12, next)) return true;
    c->pos = next;
    return false;
}

static int i_readdir(struct inode *dir, struct dirctx *c) {
    u32 pos = c->pos;
    return walk(dir, &pos, emit, c);
}

static int i_readlink(struct inode *i, char *buf, int n) {
    int l = MIN((int)i->size, n);
    if (!IN(i)->link_to) return -EINVAL;
    memcpy(buf, IN(i)->link_to, l);
    return l;
}

static int i_readpage(struct inode *i, u64 idx, struct page *pg) {
    u64 at = idx * 4096, len = MIN((u64)128 * KB, ALIGN_UP(i->size, 2048) - at);
    u8 *v = page_virt(pg), *b;
    int e;
    memset(v, 0, 4096);
    if (at >= i->size) return 0;
    if (len <= 4096 || !(b = kmalloc(len))) e = blk_read(FS(i)->bd, (u64)IN(i)->lba * 2048 + at, v, MIN(len, 4096UL));
    else {
        e = blk_read(FS(i)->bd, (u64)IN(i)->lba * 2048 + at, b, len);
        if (!e) {
            memcpy(v, b, 4096);
            for (u64 o = 4096; o + 4096 <= len; o += 4096) pagecache_fill(i, idx + o / 4096, b + o);
        }
        kfree(b);
    }
    if (!e && i->size - at < 4096) memset(v + (i->size - at), 0, 4096 - (i->size - at));
    return e;
}

static void i_evict(struct inode *i) {
    struct inode_iso *n = IN(i);
    if (n) {
        list_del(&n->link);
        kfree(n->link_to);
        kfree(n);
        i->priv = NULL;
    }
}

static const struct inode_ops iso_ops = {
    .lookup = i_lookup, .readdir = i_readdir, .readlink = i_readlink, .readpage = i_readpage, .evict = i_evict
};

static int i_statfs(struct super *sb, struct statfs *st) {
    st->f_type = 0x9660;
    st->f_bsize = st->f_frsize = 2048;
    st->f_blocks = ((struct isofs *)sb->priv)->bd->sectors;
    st->f_namelen = 255;
    return 0;
}

static void i_umount(struct super *sb) {
    kfree(sb->priv);
    sb->priv = NULL;
}

struct super *iso9660_mount(struct blkdev *bd, int *err) {
    struct super *sb = kzalloc(sizeof(*sb));
    struct isofs *f = kzalloc(sizeof(*f));
    u8 *b = kmalloc(2048), root[34], jr[34];
    bool have = false, jol = false;
    *err = -ENOMEM;
    if (!sb || !f || !b) goto fail;
    f->bd = bd;
    list_init(&f->nodes);
    *err = -EINVAL;
    for (int s = 16; s < 48; s++) {
        if (blk_read(bd, s * 2048UL, b, 2048) || memcmp(b + 1, "CD001", 5) || b[0] == 255) break;
        if (b[0] == 1 && !have) {
            memcpy(root, b + 156, 34);
            have = true;
        }
        if (b[0] == 2 && b[88] == 0x25 && b[89] == 0x2F) {
            memcpy(jr, b + 156, 34);
            jol = true;
        }
    }
    if (!have) goto fail;
    if (!blk_read(bd, (u64)le32(root + 2) * 2048, b, 2048)) {  // Rock Ridge announces itself in the root's "."
        u8 *p = b + 34;
        if (b[0] > 34 + 6 && p[0] == 'S' && p[1] == 'P') {
            f->rr = true;
            f->skip = p[6];
        } else if (b[0] > 34 + 6 && ((p[0] == 'R' && p[1] == 'R') || (p[0] == 'P' && p[1] == 'X'))) f->rr = true;
    }
    if (!f->rr && jol) {
        f->joliet = true;
        memcpy(root, jr, 34);
    }
    list_init(&sb->inodes);
    list_init(&sb->link);
    sb->fstype = "iso9660";
    sb->magic = 0x9660;
    sb->readonly = true;
    sb->priv = f;
    sb->statfs = i_statfs;
    sb->umount = i_umount;
    struct rec r = { .lba = le32(root + 2), .size = le32(root + 10), .mode = S_IFDIR | 0555, .dir = true };
    struct inode *i = node(sb, &r);
    if (!i || !(sb->root = d_make_root(i))) goto fail;
    kfree(b);
    *err = 0;
    return sb;

fail:
    kfree(sb);
    kfree(f);
    kfree(b);
    return NULL;
}
