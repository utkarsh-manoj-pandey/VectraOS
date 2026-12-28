// SPDX-License-Identifier: GPL-3.0-or-later
// The animated landscape of Vectra Ambience and Vectra Wellbeing: flat shapes, drawn new for every picture.
#include "scenery.h"

static float rnd(int i) {
    u32 x = (u32)(i + 1) * 2654435761u;
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    return (x & 0xFFFFFF) / 16777216.0f;
}

static float frac(double x) { return (float)(x - floor(x)); }
static float sw(double t, float period, float phase) { return sinf((float)fmod(t / period + phase, 1) * 6.2831853f); }

static const struct look {
    color a, b, c;         // the sky from top to bottom
    color far, mid, near;  // the hills and the ground
    color sea, tree;
} LOOKS[NSKIES] = {
    [SKY_DAY] = { 0xFF3F8FDE, 0xFF7FC0F0, 0xFFD8EFFB, 0xFF8FB9CF, 0xFF6FA878, 0xFF4B8A56, 0xFF2F86C4, 0xFF3B7A48 },
    [SKY_DUSK] = { 0xFF2E2560, 0xFF9A4F86, 0xFFF79A6A, 0xFF6B4478, 0xFF46305F, 0xFF2C2046, 0xFF54407E, 0xFF251B3D },
    [SKY_NIGHT] = { 0xFF080D26, 0xFF14204A, 0xFF2C4176, 0xFF1D2C55, 0xFF152142, 0xFF0D1630, 0xFF14264F, 0xFF0A1226 },
    [SKY_STORM] = { 0xFF171C28, 0xFF2C3544, 0xFF515D6E, 0xFF333E4D, 0xFF252E3A, 0xFF191F29, 0xFF2A3849, 0xFF151B23 },
    [SKY_GREY] = { 0xFF4C6076, 0xFF7B90A4, 0xFFB4C3CE, 0xFF7C92A0, 0xFF587265, 0xFF3D5549, 0xFF4E7189, 0xFF33493E },
    [SKY_WINTER] = { 0xFF7F9CBB, 0xFFB7CADD, 0xFFE9EFF6, 0xFFC2D2E2, 0xFFDCE6F0, 0xFFF4F8FC, 0xFF8FB0CC, 0xFF4E6A76 },
    [SKY_FOREST] = { 0xFF6DB3A8, 0xFFB4DCC0, 0xFFF7EFC9, 0xFF8DBFA4, 0xFF4F8F6A, 0xFF2F6A4A, 0xFF4F9FA0, 0xFF1F5239 },
    [SKY_SPACE] = { 0xFF04030D, 0xFF0F0A28, 0xFF291550, 0xFF2A1B4F, 0xFF1A1236, 0xFF0E0A20, 0xFF1A1236, 0xFF0E0A20 },
    [SKY_DEEP] = { 0xFF1B87A8, 0xFF0C5480, 0xFF062A4F, 0xFF0A4A72, 0xFF073A5D, 0xFF052844, 0xFF0A4A72, 0xFF0B5A5A },
    [SKY_CAVE] = { 0xFF0A0D15, 0xFF151C29, 0xFF263449, 0xFF1B2433, 0xFF121925, 0xFF0B1019, 0xFF1C3A52, 0xFF0B1019 },
    [SKY_QUIET] = { 0xFF23244A, 0xFF3D3C78, 0xFF7466B4, 0xFF4C4A8A, 0xFF35346A, 0xFF24244C, 0xFF35346A, 0xFF24244C },
};

static bool dark_sky(int s) {
    return s == SKY_NIGHT || s == SKY_SPACE || s == SKY_CAVE || s == SKY_STORM || s == SKY_DUSK;
}
static void circle(float x, float y, float r) { p_move(x + r, y), p_arc(x, y, r, r, 0, 6.2831853f), p_close(); }

static void quad(float x, float y, float w, float h) {
    p_move(x, y);
    p_line(x + w, y);
    p_line(x + w, y + h);
    p_line(x, y + h);
    p_close();
}

static void glow(struct canvas *c, float x, float y, float r, color col, float a) {
    for (int i = 6; i > 0; i--) disc(c, x, y, r * i / 6, alpha(col, a / 5));
}

// a line of hills; returns nothing, the height at any place comes from hill_y()
static float hill_y(float x, float amp, int seed) {  // x in heights of the picture
    float a = rnd(seed) * 6, b = rnd(seed + 1) * 6;
    return amp * (0.5f + 0.32f * sinf(x * 1.3f + a) + 0.18f * sinf(x * 2.9f + b));
}

static void hills(struct canvas *c, struct rect r, float base, float amp, int seed, float shift, color col, color low) {
    float h = r.h;
    int n = MAX(12, (int)(r.w / h * (h > 300 ? 24 : 12)));
    p_begin(c);
    p_move(r.x, r.y + r.h);
    for (int i = 0; i <= n; i++) {
        float x = r.w * i / n;
        p_line(r.x + x, r.y + h * (base - hill_y(x / h + shift, amp, seed)));
    }
    p_line(r.x + r.w, r.y + r.h);
    p_close();
    p_fill_grad(col, low, r.x, r.y + h * (base - amp), r.x, r.y + r.h);
}

static void fir(float x, float y, float s, float lean) {
    for (int i = 0; i < 3; i++) {
        float w = s * (0.34f - 0.08f * i), b = y - s * (0.12f + 0.26f * i), top = b - s * 0.42f,
              l = lean * (0.3f + 0.3f * i);
        p_move(x - w + l * 0.6f, b);
        p_line(x + l * 1.6f, top);
        p_line(x + w + l * 0.6f, b);
        p_close();
    }
    quad(x - s * 0.035f, y - s * 0.14f, s * 0.07f, s * 0.16f);
}

static void broad(float x, float y, float s, float lean) {
    quad(x - s * 0.04f, y - s * 0.5f, s * 0.08f, s * 0.52f);
    circle(x + lean, y - s * 0.68f, s * 0.27f);
    circle(x - s * 0.18f + lean * 0.8f, y - s * 0.52f, s * 0.2f);
    circle(x + s * 0.19f + lean * 0.8f, y - s * 0.54f, s * 0.21f);
}

static void forest(struct canvas *c, struct rect r, float base, float amp, int seed, float shift, float size,
    float many, float wind, color col, double t, bool firs) {
    float h = r.h, wide = r.w / h, step = 0.13f / clampf(many, 0.2f, 1) * (size / 0.3f);
    int from = (int)floorf(shift / step) - 1, to = (int)ceilf((shift + wide) / step) + 1;
    p_begin(c);
    for (int i = from; i <= to; i++) {
        float x = i * step + (rnd(i * 7 + seed) - 0.5f) * step, s = size * (0.65f + 0.6f * rnd(i * 13 + seed));
        if (rnd(i * 5 + seed) > 0.45f + many * 0.55f) continue;
        float y = base - hill_y(x, amp, seed), l = wind * s * 0.16f * (0.5f + sw(t, 2.6f + rnd(i) * 2, rnd(i * 3)));
        if (firs || rnd(i * 11 + seed) > 0.7f) fir(r.x + (x - shift) * h, r.y + (y + 0.02f) * h, s * h, l * h);
        else broad(r.x + (x - shift) * h, r.y + (y + 0.02f) * h, s * h, l * h);
    }
    p_fill(col);
}

static void clouds(struct canvas *c, struct rect r, int n, float y, float speed, color col, double t, int seed) {
    float h = r.h, wide = r.w / h + 1.2f;
    p_begin(c);
    for (int i = 0; i < n; i++) {
        float x = frac(rnd(i + seed) + t * speed * (0.6f + rnd(i * 3 + seed))) * wide - 0.6f,
              s = 0.12f + 0.1f * rnd(i * 5 + seed), v = y + 0.16f * rnd(i * 7 + seed);
        float cx = r.x + x * h, cy = r.y + v * h;
        s *= h;
        circle(cx, cy, s * 0.55f);
        circle(cx + s * 0.7f, cy - s * 0.25f, s * 0.75f);
        circle(cx + s * 1.5f, cy, s * 0.6f);
        circle(cx + s * 2.1f, cy + s * 0.12f, s * 0.42f);
        circle(cx - s * 0.5f, cy + s * 0.14f, s * 0.4f);
        quad(cx - s * 0.5f, cy + s * 0.05f, s * 2.6f, s * 0.49f);
    }
    p_fill(col);
}

static void stars(struct canvas *c, struct rect r, int n, double t, float move) {
    for (int k = 0; k < 3; k++) {
        p_begin(c);
        for (int i = k; i < n; i += 3) {
            float x = frac(rnd(i * 2) - t * move * (0.4f + 0.3f * k)) * r.w,
                  y = rnd(i * 2 + 1) * r.h * (move ? 1 : 0.62f);
            circle(r.x + x, r.y + y, r.h * (0.0035f + 0.0022f * k));
        }
        p_fill(alpha(0xFFFFFFFF, 0.42f + 0.2f * k + 0.2f * sw(t, 3.1f + k * 1.7f, k * 0.3f)));
    }
}

static void moon(struct canvas *c, float x, float y, float s, color sky) {
    glow(c, x, y, s * 3, 0xFFDDE6FF, 0.16f);
    disc(c, x, y, s, 0xFFF3F1E2);
    disc(c, x + s * 0.42f, y - s * 0.24f, s * 0.86f, mix(sky, 0xFFF3F1E2, 0.06f));
}

static void skyline(struct canvas *c, struct rect r, float base, float many, color col, color lamp, double t) {
    float h = r.h, x = -0.05f;
    p_begin(c);
    for (int i = 0; x < r.w / h; i++) {
        float w = 0.09f + 0.1f * rnd(i * 3), k = (0.14f + 0.34f * rnd(i * 3 + 1)) * (0.5f + 0.5f * many);
        quad(r.x + x * h, r.y + (base - k) * h, w * h, k * h + 1);
        if (rnd(i * 3 + 2) > 0.7f)
            quad(r.x + (x + w * 0.46f) * h, r.y + (base - k - 0.06f) * h, w * 0.08f * h, 0.06f * h);
        x += w + 0.012f + 0.03f * rnd(i * 17);
    }
    p_fill(col);
    x = -0.05f;
    p_begin(c);
    for (int i = 0; x < r.w / h; i++) {
        float w = 0.09f + 0.1f * rnd(i * 3), k = (0.14f + 0.34f * rnd(i * 3 + 1)) * (0.5f + 0.5f * many);
        int cols = (int)(w / 0.032f), rows = (int)(k / 0.045f);
        for (int a = 0; a < cols; a++)
            for (int b = 0; b < rows; b++) {
                int id = i * 97 + a * 13 + b;
                if (rnd(id + (int)(t / 9 + rnd(id) * 9) * 5) < 0.5f) continue;
                quad(r.x + (x + 0.012f + a * 0.031f) * h, r.y + (base - k + 0.02f + b * 0.042f) * h, 0.013f * h,
                    0.018f * h);
            }
        x += w + 0.012f + 0.03f * rnd(i * 17);
    }
    p_fill(lamp);
}

static void sea(struct canvas *c, struct rect r, float top, const struct look *l, float size, double t) {
    float h = r.h;
    fill(c, R(r.x, r.y + top * h, r.w, r.h - top * h), mix(l->sea, l->c, 0.35f));
    int n = 5, k = MAX(16, (int)(r.w / h * (h > 300 ? 36 : 18)));
    for (int i = 0; i < n; i++) {
        float f = (i + 0.4f) / n, y = top + (1 - top) * f * f * 0.98f + 0.012f,
              a = (0.006f + 0.02f * f) * (0.6f + size), len = 0.16f + 0.4f * f;
        float m =
            (float)fmod(t * (0.03f + 0.05f * f) * (i & 1 ? 1 : -0.7f), len * 40) + rnd(i) * 3 + 0.02f * sw(t, 5 + i, 0);
        p_begin(c);
        p_move(r.x, r.y + h);
        for (int j = 0; j <= k; j++) {
            float x = r.w / h * j / k, w = sinf((x + m) / len * 6.28318f);
            p_line(r.x + x * h, r.y + (y - a * (w > 0 ? w * w : w * 0.5f) - 0.006f * sw(t, 4 + i, i * 0.2f)) * h);
        }
        p_line(r.x + r.w, r.y + h);
        p_close();
        p_fill(mix(mix(l->sea, l->c, 0.3f), mix(l->sea, 0xFF000000, 0.35f), f));
    }
}

static void gleam(struct canvas *c, struct rect r, float x, float top, color col,
    double t) {  // the light of the sun or moon on the water
    p_begin(c);
    for (int i = 0; i < 9; i++) {
        float f = i / 9.0f, w = (0.03f + 0.08f * f) * (0.7f + 0.3f * sw(t, 2 + rnd(i), rnd(i * 5))),
              y = top + (1 - top) * (0.05f + f * 0.9f);
        quad(r.x + (x - w + 0.01f * sw(t, 3, rnd(i))) * r.h, r.y + y * r.h, 2 * w * r.h, r.h * 0.008f);
    }
    p_fill(col);
}

static void boat(struct canvas *c, float x, float y, float s, double t, color hull) {
    float a = 0.07f * sw(t, 5.5f, 0), ca = cosf(a), sa = sinf(a);
#define PT(px, py) x + ((px) * ca - (py) * sa) * s, y + ((px) * sa + (py) * ca) * s
    y += s * 0.03f * sw(t, 4.1f, 0.3f);
    p_begin(c);
    p_move(PT(0.02f, -1.02f));
    p_quad(PT(0.5f, -0.6f), PT(0.44f, -0.16f));
    p_line(PT(0.02f, -0.16f));
    p_close();
    p_fill(0xFFFDF6E6);
    p_begin(c);
    p_move(PT(-0.03f, -0.9f));
    p_quad(PT(-0.3f, -0.5f), PT(-0.36f, -0.16f));
    p_line(PT(-0.03f, -0.16f));
    p_close();
    p_fill(0xFFE9B872);
    p_begin(c);
    p_move(PT(-0.5f, -0.1f));
    p_line(PT(0.56f, -0.1f));
    p_quad(PT(0.44f, 0.12f), PT(0.3f, 0.14f));
    p_line(PT(-0.34f, 0.14f));
    p_quad(PT(-0.46f, 0.06f), PT(-0.5f, -0.1f));
    p_close();
    p_fill(hull);
#undef PT
}

static void bird_line(float x, float y, float s, float f) {
    p_move(x - s, y - s * 0.35f * f);
    p_quad(x - s * 0.45f, y - s * 0.5f * f - s * 0.1f, x, y);
    p_quad(x + s * 0.45f, y - s * 0.5f * f - s * 0.1f, x + s, y - s * 0.35f * f);
}

static void birds(struct canvas *c, struct rect r, float many, float size, color col, double t, int seed, bool glide) {
    float wide = r.w / r.h + 0.6f;
    int n = 2 + (int)(many * 6);
    p_begin(c);
    for (int i = 0; i < n; i++) {
        float x = frac(rnd(seed + i) + t * (0.012f + 0.01f * rnd(seed + i * 3))) * wide - 0.3f,
              y = 0.1f + 0.3f * rnd(seed + i * 5) + 0.03f * sw(t, 5, rnd(i));
        float f = glide && frac(t / 7 + rnd(i)) < 0.6f ? 0.6f : sw(t, 0.45f + 0.2f * rnd(i), rnd(i * 9));
        bird_line(r.x + x * r.h, r.y + y * r.h, size * r.h * (0.7f + 0.5f * rnd(i * 2)), f);
    }
    p_stroke(MAX(1, r.h * 0.009f), col);
}

static void flame(struct canvas *c, float x, float y, float s, double t) {
    static const color COL[] = { 0xFFE2571E, 0xFFF79A2B, 0xFFFFD75E };
    for (int i = 0; i < 3; i++) {
        float k = s * (1 - 0.28f * i), w = k * 0.46f, a = k * 0.1f * sw(t, 0.62f + 0.13f * i, i * 0.3f),
              b = 1 + 0.1f * sw(t, 0.41f, i * 0.37f);
        p_begin(c);
        p_move(x, y);
        p_cubic(x - w * 1.3f, y - k * 0.05f, x - w * 0.9f, y - k * 0.6f, x - w * 0.24f + a * 0.4f, y - k * 0.72f);
        p_quad(x - w * 0.2f + a, y - k * 0.85f, x + a * 1.6f, y - k * 1.16f * b);
        p_quad(x + w * 0.34f + a, y - k * 0.8f, x + w * 0.5f + a * 0.4f, y - k * 0.62f);
        p_cubic(x + w * 1.1f, y - k * 0.42f, x + w * 1.2f, y - k * 0.02f, x, y);
        p_close();
        p_fill(COL[i]);
    }
}

static void fire(struct canvas *c, float x, float y, float s, double t) {
    glow(c, x, y - s * 0.4f, s * (2.4f + 0.12f * sw(t, 0.7f, 0)), 0xFFFF9A3C, 0.3f);
    flame(c, x - s * 0.24f, y, s * 0.62f, t + 3);
    flame(c, x + s * 0.26f, y, s * 0.56f, t * 1.1 + 7);
    flame(c, x, y, s, t);
    line(c, x - s * 0.55f, y + s * 0.06f, x + s * 0.5f, y - s * 0.06f, s * 0.13f, 0xFF5B3820);
    line(c, x - s * 0.5f, y - s * 0.06f, x + s * 0.55f, y + s * 0.07f, s * 0.13f, 0xFF744A2A);
    p_begin(c);
    for (int i = 0; i < 7; i++) {
        float f = frac(t * (0.22f + 0.1f * rnd(i)) + rnd(i * 3));
        circle(
            x + s * (rnd(i * 7) - 0.5f + 0.2f * sw(t, 1.7f, rnd(i))), y - s * (0.7f + 1.3f * f), s * 0.028f * (1 - f));
    }
    p_fill(0xFFFFC865);
}

static void train(struct canvas *c, struct rect r, float y, color body, double t) {
    float h = r.h, wide = r.w / h, len = 0.36f, all = 5 * len, x = frac(t / 26) * (wide + all * 2.2f) - all;
    fill(c, R(r.x, r.y + y * h, r.w, h * 0.012f), body);
    p_begin(c);
    for (float p = 0.08f; p < wide; p += 0.34f) quad(r.x + p * h, r.y + y * h, 0.022f * h, h);
    p_fill(body);
    for (int i = 0; i < 5; i++) {
        struct rect w = R(r.x + (x - i * len) * h, r.y + (y - 0.085f) * h, (len - 0.012f) * h, 0.08f * h);
        round_fill(c, w, 0.02f * h, i ? mix(body, 0xFFC0453A, 0.75f) : 0xFFC0453A);
        p_begin(c);
        for (int j = 0; j < 6; j++) quad(w.x + (0.022f + j * 0.054f) * h, w.y + 0.02f * h, 0.036f * h, 0.026f * h);
        p_fill(0xFFFFE6A3);
    }
}

static void plane(struct canvas *c, struct rect r, double t) {
    float h = r.h, f = frac(t / 38), x = r.x + (r.w / h + 0.6f) * f * h - 0.3f * h, y = r.y + h * (0.3f - 0.14f * f),
          s = 0.09f * h;
    p_begin(c);
    p_move(x - s * 0.9f, y);
    p_line(x - s * 9, y + s * 0.9f);
    p_line(x - s * 9, y + s * 1.1f);
    p_close();
    p_fill(0x66FFFFFF);
    p_begin(c);
    p_move(x + s, y - s * 0.16f);
    p_quad(x + s * 1.1f, y - s * 0.02f, x + s * 0.8f, y + s * 0.02f);
    p_line(x - s * 0.9f, y + s * 0.14f);
    p_line(x - s * 1.25f, y - s * 0.32f);
    p_line(x - s * 1.02f, y - s * 0.36f);
    p_line(x - s * 0.72f, y - s * 0.02f);
    p_close();
    p_fill(0xFFF4F7FB);
    p_begin(c);
    p_move(x + s * 0.2f, y);
    p_line(x - s * 0.42f, y + s * 0.62f);
    p_line(x - s * 0.62f, y + s * 0.62f);
    p_line(x - s * 0.3f, y + s * 0.02f);
    p_close();
    p_fill(0xFFCBD6E3);
}

static void whale(struct canvas *c, struct rect r, float x, float y, color col, double t) {
    float h = r.h, f = frac(t / 14), up = f < 0.42f ? sinf(f / 0.42f * 3.14159f) : 0, s = 0.13f * h;
    if (up <= 0.02f) return;
    x = r.x + x * h, y = r.y + y * h;
    struct box o = clip_to(c, R(r.x, r.y, r.w, y - r.y + s * 0.1f));
    y += s * 1.2f * (1 - up);
    p_begin(c);
    p_move(x - s * 0.13f, y + s);
    p_quad(x - s * 0.16f, y - s * 0.3f, x - s * 0.05f, y - s * 0.62f);
    p_quad(x - s * 0.5f, y - s * 1.12f, x - s * 0.95f, y - s * 0.92f);
    p_quad(x - s * 0.5f, y - s * 0.78f, x, y - s * 0.74f);
    p_quad(x + s * 0.5f, y - s * 0.78f, x + s * 0.95f, y - s * 0.92f);
    p_quad(x + s * 0.5f, y - s * 1.12f, x + s * 0.05f, y - s * 0.62f);
    p_quad(x + s * 0.16f, y - s * 0.3f, x + s * 0.13f, y + s);
    p_close();
    p_fill(col);
    c->clip = o;
}

static void fall(struct canvas *c, struct rect r, float x, float top, float bottom, float w, double t) {
    float h = r.h, k = bottom - top;
    p_begin(c);
    p_move(r.x + (x - w * 0.4f) * h, r.y + top * h);
    p_line(r.x + (x + w * 0.4f) * h, r.y + top * h);
    p_line(r.x + (x + w * 0.6f) * h, r.y + bottom * h);
    p_line(r.x + (x - w * 0.6f) * h, r.y + bottom * h);
    p_close();
    p_fill_grad(0xFFDDF1FA, 0xFF9FD2EA, 0, r.y + top * h, 0, r.y + bottom * h);
    p_begin(c);
    for (int i = 0; i < 16; i++) {
        float f = frac(rnd(i) + t * (0.55f + 0.3f * rnd(i * 3))), u = (rnd(i * 5) - 0.5f) * w, y = top + k * f;
        p_move(r.x + (x + u * (0.8f + 0.3f * f)) * h, r.y + y * h);
        p_line(r.x + (x + u * (0.84f + 0.34f * f)) * h, r.y + MIN(bottom, y + k * 0.22f) * h);
    }
    p_stroke(MAX(1, h * 0.008f), 0xBBFFFFFF);
    for (int i = 0; i < 6; i++)
        disc(c, r.x + (x + (rnd(i) - 0.5f) * w * 1.8f) * h, r.y + (bottom - 0.01f * sw(t, 1.3f, rnd(i * 3))) * h,
            h * (0.03f + 0.025f * rnd(i * 7)), 0x55FFFFFF);
}

static void stream(struct canvas *c, struct rect r, float top, color water, double t) {
    float h = r.h, wide = r.w / h, x0 = wide * 0.62f, k = 1 - top;
    p_begin(c);
    p_move(r.x + (x0 - 0.02f) * h, r.y + top * h);
    p_cubic(r.x + (x0 - 0.3f) * h, r.y + (top + k * 0.3f) * h, r.x + (x0 + 0.24f) * h, r.y + (top + k * 0.5f) * h,
        r.x + (x0 - 0.75f) * h, r.y + h);
    p_line(r.x + (x0 + 0.3f) * h, r.y + h);
    p_cubic(r.x + (x0 + 0.6f) * h, r.y + (top + k * 0.5f) * h, r.x + (x0 - 0.12f) * h, r.y + (top + k * 0.3f) * h,
        r.x + (x0 + 0.03f) * h, r.y + top * h);
    p_close();
    p_fill(water);
    p_begin(c);
    for (int i = 0; i < 14; i++) {
        float f = frac(rnd(i) + t * 0.11f), y = top + k * f * f, w = 0.02f + 0.1f * f,
              m = x0 + (f < 0.3f ? -0.05f * f : 0.02f - 0.3f * (f - 0.4f) * f) + (rnd(i * 3) - 0.5f) * 0.6f * f;
        quad(r.x + (m - w) * h, r.y + y * h, 2 * w * h, h * 0.006f);
    }
    p_fill(0x88FFFFFF);
}

static void pond(struct canvas *c, struct rect r, color water, double t) {
    float h = r.h, x = r.x + r.w * 0.34f, y = r.y + 0.9f * h;
    p_begin(c);
    p_move(x + 0.62f * h, y), p_arc(x, y, 0.62f * h, 0.085f * h, 0, 6.2831853f), p_close();
    p_fill(water);
    float f = frac(t / 5);
    p_begin(c);
    p_move(x + (0.1f + 0.3f * f) * h, y),
        p_arc(x + 0.02f * h, y, (0.05f + 0.33f * f) * h, (0.008f + 0.045f * f) * h, 0, 6.2831853f);
    p_stroke(1, alpha(0xFFFFFFFF, 0.4f * (1 - f)));
    p_begin(c);
    for (int i = 0; i < 4; i++) {
        float px = x + (-0.4f + 0.25f * i + 0.05f * rnd(i)) * h, py = y + (rnd(i * 3) - 0.5f) * 0.07f * h;
        p_move(px, py), p_arc(px, py, 0.055f * h, 0.018f * h, 0.3f, 6), p_close();
    }
    p_fill(0xFF4F9A54);
    float fx = x - 0.14f * h, fy = y - 0.03f * h, s = 0.034f * h, b = 1 + 0.12f * MAX(0, sw(t, 1.1f, 0));
    p_begin(c);
    p_move(fx + s * 1.3f, fy), p_arc(fx, fy, s * 1.3f, s * 0.9f, 0, 6.2831853f), p_close();
    circle(fx - s * 0.6f, fy - s * 0.85f, s * 0.42f);
    circle(fx + s * 0.6f, fy - s * 0.85f, s * 0.42f);
    p_fill(0xFF69B84C);
    p_begin(c);
    p_move(fx + s * 0.8f * b, fy + s * 0.35f), p_arc(fx, fy + s * 0.35f, s * 0.8f * b, s * 0.5f * b, 0, 6.2831853f),
        p_close();
    p_fill(0xFFCBE6A0);
    disc(c, fx - s * 0.6f, fy - s * 0.95f, s * 0.18f, 0xFF14220E);
    disc(c, fx + s * 0.6f, fy - s * 0.95f, s * 0.18f, 0xFF14220E);
}

static void farm(struct canvas *c, struct rect r, color dark) {
    float h = r.h, x = r.x + r.w * 0.7f, y = r.y + 0.86f * h, s = 0.3f * h;
    p_begin(c);
    p_move(x - s * 0.6f, y);
    p_line(x - s * 0.6f, y - s * 0.5f);
    p_line(x - s * 0.38f, y - s * 0.82f);
    p_line(x, y - s);
    p_line(x + s * 0.38f, y - s * 0.82f);
    p_line(x + s * 0.6f, y - s * 0.5f);
    p_line(x + s * 0.6f, y);
    p_close();
    p_fill(0xFFB5443A);
    round_fill(c, R(x - s * 0.22f, y - s * 0.46f, s * 0.44f, s * 0.46f), 1, 0xFF7E2C26);
    line(c, x - s * 0.22f, y - s * 0.46f, x + s * 0.22f, y, s * 0.03f, 0xFFF2E3D0);
    line(c, x + s * 0.22f, y - s * 0.46f, x - s * 0.22f, y, s * 0.03f, 0xFFF2E3D0);
    disc(c, x, y - s * 0.7f, s * 0.09f, 0xFFF2E3D0);
    p_begin(c);
    for (int i = 0; i < 9; i++) quad(r.x + r.w * 0.7f - (0.4f + i * 0.13f) * h, y - 0.08f * h, 0.014f * h, 0.1f * h);
    quad(r.x + r.w * 0.7f - 1.5f * h, y - 0.06f * h, 1.14f * h, 0.012f * h);
    quad(r.x + r.w * 0.7f - 1.5f * h, y - 0.025f * h, 1.14f * h, 0.012f * h);
    p_fill(mix(dark, 0xFFE8D9BF, 0.7f));
}

static void road(struct canvas *c, struct rect r, bool night, double t) {
    float h = r.h, wide = r.w / h + 0.8f;
    struct rect b = R(r.x, r.y + 0.9f * h, r.w, 0.1f * h);
    fill(c, b, night ? 0xFF15171F : 0xFF4A4E57);
    p_begin(c);
    for (float x = 0.05f; x < r.w / h; x += 0.2f) quad(r.x + x * h, b.y + 0.045f * h, 0.1f * h, 0.008f * h);
    p_fill(0xAAFFFFFF);
    static const color CAR[] = { 0xFFD0493F, 0xFF3D7CC9, 0xFFE3B23C, 0xFF58A86B };
    for (int i = 0; i < 3; i++) {
        bool left = i & 1;
        float f = frac(t * (0.045f + 0.02f * rnd(i)) + rnd(i * 5)), x = r.x + ((left ? 1 - f : f) * wide - 0.4f) * h,
              y = b.y + (left ? 0.028f : 0.075f) * h, s = 0.1f * h, d = left ? -1 : 1;
        if (night) {
            p_begin(c);
            p_move(x + d * s * 0.95f, y - s * 0.2f);
            p_line(x + d * s * 3.6f, y - s * 0.55f);
            p_line(x + d * s * 3.6f, y + s * 0.3f);
            p_close();
            p_fill_grad(0x66FFF0B8, 0x00FFF0B8, x + d * s, 0, x + d * s * 3.6f, 0);
        }
        round_fill(c, R(x - s, y - s * 0.4f, 2 * s, s * 0.4f), s * 0.12f, CAR[i]);
        round_fill(c, R(x - s * 0.55f, y - s * 0.72f, s * 1.15f, s * 0.4f), s * 0.16f, CAR[i]);
        round_fill(c, R(x - s * 0.42f, y - s * 0.65f, s * 0.9f, s * 0.24f), s * 0.08f, night ? 0xFFFFE3A0 : 0xFFD5E8F5);
        disc(c, x - s * 0.55f, y, s * 0.18f, 0xFF101218);
        disc(c, x + s * 0.55f, y, s * 0.18f, 0xFF101218);
    }
}

static void tent(struct canvas *c, float x, float y, float s, bool dark) {
    if (dark) glow(c, x, y - s * 0.3f, s * 1.1f, 0xFFFFD27A, 0.2f);
    p_begin(c);
    p_move(x - s * 0.8f, y), p_line(x, y - s * 0.86f), p_line(x + s * 1.15f, y - s * 0.74f), p_line(x + s * 1.5f, y),
        p_close();
    p_fill(0xFFB9682B);
    p_begin(c);
    p_move(x - s * 0.8f, y), p_line(x, y - s * 0.86f), p_line(x + s * 0.8f, y), p_close();
    p_fill(0xFFE8913C);
    p_begin(c);
    p_move(x - s * 0.24f, y), p_quad(x - s * 0.06f, y - s * 0.4f, x, y - s * 0.72f),
        p_quad(x + s * 0.06f, y - s * 0.4f, x + s * 0.24f, y), p_close();
    p_fill(0xFF5A2E14);
    line(c, x, y - s * 0.86f, x, y - s * 0.96f, s * 0.03f, 0xFF5A2E14);
    line(c, x - s * 0.62f, y - s * 0.2f, x - s * 1.02f, y + s * 0.02f, s * 0.015f, 0xFFE9DCC8);
}

static void drive(struct canvas *c, struct rect r, bool dark, double t) {  // the road under one's own car
    float h = r.h, wide = r.w / h, y = r.y + 0.985f * h, x = r.x + r.w * 0.44f, s = 0.16f * h,
          b = 0.006f * h * sw(t, 0.7f, 0);
    fill(c, R(r.x, r.y + 0.88f * h, r.w, 0.12f * h), dark ? 0xFF1E1B2A : 0xFF4A4E57);
    p_begin(c);
    for (float p = -0.4f + 0.4f * (1 - frac(t * 1.6)); p < wide; p += 0.4f)
        quad(r.x + p * h, r.y + 0.935f * h, 0.2f * h, 0.01f * h);
    p_fill(0xBBFFFFFF);
    p_begin(c);
    for (float p = -2.2f + 2.2f * (1 - frac(t * 0.29)); p < wide; p += 2.2f)
        quad(r.x + p * h, r.y + 0.3f * h, 0.018f * h, 0.6f * h),
            quad(r.x + (p - 0.14f) * h, r.y + 0.34f * h, 0.3f * h, 0.014f * h);
    p_fill(dark ? 0xFF1B1428 : 0xFF6A5644);
    if (dark) {
        p_begin(c);
        p_move(x + s * 1.3f, y - s * 0.42f);
        p_line(x + s * 5.4f, y - s * 0.9f);
        p_line(x + s * 5.4f, y + s * 0.1f);
        p_line(x + s * 1.3f, y - s * 0.26f);
        p_close();
        p_fill_grad(0x77FFF0B8, 0x00FFF0B8, x + s * 1.3f, 0, x + s * 5.4f, 0);
    }
    round_fill(c, R(x - s * 1.3f, y - s * 0.62f + b, s * 2.64f, s * 0.5f), s * 0.14f, 0xFFD9543F);
    p_begin(c);
    p_move(x - s * 0.95f, y - s * 0.56f + b), p_quad(x - s * 0.8f, y - s * 1.05f + b, x - s * 0.5f, y - s * 1.06f + b),
        p_line(x + s * 0.3f, y - s * 1.06f + b),
        p_quad(x + s * 0.56f, y - s * 1.02f + b, x + s * 0.8f, y - s * 0.56f + b), p_close();
    p_fill(0xFFD9543F);
    p_begin(c);
    p_move(x - s * 0.78f, y - s * 0.6f + b), p_quad(x - s * 0.66f, y - s * 0.94f + b, x - s * 0.46f, y - s * 0.95f + b),
        p_line(x - s * 0.12f, y - s * 0.95f + b), p_line(x - s * 0.12f, y - s * 0.6f + b), p_close();
    p_move(x - s * 0.03f, y - s * 0.6f + b), p_line(x - s * 0.03f, y - s * 0.95f + b),
        p_line(x + s * 0.26f, y - s * 0.95f + b),
        p_quad(x + s * 0.44f, y - s * 0.9f + b, x + s * 0.6f, y - s * 0.6f + b), p_close();
    p_fill(dark ? 0xFFFFE3A0 : 0xFFD5E8F5);
    round_fill(c, R(x - s * 0.7f, y - s * 1.2f + b, s * 0.8f, s * 0.13f), s * 0.04f, 0xFF7A5235);
    for (int i = -1; i <= 1; i += 2) {
        float cx = x + i * s * 0.78f, a = (float)fmod(t * 9, 6.2831853);
        disc(c, cx, y - s * 0.12f, s * 0.24f, 0xFF14151C);
        disc(c, cx, y - s * 0.12f, s * 0.12f, 0xFFB9BFCC);
        line(c, cx - cosf(a) * s * 0.1f, y - s * 0.12f - sinf(a) * s * 0.1f, cx + cosf(a) * s * 0.1f,
            y - s * 0.12f + sinf(a) * s * 0.1f, s * 0.03f, 0xFF5A6070);
    }
}

static void under_water(struct canvas *c, struct rect r, const struct scenery *s, double t) {
    float h = r.h, wide = r.w / h;
    for (int i = 0; i < 5; i++) {
        float x = wide * (i + 0.3f) / 5 + 0.05f * sw(t, 9 + i, rnd(i)), w = 0.06f + 0.07f * rnd(i * 3);
        p_begin(c);
        p_move(r.x + x * h, r.y);
        p_line(r.x + (x + w) * h, r.y);
        p_line(r.x + (x + w * 2 + 0.3f) * h, r.y + h);
        p_line(r.x + (x + 0.2f) * h, r.y + h);
        p_close();
        p_fill_grad(alpha(0xFFE2FBFF, 0.13f + 0.05f * sw(t, 5, rnd(i))), 0x00E2FBFF, 0, r.y, 0, r.y + h);
    }
    if (s->whale) {
        float x = r.x + (wide + 1.6f) * frac(t / 60 + 0.45f) * h - 0.8f * h,
              y = r.y + (0.36f + 0.03f * sw(t, 8, 0)) * h, k = 0.42f * h, f = 0.1f * sw(t, 3.4f, 0);
        p_begin(c);
        p_move(x + k * 0.95f, y);
        p_cubic(x + k * 0.8f, y - k * 0.34f, x + k * 0.1f, y - k * 0.36f, x - k * 0.65f, y - k * 0.04f);
        p_line(x - k * 1.02f, y - k * (0.2f - f));
        p_quad(x - k * 0.92f, y + k * f, x - k * 1.02f, y + k * (0.18f + f));
        p_line(x - k * 0.62f, y + k * 0.06f);
        p_cubic(x - k * 0.1f, y + k * 0.26f, x + k * 0.7f, y + k * 0.3f, x + k * 0.95f, y);
        p_close();
        p_fill(0xFF1C4C70);
        p_begin(c);
        p_move(x + k * 0.9f, y + k * 0.06f);
        p_cubic(x + k * 0.6f, y + k * 0.24f, x + k * 0.1f, y + k * 0.23f, x - k * 0.2f, y + k * 0.14f);
        p_cubic(x + k * 0.2f, y + k * 0.16f, x + k * 0.6f, y + k * 0.12f, x + k * 0.9f, y + k * 0.06f);
        p_close();
        p_fill(0xFF6FA3BF);
        disc(c, x + k * 0.68f, y - k * 0.02f, k * 0.024f, 0xFFEAF6FF);
    }
    static const color FISH[] = { 0xFFF2A33C, 0xFFEE6C5A, 0xFF8FD3E8, 0xFFF4D35E };
    for (int i = 0; i < 6; i++) {
        bool left = i % 2;
        float f = frac(t * (0.012f + 0.012f * rnd(i)) + rnd(i * 7)),
              x = r.x + ((left ? 1 - f : f) * (wide + 0.4f) - 0.2f) * h,
              y = r.y + (0.25f + 0.5f * rnd(i * 5) + 0.02f * sw(t, 3, rnd(i))) * h,
              k = (0.022f + 0.014f * rnd(i * 11)) * h * (left ? -1 : 1), a = 0.3f * sw(t, 0.6f, rnd(i));
        p_begin(c);
        p_move(x + k * 1.4f, y);
        p_quad(x, y - fabsf(k) * 1.1f, x - k, y);
        p_line(x - k * 1.8f, y - fabsf(k) * (0.6f + a));
        p_line(x - k * 1.8f, y + fabsf(k) * (0.6f - a));
        p_line(x - k, y);
        p_quad(x, y + fabsf(k) * 1.1f, x + k * 1.4f, y);
        p_close();
        p_fill(FISH[i & 3]);
    }
    hills(c, r, 1, 0.16f, 40, 0, 0xFF0A3B52, 0xFF05263C);
    p_begin(c);
    for (int i = 0; i < (int)(wide * 5); i++) {
        float x = (i + rnd(i)) / 5, l = 0.1f + 0.18f * rnd(i * 3), a = 0.05f * sw(t, 4, rnd(i * 5));
        p_move(r.x + (x - 0.012f) * h, r.y + h);
        p_quad(r.x + (x - 0.02f + a) * h, r.y + (1 - l * 0.5f) * h, r.x + (x + a * 1.8f) * h, r.y + (1 - l) * h);
        p_quad(r.x + (x + 0.03f + a) * h, r.y + (1 - l * 0.5f) * h, r.x + (x + 0.014f) * h, r.y + h);
        p_close();
    }
    p_fill(0xFF1B7A63);
    p_begin(c);
    int n = 8 + (int)(s->bubbles * 34);
    for (int i = 0; i < n; i++) {
        float f = frac(rnd(i) + t * (0.05f + 0.06f * rnd(i * 3)));
        circle(r.x + (rnd(i * 7) * wide + 0.02f * sw(t, 1.7f, rnd(i))) * h, r.y + (1.02f - 1.05f * f) * h,
            h * (0.004f + 0.011f * rnd(i * 5)));
    }
    p_stroke(MAX(1, h * 0.004f), 0xAAE8FBFF);
}

static void in_space(struct canvas *c, struct rect r, double t) {
    float h = r.h, w = r.w;
    glow(c, r.x + w * 0.25f, r.y + h * 0.7f, h * 0.7f, 0xFF7A3FD0, 0.16f);
    glow(c, r.x + w * 0.62f, r.y + h * 0.2f, h * 0.55f, 0xFF2F7FD8, 0.14f);
    stars(c, r, 40 + (int)(w / h * 30), t, 0.012f);
    float x = r.x + w * 0.74f, y = r.y + h * 0.5f, s = h * 0.24f;
    p_begin(c);
    p_move(x + s, y), p_arc(x, y, s, s, 0, 6.2831853f), p_close();
    p_fill_grad(0xFFF0B46A, 0xFF8C3F6E, x - s, y - s, x + s, y + s);
    struct box o = clip_to(c, R(x - s * 2, y - s * 2, s * 4, s * 2));
    for (int i = 0; i < 2; i++) {
        p_begin(c);
        for (int k = 0; k <= 40; k++) {
            float a = k * 6.2831853f / 40, px = cosf(a) * s * 1.75f, py = sinf(a) * s * 0.42f, q = -0.3f;
            float X
            = x + px * cosf(q) - py * sinf(q), Y = y + px * sinf(q) + py * cosf(q);
            if (i ? py >= -0.001f : true) {
                if (!k || (i && py < 0.02f * s && k < 2)) p_move(X, Y);
                else p_line(X, Y);
            } else p_move(X, Y);
        }
        if (i) p_stroke(s * 0.1f, 0xCCEBD3A6);
        c->clip = o;
    }
    float f = frac(t / 23);  // a comet from time to time
    if (f < 0.12f) {
        f /= 0.12f;
        float px = r.x + w * (0.9f - 0.8f * f), py = r.y + h * (0.05f + 0.4f * f);
        p_begin(c);
        p_move(px, py);
        p_line(px + h * 0.5f, py - h * 0.12f);
        p_line(px + h * 0.01f, py + h * 0.012f);
        p_close();
        p_fill_grad(0xFFFFFFFF, 0x00FFFFFF, px, 0, px + h * 0.5f, 0);
    }
}

static void in_cave(struct canvas *c, struct rect r, const struct look *l, double t) {
    float h = r.h, wide = r.w / h;
    glow(c, r.x + r.w * 0.55f, r.y + 0.42f * h, 0.75f * h, 0xFF6FD0EE, 0.42f);
    glow(c, r.x + r.w * 0.18f, r.y + 0.6f * h, 0.45f * h, 0xFF7C6BE8, 0.3f);
    fill(c, R(r.x, r.y + 0.74f * h, r.w, 0.26f * h), alpha(l->sea, 0.8f));
    p_begin(c);
    for (int i = 0; i < (int)(wide * 6) + 1; i++) {
        float x = (i + 0.6f * rnd(i)) / 6, k = 0.12f + 0.34f * rnd(i * 3) * rnd(i * 5 + 1),
              w = 0.05f + 0.06f * rnd(i * 7);
        p_move(r.x + (x - w) * h, r.y);
        p_quad(r.x + (x - w * 0.2f) * h, r.y + k * 0.4f * h, r.x + x * h, r.y + k * h);
        p_quad(r.x + (x + w * 0.2f) * h, r.y + k * 0.4f * h, r.x + (x + w) * h, r.y);
        p_close();
    }
    quad(r.x, r.y, r.w, 0.07f * h);
    for (int i = 0; i < 3; i++) {
        float x = i == 0 ? 0 : i == 1 ? wide : wide * 0.3f, w = i < 2 ? 0.5f : 0.16f, k = i < 2 ? 0.5f : 0.16f;
        p_move(r.x + (x - w) * h, r.y + h);
        p_quad(r.x + (x - w * 0.3f) * h, r.y + (1 - k) * h, r.x + x * h, r.y + (1 - k) * h);
        p_quad(r.x + (x + w * 0.5f) * h, r.y + (1 - k) * h, r.x + (x + w) * h, r.y + h);
        p_close();
    }
    p_fill(l->near);
    for (int i = 0; i < 4; i++) {
        float per = 2.6f + 2 * rnd(i), f = frac(t / per + rnd(i * 3)), x = r.x + r.w * (0.3f + 0.17f * i),
              y = r.y + (0.8f + 0.03f * i) * h;
        if (f < 0.22f) {
            float g = f / 0.22f;
            disc(c, x, r.y + (0.2f + (0.6f + 0.03f * i) * g * g) * h, 0.011f * h, 0xFFBFE9F7);
        } else {
            float g = (f - 0.22f) / 0.78f;
            for (int k = 0; k < 2; k++) {
                float q = (0.03f + 0.2f * g) * (k ? 0.55f : 1) * h;
                p_begin(c);
                p_move(x + q, y), p_arc(x, y, q, q * 0.2f, 0, 6.2831853f), p_close();
                p_stroke(MAX(1, 0.005f * h), alpha(0xFFCDEFFB, 0.7f * (1 - g)));
            }
        }
    }
}

static void fliers(struct canvas *c, struct rect r, float many, double t) {
    int n = 5 + (int)(many * 14);
    for (int i = 0; i < n; i++) {
        float x = r.x + r.w * frac(rnd(i) + 0.03f * sw(t, 11 + 3 * rnd(i), rnd(i * 3))),
              y = r.y + r.h * (0.6f + 0.33f * rnd(i * 5) + 0.05f * sw(t, 5 + 2 * rnd(i), rnd(i * 7)));
        float a = clampf(0.5f + 0.9f * sw(t, 2.4f + 2 * rnd(i), rnd(i * 9)), 0, 1);
        disc(c, x, y, r.h * 0.022f, alpha(0xFFE9F58A, 0.22f * a));
        disc(c, x, y, r.h * 0.007f, alpha(0xFFF6FFB0, a));
    }
}

static void falling(struct canvas *c, struct rect r, const struct scenery *s, double t) {
    float h = r.h, wide = r.w / h;
    if (s->rain) {
        for (int k = 0; k < 2; k++) {
            int n = (int)((8 + 34 * s->rain) * wide * (k ? 0.5f : 0.7f));
            float len = (k ? 0.1f : 0.055f) * (0.7f + 0.6f * s->rain), slant = 0.12f + 0.25f * s->wind;
            p_begin(c);
            for (int i = 0; i < n; i++) {
                float f = frac(rnd(i * 2 + k) + t * (k ? 1.5f : 1.05f) * (0.85f + 0.3f * rnd(i * 5))),
                      x = frac(rnd(i * 3 + k * 7)) * (wide + slant) - slant * f;
                p_move(r.x + x * h, r.y + (f * 1.12f - 0.1f) * h);
                p_line(r.x + (x - len * slant) * h, r.y + (f * 1.12f - 0.1f + len) * h);
            }
            p_stroke(MAX(0.8f, h * (k ? 0.006f : 0.004f)), k ? 0x88DDEBF7 : 0x55DDEBF7);
        }
    }
    if (s->snow) {
        int n = (int)((10 + 40 * s->snow) * wide);
        p_begin(c);
        for (int i = 0; i < n; i++) {
            float f = frac(rnd(i * 2) + t * (0.05f + 0.05f * rnd(i * 5)));
            circle(r.x + (frac(rnd(i * 3) + (0.02f + 0.05f * s->wind) * sw(t, 6 + 3 * rnd(i), rnd(i * 7))) * wide) * h,
                r.y + f * h, h * (0.005f + 0.008f * rnd(i * 11)));
        }
        p_fill(0xEEFFFFFF);
    }
    if (s->wind && !s->rain && !s->snow) {
        p_begin(c);
        int n = 2 + (int)(s->wind * 5);
        for (int i = 0; i < n; i++) {
            float f = frac(rnd(i) + t * (0.1f + 0.1f * s->wind)), x = (f * 1.5f - 0.3f) * wide,
                  y = 0.2f + 0.55f * rnd(i * 3), l = 0.25f + 0.3f * rnd(i * 5);
            p_move(r.x + x * h, r.y + y * h);
            p_quad(r.x + (x + l * 0.5f) * h, r.y + (y - 0.05f) * h, r.x + (x + l) * h, r.y + (y + 0.01f) * h);
        }
        p_stroke(MAX(1, h * 0.006f), 0x66FFFFFF);
        p_begin(c);
        for (int i = 0; i < 4 + (int)(s->wind * 10); i++) {
            float f = frac(rnd(i * 9) + t * (0.06f + 0.09f * s->wind)), x = r.x + (f * 1.2f - 0.1f) * r.w,
                  y = r.y + (0.35f + 0.5f * rnd(i * 3) + 0.05f * sw(t, 2.3f, rnd(i))) * h, a = (float)t * 2 + i,
                  k = 0.014f * h;
            p_move(x + cosf(a) * k, y + sinf(a) * k);
            p_quad(x + cosf(a + 1.6f) * k * 0.7f, y + sinf(a + 1.6f) * k * 0.7f, x - cosf(a) * k, y - sinf(a) * k);
            p_quad(x + cosf(a - 1.6f) * k * 0.7f, y + sinf(a - 1.6f) * k * 0.7f, x + cosf(a) * k, y + sinf(a) * k);
            p_close();
        }
        p_fill(0xCCE8A54B);
    }
}

static void quiet(
    struct canvas *c, struct rect r, const struct scenery *s, double t) {  // music and noise: only lines and light
    float h = r.h, wide = r.w / h;
    if (s->chords)
        for (int i = 0; i < 3; i++) {
            static const color COL[] = { 0xFF7CF0C8, 0xFF8FA8FF, 0xFFE58CF0 };
            int n = MAX(16, (int)(wide * 8));
            float y0 = 0.3f + 0.12f * i, d = 0.2f;
            p_begin(c);
            for (int k = 0; k <= n; k++) {
                float x = wide * k / n,
                      y = y0 + 0.08f * sinf(x * 1.7f + i * 2 + (float)fmod(t * 0.16, 62.83)) +
                    0.05f * sinf(x * 3.1f - (float)fmod(t * 0.11, 62.83));
                if (k) p_line(r.x + x * h, r.y + y * h);
                else p_move(r.x + x * h, r.y + y * h);
            }
            for (int k = n; k >= 0; k--) {
                float x = wide * k / n, y = y0 + d + 0.1f * sinf(x * 1.4f + i + (float)fmod(t * 0.13, 62.83));
                p_line(r.x + x * h, r.y + y * h);
            }
            p_close();
            p_fill_grad(alpha(COL[i], 0.34f * (0.5f + 0.5f * s->chords)), alpha(COL[i], 0), 0, r.y + (y0 - 0.1f) * h, 0,
                r.y + (y0 + d + 0.1f) * h);
        }
    if (s->rings)
        for (int i = 0; i < 4; i++) {
            float f = frac(t / 12 + i / 4.0f), q = f * 0.62f * h;
            p_begin(c);
            circle(r.x + r.w * 0.5f, r.y + 0.52f * h, q + 1);
            p_stroke(h * 0.012f, alpha(0xFFFFE3A8, 0.55f * (1 - f)));
        }
    if (s->noise)
        for (int i = 0; i < 5; i++) {
            int n = MAX(20, (int)(wide * 14));
            p_begin(c);
            for (int k = 0; k <= n; k++) {
                float x = wide * k / n, e = 0.35f + 0.65f * fabsf(sinf(x * 0.9f + i)),
                      y = 0.32f + 0.1f * i +
                    0.055f * e * sinf(x * (5 + i) + (float)fmod(t * (0.6f + 0.1f * i), 62.83) + i * 1.7f);
                if (k) p_line(r.x + x * h, r.y + y * h);
                else p_move(r.x + x * h, r.y + y * h);
            }
            p_stroke(h * 0.011f, alpha(0xFFFFFFFF, 0.14f + 0.07f * i));
        }
}

static void note(struct canvas *c, float x, float y, float s, float a) {
    p_begin(c);
    p_move(x + s * 0.42f, y), p_arc(x, y, s * 0.42f, s * 0.32f, 0, 6.2831853f), p_close();
    quad(x + s * 0.3f, y - s * 1.3f, s * 0.12f, s * 1.3f);
    p_move(x + s * 0.3f, y - s * 1.3f);
    p_quad(x + s * 0.5f, y - s * 0.95f, x + s * 0.95f, y - s * 0.8f);
    p_quad(x + s * 0.8f, y - s * 1.1f, x + s * 0.42f, y - s * 1.3f);
    p_close();
    p_fill(alpha(0xFFFFFFFF, a));
}

static void outside(struct canvas *c, struct rect r, const struct scenery *s, double t) {
    const struct look *l = &LOOKS[s->sky];
    float h = r.h, wide = r.w / h, shift = (float)fmod(t * 0.12 * s->ride, 6283.2);
    bool dark = dark_sky(s->sky);
    round_grad(c, R(r.x, r.y, r.w, h * 0.5f + 1), 0, l->a, l->b);
    round_grad(c, R(r.x, r.y + h * 0.5f, r.w, h * 0.5f), 0, l->b, l->c);
    if (s->sky == SKY_DEEP) {
        under_water(c, r, s, t);
        quiet(c, r, s, t);
        return;
    }
    if (s->sky == SKY_SPACE) {
        in_space(c, r, t);
        quiet(c, r, s, t);
        return;
    }
    if (s->sky == SKY_CAVE) {
        in_cave(c, r, l, t);
        quiet(c, r, s, t);
        return;
    }
    float mx = wide * 0.8f;
    if (!s->plain && (s->sky == SKY_NIGHT || s->sky == SKY_DUSK || s->sky == SKY_QUIET))
        stars(c, r, s->sky == SKY_DUSK ? 24 : 30 + (int)(wide * 22), t, 0);
    if (s->sky == SKY_NIGHT) moon(c, r.x + mx * h, r.y + 0.24f * h, 0.085f * h, l->a);
    if (s->sky == SKY_DUSK) {
        glow(c, r.x + mx * h, r.y + 0.6f * h, 0.42f * h, 0xFFFFD08A, 0.4f);
        disc(c, r.x + mx * h, r.y + 0.6f * h, 0.1f * h, 0xFFFFE3AE);
    }
    if (s->sky == SKY_DAY || s->sky == SKY_FOREST) {
        glow(c, r.x + mx * h, r.y + 0.22f * h, 0.3f * h, 0xFFFFF3C4, 0.5f);
        disc(c, r.x + mx * h, r.y + 0.22f * h, 0.085f * h, 0xFFFFF6D6);
    }
    if (s->flash > 0.01f) {
        fill(c, r, alpha(0xFFDDE6FF, 0.55f * s->flash));
        float x = r.x + (0.2f + 0.6f * rnd((int)(t / 3))) * r.w, y = r.y;
        p_begin(c);
        p_move(x, y);
        for (int i = 0; i < 6; i++) p_line(x += (rnd((int)(t / 3) * 7 + i) - 0.5f) * 0.16f * h, y += 0.11f * h);
        p_stroke(h * 0.012f * s->flash + 0.5f, alpha(0xFFFFFFFF, s->flash));
    }
    if (s->plane) plane(c, r, t);
    bool heavy = s->sky == SKY_STORM || s->sky == SKY_GREY;
    if (s->rain || (s->sky != SKY_NIGHT && s->sky != SKY_QUIET))
        clouds(c, r, heavy ? 3 + (int)(wide * 1.6f) : 2 + (int)(wide * 0.6f), heavy ? 0.02f : 0.1f,
            0.004f + 0.012f * s->wind + 0.02f * s->ride,
            dark ? alpha(mix(l->a, l->c, 0.55f), 0.85f) : alpha(0xFFFFFFFF, heavy ? 0.4f : 0.75f), t, 3);
    if (s->birds) birds(c, r, s->birds, 0.035f, dark ? 0xFF0C1022 : 0xFF37465C, t, 60, false);
    bool water = s->sea > 0;
    if (s->sky != SKY_QUIET || s->trees || s->rain) {
        hills(c, r, water ? 0.64f : 0.72f, 0.3f, 5, shift * 0.15f, l->far, mix(l->far, l->c, 0.4f));
        if (s->fall) fall(c, r, wide * 0.4f, 0.42f, 0.86f, 0.13f + 0.1f * s->fall, t);
    }
    if (s->city)
        skyline(c, r, water ? 0.66f : 0.88f, s->city,
            dark ? mix(l->mid, 0xFF000000, 0.2f) : mix(l->far, 0xFF33475C, 0.45f), dark ? 0xFFFFD98A : 0xAAE9F4FC, t);
    if (s->train && !s->room) train(c, r, 0.72f, mix(l->mid, 0xFF000000, 0.3f), t);
    if (water) {
        sea(c, r, 0.62f, l, s->sea, t);
        if (s->sky == SKY_NIGHT || s->sky == SKY_DUSK || s->sky == SKY_DAY)
            gleam(c, r, mx, 0.63f, alpha(s->sky == SKY_DUSK ? 0xFFFFD9A0 : 0xFFFFFFFF, 0.45f), t);
        if (s->whale) whale(c, r, wide * 0.26f, 0.8f, mix(l->sea, 0xFF000000, 0.55f), t);
        if (s->boat) boat(c, r.x + (wide * 0.52f + 0.1f * sw(t, 40, 0)) * h, r.y + 0.78f * h, 0.36f * h, t, 0xFF7A3F2E);
        if (s->trees) {  // a palm on the shore
            float x = r.x + 0.24f * h, y = r.y + h, a = 0.03f * h * sw(t, 4, 0) * (0.4f + s->wind);
            p_begin(c);
            p_move(x - 0.5f * h, y), p_quad(x + 0.1f * h, y - 0.16f * h, x + 0.62f * h, y), p_close();
            p_fill(dark ? 0xFF5A4B5E : 0xFFF0DCA8);
            p_begin(c);
            p_move(x, y - 0.05f * h);
            p_quad(x + 0.02f * h, y - 0.4f * h, x + 0.14f * h + a, y - 0.64f * h);
            p_stroke(0.03f * h, dark ? 0xFF2B2030 : 0xFF8A6239);
            for (int i = 0; i < 6; i++) {
                float g = -2.9f + i * 0.5f, px = x + 0.14f * h + a, py = y - 0.64f * h, k = 0.25f * h;
                p_begin(c);
                p_move(px, py);
                p_quad(px + cosf(g) * k * 0.7f, py + sinf(g) * k * 0.9f - 0.03f * h, px + cosf(g) * k * 1.1f + a,
                    py + sinf(g) * k * 0.3f + 0.07f * h);
                p_quad(px + cosf(g) * k * 0.5f, py + sinf(g) * k * 0.5f + 0.02f * h, px, py);
                p_close();
                p_fill(dark ? 0xFF1C2B2C : i & 1 ? 0xFF3E8F4E : 0xFF2F7A41);
            }
        }
    } else if (s->sky != SKY_QUIET || s->trees || s->rain) {
        if (s->trees > 0.3f)
            forest(c, r, 0.8f, 0.14f, 21, shift * 0.45f, 0.2f, s->trees * 0.8f, s->wind, mix(l->tree, l->far, 0.45f), t,
                s->sky == SKY_WINTER || s->sky == SKY_STORM);
        hills(c, r, 0.86f, 0.15f, 21, shift * 0.45f, l->mid, mix(l->mid, l->near, 0.5f));
        if (s->trees) forest(c, r, 0.93f, 0.08f, 33, shift, 0.36f, s->trees, s->wind, l->tree, t, s->sky == SKY_WINTER);
        hills(c, r, 0.97f, 0.1f, 33, shift, l->near, mix(l->near, 0xFF000000, 0.25f));
        if (s->stream) stream(c, r, 0.86f, mix(l->sea, 0xFFFFFFFF, 0.15f), t);
        if (s->pond) pond(c, r, mix(l->sea, 0xFF000000, dark ? 0.1f : 0), t);
        if (s->farm) farm(c, r, l->near);
        if (s->road && !s->room) (s->ride ? drive : road)(c, r, dark, t);
    }
    if (s->gulls) birds(c, r, s->gulls * 0.7f, 0.05f, dark ? 0xFFB9C4D8 : 0xFFFFFFFF, t * 1.2, 90, true);
    if (s->tent) tent(c, r.x + wide * 0.62f * h, r.y + 0.95f * h, 0.36f * h, dark || s->rain);
    if (s->fire && !s->room)
        fire(c, r.x + (water ? 0.6f : wide * 0.5f - (s->tent ? 0.05f : 0)) * h, r.y + 0.93f * h,
            (s->tent ? 0.14f : 0.2f) * h, t);
    if (s->flies && dark) fliers(c, r, s->flies, t);
    quiet(c, r, s, t);
    falling(c, r, s, t);
}

// ---- a room: the same land behind a window ------------------------------------------------------
static void inside_room(struct canvas *c, struct rect r, const struct scenery *s, double t) {
    float h = r.h, wide = r.w / h;
    bool dark = dark_sky(s->sky), warm = s->fire || s->cup || s->disc || s->cat;
    color wall = dark ? (warm ? 0xFF3A2A2C : 0xFF2A2D3C) : 0xFFD9C9B4, frame = dark ? 0xFF5A4038 : 0xFFF7F1E7,
          shade = mix(wall, 0xFF000000, dark ? 0.35f : 0.14f);
    round_grad(c, r, 0, wall, shade);
    // the window
    float ww = MIN(wide * 0.62f, 2.6f), x0 = s->fire ? wide - ww - 0.16f * wide * 0.4f : (wide - ww) / 2;
    if (s->fire && wide > 1.9f) ww = MIN(ww, wide - 1.15f), x0 = 1.0f;
    struct rect w = R(r.x + x0 * h, r.y + 0.09f * h, ww * h, 0.6f * h);
    bool cabin = s->plane && s->ride, coach = s->train && s->ride;
    if (cabin || coach) {
        wall = dark ? (cabin ? 0xFF39415A : 0xFF3A2F3C) : 0xFFE6E9EF,
        frame = dark ? (cabin ? 0xFF6B7694 : 0xFF7A5F58) : 0xFFFFFFFF;
        fill(c, r, wall);
        ww = wide, x0 = 0, w = R(r.x + x0 * h, r.y + (cabin ? 0.12f : 0.1f) * h, ww * h, (cabin ? 0.56f : 0.6f) * h);
    } else round_fill(c, inset(w, -0.035f * h), 0.03f * h, frame);
    struct box o = clip_to(c, w);
    struct scenery k = *s;
    k.room = false;
    k.fire = k.train = k.plane = k.road = 0;
    outside(c, w, &k, t);
    if (cabin) {  // the wing, and the clouds below
        clouds(c, w, 4 + (int)(ww * 1.5f), 0.62f, 0.05f, 0xD8FFFFFF, t, 77);
        p_begin(c);
        p_move(w.x + w.w * 0.42f, w.y + w.h), p_line(w.x + w.w * 0.66f, w.y + w.h * 0.66f),
            p_line(w.x + w.w * 0.7f, w.y + w.h * 0.5f), p_line(w.x + w.w * 0.715f, w.y + w.h * 0.5f),
            p_line(w.x + w.w * 0.71f, w.y + w.h * 0.68f), p_line(w.x + w.w * 0.64f, w.y + w.h), p_close();
        p_fill_grad(0xFFE4E9F1, 0xFF9AA6B8, 0, w.y + w.h * 0.5f, 0, w.y + w.h);
        if (frac(t / 1.6) < 0.12f) glow(c, w.x + w.w * 0.708f, w.y + w.h * 0.5f, 0.06f * h, 0xFFFF5B4D, 0.9f);
    }
    if (s->rain) {  // drops on the glass
        p_begin(c);
        for (int i = 0; i < 26; i++) {
            float f = frac(rnd(i * 3) + (rnd(i * 5) > 0.6f ? t * 0.03f : 0));
            circle(w.x + rnd(i) * w.w, w.y + f * w.h, h * (0.004f + 0.006f * rnd(i * 7)));
        }
        p_fill(0x88E6F2FA);
    }
    c->clip = o;
    if (cabin || coach) {  // the wall has holes, the land behind it goes on
        float pw = cabin ? 0.4f : 1.1f, gap = cabin ? 0.2f : 0.1f, q = cabin ? 0.17f : 0.07f;
        int n = MAX(1, (int)((ww + gap) / (pw + gap)));
        pw = cabin ? pw : (ww + gap) / n - gap;
        float x1 = x0 + (ww - n * (pw + gap) + gap) / 2;
        p_begin(c);
        quad(w.x - 1, w.y - 1, w.w + 2, w.h + 2);
        for (int i = 0; i < n; i++) {
            float a = r.x + (x1 + i * (pw + gap)) * h, b = a + pw * h, e = q * h, y0 = w.y + 0.02f * h,
                  y1 = w.y + w.h - 0.02f * h;
            p_move(a + e, y0), p_line(b - e, y0), p_quad(b, y0, b, y0 + e), p_line(b, y1 - e), p_quad(b, y1, b - e, y1),
                p_line(a + e, y1), p_quad(a, y1, a, y1 - e), p_line(a, y0 + e), p_quad(a, y0, a + e, y0), p_close();
        }
        p_fill_eo(wall);
        for (int i = 0; i < n; i++)
            round_line(c, R(r.x + (x1 + i * (pw + gap)) * h, w.y + 0.02f * h, pw * h, w.h - 0.04f * h), q * h,
                0.022f * h, frame);
    }
    int panes = cabin || coach ? 1 : MAX(1, (int)(ww / 0.8f + 0.5f));
    for (int i = 1; i < panes; i++) fill(c, R(w.x + w.w * i / panes - 0.012f * h, w.y, 0.024f * h, w.h), frame);
    // the sill
    struct rect sill = R(r.x, r.y + 0.8f * h, r.w, 0.2f * h);
    color top = cabin ? (dark ? 0xFF2F3548 : 0xFFC9CFDA)
        : dark        ? 0xFF6B4A38
                      : 0xFFB98A5E,
          low = cabin ? (dark ? 0xFF1F2331 : 0xFFA9B1BF)
        : dark        ? 0xFF3F2A22
                      : 0xFF8A6240;
    round_grad(c, sill, 0, top, low);
    fill(c, R(r.x, sill.y, r.w, 0.012f * h), mix(top, 0xFFFFFFFF, 0.2f));
    float y = sill.y + 0.06f * h;
    if (s->fire) {  // a stove
        struct rect f = R(r.x + 0.14f * h, r.y + 0.2f * h, 0.66f * h, 0.66f * h);
        glow(c, f.x + f.w / 2, f.y + f.h * 0.6f, 0.75f * h, 0xFFFF9A3C, 0.2f);
        fill(c, R(f.x + f.w * 0.42f, r.y, f.w * 0.16f, 0.22f * h), 0xFF22242B);
        round_fill(c, f, 0.05f * h, 0xFF2B2E37);
        struct rect g = R(f.x + 0.07f * h, f.y + 0.12f * h, f.w - 0.14f * h, f.h - 0.22f * h);
        round_fill(c, g, 0.03f * h, 0xFF120C0A);
        o = clip_to(c, g);
        fire(c, g.x + g.w / 2, g.y + g.h - 0.03f * h, 0.24f * h, t);
        c->clip = o;
        round_line(c, g, 0.03f * h, 0.012f * h, 0xFF565B69);
    }
    float x = r.x + (s->fire && wide > 1.9f ? 1.1f : 0.25f) * h, end = r.x + r.w;
    // things stand next to each other as long as there is room
#define PLACE(wd) (x + (wd) * h < end - 0.04f * h ? (x += (wd) * h + 0.14f * h, x - ((wd) * h + 0.14f * h)) : -1)
    float p;
    if (s->cup && (p = PLACE(0.2f)) >= 0) {
        float cx = p + 0.08f * h, k2 = 0.15f * h;
        round_fill(c, R(p - 0.02f * h, y - 0.012f * h, k2 + 0.05f * h, 0.022f * h), 0.01f * h, 0xFFE9E2D6);
        round_line(c, R(p + k2 - 0.02f * h, y - 0.1f * h, 0.055f * h, 0.06f * h), 0.025f * h, 0.014f * h, 0xFFF6F1E8);
        p_begin(c);
        p_move(p, y - 0.13f * h);
        p_line(p + k2, y - 0.13f * h);
        p_quad(p + k2, y - 0.01f * h, p + k2 * 0.72f, y - 0.01f * h);
        p_line(p + k2 * 0.28f, y - 0.01f * h);
        p_quad(p, y - 0.01f * h, p, y - 0.13f * h);
        p_close();
        p_fill(0xFFF6F1E8);
        for (int i = 0; i < 3; i++) {
            float f = frac(t / 5 + i / 3.0f), a = 0.02f * h * sw(t, 2.4f, i * 0.3f);
            p_begin(c);
            p_move(cx + (i - 1) * 0.03f * h, y - (0.15f + 0.06f * f) * h);
            p_cubic(cx + (i - 1) * 0.03f * h + a, y - (0.2f + 0.08f * f) * h, cx + (i - 1) * 0.03f * h - a,
                y - (0.24f + 0.1f * f) * h, cx + (i - 1) * 0.03f * h + a, y - (0.28f + 0.12f * f) * h);
            p_stroke(0.012f * h, alpha(0xFFFFFFFF, 0.35f * sinf(f * 3.14159f)));
        }
    }
    if (s->laptop && (p = PLACE(0.36f)) >= 0) {
        round_fill(c, R(p + 0.03f * h, y - 0.24f * h, 0.3f * h, 0.21f * h), 0.012f * h, 0xFF20232D);
        fill(c, R(p + 0.043f * h, y - 0.228f * h, 0.274f * h, 0.182f * h), 0xFF2F3A5F);
        p_begin(c);
        int typed = (int)(t * 5) % 60;
        for (int i = 0; i < 6; i++) {
            int n = CLAMP(typed - i * 10, 0, 10);
            float wl = (0.05f + 0.17f * rnd(i * 3 + (int)(t / 12))) * n / 10;
            if (n) quad(p + 0.06f * h, y - (0.21f - i * 0.025f) * h, wl * h, 0.01f * h);
        }
        p_fill(0xFF9CC4FF);
        round_fill(c, R(p, y - 0.032f * h, 0.36f * h, 0.028f * h), 0.01f * h, 0xFFB9BFCC);
    }
    if (s->disc && (p = PLACE(0.4f)) >= 0) {
        round_fill(c, R(p, y - 0.1f * h, 0.38f * h, 0.1f * h), 0.015f * h, 0xFF7C4A2E);
        float cx = p + 0.16f * h, cy = y - 0.115f * h, a = (float)fmod(t * 3.5, 6.2831853);
        p_begin(c);
        p_move(cx + 0.14f * h, cy), p_arc(cx, cy, 0.14f * h, 0.03f * h, 0, 6.2831853f), p_close();
        p_fill(0xFF14151A);
        p_begin(c);
        p_move(cx + 0.045f * h, cy), p_arc(cx, cy, 0.045f * h, 0.01f * h, 0, 6.2831853f), p_close();
        p_fill(0xFFE0583F);
        line(c, cx + cosf(a) * 0.07f * h, cy + sinf(a) * 0.015f * h, cx + cosf(a) * 0.12f * h,
            cy + sinf(a) * 0.026f * h, 0.006f * h, 0x99FFFFFF);
        line(c, p + 0.35f * h, y - 0.16f * h, cx + 0.07f * h, cy - 0.008f * h, 0.01f * h, 0xFFD8DCE4);
        disc(c, p + 0.35f * h, y - 0.16f * h, 0.016f * h, 0xFFD8DCE4);
    }
    if (s->cat && (p = PLACE(0.42f)) >= 0) {
        float b = 1 + 0.03f * sw(t, 3.2f, 0), a = 0.05f * sw(t, 2.6f, 0);
        color cat = 0xFFE09A4A, dk = 0xFFB9732D;
        p_begin(c);
        p_move(p + 0.02f * h, y);
        p_cubic(p + 0.02f * h, y - 0.17f * b * h, p + 0.3f * h, y - 0.19f * b * h, p + 0.33f * h, y);
        p_close();
        p_fill(cat);
        p_begin(c);
        p_move(p + 0.06f * h, y - 0.012f * h);
        p_cubic(p - 0.06f * h, y - 0.01f * h, p - 0.06f * h, y - (0.1f + a) * h, p + 0.0f * h, y - (0.12f + a) * h);
        p_stroke(0.026f * h, dk);
        float hx = p + 0.32f * h, hy = y - 0.055f * h;
        p_begin(c);
        circle(hx, hy, 0.058f * h);
        p_move(hx - 0.055f * h, hy - 0.02f * h), p_line(hx - 0.045f * h, hy - 0.092f * h),
            p_line(hx - 0.005f * h, hy - 0.05f * h), p_close();
        p_move(hx + 0.055f * h, hy - 0.02f * h), p_line(hx + 0.045f * h, hy - 0.092f * h),
            p_line(hx + 0.005f * h, hy - 0.05f * h), p_close();
        p_fill(cat);
        for (int i = -1; i <= 1; i += 2) {
            p_begin(c);
            p_move(hx + (i * 0.026f - 0.012f) * h, hy - 0.004f * h);
            p_quad(hx + i * 0.026f * h, hy + 0.01f * h, hx + (i * 0.026f + 0.012f) * h, hy - 0.004f * h);
            p_stroke(0.006f * h, 0xFF4B2C10);
        }
        disc(c, hx, hy + 0.016f * h, 0.007f * h, 0xFFB4574B);
    }
    if (s->fan && (p = PLACE(0.26f)) >= 0) {
        float cx = p + 0.13f * h, cy = y - 0.2f * h, a = (float)fmod(t * 9, 6.2831853);
        line(c, cx, cy, cx, y - 0.01f * h, 0.018f * h, 0xFFC4CAD4);
        round_fill(c, R(cx - 0.07f * h, y - 0.02f * h, 0.14f * h, 0.02f * h), 0.01f * h, 0xFFC4CAD4);
        disc(c, cx, cy, 0.12f * h, 0x33FFFFFF);
        p_begin(c);
        for (int i = 0; i < 3; i++) {
            float g = a + i * 2.0944f;
            p_move(cx, cy);
            p_quad(cx + cosf(g - 0.5f) * 0.1f * h, cy + sinf(g - 0.5f) * 0.1f * h, cx + cosf(g) * 0.105f * h,
                cy + sinf(g) * 0.105f * h);
            p_quad(cx + cosf(g + 0.6f) * 0.08f * h, cy + sinf(g + 0.6f) * 0.08f * h, cx, cy);
            p_close();
        }
        p_fill(0xFF7FB2DA);
        ring(c, cx, cy, 0.12f * h, 0.01f * h, 0xFFDDE2EA);
        disc(c, cx, cy, 0.018f * h, 0xFFDDE2EA);
    }
    if (s->drum && (p = PLACE(0.3f)) >= 0) {
        round_fill(c, R(p, y - 0.32f * h, 0.28f * h, 0.32f * h), 0.02f * h, 0xFFEDF0F4);
        float cx = p + 0.14f * h, cy = y - 0.14f * h,
              a = (float)fmod(t * 4 * (frac(t / 16) < 0.5f ? 1 : -1), 6.2831853);
        disc(c, cx, cy, 0.105f * h, 0xFF9AA5B4);
        disc(c, cx, cy, 0.085f * h, 0xFF36526E);
        static const color COL[] = { 0xFFE4695B, 0xFFF4D35E, 0xFF77C5A6, 0xFFF1F4F8 };
        for (int i = 0; i < 4; i++)
            disc(c, cx + cosf(a + i * 1.57f) * 0.042f * h, cy + sinf(a + i * 1.57f) * 0.042f * h, 0.03f * h, COL[i]);
        fill(c, R(p + 0.02f * h, y - 0.29f * h, 0.08f * h, 0.02f * h), 0xFFB9C2CE);
        disc(c, p + 0.24f * h, y - 0.28f * h, 0.013f * h, 0xFF4F86C6);
    }
    if (s->clock) {
        float cx = r.x + (s->fire && wide > 1.9f ? 0.47f : MIN(0.16f, (x0 - 0.02f) / 2 + 0.03f)) * h,
              cy = r.y + (s->fire && wide > 1.9f ? 0.1f : 0.2f) * h,
              q = s->fire && wide > 1.9f ? 0.075f * h : MIN(0.11f, MAX(0.06f, x0 / 2 - 0.05f)) * h;
        time_t now = time(NULL);
        struct tm m;
        localtime_r(&now, &m);
        disc(c, cx, cy, q, 0xFF8A5A3A);
        disc(c, cx, cy, q * 0.86f, 0xFFFBF7EE);
        float a = (m.tm_hour % 12 + m.tm_min / 60.0f) * 0.5236f - 1.5708f, b = m.tm_min * 0.10472f - 1.5708f,
              d = m.tm_sec * 0.10472f - 1.5708f;
        line(c, cx, cy, cx + cosf(a) * q * 0.46f, cy + sinf(a) * q * 0.46f, q * 0.09f, 0xFF2B2320);
        line(c, cx, cy, cx + cosf(b) * q * 0.68f, cy + sinf(b) * q * 0.68f, q * 0.06f, 0xFF2B2320);
        line(c, cx, cy, cx + cosf(d) * q * 0.72f, cy + sinf(d) * q * 0.72f, q * 0.025f, 0xFFC8432F);
    }
#undef PLACE
}

void scenery_draw(struct canvas *c, struct rect r, const struct scenery *s, double t) {
    struct box o = clip_to(c, r);
    if (s->room) inside_room(c, r, s, t);
    else outside(c, r, s, t);
    float h = r.h;
    if (s->notes)
        for (int i = 0; i < 6; i++) {
            float f = frac(t / 11 + rnd(i) + i / 6.0f);
            note(c,
                r.x + r.w * (0.12f + 0.76f * rnd(i * 3 + (int)(t / 11 + rnd(i) + i / 6.0f))) +
                    0.04f * h * sw(t, 3, rnd(i)),
                r.y + (0.86f - 0.7f * f) * h, 0.06f * h, 0.75f * sinf(f * 3.14159f));
        }
    if (s->chimes) {
        float x = r.x + r.w * 0.9f, y = r.y, a = sw(t, 3.4f, 0) * (0.2f + s->wind);
        line(c, x, y, x, y + 0.1f * h, 0.006f * h, 0xFF6B5138);
        round_fill(c, R(x - 0.1f * h, y + 0.09f * h, 0.2f * h, 0.022f * h), 0.01f * h, 0xFF9A7148);
        for (int i = 0; i < 5; i++) {
            float px = x + (i - 2) * 0.042f * h, l = (0.22f - 0.022f * fabsf(i - 2.0f) - 0.01f * i) * h,
                  d = a * 0.03f * h * (1 + 0.4f * sw(t, 1.2f, i * 0.2f));
            line(c, px, y + 0.11f * h, px + d * 0.4f, y + 0.14f * h, 0.004f * h, 0xFFE4E8EE);
            line(c, px + d * 0.4f, y + 0.14f * h, px + d, y + 0.14f * h + l, 0.016f * h, 0xFFC9D2DE);
        }
    }
    if (s->heart) {
        float f = frac(t * 1.05f),
              b = f < 0.12f         ? sinf(f / 0.12f * 3.14159f)
            : f > 0.2f && f < 0.34f ? 0.6f * sinf((f - 0.2f) / 0.14f * 3.14159f)
                                    : 0,
              k = 0.13f * h * (1 + 0.16f * b), x = r.x + r.w * 0.5f, y = r.y + 0.46f * h;
        p_begin(c);
        p_move(x, y + k);
        p_cubic(x - k * 1.7f, y - k * 0.1f, x - k * 0.95f, y - k * 1.25f, x, y - k * 0.45f);
        p_cubic(x + k * 0.95f, y - k * 1.25f, x + k * 1.7f, y - k * 0.1f, x, y + k);
        p_close();
        p_fill(alpha(0xFFF26D7D, 0.55f + 0.4f * b));
    }
    c->clip = o;
}
