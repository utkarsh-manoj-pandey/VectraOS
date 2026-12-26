// SPDX-License-Identifier: GPL-3.0-or-later
#include "box.h"
const char *prog = "box";
int failed, die_status = 1;

static int complain(int e, const char *f, va_list a) {
    fflush(stdout);
    fprintf(stderr, "%s: ", prog);
    vfprintf(stderr, f, a);
    if (e) fprintf(stderr, ": %s", strerror(e));
    fputc('\n', stderr);
    return failed = 1;
}

int warn(const char *f, ...) {
    int e = errno;
    va_list a;
    va_start(a, f);
    complain(e, f, a);
    va_end(a);
    return 1;
}

int warnx(const char *f, ...) {
    va_list a;
    va_start(a, f);
    complain(0, f, a);
    va_end(a);
    return 1;
}

void die(const char *f, ...) {
    va_list a;
    va_start(a, f);
    complain(0, f, a);
    va_end(a);
    exit(die_status);
}

static const struct command *find(const char *n) {
    for (int i = 0; i < ncommands; i++)
        if (!strcmp(commands[i].name, n)) return &commands[i];
    return NULL;
}

int usage(void) {
    const struct command *c = find(prog);
    fflush(stdout);
    fprintf(stderr, "usage: %s %s\n", prog, c ? c->usage : "");
    return 2;
}

void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

void *xmalloc(size_t n) { return xrealloc(NULL, n); }
char *xstrdup(const char *s) { return strcpy(xmalloc(strlen(s) + 1), s); }

char *joinpath(const char *a, const char *b) {
    size_t l = strlen(a);
    char *r = xmalloc(l + strlen(b) + 2);
    sprintf(r, "%s%s%s", a, l && a[l - 1] == '/' ? "" : "/", b);
    return r;
}

const char *basename_of(const char *p) {
    static char b[NAME_MAX + 1];
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    size_t s = n;
    while (s && p[s - 1] != '/') s--;
    if (n == 1 && *p == '/') s = 0;
    snprintf(b, sizeof(b), "%.*s", (int)(n - s), p + s);
    return b;
}

const char *human(unsigned long long n, char *b) {
    double v = n;
    int u = 0;
    while (v >= 1024 && u < 6) {
        v /= 1024;
        u++;
    }
    if (!u) sprintf(b, "%llu", n);
    else sprintf(b, v < 9.95 ? "%.1f%c" : "%.0f%c", v, "BKMGTPE"[u]);
    return b;
}

long long parse_size(const char *s) {
    char *e;
    double v = strtod(s, &e);
    if (e == s) return -1;
    const char *u = "bkmgtp";
    char c = tolower((u8)*e);
    const char *p = c ? strchr(u, c) : NULL;
    long long m = 1;
    if (c == 'b') {
        m = 512;
        e++;
    } else if (p) {
        for (int i = 0; i < p - u; i++) m *= 1024;
        e++;
        if (*e == 'i') e++;
        if (*e == 'B' || *e == 'b') e++;
    } else if (c == 'c' || c == 'w') {
        m = c == 'w' ? 2 : 1;
        e++;
    }
    return *e ? -1 : (long long)(v * m);
}

const char *mode_str(mode_t m, char *b) {
    b[0] = S_ISDIR(m) ? 'd'
        : S_ISLNK(m)  ? 'l'
        : S_ISCHR(m)  ? 'c'
        : S_ISBLK(m)  ? 'b'
        : S_ISFIFO(m) ? 'p'
        : S_ISSOCK(m) ? 's'
                      : '-';
    for (int i = 0; i < 9; i++) b[i + 1] = m & (256 >> i) ? "rwx"[i % 3] : '-';
    if (m & S_ISUID) b[3] = b[3] == 'x' ? 's' : 'S';
    if (m & S_ISGID) b[6] = b[6] == 'x' ? 's' : 'S';
    if (m & S_ISVTX) b[9] = b[9] == 'x' ? 't' : 'T';
    b[10] = 0;
    return b;
}

int ask(const char *f, ...) {
    va_list a;
    va_start(a, f);
    fflush(stdout);
    vfprintf(stderr, f, a);
    va_end(a);
    char l[64];
    return fgets(l, sizeof(l), stdin) && (*l == 'y' || *l == 'Y');
}

int copy_fd(int in, int out) {
    static char b[1 << 17];
    ssize_t n;
    while ((n = read(in, b, sizeof(b))) > 0 || (n < 0 && errno == EINTR))
        for (ssize_t o = 0; o < n;) {
            ssize_t w = write(out, b + o, n - o);
            if (w < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            o += w;
        }
    return n < 0 ? -1 : 0;
}

int term_width(void) {
    struct winsize w;
    const char *c = getenv("COLUMNS");
    for (int f = 1; f < 3; f++)
        if (!ioctl(f, TIOCGWINSZ, &w) && w.ws_col) return w.ws_col;
    return c && atoi(c) > 0 ? atoi(c) : 80;
}

int term_height(void) {
    struct winsize w;
    for (int f = 1; f < 3; f++)
        if (!ioctl(f, TIOCGWINSZ, &w) && w.ws_row) return w.ws_row;
    return 24;
}

static struct termios old_term;
static int raw_fd = -1;
static void term_restore(void) { term_raw(0); }

static void on_signal(int s) {
    term_raw(0);
    signal(s, SIG_DFL);
    raise(s);
}

void term_raw(int on) {
    static int registered;
    if (!on) {
        if (raw_fd >= 0) {
            tcsetattr(raw_fd, TCSAFLUSH, &old_term);
            fputs("\033[?25h\033[0m", stdout);
            fflush(stdout);
            if (raw_fd > 2) close(raw_fd);
            raw_fd = -1;
        }
        return;
    }
    int f = isatty(0) ? 0 : open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (f < 0) f = 0;
    if (tcgetattr(f, &old_term)) die("this command needs a terminal");
    struct termios t = old_term;
    cfmakeraw(&t);
    t.c_oflag |= OPOST | ONLCR;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    tcsetattr(f, TCSAFLUSH, &t);
    raw_fd = f;
    if (!registered) {
        registered = 1;
        atexit(term_restore);
        signal(SIGTERM, on_signal);
        signal(SIGINT, on_signal);
        signal(SIGHUP, on_signal);
    }
}

static int key_byte(int ms) {
    struct pollfd p = { raw_fd, POLLIN, 0 };
    unsigned char c;
    int r = poll(&p, 1, ms);
    if (r <= 0) return -1;
    return read(raw_fd, &c, 1) == 1 ? c : K_EOF;
}

int read_key(int ms) {
    int c = key_byte(ms);
    if (c != 27) return c;
    int a = key_byte(30);
    if (a != '[' && a != 'O') return 27;
    int k = key_byte(30), n = 0;
    while (k >= '0' && k <= '9') {
        n = n * 10 + k - '0';
        k = key_byte(30);
    }
    while (k == ';' || (k >= '0' && k <= '9')) k = key_byte(30);
    switch (k) {
    case 'A': return K_UP;
    case 'B': return K_DOWN;
    case 'C': return K_RIGHT;
    case 'D': return K_LEFT;
    case 'H': return K_HOME;
    case 'F': return K_END;
    case '~':
        return n == 1 || n == 7 ? K_HOME
            : n == 4 || n == 8  ? K_END
            : n == 5            ? K_PGUP
            : n == 6            ? K_PGDN
            : n == 3            ? K_DEL
                                : 27;
    }
    return 27;
}

char *user_name(uid_t u) {
    static struct {
        uid_t u;
        char n[33];
    } c[32];
    static int n;
    for (int i = 0; i < n; i++)
        if (c[i].u == u) return c[i].n;
    struct passwd *p = getpwuid(u);
    int i = n < 32 ? n++ : 31;
    c[i].u = u;
    if (p) snprintf(c[i].n, 33, "%s", p->pw_name);
    else snprintf(c[i].n, 33, "%u", u);
    return c[i].n;
}

char *group_name(gid_t g) {
    static struct {
        gid_t g;
        char n[33];
    } c[32];
    static int n;
    for (int i = 0; i < n; i++)
        if (c[i].g == g) return c[i].n;
    struct group *p = getgrgid(g);
    int i = n < 32 ? n++ : 31;
    c[i].g = g;
    if (p) snprintf(c[i].n, 33, "%s", p->gr_name);
    else snprintf(c[i].n, 33, "%u", g);
    return c[i].n;
}

FILE *open_in(const char *n) {
    if (!strcmp(n, "-")) return stdin;
    struct stat s;
    FILE *f = fopen(n, "r");
    if (!f) {
        warn("%s", n);
        return NULL;
    }
    if (!fstat(fileno(f), &s) && S_ISDIR(s.st_mode)) {
        errno = EISDIR;
        warn("%s", n);
        fclose(f);
        return NULL;
    }
    return f;
}

int each_file(int c, char **v, int (*fn)(FILE *, const char *)) {
    int r = 0;
    if (c <= 0) return fn(stdin, "-");
    for (int i = 0; i < c; i++) {
        FILE *f = open_in(v[i]);
        if (!f) {
            r = 1;
            continue;
        }
        r |= fn(f, v[i]);
        if (ferror(f)) r = warn("%s", v[i]);
        if (f != stdin) fclose(f);
    }
    return r;
}

// echo, printf, test, ... are part of the shell; the programs of the same name just ask it.
int run_shell_builtin(int argc, char **argv) {
    char **a = xmalloc((argc + 5) * sizeof(*a)), s[64];
    snprintf(s, sizeof(s), "%s \"$@\"", prog);
    a[0] = "sh";
    a[1] = "-c";
    a[2] = s;
    a[3] = (char *)prog;
    for (int i = 1; i <= argc; i++) a[3 + i] = argv[i];
    execv("/bin/sh", a);
    execvp("sh", a);
    return warn("sh");
}

static int list_all(void) {
    printf("VectraOS command line tools %s. Every command explains itself with --help.\n\n", VECTRA_VERSION);
    int col = 0, w = term_width();
    for (int i = 0; i < ncommands; i++) {
        if (col + 14 > w) {
            putchar('\n');
            col = 0;
        }
        col += printf("%-14s", commands[i].name);
    }
    putchar('\n');
    return 0;
}

int main(int argc, char **argv) {
    const char *n = strrchr(argv[0], '/');
    n = n ? n + 1 : argv[0];
    if (*n == '-') n++;
    if (!strcmp(n, "box")) {
        if (argc < 2 || !strcmp(argv[1], "--help")) return list_all();
        if (!strcmp(argv[1], "--list")) {
            for (int i = 0; i < ncommands; i++) puts(commands[i].name);
            return 0;
        }
        argv++;
        argc--;
        n = argv[0];
    }
    const struct command *c = find(n);
    if (!c) {
        fprintf(stderr, "box: there is no command '%s'\n", n);
        return 127;
    }
    prog = c->name;
    if (argc == 2 && !strcmp(argv[1], "--help") && c->help) {
        printf("%s\n\nusage: %s %s\n", c->help, c->name, c->usage);
        return 0;
    }
    // tar reports errors with 2
    signal(SIGPIPE, SIG_DFL);
    setlocale(LC_CTYPE, "");
    int r = c->main(argc, argv);
    if (r == 1 && !strcmp(n, "tar")) r = 2;
    if (fflush(stdout) || ferror(stdout)) {
        if (errno != EPIPE) warn("cannot write");
        if (!r) r = 1;
    }
    return r;
}
