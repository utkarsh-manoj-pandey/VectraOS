// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra DB Studio: databases without a server. Tables as sheets that can be edited, SQL with completion and charts,
// a map of how the tables belong together, and a small course. db.c does the work; one statement runs in a thread.
#include "db.h"
#include "edit.h"
#include "sheet.h"

static struct win *win;
static struct db D;

enum { T_TABLE, T_QUERY, T_MAP, T_INFO };
struct gview {
    float *w, sx;
    int nw, col;
    double top;
    i64 row, to;  // the cursor, and the other end of the chosen rows
    u64 own;      // the columns whose width the user has chosen
};
struct tab {
    int kind, view;  // of a table: its data, its shape, its SQL
    char name[200];
    struct gview g;
    struct rows r;  // a part of the table, from row `first` on
    i64 first, total;
    int hide;  // columns at the beginning of r that are not shown: the row number
    char filter[300];
    bool where, stale, bad, desc, guess;
    int sort;  // -1: as they lie
    double typed, asked;
    i64 version;  // of the file, when the rows were read
    i64 *keys;    // in order, of a sorted or filtered table: sorting it again for every part would be slow
    int nkeys;    // -1: too many for that
    char why[300];
    struct edit ed;
    struct dbrun run;
    int show, how;  // which result; 0 rows, 1 chart
    float split;
    char *chart_of;
    struct book *book;
    struct chart *ch;
    int ch_kind, ch_x, ch_y;
};
static struct tab *tab[14];
static int ntab, cur;

static struct {
    char recent[8][PATH_MAX];
    int nrecent, direct, learned;
    float side, value;
    bool value_on, side_off;
} O = { .side = 232, .value = 300 };
static char *hist[60];
static int nhist;

static struct task job;
static struct tab *busy;  // its statements run now; nobody else may ask the file
static struct picker pick;
static int pick_for;
enum {
    PK_OPEN = 1,
    PK_NEW,
    PK_CSV,
    PK_EXPORT,
    PK_DUMP,
    PK_COPY,
    PK_SCRIPT,
    PK_BLOB_IN,
    PK_BLOB_OUT,
    PK_SAVE_SQL,
    PK_MAP
};
static char *exp_sql, exp_name[200];
enum { GO_QUIT = 1, GO_OPEN, GO_NEW, GO_CLOSE, GO_SAMPLE, GO_LEARN };
static int going;  // what happens after the question about unsaved changes
static char going_to[PATH_MAX];
static int lesson = -1;
static bool closing_, run_soon, stop_ask, forget_ask;

static struct tab *T_(void) { return ntab ? tab[cur] : NULL; }

// ---- what is remembered
// -----------------------------------------------------------------------------------------------
static void remember(void) {
    char *o;
    size_t n;
    FILE *f = open_memstream(&o, &n);
    fprintf(f, "direct %d\nlearned %d\nside %.0f\n", O.direct, O.learned, O.side);
    for (int i = 0; i < O.nrecent; i++) fprintf(f, "recent %s\n", O.recent[i]);
    fclose(f), write_file(config_path("dbstudio"), o, n), free(o);
    f = open_memstream(&o, &n);
    for (int i = MAX(0, nhist - 60); i < nhist; i++) fprintf(f, "%s%c", hist[i], 30);
    fclose(f), write_file(config_path("db-history"), o, n), free(o);
}

static void recall(void) {
    char *b = read_file(config_path("dbstudio"), NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        if (!strncmp(l, "recent ", 7) && O.nrecent < LEN(O.recent))
            snprintf(O.recent[O.nrecent++], PATH_MAX, "%s", l + 7);
        sscanf(l, "direct %d", &O.direct), sscanf(l, "learned %d", &O.learned), sscanf(l, "side %f", &O.side);
    }
    free(b), b = read_file(config_path("db-history"), NULL);
    for (char *l = b ? strtok_r(b, "\036", &sv) : NULL; l && nhist < LEN(hist); l = strtok_r(NULL, "\036", &sv))
        hist[nhist++] = strdup(l);
    free(b);
    O.side = clampf(O.side, 150, 500);
}

static void keep_sql(const char *s) {
    while (isspace((u8)*s)) s++;
    if (!*s || strlen(s) > 20000) return;
    for (int i = 0; i < nhist; i++)
        if (!strcmp(hist[i], s)) {
            free(hist[i]), memmove(hist + i, hist + i + 1, (--nhist - i) * sizeof(char *));
            break;
        }
    if (nhist == LEN(hist)) free(hist[0]), memmove(hist, hist + 1, --nhist * sizeof(char *));
    hist[nhist++] = strdup(s);
    remember();
}

static const char *plain(const char *e);
static void trouble(void) { say(plain(D.err), true); }

// ---- tabs
// ----------------------------------------------------------------------------------------------------------------
static void drop_tab(int i) {
    struct tab *t = tab[i];
    if (busy == t) return;
    free(t->g.w), free(t->keys), rows_free(&t->r), dbrun_free(&t->run), ed_free(&t->ed), free(t->chart_of);
    if (t->book) bk_free(t->book);
    free(t);
    memmove(tab + i, tab + i + 1, (--ntab - i) * sizeof(tab[0]));
    cur = CLAMP(cur > i ? cur - 1 : cur, 0, MAX(ntab - 1, 0));
}

static struct tab *new_tab(int kind, const char *name) {
    if (ntab == LEN(tab)) {
        for (int i = 0; i < ntab && ntab == LEN(tab); i++)
            if (tab[i]->kind != T_QUERY) drop_tab(i);
        if (ntab == LEN(tab)) return say("Close a tab first", true), tab[cur];
    }
    struct tab *t = calloc(1, sizeof(*t));
    t->kind = kind, t->sort = t->ch_x = t->ch_y = -1, t->stale = true, t->split = 230;
    snprintf(t->name, sizeof(t->name), "%s", name);
    ed_init(&t->ed);
    t->ed.lang = lang_by_id("sql"), t->ed.nums = t->ed.code = t->ed.complete = true;
    return tab[cur = ntab++] = t;
}

static struct tab *open_table(const char *name, int view) {
    for (int i = 0; i < ntab; i++)
        if (tab[i]->kind == T_TABLE && !strcasecmp(tab[i]->name, name)) return cur = i, tab[i]->view = view, tab[i];
    struct tab *t = new_tab(T_TABLE, name);
    t->view = view;
    return t;
}

static struct tab *open_kind(int kind, const char *name) {
    for (int i = 0; i < ntab; i++)
        if (tab[i]->kind == kind) return cur = i, tab[i];
    return new_tab(kind, name);
}

static struct tab *open_query(const char *text) {
    int n = 1;
    char name[40];
    for (bool again = true; again;) {
        snprintf(name, sizeof(name), "Query %d", n), again = false;
        for (int i = 0; i < ntab; i++) again |= tab[i]->kind == T_QUERY && !strcmp(tab[i]->name, name);
        n++;
    }
    struct tab *t = new_tab(T_QUERY, name);
    t->ed.wrap = true;
    ed_set(&t->ed, text, strlen(text));
    win->ui.focus = ptr_id(&win->ui, &t->ed);
    return t;
}

static void all_stale(void) {
    for (int i = 0; i < ntab; i++) tab[i]->stale = true;
}

static void look_again(void) {  // tables may have come and gone
    db_look(&D);
    for (int i = ntab - 1; i >= 0; i--)
        if (tab[i]->kind == T_TABLE && !db_obj(&D, tab[i]->name)) drop_tab(i);
    all_stale();
}

static bool open_db(const char *path, bool fresh) {
    if (busy) return false;
    char full[PATH_MAX];
    if (fresh && !access(path, F_OK) && unlink(path)) return say(strerror(errno), true), false;
    if (!realpath(path, full)) snprintf(full, sizeof(full), "%s", path);
    while (ntab) drop_tab(ntab - 1);
    if (!db_open(&D, full)) return trouble(), false;
    D.direct = O.direct;
    win_title(win, sfmt("%s – Vectra DB Studio", base_name(full)));
    int k = 0;
    while (k < O.nrecent && strcmp(O.recent[k], full)) k++;
    if (k == O.nrecent) k = O.nrecent < LEN(O.recent) ? O.nrecent++ : k - 1;
    memmove(O.recent + 1, O.recent, k * sizeof(O.recent[0])), snprintf(O.recent[0], PATH_MAX, "%s", full);
    remember();
    struct dobj *first = NULL;
    for (int i = 0; i < D.n && !first; i++)
        if (D.o[i].kind == O_TABLE && !D.o[i].own) first = &D.o[i];
    if (first) open_table(first->name, 0);
    return true;
}

static void save_changes(bool keep) {
    if (busy || !db_end(&D, keep)) return trouble();
    say(keep ? "Saved" : "Everything is as it was before", false);
    keep ? all_stale() : look_again();
}

static void ask_file(int why, bool save, const char *title, const char *name, const char *exts) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", pick.dir);
    pick = (struct picker){ .open = true, .save = save, .title = title, .exts = exts };
    if (*D.path) snprintf(pick.dir, sizeof(pick.dir), "%.*s", (int)(MAX(base_name(D.path) - D.path - 1, 0)), D.path);
    else snprintf(pick.dir, sizeof(pick.dir), "%s", *dir ? dir : sfmt("%s/Documents", home_dir()));
    if (access(pick.dir, F_OK)) snprintf(pick.dir, sizeof(pick.dir), "%s", home_dir());
    snprintf(pick.name, sizeof(pick.name), "%s", name);
    pick_for = why;
}

static void export_(const char *sql, const char *name) {
    free(exp_sql), exp_sql = strdup(sql);
    snprintf(exp_name, sizeof(exp_name), "%s", name);
    ask_file(PK_EXPORT, true, "Export as csv, xlsx, json, sql, md or html", sfmt("%s.csv", name),
        "csv tsv json sql md html xlsx");
}

// ---- a sheet of rows
// --------------------------------------------------------------------------------------------------------
static struct {
    struct tab *t;
    i64 row;
    int col;
    char text[4000], was[4000];
    bool fresh, typed;  // typed: it began with a letter, not with Enter
} E;                    // the field that is being changed

static void slide_bar(struct ui *u, const void *id, struct rect r, double *pos, double page, double all, bool down) {
    if (all <= page) return;
    float len = down ? r.h : r.w, h = clampf(len * page / all, 28, len),
          at = (len - h) * clampf(*pos / (all - page), 0, 1);
    int s = ui_hit(u, ptr_id(u, id), r);
    static double from;
    static float grip;
    if (s & H_PRESS) {
        float m = down ? u->my - r.y : u->mx - r.x;
        if (m < at || m > at + h)
            *pos = clampf((m - h / 2) / (len - h), 0, 1) * (all - page),
            at = (len - h) * clampf(*pos / (all - page), 0, 1);
        from = *pos, grip = m - at;
    }
    if (s & H_DOWN) *pos = clampf(((down ? u->my - r.y : u->mx - r.x) - grip) / MAX(len - h, 1), 0, 1) * (all - page);
    (void)from;
    at = (len - h) * clampf(*pos / (all - page), 0, 1);
    bool hot = s & (H_HOVER | H_DOWN);
    round_fill(u->c,
        down ? R(r.x + (hot ? 2 : 4), r.y + at, hot ? 8 : 5, h) : R(r.x + at, r.y + (hot ? 2 : 4), h, hot ? 8 : 5), 4,
        alpha(T.text,
            s & H_DOWN ? 0.5f
                : hot  ? 0.4f
                       : 0.22f));
}

enum { GR_EDIT = 1, GR_SORT, GR_MENU, GR_TYPE };
static float row_h(void) { return roundf(T.fs * 2.05f); }

// draws the rows; returns what the user wants to do. The cursor moves by itself.
static int sheet(
    struct ui *u, struct rect r, struct gview *g, struct rows *d, i64 first, i64 total, int hide, int sort, bool desc) {
    int nc = d->ncol - hide, what = 0;
    float rh = row_h(), hh = rh + 13;
    u64 id = ptr_id(u, g);
    if (g->nw != nc) {
        g->w = realloc(g->w, (nc + 1) * sizeof(float)), g->nw = nc, g->col = MIN(g->col, MAX(nc - 1, 0));
        for (int i = 0; i < nc; i++) {
            float w = MAX(text_w(F_BOLD, T.fs, d->name[i + hide]) + 18, text_w(F_REG, T.fs - 3, d->decl[i + hide]));
            for (int k = 0; k < MIN(d->n, 80); k++) {
                struct cell c = rows_at(d, k, i + hide);
                w = MAX(w, text_w(F_REG, T.fs, cell_line(&c)));
            }
            g->w[i] = clampf(w + 22, 56, 330);
        }
        g->own = 0;
    }
    struct rect all = r;
    float no = text_w(F_REG, T.fs - 1, sfmt("%lld", (long long)MAX(first + d->n, 999))) + 20, full = 0;
    for (int i = 0; i < nc; i++) full += g->w[i];
    struct rect head = cut_top(&r, hh), corner = cut_left(&head, no), nums = cut_left(&r, no);
    int h = ui_hit(u, id, r);
    focusable(u, id, r);
    bool focus = u->focus == id;
    double page = MAX(1, (r.h - 12) / rh);
    if (h & H_HOVER || inside(nums, u->mx, u->my)) {
        g->top += u->wheel * 64 / rh, g->sx += u->wheel_x * 48;
        if (u->mods & M_SHIFT) g->sx += u->wheel * 48, g->top -= u->wheel * 64 / rh;
        u->wheel = u->wheel_x = 0;
    }
    int k = focus && !E.t && u->top_layer == u->layer ? u->key : 0;
    if (focus && !E.t && u->top_layer == u->layer && u->ch >= 32 && u->ch != 127 &&
        !(u->mods & (M_CTRL | M_ALT | M_SUPER)))
        what = GR_TYPE, k = 0;
    if (k && !(u->mods & (M_CTRL | M_ALT))) {
        i64 row = g->row;
        int col = g->col;
        if (k == KEY_DOWN) row++;
        else if (k == KEY_UP) row--;
        else if (k == KEY_PGDN) row += (int)page - 1;
        else if (k == KEY_PGUP) row -= (int)page - 1;
        else if (k == KEY_LEFT) col--;
        else if (k == KEY_RIGHT || k == KEY_TAB) col++;
        else if (k == KEY_HOME) col = 0;
        else if (k == KEY_END) col = nc - 1;
        else if (k == KEY_ENTER || k == KEY_KPENTER || k == KEY_F2) what = GR_EDIT;
        else k = 0;
        if (k && !what) {
            g->row = CLAMP(row, 0, MAX(total - 1, 0)), g->col = CLAMP(col, 0, MAX(nc - 1, 0));
            if (!(u->mods & M_SHIFT)) g->to = g->row;
            if (g->row < g->top) g->top = g->row;
            if (g->row > g->top + page - 1) g->top = g->row - page + 1;
            float x = 0;
            for (int i = 0; i < g->col; i++) x += g->w[i];
            if (x < g->sx) g->sx = x;
            if (x + g->w[g->col] > g->sx + r.w) g->sx = x + g->w[g->col] - r.w;
        }
        if (k) u->key = 0;
    }
    if (focus && u->mods & M_CTRL && (u->key == KEY_HOME || u->key == KEY_END))
        g->row = g->to = u->key == KEY_HOME ? 0 : MAX(total - 1, 0), g->top = g->row, u->key = 0;
    if (focus && ui_key(u, M_CTRL, 'A')) g->row = 0, g->to = MAX(total - 1, 0);
    g->top = MAX(0, MIN(g->top, total - page)), g->sx = clampf(g->sx, 0, MAX(0, full - r.w + 14));
    g->row = CLAMP(g->row, 0, MAX(total - 1, 0)), g->to = CLAMP(g->to, 0, MAX(total - 1, 0));
    i64 a = MIN(g->row, g->to), b = MAX(g->row, g->to), at = (i64)g->top;
    // the mouse
    i64 mrow = (i64)floor(g->top + (u->my - r.y) / rh);
    int mcol = -1;
    float x = r.x - g->sx;
    for (int i = 0; i < nc; x += g->w[i++])
        if (u->mx >= x && u->mx < x + g->w[i]) mcol = i;
    if (h & (H_PRESS | H_RCLICK) && mrow < total) {
        u->focus = id;
        if (mcol >= 0) g->col = mcol;
        if (!(h & H_RCLICK && mrow >= a && mrow <= b))
            g->row = mrow, g->to = u->mods & M_SHIFT && !(h & H_RCLICK) ? g->to : mrow;
        if (h & H_RCLICK) what = GR_MENU;
        if (h & H_DBL) what = GR_EDIT;
    } else if (h & H_DOWN && mrow >= 0 && mrow < total && fabsf(u->my - u->press_y) > rh / 2) g->to = mrow;
    if (h & H_DBL && mrow < total) what = GR_EDIT;
    int hn = ui_hit(u, id ^ 77, nums);
    if (hn & (H_PRESS | H_DOWN) && mrow >= 0 && mrow < total) {
        u->focus = id;
        if (hn & H_PRESS && !(u->mods & M_SHIFT)) g->to = mrow, g->row = mrow;
        g->row = mrow;
    }
    a = MIN(g->row, g->to), b = MAX(g->row, g->to);
    // the rows
    struct box old = clip_to(u->c, R(all.x, r.y, all.w, r.h));
    for (i64 i = at; i < total && r.y + (i - g->top) * rh < r.y + r.h; i++) {
        float y = roundf(r.y + (i - g->top) * rh);
        bool on = i >= a && i <= b;
        if (on) fill(u->c, R(all.x, y, all.w, rh), alpha(T.accent, focus ? 0.17f : 0.10f));
        else if (i & 1) fill(u->c, R(all.x, y, all.w, rh), alpha(T.text, 0.022f));
        text_in(u->c, R(nums.x, y, no - 9, rh), A_RIGHT, F_REG, T.fs - 1, sfmt("%lld", (long long)i + 1),
            on ? T.text : T.faint);
    }
    u->c->clip = old, old = clip_to(u->c, r);
    x = r.x - g->sx;
    for (int i = 0; i < nc; x += g->w[i++]) {
        if (x + g->w[i] < r.x || x > r.x + r.w) continue;
        for (i64 q = at; q < total && r.y + (q - g->top) * rh < r.y + r.h; q++) {
            float y = roundf(r.y + (q - g->top) * rh);
            if (q < first || q >= first + d->n) continue;
            struct cell c = rows_at(d, q - first, i + hide);
            bool num = c.t == SQLITE_INTEGER || c.t == SQLITE_FLOAT, none = c.t == SQLITE_NULL || c.t == SQLITE_BLOB;
            float need = MIN(text_w(none ? F_ITALIC : F_REG, none ? T.fs - 1 : T.fs, cell_line(&c)) + 22, 330);
            if (need > g->w[i] && i < 64 && !(g->own >> i & 1))
                g->w[i] = need, u->again = true;  // longer ones further down
            text_in(u->c, R(x + 9, y, g->w[i] - 18, rh), num ? A_RIGHT : A_LEFT, none ? F_ITALIC : F_REG,
                none ? T.fs - 1 : T.fs, cell_line(&c), none ? T.faint : T.text);
            if (q == g->row && i == g->col)
                round_line(u->c, R(x + 0.5f, y + 0.5f, g->w[i] - 1, rh - 1), 3, 1.6f, focus ? T.accent : T.dim);
        }
        fill(u->c, R(x + g->w[i] - 1, r.y, 1, MIN(r.h, (total - g->top) * rh)), alpha(T.line, 0.7f));
    }
    u->c->clip = old;
    // the heading
    fill(u->c, R(all.x, head.y, all.w, hh), T.side), fill(u->c, R(all.x, head.y + hh - 1, all.w, 1), T.line);
    old = clip_to(u->c, head);
    x = head.x - g->sx;
    static int sizing = -1;
    if (!u->down) sizing = -1;
    for (int i = 0; i < nc; x += g->w[i++]) {
        if (x + g->w[i] < head.x || x > head.x + head.w) continue;
        struct rect q = R(x, head.y, g->w[i], hh);
        NOTE("column\t%s", d->name[i + hide]);
        int s = ui_hit(u, id + 100 + i, q), z = ui_hit(u, id + 9000 + i, R(x + g->w[i] - 5, head.y, 9, hh));
        if (s & H_HOVER && sort > -2) fill(u->c, R(q.x, q.y, q.w, hh - 1), T.hover);
        if (s & H_CLICK && sort > -2 && sizing < 0) g->col = i, what = GR_SORT;
        if (z & H_HOVER || sizing == i) u->cursor = CUR_EW;
        if (z & H_PRESS) sizing = i;
        if (z & H_DBL) g->nw = -1;
        if (sizing == i) g->w[i] = clampf(u->mx - x, 40, 900), g->own |= i < 64 ? 1ull << i : 0;
        bool by = i == sort;
        text_in(
            u->c, R(x + 9, head.y + 3, g->w[i] - (by ? 30 : 14), rh - 6), 0, F_BOLD, T.fs, d->name[i + hide], T.text);
        text_in(u->c, R(x + 9, head.y + rh - 5, g->w[i] - 14, 14), 0, F_REG, T.fs - 3, d->decl[i + hide], T.faint);
        if (by) icon(u->c, desc ? "arrow-down" : "arrow-up", R(x + g->w[i] - 22, head.y + 8, 14, 14), T.accent);
        fill(u->c, R(x + g->w[i] - 1, head.y + 6, 1, hh - 12), T.line);
    }
    u->c->clip = old;
    if (button(u, inset(corner, 3), "", B_GHOST)) g->row = 0, g->to = MAX(total - 1, 0), u->focus = id;
    // the field that is being changed
    if (E.t && &E.t->g == g) {
        x = r.x - g->sx;
        for (int i = 0; i < E.col; i++) x += g->w[i];
        struct rect q = R(MAX(x, r.x), r.y + (E.row - g->top) * rh - 2, MAX(g->w[E.col], 160), rh + 4);
        old = clip_to(u->c, r);
        fill(u->c, q, T.bg);
        bool tabbed = u->key == KEY_TAB;
        if (tabbed) u->key = 0;  // not to the next button
        if (E.fresh) u->focus = 0;
        int e =
            textbox(u, R(q.x + 6, q.y, q.w - 12, q.h), E.text, sizeof(E.text), "", E_PLAIN | (E.fresh ? E_FOCUS : 0));
        if (E.fresh && E.typed) u->tb.sel = u->tb.cur;  // the letter is only the beginning
        round_line(u->c, q, 3, 2, T.accent);
        u->c->clip = old, E.fresh = false;
        bool away = u->pressed && !inside(q, u->mx, u->my);
        if (ui_key(u, 0, KEY_ESC)) E.t = NULL, u->focus = id;
        else if (e == 2 || away || tabbed) what = GR_EDIT | 0x100 | (tabbed ? 0x200 : 0), u->focus = id;
    }
    double sx = g->sx;
    slide_bar(u, &g->top, R(r.x + r.w - 12, r.y, 12, r.h - 10), &g->top, page, total, true);
    slide_bar(u, &g->sx, R(r.x, r.y + r.h - 12, r.w - 12, 12), &sx, r.w - 14, full, false);
    g->sx = sx;
    return what;
}

static void copy_rows(const struct gview *g, const struct rows *d, i64 first, int hide, bool heads) {
    i64 a = MAX(MIN(g->row, g->to), first), b = MIN(MAX(g->row, g->to), first + d->n - 1);
    char *o;
    size_t n;
    FILE *f = open_memstream(&o, &n);
    if (a == b && !heads) {
        struct cell c = rows_at(d, a - first, g->col + hide);
        if (c.t == SQLITE_TEXT) fwrite(c.s, 1, c.n, f);
        else if (c.t != SQLITE_NULL) fputs(cell_line(&c), f);
    } else {
        for (int k = hide; k < d->ncol && heads; k++) fprintf(f, "%s%c", d->name[k], k + 1 < d->ncol ? '\t' : '\n');
        for (i64 i = a; i <= b; i++)
            for (int k = hide; k < d->ncol; k++) {
                struct cell c = rows_at(d, i - first, k);
                fprintf(f, "%s%c", c.t == SQLITE_NULL ? "" : cell_line(&c), k + 1 < d->ncol ? '\t' : '\n');
            }
    }
    fclose(f), clipboard_set(o, n), free(o);
    say(a == b ? "Copied" : sfmt("%lld rows copied", (long long)(b - a + 1)), false);
}

// ---- rows from the file, a part at a time
// ---------------------------------------------------------------------------------
enum { PART = 300 };
static double until;
static int late(void *p) { return (void)p, now_s() > until; }
static void limit(double s) {  // nothing may block the window for longer
    until = now_s() + s;
    sqlite3_progress_handler(D.h, s ? 4000 : 0, s ? late : NULL, NULL);
}

static bool ready_(void) {  // may the file be asked now?
    if (busy) say("Something is still running. Wait for it, or stop it", true);
    return !busy;
}

static bool keyed(const struct dobj *o) { return o->kind == O_TABLE && !o->norow; }

static char *where_of(struct tab *t, const struct dobj *o) {  // " WHERE …"; NULL: the condition cannot be read
    const char *s = t->filter;
    while (isspace((u8)*s)) s++;
    t->where = false;
    if (!*s) return sqlite3_mprintf("");
    char low[320], like[620];
    snprintf(low, sizeof(low), " %s ", s);
    for (char *p = low; *p; p++) *p = tolower((u8)*p);
    static const char *const W[] = { " is ", " in ", " in(", " like ", " between ", " glob ", " regexp ", " not ",
        " exists" };
    bool sure = strpbrk(s, "=<>"), may = sure;
    for (int i = 0; i < LEN(W); i++) may |= strstr(low, W[i]) != NULL;
    if (may) {
        char *q = sqlite3_mprintf("SELECT 1 FROM \"%w\" WHERE (%s\n) LIMIT 0", o->name, s);
        sqlite3_stmt *st = NULL;
        bool ok = !sqlite3_prepare_v2(D.h, q, -1, &st, NULL) && st;
        if (!ok) db_warn(&D);
        sqlite3_finalize(st), sqlite3_free(q);
        if (ok) return t->where = true, sqlite3_mprintf(" WHERE (%s\n)", s);
        if (sure) return NULL;
    }
    int n = 0;
    for (const char *p = s; *p && n < (int)sizeof(like) - 2; p++) {
        if (strchr("%_\\", *p)) like[n++] = '\\';
        like[n++] = *p;
    }
    while (n && like[n - 1] == ' ') n--;
    like[n] = 0;
    char *w = sqlite3_mprintf(" WHERE (");
    for (int k = 0; k < o->nc; k++)
        w = sqlite3_mprintf("%z%s\"%w\" LIKE '%%%q%%' ESCAPE '\\'", w, k ? " OR " : "", o->c[k].name, like);
    return sqlite3_mprintf("%z)", w);
}

static char *order_of(const struct tab *t, const struct dobj *o) {
    char *s = sqlite3_mprintf("");
    if (t->sort >= 0 && t->sort < o->nc)
        s = sqlite3_mprintf("%z ORDER BY \"%w\"%s", s, o->c[t->sort].name, t->desc ? " DESC" : "");
    if (keyed(o)) s = sqlite3_mprintf("%z%s%s", s, *s ? ", " : " ORDER BY ", db_key(o));
    return s;
}

static char *select_of(struct tab *t, bool all) {  // what the sheet shows, as a statement
    struct dobj *o = db_obj(&D, t->name);
    char *w = o ? where_of(t, o) : NULL, *by, *q;
    if (!w) return NULL;
    if (!all) sqlite3_free(w), w = sqlite3_mprintf("");
    by = order_of(t, o);
    q = sqlite3_mprintf("SELECT * FROM %s%z%z", sql_name(o->name), w, by);
    return q;
}

static void load_keys(struct tab *t, const struct dobj *o, const char *w) {
    enum { MOST = 600000 };
    char *by = order_of(t, o), *q = sqlite3_mprintf("SELECT %s FROM \"%w\"%s%s", db_key(o), o->name, w, by);
    sqlite3_stmt *st = NULL;
    int cap = 0, e = sqlite3_prepare_v2(D.h, q, -1, &st, NULL);
    t->nkeys = 0;
    while (!e && (e = sqlite3_step(st)) == SQLITE_ROW && t->nkeys < MOST) {
        if (t->nkeys == cap) t->keys = realloc(t->keys, (cap = MAX(1024, cap * 2)) * 8);
        t->keys[t->nkeys++] = sqlite3_column_int64(st, 0), e = 0;
    }
    if (e != SQLITE_DONE) t->nkeys = -1;
    if (t->nkeys <= 0) free(t->keys), t->keys = NULL;
    else t->keys = realloc(t->keys, t->nkeys * 8);
    sqlite3_finalize(st), sqlite3_free(q), sqlite3_free(by);
}

static void load(struct tab *t) {
    struct dobj *o = db_obj(&D, t->name);
    if (!o || busy) return;
    bool again = t->stale || !t->r.ncol;
    t->stale = false, t->asked = t->g.top;
    char *w = where_of(t, o);
    if ((t->bad = !w)) {
        snprintf(t->why, sizeof(t->why), "%s", D.err);
        return;
    }
    bool key = keyed(o), had = t->r.ncol > 0;
    *t->why = 0, t->guess = false;
    t->version = db_num(&D, "PRAGMA data_version");
    if (again) {
        free(t->keys), t->keys = NULL, t->nkeys = -1, limit(6);
        if (key && (*w || t->sort >= 0)) load_keys(t, o, w);
    }
    limit(1.5);
    if (t->nkeys >= 0) t->total = t->nkeys;
    else if (again) t->total = db_num(&D, "SELECT count(*) FROM \"%w\"%s", o->name, w);
    if (t->total < 0) {  // too many to count them now
        limit(1.5), t->guess = true;
        if (!*w && key) t->total = db_num(&D, "SELECT max(%s) FROM \"%w\"", db_key(o), o->name);
    }
    i64 from = MAX(0, MIN((i64)t->g.top - PART / 3, (t->total < 0 ? 1LL << 40 : t->total) - PART));
    char *by = order_of(t, o), *q;
    if (t->keys)
        q = sqlite3_mprintf("SELECT %s, * FROM \"%w\" WHERE %s = ?1", db_key(o), o->name, db_key(o)), sqlite3_free(w),
        sqlite3_free(by);
    else
        q = sqlite3_mprintf("SELECT %s%s* FROM \"%w\"%z%z LIMIT %d OFFSET %lld", key ? db_key(o) : "", key ? ", " : "",
            o->name, w, by, PART, from);
    sqlite3_stmt *st = NULL;
    limit(12);
    int e = sqlite3_prepare_v2(D.h, q, -1, &st, NULL);
    if (!e) {
        rows_head(&t->r, st);
        if (t->keys)
            for (i64 i = from; i < MIN(t->total, from + PART) && (!e || e == SQLITE_DONE); i++) {
                sqlite3_reset(st), sqlite3_bind_int64(st, 1, t->keys[i]);
                if ((e = sqlite3_step(st)) == SQLITE_ROW) e = rows_add(&t->r, st, 3 << 20) ? 0 : SQLITE_FULL;
            }
        else
            while ((e = sqlite3_step(st)) == SQLITE_ROW)
                if (!rows_add(&t->r, st, 3 << 20)) break;
    }
    if (e && e != SQLITE_DONE && e != SQLITE_ROW && e != SQLITE_FULL) {
        db_warn(&D), t->bad = true;
        snprintf(t->why, sizeof(t->why), "%s",
            e == SQLITE_INTERRUPT ? "This takes too long. An index on this column would help" : D.err);
        if (!t->r.ncol) t->r = (struct rows){ 0 };
    }
    sqlite3_finalize(st), sqlite3_free(q), limit(0);
    t->first = from, t->hide = key;
    if (t->total < 0) t->total = from + t->r.n + (t->r.n == PART ? PART : 0);
    if (!had) t->g.nw = -1;
}

static bool shown_(const struct tab *t, double page) {  // everything that is on the screen is there
    i64 a = t->g.top, b = MIN(t->total, (i64)(t->g.top + page + 1));
    return a >= t->first && b <= t->first + t->r.n;
}

// ---- changes
// ------------------------------------------------------------------------------------------------------------------
static bool texty(const struct dcol *c) {
    return strcasestr(c->type, "char") || strcasestr(c->type, "text") || strcasestr(c->type, "clob");
}

static const char *plain(const char *e) {  // what SQLite says, for people
    static char o[700];
    const char *p;
    if (strstr(e, "FOREIGN KEY constraint"))
        return "Not possible: a row would point to something that does not exist (foreign key)";
    if ((p = strstr(e, "UNIQUE constraint failed: ")))
        return snprintf(o, sizeof(o), "This value exists already, and %s allows each one only once", p + 26), o;
    if ((p = strstr(e, "NOT NULL constraint failed: ")))
        return snprintf(o, sizeof(o), "%s must not be empty", p + 28), o;
    if ((p = strstr(e, "CHECK constraint failed: ")))
        return snprintf(o, sizeof(o), "The table has a rule for this: %s", p + 25), o;
    if (strstr(e, "database is locked")) return "Another program is changing this file right now";
    if (strstr(e, "readonly database")) return "This file may only be read";
    return e;
}

static bool change_begin(struct tab *t) {
    if (!ready_()) return false;
    if (t && t->version != db_num(&D, "PRAGMA data_version"))
        return all_stale(), say("Another program has changed this file. Look at the new contents first", true), false;
    if (D.direct ? !D.fixed && db_do(&D, "BEGIN") : db_step(&D)) return true;
    if (D.fixed) say("This file may only be read", true);
    else trouble();
    return false;
}

static bool change_end(bool ok) {
    if (ok && D.direct) ok = db_do(&D, "COMMIT");
    if (!ok) {
        trouble();
        D.direct ? (void)db_do(&D, "ROLLBACK") : (void)db_undo(&D);
    }
    all_stale();
    return ok;
}

static void take_back(void) {
    if (!ready_()) return;
    if (!db_undo(&D))
        return say(D.direct ? "Changes are saved at once here (see the menu), so nothing can be taken back"
                            : "Nothing to take back",
            true);
    look_again(), say("Taken back", false);
}

static char *row_is(struct tab *t, const struct dobj *o, i64 row) {  // a condition that only this row meets
    struct cell c = rows_at(&t->r, row - t->first, 0);
    if (row < t->first || row >= t->first + t->r.n) return NULL;
    if (keyed(o)) return sqlite3_mprintf("%s = %lld", db_key(o), c.i);
    char *w = sqlite3_mprintf("");
    for (int i = 0; i < o->nc; i++) {
        if (!o->c[i].pk) continue;
        c = rows_at(&t->r, row - t->first, i);
        char *v = c.t == SQLITE_INTEGER            ? sqlite3_mprintf("%lld", c.i)
            : c.t == SQLITE_FLOAT                  ? sqlite3_mprintf("%!.17g", c.r)
            : c.t == SQLITE_TEXT && c.whole == c.n ? sqlite3_mprintf("%Q", c.s)
                                                   : NULL;
        if (!v) return sqlite3_free(w), NULL;
        w = sqlite3_mprintf("%z%s\"%w\" = %z", w, *w ? " AND " : "", o->c[i].name, v);
    }
    return w;
}

static char *rows_are(struct tab *t, const struct dobj *o, i64 a, i64 b) {  // the same for some of them
    if (a == b) return row_is(t, o, a);
    char *k = sqlite3_mprintf(""), *w = where_of(t, o), *by = order_of(t, o);
    if (!w) return sqlite3_free(k), sqlite3_free(by), NULL;
    if (keyed(o)) k = sqlite3_mprintf("%z%s", k, db_key(o));
    else
        for (int i = 0; i < o->nc; i++)
            if (o->c[i].pk) k = sqlite3_mprintf("%z%s\"%w\"", k, *k ? ", " : "", o->c[i].name);
    char *q = sqlite3_mprintf(
        "(%s) IN (SELECT %s FROM \"%w\"%s%s LIMIT %lld OFFSET %lld)", k, k, o->name, w, by, b - a + 1, a);
    sqlite3_free(k), sqlite3_free(w), sqlite3_free(by);
    return q;
}

static bool can_change(const struct dobj *o, int col) {
    if (o->kind != O_TABLE)
        return say("A view shows what a statement finds. Change the tables that it reads", true), false;
    if (o->own) return say("This table belongs to SQLite itself", true), false;
    if (col >= 0 && o->c[col].made) return say("This column is computed from the others", true), false;
    if (D.fixed) return say("This file may only be read", true), false;
    return true;
}

// type SQLITE_NULL, _TEXT or _BLOB; between change_begin() and change_end()
static bool store(struct tab *t, i64 a, i64 b, int col, int type, const void *v, int n) {
    struct dobj *o = db_obj(&D, t->name);
    char *w = rows_are(t, o, a, b);
    if (!w) return snprintf(D.err, sizeof(D.err), "This row has no usable key"), false;
    char *q = sqlite3_mprintf("UPDATE \"%w\" SET \"%w\" = ?1 WHERE %z", o->name, o->c[col].name, w);
    sqlite3_stmt *st = NULL;
    bool ok = !sqlite3_prepare_v2(D.h, q, -1, &st, NULL);
    if (ok && type == SQLITE_TEXT) {
        char *end;  // a column without a type takes everything as it comes, so numbers have to be numbers already
        double r = strtod(v, &end);
        if (!*o->c[col].type && *(const char *)v && !*end)
            (void)(strpbrk(v, ".eEnN") ? sqlite3_bind_double(st, 1, r) : sqlite3_bind_int64(st, 1, atoll(v)));
        else sqlite3_bind_text(st, 1, v, n, SQLITE_STATIC);
    } else if (ok && type == SQLITE_BLOB) sqlite3_bind_blob(st, 1, v, n, SQLITE_STATIC);
    ok = ok && sqlite3_step(st) == SQLITE_DONE;
    if (!ok) db_warn(&D);
    sqlite3_finalize(st), sqlite3_free(q);
    return ok;
}

static bool put_typed(struct tab *t, i64 a, i64 b, int col, const char *s) {  // an empty field of numbers is NULL
    struct dobj *o = db_obj(&D, t->name);
    return store(t, a, b, col, *s || texty(&o->c[col]) ? SQLITE_TEXT : SQLITE_NULL, s, strlen(s));
}

static struct cell cell_now(const struct tab *t) { return rows_at(&t->r, t->g.row - t->first, t->g.col + t->hide); }

static void edit_begin(struct tab *t, u32 ch) {
    struct dobj *o = db_obj(&D, t->name);
    if (!o || busy || t->g.row >= t->total || !can_change(o, t->g.col)) return;
    struct cell c = cell_now(t);
    if (!ch && (c.t == SQLITE_BLOB || c.whole > c.n || (c.t == SQLITE_TEXT && memchr(c.s, '\n', c.n)))) {
        O.value_on = true;  // these need more room
        return;
    }
    E.t = t, E.row = t->g.row, E.col = t->g.col, E.fresh = true, E.typed = ch != 0;
    memset(E.text, 0, sizeof(E.text));
    if (ch) utf8_put(E.text, ch);
    else if (c.t != SQLITE_NULL) snprintf(E.text, sizeof(E.text), "%s", c.t == SQLITE_TEXT ? c.s : cell_line(&c));
    snprintf(E.was, sizeof(E.was), "%s", ch ? "\1" : E.text);
}

static void edit_end(void) {
    struct tab *t = E.t;
    E.t = NULL;
    if (strcmp(E.text, E.was) && change_begin(t)) change_end(put_typed(t, E.row, E.row, E.col, E.text));
}

static void clear_cells(struct tab *t) {
    struct dobj *o = db_obj(&D, t->name);
    if (!t->total || !can_change(o, t->g.col) || !change_begin(t)) return;
    change_end(store(t, MIN(t->g.row, t->g.to), MAX(t->g.row, t->g.to), t->g.col, SQLITE_NULL, NULL, 0));
}

static void paste_cells(struct tab *t) {
    struct dobj *o = db_obj(&D, t->name);
    const char *s = clipboard_text();
    if (!*s || !can_change(o, -1) || !change_begin(t)) return;
    int len = strlen(s), lines = 0;
    while (len && (s[len - 1] == '\n' || s[len - 1] == '\r')) len--;
    bool many = memchr(s, '\t', len) || memchr(s, '\n', len), ok = true;
    if (!many) {
        char *one = strndup(s, len);
        ok = t->total > 0 && can_change(o, t->g.col) &&
            put_typed(t, MIN(t->g.row, t->g.to), MAX(t->g.row, t->g.to), t->g.col, one);
        free(one), change_end(ok);
        return;
    }
    i64 row = MIN(t->g.row, t->g.to);
    for (int i = 0; ok && i < len; lines++, row++) {
        int e = i, col = t->g.col;
        while (e < len && s[e] != '\n') e++;
        char *l = strndup(s + i, e - i), *p = l, *tab_;
        l[strcspn(l, "\r")] = 0;
        if (row < t->total) {
            for (; ok && p && col < o->nc; p = tab_, col++) {
                if ((tab_ = strchr(p, '\t'))) *tab_++ = 0;
                if (!o->c[col].made) ok = put_typed(t, row, row, col, p);
            }
        } else {  // below the last row: new ones
            char *a = sqlite3_mprintf(""), *v = sqlite3_mprintf("");
            for (; p && col < o->nc; p = tab_, col++) {
                if ((tab_ = strchr(p, '\t'))) *tab_++ = 0;
                if (o->c[col].made || !*p) continue;
                a = sqlite3_mprintf("%z%s\"%w\"", a, *a ? ", " : "", o->c[col].name),
                v = sqlite3_mprintf("%z%s%Q", v, *v ? ", " : "", p);
            }
            ok = !*a || db_do(&D, "INSERT INTO \"%w\" (%s) VALUES (%s)", o->name, a, v);
            sqlite3_free(a), sqlite3_free(v);
        }
        free(l), i = e + 1;
    }
    if (change_end(ok)) say(sfmt("%d rows pasted", lines), false);
}

static i64 drop_a, drop_b;
static bool drop_ask;
static void drop_rows(struct tab *t, i64 a, i64 b) {
    struct dobj *o = db_obj(&D, t->name);
    if (!can_change(o, -1) || !change_begin(t)) return;
    char *w = rows_are(t, o, a, b);
    bool ok = w && db_do(&D, "DELETE FROM \"%w\" WHERE %s", o->name, w);
    sqlite3_free(w);
    if (!change_end(ok)) return;
    t->g.row = t->g.to = a;
    say(sfmt(D.direct ? "%lld %s deleted" : "%lld %s deleted. Ctrl+Z brings %s back", (long long)(b - a + 1),
            b > a ? "rows" : "row", b > a ? "them" : "it"),
        false);
}

static void copy_row(struct tab *t) {  // the row once more
    struct dobj *o = db_obj(&D, t->name);
    if (!t->total || !can_change(o, -1) || !change_begin(t)) return;
    char *a = sqlite3_mprintf(""), *w = row_is(t, o, t->g.row);
    int pks = 0;
    for (int i = 0; i < o->nc; i++) pks += o->c[i].pk > 0;
    for (int i = 0; i < o->nc; i++)
        if (!o->c[i].made && !(o->c[i].pk && pks == 1 && strcasestr(o->c[i].type, "int")))
            a = sqlite3_mprintf("%z%s\"%w\"", a, *a ? ", " : "", o->c[i].name);
    bool ok = w && db_do(&D, "INSERT INTO \"%w\" (%s) SELECT %s FROM \"%w\" WHERE %s", o->name, a, a, o->name, w);
    sqlite3_free(a), sqlite3_free(w);
    if (change_end(ok)) t->g.row = t->g.to = t->total, t->g.top = t->total, say("A copy was added", false);
}

// ---- where a value points to
// ----------------------------------------------------------------------------------------------------
static int name_col(const struct dobj *o) {  // the column that says most about a row
    static const char *const N[] = { "name", "title", "label", "text", "description" };
    for (int i = 0; i < LEN(N); i++)
        if (db_col(o, N[i]) >= 0) return db_col(o, N[i]);
    for (int i = 0; i < o->nc; i++)
        if (texty(&o->c[i]) && !o->c[i].pk) return i;
    return -1;
}

static const char *points_to(const struct dcol *c, const struct cell *v) {  // "Jane Austen"
    static char o[200];
    struct dobj *t = c->to && v->t != SQLITE_NULL && !busy ? db_obj(&D, c->to) : NULL;
    int k = t ? name_col(t) : -1;
    *o = 0;
    if (k < 0) return o;
    char *lit = v->t == SQLITE_TEXT ? sqlite3_mprintf("%Q", v->s) : sqlite3_mprintf("%s", cell_line(v));
    char *s = db_str(&D, "SELECT \"%w\" FROM \"%w\" WHERE \"%w\" = %s", t->c[k].name, t->name, c->to_col, lit);
    snprintf(o, sizeof(o), "%s", s ? s : ""), free(s), sqlite3_free(lit);
    return o;
}

static void show_rows(const char *table, const char *col, const struct cell *v) {  // a table with only these rows
    struct tab *t = open_table(table, 0);
    char *f = v->t == SQLITE_TEXT ? sqlite3_mprintf("%s = %Q", sql_name(col), v->s)
        : v->t == SQLITE_NULL     ? sqlite3_mprintf("%s IS NULL", sql_name(col))
                                  : sqlite3_mprintf("%s = %s", sql_name(col), cell_line(v));
    snprintf(t->filter, sizeof(t->filter), "%s", f), sqlite3_free(f);
    t->stale = true, t->g.row = t->g.to = 0, t->g.top = 0;
}

// ---- one value, as large as it is
// ---------------------------------------------------------------------------------------------
static struct {
    struct edit ed;
    char at[600];  // what is shown
    char *b;
    int n, type;
    struct image *pic;
    char about[80];
    bool ready;
} V;

static void value_load(struct tab *t) {
    if (busy) return;
    struct dobj *o = db_obj(&D, t->name);
    char *w = o && t->total ? row_is(t, o, t->g.row) : NULL, at[600];
    const char *col = o && t->g.col < o->nc ? o->c[t->g.col].name : "";
    snprintf(at, sizeof(at), "%s|%s|%s|%d", t->name, w ? w : "-", col, sqlite3_total_changes(D.h));
    if (!strcmp(at, V.at)) return sqlite3_free(w);
    if (!V.ready) ed_init(&V.ed), V.ready = true, V.ed.nums = false;
    strcpy(V.at, at);
    free(V.b), V.b = NULL, V.n = 0, V.type = SQLITE_NULL, *V.about = 0;
    if (V.pic) image_free(V.pic), V.pic = NULL;
    sqlite3_stmt *st = NULL;
    char *q = w ? sqlite3_mprintf("SELECT \"%w\" FROM \"%w\" WHERE %s", col, o->name, w) : NULL;
    if (q && !sqlite3_prepare_v2(D.h, q, -1, &st, NULL) && sqlite3_step(st) == SQLITE_ROW) {
        V.type = sqlite3_column_type(st, 0);
        const void *p = V.type == SQLITE_BLOB ? sqlite3_column_blob(st, 0) : (const void *)sqlite3_column_text(st, 0);
        int n = sqlite3_column_bytes(st, 0);
        V.n = n;
        if (V.type == SQLITE_BLOB) snprintf(V.about, sizeof(V.about), "%s", size_str(n));
        if (V.type == SQLITE_BLOB && n > 8) {
            int w, h;  // made smaller while it is read: never larger than the panel
            bool rows = !memcmp(p, "\x89PNG", 4) || !memcmp(p, "\xFF\xD8", 2);
            if (image_size(p, n, &w, &h) && (rows || (i64)w * h < 3000000) &&
                (V.pic = image_decode_fit(p, n, 560, 560)))
                snprintf(V.about, sizeof(V.about), "Picture, %d × %d, %s", w, h, size_str(n));
        }
        if (V.type == SQLITE_BLOB && !V.pic) {  // its bytes
            char *o2;
            size_t l;
            FILE *f = open_memstream(&o2, &l);
            for (int i = 0; i < MIN(n, 4096); i += 8) {
                fprintf(f, "%05x  ", i);
                for (int k = 0; k < 8; k++) i + k < n ? fprintf(f, "%02x ", ((const u8 *)p)[i + k]) : fputs("   ", f);
                fputc(' ', f);
                for (int k = 0; k < 8 && i + k < n; k++)
                    fputc(isprint(((const u8 *)p)[i + k]) ? ((const u8 *)p)[i + k] : '.', f);
                fputc('\n', f);
            }
            if (n > 4096) fputs("…\n", f);
            fclose(f), V.b = o2;
        } else if (V.type != SQLITE_BLOB && V.type != SQLITE_NULL) {
            if (V.type == SQLITE_TEXT) {
                int chars = 0, lines = 1;
                for (int i = 0; i < n; i++)
                    chars += (((const u8 *)p)[i] & 0xC0) != 0x80, lines += ((const char *)p)[i] == '\n';
                snprintf(
                    V.about, sizeof(V.about), lines > 1 ? "%d characters, %d lines" : "%d characters", chars, lines);
            }
            V.b = strndup(p, MIN(n, 1 << 20));
        }
    }
    sqlite3_finalize(st), sqlite3_free(q), sqlite3_free(w);
    ed_set(&V.ed, V.b ? V.b : "", V.b ? strlen(V.b) : 0);
    V.ed.ro = V.type == SQLITE_BLOB || V.n > 1 << 20;
    V.ed.wrap = V.type != SQLITE_BLOB, V.ed.plain = V.type != SQLITE_BLOB;
    V.ed.lang = lang_by_id(V.type == SQLITE_TEXT && V.b && (*V.b == '{' || *V.b == '[') ? "json"
            : V.type == SQLITE_TEXT && V.b && *V.b == '<'                               ? "xml"
                                                                                        : "text");
}

static void value_panel(struct ui *u, struct rect r, struct tab *t) {
    struct dobj *o = db_obj(&D, t->name);
    if (!o || t->g.col >= o->nc) return;
    value_load(t);
    const struct dcol *c = &o->c[t->g.col];
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y, 1, r.h), T.line);
    r = inset2(r, 12, 10);
    struct rect h = cut_top(&r, 24);
    if (icon_button(u, cut_right(&h, 24), "close", "Close", B_GHOST)) O.value_on = false;
    text_in(u->c, h, 0, F_BOLD, T.fs + 1, c->name, T.text);
    char about[300];
    snprintf(about, sizeof(about), "%s%s%s", *c->type ? c->type : "any value", *V.about ? " · " : "", V.about);
    caption(u, cut_top(&r, 20), about, 0);
    cut_top(&r, 6);
    struct rect b = cut_bottom(&r, 30);
    cut_bottom(&r, 8);
    struct cell v = cell_now(t);
    if (c->to && v.t != SQLITE_NULL) {
        const char *l = points_to(c, &v);
        if (button(u, cut_bottom(&r, 30), sfmt("external|%s%s%s", c->to, *l ? ": " : "", l), B_LEFT))
            return show_rows(c->to, c->to_col, &v);
        cut_bottom(&r, 8);
    }
    bool can = o->kind == O_TABLE && !o->own && !c->made && !D.fixed && t->total;
    float w = (b.w - 12) / 3;
    bool news = !V.ed.ro && ed_dirty(&V.ed);
    if (button(u, R(b.x, b.y, w, b.h), "Apply", news && can ? B_PRIMARY : B_OFF) ||
        (news && can && ui_key(u, M_CTRL, KEY_ENTER))) {
        size_t n;
        char *s = ed_text(&V.ed, &n);
        if (change_begin(t))
            change_end(n || texty(c) ? store(t, t->g.row, t->g.row, t->g.col, SQLITE_TEXT, s, n)
                                     : store(t, t->g.row, t->g.row, t->g.col, SQLITE_NULL, NULL, 0));
        free(s);
    }
    if (button(u, R(b.x + w + 6, b.y, w, b.h), "NULL", can && V.type != SQLITE_NULL ? 0 : B_OFF)) clear_cells(t);
    static const char id[] = "value";
    struct rect mr = R(b.x + 2 * w + 12, b.y, w, b.h);
    if (button(u, mr, "file|File", 0)) menu_open_at(u, id, mr.x, mr.y - 70);
    int m = menu(u, id,
        can ? "upload:Read from a file…|download:Write to a file…"
            : "upload:!Read from a file…|download:Write to a file…");
    if (m == 0) ask_file(PK_BLOB_IN, false, "The contents of this field", "", NULL);
    if (m == 1)
        ask_file(PK_BLOB_OUT, true, "Write this value to a file",
            sfmt("%s.%s", c->name,
                V.pic                       ? "png"
                    : V.type == SQLITE_BLOB ? "bin"
                                            : "txt"),
            NULL);
    if (V.pic) {
        float k = MIN(1, MIN(r.w / V.pic->w, r.h / V.pic->h));
        draw_image(u->c, V.pic, center(r, V.pic->w * k, V.pic->h * k), 4, 1);
    } else if (V.type == SQLITE_NULL && !ed_dirty(&V.ed) && u->focus != ptr_id(u, &V.ed)) {
        round_fill(u->c, r, T.rad_s, T.field);
        text_in(u->c, R(r.x, r.y + r.h / 2 - 20, r.w, 20), A_CENTER, F_ITALIC, T.fs, "NULL: no value", T.faint);
        if (can && ui_hit(u, ptr_id(u, &V.type), r) & H_CLICK) u->focus = ptr_id(u, &V.ed);
    } else {
        V.ed.ro |= !can;
        round_fill(u->c, r, T.rad_s, T.field);
        ed_view(u, inset(r, 2), &V.ed);
    }
}

static void value_file(const char *path, bool in) {
    struct tab *t = T_();
    struct dobj *o = t && t->kind == T_TABLE ? db_obj(&D, t->name) : NULL;
    if (!o || !ready_()) return;
    if (in) {
        size_t n;
        char *b = read_file(path, &n);
        if (!b) return say(strerror(errno), true);
        if (n > 200 << 20) return free(b), say("This file is too large for a table", true);
        bool text_ = texty(&o->c[t->g.col]);
        if (change_begin(t))
            change_end(store(t, t->g.row, t->g.row, t->g.col, text_ ? SQLITE_TEXT : SQLITE_BLOB, b, n));
        free(b);
        return;
    }
    char *w = row_is(t, o, t->g.row),
         *q = w ? sqlite3_mprintf("SELECT \"%w\" FROM \"%w\" WHERE %s", o->c[t->g.col].name, o->name, w) : NULL;
    sqlite3_stmt *st = NULL;
    bool ok = q && !sqlite3_prepare_v2(D.h, q, -1, &st, NULL) && sqlite3_step(st) == SQLITE_ROW;
    if (ok) ok = !write_file(path, sqlite3_column_blob(st, 0), sqlite3_column_bytes(st, 0));
    sqlite3_finalize(st), sqlite3_free(q), sqlite3_free(w);
    say(ok ? sfmt("Written: %s", short_path(path)) : "This could not be written", !ok);
}

// ---- a row as a form
// ---------------------------------------------------------------------------------------------------------------
enum { FM = 2000 };
static struct {
    bool on;
    char table[200];
    i64 row;  // -1: a new one
    struct tab *t;
    int n, pick,
        start;  // pick: the column whose choices are shown, or -1; start: the field with the cursor at the beginning
    char (*f)[FM];
    u8 *how;  // 0 as it is, 1 this value, 2 NULL
    struct scroll sc, psc;
    char find[80], found[80];
    struct rows ch;
    struct rect at;
} F;

static void form_open(struct tab *t, i64 row) {
    struct dobj *o = db_obj(&D, t->name);
    if (!o || !can_change(o, -1) || !ready_()) return;
    if (row >= 0 && (row < t->first || row >= t->first + t->r.n)) return;
    free(F.f), free(F.how), rows_free(&F.ch);
    memset(&F, 0, sizeof(F));
    F.on = true, F.row = row, F.n = o->nc, F.pick = -1, F.t = t, win->ui.focus = 0;
    snprintf(F.table, sizeof(F.table), "%s", o->name);
    F.f = calloc(o->nc, FM), F.how = calloc(o->nc, 1);
    for (int i = 0; i < o->nc && row >= 0; i++) {
        struct cell c = rows_at(&t->r, row - t->first, i + t->hide);
        if (c.t == SQLITE_TEXT) snprintf(F.f[i], FM, "%s", c.s);
        else if (c.t != SQLITE_NULL) snprintf(F.f[i], FM, "%s", cell_line(&c));
        else F.how[i] = 3;  // it is NULL already
        if (c.t == SQLITE_BLOB || c.whole > c.n || (c.t == SQLITE_TEXT && memchr(c.s, '\n', c.n)))
            F.how[i] = 4;  // not here
    }
    // the cursor: in the field of the chosen cell, or in the first one of a new row that is not given by itself
    F.start = row >= 0 ? MIN(t->g.col, o->nc - 1) : 0;
    for (int i = 0; i < o->nc; i++) {
        struct dcol *c = &o->c[F.start];
        if (!c->made && F.how[F.start] != 4 && (row >= 0 || !c->pk || o->norow || !strcasestr(c->type, "int"))) break;
        F.start = (F.start + 1) % o->nc;
    }
    F.sc.y = F.sc.to = MAX(0, F.start * 58 - 116);
}

static bool form_save(void) {
    struct dobj *o = db_obj(&D, F.table);
    if (!o || !change_begin(F.row >= 0 ? F.t : NULL)) return false;
    bool ok = true;
    if (F.row >= 0) {
        for (int i = 0; ok && i < F.n; i++) {
            if (F.how[i] == 1) ok = put_typed(F.t, F.row, F.row, i, F.f[i]);
            if (F.how[i] == 2) ok = store(F.t, F.row, F.row, i, SQLITE_NULL, NULL, 0);
        }
        return change_end(ok);
    }
    char *a = sqlite3_mprintf(""), *v = sqlite3_mprintf("");
    for (int i = 0; i < F.n; i++) {
        if (!F.how[i] || (F.how[i] == 1 && !*F.f[i] && !texty(&o->c[i]))) continue;
        char *end;
        bool num = !*o->c[i].type && *F.f[i] && (strtod(F.f[i], &end), !*end);
        a = sqlite3_mprintf("%z%s\"%w\"", a, *a ? ", " : "", o->c[i].name);
        v = sqlite3_mprintf(F.how[i] == 2 ? "%z%sNULL" : num ? "%z%s%s" : "%z%s%Q", v, *v ? ", " : "", F.f[i]);
    }
    ok = *a ? db_do(&D, "INSERT INTO \"%w\" (%s) VALUES (%s)", o->name, a, v)
            : db_do(&D, "INSERT INTO \"%w\" DEFAULT VALUES", o->name);
    sqlite3_free(a), sqlite3_free(v);
    ok = change_end(ok);
    if (ok) F.t->g.row = F.t->g.to = F.t->total, F.t->g.top = F.t->total;
    return ok;
}

static void choices(struct dcol *c) {  // rows of the table that a column points to
    struct dobj *o = db_obj(&D, c->to);
    rows_free(&F.ch), snprintf(F.found, sizeof(F.found), "%s", F.find);
    int k = o ? name_col(o) : -1;
    if (!o || db_col(o, c->to_col) < 0) return;
    char *q = sqlite3_mprintf("SELECT \"%w\"%s%s%s FROM \"%w\"", c->to_col, k >= 0 ? ", " : "",
        k >= 0 ? sql_name(o->c[k].name) : "",
        o->nc > 2 && k >= 0 && k + 1 < o->nc ? sfmt(", %s", sql_name(o->c[k + 1].name)) : "", o->name);
    if (*F.find && k >= 0)
        q = sqlite3_mprintf(
            "%z WHERE \"%w\" LIKE '%%%q%%' OR \"%w\" LIKE '%q%%'", q, o->c[k].name, F.find, c->to_col, F.find);
    q = sqlite3_mprintf("%z ORDER BY %d LIMIT 200", q, k >= 0 ? 2 : 1);
    sqlite3_stmt *st = NULL;
    limit(1);
    if (!sqlite3_prepare_v2(D.h, q, -1, &st, NULL)) {
        rows_head(&F.ch, st);
        while (sqlite3_step(st) == SQLITE_ROW && rows_add(&F.ch, st, 1 << 18)) {}
    }
    sqlite3_finalize(st), sqlite3_free(q), limit(0);
}

static void form_view(struct ui *u) {
    struct dobj *o = db_obj(&D, F.table);
    if (!F.on || !o) return (void)(F.on = false);
    float all = o->nc * 58, h = MIN(all + 116, u->h - 40);
    struct rect r = modal(
        u, 560, h, F.row < 0 ? sfmt("New row in %s", o->name) : sfmt("Row %lld of %s", (long long)F.row + 1, o->name));
    struct rect b = cut_bottom(&r, 34);
    cut_bottom(&r, 10);
    struct rect in = scroll_begin(u, r, &F.sc);
    for (int i = 0; i < o->nc; i++) {
        struct dcol *c = &o->c[i];
        struct rect q = R(in.x, in.y + i * 58, in.w - 14, 52), l = cut_top(&q, 19);
        if (q.y > r.y + r.h || q.y + q.h < r.y) continue;
        float w = text(u->c, F_MED, T.fs, l.x + 2, l.y + 1, c->name, T.text);
        text_in(u->c, R(l.x + w + 12, l.y, l.w - w - 12, l.h), 0, F_REG, T.fs - 2,
            sfmt("%s%s%s", c->type, c->pk ? " · key" : "", c->need ? " · must not be empty" : ""), T.faint);
        if (c->made) {
            label(u, q, "computed from the other columns", 0);
            continue;
        }
        if (F.how[i] == 4) {
            caption(u, q, "Long texts and files: change them in the panel on the right (Ctrl+I)", 0);
            continue;
        }
        const char *hint = F.how[i] >= 2                                    ? "NULL"
            : F.row < 0 && c->dflt                                          ? sfmt("%s if left empty", c->dflt)
            : F.row < 0 && c->pk && strcasestr(c->type, "int") && !o->norow ? "given automatically"
                                                                            : "";
        struct rect n = cut_right(&q, 32), p = { 0 };
        cut_right(&q, 6);
        if (c->to) p = cut_right(&q, 32), cut_right(&q, 6);
        if (c->to && *F.f[i] && F.how[i] != 2) {
            struct cell v = { .t = SQLITE_TEXT, .s = F.f[i], .n = strlen(F.f[i]) };
            const char *is = points_to(c, &v);
            struct rect who = cut_right(&q, MIN(200, q.w / 2));
            text_in(u->c, R(who.x + 8, who.y, who.w - 8, who.h), 0, F_REG, T.fs, *is ? is : "not there",
                *is ? T.dim : T.bad);
        }
        if (textbox(u, q, F.f[i], FM, hint, i == F.start && F.pick < 0 ? E_FOCUS : 0) == 1) F.how[i] = 1;
        if (icon_button(u, inset2(n, 0, 0), "minus", "NULL: no value", F.how[i] == 2 || F.how[i] == 3 ? B_ON : B_GHOST))
            F.how[i] = 2, *F.f[i] = 0;
        if (c->to && icon_button(u, p, "search", sfmt("Choose from %s", c->to), 0))
            F.pick = i, F.at = p, *F.find = 0, F.psc = (struct scroll){ 0 }, choices(c);
    }
    scroll_end(u, r, &F.sc, all);
    bool more = false;
    if (button(u, cut_right(&b, 100), F.row < 0 ? "Add" : "Apply", B_PRIMARY) ||
        (F.pick < 0 && (ui_accept(u) || ui_key(u, M_CTRL, KEY_ENTER)))) {
        if (form_save()) F.on = false;
    }
    cut_right(&b, 8);
    if (F.row < 0 && button(u, cut_right(&b, 140), "Add and go on", 0)) more = form_save();
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || (F.pick < 0 && ui_key(u, 0, KEY_ESC))) F.on = false;
    if (F.pick >= 0 && F.pick < o->nc) {
        bool open = true;
        struct rect q = popover(u, F.at, 330, 300, &open), l;
        struct dcol *c = &o->c[F.pick];
        textbox(u, cut_top(&q, 30), F.find, sizeof(F.find), sfmt("Search in %s", c->to), E_FOCUS);
        if (strcmp(F.find, F.found)) choices(c);
        cut_top(&q, 6), l = scroll_begin(u, q, &F.psc);
        for (int i = 0; i < F.ch.n; i++) {
            struct rect e = R(l.x, l.y + i * 28, l.w - 10, 28);
            if (e.y > q.y + q.h || e.y + 28 < q.y) continue;
            struct cell k = rows_at(&F.ch, i, 0), n = rows_at(&F.ch, i, 1), x = rows_at(&F.ch, i, 2);
            NOTE("row\t%s", cell_line(&n));
            if (list_row(u, e, F.ch.mem + F.ch.at[i], false) & H_CLICK)
                snprintf(F.f[F.pick], FM, "%s", k.t == SQLITE_TEXT ? k.s : cell_line(&k)), F.how[F.pick] = 1,
                                                                                           open = false;
            text_in(u->c, R(e.x + 8, e.y, 50, e.h), A_LEFT, F_REG, T.fs - 1, cell_line(&k), T.faint);
            if (F.ch.ncol > 1) text_in(u->c, R(e.x + 62, e.y, e.w - 150, e.h), 0, F_REG, T.fs, cell_line(&n), T.text);
            if (F.ch.ncol > 2)
                text_in(u->c, R(e.x, e.y, e.w - 8, e.h), A_RIGHT, F_REG, T.fs - 1.5f,
                    x.t == SQLITE_NULL ? "" : cell_line(&x), T.dim);
        }
        if (!F.ch.n) text_in(u->c, q, A_CENTER, F_REG, T.fs, "Nothing found", T.dim);
        scroll_end(u, q, &F.psc, F.ch.n * 28);
        popover_end(u);
        if (!open) F.pick = -1, u->focus = 0, u->again = true;
    }
    modal_end(u);
    if (more) {
        struct tab *t = F.t;
        load(t), form_open(t, -1), say("Added. Here is the next one", false), u->focus = 0, u->again = true;
    }
    if (!F.on) u->focus = ptr_id(u, &F.t->g), u->again = true;
}

// ---- a table: its rows
// ------------------------------------------------------------------------------------------------------------------
static void copy_insert(struct tab *t) {  // the chosen rows as statements
    struct dobj *o = db_obj(&D, t->name);
    char *w = rows_are(t, o, MIN(t->g.row, t->g.to), MAX(t->g.row, t->g.to)), tmp[] = "/tmp/vectra-db-XXXXXX";
    if (!w) return;
    char *q = sqlite3_mprintf("SELECT * FROM \"%w\" WHERE %s", o->name, w);
    int fd = mkstemp(tmp);
    if (fd >= 0) close(fd);
    size_t n;
    char *b = db_export(&D, q, tmp, X_SQL, o->name) >= 0 ? read_file(tmp, &n) : NULL;
    if (b) clipboard_set(b, n), say("Copied as INSERT", false);
    else trouble();
    free(b), unlink(tmp), sqlite3_free(q), sqlite3_free(w);
}

static void sums(const struct tab *t, char *o, int size) {  // what the chosen numbers add up to
    i64 a = MIN(t->g.row, t->g.to), b = MAX(t->g.row, t->g.to);
    double sum = 0, lo = 0, hi = 0;
    int n = 0;
    *o = 0;
    if (a == b) return;
    int k = snprintf(o, size, "%lld rows", (long long)(b - a + 1));
    if (a < t->first || b >= t->first + t->r.n) return;
    for (i64 i = a; i <= b; i++) {
        struct cell c = rows_at(&t->r, i - t->first, t->g.col + t->hide);
        if (c.t != SQLITE_INTEGER && c.t != SQLITE_FLOAT) continue;
        sum += c.r, lo = n ? MIN(lo, c.r) : c.r, hi = n ? MAX(hi, c.r) : c.r, n++;
    }
    if (n) snprintf(o + k, size - k, "  ·  sum %.12g  ·  average %.6g  ·  %.8g to %.8g", sum, sum / n, lo, hi);
}

static void data_view(struct ui *u, struct rect r, struct rect bar, struct tab *t) {
    struct dobj *o = db_obj(&D, t->name);
    bool table = o->kind == O_TABLE && !o->own;
    u64 gid = ptr_id(u, &t->g);
    if (t->typed && u->t > t->typed + 0.22) t->typed = 0, t->stale = true, t->g.top = 0, t->g.row = t->g.to = 0;
    if (t->typed) ui_wake(u, 0.23);
    if (t->stale) load(t);
    if (!u->focus && !u->top_layer && !E.t) u->focus = gid;  // the arrow keys work at once
    struct rect foot = cut_bottom(&r, 27), v = O.value_on ? cut_right(&r, MIN(O.value, r.w * 0.6f)) : R(0, 0, 0, 0);
    // tools
    static const char more[] = "table more";
    struct rect mb = cut_right(&bar, 32);
    if (icon_button(u, mb, "more", "More", 0)) menu_open_at(u, more, mb.x - 170, mb.y + 36);
    cut_right(&bar, 6);
    if (icon_button(u, cut_right(&bar, 32), "info", "The whole value (Ctrl+I)", O.value_on ? B_ON : 0) ||
        ui_key(u, M_CTRL, 'I'))
        O.value_on ^= 1;
    cut_right(&bar, 6);
    if (table) {
        if (icon_button(
                u, cut_right(&bar, 32), "trash", "Delete the chosen rows (Ctrl+Del)", t->total && !busy ? 0 : B_OFF))
            drop_a = MIN(t->g.row, t->g.to), drop_b = MAX(t->g.row, t->g.to), drop_ask = true;
        cut_right(&bar, 6);
        if (button(u, cut_right(&bar, 82), "plus|Row", 0) || (u->focus == gid && ui_key(u, 0, KEY_INSERT)))
            form_open(t, -1);
        cut_right(&bar, 10);
    }
    static const char fid[] = "filter";
    if (ui_key(u, M_CTRL, 'F')) u->focus = ptr_id(u, t->filter);
    struct rect fr = R(bar.x + 12, bar.y, MIN(bar.w - 12, 460), bar.h);
    if (*t->filter && icon_button(u, inset(cut_right(&fr, 32), 3), "close", "Show everything", B_GHOST))
        *t->filter = 0, t->stale = true, u->focus = gid, u->again = true;
    if (fr.w > 90) {
        int e = textbox(u, fr, t->filter, sizeof(t->filter),
            fr.w > 330 ? "Find a word, or a condition such as price > 10" : "Filter", 0);
        if (e == 1) t->typed = u->t, ui_wake(u, 0.23);
        if (e == 2) t->typed = 0.001, u->again = true, u->focus = gid;
    }
    (void)fid;
    // the rows
    float rh = row_h();
    double page = MAX(1, (r.h - rh - 25) / rh);
    if (!t->r.ncol)
        empty_state(u, r, "warning", "This cannot be shown",
            *t->why    ? plain(t->why)
                : busy ? "Something is still running"
                       : "Nothing here");
    else {
        int what = sheet(u, r, &t->g, &t->r, t->first, t->total, t->hide, t->sort, t->desc);
        if (!t->total)
            text_in(u->c, R(r.x, r.y + 70, r.w, 24), A_CENTER, F_REG, T.fs,
                *t->filter  ? "No row fits"
                    : table ? "Empty. “Row” adds the first one"
                            : "Empty",
                T.dim);
        if (!shown_(t, page) && t->asked != t->g.top && !busy) load(t), u->again = true;
        bool keys = u->focus == gid && !E.t;
        if (what & 0x100) {
            edit_end();
            if (what & 0x200) t->g.col = MIN(t->g.col + 1, o->nc - 1);
            else if (u->key == KEY_ENTER && t->g.row + 1 < t->total) t->g.to = ++t->g.row;
            u->again = true;
        } else if (what == GR_EDIT) edit_begin(t, 0), u->again = true;
        else if (what == GR_TYPE) edit_begin(t, u->ch), u->again = true;
        else if (what == GR_MENU) menu_open(u, &t->g);
        else if (what == GR_SORT && !busy) {
            if (t->sort != t->g.col) t->sort = t->g.col, t->desc = false;
            else if (!t->desc) t->desc = true;
            else t->sort = -1, t->desc = false;
            t->stale = u->again = true;
        }
        if (keys && t->total) {
            if (ui_key(u, M_CTRL, 'C')) copy_rows(&t->g, &t->r, t->first, t->hide, false);
            if (ui_key(u, 0, KEY_DELETE)) clear_cells(t);
            if (ui_key(u, M_CTRL, KEY_DELETE))
                drop_a = MIN(t->g.row, t->g.to), drop_b = MAX(t->g.row, t->g.to), drop_ask = true;
            if (ui_key(u, M_CTRL, 'E')) form_open(t, t->g.row);
            if (ui_key(u, M_CTRL, 'D')) copy_row(t);
        }
        if (keys && ui_key(u, M_CTRL, 'V')) paste_cells(t);
    }
    if (ui_key(u, 0, KEY_F5)) all_stale(), u->again = true;
    // the menu of a cell: what it offers depends on where the row points to and what points to it
    char *items;
    size_t len;
    int act[40], n = 0;
    struct cell c = cell_now(t);
    struct {
        const char *table, *col;
        int from;
    } back[6];
    int nb = 0;
    FILE *f = open_memstream(&items, &len);
#define ITEM(a, ...) (act[n++] = (a), fprintf(f, "%s", n > 1 ? "|" : ""), fprintf(f, __VA_ARGS__))
    if (table)
        ITEM(0, "edit:Change\tEnter"), ITEM(1, "minus:Set to NULL\tDel"), ITEM(2, "list:As a form…\tCtrl+E"),
            ITEM(-1, "-");
    ITEM(3, "copy:Copy\tCtrl+C"), ITEM(4, "copy:Copy with headings");
    if (table) ITEM(5, "code:Copy as INSERT"), ITEM(6, "paste:Paste\tCtrl+V");
    ITEM(-1, "-"), ITEM(7, "filter:Only rows with this value");
    if (t->g.col < o->nc && o->c[t->g.col].to && c.t != SQLITE_NULL)
        ITEM(8, "external:Show it in %s", o->c[t->g.col].to);
    for (int i = 0; i < D.n && nb < LEN(back) && table; i++)
        for (int k = 0; k < D.o[i].nc && nb < LEN(back); k++) {
            struct dcol *q = &D.o[i].c[k];
            int from = q->to && !strcasecmp(q->to, o->name) ? db_col(o, q->to_col) : -1;
            if (from < 0) continue;
            back[nb].table = D.o[i].name, back[nb].col = q->name, back[nb].from = from;
            ITEM(20 + nb++, "link:Rows of %s for it", D.o[i].name);
        }
    if (table)
        ITEM(-1, "-"), ITEM(9, "copy:Duplicate the row\tCtrl+D"),
            ITEM(10, "trash:Delete %s\tCtrl+Del", t->g.row != t->g.to ? "the rows" : "the row");
    fclose(f);
    int m = menu(u, &t->g, items);
    m = m >= 0 && m < n ? act[m] : -1;
    if (m == 0) edit_begin(t, 0);
    if (m == 1) clear_cells(t);
    if (m == 2) form_open(t, t->g.row);
    if (m == 3 || m == 4) copy_rows(&t->g, &t->r, t->first, t->hide, m == 4);
    if (m == 5) copy_insert(t);
    if (m == 6) paste_cells(t);
    if (m == 9) copy_row(t);
    if (m == 10) drop_a = MIN(t->g.row, t->g.to), drop_b = MAX(t->g.row, t->g.to), drop_ask = true;
    free(items);
    if (m == 7 || m == 8 || m >= 20) {  // these change what is shown; c points into it
        char col[200], tb[200], keep[420];
        snprintf(tb, sizeof(tb), "%s", m == 7 ? o->name : m == 8 ? o->c[t->g.col].to : back[m - 20].table);
        snprintf(col, sizeof(col), "%s",
            m == 7       ? o->c[t->g.col].name
                : m == 8 ? o->c[t->g.col].to_col
                         : back[m - 20].col);
        if (m >= 20) c = rows_at(&t->r, t->g.row - t->first, back[m - 20].from + t->hide);
        if (c.t == SQLITE_TEXT) snprintf(keep, sizeof(keep), "%s", c.s), c.s = keep;
        if (c.t == SQLITE_BLOB || c.whole > c.n) say("This value is too long for a filter", true);
        else show_rows(tb, col, &c);
        u->again = true;
        return;
    }
    m = menu(u, more,
        table ? "upload:Import CSV into it…|download:Export…|terminal:Open as a query|refresh:Read again\tF5"
              : "upload:!Import CSV into it…|download:Export…|terminal:Open as a query|refresh:Read again\tF5");
    char *q = m == 1 || m == 2 ? select_of(t, true) : NULL;
    if (m == 0) ask_file(PK_CSV, false, sfmt("Rows for %s", o->name), "", "csv tsv txt");
    if (m == 1 && q) export_(q, o->name);
    if (m == 2 && q) open_query(q), run_soon = true;
    if (m == 3) all_stale();
    sqlite3_free(q);
    if (ntab == 0 || T_() != t) return;
    // below
    fill(u->c, foot, T.side), fill(u->c, R(foot.x, foot.y, foot.w, 1), T.line);
    foot = inset2(foot, 12, 0);
    char s[300];
    if (t->bad) snprintf(s, sizeof(s), "%s", plain(t->why));
    else {
        int k = snprintf(s, sizeof(s),
            t->guess            ? "about %lld rows"
                : t->total == 1 ? "%lld row"
                                : "%lld rows",
            (long long)t->total);
        if (*t->filter) snprintf(s + k, sizeof(s) - k, t->where ? " meet the condition" : " contain “%s”", t->filter);
        else if (t->sort >= 0) snprintf(s + k, sizeof(s) - k, ", by %s", o->c[MIN(t->sort, o->nc - 1)].name);
    }
    float w = text_in(u->c, foot, 0, F_REG, T.fs - 1, s, t->bad ? T.bad : T.dim);
    sums(t, s, sizeof(s));
    if (!*s && t->g.col < o->nc && o->c[t->g.col].to) {
        c = cell_now(t);
        const char *is = points_to(&o->c[t->g.col], &c);
        if (*is) snprintf(s, sizeof(s), "%s in %s: %s", cell_line(&c), o->c[t->g.col].to, is);
    }
    text_in(u->c, R(foot.x + w + 24, foot.y, foot.w - w - 24, foot.h), A_RIGHT, F_REG, T.fs - 1, s, T.text);
    if (O.value_on) {
        float at = u->w - O.value;
        value_panel(u, v, t);
        splitter(u, R(0, v.y, u->w, v.h), &at, u->w - 620, u->w - 220, true);
        O.value = u->w - at;
    }
}

// ---- a table: its shape
// -------------------------------------------------------------------------------------------------------------------
static bool ddl(const char *done, const char *f, ...) {
    va_list a;
    va_start(a, f);
    char *q = sqlite3_vmprintf(f, a);
    va_end(a);
    bool ok = change_begin(NULL) && change_end(db_script(&D, q));
    if (ok) look_again(), say(done, false);
    sqlite3_free(q);
    return ok;
}

static struct {
    int what;  // 1 rename a table, 2 rename a column, 3 drop, 4 empty, 5 drop a column
    char name[200], col[200], text[200];
    int kind;
} A;

static struct {  // a table or a column that is being made
    int on;      // 1 a table, 2 a column for `table`
    char name[100], table[200];
    int n, focus;
    struct draft {
        char name[80], dflt[80];
        int type, pk, need, uniq, to;
    } c[60];
    struct scroll sc;
    struct edit ed;
    bool ready;
} N;
static const char *const TYPE[] = { "INTEGER", "TEXT", "REAL", "NUMERIC", "DATE", "DATETIME", "BOOLEAN", "BLOB" };
#define TYPES "Whole number|Text|Decimal number|Number|Date|Date and time|Yes or no|File"

static struct {  // a table that is being changed as SQL
    bool on, sure;
    char table[200], lost[300];
    struct edit ed;
    bool ready;
    char *create, *cols;
} S;

static struct {  // an index that is being made
    bool on;
    char table[200], name[200];
    int uniq, n, order[16];
    bool named;
    struct scroll sc;
} I;

static void table_new(void) {
    if (!ready_()) return;
    memset(&N.c, 0, sizeof(N.c));
    N.on = 1, *N.name = 0, N.n = 3, N.focus = -1, win->ui.focus = 0;
    strcpy(N.c[0].name, "id"), N.c[0].pk = 1;
    N.c[1].type = N.c[2].type = 1;
}

static void sql_change(const char *table) {
    struct dobj *o = db_obj(&D, table);
    if (!o || !ready_() || !can_change(o, -1)) return;
    if (strncasecmp(o->sql, "CREATE TABLE", 12)) return say("Tables of this kind cannot be changed", true);
    if (!S.ready) ed_init(&S.ed), S.ready = S.ed.wrap = true;
    S.on = true, S.sure = false, S.ed.lang = lang_by_id("sql"), S.ed.nums = S.ed.code = true;
    snprintf(S.table, sizeof(S.table), "%s", o->name);
    ed_set(&S.ed, o->sql, strlen(o->sql));
}

static bool bar_tool(
    struct ui *u, struct rect *bar, float w, const char *label, bool slim) {  // in narrow windows only its picture
    char ic[20];
    snprintf(ic, sizeof(ic), "%.*s", (int)strcspn(label, "|"), label);
    struct rect r = cut_right(bar, slim ? 32 : w);
    cut_right(bar, 6);
    return slim ? icon_button(u, r, ic, label + strcspn(label, "|") + 1, 0) : button(u, r, label, 0);
}

static void shape_view(struct ui *u, struct rect r, struct rect bar, struct tab *t) {
    struct dobj *o = db_obj(&D, t->name);
    bool table = o->kind == O_TABLE && !o->own && !D.fixed, slim = bar.w < 350;
    if (table) {
        if (bar_tool(u, &bar, 142, "code|Change as SQL", slim)) sql_change(o->name);
        if (bar_tool(u, &bar, 86, slim ? "zap|Index" : "plus|Index", slim)) {
            I.on = true, I.n = I.uniq = I.named = 0, *I.name = 0, I.sc = (struct scroll){ 0 };
            snprintf(I.table, sizeof(I.table), "%s", o->name);
        }
        if (bar_tool(u, &bar, 98, "plus|Column", slim)) {
            memset(&N.c, 0, sizeof(N.c)), N.on = 2, N.n = 1, N.c[0].type = 1, N.focus = 0, u->focus = 0;
            snprintf(N.table, sizeof(N.table), "%s", o->name);
        }
    }
    r = inset2(r, 18, 4);
    struct rect in = scroll_begin(u, r, &t->ed.sc);
    float y = in.y, w = in.w - 14, x1 = in.x + 34, x2 = in.x + w * 0.30f, x3 = in.x + w * 0.46f, x4 = in.x + w * 0.62f,
          x5 = in.x + w * 0.76f, xe = in.x + w - 64;
    const char *H[] = { "Column", "Type", "Rules", "If left empty", "Points to" };
    float X
    [] = { x1, x2, x3, x4, x5, xe };
    for (int i = 0; i < 5; i++) text_in(u->c, R(X[i], y, X[i + 1] - X[i] - 8, 26), 0, F_BOLD, T.fs - 1, H[i], T.dim);
    y += 28;
    for (int i = 0; i < o->nc; i++, y += 34) {
        struct dcol *c = &o->c[i];
        struct rect q = R(in.x, y, w, 34);
        NOTE("row\t%s", c->name);
        int h = list_row(u, q, c, false);
        icon(u->c,
            c->pk                             ? "key"
                : c->to                       ? "link"
                : strcasestr(c->type, "blob") ? "file"
                : texty(c)                    ? "text"
                : strcasestr(c->type, "date") ? "calendar"
                                              : "hash",
            R(in.x + 8, y + 9, 16, 16),
            c->pk       ? T.warn
                : c->to ? T.accent
                        : T.faint);
        text_in(u->c, R(x1, y, x2 - x1 - 8, 34), 0, F_MED, T.fs, c->name, T.text);
        text_in(u->c, R(x2, y, x3 - x2 - 8, 34), 0, F_REG, T.fs, *c->type ? c->type : "any", T.dim);
        text_in(u->c, R(x3, y, x4 - x3 - 8, 34), 0, F_REG, T.fs,
            sfmt("%s%s%s%s", c->pk ? "primary key" : "", c->need ? c->pk ? ", not empty" : "not empty" : "",
                c->uniq ? c->need || c->pk ? ", unique" : "unique" : "", c->made ? "computed" : ""),
            T.dim);
        text_in(u->c, R(x4, y, x5 - x4 - 8, 34), 0, F_MONO, T.fs - 1, c->dflt ? c->dflt : "", T.dim);
        if (c->to) {
            struct rect l =
                R(x5 - 8, y + 3, MIN(xe - x5, text_w(F_MED, T.fs, sfmt("%s.%s", c->to, c->to_col)) + 28), 28);
            if (button(u, l, sfmt("%s.%s", c->to, c->to_col), B_GHOST | B_LEFT)) {
                open_table(c->to, 1), u->again = true;
                scroll_end(u, r, &t->ed.sc, 100);
                return;
            }
        }
        if (table && (h & H_HOVER || u->w > 1000)) {
            if (icon_button(u, R(xe, y + 3, 28, 28), "edit", "Rename", B_GHOST)) {
                A.what = 2, snprintf(A.name, sizeof(A.name), "%s", o->name),
                snprintf(A.col, sizeof(A.col), "%s", c->name), strcpy(A.text, A.col);
            }
            if (icon_button(u, R(xe + 30, y + 3, 28, 28), "trash", "Remove this column", B_GHOST))
                A.what = 5, snprintf(A.name, sizeof(A.name), "%s", o->name),
                snprintf(A.col, sizeof(A.col), "%s", c->name);
        }
    }
    for (int kind = O_INDEX; kind <= O_TRIGGER; kind++) {
        int n = 0;
        for (int i = 0; i < D.n; i++) {
            struct dobj *x = &D.o[i];
            if (x->kind != kind || strcasecmp(x->of, o->name)) continue;
            if (!n++)
                y += 20,
                    text_in(u->c, R(x1 - 26, y, 300, 24), 0, F_BOLD, T.fs + 1, kind == O_INDEX ? "Indexes" : "Triggers",
                        T.text),
                    y += 28;
            struct rect q = R(in.x, y, w, 34);
            NOTE("row\t%s", x->name);
            list_row(u, q, x, false);
            const char *on = strcasestr(x->sql, " ON "), *cols = on ? strchr(on, '(') : NULL;
            icon(u->c, kind == O_INDEX ? "zap" : "play", R(in.x + 8, y + 9, 16, 16), T.faint);
            text_in(u->c, R(x1, y, x3 - x1 - 8, 34), 0, F_MED, T.fs, x->name, T.text);
            text_in(u->c, R(x3, y, xe - x3 - 8, 34), 0, F_REG, T.fs,
                kind == O_INDEX ? cols ? sfmt("%s%s", strcasestr(x->sql, "CREATE UNIQUE") ? "unique " : "", cols)
                                       : "made by a rule of the table"
                                : sfmt("%.*s", (int)strcspn(x->sql + MIN(strlen(x->sql), 15 + strlen(x->name)), "\n"),
                                      x->sql + MIN(strlen(x->sql), 15 + strlen(x->name))),
                T.dim);
            if (table && *x->sql && icon_button(u, R(xe + 30, y + 3, 28, 28), "trash", "Remove", B_GHOST))
                A.what = 3, A.kind = x->kind, snprintf(A.name, sizeof(A.name), "%s", x->name);
            y += 34;
        }
        if (!n && kind == O_INDEX && o->kind == O_TABLE)
            y += 20,
                text_wrap(u->c, R(x1 - 26, y, w - 40, 60), 0, F_REG, T.fs,
                    "No index. An index makes searching in a large table fast, for the columns it contains.", T.faint),
                y += 40;
    }
    scroll_end(u, r, &t->ed.sc, y - in.y + 20);
}

// ---- making and changing tables
// -----------------------------------------------------------------------------------------------------------
static bool bare(const char *s) {  // a default value that is written without quotes
    char *e;
    if (*s == '(' || !strcasecmp(s, "NULL") || !strcasecmp(s, "TRUE") || !strcasecmp(s, "FALSE") ||
        !strncasecmp(s, "CURRENT_", 8))
        return true;
    return *s && (strtod(s, &e), !*e);
}

static const char *target(int k) {  // the k-th table that a column can point to
    for (int i = 0; i < D.n; i++)
        if (D.o[i].kind == O_TABLE && !D.o[i].own && !--k) return D.o[i].name;
    return NULL;
}

static char *col_sql(const struct draft *c, bool alone) {
    char *s = sqlite3_mprintf("%s %s", sql_name(c->name), TYPE[c->type]);
    if (c->pk && alone) s = sqlite3_mprintf("%z PRIMARY KEY", s);
    if (c->need) s = sqlite3_mprintf("%z NOT NULL", s);
    if (c->uniq && !(c->pk && alone)) s = sqlite3_mprintf("%z UNIQUE", s);
    if (*c->dflt) s = sqlite3_mprintf(bare(c->dflt) ? "%z DEFAULT %s" : "%z DEFAULT %Q", s, c->dflt);
    const char *t = c->to ? target(c->to) : NULL;
    if (t) {
        struct dobj *o = db_obj(&D, t);
        const char *k = NULL;
        for (int i = 0; i < o->nc && !k; i++)
            if (o->c[i].pk) k = o->c[i].name;
        s = k ? sqlite3_mprintf("%z REFERENCES %s(%s)", s, sql_name(t), sql_name(k))
              : sqlite3_mprintf("%z REFERENCES %s", s, sql_name(t));
    }
    return s;
}

static char *table_sql(void) {
    int pks = 0, n = 0;
    for (int i = 0; i < N.n; i++) pks += N.c[i].pk && *N.c[i].name;
    char *s = sqlite3_mprintf("CREATE TABLE %s (", *N.name ? sql_name(N.name) : "…");
    for (int i = 0; i < N.n; i++)
        if (*N.c[i].name) s = sqlite3_mprintf("%z%s\n  %z", s, n++ ? "," : "", col_sql(&N.c[i], pks == 1));
    if (pks > 1) {
        s = sqlite3_mprintf("%z,\n  PRIMARY KEY (", s);
        for (int i = 0, k = 0; i < N.n; i++)
            if (N.c[i].pk && *N.c[i].name) s = sqlite3_mprintf("%z%s%s", s, k++ ? ", " : "", sql_name(N.c[i].name));
        s = sqlite3_mprintf("%z)", s);
    }
    return sqlite3_mprintf("%z\n);", s);
}

static void draft_view(struct ui *u) {
    bool one = N.on == 2;
    struct rect r = modal(u, MIN(900, u->w - 20), one ? 210 : MIN(600, u->h - 30),
                    one ? sfmt("New column for %s", N.table) : "New table"),
                b = cut_bottom(&r, 34);
    cut_bottom(&r, 10);
    if (!one) {
        struct rect h = cut_top(&r, 34);
        textbox(u, cut_left(&h, 300), N.name, sizeof(N.name), "Name of the table, for example books",
            N.focus < 0 ? E_FOCUS : 0);
        cut_top(&r, 10);
        if (!N.ready) ed_init(&N.ed), N.ready = true;
        struct rect q = cut_bottom(&r, MIN(170, r.h * 0.4f));
        char *s = table_sql();
        size_t n;
        char *was = ed_text(&N.ed, &n);
        if (strcmp(s, was)) ed_set(&N.ed, s, strlen(s));
        N.ed.lang = lang_by_id("sql"), N.ed.ro = N.ed.code = true;
        free(was), sqlite3_free(s);
        round_fill(u->c, q, T.rad_s, T.field), ed_view(u, inset(q, 4), &N.ed);
        cut_bottom(&r, 10);
    }
    struct rect h = cut_top(&r, 22);
    float w = r.w - 14, X
    [8] = { 0, w * 0.21f, w * 0.40f, w * 0.40f + 44, w * 0.40f + 104, w * 0.40f + 164, w * 0.76f, w - 28 };
    static const char *const H[] = { "Column", "Holds", "Key", "Needed", "Unique", "If left empty", "Points to" };
    for (int i = 0; i < 7; i++)
        if (!(one && (i == 2 || i == 4)))
            text_in(u->c, R(h.x + X[i] + 2, h.y, X[i + 1] - X[i] - 4, h.h), 0, F_BOLD, T.fs - 1.5f, H[i], T.dim);
    char tables[2000] = "–";
    for (int k = 1; target(k) && strlen(tables) < sizeof(tables) - 220; k++)
        strcat(tables, "|"), strcat(tables, target(k));
    struct rect in = scroll_begin(u, r, &N.sc);
    int drop = -1;
    for (int i = 0; i < N.n; i++) {
        struct draft *c = &N.c[i];
        struct rect q = R(in.x, in.y + i * 38, w, 32);
        if (q.y > r.y + r.h || q.y + 38 < r.y) continue;
#define PLACE(k) R(q.x + X[k], q.y, X[(k) + 1] - X[k] - 6, q.h)
        textbox(u, PLACE(0), c->name, sizeof(c->name), i || one ? "name" : "id", N.focus == i ? E_FOCUS : 0);
        dropdown(u, PLACE(1), TYPES, &c->type);
        if (!one && checkbox(u, PLACE(2), "", &c->pk) && c->pk) c->need = 0;
        checkbox(u, PLACE(3), "", &c->need);
        if (!one) checkbox(u, PLACE(4), "", &c->uniq);
        textbox(u, PLACE(5), c->dflt, sizeof(c->dflt), c->need && one ? "a value is needed" : "NULL", 0);
        dropdown(u, PLACE(6), tables, &c->to);
        if (!one && icon_button(u, R(q.x + X[7], q.y + 2, 28, 28), "close", "Remove", B_GHOST)) drop = i;
    }
    if (!one &&
        button(u, R(in.x, in.y + N.n * 38 + 2, 130, 30), "plus|Column", N.n < LEN(N.c) ? B_SMALL : B_OFF | B_SMALL))
        N.c[N.n] = (struct draft){ .type = 1 }, N.focus = N.n++, u->focus = 0;
    scroll_end(u, r, &N.sc, N.n * 38 + (one ? 0 : 40));
    if (drop >= 0) memmove(N.c + drop, N.c + drop + 1, (--N.n - drop) * sizeof(N.c[0])), u->again = true;
    int cols = 0;
    for (int i = 0; i < N.n; i++) cols += *N.c[i].name != 0;
    bool can = cols && (one || *N.name);
    if ((button(u, cut_right(&b, 120), one ? "Add" : "Make it", can ? B_PRIMARY : B_OFF) || (can && ui_accept(u))) &&
        can) {
        char *s = one ? col_sql(N.c, false) : table_sql();
        if (ddl(one ? "The column was added" : "The table is ready",
                one ? "ALTER TABLE \"%w\" ADD COLUMN %s" : "%.0s%s", N.table, s)) {
            if (!one) open_table(N.name, 0);
            N.on = 0, u->focus = 0;
        }
        sqlite3_free(s);
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) N.on = 0, u->focus = 0;
    modal_end(u);
}

// The text without its beginning, "CREATE TABLE name"; the new one is made beside the old one, the rows move over.
static void sql_apply(void) {
    size_t n;
    char *s = ed_text(&S.ed, &n), *p = s, q = 0;
    for (; *p && (q || *p != '('); p++) {
        if (q ? *p == (q == '[' ? ']' : q) : strchr("\"'`[", *p) != NULL) q = q ? 0 : *p;
    }
    struct dobj *o = db_obj(&D, S.table);
    if (!*p || strncasecmp(s + strspn(s, " \t\n"), "CREATE TABLE", 12) || !o)
        return free(s), say("This has to begin with CREATE TABLE name (", true);
    for (char *e = p + strlen(p); e > p && (isspace((u8)e[-1]) || e[-1] == ';');) *--e = 0;
    sqlite3_free(S.create), sqlite3_free(S.cols);
    S.create = sqlite3_mprintf("CREATE TABLE \"vectra_new\" %s;", p), S.cols = sqlite3_mprintf(""), *S.lost = 0;
    free(s);
    struct db m = { 0 };  // tried in an empty database first
    if (!db_open(&m, ":memory:")) return;
    db_do(&m, "PRAGMA foreign_keys = OFF");
    if (!db_script(&m, S.create)) return say(plain(m.err), true), db_close(&m);
    db_look(&m);
    struct dobj *f = db_obj(&m, "vectra_new");
    for (int i = 0; f && i < o->nc; i++) {
        int k = db_col(f, o->c[i].name);
        if (k >= 0 && !f->c[k].made && !o->c[i].made)
            S.cols = sqlite3_mprintf("%z%s\"%w\"", S.cols, *S.cols ? ", " : "", o->c[i].name);
        else if (k < 0 && strlen(S.lost) < 200)
            sprintf(S.lost + strlen(S.lost), "%s%.80s", *S.lost ? ", " : "", o->c[i].name);
    }
    db_close(&m);
    if (!*S.cols) return say("None of the columns would be left", true);
    S.sure = true;
}

static void sql_view(struct ui *u) {
    struct rect r = modal(u, MIN(760, u->w - 20), MIN(520, u->h - 30), sfmt("Change %s", S.table)),
                b = cut_bottom(&r, 34);
    cut_bottom(&r, 10);
    text_wrap(u->c, cut_top(&r, 40), 0, F_REG, T.fs,
        "Change the columns and rules here. The rows move over by the names of the columns; indexes and triggers stay.",
        T.dim);
    if (!u->focus) u->focus = ptr_id(u, &S.ed);
    round_fill(u->c, r, T.rad_s, T.field), ed_view(u, inset(r, 4), &S.ed);
    if (button(u, cut_right(&b, 110), "Change it", ed_dirty(&S.ed) ? B_PRIMARY : B_OFF) ||
        (ed_dirty(&S.ed) && !S.sure && ui_key(u, M_CTRL, KEY_ENTER)))
        sql_apply();
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || (!S.sure && ui_key(u, 0, KEY_ESC))) S.on = false;
    if (S.sure) {
        int k = confirm(u, "Change the table?",
            *S.lost
                ? sfmt(
                      "These columns disappear with everything in them: %s. This is saved at once%s and cannot be taken back.",
                      S.lost, db_open_changes(&D) ? ", with all your other changes," : "")
                : sfmt("This is saved at once%s and cannot be taken back.",
                      db_open_changes(&D) ? ", with all your other changes," : ""),
            "Change it", "Cancel", *S.lost ? B_DANGER : 0);
        if (k) S.sure = false;
        if (k == 1 && ready_()) {
            if (!db_end(&D, true)) trouble();
            else if (db_rebuild(&D, S.table, S.create, S.cols, S.cols))
                S.on = false, look_again(), say("Changed", false);
            else trouble();
        }
    }
    modal_end(u);
}

static void index_view(struct ui *u) {
    struct dobj *o = db_obj(&D, I.table);
    if (!o) return (void)(I.on = false);
    struct rect r = modal(u, 440, MIN(230 + o->nc * 30, u->h - 30), sfmt("New index for %s", o->name)),
                b = cut_bottom(&r, 34);
    cut_bottom(&r, 10);
    if (!I.named) {
        int k = snprintf(I.name, sizeof(I.name), "%s_by", o->name);
        for (int i = 0; i < I.n && k < 150; i++)
            k += snprintf(I.name + k, sizeof(I.name) - k, "_%s", o->c[I.order[i]].name);
    }
    if (textbox(u, cut_top(&r, 34), I.name, sizeof(I.name), "Name", 0) == 1) I.named = true;
    cut_top(&r, 8);
    checkbox(u, cut_top(&r, 26), "Each value may exist only once", &I.uniq);
    caption(u, cut_top(&r, 24), "Columns, in the order in which you choose them", 0);
    struct rect in = scroll_begin(u, r, &I.sc);
    for (int i = 0; i < o->nc; i++) {
        int at = -1, on;
        for (int k = 0; k < I.n; k++)
            if (I.order[k] == i) at = k;
        on = at >= 0;
        if (checkbox(u, R(in.x + 2, in.y + i * 30, in.w - 60, 28), o->c[i].name, &on)) {
            if (on && I.n < LEN(I.order)) I.order[I.n++] = i;
            else if (at >= 0) memmove(I.order + at, I.order + at + 1, (--I.n - at) * sizeof(int));
        }
        if (at >= 0)
            text_in(u->c, R(in.x, in.y + i * 30, in.w - 14, 28), A_RIGHT, F_BOLD, T.fs, sfmt("%d", at + 1), T.accent);
    }
    scroll_end(u, r, &I.sc, o->nc * 30);
    if (button(u, cut_right(&b, 100), "Make it", I.n && *I.name ? B_PRIMARY : B_OFF)) {
        char *q = sqlite3_mprintf("");
        for (int i = 0; i < I.n; i++) q = sqlite3_mprintf("%z%s%s", q, i ? ", " : "", sql_name(o->c[I.order[i]].name));
        if (ddl("The index is ready", "CREATE %sINDEX %s ON %s (%s)", I.uniq ? "UNIQUE " : "", sql_name(I.name),
                sql_name(o->name), q))
            I.on = false;
        sqlite3_free(q);
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) I.on = false;
    modal_end(u);
}

static const char *const KINDS[] = { "table", "view", "index", "trigger" };
static void ask_view(struct ui *u) {  // questions about one thing
    if (A.what == 1 || A.what == 2) {
        int k = ask_text(u, A.what == 1 ? sfmt("Rename %s", A.name) : sfmt("Rename the column %s", A.col), "New name",
            A.text, sizeof(A.text), "Rename");
        if (k == 1 && *A.text) {
            bool ok = A.what == 1
                ? ddl("Renamed", "ALTER TABLE \"%w\" RENAME TO \"%w\"", A.name, A.text)
                : ddl("Renamed", "ALTER TABLE \"%w\" RENAME COLUMN \"%w\" TO \"%w\"", A.name, A.col, A.text);
            if (ok && A.what == 1) open_table(A.text, 0);
        }
        if (k) A.what = 0;
        return;
    }
    static const char *const T3[] = { "Remove %s?", "Empty %s?", "Remove the column %s?" };
    const char *back =
        D.direct ? "This is saved at once and cannot be taken back." : "Until you save, Ctrl+Z brings it back.";
    int k = confirm(u, sfmt(T3[A.what - 3], A.what == 5 ? A.col : A.name),
        A.what == 3       ? sfmt("The %s goes away%s. %s", KINDS[A.kind], A.kind ? "" : " with all its rows", back)
            : A.what == 4 ? sfmt("All its rows go away, the table stays. %s", back)
                          : sfmt("Its values go away in every row. %s", back),
        A.what == 4 ? "Empty it" : "Remove", "Cancel", B_DANGER);
    if (k == 1) {
        if (A.what == 3) ddl(sfmt("%s is gone", A.name), "DROP %s \"%w\"", KINDS[A.kind], A.name);
        else if (A.what == 4) ddl(sfmt("%s is empty", A.name), "DELETE FROM \"%w\"", A.name);
        else ddl("The column is gone", "ALTER TABLE \"%w\" DROP COLUMN \"%w\"", A.name, A.col);
    }
    if (k) A.what = 0;
}

// ---- CSV files come in
// ----------------------------------------------------------------------------------------------------------------------
static struct {
    int on;  // 1 questions, 2 it runs
    struct csv c;
    char path[PATH_MAX], name[200];
    int into, kind[64];
    i64 n;
    struct rows look;
    struct scroll sc;
    char (*first)[3][60];
} C;
static struct tab nobody;  // stands for work that belongs to no tab

static void csv_open(const char *path, const char *table) {
    if (!ready_()) return;
    csv_end(&C.c), free(C.first), memset(&C, 0, sizeof(C));
    if (!csv_start(&C.c, path)) return say("This is not a table: no lines with separators", true);
    if (C.c.nc > LEN(C.kind)) return csv_end(&C.c), say("More than 64 columns are too many", true);
    snprintf(C.path, sizeof(C.path), "%s", path);
    snprintf(C.name, sizeof(C.name), "%.*s", (int)strcspn(base_name(path), "."), base_name(path));
    for (char *p = C.name; *p; p++)
        if (!isalnum((u8)*p) && (u8)*p < 128) *p = '_';
    for (int i = 0; i < C.c.nc; i++) C.kind[i] = *C.c.type[i] == 'I' ? 1 : *C.c.type[i] == 'R' ? 2 : 0;
    C.first = calloc(C.c.nc, sizeof(*C.first));
    size_t at = C.c.at;
    for (int k = 0; k < 3 && csv_next(&C.c); k++)
        for (int i = 0; i < C.c.nc && i < C.c.nf; i++)
            snprintf(
                C.first[i][k], 60, "%.*s", text_fit(F_REG, 13, C.c.f[i], MIN(strlen(C.c.f[i]), 56u), 1000), C.c.f[i]);
    C.c.at = at, C.c.rows = 0;
    for (int i = 0, k = 0; i < D.n && table; i++) {
        if (D.o[i].kind != O_TABLE || D.o[i].own) continue;
        k++;
        if (!strcmp(D.o[i].name, table)) C.into = k;
    }
    C.on = 1;
}

static void csv_work(struct task *t) { C.n = csv_import(&D, &C.c, C.into ? target(C.into) : C.name, !C.into, t); }

static void csv_done(struct task *t) {
    bool ok = C.n >= 0;
    t->state = 0, busy = NULL, D.busy = false;
    if (!ok) trouble(), D.direct ? 0 : db_undo(&D);
    char name[200];
    snprintf(name, sizeof(name), "%s", C.into ? target(C.into) : C.name);
    look_again();
    if (ok) open_table(name, 0), say(sfmt("%lld rows came in", (long long)C.n), false), C.on = 0, csv_end(&C.c);
    else if (t->stop) C.on = 0, csv_end(&C.c);
    else csv_open(sfmt("%s", C.path), NULL);
}

static void csv_view(struct ui *u) {
    if (C.on == 2) {
        struct rect r = modal(u, 420, 150, sfmt("Reading %s", base_name(C.path)));
        progress(u, cut_top(&r, 10), job.progress);
        if (button(u, cut_right(&r, 90), "Stop", 0)) job.stop = true;
        modal_end(u), ui_wake(u, 0.1);
        return;
    }
    struct rect r = modal(u, 640, MIN(270 + C.c.nc * 34, u->h - 30), sfmt("Bring in %s", base_name(C.path))),
                b = cut_bottom(&r, 34), h = cut_top(&r, 34);
    cut_bottom(&r, 10);
    char to[2000] = "A new table";
    for (int k = 1; target(k) && strlen(to) < sizeof(to) - 220; k++) strcat(to, "|"), strcat(to, target(k));
    dropdown(u, cut_left(&h, 240), to, &C.into), cut_left(&h, 10);
    if (!C.into) textbox(u, cut_left(&h, 220), C.name, sizeof(C.name), "Name of the table", 0);
    cut_top(&r, 8);
    int head = C.c.head;
    if (checkbox(u, cut_top(&r, 28), "The first line contains the names of the columns", &head)) csv_head(&C.c, head);
    caption(u, cut_top(&r, 24),
        C.into ? "The columns have to be in the same order as in the table"
               : sfmt("%d columns, separated by %s", C.c.nc,
                     C.c.sep == ','        ? "commas"
                         : C.c.sep == ';'  ? "semicolons"
                         : C.c.sep == '\t' ? "tabs"
                                           : "bars"),
        0);
    struct rect in = scroll_begin(u, r, &C.sc);
    for (int i = 0; i < C.c.nc; i++) {
        struct rect q = R(in.x, in.y + i * 34, in.w - 14, 30), t = cut_left(&q, 170);
        if (q.y > r.y + r.h || q.y + 34 < r.y) continue;
        if (C.into) label(u, t, C.c.name[i], 0);
        else {
            static char now[64][80];
            if (strncmp(now[i], C.c.name[i], 79)) snprintf(now[i], 80, "%s", C.c.name[i]);
            if (textbox(u, t, now[i], 80, "name", 0) == 1) free(C.c.name[i]), C.c.name[i] = strdup(now[i]);
            cut_left(&q, 8);
            if (dropdown(u, cut_left(&q, 150), "Text|Whole number|Decimal number", &C.kind[i])) {
                static const char *const K[] = { "TEXT", "INTEGER", "REAL" };
                free(C.c.type[i]), C.c.type[i] = strdup(K[C.kind[i]]);
            }
        }
        cut_left(&q, 12);
        text_in(u->c, q, 0, F_REG, T.fs - 1,
            sfmt("%s%s%s%s%s", C.first[i][0], *C.first[i][1] ? " · " : "", C.first[i][1], *C.first[i][2] ? " · " : "",
                C.first[i][2]),
            T.dim);
    }
    scroll_end(u, r, &C.sc, C.c.nc * 34);
    if (button(u, cut_right(&b, 110), "Bring in", C.into || *C.name ? B_PRIMARY : B_OFF)) {
        if (!C.into && db_obj(&D, C.name)) say("A table with this name exists already", true);
        else if (D.direct || db_step(&D))
            C.on = 2, busy = &nobody, D.busy = true, job.stop = false, job.progress = 0,
            task_start(&job, csv_work, csv_done, NULL);
        else trouble();
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) C.on = 0, csv_end(&C.c);
    modal_end(u);
}

// ---- SQL
// --------------------------------------------------------------------------------------------------------------------------------------
static int offset_of(const struct edit *e, struct pos p) {
    int n = p.c;
    for (int i = 0; i < p.l && i < e->nl; i++) n += e->ln[i].n + 1;
    return n;
}

static struct pos pos_of(const struct edit *e, int at) {
    int l = 0;
    while (l < e->nl - 1 && at > e->ln[l].n) at -= e->ln[l++].n + 1;
    return (struct pos){ l, MIN(at, e->ln[l].n) };
}

static const char *words_of(struct edit *e, const char *of, int n) {  // for the completion
    static char *all;
    char *o, name[100];
    size_t len;
    if (n >= (int)sizeof(name)) return NULL;
    snprintf(name, sizeof(name), "%.*s", n, of ? of : "");
    struct dobj *t = n ? db_obj(&D, name) : NULL;
    if (n && !t) {  // a short name: "FROM books b" or "JOIN books AS b"
        char *s = ed_text(e, NULL), before[2][100] = { "", "" };
        for (char *p = s; *p && !t;) {
            if (!isalnum((u8)*p) && *p != '_') {
                if (!isspace((u8)*p)) before[0][0] = before[1][0] = 0;
                p++;
                continue;
            }
            char w[100];
            int k = 0;
            while (isalnum((u8)*p) || *p == '_') w[MIN(k++, 98)] = *p, p++;
            w[MIN(k, 99)] = 0;
            if (!strcasecmp(w, name)) t = db_obj(&D, strcasecmp(before[0], "AS") ? before[0] : before[1]);
            memcpy(before[1], before[0], 100), memcpy(before[0], w, 100);
        }
        free(s);
    }
    FILE *f = open_memstream(&o, &len);
    for (int i = 0; i < D.n && !n; i++)
        if (D.o[i].kind <= O_VIEW && !D.o[i].own && !strpbrk(D.o[i].name, " \"")) fprintf(f, "%s ", D.o[i].name);
    for (int i = 0; i < D.n; i++) {
        if (D.o[i].kind > O_VIEW || D.o[i].own || (t && &D.o[i] != t)) continue;
        for (int k = 0; k < D.o[i].nc; k++)
            if (!strpbrk(D.o[i].c[k].name, " \"")) fprintf(f, "%s ", D.o[i].c[k].name);
    }
    fclose(f), free(all);
    return all = o;
}

static int run_from;  // where the text that runs begins
static struct tab *run_tab;
static void lesson_check(struct tab *t);

static void run_work(struct task *t) { (void)t, dbrun_all(&run_tab->run); }

static void run_done(struct task *k) {
    struct tab *t = run_tab;
    struct dbrun *r = &t->run;
    k->state = 0, busy = NULL, D.busy = false;
    int changes = 0;
    ed_diag(&t->ed, -1, false, "");
    t->show = MAX(0, r->n - 1);
    for (int i = 0; i < r->n; i++) {
        changes += r->res[i].changes;
        if (r->res[i].err) {
            struct pos p = pos_of(&t->ed, run_from + r->res[i].off);
            ed_diag(&t->ed, p.l, false, r->res[i].err), t->show = i;
        } else if (r->res[i].rows && !r->res[r->n - 1].err && !r->res[t->show].rows) t->show = i;
    }
    if (t->chart_of) free(t->chart_of), t->chart_of = NULL;
    t->g = (struct gview){ .nw = -1 };
    struct tab *was = T_();
    look_again();
    for (int i = 0; i < ntab; i++)
        if (tab[i] == was) cur = i;
    (void)changes;
    if (!r->plan) lesson_check(t);
}

static void run(struct tab *t, bool one, bool plan) {
    if (!ready_()) return;
    size_t n;
    char *s = ed_text(&t->ed, &n), *sel = ed_sel(&t->ed);
    struct caret *c = &t->ed.c[0];
    run_from = 0;
    if (sel && *sel) {
        bool first = c->p.l < c->a.l || (c->p.l == c->a.l && c->p.c < c->a.c);
        run_from = offset_of(&t->ed, first ? c->p : c->a);
        free(s), s = sel, sel = NULL;
    } else if (one) {  // the statement around the cursor
        int at = offset_of(&t->ed, c->p), a = 0;
        for (int i = 0; s[i]; i++) {
            if (s[i] != ';') continue;
            char keep = s[i + 1];
            s[i + 1] = 0;
            bool whole = sqlite3_complete(s + a);
            s[i + 1] = keep;
            if (!whole) continue;
            int next = i + 1;
            while (s[next] == ' ' || s[next] == '\t') next++;
            if (at <= i + 1 || (at <= next + (s[next] == '\n' ? 0 : -1))) {
                s[i + 1] = 0;
                break;
            }
            if (strspn(s + i + 1, " \t\r\n;") == strlen(s + i + 1)) break;  // behind the last one
            a = i + 1;
        }
        memmove(s, s + a, strlen(s + a) + 1), run_from = a;
    }
    free(sel);
    dbrun_free(&t->run);
    if (t->book) bk_free(t->book), t->book = NULL, t->ch = NULL;
    keep_sql(s);
    t->run.d = &D, t->run.sql = s, t->run.plan = plan;
    db_open_changes(&D), busy = run_tab = t, D.busy = true;
    task_start(&job, run_work, run_done, NULL);
}

static struct result *res_now(struct tab *t) {
    return t->run.n && busy != t ? &t->run.res[CLAMP(t->show, 0, t->run.n - 1)] : NULL;
}

// Charts are drawn by the chart engine of Sheets, from a small table of two columns
static void chart_make(struct tab *t, struct result *q) {
    char key[80];
    snprintf(key, sizeof(key), "%d %d %d %d %p", t->show, t->ch_x, t->ch_y, t->ch_kind, (void *)q->r.mem);
    if (t->chart_of && !strcmp(key, t->chart_of)) return;
    free(t->chart_of), t->chart_of = strdup(key);
    if (t->book) bk_free(t->book);
    t->book = bk_new();
    struct ws *w = own_ws(t->book, 0);
    int n = MIN(q->r.n, 400);
    static char keep[2][120];
    for (int k = 0; k < 2; k++) {
        int c = k ? t->ch_y : t->ch_x;
        if (c < 0 || c >= q->r.ncol) continue;
        snprintf(keep[k], sizeof(keep[k]), "%s", q->r.name[c]);
        cell_set(w, 0, k, (struct val){ .t = V_TEXT, .s = keep[k] });
        for (int i = 0; i < n; i++) {
            struct cell v = rows_at(&q->r, i, c);
            if (v.t == SQLITE_NULL) continue;
            if (k || (t->ch_kind == CH_SCATTER && v.t != SQLITE_TEXT))
                cell_set(w, i + 1, k, (struct val){ .t = V_NUM, .n = v.t == SQLITE_TEXT ? strtod(v.s, NULL) : v.r });
            else cell_set(w, i + 1, k, (struct val){ .t = V_TEXT, .s = cell_line(&v) });
        }
    }
    t->ch = chart_new(t->book, 0, (struct area){ 0, 0, n, 1 });
    t->ch->head_row = true, t->ch->head_col = t->ch_kind != CH_SCATTER, t->ch->by_row = false;
    t->ch->kind = t->ch_kind, t->ch->legend = t->ch_kind == CH_PIE || t->ch_kind == CH_DONUT, t->ch->labels = n <= 12;
    snprintf(t->ch->title, sizeof(t->ch->title), "%s", keep[1]);
}

static bool numbers(const struct rows *r, int c) {
    int n = 0;
    for (int i = 0; i < MIN(r->n, 50); i++) {
        struct cell v = rows_at(r, i, c);
        if (v.t == SQLITE_TEXT || v.t == SQLITE_BLOB) return false;
        n += v.t != SQLITE_NULL;
    }
    return n > 0;
}

static void chart_view(struct ui *u, struct rect r, struct tab *t, struct result *q) {
    if (!q->r.n || q->r.ncol < 1) return empty_state(u, r, "chart", "Nothing to draw", "The statement found no rows.");
    if (t->ch_x < 0 || t->ch_x >= q->r.ncol ||
        t->ch_y >= q->r.ncol) {  // the first column of numbers over the first of another kind
        t->ch_y = -1, t->ch_x = 0;
        for (int i = q->r.ncol - 1; i >= 0; i--) {
            if (numbers(&q->r, i) && (t->ch_y < 0 || strcasecmp(q->r.name[i], "id"))) t->ch_y = i;
            else if (!numbers(&q->r, i)) t->ch_x = i;
        }
        if (t->ch_x == t->ch_y) t->ch_x = t->ch_y ? 0 : MIN(1, q->r.ncol - 1);
        t->ch_kind = q->r.n > 24 ? CH_LINE : CH_COLUMN;
    }
    if (t->ch_y < 0) return empty_state(u, r, "chart", "No numbers", "A chart needs a column with numbers.");
    struct rect b = inset2(cut_top(&r, 44), 10, 6);
    char cols[1600] = "";
    for (int i = 0; i < q->r.ncol && strlen(cols) < sizeof(cols) - 130; i++)
        sprintf(cols + strlen(cols), "%s%.120s", i ? "|" : "", q->r.name[i]);
    dropdown(u, cut_left(&b, 150),
        "chart-bar:Columns|chart-bar:Bars|chart-line:Line|chart-area:Area|chart-pie:Pie|chart-donut:Ring|chart-points:Points",
        &t->ch_kind);
    cut_left(&b, 12), dropdown(u, cut_left(&b, 160), cols, &t->ch_y);
    cut_left(&b, 8), caption(u, cut_left(&b, 34), "over", A_CENTER), cut_left(&b, 8);
    dropdown(u, cut_left(&b, 160), cols, &t->ch_x);
    chart_make(t, q);
    r = inset(r, 10);
    static bool save;
    if (b.w > 110 && button(u, cut_right(&b, 100), "download|Picture", 0)) save = true;
    if (save && !pick.open) ask_file(PK_MAP, true, "Save the chart as a picture", "chart.png", "png"), save = false;
    chart_draw(u->c, t->book, t->ch, r, clampf(r.w / 620, 0.9f, 1.5f), T.dark);
    char tip[200];
    struct rect mark;
    if (inside(r, u->mx, u->my) &&
        chart_tip(t->book, t->ch, r, clampf(r.w / 620, 0.9f, 1.5f), u->mx, u->my, tip, sizeof(tip), &mark))
        tooltip(u, mark, tip);
}

static void plan_view(struct ui *u, struct rect r, struct result *q) {  // how SQLite goes about it
    static struct scroll sc;
    r = inset2(r, 16, 10);
    struct rect in = scroll_begin(u, r, &sc);
    int id[200], depth[200], n = MIN(q->r.n, 200), slow = 0;
    float y = in.y;
    for (int i = 0; i < n; i++) {
        struct cell a = rows_at(&q->r, i, 0), p = rows_at(&q->r, i, 1), d = rows_at(&q->r, i, 3);
        id[i] = a.i, depth[i] = 0;
        for (int k = 0; k < i; k++)
            if (id[k] == p.i) depth[i] = depth[k] + 1;
        const char *s = cell_line(&d);
        bool scan = !strncmp(s, "SCAN", 4) && !strstr(s, "INDEX") && !strstr(s, "CONSTANT"),
             search = !strncmp(s, "SEARCH", 6), sort = strstr(s, "TEMP B-TREE") != NULL;
        slow += scan;
        float x = in.x + depth[i] * 26;
        if (depth[i])
            line(u->c, x - 14, y - 4, x - 14, y + 14, 1.5f, T.line),
                line(u->c, x - 14, y + 14, x - 4, y + 14, 1.5f, T.line);
        icon(u->c,
            scan         ? "warning"
                : search ? "zap"
                : sort   ? "sort"
                         : "arrow-right",
            R(x, y + 6, 16, 16),
            scan         ? T.warn
                : search ? T.good
                         : T.dim);
        float w = text_in(u->c, R(x + 26, y, in.w - (x - in.x) - 40, 28), 0, F_MONO, T.fs, s, T.text);
        text_in(u->c, R(x + 44 + w, y, MAX(0, in.x + in.w - x - w - 60), 28), 0, F_REG, T.fs - 1,
            scan         ? "reads every row"
                : search ? "finds the rows directly"
                : sort   ? "sorts them in between"
                         : "",
            T.dim);
        y += 30;
    }
    if (!n) text_in(u->c, r, A_CENTER, F_REG, T.fs, "This statement needs no plan", T.dim);
    if (slow)
        y += 8,
            y += text_wrap(u->c, R(in.x, y, in.w - 20, 60), 0, F_REG, T.fs,
                "Reading every row is fine for small tables, and when all rows are wanted. For a large one, an index on the column behind WHERE or ON makes it fast.",
                T.dim);
    scroll_end(u, r, &sc, y - in.y + 10);
}

static const char *const SNIP[][2] = {
    { "Rows that meet a condition", "SELECT *\nFROM books\nWHERE price < 10\nORDER BY price;\n" },
    { "Two tables together", "SELECT b.title, a.name\nFROM books b\nJOIN authors a ON a.id = b.author_id;\n" },
    { "Groups and totals",
        "SELECT genre, count(*) AS books, round(avg(price), 2) AS average\nFROM books\nGROUP BY genre\nORDER BY books DESC;\n" },
    { "A new row", "INSERT INTO authors (name, country, born)\nVALUES ('Selma Lagerlöf', 'Sweden', 1858);\n" },
    { "Change rows", "UPDATE books\nSET price = round(price * 1.05, 2)\nWHERE genre = 'Novel';\n" },
    { "Delete rows", "DELETE FROM books\nWHERE stock = 0;\n" },
    { "A new table",
        "CREATE TABLE notes (\n  id INTEGER PRIMARY KEY,\n  book_id INTEGER NOT NULL REFERENCES books(id),\n  day DATE NOT NULL DEFAULT CURRENT_DATE,\n  text TEXT NOT NULL\n);\n" },
    { "A view", "CREATE VIEW cheap_books AS\nSELECT title, price FROM books WHERE price < 8;\n" },
    { "A trigger",
        "CREATE TRIGGER orders_take_stock AFTER INSERT ON order_items\nBEGIN\n  UPDATE books SET stock = stock - NEW.count WHERE id = NEW.book_id;\nEND;\n" },
    { "A running total",
        "SELECT day, total,\n       round(sum(total) OVER (ORDER BY day, order_id), 2) AS so_far\nFROM sales;\n" },
    { "Months, with WITH",
        "WITH months AS (\n  SELECT strftime('%Y-%m', day) AS month, total FROM sales\n)\nSELECT month, count(*) AS orders, round(sum(total), 2) AS total\nFROM months\nGROUP BY month;\n" },
    { "Search in all words (FTS5)",
        "CREATE VIRTUAL TABLE book_search USING fts5(title, author);\nINSERT INTO book_search\n  SELECT title, (SELECT name FROM authors WHERE id = author_id) FROM books;\nSELECT * FROM book_search WHERE book_search MATCH 'home OR world';\n" },
};

static void insert_text(struct ui *u, struct tab *t, const char *s) {
    ed_insert(&t->ed, s, strlen(s)), u->focus = ptr_id(u, &t->ed);
}

static void query_view(struct ui *u, struct rect r, struct tab *t) {
    struct rect b = inset2(cut_top(&r, 46), 10, 7);
    bool on = busy == t;
    t->ed.words = words_of;
    if (!u->focus && !u->top_layer) u->focus = ptr_id(u, &t->ed);
    if (on) {
        if (button(u, cut_left(&b, 92), "stop|Stop", B_DANGER)) {
            if (t->run.risky) stop_ask = true;
            else t->run.stop = true;
        }
        cut_left(&b, 10), spinner(u, inset(cut_left(&b, 32), 5)), ui_wake(u, 0.05);
    } else if (button(u, cut_left(&b, 92), "play|Run", busy ? B_OFF : B_PRIMARY) || ui_key(u, 0, KEY_F5))
        run(t, false, false);
    if (ui_key(u, M_CTRL, KEY_ENTER)) run(t, true, false), u->again = true;
    if (!on) {
        cut_left(&b, 6);
        if (button(u, cut_left(&b, 88), "route|Explain", busy ? B_OFF : 0)) run(t, true, true);
        cut_left(&b, 6);
        if (button(u, cut_left(&b, 86), "wand|Format", 0) || ui_key(u, M_CTRL | M_SHIFT, 'F')) {
            char *s = ed_text(&t->ed, NULL), *n = sql_neat(s);
            ed_do(u, &t->ed, ED_ALL), ed_insert(&t->ed, n, strlen(n)), free(s), free(n);
        }
        cut_left(&b, 6);
        static const char hid[] = "history", sid[] = "snippets", mid[] = "query more";
        struct rect q = cut_left(&b, 90);
        if (button(u, q, "history|History", nhist ? 0 : B_OFF)) menu_open_at(u, hid, q.x, q.y + q.h + 3);
        cut_left(&b, 6), q = cut_left(&b, 100);
        if (button(u, q, "bulb|Examples", 0)) menu_open_at(u, sid, q.x, q.y + q.h + 3);
        q = cut_right(&b, 32);
        if (icon_button(u, q, "more", "More", 0)) menu_open_at(u, mid, q.x - 190, q.y + q.h + 3);
        char items[4000] = "";
        int n = MIN(nhist, 18);
        for (int i = 0; i < n; i++) {  // the last ones first, in one line
            char one[72];
            const char *s = hist[nhist - 1 - i];
            int k = 0;
            for (; *s && k < 64; s++)
                if (!isspace((u8)*s) && *s != '|') one[k++] = *s;
                else if (k && one[k - 1] != ' ') one[k++] = ' ';
            while (k && ((u8)one[k - 1] & 0xC0) == 0x80) k--;
            one[k] = 0;
            sprintf(items + strlen(items), "%s%s%s", i ? "|" : "", one, *s ? " …" : "");
        }
        int m = menu(u, hid, items);
        if (m >= 0 && m < n) ed_do(u, &t->ed, ED_ALL), insert_text(u, t, hist[nhist - 1 - m]);
        *items = 0;
        for (int i = 0; i < LEN(SNIP); i++) sprintf(items + strlen(items), "%s%s", i ? "|" : "", SNIP[i][0]);
        m = menu(u, sid, items);
        if (m >= 0) {
            size_t len;
            char *s = ed_text(&t->ed, &len);
            bool empty = strspn(s, " \n\t") == len;
            free(s);
            if (empty) insert_text(u, t, SNIP[m][1]);
            else open_query(SNIP[m][1]);
        }
        m = menu(u, mid, "folder-open:Open a script…|save:Save as a script…\tCtrl+Shift+S|-|image:The words of SQL");
        if (m == 0) ask_file(PK_SCRIPT, false, "SQL scripts", "", "sql txt");
        if (m == 1 || ui_key(u, M_CTRL | M_SHIFT, 'S'))
            ask_file(PK_SAVE_SQL, true, "Save as a script", sfmt("%s.sql", t->name), "sql");
        if (m == 3) launch("guide sql");
    }
    struct rect low = r;
    t->split = clampf(t->split, 90, MAX(90, r.h - 90));
    struct rect top = cut_top(&low, t->split);
    round_line(u->c, inset2(top, 10, 0), T.rad_s, 1, T.line);
    t->ed.ro = on;
    if (ed_view(u, inset2(top, 11, 1), &t->ed)) ed_diag(&t->ed, -1, false, "");
    struct result *q = res_now(t);
    struct rect bar = inset2(cut_top(&low, 40), 10, 5), foot = cut_bottom(&low, 26);
    if (on) text_in(u->c, bar, 0, F_REG, T.fs, t->run.stop ? "Stopping …" : "Running …", T.dim);
    else if (!q) {
        empty_state(u, low, "code", "Ask something",
            "Write SQL above. Ctrl+Enter runs the statement at the cursor, F5 everything.");
    } else {
        for (int i = 0; i < t->run.n && t->run.n > 1; i++) {  // one button for each statement
            struct result *k = &t->run.res[i];
            const char *s = sfmt("%s|%d", k->err ? "warning" : k->rows ? "table" : "check", i + 1);
            if (bar.w < 320) break;
            if (button(u, cut_left(&bar, 46), s, B_SMALL | (i == t->show ? B_ON : B_GHOST)))
                t->show = i, t->g = (struct gview){ .nw = -1 }, t->ch_x = -1;
            cut_left(&bar, 3);
        }
        q = res_now(t);
        bool rows = q->rows && !t->run.plan;
        if (rows) {
            segmented(u, cut_right(&bar, 170), "table:Rows|chart:Chart", &t->how), cut_right(&bar, 8);
            if (button(u, cut_right(&bar, 86), "download|Export", q->r.n ? 0 : B_OFF)) {
                char *s = strdup(q->sql);
                for (int k = strlen(s); k && (isspace((u8)s[k - 1]) || s[k - 1] == ';');) s[--k] = 0;
                export_(s, "result"), free(s);
            }
            cut_right(&bar, 6);
            if (button(u, cut_right(&bar, 80), "sheets|Sheets", q->r.n ? 0 : B_OFF) && ready_()) {
                char path[80];
                snprintf(path, sizeof(path), "/tmp/result-%d.xlsx", (int)(time(NULL) % 100000));
                if (db_export(&D, q->sql, path, X_XLSX, "Result") < 0) trouble();
                else launch(sfmt("sheets %s", path));
            }
        }
        if (q->err) {
            struct rect e = inset2(low, 16, 14);
            icon(u->c, "warning", R(e.x, e.y + 1, 20, 20), T.bad);
            text_wrap(u->c, R(e.x + 30, e.y, e.w - 30, 80), 0, F_MED, T.fs + 1, plain(q->err), T.text);
            struct pos p = pos_of(&t->ed, run_from + q->off);
            if (button(u, R(e.x + 30, e.y + 48, 130, 30), sfmt("Go to line %d", p.l + 1), 0))
                ed_goto(&t->ed, p.l, p.c), u->focus = ptr_id(u, &t->ed);
        } else if (t->run.plan) plan_view(u, low, q);
        else if (!q->rows)
            empty_state(u, low, "check",
                q->changes == 1  ? "1 row changed"
                    : q->changes ? sfmt("%d rows changed", q->changes)
                                 : "Done",
                D.direct                  ? NULL
                    : db_open_changes(&D) ? "Nothing is written to the file until you save. Ctrl+Z takes it back."
                                          : NULL);
        else if (t->how) chart_view(u, low, t, q);
        else {
            int what = sheet(u, low, &t->g, &q->r, 0, q->r.n, 0, -2, false);
            if (what == GR_MENU) menu_open(u, &t->g);
            int m = menu(u, &t->g, "copy:Copy\tCtrl+C|copy:Copy with headings");
            if (u->focus == ptr_id(u, &t->g) && ui_key(u, M_CTRL, 'C')) m = 0;
            if (m >= 0) copy_rows(&t->g, &q->r, 0, 0, m == 1);
            if (!q->r.n) text_in(u->c, R(low.x, low.y + 70, low.w, 24), A_CENTER, F_REG, T.fs, "No rows", T.dim);
        }
        fill(u->c, foot, T.side), fill(u->c, R(foot.x, foot.y, foot.w, 1), T.line);
        char s[200];
        int k = snprintf(s, sizeof(s),
            q->err        ? "Not run"
                : q->rows ? q->r.n == 1 ? "%d row" : "%d rows"
                          : "%d changed",
            q->rows ? q->r.n : q->changes);
        snprintf(s + k, sizeof(s) - k, q->ms < 10 ? "  ·  %.2f ms%s" : "  ·  %.0f ms%s", q->ms,
            q->r.cut ? "  ·  only the first ones are shown; Export writes all of them" : "");
        text_in(u->c, inset2(foot, 12, 0), 0, F_REG, T.fs - 1, s, T.dim);
        struct tab tmp = { .g = t->g, .r = q->r, .total = q->r.n };
        if (rows && !t->how)
            sums(&tmp, s, sizeof(s)), text_in(u->c, inset2(foot, 12, 0), A_RIGHT, F_REG, T.fs - 1, s, T.text);
    }
    splitter(u, r, &t->split, 90, MAX(91, r.h - 90), false);
}

// ---- how the tables belong together
// ------------------------------------------------------------------------------------------------------------
static struct card {
    char name[200];
    float x, y, w, h;
    int level;
} *K;
static int nK;
static float map_x, map_y, map_z = 1;
enum { ROW = 22, TOP = 32 };

static const char *map_file(void) {
    return config_path(sfmt("db-map-%08x", (u32)hash_bytes(D.path, strlen(D.path), 7)));
}

static int level_of(const struct dobj *o, int deep) {  // tables that others point to stand on the left
    int l = 0;
    for (int i = 0; i < o->nc && deep < 12; i++) {
        struct dobj *t = o->c[i].to ? db_obj(&D, o->c[i].to) : NULL;
        if (t && t != o) l = MAX(l, 1 + level_of(t, deep + 1));
    }
    return MIN(l, 12);
}

static int by_level(const void *a, const void *b) {
    const struct card *x = a, *y = b;
    return x->level != y->level ? x->level - y->level : y->h > x->h ? 1 : -1;
}

static void map_place(bool fresh) {
    struct card *old = K;
    int nold = nK;
    K = calloc(D.n + 1, sizeof(*K)), nK = 0;
    for (int i = 0; i < D.n; i++) {
        struct dobj *o = &D.o[i];
        if (o->kind != O_TABLE || o->own) continue;
        struct card *c = &K[nK++];
        snprintf(c->name, sizeof(c->name), "%s", o->name);
        c->w = text_w(F_BOLD, 13, o->name) + 50, c->h = TOP + o->nc * ROW + 8, c->level = level_of(o, 0);
        for (int k = 0; k < o->nc; k++)
            c->w = MAX(c->w, text_w(F_REG, 12, o->c[k].name) + text_w(F_REG, 10, o->c[k].type) + 56);
        c->w = clampf(c->w, 130, 280), c->x = -1;
    }
    qsort(K, nK, sizeof(*K), by_level);
    for (int i = 0; i < nK; i++) {  // near to those that they point to, so that few lines cross
        struct dobj *o = db_obj(&D, K[i].name);
        int n = 0;
        K[i].h = -K[i].h, K[i].y = 0;
        for (int k = 0; k < o->nc; k++)
            for (int j = 0; o->c[k].to && j < i; j++)
                if (!strcasecmp(K[j].name, o->c[k].to) && K[j].level < K[i].level) K[i].y += j, n++;
        K[i].y = n ? K[i].y / n : i;
        int at = i;
        while (at > 0 && K[at - 1].level == K[i].level && K[at - 1].y > K[i].y) at--;
        struct card c = K[i];
        memmove(K + at + 1, K + at, (i - at) * sizeof(*K)), K[at] = c;
    }
    for (int i = 0; i < nK; i++) K[i].h = fabsf(K[i].h);
    float x = 30, y = 30, wide = 0, most = MAX(520, sqrtf(nK) * 260);
    int last = -1;
    for (int i = 0; i < nK; i++) {
        struct card *c = &K[i];
        if (last >= 0 && (c->level != last || y + c->h > most)) x += wide + 84, y = 30, wide = 0;
        c->x = x, c->y = y, y += c->h + 28, wide = MAX(wide, c->w), last = c->level;
    }
    for (int a = 0; a < nK;) {  // each column in the middle
        int b = a;
        while (b < nK && K[b].x == K[a].x) b++;
        float h = K[b - 1].y + K[b - 1].h - 30;
        for (int i = a; i < b; i++) K[i].y += MAX(0, (most - h) / 2 - 20);
        a = b;
    }
    char *s = fresh ? NULL : read_file(map_file(), NULL), *sv;
    for (char *l = s ? strtok_r(s, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {  // as they were put
        float px, py;
        int n = 0;
        if (sscanf(l, "%f %f %n", &px, &py, &n) < 2 || !n) continue;
        for (int i = 0; i < nK; i++)
            if (!strcmp(K[i].name, l + n)) K[i].x = clampf(px, -5000, 20000), K[i].y = clampf(py, -5000, 20000);
    }
    free(s);
    for (int i = 0; i < nold && !fresh; i++)
        for (int k = 0; k < nK; k++)
            if (!strcmp(K[k].name, old[i].name)) K[k].x = old[i].x, K[k].y = old[i].y;
    free(old);
}

static void map_keep(void) {
    char *o;
    size_t n;
    FILE *f = open_memstream(&o, &n);
    for (int i = 0; i < nK; i++) fprintf(f, "%.0f %.0f %s\n", K[i].x, K[i].y, K[i].name);
    fclose(f), write_file(map_file(), o, n), free(o);
}

static struct card *card_of(const char *name) {
    for (int i = 0; i < nK; i++)
        if (!strcasecmp(K[i].name, name)) return &K[i];
    return NULL;
}

static void map_draw(struct canvas *c, float ox, float oy, float z, const char *hot) {
    for (int i = 0; i < nK; i++) {  // the lines lie below
        struct dobj *o = db_obj(&D, K[i].name);
        for (int k = 0; o && k < o->nc; k++) {
            struct card *a = &K[i], *b = o->c[k].to ? card_of(o->c[k].to) : NULL;
            struct dobj *t = b ? db_obj(&D, b->name) : NULL;
            if (!t) continue;
            int j = MAX(0, db_col(t, o->c[k].to_col));
            bool left = b->x + b->w / 2 < a->x + a->w / 2, on = hot && (!strcmp(hot, a->name) || !strcmp(hot, b->name));
            if (a == b) left = false;
            float x0 = ox + (left ? a->x : a->x + a->w) * z, y0 = oy + (a->y + TOP + (k + 0.5f) * ROW) * z,
                  x1 = ox + (left || a == b ? b->x + b->w : b->x) * z, y1 = oy + (b->y + TOP + (j + 0.5f) * ROW) * z;
            float bend = MAX(34 * z, fabsf(x1 - x0) * 0.45f), s0 = left ? -1 : 1, s1 = a == b ? 1 : -s0;
            color col = on ? T.accent : mix(T.dim, T.bg, 0.35f);
            p_begin(c), p_move(x0, y0), p_cubic(x0 + s0 * bend, y0, x1 + s1 * bend, y1, x1, y1),
                p_stroke(on ? 2.2f : 1.5f, col);
            disc(c, x1, y1, 3.6f * MAX(z, 0.6f), col);  // one of these
            for (int q = -1; q <= 1; q++)
                line(c, x0 + s0 * 9 * z, y0, x0, y0 + q * 5 * z, 1.4f, col);  // belongs to many of those
        }
    }
    for (int i = 0; i < nK; i++) {
        struct dobj *o = db_obj(&D, K[i].name);
        if (!o) continue;
        struct rect r = R(ox + K[i].x * z, oy + K[i].y * z, K[i].w * z, K[i].h * z);
        bool on = hot && !strcmp(hot, K[i].name);
        shadow(c, r, 8 * z, 14 * z, 4 * z, 0x38000000);
        round_fill(c, r, 8 * z, T.card);
        struct box old = clip_to(c, R(r.x, r.y, r.w, TOP * z));
        round_fill(c, R(r.x, r.y, r.w, 60 * z), 8 * z, mix(T.card, T.accent, 0.22f));
        c->clip = old;
        round_line(c, r, 8 * z, on ? 2 : 1, on ? T.accent : T.line);
        icon(c, "table", R(r.x + 9 * z, r.y + 8 * z, 16 * z, 16 * z), T.accent);
        text_in(c, R(r.x + 32 * z, r.y, r.w - 38 * z, TOP * z), 0, F_BOLD, 13 * z, o->name, T.text);
        for (int k = 0; k < o->nc; k++) {
            float y = r.y + (TOP + k * ROW + 3) * z;
            if (o->c[k].pk || o->c[k].to)
                icon(c, o->c[k].pk ? "key" : "link", R(r.x + 9 * z, y + 4 * z, 13 * z, 13 * z),
                    o->c[k].pk ? T.warn : T.accent);
            float w = text_in(c, R(r.x + 28 * z, y, r.w - 60 * z, ROW * z), 0,
                o->c[k].need || o->c[k].pk ? F_MED : F_REG, 12 * z, o->c[k].name, T.text);
            text_in(
                c, R(r.x + 34 * z + w, y, r.w - 42 * z - w, ROW * z), A_RIGHT, F_REG, 10 * z, o->c[k].type, T.faint);
        }
    }
}

static bool map_save(const char *path) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < nK; i++)
        x0 = MIN(x0, K[i].x), y0 = MIN(y0, K[i].y), x1 = MAX(x1, K[i].x + K[i].w), y1 = MAX(y1, K[i].y + K[i].h);
    float w = x1 - x0 + 60, h = y1 - y0 + 60, s = clampf(sqrtf(2.4e6f / (w * h)), 0.4f, 2);
    struct image *m = image_new(w * s, h * s);
    if (!m) return false;
    struct canvas c = image_canvas(m, s);
    clear(&c, T.bg), map_draw(&c, 30 - x0, 30 - y0, 1, NULL);
    bool ok = !image_save_png(m, path);
    return image_free(m), ok;
}

static void map_view(struct ui *u, struct rect r, struct tab *t) {
    if (t->stale || !K) map_place(false), t->stale = false;
    if (!nK) return empty_state(u, r, "layers", "No tables yet", "Make the first one with “New table” on the left.");
    struct rect b = inset2(cut_top(&r, 46), 10, 7);
    if (button(u, cut_left(&b, 110), "grid|Arrange", 0)) map_place(true), map_keep(), map_x = map_y = 0, map_z = 1;
    cut_left(&b, 6);
    if (button(u, cut_left(&b, 100), "download|Picture", 0))
        ask_file(PK_MAP, true, "Save the diagram as a picture", "tables.png", "png");
    if (icon_button(u, cut_right(&b, 32), "zoom-in", "Larger", 0)) map_z = MIN(2, map_z * 1.2f);
    cut_right(&b, 4);
    if (icon_button(u, cut_right(&b, 32), "zoom-out", "Smaller", 0)) map_z = MAX(0.35f, map_z / 1.2f);
    cut_right(&b, 12), caption(u, b, "Drag the tables, or the ground. A double click opens a table.", A_RIGHT);
    struct box old = clip_to(u->c, r);
    static int moved = -1;
    static bool was;
    int h = ui_hit(u, ptr_id(u, &K), r), over_ = -1;
    if (!u->down) {
        if (was && moved >= 0) map_keep();
        moved = -1, was = false;
    }
    for (int i = 0; i < nK; i++)
        if (inside(R(r.x + map_x + K[i].x * map_z, r.y + map_y + K[i].y * map_z, K[i].w * map_z, K[i].h * map_z), u->mx,
                u->my))
            over_ = i;
    if (h & H_PRESS) moved = over_;
    if (h & H_DOWN && (u->dx || u->dy)) {
        if (moved >= 0) K[moved].x += u->dx / map_z, K[moved].y += u->dy / map_z, was = true;
        else map_x += u->dx, map_y += u->dy;
    }
    if (h & H_HOVER) {
        if (u->mods & M_CTRL && u->wheel) {
            float z = clampf(map_z * powf(1.12f, -u->wheel), 0.35f, 2), mx = u->mx - r.x, my = u->my - r.y;
            map_x = mx - (mx - map_x) * z / map_z, map_y = my - (my - map_y) * z / map_z, map_z = z;
        } else map_x -= u->wheel_x * 48, map_y -= u->wheel * 48;
        u->wheel = u->wheel_x = 0;
        if (over_ >= 0) u->cursor = moved >= 0 ? CUR_MOVE : CUR_HAND;
    }
    for (float x = fmodf(map_x, 26); x < r.w; x += 26)  // the ground
        for (float y = fmodf(map_y, 26); y < r.h; y += 26)
            fill(u->c, R(r.x + x, r.y + y, 1.5f, 1.5f), alpha(T.text, 0.10f));
    map_draw(u->c, r.x + map_x, r.y + map_y, map_z, over_ >= 0 && inside(r, u->mx, u->my) ? K[over_].name : NULL);
    u->c->clip = old;
    if (h & H_DBL && over_ >= 0) open_table(K[over_].name, 0), u->again = true;
}

// ---- about the file
// ------------------------------------------------------------------------------------------------------------------------------
static struct {
    i64 pages, size, freed;
    char kind[20], code[20], found[400];
    int n;
    struct {
        char name[80];
        i64 b;
    } big[14];
} B;

static void info_load(void) {
    memset(&B, 0, sizeof(B));
    B.pages = db_num(&D, "PRAGMA page_count"), B.size = db_num(&D, "PRAGMA page_size"),
    B.freed = db_num(&D, "PRAGMA freelist_count");
    char *s = db_str(&D, "PRAGMA journal_mode");
    snprintf(B.kind, sizeof(B.kind), "%s", s ? s : ""), free(s);
    s = db_str(&D, "PRAGMA encoding"), snprintf(B.code, sizeof(B.code), "%s", s ? s : ""), free(s);
    sqlite3_stmt *st = NULL;
    limit(1.5);
    if (!sqlite3_prepare_v2(
            D.h, "SELECT name, sum(pgsize) FROM dbstat GROUP BY name ORDER BY 2 DESC LIMIT 14", -1, &st, NULL))
        while (sqlite3_step(st) == SQLITE_ROW)
            snprintf(B.big[B.n].name, 80, "%s", sqlite3_column_text(st, 0)),
                B.big[B.n++].b = sqlite3_column_int64(st, 1);
    sqlite3_finalize(st), limit(0);
}

static void info_view(struct ui *u, struct rect r, struct tab *t) {
    if (t->stale && !busy) info_load(), t->stale = false;
    struct rect in = scroll_begin(u, r = inset2(r, 24, 14), &t->ed.sc);
    float y = in.y, w = MIN(in.w - 14, 860);
    text_in(u->c, R(in.x, y, w, 30), 0, F_BOLD, T.fs + 6, base_name(D.path), T.text), y += 30;
    text_in(u->c, R(in.x, y, w, 22), 0, F_REG, T.fs,
        *D.path == ':' ? "only in memory, no file yet" : short_path(D.path), T.dim),
        y += 34;
    int n[4] = { 0 };
    for (int i = 0; i < D.n; i++) n[D.o[i].kind] += !D.o[i].own;
    const char *F_[][2] = { { "Size", size_str(B.pages * B.size) }, { "Tables", sfmt("%d", n[0]) },
        { "Views", sfmt("%d", n[1]) }, { "Indexes", sfmt("%d", n[2]) }, { "Unused", size_str(B.freed * B.size) } };
    static char sz[2][30];
    snprintf(sz[0], 30, "%s", size_str(B.pages * B.size)), snprintf(sz[1], 30, "%s", size_str(B.freed * B.size)),
        F_[0][1] = sz[0], F_[4][1] = sz[1];
    float cw = (w - 4 * 10) / 5;
    for (int i = 0; i < 5; i++) {
        struct rect c = R(in.x + i * (cw + 10), y, cw, 66);
        card(u, c);
        text_in(u->c, R(c.x + 12, c.y + 8, c.w - 20, 28), 0, F_BOLD, T.fs + 5, F_[i][1], T.text);
        caption(u, R(c.x + 12, c.y + 37, c.w - 20, 20), F_[i][0], 0);
    }
    y += 80;
    caption(u, R(in.x, y, w, 20),
        sfmt("%lld pages of %lld bytes, %s, journal: %s, SQLite %s", (long long)B.pages, (long long)B.size, B.code,
            B.kind, sqlite3_libversion()),
        0),
        y += 32;
    float bw = (w - 30) / 4;
    static const char *const DO[] = { "shield|Check", "zap|Make it smaller", "copy|Save a copy…",
        "code|Export as SQL…" };
    for (int i = 0; i < 4; i++) {
        if (!button(u, R(in.x + i * (bw + 10), y, bw, 34), DO[i], 0) || !ready_()) continue;
        if (i == 0) {
            limit(30);
            char *s = db_str(&D,
                "SELECT group_concat(integrity_check, char(10)) FROM (SELECT * FROM pragma_integrity_check LIMIT 8)");
            i64 f = db_num(&D, "SELECT count(*) FROM pragma_foreign_key_check");
            limit(0);
            if (!s) snprintf(B.found, sizeof(B.found), "The check was not finished");
            else if (strcmp(s, "ok")) snprintf(B.found, sizeof(B.found), "Damaged: %s", s);
            else if (f > 0)
                snprintf(B.found, sizeof(B.found),
                    "The file is in order, but %lld rows point to something that does not exist", (long long)f);
            else snprintf(B.found, sizeof(B.found), "Everything is in order");
            free(s);
        }
        if (i == 1) {
            i64 was = B.pages * B.size;
            if (db_open_changes(&D)) say("Save your changes first", true);
            else if (!db_do(&D, "VACUUM")) trouble();
            else {
                info_load();
                snprintf(B.found, sizeof(B.found),
                    B.pages * B.size < was ? "%s less than before" : "It was as small as possible already",
                    size_str(was - B.pages * B.size));
            }
        }
        if (i == 2)
            ask_file(PK_COPY, true, "Save a copy",
                *D.path == ':' ? "database.db" : sfmt("copy of %s", base_name(D.path)), "db sqlite sqlite3");
        if (i == 3)
            ask_file(PK_DUMP, true, "The whole database as SQL",
                sfmt("%.*s.sql", (int)strcspn(base_name(D.path), "."), *D.path == ':' ? "database" : base_name(D.path)),
                "sql");
    }
    y += 46;
    if (*B.found) {
        bool ok = *B.found != 'D' && !strstr(B.found, " but ");
        icon(u->c, ok ? "check" : "warning", R(in.x, y, 18, 18), ok ? T.good : T.bad);
        y += MAX(20, text_wrap(u->c, R(in.x + 28, y, w - 28, 100), 0, F_MED, T.fs, B.found, T.text)) + 10;
    }
    int direct = O.direct;
    if (checkbox(u, R(in.x, y, 420, 28), "Save every change at once, without “Save changes”", &direct)) {
        if (direct && db_open_changes(&D)) say("Save or forget your changes first", true);
        else D.direct = direct, O.direct = direct, remember();
    }
    y += 44;
    if (B.n) text_in(u->c, R(in.x, y, w, 24), 0, F_BOLD, T.fs + 1, "What takes the room", T.text), y += 30;
    for (int i = 0; i < B.n; i++, y += 26) {
        struct dobj *o = db_obj(&D, B.big[i].name);
        text_in(u->c, R(in.x, y, 210, 22), 0, F_REG, T.fs, B.big[i].name, T.text);
        float bar = (w - 330) * B.big[i].b / MAX(B.big[0].b, 1);
        round_fill(u->c, R(in.x + 220, y + 5, MAX(bar, 3), 12), 4,
            o && o->kind == O_INDEX ? mix(T.accent, T.bg, 0.5f) : T.accent);
        text_in(u->c, R(in.x + w - 100, y, 100, 22), A_RIGHT, F_REG, T.fs - 1, size_str(B.big[i].b), T.dim);
    }
    scroll_end(u, r, &t->ed.sc, y - in.y + 10);
}

// ---- a small course
// --------------------------------------------------------------------------------------------------------------------------------
static const struct lesson {
    const char *title, *text, *example, *task, *answer,
        *test;  // test: a number above 0 when it is done, for statements that change something
    bool order;
} L[] = {
    { "Everything in a table",
        "A database consists of tables. SELECT fetches the rows of one of them. The star stands for all its columns.",
        "SELECT * FROM customers;", "Show everything about the authors.", "SELECT * FROM authors;" },
    { "Only some columns", "Instead of the star, name the columns you want, with commas between them.",
        "SELECT name, city FROM customers;", "Show the title and the price of all books.",
        "SELECT title, price FROM books;" },
    { "Conditions",
        "WHERE picks rows. Texts stand in single quotes, numbers without them. You can compare with = < > <= >= and <> (not equal).",
        "SELECT * FROM authors\nWHERE country = 'India';", "Which books cost less than 8? Show all their columns.",
        "SELECT * FROM books\nWHERE price < 8;" },
    { "Two conditions",
        "AND wants both conditions to be true, OR is content with one of them. Parentheses keep them in order.",
        "SELECT * FROM books\nWHERE genre = 'Crime' AND year < 1900;",
        "Of which novels are there more than 20 in stock? Show title and stock.",
        "SELECT title, stock FROM books\nWHERE genre = 'Novel' AND stock > 20;" },
    { "A part of a text", "LIKE compares with a pattern: % stands for any letters, _ for exactly one.",
        "SELECT * FROM authors\nWHERE name LIKE 'J%';", "Show the titles that contain the word Adventures.",
        "SELECT title FROM books\nWHERE title LIKE '%Adventures%';" },
    { "In order", "ORDER BY sorts, DESC turns the order round. LIMIT stops after some rows.",
        "SELECT name, born FROM authors\nORDER BY born LIMIT 3;",
        "Show title and price of the five most expensive books, the most expensive one first.",
        "SELECT title, price FROM books\nORDER BY price DESC LIMIT 5;", NULL, true },
    { "Calculating", "A column can also be computed. AS gives it a name.",
        "SELECT title, round(price * 0.9, 2) AS reduced\nFROM books;",
        "What are the books in stock worth? Show the title and price times stock, as worth.",
        "SELECT title, price * stock AS worth\nFROM books;" },
    { "Not known",
        "NULL means that a value is not known. It is not equal to anything, not even to another NULL. That is why there are IS NULL and IS NOT NULL.",
        "SELECT name FROM authors\nWHERE born IS NULL;",
        "Of which customers do we not know the city? Show their names.",
        "SELECT name FROM customers\nWHERE city IS NULL;" },
    { "Counting", "count, sum, avg, min and max turn many rows into one number.",
        "SELECT count(*), min(year), max(year)\nFROM books;",
        "How many books are there, and what is their average price?", "SELECT count(*), avg(price) FROM books;" },
    { "Groups", "GROUP BY makes one row for every value of a column. The numbers then count for each group.",
        "SELECT country, count(*) FROM authors\nGROUP BY country;",
        "How many books does each genre have? Show the genre and the number.",
        "SELECT genre, count(*) FROM books\nGROUP BY genre;" },
    { "Only some groups", "HAVING is the WHERE for finished groups.",
        "SELECT country, count(*) FROM authors\nGROUP BY country\nHAVING count(*) > 2;",
        "Which genres have at least three books? Show the genre and the number.",
        "SELECT genre, count(*) FROM books\nGROUP BY genre\nHAVING count(*) >= 3;" },
    { "Two tables",
        "A book only knows the number of its author. JOIN puts the rows together that belong to each other; ON says how to recognise them. Short names such as o and c save typing.",
        "SELECT o.day, c.name\nFROM orders o\nJOIN customers c ON c.id = o.customer_id;",
        "Show each title with the name of its author.",
        "SELECT b.title, a.name\nFROM books b\nJOIN authors a ON a.id = b.author_id;" },
    { "Those without a partner",
        "LEFT JOIN keeps every row of the first table. Where the second one has no partner for it, its columns are NULL.",
        "SELECT a.name, b.title\nFROM authors a\nLEFT JOIN books b ON b.author_id = a.id\nWHERE a.country = 'Greece';",
        "Which customers have never ordered anything? Show their names.",
        "SELECT c.name\nFROM customers c\nLEFT JOIN orders o ON o.customer_id = c.id\nWHERE o.id IS NULL;" },
    { "A question in a question", "In parentheses, one statement can use the answer of another one.",
        "SELECT title, year FROM books\nWHERE year = (SELECT min(year) FROM books);",
        "Which books cost more than the average? Show title and price.",
        "SELECT title, price FROM books\nWHERE price > (SELECT avg(price) FROM books);" },
    { "New rows",
        "INSERT adds rows. Columns that you leave out get their default value; an INTEGER PRIMARY KEY counts by itself. Nothing is written to the file until you press “Save changes”.",
        "INSERT INTO customers (name, city)\nVALUES ('Lena Holm', 'Oslo');",
        "Add the author Selma Lagerlöf from Sweden, born in 1858.",
        "INSERT INTO authors (name, country, born)\nVALUES ('Selma Lagerlöf', 'Sweden', 1858);",
        "SELECT count(*) FROM authors WHERE name = 'Selma Lagerlöf' AND country = 'Sweden' AND born = 1858" },
    { "Changing rows",
        "UPDATE changes rows. Without WHERE it changes all of them! It is a good habit to try the condition with SELECT first.",
        "UPDATE customers\nSET city = 'Mumbai'\nWHERE id = 3;",
        "Twelve more copies of Gora have arrived. Add 12 to its stock.",
        "UPDATE books\nSET stock = stock + 12\nWHERE title = 'Gora';",
        "SELECT count(*) FROM books WHERE title = 'Gora' AND stock >= 17 AND (SELECT count(*) FROM books WHERE stock >= 100) = 0" },
    { "Deleting rows",
        "DELETE removes the rows that meet the condition. Rows that others point to are protected. Ctrl+Z takes the last statement back.",
        "DELETE FROM customers\nWHERE name = 'Lena Holm';",
        "Selma Lagerlöf has no book here yet. Delete her from the authors again.",
        "DELETE FROM authors\nWHERE name = 'Selma Lagerlöf';",
        "SELECT NOT EXISTS (SELECT 1 FROM authors WHERE name = 'Selma Lagerlöf') AND (SELECT count(*) FROM authors) > 12" },
    { "A table of your own",
        "CREATE TABLE lists the columns with their types and rules. REFERENCES says that the values have to exist in another table.",
        "CREATE TABLE reviews (\n  id INTEGER PRIMARY KEY,\n  book_id INTEGER REFERENCES books(id),\n  stars INTEGER CHECK (stars BETWEEN 1 AND 5)\n);",
        "Make a table wishes with the columns id (the key), customer_id and title.",
        "CREATE TABLE wishes (\n  id INTEGER PRIMARY KEY,\n  customer_id INTEGER REFERENCES customers(id),\n  title TEXT NOT NULL\n);",
        "SELECT count(*) = 3 FROM pragma_table_info('wishes') WHERE name IN ('id', 'customer_id', 'title')" },
    { "The best customers",
        "sales is a view: a statement with a name that can be used like a table. Now everything together.",
        "SELECT customer, count(*) AS orders\nFROM sales\nGROUP BY customer\nORDER BY orders DESC;",
        "Who are the three best customers? Show customer and the sum of total, the best one first.",
        "SELECT customer, sum(total) FROM sales\nGROUP BY customer\nORDER BY sum(total) DESC\nLIMIT 3;", NULL, true },
    { "Looking at other rows", "With OVER, a function sees the other rows too, but every row stays.",
        "SELECT title, price,\n  rank() OVER (ORDER BY price DESC) AS place\nFROM books;",
        "Show order_id, total, and the sum of total up to this order, for all sales in the order of order_id.",
        "SELECT order_id, total,\n  sum(total) OVER (ORDER BY order_id)\nFROM sales\nORDER BY order_id;", NULL, true },
};
static char learn_says[200];
static int learn_right;  // 1 right, -1 not yet, 0 nothing was tried

static const char *compare(const struct rows *a, const struct rows *b, bool order) {  // NULL: the same
    if (a->ncol != b->ncol)
        return sfmt("The answer has %d %s, yours has %d.", b->ncol, b->ncol == 1 ? "column" : "columns", a->ncol);
    if (a->n != b->n) return sfmt("The answer has %d %s, yours has %d.", b->n, b->n == 1 ? "row" : "rows", a->n);
    u8 *used = calloc(b->n + 1, 1);
    bool moved = false, bad = false;
    for (int i = 0; i < a->n && !bad; i++) {
        bool hit = false;
        for (int q = 0; q < b->n && !hit; q++) {
            int j = (i + q) % b->n, k = 0;
            if (used[j]) continue;
            for (; k < a->ncol; k++) {
                struct cell x = rows_at(a, i, k), y = rows_at(b, j, k);
                if (!cell_same(&x, &y)) break;
            }
            if (k == a->ncol) hit = true, used[j] = 1, moved |= j != i;
        }
        bad = !hit;
    }
    free(used);
    return bad           ? "The size is right, but some values are different."
        : moved && order ? "These are the right rows, but in another order."
                         : NULL;
}

static void lesson_check(struct tab *t) {
    if (lesson < 0 || lesson >= LEN(L) || !t->run.n) return;
    const struct lesson *l = &L[lesson];
    struct result *q = &t->run.res[t->show];
    const char *s = NULL;
    learn_right = -1;
    if (q->err) s = "SQLite does not understand this yet. Its message is below.";
    else if (l->test) {
        if (!q->changes && strncasecmp(q->sql, "CREATE", 6)) return (void)(learn_right = 0);
        if (db_num(&D, "%s", l->test) <= 0)
            s = "Not quite. Look at the table, and take the change back with Ctrl+Z if it was wrong.";
    } else if (!q->rows) return (void)(learn_right = 0);
    else {
        struct rows want = { 0 };
        sqlite3_stmt *st = NULL;
        if (!sqlite3_prepare_v2(D.h, l->answer, -1, &st, NULL)) {
            rows_head(&want, st);
            while (sqlite3_step(st) == SQLITE_ROW && rows_add(&want, st, 1 << 20)) {}
            s = compare(&q->r, &want, l->order);
        }
        sqlite3_finalize(st), rows_free(&want);
    }
    snprintf(learn_says, sizeof(learn_says), "%s",
        s ? s
            : lesson + 1 == LEN(L) ? "Right! That was the last one."
                                   : "Right!");
    if (!s) learn_right = 1, O.learned |= 1 << lesson, remember(), play_sound("done");
}

static void lesson_go(int k) { lesson = CLAMP(k, 0, LEN(L) - 1), learn_right = 0; }

static struct tab *learn_tab(void) {  // where the answers are written
    struct tab *t = T_();
    if (t && t->kind == T_QUERY) return t;
    for (int i = 0; i < ntab; i++)
        if (tab[i]->kind == T_QUERY) return cur = i, tab[i];
    return open_query("");
}

static void learn_put(struct ui *u, const char *s) {
    struct tab *t = learn_tab();
    if (busy) return;
    ed_do(u, &t->ed, ED_ALL), insert_text(u, t, s);
}

static void lesson_start(struct ui *u) {  // where it was left
    if (!db_obj(&D, "books") || going) return;
    int k = 0;
    while (k < LEN(L) - 1 && O.learned >> k & 1) k++;
    lesson_go(k), u->focus = ptr_id(u, &learn_tab()->ed);
}

static float code_box(struct ui *u, float x, float y, float w, const char *s) {  // a few lines of SQL in colour
    const struct lang *sql = lang_by_id("sql");
    int st = 0, n = 1;
    for (const char *p = s; *p; p++) n += *p == '\n';
    float lh = line_h(F_MONO, T.fs - 1) + 2, h = n * lh + 16;
    round_fill(u->c, R(x, y, w, h), T.rad_s, T.field);
    struct box old = clip_to(u->c, R(x, y, w, h));
    float ly = y + 8;
    for (const char *p = s; p; ly += lh) {
        const char *e = strchr(p, '\n');
        int len = e ? e - p : (int)strlen(p);
        u8 kd[300];
        len = MIN(len, 299), st = hl_line(sql, p, len, st, kd);
        float lx = x + 10;
        for (int i = 0; i < len;) {
            int k = i;
            while (k < len && kd[k] == kd[i]) k++;
            color c = kd[i] == HK_KEYWORD ? T.accent
                : kd[i] == HK_STRING      ? T.good
                : kd[i] == HK_NUMBER      ? T.warn
                                          : T.text;
            lx += text_n(u->c, kd[i] == HK_KEYWORD ? F_MONOBOLD : F_MONO, T.fs - 1, lx, ly, p + i, k - i, c), i = k;
        }
        p = e ? e + 1 : NULL;
    }
    u->c->clip = old;
    return h;
}

static void learn_view(struct ui *u, struct rect r) {
    static struct scroll sc;
    static bool shown;
    static int was = -1;
    if (was != lesson) was = lesson, shown = false, sc = (struct scroll){ 0 };
    const struct lesson *l = &L[lesson];
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y, 1, r.h), T.line);
    r = inset2(r, 16, 12);
    struct rect h = cut_top(&r, 26), b = cut_bottom(&r, 34);
    if (icon_button(u, cut_right(&h, 26), "close", "Close the course", B_GHOST)) return (void)(lesson = -1);
    text_in(u->c, h, 0, F_BOLD, T.fs + 1, "Learn SQL", T.text);
    cut_top(&r, 8);
    struct rect dots = cut_top(&r, 10);
    float dw = dots.w / LEN(L);
    for (int i = 0; i < LEN(L); i++) {
        struct rect d = R(dots.x + i * dw + 1, dots.y, dw - 2, 6);
        round_fill(u->c, d, 3,
            i == lesson              ? T.accent
                : O.learned >> i & 1 ? alpha(T.good, 0.75f)
                                     : alpha(T.text, 0.16f));
        if (ui_hit(u, ptr_id(u, &L[i]), R(d.x - 1, d.y - 4, dw, 14)) & H_CLICK) lesson_go(i);
        tooltip(u, R(d.x - 1, d.y - 4, dw, 14), L[i].title);
    }
    cut_top(&r, 6), cut_bottom(&r, 10);
    struct rect in = scroll_begin(u, r, &sc);
    float x = in.x, y = in.y + 6, w = in.w - 12;
    caption(u, R(x, y, w, 18), sfmt("%d of %d", lesson + 1, LEN(L)), 0), y += 18;
    y += text_wrap(u->c, R(x, y, w, 60), 0, F_BOLD, T.fs + 5, l->title, T.text) + 8;
    y += text_wrap(u->c, R(x, y, w, 400), 0, F_REG, T.fs, l->text, T.text) + 12;
    y += code_box(u, x, y, w, l->example) + 6;
    if (button(u, R(x, y, 92, 26), "play|Try it", B_SMALL | (busy ? B_OFF : 0)))
        learn_put(u, l->example), run_soon = true;
    y += 40;
    float th = text_wrap(NULL, R(0, 0, w - 24, 400), 0, F_MED, T.fs, l->task, 0);
    round_fill(u->c, R(x, y, w, th + 40), T.rad_s, alpha(T.accent, 0.13f));
    text_in(u->c, R(x + 12, y + 8, w - 24, 18), 0, F_BOLD, T.fs - 1, "Your turn", T.accent);
    text_wrap(u->c, R(x + 12, y + 28, w - 24, th + 4), 0, F_MED, T.fs, l->task, T.text), y += th + 52;
    if (learn_right) {
        icon(u->c, learn_right > 0 ? "check-circle" : "info", R(x, y, 20, 20), learn_right > 0 ? T.good : T.warn);
        y += MAX(22,
                 text_wrap(u->c, R(x + 28, y + 1, w - 28, 80), 0, F_MED, T.fs, learn_says,
                     learn_right > 0 ? T.good : T.text)) +
            12;
    }
    if (shown) y += code_box(u, x, y, w, l->answer) + 8;
    else if (learn_right <= 0 && button(u, R(x, y, 130, 28), "Show the answer", B_SMALL | B_GHOST)) shown = true;
    if (!shown) y += 34;
    scroll_end(u, r, &sc, y - in.y);
    float bw = (b.w - 8) / 2;
    if (button(u, R(b.x, b.y, bw, b.h), "Back", lesson ? 0 : B_OFF)) lesson_go(lesson - 1);
    if (button(
            u, R(b.x + bw + 8, b.y, bw, b.h), "Next", lesson + 1 < LEN(L) ? learn_right > 0 ? B_PRIMARY : 0 : B_OFF)) {
        lesson_go(lesson + 1);
        struct tab *t = T_();
        if (t && t->kind == T_QUERY && !busy) learn_put(u, "");
    }
}

// ---- opening and closing
// -----------------------------------------------------------------------------------------------------------------------------

static void go_now(void) {
    int what = going;
    going = 0;
    if (what == GO_QUIT) {
        db_close(&D), closing_ = true, win_close(win);
        return;
    }
    if (what == GO_OPEN) {
        if (access(going_to, F_OK) && *going_to != ':') return say("This file does not exist any more", true);
        open_db(going_to, false);
    } else if (what == GO_NEW) {
        if (open_db(going_to, true) && *going_to != ':') db_do(&D, "PRAGMA user_version = 0");
        if (D.h) table_new();
    } else if (what == GO_CLOSE) {
        while (ntab) drop_tab(ntab - 1);
        db_close(&D), lesson = -1, win_title(win, "Vectra DB Studio");
    } else {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/Documents", home_dir()), mkdirs(p);
        snprintf(p, sizeof(p), "%s/Documents/Bookshop.db", home_dir());
        bool same = D.h && db_obj(&D, "books") && db_obj(&D, "order_items");
        if (what == GO_LEARN && same) return;
        if (!open_db(p, false)) return;
        if (!db_obj(&D, "books")) db_sample(&D), look_again();
        open_table("books", 0);
    }
}

static void go(int what, const char *path) {  // asks first when something would be lost
    if (!ready_()) return;
    going = what;
    snprintf(going_to, sizeof(going_to), "%s", path ? path : "");
    bool keep = what == GO_LEARN && db_obj(&D, "books") && db_obj(&D, "order_items");
    if (keep || !(db_open_changes(&D) || (D.h && *D.path == ':' && D.n))) go_now();
}

static bool may_close(void *d) {
    (void)d;
    if (closing_) return true;
    if (busy)
        return job.stop = true, busy != &nobody && (busy->run.stop = true),
               say("Something is still running and is being stopped", true), false;
    go(GO_QUIT, NULL);
    return closing_;
}

static void leave_view(struct ui *u) {  // unsaved changes
    bool mem = *D.path == ':';
    struct rect r = modal(u, 440, 172,
                    mem ? "This database has no file" : sfmt("Save the changes in %s?", base_name(D.path))),
                b = cut_bottom(&r, 34);
    text_wrap(u->c, r, 0, F_REG, T.fs,
        mem ? "It exists only in memory. Save it as a file, or it is gone."
            : "Otherwise the file stays as it was after the last “Save changes”.",
        T.dim);
    bool yes = button(u, cut_right(&b, 110), mem ? "Save as…" : "Save", B_PRIMARY) || ui_accept(u);
    cut_right(&b, 8);
    bool no = button(u, cut_right(&b, 120), "Forget them", B_DANGER | B_GHOST),
         stop = button(u, cut_left(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (stop) going = 0;
    else if (yes && mem) going = 0, ask_file(PK_COPY, true, "Save the database", "database.db", "db sqlite sqlite3");
    else if (yes && !db_end(&D, true)) trouble(), going = 0;
    else if (yes || no) {
        if (no) db_end(&D, false);
        go_now();
    }
    u->again |= stop || yes || no;
}

static void script_open(const char *path) {
    size_t n;
    char *b = read_file(path, &n);
    if (!b) return say(strerror(errno), true);
    if (n > 4 << 20)
        return free(b),
               say("This script is too large for the editor. In the terminal: sqlite3 FILE.db < SCRIPT.sql", true);
    struct tab *t = open_query(b);
    free(b);
    snprintf(t->name, sizeof(t->name), "%s", base_name(path));
}

static void take(const char *path) {  // whatever was dropped here or given as a word
    if (ext_in(path, "csv tsv sql txt") && !D.h) open_db(":memory:", false);
    if (ext_in(path, "csv tsv txt")) csv_open(path, NULL);
    else if (ext_in(path, "sql")) script_open(path);
    else go(GO_OPEN, path);
}

static void picked(const char *path) {
    struct tab *t = T_();
    int what = pick_for;
    pick_for = 0;
    if (what == PK_OPEN) return go(GO_OPEN, path);
    if (what == PK_NEW) return go(GO_NEW, path);
    if (!ready_()) return;
    if (what == PK_CSV) csv_open(path, t && t->kind == T_TABLE ? t->name : NULL);
    if (what == PK_SCRIPT) script_open(path);
    if (what == PK_BLOB_IN || what == PK_BLOB_OUT) value_file(path, what == PK_BLOB_IN);
    if (what == PK_EXPORT) {
        int k = 0;
        while (k < NX && strcasecmp(file_ext(path), X_EXT[k])) k++;
        i64 n = db_export(&D, exp_sql, path, k < NX ? k : X_CSV, exp_name);
        if (n < 0) trouble();
        else say(sfmt("%lld rows written: %s", (long long)n, short_path(path)), false);
    }
    if (what == PK_DUMP) {
        FILE *f = fopen(path, "w");
        if (!f) return say(strerror(errno), true);
        i64 n = db_dump(&D, f, NULL);
        bool bad = ferror(f) || n < 0;
        bad |= fclose(f) != 0;
        say(bad ? "This could not be written" : sfmt("Written: %s", short_path(path)), bad);
    }
    if (what == PK_COPY) {
        if (db_open_changes(&D) && *D.path != ':') return say("Save your changes first", true);
        if (db_open_changes(&D)) db_end(&D, true);
        unlink(path);
        if (!db_do(&D, "VACUUM INTO %Q", path)) return trouble();
        if (*D.path == ':') open_db(path, false);
        say(sfmt("Saved: %s", short_path(path)), false);
    }
    if (what == PK_SAVE_SQL && t && t->kind == T_QUERY) {
        if (ed_save(&t->ed, path)) say(strerror(errno), true);
        else snprintf(t->name, sizeof(t->name), "%s", base_name(path)), say("Saved", false);
    }
    if (what == PK_MAP) {
        bool ok = false;
        if (t && t->kind == T_MAP) ok = map_save(path);
        else if (t && t->ch) {
            struct image *m = image_new(1240, 760);
            struct canvas c = image_canvas(m, 1);
            chart_draw(&c, t->book, t->ch, R(0, 0, 1240, 760), 2, false);
            ok = !image_save_png(m, path), image_free(m);
        }
        say(ok ? sfmt("Written: %s", short_path(path)) : "This could not be written", !ok);
    }
}

// ---- the window
// ------------------------------------------------------------------------------------------------------------------------------------------
static void count_some(struct ui *u) {  // how many rows the tables have, a few milliseconds of work at a time
    double t0 = now_s();
    for (int i = 0; i < D.n && !busy; i++) {
        struct dobj *o = &D.o[i];
        if (o->count || o->kind != O_TABLE) continue;
        if (now_s() - t0 > 0.008) return ui_wake(u, 0.02);
        limit(0.03);
        i64 n = db_num(&D, "SELECT count(*) FROM \"%w\"", o->name);
        o->count = n < 0 ? -1 : n + 1, limit(0);
    }
}

static void sidebar(struct ui *u, struct rect r) {
    static struct scroll sc;
    static char find[60];
    static bool shut[4] = { false, false, true, true };
    static const char mid[] = "object";
    static char of[200];
    fill(u->c, r, T.side), fill(u->c, R(r.x + r.w - 1, r.y, 1, r.h), T.line);
    r = inset2(r, 8, 8);
    textbox(u, cut_top(&r, 30), find, sizeof(find), "Find a table or column", 0);
    cut_top(&r, 6);
    struct rect b = cut_bottom(&r, 32);
    if (button(u, R(b.x, b.y, (b.w - 6) / 2, b.h), "plus|Table", D.fixed ? B_OFF : 0)) table_new();
    if (button(u, R(b.x + (b.w + 6) / 2, b.y, (b.w - 6) / 2, b.h), "upload|CSV", D.fixed ? B_OFF : 0))
        ask_file(PK_CSV, false, "Make a table from a file", "", "csv tsv txt");
    cut_bottom(&r, 8);
    struct rect in = scroll_begin(u, r, &sc);
    float y = in.y, w = in.w - 8;
    count_some(u);
    static const char *const HD[] = { "Tables", "Views", "Indexes", "Triggers" },
                             *const IC[] = { "table", "eye", "zap", "play" };
    struct tab *t = T_();
    for (int kind = 0; kind < 4; kind++) {
        int n = 0;
        for (int i = 0; i < D.n; i++) n += D.o[i].kind == kind && !D.o[i].own;
        if (!n && kind) continue;
        struct rect h = R(in.x, y, w, 26);
        NOTE("group\t%s", HD[kind]);
        if (ui_hit(u, ptr_id(u, &shut[kind]), h) & H_CLICK) shut[kind] ^= 1;
        icon(u->c, shut[kind] ? "chevron-right" : "chevron-down", R(h.x, h.y + 6, 14, 14), T.faint);
        text_in(u->c, R(h.x + 18, h.y, w - 30, 26), 0, F_BOLD, T.fs - 1.5f, sfmt("%s  %d", HD[kind], n), T.dim);
        y += 26;
        for (int i = 0; i < D.n && (!shut[kind] || *find); i++) {
            struct dobj *o = &D.o[i];
            if (o->kind != kind || o->own) continue;
            bool name = !*find || strcasestr(o->name, find), any = name;
            for (int k = 0; k < o->nc && !any; k++) any = strcasestr(o->c[k].name, find) != NULL;
            if (!any) continue;
            struct rect q = R(in.x, y, w, 28);
            y += 28;
            bool on = t && t->kind == T_TABLE && !strcmp(t->name, o->name), open = o->open || (*find && !name);
            if (q.y < r.y + r.h && q.y + 28 > r.y) {
                NOTE("row\t%s", o->name);
                int s = list_row(u, q, ptr_id(u, o->name) ? o->name : "", on);
                if (kind <= O_VIEW) {
                    struct rect a = R(q.x, q.y, 20, 28);
                    if (ui_hit(u, ptr_id(u, &o->open), a) & H_CLICK) o->open ^= 1;
                    icon(u->c, open ? "chevron-down" : "chevron-right", R(q.x + 4, q.y + 8, 12, 12), T.faint);
                }
                icon(u->c, IC[kind], R(q.x + 20, q.y + 6, 16, 16), on ? T.accent : T.dim);
                const char *cnt = o->count > 0 ? sfmt("%lld", (long long)o->count - 1) : "";
                float cw = text_w(F_REG, T.fs - 1.5f, cnt);
                text_in(u->c, R(q.x + 42, q.y, q.w - 52 - cw, 28), 0, F_MED, T.fs, o->name, T.text);
                text_in(u->c, R(q.x, q.y, q.w - 7, 28), A_RIGHT, F_REG, T.fs - 1.5f, cnt, T.faint);
                if (s & (H_CLICK | H_DBL) && u->mx > q.x + 20) {
                    if (kind <= O_VIEW) open_table(o->name, 0);
                    else open_table(o->of, 1);
                }
                if (s & H_RCLICK) snprintf(of, sizeof(of), "%s", o->name), menu_open(u, mid);
            }
            for (int k = 0; k < o->nc && open; k++) {
                struct dcol *c = &o->c[k];
                if (*find && !name && !strcasestr(c->name, find)) continue;
                q = R(in.x + 34, y, w - 34, 23), y += 23;
                if (q.y > r.y + r.h || q.y + 23 < r.y) continue;
                NOTE("column\t%s", c->name);
                int s = ui_hit(u, ptr_id(u, c), q);
                if (s & H_HOVER) round_fill(u->c, q, 5, T.hover);
                if (c->pk || c->to)
                    icon(u->c, c->pk ? "key" : "link", R(q.x + 4, q.y + 5, 13, 13), c->pk ? T.warn : T.accent);
                float cw = text_in(u->c, R(q.x + 24, q.y, q.w - 30, 23), 0, F_REG, T.fs - 0.5f, c->name, T.text);
                text_in(u->c, R(q.x + 30 + cw, q.y, q.w - 36 - cw, 23), A_RIGHT, F_REG, T.fs - 2.5f, c->type, T.faint);
                if (s & H_CLICK) {
                    if (t && t->kind == T_QUERY && busy != t) insert_text(u, t, sql_name(c->name));
                    else open_table(o->name, 0)->g.col = k;
                }
            }
        }
        y += 6;
    }
    scroll_end(u, r, &sc, y - in.y);
    struct dobj *o = db_obj(&D, of);
    if (!o) return;
    bool can = !D.fixed && o->kind == O_TABLE;
    int m = menu(u, mid,
        o->kind == O_TABLE ? can
                ? "table:Open|columns:Structure|code:Query with it|-|edit:Rename…|trash:Empty…|trash:Remove…|-|upload:Bring in CSV…|download:Export…|copy:Copy as SQL"
                : "table:Open|columns:Structure|code:Query with it|-|edit:!Rename…|trash:!Empty…|trash:!Remove…|-|upload:!Bring in CSV…|download:Export…|copy:Copy as SQL"
            : o->kind == O_VIEW
            ? "table:Open|columns:Structure|code:Query with it|-|edit:!Rename…|trash:!Empty…|trash:Remove…|-|upload:!Bring in CSV…|download:Export…|copy:Copy as SQL"
            : "table:Open its table|columns:!Structure|code:!Query with it|-|edit:!Rename…|trash:!Empty…|trash:Remove…|-|upload:!Bring in CSV…|download:!Export…|copy:Copy as SQL");
    if (m < 0) return;
    if (m == 0 || m == 1) open_table(o->kind <= O_VIEW ? o->name : o->of, o->kind <= O_VIEW ? m : 1);
    if (m == 2) {
        char *q = sqlite3_mprintf("SELECT * FROM %s\nLIMIT 100;\n", sql_name(o->name));
        open_query(q), sqlite3_free(q), run_soon = true;
    }
    if (m == 4) A.what = 1, snprintf(A.name, sizeof(A.name), "%s", o->name), strcpy(A.text, A.name);
    if (m == 5) A.what = 4, snprintf(A.name, sizeof(A.name), "%s", o->name);
    if (m == 6) A.what = 3, A.kind = o->kind, snprintf(A.name, sizeof(A.name), "%s", o->name);
    if (m == 8) open_table(o->name, 0), ask_file(PK_CSV, false, sfmt("Rows for %s", o->name), "", "csv tsv txt");
    if (m == 9) export_(sfmt("SELECT * FROM %s", sql_name(o->name)), o->name);
    if (m == 10) clipboard_set(o->sql, strlen(o->sql)), say("Copied", false);
}

static void strip(struct ui *u, struct rect r) {  // the tabs
    static const char *const IC[] = { "table", "code", "layers", "info" };
    fill(u->c, r, T.side);
    float w = clampf((r.w - 40) / MAX(ntab, 1), 70, 180);
    int shut = -1;
    for (int i = 0; i < ntab; i++) {
        struct rect q = R(r.x + i * w, r.y, w, r.h);
        bool on = i == cur;
        NOTE("tab\t%s", tab[i]->name);
        int h = ui_hit(u, ptr_id(u, tab[i]), q);
        if (on) fill(u->c, q, T.bg), fill(u->c, R(q.x, q.y, q.w, 2), T.accent);
        else if (h & H_HOVER) fill(u->c, q, T.hover);
        fill(u->c, R(q.x + q.w - 1, q.y + 7, 1, q.h - 14), T.line);
        bool x = on || h & H_HOVER;
        icon(u->c, busy == tab[i] ? "clock" : IC[tab[i]->kind], R(q.x + 10, q.y + (q.h - 14) / 2, 14, 14),
            on ? T.accent : T.faint);
        text_in(u->c, R(q.x + 30, q.y, q.w - (x ? 56 : 36), q.h), 0, on ? F_MED : F_REG, T.fs - 0.5f, tab[i]->name,
            on ? T.text : T.dim);
        if (h & H_PRESS) cur = i, E.t = NULL;
        if (h & H_HOVER && u->mpressed) shut = i;
        if (x && icon_button(u, R(q.x + q.w - 26, q.y + (q.h - 20) / 2, 20, 20), "close", "Close (Ctrl+W)", B_GHOST))
            shut = i;
    }
    if (icon_button(u, R(r.x + ntab * w + 6, r.y + 4, r.h - 8, r.h - 8), "plus", "New query (Ctrl+T)", B_GHOST))
        open_query("");
    if (ui_key(u, M_CTRL, 'W') && ntab) shut = cur;
    if (ui_key(u, M_CTRL, KEY_TAB) && ntab) cur = (cur + 1) % ntab;
    if (shut >= 0) {
        if (tab[shut]->kind == T_QUERY && busy != tab[shut]) {  // its text is still in the history
            char *s = ed_text(&tab[shut]->ed, NULL);
            keep_sql(s), free(s);
        }
        E.t = NULL, drop_tab(shut), u->again = true;
    }
}

static void start_view(struct ui *u, struct rect r) {
    static struct scroll sc;
    struct rect in = scroll_begin(u, r, &sc);
    float w = MIN(in.w - 48, 860), x = in.x + (in.w - w) / 2, y = in.y + MAX(16, (in.h - 520) / 2.6f);
    app_icon(u->c, "dbstudio", R(x, y, 64, 64));
    text_in(u->c, R(x + 82, y + 4, w - 90, 34), 0, F_BOLD, T.fs + 11, "Vectra DB Studio", T.text);
    text_in(u->c, R(x + 82, y + 38, w - 90, 24), 0, F_REG, T.fs + 0.5f,
        "Databases in one file, with sheets and with the language SQL.", T.dim);
    y += 88;
    static const struct {
        const char *ic, *t, *s;
        int go;
    } B4[] = {
        { "plus", "New database", "An empty file for your tables", 1 },
        { "folder-open", "Open a file", "SQLite: .db .sqlite .sqlite3", 2 },
        { "book", "Example: a bookshop", "Books, customers, 300 orders", 3 },
        { "bulb", "Learn SQL", "20 short lessons with a check", 4 },
        { "upload", "From a CSV file", "It becomes a table", 5 },
        { "code", "Just try something", "In memory, without a file", 6 },
    };
    int cols = w > 620 ? 3 : 2;
    float cw = (w - (cols - 1) * 12) / cols;
    for (int i = 0; i < 6; i++) {
        struct rect c = R(x + i % cols * (cw + 12), y + i / cols * 88, cw, 76);
        NOTE("button\t%s", B4[i].t);
        u64 id = ptr_id(u, &B4[i]);
        int h = ui_hit(u, id, c);
        card(u, c);
        if (h & H_HOVER) round_fill(u->c, c, T.rad, T.hover);
        round_fill(u->c, R(c.x + 14, c.y + 19, 38, 38), 10, alpha(T.accent, 0.16f)),
            icon(u->c, B4[i].ic, R(c.x + 23, c.y + 28, 20, 20), T.accent);
        text_in(u->c, R(c.x + 64, c.y + 16, c.w - 70, 22), 0, F_BOLD, T.fs + 0.5f, B4[i].t, T.text);
        text_in(u->c, R(c.x + 64, c.y + 38, c.w - 70, 20), 0, F_REG, T.fs - 1, B4[i].s, T.dim);
        if (!(h & H_CLICK)) continue;
        if (B4[i].go == 1) ask_file(PK_NEW, true, "New database", "database.db", "db sqlite sqlite3");
        if (B4[i].go == 2) ask_file(PK_OPEN, false, "Open a database", "", "db sqlite sqlite3 db3 sql");
        if (B4[i].go == 3) go(GO_SAMPLE, NULL);
        if (B4[i].go == 4) go(GO_LEARN, NULL), lesson_start(u);
        if (B4[i].go == 5)
            open_db(":memory:", false), ask_file(PK_CSV, false, "Make a table from a file", "", "csv tsv txt");
        if (B4[i].go == 6) open_db(":memory:", false), open_query("");
        if (D.h) return scroll_end(u, r, &sc, 400);
    }
    y += (6 + cols - 1) / cols * 88 + 12;
    if (O.nrecent) text_in(u->c, R(x, y, w, 24), 0, F_BOLD, T.fs + 1, "Used before", T.text), y += 30;
    for (int i = 0; i < O.nrecent; i++) {
        struct stat st;
        bool there = !stat(O.recent[i], &st);
        if (!there) continue;
        struct rect q = R(x, y, w, 40);
        NOTE("row\t%s", base_name(O.recent[i]));
        if (list_row(u, q, O.recent[i], false) & H_CLICK) {
            go(GO_OPEN, sfmt("%s", O.recent[i]));
            return scroll_end(u, r, &sc, 400);
        }
        file_icon(u->c, O.recent[i], false, R(q.x + 8, q.y + 6, 28, 28));
        text_in(u->c, R(q.x + 46, q.y, w * 0.4f - 46, 40), 0, F_MED, T.fs, base_name(O.recent[i]), T.text);
        text_in(u->c, R(q.x + w * 0.4f, q.y, w * 0.38f, 40), 0, F_REG, T.fs - 1, short_path(O.recent[i]), T.dim);
        text_in(u->c, R(q.x, q.y, w - 10, 40), A_RIGHT, F_REG, T.fs - 1,
            sfmt("%s · %s", size_str(st.st_size), when_str(st.st_mtime)), T.dim);
        y += 42;
    }
    scroll_end(u, r, &sc, y - in.y + 20);
}

static void top_bar(struct ui *u, struct rect b) {
    static const char mid[] = "database";
    b = inset2(b, 6, 7);
    if (!D.h) return text_in(u->c, b, 0, F_BOLD, T.fs + 1, "Vectra DB Studio", T.text), (void)0;
    if (icon_button(u, cut_left(&b, 32), "sidebar", "Show or hide the list (Ctrl+B)", O.side_off ? 0 : B_ON) ||
        ui_key(u, M_CTRL, 'B'))
        O.side_off ^= 1;
    cut_left(&b, 8);
    const char *name = *D.path == ':' ? "In memory" : base_name(D.path);
    struct rect q = cut_left(&b, clampf(text_w(F_BOLD, T.fs, name) + 62, 90, 260));
    u64 id = ptr_id(u, mid);
    NOTE("button\tdatabase");
    int h = ui_hit(u, id, q);
    round_fill(u->c, q, T.rad_s, h & H_HOVER ? T.hover : 0),
        icon(u->c, "server", R(q.x + 8, q.y + 8, 16, 16), T.accent);
    text_in(u->c, R(q.x + 32, q.y, q.w - 54, q.h), 0, F_BOLD, T.fs, name, T.text),
        icon(u->c, "chevron-down", R(q.x + q.w - 20, q.y + 10, 12, 12), T.dim);
    if (h & H_PRESS) menu_open_at(u, mid, q.x, q.y + q.h + 4);
    int m = menu(u, mid,
        "plus:New database…|folder-open:Open…\tCtrl+O|book:The bookshop example|-|info:About this file|copy:Save a copy…|download:Export as SQL…|terminal:Open in the terminal|-|close:Close the database");
    if (m == 0) ask_file(PK_NEW, true, "New database", "database.db", "db sqlite sqlite3");
    if (m == 1 || ui_key(u, M_CTRL, 'O')) ask_file(PK_OPEN, false, "Open a database", "", "db sqlite sqlite3 db3 sql");
    if (m == 2) go(GO_SAMPLE, NULL);
    if (m == 4) open_kind(T_INFO, "About");
    if (m == 5)
        ask_file(PK_COPY, true, "Save a copy", *D.path == ':' ? "database.db" : sfmt("copy of %s", base_name(D.path)),
            "db sqlite sqlite3");
    if (m == 6)
        ask_file(PK_DUMP, true, "The whole database as SQL",
            sfmt("%.*s.sql", (int)strcspn(base_name(D.path), "."), *D.path == ':' ? "database" : base_name(D.path)),
            "sql");
    if (m == 7)
        *D.path == ':' ? say("Save it as a file first", true)
                       : launch(sfmt("terminal -e sqlite3 %s", shell_quote(D.path)));
    if (m == 9) return go(GO_CLOSE, NULL);
    cut_left(&b, 8);
    if (button(u, cut_left(&b, 84), "plus|Query", 0) || ui_key(u, M_CTRL, 'T')) open_query("");
    cut_left(&b, 6);
    if (button(u, cut_left(&b, 100), "layers|Diagram", 0)) open_kind(T_MAP, "Diagram");
    if (icon_button(u, cut_right(&b, 32), "bulb", "Learn SQL", lesson >= 0 ? B_ON : 0)) {
        if (lesson >= 0) lesson = -1;
        else go(GO_LEARN, NULL), lesson_start(u);
    }
    if (D.fixed) cut_right(&b, 10), text_in(u->c, b, A_RIGHT, F_MED, T.fs, "may only be read", T.warn);
    if (!db_open_changes(&D)) return;
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 128), "save|Save changes", busy ? B_OFF : B_PRIMARY) || ui_key(u, M_CTRL, 'S'))
        save_changes(true);
    cut_right(&b, 6);
    if (icon_button(u, cut_right(&b, 32), "trash", "Forget all changes since the last saving", busy ? B_OFF : 0))
        forget_ask = true;
    cut_right(&b, 6);
    if (icon_button(u, cut_right(&b, 32), "undo", "Take the last change back (Ctrl+Z)", busy ? B_OFF : 0)) take_back();
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 46, &b);
    top_bar(u, b);
    if (u->dropped && !u->top_layer) take(u->dropped);
    if (!D.h) {
        if (ui_key(u, M_CTRL, 'O')) ask_file(PK_OPEN, false, "Open a database", "", "db sqlite sqlite3 db3 sql");
        start_view(u, r);
    } else {
        struct rect all = r;
        bool side = !O.side_off && u->w > 640;
        if (lesson >= 0) learn_view(u, cut_right(&r, MIN(330, u->w * 0.42f)));
        static float thin = 180;  // in narrow windows
        float *wide_ = u->w < 860 ? &thin : &O.side;
        if (side) sidebar(u, cut_left(&r, *wide_));
        strip(u, cut_top(&r, 34));
        struct tab *t = T_();
        if (run_soon && t && t->kind == T_QUERY && !busy) run_soon = false, run(t, false, false);
        if (!t) {
            empty_state(u, r, "table", D.n ? "Choose a table" : "This database is empty",
                D.n ? "Or write a query with Ctrl+T."
                    : "Make a table on the left, bring in a CSV file, or drop one here.");
        } else if (t->kind == T_TABLE) {
            struct dobj *o = db_obj(&D, t->name);
            struct rect bar = inset2(cut_top(&r, 46), 10, 7);
            if (o) {
                if (segmented(u, cut_left(&bar, 246), "Data|Structure|SQL", &t->view)) E.t = NULL;
                if (t->view == 0) data_view(u, r, bar, t);
                else if (t->view == 1) shape_view(u, r, bar, t);
                else {
                    size_t n;
                    char *s = ed_text(&t->ed, &n);
                    if (strcmp(s, o->sql)) ed_set(&t->ed, o->sql, strlen(o->sql));
                    free(s), t->ed.ro = true;
                    if (button(u, cut_right(&bar, 86), "copy|Copy", 0))
                        clipboard_set(o->sql, strlen(o->sql)), say("Copied", false);
                    cut_right(&bar, 6);
                    if (o->kind == O_TABLE && !o->own && !D.fixed &&
                        button(u, cut_right(&bar, 142), "code|Change as SQL", 0))
                        sql_change(o->name);
                    ed_view(u, inset2(r, 10, 6), &t->ed);
                }
            }
        } else if (t->kind == T_QUERY) query_view(u, r, t);
        else if (t->kind == T_MAP) map_view(u, r, t);
        else info_view(u, r, t);
        if (side) splitter(u, all, wide_, 150, 420, true);
        bool text_ = t && T_() == t && t->kind == T_QUERY && u->focus == ptr_id(u, &t->ed);
        if (!text_ && !E.t && ui_key(u, M_CTRL, 'Z')) take_back();
    }
    // questions, above everything else
    if (F.on) form_view(u);
    if (N.on) draft_view(u);
    if (I.on) index_view(u);
    if (S.on) sql_view(u);
    if (A.what) ask_view(u);
    if (C.on) csv_view(u);
    struct tab *t = T_();
    if (drop_ask && t && t->kind == T_TABLE) {
        i64 n = drop_b - drop_a + 1;
        int k = !D.direct && n <= 100 ? 1
                                      : confirm(u, sfmt("Delete %lld %s?", (long long)n, n > 1 ? "rows" : "row"),
                                            D.direct ? "This is saved at once and cannot be taken back."
                                                     : "Until you save, Ctrl+Z brings them back.",
                                            "Delete", "Cancel", B_DANGER);
        if (k) drop_ask = false;
        if (k == 1) drop_rows(t, drop_a, drop_b), u->again = true;
    } else drop_ask = false;
    if (forget_ask) {
        int k = confirm(u, "Forget all changes?", "The file stays as it was when it was last saved.", "Forget them",
            "Cancel", B_DANGER);
        if (k) forget_ask = false;
        if (k == 1) save_changes(false);
    }
    if (stop_ask) {
        int k = !busy || !busy->run.risky
            ? 2
            : confirm(u, "Stop it now?",
                  "This statement changes the file. When it is stopped in the middle, SQLite also forgets the other changes that you have not saved yet.",
                  "Stop it", "Let it run", B_DANGER);
        if (k) stop_ask = false;
        if (k == 1 && busy) busy->run.stop = true;
    }
    if (going) leave_view(u);
    if (filepick(u, &pick)) picked(pick.path), u->again = true;
    say_frame(u);
}

int app_sqlite3(int c, char **v) {
#ifndef VX_HOST
    if (!access("/usr/bin/sqlite3", X_OK)) execv("/usr/bin/sqlite3", v);  // the original program of the language pack
#endif
    return db_shell(c, v);
}

#ifdef VX_HOST
static int faults;
#define WANT(x, ...) ((x) ? (void)0 : (void)(faults++, fprintf(stderr, "wrong: " __VA_ARGS__), fputc('\n', stderr)))

static void run_now(struct tab *t, const char *sql) {
    dbrun_free(&t->run), t->run.d = &D, t->run.sql = strdup(sql);
    dbrun_all(&t->run), t->show = MAX(0, t->run.n - 1);
}

static int self_check(void) {  // the lessons, and what no script can do
    static struct win w;
    win = &w;
    db_open(&D, ":memory:"), db_sample(&D);
    struct tab *t = calloc(1, sizeof(*t));
    for (lesson = 0; lesson < LEN(L); lesson++) {
        learn_right = 0, run_now(t, L[lesson].example), lesson_check(t);
        WANT(learn_right != 1, "lesson %d takes its example for the answer", lesson + 1);
        WANT(!t->run.res[t->show].err, "the example of lesson %d: %s", lesson + 1, t->run.res[t->show].err);
        learn_right = 0, run_now(t, L[lesson].answer), lesson_check(t);
        WANT(learn_right == 1, "the answer of lesson %d: %s", lesson + 1, learn_says);
        WANT(t->run.res[t->show].changes || t->run.res[t->show].r.n || !strncmp(L[lesson].answer, "CREATE", 6),
            "the answer of lesson %d finds nothing", lesson + 1);
    }
    for (int i = 0; i < LEN(SNIP); i++) {
        run_now(t, SNIP[i][1]);
        WANT(!t->run.res[t->show].err, "the example “%s”: %s", SNIP[i][0], t->run.res[t->show].err);
    }
    fprintf(stderr, "%d lessons, %d examples\n", LEN(L), LEN(SNIP));
    lesson = -1;
    // a large table, read in parts; changes in the middle; more steps back than there are savepoints
    char path[] = "/tmp/vectra-db-XXXXXX";
    close(mkstemp(path));
    db_open(&D, path);
    db_do(&D, "CREATE TABLE n (id INTEGER PRIMARY KEY, x REAL, s TEXT)");
    db_do(&D,
        "WITH RECURSIVE c(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM c WHERE i < 200000) INSERT INTO n SELECT i * 2, i * 0.5, 'row ' || i || ' 100%%_' FROM c");
    look_again();
    struct tab *n = open_table("n", 0);
    double worst = 0;
    for (int i = 0; i < 60; i++) {
        i64 at = (i * 7919LL) % 200000;
        bool other = n->sort != (i < 30 ? -1 : 1) || n->desc != (i >= 45);
        n->g.top = at, n->sort = i < 30 ? -1 : 1, n->desc = i >= 45, n->stale |= other;
        double t0 = now_s();
        load(n);
        if (other) fprintf(stderr, "sorted in %.0f ms\n", (now_s() - t0) * 1000);
        else worst = MAX(worst, now_s() - t0);
        struct cell c = rows_at(&n->r, at - n->first, 1);
        i64 want = n->sort == 1 && n->desc ? 200000 - at : at + 1;
        WANT(n->total == 200000 && c.i == want * 2, "row %lld is %lld", (long long)at, (long long)c.i);
    }
    fprintf(stderr, "worst time for a part: %.0f ms\n", worst * 1000);
    n->sort = -1, strcpy(n->filter, "199999 100%_"), n->g.top = 0, n->stale = true, load(n);
    WANT(n->total == 1, "%lld rows contain a text with special letters", (long long)n->total);
    strcpy(n->filter, "id between 11 and 20 or s regexp '^row 77 '"), n->stale = true, load(n);
    WANT(n->total == 6 && n->where, "%lld rows meet the condition", (long long)n->total);
    *n->filter = 0, n->stale = true, load(n);
    for (int i = 0; i < 250; i++) {
        if (change_begin(n)) change_end(put_typed(n, 5, 5, 2, sfmt("step %d", i)));
        load(n);
    }
    for (int i = 0; i < 40; i++) db_undo(&D);
    n->stale = true, load(n);
    struct cell c = rows_at(&n->r, 5 - n->first, 3);
    WANT(c.t == SQLITE_TEXT && !strcmp(c.s, "step 209"), "after 40 steps back: %s", cell_line(&c));
    int back = 0;
    while (db_undo(&D)) back++;
    WANT(back >= 9 && back <= 100 && db_open_changes(&D), "%d more steps back", back);
    db_end(&D, false), n->stale = true, load(n), c = rows_at(&n->r, 5 - n->first, 3);
    WANT(!strcmp(c.s, "row 6 100%_"), "after forgetting everything: %s", cell_line(&c));
    // somebody else changes the file
    struct db other = { 0 };
    db_open(&other, path), other.direct = true;
    WANT(db_do(&other, "DELETE FROM n WHERE id < 100"), "the other program: %s", other.err);
    WANT(!change_begin(n), "a change by another program is not noticed");
    load(n);  // it is stale since then
    WANT(n->total == 199951 && change_begin(n) && change_end(put_typed(n, 0, 0, 2, "mine")), "after reading it again");
    WANT(!db_do(&other, "DELETE FROM n"), "two programs write at the same time");
    db_end(&D, true), db_close(&other);
    char *mine = db_str(&D, "SELECT s FROM n WHERE id = 100"), *ok = db_str(&D, "PRAGMA integrity_check");
    WANT(!strcmp(mine, "mine") && !strcmp(ok, "ok"), "the file at the end");
    free(mine), free(ok), dbrun_free(&t->run), free(t), drop_tab(0);
    db_close(&D), unlink(path);
    fprintf(stderr, "%s\n", faults ? "something is wrong" : "everything is in order");
    return faults > 0;
}
#endif

int app_dbstudio(int c, char **v) {
    prefs_load();
#ifdef VX_HOST
    if (c > 1 && !strcmp(v[1], "--check")) return self_check();
#endif
    recall();
    win = win_open("Vectra DB Studio", "dbstudio", 1180, 760, 0, frame, NULL);
    win->may_close = may_close;
    if (c > 1) take(v[1]);
    int r = app_run();
    remember();
    return r;
}
