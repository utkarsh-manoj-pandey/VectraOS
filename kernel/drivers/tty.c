// SPDX-License-Identifier: GPL-3.0-or-later
// Terminals: pseudo-terminal pairs with a POSIX line discipline, plus the serial system console.
#include "drivers.h"
#include "fs.h"

#define ICRNL   0x100
#define INLCR   0x40
#define IGNCR   0x80
#define IXON    0x400
#define OPOST   1
#define ONLCR   4
#define ISIG    1
#define ICANON  2
#define ECHO    8
#define ECHOE   0x10
#define ECHOK   0x20
#define ECHONL  0x40
#define TOSTOP  0x100
#define ECHOCTL 0x200
#define IEXTEN  0x8000

enum {
    VINTR,
    VQUIT,
    VERASE,
    VKILL,
    VEOF,
    VTIME,
    VMIN,
    VSWTC,
    VSTART,
    VSTOP,
    VSUSP,
    VEOL,
    VREPRINT,
    VDISCARD,
    VWERASE,
    VLNEXT
};

#define EOF_MARK 256
#define INSZ     4096
#define OUTSZ    (64 * KB)

struct tty {
    int index, refs, slaves;
    bool master, console, hup, stopped;
    struct termios tio;
    struct winsize ws;
    int pgrp, sid;
    // input ready for the reader; EOF_MARK ends a read with no data
    u16 *in;
    u32 ih, il;
    int lines;  // complete lines (or EOFs) buffered in canonical mode
    // line being edited
    u16 line[1024];
    int ll;
    // output waiting for the master side
    u8 *out;
    u32 oh, ol;
    struct waitq rq, wq;  // rq: slave readers; wq: master readers and blocked writers
    struct mutex turn;    // master readers
};

static struct tty *ttys[256];
static struct tty *console_tty;
static const struct file_ops slave_ops, master_ops;

static struct tty *tty_new(void) {
    struct tty *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->in = kmalloc(INSZ * 2);
    t->out = kmalloc(OUTSZ);
    mutex_init(&t->turn);
    if (!t->in || !t->out) {
        kfree(t->in);
        kfree(t->out);
        kfree(t);
        return NULL;
    }
    t->refs = 1;
    t->tio = (struct termios){ .c_iflag = ICRNL | IXON,
        .c_oflag = OPOST | ONLCR,
        .c_cflag = 0xBF,
        .c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOCTL | IEXTEN | 0x800,
        .c_cc = { 3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22 } };
    t->ws = (struct winsize){ 25, 80, 0, 0 };
    waitq_init(&t->rq);
    waitq_init(&t->wq);
    return t;
}

static void tty_put(struct tty *t) {
    if (--t->refs) return;
    struct proc *p;
    list_for_each(p, &all_procs, all_link) if (p->ctty == t) p->ctty = NULL;
    kfree(t->in);
    kfree(t->out);
    kfree(t);
}

// ---- output path --------------------------------------------------------------------------------
static bool out_byte(struct tty *t, u8 c) {
    if (t->console) {
        serial_write((char *)&c, 1);
        return true;
    }
    if (t->ol >= OUTSZ) return false;
    t->out[(t->oh + t->ol++) % OUTSZ] = c;
    return true;
}

static void out_cooked(struct tty *t, u8 c) {
    if (c == '\n' && (t->tio.c_oflag & (OPOST | ONLCR)) == (OPOST | ONLCR)) out_byte(t, '\r');
    out_byte(t, c);
}

static void echo(struct tty *t, int c) {
    if (!(t->tio.c_lflag & ECHO)) {
        if (c == '\n' && (t->tio.c_lflag & (ECHONL | ICANON)) == (ECHONL | ICANON)) out_cooked(t, '\n');
        return;
    }
    if (c < 32 && c != '\n' && c != '\t' && (t->tio.c_lflag & ECHOCTL)) {
        out_byte(t, '^');
        out_byte(t, c + 64);
    } else out_cooked(t, c);
}

// ---- input path ---------------------------------------------------------------------------------
static void in_push(struct tty *t, u16 c) {
    if (t->il < INSZ) t->in[(t->ih + t->il++) % INSZ] = c;
}

static void erase_one(struct tty *t) {
    if (!t->ll) return;
    int c;
    // whole UTF-8 sequence
    do c = t->line[--t->ll];
    while (t->ll && (c & 0xC0) == 0x80);
    if ((t->tio.c_lflag & (ECHO | ECHOE)) == (ECHO | ECHOE)) {
        int w = c < 32 && c != '\t' ? 2 : 1;
        while (w--) {
            out_byte(t, '\b');
            out_byte(t, ' ');
            out_byte(t, '\b');
        }
    }
}

static void line_commit(struct tty *t) {
    for (int i = 0; i < t->ll; i++) in_push(t, t->line[i]);
    t->ll = 0;
    t->lines++;
}

static void tty_input(struct tty *t, u8 c) {
    struct termios *o = &t->tio;
    if (c == '\r') {
        if (o->c_iflag & IGNCR) return;
        if (o->c_iflag & ICRNL) c = '\n';
    } else if (c == '\n' && (o->c_iflag & INLCR)) c = '\r';
    if (o->c_lflag & ISIG) {
        int sig = c && c == o->c_cc[VINTR] ? SIGINT
            : c && c == o->c_cc[VQUIT]     ? SIGQUIT
            : c && c == o->c_cc[VSUSP]     ? SIGTSTP
                                           : 0;
        if (sig) {
            echo(t, c);
            t->ll = 0;
            t->il = 0;
            t->lines = 0;
            if (t->pgrp > 0) send_signal_pgrp(t->pgrp, sig, NULL);
            return;
        }
    }
    if (o->c_iflag & IXON) {
        if (c == o->c_cc[VSTOP]) {
            t->stopped = true;
            return;
        }
        if (c == o->c_cc[VSTART]) {
            t->stopped = false;
            wake_all(&t->wq);
            return;
        }
    }
    if (!(o->c_lflag & ICANON)) {
        in_push(t, c);
        echo(t, c);
        return;
    }
    if (c == o->c_cc[VERASE] || c == '\b') {
        erase_one(t);
        return;
    }
    if (c && c == o->c_cc[VKILL]) {
        while (t->ll) erase_one(t);
        return;
    }
    if (c && c == o->c_cc[VWERASE]) {
        while (t->ll && t->line[t->ll - 1] == ' ') erase_one(t);
        while (t->ll && t->line[t->ll - 1] != ' ') erase_one(t);
        return;
    }
    if (c && c == o->c_cc[VEOF]) {
        if (t->ll) line_commit(t);
        else {
            in_push(t, EOF_MARK);
            t->lines++;
        }
        return;
    }
    if (t->ll < (int)ARRAY_LEN(t->line) - 1 || c == '\n') t->line[t->ll++] = c;
    echo(t, c);
    if (c == '\n' || (c && c == o->c_cc[VEOL])) line_commit(t);
}

// ---- slave side (what programs see) -------------------------------------------------------------
static long job_check(struct tty *t, int sig) {
    struct proc *p = current->proc;
    if (p->ctty != t || t->pgrp <= 0 || p->pgid == t->pgrp) return 0;
    if ((current->sigmask & SIGBIT(sig)) || p->sig->act[sig].handler == SIG_IGN) return sig == SIGTTIN ? -EIO : 0;
    send_signal_pgrp(p->pgid, sig, NULL);
    return -ERESTARTSYS;
}

static bool readable(struct tty *t) { return t->hup || ((t->tio.c_lflag & ICANON) ? t->lines > 0 : t->il > 0); }

static ssize_t slave_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct tty *t = f->priv;
    long e = job_check(t, SIGTTIN);
    if (e) return e;
    if (!n) return 0;
    if (!readable(t)) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        bool canon = t->tio.c_lflag & ICANON;
        if (!canon && !t->tio.c_cc[VMIN]) {
            if (!t->tio.c_cc[VTIME]) return 0;
            e = wait_event_intr_deadline(t->rq, readable(t), now_ns() + t->tio.c_cc[VTIME] * 100 * NSEC_PER_MSEC);
            if (e == -ETIMEDOUT) return 0;
        } else {
            e = wait_event_intr(t->rq, readable(t));
        }
        if (e) return e;
    }
    if (!t->il) return 0;  // hung up
    u8 tmp[256];
    size_t done = 0;
    bool canon = t->tio.c_lflag & ICANON, end = false;
    while (done < n && t->il && !end) {
        size_t k = 0;
        while (k < sizeof(tmp) && done + k < n && t->il) {
            u16 c = t->in[t->ih];
            t->ih = (t->ih + 1) % INSZ;
            t->il--;
            if (c == EOF_MARK) {
                if (t->lines) t->lines--;
                end = true;
                break;
            }
            tmp[k++] = c;
            if (canon && (c == '\n' || (c && c == t->tio.c_cc[VEOL]))) {
                if (t->lines) t->lines--;
                end = true;
                break;
            }
        }
        if (k && copy_to_user((u8 *)buf + done, tmp, k)) return done ? (ssize_t)done : -EFAULT;
        done += k;
    }
    wake_all(&t->wq);
    return done;
}

static ssize_t slave_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct tty *t = f->priv;
    size_t done = 0;
    if (t->tio.c_lflag & TOSTOP) {
        long e = job_check(t, SIGTTOU);
        if (e) return e;
    }
    u8 tmp[512];
    while (done < n) {
        if (t->hup) return done ? (ssize_t)done : -EIO;
        size_t c = MIN(n - done, sizeof(tmp));
        if (!t->console && (t->stopped || OUTSZ - t->ol < 2 * c)) {
            if (f->flags & O_NONBLOCK) return done ? (ssize_t)done : -EAGAIN;
            long e = wait_event_intr(t->wq, t->hup || (!t->stopped && OUTSZ - t->ol >= 2 * c));
            if (e) return done ? (ssize_t)done : e;
            continue;
        }
        if (copy_from_user(tmp, (const u8 *)buf + done, c)) return done ? (ssize_t)done : -EFAULT;
        for (size_t i = 0; i < c; i++) out_cooked(t, tmp[i]);
        done += c;
        wake_all(&t->wq);
    }
    return done;
}

static u32 slave_poll(struct file *f, struct poll_table *pt) {
    struct tty *t = f->priv;
    poll_wait(&t->rq, pt);
    poll_wait(&t->wq, pt);
    return (readable(t) ? POLLIN | POLLRDNORM : 0) | (t->hup ? POLLHUP : 0) |
        (OUTSZ - t->ol > 1024 && !t->stopped ? POLLOUT | POLLWRNORM : 0);
}

static long tty_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct tty *t = f->priv;
    struct proc *p = current->proc;
    void *u = (void *)arg;
    int v;
    switch (cmd) {
    case 0x5401: return copy_to_user(u, &t->tio, sizeof(t->tio));  // TCGETS
    case 0x5402:
    case 0x5403:
    case 0x5404: {  // TCSETS, W, F
        struct termios n;
        if (copy_from_user(&n, u, sizeof(n))) return -EFAULT;
        if (cmd == 0x5404) {
            t->il = 0;
            t->ll = 0;
            t->lines = 0;
        }
        bool was = t->tio.c_lflag & ICANON;
        t->tio = n;
        if (was && !(n.c_lflag & ICANON)) {
            for (int i = 0; i < t->ll; i++) in_push(t, t->line[i]);
            t->ll = 0;
        }
        if (!was && (n.c_lflag & ICANON)) t->lines = t->il ? 1 : 0;
        wake_all(&t->rq);
        return 0;
    }
    case 0x5409:
    case 0x540A:
    case 0x5425: return 0;  // TCSBRK, TCXONC, TCSBRKP
    case 0x540B:
        if (arg != 1) {
            t->il = 0;
            t->ll = 0;
            t->lines = 0;
        }
        if (arg != 0) t->ol = 0;
        return 0;
    case 0x540E:  // TIOCSCTTY
        if (p->sid != p->pid) return -EPERM;
        t->sid = p->sid;
        t->pgrp = p->pgid;
        p->ctty = t;
        return 0;
    // TIOCNOTTY
    case 0x5422: p->ctty = NULL; return 0;
    case 0x540F: return t->pgrp > 0 ? put_user(t->pgrp, (int *)u) : put_user(0, (int *)u);  // TIOCGPGRP
    case 0x5410:                                                                            // TIOCSPGRP
        if (get_user(v, (int *)u)) return -EFAULT;
        if (p->ctty != t) return -ENOTTY;
        {
            long e = job_check(t, SIGTTOU);
            if (e) return e;
        }
        t->pgrp = v;
        return 0;
    case 0x5429: return put_user(t->sid, (int *)u);              // TIOCGSID
    case 0x5413: return copy_to_user(u, &t->ws, sizeof(t->ws));  // TIOCGWINSZ
    case 0x5414: {                                               // TIOCSWINSZ
        struct winsize w;
        if (copy_from_user(&w, u, sizeof(w))) return -EFAULT;
        bool ch = w.ws_row != t->ws.ws_row || w.ws_col != t->ws.ws_col;
        t->ws = w;
        if (ch && t->pgrp > 0) send_signal_pgrp(t->pgrp, SIGWINCH, NULL);
        return 0;
    }
    case 0x5411: return put_user((int)t->ol, (int *)u);                                    // TIOCOUTQ
    case 0x541B: return put_user((int)(f->ops == &master_ops ? t->ol : t->il), (int *)u);  // FIONREAD
    case 0x80045430: return t->console ? -ENOTTY : put_user(t->index, (int *)u);           // TIOCGPTN
    case 0x40045431: return 0;                                                             // TIOCSPTLCK
    case 0x5441: {                                                                         // TIOCGPTPEER
        if (f->ops != &master_ops) return -ENOTTY;
        char nm[32];
        snprintf(nm, sizeof(nm), "/dev/pts/%d", t->index);
        struct file *s = file_open(NULL, nm, arg & (O_ACCMODE | O_NONBLOCK | O_NOCTTY), 0);
        if (IS_ERR(s)) return PTR_ERR(s);
        int fd = fd_alloc(s, arg & O_CLOEXEC, 0);
        if (fd < 0) file_put(s);
        return fd;
    }
    }
    return -ENOTTY;
}

static void slave_release(struct file *f) {
    struct tty *t = f->priv;
    if (--t->slaves == 0) wake_all(&t->wq);
    tty_put(t);
}

static const struct file_ops slave_ops = {
    .read = slave_read, .write = slave_write, .poll = slave_poll, .ioctl = tty_ioctl, .release = slave_release
};

static int slave_attach(struct tty *t, struct file *f, bool noctty) {
    struct proc *p = current->proc;
    f->priv = t;
    f->ops = &slave_ops;
    t->refs++;
    t->slaves++;
    if (p && !noctty && p->sid == p->pid && !p->ctty && !t->sid) {
        p->ctty = t;
        t->sid = p->sid;
        t->pgrp = p->pgid;
    }
    return 0;
}

// ---- master side (the terminal emulator) --------------------------------------------------------
static ssize_t master_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct tty *t = f->priv;
    for (;;) {
        mutex_lock(&t->turn);
        if (t->ol) break;
        mutex_unlock(&t->turn);
        if (t->slaves == 0 && t->hup) return -EIO;
        if (f->flags & O_NONBLOCK) return t->slaves || !t->sid ? -EAGAIN : -EIO;
        long e = wait_event_intr(t->wq, t->ol || (t->sid && !t->slaves));
        if (e) return e;
        if (!t->ol && t->sid && !t->slaves) return -EIO;
    }
    // as in a pipe: the text stays until it is copied
    size_t c = MIN(n, (size_t)t->ol), a = MIN(c, (size_t)(OUTSZ - t->oh));
    int bad = copy_to_user(buf, t->out + t->oh, a) || (c > a && copy_to_user((u8 *)buf + a, t->out, c - a));
    if (!bad) {
        t->oh = (t->oh + c) % OUTSZ;
        t->ol -= c;
    }
    mutex_unlock(&t->turn);
    wake_all(&t->wq);
    return bad ? -EFAULT : (ssize_t)c;
}

static ssize_t master_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct tty *t = f->priv;
    size_t done = 0;
    u8 tmp[256];
    while (done < n) {
        if (INSZ - t->il < 1100) {
            if (f->flags & O_NONBLOCK) return done ? (ssize_t)done : -EAGAIN;
            long e = wait_event_intr(t->wq, INSZ - t->il >= 1100);
            if (e) return done ? (ssize_t)done : e;
        }
        size_t c = MIN(n - done, sizeof(tmp));
        if (copy_from_user(tmp, (const u8 *)buf + done, c)) return done ? (ssize_t)done : -EFAULT;
        for (size_t i = 0; i < c; i++) tty_input(t, tmp[i]);
        done += c;
        wake_all(&t->rq);
        wake_all(&t->wq);
    }
    return done;
}

static u32 master_poll(struct file *f, struct poll_table *pt) {
    struct tty *t = f->priv;
    poll_wait(&t->wq, pt);
    return (t->ol ? POLLIN | POLLRDNORM : 0) | (INSZ - t->il > 1100 ? POLLOUT | POLLWRNORM : 0) |
        (t->sid && !t->slaves ? POLLHUP : 0);
}

static void master_release(struct file *f) {
    struct tty *t = f->priv;
    char nm[16];
    t->hup = true;
    t->master = false;
    if (t->pgrp > 0) {
        send_signal_pgrp(t->pgrp, SIGHUP, NULL);
        send_signal_pgrp(t->pgrp, SIGCONT, NULL);
    }
    wake_all(&t->rq);
    wake_all(&t->wq);
    ttys[t->index] = NULL;
    snprintf(nm, sizeof(nm), "pts/%d", t->index);
    devfs_remove(nm);
    tty_put(t);
}

static const struct file_ops master_ops = {
    .read = master_read, .write = master_write, .poll = master_poll, .ioctl = tty_ioctl, .release = master_release
};

// ---- device nodes -------------------------------------------------------------------------------
// Drivers install plain file_ops in devfs; opening is hooked by swapping the ops on first use.
static ssize_t no_read(struct file *f, void *b, size_t n, s64 *p) {
    (void)f;
    (void)b;
    (void)n;
    (void)p;
    return -EIO;
}

int tty_open_hook(struct file *f, u32 flags) {
    extern const struct file_ops ptmx_dev, pts_dev, tty_dev, console_dev;
    if (f->ops == &ptmx_dev) {
        int i = 0;
        while (i < 256 && ttys[i]) i++;
        struct tty *t = i < 256 ? tty_new() : NULL;
        if (!t) return -ENOSPC;
        t->index = i;
        t->master = true;
        ttys[i] = t;
        f->ops = &master_ops;
        f->priv = t;
        char nm[16];
        snprintf(nm, sizeof(nm), "pts/%d", i);
        devfs_add(nm, S_IFCHR | 0620, make_dev(136, i), &pts_dev, (void *)(u64)i);
        struct dentry *d = path_get("/dev", LOOKUP_FOLLOW);
        if (!IS_ERR(d)) dput(d);
        snprintf(nm, sizeof(nm), "%d", i);
        char full[32];
        snprintf(full, sizeof(full), "/dev/pts/%d", i);
        d = path_get(full, LOOKUP_FOLLOW);
        if (!IS_ERR(d)) {
            if (current->proc) {
                d->inode->uid = current->proc->cred.euid;
                d->inode->gid = current->proc->cred.egid;
            }
            dput(d);
        }
        return 0;
    }
    if (f->ops == &pts_dev) {
        struct tty *t = ttys[(u64)f->priv & 255];
        return t ? slave_attach(t, f, flags & O_NOCTTY) : -EIO;
    }
    if (f->ops == &tty_dev) {
        struct tty *t = current->proc->ctty;
        return t ? slave_attach(t, f, true) : -ENXIO;
    }
    if (f->ops == &console_dev) return slave_attach(console_tty, f, flags & O_NOCTTY);
    return 0;
}

const struct file_ops ptmx_dev = { .read = no_read }, pts_dev = { .read = no_read }, tty_dev = { .read = no_read },
                      console_dev = { .read = no_read };

void console_input(int c) {
    if (console_tty) {
        tty_input(console_tty, c);
        wake_all(&console_tty->rq);
    }
}

void tty_hangup_session(struct proc *p) {
    struct tty *t = p->ctty;
    if (!t || t->sid != p->sid) return;
    if (t->pgrp > 0 && t->pgrp != p->pgid) {
        send_signal_pgrp(t->pgrp, SIGHUP, NULL);
        send_signal_pgrp(t->pgrp, SIGCONT, NULL);
    }
    struct proc *q;
    list_for_each(q, &all_procs, all_link) if (q->sid == p->sid) q->ctty = NULL;
    if (t->console) t->sid = t->pgrp = 0;
    wake_all(&t->wq);
}

void tty_init(void) {
    console_tty = tty_new();
    console_tty->console = true;
    console_tty->index = -1;
    devfs_add("console", S_IFCHR | 0600, make_dev(5, 1), &console_dev, NULL);
    devfs_add("tty", S_IFCHR | 0666, make_dev(5, 0), &tty_dev, NULL);
    devfs_add("ptmx", S_IFCHR | 0666, make_dev(5, 2), &ptmx_dev, NULL);
}
