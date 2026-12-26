// SPDX-License-Identifier: GPL-3.0-or-later
// The finer rules of the system calls: who may do what to whom, and what happens when several threads or processes do
// it at the same time. Part of ktest. It also builds alone and must find nothing wrong on Linux either, which shows
// that the expectations are right: `gcc -DALONE -o rules user/ktest/rules.c -lpthread && ./rules`
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/timerfd.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#ifdef ALONE
static int passed, failed;
static const char *section = "";
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (c) passed++;                                                                 \
        else {                                                                           \
            failed++;                                                                    \
            printf("  FAIL %s: %s (line %d, errno %d)\n", section, #c, __LINE__, errno); \
        }                                                                                \
    } while (0)

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
#endif

#define EXPECT(c, e) CHECK((errno = 0, (c)) < 0 && errno == (e))  // fails with this error

static bool on_vectra;

// ---- helpers ------------------------------------------------------------------------------------
static long spawn(unsigned long flags) {
    return syscall(SYS_clone, flags, 0L, 0L, 0L, 0L);
}  // the low byte: end signal

static int ended(pid_t p, double s) {  // how it ended, or -1 (and then it is ended the hard way)
    int st;
    for (double end = now() + s; now() < end; usleep(1000))
        if (waitpid(p, &st, WNOHANG | __WALL) == p) return st;
    kill(p, SIGKILL);
    return -1;
}

static void run_self(const char *ms, const char *code) {
    execl("/proc/self/exe", "ktest", "--nap", ms, code, NULL);
    _exit(99);
}

static int rules_program(int argc, char **argv) {  // what the tests start as another program
    if (argc > 3 && !strcmp(argv[1], "--nap")) {
        usleep(atoi(argv[2]) * 1000);
        return atoi(argv[3]);
    }
    if (argc > 1 && !strcmp(argv[1], "--euid")) return geteuid() & 0xff;
    return -1;
}

static volatile int got_signal, go;
static void on_signal(int s) { got_signal = s; }

static long mem_kb(const char *key) {
    char b[4096], *p;
    int f = open("/proc/meminfo", O_RDONLY);
    ssize_t n = read(f, b, sizeof(b) - 1);
    close(f);
    b[n > 0 ? n : 0] = 0;
    return (p = strstr(b, key)) ? atol(p + strlen(key)) : -1;
}

static char state_of(int pid) {
    char f[40], b[300] = "", *p;
    snprintf(f, sizeof(f), "/proc/%d/stat", pid);
    int d = open(f, O_RDONLY);
    read(d, b, sizeof(b) - 1);
    close(d);
    return (p = strrchr(b, ')')) && p[1] ? p[2] : 0;
}

// ---- processes ----------------------------------------------------------------------------------
static void *exec_thread(void *code) {
    while (!go) {}
    run_self("0", code);
    return NULL;
}

static void *pausing(void *x) {
    for (;;) pause();
    return x;
}

static void hold(int s) {
    got_signal = s;
    for (;;) pause();
}

static void jump_away(int s, siginfo_t *i, void *c) {
    (void)s;
    (void)i;
    ((ucontext_t *)c)->uc_mcontext.gregs[REG_RIP] = 0x800000000000L;
}

static void r_family(const char *base) {
    (void)base;
    section = "family";
    int st, n;
    pid_t p, q;
    // Nobody can stop init with the end signal of an orphan.
    if (!(p = fork())) {
        if (!spawn(SIGSTOP) || !spawn(SIGKILL)) {
            usleep(40000);
            _exit(0);
        }
        _exit(0);
    }
    CHECK(ended(p, 2) == 0);
    usleep(90000);
    char s = state_of(1);
    CHECK(s && !strchr("TtZX", s));
    // The parent is another program by now: it gets SIGCHLD, not what the child has chosen.
    if (!(p = fork())) {
        if (!spawn(SIGTERM)) {
            usleep(60000);
            _exit(0);
        }
        run_self("150", "7");
    }
    CHECK(ended(p, 3) == 7 << 8);
    // The parent of a twin gets the signal of the first child.
    signal(SIGUSR1, on_signal);
    got_signal = 0;
    if (!(p = fork())) {
        if (!spawn(CLONE_PARENT | SIGUSR1)) _exit(5);
        _exit(0);
    }
    CHECK(ended(p, 2) == 0);
    q = wait(&st);
    CHECK(q > 0 && q != p && st == 5 << 8 && !got_signal);
    // Children with another end signal.
    if (!(p = spawn(0))) _exit(3);
    usleep(20000);
    EXPECT(waitpid(p, &st, WNOHANG), ECHILD);
    CHECK(waitpid(p, &st, __WCLONE) == p && st == 3 << 8);
    if (!(p = spawn(SIGUSR1))) _exit(4);
    while (!got_signal) usleep(1000);
    CHECK(got_signal == SIGUSR1 && waitpid(p, &st, __WALL) == p && st == 4 << 8);
    if (!(p = spawn(SIGUSR1))) run_self("60", "6");  // exec makes it an ordinary one
    usleep(30000);
    CHECK(waitpid(p, &st, 0) == p && st == 6 << 8);
    signal(SIGUSR1, SIG_DFL);

    siginfo_t i;
    if (!(p = fork())) {
        raise(SIGSTOP);
        for (;;) pause();
    }
    CHECK(waitid(P_PID, p, &i, WSTOPPED) == 0 && i.si_code == CLD_STOPPED && i.si_status == SIGSTOP && i.si_pid == p);
    i.si_pid = 9;
    CHECK(waitid(P_PID, p, &i, WSTOPPED | WNOHANG) == 0 && i.si_pid == 0);
    kill(p, SIGCONT);
    CHECK(waitid(P_PID, p, &i, WCONTINUED) == 0 && i.si_code == CLD_CONTINUED && i.si_status == SIGCONT);
    kill(p, SIGTERM);
    CHECK(waitid(P_PID, p, &i, WEXITED | WNOWAIT) == 0 && i.si_code == CLD_KILLED && i.si_status == SIGTERM);
    CHECK(i.si_signo == SIGCHLD && i.si_uid == getuid());
    EXPECT(waitid(P_PID, p, &i, WSTOPPED | WNOHANG), ECHILD);
    CHECK(waitid(P_PID, p, &i, WEXITED) == 0 && i.si_pid == p);
    EXPECT(waitid(P_PID, p, &i, WEXITED), ECHILD);
    EXPECT(waitid(P_PID, 0, &i, WEXITED), EINVAL);
    EXPECT(waitid(P_ALL, 0, &i, WNOHANG), EINVAL);
    EXPECT(waitid(P_ALL, 0, &i, WEXITED | 0x100), EINVAL);
    EXPECT(waitpid(-1, &st, 0x100), EINVAL);
    EXPECT(waitpid(INT32_MIN, &st, 0), ESRCH);

    // Several threads start another program at the same time: one of them wins.
    static char *codes[] = { "1", "2", "3" };
    for (n = 0; n < 40; n++) {
        if (!(p = fork())) {
            pthread_t t;
            for (int k = 0; k < 3; k++) pthread_create(&t, NULL, exec_thread, codes[k]);
            go = 1;
            pausing(NULL);
        }
        st = ended(p, 5);
        if (!WIFEXITED(st) || WEXITSTATUS(st) < 1 || WEXITSTATUS(st) > 3) break;
    }
    CHECK(n == 40);
    // And one starts it while the others are in system calls, which end.
    if (!(p = fork())) {
        pthread_t t;
        for (int k = 0; k < 8; k++) pthread_create(&t, NULL, pausing, NULL);
        usleep(10000);
        run_self("0", "8");
    }
    CHECK(ended(p, 3) == 8 << 8);

    // The end signal of the parent isn't inherited.
    if (!(p = fork())) {
        prctl(PR_SET_PDEATHSIG, SIGUSR2);
        if (!(q = fork())) {
            int sig = -1;
            prctl(PR_GET_PDEATHSIG, &sig);
            _exit(sig);
        }
        waitpid(q, &st, 0);
        _exit(WEXITSTATUS(st));
    }
    CHECK(ended(p, 2) == 0);
    int fd[2];
    char c = 0;
    pipe(fd);
    if (!(p = fork())) {
        if (!(q = fork())) {
            signal(SIGUSR2, on_signal);
            prctl(PR_SET_PDEATHSIG, SIGUSR2);
            write(fd[1], "r", 1);
            for (got_signal = 0; !got_signal;) usleep(1000);
            write(fd[1], "s", 1);
            _exit(0);
        }
        read(fd[0], &c, 1);
        _exit(0);
    }
    CHECK(ended(p, 2) == 0 && read(fd[0], &c, 1) == 1 && c == 's');
    close(fd[0]);
    close(fd[1]);
    if (getuid() || !on_vectra) return;
    if (!(p = fork())) {  // how many threads a user may have
        struct rlimit r = { 3, 3 };
        setresuid(4321, 4321, 4321);
        setrlimit(RLIMIT_NPROC, &r);
        for (n = 0; n < 9 && (q = fork()) > 0;) n++;
        if (!q) pausing(NULL);
        int e = errno;
        kill(0, SIGCONT);
        kill(-1, SIGKILL);
        _exit(e == EAGAIN ? n : 50);
    }
    CHECK(ended(p, 3) == 2 << 8);
}

// ---- signals ------------------------------------------------------------------------------------
static void r_signals(const char *base) {
    (void)base;
    section = "signals";
    pid_t p;
    sigset_t all, one;
    sigfillset(&all);
    if (!(p = fork())) {  // a handler that blocks everything doesn't block SIGKILL
        struct sigaction a = { .sa_handler = hold, .sa_mask = all };
        memset(&a.sa_mask, 0xff, 8);
        sigaction(SIGUSR1, &a, NULL);
        raise(SIGUSR1);
    }
    usleep(20000);
    kill(p, SIGKILL);
    CHECK(ended(p, 2) == SIGKILL);
    if (!(p = fork())) {  // and nobody can read it away
        struct signalfd_siginfo i;
        memset(&all, 0xff, 8);
        sigprocmask(SIG_BLOCK, &all, NULL);
        int f = syscall(SYS_signalfd4, -1, &all, 8L, 0L);
        for (;;) read(f, &i, sizeof(i));
    }
    usleep(20000);
    kill(p, SIGKILL);
    CHECK(ended(p, 2) == SIGKILL);
    if (!(p = fork())) {  // the parent of a vfork waits for the child, but not when it is ended
        if (!vfork()) {
            usleep(1500000);
            _exit(0);
        }
        _exit(0);
    }
    usleep(30000);
    kill(p, SIGKILL);
    CHECK(ended(p, .8) == SIGKILL);
    if (!(p = fork())) {  // a program that is stopped ends as well, with all its threads
        pthread_t t;
        for (int k = 0; k < 4; k++) pthread_create(&t, NULL, pausing, NULL);
        raise(SIGSTOP);
        pausing(NULL);
    }
    int st;
    CHECK(waitpid(p, &st, WUNTRACED) == p && WIFSTOPPED(st) && state_of(p) == 'T');
    kill(p, SIGKILL);
    CHECK(ended(p, 2) == SIGKILL);

    // Addresses that no program can have. The kernel must not go there.
    struct sigaction a = { .sa_handler = (void (*)(int))0x800000000000L };
    if (!(p = fork())) {
        prctl(PR_SET_DUMPABLE, 0);  // saves Linux the time for a core dump
        sigaction(SIGUSR1, &a, NULL);
        raise(SIGUSR1);
        _exit(0);
    }
    CHECK((ended(p, 2) & 0x7f) == SIGSEGV);
    a = (struct sigaction){ .sa_sigaction = jump_away, .sa_flags = SA_SIGINFO };
    if (!(p = fork())) {
        prctl(PR_SET_DUMPABLE, 0);  // saves Linux the time for a core dump
        sigaction(SIGUSR1, &a, NULL);
        raise(SIGUSR1);
        _exit(0);
    }
    CHECK((ended(p, 2) & 0x7f) == SIGSEGV);
    EXPECT(syscall(SYS_arch_prctl, 0x1002L, 1L << 47), EPERM);
    EXPECT(syscall(SYS_clone, (long)(CLONE_SETTLS | SIGCHLD), 0L, 0L, 0L, 1L << 47), EPERM);
    EXPECT(kill(getpid(), 65), EINVAL);
    EXPECT(prctl(PR_SET_PDEATHSIG, 65L), EINVAL);

    // Signals as files.
    struct signalfd_siginfo i;
    sigemptyset(&one);
    sigaddset(&one, SIGUSR1);
    sigprocmask(SIG_BLOCK, &one, NULL);
    int f = signalfd(-1, &one, SFD_NONBLOCK), e = epoll_create1(0);
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = 5 }, o = { 0 };
    struct pollfd pf = { f, POLLIN, 0 };
    CHECK(f >= 0 && epoll_ctl(e, EPOLL_CTL_ADD, f, &ev) == 0 && poll(&pf, 1, 0) == 0 && epoll_wait(e, &o, 1, 0) == 0);
    EXPECT(read(f, &i, sizeof(i)), EAGAIN);
    union sigval v = { .sival_int = 77 };
    if (!(p = fork())) {
        usleep(20000);
        sigqueue(getppid(), SIGUSR1, v);
        _exit(0);
    }
    CHECK(epoll_wait(e, &o, 1, 2000) == 1 && o.data.fd == 5 && poll(&pf, 1, 0) == 1 && pf.revents == POLLIN);
    EXPECT(read(f, &i, 100), EINVAL);
    CHECK(read(f, &i, sizeof(i)) == sizeof(i) && i.ssi_signo == SIGUSR1 && i.ssi_int == 77 && i.ssi_pid == (uint32_t)p);
    CHECK(poll(&pf, 1, 0) == 0 && ended(p, 2) == 0);
    sigaddset(&one, SIGUSR2);
    CHECK(signalfd(f, &one, 0) == f);  // changes this one
    sigprocmask(SIG_BLOCK, &one, NULL);
    raise(SIGUSR2);
    CHECK(read(f, &i, sizeof(i)) == sizeof(i) && i.ssi_signo == SIGUSR2);
    EXPECT(signalfd(e, &one, 0), EINVAL);
    EXPECT(signalfd(-1, &one, 1), EINVAL);
    close(f);
    close(e);
    sigprocmask(SIG_UNBLOCK, &one, NULL);
}

static void r_timers(const char *base) {
    (void)base;
    section = "timers";
    uint64_t n = 0;
    struct itimerspec t = { { 0, 0 }, { 0, 20000000 } }, o;
    int f = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    struct pollfd p = { f, POLLIN, 0 };
    CHECK(f >= 0 && timerfd_settime(f, 0, &t, NULL) == 0 && poll(&p, 1, 0) == 0);
    EXPECT(read(f, &n, 8), EAGAIN);
    double a = now();
    CHECK(poll(&p, 1, 1000) == 1 && now() - a > .01 && now() - a < .5 && read(f, &n, 8) == 8 && n == 1);
    CHECK(timerfd_gettime(f, &o) == 0 && !o.it_value.tv_sec && !o.it_value.tv_nsec);
    t = (struct itimerspec){ { 0, 5000000 }, { 0, 5000000 } };
    timerfd_settime(f, 0, &t, NULL);
    usleep(52000);
    CHECK(read(f, &n, 8) == 8 && n >= 9 && n < 40);
    t = (struct itimerspec){ { 0, 0 }, { 100, 0 } };
    CHECK(timerfd_settime(f, 0, &t, &o) == 0 && o.it_interval.tv_nsec == 5000000);
    CHECK(timerfd_gettime(f, &o) == 0 && o.it_value.tv_sec == 99 && o.it_value.tv_nsec > 0);
    t.it_value = (struct timespec){ 0, 1 };
    CHECK(timerfd_settime(f, TFD_TIMER_ABSTIME, &t, NULL) == 0 && poll(&p, 1, 100) == 1);  // long over
    t.it_value.tv_nsec = 1000000000;
    EXPECT(timerfd_settime(f, 0, &t, NULL), EINVAL);
    close(f);
    EXPECT(timerfd_create(77, 0), EINVAL);
}

// ---- descriptors, locks and sealed memory ---------------------------------------------------------
static int lock(int f, int cmd, int type, long at, long n) {
    struct flock l = { .l_type = type, .l_whence = SEEK_SET, .l_start = at, .l_len = n };
    return fcntl(f, cmd, &l);
}

static int lock_elsewhere(int f) {  // 0 if another process gets the lock
    pid_t p = fork();
    if (!p) _exit(lock(f, F_SETLK, F_WRLCK, 0, 0) ? 1 : 0);
    return ended(p, 2);
}

struct waiting {
    int f, r, e;
};

static void *lock_waits(void *x) {
    struct waiting *w = x;
    w->r = lock(w->f, F_SETLKW, F_WRLCK, 0, 0);
    w->e = errno;
    return NULL;
}

static void r_locks(const char *base) {
    section = "locks";
    char n[256];
    pid_t p;
    snprintf(n, sizeof(n), "%s/locked", base);
    int a = open(n, O_RDWR | O_CREAT | O_CLOEXEC, 0644), b = open(n, O_RDWR), c;
    CHECK(a >= 0 && b >= 0 && lock_elsewhere(a) == 0);
    CHECK(lock(a, F_SETLK, F_WRLCK, 0, 0) == 0);  // it has ended with its process
    CHECK(lock_elsewhere(a) == 1 << 8);
    struct flock l = { .l_type = F_RDLCK, .l_whence = SEEK_SET };
    if (!(p = fork())) _exit(fcntl(a, F_GETLK, &l) || l.l_type != F_WRLCK || l.l_pid != getppid());
    CHECK(ended(p, 2) == 0);
    close(b);  // any descriptor of the file: that is the rule
    CHECK(lock_elsewhere(a) == 0);
    CHECK(lock(a, F_SETLK, F_WRLCK, 0, 100) == 0 && lock(a, F_SETLK, F_UNLCK, 40, 20) == 0);
    if (!(p = fork()))
        _exit(lock(a, F_SETLK, F_WRLCK, 40, 20) || !lock(a, F_SETLK, F_WRLCK, 39, 2) ||
            !lock(a, F_SETLK, F_WRLCK, 60, 1));
    CHECK(ended(p, 2) == 0);
    lock(a, F_SETLK, F_UNLCK, 0, 0);
    // The descriptor is closed while a thread waits with it.
    int fd[2];
    char ch;
    pipe(fd);
    if (!(p = fork())) {
        lock(a, F_SETLK, F_WRLCK, 0, 0);
        write(fd[1], "x", 1);
        usleep(80000);
        _exit(0);
    }
    read(fd[0], &ch, 1);
    struct waiting w = { .f = open(n, O_RDWR) };
    pthread_t t;
    pthread_create(&t, NULL, lock_waits, &w);
    usleep(30000);
    close(w.f);
    pthread_join(t, NULL);
    CHECK(w.r < 0 && w.e == EBADF && ended(p, 2) == 0 && lock_elsewhere(a) == 0);
    close(fd[0]);
    close(fd[1]);
    // Locks of an open file.
    b = open(n, O_RDWR);
    CHECK(lock(a, F_OFD_SETLK, F_WRLCK, 0, 0) == 0);
    EXPECT(lock(b, F_OFD_SETLK, F_WRLCK, 5, 1), EAGAIN);
    EXPECT(lock(b, F_SETLK, F_WRLCK, 5, 1), EAGAIN);
    l = (struct flock){ .l_type = F_RDLCK, .l_whence = SEEK_SET, .l_pid = 0 };
    CHECK(fcntl(b, F_OFD_GETLK, &l) == 0 && l.l_type == F_WRLCK && l.l_pid == -1);
    l.l_pid = 1;
    EXPECT(fcntl(b, F_OFD_GETLK, &l), EINVAL);
    c = dup(a);
    close(a);
    EXPECT(lock(b, F_OFD_SETLK, F_RDLCK, 0, 0), EAGAIN);
    close(c);
    CHECK(lock(b, F_OFD_SETLK, F_WRLCK, 0, 0) == 0);

    section = "descriptors";
    CHECK(
        dup2(b, 900) == 900 && fcntl(900, F_GETFD) == 0 && dup3(b, 901, O_CLOEXEC) == 901 && fcntl(901, F_GETFD) == 1);
    EXPECT(dup2(b, 1 << 22), EBADF);
    EXPECT(dup3(b, b, 0), EINVAL);
    EXPECT(fcntl(b, F_DUPFD, 1 << 22), EINVAL);
    CHECK(syscall(SYS_ioctl, 1L << 40 | 900, (long)FIOCLEX, 0L) == 0 && fcntl(900, F_GETFD) == 1);
    CHECK(close(900) == 0 && close(901) == 0);
    EXPECT(close(900), EBADF);
    c = open(n, O_PATH);
    EXPECT(read(c, &ch, 1), EBADF);
    EXPECT(syscall(SYS_fchmod, c, 0600), EBADF);
    EXPECT(ftruncate(c, 0), EBADF);
    CHECK(fcntl(c, F_GETFL) & O_PATH);
    close(c);
    close(b);
    unlink(n);
}

static void r_seals(const char *base) {
    (void)base;
    section = "seals";
    int m = memfd_create("s", MFD_ALLOW_SEALING);
    char n[64], *w;
    CHECK(m >= 0 && ftruncate(m, 8192) == 0 && fcntl(m, F_GET_SEALS) == 0);
    w = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, m, 0);
    CHECK(w != MAP_FAILED);
    EXPECT(fcntl(m, F_ADD_SEALS, F_SEAL_WRITE), EBUSY);
    munmap(w, 4096);
    CHECK(fcntl(m, F_ADD_SEALS, F_SEAL_GROW) == 0);
    CHECK(pwrite(m, "ab", 2, 8191) == 1);  // up to the end
    EXPECT(pwrite(m, "ab", 2, 8192), EPERM);
    EXPECT(ftruncate(m, 9000), EPERM);
    EXPECT(fallocate(m, 0, 0, 9000), EPERM);
    CHECK(pwrite(m, "ab", 2, 8190) == 2 && ftruncate(m, 8190) == 0);
    CHECK(fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK) == 0);
    EXPECT(ftruncate(m, 100), EPERM);
    snprintf(n, sizeof(n), "/proc/self/fd/%d", m);
    EXPECT(truncate(n, 100), EPERM);
    int r = open(n, O_RDONLY);
    EXPECT(fcntl(r, F_ADD_SEALS, F_SEAL_WRITE), EPERM);  // only who may write may seal
    CHECK(fcntl(m, F_ADD_SEALS, F_SEAL_WRITE) == 0 &&
        fcntl(r, F_GET_SEALS) == (F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW));
    EXPECT(pwrite(m, "a", 1, 0), EPERM);
    CHECK(mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, m, 0) == MAP_FAILED && errno == EPERM);
    w = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, m, 0);
    CHECK(w != MAP_FAILED && (*w = 1));
    munmap(w, 4096);
    w = mmap(NULL, 4096, PROT_READ, MAP_SHARED, r, 0);
    CHECK(w != MAP_FAILED);
    EXPECT(mprotect(w, 4096, PROT_READ | PROT_WRITE), EACCES);
    munmap(w, 4096);
    CHECK(fcntl(m, F_ADD_SEALS, F_SEAL_SEAL) == 0);
    EXPECT(fcntl(m, F_ADD_SEALS, F_SEAL_GROW), EPERM);
    close(r);
    close(m);
    m = memfd_create("t", 0);
    CHECK(fcntl(m, F_GET_SEALS) == F_SEAL_SEAL);
    EXPECT(fcntl(m, F_ADD_SEALS, F_SEAL_WRITE), EPERM);
    close(m);
    m = open("/dev/null", O_RDWR);
    EXPECT(fcntl(m, F_ADD_SEALS, F_SEAL_WRITE), EINVAL);
    close(m);
}

// ---- programs in files --------------------------------------------------------------------------
static bool copy_self(const char *to, int mode) {
    static char b[1 << 16];
    int i = open("/proc/self/exe", O_RDONLY), o = open(to, O_CREAT | O_TRUNC | O_WRONLY, 0755);
    ssize_t n = -1;
    while (o >= 0 && (n = read(i, b, sizeof(b))) > 0)
        if (write(o, b, n) != n) break;
    fchmod(o, mode);
    close(i);
    close(o);
    return n == 0;
}

static int start(const char *prog, int uid) {  // the exit code of `prog --euid`, 100 + the error if it doesn't start
    pid_t p = fork();
    if (!p) {
        if (uid && setresuid(uid, uid, uid)) _exit(98);
        execl(prog, "ktest", "--euid", NULL);
        _exit(100 + errno);
    }
    int st = ended(p, 3);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void r_programs(const char *base) {
    section = "programs";
    char n[256];
    pid_t p;
    snprintf(n, sizeof(n), "%s/prog", base);
    CHECK(copy_self(n, 0755));
    if (!(p = fork())) {
        execl(n, "ktest", "--nap", "120", "9", NULL);
        _exit(99);
    }
    usleep(50000);
    EXPECT(open(n, O_WRONLY), ETXTBSY);  // nobody can change it while it runs
    EXPECT(truncate(n, 0), ETXTBSY);
    CHECK(ended(p, 3) == 9 << 8);
    int f = open(n, O_WRONLY);
    CHECK(f >= 0 && start(n, 0) == 100 + ETXTBSY);
    close(f);
    CHECK(start(n, 0) == (int)(geteuid() & 0xff));
    f = open(n, O_PATH | O_CLOEXEC);
    char *av[] = { "ktest", "--nap", "0", "11", NULL }, *none[] = { NULL };
    if (!(p = fork())) {
        syscall(SYS_execveat, f, "", av, none, (long)AT_EMPTY_PATH);
        _exit(99);
    }
    CHECK(ended(p, 3) == 11 << 8);
    close(f);
    chmod(n, 0644);
    CHECK(start(n, 0) == 100 + EACCES);
    unlink(n);
    snprintf(n, sizeof(n), "%s/fifo", base);
    CHECK(mkfifo(n, 0755) == 0 && start(n, 0) == 100 + EACCES);
    EXPECT(open(n, O_WRONLY | O_NONBLOCK), ENXIO);
    if (!(p = fork())) {
        int o = open(n, O_WRONLY);
        write(o, "through", 7);
        _exit(0);
    }
    char b[16] = "";
    f = open(n, O_RDONLY);
    CHECK(f >= 0 && read(f, b, 16) == 7 && !strcmp(b, "through") && read(f, b, 16) == 0 && ended(p, 2) == 0);
    close(f);
    unlink(n);
    if (!on_vectra || getuid()) return;
    char d[200];
    snprintf(d, sizeof(d), "%s/safe", base);
    mkdir(d, 0755);
    snprintf(n, sizeof(n), "%s/prog", d);
    CHECK(mount("none", d, "tmpfs", MS_NOEXEC, "") == 0 && copy_self(n, 0755) && start(n, 0) == 100 + EACCES);
    f = open(n, O_RDONLY);
    CHECK(mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, f, 0) == MAP_FAILED && errno == EPERM);
    close(f);
    CHECK(umount(d) == 0 && mount("none", d, "tmpfs", MS_NOSUID | MS_NODEV, "") == 0);
    CHECK(copy_self(n, 04755) && start(n, 77) == 77);  // set-user-ID doesn't count here
    snprintf(n, sizeof(n), "%s/null", d);
    CHECK(mknod(n, S_IFCHR | 0666, makedev(1, 3)) == 0);
    EXPECT(open(n, O_RDWR), EACCES);
    CHECK(umount(d) == 0 && mount("none", d, "tmpfs", 0, "") == 0);
    snprintf(n, sizeof(n), "%s/prog", d);
    CHECK(copy_self(n, 04755) && start(n, 77) == 0);  // and here it does
    snprintf(n, sizeof(n), "%s/null", d);
    CHECK(mknod(n, S_IFCHR | 0666, makedev(1, 3)) == 0 && (f = open(n, O_RDWR)) >= 0 && write(f, "x", 1) == 1);
    EXPECT(umount(d), EBUSY);
    close(f);
    CHECK(umount(d) == 0 && rmdir(d) == 0);
}

// ---- watching files -----------------------------------------------------------------------------
static const char *events(int f) {  // what has happened, in short
    static const char *const NAME[] = { "access", "modify", "attrib", "close_write", "close", "open", "moved_from",
        "moved_to", "create", "delete", "delete_self", "move_self", [13] = "unmount", "overflow", "ignored" };
    static char out[2000];
    char b[8192] __attribute__((aligned(8)));
    size_t len = 0;
    *out = 0;
    ssize_t n;
    while ((n = read(f, b, sizeof(b))) > 0)
        for (char *p = b; p < b + n;) {
            struct inotify_event *e = (void *)p;
            for (int k = 0; k < 16; k++)
                if (e->mask >> k & 1 && k < 16 && NAME[k])
                    len += snprintf(out + len, sizeof(out) - len, "%s%s%s%s%s", len ? " " : "", NAME[k],
                        e->mask & IN_ISDIR ? "/" : "", e->len ? ":" : "", e->len ? e->name : "");
            p += sizeof(*e) + e->len;
        }
    return out;
}

static bool same(const char *got, const char *want) {
    if (!strcmp(got, want)) return true;
    printf("    got  %s\n    want %s\n", got, want);
    return false;
}

static void r_watch(const char *base) {
    section = "watch";
    char d[200], a[256], b[256], o[256], c = 0;
    snprintf(d, sizeof(d), "%s/w", base);
    snprintf(a, sizeof(a), "%s/a", d);
    snprintf(b, sizeof(b), "%s/b", d);
    snprintf(o, sizeof(o), "%s/outside", base);
    mkdir(d, 0755);
    int f = inotify_init1(IN_NONBLOCK | IN_CLOEXEC), w = inotify_add_watch(f, d, IN_ALL_EVENTS), x;
    struct pollfd p = { f, POLLIN, 0 };
    CHECK(f >= 0 && w == 1 && poll(&p, 1, 0) == 0);
    EXPECT(read(f, &c, 1), EAGAIN);
    x = open(a, O_CREAT | O_RDWR, 0644);
    CHECK(poll(&p, 1, 0) == 1);
    EXPECT(read(f, &c, 1), EINVAL);
    write(x, "1", 1);
    pread(x, &c, 1, 0);
    fchmod(x, 0600);
    ftruncate(x, 0);
    close(x);
    CHECK(same(events(f), "create:a open:a modify:a access:a attrib:a modify:a close_write:a"));
    x = open(a, O_RDONLY);
    close(x);
    rename(a, b);
    rename(b, o);
    rename(o, a);
    CHECK(same(events(f), "open:a close:a moved_from:a moved_to:b moved_from:b moved_to:a"));
    link(a, b);
    symlink("a", o);
    x = open(o, O_WRONLY | O_TRUNC);
    close(x);
    unlink(o);
    unlink(b);
    CHECK(same(events(f), "create:b delete:b"));
    snprintf(b, sizeof(b), "%s/sub", d);
    mkdir(b, 0755);
    rmdir(b);
    CHECK(same(events(f), "create/:sub delete/:sub"));
    // One file, watched in its own right: the watch of the folder and this one both report.
    int g = inotify_init1(IN_NONBLOCK), v = inotify_add_watch(g, a, IN_MODIFY | IN_DELETE_SELF | IN_ATTRIB);
    CHECK(v == 1 && inotify_add_watch(g, a, IN_MODIFY | IN_MASK_ADD) == v);
    x = open(a, O_WRONLY);
    write(x, "1", 1);
    write(x, "2", 1);  // the same as the one before it: reported once
    CHECK(same(events(g), "modify"));
    unlink(a);
    CHECK(same(events(g), "attrib"));  // the link count; the file still exists
    close(x);
    CHECK(same(events(g), "delete_self ignored"));
    EXPECT(inotify_rm_watch(g, v), EINVAL);
    CHECK(same(events(f), "open:a modify:a delete:a close_write:a"));
    CHECK(inotify_rm_watch(f, w) == 0 && same(events(f), "ignored"));
    w = inotify_add_watch(f, d, IN_CREATE | IN_ONESHOT | IN_ONLYDIR);
    close(open(a, O_CREAT | O_WRONLY, 0644));
    unlink(a);
    CHECK(w > 1 && same(events(f), "create:a ignored"));
    w = inotify_add_watch(f, d, IN_ALL_EVENTS);
    snprintf(b, sizeof(b), "%s/w2", base);
    rename(d, b);
    rmdir(b);
    CHECK(same(events(f), "move_self delete_self ignored"));
    EXPECT(inotify_add_watch(f, "/none/such", IN_ALL_EVENTS), ENOENT);
    EXPECT(inotify_add_watch(f, base, 0), EINVAL);
    CHECK(ioctl(f, FIONREAD, &x) == 0 && x == 0);
    close(g);
    close(f);
    if (!on_vectra || getuid()) return;
    mkdir(d, 0755);
    CHECK(mount("none", d, "tmpfs", 0, "") == 0);
    f = inotify_init1(IN_NONBLOCK);
    CHECK(inotify_add_watch(f, d, IN_ALL_EVENTS) == 1 && umount(d) == 0 && same(events(f), "unmount ignored"));
    close(f);
    rmdir(d);
}

// ---- sockets ------------------------------------------------------------------------------------
static void send_fd(int s, const int *fd, int n) {
    char c = 'f', b[CMSG_SPACE(sizeof(int) * 4)] = { 0 };
    struct iovec v = { &c, 1 };
    struct msghdr m = {
        .msg_iov = &v, .msg_iovlen = 1, .msg_control = b, .msg_controllen = CMSG_SPACE(sizeof(int) * n)
    };
    struct cmsghdr *h = CMSG_FIRSTHDR(&m);
    h->cmsg_level = SOL_SOCKET;
    h->cmsg_type = SCM_RIGHTS;
    h->cmsg_len = CMSG_LEN(sizeof(int) * n);
    memcpy(CMSG_DATA(h), fd, sizeof(int) * n);
    sendmsg(s, &m, MSG_NOSIGNAL);
}

static int listener;
static void *accepts(void *x) {
    *(int *)x = accept(listener, NULL, NULL);
    return NULL;
}

static struct sockaddr_un address;
static void *binds(void *x) {
    struct waiting *w = x;
    while (!go) {}
    w->r = bind(w->f, (void *)&address, sizeof(address));
    w->e = errno;
    return NULL;
}

static void r_sockets(const char *base) {
    section = "sockets";
    int s[2], n, x;
    long before = mem_kb("Slab:");
    static char big[3000];
    for (n = 0; n < 1500; n++) {  // two sockets that only hold each other
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, s)) break;
        send(s[0], big, sizeof(big), 0);
        send_fd(s[0], s, 2);
        send_fd(s[1], s, 2);
        close(s[0]);
        close(s[1]);
    }
    CHECK(n == 1500);
    for (n = 0; n < 60 && on_vectra && mem_kb("Slab:") > before + 1500; n++) usleep(100000);
    CHECK(n < 60);
    int last = -1;
    for (n = 0; n < 900; n++) {  // each one holds the one before it
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, s)) break;
        if (last >= 0) {
            send_fd(s[0], &last, 1);
            close(last);
        }
        close(s[0]);
        last = s[1];
    }
    CHECK(n == 900 && close(last) == 0);

    struct sockaddr_un a = { .sun_family = AF_UNIX }, b = a, c;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s/rules-a", base);
    snprintf(b.sun_path, sizeof(b.sun_path), "%s/rules-b", base);
    unlink(a.sun_path);
    unlink(b.sun_path);
    int p = socket(AF_UNIX, SOCK_DGRAM, 0), q = socket(AF_UNIX, SOCK_DGRAM, 0);
    CHECK(bind(p, (void *)&a, sizeof(a)) == 0 && bind(q, (void *)&b, sizeof(b)) == 0);
    CHECK(sendto(p, "hi", 2, 0, (void *)&b, sizeof(b)) == 2);
    close(p);  // the message still tells who it is from
    socklen_t l = sizeof(c);
    memset(&c, 0, sizeof(c));
    char t[8];
    CHECK(recvfrom(q, t, 8, 0, (void *)&c, &l) == 2 && c.sun_family == AF_UNIX && !strcmp(c.sun_path, a.sun_path));
    p = socket(AF_UNIX, SOCK_DGRAM, 0);
    CHECK(sendto(p, "", 0, 0, (void *)&b, sizeof(b)) == 0);
    l = sizeof(c);
    CHECK(recvfrom(q, t, 8, 0, (void *)&c, &l) == 0 && l == (p >= 0 ? 0 : 1));  // nameless
    EXPECT(sendto(p, "x", 1, 0, (void *)&a, sizeof(a)), ECONNREFUSED);
    close(p);
    close(q);
    unlink(a.sun_path);
    unlink(b.sun_path);

    // Several threads accept, several bind.
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(bind(listener, (void *)&a, sizeof(a)) == 0 && listen(listener, 8) == 0);
    pthread_t h[4];
    int r[4], k[4];
    for (n = 0; n < 4; n++) pthread_create(&h[n], NULL, accepts, &r[n]);
    usleep(20000);
    for (n = 0; n < 4; n++) {
        k[n] = socket(AF_UNIX, SOCK_STREAM, 0);
        connect(k[n], (void *)&a, sizeof(a));
        char ch = 'a' + n;
        write(k[n], &ch, 1);
    }
    int seen = 0;
    for (n = 0; n < 4; n++) {
        char ch = 0;
        pthread_join(h[n], NULL);
        if (read(r[n], &ch, 1) == 1 && ch >= 'a' && ch < 'e') seen |= 1 << (ch - 'a');
        close(r[n]);
    }
    CHECK(seen == 15);
    for (n = 0; n < 4; n++) close(k[n]);
    EXPECT(bind(listener, (void *)&b, sizeof(b)), EINVAL);
    close(listener);
    x = socket(AF_UNIX, SOCK_STREAM, 0);
    EXPECT(connect(x, (void *)&a, sizeof(a)), ECONNREFUSED);
    EXPECT(bind(x, (void *)&a, sizeof(a)), EADDRINUSE);
    unlink(a.sun_path);
    EXPECT(connect(x, (void *)&a, sizeof(a)), ENOENT);
    close(x);
    for (n = 0, seen = 0; n < 60; n++) {
        struct waiting w[2] = { { .f = socket(AF_UNIX, SOCK_STREAM, 0) } };
        w[1].f = w[0].f;
        address = a;
        go = 0;
        for (int i = 0; i < 2; i++) pthread_create(&h[i], NULL, binds, &w[i]);
        go = 1;
        for (int i = 0; i < 2; i++) pthread_join(h[i], NULL);
        int bad = w[0].r ? w[0].e : w[1].e;
        seen += (w[0].r == 0) + (w[1].r == 0) == 1 && (bad == EINVAL || bad == EADDRINUSE);
        close(w[0].f);
        unlink(a.sun_path);
    }
    CHECK(seen == 60);

    section = "epoll";
    int e[8];
    struct epoll_event ev = { .events = EPOLLIN };
    for (n = 0; n < 8; n++) e[n] = epoll_create1(0);
    for (n = 0; n < 7 && !epoll_ctl(e[n], EPOLL_CTL_ADD, e[n + 1], &ev); n++) {}
    CHECK(n == 4 && errno == ELOOP);  // five inside each other
    EXPECT(epoll_ctl(e[2], EPOLL_CTL_ADD, e[0], &ev), ELOOP);
    EXPECT(epoll_ctl(e[0], EPOLL_CTL_ADD, e[0], &ev), EINVAL);
    x = eventfd(0, EFD_NONBLOCK);
    CHECK(epoll_ctl(e[4], EPOLL_CTL_ADD, x, &ev) == 0 && epoll_wait(e[0], &ev, 1, 0) == 0);
    for (n = 0; n < 8; n++) {  // whatever this gives, it must not become a second owner
        char path[40];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", e[n]);
        close(open(path, O_RDWR));
    }
    CHECK(eventfd_write(x, 1) == 0 && epoll_wait(e[0], &ev, 1, 1000) == 1);
    for (n = 0; n < 8; n++) close(e[n]);
    close(x);
}

// ---- long and deep things -----------------------------------------------------------------------
static void r_limits(const char *base) {
    section = "limits";
    pid_t p;
    int deep = on_vectra ? 6000 : 1200;
    char n[256];
    snprintf(n, sizeof(n), "%s/deep", base);
    if (!(p = fork())) {  // removed folders inside each other, all of them held by the last one
        int i;
        if (mkdir(n, 0755) || chdir(n)) _exit(1);
        for (i = 0; i < deep; i++)
            if (mkdir("d", 0755) || chdir("d")) _exit(2);
        int f = open(".", O_PATH | O_DIRECTORY);
        for (i = 0; i < deep; i++)
            if (chdir("..") || rmdir("d")) _exit(3);
        if (f < 0 || chdir("/") || rmdir(n)) _exit(4);
        close(f);
        _exit(0);
    }
    CHECK(ended(p, 30) == 0);
    // One call that takes seconds, and the end of the process in the middle of it.
    if (!(p = fork())) {
        size_t size = 4 << 20;
        char *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        static struct iovec v[1024];
        for (int i = 0; i < 1024; i++) v[i] = (struct iovec){ m, size };
        int z = open("/dev/zero", O_RDONLY);
        for (;;) readv(z, v, 500);
    }
    usleep(60000);
    kill(p, SIGKILL);
    CHECK(ended(p, .4) == SIGKILL);
    struct iovec v = { n, sizeof(n) };
    EXPECT(syscall(SYS_readv, 0L, &v, 1025L), EINVAL);
    EXPECT(sched_setaffinity(0, 0, NULL), EINVAL);
    errno = 0;
    CHECK(nice(0) >= 0 && errno == 0);
    // A program with the lowest priority is ended quickly, even when others take all the time there is.
    int busy = sysconf(_SC_NPROCESSORS_ONLN) * 2;
    busy = busy > 16 ? 16 : busy;
    pid_t b[16];
    for (int i = 0; i < busy; i++)
        if (!(b[i] = fork()))
            for (;;) {}
    if (!(p = fork())) {
        for (int i = 0; i < 3000; i++) {
            char *m = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            mprotect(m, 4096, PROT_READ);
            m[4096] = 1;
        }
        nice(19);
        raise(SIGSTOP);
    }
    int st;
    CHECK(waitpid(p, &st, WUNTRACED) == p && WIFSTOPPED(st));
    kill(p, SIGKILL);
    CHECK(ended(p, 1.5) == SIGKILL);
    for (int i = 0; i < busy; i++) kill(b[i], SIGKILL), waitpid(b[i], NULL, 0);
}

static void t_rules(const char *base) {
    static void (*const PART[])(
        const char *) = { r_family, r_signals, r_timers, r_locks, r_seals, r_programs, r_watch, r_sockets, r_limits };
    on_vectra |= !access("/bin/vsysd", F_OK);
    for (unsigned i = 0; i < sizeof(PART) / sizeof(*PART); i++) {
        double t = now();
        PART[i](base);
        if (now() - t > 1.5) printf("  %s: %.1f s\n", section, now() - t);
    }
}

#ifdef ALONE
int main(int argc, char **argv) {
    int r = rules_program(argc, argv);
    if (r >= 0) return r;
    setvbuf(stdout, NULL, _IOLBF, 0);
    double t = now();
    t_rules(argc > 1 ? argv[1] : ".");
    printf("rules: %d passed, %d failed, %.1f s\n", passed, failed, now() - t);
    return failed ? 1 : 0;
}
#endif
