// SPDX-License-Identifier: GPL-3.0-or-later
// System calls on files, directories and descriptors.
#include "syscall.h"

#define MAX_RW 0x7ffff000UL
SYS(sys_zero) { return 0; }

char *getname(u64 up) {
    char *p = kmalloc(4096);
    if (!p) return ERR_PTR(-ENOMEM);
    long n = strncpy_from_user(p, (void *)up, 4096);
    if (n < 0) {
        kfree(p);
        return ERR_PTR(n);
    }
    return p;
}

// A directory descriptor plus a path, resolved together.
struct at {
    struct lookup l;
    struct file *f;
};

static void at_done(struct at *a) {
    if (a) {
        if (a->l.d) dput(a->l.d);
        if (a->f) file_put(a->f);
        kfree(a);
    }
}

static struct at *at_path(int dfd, const char *p, int lflags) {
    struct at *a = kzalloc(sizeof(*a));
    if (!a) return ERR_PTR(-ENOMEM);
    int e = 0;
    if (dfd != AT_FDCWD && p[0] != '/') {
        if (!(a->f = fd_get_any(dfd))) e = -EBADF;
        else if (!a->f->dentry) e = -ENOTDIR;
    }
    if (!e && !*p && !a->f) e = -ENOENT;
    if (!e) e = path_lookup(a->f ? a->f->dentry : NULL, p, lflags, &a->l);
    if (e) {
        a->l.d = NULL;
        at_done(a);
        return ERR_PTR(e);
    }
    return a;
}

static struct at *at_user(int dfd, u64 up, int lflags) {
    char *p = getname(up);
    if (IS_ERR(p)) return (void *)p;
    struct at *a = !*p ? ERR_PTR(-ENOENT) : at_path(dfd, p, lflags);
    kfree(p);
    return a;
}

// Like at_user(), but an empty path with AT_EMPTY_PATH names the descriptor itself, which may have no path at all.
#define AT_CHANGE 0x10000000  // the caller is going to change the file: sandboxed processes need the right to write

// name: the entry it was found by, with a reference; NULL for pipes and the like
static int magic_fd(const char *p) {  // paths that name an already open descriptor
    if (!strcmp(p, "/dev/stdin")) return 0;
    if (!strcmp(p, "/dev/stdout")) return 1;
    if (!strcmp(p, "/dev/stderr")) return 2;
    const char *d = !strncmp(p, "/dev/fd/", 8) ? p + 8 : !strncmp(p, "/proc/self/fd/", 14) ? p + 14 : NULL, *e;
    if (!d || *d < '0' || *d > '9') return -1;
    u64 n = strtou64(d, &e, 10);
    return *e || n > 65535 ? -1 : (int)n;
}

static struct inode *at_node(int dfd, u64 up, int flags, struct dentry **name) {
    *name = NULL;
    if (flags & AT_CHANGE && !pledged(PL_WPATH)) return ERR_PTR(-EPERM);
    char *p = up ? getname(up) : kstrdup("");
    if (IS_ERR(p)) return (void *)p;
    struct dentry *d = NULL;
    struct inode *i;
    int m = flags & AT_SYMLINK_NOFOLLOW ? -1 : magic_fd(p);
    if (m >= 0 || (!*p && (flags & AT_EMPTY_PATH) && dfd != AT_FDCWD)) {
        struct file *f = fd_get_any(m >= 0 ? m : dfd);
        d = f ? f->dentry : NULL;
        i = !f || !f->inode || (flags & AT_CHANGE && !up && f->flags & O_PATH) ? ERR_PTR(m >= 0 ? -ENOENT : -EBADF)
            : flags & AT_CHANGE && d && !vfs_unveil_ok(d, 2)                   ? ERR_PTR(-EACCES)
                                                                               : iget(f->inode);
        if (!IS_ERR(i) && d) *name = dget(d);
        if (f) file_put(f);
    } else {
        struct at *a = !*p && !(flags & AT_EMPTY_PATH)
            ? ERR_PTR(-ENOENT)
            : at_path(dfd, *p ? p : ".", flags & AT_SYMLINK_NOFOLLOW ? 0 : LOOKUP_FOLLOW);
        if (!IS_ERR(a)) d = a->l.d;
        i = !d ? (void *)a : flags & AT_CHANGE && !vfs_unveil_ok(d, 2) ? ERR_PTR(-EACCES) : iget(d->inode);
        if (!IS_ERR(i)) *name = dget(d);
        if (d) at_done(a);
    }
    kfree(p);
    return i;
}

static struct inode *at_inode(int dfd, u64 up, int flags) {
    struct dentry *d;
    struct inode *i = at_node(dfd, up, flags, &d);
    dput(d);
    return i;
}

// ---- open and close -----------------------------------------------------------------------------
static long do_open(int dfd, u64 up, u32 flags, u32 mode) {
    if ((flags & O_TMPFILE) == O_TMPFILE) return -EOPNOTSUPP;
    flags &= ~OPEN_EXEC;
    char *p = getname(up);
    if (IS_ERR(p)) return PTR_ERR(p);
    struct file *f = NULL, *base = NULL;
    int m = magic_fd(p);
    if (m >= 0) {
        if (!(f = fd_get_any(m))) {
            kfree(p);
            return -ENOENT;
        }
        // files are opened again, everything else is shared
        if (f->dentry && (S_ISREG(f->inode->mode) || f->flags & O_PATH)) {
            file_put(f);
            f = NULL;
        } else if (!f->dentry && f->ops == &generic_file_ops) {
            struct file *again = file_reopen(f, flags);
            file_put(f);
            f = again;
        }
    }
    if (!f) {
        if (dfd != AT_FDCWD && p[0] != '/') {
            if (!(base = fd_get_any(dfd))) {
                kfree(p);
                return -EBADF;
            }
            if (!base->dentry) {
                file_put(base);
                kfree(p);
                return -ENOTDIR;
            }
        }
        f = !*p ? ERR_PTR(-ENOENT) : file_open(base ? base->dentry : NULL, p, flags, mode & ~current->proc->fs->umask);
        if (base) file_put(base);
    }
    kfree(p);
    if (IS_ERR(f)) return PTR_ERR(f);
    int fd = fd_alloc(f, flags & O_CLOEXEC, 0);
    if (fd < 0) file_put(f);
    return fd;
}

SYS(sys_open) { return do_open(AT_FDCWD, a0, a1, a2); }
SYS(sys_openat) { return do_open(a0, a1, a2, a3); }
SYS(sys_creat) { return do_open(AT_FDCWD, a0, O_CREAT | O_WRONLY | O_TRUNC, a1); }

SYS(sys_close) { return fd_close(a0); }

SYS(sys_close_range) {
    struct fdtable *t = current->proc->files;
    for (u64 i = a0; i <= MIN(a1, (u64)t->cap - 1); i++)
        if (t->fd[i]) {
            if (a2 & 4) t->cloexec[i / 64] |= 1UL << (i % 64);
            else fd_close(i);
        }
    return 0;
}

// ---- reading and writing ------------------------------------------------------------------------
SYS(sys_read) {
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    long r = file_read(f, (void *)a1, MIN(a2, MAX_RW), &f->pos);
    file_put(f);
    return r;
}

SYS(sys_write) {
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    long r = file_write(f, (void *)a1, MIN(a2, MAX_RW), &f->pos);
    file_put(f);
    return r;
}

static bool seekable(struct file *f) {
    return f->inode &&
            (S_ISREG(f->inode->mode) || S_ISBLK(f->inode->mode) ||
                (S_ISCHR(f->inode->mode) && f->inode->rdev >> 8 == 29)) &&
            f->dentry
        ? true
        : f->ops == &generic_file_ops;
}

SYS(sys_pread) {
    struct file *f = fd_get(a0);
    s64 pos = a3;
    if (!f) return -EBADF;
    long r = pos < 0 ? -EINVAL : !seekable(f) ? -ESPIPE : file_read(f, (void *)a1, MIN(a2, MAX_RW), &pos);
    file_put(f);
    return r;
}

SYS(sys_pwrite) {
    struct file *f = fd_get(a0);
    s64 pos = a3;
    if (!f) return -EBADF;
    long r = pos < 0 ? -EINVAL : !seekable(f) ? -ESPIPE : file_write(f, (void *)a1, MIN(a2, MAX_RW), &pos);
    file_put(f);
    return r;
}

int get_iovec(u64 uiov, u64 n, struct iovec **out, size_t *total) {
    if (n > 1024) return -EINVAL;
    struct iovec *v = kmalloc(MAX(n, 1UL) * sizeof(*v));
    if (!v) return -ENOMEM;
    if (copy_from_user(v, (void *)uiov, n * sizeof(*v))) {
        kfree(v);
        return -EFAULT;
    }
    *total = 0;
    for (u64 i = 0; i < n; i++) {
        if (v[i].iov_len > MAX_RW) {
            kfree(v);
            return -EINVAL;
        }
        *total += v[i].iov_len;
    }
    *out = v;
    return 0;
}

// Several small pieces are written as one: nobody else's output comes between them.
static long write_joined(struct file *f, struct iovec *v, u64 n, size_t total, s64 *pos) {
    u8 *b = kmalloc(total);
    size_t have = 0;
    if (!b) return -ENOMEM;
    for (u64 i = 0; i < n && !copy_from_user(b + have, v[i].iov_base, v[i].iov_len); i++) have += v[i].iov_len;
    current->kernel_io++;
    long r = have ? file_write(f, b, have, pos) : -EFAULT;
    current->kernel_io--;
    kfree(b);
    return r;
}

#define RWF_APPEND   16u
#define RWF_NOAPPEND 32u

// at: NULL for the position of the file itself
static long do_vec(u64 fd, u64 uiov, u64 n, bool write, s64 *at, u32 rwf) {
    struct file *f = fd_get(fd), g;
    struct iovec *v;
    size_t total;
    long done = 0;
    if (!f) return -EBADF;
    int e = rwf & ~63u                                            ? -EOPNOTSUPP
        : at && *at < 0                                           ? -EINVAL
        : at && !seekable(f)                                      ? -ESPIPE
        : (f->flags & O_ACCMODE) == (write ? O_RDONLY : O_WRONLY) ? -EBADF
                                                                  : 0;
    if (!e) e = get_iovec(uiov, n, &v, &total);
    if (e) {
        file_put(f);
        return e;
    }
    struct file *to = f;
    if (write && rwf & (RWF_APPEND | RWF_NOAPPEND) && S_ISREG(f->inode->mode)) {  // other rules for this call only
        g = *f;
        g.flags = rwf & RWF_APPEND ? f->flags | O_APPEND : f->flags & ~O_APPEND;
        to = &g;
    }
    s64 *pp = at ? at : &f->pos;
    if (f->ops == &sock_ops) done = write ? sock_writev(f, v, n) : sock_readv(f, v, n);
    else if (write && n > 1 && total && total <= 64 * KB) done = write_joined(to, v, n, total, pp);
    else
        for (u64 i = 0; i < n; i++) {
            if (!v[i].iov_len) continue;
            long r = write ? file_write(to, v[i].iov_base, v[i].iov_len, pp)
                           : file_read(to, v[i].iov_base, v[i].iov_len, pp);
            if (r < 0) {
                if (!done) done = r;
                break;
            }
            done += r;
            if ((u64)r < v[i].iov_len) break;
            if (!write && f->inode && !S_ISREG(f->inode->mode)) break;  // never block for a second buffer
        }
    kfree(v);
    file_put(f);
    return done;
}

SYS(sys_readv) { return do_vec(a0, a1, a2, false, NULL, 0); }
SYS(sys_writev) { return do_vec(a0, a1, a2, true, NULL, 0); }
SYS(sys_preadv) { return do_vec(a0, a1, a2, false, (s64 *)&a3, 0); }
SYS(sys_pwritev) { return do_vec(a0, a1, a2, true, (s64 *)&a3, 0); }
SYS(sys_preadv2) { return do_vec(a0, a1, a2, false, a3 == ~0UL ? NULL : (s64 *)&a3, a5); }
SYS(sys_pwritev2) { return do_vec(a0, a1, a2, true, a3 == ~0UL ? NULL : (s64 *)&a3, a5); }

static long copy_range(struct file *in, s64 *ip, struct file *out, s64 *op, size_t n) {
    u8 *b = kmalloc(64 * KB);
    long done = 0;
    if (!b) return -ENOMEM;
    while (n) {
        size_t c = MIN(n, 64 * KB);
        current->kernel_io++;
        long r = file_read(in, b, c, ip), w = 0;
        while (r > 0 && w < r) {
            long k = file_write(out, b + w, r - w, op);
            if (k <= 0) {
                if (!w) w = k;
                break;
            }
            w += k;
        }
        current->kernel_io--;
        if (r <= 0) {
            if (!done) done = r;
            break;
        }
        if (w <= 0) {
            if (!done) done = w;
            *ip -= r;
            break;
        }
        if (w < r) *ip -= r - w;
        done += w;
        n -= w;
        if (w < r || (size_t)r < c) break;
        if (signal_pending(current)) break;
    }
    kfree(b);
    return done;
}

SYS(sys_sendfile) {  // out, in, *offset, count
    struct file *o = fd_get(a0), *i = fd_get(a1);
    s64 off;
    long r = -EBADF;
    if (o && i) {
        if (a2) {
            if (get_user(off, (s64 *)a2)) r = -EFAULT;
            else {
                r = copy_range(i, &off, o, &o->pos, MIN(a3, MAX_RW));
                if (put_user(off, (s64 *)a2)) r = -EFAULT;
            }
        } else r = copy_range(i, &i->pos, o, &o->pos, MIN(a3, MAX_RW));
    }
    if (o) file_put(o);
    if (i) file_put(i);
    return r;
}

SYS(sys_copy_file_range) {  // in, *off_in, out, *off_out, len, flags
    struct file *i = fd_get(a0), *o = fd_get(a2);
    s64 oi = 0, oo = 0;
    long r = -EBADF;
    if (i && o) {
        r = 0;
        if ((a1 && get_user(oi, (s64 *)a1)) || (a3 && get_user(oo, (s64 *)a3))) r = -EFAULT;
        else if (!S_ISREG(i->inode->mode) || !S_ISREG(o->inode->mode)) r = -EINVAL;
        else {
            r = copy_range(i, a1 ? &oi : &i->pos, o, a3 ? &oo : &o->pos, MIN(a4, MAX_RW));
            if ((a1 && put_user(oi, (s64 *)a1)) || (a3 && put_user(oo, (s64 *)a3))) r = -EFAULT;
        }
    }
    if (i) file_put(i);
    if (o) file_put(o);
    return r;
}

SYS(sys_lseek) {
    struct file *f = fd_get(a0);
    s64 off = a1, r;
    int wh = a2;
    if (!f) return -EBADF;
    if (f->ops->lseek) r = f->ops->lseek(f, off, wh);
    else if (f->inode && S_ISDIR(f->inode->mode))
        r = wh == SEEK_SET && off >= 0 ? (f->dir_pos = off) : wh == SEEK_CUR && !off ? f->dir_pos : -EINVAL;
    else if (f->inode && (S_ISCHR(f->inode->mode) && f->inode->rdev >> 8 == 1)) r = 0;
    else if (!seekable(f)) r = -ESPIPE;
    else {
        s64 size = f->inode->size;
        switch (wh) {
        case SEEK_SET: r = off; break;
        case SEEK_CUR: r = f->pos + off; break;
        case SEEK_END: r = size + off; break;
        case SEEK_DATA: r = off < size ? off : -ENXIO; break;
        case SEEK_HOLE: r = off < size ? size : -ENXIO; break;
        default: r = -EINVAL;
        }
        if (r >= 0) f->pos = r;
        else if (r != -ENXIO) r = -EINVAL;
    }
    file_put(f);
    return r;
}

SYS(sys_fadvise) {  // fd, offset, length (0: to the end), advice
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    struct inode *i = f->inode;
    long r = i && S_ISFIFO(i->mode) ? -ESPIPE : (s64)a2 < 0 || a3 > 5 ? -EINVAL : 0;
    if (!r && a3 == 4 && i && S_ISREG(i->mode))  // POSIX_FADV_DONTNEED
        pagecache_forget(i, DIV_ROUND_UP(a1, PAGE_SIZE), a2 ? (a1 + a2) / PAGE_SIZE : ~0UL);
    file_put(f);
    return r;
}

SYS(sys_fsync) {
    struct file *f = fd_get(a0);
    int e = 0;
    if (!f) return -EBADF;
    struct inode *i = f->inode;
    if (i && S_ISBLK(i->mode)) e = blk_flush(f->priv);
    else if (i && i->sb && !i->sb->readonly) {
        if (i->ops && i->ops->writeback) e = i->ops->writeback(i);
        if (!e && i->sb->sync) e = i->sb->sync(i->sb);
    }
    file_put(f);
    return e;
}

SYS(sys_sync) {
    vfs_sync_all();
    return 0;
}

// ---- stat ---------------------------------------------------------------------------------------
static long stat_out(struct inode *i, u64 ust) {
    if (IS_ERR(i)) return PTR_ERR(i);
    struct stat st;
    fill_stat(i, &st);
    iput(i);
    return copy_to_user((void *)ust, &st, sizeof(st));
}

SYS(sys_stat) { return stat_out(at_inode(AT_FDCWD, a0, 0), a1); }
SYS(sys_lstat) { return stat_out(at_inode(AT_FDCWD, a0, AT_SYMLINK_NOFOLLOW), a1); }
SYS(sys_fstat) { return stat_out(at_inode(a0, 0, AT_EMPTY_PATH), a1); }
SYS(sys_newfstatat) { return stat_out(at_inode(a0, a1, a3), a2); }

SYS(sys_statx) {
    struct inode *i = at_inode(a0, a1, a2);
    if (IS_ERR(i)) return PTR_ERR(i);
    struct stat st;
    struct statx x = { 0 };
    fill_stat(i, &st);
    iput(i);
#define XT(t) (struct statx_ts){ (t).tv_sec, (t).tv_nsec, 0 }
    x.stx_mask = 0x7ff;
    x.stx_blksize = st.st_blksize;
    x.stx_nlink = st.st_nlink;
    x.stx_uid = st.st_uid;
    x.stx_gid = st.st_gid;
    x.stx_mode = st.st_mode;
    x.stx_ino = st.st_ino;
    x.stx_size = st.st_size;
    x.stx_blocks = st.st_blocks;
    x.stx_atime = XT(st.st_atim);
    x.stx_mtime = XT(st.st_mtim);
    x.stx_ctime = XT(st.st_ctim);
    x.stx_btime = XT(st.st_ctim);
    x.stx_rdev_major = st.st_rdev >> 8 & 0xfff;
    x.stx_rdev_minor = (st.st_rdev & 0xff) | (st.st_rdev >> 12 & ~0xff);
    x.stx_dev_major = st.st_dev >> 8 & 0xfff;
    x.stx_dev_minor = (st.st_dev & 0xff) | (st.st_dev >> 12 & ~0xff);
    return copy_to_user((void *)a4, &x, sizeof(x));
}

static long do_access(int dfd, u64 up, int mode, int flags) {
    if (mode & ~7) return -EINVAL;
    current->real_ids = !(flags & AT_EACCESS);  // it asks for the user who started the program
    struct inode *i = at_inode(dfd, up, flags);
    long e = IS_ERR(i) ? PTR_ERR(i) : mode ? inode_permission(i, mode) : 0;
    current->real_ids = false;
    if (IS_ERR(i)) return e;
    if (!e && (mode & 2) && i->sb && i->sb->readonly && !S_ISCHR(i->mode) && !S_ISBLK(i->mode)) e = -EROFS;
    iput(i);
    return e;
}

SYS(sys_access) { return do_access(AT_FDCWD, a0, a1, 0); }
SYS(sys_faccessat) { return do_access(a0, a1, a2, 0); }
SYS(sys_faccessat2) {
    return (u32)a3 & ~(AT_EACCESS | AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH) ? -EINVAL : do_access(a0, a1, a2, a3);
}

static long statfs_out(struct super *sb, u64 u) {
    struct statfs s = { 0 };
    if (sb && sb->statfs) sb->statfs(sb, &s);
    if (!s.f_frsize) s.f_frsize = s.f_bsize;
    return copy_to_user((void *)u, &s, sizeof(s));
}

SYS(sys_statfs) {
    struct inode *i = at_inode(AT_FDCWD, a0, 0);
    if (IS_ERR(i)) return PTR_ERR(i);
    long r = statfs_out(i->sb, a1);
    iput(i);
    return r;
}

SYS(sys_fstatfs) {
    struct inode *i = at_inode(a0, 0, AT_EMPTY_PATH);
    if (IS_ERR(i)) return PTR_ERR(i);
    long r = statfs_out(i->sb, a1);
    iput(i);
    return r;
}

// setxattr, getxattr, listxattr and removexattr, each for a path, a link itself and an open file. No file system here
// keeps such attributes, and programs learn it in the same way as from Linux: the list is empty, the rest is not
// supported.
SYS(sys_xattr) {
    int call = current->syscall_nr - 188, on = call % 3;
    struct inode *i =
        on == 2 ? at_inode(a0, 0, AT_EMPTY_PATH) : at_inode(AT_FDCWD, a0, on == 1 ? AT_SYMLINK_NOFOLLOW : 0);
    if (IS_ERR(i)) return PTR_ERR(i);
    iput(i);
    return call / 3 == 2 ? 0 : -EOPNOTSUPP;
}

// ---- directories --------------------------------------------------------------------------------
struct gd {
    struct dirctx c;
    u8 *buf;
    size_t used, cap;
    s64 next;
    int bias;
};

static int gd_emit(struct dirctx *c, const char *name, int len, u64 ino, int type, s64 next) {
    struct gd *g = container_of(c, struct gd, c);
    size_t rl = ALIGN_UP(19UL + len + 1, 8);
    if (g->used + rl > g->cap) return 1;
    struct dirent64 *d = (void *)(g->buf + g->used);
    d->d_ino = ino;
    d->d_off = next + g->bias;
    d->d_reclen = rl;
    d->d_type = type;
    memcpy(d->d_name, name, len);
    memset(d->d_name + len, 0, rl - 19 - len);
    g->used += rl;
    g->next = next + g->bias;
    return 0;
}

SYS(sys_getdents64) {
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    struct inode *i = f->inode;
    if (!i || !S_ISDIR(i->mode) || !i->ops->readdir) {
        file_put(f);
        return -ENOTDIR;
    }
    struct gd g = { .c.emit = gd_emit, .cap = MIN(a2, 32 * KB), .next = f->dir_pos };
    if (!(g.buf = kmalloc(g.cap ? g.cap : 1))) {
        file_put(f);
        return -ENOMEM;
    }
    int e = 0;
    if (f->dir_pos == 0) gd_emit(&g.c, ".", 1, i->ino, DT_DIR, 1);
    if (g.next == 1) gd_emit(&g.c, "..", 2, f->dentry ? f->dentry->parent->inode->ino : i->ino, DT_DIR, 2);
    if (g.next >= 2) {
        g.bias = 2;
        g.c.pos = g.next - 2;
        mutex_lock(&i->lock);
        e = i->flags & INO_DEAD ? 0 : i->ops->readdir(i, &g.c);
        mutex_unlock(&i->lock);
    }
    long r = e && !g.used ? e : (long)g.used;
    if (!r && g.next == f->dir_pos && a2 < 24) r = -EINVAL;
    if (r > 0) {
        if (copy_to_user((void *)a1, g.buf, g.used)) r = -EFAULT;
        else f->dir_pos = g.next;
    }
    kfree(g.buf);
    file_put(f);
    return r;
}

SYS(sys_getcwd) {
    char *b = kmalloc(4096);
    if (!b) return -ENOMEM;
    int n = d_path(current->proc->fs->cwd, b, 4096);
    long r = n < 0 ? n : (u64)n + 1 > a1 ? -ERANGE : copy_to_user((void *)a0, b, n + 1) ? -EFAULT : n + 1;
    kfree(b);
    return r;
}

static long set_cwd(struct dentry *d, bool root) {  // consumes the reference on success
    if (!S_ISDIR(d->inode->mode)) return -ENOTDIR;
    int e = inode_permission(d->inode, 1);
    if (e) return e;
    struct dentry **s = root ? &current->proc->fs->root : &current->proc->fs->cwd, *old = *s;
    *s = dget(d);
    dput(old);
    return 0;
}

SYS(sys_chdir) {
    struct at *a = at_user(AT_FDCWD, a0, LOOKUP_FOLLOW | LOOKUP_DIR);
    if (IS_ERR(a)) return PTR_ERR(a);
    long r = set_cwd(a->l.d, false);
    at_done(a);
    return r;
}

SYS(sys_fchdir) {
    struct file *f = fd_get_any(a0);
    if (!f) return -EBADF;
    long r = f->dentry ? set_cwd(f->dentry, false) : -ENOTDIR;
    file_put(f);
    return r;
}

SYS(sys_chroot) {
    if (!is_root()) return -EPERM;
    struct at *a = at_user(AT_FDCWD, a0, LOOKUP_FOLLOW | LOOKUP_DIR);
    if (IS_ERR(a)) return PTR_ERR(a);
    long r = set_cwd(a->l.d, true);
    at_done(a);
    return r;
}

static long do_mknod(int dfd, u64 up, u32 mode, u64 dev, const char *target) {
    if (!pledged(PL_WPATH)) return -EPERM;
    struct at *a = at_user(dfd, up, LOOKUP_PARENT);
    if (IS_ERR(a)) return PTR_ERR(a);
    long r = vfs_create(&a->l, mode, dev, target, NULL);
    at_done(a);
    return r;
}

static u32 masked(u32 m) { return m & 07777 & ~current->proc->fs->umask; }
SYS(sys_mkdir) { return do_mknod(AT_FDCWD, a0, S_IFDIR | masked(a1 & 01777), 0, NULL); }
SYS(sys_mkdirat) { return do_mknod(a0, a1, S_IFDIR | masked(a2 & 01777), 0, NULL); }

static long mknod_checked(int dfd, u64 up, u32 mode, u64 dev) {
    if (!(mode & S_IFMT)) mode |= S_IFREG;
    if ((S_ISCHR(mode) || S_ISBLK(mode)) && !is_root()) return -EPERM;
    if (S_ISDIR(mode) || S_ISLNK(mode)) return -EPERM;
    return do_mknod(dfd, up, (mode & S_IFMT) | masked(mode), dev, NULL);
}

SYS(sys_mknod) { return mknod_checked(AT_FDCWD, a0, a1, a2); }
SYS(sys_mknodat) { return mknod_checked(a0, a1, a2, a3); }

static long do_symlink(u64 ut, int dfd, u64 up) {
    char *t = getname(ut);
    if (IS_ERR(t)) return PTR_ERR(t);
    long r = *t ? do_mknod(dfd, up, S_IFLNK | 0777, 0, t) : -ENOENT;
    kfree(t);
    return r;
}

SYS(sys_symlink) { return do_symlink(a0, AT_FDCWD, a1); }
SYS(sys_symlinkat) { return do_symlink(a0, a1, a2); }

static long do_unlinkat(int dfd, u64 up, bool dir) {
    if (!pledged(PL_WPATH)) return -EPERM;
    struct at *a = at_user(dfd, up, LOOKUP_PARENT);
    if (IS_ERR(a)) return PTR_ERR(a);
    long r = !a->l.last_len ? (!dir ? -EISDIR
                                      : a->l.dots == 1 ? -EINVAL
                                      : a->l.dots      ? -ENOTEMPTY
                                                       : -EBUSY)
                            : vfs_unlink(a->l.d, a->l.last, a->l.last_len, dir, a->l.last_dir);
    at_done(a);
    return r;
}

SYS(sys_unlink) { return do_unlinkat(AT_FDCWD, a0, false); }
SYS(sys_rmdir) { return do_unlinkat(AT_FDCWD, a0, true); }
SYS(sys_unlinkat) { return do_unlinkat(a0, a1, a2 & AT_REMOVEDIR); }

static long do_rename(int od, u64 op, int nd, u64 np, u32 fl) {
    if (!pledged(PL_WPATH)) return -EPERM;
    if (fl & ~1u) return -EINVAL;
    struct at *a = at_user(od, op, LOOKUP_PARENT);
    if (IS_ERR(a)) return PTR_ERR(a);
    struct at *b = at_user(nd, np, LOOKUP_PARENT);
    if (IS_ERR(b)) {
        at_done(a);
        return PTR_ERR(b);
    }
    long r = !a->l.last_len || !b->l.last_len
        ? a->l.last_len && fl & RENAME_NOREPLACE ? -EEXIST : -EBUSY
        : vfs_rename(a->l.d, a->l.last, a->l.last_len, b->l.d, b->l.last, b->l.last_len,
              fl | (a->l.last_dir || b->l.last_dir ? RENAME_SLASH : 0));
    at_done(a);
    at_done(b);
    return r;
}

SYS(sys_rename) { return do_rename(AT_FDCWD, a0, AT_FDCWD, a1, 0); }
SYS(sys_renameat) { return do_rename(a0, a1, a2, a3, 0); }
SYS(sys_renameat2) { return do_rename(a0, a1, a2, a3, a4); }

static long do_link(int od, u64 op, int nd, u64 np, int fl) {
    // a second name could have other rights in the sandbox
    if (!pledged(PL_WPATH) || current->proc->unveil_active) return -EPERM;
    struct inode *i = at_inode(od, op, (fl & AT_SYMLINK_FOLLOW ? 0 : AT_SYMLINK_NOFOLLOW) | (fl & AT_EMPTY_PATH));
    if (IS_ERR(i)) return PTR_ERR(i);
    struct at *b = at_user(nd, np, LOOKUP_PARENT);
    long r = IS_ERR(b)         ? PTR_ERR(b)
        : vfs_free_name(&b->l) ? vfs_free_name(&b->l)
                               : vfs_link(i, b->l.d, b->l.last, b->l.last_len);
    if (!IS_ERR(b)) at_done(b);
    iput(i);
    return r;
}

SYS(sys_link) { return do_link(AT_FDCWD, a0, AT_FDCWD, a1, 0); }
SYS(sys_linkat) { return do_link(a0, a1, a2, a3, a4); }

static long do_readlink(int dfd, u64 up, u64 ub, u64 n) {
    char c;
    if ((int)n <= 0) return -EINVAL;
    if (get_user(c, (char *)up)) return -EFAULT;
    if (!c && dfd == AT_FDCWD) return -ENOENT;
    struct inode *i = at_inode(dfd, up, AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH);
    if (IS_ERR(i)) return PTR_ERR(i);
    char *b = kmalloc(4096);
    long r = !b ? -ENOMEM : S_ISLNK(i->mode) ? i->ops->readlink(i, b, 4096) : c ? -EINVAL : -ENOENT;
    if (r >= 0) {
        r = MIN(r, (int)n);
        if (copy_to_user((void *)ub, b, r)) r = -EFAULT;
    }
    kfree(b);
    iput(i);
    return r;
}

SYS(sys_readlink) { return do_readlink(AT_FDCWD, a0, a1, a2); }
SYS(sys_readlinkat) { return do_readlink(a0, a1, a2, a3); }

// ---- attributes ---------------------------------------------------------------------------------
static long changed(struct inode *i, struct dentry *d, u32 what) {
    i->ctime = now_timespec();
    if (i->ops && i->ops->dirty) i->ops->dirty(i);
    watch_file(d, what);
    return 0;
}

static long done(struct inode *i, struct dentry *d, long r) {
    dput(d);
    iput(i);
    return r;
}

static bool owner(struct inode *i) { return is_root() || current->proc->cred.euid == i->uid; }

static long do_chmod(int dfd, u64 up, int flags, u32 mode) {
    struct dentry *d;
    struct inode *i = at_node(dfd, up, AT_CHANGE | flags, &d);
    if (IS_ERR(i)) return PTR_ERR(i);
    if (i->sb && i->sb->readonly) return done(i, d, -EROFS);
    if (S_ISLNK(i->mode)) return done(i, d, -EOPNOTSUPP);
    if (!owner(i)) return done(i, d, -EPERM);
    if (!is_root() && !in_group(i->gid)) mode &= ~S_ISGID;
    i->mode = (i->mode & S_IFMT) | (mode & 07777);
    return done(i, d, changed(i, d, IN_ATTRIB));
}

SYS(sys_chmod) { return do_chmod(AT_FDCWD, a0, 0, a1); }
SYS(sys_fchmod) { return do_chmod(a0, 0, AT_EMPTY_PATH, a1); }
SYS(sys_fchmodat) { return do_chmod(a0, a1, 0, a2); }
SYS(sys_fchmodat2) { return (u32)a3 & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH) ? -EINVAL : do_chmod(a0, a1, a3, a2); }

static long do_chown(int dfd, u64 up, int flags, u32 u, u32 g) {
    struct dentry *d;
    struct inode *i = at_node(dfd, up, AT_CHANGE | flags, &d);
    if (IS_ERR(i)) return PTR_ERR(i);
    bool mine = owner(i), all = is_root();
    // a program that belongs to somebody else from now on loses its special rights
    u32 lose = S_ISDIR(i->mode) ? 0 : (i->mode & S_ISUID) | setgid_lost(i);
    if (i->sb && i->sb->readonly) return done(i, d, -EROFS);
    if (!all &&
        ((u != ~0u && (!mine || u != i->uid)) || (g != ~0u && (!mine || (g != i->gid && !in_group(g)))) ||
            (lose && !mine)))
        return done(i, d, -EPERM);
    if (u != ~0u) i->uid = u;
    if (g != ~0u) i->gid = g;
    i->mode &= ~lose;
    return done(i, d, changed(i, d, IN_ATTRIB));
}

SYS(sys_chown) { return do_chown(AT_FDCWD, a0, 0, a1, a2); }
SYS(sys_lchown) { return do_chown(AT_FDCWD, a0, AT_SYMLINK_NOFOLLOW, a1, a2); }
SYS(sys_fchown) { return do_chown(a0, 0, AT_EMPTY_PATH, a1, a2); }
SYS(sys_fchownat) { return (u32)a4 & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH) ? -EINVAL : do_chown(a0, a1, a4, a2, a3); }

SYS(sys_umask) {
    u32 o = current->proc->fs->umask;
    current->proc->fs->umask = a0 & 0777;
    return o;
}

#define UT_NOW  0x3fffffff
#define UT_OMIT 0x3ffffffe

static long set_times(int dfd, u64 up, int flags, struct timespec *t) {  // t: {atime, mtime} or NULL for now
    for (int k = 0; t && k < 2; k++)
        if ((u64)t[k].tv_nsec >= NSEC_PER_SEC && t[k].tv_nsec != UT_NOW && t[k].tv_nsec != UT_OMIT) return -EINVAL;
    if (t && t[0].tv_nsec == UT_OMIT && t[1].tv_nsec == UT_OMIT) return 0;
    if (t && t[0].tv_nsec == UT_NOW && t[1].tv_nsec == UT_NOW) t = NULL;
    struct dentry *d;
    struct inode *i = at_node(dfd, up, AT_CHANGE | flags, &d);
    if (IS_ERR(i)) return PTR_ERR(i);
    struct timespec now = now_timespec();
    if (i->sb && i->sb->readonly) return done(i, d, -EROFS);
    if (!owner(i) && (t || inode_permission(i, 2))) return done(i, d, t ? -EPERM : -EACCES);
    bool a = !t || t[0].tv_nsec != UT_OMIT, m = !t || t[1].tv_nsec != UT_OMIT;
    if (a) i->atime = !t || t[0].tv_nsec == UT_NOW ? now : t[0];
    if (m) i->mtime = !t || t[1].tv_nsec == UT_NOW ? now : t[1];
    return done(i, d, changed(i, d, a && m ? IN_ATTRIB : a ? IN_ACCESS : IN_MODIFY));
}

SYS(sys_utimensat) {
    struct timespec t[2];
    if (a2 && copy_from_user(t, (void *)a2, sizeof(t))) return -EFAULT;
    return set_times(a0, a1, (a3 & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH)) | (a1 ? 0 : AT_EMPTY_PATH), a2 ? t : NULL);
}

static long tv_times(int dfd, u64 up, u64 utv) {
    struct timeval v[2];
    struct timespec t[2];
    if (utv) {
        if (copy_from_user(v, (void *)utv, sizeof(v))) return -EFAULT;
        for (int k = 0; k < 2; k++) {
            if ((u64)v[k].tv_usec >= 1000000) return -EINVAL;
            t[k] = (struct timespec){ v[k].tv_sec, v[k].tv_usec * 1000 };
        }
    }
    return set_times(dfd, up, up ? 0 : AT_EMPTY_PATH, utv ? t : NULL);
}

SYS(sys_utimes) { return tv_times(AT_FDCWD, a0, a1); }
SYS(sys_futimesat) { return tv_times(a0, a1, a2); }

SYS(sys_utime) {
    s64 v[2];
    struct timespec t[2];
    if (a1) {
        if (copy_from_user(v, (void *)a1, 16)) return -EFAULT;
        t[0] = (struct timespec){ v[0], 0 };
        t[1] = (struct timespec){ v[1], 0 };
    }
    return set_times(AT_FDCWD, a0, 0, a1 ? t : NULL);
}

static long resize(struct inode *i, struct dentry *d, u64 size) {
    long r = vfs_truncate(i, size, false);
    if (!r) watch_file(d, IN_MODIFY);
    return r;
}

SYS(sys_truncate) {
    if ((s64)a1 < 0) return -EINVAL;
    struct dentry *d;
    struct inode *i = at_node(AT_FDCWD, a0, AT_CHANGE, &d);
    if (IS_ERR(i)) return PTR_ERR(i);
    long r = S_ISDIR(i->mode) ? -EISDIR : !S_ISREG(i->mode) ? -EINVAL : inode_permission(i, 2);
    return done(i, d, r ? r : resize(i, d, a1));
}

SYS(sys_ftruncate) {
    if ((s64)a1 < 0) return -EINVAL;
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    struct inode *i = f->inode;
    long r = !i || !S_ISREG(i->mode) || (f->flags & O_ACCMODE) == O_RDONLY ? -EINVAL : resize(i, f->dentry, a1);
    file_put(f);
    return r;
}

SYS(sys_fallocate) {
    struct file *f = fd_get(a0);
    s64 off = a2, len = a3;
    long r = 0;
    if (!f) return -EBADF;
    struct inode *i = f->inode;
    if (off < 0 || len <= 0) r = -EINVAL;
    else if (a1 & ~1UL) r = -EOPNOTSUPP;
    else if ((f->flags & O_ACCMODE) == O_RDONLY) r = -EBADF;
    else if (!i || !S_ISREG(i->mode)) r = i && S_ISFIFO(i->mode) ? -ESPIPE : i && S_ISDIR(i->mode) ? -EISDIR : -ENODEV;
    else if ((u64)off + len > 1UL << 46) r = -EFBIG;
    else if (!(a1 & 1) && (u64)(off + len) > i->size) r = resize(i, f->dentry, off + len);
    else {
        drop_setid(i);
        i->mtime = i->ctime = now_timespec();
        inode_mark_dirty(i);
    }
    file_put(f);
    return r;
}

// ---- descriptors --------------------------------------------------------------------------------
static long dup_to(int old, int new, bool cloexec) {
    struct file *f = fd_get_any(old);
    if (!f) return -EBADF;
    int r = fd_replace(new, f, cloexec);
    if (r < 0) file_put(f);
    return r;
}

SYS(sys_dup) {
    struct file *f = fd_get_any(a0);
    if (!f) return -EBADF;
    int r = fd_alloc(f, false, 0);
    if (r < 0) file_put(f);
    return r;
}

SYS(sys_dup2) {
    if (a0 == a1) {
        struct file *f = fd_get_any(a0);
        if (!f) return -EBADF;
        file_put(f);
        return a1;
    }
    return dup_to(a0, a1, false);
}

SYS(sys_dup3) { return a0 == a1 || (u32)a2 & ~O_CLOEXEC ? -EINVAL : dup_to(a0, a1, a2 & O_CLOEXEC); }

SYS(sys_fcntl) {
    struct file *f = a1 <= 3 || a1 == 1030 ? fd_get_any(a0) : fd_get(a0);
    struct fdtable *t = current->proc->files;
    long r = 0;
    int fd = a0;
    if (!f) return -EBADF;
    switch (a1) {
    case 0:
    case 1030:
        r = a2 >= current->proc->rlim[7].cur ? -EINVAL : fd_alloc(f, a1 == 1030, a2);
        if (r >= 0) return r;
        break;
    case 1: r = t->cloexec[fd / 64] >> (fd % 64) & 1; break;
    case 2:
        if (a2 & 1) t->cloexec[fd / 64] |= 1UL << (fd % 64);
        else t->cloexec[fd / 64] &= ~(1UL << (fd % 64));
        break;
    case 3: r = f->flags | 0100000; break;
    case 4: f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK)) | (a2 & (O_APPEND | O_NONBLOCK)); break;
    case 5:
    case 6:
    case 7:
    case 36:
    case 37:
    case 38: {
        struct flock l;
        if (copy_from_user(&l, (void *)a2, sizeof(l))) {
            r = -EFAULT;
            break;
        }
        r = do_record_lock(f, fd, a1 >= 36 ? a1 - 31 : a1, a1 >= 36, &l);
        if (!r && (a1 == 5 || a1 == 36)) r = copy_to_user((void *)a2, &l, sizeof(l));
        break;
    }
    case 8:
    case 10:
    case 15:
    case 1024: break;
    case 9:
    case 11: r = 0; break;
    case 1031:
    case 1032: r = f->inode && S_ISFIFO(f->inode->mode) ? 65536 : -EBADF; break;
    case 1033: r = memfd_seal(f, a2); break;
    case 1034: r = f->inode && f->inode->seals ? f->inode->seals : memfd_seal(f, 0); break;
    default: r = -EINVAL;
    }
    file_put(f);
    return r;
}

SYS(sys_flock) {
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    long r = do_flock(f, a1);
    file_put(f);
    return r;
}

SYS(sys_ioctl) {
    int fd = a0, v;  // cut to 32 bits: the rest of the register is the caller's garbage
    struct file *f = fd_get(fd);
    long r = 0;
    if (!f) return -EBADF;
    switch ((u32)a1) {
    case 0x5421:
        if (get_user(v, (int *)a2)) r = -EFAULT;
        else if (v) f->flags |= O_NONBLOCK;
        else f->flags &= ~O_NONBLOCK;
        break;
    case 0x5450: current->proc->files->cloexec[fd / 64] &= ~(1UL << (fd % 64)); break;
    case 0x5451: current->proc->files->cloexec[fd / 64] |= 1UL << (fd % 64); break;
    case 0x541B:
        if (f->inode && S_ISREG(f->inode->mode) && f->ops == &generic_file_ops) {
            r = put_user((int)MIN(f->inode->size - f->pos, 0x7fffffffUL), (int *)a2);
            break;
        }
        __attribute__((fallthrough));
    default: r = f->ops->ioctl ? f->ops->ioctl(f, a1, a2) : -ENOTTY;
    }
    file_put(f);
    return r;
}

static long make_pipe(u64 up, u32 flags) {
    struct file *r, *w;
    if (flags & ~(O_CLOEXEC | O_NONBLOCK)) return -EINVAL;
    int e = pipe_create(&r, &w, flags), fd[2];
    if (e) return e;
    fd[0] = fd_alloc(r, flags & O_CLOEXEC, 0);
    fd[1] = fd[0] < 0 ? fd[0] : fd_alloc(w, flags & O_CLOEXEC, 0);
    if (fd[0] < 0) {
        file_put(r);
        file_put(w);
        return fd[0];
    }
    if (fd[1] < 0) {
        fd_close(fd[0]);
        file_put(w);
        return fd[1];
    }
    if (copy_to_user((void *)up, fd, 8)) {
        fd_undo(fd[0], r);
        fd_undo(fd[1], w);
        return -EFAULT;
    }
    return 0;
}

static bool odd(u64 flags, u32 known) { return (u32)flags & ~known; }

SYS(sys_pipe) { return make_pipe(a0, 0); }
SYS(sys_pipe2) { return make_pipe(a0, a1); }

static long install(struct file *f, bool cloexec) {
    if (IS_ERR(f)) return PTR_ERR(f);
    int r = fd_alloc(f, cloexec, 0);
    if (r < 0) file_put(f);
    return r;
}

SYS(sys_eventfd) { return install(eventfd_new(a0, 0), false); }
SYS(sys_eventfd2) {
    return odd(a1, O_CLOEXEC | O_NONBLOCK | 1) ? -EINVAL : install(eventfd_new(a0, a1), a1 & O_CLOEXEC);
}
SYS(sys_timerfd_create) {
    return odd(a1, O_CLOEXEC | O_NONBLOCK) ? -EINVAL : install(timerfd_new(a0, a1), a1 & O_CLOEXEC);
}

SYS(sys_timerfd_settime) {
    struct file *f = fd_get(a0);
    s64 it[4], old[4];
    long r;
    if (!f) return -EBADF;
    r = copy_from_user(it, (void *)a2, 32) ? -EFAULT : timerfd_settime(f, a1, it, a3 ? old : NULL);
    if (!r && a3) r = copy_to_user((void *)a3, old, 32);
    file_put(f);
    return r;
}

SYS(sys_timerfd_gettime) {
    struct file *f = fd_get(a0);
    s64 v[4];
    if (!f) return -EBADF;
    long r = timerfd_gettime(f, v);
    if (!r) r = copy_to_user((void *)a1, v, 32);
    file_put(f);
    return r;
}

SYS(sys_signalfd4) {
    u64 m;
    if (a2 != 8 || a3 & ~(u64)(O_CLOEXEC | O_NONBLOCK)) return -EINVAL;
    if (copy_from_user(&m, (void *)a1, 8)) return -EFAULT;
    if ((int)a0 == -1) return install(signalfd_new(m, a3), a3 & O_CLOEXEC);
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    int r = signalfd_change(f, m);
    file_put(f);
    return r ? r : (int)a0;
}

SYS(sys_memfd_create) {
    if (odd(a1, 31)) return -EINVAL;
    char *n = getname(a0);
    if (IS_ERR(n)) return PTR_ERR(n);
    struct file *f = memfd_new(n, a1);
    kfree(n);
    return install(f, a1 & 1);
}

SYS(sys_inotify_init) { return install(inotify_new(0), false); }
SYS(sys_inotify_init1) { return odd(a0, O_CLOEXEC | O_NONBLOCK) ? -EINVAL : install(inotify_new(a0), a0 & O_CLOEXEC); }

// ---- waiting for events -------------------------------------------------------------------------
static long temp_mask(u64 umask) {  // installs a signal mask until return to user mode
    u64 m;
    if (!umask) return 0;
    if (copy_from_user(&m, (void *)umask, 8)) return -EFAULT;
    current->saved_sigmask = current->sigmask;
    current->restore_sigmask = true;
    current->sigmask = m & ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));
    return 0;
}

static long poll_user(u64 ufds, u64 n, s64 ns) {
    if (n > 65536) return -EINVAL;
    struct pollfd *p = kmalloc(MAX(n, 1UL) * sizeof(*p));
    if (!p) return -ENOMEM;
    long r = copy_from_user(p, (void *)ufds, n * sizeof(*p)) ? -EFAULT : do_poll(p, n, ns);
    if (r >= 0 && copy_to_user((void *)ufds, p, n * sizeof(*p))) r = -EFAULT;
    kfree(p);
    return r;
}

SYS(sys_poll) { return poll_user(a0, a1, (int)a2 < 0 ? -1 : (s64)(int)a2 * (s64)NSEC_PER_MSEC); }

static long ts_to_ns(u64 uts, s64 *ns) {
    struct timespec t;
    *ns = -1;
    if (!uts) return 0;
    if (copy_from_user(&t, (void *)uts, sizeof(t))) return -EFAULT;
    if (t.tv_sec < 0 || t.tv_nsec < 0 || t.tv_nsec >= (s64)NSEC_PER_SEC) return -EINVAL;
    *ns = t.tv_sec > 4000000000L ? -1 : t.tv_sec * (s64)NSEC_PER_SEC + t.tv_nsec;
    return 0;
}

SYS(sys_ppoll) {
    s64 ns;
    long e = ts_to_ns(a2, &ns);
    if (!e) e = temp_mask(a3);
    return e ? e : poll_user(a0, a1, ns);
}

static long do_select(int n, u64 ur, u64 uw, u64 ue, s64 ns) {
    if (n < 0 || n > 65536) return -EINVAL;
    size_t b = DIV_ROUND_UP(n, 64) * 8;
    u64 *s = kzalloc(b * 6 + 8);
    int np = 0;
    long r = -EFAULT;
    struct pollfd *p = kmalloc((n + 1) * sizeof(*p));
    if (!s || !p) {
        kfree(s);
        kfree(p);
        return -ENOMEM;
    }
    u64 u[3] = { ur, uw, ue }, *in[3], *out[3];
    for (int k = 0; k < 3; k++) {
        in[k] = s + k * b / 8;
        out[k] = s + (k + 3) * b / 8;
        if (u[k] && copy_from_user(in[k], (void *)u[k], b)) goto done;
    }
    for (int i = 0; i < n; i++) {
        int ev = (in[0][i / 64] >> (i % 64) & 1 ? POLLIN : 0) | (in[1][i / 64] >> (i % 64) & 1 ? POLLOUT : 0) |
            (in[2][i / 64] >> (i % 64) & 1 ? POLLPRI : 0);
        if (ev) p[np++] = (struct pollfd){ i, ev, 0 };
    }
    r = do_poll(p, np, ns);
    if (r < 0) goto done;
    r = 0;
    for (int i = 0; i < np; i++) {
        int f = p[i].fd, v = p[i].revents, e = p[i].events;
        if (v & POLLNVAL) {
            r = -EBADF;
            goto done;
        }
        if ((e & POLLIN) && (v & (POLLIN | POLLHUP | POLLERR))) {
            out[0][f / 64] |= 1UL << (f % 64);
            r++;
        }
        if ((e & POLLOUT) && (v & (POLLOUT | POLLERR))) {
            out[1][f / 64] |= 1UL << (f % 64);
            r++;
        }
        if ((e & POLLPRI) && (v & POLLPRI)) {
            out[2][f / 64] |= 1UL << (f % 64);
            r++;
        }
    }
    for (int k = 0; k < 3; k++)
        if (u[k] && copy_to_user((void *)u[k], out[k], b)) r = -EFAULT;

done:
    kfree(s);
    kfree(p);
    return r;
}

SYS(sys_select) {
    struct timeval t;
    s64 ns = -1;
    if (a4) {
        if (copy_from_user(&t, (void *)a4, sizeof(t))) return -EFAULT;
        ns = t.tv_sec * (s64)NSEC_PER_SEC + t.tv_usec * 1000;
        if (ns < 0) return -EINVAL;
    }
    return do_select(a0, a1, a2, a3, ns);
}

SYS(sys_pselect6) {
    s64 ns;
    u64 m[2] = { 0, 0 };
    long e = ts_to_ns(a4, &ns);
    if (!e && a5) e = copy_from_user(m, (void *)a5, 16);
    if (!e) e = temp_mask(m[0]);
    return e ? e : do_select(a0, a1, a2, a3, ns);
}

SYS(sys_epoll_create) { return (int)a0 <= 0 ? -EINVAL : install(epoll_new(0), false); }
SYS(sys_epoll_create1) { return odd(a0, O_CLOEXEC) ? -EINVAL : install(epoll_new(a0), a0 & O_CLOEXEC); }

SYS(sys_epoll_ctl) {
    struct file *e = fd_get(a0), *f = fd_get(a2);
    long r = -EBADF;
    if (e && f) r = epoll_ctl(e, a1, f, a2, (void *)a3);
    if (e) file_put(e);
    if (f) file_put(f);
    return r;
}

static long ep_wait(int fd, u64 ev, int max, s64 ms) {
    struct file *e = fd_get(fd);
    if (!e) return -EBADF;
    long r = epoll_wait(e, (void *)ev, max, ms);
    file_put(e);
    return r;
}

SYS(sys_epoll_wait) { return ep_wait(a0, a1, a2, (int)a3); }

SYS(sys_epoll_pwait) {
    long e = temp_mask(a4);
    return e ? e : ep_wait(a0, a1, a2, (int)a3);
}

SYS(sys_epoll_pwait2) {
    s64 ns;
    long e = ts_to_ns(a3, &ns);
    if (!e) e = temp_mask(a4);
    return e ? e : ep_wait(a0, a1, a2, ns < 0 ? -1 : (ns + 999999) / 1000000);
}

// ---- mounting -----------------------------------------------------------------------------------
SYS(sys_mount) {
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    char *s = a0 ? getname(a0) : kstrdup("none"), *t = getname(a1), *f = a2 ? getname(a2) : kstrdup("auto"),
         *o = a4 ? getname(a4) : NULL;
    long r = IS_ERR(s) ? PTR_ERR(s)
        : IS_ERR(t)    ? PTR_ERR(t)
        : IS_ERR(f)    ? PTR_ERR(f)
                       : vfs_mount(s, t, f, a3, IS_ERR(o) ? NULL : o);
    if (!IS_ERR(s)) kfree(s);
    if (!IS_ERR(t)) kfree(t);
    if (!IS_ERR(f)) kfree(f);
    if (!IS_ERR(o)) kfree(o);
    return r;
}

SYS(sys_umount) {
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    char *t = getname(a0);
    if (IS_ERR(t)) return PTR_ERR(t);
    long r = vfs_umount(t);
    kfree(t);
    return r;
}
