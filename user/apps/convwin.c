// SPDX-License-Identifier: GPL-3.0-or-later
// The window of Vectra Converter: a list of files, what they shall become, and one worker program after the other
// (converter --talk, see converter.c).
#include "convert.h"

#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>

extern char **environ;
int app_converter_window(int argc, char **argv);

enum { WAIT, RUN, GOOD, FAILED };
struct item {
    char *path, *what, *made, *notes, *err;
    char pw[128];
    int group, state;
    double size;
    float part;
};

static struct {
    struct item *it;
    int n, kind, dpi, quality, paper, design, where;  // where: 1 in the folder below
    int join, alone, notes, exact;
    char folder[PATH_MAX], pages[40];
    struct scroll sc, side;
    pid_t pid;
    int fd, now, all, begun;  // the item at work, how many of them this time, and which one it is
    bool one, stop;
    char buf[8192], ask[128];
    int nbuf, pw_for;
    struct picker pick, dir;
} C;

static const int DPI[] = { 96, 150, 200, 300 };

// ---- the list -----------------------------------------------------------------------------------
static void remember(void) {
    char *s = sfmt("kind %s\ndpi %d\nquality %d\npaper %d\nwhere %d\nfolder %s\n", CKIND[C.kind].ext, C.dpi, C.quality,
        C.paper, C.where, C.folder);
    write_file(config_path("converter"), s, strlen(s));
}

static void recall(void) {
    C.kind = CK_PDF, C.dpi = 1, C.quality = 88, C.pw_for = -1, C.fd = -1;
    char *s = read_file(config_path("converter"), NULL);
    for (char *l = s; l && *l;) {
        char *e = strchrnul(l, '\n'), *v = memchr(l, ' ', e - l);
        bool more = *e;
        *e = 0;
        if (v) {
            *v++ = 0;
            if (!strcmp(l, "kind") && ck_of(v) >= 0) C.kind = ck_of(v);
            else if (!strcmp(l, "dpi")) C.dpi = CLAMP(atoi(v), 0, LEN(DPI) - 1);
            else if (!strcmp(l, "quality")) C.quality = CLAMP(atoi(v), 10, 100);
            else if (!strcmp(l, "paper")) C.paper = CLAMP(atoi(v), 0, 2);
            else if (!strcmp(l, "where")) C.where = atoi(v) == 1;
            else if (!strcmp(l, "folder")) snprintf(C.folder, sizeof(C.folder), "%s", v);
        }
        l = e + more;
    }
    free(s);
    if (!*C.folder || access(C.folder, W_OK)) C.where = 0;
}

static void item_free(struct item *i) { free(i->path), free(i->what), free(i->made), free(i->notes), free(i->err); }

static bool add(const char *path, bool loud) {
    char full[PATH_MAX];
    struct stat st;
    if (!realpath(path, full) || stat(full, &st)) {
        if (loud) say(sfmt("“%s” cannot be opened.", base_name(path)), true);
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(full);
        int k = 0;
        for (struct dirent *e; d && (e = readdir(d)) && k < 500;)
            if (e->d_name[0] != '.' && e->d_type != DT_DIR) k += add(sfmt("%s/%s", full, e->d_name), false);
        if (d) closedir(d);
        if (!k && loud) say("There is nothing in this folder that can be converted.", true);
        return k;
    }
    for (int i = 0; i < C.n; i++)
        if (!strcmp(C.it[i].path, full)) return false;
    int g = cv_group(full);
    if (!g) {
        if (loud) say(sfmt("“%s” is no document or picture that can be read here.", base_name(path)), true);
        return false;
    }
    C.it = realloc(C.it, (C.n + 1) * sizeof(*C.it));
    C.it[C.n++] = (struct item){ .path = strdup(full), .what = strdup(cv_what(full)), .group = g, .size = st.st_size };
    return true;
}

static int todo(void) {
    int k = 0;
    for (int i = 0; i < C.n; i++) k += C.it[i].state != GOOD && cv_can(C.it[i].group, C.kind);
    return k;
}

static bool any(int group) {
    for (int i = 0; i < C.n; i++)
        if (C.it[i].group == group) return true;
    return false;
}

static void renew(void) {  // something else is wanted: everything can be made once more
    if (C.pid) return;
    for (int i = 0; i < C.n; i++) {
        struct item *t = &C.it[i];
        if (t->state == WAIT) continue;
        free(t->made), free(t->notes), free(t->err);
        t->made = t->notes = t->err = NULL;
        t->state = WAIT;
    }
}

// ---- the worker ---------------------------------------------------------------------------------
static void next(void);

static void grow(char **s, const char *line) {
    char *o = *s ? strdup(sfmt("%s\n%.900s", *s, line)) : strdup(line);
    free(*s);
    *s = o;
}

static void heard(char *l) {
    struct item *t = &C.it[C.now];
    if (l[0] == 'P') t->part = atoi(l + 1) / 1000.f;
    else if (l[0] == 'N') grow(&t->notes, l + 2);
    else if (l[0] == 'F') grow(&t->made, l + 2);
    else if (l[0] == 'E') free(t->err), t->err = strdup(l + 2);
    if (C.one)
        for (int i = 0; i < C.n; i++)
            if (C.it[i].state == RUN) C.it[i].part = t->part;
}

static void leftovers(const char *dir, pid_t pid) {  // what a stopped worker had begun
    char end[40], p[PATH_MAX];
    snprintf(end, sizeof(end), ".%d.part", pid);
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        size_t n = strlen(e->d_name), k = strlen(end);
        if (n > k && !strcmp(e->d_name + n - k, end) &&
            snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) < (int)sizeof(p))
            unlink(p);
    }
    if (d) closedir(d);
}

static const char *home_of(const struct item *t) {  // the folder where its result goes
    static char d[PATH_MAX];
    if (C.where && *C.folder) return C.folder;
    snprintf(d, sizeof(d), "%s", t->path);
    char *s = strrchr(d, '/');
    if (s) s[s == d] = 0;
    if (access(d, W_OK)) {  // a medium that cannot be written
        const char *h = getenv("HOME");
        snprintf(d, sizeof(d), "%s/Documents", h ? h : "/tmp");
        mkdir(d, 0755);
    }
    return d;
}

static void from_worker(int fd, void *data) {
    (void)data;
    int k = read(fd, C.buf + C.nbuf, sizeof(C.buf) - 1 - C.nbuf);
    if (k > 0) {
        C.nbuf += k;
        C.buf[C.nbuf] = 0;
        char *l = C.buf, *e;
        while ((e = strchr(l, '\n'))) {
            *e = 0;
            heard(l);
            l = e + 1;
        }
        C.nbuf -= l - C.buf;
        memmove(C.buf, l, C.nbuf + 1);
        if (C.nbuf > (int)sizeof(C.buf) - 2) C.nbuf = 0;
        all_dirty();
        return;
    }
    if (k < 0 && (errno == EAGAIN || errno == EINTR)) return;
    int st = 0;
    app_watch(fd, NULL, NULL);
    close(fd);
    C.fd = -1;
    waitpid(C.pid, &st, 0);
    struct item *t = &C.it[C.now];
    if (C.stop) leftovers(home_of(t), C.pid);
    C.pid = 0;
    bool ok = WIFEXITED(st) && !WEXITSTATUS(st);
    if (!ok && !t->err)
        t->err = strdup(C.stop                               ? "Stopped"
                : WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL ? "There was not enough memory for this file."
                                                             : "This file could not be converted.");
    for (int i = 0; i < C.n; i++)
        if (C.it[i].state == RUN) {
            C.it[i].state = C.stop ? WAIT : ok ? GOOD : FAILED;
            C.it[i].part = 0;
            if (C.stop) free(C.it[i].err), C.it[i].err = NULL;
        }
    if (C.stop) C.stop = false;
    else if (!C.one) next();
    all_dirty();
}

static void work(int at, bool all) {  // one file, or all of them into one
    char *a[640], out[PATH_MAX + 2], num[3][16];
    int n = 0, p[2];
    a[n++] = "converter", a[n++] = "--talk", a[n++] = "--to", a[n++] = (char *)CKIND[C.kind].ext;
    if (all) a[n++] = "--join";
    if (C.alone && CKIND[C.kind].group == CG_TABLE) a[n++] = "--tables";
    if (C.notes) a[n++] = "--notes";
    if (C.exact) a[n++] = "--exact";
    snprintf(num[0], 16, "%d", DPI[C.dpi]), snprintf(num[1], 16, "%d", C.quality), snprintf(num[2], 16, "%d", C.design);
    a[n++] = "--dpi", a[n++] = num[0], a[n++] = "--quality", a[n++] = num[1], a[n++] = "--design", a[n++] = num[2];
    a[n++] = "--paper", a[n++] = C.paper == 1 ? "picture" : C.paper == 2 ? "letter" : "a4";
    if (*C.pages && strpbrk(C.pages, "123456789") && C.it[at].group == CG_PDF) a[n++] = "--pages", a[n++] = C.pages;
    if (*C.it[at].pw) a[n++] = "--password", a[n++] = C.it[at].pw;
    const char *d = home_of(&C.it[at]);
    if (all) {
        char name[300];
        snprintf(name, sizeof(name) - 10, "%s", base_name(C.it[at].path));
        char *dot = strrchr(name, '.');
        if (dot && dot > name) *dot = 0;
        snprintf(name + strlen(name), 10, ".%s", CKIND[C.kind].ext);
        snprintf(out, sizeof(out), "%s", free_name(d, name));
    } else snprintf(out, sizeof(out), "%s/", d);
    a[n++] = "--out", a[n++] = out, a[n++] = "--";
    for (int i = 0; i < C.n; i++) {
        struct item *t = &C.it[i];
        if (all ? !cv_can(t->group, C.kind) || n > 630 : i != at) continue;
        free(t->made), free(t->notes), free(t->err);
        t->made = t->notes = t->err = NULL;
        t->state = RUN, t->part = 0;
        a[n++] = t->path;
    }
    a[n] = NULL;
    C.now = at, C.one = all, C.stop = false, C.nbuf = 0;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (pipe2(p, O_CLOEXEC)) return;
    posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    int e = posix_spawn(&C.pid, "/proc/self/exe", &fa, NULL, a, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(p[1]);
    if (e) {
        close(p[0]);
        C.pid = 0;
        for (int i = 0; i < C.n; i++)
            if (C.it[i].state == RUN) C.it[i].state = FAILED, free(C.it[i].err), C.it[i].err = strdup(strerror(e));
        return;
    }
    C.fd = p[0];
    fcntl(C.fd, F_SETFL, O_NONBLOCK);
    app_watch(C.fd, from_worker, NULL);
}

static void next(void) {
    for (int i = 0; i < C.n; i++)
        if (C.it[i].state == WAIT && cv_can(C.it[i].group, C.kind)) {
            C.begun++;
            return work(i, false);
        }
    int good = 0, bad = 0;
    for (int i = 0; i < C.n; i++) good += C.it[i].state == GOOD, bad += C.it[i].state == FAILED;
    if (C.all > 3)
        notify("Vectra Converter",
            bad ? sfmt("%d files are ready, %d could not be converted.", good, bad) : sfmt("%d files are ready.", good),
            "converter");
}

static void begin(void) {
    for (int i = 0; i < C.n; i++)
        if (C.it[i].state == FAILED) C.it[i].state = WAIT, free(C.it[i].err), C.it[i].err = NULL;
    C.all = todo(), C.begun = 0;
    if (!C.all) return;
    remember();
    if (C.join && C.all > 1) {
        for (int i = 0; i < C.n; i++)
            if (cv_can(C.it[i].group, C.kind)) return work(i, true);
    }
    next();
}

static void halt(void) {
    if (C.pid) C.stop = true, kill(C.pid, SIGKILL);
}

// ---- the window ---------------------------------------------------------------------------------
static bool can_join(void) {  // see cv_run()
    int k = 0;
    bool pics = true, same = true;
    int g = -1;
    for (int i = 0; i < C.n; i++) {
        if (!cv_can(C.it[i].group, C.kind)) continue;
        k++;
        pics = pics && C.it[i].group == CG_PICTURE;
        if (g < 0) g = C.it[i].group;
        same = same && g == C.it[i].group;
    }
    int to = CKIND[C.kind].group;
    if (k < 2 || to == CG_PICTURE) return false;
    if (C.kind == CK_PDF) return true;
    return pics ? to == CG_TEXT || to == CG_SLIDES : (same && g == to) || to == CG_TEXT;
}

static void row(struct ui *u, struct rect r, int i, int *drop) {
    struct item *t = &C.it[i];
    struct rect full = r;
    NOTE("row\t%s", base_name(t->path));
    ui_hit(u, ui_id(u, "row", i, 0), r);
    round_fill(u->c, r, T.rad_s, t->state == RUN ? T.sel : T.card);
    r = inset2(r, 10, 7);
    file_icon(u->c, t->path, false, cut_left(&r, 34));
    cut_left(&r, 10);
    bool lost = !cv_can(t->group, C.kind) && t->state != GOOD;
    if (t->state == GOOD && t->made) {
        char *first = strndup(t->made, strcspn(t->made, "\n"));
        struct rect b = cut_right(&r, 34);
        if (icon_button(u, R(b.x, b.y + b.h / 2 - 15, 30, 30), "folder", "Show in its folder", 0)) {
            char d[PATH_MAX];
            snprintf(d, sizeof(d), "%s", first);
            char *s = strrchr(d, '/');
            if (s) s[s == d] = 0;
            launch(sfmt("files %s", shell_quote(d)));
        }
        b = cut_right(&r, 78);
        if (button(u, R(b.x, b.y + b.h / 2 - 14, 70, 28), "Open", B_SMALL)) open_file(first);
        free(first);
    } else if (t->state == FAILED) {
        struct rect b = cut_right(&r, 34);
        if (icon_button(u, R(b.x, b.y + b.h / 2 - 15, 30, 30), "close", "Take it off the list", 0)) *drop = i;
        if (t->err && strcasestr(t->err, "password")) {
            b = cut_right(&r, 100);
            if (button(u, R(b.x, b.y + b.h / 2 - 14, 92, 28), "Password…", B_SMALL))
                C.pw_for = i, C.ask[0] = 0, u->again = true;
        }
    } else if (t->state == WAIT && !C.pid) {
        struct rect b = cut_right(&r, 34);
        if (icon_button(u, R(b.x, b.y + b.h / 2 - 15, 30, 30), "close", "Take it off the list", 0)) *drop = i;
    }
    text_in(u->c, R(r.x, r.y, r.w, 19), A_LEFT, F_MED, T.fs, base_name(t->path), lost ? T.dim : T.text);
    struct rect l = R(r.x, r.y + 20, r.w, 17);
    if (t->state == RUN) progress(u, R(l.x, l.y + 6, l.w - 8, 6), t->part > 0 ? t->part : -1);
    else if (t->state == FAILED)
        text_in(u->c, l, A_LEFT, F_REG, T.fs - 1.5f, t->err ? t->err : "This did not work.", T.bad);
    else if (t->state == GOOD) {
        int k = 0;
        for (const char *p = t->made; p && *p; p++) k += *p == '\n';
        icon(u->c, "check-circle", cut_left(&l, 14), T.good);
        cut_left(&l, 6);
        const char *first =
            t->made ? base_name(sfmt("%.*s", (int)strcspn(t->made, "\n"), t->made)) : "part of the file above";
        text_in(u->c, l, A_LEFT, F_REG, T.fs - 1.5f,
            sfmt("%s%s%s%s", first, k ? sfmt(" and %d more", k) : "", t->notes ? " · " : "", t->notes ? t->notes : ""),
            T.dim);
        if (t->notes && inside(full, u->mx, u->my)) tooltip(u, full, t->notes);
    } else
        text_in(u->c, l, A_LEFT, F_REG, T.fs - 1.5f,
            lost ? sfmt("%s – cannot become %s", t->what, CKIND[C.kind].name)
                 : sfmt("%s, %s", t->what, size_str(t->size)),
            lost ? T.warn : T.dim);
}

static void kinds(struct ui *u, struct rect *r) {
    static const struct {
        const char *name;
        int k[8];
    } G[] = { { "Text", { CK_DOCX, CK_ODT, CK_RTF, CK_EPUB, CK_HTML, CK_MD, CK_TXT, -1 } },
        { "Tables", { CK_XLSX, CK_ODS, CK_CSV, CK_TSV, -1 } }, { "Slides", { CK_PPTX, CK_ODP, -1 } },
        { "Pages and pictures", { CK_PDF, CK_PNG, CK_JPG, CK_WEBP, CK_TIFF, CK_GIF, CK_BMP, -1 } } };
    for (int g = 0; g < LEN(G); g++) {
        caption(u, cut_top(r, 18), G[g].name, A_LEFT);
        float w = (r->w - 3 * 6) / 4;
        int k = 0;
        for (; G[g].k[k] >= 0; k++) {
            int c = G[g].k[k];
            struct rect b = R(r->x + k % 4 * (w + 6), r->y + k / 4 * 32, w, 27);
            char up[8];
            snprintf(up, sizeof(up), "%s", CKIND[c].ext);
            for (char *p = up; *p; p++) *p = toupper((u8)*p);
            if (button(u, b, up, B_SMALL | (c == C.kind ? B_PRIMARY : 0) | (C.pid ? B_OFF : 0)) && c != C.kind)
                C.kind = c, renew(), u->again = true;
            if (inside(b, u->mx, u->my)) tooltip(u, b, CKIND[c].name);
        }
        cut_top(r, (k + 3) / 4 * 32 + 8);
    }
}

static bool tick(struct ui *u, struct rect *r, const char *label, int *v) {
    struct rect b = cut_top(r, 28);
    return checkbox(u, b, label, v);
}

static void side(struct ui *u, struct rect r) {
    struct rect full = r, foot = cut_bottom(&r, 58);
    float high = 640;
    struct rect in = scroll_begin(u, r, &C.side), q = inset2(R(in.x, in.y, in.w, high), 16, 12);
    float top = q.y;
    kinds(u, &q);
    struct rect s = cut_top(&q, 20);
    text_in(u->c, s, A_LEFT, F_MED, T.fs, CKIND[C.kind].name, T.text);
    cut_top(&q, 6);
    int to = CKIND[C.kind].group;
    bool set = false;
    if (any(CG_PDF)) {
        s = cut_top(&q, 32);
        text_in(u->c, cut_left(&s, 92), A_LEFT, F_REG, T.fs, "PDF pages", T.text);
        if (textbox(u, inset2(s, 0, 2), C.pages, sizeof(C.pages), "All, or 2-5", 0) & 1) set = true;
        if (to == CG_SLIDES || C.kind == CK_DOCX || C.kind == CK_ODT || C.kind == CK_HTML)
            set |= tick(u, &q, "Keep the exact look of PDF pages", &C.exact);
    }
    if (to == CG_TABLE && (any(CG_TEXT) || any(CG_PDF) || any(CG_SLIDES)))
        set |= tick(u, &q, "Only the tables, without the text", &C.alone);
    if (any(CG_SLIDES) && to != CG_SLIDES && to != CG_PICTURE) set |= tick(u, &q, "Notes of the slides too", &C.notes);
    if (to == CG_PICTURE) {
        s = cut_top(&q, 34);
        text_in(u->c, cut_left(&s, 92), A_LEFT, F_REG, T.fs, "Sharpness", T.text);
        set |= dropdown(u, inset2(s, 0, 2), "Screen, 96 dpi|Good, 150 dpi|Fine, 200 dpi|Print, 300 dpi", &C.dpi);
    }
    if (C.kind == CK_JPG || C.kind == CK_WEBP) {
        float v = C.quality;
        s = cut_top(&q, 32);
        text_in(u->c, cut_left(&s, 92), A_LEFT, F_REG, T.fs, "Quality", T.text);
        text_in(u->c, cut_right(&s, 34), A_RIGHT, F_REG, T.fs, sfmt("%d", C.quality), T.dim);
        if (slider(u, inset2(s, 0, 6), &v, 10, 100)) C.quality = lroundf(v), set = true;
    }
    if (any(CG_PICTURE) && (C.kind == CK_PDF || to == CG_TEXT)) {
        s = cut_top(&q, 34);
        text_in(u->c, cut_left(&s, 92), A_LEFT, F_REG, T.fs, "Paper", T.text);
        set |= dropdown(u, inset2(s, 0, 2), "A4|As large as the picture|US Letter", &C.paper);
    }
    if (to == CG_SLIDES && (any(CG_TEXT) || any(CG_TABLE) || any(CG_PICTURE))) {
        static char names[600];
        if (!*names)
            for (int i = 0; i < ndesigns(); i++) {
                struct design *z = design_new(i, 960, 540);
                snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", i ? "|" : "", z->name);
                design_free(z);
            }
        s = cut_top(&q, 34);
        text_in(u->c, cut_left(&s, 92), A_LEFT, F_REG, T.fs, "Design", T.text);
        set |= dropdown(u, inset2(s, 0, 2), names, &C.design);
    }
    if (can_join()) set |= tick(u, &q, "All files become one", &C.join);
    else C.join = 0;
    cut_top(&q, 6);
    caption(u, cut_top(&q, 18), "Save", A_LEFT);
    int w = C.where;
    if (radio(u, cut_top(&q, 26), "Next to the original file", &w, 0) && C.where) C.where = 0, set = true;
    s = cut_top(&q, 26);
    if (radio(u, s, C.where ? sfmt("In “%s”", base_name(C.folder)) : "In a folder…", &w, 1) && !C.pid) {
        C.dir = (struct picker){ .open = true, .dirs = true, .title = "Save in this folder" };
        if (*C.folder) snprintf(C.dir.dir, sizeof(C.dir.dir), "%s", C.folder);
        u->again = true;
    }
    if (set) renew(), u->again = true;
    scroll_end(u, r, &C.side, q.y - top + 24);
    fill(u->c, R(full.x, foot.y, full.w, 1), T.line);
    foot = inset2(foot, 16, 11);
    int k = todo();
    if (C.pid) {
        if (button(u, foot, C.all > 1 && !C.one ? sfmt("stop|Stop (%d of %d)", C.begun, C.all) : "stop|Stop", 0))
            halt();
    } else if (button(u, foot, k > 1 ? sfmt("refresh|Convert %d files", k) : "refresh|Convert",
                   B_PRIMARY | (k ? 0 : B_OFF)) &&
        k)
        begin();
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 42, &b);
    text_in(u->c, inset2(b, 8, 0), A_LEFT, F_BOLD, T.fs, "Vectra Converter", u->state & 1 ? T.text : T.dim);
    if (C.n && !C.pid) {
        if (button(u, inset2(cut_right(&b, 112), 4, 6), "plus|Add files", 0))
            C.pick = (struct picker){ .open = true, .title = "Convert these files" };
        if (button(u, inset2(cut_right(&b, 84), 4, 6), "Clear", B_GHOST)) {
            for (int i = 0; i < C.n; i++) item_free(&C.it[i]);
            C.n = 0;
            u->again = true;
        }
    }
    struct rect s = cut_right(&r, MIN(300, r.w * .45f));
    fill(u->c, s, T.side);
    fill(u->c, R(s.x, s.y, 1, s.h), T.line);
    int drop = -1;
    if (!C.n) {
        struct rect d = inset(r, 24);
        round_line(u->c, d, T.rad, 1.5f, T.line);
        struct rect m = R(d.x, d.y + d.h / 2 - 120, d.w, 150);
        empty_state(u, m, "refresh", "Drop files here",
            "Documents, tables, slides, PDF files, e-books, web pages and pictures. Then choose what they shall become.");
        if (button(u, R(d.x + d.w / 2 - 75, m.y + m.h + 20, 150, 34), "plus|Choose files", B_PRIMARY))
            C.pick = (struct picker){ .open = true, .title = "Convert these files" };
    } else {
        struct rect a = r, in = scroll_begin(u, a, &C.sc);
        for (int i = 0; i < C.n; i++) {
            struct rect q = R(in.x + 14, in.y + 12 + i * 58, in.w - 28, 52);
            if (q.y > a.y + a.h || q.y + q.h < a.y) continue;
            row(u, q, i, &drop);
        }
        scroll_end(u, a, &C.sc, C.n * 58 + 20);
    }
    side(u, s);
    if (drop >= 0 && !C.pid) {
        item_free(&C.it[drop]);
        memmove(C.it + drop, C.it + drop + 1, (--C.n - drop) * sizeof(*C.it));
        u->again = true;
    }
    if (u->dropped && !C.pid) add(u->dropped, true), u->again = true;
    if (filepick(u, &C.pick)) add(C.pick.path, true), u->again = true;
    if (filepick(u, &C.dir))
        snprintf(C.folder, sizeof(C.folder), "%s", C.dir.path), C.where = 1, remember(), renew(), u->again = true;
    if (C.pw_for >= 0) {
        struct rect m = modal(u, 380, 150, "This file has a password");
        text_in(u->c, cut_top(&m, 22), A_LEFT, F_REG, T.fs, base_name(C.it[C.pw_for].path), T.dim);
        bool go = textbox(u, cut_top(&m, 34), C.ask, sizeof(C.ask), "Password", E_PASSWORD | E_FOCUS) & 2;
        struct rect f = cut_bottom(&m, 32);
        go |= button(u, cut_right(&f, 96), "Convert", B_PRIMARY);
        cut_right(&f, 8);
        if (button(u, cut_right(&f, 86), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) C.pw_for = -1;
        modal_end(u);
        if (go && *C.ask && C.pw_for >= 0) {
            snprintf(C.it[C.pw_for].pw, sizeof(C.it[C.pw_for].pw), "%s", C.ask);
            C.pw_for = -1;
            begin();
        }
    }
    if (C.pid) ui_wake(u, .12);
    say_frame(u);
}

static bool may_close(void *data) {
    (void)data;
    halt();
    return true;
}

int app_converter_window(int argc, char **argv) {
    recall();
    struct win *w = win_open("Vectra Converter", "converter", 880, 600, 0, frame, NULL);
    win_least(w, 640, 420);
    w->may_close = may_close;
    for (int i = 1; i < argc; i++)
        if (strncmp(argv[i], "--", 2)) add(argv[i], true);
    int r = app_run();
    if (C.pid) {
        kill(C.pid, SIGKILL), waitpid(C.pid, NULL, 0);
        if (C.now < C.n) leftovers(home_of(&C.it[C.now]), C.pid);
    }
    remember();
    return r;
}
