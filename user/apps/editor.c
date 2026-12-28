// SPDX-License-Identifier: GPL-3.0-or-later
// Forge: the code editor. Files in tabs, a project tree, search in all files, and a Run button that knows the full and
// the light version of every language.
#include "edit.h"

struct doc {
    struct edit e;
    char path[PATH_MAX], name[128], args[256];
    struct timespec mt;
    off_t size;
    bool changed, tmp;
};

static struct doc *docs[64];
static int ndocs, cur = -1;
static struct win *win;
static bool take_focus;
static char root[PATH_MAX], last_dir[PATH_MAX];
// the side bar: files, search, outline, run; the panel: output, terminal, problems
enum { S_FILES, S_FIND, S_LIST, S_RUN };
enum { B_OUT, B_SHELL, B_BAD };
static int side = 1, side_tab, panel, panel_tab, o_wrap, o_nums = 1, o_words = 1, o_map = 1, o_open = 1;
static float side_w = 240, panel_h = 230, o_size;
// two files side by side; the one with the cursor is the current one
static struct doc *pane[2];
static int pane_on;
static bool split;
static float split_at;
static char o_scheme[24];
static char recent[14][PATH_MAX];
static int nrecent;
static struct doc *doc(void) { return cur >= 0 && cur < ndocs ? docs[cur] : NULL; }
static bool dirty(const struct doc *d) { return ed_dirty(&d->e); }

static const struct scheme *scheme(void) {
    for (int i = 0; i < nterm_schemes; i++)
        if (!strcmp(term_schemes[i].name, o_scheme)) return &term_schemes[i];
    return NULL;
}

static u64 memory(void) {
    static u64 m;
    if (!m) {
        struct vx_sysstat s;
        m = vx_sysstat(&s) ? 8ull << 30 : s.mem_total;
        const char *t = getenv("FORGE_MEM");
        if (t) m = strtoull(t, NULL, 0) << 20;
    }
    return m;
}

static const char *work_dir(void) {
    static char p[64];
    snprintf(p, sizeof(p), "/tmp/.forge-%u", getuid());
    if (mkdir(p, 0700) && errno == EEXIST) {
        struct stat s;
        if (lstat(p, &s) || !S_ISDIR(s.st_mode) || s.st_uid != getuid()) snprintf(p, sizeof(p), "%s", home_dir());
    }
    return p;
}

static void dir_of(const char *p, char *o) {
    snprintf(o, PATH_MAX, "%s", p);
    char *s = strrchr(o, '/');
    if (s && s != o) *s = 0;
    else if (s) s[1] = 0;
    else strcpy(o, ".");
}

// ---- settings of this app -----------------------------------------------------------------------
static void conf_save(void) {
    char *b = malloc(20000), *o = b;
    o += sprintf(o,
        "root=%s\nside=%d\nside_w=%.0f\npanel_h=%.0f\nwrap=%d\nnumbers=%d\nwords=%d\nmap=%d\nopen=%d\nsize=%.1f\ncolours=%s\n",
        root, side, side_w, panel_h, o_wrap, o_nums, o_words, o_map, o_open, o_size, o_scheme);
    for (int i = 0; i < nrecent; i++)
        if (o - b < 14000) o += sprintf(o, "recent=%.1000s\n", recent[i]);
    write_file(config_path("forge.conf"), b, o - b);
    free(b);
}

static void conf_load(void) {
    char *t = read_file(config_path("forge.conf"), NULL);
    if (!t) return;
    for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
        char *v = strchr(l, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(l, "root")) snprintf(root, sizeof(root), "%s", v);
        else if (!strcmp(l, "side")) side = atoi(v) != 0;
        else if (!strcmp(l, "side_w")) side_w = clampf(atof(v), 140, 600);
        else if (!strcmp(l, "panel_h")) panel_h = clampf(atof(v), 80, 900);
        else if (!strcmp(l, "wrap")) o_wrap = atoi(v);
        else if (!strcmp(l, "numbers")) o_nums = atoi(v);
        else if (!strcmp(l, "words")) o_words = atoi(v);
        else if (!strcmp(l, "map")) o_map = atoi(v);
        else if (!strcmp(l, "open")) o_open = atoi(v);
        else if (!strcmp(l, "size")) o_size = atof(v);
        else if (!strcmp(l, "colours")) snprintf(o_scheme, sizeof(o_scheme), "%s", v);
        else if (!strcmp(l, "recent") && nrecent < LEN(recent)) snprintf(recent[nrecent++], PATH_MAX, "%s", v);
    }
    free(t);
    if (o_size) o_size = clampf(o_size, 8, 32);
    struct stat s;
    if (*root && (stat(root, &s) || !S_ISDIR(s.st_mode))) *root = 0;
}

static void remember(const char *p) {
    int i = 0;
    while (i < nrecent && strcmp(recent[i], p)) i++;
    if (i == nrecent) {
        if (nrecent < LEN(recent)) nrecent++;
        else i--;
    }
    memmove(recent[1], recent[0], i * sizeof(recent[0]));
    snprintf(recent[0], PATH_MAX, "%s", p);
    conf_save();
}

// ---- the project tree ---------------------------------------------------------------------------
struct node {
    char *path;
    int depth;
    bool dir, open;
};

static struct node *tree;
static int ntree, captree;
static char (*unfolded)[PATH_MAX];
static int nunfolded;
static struct scroll tree_sc;
static int tree_sel = -1;
static bool tree_old = true;

static int fold_at(const char *p) {
    for (int i = 0; i < nunfolded; i++)
        if (!strcmp(unfolded[i], p)) return i;
    return -1;
}

static void fold(const char *p) {
    int i = fold_at(p);
    if (i >= 0) memmove(unfolded[i], unfolded[i + 1], (--nunfolded - i) * sizeof(*unfolded));
    else {
        unfolded = realloc(unfolded, (nunfolded + 1) * sizeof(*unfolded));
        snprintf(unfolded[nunfolded++], PATH_MAX, "%s", p);
    }
    tree_old = true;
}

static int by_name(const void *a, const void *b) {
    const struct node *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    int r = strcasecmp(base_name(x->path), base_name(y->path));
    return r ? r : strcmp(x->path, y->path);
}

static void tree_dir(const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct node *l = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 4000) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
            (*e->d_name == '.' && !P.show_hidden && strcmp(e->d_name, ".gitignore")) || !strcmp(e->d_name, ".git"))
            continue;
        if (n == cap) l = realloc(l, (cap = cap * 2 + 32) * sizeof(*l));
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name) >= (int)sizeof(p)) continue;
        bool isd = e->d_type == DT_DIR;
        if (e->d_type == DT_LNK || e->d_type == DT_UNKNOWN) {
            struct stat s;
            isd = !stat(p, &s) && S_ISDIR(s.st_mode);
        }
        l[n++] = (struct node){ strdup(p), depth, isd, isd && fold_at(p) >= 0 };
    }
    closedir(d);
    if (n) qsort(l, n, sizeof(*l), by_name);
    for (int i = 0; i < n; i++) {
        if (ntree == captree) tree = realloc(tree, (captree = captree * 2 + 128) * sizeof(*tree));
        tree[ntree++] = l[i];
        if (l[i].open && depth < 30 && ntree < 20000) tree_dir(l[i].path, depth + 1);
    }
    free(l);
}

static void tree_scan(void) {
    for (int i = 0; i < ntree; i++) free(tree[i].path);
    ntree = 0;
    if (*root) tree_dir(root, 0);
    tree_old = false;
}

static void set_root(const char *p) {
    char a[PATH_MAX];
    if (realpath(p, a)) snprintf(root, sizeof(root), "%s", a);
    nunfolded = 0;
    tree_old = true;
    tree_sel = -1;
    tree_sc = (struct scroll){ 0 };
    side = 1;
    side_tab = 0;
    remember(root);
}

// ---- documents ----------------------------------------------------------------------------------
static void stamp(struct doc *d) {
    struct stat s;
    if (*d->path && !stat(d->path, &s)) {
        d->mt = s.st_mtim;
        d->size = s.st_size;
    }
    d->changed = false;
}

static const char *first_text(struct edit *e) {
    static char b[128];
    snprintf(b, sizeof(b), "%.*s", MIN(e->ln[0].n, 120), e->ln[0].n ? e->ln[0].s : "");
    return b;
}

static struct doc *doc_new(void) {
    if (ndocs == LEN(docs)) {
        say("Too many files are open.", true);
        return NULL;
    }
    struct doc *d = calloc(1, sizeof(*d));
    ed_init(&d->e);
    docs[ndocs++] = d;
    cur = ndocs - 1;
    take_focus = true;
    return d;
}

static void out_forget(struct doc *d);

static void doc_free(int i) {
    if (i < 0 || i >= ndocs) return;
    for (int k = 0; k < 2; k++)
        if (pane[k] == docs[i]) pane[k] = NULL;
    out_forget(docs[i]);
    ed_free(&docs[i]->e);
    free(docs[i]);
    memmove(&docs[i], &docs[i + 1], (--ndocs - i) * sizeof(docs[0]));
    if (cur > i || cur >= ndocs) cur--;
    if (cur < 0 && ndocs) cur = 0;
    take_focus = true;
}

static struct doc *open_path(const char *p) {
    char a[PATH_MAX];
    if (!realpath(p, a)) {
        if (errno != ENOENT) {
            say(sfmt("%s: %s", base_name(p), strerror(errno)), true);
            return NULL;
        }
        char w[PATH_MAX] = "";
        if (*p != '/' && getcwd(w, sizeof(w) - 1)) snprintf(a, sizeof(a), "%.2000s/%.2000s", w, p);
        else snprintf(a, sizeof(a), "%s", p);
    }
    struct stat s;
    bool there = !stat(a, &s);
    if (there && S_ISDIR(s.st_mode)) {
        set_root(a);
        return NULL;
    }
    for (int i = 0; i < ndocs; i++)
        if (!strcmp(docs[i]->path, a)) {
            cur = i;
            take_focus = true;
            return docs[i];
        }
    if (ndocs == 1 && !*docs[0]->path && !dirty(docs[0]) && docs[0]->e.nl == 1 && !docs[0]->e.ln[0].n) doc_free(0);
    struct doc *d = doc_new();
    if (!d) return NULL;
    if (there && ed_load(&d->e, a)) {
        int k = errno;
        doc_free(ndocs - 1);
        say(k == EILSEQ      ? sfmt("“%s” is not a text file.", base_name(a))
                : k == EFBIG ? "This file is too large to edit."
                             : sfmt("%s: %s", base_name(a), strerror(k)),
            true);
        return NULL;
    }
    snprintf(d->path, sizeof(d->path), "%s", a);
    snprintf(d->name, sizeof(d->name), "%s", base_name(a));
    d->e.lang = lang_for(a, first_text(&d->e));
    if (d->e.lang->flags & LF_TABS && !d->e.spaced) d->e.spaces = false;
    if (access(a, W_OK) && there) d->e.ro = false;
    stamp(d);
    dir_of(a, last_dir);
    if (there) remember(a);
    return d;
}

static struct doc *from_template(const struct lang *L) {
    struct doc *d = doc_new();
    if (!d) return NULL;
    char t[2048], x[32];
    lang_hello(L, "untitled", x, t);
    snprintf(d->name, sizeof(d->name), "%s", x);
    ed_set(&d->e, t, strlen(t));
    d->e.lang = L;
    if (L->flags & LF_TABS) d->e.spaces = false;
    if (!strcmp(L->id, "ruby") || !strcmp(L->id, "yaml")) d->e.tab = 2;
    ed_goto(&d->e, d->e.nl - 1, 0);
    return d;
}

// 1 open a file, 2 open a folder, 3 save the current text
static struct picker pick;
static int pick_for;
static bool run_after;

static const char *code_dir(void) {
    static char p[PATH_MAX];
    if (*root) return root;
    if (*last_dir) return last_dir;
    snprintf(p, sizeof(p), "%s/Code", home_dir());
    struct stat s;
    if (stat(p, &s)) mkdir(p, 0755);
    return p;
}

static void ask_file(int what) {
    memset(&pick, 0, offsetof(struct picker, sc));
    pick.open = true;
    pick.loaded = false;
    pick.dirs = what == 2;
    pick.save = what == 3;
    pick.title = what == 1 ? "Open a file" : what == 2 ? "Open a folder" : "Save as";
    struct doc *d = doc();
    if (d && *d->path && what != 2) dir_of(d->path, pick.dir);
    else snprintf(pick.dir, sizeof(pick.dir), "%s", what == 2 && !*root ? home_dir() : code_dir());
    if (what == 3 && d) snprintf(pick.name, sizeof(pick.name), "%s", d->name);
    pick_for = what;
}

static bool save(struct doc *d) {
    if (!d) return false;
    if (!*d->path) {
        ask_file(3);
        return false;
    }
    if (ed_save(&d->e, d->path)) {
        say(sfmt("“%s” cannot be saved: %s", d->name, strerror(errno)), true);
        return false;
    }
    stamp(d);
    tree_old = true;
    if (d->e.lang == &langs[0]) d->e.lang = lang_for(d->path, first_text(&d->e));
    return true;
}

static void check_disk(void) {  // another program may have written our files
    for (int i = 0; i < ndocs; i++) {
        struct doc *d = docs[i];
        struct stat s;
        if (!*d->path || stat(d->path, &s) ||
            (s.st_mtim.tv_sec == d->mt.tv_sec && s.st_mtim.tv_nsec == d->mt.tv_nsec && s.st_size == d->size))
            continue;
        if (dirty(d)) {
            d->changed = true;
            d->mt = s.st_mtim;
            d->size = s.st_size;
        } else {
            struct caret c = d->e.c[0];
            struct scroll sc = d->e.sc;
            const struct lang *L = d->e.lang;
            if (!ed_load(&d->e, d->path)) {
                ed_goto(&d->e, c.p.l, c.p.c);
                d->e.sc = sc;
            }
            d->e.lang = L;
            stamp(d);
        }
    }
    tree_old = true;
}

// ---- running programs ---------------------------------------------------------------------------
// choice: 1 full, 2 light
static struct term *out, *sh;
static bool running;
static double run_t, run_len;
static int run_code;
static char run_file[PATH_MAX], run_what[64];
static u8 choice[64], warned[64];
static int ask_full;

static bool have(const char *t) {
    return !access(sfmt("/usr/bin/%s", t), X_OK) || !access(sfmt("/usr/lib/jvm/default/bin/%s", t), X_OK) ||
        !access(sfmt("/system/bin/%s", t), X_OK);
}

static const char *first_word(const char *c) { return sfmt("%.*s", (int)strcspn(c, " "), c); }
static bool full_ok(const struct lang *L) { return L->full && have(L->tool); }
static bool light_ok(const struct lang *L) { return L->micro && have(first_word(L->micro)); }
static bool same(const struct lang *L) { return L->full && L->micro && !strcmp(L->full, L->micro); }

static bool light(const struct lang *L) {
    int c = choice[L - langs];
    if (!L->micro || (!light_ok(L) && full_ok(L))) return false;
    if (!L->full || !full_ok(L) || same(L)) return true;
    if (c) return c == 2;
    return !strcmp(P.micro, "micro") || (strcmp(P.micro, "full") && memory() <= 4ull << 30);
}

static bool runs(const struct doc *d) { return d && (d->e.lang->full || d->e.lang->micro); }

static void run_cmd(const char *dir, const char *cmd, const char *what) {
    if (out) term_close(out);
    static char c[12000];
    snprintf(c, sizeof(c), "printf '\\033[2m%%s\\033[0m\\n' %s; %s", shell_quote(cmd), cmd);
    setenv("VX_LANG_QUIET", "1", 1);
    out = term_open(dir, c);
    running = true;
    run_t = now_s();
    panel = 1;
    panel_tab = 0;
    snprintf(run_what, sizeof(run_what), "%s", what);
}

static bool up_has(const char *dir, const char *name, char *found) {
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", dir);
    while (*p) {
        if (!access(sfmt("%s/%s", p, name), R_OK)) {
            strcpy(found, p);
            return true;
        }
        char *s = strrchr(p, '/');
        if (!s || s == p) break;
        *s = 0;
    }
    return false;
}

static void run(struct doc *d, bool sure) {
    if (!runs(d)) return;
    const struct lang *L = d->e.lang;
    int li = L - langs;
    bool mic = light(L);
    if (!(mic ? light_ok(L) : full_ok(L))) {
        say(access("/usr/bin", F_OK)
                ? sfmt("%s needs the language pack, which is not installed.", L->name)
                : sfmt("%s cannot run here: “%s” is missing.", L->name, mic ? first_word(L->micro) : L->tool),
            true);
        return;
    }
    if (!mic && !same(L) && memory() <= 4ull << 30 && !warned[li] && strcmp(L->tool, "browser") &&
        strcmp(L->tool, "sh") && strcmp(L->tool, "make") && strcmp(L->tool, "sqlite3") && !sure) {
        ask_full = li + 1;
        return;
    }
    warned[li] = 1;
    ask_full = 0;
    char dir[PATH_MAX], file[PATH_MAX], prog[PATH_MAX], cmd[8192], up[PATH_MAX];
    if (*d->path) {
        if (dirty(d) && !save(d)) return;
        dir_of(d->path, dir);
        snprintf(file, sizeof(file), "%s", base_name(d->path));
    } else {
        snprintf(dir, sizeof(dir), "%s", work_dir());
        snprintf(file, sizeof(file), "%s", d->name);
        size_t n;
        char *t = ed_text(&d->e, &n);
        if (write_file(sfmt("%s/%s", dir, file), t, n)) {
            free(t);
            say("The program cannot be written to /tmp.", true);
            return;
        }
        free(t);
    }
    snprintf(run_file, sizeof(run_file), "%s", file);
    char stem[128];
    snprintf(stem, sizeof(stem), "%s", file);
    char *dot = strrchr(stem, '.');
    if (dot && dot != stem) *dot = 0;
    snprintf(prog, sizeof(prog), "%s/%s.out", work_dir(), stem);
    const char *f = mic ? L->micro : L->full;
    if (!mic && !strcmp(L->id, "rust") && *d->path && up_has(dir, "Cargo.toml", up)) {
        f = "cargo run";
        strcpy(dir, up);
    }
    if (!mic && !strcmp(L->id, "go") && *d->path && up_has(dir, "go.mod", up)) f = "go run .";
    if (!strcmp(L->tool ? L->tool : "", "browser")) {
        launch(sfmt("browser %s", shell_quote(sfmt("%s/%s", dir, file))));
        return;
    }
    lang_cmd(cmd, sizeof(cmd), f, file, prog, d->args);
    ed_diag(&d->e, -1, false, NULL);
    run_cmd(dir, cmd, sfmt("%s%s", L->name, mic && !same(L) ? ", light" : ""));
}

// Finds the places of errors in what a compiler or interpreter has printed and marks the lines.
static bool file_at(const char *l, const char **rest) {
    const char *p = l;
    int n = strlen(run_file);
    while (n && (p = strstr(p, run_file))) {
        if (p == l || p[-1] == '/' || p[-1] == ' ' || p[-1] == '"' || p[-1] == '(' || p[-1] == ':') {
            *rest = p + n;
            return true;
        }
        p++;
    }
    return false;
}

static void find_errors(struct doc *d) {
    char *t = term_text(out), *line, *save_ = t, last[200] = "";
    int pend = -1, py = -1, count = 0;
    bool warn = false;
    while ((line = strsep(&save_, "\n"))) {
        const char *r;
        int ln = 0, n = 0;
        if (!strncmp(line, "error", 5) || !strncmp(line, "warning", 7)) {
            snprintf(last, sizeof(last), "%s", line);
            warn = *line == 'w';
        }
        if (file_at(line, &r)) {
            if (sscanf(r, "\", line %d", &ln) == 1) {
                py = ln - 1;
                continue;
            }
            if (sscanf(r, ":%d%n", &ln, &n) == 1 && ln > 0) {
                r += n;
                int c;
                if (sscanf(r, ":%d%n", &c, &n) == 1) r += n;
                while (*r == ':' || *r == ' ') r++;
                if (strstr(line, "--> ")) {
                    ed_diag(&d->e, ln - 1, warn, *last ? last : "error");
                    count++;
                    continue;
                }
                if (!strncmp(r, "note:", 5) || !strncmp(r, "in ", 3)) continue;
                if (!*r || *r == ')') {
                    if (pend < 0) pend = ln - 1;
                    continue;
                }
                bool w = !strncmp(r, "warning", 7);
                ed_diag(&d->e, ln - 1, w, r);
                count += !w;
                continue;
            }
            if (sscanf(r, " line %d", &ln) == 1 || sscanf(r, " on line %d", &ln) == 1) {
                ed_diag(&d->e, ln - 1, false, line);
                count++;
                continue;
            }
        } else if (run_code && !strncmp(line, "PHP ", 4)) snprintf(last, sizeof(last), "%s", line);
        if (py >= 0 && *line && *line != ' ' &&
            (strstr(line, "Error") || strstr(line, "Exception") || strstr(line, ": ") || strstr(line, "Interrupt"))) {
            ed_diag(&d->e, py, false, line);
            py = -1;
            count++;
            continue;
        }
        if (pend >= 0 && (strstr(line, "Error") || strstr(line, "panic") || strstr(line, "Exception"))) {
            ed_diag(&d->e, pend, false, line);
            pend = -1;
            count++;
        }
    }
    free(t);
    if (count && run_code)
        for (int i = 0; i < d->e.ndg; i++)
            if (!d->e.dg[i].warn) {
                ed_goto(&d->e, d->e.dg[i].l, 0);
                break;
            }
}

static void run_state(void) {
    if (!running || term_running(out, &run_code)) return;
    running = false;
    run_len = now_s() - run_t;
    for (int i = 0; i < ndocs; i++)
        if (!strcmp(*docs[i]->path ? base_name(docs[i]->path) : docs[i]->name, run_file)) {
            find_errors(docs[i]);
            break;
        }
    tree_old = true;
}

// ---- search in all files ------------------------------------------------------------------------
struct hit {
    char *path;
    int line, col, len;
    char text[160];
};

static struct hit *hits, *hits_new;
static int nhits, nhits_new;
static struct task finder;
static char q_find[128], q_done[128];
static int q_case;
static struct scroll hit_sc;

static bool skip_dir(const char *n) {
    return *n == '.' || !strcmp(n, "node_modules") || !strcmp(n, "target") || !strcmp(n, "__pycache__") ||
        !strcmp(n, "build") || !strcmp(n, "dist");
}

static void grep(struct task *t, const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d || depth > 20) {
        if (d) closedir(d);
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) && !t->stop && nhits_new < 3000) {
        if (*e->d_name == '.') continue;
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p)) continue;
        struct stat s;
        if (lstat(p, &s)) continue;
        if (S_ISDIR(s.st_mode)) {
            if (!skip_dir(e->d_name)) grep(t, p, depth + 1);
            continue;
        }
        if (!S_ISREG(s.st_mode) || s.st_size > 4 << 20) continue;
        size_t n;
        char *b = read_file(p, &n);
        if (!b) continue;
        if (memchr(b, 0, MIN(n, (size_t)4096))) {
            free(b);
            continue;
        }
        int line = 0, m = strlen(q_done);
        for (char *l = b; l && !t->stop && nhits_new < 3000; line++) {
            char *z = strchr(l, '\n');
            if (z) *z = 0;
            char *f = q_case ? strstr(l, q_done) : strcasestr(l, q_done);
            if (f) {
                if (nhits_new % 256 == 0) hits_new = realloc(hits_new, (nhits_new + 256) * sizeof(*hits_new));
                struct hit *h = &hits_new[nhits_new++];
                h->path = strdup(p);
                h->line = line;
                h->col = f - l;
                h->len = m;
                char *a = l;
                while (a < f && isspace((u8)*a)) a++;
                if (f - a > 60) {
                    a = f - 40;
                    while ((*a & 0xC0) == 0x80) a++;
                }
                snprintf(h->text, sizeof(h->text), "%s", a);
                for (char *c = h->text; *c; c++)
                    if (*c == '\t' || *c == '\r') *c = ' ';
            }
            l = z ? z + 1 : NULL;
        }
        free(b);
        task_wake(t);
    }
    closedir(d);
}

static void find_run(struct task *t) { grep(t, t->arg, 0); }

static void find_done(struct task *t) {
    free(t->arg);
    for (int i = 0; i < nhits; i++) free(hits[i].path);
    free(hits);
    hits = hits_new;
    nhits = nhits_new;
    hits_new = NULL;
    nhits_new = 0;
    hit_sc = (struct scroll){ 0 };
}

static void find_all(void) {
    if (!*q_find || !*root || finder.state) return;
    snprintf(q_done, sizeof(q_done), "%s", q_find);
    hits_new = NULL;
    nhits_new = 0;
    task_start(&finder, find_run, find_done, strdup(root));
}

// ---- commands -----------------------------------------------------------------------------------
enum {
    X_NONE,
    X_NEW,
    X_OPEN,
    X_FOLDER,
    X_SAVE,
    X_SAVEAS,
    X_SAVEALL,
    X_CLOSE,
    X_FIND,
    X_REPLACE,
    X_FINDALL,
    X_GOFILE,
    X_GOLINE,
    X_PALETTE,
    X_RUN,
    X_STOP,
    X_ARGS,
    X_MAKE,
    X_SIDE,
    X_PANEL,
    X_TERM,
    X_WRAP,
    X_NUMS,
    X_WORDS,
    X_BIG,
    X_SMALL,
    X_RESET,
    X_PREFS,
    X_COMMENT,
    X_DUP,
    X_LUP,
    X_LDOWN,
    X_UPPER,
    X_LOWER,
    X_SORT,
    X_TRIM,
    X_NEXT,
    X_PREV,
    X_UNFOLDER,
    X_HOME,
    X_FILES,
    X_LANGS,
    X_SYMBOL,
    X_BADNEXT,
    X_BADPREV,
    X_BADS,
    X_OUTPUT,
    X_VFILES,
    X_VLIST,
    X_VRUN,
    X_MAP,
    X_SPLIT,
    X_CLOSEALL,
    X_NEWTERM,
    X_FULL,
    X_HELP,
    X_KEYS,
    X_EDIT = 100  // + ED_UNDO …
};

static const struct {
    int id;
    const char *name, *key;
} CMDS[] = {
    { X_NEW, "New file", "Ctrl+N" },
    { X_OPEN, "Open a file…", "Ctrl+O" },
    { X_FOLDER, "Open a folder…", "Ctrl+Shift+O" },
    { X_SAVE, "Save", "Ctrl+S" },
    { X_SAVEAS, "Save as…", "Ctrl+Shift+S" },
    { X_SAVEALL, "Save all files", "" },
    { X_CLOSE, "Close the file", "Ctrl+W" },
    { X_UNFOLDER, "Close the folder", "" },
    { X_HOME, "Show the start page", "" },
    { X_RUN, "Run the program", "F5" },
    { X_STOP, "Stop the program", "Shift+F5" },
    { X_ARGS, "Set the arguments of the program…", "" },
    { X_MAKE, "Run make", "F7" },
    { X_FIND, "Find", "Ctrl+F" },
    { X_REPLACE, "Replace", "Ctrl+H" },
    { X_FINDALL, "Find in all files", "Ctrl+Shift+F" },
    { X_GOFILE, "Go to a file…", "Ctrl+P" },
    { X_GOLINE, "Go to a line…", "Ctrl+G" },
    { X_SYMBOL, "Go to a function or class…", "Ctrl+T" },
    { X_BADNEXT, "Next problem", "F8" },
    { X_BADPREV, "Previous problem", "Shift+F8" },
    { X_NEXT, "Next file", "Ctrl+Tab" },
    { X_PREV, "Previous file", "Ctrl+Shift+Tab" },
    { X_SIDE, "Show or hide the side bar", "Ctrl+B" },
    { X_VFILES, "Show the files", "Ctrl+Shift+E" },
    { X_VLIST, "Show the outline", "Ctrl+Shift+T" },
    { X_VRUN, "Show how the program runs", "" },
    { X_PANEL, "Show or hide the panel", "Ctrl+J" },
    { X_BADS, "Show the problems", "Ctrl+Shift+M" },
    { X_OUTPUT, "Show the output", "Ctrl+Shift+U" },
    { X_TERM, "Terminal", "Ctrl+`" },
    { X_NEWTERM, "New terminal", "" },
    { X_SPLIT, "Two files side by side on or off", "Ctrl+\\" },
    { X_MAP, "Small map of the file on or off", "" },
    { X_CLOSEALL, "Close all files", "" },
    { X_EDIT + ED_UNDO, "Undo", "Ctrl+Z" },
    { X_EDIT + ED_REDO, "Redo", "Ctrl+Y" },
    { X_EDIT + ED_ALL, "Select all", "Ctrl+A" },
    { X_EDIT + ED_NEXT, "Select the next same word", "Ctrl+D" },
    { X_EDIT + ED_DELLINE, "Delete the line", "Ctrl+Shift+K" },
    { X_EDIT + ED_INDENT, "Indent", "" },
    { X_EDIT + ED_OUTDENT, "Outdent", "" },
    { X_COMMENT, "Comment on or off", "Ctrl+/" },
    { X_DUP, "Duplicate the line", "Ctrl+Shift+D" },
    { X_LUP, "Move the line up", "Alt+Up" },
    { X_LDOWN, "Move the line down", "Alt+Down" },
    { X_UPPER, "Make UPPERCASE", "" },
    { X_LOWER, "Make lowercase", "" },
    { X_SORT, "Sort the lines", "" },
    { X_TRIM, "Remove spaces at the ends of lines", "" },
    { X_WRAP, "Wrap long lines on or off", "Alt+Z" },
    { X_NUMS, "Line numbers on or off", "" },
    { X_WORDS, "Suggestions on or off", "" },
    { X_BIG, "Larger text", "Ctrl++" },
    { X_SMALL, "Smaller text", "Ctrl+-" },
    { X_RESET, "Normal text size", "Ctrl+0" },
    { X_PREFS, "Preferences…", "Ctrl+," },
    { X_FILES, "Show in Files", "" },
    { X_LANGS, "The languages of this computer…", "" },
    { X_FULL, "Full screen", "F11" },
    { X_HELP, "Help for programming", "" },
    { X_KEYS, "Help for keys", "" },
};
static bool finding, replacing, args_open, prefs_open, start_page;

// ---- what the file defines ----------------------------------------------------------------------
static struct {
    struct doc *d;
    int rev, seen, n;
    const struct lang *L;
    double t;
    struct sym *s;
} ol;

static void out_forget(struct doc *d) {
    if (ol.d == d) ol.d = NULL;
}

// keeps the list up to date: at once for another file, a moment after the last key while typing
static void outline_now(struct ui *u, struct doc *d) {
    if (!d) {
        ol.n = 0;
        return;
    }
    struct edit *e = &d->e;
    if (ol.d == d && ol.rev == e->rev && ol.L == e->lang) return;
    if (ol.d == d && ol.L == e->lang) {
        if (ol.seen != e->rev) {
            ol.seen = e->rev;
            ol.t = now_s();
        }
        if (now_s() - ol.t < 0.35) {
            ui_wake(u, 0.36);
            return;
        }
    }
    if (!ol.s) ol.s = malloc(4000 * sizeof(*ol.s));
    ol.n = code_outline(e, ol.s, 4000);
    ol.d = d;
    ol.rev = ol.seen = e->rev;
    ol.L = e->lang;
}

static int sym_here(struct doc *d) {  // the innermost one around the cursor, -1 = none
    int l = d->e.c[0].p.l, best = -1;
    if (ol.d != d) return -1;
    for (int i = 0; i < ol.n && ol.s[i].l <= l; i++)
        if (ol.s[i].kind != 't' && ol.s[i].end >= l) best = i;
    return best;
}

static color sym_look(char kind, const char **ic) {
    static const struct {
        char k;
        const char *icon;
        int hk;
    } S[] = { { 'f', "cube", HK_FUNC }, { 'c', "shapes", HK_TYPE }, { 'm', "package", HK_PRE },
        { 'h', "hash", HK_HEAD }, { 'k', "key", HK_ATTR }, { 't', "flag", HK_CONST } };
    for (int i = 0; i < LEN(S); i++)
        if (S[i].k == kind) {
            *ic = S[i].icon;
            return hk_color(NULL, S[i].hk);
        }
    *ic = "code";
    return T.dim;
}

static void bad_step(struct doc *d, int dir) {
    if (!d || !d->e.ndg) {
        say("No problems are known. Running the program finds them.", false);
        return;
    }
    struct edit *e = &d->e;
    int l = e->c[0].p.l, best = -1, first = -1;
    for (int i = 0; i < e->ndg; i++) {
        int k = e->dg[i].l;
        if (dir > 0 ? k > l && (best < 0 || k < best) : k < l && k > best) best = k;
        if (first < 0 || (dir > 0 ? k < first : k > first)) first = k;
    }
    ed_goto(e, best < 0 ? first : best, 0);
    take_focus = true;
}

static int closing = -1, close_all;
static bool find_focus;

static struct {
    bool on, fresh;
    char q[256];
    int sel;
    struct scroll sc;
    char **f;
    int nf;
} pal;

static void pal_index(const char *dir, int depth, double until) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && pal.nf < 30000 && now_s() < until) {
        if (*e->d_name == '.') continue;
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p)) continue;
        struct stat s;
        if (e->d_type == DT_DIR || (e->d_type == DT_UNKNOWN && !lstat(p, &s) && S_ISDIR(s.st_mode))) {
            if (!skip_dir(e->d_name) && depth < 20) pal_index(p, depth + 1, until);
            continue;
        }
        if (pal.nf % 512 == 0) pal.f = realloc(pal.f, (pal.nf + 512) * sizeof(char *));
        pal.f[pal.nf++] = strdup(p);
    }
    closedir(d);
}

static void palette(const char *q) {
    for (int i = 0; i < pal.nf; i++) free(pal.f[i]);
    pal.nf = 0;
    if (*root) pal_index(root, 0, now_s() + 0.4);
    pal.on = pal.fresh = true;
    pal.sel = 0;
    pal.sc = (struct scroll){ 0 };
    snprintf(pal.q, sizeof(pal.q), "%s", q);
}

static void shell_open(void) {
    if (sh && !term_running(sh, NULL)) {
        term_close(sh);
        sh = NULL;
    }
    if (!sh) {
        char dir[PATH_MAX];
        struct doc *d = doc();
        if (*root) strcpy(dir, root);
        else if (d && *d->path) dir_of(d->path, dir);
        else strcpy(dir, home_dir());
        sh = term_open(dir, NULL);
    }
    panel = 1;
    panel_tab = 1;
}

static void command(struct ui *u, int x) {
    struct doc *d = doc();
    char dir[PATH_MAX];
    if (x > X_EDIT) {
        if (d && !start_page) {
            ed_do(u, &d->e, x - X_EDIT);
            take_focus = true;
        }
        u->again = true;
        return;
    }
    switch (x) {
    case X_NEW: {
        struct doc *n = doc_new();
        if (n) {
            strcpy(n->name, "untitled");
            start_page = false;
        }
        break;
    }
    case X_OPEN: ask_file(1); break;
    case X_FOLDER: ask_file(2); break;
    case X_SAVE: save(d); break;
    case X_SAVEAS:
        if (d) ask_file(3);
        break;
    case X_SAVEALL:
        for (int i = 0; i < ndocs; i++)
            if (*docs[i]->path && dirty(docs[i])) save(docs[i]);
        break;
    case X_CLOSE:
        if (d) {
            if (dirty(d)) closing = cur;
            else doc_free(cur);
        }
        break;
    case X_UNFOLDER:
        *root = 0;
        ntree = 0;
        tree_old = true;
        conf_save();
        break;
    case X_HOME: start_page = true; break;
    case X_FIND:
    case X_REPLACE:
        if (d) {
            finding = true;
            replacing = x == X_REPLACE;
            char *s = ed_sel(&d->e);
            if (s && !strchr(s, '\n') && strlen(s) < sizeof(d->e.find)) {
                strcpy(d->e.find, s);
                ed_find(&d->e, 1, true);
            }
            free(s);
            find_focus = true;
        }
        break;
    case X_FINDALL:
        side = 1;
        side_tab = S_FIND;
        if (d) {
            char *s = ed_sel(&d->e);
            if (s && !strchr(s, '\n') && strlen(s) < sizeof(q_find)) strcpy(q_find, s);
            free(s);
        }
        u->focus = 0;
        break;
    case X_GOFILE: palette(""); break;
    case X_GOLINE: palette(":"); break;
    case X_PALETTE: palette(">"); break;
    case X_RUN: run(d, false); break;
    case X_STOP:
        if (running) term_stop(out);
        break;
    case X_ARGS:
        if (d) args_open = true;
        break;
    case X_MAKE:
        if (*root) strcpy(dir, root);
        else if (d && *d->path) dir_of(d->path, dir);
        else break;
        if (!have("make")) {
            say("“make” is part of the language pack, which is not installed.", true);
            break;
        }
        command(u, X_SAVEALL);
        run_file[0] = 0;
        if (d) snprintf(run_file, sizeof(run_file), "%s", *d->path ? base_name(d->path) : d->name);
        run_cmd(dir, "make", "make");
        break;
    case X_SIDE:
        side = !side;
        conf_save();
        break;
    case X_PANEL:
        panel = !panel;
        if (panel && !out) shell_open();
        take_focus = !panel;
        break;
    case X_TERM:
        if (panel && panel_tab == 1 && sh && u->focus == ptr_id(u, sh)) {
            panel = 0;
            take_focus = true;
        } else {
            shell_open();
            u->focus = ptr_id(u, sh);
        }
        break;
    case X_WRAP:
        o_wrap = !o_wrap;
        conf_save();
        break;
    case X_NUMS:
        o_nums = !o_nums;
        conf_save();
        break;
    case X_WORDS:
        o_words = !o_words;
        conf_save();
        break;
    case X_BIG:
    case X_SMALL:
        o_size = clampf((o_size ? o_size : P.font_size) + (x == X_BIG ? 1 : -1), 8, 32);
        conf_save();
        break;
    case X_RESET:
        o_size = 0;
        conf_save();
        break;
    case X_PREFS: prefs_open = true; break;
    case X_COMMENT:
        if (d) ed_do(u, &d->e, ED_COMMENT);
        break;
    case X_DUP:
        if (d) ed_do(u, &d->e, ED_DUP);
        break;
    case X_LUP:
        if (d) ed_do(u, &d->e, ED_UP);
        break;
    case X_LDOWN:
        if (d) ed_do(u, &d->e, ED_DOWN);
        break;
    case X_UPPER:
        if (d) ed_do(u, &d->e, ED_UPPER);
        break;
    case X_LOWER:
        if (d) ed_do(u, &d->e, ED_LOWER);
        break;
    case X_SORT:
        if (d) ed_do(u, &d->e, ED_SORT);
        break;
    case X_TRIM:
        if (d) ed_do(u, &d->e, ED_TRIM);
        break;
    case X_NEXT:
    case X_PREV:
        if (ndocs) {
            cur = (cur + (x == X_NEXT ? 1 : ndocs - 1)) % ndocs;
            take_focus = true;
            start_page = false;
        }
        break;
    case X_FILES:
        if (d && *d->path) {
            dir_of(d->path, dir);
            launch(sfmt("files %s", shell_quote(dir)));
        } else if (*root) launch(sfmt("files %s", shell_quote(root)));
        break;
    case X_LANGS: launch("languages"); break;
    case X_SYMBOL: palette("@"); break;
    case X_BADNEXT:
    case X_BADPREV: bad_step(d, x == X_BADNEXT ? 1 : -1); break;
    case X_BADS:
        panel = !(panel && panel_tab == B_BAD);
        panel_tab = B_BAD;
        break;
    case X_OUTPUT:
        panel = 1;
        panel_tab = B_OUT;
        break;
    case X_VFILES:
    case X_VLIST:
    case X_VRUN:
        side = 1;
        side_tab = x == X_VFILES ? S_FILES : x == X_VLIST ? S_LIST : S_RUN;
        conf_save();
        break;
    case X_MAP:
        o_map = !o_map;
        conf_save();
        break;
    case X_SPLIT:
        if (split) split = false;
        else if (ndocs < 2 || start_page) say("Open a second file first. It then stands beside this one.", false);
        else {
            split = true;
            split_at = 0;
            pane_on = 0;
            pane[0] = d;
            pane[1] = docs[(cur + 1) % ndocs];
        }
        take_focus = true;
        break;
    case X_CLOSEALL:
        for (int i = ndocs - 1; i >= 0; i--)
            if (!dirty(docs[i])) doc_free(i);
        if (ndocs) closing = cur = 0;
        break;
    case X_NEWTERM:
        if (sh) term_close(sh);
        sh = NULL;
        shell_open();
        u->focus = ptr_id(u, sh);
        break;
    case X_FULL: win_state(u->win, 3); break;
    case X_HELP: launch("help programming"); break;
    case X_KEYS: launch("help shortcuts"); break;
    }
    u->again = true;
}

// ---- parts of the window ------------------------------------------------------------------------
// a file in the lists: the mark of its language, else its usual picture
static void mark(struct canvas *c, const char *path, bool dir, struct rect r) {
    const char *ab = NULL;
    color k = dir ? 0 : code_color(path, &ab);
    if (!k || !ab) {
        file_icon(c, path, dir, r);
        return;
    }
    k = T.dark ? mix(k, RGB(0xFFFFFF), 0.38f) : mix(k, RGB(0x000000), 0.12f);
    int n = strlen(ab);
    text_in(c, R(r.x - 5, r.y, r.w + 10, r.h), A_CENTER, F_MONOBOLD, n > 3 ? 8 : n > 2 ? 9 : 11, ab, k);
}

static void beside(struct doc *d) {  // shows D next to the current file
    if (!d || d == doc()) return;
    struct doc *was = doc();
    if (!split || !was) {
        split = was != NULL;
        split_at = 0;
        pane_on = 0;
        pane[0] = was;
    }
    pane[!pane_on] = d;
}

static void tabs(struct ui *u, struct rect b) {
    static int menu_tab;
    fill(u->c, b, T.side);
    fill(u->c, R(b.x, b.y + b.h - 1 / u->c->s, b.w, 1 / u->c->s), T.line);
    if (icon_button(u, center(cut_right(&b, 34), 28, 28), "plus", "New file (Ctrl+N)", 0)) command(u, X_NEW);
    if (ndocs > 1 && !start_page &&
        icon_button(
            u, center(cut_right(&b, 32), 28, 28), "columns", "Two files side by side (Ctrl+\\)", split ? B_ON : 0))
        command(u, X_SPLIT);
    if (!ndocs) return;
    float w = clampf(b.w / ndocs, 96, 200);
    static float off;
    float over = MAX(0, w * ndocs - b.w);
    static int seen = -1;
    if (seen != cur) {
        if (cur * w - off < 0) off = cur * w;
        if ((cur + 1) * w - off > b.w) off = (cur + 1) * w - b.w;
        seen = cur;
    }
    if (inside(b, u->mx, u->my) && u->wheel) {
        off += u->wheel * 60;
        u->wheel = 0;
    }
    off = clampf(off, 0, over);
    struct box all = clip_to(u->c, b);
    const struct scheme *s = scheme();
    int shut = -1;
    for (int i = 0; i < ndocs; i++) {
        struct doc *d = docs[i];
        struct rect q = R(b.x + i * w - off, b.y, w, b.h);
        if (q.x + q.w < b.x || q.x > b.x + b.w) continue;
        int h = ui_hit(u, 100 + i, q);
        bool on = i == cur && !start_page, half = !on && split && !start_page && pane[!pane_on] == d;
        if (on) {
            fill(u->c, q, s ? RGB(s->bg) : T.bg);
            fill(u->c, R(q.x, q.y, q.w, 2), T.accent);
        } else if (h & H_HOVER) fill(u->c, R(q.x, q.y, q.w, q.h - 1), T.hover);
        if (half) fill(u->c, R(q.x, q.y, q.w, 2), alpha(T.accent, 0.4f));
        fill(u->c, R(q.x + q.w - 1 / u->c->s, q.y, 1 / u->c->s, q.h), T.line);
        color fg = on ? s ? RGB(s->fg) : T.text : T.dim;
        mark(u->c, d->name, false, R(q.x + 11, q.y + (q.h - 16) / 2, 16, 16));
        text_in(u->c, R(q.x + 33, q.y, q.w - 60, q.h), A_LEFT, on ? F_MED : F_REG, T.fs - 0.5f, d->name, fg);
        struct rect x = R(q.x + q.w - 27, q.y + (q.h - 22) / 2, 22, 22);
        bool xh = inside(x, u->mx, u->my);
        if (dirty(d) && !xh) disc(u->c, x.x + 11, x.y + 11, 3.5f, T.accent);
        else if ((on || h & H_HOVER || xh) && icon_button(u, x, "close", NULL, B_SMALL)) shut = i;
        if (h & H_PRESS && !xh) {
            cur = i;
            start_page = false;
            take_focus = true;
        }
        if (h & H_HOVER && u->mpressed) shut = i;
        if (h & H_RCLICK) {
            menu_tab = i;
            menu_open(u, "tab");
        }
        tooltip(u, q, *d->path ? short_path(d->path) : d->name);
    }
    u->c->clip = all;
    int m = menu(u, "tab",
        "close:Close\tCtrl+W|Close the others|Close all|-|columns:Show beside the current file|-|copy:Copy the path|folder:Show in Files");
    if (m >= 0 && menu_tab < ndocs) {
        if (m == 4) {
            if (menu_tab == cur) command(u, X_SPLIT);
            else beside(docs[menu_tab]);
        } else cur = menu_tab;
        if (m == 0) shut = menu_tab;
        else if (m == 1) {
            for (int i = ndocs - 1; i >= 0; i--)
                if (i != menu_tab && !dirty(docs[i])) {
                    doc_free(i);
                    if (i < menu_tab) menu_tab--;
                }
            cur = menu_tab;
        } else if (m == 2) command(u, X_CLOSEALL);
        else if (m == 6) clipboard_set(docs[cur]->path, -1);
        else if (m == 7) command(u, X_FILES);
    }
    if (shut >= 0 && shut < ndocs) {
        if (dirty(docs[shut])) {
            cur = closing = shut;
        } else doc_free(shut);
        u->again = true;
    }
}

// folder > folder > file > class > function
static void crumbs(struct ui *u, struct rect r, struct doc *d) {
    const struct scheme *s = d->e.sch;
    color bg = s ? RGB(s->bg) : T.bg, fg = s ? RGB(s->fg) : T.text;
    fill(u->c, r, bg);
    struct box old = clip_to(u->c, r);
    float fs = T.fs - 1.5f, x = r.x + 12;
    char b[PATH_MAX];
    size_t n = strlen(root);
    snprintf(b, sizeof(b), "%s",
        !*d->path                                                  ? d->name
            : n && !strncmp(d->path, root, n) && d->path[n] == '/' ? d->path + n + 1
                                                                   : short_path(d->path));
    char *part[40];
    int np = 0;
    for (char *k = strtok(b, "/"); k && np < LEN(part); k = strtok(NULL, "/")) part[np++] = k;
    int from = MAX(0, np - 4);
    for (int i = from; i < np; i++) {
        if (i > from) {
            icon(u->c, "chevron-right", R(x, r.y + 6, 11, 11), alpha(fg, 0.4f));
            x += 14;
        }
        if (i == np - 1) {
            mark(u->c, d->name, false, R(x, r.y + 4, 15, 15));
            x += 20;
        }
        text(u->c, F_REG, fs, x, r.y + (r.h - line_h(F_REG, fs)) / 2, part[i], alpha(fg, i == np - 1 ? 0.8f : 0.55f));
        x += text_w(F_REG, fs, part[i]) + 5;
    }
    int at = ol.d == d ? sym_here(d) : -1, up[8], nu = 0;
    for (int i = at, dep = at < 0 ? -1 : ol.s[at].depth; i >= 0 && nu < LEN(up); i--)
        if (ol.s[i].kind != 't' && ol.s[i].depth == dep) {
            up[nu++] = i;
            dep--;
        }
    while (nu > 0) {
        struct sym *y = &ol.s[up[--nu]];
        const char *ic;
        color co = sym_look(y->kind, &ic);
        icon(u->c, "chevron-right", R(x, r.y + 6, 11, 11), alpha(fg, 0.4f));
        x += 14;
        struct rect q = R(x - 3, r.y + 1, text_w(F_REG, fs, y->name) + 24, r.h - 2);
        int h = ui_hit(u, 800 + nu, q);
        if (h & H_HOVER) round_fill(u->c, q, 4, alpha(fg, 0.1f));
        icon(u->c, ic, R(x, r.y + 5, 14, 14), co);
        text(u->c, F_REG, fs, x + 18, r.y + (r.h - line_h(F_REG, fs)) / 2, y->name, alpha(fg, 0.8f));
        x += q.w + 2;
        if (h & H_CLICK) command(u, X_SYMBOL);
        tooltip(u, q, "Functions and classes of this file (Ctrl+T)");
    }
    u->c->clip = old;
}

// 1 new file, 2 new folder, 3 rename, 4 delete
static char ask_name[256];
static int ask_kind;
static char ask_dir[PATH_MAX];

static void side_list(struct ui *u, struct rect r) {  // the outline
    static struct scroll sc;
    struct doc *d = start_page ? NULL : doc();
    outline_now(u, d);
    if (!d || !ol.n) {
        empty_state(u, r, "list", d ? "Nothing to list" : "No file is open",
            "Functions, classes, headings and notes marked TODO are listed here.");
        return;
    }
    struct rect c = scroll_begin(u, r, &sc);
    int go = -1, here = sym_here(d), todo = 0;
    float y = c.y;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < ol.n; i++) {
            struct sym *k = &ol.s[i];
            if ((k->kind == 't') != pass) continue;
            if (pass && !todo++) {
                y += 10;
                text_in(u->c, R(c.x + 14, y, c.w - 20, 22), A_LEFT, F_BOLD, T.fs - 1.5f, "To do", T.dim);
                y += 24;
            }
            struct rect q = R(c.x + 5, y, c.w - 12, 24);
            y += 24;
            if (q.y > r.y + r.h || q.y + q.h < r.y) continue;
            if (list_row(u, q, k, i == here) & H_CLICK) go = i;
            const char *ic;
            color co = sym_look(k->kind, &ic);
            float x = q.x + 8 + k->depth * 14;
            icon(u->c, ic, R(x, q.y + 4.5f, 15, 15), co);
            struct rect n = R(x + 22, q.y, q.x + q.w - x - 60, 24);
            text_in(u->c, n, A_LEFT, F_REG, T.fs - 0.5f, k->name, T.text);
            text_in(u->c, inset2(q, 8, 0), A_RIGHT, F_REG, T.fs - 2, sfmt("%d", k->l + 1), T.faint);
        }
    scroll_end(u, r, &sc, y - c.y + 12);
    if (go >= 0) {
        ed_goto(&d->e, ol.s[go].l, 0);
        take_focus = true;
        u->again = true;
    }
}

static void side_run(struct ui *u, struct rect r) {  // how the current program runs
    static struct scroll sc;
    struct doc *d = start_page ? NULL : doc();
    struct rect c = scroll_begin(u, r, &sc), q = R(c.x + 14, c.y + 4, c.w - 30, 4000);
    float y0 = q.y;
    if (d && runs(d)) {
        const struct lang *L = d->e.lang;
        struct rect h = cut_top(&q, 40);
        mark(u->c, d->name, false, R(h.x, h.y + 7, 26, 26));
        text_in(u->c, R(h.x + 36, h.y + 2, h.w - 36, 19), A_LEFT, F_MED, T.fs, d->name, T.text);
        text_in(u->c, R(h.x + 36, h.y + 20, h.w - 36, 17), A_LEFT, F_REG, T.fs - 1.5f, L->name, T.dim);
        cut_top(&q, 6);
        if (running) {
            if (button(u, cut_top(&q, 34), "stop|Stop", B_DANGER)) command(u, X_STOP);
        } else if (button(u, cut_top(&q, 34), "play|Run", B_PRIMARY)) command(u, X_RUN);
        cut_top(&q, 12);
        if (!same(L) && L->micro && L->full) {
            text_in(u->c, cut_top(&q, 20), A_LEFT, F_BOLD, T.fs - 1.5f, "Version of the language", T.dim);
            bool mic = light(L);
            int v = mic;
            if (radio(u, cut_top(&q, 28), sfmt("Full: %s%s", L->tool, full_ok(L) ? "" : " (not installed)"), &v, 0))
                choice[L - langs] = 1;
            if (radio(u, cut_top(&q, 28),
                    sfmt("Light: %s%s", first_word(L->micro), light_ok(L) ? "" : " (not installed)"), &v, 1))
                choice[L - langs] = 2;
            cut_top(&q, 8);
        }
        text_in(u->c, cut_top(&q, 22), A_LEFT, F_BOLD, T.fs - 1.5f, "Arguments of the program", T.dim);
        textbox(u, cut_top(&q, 30), d->args, sizeof(d->args), "none", E_MONO);
        cut_top(&q, 12);
    } else {
        text_wrap(u->c, cut_top(&q, 62), 0, F_REG, T.fs,
            d ? sfmt("A file of the kind “%s” is not a program that can run.", d->e.lang->name)
              : "Open a program to run it.",
            T.dim);
        cut_top(&q, 6);
    }
    if (*run_what) {
        text_in(u->c, cut_top(&q, 22), A_LEFT, F_BOLD, T.fs - 1.5f, "Last run", T.dim);
        struct rect h = cut_top(&q, 24);
        if (running) spinner(u, R(h.x, h.y + 4, 15, 15));
        else icon(u->c, run_code ? "warning" : "check", R(h.x, h.y + 4, 15, 15), run_code ? T.bad : T.good);
        text_in(u->c, R(h.x + 22, h.y, h.w - 22, h.h), A_LEFT, F_REG, T.fs - 0.5f,
            running        ? sfmt("%s is running", run_what)
                : run_code ? sfmt("Code %d after %.2f s", run_code, run_len)
                           : sfmt("Finished after %.2f s", run_len),
            T.text);
        if (button(u, inset2(cut_top(&q, 34), 0, 2), "terminal|Show the output", B_LEFT | B_SMALL))
            command(u, X_OUTPUT);
        cut_top(&q, 10);
    }
    // the targets of the Makefile of the project
    static char mk[32][48];
    static int nmk;
    static char of[PATH_MAX];
    static struct timespec at;
    char dir[PATH_MAX] = "", mf[PATH_MAX];
    if (*root) strcpy(dir, root);
    else if (d && *d->path) dir_of(d->path, dir);
    struct stat st;
    if (*dir && snprintf(mf, sizeof(mf), "%s/Makefile", dir) < (int)sizeof(mf) && !stat(mf, &st)) {
        if (strcmp(of, mf) || memcmp(&at, &st.st_mtim, sizeof(at))) {
            strcpy(of, mf);
            at = st.st_mtim;
            nmk = 0;
            char *t = st.st_size < 2 << 20 ? read_file(mf, NULL) : NULL, *sv = NULL;
            for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l && nmk < LEN(mk); l = strtok_r(NULL, "\n", &sv)) {
                size_t n = strspn(l, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-./");
                if (!n || n > 46 || *l == '.' || l[n] != ':' || l[n + 1] == '=') continue;
                snprintf(mk[nmk++], sizeof(mk[0]), "%.*s", (int)n, l);
            }
            free(t);
        }
        if (nmk) {
            text_in(u->c, cut_top(&q, 24), A_LEFT, F_BOLD, T.fs - 1.5f, "Targets of the Makefile", T.dim);
            for (int i = 0; i < nmk; i++)
                if (button(u, inset2(cut_top(&q, 32), 0, 1), sfmt("hammer|%s", mk[i]), B_LEFT | B_GHOST | B_SMALL) &&
                    !running) {
                    if (!have("make")) say("“make” is part of the language pack, which is not installed.", true);
                    else {
                        command(u, X_SAVEALL);
                        run_file[0] = 0;
                        run_cmd(dir, sfmt("make %s", shell_quote(mk[i])), sfmt("make %s", mk[i]));
                    }
                }
        }
    }
    scroll_end(u, r, &sc, q.y - y0 + 20);
}

static void open_files(struct ui *u, struct rect *r) {
    if (!ndocs) return;
    struct rect h = cut_top(r, 24);
    int s = ui_hit(u, 60, h);
    icon(u->c, o_open ? "chevron-down" : "chevron-right", R(h.x + 8, h.y + 6, 12, 12), T.dim);
    text_in(u->c, R(h.x + 25, h.y, h.w - 30, 24), A_LEFT, F_BOLD, T.fs - 1.5f, sfmt("Open files (%d)", ndocs), T.dim);
    if (s & H_CLICK) {
        o_open = !o_open;
        conf_save();
    }
    if (!o_open) return;
    static struct scroll sc;
    struct rect v = cut_top(r, MIN(ndocs, 7) * 24 + 4);
    struct rect c = scroll_begin(u, v, &sc);
    int go = -1, shut = -1;
    for (int i = 0; i < ndocs; i++) {
        struct rect q = R(c.x + 5, c.y + i * 24, c.w - 12, 24);
        if (q.y > v.y + v.h || q.y + 24 < v.y) continue;
        int k = list_row(u, q, docs[i], i == cur && !start_page);
        struct rect x = R(q.x + 2, q.y + 2, 20, 20);
        bool over_ = inside(q, u->mx, u->my) && u->state & 1;
        if (over_ && icon_button(u, x, "close", NULL, B_SMALL)) shut = i;
        else if (!over_ && dirty(docs[i])) disc(u->c, x.x + 10, x.y + 10, 3.5f, T.accent);
        mark(u->c, docs[i]->name, false, R(q.x + 25, q.y + 4, 16, 16));
        text_in(u->c, R(q.x + 47, q.y, q.w - 50, 24), A_LEFT, F_REG, T.fs - 0.5f, docs[i]->name, T.text);
        if (k & H_CLICK && !inside(x, u->mx, u->my)) go = i;
        tooltip(u, q, *docs[i]->path ? short_path(docs[i]->path) : "not saved yet");
    }
    scroll_end(u, v, &sc, ndocs * 24 + 4);
    if (go >= 0) {
        cur = go;
        start_page = false;
        take_focus = true;
        u->again = true;
    }
    if (shut >= 0) {
        if (dirty(docs[shut])) cur = closing = shut;
        else doc_free(shut);
        u->again = true;
    }
}

// the narrow bar at the left edge: which view the side bar shows
static void activity(struct ui *u, struct rect r) {
    fill(u->c, r, T.dark ? mix(T.side, RGB(0x000000), 0.18f) : mix(T.side, RGB(0x000000), 0.05f));
    fill(u->c, R(r.x + r.w - 1 / u->c->s, r.y, 1 / u->c->s, r.h), T.line);
    static const struct {
        const char *icon, *tip;
        int x;
    } A[] = { { "copy", "Files (Ctrl+Shift+E)", X_VFILES }, { "search", "Find in all files (Ctrl+Shift+F)", X_FINDALL },
        { "list", "Outline (Ctrl+Shift+T)", X_VLIST }, { "play", "Run", X_VRUN } };
    int un = 0, bad = 0;
    for (int i = 0; i < ndocs; i++) {
        un += dirty(docs[i]);
        bad += docs[i]->e.ndg;
    }
    for (int i = 0; i < LEN(A) + 3; i++) {
        bool low = i >= LEN(A);
        int k = i - LEN(A);
        struct rect q = low ? R(r.x, r.y + r.h - (3 - k) * 44 - 4, r.w, 44) : R(r.x, r.y + 4 + i * 44, r.w, 44);
        if (low && q.y < r.y + 4 + LEN(A) * 44) continue;
        bool on = !low ? side && side_tab == i
            : k == 0   ? panel && panel_tab == B_BAD
            : k == 1   ? panel && panel_tab == B_SHELL
                       : prefs_open;
        int h = ui_hit(u, 400 + i, q);
        if (on && !low) fill(u->c, R(q.x, q.y + 7, 2.5f, q.h - 14), T.accent);
        icon(u->c,
            !low         ? A[i].icon
                : k == 0 ? "warning"
                : k == 1 ? "terminal"
                         : "gear",
            center(q, 21, 21),
            on ? T.text
                : h & H_HOVER ? T.dim
                              : T.faint);
        int badge = i == 0 ? un : low && k == 0 ? bad : 0;
        if (badge) {
            const char *n = badge > 99 ? "99" : sfmt("%d", badge);
            struct rect g = R(q.x + q.w / 2 + 3, q.y + q.h / 2 + 1, text_w(F_BOLD, 9, n) + 9, 15);
            round_fill(u->c, g, 7.5f, low ? T.bad : T.accent);
            text_in(u->c, g, A_CENTER, F_BOLD, 9, n, low ? RGB(0xFFFFFF) : T.on_accent);
        }
        tooltip(u, q,
            !low         ? A[i].tip
                : k == 0 ? "Problems (Ctrl+Shift+M)"
                : k == 1 ? "Terminal (Ctrl+`)"
                         : "Preferences (Ctrl+,)");
        if (h & H_CLICK) {
            if (low) command(u, k == 0 ? X_BADS : k == 1 ? X_TERM : X_PREFS);
            else if (on) {
                side = 0;
                conf_save();
            } else command(u, A[i].x);
        }
    }
}

static void project(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    static const char *const TT[] = { "Files", "Find in all files", "Outline", "Run" };
    struct rect h = inset2(cut_top(&r, 38), 8, 5);
    text_in(u->c, R(h.x + 6, h.y, h.w - 90, h.h), A_LEFT, F_BOLD, T.fs - 0.5f, TT[side_tab & 3], T.text);
    if (side_tab == S_LIST) {
        side_list(u, r);
        return;
    }
    if (side_tab == S_RUN) {
        side_run(u, r);
        return;
    }
    if (side_tab == S_FILES) {
        if (*root) {
            if (icon_button(u, cut_right(&h, 28), "refresh", "Read the folder again", 0)) tree_old = true;
            if (icon_button(u, cut_right(&h, 28), "folder-plus", "New folder", 0)) {
                ask_kind = 2;
                strcpy(ask_dir, tree_sel >= 0 && tree_sel < ntree && tree[tree_sel].dir ? tree[tree_sel].path : root);
                *ask_name = 0;
            }
            if (icon_button(u, cut_right(&h, 28), "file-plus", "New file", 0)) {
                ask_kind = 1;
                strcpy(ask_dir, tree_sel >= 0 && tree_sel < ntree && tree[tree_sel].dir ? tree[tree_sel].path : root);
                *ask_name = 0;
            }
        } else {
            struct rect q = inset(r, 14);
            text_wrap(
                u->c, cut_top(&q, 64), 0, F_REG, T.fs, "Open a folder to see all files of your project here.", T.dim);
            if (button(u, cut_top(&q, 32), "folder-open|Open a folder", 0)) command(u, X_FOLDER);
            cut_top(&r, 124);
            open_files(u, &r);
            return;
        }
        if (tree_old) tree_scan();
        open_files(u, &r);
        struct rect t = cut_top(&r, 24);
        icon(u->c, "chevron-down", R(t.x + 8, t.y + 6, 12, 12), T.dim);
        text_in(u->c, R(t.x + 25, t.y, t.w - 30, 24), A_LEFT, F_BOLD, T.fs - 1.5f, base_name(root), T.dim);
        struct rect c = scroll_begin(u, r, &tree_sc);
        int a = MAX(0, (int)((r.y - c.y) / 25)), b = MIN(ntree, (int)((r.y + r.h - c.y) / 25) + 1), act = -1;
        struct doc *d = doc();
        for (int i = a; i < b; i++) {
            struct node *n = &tree[i];
            struct rect q = R(c.x + 5, c.y + i * 25, c.w - 12, 25);
            int s = list_row(u, q, n, (d && !strcmp(d->path, n->path) && !start_page) || i == tree_sel);
            float x = q.x + 6 + n->depth * 14;
            if (n->dir) icon(u->c, n->open ? "chevron-down" : "chevron-right", R(x, q.y + 6, 13, 13), T.dim);
            mark(u->c, n->path, n->dir, R(x + 15, q.y + 4, 17, 17));
            bool ch = false;
            for (int k = 0; k < ndocs; k++) ch |= !strcmp(docs[k]->path, n->path) && dirty(docs[k]);
            text_in(u->c, R(x + 37, q.y, q.x + q.w - x - 40, 25), A_LEFT, F_REG, T.fs - 0.5f, base_name(n->path),
                ch ? T.accent : T.text);
            if (s & H_CLICK || s & H_RCLICK) {
                tree_sel = i;
                if (s & H_CLICK) act = i;
                else menu_open(u, "tree");
            }
        }
        scroll_end(u, r, &tree_sc, ntree * 25 + 12);
        int bg =
            ui_hit(u, 77, R(r.x, MAX(r.y, c.y + ntree * 25), r.w - 12, MAX(0, r.y + r.h - MAX(r.y, c.y + ntree * 25))));
        if (bg & H_PRESS) tree_sel = -1;
        if (bg & H_RCLICK) {
            tree_sel = -1;
            menu_open(u, "tree");
        }
        if (act >= 0) {
            char p[PATH_MAX];
            strcpy(p, tree[act].path);
            if (tree[act].dir) {
                fold(p);
            } else {
                start_page = false;
                open_path(p);
                tree_sel = -1;
            }
            u->again = true;
        }
        bool s = tree_sel >= 0 && tree_sel < ntree;
        int m = menu(u, "tree",
            s ? "file-plus:New file…|folder-plus:New folder…|-|edit:Rename…|copy:Copy the path|trash:Move to the trash|-|terminal:Open a terminal here|folder:Show in Files|columns:Open beside the current file"
              : "file-plus:New file…|folder-plus:New folder…|-|terminal:Open a terminal here|folder:Show in Files");
        if (m >= 0) {
            const char *p = s ? tree[tree_sel].path : root;
            char dir[PATH_MAX];
            if (s && !tree[tree_sel].dir) dir_of(p, dir);
            else strcpy(dir, p);
            if (!s && m > 2) m += 4;
            if (m == 0 || m == 1) {
                ask_kind = m + 1;
                strcpy(ask_dir, dir);
                *ask_name = 0;
            } else if (m == 3) {
                ask_kind = 3;
                strcpy(ask_dir, p);
                snprintf(ask_name, sizeof(ask_name), "%s", base_name(p));
            } else if (m == 4) clipboard_set(p, -1);
            else if (m == 5) {
                ask_kind = 4;
                strcpy(ask_dir, p);
            } else if (m == 7) {
                if (sh) term_close(sh);
                sh = term_open(dir, NULL);
                panel = 1;
                panel_tab = 1;
            } else if (m == 8) launch(sfmt("files %s", shell_quote(dir)));
            else if (m == 9 && !tree[tree_sel].dir) {
                char f[PATH_MAX];
                strcpy(f, p);
                struct doc *was = start_page ? NULL : doc(), *n = open_path(f);
                start_page = false;
                if (n && was && n != was) {
                    split = true;
                    split_at = 0;
                    pane[0] = was;
                    pane[pane_on = 1] = n;
                }
            }
        }
    } else {
        struct rect q = inset2(cut_top(&r, 40), 8, 4);
        struct rect cb = cut_right(&q, 32);
        if (icon_button(u, center(cb, 28, 28), "text-cursor", "Upper and lower case matter", q_case ? B_ON : 0)) {
            q_case = !q_case;
            find_all();
        }
        if (textbox(u, q, q_find, sizeof(q_find), "Find in all files", E_FOCUS) == 2) find_all();
        if (!*root) {
            empty_state(u, r, "folder", "No folder is open", "Open a folder to search in its files.");
            return;
        }
        struct rect t = inset2(cut_top(&r, 22), 12, 0);
        if (finder.state) {
            spinner(u, R(t.x, t.y + 3, 16, 16));
            text_in(u->c, R(t.x + 24, t.y, t.w - 24, 22), 0, F_REG, T.fs - 1, "Searching…", T.dim);
            return;
        }
        if (*q_done)
            text_in(u->c, t, 0, F_REG, T.fs - 1,
                nhits ? sfmt("%d%s lines", nhits, nhits >= 3000 ? "+" : "") : "Nothing found", T.dim);
        struct rect c = scroll_begin(u, r, &hit_sc);
        float y = c.y;
        const char *last = "";
        int go = -1;
        for (int i = 0; i < nhits; i++) {
            struct hit *k = &hits[i];
            if (strcmp(k->path, last)) {
                last = k->path;
                if (y > r.y - 30 && y < r.y + r.h) {
                    mark(u->c, k->path, false, R(c.x + 10, y + 5, 16, 16));
                    text_in(u->c, R(c.x + 32, y, c.w - 44, 26), 0, F_MED, T.fs - 0.5f, base_name(k->path), T.text);
                }
                y += 26;
            }
            struct rect l = R(c.x + 5, y, c.w - 14, 23);
            y += 23;
            if (l.y < r.y - 30 || l.y > r.y + r.h) continue;
            if (list_row(u, l, k, false) & H_CLICK) go = i;
            text_in(u->c, R(l.x + 4, l.y, 34, 23), A_RIGHT, F_MONO, T.fs - 2, sfmt("%d", k->line + 1), T.faint);
            text_in(u->c, R(l.x + 46, l.y, l.w - 48, 23), 0, F_MONO, T.fs - 1.5f, k->text, T.dim);
        }
        scroll_end(u, r, &hit_sc, y - c.y + 10);
        if (go >= 0) {
            struct hit k = hits[go];
            start_page = false;
            struct doc *d = open_path(k.path);
            if (d) {
                ed_goto(&d->e, k.line, k.col + k.len);
                d->e.c[0].a = (struct pos){ d->e.c[0].p.l, k.col };
            }
            u->again = true;
        }
    }
}

static void find_bar(struct ui *u, struct rect *r, struct doc *d) {
    struct edit *e = &d->e;
    struct rect f = cut_top(r, replacing ? 80 : 44);
    fill(u->c, f, T.side);
    fill(u->c, R(f.x, f.y + f.h - 1, f.w, 1), T.line);
    struct rect a = inset2(R(f.x, f.y, f.w, 44), 10, 6);
    static int w_rev, w_at;
    static struct pos w_p;
    if (icon_button(u, cut_right(&a, 30), "close", "Close (Esc)", 0) || ui_key(u, 0, KEY_ESC)) {
        finding = false;
        *e->find = 0;
        take_focus = true;
        u->again = true;
        return;
    }
    if (icon_button(u, cut_right(&a, 30), "chevron-down", "Next (F3)", 0)) ed_find(e, 1, false);
    if (icon_button(u, cut_right(&a, 30), "chevron-up", "Previous (Shift+F3)", 0)) ed_find(e, -1, false);
    struct rect n = cut_right(&a, 92);
    if (w_rev != e->rev || w_p.l != e->c[0].p.l || w_p.c != e->c[0].p.c || e->f_rev != e->rev) {
        w_at = ed_where(e);
        w_rev = e->rev;
        w_p = e->c[0].p;
        if (e->f_rev != e->rev) {
            struct edit k = *e;
            k.c[0] = e->c[0];
            e->f_n = ed_find(&k, 1, true);
            e->f_rev = e->rev;
        }
    }
    if (*e->find)
        text_in(u->c, n, A_CENTER, F_REG, T.fs - 1,
            e->f_n ? w_at ? sfmt("%d of %d", w_at, e->f_n) : sfmt("%d found", e->f_n) : "nothing found",
            e->f_n ? T.dim : T.bad);
    struct rect o = cut_right(&a, 124);
    int was = e->f_case | e->f_word << 1 | e->f_re << 2;
    if (button(u, R(o.x + 4, o.y, 38, 32), "Aa", B_SMALL | (e->f_case ? B_ON : B_GHOST))) e->f_case = !e->f_case;
    if (button(u, R(o.x + 44, o.y, 38, 32), "W", B_SMALL | (e->f_word ? B_ON : B_GHOST))) e->f_word = !e->f_word;
    if (button(u, R(o.x + 84, o.y, 38, 32), ".*", B_SMALL | (e->f_re ? B_ON : B_GHOST))) e->f_re = !e->f_re;
    tooltip(u, R(o.x + 4, o.y, 38, 32), "Upper and lower case matter");
    tooltip(u, R(o.x + 44, o.y, 38, 32), "Whole words only");
    tooltip(u, R(o.x + 84, o.y, 38, 32), "Regular expression");
    if (find_focus) { u->focus = 0; }
    bool shift = u->mods & M_SHIFT;
    int k = textbox(u, a, e->find, sizeof(e->find), "Find", E_FOCUS);
    find_focus = false;
    if (k == 1 || was != (e->f_case | e->f_word << 1 | e->f_re << 2)) {
        ed_find(e, 1, true);
        u->again = true;
    } else if (k == 2) {
        ed_find(e, shift ? -1 : 1, false);
        u->again = true;
    }
    if (replacing) {
        struct rect b = inset2(R(f.x, f.y + 38, f.w, 40), 10, 4), all = cut_right(&b, 96),
                    one = (cut_right(&b, 6), cut_right(&b, 80));
        cut_right(&b, 8);
        if (textbox(u, b, e->repl, sizeof(e->repl), "Replace with", 0) == 2) ed_replace(e, false);
        if (button(u, one, "Replace", 0)) ed_replace(e, false);
        if (button(u, all, "Replace all", 0)) {
            int m = ed_replace(e, true);
            say(sfmt("%d replaced", m), false);
        }
    }
}

static void problems(struct ui *u, struct rect r) {
    static struct scroll sc;
    int n = 0, go = -1;
    for (int i = 0; i < ndocs; i++) n += docs[i]->e.ndg;
    if (!n) {
        empty_state(u, r, "check-circle", "No problems are known",
            "Errors and warnings of the compiler are listed here after a program has run.");
        return;
    }
    struct rect c = scroll_begin(u, r, &sc);
    float y = c.y + 2;
    struct doc *to = NULL;
    for (int i = 0; i < ndocs; i++) {
        struct edit *e = &docs[i]->e;
        if (!e->ndg) continue;
        mark(u->c, docs[i]->name, false, R(c.x + 12, y + 4, 16, 16));
        float w = text_in(u->c, R(c.x + 34, y, c.w - 40, 24), A_LEFT, F_MED, T.fs - 0.5f, docs[i]->name, T.text);
        text_in(u->c, R(c.x + 42 + w, y, c.w - w - 60, 24), A_LEFT, F_REG, T.fs - 1.5f, sfmt("%d", e->ndg), T.faint);
        y += 24;
        for (int k = 0; k < e->ndg; k++, y += 24) {
            if (y > r.y + r.h || y + 24 < r.y) continue;
            struct rect q = R(c.x + 8, y, c.w - 20, 24);
            if (list_row(u, q, &e->dg[k], docs[i] == doc() && e->c[0].p.l == e->dg[k].l) & H_CLICK) {
                to = docs[i];
                go = e->dg[k].l;
            }
            icon(u->c, e->dg[k].warn ? "warning" : "close", R(q.x + 24, q.y + 5, 14, 14),
                e->dg[k].warn ? T.warn : T.bad);
            text_in(u->c, R(q.x + 46, q.y, q.w - 130, 24), A_LEFT, F_REG, T.fs - 0.5f, e->dg[k].msg, T.text);
            text_in(u->c, inset2(q, 8, 0), A_RIGHT, F_REG, T.fs - 1.5f, sfmt("line %d", e->dg[k].l + 1), T.faint);
        }
    }
    scroll_end(u, r, &sc, y - c.y + 8);
    if (to) {
        for (int i = 0; i < ndocs; i++)
            if (docs[i] == to) cur = i;
        start_page = false;
        ed_goto(&to->e, go, 0);
        take_focus = true;
        u->again = true;
    }
}

static void bottom(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect h = inset2(cut_top(&r, 34), 8, 0);
    int bad = 0;
    for (int i = 0; i < ndocs; i++) bad += docs[i]->e.ndg;
    static const int ORD[] = { B_BAD, B_OUT, B_SHELL };
    for (int k = 0; k < 3; k++) {
        int i = ORD[k];
        const char *n = i == B_BAD ? bad ? sfmt("Problems  %d", bad) : "Problems" : i ? "Terminal" : "Output";
        struct rect q = cut_left(&h, text_w(F_MED, T.fs - 0.5f, n) + 26);
        NOTE("tab\t%s", n);
        int s = ui_hit(u, 70 + i, q);
        bool on = panel_tab == i;
        text_in(u->c, q, A_CENTER, on ? F_MED : F_REG, T.fs - 0.5f, n, on ? T.text : s & H_HOVER ? T.text : T.dim);
        if (on) fill(u->c, R(q.x + 12, q.y + q.h - 3, q.w - 24, 2), T.accent);
        if (s & H_CLICK) {
            if (i == B_SHELL) shell_open();
            panel_tab = i;
        }
    }
    h = inset2(h, 0, 3);
    if (icon_button(u, cut_right(&h, 28), "close", "Hide (Ctrl+J)", 0)) {
        panel = 0;
        take_focus = true;
    }
    if (panel_tab == B_BAD) problems(u, r);
    else if (panel_tab == B_OUT) {
        if (running) {
            if (icon_button(u, cut_right(&h, 28), "stop", "Stop (Shift+F5)", 0)) term_stop(out);
        } else if (out && icon_button(u, cut_right(&h, 28), "refresh", "Run again (F5)", 0)) command(u, X_RUN);
        cut_left(&h, 8);
        if (running) {
            spinner(u, R(h.x, h.y + 6, 16, 16));
            text_in(u->c, R(h.x + 24, h.y, h.w - 24, h.h), 0, F_REG, T.fs - 1, sfmt("%s is running", run_what), T.dim);
        } else if (out) {
            icon(u->c, run_code ? "warning" : "check", R(h.x, h.y + 6, 15, 15), run_code ? T.bad : T.good);
            text_in(u->c, R(h.x + 24, h.y, h.w - 24, h.h), 0, F_REG, T.fs - 1,
                run_code ? sfmt("%s, ended with code %d after %.2f s", run_what, run_code, run_len)
                         : sfmt("%s, finished after %.2f s", run_what, run_len),
                T.dim);
        }
        if (out) term_view(u, r, out);
        else empty_state(u, r, "play", "Nothing has run yet", "Press F5 to run the program in the editor.");
    } else {
        if (icon_button(u, cut_right(&h, 28), "refresh", "New shell", 0)) {
            term_close(sh);
            sh = NULL;
            shell_open();
        }
        if (!sh) shell_open();
        term_view(u, r, sh);
        if (!term_running(sh, NULL)) {
            term_close(sh);
            sh = NULL;
            panel = 0;
            take_focus = true;
            u->again = true;
        }
    }
}

static void status(struct ui *u, struct rect r) {
    fill(u->c, r, T.accent);
    struct doc *d = doc();
    color on = T.on_accent, hov = alpha(on, 0.16f);
    float fs = T.fs - 1.5f;
    // left: the project, problems, a running program
    r = inset2(r, 6, 0);
    const char *pn = *root ? base_name(root) : "No folder";
    struct rect P_ = cut_left(&r, MIN(text_w(F_MED, fs, pn) + 36, 200));
    int h = ui_hit(u, 54, P_);
    if (h & H_HOVER) fill(u->c, P_, hov);
    icon(u->c, "folder", R(P_.x + 8, P_.y + 6, 14, 14), on);
    text_in(u->c, R(P_.x + 28, P_.y, P_.w - 32, P_.h), A_LEFT, F_MED, fs, pn, on);
    tooltip(u, P_, *root ? short_path(root) : "Open a folder");
    if (h & H_CLICK) command(u, *root ? X_VFILES : X_FOLDER);
    int er = 0, wa = 0;
    for (int k = 0; k < ndocs; k++)
        for (int i = 0; i < docs[k]->e.ndg; i++)
            if (docs[k]->e.dg[i].warn) wa++;
            else er++;
    struct rect E = cut_left(&r, 82);
    h = ui_hit(u, 53, E);
    if (h & H_HOVER) fill(u->c, E, hov);
    icon(u->c, er ? "close" : "check", R(E.x + 8, E.y + 6, 14, 14), on);
    text_in(u->c, R(E.x + 25, E.y, 20, E.h), A_LEFT, F_REG, fs, sfmt("%d", er), on);
    icon(u->c, "warning", R(E.x + 44, E.y + 6, 14, 14), on);
    text_in(u->c, R(E.x + 61, E.y, 20, E.h), A_LEFT, F_REG, fs, sfmt("%d", wa), on);
    tooltip(u, E, sfmt("%d error%s, %d warning%s (Ctrl+Shift+M)", er, er == 1 ? "" : "s", wa, wa == 1 ? "" : "s"));
    if (h & H_CLICK) command(u, X_BADS);
    if (running && r.w > 420) {
        struct rect q = cut_left(&r, MIN(text_w(F_REG, fs, run_what) + 100, 240));
        spinner(u, R(q.x + 8, q.y + 6, 14, 14));
        text_in(u->c, R(q.x + 28, q.y, q.w - 30, q.h), A_LEFT, F_REG, fs, sfmt("%s is running", run_what), on);
    }
    if (!d || start_page) return;
    struct edit *e = &d->e;
    struct rect L = cut_right(&r, text_w(F_REG, fs, e->lang->name) + 26);
    h = ui_hit(u, 50, L);
    if (h & H_HOVER) fill(u->c, L, hov);
    text_in(u->c, L, A_CENTER, F_REG, fs, e->lang->name, on);
    if (h & H_CLICK) menu_open(u, "lang");
    static char *names;
    if (!names) {
        names = malloc(4096);
        char *o = names;
        for (int i = 0; i < nlangs; i++) o += sprintf(o, "%s%s", i ? "|" : "", langs[i].name);
    }
    int m = menu(u, "lang", names);
    if (m >= 0) {
        e->lang = &langs[m];
        e->hl_ok = 1;
    }
    tooltip(u, L, "The language of this file");
    struct rect N = cut_right(&r, 48);
    h = ui_hit(u, 52, N);
    if (h & H_HOVER) fill(u->c, N, hov);
    text_in(u->c, N, A_CENTER, F_REG, fs, e->crlf ? "CRLF" : "LF", on);
    if (h & H_CLICK) e->crlf = !e->crlf, e->saved = -1;
    tooltip(u, N, "Line ends: LF (Unix) or CRLF (Windows)");
    if (r.w > 330) {
        struct rect U = cut_right(&r, text_w(F_REG, fs, ed_enc(e)) + 20);
        h = ui_hit(u, 53, U);
        if (h & H_HOVER) fill(u->c, U, hov);
        text_in(u->c, U, A_CENTER, F_REG, fs, ed_enc(e), on);
        if (h & H_CLICK) menu_open(u, "letters");
        ed_enc_menu(u, e, "letters");
        tooltip(u, U, "How the file writes its letters");
    }
    struct rect I = cut_right(&r, 84);
    h = ui_hit(u, 51, I);
    if (h & H_HOVER) fill(u->c, I, hov);
    text_in(u->c, I, A_CENTER, F_REG, fs, e->spaces ? sfmt("%d spaces", e->tab) : sfmt("Tabs (%d)", e->tab), on);
    if (h & H_CLICK) menu_open(u, "tabs");
    m = menu(u, "tabs", "2 spaces|4 spaces|8 spaces|-|Tabs, 4 wide|Tabs, 8 wide");
    if (m >= 0) {
        e->spaces = m < 3;
        e->tab = m == 0 ? 2 : m == 1 || m == 4 ? 4 : 8;
    }
    int sel = 0;
    for (int i = 0; i < e->nc; i++) {
        struct caret *c = &e->c[i];
        if (c->p.l == c->a.l) sel += abs(c->p.c - c->a.c);
        else {
            struct pos a = c->p, b = c->a;
            if (a.l > b.l) {
                struct pos t = a;
                a = b;
                b = t;
            }
            sel += e->ln[a.l].n - a.c + 1 + b.c;
            for (int l = a.l + 1; l < b.l; l++) sel += e->ln[l].n + 1;
        }
    }
    struct pos p = e->c[0].p;
    int col = 1;
    for (int i = 0; i < p.c; i++) col += (e->ln[p.l].s[i] & 0xC0) != 0x80;
    const char *w = e->nc > 1 ? sfmt("%d cursors", e->nc)
        : sel                 ? sfmt("Line %d, column %d (%d selected)", p.l + 1, col, sel)
                              : sfmt("Line %d, column %d", p.l + 1, col);
    struct rect W = cut_right(&r, MIN(text_w(F_REG, fs, w) + 24, r.w));
    h = ui_hit(u, 55, W);
    if (h & H_HOVER) fill(u->c, W, hov);
    text_in(u->c, W, A_CENTER, F_REG, fs, w, on);
    tooltip(u, W, "Go to a line (Ctrl+G)");
    if (h & H_CLICK) command(u, X_GOLINE);
}

static void start(struct ui *u, struct rect r) {
    static struct scroll sc;
    struct rect c = scroll_begin(u, r, &sc);
    float w = MIN(c.w - 48, 860), y = c.y + 34;
    struct rect q = R(c.x + (c.w - w) / 2, y, w, 60);
    app_icon(u->c, "editor", R(q.x, q.y, 52, 52));
    text(u->c, F_BOLD, 22, q.x + 68, q.y + 2, "Forge", T.text);
    text(u->c, F_REG, T.fs, q.x + 68, q.y + 31, "Write and run programs in every major language, on any computer.",
        T.dim);
    y += 78;
    bool wide = w > 620;
    float lw = wide ? 250 : w;
    struct rect a = R(q.x, y, lw, 0);
    static const struct {
        const char *l;
        int x;
    } S[] = { { "file-plus|New file", X_NEW }, { "file-text|Open a file…", X_OPEN },
        { "folder-open|Open a folder…", X_FOLDER } };
    text(u->c, F_BOLD, T.fs + 1, a.x, y, "Start", T.text);
    float ly = y + 28;
    for (int i = 0; i < 3; i++) {
        if (button(u, R(a.x, ly, lw - 10, 34), S[i].l, B_LEFT)) command(u, S[i].x);
        ly += 40;
    }
    if (nrecent) {
        ly += 14;
        text(u->c, F_BOLD, T.fs + 1, a.x, ly, "Last used", T.text);
        ly += 26;
        int go = -1;
        for (int i = 0; i < nrecent; i++) {
            struct rect k = R(a.x, ly, lw - 10, 38);
            if (list_row(u, k, recent[i], false) & H_CLICK) go = i;
            struct stat s;
            bool dir = !stat(recent[i], &s) && S_ISDIR(s.st_mode);
            file_icon(u->c, recent[i], dir, R(k.x + 8, k.y + 8, 22, 22));
            text_in(u->c, R(k.x + 40, k.y + 3, k.w - 46, 17), 0, F_MED, T.fs - 0.5f, base_name(recent[i]), T.text);
            char d[PATH_MAX];
            dir_of(recent[i], d);
            text_in(u->c, R(k.x + 40, k.y + 19, k.w - 46, 15), 0, F_REG, T.fs - 2, short_path(d), T.faint);
            ly += 40;
        }
        if (go >= 0) {
            char p[PATH_MAX];
            strcpy(p, recent[go]);
            start_page = false;
            open_path(p);
            u->again = true;
        }
    }
    static const char *const ID[] = { "c", "cpp", "java", "python", "js", "ts", "rust", "go", "ruby", "php", "lua",
        "perl", "shell", "sql", "asm", "html" };
    float gx = wide ? q.x + lw + 24 : q.x, gw = wide ? w - lw - 24 : w, gy = wide ? y : ly + 20;
    text(u->c, F_BOLD, T.fs + 1, gx, gy, "New program", T.text);
    gy += 28;
    int cols = MAX(2, (int)(gw / 142));
    float cw = (gw - (cols - 1) * 10) / cols;
    bool lo = memory() <= 4ull << 30;
    for (int i = 0; i < LEN(ID); i++) {
        const struct lang *L = lang_by_id(ID[i]);
        struct rect k = R(gx + i % cols * (cw + 10), gy + i / cols * 68, cw, 58);
        int h = ui_hit(u, 300 + i, k);
        round_fill(u->c, k, T.rad_s, h & H_DOWN ? T.press : h & H_HOVER ? T.hover : T.card);
        round_line(u->c, k, T.rad_s, 1, h & H_HOVER ? alpha(T.accent, 0.6f) : T.line);
        const char *ab = "?";
        color cc = code_color(sfmt("x.%s", !strcmp(L->id, "asm") ? "s" : first_word(L->exts)), &ab);
        struct rect g = R(k.x + 11, k.y + 13, 32, 32);
        round_fill(u->c, g, 8, cc);
        text_in(u->c, g, A_CENTER, F_BOLD, strlen(ab) > 3 ? 9 : strlen(ab) > 2 ? 11 : 13, ab, RGB(0xFFFFFF));
        text_in(u->c, R(k.x + 53, k.y + 10, k.w - 56, 20), 0, F_BOLD, T.fs, L->name, T.text);
        bool fo = full_ok(L), li = light_ok(L);
        text_in(u->c, R(k.x + 53, k.y + 29, k.w - 56, 17), 0, F_REG, T.fs - 2,
            same(L) || !strcmp(L->id, "html") ? "ready"
                : fo && li                    ? "full and light"
                : fo                          ? "full"
                : li                          ? "light"
                                              : "edit only",
            fo || li ? T.dim : T.faint);
        if (h & H_CLICK) {
            start_page = false;
            from_template(L);
            u->again = true;
        }
    }
    gy += (LEN(ID) + cols - 1) / cols * 68 + 8;
    struct rect n = R(gx, gy, gw, 60);
    gy += text_wrap(u->c, n, 0, F_REG, T.fs - 1,
        lo ? sfmt(
                 "This computer has %s of memory, so Forge starts with the light versions of the languages. You can choose the full version in the menu next to Run.",
                 size_str(memory()))
           : "Next to Run you can choose between the full language and its light version, which starts at once and needs almost no memory.",
        T.dim);
    scroll_end(u, r, &sc, MAX(ly, gy) - c.y + 30);
}

// ---- dialogs ------------------------------------------------------------------------------------
static int fuzzy(const char *s, const char *q) {
    int score = 0, run_ = 0;
    const char *b = base_name(s);
    for (const char *p = s; *q; q++) {
        if (*q == ' ') continue;
        const char *a = p;
        while (*p && tolower((u8)*p) != tolower((u8)*q)) p++;
        if (!*p) return -1;
        run_ = p == a ? run_ + 1 : 1;
        score += run_ * 3 + (p >= b ? 4 : 0) + (p == b ? 8 : 0) + (p > s && !isalnum((u8)p[-1]) ? 3 : 0);
        p++;
    }
    return score * 100 - (int)strlen(s);
}

static void palette_view(struct ui *u) {
    static struct {
        int i, s;
    } R_[200];
    int n = 0;
    struct rect q = modal(u, 580, 430, NULL);
    if (u->key && !u->key_used) {
        int k = u->key;
        if (k == KEY_DOWN || k == KEY_UP) {
            pal.sel += k == KEY_DOWN ? 1 : -1;
            u->key_used = true;
        }
    }
    pal.fresh = false;
    int e = textbox(
        u, cut_top(&q, 38), pal.q, sizeof(pal.q), "File name; > for commands, @ for functions, : for a line", E_FOCUS);
    if (!strcmp(pal.q, ">") || !strcmp(pal.q, ":") || !strcmp(pal.q, "@")) u->tb.sel = u->tb.cur;
    if (e == 1) pal.sel = 0;
    cut_top(&q, 8);
    bool cmd = *pal.q == '>', ln = *pal.q == ':', sy = *pal.q == '@';
    if (sy) outline_now(u, start_page ? NULL : doc());
    const char *s = pal.q + (cmd || ln || sy);
    int total = cmd ? LEN(CMDS) : ln ? 0 : sy ? ol.n : pal.nf;
    for (int i = 0; i < total; i++) {
        const char *t = cmd ? CMDS[i].name : sy ? ol.s[i].name : pal.f[i] + strlen(root) + 1;
        int k = *s ? fuzzy(t, s) : -i;
        if (*s && k < 0 && k > -10) continue;
        if (*s && k == -1) continue;
        int at = n;
        while (at > 0 && R_[at - 1].s < k) at--;
        if (at >= LEN(R_)) continue;
        int m = MIN(n, LEN(R_) - 1);
        memmove(&R_[at + 1], &R_[at], (m - at) * sizeof(R_[0]));
        R_[at].i = i;
        R_[at].s = k;
        n = m + 1;
    }
    pal.sel = n ? CLAMP(pal.sel, 0, n - 1) : 0;
    int go = e == 2 && n ? pal.sel : -1;
    if (ln) {
        struct doc *d = doc();
        empty_state(u, q, "list-number", "Go to a line", d ? sfmt("1 to %d", d->e.nl) : "No file is open");
        if (e == 2 && d) {
            ed_goto(&d->e, atoi(s) - 1, 0);
            pal.on = false;
            take_focus = true;
        }
    } else if (!n)
        empty_state(u, q, "search",
            sy && !ol.n              ? "No functions in this file"
                : cmd || sy || *root ? "Nothing found"
                                     : "No folder is open",
            sy && !ol.n              ? "Functions, classes and headings are listed here."
                : cmd || sy || *root ? "Try other letters."
                                     : "Open a folder to jump to its files.");
    else {
        if (pal.sel * 32 < pal.sc.to) pal.sc.to = pal.sel * 32;
        if ((pal.sel + 1) * 32 > pal.sc.to + q.h) pal.sc.to = (pal.sel + 1) * 32 - q.h;
        struct rect c = scroll_begin(u, q, &pal.sc);
        for (int k = 0; k < n; k++) {
            struct rect l = R(c.x, c.y + k * 32, c.w - 12, 32);
            if (l.y < q.y - 40 || l.y > q.y + q.h) continue;
            if (list_row(u, l, &R_[k], k == pal.sel) & H_CLICK) go = k;
            int i = R_[k].i;
            if (cmd) {
                text_in(u->c, inset2(l, 12, 0), 0, F_REG, T.fs, CMDS[i].name, T.text);
                text_in(u->c, inset2(l, 12, 0), A_RIGHT, F_REG, T.fs - 1, CMDS[i].key, T.faint);
            } else if (sy) {
                const char *ic;
                color co = sym_look(ol.s[i].kind, &ic);
                icon(u->c, ic, R(l.x + 10, l.y + 8, 16, 16), co);
                text_in(u->c, R(l.x + 36, l.y, l.w - 110, 32), 0, F_REG, T.fs, ol.s[i].name, T.text);
                text_in(u->c, inset2(l, 12, 0), A_RIGHT, F_REG, T.fs - 1, sfmt("line %d", ol.s[i].l + 1), T.faint);
            } else {
                const char *p = pal.f[i] + strlen(root) + 1;
                file_icon(u->c, p, false, R(l.x + 10, l.y + 7, 18, 18));
                float w = text_in(u->c, R(l.x + 38, l.y, l.w - 44, 32), 0, F_MED, T.fs, base_name(p), T.text);
                int m = strlen(p) - strlen(base_name(p));
                if (m > 1)
                    text_in(u->c, R(l.x + 48 + w, l.y, l.w - w - 54, 32), 0, F_REG, T.fs - 1, sfmt("%.*s", m - 1, p),
                        T.faint);
            }
        }
        scroll_end(u, q, &pal.sc, n * 32);
    }
    bool esc = ui_key(u, 0, KEY_ESC);
    if (u->pressed && !inside(center(R(0, 0, u->w, u->h), 580, 430), u->mx, u->my)) esc = true;
    modal_end(u);
    if (go >= 0) {
        pal.on = false;
        take_focus = true;
        int i = R_[go].i;
        if (cmd) command(u, CMDS[i].id);
        else if (sy) {
            if (doc() && i < ol.n) ed_goto(&doc()->e, ol.s[i].l, 0);
        } else {
            char p[PATH_MAX];
            strcpy(p, pal.f[i]);
            start_page = false;
            open_path(p);
        }
        u->again = true;
    } else if (esc) {
        pal.on = false;
        take_focus = true;
        u->again = true;
    }
}

static void dialogs(struct ui *u) {
    if (pal.on) palette_view(u);
    struct doc *d = doc();
    if (closing >= ndocs) closing = -1;
    if (closing >= 0 || close_all) {
        int n = 0;
        for (int i = 0; i < ndocs; i++) n += dirty(docs[i]);
        struct doc *k = closing >= 0 ? docs[closing] : NULL;
        struct rect q = modal(u, 440, 178, k ? "Save the changes?" : "Save your work?");
        text_wrap(u->c, cut_top(&q, 44), 0, F_REG, T.fs,
            k ? sfmt("“%s” has changes that are not saved.", k->name)
              : sfmt("%d file%s changes that are not saved.", n, n == 1 ? " has" : "s have"),
            T.dim);
        struct rect b = cut_bottom(&q, 34);
        bool s = button(u, cut_right(&b, 90), "Save", B_PRIMARY) || ui_key(u, 0, KEY_ENTER);
        cut_right(&b, 10);
        bool c = button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
        bool no = button(u, cut_left(&b, 110), "Don't save", B_DANGER);
        modal_end(u);
        if (c) {
            closing = -1;
            close_all = 0;
            take_focus = true;
        } else if (no) {
            if (k) {
                doc_free(closing);
                closing = -1;
            } else {
                win_close(win);
                return;
            }
        } else if (s) {
            if (k) {
                int i = closing;
                closing = -1;
                cur = i;
                if (save(k)) doc_free(i);
            } else {
                for (int i = 0; i < ndocs; i++)
                    if (dirty(docs[i]) && !save(docs[i])) {
                        cur = i;
                        close_all = 0;
                        u->again = true;
                        return;
                    }
                win_close(win);
                return;
            }
        }
        if (c || no || s) u->again = true;
    }
    if (ask_full) {
        const struct lang *L = &langs[ask_full - 1];
        int r = confirm(u, sfmt("Run the full %s?", L->name),
            sfmt("This computer has %s of memory. The full %s works here, but larger programs may run out of memory.%s",
                size_str(memory()), L->name, light_ok(L) ? " The light version needs only a few megabytes." : ""),
            "Run anyway", light_ok(L) ? "Use the light version" : "Cancel", 0);
        if (r) {
            ask_full = 0;
            if (r == 1) run(d, true);
            else if (light_ok(L)) {
                choice[L - langs] = 2;
                run(d, false);
            }
            u->again = true;
        }
    }
    if (args_open && d) {
        int r =
            ask_text(u, "Arguments of the program", "for example: input.txt --fast", d->args, sizeof(d->args), "Use");
        if (r) args_open = false;
    }
    if (ask_kind == 4) {
        int r = confirm(u, "Move to the trash?",
            sfmt("“%s” goes to the trash. You can restore it there.", base_name(ask_dir)), "Move to the trash",
            "Cancel", B_DANGER);
        if (r) {
            ask_kind = 0;
            if (r == 1) {
                if (trash_file(ask_dir)) say(sfmt("Cannot delete: %s", strerror(errno)), true);
                tree_old = true;
                tree_sel = -1;
            }
        }
    } else if (ask_kind) {
        int k = ask_kind,
            r = ask_text(u,
                k == 1       ? "New file"
                    : k == 2 ? "New folder"
                             : "New name",
                k == 1 ? "main.c" : "Name", ask_name, sizeof(ask_name), k == 3 ? "Rename" : "Create");
        if (r) {
            ask_kind = 0;
            if (r == 1 && *ask_name) {
                char p[PATH_MAX];
                if (k == 3) dir_of(ask_dir, p);
                else strcpy(p, ask_dir);
                size_t n = strlen(p);
                snprintf(p + n, sizeof(p) - n, "/%s", ask_name);
                int bad = 0;
                if (!access(p, F_OK)) {
                    errno = EEXIST;
                    bad = 1;
                } else if (k == 2) bad = mkdir(p, 0755);
                else if (k == 3) {
                    bad = rename(ask_dir, p);
                    if (!bad)
                        for (int i = 0; i < ndocs; i++)
                            if (!strcmp(docs[i]->path, ask_dir)) {
                                strcpy(docs[i]->path, p);
                                snprintf(docs[i]->name, sizeof(docs[i]->name), "%s", base_name(p));
                                docs[i]->e.lang = lang_for(p, first_text(&docs[i]->e));
                                docs[i]->e.hl_ok = 1;
                            }
                } else {
                    char s[PATH_MAX];
                    dir_of(p, s);
                    mkdirs(s);
                    const struct lang *L = lang_for(p, NULL);
                    (void)L;
                    bad = write_file(p, "", 0);
                    if (!bad) {
                        start_page = false;
                        open_path(p);
                    }
                }
                if (bad) say(sfmt("“%s”: %s", ask_name, strerror(errno)), true);
                if (k != 3 && strcmp(ask_dir, root) && fold_at(ask_dir) < 0) fold(ask_dir);
                tree_old = true;
            }
        }
    }
    if (prefs_open) {
        struct rect q = modal(u, 440, 390, "Preferences");
        static const char *const N[] = { "Wrap long lines", "Line numbers", "Suggest words while typing" };
        int *V[] = { &o_wrap, &o_nums, &o_words };
        for (int i = 0; i < 3; i++) {
            struct rect l = cut_top(&q, 38);
            text_in(u->c, l, 0, F_REG, T.fs, N[i], T.text);
            if (toggle(u, center(cut_right(&l, 44), 44, 24), V[i])) conf_save();
        }
        struct rect l = cut_top(&q, 42);
        text_in(u->c, l, 0, F_REG, T.fs, "Text size", T.text);
        float s = o_size ? o_size : P.font_size;
        struct rect v = cut_right(&l, 200);
        text_in(u->c, cut_right(&v, 34), A_RIGHT, F_REG, T.fs, sfmt("%.0f", s), T.dim);
        if (slider(u, inset2(v, 4, 8), &s, 8, 32)) {
            o_size = roundf(s);
            conf_save();
        }
        l = cut_top(&q, 42);
        text_in(u->c, l, 0, F_REG, T.fs, "Colours", T.text);
        static char it[512];
        int sel = 0;
        snprintf(it, sizeof(it), "Like the desktop");
        for (int i = 0; i < nterm_schemes; i++) {
            strcat(it, "|");
            strcat(it, term_schemes[i].name);
            if (!strcmp(term_schemes[i].name, o_scheme)) sel = i + 1;
        }
        if (dropdown(u, center(cut_right(&l, 200), 200, 32), it, &sel)) {
            snprintf(o_scheme, sizeof(o_scheme), "%s", sel ? term_schemes[sel - 1].name : "");
            conf_save();
        }
        l = cut_top(&q, 42);
        text_in(u->c, l, 0, F_REG, T.fs, "Run programs with", T.text);
        int m = !strcmp(P.micro, "full") ? 1 : !strcmp(P.micro, "micro") ? 2 : 0;
        if (dropdown(u, center(cut_right(&l, 200), 200, 32),
                "What fits the memory|The full languages|The light versions", &m)) {
            strcpy(P.micro, m == 1 ? "full" : m == 2 ? "micro" : "auto");
            prefs_save();
            memset(choice, 0, sizeof(choice));
        }
        struct rect b = cut_bottom(&q, 34);
        if (button(u, cut_right(&b, 90), "Done", B_PRIMARY) || ui_key(u, 0, KEY_ESC)) {
            prefs_open = false;
            take_focus = true;
        }
        modal_end(u);
    }
    if (pick.open && filepick(u, &pick)) {
        if (pick_for == 1) {
            start_page = false;
            open_path(pick.path);
        } else if (pick_for == 2) {
            set_root(pick.path);
            start_page = !ndocs;
        } else if (d) {
            snprintf(d->path, sizeof(d->path), "%s", pick.path);
            snprintf(d->name, sizeof(d->name), "%s", base_name(pick.path));
            const struct lang *L = lang_for(d->path, first_text(&d->e));
            if (L != &langs[0]) d->e.lang = L;
            d->e.hl_ok = 1;
            if (save(d)) {
                remember(d->path);
                dir_of(d->path, last_dir);
            } else *d->path = 0;
        }
        take_focus = true;
        u->again = true;
    }
    (void)run_after;
}

// ---- the menu bar -------------------------------------------------------------------------------
struct bar {
    const char *name, *items;
    short x[24];
};

static const struct bar BAR[] = {
    { "File",
        "file-plus:New file\tCtrl+N|file-text:Open a file…\tCtrl+O|folder-open:Open a folder…\tCtrl+Shift+O|-|save:Save\tCtrl+S|Save as…\tCtrl+Shift+S|Save all files|-|folder:Show in Files|Close the folder|-|close:Close the file\tCtrl+W|Close all files|-|home:Start page",
        { X_NEW, X_OPEN, X_FOLDER, 0, X_SAVE, X_SAVEAS, X_SAVEALL, 0, X_FILES, X_UNFOLDER, 0, X_CLOSE, X_CLOSEALL, 0,
            X_HOME } },
    { "Edit",
        "undo:Undo\tCtrl+Z|redo:Redo\tCtrl+Y|-|cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|-|search:Find\tCtrl+F|replace:Replace\tCtrl+H|Find in all files\tCtrl+Shift+F|-|code:Comment on or off\tCtrl+/|indent:Indent\tTab|outdent:Outdent\tShift+Tab|Remove spaces at the ends of lines",
        { X_EDIT + ED_UNDO, X_EDIT + ED_REDO, 0, X_EDIT + ED_CUT, X_EDIT + ED_COPY, X_EDIT + ED_PASTE, 0, X_FIND,
            X_REPLACE, X_FINDALL, 0, X_COMMENT, X_EDIT + ED_INDENT, X_EDIT + ED_OUTDENT, X_TRIM } },
    { "Selection",
        "check:Select all\tCtrl+A|text-cursor:Select the next same word\tCtrl+D|-|copy:Duplicate the line\tCtrl+Shift+D|arrow-up:Move the line up\tAlt+Up|arrow-down:Move the line down\tAlt+Down|trash:Delete the line\tCtrl+Shift+K|-|sort:Sort the lines|Make UPPERCASE|Make lowercase",
        { X_EDIT + ED_ALL, X_EDIT + ED_NEXT, 0, X_DUP, X_LUP, X_LDOWN, X_EDIT + ED_DELLINE, 0, X_SORT, X_UPPER,
            X_LOWER } },
    { "View", NULL,
        { X_PALETTE, 0, X_SIDE, X_VFILES, X_FINDALL, X_VLIST, X_VRUN, 0, X_BADS, X_OUTPUT, X_TERM, 0, X_SPLIT, X_MAP,
            X_NUMS, X_WRAP, X_WORDS, 0, X_BIG, X_SMALL, X_RESET, 0, X_FULL } },
    { "Go",
        "file-text:Go to a file…\tCtrl+P|cube:Go to a function or class…\tCtrl+T|list-number:Go to a line…\tCtrl+G|-|warning:Next problem\tF8|Previous problem\tShift+F8|-|next:Next file\tCtrl+Tab|prev:Previous file\tCtrl+Shift+Tab",
        { X_GOFILE, X_SYMBOL, X_GOLINE, 0, X_BADNEXT, X_BADPREV, 0, X_NEXT, X_PREV } },
    { "Run", NULL, { X_RUN, X_STOP, 0, X_ARGS, X_VRUN, X_MAKE, 0, X_LANGS } },
    { "Terminal", "plus:New terminal|terminal:Show the terminal\tCtrl+`|activity:Show the output\tCtrl+Shift+U",
        { X_NEWTERM, X_TERM, X_OUTPUT } },
    { "Help",
        "search:All commands…\tCtrl+Shift+P|-|help:Help for programming|keyboard:Help for keys|info:About the languages…",
        { X_PALETTE, 0, X_HELP, X_KEYS, X_LANGS } },
};

static const char *bar_items(int i) {
    if (BAR[i].items) return BAR[i].items;
    static char b[1400];
    if (!strcmp(BAR[i].name, "Run"))
        snprintf(b, sizeof(b),
            "play:%sRun the program\tF5|stop:%sStop the program\tShift+F5|-|edit:%sSet the arguments…|sliders:How it runs|hammer:Run make\tF7|-|info:About the languages…",
            runs(doc()) && !start_page && !running ? "" : "!", running ? "" : "!", doc() && !start_page ? "" : "!");
    else
        snprintf(b, sizeof(b),
            "search:All commands…\tCtrl+Shift+P|-|%sSide bar\tCtrl+B|copy:Files\tCtrl+Shift+E|search:Find in all files\tCtrl+Shift+F|list:Outline\tCtrl+Shift+T|play:Run|-|warning:Problems\tCtrl+Shift+M|activity:Output\tCtrl+Shift+U|terminal:Terminal\tCtrl+`|-|%sTwo files side by side\tCtrl+\\|%sSmall map of the file|%sLine numbers|%sWrap long lines\tAlt+Z|%sSuggestions|-|zoom-in:Larger text\tCtrl++|zoom-out:Smaller text\tCtrl+-|Normal text size\tCtrl+0|-|fullscreen:Full screen\tF11",
            side ? "*" : "", split ? "*" : "", o_map ? "*" : "", o_nums ? "*" : "", o_wrap ? "*" : "",
            o_words ? "*" : "");
    return b;
}

static bool menu_is(struct ui *u, const void *p) {
    return u->pop.id == ((u64)(uintptr_t)p * 0x9E3779B97F4A7C15ull | 1);
}

static void run_buttons(struct ui *u, struct rect *b) {
    struct doc *d = doc();
    if (!running && (!d || start_page || !runs(d))) return;
    const struct lang *L = d ? d->e.lang : &langs[0];
    bool mic = light(L);
    struct rect k = cut_right(b, running ? 78 : 104);
    if (running) {
        if (button(u, center(k, 74, 30), "stop|Stop", B_DANGER)) command(u, X_STOP);
        return;
    }
    struct rect m = R(k.x + 2, k.y + 6, 72, 30), o = R(m.x + 73, m.y, 28, 30);
    if (button(u, m, "play|Run", B_PRIMARY)) command(u, X_RUN);
    tooltip(u, m, sfmt("Run with %s (F5)", mic ? first_word(L->micro) : L->tool));
    if (icon_button(u, o, "chevron-down", "How to run", 0)) menu_open(u, "run");
    static char it[600];
    bool fo = full_ok(L), li = light_ok(L);
    if (same(L) || !L->micro || !L->full)
        snprintf(it, sizeof(it), "play:%sRun with %s\tF5|zap:!No %s version", fo || li ? "" : "!", L->tool,
            L->micro ? "other" : "light");
    else
        snprintf(it, sizeof(it), "%s:%sFull language: %s%s|%s:%sLight version: %s%s", mic ? "layers" : "check",
            fo ? "" : "!", L->tool, fo ? "" : " (not installed)", mic ? "check" : "zap", li ? "" : "!",
            first_word(L->micro), li ? "" : " (not installed)");
    strcat(it, "|-|edit:Arguments…|hammer:Run make\tF7|terminal:Open a terminal\tCtrl+`|-|info:About the languages…");
    int q = menu(u, "run", it);
    if (q == 0) {
        choice[L - langs] = 1;
        command(u, X_RUN);
    } else if (q == 1) {
        choice[L - langs] = 2;
        command(u, X_RUN);
    } else if (q == 3) command(u, X_ARGS);
    else if (q == 4) command(u, X_MAKE);
    else if (q == 5) command(u, X_TERM);
    else if (q == 7) command(u, X_LANGS);
}

static void top(struct ui *u, struct rect b) {
    float fs = T.fs - 0.5f, all = 0;
    for (int i = 0; i < LEN(BAR); i++) all += text_w(F_REG, fs, BAR[i].name) + 17;
    app_icon(u->c, "editor", center(cut_left(&b, 28), 20, 20));
    cut_left(&b, 4);
    bool wide = b.w > all + 330;
    if (wide) {
        bool any = false;
        for (int i = 0; i < LEN(BAR); i++) any |= menu_is(u, BAR[i].name);
        for (int i = 0; i < LEN(BAR); i++) {
            struct rect q = cut_left(&b, text_w(F_REG, fs, BAR[i].name) + 17);
            q = center(q, q.w, 28);
            bool on = menu_is(u, BAR[i].name), in = inside(q, u->mx, u->my);
            NOTE("menu\t%s", BAR[i].name);
            int h = ui_hit(u, 900 + i, q);
            if (on || (h & H_HOVER && !u->pop.id))
                round_fill(u->c, q, T.style == ST_CLASSIC ? 0 : 6, on ? T.press : T.hover);
            text_in(u->c, q, A_CENTER, F_REG, fs, BAR[i].name, u->state & 1 ? T.text : T.dim);
            if (h & H_PRESS || (any && in && !on)) menu_open_at(u, BAR[i].name, q.x, q.y + q.h + 3);
            int m = menu(u, BAR[i].name, bar_items(i));
            if (m >= 0 && BAR[i].x[m]) command(u, BAR[i].x[m]);
        }
    } else {
        // a narrow window has one button for all menus
        static const char *all_;
        if (icon_button(u, center(cut_left(&b, 34), 30, 30), "menu", "Menu", 0)) menu_open(u, &all_);
        int m = menu(u, &all_, "File|Edit|Selection|View|Go|Run|Terminal|Help");
        static int sub = -1;
        static float sx, sy;
        if (m >= 0) {
            sub = m;
            sx = 50;
            sy = 44;
            menu_open_at(u, BAR[m].name, sx, sy);
        }
        for (int i = 0; i < LEN(BAR); i++) {
            int k = i == sub ? menu(u, BAR[i].name, bar_items(i)) : -1;
            if (k >= 0 && BAR[i].x[k]) command(u, BAR[i].x[k]);
        }
    }
    if (icon_button(u, center(cut_right(&b, 32), 28, 28), "terminal", "Panel (Ctrl+J)", panel ? B_ON : 0))
        command(u, X_PANEL);
    if (icon_button(u, center(cut_right(&b, 32), 28, 28), "sidebar", "Side bar (Ctrl+B)", side ? B_ON : 0))
        command(u, X_SIDE);
    cut_right(&b, 6);
    run_buttons(u, &b);
    cut_right(&b, 8);
    cut_left(&b, 10);
    // the field in the middle: files, commands, functions, lines
    float w = MIN(b.w, 420);
    if (w < 90) return;
    struct rect q = R(CLAMP((u->w - w) / 2, b.x, b.x + b.w - w), b.y + 7, w, b.h - 14);
    NOTE("button\tSearch");
    int h = ui_hit(u, 920, q);
    round_fill(u->c, q, T.style == ST_CLASSIC ? 0 : 7, h & H_HOVER ? T.hover : T.field);
    round_line(u->c, q, T.style == ST_CLASSIC ? 0 : 7, 1, T.line);
    const char *s = *root ? base_name(root) : "Search files and commands";
    float tw = MIN(text_w(F_REG, fs, s), q.w - 50);
    icon(u->c, "search", R(q.x + (q.w - tw) / 2 - 20, q.y + (q.h - 14) / 2, 14, 14), T.faint);
    text_in(u->c, R(q.x + (q.w - tw) / 2, q.y, q.w - (q.w - tw) / 2 - 6, q.h), A_LEFT, F_REG, fs, s, T.dim);
    tooltip(u, q, "Go to a file (Ctrl+P), a command (Ctrl+Shift+P) or a function (Ctrl+T)");
    if (h & H_CLICK) {
        if (*root) command(u, X_GOFILE);
        else command(u, X_PALETTE);
    }
}

// one text with the path above it
static void text_pane(struct ui *u, struct rect r, struct doc *d) {
    struct edit *e = &d->e;
    e->wrap = o_wrap;
    e->nums = o_nums;
    e->complete = o_words;
    e->size = o_size ? o_size : P.font_size;
    e->sch = scheme();
    e->map = o_map ? 92 : 0;
    if (!finding) *e->find = 0;
    crumbs(u, cut_top(&r, 24), d);
    if (d->changed) {
        struct rect k = cut_top(&r, 40);
        fill(u->c, k, alpha(T.warn, 0.16f));
        k = inset2(k, 12, 5);
        icon(u->c, "warning", R(k.x, k.y + 7, 16, 16), T.warn);
        if (button(u, cut_right(&k, 96), "Keep mine", B_SMALL)) d->changed = false;
        cut_right(&k, 8);
        if (button(u, cut_right(&k, 110), "Load again", B_SMALL)) {
            d->e.saved = d->e.at;
            d->mt.tv_sec = 0;
            d->changed = false;
            check_disk();
        }
        text_in(
            u->c, R(k.x + 26, k.y, k.w - 26, k.h), 0, F_REG, T.fs, "Another program has changed this file.", T.text);
    }
    for (int i = 0; i < ndocs; i++)
        if (docs[i] == d) {
            ed_view(u, r, e);
            break;
        }
}

static int index_of(const struct doc *d) {
    for (int i = 0; i < ndocs; i++)
        if (docs[i] == d) return i;
    return -1;
}

static void texts(struct ui *u, struct rect r) {
    struct doc *d = doc();
    outline_now(u, d);
    if (split) {
        // the current file stays in its half; one that the other half shows moves the cursor there
        if (pane[!pane_on] == d) pane_on = !pane_on;
        pane[pane_on] = d;
        if (index_of(pane[!pane_on]) < 0) split = false;
    }
    if (finding) find_bar(u, &r, d);
    if (take_focus && !finding) u->focus = ptr_id(u, &d->e);
    take_focus = false;
    if (!split) {
        text_pane(u, r, d);
        return;
    }
    if (split_at < 60 || split_at > r.w - 60) split_at = r.w / 2;
    float w = splitter(u, r, &split_at, 120, MAX(140, r.w - 120), true);
    struct doc *a = pane[0], *b = pane[1], *other = pane[!pane_on];
    text_pane(u, R(r.x, r.y, w - 1, r.h), a);
    fill(u->c, R(r.x + w - 1, r.y, 1, r.h), T.line);
    if (index_of(b) >= 0) text_pane(u, R(r.x + w, r.y, r.w - w, r.h), b);
    if (index_of(other) >= 0 && u->focus == ptr_id(u, &other->e)) {
        pane_on = !pane_on;
        cur = index_of(other);
        u->again = true;
    }
}

// ---- the window ---------------------------------------------------------------------------------
static void frame(struct ui *u, void *data) {
    (void)data;
    static bool had;
    bool foc = u->state & 1;
    if (foc && !had) check_disk();
    had = foc;
    run_state();
    if (!ndocs) start_page = true;
    struct rect b, r = header_bar(u, 42, &b);
    top(u, b);
    status(u, cut_bottom(&r, 26));
    activity(u, cut_left(&r, 46));
    if (side) {
        float sw = splitter(u, r, &side_w, 170, MAX(180, r.w * 0.6f), true);
        struct rect s = cut_left(&r, sw);
        project(u, R(s.x, s.y, s.w - 1, s.h));
    }
    if (panel) {
        static float at;
        at = r.h - panel_h;
        splitter(u, r, &at, 90, MAX(110, r.h - 70), false);
        panel_h = r.h - at;
        struct rect p = cut_bottom(&r, panel_h);
        bottom(u, R(p.x, p.y + 1, p.w, p.h - 1));
    }
    if (ndocs) tabs(u, cut_top(&r, 34));
    struct doc *d = doc();
    if (!ndocs) start_page = true;
    if (start_page || !d) {
        fill(u->c, r, T.bg);
        start(u, r);
    } else texts(u, r);
    d = doc();
    if (u->dropped) {
        start_page = false;
        open_path(u->dropped);
        u->again = true;
    }
    bool modal_on = pal.on || closing >= 0 || close_all || pick.open || prefs_open || ask_kind || args_open || ask_full;
    if (u->key && !u->key_used && !u->pop.id && !modal_on) {
        static const struct {
            int m, k, x;
        } K[] = { { M_CTRL, 'N', X_NEW }, { M_CTRL, 'O', X_OPEN }, { M_CTRL | M_SHIFT, 'O', X_FOLDER },
            { M_CTRL, 'S', X_SAVE }, { M_CTRL | M_SHIFT, 'S', X_SAVEAS }, { M_CTRL, 'W', X_CLOSE },
            { M_CTRL, 'F', X_FIND }, { M_CTRL, 'H', X_REPLACE }, { M_CTRL | M_SHIFT, 'F', X_FINDALL },
            { M_CTRL, 'P', X_GOFILE }, { M_CTRL | M_SHIFT, 'P', X_PALETTE }, { M_CTRL, 'G', X_GOLINE },
            { M_CTRL, 'T', X_SYMBOL }, { M_CTRL | M_SHIFT, 'E', X_VFILES }, { M_CTRL | M_SHIFT, 'T', X_VLIST },
            { M_CTRL | M_SHIFT, 'M', X_BADS }, { M_CTRL | M_SHIFT, 'U', X_OUTPUT }, { M_CTRL, '\\', X_SPLIT },
            { 0, KEY_F8, X_BADNEXT }, { M_SHIFT, KEY_F8, X_BADPREV }, { M_CTRL, 'B', X_SIDE }, { M_CTRL, 'J', X_PANEL },
            { M_CTRL, '`', X_TERM }, { M_CTRL, ',', X_PREFS }, { M_ALT, 'Z', X_WRAP }, { M_CTRL, '+', X_BIG },
            { M_CTRL, '=', X_BIG }, { M_CTRL | M_SHIFT, '+', X_BIG }, { M_CTRL, '-', X_SMALL },
            { M_CTRL, '0', X_RESET }, { 0, KEY_F5, X_RUN }, { M_SHIFT, KEY_F5, X_STOP }, { 0, KEY_F7, X_MAKE },
            { M_CTRL, KEY_TAB, X_NEXT }, { M_CTRL | M_SHIFT, KEY_TAB, X_PREV }, { M_CTRL, KEY_PGDN, X_NEXT },
            { M_CTRL, KEY_PGUP, X_PREV } };
        for (int i = 0; i < LEN(K); i++)
            if (ui_key(u, K[i].m, K[i].k)) {
                command(u, K[i].x);
                break;
            }
        if (d && ui_key(u, 0, KEY_F3)) {
            ed_find(&d->e, 1, false);
            u->again = true;
        }
        if (d && ui_key(u, M_SHIFT, KEY_F3)) {
            ed_find(&d->e, -1, false);
            u->again = true;
        }
        if (ui_key(u, 0, KEY_F11)) win_state(u->win, 3);
    }
    dialogs(u);
    say_frame(u);
    if (win && !win->closing) {
        d = doc();
        win_title(win, d && !start_page ? sfmt("%s%s — Forge", dirty(d) ? "• " : "", d->name) : "Forge");
    }
    if (running) ui_wake(u, 0.2);
}

static bool may_close(void *data) {
    (void)data;
    for (int i = 0; i < ndocs; i++)
        if (dirty(docs[i])) {
            close_all = 1;
            closing = -1;
            return false;
        }
    return true;
}

// forge --outline FILE…: what the files define, one line each
static int print_outline(int n, char **f) {
    int bad = 0;
    struct sym *s = malloc(20000 * sizeof(*s));
    for (int i = 0; i < n; i++) {
        struct edit e;
        ed_init(&e);
        if (ed_load(&e, f[i])) {
            fprintf(stderr, "%s: %s\n", f[i], strerror(errno));
            bad = 1;
            continue;
        }
        e.lang = lang_for(f[i], first_text(&e));
        int k = code_outline(&e, s, 20000);
        if (n > 1) printf("%s:\n", f[i]);
        for (int j = 0; j < k; j++)
            printf("%6d  %s  %*s%s\n", s[j].l + 1,
                s[j].kind == 'f'       ? "function"
                    : s[j].kind == 'c' ? "type    "
                    : s[j].kind == 'm' ? "section "
                    : s[j].kind == 'h' ? "heading "
                    : s[j].kind == 'k' ? "key     "
                                       : "to do   ",
                s[j].depth * 2, "", s[j].name);
        ed_free(&e);
    }
    free(s);
    return bad;
}

int app_editor(int c, char **v) {
    prefs_load();
    if (c > 2 && !strcmp(v[1], "--outline")) return print_outline(c - 2, v + 2);
    conf_load();
    side = side && *root;
    win = win_open("Forge", "editor", 1180, 740, 0, frame, NULL);
    win->may_close = may_close;
    for (int i = 1; i < c; i++) {
        if (!strncmp(v[i], "--new=", 6)) {
            from_template(lang_by_id(v[i] + 6));
            continue;
        }
        if (!strcmp(v[i], "--run")) {
            run(doc(), false);
            continue;
        }
        int line = 0;
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s", v[i]);
        char *k = strrchr(p, ':');
        if (k && k[1] && strspn(k + 1, "0123456789") == strlen(k + 1) && access(v[i], F_OK)) {
            line = atoi(k + 1);
            *k = 0;
        }
        struct doc *d = open_path(p);
        if (d && line) ed_goto(&d->e, line - 1, 0);
    }
    start_page = !ndocs;
    int r = app_run();
    if (out) term_close(out);
    if (sh) term_close(sh);
    return r;
}
