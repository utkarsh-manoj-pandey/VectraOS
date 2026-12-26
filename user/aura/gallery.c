// SPDX-License-Identifier: GPL-3.0-or-later
// All widgets in one window. Not installed: used by the tests to look at every widget style.
#include "aura.h"
static int tg = 1, tg2, ck = 1, ck2, rd, dd = 1, sg = 1, dlg;
static float sl = 0.62f;
static char tx[64] = "Text field", pw[64] = "secret", em[64];
static struct scroll sc;
static struct picker pk;

static void frame(struct ui *u, void *d) {
    (void)d;
    struct rect r = header(u, "Widget gallery", style_names[P.style]), l = cut_left(&r, 220);
    fill(u->c, l, T.side);
    l = inset(l, 12);
    static int sel = 2;
    const char *nav[] = { "home|Home", "folder|Projects", "star|Favourites", "download|Downloads", "gear|Settings" };
    for (int i = 0; i < 5; i++) {
        if (button(u, cut_top(&l, 34), nav[i], B_GHOST | B_LEFT | (sel == i ? B_ON : 0))) sel = i;
        cut_top(&l, 3);
    }
    r = inset(r, 18);
    heading(u, cut_top(&r, 34), "Buttons and fields");
    cut_top(&r, 6);
    struct rect b = cut_top(&r, 34);
    if (button(u, cut_left(&b, 110), "Primary", B_PRIMARY)) dlg = 1;
    cut_left(&b, 8);
    button(u, cut_left(&b, 110), "Normal", 0);
    cut_left(&b, 8);
    button(u, cut_left(&b, 110), "trash|Delete", B_DANGER);
    cut_left(&b, 8);
    button(u, cut_left(&b, 100), "Disabled", B_OFF);
    cut_left(&b, 8);
    icon_button(u, cut_left(&b, 34), "refresh", "Reload", 0);
    icon_button(u, cut_left(&b, 34), "heart", "Like", B_ON);
    cut_top(&r, 12);
    b = cut_top(&r, 34);
    textbox(u, cut_left(&b, 200), tx, sizeof(tx), NULL, 0);
    cut_left(&b, 8);
    textbox(u, cut_left(&b, 150), pw, sizeof(pw), NULL, E_PASSWORD);
    cut_left(&b, 8);
    textbox(u, cut_left(&b, 170), em, sizeof(em), "Search…", E_FOCUS);
    cut_top(&r, 12);
    b = cut_top(&r, 30);
    dropdown(u, cut_left(&b, 160), "sun:Light|moon:Dark|clock:Automatic", &dd);
    cut_left(&b, 12);
    segmented(u, cut_left(&b, 260), "Day|Week|Month", &sg);
    cut_left(&b, 14);
    toggle(u, cut_left(&b, 44), &tg);
    cut_left(&b, 8);
    toggle(u, cut_left(&b, 44), &tg2);
    cut_top(&r, 12);
    struct rect c = cut_top(&r, 116);
    card(u, c);
    c = inset(c, 14);
    struct rect k = cut_top(&c, 26);
    checkbox(u, cut_left(&k, 150), "Check box", &ck);
    checkbox(u, cut_left(&k, 150), "Not checked", &ck2);
    radio(u, cut_left(&k, 110), "One", &rd, 0);
    radio(u, cut_left(&k, 110), "Two", &rd, 1);
    slider(u, cut_top(&c, 30), &sl, 0, 1);
    cut_top(&c, 6);
    progress(u, cut_top(&c, 8), sl);
    cut_top(&r, 12);
    c = r;
    card(u, c);
    c = inset(c, 6);
    struct rect q = scroll_begin(u, c, &sc);
    for (int i = 0; i < 20; i++) {
        struct rect w = R(q.x, q.y + i * 40, q.w - 12, 38);
        int h = list_row(u, w, (void *)(long)(i + 100), i == 1);
        if (h & H_RCLICK) menu_open(u, "ctx");
        app_icon(u->c, apps[i].id, R(w.x + 8, w.y + 5, 28, 28));
        text_in(u->c, R(w.x + 46, w.y, 200, 38), 0, F_MED, T.fs, apps[i].name, T.text);
        caption(u, R(w.x + 200, w.y, w.w - 210, 38), apps[i].about, A_RIGHT);
    }
    scroll_end(u, c, &sc, 800);
    menu(u, "ctx", "copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|-|*Show details|trash:!Delete\tDel");
    if (dlg &&
        confirm(u, "Empty the trash?", "12 files will be deleted for good. This cannot be undone.", "Delete", "Cancel",
            B_DANGER))
        dlg = 0;
    if (ui_key(u, M_CTRL, 'o')) pk.open = true;
    if (filepick(u, &pk)) notify("Chosen", pk.path, "file");
}

int main(int c, char **v) {
    (void)c;
    const char *n = strrchr(v[0], '/');
    n = n ? n + 1 : v[0];
    const struct app *a = app_find(n);
    win_open(a ? a->name : "Gallery", n, 820, 600, 0, frame, NULL);
    return app_run();
}
