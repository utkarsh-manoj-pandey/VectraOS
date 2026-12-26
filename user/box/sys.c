// SPDX-License-Identifier: GPL-3.0-or-later
// Commands about the system, processes and the network.
#include "box.h"
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/times.h>
#include "../lib/calc.h"
#include "../lib/http.h"

static char *slurp(const char *p, char *b, size_t n) {
    int f = open(p, O_RDONLY);
    ssize_t r = f < 0 ? -1 : read(f, b, n - 1);
    if (f >= 0) close(f);
    b[MAX(r, 0)] = 0;
    b[strcspn(b, "\n")] = 0;
    return b;
}

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static const char *span(u64 s, char *b) {
    if (s >= 86400)
        sprintf(b, "%llu d %llu h %llu min", (unsigned long long)s / 86400, (unsigned long long)s / 3600 % 24,
            (unsigned long long)s / 60 % 60);
    else if (s >= 3600) sprintf(b, "%llu h %llu min", (unsigned long long)s / 3600, (unsigned long long)s / 60 % 60);
    else if (s >= 60) sprintf(b, "%llu min", (unsigned long long)s / 60);
    else sprintf(b, "%llu s", (unsigned long long)s);
    return b;
}

// ---- processes ----------------------------------------------------------------------------------
static struct vx_procinfo *procs(int *n) {
    static struct vx_procinfo p[2048];
    *n = vx_proclist(p, 2048);
    if (*n < 0) *n = 0;
    return p;
}

static char *cmdline(const struct vx_procinfo *p, char *b, int n) {
    char f[40];
    sprintf(f, "/proc/%d/cmdline", p->pid);
    int h = open(f, O_RDONLY), r = h < 0 ? 0 : (int)read(h, b, n - 1);
    if (h >= 0) close(h);
    while (r > 0 && !b[r - 1]) r--;
    for (int i = 0; i < r; i++)
        if (!b[i] || b[i] == '\n') b[i] = ' ';
    b[MAX(r, 0)] = 0;
    if (r <= 0) snprintf(b, n, "[%s]", p->name);
    return b;
}

static void cputime(u64 ns, char *b) {
    u64 s = ns / 1000000000;
    sprintf(b, "%llu:%02llu", (unsigned long long)s / 60, (unsigned long long)s % 60);
}

int ps_main(int argc, char **argv) {
    int all = 0, full = 0, head = 1, only = 0;
    char *fmt = NULL;
    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        if (!strcmp(a, "-o") && i + 1 < argc) {
            fmt = argv[++i];
            continue;
        }
        if (!strncmp(a, "-o", 2)) {
            fmt = a + 2;
            continue;
        }
        if (!strcmp(a, "-p") && i + 1 < argc) {
            only = atoi(argv[++i]);
            all = 1;
            continue;
        }
        if (!strcmp(a, "--no-headers")) {
            head = 0;
            continue;
        }
        for (; *a; a++) switch (*a) {
            case 'a':
            case 'e':
            case 'A':
            case 'x': all = 1; break;
            case 'u':
            case 'f':
            case 'l':
            case 'w': full = 1; break;
            case '-': break;
            default: return usage();
            }
    }
    int n, seen = 0;
    struct vx_procinfo *p = procs(&n);
    struct vx_sysstat s;
    vx_sysstat(&s);
    uid_t me = getuid();
    char c[1024], t[24];
    if (fmt) {
        char *f = strdup(fmt), *k, *cols[16];
        int nc = 0;
        while ((k = strsep(&f, ", ")) && nc < 16)
            if (*k) cols[nc++] = k;
        int h = 0;
        for (int i = 0; i < nc; i++) {
            char *e = strchr(cols[i], '=');
            if (e) *e = 0;
            else h = 1;
        }
        if (h && head) {
            for (int i = 0; i < nc; i++) {
                char u[32];
                int l = 0;
                for (; cols[i][l] && l < 31; l++) u[l] = toupper((u8)cols[i][l]);
                u[l] = 0;
                printf(i == nc - 1 ? "%s" : "%-8s ", u);
            }
            putchar('\n');
        }
        for (int i = 0; i < n; i++) {
            if (only ? p[i].pid != only : !all && p[i].uid != me) continue;
            seen = 1;
            for (int j = 0; j < nc; j++) {
                char v[1100] = "?";
                const char *q = cols[j];
                if (!strcmp(q, "pid")) sprintf(v, "%d", p[i].pid);
                else if (!strcmp(q, "ppid")) sprintf(v, "%d", p[i].ppid);
                else if (!strcmp(q, "comm") || !strcmp(q, "ucmd")) strcpy(v, p[i].name);
                else if (!strcmp(q, "args") || !strcmp(q, "cmd") || !strcmp(q, "command"))
                    strcpy(v, cmdline(&p[i], c, sizeof(c)));
                else if (!strcmp(q, "user") || !strcmp(q, "euser") || !strcmp(q, "ruser"))
                    strcpy(v, user_name(p[i].uid));
                else if (!strcmp(q, "uid")) sprintf(v, "%u", p[i].uid);
                else if (!strcmp(q, "rss")) sprintf(v, "%llu", (unsigned long long)p[i].rss / 1024);
                else if (!strcmp(q, "vsz")) sprintf(v, "%llu", (unsigned long long)p[i].vsize / 1024);
                else if (!strcmp(q, "stat") || !strcmp(q, "state") || !strcmp(q, "s")) sprintf(v, "%c", p[i].state);
                else if (!strcmp(q, "time")) cputime(p[i].cpu_ns, v);
                else if (!strcmp(q, "pcpu") || !strcmp(q, "%cpu"))
                    sprintf(v, "%.1f", 100.0 * p[i].cpu_ns / MAX(s.uptime_ns - p[i].start_ns, 1ull));
                else if (!strcmp(q, "pmem") || !strcmp(q, "%mem")) sprintf(v, "%.1f", 100.0 * p[i].rss / s.mem_total);
                else if (!strcmp(q, "ni")) sprintf(v, "%d", p[i].nice);
                else if (!strcmp(q, "tty")) strcpy(v, "?");
                printf(j == nc - 1 ? "%s" : "%-8s ", v);
            }
            putchar('\n');
        }
        return only && !seen;
    }
    if (head) puts(full ? "USER         PID %CPU %MEM    VSZ    RSS S   TIME COMMAND" : "  PID   TIME COMMAND");
    int W = isatty(1) ? term_width() : 4096;
    for (int i = 0; i < n; i++) {
        if (only ? p[i].pid != only : !all && p[i].uid != me) continue;
        seen = 1;
        cputime(p[i].cpu_ns, t);
        cmdline(&p[i], c, sizeof(c));
        if (full) {
            char a[12], b[12];
            int k = printf("%-10s %5d %4.1f %4.1f %6s %6s %c %6s ", user_name(p[i].uid), p[i].pid,
                100.0 * p[i].cpu_ns / MAX(s.uptime_ns - p[i].start_ns, 1ull), 100.0 * p[i].rss / s.mem_total,
                human(p[i].vsize, a), human(p[i].rss, b), p[i].state, t);
            printf("%.*s\n", MAX(W - k, 10), c);
        } else printf("%5d %6s %.*s\n", p[i].pid, t, W - 14, c);
    }
    return only && !seen;
}

static int topsort;

static int cmptop(const void *a, const void *b) {
    const struct vx_procinfo *x = a, *y = b;
    u64 u = topsort ? x->rss : x->vsize, v = topsort ? y->rss : y->vsize;
    return u < v ? 1 : u > v ? -1 : x->pid - y->pid;
}

static void bar(const char *n, double f, const char *txt, int w) {
    f = CLAMP(f, 0.0, 1.0);
    int k = f * w + 0.5;
    printf("%-5s\033[%dm", n, f > 0.85 ? 31 : f > 0.6 ? 33 : 32);
    for (int i = 0; i < w; i++) fputs(i < k ? "\u2588" : i == k ? "\033[90m\u2591" : "\u2591", stdout);
    printf("\033[0m %s\033[K\r\n", txt);
}

int top_main(int argc, char **argv) {
    int once = argc > 1 && strchr(argv[1], 'b');
    static struct {
        int pid;
        u64 ns;
    } old[2048];
    int nold = 0;
    struct vx_sysstat a, b;
    vx_sysstat(&a);
    double t0 = now();
    if (!once) {
        term_raw(1);
        printf("\033[?1049h\033[?25l");
    }
    u64 slow = 300;
    for (int first = 1;; first = 0) {
        int k = once ? (usleep(300000), -1) : read_key(slow), n;
        slow = 1500;
        if (k == 'q' || k == 3 || k == K_EOF) break;
        if (k == 'm' || k == 'M') topsort = 1;
        if (k == 'c' || k == 'P' || k == 'p') topsort = 0;
        int kl = k == 'k';
        vx_sysstat(&b);
        struct vx_procinfo *p = procs(&n);
        double dt = now() - t0;
        if (dt < 0.05) dt = 0.05;
        t0 = now();
        int H = once ? 1000 : term_height(), W = once ? 200 : term_width();
        char x[40], y[40], l[128];
        int np = 0;
        static struct {
            int pid;
            u64 ns;
        } cur[2048];
        for (int i = 0; i < n; i++) {
            cur[np].pid = p[i].pid;
            cur[np++].ns = p[i].cpu_ns;
            u64 d = 0;
            for (int j = 0; j < nold; j++)
                if (old[j].pid == p[i].pid) d = p[i].cpu_ns - old[j].ns;
            p[i].vsize = d;
        }
        memcpy(old, cur, sizeof(old[0]) * np);
        nold = np;
        if (first && !once) {
            a = b;
            continue;
        }
        if (first) {
            a = b;
            continue;
        }
        qsort(p, n, sizeof(*p), cmptop);
        if (!once) printf("\033[H");
        u64 bs = 0, is = 0;
        for (u32 i = 0; i < b.ncpu && i < 64; i++) {
            bs += b.cpu[i].busy_ns - a.cpu[i].busy_ns;
            is += b.cpu[i].idle_ns - a.cpu[i].idle_ns;
        }
        double cpu = bs + is ? (double)bs / (bs + is) : 0;
        int bw = CLAMP(W - 40, 10, 40);
        sprintf(l, "%.0f%% of %u cores", cpu * 100, b.ncpu);
        bar("CPU", cpu, l, bw);
        u64 used = b.mem_total - b.mem_free - b.mem_cached;
        sprintf(l, "%sB of %sB", human(used, x), human(b.mem_total, y));
        bar("RAM", (double)used / b.mem_total, l, bw);
        printf("up %s, %u processes, %u threads", span(b.uptime_ns / 1000000000, x), b.nproc, b.nthread);
        if (b.zram_orig) printf(", %sB compressed to %sB", human(b.zram_orig, x), human(b.zram_comp, y));
        printf("\033[K\r\n\033[K\r\n\033[7m%6s %-10s %6s %7s %2s %7s  %-*s\033[0m\r\n", "PID", "USER", "%CPU", "MEMORY",
            "S", "TIME", MAX(W - 45, 8), "COMMAND");
        for (int i = 0; i < n && i < H - 6; i++) {
            char c[512];
            cputime(p[i].cpu_ns, x);
            printf("%6d %-10.10s %6.1f %7s %2c %7s  %.*s\033[K%s\n", p[i].pid, user_name(p[i].uid),
                p[i].vsize / 1e7 / dt, human(p[i].rss, y), p[i].state, x, MAX(W - 45, 8), cmdline(&p[i], c, sizeof(c)),
                once ? "" : "\r");
        }
        if (once) break;
        printf("\033[J\033[%d;1H\033[7m q quit   c by CPU   m by memory   k end the first process \033[0m", H);
        fflush(stdout);
        if (kl && n) {
            printf("\r\033[KEnd process %d (%s)? y/n ", p[0].pid, p[0].name);
            fflush(stdout);
            if (read_key(-1) == 'y') kill(p[0].pid, SIGTERM);
            slow = 100;
        }
        a = b;
    }
    if (!once) {
        printf("\033[?1049l");
        term_raw(0);
    }
    return 0;
}

static const char *const N[] = { "EXIT", "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL", "USR1",
    "SEGV", "USR2", "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT", "STOP", "TSTP", "TTIN", "TTOU", "URG", "XCPU",
    "XFSZ", "VTALRM", "PROF", "WINCH", "POLL", "PWR", "SYS" };
static const char *signame(int s) { return s >= 0 && s < LEN(N) ? N[s] : "?"; }

static int signo(const char *s) {
    if (isdigit((u8)*s)) return atoi(s);
    if (!strncasecmp(s, "SIG", 3)) s += 3;
    for (int i = 1; i < LEN(N); i++)
        if (!strcasecmp(s, N[i])) return i;
    die("%s: unknown signal", s);
}

int kill_main(int argc, char **argv) {  // kill, killall, pkill, pidof, pgrep
    int s = SIGTERM, k = 1, r = 1, f = 0, l = 0, one = 0, names = strcmp(prog, "kill") != 0,
        show = !strcmp(prog, "pidof") || !strcmp(prog, "pgrep");
    for (; k < argc && argv[k][0] == '-' && argv[k][1]; k++) {
        char *a = argv[k] + 1;
        if (!strcmp(a, "-")) {
            k++;
            break;
        }
        if (!strcmp(a, "l") && !names) {
            if (k + 1 < argc) {
                for (k++; k < argc; k++) {
                    if (isdigit((u8)*argv[k])) puts(signame(atoi(argv[k]) & 127));
                    else printf("%d\n", signo(argv[k]));
                }
                return 0;
            }
            for (int i = 1; i < 32; i++) printf("%2d %-8s%s", i, signame(i), i % 6 && i < 31 ? " " : "\n");
            return 0;
        }
        if (!strcmp(a, "f")) f = 1;
        else if (!strcmp(a, "l") && show) l = 1;
        else if (!strcmp(a, "s") && !show && k + 1 < argc) s = signo(argv[++k]);
        else if (!strcmp(a, "s")) one = 1;
        else if (!strcmp(a, "x") || !strcmp(a, "q") || !strcmp(a, "n") || !strcmp(a, "u"))
            ;
        else s = signo(a);
    }
    if (k >= argc) return usage();
    int any = 0;
    if (!names) {
        r = 0;
        for (; k < argc; k++) {
            char *e;
            long p = strtol(argv[k], &e, 10);
            if (*e) {
                r = warnx("%s: not a process number", argv[k]);
                continue;
            }
            if (kill(p, s)) r = warn("%s", argv[k]);
        }
        return r;
    }
    int n;
    struct vx_procinfo *p = procs(&n);
    for (; k < argc; k++)
        for (int i = 0; i < n; i++) {
            char c[4096];
            regex_t re;
            const char *q = strrchr(argv[k], '/');
            int sub = *prog == 'p' && prog[1] != 'i';
            cmdline(&p[i], c, sizeof(c));
            int hit = f || sub ? !regcomp(&re, argv[k], REG_EXTENDED | REG_NOSUB) &&
                    (hit = !regexec(&re, f ? c : p[i].name, 0, NULL, 0), regfree(&re), hit)
                               : !strcmp(p[i].name, q ? q + 1 : argv[k]);
            if (!hit || p[i].pid == getpid()) continue;
            if (show) {
                if (l) printf("%d %s\n", p[i].pid, p[i].name);
                else printf(!strcmp(prog, "pidof") ? any ? " %d" : "%d" : "%d\n", p[i].pid);
                any = 1;
                r = 0;
                if (one) break;
            } else if (kill(p[i].pid, s)) {
                warn("%d", p[i].pid);
            } else r = 0;
        }
    if (any && !strcmp(prog, "pidof")) putchar('\n');
    if (r && !strcmp(prog, "killall")) warnx("no such process");
    return r;
}

// ---- the machine --------------------------------------------------------------------------------
int free_main(int argc, char **argv) {
    int o, h = 1;
    while ((o = getopt(argc, argv, "hbkmg")) != -1)
        if (o == '?') return usage();
        else if (o != 'h') h = o;
    struct vx_sysstat s;
    vx_sysstat(&s);
    u64 v[6] = { s.mem_total, s.mem_total - s.mem_free - s.mem_cached, s.mem_free, s.mem_cached,
        s.mem_free + s.mem_cached, 0 };
    printf("%12s %10s %10s %10s %10s\n%-6s", "total", "used", "free", "cache", "available", "Mem:");
    for (int i = 0; i < 5; i++) {
        char b[16];
        if (h == 1) printf(i ? " %10s" : "%6s", human(v[i], b));
        else
            printf(i ? " %10llu" : "%6llu",
                (unsigned long long)(v[i] /
                    (h == 'b'          ? 1
                            : h == 'k' ? 1024
                            : h == 'm' ? 1 << 20
                                       : 1 << 30)));
    }
    char a[16], b[16];
    printf("\n%-6s%sB of memory pressed into %sB\n", "zRAM:", human(s.zram_orig, a), human(s.zram_comp, b));
    return 0;
}

int uptime_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    struct vx_sysstat s;
    vx_sysstat(&s);
    char t[32], b[64], l[64];
    time_t n = time(NULL);
    strftime(t, sizeof(t), "%H:%M:%S", localtime(&n));
    slurp("/proc/loadavg", l, sizeof(l));
    float x = 0, y = 0, z = 0;
    sscanf(l, "%f %f %f", &x, &y, &z);
    printf(" %s up %s, load average: %.2f, %.2f, %.2f\n", t, span(s.uptime_ns / 1000000000, b), x, y, z);
    return 0;
}

int uname_main(int argc, char **argv) {
    struct utsname u;
    uname(&u);
    int o, f = 0;
    static const struct option L[] = { { "all", 0, 0, 'a' }, { "kernel-name", 0, 0, 's' },
        { "kernel-release", 0, 0, 'r' }, { "machine", 0, 0, 'm' }, { "nodename", 0, 0, 'n' }, { 0 } };
    const char *k = "snrvmo";
    if (!strcmp(prog, "arch")) {
        puts(u.machine);
        return 0;
    }
    while ((o = getopt_long(argc, argv, "asnrvmpio", L, NULL)) != -1) {
        if (o == '?') return usage();
        if (o == 'a') f = 63;
        else if (o == 'p' || o == 'i') f |= 16;
        else f |= 1 << (strchr(k, o) - k);
    }
    if (!f) f = 1;
    const char *v[] = { u.sysname, u.nodename, u.release, u.version, u.machine, "VectraOS" };
    int any = 0;
    for (int i = 0; i < 6; i++)
        if (f & (1 << i)) {
            printf("%s%s", any ? " " : "", v[i]);
            any = 1;
        }
    putchar('\n');
    return 0;
}

int vsys_main(int argc, char **argv) {  // vsys REQUEST [WORD...]: asks the system service and prints the answer
    char b[8192];
    size_t l = 0;
    if (argc < 2) return 2;
    for (int i = 1; i < argc; i++) {
        size_t k = strlen(argv[i]) + 1;
        if (l + k > sizeof(b)) return warnx("too long");
        memcpy(b + l, argv[i], k);
        l += k;
    }
    int s = vsys_connect();
    if (s < 0) return warnx("the system service is not running");
    send(s, b, l, MSG_NOSIGNAL);
    ssize_t n = recv(s, b, sizeof(b) - 1, 0);
    close(s);
    if (n <= 0) return warnx("no answer");
    b[n] = 0;
    size_t o = strlen(b) + 1;
    if ((ssize_t)o < n && b[o]) puts(b + o);
    return strcmp(b, "ok") != 0;
}

int hostname_main(int argc, char **argv) {
    char b[256];
    if (argc > 1 && argv[1][0] != '-') {
        if (vsys(b, sizeof(b), "hostname", argv[1], NULL)) return warnx("%s", b);
        return 0;
    }
    if (argc > 1 && (argv[1][1] == 'i' || argv[1][1] == 'I')) {
        struct vx_netif n[16];
        int c = vx_netcfg(VX_NET_LIST, n, 16);
        for (int i = 0; i < c; i++)
            if (!n[i].loopback && n[i].ip) {
                struct in_addr a = { n[i].ip };
                printf("%s ", inet_ntoa(a));
            }
        putchar('\n');
        return 0;
    }
    gethostname(b, sizeof(b));
    puts(b);
    return 0;
}

int id_main(int argc, char **argv) {
    if (!strcmp(prog, "whoami")) {
        puts(user_name(geteuid()));
        return 0;
    }
    int o, w = 0, nm = 0;
    while ((o = getopt(argc, argv, "ugGnr")) != -1)
        if (o == 'n') nm = 1;
        else if (o == 'r')
            ;
        else if (o == '?') return usage();
        else w = o;
    uid_t u = geteuid();
    gid_t g = getegid(), gs[64];
    int n = getgroups(64, gs);
    if (optind < argc) {
        struct passwd *p = getpwnam(argv[optind]);
        if (!p) return warnx("%s: no such user", argv[optind]);
        u = p->pw_uid;
        g = p->pw_gid;
        n = 64;
        getgrouplist(p->pw_name, g, gs, &n);
    }
    if (!strcmp(prog, "groups")) {
        w = 'G';
        nm = 1;
    }
    int un = 0;
    for (int i = 0; i < n; i++) {
        int dup = 0;
        for (int k = 0; k < un; k++) dup |= gs[k] == gs[i];
        if (!dup) gs[un++] = gs[i];
    }
    n = un;
    if (w == 'u') {
        if (nm) puts(user_name(u));
        else printf("%u\n", u);
        return 0;
    }
    if (w == 'g') {
        if (nm) puts(group_name(g));
        else printf("%u\n", g);
        return 0;
    }
    if (w == 'G') {
        if (nm) printf("%s", group_name(g));
        else printf("%u", g);
        for (int i = 0; i < n; i++)
            if (gs[i] != g) {
                if (nm) printf(" %s", group_name(gs[i]));
                else printf(" %u", gs[i]);
            }
        putchar('\n');
        return 0;
    }
    printf("uid=%u(%s) gid=%u(%s) groups=%u(%s)", u, user_name(u), g, group_name(g), g, group_name(g));
    for (int i = 0; i < n; i++)
        if (gs[i] != g) printf(",%u(%s)", gs[i], group_name(gs[i]));
    putchar('\n');
    return 0;
}

static const char *vendor(unsigned v) {
    static const struct {
        u16 v;
        const char *n;
    } V[] = { { 0x8086, "Intel" }, { 0x1022, "AMD" }, { 0x1002, "AMD Radeon" }, { 0x10de, "NVIDIA" },
        { 0x10ec, "Realtek" }, { 0x14e4, "Broadcom" }, { 0x168c, "Qualcomm Atheros" }, { 0x17cb, "Qualcomm" },
        { 0x14c3, "MediaTek" }, { 0x1af4, "Virtio" }, { 0x1b36, "QEMU" }, { 0x1234, "QEMU" }, { 0x15ad, "VMware" },
        { 0x80ee, "VirtualBox" }, { 0x144d, "Samsung" }, { 0x15b7, "SanDisk" }, { 0x1c5c, "SK hynix" },
        { 0x126f, "Silicon Motion" }, { 0x1987, "Phison" }, { 0x1344, "Micron" }, { 0xc0a9, "Crucial" },
        { 0x2646, "Kingston" }, { 0x1912, "Renesas" }, { 0x1b21, "ASMedia" }, { 0x1106, "VIA" }, { 0x11ab, "Marvell" },
        { 0x1969, "Atheros" }, { 0x1d6a, "Aquantia" }, { 0x102b, "Matrox" }, { 0x1a03, "ASPEED" },
        { 0x197b, "JMicron" }, { 0x1217, "O2 Micro" }, { 0x1180, "Ricoh" }, { 0x5853, "Xen" }, { 0x106b, "Apple" } };
    for (int i = 0; i < LEN(V); i++)
        if (V[i].v == v) return V[i].n;
    return NULL;
}

static const char *pci_class(unsigned c) {
    static const struct {
        u16 c;
        const char *n;
    } C[] = { { 0x0100, "SCSI controller" }, { 0x0101, "IDE controller" }, { 0x0104, "RAID controller" },
        { 0x0106, "SATA controller" }, { 0x0108, "NVMe SSD" }, { 0x0200, "Ethernet" }, { 0x0280, "Wireless network" },
        { 0x0300, "Graphics" }, { 0x0302, "3D graphics" }, { 0x0380, "Display" }, { 0x0401, "Audio" },
        { 0x0403, "HD audio" }, { 0x0480, "Multimedia" }, { 0x0500, "Memory" }, { 0x0580, "Memory" },
        { 0x0600, "Host bridge" }, { 0x0601, "ISA bridge" }, { 0x0604, "PCI bridge" }, { 0x0680, "Bridge" },
        { 0x0700, "Serial port" }, { 0x0780, "Communication" }, { 0x0805, "SD card reader" },
        { 0x0c03, "USB controller" }, { 0x0c05, "SMBus" }, { 0x0c80, "Serial bus" }, { 0x0d11, "Bluetooth" },
        { 0x1080, "Encryption" }, { 0x1180, "Signal processing" } };
    for (int i = 0; i < LEN(C); i++)
        if (C[i].c == c) return C[i].n;
    return "Device";
}

int lspci_main(int argc, char **argv) {
    (void)argv;
    int n = argc > 1;
    if (!strcmp(prog, "lsusb")) {
        static const char *const S[] = { "", "12 Mb/s", "1.5 Mb/s", "480 Mb/s", "5 Gb/s", "10 Gb/s" };
        FILE *f = fopen("/proc/usb", "r");
        int d, sp, cl;
        unsigned v, p;
        char l[256], ok[8], nm[200];
        if (!f) return warn("/proc/usb");
        while (fgets(l, sizeof(l), f)) {
            *nm = 0;
            if (sscanf(l, "%d %x:%x %x %d %7s %199[^\n]", &d, &v, &p, (unsigned *)&cl, &sp, ok, nm) >= 6)
                printf("%*s%04x:%04x  %-10s %s%s\n", d * 2, "", v, p, S[CLAMP(sp, 0, 5)], *nm ? nm : "USB device",
                    strcmp(ok, "ok") ? "  (no driver)" : "");
        }
        fclose(f);
        return 0;
    }
    FILE *f = fopen("/proc/pci", "r");
    if (!f) return warn("/proc/pci");
    char l[128], at[12], dr[24];
    unsigned v, d, c, r;
    while (fgets(l, sizeof(l), f))
        if (sscanf(l, "%11s %x:%x %x %x %23s", at, &v, &d, &c, &r, dr) == 6) {
            const char *vn = vendor(v);
            printf("%s %s: ", at, pci_class(c >> 8));
            if (vn && !n) printf("%s %04x", vn, d);
            else printf("%04x:%04x", v, d);
            printf(" (rev %02x)%s%s\n", r, strcmp(dr, "-") ? "  driver: " : "", strcmp(dr, "-") ? dr : "");
        }
    fclose(f);
    return 0;
}

static void blk_line(const struct vx_blkinfo *b, int d, int last) {
    char s[16];
    printf("%s%-*s %6s %-8s %-10s %-14s %s\n", d ? last ? "└─" : "├─" : "", d ? 14 : 16, b->name,
        human(b->sectors * b->sector_size, s),
        d ? "part"
            : !strncmp(b->name, "cd", 2) || !strncmp(b->name, "sr", 2) ? "rom"
            : b->removable                                             ? "usb"
            : !strncmp(b->name, "loop", 4)                             ? "loop"
                                                                       : "disk",
        *b->fstype ? b->fstype : "-",
        *b->label       ? b->label
            : *b->model ? b->model
                        : "-",
        b->mountpoint);
}

int lsblk_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    struct vx_blkinfo *b = xmalloc(128 * sizeof(*b));
    int n = vx_blklist(b, 128);
    printf("%-16s %6s %-8s %-10s %-14s %s\n", "NAME", "SIZE", "TYPE", "FSTYPE", "LABEL", "MOUNTPOINT");
    for (int i = 0; i < n; i++)
        if (!*b[i].parent) {
            blk_line(&b[i], 0, 0);
            int last = -1;
            for (int j = 0; j < n; j++)
                if (!strcmp(b[j].parent, b[i].name)) last = j;
            for (int j = 0; j < n; j++)
                if (!strcmp(b[j].parent, b[i].name)) blk_line(&b[j], 1, j == last);
        }
    return 0;
}

int dmesg_main(int argc, char **argv) {
    int o, w = 0;
    while ((o = getopt(argc, argv, "wT")) != -1)
        if (o == 'w') w = 1;
        else if (o == '?') return usage();
    char b[16384];
    size_t off = 0;
    for (;;) {
        long n = vx_klog(b, sizeof(b), off);
        if (n < 0) return warn("cannot read the kernel log");
        if (!n) {
            if (!w) return 0;
            fflush(stdout);
            usleep(200000);
            continue;
        }
        fwrite(b, 1, n, stdout);
        off += n;
    }
}

int mount_main(int argc, char **argv) {
    int o, un = !strcmp(prog, "umount"), r = 0;
    unsigned long f = 0;
    const char *t = NULL;
    char data[512] = "";
    static const struct option L[] = { { "bind", 0, 0, 'B' }, { "move", 0, 0, 'M' }, { 0 } };
    while ((o = getopt_long(argc, argv, "t:o:rwaflv", L, NULL)) != -1) switch (o) {
        case 't': t = optarg; break;
        case 'r': f |= MS_RDONLY; break;
        case 'B': f |= MS_BIND; break;
        case 'M': f |= MS_MOVE; break;
        case 'o': {
            char *s = optarg, *k;
            while ((k = strsep(&s, ",")))
                if (!strcmp(k, "ro")) f |= MS_RDONLY;
                else if (!strcmp(k, "remount")) f |= MS_REMOUNT;
                else if (!strcmp(k, "bind")) f |= MS_BIND;
                else if (!strcmp(k, "nosuid")) f |= MS_NOSUID;
                else if (!strcmp(k, "nodev")) f |= MS_NODEV;
                else if (!strcmp(k, "noexec")) f |= MS_NOEXEC;
                else if (strcmp(k, "rw") && strcmp(k, "loop") && strcmp(k, "defaults")) {
                    if (*data) strcat(data, ",");
                    strncat(data, k, 200);
                }
            break;
        }
        case '?': return usage();
        }
    int n = argc - optind;
    char **a = argv + optind;
    if (un) {
        if (!n) return usage();
        for (int i = 0; i < n; i++)
            if (umount(a[i])) r = warn("%s", a[i]);
        return r;
    }
    if (!n) {
        FILE *m = fopen("/proc/mounts", "r");
        char l[1024], d[256], at[512], ty[32], op[128];
        if (!m) return warn("/proc/mounts");
        while (fgets(l, sizeof(l), m))
            if (sscanf(l, "%255s %511s %31s %127s", d, at, ty, op) == 4)
                printf("%s on %s type %s (%s)\n", d, at, ty, op);
        fclose(m);
        return 0;
    }
    if (n == 1 && !(f & MS_REMOUNT)) return usage();
    const char *src = n > 1 ? a[0] : NULL, *dst = a[n > 1];
    if (t || (f & (MS_BIND | MS_MOVE | MS_REMOUNT)))
        return mount(src, dst, t, f, *data ? data : NULL) ? warn("%s", dst) : 0;
    static const char *const all[] = { "vecfs", "vfat", "iso9660" };
    int e = 0;
    for (int i = 0; i < 3; i++) {
        if (!mount(src, dst, all[i], f, *data ? data : NULL)) return 0;
        if (errno == EROFS && !(f & MS_RDONLY) && !mount(src, dst, all[i], f | MS_RDONLY, *data ? data : NULL)) {
            fprintf(stderr, "mount: %s is write protected, mounted read-only\n", src);
            return 0;
        }
        if (errno != EINVAL) e = errno;
    }
    errno = e ? e : EINVAL;
    return warn("%s", src);
}

int power_main(int argc, char **argv) {
    char b[256];
    int rb = *prog == 'r';
    (void)argc;
    (void)argv;
    sync();
    if (!vsys(b, sizeof(b), rb ? "reboot" : "poweroff", NULL)) return 0;
    if (!geteuid() && !kill(1, rb ? SIGINT : SIGTERM)) return 0;
    return warnx("%s", b);
}

int passwd_main(int argc, char **argv) {
    (void)argv;
    if (argc > 1) return usage();
    char o[256], a[256], b[256], m[256];
    struct termios t, q;
    int tty = !tcgetattr(0, &t);
    q = t;
    q.c_lflag &= ~ECHO;
    if (tty) tcsetattr(0, TCSAFLUSH, &q);
    int r = 1;
    char *in[3] = { o, a, b };
    const char *ask_[3] = { "Current password: ", "New password: ", "New password again: " };
    for (int i = 0; i < 3; i++) {
        fputs(ask_[i], stderr);
        if (!fgets(in[i], 256, stdin)) goto out;
        in[i][strcspn(in[i], "\n")] = 0;
        fputc('\n', stderr);
    }
    if (strcmp(a, b)) {
        warnx("the two new passwords are different");
        goto out;
    }
    if (strlen(a) < 4) {
        warnx("this password is too short");
        goto out;
    }
    r = vsys(m, sizeof(m), "password", o, a, NULL) ? warnx("%s", m) : 0;
    if (!r) puts("The password was changed.");

out:
    if (tty) tcsetattr(0, TCSAFLUSH, &t);
    memset(o, 0, 256);
    memset(a, 0, 256);
    memset(b, 0, 256);
    return r;
}

static void cpu_model(char *b, int n) {
    FILE *f = fopen("/proc/cpuinfo", "r");
    char l[512];
    snprintf(b, n, "unknown");
    if (!f) return;
    while (fgets(l, sizeof(l), f))
        if (!strncmp(l, "model name", 10)) {
            char *p = strchr(l, ':') + 1;
            while (*p == ' ') p++;
            p[strcspn(p, "\n")] = 0;
            snprintf(b, n, "%s", p);
            break;
        }
    fclose(f);
}

int vfetch_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    struct vx_sysstat s;
    vx_sysstat(&s);
    struct utsname u;
    uname(&u);
    char t[12][160], b1[64], b2[64], host[65], cpu[80];
    int n = 0;
    gethostname(host, sizeof(host));
    cpu_model(cpu, sizeof(cpu));
    struct statvfs v;
    struct vx_fbinfo fb;
    int f = open("/dev/fb0", O_RDONLY), have = f >= 0 && !ioctl(f, VXFB_INFO, &fb);
    if (f >= 0) close(f);
    const char *up = user_name(geteuid());
#define ROW(k, ...)                                                \
    do {                                                           \
        int _l = snprintf(t[n], 160, "\033[1;35m%-11s\033[0m", k); \
        snprintf(t[n++] + _l, 160 - _l, __VA_ARGS__);              \
    } while (0)
    snprintf(t[n++], 160, "\033[1;35m%s\033[0m@\033[1;35m%s\033[0m", up, host);
    snprintf(t[n++], 160, "\033[90m%.*s\033[0m", (int)(strlen(up) + strlen(host) + 1),
        "--------------------------------------------------------------------------------");
    ROW("System", "VectraOS %s %s", VECTRA_VERSION, access("/run/live", F_OK) ? "" : "(live)");
    ROW("Kernel", "Vectra %s %s", VECTRA_VERSION, u.machine);
    ROW("Uptime", "%s", span(s.uptime_ns / 1000000000, b1));
    ROW("Processor", "%s (%u)", cpu, s.ncpu);
    ROW("Memory", "%sB of %sB", human(s.mem_total - s.mem_free - s.mem_cached, b1), human(s.mem_total, b2));
    if (!statvfs("/", &v))
        ROW("Disk", "%sB of %sB", human((u64)(v.f_blocks - v.f_bfree) * v.f_frsize, b1),
            human((u64)v.f_blocks * v.f_frsize, b2));
    FILE *p = fopen("/proc/pci", "r");
    char l[128];
    unsigned ve, de, cl;
    if (p) {
        while (fgets(l, sizeof(l), p))
            if (sscanf(l, "%*s %x:%x %x", &ve, &de, &cl) == 3 && cl >> 16 == 3 && n < 10)
                ROW("Graphics", "%s %04x", vendor(ve) ? vendor(ve) : "unknown", de);
        fclose(p);
    }
    if (have && n < 11) ROW("Display", "%ux%u", fb.width, fb.height);
    ROW("Shell", "vsh");
    static const char *const A[] = { "\033[38;5;135m██╗\033[38;5;141m           \033[38;5;45m██╗",
        "\033[38;5;135m╚██╗\033[38;5;141m         \033[38;5;45m██╔╝",
        "\033[38;5;134m ╚██╗\033[38;5;141m       \033[38;5;44m██╔╝ ",
        "\033[38;5;134m  ╚██╗\033[38;5;111m     \033[38;5;44m██╔╝  ",
        "\033[38;5;133m   ╚██╗\033[38;5;111m   \033[38;5;43m██╔╝   ", "\033[38;5;133m    ╚██╗ \033[38;5;43m██╔╝    ",
        "\033[38;5;105m     ╚████╔╝     ", "\033[38;5;75m      ╚██╔╝      ", "\033[38;5;75m       ╚═╝       " };
    putchar('\n');
    for (int i = 0; i < MAX(n, LEN(A)); i++)
        printf("  %s\033[0m%*s   %s\n", i < LEN(A) ? A[i] : "", i < LEN(A) ? 0 : 17, "", i < n ? t[i] : "");
    printf("  %17s   ", "");
    for (int i = 40; i < 48; i++) printf("\033[%dm   ", i);
    printf("\033[0m\n\n");
    return 0;
}

// ---- time ---------------------------------------------------------------------------------------
int date_main(int argc, char **argv) {
    int o, u = 0;
    const char *d = NULL, *r = NULL, *fmt = NULL;
    static const struct option L[] = { { "date", 1, 0, 'd' }, { "utc", 0, 0, 'u' }, { "reference", 1, 0, 'r' },
        { "iso-8601", 2, 0, 'I' }, { "rfc-2822", 0, 0, 'R' }, { "rfc-email", 0, 0, 'R' }, { "set", 1, 0, 's' }, { 0 } };
    const char *set = NULL;
    while ((o = getopt_long(argc, argv, "ud:r:I::Rs:", L, NULL)) != -1) switch (o) {
        case 'u': u = 1; break;
        case 'd': d = optarg; break;
        case 'r': r = optarg; break;
        case 'I':
            fmt = optarg && *optarg == 's' ? "%Y-%m-%dT%H:%M:%S%:z"
                : optarg && *optarg == 'm' ? "%Y-%m-%dT%H:%M%:z"
                                           : "%Y-%m-%d";
            break;
        case 'R': fmt = "%a, %d %b %Y %H:%M:%S %z"; break;
        case 's': set = optarg; break;
        default: return usage();
        }
    if (optind < argc && argv[optind][0] == '+') fmt = argv[optind] + 1;
    if (u) {
        setenv("TZ", "UTC0", 1);
        tzset();
    }
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    if (r) {
        struct stat s;
        if (stat(r, &s)) return warn("%s", r);
        t = s.st_mtim;
    }
    const char *q = set ? set : d;
    if (q && parse_when(q, &t)) return warnx("%s: cannot understand this date", q);
    if (set) {
        char b[32], e[256];
        sprintf(b, "%lld", (long long)t.tv_sec);
        if (vsys(e, sizeof(e), "time", b, NULL)) return warnx("%s", e);
    }
    if (!fmt) fmt = "%a %b %e %H:%M:%S %Z %Y";
    if (!*fmt) {
        putchar('\n');
        return 0;
    }
    char f[512], out[1024];
    int k = 0;
    for (const char *p = fmt; *p && k < 480; p++) {
        if (*p == '%' && p[1] == 'N') {
            k += sprintf(f + k, "%09ld", t.tv_nsec);
            p++;
        } else if (*p == '%' && p[1] >= '1' && p[1] <= '9' && p[2] == 'N') {
            char x[12];
            sprintf(x, "%09ld", t.tv_nsec);
            k += sprintf(f + k, "%.*s", p[1] - '0', x);
            p += 2;
        } else if (*p == '%' && p[1] == '-' && p[2]) {
            char x[4] = { '%', p[2], 0 }, y2[64];
            strftime(y2, sizeof(y2), x, localtime(&t.tv_sec));
            char *z = y2;
            while ((*z == '0' || *z == ' ') && z[1]) z++;
            k += sprintf(f + k, "%s", z);
            p += 2;
        } else if (*p == '%' && p[1] == 's') {
            k += sprintf(f + k, "%lld", (long long)t.tv_sec);
            p++;
        } else if (*p == '%' && p[1] == ':' && p[2] == 'z') {
            char z[8];
            strftime(z, sizeof(z), "%z", localtime(&t.tv_sec));
            k += sprintf(f + k, "%.3s:%s", z, z + 3);
            p += 2;
        } else {
            f[k++] = *p;
            if (*p == '%' && p[1]) f[k++] = *++p;
        }
    }
    f[k] = 0;
    if (strftime(out, sizeof(out), f, localtime(&t.tv_sec))) puts(out);
    return 0;
}

int cal_main(int argc, char **argv) {
    time_t n = time(NULL);
    struct tm t = *localtime(&n);
    int d0 = t.tm_mday, m = t.tm_mon, y = t.tm_year + 1900, now_ = 1;
    if (argc == 3) {
        m = atoi(argv[1]) - 1;
        y = atoi(argv[2]);
    } else if (argc == 2) {
        y = atoi(argv[1]);
        m = -1;
    } else if (argc > 3) return usage();
    if (m > 11 || y < 1 || y > 9999) return usage();
    if (m != t.tm_mon || y != t.tm_year + 1900) now_ = 0;
    int a = m < 0 ? 0 : m, b = m < 0 ? 11 : m;
    static const u8 len[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    for (int k = a; k <= b; k++) {
        struct tm x = { .tm_year = y - 1900, .tm_mon = k, .tm_mday = 1, .tm_hour = 12 };
        mktime(&x);
        char h[64];
        strftime(h, sizeof(h), "%B %Y", &x);
        int w = (x.tm_wday + 6) % 7, L = len[k] + (k == 1 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
        printf("%*s%s\nMo Tu We Th Fr Sa Su\n%*s", (20 - (int)strlen(h)) / 2, "", h, w * 3, "");
        for (int d = 1; d <= L; d++) {
            int hi = now_ && d == d0 && isatty(1);
            printf(hi ? "\033[7m%2d\033[0m%s" : "%2d%s", d, ++w % 7 == 0 || d == L ? "\n" : " ");
        }
        if (k < b) putchar('\n');
    }
    return 0;
}

int sleep_main(int argc, char **argv) {
    if (argc < 2) return usage();
    double t = 0;
    for (int i = 1; i < argc; i++) {
        char *e;
        double v = strtod(argv[i], &e);
        if (e == argv[i] || (*e && e[1])) return usage();
        t += v * (*e == 'm' ? 60 : *e == 'h' ? 3600 : *e == 'd' ? 86400 : 1);
    }
    struct timespec s = { t, (t - floor(t)) * 1e9 };
    while (nanosleep(&s, &s) && errno == EINTR);
    return 0;
}

static int spawn_wait(char **v, struct rusage *u) {
    int st;
    pid_t p = fork();
    if (!p) {
        execvp(v[0], v);
        warn("%s", v[0]);
        _exit(errno == ENOENT ? 127 : 126);
    }
    while (wait4(p, &st, 0, u) < 0 && errno == EINTR);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int time_main(int argc, char **argv) {
    int k = 1, posix = 0;
    if (k < argc && !strcmp(argv[k], "-p")) {
        posix = 1;
        k++;
    }
    if (k >= argc) return usage();
    double t = now();
    struct rusage u = { 0 };
    signal(SIGINT, SIG_IGN);
    int r = spawn_wait(argv + k, &u);
    t = now() - t;
    double us = u.ru_utime.tv_sec + u.ru_utime.tv_usec * 1e-6, sy = u.ru_stime.tv_sec + u.ru_stime.tv_usec * 1e-6;
    char b[16];
    if (posix) fprintf(stderr, "real %.2f\nuser %.2f\nsys %.2f\n", t, us, sy);
    else
        fprintf(stderr, "\n%.3f s elapsed, %.3f s user, %.3f s system, %sB memory\n", t, us, sy,
            human(u.ru_maxrss * 1024ull, b));
    return r;
}

static volatile sig_atomic_t alarmed;

static void on_alarm(int s) {
    (void)s;
    alarmed = 1;
}

int timeout_main(int argc, char **argv) {
    int o, s = SIGTERM, fg = 0;
    double k = 0;
    static const struct option L[] = { { "signal", 1, 0, 's' }, { "kill-after", 1, 0, 'k' },
        { "preserve-status", 0, 0, 'p' }, { "foreground", 0, 0, 'f' }, { 0 } };
    while ((o = getopt_long(argc, argv, "+s:k:pf", L, NULL)) != -1)
        if (o == 's') s = signo(optarg);
        else if (o == 'k') k = atof(optarg);
        else if (o == 'p') fg = 1;
        else if (o != 'f') return usage();
    if (argc - optind < 2) return usage();
    char *e;
    double t = strtod(argv[optind], &e);
    t *= *e == 'm' ? 60 : *e == 'h' ? 3600 : *e == 'd' ? 86400 : 1;
    struct sigaction sa = { .sa_handler = on_alarm };
    sigaction(SIGALRM, &sa, NULL);
    pid_t p = fork();
    if (!p) {
        execvp(argv[optind + 1], argv + optind + 1);
        warn("%s", argv[optind + 1]);
        _exit(errno == ENOENT ? 127 : 126);
    }
    struct itimerval it = { { 0, 0 }, { t, (t - floor(t)) * 1e6 } };
    setitimer(ITIMER_REAL, &it, NULL);
    int st, late = 0;
    while (waitpid(p, &st, 0) < 0) {
        if (errno != EINTR) break;
        if (alarmed) {
            alarmed = 0;
            kill(p, late ? SIGKILL : s);
            late = 1;
            if (k > 0) {
                it.it_value.tv_sec = k;
                it.it_value.tv_usec = (k - floor(k)) * 1e6;
                setitimer(ITIMER_REAL, &it, NULL);
            }
        }
    }
    if (late && !fg) return WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL ? 137 : 124;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int watch_main(int argc, char **argv) {
    int o;
    double n = 2;
    while ((o = getopt(argc, argv, "+n:t")) != -1)
        if (o == 'n') n = atof(optarg);
        else if (o == '?') return usage();
    if (optind == argc) return usage();
    char c[4096] = "";
    for (int i = optind; i < argc; i++)
        snprintf(c + strlen(c), sizeof(c) - strlen(c), "%s%s", i > optind ? " " : "", argv[i]);
    for (;;) {
        time_t t = time(NULL);
        printf("\033[H\033[2JEvery %.1f s: %s    %s\n", n, c, ctime(&t));
        fflush(stdout);
        system(c);
        usleep(MAX(n, 0.1) * 1e6);
    }
}

int nice_main(int argc, char **argv) {
    int k = 1, n = 10;
    if (!strcmp(prog, "renice")) {
        if (argc < 3) return usage();
        int r = 0;
        if (!strcmp(argv[k], "-n")) k++;
        n = atoi(argv[k++]);
        for (; k < argc; k++)
            if (strcmp(argv[k], "-p") && setpriority(PRIO_PROCESS, atoi(argv[k]), n)) r = warn("%s", argv[k]);
        return r;
    }
    if (k < argc && !strncmp(argv[k], "-n", 2)) {
        n = argv[k][2] ? atoi(argv[k] + 2) : k + 1 < argc ? atoi(argv[++k]) : 0;
        k++;
    } else if (k < argc && argv[k][0] == '-') n = atoi(argv[k++] + 1);
    if (k >= argc) {
        printf("%d\n", getpriority(PRIO_PROCESS, 0));
        return 0;
    }
    errno = 0;
    if (nice(n) == -1 && errno) warn("cannot change the priority");
    execvp(argv[k], argv + k);
    warn("%s", argv[k]);
    return 127;
}

int nohup_main(int argc, char **argv) {
    if (argc < 2) return usage();
    signal(SIGHUP, SIG_IGN);
    if (!strcmp(prog, "setsid")) {
        if (getpgrp() == getpid() && fork()) return 0;
        setsid();
    } else if (isatty(1)) {
        int f = open("nohup.out", O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (f >= 0) {
            dup2(f, 1);
            if (isatty(2)) dup2(f, 2);
            fprintf(stderr, "nohup: the output goes to nohup.out\n");
        }
    }
    execvp(argv[1], argv + 1);
    warn("%s", argv[1]);
    return 127;
}

int env_main(int argc, char **argv) {
    extern char **environ;
    int o, z = 0;
    if (!strcmp(prog, "printenv")) {
        if (argc > 1) {
            int r = 0;
            for (int i = 1; i < argc; i++) {
                char *v = getenv(argv[i]);
                if (v) puts(v);
                else r = 1;
            }
            return r;
        }
        for (char **e = environ; *e; e++) puts(*e);
        return 0;
    }
    static char *none[] = { NULL };
    static const struct option L[] = { { "ignore-environment", 0, 0, 'i' }, { "unset", 1, 0, 'u' },
        { "chdir", 1, 0, 'C' }, { "null", 0, 0, '0' }, { "split-string", 1, 0, 'S' }, { 0 } };
    char *split = NULL;
    while ((o = getopt_long(argc, argv, "+iu:0C:S:", L, NULL)) != -1)
        if (o == 'i') environ = none;
        else if (o == 'u') unsetenv(optarg);
        else if (o == '0') z = 1;
        else if (o == 'C') {
            if (chdir(optarg)) return warn("%s", optarg);
        } else if (o == 'S') split = optarg;
        else return usage();
    if (optind < argc && !strcmp(argv[optind], "-")) {
        environ = none;
        optind++;
    }
    while (optind < argc && strchr(argv[optind], '=')) putenv(argv[optind++]);
    if (split) {
        char **v = xmalloc((argc + strlen(split) + 2) * sizeof(char *)), *t;
        int n = 0;
        while ((t = strsep(&split, " \t")))
            if (*t) v[n++] = t;
        while (optind < argc) v[n++] = argv[optind++];
        v[n] = NULL;
        execvp(v[0], v);
        warn("%s", v[0]);
        return 127;
    }
    if (optind < argc) {
        execvp(argv[optind], argv + optind);
        warn("%s", argv[optind]);
        return errno == ENOENT ? 127 : 126;
    }
    for (char **e = environ; *e; e++) {
        fputs(*e, stdout);
        putchar(z ? 0 : '\n');
    }
    return 0;
}

int which_main(int argc, char **argv) {
    int o, a = 0, r = 0;
    while ((o = getopt(argc, argv, "as")) != -1)
        if (o == 'a') a = 1;
        else if (o == '?') return usage();
    if (optind == argc) return usage();
    for (int i = optind; i < argc; i++) {
        int hit = 0;
        if (strchr(argv[i], '/')) {
            if (!access(argv[i], X_OK)) {
                puts(argv[i]);
                hit = 1;
            }
        } else {
            char *p = xstrdup(getenv("PATH") ? getenv("PATH") : "/bin"), *d;
            while ((d = strsep(&p, ":"))) {
                char *f = joinpath(*d ? d : ".", argv[i]);
                struct stat s;
                if (!access(f, X_OK) && !stat(f, &s) && S_ISREG(s.st_mode)) {
                    puts(f);
                    hit = 1;
                    if (!a) break;
                }
                free(f);
            }
        }
        if (!hit) r = 1;
    }
    return r;
}

int clear_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    fputs(!strcmp(prog, "reset") ? "\033c\033[2J\033[H\033[?25h\033[0m" : "\033[H\033[2J\033[3J", stdout);
    return 0;
}

int tty_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    char *n = ttyname(0);
    puts(n ? n : "not a tty");
    return !n;
}

int stty_main(int argc, char **argv) {
    struct termios t;
    if (tcgetattr(0, &t)) return warn("standard input");
    struct winsize w = { 0 };
    ioctl(0, TIOCGWINSZ, &w);
    if (argc < 2 || !strcmp(argv[1], "-a")) {
        printf("speed 38400 baud; rows %d; columns %d;\n%sicanon %secho %sisig %sicrnl %sopost %sonlcr %sixon\n",
            w.ws_row, w.ws_col, t.c_lflag & ICANON ? "" : "-", t.c_lflag & ECHO ? "" : "-", t.c_lflag & ISIG ? "" : "-",
            t.c_iflag & ICRNL ? "" : "-", t.c_oflag & OPOST ? "" : "-", t.c_oflag & ONLCR ? "" : "-",
            t.c_iflag & IXON ? "" : "-");
        return 0;
    }
    if (!strcmp(argv[1], "size")) {
        printf("%d %d\n", w.ws_row, w.ws_col);
        return 0;
    }
    if (!strcmp(argv[1], "-g")) {
        printf("%x:%x:%x:%x", t.c_iflag, t.c_oflag, t.c_cflag, t.c_lflag);
        for (int i = 0; i < NCCS; i++) printf(":%x", t.c_cc[i]);
        putchar('\n');
        return 0;
    }
    static const struct {
        const char *n;
        int w;
        unsigned f;
    } F[] = { { "echo", 3, ECHO }, { "icanon", 3, ICANON }, { "isig", 3, ISIG }, { "iexten", 3, IEXTEN },
        { "echoe", 3, ECHOE }, { "echok", 3, ECHOK }, { "echonl", 3, ECHONL }, { "icrnl", 0, ICRNL },
        { "ixon", 0, IXON }, { "ixoff", 0, IXOFF }, { "inlcr", 0, INLCR }, { "igncr", 0, IGNCR },
        { "istrip", 0, ISTRIP }, { "brkint", 0, BRKINT }, { "opost", 1, OPOST }, { "onlcr", 1, ONLCR } };
    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        int off = *a == '-';
        if (strchr(a, ':')) {
            unsigned v[4 + NCCS];
            int n = 0;
            for (char *p = a; n < 4 + NCCS && *p; n++) {
                v[n] = strtoul(p, &p, 16);
                if (*p == ':') p++;
            }
            if (n >= 4) {
                t.c_iflag = v[0];
                t.c_oflag = v[1];
                t.c_cflag = v[2];
                t.c_lflag = v[3];
                for (int k = 4; k < n; k++) t.c_cc[k - 4] = v[k];
            }
            continue;
        }
        if (!strcmp(a, "raw") || !strcmp(a, "-cooked")) {
            cfmakeraw(&t);
            continue;
        }
        if (!strcmp(a, "sane") || !strcmp(a, "cooked") || !strcmp(a, "-raw")) {
            t.c_iflag |= ICRNL | BRKINT | IXON;
            t.c_oflag |= OPOST | ONLCR;
            t.c_lflag |= ICANON | ECHO | ECHOE | ECHOK | ISIG | IEXTEN;
            continue;
        }
        if ((!strcmp(a, "rows") || !strcmp(a, "cols") || !strcmp(a, "columns")) && i + 1 < argc) {
            if (*a == 'r') w.ws_row = atoi(argv[++i]);
            else w.ws_col = atoi(argv[++i]);
            ioctl(0, TIOCSWINSZ, &w);
            continue;
        }
        if (!strcmp(a, "min") && i + 1 < argc) {
            t.c_cc[VMIN] = atoi(argv[++i]);
            continue;
        }
        if (!strcmp(a, "time") && i + 1 < argc) {
            t.c_cc[VTIME] = atoi(argv[++i]);
            continue;
        }
        int k = 0;
        for (; k < LEN(F); k++)
            if (!strcmp(a + off, F[k].n)) {
                tcflag_t *p = F[k].w == 3 ? &t.c_lflag : F[k].w == 1 ? &t.c_oflag : &t.c_iflag;
                if (off) *p &= ~F[k].f;
                else *p |= F[k].f;
                break;
            }
        if (k == LEN(F) && !isdigit((u8)*a)) return warnx("%s: unknown setting", a);
    }
    return tcsetattr(0, TCSADRAIN, &t) ? warn("cannot change the terminal") : 0;
}

int chroot_main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (chroot(argv[1]) || chdir("/")) return warn("%s", argv[1]);
    static char *sh[] = { "/bin/sh", NULL };
    char **v = argc > 2 ? argv + 2 : sh;
    execvp(v[0], v);
    warn("%s", v[0]);
    return 127;
}

int nproc_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("%ld\n", sysconf(_SC_NPROCESSORS_ONLN));
    return 0;
}

static u64 mulmod(u64 a, u64 b, u64 m) { return (unsigned __int128)a * b % m; }

static u64 powmod(u64 a, u64 e, u64 m) {
    u64 r = 1;
    for (a %= m; e; e >>= 1, a = mulmod(a, a, m))
        if (e & 1) r = mulmod(r, a, m);
    return r;
}

static int is_prime(u64 n) {
    if (n < 2 || n % 2 == 0) return n == 2;
    u64 d = n - 1;
    int s = 0;
    while (d % 2 == 0) {
        d /= 2;
        s++;
    }
    static const u8 B[] = { 2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37 };
    for (int i = 0; i < LEN(B); i++) {
        if (n == B[i]) return 1;
        u64 x = powmod(B[i], d, n);
        if (x == 1 || x == n - 1) continue;
        int k = 1;
        for (; k < s; k++) {
            x = mulmod(x, x, n);
            if (x == n - 1) break;
        }
        if (k >= s) return 0;
    }
    return 1;
}

static u64 gcd64(u64 a, u64 b) {
    while (b) {
        u64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

static int cmp64(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}

static void factorize(u64 n, u64 *f, int *k) {
    if (n < 2) return;
    if (is_prime(n)) {
        f[(*k)++] = n;
        return;
    }
    for (u64 c = 1;; c++) {
        u64 x = 2, y = 2, d = 1;
        while (d == 1) {
            x = (mulmod(x, x, n) + c) % n;
            y = (mulmod(y, y, n) + c) % n;
            y = (mulmod(y, y, n) + c) % n;
            d = gcd64(x > y ? x - y : y - x, n);
        }
        if (d != n) {
            factorize(d, f, k);
            factorize(n / d, f, k);
            return;
        }
    }
}

int factor_main(int argc, char **argv) {
    int r = 0;
    for (int i = 1; i < argc; i++) {
        char *e;
        errno = 0;
        u64 n = strtoull(argv[i], &e, 10), f[64];
        if (*e || e == argv[i] || errno) {
            r = warnx("%s: not a number up to 18446744073709551615", argv[i]);
            continue;
        }
        int k = 0;
        printf("%llu:", (unsigned long long)n);
        for (u64 d = 2; d < 1000 && d * d <= n; d += d == 2 ? 1 : 2)
            while (n % d == 0) {
                f[k++] = d;
                n /= d;
            }
        factorize(n, f, &k);
        qsort(f, k, sizeof(*f), cmp64);
        for (int j = 0; j < k; j++) printf(" %llu", (unsigned long long)f[j]);
        putchar('\n');
    }
    return argc < 2 ? usage() : r;
}

int calc_main(int argc, char **argv) {
    struct calc c = { 0 };
    char b[1024], o[64];
    if (argc > 1) {
        *b = 0;
        for (int i = 1; i < argc; i++) snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s ", argv[i]);
        double v = calc_eval(&c, b);
        if (c.error) return warnx("%s", c.error);
        puts(calc_format(v, o, sizeof(o)));
        return 0;
    }
    int t = isatty(0);
    if (t) puts("Type an expression, for example 2 * (3 + 4) or sqrt(2) ^ 3. 'ans' is the last result, Ctrl-D leaves.");
    for (;;) {
        if (t) {
            printf("> ");
            fflush(stdout);
        }
        if (!fgets(b, sizeof(b), stdin)) break;
        b[strcspn(b, "\n")] = 0;
        if (!*b) continue;
        if (!strcmp(b, "quit") || !strcmp(b, "exit")) break;
        double v = calc_eval(&c, b);
        if (c.error) printf("  %s\n", c.error);
        else printf("%s%s\n", t ? "= " : "", calc_format(v, o, sizeof(o)));
    }
    return 0;
}

// expr: every operator is its own argument
static char **xv;
static int xc, xi;

struct xval {
    int num;
    long long n;
    char *s;
};

static struct xval xs(const char *s) {
    struct xval v = { 0 };
    char *e;
    v.s = xstrdup(s);
    v.n = strtoll(s, &e, 10);
    v.num = *s && !*e;
    return v;
}

static struct xval xn(long long n) {
    char b[32];
    sprintf(b, "%lld", n);
    struct xval v = { 1, n, xstrdup(b) };
    return v;
}

static struct xval xmatch(const char *s, const char *re) {
    regex_t r;
    regmatch_t m[2];
    char *p = xmalloc(strlen(re) + 2);
    sprintf(p, "^%s", re);
    if (regcomp(&r, p, 0)) die("%s: bad regular expression", re);
    if (regexec(&r, s, 2, m, 0)) return r.re_nsub ? xs("") : xn(0);
    if (r.re_nsub) {
        char *o = xmalloc(m[1].rm_eo - m[1].rm_so + 1);
        sprintf(o, "%.*s", (int)(m[1].rm_eo - m[1].rm_so), s + m[1].rm_so);
        return xs(o);
    }
    int n = 0;
    for (int i = 0; i < m[0].rm_eo; i++) n += (s[i] & 0xC0) != 0x80;
    return xn(n);
}

static struct xval xe(int p) {
    static const char *const O[] = { "|", "&", "=", "==", "!=", "<", "<=", ">", ">=", "+", "-", "*", "/", "%", ":" };
    static const int P[] = { 1, 2, 3, 3, 3, 3, 3, 3, 3, 4, 4, 5, 5, 5, 6 };
    if (xi >= xc) die("syntax error");
    struct xval a;
    char *w = xv[xi++];
    if (!strcmp(w, "(")) {
        a = xe(0);
        if (xi >= xc || strcmp(xv[xi++], ")")) die("syntax error");
    } else if (!strcmp(w, "match") && xi + 1 < xc) {
        char *s = xv[xi++];
        a = xmatch(s, xv[xi++]);
    } else if (!strcmp(w, "length") && xi < xc) a = xn(strlen(xv[xi++]));
    else if (!strcmp(w, "index") && xi + 1 < xc) {
        char *s = xv[xi++];
        a = xn(strcspn(s, xv[xi]) == strlen(s) ? 0 : (long long)strcspn(s, xv[xi]) + 1);
        xi++;
    } else if (!strcmp(w, "substr") && xi + 2 < xc) {
        char *s = xv[xi];
        long st = atol(xv[xi + 1]), l = atol(xv[xi + 2]), L = strlen(s);
        xi += 3;
        if (st < 1 || l < 1 || st > L) a = xs("");
        else {
            char *o = xmalloc(l + 1);
            snprintf(o, l + 1, "%s", s + st - 1);
            a = xs(o);
        }
    } else if (!strcmp(w, "+") && xi < xc) a = xs(xv[xi++]);
    else a = xs(w);
    while (xi < xc) {
        int k = 0;
        for (; k < LEN(O); k++)
            if (!strcmp(xv[xi], O[k])) break;
        if (k == LEN(O) || P[k] <= p) break;
        xi++;
        struct xval b = xe(P[k]);
        if (k == 0) {
            a = *a.s && !(a.num && !a.n) ? a : b;
            if (!*a.s) a = xn(0);
        } else if (k == 1) {
            if (!*a.s || (a.num && !a.n) || !*b.s || (b.num && !b.n)) a = xn(0);
        } else if (k < 9) {
            long long c = a.num && b.num ? (a.n < b.n ? -1 : a.n > b.n) : strcmp(a.s, b.s);
            a = xn(k < 4 ? !c : k == 4 ? c != 0 : k == 5 ? c < 0 : k == 6 ? c <= 0 : k == 7 ? c > 0 : c >= 0);
        } else if (k == 14) a = xmatch(a.s, b.s);
        else {
            if (!a.num || !b.num) die("not a number");
            if ((k == 12 || k == 13) && !b.n) die("division by zero");
            a = xn(k == 9 ? a.n + b.n : k == 10 ? a.n - b.n : k == 11 ? a.n * b.n : k == 12 ? a.n / b.n : a.n % b.n);
        }
    }
    return a;
}

int expr_main(int argc, char **argv) {
    die_status = 2;
    if (argc < 2) return usage();
    xv = argv + 1;
    xc = argc - 1;
    struct xval v = xe(0);
    if (xi < xc) {
        warnx("syntax error");
        return 2;
    }
    puts(v.s);
    return !*v.s || (v.num && !v.n);
}

// ---- network ------------------------------------------------------------------------------------
static const char *ips(u32 a) {
    static char b[4][16];
    static int k;
    k = (k + 1) & 3;
    struct in_addr i = { a };
    snprintf(b[k], 16, "%s", inet_ntoa(i));
    return b[k];
}

int ip_main(int argc, char **argv) {
    const char *w = argc > 1 ? argv[1] : "addr";
    struct vx_netif n[16];
    int c = vx_netcfg(VX_NET_LIST, n, 16);
    char a[16], b[16];
    if (*w == '-') w = "addr";
    if (*w == 'r') {
        for (int i = 0; i < c; i++)
            if (n[i].up && n[i].ip) {
                if (n[i].gateway) printf("default via %s dev %s\n", ips(n[i].gateway), n[i].name);
                printf("%s/%d dev %s src %s\n", ips(n[i].ip & n[i].mask), __builtin_popcount(n[i].mask), n[i].name,
                    ips(n[i].ip));
            }
        return 0;
    }
    for (int i = 0; i < c; i++) {
        printf("%d: %s: <%s%s%s> mtu %u%s%s\n", i + 1, n[i].name, n[i].loopback ? "LOOPBACK," : "",
            n[i].up ? "UP" : "DOWN", n[i].link ? ",LINK" : "", n[i].mtu, *n[i].driver ? "  driver " : "", n[i].driver);
        if (!n[i].loopback)
            printf("    link %02x:%02x:%02x:%02x:%02x:%02x\n", n[i].mac[0], n[i].mac[1], n[i].mac[2], n[i].mac[3],
                n[i].mac[4], n[i].mac[5]);
        if (*w == 'l') continue;
        if (n[i].ip)
            printf("    inet %s/%d%s\n", ips(n[i].ip), __builtin_popcount(n[i].mask), n[i].dhcp ? "  (automatic)" : "");
        if (n[i].rx || n[i].tx) printf("    received %sB, sent %sB\n", human(n[i].rx, a), human(n[i].tx, b));
    }
    return 0;
}

int ss_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    struct vx_conn *c = xmalloc(512 * sizeof(*c));
    int n = vx_netcfg(VX_NET_CONNS, c, 512);
    static const char *const S[] = { "CLOSED", "LISTEN", "SYN-SENT", "SYN-RECV", "ESTABLISHED", "FIN-WAIT-1",
        "FIN-WAIT-2", "CLOSE-WAIT", "CLOSING", "LAST-ACK", "TIME-WAIT" };
    printf("%-5s %-12s %-22s %s\n", "PROTO", "STATE", "LOCAL", "REMOTE");
    for (int i = 0; i < n; i++) {
        char l[32], r[32];
        snprintf(l, 32, "%s:%u", c[i].laddr ? ips(c[i].laddr) : "*", c[i].lport);
        if (c[i].rport) snprintf(r, 32, "%s:%u", ips(c[i].raddr), c[i].rport);
        else strcpy(r, "*");
        printf("%-5s %-12s %-22s %s\n", c[i].proto == 6 ? "tcp" : "udp",
            c[i].proto == 6 && c[i].state < LEN(S) ? S[c[i].state] : "-", l, r);
    }
    return 0;
}

static int resolve(const char *h, u32 *a) {
    struct addrinfo hi = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *r;
    int e = getaddrinfo(h, NULL, &hi, &r);
    if (e) {
        warnx("%s: %s", h, gai_strerror(e));
        return -1;
    }
    *a = ((struct sockaddr_in *)r->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(r);
    return 0;
}

static volatile sig_atomic_t intr;

static void on_int(int s) {
    (void)s;
    intr = 1;
}

int ping_main(int argc, char **argv) {
    int o, n = -1, t = 1000;
    double iv = 1;
    while ((o = getopt(argc, argv, "c:W:i:q")) != -1)
        if (o == 'c') n = atoi(optarg);
        else if (o == 'W') t = atof(optarg) * 1000;
        else if (o == 'i') iv = atof(optarg);
        else if (o == '?') return usage();
    if (optind == argc) return usage();
    u32 a;
    if (resolve(argv[optind], &a)) return 2;
    printf("Asking %s (%s)\n", argv[optind], ips(a));
    struct sigaction sa = { .sa_handler = on_int };
    sigaction(SIGINT, &sa, NULL);
    int s = 0, g = 0;
    double mn = 1e9, mx = 0, sum = 0;
    while (n < 0 || s < n) {
        if (s) {
            double w = iv * 1e6;
            while (w > 0 && !intr) {
                usleep(MIN(w, 100000));
                w -= 100000;
            }
        }
        if (intr) break;
        long us = vx_netcfg(VX_NET_PING, (void *)(uintptr_t)a, t);
        s++;
        if (us >= 0) {
            double m = us / 1000.0;
            g++;
            mn = MIN(mn, m);
            mx = MAX(mx, m);
            sum += m;
            printf("answer from %s: number %d, %.2f ms\n", ips(a), s, m);
        } else printf("number %d: %s\n", s, errno == ETIMEDOUT || errno == EAGAIN ? "no answer" : strerror(errno));
        fflush(stdout);
    }
    printf("\n%d sent, %d answered, %d%% lost", s, g, s ? (s - g) * 100 / s : 0);
    if (g) printf(", shortest %.2f, average %.2f, longest %.2f ms", mn, sum / g, mx);
    putchar('\n');
    return !g;
}

int nslookup_main(int argc, char **argv) {
    if (argc < 2) return usage();
    int r = 0;
    for (int i = 1; i < argc; i++) {
        struct addrinfo h = { .ai_socktype = SOCK_STREAM }, *a;
        int e = getaddrinfo(argv[i], NULL, &h, &a);
        if (e) {
            r = warnx("%s: %s", argv[i], gai_strerror(e));
            continue;
        }
        for (struct addrinfo *x = a; x; x = x->ai_next) {
            char b[64];
            if (!getnameinfo(x->ai_addr, x->ai_addrlen, b, sizeof(b), NULL, 0, NI_NUMERICHOST))
                printf("%s has the address %s\n", argv[i], b);
        }
        freeaddrinfo(a);
    }
    return r;
}

static struct {
    double t0, last;
    int quiet;
} dl;

static int dl_show(void *arg, long long got, long long total) {
    (void)arg;
    double t = now();
    if (dl.quiet || (t - dl.last < 0.1 && got != total)) return 0;
    dl.last = t;
    char a[16], b[16], c[16];
    double r = got / MAX(t - dl.t0, 0.001);
    if (total > 0) {
        int w = 30, k = got * w / total;
        fprintf(stderr, "\r\033[K%3lld%% ", got * 100 / total);
        for (int i = 0; i < w; i++) fputs(i < k ? "█" : "░", stderr);
        fprintf(stderr, " %sB of %sB  %sB/s", human(got, a), human(total, b), human(r, c));
    } else fprintf(stderr, "\r\033[K%sB  %sB/s", human(got, a), human(r, c));
    return 0;
}

int wget_main(int argc, char **argv) {
    int curl = !strcmp(prog, "curl"), o, q = 0, head = 0, fail = 0, inc = 0, rem = 0, cont = 0, loc = !curl, sil = 0,
        showerr = 0;
    const char *out = NULL, *method = NULL, *data = NULL, *agent = curl ? "curl/8.0" : "Wget/1.24", *wout = NULL,
               *dir = NULL;
    char hd[8192] = "";
    int to = 30;
    static const struct option W[] = { { "output-document", 1, 0, 'O' }, { "quiet", 0, 0, 'q' },
        { "continue", 0, 0, 'c' }, { "header", 1, 0, 'H' }, { "user-agent", 1, 0, 'U' }, { "timeout", 1, 0, 'T' },
        { "directory-prefix", 1, 0, 'P' }, { "post-data", 1, 0, 'd' }, { "no-check-certificate", 0, 0, 'K' },
        { "no-verbose", 0, 0, 'q' }, { "tries", 1, 0, 't' }, { 0 } },
                               C[] = { { "output", 1, 0, 'o' }, { "remote-name", 0, 0, 'O' }, { "silent", 0, 0, 's' },
                                   { "show-error", 0, 0, 'S' }, { "location", 0, 0, 'L' }, { "fail", 0, 0, 'f' },
                                   { "head", 0, 0, 'I' }, { "include", 0, 0, 'i' }, { "request", 1, 0, 'X' },
                                   { "header", 1, 0, 'H' }, { "data", 1, 0, 'd' }, { "data-raw", 1, 0, 'd' },
                                   { "user-agent", 1, 0, 'A' }, { "write-out", 1, 0, 'w' }, { "max-time", 1, 0, 'm' },
                                   { "connect-timeout", 1, 0, 'm' }, { "retry", 1, 0, 't' }, { "proto", 1, 0, 't' },
                                   { "tlsv1.2", 0, 0, 1 }, { "compressed", 0, 0, 1 }, { "progress-bar", 0, 0, '#' },
                                   { 0 } };
    while (
        (o = getopt_long(argc, argv, curl ? "o:OsSLfIiX:H:d:A:w:m:k#v" : "O:qcU:T:P:Sit:", curl ? C : W, NULL)) != -1) {
        if (curl) switch (o) {
            case 'o': out = optarg; break;
            case 'O': rem = 1; break;
            case 's': sil = 1; break;
            case 'S': showerr = 1; break;
            case 'L': loc = 1; break;
            case 'f': fail = 1; break;
            case 'I': head = 1; break;
            case 'i': inc = 1; break;
            case 'X': method = optarg; break;
            case 'H': snprintf(hd + strlen(hd), sizeof(hd) - strlen(hd), "%s\r\n", optarg); break;
            case 'd': data = optarg; break;
            case 'A': agent = optarg; break;
            case 'w': wout = optarg; break;
            case 'm': to = atoi(optarg); break;
            case 'k': return warnx("certificates are always checked on VectraOS");
            case '?': return usage();
            }
        else switch (o) {
            case 'O': out = optarg; break;
            case 'q': q = 1; break;
            case 'c': cont = 1; break;
            case 'H': snprintf(hd + strlen(hd), sizeof(hd) - strlen(hd), "%s\r\n", optarg); break;
            case 'U': agent = optarg; break;
            case 'T': to = atoi(optarg); break;
            case 'P': dir = optarg; break;
            case 'd': data = optarg; break;
            case 'K': return warnx("certificates are always checked on VectraOS");
            case '?': return usage();
            }
    }
    if (optind == argc) return usage();
    int r = 0;
    for (int i = optind; i < argc; i++) {
        struct http_opts h = { .method = method ? method
                : head                          ? "HEAD"
                : data                          ? "POST"
                                                : NULL,
            .headers = *hd ? hd : NULL,
            .agent = agent,
            .body = data,
            .body_len = data ? strlen(data) : 0,
            .timeout = to,
            .redirects = loc ? 10 : -1,
            .insecure = 1,
            .progress = dl_show };
        char ct[8300];
        if (data && !strcasestr(hd, "content-type:")) {
            snprintf(ct, sizeof(ct), "%sContent-Type: application/x-www-form-urlencoded\r\n", hd);
            h.headers = ct;
        }
        struct http_result x;
        char name[PATH_MAX];
        const char *f = out;
        if (!curl || rem)
            if (!f) {
                char u[2048];
                snprintf(u, sizeof(u), "%s", argv[i]);
                u[strcspn(u, "?#")] = 0;
                const char *p = strstr(u, "://");
                p = p ? p + 3 : u;
                const char *b = strrchr(p, '/');
                snprintf(
                    name, sizeof(name), "%s%s%s", dir ? dir : "", dir ? "/" : "", b && b[1] ? b + 1 : "index.html");
                f = name;
            }
        int file = f && strcmp(f, "-");
        if (file) {
            h.save = f;
            struct stat s;
            if (cont && !stat(f, &s)) h.resume = s.st_size;
        }
        dl.t0 = now();
        dl.last = 0;
        dl.quiet = curl ? sil || !file || !isatty(2) : q || !isatty(2);
        if (!curl && !q) fprintf(stderr, "Getting %s\n", argv[i]);
        if (http_get(argv[i], &h, &x)) {
            if (!dl.quiet) fputc('\n', stderr);
            if (!sil || showerr) warnx("%s", x.error);
            http_free(&x);
            r = curl ? 7 : 4;
            continue;
        }
        if (!dl.quiet) fputc('\n', stderr);
        int bad = x.status >= 400;
        if (x.status == 416 && cont) bad = 0;
        if (bad && (!curl || fail)) {
            if (!sil || showerr) warnx("the server answered %d", x.status);
            r = curl ? 22 : 8;
            if (fail || !curl) {
                http_free(&x);
                continue;
            }
        }
        if (head || inc) { printf("HTTP/1.1 %d\n%s\n", x.status, x.headers); }
        if (!head && x.body && (!file || bad || (x.status >= 300 && x.len))) fwrite(x.body, 1, x.len, stdout);
        if (!curl && !q && file) {
            char b[16];
            fprintf(stderr, "Saved %sB to %s\n", human(x.len, b), f);
        }
        if (wout)
            for (const char *p = wout; *p; p++) {
                if (*p == '\\' && p[1] == 'n') {
                    putchar('\n');
                    p++;
                } else if (!strncmp(p, "%{http_code}", 12)) {
                    printf("%d", x.status);
                    p += 11;
                } else if (!strncmp(p, "%{url_effective}", 16)) {
                    printf("%s", x.url);
                    p += 15;
                } else if (!strncmp(p, "%{size_download}", 16)) {
                    printf("%zu", x.len);
                    p += 15;
                } else putchar(*p);
            }
        http_free(&x);
    }
    return r;
}

int nc_main(int argc, char **argv) {
    int o, l = 0, p = 0, z = 0, u = 0;
    while ((o = getopt(argc, argv, "lp:zvuw:n")) != -1)
        if (o == 'l') l = 1;
        else if (o == 'p') p = atoi(optarg);
        else if (o == 'z') z = 1;
        else if (o == 'u') u = 1;
        else if (o == '?') return usage();
    int s = socket(AF_INET, u ? SOCK_DGRAM : SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET };
    if (l) {
        if (!p && optind < argc) p = atoi(argv[optind]);
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, 4);
        a.sin_port = htons(p);
        if (bind(s, (void *)&a, sizeof(a))) return warn("port %d", p);
        if (!u) {
            listen(s, 1);
            int c = accept(s, NULL, NULL);
            if (c < 0) return warn("accept");
            s = c;
        }
    } else {
        if (argc - optind < 2) return usage();
        if (resolve(argv[optind], &a.sin_addr.s_addr)) return 1;
        a.sin_port = htons(atoi(argv[optind + 1]));
        if (connect(s, (void *)&a, sizeof(a))) return warn("%s port %s", argv[optind], argv[optind + 1]);
        if (z) {
            printf("%s port %s is open\n", argv[optind], argv[optind + 1]);
            return 0;
        }
    }
    struct pollfd f[2] = { { s, POLLIN, 0 }, { 0, POLLIN, 0 } };
    char b[16384];
    for (;;) {
        if (poll(f, 2, -1) < 0) return 1;
        if (f[0].revents) {
            ssize_t n = read(s, b, sizeof(b));
            if (n <= 0) return 0;
            write(1, b, n);
        }
        if (f[1].revents) {
            ssize_t n = read(0, b, sizeof(b));
            if (n <= 0) {
                shutdown(s, SHUT_WR);
                f[1].fd = -1;
            } else
                for (ssize_t w, d = 0; d < n; d += w)
                    if ((w = write(s, b + d, n - d)) < 0) return 1;
        }
    }
}
