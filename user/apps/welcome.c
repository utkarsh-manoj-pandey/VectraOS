// SPDX-License-Identifier: GPL-3.0-or-later
// Welcome: the window after the first login. Four short pages: hello, a look, a few keys, and where to begin.
#include "apps.h"

static int page, again;
static float from = 0;
static struct win *win;

static const struct {
    const char *app, *name, *about;
} GO[] = { { "browser", "Read the web", "Veil, without being followed" },
    { "writer", "Write something", "Letters, tables, presentations" },
    { "editor", "Write a program", "Python, C, Java and many more" },
    { "files", "Look at your files", "Folders, sticks, archives" },
    { "settings", "Change the settings", "Sound, network, accounts" },
    { "help", "Read the manual", "Short pages for every question" } };
static const char *const LOOKS[] = { "Aurora", "Daylight", "Graphite", "Forest", "Sakura", "Retro" };

static void turn(int p) {
    from = p > page ? 40 : -40;
    page = p;
    play_sound("click");
    win_redraw(win);
}

static float key(struct ui *u, float x, float y, const char *s) {
    float w = MAX(34, text_w(F_MED, T.fs, s) + 22);
    struct rect r = R(x, y, w, 32);
    round_fill(u->c, R(r.x, r.y + 2, r.w, r.h), 8, T.line);
    round_fill(u->c, r, 8, T.field);
    round_line(u->c, r, 8, 1, T.line);
    text_in(u->c, r, A_CENTER, F_MED, T.fs, s, T.text);
    return w;
}

static void title(struct ui *u, struct rect r, const char *a, const char *b) {
    text_in(u->c, R(r.x, r.y + 12, r.w, 34), A_CENTER, F_BOLD, 23, a, T.text);
    text_in(u->c, R(r.x, r.y + 48, r.w, 22), A_CENTER, F_REG, T.fs + 0.5f, b, T.dim);
}

static void hello(struct ui *u, struct rect r) {
    static double t0;
    if (!t0) t0 = u->t;
    float cx = r.x + r.w / 2, t = (float)(u->t - t0), k = P.anim && t < 9.67f ? sinf(t * 1.3f) * 4 : 0;
    for (int i = 5; i > 0; i--)
        round_fill(u->c,
            center(R(cx - 100, r.y + 40, 200, 104), 104 + i * 26 + k * i * 0.5f, 104 + i * 26 + k * i * 0.5f), 200,
            alpha(T.accent, 0.035f));
    if (P.anim && t < 9.67f && !headless) ui_wake(u, 0.04);
    logo(u->c, R(cx - 50, r.y + 42, 100, 100), T.accent, mix(T.accent, RGB(0xFF5C9A), 0.6f));
    text_in(u->c, R(r.x, r.y + 186, r.w, 40), A_CENTER, F_BOLD, 30, "Welcome to VectraOS", T.text);
    text_wrap(u->c, R(cx - 250, r.y + 232, 500, 50), A_CENTER, F_REG, T.fs + 1.5f,
        "A complete operating system, written from scratch, that feels at home in 512 MB of memory.", T.dim);
    float y = r.y + 296;
    if (is_live()) {
        const char *s = "You are trying it out. Nothing on this computer is changed.";
        float w = text_w(F_REG, T.fs, s) + 50;
        round_fill(u->c, R(cx - w / 2, y, w, 32), 16, alpha(T.accent, 0.13f));
        icon(u->c, "info", R(cx - w / 2 + 14, y + 8, 16, 16), T.accent);
        text_in(u->c, R(cx - w / 2 + 36, y, w, 32), A_LEFT, F_REG, T.fs, s, T.text);
    }
    y += 48;
    if (is_live()) {
        if (button(u, R(cx - 206, y, 200, 40), "Look around", B_PRIMARY) || ui_key(u, 0, KEY_ENTER)) turn(1);
        if (button(u, R(cx + 6, y, 200, 40), "download|Install VectraOS", 0)) launch("installer");
    } else if (button(u, R(cx - 100, y, 200, 40), "Look around", B_PRIMARY) || ui_key(u, 0, KEY_ENTER)) turn(1);
}

static void looks(struct ui *u, struct rect r) {
    title(u, r, "Choose a look", "Everything changes at once. You can take it apart later in the settings.");
    int n = 0;
    float w = 212, h = 152, x0 = r.x + (r.w - 3 * w - 28) / 2;
    for (int i = 0; i < LEN(LOOKS) && n < 6; i++)
        for (int j = 0; j < nglobal_themes; j++)
            if (!strcmp(global_themes[j].name, LOOKS[i])) {
                const struct global_theme *g = &global_themes[j];
                struct rect c = R(x0 + n % 3 * (w + 14), r.y + 88 + n / 3 * (h + 12), w, h);
                bool on = !strcmp(P.theme, g->name);
                int k = ui_hit(u, ui_id(u, g, c.x, c.y), c);
                round_fill(u->c, c, T.rad, on ? alpha(T.accent, 0.16f) : k & H_HOVER ? T.hover : T.card);
                round_line(u->c, c, T.rad, on ? 2 : 1, on ? T.accent : T.line);
                theme_preview(u, R(c.x + 7, c.y + 7, c.w - 14, h - 42), g);
                text_in(u->c, R(c.x + 12, c.y + h - 31, c.w - 40, 26), A_LEFT, F_MED, T.fs, g->name, T.text);
                if (on) icon(u->c, "check", R(c.x + c.w - 28, c.y + h - 26, 16, 16), T.accent);
                if (k & H_CLICK && !on) {
                    apply_global_theme(g);
                    prefs_save();
                    play_sound("click");
                    u->again = true;
                }
                n++;
                break;
            }
}

static void keys(struct ui *u, struct rect r) {
    title(u, r, "Four keys worth knowing", "The Super key has a logo on it and sits between Ctrl and Alt.");
    static const struct {
        const char *a, *b, *name, *about;
    } K[] = { { "Super", NULL, "Open anything", "Type an app, a file, a setting or a sum" },
        { "Super", "←", "Two windows side by side", "Or drag a window to the edge of the screen" },
        { "Super", "W", "See everything", "All windows, and more desktops beside this one" },
        { "Print", NULL, "Picture of the screen", "With Super, Shift and S only a part of it" } };
    float w = (r.w - 60 - 14) / 2, h = 142;
    for (int i = 0; i < 4; i++) {
        struct rect c = R(r.x + 30 + i % 2 * (w + 14), r.y + 92 + i / 2 * (h + 14), w, h);
        card(u, c);
        float x = c.x + 20;
        x += key(u, x, c.y + 20, K[i].a) + 8;
        if (K[i].b) {
            text_in(u->c, R(x, c.y + 20, 12, 32), A_CENTER, F_REG, T.fs, "+", T.dim);
            key(u, x + 20, c.y + 20, K[i].b);
        }
        text_in(u->c, R(c.x + 20, c.y + 70, c.w - 40, 24), A_LEFT, F_BOLD, T.fs + 1.5f, K[i].name, T.text);
        text_wrap(u->c, R(c.x + 20, c.y + 95, c.w - 40, 40), 0, F_REG, T.fs, K[i].about, T.dim);
    }
}

static void start(struct ui *u, struct rect r) {
    title(u, r, "Where do you want to begin?", "All apps are behind the logo at the top left.");
    float w = (r.w - 60 - 14) / 2, h = 76;
    for (int i = 0; i < LEN(GO); i++) {
        struct rect c = R(r.x + 30 + i % 2 * (w + 14), r.y + 92 + i / 2 * (h + 12), w, h);
        int k = ui_hit(u, ui_id(u, GO[i].app, c.x, c.y), c);
        round_fill(u->c, c, T.rad, k & H_DOWN ? T.press : k & H_HOVER ? T.hover : T.card);
        round_line(u->c, c, T.rad, 1, k & H_HOVER ? alpha(T.accent, 0.5f) : T.line);
        app_icon(u->c, GO[i].app, R(c.x + 16, c.y + 16, 44, 44));
        text_in(u->c, R(c.x + 76, c.y + 17, c.w - 84, 22), A_LEFT, F_BOLD, T.fs + 1, GO[i].name, T.text);
        text_in(u->c, R(c.x + 76, c.y + 39, c.w - 84, 20), A_LEFT, F_REG, T.fs - 0.5f, GO[i].about, T.dim);
        if (k & H_CLICK) launch(GO[i].app);
    }
    checkbox(
        u, R(r.x + r.w / 2 - 130, r.y + 92 + 3 * (h + 12) + 8, 270, 28), "Show this window at the next login", &again);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect bar, r = header_bar(u, 40, &bar);
    fill(u->c, R(0, 0, u->w, u->h), T.bg);
    from = fabsf(from) < 0.5f || !P.anim || headless ? 0 : from * 0.72f;
    if (from) ui_wake(u, 0.016);
    struct rect foot = cut_bottom(&r, 58), at = r;
    at.x += from;
    static void (*const F[])(struct ui *, struct rect) = { hello, looks, keys, start };
    F[page](u, at);
    for (int i = 0; i < 4; i++) {
        struct rect d = R(u->w / 2 - 34 + i * 18, foot.y + 24, 8, 8);
        if (i == page) d = R(d.x - 4, d.y, 16, 8);
        round_fill(u->c, d, 4, i == page ? T.accent : T.line);
        if (ui_hit(u, 900 + i, inset2(d, -5, -10)) & H_CLICK && i != page) turn(i);
    }
    if (page && button(u, R(24, foot.y + 11, 96, 34), "Back", 0)) turn(page - 1);
    if (page && page < 3 &&
        (button(u, R(u->w - 120, foot.y + 11, 96, 34), "Next", B_PRIMARY) || ui_key(u, 0, KEY_ENTER)))
        turn(page + 1);
    if (page == 3 && button(u, R(u->w - 120, foot.y + 11, 96, 34), "Done", B_PRIMARY)) win_close(win);
    if (ui_key(u, 0, KEY_RIGHT) && page < 3) turn(page + 1);
    if (ui_key(u, 0, KEY_LEFT) && page) turn(page - 1);
    if (ui_key(u, 0, KEY_ESC)) win_close(win);
}

int app_welcome(int argc, char **argv) {
    // loaded again: the settings may have been changed meanwhile
    prefs_load();
    win = win_open("Welcome", "welcome", 760, 540, W_FIXED, frame, NULL);
    int r = app_run();
    prefs_load();
    if (P.welcome != again) {
        P.welcome = again;
        prefs_save();
    }
    return r;
}
