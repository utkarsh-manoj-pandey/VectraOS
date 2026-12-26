// SPDX-License-Identifier: GPL-3.0-or-later
// Mouse pointers, drawn from shapes for every size and theme.
#include "aura.h"

struct look {
    color fill, line;
    float width;
    bool shadow, sharp, glow;
};

static struct look look_of(const char *t) {
    color w = RGB(0xFFFFFF), k = RGB(0x12141B);
    if (!strcmp(t, "Aura Light")) return (struct look){ w, k, 1.4f, true, false, false };
    if (!strcmp(t, "Classic")) return (struct look){ w, RGB(0), 1.1f, false, true, false };
    if (!strcmp(t, "Accent")) return (struct look){ T.accent, w, 1.7f, true, false, false };
    if (!strcmp(t, "Neon")) return (struct look){ RGB(0x0B0B14), T.accent, 1.8f, false, false, true };
    if (!strcmp(t, "Round")) return (struct look){ T.accent, w, 2.2f, true, false, false };
    return (struct look){ k, w, 1.6f, true, false, false };
}

// one filled shape with an outline around it
static void part(struct canvas *c, const struct look *l, const char *d, float grow) {
    if (grow > 0) {
        p_begin(c);
        p_svg(d, 0, 0, 1);
        p_stroke(grow * 2, l->line);
        p_begin(c);
        p_svg(d, 0, 0, 1);
        p_fill(l->line);
    } else {
        p_begin(c);
        p_svg(d, 0, 0, 1);
        p_fill(l->fill);
    }
}

static void bars(struct canvas *c, const struct look *l, const float *q, int n, float w) {
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++)
            line(c, q[i * 4], q[i * 4 + 1], q[i * 4 + 2], q[i * 4 + 3], pass ? w : w + l->width * 2,
                pass ? l->fill : l->line);
}

static void arrows(struct canvas *c, const struct look *l, float angle) {  // double arrow through the middle
    static const float s[5][4] = { { -8.5f, 0, 8.5f, 0 }, { -8.5f, 0, -5, -3.5f }, { -8.5f, 0, -5, 3.5f },
        { 8.5f, 0, 5, -3.5f }, { 8.5f, 0, 5, 3.5f } };
    float q[20], x = cosf(angle), y = sinf(angle);
    for (int i = 0; i < 5; i++) {
        q[i * 4] = 12 + s[i][0] * x - s[i][1] * y;
        q[i * 4 + 1] = 12 + s[i][0] * y + s[i][1] * x;
        q[i * 4 + 2] = 12 + s[i][2] * x - s[i][3] * y;
        q[i * 4 + 3] = 12 + s[i][2] * y + s[i][3] * x;
    }
    bars(c, l, q, 5, 1.9f);
}

struct image *cursor_draw(int shape, const char *theme, float size, float phase, int *hx, int *hy) {
    struct look l = look_of(theme);
    float s = size / 24;
    int px = (int)ceilf(size * 1.45f);
    struct image *m = image_new(px, px);
    if (!m) return NULL;
    memset(m->px, 0, (size_t)px * px * 4);
    struct canvas c = image_canvas(m, s);
    c.ox = c.oy = 3;
    float ax = 3, ay = 2;
    bool round_ = !strcmp(theme, "Round");
    static const char ARROW
        [] = "M3 2L3 19.2L7.4 15.3L10.3 21.7L13.2 20.4L10.300 14.1L16.400 14.1Z",
   SHARP[] = "M3 2L3 18.500L6.900 14.800L9.500 21L12.200 19.900L9.600 13.800L15 13.800Z",
   SOFT[] =
        "M3.600 3.300C3.100 2 4.200 1.400 5.200 2L17.400 9.800C18.800 10.800 18.200 12.300 16.800 12.500L11.600 13.300L8.900 18.200C8.200 19.500 6.500 19.200 6.200 17.800Z";
    static const char HAND[] =
        "M8.200 3.400a1.700 1.700 0 0 1 3.400 0V9.300a1.550 1.550 0 0 1 3 .5v.5a1.500 1.500 0 0 1 2.900.7v.5a1.450 1.450 0 0 1 2.800.6V16c0 4-2.500 6.300-6.200 6.300c-3 0-4.700-1-6.200-3.200L4.300 14.300a1.600 1.600 0 0 1 2.500-1.900l1.400 1.500Z";
    if (l.shadow && (shape == CUR_ARROW || shape == CUR_HAND)) {
        c.oy += 1;
        p_begin(&c);
        p_svg(shape == CUR_HAND ? HAND : round_ ? SOFT : ARROW, 0, 0, 1);
        p_stroke(l.width * 2 + 1.5f, 0x38000000);
        c.oy -= 1;
    }
    switch (shape) {
    case CUR_TEXT: {
        float q[] = { 12, 4, 12, 20, 9.500f, 4, 14.500f, 4, 9.500f, 20, 14.500f, 20 };
        bars(&c, &l, q, 3, 1.5f);
        ax = 12;
        ay = 12;
        break;
    }
    case CUR_HAND:
        if (l.glow) part(&c, &(struct look){ .line = alpha(l.line, 0.25f) }, HAND, 3);
        part(&c, &l, HAND, l.width);
        part(&c, &l, HAND, 0);
        line(&c, 11.600f, 9.500f, 11.600f, 13, 0.8f, alpha(l.line, 0.7f));
        line(&c, 14.600f, 10.400f, 14.600f, 13, 0.8f, alpha(l.line, 0.7f));
        line(&c, 17.500f, 11.300f, 17.500f, 13.200f, 0.8f, alpha(l.line, 0.7f));
        ax = 10;
        ay = 2;
        break;
    case CUR_WAIT:
        disc(&c, 12, 12, 9.500f, alpha(l.fill, 0.85f));
        ring(&c, 12, 12, 9, 1.2f, l.line);
        arc(&c, 12, 12, 5.500f, phase, phase + 4.2f, 2.2f, l.fill == T.accent ? l.line : T.accent);
        ax = ay = 12;
        break;
    case CUR_MOVE: {
        float q[] = { 12, 3.500f, 12, 20.500f, 12, 3.500f, 9, 6.500f, 12, 3.500f, 15, 6.500f, 12, 20.500f, 9, 17.500f,
            12, 20.500f, 15, 17.500f, 3.500f, 12, 20.500f, 12, 3.500f, 12, 6.500f, 9, 3.500f, 12, 6.500f, 15, 20.500f,
            12, 17.500f, 9, 20.500f, 12, 17.500f, 15 };
        bars(&c, &l, q, 10, 1.7f);
    }
        ax = ay = 12;
        break;
    case CUR_EW:
        arrows(&c, &l, 0);
        ax = ay = 12;
        break;
    case CUR_NS:
        arrows(&c, &l, (float)M_PI / 2);
        ax = ay = 12;
        break;
    case CUR_NWSE:
        arrows(&c, &l, (float)M_PI / 4);
        ax = ay = 12;
        break;
    case CUR_NESW:
        arrows(&c, &l, -(float)M_PI / 4);
        ax = ay = 12;
        break;
    case CUR_CROSS: {
        float q[] = { 12, 3, 12, 10, 12, 14, 12, 21, 3, 12, 10, 12, 14, 12, 21, 12 };
        bars(&c, &l, q, 4, 1.4f);
        ax = ay = 12;
        break;
    }
    case CUR_NONE: break;
    default: {
        const char *d = l.sharp ? SHARP : round_ ? SOFT : ARROW;
        if (l.glow) part(&c, &(struct look){ .line = alpha(l.line, 0.22f) }, d, 3.2f);
        part(&c, &l, d, l.width);
        part(&c, &l, d, 0);
    }
    }
    *hx = (int)((ax + 3) * s);
    *hy = (int)((ay + 3) * s);
    return m;
}
