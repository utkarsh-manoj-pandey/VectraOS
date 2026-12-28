// SPDX-License-Identifier: GPL-3.0-or-later
#include "office.h"

struct office *O;
static char recent[12][PATH_MAX], recover[8][PATH_MAX];
static int nrecent, nrecover;

// ---- recent files and copies --------------------------------------------------------------------
static const char *recent_file(void) { return config_path(sfmt("%s-recent", O->app)); }

static void recent_load(void) {
    nrecent = 0;
    char *t = read_file(recent_file(), NULL);
    for (char *p = t, *e; p && *p && nrecent < 12; p = e + 1) {
        e = strchr(p, '\n');
        if (e) *e = 0;
        if (*p && !access(p, F_OK)) snprintf(recent[nrecent++], PATH_MAX, "%s", p);
        if (!e) break;
    }
    free(t);
}

static void remember(const char *p) {
    char full[PATH_MAX];
    if (!realpath(p, full)) return;
    recent_load();
    struct str o = { 0 };
    put(&o, full, -1);
    put(&o, "\n", 1);
    int n = 1;
    for (int i = 0; i < nrecent && n < 12; i++)
        if (strcmp(recent[i], full)) {
            put(&o, recent[i], -1);
            put(&o, "\n", 1);
            n++;
        }
    write_file(recent_file(), o.b, o.n);
    free(o.b);
    recent_load();
}

static const char *keep_dir(void) {
    static char p[PATH_MAX - 100];
    snprintf(p, sizeof(p), "%s/.local/share/%s", home_dir(), O->app);
    mkdirs(p);
    return p;
}

static const char *keep_name(const char *ext) { return sfmt("%s/%d.%s", keep_dir(), getpid(), ext); }

// the file with the name of the document
static const char *note_of(const char *kept) {
    return sfmt("%.*s.txt", (int)(strlen(kept) - strlen(O->ext) - 1), kept);
}

static void unkeep(void) {
    unlink(keep_name(O->ext));
    unlink(keep_name("txt"));
    O->kept_rev = O->rev();
}

static void keep_copy(void) {
    char p[PATH_MAX], err[200];
    snprintf(p, sizeof(p), "%s", keep_name(O->ext));
    O->store(p, err, sizeof(err));
    write_file(keep_name("txt"), O->name, strlen(O->name));
    O->kept_rev = O->rev();
    O->kept_at = now_s();
}

static void find_kept(void) {
    nrecover = 0;
    DIR *q = opendir(keep_dir());
    struct dirent *e;
    while (q && (e = readdir(q)) && nrecover < 8) {
        int pid = atoi(e->d_name);
        if (!pid || !ext_in(e->d_name, O->ext) || pid == getpid() || !kill(pid, 0) || errno == EPERM) continue;
        snprintf(recover[nrecover++], PATH_MAX, "%s/%s", keep_dir(), e->d_name);
    }
    if (q) closedir(q);
}

void of_keep(struct ui *u) {
    if (O->start || headless || O->rev() == O->kept_rev || !O->dirty()) return;
    double since = u->t - O->kept_at;
    if (since <= 30) {
        ui_wake(u, 31 - since);
        return;
    }
    if (u->t - O->changed_at > 1.5 || since > 90) keep_copy();
    else ui_wake(u, 1.6);
}

// ---- opening and saving -------------------------------------------------------------------------
static void opened(void) {
    O->start = O->asked_loss = false;
    O->take_focus = true;
    O->kept_rev = O->rev();
}

void of_new(int k) {
    O->fresh(k);
    opened();
    *O->path = 0;
    strcpy(O->name, "Untitled");
}

void of_new_window(void) {
    if (O->start || (!*O->path && !O->dirty())) of_new(0);
    else launch(sfmt("%s --new", O->app));
}

bool of_open(const char *p) {
    char err[200] = "";
    if (O->load(p, err, sizeof(err))) {
        say(sfmt("“%s” cannot be opened: %s", base_name(p), err), true);
        return false;
    }
    opened();
    char q[PATH_MAX];
    snprintf(O->path, sizeof(O->path), "%s", realpath(p, q) ? q : p);
    snprintf(O->name, sizeof(O->name), "%s", base_name(O->path));
    remember(O->path);
    return true;
}

void of_open_any(const char *p) {
    if (O->start || (!O->dirty() && !*O->path)) of_open(p);
    else launch(sfmt("%s %s", O->app, shell_quote(p)));
}

void of_home(void) {
    if (O->dirty()) launch(O->app);
    else {
        O->start = true;
        recent_load();
        find_kept();
    }
}

void of_pick(int what, const char *title, const char *exts) {
    struct picker *k = &O->pick;
    memset(k, 0, offsetof(struct picker, sc));
    k->open = true;
    k->loaded = false;
    O->pick_for = what;
    k->save = what == PICK_SAVE || what == PICK_EXPORT;
    k->exts = what >= PICK_OTHER ? exts : O->reads;
    k->kinds = what == PICK_SAVE ? O->kinds : NULL;
    static char open_title[60];
    snprintf(open_title, sizeof(open_title), "Open a %s", O->what);
    k->title = what == PICK_OPEN ? open_title
        : what == PICK_EXPORT    ? "Export as PDF"
        : what == PICK_SAVE      ? "Save as"
                                 : title;
    if (*O->path && what < PICK_OTHER) {
        snprintf(k->dir, sizeof(k->dir), "%s", O->path);
        char *s = strrchr(k->dir, '/');
        if (s) s[s == k->dir] = 0;
    } else {
        snprintf(k->dir, sizeof(k->dir), "%s/%s", home_dir(), what >= PICK_OTHER ? "Pictures" : "Documents");
        if (access(k->dir, F_OK)) snprintf(k->dir, sizeof(k->dir), "%s", home_dir());
    }
    if (!k->save) return;
    char b[200];
    snprintf(b, sizeof(b), "%s", *O->path ? O->name : "");
    char *dot = strrchr(b, '.');
    if (dot) *dot = 0;
    if (!*b) O->suggest(b, 60);
    for (char *q = b; *q; q++)
        if (*q == '/' || (u8)*q < 32) *q = ' ';
    if (!*b) snprintf(b, sizeof(b), "%c%s", toupper(*O->what), O->what + 1);
    snprintf(k->name, sizeof(k->name), "%s.%s", b, what == PICK_EXPORT ? "pdf" : O->ext);
}

static bool save_to(const char *p) {
    char err[200] = "";
    if (O->store(p, err, sizeof(err))) {
        say(sfmt("“%s” cannot be saved: %s", base_name(p), err), true);
        return false;
    }
    if (p != O->path) snprintf(O->path, sizeof(O->path), "%s", p);
    snprintf(O->name, sizeof(O->name), "%s", base_name(O->path));
    O->saved(true);
    remember(O->path);
    unkeep();
    say("Saved", false);
    return true;
}

bool of_save(void) {
    if (!*O->path || !ext_in(O->path, O->writes)) {
        of_pick(PICK_SAVE, NULL, NULL);
        return false;
    }
    if ((*O->loss() || (O->poor && *O->poor(O->path))) && !O->asked_loss) {
        O->loss_ask = true;
        return false;
    }
    return save_to(O->path);
}

static void export_pdf(const char *p) {
    if (O->pdf(p)) say(sfmt("The PDF cannot be written: %s", strerror(errno)), true);
    else say(sfmt("“%s” is ready", base_name(p)), false);
}

// ---- parts of the window ------------------------------------------------------------------------
int of_bar(struct ui *u, struct rect *b, bool undo, bool redo) {
    int r = 0;
    if (icon_button(u, center(cut_left(b, 34), 30, 30), "menu", "Menu", 0)) r = OF_MENU;
    if (!O->start) {
        if (icon_button(u, center(cut_left(b, 32), 30, 30), "save", "Save (Ctrl+S)", 0)) r = OF_SAVE;
        if (icon_button(u, center(cut_left(b, 32), 30, 30), "undo", "Undo (Ctrl+Z)", undo ? 0 : B_OFF)) r = OF_UNDO;
        if (icon_button(u, center(cut_left(b, 32), 30, 30), "redo", "Redo (Ctrl+Y)", redo ? 0 : B_OFF)) r = OF_REDO;
        if (b->w > 260 && button(u, center(cut_right(b, 76), 70, 29), "download|PDF", 0)) r = OF_PDF;
    }
    text_in(u->c, inset2(*b, 10, 0), A_CENTER, F_BOLD, T.fs,
        O->start ? sfmt("Vectra Office %s", O->title) : sfmt("%s%s", O->dirty() ? "• " : "", O->name),
        u->state & 1 ? T.text : T.dim);
    return r;
}

void of_warn(struct ui *u, struct rect *r) {
    const char *l = O->loss();
    if (!*l || O->asked_loss) return;
    struct rect k = cut_top(r, 36);
    fill(u->c, k, alpha(T.warn, 0.15f));
    k = inset2(k, 12, 4);
    icon(u->c, "info", R(k.x, k.y + 6, 16, 16), T.warn);
    if (button(u, cut_right(&k, 44), "OK", B_SMALL)) {
        O->asked_loss = true;
        u->again = true;
    }
    text_in(u->c, R(k.x + 26, k.y, k.w - 30, k.h), 0, F_REG, T.fs - 0.5f,
        sfmt("This file contains %s. %s cannot show and save them.", l, O->title), T.text);
}

static bool file_line(struct ui *u, struct rect k, const char *p, bool kept) {  // true: the list has changed
    struct stat st;
    if (stat(p, &st)) return false;
    char title[256], dir[PATH_MAX];
    snprintf(title, sizeof(title), "%s", base_name(p));
    snprintf(dir, sizeof(dir), "%s", kept ? sfmt("Found after %s was interrupted", O->title) : p);
    if (kept) {
        char *q = read_file(note_of(p), NULL);
        if (q && *q) snprintf(title, sizeof(title), "%s", q);
        free(q);
    } else {
        char *s = strrchr(dir, '/');
        if (s) *s = 0;
    }
    struct rect del = R(0, 0, 0, 0);
    if (kept) del = cut_right(&k, 40);
    int h = list_row(u, k, p, false);
    file_icon(u->c, kept ? sfmt("x.%s", O->ext) : p, false, R(k.x + 8, k.y + 8, 24, 24));
    const char *hm = home_dir();
    bool in = !kept && !strncmp(dir, hm, strlen(hm));
    struct rect q = R(k.x + 42, k.y, k.w - 52, k.h), when = cut_right(&q, 130);
    text_in(u->c, when, A_RIGHT, F_REG, T.fs - 1, when_str(st.st_mtime), T.faint);
    text_in(u->c, R(q.x, q.y + 3, q.w, 18), 0, F_MED, T.fs, title, T.text);
    text_in(u->c, R(q.x, q.y + 20, q.w, 16), 0, F_REG, T.fs - 2, in ? sfmt("~%s", dir + strlen(hm)) : dir, T.dim);
    if (kept && icon_button(u, center(del, 30, 30), "trash", "Move it to the trash", 0)) {
        trash_file(p);
        unlink(note_of(p));
        find_kept();
        u->again = true;
        return true;
    }
    if (!(h & H_CLICK)) return false;
    u->again = true;
    if (!kept) {
        of_open(p);
        return true;
    }
    char err[200], from[PATH_MAX];
    snprintf(from, sizeof(from), "%s", p);
    if (O->load(from, err, sizeof(err))) {
        say(err, true);
        return true;
    }
    opened();
    O->saved(false);
    *O->path = 0;
    snprintf(O->name, sizeof(O->name), "%s", title);
    keep_copy();
    unlink(from);
    unlink(note_of(from));
    return true;
}

void of_start(struct ui *u, struct rect r) {
    fill(u->c, r, T.bg);
    struct rect c = scroll_begin(u, r, &O->sc);
    float w = MIN(r.w - 40, 860), x = r.x + (r.w - w) / 2, y = c.y + 26;
    text(u->c, F_BOLD, T.fs + 9, x, y, sfmt("New %s", O->what), T.text);
    y += 42;
    int cols = MAX(2, (int)((w + 16) / (O->ratio > 1 ? 140 : 200)));
    float cw = (w - (cols - 1) * 16) / cols, ph = cw * O->ratio;
    for (int i = 0; i < O->ntmpl; i++) {
        struct rect k = R(x + i % cols * (cw + 16), y + i / cols * (ph + 40), cw, ph);
        const char *n = O->tmpl(i);
        u64 id = ui_id(u, n, 0, 0);
        int h = ui_hit(u, id, R(k.x, k.y, k.w, ph + 26));
        bool f = focusable(u, id, k);
        if (k.y > r.y + r.h || k.y + k.h + 30 < r.y) {
            if (h & H_CLICK) of_new(i);
            continue;
        }
        shadow(u->c, k, 4, h & H_HOVER ? 16 : 8, 3, 0x40000000);
        round_fill(u->c, k, 4, RGB(0xFFFFFF));
        struct box b = clip_to(u->c, k);
        O->preview(u, k, i);
        u->c->clip = b;
        if (!i) icon(u->c, "plus", center(k, 30, 30), RGB(0x9AA3B5));
        round_line(u->c, inset(k, h & H_HOVER ? -2 : 0), h & H_HOVER ? 5 : 4, h & H_HOVER ? 2 : 1,
            h & H_HOVER ? T.accent : T.line);
        text_in(u->c, R(k.x, k.y + ph + 6, k.w, 20), A_CENTER, F_MED, T.fs, n, T.text);
        if (h & H_CLICK || (f && !u->key_used && ui_key(u, 0, KEY_ENTER))) {
            of_new(i);
            u->again = true;
        }
    }
    y += (O->ntmpl + cols - 1) / cols * (ph + 40) + 14;
    for (int part = 0; part < 2; part++) {
        int n = part ? nrecent : nrecover;
        struct rect hd = R(x, y, w, 30);
        if (part) {
            if (button(u, cut_right(&hd, 104), "folder-open|Open…", 0)) of_pick(PICK_OPEN, NULL, NULL);
        } else if (!n) continue;
        text_in(u->c, hd, A_LEFT, F_BOLD, T.fs + 3, part ? sfmt("Recent %ss", O->what) : "Not saved last time", T.text);
        y += 38;
        if (!n) {
            text(u->c, F_REG, T.fs, x, y,
                sfmt("%c%ss that you open or save are listed here.", toupper(*O->what), O->what + 1), T.dim);
            y += 30;
        }
        for (int i = 0; i < n; i++) {
            struct rect k = R(x, y, w, 40);
            y += 42;
            if (k.y > r.y + r.h || k.y + k.h < r.y) continue;
            if (file_line(u, k, part ? recent[i] : recover[i], !part)) break;
        }
        y += 14;
    }
    scroll_end(u, r, &O->sc, y - c.y + 20);
}

bool find_fields(
    struct ui *u, struct rect *r, char *find, int fsize, char *repl, int rsize, bool *cased, int matches, int *what) {
    struct rect b = cut_top(r, 42);
    *what = 0;
    fill(u->c, b, T.side);
    fill(u->c, R(b.x, b.y + b.h - 1, b.w, 1), T.line);
    b = inset2(b, 10, 6);
    if (icon_button(u, cut_right(&b, 30), "close", "Close (Esc)", 0) || ui_key(u, 0, KEY_ESC)) {
        O->take_focus = true;
        u->again = true;
        return false;
    }
    float w = MIN(230, (b.w - 330) / 2);
    struct rect f = cut_left(&b, MAX(w, 90));
    int e = textbox(u, f, find, fsize, "Find", E_FOCUS);
    if (e == 1) *what = FIND_TYPED;
    if (e == 2) *what = u->mods & M_SHIFT ? FIND_PREV : FIND_NEXT;
    cut_left(&b, 4);
    text_in(u->c, cut_left(&b, 74), A_CENTER, F_REG, T.fs - 1,
        !*find        ? ""
            : matches ? sfmt("%d found", matches)
                      : "Not found",
        *find && !matches ? T.bad : T.dim);
    if (icon_button(u, cut_left(&b, 30), "chevron-up", "Previous (Shift+Enter)", 0)) *what = FIND_PREV;
    if (icon_button(u, cut_left(&b, 30), "chevron-down", "Next (Enter)", 0)) *what = FIND_NEXT;
    struct rect k = cut_left(&b, 38);
    if (button(u, k, "Aa", B_SMALL | B_GHOST | (*cased ? B_ON : 0))) {
        *cased = !*cased;
        *what = FIND_CASE;
    }
    tooltip(u, k, "Capitals matter");
    cut_left(&b, 8);
    if (b.w > 200) {
        textbox(u, cut_left(&b, MAX(w, 90)), repl, rsize, "Replace with", 0);
        cut_left(&b, 6);
        if (button(u, cut_left(&b, 74), "Replace", B_SMALL)) *what = FIND_ONE;
        cut_left(&b, 4);
        if (b.w > 40 && button(u, cut_left(&b, MIN(b.w, 40)), "All", B_SMALL) && *find) *what = FIND_ALL;
    }
    return true;
}

// ---- questions ----------------------------------------------------------------------------------
int ask3(struct ui *u, const char *title, const char *txt, const char *yes, const char *other) {
    float th = text_wrap(NULL, R(0, 0, MIN(460, u->w - 16) - 40, 1e6), 0, F_REG, T.fs, txt, 0);
    struct rect q = modal(u, 460, th + 130, title);
    text_wrap(u->c, R(q.x, q.y, q.w, th + 4), 0, F_REG, T.fs, txt, T.dim);
    struct rect b = cut_bottom(&q, 34);
    int r = 0;
    if (button(u, cut_right(&b, MAX(90, text_w(F_BOLD, T.fs, yes) + 30)), yes, B_PRIMARY) || ui_key(u, 0, KEY_ENTER))
        r = 1;
    cut_right(&b, 10);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) r = 2;
    if (button(u, cut_left(&b, 120), other, B_DANGER)) r = 3;
    modal_end(u);
    if (r) u->again = true;
    return r;
}

bool of_blocked(void) { return O->pick.open || O->close_ask || O->loss_ask; }

static bool questions(struct ui *u) {  // true: the window is closed
    if (O->loss_ask) {
        bool own = *O->loss();
        int r = own
            ? ask3(u, "Save over the original?",
                  sfmt("This file contains %s, which %s cannot keep. Save a copy to leave the original as it is.",
                      O->loss(), O->title),
                  "Save a copy…", "Save anyway")
            : ask3(u, sfmt("Keep everything as .%s?", O->ext),
                  sfmt("A .%s file has no place for %s.", file_ext(O->path), O->poor(O->path)),
                  sfmt("Save as .%s…", O->ext), "Only the values");
        if (r) {
            O->loss_ask = false;
            O->take_focus = true;
            if (r == 1) of_pick(PICK_SAVE, NULL, NULL);
            else if (r == 2) O->close_after = 0;
            else {
                O->asked_loss = true;
                if (save_to(O->path) && O->close_after) return true;
            }
        }
    }
    if (O->close_ask) {
        int r =
            ask3(u, "Save the changes?", sfmt("“%s” has changes that are not saved.", O->name), "Save", "Don't save");
        if (r) {
            O->close_ask = false;
            O->take_focus = true;
        }
        if (r == 3) {
            unkeep();
            O->saved(true);
            return true;
        }
        if (r == 1) {
            O->close_after = 1;
            if (of_save()) return true;
        }
    }
    if (O->pick.open && filepick(u, &O->pick)) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s", O->pick.path);
        O->take_focus = true;
        u->again = true;
        int f = O->pick_for;
        size_t room = sizeof(p) - strlen(p) - 1;
        if (f == PICK_OPEN) of_open_any(p);
        else if (f >= PICK_OTHER) O->picked(f, p);
        else if (f == PICK_EXPORT || ext_in(p, "pdf")) {
            if (!ext_in(p, "pdf")) strncat(p, ".pdf", room);
            export_pdf(p);
        } else {
            if (!ext_in(p, O->writes)) {
                strncat(p, ".", room);
                strncat(p, O->ext, room - 1);
            }
            O->asked_loss = true;
            if (save_to(p) && O->close_after) return true;
        }
    }
    if (!O->pick.open && !O->loss_ask) O->close_after = 0;
    return false;
}

void of_end(struct ui *u) {
    if (u->dropped) {
        if (O->start || ext_in(u->dropped, O->reads)) of_open_any(u->dropped);
        else O->picked(PICK_OTHER, u->dropped);
        u->again = true;
    }
    if (questions(u)) {
        win_close(O->win);
        return;
    }
    say_frame(u);
    if (!O->win->closing)
        win_title(O->win,
            O->start ? sfmt("Vectra Office %s", O->title)
                     : sfmt("%s%s — %s", O->dirty() ? "• " : "", O->name, O->title));
}

static bool may_close(void *data) {
    (void)data;
    if (O->start || !O->dirty()) {
        unkeep();
        return true;
    }
    O->close_ask = true;
    return false;
}

int of_main(struct office *o, int c, char **v, void (*frame)(struct ui *, void *)) {
    O = o;
    O->start = true;
    recent_load();
    find_kept();
    for (int i = 1; i < c; i++) {
        if (!strcmp(v[i], "--new")) of_new(0);
        else if (!strncmp(v[i], "--template=", 11)) {
            for (int k = 0; k < O->ntmpl; k++)
                if (!strcasecmp(O->tmpl(k), v[i] + 11)) of_new(k);
        } else if (O->start) of_open(v[i]);
        else launch(sfmt("%s %s", O->app, shell_quote(v[i])));
    }
    O->win = win_open(sfmt("Vectra Office %s", O->title), O->app, 1000, 720, 0, frame, NULL);
    O->win->may_close = may_close;
    return app_run();
}
