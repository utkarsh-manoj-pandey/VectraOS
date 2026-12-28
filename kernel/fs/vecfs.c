// SPDX-License-Identifier: GPL-3.0-or-later
// VecFS, the native filesystem: 64 KiB clusters with transparent LZ4 compression, checksummed metadata and a redo
// journal. All metadata changes of an operation are part of one transaction; a crash leaves either all or none of it.
//
// Locking: one mutex per filesystem protects metadata, the map and the current transaction. Inode locks nest outside.
#include "fs.h"
#include "vecfs_format.h"

// cached metadata block
struct mbuf {
    u64 blk;
    u8 *data;
    int refs;
    bool dirty;
    struct list lru;
};

struct frange {
    struct frange *next;
    u64 start;
    u32 count;
};

struct vnode {
    struct vecfs_inode d;
    u64 resv;
    u64 ins_hint;
    bool orphan;
    struct list olink;
    struct inode *i;
};

#define IHASH 1024

struct vfs {
    struct super *sb;
    struct blkdev *bd;
    struct vecfs_super *s;
    struct mutex lock;
    struct radix meta;
    struct list lru, dirty;
    int nbuf, ndirty, maxdirty;
    struct frange *frees;
    int nfrees;
    u16 *grp_free;  // free blocks per group, 0xffff = not counted yet
    u64 ngroups, goal, resv, seq;
    struct vnode itab;
    struct list ihash[IHASH], orphans;  // orphans: same order as the on-disk list
    struct inode *writing;              // file being flushed; its map must accompany an early commit
    u8 *bounce, *zbuf;
    bool error;
};

static const struct inode_ops vecfs_ops;
struct dentry *d_make_root(struct inode *i);
struct page *pagecache_fill(struct inode *i, u64 idx, const void *data);
static int commit(struct vfs *fs);
static int write_inode(struct inode *i);

static inline struct vnode *VI(struct inode *i) { return i->priv; }
static inline struct vfs *FS(struct inode *i) { return i->sb->priv; }

static void fs_error(struct vfs *fs, const char *what) {
    if (!fs->error) kprintf("vecfs: %s: %s; filesystem is now read-only\n", fs->bd->name, what);
    fs->error = true;
    fs->sb->readonly = true;
}

// ---- metadata buffers ---------------------------------------------------------------------------
static void mput(struct mbuf *m) {
    if (m) m->refs--;
}

static void shrink_bufs(struct vfs *fs, int keep) {
    struct mbuf *m, *t;
    if (fs->nbuf <= keep) return;
    for (m = list_entry(fs->lru.prev, struct mbuf, lru); &m->lru != &fs->lru && fs->nbuf > keep; m = t) {
        t = list_entry(m->lru.prev, struct mbuf, lru);
        if (m->refs) continue;
        list_del(&m->lru);
        radix_set(&fs->meta, m->blk, NULL);
        kfree(m->data);
        kfree(m);
        fs->nbuf--;
    }
}

static struct mbuf *mbuf_of(struct vfs *fs, u64 blk, bool read) {
    struct mbuf *m = radix_get(&fs->meta, blk);
    if (m) {
        m->refs++;
        if (!m->dirty) {
            list_del(&m->lru);
            list_add(&fs->lru, &m->lru);
        }
        if (!read) memset(m->data, 0, VECFS_BLOCK);
        return m;
    }
    if (!blk || blk >= fs->s->nblocks) {
        fs_error(fs, "block number out of range");
        return NULL;
    }
    shrink_bufs(fs, memory_low() ? 128 : 1500);
    m = kzalloc(sizeof(*m));
    if (!m || !(m->data = kmalloc(VECFS_BLOCK))) {
        kfree(m);
        return NULL;
    }
    m->blk = blk;
    m->refs = 1;
    if (!read) memset(m->data, 0, VECFS_BLOCK);
    else if (blk_read(fs->bd, blk * VECFS_BLOCK, m->data, VECFS_BLOCK)) {
        kfree(m->data);
        kfree(m);
        return NULL;
    }
    if (radix_set(&fs->meta, blk, m)) {
        kfree(m->data);
        kfree(m);
        return NULL;
    }
    list_add(&fs->lru, &m->lru);
    fs->nbuf++;
    return m;
}

static struct mbuf *mget(struct vfs *fs, u64 blk) { return mbuf_of(fs, blk, true); }
static struct mbuf *mnew(struct vfs *fs, u64 blk) { return mbuf_of(fs, blk, false); }

static void mdirty(struct vfs *fs, struct mbuf *m) {
    if (m->dirty) return;
    m->dirty = true;
    list_del(&m->lru);
    list_add_tail(&fs->dirty, &m->lru);
    fs->ndirty++;
}

static void mforget(struct vfs *fs, u64 blk) {  // the block was freed: never write it back
    struct mbuf *m = radix_get(&fs->meta, blk);
    if (!m || m->refs) return;
    if (m->dirty) fs->ndirty--;
    list_del(&m->lru);
    radix_set(&fs->meta, blk, NULL);
    kfree(m->data);
    kfree(m);
    fs->nbuf--;
}

// ---- block allocation ---------------------------------------------------------------------------
static inline bool bit(const u8 *b, u32 i) { return b[i >> 3] >> (i & 7) & 1; }

static int find_run(const u8 *b, u32 from, u32 n, u32 lim) {
    const u64 *w = (const u64 *)b;
    u32 run = 0;
    for (u32 i = from; i < lim;) {
        if (!(i & 63) && w[i / 64] == ~0UL) {
            run = 0;
            i += 64;
            continue;
        }
        if (!(i & 63) && !run && !w[i / 64] && i + 64 <= lim) return i;  // n is at most 16
        if (bit(b, i)) run = 0;
        else if (++run == n) return i - n + 1;
        i++;
    }
    return -1;
}

static u32 group_limit(struct vfs *fs, u64 g) {
    return MIN((u64)VECFS_GROUP_BLOCKS, fs->s->nblocks - g * VECFS_GROUP_BLOCKS);
}

static void mark(struct vfs *fs, struct mbuf *m, u64 start, u32 n, bool used) {
    for (u32 i = start % VECFS_GROUP_BLOCKS, k = 0; k < n; k++, i++)
        if (used) m->data[i >> 3] |= 1 << (i & 7);
        else m->data[i >> 3] &= ~(1 << (i & 7));
    u64 g = start / VECFS_GROUP_BLOCKS;
    if (fs->grp_free[g] != 0xffff) fs->grp_free[g] += used ? -n : n;
    fs->s->free_blocks += used ? -(u64)n : n;
    mdirty(fs, m);
}

static u64 balloc(struct vfs *fs, u32 n, u64 goal) {  // n contiguous blocks, or 0
    if (!goal || goal >= fs->s->nblocks) goal = fs->goal;
    for (int pass = 0; pass < 2; pass++) {
        u64 g = goal / VECFS_GROUP_BLOCKS;
        for (u64 i = 0; i <= fs->ngroups; i++, g = g + 1 == fs->ngroups ? 0 : g + 1) {
            if (fs->grp_free[g] != 0xffff && fs->grp_free[g] < n) continue;
            struct mbuf *m = mget(fs, fs->s->bitmap_start + g);
            if (!m) return 0;
            u32 lim = group_limit(fs, g);
            if (fs->grp_free[g] == 0xffff) {
                u32 c = 0;
                for (u32 k = 0; k < lim; k++) {
                    if (!(k & 7) && k + 8 <= lim && m->data[k >> 3] == 0xff) {
                        k += 7;
                        continue;
                    }
                    c += !bit(m->data, k);
                }
                fs->grp_free[g] = c;
            }
            int at = find_run(m->data, i == 0 ? goal % VECFS_GROUP_BLOCKS : 0, n, lim);
            if (at >= 0) {
                u64 b = g * VECFS_GROUP_BLOCKS + at;
                mark(fs, m, b, n, true);
                mput(m);
                fs->goal = b + n;
                return b;
            }
            mput(m);
        }
        // freed blocks become usable after a commit
        if (!fs->frees || !fs->writing || write_inode(fs->writing) || commit(fs)) break;
    }
    return 0;
}

static bool try_extend(struct vfs *fs, u64 at, u32 n) {  // claim exactly [at, at+n) if it is free
    u64 g = at / VECFS_GROUP_BLOCKS;
    if (at + n > fs->s->nblocks || (at + n - 1) / VECFS_GROUP_BLOCKS != g) return false;
    struct mbuf *m = mget(fs, fs->s->bitmap_start + g);
    if (!m) return false;
    bool ok = true;
    for (u32 i = 0; i < n; i++)
        if (bit(m->data, (at + i) % VECFS_GROUP_BLOCKS)) {
            ok = false;
            break;
        }
    if (ok) mark(fs, m, at, n, true);
    mput(m);
    return ok;
}

static void bfree(struct vfs *fs, u64 start, u32 n) {  // takes effect when the transaction commits
    struct frange *f = fs->frees;
    if (f && f->start + f->count == start) {
        f->count += n;
        return;
    }
    if (f && start + n == f->start) {
        f->start = start;
        f->count += n;
        return;
    }
    f = kmalloc(sizeof(*f));
    if (!f) {
        fs_error(fs, "out of memory while freeing blocks");
        return;
    }
    *f = (struct frange){ fs->frees, start, n };
    fs->frees = f;
    fs->nfrees++;
}

// ---- journal ------------------------------------------------------------------------------------
static int commit(struct vfs *fs) {
    if (fs->error) return -EROFS;
    if (!fs->ndirty && !fs->frees) return 0;
    while (fs->frees) {
        struct frange *f = fs->frees;
        while (f->count) {
            u64 g = f->start / VECFS_GROUP_BLOCKS;
            u32 c = MIN((u64)f->count, (g + 1) * VECFS_GROUP_BLOCKS - f->start);
            struct mbuf *m = mget(fs, fs->s->bitmap_start + g);
            if (!m) {
                fs_error(fs, "cannot read the block bitmap");
                return -EIO;
            }
            mark(fs, m, f->start, c, false);
            mput(m);
            f->start += c;
            f->count -= c;
        }
        fs->frees = f->next;
        fs->nfrees--;
        kfree(f);
    }
    fs->s->itab = fs->itab.d;
    fs->s->crc = 0;
    fs->s->crc = crc32c(0, fs->s, 4092);
    u32 n = fs->ndirty + 1, tb = VECFS_JTARGETS(n), cap = VECFS_CLUSTER;
    if (1 + tb + n > fs->s->journal_len) {
        fs_error(fs, "transaction larger than the journal");
        return -EIO;
    }
    u8 *buf = kmalloc(cap);
    u64 *targets = vmalloc((u64)tb * 4096);
    if (!buf || !targets) {
        kfree(buf);
        vfree(targets);
        return -ENOMEM;
    }
    struct mbuf *m, *t;
    u32 k = 0, crc = 0;
    targets[k++] = 0;
    list_for_each(m, &fs->dirty, lru) targets[k++] = m->blk;
    crc = crc32c(crc, targets, (u64)tb * 4096);
    crc = crc32c(crc, fs->s, 4096);
    list_for_each(m, &fs->dirty, lru) crc = crc32c(crc, m->data, 4096);
    memset(buf, 0, 4096);
    struct vecfs_journal *j = (void *)buf;
    memcpy(j->magic, VECFS_JMAGIC, 8);
    j->seq = ++fs->seq;
    j->count = n;
    j->crc = crc;
    int e = blk_flush(fs->bd);  // file data and the previous checkpoint
    u64 at = fs->s->journal_start;
    u32 fill = 4096;
#define EMIT(p)                                                  \
    do {                                                         \
        if (fill == cap) {                                       \
            if (!e) e = blk_write(fs->bd, at * 4096, buf, fill); \
            at += fill / 4096;                                   \
            fill = 0;                                            \
        }                                                        \
        memcpy(buf + fill, (p), 4096);                           \
        fill += 4096;                                            \
    } while (0)
    for (u32 i = 0; i < tb; i++) EMIT((u8 *)targets + i * 4096);
    EMIT(fs->s);
    list_for_each(m, &fs->dirty, lru) EMIT(m->data);
    if (!e) e = blk_write(fs->bd, at * 4096, buf, fill);
    if (!e) e = blk_flush(fs->bd);  // from here on the transaction is durable
    if (!e) e = blk_write(fs->bd, 0, fs->s, 4096);
    list_for_each_safe(m, t, &fs->dirty, lru) {
        if (!e) e = blk_write(fs->bd, m->blk * 4096, m->data, 4096);
        m->dirty = false;
        list_del(&m->lru);
        list_add(&fs->lru, &m->lru);
    }
    fs->ndirty = 0;
    kfree(buf);
    vfree(targets);
    if (e) fs_error(fs, "write error in the journal");
    return e;
}

static int journal_replay(struct blkdev *bd, struct vecfs_super *s, u64 *seq) {
    u8 *h = kmalloc(4096), *b = kmalloc(4096);
    u64 *targets = NULL;
    int r = 0;
    if (!h || !b) {
        r = -ENOMEM;
        goto out;
    }
    if ((r = blk_read(bd, s->journal_start * 4096, h, 4096))) goto out;
    struct vecfs_journal *j = (void *)h;
    if (memcmp(j->magic, VECFS_JMAGIC, 8)) goto out;
    *seq = j->seq;
    u32 n = j->count, tb = VECFS_JTARGETS(n);
    if (!n || 1 + tb + n > s->journal_len) goto out;
    if (!(targets = vmalloc((u64)tb * 4096))) {
        r = -ENOMEM;
        goto out;
    }
    if ((r = blk_read(bd, (s->journal_start + 1) * 4096, targets, (u64)tb * 4096))) goto out;
    u32 crc = crc32c(0, targets, (u64)tb * 4096);
    u64 base = s->journal_start + 1 + tb;
    for (u32 i = 0; i < n; i++) {
        if ((r = blk_read(bd, (base + i) * 4096, b, 4096))) goto out;
        crc = crc32c(crc, b, 4096);
    }
    if (crc != j->crc) goto out;  // torn transaction: it never happened
    for (u32 i = 0; i < n; i++) {
        if (targets[i] >= s->nblocks) {
            r = -EIO;
            goto out;
        }
        if ((r = blk_read(bd, (base + i) * 4096, b, 4096)) || (r = blk_write(bd, targets[i] * 4096, b, 4096))) goto out;
    }
    if ((r = blk_flush(bd))) goto out;
    memset(h, 0, 4096);
    if (!(r = blk_write(bd, s->journal_start * 4096, h, 4096))) r = blk_flush(bd);
    kprintf("vecfs: %s: replayed %u journal blocks\n", bd->name, n);

out:
    kfree(h);
    kfree(b);
    vfree(targets);
    return r;
}

static void op_begin(struct vfs *fs) { mutex_lock(&fs->lock); }

static void op_end(struct vfs *fs) {
    if (fs->ndirty > fs->maxdirty || fs->nfrees > 4096) commit(fs);
    mutex_unlock(&fs->lock);
}

// ---- cluster map --------------------------------------------------------------------------------
// Finds the map entry for a cluster. *hold is the buffer containing it (NULL when it lives in the inode).
static int map_slot(struct vfs *fs, struct vnode *v, u64 cl, bool create, u64 **slot, struct mbuf **hold) {
    *hold = NULL;
    *slot = NULL;
    if (cl < VECFS_DIRECT) {
        *slot = &v->d.map[cl];
        return 0;
    }
    cl -= VECFS_DIRECT;
    int depth = 1;
    u64 span = 512;
    while (cl >= span) {
        cl -= span;
        span *= 512;
        if (++depth > 3) return -EFBIG;
    }
    u64 *p = &v->d.map[VECFS_DIRECT + depth - 1];
    struct mbuf *m = NULL;
    while (depth-- > 0) {
        struct mbuf *n;
        if (!*p) {
            if (!create) {
                mput(m);
                return 0;
            }
            u64 b = balloc(fs, 1, m ? m->blk : 0);
            if (!b) {
                mput(m);
                return -ENOSPC;
            }
            if (!(n = mnew(fs, b))) {
                mput(m);
                return -EIO;
            }
            mdirty(fs, n);
            *p = b;
            v->d.blocks++;
            if (m) mdirty(fs, m);
        } else if (!(n = mget(fs, *p))) {
            mput(m);
            return -EIO;
        }
        mput(m);
        m = n;
        span /= 512;
        p = (u64 *)m->data + (cl / span) % 512;
    }
    *slot = p;
    *hold = m;
    return 0;
}

static int map_get(struct vfs *fs, struct vnode *v, u64 cl, u64 *e) {
    u64 *slot;
    struct mbuf *h;
    *e = 0;
    int r = map_slot(fs, v, cl, false, &slot, &h);
    if (!r && slot) *e = *slot;
    mput(h);
    return r;
}

static int map_set(struct vfs *fs, struct vnode *v, u64 cl, u64 e) {
    u64 *slot;
    struct mbuf *h;
    int r = map_slot(fs, v, cl, true, &slot, &h);
    if (r) return r;
    *slot = e;
    if (h) mdirty(fs, h);
    mput(h);
    return 0;
}

static void entry_free(struct vfs *fs, struct vnode *v, u64 e) {  // release the blocks behind one map entry
    if (!e) return;
    if (e & VE_FRAG) {
        struct mbuf *m = mget(fs, VE_BLOCK(e));
        if (m)
            for (int i = 0; i < 16; i++) {
                u64 b = ((u64 *)m->data)[i];
                if (b) {
                    bfree(fs, b, 1);
                    v->d.blocks--;
                }
            }
        mput(m);
        mforget(fs, VE_BLOCK(e));
        bfree(fs, VE_BLOCK(e), 1);
        v->d.blocks--;
        return;
    }
    for (u32 i = 0; i < VE_COUNT(e); i++) mforget(fs, VE_BLOCK(e) + i);
    bfree(fs, VE_BLOCK(e), VE_COUNT(e));
    v->d.blocks -= VE_COUNT(e);
}

// Reads a whole cluster into buf (64 KiB). Returns the number of valid bytes, the rest is zeroed.
static int cluster_read(struct vfs *fs, u64 e, u8 *buf) {
    int n = 0, r;
    if (e & VE_FRAG) {
        struct mbuf *m = mget(fs, VE_BLOCK(e));
        if (!m) return -EIO;
        for (int i = 0; i < 16; i++) {
            u64 b = ((u64 *)m->data)[i];
            if (!b) memset(buf + i * 4096, 0, 4096);
            else if ((r = blk_read(fs->bd, b * 4096, buf + i * 4096, 4096))) {
                mput(m);
                return r;
            }
        }
        mput(m);
        return VECFS_CLUSTER;
    }
    if (e & VE_COMP) {
        if ((r = blk_read(fs->bd, VE_BLOCK(e) * 4096, fs->zbuf, VE_COUNT(e) * 4096))) return r;
        struct vecfs_zhdr *z = (void *)fs->zbuf;
        if (z->clen > VE_COUNT(e) * 4096 - sizeof(*z) || crc32c(0, z + 1, z->clen) != z->crc) {
            kprintf("vecfs: %s: checksum mismatch in cluster at block %lu\n", fs->bd->name, VE_BLOCK(e));
            return -EIO;
        }
        n = lz4_decompress((u8 *)(z + 1), z->clen, buf, VECFS_CLUSTER);
        if (n < 0) return -EIO;
    } else if (e) {
        n = VE_COUNT(e) * 4096;
        if ((r = blk_read(fs->bd, VE_BLOCK(e) * 4096, buf, n))) return r;
    }
    memset(buf + n, 0, VECFS_CLUSTER - n);
    return n;
}

// ---- inodes -------------------------------------------------------------------------------------
static struct mbuf *inode_buf(struct vfs *fs, u64 ino, struct vecfs_inode **d) {
    u64 e, blk = ino / 8;
    if (ino >= fs->s->ninodes || map_get(fs, &fs->itab, blk / 16, &e) || !e || blk % 16 >= VE_COUNT(e)) return NULL;
    struct mbuf *m = mget(fs, VE_BLOCK(e) + blk % 16);
    if (m) *d = (struct vecfs_inode *)m->data + ino % 8;
    return m;
}

static void dinode_seal(struct vecfs_inode *d) {
    d->crc = 0;
    d->crc = crc32c(0, d, sizeof(*d));
}

static int write_dinode(struct vfs *fs, u64 ino, struct vecfs_inode *src) {
    struct vecfs_inode *d;
    struct mbuf *m = inode_buf(fs, ino, &d);
    if (!m) return -EIO;
    *d = *src;
    dinode_seal(d);
    mdirty(fs, m);
    mput(m);
    return 0;
}

static s64 ts_ns(struct timespec t) { return t.tv_sec * (s64)NSEC_PER_SEC + t.tv_nsec; }

static struct timespec ns_ts(s64 n) {
    s64 s = n / (s64)NSEC_PER_SEC, r = n % (s64)NSEC_PER_SEC;
    if (r < 0) {
        r += NSEC_PER_SEC;
        s--;
    }
    return (struct timespec){ s, r };
}

static int write_inode(struct inode *i) {
    struct vnode *v = VI(i);
    struct vecfs_inode *d = &v->d;
    d->mode = i->mode;
    d->uid = i->uid;
    d->gid = i->gid;
    d->nlink = i->nlink;
    d->size = i->size;
    d->rdev = i->rdev;
    d->atime = ts_ns(i->atime);
    d->mtime = ts_ns(i->mtime);
    d->ctime = ts_ns(i->ctime);
    i->blocks = d->blocks;
    return write_dinode(FS(i), i->ino, d);
}

static int itab_grow(struct vfs *fs) {  // 128 more inodes, threaded onto the free list
    u64 cl = fs->s->ninodes / 128, b = balloc(fs, 16, 0);
    if (!b) return -ENOSPC;
    int r = map_set(fs, &fs->itab, cl, VE_MAKE(b, 16));
    if (r) {
        bfree(fs, b, 16);
        return r;
    }
    fs->itab.d.blocks += 16;
    u64 first = fs->s->ninodes;
    for (int k = 0; k < 16; k++) {
        struct mbuf *m = mnew(fs, b + k);
        if (!m) return -EIO;
        for (int q = 0; q < 8; q++) {
            struct vecfs_inode *d = (struct vecfs_inode *)m->data + q;
            u64 n = first + k * 8 + q;
            d->flags = VI_FREE;
            d->next = n + 1 < first + 128 ? n + 1 : fs->s->free_inode_head;
            dinode_seal(d);
        }
        mdirty(fs, m);
        mput(m);
    }
    fs->s->free_inode_head = first;
    fs->s->free_inodes += 128;
    fs->s->ninodes += 128;
    fs->itab.d.size = fs->s->ninodes * 512;
    return 0;
}

static int ialloc(struct vfs *fs, u64 *ino, u32 *gen) {
    struct vecfs_inode *d;
    if (!fs->s->free_inode_head) {
        int r = itab_grow(fs);
        if (r) return r;
    }
    *ino = fs->s->free_inode_head;
    struct mbuf *m = inode_buf(fs, *ino, &d);
    if (!m) return -EIO;
    if (!(d->flags & VI_FREE)) {
        mput(m);
        fs_error(fs, "free inode list is corrupt");
        return -EIO;
    }
    fs->s->free_inode_head = d->next;
    fs->s->free_inodes--;
    *gen = d->gen + 1;
    mput(m);
    return 0;
}

static int ifree(struct vfs *fs, u64 ino, u32 gen) {
    struct vecfs_inode d = { .flags = VI_FREE, .gen = gen, .next = fs->s->free_inode_head };
    int r = write_dinode(fs, ino, &d);
    if (!r) {
        fs->s->free_inode_head = ino;
        fs->s->free_inodes++;
    }
    return r;
}

// Orphans: inodes whose blocks are being released, or that were unlinked while open. Finished at the next mount after a
// crash.
static int orphan_add(struct inode *i) {
    struct vnode *v = VI(i);
    struct vfs *fs = FS(i);
    if (v->orphan) return 0;
    v->orphan = true;
    v->i = i;
    v->d.next = fs->s->orphan_head;
    fs->s->orphan_head = i->ino;
    list_add(&fs->orphans, &v->olink);
    return write_inode(i);
}

static int orphan_del(struct inode *i) {
    struct vnode *v = VI(i);
    struct vfs *fs = FS(i);
    if (!v->orphan) return 0;
    u64 nx = v->d.next;
    struct list *prev = v->olink.prev;
    v->orphan = false;
    v->d.next = 0;
    list_del(&v->olink);
    if (prev == &fs->orphans) {
        fs->s->orphan_head = nx;
        return 0;
    }
    struct vnode *p = list_entry(prev, struct vnode, olink);
    p->d.next = nx;
    return write_inode(p->i);
}

static struct inode *vecfs_iget(struct super *sb, u64 ino, int *err) {
    struct vfs *fs = sb->priv;
    struct inode *i;
    list_for_each(i, &fs->ihash[ino % IHASH], hash_link) if (i->ino == ino) return iget(i);
    struct vecfs_inode *d;
    struct mbuf *m = inode_buf(fs, ino, &d);
    if (!m) {
        *err = -EIO;
        return NULL;
    }
    u32 crc = d->crc;
    struct vnode *v = kzalloc(sizeof(*v));
    if (!v) {
        mput(m);
        *err = -ENOMEM;
        return NULL;
    }
    v->d = *d;
    v->d.crc = 0;
    mput(m);
    if (crc32c(0, &v->d, sizeof(v->d)) != crc || (v->d.flags & VI_FREE)) {
        kprintf("vecfs: %s: inode %lu is damaged\n", fs->bd->name, ino);
        kfree(v);
        *err = -EIO;
        return NULL;
    }
    if (!(i = inode_new(sb))) {
        kfree(v);
        *err = -ENOMEM;
        return NULL;
    }
    i->ino = ino;
    i->priv = v;
    i->ops = &vecfs_ops;
    i->mode = v->d.mode;
    i->uid = v->d.uid;
    i->gid = v->d.gid;
    i->nlink = v->d.nlink;
    i->size = v->d.size;
    i->blocks = v->d.blocks;
    i->rdev = v->d.rdev;
    i->atime = ns_ts(v->d.atime);
    i->mtime = ns_ts(v->d.mtime);
    i->ctime = ns_ts(v->d.ctime);
    list_add(&fs->ihash[ino % IHASH], &i->hash_link);
    return i;
}

// ---- freeing file data --------------------------------------------------------------------------
// Frees every cluster at or after `from`. Long files are released over several transactions, protected by the orphan
// list.
static int free_tree(struct vfs *fs, struct vnode *v, u64 *p, int depth, u64 span, u64 base, u64 from, bool *empty) {
    struct mbuf *m = mget(fs, *p);
    if (!m) return -EIO;
    u64 *t = (u64 *)m->data, sub = span / 512;
    bool left = false;
    int r = 0;
    for (int k = 511; k >= 0 && !r; k--) {
        if (!t[k]) continue;
        u64 b = base + (u64)k * sub;
        if (b + sub <= from) {
            left = true;
            continue;
        }
        if (depth == 1) {
            u64 e = t[k];
            t[k] = 0;
            mdirty(fs, m);
            entry_free(fs, v, e);
        } else {
            bool e2 = false;
            r = free_tree(fs, v, &t[k], depth - 1, sub, b, from, &e2);
            if (!r && e2) {
                mforget(fs, t[k]);
                bfree(fs, t[k], 1);
                v->d.blocks--;
                t[k] = 0;
                mdirty(fs, m);
            } else left = true;
        }
    }
    mput(m);
    *empty = !left;
    return r;
}

static int free_from(struct inode *i, u64 from) {
    struct vnode *v = VI(i);
    struct vfs *fs = FS(i);
    if (v->d.flags & VI_INLINE) return 0;
    int r = 0;
    u64 base = VECFS_DIRECT + 512 + 512 * 512, span = 512UL * 512 * 512;
    for (int depth = 3; depth > 0 && !r; depth--) {
        u64 *p = &v->d.map[VECFS_DIRECT + depth - 1];
        if (*p && base + span > from) {
            // One leaf block at a time keeps every transaction small.
            if (depth > 1) {
                struct mbuf *m = mget(fs, *p);
                if (!m) return -EIO;
                u64 sub = span / 512;
                bool any = false;
                for (int k = 511; k >= 0 && !r; k--) {
                    u64 *t = (u64 *)m->data;
                    if (!t[k]) continue;
                    if (base + (u64)k * sub + sub <= from) {
                        any = true;
                        continue;
                    }
                    bool e2 = false;
                    r = free_tree(fs, v, &t[k], depth - 1, sub, base + (u64)k * sub, from, &e2);
                    if (!r && e2) {
                        mforget(fs, t[k]);
                        bfree(fs, t[k], 1);
                        v->d.blocks--;
                        t[k] = 0;
                        mdirty(fs, m);
                    } else any = true;
                    if (!r && (fs->ndirty > fs->maxdirty || fs->nfrees > 4096)) {
                        write_inode(i);
                        r = commit(fs);
                    }
                }
                mput(m);
                if (!r && !any) {
                    mforget(fs, *p);
                    bfree(fs, *p, 1);
                    v->d.blocks--;
                    *p = 0;
                }
            } else {
                bool e2 = false;
                r = free_tree(fs, v, p, 1, span, base, from, &e2);
                if (!r && e2) {
                    mforget(fs, *p);
                    bfree(fs, *p, 1);
                    v->d.blocks--;
                    *p = 0;
                }
            }
        }
        span /= 512;
        base -= span;
    }
    for (int k = VECFS_DIRECT - 1; k >= 0 && (u64)k >= from && !r; k--)
        if (v->d.map[k]) {
            u64 e = v->d.map[k];
            v->d.map[k] = 0;
            entry_free(fs, v, e);
        }
    return r;
}

// ---- file data ----------------------------------------------------------------------------------
static int v_readpage(struct inode *i, u64 idx, struct page *pg) {
    struct vfs *fs = FS(i);
    struct vnode *v = VI(i);
    int r = 0;
    op_begin(fs);
    if (v->d.flags & VI_INLINE) {
        if (idx == 0) memcpy(page_virt(pg), v->d.data, MIN(i->size, (u64)VECFS_INLINE_MAX));
    } else {
        u64 e, cl = idx / 16;
        r = map_get(fs, v, cl, &e);
        if (!r && e) {
            r = cluster_read(fs, e, fs->bounce);
            if (r >= 0) {
                r = 0;
                memcpy(page_virt(pg), fs->bounce + (idx % 16) * 4096, 4096);
                if (!memory_low())  // the rest of the cluster comes for free
                    for (u64 k = 0; k < 16; k++)
                        if (k != idx % 16 && (cl * 16 + k) * 4096 < i->size)
                            pagecache_fill(i, cl * 16 + k, fs->bounce + k * 4096);
            }
        }
    }
    op_end(fs);
    return r;
}

static bool all_zero(const u8 *p, size_t n) {
    const u64 *w = (const u64 *)p;
    for (size_t k = 0; k < n / 8; k++)
        if (w[k]) return false;
    return true;
}

static int write_cluster(struct inode *i, u64 cl, bool force) {
    struct vfs *fs = FS(i);
    struct vnode *v = VI(i);
    u64 old, npages = DIV_ROUND_UP(i->size, PAGE_SIZE);
    int r = map_get(fs, v, cl, &old);
    if (r) return r;
    u32 n = npages > cl * 16 ? MIN(npages - cl * 16, 16UL) : 0;
    struct page *pg[16];
    bool dirty[16] = { false };
    for (u32 k = 0; k < 16; k++) {
        pg[k] = pagecache_peek(i, cl * 16 + k);
        if (pg[k] && k >= n) page_clean(pg[k]);
    }
    if (!n) return 0;
    u32 have = old && !(old & (VE_COMP | VE_FRAG)) ? VE_COUNT(old) : 0;
    if (!force && have && have < n && try_extend(fs, VE_BLOCK(old) + have, n - have)) {  // appending: grow in place
        for (u32 k = have; k < n; k++)
            if (!pg[k] || !(pg[k]->flags & PG_DIRTY)) {
                memset(fs->bounce, 0, 4096);
                if ((r = blk_write(fs->bd, (VE_BLOCK(old) + k) * 4096, fs->bounce, 4096))) return r;
            }
        v->d.blocks += n - have;
        old = VE_MAKE(VE_BLOCK(old), n);
        have = n;
        if ((r = map_set(fs, v, cl, old))) return r;
        for (u32 k = 0; k < 16; k++) pg[k] = pagecache_peek(i, cl * 16 + k);
    }
    if (!force && have >= n) {  // overwrite in place, coalescing neighbours
        for (u32 k = 0; k < n; k++)
            if (pg[k] && (pg[k]->flags & PG_DIRTY)) {
                page_clean(pg[k]);
                dirty[k] = true;
                memcpy(fs->bounce + k * 4096, page_virt(pg[k]), 4096);
            }
        for (u32 k = 0; k < n && !r; k++) {
            if (!dirty[k]) continue;
            u32 e = k;
            while (e < n && dirty[e]) e++;
            r = blk_write(fs->bd, (VE_BLOCK(old) + k) * 4096, fs->bounce + k * 4096, (e - k) * 4096);
            k = e;
        }
        return r;
    }
    bool need_old = false;
    for (u32 k = 0; k < n; k++)
        if (!pg[k] || !(pg[k]->flags & PG_UPTODATE)) need_old = true;
    if (need_old && old) {
        r = cluster_read(fs, old, fs->bounce);
        if (r < 0) return r;
        r = 0;
    } else memset(fs->bounce, 0, VECFS_CLUSTER);
    for (u32 k = 0; k < n; k++) {  // I/O may have slept: look the pages up again
        struct page *p = pagecache_peek(i, cl * 16 + k);
        if (p && (p->flags & PG_UPTODATE)) {
            page_clean(p);
            memcpy(fs->bounce + k * 4096, page_virt(p), 4096);
        }
    }
    u32 bytes = MIN(i->size - cl * VECFS_CLUSTER, (u64)VECFS_CLUSTER);
    if (bytes % 4096) memset(fs->bounce + bytes, 0, 4096 - bytes % 4096);
    u64 ne = 0, goal = old ? VE_BLOCK(old) : 0;
    if (!goal && cl) {
        u64 pe;
        if (!map_get(fs, v, cl - 1, &pe) && pe && !(pe & VE_FRAG)) goal = VE_BLOCK(pe) + VE_COUNT(pe);
    }
    if (all_zero(fs->bounce, n * 4096)) goto store;
    if (n > 1 && !(v->d.flags & VI_NOCOMPRESS) && !(fs->s->flags & VECFS_SB_NOCOMPRESS)) {
        struct vecfs_zhdr *z = (void *)fs->zbuf;
        int c = lz4_compress(fs->bounce, bytes, (u8 *)(z + 1), (n - 1) * 4096 - sizeof(*z));
        if (c > 0) {
            z->clen = c;
            z->crc = crc32c(0, z + 1, c);
            u32 nb = DIV_ROUND_UP((u32)c + (u32)sizeof(*z), 4096u);
            memset((u8 *)(z + 1) + c, 0, nb * 4096 - c - sizeof(*z));
            u64 b = balloc(fs, nb, goal);
            if (b) {
                if ((r = blk_write(fs->bd, b * 4096, fs->zbuf, nb * 4096))) {
                    bfree(fs, b, nb);
                    return r;
                }
                v->d.blocks += nb;
                ne = VE_MAKE(b, nb) | VE_COMP;
                goto store;
            }
        }
    }
    u64 b = balloc(fs, n, goal);
    if (b) {
        if ((r = blk_write(fs->bd, b * 4096, fs->bounce, n * 4096))) {
            bfree(fs, b, n);
            return r;
        }
        v->d.blocks += n;
        ne = VE_MAKE(b, n);
    } else {  // free space is in crumbs: one block at a time
        u64 lb = balloc(fs, 1, goal);
        struct mbuf *m = lb ? mnew(fs, lb) : NULL;
        if (!m) return lb ? -EIO : -ENOSPC;
        v->d.blocks++;
        mdirty(fs, m);
        for (u32 k = 0; k < n; k++) {
            u64 x = balloc(fs, 1, goal);
            if (!x) r = -ENOSPC;
            else {
                ((u64 *)m->data)[k] = x;
                v->d.blocks++;
                r = blk_write(fs->bd, x * 4096, fs->bounce + k * 4096, 4096);
            }
            if (r) {
                mput(m);
                entry_free(fs, v, VE_MAKE(lb, 1) | VE_FRAG);
                return r;
            }
        }
        mput(m);
        ne = VE_MAKE(lb, 1) | VE_FRAG;
    }

store:
    if (!ne && !old) return 0;
    if ((r = map_set(fs, v, cl, ne))) return r;
    entry_free(fs, v, old);
    return 0;
}

static int flush_pages(struct inode *i) {  // caller holds the filesystem lock
    struct vfs *fs = FS(i);
    struct vnode *v = VI(i);
    u64 idx = 0;
    struct page *p;
    int r = 0;
    if (!S_ISREG(i->mode)) return 0;
    u64 had = v->resv;  // what somebody reserves while this goes on is for the next time
    if (v->d.flags & VI_INLINE) {
        if (i->size <= VECFS_INLINE_MAX) {
            p = pagecache_peek(i, 0);
            if (p && (p->flags & PG_DIRTY)) {
                page_clean(p);
                memset(v->d.data, 0, VECFS_INLINE_MAX);
                memcpy(v->d.data, page_virt(p), i->size);
            }
            goto done;
        }
        if (!(p = pagecache_peek(i, 0))) {  // outgrew the inode: its bytes move to a page
            u8 *t = kzalloc(4096);
            if (t) {
                memcpy(t, v->d.data, VECFS_INLINE_MAX);
                p = pagecache_fill(i, 0, t);
                kfree(t);
            }
            if (!p) return -ENOMEM;
        }
        memset(v->d.data, 0, VECFS_INLINE_MAX);
        v->d.flags &= ~VI_INLINE;
        page_dirty(p);
    }
    fs->writing = i;
    while ((p = radix_next(&i->pages, &idx))) {
        if (!(p->flags & PG_DIRTY)) {
            idx++;
            continue;
        }
        u64 cl = idx / 16;
        int e = write_cluster(i, cl, false);
        if (e && !r) r = e;
        if (e == -EIO || e == -EROFS) break;
        idx = (cl + 1) * 16;
        breathe();
        if (fs->ndirty > fs->maxdirty || fs->nfrees > 4096) {
            write_inode(i);
            if ((e = commit(fs))) {
                r = e;
                break;
            }
        }
    }
    fs->writing = NULL;

done:
    had = MIN(had, v->resv);
    fs->resv -= had;
    v->resv -= had;
    return r;
}

static int v_writeback(struct inode *i) {
    struct vfs *fs = FS(i);
    if (i->nlink == 0 && i->refs <= 1) return 0;  // about to be deleted anyway
    op_begin(fs);
    int r = fs->error ? -EROFS : flush_pages(i);
    if (!fs->error) {
        int e = write_inode(i);
        if (!r) r = e;
    }
    op_end(fs);
    return r;
}

static int v_write_begin(struct inode *i, u64 pos, u64 len) {
    struct vfs *fs = FS(i);
    struct vnode *v = VI(i);
    if (fs->error) return -EROFS;
    // keep the inline bytes cached for the conversion
    if ((v->d.flags & VI_INLINE) && pos + len > VECFS_INLINE_MAX && i->size) {
        struct page *p = pagecache_get(i, 0, true);
        if (IS_ERR(p)) return PTR_ERR(p);
        if (p) {
            page_dirty(p);
            page_put(p);
        }
    }
    u64 need = 0, keep = MIN(fs->s->nblocks / 128, 4096UL) + 32;  // room for metadata, always
    for (u64 k = pos / PAGE_SIZE; k <= (pos + len - 1) / PAGE_SIZE; k++) {
        struct page *p = pagecache_peek(i, k);
        need += !p || !(p->flags & PG_DIRTY);  // a page that waits to be written has its place already
    }
    if (pos + len <= i->size) need = MIN(need, 32UL);  // overwrites mostly reuse their blocks
    // What waits may turn out smaller, as it gets compressed. So the disk is full only when nothing waits any more.
    for (int t = 0; fs->s->free_blocks < fs->resv + need + keep; t++) {
        if ((t && !fs->resv) || t > 40) return -ENOSPC;
        if (t > 1) ksleep_ms(25);  // somebody else is writing
        op_begin(fs);
        flush_pages(i);
        write_inode(i);
        op_end(fs);
        writeback_all(i->sb);
        op_begin(fs);
        int e = commit(fs);
        op_end(fs);
        if (e) return e;
    }
    fs->resv += need;
    v->resv += need;
    return 0;
}

static int v_truncate(struct inode *i, u64 size) {
    struct vfs *fs = FS(i);
    struct vnode *v = VI(i);
    int r = 0;
    op_begin(fs);
    if (fs->error) {
        op_end(fs);
        return -EROFS;
    }
    if (v->d.flags & VI_INLINE) {
        if (size < VECFS_INLINE_MAX) memset(v->d.data + size, 0, VECFS_INLINE_MAX - size);
        else if (i->size) {
            struct page *p = pagecache_peek(i, 0);
            if (p) page_dirty(p);
        }
        if (size > VECFS_INLINE_MAX && !pagecache_peek(i, 0)) {  // growing: move the bytes into the page cache
            u8 *t = kzalloc(4096);
            if (t) {
                memcpy(t, v->d.data, MIN(i->size, (u64)VECFS_INLINE_MAX));
                struct page *p = pagecache_fill(i, 0, t);
                if (p) page_dirty(p);
                kfree(t);
            }
        }
    } else {
        u64 old = v->d.size > i->size ? v->d.size : i->size, keepcl = DIV_ROUND_UP(size, VECFS_CLUSTER);
        i->size = size;
        bool big = old > size && (old - size) > 64 * MB;
        if (big) r = orphan_add(i);
        if (!r) r = free_from(i, keepcl);
        if (!r && old > size && size % VECFS_CLUSTER) {  // trim the cluster the new end falls into
            u64 e, cl = size / VECFS_CLUSTER;
            u32 n = DIV_ROUND_UP(size % VECFS_CLUSTER, PAGE_SIZE);
            r = map_get(fs, v, cl, &e);
            if (!r && e) {
                if (e & (VE_COMP | VE_FRAG)) r = write_cluster(i, cl, true);
                else if (VE_COUNT(e) > n) {
                    r = map_set(fs, v, cl, VE_MAKE(VE_BLOCK(e), n));
                    if (!r) {
                        bfree(fs, VE_BLOCK(e) + n, VE_COUNT(e) - n);
                        v->d.blocks -= VE_COUNT(e) - n;
                    }
                }
            }
        }
        if (big) orphan_del(i);
        if (!size && !v->d.blocks) {
            memset(v->d.data, 0, VECFS_INLINE_MAX);
            v->d.flags |= VI_INLINE;
        }
    }
    i->size = size;
    if (!r) r = write_inode(i);
    op_end(fs);
    return r;
}

static void v_evict(struct inode *i) {
    struct vfs *fs = FS(i);
    struct vnode *v = VI(i);
    if (!v) return;
    if (i->flags & INO_DIRTY) return;  // the dirty list still holds a reference
    if (i->nlink == 0 && !fs->error && !i->sb->readonly) {
        op_begin(fs);
        fs->resv -= v->resv;
        v->resv = 0;
        i->size = 0;
        if (!free_from(i, 0)) {
            orphan_del(i);
            ifree(fs, i->ino, v->d.gen);
        }
        list_del(&i->hash_link);
        op_end(fs);
    } else {
        fs->resv -= v->resv;
        list_del(&i->hash_link);
    }
    i->priv = NULL;
    kfree(v);
}

static void v_dirty(struct inode *i) { inode_mark_dirty(i); }

// ---- directories --------------------------------------------------------------------------------
static struct mbuf *dir_block(struct inode *d, u64 n) {
    u64 e;
    if (map_get(FS(d), VI(d), n / 16, &e) || !e || n % 16 >= VE_COUNT(e)) return NULL;
    return mget(FS(d), VE_BLOCK(e) + n % 16);
}

static struct vecfs_dirent *dir_scan(struct mbuf *m, const char *name, int len, u32 hash, struct vecfs_dirent **prev) {
    struct vecfs_dirent *p = NULL;
    for (u32 o = 0; o + 16 <= 4096;) {
        struct vecfs_dirent *e = (void *)(m->data + o);
        if (e->reclen < 16 || o + e->reclen > 4096 || 16u + e->namelen > e->reclen) return NULL;
        if (e->ino && e->hash == hash && e->namelen == len && !memcmp(e->name, name, len)) {
            if (prev) *prev = p;
            return e;
        }
        p = e;
        o += e->reclen;
    }
    return NULL;
}

static int dir_find(struct inode *d, const char *name, int len, struct mbuf **mb, struct vecfs_dirent **de,
    struct vecfs_dirent **prev, u64 *blk) {
    u32 h = vecfs_hash(name, len);
    for (u64 b = 0; b < d->size / 4096; b++) {
        struct mbuf *m = dir_block(d, b);
        if (!m) return -EIO;
        struct vecfs_dirent *e = dir_scan(m, name, len, h, prev);
        if (e) {
            *mb = m;
            *de = e;
            if (blk) *blk = b;
            return 0;
        }
        mput(m);
    }
    return -ENOENT;
}

static int dir_grow(struct inode *d) {  // append one block holding a single empty entry
    struct vfs *fs = FS(d);
    struct vnode *v = VI(d);
    u64 n = d->size / 4096, cl = n / 16, e;
    int r = map_get(fs, v, cl, &e);
    if (r) return r;
    if (!e || n % 16 >= VE_COUNT(e)) {
        u32 have = VE_COUNT(e), want = !e ? 1 : MIN(have * 2, 16u);
        if (!e || !try_extend(fs, VE_BLOCK(e) + have, want - have)) {
            u64 b = balloc(fs, want, e ? VE_BLOCK(e) : 0);
            if (!b) return -ENOSPC;
            for (u32 k = 0; k < have; k++) {  // relocate the cluster
                struct mbuf *o = mget(fs, VE_BLOCK(e) + k), *c = o ? mnew(fs, b + k) : NULL;
                if (!c) {
                    mput(o);
                    return -EIO;
                }
                memcpy(c->data, o->data, 4096);
                mdirty(fs, c);
                mput(c);
                mput(o);
            }
            if ((r = map_set(fs, v, cl, VE_MAKE(b, want)))) return r;
            v->d.blocks += want;
            entry_free(fs, v, e);
        } else {
            v->d.blocks += want - have;
            if ((r = map_set(fs, v, cl, VE_MAKE(VE_BLOCK(e), want)))) return r;
        }
        map_get(fs, v, cl, &e);
    }
    struct mbuf *m = mnew(fs, VE_BLOCK(e) + n % 16);
    if (!m) return -EIO;
    ((struct vecfs_dirent *)m->data)->reclen = 4096;
    mdirty(fs, m);
    mput(m);
    d->size += 4096;
    return 0;
}

static int dir_insert(struct inode *d, const char *name, int len, u64 ino, int type) {
    struct vfs *fs = FS(d);
    struct vnode *v = VI(d);
    u32 need = VECFS_DIRENT_SIZE(len);
    for (int pass = 0; pass < 2; pass++) {
        for (u64 b = v->ins_hint; b < d->size / 4096; b++) {
            struct mbuf *m = dir_block(d, b);
            if (!m) return -EIO;
            for (u32 o = 0; o < 4096;) {
                struct vecfs_dirent *e = (void *)(m->data + o);
                if (e->reclen < 16 || o + e->reclen > 4096) {
                    mput(m);
                    fs_error(fs, "directory block is corrupt");
                    return -EIO;
                }
                u32 used = e->ino ? VECFS_DIRENT_SIZE(e->namelen) : 0;
                if (e->reclen - used >= need) {
                    struct vecfs_dirent *n = (void *)((u8 *)e + used);
                    if (used) {
                        n->reclen = e->reclen - used;
                        e->reclen = used;
                    }
                    n->ino = ino;
                    n->namelen = len;
                    n->type = type;
                    n->hash = vecfs_hash(name, len);
                    memcpy(n->name, name, len);
                    mdirty(fs, m);
                    mput(m);
                    v->ins_hint = b;
                    d->mtime = d->ctime = now_timespec();
                    return 0;
                }
                o += e->reclen;
            }
            mput(m);
        }
        v->ins_hint = d->size / 4096;
        int r = dir_grow(d);
        if (r) return r;
    }
    return -ENOSPC;
}

static int dir_remove(struct inode *d, const char *name, int len) {
    struct mbuf *m;
    struct vecfs_dirent *e, *p = NULL;
    u64 b;
    int r = dir_find(d, name, len, &m, &e, &p, &b);
    if (r) return r;
    e->ino = 0;
    if (p) p->reclen += e->reclen;
    mdirty(FS(d), m);
    mput(m);
    VI(d)->ins_hint = MIN(VI(d)->ins_hint, b);
    d->mtime = d->ctime = now_timespec();
    return 0;
}

static bool dir_empty(struct inode *d) {
    for (u64 b = 0; b < d->size / 4096; b++) {
        struct mbuf *m = dir_block(d, b);
        if (!m) return false;
        for (u32 o = 0; o < 4096;) {
            struct vecfs_dirent *e = (void *)(m->data + o);
            if (e->ino || e->reclen < 16) {
                mput(m);
                return false;
            }
            o += e->reclen;
        }
        mput(m);
    }
    return true;
}

static int v_lookup(struct inode *d, const char *name, int len, struct inode **out) {
    struct vfs *fs = FS(d);
    struct mbuf *m;
    struct vecfs_dirent *e;
    op_begin(fs);
    int r = dir_find(d, name, len, &m, &e, NULL, NULL);
    if (!r) {
        u64 ino = e->ino;
        mput(m);
        *out = vecfs_iget(d->sb, ino, &r);
        if (!*out && !r) r = -EIO;
    }
    op_end(fs);
    return r;
}

static int v_create(
    struct inode *d, const char *name, int len, u32 mode, u64 rdev, const char *target, struct inode **out) {
    struct vfs *fs = FS(d);
    int tl = target ? strlen(target) : 0, r;
    if (tl > VECFS_INLINE_MAX) return -ENAMETOOLONG;
    if (fs->s->free_blocks < 64) return -ENOSPC;
    u64 ino;
    u32 gen;
    op_begin(fs);
    if (fs->error) {
        r = -EROFS;
        goto out;
    }
    if ((r = ialloc(fs, &ino, &gen))) goto out;
    struct inode *i = inode_new(d->sb);
    struct vnode *v = kzalloc(sizeof(*v));
    if (!i || !v) {
        if (i) {
            i->sb = NULL;
            iput(i);
        }
        kfree(v);
        ifree(fs, ino, gen);
        r = -ENOMEM;
        goto out;
    }
    i->ino = ino;
    i->priv = v;
    i->ops = &vecfs_ops;
    i->mode = mode;
    i->rdev = rdev;
    i->nlink = S_ISDIR(mode) ? 2 : 1;
    v->d.gen = gen;
    v->d.btime = ts_ns(i->ctime);
    v->d.flags = S_ISDIR(mode) ? 0 : VI_INLINE;
    if (target) {
        memcpy(v->d.data, target, tl);
        i->size = tl;
    }
    list_add(&fs->ihash[ino % IHASH], &i->hash_link);
    r = dir_insert(d, name, len, ino, (mode & S_IFMT) >> 12);
    if (!r) r = write_inode(i);
    if (r) {
        i->nlink = 0;
        op_end(fs);
        iput(i);
        return r;
    }
    if (S_ISDIR(mode)) d->nlink++;
    write_inode(d);
    *out = i;

out:
    op_end(fs);
    return r;
}

static int v_link(struct inode *d, const char *name, int len, struct inode *t) {
    struct vfs *fs = FS(d);
    op_begin(fs);
    int r = fs->error ? -EROFS : dir_insert(d, name, len, t->ino, (t->mode & S_IFMT) >> 12);
    if (!r) {
        t->nlink++;
        t->ctime = now_timespec();
        write_inode(t);
        write_inode(d);
    }
    op_end(fs);
    return r;
}

static int do_unlink(struct inode *d, const char *name, int len, struct inode *t) {
    if (S_ISDIR(t->mode) && !dir_empty(t)) return -ENOTEMPTY;
    int r = dir_remove(d, name, len);
    if (r) return r;
    if (S_ISDIR(t->mode)) {
        t->nlink = 0;
        d->nlink--;
    } else t->nlink--;
    t->ctime = now_timespec();
    return t->nlink ? write_inode(t) : orphan_add(t);
}

static int v_unlink(struct inode *d, const char *name, int len, struct inode *t) {
    struct vfs *fs = FS(d);
    op_begin(fs);
    int r = fs->error ? -EROFS : do_unlink(d, name, len, t);
    if (!r) write_inode(d);
    op_end(fs);
    return r;
}

static int v_rename(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *i,
    struct inode *victim) {
    struct vfs *fs = FS(od);
    // "Write a new file, then give it the old name" must never leave an empty file behind when the power goes: the
    // contents are written now, and the next commit flushes them before the journal.
    if (victim && S_ISREG(i->mode)) v_writeback(i);
    op_begin(fs);
    int r = fs->error ? -EROFS : 0;
    if (!r && victim) {  // retarget the existing entry: atomic replacement
        struct mbuf *m;
        struct vecfs_dirent *e;
        if (S_ISDIR(victim->mode) && !dir_empty(victim)) r = -ENOTEMPTY;
        if (!r) r = dir_find(nd, nn, nl, &m, &e, NULL, NULL);
        if (!r) {
            e->ino = i->ino;
            e->type = (i->mode & S_IFMT) >> 12;
            mdirty(fs, m);
            mput(m);
            if (S_ISDIR(victim->mode)) {
                victim->nlink = 0;
                nd->nlink--;
            } else victim->nlink--;
            victim->ctime = nd->mtime = nd->ctime = now_timespec();
            r = victim->nlink ? write_inode(victim) : orphan_add(victim);
        }
    } else if (!r) {
        r = dir_insert(nd, nn, nl, i->ino, (i->mode & S_IFMT) >> 12);
    }
    if (!r) r = dir_remove(od, on, ol);
    if (!r) {
        if (S_ISDIR(i->mode) && od != nd) {
            od->nlink--;
            nd->nlink++;
        }
        i->ctime = now_timespec();
        write_inode(i);
        write_inode(od);
        if (nd != od) write_inode(nd);
    }
    op_end(fs);
    return r;
}

static int v_readlink(struct inode *i, char *buf, int n) {
    int l = MIN((int)i->size, n);
    memcpy(buf, VI(i)->d.data, l);
    return l;
}

static int v_readdir(struct inode *d, struct dirctx *c) {
    struct vfs *fs = FS(d);
    op_begin(fs);
    int r = 0;
    for (u64 b = c->pos / 4096; b < d->size / 4096; b++) {
        struct mbuf *m = dir_block(d, b);
        if (!m) {
            r = -EIO;
            break;
        }
        for (u32 o = 0; o + 16 <= 4096;) {
            struct vecfs_dirent *e = (void *)(m->data + o);
            if (e->reclen < 16 || o + e->reclen > 4096) {
                r = -EIO;
                break;
            }
            u64 at = b * 4096 + o;
            if (e->ino && (s64)at >= c->pos && c->emit(c, e->name, e->namelen, e->ino, e->type, at + e->reclen)) {
                mput(m);
                goto out;
            }
            o += e->reclen;
        }
        mput(m);
        if (r) break;
        c->pos = (b + 1) * 4096;
    }

out:
    op_end(fs);
    return r;
}

static const struct inode_ops vecfs_ops = { .lookup = v_lookup,
    .create = v_create,
    .link = v_link,
    .unlink = v_unlink,
    .rename = v_rename,
    .readlink = v_readlink,
    .truncate = v_truncate,
    .readpage = v_readpage,
    .writeback = v_writeback,
    .write_begin = v_write_begin,
    .dirty = v_dirty,
    .evict = v_evict,
    .readdir = v_readdir };

// ---- mounting -----------------------------------------------------------------------------------
static int v_sync(struct super *sb) {
    struct vfs *fs = sb->priv;
    op_begin(fs);
    int r = commit(fs);
    op_end(fs);
    return r;
}

static int v_statfs(struct super *sb, struct statfs *st) {
    struct vfs *fs = sb->priv;
    u64 pend = 0;
    for (struct frange *f = fs->frees; f; f = f->next) pend += f->count;
    st->f_type = 0x56454346;
    st->f_bsize = st->f_frsize = 4096;
    st->f_blocks = fs->s->nblocks - fs->s->data_start;
    st->f_bfree = fs->s->free_blocks + pend;
    st->f_bavail = st->f_bfree > fs->resv + 64 ? st->f_bfree - fs->resv - 64 : 0;
    st->f_files = fs->s->ninodes + st->f_bfree / 4;
    st->f_ffree = fs->s->free_inodes + st->f_bfree / 4;
    st->f_namelen = 255;
    return 0;
}

static void v_umount(struct super *sb) {
    struct vfs *fs = sb->priv;
    op_begin(fs);
    if (!sb->readonly && !commit(fs)) {
        u8 *z = kzalloc(4096);
        blk_flush(fs->bd);
        if (z) {
            blk_write(fs->bd, fs->s->journal_start * 4096, z, 4096);
            blk_write(fs->bd, (fs->s->nblocks - 1) * 4096, fs->s, 4096);
        }
        blk_flush(fs->bd);
        kfree(z);
    }
    shrink_bufs(fs, 0);
    mutex_unlock(&fs->lock);
    kfree(fs->bounce);
    kfree(fs->zbuf);
    vfree(fs->grp_free);
    kfree(fs->s);
    kfree(fs);
    kfree(sb);
}

struct super *vecfs_mount(struct blkdev *bd, bool ro, int *err) {
    struct vecfs_super *s = kmalloc(4096);
    struct super *sb = kzalloc(sizeof(*sb));
    struct vfs *fs = kzalloc(sizeof(*fs));
    *err = -ENOMEM;
    if (!s || !sb || !fs) goto fail;
    for (int k = 0; k < 2; k++) {  // primary, then the backup copy
        u64 at = k ? bd->sectors * bd->sector_size / 4096 - 1 : 0;
        if ((*err = blk_read(bd, at * 4096, s, 4096))) goto fail;
        *err = -EINVAL;
        if (!memcmp(s->magic, VECFS_MAGIC, 8) && s->version == 1 && crc32c(0, s, 4092) == s->crc) {
            *err = 0;
            if (k) kprintf("vecfs: %s: using the backup superblock\n", bd->name);
            break;
        }
    }
    if (*err) goto fail;
    if (s->nblocks > bd->sectors * bd->sector_size / 4096) {
        kprintf("vecfs: %s: device is smaller than the filesystem\n", bd->name);
        *err = -EINVAL;
        goto fail;
    }
    if ((s->flags & VECFS_SB_READONLY) || bd->readonly) ro = true;
    if (!bd->readonly && s->journal_len) {
        if ((*err = journal_replay(bd, s, &fs->seq)) || (*err = blk_read(bd, 0, s, 4096))) goto fail;
    }
    *err = -ENOMEM;
    fs->ngroups = DIV_ROUND_UP(s->nblocks, (u64)VECFS_GROUP_BLOCKS);
    fs->grp_free = vmalloc(fs->ngroups * 2);
    fs->bounce = kmalloc(VECFS_CLUSTER);
    fs->zbuf = kmalloc(VECFS_CLUSTER + 4096);
    if (!fs->grp_free || !fs->bounce || !fs->zbuf) goto fail;
    memset(fs->grp_free, 0xff, fs->ngroups * 2);
    fs->sb = sb;
    fs->bd = bd;
    fs->s = s;
    fs->goal = s->data_start;
    fs->itab.d = s->itab;
    mutex_init(&fs->lock);
    list_init(&fs->lru);
    list_init(&fs->dirty);
    for (int k = 0; k < IHASH; k++) list_init(&fs->ihash[k]);
    list_init(&fs->orphans);
    fs->maxdirty = MIN(s->journal_len / 2, total_pages / 32);
    fs->maxdirty = MIN(fs->maxdirty, 2048);
    list_init(&sb->inodes);
    list_init(&sb->link);
    sb->fstype = "vecfs";
    sb->magic = 0x56454346;
    sb->readonly = ro;
    sb->priv = fs;
    sb->sync = v_sync;
    sb->statfs = v_statfs;
    sb->umount = v_umount;
    mutex_lock(&fs->lock);
    struct inode *root = vecfs_iget(sb, VECFS_ROOT_INO, err);
    mutex_unlock(&fs->lock);
    if (!root || !(sb->root = d_make_root(root))) goto fail;
    if (!ro) {
        op_begin(fs);
        s->mount_count++;
        s->mounted = realtime_ns();
        int n = 0;
        for (u64 ino = s->orphan_head; ino && n < 100000; n++) {  // finish what a crash interrupted
            int e = 0;
            struct inode *i = vecfs_iget(sb, ino, &e);
            if (!i) break;
            struct vnode *v = VI(i);
            v->orphan = true;
            v->i = i;
            list_add_tail(&fs->orphans, &v->olink);
            ino = v->d.next;
        }
        while (!list_empty(&fs->orphans)) {
            struct inode *i = list_first(&fs->orphans, struct vnode, olink)->i;
            if (i->nlink) {
                free_from(i, DIV_ROUND_UP(i->size, VECFS_CLUSTER));
                orphan_del(i);
                write_inode(i);
            }
            mutex_unlock(&fs->lock);
            iput(i);  // nlink 0: evict deletes it
            mutex_lock(&fs->lock);
        }
        if (n) kprintf("vecfs: %s: cleaned up %d unfinished deletions\n", bd->name, n);
        struct mbuf *b = mget(fs, s->bitmap_start);
        if (b) {
            mdirty(fs, b);
            mput(b);
        }
        commit(fs);
        op_end(fs);
    }
    *err = 0;
    return sb;

fail:
    if (fs) {
        kfree(fs->bounce);
        kfree(fs->zbuf);
        vfree(fs->grp_free);
    }
    kfree(fs);
    kfree(s);
    kfree(sb);
    return NULL;
}
