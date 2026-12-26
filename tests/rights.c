// SPDX-License-Identifier: GPL-3.0-or-later
// Who may do what: random file operations by several users, and tables about changing users and sending signals.
// Everything is written down, so that the same program can run on Linux and on VectraOS and the two reports can be
// compared (tests/rights.py does that).
//
// usage: rights files SEED STEPS   in an empty folder, as root
//        rights users              tables: setuid and friends, kill, limits
//        rights who                prints the user it runs as (started by the others)
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static uint64_t seed;

static unsigned rnd(unsigned n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (seed * 0x2545F4914F6CDD1Dull >> 32) % n;
}

static const char *result(long r) {
    static char b[64];
    if (r >= 0) snprintf(b, sizeof(b), "%ld", r);
    else snprintf(b, sizeof(b), "%s", strerror(errno));
    return b;
}

// ---- users --------------------------------------------------------------------------------------
static const struct {
    int uid, gid, n;
    gid_t g[2];
} WHO[] = { { 0, 0, 0, {} }, { 1000, 1000, 2, { 100, 200 } }, { 1001, 1001, 1, { 100 } }, { 1002, 100, 0, {} } };

static int who;

static void ids(int r, int e, int s) { syscall(SYS_setresuid, r, e, s); }

static void become(int k) {  // the saved id stays 0: the way back
    ids(-1, 0, -1);
    syscall(SYS_setgroups, WHO[k].n, WHO[k].g);
    syscall(SYS_setresgid, WHO[k].gid, WHO[k].gid, WHO[k].gid);
    ids(WHO[k].uid, WHO[k].uid, 0);
    who = k;
}

// ---- files --------------------------------------------------------------------------------------
static const char *const NAME[] = { "a", "b", "c", "d", "d/x", "d/y", "d/e", "d/e/z", "t", "t/u", "t/v", "t/w", "s",
    "p", "q", "d/p", "t/p", "s/x", "a/x", "d/", "d/.", "d/..", "t/../b", "none/x", "" };

static const char *name(void) { return NAME[rnd(rnd(6) ? 17 : sizeof(NAME) / sizeof(*NAME))]; }

static int mode(void) {
    static const int M[] = { 0777, 0755, 0750, 0700, 0644, 0664, 0640, 0600, 0666, 0444, 0400, 0111, 0711, 0070, 0007,
        0, 04755, 02755, 06711, 02770, 01777, 01755, 02644, 04600, 02070 };
    return M[rnd(rnd(3) ? 16 : sizeof(M) / sizeof(*M))];
}

static int fd[6] = { -1, -1, -1, -1, -1, -1 };

static uint32_t sum(int f) {
    uint32_t h = 2166136261u;
    unsigned char b[4096];
    ssize_t n;
    off_t o = 0;
    while ((n = pread(f, b, sizeof(b), o)) > 0) {
        for (ssize_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
        o += n;
    }
    return h;
}

static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }

static void tree(const char *dir, int depth) {
    struct dirent **e;
    int n = scandir(dir, &e, NULL, by_name);
    for (int i = 0; i < n; i++) {
        char p[512], l[256] = "";
        struct stat s;
        const char *b = e[i]->d_name;
        snprintf(p, sizeof(p), "%s/%s", dir, b);
        if (strcmp(b, ".") && strcmp(b, "..") && !lstat(p, &s)) {
            printf("    %s %o %d:%d links %d", p, s.st_mode, (int)s.st_uid, (int)s.st_gid, (int)s.st_nlink);
            if (S_ISREG(s.st_mode)) {
                int f = open(p, O_RDONLY | O_NONBLOCK);
                printf(" size %lld sum %x", (long long)s.st_size, sum(f));
                close(f);
            }
            if (S_ISLNK(s.st_mode)) printf(" -> %.*s", (int)readlink(p, l, sizeof(l)), l);
            if (s.st_mtime < 1000000000) printf(" changed %lld", (long long)s.st_mtime);
            puts("");
            if (S_ISDIR(s.st_mode) && depth < 9) tree(p, depth + 1);
        }
        free(e[i]);
    }
    if (n >= 0) free(e);
}

static long run(const char *p) {  // starts a program; the number says as whom it ran
    int k[2], st;
    if (pipe(k)) return -1;
    pid_t c = fork();
    if (!c) {
        dup2(k[1], 1);
        execl(p, p, "who", (char *)NULL);
        dprintf(1, "!%s", result(-1));
        _exit(0);
    }
    close(k[1]);
    char b[128];
    ssize_t n = 0, r;
    while (n < (ssize_t)sizeof(b) - 1 && (r = read(k[0], b + n, sizeof(b) - 1 - n)) > 0) n += r;
    b[n] = 0;
    close(k[0]);
    waitpid(c, &st, 0);
    printf("[%s] ", b);
    return WIFSIGNALED(st) ? WTERMSIG(st) : st;  // without the note about a core file
}

static char program[1 << 18];
static size_t program_len;

static long copy_program(const char *p) {
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK, 0755);
    if (f < 0) return -1;
    // A pipe gets one letter only: how much room a read gives back in a full one is up to each system.
    struct stat s;
    size_t n = !fstat(f, &s) && S_ISREG(s.st_mode) ? program_len : 1;
    long r = write(f, program, n) == (ssize_t)n ? 0 : -1;
    close(f);
    return r;
}

static long sock(const char *p, int make) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", p);
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    long r = make ? bind(s, (void *)&a, sizeof(a)) : connect(s, (void *)&a, sizeof(a));
    int e = errno;
    close(s);
    errno = e;
    return r;
}

static bool special(const char *p, int f) {
    struct stat s;
    return !(p ? stat(p, &s) : fstat(f, &s)) && S_ISREG(s.st_mode) && s.st_mode & 06000;
}

static void step(void) {
    static const char T[] = "The quick brown fox jumps over the lazy dog";
    static const int WAY[] = { O_RDONLY, O_WRONLY, O_RDWR, O_WRONLY | O_CREAT, O_RDWR | O_CREAT | O_TRUNC,
        O_WRONLY | O_CREAT | O_EXCL, O_RDONLY | O_CREAT, O_WRONLY | O_TRUNC, O_WRONLY | O_APPEND,
        O_RDONLY | O_DIRECTORY, O_RDONLY | O_NOFOLLOW, O_PATH, O_PATH | O_RDWR, O_PATH | O_CREAT | O_WRONLY,
        O_RDONLY | O_TRUNC, O_RDWR | O_CREAT | O_NOFOLLOW };
    const char *p = name(), *q = name();
    int k = rnd(6), m = mode(), n = rnd(40), what = rnd(34);
    char b[64];
    long r;
    // In a user namespace, Linux takes the set-user-ID bits away even when root writes to a file: not a thing to
    // compare.
    if (!who &&
        ((what < 4 || what == 12 || what == 31) ? special(p, -1) : what > 4 && what < 9 && special(NULL, fd[k]))) {
        puts("left out");
        return;
    }
    errno = 0;
#define SAY(...) (printf("%d ", WHO[who].uid), printf(__VA_ARGS__))
    switch (what) {
    case 0:
    case 1:
    case 2:
    case 3: {
        int w = WAY[rnd(sizeof(WAY) / sizeof(*WAY))];
        if (fd[k] >= 0) close(fd[k]);
        fd[k] = open(p, w | O_NONBLOCK, m);
        SAY("open %d %s %o %o", k, p, w, m);
        r = fd[k] < 0 ? -1 : 0;
        break;
    }
    case 4:
        r = read(fd[k], b, n);
        SAY("read %d %d", k, n);
        break;
    case 5:
        r = write(fd[k], T, n);
        SAY("write %d %d", k, n);
        break;
    case 6:
        r = pwrite(fd[k], T, n, m & 63);
        SAY("pwrite %d %d %d", k, n, m & 63);
        break;
    case 7:
        r = syscall(SYS_ftruncate, fd[k], (long)n);
        SAY("ftruncate %d %d", k, n);
        break;
    case 8:
        r = syscall(SYS_fallocate, fd[k], rnd(3) ? 0 : 1, 0L, (long)n);
        SAY("fallocate %d %d", k, n);
        break;
    case 9:
        r = syscall(SYS_fchmod, fd[k], m);
        SAY("fchmod %d %o", k, m);
        break;
    case 10: {
        int u = rnd(4), g = rnd(4);
        r = syscall(SYS_fchown, fd[k], u ? WHO[u].uid : -1, g ? WHO[g].gid : -1);
        SAY("fchown %d %d %d", k, u, g);
        break;
    }
    case 11: {
        int prot = rnd(4), fl = rnd(2) ? MAP_SHARED : MAP_PRIVATE;
        char *a = mmap(NULL, 4096, prot, fl, fd[k], 0);
        struct stat s;
        r = a == MAP_FAILED ? -1 : 0;
        SAY("mmap %d %d %d", k, prot, fl);
        if (r) break;
        bool ok = !fstat(fd[k], &s) && s.st_size > 0;
        if (ok && prot & PROT_WRITE) a[0] = 'M';
        if (mprotect(a, 4096, PROT_READ | PROT_WRITE)) printf(" then %s", result(-1));
        else if (ok) printf(" %c", a[0]);
        munmap(a, 4096);
        errno = 0;
        break;
    }
    case 12:
        r = truncate(p, n);
        SAY("truncate %s %d", p, n);
        break;
    case 13:
    case 14:
        r = syscall(SYS_chmod, p, m);
        SAY("chmod %s %o", p, m);
        break;
    case 15:
    case 16: {
        int u = rnd(5), g = rnd(5);
        r = (what == 15 ? chown : lchown)(p, u < 4 ? WHO[u].uid : -1, g < 4 ? WHO[g].gid : -1);
        SAY("%s %s %d %d", what == 15 ? "chown" : "lchown", p, u, g);
        break;
    }
    case 17: {
        static const long NS[] = { 0, 5, UTIME_NOW, UTIME_OMIT };
        struct timespec t[2] = { { 1000 + n, NS[rnd(4)] }, { 2000 + n, NS[rnd(4)] } };
        int fl = rnd(2) ? AT_SYMLINK_NOFOLLOW : 0, all = rnd(4);
        r = utimensat(AT_FDCWD, p, all ? t : NULL, fl);
        SAY("utimensat %s %d %lx %lx %d", p, n, t[0].tv_nsec, t[1].tv_nsec, all);
        break;
    }
    case 18:
        r = link(p, q);
        SAY("link %s %s", p, q);
        break;
    case 19:
        r = symlink(*p ? p : "/", q);
        SAY("symlink %s %s", p, q);
        break;
    case 20:
    case 21:
        r = rename(p, q);
        SAY("rename %s %s", p, q);
        break;
    case 22:
        r = syscall(SYS_renameat2, AT_FDCWD, p, AT_FDCWD, q, 1);
        SAY("rename-new %s %s", p, q);
        break;
    case 23:
        r = unlink(p);
        SAY("unlink %s", p);
        break;
    case 24:
        r = rmdir(p);
        SAY("rmdir %s", p);
        break;
    case 25:
        r = mkdir(p, m);
        SAY("mkdir %s %o", p, m);
        break;
    case 26:
        r = mkfifo(p, m);
        SAY("mkfifo %s %o", p, m);
        break;
    case 27: {
        struct stat s;
        r = rnd(2) ? stat(p, &s) : lstat(p, &s);
        SAY("stat %s", p);
        if (!r) printf(" %o %d:%d", s.st_mode, (int)s.st_uid, (int)s.st_gid);
        break;
    }
    case 28: {
        int w = rnd(8), other = rnd(3) ? 0 : rnd(4), fl = other && rnd(2) ? AT_EACCESS : 0, me = WHO[who].uid;
        if (other) ids(WHO[other].uid, me, 0);
        r = syscall(SYS_faccessat2, AT_FDCWD, p, w, fl);
        int e = errno;
        if (other) ids(me, me, 0);
        errno = e;
        SAY("access %s %d real %d %x", p, w, other, fl);
        break;
    }
    case 29: {
        char l[256];
        r = readlink(p, l, sizeof(l));
        SAY("readlink %s", p);
        break;
    }
    case 30:
        SAY("run %s ", *p ? p : ".");
        fflush(stdout);
        r = run(*p ? p : ".");
        break;
    case 31:
        r = copy_program(p);
        SAY("program %s", p);
        break;
    case 32: {
        int make = rnd(2);
        r = sock(*p ? p : "a", make);
        SAY("%s %s", make ? "bind" : "connect", p);
        break;
    }
    default: {
        DIR *d = opendir(*p ? p : "none");
        int c = 0;
        while (d && readdir(d)) c++;
        r = d ? c : -1;
        int e = errno;
        if (d) closedir(d);
        errno = e;
        SAY("list %s", p);
    }
    }
    printf(" = %s\n", result(r));
}

static void files(int steps) {
    int f = open("/proc/self/exe", O_RDONLY);
    program_len = read(f, program, sizeof(program));
    close(f);
    if (program_len < 1000 || chroot(".") ||
        chdir("/")) {  // from here on it cannot reach anything outside of its folder
        perror("rights");
        exit(1);
    }
    umask(0);
    become(0);
    mkdir("d", 0755);
    mkdir("t", 01777);
    chmod("t", 01777);
    chmod(".", rnd(2) ? 0777 : 01777);
    copy_program("p");
    for (int i = 1; i <= steps; i++) {
        if (!rnd(4)) become(rnd(4));
        if (!rnd(30)) umask(rnd(2) ? 022 : 0);
        printf("%d: ", i);
        step();
        if (i % 40 == 0) {
            int k = who;
            become(0);
            tree(".", 0);
            become(k);
        }
    }
}

// ---- changing users, signals, limits ------------------------------------------------------------
static const int ID[] = { 0, 1000, 1001 };

static void show(const char *what, long r) {
    int a, b, c;
    int e = errno;
    getresuid((uid_t *)&a, (uid_t *)&b, (uid_t *)&c);
    errno = e;
    printf("  %s = %s now %d %d %d", what, result(r), a, b, c);
    getresgid((gid_t *)&a, (gid_t *)&b, (gid_t *)&c);
    printf(" groups %d %d %d\n", a, b, c);
}

static void in_child(int r, int e, int s, void (*f)(int, int), int a, int b) {
    fflush(stdout);
    pid_t p = fork();
    if (!p) {
        syscall(SYS_setresgid, r, e, s);
        syscall(SYS_setresuid, r, e, s);
        errno = 0;
        f(a, b);
        fflush(stdout);
        _exit(0);
    }
    int st;
    waitpid(p, &st, 0);
    if (st) printf("  child ended with %x\n", st);
}

static void change(int call, int arg) {
    static const char *const N[] = { "setuid", "setgid", "setreuid", "setregid", "setresuid", "setresgid",
        "setgroups" };
    static const int A[] = { -1, 0, 1000, 1001 };
    int x = A[arg & 3], y = A[arg >> 2 & 3], z = A[arg >> 4 & 3];
    char b[64];
    gid_t g[2] = { 1000, 1001 };
    snprintf(b, sizeof(b), "%s %d %d %d", N[call], x, y, z);
    show(b,
        call == 0       ? syscall(SYS_setuid, x)
            : call == 1 ? syscall(SYS_setgid, x)
            : call == 2 ? syscall(SYS_setreuid, x, y)
            : call == 3 ? syscall(SYS_setregid, x, y)
            : call == 4 ? syscall(SYS_setresuid, x, y, z)
            : call == 5 ? syscall(SYS_setresgid, x, y, z)
                        : syscall(SYS_setgroups, 2, g));
}

static void other(int pid, int unused) {  // what may be done to another process
    (void)unused;
    struct rlimit l = { 100, 200 }, big = { 1 << 20, 1 << 21 };
    cpu_set_t c;
    CPU_ZERO(&c);
    CPU_SET(0, &c);
    printf("  signal %s", result(kill(pid, 0)));
    printf(" thread %s", result(syscall(SYS_tgkill, pid, pid, 0)));
    siginfo_t i = { .si_code = SI_QUEUE };
    printf(" queue %s", result(syscall(SYS_rt_sigqueueinfo, pid, 0, &i)));
    i.si_code = SI_USER;
    printf(" as kernel %s", result(syscall(SYS_rt_sigqueueinfo, pid, 0, &i)));
    printf(" slower %s", result(setpriority(PRIO_PROCESS, pid, 19)));
    printf(" processor %s", result(sched_setaffinity(pid, sizeof(c), &c)));
    printf(" limit %s", result(syscall(SYS_prlimit64, pid, RLIMIT_CORE, &l, NULL)));
    if (geteuid()) {  // the administrator of a user namespace is none for the whole machine
        printf(" faster %s", result(setpriority(PRIO_PROCESS, pid, -5)));
        printf(" more %s", result(syscall(SYS_prlimit64, pid, RLIMIT_CORE, &big, NULL)));
    }
    puts("");
}

static void users(void) {
    for (int r = 0; r < 3; r++)
        for (int e = 0; e < 3; e++)
            for (int s = 0; s < 3; s++) {
                printf("from %d %d %d\n", ID[r], ID[e], ID[s]);
                for (int call = 0; call < 7; call++)
                    for (int a = 0; a < (call < 2 ? 4 : call < 4 ? 16 : call < 6 ? 64 : 1); a++)
                        if (call < 4 || !(a % 3)) in_child(ID[r], ID[e], ID[s], change, call, a);
            }
    for (int t = 0; t < 27; t++) {
        fflush(stdout);
        pid_t p = fork();
        if (!p) {
            syscall(SYS_setresuid, ID[t % 3], ID[t / 3 % 3], ID[t / 9]);
            for (;;) pause();
        }
        usleep(3000);
        printf("process of %d %d %d\n", ID[t % 3], ID[t / 3 % 3], ID[t / 9]);
        for (int r = 0; r < 9; r++) in_child(ID[r % 3], ID[r / 3], ID[r % 3], other, p, 0);
        kill(p, SIGKILL);
        waitpid(p, NULL, 0);
    }
}

int main(int argc, char **argv) {
    static char out[1 << 16];
    if (argc > 1 && !strcmp(argv[1], "who")) {
        printf("%d/%d %d/%d%s", (int)getuid(), (int)geteuid(), (int)getgid(), (int)getegid(),
            getauxval(AT_SECURE) ? " secure" : "");
        return 0;
    }
    setvbuf(stdout, out, _IOLBF, sizeof(out));
    signal(SIGPIPE, SIG_IGN);
    if (argc > 3 && !strcmp(argv[1], "files")) {
        seed = strtoull(argv[2], NULL, 10) * 0x9E3779B97F4A7C15ull + 1;
        for (int i = 0; i < 8; i++) rnd(2);
        files(atoi(argv[3]));
    } else if (argc > 1 && !strcmp(argv[1], "users")) users();
    else return fputs("usage: rights files SEED STEPS | rights users\n", stderr), 2;
    return 0;
}
