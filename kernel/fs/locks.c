// SPDX-License-Identifier: GPL-3.0-or-later
// Advisory locks: BSD flock(2) and POSIX record locks. Both live on inode->flocks.
#include "fs.h"

// type: 1 shared, 2 exclusive; end inclusive
struct lock {
    struct list link;
    void *owner;
    int type;
    bool posix, ofd;
    s64 start, end;
    int pid;
};

static struct waitq lock_wq = { LIST_INIT(lock_wq.head) };

static struct lock *conflict(struct inode *i, bool posix, void *owner, int type, s64 s, s64 e) {
    struct lock *l;
    list_for_each(l, &i->flocks, link) if (l->posix == posix && l->owner != owner && l->start <= e && l->end >= s &&
        (type == 2 || l->type == 2)) return l;
    return NULL;
}

static int insert(struct inode *i, bool posix, void *owner, int type, s64 s, s64 e) {
    struct lock *l = kmalloc(sizeof(*l));
    if (!l) return -ENOLCK;
    *l = (struct lock){ .owner = owner,
        .type = type,
        .posix = posix,
        .start = s,
        .end = e,
        .pid = current->proc ? current->proc->pid : 0 };
    list_add_tail(&i->flocks, &l->link);
    return 0;
}

// Removes the owner's coverage of [s, e], splitting locks that extend past it.
static int carve(struct inode *i, bool posix, void *owner, s64 s, s64 e) {
    struct lock *l, *t;
    bool any = false;
    list_for_each_safe(l, t, &i->flocks, link) {
        if (l->posix != posix || l->owner != owner || l->start > e || l->end < s) continue;
        any = true;
        if (l->start < s && l->end > e) {
            int r = insert(i, posix, owner, l->type, e + 1, l->end);
            if (r) return r;
            list_last(&i->flocks, struct lock, link)->ofd = l->ofd;
            l->end = s - 1;
        } else if (l->start < s) l->end = s - 1;
        else if (l->end > e) l->start = e + 1;
        else {
            list_del(&l->link);
            kfree(l);
        }
    }
    if (any) wake_all(&lock_wq);
    return 0;
}

long do_flock(struct file *f, int op) {
    struct inode *i = f->inode;
    int type = (op & 3) == 1 ? 1 : (op & 3) == 2 ? 2 : 0;
    if (!i) return -EINVAL;
    if (!(op & 8) && !type) return -EINVAL;
    carve(i, false, f, 0, 0);
    f->flock_type = 0;
    if (op & 8) return 0;
    if (conflict(i, false, f, type, 0, 0)) {
        if (op & 4) return -EAGAIN;
        long r = wait_event_intr(lock_wq, !conflict(i, false, f, type, 0, 0));
        if (r) return r;
    }
    int r = insert(i, false, f, type, 0, 0);
    if (!r) f->flock_type = type;
    return r;
}

void flock_release(struct file *f) {
    if (f->flock_type && f->inode) carve(f->inode, false, f, 0, 0);
    if (f->ofd_locks) carve(f->inode, true, f, 0, 0x7fffffffffffffffL);
}

// Record locks belong to the process (its table of descriptors) or, `ofd`, to the open file.
// cmd: 5 get, 6 set, 7 set and wait
long do_record_lock(struct file *f, int fd, int cmd, bool ofd, struct flock *l) {
    struct inode *i = f->inode;
    struct fdtable *t = current->proc->files;
    void *owner = ofd ? (void *)f : (void *)t;
    if (!i || l->l_type < 0 || l->l_type > 2 || (ofd && l->l_pid)) return -EINVAL;
    s64 base = l->l_whence == SEEK_CUR ? f->pos : l->l_whence == SEEK_END ? (s64)i->size : 0, s = base + l->l_start, e;
    if (l->l_len < 0) {
        e = s - 1;
        s += l->l_len;
    } else e = l->l_len ? s + l->l_len - 1 : 0x7fffffffffffffffL;
    if (s < 0) return -EINVAL;
    int type = l->l_type == 0 ? 1 : 2;
    if (cmd == 5) {
        struct lock *c = l->l_type == 2 ? NULL : conflict(i, true, owner, type, s, e);
        if (!c) {
            l->l_type = 2;
            return 0;
        }
        *l = (struct flock){ .l_type = c->type == 2 ? 1 : 0,
            .l_whence = 0,
            .l_start = c->start,
            .l_len = c->end == 0x7fffffffffffffffL ? 0 : c->end - c->start + 1,
            .l_pid = c->ofd ? -1 : c->pid };
        return 0;
    }
    if (l->l_type == 2) return carve(i, true, owner, s, e);
    if (conflict(i, true, owner, type, s, e)) {
        if (cmd == 6) return -EAGAIN;
        long r = wait_event_intr(lock_wq, !conflict(i, true, owner, type, s, e));
        if (r) return r;
    }
    // Another thread may have closed the descriptor meanwhile. Nobody would release the lock then.
    if (!ofd && (fd >= t->cap || t->fd[fd] != f)) return -EBADF;
    int r = carve(i, true, owner, s, e);
    if (!r) r = insert(i, true, owner, type, s, e);
    if (!r && ofd) f->ofd_locks = list_last(&i->flocks, struct lock, link)->ofd = true;
    return r;
}

void posix_locks_release(struct inode *i, struct fdtable *owner) {
    if (!list_empty(&i->flocks)) carve(i, true, owner, 0, 0x7fffffffffffffffL);
}
