// SPDX-License-Identifier: GPL-3.0-or-later
// Kernel self test: runs as pid 1 in the test harness and exercises the system call layer from user space.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/timerfd.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int passed, failed, where[32];
static const char *section = "";
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (c) passed++;                                                                 \
        else {                                                                           \
            if (failed < 32) where[failed] = __LINE__;                                   \
            failed++;                                                                    \
            printf("  FAIL %s: %s (line %d, errno %d)\n", section, #c, __LINE__, errno); \
        }                                                                                \
    } while (0)

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

#include "rules.c"
#include "disk.c"

// Runs checks in a process of their own and adds up the results.
static void in_child(void (*run)(const char *), const char *arg) {
    int *n = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0), st = -1;
    pid_t p = fork(), q;
    if (!p) {
        passed = failed = 0;
        run(arg);
        n[0] = passed;
        n[1] = failed;
        for (int k = 0; k < 32; k++) n[2 + k] = where[k];
        _exit(0);
    }
    while ((q = waitpid(-1, &st, 0)) != p && q > 0) {}  // others are orphans: init has to look after them
    CHECK(q == p && st == 0);
    for (int k = 0; k < n[1] && k < 32; k++)
        if (failed + k < 32) where[failed + k] = n[2 + k];
    passed += n[0];
    failed += n[1];
    munmap(n, 4096);
}

static void t_files(const char *base) {
    section = base;
    char p[256], q[256], b[9000];
    struct stat st;
    snprintf(p, sizeof(p), "%s/t1", base);
    snprintf(q, sizeof(q), "%s/dir", base);
    CHECK(mkdir(q, 0755) == 0);
    CHECK(mkdir(q, 0755) < 0 && errno == EEXIST);
    int fd = open(p, O_RDWR | O_CREAT | O_EXCL, 0640);
    CHECK(fd >= 0);
    for (int i = 0; i < 9000; i++) b[i] = i * 7;
    CHECK(write(fd, b, 9000) == 9000);
    CHECK(lseek(fd, 0, SEEK_CUR) == 9000);
    char c[9000] = { 0 };
    CHECK(pread(fd, c, 9000, 0) == 9000 && !memcmp(b, c, 9000));
    CHECK(fstat(fd, &st) == 0 && st.st_size == 9000 && (st.st_mode & 0777) == 0640 && S_ISREG(st.st_mode));
    CHECK(ftruncate(fd, 5000) == 0 && ftruncate(fd, 9000) == 0 && pread(fd, c, 9000, 0) == 9000 &&
        !memcmp(b, c, 5000) && c[5000] == 0 && c[8999] == 0);
    CHECK(pwrite(fd, "end", 3, 1 << 20) == 3 && fstat(fd, &st) == 0 && st.st_size == (1 << 20) + 3);
    CHECK(pread(fd, c, 10, 500000) == 10 && c[0] == 0);
    CHECK(fsync(fd) == 0);
    char *m = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != MAP_FAILED && !memcmp(m, b, 5000));
    m[100] = 'Z';
    CHECK(msync(m, 8192, MS_SYNC) == 0);
    CHECK(pread(fd, c, 1, 100) == 1 && c[0] == 'Z');
    munmap(m, 8192);
    m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    m[0] = 'Q';
    CHECK(pread(fd, c, 1, 0) == 1 && c[0] == b[0]);
    munmap(m, 4096);
    close(fd);
    snprintf(q, sizeof(q), "%s/dir/t2", base);
    CHECK(rename(p, q) == 0 && access(p, F_OK) < 0 && errno == ENOENT && access(q, R_OK) == 0);
    CHECK(link(q, p) == 0 && stat(p, &st) == 0 && st.st_nlink == 2);
    CHECK(unlink(q) == 0 && stat(p, &st) == 0 && st.st_nlink == 1);
    snprintf(q, sizeof(q), "%s/sym", base);
    CHECK(symlink("t1", q) == 0 && readlink(q, c, 100) == 2 && !memcmp(c, "t1", 2) && lstat(q, &st) == 0 &&
        S_ISLNK(st.st_mode) && stat(q, &st) == 0 && S_ISREG(st.st_mode));
    CHECK(listxattr(p, c, 100) == 0 && llistxattr(q, c, 100) == 0 && listxattr("/none", c, 100) < 0 && errno == ENOENT);
    CHECK(getxattr(p, "user.x", c, 100) < 0 && errno == EOPNOTSUPP && setxattr(p, "user.x", "1", 1, 0) < 0 &&
        errno == EOPNOTSUPP && flistxattr(-1, c, 100) < 0 && errno == EBADF);
    snprintf(q, sizeof(q), "%s/dir", base);
    for (int i = 0; i < 300; i++) {
        char f[300];
        snprintf(f, sizeof(f), "%s/file-with-a-long-name-%d", q, i);
        int x = open(f, O_CREAT | O_WRONLY, 0600);
        if (x < 0 || write(x, f, strlen(f)) < 0) {
            CHECK(!"create");
            break;
        }
        close(x);
    }
    DIR *d = opendir(q);
    struct dirent *e;
    int n = 0, removed = 0;
    while ((e = readdir(d))) {
        n++;
        if (e->d_name[0] == 'f') {
            char f[600];
            snprintf(f, sizeof(f), "%s/%s", q, e->d_name);
            if (n % 2) removed += unlink(f) == 0;
        }
    }
    CHECK(n == 302);
    CHECK(removed > 100);
    rewinddir(d);
    n = 0;
    while ((e = readdir(d))) n++;
    CHECK(n == 302 - removed);
    closedir(d);
    CHECK(rmdir(q) < 0 && errno == ENOTEMPTY);
    d = opendir(q);
    while ((e = readdir(d)))
        if (e->d_name[0] == 'f') {
            char f[600];
            snprintf(f, sizeof(f), "%s/%s", q, e->d_name);
            unlink(f);
        }
    closedir(d);
    CHECK(rmdir(q) == 0);
    snprintf(q, sizeof(q), "%s/sym", base);
    CHECK(unlink(q) == 0 && unlink(p) == 0);
    fd = open(p, O_RDWR | O_CREAT, 0600);
    CHECK(unlink(p) == 0 && write(fd, "x", 1) == 1 && fstat(fd, &st) == 0 && st.st_nlink == 0);
    close(fd);
}

// half compressible
static unsigned pat(unsigned k, unsigned i) { return (k * 2654435761u) ^ (i & 0xfff) * (i >> 9 & 1 ? 1 : 2246822519u); }

static void t_big(const char *base, size_t mb) {
    char p[256];
    section = "big file";
    snprintf(p, sizeof(p), "%s/big", base);
    unsigned *b = malloc(1 << 20);
    int fd = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600);
    double t = now();
    int bad = 0;
    for (size_t k = 0; k < mb; k++) {
        for (int i = 0; i < 1 << 18; i++) b[i] = pat(k, i);
        if (write(fd, b, 1 << 20) != 1 << 20) {
            bad++;
            break;
        }
    }
    fsync(fd);
    double w = now() - t;
    lseek(fd, 0, SEEK_SET);
    t = now();
    for (size_t k = 0; k < mb; k++) {
        if (read(fd, b, 1 << 20) != 1 << 20) {
            bad++;
            break;
        }
        for (int i = 0; i < 1 << 18; i += 37)
            if (b[i] != pat(k, i)) {
                bad++;
                break;
            }
    }
    CHECK(!bad);
    printf("  %zu MiB: write+fsync %.0f MiB/s, read back %.0f MiB/s\n", mb, mb / w, mb / (now() - t));
    close(fd);
    unlink(p);
    free(b);
}

static volatile sig_atomic_t got;
static siginfo_t info;

static void on_sig(int s, siginfo_t *i, void *c) {
    got = s;
    info = *i;
}

static sigjmp_buf jb;
static void on_segv(int s) { siglongjmp(jb, 1); }

static void t_signals(void) {
    section = "signals";
    struct sigaction a = { .sa_sigaction = on_sig, .sa_flags = SA_SIGINFO };
    sigaction(SIGUSR1, &a, NULL);
    sigaction(SIGCHLD, &a, NULL);
    sigaction(SIGALRM, &a, NULL);
    double x = 1.5;
    got = 0;
    kill(getpid(), SIGUSR1);
    CHECK(got == SIGUSR1 && info.si_pid == getpid() && x * 2 == 3.0);
    sigset_t s, o;
    sigemptyset(&s);
    sigaddset(&s, SIGUSR1);
    sigprocmask(SIG_BLOCK, &s, &o);
    got = 0;
    raise(SIGUSR1);
    CHECK(got == 0);
    sigprocmask(SIG_SETMASK, &o, NULL);
    CHECK(got == SIGUSR1);
    got = 0;
    pid_t p = fork();
    if (!p) _exit(7);
    int st;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 7);
    CHECK(got == SIGCHLD && info.si_status == 7);
    p = fork();
    if (!p) {
        signal(SIGTERM, SIG_DFL);
        pause();
        _exit(0);
    }
    usleep(20000);
    kill(p, SIGTERM);
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);
    signal(SIGSEGV, on_segv);
    if (!sigsetjmp(jb, 1)) {
        *(volatile int *)(getppid() * 0ul + 8) = 1;
        CHECK(!"no fault");
    } else CHECK(1);
    if (!sigsetjmp(jb, 1)) {
        *(volatile char *)0xffffffff80000000 = 1;
        CHECK(!"kernel writable");
    } else CHECK(1);
    volatile char *ro = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!sigsetjmp(jb, 1)) {
        ro[0] = 1;
        CHECK(!"ro writable");
    } else CHECK(1);
    char *nx = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    nx[0] = 0xc3;
    if (!sigsetjmp(jb, 1)) {
        ((void (*)(void))nx)();
        CHECK(!"stack executable");
    } else CHECK(1);
    signal(SIGSEGV, SIG_DFL);
    struct itimerval it = { { 0, 0 }, { 0, 30000 } };
    got = 0;
    setitimer(ITIMER_REAL, &it, NULL);
    pause();
    CHECK(got == SIGALRM);
    p = fork();
    if (!p) {
        raise(SIGSTOP);
        _exit(3);
    }
    CHECK(waitpid(p, &st, WUNTRACED) == p && WIFSTOPPED(st));
    kill(p, SIGCONT);
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 3);
    signal(SIGCHLD, SIG_DFL);
}

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static long counter;
static int turn;
static __thread int tls = 5;

static void *worker(void *a) {
    tls += (long)a;
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&mx);
        counter++;
        pthread_mutex_unlock(&mx);
    }
    return (void *)(long)tls;
}

static void *pong(void *a) {
    pthread_mutex_lock(&mx);
    for (int i = 0; i < 2000; i++) {
        while (turn != 1) pthread_cond_wait(&cv, &mx);
        turn = 0;
        pthread_cond_broadcast(&cv);
    }
    pthread_mutex_unlock(&mx);
    return NULL;
}

static void t_threads(void) {
    section = "threads";
    pthread_t t[8];
    void *r;
    long sum = 0;
    for (long i = 0; i < 8; i++) CHECK(pthread_create(&t[i], NULL, worker, (void *)i) == 0);
    for (int i = 0; i < 8; i++) {
        pthread_join(t[i], &r);
        sum += (long)r;
    }
    CHECK(counter == 160000);
    CHECK(sum == 40 + 28 && tls == 5);
    double s = now();
    pthread_create(&t[0], NULL, pong, NULL);
    pthread_mutex_lock(&mx);
    for (int i = 0; i < 2000; i++) {
        while (turn != 0) pthread_cond_wait(&cv, &mx);
        turn = 1;
        pthread_cond_broadcast(&cv);
    }
    pthread_mutex_unlock(&mx);
    pthread_join(t[0], NULL);
    printf("  thread ping-pong: %.1f us per round trip\n", (now() - s) / 2000 * 1e6);
}

static void t_ipc(void) {
    section = "ipc";
    int p[2];
    char b[70000];
    CHECK(pipe(p) == 0);
    pid_t c = fork();
    if (!c) {
        close(p[0]);
        memset(b, 'a', sizeof(b));
        for (int i = 0; i < 20; i++)
            if (write(p[1], b, sizeof(b)) != sizeof(b)) _exit(1);
        _exit(0);
    }
    close(p[1]);
    long n = 0, r;
    while ((r = read(p[0], b, sizeof(b))) > 0) n += r;
    CHECK(n == 1400000);
    close(p[0]);
    int st;
    waitpid(c, &st, 0);
    CHECK(st == 0);
    pipe(p);
    signal(SIGPIPE, SIG_IGN);
    close(p[0]);
    CHECK(write(p[1], "x", 1) < 0 && errno == EPIPE);
    close(p[1]);
    pipe2(p, O_NONBLOCK);
    CHECK(read(p[0], b, 1) < 0 && errno == EAGAIN);
    struct pollfd f = { p[0], POLLIN };
    CHECK(poll(&f, 1, 0) == 0);
    double t = now();
    CHECK(poll(&f, 1, 50) == 0 && now() - t > .045 && now() - t < .2);
    write(p[1], "hi", 2);
    CHECK(poll(&f, 1, 1000) == 1 && f.revents == POLLIN);
    int e = epoll_create1(0), ev = eventfd(0, EFD_NONBLOCK);
    struct epoll_event x = { EPOLLIN, { .u64 = 42 } }, y[4];
    CHECK(epoll_ctl(e, EPOLL_CTL_ADD, ev, &x) == 0 && epoll_wait(e, y, 4, 0) == 0);
    unsigned long long v = 3;
    write(ev, &v, 8);
    CHECK(epoll_wait(e, y, 4, 100) == 1 && y[0].data.u64 == 42);
    CHECK(read(ev, &v, 8) == 8 && v == 3);
    int tf = timerfd_create(CLOCK_MONOTONIC, 0);
    struct itimerspec ts = { { 0, 5000000 }, { 0, 5000000 } };
    timerfd_settime(tf, 0, &ts, NULL);
    usleep(32000);
    CHECK(read(tf, &v, 8) == 8 && v >= 5 && v <= 8);
    close(p[0]);
    close(p[1]);
    close(e);
    close(ev);
    close(tf);
    int l = open("/tmp/lock", O_RDWR | O_CREAT, 0600), l2 = open("/tmp/lock", O_RDWR);
    CHECK(flock(l, LOCK_EX) == 0 && flock(l2, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK);
    close(l);
    CHECK(flock(l2, LOCK_EX | LOCK_NB) == 0);
    struct flock fl = { .l_type = F_WRLCK, .l_start = 10, .l_len = 10 };
    CHECK(fcntl(l2, F_SETLK, &fl) == 0);
    c = fork();
    if (!c) {
        struct flock g = { .l_type = F_WRLCK, .l_start = 15, .l_len = 1 };
        int a = fcntl(l2, F_SETLK, &g) < 0;
        g.l_start = 25;
        _exit(a && fcntl(l2, F_SETLK, &g) == 0 ? 0 : 1);
    }
    waitpid(c, &st, 0);
    CHECK(st == 0);
    close(l2);
}

static void t_tty(void) {
    section = "pty";
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    char b[256];
    CHECK(m >= 0 && grantpt(m) == 0 && unlockpt(m) == 0);
    char *n = ptsname(m);
    CHECK(n != NULL);
    pid_t c = fork();
    if (!c) {
        setsid();
        int s = open(n, O_RDWR);
        dup2(s, 0);
        dup2(s, 1);
        char l[64];
        int k = read(0, l, 64);
        dprintf(1, "got %d [%.*s]\n", k, k - 1, l);
        struct termios t;
        tcgetattr(0, &t);
        cfmakeraw(&t);
        tcsetattr(0, TCSANOW, &t);
        dprintf(1, "raw\n");
        k = read(0, l, 1);
        _exit(k == 1 && l[0] == 3 ? 0 : 1);
    }
    write(m, "helxo\177\177lo\n", 10);
    int k = 0;
    double t = now();
    while (now() - t < 1 && !strstr(b, "raw")) {
        struct pollfd f = { m, POLLIN };
        if (poll(&f, 1, 100) > 0) {
            int r = read(m, b + k, 255 - k);
            if (r <= 0) break;
            k += r;
            b[k] = 0;
        }
    }
    CHECK(strstr(b, "got 6 [hello]\r\n") != NULL);
    write(m, "\003", 1);
    int st = -1;
    waitpid(c, &st, 0);
    CHECK(st == 0);
    close(m);
}

static void t_mem(void) {
    section = "memory";
    size_t sz = 64 << 20;
    char *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    double t = now();
    for (size_t i = 0; i < sz; i += 4096) p[i] = i >> 12;
    printf("  page faults: %.0f ns each\n", (now() - t) / (sz / 4096) * 1e9);
    pid_t c = fork();
    if (!c) {
        int bad = 0;
        for (size_t i = 0; i < sz; i += 4096) {
            bad |= p[i] != (char)(i >> 12);
            p[i] = 9;
        }
        _exit(bad);
    }
    int st;
    waitpid(c, &st, 0);
    CHECK(st == 0);
    int bad = 0;
    for (size_t i = 0; i < sz; i += 4096) bad |= p[i] != (char)(i >> 12);
    CHECK(!bad);
    char *q = mremap(p, sz, sz * 2, MREMAP_MAYMOVE);
    CHECK(q != MAP_FAILED && q[4096 * 5] == 5 && q[sz + 10] == 0);
    CHECK(munmap(q, sz * 2) == 0);
    int *sh = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    c = fork();
    if (!c) {
        *sh = 77;
        _exit(0);
    }
    waitpid(c, NULL, 0);
    CHECK(*sh == 77);
    struct rusage ru = { 0 };
    c = fork();
    if (!c) {  // 20 MB for a moment: the peak counts, not what is left at the end
        p = mmap(NULL, 20 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        memset(p, 1, 20 << 20);
        munmap(p, 20 << 20);
        _exit(0);
    }
    wait4(c, &st, 0, &ru);
    CHECK(ru.ru_maxrss >= 20 << 10 && ru.ru_maxrss < 40 << 10);
    CHECK(!getrusage(RUSAGE_CHILDREN, &ru) && ru.ru_maxrss >= 64 << 10);
    int f = memfd_create("x", 0);
    ftruncate(f, 8192);
    int *a = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0),
        *b = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    a[5] = 99;
    CHECK(b[5] == 99);
    close(f);
    t = now();
    int n = 300;
    for (int i = 0; i < n; i++) {
        c = fork();
        if (!c) _exit(0);
        waitpid(c, NULL, 0);
    }
    printf("  fork+exit+wait: %.0f us\n", (now() - t) / n * 1e6);
    t = now();
    for (int i = 0; i < 100; i++) {
        c = vfork();
        if (!c) {
            execl("/bin/ktest", "ktest", "--true", NULL);
            _exit(1);
        }
        int s;
        waitpid(c, &s, 0);
        if (s) bad = 1;
    }
    CHECK(!bad);
    printf("  vfork+exec+wait: %.0f us\n", (now() - t) / 100 * 1e6);
    t = now();
    for (int i = 0; i < 100000; i++) syscall(SYS_getppid);
    printf("  null system call: %.0f ns\n", (now() - t) / 100000 * 1e9);
}

static void t_misc(void) {
    section = "misc";
    struct utsname u;
    uname(&u);
    CHECK(!strcmp(u.sysname, "VectraOS"));
    char b[4096];
    int f = open("/proc/self/maps", O_RDONLY);
    int n = read(f, b, 4095);
    CHECK(n > 100);
    close(f);
    f = open("/proc/meminfo", O_RDONLY);
    n = read(f, b, 4095);
    b[n > 0 ? n : 0] = 0;
    CHECK(strstr(b, "MemTotal"));
    close(f);
    CHECK(readlink("/proc/self/exe", b, 100) > 0);
    unsigned char r[32] = { 0 };
    CHECK(getentropy(r, 32) == 0 && (r[0] | r[1] | r[2] | r[3]));
    double best = 1;
    for (int i = 0; i < 5; i++) {  // the host may be busy
        double t = now();
        usleep(10000);
        t = now() - t;
        if (t < best) best = t;
    }
    CHECK(best >= .01 && best < .05);
    CHECK(time(NULL) > 1700000000);
    CHECK(chdir("/system") == 0 && getcwd(b, 100) && !strcmp(b, "/system"));
    chdir("/");
    CHECK(!popen("/bin/ktest --echo", "r") && errno == ENOENT);  // there is no shell in this image
    f = open("/dev/stdout", O_WRONLY);
    CHECK(f >= 0);
    close(f);
    CHECK(open("/nope/x", O_RDONLY) < 0 && errno == ENOENT);
    CHECK(open("/system", O_RDWR) < 0 && errno == EISDIR);
}

static int full[2], full_left;
static void *full_sender(void *x) {  // sends datagrams until that fails; nobody takes them
    char b[4096] = "";
    while (send(full[0], b, sizeof(b), 0) > 0);
    full_left = errno;
    return x;
}

// Whoever waits for room in a queue has to hear that the other side, or its own, was shut down. (A datagram never
// raises SIGPIPE.)
static void t_unix_full(void) {
    section = "a full queue that is shut down";
    for (int who = 0; who < 2; who++) {
        pthread_t t;
        CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, full) == 0);
        full_left = 0;
        pthread_create(&t, NULL, full_sender, NULL);
        usleep(60000);
        CHECK(full_left == 0);
        CHECK(shutdown(full[who], who ? SHUT_RD : SHUT_WR) == 0);
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += 3;
        bool back = pthread_timedjoin_np(t, NULL, &until) == 0;
        CHECK(back && full_left == EPIPE);
        CHECK(send(full[0], "x", 1, 0) < 0 && errno == EPIPE);
        close(full[1]);
        CHECK(send(full[0], "x", 1, 0) < 0 && errno == (who ? ECONNREFUSED : EPIPE));
        close(full[0]);
        if (!back) pthread_detach(t);
    }
}

static void t_unix(void) {
    section = "unix sockets";
    int s[2];
    char b[300000];
    struct sockaddr_un a = { AF_UNIX, "/tmp/sock" };
    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, s) == 0);
    CHECK(write(s[0], "one", 3) == 3 && write(s[0], "two!", 4) == 4 && read(s[1], b, 100) == 3 &&
        read(s[1], b, 100) == 4 && !memcmp(b, "two!", 4));
    int m = memfd_create("shared", 0);
    ftruncate(m, 4096);
    char c[CMSG_SPACE(8)] = { 0 };
    struct iovec v = { "fd", 2 };
    struct msghdr h = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = c, .msg_controllen = CMSG_SPACE(4) };
    struct cmsghdr *k = CMSG_FIRSTHDR(&h);
    k->cmsg_level = SOL_SOCKET;
    k->cmsg_type = SCM_RIGHTS;
    k->cmsg_len = CMSG_LEN(4);
    memcpy(CMSG_DATA(k), &m, 4);
    CHECK(sendmsg(s[0], &h, 0) == 2);
    write(m, "through", 7);
    close(m);
    memset(c, 0, sizeof(c));
    v.iov_base = b;
    v.iov_len = 100;
    h.msg_controllen = sizeof(c);
    CHECK(recvmsg(s[1], &h, 0) == 2);
    k = CMSG_FIRSTHDR(&h);
    int got_fd = -1;
    if (k) memcpy(&got_fd, CMSG_DATA(k), 4);
    CHECK(k && k->cmsg_len == CMSG_LEN(4) && got_fd > 2);
    CHECK(pread(got_fd, b, 7, 0) == 7 && !memcmp(b, "through", 7));
    close(got_fd);
    CHECK(send(s[0], b, 1, MSG_DONTWAIT) == 1);
    struct pollfd pf = { s[1], POLLIN };
    CHECK(poll(&pf, 1, 0) == 1 && pf.revents == POLLIN);
    close(s[0]);
    CHECK(read(s[1], b, 9) == 1 && read(s[1], b, 9) == 0);
    CHECK(send(s[1], b, 1, MSG_NOSIGNAL) < 0 && errno == EPIPE);
    close(s[1]);
    unlink(a.sun_path);
    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(bind(l, (void *)&a, sizeof(a)) == 0 && listen(l, 5) == 0);
    struct stat st;
    CHECK(stat(a.sun_path, &st) == 0 && S_ISSOCK(st.st_mode));
    pid_t p = fork();
    if (!p) {
        int x = socket(AF_UNIX, SOCK_STREAM, 0);
        if (connect(x, (void *)&a, sizeof(a))) _exit(1);
        memset(b, 7, sizeof(b));
        for (int i = 0; i < 10; i++) {
            size_t o = 0;
            while (o < sizeof(b)) {
                ssize_t r = write(x, b + o, sizeof(b) - o);
                if (r <= 0) _exit(2);
                o += r;
            }
        }
        shutdown(x, SHUT_WR);
        _exit(read(x, b, 10) == 4 ? 0 : 3);
    }
    int x = accept(l, NULL, NULL);
    struct ucred u;
    socklen_t ul = sizeof(u);
    CHECK(getsockopt(x, SOL_SOCKET, SO_PEERCRED, &u, &ul) == 0 && u.pid == p && u.uid == 0);
    long n = 0, r;
    while ((r = read(x, b, sizeof(b))) > 0) n += r;
    CHECK(n == 3000000);
    write(x, "done", 4);
    int w;
    waitpid(p, &w, 0);
    CHECK(w == 0);
    close(x);
    close(l);
    l = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(connect(l, (void *)&a, sizeof(a)) < 0 && errno == ECONNREFUSED);
    close(l);
    unlink(a.sun_path);
}

static unsigned sum32(const unsigned char *p, size_t n, unsigned h) {
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

static void t_loop(void) {
    section = "loopback tcp";
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a = { AF_INET, htons(8080), { htonl(INADDR_LOOPBACK) } };
    static unsigned char b[1 << 16];
    int total = 40 << 20;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, 4);
    CHECK(bind(l, (void *)&a, sizeof(a)) == 0 && listen(l, 8) == 0);
    double t = now();
    pid_t p = fork();
    if (!p) {
        int x = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(x, (void *)&a, sizeof(a))) _exit(1);
        unsigned h = 1;
        long n = 0;
        ssize_t r;
        while ((r = read(x, b, sizeof(b))) > 0) {
            h = sum32(b, r, h);
            n += r;
        }
        if (n != total) _exit(2);
        write(x, &h, 4);
        _exit(0);
    }
    int x = accept(l, NULL, NULL);
    CHECK(x >= 0);
    unsigned h = 1, g = 0;
    for (int d = 0; d < total; d += sizeof(b)) {
        for (unsigned i = 0; i < sizeof(b); i += 64) b[i] = d >> 8 ^ i >> 3;
        h = sum32(b, sizeof(b), h);
        size_t o = 0;
        while (o < sizeof(b)) {
            ssize_t r = write(x, b + o, sizeof(b) - o);
            if (r <= 0) break;
            o += r;
        }
    }
    shutdown(x, SHUT_WR);
    CHECK(read(x, &g, 4) == 4 && g == h);
    int w;
    waitpid(p, &w, 0);
    CHECK(w == 0);
    printf("  loopback: %.0f MiB/s\n", total / 1048576.0 / (now() - t));
    close(x);
    close(l);
    x = socket(AF_INET, SOCK_STREAM, 0);
    a.sin_port = htons(1);
    CHECK(connect(x, (void *)&a, sizeof(a)) < 0 && errno == ECONNREFUSED);
    close(x);
    x = socket(AF_INET, SOCK_DGRAM, 0);
    a.sin_port = htons(9999);
    CHECK(bind(x, (void *)&a, sizeof(a)) == 0);
    struct pollfd in = { x, POLLIN };
    int sent = 0;
    do {  // a datagram may be lost, and with the option netloss=N some are
        sendto(x, "self", 4, 0, (void *)&a, sizeof(a));
    } while (poll(&in, 1, 300) == 0 && ++sent < 10);
    CHECK(recv(x, b, 99, MSG_DONTWAIT) == 4);
    close(x);
}

// Transfers in both directions with a server on the host (tests/net.sh), checked with a hash.
static void t_net(int port, const char *host) {
    section = "network";
    struct {
        char name[16], driver[16];
        unsigned char mac[6], f[4];
        unsigned short mtu;
        unsigned ip, rest[3];
        unsigned long c[2];
    } n[8];
    int up = 0;
    double t = now();
    while (now() - t < 15 && !up) {
        int k = syscall(1010, 0, n, 8);
        for (int i = 0; i < k; i++)
            if (strcmp(n[i].name, "lo") && n[i].ip) up = 1;
        if (!up) usleep(20000);
    }
    CHECK(up);
    printf("  address after %.2f s\n", now() - t);
    if (!up) return;
    struct sockaddr_in a = { AF_INET, htons(port), { inet_addr(host) } };
    long ping = -1;  // a packet may get lost
    for (int i = 0; i < 4 && ping <= 0; i++) ping = syscall(1010, 4, (unsigned long)a.sin_addr.s_addr, 1000);
    printf("  ping %ld us\n", ping);
    CHECK(ping > 0);
    static unsigned char b[1 << 16];
    for (int dir = 0; dir < 2; dir++) {
        int x = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(connect(x, (void *)&a, sizeof(a)) == 0);
        unsigned len = 0, h = 2166136261u, g = 0;
        t = now();
        write(x, dir ? "U" : "D", 1);
        if (!dir) {
            CHECK(recv(x, &len, 4, MSG_WAITALL) == 4);
            unsigned d = 0;
            ssize_t r;
            while (d < len && (r = read(x, b, len - d < sizeof(b) ? len - d : sizeof(b))) > 0) {
                h = sum32(b, r, h);
                d += r;
            }
            CHECK(d == len);
            CHECK(recv(x, &g, 4, MSG_WAITALL) == 4 && g == h);
            CHECK(read(x, b, 1) == 0);
        } else {
            len = 24 << 20;
            write(x, &len, 4);
            for (unsigned d = 0; d < len; d += sizeof(b)) {
                for (unsigned i = 0; i < sizeof(b); i += 16) b[i] = d >> 12 ^ i;
                h = sum32(b, sizeof(b), h);
                size_t o = 0;
                while (o < sizeof(b)) {
                    ssize_t r = write(x, b + o, sizeof(b) - o);
                    if (r <= 0) {
                        CHECK(!"upload");
                        d = len;
                        break;
                    }
                    o += r;
                }
            }
            CHECK(recv(x, &g, 4, MSG_WAITALL) == 4 && g == h);
        }
        printf("  %s: %.1f MiB/s\n", dir ? "upload" : "download", len / 1048576.0 / (now() - t));
        close(x);
    }
    int l = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    a.sin_port = htons(port);
    CHECK(connect(l, (void *)&a, sizeof(a)) < 0 && errno == EINPROGRESS);
    struct pollfd p = { l, POLLOUT };
    int e = 1;
    socklen_t el = 4;
    // With lost packets this can take a while: the other side repeats its answer only after several seconds.
    CHECK(poll(&p, 1, 20000) == 1 && getsockopt(l, SOL_SOCKET, SO_ERROR, &e, &el) == 0 && e == 0);
    close(l);
    if (access("/etc", F_OK)) mkdir("/etc", 0755);
    FILE *f = fopen("/etc/resolv.conf", "w");
    fputs("nameserver 10.0.2.3\n", f);
    fclose(f);
    struct addrinfo *ai = NULL, hi = { .ai_socktype = SOCK_STREAM };
    int r = getaddrinfo("example.com", "80", &hi, &ai);
    printf("  DNS lookup: %s\n", r ? gai_strerror(r) : inet_ntoa(((struct sockaddr_in *)ai->ai_addr)->sin_addr));
}

static void burn(void) {
    volatile double x = 1;
    double t = now();
    while (now() - t < .5) x = x * 1.0000001;
}

static void t_smp(void) {
    section = "smp";
    int n = sysconf(_SC_NPROCESSORS_ONLN);
    double t = now();
    for (int i = 0; i < n; i++)
        if (!fork()) {
            burn();
            _exit(0);
        }
    while (wait(NULL) > 0);
    double d = now() - t;
    printf("  %d CPUs, parallel burn took %.2f s\n", n, d);
    CHECK(d < .8);
}

// Copy on write with three threads: the first makes the kernel replace a page, the second writes to the new page and
// raises a flag, and the third, whose processor still knew the old page, has to see what was written as soon as it sees
// the flag.
static struct {
    volatile unsigned *mem;
    int pages, ready, copied, told;
} order;

static void order_wait(int *v, int to) {
    for (int n = 0; __atomic_load_n(v, __ATOMIC_ACQUIRE) < to; n++)
        if (n > 20000) sched_yield();
}

static void *order_copier(void *a) {
    for (int i = 1; i <= order.pages; i++) {
        order_wait(&order.ready, i);
        order.mem[i * 1024] = i;
        __atomic_store_n(&order.copied, i, __ATOMIC_RELEASE);
    }
    return a;
}

static void *order_writer(void *a) {
    for (int i = 1; i <= order.pages; i++) {
        order_wait(&order.ready, i);
        for (volatile int d = i * 37 % 3000; d; d--) {}  // at another moment every time
        order.mem[i * 1024 + 1] = i;
        __atomic_store_n(&order.told, i, __ATOMIC_RELEASE);
    }
    return a;
}

static int order_missed(
    int pages, bool used) {  // used: pages with contents, shared with a child, instead of untouched ones
    size_t len = (pages + 1) * 4096UL;
    int missed = 0;
    pthread_t t[2];
    memset(&order, 0, sizeof(order));
    order.pages = pages;
    order.mem = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (used) memset((void *)order.mem, 0x11, len);
    pid_t child = used ? fork() : 0;
    if (used && !child)
        for (;;) pause();
    pthread_create(&t[0], NULL, order_copier, NULL);
    pthread_create(&t[1], NULL, order_writer, NULL);
    for (int i = 1; i <= pages; i++) {
        volatile unsigned *w = &order.mem[i * 1024 + 1];
        if (*w != (used ? 0x11111111u : 0)) missed++;
        __atomic_store_n(&order.ready, i, __ATOMIC_RELEASE);
        for (int n = 0; __atomic_load_n(&order.told, __ATOMIC_ACQUIRE) < i; n++) {
            (void)*w;
            if (n > 20000) sched_yield();
        }
        if (*w != (unsigned)i) missed++;
        order_wait(&order.copied, i);
    }
    pthread_join(t[0], NULL);
    pthread_join(t[1], NULL);
    if (used) {
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
    }
    munmap((void *)order.mem, len);
    return missed;
}

static void t_order(void) {
    section = "order";
    int pages = sysconf(_SC_NPROCESSORS_ONLN) > 2 ? 4000 : 200, fresh = order_missed(pages, false),
        used = order_missed(pages, true);
    if (fresh || used) printf("  old contents seen: %d of untouched, %d of shared pages\n", fresh, used);
    CHECK(fresh == 0);
    CHECK(used == 0);
}

// Foreign file systems: prints a hash per existing file for the host to compare, then writes files the host will check.
static void hash_tree(const char *dir, int depth) {
    DIR *d = opendir(dir);
    struct dirent *e;
    static unsigned char b[1 << 16];
    if (!d) {
        printf("hash: cannot open %s\n", dir);
        failed++;
        return;
    }
    while ((e = readdir(d))) {
        char p[1500];
        struct stat st;
        if (e->d_name[0] == '.' && (!e->d_name[1] || e->d_name[1] == '.')) continue;
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        if (lstat(p, &st)) {
            printf("hash: cannot stat %s\n", p);
            failed++;
            continue;
        }
        if (S_ISDIR(st.st_mode)) hash_tree(p, depth + 1);
        else if (S_ISREG(st.st_mode)) {
            int f = open(p, O_RDONLY);
            unsigned h = 2166136261u;
            ssize_t r;
            long n = 0;
            while ((r = read(f, b, sizeof(b))) > 0) {
                h = sum32(b, r, h);
                n += r;
            }
            close(f);
            printf("hash: %08x %ld %s\n", h, n, p + 8);
            CHECK(n == st.st_size);
        }
    }
    closedir(d);
}

static void t_foreign(char *dev, const char *fs, int write_it) {
    dev[strcspn(dev, " \n")] = 0;
    mkdir("/mnt/f", 0755);
    section = fs;
    int e = -1;
    for (int i = 0; i < 50 && (e = mount(dev, "/mnt/f", fs, write_it ? 0 : MS_RDONLY, "uid=0")); i++) usleep(100000);
    CHECK(e == 0);
    if (e) return;
    double t = now();
    hash_tree("/mnt/f/", 0);
    printf("  %s: hashed in %.2f s\n", fs, now() - t);
    if (write_it) {
        char p[300];
        static unsigned char b[100000];
        struct stat st;
        CHECK(mkdir("/mnt/f/New Folder", 0755) == 0);
        for (int i = 0; i < 120; i++) {
            snprintf(p, sizeof(p), "/mnt/f/New Folder/Datei mit langem Namen \303\274 %03d.txt", i);
            int n = i * 733;
            for (int k = 0; k < n; k++) b[k] = k * i >> 3;
            int f = open(p, O_CREAT | O_RDWR | O_EXCL, 0644);
            CHECK(f >= 0 && write(f, b, n) == n);
            close(f);
        }
        for (int i = 0; i < 120; i += 3) {
            snprintf(p, sizeof(p), "/mnt/f/New Folder/Datei mit langem Namen \303\274 %03d.txt", i);
            CHECK(unlink(p) == 0);
        }
        for (int i = 1; i < 120; i += 6) {
            char q[300];
            snprintf(p, sizeof(p), "/mnt/f/New Folder/Datei mit langem Namen \303\274 %03d.txt", i);
            snprintf(q, sizeof(q), "/mnt/f/MOVED%d.BIN", i);
            CHECK(rename(p, q) == 0);
        }
        CHECK(stat("/mnt/f/moved7.bin", &st) == 0 && st.st_size == 7 * 733);
        CHECK(rmdir("/mnt/f/New Folder") < 0 && errno == ENOTEMPTY);
        int f = open("/mnt/f/sparse.dat", O_CREAT | O_RDWR, 0644);
        CHECK(pwrite(f, "end", 3, 200000) == 3);
        CHECK(ftruncate(f, 300000) == 0 && ftruncate(f, 250000) == 0);
        CHECK(pread(f, b, 100, 100000) == 100 && b[0] == 0 && b[99] == 0 && pread(f, b, 3, 200000) == 3 &&
            !memcmp(b, "end", 3));
        close(f);
        t_big("/mnt/f", 24);
        CHECK(mkdir("/mnt/f/a", 0755) == 0 && mkdir("/mnt/f/a/b", 0755) == 0 && rename("/mnt/f/a/b", "/mnt/f/c") == 0 &&
            rmdir("/mnt/f/a") == 0);
        f = open("/mnt/f/over.txt", O_CREAT | O_WRONLY, 0644);
        write(f, "old", 3);
        close(f);
        f = open("/mnt/f/tmp.txt", O_CREAT | O_WRONLY, 0644);
        write(f, "new content", 11);
        close(f);
        CHECK(
            rename("/mnt/f/tmp.txt", "/mnt/f/over.txt") == 0 && stat("/mnt/f/over.txt", &st) == 0 && st.st_size == 11);
    }
    CHECK(umount("/mnt/f") == 0);
    if (write_it) {
        CHECK(mount(dev, "/mnt/f", fs, MS_RDONLY, NULL) == 0);
        printf("hash: again\n");
        hash_tree("/mnt/f/", 0);
        CHECK(umount("/mnt/f") == 0);
    }
}

// Endless metadata churn; the harness kills the machine at a random moment and checks the disk from the host.
static void churn(const char *dir) {
    unsigned seed = time(NULL) ^ (unsigned)(now() * 1e6);
    int n = 0;
    for (int who = 0; who < 3; who++)
        if (!fork())
            for (seed += who * 7919;; n++) {
                char a[128], b[128];
                int k = rand_r(&seed) % 200;
                snprintf(a, sizeof(a), "%s/d%d/f%d", dir, k % 7, k);
                snprintf(b, sizeof(b), "%s/d%d/g%d", dir, (k + 3) % 7, rand_r(&seed) % 200);
                for (int i = 0; i < 7 && n == 0; i++) {
                    char d[128];
                    snprintf(d, sizeof(d), "%s/d%d", dir, i);
                    mkdir(d, 0755);
                }
                switch (rand_r(&seed) % 6) {
                case 0:
                case 1: {
                    int f = open(a, O_CREAT | O_RDWR, 0644);
                    static char buf[300000];
                    int len = rand_r(&seed) % sizeof(buf);
                    memset(buf, k, len);
                    if (f >= 0) {
                        lseek(f, rand_r(&seed) % 100000, SEEK_SET);
                        write(f, buf, len);
                        if (k % 5 == 0) fsync(f);
                        close(f);
                    }
                    break;
                }
                case 2: rename(a, b); break;
                case 3: unlink(b); break;
                case 4: link(a, b); break;
                case 5: truncate(a, rand_r(&seed) % 200000); break;
                }
                if (n == 200 && who == 0) printf("ktest: churning\n");
            }
    for (;;) pause();
}

struct ev {
    unsigned long t;
    unsigned short type, code;
    int value;
};

static void t_input(int secs) {  // prints what arrives; the harness compares it with what it sent
    int fd = open("/dev/input/events", O_RDONLY);
    struct ev e[64];
    double end = now() + secs;
    struct pollfd p = { fd, POLLIN, 0 };
    section = "input";
    CHECK(fd >= 0);
    sleep(2);
    printf("ktest: input ready\n");
    while (now() < end)
        if (poll(&p, 1, 100) > 0) {
            int n = read(fd, e, sizeof(e)) / (int)sizeof(*e);
            for (int i = 0; i < n; i++) printf("ev %d %d %d\n", e[i].type, e[i].code, e[i].value);
        }
    printf("ktest: input done\n");
}

static void t_blk(void) {  // disk images as devices, encrypted volumes on them, and what happens to devices in use
    section = "block devices";
    const char *img = "/tmp/blk.img";
    static char b[65536], c[65536];
    for (int i = 0; i < (int)sizeof(b); i++) b[i] = i * 7 + i / 256;
    int f = open(img, O_CREAT | O_TRUNC | O_RDWR, 0600);
    CHECK(f >= 0 && ftruncate(f, 8 << 20) == 0);
    long n = syscall(1013, 0, f, 0);
    CHECK(n >= 0);
    char dev[32], name[16];
    snprintf(name, sizeof(name), "loop%ld", n);
    snprintf(dev, sizeof(dev), "/dev/%s", name);
    CHECK(syscall(1013, 0, -1, 0) < 0 && errno == EBADF);
    int d = open("/tmp", O_RDONLY);
    CHECK(syscall(1013, 0, d, 0) < 0 && errno == EINVAL);
    close(d);
    d = open(dev, O_RDWR);
    CHECK(d >= 0 && pwrite(d, b, sizeof(b), 1 << 20) == sizeof(b) && pread(f, c, sizeof(c), 1 << 20) == sizeof(c) &&
        !memcmp(b, c, sizeof(b)));
    // open: cannot be taken away
    CHECK(syscall(1013, 1, n, 0) < 0 && errno == EBUSY);
    memset(c, 0, sizeof(c));
    CHECK(pwrite(d, c, sizeof(c), 1 << 20) == sizeof(c));
    close(d);
    CHECK(syscall(1007, name, "secret one", 10) == 0);
    CHECK(syscall(1006, name, "wrong", 5, "tcrypt") < 0 && errno == ENOKEY);
    CHECK(syscall(1006, name, "secret one", 10, "tcrypt") == 0);
    CHECK(syscall(1013, 1, n, 0) < 0 && errno == EBUSY);
    d = open("/dev/tcrypt", O_RDWR);
    CHECK(d >= 0 && pwrite(d, b, sizeof(b), 4096) == sizeof(b) && fsync(d) == 0);
    CHECK(syscall(1014, "tcrypt") < 0 && errno == EBUSY);
    close(d);
    CHECK(syscall(1014, "tcrypt") == 0 && access("/dev/tcrypt", F_OK) < 0);
    CHECK(syscall(1014, "tcrypt") < 0 && errno == ENODEV);
    CHECK(syscall(1014, name) < 0);
    // nothing of it can be read in the image
    int same = 0;
    for (int o = 0; o < 8 << 20; o += sizeof(c)) {
        CHECK(pread(f, c, sizeof(c), o) == sizeof(c));
        same |= !!memmem(c, sizeof(c), b, 64);
    }
    CHECK(!same);
    CHECK(syscall(1006, name, "secret one", 10, "tcrypt") == 0);
    d = open("/dev/tcrypt", O_RDONLY);
    memset(c, 0, sizeof(c));
    CHECK(pread(d, c, sizeof(c), 4096) == sizeof(c) && !memcmp(b, c, sizeof(b)));
    close(d);
    CHECK(syscall(1014, "tcrypt") == 0);
    CHECK(syscall(1013, 1, n, 0) == 0 && access(dev, F_OK) < 0);
    CHECK(syscall(1013, 1, n, 0) < 0 && errno == ENODEV);
    // read only
    n = syscall(1013, 0, f, 1);
    CHECK(n >= 0);
    snprintf(dev, sizeof(dev), "/dev/loop%ld", n);
    d = open(dev, O_RDWR);
    CHECK(d < 0 || pwrite(d, b, 512, 0) < 0);
    if (d >= 0) close(d);
    CHECK(syscall(1013, 1, n, 0) == 0);
    // no file system: no device stays behind
    mkdir("/tmp/blk", 0755);
    CHECK(mount(img, "/tmp/blk", "vfat", 0, NULL) < 0);
    CHECK(access("/dev/loop0", F_OK) < 0);
    d = open("/dev/null", O_PATH);
    CHECK(d >= 0 && write(d, "x", 1) < 0 && errno == EBADF);
    CHECK(ioctl(d, 0x1261) < 0);
    close(d);
    close(f);
    unlink(img);
}

static long room(const char *at) {
    struct statvfs v;
    return statvfs(at, &v) ? -1 : (long)v.f_bavail;
}

static void t_space(void) {  // what waits to be written counts once, and may shrink before the disk is called full
    section = "space";
    static char b[256 << 10];
    char p[64];
    int in = open("/system/empty.img", O_RDONLY), f = open("/tmp/space.img", O_CREAT | O_RDWR, 0600);
    long n = 0, w, all;
    while ((w = read(in, b, sizeof(b))) > 0) n += write(f, b, w);
    close(in);
    close(f);
    mkdir("/tmp/space", 0755);
    CHECK(n == 16 << 20 && mount("/tmp/space.img", "/tmp/space", "vecfs", 0, NULL) == 0);
    all = room("/tmp/space");
    f = open("/tmp/space/lines", O_CREAT | O_RDWR, 0644);
    for (int i = 0; i < 20000; i++) write(f, "0123456789", 10);
    CHECK(room("/tmp/space") >= all - 80);
    close(f);
    f = open("/tmp/space/small", O_CREAT | O_RDWR, 0644);
    for (int i = 0; i < 2000; i++) {
        pwrite(f, b, 100, 0);
        fsync(f);
    }
    CHECK(room("/tmp/space") >= all - 80);
    close(f);
    // 25 MB of text in 100 files on a disk of 16 MB
    int ok = 0;
    memset(b, 'x', sizeof(b));
    for (int i = 0; i < 100; i++) {
        snprintf(p, sizeof(p), "/tmp/space/text%d", i);
        f = open(p, O_CREAT | O_RDWR, 0644);
        ok += write(f, b, sizeof(b)) == sizeof(b);
        close(f);
    }
    CHECK(ok == 100);
    // random bytes do not shrink: the disk gets full, says so, and has its room back afterwards
    in = open("/dev/urandom", O_RDONLY);
    CHECK(read(in, b, sizeof(b)) == sizeof(b));
    close(in);
    f = open("/tmp/space/random", O_CREAT | O_RDWR, 0644);
    for (n = 0; (w = write(f, b, sizeof(b))) > 0; n += w);
    CHECK(w < 0 && errno == ENOSPC && n > 12 << 20 && n < 16 << 20);
    CHECK(fsync(f) == 0 && close(f) == 0 && unlink("/tmp/space/random") == 0);
    sync();
    CHECK(room("/tmp/space") >= all - 1200);
    CHECK(umount("/tmp/space") == 0 && unlink("/tmp/space.img") == 0);
}

static int try_mount(const char *d, const char *t, const char *fs) {
    int e = -1;
    for (int i = 0; i < 100 && (e = mount(d, t, fs, 0, NULL)); i++) usleep(100000);
    return e;
}

static void t_hotplug(void) {  // the harness pulls the stick while files are written, then plugs it in again
    section = "hotplug";
    mkdir("/mnt/t", 0755);
    char b[8192], p[64];
    int i = 0;
    memset(b, 7, sizeof(b));
    CHECK(try_mount("/dev/sda", "/mnt/t", "vecfs") == 0);
    int raw = open("/dev/sda", O_RDONLY);
    CHECK(raw >= 0 && read(raw, b, 4096) == 4096);
    memset(b, 7, sizeof(b));
    printf("ktest: writing\n");
    for (;; i++) {
        snprintf(p, 64, "/mnt/t/f%d", i);
        int fd = open(p, O_CREAT | O_WRONLY, 0644);
        if (fd < 0) break;
        int ok = write(fd, b, sizeof(b)) == sizeof(b) && fsync(fd) == 0;
        close(fd);
        if (!ok) break;
    }
    printf("  %d files before the stick was pulled (errno %d)\n", i, errno);
    CHECK(i > 3);
    CHECK(umount2("/mnt/t", MNT_DETACH) == 0);
    CHECK(access("/dev/sda", F_OK) < 0);
    CHECK(pread(raw, p, 64, 0) < 0 && fsync(raw) < 0 && close(raw) == 0);
    printf("ktest: unplugged\n");
    CHECK(try_mount("/dev/sdb", "/mnt/t", "vecfs") == 0);
    int good = 0;
    for (int k = 0; k < i; k++) {
        char c[8192];
        snprintf(p, 64, "/mnt/t/f%d", k);
        int fd = open(p, O_RDONLY);
        good += fd >= 0 && read(fd, c, sizeof(c)) == sizeof(c) && !memcmp(b, c, sizeof(c));
        close(fd);
    }
    printf("  %d of %d synced files are back\n", good, i);
    CHECK(good == i);
    CHECK(umount("/mnt/t") == 0);
}

static void t_audio(void) {  // tones in both channels, a volume change and a pause; the harness analyses the recording
    section = "audio";
    int fd = open("/dev/audio", O_WRONLY);
    short b[960];
    struct {
        unsigned vol, mute, mic, hp;
        char name[48];
    } m;
    CHECK(fd >= 0);
    if (fd < 0) return;
    int tap = open("/dev/audiomix", O_RDONLY | O_NONBLOCK);
    CHECK(tap >= 0);
    CHECK(open("/dev/audiomix", O_RDWR) < 0);
    CHECK(ioctl(fd, 0x5706, &m) == 0);
    printf("  card: %s, volume %u\n", m.name, m.vol);
    m.vol = 100;
    CHECK(ioctl(fd, 0x5707, &m) == 0);
    // quarter-wave table is enough: triangle waves
    unsigned pl = 0, pr = 0;
    double t = now();
    for (int i = 0; i < 300; i++) {
        for (int k = 0; k < 480; k++) {
            pl += 39370534;
            pr += 78741068;
            int l = (int)(pl >> 16) - 32768, r = (int)(pr >> 16) - 32768;
            b[k * 2] = (abs(l) - 16384) / 2;
            b[k * 2 + 1] = (abs(r) - 16384) / 2;
        }
        if (write(fd, b, 1920) != 1920) break;
    }
    CHECK(ioctl(fd, 0x5705, 0) == 0);
    t = now() - t;
    printf("  3 s of sound took %.2f s\n", t);
    CHECK(t > 2.7 && t < 3.4);
    {
        static short x[4096];
        int top = 0, n = 0, k;
        while ((k = read(tap, x, sizeof(x))) > 0) {
            n += k / 4;
            for (int i = 0; i < k / 2; i++)
                if (abs(x[i]) > top) top = abs(x[i]);
        }
        printf("  heard %d frames of the mix, up to %d\n", n, top);
        CHECK(n > 8000 && top > 7000 && top < 8400);
        close(tap);
    }
    // whoever may play may not listen
    if (!fork()) {
        int bad = syscall(1003, "stdio rpath wpath audio") != 0;
        bad |= open("/dev/audio", O_RDONLY) >= 0 || errno != EPERM;
        bad |= open("/dev/audiomix", O_RDONLY) >= 0 || errno != EPERM;
        int o = open("/dev/audio", O_WRONLY);
        bad |= o < 0;
        _exit(bad);
    }
    int st = 0;
    wait(&st);
    CHECK(st == 0);
    close(fd);
    int rec = open("/dev/audio", O_RDONLY);
    if (rec >= 0) {
        char c[4096];
        long n = 0;
        t = now();
        while (n < 96000 && now() - t < 3) n += read(rec, c, sizeof(c));
        t = now() - t;
        printf("  recorded %ld bytes in %.2f s\n", n, t);
        CHECK(t > .4 && t < .7);
        close(rec);
    } else printf("  no microphone\n");
}

static void t_modes(void) {
    section = "modes";
    unsigned info[8], m[64][2];
    int fd = open("/dev/fb0", O_RDWR);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK(ioctl(fd, 0x5601, info) == 0);
    int n = ioctl(fd, 0x5603, m);
    printf("  %ux%u, %d modes\n", info[0], info[1], n);
    CHECK(n > 0);
    for (int i = 0; i < n; i += 4) {
        if (ioctl(fd, 0x5602, m[i])) {
            printf("  %ux%u refused\n", m[i][0], m[i][1]);
            continue;
        }
        ioctl(fd, 0x5601, info);
        CHECK(info[0] == m[i][0] && info[1] == m[i][1]);
        size_t len = info[2] * info[1];
        unsigned *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        CHECK(p != MAP_FAILED);
        if (p == MAP_FAILED) continue;
        for (unsigned y = 0; y < info[1]; y++)
            for (unsigned x = 0; x < info[0]; x++)
                p[y * info[2] / 4 + x] =
                    (x * 255 / info[0]) << 16 | (y * 255 / info[1]) << 8 | ((x / 32 + y / 32) & 1) * 80;
        unsigned all[4] = { 0, 0, info[0], info[1] };
        ioctl(fd, 0x5604, all);
        munmap(p, len);
        printf("ktest: showing %ux%u\n", info[0], info[1]);
        usleep(300000);
    }
    close(fd);
}

// ---- the sandbox: what a locked-in program may still do, and the ways out that have to be closed
static bool no(long r, int e) {
    if (r == -1 && errno == e) return true;
    printf("  (result %ld, errno %d instead of %d)\n", r, errno, e);
    return false;
}

static int can(const char *p, int fl) {
    int f = open(p, fl, 0644);
    if (f < 0) return -1;
    close(f);
    return 0;
}

static void put_file(const char *p, const char *s) {
    int f = open(p, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (f >= 0) {
        if (write(f, s, strlen(s)) < 0) perror(p);
        close(f);
    }
}

static void *nap(void *x) { return x; }
static int sb_out, sb_file, sb_sock[2];
static pid_t sb_other;

static void sb_paths(const char *arg) {
    (void)arg;
    section = "unveil";
    struct stat st;
    char b[64];
    int f;
    CHECK(syscall(1004, "/tmp/sb/in", "rwc") == 0 && syscall(1004, "/tmp/sb/ro", "r") == 0 &&
        syscall(1004, "/proc", "r") == 0 && syscall(1004, NULL, NULL) == 0);
    CHECK(can("/tmp/sb/in/a", O_RDWR) == 0 && can("/tmp/sb/in/new", O_CREAT | O_WRONLY) == 0 &&
        mkdir("/tmp/sb/in/dir", 0755) == 0 && rename("/tmp/sb/in/new", "/tmp/sb/in/dir/new") == 0 &&
        unlink("/tmp/sb/in/dir/new") == 0 && rmdir("/tmp/sb/in/dir") == 0);
    CHECK(no(can("/tmp/sb/out/a", O_RDONLY), ENOENT));
    CHECK(no(stat("/tmp/sb/out", &st), ENOENT));
    CHECK(no(can("/tmp/sb/in/../out/a", O_RDONLY), ENOENT));
    CHECK(no(can("/tmp/sb/in/leave", O_RDONLY), ENOENT));
    CHECK(no(can("/", O_RDONLY | O_DIRECTORY), ENOENT));
    CHECK(no(can("tmp/sb/out/a", O_RDONLY), ENOENT));
    CHECK(no(chdir("/tmp/sb/out"), ENOENT));
    CHECK(no(can("/etc/passwd", O_RDONLY), ENOENT));
    f = openat(sb_out, "a", O_RDONLY);
    CHECK(no(f, ENOENT));
    CHECK(fchdir(sb_out) == 0 && no(can("a", O_RDONLY), ENOENT));
    snprintf(b, sizeof(b), "/proc/self/fd/%d/a", sb_out);
    CHECK(can(b, O_RDONLY) < 0);
    CHECK(can("/proc/self/root/tmp/sb/out/a", O_RDONLY) < 0);
    CHECK(can("/proc/1/root/tmp/sb/out/a", O_RDONLY) < 0);
    CHECK(can("/proc/1/cwd/tmp/sb/out/a", O_RDONLY) < 0);
    CHECK(read(sb_file, b, 3) == 3 && !memcmp(b, "out", 3));  // what was open before stays open
    section = "unveil, reading only";
    CHECK(can("/tmp/sb/ro/a", O_RDONLY) == 0);
    CHECK(no(can("/tmp/sb/ro/a", O_WRONLY), EACCES));
    CHECK(no(can("/tmp/sb/ro/a", O_RDONLY | O_TRUNC), EACCES));
    CHECK(no(can("/tmp/sb/ro/n", O_CREAT | O_WRONLY), EACCES));
    CHECK(no(mkdir("/tmp/sb/ro/n", 0755), EACCES));
    CHECK(no(unlink("/tmp/sb/ro/a"), EACCES));
    CHECK(no(symlink("a", "/tmp/sb/ro/s"), EACCES));
    CHECK(no(mkfifo("/tmp/sb/ro/p", 0644), EACCES));
    CHECK(no(chmod("/tmp/sb/ro/a", 0600), EACCES));
    CHECK(no(chown("/tmp/sb/ro/a", 1, 1), EACCES));
    CHECK(no(truncate("/tmp/sb/ro/a", 0), EACCES));
    CHECK(no(utimes("/tmp/sb/ro/a", NULL), EACCES));
    f = open("/tmp/sb/ro/a", O_RDONLY);
    CHECK(no(fchmod(f, 0600), EACCES));
    CHECK(no(fchown(f, 1, 1), EACCES));
    CHECK(no(futimens(f, NULL), EACCES));
    close(f);
    CHECK(no(link("/tmp/sb/ro/a", "/tmp/sb/in/hard"), EPERM));
    CHECK(no(rename("/tmp/sb/ro/a", "/tmp/sb/in/moved"), EACCES));
    CHECK(no(rename("/tmp/sb/in/a", "/tmp/sb/ro/moved"), EACCES));
    execl("/tmp/sb/ro/true", "true", NULL);
    CHECK(errno == EACCES);
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/tmp/sb/ro/sock" };
    f = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(no(connect(f, (void *)&a, sizeof(a)), EACCES));
    strcpy(a.sun_path, "/tmp/sb/ro/mine");
    CHECK(no(bind(f, (void *)&a, sizeof(a)), EACCES));
    strcpy(a.sun_path, "/tmp/sb/out/sock");
    CHECK(no(connect(f, (void *)&a, sizeof(a)), ENOENT));
    close(f);
    section = "unveil, locked";
    CHECK(no(syscall(1004, "/tmp/sb/out", "r"), ENOENT));
    CHECK(no(syscall(1004, "/", "rwxc"), ENOENT));
    CHECK(no(syscall(1004, "/tmp/sb/ro", "rw"), EPERM));
    CHECK(no(syscall(1004, "/tmp/sb/in", "rwxc"), EPERM));
    CHECK(syscall(1004, "/tmp/sb/in", "r") == 0 && no(can("/tmp/sb/in/a", O_WRONLY), EACCES) &&
        can("/tmp/sb/in/a", O_RDONLY) == 0);
    CHECK(no(syscall(1004, "/tmp/sb/in", "rw"), EPERM));
    // children inherit it
    pid_t p = fork();
    if (!p)
        _exit(can("/tmp/sb/in/a", O_RDONLY) == 0 && can("/tmp/sb/out/a", O_RDONLY) < 0 &&
                    syscall(1004, "/tmp/sb/in", "rw") < 0
                ? 0
                : 1);
    int w;
    CHECK(waitpid(p, &w, 0) == p && w == 0);
}

static void sb_rights(const char *arg) {
    (void)arg;
    section = "pledge";
    char b[4096];
    int f, w;
    pthread_t t;
    static char page[4096];
    f = open("/proc/self/status", O_RDONLY);
    int n = read(f, b, sizeof(b) - 1);
    close(f);
    b[n > 0 ? n : 0] = 0;
    CHECK(strstr(b, "\nSandbox:\t0"));
    CHECK(no(syscall(1003, "stdio nonsense"), EINVAL));
    CHECK(syscall(1003, "stdio rpath unix") == 0);
    f = open("/proc/self/status", O_RDONLY);
    n = read(f, b, sizeof(b) - 1);
    close(f);
    b[n > 0 ? n : 0] = 0;
    CHECK(strstr(b, "\nSandbox:\t1"));
    CHECK(can("/tmp/sb/out/a", O_RDONLY) == 0);
    CHECK(no(can("/tmp/sb/in/a", O_WRONLY), EPERM));
    CHECK(no(can("/tmp/sb/in/x", O_CREAT | O_RDONLY), EPERM));
    CHECK(no(unlink("/tmp/sb/in/a"), EPERM));
    CHECK(no(mkdir("/tmp/sb/in/d", 0755), EPERM));
    CHECK(no(rename("/tmp/sb/in/a", "/tmp/sb/in/b"), EPERM));
    CHECK(no(symlink("a", "/tmp/sb/in/l"), EPERM));
    CHECK(no(link("/tmp/sb/in/a", "/tmp/sb/in/l"), EPERM));
    CHECK(no(chmod("/tmp/sb/in/a", 0600), EPERM));
    CHECK(no(truncate("/tmp/sb/in/a", 0), EPERM));
    CHECK(no(utimes("/tmp/sb/in/a", NULL), EPERM));
    CHECK(no(socket(AF_INET, SOCK_STREAM, 0), EPERM));
    CHECK(no(socket(AF_INET, SOCK_DGRAM, 0), EPERM));
    CHECK(write(sb_sock[0], "x", 1) == 1);
    CHECK((f = socket(AF_UNIX, SOCK_STREAM, 0)) >= 0);
    close(f);
    CHECK(no(fork(), EPERM));
    CHECK(pthread_create(&t, NULL, nap, NULL) == 0 && pthread_join(t, NULL) == 0);
    execl("/init", "init", "--true", NULL);
    CHECK(errno == EPERM);
    CHECK(no(kill(sb_other, SIGKILL), EPERM));
    CHECK(no(kill(sb_other, 0), EPERM));
    CHECK(no(setpriority(PRIO_PROCESS, sb_other, 5), EPERM));
    signal(SIGUSR1, SIG_IGN);
    CHECK(kill(getpid(), SIGUSR1) == 0);
    // musl's mmap() would report ENOMEM
    void *m;
    CHECK(no(
        syscall(SYS_mmap, NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), EPERM));
    CHECK(no(mprotect((void *)((uintptr_t)(page + 4095) & ~4095ul), 4096, PROT_READ | PROT_EXEC), EPERM));
    m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(m != MAP_FAILED);
    CHECK(no(mount("tmpfs", "/tmp/sb/in", "tmpfs", 0, NULL), EPERM));
    CHECK(no(umount("/proc"), EPERM));
    CHECK(no(syscall(1000, b, 1), EPERM));
    CHECK(no(syscall(1002, b, 1), EPERM));
    CHECK(no(syscall(1005, b, 100, 0), EPERM));
    CHECK(no(syscall(1010, 0, b, 1), EPERM));
    CHECK(no(syscall(1010, 6, b, 1), EPERM));
    // rights never come back
    CHECK(syscall(1003, "stdio rpath wpath inet unix proc exec admin") == 0);
    CHECK(no(can("/tmp/sb/in/a", O_WRONLY), EPERM));
    CHECK(no(socket(AF_INET, SOCK_STREAM, 0), EPERM));
    CHECK(no(fork(), EPERM));
    (void)w;
}

static void t_sandbox(void) {
    section = "sandbox";
    mkdir("/tmp/sb", 0755);
    mkdir("/tmp/sb/in", 0755);
    mkdir("/tmp/sb/out", 0755);
    mkdir("/tmp/sb/ro", 0755);
    put_file("/tmp/sb/in/a", "in");
    put_file("/tmp/sb/out/a", "outside");
    put_file("/tmp/sb/ro/a", "read");
    put_file("/tmp/sb/ro/true", "#!/init --true\n");
    chmod("/tmp/sb/ro/true", 0755);
    CHECK(symlink("../out/a", "/tmp/sb/in/leave") == 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/tmp/sb/ro/sock" };
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(bind(s, (void *)&a, sizeof(a)) == 0 && listen(s, 4) == 0);
    sb_out = open("/tmp/sb/out", O_RDONLY | O_DIRECTORY);
    sb_file = open("/tmp/sb/out/a", O_RDONLY);
    CHECK(sb_out >= 0 && sb_file >= 0 && socketpair(AF_UNIX, SOCK_STREAM, 0, sb_sock) == 0);
    if (!(sb_other = fork()))
        for (;;) pause();
    in_child(sb_paths, NULL);
    in_child(sb_rights, NULL);
    int st;
    CHECK(kill(sb_other, 0) == 0 && kill(sb_other, SIGKILL) == 0 && waitpid(sb_other, &st, 0) == sb_other);
    struct stat x;
    CHECK(stat("/tmp/sb/ro/a", &x) == 0 && x.st_size == 4 && (x.st_mode & 0777) == 0644 && x.st_nlink == 1 &&
        access("/tmp/sb/in/hard", F_OK) < 0 && access("/tmp/sb/in/moved", F_OK) < 0);
    close(s);
    close(sb_out);
    close(sb_file);
    close(sb_sock[0]);
    close(sb_sock[1]);
}

int main(int argc, char **argv) {
    int rules = rules_program(argc, argv);
    if (rules >= 0) return rules;
    if (argc > 1 && !strcmp(argv[1], "--true")) return 0;
    if (getpid() == 1) {
        int f = open("/dev/console", O_RDWR);
        dup2(f, 0);
        dup2(f, 1);
        dup2(f, 2);
        if (f > 2) close(f);
        setvbuf(stdout, NULL, _IOLBF, 0);
    }
    printf("ktest: start\n");
    char line[512] = "";
    int f = open("/proc/cmdline", O_RDONLY);
    read(f, line, 511);
    close(f);
    // When something takes far too long, a child tells where everybody is stuck. Without an exit signal no plain wait()
    // sees it.
    pid_t dog = (pid_t)syscall(SYS_clone, 0, NULL, NULL, NULL, NULL);
    if (!dog) {
        setsid();
        for (sleep(48);; sleep(5)) {
            static char s[1 << 16];
            int k = open("/proc/stacks", O_RDONLY);
            ssize_t n = read(k, s, sizeof(s) - 1);
            close(k);
            s[n > 0 ? n : 0] = 0;
            printf("ktest: WATCHDOG\n%s\n", s);
        }
    }
    char *d = strstr(line, "churn=");
    if (d) {
        d += 6;
        d[strcspn(d, " \n")] = 0;
        mkdir("/mnt/t", 0755);
        int e = -1;
        for (int i = 0; i < 50 && (e = mount(d, "/mnt/t", "vecfs", 0, NULL)); i++) usleep(100000);
        if (e) printf("ktest: FAIL mount %s: %d\n", d, errno);
        else churn("/mnt/t");
    }
    if ((d = strstr(line, "input="))) {
        t_input(atoi(d + 6));
        goto end;
    }
    if (strstr(line, "audiotest")) {
        t_audio();
        goto end;
    }
    if (strstr(line, "modetest")) {
        t_modes();
        goto end;
    }
    if (strstr(line, "hotplug")) {
        t_hotplug();
        goto end;
    }
    t_misc();
    t_files("/tmp");
    t_big("/tmp", 32);
    t_signals();
    t_threads();
    t_ipc();
    t_unix();
    t_unix_full();
    t_loop();
    t_tty();
    t_mem();
    t_smp();
    t_order();
    t_blk();
    t_space();
    t_sandbox();
    on_vectra = true;
    in_child(t_rules, "/tmp");
    d = strstr(line, "nettest=");
    if (d) {
        char host[32] = "10.0.2.2";
        int port = atoi(d + 8);
        t_net(port, host);
    }
    if ((d = strstr(line, "fat="))) {
        char x[64];
        snprintf(x, 64, "%s", d + 4);
        t_foreign(x, "vfat", 1);
    }
    if ((d = strstr(line, "iso="))) {
        char x[64];
        snprintf(x, 64, "%s", d + 4);
        t_foreign(x, "iso9660", 0);
    }
    d = strstr(line, "testdisk=");
    if (d) {
        d += 9;
        d[strcspn(d, " \n")] = 0;
        mkdir("/mnt/t", 0755);
        section = "disk";
        int e = -1;
        for (int i = 0; i < 50 && (e = mount(d, "/mnt/t", "vecfs", 0, NULL)); i++) usleep(100000);
        CHECK(e == 0);
        if (!e) {
            t_files("/mnt/t");
            t_big("/mnt/t", 64);
            struct statvfs v;
            statvfs("/mnt/t", &v);
            printf("  free: %lu of %lu blocks\n", (long)v.f_bfree, (long)v.f_blocks);
            t_files("/mnt/t");
            in_child(t_rules, "/mnt/t");
            t_disk(d, "/mnt/t");
            section = "disk";
            CHECK(umount("/mnt/t") == 0);
        }
    }

end:
    for (int i = 0; i < failed && i < 32; i++) printf("ktest: failed check in line %d\n", where[i]);
    printf("ktest: %d passed, %d failed\n", passed, failed);
    sync();
    reboot(RB_POWER_OFF);
    return 0;
}
