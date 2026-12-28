// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Cleaner: what fills the disk and the memory, and how to get it back. Nothing is deleted before it has been
// shown; files of the user go to the trash, only what programs make again by themselves is removed at once.
#include <sys/statvfs.h>
#include "apps.h"

enum { P_CLEAN, P_BIG, P_TWINS, P_FOLDERS, P_MEMORY };

static int page;
static struct win *win;
static double freed;

// ---- walking through folders --------------------------------------------------------------------
struct visit {
    void (*file)(const char *path, const struct stat *s, void *arg);
    void *arg;
    struct task *t;
    int seen;
};

static void walk(struct visit *v, char *p, int depth, dev_t dev) {
    int n = strlen(p);
    DIR *d = opendir(p);
    struct dirent *e;
    while (d && !(v->t && v->t->stop) && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (snprintf(p + n, PATH_MAX - n, "/%s", e->d_name) >= PATH_MAX - n) continue;
        struct stat s;
        if (lstat(p, &s)) continue;
        if (S_ISDIR(s.st_mode)) {
            if (depth < 40 && s.st_dev == dev) walk(v, p, depth + 1, dev);
        } else if (S_ISREG(s.st_mode)) v->file(p, &s, v->arg);
        if (v->t && !(++v->seen & 1023)) task_wake(v->t);
    }
    if (d) closedir(d);
    p[n] = 0;
}

static void visit(const char *dir, void (*file)(const char *, const struct stat *, void *), void *arg, struct task *t) {
    char p[PATH_MAX];
    struct stat s;
    snprintf(p, sizeof(p), "%s", dir);
    if (lstat(p, &s)) return;
    struct visit v = { file, arg, t, 0 };
    if (S_ISDIR(s.st_mode)) walk(&v, p, 0, s.st_dev);
}

static u64 room(const struct stat *s) { return s->st_blocks ? (u64)s->st_blocks * 512 : (u64)s->st_size; }

// ---- what can go --------------------------------------------------------------------------------
static struct kind {
    const char *icon, *name, *about;
    bool on, admin;
    u64 size;
    int n;
} kinds[] = {
    { "trash", "Trash", "Files that you have deleted", true },
    { "image", "Small copies and lists", "Previews, the index of your music. Programs make them again", true },
    { "file-text", "Notes of programs", "What apps have written down about errors", true },
    { "download", "Broken off downloads", "Files that were never finished", true },
    { "clock", "Temporary files", "Left behind by programs, older than a day", true },
    { "list", "Messages of the system", "Needs the password of an administrator", false, true },
};
enum { K_TRASH, K_CACHE, K_LOGS, K_PARTS, K_TMP, K_SYS };

static struct task scan;
static bool scanned;

static void add_all(const char *p, const struct stat *s, void *a) {
    (void)p;
    struct kind *k = a;
    k->size += room(s);
    k->n++;
}

static bool is_log(const char *p) { return ext_in(p, "log"); }

static void add_cache(const char *p, const struct stat *s, void *a) {
    (void)a;
    add_all(p, s, &kinds[is_log(p) ? K_LOGS : K_CACHE]);
}

static bool is_part(const char *p, const struct stat *s) {
    return ext_in(p, "part crdownload tmp") && time(NULL) - s->st_mtime > 3600;
}

static void add_part(const char *p, const struct stat *s, void *a) {
    if (is_part(p, s)) add_all(p, s, a);
}

static bool is_old(const struct stat *s) { return s->st_uid == getuid() && time(NULL) - s->st_mtime > 86400; }

static void add_tmp(const char *p, const struct stat *s, void *a) {
    if (is_old(s)) add_all(p, s, a);
}

static const char *in_home(const char *n) { return sfmt("%s/%s", home_dir(), n); }

static void scan_fn(struct task *t) {
    for (int i = 0; i < LEN(kinds); i++) kinds[i].size = kinds[i].n = 0;
    visit(in_home(".local/share/Trash"), add_all, &kinds[K_TRASH], t);
    visit(in_home(".cache"), add_cache, NULL, t);
    visit(in_home("Downloads"), add_part, &kinds[K_PARTS], t);
    visit("/tmp", add_tmp, &kinds[K_TMP], t);
    visit("/var/log", add_all, &kinds[K_SYS], t);
}

static void scan_done(struct task *t) {
    (void)t;
    scan.state = 0;
    scanned = true;
}

static void look(void) {
    if (scan.state) return;
    scan = (struct task){ 0 };
    task_start(&scan, scan_fn, scan_done, NULL);
}

static void drop_file(const char *p, const struct stat *s, void *a) {
    int k = (int)(long)a;
    if (k == K_CACHE && is_log(p)) return;
    if (k == K_LOGS && !is_log(p)) return;
    if (k == K_PARTS && !is_part(p, s)) return;
    if (k == K_TMP && !is_old(s)) return;
    if (!unlink(p)) freed += room(s);
}

static void sys_logs(void) {
    char m[200];
    u64 was = kinds[K_SYS].size;
    if (vsys(m, sizeof(m), "cleanlogs", NULL)) say(m, true);
    else say(sfmt("%s are free again", size_str(freed += was)), false);
    look();
}

static void clean(void) {
    freed = 0;
    if (kinds[K_TRASH].on) {
        const char *t = in_home(".local/share/Trash");
        freed += kinds[K_TRASH].size;
        remove_tree(sfmt("%s/files", t));
        remove_tree(sfmt("%s/info", in_home(".local/share/Trash")));
        play_sound("trash");
    }
    if (kinds[K_CACHE].on) visit(in_home(".cache"), drop_file, (void *)(long)K_CACHE, NULL);
    if (kinds[K_LOGS].on) visit(in_home(".cache"), drop_file, (void *)(long)K_LOGS, NULL);
    if (kinds[K_PARTS].on) visit(in_home("Downloads"), drop_file, (void *)(long)K_PARTS, NULL);
    if (kinds[K_TMP].on) visit("/tmp", drop_file, (void *)(long)K_TMP, NULL);
    if (kinds[K_SYS].on) {
        admin_do("The messages of the system belong to all users.", sys_logs);
        return;
    }
    say(sfmt("%s are free again", size_str(freed)), false);
    look();
}

// ---- large files, and files that exist twice ----------------------------------------------------
struct big {
    char *path;
    u64 size;
    time_t at;
    u64 sum;
    bool pick;
};

static struct big big[150], *twin;
static int nbig, ntwin, ctwin;
static struct task seek_;
static int seek_what;
static bool sought[2];
static u64 *sizes;
static int nsizes, csizes;

static bool own_mess(const char *p) {
    return strstr(p, "/.local/share/Trash/") || strstr(p, "/.cache/");
}  // see "Clean up"

static void big_file(const char *p, const struct stat *s, void *a) {
    (void)a;
    if (own_mess(p)) return;
    u64 z = room(s);
    if (s->st_size < 1 << 20 || (nbig == LEN(big) && z <= big[nbig - 1].size)) return;
    int i = nbig < LEN(big) ? nbig++ : nbig - 1;
    if (i == LEN(big) - 1) free(big[i].path);
    while (i > 0 && big[i - 1].size < z) big[i] = big[i - 1], i--;
    big[i] = (struct big){ strdup(p), z, s->st_mtime, 0, false };
}

static void size_note(const char *p, const struct stat *s, void *a) {
    (void)a;
    if (s->st_size < 4096 || s->st_nlink > 1 || own_mess(p)) return;
    if (nsizes == csizes) sizes = realloc(sizes, (csizes = csizes * 2 + 1024) * sizeof(*sizes));
    sizes[nsizes++] = s->st_size;
}

static int by_num(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}

static void twin_note(const char *p, const struct stat *s, void *a) {
    (void)a;
    u64 z = s->st_size;
    if (s->st_size < 4096 || s->st_nlink > 1 || own_mess(p) || !nsizes ||
        !bsearch(&z, sizes, nsizes, sizeof(*sizes), by_num))
        return;
    if (ntwin == ctwin) twin = realloc(twin, (ctwin = ctwin * 2 + 256) * sizeof(*twin));
    twin[ntwin++] = (struct big){ strdup(p), z, s->st_mtime, 0, false };
}

static u64 sum_of(const char *p, struct task *t) {  // 64 bits of the whole contents
    int f = open(p, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    static u8 b[65536];
    u64 h = 0xcbf29ce484222325ull, h2 = 0x9E3779B97F4A7C15ull;
    ssize_t n;
    if (f < 0) return 0;
    while (!t->stop && (n = read(f, b, sizeof(b))) > 0)
        for (ssize_t i = 0; i < n; i += 8) {
            u64 v = 0;
            memcpy(&v, b + i, MIN(8, n - i));
            h = (h ^ v) * 0x100000001b3ull;
            h ^= h >> 29;
            h2 = (h2 + v) * 0xff51afd7ed558ccdull;
            h2 ^= h2 >> 33;
        }
    close(f);
    return (h ^ h2 << 1) | 1;
}

static int by_twin(const void *a, const void *b) {
    const struct big *x = a, *y = b;
    if (x->size != y->size) return x->size < y->size ? 1 : -1;
    if (x->sum != y->sum) return x->sum < y->sum ? -1 : 1;
    return x->at != y->at ? (x->at < y->at ? -1 : 1) : strcmp(x->path, y->path);
}

static void seek_fn(struct task *t) {
    if (!seek_what) {
        visit(home_dir(), big_file, NULL, t);
        return;
    }
    visit(home_dir(), size_note, NULL, t);
    if (nsizes) qsort(sizes, nsizes, sizeof(*sizes), by_num);
    int k = 0;
    for (int i = 0; i + 1 < nsizes; i++)
        if (sizes[i] == sizes[i + 1] && (!k || sizes[k - 1] != sizes[i])) sizes[k++] = sizes[i];
    nsizes = k;
    visit(home_dir(), twin_note, NULL, t);
    for (int i = 0; i < ntwin && !t->stop; i++) {
        twin[i].sum = sum_of(twin[i].path, t);
        t->progress = (float)i / ntwin;
        if (!(i & 31)) task_wake(t);
    }
    if (ntwin) qsort(twin, ntwin, sizeof(*twin), by_twin);
    k = 0;
    for (int i = 0; i < ntwin; i++) {
        bool same = twin[i].sum &&
            ((i && twin[i].size == twin[i - 1].size && twin[i].sum == twin[i - 1].sum) ||
                (i + 1 < ntwin && twin[i].size == twin[i + 1].size && twin[i].sum == twin[i + 1].sum));
        if (!same) {
            free(twin[i].path);
            twin[i].path = NULL;
        }
    }
    for (int i = 0; i < ntwin; i++)
        if (twin[i].path) twin[k++] = twin[i];
    ntwin = k;
}

static void seek_done(struct task *t) {
    (void)t;
    seek_.state = 0;
    sought[seek_what] = true;
}

static void seek_start(int what) {
    if (seek_.state) return;
    seek_what = what;
    if (!what) {
        for (int i = 0; i < nbig; i++) free(big[i].path);
        nbig = 0;
    } else {
        for (int i = 0; i < ntwin; i++) free(twin[i].path);
        ntwin = nsizes = 0;
    }
    seek_ = (struct task){ 0 };
    task_start(&seek_, seek_fn, seek_done, NULL);
}

// ---- folders ------------------------------------------------------------------------------------
static struct dirsize {
    char *name;
    u64 size;
    bool dir;
} *ds;

static int nds;
static char at[PATH_MAX], at_new[PATH_MAX];
static struct task sizer;

static int by_size(const void *a, const void *b) {
    const struct dirsize *x = a, *y = b;
    return x->size != y->size ? (x->size < y->size ? 1 : -1) : strcmp(x->name, y->name);
}

static struct dirsize *ds2;
static int nds2;

static void sizer_fn(struct task *t) {
    DIR *d = opendir(at_new);
    struct dirent *e;
    ds2 = NULL;
    nds2 = 0;
    while (d && !t->stop && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[PATH_MAX];
        struct stat s;
        if (snprintf(p, sizeof(p), "%s/%s", strcmp(at_new, "/") ? at_new : "", e->d_name) >= (int)sizeof(p) ||
            lstat(p, &s))
            continue;
        if (!strcmp(p, "/proc") || !strcmp(p, "/sys") || !strcmp(p, "/dev")) continue;
        struct kind k = { 0 };
        if (S_ISDIR(s.st_mode)) visit(p, add_all, &k, t);
        else k.size = room(&s);
        ds2 = realloc(ds2, (nds2 + 1) * sizeof(*ds2));
        ds2[nds2++] = (struct dirsize){ strdup(e->d_name), k.size, S_ISDIR(s.st_mode) };
        task_wake(t);
    }
    if (d) closedir(d);
    if (nds2) qsort(ds2, nds2, sizeof(*ds2), by_size);
}

static void sizer_done(struct task *t) {
    (void)t;
    for (int i = 0; i < nds; i++) free(ds[i].name);
    free(ds);
    ds = ds2;
    nds = nds2;
    snprintf(at, sizeof(at), "%s", at_new);
    sizer.state = 0;
}

static void enter(const char *p) {
    if (sizer.state) return;
    snprintf(at_new, sizeof(at_new), "%s", p);
    sizer = (struct task){ 0 };
    task_start(&sizer, sizer_fn, sizer_done, NULL);
}

// ---- the window ---------------------------------------------------------------------------------
static struct scroll sc[5];

static void ring_of(struct ui *u, struct rect r, float v, const char *big_, const char *small) {
    float x = r.x + r.w / 2, y = r.y + r.h / 2, k = MIN(r.w, r.h) / 2 - 8;
    ring(u->c, x, y, k, 11, T.dark ? 0x22FFFFFF : 0x18000000);
    p_begin(u->c);
    for (int i = 0; i <= 60; i++) {
        float a = -(float)M_PI / 2 + clampf(v, 0.005f, 1) * 2 * (float)M_PI * i / 60;
        if (!i) p_move(x + cosf(a) * k, y + sinf(a) * k);
        else p_line(x + cosf(a) * k, y + sinf(a) * k);
    }
    p_stroke(11, v > 0.9f ? T.bad : v > 0.75f ? T.warn : T.accent);
    text_in(u->c, R(r.x, y - 20, r.w, 28), A_CENTER, F_BOLD, 21, big_, T.text);
    text_in(u->c, R(r.x, y + 8, r.w, 18), A_CENTER, F_REG, T.fs - 1.5f, small, T.dim);
}

static void clean_page(struct ui *u, struct rect r) {
    struct statvfs v;
    double all = 0, fr = 0;
    if (!statvfs(home_dir(), &v)) all = (double)v.f_blocks * v.f_frsize, fr = (double)v.f_bavail * v.f_frsize;
    struct vx_sysstat s = { 0 };
    vx_sysstat(&s);
    struct rect t = cut_top(&r, 158);
    card(u, t);
    ring_of(u, R(t.x + 14, t.y + 8, 142, 142), all > 0 ? (all - fr) / all : 0,
        all > 0 ? sfmt("%.0f%%", 100 * (all - fr) / all) : "–", "of the disk");
    float used = s.mem_total ? (float)(s.mem_total - s.mem_free - s.mem_cached) / s.mem_total : 0;
    ring_of(u, R(t.x + 166, t.y + 8, 142, 142), used, sfmt("%.0f%%", used * 100), "of the memory");
    u64 sum = 0;
    for (int i = 0; i < LEN(kinds); i++)
        if (kinds[i].on) sum += kinds[i].size;
    struct rect a = R(t.x + 326, t.y + 26, t.w - 340, 110);
    text_in(u->c, cut_top(&a, 30), 0, F_BOLD, 20,
        scan.state ? "Looking…"
            : sum  ? sfmt("%s can go", size_str(sum))
                   : "Everything is clean",
        T.text);
    text_in(u->c, cut_top(&a, 22), 0, F_REG, T.fs, sfmt("%s are free on the disk", size_str(fr)), T.dim);
    cut_top(&a, 10);
    struct rect b = cut_top(&a, 36);
    if (button(u, cut_left(&b, 120), "g-broom|Clean", B_PRIMARY | (sum && !scan.state ? 0 : B_OFF))) clean();
    cut_left(&b, 8);
    if (button(u, cut_left(&b, 120), "refresh|Look again", scan.state ? B_OFF : 0)) look();
    cut_top(&r, 12);
    struct rect c = scroll_begin(u, r, &sc[P_CLEAN]);
    for (int i = 0; i < LEN(kinds); i++) {
        struct kind *k = &kinds[i];
        struct rect w = R(c.x, c.y + i * 60, c.w - 4, 54);
        card(u, w);
        icon(u->c, k->icon, R(w.x + 16, w.y + 17, 20, 20), T.accent);
        text_in(u->c, R(w.x + 50, w.y + 8, w.w - 220, 20), 0, F_MED, T.fs, k->name, T.text);
        text_in(u->c, R(w.x + 50, w.y + 28, w.w - 220, 18), 0, F_REG, T.fs - 1, k->about, T.dim);
        text_in(u->c, R(w.x + w.w - 170, w.y, 108, w.h), A_RIGHT, F_MED, T.fs, k->n ? size_str(k->size) : "nothing",
            k->n ? T.text : T.faint);
        int on = k->on;
        if (toggle(u, R(w.x + w.w - 54, w.y + 15, 44, 24), &on)) k->on = on;
    }
    scroll_end(u, r, &sc[P_CLEAN], LEN(kinds) * 60);
}

static void busy(struct ui *u, struct rect r, const char *t, struct task *k) {
    spinner(u, center(R(r.x, r.y, r.w, r.h - 60), 40, 40));
    text_in(u->c, R(r.x, r.y + r.h / 2 + 10, r.w, 24), A_CENTER, F_MED, T.fs + 1, t, T.dim);
    if (k->progress > 0) progress(u, center(R(r.x, r.y + r.h / 2 + 40, r.w, 10), 260, 6), k->progress);
    if (button(u, center(R(r.x, r.y + r.h / 2 + 60, r.w, 40), 90, 32), "Stop", 0)) k->stop = true;
    ui_wake(u, 0.1);
}

static void to_trash(struct big *l, int *n) {
    u64 f = 0;
    int bad = 0, m = 0;
    for (int i = 0; i < *n; i++) {
        if (l[i].pick && !trash_file(l[i].path)) {
            f += l[i].size;
            free(l[i].path);
            continue;
        }
        bad += l[i].pick;
        l[m++] = l[i];
    }
    *n = m;
    play_sound("trash");
    say(bad ? sfmt("%d files could not be moved.", bad)
            : sfmt("%s are in the trash now. Empty it to free the space.", size_str(f)),
        bad > 0);
    look();
}

static void files_page(struct ui *u, struct rect r, bool twins) {
    struct big *l = twins ? twin : big;
    int *n = twins ? &ntwin : &nbig, np = 0;
    if (!sought[twins] && !seek_.state) seek_start(twins);
    struct rect t = cut_top(&r, 40);
    text_in(u->c, R(t.x, t.y, t.w - 340, 32), 0, F_REG, T.fs,
        twins ? "Files with the same contents" : "The largest files in your folders", T.dim);
    u64 sum = 0;
    for (int i = 0; i < *n; i++)
        if (l[i].pick) np++, sum += l[i].size;
    bool run = seek_.state && seek_what == twins;
    if (button(u, cut_right(&t, 180), np ? sfmt("trash|Move %s", size_str(sum)) : "trash|Move to the trash",
            np && !run ? B_DANGER : B_OFF)) {
        to_trash(l, n);
        return;
    }
    cut_right(&t, 8);
    if (icon_button(u, cut_right(&t, 34), "refresh", "Look again", run ? B_OFF : 0)) sought[twins] = false;
    if (twins && *n && !run && button(u, cut_right(&t, 100), "Pick copies", B_GHOST))
        for (int i = 0; i < *n; i++) l[i].pick = i && l[i].size == l[i - 1].size && l[i].sum == l[i - 1].sum;
    if (run) {
        busy(u, r, twins ? "Comparing files…" : "Looking for large files…", &seek_);
        return;
    }
    if (!*n) {
        empty_state(u, r, "check-circle", twins ? "No file exists twice" : "No large files",
            twins ? "Files below 4 KB are not looked at." : "Nothing is larger than 1 MB.");
        return;
    }
    struct rect c = scroll_begin(u, r, &sc[page]);
    float y = 0;
    int hl = strlen(home_dir());
    for (int i = 0; i < *n; i++) {
        bool head = twins && (!i || l[i].size != l[i - 1].size || l[i].sum != l[i - 1].sum);
        if (head) y += i ? 12 : 0;
        struct rect w = R(c.x, c.y + y, c.w - 12, 46);
        y += 48;
        if (w.y > r.y + r.h || w.y + w.h < r.y) continue;
        NOTE("row\t%s", base_name(l[i].path));
        int h = list_row(u, w, (void *)(long)(3000 + i), l[i].pick);
        int on = l[i].pick;
        if (checkbox(u, R(w.x + 10, w.y + 12, 22, 22), "", &on)) l[i].pick = on;
        else if (h & H_CLICK && u->mx > w.x + 36 && u->mx < w.x + w.w - 40) l[i].pick = !l[i].pick;
        file_icon(u->c, l[i].path, false, R(w.x + 40, w.y + 8, 30, 30));
        text_in(u->c, R(w.x + 80, w.y + 5, w.w - 270, 20), 0, F_MED, T.fs, base_name(l[i].path), T.text);
        text_in(u->c, R(w.x + 80, w.y + 24, w.w - 270, 18), 0, F_REG, T.fs - 1.5f, sfmt("~%s", l[i].path + hl), T.dim);
        text_in(u->c, R(w.x + w.w - 180, w.y + 5, 134, 20), A_RIGHT, F_MED, T.fs, size_str(l[i].size), T.text);
        text_in(u->c, R(w.x + w.w - 180, w.y + 24, 134, 18), A_RIGHT, F_REG, T.fs - 1.5f, when_str(l[i].at), T.dim);
        if (icon_button(u, R(w.x + w.w - 38, w.y + 8, 30, 30), "folder", "Show in Files", 0)) {
            char d[PATH_MAX];
            snprintf(d, sizeof(d), "%.*s", (int)(strrchr(l[i].path, '/') - l[i].path), l[i].path);
            launch(sfmt("files %s", shell_quote(d)));
        }
    }
    scroll_end(u, r, &sc[page], y + 6);
}

static void folders_page(struct ui *u, struct rect r) {
    if (!*at && !sizer.state) enter(home_dir());
    struct rect t = cut_top(&r, 40);
    bool top = !strcmp(at, "/");
    if (icon_button(u, cut_left(&t, 34), "arrow-up", "One folder up", *at && !top && !sizer.state ? 0 : B_OFF)) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s", at);
        char *s = strrchr(p, '/');
        if (s == p) s++;
        *s = 0;
        enter(p);
    }
    cut_left(&t, 6);
    if (icon_button(u, cut_left(&t, 34), "home", "Your folder", sizer.state ? B_OFF : 0)) enter(home_dir());
    cut_left(&t, 6);
    if (icon_button(u, cut_left(&t, 34), "disk", "The whole disk", sizer.state ? B_OFF : 0)) enter("/");
    cut_left(&t, 12);
    u64 sum = 0;
    for (int i = 0; i < nds; i++) sum += ds[i].size;
    text_in(u->c, R(t.x, t.y, t.w, 32), 0, F_MED, T.fs,
        sizer.state ? sfmt("Measuring %s…", at_new) : sfmt("%s   %s", at, size_str(sum)), T.text);
    if (sizer.state) {
        busy(u, r, "Adding up…", &sizer);
        return;
    }
    if (!nds) {
        empty_state(u, r, "folder-open", "This folder is empty", "");
        return;
    }
    struct rect c = scroll_begin(u, r, &sc[P_FOLDERS]);
    for (int i = 0; i < nds; i++) {
        struct rect w = R(c.x, c.y + i * 40, c.w - 12, 38);
        if (w.y > r.y + r.h || w.y + w.h < r.y) continue;
        NOTE("row\t%s", ds[i].name);
        int h = list_row(u, w, (void *)(long)(9000 + i), false);
        struct rect b = R(w.x + w.w * 0.45f, w.y + 15, w.w * 0.55f - 110, 8);
        file_icon(u->c, ds[i].name, ds[i].dir, R(w.x + 8, w.y + 6, 26, 26));
        text_in(u->c, R(w.x + 44, w.y, w.w * 0.45f - 54, w.h), 0, F_MED, T.fs, ds[i].name, T.text);
        round_fill(u->c, b, 4, T.hover);
        float k = nds && ds[0].size ? (float)ds[i].size / ds[0].size : 0;
        if (k * b.w >= 2)
            round_fill(u->c, R(b.x, b.y, b.w * k, b.h), 4, ds[i].dir ? T.accent : mix(T.accent, T.dim, 0.5f));
        text_in(u->c, R(w.x, w.y, w.w - 10, w.h), A_RIGHT, F_REG, T.fs, size_str(ds[i].size), T.dim);
        if (h & H_CLICK) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", top ? "" : at, ds[i].name);
            if (ds[i].dir) enter(p);
            else launch(sfmt("files %s", shell_quote(at)));
        }
    }
    scroll_end(u, r, &sc[P_FOLDERS], nds * 40 + 6);
}

static int by_rss(const void *a, const void *b) {
    const struct vx_procinfo *x = a, *y = b;
    return x->rss != y->rss ? (x->rss < y->rss ? 1 : -1) : x->pid - y->pid;
}

static void memory_page(struct ui *u, struct rect r) {
    struct vx_sysstat s = { 0 };
    static struct vx_procinfo p[256];
    vx_sysstat(&s);
    int n = MAX(vx_proclist(p, LEN(p)), 0), asked = -1;
    if (n) qsort(p, n, sizeof(*p), by_rss);
    struct rect t = cut_top(&r, 124);
    card(u, t);
    t = inset2(t, 18, 14);
    u64 used = s.mem_total - s.mem_free - s.mem_cached;
    text_in(
        u->c, cut_top(&t, 26), 0, F_BOLD, 17, sfmt("%s of %s in use", size_str(used), size_str(s.mem_total)), T.text);
    cut_top(&t, 6);
    struct rect b = cut_top(&t, 14);
    round_fill(u->c, b, 7, T.hover);
    float k1 = s.mem_total ? (float)used / s.mem_total : 0,
          k2 = s.mem_total ? (float)(used + s.mem_cached) / s.mem_total : 0;
    if (k2 > 0) round_fill(u->c, R(b.x, b.y, MAX(14, b.w * k2), 14), 7, alpha(T.accent, 0.4f));
    if (k1 > 0) round_fill(u->c, R(b.x, b.y, MAX(14, b.w * k1), 14), 7, T.accent);
    cut_top(&t, 8);
    struct rect l = cut_top(&t, 34), q = cut_right(&l, 176);
    text_in(u->c, l, 0, F_REG, T.fs - 0.5f,
        sfmt("%s keep files at hand, programs get them when they need them", size_str(s.mem_cached)), T.dim);
    if (button(u, q, "refresh|Forget the files", 0)) {
        char m[200];
        u64 was = s.mem_free;
        if (vsys(m, sizeof(m), "freecache", NULL)) say(m, true);
        else {
            vx_sysstat(&s);
            say(sfmt("%s more are free now", size_str(s.mem_free > was ? s.mem_free - was : 0)), false);
        }
    }
    cut_top(&r, 10);
    text_in(u->c, cut_top(&r, 26), 0, F_BOLD, T.fs, "Your programs", T.dim);
    struct rect c = scroll_begin(u, r, &sc[P_MEMORY]);
    int at_ = 0;
    for (int i = 0; i < n; i++) {
        if (p[i].uid != getuid() || !p[i].rss) continue;
        struct rect w = R(c.x, c.y + at_++ * 42, c.w - 12, 40);
        if (w.y > r.y + r.h || w.y + w.h < r.y) continue;
        const struct app *a = app_find(p[i].name);
        NOTE("row\t%s", p[i].name);
        list_row(u, w, (void *)(long)(20000 + p[i].pid), false);
        app_icon(u->c, p[i].name, R(w.x + 8, w.y + 6, 28, 28));
        text_in(u->c, R(w.x + 46, w.y, w.w - 260, w.h), 0, F_MED, T.fs, a ? a->name : p[i].name, T.text);
        text_in(u->c, R(w.x, w.y, w.w - 100, w.h), A_RIGHT, F_REG, T.fs, size_str(p[i].rss), T.dim);
        bool own = p[i].pid == getpid() || !strcmp(p[i].name, "aura") || !strcmp(p[i].name, "vsh");
        if (!own && button(u, R(w.x + w.w - 86, w.y + 5, 78, 30), "Close", B_SMALL)) asked = i;
    }
    scroll_end(u, r, &sc[P_MEMORY], at_ * 42 + 6);
    static int kill_;
    static char kname[32];
    if (asked >= 0) {
        kill_ = p[asked].pid;
        snprintf(kname, sizeof(kname), "%s", p[asked].name);
    }
    if (kill_) {
        const struct app *a = app_find(kname);
        int q = confirm(u, sfmt("Close %s?", a ? a->name : kname), "What is not saved in it is lost.", "Close it",
            "Cancel", B_DANGER);
        if (q == 1) kill(kill_, SIGTERM);
        if (q) kill_ = 0;
    }
    ui_wake(u, 2);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect r = header(u, "Vectra Cleaner", NULL), s = cut_left(&r, 170);
    fill(u->c, s, T.side);
    s = inset2(s, 10, 12);
    static const char *const N[] = { "g-broom|Clean up", "chart-bar|Large files", "copy|Duplicates", "folder|Folders",
        "memory|Memory" };
    for (int i = 0; i < LEN(N); i++) {
        if (button(u, cut_top(&s, 36), N[i], B_LEFT | (page == i ? B_ON : B_GHOST))) page = i;
        cut_top(&s, 4);
    }
    r = inset2(r, 20, 16);
    if (page == P_CLEAN) clean_page(u, r);
    else if (page == P_FOLDERS) folders_page(u, r);
    else if (page == P_MEMORY) memory_page(u, r);
    else files_page(u, r, page == P_TWINS);
    if (scan.state) ui_wake(u, 0.15);
    admin_frame(u);
    say_frame(u);
}

int app_cleaner(int c, char **v) {
    static const char *const W[] = { "clean", "big", "twins", "folders", "memory" };
    prefs_load();
    for (int i = 0; c > 1 && i < LEN(W); i++)
        if (!strcmp(v[1], W[i])) page = i;
    look();
    win = win_open("Vectra Cleaner", "cleaner", 820, 560, 0, frame, NULL);
    int r = app_run();
    scan.stop = seek_.stop = sizer.stop = true;
    return r;
}
