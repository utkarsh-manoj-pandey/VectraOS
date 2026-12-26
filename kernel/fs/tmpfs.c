// SPDX-License-Identifier: GPL-3.0-or-later
// Memory filesystems: tmpfs (also the live root), devfs, and unnamed memory files.
#include "drivers.h"
#include "fs.h"

// id: stable readdir cookie
struct tent {
    struct list link;
    struct inode *ino;
    s64 id;
    int len;
    char name[];
};

struct tdir {
    struct list ents;
    u64 nent;
    s64 next_id;
};

struct dentry *d_make_root(struct inode *i);
static const struct inode_ops tmpfs_ops;

static struct tent *tfind(struct inode *dir, const char *n, int len) {
    struct tdir *td = dir->priv;
    struct tent *e;
    list_for_each(e, &td->ents, link) if (e->len == len && !memcmp(e->name, n, len)) return e;
    return NULL;
}

static int tadd(struct inode *dir, const char *n, int len, struct inode *ino) {
    struct tdir *td = dir->priv;
    struct tent *e = kmalloc(sizeof(*e) + len + 1);
    if (!e) return -ENOMEM;
    e->ino = iget(ino);
    e->id = ++td->next_id;
    e->len = len;
    memcpy(e->name, n, len);
    e->name[len] = 0;
    list_add_tail(&td->ents, &e->link);
    dir->size = ++td->nent;
    dir->mtime = dir->ctime = now_timespec();
    return 0;
}

static void tdel(struct inode *dir, struct tent *e) {
    struct tdir *td = dir->priv;
    list_del(&e->link);
    dir->size = --td->nent;
    dir->mtime = dir->ctime = now_timespec();
    iput(e->ino);
    kfree(e);
}

static int t_lookup(struct inode *dir, const char *n, int len, struct inode **out) {
    struct tent *e = tfind(dir, n, len);
    if (!e) return -ENOENT;
    *out = iget(e->ino);
    return 0;
}

static struct inode *t_inode(struct super *sb, u32 mode, u64 rdev, const char *target) {
    struct inode *i = inode_new(sb);
    if (!i) return NULL;
    i->mode = mode;
    i->rdev = rdev;
    i->ops = &tmpfs_ops;
    i->flags = INO_ANON | INO_NAMED;
    i->seals = F_SEAL_SEAL;
    if (S_ISDIR(mode)) {
        struct tdir *td = kzalloc(sizeof(*td));
        if (!td) {
            iput(i);
            return NULL;
        }
        list_init(&td->ents);
        i->priv = td;
        i->nlink = 2;
    }
    if (S_ISLNK(mode)) {
        i->priv = kstrdup(target);
        if (!i->priv) {
            iput(i);
            return NULL;
        }
        i->size = strlen(target);
    }
    return i;
}

static int t_create(
    struct inode *dir, const char *n, int len, u32 mode, u64 rdev, const char *target, struct inode **out) {
    struct inode *i = t_inode(dir->sb, mode, rdev, target);
    if (!i) return -ENOMEM;
    int e = tadd(dir, n, len, i);
    if (e) {
        iput(i);
        return e;
    }
    if (S_ISDIR(mode)) {
        dir->nlink++;
        i->flags |= dir->flags & INO_NOCACHE;
    }
    *out = i;
    return 0;
}

static int t_link(struct inode *dir, const char *n, int len, struct inode *t) {
    int e = tadd(dir, n, len, t);
    if (!e) t->nlink++;
    return e;
}

static int t_unlink(struct inode *dir, const char *n, int len, struct inode *v) {
    struct tent *e = tfind(dir, n, len);
    if (!e) return -ENOENT;
    if (S_ISDIR(v->mode)) {
        if (((struct tdir *)v->priv)->nent) return -ENOTEMPTY;
        dir->nlink--;
        v->nlink = 0;
    } else v->nlink--;
    v->ctime = now_timespec();
    tdel(dir, e);
    return 0;
}

static int t_rename(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl,
    struct inode *ino, struct inode *victim) {
    if (victim && S_ISDIR(victim->mode) && ((struct tdir *)victim->priv)->nent) return -ENOTEMPTY;
    int e = tadd(nd, nn, nl, ino);
    if (e) return e;
    if (victim) t_unlink(nd, nn, nl, victim);  // the older one of the two with this name
    struct tent *o = tfind(od, on, ol);
    if (o) tdel(od, o);
    if (S_ISDIR(ino->mode) && od != nd) {
        od->nlink--;
        nd->nlink++;
    }
    return 0;
}

static int t_readlink(struct inode *i, char *buf, int n) {
    int l = MIN((int)i->size, n);
    memcpy(buf, i->priv, l);
    return l;
}

static int t_readdir(struct inode *dir, struct dirctx *c) {
    struct tdir *td = dir->priv;
    struct tent *e;
    list_for_each(e, &td->ents, link) {
        if (e->id <= c->pos) continue;
        if (c->emit(c, e->name, e->len, e->ino->ino, (e->ino->mode & S_IFMT) >> 12, e->id)) return 0;
        c->pos = e->id;
    }
    return 0;
}

static void t_evict(struct inode *i) {
    static struct list doomed = LIST_INIT(doomed);
    static bool busy;
    if (S_ISDIR(i->mode) &&
        i->priv) {  // it has names only when everything is unmounted. A loop: they can be nested deeply
        struct tdir *td = i->priv;
        struct tent *e, *t;
        list_for_each_safe(e, t, &td->ents, link) {
            list_del(&e->link);
            list_add(&doomed, &e->link);
        }
        while (!busy && !list_empty(&doomed)) {
            busy = true;
            e = list_first(&doomed, struct tent, link);
            list_del(&e->link);
            iput(e->ino);
            kfree(e);
            busy = false;
        }
    }
    if (S_ISDIR(i->mode) || S_ISLNK(i->mode)) {
        kfree(i->priv);
        i->priv = NULL;
    }
}

static int t_write_begin(struct inode *i, u64 pos, u64 len) {
    (void)i;
    (void)pos;
    return (len >> PAGE_SHIFT) + 512 > free_page_count + cached_page_count + anon_page_count / 2 ? -ENOSPC : 0;
}

static int t_statfs(struct super *sb, struct statfs *st) {
    st->f_type = sb->magic;
    st->f_bsize = 4096;
    st->f_blocks = total_pages / 2;
    st->f_bfree = st->f_bavail = MIN((free_page_count + cached_page_count), total_pages / 2);
    st->f_files = st->f_ffree = 100000;
    st->f_namelen = 255;
    return 0;
}

static const struct inode_ops tmpfs_ops = { .lookup = t_lookup,
    .create = t_create,
    .link = t_link,
    .unlink = t_unlink,
    .rename = t_rename,
    .readlink = t_readlink,
    .readdir = t_readdir,
    .evict = t_evict,
    .write_begin = t_write_begin };

static struct super *mem_super(const char *type, u32 magic, u32 mode) {
    struct super *sb = kzalloc(sizeof(*sb));
    if (!sb) return NULL;
    sb->fstype = type;
    sb->magic = magic;
    sb->statfs = t_statfs;
    list_init(&sb->inodes);
    list_init(&sb->link);
    struct inode *r = t_inode(sb, S_IFDIR | mode, 0, NULL);
    sb->root = r ? d_make_root(r) : NULL;
    if (!sb->root) {
        kfree(sb);
        return NULL;
    }
    return sb;
}

static void t_umount(struct super *sb) { kfree(sb); }

struct super *tmpfs_mount(u32 mode) {
    struct super *sb = mem_super("tmpfs", 0x01021994, mode);
    if (sb) sb->umount = t_umount;
    return sb;
}

struct inode *tmpfs_new_file(const char *name, u32 mode) {
    static struct super *anon;
    (void)name;
    if (!anon) anon = mem_super("memfd", 0x01021994, 0700);
    return anon ? t_inode(anon, S_IFREG | mode, 0, NULL) : NULL;
}

// What a program has sealed can't change under the hands of another one that it has given the file to.
int memfd_seal(struct file *f, u32 add) {
    struct inode *i = f->inode;
    if (!i || i->ops != &tmpfs_ops || !S_ISREG(i->mode) || add > 31) return -EINVAL;
    if (!add) return i->seals;
    if (!(f->flags & O_ACCMODE) || (i->seals & F_SEAL_SEAL)) return -EPERM;
    mutex_lock(&i->lock);  // a write that has begun ends first
    int e = (add & ~i->seals & F_SEAL_WRITE) && i->wmaps ? -EBUSY : 0;
    if (!e) i->seals |= add;
    mutex_unlock(&i->lock);
    return e;
}

struct file *memfd_new(const char *name, int flags) {
    struct inode *i = tmpfs_new_file(name, flags & 8 ? 0666 : 0777);  // MFD_NOEXEC_SEAL
    if (!i) return ERR_PTR(-ENOMEM);
    i->nlink = 0;
    if (current->proc) {
        i->uid = current->proc->cred.euid;
        i->gid = current->proc->cred.egid;
    }
    if (flags & 2) i->seals = 0;  // MFD_ALLOW_SEALING
    struct file *f = file_new(&generic_file_ops, i, NULL, O_RDWR, NULL);
    iput(i);
    return f ? f : ERR_PTR(-ENOMEM);
}

// ---- devfs: a tmpfs whose device nodes are created by drivers -----------------------------------
static struct super *devfs;

struct super *devfs_mount(void) {
    // nodes come and go
    if (!devfs) {
        devfs = mem_super("devtmpfs", 0x01021994, 0755);
        if (devfs) {
            devfs->fstype = "devtmpfs";
            devfs->root->inode->flags |= INO_NOCACHE;
        }
    }
    return devfs;
}

struct inode *devfs_find(u32 mode, u64 rdev) {  // the device behind a node that somebody has made with mknod(2)
    struct inode *i;
    if (devfs)
        list_for_each(i, &devfs->inodes,
            sb_link) if (i->fops && i->rdev == rdev && !((i->mode ^ mode) & S_IFMT) && i->nlink) return i;
    return NULL;
}

static struct inode *dev_dir(const char *name, const char **leaf) {  // "input/events" -> directory + leaf
    if (!devfs_mount()) return NULL;
    struct inode *dir = devfs->root->inode;
    const char *s;
    while ((s = strchr(name, '/'))) {
        struct tent *e = tfind(dir, name, s - name);
        struct inode *n = NULL;
        if (e) n = e->ino;
        else if (t_create(dir, name, s - name, S_IFDIR | 0755, 0, NULL, &n)) return NULL;
        else iput(n);
        dir = n;
        name = s + 1;
    }
    *leaf = name;
    return dir;
}

int devfs_add(const char *name, u32 mode, u64 rdev, const struct file_ops *ops, void *priv) {
    const char *leaf;
    struct inode *dir = dev_dir(name, &leaf), *i;
    if (!dir) return -ENOMEM;
    if (tfind(dir, leaf, strlen(leaf))) return -EEXIST;
    int e = t_create(dir, leaf, strlen(leaf), mode, rdev, NULL, &i);
    if (e) return e;
    i->fops = ops;
    i->priv = priv;
    iput(i);  // the directory entry keeps its own reference
    return 0;
}

void devfs_remove(const char *name) {
    const char *leaf;
    struct inode *dir = dev_dir(name, &leaf);
    struct tent *e = dir ? tfind(dir, leaf, strlen(leaf)) : NULL;
    if (!e) return;
    if (!S_ISDIR(e->ino->mode)) e->ino->nlink = 0;
    tdel(dir, e);  // devfs lookups are never cached, so nothing else refers to it
}
