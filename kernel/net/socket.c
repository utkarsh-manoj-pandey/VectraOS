// SPDX-License-Identifier: GPL-3.0-or-later
// The socket system calls and Unix domain sockets (stream, datagram, seqpacket, descriptor passing, peer credentials).
#include "net.h"

static struct list usocks = LIST_INIT(usocks);          // Unix sockets with a name
static struct list open_socks = LIST_INIT(open_socks);  // Unix sockets with a file
static int travelling;                                  // Unix sockets that lie in the queues of others
#define CHUNK (32 * KB)

struct skb *skb_new(u32 len) {
    struct skb *b = kmalloc(sizeof(*b) + len);
    if (b) {
        memset(b, 0, sizeof(*b));
        b->len = len;
        b->data = b->buf;
        list_init(&b->link);
    }
    return b;
}

// A descriptor in a message may be a socket with messages, which hold more of them, and so on. This goes through all
// that without recursion: the kernel's stack is small, and such a chain is easily made.
void skb_free(struct skb *b) {
    static struct skb *waste;
    static bool busy;
    if (!b) return;
    if (!b->fds) {
        kfree(b);
        return;
    }
    b->data = (u8 *)waste;
    waste = b;
    if (busy) return;
    busy = true;
    while ((b = waste)) {
        waste = (struct skb *)b->data;
        travelling -= b->nsocks;
        for (int i = 0; i < b->nfds; i++) file_put(b->fds[i]);
        kfree(b->fds);
        kfree(b);
    }
    busy = false;
}

struct sock *sock_new(int family, int type, int proto) {
    struct sock *s = kzalloc(sizeof(*s));
    if (!s) return NULL;
    s->family = family;
    s->type = type;
    s->proto = proto;
    s->refs = 1;
    s->rx_max = 256 * KB;
    waitq_init(&s->wq);
    mutex_init(&s->turn);
    list_init(&s->rx);
    list_init(&s->acceptq);
    list_init(&s->accept_link);
    list_init(&s->ulink);
    list_init(&s->olink);
    list_init(&s->ilink);
    if (current->proc) {
        s->cred.pid = current->proc->pid;
        s->cred.uid = current->proc->cred.euid;
        s->cred.gid = current->proc->cred.egid;
    }
    return s;
}

void sock_put(struct sock *s) {
    if (!s || --s->refs) return;
    struct skb *b, *t;
    list_for_each_safe(b, t, &s->rx, link) {
        list_del(&b->link);
        skb_free(b);
    }
    if (s->bound) iput(s->bound);
    kfree(s);
}

int iov_in(void *dst, const struct msg *m, size_t off, size_t n) {
    for (int i = 0; i < m->niov && n; i++) {
        size_t l = m->iov[i].iov_len;
        if (off >= l) {
            off -= l;
            continue;
        }
        size_t c = MIN(l - off, n);
        if (copy_from_user(dst, (u8 *)m->iov[i].iov_base + off, c)) return -EFAULT;
        dst = (u8 *)dst + c;
        n -= c;
        off = 0;
    }
    return n ? -EFAULT : 0;
}

int iov_out(const struct msg *m, size_t off, const void *src, size_t n) {
    for (int i = 0; i < m->niov && n; i++) {
        size_t l = m->iov[i].iov_len;
        if (off >= l) {
            off -= l;
            continue;
        }
        size_t c = MIN(l - off, n);
        if (copy_to_user((u8 *)m->iov[i].iov_base + off, src, c)) return -EFAULT;
        src = (const u8 *)src + c;
        n -= c;
        off = 0;
    }
    return n ? -EFAULT : 0;
}

long sock_wait(struct sock *s, bool (*ready)(struct sock *), struct msg *m) {
    if (ready(s)) return 0;
    if (m->nonblock) return -EAGAIN;
    long e = wait_event_intr_deadline(s->wq, ready(s), m->deadline);
    return e == -ETIMEDOUT ? -EAGAIN : e;
}

long recv_wait(struct sock *s, bool (*ready)(struct sock *), struct msg *m) {
    long e = 0;
    while (!e && !ready(s)) {
        mutex_unlock(&s->turn);
        e = sock_wait(s, ready, m);
        mutex_lock(&s->turn);
    }
    return e;
}

// ---- Unix sockets -------------------------------------------------------------------------------
static bool u_readable(struct sock *s) {
    return !list_empty(&s->rx) || s->rd_shut || !s->peer || s->peer->wr_shut || s->peer->closed;
}

static bool u_dreadable(struct sock *s) { return !list_empty(&s->rx) || s->rd_shut; }
static bool u_acceptable(struct sock *s) { return !list_empty(&s->acceptq) || !s->listening; }
static bool u_gone(struct sock *s) { return !s->peer || s->peer->closed || s->peer->rd_shut || s->wr_shut; }
// why a datagram cannot go from one socket to another, or 0
static int d_barred(struct sock *s, struct sock *to) {
    if (s->wr_shut) return -EPIPE;
    return to->closed ? -ECONNREFUSED : to->rd_shut ? -EPIPE : 0;
}
static bool u_writable(struct sock *s) { return u_gone(s) || s->peer->rx_bytes < s->peer->rx_max; }

static struct sock *unix_find(const struct sockaddr_un *a, u32 len, int *err) {
    struct sock *s;
    *err = -ECONNREFUSED;
    if (len <= 2) {
        *err = -EINVAL;
        return NULL;
    }
    if (!a->sun_path[0]) {  // abstract name
        list_for_each(
            s, &usocks, ulink) if (s->namelen == len && !memcmp(s->name.sun_path, a->sun_path, len - 2)) return s;
        return NULL;
    }
    char p[109];
    strlcpy(p, a->sun_path, MIN((size_t)len - 1, sizeof(p)));
    struct lookup l;
    int e = path_lookup(NULL, p, LOOKUP_FOLLOW, &l);
    if (e) {
        *err = e;
        return NULL;
    }
    if (!l.d->inode) {
        *err = -ENOENT;
        dput(l.d);
        return NULL;
    }
    e = vfs_unveil_ok(l.d, 2) ? inode_permission(l.d->inode, 2) : -EACCES;
    struct sock *hit = NULL;
    if (e) *err = e;
    else list_for_each(s, &usocks, ulink) if (s->bound == l.d->inode) {
            hit = s;
            break;
        }
    dput(l.d);
    return hit;
}

static int unix_bind(struct sock *s, const struct sockaddr_un *a, u32 len) {
    if (s->namelen || s->binding) return -EINVAL;
    if (len <= 2) {  // autobind: a unique abstract name
        static u32 n;
        s->name.sun_family = AF_UNIX;
        s->name.sun_path[0] = 0;
        snprintf(s->name.sun_path + 1, 10, "%05x", ++n);
        s->namelen = 2 + 6;
        list_add(&usocks, &s->ulink);
        return 0;
    }
    if (a->sun_path[0]) {
        char p[109];
        strlcpy(p, a->sun_path, MIN((size_t)len - 1, sizeof(p)));
        struct lookup l;
        int e = path_lookup(NULL, p, LOOKUP_PARENT, &l);
        struct dentry *d = NULL;
        if (e) return e;
        s->binding = true;  // that takes a while: no second name meanwhile
        e = vfs_create(&l, S_IFSOCK | (0777 & ~current->proc->fs->umask), 0, NULL, &d);
        s->binding = false;
        dput(l.d);
        if (e) return e == -EEXIST ? -EADDRINUSE : e;
        s->bound = iget(d->inode);
        dput(d);
    } else {
        int e;
        if (unix_find(a, len, &e)) return -EADDRINUSE;
    }
    s->name = *a;
    s->namelen = len;
    list_add(&usocks, &s->ulink);
    return 0;
}

static void pair_up(struct sock *a, struct sock *b) {
    a->peer = b;
    b->peer = a;
    a->refs++;
    b->refs++;
    a->connected = b->connected = true;
    a->peercred = b->cred;
    b->peercred = a->cred;
}

static bool u_roomy(struct sock *l) { return l->naccept <= l->backlog || !l->listening || l->closed; }

static int unix_connect(struct sock *s, const struct sockaddr_un *a, u32 len, struct msg *m) {
    int e;
    if (s->type == SOCK_DGRAM) {
        if (a->sun_family == 0) {
            sock_put(s->peer);
            s->peer = NULL;
            return 0;
        }
        struct sock *t = unix_find(a, len, &e);
        if (!t) return e;
        if (t->type != s->type) return -EPROTOTYPE;
        t->refs++;
        sock_put(s->peer);
        s->peer = t;
        s->peername = *a;
        s->peernamelen = len;
        s->connected = true;
        return 0;
    }
    if (s->listening) return -EINVAL;
    if (s->connected) return -EISCONN;
    struct sock *l = unix_find(a, len, &e);
    if (!l) return e;
    if (l->type != s->type) return -EPROTOTYPE;
    if (!l->listening) return -ECONNREFUSED;
    l->refs++;
    e = sock_wait(l, u_roomy, m);
    if (!e && (!l->listening || l->closed)) e = -ECONNREFUSED;
    if (!e && (s->connected || s->listening)) e = s->connected ? -EISCONN : -EINVAL;  // by another thread meanwhile
    struct sock *c = e ? NULL : sock_new(AF_UNIX, s->type, 0);
    if (!e && !c) e = -ENOMEM;
    if (!e) {
        c->cred = l->cred;
        c->name = l->name;
        c->namelen = l->namelen;
        c->peername = s->name;
        c->peernamelen = s->namelen;
        s->peername = l->name;
        s->peernamelen = l->namelen;
        pair_up(s, c);
        list_add_tail(&l->acceptq, &c->accept_link);
        l->naccept++;
        wake_all(&l->wq);
    }
    sock_put(l);
    return e;
}

static struct sock *unix_of(struct file *f) {
    struct sock *s = f->ops == &sock_ops ? f->priv : NULL;
    return s && s->family == AF_UNIX ? s : NULL;
}

static int take_fds(struct msg *m, struct skb *b) {  // SCM_RIGHTS: descriptors travel as open files
    size_t at = 0;
    while (at + sizeof(struct cmsghdr) <= m->controllen) {
        struct cmsghdr h;
        if (copy_from_user(&h, (u8 *)m->control + at, sizeof(h))) return -EFAULT;
        if (h.cmsg_len < sizeof(h) || h.cmsg_len > m->controllen - at) return -EINVAL;
        if (h.cmsg_level == SOL_SOCKET && h.cmsg_type == SCM_RIGHTS) {
            int n = (h.cmsg_len - sizeof(h)) / 4, fd;
            if (n > 253 || b->fds) return -EINVAL;
            if (!(b->fds = kzalloc((n + 1) * sizeof(void *)))) return -ENOMEM;
            for (int i = 0; i < n; i++) {
                if (get_user(fd, (int *)((u8 *)m->control + at + sizeof(h)) + i)) return -EFAULT;
                if (!(b->fds[b->nfds] = fd_get_any(fd))) return -EBADF;
                if (unix_of(b->fds[b->nfds++])) b->nsocks++, travelling++;
            }
        }
        at += (h.cmsg_len + 7) & ~7UL;
    }
    return 0;
}

static void give_fds(struct msg *m, struct skb *b, int *out_flags) {
    size_t room = m->controllen;
    int n = 0;
    u8 *c = m->control;
    m->controllen = 0;
    if (!b->nfds) return;
    if (room >= sizeof(struct cmsghdr) + 4) {
        int max = MIN((size_t)b->nfds, (room - sizeof(struct cmsghdr)) / 4);
        for (; n < max; n++) {
            int fd = fd_alloc(file_get(b->fds[n]), m->flags & MSG_CMSG_CLOEXEC, 0);
            if (fd < 0) {
                file_put(b->fds[n]);
                break;
            }
            put_user(fd, (int *)(c + sizeof(struct cmsghdr)) + n);
        }
        struct cmsghdr h = { sizeof(h) + n * 4, SOL_SOCKET, SCM_RIGHTS };
        copy_to_user(c, &h, sizeof(h));
        m->controllen = MIN(room, (size_t)((h.cmsg_len + 7) & ~7UL));
    }
    if (n < b->nfds) *out_flags |= MSG_CTRUNC;
    for (int i = 0; i < b->nfds; i++) file_put(b->fds[i]);
    travelling -= b->nsocks;
    b->nfds = b->nsocks = 0;
}

// ---- sockets that hold each other ---------------------------------------------------------------
static void passengers(struct sock *s, void (*fn)(struct sock *)) {  // the sockets in its queues
    struct skb *b;
    struct sock *c;
    list_for_each(b, &s->rx, link) for (int i = 0; i < b->nfds; i++) if (unix_of(b->fds[i])) fn(unix_of(b->fds[i]));
    list_for_each(c, &s->acceptq, accept_link) passengers(c, fn);  // these have no queue of that kind themselves
}

static struct sock *to_visit;
static void discount(struct sock *s) { s->held--; }

static void reach(struct sock *s) {
    if (s->reached) return;
    s->reached = true;
    s->queue = to_visit;
    to_visit = s;
}

static void empty_into(struct list *to, struct sock *s) {
    struct skb *b, *n;
    list_for_each_safe(b, n, &s->rx, link) {
        list_del(&b->link);
        s->rx_bytes -= b->len;
        list_add_tail(to, &b->link);
    }
}

// A socket can be sent through itself, or two of them through each other. When their programs have closed them, only
// their own queues hold them, for ever. This finds those that cannot be reached from outside any more and empties them.
void unix_collect(void) {
    struct sock *s, *c;
    struct skb *b, *n;
    struct list waste;
    if (!travelling) return;
    list_for_each(s, &open_socks, olink) {
        s->held = s->file->refs;
        s->reached = false;
    }
    list_for_each(s, &open_socks, olink) passengers(s, discount);
    list_for_each(s, &open_socks, olink) if (s->held > 0) reach(s);
    while ((s = to_visit)) {
        to_visit = s->queue;
        passengers(s, reach);
    }
    list_init(&waste);
    list_for_each(s, &open_socks, olink) if (!s->reached) {
        empty_into(&waste, s);
        list_for_each(c, &s->acceptq, accept_link) empty_into(&waste, c);
    }
    list_for_each_safe(b, n, &waste, link) {
        list_del(&b->link);
        skb_free(b);
    }
}

static long unix_send(struct sock *s, struct msg *m) {
    static int enough = 512;
    if (m->controllen && travelling > enough) {
        unix_collect();
        enough = 512 + 2 * travelling;
    }
    struct sock *to = s->peer;
    long done = 0, e = 0;
    if (s->type == SOCK_DGRAM) {
        if (m->name) {
            struct sockaddr_un a;
            u32 l = MIN(m->namelen, (u32)sizeof(a));
            int err;
            memset(&a, 0, sizeof(a));
            if (copy_from_user(&a, m->name, l)) return -EFAULT;
            if (!(to = unix_find(&a, l, &err))) return err;
        }
        if (!to) return -ENOTCONN;
        if ((e = d_barred(s, to))) return e;
    } else if (!s->connected) return -ENOTCONN;
    bool whole = s->type != SOCK_STREAM;
    if (whole && m->len > 1 * MB) return -EMSGSIZE;
    if (!whole && !m->len) return 0;
    if (m->controllen > 64 * KB) return -ENOBUFS;
    to->refs++;
    do {
        if (s->type != SOCK_DGRAM) {
            if ((e = sock_wait(s, u_writable, m))) break;
            if (u_gone(s)) {
                e = -EPIPE;
                break;
            }
        } else if (to->rx_bytes >= to->rx_max) {
            if (m->nonblock) {
                e = -EAGAIN;
                break;
            }
            e = wait_event_intr_deadline(to->wq, to->rx_bytes < to->rx_max || d_barred(s, to), m->deadline);
            if (e == -ETIMEDOUT) e = -EAGAIN;
            if (e || (e = d_barred(s, to))) break;
        }
        u32 n = whole ? m->len : MIN(m->len - done, (size_t)CHUNK), nl = s->type == SOCK_DGRAM ? s->namelen : 0;
        struct skb *b = skb_new(n + nl);
        if (!b) {
            e = -ENOBUFS;
            break;
        }
        b->len = n;
        b->namelen = nl;
        memcpy(b->buf + n, &s->name, nl);
        if ((e = iov_in(b->data, m, done, n)) || (!done && m->controllen && (e = take_fds(m, b)))) {
            skb_free(b);
            break;
        }
        // the copy may have taken a while
        if ((e = s->type == SOCK_DGRAM ? d_barred(s, to) : u_gone(s) ? -EPIPE : 0)) {
            skb_free(b);
            break;
        }
        b->cred = s->cred;
        list_add_tail(&to->rx, &b->link);
        to->rx_bytes += n;
        done += n;
        wake_all(&to->wq);
    } while (!whole && (size_t)done < m->len);
    sock_put(to);
    if (e == -EPIPE && !done && s->type != SOCK_DGRAM && !(m->flags & MSG_NOSIGNAL))
        send_signal_thread(current, SIGPIPE, NULL);
    return done ? done : e;
}

static long unix_recv(struct sock *s, struct msg *m) {
    bool dg = s->type == SOCK_DGRAM;
    long done = 0;
    u32 room = m->namelen;
    int of = 0;
    if (!dg && !s->connected) return -ENOTCONN;
    m->namelen = 0;
    size_t croom = m->controllen;
    m->controllen = 0;
    while ((size_t)done < m->len || !done) {
        if (list_empty(&s->rx)) {
            if (done && !(m->flags & MSG_WAITALL)) break;
            long e = recv_wait(s, dg ? u_dreadable : u_readable, m);
            if (e) return done ? done : e;
            if (list_empty(&s->rx)) break;  // end of file
        }
        struct skb *b = list_first(&s->rx, struct skb, link);
        if (done && b->nfds) break;  // descriptors start a new message
        u32 n = MIN((size_t)(b->len - b->off), m->len - done);
        if (iov_out(m, done, b->data + b->off, n)) return done ? done : -EFAULT;
        if (dg && m->name) {
            if (copy_to_user(m->name, b->buf + b->len, MIN(room, b->namelen))) return -EFAULT;
            m->namelen = b->namelen;
        }
        if (b->nfds && !(m->flags & MSG_PEEK)) {
            m->controllen = croom;
            give_fds(m, b, &of);
        }
        done += n;
        if (m->flags & MSG_PEEK) {
            if (s->type != SOCK_STREAM && b->len > n) of |= MSG_TRUNC;
            break;
        }
        b->off += n;
        bool whole = s->type != SOCK_STREAM;
        if (whole && b->off < b->len) of |= MSG_TRUNC;
        if (whole || b->off == b->len) {
            list_del(&b->link);
            s->rx_bytes -= b->len;
            skb_free(b);
            if (s->peer) wake_all(&s->peer->wq);
            if (dg) wake_all(&s->wq);
        }
        if (whole || !m->len) break;
    }
    m->flags = of;
    return done;
}

static u32 unix_poll(struct sock *s) {
    u32 r = 0;
    if (s->listening) return list_empty(&s->acceptq) ? 0 : POLLIN | POLLRDNORM;
    if (!list_empty(&s->rx) || s->rd_shut) r |= POLLIN | POLLRDNORM;
    if (s->type == SOCK_DGRAM) return r | POLLOUT | POLLWRNORM;
    if (!s->connected) return POLLOUT | POLLHUP;
    if (s->peer->closed || s->peer->wr_shut) r |= POLLIN | POLLRDNORM | POLLRDHUP;
    if (s->peer->closed) r |= POLLHUP;
    if (u_writable(s)) r |= POLLOUT | POLLWRNORM;
    return r;
}

static void unix_close(struct sock *s) {  // one side of a connection ends
    struct skb *b, *n;
    s->closed = s->rd_shut = s->wr_shut = true;
    list_for_each_safe(b, n, &s->rx, link) {  // drops queued descriptors now, not at the last reference
        list_del(&b->link);
        s->rx_bytes -= b->len;
        skb_free(b);
    }
    struct sock *p = s->peer;
    s->peer = NULL;
    if (p) wake_all(&p->wq);
    sock_put(p);
}

static void unix_release(struct sock *s) {
    list_del(&s->ulink);
    while (!list_empty(&s->acceptq)) {
        struct sock *c = list_first(&s->acceptq, struct sock, accept_link);
        list_del(&c->accept_link);
        unix_close(c);
        sock_put(c);
    }
    unix_close(s);
}

static long sock_recv(struct sock *s, struct msg *m) {
    mutex_lock(&s->turn);
    long r = s->family == AF_UNIX ? unix_recv(s, m) : inet_recvmsg(s, m);
    mutex_unlock(&s->turn);
    return r;
}

// ---- files --------------------------------------------------------------------------------------
static ssize_t do_rw(struct file *f, struct iovec *v, int n, bool wr) {
    struct sock *s = f->priv;
    struct msg m = { .iov = v, .niov = n, .nonblock = f->flags & O_NONBLOCK };
    for (int i = 0; i < n; i++) m.len += v[i].iov_len;
    u64 to = wr ? s->sndtimeo : s->rcvtimeo;
    m.deadline = to ? now_ns() + to : 0;
    if (s->listening) return -ENOTCONN;
    if (!wr) return m.len ? sock_recv(s, &m) : 0;
    return s->family == AF_UNIX ? unix_send(s, &m) : inet_sendmsg(s, &m);
}

ssize_t sock_writev(struct file *f, struct iovec *v, int n) { return do_rw(f, v, n, true); }
ssize_t sock_readv(struct file *f, struct iovec *v, int n) { return do_rw(f, v, n, false); }

static ssize_t s_read(struct file *f, void *buf, size_t n, s64 *pos) {
    struct iovec v = { buf, n };
    (void)pos;
    return do_rw(f, &v, 1, false);
}

static ssize_t s_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    struct iovec v = { (void *)buf, n };
    (void)pos;
    return do_rw(f, &v, 1, true);
}

static u32 s_poll(struct file *f, struct poll_table *pt) {
    struct sock *s = f->priv;
    poll_wait(&s->wq, pt);
    return s->family == AF_UNIX ? unix_poll(s) : inet_poll(s);
}

static long s_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct sock *s = f->priv;
    struct skb *b;
    int n = 0;
    if (cmd == 0x541B) {
        if (s->type == SOCK_STREAM) {
            list_for_each(b, &s->rx, link) n += b->len - b->off;
        } else if (!list_empty(&s->rx)) n = list_first(&s->rx, struct skb, link)->len;
        return put_user(n, (int *)arg);
    }
    return s->family == AF_INET ? inet_ioctl(s, cmd, arg) : -ENOTTY;
}

static void sock_close(struct sock *s) {
    s->closed = true;
    s->rd_shut = s->wr_shut = true;
    if (s->family == AF_UNIX) unix_release(s);
    else inet_release(s);
    s->listening = false;
    wake_all(&s->wq);
    sock_put(s);
}

static void s_release(struct file *f) {
    struct sock *s = f->priv;
    s->file = NULL;
    list_del(&s->olink);
    sock_close(s);
}

const struct file_ops sock_ops = {
    .read = s_read, .write = s_write, .poll = s_poll, .ioctl = s_ioctl, .release = s_release
};

struct file *sock_file(struct sock *s, int flags) {
    struct inode *i = tmpfs_new_file("", 0600);
    if (!i) return NULL;
    i->mode = S_IFSOCK | 0777;
    i->nlink = 0;
    struct file *f = file_new(&sock_ops, i, NULL, O_RDWR | (flags & SOCK_NONBLOCK ? O_NONBLOCK : 0), s);
    iput(i);
    if (f && s->family == AF_UNIX) {
        s->file = f;
        list_add(&open_socks, &s->olink);
    }
    return f;
}

static struct file *sget(int fd, struct sock **s, long *e) {
    struct file *f = fd_get(fd);
    if (!f) {
        *e = -EBADF;
        return NULL;
    }
    if (f->ops != &sock_ops) {
        file_put(f);
        *e = -ENOTSOCK;
        return NULL;
    }
    *s = f->priv;
    return f;
}

#define WITH_SOCK(fd)                  \
    struct sock *s;                    \
    long e = 0;                        \
    struct file *f = sget(fd, &s, &e); \
    if (!f) return e;
#define DONE(v)      \
    do {             \
        e = (v);     \
        file_put(f); \
        return e;    \
    } while (0)

static long install(struct sock *s, int flags) {
    struct file *f = sock_file(s, flags);
    if (!f) {
        sock_close(s);  // somebody may be connected to it already
        return -ENOMEM;
    }
    int fd = fd_alloc(f, flags & SOCK_CLOEXEC, 0);
    if (fd < 0) file_put(f);
    return fd;
}

// ---- system calls -------------------------------------------------------------------------------
SYS(sys_socket) {
    int type = a1 & 0xf;
    if (a0 == AF_UNIX) {
        if (!pledged(PL_UNIX)) return -EPERM;
        if (type != SOCK_STREAM && type != SOCK_DGRAM && type != SOCK_SEQPACKET) return -EPROTONOSUPPORT;
    } else if (a0 == AF_INET) {
        if (!pledged(PL_INET)) return -EPERM;
        if (type != SOCK_STREAM && type != SOCK_DGRAM) return type == 3 ? -EPERM : -ESOCKTNOSUPPORT;
        if (a2 && a2 != (type == SOCK_STREAM ? 6 : 17)) return -EPROTONOSUPPORT;
    } else return -EAFNOSUPPORT;
    struct sock *s = sock_new(a0, type, a2);
    return s ? install(s, a1) : -ENOMEM;
}

SYS(sys_socketpair) {
    int type = a1 & 0xf, fd[2];
    if (a0 != AF_UNIX) return -EOPNOTSUPP;
    if (type != SOCK_STREAM && type != SOCK_DGRAM && type != SOCK_SEQPACKET) return -EPROTONOSUPPORT;
    struct sock *a = sock_new(AF_UNIX, type, 0), *b = sock_new(AF_UNIX, type, 0);
    if (!a || !b) {
        sock_put(a);
        sock_put(b);
        return -ENOMEM;
    }
    pair_up(a, b);
    if ((fd[0] = install(a, a1)) < 0) {
        sock_close(b);
        return fd[0];
    }
    if ((fd[1] = install(b, a1)) < 0) {
        fd_close(fd[0]);
        return fd[1];
    }
    if (!copy_to_user((void *)a3, fd, 8)) return 0;
    fd_close(fd[0]);
    fd_close(fd[1]);
    return -EFAULT;
}

static int get_addr(u64 uaddr, u64 len, void *k, size_t cap) {
    memset(k, 0, cap);
    return len < 2 || len > cap ? -EINVAL : copy_from_user(k, (void *)uaddr, len);
}

static int put_addr(u64 uaddr, u64 ulen, const void *k, u32 len) {
    int cap;
    if (!uaddr) return 0;
    if (get_user(cap, (int *)ulen)) return -EFAULT;
    if (cap < 0) return -EINVAL;
    if (copy_to_user((void *)uaddr, k, MIN((u32)cap, len))) return -EFAULT;
    return put_user((int)len, (int *)ulen);
}

static int name_of(struct sock *s, bool peer, void *k) {
    if (s->family == AF_INET) {
        inet_name(s, k, peer);
        return sizeof(struct sockaddr_in);
    }
    struct sockaddr_un *u = k;
    *u = peer ? s->peername : s->name;
    u->sun_family = AF_UNIX;
    return MAX(peer ? s->peernamelen : s->namelen, 2u);
}

SYS(sys_bind) {
    WITH_SOCK(a0) struct sockaddr_un a;
    if ((e = get_addr(a1, a2, &a, sizeof(a)))) DONE(e);
    if (a.sun_family != s->family) DONE(-EINVAL);
    DONE(s->family == AF_UNIX ? unix_bind(s, &a, a2) : inet_bind(s, (void *)&a));
}

SYS(sys_connect) {
    WITH_SOCK(a0)
    struct sockaddr_un a;
    struct msg m = { .nonblock = f->flags & O_NONBLOCK, .deadline = s->sndtimeo ? now_ns() + s->sndtimeo : 0 };
    if ((e = get_addr(a1, a2, &a, sizeof(a)))) DONE(e);
    DONE(s->family == AF_UNIX ? unix_connect(s, &a, a2, &m) : inet_connect(s, (void *)&a, &m));
}

SYS(sys_listen) {
    WITH_SOCK(a0)
    if (s->type == SOCK_DGRAM) DONE(-EOPNOTSUPP);
    if (s->family == AF_UNIX && !s->namelen) DONE(-EINVAL);
    if (s->connected) DONE(-EINVAL);
    s->backlog = MAX(1, MIN((int)a1, 128));
    if (s->family == AF_INET && (e = inet_listen(s))) DONE(e);
    s->listening = true;
    DONE(0);
}

static long do_accept(int fd, u64 addr, u64 len, int flags) {
    WITH_SOCK(fd)
    struct msg m = { .nonblock = f->flags & O_NONBLOCK, .deadline = s->rcvtimeo ? now_ns() + s->rcvtimeo : 0 };
    do {  // several threads may wait here, and all of them wake up
        if (!s->listening) DONE(-EINVAL);
        if ((e = sock_wait(s, u_acceptable, &m))) DONE(e);
    } while (list_empty(&s->acceptq));
    struct sock *c = list_first(&s->acceptq, struct sock, accept_link);
    list_del(&c->accept_link);
    s->naccept--;
    wake_all(&s->wq);
    if (addr) {
        struct sockaddr_un a;
        int l = name_of(c, true, &a);
        put_addr(addr, len, &a, l);
    }
    DONE(install(c, flags));
}

SYS(sys_accept) { return do_accept(a0, a1, a2, 0); }
SYS(sys_accept4) { return do_accept(a0, a1, a2, a3); }

SYS(sys_getsockname) {
    WITH_SOCK(a0) struct sockaddr_un a;
    int l = name_of(s, false, &a);
    DONE(put_addr(a1, a2, &a, l));
}

SYS(sys_getpeername) {
    WITH_SOCK(a0) struct sockaddr_un a;
    if (!s->connected) DONE(-ENOTCONN);
    int l = name_of(s, true, &a);
    DONE(put_addr(a1, a2, &a, l));
}

SYS(sys_shutdown) {
    WITH_SOCK(a0)
    if (a1 > 2) DONE(-EINVAL);
    if (!s->connected) DONE(-ENOTCONN);
    if (a1 != 1) s->rd_shut = true;
    if (s->family == AF_INET) e = inet_shutdown(s, a1);
    if (a1 != 0) s->wr_shut = true;
    wake_all(&s->wq);
    if (s->peer) wake_all(&s->peer->wq);
    DONE(e);
}

static long do_send(struct sock *s, struct file *f, struct msg *m) {
    m->nonblock = (f->flags & O_NONBLOCK) || (m->flags & MSG_DONTWAIT);
    m->deadline = s->sndtimeo ? now_ns() + s->sndtimeo : 0;
    return s->family == AF_UNIX ? unix_send(s, m) : inet_sendmsg(s, m);
}

static long do_recv(struct sock *s, struct file *f, struct msg *m) {
    m->nonblock = (f->flags & O_NONBLOCK) || (m->flags & MSG_DONTWAIT);
    m->deadline = s->rcvtimeo ? now_ns() + s->rcvtimeo : 0;
    if (s->listening) return -ENOTCONN;
    return sock_recv(s, m);
}

SYS(sys_sendto) {
    WITH_SOCK(a0)
    struct iovec v = { (void *)a1, a2 };
    struct msg m = { .iov = &v, .niov = 1, .len = a2, .flags = a3, .name = (void *)a4, .namelen = a5 };
    DONE(do_send(s, f, &m));
}

SYS(sys_recvfrom) {
    WITH_SOCK(a0)
    struct iovec v = { (void *)a1, a2 };
    int cap = 0;
    struct msg m = { .iov = &v, .niov = 1, .len = a2, .flags = a3, .name = (void *)a4 };
    if (a4 && get_user(cap, (int *)a5)) DONE(-EFAULT);
    m.namelen = MAX(cap, 0);
    e = do_recv(s, f, &m);
    if (e >= 0 && a4) put_user((int)m.namelen, (int *)a5);
    DONE(e);
}

static long msg_call(struct sock *s, struct file *f, struct msghdr *um, int flags, bool send) {
    struct msghdr h;
    struct iovec *v;
    size_t total;
    long e;
    if (copy_from_user(&h, um, sizeof(h))) return -EFAULT;
    if ((e = get_iovec((u64)h.msg_iov, h.msg_iovlen, &v, &total))) return e;
    struct msg m = { .iov = v,
        .niov = h.msg_iovlen,
        .len = total,
        .name = h.msg_name,
        .namelen = h.msg_name ? h.msg_namelen : 0,
        .control = h.msg_control,
        .controllen = h.msg_control ? h.msg_controllen : 0,
        .flags = flags };
    e = send ? do_send(s, f, &m) : do_recv(s, f, &m);
    kfree(v);
    if (!send && e >= 0) {
        h.msg_namelen = m.namelen;
        h.msg_controllen = m.controllen;
        h.msg_flags = m.flags;
        if (copy_to_user(um, &h, sizeof(h))) return -EFAULT;
    }
    return e;
}

SYS(sys_sendmsg) { WITH_SOCK(a0) DONE(msg_call(s, f, (void *)a1, a2, true)); }
SYS(sys_recvmsg) { WITH_SOCK(a0) DONE(msg_call(s, f, (void *)a1, a2, false)); }

static long mmsg(int fd, struct mmsghdr *v, u32 n, int flags, bool send) {
    WITH_SOCK(fd)
    u32 i = 0;
    for (; i < n; i++) {
        e = msg_call(s, f, &v[i].msg_hdr, flags | (i && !send ? MSG_DONTWAIT : 0), send);
        if (e < 0) break;
        if (put_user((u32)e, &v[i].msg_len)) {
            e = -EFAULT;
            break;
        }
    }
    DONE(i ? (long)i : e);
}

SYS(sys_sendmmsg) { return mmsg(a0, (void *)a1, a2, a3, true); }
SYS(sys_recvmmsg) { return mmsg(a0, (void *)a1, a2, a3, false); }

SYS(sys_setsockopt) {
    WITH_SOCK(a0)
    int v = 0;
    s64 tv[2];
    if (a4 >= 4 && get_user(v, (int *)a3)) DONE(-EFAULT);
    if (a1 == SOL_SOCKET) switch (a2) {
        case 2:
        case 15: s->reuse = v; break;
        case 6: s->broadcast = v; break;
        case 8:
        case 33: s->rx_max = MAX(4096, MIN(v * 2, 4 * (int)MB)); break;
        case 9: s->keepalive = v; break;
        case 20:
        case 21:
            if (a4 < 16 || copy_from_user(tv, (void *)a3, 16)) DONE(-EINVAL);
            *(a2 == 20 ? &s->rcvtimeo : &s->sndtimeo) = tv[0] * NSEC_PER_SEC + tv[1] * 1000;
            break;
        case 7:
        case 32:
        case 13:
        case 16:
        case 5:
        case 12:
        case 10:
        case 29: break;
        default: DONE(-ENOPROTOOPT);
        }
    else if (a1 == 6 && s->family == AF_INET) {
        if (a2 == 1) s->nodelay = v;
    }  // the others are tuning hints
    else if (a1 != 0)
        DONE(-ENOPROTOOPT);
    DONE(0);
}

SYS(sys_getsockopt) {
    WITH_SOCK(a0)
    int v = 0, len;
    struct ucred c;
    s64 tv[2] = { 0 };
    void *p = &v;
    int n = 4;
    if (get_user(len, (int *)a4)) DONE(-EFAULT);
    if (a1 == SOL_SOCKET) switch (a2) {
        case 2: v = s->reuse; break;
        case 3: v = s->type; break;
        case 4:
            v = -s->err;
            s->err = 0;
            break;
        case 6: v = s->broadcast; break;
        case 7:
        case 8: v = s->rx_max; break;
        case 9: v = s->keepalive; break;
        case 17:
            c = s->peercred;
            p = &c;
            n = sizeof(c);
            if (s->family != AF_UNIX) DONE(-ENOPROTOOPT);
            break;
        case 20:
        case 21: {
            u64 t = a2 == 20 ? s->rcvtimeo : s->sndtimeo;
            tv[0] = t / NSEC_PER_SEC;
            tv[1] = t % NSEC_PER_SEC / 1000;
            p = tv;
            n = 16;
            break;
        }
        case 30: v = s->listening; break;
        case 38: v = s->family == AF_INET ? (s->type == SOCK_STREAM ? 6 : 17) : 0; break;
        case 39: v = s->family; break;
        case 5:
        case 10:
        case 13:
        case 15:
        case 16: break;
        default: DONE(-ENOPROTOOPT);
        }
    else if (a1 == 6) v = a2 == 1 ? s->nodelay : a2 == 2 ? 1460 : 0;
    else if (a1 != 0) DONE(-ENOPROTOOPT);
    n = MIN(n, MAX(len, 0));
    if (copy_to_user((void *)a3, p, n) || put_user(n, (int *)a4)) DONE(-EFAULT);
    DONE(0);
}
