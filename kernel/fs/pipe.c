// SPDX-License-Identifier: GPL-3.0-or-later
// Pipes, FIFOs, eventfd, timerfd, signalfd, poll and epoll.
#include "fs.h"

// ---- pipes --------------------------------------------------------------------------------------
struct pipe {
    u8 *buf;
    u32 cap, head, len;
    int readers, writers, refs;
    u32 came[2];  // how many have opened it for reading and for writing so far
    struct waitq wq;
    struct mutex turn;  // readers
};

static struct pipe *pipe_new(void) {
    struct pipe *p = kzalloc(sizeof(*p));
    if (!p) return NULL;
    p->cap = 64 * KB;
    p->buf = kmalloc(p->cap);
    waitq_init(&p->wq);
    mutex_init(&p->turn);
    if (!p->buf) {
        kfree(p);
        return NULL;
    }
    return p;
}

static ssize_t pipe_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct pipe *p = f->priv;
    if (!n) return 0;
    for (;;) {
        mutex_lock(&p->turn);
        if (p->len) break;
        mutex_unlock(&p->turn);
        if (!p->writers) return 0;
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(p->wq, p->len || !p->writers);
        if (e) return e;
    }
    // The copy may sleep. Until it is done the data stay in the pipe, so that nobody writes over them.
    size_t c = MIN(n, (size_t)p->len), a = MIN(c, (size_t)(p->cap - p->head));
    int bad = copy_to_user(buf, p->buf + p->head, a) || (c > a && copy_to_user((u8 *)buf + a, p->buf, c - a));
    if (!bad) {
        p->head = (p->head + c) % p->cap;
        p->len -= c;
    }
    mutex_unlock(&p->turn);
    wake_all(&p->wq);
    return bad ? -EFAULT : (ssize_t)c;
}

static ssize_t pipe_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct pipe *p = f->priv;
    size_t done = 0;
    if (!n) return 0;
    u8 *tmp = kmalloc(MIN(n, 4096UL));
    if (!tmp) return -ENOMEM;
    long e = 0;
    while (done < n) {
        if (!p->readers) {
            send_signal_thread(current, SIGPIPE, NULL);
            e = -EPIPE;
            break;
        }
        size_t want = MIN(n - done, 4096UL);
        size_t need = n <= 4096 ? n : 1;  // writes up to PIPE_BUF are atomic
        if (p->cap - p->len < need) {
            if (f->flags & O_NONBLOCK) {
                e = -EAGAIN;
                break;
            }
            e = wait_event_intr(p->wq, p->cap - p->len >= need || !p->readers);
            if (e) break;
            continue;
        }
        want = MIN(want, (size_t)(p->cap - p->len));
        if (copy_from_user(tmp, (const u8 *)buf + done, want)) {
            e = -EFAULT;
            break;
        }
        want = MIN(want, (size_t)(p->cap - p->len));  // the copy may have slept
        if (!want || (n <= 4096 && want < n)) continue;
        u32 t = (p->head + p->len) % p->cap;
        size_t a = MIN(want, (size_t)(p->cap - t));
        memcpy(p->buf + t, tmp, a);
        memcpy(p->buf, tmp + a, want - a);
        p->len += want;
        done += want;
        wake_all(&p->wq);
    }
    kfree(tmp);
    if (done && f->dentry) {
        f->inode->mtime = f->inode->ctime = now_timespec();
        inode_mark_dirty(f->inode);
    }
    return done ? (ssize_t)done : e;
}

static u32 pipe_poll(struct file *f, struct poll_table *pt) {
    struct pipe *p = f->priv;
    poll_wait(&p->wq, pt);
    u32 r = 0;
    int acc = f->flags & O_ACCMODE;
    if (acc != O_WRONLY) {
        if (p->len) r |= POLLIN | POLLRDNORM;
        if (!p->writers) r |= POLLHUP;
    }
    if (acc != O_RDONLY) {
        if (p->cap - p->len >= 4096) r |= POLLOUT | POLLWRNORM;
        if (!p->readers) r |= POLLERR;
    }
    return r;
}

static long pipe_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct pipe *p = f->priv;
    if (cmd == 0x541B) return put_user((int)p->len, (int *)arg);
    return -ENOTTY;
}

static void pipe_release(struct file *f) {
    struct pipe *p = f->priv;
    int acc = f->flags & O_ACCMODE;
    if (acc != O_WRONLY) p->readers--;
    if (acc != O_RDONLY) p->writers--;
    wake_all(&p->wq);
    if (--p->refs == 0) {
        if (f->inode->pipe == p) f->inode->pipe = NULL;
        kfree(p->buf);
        kfree(p);
    }
}

static const struct file_ops pipe_ops = {
    .read = pipe_read, .write = pipe_write, .poll = pipe_poll, .ioctl = pipe_ioctl, .release = pipe_release
};

static struct inode *anon_inode(u32 mode) {
    struct inode *i = tmpfs_new_file("", 0600);
    if (i) {
        i->mode = mode;
        i->nlink = 0;
        if (current->proc) i->uid = current->proc->cred.euid;
    }
    return i;
}

static void pipe_free(struct pipe *p) {
    kfree(p->buf);
    kfree(p);
}

int pipe_create(struct file **r, struct file **w, u32 flags) {
    struct pipe *p = pipe_new();
    struct inode *i = p ? anon_inode(S_IFIFO | 0600) : NULL;
    *r = i ? file_new(&pipe_ops, i, NULL, O_RDONLY | (flags & O_NONBLOCK), p) : NULL;
    *w = *r ? file_new(&pipe_ops, i, NULL, O_WRONLY | (flags & O_NONBLOCK), p) : NULL;
    iput(i);
    if (*w) {
        p->readers = p->writers = 1;
        p->refs = 2;
        return 0;
    }
    if (*r) {
        p->readers = p->refs = 1;
        file_put(*r);
    } else if (p) pipe_free(p);
    return -ENOMEM;
}

struct file *fifo_open(struct dentry *d, u32 flags) {
    struct inode *i = d->inode;
    if (!i->pipe && !(i->pipe = pipe_new())) return ERR_PTR(-ENOMEM);
    struct pipe *p = i->pipe;
    int acc = flags & O_ACCMODE;
    bool nobody = acc == O_WRONLY && (flags & O_NONBLOCK) && !p->readers;
    struct file *f = nobody ? NULL : file_new(&pipe_ops, i, d, flags & (O_ACCMODE | O_NONBLOCK), p);
    if (!f) {
        if (!p->refs) {
            i->pipe = NULL;
            pipe_free(p);
        }
        return ERR_PTR(nobody ? -ENXIO : -ENOMEM);
    }
    p->refs++;
    if (acc != O_WRONLY) {
        p->readers++;
        p->came[0]++;
    }
    if (acc != O_RDONLY) {
        p->writers++;
        p->came[1]++;
    }
    wake_all(&p->wq);
    if (!(flags & O_NONBLOCK) && acc != O_RDWR) {  // wait for the other side, which may have gone again since
        int o = acc == O_RDONLY;
        u32 came = p->came[o];
        long e = (o ? p->writers : p->readers) ? 0 : wait_event_intr(p->wq, p->came[o] != came);
        if (e) {
            file_put(f);
            return ERR_PTR(e);
        }
    }
    return f;
}

// ---- eventfd ------------------------------------------------------------------------------------
struct evfd {
    u64 val;
    bool sem;
    struct waitq wq;
};

static ssize_t ev_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct evfd *e = f->priv;
    if (n < 8) return -EINVAL;
    if (!e->val) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long r = wait_event_intr(e->wq, e->val);
        if (r) return r;
    }
    u64 v = e->sem ? 1 : e->val;
    e->val -= v;
    wake_all(&e->wq);
    return copy_to_user(buf, &v, 8) ? -EFAULT : 8;
}

static ssize_t ev_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct evfd *e = f->priv;
    u64 v;
    if (n < 8) return -EINVAL;
    if (copy_from_user(&v, buf, 8)) return -EFAULT;
    if (v == ~0UL) return -EINVAL;
    if (e->val + v < e->val || e->val + v == ~0UL) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long r = wait_event_intr(e->wq, e->val + v > e->val && e->val + v != ~0UL);
        if (r) return r;
    }
    e->val += v;
    wake_all(&e->wq);
    return 8;
}

static u32 ev_poll(struct file *f, struct poll_table *pt) {
    struct evfd *e = f->priv;
    poll_wait(&e->wq, pt);
    return (e->val ? POLLIN : 0) | (e->val < ~1UL ? POLLOUT : 0);
}

static void priv_release(struct file *f) { kfree(f->priv); }
static const struct file_ops ev_ops = { .read = ev_read, .write = ev_write, .poll = ev_poll, .release = priv_release };

struct file *anon_file(const struct file_ops *ops, u32 flags, void *priv) {
    struct inode *i = anon_inode(S_IFREG | 0600);
    struct file *f = i ? file_new(ops, i, NULL, O_RDWR | (flags & O_NONBLOCK), priv) : NULL;
    iput(i);
    return f ? f : ERR_PTR(-ENOMEM);
}

struct file *eventfd_new(u32 init, int flags) {
    struct evfd *e = kzalloc(sizeof(*e));
    if (!e) return ERR_PTR(-ENOMEM);
    e->val = init;
    e->sem = flags & 1;
    waitq_init(&e->wq);
    return anon_file(&ev_ops, flags, e);
}

// ---- timerfd ------------------------------------------------------------------------------------
struct tfd {
    struct ktimer t;
    u64 interval, count, next;
    bool wall;
    struct waitq wq;
};

static void tfd_fire(void *a) {
    struct tfd *t = a;
    if (t->interval) {
        u64 now = now_ns(), n = now >= t->next ? (now - t->next) / t->interval + 1 : 0;
        t->count += n;
        t->next += n * t->interval;
        timer_set(&t->t, MAX(t->next, now + TIMER_MIN), tfd_fire, t);
    } else t->count++;
    wake_all(&t->wq);
}

static ssize_t tfd_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct tfd *t = f->priv;
    if (n < 8) return -EINVAL;
    if (!t->count) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long r = wait_event_intr(t->wq, t->count);
        if (r) return r;
    }
    u64 c = atomic_xchg(&t->count, 0);
    return copy_to_user(buf, &c, 8) ? -EFAULT : 8;
}

static u32 tfd_poll(struct file *f, struct poll_table *pt) {
    struct tfd *t = f->priv;
    poll_wait(&t->wq, pt);
    return t->count ? POLLIN : 0;
}

static void tfd_release(struct file *f) {
    struct tfd *t = f->priv;
    timer_cancel(&t->t);
    kfree(t);
}

static const struct file_ops tfd_ops = { .read = tfd_read, .poll = tfd_poll, .release = tfd_release };

struct file *timerfd_new(int clock, int flags) {
    if (clock != 0 && clock != 1 && clock != 7) return ERR_PTR(-EINVAL);
    struct tfd *t = kzalloc(sizeof(*t));
    if (!t) return ERR_PTR(-ENOMEM);
    waitq_init(&t->wq);
    t->wall = clock == 0;
    return anon_file(&tfd_ops, flags, t);
}

long timerfd_gettime(struct file *f, s64 *cur) {
    if (f->ops != &tfd_ops) return -EINVAL;
    struct tfd *t = f->priv;
    u64 now = now_ns(), left = !t->t.active ? 0 : t->next > now ? t->next - now : 1;
    cur[0] = t->interval / NSEC_PER_SEC;
    cur[1] = t->interval % NSEC_PER_SEC;
    cur[2] = left / NSEC_PER_SEC;
    cur[3] = left % NSEC_PER_SEC;
    return 0;
}

long timerfd_settime(struct file *f, int flags, const s64 *it, s64 *old) {
    if (f->ops != &tfd_ops) return -EINVAL;
    struct tfd *t = f->priv;
    for (int k = 0; k < 4; k += 2)
        if (it[k] < 0 || (u64)it[k + 1] >= NSEC_PER_SEC) return -EINVAL;
    if (old) timerfd_gettime(f, old);
    timer_cancel(&t->t);
    t->count = 0;
    t->interval = MIN(it[0], TIMER_MAX) * NSEC_PER_SEC + it[1];
    s64 v = MIN(it[2], TIMER_MAX) * (s64)NSEC_PER_SEC + it[3];
    if (!v) return 0;
    if (flags & 1) {
        if (t->wall) v -= realtime_ns() - (s64)now_ns();
        if (v < 1) v = 1;
    } else v += now_ns();
    timer_set(&t->t, t->next = v, tfd_fire, t);
    return 0;
}

// ---- signalfd -----------------------------------------------------------------------------------
struct sfd {
    u64 mask;
};

static struct waitq sfd_wait = { LIST_INIT(sfd_wait.head) };  // everybody with a signalfd waits here

void signalfd_wake(void) { wake_all(&sfd_wait); }

static u64 sfd_ready(struct sfd *s) { return (current->pending.mask | current->proc->pending.mask) & s->mask; }

static ssize_t sfd_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct sfd *s = f->priv;
    struct siginfo i;
    size_t done = 0;
    if (n < 128) return -EINVAL;
    while (!sfd_ready(s)) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(sfd_wait, sfd_ready(s));
        if (e) return e;
    }
    while (done + 128 <= n && signal_take(s->mask, &i)) {
        u32 out[32] = { i.si_signo, i.si_errno, i.si_code, i.si_pid, i.si_uid };
        out[10] = i.si_status;
        out[11] = i.si_value;
        memcpy(out + 12, &i.si_value, 8);
        if (copy_to_user((u8 *)buf + done, out, 128)) return done ? (ssize_t)done : -EFAULT;
        done += 128;
    }
    return done ? (ssize_t)done : -EAGAIN;
}

static u32 sfd_poll(struct file *f, struct poll_table *pt) {
    poll_wait(&sfd_wait, pt);
    return sfd_ready(f->priv) ? POLLIN : 0;
}

static const struct file_ops sfd_ops = { .read = sfd_read, .poll = sfd_poll, .release = priv_release };

int signalfd_change(struct file *f, u64 mask) {
    if (f->ops != &sfd_ops) return -EINVAL;
    ((struct sfd *)f->priv)->mask = mask & ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));  // nobody can read these away
    return 0;
}

struct file *signalfd_new(u64 mask, int flags) {
    struct sfd *s = kzalloc(sizeof(*s));
    if (!s) return ERR_PTR(-ENOMEM);
    struct file *f = anon_file(&sfd_ops, flags, s);
    if (!IS_ERR(f)) signalfd_change(f, mask);
    return f;
}

// ---- poll ---------------------------------------------------------------------------------------
struct poll_waiter {
    struct poll_table pt;
    int n;
    struct wait_entry *e;
    int cap;
};

static void poll_queue(struct poll_table *pt, struct waitq *q) {
    struct poll_waiter *w = container_of(pt, struct poll_waiter, pt);
    if (w->n >= w->cap) return;
    struct wait_entry *e = &w->e[w->n++];
    e->t = current;
    e->func = NULL;
    list_init(&e->link);
    waitq_add(q, e);
}

static u32 file_poll(struct file *f, struct poll_table *pt) {
    return f->ops->poll ? f->ops->poll(f, pt) : POLLIN | POLLOUT | POLLRDNORM | POLLWRNORM;
}

long do_poll(struct pollfd *fds, int n, s64 timeout) {
    u64 deadline = timeout < 0 ? 0 : now_ns() + timeout;
    struct file **files = kzalloc((n + 1) * sizeof(*files));
    struct poll_waiter w = { .pt = { .queue = poll_queue }, .cap = n * 2 + 1 };
    w.e = kmalloc(w.cap * sizeof(struct wait_entry));
    if (!files || !w.e) {
        kfree(files);
        kfree(w.e);
        return -ENOMEM;
    }
    for (int i = 0; i < n; i++)
        if (fds[i].fd >= 0) files[i] = fd_get(fds[i].fd);
    long ready = 0;
    bool first = true;
    for (;;) {
        current->state = T_SLEEP_INTR;
        ready = 0;
        for (int i = 0; i < n; i++) {
            fds[i].revents = 0;
            if (fds[i].fd < 0) continue;
            u32 r =
                files[i] ? file_poll(files[i], first ? &w.pt : NULL) & (fds[i].events | POLLERR | POLLHUP) : POLLNVAL;
            fds[i].revents = r;
            if (r) ready++;
        }
        first = false;
        if (ready || timeout == 0) break;
        if (deadline && now_ns() >= deadline) break;
        if (signal_pending(current)) {
            ready = -EINTR;
            break;
        }
        schedule_until(deadline);
    }
    current->state = T_RUNNING;
    for (int i = 0; i < w.n; i++) waitq_remove(&w.e[i]);
    for (int i = 0; i < n; i++)
        if (files[i]) file_put(files[i]);
    kfree(files);
    kfree(w.e);
    return ready;
}

// ---- epoll --------------------------------------------------------------------------------------
#define EP_NEST 5  // so many of them may contain each other, one inside the other

struct epoll {
    struct list items, ready;
    struct waitq wq;
    struct file *file;
    u32 round;  // of the last count, and its result
    int levels;
};

struct epitem {
    struct poll_table pt;
    struct epoll *ep;
    struct file *f;
    int fd;
    struct epoll_event ev;
    struct list link, ready_link, file_link;
    struct wait_entry w[2];
    int nw;
};

static void ep_mark_ready(struct epitem *it) {
    u64 fl = irq_save();
    if (list_empty(&it->ready_link)) list_add_tail(&it->ep->ready, &it->ready_link);
    irq_restore(fl);
    wake_poll(&it->ep->wq, POLLIN);
}

static void ep_wake(struct wait_entry *e, u32 key) {
    (void)key;
    ep_mark_ready(e->priv);
}

static void ep_queue(struct poll_table *pt, struct waitq *q) {
    struct epitem *it = container_of(pt, struct epitem, pt);
    if (it->nw >= 2) return;
    struct wait_entry *e = &it->w[it->nw++];
    e->t = NULL;
    e->func = ep_wake;
    e->priv = it;
    list_init(&e->link);
    waitq_add(q, e);
}

static void ep_remove(struct epitem *it) {
    for (int i = 0; i < it->nw; i++) waitq_remove(&it->w[i]);
    u64 fl = irq_save();
    list_del(&it->ready_link);
    list_del(&it->link);
    list_del(&it->file_link);
    irq_restore(fl);
    kfree(it);
}

void epoll_file_closed(struct file *f) {
    while (!list_empty(&f->epitems)) ep_remove(list_first(&f->epitems, struct epitem, file_link));
}

static void ep_release(struct file *f) {
    struct epoll *ep = f->priv;
    while (!list_empty(&ep->items)) ep_remove(list_first(&ep->items, struct epitem, link));
    kfree(ep);
}

static u32 ep_poll(struct file *f, struct poll_table *pt) {
    struct epoll *ep = f->priv;
    poll_wait(&ep->wq, pt);
    struct epitem *it;
    list_for_each(
        it, &ep->ready, ready_link) if (file_poll(it->f, NULL) & (it->ev.events | POLLERR | POLLHUP)) return POLLIN;
    return 0;
}

static const struct file_ops ep_ops = { .poll = ep_poll, .release = ep_release };

struct file *epoll_new(int flags) {
    struct epoll *ep = kzalloc(sizeof(*ep));
    if (!ep) return ERR_PTR(-ENOMEM);
    list_init(&ep->items);
    list_init(&ep->ready);
    waitq_init(&ep->wq);
    (void)flags;
    struct file *f = anon_file(&ep_ops, 0, ep);
    if (!IS_ERR(f)) ep->file = f;
    return f;
}

// The longest way down through what it contains, or up through those that contain it. Too long if it leads to `not_me`.
static u32 ep_round;

static int ep_levels(struct epoll *ep, struct epoll *not_me, bool up, int deep) {
    struct epitem *it;
    int most = 0;
    if (ep == not_me || deep > EP_NEST) return EP_NEST + 1;
    if (ep->round == ep_round) return ep->levels;
    if (up) {
        list_for_each(it, &ep->file->epitems, file_link) most = MAX(most, ep_levels(it->ep, not_me, up, deep + 1));
    } else {
        list_for_each(it, &ep->items, link) if (it->f->ops == &ep_ops) most =
            MAX(most, ep_levels(it->f->priv, not_me, up, deep + 1));
    }
    ep->round = ep_round;
    return ep->levels = most + 1;
}

static bool ep_too_deep(struct epoll *outer, struct epoll *inner) {
    ep_round++;
    int below = ep_levels(inner, outer, false, 0);
    ep_round++;
    return below + ep_levels(outer, NULL, true, 0) > EP_NEST;
}

long epoll_ctl(struct file *epf, int op, struct file *f, int fd, struct epoll_event *uev) {
    if (epf->ops != &ep_ops || f == epf) return -EINVAL;
    struct epoll *ep = epf->priv;
    struct epoll_event ev = { 0 };
    if (op != EPOLL_CTL_DEL && copy_from_user(&ev, uev, sizeof(ev))) return -EFAULT;
    if (!f->ops->poll) return -EPERM;
    struct epitem *it, *hit = NULL;
    list_for_each(it, &ep->items, link) if (it->f == f && it->fd == fd) {
        hit = it;
        break;
    }
    if (op == EPOLL_CTL_DEL) {
        if (!hit) return -ENOENT;
        ep_remove(hit);
        return 0;
    }
    if (op == EPOLL_CTL_ADD) {
        if (hit) return -EEXIST;
        if (f->ops == &ep_ops && ep_too_deep(ep, f->priv)) return -ELOOP;
        hit = kzalloc(sizeof(*hit));
        if (!hit) return -ENOMEM;
        hit->ep = ep;
        hit->f = f;
        hit->fd = fd;
        hit->pt.queue = ep_queue;
        list_init(&hit->ready_link);
        list_add_tail(&ep->items, &hit->link);
        list_add_tail(&f->epitems, &hit->file_link);
        hit->ev = ev;
        if (file_poll(f, &hit->pt) & (ev.events | POLLERR | POLLHUP)) ep_mark_ready(hit);
        return 0;
    }
    if (op != EPOLL_CTL_MOD) return -EINVAL;
    if (!hit) return -ENOENT;
    hit->ev = ev;
    if (file_poll(f, NULL) & (ev.events | POLLERR | POLLHUP)) ep_mark_ready(hit);
    return 0;
}

static int ep_collect(struct epoll *ep, struct epoll_event *out, int max) {
    int n = 0;
    struct list again;
    list_init(&again);
    for (;;) {
        u64 fl = irq_save();
        if (list_empty(&ep->ready) || n >= max) {
            irq_restore(fl);
            break;
        }
        struct epitem *it = list_first(&ep->ready, struct epitem, ready_link);
        list_del(&it->ready_link);
        irq_restore(fl);
        u32 mask = it->ev.events & ~(EPOLLET | EPOLLONESHOT);
        u32 r = mask ? file_poll(it->f, NULL) & (mask | POLLERR | POLLHUP) : 0;
        if (!r) continue;
        out[n].events = r;
        out[n].data = it->ev.data;
        n++;
        if (it->ev.events & EPOLLONESHOT) it->ev.events = 0;
        else if (!(it->ev.events & EPOLLET))
            list_add_tail(&again, &it->ready_link);  // level triggered: check again next time
    }
    u64 fl = irq_save();
    while (!list_empty(&again)) {
        struct list *l = again.next;
        list_del(l);
        list_add_tail(&ep->ready, l);
    }
    irq_restore(fl);
    return n;
}

long epoll_wait(struct file *epf, struct epoll_event *uev, int max, s64 ms) {
    if (epf->ops != &ep_ops || max <= 0) return -EINVAL;
    struct epoll *ep = epf->priv;
    u64 deadline = ms < 0 ? 0 : now_ns() + ms * NSEC_PER_MSEC;
    max = MIN(max, 256);
    struct epoll_event *k = kmalloc(max * sizeof(*k));
    if (!k) return -ENOMEM;
    int n = ep_collect(ep, k, max);
    long e = 0;
    if (!n && ms != 0) e = __wait_event(ep->wq, (n = ep_collect(ep, k, max)) > 0, T_SLEEP_INTR, deadline);
    if (n > 0) e = copy_to_user(uev, k, n * sizeof(*k)) ? -EFAULT : n;
    else if (e == -ETIMEDOUT) e = 0;
    else if (e == -ERESTARTSYS) e = -EINTR;
    kfree(k);
    return e;
}
