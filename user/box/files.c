// SPDX-License-Identifier: GPL-3.0-or-later
// Commands that work on files and directories.
#include "box.h"
#include <libgen.h>
#include <sys/mman.h>

// ---- ls -----------------------------------------------------------------------------------------
struct ent {
    char *name;
    struct stat st;
    char *link;
    int link_ok;
};

static struct {
    int l, a, A, one, h, R, d, t, S, r, i, F, color, n, U, g, x, p, m, Q, s, v, X
    , L, G;
    const char *ts;
} lo;

static int ls_cmp(const void *pa, const void *pb) {
    const struct ent *a = pa, *b = pb;
    int r = 0;
    if (lo.t)
        r = a->st.st_mtim.tv_sec != b->st.st_mtim.tv_sec    ? (a->st.st_mtim.tv_sec < b->st.st_mtim.tv_sec ? 1 : -1)
            : a->st.st_mtim.tv_nsec < b->st.st_mtim.tv_nsec ? 1
            : a->st.st_mtim.tv_nsec > b->st.st_mtim.tv_nsec ? -1
                                                            : 0;
    if (lo.S) r = a->st.st_size < b->st.st_size ? 1 : a->st.st_size > b->st.st_size ? -1 : 0;
    if (lo.X) {
        const char *x = strrchr(a->name, '.'), *y = strrchr(b->name, '.');
        r = strcmp(x ? x : "", y ? y : "");
    }
    if (lo.v) r = vercmp(a->name, b->name);
    if (!r) r = strcmp(a->name, b->name);
    return lo.r ? -r : r;
}

static int utf8_width(const char *s) {
    int w = 0;
    for (; *s; s++) w += (*s & 0xC0) != 0x80;
    return w;
}

static const char *color_of(const struct ent *e) {
    mode_t m = e->st.st_mode;
    const char *x;
    if (S_ISDIR(m)) return "1;34";
    if (S_ISLNK(m)) return e->link_ok ? "36" : "31";
    if (S_ISCHR(m) || S_ISBLK(m)) return "33";
    if (S_ISFIFO(m) || S_ISSOCK(m)) return "35";
    if (m & 0111) return "32";
    if ((x = strrchr(e->name, '.'))) {
        if (strstr(".png.jpg.jpeg.gif.bmp.webp.svg.mp4.avi.mpg.mkv.mp3.wav.flac.ogg.", x)) return "35";
        if (strstr(".zip.tar.gz.tgz.xz.zst.bz2.iso.img.7z.", x)) return "31";
    }
    return NULL;
}

static void ls_name(const struct ent *e) {
    const char *c = lo.color ? color_of(e) : NULL;
    mode_t m = e->st.st_mode;
    if (c) printf("\033[%sm%s\033[0m", c, e->name);
    else printf(lo.Q ? "\"%s\"" : "%s", e->name);
    if (lo.p && S_ISDIR(m)) putchar('/');
    if (lo.F) {
        if (S_ISDIR(m)) putchar('/');
        else if (S_ISLNK(m) && !lo.l) putchar('@');
        else if (S_ISFIFO(m)) putchar('|');
        else if (S_ISSOCK(m)) putchar('=');
        else if (S_ISREG(m) && (m & 0111)) putchar('*');
    }
}

static void ls_show(struct ent *e, int n) {
    if (!lo.U && n) qsort(e, n, sizeof(*e), ls_cmp);
    if (lo.m) {
        int W = term_width(), pos = 0;
        for (int i = 0; i < n; i++) {
            int k = utf8_width(e[i].name) + (lo.Q ? 2 : 0);
            if (i) {
                if (pos + k + 2 < W) {
                    fputs(", ", stdout);
                    pos += 2;
                } else {
                    fputs(",\n", stdout);
                    pos = 0;
                }
            }
            ls_name(&e[i]);
            pos += k;
        }
        if (n) putchar('\n');
        return;
    }
    if (lo.l) {
        int wl = 1, wu = 1, wg = 1, ws = 1;
        char b[32], m[12], t[64];
        time_t now = time(NULL);
        for (int i = 0; i < n; i++) {
            struct stat *s = &e[i].st;
            wl = MAX(wl, snprintf(NULL, 0, "%lu", (long)s->st_nlink));
            wu = MAX(wu, lo.n ? snprintf(NULL, 0, "%u", s->st_uid) : (int)strlen(user_name(s->st_uid)));
            wg = MAX(wg, lo.n ? snprintf(NULL, 0, "%u", s->st_gid) : (int)strlen(group_name(s->st_gid)));
            ws = MAX(ws,
                S_ISCHR(s->st_mode) || S_ISBLK(s->st_mode)
                    ? snprintf(NULL, 0, "%u, %u", major(s->st_rdev), minor(s->st_rdev))
                    : lo.h ? (int)strlen(human(s->st_size, b))
                           : snprintf(NULL, 0, "%lld", (long long)s->st_size));
        }
        for (int i = 0; i < n; i++) {
            struct stat *s = &e[i].st;
            if (lo.i) printf("%8lu ", (long)s->st_ino);
            if (lo.s) printf("%4lld ", (long long)s->st_blocks / 2);
            printf("%s %*lu ", mode_str(s->st_mode, m), wl, (long)s->st_nlink);
            if (lo.n) printf("%-*u %-*u ", wu, s->st_uid, wg, s->st_gid);
            else {
                if (!lo.g) printf("%-*s ", wu, user_name(s->st_uid));
                if (!lo.G) printf("%-*s ", wg, group_name(s->st_gid));
            }
            if (S_ISCHR(s->st_mode) || S_ISBLK(s->st_mode)) {
                snprintf(t, sizeof(t), "%u, %u", major(s->st_rdev), minor(s->st_rdev));
                printf("%*s ", ws, t);
            } else if (lo.h) printf("%*s ", ws, human(s->st_size, b));
            else printf("%*lld ", ws, (long long)s->st_size);
            strftime(t, sizeof(t),
                lo.ts                                                          ? lo.ts
                    : s->st_mtime > now + 3600 || s->st_mtime < now - 15552000 ? "%b %e  %Y"
                                                                               : "%b %e %H:%M",
                localtime(&s->st_mtime));
            printf("%s ", t);
            ls_name(&e[i]);
            if (e[i].link) printf(" -> %s", e[i].link);
            putchar('\n');
        }
        return;
    }
    if (lo.one) {
        for (int i = 0; i < n; i++) {
            if (lo.i) printf("%8lu ", (long)e[i].st.st_ino);
            if (lo.s) printf("%lld ", (long long)e[i].st.st_blocks / 2);
            ls_name(&e[i]);
            putchar('\n');
        }
        return;
    }
    if (!n) return;
    int W = term_width(), rows = 1;
    int *cw = xmalloc(sizeof(int) * (n + 1)), *w = xmalloc(sizeof(int) * n),
        extra = (lo.F || lo.p ? 1 : 0) + (lo.i ? 9 : 0) + (lo.s ? 6 : 0) + (lo.Q ? 2 : 0);
    for (int i = 0; i < n; i++) w[i] = utf8_width(e[i].name) + extra;
    for (;; rows++) {
        int cols = (n + rows - 1) / rows, tot = 0;
        for (int c = 0; c < cols; c++) {
            cw[c] = 0;
            for (int r = 0; r < rows && c * rows + r < n; r++) cw[c] = MAX(cw[c], w[c * rows + r]);
            tot += cw[c] + 2;
        }
        if (tot - 2 <= W || rows >= n) break;
    }
    for (int r = 0; r < rows; r++) {
        for (int i = r; i < n; i += rows) {
            if (lo.i) printf("%8lu ", (long)e[i].st.st_ino);
            if (lo.s) printf("%5lld ", (long long)e[i].st.st_blocks / 2);
            ls_name(&e[i]);
            mode_t q = e[i].st.st_mode;
            if (i + rows < n)
                printf("%*s",
                    cw[i / rows] - w[i] + 2 +
                        ((lo.F || lo.p) &&
                            !(S_ISDIR(q) || (lo.F && (S_ISLNK(q) || S_ISFIFO(q) || S_ISSOCK(q) || (q & 0111))))),
                    "");
        }
        putchar('\n');
    }
    free(cw);
    free(w);
}

static int ls_stat(const char *dir, const char *name, struct ent *e) {
    char *p = dir ? joinpath(dir, name) : xstrdup(name);
    memset(e, 0, sizeof(*e));
    int r = lo.L ? stat(p, &e->st) && lstat(p, &e->st) : lstat(p, &e->st);
    if (r) {
        warn("%s", p);
        free(p);
        return -1;
    }
    e->name = xstrdup(name);
    if (S_ISLNK(e->st.st_mode)) {
        char b[PATH_MAX];
        ssize_t n = readlink(p, b, sizeof(b) - 1);
        struct stat t;
        if (n >= 0) {
            b[n] = 0;
            if (lo.l) e->link = xstrdup(b);
        }
        e->link_ok = !stat(p, &t);
        if (!dir && !lo.l && !lo.d && e->link_ok && S_ISDIR(t.st_mode)) e->st = t;
    }
    free(p);
    return 0;
}

static void ls_dir(const char *p, int title) {
    DIR *d = opendir(p);
    struct dirent *x;
    struct ent *e = NULL;
    int n = 0, cap = 0;
    if (!d) {
        warn("%s", p);
        return;
    }
    while ((x = readdir(d))) {
        if (*x->d_name == '.' && !lo.a && !(lo.A && strcmp(x->d_name, ".") && strcmp(x->d_name, ".."))) continue;
        if (n == cap) e = xrealloc(e, (cap = cap * 2 + 64) * sizeof(*e));
        if (!ls_stat(p, x->d_name, &e[n])) n++;
    }
    closedir(d);
    static int any;
    if (title) printf("%s%s:\n", any ? "\n" : "", p);
    any = 1;
    if (lo.l || lo.s) {
        long long b = 0;
        for (int i = 0; i < n; i++) b += e[i].st.st_blocks / 2;
        char h[32];
        if (lo.h) printf("total %s\n", human(b * 1024, h));
        else printf("total %lld\n", b);
    }
    ls_show(e, n);
    if (lo.R)
        for (int i = 0; i < n; i++)
            if (S_ISDIR(e[i].st.st_mode) && strcmp(e[i].name, ".") && strcmp(e[i].name, "..")) {
                char *s = joinpath(p, e[i].name);
                ls_dir(s, 1);
                free(s);
            }
    for (int i = 0; i < n; i++) {
        free(e[i].name);
        free(e[i].link);
    }
    free(e);
}

int ls_main(int argc, char **argv) {
    static const struct option L[] = { { "color", 2, 0, 'c' }, { "all", 0, 0, 'a' }, { "almost-all", 0, 0, 'A' },
        { "human-readable", 0, 0, 'h' }, { "recursive", 0, 0, 'R' }, { "directory", 0, 0, 'd' },
        { "reverse", 0, 0, 'r' }, { "classify", 0, 0, 'F' }, { "time-style", 1, 0, 1 }, { "full-time", 0, 0, 2 },
        { "sort", 1, 0, 3 }, { "size", 0, 0, 's' }, { "quote-name", 0, 0, 'Q' }, { "dereference", 0, 0, 'L' },
        { "no-group", 0, 0, 'G' }, { "group-directories-first", 0, 0, 'N' }, { 0 } };
    int o, tty = isatty(1);
    while ((o = getopt_long(argc, argv, "laA1hRdtSrifFnUgoCxkcupsNmQvXLGq", L, NULL)) != -1) switch (o) {
        case 'p': lo.p = 1; break;
        case 'm': lo.m = 1; break;
        case 'Q': lo.Q = 1; break;
        case 's': lo.s = 1; break;
        case 'v': lo.v = 1; break;
        case 'X':
            lo.X
            = 1;
            break;
        case 'L': lo.L = 1; break;
        case 'G':
        case 'o':
            lo.G = 1;
            if (o == 'o') lo.l = 1;
            break;
        case 1:
            lo.ts = *optarg == '+'            ? optarg + 1
                : !strcmp(optarg, "full-iso") ? "%Y-%m-%d %H:%M:%S %z"
                : !strcmp(optarg, "iso")      ? "%m-%d %H:%M"
                : !strcmp(optarg, "long-iso") ? "%Y-%m-%d %H:%M"
                                              : NULL;
            break;
        case 2:
            lo.l = 1;
            lo.ts = "%Y-%m-%d %H:%M:%S %z";
            break;
        case 3:
            lo.t = !strcmp(optarg, "time");
            lo.S = !strcmp(optarg, "size");
            lo.X
            = !strcmp(optarg, "extension");
            lo.v = !strcmp(optarg, "version");
            lo.U = !strcmp(optarg, "none");
            break;
        case 'l': lo.l = 1; break;
        case 'a': lo.a = 1; break;
        case 'A': lo.A = 1; break;
        case '1': lo.one = 1; break;
        case 'h': lo.h = 1; break;
        case 'R': lo.R = 1; break;
        case 'd': lo.d = 1; break;
        case 't': lo.t = 1; break;
        case 'S': lo.S = 1; break;
        case 'r': lo.r = 1; break;
        case 'i': lo.i = 1; break;
        case 'F': lo.F = 1; break;
        case 'n': lo.n = lo.l = 1; break;
        case 'f':
        case 'U': lo.U = 1; break;
        case 'g': lo.l = lo.g = 1; break;
        case 'C':
        case 'x': tty = 1; break;
        case 'c':
            lo.color = optarg ? !strcmp(optarg, "always") || (!strcmp(optarg, "auto") && isatty(1)) : isatty(1);
            break;
        case '?': return usage();
        }
    if (!tty && !lo.l) lo.one = 1;
    int n = argc - optind;
    if (!n) {
        if (lo.d) {
            struct ent e;
            if (!ls_stat(NULL, ".", &e)) ls_show(&e, 1);
        } else ls_dir(".", lo.R);
        return failed;
    }
    struct ent *e = xmalloc(n * sizeof(*e));
    int f = 0;
    char **dirs = xmalloc(n * sizeof(char *));
    int nd = 0;
    for (int i = optind; i < argc; i++) {
        if (ls_stat(NULL, argv[i], &e[f])) {
            failed = 2;
            continue;
        }
        if (S_ISDIR(e[f].st.st_mode) && !lo.d) dirs[nd++] = argv[i];
        else f++;
    }
    if (f) ls_show(e, f);
    if (f && nd) putchar('\n');
    for (int i = 0; i < nd; i++) ls_dir(dirs[i], n > 1 || lo.R);
    return failed;
}

// ---- cp, mv, rm, ln, mkdir ----------------------------------------------------------------------
static struct {
    int r, p, f, i, v, u, n, P, L, T, s, l, par;
    const char *t;
} co;

static void copy_attr(const char *to, const struct stat *s) {
    struct timespec t[2] = { s->st_atim, s->st_mtim };
    if (lchown(to, s->st_uid, s->st_gid) && errno != EPERM) warn("%s", to);
    if (!S_ISLNK(s->st_mode)) chmod(to, s->st_mode & 07777);
    utimensat(AT_FDCWD, to, t, AT_SYMLINK_NOFOLLOW);
}

static int copy_one(const char *from, const char *to, int depth) {
    struct stat s, d;
    if ((co.P || (co.r && depth && !co.L)) ? lstat(from, &s) : stat(from, &s)) return warn("%s", from);
    int there = !((co.P || co.r) ? lstat(to, &d) : stat(to, &d));
    if (there && s.st_dev == d.st_dev && s.st_ino == d.st_ino) return warnx("%s and %s are the same file", from, to);
    if (S_ISDIR(s.st_mode)) {
        if (!co.r) return warnx("%s is a directory (use -r)", from);
        char rf[PATH_MAX], rt[PATH_MAX], *par = xstrdup(to);
        if (!depth && realpath(from, rf) && realpath(there ? to : dirname(par), rt)) {
            size_t l = strlen(rf);
            if (!strncmp(rf, rt, l) && (rt[l] == '/' || !rt[l]) && !there) {
                free(par);
                return warnx("cannot copy %s into itself", from);
            }
        }
        free(par);
        if (!there && mkdir(to, 0700)) return warn("%s", to);
        if (there && !S_ISDIR(d.st_mode)) return warnx("%s is not a directory", to);
        if (co.v) printf("'%s' -> '%s'\n", from, to);
        // the list is taken first: the copy may be inside this directory
        DIR *dir = opendir(from);
        if (!dir) return warn("%s", from);
        struct dirent *e;
        char **names = NULL;
        int n = 0;
        while ((e = readdir(dir)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                names = xrealloc(names, (n + 1) * sizeof(char *));
                names[n++] = xstrdup(e->d_name);
            }
        closedir(dir);
        int r = 0;
        for (int i = 0; i < n; i++) {
            char *a = joinpath(from, names[i]), *b = joinpath(to, names[i]);
            r |= copy_one(a, b, depth + 1);
            free(a);
            free(b);
            free(names[i]);
        }
        free(names);
        if (co.p) copy_attr(to, &s);
        else if (!there) {
            mode_t m = umask(0);
            umask(m);
            chmod(to, s.st_mode & 0777 & ~m);
        }
        return r;
    }
    if (there) {
        if (S_ISDIR(d.st_mode)) return warnx("cannot replace the directory %s with a file", to);
        if (co.n) return 0;
        if (co.u && d.st_mtime >= s.st_mtime) return 0;
        if (co.i && !ask("%s: replace '%s'? ", prog, to)) return 0;
    }
    if (co.v) printf("'%s' -> '%s'\n", from, to);
    if (co.l || co.s) {
        if (there && co.f) unlink(to);
        return (co.s ? symlink(from, to) : link(from, to)) ? warn("%s", to) : 0;
    }
    if (S_ISLNK(s.st_mode)) {
        char b[PATH_MAX];
        ssize_t n = readlink(from, b, sizeof(b) - 1);
        if (n < 0) return warn("%s", from);
        b[n] = 0;
        if (there) unlink(to);
        if (symlink(b, to)) return warn("%s", to);
        if (co.p) copy_attr(to, &s);
        return 0;
    }
    if (!S_ISREG(s.st_mode) && co.r) {
        if (there) unlink(to);
        if (mknod(to, s.st_mode, s.st_rdev)) return warn("%s", to);
        if (co.p) copy_attr(to, &s);
        return 0;
    }
    int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return warn("%s", from);
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, s.st_mode & 0777);
    if (out < 0 && there && co.f && !unlink(to))
        out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, s.st_mode & 0777);
    if (out < 0) {
        warn("%s", to);
        close(in);
        return 1;
    }
    int r = copy_fd(in, out);
    if (r) warn("%s", to);
    close(in);
    if (close(out) && !r) r = warn("%s", to);
    if (co.p) copy_attr(to, &s);
    return r != 0;
}

static int move_one(const char *from, const char *to, int depth) {
    struct stat d, s;
    (void)depth;
    if (lstat(from, &s)) return warn("%s", from);
    if (!lstat(to, &d)) {
        if (co.n) return 0;
        if (s.st_dev == d.st_dev && s.st_ino == d.st_ino && strcmp(from, to) && s.st_nlink == 1)
            return warnx("%s and %s are the same file", from, to);
        if (co.i && !ask("mv: replace '%s'? ", to)) return 0;
        if (S_ISDIR(d.st_mode) && !S_ISDIR(s.st_mode)) return warnx("cannot replace the directory %s with a file", to);
    }
    if (co.v) printf("renamed '%s' -> '%s'\n", from, to);
    if (!rename(from, to)) return 0;
    if (errno != EXDEV) return warn("cannot move %s to %s", from, to);
    // another file system: copy, then delete
    int v = co.v;
    co.r = co.p = co.P = co.f = 1;
    co.v = 0;
    int r = copy_one(from, to, 0);
    co.v = v;
    return r ? r : remove_tree(from, 1);
}

static int mkdirs(char *p, mode_t mode, int v);

static int to_target(int c, char **v, int (*fn)(const char *, const char *, int)) {
    struct stat s;
    const char *t = co.t ? co.t : c > 1 ? v[--c] : NULL;
    if (!t || c < 1) return usage();
    int dir = !stat(t, &s) && S_ISDIR(s.st_mode) && !co.T, r = 0;
    if (!dir && (c > 1 || co.par)) return warnx("%s is not a directory", t);
    for (int i = 0; i < c; i++) {
        size_t l = strlen(v[i]);
        while (l > 1 && v[i][l - 1] == '/') v[i][--l] = 0;
        if (dir && co.par) {
            char *p = joinpath(t, v[i] + (*v[i] == '/')), *q = xstrdup(p);
            mkdirs(dirname(q), 0777, 0);
            r |= fn(v[i], p, 0);
            free(p);
            free(q);
        } else if (dir) {
            char *p = joinpath(t, basename_of(v[i]));
            r |= fn(v[i], p, 0);
            free(p);
        } else r |= fn(v[i], t, 0);
    }
    return r;
}

static const struct option cpl[] = { { "recursive", 0, 0, 'r' }, { "archive", 0, 0, 'a' }, { "force", 0, 0, 'f' },
    { "interactive", 0, 0, 'i' }, { "verbose", 0, 0, 'v' }, { "update", 0, 0, 'u' }, { "no-clobber", 0, 0, 'n' },
    { "preserve", 2, 0, 'p' }, { "target-directory", 1, 0, 't' }, { "no-target-directory", 0, 0, 'T' },
    { "dereference", 0, 0, 'L' }, { "no-dereference", 0, 0, 'P' }, { "symbolic", 0, 0, 's' }, { "link", 0, 0, 'l' },
    { "reflink", 2, 0, 'q' }, { "sparse", 1, 0, 'q' }, { "parents", 0, 0, 1 }, { "remove-destination", 0, 0, 'f' },
    { 0 } };

int cp_main(int argc, char **argv) {
    int o;
    while ((o = getopt_long(argc, argv, "rRapfivunPdLHTlst:", cpl, NULL)) != -1) switch (o) {
        case 1: co.par = 1; break;
        case 'r':
        case 'R': co.r = 1; break;
        case 'a': co.r = co.p = co.P = 1; break;
        case 'p': co.p = 1; break;
        case 'f': co.f = 1; break;
        case 'i': co.i = 1; break;
        case 'v': co.v = 1; break;
        case 'u': co.u = 1; break;
        case 'n': co.n = 1; break;
        case 'P':
        case 'd': co.P = 1; break;
        case 'L':
            co.L = 1;
            co.P = 0;
            break;
        case 'H':
        case 'q': break;
        case 'T': co.T = 1; break;
        case 'l': co.l = 1; break;
        case 's': co.s = 1; break;
        case 't': co.t = optarg; break;
        default: return usage();
        }
    return to_target(argc - optind, argv + optind, copy_one);
}

int mv_main(int argc, char **argv) {
    int o;
    while ((o = getopt_long(argc, argv, "fivunTt:", cpl, NULL)) != -1) switch (o) {
        case 'f': co.i = co.n = 0; break;
        case 'i': co.i = 1; break;
        case 'v': co.v = 1; break;
        case 'u': break;
        case 'n': co.n = 1; break;
        case 'T': co.T = 1; break;
        case 't': co.t = optarg; break;
        default: return usage();
        }
    return to_target(argc - optind, argv + optind, move_one);
}

static struct {
    int r, f, i, v, d;
} ro;

int remove_tree(const char *p, int force) {
    struct stat s;
    if (lstat(p, &s)) return force && errno == ENOENT ? 0 : warn("%s", p);
    if (S_ISDIR(s.st_mode)) {
        if (!ro.r && !force) {
            if (ro.d) {
                if (rmdir(p)) return warn("%s", p);
                if (ro.v) printf("removed directory '%s'\n", p);
                return 0;
            }
            return warnx("%s is a directory (use -r)", p);
        }
        if (ro.i && !ask("rm: open the directory '%s'? ", p)) return 0;
        int r = 0;
        for (int again = 1; again;) {
            again = 0;
            DIR *d = opendir(p);
            if (!d) break;
            struct dirent *e;
            char *names[512];
            int n = 0;
            while (n < 512 && (e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names[n++] = xstrdup(e->d_name);
            closedir(d);
            for (int i = 0; i < n; i++) {
                char *q = joinpath(p, names[i]);
                r |= remove_tree(q, force);
                free(q);
                free(names[i]);
            }
            again = n == 512 && !r;
        }
        if (r || (ro.i && !ask("rm: remove the directory '%s'? ", p))) return r;
        if (rmdir(p)) return warn("%s", p);
        if (ro.v) printf("removed directory '%s'\n", p);
        return 0;
    } else {
        if (ro.i && !ask("rm: remove '%s'? ", p)) return 0;
        if (unlink(p)) return warn("%s", p);
    }
    if (ro.v) printf("removed '%s'\n", p);
    return 0;
}

int rm_main(int argc, char **argv) {
    static const struct option L[] = { { "recursive", 0, 0, 'r' }, { "force", 0, 0, 'f' }, { "verbose", 0, 0, 'v' },
        { "dir", 0, 0, 'd' }, { "no-preserve-root", 0, 0, 'N' }, { "preserve-root", 2, 0, 'N' }, { 0 } };
    int o;
    while ((o = getopt_long(argc, argv, "rRfivdI", L, NULL)) != -1) switch (o) {
        case 'r':
        case 'R': ro.r = 1; break;
        case 'f':
            ro.f = 1;
            ro.i = 0;
            break;
        case 'i': ro.i = 1; break;
        case 'v': ro.v = 1; break;
        case 'd': ro.d = 1; break;
        case 'I':
        case 'N': break;
        default: return usage();
        }
    if (optind == argc) return ro.f ? 0 : usage();
    int r = 0;
    for (int i = optind; i < argc; i++) {
        char b[PATH_MAX];
        const char *n = basename_of(argv[i]);
        if (!strcmp(n, ".") || !strcmp(n, "..")) {
            r = warnx("refusing to remove '%s'", argv[i]);
            continue;
        }
        struct stat s;
        if (ro.r && !lstat(argv[i], &s) && S_ISDIR(s.st_mode) && realpath(argv[i], b) && !strcmp(b, "/")) {
            r = warnx("refusing to remove the whole system");
            continue;
        }
        if (ro.r) r |= remove_tree(argv[i], ro.f ? 1 : 0);
        else {
            if (ro.f && access(argv[i], F_OK) && lstat(argv[i], &s)) continue;
            if (!lstat(argv[i], &s) && S_ISDIR(s.st_mode) && !ro.d) {
                r = warnx("%s is a directory (use -r)", argv[i]);
                continue;
            }
            r |= remove_tree(argv[i], ro.f);
        }
    }
    return r;
}

int rmdir_main(int argc, char **argv) {
    int o, p = 0, r = 0, q = 0;
    static const struct option L[] = { { "parents", 0, 0, 'p' }, { "ignore-fail-on-non-empty", 0, 0, 'q' }, { 0 } };
    while ((o = getopt_long(argc, argv, "pv", L, NULL)) != -1)
        if (o == 'p') p = 1;
        else if (o == 'q') q = 1;
        else if (o != 'v') return usage();
    if (optind == argc) return usage();
    for (int i = optind; i < argc; i++) {
        if (rmdir(argv[i])) {
            if (!q || errno != ENOTEMPTY) r = warn("%s", argv[i]);
            continue;
        }
        if (p) {
            char *d = argv[i];
            while (strchr(d, '/') && strcmp(d = dirname(d), "/") && !rmdir(d));
        }
    }
    return r;
}

static int mkdirs(char *p, mode_t mode, int v) {
    for (char *s = p + 1;; s++)
        if (*s == '/' || !*s) {
            char c = *s;
            *s = 0;
            if (!mkdir(p, c ? 0777 : mode)) {
                if (v) printf(v > 1 ? "%s: creating directory '%s'\n" : "%s: created directory '%s'\n", prog, p);
            } else {
                struct stat st;
                if (errno != EEXIST && errno != EROFS && errno != EACCES && errno != EPERM) { return warn("%s", p); }
                int e = errno;
                if (stat(p, &st) || !S_ISDIR(st.st_mode)) {
                    errno = e;
                    return warn("%s", p);
                }
            }
            *s = c;
            if (!c) return 0;
        }
}

static mode_t parse_mode(const char *s, mode_t old, int dir, int *bad);

int mkdir_main(int argc, char **argv) {
    int o, p = 0, v = 0, r = 0, b = 0;
    const char *ms = NULL;
    static const struct option L[] = { { "parents", 0, 0, 'p' }, { "mode", 1, 0, 'm' }, { "verbose", 0, 0, 'v' },
        { 0 } };
    while ((o = getopt_long(argc, argv, "pm:v", L, NULL)) != -1)
        if (o == 'p') p = 1;
        else if (o == 'm') ms = optarg;
        else if (o == 'v') v = 1;
        else return usage();
    if (optind == argc) return usage();
    mode_t m = ms ? parse_mode(ms, 0777, 1, &b) : 0777;
    if (b) return warnx("%s: not a valid mode", ms);
    for (int i = optind; i < argc; i++) {
        if (p) r |= mkdirs(argv[i], m, v);
        else if (mkdir(argv[i], m)) {
            r = warn("%s", argv[i]);
            continue;
        } else if (v) printf("mkdir: created directory '%s'\n", argv[i]);
        if (ms) chmod(argv[i], m);
    }
    return r;
}

int ln_main(int argc, char **argv) {
    int o, s = 0, f = 0, n = 0, v = 0, T = 0, rel = 0;
    const char *t = NULL;
    static const struct option L[] = { { "symbolic", 0, 0, 's' }, { "force", 0, 0, 'f' }, { "relative", 0, 0, 'r' },
        { "no-dereference", 0, 0, 'n' }, { "verbose", 0, 0, 'v' }, { 0 } };
    while ((o = getopt_long(argc, argv, "sfnvTrt:", L, NULL)) != -1) switch (o) {
        case 's': s = 1; break;
        case 'f': f = 1; break;
        case 'n': n = 1; break;
        case 'v': v = 1; break;
        case 'T': T = 1; break;
        case 'r': rel = 1; break;
        case 't': t = optarg; break;
        default: return usage();
        }
    int c = argc - optind, r = 0;
    char **a = argv + optind;
    if (!c) return usage();
    struct stat st;
    if (!t) t = c > 1 ? a[--c] : ".";
    int dir = !T && !(n ? lstat(t, &st) : stat(t, &st)) && S_ISDIR(st.st_mode);
    if (c > 1 && !dir) return warnx("%s is not a directory", t);
    for (int i = 0; i < c; i++) {
        char *to = dir ? joinpath(t, basename_of(a[i])) : xstrdup(t), src[PATH_MAX];
        snprintf(src, sizeof(src), "%s", a[i]);
        if (rel && s) {
            char x[PATH_MAX], y[PATH_MAX], *d = xstrdup(to);
            if (realpath(a[i], x) && realpath(dirname(d), y)) {
                size_t k = 0, m = 0;
                while (x[k] && x[k] == y[k]) {
                    if (x[k] == '/') m = k;
                    k++;
                }
                if (!y[k] && (x[k] == '/' || !x[k])) m = k;
                *src = 0;
                for (char *p = y + m; *p; p++)
                    if (*p == '/' && p[1]) strcat(src, "../");
                strcat(src, x[m] == '/' ? x + m + 1 : x + m);
                if (!*src) strcpy(src, ".");
            }
            free(d);
        }
        if (f && !lstat(to, &st) && !S_ISDIR(st.st_mode)) unlink(to);
        if (s ? symlink(src, to) : linkat(AT_FDCWD, src, AT_FDCWD, to, 0)) r = warn("%s", to);
        else if (v) printf(s ? "'%s' -> '%s'\n" : "'%s' => '%s'\n", to, src);
        free(to);
    }
    return r;
}

int link_main(int argc, char **argv) {
    if (*prog == 'u') {
        if (argc != 2) return usage();
        return unlink(argv[1]) ? warn("%s", argv[1]) : 0;
    }
    if (argc != 3) return usage();
    return link(argv[1], argv[2]) ? warn("%s", argv[2]) : 0;
}

// ---- permissions, times -------------------------------------------------------------------------
static mode_t parse_mode(const char *s, mode_t old, int dir, int *bad) {
    if (isdigit((u8)*s)) {
        char *e;
        mode_t m = strtoul(s, &e, 8);
        *bad = *e || m > 07777;
        return m;
    }
    mode_t m = old & 07777, um = umask(0);
    umask(um);
    for (;;) {
        mode_t who = 0;
        for (; *s && strchr("ugoa", *s); s++) who |= *s == 'u' ? 04700 : *s == 'g' ? 02070 : *s == 'o' ? 01007 : 07777;
        mode_t w = who ? who : 07777 & ~um;
        if (!*s || !strchr("+-=", *s)) {
            *bad = 1;
            return old;
        }
        while (*s && strchr("+-=", *s)) {
            char op = *s++;
            mode_t b = 0;
            for (; *s && strchr("rwxXstugo", *s); s++) switch (*s) {
                case 'r': b |= 0444; break;
                case 'w': b |= 0222; break;
                case 'x': b |= 0111; break;
                case 'X':
                    if (dir || (old & 0111)) b |= 0111;
                    break;
                case 's': b |= 06000; break;
                case 't': b |= 01000; break;
                case 'u': b |= (m >> 6 & 7) * 0111; break;
                case 'g': b |= (m >> 3 & 7) * 0111; break;
                case 'o': b |= (m & 7) * 0111; break;
                }
            b &= w | (b & 01000 & (who ? who | 01000 : 01000));
            if (op == '+') m |= b;
            else if (op == '-') m &= ~b;
            else m = (m & ~(who ? who & 0777 : 0777)) | b;
        }
        if (!*s) return m;
        if (*s++ != ',') {
            *bad = 1;
            return old;
        }
    }
}

static int walk(const char *p, int rec, int (*fn)(const char *, const struct stat *, void *), void *arg) {
    struct stat s;
    if (lstat(p, &s)) return warn("%s", p);
    int r = fn(p, &s, arg);
    if (rec && S_ISDIR(s.st_mode)) {
        DIR *d = opendir(p);
        if (!d) return warn("%s", p);
        struct dirent *e;
        while ((e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                char *q = joinpath(p, e->d_name);
                r |= walk(q, 1, fn, arg);
                free(q);
            }
        closedir(d);
    }
    return r;
}

static int chm_v;  // 1: say what changed, 2: say everything

static int do_chmod(const char *p, const struct stat *s0, void *a) {
    struct stat s = *s0;
    if (S_ISLNK(s.st_mode) && stat(p, &s)) return 0;
    int bad = 0;
    mode_t m = parse_mode(a, s.st_mode, S_ISDIR(s.st_mode), &bad), old = s.st_mode & 07777;
    if (bad) die("%s: not a valid mode", (char *)a);
    if (chmod(p, m)) return warn("%s", p);
    char x[12], y[12];
    mode_str(old, x);
    mode_str(m, y);
    if (chm_v && old != m) printf("mode of '%s' changed from %04o (%s) to %04o (%s)\n", p, old, x + 1, m, y + 1);
    else if (chm_v > 1) printf("mode of '%s' retained as %04o (%s)\n", p, old, x + 1);
    return 0;
}

int chmod_main(int argc, char **argv) {
    int k = 1, R = 0, r = 0;
    char ref[8] = "";
    struct stat s;
    for (; k < argc && argv[k][0] == '-' && argv[k][1] && !strchr("rwxXstugo", argv[k][1]); k++) {
        if (!strncmp(argv[k], "--reference=", 12)) {
            if (stat(argv[k] + 12, &s)) return warn("%s", argv[k] + 12);
            sprintf(ref, "%o", s.st_mode & 07777);
        } else if (!strcmp(argv[k], "--recursive")) R = 1;
        else if (!strcmp(argv[k], "--")) {
            k++;
            break;
        } else {
            for (char *p = argv[k] + 1; *p; p++)
                if (*p == 'R') R = 1;
                else if (*p == 'v') chm_v = 2;
                else if (*p == 'c') chm_v = 1;
                else if (*p != 'f') return usage();
        }
    }
    if (argc - k < (*ref ? 1 : 2)) return usage();
    char *m = *ref ? ref : argv[k++];
    for (; k < argc; k++) r |= walk(argv[k], R, do_chmod, m);
    return r;
}

struct own {
    uid_t u;
    gid_t g;
    int h;
};

static int do_chown(const char *p, const struct stat *s, void *a) {
    struct own *o = a;
    (void)s;
    return (o->h ? lchown(p, o->u, o->g) : chown(p, o->u, o->g)) ? warn("%s", p) : 0;
}

int chown_main(int argc, char **argv) {
    int o, R = 0, r = 0;
    struct own w = { -1, -1, 0 };
    while ((o = getopt(argc, argv, "Rhvcf")) != -1)
        if (o == 'R') R = w.h = 1;
        else if (o == 'h') w.h = 1;
        else if (o == '?') return usage();
    if (argc - optind < 2) return usage();
    char *s = argv[optind++], *g = !strcmp(prog, "chgrp") ? s : strpbrk(s, ":."), *e;
    if (g && g != s) *g++ = 0;
    if (g != s && *s) {
        struct passwd *p = getpwnam(s);
        w.u = p ? p->pw_uid : strtoul(s, &e, 10);
        if (!p && *e) return warnx("%s: unknown user", s);
        if (g && !*g && p) w.g = p->pw_gid;
    }
    if (g && *g) {
        struct group *p = getgrnam(g);
        w.g = p ? p->gr_gid : strtoul(g, &e, 10);
        if (!p && *e) return warnx("%s: unknown group", g);
    }
    for (int i = optind; i < argc; i++) r |= walk(argv[i], R, do_chown, &w);
    return r;
}

// Words in any order: @seconds, 2026-01-31, 31 Jan 2026, 12:30[:15[.5]], T and Z as in ISO dates, +02:00, now, today,
// yesterday, tomorrow, +2 days, 3 weeks ago, next month.
int parse_when(const char *s, struct timespec *t) {
    // seconds to years
    static const char *const M = "janfebmaraprmayjunjulaugsepoctnovdec", *const W = "sunmontuewedthufrisat";
    time_t now_ = time(NULL);
    struct tm m = *localtime(&now_);
    int utc = 0, off = 0, date = 0, clk = 0, n, y, mo, d, any = 0, wd = -1;
    m.tm_isdst = -1;
    t->tv_nsec = 0;
    long add[7] = { 0 };
    if (*s == '@') {
        char *e;
        t->tv_sec = strtoll(s + 1, &e, 10);
        if (*e == '.') {
            long v = 0;
            int k = 0;
            for (e++; isdigit((u8)*e); e++)
                if (k < 9) {
                    v = v * 10 + *e - '0';
                    k++;
                }
            while (k++ < 9) v *= 10;
            t->tv_nsec = v;
        }
        return *e || e == s + 1 ? -1 : 0;
    }
    for (;;) {
        while (isspace((u8)*s) || *s == ',') s++;
        if (!*s) break;
        any = 1;
        char w[24];
        int l = 0;
        if ((*s == 'T' || *s == 't') && date && isdigit((u8)s[1])) {
            s++;
            continue;
        }
        if ((*s == 'Z' || *s == 'z') && !isalpha((u8)s[1])) {
            utc = 1;
            s++;
            continue;
        }
        if (clk && (*s == '+' || *s == '-') && isdigit((u8)s[1]) && isdigit((u8)s[2]) &&
            (s[3] == ':' || (isdigit((u8)s[3]) && isdigit((u8)s[4]) && !isdigit((u8)s[5])))) {
            int hh, mm;
            sscanf(s + 1, s[3] == ':' ? "%2d:%2d" : "%2d%2d", &hh, &mm);
            off = (hh * 60 + mm) * 60 * (*s == '-' ? -1 : 1);
            utc = 1;
            s += s[3] == ':' ? 6 : 5;
            continue;
        }
        if (sscanf(s, "%4d-%2d-%2d%n", &y, &mo, &d, &n) == 3 || sscanf(s, "%4d/%2d/%2d%n", &y, &mo, &d, &n) == 3) {
            if (mo < 1 || mo > 12 || d < 1 || d > 31) return -1;
            m.tm_year = y - 1900;
            m.tm_mon = mo - 1;
            m.tm_mday = d;
            date = 1;
            s += n;
            continue;
        }
        if (isdigit((u8)*s)) {
            int hh, mm;
            char *e;
            strtol(s, &e, 10);
            if (*e == ':' && sscanf(s, "%2d:%2d%n", &hh, &mm, &n) == 2) {
                s += n;
                int ss = 0;
                if (*s == ':' && sscanf(s, ":%2d%n", &ss, &n) == 1) s += n;
                if (*s == '.') { while (isdigit((u8) * ++s)); }
                while (*s == ' ') s++;
                if (!strncasecmp(s, "pm", 2) || !strncasecmp(s, "am", 2)) {
                    hh = hh % 12 + (tolower((u8)*s) == 'p' ? 12 : 0);
                    s += 2;
                }
                if (hh > 23 || mm > 59 || ss > 60) return -1;
                m.tm_hour = hh;
                m.tm_min = mm;
                m.tm_sec = ss;
                clk = 1;
                continue;
            }
        }
        if (isdigit((u8)*s) || ((*s == '+' || *s == '-') && (isdigit((u8)s[1]) || s[1] == ' '))) {
            int neg = *s == '-';
            if (!isdigit((u8)*s)) s++;
            while (*s == ' ') s++;
            char *e;
            long v = strtol(s, &e, 10);
            if (e == s) return -1;
            s = e;
            while (*s == ' ') s++;
            const char *w0 = s;
            while (isalpha((u8)*s) && l < 23) w[l++] = tolower((u8)*s++);
            w[l] = 0;
            for (int k = 0; k < 12 && l >= 3; k++)
                if (!strncmp(w, M + k * 3, 3) && strcmp(w, "months") && strcmp(w, "month")) {
                    m.tm_mon = k;
                    m.tm_mday = v;
                    date = 1;
                    while (*s == ' ' || *s == '-') s++;
                    if (isdigit((u8)*s) && isdigit((u8)s[1]) && isdigit((u8)s[2])) {
                        m.tm_year = strtol(s, &e, 10) - 1900;
                        s = e;
                    }
                    goto next;
                }
            if (!l && date && v > 1900) {
                m.tm_year = v - 1900;
                continue;
            }
            int u = !strncmp(w, "sec", 3)     ? 0
                : !strncmp(w, "min", 3)       ? 1
                : !strncmp(w, "hour", 4)      ? 2
                : !strncmp(w, "day", 3)       ? 3
                : !strncmp(w, "week", 4)      ? 4
                : !strncmp(w, "month", 5)     ? 5
                : !strncmp(w, "year", 4)      ? 6
                : !strncmp(w, "fortnight", 9) ? 7
                                              : -1;
            if (u < 0) {
                (void)w0;
                return -1;
            }
            while (*s == ' ') s++;
            if (!strncmp(s, "ago", 3)) {
                neg = !neg;
                s += 3;
            }
            add[u == 7 ? 4 : u] += (neg ? -v : v) * (u == 7 ? 2 : 1);
            continue;
        }
        while (isalpha((u8)*s) && l < 23) w[l++] = tolower((u8)*s++);
        w[l] = 0;
        if (!l) return -1;
        if (!strcmp(w, "now")) continue;
        if (!strcmp(w, "today")) continue;
        if (!strcmp(w, "yesterday")) {
            add[3]--;
            continue;
        }
        if (!strcmp(w, "tomorrow")) {
            add[3]++;
            continue;
        }
        if (!strcmp(w, "midnight")) {
            clk = 1;
            m.tm_hour = m.tm_min = m.tm_sec = 0;
            continue;
        }
        if (!strcmp(w, "utc") || !strcmp(w, "gmt")) {
            utc = 1;
            continue;
        }
        if (*s == '.') s++;
        if (!strcmp(w, "next") || !strcmp(w, "last")) {
            int k = *w == 'n' ? 1 : -1;
            while (*s == ' ') s++;
            int u = !strncmp(s, "day", 3) ? 3
                : !strncmp(s, "week", 4)  ? 4
                : !strncmp(s, "month", 5) ? 5
                : !strncmp(s, "year", 4)  ? 6
                                          : -1;
            if (u < 0) {
                if (k < 0) return -1;
                continue;
            }
            add[u] += k;
            while (isalpha((u8)*s)) s++;
            continue;
        }
        if (l >= 3)
            for (int k = 0; k < 7; k++)
                if (!strncmp(w, W + k * 3, 3)) {
                    wd = k;
                    goto next;
                }
        if (l >= 3)
            for (int k = 0; k < 12; k++)
                if (!strncmp(w, M + k * 3, 3)) {
                    m.tm_mon = k;
                    date = 1;
                    while (*s == ' ') s++;
                    if (isdigit((u8)*s)) {
                        char *e;
                        m.tm_mday = strtol(s, &e, 10);
                        s = e;
                    } else m.tm_mday = 1;
                    goto next;
                }
        return -1;
    next:;
    }
    if (!any) return -1;
    int rel = 0;
    for (int i = 0; i < 7; i++) rel |= add[i] != 0;
    if (date && !clk) m.tm_hour = m.tm_min = m.tm_sec = 0;
    else if (wd >= 0 && !clk) m.tm_hour = m.tm_min = m.tm_sec = 0;
    if (!date && !clk && !rel && wd < 0) {
        clock_gettime(CLOCK_REALTIME, t);
        return 0;
    }
    if (wd >= 0 && !date) m.tm_mday += (wd - m.tm_wday + 7) % 7;
    m.tm_sec += add[0];
    m.tm_min += add[1];
    m.tm_hour += add[2];
    m.tm_mday += add[3] + 7 * add[4];
    m.tm_mon += add[5];
    m.tm_year += add[6];
    t->tv_sec = utc ? timegm(&m) - off : mktime(&m);
    return 0;
}

int touch_main(int argc, char **argv) {
    int o, c = 0, a = 0, m = 0, r = 0;
    struct timespec t[2];
    clock_gettime(CLOCK_REALTIME, t);
    t[1] = t[0];
    struct stat s;
    static const struct option L[] = { { "no-create", 0, 0, 'c' }, { "date", 1, 0, 'd' }, { "reference", 1, 0, 'r' },
        { 0 } };
    while ((o = getopt_long(argc, argv, "camd:r:t:h", L, NULL)) != -1) switch (o) {
        case 'c': c = 1; break;
        case 'a': a = 1; break;
        case 'm': m = 1; break;
        case 'h': break;
        case 'd':
            if (parse_when(optarg, t)) return warnx("%s: cannot understand this date", optarg);
            t[1] = t[0];
            break;
        case 'r':
            if (stat(optarg, &s)) return warn("%s", optarg);
            t[0] = s.st_atim;
            t[1] = s.st_mtim;
            break;
        case 't': {
            struct tm x = { .tm_isdst = -1 };
            char *p = optarg;
            size_t l = strcspn(p, ".");
            time_t z = time(NULL);
            x.tm_year = localtime(&z)->tm_year;
            int y;
            if (l == 12) {
                sscanf(p, "%4d", &y);
                x.tm_year = y - 1900;
                p += 4;
            } else if (l == 10) {
                sscanf(p, "%2d", &y);
                x.tm_year = y < 69 ? y + 100 : y;
                p += 2;
            }
            if (sscanf(p, "%2d%2d%2d%2d.%2d", &x.tm_mon, &x.tm_mday, &x.tm_hour, &x.tm_min, &x.tm_sec) < 4)
                return usage();
            x.tm_mon--;
            t[0].tv_sec = t[1].tv_sec = mktime(&x);
            t[0].tv_nsec = t[1].tv_nsec = 0;
            break;
        }
        default: return usage();
        }
    if (optind == argc) return usage();
    if (a && !m) t[1].tv_nsec = UTIME_OMIT;
    if (m && !a) t[0].tv_nsec = UTIME_OMIT;
    for (int i = optind; i < argc; i++)
        if (utimensat(AT_FDCWD, argv[i], t, 0)) {
            if (errno != ENOENT) {
                r = warn("%s", argv[i]);
                continue;
            }
            if (c) continue;
            int f = open(argv[i], O_WRONLY | O_CREAT, 0666);
            if (f < 0) {
                r = warn("%s", argv[i]);
                continue;
            }
            futimens(f, t);
            close(f);
        }
    return r;
}

// ---- information about files --------------------------------------------------------------------
static const char *type_name(mode_t m) {
    return S_ISREG(m) ? "regular file"
        : S_ISDIR(m)  ? "directory"
        : S_ISLNK(m)  ? "symbolic link"
        : S_ISCHR(m)  ? "character device"
        : S_ISBLK(m)  ? "block device"
        : S_ISFIFO(m) ? "fifo"
        : S_ISSOCK(m) ? "socket"
                      : "unknown";
}

int stat_main(int argc, char **argv) {
    int o, L = 0, r = 0, pf = 0;
    const char *f = NULL;
    static const struct option l[] = { { "format", 1, 0, 'c' }, { "printf", 1, 0, 1 }, { "dereference", 0, 0, 'L' },
        { 0 } };
    while ((o = getopt_long(argc, argv, "Lc:t", l, NULL)) != -1)
        if (o == 'L') L = 1;
        else if (o == 'c' || o == 1) {
            f = optarg;
            pf = o == 1;
        } else return usage();
    if (optind == argc) return usage();
    for (int i = optind; i < argc; i++) {
        struct stat s;
        char t[64], m[12];
        if (L ? stat(argv[i], &s) : lstat(argv[i], &s)) {
            r = warn("%s", argv[i]);
            continue;
        }
        mode_str(s.st_mode, m);
        if (!f) {
            printf(
                "  File: %s\n  Size: %-12lld Blocks: %-10lld IO Block: %-6ld %s\nDevice: %x\tInode: %-10lu Links: %lu\nAccess: (%04o/%s)  Uid: (%5u/%8s)   Gid: (%5u/%8s)\n",
                argv[i], (long long)s.st_size, (long long)s.st_blocks, (long)s.st_blksize, type_name(s.st_mode),
                (unsigned)s.st_dev, (long)s.st_ino, (long)s.st_nlink, s.st_mode & 07777, m, s.st_uid,
                user_name(s.st_uid), s.st_gid, group_name(s.st_gid));
            struct {
                const char *n;
                struct timespec t;
            } w[] = { { "Access", s.st_atim }, { "Modify", s.st_mtim }, { "Change", s.st_ctim } };
            for (int k = 0; k < 3; k++) {
                strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S", localtime(&w[k].t.tv_sec));
                char zn[8];
                strftime(zn, sizeof(zn), "%z", localtime(&w[k].t.tv_sec));
                printf("%s: %s.%09ld %s\n", w[k].n, t, w[k].t.tv_nsec, zn);
            }
            continue;
        }
        for (const char *p = f; *p; p++) {
            if (pf && *p == '\\' && p[1]) {
                p++;
                putchar(*p == 'n' ? '\n' : *p == 't' ? '\t' : *p);
                continue;
            }
            if (*p != '%' || !p[1]) {
                putchar(*p);
                continue;
            }
            switch (*++p) {
            case 'n': printf("%s", argv[i]); break;
            case 's': printf("%lld", (long long)s.st_size); break;
            case 'a': printf("%o", s.st_mode & 07777); break;
            case 'A': printf("%s", m); break;
            case 'f': printf("%x", s.st_mode); break;
            case 'F': printf("%s", type_name(s.st_mode)); break;
            case 'u': printf("%u", s.st_uid); break;
            case 'U': printf("%s", user_name(s.st_uid)); break;
            case 'g': printf("%u", s.st_gid); break;
            case 'G': printf("%s", group_name(s.st_gid)); break;
            case 'i': printf("%lu", (long)s.st_ino); break;
            case 'h': printf("%lu", (long)s.st_nlink); break;
            case 'b': printf("%lld", (long long)s.st_blocks); break;
            case 'B': printf("512"); break;
            case 'o': printf("%ld", (long)s.st_blksize); break;
            case 'd': printf("%lu", (long)s.st_dev); break;
            case 'X': printf("%lld", (long long)s.st_atime); break;
            case 'Y': printf("%lld", (long long)s.st_mtime); break;
            case 'Z': printf("%lld", (long long)s.st_ctime); break;
            case 'x':
            case 'y':
            case 'z': {
                struct timespec q = *p == 'x' ? s.st_atim : *p == 'y' ? s.st_mtim : s.st_ctim;
                char zn[8];
                strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S", localtime(&q.tv_sec));
                strftime(zn, sizeof(zn), "%z", localtime(&q.tv_sec));
                printf("%s.%09ld %s", t, q.tv_nsec, zn);
                break;
            }
            case 'N': {
                char lk[PATH_MAX];
                ssize_t n = S_ISLNK(s.st_mode) ? readlink(argv[i], lk, sizeof(lk) - 1) : -1;
                printf("%s", argv[i]);
                if (n >= 0) {
                    lk[n] = 0;
                    printf(" -> %s", lk);
                }
                break;
            }
            case 't': printf("%x", major(s.st_rdev)); break;
            case 'T': printf("%x", minor(s.st_rdev)); break;
            default: putchar(*p);
            }
        }
        if (!pf) putchar('\n');
    }
    return r;
}

static struct {
    int s, h, a, c, x, d, b, ap;
    long long u;
} duo;

static struct {
    dev_t d;
    ino_t i;
} *seen;

static int nseen, cseen;

static void du_print(long long b, const char *p) {
    char h[32];
    if (duo.h) printf("%s\t%s\n", human(b, h), p);
    else printf("%lld\t%s\n", (b + duo.u - 1) / duo.u, p);
}

static long long du_walk(const char *p, int depth, dev_t dev) {
    struct stat s;
    if (lstat(p, &s)) {
        warn("%s", p);
        return 0;
    }
    if (duo.x && depth && s.st_dev != dev) return 0;
    if (s.st_nlink > 1 && !S_ISDIR(s.st_mode)) {
        for (int i = 0; i < nseen; i++)
            if (seen[i].i == s.st_ino && seen[i].d == s.st_dev) return 0;
        if (nseen == cseen) seen = xrealloc(seen, (cseen = cseen * 2 + 64) * sizeof(*seen));
        seen[nseen].d = s.st_dev;
        seen[nseen++].i = s.st_ino;
    }
    long long t = duo.ap ? S_ISREG(s.st_mode) || S_ISLNK(s.st_mode) ? s.st_size : 0 : s.st_blocks * 512LL;
    if (S_ISDIR(s.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *e;
        if (!d) warn("%s", p);
        while (d && (e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                char *q = joinpath(p, e->d_name);
                t += du_walk(q, depth + 1, s.st_dev);
                free(q);
            }
        if (d) closedir(d);
    }
    if (!depth || (!duo.s && depth <= duo.d && (S_ISDIR(s.st_mode) || duo.a))) du_print(t, p);
    return t;
}

int du_main(int argc, char **argv) {
    int o;
    duo.d = INT_MAX;
    duo.u = 1024;
    static const struct option L[] = { { "max-depth", 1, 0, 'd' }, { "summarize", 0, 0, 's' },
        { "human-readable", 0, 0, 'h' }, { "bytes", 0, 0, 'b' }, { "apparent-size", 0, 0, 'A' }, { "total", 0, 0, 'c' },
        { 0 } };
    while ((o = getopt_long(argc, argv, "shkmacxbd:", L, NULL)) != -1) switch (o) {
        case 's': duo.s = 1; break;
        case 'h': duo.h = 1; break;
        case 'a': duo.a = 1; break;
        case 'c': duo.c = 1; break;
        case 'x': duo.x = 1; break;
        case 'b':
            duo.ap = 1;
            duo.u = 1;
            break;
        case 'A': duo.ap = 1; break;
        case 'd': duo.d = atoi(optarg); break;
        case 'k': duo.u = 1024; break;
        case 'm': duo.u = 1 << 20; break;
        default: return usage();
        }
    long long t = 0;
    if (optind == argc) t = du_walk(".", 0, 0);
    for (int i = optind; i < argc; i++) t += du_walk(argv[i], 0, 0);
    if (duo.c) du_print(t, "total");
    return failed;
}

int df_main(int argc, char **argv) {
    int o, h = 0, T = 0;
    while ((o = getopt(argc, argv, "hTkPaH")) != -1)
        if (o == 'h' || o == 'H') h = 1;
        else if (o == 'T') T = 1;
        else if (o == '?') return usage();
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return warn("/proc/mounts");
    char l[1024], dev[256], at[512], ty[64];
    dev_t want[32];
    int nw = 0;
    struct stat s;
    for (int i = optind; i < argc && nw < 32; i++)
        if (stat(argv[i], &s)) warn("%s", argv[i]);
        else want[nw++] = s.st_dev;
    if (optind < argc && !nw) return 1;
    printf("%-22s ", "Filesystem");
    if (T) printf("%-8s ", "Type");
    printf(h ? "%6s %6s %6s %4s %s\n" : "%12s %12s %12s %4s %s\n", h ? "Size" : "1K-blocks", "Used", "Avail", "Use%",
        "Mounted on");
    while (fgets(l, sizeof(l), f)) {
        if (sscanf(l, "%255s %511s %63s", dev, at, ty) != 3) continue;
        struct statvfs v;
        if (statvfs(at, &v)) continue;
        if (nw) {
            int hit = 0;
            if (stat(at, &s)) continue;
            for (int i = 0; i < nw; i++) hit |= want[i] == s.st_dev;
            if (!hit) continue;
        } else if (!v.f_blocks) continue;
        unsigned long long b = (unsigned long long)v.f_blocks * v.f_frsize,
                           fr = (unsigned long long)v.f_bfree * v.f_frsize,
                           av = (unsigned long long)v.f_bavail * v.f_frsize, u = b - fr;
        int pc = u + av ? (int)((u * 100 + u + av - 1) / (u + av)) : 0;
        char x[16], y[16], z[16];
        printf("%-22s ", dev);
        if (T) printf("%-8s ", ty);
        if (h) printf("%6s %6s %6s %3d%% %s\n", human(b, x), human(u, y), human(av, z), pc, at);
        else printf("%12llu %12llu %12llu %3d%% %s\n", b / 1024, u / 1024, av / 1024, pc, at);
    }
    fclose(f);
    return failed;
}

static struct {
    int a, d, L, dirs, files;
} to;

static int cmpstr(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void tree_walk(const char *p, char *pre, int depth) {
    if (to.L && depth >= to.L) return;
    DIR *d = opendir(p);
    struct dirent *e;
    char **n = NULL;
    int c = 0;
    if (!d) return;
    while ((e = readdir(d)))
        if (*e->d_name != '.' || (to.a && strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))) {
            n = xrealloc(n, (c + 1) * sizeof(char *));
            n[c++] = xstrdup(e->d_name);
        }
    closedir(d);
    if (to.d) {
        int k = 0;
        for (int i = 0; i < c; i++) {
            char *q = joinpath(p, n[i]);
            struct stat s;
            if (!lstat(q, &s) && S_ISDIR(s.st_mode)) n[k++] = n[i];
            else free(n[i]);
            free(q);
        }
        c = k;
    }
    if (c) qsort(n, c, sizeof(*n), cmpstr);
    size_t l = strlen(pre);
    int col = isatty(1);
    for (int i = 0; i < c; i++) {
        char *q = joinpath(p, n[i]);
        struct stat s;
        int dir = !lstat(q, &s) && S_ISDIR(s.st_mode);
        if (dir) to.dirs++;
        else to.files++;
        if (dir || !to.d) {
            char lk[PATH_MAX];
            ssize_t ln = S_ISLNK(s.st_mode) ? readlink(q, lk, sizeof(lk) - 1) : -1;
            lk[MAX(ln, 0)] = 0;
            printf("%s%s%s%s%s%s%s\n", pre, i == c - 1 ? "└── " : "├── ", col && dir ? "\033[1;34m" : "", n[i],
                col && dir ? "\033[0m" : "", ln > 0 ? " -> " : "", lk);
            if (dir && l < 900) {
                strcpy(pre + l, i == c - 1 ? "    " : "│   ");
                tree_walk(q, pre, depth + 1);
                pre[l] = 0;
            }
        }
        free(q);
        free(n[i]);
    }
    free(n);
}

int tree_main(int argc, char **argv) {
    int o;
    while ((o = getopt(argc, argv, "adL:")) != -1)
        if (o == 'a') to.a = 1;
        else if (o == 'd') to.d = 1;
        else if (o == 'L') to.L = atoi(optarg);
        else return usage();
    char pre[1024] = "";
    const char *p = optind < argc ? argv[optind] : ".";
    puts(p);
    tree_walk(p, pre, 0);
    if (to.d) printf("\n%d directories\n", to.dirs);
    else printf("\n%d directories, %d files\n", to.dirs, to.files);
    return 0;
}

int file_main(int argc, char **argv) {
    static const struct {
        int off, n;
        const char *m, *d;
    } M[] = { { 0, 8, "\x89PNG\r\n\x1a\n", "PNG image" }, { 0, 3, "\xff\xd8\xff", "JPEG image" },
        { 0, 4, "GIF8", "GIF image" }, { 0, 2, "BM", "BMP image" }, { 0, 4, "PK\3\4", "Zip archive" },
        { 0, 2, "\x1f\x8b", "gzip compressed data" },
        { 0, 6,
            "\xfd"
            "7zXZ",
            "XZ compressed data" },
        { 0, 4, "\x28\xb5\x2f\xfd", "Zstandard compressed data" }, { 0, 3, "BZh", "bzip2 compressed data" },
        { 257, 5, "ustar", "tar archive" }, { 0, 5, "%PDF-", "PDF document" }, { 0, 4, "OggS", "Ogg data" },
        { 0, 4, "fLaC", "FLAC audio" }, { 0, 3, "ID3", "MP3 audio" }, { 0, 2, "\xff\xfb", "MP3 audio" },
        { 0, 4, "\0\0\1\xba", "MPEG video" }, { 4, 4, "ftyp", "MP4 media" },
        { 0x8001, 5, "CD001", "ISO 9660 disc image" }, { 0, 4, "\xca\xfe\xba\xbe", "Java class file" },
        { 0, 4, "\0asm", "WebAssembly module" }, { 0, 16, "SQLite format 3\0", "SQLite database" },
        { 0, 4, "wOFF", "web font" }, { 0, 4, "\0\1\0\0", "TrueType font" }, { 0, 8, "!<arch>\n", "static library" } };
    int r = 0, k = 1, b = 0;
    if (k < argc && !strcmp(argv[k], "-b")) {
        b = 1;
        k++;
    }
    if (k == argc) return usage();
    for (; k < argc; k++) {
        struct stat s;
        static u8 d[0x8010];
        const char *t = NULL;
        char x[300];
        if (lstat(argv[k], &s)) {
            r = warn("%s", argv[k]);
            continue;
        }
        if (!b) printf("%s: ", argv[k]);
        if (S_ISLNK(s.st_mode)) {
            ssize_t n = readlink(argv[k], x, 255);
            x[MAX(n, 0)] = 0;
            printf("symbolic link to %s\n", x);
            continue;
        }
        if (!S_ISREG(s.st_mode)) {
            puts(type_name(s.st_mode));
            continue;
        }
        if (!s.st_size) {
            puts("empty");
            continue;
        }
        int f = open(argv[k], O_RDONLY), n = f < 0 ? -1 : (int)read(f, d, sizeof(d));
        if (f >= 0) close(f);
        if (n < 0) {
            puts("cannot open");
            r = 1;
            continue;
        }
        for (int i = 0; i < LEN(M) && !t; i++)
            if (n >= M[i].off + M[i].n && !memcmp(d + M[i].off, M[i].m, M[i].n)) t = M[i].d;
        if (n > 64 && !memcmp(d, "\177ELF", 4)) {
            u16 et = d[16], em = d[18] | d[19] << 8;
            int dyn = 0;
            u64 po = *(u64 *)(d + 32);
            for (int i = 0; i < d[56] && (long)(po + i * 56 + 4) < n; i++)
                if (*(u32 *)(d + po + i * 56) == 3) dyn = 1;
            snprintf(x, sizeof(x), "ELF %s-bit %s, %s, %s linked", d[4] == 2 ? "64" : "32",
                et == 1               ? "object file"
                    : et == 3 && !dyn ? "shared library or static program"
                                      : "program",
                em == 62        ? "x86-64"
                    : em == 183 ? "ARM 64"
                    : em == 3   ? "i386"
                                : "other machine",
                dyn ? "dynamically" : "statically");
            t = x;
        }
        if (!t && n > 11 && !memcmp(d, "RIFF", 4))
            t = !memcmp(d + 8, "WAVE", 4)   ? "WAV audio"
                : !memcmp(d + 8, "AVI ", 4) ? "AVI video"
                : !memcmp(d + 8, "WEBP", 4) ? "WebP image"
                                            : "RIFF data";
        if (!t && n > 2 && d[0] == '#' && d[1] == '!') {
            snprintf(x, sizeof(x), "%.*s script",
                (int)strcspn((char *)d + 2, "\n") > 200 ? 200 : (int)strcspn((char *)d + 2, "\n"), d + 2);
            t = x;
        }
        if (!t) {
            int bin = 0, hi = 0;
            for (int i = 0; i < n; i++) {
                if (d[i] < 7 || (d[i] > 13 && d[i] < 27) || (d[i] > 27 && d[i] < 32) || d[i] == 127) bin = 1;
                if (d[i] > 127) hi = 1;
            }
            t = bin                                                                                    ? "data"
                : !strncasecmp((char *)d, "<!doctype html", 14) || !strncasecmp((char *)d, "<html", 5) ? "HTML document"
                : !strncmp((char *)d, "<?xml", 5)                                                      ? "XML document"
                : hi                                                                                   ? "UTF-8 text"
                                                                                                       : "ASCII text";
        }
        puts(t);
    }
    return r;
}

int basename_main(int argc, char **argv) {
    int o, a = 0;
    const char *s = NULL;
    while ((o = getopt(argc, argv, "+as:")) != -1)
        if (o == 'a') a = 1;
        else if (o == 's') {
            a = 1;
            s = optarg;
        } else return usage();
    if (optind == argc) return usage();
    if (!a && optind + 1 < argc) {
        s = argv[optind + 1];
        argc = optind + 1;
    }
    for (int i = optind; i < argc; i++) {
        char b[NAME_MAX + 1];
        strcpy(b, basename_of(argv[i]));
        size_t l = strlen(b), k = s ? strlen(s) : 0;
        if (k && l > k && !strcmp(b + l - k, s)) b[l - k] = 0;
        puts(b);
    }
    return 0;
}

int dirname_main(int argc, char **argv) {
    if (argc < 2) return usage();
    for (int i = 1; i < argc; i++) {
        const char *d = dirname(argv[i]);
        while (d[0] == '/' && d[1] == '/') d++;
        puts(d);
    }
    return 0;
}

// Resolves a path. need 0: only the last part may be missing, 1: anything may be missing, 2: everything must exist.
// keep: symbolic links stay as they are.
static int canon(const char *path, int need, int keep, char *out) {
    char rest[PATH_MAX * 2], tmp[PATH_MAX * 2];
    int links = 0;
    if (!*path) {
        errno = ENOENT;
        return -1;
    }
    if (*path == '/') *out = 0;
    else {
        if (!getcwd(out, PATH_MAX)) return -1;
        if (!strcmp(out, "/")) *out = 0;
    }
    snprintf(rest, sizeof(rest), "%s", path);
    for (char *p = rest;;) {
        while (*p == '/') p++;
        if (!*p) break;
        size_t l = strcspn(p, "/"), n = strlen(out);
        if (l == 1 && *p == '.') {
            p++;
            continue;
        }
        if (l == 2 && p[0] == '.' && p[1] == '.') {
            char *s = strrchr(out, '/');
            if (s) *s = 0;
            p += 2;
            continue;
        }
        if (n + l + 2 > PATH_MAX) {
            errno = ENAMETOOLONG;
            return -1;
        }
        out[n] = '/';
        memcpy(out + n + 1, p, l);
        out[n + 1 + l] = 0;
        p += l;
        struct stat s;
        const char *q = p;
        while (*q == '/') q++;
        if (keep ? stat(out, &s) : lstat(out, &s)) {
            if (need == 1 || (!need && !*q && errno == ENOENT)) continue;
            return -1;
        }
        if (!keep && S_ISLNK(s.st_mode)) {
            char k[PATH_MAX];
            ssize_t c = readlink(out, k, sizeof(k) - 1);
            if (c < 0) return -1;
            k[c] = 0;
            if (++links > 40) {
                errno = ELOOP;
                return -1;
            }
            if ((size_t)snprintf(tmp, sizeof(tmp), "%s%s", k, p) >= sizeof(tmp)) {
                errno = ENAMETOOLONG;
                return -1;
            }
            strcpy(rest, tmp);
            p = rest;
            if (*k == '/') *out = 0;
            else out[n] = 0;
            continue;
        }
        if ((*q || *p) && !S_ISDIR(s.st_mode) && need != 1) {
            errno = ENOTDIR;
            return -1;
        }
    }
    if (!*out) strcpy(out, "/");
    return 0;
}

static void relative_to(const char *base, const char *p, char *o) {
    size_t k = 0, m = 0;
    while (base[k] && base[k] == p[k]) {
        if (base[k] == '/') m = k;
        k++;
    }
    if ((!base[k] || (base[k] == '/' && !base[k + 1])) && (p[k] == '/' || !p[k])) m = k;
    else if (!p[k] && base[k] == '/') m = k;
    *o = 0;
    if (!strcmp(base, "/")) {
        strcpy(o, p + 1);
        if (!*o) strcpy(o, ".");
        return;
    }
    for (const char *c = base + m; *c; c++)
        if (*c == '/' && c[1]) strcat(o, *o ? "/.." : "..");
    const char *r = p + m;
    if (*r == '/') r++;
    if (*r) {
        if (*o) strcat(o, "/");
        strcat(o, r);
    }
    if (!*o) strcpy(o, ".");
}

int realpath_main(int argc, char **argv) {
    int real = strcmp(prog, "readlink") != 0, o, f = real, n = 0, need = 0, r = 0, q = !real, keep = 0;
    const char *rel = NULL;
    char base[PATH_MAX];
    static const struct option L[] = { { "canonicalize", 0, 0, 'f' }, { "canonicalize-existing", 0, 0, 'e' },
        { "canonicalize-missing", 0, 0, 'm' }, { "no-newline", 0, 0, 'n' }, { "relative-to", 1, 0, 1 },
        { "relative-base", 1, 0, 1 }, { "no-symlinks", 0, 0, 's' }, { "strip", 0, 0, 's' }, { "quiet", 0, 0, 'q' },
        { "zero", 0, 0, 'z' }, { 0 } };
    int z = 0;
    while ((o = getopt_long(argc, argv, "fnemsqvzLP", L, NULL)) != -1) switch (o) {
        case 'f': f = 1; break;
        case 'e':
            f = 1;
            need = 2;
            break;
        case 'm': f = need = 1; break;
        case 'n': n = 1; break;
        case 'q': q = 1; break;
        case 'v': q = 0; break;
        case 's':
            keep = 1;
            if (!real) q = 1;
            break;
        case 'z': z = 1; break;
        case 1: rel = optarg; break;
        case 'L':
        case 'P': break;
        default: return usage();
        }
    if (optind == argc) return usage();
    if (rel && canon(rel, 1, keep, base)) return warn("%s", rel);
    for (int i = optind; i < argc; i++) {
        char b[PATH_MAX], x[PATH_MAX * 2];
        if (f) {
            if (canon(argv[i], need, keep, b)) {
                if (!q) warn("%s", argv[i]);
                r = 1;
                continue;
            }
            if (rel) {
                relative_to(base, b, x);
                fputs(x, stdout);
                if (!n) putchar(z ? 0 : '\n');
                continue;
            }
        } else {
            ssize_t k = readlink(argv[i], b, sizeof(b) - 1);
            if (k < 0) {
                if (!q) warn("%s", argv[i]);
                r = 1;
                continue;
            }
            b[k] = 0;
        }
        fputs(b, stdout);
        if (!n) putchar(z ? 0 : '\n');
    }
    return r;
}

int mktemp_main(int argc, char **argv) {
    int o, d = 0, u = 0, t = 0, q = 0;
    const char *p = NULL, *sx = "";
    static const struct option L[] = { { "directory", 0, 0, 'd' }, { "tmpdir", 2, 0, 'P' }, { "quiet", 0, 0, 'q' },
        { "dry-run", 0, 0, 'u' }, { "suffix", 1, 0, 1 }, { 0 } };
    while ((o = getopt_long(argc, argv, "dutqp:", L, NULL)) != -1)
        if (o == 'd') d = 1;
        else if (o == 1) sx = optarg;
        else if (o == 'u') u = 1;
        else if (o == 't') t = 1;
        else if (o == 'q') q = 1;
        else if (o == 'p' || o == 'P') p = optarg ? optarg : "";
        else return usage();
    const char *tm = getenv("TMPDIR");
    if (!tm || !*tm) tm = "/tmp";
    if (p && !*p) p = tm;
    char b[PATH_MAX];
    if (optind < argc) {
        if ((p || t) && *argv[optind] != '/') snprintf(b, sizeof(b), "%s/%s", p ? p : tm, argv[optind]);
        else snprintf(b, sizeof(b), "%s", argv[optind]);
    } else snprintf(b, sizeof(b), "%s/tmp.XXXXXXXXXX", p ? p : tm);
    if (strlen(b) + strlen(sx) < sizeof(b)) strcat(b, sx);
    size_t e = strlen(b) - strlen(sx), s;
    while (!*sx && e && b[e - 1] != 'X') e--;
    for (s = e; s && b[s - 1] == 'X'; s--);
    if (e - s < 3) return warnx("the template needs at least three X at its end");
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    for (int tries = 0; tries < 200; tries++) {
        u8 rnd[256];
        if (fd < 0 || read(fd, rnd, sizeof(rnd)) != sizeof(rnd)) return warn("/dev/urandom");
        for (size_t i = s; i < e; i++)
            b[i] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"[rnd[i & 255] % 62];
        struct stat st;
        int r;
        if (u) r = lstat(b, &st) ? 0 : (errno = EEXIST, -1);
        else if (d) r = mkdir(b, 0700);
        else {
            r = open(b, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (r >= 0) close(r);
        }
        if (r >= 0) {
            puts(b);
            return 0;
        }
        if (errno != EEXIST) break;
    }
    return q ? 1 : warn("%s", b);
}

int truncate_main(int argc, char **argv) {
    int o, c = 0, r = 0, alloc = *prog == 'f';
    const char *s = NULL, *ref = NULL;
    char rb[32];
    struct stat rs;
    static const struct option L[] = { { "size", 1, 0, 's' }, { "length", 1, 0, 'l' }, { "no-create", 0, 0, 'c' },
        { "reference", 1, 0, 'r' }, { 0 } };
    while ((o = getopt_long(argc, argv, "cs:l:r:o", L, NULL)) != -1)
        if (o == 'c') c = 1;
        else if (o == 's' || o == 'l') s = optarg;
        else if (o == 'r') ref = optarg;
        else return usage();
    if (ref) {
        if (stat(ref, &rs)) return warn("%s", ref);
        snprintf(rb, sizeof(rb), "%lld", (long long)rs.st_size);
        s = rb;
    }
    if (!s || optind == argc) return usage();
    char op = strchr("+-<>/%", *s) ? *s++ : 0;
    long long n = parse_size(s);
    if (n < 0) return warnx("%s: not a size", s);
    for (int i = optind; i < argc; i++) {
        int f = open(argv[i], O_WRONLY | (c ? 0 : O_CREAT), 0666);
        struct stat st;
        if (f < 0) {
            if (!c || errno != ENOENT) r = warn("%s", argv[i]);
            continue;
        }
        fstat(f, &st);
        long long z = op == '+' ? st.st_size + n
            : op == '-'         ? MAX(st.st_size - n, 0)
            : op == '<'         ? MIN((long long)st.st_size, n)
            : op == '>'         ? MAX((long long)st.st_size, n)
                                : n;
        if (alloc) {
            int e = posix_fallocate(f, 0, z);
            if (e) {
                errno = e;
                r = warn("%s", argv[i]);
            }
        } else if (ftruncate(f, z)) r = warn("%s", argv[i]);
        close(f);
    }
    return r;
}

int dd_main(int argc, char **argv) {
    const char *in = NULL, *out = NULL;
    long long bs = 0, ibs = 512, obs = 512, count = -1, skip = 0, seek = 0;
    int notrunc = 0, sy = 0, fs = 0, quiet = 0, noerr = 0, up = 0, low = 0, fb = 0, sb = 0, cb = 0, ob_ = 0, app = 0,
        noc = 0, excl = 0, prgr = 0;
    for (int i = 1; i < argc; i++) {
        char *v = strchr(argv[i], '=');
        if (!v) return usage();
        *v++ = 0;
        const char *k = argv[i];
        if (!strcmp(k, "if")) in = v;
        else if (!strcmp(k, "of")) out = v;
        else if (!strcmp(k, "bs")) bs = parse_size(v);
        else if (!strcmp(k, "ibs")) ibs = parse_size(v);
        else if (!strcmp(k, "obs")) obs = parse_size(v);
        else if (!strcmp(k, "count")) count = parse_size(v);
        else if (!strcmp(k, "skip") || !strcmp(k, "iseek")) skip = parse_size(v);
        else if (!strcmp(k, "seek") || !strcmp(k, "oseek")) seek = parse_size(v);
        else if (!strcmp(k, "status")) {
            quiet = !strcmp(v, "none") ? 2 : !strcmp(v, "noxfer");
            prgr = !strcmp(v, "progress");
        } else if (!strcmp(k, "conv") || !strcmp(k, "iflag") || !strcmp(k, "oflag")) {
            char *w;
            while ((w = strsep(&v, ","))) {
                if (!strcmp(w, "notrunc")) notrunc = 1;
                else if (!strcmp(w, "fsync") || !strcmp(w, "fdatasync")) fs = 1;
                else if (!strcmp(w, "sync")) sy = *k == 'c';
                else if (!strcmp(w, "noerror")) noerr = 1;
                else if (!strcmp(w, "ucase")) up = 1;
                else if (!strcmp(w, "lcase")) low = 1;
                else if (!strcmp(w, "fullblock")) fb = 1;
                else if (!strcmp(w, "skip_bytes")) sb = 1;
                else if (!strcmp(w, "count_bytes")) cb = 1;
                else if (!strcmp(w, "seek_bytes")) ob_ = 1;
                else if (!strcmp(w, "append")) app = 1;
                else if (!strcmp(w, "nocreat")) noc = 1;
                else if (!strcmp(w, "excl")) excl = 1;
                else if (strcmp(w, "direct") && strcmp(w, "dsync") && strcmp(w, "nonblock") && strcmp(w, "sparse"))
                    return warnx("%s: unknown flag", w);
            }
        } else return usage();
    }
    int one = bs > 0;
    if (one) ibs = obs = bs;
    if (ibs <= 0 || ibs > 1 << 28 || obs <= 0 || obs > 1 << 28 || bs < 0 || skip < 0 || seek < 0)
        return warnx("a block size or position is not valid");
    long long skb = sb ? skip : skip * ibs, seb = ob_ ? seek : seek * obs, left = count < 0 ? -1 : cb ? count : -1;
    int a = in ? open(in, O_RDONLY) : 0,
        b = out ? open(out,
                      O_WRONLY | (noc ? 0 : O_CREAT) | (excl ? O_EXCL : 0) | (app ? O_APPEND : 0) |
                          (notrunc || seek || app ? 0 : O_TRUNC),
                      0666)
                : 1;
    if (a < 0) return warn("%s", in);
    if (b < 0) return warn("%s", out);
    struct stat st;
    if (seek && !notrunc && out && !fstat(b, &st) && S_ISREG(st.st_mode) && ftruncate(b, seb)) return warn("%s", out);
    char *buf = xmalloc(ibs), *acc = one ? NULL : xmalloc(obs);
    long long full = 0, part = 0, tot = 0, of = 0, op = 0, fill = 0;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    double last = 0;
    char h[32];
    int r = 0;
    if (skb && lseek(a, skb, SEEK_CUR) < 0)
        for (long long i = 0; i < skb;) {
            ssize_t n = read(a, buf, MIN(ibs, skb - i));
            if (n <= 0) break;
            i += n;
        }
    if (seb && lseek(b, seb, SEEK_CUR) < 0) return warn("cannot seek");
#define OUT(p, len)                                   \
    do {                                              \
        const char *_p = (p);                         \
        ssize_t _n = (len);                           \
        for (ssize_t _o = 0; _o < _n;) {              \
            ssize_t w = write(b, _p + _o, _n - _o);   \
            if (w < 0) {                              \
                if (errno == EINTR) continue;         \
                r = warn("%s", out ? out : "output"); \
                goto end;                             \
            }                                         \
            _o += w;                                  \
        }                                             \
        tot += _n;                                    \
        if (_n == obs) of++;                          \
        else if (_n) op++;                            \
    } while (0)
    while (left ? left > 0 || count < 0 || (!cb && full + part < count) : 0) {
        ssize_t want = left > 0 ? MIN(ibs, left) : ibs, n = read(a, buf, want);
        if (n < 0) {
            if (errno == EINTR) continue;
            warn("%s", in ? in : "input");
            if (!noerr) {
                r = 1;
                break;
            }
            if (lseek(a, ibs, SEEK_CUR) < 0) break;
            n = 0;
            part++;
            if (!sy) continue;
        } else if (!n) break;
        else {
            while (fb && n < want) {
                ssize_t k = read(a, buf + n, want - n);
                if (k <= 0) break;
                n += k;
            }
            if (n == ibs) full++;
            else part++;
        }
        if (left > 0) left -= n;
        if (sy && n < ibs) {
            memset(buf + n, 0, ibs - n);
            n = ibs;
        }
        if (up)
            for (ssize_t i = 0; i < n; i++) buf[i] = toupper((u8)buf[i]);
        if (low)
            for (ssize_t i = 0; i < n; i++) buf[i] = tolower((u8)buf[i]);
        if (one) OUT(buf, n);
        else
            for (ssize_t i = 0; i < n;) {
                ssize_t k = MIN((long long)(n - i), obs - fill);
                memcpy(acc + fill, buf + i, k);
                fill += k;
                i += k;
                if (fill == obs) {
                    OUT(acc, fill);
                    fill = 0;
                }
            }
        if (prgr) {
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double s = t1.tv_sec - t0.tv_sec + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
            if (s - last >= 0.5) {
                last = s;
                fprintf(stderr, "\r\033[K%sB copied, %.0f s, %sB/s", human(tot, h), s, human(tot / s, h + 16));
            }
        }
    }
    if (fill) OUT(acc, fill);

end:
    if (prgr) fputc('\n', stderr);
    if (fs) fsync(b);
    if (out && close(b) && !r) r = warn("%s", out);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double s = t1.tv_sec - t0.tv_sec + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
    if (quiet < 2) fprintf(stderr, "%lld+%lld records in\n%lld+%lld records out\n", full, part, of, op);
    if (!quiet)
        fprintf(stderr, "%lld bytes (%sB) copied, %.3f s, %sB/s\n", tot, human(tot, h), s,
            human(s > 0 ? tot / s : 0, h + 16));
    return r;
#undef OUT
}

int cmp_main(int argc, char **argv) {
    int o, s = 0, l = 0;
    while ((o = getopt(argc, argv, "sl")) != -1)
        if (o == 's') s = 1;
        else if (o == 'l') l = 1;
        else return usage();
    if (argc - optind < 2) return usage();
    FILE *a = open_in(argv[optind]), *b = open_in(argv[optind + 1]);
    if (!a || !b) return 2;
    long long n = 1, ln = 1;
    int r = 0, w = 1;
    struct stat sa, sb;
    if (!fstat(fileno(a), &sa) && !fstat(fileno(b), &sb))
        w = snprintf(NULL, 0, "%lld", (long long)MIN(sa.st_size, sb.st_size));
    for (;; n++) {
        int x = getc(a), y = getc(b);
        if (x == EOF && y == EOF) return r;
        if (x == EOF || y == EOF) {
            if (!s)
                fprintf(stderr, "cmp: %s ends after byte %lld\n", x == EOF ? argv[optind] : argv[optind + 1], n - 1);
            return 1;
        }
        if (x != y) {
            r = 1;
            if (l) {
                printf("%*lld %3o %3o\n", w, n, x, y);
                continue;
            }
            if (!s) printf("%s %s differ: byte %lld, line %lld\n", argv[optind], argv[optind + 1], n, ln);
            return 1;
        }
        if (x == '\n') ln++;
    }
}

int install_main(int argc, char **argv) {
    int o, d = 0, D = 0, v = 0, r = 0, bad = 0;
    mode_t m = 0755;
    const char *t = NULL, *ow = NULL, *gr = NULL;
    while ((o = getopt(argc, argv, "dDm:vt:cspo:g:T")) != -1) switch (o) {
        case 'd': d = 1; break;
        case 'D': D = 1; break;
        case 'm':
            m = parse_mode(optarg, 0, 0, &bad);
            if (bad) return usage();
            break;
        case 'v': v = 1; break;
        case 't': t = optarg; break;
        case 'c':
        case 's':
        case 'p':
        case 'T': break;
        case 'o': ow = optarg; break;
        case 'g': gr = optarg; break;
        default: return usage();
        }
    struct passwd *pw = ow ? getpwnam(ow) : NULL;
    struct group *g = gr ? getgrnam(gr) : NULL;
    uid_t u = pw ? pw->pw_uid : ow ? (uid_t)atoi(ow) : (uid_t)-1;
    gid_t gi = g ? g->gr_gid : gr ? (gid_t)atoi(gr) : (gid_t)-1;
    int c = argc - optind;
    char **a = argv + optind;
    if (d) {
        for (int i = 0; i < c; i++) {
            r |= mkdirs(a[i], m, v * 2);
            chmod(a[i], m);
        }
        return r;
    }
    struct stat s;
    const char *to = t ? t : c > 1 ? a[--c] : NULL;
    if (!to || !c) return usage();
    if (D) {
        char *x = xstrdup(to);
        mkdirs(t ? x : dirname(x), 0755, 0);
    }
    int dir = t || (!stat(to, &s) && S_ISDIR(s.st_mode));
    for (int i = 0; i < c; i++) {
        char *p = dir ? joinpath(to, basename_of(a[i])) : xstrdup(to);
        unlink(p);
        co.f = 1;
        co.v = v;
        if (copy_one(a[i], p, 0)) r = 1;
        else {
            chmod(p, m);
            if (ow || gr)
                if (chown(p, u, gi)) r = warn("%s", p);
        }
        free(p);
    }
    return r;
}

int split_main(int argc, char **argv) {
    int o, al = 2, dn = 0;
    long long b = 0, l = 1000, parts = 0;
    while ((o = getopt(argc, argv, "b:l:a:dn:")) != -1)
        if (o == 'b') b = parse_size(optarg);
        else if (o == 'n') parts = atoll(optarg);
        else if (o == 'l') l = atoll(optarg);
        else if (o == 'a') al = atoi(optarg);
        else if (o == 'd') dn = 1;
        else return usage();
    FILE *f = optind < argc ? open_in(argv[optind]) : stdin;
    const char *pre = optind + 1 < argc ? argv[optind + 1] : "x";
    if (!f || b < 0 || l < 1 || al < 1 || al > 8 || parts < 0) return usage();
    if (parts) {
        struct stat s;
        if (fstat(fileno(f), &s) || !S_ISREG(s.st_mode)) return warnx("-n needs a file");
        b = MAX((long long)s.st_size / parts, 1);
    }
    int n = 0, c;
    FILE *w = NULL;
    long long k = 0;
    while ((c = getc(f)) != EOF) {
        if (!w) {
            char p[PATH_MAX];
            int x = n++, L = snprintf(p, sizeof(p) - 10, "%s", pre), base = dn ? 10 : 26;
            for (int i = al - 1; i >= 0; i--) {
                p[L + i] = (dn ? '0' : 'a') + x % base;
                x /= base;
            }
            if (x) return warnx("too many pieces");
            p[L + al] = 0;
            if (!(w = fopen(p, "w"))) return warn("%s", p);
            k = 0;
        }
        putc(c, w);
        k += b ? 1 : c == '\n';
        if (k >= (b ? b : l) && !(parts && n >= parts)) {
            if (fclose(w)) return warn("cannot write");
            w = NULL;
        }
    }
    if (w && fclose(w)) return warn("cannot write");
    return 0;
}

int sync_main(int argc, char **argv) {
    if (argc < 2) {
        sync();
        return 0;
    }
    int r = 0;
    for (int i = 1; i < argc; i++) {
        int f = open(argv[i], O_RDONLY);
        if (f < 0 || fsync(f)) r = warn("%s", argv[i]);
        if (f >= 0) close(f);
    }
    return r;
}

int mkfifo_main(int argc, char **argv) {
    int o, m = 0666, r = 0;
    while ((o = getopt(argc, argv, "m:")) != -1)
        if (o == 'm') m = strtol(optarg, NULL, 8);
        else return usage();
    if (!strcmp(prog, "mknod")) {
        if (argc - optind < 2) return usage();
        char t = *argv[optind + 1];
        dev_t d = argc - optind > 3 ? makedev(atoi(argv[optind + 2]), atoi(argv[optind + 3])) : 0;
        return mknod(argv[optind],
                   m |
                       (t == 'p'          ? S_IFIFO
                               : t == 'b' ? S_IFBLK
                                          : S_IFCHR),
                   d)
            ? warn("%s", argv[optind])
            : 0;
    }
    if (optind == argc) return usage();
    for (int i = optind; i < argc; i++)
        if (mkfifo(argv[i], m)) r = warn("%s", argv[i]);
    return r;
}

// ---- find ---------------------------------------------------------------------------------------
enum {
    F_AND,
    F_OR,
    F_NOT,
    F_NAME,
    F_INAME,
    F_PATH,
    F_IPATH,
    F_REGEX,
    F_TYPE,
    F_SIZE,
    F_TIME,
    F_NEWER,
    F_EMPTY,
    F_PERM,
    F_USER,
    F_GROUP,
    F_LINKS,
    F_INUM,
    F_PRINT,
    F_PRINT0,
    F_LS,
    F_EXEC,
    F_DELETE,
    F_PRUNE,
    F_QUIT,
    F_TRUE,
    F_FALSE,
    F_PRINTF,
    F_EXECUTABLE
};

struct fx {
    int op;
    struct fx *a, *b;
    const char *s;
    char **v;
    int n, cmp, plus, dir, ok;
    long long num, unit;
    struct timespec t;
    char **batch;
    int nb;
    regex_t re;
};

static char **fa;
static int fi, fn_, facts, fdepth, fdeepest = INT_MAX, fshallow, fprune, fquit, fxdev, ffollow;
static time_t fnow;

static struct fx *fnew(int op) {
    struct fx *f = xmalloc(sizeof(*f));
    memset(f, 0, sizeof(*f));
    f->op = op;
    return f;
}

static struct fx *f_or(void);

static const char *farg(void) {
    if (fi >= fn_) die("argument missing for %s", fa[fi - 1]);
    return fa[fi++];
}

static void fnum(struct fx *f, const char *s) {
    f->cmp = *s == '+' ? 1 : *s == '-' ? -1 : 0;
    if (f->cmp) s++;
    char *e;
    f->num = strtoll(s, &e, 10);
    f->unit = *e == 'c' ? 1 : *e == 'w' ? 2 : *e == 'k' ? 1024 : *e == 'M' ? 1 << 20 : *e == 'G' ? 1 << 30 : 512;
}

static struct fx *f_prim(void) {
    if (fi >= fn_) die("something is missing at the end of the expression");
    const char *a = fa[fi++];
    struct fx *f;
    struct stat s;
#define T(x) !strcmp(a, x)
    if (T("!") || T("-not")) {
        f = fnew(F_NOT);
        f->a = f_prim();
        return f;
    }
    if (T("(")) {
        f = f_or();
        if (fi >= fn_ || strcmp(fa[fi++], ")")) die("')' missing");
        return f;
    }
    if (T("-name") || T("-iname") || T("-path") || T("-wholename") || T("-ipath")) {
        f = fnew(T("-name") ? F_NAME : T("-iname") ? F_INAME : T("-ipath") ? F_IPATH : F_PATH);
        f->s = farg();
        return f;
    }
    if (T("-regex") || T("-iregex")) {
        f = fnew(F_REGEX);
        if (regcomp(&f->re, farg(), REG_NOSUB | (a[1] == 'i' ? REG_ICASE : 0))) die("bad regular expression");
        return f;
    }
    if (T("-type") || T("-xtype")) {
        f = fnew(F_TYPE);
        f->s = farg();
        return f;
    }
    if (T("-size")) {
        f = fnew(F_SIZE);
        fnum(f, farg());
        return f;
    }
    if (T("-mtime") || T("-atime") || T("-ctime") || T("-mmin") || T("-amin") || T("-cmin")) {
        f = fnew(F_TIME);
        fnum(f, farg());
        f->unit = strstr(a, "min") ? 60 : 86400;
        f->n = a[1];
        return f;
    }
    if (T("-newer")) {
        f = fnew(F_NEWER);
        const char *p = farg();
        if (stat(p, &s)) {
            warn("%s", p);
            exit(1);
        }
        f->t = s.st_mtim;
        return f;
    }
    if (T("-empty")) return fnew(F_EMPTY);
    if (T("-perm")) {
        f = fnew(F_PERM);
        const char *p = farg();
        f->cmp = *p == '-' ? -1 : *p == '/' ? 1 : 0;
        if (f->cmp) p++;
        int bad = 0;
        f->num = parse_mode(p, 0, 0, &bad);
        if (bad) die("%s: not a valid mode", p);
        return f;
    }
    if (T("-user")) {
        f = fnew(F_USER);
        const char *p = farg();
        struct passwd *w = getpwnam(p);
        f->num = w ? (long)w->pw_uid : atol(p);
        return f;
    }
    if (T("-group")) {
        f = fnew(F_GROUP);
        const char *p = farg();
        struct group *w = getgrnam(p);
        f->num = w ? (long)w->gr_gid : atol(p);
        return f;
    }
    if (T("-links")) {
        f = fnew(F_LINKS);
        fnum(f, farg());
        return f;
    }
    if (T("-inum")) {
        f = fnew(F_INUM);
        fnum(f, farg());
        return f;
    }
    if (T("-maxdepth")) {
        fdeepest = atoi(farg());
        return fnew(F_TRUE);
    }
    if (T("-mindepth")) {
        fshallow = atoi(farg());
        return fnew(F_TRUE);
    }
    if (T("-depth")) {
        fdepth = 1;
        return fnew(F_TRUE);
    }
    if (T("-xdev") || T("-mount")) {
        fxdev = 1;
        return fnew(F_TRUE);
    }
    if (T("-follow")) {
        ffollow = 1;
        return fnew(F_TRUE);
    }
    if (T("-true") || T("-noleaf") || T("-ignore_readdir_race")) return fnew(F_TRUE);
    if (T("-false")) return fnew(F_FALSE);
    if (T("-executable")) return fnew(F_EXECUTABLE);
    if (T("-prune")) return fnew(F_PRUNE);
    facts = 1;
    if (T("-print")) return fnew(F_PRINT);
    if (T("-print0")) return fnew(F_PRINT0);
    if (T("-ls")) return fnew(F_LS);
    if (T("-quit")) return fnew(F_QUIT);
    if (T("-delete")) {
        fdepth = 1;
        return fnew(F_DELETE);
    }
    if (T("-printf")) {
        f = fnew(F_PRINTF);
        f->s = farg();
        return f;
    }
    if (T("-exec") || T("-execdir") || T("-ok")) {
        f = fnew(F_EXEC);
        f->ok = T("-ok");
        f->dir = T("-execdir");
        f->v = &fa[fi];
        while (fi < fn_ && strcmp(fa[fi], ";") && !(!strcmp(fa[fi], "+") && f->n && !strcmp(fa[fi - 1], "{}"))) {
            fi++;
            f->n++;
        }
        if (fi >= fn_) die("';' missing after -exec");
        f->plus = *fa[fi++] == '+';
        if (f->plus) f->n--;
        return f;
    }
    die("%s: unknown test", a);
#undef T
}

static struct fx *f_and(void) {
    struct fx *l = f_prim();
    while (fi < fn_ && strcmp(fa[fi], "-o") && strcmp(fa[fi], "-or") && strcmp(fa[fi], ")") && strcmp(fa[fi], ",")) {
        if (!strcmp(fa[fi], "-a") || !strcmp(fa[fi], "-and")) fi++;
        struct fx *n = fnew(F_AND);
        n->a = l;
        n->b = f_prim();
        l = n;
    }
    return l;
}

static struct fx *f_or(void) {
    struct fx *l = f_and();
    while (fi < fn_ && (!strcmp(fa[fi], "-o") || !strcmp(fa[fi], "-or"))) {
        fi++;
        struct fx *n = fnew(F_OR);
        n->a = l;
        n->b = f_and();
        l = n;
    }
    return l;
}

static int run_argv(char **v) {
    fflush(stdout);
    pid_t p = fork();
    if (!p) {
        execvp(v[0], v);
        warn("%s", v[0]);
        _exit(127);
    }
    int st;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

static void f_flush(struct fx *f) {
    if (!f) return;
    f_flush(f->a);
    f_flush(f->b);
    if (f->op != F_EXEC || !f->plus || !f->nb) return;
    char **v = xmalloc((f->n + f->nb + 1) * sizeof(char *));
    memcpy(v, f->v, f->n * sizeof(char *));
    memcpy(v + f->n, f->batch, f->nb * sizeof(char *));
    v[f->n + f->nb] = NULL;
    if (run_argv(v)) failed = 1;
    for (int i = 0; i < f->nb; i++) free(f->batch[i]);
    f->nb = 0;
    free(v);
}

static int fcmp(const struct fx *f, long long v) {
    return f->cmp > 0 ? v > f->num : f->cmp < 0 ? v < f->num : v == f->num;
}

static int f_eval(struct fx *f, const char *p, const struct stat *s, int depth) {
    char m[12];
    switch (f->op) {
    case F_AND: return f_eval(f->a, p, s, depth) && !fquit && f_eval(f->b, p, s, depth);
    case F_OR: return f_eval(f->a, p, s, depth) || f_eval(f->b, p, s, depth);
    case F_NOT: return !f_eval(f->a, p, s, depth);
    case F_TRUE: return 1;
    case F_FALSE: return 0;
    case F_NAME: return !fnmatch(f->s, basename_of(p), 0);
    case F_INAME: return !fnmatch(f->s, basename_of(p), FNM_CASEFOLD);
    case F_PATH: return !fnmatch(f->s, p, 0);
    case F_IPATH: return !fnmatch(f->s, p, FNM_CASEFOLD);
    case F_REGEX: {
        regmatch_t r[1];
        char *x = xstrdup(p);
        int k = !regexec(&f->re, x, 0, r, 0);
        free(x);
        return k;
    }
    case F_TYPE: {
        char t = S_ISDIR(s->st_mode) ? 'd'
            : S_ISLNK(s->st_mode)    ? 'l'
            : S_ISCHR(s->st_mode)    ? 'c'
            : S_ISBLK(s->st_mode)    ? 'b'
            : S_ISFIFO(s->st_mode)   ? 'p'
            : S_ISSOCK(s->st_mode)   ? 's'
                                     : 'f';
        return strchr(f->s, t) != NULL;
    }
    case F_SIZE: return fcmp(f, (s->st_size + f->unit - 1) / f->unit);
    case F_TIME: {
        time_t t = f->n == 'm' ? s->st_mtime : f->n == 'a' ? s->st_atime : s->st_ctime;
        return fcmp(f, (fnow - t) / f->unit);
    }
    case F_NEWER:
        return s->st_mtim.tv_sec > f->t.tv_sec ||
            (s->st_mtim.tv_sec == f->t.tv_sec && s->st_mtim.tv_nsec > f->t.tv_nsec);
    case F_EMPTY:
        if (S_ISREG(s->st_mode)) return !s->st_size;
        if (S_ISDIR(s->st_mode)) {
            DIR *d = opendir(p);
            int n = 0;
            struct dirent *e;
            while (d && (e = readdir(d))) n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
            if (d) closedir(d);
            return !n;
        }
        return 0;
    case F_PERM:
        return f->cmp < 0 ? (s->st_mode & f->num) == f->num
            : f->cmp > 0  ? !f->num || (s->st_mode & f->num)
                          : (s->st_mode & 07777) == f->num;
    case F_USER: return s->st_uid == f->num;
    case F_GROUP: return s->st_gid == f->num;
    case F_LINKS: return fcmp(f, s->st_nlink);
    case F_INUM: return fcmp(f, s->st_ino);
    case F_EXECUTABLE: return !access(p, X_OK);
    case F_PRINT: puts(p); return 1;
    case F_PRINT0:
        fputs(p, stdout);
        putchar(0);
        return 1;
    case F_LS: {
        char t[32];
        strftime(t, sizeof(t), "%b %e %H:%M", localtime(&s->st_mtime));
        printf("%8lu %6lld %s %3lu %-8s %-8s %10lld %s %s\n", (long)s->st_ino, (long long)s->st_blocks / 2,
            mode_str(s->st_mode, m), (long)s->st_nlink, user_name(s->st_uid), group_name(s->st_gid),
            (long long)s->st_size, t, p);
        return 1;
    }
    case F_PRINTF:
        for (const char *q = f->s; *q; q++) {
            if (*q == '\\' && q[1]) {
                q++;
                putchar(*q == 'n' ? '\n' : *q == 't' ? '\t' : *q == '0' ? 0 : *q);
                continue;
            }
            if (*q != '%' || !q[1]) {
                putchar(*q);
                continue;
            }
            switch (*++q) {
            case 'p': fputs(p, stdout); break;
            case 'f': fputs(basename_of(p), stdout); break;
            case 'h': {
                char *x = xstrdup(p);
                fputs(dirname(x), stdout);
                free(x);
                break;
            }
            case 'P': {
                const char *x = p;
                for (int i = depth; i > 0;) {
                    x = p + strlen(p);
                    int k = depth;
                    while (x > p && k)
                        if (*--x == '/') k--;
                    if (*x == '/') x++;
                    i = 0;
                }
                fputs(depth ? x : "", stdout);
                break;
            }
            case 's': printf("%lld", (long long)s->st_size); break;
            case 'm': printf("%o", s->st_mode & 07777); break;
            case 'y': putchar(S_ISDIR(s->st_mode) ? 'd' : S_ISLNK(s->st_mode) ? 'l' : 'f'); break;
            case 'd': printf("%d", depth); break;
            case 'i': printf("%lu", (long)s->st_ino); break;
            case 'u': fputs(user_name(s->st_uid), stdout); break;
            case 'T':
                if (q[1]) {
                    char c = *++q, b[64];
                    if (c == '@') printf("%lld.%09ld", (long long)s->st_mtime, s->st_mtim.tv_nsec);
                    else {
                        char ff[3] = { '%', c, 0 };
                        strftime(b, sizeof(b), ff, localtime(&s->st_mtime));
                        fputs(b, stdout);
                    }
                }
                break;
            case '%': putchar('%'); break;
            }
        }
        return 1;
    case F_DELETE:
        if (!strcmp(p, ".")) return 1;
        if (S_ISDIR(s->st_mode) ? rmdir(p) : unlink(p)) {
            warn("%s", p);
            return 0;
        }
        return 1;
    case F_PRUNE: fprune = 1; return 1;
    case F_QUIT:
        fflush(stdout);
        fquit = 1;
        return 1;
    case F_EXEC:
        if (f->plus) {
            f->batch = xrealloc(f->batch, (f->nb + 1) * sizeof(char *));
            f->batch[f->nb++] = xstrdup(p);
            if (f->nb >= 2000) f_flush(f);
            return 1;
        } else {
            char **v = xmalloc((f->n + 1) * sizeof(char *));
            for (int i = 0; i < f->n; i++) {
                const char *a = f->v[i], *h;
                if (!strstr(a, "{}")) {
                    v[i] = xstrdup(a);
                    continue;
                }
                size_t l = strlen(p);
                char *o = xmalloc(strlen(a) * (l + 1) + 1), *w = o;
                while ((h = strstr(a, "{}"))) {
                    memcpy(w, a, h - a);
                    w += h - a;
                    memcpy(w, p, l);
                    w += l;
                    a = h + 2;
                }
                strcpy(w, a);
                v[i] = o;
            }
            v[f->n] = NULL;
            int r = 1;
            if (!f->ok || ask("< %s ... %s > ? ", v[0], p)) r = run_argv(v);
            for (int i = 0; i < f->n; i++) free(v[i]);
            free(v);
            return !r;
        }
    }
    return 0;
}

static void f_walk(struct fx *x, const char *p, int depth, dev_t dev) {
    struct stat s;
    if (fquit) return;
    if (ffollow ? stat(p, &s) && lstat(p, &s) : lstat(p, &s)) {
        warn("%s", p);
        return;
    }
    if (depth && fxdev && s.st_dev != dev) return;
    fprune = 0;
    if (!fdepth && depth >= fshallow) f_eval(x, p, &s, depth);
    int pr = fprune;
    if (S_ISDIR(s.st_mode) && !pr && depth < fdeepest && !fquit) {
        DIR *d = opendir(p);
        if (!d) warn("%s", p);
        else {
            struct dirent *e;
            char **n = NULL;
            int c = 0, cap = 0;
            while ((e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                    if (c == cap) n = xrealloc(n, (cap = cap * 2 + 32) * sizeof(char *));
                    n[c++] = xstrdup(e->d_name);
                }
            closedir(d);
            for (int i = 0; i < c; i++) {
                char *q = joinpath(p, n[i]);
                f_walk(x, q, depth + 1, s.st_dev);
                free(q);
                free(n[i]);
            }
            free(n);
        }
    }
    if (fdepth && depth >= fshallow && !fquit) f_eval(x, p, &s, depth);
}

int find_main(int argc, char **argv) {
    int k = 1;
    while (k < argc && (!strcmp(argv[k], "-L") || !strcmp(argv[k], "-H") || !strcmp(argv[k], "-P"))) {
        ffollow |= argv[k][1] == 'L';
        k++;
    }
    int p0 = k;
    while (k < argc && argv[k][0] != '-' && strcmp(argv[k], "(") && strcmp(argv[k], "!")) k++;
    fnow = time(NULL);
    fa = argv;
    fi = k;
    fn_ = argc;
    struct fx *x = k < argc ? f_or() : fnew(F_TRUE);
    if (fi < argc) return warnx("%s: not expected here", argv[fi]);
    if (!facts) {
        struct fx *n = fnew(F_AND);
        n->a = x;
        n->b = fnew(F_PRINT);
        x = n;
    }
    if (p0 == k) f_walk(x, ".", 0, 0);
    else
        for (int i = p0; i < k; i++) f_walk(x, argv[i], 0, 0);
    f_flush(x);
    return failed;
}
