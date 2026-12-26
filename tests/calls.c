// SPDX-License-Identifier: GPL-3.0-or-later
// Random system calls by an ordinary user: wild pointers, lengths, descriptors and flags, from several processes and
// threads at a time. The kernel has to survive, keep every other process alive, and give all memory back.
// tests/calls.py starts it in VectraOS and looks at the result.
//
// usage: calls SEED SECONDS [PROCESSES]     as root, in a folder that may be filled; the calls are made as user 1001
//        calls trace SEED COUNT            one process that writes down every call before it makes it
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef uint64_t u64;
typedef int64_t s64;
enum { USER = 1001, ARENA = 64 << 20, PAGE = 4096 };

// Every thread has its own state: the C library's thread memory cannot be trusted while calls hit it at random.
struct state {
    u64 seed;
    long n;
    int log;    // where a trace goes, or -1
    int shelf;  // a file of our own, see fill()
    bool alone;
};

static char *arena;           // the memory that calls get to see
static volatile long *board;  // shared with the one who watches: how many calls were made
static char home[64];
static const char *const NAME[] = { "a", "b", "c", "d", "d/a", "d/b", "d/e", "d/e/f", "link", "loop", "fifo", "sock",
    ".", "..", "", "/", "/tmp", "/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/ptmx", "/dev/tty",
    "/dev/pts/0", "/dev/pts/1", "/dev/hotplug", "/dev/audio", "/dev/audiomix", "/dev/fb0", "/dev/vda", "/dev/loop0",
    "/dev/console", "/dev/input/events", "/proc/self/maps", "/proc/self/fd", "/proc/self/fd/3", "/proc/self/status",
    "/proc/self/exe", "/proc/self/cwd/a", "/proc/1/fd", "/proc/1/maps", "/proc/meminfo", "/proc/stat", "/proc/mounts",
    "/proc/net/tcp", "/sys", "/system/bin/true", "/system/bin", "/dev/fd/4", "/dev/stdin", "a/", "d/", "d/../a",
    "//d//./e/../a" };

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static u64 rnd64(struct state *s) {
    s->seed ^= s->seed << 13;
    s->seed ^= s->seed >> 7;
    s->seed ^= s->seed << 17;
    return s->seed * 0x2545F4914F6CDD1Dull;
}

static unsigned rnd(struct state *s, unsigned n) { return (rnd64(s) >> 32) % n; }

static long call(long nr, const u64 *a) {
    register long r10 asm("r10") = a[3], r8 asm("r8") = a[4], r9 asm("r9") = a[5];
    long r;
    asm volatile("syscall"
        : "=a"(r)
        : "a"(nr), "D"(a[0]), "S"(a[1]), "d"(a[2]), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory");
    return r;
}

static long call3(long nr, u64 a, u64 b, u64 c) {
    u64 v[6] = { a, b, c };
    return call(nr, v);
}

// ---- values -------------------------------------------------------------------------------------
static u64 any_number(struct state *s) {
    static const u64 V[] = { 0, 1, 2, 3, 7, 8, 15, 16, 63, 64, 100, 127, 128, 255, 256, 511, 512, 1000, 1023, 1024,
        4095, 4096, 4097, 8192, 65535, 65536, 65537, 1 << 20, (1 << 20) + 1, 0x7fffffff, 0x80000000, 0xffffffff,
        1ul << 32, 1ul << 46, 1ul << 47, 0x7fffffffffffffff, 0x8000000000000000, ~0ul, ~0ul - 1, ~0ul - 4095,
        ~0ul - 100 };
    unsigned k = rnd(s, 8);
    return k < 5 ? V[rnd(s, COUNT(V))] : k == 5 ? rnd(s, 100) : k == 6 ? -(u64)rnd(s, 100) : rnd64(s) >> rnd(s, 64);
}

static u64 fd(struct state *s) {
    unsigned k = rnd(s, 40);
    return k < 34 ? rnd(s, 24) : k < 36 ? rnd(s, 100) : k == 36 ? (u64)AT_FDCWD : k == 37 ? 1023 : any_number(s);
}

static char *place(struct state *s) { return arena + rnd(s, ARENA / PAGE) * (u64)PAGE; }

static void *raw_pointer(struct state *s) {
    char *p = place(s);
    switch (rnd(s, 30)) {
    case 0: return NULL;
    case 1: return (void *)(u64)rnd(s, 5000);
    case 2: return (void *)0xffff800000000000ul;  // the kernel's half
    case 3: return (void *)(0xffffffff80000000ul + rnd(s, 1 << 20));
    case 4: return (void *)0x8000000000000000ul;            // no address at all
    case 5: return (void *)(0x7ffffffff000ul - rnd(s, 3));  // the last ones a program can have
    case 6: return arena + ARENA - rnd(s, 40);              // nothing behind it
    case 7: return p + PAGE - rnd(s, 40);                   // across a border, where the next page may be protected
    case 8: return p + rnd(s, PAGE);                        // odd
    case 9: return (void *)rnd64(s);
    default: return p + rnd(s, 64) * 8;
    }
}

static bool usable(const char *p, size_t n) { return p >= arena && p + n <= arena + ARENA; }

// Fills memory whose pages may be protected or gone by now. The kernel copies, by way of a file: it knows.
static void fill(struct state *s, char *to, const void *from, size_t n) {
    call(SYS_pwrite64, (u64[6]){ s->shelf, (u64)from, n, 0 });
    if (usable(to, n)) call(SYS_pread64, (u64[6]){ s->shelf, (u64)to, n, 0 });
}

static u64 path(struct state *s) {
    if (!rnd(s, 12)) return (u64)raw_pointer(s);
    char *p = place(s) + rnd(s, 64);
    if (!rnd(s, 30)) {  // very long
        char far[5000];
        unsigned n = 200 + rnd(s, 4700), part = 1 + rnd(s, 300);
        for (unsigned i = 0; i < n; i++) far[i] = i % part ? 'x' : '/';
        far[n] = 0;
        fill(s, p, far, n + 1);
        return (u64)p;
    }
    const char *n = NAME[rnd(s, rnd(s, 3) ? 13 : COUNT(NAME))];
    fill(s, p, n, strlen(n) + 1);
    return (u64)p;
}

// A structure whose words are plausible for something: pointers, lengths, small numbers, descriptors.
static u64 record(struct state *s) {
    char *p = raw_pointer(s);
    u64 w[16];
    unsigned kind = rnd(s, 4);
    for (size_t i = 0; i < COUNT(w); i++) {
        unsigned k = rnd(s, 8);
        w[i] = kind == 0 ? rnd64(s)
            : k < 2      ? (u64)raw_pointer(s)
            : k == 2     ? any_number(s)
            : k == 3     ? fd(s)
            : k == 4     ? (u64)rnd(s, 1 << 20)
            : k == 5     ? (u64)rnd(s, 40) << 32 | rnd(s, 40)
            : k == 6     ? 1ul << rnd(s, 64)
                         : 0;
    }
    fill(s, p, w, sizeof(w));
    return (u64)p;
}

static u64 when(struct state *s) {  // a short time
    char *p = place(s) + rnd(s, 64) * 8;
    s64 t[4] = { 0, rnd(s, 3000000), 0, rnd(s, 3000000) };
    if (!rnd(s, 6)) t[rnd(s, 4)] = any_number(s);
    fill(s, p, t, sizeof(t));
    return rnd(s, 15) ? (u64)p : (u64)raw_pointer(s);
}

static u64 pieces(struct state *s) {  // iovec
    char *p = place(s) + rnd(s, 64) * 8;
    u64 v[16];
    for (int i = 0; i < 16; i += 2) {
        v[i] = (u64)raw_pointer(s);
        v[i + 1] = rnd(s, 6) ? rnd(s, 9000) : any_number(s);
    }
    fill(s, p, v, sizeof(v));
    return rnd(s, 15) ? (u64)p : (u64)raw_pointer(s);
}

static u64 address(struct state *s) {  // of a socket
    char *p = place(s) + rnd(s, 64) * 8;
    struct {
        uint16_t family, port;
        uint32_t ip;
        char rest[24];
    } in = { rnd(s, 6) ? 2 : rnd(s, 50), rnd(s, 4) ? 0x5000 + rnd(s, 8) : rnd64(s), rnd(s, 3) ? 0x0100007f : rnd64(s),
        "" };
    struct {
        uint16_t family;
        char path[60];
    } un = { 1, "" };
    snprintf(un.path + !rnd(s, 3), 40, "%s", NAME[rnd(s, 13)]);
    if (rnd(s, 2)) fill(s, p, &in, sizeof(in));
    else fill(s, p, &un, sizeof(un));
    return rnd(s, 15) ? (u64)p : (u64)raw_pointer(s);
}

static u64 message(struct state *s) {  // msghdr, sometimes with descriptors
    char *p = place(s) + rnd(s, 32) * 8;
    u64 c = (u64)place(s);
    struct {
        u64 len;
        int level, type, fds[4];
    } cm = { 16 + 4 * rnd(s, 5), 1, rnd(s, 4) ? 1 : rnd(s, 5), { fd(s), fd(s), fd(s), fd(s) } };
    if (!rnd(s, 5)) cm.len = any_number(s);
    fill(s, (char *)c, &cm, sizeof(cm));
    u64 m[7] = { rnd(s, 2) ? address(s) : 0, rnd(s, 5) ? 16 + rnd(s, 90) : any_number(s), pieces(s),
        rnd(s, 8) ? rnd(s, 8) : any_number(s), rnd(s, 2) ? c : (u64)raw_pointer(s), rnd(s, 4) ? 32 : any_number(s),
        rnd64(s) >> 40 };
    fill(s, p, m, sizeof(m));
    return rnd(s, 15) ? (u64)p : (u64)raw_pointer(s);
}

static u64 set(struct state *s) {  // of signals; SIGALRM and SIGTERM stay out of most of them
    char *p = place(s) + rnd(s, 64) * 8;
    u64 m = rnd(s, 3) ? 1ul << rnd(s, 64) : rnd64(s);
    if (rnd(s, 8)) m &= ~(1ul << (SIGALRM - 1));
    fill(s, p, &m, 8);
    return rnd(s, 15) ? (u64)p : (u64)raw_pointer(s);
}

static u64 flags(struct state *s) {
    unsigned k = rnd(s, 6);
    return k == 0 ? 0 : k == 1 ? any_number(s) : k < 4 ? 1ul << rnd(s, 32) : rnd64(s) >> (32 + rnd(s, 32));
}

static u64 pid(struct state *s) {
    unsigned k = rnd(s, 10);
    long me = call3(SYS_getpid, 0, 0, 0);
    return k < 4 ? (u64)me
        : k < 6  ? 0
        : k == 6 ? 1
        : k == 7 ? (u64)me + rnd(s, 5) - 2
        : k == 8 ? -(u64)me
                 : rnd(s, 200);
}

static u64 control(struct state *s) {  // ioctl numbers
    static const unsigned N[] = { 0x5401, 0x5402, 0x5403, 0x5404, 0x5409, 0x540A, 0x540B, 0x540E, 0x540F, 0x5410,
        0x5411, 0x5413, 0x5414, 0x541B, 0x5421, 0x5422, 0x5425, 0x5429, 0x5441, 0x5450, 0x5451, 0x80045430, 0x40045431,
        0x8912, 0x8913, 0x8915, 0x8919, 0x891b, 0x8921, 0x8927, 0x8933, 0x125F, 0x1260, 0x1261, 0x1268, 0x80081272 };
    return rnd(s, 5) ? N[rnd(s, COUNT(N))] : rnd(s, 3) ? 0x5600 + rnd(s, 64) : rnd64(s) >> 32;
}

// ---- the calls ----------------------------------------------------------------------------------
// What the arguments mean:  f descriptor  d folder or AT_FDCWD  p path  b memory  r structure  n length  * any number
// x flags  i small number  t time  v pieces  a address  m message  s set of signals  g signal  P process  u user
// A our memory, on a border  z length of memory  T milliseconds  c count  o control number  8 0 that number
static const struct {
    short nr, weight;
    const char *args;
} CALL[] = { { 0, 9, "fbn" }, { 1, 9, "fbn" }, { 2, 9, "pxi" }, { 3, 3, "f" }, { 4, 2, "pb" }, { 5, 2, "fb" },
    { 6, 2, "pb" }, { 7, 4, "rcT" }, { 8, 4, "f*i" }, { 9, 9, "AzixfO" }, { 10, 5, "Azi" }, { 11, 2, "Az" },
    { 12, 1, "*" }, { 13, 3, "grb8" }, { 14, 3, "isb8" }, { 16, 9, "for" }, { 17, 4, "fbn*" }, { 18, 4, "fbn*" },
    { 19, 5, "fvc" }, { 20, 5, "fvc" }, { 21, 1, "pi" }, { 22, 3, "b" }, { 23, 3, "crrrt" }, { 24, 1, "" },
    { 25, 5, "AzziA" }, { 26, 2, "Azi" }, { 27, 2, "Azb" }, { 28, 4, "Azi" }, { 32, 3, "f" }, { 33, 3, "ff" },
    { 34, 1, "" }, { 35, 1, "tb" }, { 36, 1, "ib" }, { 37, 1, "i" }, { 38, 2, "itb" }, { 39, 1, "" }, { 40, 6, "ffrn" },
    { 41, 8, "iix" }, { 42, 6, "fai" }, { 43, 5, "fbr" }, { 44, 6, "fbnxai" }, { 45, 6, "fbnxbr" }, { 46, 7, "fmx" },
    { 47, 7, "fmx" }, { 48, 2, "fi" }, { 49, 6, "fai" }, { 50, 4, "fi" }, { 51, 2, "fbr" }, { 52, 2, "fbr" },
    { 53, 5, "iiib" }, { 54, 5, "fiirn" }, { 55, 5, "fiibr" }, { 61, 2, "Pbib" }, { 62, 1, "Pg" }, { 63, 1, "b" },
    { 72, 8, "fir" }, { 72, 6, "fii" }, { 73, 3, "fi" }, { 74, 1, "f" }, { 76, 3, "p*" }, { 77, 3, "f*" },
    { 79, 1, "bn" }, { 80, 2, "p" }, { 81, 2, "f" }, { 82, 3, "pp" }, { 83, 3, "pi" }, { 84, 2, "p" }, { 85, 3, "pi" },
    { 86, 3, "pp" }, { 87, 3, "p" }, { 88, 3, "pp" }, { 89, 2, "pbn" }, { 90, 2, "px" }, { 91, 1, "fx" },
    { 92, 1, "puu" }, { 93, 1, "fuu" }, { 94, 1, "puu" }, { 95, 1, "x" }, { 96, 1, "bb" }, { 97, 1, "ib" },
    { 98, 1, "ib" }, { 99, 1, "b" }, { 100, 1, "b" }, { 102, 1, "" }, { 103, 1, "ibn" }, { 105, 1, "u" },
    { 106, 1, "u" }, { 109, 2, "PP" }, { 110, 1, "" }, { 111, 1, "" }, { 112, 1, "" }, { 113, 1, "uu" },
    { 114, 1, "uu" }, { 115, 1, "ib" }, { 116, 1, "ir" }, { 117, 1, "uuu" }, { 118, 1, "bbb" }, { 119, 1, "uuu" },
    { 120, 1, "bbb" }, { 121, 1, "P" }, { 124, 1, "P" }, { 125, 1, "rb" }, { 127, 1, "b8" }, { 128, 2, "sbt8" },
    { 129, 1, "Pgr" }, { 130, 1, "s8" }, { 131, 2, "rb" }, { 132, 1, "pr" }, { 133, 2, "px*" }, { 137, 1, "pb" },
    { 138, 1, "fb" }, { 140, 1, "iP" }, { 141, 1, "iPi" }, { 143, 1, "Pb" }, { 146, 1, "i" }, { 147, 1, "i" },
    { 148, 1, "Pb" }, { 157, 2, "irrrr" }, { 160, 1, "ir" }, { 161, 1, "p" }, { 162, 1, "" }, { 164, 1, "rr" },
    { 165, 1, "ppprr" }, { 166, 1, "pi" }, { 169, 1, "**x" }, { 170, 1, "bn" }, { 186, 1, "" }, { 188, 1, "ppbni" },
    { 191, 1, "ppbn" }, { 194, 1, "pbn" }, { 197, 1, "pp" }, { 199, 1, "fp" }, { 200, 1, "Pg" }, { 201, 1, "b" },
    { 202, 9, "AFitAi" }, { 203, 1, "Pir" }, { 204, 1, "Pib" }, { 213, 2, "i" }, { 217, 4, "fbn" }, { 218, 1, "b" },
    { 221, 2, "f**i" }, { 227, 1, "it" }, { 228, 1, "ib" }, { 229, 1, "ib" }, { 230, 1, "iitb" }, { 232, 4, "fbiT" },
    { 233, 8, "fifr" }, { 234, 1, "PPg" }, { 235, 1, "pr" }, { 247, 1, "iPbib" }, { 253, 2, "" }, { 254, 6, "fpx" },
    { 255, 3, "fi" }, { 257, 9, "dpxi" }, { 258, 2, "dpi" }, { 259, 2, "dpx*" }, { 260, 1, "dpuux" }, { 261, 1, "dpr" },
    { 262, 2, "dpbx" }, { 263, 2, "dpx" }, { 264, 2, "dpdp" }, { 265, 2, "dpdpx" }, { 266, 2, "pdp" },
    { 267, 1, "dpbn" }, { 268, 1, "dpx" }, { 269, 1, "dpi" }, { 270, 2, "crrrtr" }, { 271, 3, "rcts8" },
    { 273, 1, "rn" }, { 277, 1, "f**x" }, { 280, 2, "dptx" }, { 281, 2, "fbiTs8" }, { 283, 3, "ix" }, { 284, 2, "i" },
    { 285, 3, "fi**" }, { 286, 4, "fitb" }, { 287, 2, "fb" }, { 288, 4, "fbrx" }, { 289, 3, "fs8x" }, { 290, 2, "ix" },
    { 291, 2, "x" }, { 292, 2, "ffx" }, { 293, 3, "bx" }, { 294, 2, "x" }, { 295, 3, "fvc*" }, { 296, 3, "fvc*" },
    { 299, 2, "frixt" }, { 302, 2, "Pirb" }, { 306, 1, "f" }, { 307, 2, "frix" }, { 309, 1, "bb" }, { 316, 2, "dpdpx" },
    { 318, 2, "bnx" }, { 319, 3, "px" }, { 326, 3, "frfrnx" }, { 327, 2, "fvc*0x" }, { 328, 2, "fvc*0x" },
    { 332, 2, "dpxxb" }, { 439, 1, "dpix" }, { 441, 1, "fbits8" }, { 452, 1, "dpxx" }, { 1000, 1, "bi" },
    { 1001, 1, "b" }, { 1002, 1, "bi" }, { 1005, 1, "bn" }, { 1006, 1, "ppp" }, { 1007, 1, "ppi" }, { 1008, 1, "p" },
    { 1010, 2, "irr" }, { 1012, 1, "ppp" }, { 1013, 1, "iii" }, { 1014, 1, "p" }, { 300, 1, "******" },
    { 499, 1, "******" }, { 1100, 1, "******" } };

static int total_weight(void) {
    int n = 0;
    for (size_t i = 0; i < COUNT(CALL); i++) n += CALL[i].weight;
    return n;
}

static u64 argument(struct state *s, char kind) {
    switch (kind) {
    case 'f': return fd(s);
    case 'd': return rnd(s, 3) ? (u64)AT_FDCWD : fd(s);
    case 'p': return path(s);
    case 'b': return (u64)raw_pointer(s);
    case 'r': return rnd(s, 10) ? record(s) : 0;
    case 'n': return rnd(s, 4) ? rnd(s, 10000) : any_number(s);
    case 'x': return flags(s);
    case 'i': return rnd(s, 12) ? rnd(s, 12) : rnd(s, 2) ? rnd(s, 1100) : any_number(s);
    case 't': return rnd(s, 8) ? when(s) : 0;
    case 'v': return pieces(s);
    case 'a': return address(s);
    case 'm': return message(s);
    case 's': return set(s);
    case 'g': {
        u64 g = rnd(s, 10) ? 1 + rnd(s, 64) : any_number(s);
        return (g == SIGKILL || g == SIGSTOP) && rnd(s, 40) ? 0 : g;
    }
    case 'P': return pid(s);
    case 'u': return rnd(s, 3) ? USER : rnd(s, 2) ? any_number(s) : (u64)-1;
    case 'A': return rnd(s, 12) ? (u64)place(s) : (u64)raw_pointer(s);
    case 'O': return rnd(s, 3) ? (u64)rnd(s, 20) * PAGE : any_number(s);
    case 'z': return rnd(s, 12) ? (1 + rnd(s, 60)) * (u64)PAGE : any_number(s);
    case 'T': return rnd(s, 5);
    case 'c': return rnd(s, 10) ? rnd(s, 9) : any_number(s);
    case 'o': return control(s);
    case 'F': return rnd(s, 8) ? (rnd(s, 13) | (rnd(s, 2) ? 128 : 0)) : any_number(s);
    case '8': return rnd(s, 12) ? 8 : any_number(s);
    case '0': return 0;
    }
    return any_number(s);
}

static void on_signal(int g, siginfo_t *i, void *context) {
    (void)context;
    if ((g == SIGSEGV || g == SIGBUS || g == SIGILL || g == SIGFPE) && i->si_code > 0)  // this program is damaged
        for (;;) call3(SYS_exit_group, 7, 0, 0);
}

void come_back(void);
asm("come_back: mov $15, %eax; syscall");

static void prepare(void) {  // what random calls may have spoilt
    struct {
        void (*handler)(int, siginfo_t *, void *);
        u64 flags;
        void (*restorer)(void);
        u64 mask;
    } a = { on_signal, 0x04000004, come_back, 0 };
    u64 zero = 0;
    for (int g = 1; g < 65; g++) call(SYS_rt_sigaction, (u64[6]){ g, (u64)&a, 0, 8 });
    call(SYS_rt_sigprocmask, (u64[6]){ SIG_SETMASK, (u64)&zero, 0, 8 });
    call3(SYS_chdir, (u64)home, 0, 0);
    call3(SYS_umask, 022, 0, 0);
}

static void refresh_memory(struct state *s) {  // the arena becomes whole and writable again
    (void)s;
    call(SYS_mmap,
        (u64[6]){ (u64)arena, ARENA, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, (u64)-1, 0 });
}

static void tidy_files(struct state *s) {
    for (u64 k = 3; k < 110; k++) call3(SYS_close, k, 0, 0);
    call3(SYS_chdir, (u64)home, 0, 0);
    for (int i = 7; i >= 0; i--) {
        call3(SYS_chmod, (u64)NAME[i], 0755, 0);
        if (!rnd(s, 3)) call3(SYS_unlink, (u64)NAME[i], 0, 0);
        else call3(SYS_truncate, (u64)NAME[i], rnd(s, 5000), 0);
    }
    call3(SYS_mkdir, (u64) "d", 0755, 0);
    call3(SYS_mkdir, (u64) "d/e", 0755, 0);
    call3(SYS_symlink, (u64) "d/a", (u64) "link", 0);
    call3(SYS_symlink, (u64) "loop", (u64) "loop", 0);
    call(SYS_mknod, (u64[6]){ (u64) "fifo", S_IFIFO | 0644 });
    call3(SYS_unlink, (u64) "sock", 0, 0);
}

static void one(struct state *s, int weights) {
    int w = rnd(s, weights);
    size_t k = 0;
    while ((w -= CALL[k].weight) >= 0) k++;
    u64 a[6] = { 0 };
    int n = 0;
    for (const char *c = CALL[k].args; *c && n < 6; c++) a[n++] = argument(s, *c);
    long nr = CALL[k].nr;
    if (nr ==
        SYS_mmap) {  // into the arena, or somewhere the kernel chooses; without the flags that reserve memory for good
        a[3] = (a[3] & 0x4000f) | (rnd(s, 3) ? MAP_FIXED : 0) | (rnd(s, 2) ? MAP_ANONYMOUS : 0);
        a[3] = (a[3] & ~3ul) | (1 + rnd(s, 2));
        if (a[3] & MAP_FIXED && !usable((char *)a[0], a[1])) a[3] &= ~(u64)MAP_FIXED;
    }
    if ((nr == SYS_munmap || nr == SYS_mprotect || nr == SYS_madvise || nr == SYS_mremap) &&
        !usable((char *)a[0], a[1]) && rnd(s, 50))
        return;  // rarely: it hits this very program
    if (nr == SYS_mremap && a[3] & 2 && !usable((char *)a[4], a[2])) return;
    if ((nr == SYS_kill && (long)a[0] == -1 && rnd(s, 50)) || (nr == SYS_prctl && a[0] == 1)) return;
    if (s->log >= 0) {
        char b[200];
        int l = snprintf(
            b, sizeof(b), "%ld: call %ld (%lx, %lx, %lx, %lx, %lx, %lx)", s->n, nr, a[0], a[1], a[2], a[3], a[4], a[5]);
        call3(SYS_write, s->log, (u64)b, l);
    }
    struct itimerval t = { { 0, 5000 }, { 0, 20000 } };  // nothing may wait for long
    if (s->alone && nr != SYS_setitimer) call3(SYS_setitimer, ITIMER_REAL, (u64)&t, 0);
    long r = call(nr, a);
    if (s->log >= 0) {
        char b[40];
        call3(SYS_write, s->log, (u64)b, snprintf(b, sizeof(b), " = %ld\n", r));
    }
    s->n++;
    if (board) __atomic_add_fetch(board, 1, __ATOMIC_RELAXED);
}

static void children(struct state *s) {  // processes that begin and end in odd ways
    int k = rnd(s, 6);
    if (s->log >= 0) dprintf(s->log, "%ld: child %d\n", s->n, k);
    long p;
    if (k == 1)  // the child uses our stack: it must not even return from a function
        asm volatile("syscall; test %%rax, %%rax; jnz 1f; mov $60, %%eax; mov $3, %%edi; syscall; 1:"
            : "=a"(p)
            : "a"(SYS_vfork)
            : "rcx", "r11", "rdi", "memory");
    else p = call3(SYS_fork, 0, 0, 0);
    if (!p) {
        u64 a[6];
        if (k == 2) {  // a program with odd arguments
            char *v[] = { "true", raw_pointer(s), NULL }, *e[] = { NULL, NULL };
            call3(SYS_execve, rnd(s, 2) ? (u64) "/system/bin/true" : path(s), rnd(s, 2) ? (u64)v : record(s),
                rnd(s, 2) ? (u64)e : record(s));
        } else if (k == 3) {  // a return from a signal that never came
            call3(SYS_rt_sigreturn, 0, 0, 0);
        } else if (k == 4) {
            for (int i = 0; i < 6; i++) a[i] = i == 0 ? (u64)(flags(s) & ~0x7e020000ul) | SIGCHLD : (u64)raw_pointer(s);
            if (!(a[0] & 0x100)) call(SYS_clone, a);
        } else if (k == 5) {
            const char *pl[] = { "stdio", "stdio rpath", "", "nonsense", "stdio rpath wpath inet proc exec" };
            for (int i = 0; i < 4; i++) call3(1004, rnd(s, 3) ? path(s) : 0, path(s), 0);
            call3(1003, rnd(s, 3) ? (u64)pl[rnd(s, 5)] : path(s), 0, 0);
            int w = total_weight();
            for (int i = 0; i < 60; i++) one(s, w);
        }
        for (;;) call3(SYS_exit_group, 0, 0, 0);
    }
    if (p > 0) {
        struct itimerval t = { { 0, 5000 }, { 0, 50000 } };
        call3(SYS_setitimer, ITIMER_REAL, (u64)&t, 0);
        if (call(SYS_wait4, (u64[6]){ p }) == -EINTR) {
            call3(SYS_kill, p, SIGKILL, 0);
            call(SYS_wait4, (u64[6]){ p });
        }
    }
}

static void loop(struct state *s, long steps) {
    int w = total_weight();
    prepare();
    tidy_files(s);
    while (s->n < steps) {
        if (!(s->n % 64)) prepare();
        if (!(s->n % 256)) refresh_memory(s);
        if (!(s->n % 512)) tidy_files(s);
        if (s->alone && !rnd(s, 200)) children(s);
        one(s, w);
    }
}

static int shelf(int fd) {
    int f = memfd_create("shelf", 0);
    return f < 0 ? -1 : dup2(f, fd);
}

static struct state thread_state[4];
static int thread_main(void *arg) {
    loop(arg, 1 << 30);
    return 0;
}

static void worker(u64 seed, int log, long steps) {  // never returns
    struct state s = { .seed = seed * 0x9E3779B97F4A7C15ull | 1, .log = log };
    for (int i = 0; i < 20; i++) rnd64(&s);
    s.shelf = shelf(1010);
    int threads = log >= 0 ? 0 : rnd(&s, 3) ? 0 : 1 + rnd(&s, 3);
    s.alone = !threads;
    struct rlimit core = { 0, 0 };
    setrlimit(RLIMIT_CORE, &core);
    setsid();
    mkdir(home, 0755);
    if (chown(home, USER, USER) || setgroups(0, NULL) || setresgid(USER, USER, USER) || setresuid(USER, USER, USER))
        _exit(9);
    arena = mmap(NULL, ARENA + 2 * PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (arena == MAP_FAILED) _exit(9);
    arena += PAGE;
    mprotect(arena, ARENA, PROT_READ | PROT_WRITE);
    for (int i = 0; i < threads; i++) {
        thread_state[i] = (struct state){ .seed = rnd64(&s) | 1, .log = -1, .shelf = shelf(1011 + i) };
        char *stack = mmap(NULL, 1 << 18, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        clone(thread_main, stack + (1 << 18),
            CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM, &thread_state[i]);
    }
    loop(&s, steps);
    _exit(0);
}

// ---- the one who watches ------------------------------------------------------------------------
static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static long meminfo(const char *key) {
    char b[4096], *p;
    int f = open("/proc/meminfo", O_RDONLY);
    ssize_t n = read(f, b, sizeof(b) - 1);
    close(f);
    b[n > 0 ? n : 0] = 0;
    return (p = strstr(b, key)) ? atol(p + strlen(key)) : -1;
}

static void nudge(pid_t p) {  // wakes every thread that waits for something
    char d[40];
    snprintf(d, sizeof(d), "/proc/%d/task", (int)p);
    DIR *f = opendir(d);
    if (!f) return;
    for (struct dirent *e; (e = readdir(f));)
        if (*e->d_name != '.') syscall(SYS_tgkill, p, atoi(e->d_name), SIGALRM);
    closedir(f);
}

// Ends a worker, however it feels about that. One that stays is a fault of the kernel: shows where it waits.
static bool finish(pid_t p) {
    kill(p, SIGKILL);
    for (double until = now() + 15; now() < until; usleep(2000))
        if (waitpid(p, NULL, WNOHANG) == p) return true;
    char b[8192];
    snprintf(b, sizeof(b), "/proc/%d/stack", (int)p);
    int f = open(b, O_RDONLY);
    ssize_t n = read(f, b, sizeof(b) - 1);
    close(f);
    printf("STUCK: process %d does not end\n%.*s", (int)p, n > 0 ? (int)n : 0, b);
    fflush(stdout);
    return false;
}

static void end_all(void) {  // every process of the user, also the ones that ran away
    pid_t p = fork();
    if (!p) {
        if (setresuid(USER, USER, USER)) _exit(1);
        kill(-1, SIGKILL);
        _exit(0);
    }
    waitpid(p, NULL, 0);
}

static char state_of(const char *pid, int *uid, char *name, int *parent) {
    char f[300], b[2048];
    snprintf(f, sizeof(f), "/proc/%s/status", pid);
    int d = open(f, O_RDONLY);
    ssize_t n = read(d, b, sizeof(b) - 1);
    close(d);
    b[n > 0 ? n : 0] = 0;
    char *s = strstr(b, "State:"), *u = strstr(b, "Uid:");
    if (!s || !u) return 0;
    *uid = atoi(u + 4);
    if (name) sscanf(b, "Name: %31[^\n]", name);
    char *pp = strstr(b, "PPid:");
    if (parent) *parent = pp ? atoi(pp + 5) : -1;
    return s[6 + strspn(s + 6, " \t")];
}

// Nothing of the user may be left, not even as a process that nobody has asked for its result, and init must be well.
static bool all_gone(void) {
    char name[32], left[400] = "";
    int uid, n = 0, parent = 0;
    for (double until = now() + 5; now() < until; usleep(20000)) {
        while (waitpid(-1, NULL, WNOHANG | __WALL) > 0) {}  // CLONE_PARENT makes children of this program
        DIR *d = opendir("/proc");
        if (!d) return false;
        n = 0;
        for (struct dirent *e; (e = readdir(d));) {
            char st = *e->d_name >= '0' && *e->d_name <= '9' ? state_of(e->d_name, &uid, name, &parent) : 0;
            if (!st || uid != USER) continue;
            if (n++ < 5)
                snprintf(left + (n > 1 ? strlen(left) : 0), 80, " %s(%s) %c, child of %d", e->d_name, name, st, parent);
        }
        closedir(d);
        if (!n) break;
    }
    char init = state_of("1", &uid, NULL, NULL);
    if (n) printf("LEFT: %d processes:%s\n", n, left);
    if (init != 'S' && init != 'R') printf("INIT: is in state %c\n", init ? init : '?');
    return !n && (init == 'S' || init == 'R');
}

static void nothing(void) {  // instead of the terminal
    int null = open("/dev/null", O_RDWR);
    for (int k = 0; k < 3; k++) dup2(null, k);
}

int main(int argc, char **argv) {
    if (argc > 3 && !strcmp(argv[1], "trace")) {
        snprintf(home, sizeof(home), "%s/t", getcwd(NULL, 0));
        dup2(1, 1020);
        nothing();
        worker(strtoull(argv[2], NULL, 10), 1020, atol(argv[3]));
    }
    u64 seed = argc > 1 ? strtoull(argv[1], NULL, 10) : 1;
    double end = now() + (argc > 2 ? atof(argv[2]) : 10);
    int n = argc > 3 ? atoi(argv[3]) : 4, runs = 0, crashed = 0, killed = 0, wrong = 0, by[65] = { 0 },
        code[256] = { 0 };
    if (getuid()) return puts("calls: start it as root"), 2;
    signal(SIGALRM, SIG_IGN);  // until a worker is ready for it
    char *here = getcwd(NULL, 0);
    board = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    struct {
        pid_t p;
        double until;
        u64 seed;
    } w[16] = { 0 };
    n = n > 16 ? 16 : n;
    while (now() < end || w[0].p) {
        bool busy = false;
        for (int i = 0; i < n; i++) {
            if (!w[i].p && now() < end) {
                snprintf(home, sizeof(home), "%s/w%d", here, i);
                w[i].seed = seed++;
                w[i].until = now() + 4;
                if (!(w[i].p = fork())) {
                    nothing();
                    worker(w[i].seed, -1, 200000);
                }
                runs++;
            }
            int st;
            if (w[i].p > 0 && waitpid(w[i].p, &st, WNOHANG) == w[i].p) {
                if (WIFSIGNALED(st)) crashed++, by[WTERMSIG(st) & 63]++;
                else if (WEXITSTATUS(st) == 9) wrong++;
                else code[WEXITSTATUS(st)]++;
                w[i].p = 0;
            } else if (w[i].p > 0 && (now() > w[i].until || now() > end)) {
                killed++;
                if (!finish(w[i].p)) return 4;
                w[i].p = 0;
            }
            if (w[i].p > 0) nudge(w[i].p);
            busy |= w[i].p > 0;
        }
        if (!busy && now() >= end) break;
        usleep(5000);
    }
    end_all();
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
    bool clean = all_gone();
    printf("%d runs up to seed %llu, %ld calls, %d ended by a signal, %d by time\n", runs, (unsigned long long)seed - 1,
        *board, crashed, killed);
    for (int i = 0; i < 64; i++)
        if (by[i]) printf(" signal %d: %d", i, by[i]);
    for (int i = 0; i < 256; i++)
        if (code[i]) printf(" exit %d: %d", i, code[i]);
    puts("");
    printf("kernel memory %ld kB, programs %ld kB, free %ld kB, cached %ld kB\n", meminfo("Slab:"),
        meminfo("AnonPages:"), meminfo("MemFree:"), meminfo("Cached:"));
    return wrong ? 3 : clean ? 0 : 5;
}
