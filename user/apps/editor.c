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
static int side = 1, side_tab, panel, panel_tab, o_wrap, o_nums = 1, o_words = 1;
static float side_w = 226, panel_h = 230, o_size;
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
        "root=%s\nside=%d\nside_w=%.0f\npanel_h=%.0f\nwrap=%d\nnumbers=%d\nwords=%d\nsize=%.1f\ncolours=%s\n", root,
        side, side_w, panel_h, o_wrap, o_nums, o_words, o_size, o_scheme);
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

static void doc_free(int i) {
    if (i < 0 || i >= ndocs) return;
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
    X_LANGS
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
    { X_NEXT, "Next file", "Ctrl+Tab" },
    { X_PREV, "Previous file", "Ctrl+Shift+Tab" },
    { X_SIDE, "Show or hide the project", "Ctrl+B" },
    { X_PANEL, "Show or hide the output", "Ctrl+J" },
    { X_TERM, "Terminal", "Ctrl+`" },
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
};
static bool finding, replacing, args_open, prefs_open, start_page;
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
        side_tab = 1;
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
    }
    u->again = true;
}

// ---- parts of the window ------------------------------------------------------------------------
static void tabs(struct ui *u, struct rect b) {
    static int menu_tab;
    if (!ndocs || start_page) {
        text_in(u->c, inset2(b, 8, 0), A_LEFT, F_BOLD, T.fs, *root ? base_name(root) : "Forge",
            u->state & 1 ? T.text : T.dim);
        if (!ndocs) return;
    }
    float w = clampf(b.w / ndocs, 92, 190);
    static float off;
    float over = MAX(0, w * ndocs - b.w);
    if (start_page) return;
    if (cur * w - off < 0) off = cur * w;
    if ((cur + 1) * w - off > b.w) off = (cur + 1) * w - b.w;
    off = clampf(off, 0, over);
    struct box all = clip_to(u->c, b);
    int shut = -1;
    for (int i = 0; i < ndocs; i++) {
        struct doc *d = docs[i];
        struct rect q = R(b.x + i * w - off, 6, w - 4, 30);
        if (q.x + q.w < b.x || q.x > b.x + b.w) continue;
        int h = ui_hit(u, 100 + i, q);
        bool on = i == cur;
        if (on || h & H_HOVER) round_fill(u->c, q, T.style == ST_CLASSIC ? 0 : 8, on ? T.press : T.hover);
        file_icon(u->c, d->name, false, R(q.x + 8, q.y + 7, 16, 16));
        text_in(u->c, R(q.x + 30, q.y, q.w - 56, 30), A_LEFT, on ? F_MED : F_REG, T.fs - 0.5f, d->name,
            on ? T.text : T.dim);
        struct rect x = R(q.x + q.w - 26, q.y + 4, 22, 22);
        bool xh = inside(x, u->mx, u->my);
        if (dirty(d) && !xh) disc(u->c, x.x + 11, x.y + 11, 3.5f, T.accent);
        else if ((on || h & H_HOVER || xh) && icon_button(u, x, "close", NULL, B_SMALL)) shut = i;
        if (h & H_PRESS && !xh) {
            cur = i;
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
    int m = menu(u, "tab", "close:Close\tCtrl+W|Close the others|-|copy:Copy the path|folder:Show in Files");
    if (m >= 0 && menu_tab < ndocs) {
        cur = menu_tab;
        if (m == 0) shut = menu_tab;
        else if (m == 1) {
            for (int i = ndocs - 1; i >= 0; i--)
                if (i != menu_tab && !dirty(docs[i])) {
                    doc_free(i);
                    if (i < menu_tab) menu_tab--;
                }
            cur = menu_tab;
        } else if (m == 3) clipboard_set(docs[cur]->path, -1);
        else if (m == 4) command(u, X_FILES);
    }
    if (shut >= 0 && shut < ndocs) {
        if (dirty(docs[shut])) {
            cur = closing = shut;
        } else doc_free(shut);
        u->again = true;
    }
}

// 1 new file, 2 new folder, 3 rename, 4 delete
static char ask_name[256];
static int ask_kind;
static char ask_dir[PATH_MAX];

static void project(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect h = cut_top(&r, 38);
    h = inset2(h, 8, 5);
    static const char *const IC[] = { "folder", "search" },
                             *const TT[] = { "Files (Ctrl+B)", "Find in all files (Ctrl+Shift+F)" };
    for (int i = 0; i < 2; i++)
        if (icon_button(u, cut_left(&h, 30), IC[i], TT[i], side_tab == i ? B_ON : 0)) side_tab = i;
    if (side_tab == 0) {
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
            return;
        }
        if (tree_old) tree_scan();
        struct rect t = cut_top(&r, 24);
        text_in(u->c, inset2(t, 14, 0), A_LEFT, F_BOLD, T.fs - 1.5f, base_name(root), T.dim);
        struct rect c = scroll_begin(u, r, &tree_sc);
        int a = MAX(0, (int)((r.y - c.y) / 25)), b = MIN(ntree, (int)((r.y + r.h - c.y) / 25) + 1), act = -1;
        struct doc *d = doc();
        for (int i = a; i < b; i++) {
            struct node *n = &tree[i];
            struct rect q = R(c.x + 5, c.y + i * 25, c.w - 12, 25);
            int s = list_row(u, q, n, (d && !strcmp(d->path, n->path) && !start_page) || i == tree_sel);
            float x = q.x + 6 + n->depth * 14;
            if (n->dir) icon(u->c, n->open ? "chevron-down" : "chevron-right", R(x, q.y + 6, 13, 13), T.dim);
            file_icon(u->c, n->path, n->dir, R(x + 15, q.y + 4, 17, 17));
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
            s ? "file-plus:New file…|folder-plus:New folder…|-|edit:Rename…|copy:Copy the path|trash:Move to the trash|-|terminal:Open a terminal here|folder:Show in Files"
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
                    file_icon(u->c, k->path, false, R(c.x + 10, y + 5, 16, 16));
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

static void bottom(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect h = inset2(cut_top(&r, 34), 8, 3);
    struct {
        const char *n;
        int w;
    } B[2] = { { "Output", 74 }, { "Terminal", 82 } };
    for (int i = 0; i < 2; i++) {
        struct rect q = cut_left(&h, B[i].w);
        if (button(u, inset2(q, 2, 0), B[i].n, B_SMALL | (panel_tab == i ? B_ON : B_GHOST))) {
            if (i) shell_open();
            panel_tab = i;
        }
    }
    if (icon_button(u, cut_right(&h, 28), "close", "Hide (Ctrl+J)", 0)) {
        panel = 0;
        take_focus = true;
    }
    if (panel_tab == 0) {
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
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line);
    struct doc *d = doc();
    r = inset2(r, 12, 0);
    float fs = T.fs - 1.5f;
    if (!d || start_page) {
        text_in(u->c, r, 0, F_REG, fs, *root ? short_path(root) : "Forge", T.dim);
        return;
    }
    struct edit *e = &d->e;
    struct rect L = cut_right(&r, text_w(F_REG, fs, e->lang->name) + 26);
    int h = ui_hit(u, 50, L);
    if (h & H_HOVER) round_fill(u->c, inset2(L, 0, 3), 5, T.hover);
    text_in(u->c, L, A_CENTER, F_REG, fs, e->lang->name, T.text);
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
    struct rect I = cut_right(&r, 92);
    h = ui_hit(u, 51, I);
    if (h & H_HOVER) round_fill(u->c, inset2(I, 0, 3), 5, T.hover);
    text_in(u->c, I, A_CENTER, F_REG, fs, e->spaces ? sfmt("%d spaces", e->tab) : sfmt("Tabs (%d)", e->tab), T.dim);
    if (h & H_CLICK) menu_open(u, "tabs");
    m = menu(u, "tabs", "2 spaces|4 spaces|8 spaces|-|Tabs, 4 wide|Tabs, 8 wide");
    if (m >= 0) {
        e->spaces = m < 3;
        e->tab = m == 0 ? 2 : m == 1 || m == 4 ? 4 : 8;
    }
    struct rect N = cut_right(&r, 66);
    h = ui_hit(u, 52, N);
    if (h & H_HOVER) round_fill(u->c, inset2(N, 0, 3), 5, T.hover);
    text_in(u->c, N, A_CENTER, F_REG, fs, e->crlf ? "CRLF" : "LF", T.dim);
    if (h & H_CLICK) e->crlf = !e->crlf;
    tooltip(u, N, "Line ends: LF (Unix) or CRLF (Windows)");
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
    struct rect W = cut_right(&r, 230);
    text_in(u->c, W, A_RIGHT, F_REG, fs,
        e->nc > 1 ? sfmt("%d cursors", e->nc)
            : sel ? sfmt("Line %d, column %d (%d selected)", p.l + 1, col, sel)
                  : sfmt("Line %d, column %d", p.l + 1, col),
        T.dim);
    int er = 0, wa = 0;
    for (int i = 0; i < e->ndg; i++)
        if (e->dg[i].warn) wa++;
        else er++;
    if (er || wa) {
        icon(u->c, "warning", R(r.x, r.y + 6, 14, 14), er ? T.bad : T.warn);
        text_in(u->c, R(r.x + 20, r.y, 200, r.h), 0, F_REG, fs,
            er ? sfmt("%d error%s%s", er, er > 1 ? "s" : "", wa ? sfmt(", %d warning%s", wa, wa > 1 ? "s" : "") : "")
               : sfmt("%d warning%s", wa, wa > 1 ? "s" : ""),
            T.dim);
        if (ui_hit(u, 53, R(r.x, r.y, 160, r.h)) & H_CLICK) {
            int l = e->c[0].p.l, best = -1;
            for (int i = 0; i < e->ndg; i++)
                if (e->dg[i].l > l && (best < 0 || e->dg[i].l < best)) best = e->dg[i].l;
            if (best < 0)
                for (int i = 0; i < e->ndg; i++)
                    if (best < 0 || e->dg[i].l < best) best = e->dg[i].l;
            ed_goto(e, best, 0);
        }
    } else text_in(u->c, r, 0, F_REG, fs, *d->path ? short_path(d->path) : "not saved yet", T.faint);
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
    int e = textbox(u, cut_top(&q, 38), pal.q, sizeof(pal.q), "File name; > for commands, : for a line", E_FOCUS);
    if (u->tb.id && u->frame % 100000 && !strcmp(pal.q, ">")) u->tb.sel = u->tb.cur;
    if (!strcmp(pal.q, ":")) u->tb.sel = u->tb.cur;
    if (e == 1) pal.sel = 0;
    cut_top(&q, 8);
    bool cmd = *pal.q == '>', ln = *pal.q == ':';
    const char *s = pal.q + (cmd || ln);
    int total = cmd ? LEN(CMDS) : ln ? 0 : pal.nf;
    for (int i = 0; i < total; i++) {
        const char *t = cmd ? CMDS[i].name : pal.f[i] + strlen(root) + 1;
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
        empty_state(u, q, "search", cmd || *root ? "Nothing found" : "No folder is open",
            cmd || *root ? "Try other letters." : "Open a folder to jump to its files.");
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
        else {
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

// ---- the window ---------------------------------------------------------------------------------
static void frame(struct ui *u, void *data) {
    (void)data;
    static bool had;
    bool foc = u->state & 1;
    if (foc && !had) check_disk();
    had = foc;
    run_state();
    struct doc *d = doc();
    if (!ndocs) start_page = true;
    struct rect b, r = header_bar(u, 42, &b);
    if (icon_button(u, center(cut_left(&b, 34), 30, 30), "sidebar", "Project (Ctrl+B)", side ? B_ON : 0))
        command(u, X_SIDE);
    if (icon_button(u, center(cut_right(&b, 34), 30, 30), "menu", "Menu", 0)) menu_open(u, "more");
    if (d && !start_page && runs(d)) {
        const struct lang *L = d->e.lang;
        bool mic = light(L);
        struct rect k = cut_right(&b, running ? 78 : 104);
        if (running) {
            if (button(u, center(k, 74, 30), "stop|Stop", B_DANGER)) command(u, X_STOP);
        } else {
            struct rect m = R(k.x + 2, k.y + 6, 72, 30), o = R(m.x + 73, m.y, 28, 30);
            if (button(u, m, "play|Run", B_PRIMARY)) command(u, X_RUN);
            tooltip(u, m, sfmt("Run with %s (F5)", mic ? first_word(L->micro) : L->tool));
            if (icon_button(u, o, "chevron-down", "How to run", 0)) menu_open(u, "run");
        }
        static char it[600];
        bool fo = full_ok(L), li = light_ok(L);
        if (same(L) || !L->micro || !L->full)
            snprintf(it, sizeof(it), "play:%sRun with %s\tF5|zap:!No %s version", fo || li ? "" : "!", L->tool,
                L->micro ? "other" : "light");
        else
            snprintf(it, sizeof(it), "%s:%sFull language: %s%s|%s:%sLight version: %s%s", mic ? "layers" : "check",
                fo ? "" : "!", L->tool, fo ? "" : " (not installed)", mic ? "check" : "zap", li ? "" : "!",
                first_word(L->micro), li ? "" : " (not installed)");
        strcat(
            it, "|-|edit:Arguments…|hammer:Run make\tF7|terminal:Open a terminal\tCtrl+`|-|info:About the languages…");
        int m = menu(u, "run", it);
        if (m == 0) {
            choice[L - langs] = 1;
            command(u, X_RUN);
        } else if (m == 1) {
            choice[L - langs] = 2;
            command(u, X_RUN);
        } else if (m == 3) command(u, X_ARGS);
        else if (m == 4) command(u, X_MAKE);
        else if (m == 5) command(u, X_TERM);
        else if (m == 7) command(u, X_LANGS);
    }
    if (icon_button(u, center(cut_right(&b, 34), 30, 30), "plus", "New file (Ctrl+N)", 0)) command(u, X_NEW);
    tabs(u, b);
    d = doc();
    static const int MO[] = { X_NEW, X_OPEN, X_FOLDER, 0, X_SAVE, X_SAVEAS, X_SAVEALL, 0, X_FIND, X_REPLACE, X_FINDALL,
        X_GOFILE, X_PALETTE, 0, X_TERM, X_WRAP, X_PREFS, X_HOME };
    int m = menu(u, "more",
        o_wrap
            ? "file-plus:New file\tCtrl+N|file-text:Open a file…\tCtrl+O|folder-open:Open a folder…\tCtrl+Shift+O|-|save:Save\tCtrl+S|Save as…\tCtrl+Shift+S|Save all files|-|search:Find\tCtrl+F|Replace\tCtrl+H|Find in all files\tCtrl+Shift+F|Go to a file…\tCtrl+P|All commands…\tCtrl+Shift+P|-|terminal:Terminal\tCtrl+`|*Wrap long lines\tAlt+Z|sliders:Preferences…\tCtrl+,|home:Start page"
            : "file-plus:New file\tCtrl+N|file-text:Open a file…\tCtrl+O|folder-open:Open a folder…\tCtrl+Shift+O|-|save:Save\tCtrl+S|Save as…\tCtrl+Shift+S|Save all files|-|search:Find\tCtrl+F|Replace\tCtrl+H|Find in all files\tCtrl+Shift+F|Go to a file…\tCtrl+P|All commands…\tCtrl+Shift+P|-|terminal:Terminal\tCtrl+`|wrap:Wrap long lines\tAlt+Z|sliders:Preferences…\tCtrl+,|home:Start page");
    if (m >= 0) command(u, MO[m]);
    status(u, cut_bottom(&r, 26));
    if (side) {
        float sw = splitter(u, r, &side_w, 150, MAX(160, r.w * 0.6f), true);
        struct rect s = cut_left(&r, sw);
        project(u, R(s.x, s.y, s.w - 1, s.h));
    }
    if (panel) {
        static float at;
        at = r.h - panel_h;
        splitter(u, r, &at, 60, MAX(80, r.h - 70), false);
        panel_h = r.h - at;
        struct rect p = cut_bottom(&r, panel_h);
        bottom(u, R(p.x, p.y + 1, p.w, p.h - 1));
    }
    d = doc();
    if (!ndocs) start_page = true;
    if (start_page || !d) {
        fill(u->c, r, T.bg);
        start(u, r);
    } else {
        struct edit *e = &d->e;
        e->wrap = o_wrap;
        e->nums = o_nums;
        e->complete = o_words;
        e->size = o_size ? o_size : P.font_size;
        e->sch = scheme();
        if (!finding) *e->find = 0;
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
            text_in(u->c, R(k.x + 26, k.y, k.w - 26, k.h), 0, F_REG, T.fs, "Another program has changed this file.",
                T.text);
        }
        if (finding) find_bar(u, &r, d);
        if (take_focus && !finding) u->focus = ptr_id(u, &d->e);
        take_focus = false;
        if (ndocs && doc() == d) ed_view(u, r, e);
    }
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
            { M_CTRL, 'B', X_SIDE }, { M_CTRL, 'J', X_PANEL }, { M_CTRL, '`', X_TERM }, { M_CTRL, ',', X_PREFS },
            { M_ALT, 'Z', X_WRAP }, { M_CTRL, '+', X_BIG }, { M_CTRL, '=', X_BIG }, { M_CTRL | M_SHIFT, '+', X_BIG },
            { M_CTRL, '-', X_SMALL }, { M_CTRL, '0', X_RESET }, { 0, KEY_F5, X_RUN }, { M_SHIFT, KEY_F5, X_STOP },
            { 0, KEY_F7, X_MAKE }, { M_CTRL, KEY_TAB, X_NEXT }, { M_CTRL | M_SHIFT, KEY_TAB, X_PREV },
            { M_CTRL, KEY_PGDN, X_NEXT }, { M_CTRL, KEY_PGUP, X_PREV } };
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

int app_editor(int c, char **v) {
    prefs_load();
    conf_load();
    side = side && *root;
    win = win_open("Forge", "editor", 1060, 700, 0, frame, NULL);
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
