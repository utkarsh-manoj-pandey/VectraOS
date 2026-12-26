// SPDX-License-Identifier: GPL-3.0-or-later
// Threads, processes, scheduling, wait queues, timers and signals.
//
// Locking model: one "big kernel lock" (BKL). A CPU holds it whenever it executes kernel code on behalf of a thread or
// a device interrupt; user code runs on all CPUs in parallel. Kernel code is never preempted, it only gives up the CPU
// by sleeping. State shared with interrupt handlers is additionally protected with irq_save()/irq_restore().
#pragma once
#include "mm.h"
#include "x86.h"

struct file;
struct dentry;
struct tty;
struct thread;
struct proc;

#define MAX_CPUS 64

struct tss {
    u32 r0;
    u64 rsp[3];
    u64 r1;
    u64 ist[7];
    u64 r2;
    u16 r3, iomap;
} __packed;

struct cpu {
    struct cpu *self;    // %gs:0
    u64 user_rsp;        // %gs:8   scratch for syscall entry
    u64 kstack_top;      // %gs:16  kernel stack of the running thread
    struct thread *cur;  // %gs:24
    struct thread *idle;
    int id;
    u32 lapic;
    volatile int bkl_held;
    volatile int need_resched;
    volatile u32 tlb_want, tlb_done;  // flushes asked for by others and carried out
    volatile int is_idle;
    volatile int online;
    struct mm *mm;
    u64 slice_start;
    u64 busy_ns, idle_ns, last_switch;
    u64 irqs, ctxsw;
    int fpu_depth;
    struct thread *prev;  // thread switched away from, finished by its successor
    struct list timers;
    u64 gdt[10] __aligned(16);
    struct tss tss __aligned(16);
};

extern struct cpu cpus[MAX_CPUS];
extern int ncpus;

static inline struct cpu *this_cpu(void) {
    struct cpu *c;
    asm volatile("mov %%gs:0,%0" : "=r"(c));
    return c;
}

static inline struct thread *get_current(void) {
    struct thread *t;
    asm volatile("mov %%gs:24,%0" : "=r"(t));
    return t;
}

#define current get_current()

void bkl_lock(void);
void bkl_unlock(void);
bool bkl_enter(void);  // take it unless this CPU already holds it; returns true if taken

// ---- threads and processes ----------------------------------------------------------------------
// T_SLEEP waits for what will surely come, T_SLEEP_INTR also ends with a signal, T_SLEEP_KILL with the end of the
// process.
enum { T_RUNNING, T_SLEEP, T_SLEEP_INTR, T_SLEEP_KILL, T_STOPPED, T_DEAD };

struct pending_sig {
    struct list link;
    struct siginfo info;
};

struct sigqueue {
    u64 mask;
    struct list items;
};

struct thread {
    u64 ksp;            // saved kernel stack pointer while switched out
    void *kstack;       // top of kernel stack
    struct proc *proc;  // NULL for kernel threads
    int tid;
    volatile int state;
    int on_rq, on_cpu, last_cpu;
    struct list run_link, proc_link, all_link;
    void *fpu;
    u64 fs_base, gs_base;
    u64 vruntime, runtime_ns;
    int nice;
    u64 affinity;
    u64 sigmask, saved_sigmask;
    bool restore_sigmask;
    struct sigqueue pending;
    struct stack_t altstack;
    u64 clear_tid, robust_list;
    u64 futex_key[2];
    struct list futex_link;
    bool futex_woken;
    u32 futex_bitset;
    int kernel_io;            // > 0: uaccess helpers accept kernel buffers
    bool in_fault, real_ids;  // access(2) is running: rights of the real user, not of the effective one
    void (*kfn)(void *);
    void *karg;
    char name[32];
    u64 set_tid;  // CLONE_CHILD_SETTID address, written when the child first runs
    u64 minflt, majflt;
    int syscall_nr;  // -1 unless inside a system call
    int exit_code;
    char *fault_msg;
};

struct sighand {
    int refs;
    struct ksigaction act[65];
};

struct fdtable {
    int refs;
    int cap;
    struct file **fd;
    u64 *cloexec;
};

struct fsctx {
    int refs;
    struct dentry *cwd, *root;
    u32 umask;
};

struct cred {
    u32 uid, euid, suid, gid, egid, sgid;
    int ngroups;
    u32 groups[16];
};

struct waitq {
    struct list head;
};

struct unveil {
    struct list link;
    struct dentry *d;
    int perms;
};

struct vfork_sync {
    int refs;
    bool done;
    struct waitq wq;
};

struct proc {
    int pid;
    struct proc *parent;
    struct list children, sibling, threads, all_link;
    int nthreads;
    struct mm *mm;
    struct fdtable *files;
    struct fsctx *fs;
    struct sighand *sig;
    struct sigqueue pending;
    int pgid, sid;
    struct tty *ctty;
    struct cred cred;
    bool zombie, stopped, stop_reported, cont_pending, exiting, group_dead;
    int exit_status;  // wait(2) encoding
    int stop_sig;
    struct waitq child_wait;
    struct rlimit rlim[16];
    u64 utime_ns, child_utime_ns, start_ns;
    u64 max_kb, child_max_kb;  // the most memory it (or a child that has ended) had at one time
    char name[32];
    struct dentry *exe;
    char *cmdline;
    int cmdline_len;
    u64 alarm_deadline, alarm_interval;
    struct ktimer *alarm_timer;
    int death_sig, exit_signal;
    u32 exec_id, parent_exec;  // counts the programs it has been, and its parent's count when it was made
    struct vfork_sync *vfork;
    u32 pledge;  // allowed capability bits, all ones by default
    struct list unveils;
    bool unveil_active, unveil_locked;
    bool no_new_privs;
    bool abi_linux;  // program from the language pack: uname(2) names the ABI it was built for
};

extern struct list all_procs, all_threads;
extern int nr_procs, nr_threads, max_threads;
extern u64 total_ctxsw;

void sched_init(void);
void sched_init_ap(void);
void schedule(void);
void schedule_until(u64 deadline_ns);  // 0 = no timeout
void yield(void);
// For loops that take long: lets others have the processor and the big lock. false: this process is being ended, nobody
// will ask for the result any more.
bool breathe(void);
void thread_wake(struct thread *t);
struct thread *kthread_create(void (*fn)(void *), void *arg, const char *name);
void __noreturn idle_loop(void);
void exit_to_user(struct regs *r);  // signals + reschedule on the way out
void sched_tick(void);
void sched_set_nice(struct thread *t, int nice);
void sched_hurry(struct thread *t);  // a process that ends gives its memory back soon, however low its priority was

struct proc *proc_find(int pid);
bool has_power_over(struct proc *p);  // the running process may send it signals
struct thread *thread_find(int tid);
long do_clone(struct regs *r, u64 flags, u64 stack, u64 ptid, u64 ctid, u64 tls, int exit_sig);
// exe: start this open file, path is only its name
long do_execve(struct regs *r, const char *path, char **argv, char **envp, struct file *exe);
void __noreturn thread_exit(int code);
void __noreturn proc_exit_group(int status);
long do_wait4(int pid, int *ustatus, int options, struct rusage *ru);
long do_waitid(int type, int id, struct siginfo *uinfo, int options, struct rusage *ru);
void proc_end_others(struct proc *p);  // its threads, except for the caller
struct proc *spawn_init(const char *path);
void vfork_release(struct proc *p);
struct thread *thread_alloc(const char *name);
void thread_start(struct thread *t);
bool in_group(u32 gid);
u32 my_uid(void);
bool is_root(void);

// ---- wait queues --------------------------------------------------------------------------------
struct wait_entry {
    struct list link;
    struct thread *t;
    void (*func)(struct wait_entry *e, u32 key);  // NULL: just wake t
    void *priv;
};

static inline void waitq_init(struct waitq *q) { list_init(&q->head); }
void waitq_add(struct waitq *q, struct wait_entry *e);
void waitq_remove(struct wait_entry *e);
void wake_all(struct waitq *q);
void wake_one(struct waitq *q);
void wake_poll(struct waitq *q, u32 events);

bool signal_pending(struct thread *t);
bool being_ended(struct thread *t);

#define __wait_event(q, cond, st, deadline)                        \
    ({                                                             \
        long _r = 0;                                               \
        u64 _dl = (deadline);                                      \
        struct wait_entry _e = { .t = current };                   \
        list_init(&_e.link);                                       \
        waitq_add(&(q), &_e);                                      \
        for (;;) {                                                 \
            current->state = (st);                                 \
            barrier();                                             \
            if (cond) break;                                       \
            if ((st) == T_SLEEP_INTR && signal_pending(current)) { \
                _r = -ERESTARTSYS;                                 \
                break;                                             \
            }                                                      \
            if ((st) == T_SLEEP_KILL && being_ended(current)) {    \
                _r = -EINTR;                                       \
                break;                                             \
            }                                                      \
            if (_dl && now_ns() >= _dl) {                          \
                _r = -ETIMEDOUT;                                   \
                break;                                             \
            }                                                      \
            schedule_until(_dl);                                   \
        }                                                          \
        current->state = T_RUNNING;                                \
        waitq_remove(&_e);                                         \
        _r;                                                        \
    })
#define wait_event(q, cond)                   __wait_event(q, cond, T_SLEEP, 0)
#define wait_event_intr(q, cond)              __wait_event(q, cond, T_SLEEP_INTR, 0)
#define wait_event_timeout(q, cond, ns)       __wait_event(q, cond, T_SLEEP, now_ns() + (ns))
#define wait_event_intr_deadline(q, cond, dl) __wait_event(q, cond, T_SLEEP_INTR, dl)

void ksleep_ns(u64 ns);
static inline void ksleep_ms(u64 ms) { ksleep_ns(ms * NSEC_PER_MSEC); }

// A sleeping mutex, for operations that block on I/O while they need exclusion.
struct mutex {
    int locked;
    struct thread *owner;
    struct waitq wq;
};

#define MUTEX_INIT(name)                       \
    {                                          \
        0, NULL, { LIST_INIT((name).wq.head) } \
    }
void mutex_init(struct mutex *m);
void mutex_lock(struct mutex *m);
bool mutex_trylock(struct mutex *m);
void mutex_unlock(struct mutex *m);

// ---- timers (callbacks run in interrupt context with the BKL held) ------------------------------
struct ktimer {
    struct list link;
    int cpu;
    u64 expires;
    void (*fn)(void *);
    void *arg;
    bool active;
};

#define TIMER_MIN 50000L       // ns; a very short interval must not keep a processor busy
#define TIMER_MAX 4000000000L  // s; more than a century is for ever
void timer_set(struct ktimer *t, u64 expires_ns, void (*fn)(void *), void *arg);
bool timer_cancel(struct ktimer *t);

// ---- signals ------------------------------------------------------------------------------------
#define SIGBIT(n) (1UL << ((n) - 1))
void sigqueue_init(struct sigqueue *q);
void sigqueue_flush(struct sigqueue *q);
int send_signal_proc(struct proc *p, int sig, const struct siginfo *info);
int send_signal_thread(struct thread *t, int sig, const struct siginfo *info);
int send_signal_pgrp(int pgid, int sig, const struct siginfo *info);
int signal_take(u64 set, struct siginfo *info);  // the next one of these that waits, or 0
void force_signal(int sig, int code, u64 addr);  // synchronous fault: kills if blocked or ignored
bool deliver_signals(struct regs *r);            // true if the register frame changed
long sys_rt_sigreturn(struct regs *r);

// ---- system calls -------------------------------------------------------------------------------
void syscall_init_cpu(void);
int syscall_handler(struct regs *r);

// Capability groups for pledge(2)-style sandboxing.
#define PL_STDIO  1u
#define PL_RPATH  2u
#define PL_WPATH  4u
#define PL_INET   8u
#define PL_UNIX   16u
#define PL_PROC   32u
#define PL_EXEC   64u
#define PL_TTY    128u
#define PL_DEVICE 256u
#define PL_ADMIN  512u
#define PL_AUDIO  1024u
#define PL_CAMERA 2048u

static inline bool pledged(u32 cap) {
    struct proc *p = current->proc;
    return !p || (p->pledge & cap) == cap;
}
