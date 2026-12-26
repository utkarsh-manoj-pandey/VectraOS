// SPDX-License-Identifier: GPL-3.0-or-later
// System call dispatch, plus the calls about processes, memory, time, identity and system state.
#include "crypto.h"
#include "drivers.h"
#include "syscall.h"

long sys_futex(u64 uaddr, int op, u32 val, u64 timeout, u64 uaddr2, u32 val3);
long sys_sigtimedwait_impl(u64 set, struct siginfo *uinfo, s64 timeout_ns);
extern char hostname[65];
#define UP(x) ((void *)(x))
#define CR    (current->proc->cred)

#define NSYS          1024
#define ENTRY(nr, fn) [nr] = fn,
static const syscall_fn table[NSYS] = { FS_CALLS(ENTRY) PROC_CALLS(ENTRY) NET_CALLS(ENTRY) };

int syscall_handler(struct regs *r) {  // nonzero: the fast SYSRET exit is safe
    struct thread *t = current;
    u64 nr = r->rax;
    bkl_lock();
    sti();
    t->syscall_nr = nr;
    syscall_fn fn = nr < NSYS ? table[nr] : NULL;
    if (fn) {
        long v = fn(r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9);
        if (nr != 15 && !(nr == 59 && v == 0) && !(nr == 322 && v == 0)) r->rax = v;  // these replace the whole frame
    } else {
        if (cmdline_has("strace")) kprintf("%s[%d]: unimplemented system call %lu\n", t->name, t->tid, nr);
        r->rax = -ENOSYS;
    }
    cli();
    exit_to_user(r);
    t->syscall_nr = -1;
    return r->rcx == r->rip && r->r11 == r->rflags && r->rip < USER_TOP && r->cs == USER_CS && r->ss == USER_DS &&
        nr != 15 && nr != 59;
}

// ---- memory -------------------------------------------------------------------------------------
// A process that may not run other programs gets no new executable memory either: code that sneaks in as data stays
// data.
SYS(sys_mmap) {
    struct file *f = NULL;
    if (a2 & PROT_EXEC && !pledged(PL_EXEC)) return -EPERM;
    if (!(a3 & MAP_ANONYMOUS)) {
        if (!(f = fd_get(a4))) return -EBADF;
    }
    long r = mm_mmap(current->proc->mm, a0, a1, a2, a3, f, f ? a5 : 0);
    if (f) file_put(f);
    return r;
}

SYS(sys_munmap) { return a0 & 4095 || !a1 ? -EINVAL : mm_munmap(current->proc->mm, a0, ALIGN_UP(a1, PAGE_SIZE)); }

SYS(sys_mprotect) {
    return a0 & 4095                          ? -EINVAL
        : a2 & PROT_EXEC && !pledged(PL_EXEC) ? -EPERM
                                              : mm_mprotect(current->proc->mm, a0, ALIGN_UP(a1, PAGE_SIZE), a2);
}

SYS(sys_brk) { return mm_brk(current->proc->mm, a0); }
SYS(sys_mremap) { return mm_mremap(current->proc->mm, a0, a1, a2, a3, a4); }
SYS(sys_msync) { return mm_msync(current->proc->mm, a0, ALIGN_UP(a1, PAGE_SIZE)); }
SYS(sys_madvise) { return a0 & 4095 ? -EINVAL : mm_madvise(current->proc->mm, a0, ALIGN_UP(a1, PAGE_SIZE), a2); }
SYS(sys_mincore) { return a0 & 4095 ? -EINVAL : mm_mincore(current->proc->mm, a0, a1, UP(a2)); }

// ---- processes ----------------------------------------------------------------------------------
SYS(sys_clone) { return do_clone(current_regs(), a0 & ~0xffUL, a1, a2, a3, a4, a0 & 0xff); }
SYS(sys_fork) { return do_clone(current_regs(), 0, 0, 0, 0, 0, SIGCHLD); }
SYS(sys_vfork) { return do_clone(current_regs(), CLONE_VM | CLONE_VFORK, 0, 0, 0, 0, SIGCHLD); }

SYS(sys_execve) {
    char *p = getname(a0);
    if (IS_ERR(p)) return PTR_ERR(p);
    long r = do_execve(current_regs(), p, UP(a1), UP(a2), NULL);
    kfree(p);
    return r;
}

SYS(sys_execveat) {
    char *p = getname(a1);
    long r;
    if (IS_ERR(p)) return PTR_ERR(p);
    struct file *f = (int)a0 != AT_FDCWD && p[0] != '/' ? fd_get_any(a0) : NULL;
    if ((int)a0 != AT_FDCWD && p[0] != '/' && (!f || (*p && !f->dentry))) r = -EBADF;
    else if (!*p && !(a4 & 0x1000)) r = -ENOENT;  // AT_EMPTY_PATH
    else if (!f) r = do_execve(current_regs(), p, UP(a2), UP(a3), NULL);
    else if (!*p) {  // the open file itself: it may have no name any more, or never had one (memfd)
        char *full = kmalloc(4096);
        if (full && (!f->dentry || !f->inode->nlink || d_path(f->dentry, full, 4096) <= 0))
            snprintf(full, 4096, "/dev/fd/%d", (int)a0);
        r = full ? do_execve(current_regs(), full, UP(a2), UP(a3), f) : -ENOMEM;
        kfree(full);
    } else {
        char *full = kmalloc(8192);
        int n = full ? d_path(f->dentry, full, 4096) : -ENOMEM;
        if (n > 0) {
            full[n] = '/';
            strlcpy(full + n + 1, p, 4096);
            r = do_execve(current_regs(), full, UP(a2), UP(a3), NULL);
        } else r = n;
        kfree(full);
    }
    if (f) file_put(f);
    kfree(p);
    return r;
}

SYS(sys_exit) { thread_exit(a0); }
SYS(sys_exit_group) { proc_exit_group((a0 & 0xff) << 8); }
SYS(sys_wait4) { return do_wait4(a0, UP(a1), a2, UP(a3)); }
SYS(sys_waitid) { return do_waitid(a0, a1, UP(a2), a3, UP(a4)); }
SYS(sys_getpid) { return current->proc->pid; }
SYS(sys_gettid) { return current->tid; }
SYS(sys_getppid) { return current->proc->parent ? current->proc->parent->pid : 0; }

SYS(sys_set_tid_address) {
    current->clear_tid = a0;
    return current->tid;
}

SYS(sys_set_robust_list) {
    current->robust_list = a0;
    return 0;
}

SYS(sys_futex_) { return sys_futex(a0, a1, a2, a3, a4, a5); }

SYS(sys_sched_yield) {
    yield();
    return 0;
}

SYS(sys_sched_getparam) { return put_user(0, (int *)a1); }
SYS(sys_sched_max) { return a0 == 1 || a0 == 2 ? 99 : 0; }
SYS(sys_sched_min) { return a0 == 1 || a0 == 2 ? 1 : 0; }

SYS(sys_sched_interval) {
    struct timespec t = { 0, 4000000 };
    return copy_to_user(UP(a1), &t, sizeof(t));
}

static bool same_user(struct proc *p) { return is_root() || CR.euid == p->cred.uid || CR.euid == p->cred.euid; }

static bool may_tune(struct proc *p) {  // priority and processors: nothing that has more rights than the caller
    struct cred *c = &p->cred;
    return is_root() || (same_user(p) && ((c->uid && c->euid && c->suid) || !CR.uid || !CR.suid));
}

SYS(sys_setaffinity) {
    u64 m = 0;
    if (copy_from_user(&m, UP(a2), MIN(a1, 8UL))) return -EFAULT;
    struct thread *t = a0 ? thread_find(a0) : current;
    if (!t || !t->proc) return -ESRCH;
    if (!may_tune(t->proc)) return -EPERM;
    if (!(m & (ncpus >= 64 ? ~0UL : (1UL << ncpus) - 1))) return -EINVAL;
    t->affinity = m;
    if (t == current && !(m >> this_cpu()->id & 1)) yield();
    return 0;
}

SYS(sys_getaffinity) {
    struct thread *t = a0 ? thread_find(a0) : current;
    if (!t) return -ESRCH;
    if (a1 < 8) return -EINVAL;
    u64 m = t->affinity & (ncpus >= 64 ? ~0UL : (1UL << ncpus) - 1);
    return copy_to_user(UP(a2), &m, 8) ? -EFAULT : 8;
}

SYS(sys_getcpu) {
    int c = this_cpu()->id, n = 0;
    return (a0 && put_user(c, (int *)a0)) || (a1 && put_user(n, (int *)a1)) ? -EFAULT : 0;
}

// Priorities. which: one thread, a group of processes or everything of a user; 0 stands for the caller. The number of
// another process means all its threads.
static bool prio_match(struct thread *t, u64 which, u32 who) {
    struct proc *p = t->proc;
    if (!p) return false;
    if (!which) return who ? t->tid == (int)who || (p != current->proc && p->pid == (int)who) : t == current;
    if (which == 1) return p->pgid == (who ? (int)who : current->proc->pgid);
    return p->cred.uid == (who ? who : CR.uid);
}

SYS(sys_getpriority) {
    struct thread *t;
    long r = -ESRCH;
    if (a0 > 2) return -EINVAL;
    list_for_each(t, &all_threads, all_link) if (prio_match(t, a0, a1)) r = MAX(r, 20 - t->nice);
    return r;
}

// Everybody may lower the priority of their own programs, and raise it again up to the normal one.
SYS(sys_setpriority) {
    struct thread *t;
    int n = CLAMP((int)a2, -20, 19);
    long r = -ESRCH;
    if (a0 > 2) return -EINVAL;
    list_for_each(t, &all_threads, all_link) if (prio_match(t, a0, a1)) {
        int e = !same_user(t->proc)                                                 ? -EPERM
            : n < 0 && n < t->nice && !is_root()                                    ? -EACCES
            : !may_tune(t->proc) || (t->proc != current->proc && !pledged(PL_PROC)) ? -EPERM
                                                                                    : 0;
        if (!e) sched_set_nice(t, n);
        if (e || r == -ESRCH) r = e;
    }
    return r;
}

SYS(sys_prctl) {
    struct proc *p = current->proc;
    char n[16] = { 0 };
    switch (a0) {
    case 1:
        if (a1 > 64) return -EINVAL;
        p->death_sig = a1;
        return 0;
    case 2: return put_user(p->death_sig, (int *)a1);
    case 3: return 1;
    case 4:
    case 8:
    case 29:
    case 36: return 0;
    case 15: {
        long l = strncpy_from_user(n, UP(a1), 16);
        if (l == -EFAULT) return l;
        n[15] = 0;
        strlcpy(current->name, n, sizeof(current->name));
        return 0;
    }
    case 16: strlcpy(n, current->name, 16); return copy_to_user(UP(a1), n, 16);
    case 23: return 1;
    case 30: return 50000;
    case 38: p->no_new_privs = true; return 0;
    case 39: return p->no_new_privs;
    }
    return -EINVAL;
}

SYS(sys_arch_prctl) {
    switch (a0) {
    case 0x1002:
        if (a1 >= USER_TOP) return -EPERM;
        current->fs_base = a1;
        wrmsr(MSR_FS_BASE, a1);
        return 0;
    case 0x1001:
        if (a1 >= USER_TOP) return -EPERM;
        current->gs_base = a1;
        wrmsr(MSR_KERNEL_GS_BASE, a1);
        return 0;
    case 0x1003: return put_user(current->fs_base, (u64 *)a1);
    case 0x1004: return put_user(current->gs_base, (u64 *)a1);
    }
    return -EINVAL;
}

// ---- sessions and identity ----------------------------------------------------------------------
SYS(sys_getuid) { return CR.uid; }
SYS(sys_getgid) { return CR.gid; }
SYS(sys_geteuid) { return CR.euid; }
SYS(sys_getegid) { return CR.egid; }
static bool may_uid(u32 u) { return is_root() || u == CR.uid || u == CR.euid || u == CR.suid; }
static bool may_gid(u32 g) { return is_root() || g == CR.gid || g == CR.egid || g == CR.sgid; }

// With other rights, the signal that the end of the parent sends is off: the parent could use it against the program.
static void set_euid(u32 u) {
    if (CR.euid != u) current->proc->death_sig = 0;
    CR.euid = u;
}

static void set_egid(u32 g) {
    if (CR.egid != g) current->proc->death_sig = 0;
    CR.egid = g;
}

SYS(sys_setuid) {
    u32 u = a0;
    if (u == ~0u) return -EINVAL;
    if (is_root()) {
        CR.uid = CR.suid = u;
        set_euid(u);
        return 0;
    }
    if (u != CR.uid && u != CR.suid) return -EPERM;
    set_euid(u);
    return 0;
}

SYS(sys_setgid) {
    u32 g = a0;
    if (g == ~0u) return -EINVAL;
    if (is_root()) {
        CR.gid = CR.sgid = g;
        set_egid(g);
        return 0;
    }
    if (g != CR.gid && g != CR.sgid) return -EPERM;
    set_egid(g);
    return 0;
}

SYS(sys_setresuid) {
    u32 r = a0, e = a1, s = a2;
    if ((r != ~0u && !may_uid(r)) || (e != ~0u && !may_uid(e)) || (s != ~0u && !may_uid(s))) return -EPERM;
    if (r != ~0u) CR.uid = r;
    if (s != ~0u) CR.suid = s;
    if (e != ~0u) set_euid(e);
    return 0;
}

SYS(sys_setresgid) {
    u32 r = a0, e = a1, s = a2;
    if ((r != ~0u && !may_gid(r)) || (e != ~0u && !may_gid(e)) || (s != ~0u && !may_gid(s))) return -EPERM;
    if (r != ~0u) CR.gid = r;
    if (s != ~0u) CR.sgid = s;
    if (e != ~0u) set_egid(e);
    return 0;
}

SYS(sys_setreuid) {
    u32 r = a0, e = a1;
    if (r != ~0u && !is_root() && r != CR.uid && r != CR.euid) return -EPERM;
    return sys_setresuid(a0, a1, r != ~0u || (e != ~0u && e != CR.uid) ? (e != ~0u ? e : CR.euid) : ~0u, 0, 0, 0);
}

SYS(sys_setregid) {
    u32 r = a0, e = a1;
    if (r != ~0u && !is_root() && r != CR.gid && r != CR.egid) return -EPERM;
    return sys_setresgid(a0, a1, r != ~0u || (e != ~0u && e != CR.gid) ? (e != ~0u ? e : CR.egid) : ~0u, 0, 0, 0);
}

SYS(sys_getresuid) {
    return put_user(CR.uid, (u32 *)a0) || put_user(CR.euid, (u32 *)a1) || put_user(CR.suid, (u32 *)a2) ? -EFAULT : 0;
}

SYS(sys_getresgid) {
    return put_user(CR.gid, (u32 *)a0) || put_user(CR.egid, (u32 *)a1) || put_user(CR.sgid, (u32 *)a2) ? -EFAULT : 0;
}

SYS(sys_getgroups) {
    if (!a0) return CR.ngroups;
    if ((int)a0 < CR.ngroups) return -EINVAL;
    return copy_to_user(UP(a1), CR.groups, CR.ngroups * 4) ? -EFAULT : CR.ngroups;
}

SYS(sys_setgroups) {
    u32 g[16];
    if (!is_root()) return -EPERM;
    if (a0 > 16) return -EINVAL;
    if (copy_from_user(g, UP(a1), a0 * 4)) return -EFAULT;
    memcpy(CR.groups, g, a0 * 4);
    CR.ngroups = a0;
    return 0;
}

SYS(sys_capget) {
    u32 h[2], d[6] = { 0 };
    if (copy_from_user(h, UP(a0), 8)) return -EFAULT;
    if (h[0] != 0x20080522) {
        h[0] = 0x20080522;
        copy_to_user(UP(a0), h, 4);
        return a1 ? -EINVAL : 0;
    }
    if (is_root()) d[0] = d[1] = d[3] = d[4] = ~0u;
    return a1 ? copy_to_user(UP(a1), d, sizeof(d)) : 0;
}

SYS(sys_setpgid) {
    struct proc *me = current->proc, *p = a0 ? proc_find(a0) : me;
    int g = a1 ? (int)a1 : p ? p->pid : 0;
    if (!p || (p != me && p->parent != me)) return -ESRCH;
    if ((int)a1 < 0) return -EINVAL;
    if (p->sid != me->sid || p->sid == p->pid) return -EPERM;
    if (g != p->pid) {
        struct proc *q;
        bool ok = false;
        list_for_each(q, &all_procs, all_link) if (q->pgid == g && q->sid == me->sid) {
            ok = true;
            break;
        }
        if (!ok) return -EPERM;
    }
    p->pgid = g;
    return 0;
}

SYS(sys_getpgid) {
    struct proc *p = a0 ? proc_find(a0) : current->proc;
    return p ? p->pgid : -ESRCH;
}

SYS(sys_getpgrp) { return current->proc->pgid; }

SYS(sys_getsid) {
    struct proc *p = a0 ? proc_find(a0) : current->proc;
    return p ? p->sid : -ESRCH;
}

SYS(sys_setsid) {
    struct proc *p = current->proc, *q;
    if (p->pgid == p->pid && p->sid == p->pid) return -EPERM;
    list_for_each(q, &all_procs, all_link) if (q != p && q->pgid == p->pid) return -EPERM;
    p->sid = p->pgid = p->pid;
    p->ctty = NULL;
    return p->sid;
}

// ---- signals ------------------------------------------------------------------------------------
bool has_power_over(struct proc *p) {
    u32 e = CR.euid, u = CR.uid;
    return is_root() || e == p->cred.uid || e == p->cred.suid || u == p->cred.uid || u == p->cred.suid;
}

static bool may_signal(struct proc *p) { return (p == current->proc || pledged(PL_PROC)) && has_power_over(p); }

static struct siginfo user_info(int sig, int code) {
    struct siginfo i = { .si_signo = sig, .si_code = code };
    i.si_pid = current->proc->pid;
    i.si_uid = CR.uid;
    return i;
}

static long kill_many(int pgid, int sig, struct siginfo *si) {  // pgid 0: everything except init and the caller
    struct proc *p;
    int seen = 0, sent = 0;
    list_for_each(p, &all_procs, all_link) {
        if (p->zombie || (pgid ? p->pgid != pgid : p->pid == 1 || p == current->proc)) continue;
        seen++;
        if (may_signal(p)) {
            send_signal_proc(p, sig, si);
            sent++;
        }
    }
    return sent ? 0 : seen ? -EPERM : -ESRCH;
}

SYS(sys_kill) {
    int pid = a0, sig = a1;
    if (sig < 0 || sig > 64) return -EINVAL;
    struct siginfo si = user_info(sig, SI_USER);
    if (pid > 0) {
        struct proc *p = proc_find(pid);
        if (!p) return -ESRCH;
        if (!may_signal(p)) return -EPERM;
        return send_signal_proc(p, sig, &si);
    }
    return kill_many(pid == 0 ? current->proc->pgid : pid == -1 ? 0 : -pid, sig, &si);
}

static long tkill(int pid, int tid, int sig) {
    struct thread *t = thread_find(tid);
    if (sig < 0 || sig > 64) return -EINVAL;
    if (!t || !t->proc || (pid > 0 && t->proc->pid != pid)) return -ESRCH;
    if (!may_signal(t->proc)) return -EPERM;
    struct siginfo si = user_info(sig, SI_TKILL);
    return send_signal_thread(t, sig, &si);
}

SYS(sys_tkill) { return tkill(0, a0, a1); }
SYS(sys_tgkill) { return tkill(a0, a1, a2); }

SYS(sys_sigqueueinfo) {
    struct siginfo si;
    if (copy_from_user(&si, UP(a2), sizeof(si))) return -EFAULT;
    if (a1 > 64) return -EINVAL;
    struct proc *p = proc_find(a0);
    if (!p) return -ESRCH;
    if (!may_signal(p) || (si.si_code >= 0 && p != current->proc)) return -EPERM;
    return send_signal_proc(p, a1, &si);
}

SYS(sys_sigaction) {
    struct ksigaction n, *k;
    int s = a0;
    if (s < 1 || s > 64 || a3 != 8) return -EINVAL;
    if (a1 && (s == SIGKILL || s == SIGSTOP)) return -EINVAL;
    if (a1 && copy_from_user(&n, UP(a1), sizeof(n))) return -EFAULT;
    k = &current->proc->sig->act[s];
    if (a2 && copy_to_user(UP(a2), k, sizeof(*k))) return -EFAULT;
    if (a1) *k = n;
    return 0;
}

SYS(sys_sigprocmask) {
    u64 o = current->sigmask, n;
    if (a3 != 8) return -EINVAL;
    if (a1) {
        if (copy_from_user(&n, UP(a1), 8)) return -EFAULT;
        n &= ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));
        if (a0 == 0) current->sigmask |= n;
        else if (a0 == 1) current->sigmask &= ~n;
        else if (a0 == 2) current->sigmask = n;
        else return -EINVAL;
    }
    return a2 ? copy_to_user(UP(a2), &o, 8) : 0;
}

SYS(sys_sigreturn) { return sys_rt_sigreturn(current_regs()); }

SYS(sys_sigpending) {
    u64 m = (current->pending.mask | current->proc->pending.mask) & current->sigmask;
    return copy_to_user(UP(a0), &m, 8);
}

SYS(sys_sigsuspend) {
    u64 m;
    struct waitq q;
    waitq_init(&q);
    if (copy_from_user(&m, UP(a0), 8)) return -EFAULT;
    current->saved_sigmask = current->sigmask;
    current->restore_sigmask = true;
    current->sigmask = m & ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));
    wait_event_intr(q, false);
    return -EINTR;
}

SYS(sys_pause) {
    struct waitq q;
    waitq_init(&q);
    wait_event_intr(q, false);
    return -EINTR;
}

SYS(sys_sigaltstack) {
    struct thread *t = current;
    struct stack_t o = t->altstack, n;
    u64 sp = current_regs()->rsp;
    bool on = o.ss_size && sp - o.ss_sp < o.ss_size;
    if (!o.ss_size) o.ss_flags = SS_DISABLE;
    else if (on) o.ss_flags |= SS_ONSTACK;
    if (a0) {
        if (copy_from_user(&n, UP(a0), sizeof(n))) return -EFAULT;
        if (on) return -EPERM;
        if (n.ss_flags & SS_DISABLE) memset(&t->altstack, 0, sizeof(n));
        else {
            if (n.ss_size < 2048) return -ENOMEM;
            n.ss_flags = 0;
            t->altstack = n;
        }
    }
    return a1 ? copy_to_user(UP(a1), &o, sizeof(o)) : 0;
}

static long read_timeout(u64 u, s64 *ns) {
    struct timespec t;
    *ns = -1;
    if (!u) return 0;
    if (copy_from_user(&t, UP(u), sizeof(t))) return -EFAULT;
    if (t.tv_nsec < 0 || t.tv_nsec >= 1000000000L || t.tv_sec < 0) return -EINVAL;
    *ns = t.tv_sec > 4000000000L ? -1 : t.tv_sec * 1000000000L + t.tv_nsec;
    return 0;
}

SYS(sys_sigtimedwait) {
    u64 set;
    s64 ns;
    if (copy_from_user(&set, UP(a0), 8)) return -EFAULT;
    long e = read_timeout(a2, &ns);
    return e ? e : sys_sigtimedwait_impl(set, UP(a1), ns);
}

// ---- time ---------------------------------------------------------------------------------------
static struct timespec to_ts(u64 ns) { return (struct timespec){ ns / NSEC_PER_SEC, ns % NSEC_PER_SEC }; }

static long clock_ns(int id, s64 *out) {
    switch (id) {
    case 0:
    case 5:
    case 11: *out = realtime_ns(); return 0;
    case 1:
    case 4:
    case 6:
    case 7:
    case 9: *out = now_ns(); return 0;
    case 2: *out = current->proc->utime_ns + (now_ns() - this_cpu()->last_switch); return 0;
    case 3: *out = current->runtime_ns + (now_ns() - this_cpu()->last_switch); return 0;
    }
    if (id < 0) {
        *out = (id & 4) ? current->runtime_ns : current->proc->utime_ns;
        return 0;
    }
    return -EINVAL;
}

SYS(sys_clock_gettime) {
    s64 n;
    long e = clock_ns(a0, &n);
    if (e) return e;
    struct timespec t = to_ts(n);
    return copy_to_user(UP(a1), &t, sizeof(t));
}

SYS(sys_clock_getres) {
    struct timespec t = { 0, 1 };
    s64 n;
    long e = clock_ns(a0, &n);
    return e ? e : a1 ? copy_to_user(UP(a1), &t, sizeof(t)) : 0;
}

static long set_clock(s64 ns) {
    if (!is_root()) return -EPERM;
    if (ns < 0) return -EINVAL;
    set_realtime_ns(ns);
    rtc_write(ns / 1000000000L);
    return 0;
}

SYS(sys_clock_settime) {
    struct timespec t;
    if (a0) return -EINVAL;
    if (copy_from_user(&t, UP(a1), sizeof(t))) return -EFAULT;
    return set_clock(t.tv_sec * 1000000000L + t.tv_nsec);
}

SYS(sys_settimeofday) {
    struct timeval t;
    if (!a0) return 0;
    if (copy_from_user(&t, UP(a0), sizeof(t))) return -EFAULT;
    return set_clock(t.tv_sec * 1000000000L + t.tv_usec * 1000);
}

SYS(sys_gettimeofday) {
    s64 n = realtime_ns();
    struct timeval t = { n / 1000000000L, n % 1000000000L / 1000 };
    u32 z[2] = { 0, 0 };
    return (a0 && copy_to_user(UP(a0), &t, sizeof(t))) || (a1 && copy_to_user(UP(a1), z, 8)) ? -EFAULT : 0;
}

SYS(sys_time) {
    s64 t = realtime_ns() / 1000000000L;
    if (a0 && put_user(t, (s64 *)a0)) return -EFAULT;
    return t;
}

static long do_sleep(u64 deadline, u64 urem) {
    struct waitq q;
    waitq_init(&q);
    long r = wait_event_intr_deadline(q, false, deadline);
    if (r == -ETIMEDOUT) return 0;
    if (urem) {
        u64 n = now_ns();
        struct timespec t = to_ts(deadline > n ? deadline - n : 0);
        if (copy_to_user(UP(urem), &t, sizeof(t))) return -EFAULT;
    }
    return -EINTR;
}

SYS(sys_nanosleep) {
    s64 ns;
    long e = a0 ? read_timeout(a0, &ns) : -EFAULT;
    return e ? e : do_sleep(ns < 0 ? ~0UL >> 2 : now_ns() + ns, a1);
}

SYS(sys_clock_nanosleep) {
    s64 ns;
    long e = a2 ? read_timeout(a2, &ns) : -EFAULT;
    if (e) return e;
    if (ns < 0) return do_sleep(~0UL >> 2, 0);
    if (!(a1 & 1)) return do_sleep(now_ns() + ns, a3);
    if (a0 == 0) ns -= realtime_ns() - (s64)now_ns();
    return ns <= (s64)now_ns() ? 0 : do_sleep(ns, 0);
}

static void alarm_fire(void *a) {
    struct proc *p = a;
    if (p->alarm_interval) {
        p->alarm_deadline = MAX(p->alarm_deadline + p->alarm_interval, now_ns() + TIMER_MIN);
        timer_set(p->alarm_timer, p->alarm_deadline, alarm_fire, p);
    } else p->alarm_deadline = 0;
    send_signal_proc(p, SIGALRM, NULL);
}

static u64 alarm_left(void) {
    struct proc *p = current->proc;
    u64 n = now_ns();
    return p->alarm_deadline ? p->alarm_deadline > n ? p->alarm_deadline - n : 1 : 0;
}

static long alarm_set(u64 ns, u64 every) {
    struct proc *p = current->proc;
    if (!p->alarm_timer && !(p->alarm_timer = kzalloc(sizeof(struct ktimer)))) return -ENOMEM;
    timer_cancel(p->alarm_timer);
    p->alarm_interval = every;
    p->alarm_deadline = ns ? now_ns() + ns : 0;
    if (ns) timer_set(p->alarm_timer, p->alarm_deadline, alarm_fire, p);
    return 0;
}

SYS(sys_alarm) {
    u64 l = alarm_left();
    alarm_set((a0 & 0xffffffff) * NSEC_PER_SEC, 0);
    return DIV_ROUND_UP(l, NSEC_PER_SEC);
}

SYS(sys_getitimer) {
    s64 v[4] = { 0 };
    if (!a0) {
        u64 l = alarm_left(), i = current->proc->alarm_interval;
        v[0] = i / NSEC_PER_SEC;
        v[1] = i % NSEC_PER_SEC / 1000;
        v[2] = l / NSEC_PER_SEC;
        v[3] = l % NSEC_PER_SEC / 1000;
    }
    return copy_to_user(UP(a1), v, 32);
}

SYS(sys_setitimer) {
    s64 v[4];
    if (a2) {
        long e = sys_getitimer(a0, a2, 0, 0, 0, 0);
        if (e) return e;
    }
    if (a0) return 0;
    if (copy_from_user(v, UP(a1), 32)) return -EFAULT;
    for (int k = 0; k < 4; k += 2)
        if (v[k] < 0 || (u64)v[k + 1] >= 1000000) return -EINVAL;
    return alarm_set(
        MIN(v[2], TIMER_MAX) * NSEC_PER_SEC + v[3] * 1000, MIN(v[0], TIMER_MAX) * NSEC_PER_SEC + v[1] * 1000);
}

SYS(sys_times) {
    s64 t[4] = { current->proc->utime_ns / 10000000, 0, current->proc->child_utime_ns / 10000000, 0 };
    if (a0 && copy_to_user(UP(a0), t, 32)) return -EFAULT;
    return now_ns() / 10000000;
}

SYS(sys_getrusage) {
    struct rusage r = { 0 };
    struct proc *p = current->proc;
    u64 ns = (int)a0 == -1 ? p->child_utime_ns : a0 == 1 ? current->runtime_ns : p->utime_ns;
    r.ru_utime = (struct timeval){ ns / NSEC_PER_SEC, ns % NSEC_PER_SEC / 1000 };
    r.ru_maxrss = (int)a0 == -1 ? p->child_max_kb : p->mm->rss_peak * 4;
    r.ru_minflt = current->minflt;
    r.ru_majflt = current->majflt;
    return copy_to_user(UP(a1), &r, sizeof(r));
}

// ---- limits and system state --------------------------------------------------------------------
SYS(sys_prlimit64) {
    struct rlimit n, o;
    if (a1 > 15) return -EINVAL;
    if (a2 && copy_from_user(&n, UP(a2), sizeof(n))) return -EFAULT;
    struct proc *p = a0 ? proc_find(a0) : current->proc;
    if (!p) return -ESRCH;
    struct cred *c = &p->cred;
    if (p != current->proc && !is_root() &&
        (CR.uid != c->uid || CR.uid != c->euid || CR.uid != c->suid || CR.gid != c->gid || CR.gid != c->egid ||
            CR.gid != c->sgid))
        return -EPERM;
    if (p != current->proc && !pledged(PL_PROC)) return -EPERM;
    o = p->rlim[a1];
    if (a2) {
        if (n.cur > n.max) return -EINVAL;
        if (n.max > p->rlim[a1].max && !is_root()) return -EPERM;
        if (a1 == 7) n.max = MIN(n.max, 65536UL), n.cur = MIN(n.cur, n.max);
        p->rlim[a1] = n;
    }
    return a3 && copy_to_user(UP(a3), &o, sizeof(o)) ? -EFAULT : 0;
}

SYS(sys_getrlimit) { return sys_prlimit64(0, a0, 0, a1, 0, 0); }
SYS(sys_setrlimit) { return sys_prlimit64(0, a0, a1, 0, 0, 0); }

SYS(sys_uname) {
    struct utsname u = { 0 };
    bool lx = current->proc->abi_linux;  // unmodified toolchains probe for the system whose ABI we implement
    strlcpy(u.sysname, lx ? "Linux" : "VectraOS", 65);
    strlcpy(u.nodename, hostname, 65);
    strlcpy(u.release, lx ? "5.10.0-vectra" : VECTRA_VERSION, 65);
    strlcpy(u.version, "VectraOS " VECTRA_VERSION, 65);
    strlcpy(u.machine, "x86_64", 65);
    strlcpy(u.domainname, "(none)", 65);
    return copy_to_user(UP(a0), &u, sizeof(u));
}

SYS(sys_sethostname) {
    char n[65] = { 0 };
    if (!is_root()) return -EPERM;
    if (a1 > 64) return -EINVAL;
    if (copy_from_user(n, UP(a0), a1)) return -EFAULT;
    strlcpy(hostname, n, 65);
    return 0;
}

SYS(sys_sysinfo) {
    struct sysinfo s = { .uptime = now_ns() / NSEC_PER_SEC,
        .totalram = ram_pages,
        .freeram = free_page_count,
        .bufferram = cached_page_count,
        .procs = nr_procs,
        .mem_unit = 4096 };
    return copy_to_user(UP(a0), &s, sizeof(s));
}

SYS(sys_syslog) {
    if (a0 == 10) return 128 * KB;
    if (a0 != 2 && a0 != 3 && a0 != 4) return 0;
    char *b = vmalloc(128 * KB);
    if (!b) return -ENOMEM;
    long n = klog_read(b, MIN(a2, 128 * KB), 0);
    if (copy_to_user(UP(a1), b, n)) n = -EFAULT;
    vfree(b);
    return n;
}

SYS(sys_getrandom) { return a2 & ~7UL ? -EINVAL : random_to_user(UP(a0), MIN(a1, 0x1ffffffUL)); }

SYS(sys_reboot) {
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    if (a0 != 0xfee1dead) return -EINVAL;
    u32 c = a2;
    if (c != 0x01234567 && c != 0x4321FEDC && c != 0xCDEF0123) return c == 0 || c == 0x89ABCDEF ? 0 : -EINVAL;
    vfs_sync_all();
    kprintf("system: %s\n", c == 0x01234567 ? "restarting" : "powering off");
    struct blkdev *bd;
    list_for_each(bd, &all_blkdevs, link) if (!bd->parent && !bd->readonly) blk_flush(bd);
    run_shutdown_hooks();
    if (c == 0x01234567) machine_reboot();
    machine_poweroff();
}

// ---- VectraOS extensions ------------------------------------------------------------------------
SYS(sys_vx_proclist_) {
    struct proc *p;
    int n = 0, max = (int)a1 < 0 ? 0 : MIN((int)a1, nr_procs + 16);
    if (!pledged(PL_PROC)) return -EPERM;
    if (!max) return 0;
    struct vx_procinfo *all = vmalloc(max * sizeof(*all));  // the copy to the program may sleep, the walk must not
    if (!all) return -ENOMEM;
    list_for_each(p, &all_procs, all_link) {
        if (n >= max) break;
        struct vx_procinfo *i = all + n++;
        *i = (struct vx_procinfo){ .pid = p->pid,
            .ppid = p->parent ? p->parent->pid : 0,
            .threads = p->nthreads,
            .uid = p->cred.uid,
            .cpu_ns = p->utime_ns,
            .start_ns = p->start_ns };
        struct thread *t;
        bool run = false;
        list_for_each(t, &p->threads, proc_link) {
            if (t->state == T_RUNNING) run = true;
            i->nice = t->nice;
        }
        i->state = p->zombie ? 'Z' : p->stopped ? 'T' : run ? 'R' : 'S';
        if (p->mm) {
            i->rss = p->mm->rss * 4096;
            for (int k = 0; k < p->mm->nvma; k++) i->vsize += p->mm->vmas[k]->end - p->mm->vmas[k]->start;
        }
        strlcpy(i->name, p->name, sizeof(i->name));
    }
    int bad = copy_to_user(UP(a0), all, n * sizeof(*all));
    vfree(all);
    return bad ? -EFAULT : n;
}

SYS(sys_vx_sysstat_) {
    struct vx_sysstat *s = kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->mem_total = ram_pages * 4096;
    s->mem_free = free_page_count * 4096;
    s->mem_cached = cached_page_count * 4096;
    s->mem_anon = anon_page_count * 4096;
    s->mem_kernel = kernel_heap_pages * 4096;
    s->zram_orig = zram_orig_bytes;
    s->zram_comp = zram_comp_bytes;
    for (struct netdev *d = netdevs; d; d = d->next) {
        s->net_rx += d->rx_bytes;
        s->net_tx += d->tx_bytes;
    }
    s->disk_read = disk_read_bytes;
    s->disk_write = disk_write_bytes;
    s->uptime_ns = now_ns();
    s->ctxsw = total_ctxsw;
    s->ncpu = ncpus;
    s->nproc = nr_procs;
    s->nthread = nr_threads;
    for (int i = 0; i < ncpus; i++) {
        struct cpu *c = &cpus[i];
        u64 d = now_ns() - c->last_switch;
        s->irqs += c->irqs;
        s->cpu[i].busy_ns = c->busy_ns;
        s->cpu[i].idle_ns = c->idle_ns;
        if (c->cur == c->idle) s->cpu[i].idle_ns += d;
        else s->cpu[i].busy_ns += d;
    }
    long r = copy_to_user(UP(a0), s, sizeof(*s));
    kfree(s);
    return r;
}

static bool describe(struct blkdev *b, struct vx_blkinfo *i) {  // false: it was pulled out meanwhile
    memset(i, 0, sizeof(*i));
    strlcpy(i->name, b->name, 32);
    strlcpy(i->model, b->model, 48);
    i->sectors = b->sectors;
    i->sector_size = b->sector_size;
    i->is_part = b->parent && !b->rw;
    i->start_lba = b->start;
    memcpy(i->type_guid, b->type_guid, 16);
    memcpy(i->part_guid, b->part_guid, 16);
    strlcpy(i->label, b->label, 40);
    i->removable = b->removable;
    i->readonly = b->readonly;
    strlcpy(i->fstype, blkdev_fstype(b, i->label), 16);  // reads from the device
    if (b->dead) return false;
    if (b->parent) strlcpy(i->parent, b->parent->name, 32);
    struct super *s;
    list_for_each(s, &all_supers, link) if (s->bd == b) {
        if (s->mountpoint) d_path(s->mountpoint, i->mountpoint, 64);
        else if (s->root == root_dentry) strlcpy(i->mountpoint, "/", 64);
    }
    return true;
}

SYS(sys_vx_blklist_) {
    if (!pledged(PL_DEVICE)) return -EPERM;
    struct blkdev *b, *all[64];
    int count = 0, n = 0, e = 0;
    struct vx_blkinfo *i = kmalloc(sizeof(*i));
    if (!i) return -ENOMEM;
    list_for_each(b, &all_blkdevs, link) if (count < 64 && count < (int)a1) {
        all[count++] = b;  // collected first: devices come and go while the others are read
        b->pins++;
    }
    for (int k = 0; k < count; k++) {
        if (!e && !all[k]->dead && describe(all[k], i)) e = copy_to_user((struct vx_blkinfo *)a0 + n++, i, sizeof(*i));
        all[k]->pins--;
        blkdev_put(all[k]);
    }
    kfree(i);
    return e ? e : n;
}

SYS(sys_vx_pledge_) {
    static const struct {
        const char *n;
        u32 b;
    } names[] = { { "stdio", PL_STDIO }, { "rpath", PL_RPATH }, { "wpath", PL_WPATH }, { "inet", PL_INET },
        { "unix", PL_UNIX }, { "proc", PL_PROC }, { "exec", PL_EXEC }, { "tty", PL_TTY }, { "device", PL_DEVICE },
        { "admin", PL_ADMIN }, { "audio", PL_AUDIO }, { "camera", PL_CAMERA } };
    char *s = getname(a0);
    u32 m = 0;
    if (IS_ERR(s)) return PTR_ERR(s);
    for (char *p = s; *p;) {
        while (*p == ' ') p++;
        size_t l = 0;
        while (p[l] && p[l] != ' ') l++;
        if (!l) break;
        bool ok = false;
        for (u32 k = 0; k < ARRAY_LEN(names); k++)
            if (strlen(names[k].n) == l && !memcmp(p, names[k].n, l)) {
                m |= names[k].b;
                ok = true;
            }
        if (!ok) {
            kfree(s);
            return -EINVAL;
        }
        p += l;
    }
    kfree(s);
    current->proc->pledge &= m;
    return 0;
}

SYS(sys_vx_unveil_) {
    if (!a0) return vfs_unveil(NULL, 0);
    char *p = getname(a0), *q = getname(a1);
    int m = 0;
    if (IS_ERR(p) || IS_ERR(q)) {
        if (!IS_ERR(p)) kfree(p);
        if (!IS_ERR(q)) kfree(q);
        return -EFAULT;
    }
    for (char *c = q; *c; c++) m |= *c == 'r' ? 4 : *c == 'w' ? 2 : *c == 'x' ? 1 : *c == 'c' ? 8 : 0;
    long r = vfs_unveil(p, m);
    kfree(p);
    kfree(q);
    return r;
}

SYS(sys_vx_klog_) {
    if (!pledged(PL_ADMIN)) return -EPERM;
    char *b = vmalloc(MIN(a1, 128 * KB) + 1);
    if (!b) return -ENOMEM;
    long n = klog_read(b, MIN(a1, 128 * KB), a2);
    if (copy_to_user(UP(a0), b, n)) n = -EFAULT;
    vfree(b);
    return n;
}

static long get_secret(u64 up, u64 n, char out[256]) {
    if (n > 255) return -EINVAL;
    memset(out, 0, 256);
    return copy_from_user(out, UP(up), n);
}

SYS(sys_vx_cryptunlock_) {
    char pw[256], dev[48], map[32];
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    if (get_secret(a1, a2, pw) || strncpy_from_user(dev, UP(a0), sizeof(dev)) < 0 ||
        strncpy_from_user(map, UP(a3), sizeof(map)) < 0)
        return -EFAULT;
    long r = crypt_unlock(dev, pw, a2, map);
    memset(pw, 0, sizeof(pw));
    barrier();
    return r;
}

SYS(sys_vx_cryptformat_) {
    char pw[256], dev[48];
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    if (get_secret(a1, a2, pw) || strncpy_from_user(dev, UP(a0), sizeof(dev)) < 0) return -EFAULT;
    long r = crypt_format(dev, pw, a2);
    memset(pw, 0, sizeof(pw));
    barrier();
    return r;
}

SYS(sys_vx_cryptchpass_) {
    char o[256], n[256], dev[48];
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    if (strncpy_from_user(dev, UP(a0), sizeof(dev)) < 0 || strncpy_from_user(o, UP(a1), 256) < 0 ||
        strncpy_from_user(n, UP(a2), 256) < 0)
        return -EFAULT;
    long r = crypt_change_pass(dev, o, n);
    memset(o, 0, 256);
    memset(n, 0, 256);
    barrier();
    return r;
}

SYS(sys_vx_cryptlock_) {
    char m[32];
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    return strncpy_from_user(m, UP(a0), sizeof(m)) < 0 ? -EFAULT : crypt_lock(m);
}

SYS(sys_vx_loop_) {
    if (!is_root() || !pledged(PL_ADMIN)) return -EPERM;
    return a0 == 0 ? loop_attach(a1, a2) : a0 == 1 ? loop_detach(a1) : -EINVAL;
}

SYS(sys_vx_rescan_) {
    char d[48];
    if (!is_root()) return -EPERM;
    if (strncpy_from_user(d, UP(a0), sizeof(d)) < 0) return -EFAULT;
    struct blkdev *b = blkdev_find(d);
    if (!b) return -ENODEV;
    b->pins++;
    long r = blkdev_scan_partitions(b);
    b->pins--;
    blkdev_put(b);
    return r;
}

SYS(sys_vx_kdf_) {
    char pw[256];
    u8 salt[16], out[32];
    if (get_secret(a0, a1, pw) || copy_from_user(salt, UP(a2), 16)) return -EFAULT;
    long r = argon2id(pw, a1, salt, 16, 16384, 3, out, 32);
    memset(pw, 0, sizeof(pw));
    barrier();
    if (!r) r = copy_to_user(UP(a3), out, 32);
    memset(out, 0, 32);
    barrier();
    return r;
}
