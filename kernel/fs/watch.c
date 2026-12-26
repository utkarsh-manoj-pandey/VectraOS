// SPDX-License-Identifier: GPL-3.0-or-later
// inotify: programs are told when files and folders change. A watch belongs to an inode and holds a reference to it.
// Such references neither keep a deleted file alive nor a drive busy.
#include "syscall.h"

#define BUCKETS   64
#define QUEUE_MAX 16384  // events that may wait for one reader; later ones are lost, and the reader learns that

struct watch {
    struct list by_inode, by_reader;
    struct reader *r;
    struct inode *inode;
    u32 mask;
    int wd;
};

struct event {
    struct list link;
    struct {
        int wd;
        u32 mask, cookie, len;
    } head;
    char name[];
};

struct reader {
    struct waitq wq;
    struct list watches, events;
    int last_wd, count;
    size_t bytes;
};

int nr_watches;
static struct list bucket[BUCKETS];

static struct list *bucket_of(struct inode *i) { return &bucket[((u64)i >> 6) * 0x9E3779B97F4A7C15ul >> 58]; }

// ---- events -------------------------------------------------------------------------------------
static void tell(struct reader *r, int wd, u32 mask, u32 cookie, const char *name, int len) {
    u32 room = name ? ALIGN_UP(len + 1, 16) : 0;
    struct event *e = list_empty(&r->events) ? NULL : list_entry(r->events.prev, struct event, link);
    if (e && e->head.wd == wd && e->head.mask == mask && e->head.cookie == cookie && e->head.len == room &&
        (!room || (!memcmp(e->name, name, len) && !e->name[len])))
        return;  // the same once more
    if (r->count >= QUEUE_MAX) {
        if (e->head.mask == IN_Q_OVERFLOW) return;
        wd = -1;
        mask = IN_Q_OVERFLOW;
        cookie = room = 0;
    }
    if (!(e = kzalloc(sizeof(*e) + room))) return;
    e->head.wd = wd;
    e->head.mask = mask;
    e->head.cookie = cookie;
    e->head.len = room;
    if (room) memcpy(e->name, name, len);
    list_add_tail(&r->events, &e->link);
    r->count++;
    r->bytes += sizeof(e->head) + room;
    wake_all(&r->wq);
}

static void end(struct watch *w) {  // the inode keeps its reference
    list_del(&w->by_inode);
    list_del(&w->by_reader);
    nr_watches--;
    kfree(w);
}

static int count(struct inode *i) {
    struct watch *w;
    int n = 0;
    if (i->flags & INO_WATCHED) list_for_each(w, bucket_of(i), by_inode) n += w->inode == i;
    return n;
}

static void stop(struct watch *w) {
    struct inode *i = w->inode;
    tell(w->r, w->wd, IN_IGNORED, 0, NULL, 0);
    end(w);
    if (!count(i)) i->flags &= ~INO_WATCHED;
    iput(i);
}

// The caller holds a reference to the inode, so nothing in here can sleep.
static void spread(struct inode *i, u32 what, u32 cookie, const char *name, int len, bool unnamed) {
    struct watch *w, *t;
    if (!(i->flags & INO_WATCHED)) return;
    list_for_each_safe(w, t, bucket_of(i), by_inode) {
        if (w->inode != i || !(w->mask & what) || (unnamed && w->mask & IN_EXCL_UNLINK)) continue;
        tell(w->r, w->wd, what, cookie, name, len);
        if (w->mask & IN_ONESHOT) stop(w);
    }
}

void watch_name(struct inode *dir, u32 what, u32 cookie, const char *name, int len) {
    if (nr_watches) spread(dir, what, cookie, name, len, false);
}

void watch_inode(struct inode *i, u32 what) {
    if (nr_watches) spread(i, what | (S_ISDIR(i->mode) && what != IN_MOVE_SELF ? IN_ISDIR : 0), 0, NULL, 0, false);
}

void watch_spread(struct dentry *d, u32 what) {
    if (S_ISDIR(d->inode->mode)) what |= IN_ISDIR;
    if (d->parent != d && d->parent->inode) spread(d->parent->inode, what, 0, d->name, d->len, !d->hashed);
    spread(d->inode, what, 0, NULL, 0, false);
}

// ---- files and drives that go away --------------------------------------------------------------
void watch_iput(struct inode *i) {  // before a reference is dropped: is it the last one apart from ours?
    struct watch *w, *t;
    if (i->nlink || i->refs - 1 - !!(i->flags & INO_DIRTY) != count(i)) return;
    list_for_each_safe(w, t, bucket_of(i), by_inode) if (w->inode == i) {
        if (w->mask & IN_DELETE_SELF) tell(w->r, w->wd, IN_DELETE_SELF, 0, NULL, 0);
        tell(w->r, w->wd, IN_IGNORED, 0, NULL, 0);
        end(w);
        i->refs--;
    }
    i->flags &= ~INO_WATCHED;
}

int watch_refs(struct inode *i) { return count(i); }

void watch_umount(struct super *sb) {
    struct watch *w;
    for (int k = 0; nr_watches && k < BUCKETS; k++) {
    again:
        list_for_each(w, &bucket[k], by_inode) if (w->inode->sb == sb) {
            tell(w->r, w->wd, IN_UNMOUNT, 0, NULL, 0);
            stop(w);  // may sleep
            goto again;
        }
    }
}

// ---- the descriptor -----------------------------------------------------------------------------
static ssize_t in_read(struct file *f, void *b, size_t n, s64 *pos) {
    (void)pos;
    struct reader *r = f->priv;
    size_t done = 0;
    if (list_empty(&r->events)) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(r->wq, !list_empty(&r->events));
        if (e) return e;
    }
    while (!list_empty(&r->events)) {
        struct event *e = list_first(&r->events, struct event, link);
        size_t k = sizeof(e->head) + e->head.len;
        if (done + k > n) return done ? (ssize_t)done : -EINVAL;
        list_del(&e->link);  // claim before copying: the copy may sleep
        r->count--;
        r->bytes -= k;
        int bad = copy_to_user((u8 *)b + done, &e->head, k);
        kfree(e);
        if (bad) return done ? (ssize_t)done : -EFAULT;
        done += k;
    }
    return done;
}

static u32 in_poll(struct file *f, struct poll_table *pt) {
    struct reader *r = f->priv;
    poll_wait(&r->wq, pt);
    return list_empty(&r->events) ? 0 : POLLIN | POLLRDNORM;
}

static long in_ioctl(struct file *f, u32 cmd, u64 arg) {
    return cmd == 0x541B ? put_user((int)((struct reader *)f->priv)->bytes, (int *)arg) : -ENOTTY;
}

static void in_release(struct file *f) {
    struct reader *r = f->priv;
    while (!list_empty(&r->watches)) stop(list_first(&r->watches, struct watch, by_reader));
    struct event *e, *t;
    list_for_each_safe(e, t, &r->events, link) kfree(e);
    kfree(r);
}

static const struct file_ops in_ops = { .read = in_read, .poll = in_poll, .ioctl = in_ioctl, .release = in_release };

struct file *inotify_new(int flags) {
    if (!bucket[0].next)
        for (int k = 0; k < BUCKETS; k++) list_init(&bucket[k]);
    struct reader *r = kzalloc(sizeof(*r));
    if (!r) return ERR_PTR(-ENOMEM);
    waitq_init(&r->wq);
    list_init(&r->watches);
    list_init(&r->events);
    struct file *f = anon_file(&in_ops, flags, r);
    if (IS_ERR(f)) kfree(r);
    return f;
}

static long add(struct reader *r, struct inode *i, u32 mask) {
    struct watch *w;
    list_for_each(w, bucket_of(i), by_inode) if (w->inode == i && w->r == r) {
        if (mask & IN_MASK_CREATE) return -EEXIST;
        w->mask = mask & IN_MASK_ADD ? w->mask | mask : mask;
        return w->wd;
    }
    if ((u64)nr_watches >= CLAMP(ram_pages / 16, 8192UL, 65536UL)) return -ENOSPC;
    if (!(w = kzalloc(sizeof(*w)))) return -ENOMEM;
    w->r = r;
    w->inode = iget(i);
    w->mask = mask;
    w->wd = ++r->last_wd;
    i->flags |= INO_WATCHED;
    list_add_tail(bucket_of(i), &w->by_inode);
    list_add_tail(&r->watches, &w->by_reader);
    nr_watches++;
    return w->wd;
}

SYS(sys_inotify_add) {
    u32 mask = a2;
    if (!(mask & (IN_ALL_EVENTS | IN_UNMOUNT | IN_IGNORED | IN_Q_OVERFLOW))) return -EINVAL;
    if ((mask & IN_MASK_ADD && mask & IN_MASK_CREATE) || !pledged(PL_RPATH))
        return pledged(PL_RPATH) ? -EINVAL : -EPERM;
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    char *p = f->ops == &in_ops ? getname(a1) : ERR_PTR(-EINVAL);
    long r = IS_ERR(p) ? PTR_ERR(p) : 0;
    if (!r) {
        struct dentry *d =
            path_get(p, (mask & IN_DONT_FOLLOW ? 0 : LOOKUP_FOLLOW) | (mask & IN_ONLYDIR ? LOOKUP_DIR : 0));
        kfree(p);
        if (IS_ERR(d)) r = PTR_ERR(d);
        else {
            r = inode_permission(d->inode, 4);
            if (!r) r = vfs_unveil_ok(d, 4) ? add(f->priv, d->inode, mask) : -EACCES;
            dput(d);
        }
    }
    file_put(f);
    return r;
}

SYS(sys_inotify_remove) {
    struct file *f = fd_get(a0);
    if (!f) return -EBADF;
    long r = -EINVAL;
    struct watch *w;
    if (f->ops == &in_ops) list_for_each(w, &((struct reader *)f->priv)->watches, by_reader) if (w->wd == (int)a1) {
            stop(w);
            r = 0;
            break;
        }
    file_put(f);
    return r;
}
