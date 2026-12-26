// SPDX-License-Identifier: GPL-3.0-or-later
// Virtual filesystem core: dentry cache, path walking, permissions, open files, descriptor tables, mounts.
#include "drivers.h"
#include "syscall.h"

#define DHASH 8192
static struct list dhash[DHASH];
static struct list d_lru = LIST_INIT(d_lru);
static int d_unused;
struct list all_supers = LIST_INIT(all_supers);
struct dentry *root_dentry;
static struct mutex rename_lock = MUTEX_INIT(rename_lock);

struct timespec now_timespec(void) {
    s64 t = realtime_ns();
    return (struct timespec){ t / (s64)NSEC_PER_SEC, t % (s64)NSEC_PER_SEC };
}

u64 make_dev(u32 ma, u32 mi) { return ((u64)(ma & 0xfff) << 8) | (mi & 0xff) | ((u64)(mi & ~0xff) << 12); }

// ---- inodes -------------------------------------------------------------------------------------
struct inode *inode_new(struct super *sb) {
    static u64 next_ino = 1;
    struct inode *i = kzalloc(sizeof(*i));
    if (!i) return NULL;
    i->sb = sb;
    i->refs = 1;
    i->nlink = 1;
    i->ino = next_ino++;
    i->atime = i->mtime = i->ctime = now_timespec();
    mutex_init(&i->lock);
    list_init(&i->hash_link);
    list_init(&i->dirty_link);
    list_init(&i->sb_link);
    list_init(&i->flocks);
    if (sb) list_add_tail(&sb->inodes, &i->sb_link);
    return i;
}

struct inode *iget(struct inode *i) {
    i->refs++;
    return i;
}

void iput(struct inode *i) {
    if (!i) return;
    if (i->flags & INO_WATCHED) watch_iput(i);
    // deleted, and only the dirty list still wants it: skip the write
    if (i->refs == 2 && !i->nlink && (i->flags & INO_DIRTY)) {
        i->flags &= ~INO_DIRTY;
        list_del(&i->dirty_link);
        i->refs--;
    }
    if (--i->refs > 0) return;
    i->refs = 1;  // keep it alive while evict may sleep
    if (i->ops && i->ops->evict) i->ops->evict(i);
    if (i->refs == 1) pagecache_truncate(i, 0);
    if (--i->refs > 0) return;  // looked up again meanwhile
    pagecache_truncate(i, 0);
    list_del(&i->hash_link);
    list_del(&i->sb_link);
    list_del(&i->dirty_link);
    kfree(i);
}

// ---- dentries -----------------------------------------------------------------------------------
static u32 name_hash(struct dentry *p, const char *n, int len) {
    u32 h = (u32)((u64)p >> 5) * 0x9E3779B1u;
    for (int i = 0; i < len; i++) h = (h ^ (u8)n[i]) * 16777619u;
    return h ^ (h >> 15);
}

static struct dentry *d_alloc(struct dentry *parent, const char *name, int len, struct inode *ino) {
    struct dentry *d = kzalloc(sizeof(*d));
    if (!d || !(d->name = kstrndup(name, len))) {
        kfree(d);
        return NULL;
    }
    d->len = len;
    d->inode = ino;
    d->refs = 1;
    list_init(&d->lru);
    list_init(&d->hash_link);
    list_init(&d->children);
    list_init(&d->sibling);
    d->parent = parent ? dget(parent) : d;
    if (parent) {
        d->hash = name_hash(parent, name, len);
        list_add(&dhash[d->hash % DHASH], &d->hash_link);
        list_add(&parent->children, &d->sibling);
        d->hashed = true;
    }
    return d;
}

struct dentry *dget(struct dentry *d) {
    if (d->refs++ == 0) {
        list_del(&d->lru);
        d_unused--;
    }
    return d;
}

static void d_unhash(struct dentry *d) {
    if (d->hashed) {
        list_del(&d->hash_link);
        d->hashed = false;
    }
}

static struct dentry *d_free(struct dentry *d) {  // returns the folder: its reference belongs to the caller now
    struct dentry *p = d->parent == d ? NULL : d->parent;
    d_unhash(d);
    list_del(&d->sibling);
    struct inode *i = d->inode;
    kfree(d->name);
    kfree(d);
    if (i) iput(i);
    return p;
}

// Takes one reference away, and with the last one of a removed entry that of its folder, and so on. That is a loop
// because folders can be nested deeper than the stack.
static void d_drop(struct dentry *d) {
    while (d && --d->refs <= 0) {
        BUG_ON(d->refs < 0);
        if (d->hashed) {
            list_add(&d_lru, &d->lru);
            d_unused++;
            return;
        }
        d = d_free(d);
    }
}

static bool d_shrinking;
static struct waitq shrink_wq = { LIST_INIT(shrink_wq.head) };

static void d_shrink(int target) {
    if (d_shrinking) return;
    d_shrinking = true;
    while (d_unused > target && !list_empty(&d_lru)) {
        struct dentry *d = list_entry(d_lru.prev, struct dentry, lru);
        list_del(&d->lru);
        d_unused--;
        d_drop(d_free(d));
    }
    d_shrinking = false;
    wake_all(&shrink_wq);
}

// With a name the contents of its file go as well, so with much memory many names are kept: up to one percent of it.
void dput(struct dentry *d) {
    d_drop(d);
    int most = CLAMP(ram_pages / 32, 6000UL, 40000UL);
    if (d_unused > most || (memory_low() && d_unused > 256)) d_shrink(memory_low() ? 128 : most - most / 8);
}

static struct dentry *d_find(struct dentry *dir, const char *name, int len) {
    u32 h = name_hash(dir, name, len);
    struct dentry *d;
    list_for_each(d, &dhash[h % DHASH],
        hash_link) if (d->hash == h && d->parent == dir && d->len == len && !memcmp(d->name, name, len)) return dget(d);
    return NULL;
}

struct dentry *d_lookup_child(struct dentry *dir, const char *name, int len) {
    struct inode *di = dir->inode, *ino = NULL;
    if (len > 255) return ERR_PTR(-ENAMETOOLONG);
    struct dentry *d = d_find(dir, name, len);
    if (d && (d->mounted || !(di->flags & INO_NOCACHE))) return d;
    if (d) {
        d_unhash(d);
        dput(d);
    }
    if (!di->ops->lookup) return ERR_PTR(-ENOTDIR);
    mutex_lock(&di->lock);
    d = (di->flags & INO_NOCACHE) ? NULL : d_find(dir, name, len);  // someone else may have looked it up
    if (!d) {
        int e = di->ops->lookup(di, name, len, &ino);
        if (e && e != -ENOENT) {
            mutex_unlock(&di->lock);
            return ERR_PTR(e);
        }
        d = d_alloc(dir, name, len, e ? NULL : ino);
        if (!d) {
            iput(ino);
            d = ERR_PTR(-ENOMEM);
        }
    }
    mutex_unlock(&di->lock);
    return d;
}

static struct dentry *d_parent(struct dentry *d) {  // new reference; crosses mount points upward
    struct dentry *top = current && current->proc && current->proc->fs ? current->proc->fs->root : root_dentry;
    while (d != top && d->inode && d->inode->sb->root == d && d->inode->sb->mountpoint) d = d->inode->sb->mountpoint;
    return dget(d == top ? d : d->parent);
}

static struct dentry *d_cross(struct dentry *d) {  // consumes and returns a reference
    while (d->mounted) {
        struct dentry *r = dget(d->mounted->root);
        dput(d);
        d = r;
    }
    return d;
}

int d_path(struct dentry *d, char *buf, int n) {
    int at = n - 1;
    buf[at] = 0;
    dget(d);
    struct dentry *top = root_dentry;
    while (d != top) {
        if (d->inode && d->inode->sb->root == d) {
            struct dentry *m = d->inode->sb->mountpoint;
            if (!m) break;  // an anonymous filesystem (pipes, memory files)
            dget(m);
            dput(d);
            d = m;
            continue;
        }
        if (d->parent == d) break;
        if (at - d->len - 1 < 0) {
            dput(d);
            return -ERANGE;
        }
        at -= d->len;
        memcpy(buf + at, d->name, d->len);
        buf[--at] = '/';
        struct dentry *p = dget(d->parent);
        dput(d);
        d = p;
    }
    dput(d);
    if (at == n - 1) buf[--at] = '/';
    memmove(buf, buf + at, n - at);
    return n - at - 1;
}

// ---- permissions --------------------------------------------------------------------------------
u32 my_uid(void) { return current->real_ids ? current->proc->cred.uid : current->proc->cred.euid; }
bool is_root(void) { return !current->proc || my_uid() == 0; }

bool in_group(u32 g) {
    struct cred *c = &current->proc->cred;
    if ((current->real_ids ? c->gid : c->egid) == g) return true;
    for (int i = 0; i < c->ngroups; i++)
        if (c->groups[i] == g) return true;
    return false;
}

int inode_permission(struct inode *i, int mask) {
    if (!current->proc) return 0;
    if (is_root()) return (mask & 1) && !S_ISDIR(i->mode) && !(i->mode & 0111) ? -EACCES : 0;
    int m = i->mode;
    if (my_uid() == i->uid) m >>= 6;
    else if (in_group(i->gid)) m >>= 3;
    return (m & mask) == mask ? 0 : -EACCES;
}

// The set-group-ID bit when a file changes: only one that has no meaning for running the file may stay, for members of
// the group.
u32 setgid_lost(struct inode *i) {
    return i->mode & S_ISGID && (i->mode & 010 || (!is_root() && !in_group(i->gid))) ? S_ISGID : 0;
}

void drop_setid(struct inode *i) {
    if (!is_root()) i->mode &= ~(S_ISUID | setgid_lost(i));
}

static int unveil_perms(struct dentry *d) {  // OpenBSD-style filesystem sandbox: 4 r, 2 w, 1 x, 8 create
    struct proc *p = current->proc;
    if (!p || !p->unveil_active) return 15;
    for (;;) {
        struct unveil *u;
        list_for_each(u, &p->unveils, link) if (u->d == d) return u->perms;
        if (d->inode && d->inode->sb->root == d && d->inode->sb->mountpoint) {
            d = d->inode->sb->mountpoint;
            continue;
        }
        if (d->parent == d) return 0;
        d = d->parent;
    }
}

bool vfs_unveil_ok(struct dentry *d, int want) { return (unveil_perms(d) & want) == want; }

// paths add up until the first call without a path; from then on they can only be narrowed
int vfs_unveil(const char *path, int perms) {
    struct proc *p = current->proc;
    if (!path) {
        p->unveil_active = p->unveil_locked = true;
        return 0;
    }
    bool was = p->unveil_active;
    if (!p->unveil_locked) p->unveil_active = false;  // the caller may still see everything
    struct dentry *d = path_get(path, LOOKUP_FOLLOW);
    p->unveil_active = was;
    if (IS_ERR(d)) return PTR_ERR(d);
    struct unveil *u;
    // can only narrow
    if (p->unveil_locked) {
        int have = unveil_perms(d);
        if ((have & perms) != perms) {
            dput(d);
            return -EPERM;
        }
    }
    list_for_each(u, &p->unveils, link) if (u->d == d) {
        u->perms = perms;
        dput(d);
        p->unveil_active = true;
        return 0;
    }
    if (!(u = kmalloc(sizeof(*u)))) {
        dput(d);
        return -ENOMEM;
    }
    u->d = d;
    u->perms = perms;
    list_add_tail(&p->unveils, &u->link);
    p->unveil_active = true;
    return 0;
}

// In folders like /tmp, links of other people are not followed, and their files are not opened by somebody who wants to
// create one.
static bool sticky_trap(struct inode *dir, struct inode *i) {
    return current->proc && (dir->mode & 01002) == 01002 && i->uid != dir->uid && i->uid != my_uid();
}

// ---- path lookup --------------------------------------------------------------------------------
#define PATHBUF 8192
int path_lookup(struct dentry *base, const char *path, int flags, struct lookup *out) {
    struct fsctx *fs = current && current->proc ? current->proc->fs : NULL;
    struct dentry *root = fs ? fs->root : root_dentry;
    struct dentry *d = dget(path[0] == '/' ? root : base ? base : fs ? fs->cwd : root_dentry);
    int links = 0, err = 0;
    out->last_len = out->dots = 0;
    out->last_dir = false;
    if (!*path && !base) {
        dput(d);
        return -ENOENT;
    }
    char *buf = kmalloc(PATHBUF);
    if (!buf) {
        dput(d);
        return -ENOMEM;
    }
    if (strlcpy(buf, path, PATHBUF / 2) >= PATHBUF / 2) {
        err = -ENAMETOOLONG;
        goto fail;
    }
    d = d_cross(d);
    char *p = buf;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) break;
        char *e = p;
        while (*e && *e != '/') e++;
        int len = e - p;
        char *q = e;
        while (*q == '/') q++;
        bool last = !*q, slash = *e == '/';
        if (!d->inode || !S_ISDIR(d->inode->mode)) {
            err = -ENOTDIR;
            goto fail;
        }
        if ((err = inode_permission(d->inode, 1))) goto fail;
        bool dot = len == 1 && p[0] == '.', dotdot = len == 2 && p[0] == '.' && p[1] == '.';
        if (last && (flags & LOOKUP_PARENT)) {
            if (len > 255) {
                err = -ENAMETOOLONG;
                goto fail;
            }
            if (dot || dotdot) out->dots = len;
            else {
                memcpy(out->last, p, len);
                out->last[len] = 0;
                out->last_len = len;
            }
            out->last_dir = slash;
            break;
        }
        if (dot) {
            p = q;
            continue;
        }
        if (dotdot) {
            struct dentry *n = d_parent(d);
            dput(d);
            d = d_cross(n);
            p = q;
            continue;
        }
        struct dentry *c = d_lookup_child(d, p, len);
        if (IS_ERR(c)) {
            err = PTR_ERR(c);
            goto fail;
        }
        c = d_cross(c);
        if (!c->inode) {
            dput(c);
            err = -ENOENT;
            goto fail;
        }
        if (S_ISLNK(c->inode->mode) && (!last || slash || (flags & LOOKUP_FOLLOW))) {
            if (last && sticky_trap(d->inode, c->inode)) {
                dput(c);
                err = -EACCES;
                goto fail;
            }
            struct dentry *to = c->inode->ops->jump && links < 40 ? c->inode->ops->jump(c->inode) : NULL;
            if (to) {
                links++;
                dput(c);
                if (IS_ERR(to)) {
                    err = PTR_ERR(to);
                    goto fail;
                }
                dput(d);
                d = to;
                if (slash && !S_ISDIR(d->inode->mode)) {
                    err = -ENOTDIR;
                    goto fail;
                }
                p = q;
                continue;
            }
            char *nb = kmalloc(PATHBUF);
            int n = ++links > 40 ? -ELOOP : !nb ? -ENOMEM : c->inode->ops->readlink(c->inode, nb, PATHBUF / 2);
            dput(c);
            if (n < 0) {
                kfree(nb);
                err = n;
                goto fail;
            }
            nb[n] = 0;
            size_t rest = strlen(q);
            if (n + rest + 2 > PATHBUF) {
                kfree(nb);
                err = -ENAMETOOLONG;
                goto fail;
            }
            if (rest || slash) {
                nb[n] = '/';
                memcpy(nb + n + 1, q, rest + 1);
            }
            if (nb[0] == '/') {
                dput(d);
                d = d_cross(dget(root));
            }
            kfree(buf);
            p = buf = nb;
            continue;
        }
        dput(d);
        d = c;
        if (slash && !S_ISDIR(d->inode->mode)) {
            err = -ENOTDIR;
            goto fail;
        }
        p = q;
    }
    if ((flags & (LOOKUP_DIR | LOOKUP_PARENT)) && !S_ISDIR(d->inode->mode)) {
        err = -ENOTDIR;
        goto fail;
    }
    if (current && current->proc && current->proc->unveil_active && !unveil_perms(d)) {
        err = -ENOENT;
        goto fail;
    }
    kfree(buf);
    out->d = d;
    return 0;

fail:
    kfree(buf);
    dput(d);
    return err;
}

struct dentry *path_get(const char *path, int flags) {
    struct lookup *l = kmalloc(sizeof(*l));
    if (!l) return ERR_PTR(-ENOMEM);
    int e = path_lookup(NULL, path, flags, l);
    struct dentry *d = e ? ERR_PTR(e) : l->d;
    kfree(l);
    return d;
}

// ---- open files ---------------------------------------------------------------------------------
struct file *file_new(const struct file_ops *ops, struct inode *ino, struct dentry *d, u32 flags, void *priv) {
    struct file *f = kzalloc(sizeof(*f));
    if (!f) return NULL;
    f->ops = ops;
    f->flags = flags;
    f->refs = 1;
    f->priv = priv;
    f->inode = ino ? iget(ino) : NULL;
    f->dentry = d ? dget(d) : NULL;
    list_init(&f->epitems);
    return f;
}

struct file *file_get(struct file *f) {
    f->refs++;
    return f;
}

void flock_release(struct file *f);

void file_put(struct file *f) {
    if (!f || --f->refs) return;
    f->refs = 1;
    if (!(f->flags & O_PATH)) watch_file(f->dentry, f->flags & O_ACCMODE ? IN_CLOSE_WRITE : IN_CLOSE_NOWRITE);
    epoll_file_closed(f);
    flock_release(f);
    if (f->ops->release) f->ops->release(f);
    if (f->writer) f->inode->writers--;
    if (f->dentry) dput(f->dentry);
    if (f->inode) iput(f->inode);
    kfree(f);
}

static const struct file_ops path_ops;  // O_PATH: a name only, nothing can be done with the file itself

static struct file *open_inode(struct dentry *d, u32 flags) {
    struct inode *i = d->inode;
    if ((S_ISCHR(i->mode) || S_ISBLK(i->mode)) && !(flags & O_PATH) && i->sb && i->sb->nodev) return ERR_PTR(-EACCES);
    if (S_ISFIFO(i->mode) && !(flags & O_PATH)) return fifo_open(d, flags);
    if ((S_ISCHR(i->mode) || S_ISBLK(i->mode)) && !(flags & O_PATH) && !i->fops && !(i = devfs_find(i->mode, i->rdev)))
        return ERR_PTR(-ENXIO);
    bool writer = flags & O_ACCMODE && S_ISREG(i->mode);
    if (writer && i->writers < 0) return ERR_PTR(-ETXTBSY);
    if (S_ISSOCK(i->mode) && !(flags & O_PATH)) return ERR_PTR(-ENXIO);
    struct file *f = file_new(flags & O_PATH ? &path_ops
            : i->fops                        ? i->fops
                                             : &generic_file_ops,
        i, d, flags & ~(O_CREAT | O_EXCL | O_NOCTTY | O_TRUNC | O_CLOEXEC), i->priv);
    if (!f) return ERR_PTR(-ENOMEM);
    if ((f->writer = writer)) i->writers++;
    if ((S_ISCHR(i->mode) || S_ISBLK(i->mode)) && !(flags & O_PATH)) {
        int e = f->ops->open ? f->ops->open(f) : S_ISCHR(i->mode) ? tty_open_hook(f, flags) : 0;
        if (e) {
            f->ops = &generic_file_ops;
            file_put(f);
            return ERR_PTR(e);
        }
    }
    if (i->ops && i->ops->open && !(flags & O_PATH)) {
        int e = i->ops->open(i, f);
        if (e) {
            f->ops = &generic_file_ops;
            file_put(f);
            return ERR_PTR(e);
        }
    }
    return f;
}

struct file *file_open(struct dentry *base, const char *path, u32 flags, u32 mode) {
    struct lookup *l = kmalloc(sizeof(*l));
    if (!l) return ERR_PTR(-ENOMEM);
    if (flags & O_PATH) flags &= O_PATH | O_DIRECTORY | O_NOFOLLOW;  // no right to read or write comes with a name
    // emptying a file is writing
    int acc = flags & O_ACCMODE, want = (acc == O_RDONLY ? 4 : acc == O_WRONLY ? 2 : 6) | (flags & O_TRUNC ? 2 : 0), e;
    if (flags & OPEN_EXEC) want = 1;
    struct dentry *d = NULL;
    struct file *f;
    bool created = false;
    if (!pledged(flags & OPEN_EXEC                                  ? PL_EXEC
                : acc == O_RDONLY && !(flags & (O_CREAT | O_TRUNC)) ? PL_RPATH
                                                                    : PL_WPATH)) {
        e = -EPERM;
        goto err;
    }
    if (flags & O_CREAT) {
        int hops = 0;
        struct dentry *at = base ? dget(base) : NULL;
        char *name = kstrdup(path);
    again:
        e = name ? path_lookup(at, name, LOOKUP_PARENT, l) : -ENOMEM;
        if (!e && (!l->last_len || l->last_dir)) {
            dput(l->d);
            e = !l->last_len && flags & O_EXCL ? -EEXIST : -EISDIR;
        }
        if (!e) {
            d = d_lookup_child(l->d, l->last, l->last_len);
            if (IS_ERR(d)) {
                e = PTR_ERR(d);
                d = NULL;
            } else {
                d = d_cross(d);
                if (!d->inode) {
                    dput(d);
                    d = NULL;
                    e = vfs_mknod(l->d, l->last, l->last_len, S_IFREG | (mode & 07777), 0, NULL, &d);
                    if (e == -EEXIST && !(flags & O_EXCL)) {
                        dput(l->d);
                        goto again;
                    }
                    created = !e;
                } else if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) {
                    e = -EEXIST;
                } else if (S_ISDIR(d->inode->mode)) {
                    e = -EISDIR;
                } else if (sticky_trap(l->d->inode, d->inode)) {
                    e = -EACCES;
                } else if (S_ISLNK(d->inode->mode)) {
                    if (flags & O_NOFOLLOW || ++hops > 40) e = -ELOOP;
                    else {  // creating through a symlink follows it
                        char *t = kmalloc(4096);
                        int n = t ? d->inode->ops->readlink(d->inode, t, 4095) : -ENOMEM;
                        if (n >= 0) {
                            t[n] = 0;
                            kfree(name);
                            name = t;
                            dput(at);
                            at = l->d;
                            dput(d);
                            d = NULL;
                            goto again;
                        }
                        kfree(t);
                        e = n;
                    }
                }
            }
            dput(l->d);
        }
        dput(at);
        kfree(name);
        if (e) goto err;
    } else {
        e = path_lookup(base, path, flags & O_NOFOLLOW ? 0 : LOOKUP_FOLLOW, l);
        if (e) goto err;
        d = l->d;
        if (S_ISLNK(d->inode->mode) && !(flags & O_PATH)) {
            e = -ELOOP;
            goto err;
        }
    }
    struct inode *i = d->inode;
    if ((flags & O_DIRECTORY) && !S_ISDIR(i->mode)) {
        e = -ENOTDIR;
        goto err;
    }
    if (flags & OPEN_EXEC && (!S_ISREG(i->mode) || (i->sb && i->sb->noexec))) {
        e = -EACCES;
        goto err;
    }
    if (!(flags & O_PATH)) {
        if (S_ISDIR(i->mode) && (acc != O_RDONLY || (flags & O_TRUNC))) {
            e = -EISDIR;
            goto err;
        }
        if (!created && (e = inode_permission(i, want))) goto err;
        if ((unveil_perms(d) & want) != want) {
            e = -EACCES;
            goto err;
        }
        if ((want & 2) && S_ISREG(i->mode) && i->sb && i->sb->readonly) {
            e = -EROFS;
            goto err;
        }
        if ((flags & O_TRUNC) && S_ISREG(i->mode) && !created) {
            if ((e = vfs_truncate(i, 0, true))) goto err;
            watch_file(d, IN_MODIFY);
        }
    }
    f = open_inode(d, flags);
    if (!IS_ERR(f) && !(flags & O_PATH)) watch_file(d, IN_OPEN);
    dput(d);
    kfree(l);
    return f;

err:
    if (d) dput(d);
    kfree(l);
    return ERR_PTR(e);
}

// A memory file has no name, but /proc/self/fd/N opens it again: with its own position, and with the rights asked for.
struct file *file_reopen(struct file *f, u32 flags) {
    struct inode *i = f->inode;
    int acc = flags & O_ACCMODE;
    int e = inode_permission(i, (acc == O_RDONLY ? 4 : acc == O_WRONLY ? 2 : 6) | (flags & O_TRUNC ? 2 : 0));
    if (!e && acc && i->writers < 0) e = -ETXTBSY;
    if (!e && (flags & O_TRUNC)) e = vfs_truncate(i, 0, true);
    if (e) return ERR_PTR(e);
    struct file *n = file_new(f->ops, i, NULL, flags & (O_ACCMODE | O_APPEND | O_NONBLOCK), f->priv);
    if (!n) return ERR_PTR(-ENOMEM);
    if ((n->writer = acc != O_RDONLY)) i->writers++;
    return n;
}

struct file *file_exec(struct file *f) {
    struct inode *i = f->inode;
    if (!i || !S_ISREG(i->mode) || inode_permission(i, 1) || (i->sb && i->sb->noexec) ||
        (current->proc->unveil_active && (!f->dentry || !(unveil_perms(f->dentry) & 1))))
        return ERR_PTR(-EACCES);
    f = file_new(i->fops ? i->fops : &generic_file_ops, i, f->dentry, O_RDONLY, i->priv);
    return f ? f : ERR_PTR(-ENOMEM);
}

ssize_t file_read(struct file *f, void *buf, size_t n, s64 *pos) {
    if ((f->flags & O_ACCMODE) == O_WRONLY || (f->flags & O_PATH)) return -EBADF;
    if (f->inode && S_ISDIR(f->inode->mode)) return -EISDIR;
    ssize_t r = f->ops->read ? f->ops->read(f, buf, n, pos) : -EINVAL;
    if (r > 0) watch_file(f->dentry, IN_ACCESS);
    return r;
}

ssize_t file_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    if ((f->flags & O_ACCMODE) == O_RDONLY || (f->flags & O_PATH)) return -EBADF;
    ssize_t r = f->ops->write ? f->ops->write(f, buf, n, pos) : -EINVAL;
    if (r <= 0) return r;
    watch_file(f->dentry, IN_MODIFY);
    if (S_ISREG(f->inode->mode)) writeback_balance(f->inode);
    return r;
}

ssize_t kernel_read(struct file *f, void *buf, size_t n, s64 pos) {
    if (!f->ops->read) return -EINVAL;
    current->kernel_io++;
    ssize_t r = f->ops->read(f, buf, n, &pos);
    current->kernel_io--;
    return r;
}

ssize_t kernel_write(struct file *f, const void *buf, size_t n, s64 pos) {
    if (!f->ops->write) return -EINVAL;
    current->kernel_io++;
    ssize_t r = f->ops->write(f, buf, n, &pos);
    current->kernel_io--;
    return r;
}

// ---- namespace operations -----------------------------------------------------------------------
int vfs_mknod(
    struct dentry *dir, const char *name, int len, u32 mode, u64 rdev, const char *target, struct dentry **out) {
    struct inode *di = dir->inode, *ino = NULL;
    if (len > 255) return -ENAMETOOLONG;
    if (!(unveil_perms(dir) & 8)) return -EACCES;
    struct dentry *d = d_lookup_child(dir, name, len);
    if (IS_ERR(d)) return PTR_ERR(d);
    int e = d->inode ? -EEXIST : di->sb->readonly ? -EROFS : di->ops->create ? inode_permission(di, 3) : -EPERM;
    if (e) {
        dput(d);
        return e;
    }
    if (di->mode & S_ISGID) {  // the group of such a folder is handed down
        if (S_ISDIR(mode)) mode |= S_ISGID;
        else if ((mode & 02010) == 02010 && !is_root() && !in_group(di->gid)) mode &= ~S_ISGID;
    }
    mutex_lock(&di->lock);
    if (d->inode) e = -EEXIST;
    else if (di->flags & INO_DEAD) e = -ENOENT;
    else {
        e = di->ops->create(di, name, len, mode, rdev, target, &ino);
        if (!e) {
            if (current->proc && ino->uid == 0) {
                ino->uid = current->proc->cred.euid;
                ino->gid = (di->mode & S_ISGID) ? di->gid : current->proc->cred.egid;
            }
            if (ino->ops && ino->ops->dirty) ino->ops->dirty(ino);
            d->inode = ino;  // the negative dentry becomes positive
        }
    }
    mutex_unlock(&di->lock);
    if (e) {
        dput(d);
        return e;
    }
    watch_name(di, IN_CREATE | (S_ISDIR(mode) ? IN_ISDIR : 0), 0, name, len);
    if (out) *out = d;
    else dput(d);
    return 0;
}

int vfs_free_name(struct lookup *l) {
    if (!l->last_len) return -EEXIST;  // "." or ".." or "/"
    if (!l->last_dir) return 0;
    struct dentry *d = d_lookup_child(l->d, l->last, l->last_len);  // "name/": the error depends on what is there
    if (IS_ERR(d)) return PTR_ERR(d);
    int e = d->inode ? -EEXIST : -ENOENT;
    dput(d);
    return e;
}

int vfs_create(struct lookup *l, u32 mode, u64 rdev, const char *target, struct dentry **out) {
    int e = S_ISDIR(mode) && l->last_len ? 0 : vfs_free_name(l);
    return e ? e : vfs_mknod(l->d, l->last, l->last_len, mode, rdev, target, out);
}

static int create_path(const char *path, u32 mode, const char *target) {
    struct lookup *l = kmalloc(sizeof(*l));
    if (!l) return -ENOMEM;
    int e = path_lookup(NULL, path, LOOKUP_PARENT, l);
    if (!e) {
        e = vfs_create(l, mode, 0, target, NULL);
        dput(l->d);
    }
    kfree(l);
    return e;
}

int vfs_mkdir(const char *path, u32 mode) { return create_path(path, S_IFDIR | mode, NULL); }
int vfs_symlink(const char *target, const char *path) { return create_path(path, S_IFLNK | 0777, target); }

static int sticky_ok(struct inode *dir, struct inode *v) {
    if (!(dir->mode & S_ISVTX) || is_root()) return 0;
    u32 u = current->proc->cred.euid;
    return u == v->uid || u == dir->uid ? 0 : -EPERM;
}

static int may_delete(struct inode *dir, struct inode *v, bool isdir) {
    int e = inode_permission(dir, 3);
    if (!e) e = sticky_ok(dir, v);
    return e || isdir == S_ISDIR(v->mode) ? e : isdir ? -ENOTDIR : -EISDIR;
}

int vfs_unlink(struct dentry *dir, const char *name, int len, bool rmdir, bool slash) {
    struct inode *di = dir->inode;
    if (!(unveil_perms(dir) & 8)) return -EACCES;
    struct dentry *d = d_lookup_child(dir, name, len);
    if (IS_ERR(d)) return PTR_ERR(d);
    int e = di->sb->readonly ? -EROFS
        : !d->inode          ? -ENOENT
        : slash && !rmdir    ? (S_ISDIR(d->inode->mode) ? -EISDIR : -ENOTDIR)
        : !di->ops->unlink   ? -EPERM
                             : may_delete(di, d->inode, rmdir);
    if (!e && d->mounted) e = -EBUSY;
    if (!e) {
        mutex_lock(&di->lock);
        e = d->hashed ? di->ops->unlink(di, name, len, d->inode) : -ENOENT;
        if (!e) {
            if (rmdir) d->inode->flags |= INO_DEAD;
            d_unhash(d);
        }
        mutex_unlock(&di->lock);
    }
    if (!e && !rmdir) watch_inode(d->inode, IN_ATTRIB);  // one name less
    dput(d);
    if (!e) watch_name(di, IN_DELETE | (rmdir ? IN_ISDIR : 0), 0, name, len);
    return e;
}

static bool is_ancestor(struct dentry *a, struct dentry *d) {
    for (;; d = d->parent) {
        if (d == a) return true;
        if (d->parent == d) return false;
    }
}

int vfs_rename(struct dentry *od, const char *on, int ol, struct dentry *nd, const char *nn, int nl, u32 flags) {
    struct inode *oi = od->inode, *ni = nd->inode;
    if (oi->sb != ni->sb) return -EXDEV;
    int e, from = unveil_perms(od), to = unveil_perms(nd);
    if (!(from & to & 8) || to & ~from) return -EACCES;  // a sandboxed process gains no rights to a file by moving it
    mutex_lock(&rename_lock);
    struct dentry *s = d_lookup_child(od, on, ol), *t = NULL;
    if (IS_ERR(s)) {
        mutex_unlock(&rename_lock);
        return PTR_ERR(s);
    }
    t = d_lookup_child(nd, nn, nl);
    if (IS_ERR(t)) {
        e = PTR_ERR(t);
        t = NULL;
        goto out;
    }
    bool dir = s->inode && S_ISDIR(s->inode->mode);
    e = !s->inode                              ? -ENOENT
        : t->inode && flags & RENAME_NOREPLACE ? -EEXIST
        : !dir && flags & RENAME_SLASH         ? -ENOTDIR
        : dir && is_ancestor(s, nd)            ? -EINVAL
        : t->inode && is_ancestor(t, od)       ? -ENOTEMPTY
        : oi->sb->readonly                     ? -EROFS
                                               : 0;
    if (e || s->inode == t->inode) goto out;  // the same file: nothing to do
    if ((e = may_delete(oi, s->inode, dir))) goto out;
    if ((e = t->inode ? may_delete(ni, t->inode, dir) : inode_permission(ni, 3))) goto out;
    if (!oi->ops->rename) e = -EPERM;
    else if (dir && oi != ni) e = inode_permission(s->inode, 2);  // its ".." changes
    if (!e && (s->mounted || t->mounted)) e = -EBUSY;
    if (e) goto out;
    struct inode *a = oi < ni ? oi : ni, *b = oi < ni ? ni : oi;
    mutex_lock(&a->lock);
    if (a != b) mutex_lock(&b->lock);
    e = oi->ops->rename(oi, on, ol, ni, nn, nl, s->inode, t->inode);
    if (!e) {
        char *nm = kstrndup(nn, nl);
        d_unhash(t);
        if (t->inode && S_ISDIR(t->inode->mode)) t->inode->flags |= INO_DEAD;
        d_unhash(s);
        if (nm) {  // move the dentry to its new place
            kfree(s->name);
            s->name = nm;
            s->len = nl;
            struct dentry *op = s->parent;
            list_del(&s->sibling);
            s->parent = dget(nd);
            list_add(&nd->children, &s->sibling);
            s->hash = name_hash(nd, nn, nl);
            list_add(&dhash[s->hash % DHASH], &s->hash_link);
            s->hashed = true;
            dput(op);
        }
        static u32 cookie;  // tells which two events belong together
        u32 dir = S_ISDIR(s->inode->mode) ? IN_ISDIR : 0;
        watch_name(oi, IN_MOVED_FROM | dir, ++cookie, on, ol);
        watch_name(ni, IN_MOVED_TO | dir, cookie, nn, nl);
        if (t->inode) watch_inode(t->inode, IN_ATTRIB);
        watch_inode(s->inode, IN_MOVE_SELF);
    }
    if (a != b) mutex_unlock(&b->lock);
    mutex_unlock(&a->lock);

out:
    if (t) dput(t);
    dput(s);
    mutex_unlock(&rename_lock);
    return e;
}

// A second name for somebody else's file keeps it alive, and becomes dangerous when an administrator changes all files
// in a folder. So it is only for files that one may read and change anyway.
static bool may_link(struct inode *i) {
    return is_root() || current->proc->cred.euid == i->uid ||
        (S_ISREG(i->mode) && !(i->mode & S_ISUID) && (i->mode & 02010) != 02010 && !inode_permission(i, 6));
}

int vfs_link(struct inode *target, struct dentry *dir, const char *name, int len) {
    struct inode *di = dir->inode;
    struct dentry *d = d_lookup_child(dir, name, len);
    if (IS_ERR(d)) return PTR_ERR(d);
    int e = d->inode           ? -EEXIST
        : target->sb != di->sb ? -EXDEV
        : di->sb->readonly     ? -EROFS
        : !may_link(target)    ? -EPERM
                               : inode_permission(di, 3);
    if (!e) e = !target->nlink ? -ENOENT : S_ISDIR(target->mode) || !di->ops->link ? -EPERM : 0;
    if (e) {
        dput(d);
        return e;
    }
    mutex_lock(&di->lock);
    e = d->inode ? -EEXIST : di->ops->link(di, name, len, target);
    if (!e) {
        target->ctime = now_timespec();
        d->inode = iget(target);
    }
    mutex_unlock(&di->lock);
    dput(d);
    if (!e) {
        watch_inode(target, IN_ATTRIB);
        watch_name(di, IN_CREATE, 0, name, len);
    }
    return e;
}

int vfs_truncate(struct inode *i, u64 size, bool touch) {
    if (S_ISDIR(i->mode)) return -EISDIR;
    if (!S_ISREG(i->mode)) return 0;
    if (i->sb && i->sb->readonly) return -EROFS;
    if (size > (1UL << 46)) return -EFBIG;
    if (i->writers < 0) return -ETXTBSY;
    mutex_lock(&i->lock);
    u64 old = i->size;
    int e = 0;
    if ((size < old && (i->seals & F_SEAL_SHRINK)) || (size > old && (i->seals & F_SEAL_GROW))) {
        mutex_unlock(&i->lock);
        return -EPERM;
    }
    if (size < old) {
        i->size = size;  // first of all: from now on nobody can map what is cut off
        mm_unmap_file_range(i, DIV_ROUND_UP(size, PAGE_SIZE));
        if (size & (PAGE_SIZE - 1)) {  // zero the tail so growing again reads zeros
            struct page *p = pagecache_get(i, size >> PAGE_SHIFT, true);
            if (p && !IS_ERR(p)) {
                memset((u8 *)page_virt(p) + (size & (PAGE_SIZE - 1)), 0, PAGE_SIZE - (size & (PAGE_SIZE - 1)));
                page_dirty(p);
                page_put(p);
            }
        }
        pagecache_truncate(i, DIV_ROUND_UP(size, PAGE_SIZE));
    }
    if (i->ops && i->ops->truncate) e = i->ops->truncate(i, size);
    if (!e) {
        i->size = size;
        if (touch || size != old) i->mtime = i->ctime = now_timespec();
        drop_setid(i);
        inode_mark_dirty(i);
    }
    mutex_unlock(&i->lock);
    return e;
}

void fill_stat(struct inode *i, struct stat *st) {
    memset(st, 0, sizeof(*st));
    st->st_dev = i->sb ? i->sb->dev : 0;
    st->st_ino = i->ino;
    st->st_nlink = i->nlink;
    st->st_mode = i->mode;
    st->st_uid = i->uid;
    st->st_gid = i->gid;
    st->st_rdev = i->rdev;
    st->st_size = i->size;
    st->st_blksize = 4096;
    st->st_blocks = i->blocks ? i->blocks * 8 : DIV_ROUND_UP(i->size, 512);
    st->st_atim = i->atime;
    st->st_mtim = i->mtime;
    st->st_ctim = i->ctime;
}

// ---- descriptor tables --------------------------------------------------------------------------
struct fdtable *fdtable_new(void) {
    struct fdtable *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->refs = 1;
    t->cap = 64;
    t->fd = kzalloc(64 * sizeof(void *));
    t->cloexec = kzalloc(8);
    if (!t->fd || !t->cloexec) {
        kfree(t->fd);
        kfree(t->cloexec);
        kfree(t);
        return NULL;
    }
    return t;
}

static int fdtable_grow(struct fdtable *t, int need) {
    int nc = t->cap;
    while (nc <= need) nc *= 2;
    if (nc == t->cap) return 0;
    if (nc > 65536) return -EMFILE;
    struct file **nf = kzalloc(nc * sizeof(void *));
    u64 *ne = kzalloc(nc / 8);
    if (!nf || !ne) {
        kfree(nf);
        kfree(ne);
        return -ENOMEM;
    }
    memcpy(nf, t->fd, t->cap * sizeof(void *));
    memcpy(ne, t->cloexec, t->cap / 8);
    kfree(t->fd);
    kfree(t->cloexec);
    t->fd = nf;
    t->cloexec = ne;
    t->cap = nc;
    return 0;
}

struct fdtable *fdtable_dup(struct fdtable *o) {
    struct fdtable *t = fdtable_new();
    if (!t || fdtable_grow(t, o->cap - 1)) {
        if (t) fdtable_put(t);
        return NULL;
    }
    for (int i = 0; i < o->cap; i++)
        if (o->fd[i]) t->fd[i] = file_get(o->fd[i]);
    memcpy(t->cloexec, o->cloexec, o->cap / 8);
    return t;
}

// A descriptor is gone: with it go the record locks that the process has on this file.
static void fd_drop(struct fdtable *t, struct file *f) {
    if (f->inode && !(f->flags & O_PATH)) posix_locks_release(f->inode, t);
    file_put(f);
}

void fdtable_put(struct fdtable *t) {
    if (!t || --t->refs) return;
    for (int i = 0; i < t->cap; i++)
        if (t->fd[i]) fd_drop(t, t->fd[i]);
    kfree(t->fd);
    kfree(t->cloexec);
    kfree(t);
}

void fdtable_close_exec(struct fdtable *t) {
    for (int i = 0; i < t->cap; i++)
        if (t->fd[i] && (t->cloexec[i / 64] >> (i % 64) & 1)) {
            struct file *f = t->fd[i];
            t->fd[i] = NULL;
            t->cloexec[i / 64] &= ~(1UL << (i % 64));
            fd_drop(t, f);
        }
}

int fd_alloc(struct file *f, bool cloexec, int min) {
    struct fdtable *t = current->proc->files;
    u64 lim = current->proc->rlim[7].cur;
    for (int i = min;; i++) {
        if ((u64)i >= lim) return -EMFILE;
        if (i >= t->cap) {
            int e = fdtable_grow(t, i);
            if (e) return e;
        }
        if (t->fd[i]) continue;
        t->fd[i] = f;
        if (cloexec) t->cloexec[i / 64] |= 1UL << (i % 64);
        else t->cloexec[i / 64] &= ~(1UL << (i % 64));
        return i;
    }
}

struct file *fd_get_any(int fd) {
    struct fdtable *t = current->proc->files;
    return fd >= 0 && fd < t->cap && t->fd[fd] ? file_get(t->fd[fd]) : NULL;
}

struct file *fd_get(int fd) {
    struct file *f = fd_get_any(fd);
    if (!f || !(f->flags & O_PATH)) return f;
    file_put(f);
    return NULL;
}

int fd_close(int fd) {
    struct fdtable *t = current->proc->files;
    if (fd < 0 || fd >= t->cap || !t->fd[fd]) return -EBADF;
    struct file *f = t->fd[fd];
    t->fd[fd] = NULL;
    fd_drop(t, f);
    return 0;
}

void fd_undo(int fd, struct file *f) {
    struct fdtable *t = current->proc->files;
    if (fd < t->cap && t->fd[fd] == f) fd_close(fd);
}

int fd_replace(int fd, struct file *f, bool cloexec) {  // for dup2: no other thread can take the number in between
    struct fdtable *t = current->proc->files;
    if (fd < 0 || (u64)fd >= current->proc->rlim[7].cur) return -EBADF;
    int e = fd >= t->cap ? fdtable_grow(t, fd) : 0;
    if (e) return e;
    struct file *was = t->fd[fd];
    t->fd[fd] = f;
    if (cloexec) t->cloexec[fd / 64] |= 1UL << (fd % 64);
    else t->cloexec[fd / 64] &= ~(1UL << (fd % 64));
    if (was) fd_drop(t, was);
    return fd;
}

// ---- mounts -------------------------------------------------------------------------------------
static void replace_root(struct super *sb) {  // used once, when init switches to the installed system
    struct proc *p;
    if (root_dentry) list_del(&root_dentry->inode->sb->link);
    sb->mountpoint = NULL;
    root_dentry = dget(sb->root);
    list_for_each(p, &all_procs, all_link) if (p->fs) {
        dput(p->fs->root);
        dput(p->fs->cwd);
        p->fs->root = dget(sb->root);
        p->fs->cwd = dget(sb->root);
    }
}

static int vfs_move(const char *src, const char *dst) {
    struct dentry *s = path_get(src, LOOKUP_FOLLOW | LOOKUP_DIR), *d = NULL;
    if (IS_ERR(s)) return PTR_ERR(s);
    struct super *sb = s->inode->sb;
    bool ok = sb->root == s && sb->mountpoint;
    dput(s);
    if (!ok) return -EINVAL;
    if (strcmp(dst, "/")) {
        d = path_get(dst, LOOKUP_FOLLOW | LOOKUP_DIR);
        if (IS_ERR(d)) return PTR_ERR(d);
        if (d->mounted) {
            dput(d);
            return -EBUSY;
        }
    }
    struct dentry *mp = sb->mountpoint;
    mp->mounted = NULL;
    dput(mp);
    if (d) {
        sb->mountpoint = d;
        d->mounted = sb;
    } else replace_root(sb);
    return 0;
}

int vfs_mount_super(struct super *sb, const char *source, const char *target) {
    static u64 next_dev = 1;
    sb->dev = make_dev(0, next_dev++);
    strlcpy(sb->source, source && *source ? source : sb->fstype, sizeof(sb->source));
    if (!root_dentry) {
        root_dentry = sb->root;
        list_add_tail(&all_supers, &sb->link);
        return 0;
    }
    struct dentry *d = path_get(target, LOOKUP_FOLLOW | LOOKUP_DIR);
    if (IS_ERR(d)) return PTR_ERR(d);
    if (!strcmp(target, "/")) {
        replace_root(sb);
        dput(d);
    } else {
        sb->mountpoint = d;
        d->mounted = sb;
    }
    list_add_tail(&all_supers, &sb->link);
    return 0;
}

static void drop_device(struct blkdev *bd) {  // a file system on it is closed
    if (!bd) return;
    bd->users--;
    if (bd->autoclear && !bd->users && !bd->dead) blkdev_unregister(bd);
    else blkdev_put(bd);
}

static void drop_super(struct super *sb) {
    if (!sb->umount) return;  // /dev stays as it is, mounted or not
    struct dentry *r = sb->root;
    d_unhash(r);
    list_init(&r->sibling);
    r->hashed = false;
    dput(r);
    sb->umount(sb);
}

static int do_mount(const char *source, const char *target, const char *fstype, u64 flags, const char *opts) {
    struct super *sb = NULL;
    struct blkdev *bd = NULL;
    int e = 0;
    bool ro = flags & 1;
    if (flags & 0x2000) return vfs_move(source, target);  // MS_MOVE
    if (flags & 0x1000) {                                 // MS_BIND: share an existing subtree
        struct dentry *s = path_get(source, LOOKUP_FOLLOW), *t = path_get(target, LOOKUP_FOLLOW);
        e = IS_ERR(s) ? PTR_ERR(s) : IS_ERR(t) ? PTR_ERR(t) : -EINVAL;
        if (!IS_ERR(s)) dput(s);
        if (!IS_ERR(t)) dput(t);
        return e;
    }
    if (!strcmp(fstype, "tmpfs"))
        sb = tmpfs_mount(opts && strstr(opts, "mode=") ? strtou64(strstr(opts, "mode=") + 5, NULL, 8) : 0755);
    else if (!strcmp(fstype, "devtmpfs")) {
        sb = devfs_mount();
        if (sb && !list_empty(&sb->link)) return -EBUSY;  // there is only this one
    } else if (!strcmp(fstype, "proc")) sb = procfs_mount();
    else if (!strcmp(fstype, "sysfs")) sb = sysfs_mount();
    else {
        bd = blkdev_find(source);
        if (!bd) {  // a regular file becomes a loop device
            struct file *f = file_open(NULL, source, ro ? O_RDONLY : O_RDWR, 0);
            if (IS_ERR(f) && !ro) {
                ro = true;
                f = file_open(NULL, source, O_RDONLY, 0);
            }
            if (IS_ERR(f)) return PTR_ERR(f);
            if (S_ISREG(f->inode->mode) && !(bd = loop_find(f->inode)) && (bd = loop_create(f, NULL)))
                bd->autoclear = true;
            file_put(f);
            if (!bd) return -ENOTBLK;
        }
        if (bd->readonly) ro = true;
        if (blkdev_taken(bd, ro)) return -EBUSY;
        bd->users++;  // from now on: it must not vanish while it is read
        const char *t = !strcmp(fstype, "auto") ? blkdev_fstype(bd, NULL) : fstype;
        if (!strcmp(t, "vecfs")) sb = vecfs_mount(bd, ro, &e);
        else if (!strcmp(t, "vfat") || !strcmp(t, "fat")) sb = fat_mount(bd, ro, opts, &e);
        else if (!strcmp(t, "iso9660")) sb = iso9660_mount(bd, &e);
        else e = -ENODEV;
        if (sb) sb->bd = bd;
        else drop_device(bd);
    }
    if (!sb) return e ? e : -ENOMEM;
    sb->closing = false;
    sb->nosuid = flags & 2;
    sb->nodev = flags & 4;
    sb->noexec = flags & 8;
    char dev[48];
    // PARTUUID=..., LABEL=...
    if (bd && source && strchr(source, '=')) {
        snprintf(dev, sizeof(dev), "/dev/%s", bd->name);
        source = dev;
    }
    e = vfs_mount_super(sb, source, target);
    if (e) {
        drop_super(sb);
        drop_device(bd);
    } else if (bd) hotplug_notify(HP_BLOCK);
    return e;
}

static int idle_refs(struct inode *i) {  // references that don't mean that somebody uses the file
    int names = !(i->flags & INO_NAMED) ? 0 : S_ISDIR(i->mode) ? i->nlink > 0 : (int)i->nlink;
    return names + watch_refs(i);
}

static int do_umount(const char *target) {
    struct dentry *d = path_get(target, LOOKUP_FOLLOW);
    if (IS_ERR(d)) return PTR_ERR(d);
    struct super *sb = d->inode->sb;
    if (sb->root != d || !sb->mountpoint) {
        dput(d);
        return -EINVAL;
    }
    dput(d);
    unix_collect();
    for (int k = 0; k < 3; k++) {
        wait_event(shrink_wq, !d_shrinking);
        d_shrink(0);  // cached names hold on to files, and so does the flusher while it writes them
        writeback_all(sb);
        writeback_wait(sb);
    }
    if (sb->root->refs > 1) return -EBUSY;
    struct inode *i;
    list_for_each(i, &sb->inodes, sb_link) if (i != sb->root->inode && i->refs > idle_refs(i)) return -EBUSY;
    struct dentry *mp = sb->mountpoint;
    mp->mounted = NULL;  // from here on nobody finds the way in, and the flusher leaves it alone
    sb->mountpoint = NULL;
    sb->closing = true;
    watch_umount(sb);
    writeback_all(sb);  // the top folder
    writeback_wait(sb);
    if (sb->sync && sb->sync(sb)) kprintf("umount: %s: the last changes could not be written\n", target);
    list_del(&sb->link);
    struct blkdev *bd = sb->bd;
    drop_super(sb);
    drop_device(bd);
    if (bd) hotplug_notify(HP_BLOCK);
    dput(mp);
    return 0;
}

static struct mutex mount_lock = MUTEX_INIT(mount_lock);

int vfs_mount(const char *source, const char *target, const char *fstype, u64 flags, const char *opts) {
    mutex_lock(&mount_lock);
    int e = do_mount(source, target, fstype, flags, opts);
    mutex_unlock(&mount_lock);
    return e;
}

int vfs_umount(const char *target) {
    mutex_lock(&mount_lock);
    int e = do_umount(target);
    mutex_unlock(&mount_lock);
    return e;
}

void vfs_sync_all(void) {
    writeback_all(NULL);
    writeback_wait(NULL);  // what the flusher has already begun
    sync_supers();
}

struct dentry *d_make_root(struct inode *i) {
    struct dentry *d = d_alloc(NULL, "/", 1, i);
    if (d) d->parent = d;
    return d;
}

void vfs_init(void) {
    for (int i = 0; i < DHASH; i++) list_init(&dhash[i]);
    struct super *sb = tmpfs_mount(0755);
    if (!sb || vfs_mount_super(sb, "rootfs", "/")) panic("cannot create the root filesystem");
}
