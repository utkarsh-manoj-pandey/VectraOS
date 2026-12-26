// SPDX-License-Identifier: GPL-3.0-or-later
// Threads of the program that is being run, for all three languages. They take turns inside one thread of the system: a
// turn ends when the thread waits for something, sleeps, ends, or has gone round in loops for a while. So nothing in
// the interpreter needs a lock, and a program that has blocked itself can be told so. Every thread has a stack for C
// and one for values; the collector looks at all of them.
#include "micro.h"
#include <errno.h>
#include <sys/mman.h>
#include <time.h>
#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/common_interface_defs.h>
#endif

#define C_SIZE ((size_t)8 << 20)  // only what is used takes memory
#define V_SIZE ((size_t)1 << 20)
#define TURN   30000  // rounds of loops
enum { READY, WAITING, DONE };

struct thread {
    struct thread *next, *idle;  // the ring of the living; stacks to use again
    void (*body)(val arg);
    val arg, exc;
    int state, nclean, capclean, depth;
    bool woken, stopped, daemon, soft;
    i64 until;  // 0: no end of the wait
    const void *on;
    struct frame *f;
    val *sp, *lo, *hi;
    struct handler *h;
    struct clean *cleans;
    char *limit, *c_lo, *c_hi;
    void *c_sp, *fake;
};

static struct thread *cur, *unused, *gone;
static int alive;  // threads that the end of the program waits for
int budget = INT32_MAX, nthreads = 1;

void ctx_switch(void **save, void *to);
__asm__(".text\n.globl ctx_switch\n.type ctx_switch, @function\nctx_switch:\n"
        "\tpush %rbp\n\tpush %rbx\n\tpush %r12\n\tpush %r13\n\tpush %r14\n\tpush %r15\n"
        "\tmov %rsp, (%rdi)\n\tmov %rsi, %rsp\n"
        "\tpop %r15\n\tpop %r14\n\tpop %r13\n\tpop %r12\n\tpop %rbx\n\tpop %rbp\n\tret\n"
        ".size ctx_switch, . - ctx_switch\n");

static i64 now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ll + t.tv_nsec;
}

static struct thread *self(void) {
    if (!cur) {  // the program itself
        cur = mem(sizeof *cur);
        cur->next = cur;
        cur->c_hi = gc_base(NULL);
    }
    return cur;
}

val thr_arg(void) { return self()->arg; }
void thr_daemon(bool on)  // the end of the program does not wait for this one

{
    struct thread *t = self();
    if (t->daemon != on) alive += on ? -1 : 1, t->daemon = on;
}

static void free_stacks(struct thread *t) {
    munmap(t->c_lo, C_SIZE), munmap(t->lo, V_SIZE);
    free(t->cleans);
    *t = (struct thread){ .idle = unused };
    unused = t;
}

static void go(struct thread *t) {
    struct thread *o = cur;
    t->state = READY, t->on = NULL;
    if (t == o) return;
    extern val cpp_exc;
    o->f = F, o->sp = SP, o->lo = stack_lo, o->hi = stack_hi, o->h = H, o->nclean = nclean, o->capclean = capclean,
    o->cleans = cleans, o->limit = c_limit, o->exc = cpp_exc;
    F = t->f, SP = t->sp, stack_lo = t->lo, stack_hi = t->hi, H = t->h, nclean = t->nclean, capclean = t->capclean,
    cleans = t->cleans, c_limit = t->limit, cpp_exc = t->exc;
    cur = t;
    gc_base(t->c_hi);
    budget = TURN;
#ifdef __SANITIZE_ADDRESS__
    __sanitizer_start_switch_fiber(o->state == DONE ? NULL : &o->fake, t->c_lo ? t->c_lo : t->c_hi - ((size_t)60 << 20),
        t->c_lo ? C_SIZE : (size_t)60 << 20);
#endif
    ctx_switch(&o->c_sp, t->c_sp);
#ifdef __SANITIZE_ADDRESS__
    __sanitizer_finish_switch_fiber(cur->fake, NULL, NULL);
#endif
    if (gone) free_stacks(gone), gone = NULL;
}

// who comes next: first whose time has come, then the next in the ring
static struct thread *choose(struct thread *from) {
    for (;;) {
        struct thread *best = NULL, *x = from;
        do {
            x = x->next;
            if (x->on == &alive && alive <= 0) return x;  // only the end of the program is left to do
            if (x->state == WAITING && x->until && (!best || x->until < best->until)) best = x;
        } while (x != from);
        i64 t = best ? now() : 0;
        if (best && best->until <= t) return best;
        do
            if ((x = x->next)->state == READY) return x;
        while (x != from);
        if (!best) {  // Rust: nobody is left who could send something
            do
                if ((x = x->next)->state == WAITING && x->soft) return x;
            while (x != from);
        }
        if (!best) die("%s: all threads are waiting for each other, the program cannot go on (deadlock)", L->title);
        out_flush();
        struct timespec w = { .tv_sec = (best->until - t) / 1000000000, .tv_nsec = (best->until - t) % 1000000000 };
        nanosleep(&w, NULL);
    }
}

bool thr_block(const void *on, i64 ns) {
    struct thread *t = self();
    // -2: gives up when nobody else can go on
    t->state = WAITING, t->on = on, t->woken = false, t->until = ns < 0 ? 0 : now() + ns, t->soft = ns == -2;
    go(choose(t));
    return t->woken;
}

int thr_wake(const void *on, int n) {
    int k = 0;
    if (nthreads > 1)
        for (struct thread *x = cur->next; x != cur && k < n; x = x->next)
            if (x->state == WAITING && x->on == on) x->state = READY, x->woken = true, x->on = NULL, k++;
    return k;
}

void thr_yield(void) {
    budget = nthreads > 1 ? TURN : INT32_MAX;
    if (nthreads > 1) go(choose(cur));
}

bool thr_stop(val arg, bool main)  // interrupt: ends the wait of a thread

{
    struct thread *t = self();
    do {
        if (main ? !t->body : t->body && t->arg.o == arg.o) {
            if (t->state != WAITING || !t->on || t->on == &alive) return false;
            t->state = READY, t->stopped = true, t->on = NULL;
            return true;
        }
    } while ((t = t->next) != cur);
    return false;
}

bool thr_stopped(void) {
    bool s = self()->stopped;
    cur->stopped = false;
    return s;
}

int thr_state(val arg)  // 0: can run, 1: waits, 2: waits for some time, 3: ended

{
    struct thread *t = self();
    do
        if (t->body && t->arg.o == arg.o) return t->state == WAITING ? t->until ? 2 : 1 : 0;
    while ((t = t->next) != cur);
    return 3;
}

static _Noreturn void end(void) {
    struct thread *t = cur, *p = t;
    while (p->next != t) p = p->next;
    p->next = t->next;
    t->state = DONE, nthreads--;
    if (!t->daemon) alive--;
    gone = t;
    go(choose(p));
    __builtin_unreachable();
}

static void entry(void) {
#ifdef __SANITIZE_ADDRESS__
    __sanitizer_finish_switch_fiber(cur->fake, NULL, NULL);
#endif
    if (gone) free_stacks(gone), gone = NULL;
    cur->body(cur->arg);
    end();
}

void thr_new(void (*body)(val arg), val arg, bool daemon)  // it gets its first turn when the others wait

{
    struct thread *me = self(), *t = unused;
    if (t) unused = t->idle, t->idle = NULL;
    else t = mem(sizeof *t);
    t->c_lo = mmap(NULL, C_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    t->lo = mmap(NULL, V_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (t->c_lo == MAP_FAILED || (void *)t->lo == MAP_FAILED) out_of_memory();
    t->c_hi = t->c_lo + C_SIZE, t->hi = t->lo + V_SIZE / sizeof(val), t->sp = t->lo;
    t->limit = t->c_lo + (512 << 10);
    t->body = body, t->arg = arg, t->daemon = daemon, t->state = READY;
    void **s = (void **)t->c_hi - 8;
    s[6] = (void *)entry;
    t->c_sp = s;
    struct thread *last = me;  // behind all others
    while (last->next != me) last = last->next;
    last->next = t, t->next = me;
    nthreads++, alive += !daemon;
    budget = MIN(budget, TURN);
}

void thr_finish(void)  // the program has ended, but not all of its threads

{
    while (alive > 0) thr_block(&alive, -1);
}

void thr_mark(void (*range)(const void *, const void *)) {
    if (!cur) return;
    for (struct thread *t = cur->next; t != cur; t = t->next) {
        range(t->c_sp, t->c_hi), range(t->lo, t->sp + 64 < t->hi ? t->sp + 64 : t->hi);
        range(t->cleans, t->cleans + t->nclean);
    }
}

// ---- locks: one thread at a time between enter and leave ----------------------------------------
struct lock {
    struct lock *next;
    const void *o;
    struct thread *owner;
    int count, waiting;
};

static struct lock *locks[256], *spare;

static struct lock **find(const void *o) {
    struct lock **p = &locks[((u64)o >> 4 ^ (u64)o >> 12) & 255];
    while (*p && (*p)->o != o) p = &(*p)->next;
    return p;
}

void lock_enter(const void *o) {
    struct thread *me = self();
    struct lock **p = find(o), *l = *p;
    if (!l) {
        l = spare ? spare : malloc(sizeof *l);
        if (!l) out_of_memory();
        if (l == spare) spare = l->next;
        *l = (struct lock){ .next = *p, .o = o };
        *p = l;
    }
    while (l->owner && l->owner != me) {
        l->waiting++;
        thr_block(l, -1);
        l->waiting--;
    }
    l->owner = me, l->count++;
}

bool lock_try(const void *o) {
    struct lock *l = *find(o);
    if (l && l->owner && l->owner != self()) return false;
    lock_enter(o);
    return true;
}

int lock_held(const void *o)  // how many times by this thread; −1: by another one

{
    struct lock *l = *find(o);
    return !l || !l->owner ? 0 : l->owner == self() ? l->count : -1;
}

bool lock_leave(const void *o) {
    struct lock **p = find(o), *l = *p;
    if (!l || l->owner != self()) return false;
    if (--l->count) return true;
    l->owner = NULL;
    if (l->waiting) thr_wake(l, 1);
    else *p = l->next, l->next = spare, spare = l;
    return true;
}

// opens the lock while waiting; 0: time over, 1: woken, 2: interrupted
int lock_wait(const void *o, const void *on, i64 ns) {
    struct lock *l = *find(o);
    int n = l->count;
    l->count = 0, l->owner = NULL, l->waiting++;
    if (l->waiting > 1) thr_wake(l, 1);
    bool woken = thr_block(on, ns), stop = thr_stopped();
    while (l->owner) thr_block(l, -1);
    l->waiting--, l->owner = self(), l->count = n;
    return stop ? 2 : woken;
}
