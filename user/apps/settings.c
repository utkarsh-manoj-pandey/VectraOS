// SPDX-License-Identifier: GPL-3.0-or-later
// Settings: how the desktop looks, sounds and behaves, and the settings of the computer itself.
#include "apps.h"
#include "proto.h"
#include <arpa/inet.h>
#include <sys/utsname.h>

// pv: a second interface for previews, without a pointer
static struct ui *U;
static struct rect A;
static float Y;
static int cur;
static struct scroll sc;
static char query[64];
static bool dirty;
static struct ui pv;
static struct win *win;
static char goal[24];

// ---- parts of a page ----------------------------------------------------------------------------
static struct rect take(float h) {
    struct rect r = R(A.x, Y, A.w, h);
    Y += h;
    return r;
}

static void gap(float h) { Y += h; }

static void title(const char *t, const char *about) {
    heading(U, take(32), t);
    if (about) {
        struct rect r = take(0);
        float h = text_wrap(U->c, R(r.x, r.y, r.w, 200), 0, F_REG, T.fs, about, T.dim);
        gap(h);
    }
    gap(16);
}

static void section(const char *t) {
    gap(8);
    text_in(U->c, take(26), A_LEFT, F_BOLD, T.fs + 1, t, T.text);
    gap(4);
}

static struct rect group(int rows, float h) {
    struct rect r = take(rows * h + 8);
    card(U, r);
    gap(12);
    return R(r.x + 16, r.y + 4, r.w - 32, r.h - 8);
}

// returns the place for the control
static struct rect row(struct rect *g, float h, const char *ic, const char *name, const char *about, float ctl) {
    struct rect r = cut_top(g, h);
    if (g->h > 1) fill(U->c, R(r.x, r.y + h - 1 / U->c->s, r.w, 1 / U->c->s), T.line);
    struct rect c = R(r.x + r.w - ctl, r.y + (h - 32) / 2, ctl, 32);
    r.w -= ctl + 12;
    if (ic) {
        icon(U->c, ic, R(r.x, r.y + h / 2 - 10, 20, 20), T.accent);
        r.x += 34;
        r.w -= 34;
    }
    if (about) {
        text_in(U->c, R(r.x, r.y + h / 2 - 20, r.w, 20), A_LEFT, F_MED, T.fs, name, T.text);
        text_in(U->c, R(r.x, r.y + h / 2, r.w, 18), A_LEFT, F_REG, T.fs - 1.5f, about, T.dim);
    } else text_in(U->c, r, A_LEFT, F_MED, T.fs, name, T.text);
    return c;
}

enum { RH = 54 };

static bool sw(struct rect *g, const char *ic, const char *name, const char *about, int *v) {
    if (toggle(U, row(g, RH, ic, name, about, 50), v)) {
        dirty = true;
        return true;
    }
    return false;
}

static bool sl(struct rect *g, const char *ic, const char *name, const char *about, float *v, float lo, float hi,
    const char *shown) {
    struct rect c = row(g, RH, ic, name, about, 270);
    text_in(U->c, cut_right(&c, 58), A_RIGHT, F_MED, T.fs, shown, T.dim);
    if (slider(U, c, v, lo, hi)) {
        dirty = true;
        return true;
    }
    return false;
}

static bool dd(
    struct rect *g, const char *ic, const char *name, const char *about, const char *items, int *v, float w) {
    if (dropdown(U, row(g, RH, ic, name, about, w), items, v)) {
        dirty = true;
        return true;
    }
    return false;
}

static bool act(struct rect *g, const char *ic, const char *name, const char *about, const char *b, int flags) {
    float w = MAX(96, text_w(F_MED, T.fs, strchr(b, '|') ? strchr(b, '|') + 1 : b) + (strchr(b, '|') ? 48 : 28));
    return button(U, row(g, RH, ic, name, about, w), b, flags);
}

static void info(const char *ic, const char *text) {
    float h = text_wrap(NULL, R(0, 0, A.w - 62, 1e4), 0, F_REG, T.fs, text, 0);
    struct rect r = take(h + 24);
    round_fill(U->c, r, T.rad, alpha(T.accent, 0.12f));
    icon(U->c, ic, R(r.x + 14, r.y + 12, 20, 20), T.accent);
    text_wrap(U->c, R(r.x + 46, r.y + 12, r.w - 62, h + 4), 0, F_REG, T.fs, text, T.text);
    gap(12);
}

static struct rect cell(int i, int n, float minw, float h, int *cols) {
    int c = MAX(1, (int)((A.w + 12) / (minw + 12)));
    c = MIN(c, 6);
    float w = (A.w + 12) / c - 12;
    *cols = (n + c - 1) / c;
    return R(A.x + i % c * (w + 12), Y + i / c * (h + 12), w, h);
}

// a card that can be chosen; the space above the name is for a picture
static bool pick(struct rect r, const void *id, bool on, const char *name) {
    NOTE("card\t%d %s", on, name);
    int h = ui_hit(U, ui_id(U, NULL, r.x, r.y) ^ (u64)(uintptr_t)id, r);
    card(U, r);
    if (h & H_HOVER) {
        round_fill(U->c, r, T.rad, T.hover);
        U->cursor = CUR_HAND;
    }
    if (on) round_line(U->c, r, T.rad, 2, T.accent);
    struct rect t = R(r.x + 10, r.y + r.h - 28, r.w - 20, 24);
    if (on) {
        icon(U->c, "check-circle", R(t.x + t.w - 16, t.y + 4, 16, 16), T.accent);
        t.w -= 20;
    }
    text_in(U->c, t, A_LEFT, F_MED, T.fs - 0.5f, name, T.text);
    return h & H_CLICK && !on;
}

static void put(char *d, size_t n, const char *v) {
    snprintf(d, n, "%s", v);
    dirty = true;
}

#define PUT(f, v) put(P.f, sizeof(P.f), v)

// ---- small pictures of wallpapers, drawn in the background --------------------------------------
static struct image *volatile thumb[64];

static struct {
    char path[PATH_MAX];
    struct image *volatile m;
} own[48];

static int nown;
static struct task thumbs;
static bool own_new;

static void thumb_work(struct task *t) {
    float s = 1.5f;
    int w = 220 * s, h = 138 * s;
    for (int i = 0; i < nwallpapers && i < 64 && !t->stop; i++) {
        if (thumb[i]) continue;
        struct image *m = image_new(w, h);
        if (!m) break;
        wallpaper_draw(wallpaper_name(i), m);
        thumb[i] = m;
        task_wake(t);
    }
    for (int i = 0; i < nown && !t->stop; i++)
        if (!own[i].m) {
            struct image *m = image_new(w, h);
            if (!m) break;
            wallpaper_draw(own[i].path, m);
            own[i].m = m;
            task_wake(t);
        }
    draw_done();
}

static void own_scan(void) {
    if (thumbs.state) return;
    own_new = true;
    char d[PATH_MAX];
    for (int i = 0; i < nown; i++) image_free(own[i].m);
    nown = 0;
    memset(own, 0, sizeof(own));
    snprintf(d, sizeof(d), "%s/Pictures", home_dir());
    DIR *q = opendir(d);
    struct dirent *e;
    while (q && nown < LEN(own) - 1 && (e = readdir(q)))
        if (*e->d_name != '.' && ext_in(e->d_name, "png jpg jpeg bmp"))
            snprintf(own[nown++].path, PATH_MAX, "%s/%s", d, e->d_name);
    if (q) closedir(q);
    if (*P.wallpaper == '/') {
        bool have = false;
        for (int i = 0; i < nown; i++) have |= !strcmp(own[i].path, P.wallpaper);
        if (!have) snprintf(own[nown++].path, PATH_MAX, "%s", P.wallpaper);
    }
}

static void need_thumbs(void) {
    if (!own_new) own_scan();
    bool miss = false;
    for (int i = 0; i < nwallpapers && i < 64; i++) miss |= !thumb[i];
    for (int i = 0; i < nown; i++) miss |= !own[i].m;
    if (miss && !thumbs.state) {
        if (headless) thumb_work(&thumbs);
        else task_start(&thumbs, thumb_work, NULL, NULL);
    }
}

static struct image *thumb_of(const char *w) {
    for (int i = 0; i < nwallpapers && i < 64; i++)
        if (!strcmp(wallpaper_name(i), w)) return thumb[i];
    for (int i = 0; i < nown; i++)
        if (!strcmp(own[i].path, w)) return own[i].m;
    return NULL;
}

// A tiny desktop with the current preferences.
static void mini(struct rect r, const char *wall, bool with_window) {
    struct canvas *c = U->c;
    struct image *m = thumb_of(wall);
    if (m) draw_image(c, m, r, 7, 1);
    else round_fill(c, r, 7, T.side);
    struct box old = clip_to(c, r);
    color bar = P.glass ? alpha(T.side, 0.78f) : T.side;
    float k = r.w / 220;
    if (with_window) {
        struct rect w = R(r.x + r.w * 0.24f, r.y + r.h * 0.22f, r.w * 0.56f, r.h * 0.48f);
        float q = MIN(P.radius * 0.45f, 7);
        shadow(c, w, q, 8, 3, 0x70000000);
        round_fill(c, w, q, T.bg);
        round_fill(c, R(w.x, w.y, w.w, 11 * k), q, T.side);
        for (int i = 0; i < 3; i++) {
            struct rect b =
                R(P.deco_left ? w.x + (5 + i * 8) * k : w.x + w.w - (9 + i * 8) * k, w.y + 4 * k, 4 * k, 4 * k);
            int d = P.deco;
            if (d == 4) b.h = 2 * k;
            color o = d == 1 || d == 4 ? (i == 0 ? T.bad : i == 1 ? T.good : T.warn) : T.dim;
            if (d == 2 || d == 5) fill(c, b, o);
            else round_fill(c, b, 2 * k, o);
        }
        round_fill(c, R(w.x + 6 * k, w.y + 17 * k, w.w * 0.24f, w.h - 23 * k), 2, T.side);
        for (int i = 0; i < 3; i++)
            round_fill(c, R(w.x + w.w * 0.36f, w.y + (18 + i * 8) * k, w.w * (0.54f - i * 0.1f), 3 * k), 1.5f,
                alpha(T.dim, 0.55f));
        struct rect b = R(w.x + w.w * 0.36f, w.y + w.h - 15 * k, w.w * 0.26f, 9 * k);
        if (T.style == ST_OUTLINE) round_line(c, b, 3 * k, 1, T.accent);
        else round_fill(c, b, T.style == ST_FLAT || T.style == ST_CLASSIC ? 1 : 3 * k, T.accent);
    }
    float x = r.x, y = r.y, W = r.w, H = r.h;
    switch (P.panel) {
    case 0:
        fill(c, R(x, y, W, 7 * k), bar);
        round_fill(c, R(x + W / 2 - 34 * k, y + H - 17 * k, 68 * k, 13 * k), 4 * k, bar);
        for (int i = 0; i < 5; i++)
            round_fill(c, R(x + W / 2 - (29 - i * 12) * k, y + H - 15 * k, 9 * k, 9 * k), 2.5f * k,
                i ? alpha(T.dim, 0.7f) : T.accent);
        break;
    case 1: {
        float py = P.panel_side ? y : y + H - 13 * k;
        fill(c, R(x, py, W, 13 * k), bar);
        for (int i = 0; i < 6; i++)
            round_fill(
                c, R(x + (5 + i * 12) * k, py + 2.5f * k, 8 * k, 8 * k), 2 * k, i ? alpha(T.dim, 0.7f) : T.accent);
        fill(c, R(x + W - 24 * k, py + 5 * k, 18 * k, 3 * k), alpha(T.text, 0.6f));
        break;
    }
    case 2:
        round_fill(c, R(x + W / 2 - 42 * k, y + 3 * k, 84 * k, 10 * k), 5 * k, bar);
        round_fill(c, R(x + W / 2 - 39 * k, y + 5 * k, 6 * k, 6 * k), 3 * k, T.accent);
        fill(c, R(x + W / 2 - 9 * k, y + 7 * k, 18 * k, 2 * k), alpha(T.text, 0.7f));
        round_fill(c, R(x + W / 2 - 34 * k, y + H - 17 * k, 68 * k, 13 * k), 4 * k, bar);
        for (int i = 0; i < 5; i++)
            round_fill(c, R(x + W / 2 - (29 - i * 12) * k, y + H - 15 * k, 9 * k, 9 * k), 2.5f * k, alpha(T.dim, 0.7f));
        break;
    case 3: {
        float px = P.panel_side ? x + W - 15 * k : x;
        fill(c, R(px, y, 15 * k, H), bar);
        for (int i = 0; i < 5; i++)
            round_fill(
                c, R(px + 3 * k, y + (5 + i * 13) * k, 9 * k, 9 * k), 2.5f * k, i ? alpha(T.dim, 0.7f) : T.accent);
        break;
    }
    case 4:
        fill(c, R(x, y, W, 6 * k), bar);
        fill(c, R(x + 4 * k, y + 2 * k, 14 * k, 2 * k), T.accent);
        fill(c, R(x + W - 22 * k, y + 2 * k, 18 * k, 2 * k), alpha(T.text, 0.6f));
        break;
    }
    c->clip = old;
}

static void as_if(struct prefs *keep) { *keep = P; }

static void back(const struct prefs *keep) {
    P = *keep;
    theme_update();
}

// for the installer
void theme_preview(struct ui *u, struct rect r, const struct global_theme *g) {
    struct ui *o = U;
    U = u;
    need_thumbs();
    struct prefs k;
    as_if(&k);
    apply_global_theme(g);
    theme_update();
    mini(r, g->wallpaper, true);
    back(&k);
    U = o;
}

// ---- appearance ---------------------------------------------------------------------------------
static struct picker file;
static void (*file_fn)(const char *);

static void set_wall(const char *p) {
    PUT(wallpaper, p);
    own_new = false;
}

static void p_wallpaper(void) {
    title("Wallpaper", "All pictures are drawn by VectraOS itself and fit every screen exactly.");
    need_thumbs();
    int rows;
    float h = 150;
    {
        struct rect g = group(1, RH);
        struct rect c = row(&g, RH, "wallpaper", "Your own picture", "PNG, JPEG or BMP from your files", 330);
        if (button(U, cut_right(&c, 130), "folder-open|Choose…", 0)) {
            file.open = true;
            file.exts = "png jpg jpeg bmp";
            file.title = "Choose a wallpaper";
            file.save = file.dirs = false;
            file_fn = set_wall;
        }
        cut_right(&c, 10);
        if (segmented(U, c, "Fill|Fit|Tile", &P.wall_fit)) dirty = true;
    }
    for (int i = 0; i < nwallpapers; i++) {
        struct rect r = cell(i, nwallpapers, 176, h, &rows);
        if (pick(r, wallpaper_name(i), !strcmp(P.wallpaper, wallpaper_name(i)), wallpaper_title(i)))
            PUT(wallpaper, wallpaper_name(i));
        struct rect p = R(r.x + 5, r.y + 5, r.w - 10, h - 37);
        if (thumb[i]) draw_image(U->c, thumb[i], p, 7, 1);
        else {
            round_fill(U->c, p, 7, T.hover);
            spinner(U, center(p, 24, 24));
        }
    }
    gap(rows * (h + 12) + 4);
    if (nown) {
        section("Your pictures");
        for (int i = 0; i < nown; i++) {
            struct rect r = cell(i, nown, 176, h, &rows);
            if (pick(r, own[i].path, !strcmp(P.wallpaper, own[i].path), base_name(own[i].path)))
                PUT(wallpaper, own[i].path);
            struct rect p = R(r.x + 5, r.y + 5, r.w - 10, h - 37);
            if (own[i].m) draw_image(U->c, own[i].m, p, 7, 1);
            else round_fill(U->c, p, 7, T.hover);
        }
        gap(rows * (h + 12));
    }
}

static void p_themes(void) {
    title("Themes",
        "A theme sets everything at once: wallpaper, colours, icons, panel, window buttons, pointer and sounds. Change any part of it afterwards.");
    need_thumbs();
    int rows;
    float h = 178;
    for (int i = 0; i < nglobal_themes; i++) {
        const struct global_theme *g = &global_themes[i];
        struct rect r = cell(i, nglobal_themes, 208, h, &rows);
        if (r.y > U->h || r.y + h < 0) continue;
        bool on = !strcmp(P.theme, g->name);
        struct rect p = R(r.x + 6, r.y + 6, r.w - 12, h - 52);
        if (pick(R(r.x, r.y, r.w, h), g, on, "")) {
            apply_global_theme(g);
            dirty = true;
            play_sound("click");
        }
        struct prefs k;
        as_if(&k);
        apply_global_theme(g);
        theme_update();
        mini(p, g->wallpaper, true);
        back(&k);
        text_in(U->c, R(r.x + 12, r.y + h - 44, r.w - 40, 20), A_LEFT, F_BOLD, T.fs, g->name, T.text);
        text_in(U->c, R(r.x + 12, r.y + h - 25, r.w - 40, 18), A_LEFT, F_REG, T.fs - 2, g->about, T.dim);
    }
    gap(rows * (h + 12));
}

static void p_look(void) {
    title("Colours and style", NULL);
    section("Mode");
    struct rect g = group(1, RH);
    int light = !P.dark;
    if (segmented(U,
            row(&g, RH, P.dark ? "moon" : "sun", "Light or dark", "Applies to the desktop and to all apps", 220),
            "moon:Dark|sun:Light", &light)) {
        set_dark(!light);
        dirty = true;
    }
    static const u32 AC[] = { 0x7C5CFF, 0x2F6BFF, 0x0EA5E9, 0x0EA5A4, 0x22C55E, 0x84CC16, 0xEAB308, 0xF97316, 0xEF4444,
        0xEC4899, 0xD946EF, 0x64748B };
    section("Accent colour");
    g = group(1, 64);
    struct rect r = cut_top(&g, 64);
    u32 now = strtoul(P.accent, NULL, 16);
    for (int i = 0; i < LEN(AC); i++) {
        float x = r.x + 14 + i * 38;
        if (x > r.x + r.w - 150) break;
        struct rect q = R(x - 14, r.y + 18, 28, 28);
        NOTE("card\t%d #%06X", now == AC[i], AC[i]);
        int h = ui_hit(U, 900 + i, q);
        disc(U->c, x, r.y + 32, h & H_HOVER ? 14.5f : 13, RGB(AC[i]));
        if (now == AC[i]) {
            ring(U->c, x, r.y + 32, 16.5f, 2, RGB(AC[i]));
            icon(U->c, "check", center(q, 15, 15), on_color(RGB(AC[i])));
        }
        if (h & H_CLICK) {
            char b[12];
            snprintf(b, 12, "%06X", AC[i]);
            PUT(accent, b);
        }
    }
    static char hex[12];
    static u32 shown;
    if (shown != now) {
        snprintf(hex, sizeof(hex), "%06X", now);
        shown = now;
    }
    struct rect hx = R(r.x + r.w - 116, r.y + 16, 116, 32);
    if (textbox(U, hx, hex, 8, "RRGGBB", E_MONO | E_CENTER)) {
        char *p = *hex == '#' ? hex + 1 : hex;
        if (strlen(p) == 6 && strspn(p, "0123456789abcdefABCDEF") == 6) {
            PUT(accent, p);
            shown = strtoul(p, NULL, 16);
        }
    }
    section("Application style");
    int rows;
    float h = 150;
    for (int i = 0; i < NSTYLES; i++) {
        struct rect c = cell(i, NSTYLES, 176, h, &rows);
        if (pick(c, style_names[i], P.style == i, style_names[i])) {
            P.style = i;
            dirty = true;
        }
        struct prefs k;
        as_if(&k);
        P.style = i;
        theme_update();
        struct rect p = R(c.x + 6, c.y + 6, c.w - 12, h - 40);
        round_fill(U->c, p, MIN(T.rad, 8), T.bg);
        struct canvas *cv = U->c;
        pv.c = cv;
        pv.w = U->w;
        pv.h = U->h;
        pv.mx = pv.my = -1e5;
        pv.clip = R(0, 0, U->w, U->h);
        int on = 1;
        float v = 0.6f;
        static char txt[24] = "Text field";
        button(&pv, R(p.x + 10, p.y + 10, 66, 28), "Button", B_PRIMARY);
        button(&pv, R(p.x + 82, p.y + 10, p.w - 92, 28), "Other", 0);
        textbox(&pv, R(p.x + 10, p.y + 44, p.w - 20, 28), txt, sizeof(txt), "", 0);
        toggle(&pv, R(p.x + 10, p.y + 78, 42, 24), &on);
        slider(&pv, R(p.x + 60, p.y + 78, p.w - 70, 24), &v, 0, 1);
        back(&k);
    }
    gap(rows * (h + 12) + 4);
    section("Shape and motion");
    g = group(4, RH);
    sl(&g, "square", "Round corners", NULL, &P.radius, 0, 20, sfmt("%.0f px", P.radius));
    P.radius = roundf(P.radius);
    sl(&g, "font", "Text size", "For menus, buttons and windows", &P.font_size, 10, 20, sfmt("%.1f", P.font_size));
    P.font_size = roundf(P.font_size * 2) / 2;
    sw(&g, "layers", "Transparency", "The wallpaper shines through panels and menus", &P.glass);
    sw(&g, "play", "Animations", "Turn off on slow computers", &P.anim);
    section("Window buttons");
    h = 92;
    int nd = 0;
    while (deco_names[nd]) nd++;
    for (int i = 0; i < nd; i++) {
        struct rect c = cell(i, nd, 150, h, &rows);
        if (pick(c, deco_names[i], P.deco == i, deco_names[i])) {
            P.deco = i;
            dirty = true;
        }
        int k = P.deco;
        P.deco = i;
        struct rect p = R(c.x + 6, c.y + 8, c.w - 12, 42);
        round_fill(U->c, p, MIN(T.rad, 8), T.side);
        float w = DECO_W[i];
        for (int j = 0; j < 3; j++)
            deco_button(U->c, P.deco_left ? R(p.x + 6 + j * w, p.y, w, 42) : R(p.x + p.w - 6 - (j + 1) * w, p.y, w, 42),
                j == 0       ? 3
                    : j == 1 ? 2
                             : 1,
                true, false, false, false);
        P.deco = k;
    }
    gap(rows * (h + 12) + 4);
    g = group(1, RH);
    if (segmented(U, row(&g, RH, "window", "Side of the buttons", NULL, 180), "Right|Left", &P.deco_left)) dirty = true;
}

static struct image *ptr_img(int t, float size, int *hx, int *hy) {
    static struct {
        struct image *m;
        float s;
        u32 a;
        int hx, hy;
    } c[12];
    u32 a = strtoul(P.accent, NULL, 16);
    if (!c[t].m || c[t].s != size || c[t].a != a) {
        image_free(c[t].m);
        c[t].m = cursor_draw(CUR_ARROW, cursor_themes[t], size, 0, &c[t].hx, &c[t].hy);
        c[t].s = size;
        c[t].a = a;
    }
    *hx = c[t].hx;
    *hy = c[t].hy;
    return c[t].m;
}

static void p_icons(void) {
    title("Icons and pointer", NULL);
    section("App icons");
    int n = 0, rows;
    while (icon_themes[n]) n++;
    float h = 112;
    static const char *const show[] = { "files", "browser", "editor", "music" };
    for (int i = 0; i < n; i++) {
        struct rect c = cell(i, n, 200, h, &rows);
        if (pick(c, icon_themes[i], !strcmp(P.icons, icon_themes[i]), icon_themes[i])) PUT(icons, icon_themes[i]);
        struct prefs k = P;
        snprintf(P.icons, sizeof(P.icons), "%s", icon_themes[i]);
        float w = (c.w - 24) / 4;
        for (int j = 0; j < 4; j++)
            app_icon(U->c, show[j], center(R(c.x + 12 + j * w, c.y + 12, w, 62), MIN(w - 6, 42), MIN(w - 6, 42)));
        P = k;
    }
    gap(rows * (h + 12) + 4);
    section("Pointer");
    n = 0;
    while (cursor_themes[n]) n++;
    h = 100;
    for (int i = 0; i < n; i++) {
        struct rect c = cell(i, n, 150, h, &rows);
        if (pick(c, cursor_themes[i], !strcmp(P.cursor, cursor_themes[i]), cursor_themes[i]))
            PUT(cursor, cursor_themes[i]);
        round_fill(U->c, R(c.x + 6, c.y + 6, c.w / 2 - 6, h - 40), 6, RGB(0xF4F5F9));
        round_fill(U->c, R(c.x + c.w / 2, c.y + 6, c.w / 2 - 6, h - 40), 6, RGB(0x20232E));
        int hx, hy;
        struct image *m = ptr_img(i, 30 * U->c->s, &hx, &hy);
        if (m)
            for (int j = 0; j < 2; j++)
                blit(U->c, m->px, m->w, m->h, m->w, (int)((c.x + c.w * (0.25f + 0.5f * j) - 8) * U->c->s) - hx,
                    (int)((c.y + 20) * U->c->s) - hy, 255);
    }
    gap(rows * (h + 12) + 4);
    struct rect g = group(1, RH);
    float v = P.cursor_size;
    if (sl(&g, "mouse", "Size of the pointer", NULL, &v, 16, 64, sfmt("%d px", P.cursor_size)))
        P.cursor_size = (int)(v / 4 + 0.5f) * 4;
}

// ---- desktop ------------------------------------------------------------------------------------
static bool pinned(const char *id) {
    char b[600], k[40];
    snprintf(b, sizeof(b), " %s ", P.pinned);
    snprintf(k, sizeof(k), " %s ", id);
    return strstr(b, k);
}

static void pin(const char *id, int what) {  // 0 remove, 1 add, 2 one place up
    char *w[64], b[512], o[512] = "", *s;
    int n = 0;
    snprintf(b, sizeof(b), "%s", P.pinned);
    for (char *t = strtok_r(b, " ", &s); t && n < 63; t = strtok_r(NULL, " ", &s))
        if (what != 0 || strcmp(t, id)) w[n++] = t;
    if (what == 1) w[n++] = (char *)id;
    if (what == 2)
        for (int i = 1; i < n; i++)
            if (!strcmp(w[i], id)) {
                char *t = w[i];
                w[i] = w[i - 1];
                w[i - 1] = t;
                break;
            }
    for (int i = 0; i < n; i++) {
        strncat(o, i ? " " : "", sizeof(o) - strlen(o) - 1);
        strncat(o, w[i], sizeof(o) - strlen(o) - 1);
    }
    PUT(pinned, o);
}

static void p_panel(void) {
    title("Panel and dock", NULL);
    need_thumbs();
    int n = 0, rows;
    while (panel_names[n]) n++;
    float h = 160;
    for (int i = 0; i < n; i++) {
        struct rect c = cell(i, n, 200, h, &rows);
        if (pick(c, panel_names[i], P.panel == i, panel_names[i])) {
            P.panel = i;
            dirty = true;
        }
        int k = P.panel;
        P.panel = i;
        mini(R(c.x + 6, c.y + 6, c.w - 12, h - 40), P.wallpaper, false);
        P.panel = k;
    }
    gap(rows * (h + 12) + 4);
    bool side = P.panel == 1 || P.panel == 3;
    struct rect g = group(3 + side, RH);
    if (side &&
        segmented(
            U, row(&g, RH, "panel", "Position", NULL, 180), P.panel == 1 ? "Bottom|Top" : "Left|Right", &P.panel_side))
        dirty = true;
    float v = P.dock_size;
    if (sl(&g, "maximize", "Size of the icons", "In the dock and the taskbar", &v, 28, 80, sfmt("%d px", P.dock_size)))
        P.dock_size = (int)(v / 2 + 0.5f) * 2;
    sw(&g, "zoom-in", "Magnify under the pointer", "Icons grow when the pointer is near", &P.dock_zoom);
    sw(&g, "eye-off", "Hide when a window is large", "Move the pointer to the edge to bring the dock back",
        &P.panel_hide);
    section("Parts of the panel");
    static const struct {
        const char *i, *n, *a;
        int bit;
    } PT[] = { { "paste", "Clipboard", "What was copied last, and what you have pinned. Super+V", PART_CLIP },
        { "volume", "Sound", "Volume, microphone, and what is playing", PART_SOUND },
        { "battery", "Battery", "On computers that have one", PART_POWER },
        { "play", "Player", "Pause and continue while something plays", PART_PLAYER },
        { "bell", "Notifications", "With a dot when there is something new", PART_BELL },
        { "keyboard", "Caps Lock", "A sign while it is on", PART_CAPS },
        { "chart", "Load", "Two columns for the processor and memory", PART_METER },
        { "moon", "Night light", "On and off with a click", PART_NIGHT },
        { "g-shot", "Screenshot", "Opens the Screenshot app", PART_SHOT },
        { "display", "Show the desktop", "All windows out of the way, and back. Super+D", PART_DESK } };
    g = group(LEN(PT) + 1, RH);
    for (int j = 0; j < LEN(PT); j++) {
        int on = !!(P.parts & PT[j].bit);
        if (toggle(U, row(&g, RH, PT[j].i, PT[j].n, PT[j].a, 50), &on)) {
            P.parts ^= PT[j].bit;
            dirty = true;
        }
    }
    sw(&g, "info", "Battery level as a number", "Next to the symbol", &P.battery_text);
    section("Apps in the dock");
    char b[512], *s;
    snprintf(b, sizeof(b), "%s", P.pinned);
    int np = 0;
    for (const char *p = P.pinned; *p; p++) np += (p == P.pinned || p[-1] == ' ') && *p != ' ';
    g = group(MAX(np, 1), 44);
    int i = 0;
    char id_[40];
    if (!np) row(&g, 44, NULL, "No apps yet", NULL, 0);
    for (char *t = strtok_r(b, " ", &s); t; t = strtok_r(NULL, " ", &s), i++) {
        const struct app *a = app_find(t);
        snprintf(id_, sizeof(id_), "%s", t);
        struct rect rr = R(g.x, g.y, g.w, 44), c = row(&g, 44, NULL, a ? sfmt("          %s", a->name) : t, NULL, 76);
        app_icon(U->c, t, R(rr.x, rr.y + 8, 28, 28));
        if (icon_button(U, cut_right(&c, 32), "close", "Remove", 0)) {
            pin(id_, 0);
            break;
        }
        cut_right(&c, 6);
        if (i && icon_button(U, cut_right(&c, 32), "arrow-up", "Move up", 0)) {
            pin(id_, 2);
            break;
        }
    }
    char items[1200] = "Add an app…";
    const char *ids[64];
    int k = 0;
    for (int j = 0; j < napps; j++)
        if (!pinned(apps[j].id) && strcmp(apps[j].id, "installer")) {
            ids[k++] = apps[j].id;
            strncat(items, "|", sizeof(items) - strlen(items) - 1);
            strncat(items, apps[j].name, sizeof(items) - strlen(items) - 1);
        }
    int sel = 0;
    if (k && dropdown(U, take(34), items, &sel) && sel > 0) pin(ids[sel - 1], 1);
    gap(14);
    section("Workspaces and windows");
    g = group(4, RH);
    int ws = P.workspaces - 1;
    if (dd(&g, "columns", "Number of workspaces", "Super + Page up and Page down switch between them",
            "1|2|3|4|5|6|7|8", &ws, 90))
        P.workspaces = ws + 1;
    sw(&g, "grid", "Overview in the corner", "Touch the top left corner to see all windows", &P.hot_corner);
    v = P.tile_gap;
    if (sl(&g, "layout", "Space between snapped windows", NULL, &v, 0, 32, sfmt("%d px", P.tile_gap)))
        P.tile_gap = (int)(v + 0.5f);
    sw(&g, "display", "Icons on the desktop", "Home, trash, drives and the files in the Desktop folder",
        &P.desktop_icons);
}

static void p_widgets(void) {
    title("Widgets", "Small helpers on the desktop. Drag them where you like.");
    static const struct {
        const char *i, *n, *a;
    } W[] = { { "clock", "Clock", "Time and date in large type" }, { "calendar", "Calendar", "The current month" },
        { "chart", "System", "Load of the processor and memory" }, { "clock", "Analogue clock", "With hands" },
        { "note", "Note", "The latest note from the Notes app" }, { "disk", "Storage", "Free space on your disks" },
        { "music", "Player", "What is playing, and the volume" }, { "battery", "Battery", "How long it lasts" },
        { "paste", "Copied", "The last four things that you have copied" },
        { "globe", "Network speed", "How much comes in and goes out" },
        { "clock", "World clock", "The cities from the Clock app" },
        { "quote", "Quote", "A new one every day, from Wellbeing" },
        { "droplet", "Water", "What you drank today, and a button for the next glass" },
        { "check", "Tasks", "What has to be done today, from Wellbeing" },
        { "image", "Picture frame", "Pictures from your folder Pictures, one after the other" },
        { "moon", "Moon", "How it looks tonight, and when it is full" },
        { "history", "Time passed", "How much of the day, the month and the year is over" } };
    struct rect g = group(LEN(W), RH);
    for (int i = 0; i < LEN(W); i++) {
        int on = P.widgets >> i & 1;
        if (toggle(U, row(&g, RH, W[i].i, W[i].n, W[i].a, 50), &on)) {
            P.widgets ^= 1 << i;
            dirty = true;
        }
    }
    g = group(1, RH);
    if (act(&g, "undo", "Positions", "Back to the right edge of the screen", "Reset", 0)) PUT(widget_pos, "");
}

static const char *const SND[] = { "startup", "login", "logout", "notify", "error", "volume", "click", "screenshot",
    "trash", "lock", "unlock", "plug", "unplug", "alarm", "done" };

static void p_sound(void) {
    title("Sound", NULL);
    struct vx_master m;
    if (audio_get(&m)) {
        section("Volume");
        struct rect g = group(3, RH);
        float v = m.volume;
        struct rect c = row(&g, RH, m.muted ? "volume-mute" : "volume", *m.name ? m.name : "Speakers",
            m.headphones ? "Headphones are plugged in" : "Built-in output", 300);
        int mute = m.muted;
        if (icon_button(U, cut_right(&c, 34), m.muted ? "volume-mute" : "volume", m.muted ? "Unmute" : "Mute",
                mute ? B_ON : 0)) {
            m.muted = !m.muted;
            audio_set(&m);
        }
        text_in(U->c, cut_right(&c, 52), A_CENTER, F_MED, T.fs, sfmt("%u%%", m.volume), T.dim);
        if (slider(U, c, &v, 0, 100)) {
            m.volume = v;
            m.muted = 0;
            audio_set(&m);
        }
        static bool was;
        if (was && !U->down) play_sound("volume");
        was = U->active && U->down && U->my > c.y && U->my < c.y + c.h && U->mx > c.x;
        v = m.mic_gain;
        if (sl(&g, "mic", "Microphone", "Level of recordings", &v, 0, 100, sfmt("%u%%", m.mic_gain))) {
            m.mic_gain = v;
            audio_set(&m);
        }
        if (act(&g, "music", "Test", "Plays the start-up sound", "play|Play", 0)) play_sound("startup");
    } else
        info("volume-mute",
            "No sound device was found. VectraOS supports the sound chips of most PCs (Intel High Definition Audio and AC’97).");
    section("System sounds");
    struct rect g = group(1, RH);
    sw(&g, "bell", "Play sounds", "For notifications, errors and other events", &P.ui_sounds);
    int n = 0, rows;
    while (sound_themes[n]) n++;
    float h = 76;
    static const char *const about[] = { "Clear and modern", "Warm wood", "Bright bells", "Eight bits",
        "Quiet and round", "Nothing at all" };
    for (int i = 0; i < n; i++) {
        struct rect c = cell(i, n, 200, h, &rows);
        if (pick(c, sound_themes[i], !strcmp(P.sounds, sound_themes[i]), sound_themes[i])) {
            PUT(sounds, sound_themes[i]);
            prefs_save();
            dirty = false;
            play_sound("login");
        }
        icon(U->c, i == n - 1 ? "volume-mute" : "music", R(c.x + 12, c.y + 14, 24, 24), T.accent);
        text_in(U->c, R(c.x + 46, c.y + 14, c.w - 56, 24), A_LEFT, F_REG, T.fs - 1, about[MIN(i, 5)], T.dim);
    }
    gap(rows * (h + 12) + 4);
    section("Listen");
    h = 34;
    for (int i = 0; i < LEN(SND); i++) {
        struct rect c = cell(i, LEN(SND), 118, h, &rows);
        char l[40];
        snprintf(l, sizeof(l), "play|%c%s", toupper(*SND[i]), SND[i] + 1);
        if (button(U, c, l, B_LEFT)) play_sound(SND[i]);
    }
    gap(rows * (h + 12));
}

static const char *const BOOT[] = { "aurora", "orbit", "daylight", "neon", "ember", "forest", "minimal", "text" };
static char boot_now[24];
static int boot_want;

static void boot_do(void) {
    char e[256];
    if (vsys(e, sizeof(e), "bootconf", "splash", BOOT[boot_want], NULL))
        say(*e ? e : "The boot screen could not be changed.", true);
    else {
        snprintf(boot_now, sizeof(boot_now), "%s", BOOT[boot_want]);
        say("Shown at the next start.", false);
    }
}

static void greet_do(void) {
    char e[256];
    char *t = read_file(config_path("settings.conf"), NULL);
    if (!t || vsys(e, sizeof(e), "greeter", t, NULL)) say("The login screen could not be changed.", true);
    else say("The login screen now looks like your desktop.", false);
    free(t);
}

static void boot_mini(struct rect r, int i) {
    static const struct {
        u32 top, bot, logo, bar;
    } C[] = { { 0x0B0D1A, 0x15324A, 0xFFFFFF, 0x7C5CFF }, { 0x08090F, 0x12131F, 0xFFFFFF, 0x9AA3FF },
        { 0xF6F8FD, 0xDFE6F7, 0x4B5CFF, 0x4B5CFF }, { 0x12041F, 0x2A0A3C, 0xFF3D9A, 0x22D3EE },
        { 0x160805, 0x3A130A, 0xFF9A5A, 0xFF7A3D }, { 0x06130D, 0x12301F, 0x86EFAC, 0x4ADE80 },
        { 0x000000, 0x000000, 0xE8EAF0, 0x707688 }, { 0x000000, 0x000000, 0, 0 } };
    struct canvas *c = U->c;
    round_grad(c, r, 7, RGB(C[i].top), RGB(C[i].bot));
    if (i == 7) {
        static const char *l[] = { "mm: 512 MiB", "pci: 6 devices", "disk: nvme0n1", "net: eth0 up" };
        for (int k = 0; k < 4; k++)
            text_in(c, R(r.x + 10, r.y + 10 + k * 14, r.w - 16, 14), 0, F_MONO, 8.5f, l[k], RGB(0xB8C0D0));
        return;
    }
    logo(c, center(R(r.x, r.y - 8, r.w, r.h), 34, 34), RGB(C[i].logo), RGB(C[i].bar));
    if (i == 1) {
        ring(c, r.x + r.w / 2, r.y + r.h / 2 - 8, 26, 1, alpha(RGB(C[i].bar), 0.4f));
        disc(c, r.x + r.w / 2 + 26, r.y + r.h / 2 - 8, 3, RGB(C[i].bar));
    } else if (i != 6) {
        struct rect b = R(r.x + r.w / 2 - 28, r.y + r.h - 18, 56, 3);
        round_fill(c, b, 1.5f, i == 2 ? 0x30000000 : 0x30FFFFFF);
        b.w = 34;
        round_fill(c, b, 1.5f, RGB(C[i].bar));
    }
}

static void p_splash(void) {
    title("Splash and login screens", NULL);
    int rows;
    float h = 140;
    if (!*boot_now) {
        char *c = read_file("/proc/cmdline", NULL), *p = c ? strstr(c, "splash=") : NULL;
        snprintf(boot_now, sizeof(boot_now), "%.*s", p ? (int)strcspn(p + 7, " \n") : 6, p ? p + 7 : "aurora");
        free(c);
    }
    section("While the computer starts");
    if (is_live())
        info("info",
            "The boot screen can be changed after VectraOS has been installed. On this medium, add splash=neon (or another name) to the command line in the boot menu.");
    for (int i = 0; i < LEN(BOOT); i++) {
        struct rect c = cell(i, LEN(BOOT), 160, h, &rows);
        char nm[24];
        snprintf(nm, sizeof(nm), "%c%s", toupper(*BOOT[i]), BOOT[i] + 1);
        if (pick(c, BOOT[i], !strcmp(boot_now, BOOT[i]), nm)) {
            if (is_live()) say("Install VectraOS first.", true);
            else {
                boot_want = i;
                admin_do("The boot screen is the same for everybody who uses this computer.", boot_do);
            }
        }
        boot_mini(R(c.x + 6, c.y + 6, c.w - 12, h - 40), i);
    }
    gap(rows * (h + 12) + 4);
    section("After logging in");
    for (int i = 0; i < 5; i++) {
        struct rect c = cell(i, 5, 160, h, &rows);
        if (pick(c, splash_names[i], P.splash == i, splash_names[i])) {
            P.splash = i;
            dirty = true;
        }
        struct rect p = R(c.x + 6, c.y + 6, c.w - 12, h - 40);
        struct box k = clip_to(U->c, p);
        float ox = U->c->ox, oy = U->c->oy;
        U->c->ox += p.x;
        U->c->oy += p.y;
        if (i < 4) {
            splash_draw(U->c, p.w, p.h, i, 0.4f + fmodf(U->t, 1.2f), 1.6f);
            if (P.anim) ui_wake(U, 0.05);
        } else {
            fill(U->c, R(0, 0, p.w, p.h), RGB(0x0B0C14));
            text_in(U->c, R(0, 0, p.w, p.h), A_CENTER, F_REG, T.fs - 1, "Straight to the desktop", RGB(0x9AA3B8));
        }
        U->c->ox = ox;
        U->c->oy = oy;
        U->c->clip = k;
    }
    gap(rows * (h + 12) + 4);
    section("Login and lock screen");
    need_thumbs();
    struct image *w = thumb_of(P.wallpaper);
    for (int i = 0; i < 4; i++) {
        struct rect c = cell(i, 4, 160, h, &rows);
        if (pick(c, login_names[i], P.login == i, login_names[i])) {
            P.login = i;
            dirty = true;
        }
        struct rect p = R(c.x + 6, c.y + 6, c.w - 12, h - 40);
        if (w) draw_image(U->c, w, p, 7, 1);
        else round_fill(U->c, p, 7, T.side);
        round_fill(U->c, p, 7, 0x58000000);
        color ink = RGB(0xFFFFFF);
        float cx = p.x + p.w / 2, cy = p.y + p.h / 2;
        if (i == 0) {
            round_fill(U->c, center(p, 74, 72), 7, alpha(T.card, 0.9f));
            disc(U->c, cx, cy - 14, 11, T.accent);
            round_fill(U->c, R(cx - 26, cy + 10, 52, 9), 3, T.field);
        } else if (i == 1) {
            round_fill(U->c, R(p.x, p.y, p.w * 0.4f, p.h), 7, alpha(T.card, 0.92f));
            disc(U->c, p.x + p.w * 0.2f, cy - 14, 10, T.accent);
            round_fill(U->c, R(p.x + 10, cy + 8, p.w * 0.4f - 20, 9), 3, T.field);
            text_in(U->c, R(p.x + p.w * 0.4f, p.y, p.w * 0.6f, p.h), A_CENTER, F_BOLD, 17, "10:08", ink);
        } else if (i == 2) {
            text_in(U->c, R(p.x, cy - 16, p.w, 14), A_CENTER, F_MED, 9, "Welcome back", ink);
            fill(U->c, R(cx - 30, cy + 12, 60, 1), ink);
        } else {
            text_in(U->c, R(p.x + 8, p.y + 8, p.w, 34), A_LEFT, F_BOLD, 30, "10:08", ink);
            disc(U->c, p.x + 20, p.y + p.h - 18, 8, T.accent);
            round_fill(U->c, R(p.x + 34, p.y + p.h - 22, 60, 9), 3, 0x60FFFFFF);
        }
    }
    gap(rows * (h + 12) + 4);
    struct rect g = group(1, RH);
    if (act(&g, "user", "Use my theme on the login screen",
            "Wallpaper, colours and style, also before anybody has logged in", "Apply", is_live() ? B_OFF : 0)) {
        prefs_save();
        admin_do("The login screen is the same for everybody who uses this computer.", greet_do);
    }
}

// ---- computer -----------------------------------------------------------------------------------
static char old_mode[16];
static double tried_t;
static struct vx_fbinfo fb;
static u32 modes[64][2];
static int nmodes = -1;

static void res_do(void) {
    static const char *const R_[] = { "1024x768", "1280x720", "1280x800", "1366x768", "1440x900", "1600x900",
        "1680x1050", "1920x1080", "1920x1200", "2560x1440", "3840x2160" };
    char e[256];
    if (vsys(e, sizeof(e), "bootconf", "resolution", R_[CLAMP(boot_want, 0, LEN(R_) - 1)], NULL))
        say(*e ? e : "The resolution could not be changed.", true);
    else say("Used from the next start on.", false);
}

static bool has_lid(void) {
    char *b = read_file(getenv("AURA_POWER") ? getenv("AURA_POWER") : "/run/power", NULL);
    bool l = b && strstr(b, "lid ");
    free(b);
    return l;
}

static void p_display(void) {
    title("Display", NULL);
    if (nmodes < 0) {
        nmodes = 0;
        int f = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
        if (f >= 0) {
            if (ioctl(f, VXFB_INFO, &fb)) memset(&fb, 0, sizeof(fb));
            if (fb.can_modeset) {
                nmodes = ioctl(f, VXFB_MODES, modes);
                if (nmodes < 0) nmodes = 0;
            }
            close(f);
        }
    }
    struct rect g = group(2, RH);
    if (nmodes > 0) {
        char it[1200] = "";
        int sel = -1;
        for (int i = 0; i < nmodes && i < 64; i++) {
            char t[32];
            snprintf(t, sizeof(t), "%s%u × %u", i ? "|" : "", modes[i][0], modes[i][1]);
            strncat(it, t, sizeof(it) - strlen(it) - 1);
            if (modes[i][0] == fb.width && modes[i][1] == fb.height) sel = i;
        }
        if (dropdown(U, row(&g, RH, "display", "Resolution", "Size of the picture in pixels", 170), it, &sel) &&
            sel >= 0) {
            snprintf(old_mode, sizeof(old_mode), "%ux%u", fb.width, fb.height);
            PUT(mode, sfmt("%ux%u", modes[sel][0], modes[sel][1]));
            fb.width = modes[sel][0];
            fb.height = modes[sel][1];
            tried_t = U->t;
        }
    } else {
        int sel = -1;
        static const u16 RS[][2] = { { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1366, 768 }, { 1440, 900 },
            { 1600, 900 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 }, { 3840, 2160 } };
        for (int i = 0; i < LEN(RS); i++)
            if (RS[i][0] == fb.width && RS[i][1] == fb.height) sel = i;
        if (dropdown(U,
                row(&g, RH, "display", "Resolution",
                    fb.width ? sfmt("Now %u × %u. This graphics card changes it at the next start", fb.width, fb.height)
                             : "Set by the firmware",
                    170),
                "1024 × 768|1280 × 720|1280 × 800|1366 × 768|1440 × 900|1600 × 900|1680 × 1050|1920 × 1080|1920 × 1200|2560 × 1440|3840 × 2160",
                &sel) &&
            sel >= 0) {
            if (is_live()) say("Install VectraOS first, or choose a resolution in the boot menu.", true);
            else {
                boot_want = sel;
                admin_do("The resolution is part of the boot settings.", res_do);
            }
        }
    }
    static const float SC[] = { 0, 1, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3 };
    int s = 0;
    for (int i = 0; i < LEN(SC); i++)
        if (fabsf(P.scale - SC[i]) < 0.01f) s = i;
    if (dd(&g, "zoom-in", "Size of everything", "Larger is easier to read on small, sharp screens",
            "Automatic|100 %|125 %|150 %|175 %|200 %|250 %|300 %", &s, 170))
        P.scale = SC[s];
    section("Brightness");
    g = group(1, RH);
    float br = P.bright;
    if (sl(&g, "sun", "Brightness", "Darkens the picture. The lamp behind it stays as it is", &br, 20, 100,
            sfmt("%d%%", P.bright)))
        P.bright = (int)(br + 0.5f);
    section("Night light");
    g = group(1 + !!P.night, RH);
    sw(&g, "moon", "Night light", "Less blue light, easier on the eyes in the evening", &P.night);
    if (P.night) sl(&g, "sun", "Warmth", NULL, &P.night_warm, 0.05f, 1, sfmt("%.0f%%", P.night_warm * 100));
    section("When you are away");
    bool lid = has_lid();
    g = group(2 + lid, RH);
    static const int MN[] = { 1, 2, 5, 10, 15, 30, 60, 0 };
    const char *it = "1 minute|2 minutes|5 minutes|10 minutes|15 minutes|30 minutes|1 hour|Never";
    int a = 7, b = 7;
    for (int i = 0; i < 7; i++) {
        if (P.blank_min == MN[i]) a = i;
        if (P.lock_min == MN[i]) b = i;
    }
    if (dd(&g, "moon", "Turn the screen dark", NULL, it, &a, 150)) P.blank_min = MN[a];
    if (dd(&g, "lock", "Lock the screen", "You need your password to continue", it, &b, 150)) P.lock_min = MN[b];
    if (lid)
        dd(&g, "laptop", "When the lid is closed", "The computer has no standby mode", "Lock|Do nothing|Power off",
            &P.lid, 150);
    info("cpu",
        "The picture is drawn by the processor and shown through the display interface that every graphics card has at start-up, integrated or dedicated. VectraOS has no 3D drivers for graphics chips.");
}

static char ipf[4][20], hostn[64], dns_[128];
static int netsel = -1;
static bool manual, net_note;
static char net_name[16];

static bool ip_ok(const char *s) {
    struct in_addr a;
    return inet_pton(AF_INET, s, &a) == 1;
}

static const char *ips(u32 a) {
    struct in_addr i = { a };
    char b[20];
    return sfmt("%s", inet_ntop(AF_INET, &i, b, sizeof(b)));
}

static void net_do(void) {
    char e[256];
    int r = manual ? vsys(e, sizeof(e), "network", net_name, ipf[0], ipf[1], ipf[2], ipf[3], NULL)
                   : vsys(e, sizeof(e), "network", net_name, "dhcp", NULL);
    say(r ? (*e ? e : "The network could not be changed.") : "Network settings saved.", r);
}

static bool net_on;

static void net_onoff(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "network", net_name, net_on ? "dhcp" : "off", NULL);
    if (r) say(*e ? e : "The network could not be changed.", true);
}

static void host_do(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "hostname", hostn, NULL);
    say(r ? (*e ? e : "The name could not be changed.") : "The computer has a new name.", r);
}

static void dns_do(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "dns", dns_, NULL);
    say(r ? (*e ? e : "The servers could not be changed.") : "Name servers saved.", r);
}

static struct task ping;
static char ping_out[200];

static void ping_work(struct task *t) {
    (void)t;
    int st;
    const char *av[] = { "wget", "-q", "-O", "/dev/null", "-T", "8", "http://neverssl.com/", NULL };
    char *o = run_capture(av, &st);
    snprintf(ping_out, sizeof(ping_out), "%s", st ? "No connection to the internet." : "The internet works.");
    free(o);
}

static void ping_done(struct task *t) {
    (void)t;
    say(ping_out, strstr(ping_out, "No ") != NULL);
}

static void p_network(void) {
    title("Network", NULL);
    struct vx_netif n[16];
    int c = vx_netcfg(VX_NET_LIST, n, 16), shown = 0;
    for (int i = 0; i < c; i++) {
        if (n[i].loopback) continue;
        shown++;
        bool open = netsel == i;
        struct rect g = group(open ? 4 + 2 * manual : 2, RH);
        char about[160];
        if (!n[i].up) snprintf(about, sizeof(about), "Turned off");
        else if (!n[i].link) snprintf(about, sizeof(about), "Cable unplugged");
        else if (!n[i].ip) snprintf(about, sizeof(about), "Waiting for an address");
        else snprintf(about, sizeof(about), "%s · router %s", ips(n[i].ip), ips(n[i].gateway));
        struct rect r = row(&g, RH, "ethernet",
            sfmt("%s  (%s)", !strncmp(n[i].name, "usb", 3) ? "USB network or phone" : "Wired network", n[i].name),
            about, 170);
        int on = n[i].up;
        if (toggle(U, cut_right(&r, 50), &on)) {
            net_on = on;
            snprintf(net_name, sizeof(net_name), "%s", n[i].name);
            admin_do("Network settings apply to everybody who uses this computer.", net_onoff);
        }
        cut_right(&r, 10);
        if (button(U, r, open ? "Close" : "Configure", 0)) {
            netsel = open ? -1 : i;
            manual = !n[i].dhcp;
            const u32 v[] = { n[i].ip, n[i].mask, n[i].gateway, n[i].dns };
            for (int k = 0; k < 4; k++) snprintf(ipf[k], 20, "%s", v[k] ? ips(v[k]) : "");
            snprintf(net_name, sizeof(net_name), "%s", n[i].name);
            U->again = true;
        }
        if (open) {
            int m = manual;
            if (segmented(U,
                    row(&g, RH, NULL, "Address", manual ? "You enter the numbers" : "The router hands out the numbers",
                        220),
                    "Automatic|Manual", &m)) {
                manual = m;
                U->again = true;
            }
            if (manual)
                for (int k = 0; k < 4; k += 2) {
                    static const char *L[] = { "Address", "Network mask", "Router", "Name server" };
                    struct rect q = cut_top(&g, RH);
                    float w = (q.w - 12) / 2;
                    for (int j = 0; j < 2; j++) {
                        struct rect f = R(q.x + j * (w + 12), q.y + 9, w, 34);
                        text_in(U->c, cut_left(&f, 104), A_LEFT, F_REG, T.fs, L[k + j], T.dim);
                        textbox(U, f, ipf[k + j], 20, k + j == 1 ? "255.255.255.0" : "192.168.1.2", 0);
                        if (*ipf[k + j] && !ip_ok(ipf[k + j])) round_line(U->c, f, T.rad_s, 1.5f, T.bad);
                    }
                }
            bool good = !manual ||
                (ip_ok(ipf[0]) && ip_ok(ipf[1]) && (!*ipf[2] || ip_ok(ipf[2])) && (!*ipf[3] || ip_ok(ipf[3])));
            if (act(&g, NULL, "Save the settings", "Used from now on, also after a restart", "Save",
                    good ? B_PRIMARY : B_OFF)) {
                for (int k = 2; k < 4; k++)
                    if (!*ipf[k]) strcpy(ipf[k], "0.0.0.0");
                admin_do("Network settings apply to everybody who uses this computer.", net_do);
            }
        }
        row(&g, RH, NULL, sfmt("Received %s, sent %s", size_str(n[i].rx), size_str(n[i].tx)),
            sfmt("%s · address %02x:%02x:%02x:%02x:%02x:%02x", n[i].driver, n[i].mac[0], n[i].mac[1], n[i].mac[2],
                n[i].mac[3], n[i].mac[4], n[i].mac[5]),
            0);
    }
    if (!shown)
        info("ethernet",
            "No network adapter was found. Plug in a network cable, or connect a phone with a USB cable and turn on USB tethering on the phone.");
    info("wifi-off",
        "Wi-Fi and Bluetooth are not supported. Every wireless chip needs its own large driver and firmware from its maker, and VectraOS does not have them. A network cable, or a phone connected by USB, works without any set-up.");
    ui_wake(U, 2);
    struct rect g = group(3, RH);
    if (!*hostn) snprintf(hostn, sizeof(hostn), "%s", first_line("/etc/hostname"));
    struct rect r = row(&g, RH, "tag", "Name of this computer", "Other devices see this name", 300);
    if (button(U, cut_right(&r, 76), "Save", strcmp(hostn, first_line("/etc/hostname")) && *hostn ? B_PRIMARY : B_OFF))
        admin_do("The name of the computer is the same for everybody.", host_do);
    cut_right(&r, 8);
    textbox(U, r, hostn, sizeof(hostn), "vectra", 0);
    if (!net_note) {
        net_note = true;
        char *t = read_file("/etc/dns.conf", NULL);
        *dns_ = 0;
        for (char *p = t; p && (p = strstr(p, "nameserver "));) {
            p += 11;
            int l = strcspn(p, "\n");
            snprintf(dns_ + strlen(dns_), sizeof(dns_) - strlen(dns_), "%s%.*s", *dns_ ? ", " : "", l, p);
        }
        free(t);
    }
    r = row(&g, RH, "globe", "Own name servers", "Empty means: ask the router", 300);
    if (button(U, cut_right(&r, 76), "Save", 0))
        admin_do("Name servers apply to everybody who uses this computer.", dns_do);
    cut_right(&r, 8);
    textbox(U, r, dns_, sizeof(dns_), "9.9.9.9, 1.1.1.1", 0);
    r = row(&g, RH, "activity", "Test the connection", "Opens a small web page in the background", 96);
    if (ping.state) spinner(U, center(r, 24, 24));
    else if (button(U, r, "Test", 0)) task_start(&ping, ping_work, ping_done, NULL);
}

static bool has_word(const char *l, const char *w) {
    char b[80], k[24];
    snprintf(b, sizeof(b), " %s ", l);
    snprintf(k, sizeof(k), " %s ", w);
    return strstr(b, k);
}

static void p_input(void) {
    title("Keyboard and mouse", NULL);
    section("Keyboard layouts");
    char b[64], *s;
    snprintf(b, sizeof(b), "%s", P.keymaps);
    int n = 0;
    for (char *t = strtok_r(b, " ", &s); t; t = strtok_r(NULL, " ", &s)) n++;
    snprintf(b, sizeof(b), "%s", P.keymaps);
    struct rect g = group(MAX(n, 1), 46);
    for (char *t = strtok_r(b, " ", &s); t; t = strtok_r(NULL, " ", &s)) {
        int k = 0;
        while (k < keymap_count() && strcmp(keymap_id(k), t)) k++;
        bool on = !strcmp(P.keymap, t);
        struct rect c = row(&g, 46, on ? "check" : "keyboard", k < keymap_count() ? keymap_name(k) : t, NULL, 120);
        if (n > 1 && icon_button(U, cut_right(&c, 32), "close", "Remove", 0)) {
            char o[64] = "", m[64], *q;
            snprintf(m, sizeof(m), "%s", P.keymaps);
            for (char *w = strtok_r(m, " ", &q); w; w = strtok_r(NULL, " ", &q))
                if (strcmp(w, t)) {
                    strncat(o, *o ? " " : "", sizeof(o) - strlen(o) - 1);
                    strncat(o, w, sizeof(o) - strlen(o) - 1);
                }
            PUT(keymaps, o);
            if (on) {
                o[strcspn(o, " ")] = 0;
                PUT(keymap, o);
            }
            break;
        }
        cut_right(&c, 6);
        if (!on && button(U, cut_right(&c, 70), "Use", 0)) PUT(keymap, t);
    }
    char it[1400] = "Add a layout…";
    int ids[64], k = 0;
    for (int i = 0; i < keymap_count(); i++)
        if (!has_word(P.keymaps, keymap_id(i))) {
            ids[k++] = i;
            strncat(it, "|", sizeof(it) - strlen(it) - 1);
            strncat(it, keymap_name(i), sizeof(it) - strlen(it) - 1);
        }
    int sel = 0;
    if (n < 8 && dropdown(U, take(34), it, &sel) && sel > 0) {
        char o[80];
        snprintf(o, sizeof(o), "%s %s", P.keymaps, keymap_id(ids[sel - 1]));
        PUT(keymaps, o);
    }
    gap(6);
    caption(U, take(20), "Super + Space switches to the next layout.", 0);
    gap(8);
    section("Keyboard");
    g = group(3, RH);
    float v = P.repeat_delay;
    if (sl(&g, "clock", "Delay until a held key repeats", NULL, &v, 150, 1000, sfmt("%d ms", P.repeat_delay)))
        P.repeat_delay = (int)(v / 10) * 10;
    v = P.repeat_rate;
    if (sl(&g, "repeat", "Speed of repeating", NULL, &v, 5, 60, sfmt("%d/s", P.repeat_rate))) P.repeat_rate = v;
    static char try_[128];
    textbox(U, row(&g, RH, "keyboard", "Try it here", NULL, 300), try_, sizeof(try_), "Type or hold a key", 0);
    if (getenv("AURA_TOUCHPAD")) {
        section("Touchpad");
        g = group(7, RH);
        sl(&g, "touch", "Speed", NULL, &P.touch_speed, 0.3f, 3, sfmt("%.2f×", P.touch_speed));
        sw(&g, "cursor", "Tap to click", "Two fingers are the right button, three the middle one", &P.touch_tap);
        sw(&g, "corner", "Right button in the corner", "When the lower right corner is pressed down", &P.touch_corner);
        sw(&g, "arrow-down", "The page follows your fingers", "Two fingers scroll, like on a phone", &P.touch_natural);
        sw(&g, "zoom-in", "Zoom with two fingers", "Move them apart or together", &P.touch_zoom);
        sw(&g, "columns", "Swipe with three fingers", "Sideways: other workspace. Up: all windows", &P.touch_swipe);
        sw(&g, "keyboard", "Rest while typing", "Hands on the pad do not move the pointer", &P.touch_typing);
    }
    section("Mouse");
    g = group(4, RH);
    sl(&g, "mouse", "Speed of the pointer", NULL, &P.mouse_speed, 0.25f, 3, sfmt("%.2f×", P.mouse_speed));
    sw(&g, "flip", "Left-handed", "Swaps the left and right button", &P.left_handed);
    sw(&g, "arrow-down", "Reversed scrolling", "The page follows your fingers, like on a phone", &P.natural_scroll);
    v = P.dbl_ms;
    struct rect r = row(&g, RH, "cursor", "Double-click speed", "Double-click the square to try it", 320);
    static bool lit;
    struct rect q = center(cut_right(&r, 44), 30, 30);
    NOTE("double\t%d", lit);
    int h = ui_hit(U, 7171, q);
    if (h & H_DBL) lit = !lit;
    round_fill(U->c, q, 6, lit ? T.accent : T.press);
    icon(U->c, "smile", center(q, 18, 18), lit ? T.on_accent : T.dim);
    text_in(U->c, cut_right(&r, 62), A_CENTER, F_MED, T.fs, sfmt("%d ms", P.dbl_ms), T.dim);
    if (slider(U, r, &v, 150, 900)) {
        P.dbl_ms = (int)(v / 10) * 10;
        dirty = true;
    }
    section("Shortcuts");
    static const char *const SC[][2] = { { "Super", "Launcher: apps, files, settings, sums" },
        { "Super + arrows", "Snap, maximise and restore windows" }, { "Alt + Tab", "Next window" },
        { "Super + W", "All windows and workspaces" }, { "Super + Page up / down", "Other workspace" },
        { "Super + E / T / B / I", "Files, Terminal, Browser, Settings" },
        { "Super + A / N", "Quick settings, calendar" }, { "Print", "Picture of the screen" },
        { "Super + Shift + S", "Picture of a part of the screen" }, { "Super + R", "Record the screen" },
        { "Super + L", "Lock" }, { "Super + D", "Show the desktop" }, { "Super + Q or Alt + F4", "Close the window" },
        { "Ctrl + Alt + Delete", "Log out, restart, turn off" } };
    g = group(LEN(SC), 34);
    for (int i = 0; i < LEN(SC); i++) {
        struct rect w = cut_top(&g, 34);
        text_in(U->c, cut_left(&w, 210), A_LEFT, F_MED, T.fs - 0.5f, SC[i][0], T.accent);
        text_in(U->c, w, A_LEFT, F_REG, T.fs - 0.5f, SC[i][1], T.text);
    }
}

static struct scroll zsc;
static char zq[64], ztz[96], tset[24];
static time_t newtime;

static void zone_do(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "timezone", ztz, NULL);
    if (r) say(*e ? e : "The time zone could not be changed.", true);
    else prefs_save();
}

static void time_do(void) {
    char e[256], b[24];
    snprintf(b, sizeof(b), "%lld", (long long)newtime);
    int r = vsys(e, sizeof(e), "time", b, NULL);
    say(r ? (*e ? e : "The clock could not be set.") : "The clock is set.", r);
}

static void p_time(void) {
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    static const char *D[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" },
                      *MO[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September",
                          "October", "November", "December" };
    title("Date and time", NULL);
    struct rect r = take(92);
    card(U, r);
    text_in(U->c, R(r.x + 20, r.y + 10, 220, 50), A_LEFT, F_BOLD, 40,
        sfmt("%02d:%02d:%02d", m.tm_hour, m.tm_min, m.tm_sec), T.text);
    text_in(U->c, R(r.x + 20, r.y + 58, r.w, 22), A_LEFT, F_REG, T.fs,
        sfmt("%s, %d %s %d · %s", D[m.tm_wday], m.tm_mday, MO[m.tm_mon], m.tm_year + 1900, zone_offset(&m)), T.dim);
    gap(12);
    ui_wake(U, 1);
    struct rect g = group(4, RH);
    struct rect c = row(&g, RH, "clock", "Set the clock", "Year-month-day hours:minutes", 280);
    if (button(U, cut_right(&c, 70), "Set", 0)) {
        struct tm x = { .tm_isdst = -1 };
        if (sscanf(tset, "%d-%d-%d %d:%d", &x.tm_year, &x.tm_mon, &x.tm_mday, &x.tm_hour, &x.tm_min) == 5) {
            x.tm_year -= 1900;
            x.tm_mon--;
            newtime = mktime(&x);
            admin_do("The clock is the same for everybody who uses this computer.", time_do);
        } else say("Write it like this: 2026-12-24 18:30", true);
    }
    cut_right(&c, 8);
    if (!*tset)
        snprintf(tset, sizeof(tset), "%04d-%02d-%02d %02d:%02d", m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour,
            m.tm_min);
    textbox(U, c, tset, sizeof(tset), "2026-12-24 18:30", E_CENTER);
    sw(&g, "clock", "24 hours", "Off: 1 to 12 with am and pm", &P.clock24);
    sw(&g, "clock", "Show seconds", "In the panel", &P.clock_sec);
    dd(&g, "calendar", "Date format", NULL, "Thu 24 Dec|Thu 12/24|2026-12-24", &P.date_fmt, 150);
    section("Time zone");
    char now[96];
    snprintf(now, sizeof(now), "%s", first_line("/etc/timezone"));
    const char *city = NULL;
    for (int i = 0; i < nzones; i++)
        if (!strcmp(zones[i].tz, now) && !city) city = zones[i].city;
    r = take(330);
    card(U, r);
    int k = zone_list(U, inset(r, 12), &zsc, zq, sizeof(zq), city);
    if (k >= 0) {
        snprintf(ztz, sizeof(ztz), "%s", zones[k].tz);
        admin_do("The time zone is the same for everybody who uses this computer.", zone_do);
    }
}

static struct {
    char name[32], full[64];
    int uid;
    bool admin;
} us[32];

static int nus;
static char nu[4][128], pw1[128], pw2[128], pw3[128], del[32];
static int nu_admin, dlg;
static char dlg_err[160];

static void users_read(void) {
    nus = 0;
    struct passwd *p;
    setpwent();
    while ((p = getpwent()) && nus < 32)
        if (p->pw_uid >= 1000 && p->pw_uid < 60000) {
            snprintf(us[nus].name, 32, "%s", p->pw_name);
            snprintf(us[nus].full, 64, "%s", *p->pw_gecos ? p->pw_gecos : p->pw_name);
            us[nus++].uid = p->pw_uid;
        }
    endpwent();
    char *g = read_file("/etc/group", NULL), *s;
    for (char *l = g ? strtok_r(g, "\n", &s) : NULL; l; l = strtok_r(NULL, "\n", &s))
        if (!strncmp(l, "admin:", 6))
            for (int i = 0; i < nus; i++) {
                char b[1100], k[40];
                char *m = strrchr(l, ':');
                snprintf(b, sizeof(b), ",%s,", m + 1);
                snprintf(k, sizeof(k), ",%s,", us[i].name);
                us[i].admin = strstr(b, k);
            }
    free(g);
}

static void user_add(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "adduser", nu[0], nu[1], nu[2], nu_admin ? "1" : "0", NULL);
    explicit_bzero(nu[2], 128);
    say(r ? (*e ? e : "The account could not be created.") : "The account is ready.", r);
}

static void user_del(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "deluser", del, NULL);
    say(r ? (*e ? e : "The account could not be removed.") : "The account is removed. Its files stay in /home.", r);
}

static int auto_want;

static void auto_do(void) {
    char e[256];
    if (vsys(e, sizeof(e), "autologin", auto_want ? "1" : "0", NULL)) say(*e ? e : "This could not be changed.", true);
}

static void p_users(void) {
    title("Users", "Everybody can have an own desktop, own files and own settings.");
    users_read();
    struct rect g = group(MAX(nus, 1), 60);
    for (int i = 0; i < nus; i++) {
        struct rect q = R(g.x, g.y, g.w, 60), c = row(&g, 60, NULL, sfmt("               %s", us[i].full), NULL, 210);
        disc(U->c, q.x + 20, q.y + 30, 20, hsv((us[i].name[0] * 37 % 100) / 100.0f, 0.45f, 0.75f));
        char l[8] = "";
        u32 cp;
        int k = utf8_get(us[i].full, &cp);
        memcpy(l, us[i].full, k);
        text_in(U->c, R(q.x, q.y + 10, 40, 40), A_CENTER, F_BOLD, 17, l, RGB(0xFFFFFF));
        text_in(U->c, c, A_LEFT, F_REG, T.fs - 1, us[i].admin ? "Administrator" : "Standard", T.dim);
        if (us[i].uid != (int)getuid() && icon_button(U, cut_right(&c, 34), "trash", "Remove this account", 0)) {
            snprintf(del, sizeof(del), "%s", us[i].name);
            dlg = 3;
        }
    }
    g = group(4, RH);
    if (act(&g, "user", "Your name", us[0].uid ? "Shown on the login screen" : NULL, "Change…", 0)) {
        dlg = 4;
        *dlg_err = 0;
        struct passwd *p = getpwuid(getuid());
        snprintf(nu[3], 128, "%s", p ? p->pw_gecos : "");
    }
    if (act(&g, "key", "Your password", "Needed to log in and to unlock the screen", "Change…", 0)) {
        dlg = 2;
        *pw1 = *pw2 = *pw3 = *dlg_err = 0;
    }
    if (act(&g, "users", "Add a person", "With an own desktop and own files", "Add…", 0)) {
        dlg = 1;
        memset(nu, 0, sizeof(nu));
        nu_admin = 0;
        *dlg_err = 0;
    }
    struct passwd *me = getpwuid(getuid());
    int al = me && !strcmp(first_line("/etc/autologin"), me->pw_name);
    if (is_live()) al = 1;
    if (toggle(U,
            row(&g, RH, "user", "Log in automatically", "Everybody who starts this computer gets to your files", 50),
            &al)) {
        auto_want = al;
        if (is_live()) say("Install VectraOS first.", true);
        else admin_do("This changes how the computer starts.", auto_do);
    }
}

static void users_dialogs(struct ui *u) {
    if (dlg == 1) {
        struct rect r = modal(u, 440, 330, "Add a person");
        textbox(u, cut_top(&r, 34), nu[1], 64, "Full name, for example Asha Rao", E_FOCUS);
        cut_top(&r, 10);
        textbox(u, cut_top(&r, 34), nu[0], 32, "Login name: small letters and digits", 0);
        cut_top(&r, 10);
        textbox(u, cut_top(&r, 34), nu[2], 128, "Password", E_PASSWORD);
        cut_top(&r, 10);
        checkbox(u, cut_top(&r, 28), "May change the system (administrator)", &nu_admin);
        text_in(u->c, cut_top(&r, 24), 0, F_REG, T.fs - 1, dlg_err, T.bad);
        struct rect b = cut_bottom(&r, 34);
        if (button(u, cut_right(&b, 100), "Add", B_PRIMARY)) {
            if (!*nu[0]) snprintf(dlg_err, sizeof(dlg_err), "A login name is missing.");
            else if (strlen(nu[2]) < 4)
                snprintf(dlg_err, sizeof(dlg_err), "Use at least 4 characters for the password.");
            else {
                dlg = 0;
                admin_do("Only administrators can add accounts.", user_add);
            }
            u->again = true;
        }
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) dlg = 0;
        modal_end(u);
    } else if (dlg == 2) {
        struct rect r = modal(u, 420, 286, "Change your password");
        textbox(u, cut_top(&r, 34), pw1, 128, "Current password", E_PASSWORD | E_FOCUS);
        cut_top(&r, 10);
        textbox(u, cut_top(&r, 34), pw2, 128, "New password", E_PASSWORD);
        cut_top(&r, 10);
        textbox(u, cut_top(&r, 34), pw3, 128, "New password again", E_PASSWORD);
        text_in(u->c, cut_top(&r, 28), 0, F_REG, T.fs - 1, dlg_err, T.bad);
        struct rect b = cut_bottom(&r, 34);
        if (button(u, cut_right(&b, 100), "Change", B_PRIMARY)) {
            u->again = true;
            if (strcmp(pw2, pw3)) snprintf(dlg_err, sizeof(dlg_err), "The new passwords are different.");
            else if (strlen(pw2) < 4) snprintf(dlg_err, sizeof(dlg_err), "Use at least 4 characters.");
            else if (vsys(dlg_err, sizeof(dlg_err), "password", pw1, pw2, NULL)) {
                if (!*dlg_err) snprintf(dlg_err, sizeof(dlg_err), "The current password is not right.");
            } else {
                dlg = 0;
                say("Your password is changed.", false);
            }
            if (!dlg) {
                explicit_bzero(pw1, 128);
                explicit_bzero(pw2, 128);
                explicit_bzero(pw3, 128);
            }
        }
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) dlg = 0;
        modal_end(u);
    } else if (dlg == 3) {
        int k = confirm(u, "Remove this account?",
            sfmt("“%s” can no longer log in. The files in the home folder are kept.", del), "Remove", "Keep", B_DANGER);
        if (k) dlg = 0;
        if (k == 1) admin_do("Only administrators can remove accounts.", user_del);
    } else if (dlg == 4) {
        int k = ask_text(u, "Your name", "Full name", nu[3], 60, "Save");
        if (k) dlg = 0;
        if (k == 1) {
            char e[256];
            int r = vsys(e, sizeof(e), "fullname", nu[3], NULL);
            say(r ? "This name cannot be used." : "Your name is changed.", r);
        }
    }
}

// ---- security, storage, languages, about --------------------------------------------------------
static struct vx_firewall fw;
static char ports[160];
static bool fw_read;
static int fw_on;

static void fw_do(void) {
    char e[256], a[8][8];
    char b[160], *s;
    snprintf(b, sizeof(b), "%s", ports);
    char *w[32] = { 0 };
    int n = 0;
    for (char *t = strtok_r(b, ", ", &s); t && n < 31; t = strtok_r(NULL, ", ", &s))
        if (atoi(t) > 0 && atoi(t) < 65536) w[n++] = t;
    (void)a;
    int r = vsys(e, sizeof(e), "firewall", fw_on ? "1" : "0", w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8],
        w[9], w[10], w[11], NULL);
    fw_read = false;
    say(r ? (*e ? e : "The firewall could not be changed.") : "Firewall settings saved.", r);
}

static char cdev[64];

static void crypt_do(void) {
    char e[256];
    int r = vsys(e, sizeof(e), "cryptchange", cdev, pw1, pw2, NULL);
    if (!r) {
        char q[256];
        vsys(q, sizeof(q), "bootconf", "keymap", P.keymap, NULL);
    } /* the unlock screen must use the keys the passphrase was typed with */
    explicit_bzero(pw1, 128);
    explicit_bzero(pw2, 128);
    explicit_bzero(pw3, 128);
    say(r ? (*e ? e : "The passphrase could not be changed.") : "The disk has a new passphrase.", r);
}

static void p_security(void) {
    title("Security and privacy", NULL);
    struct vx_blkinfo *b = calloc(64, sizeof(*b));
    int n = vx_blklist(b, 64);
    *cdev = 0;
    char *cmd = read_file("/proc/cmdline", NULL), *cr = cmd ? strstr(cmd, "crypt=") : NULL;
    for (int i = 0; i < n; i++)
        if (!strcmp(b[i].fstype, "veccrypt")) {
            char id[40];
            vx_guid_str(b[i].part_guid, id);
            if (!*cdev || (cr && strstr(cr, id))) snprintf(cdev, sizeof(cdev), "/dev/%s", b[i].name);
        }
    bool enc = cr != NULL;
    free(cmd);
    free(b);
    struct rect g = group(1 + enc, RH);
    row(&g, RH, enc ? "lock" : "unlock",
        enc ? "This disk is encrypted"
            : is_live() ? "Live session: nothing is stored"
                        : "This disk is not encrypted",
        enc ? "AES-256-XTS, passphrase protected by Argon2id"
            : is_live() ? "Everything is gone when the computer is turned off"
                        : "Encryption can be chosen when VectraOS is installed",
        0);
    if (enc && act(&g, "key", "Passphrase of the disk", "Asked every time the computer starts", "Change…", 0)) {
        dlg = 5;
        *pw1 = *pw2 = *pw3 = *dlg_err = 0;
    }
    if (!fw_read) {
        fw_read = true;
        if (vx_netcfg(VX_NET_FW_GET, &fw, 0) < 0) memset(&fw, 0, sizeof(fw));
        *ports = 0;
        for (u32 i = 0; i < fw.nports && i < 32; i++)
            snprintf(ports + strlen(ports), sizeof(ports) - strlen(ports), "%s%u", i ? ", " : "", fw.ports[i]);
    }
    section("Firewall");
    g = group(2, RH);
    int on = fw.enabled;
    if (toggle(U,
            row(&g, RH, "shield", "Block connections from outside",
                sfmt("%llu packets blocked since the start", (unsigned long long)fw.dropped), 50),
            &on)) {
        fw_on = on;
        admin_do("The firewall protects everybody who uses this computer.", fw_do);
    }
    struct rect c = row(&g, RH, "server", "Open ports", "Other devices may connect to these numbers", 280);
    if (button(U, cut_right(&c, 70), "Save", 0)) {
        fw_on = fw.enabled;
        admin_do("The firewall protects everybody who uses this computer.", fw_do);
    }
    cut_right(&c, 8);
    textbox(U, c, ports, sizeof(ports), "none, or 22, 8080", 0);
    section("Privacy");
    g = group(2, RH);
    sw(&g, "g-veil", "Block trackers in Veil", "Known advertising and tracking servers are never contacted",
        &P.tracker_block);
    row(&g, RH, "eye-off", "No telemetry", "VectraOS sends nothing to anybody. There is no account and no cloud", 0);
    section("Built into the system");
    static const char *const F[][2] = {
        { "Memory protection",
            "Data is never executable, program code is never writable, and programs sit at random addresses" },
        { "Processor features", "" },
        { "Sandboxes", "Programs can give up rights they do not need; the browser cannot read your files" },
        { "Separate rights", "Only one small service may change the system, and it asks for your password" },
        { "Passwords", "Stored as Argon2id, which is slow and expensive to guess" }
    };
    g = group(LEN(F), RH);
    static char cpu[120];
    if (!*cpu) {
        char *t = read_file("/proc/cpuinfo", NULL);
        snprintf(cpu, sizeof(cpu), "%s%s%s%s", t && strstr(t, " smep") ? "SMEP " : "",
            t && strstr(t, " smap") ? "SMAP " : "", t && strstr(t, " umip") ? "UMIP " : "",
            t && strstr(t, " nx") ? "NX" : "");
        if (!*cpu) strcpy(cpu, "NX");
        free(t);
    }
    for (int i = 0; i < LEN(F); i++)
        row(&g, RH, "check-circle", F[i][0], i == 1 ? sfmt("In use on this processor: %s", cpu) : F[i][1], 0);
}

static struct task sizes;
static u64 dirs_[8];
static bool sized;

static u64 tree(const char *p, int d) {
    struct stat s;
    if (lstat(p, &s) || d > 40) return 0;
    if (!S_ISDIR(s.st_mode)) return s.st_blocks * 512ull;
    u64 n = 0;
    DIR *q = opendir(p);
    struct dirent *e;
    while (q && (e = readdir(q))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[PATH_MAX];
        if (snprintf(a, sizeof(a), "%s/%s", p, e->d_name) < (int)sizeof(a)) n += tree(a, d + 1);
    }
    if (q) closedir(q);
    return n;
}

static const char *const DN[] = { "Documents", "Pictures", "Music", "Videos", "Downloads", "Desktop",
    ".local/share/Trash", ".cache" };

static void size_work(struct task *t) {
    for (int i = 0; i < 8 && !t->stop; i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/%s", home_dir(), DN[i]);
        dirs_[i] = tree(p, 0);
        task_wake(t);
    }
}

static void p_storage(void) {
    title("Storage", NULL);
    struct vx_blkinfo *b = calloc(64, sizeof(*b));
    int n = MAX(0, vx_blklist(b, 64)), rows = 0;
    for (int pass = 0; pass < 2; pass++) {
        struct rect g = { 0 };
        if (pass) g = group(rows + 1, 66);
        for (int i = -1; i < n; i++) {
            const char *mp = i < 0 ? "/" : b[i].mountpoint;
            if (i >= 0 && (!*mp || !strcmp(mp, "/") || !strcmp(mp, "/system") || !strncmp(mp, "/packs", 6))) continue;
            struct statvfs v;
            if (statvfs(mp, &v)) continue;
            if (!pass) {
                rows += i >= 0;
                continue;
            }
            u64 all = (u64)v.f_blocks * v.f_frsize, fr = (u64)v.f_bavail * v.f_frsize;
            struct rect r = cut_top(&g, 66);
            icon(U->c,
                i < 0                ? is_live() ? "memory" : "disk"
                    : b[i].removable ? "usb"
                                     : "disk",
                R(r.x, r.y + 20, 24, 24), T.accent);
            r.x += 40;
            r.w -= 40;
            text_in(U->c, R(r.x, r.y + 8, r.w * 0.6f, 20), A_LEFT, F_MED, T.fs,
                i < 0             ? is_live() ? "Memory (live session)" : "VectraOS"
                    : *b[i].label ? b[i].label
                                  : b[i].name,
                T.text);
            text_in(U->c, R(r.x, r.y + 8, r.w, 20), A_RIGHT, F_REG, T.fs - 1,
                sfmt("%s free of %s", size_str(fr), size_str(all)), T.dim);
            float k = all ? 1 - (float)fr / all : 0;
            round_fill(U->c, R(r.x, r.y + 38, r.w, 8), 4, T.press);
            round_fill(U->c, R(r.x, r.y + 38, MAX(8, r.w * k), 8), 4, k > 0.92f ? T.bad : T.accent);
        }
    }
    free(b);
    struct rect g = group(1, RH);
    if (act(&g, "disk", "Disks", "Partitions, formatting, encryption", "Open", 0)) launch("disks");
    section("Your files");
    if (!sized && !headless) {
        sized = true;
        task_start(&sizes, size_work, NULL, NULL);
    }
    g = group(8, 46);
    static const char *const IC[] = { "file-text", "image", "music", "video", "download", "display", "trash",
        "history" };
    for (int i = 0; i < 8; i++) {
        bool can = i >= 6 && dirs_[i] > 8192;
        struct rect c = row(&g, 46, IC[i], i == 6 ? "Trash" : i == 7 ? "Temporary data of apps" : DN[i], NULL, 200);
        if (can && button(U, cut_right(&c, 86), "Empty", 0)) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", home_dir(), DN[i]);
            dlg = 6;
            snprintf(del, sizeof(del), "%d", i);
        } else if (i >= 6) cut_right(&c, can ? 8 : 32);
        else if (i < 6 && icon_button(U, cut_right(&c, 32), "folder-open", "Show", 0))
            launch(sfmt("files %s", shell_quote(sfmt("%s/%s", home_dir(), DN[i]))));
        text_in(U->c, c, A_RIGHT, F_REG, T.fs, size_str(dirs_[i]), T.dim);
    }
}

static void p_languages(void) {
    title("Programming languages",
        "Important languages come in two sizes: the complete tools, and light (micro) versions that need almost no memory.");
    struct vx_sysstat s;
    if (vx_sysstat(&s)) memset(&s, 0, sizeof(s));
    bool low = s.mem_total && s.mem_total < 4200ull << 20;
    int m = !strcmp(P.micro, "micro") ? 1 : !strcmp(P.micro, "full") ? 2 : 0;
    struct rect g = group(1, RH);
    if (dd(&g, "code", "Forge runs programs with",
            low ? "This computer has 4 GB of memory or less: light is the automatic choice"
                : "This computer has more than 4 GB of memory: full is the automatic choice",
            "Automatic|Light versions|Full versions", &m, 180))
        PUT(micro, m == 1 ? "micro" : m == 2 ? "full" : "auto");
    if (low)
        info("memory",
            "Full languages may be used here too. Large builds can run out of memory; the terminal and Forge tell you before they start one.");
    g = group(2, RH);
    if (act(&g, "package", "What is installed", "All languages with their versions", "Open", 0)) launch("languages");
    if (act(&g, "g-forge", "Write a program", "Forge, the code editor", "Open", 0)) launch("editor");
}

static void p_terminal(void) {
    title("Terminal", NULL);
    struct rect g = group(1, RH);
    sw(&g, "layers", "Transparent background", "New windows only", &P.term_glass);
    section("Colours");
    int rows;
    float h = 128;
    for (int i = 0; i < nterm_schemes; i++) {
        const struct scheme *s = &term_schemes[i];
        struct rect c = cell(i, nterm_schemes, 200, h, &rows);
        if (pick(c, s, !strcmp(P.term_theme, s->name), s->name)) PUT(term_theme, s->name);
        struct rect p = R(c.x + 6, c.y + 6, c.w - 12, h - 40);
        round_fill(U->c, p, 7, RGB(s->bg));
        float x = p.x + 10;
        x += text(U->c, F_MONOBOLD, 11, x, p.y + 8, "you@vectra", RGB(s->c[2]));
        x += text(U->c, F_MONO, 11, x, p.y + 8, " ~ ❯ ", RGB(s->c[4]));
        text(U->c, F_MONO, 11, x, p.y + 8, "ls", RGB(s->fg));
        text(U->c, F_MONO, 11, p.x + 10, p.y + 26, "main.c", RGB(s->fg));
        text(U->c, F_MONOBOLD, 11, p.x + 62, p.y + 26, "src", RGB(s->c[12]));
        for (int k = 0; k < 8; k++) round_fill(U->c, R(p.x + 10 + k * 17, p.y + p.h - 24, 13, 13), 3, RGB(s->c[k]));
    }
    gap(rows * (h + 12));
}

static void p_apps(void) {
    title("Apps and notifications", NULL);
    struct rect g = group(2, RH);
    sw(&g, "bell-off", "Do not disturb", "Messages are collected without sound and without pop-ups", &P.dnd);
    sw(&g, "smile", "Welcome window", "Shown after logging in", &P.welcome);
    section("Started after logging in");
    char *t = read_file(config_path("autostart"), NULL), *s, l[16][256];
    int n = 0;
    for (char *p = t ? strtok_r(t, "\n", &s) : NULL; p && n < 16; p = strtok_r(NULL, "\n", &s))
        if (*p && *p != '#') snprintf(l[n++], 256, "%s", p);
    free(t);
    int rm = -1;
    g = group(MAX(n, 1), 46);
    if (!n) row(&g, 46, NULL, "Nothing is started automatically", NULL, 0);
    for (int i = 0; i < n; i++) {
        char id[64];
        snprintf(id, sizeof(id), "%.*s", (int)strcspn(l[i], " "), l[i]);
        const struct app *a = app_find(id);
        struct rect c = row(&g, 46, "play", a ? a->name : l[i], NULL, 40);
        if (icon_button(U, c, "close", "Remove", 0)) rm = i;
    }
    char it[1200] = "Add an app…";
    for (int i = 0; i < napps; i++) {
        strncat(it, "|", sizeof(it) - strlen(it) - 1);
        strncat(it, apps[i].name, sizeof(it) - strlen(it) - 1);
    }
    int sel = 0;
    if (n < 16 && dropdown(U, take(34), it, &sel) && sel > 0) snprintf(l[n++], 256, "%s", apps[sel - 1].id);
    else if (rm < 0) return;
    char o[4200] = "";
    for (int i = 0; i < n; i++)
        if (i != rm) {
            strcat(o, l[i]);
            strcat(o, "\n");
        }
    write_file(config_path("autostart"), o, strlen(o));
    U->again = true;
}

static bool reset_ask;

static void p_about(void) {
    struct rect r = take(150);
    logo(U->c, R(r.x + 4, r.y + 8, 110, 110), T.accent, mix(T.accent, RGB(0x22D3EE), 0.7f));
    text_in(U->c, R(r.x + 134, r.y + 14, r.w - 134, 44), A_LEFT, F_BOLD, 34, "VectraOS", T.text);
    struct utsname un;
    uname(&un);
    text_in(U->c, R(r.x + 135, r.y + 60, r.w - 134, 22), A_LEFT, F_REG, T.fs + 1,
        "Version " VECTRA_VERSION ". Kernel, file system, desktop and apps are made from scratch", T.dim);
    text_in(U->c, R(r.x + 135, r.y + 84, r.w - 134, 22), A_LEFT, F_REG, T.fs,
        "Free software under the GNU General Public License, version 3 or later", T.dim);
    static char cpu[160], gpu[160], disk[160], mem[80];
    static int cores;
    if (!*cpu) {
        char *t = read_file("/proc/cpuinfo", NULL), *p = t ? strstr(t, "model name") : NULL;
        p = p ? strchr(p, ':') : NULL;
        snprintf(cpu, sizeof(cpu), "%.*s", p ? (int)strcspn(p + 2, "\n") : 7, p ? p + 2 : "Unknown");
        free(t);
        struct vx_sysstat s;
        if (!vx_sysstat(&s)) {
            cores = s.ncpu;
            snprintf(mem, sizeof(mem), "%s", size_str(s.mem_total));
        }
        t = read_file("/proc/pci", NULL);
        snprintf(gpu, sizeof(gpu), "Display adapter of the firmware");
        char *sv;
        for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
            unsigned v, d, c;
            if (sscanf(l, "%*s %x:%x %x", &v, &d, &c) == 3 && (c >> 8 == 3 || c >> 16 == 3)) {
                const char *m = v == 0x8086 ? "Intel graphics"
                    : v == 0x10DE           ? "NVIDIA graphics"
                    : v == 0x1002           ? "AMD graphics"
                    : v == 0x1234           ? "QEMU display"
                    : v == 0x15AD           ? "VMware display"
                    : v == 0x80EE           ? "VirtualBox display"
                    : v == 0x1AF4           ? "Virtio display"
                                            : "Graphics";
                snprintf(gpu, sizeof(gpu), "%s (%04x:%04x)", m, v, d);
            }
        }
        free(t);
        struct vx_blkinfo *b = calloc(64, sizeof(*b));
        int n = vx_blklist(b, 64);
        *disk = 0;
        for (int i = 0; i < n; i++)
            if (!b[i].is_part && !*b[i].parent && !b[i].readonly && b[i].sectors && strncmp(b[i].name, "loop", 4))
                snprintf(disk + strlen(disk), sizeof(disk) - strlen(disk), "%s%s, %s", *disk ? "; " : "",
                    *b[i].model ? b[i].model : b[i].name, size_str((double)b[i].sectors * MAX(b[i].sector_size, 512u)));
        free(b);
        if (!*disk) strcpy(disk, "None");
    }
    struct {
        const char *i, *n, *v;
    } L[] = { { "tag", "Name", first_line("/etc/hostname") },
        { "cpu", "Processor", cores > 1 ? sfmt("%s, %d cores", cpu, cores) : cpu }, { "memory", "Memory", mem },
        { "display", "Graphics", gpu }, { "disk", "Disks", disk },
        { "layers", "Kernel", sfmt("%s %s", un.sysname, un.release) }, { "clock", "Running for", "" } };
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    long up = ts.tv_sec;
    L[6].v = up >= 86400 ? sfmt("%ld days %ld hours", up / 86400, up / 3600 % 24)
        : up >= 3600     ? sfmt("%ld hours %ld minutes", up / 3600, up / 60 % 60)
                         : sfmt("%ld minutes", up / 60);
    struct rect g = group(LEN(L), 44);
    for (int i = 0; i < LEN(L); i++) {
        struct rect c = row(&g, 44, L[i].i, L[i].n, NULL, g.w - 180);
        text_in(U->c, c, A_RIGHT, F_REG, T.fs, L[i].v, T.dim);
    }
    g = group(3, RH);
    if (act(&g, "copy", "Copy these details", "Useful when you ask somebody for help", "Copy", 0)) {
        char b[1400] = "VectraOS " VECTRA_VERSION "\n";
        for (int i = 0; i < LEN(L); i++) snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s: %s\n", L[i].n, L[i].v);
        clipboard_set(b, -1);
        say("Copied.", false);
    }
    if (act(&g, "help", "Help", "How to use VectraOS", "Open", 0)) launch("help");
    if (act(&g, "undo", "Start over", "Sets the look of the desktop back to how it was at first", "Reset…", 0))
        reset_ask = true;
}

// ---- window -------------------------------------------------------------------------------------
static const struct {
    const char *id, *name, *icon;
    void (*fn)(void);
    const char *words;
    int part;
} PAGES[] = {
    { "wallpaper", "Wallpaper", "wallpaper", p_wallpaper, "background picture image photo", 0 },
    { "themes", "Themes", "palette", p_themes, "look global dark light", 0 },
    { "look", "Colours and style", "brush", p_look,
        "accent dark light mode application style font size corners transparency animation window buttons decoration",
        0 },
    { "icons", "Icons and pointer", "cursor", p_icons, "cursor mouse size icon theme", 0 },
    { "panel", "Panel and dock", "panel", p_panel, "taskbar island workspaces pinned apps", 0 },
    { "widgets", "Widgets", "grid", p_widgets, "clock calendar system note", 0 },
    { "sound", "Sound", "volume", p_sound, "volume microphone audio speaker sounds theme", 0 },
    { "splash", "Splash and login", "sparkle", p_splash, "boot start login lock screen", 0 },
    { "terminal", "Terminal", "terminal", p_terminal, "colours scheme", 0 },
    { "display", "Display", "display", p_display, "resolution scale night light screen", 1 },
    { "network", "Network", "ethernet", p_network, "wifi internet ip dns bluetooth cable", 1 },
    { "input", "Keyboard and mouse", "keyboard", p_input, "layout language shortcuts touchpad repeat", 1 },
    { "time", "Date and time", "clock", p_time, "timezone clock format", 1 },
    { "apps", "Apps", "bell", p_apps, "autostart notifications do not disturb startup", 1 },
    { "users", "Users", "users", p_users, "account password login add", 1 },
    { "security", "Security and privacy", "shield", p_security, "firewall encryption password tracker", 1 },
    { "storage", "Storage", "disk", p_storage, "disk space trash cache", 1 },
    { "languages", "Languages", "code", p_languages, "python java rust c programming micro", 1 },
    { "about", "About", "info", p_about, "version hardware computer", 1 },
};

static bool reveal;  // the list on the left has to show the page that was opened

static void go(int i) {
    cur = i;
    reveal = true;
    sc = (struct scroll){ 0 };
    dlg = 0;
    netsel = -1;
    fw_read = net_note = sized = false;
    *hostn = 0;
    nmodes = -1;
    *tset = 0;
}

static void frame(struct ui *u, void *d) {
    (void)d;
    U = u;
    if (*goal) {
        for (int i = 0; i < LEN(PAGES); i++)
            if (!strcmp(PAGES[i].id, goal)) go(i);
        *goal = 0;
    }
    struct rect r = header(u, "Settings", NULL), side = cut_left(&r, u->w < 760 ? 190 : 226);
    fill(u->c, r, T.bg);
    fill(u->c, side, T.side);
    side = inset(side, 10);
    if (textbox(u, cut_top(&side, 32), query, sizeof(query), "Search", 0) == 1) u->again = true;
    cut_top(&side, 8);
    static struct scroll ss;
    struct rect l = scroll_begin(u, side, &ss);
    float y = l.y;
    int part = -1, first = -1;
    for (int i = 0; i < LEN(PAGES); i++) {
        if (*query && !strcasestr(PAGES[i].name, query) && !strcasestr(PAGES[i].words, query)) continue;
        if (first < 0) first = i;
        if (PAGES[i].part != part && !*query) {
            part = PAGES[i].part;
            text_in(u->c, R(l.x + 8, y, l.w, 24), A_LEFT, F_BOLD, T.fs - 2, part ? "COMPUTER" : "DESKTOP", T.faint);
            y += 24;
        }
        struct rect w = R(l.x, y, l.w - 8, 32);
        y += 34;
        bool on = cur == i;
        if (on && reveal) {
            float at = w.y - l.y;
            if (at < ss.to) ss.to = MAX(at - 30, 0);
            else if (at + 34 > ss.to + side.h) ss.to = at + 50 - side.h;
            reveal = false;
            u->again = true;
        }
        if (list_row(u, w, &PAGES[i], on) & H_PRESS && !on) {
            go(i);
            u->again = true;
        }
        icon(u->c, icon_exists(PAGES[i].icon) ? PAGES[i].icon : "square", R(w.x + 9, w.y + 7, 18, 18),
            on ? T.accent : T.dim);
        text_in(u->c, R(w.x + 36, w.y, w.w - 40, 32), A_LEFT, on ? F_MED : F_REG, T.fs, PAGES[i].name, T.text);
    }
    if (first < 0) caption(u, R(l.x, y, l.w, 30), "Nothing found", A_CENTER);
    scroll_end(u, side, &ss, y - l.y);
    if (*query && first >= 0 && ui_accept(u)) {
        go(first);
        *query = 0;
        u->again = true;
    }
    struct rect c = scroll_begin(u, r, &sc);
    float pad = r.w > 760 ? (r.w - 712) / 2 : 24;
    A = R(c.x + pad, c.y, c.w - 2 * pad, 0);
    Y = c.y + 22;
    PAGES[cur].fn();
    scroll_end(u, r, &sc, Y - c.y + 20);
    if (tried_t) {
        double left = 15 - (u->t - tried_t);
        ui_wake(u, 0.5);
        int k = confirm(u, "Is this picture all right?",
            sfmt("The old resolution comes back in %d seconds.", (int)MAX(0, left + 0.9)), "Keep it", "Go back", 0);
        if (k == 1) tried_t = 0;
        else if (k == 2 || left <= 0) {
            tried_t = 0;
            PUT(mode, old_mode);
            nmodes = -1;
        }
    }
    if (reset_ask) {
        int k = confirm(u, "Reset the look of the desktop?",
            "Theme, wallpaper, colours, panel, widgets, pointer and sounds go back to how they were at first. Your files stay as they are.",
            "Reset", "Keep", B_DANGER);
        if (k) reset_ask = false;
        if (k == 1) {
            char km[16], kms[64];
            snprintf(km, 16, "%s", P.keymap);
            snprintf(kms, 64, "%s", P.keymaps);
            static const struct prefs D0 = {
#define S(n, z, dv) .n = dv,
#define I(n, dv)    .n = dv,
#define F(n, dv)    .n = dv,
                PREFS(S, I, F)
#undef S
#undef I
#undef F
            };
            P = D0;
            PUT(keymap, km);
            PUT(keymaps, kms);
            P.welcome = 0;
        }
    }
    if (dlg == 5) {
        struct rect q = modal(u, 440, 286, "New passphrase for the disk");
        textbox(u, cut_top(&q, 34), pw1, 128, "Current passphrase", E_PASSWORD | E_FOCUS);
        cut_top(&q, 10);
        textbox(u, cut_top(&q, 34), pw2, 128, "New passphrase", E_PASSWORD);
        cut_top(&q, 10);
        textbox(u, cut_top(&q, 34), pw3, 128, "New passphrase again", E_PASSWORD);
        text_in(u->c, cut_top(&q, 28), 0, F_REG, T.fs - 1, dlg_err, T.bad);
        struct rect b = cut_bottom(&q, 34);
        if (button(u, cut_right(&b, 100), "Change", B_PRIMARY)) {
            u->again = true;
            if (strcmp(pw2, pw3)) snprintf(dlg_err, sizeof(dlg_err), "The new passphrases are different.");
            else if (strlen(pw2) < 8) snprintf(dlg_err, sizeof(dlg_err), "Use at least 8 characters.");
            else {
                dlg = 0;
                admin_do("The passphrase protects the whole disk.", crypt_do);
            }
        }
        cut_right(&b, 10);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) dlg = 0;
        modal_end(u);
    } else if (dlg == 6) {
        int i = atoi(del),
            k = confirm(u, i == 6 ? "Empty the trash?" : "Delete temporary data?",
                i == 6 ? "The files in the trash are deleted for good." : "Apps create it again when they need it.",
                i == 6 ? "Empty" : "Delete", "Keep", B_DANGER);
        if (k) dlg = 0;
        if (k == 1) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", home_dir(), DN[i]);
            remove_tree(p);
            play_sound("trash");
            sized = false;
        }
    } else users_dialogs(u);
    if (filepick(u, &file) && file_fn) {
        file_fn(file.path);
        u->again = true;
    }
    admin_frame(u);
    say_frame(u);
    if (dirty && !u->down) {
        dirty = false;
        prefs_save();
        u->again = true;
    } else if (dirty) theme_update();
}

int app_settings(int c, char **v) {
    if (c > 1) snprintf(goal, sizeof(goal), "%s", v[1]);
    win = win_open("Settings", "settings", 960, 660, 0, frame, NULL);
    return app_run();
}
