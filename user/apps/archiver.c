// SPDX-License-Identifier: GPL-3.0-or-later
// Archives: looks into zip and tar files without unpacking them, takes files out, and changes zip files. Unpacking is
// done by the programs unzip, tar and gzip of the system, which refuse paths that lead out of the target folder.
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "apps.h"
#include "miniz.h"
#include <sys/wait.h>

enum { ZIP, TAR, GZ };

struct ent {
    char *name;
    u64 size, packed;
    time_t t;
    bool dir, locked;
};

struct row {
    char *name;
    struct ent *e;
    u64 size;
    int files;
    bool dir, sel;
};

static struct win *win;
static char path[PATH_MAX], cwd[PATH_MAX];
static int kind;
static struct ent *E;
static int ne;
static struct row *L;
static int nl, last = -1;
static struct scroll sc;
static struct task work;
static char err[300];
static bool loaded, damaged, locked;
static struct picker pick;
static int picking;

// what the thread does: 1 list, 2 take out, 3 add, 4 delete, 5 check, 6 new
static struct {
    int op;
    char dst[PATH_MAX], **names;
    int n;
    char msg[300], open[PATH_MAX];
    bool bad;
} J;

static int run_in(struct task *t, const char *dir, char *const *av, int out) {
    pid_t c = fork();
    if (!c) {
        if (dir && chdir(dir)) _exit(126);
        int z = open("/dev/null", O_RDWR);
        dup2(z, 0);
        dup2(out >= 0 ? out : z, 1);
        dup2(z, 2);
        execvp(av[0], av);
        _exit(127);
    }
    int st = -1;
    if (c < 0) return -1;
    while (waitpid(c, &st, WNOHANG) == 0) {
        usleep(20000);
        task_wake(t);
        if (t->stop) kill(c, SIGTERM);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static char *glob_safe(const char *s, const char *tail) {
    char *r = malloc(strlen(s) * 2 + strlen(tail) + 1), *o = r;
    for (; *s; s++) {
        if (strchr("*?[]\\", *s)) *o++ = '\\';
        *o++ = *s;
    }
    strcpy(o, tail);
    return r;
}

static struct ent *N_;
static int nn, capn;
static bool nlocked;

static void add_ent(const char *n, u64 size, u64 packed, time_t t, bool dir, bool lock) {
    while (*n == '/' || !strncmp(n, "./", 2)) n += *n == '/' ? 1 : 2;
    if (!*n) return;
    if (nn == capn) N_ = realloc(N_, (capn = capn * 2 + 256) * sizeof(*N_));
    N_[nn++] = (struct ent){ strdup(n), size, packed, t, dir, lock };
    nlocked |= lock;
}

static bool list_zip(void) {
    mz_zip_archive z = { 0 };
    if (!mz_zip_reader_init_file(&z, path, 0)) {
        snprintf(J.msg, sizeof(J.msg), "%s", mz_zip_get_error_string(mz_zip_get_last_error(&z)));
        return false;
    }
    int n = mz_zip_reader_get_num_files(&z);
    for (int i = 0; i < n; i++) {
        mz_zip_archive_file_stat s;
        if (mz_zip_reader_file_stat(&z, i, &s))
            add_ent(s.m_filename, s.m_uncomp_size, s.m_comp_size, s.m_time, s.m_is_directory, s.m_is_encrypted);
    }
    mz_zip_reader_end(&z);
    return true;
}

static bool list_tar(void) {  // lines like "-rw-r--r-- me/me   1234 2026-12-24 17:30 name"
    const char *av[] = { "tar", "-tvf", path, NULL };
    int st;
    char *b = run_capture(av, &st);
    if (!b) return false;
    int k0 = nn;
    for (char *l = b, *nl; l && *l; l = nl ? nl + 1 : NULL) {
        nl = strchr(l, '\n');
        if (nl) *nl = 0;
        unsigned long long size;
        int k = 0;
        struct tm t = { .tm_isdst = -1 };
        if (sscanf(l, "%*s %*s %llu %d-%d-%d %d:%d%n", &size, &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min,
                &k) != 6 ||
            !k)
            continue;
        t.tm_year -= 1900;
        t.tm_mon--;
        char *n = l + k;
        while (*n && *n != ' ') n++;
        if (*n) n++;
        char *a = *l == 'l' ? strstr(n, " -> ") : *l == 'h' ? strstr(n, " link to ") : NULL;
        if (a) *a = 0;
        size_t z = strlen(n);
        add_ent(n, size, 0, mktime(&t), *l == 'd' || (z && n[z - 1] == '/'), false);
    }
    free(b);
    damaged = st != 0 && nn > k0;
    return !st || nn > k0;
}

static bool is_tar(const char *p) {
    const char *b = base_name(p);
    return ext_in(p, "tar tgz txz tbz tbz2 tzst") || strcasestr(b, ".tar.");
}

static void do_list(void) {
    struct stat s;
    damaged = false;
    if (stat(path, &s)) {
        snprintf(J.msg, sizeof(J.msg), "%s", strerror(errno));
        J.bad = true;
        return;
    }
    u8 h[4] = { 0 };
    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f >= 0) {
        if (read(f, h, 4) < 0) h[0] = 0;
        close(f);
    }
    kind = !memcmp(h, "PK", 2) || ext_in(path, "zip") ? ZIP : is_tar(path) ? TAR : GZ;
    bool ok;
    if (kind == ZIP) ok = list_zip();
    else {
        ok = list_tar();
        if (ok) kind = TAR;
        else if (h[0] == 0x1F && h[1] == 0x8B) {
            u32 size = 0;
            f = open(path, O_RDONLY | O_CLOEXEC);
            if (f >= 0) {
                if (pread(f, &size, 4, s.st_size - 4) != 4) size = 0;
                close(f);
            }
            char n[256];
            snprintf(n, sizeof(n), "%s", base_name(path));
            size_t l = strlen(n);
            if (l > 3) n[l - 3] = 0;
            add_ent(n, size, s.st_size, s.st_mtime, false, false);
            kind = GZ;
            ok = true;
        }
    }
    if (!ok) {
        J.bad = true;
        if (!*J.msg) snprintf(J.msg, sizeof(J.msg), "This is not an archive, or it is damaged.");
    }
}

static void take_out(struct task *t) {  // everything, or the names in J
    mkdirs(J.dst);
    if (kind == GZ) {
        char to[PATH_MAX];
        snprintf(to, sizeof(to), "%s", free_name(J.dst, E[0].name));
        int o = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (o < 0) {
            J.bad = true;
            snprintf(J.msg, sizeof(J.msg), "%s", strerror(errno));
            return;
        }
        char *av[] = { "gzip", "-dc", path, NULL };
        J.bad = run_in(t, NULL, av, o) != 0;
        if (close(o)) J.bad = true;
        if (J.bad) snprintf(J.msg, sizeof(J.msg), "The file could not be unpacked. It may be damaged.");
        return;
    }
    char **av = calloc(J.n * 2 + 8, sizeof(char *));
    int k = 0;
    if (kind == ZIP) {
        av[k++] = "unzip";
        av[k++] = "-qo";
        av[k++] = path;
    } else {
        av[k++] = "tar";
        av[k++] = "-xf";
        av[k++] = path;
        av[k++] = "-C";
        av[k++] = J.dst;
    }
    int k0 = k;
    for (int i = 0; i < J.n; i++) {
        size_t l = strlen(J.names[i]);
        bool dir = l && J.names[i][l - 1] == '/';
        if (kind == ZIP) {
            av[k++] = glob_safe(J.names[i], dir ? "*" : "");
        } else {
            if (dir) J.names[i][l - 1] = 0;
            av[k++] = glob_safe(J.names[i], "");
        }
    }
    int k1 = k;
    if (kind == ZIP) {
        av[k++] = "-d";
        av[k++] = J.dst;
    }
    int r = run_in(t, NULL, av, -1);
    for (int i = k0; i < k1; i++) free(av[i]);
    free(av);
    if (r) {
        J.bad = true;
        snprintf(J.msg, sizeof(J.msg),
            t->stop      ? "Stopped."
                : locked ? "Files with a password cannot be unpacked by VectraOS yet."
                         : "Not everything could be unpacked. The archive may be damaged, or the disk is full.");
    }
}

static bool in_names(const char *n) {
    for (int i = 0; i < J.n; i++) {
        size_t l = strlen(J.names[i]);
        if (!l) continue;
        if (J.names[i][l - 1] == '/' ? !strncmp(n, J.names[i], l) : !strcmp(n, J.names[i])) return true;
    }
    return false;
}

static bool zip_in(mz_zip_archive *w, const char *file, const char *name, struct task *t) {
    struct stat s;
    if (stat(file, &s)) return false;
    if (S_ISDIR(s.st_mode)) {
        bool ok = mz_zip_writer_add_mem(w, sfmt("%s/", name), "", 0, 0);
        DIR *d = opendir(file);
        char n[PATH_MAX];
        snprintf(n, sizeof(n), "%s", name);
        for (struct dirent *e; ok && d && (e = readdir(d));)
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                char p[PATH_MAX], q[PATH_MAX];
                snprintf(p, sizeof(p), "%s/%s", file, e->d_name);
                snprintf(q, sizeof(q), "%s/%s", n, e->d_name);
                ok = zip_in(w, p, q, t);
            }
        if (d) closedir(d);
        return ok;
    }
    if (!S_ISREG(s.st_mode)) return true;
    task_wake(t);
    FILE *f = fopen(file, "rbe");
    if (!f) return false;
    time_t m = s.st_mtime;
    bool ok = mz_zip_writer_add_cfile(w, name, f, s.st_size, &m, NULL, 0, 6, NULL, 0, NULL, 0);
    fclose(f);
    return ok;
}

// 3: with the files in J added to the folder J.dst, 4: without the names in J, 6: a new archive
static void rewrite(struct task *t) {
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    mz_zip_archive r = { 0 }, w = { 0 };
    bool have = J.op != 6 && mz_zip_reader_init_file(&r, path, 0),
         ok = (have || J.op == 6) && mz_zip_writer_init_file(&w, tmp, 0);
    int n = have ? mz_zip_reader_get_num_files(&r) : 0;
    char (*fresh)[PATH_MAX] = J.op != 4 ? malloc(MAX(J.n, 1) * sizeof(*fresh)) : NULL;
    if (fresh)
        for (int i = 0; i < J.n; i++) snprintf(fresh[i], sizeof(*fresh), "%s%s", J.dst, base_name(J.names[i]));
    for (int i = 0; ok && i < n && !t->stop; i++) {
        char nm[PATH_MAX];
        mz_zip_reader_get_filename(&r, i, nm, sizeof(nm));
        bool out = J.op == 4 && in_names(nm);
        for (int k = 0; fresh && k < J.n && !out; k++) {
            size_t l = strlen(fresh[k]);
            out = !strncmp(nm, fresh[k], l) && (!nm[l] || nm[l] == '/');
        }
        if (!out) ok = mz_zip_writer_add_from_zip_reader(&w, &r, i);
        t->progress = (float)i / n;
        task_wake(t);
    }
    t->progress = -1;
    for (int i = 0; ok && fresh && i < J.n && !t->stop; i++) ok = zip_in(&w, J.names[i], fresh[i], t);
    if (ok) ok = mz_zip_writer_finalize_archive(&w);
    if (!mz_zip_writer_end(&w)) ok = false;
    if (have) mz_zip_reader_end(&r);
    free(fresh);
    if (ok && !t->stop) ok = !rename(tmp, path);
    else {
        unlink(tmp);
        ok = false;
    }
    if (!ok) {
        J.bad = true;
        snprintf(J.msg, sizeof(J.msg),
            t->stop ? "Stopped. The archive is as it was." : "The archive could not be changed: %s",
            errno ? strerror(errno) : "it may be damaged");
    }
}

static void check(struct task *t) {
    if (kind == ZIP) {
        mz_zip_archive z = { 0 };
        int bad = 0;
        if (!mz_zip_reader_init_file(&z, path, 0)) bad = 1;
        else {
            int n = mz_zip_reader_get_num_files(&z);
            for (int i = 0; i < n && !t->stop; i++) {
                mz_zip_archive_file_stat s;
                if (!mz_zip_reader_file_stat(&z, i, &s) ||
                    (!s.m_is_encrypted && !s.m_is_directory && !mz_zip_validate_file(&z, i, 0))) {
                    if (!bad++) snprintf(J.msg, sizeof(J.msg), "“%s” is damaged.", s.m_filename);
                }
                t->progress = (float)i / n;
                task_wake(t);
            }
            mz_zip_reader_end(&z);
        }
        J.bad = bad;
        if (bad > 1) snprintf(J.msg, sizeof(J.msg), "%d files are damaged.", bad);
    } else {
        char *av[] = { kind == GZ ? "gzip" : "tar", kind == GZ ? "-t" : "-tf", path, NULL };
        J.bad = run_in(t, NULL, av, -1) != 0;
        if (J.bad) snprintf(J.msg, sizeof(J.msg), "The archive is damaged.");
    }
    if (!J.bad) snprintf(J.msg, sizeof(J.msg), "The archive is in good order.");
}

static int row_cmp(const void *a, const void *b) {
    const struct row *x = a, *y = b;
    return x->dir != y->dir ? y->dir - x->dir : strverscmp(x->name, y->name);
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(((const struct row *)a)->name, ((const struct row *)b)->name);
}

static void rows(void) {  // the folder that is shown; folders also exist without an entry of their own
    for (int i = 0; i < nl; i++) free(L[i].name);
    nl = 0;
    last = -1;
    size_t p = strlen(cwd);
    L = realloc(L, (ne + 1) * sizeof(*L));
    for (int i = 0; i < ne; i++) {
        const char *n = E[i].name;
        if (strncmp(n, cwd, p) || !n[p]) continue;
        const char *s = strchr(n + p, '/');
        int k = s ? s - n - p : (int)strlen(n + p);
        L[nl++] = (struct row){ strndup(n + p, k), s && s[1] ? NULL : &E[i], E[i].size, !E[i].dir,
            s != NULL || E[i].dir, false };
    }
    if (nl) qsort(L, nl, sizeof(*L), name_cmp);
    int o = 0;
    for (int i = 0; i < nl; i++) {
        if (o && !strcmp(L[o - 1].name, L[i].name) && L[o - 1].dir == L[i].dir && L[i].dir) {
            L[o - 1].size += L[i].size;
            L[o - 1].files += L[i].files;
            if (!L[o - 1].e) L[o - 1].e = L[i].e;
            free(L[i].name);
        } else L[o++] = L[i];
    }
    nl = o;
    if (nl) qsort(L, nl, sizeof(*L), row_cmp);
}

static void job(struct task *t) {
    errno = 0;
    J.bad = false;
    *J.msg = 0;
    if (J.op == 1) do_list();
    else if (J.op == 2) take_out(t);
    else if (J.op == 5) check(t);
    else rewrite(t);
}

static void start(int op) {
    if (work.state) return;
    extern void job_done(struct task *);
    J.op = op;
    task_start(&work, job, job_done, NULL);
    if (op == 1) nn = 0, nlocked = false;
}

static void reload(void) {
    loaded = false;
    N_ = NULL;
    nn = capn = 0;
    nlocked = false;
    if (!work.state) {
        J.op = 1;
        extern void job_done(struct task *);
        task_start(&work, job, job_done, NULL);
    }
}

void job_done(struct task *t) {
    (void)t;
    int op = J.op;
    if (op == 1) {
        for (int i = 0; i < ne; i++) free(E[i].name);
        free(E);
        E = N_;
        ne = nn;
        N_ = NULL;
        locked = nlocked;
        loaded = true;
        snprintf(err, sizeof(err), "%s", J.bad ? J.msg : "");
        size_t p = strlen(cwd);
        bool there = !p;
        for (int i = 0; i < ne && !there; i++) there = !strncmp(E[i].name, cwd, p);
        if (!there) *cwd = 0;
        rows();
        win_title(win, base_name(path));
        return;
    }
    for (int i = 0; i < J.n; i++) free(J.names[i]);
    free(J.names);
    J.names = NULL;
    J.n = 0;
    if (*J.msg) say(J.msg, J.bad);
    if (op == 2) {
        if (*J.open) {
            if (!J.bad) open_file(J.open);
        } else if (!J.bad) {
            say(sfmt("Unpacked into “%s”", base_name(J.dst)), false);
            launch(sfmt("files %s", shell_quote(J.dst)));
        }
        *J.open = 0;
    }
    if (op != 2 && op != 5) reload();
}

static void job_name(const char *n) {
    J.names = realloc(J.names, (J.n + 1) * sizeof(char *));
    J.names[J.n++] = strdup(n);
}

static int nsel(void) {
    int n = 0;
    for (int i = 0; i < nl; i++) n += L[i].sel;
    return n;
}

static void sel_names(void) {
    for (int i = 0; i < nl; i++)
        if (L[i].sel) job_name(sfmt("%s%s%s", cwd, L[i].name, L[i].dir ? "/" : ""));
}

static const char *home_of(void) {  // next to the archive: a folder of its own, unless there is only one thing inside
    static char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s", path);
    char *s = strrchr(d, '/');
    if (s) s[s == d] = 0;
    if (access(d, W_OK)) snprintf(d, sizeof(d), "%s/Downloads", home_dir());
    char top[256] = "";
    bool one = true;
    for (int i = 0; i < ne && one; i++) {
        int k = strcspn(E[i].name, "/");
        if (!*top) snprintf(top, sizeof(top), "%.*s", k, E[i].name);
        else one = (int)strlen(top) == k && !strncmp(top, E[i].name, k);
    }
    if (one && access(sfmt("%s/%s", d, top), F_OK)) return d;
    char n[256];
    snprintf(n, sizeof(n), "%s", base_name(path));
    char *t = strcasestr(n, ".tar");
    if (!t) t = strrchr(n, '.');
    if (t && t != n) *t = 0;
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s", free_name(d, n));
    snprintf(d, sizeof(d), "%s", full);
    return d;
}

static void open_row(int i) {
    if (L[i].dir) {
        size_t n = strlen(cwd);
        snprintf(cwd + n, sizeof(cwd) - n, "%s/", L[i].name);
        rows();
        sc = (struct scroll){ 0 };
        return;
    }
    if (work.state) return;
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s/.cache/aura/archiver-XXXXXX", home_dir());
    mkdirs(sfmt("%s/.cache/aura", home_dir()));
    if (!mkdtemp(d)) return;
    snprintf(J.dst, sizeof(J.dst), "%s", d);
    snprintf(J.open, sizeof(J.open), "%s/%s%s", d, kind == GZ ? "" : cwd, L[i].name);
    job_name(sfmt("%s%s", cwd, L[i].name));
    start(2);
}

static void open_arch(const char *p) {
    char f[PATH_MAX];
    if (!realpath(p, f)) snprintf(f, sizeof(f), "%s", p);
    snprintf(path, sizeof(path), "%s", f);
    *cwd = 0;
    reload();
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (u->dropped) {
        if (loaded && *path && kind == ZIP && !*err && !ext_in(u->dropped, "zip tar gz tgz")) {
            job_name(u->dropped);
            snprintf(J.dst, sizeof(J.dst), "%s", cwd);
            start(3);
        } else open_arch(u->dropped);
    }
    struct rect b, r = header_bar(u, 46, &b);
    bool on = loaded && *path && !*err, idle = !work.state;
    int off = on && idle ? 0 : B_OFF;
    b = center(b, b.w, 32);
    if (icon_button(u, cut_left(&b, 32), "folder-open", "Open an archive (Ctrl+O)", 0) || ui_key(u, M_CTRL, 'O')) {
        picking = 1;
        pick = (struct picker){ .open = true, .exts = "zip tar gz tgz xz bz2 zst txz", .title = "Open an archive" };
    }
    cut_left(&b, 4);
    if (icon_button(u, cut_left(&b, 32), "file-plus", "New archive (Ctrl+N)", idle ? 0 : B_OFF) ||
        (idle && ui_key(u, M_CTRL, 'N'))) {
        picking = 2;
        pick = (struct picker){ .open = true, .save = true, .exts = "zip", .title = "New archive" };
        strcpy(pick.name, "Archive.zip");
    }
    int n = nsel();
    if (icon_button(u, cut_right(&b, 32), "menu", "More", off)) menu_open(u, "arch");
    cut_right(&b, 6);
    if (button(u, cut_right(&b, 118), n ? "download|Take out" : "download|Unpack all", B_PRIMARY | off)) {
        picking = 3;
        pick = (struct picker){ .open = true, .dirs = true, .title = "Where to?" };
        char *h = (char *)home_of();
        if (!n) {
            snprintf(J.dst, sizeof(J.dst), "%s", h);
            start(2);
            picking = 0;
            pick.open = false;
        }
    }
    cut_right(&b, 6);
    if (kind == ZIP) {
        if (icon_button(u, cut_right(&b, 32), "trash", "Delete from the archive (Del)", n && !off ? 0 : B_OFF))
            picking = 9;
        cut_right(&b, 2);
        if (icon_button(u, cut_right(&b, 32), "plus", "Add files", off)) {
            picking = 4;
            pick = (struct picker){ .open = true, .title = "Add a file" };
        }
    }
    text_in(u->c, inset2(b, 12, 0), A_LEFT, F_MED, T.fs, *path ? base_name(path) : "Archives", T.text);
    if (!*path)
        empty_state(u, r, "archive", "No archive is open", "Drop a zip or tar file here, or open one with Ctrl+O.");
    else if (!loaded) spinner(u, center(r, 36, 36));
    else if (*err) empty_state(u, r, "warning", "This archive cannot be opened", err);
    else {
        if (locked || damaged) {
            struct rect w = cut_top(&r, 32);
            fill(u->c, w, alpha(T.warn, 0.18f));
            text_in(u->c, w, A_CENTER, F_REG, T.fs,
                locked ? "Some files have a password. VectraOS cannot unpack those yet."
                       : "The archive ends too early. What is shown can still be taken out.",
                T.text);
        }
        struct rect p = cut_top(&r, 34);
        p = inset2(p, 12, 3);
        if (icon_button(u, cut_left(&p, 28), "arrow-up", "Up (Backspace)", *cwd ? 0 : B_OFF) ||
            (*cwd && ui_key(u, 0, KEY_BACKSPACE))) {
            size_t k = strlen(cwd);
            cwd[k - 1] = 0;
            char *s = strrchr(cwd, '/');
            if (s) s[1] = 0;
            else *cwd = 0;
            rows();
        }
        cut_left(&p, 8);
        if (button(u, cut_left(&p, text_w(F_MED, T.fs, base_name(path)) + 18), base_name(path), B_GHOST | B_SMALL)) {
            *cwd = 0;
            rows();
        }
        char q[PATH_MAX];
        snprintf(q, sizeof(q), "%s", cwd);
        int at = 0;
        for (char *s = strtok(q, "/"); s; s = strtok(NULL, "/")) {
            at += strlen(s) + 1;
            text_in(u->c, cut_left(&p, 14), A_CENTER, F_REG, T.fs, "/", T.faint);
            float w = text_w(F_MED, T.fs, s) + 18;
            if (p.w < w) break;
            if (button(u, cut_left(&p, w), s, B_GHOST | B_SMALL)) {
                cwd[at] = 0;
                rows();
                break;
            }
        }
        struct rect ft = cut_bottom(&r, 28);
        u64 tot = 0;
        int files = 0;
        for (int i = 0; i < nl; i++)
            if (!n || L[i].sel) tot += L[i].size, files += L[i].files;
        struct stat s;
        caption(u, inset2(ft, 14, 0),
            sfmt("%d file%s, %s%s", files, files == 1 ? "" : "s", size_str(tot),
                !n && !*cwd && !stat(path, &s) ? sfmt(" (packed %s)", size_str(s.st_size))
                    : n                        ? " selected"
                                               : ""),
            A_LEFT);
        struct rect hd = cut_top(&r, 24);
        caption(u, R(hd.x + 50, hd.y, 200, 24), "Name", A_LEFT);
        caption(u, R(hd.x + hd.w - 270, hd.y, 90, 24), "Size", A_RIGHT);
        caption(u, R(hd.x + hd.w - 160, hd.y, 150, 24), "Changed", A_LEFT);
        fill(u->c, R(hd.x, hd.y + 23, hd.w, 1 / u->c->s), T.line);
        struct rect c = scroll_begin(u, r, &sc);
        int todo = -1;
        for (int i = MAX(0, (int)(sc.y / 34) - 1); i < nl; i++) {
            struct rect k = R(c.x + 8, c.y + 4 + i * 34, c.w - 20, 32);
            if (k.y > r.y + r.h) break;
            int h = list_row(u, k, (void *)(size_t)(i * 8 + 3), L[i].sel);
            if (h & (H_CLICK | H_RCLICK)) {
                if (h & H_CLICK && u->mods & M_CTRL) L[i].sel = !L[i].sel;
                else if (h & H_CLICK && u->mods & M_SHIFT && last >= 0)
                    for (int z = 0; z < nl; z++) L[z].sel = z >= MIN(i, last) && z <= MAX(i, last);
                else if (!(h & H_RCLICK && L[i].sel))
                    for (int z = 0; z < nl; z++) L[z].sel = z == i;
                if (!(u->mods & M_SHIFT)) last = i;
            }
            if (h & H_DBL) todo = i;
            if (h & H_RCLICK) menu_open(u, "row");
            file_icon(u->c, L[i].name, L[i].dir, R(k.x + 10, k.y + 5, 22, 22));
            text_in(u->c, R(k.x + 42, k.y, k.w - 320, 32), A_LEFT, F_REG, T.fs, L[i].name, T.text);
            text_in(u->c, R(k.x + k.w - 258, k.y, 90, 32), A_RIGHT, F_REG, T.fs - 1,
                L[i].dir ? sfmt("%d file%s", L[i].files, L[i].files == 1 ? "" : "s") : size_str(L[i].size), T.dim);
            if (L[i].e && L[i].e->t > 0)
                text_in(u->c, R(k.x + k.w - 148, k.y, 146, 32), A_LEFT, F_REG, T.fs - 1, when_str(L[i].e->t), T.dim);
        }
        scroll_end(u, r, &sc, nl * 34 + 10);
        if (!nl)
            empty_state(u, r, "archive", "Empty", kind == ZIP ? "Add files with the plus, or drop them here." : "");
        if (ui_key(u, 0, KEY_ENTER) && n == 1)
            for (int i = 0; i < nl; i++)
                if (L[i].sel) todo = i;
        int d = ui_key(u, 0, KEY_DOWN) - ui_key(u, 0, KEY_UP);
        if (d && nl) {
            last = CLAMP(last + d, 0, nl - 1);
            for (int z = 0; z < nl; z++) L[z].sel = z == last;
            float y = last * 34;
            if (y < sc.to) sc.to = y;
            else if (y + 40 > sc.to + r.h) sc.to = y + 40 - r.h;
        }
        if (ui_key(u, M_CTRL, 'A'))
            for (int z = 0; z < nl; z++) L[z].sel = true;
        if (kind == ZIP && n && idle && ui_key(u, 0, KEY_DELETE)) picking = 9;
        if (todo >= 0) {
            open_row(todo);
            u->again = true;
        }
        int m = menu(u, "row",
            kind == ZIP ? "external:Open|download:Take out…|-|trash:Delete from the archive\tDel"
                        : "external:Open|download:Take out…");
        if (m == 0) {
            for (int i = 0; i < nl; i++)
                if (L[i].sel) {
                    open_row(i);
                    break;
                }
        } else if (m == 1) {
            picking = 3;
            pick = (struct picker){ .open = true, .dirs = true, .title = "Where to?" };
        } else if (m == 3) picking = 9;
    }
    int m = menu(u, "arch", "download:Unpack all to another folder…|check-circle:Check the archive");
    if (m == 0) {
        for (int i = 0; i < nl; i++) L[i].sel = false;
        picking = 5;
        pick = (struct picker){ .open = true, .dirs = true, .title = "Where to?" };
    }
    if (m == 1) start(5);
    if (work.state && loaded) {
        struct rect q = R(u->w / 2 - 150, u->h - 78, 300, 44);
        shadow(u->c, q, 12, 20, 6, 0x60000000);
        round_fill(u->c, q, 12, T.card);
        progress(u, R(q.x + 16, q.y + 20, 180, 4), work.progress);
        if (button(u, R(q.x + 212, q.y + 7, 76, 30), "Stop", 0)) work.stop = true;
        ui_wake(u, 0.05);
    }
    if (filepick(u, &pick)) {
        int k = picking;
        picking = 0;
        if (k == 1) open_arch(pick.path);
        else if (k == 2) {
            snprintf(path, sizeof(path), "%s", pick.path);
            if (!ext_in(path, "zip")) strncat(path, ".zip", sizeof(path) - strlen(path) - 1);
            *cwd = 0;
            *J.dst = 0;
            kind = ZIP;
            *err = 0;
            start(6);
        } else if (k == 3 || k == 5) {
            if (k == 3) sel_names();
            snprintf(J.dst, sizeof(J.dst), "%s", pick.path);
            start(2);
        } else if (k == 4) {
            job_name(pick.path);
            snprintf(J.dst, sizeof(J.dst), "%s", cwd);
            start(3);
        }
    }
    if (picking == 9) {
        int k = confirm(u, "Delete from the archive?",
            n == 1 ? "This cannot be taken back." : sfmt("%d entries will be deleted. This cannot be taken back.", n),
            "Delete", "Keep", B_DANGER);
        if (k == 1) {
            sel_names();
            start(4);
        }
        if (k) picking = 0;
    }
    say_frame(u);
}

int app_archiver(int argc, char **argv) {
    prefs_load();
    int i = argc > 1 && !strcmp(argv[1], "-e") ? 2 : 1;
    win = win_open("Archives", "archiver", 780, 520, 0, frame, NULL);
    if (argc > i) open_arch(argv[i]);
    return app_run();
}
