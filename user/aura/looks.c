// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures that the desktop and the previews in the Settings app share: window buttons and splash screens.
#include "aura.h"

const float DECO_W[] = { 34, 24, 46, 30, 32, 26 };

void deco_button(struct canvas *c, struct rect r, int k, bool f, bool h, bool dn, bool maximized) {
    color ink = f ? T.text : T.faint;
    const char *g = k == 3 ? "close" : k == 2 ? (maximized ? "restore" : "maximize") : "minus";
    switch (CLAMP(P.deco, 0, 5)) {
    case 0: {
        struct rect q = center(r, 28, 28);
        if (h) round_fill(c, q, 8, k == 3 ? (dn ? mix(T.bad, RGB(0), 0.2f) : T.bad) : dn ? T.press : T.hover);
        icon(c, g, center(r, 15, 15), h && k == 3 ? RGB(0xFFFFFF) : ink);
        break;
    }
    case 1: {
        color b = !f && !h ? (T.dark ? RGB(0x4A4F5E) : RGB(0xC4C9D4))
            : k == 3       ? RGB(0xFF5F57)
            : k == 2       ? RGB(0x2BC840)
                           : RGB(0xFEBC2E);
        disc(c, r.x + r.w / 2, r.y + r.h / 2, 7, dn ? mix(b, RGB(0), 0.25f) : b);
        if (h) icon(c, k == 2 ? "plus" : g, center(r, 10, 10), 0xB0000000);
        break;
    }
    case 2:
        if (h) fill(c, r, k == 3 ? RGB(dn ? 0xB3202C : 0xE0323F) : dn ? T.press : T.hover);
        icon(c, g, center(r, 15, 15), h && k == 3 ? RGB(0xFFFFFF) : ink);
        break;
    case 3: icon(c, g, center(r, 14, 14), h ? (k == 3 ? T.bad : T.accent) : ink); break;
    case 4: {
        struct rect q = center(r, h ? 24 : 20, h ? 9 : 6);
        color b = !f && !h ? T.faint : k == 3 ? T.bad : k == 2 ? T.good : T.warn;
        round_fill(c, q, 4.5f, dn ? mix(b, RGB(0), 0.25f) : b);
        break;
    }
    case 5: {
        struct rect q = center(r, 22, 20);
        fill(c, q, T.bg);
        color hi = T.dark ? 0x50FFFFFF : RGB(0xFFFFFF), lo = 0x90000000;
        if (dn) {
            color t = hi;
            hi = lo;
            lo = t;
        }
        float p = 1 / c->s;
        fill(c, R(q.x, q.y, q.w, p), hi);
        fill(c, R(q.x, q.y, p, q.h), hi);
        fill(c, R(q.x, q.y + q.h - p, q.w, p), lo);
        fill(c, R(q.x + q.w - p, q.y, p, q.h), lo);
        icon(c, g, center(r, 13, 13), T.text);
        break;
    }
    }
}

void splash_draw(struct canvas *c, float w, float h, int style, float t, float end) {
    float cx = w / 2, cy = h / 2, k = MIN(1, h / 420);
    fill(c, R(0, 0, w, h), RGB(0x0B0C14));
    float a = smooth(t / 0.35f);
    struct rect l = R(cx - 52 * k, cy - (70 + (style == 3 ? (1 - a) * 40 : 0)) * k, 104 * k, 104 * k);
    if (style == 1) {
        float z = 1 + 0.06f * sinf(t * 7), q = fmodf(t, 1);
        l = center(l, 104 * k * z, 104 * k * z);
        disc(c, cx, cy - 18 * k, (90 + 40 * q) * k, alpha(T.accent, 0.20f * (1 - q)));
    }
    logo(c, l, alpha(T.accent, a), alpha(RGB(0x22D3EE), a));
    if (style == 0)
        for (int i = 0; i < 6; i++) {
            float q = t * 5 - i * 0.28f;
            disc(c, cx + cosf(q) * 26 * k, cy + (96 + sinf(q) * 26) * k, (3.8f - i * 0.45f) * k,
                alpha(RGB(0xFFFFFF), a * (1 - i * 0.14f)));
        }
    else if (style == 2)
        for (int i = 0; i < 5; i++) {
            float q = 10 + 16 * (0.5f + 0.5f * sinf(t * 9 - i * 0.7f));
            round_fill(c, R(cx + (i * 14 - 32) * k, cy + (96 - q / 2) * k, 7 * k, q * k), 3.5f * k,
                alpha(mix(T.accent, RGB(0x22D3EE), i / 4.0f), a));
        }
    else if (style == 3) {
        struct rect b = R(cx - 90 * k, cy + 92 * k, 180 * k, 5 * k);
        round_fill(c, b, 2.5f * k, 0x28FFFFFF);
        b.w *= smooth(t / end);
        round_fill(c, b, 2.5f * k, T.accent);
    }
}
