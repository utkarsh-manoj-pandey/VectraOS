// SPDX-License-Identifier: GPL-3.0-or-later
// Notes: every note is a text file in ~/Documents/Notes. The first line is its title; everything is saved by itself.
#include "edit.h"

struct note {
    char name[256], title[96], sub[160];
    time_t at;
    char *text;
};

static struct note *notes;
static int nnotes, sel = -1;
static struct edit ed;
static char dir[PATH_MAX], cur_name[256], query[96];
static struct scroll sc;
static double typed;
static bool pending, take_focus, asking;
static float list_w = 250;
static struct win *win;
static const char *path_of(const char *name) { return sfmt("%s/%s", dir, name); }

static int newest(const void *a, const void *b) {
    const struct note *x = a, *y = b;
    return x->at != y->at ? (x->at < y->at ? 1 : -1) : strcmp(x->name, y->name);
}

static void describe(struct note *n) {  // the first two lines that are not empty
    const char *p = n->text;
    char *o[2] = { n->title, n->sub };
    int z[2] = { sizeof(n->title), sizeof(n->sub) };
    n->title[0] = n->sub[0] = 0;
    for (int i = 0; i < 2 && *p;) {
        while (*p == '\n' || *p == ' ' || *p == '#' || *p == '\r' || *p == '\t') p++;
        int k = strcspn(p, "\n");
        if (!k) break;
        int m = MIN(k, z[i] - 1);
        while (m > 0 && m < k && ((u8)p[m] & 0xC0) == 0x80) m--;
        memcpy(o[i], p, m);
        o[i][m] = 0;
        p += k;
        i++;
    }
    if (!n->title[0]) strcpy(n->title, "Empty note");
}

static void load(void) {
    for (int i = 0; i < nnotes; i++) free(notes[i].text);
    nnotes = 0;
    mkdirs(dir);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (*e->d_name == '.' || !ext_in(e->d_name, "txt md")) continue;
        struct stat s;
        if (stat(path_of(e->d_name), &s) || !S_ISREG(s.st_mode) || s.st_size > 4 << 20) continue;
        char *t = read_file(path_of(e->d_name), NULL);
        if (!t) continue;
        notes = realloc(notes, (nnotes + 1) * sizeof(*notes));
        struct note *n = &notes[nnotes++];
        memset(n, 0, sizeof(*n));
        snprintf(n->name, sizeof(n->name), "%s", e->d_name);
        n->at = s.st_mtime;
        n->text = t;
        describe(n);
    }
    if (d) closedir(d);
    if (nnotes) qsort(notes, nnotes, sizeof(*notes), newest);
    sel = -1;
    for (int i = 0; i < nnotes; i++)
        if (!strcmp(notes[i].name, cur_name)) sel = i;
}

static void store(void) {  // writes the note in the editor
    pending = false;
    if (!*cur_name || !ed_dirty(&ed)) return;
    if (ed_save(&ed, path_of(cur_name))) {
        say(sfmt("The note cannot be saved: %s", strerror(errno)), true);
        return;
    }
    load();
}

static void show(int i) {
    store();
    if (i < 0 || i >= nnotes) {
        *cur_name = 0;
        sel = -1;
        ed_set(&ed, "", 0);
        return;
    }
    char n[256];
    strcpy(n, notes[i].name);
    strcpy(cur_name, n);
    for (int k = 0; k < nnotes; k++)
        if (!strcmp(notes[k].name, n)) sel = k;
    if (ed_load(&ed, path_of(n))) say(sfmt("The note cannot be read: %s", strerror(errno)), true);
    ed_goto(&ed, ed.nl - 1, 1 << 20);
    take_focus = true;
}

static void create(void) {
    store();
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    char n[64];
    strftime(n, sizeof(n), "Note %Y-%m-%d %H%M.txt", &m);
    const char *p = free_name(dir, n);
    if (write_file(p, "", 0)) {
        say(sfmt("No new note: %s", strerror(errno)), true);
        return;
    }
    snprintf(cur_name, sizeof(cur_name), "%s", base_name(p));
    load();
    show(sel);
    *query = 0;
    sc = (struct scroll){ 0 };
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 42, &b);
    if (icon_button(u, center(cut_left(&b, 34), 30, 30), "edit", "New note (Ctrl+N)", 0) || ui_key(u, M_CTRL, 'N')) {
        create();
        u->again = true;
    }
    if (sel >= 0 && icon_button(u, center(cut_right(&b, 34), 30, 30), "trash", "Move this note to the trash", 0))
        asking = true;
    if (sel >= 0 && icon_button(u, center(cut_right(&b, 34), 30, 30), "copy", "Copy the whole note", 0)) {
        char *t = ed_text(&ed, NULL);
        clipboard_set(t, -1);
        free(t);
        say("Copied", false);
    }
    text_in(u->c, inset2(b, 8, 0), A_LEFT, F_BOLD, T.fs, "Notes", u->state & 1 ? T.text : T.dim);
    static bool had;
    if (u->state & 1 && !had && !ed_dirty(&ed)) {
        char k[256];
        strcpy(k, cur_name);
        load();
        if (sel >= 0 && *k) {
            size_t n;
            char *now = ed_text(&ed, &n);
            if (strcmp(now, notes[sel].text)) show(sel);
            free(now);
        } else if (*k) show(-1);
    }
    if (had && !(u->state & 1)) store();
    had = u->state & 1;
    float w = splitter(u, r, &list_w, 160, MAX(170, r.w * 0.6f), true);
    struct rect l = cut_left(&r, w);
    l.w -= 1;
    fill(u->c, l, T.side);
    struct rect q = inset2(cut_top(&l, 44), 10, 6);
    textbox(u, q, query, sizeof(query), "Search", 0);
    struct rect c = scroll_begin(u, l, &sc);
    int k = 0, go = -1;
    for (int i = 0; i < nnotes; i++) {
        struct note *n = &notes[i];
        if (*query && !strcasestr(n->text, query)) continue;
        struct rect a = R(c.x + 6, c.y + k++ * 62, c.w - 14, 58);
        if (a.y > l.y + l.h || a.y + a.h < l.y) continue;
        bool on = i == sel;
        if (list_row(u, a, n->name, on) & H_PRESS) go = i;
        text_in(u->c, R(a.x + 10, a.y + 6, a.w - 20, 17), 0, F_BOLD, T.fs, n->title, T.text);
        text_in(u->c, R(a.x + 10, a.y + 23, a.w - 20, 16), 0, F_REG, T.fs - 1, *n->sub ? n->sub : " ", T.dim);
        text_in(u->c, R(a.x + 10, a.y + 39, a.w - 20, 14), 0, F_REG, T.fs - 2.5f, when_str(n->at), T.faint);
    }
    if (!k && nnotes) text_in(u->c, R(l.x, l.y + 20, l.w, 20), A_CENTER, F_REG, T.fs, "Nothing found", T.dim);
    scroll_end(u, l, &sc, k * 62 + 8);
    if (go >= 0 && go != sel) {
        show(go);
        u->again = true;
    }
    if (sel < 0) {
        empty_state(u, R(r.x, r.y, r.w, r.h - 60), "note", nnotes ? "Choose a note" : "Your first note",
            nnotes ? "Or write a new one." : "Notes are plain text files in Documents/Notes. They save themselves.");
        if (button(u, center(R(r.x, r.y + r.h / 2 + 60, r.w, 40), 130, 34), "edit|New note", B_PRIMARY)) {
            create();
            u->again = true;
        }
    } else {
        ed.font = F_REG;
        ed.size = P.font_size + 1.5f;
        ed.wrap = true;
        ed.nums = ed.code = ed.complete = false;
        if (take_focus) {
            u->focus = ptr_id(u, &ed);
            take_focus = false;
        }
        struct rect t = inset2(r, MAX(14, (r.w - 720) / 2), 0);
        fill(u->c, r, T.bg);
        cut_top(&t, 14);
        if (ed_view(u, t, &ed)) {
            typed = u->t;
            pending = true;
        }
        if (pending) {
            if (u->t - typed > 1.0) store();
            else ui_wake(u, 1.05 - (u->t - typed));
        }
    }
    if (asking) {
        int a = confirm(u, "Move the note to the trash?",
            sfmt("“%s” can be restored from the trash.", sel >= 0 ? notes[sel].title : ""), "Move to the trash",
            "Cancel", B_DANGER);
        if (a) {
            asking = false;
            if (a == 1 && sel >= 0) {
                int i = sel;
                pending = false;
                ed.saved = ed.at;
                if (trash_file(path_of(notes[i].name))) say(sfmt("Cannot delete: %s", strerror(errno)), true);
                *cur_name = 0;
                load();
                show(MIN(i, nnotes - 1));
            }
            u->again = true;
        }
    }
    if (ui_key(u, M_CTRL, 'S')) store();
    say_frame(u);
}

// an empty note is not kept
static bool leave(void *data) {
    (void)data;
    store();
    if (sel >= 0 && ed.nl == 1 && !ed.ln[0].n) unlink(path_of(cur_name));
    return true;
}

int app_notes(int c, char **v) {
    prefs_load();
    snprintf(dir, sizeof(dir), "%s/Documents/Notes", home_dir());
    ed_init(&ed);
    load();
    if (c > 1) snprintf(cur_name, sizeof(cur_name), "%s", base_name(v[1]));
    else if (nnotes) strcpy(cur_name, notes[0].name);
    load();
    win = win_open("Notes", "notes", 820, 560, 0, frame, NULL);
    win->may_close = leave;
    if (sel >= 0) show(sel);
    int r = app_run();
    store();
    return r;
}
