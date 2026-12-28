// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, sport in motion: cricket, air hockey.
#include "gs.h"

// ---- Cricket ------------------------------------------------------------------------------------------------
// Metres: x to the right, z along the pitch to the bowler, y up. The batsman's stumps stand at 0, 0.
enum { RUNUP, FLIGHT, FIELD, SHOWS };
enum { OVERS = 5, WICKETS = 5, MEN = 11 };
#define HZ 214.0f  // where the horizon is
static struct {
    int phase, runs, out, balls, wides, last[8], nlast;
    float time, wait, show;
    // the ball before it is hit
    float zp, xp, xb, yb, secs, swing, x0;  // where it pitches, where and how high it comes; its way in seconds
    bool swung, hit, high;
    float at, aim, err;  // when the bat began to move; direction, 0 straight, to the right positive
    // the ball after it
    float px, py, pz, vx, vy, vz, went, got, need;
    int bounces, man, result;  // result: 0 to 6 runs, -1 caught, -2 bowled, -3 caught behind, 7 wide
    bool drops;
    float mx[MEN], mz[MEN], hx[MEN], hz_[MEN];
    float cheer;
    char text[60];
} B;
static struct image *crowd;

static void b_field(void) {
    static const float PLACE[][MEN][2] = { { { 1, 21 }, { 0, -11 }, { 3.6f, -10 }, { 30, 2 }, { 27, 26 }, { 11, 40 },
                                               { -12, 40 }, { -28, 24 }, { -29, -4 }, { 26, -34 }, { -22, 70 } },
        { { 1, 21 }, { 0, -10 }, { 31, -6 }, { 32, 18 }, { 18, 38 }, { -14, 38 }, { -31, 14 }, { -34, -14 },
            { -40, 58 }, { 30, 64 }, { 44, 30 } },
        { { 1, 21 }, { 0, -12 }, { 4, -11 }, { 27, 10 }, { 22, 34 }, { 3, 46 }, { -20, 34 }, { -30, 8 }, { -46, 44 },
            { 40, -20 }, { 20, 72 } } };
    int k = rnd(LEN(PLACE));
    for (int i = 0; i < MEN; i++) B.hx[i] = B.mx[i] = PLACE[k][i][0], B.hz_[i] = B.mz[i] = PLACE[k][i][1];
}

static void b_bowl(void) {  // what the bowler has in mind
    static const float SECS[] = { 1.32f, 1.08f, 0.9f };
    int l = CLAMP(G.mode, 0, 2);
    B.phase = RUNUP, B.time = 0, B.swung = B.hit = false, B.bounces = 0, B.at = -9, B.result = 0, B.went = 0,
    B.text[0] = 0;
    int kind = rnd(10);
    B.zp = kind < 2 ? rndf(1.2f, 2.2f)
        : kind < 5  ? rndf(3, 4.6f)
        : kind < 8  ? rndf(4.8f, 6.8f)
                    : rndf(8, 10);  // yorker, full, good, short
    B.yb = B.zp < 2.3f ? 0.12f : 0.18f + B.zp * 0.105f + (kind > 7 ? 0.25f : 0);
    B.xb = rndf(-0.16f, 0.5f), B.swing = rndf(-0.16f, 0.16f) * (0.6f + l * 0.5f);
    if (!rnd(22)) B.xb = rnd(2) ? 1.25f : -0.95f;
    B.xp = B.xb - B.swing, B.x0 = 0.55f;
    B.secs = SECS[l] * rndf(0.92f, 1.08f) * (rnd(7) ? 1 : 1.25f);  // now and then a slower one
    if (B.balls % 6 == 0) b_field();
}

static void b_start(void) {
    memset(&B, 0, sizeof(B));
    b_bowl();
    B.time = -0.8f;
}

static void b_ball(float t, float *x, float *y, float *z) {  // t: 0 leaves the hand, 1 is at the bat
    float zh = 18.6f, zb = 0.7f, tp = (zh - B.zp) / (zh - zb);
    *z = zh + (zb - zh) * t;
    if (t < tp) {
        float k = t / tp;
        *x = lerpf(B.x0, B.xp, k), *y = 2.15f * (1 - k) + 1.1f * k * (1 - k);
    } else {
        float k = (t - tp) / MAX(1 - tp, 0.02f), h = B.yb;
        *x = lerpf(B.xp, B.xb, k),
        *y = MAX(0.04f, h * k * (2.1f - 1.1f * MIN(k, 1)) - (k > 1 ? (k - 1) * (k - 1) * 0.4f * h : 0));
    }
}

static void see(float x, float y, float z, float *sx, float *sy, float *k) {
    *k = 900 / MAX(z + 5.5f, 0.6f);
    *sx = 480 + x * *k, *sy = HZ + (2.1f - y) * *k;
}

static void b_done(int result) {
    B.result = result, B.phase = SHOWS, B.show = 0;
    static const char *const OUT[] = { "Caught!", "Bowled!", "Caught behind!" };
    int shown = result;
    if (result == 7) B.runs++, B.wides++;
    else {
        B.balls++;
        if (result < 0) B.out++;
        else B.runs += result;
    }
    G.score = B.runs;
    if (B.nlast == 8) memmove(B.last, B.last + 1, 7 * sizeof(int)), B.nlast--;
    B.last[B.nlast++] = shown;
    snprintf(B.text, sizeof(B.text), "%s",
        result == 7       ? "Wide"
            : result < 0  ? OUT[-1 - result]
            : result == 6 ? "SIX!"
            : result == 4 ? "FOUR!"
            : result      ? sfmt("%d run%s", result, result > 1 ? "s" : "")
            : B.hit       ? "No run"
            : B.swung     ? "Missed"
                          : "Left alone");
    if (result < 0) sfx(SFX_LOSE), B.cheer = 0.4f;
    else if (result == 4 || result == 6) sfx(result == 6 ? SFX_WIN : SFX_LEVEL), B.cheer = result == 6 ? 1 : 0.7f;
}

static bool b_rope(float x, float z) { return x * x / (68.0f * 68) + (z - 10) * (z - 10) / (72.0f * 72) > 1; }

static void b_fly(
    float *x, float *y, float *z, float *vx, float *vy, float *vz, int *n, float dt) {  // the ball in the field
    float v = sqrtf(*vx * *vx + *vy * *vy + *vz * *vz);
    if (*y > 0.01f || *vy > 0.5f) {
        float d = 0.0065f * v * dt;
        *vx -= *vx * d, *vz -= *vz * d, *vy -= *vy * d + 9.81f * dt;
        *y += *vy * dt;
        if (*y <= 0) {
            *y = 0, ++*n, *vy = -*vy * 0.42f, *vx *= 0.8f, *vz *= 0.8f;
            if (*vy < 0.9f) *vy = 0;
        }
    } else {
        float h = hypotf(*vx, *vz), k = h > 0 ? MAX(0, h - 4.2f * dt) / h : 0;
        *vx *= k, *vz *= k;
    }
    *x += *vx * dt, *z += *vz * dt;
}

static void b_struck(void) {  // the bat meets the ball: where does it go, and who gets it?
    static const float WIN[][3] = { { 0.055f, 0.12f, 0.19f }, { 0.042f, 0.09f, 0.15f }, { 0.032f, 0.07f, 0.115f } };
    const float *w = WIN[CLAMP(G.mode, 0, 2)];
    float e = fabsf(B.err), q = e < w[0] ? 1 : e < w[1] ? 0.95f - 0.25f * (e - w[0]) / (w[1] - w[0]) : 0.3f, a = B.aim;
    bool edge = e >= w[1];
    if ((B.xb > 0.24f && a < -0.5f) || (B.xb < -0.05f && a > 0.5f)) q *= 0.78f;  // against the line
    if (B.yb > 1 && !B.high && fabsf(a) < 0.5f) q *= 0.8f;
    a -= clampf(B.err / w[1], -1.5f, 1.5f) * -0.42f;  // too early: to the left; too late: to the right
    a += rndf(-0.08f, 0.08f);
    float v, up;
    if (edge) {
        a = B.err > 0 ? rndf(2.2f, 3.0f) : rndf(-2.6f, -1.2f), v = rndf(13, 22), up = rndf(0.02f, 0.4f);
    } else if (B.high) v = 17 + 17.5f * q + rndf(-1, 1), up = 0.72f + (1 - q) * rndf(-0.35f, 0.5f);
    else v = 14 + 23 * q + rndf(-1, 1), up = rndf(0.02f, 0.10f) + (1 - q) * rndf(0, 0.22f);
    B.hit = true;
    b_ball(1, &B.px, &B.py, &B.pz);
    B.vx = sinf(a) * cosf(up) * v, B.vz = cosf(a) * cosf(up) * v, B.vy = sinf(up) * v, B.bounces = 0;
    blip(W_NOISE, 2400, 700, 0.05f, edge ? 0.25f : 0.5f), blip(W_TRI, edge ? 700 : 260, 120, 0.09f, 0.5f);
    // the way it will take: the first man that can reach it gets it
    static const float RUN[] = { 5.2f, 6.2f, 7.1f }, HANDS[] = { 0.72f, 0.86f, 0.94f };
    float x = B.px, y = B.py, z = B.pz, vx = B.vx, vy = B.vy, vz = B.vz, t = 0, speed = RUN[CLAMP(G.mode, 0, 2)];
    int n = 0;
    B.man = -1, B.drops = false, B.need = 99;
    if (edge && B.err > 0 && up > 0.16f && rnd(100) < 45) {  // a thin edge into the gloves
        B.man = 1, B.got = 0.45f, B.need = 0.45f, B.vx = 0, B.vz = -24, B.vy = 3;
        return;
    }
    for (int i = 0; i < 1500; i++, t += 1 / 100.0f) {
        b_fly(&x, &y, &z, &vx, &vy, &vz, &n, 1 / 100.0f);
        if (b_rope(x, z)) break;
        for (int k = 0; k < MEN; k++) {
            float d = hypotf(x - B.hx[k], z - B.hz_[k]);
            if (y > 2.4f || t < 0.25f || d > speed * MAX(t - 0.45f, 0) + (n ? 1.1f : 0.9f) ||
                (k < 3 && t < 0.4f && rnd(4)))
                continue;
            if (!n && rndf(0, 1) > HANDS[CLAMP(G.mode, 0, 2)] - (t < 0.9f ? 0.35f : 0)) {
                B.drops = true;
                continue;
            }
            B.man = k, B.got = B.need = t;
            return;
        }
        if (n && hypotf(vx, vz) < 0.1f) break;
    }
}

static void b_bowled(void) {  // the ball went past the bat
    if (fabsf(B.xb) > 0.9f && !B.swung) b_done(7);
    else if (fabsf(B.xb) < 0.135f && B.yb < 0.74f) {
        sfx(SFX_BREAK);
        for (int i = 0; i < 3; i++) bits(480 + (i - 1) * 18, HZ + 240, 7, 220, 6, 0.8f, 0xFFF0D8A0);
        b_done(-2);
    } else b_done(0);
}

static void b_step(struct ui *u, float dt) {
    B.time += dt;
    if (B.phase == RUNUP && B.time >= 1.5f) B.phase = FLIGHT, B.time = 0;
    if (B.phase == RUNUP || B.phase == FLIGHT) {
        int d = game_down(u, KEY_RIGHT, 'D') - game_down(u, KEY_LEFT, 'A');
        if (d) B.aim = clampf(B.aim + d * 2.6f * dt, -1.9f, 1.9f);
        else if (fabsf(u->dx) + fabsf(u->dy) > 0.5f || VCLICK) {  // the mouse shows a place in the field
            float k = VY > HZ + 26 ? 900 * 2.1f / (VY - HZ) : 75, z = k - 5.5f, x = (VX - 480) / 900 * k;
            B.aim = clampf(atan2f(x, MAX(z, 0.1f) + 1), -1.9f, 1.9f);
            B.high = VY < HZ + 26;
        }
        bool flat = game_key(u, ' ') || (VCLICK && !B.high),
             high = game_key(u, KEY_UP) || game_key(u, 'W') || (VCLICK && B.high);
        if ((flat || high) && !B.swung && B.phase == FLIGHT)
            B.swung = true, B.high = high, B.at = B.time, blip(W_NOISE, 500, 1400, 0.12f, 0.12f);
    }
    if (B.phase == FLIGHT) {
        static const float LATE[] = { 0.19f, 0.15f, 0.115f };
        float late = LATE[CLAMP(G.mode, 0, 2)];
        B.err = B.at + 0.09f - B.secs;
        if (B.swung && B.time >= MAX(B.secs, B.at + 0.09f) && fabsf(B.err) < late) {
            if (fabsf(B.xb) > 0.9f) B.err = late * 0.95f;
            b_struck();
            B.phase = FIELD, B.time = -0.28f;
        } else if (B.time > B.secs + (B.swung ? 0.1f : late)) b_bowled();
    }
    if (B.phase == FIELD && B.time >= 0) {
        float t = B.time, near_ = 1e9f;
        int first = 0;
        for (; B.went < t && B.went < B.need; B.went += 1 / 100.0f) {
            int was = B.bounces;
            b_fly(&B.px, &B.py, &B.pz, &B.vx, &B.vy, &B.vz, &B.bounces, 1 / 100.0f);
            if (B.bounces != was && B.vy > 1) blip(W_TRI, 160, 90, 0.05f, 0.1f);
            if (b_rope(B.px, B.pz) && B.man != 1) return b_done(B.bounces ? 4 : 6);
        }
        for (int i = 0; i < MEN; i++) {
            float d = hypotf(B.px - B.mx[i], B.pz - B.mz[i]);
            if (i != 1 && d < near_) near_ = d, first = i;
        }
        for (int i = 0; i < MEN; i++) {  // the one who gets it runs to the place, the next one backs up
            float dx = B.px - B.mx[i], dz = B.pz - B.mz[i], d = hypotf(dx, dz),
                  v = i == B.man ? MAX(6.5f, d / MAX(B.need - t, 0.05f))
                : i == first     ? 5
                                 : 0.8f;
            if (d > 0.7f && t > 0.25f && t < B.need)
                B.mx[i] += dx / d * MIN(v * dt, d), B.mz[i] += dz / d * MIN(v * dt, d);
        }
        if (B.man < 0 && B.went > 1 && hypotf(B.vx, B.vz) < 0.1f)
            B.man = first, B.need = B.went, B.got = B.went + near_ / 6;
        if (B.man >= 0 && t >= B.need) {
            if (!B.bounces) b_done(B.man == 1 ? -3 : -1);
            else {
                float home = B.got + 0.55f + hypotf(B.px, B.pz - 10) / 27;
                if (t >= home) b_done(MIN(3, (int)((home + 0.35f) / 2.75f)));
            }
        }
    }
    if (B.phase == SHOWS && (B.show += dt) > (B.result == 6 || B.result < 0 ? 2.1f : B.result == 4 ? 1.8f : 1.1f)) {
        if (B.out >= WICKETS || B.balls >= OVERS * 6)
            game_end(true, B.out >= WICKETS ? "All out" : "The innings is over",
                sfmt("%d runs for %d in %d.%d overs.", B.runs, B.out, B.balls / 6, B.balls % 6));
        else b_bowl();
    }
    B.cheer = MAX(0.06f, B.cheer - dt * 0.35f);
}

static void man_(struct canvas *c, float x, float y, float h, color shirt, color legs, float run, float arm,
    bool back) {  // a player far away
    float w = h * 0.075f, s = sinf(run) * h * 0.14f;
    p_begin(c), p_move(x + h * 0.2f, y), p_arc(x, y, h * 0.2f, h * 0.05f, 0, 6.2831853f), p_close(), p_fill(0x40000000);
    line(c, x - w * 0.7f, y - h * 0.46f, x - w - s, y - h * 0.03f, w * 1.5f, legs),
        line(c, x + w * 0.7f, y - h * 0.46f, x + w + s, y - h * 0.03f, w * 1.5f, legs);
    round_fill(c, R(x - h * 0.13f, y - h * 0.82f, h * 0.26f, h * 0.4f), h * 0.07f, shirt);
    line(c, x - h * 0.12f, y - h * 0.76f, x - h * 0.2f + s * 0.6f, y - h * 0.48f, w * 1.1f, shirt);
    float ax = x + h * 0.12f, ay = y - h * 0.76f;
    line(c, ax, ay, ax + sinf(arm) * h * 0.34f, ay + cosf(arm) * h * 0.34f, w * 1.1f, shirt),
        disc(c, ax + sinf(arm) * h * 0.36f, ay + cosf(arm) * h * 0.36f, w * 0.6f, 0xFFC98F68);
    disc(c, x, y - h * 0.91f, h * 0.085f, back ? shirt : 0xFFC98F68);
    p_begin(c), p_arc(x, y - h * 0.93f, h * 0.09f, h * 0.085f, 3.1415927f, 6.2831853f), p_close(),
        p_fill(DARKER(shirt, 0.2f));
}

static void stumps(struct canvas *c, float z, bool broken) {
    float x, y, k;
    see(0, 0, z, &x, &y, &k);
    for (int i = -1; i < 2; i++) {
        float lean = broken ? (i * 0.35f + 0.12f) * k * 0.7f : 0, bx = x + i * 0.1f * k;
        line(c, bx, y, bx + lean, y - 0.71f * k, MAX(0.045f * k, 1.6f), 0xFFE9C98A),
            line(c, bx - 0.012f * k, y, bx - 0.012f * k + lean, y - 0.71f * k, MAX(0.012f * k, 0.5f), 0x80FFFFFF);
    }
    if (!broken)
        line(c, x - 0.12f * k, y - 0.725f * k, x + 0.12f * k, y - 0.725f * k, MAX(0.03f * k, 1.2f), 0xFFD9A860);
}

static void batsman(struct canvas *c, float swing, float lift, float dir) {  // swing: 0 to 1; lift: the bat goes back
    float x, y, k;
    see(-0.62f, 0, 0.8f, &x, &y, &k);
    struct canvas o = *c;
    float z = k / 143;
    c->ox = (c->ox + x) / z, c->oy = (c->oy + y) / z, c->s *= z;
    float to = dir > 0.4f ? 1 : -1, s = smooth(swing), step = s * 7;
    p_begin(c), p_move(66, 2), p_arc(6, 2, 60, 13, 0, 6.2831853f), p_close(), p_fill(0x44000000);
    // legs with pads
    for (int i = 0; i < 2; i++) {
        float lx = i ? 14 : -17 - step, ly = i ? 2 : -7 - step;
        round_fill(c, R(lx - 10, ly - 9, 30, 12), 6, 0xFFF4F6FA),
            round_fill(c, R(lx - 10, ly - 1, 30, 4), 2, 0xFFB8C0D0);
        round_grad(c, R(lx - 12, ly - 98, 27, 94), 10, 0xFFFFFFFF, 0xFFD5DCEA);
        for (int m = 0; m < 3; m++) fill(c, R(lx - 12, ly - 82 + m * 26, 27, 3.5f), 0xFF9AA6C0);
        fill(c, R(lx - 3, ly - 95, 1.4f, 88), 0x30304060), fill(c, R(lx + 5, ly - 95, 1.4f, 88), 0x30304060);
    }
    round_grad(c, R(-28 - step * 0.5f, -128, 56, 38), 13, 0xFF22408F, 0xFF1A3070);
    // the bat behind the body or before it
    float a0 = lerpf(1.35f, -0.75f, lift),
          a = swing > 0
        ? (to < 0 ? lerpf(-0.75f, 4.1f, s) : lerpf(-0.75f, 1.1f, MIN(s * 1.6f, 1)) - MAX(0, s - 0.6f) * 4.2f)
        : a0;
    float hx = lerpf(31, 40, lift) + (swing > 0 ? (to < 0 ? -62 : 6) * s : 0),
          hy = lerpf(-116, -142, lift) + (swing > 0 ? 34 * sinf(s * 3.14f) - 40 * MAX(0, s - 0.5f) : 0);
    for (int pass = 0; pass < 2; pass++) {
        if (pass == (to < 0 && s > 0.55f)) {
            float ca = cosf(a), sa = sinf(a);
            line(c, hx - ca * 12, hy - sa * 12, hx + ca * 20, hy + sa * 20, 7, 0xFF25304A);
            p_begin(c), p_move(hx + ca * 18 - sa * 6, hy + sa * 18 + ca * 6),
                p_line(hx + ca * 30 - sa * 10, hy + sa * 30 + ca * 10),
                p_line(hx + ca * 100 - sa * 10.5f, hy + sa * 100 + ca * 10.5f);
            p_quad(hx + ca * 108, hy + sa * 108, hx + ca * 100 + sa * 10.5f, hy + sa * 100 - ca * 10.5f),
                p_line(hx + ca * 30 + sa * 10, hy + sa * 30 - ca * 10),
                p_line(hx + ca * 18 + sa * 6, hy + sa * 18 - ca * 6), p_close(), p_fill(0xFFE9CC92);
            line(c, hx + ca * 30, hy + sa * 30, hx + ca * 98, hy + sa * 98, 3, 0xFFCFA862);
            round_fill(c, R(hx + ca * 56 - 8, hy + sa * 56 - 8, 16, 16), 4, 0xFFE5394A);
        }
        if (pass) break;
        p_begin(c), p_move(-27 - step * 0.5f, -118), p_quad(-36, -160, -34, -196), p_quad(-28, -212, -6, -214),
            p_quad(22, -214, 31, -198), p_quad(35, -160, 28 - step * 0.5f, -118), p_close(),
            p_fill_grad(0xFF3E74E0, 0xFF2650B0, 0, -212, 0, -118);
        line(c, -31, -186, -29, -124, 4, 0xFFFF9A3A), line(c, 30, -186, 27, -124, 4, 0xFFFF9A3A);
        text_in(c, R(-30, -190, 60, 50), A_CENTER, F_BOLD, 34, "1", 0xFFFFFFFF);
    }
    // the arms, gloves, helmet
    line(c, 24, -196, (24 + hx) / 2 + 14, (-196 + hy) / 2 + 8, 16, 0xFF3468D0),
        line(c, (24 + hx) / 2 + 14, (-196 + hy) / 2 + 8, hx, hy, 12, 0xFFC98F68);
    line(c, -25, -196, (-25 + hx) / 2 - 2, (-196 + hy) / 2 + 16, 16, 0xFF3E74E0),
        line(c, (-25 + hx) / 2 - 2, (-196 + hy) / 2 + 16, hx - 3, hy - 5, 12, 0xFFC98F68);
    disc(c, hx, hy, 9.5f, 0xFFF4F6FA), disc(c, hx - cosf(a) * 9, hy - sinf(a) * 9, 9, 0xFFE4E9F4);
    round_fill(c, R(-7, -222, 16, 14), 5, 0xFFC98F68);
    p_begin(c), p_move(24, -236), p_arc(2, -236, 22, 21, 0, 6.2831853f), p_close(),
        p_fill_grad(0xFF2C55B8, 0xFF1A3478, 0, -258, 0, -214);
    p_begin(c), p_move(18, -240), p_quad(34, -240, 36, -232), p_line(20, -230), p_close(), p_fill(0xFF1A3478);
    for (int i = 0; i < 3; i++) line(c, 22, -228 + i * 5, 31, -227 + i * 5, 1.6f, 0xFFC8D0E0);
    round_fill(c, R(-9, -254, 14, 3), 1.5f, 0x66FFFFFF);
    c->ox = o.ox, c->oy = o.oy, c->s = o.s;
}

static void b_stands(struct canvas *c, float t) {
    round_grad(c, R(-600, -200, 2160, 460), 0, 0xFF17205A, 0xFFE0846A);
    round_grad(c, R(-600, 90, 2160, 130), 0, 0x00E0846A, 0xFFF6B07A);
    if (!crowd) {
        crowd = image_new(200, 44);
        static const color SHIRT[] = { 0xFF3E74E0, 0xFFFF9A3A, 0xFFF4F6FA, 0xFF2FA85A, 0xFFF5C832, 0xFFE5394A,
            0xFF8A5AE0, 0xFF52C6E8 };
        for (int i = 0; i < 200 * 44; i++) {
            int x = i % 200, y = i / 200;
            bool seat = (x + y / 4) % 4 < 3 && y % 4 < 3;
            u32 h = (u32)((x + y / 4) / 4) * 73856093u ^ (u32)(y / 4) * 19349663u;
            h = (h ^ h >> 13) * 0x5bd1e995, h ^= h >> 15;
            crowd->px[i] = !seat || h % 9 == 0 ? 0xFF2A2F55
                : y % 4 == 0                   ? 0xFFC08A68
                                               : mix(SHIRT[h / 9 % 8], 0xFF2A2F55, 0.12f);
        }
    }
    float jump = B.cheer > 0.3f ? 1 : 0;
    for (int tier = 0; tier < 2; tier++) {
        float y = tier ? 178 : 120, h = tier ? 44 : 40;
        for (int i = -3; i < 8; i++)
            draw_image(
                c, crowd, R(i * 220 - 60 * tier, y - jump * fabsf(sinf(t * 9 + i * 1.3f + tier)) * 3, 220, h), 0, 1);
        round_grad(c, R(-600, y - 2, 2160, 14), 0, 0x99101430, 0x00101430);
        fill(c, R(-600, y + h, 2160, 14), tier ? 0xFFF4F6FA : 0xFF3A4270), fill(c, R(-600, y + h, 2160, 3), 0xFF5A6496);
        if (tier)
            for (int i = -3; i < 9; i++)
                text_in(c, R(i * 170 - 20, y + h, 150, 14), A_CENTER, F_BOLD, 9.5f, i & 1 ? "VECTRA CUP" : "AURA",
                    i & 1 ? 0xFF2650B0 : 0xFFE5394A);
    }
    fill(c, R(-600, 108, 2160, 10), 0xFF20264E);
    for (int i = 0; i < 2; i++) {  // floodlights
        float x = i ? 700 : 262;
        line(c, x, 120, x, 30, 5, 0xFF3A4270);
        round_fill(c, R(x - 38, 6, 76, 30), 4, 0xFF2A2F55), haze(c, x, 21, 110, 70, 0xFFFFF6D0);
        for (int k = 0; k < 10; k++) disc(c, x - 30 + k % 5 * 15, 13 + k / 5 * 15, 5.5f, 0xFFFFFCE8);
    }
    round_fill(c, R(414, 172, 132, 64), 3, 0xFFF4F6FA);  // the white wall behind the bowler
}

static void b_ground(struct canvas *c) {
    round_grad(c, R(-600, 236, 2160, 600), 0, 0xFF4FA85A, 0xFF2E7F42);
    for (int i = 0; i < 9; i++) {  // stripes of the mower, in perspective
        float z0 = 70 - i * 8, x, y0, y1, k;
        see(0, 0, z0, &x, &y0, &k), see(0, 0, z0 - 4, &x, &y1, &k);
        fill(c, R(-600, y0, 2160, MAX(y1 - y0, 0.5f)), 0x12FFFFFF);
    }
    float x, y, k, a, b;
    see(0, 0, 66, &x, &y, &k), fill(c, R(-600, y, 2160, 2), 0xFFF4F6FA);
    see(-1.75f, 0, 22.5f, &x, &y, &k), see(1.75f, 0, 22.5f, &a, &b, &k);
    float x2, y2, x3, y3;
    see(-1.75f, 0, -2.6f, &x2, &y2, &k), see(1.75f, 0, -2.6f, &x3, &y3, &k);
    p_begin(c), p_move(x, y), p_line(a, b), p_line(x3, y3), p_line(x2, y2), p_close(),
        p_fill_grad(0xFFD8C08A, 0xFFE8D4A2, 0, y, 0, y2);
    static const float LINES[][4] = { { -1.3f, 1.22f, 1.3f, 1.22f }, { -1.3f, 0, 1.3f, 0 },
        { -1.3f, 18.9f, 1.3f, 18.9f }, { -1.3f, 20.1f, 1.3f, 20.1f }, { -1.3f, 1.22f, -1.3f, -1.2f },
        { 1.3f, 1.22f, 1.3f, -1.2f } };
    for (int i = 0; i < LEN(LINES); i++)
        see(LINES[i][0], 0, LINES[i][1], &x, &y, &k), see(LINES[i][2], 0, LINES[i][3], &x2, &y2, &a),
            line(c, x, y, x2, y2, clampf(k * 0.035f, 1, 6), 0xE0FFFFFF);
}

static void b_card(struct canvas *c) {
    round_fill(c, R(16, 14, 190, 62), 14, 0xCC101638);
    text_in(c, R(32, 16, 120, 38), 0, F_BOLD, 26, sfmt("%d/%d", B.runs, B.out), 0xFFFFFFFF);
    text_in(
        c, R(32, 50, 160, 20), 0, F_MED, 12, sfmt("%d.%d of %d overs", B.balls / 6, B.balls % 6, OVERS), 0xBBFFFFFF);
    float x = 944 - B.nlast * 30 - 12;
    if (B.nlast) round_fill(c, R(x, 14, B.nlast * 30 + 12, 40), 14, 0xCC101638);
    for (int i = 0; i < B.nlast; i++) {
        int r = B.last[i];
        disc(c, x + 21 + i * 30, 34, 12, r < 0 ? 0xFFE5394A : r == 6 ? 0xFF8A5AE0 : r == 4 ? 0xFF2FA85A : 0x33FFFFFF);
        text_in(c, R(x + 6 + i * 30, 22, 30, 24), A_CENTER, F_BOLD, 12.5f,
            r < 0        ? "W"
                : r == 7 ? "wd"
                : r      ? sfmt("%d", r)
                         : "•",
            0xFFFFFFFF);
    }
}

static void b_from_above(struct canvas *c, float t) {
#define TX(x) (480 + (x) * 4.1f)
#define TY(z) (366 - (z) * 4.1f)
    round_grad(c, R(-600, -300, 2160, 1300), 0, 0xFF2A3A7A, 0xFF1A2350);
    float cx = TX(0), cy = TY(10);
    for (int i = 0; i < 3; i++)
        p_begin(c), p_move(cx + 304 - i * 10, cy), p_arc(cx, cy, 304 - i * 10, 318 - i * 9, 0, 6.2831853f), p_close(),
            p_fill(i == 0    ? 0xFF3A4270
                    : i == 1 ? 0xFFF4F6FA
                             : 0xFF3F9650);
    struct box old = c->clip;
    for (int i = 0; i < 16; i += 2) {
        clip_to(c, R(cx - 284 + i * 35.5f, 0, 35.5f, 700));
        p_begin(c), p_move(cx + 284, cy), p_arc(cx, cy, 284, 300, 0, 6.2831853f), p_close(), p_fill(0x14FFFFFF),
            c->clip = old;
    }
    p_begin(c), p_move(cx + 68 * 4.1f, cy), p_arc(cx, cy, 68 * 4.1f, 72 * 4.1f, 0, 6.2831853f), p_close(),
        p_stroke(2.5f, 0xFFFFFFFF);
    p_begin(c), p_move(cx + 118, cy), p_arc(cx, cy, 118, 138, 0, 6.2831853f), p_close(), p_dash(6, 7),
        p_stroke(1.4f, 0x88FFFFFF);
    round_fill(c, R(TX(-1.8f), TY(21.5f), 3.6f * 4.1f, 23 * 4.1f), 2, 0xFFE8D4A2);
    for (int i = 0; i < 2; i++)
        fill(c, R(TX(-1.4f), TY(i * 20.1f) - 1, 2.8f * 4.1f, 2), 0xFFFFFFFF),
            disc(c, TX(0), TY(i * 20.1f), 2.4f, 0xFFB07A30);
    float run = B.time > 0 && B.man != 1 ? fmodf(B.time / 2.75f, 2) : 0;
    int want = B.phase == FIELD ? (int)((B.got + 0.9f + hypotf(B.px, B.pz - 10) / 27) / 2.75f) : MAX(B.result, 0);
    if (B.time / 2.75f > want && (B.man >= 0 || B.phase == SHOWS)) run = want & 1;
    float way = run < 1 ? run : 2 - run;
    for (int i = 0; i < 2; i++) {
        float z = i ? 20.1f * (1 - way) : 20.1f * way, x = i ? 1.7f : -1.7f;
        disc(c, TX(x) + 1, TY(z) + 2, 5, 0x44000000), disc(c, TX(x), TY(z), 5, 0xFF3E74E0),
            disc(c, TX(x), TY(z), 2.4f, 0xFF1A3478);
    }
    for (int i = 0; i < MEN; i++)
        disc(c, TX(B.mx[i]) + 1.5f, TY(B.mz[i]) + 3, 6.5f, 0x44000000),
            disc(c, TX(B.mx[i]), TY(B.mz[i]), 6.5f, 0xFFF5C832), disc(c, TX(B.mx[i]), TY(B.mz[i]), 3, 0xFF2A7A48);
    float bx = TX(B.px), by = TY(B.pz), h = B.py * 2.6f;
    disc(c, bx + 1, by + 2, 4, 0x66000000), disc(c, bx + h * 0.2f, by - h, 4.6f + B.py * 0.16f, 0xFFFFFFFF),
        disc(c, bx + h * 0.2f - 1, by - h - 1, 2, 0xFFE0E4EE);
    (void)t;
#undef TX
#undef TY
}

static void b_frame(struct ui *u, struct rect r) {
    struct view v = view_begin(u, r, 960, 640);
    struct canvas *c = u->c;
    c->clip = v.c.clip, clip_to(u->c, R(v.x / v.k - c->ox, 0, 1, 1)), c->clip = v.c.clip;
    if (G.dt > 0) b_step(u, G.dt), blip_sea(0.05f + 0.5f * B.cheer);
    bool above = (B.phase == FIELD && B.time > 0) || (B.phase == SHOWS && B.hit);
    if (above) b_from_above(c, G.t);
    else {
        float x, y, k, bx = 0, by = 0, bz = 0;
        b_stands(c, G.t), b_ground(c);
        for (int i = 2; i < MEN; i++)  // the field
            if (B.hz_[i] > 3)
                see(B.hx[i], 0, B.hz_[i], &x, &y, &k), man_(c, x, y, 1.8f * k, 0xFFF5C832, 0xFF2A7A48, 0, 0.3f, false);
        see(-1.1f, 0, 22.2f, &x, &y, &k), man_(c, x, y, 1.8f * k, 0xFFF4F6FA, 0xFF2A2F55, 0, 0.2f, false);
        stumps(c, 20.1f, false);
        float run = B.phase == RUNUP ? clampf(B.time / 1.5f, 0, 1) : 1,
              after = B.phase == FLIGHT ? MIN(B.time, 0.5f) * 3
            : B.phase == RUNUP          ? 0
                                        : 1.5f,
              z = lerpf(33, 19.2f, run) - after;
        see(0.75f, 0, z, &x, &y, &k);
        float arm = B.phase == RUNUP ? (run < 0.75f ? 0.4f * sinf(B.time * 16) : 0.4f + (run - 0.75f) * 4 * 3.0f)
                                     : 3.4f + MIN(B.time * 9, 2.6f);
        man_(c, x, y - (run > 0.88f && run < 1 ? k * 0.25f * sinf((run - 0.88f) * 26) : 0), 1.86f * k, 0xFFF5C832,
            0xFF2A7A48, B.time > -0.5f && run < 1 ? B.time * 16 : 0.8f, arm, false);
        if (B.phase < FIELD) {  // where the player wants to hit it
            float l = B.high ? 62 : 34, wx = sinf(B.aim) * l, wz = cosf(B.aim) * l;
            if (wz > -3) {
                see(wx, B.high ? 9 : 0, wz, &x, &y, &k);
                p_begin(c), p_move(x + 24, y), p_arc(x, y, 24, B.high ? 12 : 7, 0, 6.2831853f), p_close(),
                    p_stroke(2.5f, B.high ? 0xDDFFE07A : 0xDDFFFFFF);
                disc(c, x, y, 3, B.high ? 0xDDFFE07A : 0xDDFFFFFF);
            } else
                p_begin(c), p_move(B.aim < 0 ? 40 : 920, 470), p_line(B.aim < 0 ? 70 : 890, 452),
                    p_line(B.aim < 0 ? 70 : 890, 488), p_close(), p_fill(0xDDFFFFFF);
        }
        float t = B.phase == FLIGHT ? B.time / B.secs : B.phase == RUNUP ? 0 : 1.12f;
        if (B.phase == FIELD) t = 1;
        b_ball(t, &bx, &by, &bz);
        bool drawn = B.phase != RUNUP && !(B.phase == SHOWS && B.show > 0.5f);
        for (int pass = 0; pass < 2; pass++) {
            if (pass == (bz < 0.75f) && drawn && bz > -4.2f) {
                see(bx, 0, bz, &x, &y, &k);
                p_begin(c), p_move(x + 0.06f * k, y), p_arc(x, y, 0.06f * k, 0.022f * k, 0, 6.2831853f), p_close(),
                    p_fill(0x55000000);
                see(bx, by, bz, &x, &y, &k), ball3d(c, x, y, MAX(0.055f * k, 2.6f), 0xFFF4F6FA);
            }
            if (!pass) {
                stumps(c, 0, B.phase == SHOWS && B.result == -2);
                float s = B.swung ? clampf((B.phase == FLIGHT         ? B.time - B.at
                                                   : B.phase == FIELD ? 0.09f + B.time + 0.28f
                                                                      : 1) /
                                            0.3f,
                                        0, 1)
                                  : 0;
                batsman(c, s, B.phase == RUNUP ? smooth((B.time - 1.0f) / 0.5f) : 1, B.aim);
            }
        }
    }
    bits_draw(c, 500);
    b_card(c);
    if (B.phase == SHOWS && B.text[0]) {
        float s = B.result == 6 || B.result == 4 || B.result < 0 ? 54 : 30, k = smooth(B.show * 5);
        color a = B.result < 0 ? 0xFFFF7A6A : B.result == 6 ? 0xFFFFE07A : B.result == 4 ? 0xFF9AF0B0 : 0xFFFFFFFF;
        float w = text_w(F_BOLD, s, B.text) + 70;
        round_fill(c, R(480 - w / 2 * k, 330 - s, w * k, s * 2), 22, 0xD0101638);
        if (k > 0.7f) vtext(c, 480, 330, s, F_BOLD, B.text, a);
    }
    if (B.balls < 2 && B.phase == RUNUP)
        round_fill(c, R(250, 588, 460, 34), 17, 0xAA101638),
            vtext(c, 480, 605, 13.5f, F_MED, "Hit when the ball reaches the bat. Above the grass: high and far",
                0xFFFFFFFF);
    view_end(u, &v);
}

static void b_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    typeof(B) *keep = malloc(sizeof(B));
    memcpy(keep, &B, sizeof(B)), memset(&B, 0, sizeof(B));
    c->ox = (c->ox - 26) * 4.7f, c->oy = (c->oy - 26) * 4.7f, c->s /= 4.7f;
    b_stands(c, t), b_ground(c), stumps(c, 20.1f, false), stumps(c, 0, false);
    float a = fmodf(t, 2.4f), x, y, k;
    batsman(c, clampf((a - 0.9f) / 0.35f, 0, 1), 1, -1);
    if (a < 1) see(0.1f, 0.7f, 14 * (1 - a), &x, &y, &k), ball3d(c, x, y, 0.09f * k, 0xFFF4F6FA);
    else see((a - 1) * -9, 1 + (a - 1) * 9, (a - 1) * 24, &x, &y, &k), ball3d(c, x, y, MAX(0.09f * k, 8), 0xFFF4F6FA);
    memcpy(&B, keep, sizeof(B)), free(keep);
    *c = o;
}

// ---- Air Hockey -------------------------------------------------------------------------------------------------
enum { HW = 880, HH = 480, GOAL = 92 };
static struct {
    float x, y, vx, vy;  // the puck
    float mx[2], my[2], vmx[2], vmy[2];
    int goals[2], from;
    float wait, flash, still, trail[14][2], plan, off;
    int side;
} A;

static void a_serve(int side) {
    A.x = HW / 2 + (side ? 130 : -130), A.y = HH / 2, A.vx = A.vy = 0, A.wait = 0.7f, A.still = 0;
    A.mx[0] = 110, A.mx[1] = HW - 110, A.my[0] = A.my[1] = HH / 2;
    for (int i = 0; i < 14; i++) A.trail[i][0] = A.x, A.trail[i][1] = A.y;
}

static void a_start(void) {
    memset(&A, 0, sizeof(A));
    a_serve(0);
}

static void a_robot(float dt, float *wx, float *wy, float *speed) {
    static const float V[] = { 330, 560, 860 }, SEE[] = { 60, 26, 8 };
    int l = CLAMP(G.mode, 0, 2);
    *speed = V[l];
    if ((A.plan -= dt) < 0) A.plan = 0.35f, A.off = rndf(-1, 1) * SEE[l];
    if (A.x > HW / 2 - 20 &&
        fabsf(A.vx) < 420 + l * 160) {  // it can be reached: from behind, towards the goal of the other side
        float gy = HH / 2 + A.off * 1.6f, dx = 0 - A.x, dy = gy - A.y, d = hypotf(dx, dy),
              behind = A.mx[1] > A.x + 26 ? -22 : 62;
        *wx = A.x - dx / d * behind, *wy = A.y - dy / d * behind + A.off * 0.4f;
        if (A.mx[1] < A.x + 10) *wx = A.x + 80, *wy = A.y + (A.y > HH / 2 ? -70 : 70);
    } else if (A.vx > 60) {  // where will it arrive?
        float t = (HW - 90 - A.x) / A.vx, y = A.y + A.vy * t, h = HH - 40;
        y = fmodf(fabsf(y - 20), 2 * h);
        *wy = 20 + (y > h ? 2 * h - y : y) + A.off, *wx = HW - 90;
    } else *wx = HW - 120, *wy = HH / 2 + (A.y - HH / 2) * 0.35f, *speed *= 0.6f;
}

static void a_mallet(int i, float wx, float wy, float speed, float dt) {
    wx = clampf(wx, i ? HW / 2 + 32 : 32, i ? HW - 32 : HW / 2 - 32), wy = clampf(wy, 32, HH - 32);
    float dx = wx - A.mx[i], dy = wy - A.my[i], d = hypotf(dx, dy), k = d > speed * dt ? speed * dt / d : 1;
    A.mx[i] += dx * k, A.my[i] += dy * k, A.vmx[i] = lerpf(A.vmx[i], dx * k / dt, 0.5f),
                                          A.vmy[i] = lerpf(A.vmy[i], dy * k / dt, 0.5f);
}

static void a_step(struct ui *u, float dt) {
    if (A.wait > 0) A.wait -= dt;
    float sx = VX - 40, sy = VY - 100;
    int kx = game_down(u, G.mode == 3 ? 'D' : KEY_RIGHT, 'D') - game_down(u, G.mode == 3 ? 'A' : KEY_LEFT, 'A'),
        ky = game_down(u, G.mode == 3 ? 'S' : KEY_DOWN, 'S') - game_down(u, G.mode == 3 ? 'W' : KEY_UP, 'W');
    static float px, py;
    static bool mouse;
    if (fabsf(u->mx - px) + fabsf(u->my - py) > 0.5f) mouse = true;
    if (kx || ky) mouse = false;
    px = u->mx, py = u->my;
    if (mouse) a_mallet(0, sx, sy, 1900, dt);
    else a_mallet(0, A.mx[0] + kx * 60, A.my[0] + ky * 60, 620, dt);
    if (G.mode == 3)
        a_mallet(1, A.mx[1] + (game_down(u, KEY_RIGHT, 0) - game_down(u, KEY_LEFT, 0)) * 60,
            A.my[1] + (game_down(u, KEY_DOWN, 0) - game_down(u, KEY_UP, 0)) * 60, 620, dt);
    else {
        float wx, wy, v;
        a_robot(dt, &wx, &wy, &v), a_mallet(1, wx, wy, v, dt);
    }
    for (int n = 0; n < 6; n++) {
        float d = dt / 6;
        A.x += A.vx * d, A.y += A.vy * d;
        A.vx *= 1 - 0.16f * d, A.vy *= 1 - 0.16f * d;
        bool goal = fabsf(A.y - HH / 2) < GOAL - 18;
        if (A.y < 20 || A.y > HH - 20) {
            if (fabsf(A.vy) > 60) sfx_pitch(SFX_TICK, 0.7f);
            A.y = clampf(A.y, 20, HH - 20), A.vy = -A.vy * 0.92f;
        }
        if ((A.x < 20 || A.x > HW - 20) && !goal && A.x > -10 && A.x < HW + 10) {
            if (fabsf(A.vx) > 60) sfx_pitch(SFX_TICK, 0.7f);
            A.x = clampf(A.x, 20, HW - 20), A.vx = -A.vx * 0.92f;
        }
        if (A.x < -24 || A.x > HW + 24) {
            int who = A.x < 0;
            A.goals[who]++, A.flash = 1, A.side = who;
            G.score = A.goals[0];
            bits(who ? 0 : HW, HH / 2, 40, 320, 7, 1, who ? 0xFFFF6A7A : 0xFF5AB4FF),
                sfx(who && G.mode < 3 ? SFX_LOSE : SFX_LEVEL);
            if (A.goals[who] >= 7) {
                if (G.mode == 3)
                    game_end(true, who ? "The right side wins" : "The left side wins",
                        sfmt("%d to %d.", A.goals[0], A.goals[1]));
                else game_end(!who, who ? "The computer wins" : "You win", sfmt("%d to %d.", A.goals[0], A.goals[1]));
            }
            a_serve(!who);
            return;
        }
        for (int i = 0; i < 2; i++) {
            float nx = A.x - A.mx[i], ny = A.y - A.my[i], l = hypotf(nx, ny);
            if (l >= 50 || l < 1e-3f) continue;
            nx /= l, ny /= l;
            A.x = A.mx[i] + nx * 50, A.y = A.my[i] + ny * 50;
            float vn = (A.vx - A.vmx[i]) * nx + (A.vy - A.vmy[i]) * ny;
            if (vn >= 0) continue;
            A.vx -= 1.75f * vn * nx, A.vy -= 1.75f * vn * ny;
            if (vn < -40)
                blip(W_SQUARE, 520, 320, 0.04f, clampf(-vn / 3000, 0.03f, 0.25f)),
                    bits(A.x - nx * 20, A.y - ny * 20, 4, 90, 3, 0.25f, 0xFFFFFFFF);
        }
        float v = hypotf(A.vx, A.vy);
        if (v > 1500) A.vx *= 1500 / v, A.vy *= 1500 / v;
    }
    A.still = hypotf(A.vx, A.vy) < 25 && (A.x < 60 || A.x > HW - 60 || fabsf(A.x - HW / 2) < 12) ? A.still + dt : 0;
    if (A.still > 3)
        A.vx = A.x < HW / 2 ? 160 : -160, A.vy = rndf(-90, 90), A.still = 0;  // it lies where nobody can hit it
}

static void a_table(struct canvas *c) {
    round_fill(c, R(-26, -22, HW + 52, HH + 56), 34, 0x66000000);
    round_grad(c, R(-26, -26, HW + 52, HH + 52), 32, 0xFF3A4266, 0xFF232842),
        round_line(c, R(-24.5f, -24.5f, HW + 49, HH + 49), 31, 1.5f, 0x40FFFFFF);
    round_grad(c, R(0, 0, HW, HH), 14, 0xFFF6FAFF, 0xFFDCE8F8);
    for (int i = 0; i < 2; i++) {
        float x = i ? HW : 0;
        color k = i ? 0xFFFF5A6E : 0xFF3FA0FF;
        fill(c, R(i ? HW - 1 : -26, HH / 2 - GOAL, 27, GOAL * 2), 0xFF0E1122);
        struct box old = clip_to(c, R(0, 0, HW, HH));
        disc(c, x, HH / 2, GOAL + 26, alpha(k, 0.13f)), ring(c, x, HH / 2, GOAL + 26, 4, k), c->clip = old;
        round_line(c, R(i ? HW / 2 + 1 : 2, 2, HW / 2 - 3, HH - 4), 12, 4, alpha(k, 0.8f));
    }
    fill(c, R(HW / 2 - 2, 0, 4, HH), 0xFF7A86B0), disc(c, HW / 2, HH / 2, 66, 0xFFEAF1FC),
        ring(c, HW / 2, HH / 2, 66, 4, 0xFF7A86B0), disc(c, HW / 2, HH / 2, 8, 0xFF7A86B0);
}

static void a_piece(struct canvas *c, float x, float y, float r, color k) {
    disc(c, x + 4, y + 7, r, 0x38000000);
    p_begin(c), p_move(x + r, y), p_arc(x, y, r, r, 0, 6.2831853f), p_close(),
        p_fill_grad(LIGHTER(k, 0.25f), DARKER(k, 0.3f), 0, y - r, 0, y + r);
    ring(c, x, y, r * 0.8f, r * 0.08f, DARKER(k, 0.25f)), disc(c, x, y + 2, r * 0.46f, DARKER(k, 0.4f)),
        ball3d(c, x, y - 2, r * 0.42f, LIGHTER(k, 0.1f));
}

static void a_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF1A1F3A, 0xFF0E1122);
    struct view v = view_begin(u, r, 960, 640);
    struct canvas *c = u->c;
    if (G.dt > 0) {
        float left = G.dt;
        while (left > 1e-4f && !G.over) a_step(u, MIN(left, 1 / 120.0f)), left -= 1 / 120.0f;
        memmove(A.trail + 1, A.trail, sizeof(A.trail) - sizeof(A.trail[0]));
        A.trail[0][0] = A.x, A.trail[0][1] = A.y, A.flash = MAX(0, A.flash - G.dt * 1.4f);
    }
    c->ox += 40, c->oy += 100;
    for (int i = 0; i < 2; i++) {
        color k = i ? 0xFFFF5A6E : 0xFF3FA0FF;
        text_in(c, R(i ? HW / 2 + 60 : 0, -86, HW / 2 - 60, 56), i ? A_RIGHT : 0, F_MED, 17,
            G.mode == 3 ? (i ? "Right" : "Left")
                : i     ? "Computer"
                        : "You",
            0xDDFFFFFF);
        text_in(c, R(HW / 2 + (i ? 14 : -94), -90, 80, 60), A_CENTER, F_BOLD, 42, sfmt("%d", A.goals[i]), k);
        for (int g = 0; g < 7; g++) disc(c, i ? HW - 8 - g * 18 : 8 + g * 18, -36, 5, g < A.goals[i] ? k : 0x30FFFFFF);
    }
    a_table(c);
    if (A.flash > 0)
        round_fill(
            c, R(A.side ? 0 : HW / 2, 0, HW / 2, HH), 12, alpha(A.side ? 0xFFFF5A6E : 0xFF3FA0FF, A.flash * 0.3f));
    for (int i = 13; i > 0; i--) disc(c, A.trail[i][0], A.trail[i][1], 18 - i, alpha(0xFF4A5AA0, 0.14f - i * 0.009f));
    disc(c, A.x + 3, A.y + 5, 20, 0x40000000), disc(c, A.x, A.y, 20, 0xFF2A2F55), ring(c, A.x, A.y, 17, 3, 0xFFFFC83A),
        disc(c, A.x, A.y, 9, 0xFF3A4170);
    a_piece(c, A.mx[0], A.my[0], 30, 0xFF3FA0FF), a_piece(c, A.mx[1], A.my[1], 30, 0xFFFF5A6E);
    bits_draw(c, 0);
    view_end(u, &v);
}

static void a_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox = (c->ox - 14) * 4.6f, c->oy = (c->oy - 2) * 4.6f, c->s /= 4.6f;
    c->ox -= 40;
    a_table(c);
    float a = fmodf(t * 0.9f, 2), k = a < 1 ? a : 2 - a;
    float x = 190 + k * 300, y = 150 + 180 * fabsf(k - 0.5f);
    disc(c, x + 5, y + 9, 34, 0x40000000), disc(c, x, y, 34, 0xFF2A2F55), ring(c, x, y, 29, 5, 0xFFFFC83A);
    a_piece(c, 120 + 8 * sinf(t * 3), 260 - 40 * k, 50, 0xFF3FA0FF), a_piece(c, 560, 190 + 40 * k, 50, 0xFFFF5A6E);
    *c = o;
}

#ifdef VX_HOST
static void b_bot(void) {  // hits a little early or late
    static float when;
    static int ball = -1;
    if (B.balls + B.wides != ball) ball = B.balls + B.wides, when = rndf(-0.1f, 0.1f), B.aim = rndf(-1.4f, 1.4f);
    bool go = B.phase == FLIGHT && B.time > B.secs - 0.09f + when;
    bot_key(' ', go && ball % 3), bot_key(KEY_UP, go && ball % 3 == 0);
}
static void a_bot(void) {
    float wx = A.x < HW / 2 && fabsf(A.vx) < 500 ? A.x + (A.mx[0] < A.x - 26 ? 22 : -62) : 90,
          wy = A.x < HW / 2 || A.vx < 0 ? A.y : HH / 2;
    bot_key('A', A.mx[0] > wx + 8), bot_key('D', A.mx[0] < wx - 8), bot_key('W', A.my[0] > wy + 8),
        bot_key('S', A.my[0] < wy - 8);
}
#endif

const struct game GS_SPORT[] = {
    { "cricket", "Cricket", "Five overs, five wickets, and a full stadium", G_SPORT, 0xFF2A3A7A, 0xFF3F9650,
        "Easy|Middle|Hard",
        "Mouse\twhere to: grass is flat, sky is high\nClick\thit the ball\nLeft, Right\tdirection\nSpace, Up\tflat, high",
        RES_HIGH, "runs", b_start, b_frame, b_tile, BOT(b_bot) },
    { "hockey", "Air Hockey", "Seven goals on a cushion of air", G_SPORT, 0xFF1A1F3A, 0xFF3A4266,
        "Easy|Middle|Hard|Two players", "Mouse or arrows\tmove\nTwo players\tW A S D, and the arrows", RES_WINS, NULL,
        a_start, a_frame, a_tile, BOT(a_bot) },
    { 0 }
};
