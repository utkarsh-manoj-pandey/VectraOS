// SPDX-License-Identifier: GPL-3.0-or-later
// Choosing a part of the screen: a frozen picture of it with a frame that can be drawn, moved and resized. Used by
// Screenshot and the recorder.
#include "pix.h"

// k: pixels per unit
static struct image *scr, *dim;
static struct win *gw;
static int mode, delay_;
static bool delays;
static const char *verb;
static void (*done)(struct box, int, int);
static struct box wins_[64];
static int nwins, over_win = -1;
static float k = 1;
static struct rect sel;
static bool have;
static int grip;
static struct rect grip0;
static float ax, ay;
struct image *grab_screen(void) { return scr; }

static void finish(struct box b, int d) {
    win_close(gw);
    done(b, mode, d);
    image_free(scr);
    image_free(dim);
    scr = dim = NULL;
}

static struct box to_box(struct rect r) {
    return (struct box){ CLAMP((int)lroundf(r.x * k), 0, scr->w), CLAMP((int)lroundf(r.y * k), 0, scr->h),
        CLAMP((int)lroundf((r.x + r.w) * k), 0, scr->w), CLAMP((int)lroundf((r.y + r.h) * k), 0, scr->h) };
}

static void take(void) {
    struct box b = { 0, 0, scr->w, scr->h };
    if (mode == GRAB_AREA) {
        if (!have) return;
        b = to_box(sel);
    } else if (mode == GRAB_WINDOW) {
        if (over_win < 0) return;
        b = wins_[over_win];
        b = (struct box){ MAX(b.x0, 0), MAX(b.y0, 0), MIN(b.x1, scr->w), MIN(b.y1, scr->h) };
    }
    if (b.x1 > b.x0 && b.y1 > b.y0) finish(b, 0);
}

static void loupe(struct ui *u, const char *t) {  // the pixels around the pointer, eight times as large
    int n = 15, z = 8;
    float w = n * z, x = u->mx + 22, y = u->my + 22;
    if (x + w > u->w - 8) x = u->mx - 22 - w;
    if (y + w + 26 > u->h - 8) y = u->my - 48 - w;
    struct rect r = R(x, y, w, w + 24);
    round_fill(u->c, inset(r, -2), 6, 0xF0181A20);
    int cx = u->mx * k, cy = u->my * k;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            int sx = cx + i - n / 2, sy = cy + j - n / 2;
            if (sx >= 0 && sy >= 0 && sx < scr->w && sy < scr->h)
                fill(u->c, R(x + i * z, y + j * z, z, z), 0xFF000000 | scr->px[(size_t)sy * scr->w + sx]);
        }
    round_line(u->c, R(x + n / 2 * z - 1, y + n / 2 * z - 1, z + 2, z + 2), 0, 1.5f, T.accent);
    text_in(u->c, R(x, y + w, w, 24), A_CENTER, F_REG, 11.5f, t, 0xFFFFFFFF);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (!scr) return;
    k = scr->w / u->w;
    struct rect all = R(0, 0, u->w, u->h);
    if (!dim) {
        dim = pix_copy(scr);
        if (dim)
            for (size_t i = 0, n = (size_t)dim->w * dim->h; i < n; i++)
                dim->px[i] = 0xFF000000 | (dim->px[i] >> 1 & 0x7F7F7F);
    }
    blit(u->c, (dim && mode != GRAB_ALL ? dim : scr)->px, scr->w, scr->h, scr->w, 0, 0, 255);
    float bw = delays ? 640 : 520;
    struct rect bar = R((u->w - bw) / 2, u->h - 84, bw, 52);
    bool on_bar = inside(bar, u->mx, u->my) || u->pop.id;
    u64 id = ptr_id(u, &sel);
    int h = ui_hit(u, id, all), g = 0;
    float m = 9;
    if (u->mx >= 0) {
        ax = u->mx;
        ay = u->my;
    }
    if (mode == GRAB_AREA) {
        if (have && inside(inset(sel, -m), u->mx, u->my)) {
            if (u->mx < sel.x + m) g |= 1;
            else if (u->mx > sel.x + sel.w - m) g |= 2;
            if (u->my < sel.y + m) g |= 4;
            else if (u->my > sel.y + sel.h - m) g |= 8;
            if (!g) g = 16;
        }
        if (h & H_PRESS && !on_bar) {
            grip = g ? g : 32;
            grip0 = sel;
            if (!g) {
                sel = R(u->mx, u->my, 0, 0);
                have = false;
            }
        }
        if (h & H_DOWN && grip) {
            float dx = u->mx - u->press_x, dy = u->my - u->press_y;
            if (grip == 32) {
                float x0 = clampf(MIN(u->press_x, u->mx), 0, u->w), y0 = clampf(MIN(u->press_y, u->my), 0, u->h),
                      x1 = clampf(MAX(u->press_x, u->mx), 0, u->w), y1 = clampf(MAX(u->press_y, u->my), 0, u->h);
                sel = R(x0, y0, x1 - x0, y1 - y0);
                have = sel.w > 2 && sel.h > 2;
            } else if (grip == 16) {
                sel.x = clampf(grip0.x + dx, 0, u->w - sel.w);
                sel.y = clampf(grip0.y + dy, 0, u->h - sel.h);
            } else {
                float x0 = grip0.x, y0 = grip0.y, x1 = x0 + grip0.w, y1 = y0 + grip0.h;
                if (grip & 1) x0 = clampf(x0 + dx, 0, x1 - 4);
                if (grip & 2) x1 = clampf(x1 + dx, x0 + 4, u->w);
                if (grip & 4) y0 = clampf(y0 + dy, 0, y1 - 4);
                if (grip & 8) y1 = clampf(y1 + dy, y0 + 4, u->h);
                sel = R(x0, y0, x1 - x0, y1 - y0);
            }
        } else if (!u->down) grip = 0;
        if (have || grip == 32) {
            struct box b = clip_to(u->c, sel);
            blit(u->c, scr->px, scr->w, scr->h, scr->w, 0, 0, 255);
            u->c->clip = b;
            round_line(u->c, inset(sel, -1), 0, 1.5f, 0xFFFFFFFF);
            if (have)
                for (int i = 0; i < 8; i++) {
                    static const float P_[8][2] = { { 0, 0 }, { .5f, 0 }, { 1, 0 }, { 0, .5f }, { 1, .5f }, { 0, 1 },
                        { .5f, 1 }, { 1, 1 } };
                    float x = sel.x + P_[i][0] * sel.w, y = sel.y + P_[i][1] * sel.h;
                    disc(u->c, x, y, 5, T.accent);
                    disc(u->c, x, y, 3.4f, 0xFFFFFFFF);
                }
        }
        if (h & H_DBL && g == 16) {
            take();
            return;
        }
        int q = grip ? grip : g;
        u->cursor = on_bar      ? CUR_ARROW
            : q == 16           ? CUR_MOVE
            : q == 1 || q == 2  ? CUR_EW
            : q == 4 || q == 8  ? CUR_NS
            : q == 5 || q == 10 ? CUR_NWSE
            : q == 6 || q == 9  ? CUR_NESW
                                : CUR_CROSS;
        struct box b = to_box(sel);
        if (!on_bar && u->mx >= 0 && (grip || !g))
            loupe(u,
                have ? sfmt("%d × %d", b.x1 - b.x0, b.y1 - b.y0) : sfmt("%d, %d", (int)(u->mx * k), (int)(u->my * k)));
        else if (have && !grip) {
            struct rect t = R(sel.x, sel.y > 30 ? sel.y - 28 : sel.y + 6, 96, 22);
            round_fill(u->c, t, 6, 0xD0181A20);
            text_in(u->c, t, A_CENTER, F_MED, 11.5f, sfmt("%d × %d", b.x1 - b.x0, b.y1 - b.y0), 0xFFFFFFFF);
        }
        if (!have && !grip) {
            struct rect t = center(R(0, u->h * 0.4f, u->w, 40), 380, 36);
            round_fill(u->c, t, 18, 0xC0181A20);
            text_in(u->c, t, A_CENTER, F_MED, 13, "Drag a frame around the part you want", 0xFFFFFFFF);
        }
    } else if (mode == GRAB_WINDOW) {
        over_win = -1;
        for (int i = 0; i < nwins && over_win < 0; i++)
            if (ax * k >= wins_[i].x0 && ax * k < wins_[i].x1 && ay * k >= wins_[i].y0 && ay * k < wins_[i].y1)
                over_win = i;
        if (over_win >= 0) {
            struct box w = wins_[over_win];
            struct rect r = R(w.x0 / k, w.y0 / k, (w.x1 - w.x0) / k, (w.y1 - w.y0) / k);
            struct box b = clip_to(u->c, r);
            blit(u->c, scr->px, scr->w, scr->h, scr->w, 0, 0, 255);
            u->c->clip = b;
            round_line(u->c, inset(r, -2), 12, 3, T.accent);
        }
        if (h & H_CLICK && !on_bar) {
            take();
            return;
        }
        if (!nwins) {
            struct rect t = center(R(0, u->h * 0.4f, u->w, 40), 260, 36);
            round_fill(u->c, t, 18, 0xC0181A20);
            text_in(u->c, t, A_CENTER, F_MED, 13, "No windows are open here", 0xFFFFFFFF);
        }
    } else {
        round_line(u->c, inset(all, 2), 0, 4, T.accent);
        if (h & H_CLICK && !on_bar) {
            take();
            return;
        }
    }
    shadow(u->c, bar, 16, 24, 8, 0x80000000);
    round_fill(u->c, bar, 16, T.side);
    round_line(u->c, bar, 16, 1, T.line);
    struct rect b = inset2(bar, 10, 9);
    if (ui_hit(u, ptr_id(u, &bar), bar)) {}
    if (icon_button(u, cut_left(&b, 34), "close", "Cancel (Esc)", 0)) {
        finish((struct box){ 0 }, 0);
        return;
    }
    cut_left(&b, 8);
    segmented(u, cut_left(&b, 280), "select:Area|window:Window|display:Screen", &mode);
    cut_left(&b, 10);
    if (delays) {
        static int d;
        static const int S[] = { 0, 3, 5, 10 };
        if (dropdown(u, cut_left(&b, 116), "No delay|3 seconds|5 seconds|10 seconds", &d)) delay_ = S[d];
        cut_left(&b, 10);
    }
    bool ready = delay_ || mode == GRAB_ALL || (mode == GRAB_AREA ? have : over_win >= 0);
    if (mode != GRAB_WINDOW || delay_) {
        if (button(u, b, delay_ ? sfmt("Look again in %d s", delay_) : verb, B_PRIMARY | (ready ? 0 : B_OFF))) {
            if (delay_) finish((struct box){ 0 }, delay_);
            else take();
            return;
        }
    } else caption(u, b, "Click on a window", A_CENTER);
    if (ui_key(u, 0, KEY_ESC)) {
        finish((struct box){ 0 }, 0);
        return;
    }
    if (ui_key(u, 0, KEY_ENTER) || ui_key(u, 0, ' ')) {
        take();
        return;
    }
    int c = ui_key(u, 0, '1') || ui_key(u, 0, 'A') ? 0
        : ui_key(u, 0, '2') || ui_key(u, 0, 'W')   ? 1
        : ui_key(u, 0, '3') || ui_key(u, 0, 'S')   ? 2
                                                   : -1;
    if (c >= 0) {
        mode = c;
        u->again = true;
    }
    if (have && mode == GRAB_AREA) {
        float s = 1 / k;
        bool big = u->mods & M_SHIFT;
        int dx = ui_key(u, big ? M_SHIFT : 0, KEY_RIGHT) - ui_key(u, big ? M_SHIFT : 0, KEY_LEFT),
            dy = ui_key(u, big ? M_SHIFT : 0, KEY_DOWN) - ui_key(u, big ? M_SHIFT : 0, KEY_UP);
        if (dx || dy) {
            if (big) {
                sel.w = clampf(sel.w + dx * s, 4, u->w - sel.x);
                sel.h = clampf(sel.h + dy * s, 4, u->h - sel.y);
            } else {
                sel.x = clampf(sel.x + dx * s, 0, u->w - sel.w);
                sel.y = clampf(sel.y + dy * s, 0, u->h - sel.h);
            }
            u->again = true;
        }
    }
}

static bool cancelled(void *data) {  // Alt+F4 does the same as Esc
    (void)data;
    if (scr) finish((struct box){ 0 }, 0);
    return true;
}

void grab_open(struct image *screen, const char *v, int m, bool d, void (*fn)(struct box, int, int)) {
    scr = screen;
    dim = NULL;
    verb = v;
    mode = m;
    delays = d;
    delay_ = 0;
    done = fn;
    have = false;
    grip = 0;
    nwins = screen_windows(wins_, LEN(wins_));
    gw = win_open("Choose a part of the screen", "screenshot", 1280, 800, W_OVERLAY, frame, NULL);
    gw->may_close = cancelled;
}
