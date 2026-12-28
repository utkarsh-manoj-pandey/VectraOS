// SPDX-License-Identifier: GPL-3.0-or-later
// Commands that work on text.
#include "box.h"

struct line {
    char *s;
    size_t n;
};

static ssize_t get(FILE *f, char **b, size_t *cap, int z) { return getdelim(b, cap, z ? 0 : '\n', f); }

static struct line *slurp_lines(FILE *f, int *count, int z) {
    struct line *l = xmalloc(sizeof(*l));
    int n = 0, cap = 0;
    char *b = NULL;
    size_t c = 0;
    ssize_t r;
    while ((r = get(f, &b, &c, z)) > 0) {
        if (n == cap) l = xrealloc(l, (cap = cap * 2 + 256) * sizeof(*l));
        if (b[r - 1] == (z ? 0 : '\n')) r--;
        l[n].s = xmalloc(r + 1);
        memcpy(l[n].s, b, r);
        l[n].s[r] = 0;
        l[n++].n = r;
    }
    free(b);
    *count = n;
    return l;
}

// ---- cat and friends ----------------------------------------------------------------------------
static struct {
    int n, b, s, e, t, v;
    long no;
    int blank, mid;
} ca;

static int cat_one(FILE *f, const char *name) {
    if (!(ca.n | ca.b | ca.s | ca.e | ca.t | ca.v)) {
        fflush(stdout);
        return copy_fd(fileno(f), 1) ? (errno == EPIPE ? 1 : warn("%s", name)) : 0;
    }
    int c;
    while ((c = getc(f)) != EOF) {
        if (!ca.mid) {
            if (c == '\n' && ca.s && ca.blank) continue;
            if (ca.b ? c != '\n' : ca.n) printf("%6ld\t", ++ca.no);
            ca.blank = c == '\n';
            ca.mid = 1;
        }
        if (c == '\n') {
            if (ca.e) putchar('$');
            putchar(c);
            ca.mid = 0;
        } else if (c == '\t') fputs(ca.t ? "^I" : "\t", stdout);
        else if (ca.v && c >= 128) {
            printf("M-");
            c -= 128;
            if (c < 32) printf("^%c", c + 64);
            else if (c == 127) printf("^?");
            else putchar(c);
        } else if (ca.v && c < 32) printf("^%c", c + 64);
        else if (ca.v && c == 127) printf("^?");
        else putchar(c);
    }
    return 0;
}

int cat_main(int argc, char **argv) {
    int o;
    while ((o = getopt(argc, argv, "nbsevtAETu")) != -1) switch (o) {
        case 'n': ca.n = 1; break;
        case 'b': ca.b = 1; break;
        case 's': ca.s = 1; break;
        case 'e': ca.e = ca.v = 1; break;
        case 'E': ca.e = 1; break;
        case 't': ca.t = ca.v = 1; break;
        case 'T': ca.t = 1; break;
        case 'v': ca.v = 1; break;
        case 'A': ca.v = ca.e = ca.t = 1; break;
        case 'u': break;
        default: return usage();
        }
    return each_file(argc - optind, argv + optind, cat_one);
}

static int tac_one(FILE *f, const char *name) {
    (void)name;
    char *b = NULL;
    size_t n = 0, cap = 0, k;
    do {
        if (cap - n < 65536) b = xrealloc(b, cap = cap * 2 + 65536);
        k = fread(b + n, 1, cap - n, f);
        n += k;
    } while (k);
    size_t e = n;
    while (e) {
        size_t s = e - 1;
        while (s && b[s - 1] != '\n') s--;
        fwrite(b + s, 1, e - s, stdout);
        e = s;
    }
    free(b);
    return 0;
}

int tac_main(int argc, char **argv) { return each_file(argc - 1, argv + 1, tac_one); }

static int rev_one(FILE *f, const char *name) {
    (void)name;
    char *b = NULL;
    size_t c = 0;
    ssize_t n;
    while ((n = get(f, &b, &c, 0)) > 0) {
        int nl = b[n - 1] == '\n';
        n -= nl;
        for (ssize_t e = n; e > 0;) {
            ssize_t s = e - 1;
            while (s > 0 && (b[s] & 0xC0) == 0x80) s--;
            fwrite(b + s, 1, e - s, stdout);
            e = s;
        }
        if (nl) putchar('\n');
    }
    free(b);
    return 0;
}

int rev_main(int argc, char **argv) { return each_file(argc - 1, argv + 1, rev_one); }

static struct {
    long long n;
    int bytes, from, f, q, v, F;
} ht;

static int hidx;

static void ht_title(const char *n, int many) {
    if ((many || ht.v) && !ht.q) printf("%s==> %s <==\n", hidx ? "\n" : "", strcmp(n, "-") ? n : "standard input");
    hidx++;
}

static int ht_opts(int argc, char **argv) {
    static const struct option L[] = { { "lines", 1, 0, 'n' }, { "bytes", 1, 0, 'c' }, { "follow", 2, 0, 'f' },
        { "quiet", 0, 0, 'q' }, { 0 } };
    int o;
    ht.n = 10;
    if (argc > 1 && ((argv[1][0] == '-' && isdigit((u8)argv[1][1])) || (argv[1][0] == '+' && *prog == 't'))) {
        char *a = argv[1];
        ht.from = *a == '+';
        ht.n = strtoll(a + 1, &a, 10);
        if (*a == 'f') ht.f = 1;
        memmove(argv + 1, argv + 2, (argc - 1) * sizeof(char *));
        argc--;
    }
    while ((o = getopt_long(argc, argv, "n:c:fFqv", L, NULL)) != -1) switch (o) {
        case 'c': ht.bytes = 1; /* fall through */
        case 'n':
            ht.from = *optarg == '+';
            ht.n = parse_size(optarg + (*optarg == '+' || (*optarg == '-' && *prog == 't')));
            if (*optarg == '-' && *prog == 'h') ht.n = -parse_size(optarg + 1);
            break;
        case 'F':
        case 'f': ht.f = 1; break;
        case 'q': ht.q = 1; break;
        case 'v': ht.v = 1; break;
        default: usage(); exit(2);
        }
    return argc;
}

int head_main(int argc, char **argv) {
    argc = ht_opts(argc, argv);
    int c = argc - optind, r = 0;
    char *dash[] = { "-" }, **a = c ? argv + optind : dash;
    if (!c) c = 1;
    for (int i = 0; i < c; i++) {
        FILE *f = open_in(a[i]);
        if (!f) {
            r = 1;
            continue;
        }
        ht_title(a[i], c > 1);
        if (ht.bytes && ht.n >= 0) {
            int ch;
            for (long long k = 0; k < ht.n && (ch = getc(f)) != EOF; k++) putchar(ch);
        } else if (ht.n >= 0) {
            char *b = NULL;
            size_t cap = 0;
            ssize_t n;
            for (long long k = 0; k < ht.n && (n = get(f, &b, &cap, 0)) > 0; k++) fwrite(b, 1, n, stdout);
            free(b);
        } else if (ht.bytes) {
            size_t n = 0, cap = 0;
            char *b = NULL;
            int ch;
            while ((ch = getc(f)) != EOF) {
                if (n == cap) b = xrealloc(b, cap = cap * 2 + 4096);
                b[n++] = ch;
            }
            if ((long long)n > -ht.n) fwrite(b, 1, n + ht.n, stdout);
            free(b);
        } else {
            int n;
            struct line *l = slurp_lines(f, &n, 0);
            for (int k = 0; k < n + ht.n; k++) {
                fwrite(l[k].s, 1, l[k].n, stdout);
                putchar('\n');
            }
        }
        if (f != stdin) fclose(f);
    }
    return r;
}

int tail_main(int argc, char **argv) {
    argc = ht_opts(argc, argv);
    int c = argc - optind, r = 0;
    char *dash[] = { "-" }, **a = c ? argv + optind : dash;
    if (!c) c = 1;
    FILE *last = NULL;
    for (int i = 0; i < c; i++) {
        FILE *f = open_in(a[i]);
        if (!f) {
            r = 1;
            continue;
        }
        ht_title(a[i], c > 1);
        int ch;
        if (ht.from) {
            long long k = 1;
            if (ht.bytes)
                while (k < ht.n && getc(f) != EOF) k++;
            else
                while (k < ht.n && (ch = getc(f)) != EOF) k += ch == '\n';
            while ((ch = getc(f)) != EOF) putchar(ch);
        } else if (ht.bytes) {
            char *b = xmalloc(ht.n + 1);
            long long n = 0;
            while ((ch = getc(f)) != EOF) b[n++ % MAX(ht.n, 1)] = ch;
            long long k = MIN(n, ht.n);
            for (long long j = n - k; j < n; j++) putchar(b[j % ht.n]);
            free(b);
        } else {
            struct line *l = xmalloc((ht.n + 1) * sizeof(*l));
            memset(l, 0, (ht.n + 1) * sizeof(*l));
            long long n = 0;
            char *b = NULL;
            size_t cap = 0;
            ssize_t k;
            while (ht.n && (k = get(f, &b, &cap, 0)) > 0) {
                struct line *x = &l[n++ % ht.n];
                free(x->s);
                x->s = b;
                x->n = k;
                b = NULL;
                cap = 0;
            }
            for (long long j = MAX(n - ht.n, 0); j < n; j++) fwrite(l[j % ht.n].s, 1, l[j % ht.n].n, stdout);
            free(l);
        }
        if (i == c - 1) last = f;
        else if (f != stdin) fclose(f);
    }
    if (ht.f && last)
        for (;;) {
            int ch;
            fflush(stdout);
            clearerr(last);
            while ((ch = getc(last)) != EOF) putchar(ch);
            fflush(stdout);
            usleep(200000);
        }
    return r;
}

static struct {
    int l, w, c, m, L;
    long long tl, tw, tc, tm;
    int n, width;
} wo;

static void wc_print(long long l, long long w, long long m, long long c, const char *n) {
    int W = wo.width, k = 0;
    if (wo.l) k = printf("%*lld", W, l);
    if (wo.w) { k = printf(k ? " %*lld" : "%*lld", W, w); }
    if (wo.m) k = printf(k ? " %*lld" : "%*lld", W, m);
    if (wo.c) k = printf(k ? " %*lld" : "%*lld", W, c);
    if (wo.L) printf(k ? " %*lld" : "%*lld", W, wo.tm);
    if (strcmp(n, "-")) printf(" %s", n);
    putchar('\n');
}

static int wc_one(FILE *f, const char *name) {
    long long l = 0, w = 0, c = 0, m = 0, cur = 0;
    int in = 0;
    static u8 b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) {
        c += n;
        for (size_t i = 0; i < n; i++) {
            u8 x = b[i];
            if ((x & 0xC0) != 0x80) {
                m++;
                cur++;
            }
            if (x == '\n') {
                l++;
                wo.tm = MAX(wo.tm, cur - 1);
                cur = 0;
            }
            int s = x == ' ' || (x >= 9 && x <= 13);
            if (!s && !in) w++;
            in = !s;
        }
    }
    wo.tl += l;
    wo.tw += w;
    wo.tc += c;
    wo.n++;
    wc_print(l, w, m, c, name);
    return 0;
}

int wc_main(int argc, char **argv) {
    int o;
    static const struct option L[] = { { "lines", 0, 0, 'l' }, { "words", 0, 0, 'w' }, { "bytes", 0, 0, 'c' },
        { "chars", 0, 0, 'm' }, { 0 } };
    while ((o = getopt_long(argc, argv, "lwcmL", L, NULL)) != -1)
        if (o == 'l') wo.l = 1;
        else if (o == 'w') wo.w = 1;
        else if (o == 'c') wo.c = 1;
        else if (o == 'm') wo.m = 1;
        else if (o == 'L') wo.L = 1;
        else return usage();
    if (!(wo.l | wo.w | wo.c | wo.m | wo.L)) wo.l = wo.w = wo.c = 1;
    int k = wo.l + wo.w + wo.c + wo.m + wo.L;
    wo.width = k == 1 && argc - optind < 2 ? 1 : 7;
    if (argc - optind > 1 || (k > 1 && argc > optind)) {
        long long t = 0;
        int odd = 0;
        struct stat s;
        for (int i = optind; i < argc; i++) {
            if (stat(argv[i], &s)) continue;
            if (S_ISREG(s.st_mode)) t += s.st_size;
            else odd = 1;
        }
        wo.width = snprintf(NULL, 0, "%lld", t);
        if (odd) wo.width = MAX(wo.width, 7);
    }
    int r = each_file(argc - optind, argv + optind, wc_one);
    if (wo.n > 1) wc_print(wo.tl, wo.tw, wo.tm, wo.tc, "total");
    return r;
}

// ---- sort, uniq, comm, shuf ---------------------------------------------------------------------
struct key {
    int f1, c1, f2, c2, n, r, f, b, h, V, g, M, d, own;
};

static struct key keys[16], gk;
static int nkeys, so_t = -1, so_s, so_z, so_u;

static const char *field(const char *s, int f, int skipb) {
    while (--f > 0) {
        if (so_t >= 0) {
            s = strchrnul(s, so_t);
            if (*s) s++;
        } else {
            while (*s && isblank((u8)*s)) s++;
            while (*s && !isblank((u8)*s)) s++;
        }
    }
    if (skipb)
        while (*s && isblank((u8)*s)) s++;
    return s;
}

static const char *field_end(const char *s, int f) {
    if (so_t >= 0) {
        s = field(s, f, 0);
        return strchrnul(s, so_t);
    }
    while (f-- > 0) {
        while (*s && isblank((u8)*s)) s++;
        while (*s && !isblank((u8)*s)) s++;
    }
    return s;
}

int vercmp(const char *a, const char *b) {
    while (*a || *b) {
        if (isdigit((u8)*a) && isdigit((u8)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            int i = 0;
            while (isdigit((u8)a[i]) && isdigit((u8)b[i])) i++;
            if (isdigit((u8)a[i])) return 1;
            if (isdigit((u8)b[i])) return -1;
            int r = strncmp(a, b, i);
            if (r) return r;
            a += i;
            b += i;
        } else {
            if (*a != *b) return (u8)*a - (u8)*b;
            a++;
            b++;
        }
    }
    return 0;
}

static double hnum(const char *s) {
    char *e;
    double v = strtod(s, &e);
    const char *u = "KMGTPE", *p = *e ? strchr(u, toupper((u8)*e)) : NULL;
    if (p)
        for (int i = 0; i <= p - u; i++) v *= 1024;
    return v;
}

static int monthof(const char *s) {
    static const char *m = "JANFEBMARAPRMAYJUNJULAUGSEPOCTNOVDEC";
    while (isblank((u8)*s)) s++;
    for (int i = 0; i < 12; i++)
        if (!strncasecmp(s, m + i * 3, 3)) return i + 1;
    return 0;
}

static int keycmp(const struct key *k, const char *a, const char *b) {
    char x[2][512], *p[2];
    const char *s[2] = { a, b };
    int whole = !k->f1;
    for (int i = 0; i < 2; i++) {
        if (whole) {
            p[i] = (char *)s[i];
            while (k->b && isblank((u8)*p[i])) p[i]++;
            continue;
        }
        const char *st = field(s[i], k->f1, k->b), *e = s[i] + strlen(s[i]);
        int c = k->c1;
        while (--c > 0 && *st) st++;
        if (k->f2) {
            if (k->c2) {
                e = field(s[i], k->f2, k->b);
                for (int j = 0; j < k->c2 && *e; j++) e++;
            } else e = field_end(s[i], k->f2);
        }
        size_t n = e > st ? e - st : 0;
        p[i] = n < 512 ? x[i] : xmalloc(n + 1);
        memcpy(p[i], st, n);
        p[i][n] = 0;
    }
    int r;
    if (k->n || k->g) {
        double u = strtod(p[0], NULL), v = strtod(p[1], NULL);
        r = u < v ? -1 : u > v;
        if (k->n && !isfinite(u - v)) r = 0;
    } else if (k->h) {
        double u = hnum(p[0]), v = hnum(p[1]);
        r = u < v ? -1 : u > v;
    } else if (k->V) r = vercmp(p[0], p[1]);
    else if (k->M) r = monthof(p[0]) - monthof(p[1]);
    else if (k->d || k->f) {
        const char *u = p[0], *v = p[1];
        for (;;) {
            if (k->d) {
                while (*u && !isalnum((u8)*u) && !isblank((u8)*u)) u++;
                while (*v && !isalnum((u8)*v) && !isblank((u8)*v)) v++;
            }
            int c = k->f ? toupper((u8)*u) : (u8)*u, d = k->f ? toupper((u8)*v) : (u8)*v;
            r = c - d;
            if (r || !c) break;
            u++;
            v++;
        }
    } else r = strcmp(p[0], p[1]);
    if (!whole)
        for (int i = 0; i < 2; i++)
            if (p[i] != x[i]) free(p[i]);
    return k->r ? -r : r;
}

static int linecmp(const void *a, const void *b) {
    const struct line *x = a, *y = b;
    int r = 0;
    if (nkeys) {
        for (int i = 0; i < nkeys && !r; i++) r = keycmp(&keys[i], x->s, y->s);
    } else r = keycmp(&gk, x->s, y->s);
    return r;
}

static int fullcmp(const void *a, const void *b) {
    int r = linecmp(a, b);
    if (!r && !so_s && !so_u) {
        r = strcmp(((struct line *)a)->s, ((struct line *)b)->s);
        if (gk.r) r = -r;
    }
    return r;
}

static void merge_sort(struct line *a, int n, struct line *t) {
    if (n < 2) return;
    if (n < 12) {
        for (int i = 1; i < n; i++) {
            struct line x = a[i];
            int j = i;
            while (j && fullcmp(&a[j - 1], &x) > 0) {
                a[j] = a[j - 1];
                j--;
            }
            a[j] = x;
        }
        return;
    }
    int m = n / 2;
    merge_sort(a, m, t);
    merge_sort(a + m, n - m, t);
    if (fullcmp(&a[m - 1], &a[m]) <= 0) return;
    memcpy(t, a, m * sizeof(*a));
    int i = 0, j = m, k = 0;
    while (i < m && j < n) a[k++] = fullcmp(&t[i], &a[j]) <= 0 ? t[i++] : a[j++];
    while (i < m) a[k++] = t[i++];
}

static void key_flags(struct key *k, const char *s) {
    for (; *s; s++) {
        k->own = 1;
        switch (*s) {
        case 'n': k->n = 1; break;
        case 'r': k->r = 1; break;
        case 'f': k->f = 1; break;
        case 'b': k->b = 1; break;
        case 'h': k->h = 1; break;
        case 'V': k->V = 1; break;
        case 'g': k->g = 1; break;
        case 'M': k->M = 1; break;
        case 'd': k->d = 1; break;
        }
    }
}

int sort_main(int argc, char **argv) {
    int o, chk = 0;
    const char *out = NULL;
    static const struct option L[] = { { "numeric-sort", 0, 0, 'n' }, { "reverse", 0, 0, 'r' }, { "unique", 0, 0, 'u' },
        { "key", 1, 0, 'k' }, { "field-separator", 1, 0, 't' }, { "human-numeric-sort", 0, 0, 'h' },
        { "version-sort", 0, 0, 'V' }, { "output", 1, 0, 'o' }, { "stable", 0, 0, 's' },
        { "zero-terminated", 0, 0, 'z' }, { "parallel", 1, 0, 'S' }, { 0 } };
    while ((o = getopt_long(argc, argv, "nrufbhVgMdiszcCmk:t:o:T:S:", L, NULL)) != -1) switch (o) {
        case 'u': so_u = 1; break;
        case 's': so_s = 1; break;
        case 'z': so_z = 1; break;
        case 'c':
        case 'C': chk = o; break;
        case 'm':
        case 'i':
        case 'T':
        case 'S': break;
        case 't':
            so_t = optarg[0] == '\\' && optarg[1] == '0' ? 0
                : optarg[0] == '\\' && optarg[1] == 't'  ? '\t'
                                                         : (u8)*optarg;
            break;
        case 'o': out = optarg; break;
        case 'k': {
            if (nkeys == 16) return warnx("too many keys");
            struct key *k = &keys[nkeys++];
            char *p = optarg;
            k->f1 = strtol(p, &p, 10);
            if (*p == '.') k->c1 = strtol(p + 1, &p, 10);
            char fl[16] = "";
            int n = 0;
            while (isalpha((u8)*p) && n < 15) fl[n++] = *p++;
            if (*p == ',') {
                k->f2 = strtol(p + 1, &p, 10);
                if (*p == '.') k->c2 = strtol(p + 1, &p, 10);
                while (isalpha((u8)*p) && n < 15) fl[n++] = *p++;
            }
            fl[n] = 0;
            key_flags(k, fl);
            if (k->f1 < 1) return usage();
            break;
        }
        case '?': return usage();
        default: key_flags(&gk, (char[]){ o, 0 });
        }
    for (int i = 0; i < nkeys; i++)
        if (!keys[i].own) {
            struct key k = keys[i];
            keys[i] = gk;
            keys[i].f1 = k.f1;
            keys[i].c1 = k.c1;
            keys[i].f2 = k.f2;
            keys[i].c2 = k.c2;
        }
    struct line *a = NULL;
    int n = 0;
    char *dash[] = { "-" }, **f = argc > optind ? argv + optind : dash;
    int c = MAX(argc - optind, 1);
    for (int i = 0; i < c; i++) {
        FILE *h = open_in(f[i]);
        if (!h) return 2;
        int k;
        struct line *l = slurp_lines(h, &k, so_z);
        a = xrealloc(a, (n + k + 1) * sizeof(*a));
        memcpy(a + n, l, k * sizeof(*a));
        n += k;
        free(l);
        if (h != stdin) fclose(h);
    }
    if (chk) {
        for (int i = 1; i < n; i++)
            if (fullcmp(&a[i - 1], &a[i]) > 0 || (so_u && !linecmp(&a[i - 1], &a[i]))) {
                if (chk == 'c') fprintf(stderr, "sort: line %d is out of order: %s\n", i + 1, a[i].s);
                return 1;
            }
        return 0;
    }
    struct line *t = xmalloc((n / 2 + 1) * sizeof(*t));
    merge_sort(a, n, t);
    if (out && !freopen(out, "w", stdout)) return warn("%s", out);
    for (int i = 0; i < n; i++) {
        if (so_u && i && !linecmp(&a[i - 1], &a[i])) {
            a[i] = a[i - 1];
            continue;
        }
        fwrite(a[i].s, 1, a[i].n, stdout);
        putchar(so_z ? 0 : '\n');
    }
    return 0;
}

int uniq_main(int argc, char **argv) {
    int o, c = 0, d = 0, u = 0, ic = 0, sf = 0, sc = 0, w = 0, all = 0;
    static const struct option L[] = { { "count", 0, 0, 'c' }, { "repeated", 0, 0, 'd' }, { "unique", 0, 0, 'u' },
        { "all-repeated", 0, 0, 'D' }, { "ignore-case", 0, 0, 'i' }, { 0 } };
    while ((o = getopt_long(argc, argv, "cdDuif:s:w:", L, NULL)) != -1) switch (o) {
        case 'D': all = 1; break;
        case 'c': c = 1; break;
        case 'd': d = 1; break;
        case 'u': u = 1; break;
        case 'i': ic = 1; break;
        case 'f': sf = atoi(optarg); break;
        case 's': sc = atoi(optarg); break;
        case 'w': w = atoi(optarg); break;
        default: return usage();
        }
    FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
    if (!f) return 1;
    if (optind + 1 < argc && !freopen(argv[optind + 1], "w", stdout)) return warn("%s", argv[optind + 1]);
    char *b = NULL, *p = NULL;
    size_t cap = 0;
    ssize_t n;
    long k = 0;
    for (;;) {
        n = get(f, &b, &cap, 0);
        if (n > 0 && b[n - 1] == '\n') b[--n] = 0;
        int same = 0;
        if (n >= 0 && p) {
            const char *x = p, *y = b;
            for (int i = 0; i < sf; i++) {
                while (isblank((u8)*x)) x++;
                while (*x && !isblank((u8)*x)) x++;
                while (isblank((u8)*y)) y++;
                while (*y && !isblank((u8)*y)) y++;
            }
            for (int i = 0; i < sc; i++) {
                if (*x) x++;
                if (*y) y++;
            }
            same = !(w ? ic ? strncasecmp(x, y, w) : strncmp(x, y, w) : ic ? strcasecmp(x, y) : strcmp(x, y));
        }
        if (same) {
            if (all && k == 1) puts(p);
            if (all) puts(b);
            k++;
            continue;
        }
        if (p && !all && !(d && k == 1) && !(u && k > 1)) {
            if (c) printf("%7ld %s\n", k, p);
            else puts(p);
        }
        if (n < 0) return 0;
        free(p);
        p = xstrdup(b);
        k = 1;
    }
}

int comm_main(int argc, char **argv) {
    int o, h = 0;
    while ((o = getopt(argc, argv, "123")) != -1)
        if (o == '?') return usage();
        else h |= 1 << (o - '1');
    if (argc - optind != 2) return usage();
    FILE *f[2] = { open_in(argv[optind]), open_in(argv[optind + 1]) };
    if (!f[0] || !f[1]) return 1;
    int n, m, i = 0, j = 0;
    struct line *a = slurp_lines(f[0], &n, 0), *b = slurp_lines(f[1], &m, 0);
    while (i < n || j < m) {
        int r = i >= n ? 1 : j >= m ? -1 : strcmp(a[i].s, b[j].s);
        if (r < 0) {
            if (!(h & 1)) puts(a[i].s);
            i++;
        } else if (r > 0) {
            if (!(h & 2)) printf("%s%s\n", h & 1 ? "" : "\t", b[j].s);
            j++;
        } else {
            if (!(h & 4)) printf("%s%s%s\n", h & 1 ? "" : "\t", h & 2 ? "" : "\t", a[i].s);
            i++;
            j++;
        }
    }
    return 0;
}

int shuf_main(int argc, char **argv) {
    int o, e = 0;
    long n = -1, lo = 0, hi = -1;
    while ((o = getopt(argc, argv, "n:ei:")) != -1)
        if (o == 'n') n = atol(optarg);
        else if (o == 'e') e = 1;
        else if (o == 'i') {
            if (sscanf(optarg, "%ld-%ld", &lo, &hi) != 2 || hi < lo) return usage();
        } else return usage();
    struct line *a;
    int c;
    if (hi >= lo && hi >= 0) {
        c = hi - lo + 1;
        a = xmalloc(c * sizeof(*a));
        for (int i = 0; i < c; i++) {
            a[i].s = xmalloc(24);
            sprintf(a[i].s, "%ld", lo + i);
        }
    } else if (e) {
        c = argc - optind;
        a = xmalloc(c * sizeof(*a) + 1);
        for (int i = 0; i < c; i++) a[i].s = argv[optind + i];
    } else {
        FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
        if (!f) return 1;
        a = slurp_lines(f, &c, 0);
    }
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    srandom(t.tv_nsec ^ getpid());
    for (int i = c - 1; i > 0; i--) {
        int j = random() % (i + 1);
        struct line x = a[i];
        a[i] = a[j];
        a[j] = x;
    }
    for (int i = 0; i < c && (n < 0 || i < n); i++) puts(a[i].s);
    return 0;
}

// ---- cut, tr, paste, nl, fold, expand, column, seq ----------------------------------------------
static struct {
    long a, b;
} rg[64];

static int nrg;

static int parse_ranges(char *s) {
    char *t;
    while ((t = strsep(&s, ", "))) {
        if (!*t) continue;
        if (nrg == 64) return -1;
        char *e = t;
        long a = *t == '-' ? 1 : strtol(t, &e, 10), b = a;
        if (*e == '-') {
            b = e[1] ? strtol(e + 1, &e, 10) : LONG_MAX;
            if (b == LONG_MAX) e++;
        }
        if (*e || a < 1 || b < a) return -1;
        rg[nrg].a = a;
        rg[nrg++].b = b;
    }
    return nrg ? 0 : -1;
}

static int in_range(long k, int inv) {
    for (int i = 0; i < nrg; i++)
        if (k >= rg[i].a && k <= rg[i].b) return !inv;
    return inv;
}

static struct {
    char mode, d;
    int s, inv;
    const char *od;
} cu = { 0, '\t', 0, 0, NULL };

static int cut_one(FILE *f, const char *name) {
    (void)name;
    char *b = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = get(f, &b, &cap, 0)) > 0) {
        if (b[n - 1] == '\n') b[--n] = 0;
        if (cu.mode == 'f') {
            if (!strchr(b, cu.d)) {
                if (!cu.s) puts(b);
                continue;
            }
            long k = 1;
            int any = 0;
            for (char *p = b;; k++) {
                char *e = strchrnul(p, cu.d);
                if (in_range(k, cu.inv)) {
                    if (any) {
                        if (cu.od) fputs(cu.od, stdout);
                        else putchar(cu.d);
                    }
                    fwrite(p, 1, e - p, stdout);
                    any = 1;
                }
                if (!*e) break;
                p = e + 1;
            }
        } else {
            long k = 0;
            for (ssize_t i = 0; i < n; i++) {
                if (cu.mode == 'b' || (b[i] & 0xC0) != 0x80) k++;
                if (in_range(k, cu.inv)) putchar(b[i]);
            }
        }
        putchar('\n');
    }
    free(b);
    return 0;
}

int cut_main(int argc, char **argv) {
    int o;
    static const struct option L[] = { { "delimiter", 1, 0, 'd' }, { "fields", 1, 0, 'f' }, { "characters", 1, 0, 'c' },
        { "bytes", 1, 0, 'b' }, { "only-delimited", 0, 0, 's' }, { "complement", 0, 0, 'C' },
        { "output-delimiter", 1, 0, 'O' }, { 0 } };
    while ((o = getopt_long(argc, argv, "d:f:c:b:sn", L, NULL)) != -1) switch (o) {
        case 'd': cu.d = *optarg; break;
        case 'f':
        case 'c':
        case 'b':
            cu.mode = o;
            if (parse_ranges(optarg)) return warnx("the list of positions is not valid");
            break;
        case 's': cu.s = 1; break;
        case 'C': cu.inv = 1; break;
        case 'O': cu.od = optarg; break;
        case 'n': break;
        default: return usage();
        }
    if (!cu.mode) return usage();
    return each_file(argc - optind, argv + optind, cut_one);
}

static int tr_set(const char *s, int *o, int max) {
    int n = 0;
    static const struct {
        const char *n;
        int (*f)(int);
    } C[] = { { "alpha", isalpha }, { "digit", isdigit }, { "alnum", isalnum }, { "upper", isupper },
        { "lower", islower }, { "space", isspace }, { "blank", isblank }, { "punct", ispunct }, { "cntrl", iscntrl },
        { "print", isprint }, { "graph", isgraph }, { "xdigit", isxdigit } };
    while (*s && n < max) {
        if (s[0] == '[' && s[1] == ':') {
            const char *e = strstr(s, ":]");
            int k = 0;
            for (; e && k < 12; k++)
                if ((size_t)(e - s - 2) == strlen(C[k].n) && !strncmp(s + 2, C[k].n, e - s - 2)) break;
            if (e && k < 12) {
                for (int c = 0; c < 256 && n < max; c++)
                    if (C[k].f(c)) o[n++] = c;
                s = e + 2;
                continue;
            }
        }
        int c = (u8)*s++;
        if (c == '\\' && *s) {
            const char *f = "abfnrtv\\", *t = "\a\b\f\n\r\t\v\\", *p = strchr(f, *s);
            if (p) {
                c = t[p - f];
                s++;
            } else if (*s >= '0' && *s <= '7') {
                c = 0;
                for (int i = 0; i < 3 && *s >= '0' && *s <= '7'; i++) c = c * 8 + *s++ - '0';
            } else c = (u8)*s++;
        }
        if (*s == '-' && s[1]) {
            int d = (u8)s[1];
            s += 2;
            if (d == '\\' && *s) d = *s == 'n' ? (s++, '\n') : (u8)*s++;
            for (int k = c; k <= d && n < max; k++) o[n++] = k;
        } else o[n++] = c;
    }
    return n;
}

int tr_main(int argc, char **argv) {
    int o, c = 0, d = 0, s = 0, t = 0;
    static const struct option L[] = { { "delete", 0, 0, 'd' }, { "squeeze-repeats", 0, 0, 's' },
        { "complement", 0, 0, 'c' }, { 0 } };
    while ((o = getopt_long(argc, argv, "+cCdst", L, NULL)) != -1)
        if (o == 'c' || o == 'C') c = 1;
        else if (o == 'd') d = 1;
        else if (o == 's') s = 1;
        else if (o == 't') t = 1;
        else return usage();
    int na = argc - optind;
    if (na < 1 || na > 2 || (na == 1 && !d && !s)) return usage();
    static int a[4096], b[4096], x[256];
    int n = tr_set(argv[optind], a, 4096), m = na > 1 ? tr_set(argv[optind + 1], b, 4096) : 0, map[256];
    char in[256] = { 0 }, sq[256] = { 0 };
    for (int i = 0; i < n; i++) in[a[i]] = 1;
    if (c) {
        n = 0;
        for (int i = 0; i < 256; i++) {
            in[i] = !in[i];
            if (in[i]) x[n++] = i;
        }
        memcpy(a, x, n * sizeof(int));
    }
    for (int i = 0; i < 256; i++) map[i] = i;
    if (!d && m) {
        if (t) n = MIN(n, m);
        for (int i = 0; i < n; i++) map[a[i]] = b[MIN(i, m - 1)];
    }
    if (s) {
        if (na > 1)
            for (int i = 0; i < m; i++) sq[b[i]] = 1;
        else memcpy(sq, in, 256);
    }
    int ch, last = -1;
    while ((ch = getchar()) != EOF) {
        if (d && in[ch]) continue;
        ch = d ? ch : map[ch];
        if (s && sq[ch] && ch == last) continue;
        putchar(ch);
        last = ch;
    }
    return 0;
}

int paste_main(int argc, char **argv) {
    int o, s = 0;
    char *d = "\t";
    while ((o = getopt(argc, argv, "sd:")) != -1)
        if (o == 's') s = 1;
        else if (o == 'd') d = optarg;
        else return usage();
    char ds[64];
    int nd = 0;
    for (; *d && nd < 63; d++)
        ds[nd++] = *d == '\\' && d[1] ? *++d == 'n' ? '\n' : *d == 't' ? '\t' : *d == '0' ? 0 : *d : *d;
    if (!nd) ds[nd++] = 0;
    int c = argc - optind;
    FILE *f[32];
    if (c > 32) return usage();
    for (int i = 0; i < c; i++)
        if (!(f[i] = open_in(argv[optind + i]))) return 1;
    if (!c) f[c++] = stdin;
    char *b = NULL;
    size_t cap = 0;
    ssize_t n;
    if (s) {
        for (int i = 0; i < c; i++) {
            int k = 0;
            while ((n = get(f[i], &b, &cap, 0)) > 0) {
                if (b[n - 1] == '\n') n--;
                if (k) {
                    if (ds[(k - 1) % nd]) putchar(ds[(k - 1) % nd]);
                }
                fwrite(b, 1, n, stdout);
                k++;
            }
            putchar('\n');
        }
        return 0;
    }
    for (;;) {
        int any = 0;
        char *l[32];
        size_t ln[32];
        for (int i = 0; i < c; i++) {
            l[i] = NULL;
            cap = 0;
            b = NULL;
            n = get(f[i], &b, &cap, 0);
            if (n > 0) {
                any = 1;
                if (b[n - 1] == '\n') n--;
            } else n = 0;
            l[i] = b;
            ln[i] = n;
        }
        if (!any) return 0;
        for (int i = 0; i < c; i++) {
            if (i && ds[(i - 1) % nd]) putchar(ds[(i - 1) % nd]);
            fwrite(l[i], 1, ln[i], stdout);
            free(l[i]);
        }
        putchar('\n');
    }
}

static struct {
    char b;
    int w;
    const char *s;
    long v, i;
} nlo = { 't', 6, "\t", 1, 1 };

static int nl_one(FILE *f, const char *name) {
    (void)name;
    char *b = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = get(f, &b, &cap, 0)) > 0) {
        if (nlo.b == 'a' || (nlo.b == 't' && *b != '\n')) {
            printf("%*ld%s", nlo.w, nlo.v, nlo.s);
            nlo.v += nlo.i;
        } else printf("%*s", nlo.w + (int)strlen(nlo.s), "");
        fwrite(b, 1, n, stdout);
    }
    free(b);
    return 0;
}

int nl_main(int argc, char **argv) {
    int o;
    while ((o = getopt(argc, argv, "b:w:s:v:i:n:")) != -1) switch (o) {
        case 'b': nlo.b = *optarg; break;
        case 'w': nlo.w = atoi(optarg); break;
        case 's': nlo.s = optarg; break;
        case 'v': nlo.v = atol(optarg); break;
        case 'i': nlo.i = atol(optarg); break;
        case 'n': break;
        default: return usage();
        }
    return each_file(argc - optind, argv + optind, nl_one);
}

static int fo_w = 80, fo_s;

static int fold_one(FILE *f, const char *name) {
    (void)name;
    char *b = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = get(f, &b, &cap, 0)) > 0) {
        int nl = b[n - 1] == '\n';
        n -= nl;
        ssize_t s = 0;
        while (s < n) {
            ssize_t e = s, sp = -1;
            int w = 0;
            while (e < n) {
                if ((b[e] & 0xC0) != 0x80 && ++w > fo_w) break;
                if (isblank((u8)b[e])) sp = e + 1;
                e++;
            }
            if (e < n && fo_s && sp > s) e = sp;
            fwrite(b + s, 1, e - s, stdout);
            if (e < n) putchar('\n');
            s = e;
        }
        if (nl) putchar('\n');
    }
    free(b);
    return 0;
}

int fold_main(int argc, char **argv) {
    int o;
    while ((o = getopt(argc, argv, "bsw:0123456789")) != -1)
        if (o == 's') fo_s = 1;
        else if (o == 'w') fo_w = atoi(optarg);
        else if (isdigit(o)) fo_w = atoi(argv[optind - 1] + 1);
        else if (o != 'b') return usage();
    if (fo_w < 1) return usage();
    return each_file(argc - optind, argv + optind, fold_one);
}

static int ex_t = 8, ex_a;

static int expand_one(FILE *f, const char *name) {
    (void)name;
    int c, col = 0, sp = 0;
    if (*prog == 'e') {
        while ((c = getc(f)) != EOF) {
            if (c == '\t') do
                    putchar(' ');
                while (++col % ex_t);
            else {
                putchar(c);
                col = c == '\n' ? 0 : (c & 0xC0) == 0x80 ? col : col + 1;
            }
        }
        return 0;
    }
    int lead = 1;
    while ((c = getc(f)) != EOF) {
        if (c == '\n') lead = 1;
        else if (c != ' ' && c != '\t') {
            if (!ex_a) {
                while (sp) {
                    putchar(' ');
                    sp--;
                }
                lead = 0;
            }
        }
        if (!lead) {
            putchar(c);
            col = c == '\n' ? 0 : col + 1;
            continue;
        }
        if (c == ' ') {
            sp++;
            if ((col + sp) % ex_t == 0) {
                putchar(sp > 1 ? '\t' : ' ');
                col += sp;
                sp = 0;
            }
        } else {
            while (sp) {
                putchar(' ');
                sp--;
                col++;
            }
            putchar(c);
            col = c == '\n' ? 0 : c == '\t' ? (col / ex_t + 1) * ex_t : col + 1;
        }
    }
    return 0;
}

int expand_main(int argc, char **argv) {
    int o;
    while ((o = getopt(argc, argv, "at:")) != -1)
        if (o == 't') {
            ex_t = atoi(optarg);
            ex_a = 1;
        } else if (o == 'a') ex_a = 1;
        else return usage();
    if (ex_t < 1) return usage();
    return each_file(argc - optind, argv + optind, expand_one);
}

int column_main(int argc, char **argv) {
    int o, t = 0;
    const char *sep = NULL, *os = "  ";
    while ((o = getopt(argc, argv, "ts:o:c:")) != -1)
        if (o == 't') t = 1;
        else if (o == 's') sep = optarg;
        else if (o == 'o') os = optarg;
        else if (o != 'c') return usage();
    FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
    if (!f) return 1;
    int n;
    struct line *l = slurp_lines(f, &n, 0);
    if (!t) {
        int w = 0, W = term_width();
        for (int i = 0; i < n; i++) w = MAX(w, (int)l[i].n);
        w = (w / 8 + 1) * 8;
        int c = MAX(W / w, 1), r = (n + c - 1) / c;
        for (int i = 0; i < r; i++) {
            for (int k = i; k < n; k += r) {
                if (k + r < n) printf("%-*s", w, l[k].s);
                else fputs(l[k].s, stdout);
            }
            putchar('\n');
        }
        return 0;
    }
    int w[64] = { 0 };
    char **c = xmalloc(sizeof(char *) * 64 * MAX(n, 1));
    memset(c, 0, sizeof(char *) * 64 * MAX(n, 1));
    for (int i = 0; i < n; i++) {
        char *p = l[i].s, *x;
        int k = 0;
        while (k < 64 && (x = strsep(&p, sep ? sep : " \t"))) {
            if (!sep && !*x) continue;
            c[i * 64 + k] = x;
            int u = 0;
            for (char *q = x; *q; q++) u += (*q & 0xC0) != 0x80;
            w[k] = MAX(w[k], u);
            k++;
        }
    }
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 64 && c[i * 64 + k]; k++) {
            char *x = c[i * 64 + k];
            int u = 0;
            for (char *q = x; *q; q++) u += (*q & 0xC0) != 0x80;
            if (k) fputs(os, stdout);
            fputs(x, stdout);
            if (k < 63 && c[i * 64 + k + 1]) printf("%*s", w[k] - u, "");
        }
        putchar('\n');
    }
    return 0;
}

int seq_main(int argc, char **argv) {
    const char *s = "\n", *f = NULL;
    int w = 0, k = 1;
    for (; k < argc && argv[k][0] == '-' && !isdigit((u8)argv[k][1]) && argv[k][1] != '.'; k++) {
        if (!strcmp(argv[k], "-w")) w = 1;
        else if (argv[k][1] == 's') s = argv[k][2] ? argv[k] + 2 : argv[++k];
        else if (argv[k][1] == 'f') f = argv[k][2] ? argv[k] + 2 : argv[++k];
        else return usage();
    }
    int n = argc - k;
    if (n < 1 || n > 3 || !s) return usage();
    double a = 1, d = 1, e;
    int pr = 0;
    for (int i = 0; i < n; i++) {
        char *p = strchr(argv[k + i], '.');
        if (p && i < 2) pr = MAX(pr, (int)strlen(p + 1));
        if (p && i == 1 && n == 2) pr = MAX(pr, 0);
    }
    if (n > 1) a = atof(argv[k]);
    if (n > 2) d = atof(argv[k + 1]);
    e = atof(argv[k + n - 1]);
    if (d == 0) return warnx("the step cannot be zero");
    if (n == 1 && strchr(argv[k], '.')) pr = 0;
    int W = w ? MAX(snprintf(NULL, 0, "%.*f", pr, a), snprintf(NULL, 0, "%.*f", pr, e)) : 0, any = 0;
    long c = (long)((e - a) / d + 1e-9);
    for (long i = 0; i <= c && (d > 0 ? a <= e + 1e-9 : a >= e - 1e-9); i++) {
        if (any) fputs(s, stdout);
        if (f) printf(f, a + i * d);
        else printf("%0*.*f", W, pr, a + i * d);
        any = 1;
    }
    if (any) putchar('\n');
    return 0;
}

int yes_main(int argc, char **argv) {
    static char b[8192];
    size_t n = 0, l;
    char t[4096] = "y";
    if (argc > 1) {
        *t = 0;
        for (int i = 1; i < argc; i++)
            snprintf(t + strlen(t), sizeof(t) - strlen(t), "%s%s", i > 1 ? " " : "", argv[i]);
    }
    strcat(t, "\n");
    l = strlen(t);
    while (n + l <= sizeof(b)) {
        memcpy(b + n, t, l);
        n += l;
    }
    while (write(1, b, n) > 0);
    return 1;
}

int tee_main(int argc, char **argv) {
    int o, a = 0, r = 0;
    while ((o = getopt(argc, argv, "ai")) != -1)
        if (o == 'a') a = 1;
        else if (o == 'i') signal(SIGINT, SIG_IGN);
        else return usage();
    int f[32], n = 0;
    f[n++] = 1;
    for (int i = optind; i < argc && n < 32; i++) {
        int x = open(argv[i], O_WRONLY | O_CREAT | (a ? O_APPEND : O_TRUNC), 0666);
        if (x < 0) r = warn("%s", argv[i]);
        else f[n++] = x;
    }
    char b[65536];
    ssize_t k;
    while ((k = read(0, b, sizeof(b))) > 0)
        for (int i = 0; i < n; i++)
            if (f[i] >= 0)
                for (ssize_t w, d = 0; d < k; d += w)
                    if ((w = write(f[i], b + d, k - d)) < 0) {
                        r = 1;
                        f[i] = -1;
                        break;
                    }
    return r;
}

// ---- grep ---------------------------------------------------------------------------------------
static struct {
    int E, F, i, v, n, c, l, L, q, r, o, w, x, h, H, s, A, B, m, a, color, b, z, R;
} g;

static struct pat {
    char *s;
    size_t n;
    regex_t re;
    int lit;
} *pats;

static int npat;
static char *incl[16], *excl[16], *exdir[16];
static int nin, nex, nxd;
static int gmatched;
static int wordc(int c) { return isalnum((u8)c) || c == '_'; }

static void add_pats(const char *s) {
    for (;;) {
        size_t n = strcspn(s, "\n");
        pats = xrealloc(pats, (npat + 1) * sizeof(*pats));
        memset(&pats[npat], 0, sizeof(*pats));
        pats[npat].s = xmalloc(n + 1);
        memcpy(pats[npat].s, s, n);
        pats[npat].s[n] = 0;
        pats[npat++].n = n;
        if (!s[n]) break;
        s += n + 1;
    }
}

static char *perlish(const char *s) {
    char *o = xmalloc(strlen(s) * 12 + 1), *p = o;
    for (; *s; s++) {
        if (*s == '\\' && s[1] && strchr("dDsSwWbB<>", s[1])) {
            s++;
            const char *t = *s == 'd' ? "[0-9]"
                : *s == 'D'           ? "[^0-9]"
                : *s == 's'           ? "[[:space:]]"
                : *s == 'S'           ? "[^[:space:]]"
                : *s == 'w'           ? "[[:alnum:]_]"
                : *s == 'W'           ? "[^[:alnum:]_]"
                : *s == '<'           ? "\\<"
                : *s == '>'           ? "\\>"
                                      : "\\b";
            strcpy(p, t);
            p += strlen(t);
        } else if (*s == '\\' && s[1]) {
            *p++ = *s++;
            *p++ = *s;
        } else if (*s == '(' && s[1] == '?' && s[2] == ':') {
            *p++ = '(';
            s += 2;
        } else *p++ = *s;
    }
    *p = 0;
    return o;
}

static const char *lit_find(const char *h, size_t hn, const struct pat *p) {
    if (!p->n) return h;
    if (p->n > hn) return NULL;
    if (!g.i) return memmem(h, hn, p->s, p->n);
    for (size_t k = 0; k + p->n <= hn; k++)
        if (!strncasecmp(h + k, p->s, p->n)) return h + k;
    return NULL;
}

// the leftmost longest match of all patterns
static int gfind(const char *s, size_t n, size_t from, size_t *ms, size_t *me) {
    int hit = 0;
    for (int i = 0; i < npat; i++) {
        size_t at = from;
        for (;;) {
            size_t a, b;
            if (pats[i].lit) {
                const char *p = lit_find(s + at, n - at, &pats[i]);
                if (!p) break;
                a = p - s;
                b = a + pats[i].n;
            } else {
                regmatch_t m[1];
                if (regexec(&pats[i].re, s + at, 1, m, at ? REG_NOTBOL : 0)) break;
                a = at + m[0].rm_so;
                b = at + m[0].rm_eo;
            }
            int ok =
                (!g.x || (a == 0 && b == n)) && (!g.w || ((a == 0 || !wordc(s[a - 1])) && (b == n || !wordc(s[b]))));
            if (!ok && a < n) {
                at = a + 1;
                continue;
            }
            if (ok && (!hit || a < *ms || (a == *ms && b > *me))) {
                *ms = a;
                *me = b;
                hit = 1;
            }
            break;
        }
    }
    return hit;
}

static void gpre(const char *name, long ln, long off, char sep, int show) {
    if (show) {
        if (g.color) printf("\033[35m%s\033[36m%c\033[0m", name, sep);
        else printf("%s%c", name, sep);
    }
    if (g.n) {
        if (g.color) printf("\033[32m%ld\033[36m%c\033[0m", ln, sep);
        else printf("%ld%c", ln, sep);
    }
    if (g.b) printf("%ld%c", off, sep);
}

static void gline(const char *s, size_t n) {
    if (!g.color || g.v) {
        fwrite(s, 1, n, stdout);
        return;
    }
    size_t at = 0, a, b;
    while (at <= n && gfind(s, n, at, &a, &b)) {
        fwrite(s + at, 1, a - at, stdout);
        if (b == a) {
            if (a < n) putchar(s[a]);
            at = a + 1;
            continue;
        }
        printf("\033[1;31m");
        fwrite(s + a, 1, b - a, stdout);
        printf("\033[0m");
        at = b;
    }
    if (at < n) fwrite(s + at, 1, n - at, stdout);
}

static int grep_file(FILE *f, const char *name, int show) {
    char *b = NULL;
    size_t cap = 0;
    ssize_t n;
    long ln = 0, cnt = 0, off = 0, last = 0;
    int after = 0, bin = 0;
    struct {
        char *s;
        size_t n;
    } *ring = g.B > 0 ? xmalloc((size_t)g.B * sizeof(*ring)) : NULL;
    if (g.B > 0) memset(ring, 0, (size_t)g.B * sizeof(*ring));
    else g.B = 0;
    if (!strcmp(name, "-")) name = "(standard input)";
    {
        int c = getc(f);
        if (c != EOF) ungetc(c, f);
        if (!g.a && !fseek(f, 0, SEEK_SET)) {
            char t[1024];
            size_t k = fread(t, 1, sizeof(t), f);
            bin = memchr(t, 0, k) != NULL;
            fseek(f, 0, SEEK_SET);
        }
        clearerr(f);
    }
    while ((n = get(f, &b, &cap, g.z)) > 0) {
        ln++;
        long o0 = off;
        off += n;
        if (b[n - 1] == (g.z ? 0 : '\n')) b[--n] = 0;
        size_t s, e;
        int hit = gfind(b, n, 0, &s, &e) != g.v;
        if (hit) {
            cnt++;
            gmatched = 1;
            if (g.q) {
                free(b);
                return 1;
            }
            if (g.l || g.L) break;
            if (bin) {
                if (!g.c) {
                    fflush(stdout);
                    if (!g.s) fprintf(stderr, "%s: %s: binary file matches\n", prog, name);
                    break;
                }
            } else if (!g.c) {
                if ((g.A || g.B) && last && ln - g.B > last + 1) puts("--");
                if (g.B)
                    for (long k = MAX(ln - g.B, last + 1); k < ln; k++)
                        if (ring[k % g.B].s) {
                            gpre(name, k, 0, '-', show);
                            puts(ring[k % g.B].s);
                        }
                if (g.o && !g.v) {
                    size_t at = 0;
                    while (at <= (size_t)n && gfind(b, n, at, &s, &e)) {
                        if (e > s) {
                            gpre(name, ln, o0 + s, ':', show);
                            if (g.color) printf("\033[1;31m%.*s\033[0m\n", (int)(e - s), b + s);
                            else printf("%.*s\n", (int)(e - s), b + s);
                            at = e;
                        } else at = s + 1;
                    }
                } else {
                    gpre(name, ln, o0, ':', show);
                    gline(b, n);
                    putchar(g.z ? 0 : '\n');
                }
                last = ln;
                after = g.A;
            }
            if (g.m && cnt >= g.m) break;
        } else if (after > 0) {
            gpre(name, ln, o0, '-', show);
            puts(b);
            last = ln;
            after--;
        }
        if (g.B) {
            free(ring[ln % g.B].s);
            ring[ln % g.B].s = xstrdup(b);
        }
    }
    if (g.c) {
        if (show) printf("%s:", name);
        printf("%ld\n", cnt);
    }
    if ((g.l && cnt) || (g.L && !cnt)) puts(name);
    free(b);
    if (ring) {
        for (int i = 0; i < g.B; i++) free(ring[i].s);
        free(ring);
    }
    return cnt > 0;
}

static int glist(char **l, int n, const char *s) {
    for (int i = 0; i < n; i++)
        if (!fnmatch(l[i], s, 0)) return 1;
    return 0;
}

static void grep_path(const char *p, int show, int top) {
    struct stat s;
    if (stat(p, &s)) {
        if (!g.s) warn("%s", p);
        failed = 2;
        return;
    }
    struct stat ls;
    if (!top && !g.R && !lstat(p, &ls) && S_ISLNK(ls.st_mode)) return;
    const char *bn = basename_of(p);
    if (S_ISDIR(s.st_mode)) {
        if (!g.r) {
            if (!g.s) warnx("%s is a directory", p);
            return;
        }
        if (!top && glist(exdir, nxd, bn)) return;
        DIR *d = opendir(p);
        if (!d) {
            if (!g.s) warn("%s", p);
            failed = 2;
            return;
        }
        struct dirent *e;
        while ((e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                char *q = top && !strcmp(p, ".") && show == 2 ? xstrdup(e->d_name) : joinpath(p, e->d_name);
                grep_path(q, show, 0);
                free(q);
            }
        closedir(d);
        return;
    }
    if (!top && g.r && !S_ISREG(s.st_mode)) return;
    if ((nin && !glist(incl, nin, bn)) || glist(excl, nex, bn)) return;
    FILE *f = fopen(p, "r");
    if (!f) {
        if (!g.s) warn("%s", p);
        failed = 2;
        return;
    }
    grep_file(f, p, show);
    fclose(f);
}

int grep_main(int argc, char **argv) {
    static const struct option L[] = { { "extended-regexp", 0, 0, 'E' }, { "fixed-strings", 0, 0, 'F' },
        { "perl-regexp", 0, 0, 'P' }, { "ignore-case", 0, 0, 'i' }, { "invert-match", 0, 0, 'v' },
        { "line-number", 0, 0, 'n' }, { "count", 0, 0, 'c' }, { "files-with-matches", 0, 0, 'l' },
        { "files-without-match", 0, 0, 'L' }, { "quiet", 0, 0, 'q' }, { "silent", 0, 0, 'q' },
        { "recursive", 0, 0, 'r' }, { "only-matching", 0, 0, 'o' }, { "word-regexp", 0, 0, 'w' },
        { "line-regexp", 0, 0, 'x' }, { "regexp", 1, 0, 'e' }, { "file", 1, 0, 'f' }, { "no-filename", 0, 0, 'h' },
        { "with-filename", 0, 0, 'H' }, { "no-messages", 0, 0, 's' }, { "after-context", 1, 0, 'A' },
        { "before-context", 1, 0, 'B' }, { "context", 1, 0, 'C' }, { "max-count", 1, 0, 'm' }, { "text", 0, 0, 'a' },
        { "include", 1, 0, 1 }, { "exclude", 1, 0, 2 }, { "exclude-dir", 1, 0, 3 }, { "color", 2, 0, 4 },
        { "colour", 2, 0, 4 }, { "null-data", 0, 0, 'z' }, { "byte-offset", 0, 0, 'b' }, { "line-buffered", 0, 0, 5 },
        { 0 } };
    int o;
    g.E = *prog == 'e';
    g.F = *prog == 'f';
    while ((o = getopt_long(argc, argv, "EFGPivnclLqrRowxhHsazbIUe:f:A:B:C:m:0123456789", L, NULL)) != -1) switch (o) {
        case 'E':
        case 'P': g.E = o; break;
        case 'F': g.F = 1; break;
        case 'G': g.E = 0; break;
        case 'i': g.i = 1; break;
        case 'v': g.v = 1; break;
        case 'n': g.n = 1; break;
        case 'c': g.c = 1; break;
        case 'l': g.l = 1; break;
        case 'L': g.L = 1; break;
        case 'q': g.q = 1; break;
        case 'R': g.R = 1; /* fall through */
        case 'r': g.r = 1; break;
        case 'o': g.o = 1; break;
        case 'w': g.w = 1; break;
        case 'x': g.x = 1; break;
        case 'h': g.h = 1; break;
        case 'H': g.H = 1; break;
        case 's': g.s = 1; break;
        case 'a': g.a = 1; break;
        case 'z': g.z = 1; break;
        case 'b': g.b = 1; break;
        case 'e': add_pats(optarg); break;
        case 'f': {
            FILE *f = open_in(optarg);
            if (!f) return 2;
            int n;
            struct line *l = slurp_lines(f, &n, 0);
            for (int i = 0; i < n; i++) add_pats(l[i].s);
            break;
        }
        case 'A': g.A = atoi(optarg); break;
        case 'B': g.B = atoi(optarg); break;
        case 'C': g.A = g.B = atoi(optarg); break;
        case 'm': g.m = atoi(optarg); break;
        case 1:
            if (nin < 16) incl[nin++] = optarg;
            break;
        case 2:
            if (nex < 16) excl[nex++] = optarg;
            break;
        case 3:
            if (nxd < 16) exdir[nxd++] = optarg;
            break;
        case 4: g.color = !optarg || !strcmp(optarg, "auto") ? isatty(1) : !strcmp(optarg, "always"); break;
        case 5: setvbuf(stdout, NULL, _IOLBF, 0); break;
        case 'I':
        case 'U': break;
        case '?': usage(); return 2;
        default: g.A = g.B = g.A * 10 + o - '0';
        }
    if (!npat) {
        if (optind == argc) {
            usage();
            return 2;
        }
        add_pats(argv[optind++]);
    }
    for (int i = 0; i < npat; i++) {
        struct pat *p = &pats[i];
        int wide = 0;
        for (const char *c = p->s; *c; c++) wide |= *c & 0x80;
        p->lit = g.F || (!strpbrk(p->s, g.E ? "\\[].*^$+?(){}|" : "\\[].*^$") && !(g.i && wide));
        if (p->lit) continue;
        char *re = perlish(p->s);
        int e = regcomp(&p->re, re, (g.E ? REG_EXTENDED : 0) | (g.i ? REG_ICASE : 0));
        if (e) {
            char m[128];
            regerror(e, &p->re, m, sizeof(m));
            warnx("%s: %s", p->s, m);
            return 2;
        }
        free(re);
    }
    int c = argc - optind, show = g.H || (!g.h && (c > 1 || g.r));
    if (!c) {
        if (g.r) grep_path(".", show ? 2 : 0, 1);
        else grep_file(stdin, "-", g.H);
    }
    for (int i = optind; i < argc; i++) {
        if (!strcmp(argv[i], "-")) grep_file(stdin, "-", show);
        else grep_path(argv[i], show, 1);
    }
    if (g.q && gmatched) return 0;
    return failed == 2 ? 2 : g.L ? 0 : !gmatched;
}

// ---- sed ----------------------------------------------------------------------------------------
// 0 none, 1 line, 2 $, 3 regex, 4 first~step, 5 +N, 6 ~N, 7 line 0
struct sad {
    int t;
    long n, step;
    regex_t *re;
};

struct scmd {
    struct sad a, b;
    int neg, active;
    long end;
    char c;
    regex_t *re;
    char *t;
    int gl, p, nth, w, e;
    FILE *f;
    int jump;
    char *lab;
};

static struct scmd *sc;
static int nsc;
static int se_n, se_E, se_z;
static const char *sp;
static regex_t *last_re;
static char *spb, *hold, *app;
static size_t spn;
static long lineno;
static char **sfiles;
static int nsf, sfi, sep_files;
static FILE *cur;
static int last_nl;

static void sapp(char **b, size_t *n, size_t *cap, const char *s, size_t l) {
    if (*n + l + 1 > *cap) *b = xrealloc(*b, *cap = (*n + l + 1) * 2);
    memcpy(*b + *n, s, l);
    *n += l;
    (*b)[*n] = 0;
}

static char *sdelim(char d, int re) {  // text up to the delimiter
    char *o = NULL;
    size_t n = 0, cap = 0;
    int br = 0;
    sapp(&o, &n, &cap, "", 0);
    for (; *sp && (*sp != d || br); sp++) {
        if (*sp == '\\' && sp[1] && !(br && re)) {
            if (sp[1] == d) {
                sp++;
                sapp(&o, &n, &cap, sp, 1);
                continue;
            }
            if (re && sp[1] == 'n') {
                sapp(&o, &n, &cap, "\n", 1);
                sp++;
                continue;
            }
            if (re && sp[1] == 't') {
                sapp(&o, &n, &cap, "\t", 1);
                sp++;
                continue;
            }
            sapp(&o, &n, &cap, sp, 2);
            sp++;
            continue;
        }
        if (re && *sp == '[' && !br) {
            br = 1;
            sapp(&o, &n, &cap, sp, 1);
            if (sp[1] == '^') sapp(&o, &n, &cap, ++sp, 1);
            if (sp[1] == ']') sapp(&o, &n, &cap, ++sp, 1);
            continue;
        }
        if (br && *sp == '[' && (sp[1] == ':' || sp[1] == '.')) {
            const char *e = strstr(sp + 2, sp[1] == ':' ? ":]" : ".]");
            if (e) {
                sapp(&o, &n, &cap, sp, e - sp + 2);
                sp = e + 1;
                continue;
            }
        }
        if (br && *sp == ']') br = 0;
        sapp(&o, &n, &cap, sp, 1);
    }
    if (*sp != d) die("'%c' is missing at the end of a pattern", d);
    sp++;
    return o;
}

static regex_t *sre(char *s, int fl) {
    if (!*s) return NULL;
    regex_t *r = xmalloc(sizeof(*r));
    char *q = perlish(s);
    int e = regcomp(r, q, (se_E ? REG_EXTENDED : 0) | fl);
    if (e) {
        char m[128];
        regerror(e, r, m, sizeof(m));
        die("%s: %s", s, m);
    }
    free(q);
    return r;
}

static int saddr(struct sad *a, int second) {
    a->t = 0;
    if (isdigit((u8)*sp)) {
        a->n = strtol(sp, (char **)&sp, 10);
        a->t = a->n ? 1 : 7;
        if (*sp == '~') {
            a->t = 4;
            a->step = strtol(sp + 1, (char **)&sp, 10);
        }
    } else if (*sp == '$') {
        sp++;
        a->t = 2;
    } else if (*sp == '/' || *sp == '\\') {
        if (*sp == '\\') sp++;
        char d = *sp++;
        char *s = sdelim(d, 1);
        int f = 0;
        if (*sp == 'I') {
            sp++;
            f = REG_ICASE;
        }
        a->t = 3;
        a->re = sre(s, f);
    } else if (second && (*sp == '+' || *sp == '~')) {
        a->t = *sp == '+' ? 5 : 6;
        a->n = strtol(sp + 1, (char **)&sp, 10);
    }
    return a->t;
}

static char *stext(void) {
    char *o = NULL;
    size_t n = 0, cap = 0;
    sapp(&o, &n, &cap, "", 0);
    while (*sp == ' ' || *sp == '\t') sp++;
    if (*sp == '\\') {
        sp++;
        while (*sp == ' ' || *sp == '\t') sp++;
        if (*sp == '\n') sp++;
    }
    for (; *sp && *sp != '\n'; sp++) {
        if (*sp == '\\' && sp[1]) {
            sp++;
            if (*sp == 't') {
                sapp(&o, &n, &cap, "\t", 1);
                continue;
            }
        }
        sapp(&o, &n, &cap, sp, 1);
    }
    sapp(&o, &n, &cap, "\n", 1);
    return o;
}

static char *sword(int label) {
    while (*sp == ' ' || *sp == '\t') sp++;
    const char *s = sp;
    while (*sp && *sp != '\n' && !(label && (*sp == ';' || *sp == '}'))) sp++;
    const char *e = sp;
    while (e > s && isblank((u8)e[-1])) e--;
    char *o = xmalloc(e - s + 1);
    memcpy(o, s, e - s);
    o[e - s] = 0;
    return o;
}

static FILE *swfile(const char *n) {
    static struct {
        char *n;
        FILE *f;
    } w[16];
    static int c;
    if (!strcmp(n, "/dev/stdout")) return stdout;
    if (!strcmp(n, "/dev/stderr")) return stderr;
    for (int i = 0; i < c; i++)
        if (!strcmp(w[i].n, n)) return w[i].f;
    if (c == 16) die("too many output files");
    w[c].n = xstrdup(n);
    if (!(w[c].f = fopen(n, "w"))) {
        warn("%s", n);
        exit(4);
    }
    return w[c++].f;
}

static void sparse(const char *s) {
    static int stack[32], depth;
    sp = s;
    for (;;) {
        while (isspace((u8)*sp) || *sp == ';') sp++;
        if (*sp == '#') {
            if (sp == s && sp[1] == 'n' && (sp[2] == '\n' || !sp[2])) se_n = 1;
            while (*sp && *sp != '\n') sp++;
            continue;
        }
        if (!*sp) return;
        sc = xrealloc(sc, (nsc + 1) * sizeof(*sc));
        struct scmd *c = &sc[nsc];
        memset(c, 0, sizeof(*c));
        if (saddr(&c->a, 0)) {
            while (isblank((u8)*sp)) sp++;
            if (*sp == ',') {
                sp++;
                while (isblank((u8)*sp)) sp++;
                if (!saddr(&c->b, 1)) die("the second address is missing");
            }
        }
        while (isspace((u8)*sp) || *sp == '!') {
            if (*sp == '!') c->neg = 1;
            sp++;
        }
        c->c = *sp;
        if (!*sp) die("a command is missing");
        sp++;
        nsc++;
        switch (c->c) {
        case '{':
            if (depth == 32) die("blocks are nested too deeply");
            stack[depth++] = nsc - 1;
            continue;
        case '}':
            if (!depth) die("unexpected '}'");
            sc[stack[--depth]].jump = nsc;
            break;
        case 's': {
            char d = *sp++;
            char *re = sdelim(d, 1);
            c->t = sdelim(d, 0);
            int f = 0;
            for (;; sp++) {
                if (*sp == 'g') c->gl = 1;
                else if (*sp == 'p') c->p = 1;
                else if (*sp == 'i' || *sp == 'I') f |= REG_ICASE;
                else if (*sp == 'M' || *sp == 'm') f |= REG_NEWLINE;
                else if (*sp == 'e') c->e = 1;
                else if (isdigit((u8)*sp)) {
                    c->nth = strtol(sp, (char **)&sp, 10);
                    sp--;
                } else if (*sp == 'w') {
                    sp++;
                    c->f = swfile(sword(0));
                    break;
                } else break;
            }
            c->re = sre(re, f);
            break;
        }
        case 'y': {
            char d = *sp++;
            char *a = sdelim(d, 0), *b = sdelim(d, 0);
            int x[256], y[256], n = 0, m = 0;
            for (char *p = a; *p; p++)
                x[n++] = *p == '\\' && p[1] ? *++p == 'n' ? '\n' : *p == 't' ? '\t' : (u8)*p : (u8)*p;
            for (char *p = b; *p; p++)
                y[m++] = *p == '\\' && p[1] ? *++p == 'n' ? '\n' : *p == 't' ? '\t' : (u8)*p : (u8)*p;
            if (n != m) die("y: both lists need the same length");
            c->t = xmalloc(256);
            for (int i = 0; i < 256; i++) c->t[i] = i;
            for (int i = 0; i < n; i++) c->t[x[i]] = y[i];
            break;
        }
        case 'a':
        case 'i':
        case 'c': c->t = stext(); break;
        case ':':
            c->lab = sword(0);
            {
                char *e = strpbrk(c->lab, "; ");
                if (e) {
                    sp -= strlen(e);
                    *e = 0;
                }
            }
            break;
        case 'b':
        case 't':
        case 'T': c->lab = sword(1); break;
        case 'r':
        case 'R': c->t = sword(0); break;
        case 'w':
        case 'W': c->f = swfile(sword(0)); break;
        case 'q':
        case 'Q':
        case 'l':
        case 'L':
            while (isblank((u8)*sp)) sp++;
            if (isdigit((u8)*sp)) c->nth = strtol(sp, (char **)&sp, 10);
            break;
        case 'd':
        case 'D':
        case 'p':
        case 'P':
        case 'n':
        case 'N':
        case 'g':
        case 'G':
        case 'h':
        case 'H':
        case 'x':
        case '=':
        case 'z':
        case 'F': break;
        default: die("unknown command '%c'", c->c);
        }
        while (isblank((u8)*sp)) sp++;
        if (*sp && !strchr(";\n}#", *sp)) die("unexpected text after '%c': %s", c->c, sp);
    }
}

static int snext_raw(char **b, size_t *cap, ssize_t *n) {
    for (;;) {
        if (!cur) {
            if (sfi >= nsf) return 0;
            cur = open_in(sfiles[sfi++]);
            if (!cur) {
                failed = 2;
                continue;
            }
        }
        *n = getdelim(b, cap, se_z ? 0 : '\n', cur);
        if (*n > 0) return 1;
        if (cur != stdin) fclose(cur);
        cur = NULL;
        if (sep_files) return 0;
    }
}

static char *nb;
static size_t nbcap;
static ssize_t nbn;
static int have_next;

static int sread(void) {
    if (!have_next) have_next = snext_raw(&nb, &nbcap, &nbn);
    if (!have_next) return 0;
    last_nl = nb[nbn - 1] == (se_z ? 0 : '\n');
    if (last_nl) nb[--nbn] = 0;
    free(spb);
    spb = nb;
    spn = nbn;
    nb = NULL;
    nbcap = 0;
    lineno++;
    have_next = snext_raw(&nb, &nbcap, &nbn);
    return 1;
}

static int smatch(struct sad *a) {
    switch (a->t) {
    case 1: return lineno == a->n;
    case 2: return !have_next;
    case 3: {
        regex_t *r = a->re ? a->re : last_re;
        if (!r) die("no previous regular expression");
        last_re = r;
        return !regexec(r, spb, 0, NULL, 0);
    }
    case 4: return a->step ? lineno >= a->n && (lineno - a->n) % a->step == 0 : lineno == a->n;
    }
    return 0;
}

static int sselect(struct scmd *c) {
    if (!c->a.t) return 1;
    if (!c->b.t) return smatch(&c->a);
    if (!c->active) {
        int st = c->a.t == 7 ? lineno == 1 : smatch(&c->a);
        if (!st) return 0;
        c->active = 1;
        if (c->a.t == 7 && c->b.t == 3) {
            if (smatch(&c->b)) c->active = 0;
            return 1;
        }
        if (c->b.t == 1) {
            if (c->b.n <= lineno) c->active = 0;
        } else if (c->b.t == 5) {
            c->end = lineno + c->b.n;
            if (!c->b.n) c->active = 0;
        } else if (c->b.t == 6) {
            c->end = c->b.n ? (lineno + c->b.n - 1) / c->b.n * c->b.n : lineno;
            if (c->end <= lineno) c->active = 0;
        } else if (c->b.t == 2 && !have_next) c->active = 0;
        return 1;
    }
    if (c->b.t == 1 ? lineno >= c->b.n : c->b.t == 5 || c->b.t == 6 ? lineno >= c->end : smatch(&c->b)) c->active = 0;
    if (c->b.t == 1 && lineno > c->b.n) return 0;
    return 1;
}

static void sout(const char *s, size_t n, int nl) {
    fwrite(s, 1, n, stdout);
    if (nl) putchar(se_z ? 0 : '\n');
}

static int ssub(struct scmd *c) {
    regex_t *re = c->re ? c->re : last_re;
    if (!re) die("no previous regular expression");
    last_re = re;
    char *o = NULL;
    size_t n = 0, cap = 0, at = 0;
    int k = 0, did = 0;
    regmatch_t m[10];
    sapp(&o, &n, &cap, "", 0);
    int prev_empty_ok = 1;
    while (at <= spn && !regexec(re, spb + at, 10, m, at ? REG_NOTBOL : 0)) {
        size_t a = at + m[0].rm_so, b = at + m[0].rm_eo;
        sapp(&o, &n, &cap, spb + at, a - at);
        if (a == b && !prev_empty_ok && a == at) {
            if (a < spn) sapp(&o, &n, &cap, spb + a, 1);
            at = a + 1;
            prev_empty_ok = 1;
            continue;
        }
        k++;
        if (k >= (c->nth ? c->nth : 1)) {
            did = 1;
            int cs = 0, one = 0;
            for (const char *p = c->t; *p; p++) {
                char x[2] = { *p, 0 };
                const char *s = x;
                size_t l = 1;
                if (*p == '&') {
                    s = spb + a;
                    l = b - a;
                } else if (*p == '\\' && p[1]) {
                    p++;
                    if (isdigit((u8)*p)) {
                        int q = *p - '0';
                        if (m[q].rm_so < 0) l = 0;
                        else {
                            s = spb + at + m[q].rm_so;
                            l = m[q].rm_eo - m[q].rm_so;
                        }
                    } else if (strchr("ULEul", *p)) {
                        if (*p == 'u' || *p == 'l') one = *p;
                        else cs = *p == 'E' ? 0 : *p;
                        continue;
                    } else x[0] = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
                }
                size_t n0 = n;
                sapp(&o, &n, &cap, s, l);
                for (size_t i = n0; i < n; i++) {
                    if (cs) o[i] = cs == 'U' ? toupper((u8)o[i]) : tolower((u8)o[i]);
                    if (one) {
                        o[i] = one == 'u' ? toupper((u8)o[i]) : tolower((u8)o[i]);
                        one = 0;
                    }
                }
            }
        } else sapp(&o, &n, &cap, spb + a, b - a);
        if (a == b) {
            if (a < spn) sapp(&o, &n, &cap, spb + a, 1);
            at = a + 1;
        } else {
            at = b;
            prev_empty_ok = 0;
        }
        if (did && !c->gl) break;
    }
    if (!did) {
        free(o);
        return 0;
    }
    if (at < spn) sapp(&o, &n, &cap, spb + at, spn - at);
    free(spb);
    spb = o;
    spn = n;
    return 1;
}

static void sfinish(void) {
    if (!se_n) sout(spb, spn, last_nl || have_next);
    if (app) {
        fputs(app, stdout);
        free(app);
        app = NULL;
    }
}

static void sappend(const char *s, size_t l) {
    size_t n = app ? strlen(app) : 0;
    app = xrealloc(app, n + l + 1);
    memcpy(app + n, s, l);
    app[n + l] = 0;
}

static int srun(void) {  // returns the exit status or -1 to go on
    int restart = 0;
    while (restart || sread()) {
        restart = 0;
        int tf = 0, del = 0;
        for (int pc = 0; pc < nsc; pc++) {
            struct scmd *c = &sc[pc];
            int sel = c->c == ':' || c->c == '}' ? 0 : sselect(c) != c->neg;
            if (!sel) {
                if (c->c == '{') pc = c->jump - 1;
                continue;
            }
            switch (c->c) {
            case 's':
                if (ssub(c)) {
                    tf = 1;
                    if (c->p) sout(spb, spn, 1);
                    if (c->f) fprintf(c->f, "%s\n", spb);
                }
                break;
            case 'y':
                for (size_t i = 0; i < spn; i++) spb[i] = c->t[(u8)spb[i]];
                break;
            case 'd': del = 1; break;
            case 'D': {
                char *nl = memchr(spb, '\n', spn);
                if (!nl) {
                    del = 1;
                    break;
                }
                size_t k = nl - spb + 1;
                memmove(spb, nl + 1, spn - k + 1);
                spn -= k;
                del = 1;
                restart = 1;
                break;
            }
            case 'p': sout(spb, spn, 1); break;
            case 'P': {
                char *nl = memchr(spb, '\n', spn);
                sout(spb, nl ? (size_t)(nl - spb) : spn, 1);
                break;
            }
            case 'n':
                if (!have_next) {
                    if (se_n) return -1;
                    sfinish();
                    return -1;
                }
                sfinish();
                sread();
                break;
            case 'N': {
                if (!have_next) {
                    sfinish();
                    return -1;
                }
                char *o = spb;
                size_t on = spn;
                spb = NULL;
                if (app) {
                    fputs(app, stdout);
                    free(app);
                    app = NULL;
                }
                sread();
                char *j = xmalloc(on + spn + 2);
                memcpy(j, o, on);
                j[on] = '\n';
                memcpy(j + on + 1, spb, spn + 1);
                free(o);
                free(spb);
                spb = j;
                spn += on + 1;
                break;
            }
            case 'g':
                free(spb);
                spb = xstrdup(hold);
                spn = strlen(spb);
                break;
            case 'G': {
                size_t l = strlen(hold);
                spb = xrealloc(spb, spn + l + 2);
                spb[spn] = '\n';
                strcpy(spb + spn + 1, hold);
                spn += l + 1;
                break;
            }
            case 'h':
                free(hold);
                hold = xstrdup(spb);
                break;
            case 'H': {
                size_t l = strlen(hold);
                hold = xrealloc(hold, l + spn + 2);
                hold[l] = '\n';
                memcpy(hold + l + 1, spb, spn + 1);
                break;
            }
            case 'x': {
                char *t = hold;
                hold = spb;
                spb = t;
                spn = strlen(spb);
                break;
            }
            case '=': printf("%ld\n", lineno); break;
            case 'a': sappend(c->t, strlen(c->t)); break;
            case 'i': fputs(c->t, stdout); break;
            case 'c':
                if (!c->b.t || !c->active || c->neg) fputs(c->t, stdout);
                del = 1;
                break;
            case 'z':
                *spb = 0;
                spn = 0;
                break;
            case 'F': puts(sfi ? sfiles[sfi - 1] : "-"); break;
            case 'r': {
                FILE *f = fopen(c->t, "r");
                char b[4096];
                size_t n;
                if (f) {
                    while ((n = fread(b, 1, sizeof(b), f)) > 0) sappend(b, n);
                    fclose(f);
                }
                break;
            }
            case 'w': fprintf(c->f, "%s\n", spb); break;
            case 'q': sfinish(); return c->nth;
            case 'Q': return c->nth;
            case 'l':
                for (size_t i = 0; i < spn; i++) {
                    u8 x = spb[i];
                    if (x == '\\') printf("\\\\");
                    else if (x == '\n') printf("\\n");
                    else if (x == '\t') printf("\\t");
                    else if (x < 32 || x > 126) printf("\\%03o", x);
                    else putchar(x);
                }
                puts("$");
                break;
            case 'b':
            case 't':
            case 'T': {
                int go = c->c == 'b' || (c->c == 't') == tf;
                if (c->c != 'b') tf = 0;
                if (go) {
                    if (!*c->lab) pc = nsc;
                    else {
                        int k = 0;
                        while (k < nsc && !(sc[k].c == ':' && !strcmp(sc[k].lab, c->lab))) k++;
                        if (k == nsc) die("there is no label '%s'", c->lab);
                        pc = k;
                    }
                }
                break;
            }
            }
            if (del) break;
        }
        if (!del) sfinish();
        else if (app) {
            fputs(app, stdout);
            free(app);
            app = NULL;
        }
    }
    return -1;
}

int sed_main(int argc, char **argv) {
    static const struct option L[] = { { "quiet", 0, 0, 'n' }, { "silent", 0, 0, 'n' }, { "expression", 1, 0, 'e' },
        { "file", 1, 0, 'f' }, { "in-place", 2, 0, 'i' }, { "regexp-extended", 0, 0, 'E' }, { "separate", 0, 0, 's' },
        { "null-data", 0, 0, 'z' }, { "unbuffered", 0, 0, 'u' }, { "posix", 0, 0, 'u' }, { "version", 0, 0, 1 },
        { 0 } };
    int o, got = 0, ip = 0;
    const char *suf = NULL;
    char *script = xstrdup("");
    hold = xstrdup("");
    while ((o = getopt_long(argc, argv, "ne:f:i::Erszu", L, NULL)) != -1) switch (o) {
        case 'n': se_n = 1; break;
        case 'e':
        case 'f': {
            char *t;
            if (o == 'e') t = optarg;
            else {
                FILE *f = open_in(optarg);
                if (!f) return 1;
                t = NULL;
                size_t c = 0;
                if (getdelim(&t, &c, 0, f) < 0) t = "";
            }
            script = xrealloc(script, strlen(script) + strlen(t) + 2);
            if (got) strcat(script, "\n");
            strcat(script, t);
            got = 1;
            break;
        }
        case 'i':
            ip = 1;
            suf = optarg;
            break;
        case 'E':
        case 'r': se_E = 1; break;
        case 's': sep_files = 1; break;
        case 'z': se_z = 1; break;
        case 'u': setvbuf(stdout, NULL, _IOLBF, 0); break;
        case 1: puts("sed (VectraOS box) 4.8 compatible"); return 0;
        default: return usage();
        }
    if (!got) {
        if (optind == argc) return usage();
        script = argv[optind++];
    }
    sparse(script);
    static char *dash[] = { "-" };
    sfiles = argv + optind;
    nsf = argc - optind;
    if (!nsf) {
        sfiles = dash;
        nsf = 1;
        ip = 0;
    }
    int r = -1;
    if (!ip && !sep_files) {
        r = srun();
        return r >= 0 ? r : failed;
    }
    sep_files = 1;
    char **all = sfiles;
    int n = nsf;
    for (int i = 0; i < n; i++) {
        sfiles = &all[i];
        nsf = 1;
        sfi = 0;
        have_next = 0;
        lineno = 0;
        for (int k = 0; k < nsc; k++) sc[k].active = 0;
        int save = -1, t = -1;
        char tmp[PATH_MAX];
        struct stat st;
        if (ip) {
            if (stat(all[i], &st)) {
                warn("%s", all[i]);
                failed = 2;
                continue;
            }
            if (!S_ISREG(st.st_mode)) {
                warnx("%s is not a file", all[i]);
                failed = 4;
                continue;
            }
            snprintf(tmp, sizeof(tmp), "%s.XXXXXX", all[i]);
            t = mkstemp(tmp);
            if (t < 0) {
                warn("%s", tmp);
                return 4;
            }
            fflush(stdout);
            save = dup(1);
            dup2(t, 1);
            close(t);
        }
        r = srun();
        if (cur) {
            if (cur != stdin) fclose(cur);
            cur = NULL;
        }
        if (ip) {
            int bad = fflush(stdout);
            dup2(save, 1);
            close(save);
            chmod(tmp, st.st_mode & 07777);
            chown(tmp, st.st_uid, st.st_gid);
            if (suf) {
                char b[PATH_MAX];
                snprintf(b, sizeof(b), "%s%s", all[i], suf);
                rename(all[i], b);
            }
            if (bad || rename(tmp, all[i])) {
                warn("%s", all[i]);
                unlink(tmp);
                return 4;
            }
        }
        if (r >= 0) return r;
    }
    return failed;
}

// ---- diff ---------------------------------------------------------------------------------------
static struct {
    int u, q, r, N, b, w, i, B, s, ctx, color;
} df;

static u64 *ha, *hb;
static struct line *la, *lb;
static int na, nb_;
static char *ka, *kb;

static u64 dhash(const struct line *l) {
    u64 h = 1469598103934665603ull;
    int sp0 = 0;
    for (size_t k = 0; k < l->n; k++) {
        u8 c = l->s[k];
        if ((df.b || df.w) && isspace(c)) {
            sp0 = 1;
            continue;
        }
        if (sp0 && !df.w) { h = (h ^ ' ') * 1099511628211ull; }
        sp0 = 0;
        if (df.i) c = tolower(c);
        h = (h ^ c) * 1099511628211ull;
    }
    return h;
}

static void lcs(int a0, int a1, int b0, int b1) {  // Myers, divide and conquer; marks lines that stay
    while (a0 < a1 && b0 < b1 && ha[a0] == hb[b0]) {
        ka[a0++] = 1;
        kb[b0++] = 1;
    }
    while (a0 < a1 && b0 < b1 && ha[a1 - 1] == hb[b1 - 1]) {
        ka[--a1] = 1;
        kb[--b1] = 1;
    }
    int n = a1 - a0, m = b1 - b0;
    if (!n || !m) return;
    int max = (n + m + 1) / 2, off = max + 1, sz = 2 * max + 3, delta = n - m, odd = delta & 1;
    int *v = xmalloc(2 * sz * sizeof(int)), *w = v + sz;
    for (int i = 0; i < 2 * sz; i++) v[i] = -1;
    v[off + 1] = 0;
    w[off + 1] = 0;
    int x0 = -1, y0 = 0, x1 = 0, y1 = 0;
    for (int d = 0; d <= max && x0 < 0; d++) {
        for (int k = -d; k <= d; k += 2) {
            if (k < -m || k > n) {
                if (off + k < 0 || off + k >= sz) continue;
            }
            int x = k == -d || (k != d && v[off + k - 1] < v[off + k + 1]) ? v[off + k + 1] : v[off + k - 1] + 1;
            if (x < 0) continue;
            int y = x - k;
            if (x > n || y > m || y < 0) {
                v[off + k] = x > n ? n + 1 : x;
                continue;
            }
            int sx = x, sy = y;
            while (x < n && y < m && ha[a0 + x] == hb[b0 + y]) {
                x++;
                y++;
            }
            v[off + k] = x;
            int c = delta - k;
            if (odd && c >= -(d - 1) && c <= d - 1 && w[off + c] >= 0 && x + w[off + c] >= n) {
                x0 = sx;
                y0 = sy;
                x1 = x;
                y1 = y;
                break;
            }
        }
        if (x0 >= 0) break;
        for (int k = -d; k <= d; k += 2) {
            int x = k == -d || (k != d && w[off + k - 1] < w[off + k + 1]) ? w[off + k + 1] : w[off + k - 1] + 1;
            if (x < 0) continue;
            int y = x - k;
            if (x > n || y > m || y < 0) {
                w[off + k] = x > n ? n + 1 : x;
                continue;
            }
            int sx = x, sy = y;
            while (x < n && y < m && ha[a1 - 1 - x] == hb[b1 - 1 - y]) {
                x++;
                y++;
            }
            w[off + k] = x;
            int c = delta - k;
            if (!odd && c >= -d && c <= d && v[off + c] >= 0 && x + v[off + c] >= n && v[off + c] <= n) {
                x0 = n - x;
                y0 = m - y;
                x1 = n - sx;
                y1 = m - sy;
                break;
            }
        }
    }
    free(v);
    if (x0 < 0) return;
    for (int i = 0; i < x1 - x0; i++) {
        ka[a0 + x0 + i] = 1;
        kb[b0 + y0 + i] = 1;
    }
    if (x0 + y0 == 0 && x1 == n && y1 == m) return;
    if (x0 == n && y0 == m) return;
    lcs(a0, a0 + x0, b0, b0 + y0);
    lcs(a0 + x1, a1, b0 + y1, b1);
}

static void dl(char c, const struct line *l, int nonl) {
    const char *col = df.color ? c == '-' || c == '<' ? "\033[31m" : c == '+' || c == '>' ? "\033[32m" : "" : "";
    printf("%s%c%s", col, c, c == '<' || c == '>' ? " " : "");
    fwrite(l->s, 1, l->n, stdout);
    printf("%s\n", *col ? "\033[0m" : "");
    if (nonl) puts("\\ No newline at end of file");
}

static int blank_only(int i0, int i, int j0, int j) {
    if (!df.B) return 0;
    for (int k = i0; k < i; k++)
        if (la[k].n) return 0;
    for (int k = j0; k < j; k++)
        if (lb[k].n) return 0;
    return 1;
}

static int no_final_newline(const char *p) {
    FILE *f = fopen(p, "r");
    int r = 0;
    if (f) {
        if (!fseek(f, -1, SEEK_END)) r = getc(f) != '\n';
        fclose(f);
    }
    return r;
}

static int diff_files(const char *a, const char *b, const char *title) {
    FILE *f = df.N && access(a, F_OK) ? fopen("/dev/null", "r") : open_in(a),
         *h = df.N && access(b, F_OK) ? fopen("/dev/null", "r") : open_in(b);
    if (!f || !h) return 2;
    la = slurp_lines(f, &na, 0);
    lb = slurp_lines(h, &nb_, 0);
    if (f != stdin) fclose(f);
    if (h != stdin) fclose(h);
    int ea = no_final_newline(a), eb = no_final_newline(b);
    ha = xmalloc((na + 1) * 8);
    hb = xmalloc((nb_ + 1) * 8);
    ka = calloc(na + 2, 1);
    kb = calloc(nb_ + 2, 1);
    int bin = 0;
    for (int i = 0; i < na; i++) {
        ha[i] = dhash(&la[i]);
        bin |= i < 50 && memchr(la[i].s, 0, la[i].n) != NULL;
    }
    for (int i = 0; i < nb_; i++) {
        hb[i] = dhash(&lb[i]);
        bin |= i < 50 && memchr(lb[i].s, 0, lb[i].n) != NULL;
    }
    if (ea != eb) {
        if (ea && na) ha[na - 1] ^= 1;
        if (eb && nb_) hb[nb_ - 1] ^= 1;
    }
    int same = na == nb_ && !memcmp(ha, hb, na * 8), r = !same;
    if (!same && df.B) {
        lcs(0, na, 0, nb_);
        same = 1;
        for (int k = 0; k < na && same; k++)
            if (!ka[k] && la[k].n) same = 0;
        for (int k = 0; k < nb_ && same; k++)
            if (!kb[k] && lb[k].n) same = 0;
        r = !same;
        free(ka);
        free(kb);
        ka = calloc(na + 2, 1);
        kb = calloc(nb_ + 2, 1);
    }
    if (same) {
        if (df.s) printf("Files %s and %s are identical\n", a, b);
        goto out;
    }
    if (df.q || bin) {
        printf(bin ? "Binary files %s and %s differ\n" : "Files %s and %s differ\n", a, b);
        goto out;
    }
    if (title) puts(title);
    lcs(0, na, 0, nb_);
    int i = 0, j = 0;
    if (df.u) {
        char t[64];
        struct stat s;
        const char *n[2] = { a, b };
        for (int k = 0; k < 2; k++) {
            time_t z = stat(n[k], &s) ? 0 : s.st_mtime;
            strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S.000000000 %z", localtime(&z));
            printf("%s%s %s\t%s%s\n", df.color ? "\033[1m" : "", k ? "+++" : "---", n[k], t, df.color ? "\033[0m" : "");
        }
    }
    while (i < na || j < nb_) {
        if (i < na && j < nb_ && ka[i] && kb[j]) {
            i++;
            j++;
            continue;
        }
        int i0 = i, j0 = j;
        while (i < na && !ka[i]) i++;
        while (j < nb_ && !kb[j]) j++;
        if (i == i0 && j == j0) break;
        if (!df.u && blank_only(i0, i, j0, j)) continue;
        if (!df.u) {
            char c = i == i0 ? 'a' : j == j0 ? 'd' : 'c';
            if (c == 'a') printf("%d", i0);
            else if (i - i0 > 1) printf("%d,%d", i0 + 1, i);
            else printf("%d", i0 + 1);
            putchar(c);
            if (c == 'd') printf("%d\n", j0);
            else if (j - j0 > 1) printf("%d,%d\n", j0 + 1, j);
            else printf("%d\n", j0 + 1);
            for (int k = i0; k < i; k++) dl('<', &la[k], ea && k == na - 1);
            if (c == 'c') puts("---");
            for (int k = j0; k < j; k++) dl('>', &lb[k], eb && k == nb_ - 1);
            continue;
        }
        int C = df.ctx, s = MAX(i0 - C, 0), sj = j0 - (i0 - s), e = i, ej = j;
        for (;;) {
            int x = e, y = ej;
            while (x < na && y < nb_ && ka[x] && kb[y]) {
                x++;
                y++;
            }
            if (x - e > 2 * C || (x >= na && y >= nb_)) {
                int k = MIN(C, x - e);
                e += k;
                ej += k;
                break;
            }
            e = x;
            ej = y;
            while (e < na && !ka[e]) e++;
            while (ej < nb_ && !kb[ej]) ej++;
        }
        if (df.color) printf("\033[36m");
        int A = e - s, Bn = ej - sj;
        printf("@@ -%d", A ? s + 1 : s);
        if (A != 1) printf(",%d", A);
        printf(" +%d", Bn ? sj + 1 : sj);
        if (Bn != 1) printf(",%d", Bn);
        printf(" @@%s\n", df.color ? "\033[0m" : "");
        int x = s, y = sj;
        while (x < e || y < ej) {
            if (x < e && !ka[x]) {
                dl('-', &la[x], ea && x == na - 1);
                x++;
            } else if (y < ej && !kb[y]) {
                dl('+', &lb[y], eb && y == nb_ - 1);
                y++;
            } else {
                dl(' ', &la[x], ea && x == na - 1);
                x++;
                y++;
            }
        }
        i = e;
        j = ej;
    }

out:
    for (int k = 0; k < na; k++) free(la[k].s);
    for (int k = 0; k < nb_; k++) free(lb[k].s);
    free(la);
    free(lb);
    free(ha);
    free(hb);
    free(ka);
    free(kb);
    return r;
}

static int cstr(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int dir_names(const char *p, char ***o) {
    DIR *d = opendir(p);
    struct dirent *e;
    int n = 0;
    *o = NULL;
    if (!d) return 0;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            *o = xrealloc(*o, (n + 1) * sizeof(char *));
            (*o)[n++] = xstrdup(e->d_name);
        }
    closedir(d);
    qsort(*o, n, sizeof(char *), cstr);
    return n;
}

static int diff_dirs(const char *a, const char *b, int top) {
    char **x, **y;
    int n = dir_names(a, &x), m = dir_names(b, &y), i = 0, j = 0, r = 0;
    while (i < n || j < m) {
        int c = i >= n ? 1 : j >= m ? -1 : strcmp(x[i], y[j]);
        const char *nm = c <= 0 ? x[i] : y[j];
        char *p = joinpath(a, nm), *q = joinpath(b, nm);
        struct stat s, t;
        int d1 = !stat(p, &s) && S_ISDIR(s.st_mode), d2 = !stat(q, &t) && S_ISDIR(t.st_mode);
        if (c && !df.N) {
            printf("Only in %s: %s\n", c < 0 ? a : b, nm);
            r = 1;
        } else if (d1 || d2) {
            if (df.r) r |= diff_dirs(p, q, 0);
            else if (top && !c) printf("Common subdirectories: %s and %s\n", p, q);
        } else {
            char ti[2 * PATH_MAX];
            snprintf(ti, sizeof(ti), "diff %s%s %s", df.u ? "-ru " : "-r ", p, q);
            r |= diff_files(p, q, ti);
        }
        if (c <= 0) i++;
        if (c >= 0) j++;
        free(p);
        free(q);
    }
    return r;
}

int diff_main(int argc, char **argv) {
    static const struct option L[] = { { "unified", 2, 0, 'U' }, { "brief", 0, 0, 'q' }, { "recursive", 0, 0, 'r' },
        { "new-file", 0, 0, 'N' }, { "ignore-space-change", 0, 0, 'b' }, { "ignore-all-space", 0, 0, 'w' },
        { "ignore-case", 0, 0, 'i' }, { "report-identical-files", 0, 0, 's' }, { "color", 2, 0, 1 }, { 0 } };
    int o;
    df.ctx = 3;
    while ((o = getopt_long(argc, argv, "uU:qrNbwiBsaptT0123456789", L, NULL)) != -1) switch (o) {
        case '0' ... '9': {
            static int dig;
            df.ctx = dig ? df.ctx * 10 + o - '0' : o - '0';
            dig = 1;
            break;
        }
        case 'u': df.u = 1; break;
        case 'B': df.B = 1; break;
        case 't':
        case 'T': break;
        case 'U':
            df.u = 1;
            if (optarg) df.ctx = atoi(optarg);
            break;
        case 'q': df.q = 1; break;
        case 'r': df.r = 1; break;
        case 'N': df.N = 1; break;
        case 'b': df.b = 1; break;
        case 'w': df.w = 1; break;
        case 'i': df.i = 1; break;
        case 's': df.s = 1; break;
        case 1:
            df.color = !optarg || strcmp(optarg, "never");
            if (optarg && !strcmp(optarg, "auto")) df.color = isatty(1);
            break;
        case 'a':
        case 'p': break;
        default: return usage();
        }
    if (argc - optind != 2) return usage();
    struct stat s, t;
    const char *a = argv[optind], *b = argv[optind + 1];
    int d1 = !stat(a, &s) && S_ISDIR(s.st_mode), d2 = !stat(b, &t) && S_ISDIR(t.st_mode);
    if (d1 && d2) return diff_dirs(a, b, 1);
    if (d1) return diff_files(joinpath(a, basename_of(b)), b, NULL);
    if (d2) return diff_files(a, joinpath(b, basename_of(a)), NULL);
    return diff_files(a, b, NULL);
}

// ---- xargs, dumps, less -------------------------------------------------------------------------
static int xrun(char **v, int trace, int *live, int par) {
    int st, r = 0;
    if (trace) {
        for (char **p = v; *p; p++) fprintf(stderr, p == v ? "%s" : " %s", *p);
        fputc('\n', stderr);
    }
    fflush(stdout);
    while (*live >= par) {
        if (wait(&st) > 0) {
            (*live)--;
            r |= !WIFEXITED(st) || WEXITSTATUS(st);
        } else break;
    }
    pid_t p = fork();
    if (!p) {
        int n = open("/dev/null", O_RDONLY);
        dup2(n, 0);
        execvp(v[0], v);
        warn("%s", v[0]);
        _exit(errno == ENOENT ? 127 : 126);
    }
    (*live)++;
    if (par == 1) {
        while (waitpid(p, &st, 0) < 0 && errno == EINTR);
        (*live)--;
        r |= WIFEXITED(st) ? WEXITSTATUS(st) >= 126 ? WEXITSTATUS(st) : WEXITSTATUS(st) ? 123 : 0 : 125;
    }
    return r;
}

int xargs_main(int argc, char **argv) {
    int o, n = 0, z = 0, r0 = 0, t = 0, P = 1, L = 0, d = -1, s = 100000;
    char *I = NULL;
    FILE *in = stdin;
    static const struct option l[] = { { "null", 0, 0, '0' }, { "no-run-if-empty", 0, 0, 'r' },
        { "max-args", 1, 0, 'n' }, { "max-procs", 1, 0, 'P' }, { "delimiter", 1, 0, 'd' }, { "arg-file", 1, 0, 'a' },
        { 0 } };
    while ((o = getopt_long(argc, argv, "+n:0rtP:I:L:d:s:a:x", l, NULL)) != -1) switch (o) {
        case 'n': n = atoi(optarg); break;
        case '0': d = 0; break;
        case 'r': r0 = 1; break;
        case 't': t = 1; break;
        case 'P':
            P = atoi(optarg);
            if (P < 1) P = 64;
            break;
        case 'I': I = optarg; break;
        case 'L': L = atoi(optarg); break;
        case 'd': d = optarg[0] == '\\' ? optarg[1] == 'n' ? '\n' : optarg[1] == 't' ? '\t' : 0 : (u8)*optarg; break;
        case 's': s = atoi(optarg); break;
        case 'a':
            if (!(in = open_in(optarg))) return 1;
            break;
        case 'x': break;
        default: return usage();
        }
    (void)z;
    static char *def[] = { "echo" };
    char **cv = optind < argc ? argv + optind : def;
    int cn = optind < argc ? argc - optind : 1, c = cn, cap = 64, live = 0, ret = 0, st, ran = 0, lines = 0;
    char **v = xmalloc(cap * sizeof(char *));
    memcpy(v, cv, MIN(cn, 60) * sizeof(char *));
    if (cn > 60) {
        v = xrealloc(v, (cap = cn + 64) * sizeof(char *));
        memcpy(v, cv, cn * sizeof(char *));
    }
    size_t sz = 0;
    for (;;) {
        char *w = NULL;
        size_t wn = 0, wc = 0;
        int ch, got = 0, eol = 0;
        if (d >= 0 || I) {
            ssize_t k = getdelim(&w, &wc, d >= 0 ? d : '\n', in);
            if (k > 0) {
                if ((u8)w[k - 1] == (d >= 0 ? d : '\n')) w[--k] = 0;
                got = 1;
                char *x = w;
                if (I && d < 0)
                    while (isblank((u8)*x)) x++;
                if (I && !*x) {
                    free(w);
                    continue;
                }
                if (x != w) memmove(w, x, strlen(x) + 1);
            }
        } else {
            while ((ch = getc(in)) != EOF && isspace(ch))
                if (ch == '\n' && L && c > cn) {
                    eol = 1;
                    break;
                }
            char q = 0;
            while (!eol && ch != EOF && (q || !isspace(ch))) {
                got = 1;
                if (wn + 2 > wc) w = xrealloc(w, wc = wc * 2 + 64);
                if (q) {
                    if (ch == q) q = 0;
                    else w[wn++] = ch;
                } else if (ch == '\'' || ch == '"') q = ch;
                else if (ch == '\\') {
                    ch = getc(in);
                    if (ch != EOF) w[wn++] = ch;
                } else w[wn++] = ch;
                ch = getc(in);
            }
            if (q) {
                warnx("a quote is not closed; option -0 takes text as it is");
                while (wait(&st) > 0);
                return 1;
            }
            if (got) w[wn] = 0;
            if (ch == '\n' && got) lines++;
        }
        if (I && got) {
            char **u = xmalloc((cn + 1) * sizeof(char *));
            for (int i = 0; i < cn; i++) {
                const char *a = cv[i], *h;
                size_t il = strlen(I), l2 = strlen(w);
                char *x = xmalloc(strlen(a) * (l2 + 1) + 1), *y = x;
                while ((h = strstr(a, I))) {
                    memcpy(y, a, h - a);
                    y += h - a;
                    memcpy(y, w, l2);
                    y += l2;
                    a = h + il;
                }
                strcpy(y, a);
                u[i] = x;
            }
            u[cn] = NULL;
            int q = xrun(u, t, &live, P);
            if (q) ret = q > 125 ? q : 123;
            ran = 1;
            for (int i = 0; i < cn; i++) free(u[i]);
            free(u);
            free(w);
            continue;
        }
        if (got) {
            if (c + 2 > cap) v = xrealloc(v, (cap *= 2) * sizeof(char *));
            v[c++] = w;
            sz += strlen(w) + 1;
        }
        int full = c > cn && ((n && c - cn >= n) || (L && lines >= L) || (int)sz >= s);
        if (full || (!got && !eol)) {
            if (c > cn || (!ran && !r0 && !I)) {
                v[c] = NULL;
                int q = xrun(v, t, &live, P);
                if (q) ret = q > 125 ? q : 123;
                ran = 1;
                for (int i = cn; i < c; i++) free(v[i]);
                c = cn;
                sz = 0;
                lines = 0;
            }
        }
        if (!got && !eol) break;
    }
    while (wait(&st) > 0)
        if (!WIFEXITED(st) || WEXITSTATUS(st)) ret = 123;
    return ret;
}

int od_main(int argc, char **argv) {
    int o, v = 0, xxd = !strcmp(prog, "xxd"), hexd = !strcmp(prog, "hexdump"), W = 16, asc = 0, grp = 2, bare = 0,
           rv = 0, upc = 0;
    char A = 'o', ty = 'o';
    int sz = 2;
    long long N = -1, j = 0;
    if (hexd) {
        A = 'x';
        ty = 'x';
    }
    if (xxd) {
        while ((o = getopt(argc, argv, "pl:s:c:g:ruib")) != -1) switch (o) {
            case 'p': bare = 1; break;
            case 'l': N = parse_size(optarg); break;
            case 's': j = parse_size(optarg); break;
            case 'c': W = atoi(optarg); break;
            case 'g': grp = atoi(optarg); break;
            case 'r': rv = 1; break;
            case 'u': upc = 1; break;
            default: return usage();
            }
        FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
        if (!f || W < 1 || W > 256) return 1;
        int c, col = 0;
        if (grp < 1) grp = W;
        if (rv) {
            char *l = NULL;
            size_t cap = 0;
            ssize_t n;
            while ((n = get(f, &l, &cap, 0)) > 0) {
                char *p = l;
                if (!bare) {
                    p = strchr(l, ':');
                    if (!p) continue;
                    p++;
                }
                int cnt = 0;
                while (*p) {
                    while (!bare && *p == ' ' && p[1] != ' ') p++;
                    if (!isxdigit((u8)*p) || !isxdigit((u8)p[1])) {
                        if (bare && isspace((u8)*p)) {
                            p++;
                            continue;
                        }
                        break;
                    }
                    char h[3] = { p[0], p[1], 0 };
                    putchar(strtol(h, NULL, 16));
                    p += 2;
                    if (++cnt == 256) break;
                }
            }
            return 0;
        }
        if (bare) {
            if (W == 16) W = 30;
            for (long long k = 0; k < j; k++) getc(f);
            while ((N < 0 || N-- > 0) && (c = getc(f)) != EOF) {
                printf(upc ? "%02X" : "%02x", c);
                if (++col == W) {
                    putchar('\n');
                    col = 0;
                }
            }
            if (col) putchar('\n');
            return 0;
        }
        u8 b[256];
        long long off = j;
        for (long long k = 0; k < j; k++)
            if (getc(f) == EOF) break;
        for (;;) {
            int n = N >= 0 && N < W ? N : W;
            n = fread(b, 1, n, f);
            if (n <= 0) return 0;
            if (N >= 0) N -= n;
            int k = printf("%08llx:", off), full = k + W * 2 + (W + grp - 1) / grp + 2;
            for (int i = 0; i < n; i++) {
                if (i % grp == 0) {
                    putchar(' ');
                    k++;
                }
                k += printf(upc ? "%02X" : "%02x", b[i]);
            }
            printf("%*s", full - k, "");
            for (int i = 0; i < n; i++) putchar(b[i] >= 32 && b[i] < 127 ? b[i] : '.');
            putchar('\n');
            off += n;
        }
    }
    while ((o = getopt(argc, argv, "A:t:N:j:vbcdoxCin:s:w::p")) != -1) switch (o) {
        case 'A': A = *optarg; break;
        case 't': {
            ty = *optarg;
            char *e = optarg + 1;
            sz = isdigit((u8)*e) ? strtol(e, &e, 10) : ty == 'c' || ty == 'a' ? 1 : 4;
            if (*e == 'C') {
                sz = 1;
                e++;
            } else if (*e == 'S') {
                sz = 2;
                e++;
            } else if (*e == 'I') {
                sz = 4;
                e++;
            } else if (*e == 'L') {
                sz = 8;
                e++;
            }
            asc = *e == 'z';
            if (ty == 'c' || ty == 'a') {
                ty = 'c';
                sz = 1;
            }
            if (sz != 1 && sz != 2 && sz != 4 && sz != 8) sz = 1;
            break;
        }
        case 'i':
            ty = 'd';
            sz = 4;
            break;
        case 'n':
        case 'N': N = parse_size(optarg); break;
        case 's':
        case 'j': j = parse_size(optarg ? optarg : "0"); break;
        case 'v': v = 1; break;
        case 'b':
            ty = 'o';
            sz = 1;
            break;
        case 'c':
            ty = 'c';
            sz = 1;
            break;
        case 'd':
            ty = 'u';
            sz = 2;
            break;
        case 'o':
            ty = 'o';
            sz = 2;
            break;
        case 'x':
            ty = 'x';
            sz = 2;
            break;
        case 'C':
            ty = 'C';
            sz = 1;
            break;
        case 'w':
            if (optarg) W = atoi(optarg);
            break;
        case 'p': ty = 'p'; break;
        default: return usage();
        }
    FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
    if (!f || W < 1 || W > 256) return 1;
    for (long long k = 0; k < j; k++)
        if (getc(f) == EOF) break;
    u8 b[256], p[256];
    long long off = j;
    int star = 0, first = 1;
    for (;;) {
        int n = N >= 0 && N < W ? N : W;
        n = fread(b, 1, n, f);
        if (N >= 0) N -= n;
        if (n <= 0) break;
        if (ty == 'p') {
            for (int i = 0; i < n; i++) printf("%02x", b[i]);
            putchar('\n');
            continue;
        }
        if (!v && !first && n == W && !memcmp(b, p, W)) {
            if (!star) puts("*");
            star = 1;
            off += n;
            continue;
        }
        star = first = 0;
        memcpy(p, b, n);
        if (ty == 'C') {
            printf("%08llx ", off);
            for (int i = 0; i < W; i++) {
                if (i == 8) putchar(' ');
                if (i < n) printf(" %02x", b[i]);
                else printf("   ");
            }
            printf("  |");
            for (int i = 0; i < n; i++) putchar(b[i] >= 32 && b[i] < 127 ? b[i] : '.');
            puts("|");
            off += n;
            continue;
        }
        if (A != 'n') printf(hexd ? "%07llx" : A == 'x' ? "%06llx" : A == 'd' ? "%07lld" : "%07llo", off);
        int len = 0;
        for (int i = 0; i < n; i += sz) {
            u64 x = 0;
            memcpy(&x, b + i, MIN(sz, n - i));
            if (ty == 'c') {
                const char *e = "\0\a\b\t\n\v\f\r", *nm[] = { "\\0", "\\a", "\\b", "\\t", "\\n", "\\v", "\\f", "\\r" };
                int k = 0;
                for (; k < 8; k++)
                    if ((u8)e[k] == x) break;
                if (k < 8) printf("  %s", nm[k]);
                else if (x >= 32 && x < 127) printf("   %c", (int)x);
                else printf(" %03o", (int)x);
            } else if (ty == 'x') len = printf(" %0*llx", sz * 2, (unsigned long long)x);
            else if (ty == 'u') {
                static const int w[] = { 0, 3, 5, 0, 10, 0, 0, 0, 20 };
                len = printf(" %*llu", w[sz], (unsigned long long)x);
            } else if (ty == 'd') {
                static const int w[] = { 0, 4, 6, 0, 11, 0, 0, 0, 20 };
                long long y = sz == 1 ? (i8)x : sz == 2 ? (i16)x : sz == 4 ? (i32)x : (i64)x;
                len = printf(" %*lld", w[sz], y);
            } else {
                static const int w[] = { 0, 3, 6, 0, 11, 0, 0, 0, 22 };
                len = printf(" %0*llo", w[sz], (unsigned long long)x);
            }
        }
        if (asc) {
            for (int i = (n + sz - 1) / sz; i < W / sz; i++) printf("%*s", len, "");
            printf("  >");
            for (int i = 0; i < n; i++) putchar(b[i] >= 32 && b[i] < 127 ? b[i] : '.');
            putchar('<');
        }
        if (hexd && ty != 'c')
            for (int i = (n + sz - 1) / sz; i < W / sz; i++) printf("%*s", len, "");
        putchar('\n');
        off += n;
    }
    if (ty == 'C') {
        if (off > j) printf("%08llx\n", off);
    } else if (hexd) printf("%07llx\n", off);
    else if (A != 'n' && ty != 'p') printf(A == 'x' ? "%06llx\n" : A == 'd' ? "%07lld\n" : "%07llo\n", off);
    return 0;
}

static int st_n = 4;

static int strings_one(FILE *f, const char *name) {
    (void)name;
    char b[4096];
    int n = 0, c;
    while ((c = getc(f)) != EOF || n) {
        if (c != EOF && ((c >= 32 && c < 127) || c == '\t')) {
            b[n++] = c;
            if (n < 4095) continue;
        }
        if (n >= st_n) printf("%.*s\n", n, b);
        n = 0;
        if (c == EOF) break;
    }
    return 0;
}

int strings_main(int argc, char **argv) {
    int o;
    while ((o = getopt(argc, argv, "an:t:")) != -1)
        if (o == 'n') st_n = atoi(optarg);
        else if (o == '?') return usage();
    return each_file(argc - optind, argv + optind, strings_one);
}

int base64_main(int argc, char **argv) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int o, d = 0, w = 76;
    static const struct option L[] = { { "decode", 0, 0, 'd' }, { "wrap", 1, 0, 'w' }, { 0 } };
    while ((o = getopt_long(argc, argv, "dDw:i", L, NULL)) != -1)
        if (o == 'd' || o == 'D') d = 1;
        else if (o == 'w') w = atoi(optarg);
        else if (o != 'i') return usage();
    FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
    if (!f) return 1;
    if (d) {
        u32 v = 0;
        int n = 0, c;
        while ((c = getc(f)) != EOF) {
            if (isspace(c)) continue;
            if (c == '=') break;
            const char *p = strchr(T, c);
            if (!p || !c) return warnx("the input is not base64");
            v = v << 6 | (u32)(p - T);
            if (++n == 4) {
                putchar(v >> 16);
                putchar(v >> 8);
                putchar(v);
                n = 0;
                v = 0;
            }
        }
        if (n == 3) {
            putchar(v >> 10);
            putchar(v >> 2);
        } else if (n == 2) putchar(v >> 4);
        return n == 1 ? warnx("the input is cut off") : 0;
    }
    u8 b[3];
    int n, col = 0;
    while ((n = fread(b, 1, 3, f)) > 0) {
        char q[4] = { T[b[0] >> 2], T[(b[0] & 3) << 4 | (n > 1 ? b[1] >> 4 : 0)],
            n > 1 ? T[(b[1] & 15) << 2 | (n > 2 ? b[2] >> 6 : 0)] : '=', n > 2 ? T[b[2] & 63] : '=' };
        for (int i = 0; i < 4; i++) {
            putchar(q[i]);
            if (w && ++col == w) {
                putchar('\n');
                col = 0;
            }
        }
    }
    if (col) putchar('\n');
    return 0;
}

static int shown_rows(const char *s, int W) {
    int w = 0;
    for (; *s; s++) {
        if (*s == 27) {
            while (*s && !isalpha((u8)*s)) s++;
            if (!*s) break;
        } else if (*s == '\t') w = w / 8 * 8 + 8;
        else if ((*s & 0xC0) != 0x80) w++;
    }
    return MAX(1, (w + W - 1) / W);
}

// shows lines page by page; fit: no pages when all fit on the screen; tty: the keys do not come from standard input
static int pages(struct line *l, int n, const char *title, int fit, int stay, int tty) {
    if (fit) {
        int rows = 0, w = term_width(), h = term_height();
        for (int i = 0; i < n && rows < h; i++) rows += shown_rows(l[i].s, w);
        if (rows < h) {
            for (int i = 0; i < n; i++) puts(l[i].s);
            return 0;
        }
    }
    struct {
        int line;
        char *s;
    } *r = NULL;
    int nr = 0, W = 0, H = 0, top = 0;
    char q[128] = "";
    if (tty) {
        int t = open("/dev/tty", O_RDWR);
        if (t >= 0) {
            dup2(t, 0);
            close(t);
        }
    }
    term_raw(1);
    if (!stay) printf("\033[?1049h");
    for (;;) {
        if (term_width() != W || term_height() != H) {
            W = term_width();
            H = term_height();
            int keep = nr ? r[MIN(top, nr - 1)].line : 0;
            for (int i = 0; i < nr; i++) free(r[i].s);
            nr = 0;
            for (int i = 0; i < n; i++) {
                char *s = l[i].s;
                do {
                    int w = 0;
                    char *e = s;
                    while (*e && w < W) {
                        if (*e == 27) {
                            while (*e && !isalpha((u8)*e)) e++;
                            if (*e) e++;
                            continue;
                        }
                        if (*e == '\t') {
                            if (w / 8 * 8 + 8 > W) break;
                            w = w / 8 * 8 + 8;
                        } else if (*e == 8 && e > s) w -= 1;
                        else w++;
                        e++;
                        while ((*e & 0xC0) == 0x80) e++;
                    }
                    r = xrealloc(r, (nr + 1) * sizeof(*r));
                    r[nr].line = i;
                    r[nr].s = xmalloc(e - s + 1);
                    memcpy(r[nr].s, s, e - s);
                    r[nr++].s[e - s] = 0;
                    s = e;
                } while (*s);
            }
            top = 0;
            while (top < nr && r[top].line < keep) top++;
        }
        top = CLAMP(top, 0, MAX(nr - (H - 1), 0));
        printf("\033[H");
        for (int y = 0; y < H - 1; y++) {
            printf("\033[K");
            if (top + y < nr) {
                const char *s = r[top + y].s, *m;
                while (*q && (m = strcasestr(s, q))) {
                    printf("%.*s\033[7m%.*s\033[0m", (int)(m - s), s, (int)strlen(q), m);
                    s = m + strlen(q);
                }
                fputs(s, stdout);
            } else printf("\033[34m~\033[0m");
            printf("\r\n");
        }
        int pct = nr <= H - 1 ? 100 : (top + H - 1) * 100 / nr;
        printf("\033[K\033[7m %s  %d%%  \033[0m q quit  / search  n next", title, pct);
        fflush(stdout);
        int k = read_key(-1);
        if (k == 'q' || k == 3 || k == K_EOF) break;
        switch (k) {
        case K_DOWN:
        case 'j':
        case 13: top++; break;
        case K_UP:
        case 'k': top--; break;
        case K_PGDN:
        case ' ':
        case 'f': top += H - 2; break;
        case K_PGUP:
        case 'b': top -= H - 2; break;
        case K_HOME:
        case 'g': top = 0; break;
        case K_END:
        case 'G': top = nr; break;
        case 'd': top += H / 2; break;
        case 'u': top -= H / 2; break;
        case '/': {
            int m = 0;
            *q = 0;
            for (;;) {
                printf("\r\033[K/%s", q);
                fflush(stdout);
                int c = read_key(-1);
                if (c == 13 || c == K_EOF) break;
                if (c == 27) {
                    *q = 0;
                    break;
                }
                if (c == 127 || c == 8) {
                    if (m) q[--m] = 0;
                } else if (c >= 32 && c < 256 && m < 126) {
                    q[m++] = c;
                    q[m] = 0;
                }
            }
        } /* fall through */
        case 'n':
            if (*q)
                for (int i = top + (k == 'n'); i < nr; i++)
                    if (strcasestr(r[i].s, q)) {
                        top = i;
                        break;
                    }
            break;
        case 'N':
            if (*q)
                for (int i = top - 1; i >= 0; i--)
                    if (strcasestr(r[i].s, q)) {
                        top = i;
                        break;
                    }
            break;
        }
    }
    printf(stay ? "\r\033[K" : "\033[?1049l");
    term_raw(0);
    return 0;
}

int page_text(FILE *f, const char *title) {
    int n;
    struct line *l = slurp_lines(f, &n, 0);
    return pages(l, n, title, 1, 0, 0);
}

int less_main(int argc, char **argv) {
    // git and others ask through LESS: F = no pager for a short text, X = leave the text on the screen
    const char *env = getenv("LESS");
    int fit = env && strchr(env, 'F'), stay = env && strchr(env, 'X');
    int o;
    while ((o = getopt(argc, argv, "RFXSNinme")) != -1)
        if (o == '?') return usage();
        else if (o == 'F') fit = 1;
        else if (o == 'X') stay = 1;
    FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
    if (!f) return 1;
    if (!isatty(1)) return copy_fd(fileno(f), 1) ? 1 : 0;
    if (f == stdin && isatty(0)) return usage();
    int n;
    struct line *l = slurp_lines(f, &n, 0);
    return pages(l, n, optind < argc ? argv[optind] : "standard input", fit, stay, f == stdin);
}
