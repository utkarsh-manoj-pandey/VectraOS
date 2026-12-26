// SPDX-License-Identifier: GPL-3.0-or-later
// The slide show: the whole screen, changes between slides, links, a light dot with Ctrl. Slides are drawn once, then
// only copied.
#include "office.h"
#include "deck.h"

// veil: 1 black, 2 white; number: typed so far; t0: when the change began, 0: none
static struct {
    struct deck *d;
    bool on, full, end;
    int at, veil, number;
    double t0, since, moved;
    struct image *old, *now;
    struct design *dz;
    float w, h, scale, notch;
} S;

static struct image *picture(int i) {
    struct image *m = image_new(MAX(1, (int)(S.w * S.scale + 0.5f)), MAX(1, (int)(S.h * S.scale + 0.5f)));
    if (!m) return NULL;
    struct canvas c = image_canvas(m, S.scale);
    clear(&c, RGB(0));
    slide_draw(&c, S.d, S.d->s[i], 0, 0, S.w / S.d->w, 0, NULL);
    return m;
}

static void turn_to(struct ui *u, int i, bool animate) {
    S.veil = S.number = 0;
    S.end = false;
    image_free(S.old);
    S.old = S.now;
    S.now = NULL;
    S.at = i;
    S.since = u->t;
    u->again = true;
    const struct slide *s = S.d->s[i];
    if (animate && s->trans && P.anim && S.old) S.t0 = u->t;
    else {
        S.t0 = 0;
        image_free(S.old);
        S.old = NULL;
    }
}

static int beside(int i, int dir) {
    do i += dir;
    while (i >= 0 && i < S.d->ns && S.d->s[i]->hidden);
    return i;
}

static void step(struct ui *u, int dir) {
    if (S.end) {
        if (dir < 0) {
            S.end = false;
            S.since = u->t;
        } else S.on = false;
        u->again = true;
        return;
    }
    int i = beside(S.at, dir);
    if (i < 0) return;
    if (i >= S.d->ns) {
        S.end = true;
        S.t0 = 0;
        u->again = true;
        return;
    }
    turn_to(u, i, dir > 0);
}

static const char *link_under(float x, float y) {
    struct slide *s = S.d->s[S.at];
    for (int k = s->n - 1; k >= 0; k--) {
        struct obj *o = s->o[k];
        if (!obj_has(o, x, y, o->kind == OB_LINE ? 5 : 0)) continue;
        if (o->t && !obj_empty(o) && (o->kind == OB_BOX || o->kind == OB_TABLE)) {
            float lx = x, ly = y;
            obj_local(o, &lx, &ly);
            struct tplace p = text_place(o);
            lx = (lx - p.x) / p.z;
            ly = (ly - p.y) / p.z;
            struct rect r;
            const char *l;
            for (int at = 0; (at = rd_link_box(o->t, at, &r, &l));)
                if (inside(r, lx, ly)) return l;
        }
        if (*o->link) return o->link;
        if (o->fill || o->pic) return NULL;
    }
    return NULL;
}

static void follow(struct ui *u, const char *l) {
    if (*l != '#') {
        launch(sfmt("browser %s", shell_quote(l)));
        return;
    }
    int n = S.d->ns, i = -1;
    if (!strcmp(l, "#next")) {
        step(u, 1);
        return;
    }
    if (!strcmp(l, "#prev")) {
        step(u, -1);
        return;
    }
    if (!strcmp(l, "#first")) i = beside(-1, 1);
    else if (!strcmp(l, "#last")) i = beside(n, -1);
    else {
        u32 id = strtoul(l + 1, NULL, 10);
        for (int k = 0; k < n; k++)
            if (S.d->s[k]->uid == id) i = k;
    }
    if (i >= 0 && i < n) turn_to(u, i, true);
}

void show_start(struct win *w, struct deck *d, int at) {
    image_free(S.old);
    image_free(S.now);
    memset(&S, 0, sizeof(S));
    S.d = d;
    S.at = CLAMP(at, 0, d->ns - 1);
    S.on = true;
    S.since = S.moved = now_s();
    win_state(w, 3);
    all_dirty();
}

int show_at(void) { return S.at; }

static void leave(struct ui *u) {
    if (!S.d) return;
    if (u->state & 4) win_state(u->win, 3);
    image_free(S.old);
    image_free(S.now);
    S.old = S.now = NULL;
    S.d = NULL;
    S.on = false;
    u->again = true;
}

static void keys(struct ui *u) {
    int k = u->key, c = u->ch < 128 ? toupper((int)u->ch) : 0;
    if (!k || u->key_used || u->mods & (M_ALT | M_SUPER)) return;
    u->key_used = true;
    if (c >= '0' && c <= '9') {
        S.number = MIN(S.number * 10 + c - '0', 100000);
        return;
    }
    if ((k == KEY_ENTER || k == KEY_KPENTER) && S.number) {
        turn_to(u, CLAMP(S.number, 1, S.d->ns) - 1, true);
        return;
    }
    S.number = 0;
    if (k == KEY_ESC || k == KEY_F5) {
        S.on = false;
        u->again = true;
    } else if (S.veil && k != KEY_HOME && k != KEY_END) {
        S.veil = 0;
        u->again = true;
    } else if (c == 'B' || c == '.') {
        S.veil = 1;
        u->again = true;
    } else if (c == 'W' || c == ',') {
        S.veil = 2;
        u->again = true;
    } else if (c == ' ' || c == 'N' || k == KEY_SPACE || k == KEY_RIGHT || k == KEY_DOWN || k == KEY_PGDN ||
        k == KEY_ENTER || k == KEY_KPENTER)
        step(u, 1);
    else if (c == 'P' || k == KEY_LEFT || k == KEY_UP || k == KEY_PGUP || k == KEY_BACKSPACE) step(u, -1);
    else if (k == KEY_HOME) turn_to(u, beside(-1, 1) % S.d->ns, false);
    else if (k == KEY_END) turn_to(u, MAX(0, beside(S.d->ns, -1)), false);
}

static void change(struct canvas *c, struct rect r, int how, float t) {
    float e = smooth(t);
    switch (how) {
    case TR_PUSH:
        draw_image(c, S.old, R(r.x - e * r.w, r.y, r.w, r.h), 0, 1);
        draw_image(c, S.now, R(r.x + (1 - e) * r.w, r.y, r.w, r.h), 0, 1);
        break;
    case TR_WIPE: {
        draw_image(c, S.old, r, 0, 1);
        struct box b = clip_to(c, R(r.x, r.y, r.w * e, r.h));
        draw_image(c, S.now, r, 0, 1);
        c->clip = b;
        break;
    }
    case TR_ZOOM:
        draw_image(c, S.old, r, 0, 1);
        draw_image(c, S.now, center(r, r.w * (0.6f + 0.4f * e), r.h * (0.6f + 0.4f * e)), 0, e);
        break;
    default: draw_image(c, S.old, r, 0, 1); draw_image(c, S.now, r, 0, e);
    }
}

bool show_frame(struct ui *u) {
    if (!S.on) {
        leave(u);
        return false;
    }
    if (u->state & 4) S.full = true;
    else if (S.full) {
        leave(u);
        return false;
    }
    struct rect all = R(0, 0, u->w, u->h);
    float q = MIN(all.w / S.d->w, all.h / S.d->h), sc = u->c->s;
    struct rect r = center(all, floorf(S.d->w * q * sc) / sc, floorf(S.d->h * q * sc) / sc);
    r.x = floorf(r.x * sc) / sc;
    r.y = floorf(r.y * sc) / sc;
    if (r.w != S.w || r.h != S.h || sc != S.scale) {
        image_free(S.old);
        image_free(S.now);
        S.old = S.now = NULL;
        S.t0 = 0;
        S.w = r.w;
        S.h = r.h;
        S.scale = sc;
    }
    keys(u);
    int hit = ui_hit(u, ptr_id(u, &S), all);
    float z = r.w / S.d->w;
    const char *l = S.end || S.veil ? NULL : link_under((u->mx - r.x) / z, (u->my - r.y) / z);
    if (hit & H_PRESS) {
        S.moved = u->t;
        if (S.veil) S.veil = 0;
        else if (l && !(u->mods & M_CTRL)) follow(u, l);
        else step(u, 1);
        u->again = true;
    }
    if (u->rpressed) step(u, -1);
    if (u->wheel) {
        S.notch += u->wheel;
        u->wheel = 0;
        if (fabsf(S.notch) >= 0.9f) {
            step(u, S.notch > 0 ? 1 : -1);
            S.notch = 0;
        }
    }
    if (!S.on) {
        leave(u);
        return false;
    }
    const struct slide *s = S.d->s[S.at];
    if (s->stay > 0 && !S.end && !S.veil && !S.t0) {
        double left = S.since + s->stay + (s->trans ? s->tsec : 0) - u->t;
        if (left <= 0) step(u, 1);
        else ui_wake(u, left);
    }
    if (!S.now) S.now = picture(S.at);
    fill(u->c, all, RGB(0));
    if (S.veil) {
        if (S.veil == 2) fill(u->c, all, RGB(0xFFFFFF));
    } else if (S.end) {
        text_in(u->c, center(all, all.w, 40), A_CENTER, F_REG, 17, "The end. One more click leaves the show.",
            RGB(0x8A93A6));
    } else {
        float t = S.t0 && S.old ? (u->t - S.t0) / clampf(S.d->s[S.at]->tsec, 0.1f, 10) : 1;
        if (t < 1 && S.now) {
            struct box b = clip_to(u->c, r);
            change(u->c, r, S.d->s[S.at]->trans, t);
            u->c->clip = b;
            ui_wake(u, 0.016);
        } else {
            if (S.old) {
                image_free(S.old);
                S.old = NULL;
                S.t0 = 0;
                S.since = u->t;
            }
            struct box b = to_px(u->c, r);
            if (S.now) blit(u->c, S.now->px, S.now->w, S.now->h, S.now->w, b.x0, b.y0, 255);
        }
    }
    if (u->dx || u->dy) S.moved = u->t;
    if (u->mods & M_CTRL && u->mx >= 0) {
        u->cursor = CUR_NONE;
        disc(u->c, u->mx, u->my, 11, alpha(RGB(0xFF2020), 0.25f));
        disc(u->c, u->mx, u->my, 5.5f, RGB(0xFF2A2A));
    } else if (u->t - S.moved > 2.5) u->cursor = CUR_NONE;
    else {
        u->cursor = l ? CUR_HAND : CUR_ARROW;
        ui_wake(u, 2.6 - (u->t - S.moved));
    }
    if (S.number) {
        struct rect k = R(20, u->h - 60, 74, 40);
        round_fill(u->c, k, 8, 0xC0101420);
        text_in(u->c, k, A_CENTER, F_BOLD, 18, sfmt("%d", S.number), RGB(0xFFFFFF));
    }
    return true;
}
