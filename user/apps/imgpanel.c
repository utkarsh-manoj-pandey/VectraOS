// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Image Studio: the panel on the right, one for every tool.
#include "imgstudio.h"

// ---- parts
// ----------------------------------------------------------------------------------------------------------------
bool amount(struct ui *u, struct rect *r, const char *name, float *v, float lo, float hi) {
    struct rect a = cut_top(r, 20), b = cut_top(r, 22);
    float was = *v, zero = lo < 0 ? 0 : lo;
    u64 id = ptr_id(u, (const char *)v + 1);
    NOTE("value\t%s", name);
    int h = ui_hit(u, id, R(a.x, a.y, a.w - 44, a.h));
    text_in(u->c, a, A_LEFT, F_REG, T.fs - .5f, name, h & H_HOVER ? T.text : T.dim);
    text_in(u->c, a, A_RIGHT, F_REG, T.fs - 1, sfmt(lo < 0 && was > 0 ? "+%.0f" : "%.0f", was * (hi > 2 ? 1 : 100)),
        fabsf(was - zero) > .004f ? T.accent : T.faint);
    if (h & H_HOVER && fabsf(was - zero) > .004f) tooltip(u, a, "Twice: as it was");
    bool ch = slider(u, inset2(b, 0, 2), v, lo, hi);
    if (h & H_DBL) *v = zero, ch = true;
    if (ch && lo < 0 && fabsf(*v) < (hi - lo) * .012f) *v = 0;  // easy to find
    if (ch && *v != was) {
        float now = *v;
        *v = was, is_keep(v), *v = now;
        is_changed();
        return true;
    }
    return false;
}

static void title(struct ui *u, struct rect *r, const char *s) {
    cut_top(r, 8);
    text_in(u->c, cut_top(r, 24), A_LEFT, F_MED, T.fs, s, T.text);
}

static void hint(struct ui *u, struct rect *r, const char *s) {
    float h = text_wrap(NULL, R(0, 0, r->w, 999), A_LEFT, F_REG, T.fs - 1, s, T.dim);
    text_wrap(u->c, cut_top(r, h + 6), A_LEFT, F_REG, T.fs - 1, s, T.dim);
}

static bool tick(struct ui *u, struct rect *r, const char *name, bool *v) {
    int k = *v;
    if (!checkbox(u, cut_top(r, 28), name, &k)) return false;
    is_keep(v);
    *v = k;
    is_changed();
    return true;
}

static bool grid(struct ui *u, struct rect *r, int cols, float h, int i, const char *text, bool on,
    struct rect *q) {  // a button of a table
    static struct rect row;
    if (i % cols == 0) row = cut_top(r, h + 6);
    float w = (r->w - (cols - 1) * 6) / cols;
    *q = R(row.x + (i % cols) * (w + 6), row.y, w, h);
    return text && button(u, *q, text, on ? B_ON : 0);
}

bool color_row(struct ui *u, struct rect *r, const char *name, color *c, bool none) {
    static const u32 C[] = { 0xFFFFFF, 0x1B1E27, 0xE5484D, 0xF76B15, 0xFFC53D, 0x30A46C, 0x12A594, 0x0091FF, 0x7C5CFF,
        0xE93D82 };
    static const void *open;
    static bool shown;
    static float hs, sa = 1, va = 1;
    static char hex[8];
    static color last;
    struct rect a = cut_top(r, 32);
    bool ch = false;
    if (name && *name)
        text_in(u->c, cut_top(r, 0), A_LEFT, F_REG, T.fs, "", T.text),
            text_in(u->c, cut_left(&a, 62), A_LEFT, F_REG, T.fs - .5f, name, T.dim);
    int n = LEN(C) + none;
    float w = MIN((a.w - 30) / n, 24);
    for (int i = 0; i < n; i++) {
        struct rect q = center(cut_left(&a, w), 18, 18);
        color k = none && !i ? 0 : RGB(C[i - none]);
        NOTE("colour\t%06X", k & 0xFFFFFF);
        int h = ui_hit(u, ui_id(u, "swatch", q.x, q.y), q);
        if (k) round_fill(u->c, q, 9, k), round_line(u->c, q, 9, 1, alpha(T.text, h & H_HOVER ? .5f : .18f));
        else round_line(u->c, q, 9, 1, T.dim), line(u->c, q.x + 4, q.y + 14, q.x + 14, q.y + 4, 1.4f, T.bad);
        if (*c == k) round_line(u->c, inset(q, -3), 12, 2, T.accent);
        if (h & H_CLICK) *c = k, ch = true;
    }
    struct rect q = center(cut_left(&a, 30), 24, 24);
    if (*c >> 24) round_fill(u->c, q, 6, *c);
    NOTE("colour\tmore");
    int h = ui_hit(u, ptr_id(u, c), q);
    round_line(u->c, q, 6, 1.5f, h & H_HOVER ? T.accent : T.line);
    if (!(*c >> 24)) icon(u->c, "palette", center(q, 14, 14), T.dim);
    tooltip(u, q, "Any colour");
    if (h & H_CLICK) open = c, shown = true, last = 1;
    if (open != c || !shown) return ch;
    color ink = *c;
    if (last != ink) {
        float R_ = (ink >> 16 & 255) / 255.f, g = (ink >> 8 & 255) / 255.f, b = (ink & 255) / 255.f,
              mx = MAX(R_, MAX(g, b)), mn = MIN(R_, MIN(g, b)), d = mx - mn;
        va = mx, sa = mx > 0 ? d / mx : 0, last = ink;
        if (d > 0) hs = (mx == R_ ? fmodf((g - b) / d + 6, 6) : mx == g ? (b - R_) / d + 2 : (R_ - g) / d + 4) / 6;
        snprintf(hex, sizeof(hex), "%06X", ink & 0xFFFFFF);
    }
    struct rect p = popover(u, q, 236, 226, &shown), s = cut_top(&p, 130);
    for (int j = 0; j < 24; j++)
        for (int i = 0; i < 24; i++)
            fill(u->c, R(s.x + i * s.w / 24, s.y + j * s.h / 24, s.w / 24 + .6f, s.h / 24 + .6f),
                hsv(hs, (i + .5f) / 24, 1 - (j + .5f) / 24));
    bool mv = false;
    if (ui_hit(u, ui_id(u, "studio-sv", 0, 0), s) & H_DOWN)
        sa = clampf((u->mx - s.x) / s.w, 0, 1), va = 1 - clampf((u->my - s.y) / s.h, 0, 1), mv = true;
    ring(u->c, s.x + sa * s.w, s.y + (1 - va) * s.h, 6, 2, va > .6f && sa < .5f ? 0xFF000000 : 0xFFFFFFFF);
    cut_top(&p, 10), s = cut_top(&p, 14);
    for (int i = 0; i < 48; i++) fill(u->c, R(s.x + i * s.w / 48, s.y, s.w / 48 + .6f, s.h), hsv((i + .5f) / 48, 1, 1));
    if (ui_hit(u, ui_id(u, "studio-hue", 0, 0), s) & H_DOWN) hs = clampf((u->mx - s.x) / s.w, 0, .9999f), mv = true;
    round_line(u->c, R(s.x + hs * s.w - 4, s.y - 2, 8, s.h + 4), 3, 2, 0xFFFFFFFF);
    cut_top(&p, 12), s = cut_top(&p, 30);
    round_fill(u->c, cut_left(&s, 30), 6, ink), cut_left(&s, 8);
    if (textbox(u, s, hex, sizeof(hex), "RRGGBB", E_MONO) == 1 && strlen(hex) == 6 &&
        strspn(hex, "0123456789abcdefABCDEF") == 6)
        *c = last = RGB(strtoul(hex, NULL, 16)), ch = true;
    if (mv) *c = last = hsv(hs, sa, va), ch = true, snprintf(hex, sizeof(hex), "%06X", *c & 0xFFFFFF);
    popover_end(u);
    return ch;
}

static bool doc_color(
    struct ui *u, struct rect *r, const char *name, u32 *v, bool none) {  // kept without its first byte; 0: none
    static color c[8];
    static const void *of[8];
    int i = 0;
    while (i < 7 && of[i] && of[i] != v) i++;
    if (of[i] != v) of[i] = v;
    c[i] = *v || !none ? RGB(*v & 0xFFFFFF) : 0;
    if (!color_row(u, r, name, &c[i], none)) return false;
    is_keep(v);
    *v = c[i] ? (none ? 0xFF000000 : 0) | (c[i] & 0xFFFFFF) : 0;
    is_changed();
    return true;
}

// ---- looks
// ------------------------------------------------------------------------------------------------------------------
static void looks(struct ui *u, struct rect *r) {
    struct slook *l = &I.d->l;
    struct rect q;
    for (int i = 0; i < ST_PRESETS; i++) {
        grid(u, r, 3, 78, i, NULL, false, &q);
        NOTE("button\t%s", ST_PRESET[i]);
        int h = ui_hit(u, ui_id(u, ST_PRESET[i], 0, 0), q);
        struct rect m = R(q.x, q.y, q.w, 60);
        round_fill(u->c, m, 6, T.field);
        if (I.thumb[i]) draw_image(u->c, I.thumb[i], m, 6, 1);
        if (l->preset == i) round_line(u->c, inset(m, -1), 7, 2, T.accent);
        else if (h & H_HOVER) round_line(u->c, m, 6, 1.5f, alpha(T.text, .4f));
        text_in(
            u->c, R(q.x, q.y + 61, q.w, 17), A_CENTER, F_REG, T.fs - 2, ST_PRESET[i], l->preset == i ? T.text : T.dim);
        if (h & H_CLICK && l->preset != i) is_keep(r), l->preset = i, l->amount = 1, is_changed();
    }
    if (l->preset) cut_top(r, 4), amount(u, r, "Strength", &l->amount, 0, 1);
    title(u, r, "Your own looks");
    static char name[40];
    for (int i = 0; i < I.nown; i++) {
        struct rect row = cut_top(r, 32), x = cut_right(&row, 30);
        if (button(u, inset2(row, 0, 2), sfmt("wand|%s", I.own[i].name),
                B_LEFT | (st_same_look(l, &I.own[i].l) ? B_ON : 0)))
            is_keep(&I.own[i]), *l = I.own[i].l, is_changed();
        if (icon_button(u, inset(x, 2), "trash", "Forget it", B_GHOST)) {
            memmove(&I.own[i], &I.own[i + 1], (--I.nown - i) * sizeof(I.own[0])), looks_save();
            break;
        }
    }
    struct sdoc f;
    st_fresh(&f);
    if (st_same_look(&f.l, l))
        hint(u, r,
            "Change colours and effects as you like: then the whole look can be kept here, for this and other pictures.");
    else if (I.nown < OWN_LOOKS) {
        struct rect row = cut_top(r, 34), b = cut_right(&row, 70);
        cut_right(&row, 6);
        if ((textbox(u, inset2(row, 0, 2), name, sizeof(name), "Name of this look", 0) == 2 ||
                button(u, inset2(b, 0, 2), "Keep", 0)) &&
            *name) {
            snprintf(I.own[I.nown].name, sizeof(I.own[0].name), "%s", name), I.own[I.nown++].l = *l, *name = 0;
            looks_save();
        }
    }
}

// ---- light and colours
// --------------------------------------------------------------------------------------------------------
static void histogram(struct ui *u, struct rect r) {
    round_fill(u->c, r, 6, T.field);
    u32 mx = 1;
    for (int c = 0; c < 4; c++)
        for (int i = 2; i < 254; i++) mx = MAX(mx, I.hist[c][i]);
    static const color C[] = { 0, 0x90E5484D, 0x9030A46C, 0x900091FF };
    for (int c = 0; c < 4; c++) {
        p_begin(u->c), p_move(r.x + 4, r.y + r.h - 3);
        for (int i = 0; i < 128; i++)
            p_line(r.x + 4 + i * (r.w - 8) / 127,
                r.y + r.h - 3 - sqrtf(MIN(1.f, (float)(I.hist[c][i * 2] + I.hist[c][i * 2 + 1]) / 2 / mx)) * (r.h - 8));
        p_line(r.x + r.w - 4, r.y + r.h - 3), p_close(), p_fill(c ? C[c] : alpha(T.text, .22f));
    }
}

static float curve_at(const struct scurve *c, float x) {  // the same smooth line as in the engine
    if (c->n < 2) return x;
    int i = 0;
    while (i < c->n - 2 && x > c->x[i + 1]) i++;
    if (x <= c->x[0]) return c->y[0];
    if (x >= c->x[c->n - 1]) return c->y[c->n - 1];
    float d[CPTS], m[CPTS], h = c->x[i + 1] - c->x[i], t = (x - c->x[i]) / h;
    for (int k = 0; k < c->n - 1; k++) d[k] = (c->y[k + 1] - c->y[k]) / MAX(c->x[k + 1] - c->x[k], 1e-4f);
    m[0] = d[0], m[c->n - 1] = d[c->n - 2];
    for (int k = 1; k < c->n - 1; k++) m[k] = d[k - 1] * d[k] <= 0 ? 0 : 2 * d[k - 1] * d[k] / (d[k - 1] + d[k]);
    float t2 = t * t, t3 = t2 * t;
    return clampf((2 * t3 - 3 * t2 + 1) * c->y[i] + (t3 - 2 * t2 + t) * h * m[i] + (-2 * t3 + 3 * t2) * c->y[i + 1] +
            (t3 - t2) * h * m[i + 1],
        0, 1);
}

static void curves(struct ui *u, struct rect *r) {
    static int pt = -1;
    struct rect s = cut_top(r, 32);
    segmented(u, inset2(s, 0, 1), "All|Red|Green|Blue", &I.curve);
    cut_top(r, 8);
    struct rect b = inset(cut_top(r, r->w), 6);
    struct scurve *c = &I.d->l.curve[I.curve];
    histogram(u, b);
    for (int i = 1; i < 4; i++)
        fill(u->c, R(b.x + b.w * i / 4, b.y, 1 / u->c->s, b.h), T.line),
            fill(u->c, R(b.x, b.y + b.h * i / 4, b.w, 1 / u->c->s), T.line);
    static const color C[] = { 0, 0xFFE5484D, 0xFF30A46C, 0xFF0091FF };
    color col = I.curve ? C[I.curve] : T.text;
    p_begin(u->c);
    for (int i = 0; i <= 64; i++) (i ? p_line : p_move)(b.x + b.w * i / 64, b.y + b.h * (1 - curve_at(c, i / 64.f)));
    p_stroke(2, col);
    NOTE("area\tCurve");
    int h = ui_hit(u, ui_id(u, "curve", 0, 0), inset(b, -6)), near = -1;
    float x = clampf((u->mx - b.x) / b.w, 0, 1), y = clampf(1 - (u->my - b.y) / b.h, 0, 1);
    for (int i = 0; i < c->n; i++)
        if (hypotf(c->x[i] - x, c->y[i] - y) < .05f) near = i;
    for (int i = 0; i < c->n; i++)
        disc(
            u->c, b.x + b.w * c->x[i], b.y + b.h * (1 - c->y[i]), i == near || (i == pt && h & H_DOWN) ? 6 : 4.5f, col);
    if (h & (H_HOVER | H_DOWN)) u->cursor = CUR_CROSS;
    if (h & H_DBL && near > 0 && near < c->n - 1) {
        is_keep(c);
        memmove(c->x + near, c->x + near + 1, (c->n - near - 1) * 4),
            memmove(c->y + near, c->y + near + 1, (c->n - near - 1) * 4), c->n--;
        pt = -1, is_changed();
    } else if (h & H_PRESS) {
        is_keep(c);
        if (!c->n) c->n = 2, c->x[0] = c->y[0] = 0, c->x[1] = c->y[1] = 1;
        pt = near;
        for (int i = 0; pt < 0 && i < c->n; i++)
            if (hypotf(c->x[i] - x, c->y[i] - y) < .05f) pt = i;
        if (pt < 0 && c->n < CPTS) {
            int i = 0;
            while (i < c->n && c->x[i] < x) i++;
            memmove(c->x + i + 1, c->x + i, (c->n - i) * 4), memmove(c->y + i + 1, c->y + i, (c->n - i) * 4);
            c->x[i] = x, c->y[i] = y, c->n++, pt = i;
        }
        is_changed();
    } else if (h & H_DOWN && pt >= 0 && pt < c->n && (u->dx || u->dy)) {
        float lo = pt ? c->x[pt - 1] + .02f : 0, hi = pt < c->n - 1 ? c->x[pt + 1] - .02f : 1;
        c->x[pt] = clampf(x, lo, MAX(lo, hi)), c->y[pt] = y, is_changed();
    }
    cut_top(r, 4);
    hint(u, r, "Drag the line. A point goes away when you click it twice.");
    s = cut_top(r, 34);
    if (c->n && button(u, cut_left(&s, 130), "undo|Straight again", 0)) is_keep(c), c->n = 0, is_changed();
}

static bool hue_bar(struct ui *u, struct rect *r, const char *name, float *hue, float *am) {
    title(u, r, name);
    struct rect b = inset2(cut_top(r, 20), 2, 4);
    for (int i = 0; i < 36; i++)
        fill(u->c, R(b.x + i * b.w / 36, b.y, b.w / 36 + .6f, b.h), hsv((i + .5f) / 36, .85f, .95f));
    NOTE("area\t%s", name);
    if (ui_hit(u, ptr_id(u, (char *)hue + 2), inset2(b, 0, -4)) & H_DOWN) {
        is_keep(hue), *hue = clampf((u->mx - b.x) / b.w, 0, .999f);
        if (*am < .02f) *am = .3f;
        is_changed();
    }
    round_line(u->c, R(b.x + *hue * b.w - 4, b.y - 2, 8, b.h + 4), 3, 2, *am > 0 ? 0xFFFFFFFF : 0x80FFFFFF);
    return amount(u, r, "Amount", am, 0, 1);
}

static void adjust(struct ui *u, struct rect *r) {
    struct slook *l = &I.d->l;
    segmented(u, inset2(cut_top(r, 34), 0, 1), "Light|Colour|Curves|Mix", &I.group);
    cut_top(r, 8);
    if (I.group == 0) {
        histogram(u, cut_top(r, 70));
        cut_top(r, 8);
        struct rect s = cut_top(r, 32), a = cut_left(&s, (s.w - 6) / 2);
        cut_left(&s, 6);
        if (button(u, a, "wand|Automatic", 0)) {
            struct image *m = image_scaled(I.src.proxy, MIN(I.src.proxy->w, 400),
                MAX(1, (long)MIN(I.src.proxy->w, 400) * I.src.proxy->h / I.src.proxy->w));
            is_keep(&l->expo);
            if (m) st_auto(m, l);
            image_free(m), is_changed();
        }
        if (button(u, s, "undo|Reset", 0)) {
            struct sdoc f;
            st_fresh(&f);
            is_keep(l), f.l.preset = l->preset, f.l.amount = l->amount, *l = f.l, is_changed();
        }
        cut_top(r, 6);
        amount(u, r, "Exposure", &l->expo, -1, 1), amount(u, r, "Contrast", &l->contrast, -1, 1),
            amount(u, r, "Highlights", &l->high, -1, 1), amount(u, r, "Shadows", &l->shadow, -1, 1);
        amount(u, r, "Whites", &l->white, -1, 1), amount(u, r, "Blacks", &l->black, -1, 1);
        title(u, r, "Details");
        amount(u, r, "Clarity", &l->clarity, -1, 1), amount(u, r, "Remove haze", &l->haze, -1, 1),
            amount(u, r, "Sharpness", &l->sharp, 0, 1), amount(u, r, "Remove noise", &l->noise, 0, 1);
    } else if (I.group == 1) {
        amount(u, r, "Warmth", &l->warm, -1, 1), amount(u, r, "Tint: green to pink", &l->tint, -1, 1),
            amount(u, r, "Vibrance", &l->vibrance, -1, 1), amount(u, r, "Saturation", &l->satur, -1, 1);
        amount(u, r, "Faded", &l->fade, 0, 1);
        hue_bar(u, r, "Colour of the shadows", &l->tone[0], &l->tone[1]);
        hue_bar(u, r, "Colour of the lights", &l->tone[2], &l->tone[3]);
    } else if (I.group == 2) curves(u, r);
    else {
        static const char *const N[] = { "Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple", "Pink" };
        static const float H[] = { 0, .075f, .16f, .33f, .49f, .62f, .76f, .9f };
        struct rect s = cut_top(r, 40);
        for (int i = 0; i < HUES; i++) {
            struct rect q = center(cut_left(&s, r->w / HUES), 24, 24);
            NOTE("colour\t%s", N[i]);
            int h = ui_hit(u, ui_id(u, N[i], 0, 0), q);
            disc(u->c, q.x + 12, q.y + 12, h & H_HOVER ? 11.5f : 10.5f, hsv(H[i], .8f, .95f));
            if (l->mix[i][0] || l->mix[i][1] || l->mix[i][2]) disc(u->c, q.x + 12, q.y + 12, 3, 0xFFFFFFFF);
            if (I.hue == i) ring(u->c, q.x + 12, q.y + 12, 13, 2, T.accent);
            tooltip(u, q, N[i]);
            if (h & H_CLICK) I.hue = i;
        }
        title(u, r,
            sfmt("Everything that is %s",
                (const char *[]){ "red", "orange", "yellow", "green", "aqua", "blue", "purple", "pink" }[I.hue]));
        amount(u, r, "Hue", &l->mix[I.hue][0], -1, 1), amount(u, r, "Saturation", &l->mix[I.hue][1], -1, 1),
            amount(u, r, "Brightness", &l->mix[I.hue][2], -1, 1);
        hint(u, r, "Makes the sky deeper, leaves greener or skin lighter without touching the other colours.");
    }
}

// ---- effects
// ------------------------------------------------------------------------------------------------------------------------
static void effects(struct ui *u, struct rect *r) {
    static const char *const N[NFXS] = { "None", "Pixels", "Oil", "Pencil", "Ink", "Comic", "Poster", "Two tones",
        "Dots", "Relief", "Glitch", "Threshold", "Negative" };
    struct slook *l = &I.d->l;
    struct rect q;
    title(u, r, "Style");
    for (int i = 0; i < NFXS; i++)
        if (grid(u, r, 3, 30, i, N[i], l->fx == i, &q) && l->fx != i) {
            is_keep(&l->fx), l->fx = i, l->fx_a = .8f, l->fx_b = .35f;
            if (i == FXS_DUO) l->fx_c[0] = 0x1B1464, l->fx_c[1] = 0xFFB86B;
            is_changed();
        }
    if (l->fx) {
        cut_top(r, 4);
        amount(u, r, "Strength", &l->fx_a, 0, 1);
        if (l->fx != FXS_INVERT && l->fx != FXS_DUO)
            amount(u, r,
                l->fx == FXS_LIMIT        ? "Where black ends"
                    : l->fx == FXS_POSTER ? "Number of colours"
                                          : "Size",
                &l->fx_b, 0, 1);
        if (l->fx == FXS_DUO)
            doc_color(u, r, "Shadows", &l->fx_c[0], false), doc_color(u, r, "Lights", &l->fx_c[1], false);
    }
    title(u, r, "Blur");
    int was = l->blur;
    if (segmented(u, inset2(cut_top(r, 32), 0, 1), "None|All|Round|Stripe|Motion", &l->blur)) {
        int now = l->blur;
        l->blur = was, is_keep(&l->blur), l->blur = now;
        if (now && !l->blur_a) l->blur_a = .4f;
        is_changed();
    }
    if (l->blur) {
        amount(u, r, "Strength", &l->blur_a, 0, 1);
        if (l->blur == SB_ROUND || l->blur == SB_STRIPE)
            amount(u, r, "Sharp part", &l->bw, 0.05f, 1),
                hint(u, r, "Drag the circle in the picture to the place that stays sharp.");
        if (l->blur >= SB_STRIPE) amount(u, r, "Direction", &l->bturn, -90, 90);
    }
    title(u, r, "Light and film");
    amount(u, r, "Glow", &l->glow, 0, 1), amount(u, r, "Dark or light corners", &l->vignette, -1, 1),
        amount(u, r, "Grain", &l->grain, 0, 1);
    title(u, r, "Cut out by colour");
    if (tick(u, r, "Make one colour transparent", &l->key) && l->key && !l->key_a)
        l->key_a = .25f, l->key_soft = .3f, I.picking = true;
    if (l->key) {
        struct rect s = cut_top(r, 34);
        round_fill(u->c, center(cut_left(&s, 34), 24, 24), 6, RGB(l->key_c));
        if (button(u, inset2(s, 0, 2),
                I.picking ? "pipette|Click the colour in the picture" : "pipette|Take another colour",
                I.picking ? B_ON : 0))
            I.picking = !I.picking;
        amount(u, r, "How far from it", &l->key_a, 0, 1), amount(u, r, "Soft edge", &l->key_soft, 0, 1);
        doc_color(u, r, "Behind", &I.d->g.back, true);
    }
}

// ---- crop, size
// ------------------------------------------------------------------------------------------------------------------------
static void cropping(struct ui *u, struct rect *r) {
    static const struct {
        const char *name;
        float w, h;
    } S[] = { { "Free", 0, 0 }, { "Same", -1, 0 }, { "1:1", 1, 1 }, { "3:2", 3, 2 }, { "4:3", 4, 3 }, { "5:4", 5, 4 },
        { "16:9", 16, 9 }, { "21:9", 21, 9 }, { "2:3", 2, 3 }, { "3:4", 3, 4 }, { "4:5", 4, 5 }, { "9:16", 9, 16 } };
    struct sgeo *g = &I.d->g;
    struct rect q;
    title(u, r, "Shape");
    for (int i = 0; i < LEN(S); i++)
        if (grid(u, r, 4, 28, i, S[i].name, I.ratio == i, &q)) {
            float tw, th;
            st_canvas(&I.src, g, &tw, &th);
            I.ratio = i, is_crop_to(S[i].w < 0 ? tw / th : S[i].h ? S[i].w / S[i].h : 0);
        }
    title(u, r, "Turn and mirror");
    struct rect s = cut_top(r, 34);
    const char *const B[] = { "rotate-left", "rotate", "flip", "flip-v" },
                      *const N[] = { "A quarter to the left", "A quarter to the right", "Mirror", "Upside down" };
    for (int i = 0; i < 4; i++)
        if (icon_button(u, inset2(cut_left(&s, r->w / 4), 3, 1), B[i], N[i], B_PLAIN)) {
            if (i < 2) is_turn(i ? 1 : -1);
            else is_mirror(i == 3);
        }
    cut_top(r, 4);
    amount(u, r, "Straighten", &g->angle, -45, 45);
    title(u, r, "Correct the view");
    amount(u, r, "Falling lines, sideways", &g->px, -1, 1), amount(u, r, "Falling lines, up and down", &g->py, -1, 1),
        amount(u, r, "Lens", &g->lens, -1, 1);
    if (g->x < -.001f || g->y < -.001f || g->x + g->w > 1.001f || g->y + g->h > 1.001f || g->back)
        doc_color(u, r, "Around it", &g->back, true);
    cut_top(r, 8);
    s = cut_top(r, 32);
    if (button(u, s, "undo|Everything as it was", 0)) {
        is_keep(g);
        while (g->turn) is_turn(1);
        *g = (struct sgeo){ .w = 1, .h = 1 }, I.ratio = 0, is_changed();
    }
    hint(u, r, "The frame may also be larger than the picture: then there is more room around it.");
}

static void sizing(struct ui *u, struct rect *r) {
    static char w[8], h[8];
    static u32 of;
    static int lock = 1;
    int W, H, w0, h0;
    st_size(&I.src, &I.d->g, &w0, &h0), st_out(&I.src, I.d, &W, &H);
    if (of != I.rev && !u->was_typing) snprintf(w, sizeof(w), "%d", W), snprintf(h, sizeof(h), "%d", H), of = I.rev;
    title(u, r, "Size of the file");
    struct rect s = cut_top(r, 36), a = cut_left(&s, (s.w - 24) / 2);
    int k = textbox(u, inset2(a, 0, 1), w, sizeof(w), "Width", E_NUMBER | E_CENTER);
    text_in(u->c, cut_left(&s, 24), A_CENTER, F_REG, T.fs, "×", T.dim);
    int e = textbox(u, inset2(s, 0, 1), h, sizeof(h), "Height", E_NUMBER | E_CENTER);
    checkbox(u, cut_top(r, 30), "Keep the shape", &lock);
    int nw = atoi(w), nh = atoi(h);
    if (k && nw > 0) {
        if (lock) nh = MAX(1, lround((double)nw * h0 / w0)), snprintf(h, sizeof(h), "%d", nh);
    } else if (e && nh > 0) {
        if (lock) nw = MAX(1, lround((double)nh * w0 / h0)), snprintf(w, sizeof(w), "%d", nw);
    }
    if ((k || e) && nw > 0 && nh > 0 && nw <= 30000 && nh <= 30000)
        is_keep(w), I.d->out_w = nw == w0 && nh == h0 ? 0 : nw, I.d->out_h = lock ? 0 : nh, is_changed(), of = I.rev;
    static const struct {
        const char *name;
        int w;
        float f;
    } S[] = { { "25 %", 0, .25f }, { "50 %", 0, .5f }, { "100 %", 0, 1 }, { "200 %", 0, 2 }, { "Web, 1600", 1600, 0 },
        { "Mail, 1024", 1024, 0 }, { "Full HD", 1920, 0 }, { "4K", 3840, 0 }, { "Profile, 400", 400, 0 } };
    struct rect q;
    cut_top(r, 6);
    for (int i = 0; i < LEN(S); i++)
        if (grid(u, r, 3, 30, i, S[i].name, false, &q)) {
            is_keep(q.x ? w : h);
            I.held = NULL;
            I.d->out_w = S[i].f ? MAX(1, lroundf(w0 * S[i].f))
                : w0 >= h0      ? S[i].w
                                : MAX(1, lround((double)S[i].w * w0 / h0)),
            I.d->out_h = 0;
            if (I.d->out_w == w0) I.d->out_w = 0;
            is_changed(), of = 0;
        }
    cut_top(r, 6);
    hint(u, r,
        sfmt("The picture itself has %d × %d pixels%s. %s", w0, h0,
            I.src.less ? " (the file has more than can be edited here)" : "",
            W > w0 ? "It is enlarged with smooth curves; new details do not appear."
                   : "The size is applied when the file is saved, the view stays sharp."));
}

// ---- retouching, hiding
// -------------------------------------------------------------------------------------------------------------------
static void healing(struct ui *u, struct rect *r) {
    title(u, r, "Remove spots");
    hint(u, r, "Click a spot, a wire or a scratch, or paint over it: it is filled with what is around it.");
    amount(u, r, "Size of the brush", &I.brush, .004f, .12f);
    struct rect s = cut_top(r, 34);
    cut_top(r, 4);
    if (I.d->nsp) {
        if (button(u, inset2(cut_left(&s, r->w / 2), 2, 1), "undo|Last one back", 0))
            is_keep(&I.brush), I.held = NULL, I.d->nsp--, is_changed();
        if (button(u, inset2(s, 2, 1), "trash|All back", 0))
            is_keep(&I.brush), I.held = NULL, I.d->nsp = 0, is_changed();
        hint(u, r,
            sfmt("%d place%s mended. Drag the thin circle to take the filling from somewhere else.", I.d->nsp,
                I.d->nsp == 1 ? "" : "s"));
    }
}

static const char *const AREA[NSA] = { "Blur", "Blocks", "Cover", "Lighten", "Darken", "Colours", "Grey", "Red eyes" };
static const char *const AREA_I[NSA] = { "droplet", "grid", "square", "sun", "moon", "palette", "circle", "eye" };

static void hiding(struct ui *u, struct rect *r) {
    struct rect q;
    title(u, r, "Hide or change a part");
    for (int i = 0; i < NSA; i++)
        if (grid(u, r, 2, 32, i, sfmt("%s|%s", AREA_I[i], AREA[i]), I.hide == i, &q)) I.hide = i, I.sel = -1;
    hint(u, r,
        "Drag over the place in the picture. Names, faces and numbers that are covered cannot be recovered from the saved file; for secrets take Cover or Blocks.");
}

// ---- objects
// ---------------------------------------------------------------------------------------------------------------------------------
static const struct {
    const char *name;
    int f[4];
} FONT[] = { { "Inter", { F_REG, F_BOLD, F_ITALIC, F_BOLDITALIC } },
    { "Liberation Serif", { F_SERIF, F_SERIFBOLD, F_SERIFITALIC, F_SERIFBOLDITALIC } },
    { "JetBrains Mono", { F_MONO, F_MONOBOLD, F_MONO, F_MONOBOLD } },
    { "Carlito", { F_CALIBRI, F_CALIBRI + 1, F_CALIBRI + 2, F_CALIBRI + 3 } },
    { "Caladea", { F_CAMBRIA, F_CAMBRIA + 1, F_CAMBRIA + 2, F_CAMBRIA + 3 } },
    { "Gelasio", { F_GEORGIA, F_GEORGIA + 1, F_GEORGIA + 2, F_GEORGIA + 3 } },
    { "Comic Neue", { F_COMIC, F_COMIC + 1, F_COMIC + 2, F_COMIC + 3 } },
    { "Liberation Sans", { F_ARIAL, F_ARIAL + 1, F_ARIAL + 2, F_ARIAL + 3 } },
    { "DejaVu Sans", { F_VERDANA, F_VERDANA + 1, F_VERDANA + 2, F_VERDANA + 3 } } };

static void type_part(struct ui *u, struct rect *r, struct sobj *o) {
    if (I.text_of != I.sel) {
        ed_set(&I.text, o->text ? o->text : "", strlen(o->text ? o->text : "")), I.text_of = I.sel;
        ed_do(u, &I.text, ED_ALL);
        u->focus = ptr_id(u, &I.text);
    }
    struct rect b = cut_top(r, 84);
    round_fill(u->c, b, 6, T.field), round_line(u->c, b, 6, 1, u->focus == ptr_id(u, &I.text) ? T.accent : T.line);
    if (ed_view(u, inset(b, 4), &I.text)) {
        is_keep(o);
        free(o->text), o->text = ed_text(&I.text, NULL), is_fit_text(o), is_changed();
    }
    cut_top(r, 6);
    int fam = 0, st = 0;
    for (int i = 0; i < LEN(FONT); i++)
        for (int k = 3; k >= 0; k--)
            if (FONT[i].f[k] == o->font) fam = i, st = k;
    static int sel;
    static char names[300];
    if (!*names)
        for (int i = 0; i < LEN(FONT); i++)
            snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", i ? "|" : "", FONT[i].name);
    sel = fam;
    struct rect s = cut_top(r, 34);
    if (dropdown(u, inset2(cut_left(&s, s.w - 72), 0, 2), names, &sel))
        is_keep(&o->font), o->font = FONT[sel].f[st], is_fit_text(o), is_changed();
    for (int i = 0; i < 2; i++)
        if (icon_button(
                u, inset(cut_left(&s, 36), 2), i ? "italic" : "bold", i ? "Italic" : "Bold", st >> i & 1 ? B_ON : 0))
            is_keep(&o->font), I.held = NULL, o->font = FONT[fam].f[st ^ (1 << i)], is_fit_text(o), is_changed();
    s = cut_top(r, 34);
    const char *const A[] = { "align-left", "align-center", "align-right" };
    for (int i = 0; i < 3; i++)
        if (icon_button(u, inset(cut_left(&s, 36), 2), A[i], NULL, o->align == i ? B_ON : 0))
            is_keep(&o->align), o->align = i, is_changed();
    float tw, th, v;
    st_canvas(&I.src, &I.d->g, &tw, &th);
    v = o->size / MAX(tw, th) * 4;
    static float big;
    big = v;
    if (amount(u, r, "Size", &big, .02f, 1)) o->size = big * MAX(tw, th) / 4, is_fit_text(o), is_changed();
}

static void object(struct ui *u, struct rect *r) {  // everything about the chosen one
    struct sobj *o = &I.d->o[I.sel];
    float tw, th;
    st_canvas(&I.src, &I.d->g, &tw, &th);
    if (o->kind == SO_TEXT) type_part(u, r, o);
    if (o->kind == SO_AREA) {
        title(u, r, AREA[o->area]);
        if (o->area != SA_COVER) amount(u, r, "Strength", &o->amount, 0, 1);
        else doc_color(u, r, "Colour", &o->col, false);
        tick(u, r, "Round", &o->round);
    } else {
        if (o->kind != SO_PIC) {
            doc_color(u, r,
                o->kind >= SO_RECT && o->kind != SO_LINE && o->kind != SO_ARROW && o->kind < SO_PEN ? "Line" : "Colour",
                &o->col, false);
            if (o->kind == SO_TEXT ||
                (o->kind >= SO_RECT && o->kind <= SO_BUBBLE && o->kind != SO_LINE && o->kind != SO_ARROW))
                doc_color(u, r, o->kind == SO_TEXT ? "Behind" : "Inside", &o->fill, true);
        }
        if (o->kind != SO_TEXT && o->kind != SO_PIC) {
            static float w;
            w = sqrtf(clampf(o->line / MAX(tw, th) * 12, 0, 1));
            if (amount(u, r, "Width of the line", &w, 0, 1)) o->line = w * w * MAX(tw, th) / 12, is_changed();
        }
        amount(u, r, "Opacity", &o->alpha, 0, 1);
        if (o->kind == SO_RECT || o->kind == SO_PIC) tick(u, r, "Round corners", &o->round);
        if (o->kind != SO_PEN && o->kind != SO_MARKER && o->kind != SO_PIC) tick(u, r, "Shadow", &o->shadow);
        if (o->kind == SO_TEXT) {
            tick(u, r, "Outline", &o->edge);
            if (o->edge) doc_color(u, r, "Outline", &o->edge_c, false);
        }
        if (o->kind != SO_LINE && o->kind != SO_ARROW) amount(u, r, "Turned", &o->turn, -180, 180);
    }
    cut_top(r, 4);
    struct rect s = cut_top(r, 34);
    const char *const B[] = { "arrow-up", "arrow-down", "copy", "trash" },
                      *const N[] = { "To the front", "To the back", "The same again", "Delete" };
    for (int i = 0; i < 4; i++)
        if (icon_button(u, inset2(cut_left(&s, r->w / 4), 3, 1), B[i], N[i], B_PLAIN)) {
            is_keep(&I.sel), I.held = NULL;
            int k = I.sel;
            if (i == 3) st_drop(I.d, k), I.sel = -1;
            else if (i == 2) {
                struct sobj c = *o;
                if (c.text) c.text = strdup(c.text);
                if (c.s) __atomic_add_fetch(&c.s->ref, 1, __ATOMIC_RELAXED);
                c.x += tw * .02f, c.y += tw * .02f;
                st_add(I.d, c), I.sel = I.d->no - 1;
            } else if ((i == 0 && k < I.d->no - 1) || (i == 1 && k > 0)) {
                int j = i ? k - 1 : k + 1;
                struct sobj t = I.d->o[k];
                I.d->o[k] = I.d->o[j], I.d->o[j] = t, I.sel = j;
            }
            I.text_of = -1, is_changed();
            return;
        }
}

static bool chosen(int a, int b) {
    return I.sel >= 0 && I.sel < I.d->no && I.d->o[I.sel].kind >= a && I.d->o[I.sel].kind <= b;
}

static void texts(struct ui *u, struct rect *r) {
    static const char *const N[] = { "Plain", "Heading", "In a box", "Outlined" };
    struct rect q;
    title(u, r, "Add text");
    for (int i = 0; i < 4; i++)
        if (grid(u, r, 2, 32, i, N[i], false, &q)) {
            int w, h;
            st_size(&I.src, &I.d->g, &w, &h);
            float tw, th, big = MAX(w, h);
            st_canvas(&I.src, &I.d->g, &tw, &th);
            struct sobj o = { .kind = SO_TEXT,
                .text = strdup(i == 1 ? "Heading"
                        : i == 3      ? "TEXT"
                                      : "Text"),
                .font = i == 1 ? F_BOLD
                    : i == 3   ? F_BOLD
                               : F_MED,
                .size = big *
                    (i == 1 ? .09f
                            : i == 3 ? .1f
                                     : .05f),
                .align = A_CENTER,
                .alpha = 1,
                .col = i == 2 ? 0x1B1E27 : 0xFFFFFF,
                .fill = i == 2 ? 0xFFFFFFFF : 0,
                .shadow = i < 2,
                .edge = i == 3,
                .edge_c = 0 };
            is_fit_text(&o);
            o.x = I.d->g.x * tw + (w - o.w) / 2,
            o.y = I.d->g.y * th +
                h *
                    (i == 1 ? .12f
                            : i == 3 ? .8f
                                     : .5f) -
                o.h / 2;
            is_keep(&q), I.held = NULL, is_add(o);
        }
    cut_top(r, 4);
    if (chosen(SO_TEXT, SO_TEXT)) object(u, r);
    else hint(u, r, "Choose a kind. The text is written here and can be moved, turned and scaled in the picture.");
}

static void drawing(struct ui *u, struct rect *r) {
    segmented(u, inset2(cut_top(r, 34), 0, 1), "Pen|Marker|Eraser", &I.pen);
    cut_top(r, 6);
    if (I.pen == 2) {
        hint(u, r, "Click a line that you have drawn: it goes away.");
        return;
    }
    color_row(u, r, "Colour", &I.ink, false);
    static float w;
    w = I.width;
    struct rect a = cut_top(r, 20), b = cut_top(r, 22);
    text_in(u->c, a, A_LEFT, F_REG, T.fs - .5f, "Width", T.dim);
    if (slider(u, inset2(b, 0, 2), &w, .02f, 1)) I.width = w;
    hint(u, r, "Draw in the picture. Each line stays an object of its own: under Layers it can be changed or removed.");
    if (chosen(SO_PEN, SO_MARKER)) separator(u, cut_top(r, 9)), object(u, r);
}

static void shapes(struct ui *u, struct rect *r) {
    static const struct {
        const char *icon, *name;
        int k;
        bool round;
    } S[] = { { "arrow-right", "Arrow", SO_ARROW, false }, { "line", "Line", SO_LINE, false },
        { "square", "Rectangle", SO_RECT, false }, { "rounded", "Rounded", SO_RECT, true },
        { "circle", "Ellipse", SO_OVAL, false }, { "star", "Star", SO_STAR, false },
        { "heart", "Heart", SO_HEART, false }, { "bubble", "Bubble", SO_BUBBLE, false } };
    struct rect q;
    title(u, r, "Draw a shape");
    for (int i = 0; i < LEN(S); i++)
        if (grid(u, r, 2, 32, i, icon_exists(S[i].icon) ? sfmt("%s|%s", S[i].icon, S[i].name) : S[i].name,
                I.shape == (S[i].k | S[i].round << 8), &q))
            I.shape = S[i].k | S[i].round << 8, I.sel = -1;
    cut_top(r, 4);
    if (chosen(SO_RECT, SO_BUBBLE)) object(u, r);
    else {
        color_row(u, r, "Line", &I.ink, false), color_row(u, r, "Inside", &I.fill, true);
        hint(u, r, "Drag in the picture. With Shift it becomes as wide as it is high.");
    }
}

static void pictures(struct ui *u, struct rect *r) {
    title(u, r, "A picture on the picture");
    if (button(u, inset2(cut_top(r, 36), 0, 2), "folder-open|From a file", 0)) is_ask(ASK_PICTURE);
    if (clip_picture() && button(u, inset2(cut_top(r, 36), 0, 2), "paste|From the clipboard", 0))
        is_picture(clip_picture());
    cut_top(r, 4);
    if (chosen(SO_PIC, SO_PIC)) object(u, r);
    else hint(u, r, "For a logo, a signature or a collage. Pictures with transparent parts keep them.");
}

static void frames(struct ui *u, struct rect *r) {
    static const char *const N[NSF] = { "None", "Border", "Instant photo", "Round corners", "Thin line", "Film" };
    struct rect q;
    title(u, r, "Frame");
    for (int i = 0; i < NSF; i++)
        if (grid(u, r, 2, 32, i, N[i], I.d->frame == i, &q))
            is_keep(&I.d->frame), I.held = NULL, I.d->frame = i, is_changed();
    if (I.d->frame) {
        cut_top(r, 4);
        if (I.d->frame != SF_INNER || true) amount(u, r, "Width", &I.d->frame_w, 0, 1);
        if (I.d->frame != SF_ROUND) doc_color(u, r, "Colour", &I.d->frame_c, false);
        else hint(u, r, "The corners become transparent. JPEG and BMP files cannot do that: there they are white.");
    }
}

static void layers(struct ui *u, struct rect *r) {
    static const char *const IC[NSO] = { "text", "square", "circle", "line", "arrow-right", "star", "heart", "note",
        "edit", "highlighter", "image", "eye-off" };
    static const char *const NM[NSO] = { "Text", "Rectangle", "Ellipse", "Line", "Arrow", "Star", "Heart", "Bubble",
        "Pen", "Marker", "Picture", "Area" };
    title(u, r, "On the picture");
    if (!I.d->no)
        hint(u, r, "Texts, shapes, drawings, pictures and hidden places appear here, the one in front first.");
    for (int i = I.d->no - 1; i >= 0; i--) {
        struct sobj *o = &I.d->o[i];
        struct rect row = cut_top(r, 34), e;
        int h = list_row(u, row, sfmt("layer%d", i), I.sel == i);
        cut_left(&row, 8);
        icon(u->c, IC[o->kind], center(cut_left(&row, 20), 16, 16), T.dim);
        cut_left(&row, 6), e = cut_right(&row, 32);
        text_in(u->c, row, A_LEFT, F_REG, T.fs,
            o->kind == SO_TEXT && o->text && *o->text ? sfmt("%.*s", (int)strcspn(o->text, "\n"), o->text)
                : o->kind == SO_AREA                  ? AREA[o->area]
                                                      : NM[o->kind],
            o->hidden ? T.faint : T.text);
        if (icon_button(u, inset(e, 3), o->hidden ? "eye-off" : "eye", o->hidden ? "Show" : "Hide", B_GHOST))
            is_keep(&o->hidden), I.held = NULL, o->hidden = !o->hidden, is_changed();
        else if (h & (H_CLICK | H_PRESS)) I.sel = i;
    }
    if (chosen(0, NSO)) cut_top(r, 6), separator(u, cut_top(r, 9)), object(u, r);
}

void panel(struct ui *u, struct rect r) {
    static struct scroll sc[NTL];
    static float len[NTL];
    static void (*const FN[NTL])(struct ui *, struct rect *) = { looks, adjust, effects, cropping, sizing, healing,
        hiding, texts, drawing, shapes, pictures, frames, layers };
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y, 1 / u->c->s, r.h), T.line);
    struct rect h = inset2(cut_top(&r, 40), 16, 0);
    text_in(u->c, h, A_LEFT, F_BOLD, T.fs + 2, TOOL_NAME[I.tool], T.text);
    struct rect in = scroll_begin(u, r, &sc[I.tool]);
    in = inset2(in, 16, 0), in.h = 1e6f;
    float y0 = in.y;
    FN[I.tool](u, &in);
    if (I.tool == TL_HIDE && chosen(SO_AREA, SO_AREA)) separator(u, cut_top(&in, 9)), object(u, &in);
    len[I.tool] = in.y - y0 + 20;
    scroll_end(u, r, &sc[I.tool], len[I.tool]);
}
