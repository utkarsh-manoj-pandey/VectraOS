// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Notepad: plain text files, several at once, for everything that is not a program or a document.
#include "edit.h"
#include "office.h"

static struct pad {
    struct edit e;
    char path[PATH_MAX], name[128];
    time_t at;
} *tab[24];

static int nt, cur, find_, found_, close_, quit_;
static struct picker pick;
static bool saving, wrap = true, nums, focus_ = true, going, status_ = true;
static int font = 0;
static float zoom = 1;
static char line_no[16];
static struct win *win;

static const char *conf(void) { return config_path("notepad"); }

static void remember(void) {
    FILE *f = fopen(conf(), "we");
    if (!f) return;
    fprintf(f, "%d %d %d %d %g\n", wrap, nums, font, status_, zoom);
    fclose(f);
}

static struct pad *add(void) {
    if (nt == LEN(tab)) {
        say("There are 24 files open. Close one first.", true);
        return NULL;
    }
    struct pad *p = calloc(1, sizeof(*p));
    ed_init(&p->e);
    snprintf(p->name, sizeof(p->name), "Untitled");
    tab[cur = nt++] = p;
    focus_ = true;
    return p;
}

static time_t mtime(const char *p) {
    struct stat s;
    return stat(p, &s) ? 0 : s.st_mtime;
}

static bool unused_(const struct pad *p) { return !*p->path && !ed_dirty(&p->e) && p->e.nl == 1 && !p->e.ln[0].n; }

static void open_(const char *path) {
    char full[PATH_MAX];
    if (!realpath(path, full)) snprintf(full, sizeof(full), "%s", path);
    for (int i = 0; i < nt; i++)
        if (!strcmp(tab[i]->path, full)) {
            cur = i;
            focus_ = true;
            return;
        }
    struct pad *p = nt && unused_(tab[cur]) ? tab[cur] : add();
    if (!p) return;
    if (!access(full, F_OK) && ed_load(&p->e, full)) {
        say(errno == EILSEQ ? "This is not a text file." : sfmt("The file cannot be opened: %s", strerror(errno)),
            true);
        return;
    }
    snprintf(p->path, sizeof(p->path), "%s", full);
    snprintf(p->name, sizeof(p->name), "%s", base_name(full));
    p->at = mtime(full);
    focus_ = true;
}

static bool store(struct pad *p, const char *path) {
    int was = p->e.enc;
    if (ed_save(&p->e, path)) {
        say(sfmt("The file cannot be saved: %s", strerror(errno)), true);
        return false;
    }
    snprintf(p->path, sizeof(p->path), "%s", path);
    snprintf(p->name, sizeof(p->name), "%s", base_name(path));
    p->at = mtime(path);
    say(was == p->e.enc ? "Saved" : "Saved as UTF-8: Windows 1252 does not have all of these letters.", false);
    return true;
}

static void ask_name(struct pad *p) {
    pick = (struct picker){ .open = true, .save = true, .title = "Save as" };
    snprintf(pick.name, sizeof(pick.name), "%s", *p->path ? p->name : "Untitled.txt");
    saving = true;
}

static bool save(void) {
    struct pad *p = tab[cur];
    if (*p->path) return store(p, p->path);
    ask_name(p);
    return false;
}

static void drop(int i) {
    ed_free(&tab[i]->e);
    free(tab[i]);
    memmove(tab + i, tab + i + 1, (--nt - i) * sizeof(*tab));
    cur = CLAMP(cur > i ? cur - 1 : cur, 0, MAX(nt - 1, 0));
    focus_ = true;
}

static void shut(int i) {  // asks when something would be lost
    cur = i;
    if (ed_dirty(&tab[i]->e)) close_ = 1;
    else {
        drop(i);
        if (!nt) add();
    }
}

static void words(struct edit *e, int *w, int *c) {
    static int rev = -1, ww, cc;
    static struct edit *was;
    if (was != e || rev != e->rev) {
        ww = cc = 0;
        for (int l = 0; l < e->nl; l++) {
            bool in = false;
            for (int i = 0; i < e->ln[l].n; i++) {
                u8 ch = e->ln[l].s[i];
                cc += (ch & 0xC0) != 0x80;
                bool sp = isspace(ch);
                ww += !sp && !in;
                in = !sp;
            }
        }
        cc += e->nl - 1;
        was = e;
        rev = e->rev;
    }
    *w = ww;
    *c = cc;
}

static int column(const struct edit *e) {
    int n = 1;
    for (int i = 0; i < e->c[0].p.c; i++) n += (e->ln[e->c[0].p.l].s[i] & 0xC0) != 0x80;
    return n;
}

static void insert_date(struct edit *e) {
    char b[64];
    time_t t = time(NULL);
    strftime(b, sizeof(b), "%Y-%m-%d %H:%M", localtime(&t));
    ed_insert(e, b, strlen(b));
}

static void tabs(struct ui *u, struct rect r) {
    float w = MIN(190, (r.w - 36) / MAX(nt, 1));
    int kill_ = -1;
    for (int i = 0; i < nt; i++) {
        struct rect c = R(r.x + i * w, r.y + 5, w - 4, r.h - 10);
        NOTE("tab\t%s", tab[i]->name);
        int h = ui_hit(u, 900 + i, R(c.x, c.y, c.w - 26, c.h));
        if (i == cur || h & H_HOVER) round_fill(u->c, c, 8, i == cur ? T.press : T.hover);
        bool d = ed_dirty(&tab[i]->e);
        text_in(u->c, R(c.x + 10, c.y, c.w - 38, c.h), 0, i == cur ? F_MED : F_REG, T.fs - 0.5f, tab[i]->name,
            i == cur ? T.text : T.dim);
        if (d) disc(u->c, c.x + c.w - 32, c.y + c.h / 2, 3, T.accent);
        if (icon_button(u, R(c.x + c.w - 25, c.y + (c.h - 22) / 2, 22, 22), "close",
                nt > 1 || !unused_(tab[i]) ? "Close (Ctrl+W)" : NULL, 0))
            kill_ = i;
        if (h & H_PRESS) cur = i, focus_ = true;
    }
    if (icon_button(u, R(r.x + nt * w + 2, r.y + (r.h - 28) / 2, 28, 28), "plus", "New (Ctrl+N)", 0)) add();
    if (kill_ >= 0) shut(kill_);
}

static bool all_saved(void) {
    for (int i = 0; i < nt; i++)
        if (ed_dirty(&tab[i]->e)) {
            cur = i;
            return false;
        }
    return true;
}

static bool may_close(void *d) {
    (void)d;
    if (all_saved()) return true;
    close_ = quit_ = 1;
    return false;
}

static void menus(struct ui *u, struct rect r) {
    struct pad *p = tab[cur];
    struct edit *e = &p->e;
    bool sel = e->c[0].p.l != e->c[0].a.l || e->c[0].p.c != e->c[0].a.c;
    int k = menu_button(u, cut_left(&r, 46), "File",
        sfmt(
            "file-plus:New\tCtrl+N|folder-open:Open…\tCtrl+O|save:Save\tCtrl+S|copy:Save as…\tCtrl+Shift+S|-|%srefresh:Read again from the disk|%sfolder:Show in Files|-|close:Close\tCtrl+W",
            *p->path ? "" : "!", *p->path ? "" : "!"));
    if (k == 0) add();
    else if (k == 1) pick = (struct picker){ .open = true, .title = "Open a text file" }, saving = false;
    else if (k == 2) save();
    else if (k == 3) ask_name(p);
    else if (k == 5) {
        if (ed_load(e, p->path)) say(sfmt("The file cannot be read: %s", strerror(errno)), true);
        p->at = mtime(p->path);
    } else if (k == 6) launch(sfmt("files --select %s", shell_quote(p->path)));
    else if (k == 8) shut(cur);
    p = tab[cur];
    e = &p->e;
    static const int DO[] = { ED_UNDO, ED_REDO, 0, ED_CUT, ED_COPY, ED_PASTE, ED_ALL };
    k = menu_button(u, cut_left(&r, 46), "Edit",
        sfmt(
            "undo:Undo\tCtrl+Z|redo:Redo\tCtrl+Y|-|cut:%sCut\tCtrl+X|copy:%sCopy\tCtrl+C|paste:Paste\tCtrl+V|list-check:Select all\tCtrl+A|-|search:Find\tCtrl+F|repeat:Replace\tCtrl+H|arrow-down:Go to line…\tCtrl+G|-|clock:Insert date and time\tF5|sort:Sort the lines|font:To upper case|font:To lower case|eraser:Remove spaces at the ends of lines",
            sel ? "" : "!", sel ? "" : "!"));
    if (k >= 0 && k <= 6) ed_do(u, e, DO[k]);
    else if (k == 8 || k == 9) find_ = k - 7;
    else if (k == 10) going = true;
    else if (k == 12) insert_date(e);
    else if (k == 13) ed_do(u, e, ED_SORT);
    else if (k == 14) ed_do(u, e, ED_UPPER);
    else if (k == 15) ed_do(u, e, ED_LOWER);
    else if (k == 16) ed_do(u, e, ED_TRIM);
    k = menu_button(u, cut_left(&r, 50), "View",
        sfmt(
            "wrap:%sLines end at the window|list-number:%sLine numbers|minus:%sStatus bar|-|font:%sWith all letters the same width|font:%sSans serif|font:%sSerif|-|zoom-in:Larger\tCtrl++|zoom-out:Smaller\tCtrl+-|zoom-in:Normal size\tCtrl+0",
            wrap ? "*" : "", nums ? "*" : "", status_ ? "*" : "", font == 0 ? "*" : "", font == 1 ? "*" : "",
            font == 2 ? "*" : ""));
    if (k == 0) wrap = !wrap;
    else if (k == 1) nums = !nums;
    else if (k == 2) status_ = !status_;
    else if (k >= 4 && k <= 6) font = k - 4;
    else if (k == 8) zoom = MIN(zoom + 0.1f, 4);
    else if (k == 9) zoom = MAX(zoom - 0.1f, 0.5f);
    else if (k == 10) zoom = 1;
    if (k >= 0) {
        remember();
        focus_ = true;
    }
}

static void status(struct ui *u, struct rect r, struct pad *p) {
    struct edit *e = &p->e;
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line);
    int w, c;
    words(e, &w, &c);
    struct rect a = inset2(r, 12, 0);
    if (button(u, cut_right(&a, 90), e->crlf ? "Windows ends" : "Linux ends", B_SMALL | B_GHOST)) {
        e->crlf = !e->crlf;
        e->saved = -1;  // the file is different now
    }
    const char *k = ed_enc(e);
    if (button(u, cut_right(&a, text_w(F_REG, T.fs - 1, k) + 26), k, B_SMALL | B_GHOST)) menu_open(u, "letters");
    ed_enc_menu(u, e, "letters");
    text_in(u->c, cut_right(&a, 60), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f%%", zoom * 100), T.dim);
    char *s = ed_sel(e);
    int sl = 0;
    for (const char *q = s; q && *q; q++) sl += (*q & 0xC0) != 0x80;
    free(s);
    text_in(u->c, a, 0, F_REG, T.fs - 1,
        sfmt("Line %d, column %d%s     %d words, %d characters", e->c[0].p.l + 1, column(e),
            sl ? sfmt(" (%d selected)", sl) : "", w, c),
        T.dim);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 42, &b);
    menus(u, cut_left(&b, 150));
    tabs(u, b);
    struct pad *p = tab[cur];
    struct edit *e = &p->e;
    if (status_) status(u, cut_bottom(&r, 28), p);
    if (find_ && found_ != find_) u->focus = 0;  // the keys go to the field now
    found_ = find_;
    if (find_) {
        static bool cased;
        int what = 0;
        bool on = find_fields(
            u, &r, e->find, sizeof(e->find), find_ == 2 ? e->repl : NULL, sizeof(e->repl), &cased, e->f_n, &what);
        e->f_case = cased;
        if (what == FIND_TYPED || what == FIND_CASE) e->f_n = ed_find(e, 1, true);
        else if (what == FIND_NEXT) e->f_n = ed_find(e, 1, false);
        else if (what == FIND_PREV) e->f_n = ed_find(e, -1, false);
        else if (what == FIND_ONE) ed_replace(e, false), e->f_n = ed_find(e, 1, false);
        else if (what == FIND_ALL) say(sfmt("%d replaced", ed_replace(e, true)), false), e->f_n = 0;
        if (what) u->again = true;
        if (!on) {
            find_ = 0;
            *e->find = 0;
            focus_ = true;
        }
    }
    if (p->at && *p->path && u->state & 1) {
        time_t t = mtime(p->path);
        if (t && t != p->at) {
            p->at = t;
            if (!ed_dirty(e)) {
                int l = e->c[0].p.l;
                ed_load(e, p->path);
                ed_goto(e, l, 0);
                say("Another program has changed the file. This is the new text.", false);
            } else say("Another program has changed this file on the disk.", true);
        }
        ui_wake(u, 3);
    }
    static const int F[] = { F_MONO, F_REG, F_SERIF };
    e->font = F[font];
    e->size = (P.font_size + (font == 2 ? 2 : 1)) * zoom;
    e->wrap = wrap;
    e->nums = nums;
    e->code = e->complete = false;
    if (focus_ && !find_) {
        u->focus = ptr_id(u, e);
        focus_ = false;
    }
    fill(u->c, r, T.bg);
    if (!nums) cut_left(&r, 12);
    cut_top(&r, 6);
    if (u->mods & M_CTRL && u->wheel && inside(r, u->mx, u->my)) {
        zoom = clampf(zoom - wheel_steps(u, 1) * 0.1f, 0.5f, 4);
        u->wheel = 0;
    }
    ed_view(u, r, e);
    if (u->rpressed && inside(r, u->mx, u->my)) menu_open(u, "text");
    static const int DO[] = { ED_CUT, ED_COPY, ED_PASTE, 0, ED_ALL };
    int k = menu(u, "text", "cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|-|list-check:Select all\tCtrl+A");
    if (k >= 0) ed_do(u, e, DO[k]);

    if (going) {
        int g = ask_text(u, "Go to line", sfmt("1 to %d", e->nl), line_no, sizeof(line_no), "Go");
        if (g) going = false, focus_ = true;
        if (g == 1 && atoi(line_no) > 0) ed_goto(e, MIN(atoi(line_no), e->nl) - 1, 0);
        if (g) *line_no = 0;
    }
    bool done = false;
    if (close_ && !pick.open) {
        int a =
            ask3(u, "Save the changes?", sfmt("“%s” has changes that are not saved.", p->name), "Save", "Don't save");
        if (a == 2) close_ = quit_ = 0;
        else if (a == 3) done = true;
        else if (a == 1) done = save();
    }
    if (pick.open && filepick(u, &pick)) {
        if (saving) done = store(p, pick.path) && close_;
        else open_(pick.path);
    } else if (!pick.open && saving && close_ && !done && *p->path == 0 && ed_dirty(e))
        close_ = quit_ = 0;  // cancelled
    if (!pick.open) saving = false;
    if (done) {
        close_ = 0;
        drop(cur);
        if (quit_ && all_saved()) win_close(win);
        else if (quit_) close_ = 1;
        if (!nt) add();
        u->again = true;
    }
    if (!pick.open && !close_ && !going) {
        if (ui_key(u, M_CTRL, 'N') || ui_key(u, M_CTRL, 'T')) add();
        else if (ui_key(u, M_CTRL, 'O')) pick = (struct picker){ .open = true, .title = "Open a text file" };
        else if (ui_key(u, M_CTRL, 'S')) save();
        else if (ui_key(u, M_CTRL | M_SHIFT, 'S')) ask_name(p);
        else if (ui_key(u, M_CTRL, 'W')) shut(cur);
        else if (ui_key(u, M_CTRL, 'F')) find_ = 1;
        else if (ui_key(u, M_CTRL, 'H')) find_ = 2;
        else if (ui_key(u, M_CTRL, 'G')) going = true;
        else if (ui_key(u, 0, KEY_F5)) insert_date(e);
        else if (ui_key(u, M_CTRL, KEY_TAB)) cur = (cur + 1) % nt, focus_ = true;
        else if (ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL, '=')) zoom = MIN(zoom + 0.1f, 4);
        else if (ui_key(u, M_CTRL, '-')) zoom = MAX(zoom - 0.1f, 0.5f);
        else if (ui_key(u, M_CTRL, '0')) zoom = 1;
    }
    if (u->dropped) open_(u->dropped);
    static char was[200];
    const char *t = sfmt("%s%s – Vectra Notepad", ed_dirty(&tab[cur]->e) ? "• " : "", tab[cur]->name);
    if (strcmp(was, t)) win_title(win, strcpy(was, t));
    say_frame(u);
}

int app_notepad(int c, char **v) {
    prefs_load();
    char *b = read_file(conf(), NULL);
    int f = 0, w = 1, n = 0, s = 1;
    if (b && sscanf(b, "%d %d %d %d %g", &w, &n, &f, &s, &zoom) == 5) {
        wrap = w;
        nums = n;
        font = CLAMP(f, 0, 2);
        status_ = s;
        zoom = clampf(zoom, 0.5f, 4);
    }
    free(b);
    win = win_open("Vectra Notepad", "notepad", 760, 520, 0, frame, NULL);
    win->may_close = may_close;
    for (int i = 1; i < c; i++) open_(v[i]);
    if (!nt) add();
    return app_run();
}
