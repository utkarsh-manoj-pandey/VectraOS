// SPDX-License-Identifier: GPL-3.0-or-later
// The big kernel lock, the fair scheduler, wait queues, sleeping mutexes and timers.
#include "drivers.h"
#include "fs.h"

struct list all_procs = LIST_INIT(all_procs), all_threads = LIST_INIT(all_threads);
int nr_procs, nr_threads, max_threads;
u64 total_ctxsw;
static struct list runq = LIST_INIT(runq);  // runnable threads that are not on a CPU
static u64 min_vruntime;
#define SLICE_NS (4 * NSEC_PER_MSEC)

void switch_context(u64 *save, u64 next);
void user_thread_start(void);
void kernel_thread_start(void);

// ---- big kernel lock (ticket lock) --------------------------------------------------------------
static volatile u32 bkl_next, bkl_serving;

void bkl_lock(void) {
    u64 f = irq_save();
    struct cpu *c = this_cpu();
    BUG_ON(c->bkl_held);
    u32 t = __atomic_fetch_add(&bkl_next, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&bkl_serving, __ATOMIC_ACQUIRE) != t) {
        if (c->tlb_want != c->tlb_done) tlb_ipi();  // the lock holder may be waiting for us
        if (READ_ONCE(panicking))
            for (;;) asm volatile("cli; hlt");
        cpu_relax();
    }
    c->bkl_held = 1;
    irq_restore(f);
}

void bkl_unlock(void) {
    u64 f = irq_save();
    this_cpu()->bkl_held = 0;
    __atomic_store_n(&bkl_serving, bkl_serving + 1, __ATOMIC_RELEASE);
    irq_restore(f);
}

bool bkl_enter(void) {
    if (this_cpu()->bkl_held) return false;
    bkl_lock();
    return true;
}

// ---- run queue ----------------------------------------------------------------------------------
static const u16 nice_weight[40] = { 65535, 65535, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916, 9548, 7620,
    6100, 4904, 3906, 3121, 2501, 1991, 1586, 1277, 1024, 820, 655, 526, 423, 335, 272, 215, 172, 137, 110, 87, 70, 56,
    45, 36, 29, 23, 18, 15 };

static void enqueue(struct thread *t) {
    BUG_ON(t->on_rq);
    t->on_rq = 1;
    list_add_tail(&runq, &t->run_link);
}

static void account(struct cpu *c, u64 now) {
    struct thread *t = c->cur;
    u64 d = now - c->last_switch;
    c->last_switch = now;
    if (t == c->idle) {
        c->idle_ns += d;
        return;
    }
    c->busy_ns += d;
    t->runtime_ns += d;
    if (t->proc) t->proc->utime_ns += d;
    t->vruntime += d * 1024 / nice_weight[t->nice + 20];
}

static void program_timer(struct cpu *c, u64 now) {
    u64 next = now + (c->cur == c->idle ? 1000 * NSEC_PER_MSEC : list_empty(&runq) ? 10 * NSEC_PER_MSEC : SLICE_NS);
    if (!list_empty(&c->timers)) next = MIN(next, list_first(&c->timers, struct ktimer, link)->expires);
    lapic_timer_oneshot(next > now ? next - now : 0);
}

static struct thread *pick_next(struct cpu *c) {
    struct thread *t, *best = NULL;
    u64 bv = ~0UL;
    list_for_each(t, &runq, run_link) {
        if (!(t->affinity >> c->id & 1)) continue;
        u64 v = t->vruntime + (t->last_cpu == c->id ? 0 : NSEC_PER_MSEC / 2);  // mild cache affinity
        if (v < bv) {
            bv = v;
            best = t;
        }
    }
    if (best) {
        list_del(&best->run_link);
        best->on_rq = 0;
        if (best->vruntime > min_vruntime) min_vruntime = best->vruntime;
    }
    return best;
}

// Find a CPU for a newly runnable thread: an idle one if possible, otherwise preempt whoever has had the most time.
static void kick_cpu(struct thread *t) {
    struct cpu *me = this_cpu(), *target = NULL;
    if (me->is_idle && (t->affinity >> me->id & 1)) {
        me->is_idle = 0;
        return;
    }
    if (cpus[t->last_cpu].is_idle && (t->affinity >> t->last_cpu & 1)) target = &cpus[t->last_cpu];
    for (int i = 0; i < ncpus && !target; i++)
        if (cpus[i].is_idle && (t->affinity >> i & 1)) target = &cpus[i];
    if (target) {
        target->is_idle = 0;
    } else {
        u64 worst = t->vruntime + NSEC_PER_MSEC;
        for (int i = 0; i < ncpus; i++) {
            if (!(t->affinity >> i & 1) || !cpus[i].online || cpus[i].need_resched || !cpus[i].cur) continue;
            u64 v = cpus[i].cur->vruntime + (now_ns() - cpus[i].last_switch);
            if (v > worst) {
                worst = v;
                target = &cpus[i];
            }
        }
        if (!target) return;
        target->need_resched = 1;
    }
    if (target != me) lapic_ipi(target->lapic, VEC_RESCHED);
}

void thread_wake(struct thread *t) {
    u64 f = irq_save();
    if (t->state == T_SLEEP || t->state == T_SLEEP_INTR || t->state == T_SLEEP_KILL) {
        t->state = T_RUNNING;
        if (!t->on_cpu && !t->on_rq) {
            u64 floor = min_vruntime > 6 * NSEC_PER_MSEC ? min_vruntime - 6 * NSEC_PER_MSEC : 0;
            if (t->vruntime < floor) t->vruntime = floor;  // sleepers get a head start, not unlimited credit
            enqueue(t);
            kick_cpu(t);
        }
    }
    irq_restore(f);
}

static void thread_free(struct thread *t) {
    sigqueue_flush(&t->pending);  // sent to it while it was closing its files
    kstack_free(t->kstack);
    kfree(t->fpu);
    list_del(&t->all_link);
    nr_threads--;
    kfree(t);
}

void sched_finish_switch(void) {
    struct cpu *c = this_cpu();
    struct thread *p = c->prev;
    c->prev = NULL;
    if (!p) return;
    p->on_cpu = 0;
    if (p->state == T_DEAD) thread_free(p);
}

void schedule(void) {
    u64 f = irq_save();
    struct cpu *c = this_cpu();
    struct thread *prev = c->cur, *next;
    BUG_ON(!c->bkl_held);
    BUG_ON(c->fpu_depth);
    u64 now = now_ns();
    account(c, now);
    c->need_resched = 0;
    if (prev != c->idle && prev->state == T_RUNNING) enqueue(prev);
    next = pick_next(c);
    if (!next) next = c->idle;
    if (next != prev) {
        c->ctxsw++;
        total_ctxsw++;
        c->cur = next;
        c->prev = prev;
        next->on_cpu = 1;
        next->last_cpu = c->id;
        c->kstack_top = c->tss.rsp[0] = (u64)next->kstack;
        if (prev->fpu) fpu_save(prev->fpu);
        if (next->fpu) fpu_restore(next->fpu);
        if (next->proc) {
            wrmsr(MSR_FS_BASE, next->fs_base);
            wrmsr(MSR_KERNEL_GS_BASE, next->gs_base);
        }
        mm_activate(next->proc ? next->proc->mm : NULL);
        program_timer(c, now);
        switch_context(&prev->ksp, next->ksp);
        sched_finish_switch();  // possibly on a different CPU by now
    } else {
        program_timer(c, now);
    }
    irq_restore(f);
}

static void wake_timer_fn(void *arg) { thread_wake(arg); }

void schedule_until(u64 deadline) {
    if (!deadline) {
        schedule();
        return;
    }
    struct ktimer t = { .active = false };
    timer_set(&t, deadline, wake_timer_fn, current);
    schedule();
    timer_cancel(&t);
}

void yield(void) { schedule(); }

bool breathe(void) {
    if (this_cpu()->need_resched) schedule();
    else if (bkl_next - bkl_serving > 1) {
        bkl_unlock();
        bkl_lock();
    }
    return current->kernel_io || !being_ended(current);  // what the kernel itself reads and writes is always finished
}

void ksleep_ns(u64 ns) {
    u64 end = now_ns() + ns;
    while (now_ns() < end) {
        current->state = T_SLEEP;
        schedule_until(end);
    }
}

void sched_tick(void) {
    struct cpu *c = this_cpu();
    u64 now = now_ns();
    while (!list_empty(&c->timers)) {
        struct ktimer *t = list_first(&c->timers, struct ktimer, link);
        if (t->expires > now) break;
        list_del(&t->link);
        t->active = false;
        t->fn(t->arg);
    }
    account(c, now);
    if (c->cur != c->idle && !list_empty(&runq)) {
        struct thread *t;
        list_for_each(t, &runq, run_link) if ((t->affinity >> c->id & 1) && t->vruntime < c->cur->vruntime) {
            c->need_resched = 1;
            break;
        }
    }
    program_timer(c, now);
}

void __noreturn idle_loop(void) {  // entered with the BKL held
    for (;;) {
        cli();
        struct cpu *c = this_cpu();
        struct thread *t;
        bool work = false;
        list_for_each(t, &runq, run_link) if (t->affinity >> c->id & 1) {
            work = true;
            break;
        }
        if (work) {
            schedule();
            continue;
        }
        c->is_idle = 1;
        account(c, now_ns());
        program_timer(c, now_ns());
        bkl_unlock();
        asm volatile("sti; hlt; cli" ::: "memory");
        bkl_lock();
        c->is_idle = 0;
    }
}

void sched_set_nice(struct thread *t, int n) { t->nice = n < -20 ? -20 : n > 19 ? 19 : n; }

void sched_hurry(struct thread *t) {
    t->nice = MIN(t->nice, 0);
    t->vruntime = MIN(t->vruntime, min_vruntime);
}

// ---- threads ------------------------------------------------------------------------------------
static int next_tid = 2;  // 1 is reserved for init

static bool id_used(int id) {  // also as the number of a group or session whose first process has ended
    struct proc *p;
    list_for_each(p, &all_procs, all_link) if (p->pid == id || p->pgid == id || p->sid == id) return true;
    return thread_find(id) != NULL;
}

static int alloc_tid(void) {
    for (;;) {
        int id = next_tid++;
        if (next_tid > 99999) next_tid = 300;
        if (!id_used(id)) return id;
    }
}

struct thread *thread_alloc(const char *name) {
    struct thread *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->kstack = kstack_alloc();
    if (!t->kstack) {
        kfree(t);
        return NULL;
    }
    t->tid = alloc_tid();
    t->affinity = ~0UL;
    t->vruntime = min_vruntime;
    t->syscall_nr = -1;
    t->state = T_SLEEP;
    t->last_cpu = this_cpu()->id;
    sigqueue_init(&t->pending);
    list_init(&t->run_link);
    list_init(&t->proc_link);
    list_init(&t->futex_link);
    strlcpy(t->name, name, sizeof(t->name));
    list_add_tail(&all_threads, &t->all_link);
    nr_threads++;
    return t;
}

void thread_start(struct thread *t) { thread_wake(t); }

struct thread *kthread_create(void (*fn)(void *), void *arg, const char *name) {
    struct thread *t = thread_alloc(name);
    if (!t) panic("cannot create kernel thread %s", name);
    u64 *sp = (u64 *)((u64)t->kstack - 16);
    *--sp = (u64)kernel_thread_start;
    // rbp, rbx
    *--sp = 0;
    *--sp = 0;
    // r12, r13
    *--sp = (u64)fn;
    *--sp = (u64)arg;
    // r14, r15
    *--sp = 0;
    *--sp = 0;
    t->ksp = (u64)sp;
    t->sigmask = ~0UL;
    if (fn) thread_start(t);  // idle threads are adopted by their CPU instead
    return t;
}

struct thread *thread_find(int tid) {
    struct thread *t;
    list_for_each(t, &all_threads, all_link) if (t->tid == tid) return t;
    return NULL;
}

struct proc *proc_find(int pid) {
    struct proc *p;
    list_for_each(p, &all_procs, all_link) if (p->pid == pid) return p;
    return NULL;
}

void sched_init_ap(void) {
    struct cpu *c = this_cpu();
    list_init(&c->timers);
    c->cur = c->idle;
    c->idle->on_cpu = 1;
    c->idle->state = T_RUNNING;
    c->idle->last_cpu = c->id;
    c->kstack_top = c->tss.rsp[0] = (u64)c->idle->kstack;
    c->last_switch = now_ns();
}

void sched_init(void) {
    max_threads = CLAMP(ram_pages / 64, 512UL, 8000UL);  // their stacks may take an eighth of the memory
    cpus[0].idle = kthread_create(NULL, NULL, "idle");
    cpus[0].idle->tid = 0;
    next_tid = 2;
    sched_init_ap();
    cpus[0].online = 1;
}

// ---- wait queues --------------------------------------------------------------------------------
void waitq_add(struct waitq *q, struct wait_entry *e) {
    u64 f = irq_save();
    list_add_tail(&q->head, &e->link);
    irq_restore(f);
}

void waitq_remove(struct wait_entry *e) {
    u64 f = irq_save();
    list_del(&e->link);
    irq_restore(f);
}

void wake_poll(struct waitq *q, u32 key) {
    u64 f = irq_save();
    struct wait_entry *e, *t;
    list_for_each_safe(e, t, &q->head, link) {
        if (e->func) e->func(e, key);
        else thread_wake(e->t);
    }
    irq_restore(f);
}

void wake_all(struct waitq *q) { wake_poll(q, ~0u); }

void wake_one(struct waitq *q) {
    u64 f = irq_save();
    struct wait_entry *e, *t;
    list_for_each_safe(e, t, &q->head, link) {
        if (e->func) {
            e->func(e, ~0u);
            continue;
        }
        if (e->t->state == T_RUNNING) continue;
        thread_wake(e->t);
        break;
    }
    irq_restore(f);
}

// ---- mutex --------------------------------------------------------------------------------------
void mutex_init(struct mutex *m) {
    m->locked = 0;
    m->owner = NULL;
    waitq_init(&m->wq);
}

bool mutex_trylock(struct mutex *m) {
    if (m->locked) return false;
    m->locked = 1;
    m->owner = current;
    return true;
}

void mutex_lock(struct mutex *m) {
    if (mutex_trylock(m)) return;
    BUG_ON(m->owner == current);
    wait_event(m->wq, mutex_trylock(m));
}

void mutex_unlock(struct mutex *m) {
    m->locked = 0;
    m->owner = NULL;
    wake_one(&m->wq);
}

// ---- timers -------------------------------------------------------------------------------------
void timer_set(struct ktimer *t, u64 expires, void (*fn)(void *), void *arg) {
    u64 f = irq_save();
    if (t->active) list_del(&t->link);
    struct cpu *c = this_cpu();
    t->expires = expires;
    t->fn = fn;
    t->arg = arg;
    t->active = true;
    t->cpu = c->id;
    struct list *at = c->timers.prev;
    while (at != &c->timers && list_entry(at, struct ktimer, link)->expires > expires) at = at->prev;
    list_insert(&t->link, at, at->next);
    if (at == &c->timers) {
        u64 now = now_ns();
        lapic_timer_oneshot(expires > now ? expires - now : 0);
    }
    irq_restore(f);
}

bool timer_cancel(struct ktimer *t) {
    u64 f = irq_save();
    bool was = t->active;
    if (was) {
        list_del(&t->link);
        t->active = false;
    }
    irq_restore(f);
    return was;
}
