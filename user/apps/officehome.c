// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Office: the start page of all office apps. New documents, templates with a picture of each, and what was open
// last in any of them.
#include "office.h"

static struct win *win;
static struct scroll sc;
static int part;  // 0 everything, 1 documents, 2 tables, 3 slides, 4 PDF
static char query[80];

static const struct {
    const char *app, *name, *one, *what, *ext;
} APP[] = {
    { "writer", "Writer", "Document", "Letters, reports, résumés", "docx doc odt rtf md html" },
    { "sheets", "Sheets", "Spreadsheet", "Tables, formulas, charts", "xlsx xls ods csv tsv" },
    { "slides", "Slides", "Presentation", "Slides for a talk", "pptx ppt odp" },
    { "viewer", "Viewer", "PDF", "Read, sign and edit PDFs", "pdf" },
};

struct last {
    char path[PATH_MAX];
    int app;
    time_t t;
};
static struct last *last;
static int nlast;

static void add_last(const char *p, int app) {
    struct stat s;
    if (stat(p, &s) || S_ISDIR(s.st_mode)) return;
    for (int i = 0; i < nlast; i++)
        if (!strcmp(last[i].path, p)) return;
    if (nlast % 16 == 0) last = realloc(last, (nlast + 16) * sizeof(*last));
    struct last *l = &last[nlast++];
    snprintf(l->path, sizeof(l->path), "%s", p);
    l->app = app;
    l->t = s.st_mtime;
}

static int newer(const void *a, const void *b) {
    const struct last *x = a, *y = b;
    return x->t < y->t ? 1 : x->t > y->t ? -1 : 0;
}

static void look_again(void) {
    nlast = 0;
    for (int i = 0; i < LEN(APP); i++) {
        char *t = read_file(config_path(sfmt("%s-recent", APP[i].app)), NULL), *save = NULL;
        for (char *l = t ? strtok_r(t, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
            char *tab = strchr(l, '\t');  // the viewer keeps the page behind the name
            if (tab) *tab = 0;
            if (*l == '/') add_last(l, i);
        }
        free(t);
    }
    // what lies in Documents belongs here too, also when it came from another computer
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/Documents", home_dir());
    DIR *d = opendir(dir);
    struct dirent *e;
    for (int n = 0; d && (e = readdir(d)) && n < 400 && nlast < 120; n++)
        for (int i = 0; i < LEN(APP) && *e->d_name != '.'; i++)
            if (ext_in(e->d_name, APP[i].ext)) add_last(sfmt("%s/%s", dir, e->d_name), i);
    if (d) closedir(d);
    if (nlast) qsort(last, nlast, sizeof(*last), newer);
}

// ---- pictures of the templates, painted by the apps themselves ----------------------------------
static struct shot {
    const struct office *o;
    int app, n;
    struct image *m;
} shots[24];
static int nshots;

static void shots_ready(void) {
    if (nshots) return;
    const struct office *o[3] = { office_writer(), office_sheets(), office_slides() };
    for (int i = 0; i < 3; i++)
        for (int k = 1; k < o[i]->ntmpl && nshots < LEN(shots); k++)
            shots[nshots++] = (struct shot){ o[i], i, k, NULL };
}

static bool card_(struct ui *u, struct rect r, int id) {
    int h = ui_hit(u, id, r);
    round_fill(u->c, r, T.rad, h & H_DOWN ? T.press : h & H_HOVER ? T.hover : T.card);
    round_line(u->c, r, T.rad, 1, h & H_HOVER ? alpha(T.accent, 0.7f) : T.line);
    return h & H_CLICK;
}

static const char *ago(time_t t) {
    long s = time(NULL) - t;
    if (s < 60) return "just now";
    if (s < 3600) return sfmt("%ld min ago", s / 60);
    if (s < 86400) return sfmt("%ld h ago", s / 3600);
    if (s < 2 * 86400) return "yesterday";
    return when_str(t);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    static bool had;
    if (u->state & 1 && !had) look_again();
    had = u->state & 1;
    shots_ready();
    struct rect b, r = header_bar(u, 42, &b);
    app_icon(u->c, "office", center(cut_left(&b, 30), 22, 22));
    text_in(u->c, cut_left(&b, 130), A_LEFT, F_BOLD, T.fs, "Vectra Office", u->state & 1 ? T.text : T.dim);
    struct rect f = center(b, MIN(320, b.w - 20), 28);
    if (f.w > 100) textbox(u, f, query, sizeof(query), "Find a document or template", 0);

    struct rect s = cut_left(&r, 176);
    fill(u->c, s, T.side);
    fill(u->c, R(s.x + s.w - 1, s.y, 1, s.h), T.line);
    s = inset(s, 10);
    static const char *const NAV[] = { "All", "Documents", "Spreadsheets", "Presentations", "PDF" },
                             *const NI[] = { "home", "file-text", "table", "chart", "file" };
    for (int i = 0; i < 5; i++) {
        struct rect q = cut_top(&s, 34);
        cut_top(&s, 2);
        NOTE("button\t%s", NAV[i]);
        if (list_row(u, q, NAV[i], part == i) & H_CLICK) part = i;
        icon(u->c, NI[i], R(q.x + 10, q.y + 9, 16, 16), part == i ? T.accent : T.dim);
        text_in(u->c, R(q.x + 36, q.y, q.w - 40, q.h), A_LEFT, part == i ? F_MED : F_REG, T.fs, NAV[i], T.text);
    }
    cut_top(&s, 10);
    if (button(u, cut_top(&s, 34), "folder-open|Open a file…", B_LEFT)) launch("files Documents");
    cut_top(&s, 6);
    if (button(u, cut_top(&s, 34), "swap|Convert files…", B_LEFT)) launch("converter");
    cut_top(&s, 6);
    if (button(u, cut_top(&s, 34), "help|Help", B_LEFT)) launch("help office");

    struct rect c = scroll_begin(u, r, &sc);
    float x = c.x + 24, w = c.w - 56, y = c.y + 20;
    bool all = !*query;
    if (all) {
        text(u->c, F_BOLD, T.fs + 7, x, y, part == 4 ? "Read a PDF" : "Start something new", T.text);
        y += 38;
        int n = part ? 1 : 4;
        float cw = part ? MIN(w, 300) : (w - 36) / 4;
        if (cw < 150 && !part) cw = (w - 12) / 2;
        int cols = MAX(1, (int)((w + 13) / (cw + 12)));
        for (int k = 0; k < n; k++) {
            int i = part ? part - 1 : k;
            struct rect q = R(x + k % cols * (cw + 12), y + k / cols * 82, cw, 72);
            NOTE("button\tNew %s", APP[i].one);
            if (card_(u, q, 100 + i)) launch(i == 3 ? "viewer" : sfmt("%s --new", APP[i].app));
            app_icon(u->c, APP[i].app, R(q.x + 12, q.y + 14, 44, 44));
            text_in(u->c, R(q.x + 66, q.y + 15, q.w - 70, 20), A_LEFT, F_BOLD, T.fs + 0.5f,
                i == 3 ? "Open a PDF" : APP[i].one, T.text);
            text_in(u->c, R(q.x + 66, q.y + 36, q.w - 70, 18), A_LEFT, F_REG, T.fs - 1.5f, APP[i].what, T.dim);
        }
        y += (n + cols - 1) / cols * 82 + 14;
    }
    // templates
    int n = 0;
    // on the page for everything the first ones of each app
#define HERE(k)                                                       \
    (all ? part ? (k)->app == part - 1 : (k)->n <= ((k)->app ? 3 : 4) \
         : (!part || (k)->app == part - 1) && strcasestr((k)->o->tmpl((k)->n), query))
    for (int i = 0; i < nshots; i++) n += HERE(&shots[i]) != 0;
    if (n) {
        text(u->c, F_BOLD, T.fs + 3, x, y, "Templates", T.text);
        y += 30;
        float ph = 112, px = x;
        for (int i = 0; i < nshots; i++) {
            struct shot *k = &shots[i];
            if (!HERE(k)) continue;
            float pw = ph / k->o->ratio;
            if (px + pw > x + w) {
                px = x;
                y += ph + 34;
            }
            struct rect q = R(px, y, pw, ph);
            px += pw + 16;
            if (q.y > r.y + r.h || q.y + q.h + 30 < r.y) continue;
            const char *name = k->o->tmpl(k->n);
            NOTE("button\t%s", name);
            int h = ui_hit(u, 200 + i, R(q.x, q.y, q.w, q.h + 24));
            shadow(u->c, q, 4, h & H_HOVER ? 14 : 7, 3, 0x40000000);
            int iw = lroundf(pw * u->c->s), ih = lroundf(ph * u->c->s);
            if (!k->m || k->m->w != iw) {
                image_free(k->m);
                k->m = image_new(iw, ih);
                if (k->m) {
                    struct canvas cv = image_canvas(k->m, u->c->s), *was = u->c;
                    clear(&cv, RGB(0xFFFFFF));
                    u->c = &cv;
                    k->o->preview(u, R(0, 0, pw, ph), k->n);
                    u->c = was;
                }
            }
            if (k->m) draw_image(u->c, k->m, q, 3, 1);
            round_line(u->c, inset(q, h & H_HOVER ? -2 : 0), 4, h & H_HOVER ? 2 : 1, h & H_HOVER ? T.accent : T.line);
            text_in(u->c, R(q.x - 6, q.y + ph + 4, q.w + 12, 18), A_CENTER, F_REG, T.fs - 1, name, T.text);
            if (h & H_CLICK) launch(sfmt("%s %s", APP[k->app].app, shell_quote(sfmt("--template=%s", name))));
        }
        y += ph + 42;
    }
    text(u->c, F_BOLD, T.fs + 3, x, y, "Your documents", T.text);
    y += 32;
    int shown = 0;
    for (int i = 0; i < nlast; i++) {
        struct last *l = &last[i];
        if ((part && l->app != part - 1) || (!all && !strcasestr(base_name(l->path), query))) continue;
        struct rect q = R(x - 6, y, w + 12, 42);
        y += 43;
        shown++;
        if (q.y > r.y + r.h || q.y + q.h < r.y) continue;
        NOTE("button\t%s", base_name(l->path));
        int h = list_row(u, q, l, false);
        file_icon(u->c, l->path, false, R(q.x + 8, q.y + 7, 28, 28));
        text_in(u->c, R(q.x + 46, q.y + 4, q.w - 250, 19), A_LEFT, F_MED, T.fs, base_name(l->path), T.text);
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", l->path);
        char *z = strrchr(dir, '/');
        if (z) *z = 0;
        size_t hn = strlen(home_dir());
        const char *sd = !strncmp(dir, home_dir(), hn) ? sfmt("~%s", dir + hn) : dir;
        text_in(u->c, R(q.x + 46, q.y + 22, q.w - 250, 16), A_LEFT, F_REG, T.fs - 1.5f, sd, T.faint);
        text_in(u->c, R(q.x + q.w - 200, q.y, 90, q.h), A_LEFT, F_REG, T.fs - 1, APP[l->app].name, T.dim);
        text_in(u->c, R(q.x + q.w - 118, q.y, 108, q.h), A_RIGHT, F_REG, T.fs - 1, ago(l->t), T.dim);
        if (h & H_CLICK) launch(sfmt("%s %s", APP[l->app].app, shell_quote(l->path)));
    }
    if (!shown) {
        text(u->c, F_REG, T.fs, x, y, all ? "What you open or save is listed here." : "Nothing has this name.", T.dim);
        y += 30;
    }
    scroll_end(u, r, &sc, y - c.y + 24);
    if (u->dropped) {
        for (int i = 0; i < LEN(APP); i++)
            if (ext_in(u->dropped, APP[i].ext)) launch(sfmt("%s %s", APP[i].app, shell_quote(u->dropped)));
    }
    say_frame(u);
}

int app_office(int argc, char **argv) {
    prefs_load();
    for (int i = 1; i < argc; i++) {  // office FILE: the app that belongs to it
        for (int k = 0; k < LEN(APP); k++)
            if (ext_in(argv[i], APP[k].ext)) {
                launch(sfmt("%s %s", APP[k].app, shell_quote(argv[i])));
                return 0;
            }
    }
    look_again();
    win = win_open("Vectra Office", "office", 1000, 700, 0, frame, NULL);
    return app_run();
}
