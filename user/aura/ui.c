// SPDX-License-Identifier: GPL-3.0-or-later
// The user interface: immediate mode. Widgets draw themselves and answer right away; only a few numbers live between
// frames.
#include "proto.h"
#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/asan_interface.h>
#endif

// ---- frames and input ---------------------------------------------------------------------------
struct anim {
    u64 id;
    float v;
    int frame;
};

enum { NANIM = 512 };

#ifdef VX_HOST
FILE *ui_list;
bool ui_tips;
static char noted[2000], asked[80];  // asked: the text of the last ui_id()

void ui_note(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(noted, sizeof(noted), fmt, a);
    va_end(a);
}

#endif

u64 ui_id(struct ui *u, const void *p, float x, float y) {
#ifdef VX_HOST
    if (ui_list && p) snprintf(asked, sizeof(asked), "%s", (const char *)p);
#endif
    u64 h = 1469598103934665603ull ^ u->seed;
    const u8 *s = p;
    while (s && *s) h = (h ^ *s++) * 1099511628211ull;
    int l = MIN(u->layer, 7);
    h = (h ^ (u64)(i64)((x - u->corner[l].x) * 4)) * 1099511628211ull;
    h = (h ^ (u64)(i64)((y - u->corner[l].y) * 4)) * 1099511628211ull;
    return h | 1;
}

static u64 id_of(struct ui *u, const char *s, struct rect r) { return ui_id(u, s, r.x, r.y); }

// Elements are recognised by the address of the value they change. A local variable of the caller may lie somewhere
// else in the next picture (one drawn by a timer comes another way than one after a click), so for those the order on
// the page counts.
static u64 value_id(struct ui *u, const void *p) {
    bool local = (uintptr_t)p - (uintptr_t)__builtin_frame_address(0) < 1 << 20;
#ifdef __SANITIZE_ADDRESS__
    local |= __asan_addr_is_in_fake_stack(__asan_get_current_fake_stack(), (void *)p, NULL, NULL) != NULL;
#endif
    return (local ? (u64)++u->nlocal : (u64)(uintptr_t)p) * 0x9E3779B97F4A7C15ull;
}

u64 ptr_id(struct ui *u, const void *p) { return (ui_id(u, NULL, 0, 0) ^ value_id(u, p)) | 1; }

void ui_forget(struct ui *u) {
    free(u->anims);
    free(u->pop_text);
    u->anims = u->pop_text = NULL;
}

void ui_wake(struct ui *u, double s) {
    double t = u->t + s;
    if (!u->wake || t < u->wake) u->wake = t;
}

float ui_anim(struct ui *u, u64 id, float target, float speed) {
    if (!P.anim) return target;
    if (!u->anims) u->anims = calloc(NANIM, sizeof(struct anim));
    struct anim *a = u->anims, *old = NULL;
    u32 h = (u32)(id >> 7) % NANIM;
    for (int i = 0; i < 12; i++) {
        struct anim *e = &a[(h + i) % NANIM];
        if (e->id == id) {
            if (e->frame < u->frame - 40) e->v = target;
            e->frame = u->frame;
            float d = target - e->v;
            if (fabsf(d) < 0.004f) {
                e->v = target;
                return target;
            }
            if (u->dx != -1e9f) e->v += d * clampf(speed * 0.016f, 0, 1);
            ui_wake(u, 0.016);
            return e->v;
        }
        if (!old || e->frame < old->frame) old = e;
    }
    old->id = id;
    old->v = target;
    old->frame = u->frame;
    return target;
}

static struct {
    struct box px;
    struct rect clip;
} clips[24];

static int nclips;

static void push_clip(struct ui *u, struct rect r);
static void pop_clip(struct ui *u);

void ui_clip(struct ui *u, struct rect r) { push_clip(u, r); }
void ui_unclip(struct ui *u) { pop_clip(u); }

static void push_clip(struct ui *u, struct rect r) {
    if (nclips < LEN(clips)) {
        clips[nclips].px = u->c->clip;
        clips[nclips].clip = u->clip;
    }
    nclips++;
    clip_to(u->c, r);
    struct rect c = u->clip;
    float x0 = MAX(c.x, r.x), y0 = MAX(c.y, r.y), x1 = MIN(c.x + c.w, r.x + r.w), y1 = MIN(c.y + c.h, r.y + r.h);
    u->clip = R(x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0));
}

static void pop_clip(struct ui *u) {
    if (--nclips < LEN(clips)) {
        u->c->clip = clips[nclips].px;
        u->clip = clips[nclips].clip;
    }
}

static bool live(struct ui *u) { return u->layer >= u->top_layer; }

#ifdef VX_HOST
static void list_hit(struct ui *u, struct rect r) {
    if (live(u) && u->frame && inside(u->clip, r.x + r.w / 2, r.y + r.h / 2)) {
        fprintf(ui_list, "%.0f\t%.0f\t%.0f\t%.0f\t", r.x, r.y, r.w, r.h);
        fprintf(ui_list, *noted ? "%s\n" : "area\t%s\n", *noted ? noted : asked);
    }
    *noted = *asked = 0;
}
#endif

int ui_hit(struct ui *u, u64 id, struct rect r) {
#ifdef VX_HOST
    if (ui_list) list_hit(u, r);
#endif
    bool over = live(u) && inside(r, u->mx, u->my) && inside(u->clip, u->mx, u->my);
    int s = 0;
    if (over) u->next_hot = id;
    bool hot = over && u->hot == id && (!u->active || u->active == id);
    if (hot) {
        s |= H_HOVER;
        if (u->pressed) {
            u->active = id;
            u->press_x = u->mx;
            u->press_y = u->my;
            s |= H_PRESS | (u->dbl ? H_DBL : 0);
        }
        if (u->rpressed) s |= H_RCLICK;
    }
    if (u->active == id) {
        s |= H_DOWN;
        if (u->released && over) s |= H_CLICK, u->again = true;
    }
    if (u->focus == id) s |= H_FOCUS;
    return s;
}

bool focusable(struct ui *u, u64 id, struct rect r) {
    if (!live(u)) return false;
    if (!u->tab_first) u->tab_first = id;
    if (u->tab_take) {
        u->focus = id;
        u->tab_take = false;
        u->tab_done = true;
        u->tb.id = 0;
    } else if (u->focus == id && u->key == KEY_TAB && !u->tab_done && !u->key_used && !(u->mods & (M_CTRL | M_ALT))) {
        u->key_used = true;
        u->show_focus = true;
        if (u->mods & M_SHIFT) {
            if (u->tab_last) {
                u->focus = u->tab_last;
                u->again = true;
            }
            u->tab_done = true;
        } else u->tab_take = true;
    }
    u->tab_last = id;
    bool f = u->focus == id;
    if (f && u->show_focus) round_line(u->c, inset(r, -2.5f), T.rad_s + 2.5f, 2, alpha(T.accent, 0.75f));
    return f;
}

bool text_focus(struct ui *u, u64 id) {
    if (!live(u)) return false;
    if (!u->tab_first) u->tab_first = id;
    if (u->tab_take) {
        u->focus = id;
        u->tab_take = false;
        u->tab_done = true;
        u->tb.id = 0;
    }
    u->tab_last = id;
    if (u->focus != id) return false;
    u->typing = true;
    return true;
}

bool ui_accept(struct ui *u) { return u->entered || ui_key(u, 0, KEY_ENTER); }

bool ui_key(struct ui *u, int mods, int k) {
    if (!u->key || u->key_used || !live(u) || (u->mods & 15) != mods) return false;
    bool named = k >= KEY_NAMED, fn = (k >= KEY_F1 && k <= KEY_F10) || k == KEY_F11 || k == KEY_F12;
    if (u->was_typing && !(mods & (M_CTRL | M_ALT | M_SUPER)) && !fn && k != KEY_ESC) return false;
    bool hit = named ? u->key == k || (k == KEY_ENTER && u->key == KEY_KPENTER)
                     : u->ch && toupper((int)(u->ch < 128 ? u->ch : 0)) == toupper(k);
    if (hit) u->key_used = u->again = true;  // what it changes may have been drawn already in this frame
    return hit;
}

bool ui_held(struct ui *u, int k) {
    k &= 255;
    return (u->held[k / 8] | u->tapped[k / 8]) >> k % 8 & 1;
}

void ui_begin(struct ui *u, struct canvas *c, float w, float h) {
#ifdef VX_HOST
    if (ui_list) ui_list = freopen(NULL, "w", ui_list);  // only the last of several rounds counts
#endif
    u->c = c;
    u->w = w;
    u->h = h;
    u->clip = R(0, 0, w, h);
    u->t = now_s();
    u->wake = 0;
    u->again = false;
    u->hot = u->next_hot;
    u->next_hot = 0;
    u->layer = 0;
    u->next_layer = 0;
    u->tip = NULL;
    u->tab_first = u->tab_last = 0;
    u->tab_take = u->tab_done = false;
    u->cursor = CUR_ARROW;
    u->want = 0;
    u->nlocal = 0;
    u->frame++;
    nclips = 0;
    u->was_typing = u->typing;
    u->typing = u->entered = false;
    u->key_used = false;
    if (u->pressed) u->show_focus = false;
}

static void popup_draw(struct ui *u);

bool ui_end(struct ui *u) {
    if (u->pop.id) popup_draw(u);
    if (u->key == KEY_TAB && !u->key_used && !u->tab_done && !(u->mods & (M_CTRL | M_ALT | M_SUPER)) && u->tab_first) {
        u->tab_take = true;
        u->show_focus = true;
    }
    if (u->tab_take && u->tab_first) {
        u->focus = u->tab_first;
        u->tb.id = 0;
        u->again = true;
    }
    if (u->tip && u->tip_id) {
        float t = u->t - u->tip_t;
        if (t < 0.55) ui_wake(u, 0.56 - t);
        else {
            float w = MIN(text_w(F_REG, T.fs - 1, u->tip) + 18, u->w - 8), h = 26,
                  x = clampf(u->tip_at.x + u->tip_at.w / 2 - w / 2, 4, MAX(4, u->w - w - 4)),
                  y = u->tip_at.y + u->tip_at.h + 6;
            if (y + h > u->h - 2) y = u->tip_at.y - h - 6;
            struct rect r = R(x, y, w, h);
            shadow(u->c, r, 7, 10, 3, 0x60000000);
            round_fill(u->c, r, 7, T.dark ? RGB(0x363B4A) : RGB(0x262B38));
            text_in(u->c, inset2(r, 8, 0), A_CENTER, F_REG, T.fs - 1, u->tip, RGB(0xFFFFFF));
        }
    } else u->tip_id = 0;
    if (u->released) u->active = 0;
    if (u->pressed && !u->hot && u->focus && live(u)) {
        u->focus = 0;
        u->tb.id = 0;
    }
    // a dialog may just have closed: the next key belongs to the window
    if (u->next_layer != u->top_layer) {
        if (u->next_layer > u->top_layer) {
            if (!u->top_layer) u->focus_below = u->focus;
            u->focus = 0;
            u->tb.id = 0;
        } else if (!u->next_layer && (!u->focus || u->focus == u->focus_top)) {
            u->focus = u->focus_below;
            u->tb.id = 0;
        }
        u->top_layer = u->next_layer;
        u->again = true;
    } else if (u->top_layer && (u->key || u->pressed || u->released)) u->again = true;
    if (u->next_layer) u->focus_top = u->focus;
    if (u->next_hot != u->hot && !u->active) u->again = true;
    u->pressed = u->released = u->rpressed = u->mpressed = u->dbl = false;
    u->wheel = u->wheel_x = u->dx = u->dy = 0;
    u->key = 0;
    u->ch = 0;
    u->dropped = NULL;
    return u->again;
}

void tooltip(struct ui *u, struct rect r, const char *s) {
    if (!s || !*s || !live(u) || !inside(r, u->mx, u->my) || !inside(u->clip, u->mx, u->my) || u->active || u->pop.id)
        return;
    u64 id = id_of(u, s, r);
    if (u->tip_id != id) {
        u->tip_id = id;
        u->tip_t = u->t;
    }
    u->tip = s;
    u->tip_at = r;
}

// ---- look of the basic parts, one per widget style ----------------------------------------------
static void bevel(struct ui *u, struct rect r, bool down) {  // the raised and sunken edges of the Classic style
    color hi = T.dark ? 0x40FFFFFF : 0xF0FFFFFF, lo = 0x70000000;
    if (down) {
        color t = hi;
        hi = lo;
        lo = t;
    }
    float p = 1 / u->c->s;
    fill(u->c, R(r.x, r.y, r.w, p), hi);
    fill(u->c, R(r.x, r.y, p, r.h), hi);
    fill(u->c, R(r.x, r.y + r.h - p, r.w, p), lo);
    fill(u->c, R(r.x + r.w - p, r.y, p, r.h), lo);
}

static void face(struct ui *u, struct rect r, float rad, int flags, float hov, float dn) {
    struct canvas *c = u->c;
    bool pri = flags & (B_PRIMARY | B_DANGER);
    color a = flags & B_DANGER ? T.bad : T.accent, base = pri ? a : T.field;
    if (flags & B_OFF) hov = dn = 0;
    if (flags & B_GHOST) {
        if (flags & B_ON) round_fill(c, r, rad, alpha(T.accent, T.dark ? 0.28f : 0.16f));
        if (hov > 0) round_fill(c, r, rad, alpha(T.hover, hov));
        if (dn > 0) round_fill(c, r, rad, alpha(T.press, dn));
        return;
    }
    if (flags & B_ON && !pri) base = mix(T.field, T.accent, 0.30f);
    if (flags & B_OFF) base = mix(base, T.bg, 0.55f);
    switch (T.style) {
    case ST_FLAT:
        round_fill(
            c, r, rad, pri ? base : mix(T.field, T.dark ? RGB(0xFFFFFF) : RGB(0x101828), T.dark ? 0.03f : 0.05f));
        break;
    case ST_OUTLINE:
        if (pri) round_fill(c, r, rad, alpha(base, 0.20f));
        round_line(c, r, rad, 1.4f, pri ? base : flags & B_ON ? T.accent : mix(T.line | 0xFF000000, T.dim, 0.5f));
        break;
    case ST_GLASS:
        round_grad(c, r, rad,
            pri ? mix(base, RGB(0xFFFFFF), 0.22f)
                : T.dark ? 0x30FFFFFF
                         : 0xE0FFFFFF,
            pri ? base
                : T.dark ? 0x12FFFFFF
                         : 0x80FFFFFF);
        round_line(c, r, rad, 1, pri ? alpha(RGB(0xFFFFFF), 0.28f) : T.dark ? 0x30FFFFFF : 0x24101828);
        break;
    case ST_CLASSIC:
        fill(c, r, pri ? base : T.bg);
        bevel(u, r, dn > 0.5f || flags & B_ON);
        if (hov > 0 && dn < 0.5f) fill(c, inset(r, 1), alpha(0x18FFFFFF, hov));
        return;
    default:
        if (!T.dark || pri) shadow(c, r, rad, 3, 1, pri ? alpha(a, 0.35f) : 0x18101828);
        round_grad(c, r, rad, pri ? mix(base, RGB(0xFFFFFF), 0.10f) : base, base);
        if (!pri) round_line(c, r, rad, 1, T.line);
        break;
    }
    if (hov > 0) round_fill(c, r, rad, alpha(pri ? 0x22FFFFFF : T.hover, hov));
    if (dn > 0) round_fill(c, r, rad, alpha(pri ? 0x30000000 : T.press, dn));
}

static void field_face(struct ui *u, struct rect r, float rad, bool focus) {
    struct canvas *c = u->c;
    if (T.style == ST_CLASSIC) {
        fill(c, r, T.field);
        bevel(u, r, true);
        if (focus) round_line(c, r, 0, 1, T.accent);
        return;
    }
    if (T.style != ST_OUTLINE)
        round_fill(c, r, rad,
            T.style == ST_GLASS && T.dark ? 0x40000000
                : T.dark                  ? mix(T.field, T.bg, 0.35f)
                                          : T.field);
    if (focus) {
        round_line(c, inset(r, -2), rad + 2, 2, alpha(T.accent, 0.28f));
        round_line(c, r, rad, 1.4f, T.accent);
    } else if (T.style != ST_FLAT || !T.dark) round_line(c, r, rad, 1, mix(T.line, T.dim & 0x40FFFFFF, 0.3f));
}

void card(struct ui *u, struct rect r) {
    if (T.style == ST_CLASSIC) {
        fill(u->c, r, T.card);
        bevel(u, r, true);
        return;
    }
    if (!T.dark && T.style == ST_SMOOTH) shadow(u->c, r, T.rad, 8, 2, 0x12101828);
    if (T.style == ST_OUTLINE) {
        round_line(u->c, r, T.rad, 1, T.line);
        return;
    }
    if (T.style == ST_GLASS) {
        round_grad(u->c, r, T.rad, T.dark ? 0x1CFFFFFF : 0xF8FFFFFF, T.dark ? 0x0CFFFFFF : 0xD0FFFFFF);
        round_line(u->c, r, T.rad, 1, T.dark ? 0x22FFFFFF : 0x1A101828);
        return;
    }
    round_fill(u->c, r, T.rad, T.card);
    if (!T.dark || T.style == ST_SMOOTH) round_line(u->c, r, T.rad, 1, T.dark ? 0x10FFFFFF : 0x12101828);
}

static color face_text(int flags) {
    if (flags & B_OFF) return T.faint;
    if (T.style == ST_OUTLINE && flags & (B_PRIMARY | B_DANGER) && !(flags & B_GHOST))
        return flags & B_DANGER ? T.bad : T.dark ? mix(T.accent, RGB(0xFFFFFF), 0.35f) : mix(T.accent, RGB(0), 0.2f);
    if (flags & B_GHOST)
        return flags & B_DANGER ? T.bad
            : flags & B_ON      ? (T.dark ? mix(T.accent, RGB(0xFFFFFF), 0.45f) : mix(T.accent, RGB(0), 0.15f))
                                : T.text;
    return flags & B_PRIMARY ? T.on_accent : flags & B_DANGER ? on_color(T.bad) : T.text;
}

// ---- widgets ------------------------------------------------------------------------------------
void label(struct ui *u, struct rect r, const char *s, int align) { text_in(u->c, r, align, F_REG, T.fs, s, T.text); }

void caption(struct ui *u, struct rect r, const char *s, int align) {
    text_in(u->c, r, align, F_REG, T.fs - 1.5f, s, T.dim);
}

void heading(struct ui *u, struct rect r, const char *s) { text_in(u->c, r, A_LEFT, F_BOLD, T.fs + 7, s, T.text); }
void separator(struct ui *u, struct rect r) { fill(u->c, R(r.x, r.y + r.h / 2, r.w, 1 / u->c->s), T.line); }

static bool press_key(struct ui *u, u64 id) {
    return u->focus == id && live(u) && !u->key_used &&
            (u->key == KEY_ENTER || u->key == KEY_SPACE || u->key == KEY_KPENTER) && !(u->mods & 14)
        ? (u->key_used = true)
        : false;
}

bool button(struct ui *u, struct rect r, const char *s, int flags) {
    u64 id = id_of(u, s, r);
    if (!(flags & B_OFF)) NOTE("button\t%s", s);
    int h = flags & B_OFF ? 0 : ui_hit(u, id, r);
    float rad = flags & B_ROUND ? r.h / 2 : T.rad_s, hv = ui_anim(u, id ^ 2, h & H_HOVER ? 1 : 0, 18),
          dn = h & H_DOWN && h & H_HOVER ? 1 : 0;
    bool f = !(flags & B_OFF) && focusable(u, id, r);
    (void)f;
    face(u, r, rad, flags, hv, dn);
    color c = face_text(flags);
    float fs = flags & B_SMALL ? T.fs - 1.5f : T.fs;
    int font = flags & (B_PRIMARY | B_DANGER) && !(flags & B_GHOST) ? F_BOLD : F_MED;
    const char *bar = strchr(s, '|');
    struct rect t = inset2(r, flags & B_SMALL ? 8 : 10, 0);
    if (bar) {
        char ic[32];
        snprintf(ic, sizeof(ic), "%.*s", (int)(bar - s), s);
        s = bar + 1;
        float is = flags & B_SMALL ? 14 : MIN(18, r.h * 0.6f), tw = *s ? text_w(font, fs, s) : 0, gap = *s ? 7 : 0;
        if (!*s) {
            icon(u->c, ic, center(r, is, is), c);
            s = "";
        } else {
            float x = flags & B_LEFT ? t.x : r.x + MAX((r.w - tw - is - gap) / 2, 6);
            icon(u->c, ic, R(x, r.y + (r.h - is) / 2, is, is), c);
            t = R(x + is + gap, r.y, r.x + r.w - (x + is + gap) - 4, r.h);
            text_in(u->c, t, A_LEFT, font, fs, s, c);
            s = "";
        }
    }
    if (*s) text_in(u->c, t, flags & B_LEFT ? A_LEFT : A_CENTER, font, fs, s, c);
    return h & H_CLICK || (!(flags & B_OFF) && press_key(u, id));
}

bool icon_button(struct ui *u, struct rect r, const char *ic, const char *tip, int flags) {
#ifdef VX_HOST  // the scripts of tests find it by the words of its help
    if (ui_list && ui_tips && live(u) && inside(u->clip, r.x + r.w / 2, r.y + r.h / 2))
        fprintf(ui_list, "%.0f\t%.0f\t%.0f\t%.0f\ttip\t%s\n", r.x, r.y, r.w, r.h, tip);
#endif
    bool b = button(u, r, sfmt("%s|", ic), flags & (B_PRIMARY | B_DANGER) ? flags : flags | B_GHOST);
    tooltip(u, r, tip);
    return b;
}

bool toggle(struct ui *u, struct rect r, int *v) {
    r = R(r.x + r.w - 42, r.y + (r.h - 24) / 2, 42, 24);
    u64 id = ui_id(u, NULL, r.x, r.y) ^ value_id(u, v);
    NOTE("toggle\t%d", *v);
    int h = ui_hit(u, id, r);
    focusable(u, id, r);
    bool hit = h & H_CLICK || press_key(u, id);
    if (hit) *v = !*v;
    float a = ui_anim(u, id, *v ? 1 : 0, 16),
          k = T.style == ST_CLASSIC || (T.style == ST_FLAT && P.radius < 1) ? 2 : 12;
    color off = T.dark ? RGB(0x4A5163) : RGB(0xC3CAD8), bg = mix(off, T.accent, a);
    if (T.style == ST_OUTLINE) round_line(u->c, r, k, 1.5f, bg);
    else round_fill(u->c, r, k, bg);
    if (h & H_HOVER) round_fill(u->c, r, k, 0x14FFFFFF);
    struct rect b = R(r.x + 3 + a * 18, r.y + 3, 18, 18);
    if (T.style != ST_OUTLINE) shadow(u->c, b, k, 3, 1, 0x40000000);
    round_fill(u->c, b, k == 2 ? 1 : 9,
        T.style == ST_OUTLINE ? bg
            : *v              ? (luma(T.accent) > 0.7f ? RGB(0x10131A) : RGB(0xFFFFFF))
                              : RGB(0xFFFFFF));
    return hit;
}

bool checkbox(struct ui *u, struct rect r, const char *s, int *v) {
    u64 id = id_of(u, s, r) ^ value_id(u, v);
    NOTE("checkbox\t%d %s", *v, s);
    int h = ui_hit(u, id, r);
    struct rect b = R(r.x, r.y + (r.h - 18) / 2, 18, 18);
    focusable(u, id, b);
    bool hit = h & H_CLICK || press_key(u, id);
    if (hit) *v = !*v;
    float k = T.style == ST_CLASSIC ? 0 : 5;
    if (*v) round_fill(u->c, b, k, T.accent);
    else {
        field_face(u, b, k, false);
        if (T.style == ST_FLAT) round_line(u->c, b, k, 1.3f, T.faint);
        if (h & H_HOVER) round_fill(u->c, b, k, T.hover);
    }
    if (*v) icon(u->c, "check", inset(b, 1), T.on_accent);
    text_in(u->c, R(r.x + 26, r.y, r.w - 26, r.h), A_LEFT, F_REG, T.fs, s, T.text);
    return hit;
}

bool radio(struct ui *u, struct rect r, const char *s, int *v, int val) {
    u64 id = id_of(u, s, r) ^ value_id(u, v) ^ (u64)val << 20;
    NOTE("radio\t%d %s", *v == val, s);
    int h = ui_hit(u, id, r);
    struct rect b = R(r.x, r.y + (r.h - 18) / 2, 18, 18);
    focusable(u, id, b);
    bool hit = h & H_CLICK || press_key(u, id), on;
    if (hit) *v = val;
    on = *v == val;
    if (on) disc(u->c, b.x + 9, b.y + 9, 9, T.accent);
    else {
        round_fill(u->c, b, 9, T.field);
        round_line(u->c, b, 9, 1.3f, T.faint);
        if (h & H_HOVER) round_fill(u->c, b, 9, T.hover);
    }
    if (on) disc(u->c, b.x + 9, b.y + 9, 3.6f, T.on_accent);
    text_in(u->c, R(r.x + 26, r.y, r.w - 26, r.h), A_LEFT, F_REG, T.fs, s, T.text);
    return hit;
}

// Whole steps of the wheel, EACH of them for a notch: fingers on a touchpad send many small parts of one.
int wheel_steps(struct ui *u, float each) {
    static float sum;
    static double last;
    if (u->t - last > 0.5 || sum * u->wheel < 0) sum = 0;
    last = u->t;
    sum += u->wheel * each;
    u->wheel = 0;
    int n = (int)(sum + copysignf(0.01f, sum));
    sum -= n;
    return n;
}

bool slider(struct ui *u, struct rect r, float *v, float lo, float hi) {
    u64 id = ui_id(u, NULL, r.x, r.y) ^ value_id(u, v);
    NOTE("slider\t%g %g %g", *v, lo, hi);
    int h = ui_hit(u, id, r);
    bool f = focusable(u, id, R(r.x, r.y + r.h / 2 - 9, r.w, 18)), ch = false;
    float w = r.w - 18, t = clampf((*v - lo) / (hi - lo), 0, 1), old = *v;
    if (h & H_DOWN) {
        t = clampf((u->mx - r.x - 9) / w, 0, 1);
        *v = lo + t * (hi - lo);
    }
    if (h & H_HOVER && u->wheel) *v = clampf(*v - wheel_steps(u, 1) * (hi - lo) / 40, lo, hi);
    if (f && !u->key_used && (u->key == KEY_LEFT || u->key == KEY_RIGHT)) {
        *v = clampf(*v + (u->key == KEY_LEFT ? -1 : 1) * (hi - lo) / 20, lo, hi);
        u->key_used = true;
    }
    ch = *v != old;
    t = clampf((*v - lo) / (hi - lo), 0, 1);
    float y = r.y + r.h / 2, x = r.x + 9 + t * w, g = ui_anim(u, id, h & (H_HOVER | H_DOWN) ? 1 : 0, 16);
    bool sq = T.style == ST_CLASSIC;
    struct rect tr = R(r.x + 4, y - 2.5f, r.w - 8, 5);
    round_fill(u->c, tr, sq ? 0 : 2.5f, T.dark ? 0x30FFFFFF : 0x22101828);
    round_fill(u->c, R(tr.x, tr.y, x - tr.x, 5), sq ? 0 : 2.5f, T.accent);
    if (sq) {
        struct rect k = R(x - 5, y - 10, 10, 20);
        fill(u->c, k, T.bg);
        bevel(u, k, false);
        return ch;
    }
    shadow(u->c, R(x - 8, y - 8, 16, 16), 8, 5, 1, 0x50000000);
    if (g > 0) disc(u->c, x, y, 9 + 5 * g, alpha(T.accent, 0.22f * g));
    disc(u->c, x, y, 8.5f, RGB(0xFFFFFF));
    disc(u->c, x, y, 5 + g, T.accent);
    return ch;
}

void progress(struct ui *u, struct rect r, float v) {
    float k = T.style == ST_CLASSIC ? 0 : r.h / 2;
    round_fill(u->c, r, k, T.dark ? 0x28FFFFFF : 0x1C101828);
    if (v < 0) {
        float t = fmod(u->t * 0.7, 1.0), w = r.w * 0.32f, x = r.x - w + (r.w + w) * smooth(t);
        push_clip(u, r);
        round_fill(u->c, R(x, r.y, w, r.h), k, T.accent);
        pop_clip(u);
        ui_wake(u, 0.02);
    } else if (v > 0)
        round_grad(
            u->c, R(r.x, r.y, MAX(r.w * clampf(v, 0, 1), r.h), r.h), k, mix(T.accent, RGB(0xFFFFFF), 0.15f), T.accent);
}

void spinner(struct ui *u, struct rect r) {
    float s = MIN(r.w, r.h) / 2 - 2, a = u->t * 5;
    ring(u->c, r.x + r.w / 2, r.y + r.h / 2, s, 3, alpha(T.accent, 0.18f));
    arc(u->c, r.x + r.w / 2, r.y + r.h / 2, s, a, a + 1.6f + 0.9f * sinf(u->t * 3), 3, T.accent);
    ui_wake(u, 0.02);
}

void graph(struct ui *u, struct rect r, const float *v, int n, int start, float max, color col) {
    struct canvas *c = u->c;
    for (int i = 1; i < 4; i++) fill(c, R(r.x, r.y + r.h * i / 4, r.w, 1 / c->s), alpha(T.line, 0.7f));
    if (n < 2 || max <= 0) return;
    float dx = r.w / (n - 1);
    push_clip(u, r);
#define GY(i) (r.y + r.h - 1 - clampf(v[(start + (i)) % n] / max, 0, 1) * (r.h - 4))
    p_begin(c);
    p_move(r.x, r.y + r.h);
    for (int i = 0; i < n; i++) p_line(r.x + i * dx, GY(i));
    p_line(r.x + r.w, r.y + r.h);
    p_fill_grad(alpha(col, 0.38f), alpha(col, 0.03f), r.x, r.y, r.x, r.y + r.h);
    p_begin(c);
    p_move(r.x, GY(0));
    for (int i = 1; i < n; i++) p_line(r.x + i * dx, GY(i));
    p_stroke(1.8f, col);
    pop_clip(u);
#undef GY
}

bool segmented(struct ui *u, struct rect r, const char *items, int *sel) {
    int n = 1;
    for (const char *p = items; *p; p++) n += *p == '|';
    bool ch = false;
    float w = (r.w - 6) / n;
    u64 id = id_of(u, items, r);
    float k = T.rad_s;
    round_fill(u->c, r, k, T.dark ? 0x40000000 : 0x14101828);
    if (T.style == ST_OUTLINE || T.style == ST_CLASSIC) round_line(u->c, r, k, 1, T.line);
    float at = ui_anim(u, id, *sel, 18);
    struct rect b = R(r.x + 3 + at * w, r.y + 3, w, r.h - 6);
    if (*sel >= 0) {
        if (!T.dark) shadow(u->c, b, k - 2, 4, 1, 0x28101828);
        round_fill(u->c, b, MAX(k - 2, 0), T.dark ? mix(T.field, RGB(0xFFFFFF), 0.10f) : RGB(0xFFFFFF));
    }
    const char *p = items;
    for (int i = 0; i < n; i++) {
        int l = strcspn(p, "|");
        char t[96];
        snprintf(t, sizeof(t), "%.*s", l, p);
        p += l + (p[l] == '|');
        struct rect q = R(r.x + 3 + i * w, r.y + 3, w, r.h - 6);
        u64 qi = id + i * 2 + 2;
        NOTE("tab\t%d %s", *sel == i, t);
        int h = ui_hit(u, qi, q);
        if ((h & H_CLICK || (focusable(u, qi, q) && press_key(u, qi))) && *sel != i) {
            *sel = i;
            ch = true;
        }
        char *co = strchr(t, ':');
        color c = *sel == i ? T.text : T.dim;
        if (co) {
            *co = 0;
            if (co[1]) {
                float tw = text_w(F_MED, T.fs - 0.5f, co + 1), x = q.x + (q.w - tw - 22) / 2;
                icon(u->c, t, R(x, q.y + (q.h - 16) / 2, 16, 16), c);
                text_in(u->c, R(x + 22, q.y, tw + 2, q.h), A_LEFT, F_MED, T.fs - 0.5f, co + 1, c);
            } else icon(u->c, t, center(q, 17, 17), c);
        } else text_in(u->c, inset2(q, 4, 0), A_CENTER, F_MED, T.fs - 0.5f, t, c);
    }
    return ch;
}

int list_row(struct ui *u, struct rect r, const void *idp, bool sel) {
    u64 id = ui_id(u, NULL, 0, 0) ^ value_id(u, idp);
    id |= 1;
    NOTE("row\t%d", sel);
    int h = ui_hit(u, id, r);
    float k = T.style == ST_CLASSIC ? 0 : MIN(T.rad_s, r.h / 2);
    if (sel) round_fill(u->c, r, k, T.sel);
    if (h & H_HOVER && !sel) round_fill(u->c, r, k, T.hover);
    return h;
}

void empty_state(struct ui *u, struct rect r, const char *ic, const char *title, const char *txt) {
    float y = r.y + r.h / 2 - 70;
    round_fill(u->c, R(r.x + r.w / 2 - 34, y, 68, 68), 34, alpha(T.accent, 0.14f));
    icon(u->c, ic, R(r.x + r.w / 2 - 16, y + 18, 32, 32), T.accent);
    text_in(u->c, R(r.x + 12, y + 78, r.w - 24, 26), A_CENTER, F_BOLD, T.fs + 3, title, T.text);
    if (txt)
        text_wrap(u->c, R(r.x + r.w / 2 - MIN(180, r.w / 2 - 12), y + 108, MIN(360, r.w - 24), 80), A_CENTER, F_REG,
            T.fs, txt, T.dim);
}

float splitter(struct ui *u, struct rect r, float *at, float lo, float hi, bool vertical) {
    struct rect b = vertical ? R(r.x + *at - 3, r.y, 6, r.h) : R(r.x, r.y + *at - 3, r.w, 6);
    u64 id = ui_id(u, NULL, 0, 0) ^ value_id(u, at);
    int h = ui_hit(u, id, b);
    if (h & (H_HOVER | H_DOWN)) {
        u->cursor = vertical ? CUR_EW : CUR_NS;
        fill(u->c, vertical ? R(b.x + 2, b.y, 2, b.h) : R(b.x, b.y + 2, b.w, 2), alpha(T.accent, 0.8f));
    } else fill(u->c, vertical ? R(b.x + 3, b.y, 1 / u->c->s, b.h) : R(b.x, b.y + 3, b.w, 1 / u->c->s), T.line);
    if (h & H_DOWN) *at = vertical ? u->mx - r.x : u->my - r.y;
    *at = clampf(*at, lo, hi);
    return *at;
}

// ---- title bar ----------------------------------------------------------------------------------
struct rect header_bar(struct ui *u, float h, struct rect *bar) {
    struct rect r = R(0, 0, u->w, h);
    bool see = u->win && u->win->alpha;
    fill(u->c, r, see ? alpha(T.side, 0.35f) : T.side);
    fill(u->c, R(0, h - 1 / u->c->s, u->w, 1 / u->c->s), T.line);
    u64 id = ui_id(u, "header", 0, 0);
    int s = ui_hit(u, id, r);
    if (s & H_DBL) u->want = 2;
    else if (s & H_RCLICK) u->want = 3;
    else if (s & H_DOWN && !(s & H_PRESS) && hypotf(u->mx - u->press_x, u->my - u->press_y) > 3) {
        u->want = 1;
        u->active = 0;
    }
    if (bar) *bar = R(u->inset_l + 10, 0, u->w - u->inset_l - u->inset_r - 20, h);
    return R(0, h, u->w, u->h - h);
}

struct rect header(struct ui *u, const char *title, const char *sub) {
    struct rect b, r = header_bar(u, 42, &b);
    bool left = u->inset_l > u->inset_r;
    float w = text_w(F_BOLD, T.fs, title), sw = sub ? text_w(F_REG, T.fs - 1, sub) + 10 : 0;
    color c = u->state & 1 ? T.text : T.dim;
    if (left) {
        float x = MAX(b.x + 4, (u->w - w - sw) / 2);
        text_in(u->c, R(x, 0, b.x + b.w - x, 42), A_LEFT, F_BOLD, T.fs, title, c);
        if (sub) text_in(u->c, R(x + w + 10, 0, b.x + b.w - x - w - 10, 42), A_LEFT, F_REG, T.fs - 1, sub, T.dim);
    } else {
        text_in(u->c, R(b.x + 6, 0, b.w - 6, 42), A_LEFT, F_BOLD, T.fs, title, c);
        if (sub && w + 16 < b.w)
            text_in(u->c, R(b.x + 16 + w, 0, b.w - w - 16, 42), A_LEFT, F_REG, T.fs - 1, sub, T.dim);
    }
    return r;
}

// ---- text field ---------------------------------------------------------------------------------
static bool word_ch(u8 c) { return isalnum(c) || c == '_' || c >= 0x80; }

static int word_left(const char *s, int i) {
    while (i > 0 && !word_ch(s[i - 1])) i--;
    while (i > 0 && word_ch(s[i - 1])) i--;
    return i;
}

static int word_right(const char *s, int i) {
    while (s[i] && !word_ch(s[i])) i++;
    while (s[i] && word_ch(s[i])) i++;
    return i;
}

const char *clipboard_text(void) {
    const char *t = clipboard_get(), *l;
    return strncmp(t, CLIP_FILES, strlen(CLIP_FILES)) ? t : (l = strchr(t, '\n')) ? l + 1 : "";
}

int textbox(struct ui *u, struct rect r, char *buf, int size, const char *hint, int fl) {
    u64 id = ui_id(u, NULL, 0, 0) ^ value_id(u, buf);  // the same as ptr_id(u, buf)
    id |= 1;
    int font = fl & E_MONO ? F_MONO : F_REG, ev = 0, n = strlen(buf);
    float fs = fl & E_LARGE ? T.fs + 5 : T.fs, pad = fl & E_PLAIN ? 2 : 10;
    struct rect in = inset2(r, pad, 0);
    static char stars[1024];
    const char *shown = buf;
    if (fl & E_PASSWORD) {
        int k = 0;
        for (int i = 0; buf[i] && k < 1000; i++)
            if ((buf[i] & 0xC0) != 0x80) k += utf8_put(stars + k, 0x2022);
        stars[k] = 0;
        shown = stars;
    }
#define TO_SHOWN(i)                                \
    (fl & E_PASSWORD ? ({                          \
        int _k = 0;                                \
        for (int _j = 0; _j < (i); _j++)           \
            if ((buf[_j] & 0xC0) != 0x80) _k += 3; \
        _k;                                        \
    })                                             \
                     : (i))
    if (fl & E_FOCUS && !u->focus && live(u)) u->focus = id;
    NOTE("text\t%s", *buf ? shown : hint ? hint : "");
    int h = ui_hit(u, id, r);
    if (h & H_HOVER) u->cursor = CUR_TEXT;
    if (h & H_PRESS) u->focus = id;
    if (live(u)) {
        if (!u->tab_first) u->tab_first = id;
        if (u->tab_take) {
            u->focus = id;
            u->tab_take = false;
            u->tab_done = true;
            u->tb.id = 0;
        }
    }
    bool f = u->focus == id && live(u);
    if (f && u->tb.id != id) {
        u->tb.id = id;
        u->tb.cur = n;
        u->tb.sel = h & H_PRESS ? n : 0;
        u->tb.scroll = 0;
        u->tb.blink = u->t;
    }
    int cur = MIN(u->tb.cur, n), sel = MIN(u->tb.sel, n);
    float tw = text_w(font, fs, shown), off = f ? u->tb.scroll : 0;
    if (fl & (E_CENTER | E_RIGHT) && tw < in.w) off = -(in.w - tw) / (fl & E_RIGHT ? 1 : 2);
    if (f && h & (H_PRESS | H_DOWN)) {
        int at = text_at(font, fs, shown, u->mx - in.x + off);
        if (fl & E_PASSWORD) {
            int k = at / 3, i = 0;
            while (buf[i] && k) {
                i++;
                if ((buf[i] & 0xC0) != 0x80) k--;
            }
            at = i;
        }
        if (h & H_DBL) {
            sel = word_left(buf, at);
            cur = word_right(buf, at);
        } else if (h & H_PRESS) {
            cur = at;
            if (!(u->mods & M_SHIFT)) sel = at;
        } else if (fabsf(u->mx - u->press_x) > 2) cur = at;
        u->tb.blink = u->t;
    }
    if (f) {
        u->typing = true;
        if (u->key == KEY_TAB && !u->key_used && !u->tab_done && !(u->mods & (M_CTRL | M_ALT))) {
            u->key_used = true;
            u->tab_done = false;
            if (u->mods & M_SHIFT) {
                if (u->tab_last) {
                    u->focus = u->tab_last;
                    u->again = true;
                }
                u->tab_done = true;
            } else u->tab_take = true;
        } else if (u->key && !u->key_used) {
            bool ctl = u->mods & M_CTRL, sh = u->mods & M_SHIFT, used = true;
            int a = MIN(cur, sel), b = MAX(cur, sel);
            char ins[8] = "";
            const char *add = NULL;
            bool del = false;
            switch (u->key) {
            case KEY_LEFT: cur = !sh && a != b ? a : ctl ? word_left(buf, cur) : utf8_prev(buf, cur); break;
            case KEY_RIGHT: {
                u32 cp;
                cur = !sh && a != b ? b : ctl ? word_right(buf, cur) : cur + utf8_get(buf + cur, &cp);
                break;
            }
            case KEY_HOME: cur = 0; break;
            case KEY_END: cur = n; break;
            case KEY_BACKSPACE:
                if (a == b) a = ctl ? word_left(buf, cur) : utf8_prev(buf, cur);
                del = true;
                break;
            case KEY_DELETE:
                if (a == b) {
                    u32 cp;
                    b = ctl ? word_right(buf, cur) : cur + utf8_get(buf + cur, &cp);
                }
                del = true;
                break;
            case KEY_ENTER:
            case KEY_KPENTER:
                ev = 2;
                u->entered = true;
                break;
            case KEY_ESC:
                u->focus = 0;
                u->tb.id = 0;
                used = false;
                break;
            default:
                if (ctl && u->ch < 128 && tolower(u->ch) == 'a') {
                    sel = 0;
                    cur = n;
                    goto moved;
                }
                if (ctl && u->ch < 128 && (tolower(u->ch) == 'c' || tolower(u->ch) == 'x')) {
                    if (a != b && !(fl & E_PASSWORD)) clipboard_set(buf + a, b - a);
                    if (tolower(u->ch) == 'x' && a != b) del = true;
                    break;
                }
                if (ctl && u->ch < 128 && tolower(u->ch) == 'v') {
                    add = clipboard_text();
                    break;
                }
                if (u->ch >= 32 && u->ch != 127 && !(u->mods & (M_CTRL | M_ALT | M_SUPER)) &&
                    !(fl & E_NUMBER && !(u->ch < 128 && (isdigit(u->ch) || strchr(".,-", u->ch))))) {
                    ins[utf8_put(ins, fl & E_NUMBER && u->ch == ',' ? '.' : u->ch)] = 0;
                    add = ins;
                } else used = false;
            }
            if (add || del) {
                int l = 0;
                char *t = NULL;
                if (add) {
                    t = strdup(add);
                    for (char *q = t; *q; q++)
                        if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';
                    l = strlen(t);
                    int room = size - 1 - (n - (b - a));
                    if (l > room) {
                        l = MAX(room, 0);
                        while (l > 0 && (t[l] & 0xC0) == 0x80) l--;
                    }
                }
                if (l || a != b) {
                    memmove(buf + a + l, buf + b, n - b + 1);
                    if (l) memcpy(buf + a, t, l);
                    ev = 1;
                }
                cur = sel = a + l;
                free(t);
                n = strlen(buf);
            } else if (used && (u->key == KEY_LEFT || u->key == KEY_RIGHT || u->key == KEY_HOME || u->key == KEY_END) &&
                !sh)
                sel = cur;
        moved:
            if (used) {
                u->key_used = true;
                u->tb.blink = u->t;
            }
        }
        if (ev == 1 && fl & E_PASSWORD) {
            int k = 0;
            for (int i = 0; buf[i] && k < 1000; i++)
                if ((buf[i] & 0xC0) != 0x80) k += utf8_put(stars + k, 0x2022);
            stars[k] = 0;
        }
        float cx = text_wn(font, fs, shown, TO_SHOWN(cur));
        tw = text_w(font, fs, shown);
        if (tw < in.w) off = fl & (E_CENTER | E_RIGHT) ? -(in.w - tw) / (fl & E_RIGHT ? 1 : 2) : 0;
        else {
            if (cx - off > in.w - 2) off = cx - in.w + 2;
            if (cx < off) off = cx;
            off = clampf(off, 0, MAX(0, tw - in.w + 2));
        }
        u->tb.scroll = off;
        u->tb.cur = cur;
        u->tb.sel = sel;
    }
    if (!(fl & E_PLAIN)) field_face(u, r, T.rad_s, f);
    push_clip(u, inset2(r, MAX(pad - 3, 0), 1));
    float lh = line_h(font, fs), y = r.y + (r.h - lh) / 2;
    if (!n && hint)
        text_in(u->c, in, fl & E_CENTER ? A_CENTER : fl & E_RIGHT ? A_RIGHT : A_LEFT, F_REG, fs, hint, T.faint);
    if (f && cur != sel) {
        float x0 = text_wn(font, fs, shown, TO_SHOWN(MIN(cur, sel))),
              x1 = text_wn(font, fs, shown, TO_SHOWN(MAX(cur, sel)));
        round_fill(u->c, R(in.x - off + x0, y - 1, x1 - x0, lh + 2), 3, alpha(T.accent, 0.35f));
    }
    text(u->c, font, fs, in.x - off, y, shown, T.text);
    if (f) {
        double b = fmod(u->t - u->tb.blink, 1.06);
        if (b < 0.53 || headless)
            fill(u->c, R(in.x - off + text_wn(font, fs, shown, TO_SHOWN(cur)) - 0.5f, y, 1.6f, lh), T.accent);
        ui_wake(u, b < 0.53 ? 0.54 - b : 1.07 - b);
    }
    pop_clip(u);
    return ev;
#undef TO_SHOWN
}

// ---- menus and drop-down lists ------------------------------------------------------------------
enum { ROW = 30, SEP = 9, LAYER_POP = 1000 };

struct item {
    char icon[24], text[160], key[40];
    bool off, on, sep;
};

static const char *next_item(const char *p, struct item *it) {
    int l = strcspn(p, "|");
    memset(it, 0, sizeof(*it));
    char b[224];
    snprintf(b, sizeof(b), "%.*s", l, p);
    char *s = b, *co = strchr(b, ':'), *tab;
    if (!strcmp(b, "-")) it->sep = true;
    if (co) {
        bool nm = co > b;
        for (char *q = b; q < co; q++) nm = nm && (islower((u8)*q) || *q == '-' || isdigit((u8)*q));
        *co = 0;
        nm = nm && icon_exists(b);  // "09:00" has no icon
        if (!nm) *co = ':';
        else {
            snprintf(it->icon, sizeof(it->icon), "%s", b);
            s = co + 1;
        }
    }
    for (; *s == '!' || *s == '*'; s++)
        if (*s == '!') it->off = true;
        else it->on = true;
    if ((tab = strchr(s, '\t'))) {
        *tab = 0;
        snprintf(it->key, sizeof(it->key), "%s", tab + 1);
    }
    snprintf(it->text, sizeof(it->text), "%s", s);
    return p[l] ? p + l + 1 : NULL;
}

static void popup_draw(struct ui *u) {
    // its owner is gone
    struct popup *p = &u->pop;
    if (!p->items) {
        if (p->t != u->t) p->id = 0;  // in the picture that opened it, menu() may have been asked before the button
        u->again = true;
        return;
    }
    int n = 0;
    float h = 10, w = p->kind ? 150 : p->at.w;
    struct item it;
    bool icons = false;
    for (const char *s = p->items; s;) {
        s = next_item(s, &it);
        if (*it.icon) icons = true;
    }
    for (const char *s = p->items; s; n++) {
        s = next_item(s, &it);
        h += it.sep ? SEP : ROW;
        w = MAX(w,
            text_w(F_REG, T.fs, it.text) + (*it.key ? text_w(F_REG, T.fs - 1, it.key) + 26 : 0) + (icons ? 30 : 0) +
                44);
    }
    float full = h;
    h = MIN(h, u->h - 12);
    w = MIN(w, u->w - 8);
    float x = p->at.x, y = p->kind ? p->at.y : p->at.y + p->at.h + 4;
    if (y + h > u->h - 4)
        y = p->kind ? MAX(4, p->at.y - h) : p->at.y - h - 4 > 4 ? p->at.y - h - 4 : MAX(4, u->h - h - 4);
    x = clampf(x, 4, MAX(4, u->w - w - 4));
    float t = P.anim ? smooth((u->t - p->t) / 0.11) : 1;
    if (t < 1) ui_wake(u, 0.016);
    struct rect r = R(x, y + (1 - t) * -6, w, h);
    u->layer = LAYER_POP;
    u->next_layer = LAYER_POP;
    u->clip = R(0, 0, u->w, u->h);
    shadow(u->c, r, T.rad, 24, 8, 0x60000000);
    round_fill(u->c, r, T.rad, T.dark ? mix(T.card, RGB(0xFFFFFF), 0.035f) : RGB(0xFFFFFF));
    round_line(u->c, r, T.rad, 1, T.dark ? 0x26FFFFFF : 0x22101828);
    if (u->wheel) {
        p->scroll = clampf(p->scroll + u->wheel * 40, 0, MAX(0, full - h));
        u->wheel = 0;
    }
    push_clip(u, inset(r, 3));
    float yy = r.y + 5 - p->scroll;
    int i = 0, chosen = -2, key = !u->key_used && u->top_layer == LAYER_POP ? u->key : 0;
    if (key == KEY_DOWN || key == KEY_UP) {
        int d = key == KEY_DOWN ? 1 : -1;
        for (int g = 0; g < n; g++) {
            p->hover = (p->hover + d + n) % n;
            const char *s = p->items;
            for (int j = 0; s && j <= p->hover; j++) s = next_item(s, &it);
            if (!it.sep && !it.off) break;
        }
        u->key_used = true;
    }
    if (key == KEY_ESC) {
        chosen = -1;
        u->key_used = true;
    }
    for (const char *s = p->items; s; i++) {
        s = next_item(s, &it);
        if (it.sep) {
            separator(u, R(r.x + 10, yy, r.w - 20, SEP));
            yy += SEP;
            continue;
        }
        struct rect q = R(r.x + 5, yy, r.w - 10, ROW);
        yy += ROW;
        u64 id = p->id + i * 2 + 2;
        if (!it.off) NOTE("item\t%s", it.text);
        int hs = it.off ? 0 : ui_hit(u, id, q);
        if (hs & H_HOVER && (u->dx || u->dy)) p->hover = i;
        bool on = p->hover == i && !it.off;
        color c = it.off ? T.faint : on && T.style != ST_SMOOTH ? T.on_accent : T.text;
        if (on) round_fill(u->c, q, T.rad_s, T.style == ST_SMOOTH ? alpha(T.accent, T.dark ? 0.32f : 0.16f) : T.accent);
        float tx = q.x + 10;
        if (icons) {
            if (*it.icon) icon(u->c, it.icon, R(tx, q.y + 6.5f, 17, 17), c);
            tx += 27;
        }
        text_in(u->c, R(tx, q.y, q.x + q.w - tx - (it.on || (!p->kind && i == p->sel) ? 26 : 6), ROW), A_LEFT, F_REG,
            T.fs, it.text, c);
        if (*it.key) text_in(u->c, R(q.x, q.y, q.w - 10, ROW), A_RIGHT, F_REG, T.fs - 1, it.key, on ? c : T.faint);
        if (it.on && *it.key && icons && !*it.icon)
            icon(u->c, "check", R(q.x + 10, q.y + 7, 16, 16), on ? c : T.accent);  // the key stands at the right
        else if (it.on || (!p->kind && i == p->sel))
            icon(u->c, "check", R(q.x + q.w - 24, q.y + 7, 16, 16), on ? c : T.accent);
        if (hs & H_CLICK || (on && (key == KEY_ENTER || key == KEY_KPENTER))) {
            chosen = i;
            if (key) u->key_used = true;
        }
    }
    pop_clip(u);
    if (u->top_layer == LAYER_POP && !p->fresh && ((u->pressed || u->rpressed) && !inside(r, u->mx, u->my)))
        chosen = -1;
    if (p->fresh && u->released && hypotf(u->mx - p->at.x, u->my - p->at.y) < 300 && p->kind) {}
    p->fresh = false;
    if (chosen != -2) {
        u->pop_result_id = p->id;
        u->pop_result = chosen;
        p->id = 0;
        u->again = true;
        u->next_layer = 0;
    }
    p->items = NULL;
}

static void popup_open(struct ui *u, u64 id, struct rect at, int kind, int sel) {
    u->pop = (struct popup){
        .id = id, .at = at, .kind = kind, .sel = sel, .hover = sel >= 0 ? sel : -1, .t = u->t, .fresh = true
    };
    u->pop_result_id = 0;
    u->active = 0;
}

// The list is drawn at the end of the picture, when the text of the caller may be gone: a copy is kept.
static void popup_items(struct ui *u, const char *items) {
    if (!u->pop_text || strcmp(u->pop_text, items)) {
        free(u->pop_text);
        u->pop_text = strdup(items);
    }
    u->pop.items = u->pop_text;
}

bool dropdown(struct ui *u, struct rect r, const char *items, int *sel) {
    u64 id = ui_id(u, NULL, 0, 0) ^ value_id(u, sel);
    id |= 1;
    NOTE("list\t%d %s", *sel, items);
    int h = ui_hit(u, id, r);
    focusable(u, id, r);
    float hv = ui_anim(u, id ^ 2, h & H_HOVER ? 1 : 0, 18);
    face(u, r, T.rad_s, 0, hv, 0);
    struct item it = { 0 };
    const char *s = items;
    for (int i = 0; s && i <= *sel; i++) s = next_item(s, &it);
    if (*sel < 0) *it.text = 0;
    float x = r.x + 10;
    if (*it.icon) {
        icon(u->c, it.icon, R(x, r.y + r.h / 2 - 8, 16, 16), T.text);
        x += 24;
    }
    text_in(u->c, R(x, r.y, r.x + r.w - x - 26, r.h), A_LEFT, F_REG, T.fs, it.text, T.text);
    icon(u->c, "chevron-down", R(r.x + r.w - 24, r.y + r.h / 2 - 7, 14, 14), T.dim);
    if ((h & H_PRESS || press_key(u, id)) && u->pop.id != id) {
        popup_open(u, id, r, 0, *sel);
        u->again = true;
    }
    if (u->pop.id == id) {
        popup_items(u, items);
        u->pop.at = r;
    }
    if (u->pop_result_id == id) {
        u->pop_result_id = 0;
        if (u->pop_result >= 0 && u->pop_result != *sel) {
            *sel = u->pop_result;
            return true;
        }
    }
    return false;
}

void menu_measure(const char *items, float *w, float *h) {  // the size a context menu will have
    struct item it;
    bool icons = false;
    *w = 150;
    *h = 10;
    for (const char *s = items; s;) {
        s = next_item(s, &it);
        if (*it.icon) icons = true;
    }
    for (const char *s = items; s;) {
        s = next_item(s, &it);
        *h += it.sep ? SEP : ROW;
        *w = MAX(*w,
            text_w(F_REG, T.fs, it.text) + (*it.key ? text_w(F_REG, T.fs - 1, it.key) + 26 : 0) + (icons ? 30 : 0) +
                44);
    }
}

void menu_open_at(struct ui *u, const void *idp, float x, float y) {
    popup_open(u, (u64)(uintptr_t)idp * 0x9E3779B97F4A7C15ull | 1, R(x, y, 0, 0), 1, -1);
    u->again = true;
}

void menu_open(struct ui *u, const void *idp) {
    popup_open(u, (u64)(uintptr_t)idp * 0x9E3779B97F4A7C15ull | 1, R(u->mx, u->my, 0, 0), 1, -1);
    u->again = true;
}

int menu(struct ui *u, const void *idp, const char *items) {
    u64 id = (u64)(uintptr_t)idp * 0x9E3779B97F4A7C15ull | 1;
    if (u->pop.id == id) popup_items(u, items);
    if (u->pop_result_id == id) {
        u->pop_result_id = 0;
        return u->pop_result;
    }
    return -1;
}

int menu_button(struct ui *u, struct rect r, const char *name, const char *items) {
    u64 id = (u64)(uintptr_t)name * 0x9E3779B97F4A7C15ull | 1;
    r = inset2(r, 0, MAX(0, (r.h - 28) / 2));
    if (button(u, r, name, B_SMALL | (u->pop.id == id ? B_ON : B_GHOST))) menu_open_at(u, name, r.x, r.y + r.h + 3);
    return menu(u, name, items);
}

// ---- scrolling ----------------------------------------------------------------------------------
struct rect scroll_begin(struct ui *u, struct rect r, struct scroll *s) {
    float max = MAX(0, s->h - r.h);
    s->to = clampf(s->to, 0, max);
    if (P.anim && fabsf(s->to - s->y) > 0.5f && !headless) {
        s->y += (s->to - s->y) * 0.28f;
        ui_wake(u, 0.016);
    } else s->y = s->to;
    s->y = clampf(s->y, 0, max);
    push_clip(u, r);
    return R(r.x, r.y - floorf(s->y + 0.5f), r.w, s->h);
}

void scroll_end(struct ui *u, struct rect r, struct scroll *s, float content) {
    bool over = live(u) && inside(r, u->mx, u->my) && inside(u->clip, u->mx, u->my);
    if (over && u->wheel) {
        s->to += u->wheel * 64;
        u->wheel = 0;
        u->again = true;
    }
    pop_clip(u);
    if (s->h != content) {
        s->h = content;
        u->again = true;
    }
    float max = content - r.h;
    if (max <= 0) {
        s->to = s->y = 0;
        return;
    }
    s->to = clampf(s->to, 0, max);
    if (live(u) && !u->was_typing && !u->key_used && !(u->mods & 15) && inside(r, u->mx, u->my)) {
        int k = u->key;
        float d = k == KEY_PGDN ? r.h * 0.9f
            : k == KEY_PGUP     ? -r.h * 0.9f
            : k == KEY_END      ? 1e9f
            : k == KEY_HOME     ? -1e9f
                                : 0;
        if (d) {
            s->to = clampf(s->to + d, 0, max);
            u->key_used = true;
            u->again = true;
        }
    }
    float h = MAX(28, r.h * r.h / content), y = r.y + (r.h - h) * (s->y / max);
    struct rect tr = R(r.x + r.w - 11, r.y, 11, r.h);
    u64 id = ui_id(u, NULL, 0, 0) ^ (u64)(uintptr_t)s;
    id |= 1;
    NOTE("scrollbar\t");
    int st = ui_hit(u, id, tr);
    if (st & H_PRESS) {
        if (u->my < y || u->my > y + h) {
            s->to = clampf((u->my - r.y - h / 2) / (r.h - h), 0, 1) * max;
            s->y = s->to;
            y = r.y + (r.h - h) * (s->y / max);
        }
        s->drag = u->my - y;
    }
    if (st & H_DOWN) {
        s->to = s->y = clampf((u->my - s->drag - r.y) / (r.h - h), 0, 1) * max;
        y = r.y + (r.h - h) * (s->y / max);
        u->again |= u->dy != 0;
    }
    float w = ui_anim(u, id, st & (H_HOVER | H_DOWN) ? 7 : 4, 14), a = over || st ? 0.45f : 0.22f;
    round_fill(u->c, R(r.x + r.w - w - 2, y + 2, w, h - 4), T.style == ST_CLASSIC ? 0 : w / 2,
        alpha(T.dim, st & H_DOWN ? 0.8f : a));
}

// ---- dialogs ------------------------------------------------------------------------------------
struct rect modal(struct ui *u, float w, float h, const char *title) {
    u->layer++;
    u->next_layer = MAX(u->next_layer, u->layer);
    u->clip = R(0, 0, u->w, u->h);
    u->c->clip = (struct box){ 0, 0, u->c->w, u->c->h };
    fill(u->c, R(0, 0, u->w, u->h), T.dark ? 0x90000000 : 0x60101828);
    w = MIN(w, u->w - 16);
    h = MIN(h, u->h - 16);
    struct rect r = center(R(0, 0, u->w, u->h), w, h);
    u->corner[MIN(u->layer, 7)].x = r.x;
    u->corner[MIN(u->layer, 7)].y = r.y;
    shadow(u->c, r, T.rad + 2, 36, 12, 0x80000000);
    round_fill(u->c, r, T.rad + 2, T.card);
    round_line(u->c, r, T.rad + 2, 1, T.dark ? 0x24FFFFFF : 0x1A101828);
    NOTE("dialog\t%s", title ? title : "");
    ui_hit(u, ui_id(u, "modal", 0, u->layer), r);
    struct rect q = inset(r, 20);
    if (title) {
        text_in(u->c, cut_top(&q, 26), A_LEFT, F_BOLD, T.fs + 3, title, T.text);
        cut_top(&q, 10);
    }
    return q;
}

void modal_end(struct ui *u) { u->layer--; }

struct rect popover(struct ui *u, struct rect at, float w, float h, bool *open) {
    int below = u->layer++;
    u->next_layer = MAX(u->next_layer, u->layer);
    u->clip = R(0, 0, u->w, u->h);
    u->c->clip = (struct box){ 0, 0, u->c->w, u->c->h };
    w = MIN(w, u->w - 12);
    float x = clampf(at.x + at.w / 2 - w / 2, 6, u->w - w - 6), y = at.y + at.h + 6;
    h = MIN(h, u->h - y - 6);
    struct rect r = R(x, y, w, h);
    u->corner[MIN(u->layer, 7)].x = r.x;
    u->corner[MIN(u->layer, 7)].y = r.y;
    shadow(u->c, r, T.rad + 2, 28, 10, 0x70000000);
    round_fill(u->c, r, T.rad + 2, T.dark ? mix(T.card, RGB(0xFFFFFF), 0.035f) : RGB(0xFFFFFF));
    round_line(u->c, r, T.rad + 2, 1, T.dark ? 0x26FFFFFF : 0x22101828);
    NOTE("popover\t");
    ui_hit(u, ui_id(u, "popover", 0, u->layer), r);
    if (u->top_layer == u->layer && ((u->pressed || u->rpressed) && !inside(r, u->mx, u->my))) {
        *open = false;
        u->again = true;
    }
    if (ui_key(u, 0, KEY_ESC)) {
        *open = false;
        u->again = true;
    }
    (void)below;
    return inset(r, 14);
}

void popover_end(struct ui *u) { u->layer--; }

static int yes_no(struct ui *u, struct rect *q, const char *yes, const char *no, int fl) {
    struct rect b = cut_bottom(q, 34);
    float wy = MAX(90, text_w(F_BOLD, T.fs, yes) + 30), wn = no ? MAX(90, text_w(F_MED, T.fs, no) + 30) : 0;
    int r = 0;
    if (button(u, cut_right(&b, wy), yes, fl & B_DANGER ? B_DANGER : B_PRIMARY)) r = 1;
    cut_right(&b, 10);
    if (no && button(u, cut_right(&b, wn), no, 0)) r = 2;
    if (!u->key_used && live(u) && u->key == KEY_ESC) {
        r = 2;
        u->key_used = true;
    }
    if (!u->key_used && live(u) && !(fl & B_DANGER) && (u->key == KEY_ENTER || u->key == KEY_KPENTER)) {
        r = 1;
        u->key_used = true;
    }
    return r;
}

int confirm(struct ui *u, const char *title, const char *txt, const char *yes, const char *no, int fl) {
    float w = 420, th = text_wrap(NULL, R(0, 0, MIN(w, u->w - 16) - 40, 1e6), 0, F_REG, T.fs, txt, 0);
    struct rect q = modal(u, w, th + 40 + 36 + 34 + 20, title);
    struct rect t = q;
    int r = yes_no(u, &q, yes, no, fl);
    text_wrap(u->c, R(t.x, t.y, t.w, th + 4), 0, F_REG, T.fs, txt, T.dim);
    if (!r && !u->key_used && live(u) && (u->key == KEY_ENTER || u->key == KEY_KPENTER)) {
        r = 1;
        u->key_used = true;
    }
    modal_end(u);
    if (r) u->again = true;
    return r;
}

int ask_text(struct ui *u, const char *title, const char *hint, char *buf, int size, const char *yes) {
    struct rect q = modal(u, 420, 168, title);
    int e = textbox(u, cut_top(&q, 36), buf, size, hint, E_FOCUS), r = yes_no(u, &q, yes, "Cancel", 0);
    modal_end(u);
    if (e == 2) r = 1;
    if (r) {
        u->again = true;
        u->focus = 0;
    }
    return r;
}

struct dent {
    char *name;
    bool dir;
    off_t size;
    time_t mtime;
};

static int by_name(const void *a, const void *b) {
    const struct dent *x = a, *y = b;
    return x->dir != y->dir ? y->dir - x->dir : strcasecmp(x->name, y->name);
}

static void pick_load(struct picker *p) {
    for (int i = 0; i < p->n; i++) free(p->e[i].name);
    p->n = 0;
    p->sel = -1;
    p->loaded = true;
    p->sc = (struct scroll){ 0 };
    if (!*p->dir || access(p->dir, X_OK)) snprintf(p->dir, sizeof(p->dir), "%s", home_dir());
    DIR *d = opendir(p->dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.' && !P.show_hidden) continue;
        char t[PATH_MAX + 300];
        struct stat st;
        snprintf(t, sizeof(t), "%s/%s", p->dir, e->d_name);
        if (stat(t, &st)) continue;
        bool dir = S_ISDIR(st.st_mode);
        if (!dir && (p->dirs || (p->exts && !ext_in(e->d_name, p->exts)))) continue;
        p->e = realloc(p->e, (p->n + 1) * sizeof(*p->e));
        p->e[p->n++] = (struct dent){ strdup(e->d_name), dir, st.st_size, st.st_mtime };
    }
    if (d) closedir(d);
    if (p->n) qsort(p->e, p->n, sizeof(*p->e), by_name);
}

static void pick_go(struct picker *p, const char *to) {
    char t[PATH_MAX];
    if (!strcmp(to, "..")) {
        char *s = strrchr(p->dir, '/');
        if (s) {
            if (s == p->dir) s++;
            *s = 0;
        }
    } else if (*to == '/') snprintf(p->dir, sizeof(p->dir), "%s", to);
    else {
        snprintf(t, sizeof(t), "%s/%s", strcmp(p->dir, "/") ? p->dir : "", to);
        snprintf(p->dir, sizeof(p->dir), "%s", t);
    }
    p->loaded = false;
}

bool filepick(struct ui *u, struct picker *p) {
    if (!p->open) {
        p->loaded = false;
        return false;
    }
    bool keys = p->loaded && !p->save, enter = false;  // not the key that opened it
    if (!p->loaded) pick_load(p);
    struct rect q = modal(u, 660, 470,
                    p->title      ? p->title
                        : p->save ? "Save as"
                        : p->dirs ? "Choose a folder"
                                  : "Open"),
                side = cut_left(&q, 130), top;
    cut_left(&q, 14);
    bool done = false;
    static const struct {
        const char *n, *i, *d;
    } PL[] = { { "Home", "home", "" }, { "Desktop", "display", "/Desktop" }, { "Documents", "file-text", "/Documents" },
        { "Downloads", "download", "/Downloads" }, { "Pictures", "image", "/Pictures" }, { "Music", "music", "/Music" },
        { "Videos", "video", "/Videos" }, { "Computer", "disk", "/" }, { "Drives", "usb", "/run/media" } };
    for (int i = 0; i < LEN(PL); i++) {
        char d[PATH_MAX];
        if (i >= 7) snprintf(d, sizeof(d), "%s", PL[i].d);
        else snprintf(d, sizeof(d), "%s%s", home_dir(), PL[i].d);
        if (access(d, F_OK)) continue;
        if (button(u, cut_top(&side, 30), sfmt("%s|%s", PL[i].i, PL[i].n),
                B_GHOST | B_LEFT | (!strcmp(d, p->dir) ? B_ON : 0)))
            pick_go(p, d);
        cut_top(&side, 2);
    }
    top = cut_top(&q, 32);
    if (icon_button(u, cut_left(&top, 32), "arrow-up", "Parent folder", 0)) pick_go(p, "..");
    cut_left(&top, 6);
    if (p->save || p->dirs) {
        if (icon_button(u, cut_right(&top, 32), "folder-plus", "New folder", 0)) {
            char t[PATH_MAX + 32];
            for (int i = 1; i < 100; i++) {
                snprintf(t, sizeof(t), i > 1 ? "%s/New folder %d" : "%s/New folder", p->dir, i);
                if (!mkdir(t, 0755)) break;
                if (errno != EEXIST) break;
            }
            p->loaded = false;
        }
    }
    text_in(u->c, top, A_LEFT, F_MED, T.fs, p->dir, T.text);
    cut_top(&q, 8);
    struct rect bot = cut_bottom(&q, 34);
    cut_bottom(&q, 12);
    if (p->save) {
        struct rect nb = cut_bottom(&q, 34);
        cut_bottom(&q, 10);
        if (textbox(u, nb, p->name, sizeof(p->name), "File name", E_FOCUS) == 2) done = *p->name;
    }
    round_line(u->c, q, T.rad_s, 1, T.line);
    struct rect in = inset(q, 4);
    int go = -1, step = !keys || !p->n ? 0 : ui_key(u, 0, KEY_DOWN) ? 1 : ui_key(u, 0, KEY_UP) ? -1 : 0;
    if (step) {
        p->sel = p->sel < 0 ? step > 0 ? 0 : p->n - 1 : CLAMP(p->sel + step, 0, p->n - 1);
        p->sc.to = clampf(p->sc.to, p->sel * 30 + 30 - in.h, p->sel * 30);
    }
    if (keys && (p->dirs || p->sel >= 0)) enter = ui_key(u, 0, KEY_ENTER);
    struct rect l = scroll_begin(u, in, &p->sc);
    for (int i = 0; p->loaded && i < p->n; i++) {
        struct rect r = R(l.x, l.y + i * 30, l.w - 12, 30);
        if (r.y > in.y + in.h || r.y + 30 < in.y) continue;
        int h = list_row(u, r, p->e[i].name, i == p->sel);
        if (h & H_PRESS) {
            p->sel = i;
            if (p->save && !p->e[i].dir) snprintf(p->name, sizeof(p->name), "%s", p->e[i].name);
        }
        if (h & H_DBL) go = i;
        file_icon(u->c, p->e[i].name, p->e[i].dir, R(r.x + 6, r.y + 4, 22, 22));
        text_in(u->c, R(r.x + 36, r.y, r.w - 130, 30), A_LEFT, F_REG, T.fs, p->e[i].name, T.text);
        if (!p->e[i].dir)
            text_in(u->c, R(r.x, r.y, r.w - 10, 30), A_RIGHT, F_REG, T.fs - 1.5f, size_str(p->e[i].size), T.dim);
    }
    if (p->loaded && !p->n)
        text_in(u->c, in, A_CENTER, F_REG, T.fs, p->exts ? "No matching files here" : "This folder is empty", T.faint);
    scroll_end(u, in, &p->sc, p->n * 30);
    if (button(u, cut_right(&bot, 100),
            p->save       ? "Save"
                : p->dirs ? "Choose"
                          : "Open",
            B_PRIMARY | ((p->save ? !*p->name : !p->dirs && p->sel < 0) ? B_OFF : 0)) ||
        enter) {
        if (p->save) done = true;
        else if (p->dirs) {
            if (p->sel >= 0) pick_go(p, p->e[p->sel].name);
            snprintf(p->path, sizeof(p->path), "%s", p->dir);
            p->open = false;
            modal_end(u);
            u->again = true;
            return true;
        } else go = p->sel;
    }
    cut_right(&bot, 10);
    if (button(u, cut_right(&bot, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) p->open = false;
    if (p->save && p->kinds) {  // the end of the name decides about the kind of the file; it can be chosen here
        static int sel;
        char t[800], ext[24][8];
        int n = 0, k = 0;
        const char *e = file_ext(p->name);
        for (const char *s = p->kinds; *s && n < LEN(ext); n++) {
            int l = strcspn(s, " "), m = strcspn(s, "|");
            snprintf(ext[n], sizeof(ext[n]), "%.*s", l, s);
            if (!strcasecmp(ext[n], e)) sel = n;
            k += snprintf(
                t + k, sizeof(t) - k, "%s%.*s (.%s)", n ? "|" : "", MAX(m - l - 1, 0), s + MIN(l + 1, m), ext[n]);
            s += m + (s[m] != 0);
        }
        sel = CLAMP(sel, 0, n - 1);
        cut_right(&bot, 12);
        if (dropdown(u, cut_left(&bot, MIN(bot.w, 290)), t, &sel)) {
            char *d = strrchr(p->name, '.');
            if (d && d > p->name && ext_in(p->name, "docx odt rtf epub pdf html htm md txt xlsx ods csv tsv pptx odp"))
                *d = 0;
            snprintf(p->name + strlen(p->name), sizeof(p->name) - strlen(p->name), ".%s", ext[sel]);
            u->again = true;
        }
    }
    if (go >= 0) {
        if (p->e[go].dir) pick_go(p, p->e[go].name);
        else {
            snprintf(p->name, sizeof(p->name), "%s", p->e[go].name);
            done = true;
        }
    }
    modal_end(u);
    if (!p->open) {
        u->again = true;
        return false;
    }
    if (!done) return false;
    snprintf(p->path, sizeof(p->path), *p->name == '/' ? "%s%s" : "%s/%s",
        *p->name == '/'           ? ""
            : strcmp(p->dir, "/") ? p->dir
                                  : "",
        p->name);
    if (p->save && p->exts && !*file_ext(p->path)) {
        int l2 = strcspn(p->exts, " ");
        snprintf(p->path + strlen(p->path), sizeof(p->path) - strlen(p->path), ".%.*s", l2, p->exts);
    }
    p->open = false;
    u->again = true;
    return true;
}

// ---- running frames -----------------------------------------------------------------------------
void evq_push(struct evq *q, struct ev e) {
    struct ev *l = q->n ? &q->e[q->n - 1] : NULL;
    if (l && e.type == S_MOTION && l->type == S_MOTION) {
        *l = e;
        return;
    }
    if (l && e.type == S_WHEEL && l->type == S_WHEEL) {
        l->y += e.y;
        l->x += e.x;
        return;
    }
    if (q->n == q->cap) {
        q->cap = q->cap * 2 + 16;
        q->e = realloc(q->e, q->cap * sizeof(*q->e));
    }
    q->e[q->n++] = e;
}

void ui_apply(struct ui *u, const struct ev *e) {
    switch (e->type) {
    case S_MOTION:
        u->dx = u->mx < -50 ? 0 : e->x - u->mx;
        u->dy = u->my < -50 ? 0 : e->y - u->my;
        u->mx = e->x;
        u->my = e->y;
        u->mods = e->c;
        break;
    case S_BUTTON:
        u->mx = e->x;
        u->my = e->y;
        u->mods = e->c;
        if (e->a == 1) {
            u->pressed = e->b;
            u->released = !e->b;
            u->down = e->b;
            u->dbl = e->b && e->d;
        } else if (e->b) {
            if (e->a == 2) u->rpressed = true;
            else u->mpressed = true;
        }
        break;
    case S_WHEEL:
        u->wheel = e->y;
        u->wheel_x = e->x;
        u->mods = e->c;
        break;
    case S_LEAVE:
        if (!u->down) u->mx = u->my = -100;
        break;
    case S_KEY:
        u->key = e->a | KEY_NAMED;
        u->mods = e->b;
        u->ch = e->c;
        u->repeat = e->d;
        break;
    case S_DROP:
        u->dropped = e->data;
        u->mx = e->x;
        u->my = e->y;
        break;
    }
}

static bool run_one(struct ui *u, struct canvas *c, color bg, void (*frame)(struct ui *, void *), void *data,
    bool (*after)(void *), void *arg) {
    bool again;
    int n = 0;
    struct box all = { 0, 0, c->w, c->h };
    do {
        c->clip = all;
        c->ox = c->oy = 0;
        ui_begin(u, c, c->w / c->s, c->h / c->s);
        clear(c, bg);
        frame(u, data);
        c->clip = all;
        again = ui_end(u);
        if (after && !after(arg)) return false;
    } while (again && ++n < 6);
    if (again) ui_wake(u, 0.02);
    memset(u->tapped, 0, sizeof(u->tapped));
    return true;
}

void ui_run(struct ui *u, struct canvas *c, color bg, struct evq *q, void (*frame)(struct ui *, void *), void *data,
    bool (*after)(void *), void *arg) {
    if (!q->n) {
        run_one(u, c, bg, frame, data, after, arg);
        return;
    }
    struct ev *e = q->e;
    int n = q->n;
    bool go = true;
    memset(q, 0, sizeof(*q));
    for (int i = 0; i < n; i++) {
        // a press needs to know what is under the pointer
        if (go && e[i].type == S_BUTTON && e[i].b && (e[i].x != u->mx || e[i].y != u->my)) {
            ui_apply(u, &(struct ev){ .type = S_MOTION, .x = e[i].x, .y = e[i].y, .c = e[i].c });
            go = run_one(u, c, bg, frame, data, after, arg);
        }
        if (go) {
            ui_apply(u, &e[i]);
            go = run_one(u, c, bg, frame, data, after, arg);
        }
        u->dropped = NULL;
        free(e[i].data);
    }
    free(e);
}

bool key_parse(const char *s, int *code, int *mods, u32 *ch) {
    static const struct {
        const char *n;
        int k;
    } KN[] = { { "esc", KEY_ESC }, { "enter", KEY_ENTER }, { "tab", KEY_TAB }, { "backspace", KEY_BACKSPACE },
        { "delete", KEY_DELETE }, { "insert", KEY_INSERT }, { "left", KEY_LEFT }, { "right", KEY_RIGHT },
        { "up", KEY_UP }, { "down", KEY_DOWN }, { "home", KEY_HOME }, { "end", KEY_END }, { "pgup", KEY_PGUP },
        { "pgdn", KEY_PGDN }, { "space", KEY_SPACE }, { "print", KEY_PRINT }, { "f1", KEY_F1 }, { "f2", KEY_F2 },
        { "f3", KEY_F3 }, { "f4", KEY_F4 }, { "f5", KEY_F5 }, { "f6", KEY_F6 }, { "f7", KEY_F7 }, { "f8", KEY_F8 },
        { "f9", KEY_F9 }, { "f10", KEY_F10 }, { "f11", KEY_F11 }, { "f12", KEY_F12 }, { "super", 125 }, { "mute", 113 },
        { "quieter", 114 }, { "louder", 115 }, { "capslock", 58 }, { "darker", 224 }, { "brighter", 225 },
        { "play", 164 }, { "next", 163 }, { "prev", 165 } };
    static const char row[] = "..1234567890-=..qwertyuiop[]..asdfghjkl;'`.\\zxcvbnm,./";
    char b[128], *sv;
    snprintf(b, sizeof(b), "%s", s);
    *code = 0;
    *mods = 0;
    *ch = 0;
    for (char *p = strtok_r(b, "+", &sv); p; p = strtok_r(NULL, "+", &sv)) {
        if (!strcmp(p, "ctrl")) *mods |= M_CTRL;
        else if (!strcmp(p, "shift")) *mods |= M_SHIFT;
        else if (!strcmp(p, "alt")) *mods |= M_ALT;
        else if (!strcmp(p, "super") && *sv) *mods |= M_SUPER;
        else {
            for (int i = 0; i < LEN(KN); i++)
                if (!strcmp(KN[i].n, p)) *code = KN[i].k & 255;
            if (*code == 57) *ch = ' ';
            if (!*code && !p[1]) {
                *ch = *mods & M_SHIFT ? toupper(*p) : *p;
                for (int i = 2; row[i]; i++)
                    if (row[i] == *p && row[i] != '.') *code = i;
                if (*p == '.') *code = 52;
                if (!*code) *code = 86;
            }
        }
    }
    return *code != 0;
}
