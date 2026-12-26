// SPDX-License-Identifier: GPL-3.0-or-later
// Process lifecycle: clone/fork/vfork, exit, wait, and execve with an ELF64 loader.
#include "fs.h"

extern void user_thread_start(void);
long futex_wake_addr(u64 uaddr, int n);

static struct proc *proc_alloc(void) {
    struct proc *p = kzalloc(sizeof(*p));
    if (!p) return NULL;
    list_init(&p->children);
    list_init(&p->sibling);
    list_init(&p->threads);
    list_init(&p->unveils);
    waitq_init(&p->child_wait);
    sigqueue_init(&p->pending);
    p->pledge = ~0u;
    p->exit_signal = SIGCHLD;
    p->start_ns = now_ns();
    for (int i = 0; i < 16; i++) p->rlim[i] = (struct rlimit){ ~0UL, ~0UL };
    p->rlim[3] = (struct rlimit){ 8 * MB, ~0UL };                      // stack
    p->rlim[4] = (struct rlimit){ 0, ~0UL };                           // core
    p->rlim[6] = (struct rlimit){ max_threads / 2, max_threads / 2 };  // threads of one user
    p->rlim[7] = (struct rlimit){ 1024, 65536 };                       // open files
    p->rlim[13] = (struct rlimit){ 20, 20 };                           // priority: up to the normal one
    p->rlim[14] = (struct rlimit){ 0, 0 };                             // no real-time priorities
    list_init(&p->all_link);                                           // others see it when it is complete
    nr_procs++;
    return p;
}

static void unveil_copy(struct proc *d, struct proc *s) {
    struct unveil *u;
    d->unveil_active = s->unveil_active;
    d->unveil_locked = s->unveil_locked;
    list_for_each(u, &s->unveils, link) {
        struct unveil *n = kmalloc(sizeof(*n));
        // fail closed
        if (!n) {
            d->unveil_active = d->unveil_locked = true;
            return;
        }
        n->d = dget(u->d);
        n->perms = u->perms;
        list_add_tail(&d->unveils, &n->link);
    }
}

static void proc_let_go(struct proc *p) {  // of everything that one that has ended doesn't need. May sleep.
    struct unveil *u, *t;
    list_for_each_safe(u, t, &p->unveils, link) {
        list_del(&u->link);
        dput(u->d);
        kfree(u);
    }
    struct dentry *exe = p->exe;
    p->exe = NULL;
    dput(exe);
    char *line = p->cmdline;
    p->cmdline = NULL;
    p->cmdline_len = 0;
    kfree(line);
}

static void proc_free(struct proc *p) {
    proc_let_go(p);
    list_del(&p->sibling);
    list_del(&p->all_link);
    sigqueue_flush(&p->pending);
    nr_procs--;
    kfree(p);
}

static void sighand_put(struct sighand *s) {
    if (s && --s->refs == 0) kfree(s);
}

static void fsctx_put(struct fsctx *f) {
    if (f && --f->refs == 0) {
        dput(f->cwd);
        dput(f->root);
        kfree(f);
    }
}

static struct fsctx *fsctx_dup(struct fsctx *o) {
    struct fsctx *f = kmalloc(sizeof(*f));
    if (f) {
        *f = *o;
        f->refs = 1;
        dget(f->cwd);
        dget(f->root);
    }
    return f;
}

void vfork_release(struct proc *p) {
    struct vfork_sync *v = p->vfork;
    if (!v) return;
    p->vfork = NULL;
    v->done = true;
    wake_all(&v->wq);
    if (--v->refs == 0) kfree(v);
}

// Every user can have a part of the threads, and the last few are for root: somebody must be able to end the others.
static bool too_many_threads(struct proc *p) {
    if (!p->cred.euid || !p->cred.uid) return nr_threads >= max_threads;
    if (nr_threads >= max_threads - 64) return true;
    u64 n = 0;
    struct proc *o;
    list_for_each(o, &all_procs, all_link) if (o->cred.uid == p->cred.uid) n += MAX(o->nthreads, 1);
    return n >= p->rlim[6].cur;
}

long do_clone(struct regs *r, u64 flags, u64 stack, u64 ptid, u64 ctid, u64 tls, int exit_sig) {
    struct thread *cur = current;
    struct proc *p = cur->proc, *np = p;
    if ((flags & CLONE_THREAD) && !(flags & CLONE_SIGHAND)) return -EINVAL;
    if ((flags & CLONE_SIGHAND) && !(flags & CLONE_VM)) return -EINVAL;
    if (exit_sig < 0 || exit_sig > 64) return -EINVAL;
    if ((flags & CLONE_PARENT) && !p->parent) return -EINVAL;
    if ((flags & CLONE_SETTLS) && tls >= USER_TOP) return -EPERM;
    if (!pledged(PL_PROC) && !(flags & CLONE_THREAD)) return -EPERM;
    if (too_many_threads(p)) return -EAGAIN;
    struct thread *t = thread_alloc(cur->name);
    void *fpu = kmalloc(MAX(cpu_feat.xsave_size, 1024u));
    if (!t || !fpu) {
        kfree(fpu);
        if (t) goto fail_thread;
        return -ENOMEM;
    }
    t->fpu = fpu;
    cli();
    fpu_save(cur->fpu);
    memcpy(fpu, cur->fpu, cpu_feat.xsave_size);
    sti();

    struct vfork_sync *vs = NULL;
    if (!(flags & CLONE_THREAD)) {
        np = proc_alloc();
        if (!np) goto fail_thread;
        np->pid = t->tid;
        np->mm = flags & CLONE_VM ? mm_get(p->mm) : mm_fork(p->mm);
        if (flags & CLONE_FILES) {
            np->files = p->files;
            p->files->refs++;
        } else np->files = fdtable_dup(p->files);
        if (flags & CLONE_FS) {
            np->fs = p->fs;
            p->fs->refs++;
        } else np->fs = fsctx_dup(p->fs);
        if (flags & CLONE_SIGHAND) {
            np->sig = p->sig;
            p->sig->refs++;
        } else {
            np->sig = kmalloc(sizeof(*np->sig));
            if (np->sig) {
                *np->sig = *p->sig;
                np->sig->refs = 1;
            }
        }
        if (!np->mm || !np->files || !np->fs || !np->sig) {
            mm_put(np->mm);
            if (np->files) fdtable_put(np->files);
            fsctx_put(np->fs);
            sighand_put(np->sig);
            proc_free(np);
            goto fail_thread;
        }
        bool twin = flags & CLONE_PARENT;  // a child of the same parent, which gets the signal that it expects
        np->parent = twin ? p->parent : p;
        np->parent_exec = twin ? p->parent_exec : p->exec_id;
        np->exit_signal = twin ? p->exit_signal : exit_sig;
        list_add_tail(&np->parent->children, &np->sibling);
        np->pgid = p->pgid;
        np->sid = p->sid;
        np->ctty = p->ctty;
        np->cred = p->cred;
        memcpy(np->rlim, p->rlim, sizeof(p->rlim));
        strlcpy(np->name, p->name, sizeof(np->name));
        np->exe = p->exe ? dget(p->exe) : NULL;
        if (p->cmdline && (np->cmdline = kmalloc(p->cmdline_len))) {
            memcpy(np->cmdline, p->cmdline, p->cmdline_len);
            np->cmdline_len = p->cmdline_len;
        }
        np->pledge = p->pledge;
        np->no_new_privs = p->no_new_privs;
        np->abi_linux = p->abi_linux;
        unveil_copy(np, p);
        if (flags & CLONE_VFORK) {
            vs = kzalloc(sizeof(*vs));
            if (vs) {
                vs->refs = 2;
                waitq_init(&vs->wq);
                np->vfork = vs;
            }
        }
    }
    t->proc = np;
    list_add_tail(&np->threads, &t->proc_link);
    np->nthreads++;
    if (np != p) list_add_tail(&all_procs, &np->all_link);

    struct regs *nr = (struct regs *)((u64)t->kstack - sizeof(*nr));
    *nr = *r;
    nr->rax = 0;
    if (stack) nr->rsp = stack;
    u64 *sp = (u64 *)nr;
    *--sp = (u64)user_thread_start;
    for (int i = 0; i < 6; i++) *--sp = 0;
    t->ksp = (u64)sp;
    t->fs_base = (flags & CLONE_SETTLS) ? tls : cur->fs_base;
    t->gs_base = cur->gs_base;
    t->sigmask = cur->sigmask;
    t->nice = cur->nice;
    t->affinity = cur->affinity;
    t->vruntime = cur->vruntime;
    if (!(flags & CLONE_VM) || (flags & CLONE_VFORK)) t->altstack = cur->altstack;
    if (flags & CLONE_CHILD_CLEARTID) t->clear_tid = ctid;
    if (flags & CLONE_CHILD_SETTID) t->set_tid = ctid;
    int tid = t->tid;
    if (flags & CLONE_PARENT_SETTID) put_user(tid, (int *)ptid);
    thread_start(t);
    if (vs) {
        __wait_event(vs->wq, vs->done, T_SLEEP_KILL, 0);
        if (--vs->refs == 0) kfree(vs);
    }
    return tid;

fail_thread:
    t->state = T_DEAD;
    kfree(t->fpu);
    list_del(&t->all_link);
    nr_threads--;
    kstack_free(t->kstack);
    kfree(t);
    return -ENOMEM;
}

// ---- exit ---------------------------------------------------------------------------------------
// What the parent gets when a child ends. The child can choose that signal, so a parent that is another program by now,
// one with more rights perhaps, only gets the usual one.
static int end_signal(struct proc *p) { return p->parent_exec == p->parent->exec_id ? p->exit_signal : SIGCHLD; }

static void notify_parent(struct proc *p) {
    struct proc *pp = p->parent;
    if (!pp) return;
    struct siginfo si = { .si_signo = SIGCHLD };
    int st = p->exit_status;
    si.si_code = (st & 0x7f) ? 2 : 1;
    si.si_pid = p->pid;
    si.si_uid = p->cred.uid;
    si.si_status = (st & 0x7f) ? (st & 0x7f) : (st >> 8) & 0xff;
    int sig = end_signal(p);
    if (sig) send_signal_proc(pp, sig, &si);
    wake_all(&pp->child_wait);
}

static bool nobody_waits(struct proc *p) {  // its parent has said so: then it disappears at once
    struct ksigaction *a = &p->parent->sig->act[SIGCHLD];
    return end_signal(p) == SIGCHLD && (a->handler == SIG_IGN || (a->flags & SA_NOCLDWAIT));
}

static void proc_teardown(struct proc *p) {
    static struct proc *init;
    if (!init) init = proc_find(1);
    if (p == init) panic("init exited with status %x", p->exit_status);
    if (p->alarm_timer) {
        timer_cancel(p->alarm_timer);
        kfree(p->alarm_timer);
        p->alarm_timer = NULL;
    }
    struct fdtable *ft = p->files;
    p->files = NULL;
    fdtable_put(ft);  // may sleep while flushing
    if (p->sid == p->pid) tty_hangup_session(p);
    struct mm *mm = p->mm;
    p->max_kb = mm->rss_peak * 4;
    p->mm = NULL;
    cli();
    mm_activate(NULL);  // borrowed from a parent, it could be freed while this processor still uses its tables
    sti();
    mm_put(mm);
    vfork_release(p);
    struct fsctx *fs = p->fs;
    p->fs = NULL;
    fsctx_put(fs);
    proc_let_go(p);
    // From here on nothing sleeps.
    struct proc *c, *t;
    list_for_each_safe(c, t, &p->children, sibling) {
        list_del(&c->sibling);
        c->parent = init;
        c->parent_exec = init->exec_id;
        c->exit_signal = SIGCHLD;
        list_add_tail(&init->children, &c->sibling);
        if (c->death_sig && has_power_over(c)) send_signal_proc(c, c->death_sig, NULL);
        if (!c->zombie) continue;
        if (nobody_waits(c)) proc_free(c);
        else notify_parent(c);
    }
    sighand_put(p->sig);
    p->sig = NULL;
    p->zombie = true;
    sigqueue_flush(&p->pending);
    p->parent->child_utime_ns += p->utime_ns + p->child_utime_ns;
    p->parent->child_max_kb = MAX(p->parent->child_max_kb, MAX(p->max_kb, p->child_max_kb));
    if (nobody_waits(p)) {
        wake_all(&p->parent->child_wait);
        current->proc = NULL;  // an interrupt may still look at it
        proc_free(p);
    } else notify_parent(p);
}

void __noreturn thread_exit(int code) {
    struct thread *t = current;
    struct proc *p = t->proc;
    sti();
    if (p) {
        if (t->clear_tid && p->mm && !(p->exiting && p->nthreads == 1)) {
            put_user(0, (int *)t->clear_tid);
            futex_wake_addr(t->clear_tid, 1);
        }
        list_del(&t->proc_link);
        sigqueue_flush(&t->pending);
        if (--p->nthreads == 0) {
            if (!p->exiting) p->exit_status = (code & 0xff) << 8;
            p->exiting = true;
            sched_hurry(t);
            proc_teardown(p);
        } else {
            wake_all(&p->child_wait);  // execve waits here for its siblings
        }
    }
    cli();
    t->proc = NULL;
    t->state = T_DEAD;
    schedule();
    panic("dead thread was scheduled");
}

void proc_end_others(struct proc *p) {
    struct thread *t;
    p->exiting = true;
    p->stopped = false;
    list_for_each(t, &p->threads, proc_link) {
        sched_hurry(t);
        if (t == current) continue;
        if (t->state == T_STOPPED) t->state = T_SLEEP;
        if (t->state != T_RUNNING) thread_wake(t);  // those that must not be disturbed go on waiting
        else if (t->on_cpu) lapic_ipi(cpus[t->last_cpu].lapic, VEC_RESCHED);
    }
}

void __noreturn proc_exit_group(int status) {
    struct proc *p = current->proc;
    if (!p->exiting) {
        p->exit_status = status;
        proc_end_others(p);
    }
    thread_exit(0);
}

// ---- wait ---------------------------------------------------------------------------------------
static bool child_matches(struct proc *c, int pid, int options) {
    if (!(options & __WALL) && (c->exit_signal != SIGCHLD) != !!(options & __WCLONE)) return false;
    return pid > 0 ? c->pid == pid : pid == -1 ? true : c->pgid == (pid ? -pid : current->proc->pgid);
}

static void fill_rusage(struct rusage *ru, u64 ns, u64 kb) {
    memset(ru, 0, sizeof(*ru));
    ru->ru_utime.tv_sec = ns / NSEC_PER_SEC;
    ru->ru_utime.tv_usec = ns % NSEC_PER_SEC / 1000;
    ru->ru_maxrss = kb;
}

struct waited {
    int pid, uid, code;  // as in siginfo
    int status;          // as wait(2) gives it
    u64 ns, kb;
};

// One look at the children. True if the search is over: something was found, or there is nothing to wait for.
static bool wait_look(int pid, int options, struct waited *w) {
    struct proc *c;
    bool any = false;
    *w = (struct waited){ 0 };
    list_for_each(c, &current->proc->children, sibling) {
        if (!child_matches(c, pid, options)) continue;
        if (!c->zombie) any = true;
        if (c->zombie && (options & WEXITED)) {
            w->status = c->exit_status;
            w->code = (c->exit_status & 0x7f) ? 2 : 1;
        } else if (!c->zombie && (options & WUNTRACED) && c->stopped && !c->stop_reported) {
            w->status = (c->stop_sig << 8) | 0x7f;
            w->code = 5;
        } else if (!c->zombie && (options & WCONTINUED) && c->cont_pending) {
            w->status = 0xffff;
            w->code = 6;
        } else continue;
        w->pid = c->pid;
        w->uid = c->cred.uid;
        w->ns = c->utime_ns;
        w->kb = c->max_kb;
        if (options & WNOWAIT) return true;
        if (c->zombie) proc_free(c);
        else if (w->code == 5) c->stop_reported = true;
        else c->cont_pending = false;
        return true;
    }
    return !any;
}

static long wait_child(int pid, int options, struct waited *w) {  // number of the child, 0: none yet
    if (!wait_look(pid, options, w)) {
        if (options & WNOHANG) return 0;
        long e = wait_event_intr(current->proc->child_wait, wait_look(pid, options, w));
        if (e) return e;
    }
    return w->pid ? w->pid : -ECHILD;
}

static int put_rusage(struct rusage *uru, struct waited *w) {
    struct rusage ru;
    fill_rusage(&ru, w->ns, w->kb);
    return copy_to_user(uru, &ru, sizeof(ru));
}

long do_wait4(int pid, int *ustatus, int options, struct rusage *uru) {
    struct waited w;
    if ((u32)options & ~(WNOHANG | WUNTRACED | WCONTINUED | __WNOTHREAD | __WALL | __WCLONE)) return -EINVAL;
    if (pid == (int)0x80000000) return -ESRCH;
    long r = wait_child(pid, options | WEXITED, &w);
    if (r <= 0) return r;
    if (ustatus && copy_to_user(ustatus, &w.status, 4)) return -EFAULT;
    return uru && put_rusage(uru, &w) ? -EFAULT : r;
}

long do_waitid(int type, int id, struct siginfo *uinfo, int options, struct rusage *uru) {
    struct waited w;
    u32 which = WEXITED | WUNTRACED | WCONTINUED;
    if ((u32)options & ~(which | WNOHANG | WNOWAIT | __WNOTHREAD | __WALL | __WCLONE)) return -EINVAL;
    if (!(options & which) || type < 0 || type > 2 || (type == 1 && id <= 0) || (type == 2 && id < 0)) return -EINVAL;
    long r = wait_child(type == 0 ? -1 : type == 1 ? id : -id, options, &w);
    if (r < 0) return r;
    struct siginfo si = { 0 };
    if (r) {
        si.si_signo = SIGCHLD;
        si.si_code = w.code;
        si.si_pid = w.pid;
        si.si_uid = w.uid;
        si.si_status = w.code == 2 ? w.status & 0x7f : w.code == 6 ? SIGCONT : (w.status >> 8) & 0xff;
        if (uru && put_rusage(uru, &w)) return -EFAULT;
    }
    return uinfo && copy_to_user(uinfo, &si, sizeof(si)) ? -EFAULT : 0;
}

// ---- execve -------------------------------------------------------------------------------------
struct elf_hdr {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct elf_ph {
    u32 type, flags;
    u64 off, vaddr, paddr, filesz, memsz, align;
};

struct image {
    struct file *f;
    struct elf_hdr h;
    struct elf_ph ph[32];
    u64 base, lo, hi;
};

static int read_image(struct file *f, struct image *im) {
    if (kernel_read(f, &im->h, sizeof(im->h), 0) != sizeof(im->h) || memcmp(im->h.ident, "\177ELF\2\1", 6))
        return -ENOEXEC;
    if (im->h.machine != 62 || (im->h.type != 2 && im->h.type != 3) || im->h.phentsize != sizeof(struct elf_ph) ||
        !im->h.phnum || im->h.phnum > 32)
        return -ENOEXEC;
    ssize_t sz = im->h.phnum * sizeof(struct elf_ph);
    if (kernel_read(f, im->ph, sz, im->h.phoff) != sz) return -ENOEXEC;
    im->lo = ~0UL;
    im->hi = 0;
    im->f = f;
    for (int i = 0; i < im->h.phnum; i++) {
        struct elf_ph *p = &im->ph[i];
        if (p->type != 1 || !p->memsz) continue;
        if (p->memsz < p->filesz || p->vaddr + p->memsz < p->vaddr || p->vaddr + p->memsz > USER_TOP ||
            ((p->vaddr ^ p->off) & 4095))
            return -ENOEXEC;
        im->lo = MIN(im->lo, ALIGN_DOWN(p->vaddr, PAGE_SIZE));
        im->hi = MAX(im->hi, ALIGN_UP(p->vaddr + p->memsz, PAGE_SIZE));
    }
    return im->hi ? 0 : -ENOEXEC;
}

static int map_image(struct mm *mm, struct image *im) {
    for (int i = 0; i < im->h.phnum; i++) {
        struct elf_ph *p = &im->ph[i];
        if (p->type != 1 || !p->memsz) continue;
        int prot = (p->flags & 4 ? PROT_READ : 0) | (p->flags & 2 ? PROT_WRITE : 0) | (p->flags & 1 ? PROT_EXEC : 0);
        u64 va = im->base + p->vaddr, start = ALIGN_DOWN(va, PAGE_SIZE), fend = va + p->filesz;
        u64 mend = ALIGN_UP(va + p->memsz, PAGE_SIZE), fpage = ALIGN_UP(fend, PAGE_SIZE);
        long e;
        if (p->filesz) {
            e = mm_mmap(mm, start, fpage - start, prot, MAP_PRIVATE | MAP_FIXED, im->f, ALIGN_DOWN(p->off, PAGE_SIZE));
            if (e < 0) return e;
            if ((p->flags & 2) && fpage > fend && clear_user((void *)fend, fpage - fend)) return -EFAULT;
        } else {
            fpage = start;
        }
        if (mend > fpage) {
            e = mm_mmap(mm, fpage, mend - fpage, prot, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, NULL, 0);
            if (e < 0) return e;
        }
    }
    return 0;
}

struct args {
    char *buf;
    size_t len, cap;
    int argc, envc;
};

static int args_add(struct args *a, const char *s, size_t n) {  // n excludes the terminator
    if (a->len + n + 1 > a->cap) {
        size_t nc = MAX(a->cap * 2, a->len + n + 1 + 4096);
        if (nc > 4 * MB) return -E2BIG;
        char *nb = krealloc(a->buf, nc);
        if (!nb) return -ENOMEM;
        a->buf = nb;
        a->cap = ksize(nb);
    }
    memcpy(a->buf + a->len, s, n);
    a->buf[a->len + n] = 0;
    a->len += n + 1;
    return 0;
}

static int args_copy(struct args *a, char **uv, int *count) {
    if (!uv) return 0;
    char *tmp = kmalloc(128 * KB);
    if (!tmp) return -ENOMEM;
    int e = 0;
    for (;; uv++) {
        char *s;
        if (get_user(s, uv)) {
            e = -EFAULT;
            break;
        }
        if (!s) break;
        long n = strncpy_from_user(tmp, s, 128 * KB);
        if (n < 0) {
            e = n == -ENAMETOOLONG ? -E2BIG : n;
            break;
        }
        if ((e = args_add(a, tmp, n))) break;
        (*count)++;
    }
    kfree(tmp);
    return e;
}

static u64 rnd_pages(int bits) {
    u64 r;
    random_bytes(&r, 8);
    return (r & ((1UL << bits) - 1)) << PAGE_SHIFT;
}

long do_execve(struct regs *r, const char *path, char **uargv, char **uenvp, struct file *exe) {
    struct thread *t = current;
    struct proc *p = t->proc;
    struct image *im = kzalloc(sizeof(*im)), *in = NULL;
    struct file *f = NULL, *fi = NULL;
    char *head = kmalloc(256), *cur = kstrdup(path);
    long e = -ENOMEM;
    if (!im || !head || !cur) goto out;
    e = -EPERM;
    if (!pledged(PL_EXEC)) goto out;
    struct args argv = { 0 }, envs = { 0 };
    if ((e = args_copy(&argv, uargv, &argv.argc)) || (e = args_copy(&envs, uenvp, &envs.envc))) goto out_args;
    if (!argv.argc) {
        if ((e = args_add(&argv, "", 0))) goto out_args;
        argv.argc = 1;
    }

    for (int depth = 0;; depth++) {
        if (depth > 4) {
            e = -ELOOP;
            goto out_args;
        }
        f = exe && !depth ? file_exec(exe) : file_open(NULL, cur, O_RDONLY | OPEN_EXEC, 0);
        if (IS_ERR(f)) {
            e = PTR_ERR(f);
            f = NULL;
            goto out_args;
        }
        if (f->inode->writers > 0) {
            e = -ETXTBSY;
            goto out_args;
        }
        memset(head, 0, 256);
        ssize_t n = kernel_read(f, head, 255, 0);
        if (n < 2) {
            e = n < 0 ? n : -ENOEXEC;
            goto out_args;
        }
        if (head[0] != '#' || head[1] != '!') break;
        char *s = head + 2, *nl = strchr(s, '\n');  // "#!interpreter [one argument]"
        if (nl) *nl = 0;
        while (*s == ' ' || *s == '\t') s++;
        char *arg = s;
        while (*arg && *arg != ' ' && *arg != '\t') arg++;
        if (*arg) {
            *arg++ = 0;
            while (*arg == ' ' || *arg == '\t') arg++;
        }
        for (int l = strlen(arg); l > 0 && (arg[l - 1] == ' ' || arg[l - 1] == '\r'); l--) arg[l - 1] = 0;
        if (!*s) {
            e = -ENOEXEC;
            goto out_args;
        }
        struct args na = { 0 };
        size_t first = strlen(argv.buf) + 1;
        e = args_add(&na, s, strlen(s));
        na.argc = argv.argc + 1;
        if (!e && *arg) {
            e = args_add(&na, arg, strlen(arg));
            na.argc++;
        }
        if (!e) e = args_add(&na, cur, strlen(cur));
        for (size_t o = first; !e && o < argv.len; o += strlen(argv.buf + o) + 1)
            e = args_add(&na, argv.buf + o, strlen(argv.buf + o));
        kfree(argv.buf);
        argv = na;
        if (e) goto out_args;
        kfree(cur);
        cur = kstrdup(s);
        file_put(f);
        f = NULL;
    }
    if ((e = read_image(f, im))) goto out_args;
    for (int i = 0; i < im->h.phnum; i++) {
        if (im->ph[i].type != 3) continue;  // PT_INTERP: a dynamically linked program
        char ip[256];
        u64 n = MIN(im->ph[i].filesz, sizeof(ip) - 1);
        memset(ip, 0, sizeof(ip));
        if (kernel_read(f, ip, n, im->ph[i].off) != (ssize_t)n) {
            e = -ENOEXEC;
            goto out_args;
        }
        fi = file_open(NULL, ip, O_RDONLY | OPEN_EXEC, 0);
        if (IS_ERR(fi)) {
            e = PTR_ERR(fi);
            fi = NULL;
            goto out_args;
        }
        in = kzalloc(sizeof(*in));
        if (!in) {
            e = -ENOMEM;
            goto out_args;
        }
        if ((e = read_image(fi, in))) goto out_args;
    }
    struct mm *mm = mm_new();
    if (!mm) {
        e = -ENOMEM;
        goto out_args;
    }
    mm_set_exe(mm, f->inode);

    if (p->exiting) {  // another thread was faster, with this or with the end of the process
        mm_put(mm);
        e = -EAGAIN;
        goto out_args;
    }

    // Point of no return: stop sibling threads, then replace the address space.
    if (p->nthreads > 1) {
        proc_end_others(p);
        wait_event(p->child_wait, p->nthreads == 1);
        p->exiting = false;
        t->tid = p->pid;
    }
    struct mm *oldmm = p->mm;
    p->mm = mm;
    cli();
    mm_activate(mm);
    sti();
    mm_put(oldmm);
    vfork_release(p);

    if (im->h.type == 3) im->base = 0x555555554000UL + rnd_pages(24) - im->lo;  // position independent: randomise
    if ((e = map_image(mm, im))) goto fatal;
    u64 entry = im->base + im->h.entry, ibase = 0;
    if (in) {
        long at = mm_mmap(mm, 0, in->hi - in->lo, 0, MAP_PRIVATE | MAP_ANONYMOUS, NULL, 0);
        if (at < 0) {
            e = at;
            goto fatal;
        }
        in->base = ibase = at - in->lo;
        if ((e = map_image(mm, in))) goto fatal;
        entry = in->base + in->h.entry;
    }
    mm->brk_start = mm->brk = im->base + im->hi + rnd_pages(10);
    u64 stop = USER_TOP - PAGE_SIZE - rnd_pages(11);
    e = mm_mmap(mm, stop - 8 * MB, 8 * MB, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, NULL, 0);
    if (e < 0) goto fatal;
    vma_find(mm, stop - 1)->flags |= VM_STACK;
    mm->stack_top = stop;

    // Initial stack: strings at the top, then auxv, envp, argv, argc.
    u64 sp = stop - 16, uexe, urnd, uplat;
    u8 rnd[16];
    random_bytes(rnd, 16);
    size_t pl = strlen(path) + 1;
    int bad = copy_to_user((void *)(uexe = sp -= pl), path, pl);
    bad |= copy_to_user((void *)(uplat = sp -= 7), "x86_64", 7);
    bad |= copy_to_user((void *)(urnd = sp = (sp - 16) & ~15UL), rnd, 16);
    u64 uenv = sp -= envs.len, uarg;
    if (envs.len) bad |= copy_to_user((void *)uenv, envs.buf, envs.len);
    uarg = sp -= argv.len;
    bad |= copy_to_user((void *)uarg, argv.buf, argv.len);
    mm->arg_start = uarg;
    mm->arg_end = uarg + argv.len;
    mm->env_start = uenv;
    mm->env_end = uenv + envs.len;
    u32 eax, ebx, ecx, edx;
    cpuid(1, 0, &eax, &ebx, &ecx, &edx);
    struct cred *cr = &p->cred, was = *cr;
    u32 mode = f->inode->mode;
    if (p->no_new_privs || p->unveil_active || p->pledge != ~0u || (f->inode->sb && f->inode->sb->nosuid)) mode = 0;
    if (p->fs->refs > 1) mode = 0;  // another process could move its working folder
    if (mode & S_ISUID) cr->euid = f->inode->uid;
    if ((mode & (S_ISGID | 010)) == (S_ISGID | 010)) cr->egid = f->inode->gid;
    cr->suid = cr->euid;
    cr->sgid = cr->egid;
    // AT_SECURE: the program has rights that the one who starts it does not have
    bool secure = cr->euid != was.euid || cr->egid != was.egid || cr->euid != cr->uid || cr->egid != cr->gid;
    if (secure) p->death_sig = 0;
    u64 aux[] = { 3, 0, 4, sizeof(struct elf_ph), 5, im->h.phnum, 6, PAGE_SIZE, 7, in ? ibase + in->lo : 0, 8, 0, 9,
        im->base + im->h.entry, 11, p->cred.uid, 12, p->cred.euid, 13, p->cred.gid, 14, p->cred.egid, 15, uplat, 16,
        edx, 17, 100, 23, secure, 25, urnd, 26, 0, 31, uexe, 51, cpu_feat.xsave_size + 1024, 0, 0 };
    for (int i = 0; i < im->h.phnum; i++)  // AT_PHDR must point at the headers as mapped
        if (im->ph[i].type == 1 && im->h.phoff >= im->ph[i].off && im->h.phoff < im->ph[i].off + im->ph[i].filesz)
            aux[1] = im->base + im->ph[i].vaddr + (im->h.phoff - im->ph[i].off);
    size_t words = 1 + argv.argc + 1 + envs.envc + 1 + ARRAY_LEN(aux);
    sp = (sp - words * 8) & ~15UL;
    u64 *w = kmalloc(words * 8);
    if (!w) {
        e = -ENOMEM;
        goto fatal;
    }
    size_t k = 0;
    w[k++] = argv.argc;
    for (size_t o = 0; o < argv.len; o += strlen(argv.buf + o) + 1) w[k++] = uarg + o;
    w[k++] = 0;
    for (size_t o = 0; o < envs.len; o += strlen(envs.buf + o) + 1) w[k++] = uenv + o;
    w[k++] = 0;
    memcpy(&w[k], aux, sizeof(aux));
    bad |= copy_to_user((void *)sp, w, words * 8);
    kfree(w);
    if (bad) {
        e = -EFAULT;
        goto fatal;
    }

    // The process is now the new program. It shares nothing with others any more.
    if (p->sig->refs > 1) {
        struct sighand *ns = kmalloc(sizeof(*ns));
        if (!ns) {
            e = -ENOMEM;
            goto fatal;
        }
        *ns = *p->sig;
        ns->refs = 1;
        p->sig->refs--;
        p->sig = ns;
    }
    if (p->files->refs > 1) {
        struct fdtable *nt = fdtable_dup(p->files);
        if (!nt) {
            e = -ENOMEM;
            goto fatal;
        }
        fdtable_put(p->files);
        p->files = nt;
    }
    p->exec_id++;
    p->exit_signal = SIGCHLD;
    const char *name = exe && !strncmp(path, "/dev/fd/", 8) ? argv.buf : path, *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    strlcpy(p->name, base, sizeof(p->name));
    strlcpy(t->name, base, sizeof(t->name));
    p->abi_linux = in != NULL || !strncmp(path, "/usr/", 5) || !strncmp(path, "/packs/", 7);
    struct dentry *old = p->exe;
    p->exe = f->dentry ? dget(f->dentry) : NULL;
    dput(old);
    kfree(p->cmdline);
    p->cmdline_len = MIN(argv.len, 4096UL);
    p->cmdline = kmalloc(p->cmdline_len);
    if (p->cmdline) memcpy(p->cmdline, argv.buf, p->cmdline_len);
    for (int i = 1; i < 65; i++)
        if (p->sig->act[i].handler != SIG_IGN) memset(&p->sig->act[i], 0, sizeof(struct ksigaction));
    fdtable_close_exec(p->files);
    memset(&t->altstack, 0, sizeof(t->altstack));
    t->clear_tid = t->robust_list = 0;
    t->fs_base = t->gs_base = 0;
    cli();
    wrmsr(MSR_FS_BASE, 0);
    wrmsr(MSR_KERNEL_GS_BASE, 0);
    fpu_init_state(t->fpu);
    fpu_restore(t->fpu);
    sti();
    memset(r, 0, sizeof(*r));
    r->rip = entry;
    r->rsp = sp;
    r->cs = USER_CS;
    r->ss = USER_DS;
    r->rflags = 0x202;
    t->syscall_nr = -1;
    e = 0;
    goto out_args;
fatal:
    kprintf("exec: %s failed after point of no return (%ld)\n", path, e);
    force_signal(SIGKILL, SI_KERNEL, 0);
    proc_exit_group(SIGKILL);
out_args:
    kfree(argv.buf);
    kfree(envs.buf);

out:
    if (f) file_put(f);
    if (fi) file_put(fi);
    kfree(im);
    kfree(in);
    kfree(head);
    kfree(cur);
    return e;
}

// ---- pid 1 --------------------------------------------------------------------------------------
static char init_path[128];

static void init_thread(void *arg) {
    (void)arg;
    struct thread *t = current;
    struct regs *r = (struct regs *)((u64)t->kstack - sizeof(*r));
    char *argv[] = { init_path, NULL },
         *envp[] = { "PATH=/bin:/usr/local/bin:/usr/bin", "HOME=/root", "TERM=xterm-256color", NULL };
    t->sigmask = 0;
    t->kernel_io++;
    long e = do_execve(r, init_path, argv, envp, NULL);
    t->kernel_io--;
    if (e) panic("cannot start %s: error %ld", init_path, -e);
    // Leave through the normal user return path with the register frame execve prepared.
    asm volatile("cli; mov %0,%%rsp; mov %%rsp,%%rdi; call exit_to_user; jmp isr_return" ::"r"(r));
    __builtin_unreachable();
}

struct proc *spawn_init(const char *path) {
    strlcpy(init_path, path, sizeof(init_path));
    struct proc *p = proc_alloc();
    list_add_tail(&all_procs, &p->all_link);
    struct thread *t = kthread_create(NULL, NULL, "init");
    u64 *sp = (u64 *)((u64)t->kstack - sizeof(struct regs) - 64);
    extern void kernel_thread_start(void);
    *--sp = (u64)kernel_thread_start;
    *--sp = 0;
    *--sp = 0;
    *--sp = (u64)init_thread;
    *--sp = 0;
    *--sp = 0;
    *--sp = 0;
    t->ksp = (u64)sp;
    t->tid = p->pid = p->pgid = p->sid = 1;
    t->proc = p;
    t->fpu = kmalloc(MAX(cpu_feat.xsave_size, 1024u));
    fpu_init_state(t->fpu);
    p->mm = mm_new();
    p->files = fdtable_new();
    p->fs = kzalloc(sizeof(*p->fs));
    p->fs->refs = 1;
    p->fs->umask = 022;
    p->fs->cwd = dget(root_dentry);
    p->fs->root = dget(root_dentry);
    p->sig = kzalloc(sizeof(*p->sig));
    p->sig->refs = 1;
    strlcpy(p->name, "init", sizeof(p->name));
    list_add_tail(&p->threads, &t->proc_link);
    p->nthreads = 1;
    thread_start(t);
    return p;
}
