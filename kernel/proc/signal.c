// SPDX-License-Identifier: GPL-3.0-or-later
// POSIX signals with Linux-compatible user stack frames.
#include "drivers.h"
#include "fs.h"

#define KILLSTOP (SIGBIT(SIGKILL) | SIGBIT(SIGSTOP))
#define STOPSET  (SIGBIT(SIGSTOP) | SIGBIT(SIGTSTP) | SIGBIT(SIGTTIN) | SIGBIT(SIGTTOU))
#define IGNSET   (SIGBIT(SIGCHLD) | SIGBIT(SIGCONT) | SIGBIT(SIGURG) | SIGBIT(SIGWINCH))

void sigqueue_init(struct sigqueue *q) {
    q->mask = 0;
    list_init(&q->items);
}

void sigqueue_flush(struct sigqueue *q) {
    struct pending_sig *p, *t;
    list_for_each_safe(p, t, &q->items, link) {
        list_del(&p->link);
        kfree(p);
    }
    q->mask = 0;
}

static void queue_drop(struct sigqueue *q, u64 set) {
    struct pending_sig *p, *t;
    list_for_each_safe(p, t, &q->items, link) if (SIGBIT(p->info.si_signo) & set) {
        list_del(&p->link);
        kfree(p);
    }
    q->mask &= ~set;
}

static void queue_add(struct sigqueue *q, int sig, const struct siginfo *info) {
    if ((q->mask & SIGBIT(sig)) && sig < 32) return;  // standard signals coalesce
    struct pending_sig *p = kzalloc(sizeof(*p));
    if (p) {
        if (info) p->info = *info;
        p->info.si_signo = sig;
        list_add_tail(&q->items, &p->link);
    }
    q->mask |= SIGBIT(sig);
    signalfd_wake();
}

static int queue_take(struct sigqueue *q, u64 allowed, struct siginfo *info) {
    u64 m = q->mask & allowed;
    if (!m) return 0;
    int sig = (m & (KILLSTOP | SIGBIT(SIGSEGV) | SIGBIT(SIGBUS) | SIGBIT(SIGFPE) | SIGBIT(SIGILL)))
        ? __builtin_ctzl(m & (KILLSTOP | SIGBIT(SIGSEGV) | SIGBIT(SIGBUS) | SIGBIT(SIGFPE) | SIGBIT(SIGILL))) + 1
        : __builtin_ctzl(m) + 1;
    memset(info, 0, sizeof(*info));
    info->si_signo = sig;
    struct pending_sig *p, *t;
    bool taken = false, more = false;
    list_for_each_safe(p, t, &q->items, link) {
        if (p->info.si_signo != sig) continue;
        if (taken) {
            more = true;
            break;
        }
        *info = p->info;
        list_del(&p->link);
        kfree(p);
        taken = true;
    }
    if (!more) q->mask &= ~SIGBIT(sig);
    return sig;
}

int signal_take(u64 set, struct siginfo *info) {
    int sig = queue_take(&current->pending, set, info);
    return sig ? sig : queue_take(&current->proc->pending, set, info);
}

bool signal_pending(struct thread *t) {
    if (!t->proc) return false;
    return ((t->pending.mask | t->proc->pending.mask) & (~t->sigmask | KILLSTOP)) || t->proc->exiting;
}

bool being_ended(struct thread *t) {
    return t->proc && (t->proc->exiting || (t->proc->pending.mask & SIGBIT(SIGKILL)));
}

static bool sig_ignored(struct proc *p, int sig) {
    u64 h = p->sig->act[sig].handler;
    if (p->pid == 1 && h == SIG_DFL) return true;  // init only gets signals it asked for: nobody can stop or end it
    if (SIGBIT(sig) & KILLSTOP) return false;
    return h == SIG_IGN || (h == SIG_DFL && (SIGBIT(sig) & IGNSET));
}

static void nudge(struct thread *t, bool kill) {
    if (kill) sched_hurry(t);
    if (kill && t->state == T_STOPPED) t->state = T_SLEEP;
    if (t->state == T_SLEEP_INTR || (kill && (t->state == T_SLEEP || t->state == T_SLEEP_KILL))) thread_wake(t);
    else if (t->on_cpu && t != current) lapic_ipi(cpus[t->last_cpu].lapic, VEC_RESCHED);
}

static void proc_continue(struct proc *p) {
    if (!p->stopped) return;
    p->stopped = false;
    p->cont_pending = true;
    struct thread *t;
    list_for_each(t, &p->threads, proc_link) if (t->state == T_STOPPED) {
        t->state = T_SLEEP;
        thread_wake(t);
    }
    if (p->parent) wake_all(&p->parent->child_wait);
}

int send_signal_proc(struct proc *p, int sig, const struct siginfo *info) {
    if (!sig || p->zombie) return 0;
    struct thread *t, *pick = NULL;
    if (p->pid == 1 && SIGBIT(sig) & KILLSTOP) return 0;
    if (sig == SIGCONT || sig == SIGKILL) {
        queue_drop(&p->pending, STOPSET);
        list_for_each(t, &p->threads, proc_link) queue_drop(&t->pending, STOPSET);
        proc_continue(p);
    } else if (SIGBIT(sig) & STOPSET) {
        queue_drop(&p->pending, SIGBIT(SIGCONT));
    }
    list_for_each(t, &p->threads, proc_link) if (!(t->sigmask & SIGBIT(sig)) && (!pick || t->state == T_SLEEP_INTR))
        pick = t;
    if (sig_ignored(p, sig) && pick) return 0;
    queue_add(&p->pending, sig, info);
    if (sig == SIGKILL) {
        list_for_each(t, &p->threads, proc_link) nudge(t, true);
    } else if (pick) nudge(pick, false);
    return 0;
}

int send_signal_thread(struct thread *t, int sig, const struct siginfo *info) {
    if (!sig || !t->proc) return 0;
    if (sig == SIGKILL || sig == SIGCONT || (SIGBIT(sig) & STOPSET)) return send_signal_proc(t->proc, sig, info);
    if (sig_ignored(t->proc, sig) && !(t->sigmask & SIGBIT(sig))) return 0;
    queue_add(&t->pending, sig, info);
    if (!(t->sigmask & SIGBIT(sig))) nudge(t, false);
    return 0;
}

int send_signal_pgrp(int pgid, int sig, const struct siginfo *info) {
    struct proc *p;
    int n = 0;
    list_for_each(p, &all_procs, all_link) if (p->pgid == pgid && !p->zombie) {
        send_signal_proc(p, sig, info);
        n++;
    }
    return n ? 0 : -ESRCH;
}

static bool worth_a_line(void) {  // a program that crashes again and again must not push everything else out of the log
    static u64 since;
    static int n;
    u64 now = now_ns();
    if (now - since > 10 * NSEC_PER_SEC) {
        if (n > 10) kprintf("%d more programs were ended by a signal\n", n - 10);
        since = now;
        n = 0;
    }
    return ++n <= 10;
}

void force_signal(int sig, int code, u64 addr) {
    struct thread *t = current;
    struct ksigaction *a = &t->proc->sig->act[sig];
    struct siginfo si = { .si_signo = sig, .si_code = code };
    si.si_addr = addr;
    if ((t->sigmask & SIGBIT(sig)) || a->handler == SIG_IGN) {
        a->handler = SIG_DFL;
        t->sigmask &= ~SIGBIT(sig);
    }
    if (a->handler == SIG_DFL && worth_a_line()) {
        struct regs *r = (struct regs *)((u64)t->kstack - sizeof(*r));
        kprintf(
            "%s[%d]: signal %d at rip=%lx addr=%lx rsp=%lx\n", t->proc->name, t->proc->pid, sig, r->rip, addr, r->rsp);
    }
    queue_add(&t->pending, sig, &si);
}

// ---- delivery -----------------------------------------------------------------------------------
struct rt_sigframe {
    u64 restorer;
    struct ucontext uc;
    struct siginfo info;
};

static bool setup_frame(struct regs *r, int sig, struct ksigaction *a, struct siginfo *info) {
    struct thread *t = current;
    u64 sp = r->rsp - 128;  // keep clear of the red zone
    bool onstack = t->altstack.ss_size && r->rsp - t->altstack.ss_sp < t->altstack.ss_size;
    if ((a->flags & SA_ONSTACK) && t->altstack.ss_size && !(t->altstack.ss_flags & SS_DISABLE) && !onstack)
        sp = t->altstack.ss_sp + t->altstack.ss_size;
    u32 xs = cpu_feat.xsave_size;
    u64 fp = (sp - xs - 4) & ~63UL;
    u64 frame = ((fp - sizeof(struct rt_sigframe)) & ~15UL) - 8;  // rsp+8 is 16-byte aligned at handler entry
    fpu_save(t->fpu);
    u32 *sw = (u32 *)((u8 *)t->fpu + 464);  // software-reserved bytes describe the extended area
    u32 saved[4];
    memcpy(saved, sw, 16);
    if (cpu_feat.xsave) {
        sw[0] = 0x46505853;
        sw[1] = xs + 4;
        *(u64 *)&sw[2] = cpu_feat.xcr0;
        sw[4] = xs;
    }
    int bad = copy_to_user((void *)fp, t->fpu, xs);
    memcpy(sw, saved, 16);
    sw[4] = 0;
    u32 magic2 = 0x46505845;
    bad |= copy_to_user((void *)(fp + xs), &magic2, 4);
    struct rt_sigframe f;
    memset(&f, 0, sizeof(f));
    f.restorer = a->restorer;
    f.info = *info;
    f.uc.uc_flags = cpu_feat.xsave ? 7 : 6;
    f.uc.uc_stack = t->altstack;
    if (!t->altstack.ss_size) f.uc.uc_stack.ss_flags = SS_DISABLE;
    else if (onstack) f.uc.uc_stack.ss_flags |= SS_ONSTACK;
    f.uc.uc_sigmask = t->restore_sigmask ? t->saved_sigmask : t->sigmask;
    struct sigcontext *m = &f.uc.uc_mcontext;
    m->r8 = r->r8;
    m->r9 = r->r9;
    m->r10 = r->r10;
    m->r11 = r->r11;
    m->r12 = r->r12;
    m->r13 = r->r13;
    m->r14 = r->r14;
    m->r15 = r->r15;
    m->rdi = r->rdi;
    m->rsi = r->rsi;
    m->rbp = r->rbp;
    m->rbx = r->rbx;
    m->rdx = r->rdx;
    m->rax = r->rax;
    m->rcx = r->rcx;
    m->rsp = r->rsp;
    m->rip = r->rip;
    m->rflags = r->rflags;
    m->cs = USER_CS;
    m->ss = USER_DS;
    m->fpstate = fp;
    m->oldmask = f.uc.uc_sigmask;
    if (sig == SIGSEGV || sig == SIGBUS) {
        m->cr2 = info->si_addr;
        m->trapno = 14;
        m->err = r->orig_rax & 0x1f;
    }
    bad |= copy_to_user((void *)frame, &f, sizeof(f));
    if (bad) return false;
    r->rdi = sig;
    r->rsi = frame + offsetof(struct rt_sigframe, info);
    r->rdx = frame + offsetof(struct rt_sigframe, uc);
    r->rax = 0;
    r->rsp = frame;
    r->rip = a->handler;
    r->rflags &= ~0x500UL;  // clear TF and DF
    r->cs = USER_CS;
    r->ss = USER_DS;
    return true;
}

long sys_rt_sigreturn(struct regs *r) {
    struct thread *t = current;
    struct ucontext uc;
    if (copy_from_user(&uc, (void *)(r->rsp - 8 + offsetof(struct rt_sigframe, uc)), sizeof(uc))) goto bad;
    struct sigcontext *m = &uc.uc_mcontext;
    if (m->fpstate) {
        // Not straight into t->fpu: the copy can wait for a page, and then the registers of this moment are saved
        // there.
        u8 *k = kmalloc(MAX(cpu_feat.xsave_size, 1024u));
        if (!k || copy_from_user(k, (void *)m->fpstate, cpu_feat.xsave_size)) {
            kfree(k);
            goto bad;
        }
        memset(k + 464, 0, 48);
        *(u32 *)(k + 24) &= 0xffbf;  // reserved MXCSR bits would fault in XRSTOR
        if (cpu_feat.xsave) {
            *(u64 *)(k + 512) &= cpu_feat.xcr0;
            memset(k + 520, 0, 56);
        }
        cli();
        void *old = t->fpu;
        t->fpu = k;
        fpu_restore(k);
        sti();
        kfree(old);
    }
    r->r8 = m->r8;
    r->r9 = m->r9;
    r->r10 = m->r10;
    r->r11 = m->r11;
    r->r12 = m->r12;
    r->r13 = m->r13;
    r->r14 = m->r14;
    r->r15 = m->r15;
    r->rdi = m->rdi;
    r->rsi = m->rsi;
    r->rbp = m->rbp;
    r->rbx = m->rbx;
    r->rdx = m->rdx;
    r->rax = m->rax;
    r->rcx = m->rcx;
    r->rsp = m->rsp;
    r->rip = m->rip;
    r->rflags = (m->rflags & 0x240dd5) | 0x202;
    r->cs = USER_CS;
    r->ss = USER_DS;
    t->sigmask = uc.uc_sigmask & ~KILLSTOP;
    t->restore_sigmask = false;
    t->syscall_nr = -1;  // rax is restored verbatim, never "restarted"
    return r->rax;

bad:
    force_signal(SIGSEGV, SI_KERNEL, 0);
    return 0;
}

long sys_sigtimedwait_impl(u64 set, struct siginfo *uinfo, s64 timeout) {
    struct thread *t = current;
    struct siginfo si;
    int sig = 0;
    u64 old = t->sigmask, deadline = timeout < 0 ? 0 : now_ns() + timeout;
    struct waitq q;
    waitq_init(&q);
    set &= ~KILLSTOP;
    t->sigmask = old & ~set;  // so that a matching signal wakes this thread
    for (;;) {
        if ((sig = signal_take(set, &si))) break;
        if (timeout == 0) {
            sig = -EAGAIN;
            break;
        }
        long e = __wait_event(q, false, T_SLEEP_INTR, deadline);
        if (e == -ETIMEDOUT) timeout = 0;  // one last look
        else if (!((t->pending.mask | t->proc->pending.mask) & set)) {
            sig = -EINTR;
            break;
        }
    }
    t->sigmask = old;
    if (sig > 0 && uinfo && copy_to_user(uinfo, &si, sizeof(si))) return -EFAULT;
    return sig;
}

static void do_stop(int sig) {
    struct proc *p = current->proc;
    if (!p->stopped) {
        p->stopped = true;
        p->stop_reported = false;
        p->stop_sig = sig;
        if (p->parent) {
            if (!(p->parent->sig->act[SIGCHLD].flags & SA_NOCLDSTOP)) {
                struct siginfo si = { .si_signo = SIGCHLD, .si_code = 5 };
                si.si_pid = p->pid;
                si.si_status = sig;
                send_signal_proc(p->parent, SIGCHLD, &si);
            }
            wake_all(&p->parent->child_wait);
        }
        struct thread *t;
        list_for_each(t, &p->threads, proc_link) if (t != current) nudge(t, false);
    }
}

bool deliver_signals(struct regs *r) {
    struct thread *t = current;
    struct proc *p = t->proc;
    for (;;) {
        if (p->exiting) thread_exit(0);
        if (p->stopped && !((t->pending.mask | p->pending.mask) & SIGBIT(SIGKILL))) {
            t->state = T_STOPPED;
            schedule();
            continue;
        }
        struct siginfo info;
        int sig = queue_take(&t->pending, ~t->sigmask | KILLSTOP, &info);
        if (!sig) sig = queue_take(&p->pending, ~t->sigmask | KILLSTOP, &info);
        if (!sig) break;
        struct ksigaction a = p->sig->act[sig];
        if (sig == SIGKILL) proc_exit_group(SIGKILL);
        if (sig == SIGSTOP) {
            do_stop(sig);
            continue;
        }
        if (a.handler == SIG_IGN) continue;
        if (a.handler == SIG_DFL) {
            if ((SIGBIT(sig) & IGNSET) || p->pid == 1) continue;
            if (SIGBIT(sig) & STOPSET) {
                do_stop(sig);
                continue;
            }
            proc_exit_group(sig);
        }
        if (t->syscall_nr >= 0 && (long)r->rax == -ERESTARTSYS) {
            if (a.flags & SA_RESTART) {
                r->rax = t->syscall_nr;
                r->rip -= 2;
            } else r->rax = -EINTR;
        }
        t->syscall_nr = -1;
        if (!setup_frame(r, sig, &a, &info)) {
            if (sig == SIGSEGV) proc_exit_group(SIGSEGV);
            p->sig->act[SIGSEGV].handler = SIG_DFL;
            force_signal(SIGSEGV, SI_KERNEL, 0);
            continue;
        }
        t->sigmask |= a.mask & ~KILLSTOP;
        if (!(a.flags & SA_NODEFER)) t->sigmask |= SIGBIT(sig);
        if (a.flags & SA_RESETHAND) p->sig->act[sig].handler = SIG_DFL;
        t->restore_sigmask = false;
        return true;
    }
    bool changed = false;
    if (t->restore_sigmask) {
        t->sigmask = t->saved_sigmask;
        t->restore_sigmask = false;
    }
    if (t->syscall_nr >= 0 && (long)r->rax == -ERESTARTSYS) {
        r->rax = t->syscall_nr;
        r->rip -= 2;
        changed = true;
    }
    t->syscall_nr = -1;
    return changed;
}

void exit_to_user(struct regs *r) {
    cli();
    for (;;) {
        struct cpu *c = this_cpu();
        struct thread *t = c->cur;
        // The processor refuses to go to such an address, but only when the kernel has let go of everything already.
        bool astray = r->rip >= USER_TOP;
        bool sig = signal_pending(t) || t->restore_sigmask || t->proc->stopped || astray ||
            (t->syscall_nr >= 0 && (long)r->rax == -ERESTARTSYS);
        if (!sig && !c->need_resched) break;
        if (!c->bkl_held) bkl_lock();
        if (c->need_resched) schedule();
        if (astray) force_signal(SIGSEGV, SI_KERNEL, 0);
        if (sig) {
            sti();
            deliver_signals(r);
            cli();
        }
    }
    if (this_cpu()->bkl_held) bkl_unlock();
}

void user_thread_begin(struct regs *r) {
    struct thread *t = current;
    if (t->set_tid) {
        sti();
        put_user(t->tid, (int *)t->set_tid);
        cli();
    }
    exit_to_user(r);
}
