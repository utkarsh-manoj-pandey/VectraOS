// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, arcade games: bricks, falling blocks, star ships, meteors, a paper plane, a runner on the roofs.
#include "gs.h"

static void poly(struct canvas *c, float x, float y, float s, float a, const float (*p)[2], int n, color top,
    color low) {  // turned by a
    float ca = cosf(a) * s, sa = sinf(a) * s;
    p_begin(c);
    for (int i = 0; i < n; i++) {
        float px = x + p[i][0] * ca - p[i][1] * sa, py = y + p[i][0] * sa + p[i][1] * ca;
        if (i) p_line(px, py);
        else p_move(px, py);
    }
    p_close();
    p_fill_grad(top, low, x, y - s, x, y + s);
}

static void glow(struct canvas *c, float x, float y, float r, color col) {
    disc(c, x, y, r, alpha(col, 0.1f));
    disc(c, x, y, r * 0.72f, alpha(col, 0.14f));
    disc(c, x, y, r * 0.46f, alpha(col, 0.22f));
}

static void hearts(struct canvas *c, float x, float y, int n) {
    for (int i = 0; i < n; i++) icon(c, "heart", R(x + i * 24, y, 20, 20), 0xFFFF6B7D);
}

static u32 mess(u32 x) {  // the same number always gives the same picture
    x ^= x >> 16, x *= 0x45d9f3b, x ^= x >> 16, x *= 0x45d9f3b;
    return x ^ x >> 16;
}
static float mess1(int i) { return (mess(i * 7919 + 13) & 0xFFFF) / 65536.0f; }

// ---- Brick Breaker ------------------------------------------------------------------------------
enum { BC = 12, BR = 9, BW = 60, BH = 24, BX = 40, BY = 66 };
static const char *const WALL[][BR] = { { "", "333333333333", "222222222222", "111111111111", "444444444444",
                                            "555555555555" },
    { "", "1..11..11..1", "22.22..22.22", "333333333333", ".4444444444.", "..55555555..", "...666666...",
        "....7777....", ".....##....." },
    { "#1#1#1#1#1#1", "", "222222222222", "", "3#3#3#3#3#3#", "", "444444444444", "", "5.5.55.5.5.5" },
    { "....1111....", "...111111...", "..11#11#11..", ".1111111111.", ".1111111111.", ".11#1111#11.", ".111####111.",
        "..11111111..", "....1111...." },
    { "7..........7", "67........76", "567......765", "4567....7654", "34567..76543", "2345677654 2", "123456654321",
        "############" },
    { "############", "#1111111111#", "#.........1#", "#.2222222.1#", "#.2.....2.1#", "#.2.333.2.1#", "#.2.....2.1#",
        "#.2222222.1#", "#.........1#" },
    { "1.2.3.4.5.6.", ".1.2.3.4.5.6", "1.2.3.4.5.6.", ".1.2.3.4.5.6", "1.2.3.4.5.6.", ".1.2.3.4.5.6", "#.#.#.#.#.#.",
        ".#.#.#.#.#.#" },
    { "..33....33..", ".3333..3333.", "333333333333", "333333333333", ".3333333333.", "..33333333..", "...333333...",
        "....3333....", ".....33....." } };
static const color BCOL[] = { 0, 0xFFF2617A, 0xFFF79A4B, 0xFFF6CF52, 0xFF6BD08A, 0xFF4FB9E8, 0xFF7E86F2, 0xFFC27BEF,
    0xFFA9B4C8 };
static struct {
    float x, w, vx, wide, slow, fire, shake, mx;
    int lives, level, left, combo, nd;
    u8 b[BR][BC];
    float hit[BR][BC];
    struct {
        float x, y, vx, vy, tr[10][2];
        bool on, stuck;
    } ball[8];
    struct {
        float x, y;
        int kind;
    } drop[8];
} B;

static void b_ball(bool stuck, float x, float y, float a) {
    float v = MIN(330 + B.level * 22, 560);
    for (int i = 0; i < 8; i++)
        if (!B.ball[i].on) {
            B.ball[i].on = true, B.ball[i].stuck = stuck, B.ball[i].x = x, B.ball[i].y = y;
            B.ball[i].vx = cosf(a) * v, B.ball[i].vy = sinf(a) * v;
            for (int k = 0; k < 10; k++) B.ball[i].tr[k][0] = x, B.ball[i].tr[k][1] = y;
            return;
        }
}

static void b_level(void) {
    memset(B.b, 0, sizeof(B.b));
    memset(B.ball, 0, sizeof(B.ball));
    B.nd = B.left = B.combo = 0;
    B.wide = B.slow = B.fire = 0;
    const char *const *w = WALL[(B.level - 1) % LEN(WALL)];
    for (int y = 0; y < BR; y++)
        for (int x = 0; w[y] && x < BC && w[y][x]; x++) {
            char k = w[y][x];
            if (k == '#') B.b[y][x] = 8 | 16;
            else if (k > '0' && k < '8') B.b[y][x] = k - '0';
            B.left += B.b[y][x] != 0;
        }
    b_ball(true, B.x, 552, -1.2f);
}

static void b_start(void) {
    memset(&B, 0, sizeof(B));
    B.x = 400, B.w = 110, B.lives = 3, B.level = 1;
    b_level();
}

static void b_break(int x, int y) {
    float px = BX + (x + 0.5f) * BW, py = BY + (y + 0.5f) * BH;
    B.hit[y][x] = 1;
    if (B.b[y][x] & 16 && B.fire <= 0) {
        B.b[y][x] &= 15;
        sfx_pitch(SFX_HIT, 1.8f);
        return;
    }
    color c = BCOL[B.b[y][x] & 15];
    B.b[y][x] = 0;
    B.left--;
    B.combo++;
    int pts = 10 * MIN(B.combo, 10);
    G.score += pts;
    if (B.combo > 3) bits_pop(px, py, sfmt("+%d", pts), LIGHTER(c, 0.5f));
    bits(px, py, 12, 190, 3.4f, 0.6f, c);
    sfx_pitch(SFX_BREAK, 0.9f + 0.05f * MIN(B.combo, 14));
    if (rnd(100) < 13 && B.nd < 8) B.drop[B.nd].x = px, B.drop[B.nd].y = py, B.drop[B.nd++].kind = rnd(8) ? rnd(4) : 4;
}

static void b_step(void) {
    const float dt = 1 / 120.0f, r = 8;
    B.w += ((B.wide > 0 ? 170 : 110) - B.w) * 0.08f;
    B.wide -= dt, B.slow -= dt, B.fire -= dt;
    B.x = clampf(B.x, 20 + B.w / 2, 780 - B.w / 2);
    int alive = 0;
    for (int i = 0; i < 8; i++) {
        if (!B.ball[i].on) continue;
        alive++;
        float *x = &B.ball[i].x, *y = &B.ball[i].y, *vx = &B.ball[i].vx, *vy = &B.ball[i].vy,
              k = B.slow > 0 ? 0.65f : 1;
        if (B.ball[i].stuck) {
            *x = B.x + 12, *y = 552;
            continue;
        }
        *x += *vx * dt * k, *y += *vy * dt * k;
        if (*x < 20 + r) *x = 20 + r, *vx = fabsf(*vx), sfx_pitch(SFX_CLICK, 0.7f);
        if (*x > 780 - r) *x = 780 - r, *vx = -fabsf(*vx), sfx_pitch(SFX_CLICK, 0.7f);
        if (*y < 40 + r) *y = 40 + r, *vy = fabsf(*vy), sfx_pitch(SFX_CLICK, 0.8f);
        if (*vy > 0 && *y > 560 - r && *y < 580 &&
            fabsf(*x - B.x) < B.w / 2 + r) {  // the paddle: where it is hit decides the angle
            float a = -1.5708f + clampf((*x - B.x) / (B.w / 2), -1, 1) * 1.05f,
                  v = MIN(sqrtf(*vx * *vx + *vy * *vy) * 1.012f, 620);
            *vx = cosf(a) * v, *vy = sinf(a) * v, *y = 560 - r;
            B.combo = 0;
            sfx(SFX_HIT);
        }
        if (*y > 620) {
            B.ball[i].on = false;
            alive--;
            continue;
        }
        int cx = (int)floorf((*x - BX) / BW), cy = (int)floorf((*y - BY) / BH);
        bool done = false;
        for (int yy = MAX(cy - 1, 0); yy <= MIN(cy + 1, BR - 1) && !done; yy++)
            for (int xx = MAX(cx - 1, 0); xx <= MIN(cx + 1, BC - 1) && !done; xx++) {
                if (!B.b[yy][xx]) continue;
                float bx = BX + xx * BW + 1, by = BY + yy * BH + 1, qx = clampf(*x, bx, bx + BW - 2),
                      qy = clampf(*y, by, by + BH - 2), dx = *x - qx, dy = *y - qy;
                if (dx * dx + dy * dy > r * r) continue;
                if (B.fire <= 0) {
                    if (fabsf(dx) > fabsf(dy) || (dx == 0 && dy == 0 && fabsf(*vx) > fabsf(*vy)))
                        *vx = dx > 0 || (dx == 0 && *vx < 0) ? fabsf(*vx) : -fabsf(*vx);
                    else *vy = dy > 0 || (dy == 0 && *vy < 0) ? fabsf(*vy) : -fabsf(*vy);
                    done = true;
                }
                b_break(xx, yy);
            }
        if (fabsf(*vy) < 60) *vy = *vy < 0 ? -60 : 60;  // never flat for ever
    }
    for (int i = 0; i < B.nd; i++) {
        B.drop[i].y += 150 * dt;
        bool got = B.drop[i].y > 550 && B.drop[i].y < 585 && fabsf(B.drop[i].x - B.x) < B.w / 2 + 14;
        if (!got && B.drop[i].y < 620) continue;
        if (got) {
            static const char *const N[] = { "Wide", "Slow", "Fire", "3 balls", "+1 life" };
            int k = B.drop[i].kind;
            if (k == 0) B.wide = 15;
            if (k == 1) B.slow = 10;
            if (k == 2) B.fire = 6;
            if (k == 3)
                for (int j = 0, n = 0; j < 8 && n < 1; j++)
                    if (B.ball[j].on && !B.ball[j].stuck)
                        b_ball(false, B.ball[j].x, B.ball[j].y, -1.1f), b_ball(false, B.ball[j].x, B.ball[j].y, -2.0f),
                            n++;
            if (k == 4) B.lives++;
            G.score += 50;
            bits_pop(B.x, 536, N[k], 0xFFFFFFFF);
            sfx(SFX_POWER);
        }
        B.drop[i--] = B.drop[--B.nd];
    }
    if (!alive) {
        B.shake = 0.4f;
        if (--B.lives < 0) game_end(false, "No ball left", sfmt("You came to wall %d.", B.level));
        else b_ball(true, B.x, 552, -1.2f), sfx(SFX_BAD);
    }
    if (!B.left) {
        G.score += 500;
        B.level++;
        sfx(SFX_LEVEL);
        b_level();
        bits_pop(400, 300, sfmt("Wall %d", B.level), 0xFFFFFFFF);
    }
}

static void brick(struct canvas *c, float x, float y, float w, float h, int k, float hit) {
    color b = BCOL[k & 15];
    float q = MIN(1, h / 24);
    round_grad(c, R(x + 1.5f * q, y + 1.5f * q, w - 3 * q, h - 3 * q), 4 * q, LIGHTER(b, 0.18f + 0.7f * hit),
        DARKER(b, 0.14f * (1 - hit)));
    round_fill(c, R(x + 4 * q, y + 3 * q, w - 8 * q, 3 * q), 1.5f * q, 0x55FFFFFF);
    if (k & 16) {
        disc(c, x + 7, y + h / 2, 1.8f, 0x99000000), disc(c, x + w - 7, y + h / 2, 1.8f, 0x99000000);
        round_line(c, R(x + 2.5f, y + 2.5f, w - 5, h - 5), 3, 1.5f, 0x88FFFFFF);
    }
}

static void b_frame(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF0B0D1A);
    struct view v = view_begin(u, r, 800, 600);
    struct canvas *c = u->c;
    if (G.dt > 0) {
        if (fabsf(VX - B.mx) > 0.5f) B.x = VX;
        B.mx = VX;
        float go = (game_down(u, KEY_RIGHT, 32) ? 1 : 0) - (game_down(u, KEY_LEFT, 30) ? 1 : 0);
        B.vx += (go * 760 - B.vx) * MIN(1, G.dt * 16);
        B.x += B.vx * G.dt;
        if (VCLICK || game_key(u, ' ') || game_key(u, KEY_UP))
            for (int i = 0; i < 8; i++)
                if (B.ball[i].on && B.ball[i].stuck) B.ball[i].stuck = false, sfx(SFX_JUMP);
    }
    for (int i = 0; i < G.steps && !G.over; i++) b_step();
    if (B.shake > 0)
        B.shake -= G.dt, c->ox += 5 * sinf(B.shake * 60) * B.shake, c->oy += 4 * cosf(B.shake * 47) * B.shake;
    round_grad(c, R(12, 32, 776, 580), 14, 0xFF1B2145, 0xFF0F1226);
    for (int i = 0; i < 9; i++) fill(c, R(100 + i * 75, 40, 1, 560), 0x0AFFFFFF);
    round_line(c, R(12, 32, 776, 620), 14, 7, 0xFF39427A);
    round_line(c, R(13.500f, 33.500f, 773, 620), 13, 1.5f, 0x55AEBBFF);
    for (int y = 0; y < BR; y++)
        for (int x = 0; x < BC; x++) {
            B.hit[y][x] = MAX(0, B.hit[y][x] - G.dt * 5);
            if (B.b[y][x]) brick(c, BX + x * BW, BY + y * BH, BW, BH, B.b[y][x], B.hit[y][x]);
        }
    static const color DC[] = { 0xFF4FB9E8, 0xFF6BD08A, 0xFFF2617A, 0xFFF6CF52, 0xFFFF7BB0 };
    static const char *const DI[] = { "maximize", "clock", "flame", "users", "heart" };
    for (int i = 0; i < B.nd; i++) {
        struct rect q = R(B.drop[i].x - 19, B.drop[i].y - 11, 38, 22);
        panel3d(c, q, 11, DC[B.drop[i].kind]);
        icon(c, DI[B.drop[i].kind], center(q, 14, 14), 0xFFFFFFFF);
    }
    color hot = B.fire > 0 ? 0xFFFF9A3C : 0xFFBFD4FF;
    for (int i = 0; i < 8; i++) {
        if (!B.ball[i].on) continue;
        float (*t)[2] = B.ball[i].tr;
        if (G.dt > 0) {
            memmove(t + 1, t, 9 * sizeof(*t));
            t[0][0] = B.ball[i].x, t[0][1] = B.ball[i].y;
        }
        for (int k = 9; k > 0; k--) disc(c, t[k][0], t[k][1], 7.5f - k * 0.55f, alpha(hot, 0.05f + 0.02f * (10 - k)));
        glow(c, B.ball[i].x, B.ball[i].y, 20, hot);
        ball3d(c, B.ball[i].x, B.ball[i].y, 8, B.fire > 0 ? 0xFFFF8A2C : 0xFFE8EEFF);
    }
    struct rect p = R(B.x - B.w / 2, 562, B.w, 16);
    glow(c, B.x, 572, B.w * 0.4f, 0xFF6C8CFF);
    round_grad(c, p, 8, 0xFF9DB4FF, 0xFF4A62D8);
    round_fill(c, R(p.x + 8, p.y + 3, p.w - 16, 3), 1.5f, 0x88FFFFFF);
    round_fill(c, R(p.x, p.y, 16, 16), 8, 0xFFFF7A90), round_fill(c, R(p.x + p.w - 16, p.y, 16, 16), 8, 0xFFFF7A90);
    bits_draw(c, 420);
    hearts(c, 20, 6, B.lives);
    text_in(c, R(560, 4, 222, 24), A_RIGHT, F_MED, 14, sfmt("Wall %d", B.level), 0xCCFFFFFF);
    if (B.ball[0].stuck && G.dt > 0)
        vtext(c, 400, 480, 15, F_MED, "Click or press Space", alpha(0xFFFFFFFF, 0.55f + 0.3f * sinf(G.t * 4)));
    view_end(u, &v);
    if (G.dt > 0 && B.nd >= 0) u->cursor = CUR_NONE;
}

static void b_tile(struct canvas *c, float t) {
    static const char *const W[] = { "111111111", "222222222", "33.3333.3", "4444.4444" };
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 9; x++)
            if (W[y][x] != '.') brick(c, 8 + x * 16, 12 + y * 9, 16, 9, W[y][x] - '0', 0);
    float a = fmodf(t * 0.9f, 2), k = a < 1 ? a : 2 - a,
          x = 40 + 74 * (fmodf(t * 0.37f, 2) < 1 ? fmodf(t * 0.37f, 2) : 2 - fmodf(t * 0.37f, 2));
    glow(c, x, 54 + 30 * k, 9, 0xFFBFD4FF);
    ball3d(c, x, 54 + 30 * k, 3.6f, 0xFFE8EEFF);
    round_grad(c, R(x - 16, 88, 32, 5), 2.5f, 0xFF9DB4FF, 0xFF4A62D8);
}

// ---- Falling Blocks -----------------------------------------------------------------------------
enum { FW = 10, FH = 22 };
static const u16 SHAPE[7] = { 0x0F00, 0x6600, 0x4E00, 0x6C00, 0xC600, 0x8E00,
    0x2E00 };  // I O T S Z J L, in a box of four
static const color FCOL[] = { 0, 0xFF3CC8E8, 0xFFF5C93B, 0xFFB06BF0, 0xFF5FCB62, 0xFFF0576B, 0xFF5279F0, 0xFFF59540,
    0xFF6C7488 };
static struct {
    u8 g[FH][FW], bag[14], nbag, next[5], hold;
    int kind, x, y, rot, level, lines, moves, combo;
    bool held, back2back;
    float fall, lock, das, clear, shake;
    int dir, nfull, full[4];
} F;

static bool f_cell(int kind, int rot, int x, int y) {
    int n = kind == 1 ? 4 : kind == 0 ? 4 : 3;
    if (x < 0 || y < 0 || x >= n || y >= n) return false;
    for (int i = 0; i < rot; i++) {
        int t = x;
        x = y, y = n - 1 - t;
    }
    return SHAPE[kind] >> (15 - y * 4 - x) & 1;
}

static bool f_fits(int kind, int rot, int px, int py) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (f_cell(kind, rot, x, y)) {
                int gx = px + x, gy = py + y;
                if (gx < 0 || gx >= FW || gy >= FH || (gy >= 0 && F.g[gy][gx])) return false;
            }
    return true;
}

static int f_draw(void) {  // all seven come before one comes again
    if (F.nbag == 0) {
        for (int i = 0; i < 7; i++) F.bag[i] = i;
        for (int i = 6; i > 0; i--) {
            int j = rnd(i + 1), t = F.bag[i];
            F.bag[i] = F.bag[j], F.bag[j] = t;
        }
        F.nbag = 7;
    }
    return F.bag[--F.nbag];
}

static void f_new(int kind) {
    F.kind = kind;
    F.rot = 0;
    F.x = 3;
    F.y = kind == 0 ? 0 : 0;
    F.fall = F.lock = 0;
    F.moves = 0;
    if (!f_fits(kind, 0, F.x, F.y)) {
        F.shake = 0.5f;
        game_end(false, "Up to the top", sfmt("%d lines, level %d.", F.lines, F.level));
    }
}

static void f_next(void) {
    int k = F.next[0];
    memmove(F.next, F.next + 1, 4);
    F.next[4] = f_draw();
    F.held = false;
    f_new(k);
}

static void f_start(void) {
    memset(&F, 0, sizeof(F));
    F.level = 1;
    F.hold = 255;
    for (int i = 0; i < 5; i++) F.next[i] = f_draw();
    f_next();
}

static void f_turn(int d) {
    static const int K[2][4][5][2] = { { { { 0, 0 }, { -1, 0 }, { -1, 1 }, { 0, -2 }, { -1, -2 } },
                                           { { 0, 0 }, { 1, 0 }, { 1, -1 }, { 0, 2 }, { 1, 2 } },
                                           { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, -2 }, { 1, -2 } },
                                           { { 0, 0 }, { -1, 0 }, { -1, -1 }, { 0, 2 }, { -1, 2 } } },
        { { { 0, 0 }, { -2, 0 }, { 1, 0 }, { -2, -1 }, { 1, 2 } },
            { { 0, 0 }, { -1, 0 }, { 2, 0 }, { -1, 2 }, { 2, -1 } },
            { { 0, 0 }, { 2, 0 }, { -1, 0 }, { 2, 1 }, { -1, -2 } },
            { { 0, 0 }, { 1, 0 }, { -2, 0 }, { 1, -2 }, { -2, 1 } } } };
    if (F.kind == 1) return;
    int to = (F.rot + d + 4) % 4, row = d > 0 ? F.rot : to, sg = d > 0 ? 1 : -1;
    for (int i = 0; i < 5; i++) {
        int dx = K[F.kind == 0][row][i][0] * sg, dy = -K[F.kind == 0][row][i][1] * sg;
        if (f_fits(F.kind, to, F.x + dx, F.y + dy)) {
            F.rot = to, F.x += dx, F.y += dy;
            if (F.moves++ < 15) F.lock = 0;
            sfx_pitch(SFX_CLICK, 1.3f);
            return;
        }
    }
}

static void f_move(int d) {
    if (!f_fits(F.kind, F.rot, F.x + d, F.y)) return;
    F.x += d;
    if (F.moves++ < 15) F.lock = 0;
    sfx_pitch(SFX_CLICK, 0.9f);
}

static void f_fix(void) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (f_cell(F.kind, F.rot, x, y) && F.y + y >= 0) F.g[F.y + y][F.x + x] = F.kind + 1;
    F.nfull = 0;
    for (int y = 0; y < FH; y++) {
        bool all = true;
        for (int x = 0; x < FW; x++) all &= F.g[y][x] != 0;
        if (all && F.nfull < 4) F.full[F.nfull++] = y;
    }
    if (F.nfull) {
        static const int PTS[] = { 0, 100, 300, 500, 800 };
        static const char *const N[] = { "", "", "Double", "Triple", "Four at once!" };
        bool four = F.nfull == 4;
        int p = PTS[F.nfull] * F.level + 50 * F.combo * F.level;
        if (four && F.back2back) p += p / 2;
        F.back2back = four;
        F.combo++;
        G.score += p;
        F.clear = 0.32f;
        if (*N[F.nfull]) bits_pop(320, 30 + F.full[0] * 30, N[F.nfull], 0xFFFFFFFF);
        bits_pop(320, 56 + F.full[0] * 30, sfmt("+%d", p), 0xFFFFE08A);
        for (int i = 0; i < F.nfull; i++)
            for (int x = 0; x < FW; x++)
                bits(185 + x * 30, F.full[i] * 30 - 25, four ? 4 : 2, 170, 3.6f, 0.7f, FCOL[F.g[F.full[i]][x]]);
        sfx_pitch(four ? SFX_WIN : SFX_BREAK, 1 + 0.1f * F.nfull);
        if (four) F.shake = 0.3f;
    } else {
        F.combo = 0;
        sfx(SFX_DROP);
        f_next();
    }
}

static void f_block(struct canvas *c, float x, float y, float s, int k, float a) {
    color q = FCOL[k];
    round_grad(c, inset(R(x, y, s, s), s * 0.027f), s * 0.14f, alpha(LIGHTER(q, 0.25f), a), alpha(DARKER(q, 0.22f), a));
    round_fill(c, R(x + s * 0.16f, y + s * 0.16f, s * 0.68f, s * 0.68f), s * 0.1f, alpha(LIGHTER(q, 0.08f), a));
    round_fill(c, R(x + s * 0.16f, y + s * 0.13f, s * 0.68f, s * 0.12f), s * 0.05f, alpha(0x66FFFFFF, a));
}

static void f_small(struct canvas *c, int k, float cx, float cy, float s, float a) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (f_cell(k, 0, x, y))
                f_block(c, cx - (k < 2 ? 2 : 1.5f) * s + x * s, cy - (k == 0 ? 1.5f : 1) * s + y * s, s, k + 1, a);
}

#ifdef VX_HOST
static void f_bot(void) {  // looks for the place with the least holes
    static int want_x, want_r, last = -1;
    if (F.nfull) return;
    int key = F.lines * 7919 + F.kind * 31 + F.next[0] * 7 + F.next[4] + (int)G.score;
    if (key != last) {
        last = key;
        float top = -1e9f;
        for (int rot = 0; rot < 4; rot++)
            for (int x = -2; x < FW; x++) {
                if (!f_fits(F.kind, rot, x, F.y)) continue;
                int y = F.y, h[FW] = { 0 }, holes = 0, sum = 0, bump = 0, lines = 0;
                while (f_fits(F.kind, rot, x, y + 1)) y++;
                u8 g[FH][FW];
                memcpy(g, F.g, sizeof(g));
                for (int k = 0; k < 16; k++)
                    if (f_cell(F.kind, rot, k % 4, k / 4)) g[y + k / 4][x + k % 4] = 1;
                for (int i = 0; i < FH; i++) {
                    int n = 0;
                    for (int j = 0; j < FW; j++) n += g[i][j] != 0;
                    if (n == FW) lines++;
                }
                for (int j = 0; j < FW; j++)
                    for (int i = 0; i < FH; i++) {
                        if (g[i][j] && !h[j]) h[j] = FH - i;
                        else if (!g[i][j] && h[j]) holes++;
                    }
                for (int j = 0; j < FW; j++) sum += h[j], bump += j ? abs(h[j] - h[j - 1]) : 0;
                float v = -0.51f * sum + 0.76f * lines * FW - 3.6f * holes - 0.18f * bump;
                if (v > top) top = v, want_x = x, want_r = rot;
            }
    }
    if (f_fits(F.kind, want_r, want_x, F.y)) F.rot = want_r, F.x = want_x;
    bot_key(' ', (int)(G.t * 60) % 6 == 0);
}
#endif

static void f_frame(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF10122A);
    struct view v = view_begin(u, r, 640, 640);
    struct canvas *c = u->c;
    if (F.clear > 0 && G.dt > 0) {
        F.clear -= G.dt;
        if (F.clear <= 0) {
            for (int i = 0; i < F.nfull; i++) {
                memmove(F.g[1], F.g[0], F.full[i] * FW);
                memset(F.g[0], 0, FW);
            }
            F.lines += F.nfull;
            F.nfull = 0;
            int was = F.level;
            F.level = 1 + F.lines / 10;
            if (F.level > was) sfx(SFX_LEVEL), bits_pop(320, 300, sfmt("Level %d", F.level), 0xFFFFFFFF);
            f_next();
        }
    } else if (G.dt > 0) {
        if (game_key(u, KEY_UP) || game_key(u, 'X') || game_key(u, 'W')) f_turn(1);
        if (game_key(u, 'Z') || game_key(u, 'Y')) f_turn(-1);
        if ((game_key(u, 'C') || game_key(u, KEY_TAB)) && !F.held) {
            int k = F.hold;
            F.hold = F.kind;
            if (k == 255) f_next();
            else f_new(k);
            F.held = true;
            sfx(SFX_CARD);
        }
        int dir = (game_down(u, KEY_RIGHT, 32) ? 1 : 0) - (game_down(u, KEY_LEFT, 30) ? 1 : 0);
        if (dir != F.dir) F.dir = dir, F.das = 0.17f, dir ? f_move(dir) : (void)0;
        else if (dir)
            for (F.das -= G.dt; F.das <= 0; F.das += 0.035f) f_move(dir);
        bool soft = game_down(u, KEY_DOWN, 31);
        float each = powf(0.8f - (MIN(F.level, 20) - 1) * 0.007f, MIN(F.level, 20) - 1);
        if (soft) each = MIN(each, 0.045f);
        bool low = !f_fits(F.kind, F.rot, F.x, F.y + 1);
        if (game_key(u, ' ')) {
            int n = 0;
            while (f_fits(F.kind, F.rot, F.x, F.y + 1)) F.y++, n++;
            G.score += 2 * n;
            F.shake = MAX(F.shake, 0.1f);
            f_fix();
        } else if (low) {
            F.lock += G.dt;
            F.fall = 0;
            if (F.lock > 0.5f) f_fix();
        } else
            for (F.fall += G.dt; F.fall >= each && f_fits(F.kind, F.rot, F.x, F.y + 1); F.fall -= each)
                F.y++, F.lock = 0, G.score += soft;
    }
    round_grad(c, R(0, 0, 640, 640), 0, 0xFF1A1D42, 0xFF0D0F22);
    if (F.shake > 0) F.shake -= G.dt, c->oy += 8 * sinf(F.shake * 50) * F.shake;
    struct rect g = R(170, 20, 300, 600);
    round_fill(c, inset(g, -8), 12, 0xFF2B2F62);
    round_fill(c, inset(g, -2), 6, 0xFF0B0C1C);
    for (int i = 1; i < FW; i++) fill(c, R(g.x + i * 30, g.y, 1, 600), 0x0CFFFFFF);
    for (int i = 1; i < 20; i++) fill(c, R(g.x, g.y + i * 30, 300, 1), 0x0CFFFFFF);
    for (int y = 2; y < FH; y++)
        for (int x = 0; x < FW; x++) {
            if (!F.g[y][x]) continue;
            float a = 1;
            for (int i = 0; i < F.nfull; i++)
                if (F.full[i] == y) a = clampf(F.clear / 0.32f, 0, 1);
            f_block(c, g.x + x * 30, g.y + (y - 2) * 30, 30, G.over ? 8 : F.g[y][x], a);
        }
    for (int i = 0; i < F.nfull; i++)
        fill(c, R(g.x, g.y + (F.full[i] - 2) * 30, 300, 30), alpha(0xFFFFFFFF, clampf(F.clear / 0.32f, 0, 1) * 0.8f));
    if (!F.nfull && !G.over) {
        int gy = F.y;
        while (f_fits(F.kind, F.rot, F.x, gy + 1)) gy++;
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) {
                if (!f_cell(F.kind, F.rot, x, y)) continue;
                if (gy + y >= 2)
                    round_line(c, inset(R(g.x + (F.x + x) * 30, g.y + (gy + y - 2) * 30, 30, 30), 2), 4, 1.5f,
                        alpha(FCOL[F.kind + 1], 0.6f));
                if (F.y + y >= 2) f_block(c, g.x + (F.x + x) * 30, g.y + (F.y + y - 2) * 30, 30, F.kind + 1, 1);
            }
    }
    text_in(c, R(20, 26, 130, 20), A_CENTER, F_BOLD, 13, "KEPT", 0x99FFFFFF);
    round_fill(c, R(30, 50, 110, 84), 12, 0x33000000);
    if (F.hold < 7) f_small(c, F.hold, 85, 92, 21, F.held ? 0.4f : 1);
    text_in(c, R(490, 26, 130, 20), A_CENTER, F_BOLD, 13, "NEXT", 0x99FFFFFF);
    round_fill(c, R(500, 50, 110, 320), 12, 0x33000000);
    for (int i = 0; i < 4; i++) f_small(c, F.next[i], 555, 92 + i * 76, i ? 18 : 22, i ? 0.75f : 1);
    text_in(c, R(20, 180, 130, 18), A_CENTER, F_MED, 12, "LEVEL", 0x99FFFFFF),
        text_in(c, R(20, 198, 130, 36), A_CENTER, F_BOLD, 28, sfmt("%d", F.level), 0xFFFFFFFF);
    text_in(c, R(20, 250, 130, 18), A_CENTER, F_MED, 12, "LINES", 0x99FFFFFF),
        text_in(c, R(20, 268, 130, 36), A_CENTER, F_BOLD, 28, sfmt("%d", F.lines), 0xFFFFFFFF);
    round_fill(c, R(40, 312, 90, 6), 3, 0x33FFFFFF),
        round_fill(c, R(40, 312, 90 * (F.lines % 10) / 10.0f, 6), 3, 0xFF7C8CFF);
    bits_draw(c, 500);
    view_end(u, &v);
}

static void f_tile(struct canvas *c, float t) {
    static const char *const W[] = { "....2..5..", "3..22.55.7", "33422155.7", "3.44111177" };
    const float s = 11;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 10; x++)
            if (W[y][x] != '.') f_block(c, 25 + x * s, 56 + y * s, s, W[y][x] - '0', 1);
    float fy = 6 + fmodf(t * 14, 44);
    int k = 2;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (f_cell(k, 2, x, y)) f_block(c, 47 + x * s, fy - 11 + y * s, s, 3, 1);
}

// ---- Star Defender ------------------------------------------------------------------------------
enum { SW_ = 640, SH_ = 720 };
static const float SHIP[][2] = { { 0, -1 }, { 0.2f, -0.35f }, { 0.3f, 0.1f }, { 0.95f, 0.55f }, { 0.95f, 0.75f },
    { 0.35f, 0.62f }, { 0.2f, 0.85f }, { -0.2f, 0.85f }, { -0.35f, 0.62f }, { -0.95f, 0.75f }, { -0.95f, 0.55f },
    { -0.3f, 0.1f }, { -0.2f, -0.35f } };
static struct {
    float x, y, cool, safe, shield, mx, my;
    int lives, wave, power, bombs, n, ns, nh, nd, boss;
    float pause, flash, sway;
    struct foe {
        float x, y, hx, hy, t, cool, hit, vx, vy;
        int kind, hp, full, mode;  // mode 0 arrives, 1 stays in its place, 2 dives
    } e[60];
    struct {
        float x, y, vx, vy;
    } s[90], h[90];
    struct {
        float x, y;
        int kind;
    } d[8];
} S;

static void s_wave(void) {
    S.wave++;
    S.n = 0;
    S.boss = S.wave % 5 == 0;
    if (S.boss) {
        S.e[S.n++] =
            (struct foe){ .x = 320, .y = -120, .hx = 320, .hy = 150, .kind = 3, .hp = 60 + S.wave * 14, .cool = 2 };
        S.e[0].full = S.e[0].hp;
    } else {
        int rows = MIN(3 + S.wave / 3, 5), cols = MIN(6 + S.wave / 2, 9);
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < cols; x++) {
                int k = y == 0 ? 2 : y == 1 && S.wave > 1 ? 1 : 0;
                struct foe *e = &S.e[S.n++];
                *e = (struct foe){ .hx = 320 + (x - (cols - 1) / 2.0f) * 58,
                    .hy = 70 + y * 48,
                    .kind = k,
                    .hp = k == 2 ? 3 + S.wave / 4
                        : k == 1 ? 2
                                 : 1,
                    .t = -(x * 0.12f + y * 0.34f),
                    .cool = rndf(2, 9) };
                e->full = e->hp;
                e->x = y & 1 ? -60 : 700, e->y = 300;
            }
    }
    bits_pop(320, 330, S.boss ? "Here comes the mother ship" + 0 : sfmt("Wave %d", S.wave), 0xFFFFFFFF);
    if (S.boss) bits_pop(320, 330, "Mother ship", 0xFFFF8A9A);
}

static void s_start(void) {
    memset(&S, 0, sizeof(S));
    S.x = 320, S.y = 640, S.lives = 3, S.power = 1, S.bombs = 2, S.safe = 2;
    s_wave();
}

static void s_die(void) {
    if (S.safe > 0 || G.over) return;
    if (S.shield > 0) {
        S.shield = 0, S.safe = 1;
        sfx(SFX_HIT);
        return;
    }
    bits(S.x, S.y, 50, 320, 5, 1.1f, 0xFFFFB05A);
    sfx(SFX_BOOM);
    S.flash = 0.3f;
    S.power = MAX(1, S.power - 1);
    if (--S.lives < 0) game_end(false, "The ship is lost", sfmt("You held out until wave %d.", S.wave));
    S.x = 320, S.y = 640, S.safe = 2.6f;
}

static void s_shot(float x, float y, float vx, float vy, bool foe) {
    int *n = foe ? &S.nh : &S.ns;
    if (*n >= 90) return;
    if (foe) S.h[*n].x = x, S.h[*n].y = y, S.h[*n].vx = vx, S.h[*n].vy = vy;
    else S.s[*n].x = x, S.s[*n].y = y, S.s[*n].vx = vx, S.s[*n].vy = vy;
    ++*n;
}

static void s_hurt(int i, int by) {
    struct foe *e = &S.e[i];
    static const color FC[] = { 0xFF6BE0A0, 0xFFFFC04D, 0xFFFF6B8A, 0xFFC27BEF };
    static const int PTS[] = { 50, 80, 150, 3000 };
    e->hp -= by;
    e->hit = 1;
    if (e->hp > 0) {
        sfx_pitch(SFX_TICK, 1);
        return;
    }
    G.score += PTS[e->kind] * (e->mode == 2 ? 2 : 1);
    bits(e->x, e->y, e->kind == 3 ? 120 : 18, e->kind == 3 ? 420 : 210, e->kind == 3 ? 6 : 4,
        e->kind == 3 ? 1.6f : 0.7f, FC[e->kind]);
    sfx_pitch(SFX_BOOM, e->kind == 3 ? 0.6f : 1.4f + 0.2f * (2 - MIN(e->kind, 2)));
    if (e->kind == 3) S.flash = 0.4f;
    if ((rnd(100) < 7 || e->kind == 3) && S.nd < 8) S.d[S.nd].x = e->x, S.d[S.nd].y = e->y, S.d[S.nd++].kind = rnd(3);
    S.e[i] = S.e[--S.n];
}

static void s_step(void) {
    const float dt = 1 / 120.0f;
    S.cool -= dt, S.safe -= dt, S.flash -= dt, S.shield -= dt;
    S.sway += dt;
    for (int i = 0; i < S.ns; i++) {
        S.s[i].x += S.s[i].vx * dt, S.s[i].y += S.s[i].vy * dt;
        bool gone = S.s[i].y < -20 || S.s[i].x < -20 || S.s[i].x > 660;
        for (int k = 0; k < S.n && !gone; k++) {
            float rr = S.e[k].kind == 3 ? 74 : 21, dx = S.e[k].x - S.s[i].x, dy = S.e[k].y - S.s[i].y;
            if (dx * dx + dy * dy < rr * rr) s_hurt(k, 1), gone = true;
        }
        if (gone) S.s[i--] = S.s[--S.ns];
    }
    for (int i = 0; i < S.nh; i++) {
        S.h[i].x += S.h[i].vx * dt, S.h[i].y += S.h[i].vy * dt;
        float dx = S.h[i].x - S.x, dy = S.h[i].y - S.y;
        bool hit = dx * dx + dy * dy < 15 * 15 && S.safe <= 0;
        if (hit) s_die();
        if (hit || S.h[i].y > 740 || S.h[i].x < -20 || S.h[i].x > 660 || S.h[i].y < -40) S.h[i--] = S.h[--S.nh];
    }
    for (int i = 0; i < S.nd; i++) {
        S.d[i].y += 120 * dt;
        float dx = S.d[i].x - S.x, dy = S.d[i].y - S.y;
        bool got = dx * dx + dy * dy < 34 * 34;
        if (got) {
            static const char *const N[] = { "More power", "Shield", "+1 bomb" };
            if (S.d[i].kind == 0) S.power = MIN(S.power + 1, 5);
            else if (S.d[i].kind == 1) S.shield = 12;
            else S.bombs++;
            bits_pop(S.x, S.y - 40, S.d[i].kind == 0 && S.power == 5 ? "Full" : N[S.d[i].kind], 0xFFFFFFFF);
            G.score += 100;
            sfx(SFX_POWER);
        }
        if (got || S.d[i].y > 740) S.d[i--] = S.d[--S.nd];
    }
    float sway = sinf(S.sway * 0.9f) * 40;
    for (int i = 0; i < S.n; i++) {
        struct foe *e = &S.e[i];
        e->t += dt;
        e->cool -= dt;
        e->hit = MAX(0, e->hit - dt * 7);
        if (e->kind == 3) {
            if (e->mode == 0) {
                e->y += (e->hy - e->y) * 0.012f;
                if (e->y > e->hy - 4) e->mode = 1;
            } else {
                e->x = 320 + sinf(e->t * 0.6f) * 190;
                e->y = e->hy + sinf(e->t * 1.1f) * 26;
                if (e->cool < 0) {
                    bool ring_ = (int)(e->t / 5) % 2;
                    e->cool = ring_ ? 1.5f : 0.28f;
                    if (ring_)
                        for (int k = 0; k < 14; k++)
                            s_shot(
                                e->x, e->y + 20, cosf(k * 0.4488f + e->t) * 170, sinf(k * 0.4488f + e->t) * 170, true);
                    else {
                        float a = atan2f(S.y - e->y, S.x - e->x) + rndf(-0.12f, 0.12f);
                        s_shot(e->x + (rnd(2) ? 46 : -46), e->y + 40, cosf(a) * 260, sinf(a) * 260, true);
                    }
                    sfx_pitch(SFX_SHOT, 0.5f);
                }
            }
        } else if (e->mode == 0) {
            if (e->t > 0) {  // flies a bow into its place
                float k = smooth(e->t / 1.6f), side = e->x < 320 ? -60 : 700;
                if (e->vx == 0) e->vx = side;
                float px = e->vx, a = (1 - k) * (1 - k), b = 2 * k * (1 - k), d = k * k;
                e->x = a * px + b * 320 + d * (e->hx + sway), e->y = a * 420 + b * 560 + d * e->hy;
                if (e->t > 1.6f) e->mode = 1;
            }
        } else if (e->mode == 1) {
            e->x = e->hx + sway, e->y = e->hy + sinf(S.sway * 2 + e->hx) * 5;
            if (e->cool < 0) {
                e->cool = rndf(3, 10) / (1 + S.wave * 0.06f);
                if (e->kind == 2) s_shot(e->x, e->y + 16, (S.x - e->x) * 0.25f, 230, true), sfx_pitch(SFX_SHOT, 0.7f);
                else if (rnd(100) < 40 + S.wave * 3)
                    e->mode = 2, e->t = 0, e->vx = (S.x - e->x) * 0.6f, e->vy = 180 + S.wave * 6,
                    sfx_pitch(SFX_JUMP, 0.5f);
            }
        } else {
            e->vx += clampf(S.x - e->x, -160, 160) * dt * 1.6f;
            e->x += e->vx * dt, e->y += e->vy * dt;
            if (e->kind == 1 && e->cool < 0 && e->y < 480) e->cool = 0.9f, s_shot(e->x, e->y + 14, 0, 290, true);
            if (e->y > 760) e->y = -40, e->mode = 0, e->t = 0.8f, e->vx = e->hx, e->x = e->hx, e->mode = 1;
        }
        float rr = e->kind == 3 ? 78 : 30, dx = e->x - S.x, dy = e->y - S.y;
        if (dx * dx + dy * dy < rr * rr && S.safe <= 0) {
            s_die();
            if (e->kind != 3) s_hurt(i--, 99);
        }
    }
    if (!S.n && !G.over) {
        S.pause += dt;
        if (S.pause > 1.4f) S.pause = 0, G.score += 200 * S.wave, sfx(SFX_LEVEL), s_wave();
    }
}

static void s_ship(struct canvas *c, float x, float y, float s, float t) {
    float f = 0.7f + 0.3f * sinf(t * 40);
    p_begin(c);
    p_move(x - s * 0.16f, y + s * 0.8f), p_quad(x, y + s * (1.3f + 0.5f * f), x + s * 0.16f, y + s * 0.8f), p_close();
    p_fill_grad(0xFFFFE9A8, 0x00FF7A2C, 0, y + s * 0.8f, 0, y + s * 1.7f);
    poly(c, x, y, s, 0, SHIP, LEN(SHIP), 0xFFF2F6FF, 0xFF7D8FC8);
    static const float WING[][2] = { { 0.3f, 0.15f }, { 0.95f, 0.55f }, { 0.95f, 0.75f }, { 0.35f, 0.6f } };
    float w2[4][2];
    for (int i = 0; i < 4; i++) w2[i][0] = -WING[i][0], w2[i][1] = WING[i][1];
    poly(c, x, y, s, 0, WING, 4, 0xFFFF7A90, 0xFFC83A5E);
    poly(c, x, y, s, 0, w2, 4, 0xFFFF7A90, 0xFFC83A5E);
    p_begin(c);
    p_move(x + s * 0.13f, y - s * 0.2f), p_arc(x, y - s * 0.2f, s * 0.13f, s * 0.3f, 0, 6.2831853f), p_close();
    p_fill_grad(0xFFB7F0FF, 0xFF2D7FC4, 0, y - s * 0.5f, 0, y + s * 0.1f);
}

static void s_foe(struct canvas *c, float x, float y, float s, int kind, float t, float hit) {
    static const color A[] = { 0xFF7DF0B4, 0xFFFFD36B, 0xFFFF8AA4, 0xFFCBA0FF },
                       D[] = { 0xFF1E8A5C, 0xFFC4761A, 0xFFB8325A, 0xFF5C3AA8 };
    color a = LIGHTER(A[kind], hit), d = LIGHTER(D[kind], hit * 0.8f);
    float w = sinf(t * 6 + x * 0.1f) * 0.12f;
    if (kind == 0) {  // a round drone with two arms
        for (int k = -1; k < 2; k += 2) {
            p_begin(c);
            p_move(x + k * s * 0.5f, y - s * 0.1f),
                p_quad(x + k * s * (1.05f + w), y - s * 0.3f, x + k * s * (0.95f + w), y + s * 0.6f),
                p_quad(x + k * s * 0.8f, y + s * 0.2f, x + k * s * 0.45f, y + s * 0.3f), p_close();
            p_fill(d);
        }
        p_begin(c), p_move(x + s * 0.62f, y), p_arc(x, y, s * 0.62f, s * 0.56f, 0, 6.2831853f), p_close(),
            p_fill_grad(a, d, 0, y - s * 0.6f, 0, y + s * 0.6f);
        disc(c, x, y + s * 0.02f, s * 0.26f, 0xFF10222A), disc(c, x, y + s * 0.02f, s * 0.13f, 0xFFFFFFFF);
    } else if (kind == 1) {  // a dart
        static const float P1[][2] = { { 0, 1 }, { 0.35f, 0.1f }, { 1, -0.35f }, { 0.45f, -0.75f }, { 0.15f, -0.45f },
            { -0.15f, -0.45f }, { -0.45f, -0.75f }, { -1, -0.35f }, { -0.35f, 0.1f } };
        poly(c, x, y, s, 0, P1, LEN(P1), a, d);
        disc(c, x - s * 0.18f, y - s * 0.02f, s * 0.12f, 0xFF3A1D08),
            disc(c, x + s * 0.18f, y - s * 0.02f, s * 0.12f, 0xFF3A1D08);
    } else if (kind == 2) {  // a gunner
        static const float P2[][2] = { { -0.4f, -0.8f }, { 0.4f, -0.8f }, { 0.95f, -0.15f }, { 0.7f, 0.55f },
            { 0.35f, 0.3f }, { 0.16f, 0.9f }, { -0.16f, 0.9f }, { -0.35f, 0.3f }, { -0.7f, 0.55f },
            { -0.95f, -0.15f } };
        poly(c, x, y, s, 0, P2, LEN(P2), a, d);
        round_fill(c, R(x - s * 0.42f, y - s * 0.32f, s * 0.84f, s * 0.22f), s * 0.1f, 0xFF2A0B18);
        disc(c, x + s * 0.24f * sinf(t * 3), y - s * 0.21f, s * 0.09f, 0xFFFFE08A);
    } else {
        for (int k = -1; k < 2; k += 2) {
            p_begin(c);
            p_move(x + k * s * 0.3f, y - s * 0.5f),
                p_quad(x + k * s * 1.3f, y - s * 0.6f, x + k * s * 1.25f, y + s * 0.5f),
                p_quad(x + k * s * 0.9f, y + s * 0.1f, x + k * s * 0.4f, y + s * 0.45f), p_close();
            p_fill_grad(a, d, 0, y - s * 0.6f, 0, y + s * 0.5f);
            disc(c, x + k * s * 0.62f, y + s * 0.42f, s * 0.12f, 0xFF25133F);
        }
        p_begin(c), p_move(x + s * 0.6f, y), p_arc(x, y, s * 0.6f, s * 0.66f, 0, 6.2831853f), p_close(),
            p_fill_grad(a, d, 0, y - s * 0.7f, 0, y + s * 0.7f);
        glow(c, x, y, s * 0.5f, 0xFFFF5A7A);
        disc(c, x, y, s * 0.24f, 0xFF25133F), disc(c, x, y, s * (0.13f + 0.03f * sinf(t * 5)), 0xFFFF6B8A);
    }
}

static void stars_down(struct canvas *c, float w, float h, float t, int n) {
    for (int i = 0; i < n; i++) {
        float d = 0.3f + 0.7f * mess1(i + 300), y = fmodf(mess1(i + 100) * h + t * 60 * d * d, h);
        disc(c, mess1(i) * w, y, 0.6f + 1.2f * d * d, alpha(0xFFFFFFFF, 0.25f + 0.55f * d));
    }
}

static void s_frame(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF070816);
    struct view v = view_begin(u, r, SW_, SH_);
    struct canvas *c = u->c;
    if (G.dt > 0) {
        float dx = (game_down(u, KEY_RIGHT, 32) ? 1 : 0) - (game_down(u, KEY_LEFT, 30) ? 1 : 0),
              dy = (game_down(u, KEY_DOWN, 31) ? 1 : 0) - (game_down(u, KEY_UP, 17) ? 1 : 0);
        if (fabsf(VX - S.mx) + fabsf(VY - S.my) > 0.5f && VX > 0 && VX < SW_)
            S.x += clampf(VX - S.x, -1500 * G.dt, 1500 * G.dt), S.y += clampf(VY - S.y, -1500 * G.dt, 1500 * G.dt);
        S.mx = VX, S.my = VY;
        S.x = clampf(S.x + dx * 380 * G.dt, 26, SW_ - 26), S.y = clampf(S.y + dy * 320 * G.dt, 360, SH_ - 44);
        if ((game_down(u, KEY_SPACE, 0) || u->down) && S.cool <= 0) {
            S.cool = 0.15f;
            for (int i = 0; i < S.power; i++)
                s_shot(S.x + (i - (S.power - 1) / 2.0f) * 13, S.y - 24, (i - (S.power - 1) / 2.0f) * 34, -760, false);
            sfx(SFX_SHOT);
        }
        if ((game_key(u, 'B') || game_key(u, KEY_ENTER) || (u->rpressed && VX > 0)) && S.bombs > 0) {
            S.bombs--;
            S.flash = 0.5f;
            S.nh = 0;
            sfx(SFX_BOOM);
            for (int i = S.n - 1; i >= 0; i--)
                if (S.e[i].y > -20) s_hurt(i, S.e[i].kind == 3 ? 25 : 5);
        }
    }
    for (int i = 0; i < G.steps && !G.over; i++) s_step();
    round_grad(c, R(0, 0, SW_, SH_), 0, 0xFF141238, 0xFF06060F);
    haze(c, 540, 170, 330, 210, 0x33B06BF0);
    haze(c, 80, 590, 300, 220, 0x332C8AD8);
    stars_down(c, SW_, SH_, G.t, 70);
    for (int i = 0; i < S.ns; i++)
        round_grad(c, R(S.s[i].x - 2.2f, S.s[i].y - 11, 4.4f, 20), 2.2f, 0xFFFFFFFF, 0xFF5BC8FF);
    for (int i = 0; i < S.nh; i++)
        glow(c, S.h[i].x, S.h[i].y, 12, 0xFFFF5A6E), disc(c, S.h[i].x, S.h[i].y, 4.5f, 0xFFFFC9CF);
    for (int i = 0; i < S.n; i++)
        s_foe(c, S.e[i].x, S.e[i].y, S.e[i].kind == 3 ? 78 : 20, S.e[i].kind, G.t, S.e[i].hit);
    static const color DC[] = { 0xFF4FB9E8, 0xFF6BD08A, 0xFFF2617A };
    static const char *const DI[] = { "zap", "shield", "sun" };
    for (int i = 0; i < S.nd; i++)
        glow(c, S.d[i].x, S.d[i].y, 28, DC[S.d[i].kind]), ball3d(c, S.d[i].x, S.d[i].y, 15, DC[S.d[i].kind]),
            icon(c, DI[S.d[i].kind], R(S.d[i].x - 8, S.d[i].y - 8, 16, 16), 0xFFFFFFFF);
    if (!G.over && (S.safe <= 0 || fmodf(S.safe, 0.24f) < 0.14f)) s_ship(c, S.x, S.y, 26, G.t);
    if (S.shield > 0)
        ring(c, S.x, S.y + 2, 34, 2.5f, alpha(0xFF7DF0D8, S.shield < 3 ? fabsf(sinf(S.shield * 6)) : 0.8f));
    bits_draw(c, 0);
    if (S.flash > 0) fill(c, R(0, 0, SW_, SH_), alpha(0xFFFFFFFF, S.flash * 0.8f));
    if (S.n && S.e[0].kind == 3)
        round_fill(c, R(170, 16, 300, 8), 4, 0x44FFFFFF),
            round_fill(c, R(170, 16, 300.0f * MAX(S.e[0].hp, 0) / S.e[0].full, 8), 4, 0xFFFF6B8A);
    hearts(c, 14, 12, S.lives);
    for (int i = 0; i < S.bombs; i++) icon(c, "sun", R(604 - i * 24, 12, 20, 20), 0xFFFFC46B);
    view_end(u, &v);
    if (G.dt > 0) u->cursor = CUR_NONE;
}

static void s_tile(struct canvas *c, float t) {
    stars_down(c, 160, 100, t, 24);
    for (int i = 0; i < 4; i++)
        s_foe(c, 41 + i * 26 + 5 * sinf(t), 22, 9, i % 2 ? 1 : 2, t, 0),
            s_foe(c, 41 + i * 26 + 5 * sinf(t), 42, 9, 0, t, 0);
    float y = 72 - fmodf(t * 90, 40);
    round_grad(c, R(86 + 14 * sinf(t) - 1, y, 2, 8), 1, 0xFFFFFFFF, 0xFF5BC8FF);
    s_ship(c, 86 + 14 * sinf(t), 82, 11, t);
}

// ---- Meteors ------------------------------------------------------------------------------------
static struct {
    float x, y, vx, vy, a, cool, safe, jet;
    int lives, wave, n, ns;
    struct rock {
        float x, y, vx, vy, a, spin, r;
        int seed, size;
    } r[40];
    struct {
        float x, y, vx, vy, t;
        bool foe;
    } s[40];
    struct {
        float x, y, vx, t, cool;
        bool on;
    } ufo;
    float next_ufo;
} M;

static void m_rock(float x, float y, int size, float v) {
    if (M.n >= LEN(M.r)) return;
    float a = rndf(0, 6.28f);
    M.r[M.n++] = (struct rock){ x, y, cosf(a) * v, sinf(a) * v, a, rndf(-1.4f, 1.4f),
        size == 3       ? 52
            : size == 2 ? 30
                        : 16,
        rnd(9999), size };
}

static void m_wave(void) {
    M.wave++;
    for (int i = 0; i < MIN(3 + M.wave, 11); i++) {
        float x, y;
        do x = rndf(0, 960), y = rndf(0, 600);
        while (hypotf(x - M.x, y - M.y) < 220);
        m_rock(x, y, 3, rndf(30, 60 + M.wave * 8));
    }
}

static void m_start(void) {
    memset(&M, 0, sizeof(M));
    M.x = 480, M.y = 300, M.a = -1.5708f, M.lives = 3, M.safe = 2, M.next_ufo = 18;
    m_wave();
}

static void m_fire(float x, float y, float a, float v, bool foe) {
    if (M.ns >= LEN(M.s)) return;
    M.s[M.ns].x = x, M.s[M.ns].y = y, M.s[M.ns].vx = cosf(a) * v, M.s[M.ns].vy = sinf(a) * v,
    M.s[M.ns].t = foe ? 1.8f : 1.05f, M.s[M.ns++].foe = foe;
}

static void m_split(int i) {
    struct rock k = M.r[i];
    M.r[i] = M.r[--M.n];
    G.score += k.size == 3 ? 20 : k.size == 2 ? 50 : 100;
    bits(k.x, k.y, 8 * k.size, 130, 3 + k.size, 0.8f, 0xFFB6A48E);
    sfx_pitch(SFX_BOOM, 2.0f - 0.4f * k.size);
    for (int j = 0; k.size > 1 && j < 2; j++) m_rock(k.x, k.y, k.size - 1, rndf(50, 90 + M.wave * 9));
}

static void m_die(void) {
    if (M.safe > 0) return;
    bits(M.x, M.y, 46, 260, 4, 1.1f, 0xFF8FD0FF);
    sfx(SFX_BOOM);
    if (--M.lives < 0) game_end(false, "Out of ships", sfmt("You cleared %d fields.", M.wave - 1));
    M.x = 480, M.y = 300, M.vx = M.vy = 0, M.a = -1.5708f, M.safe = 2.5f;
}

#define WRAP(p) \
    (p.x < -56 ? p.x += 1072 : p.x > 1016 ? p.x -= 1072 : 0, p.y < -56 ? p.y += 712 : p.y > 656 ? p.y -= 712 : 0)

static void m_step(void) {
    const float dt = 1 / 120.0f;
    M.cool -= dt, M.safe -= dt;
    M.x += M.vx * dt, M.y += M.vy * dt;
    WRAP(M);
    for (int i = 0; i < M.n; i++) {
        struct rock *k = &M.r[i];
        k->x += k->vx * dt, k->y += k->vy * dt, k->a += k->spin * dt;
        WRAP((*k));
        if (hypotf(k->x - M.x, k->y - M.y) < k->r * 0.86f + 11 && M.safe <= 0) {
            m_die();
            m_split(i);
            return;
        }
    }
    for (int i = 0; i < M.ns; i++) {
        M.s[i].x += M.s[i].vx * dt, M.s[i].y += M.s[i].vy * dt, M.s[i].t -= dt;
        WRAP(M.s[i]);
        bool gone = M.s[i].t < 0;
        for (int k = 0; k < M.n && !gone; k++)
            if (hypotf(M.r[k].x - M.s[i].x, M.r[k].y - M.s[i].y) < M.r[k].r) m_split(k), gone = true;
        if (!gone && M.s[i].foe && hypotf(M.x - M.s[i].x, M.y - M.s[i].y) < 14 && M.safe <= 0) m_die(), gone = true;
        if (!gone && !M.s[i].foe && M.ufo.on && hypotf(M.ufo.x - M.s[i].x, M.ufo.y - M.s[i].y) < 24) {
            M.ufo.on = false;
            G.score += 500, gone = true;
            bits(M.ufo.x, M.ufo.y, 40, 260, 4, 1, 0xFF9BF07C), bits_pop(M.ufo.x, M.ufo.y, "+500", 0xFFFFFFFF),
                sfx(SFX_BOOM);
        }
        if (gone) M.s[i--] = M.s[--M.ns];
    }
    if (M.ufo.on) {
        M.ufo.x += M.ufo.vx * dt, M.ufo.t += dt, M.ufo.y += sinf(M.ufo.t * 2) * 60 * dt;
        if ((M.ufo.cool -= dt) < 0)
            M.ufo.cool = 1.3f,
            m_fire(M.ufo.x, M.ufo.y, atan2f(M.y - M.ufo.y, M.x - M.ufo.x) + rndf(-0.25f, 0.25f), 300, true),
            sfx_pitch(SFX_SHOT, 0.6f);
        if (M.ufo.x < -60 || M.ufo.x > 1020) M.ufo.on = false;
        if (hypotf(M.ufo.x - M.x, M.ufo.y - M.y) < 34) m_die();
    } else if ((M.next_ufo -= dt) < 0) {
        bool left = rnd(2);
        M.next_ufo = rndf(14, 26), M.ufo.on = true, M.ufo.t = 0, M.ufo.cool = 1, M.ufo.x = left ? -50 : 1010,
        M.ufo.y = rndf(80, 500), M.ufo.vx = left ? 110 : -110;
    }
    if (!M.n)
        sfx(SFX_LEVEL), M.safe = MAX(M.safe, 1.5f), m_wave(), bits_pop(480, 240, sfmt("Field %d", M.wave), 0xFFFFFFFF);
}

static void rock(struct canvas *c, const struct rock *k) {
    p_begin(c);
    for (int i = 0; i < 12; i++) {
        float a = k->a + i * 0.5236f, d = k->r * (0.78f + 0.3f * mess1(k->seed + i)), x = k->x + cosf(a) * d,
              y = k->y + sinf(a) * d;
        if (i) p_line(x, y);
        else p_move(x, y);
    }
    p_close();
    p_fill_grad(0xFFB9A892, 0xFF4B3F3A, k->x - k->r * 0.4f, k->y - k->r, k->x + k->r * 0.4f, k->y + k->r);
    for (int i = 0; i < k->size + 1; i++) {
        float a = k->a + mess1(k->seed + 40 + i) * 6.28f, d = k->r * 0.55f * mess1(k->seed + 60 + i),
              q = k->r * (0.1f + 0.14f * mess1(k->seed + 80 + i));
        disc(c, k->x + cosf(a) * d, k->y + sinf(a) * d, q, 0x44201812),
            disc(c, k->x + cosf(a) * d + q * 0.15f, k->y + sinf(a) * d + q * 0.2f, q * 0.8f, 0x22FFFFFF);
    }
}

static void rocket(struct canvas *c, float x, float y, float s, float a, float jet) {
    static const float H[][2] = { { 1.15f, 0 }, { -0.75f, 0.72f }, { -0.42f, 0 }, { -0.75f, -0.72f } },
                       Q[][2] = { { 0.7f, 0 }, { -0.3f, 0.3f }, { -0.16f, 0 }, { -0.3f, -0.3f } },
                       J[][2] = { { -0.5f, 0.22f }, { -1.6f, 0 }, { -0.5f, -0.22f } };
    if (jet > 0) poly(c, x, y, s * (0.8f + 0.4f * jet), a, J, 3, 0xFFFFD08A, 0xFFFF7A2C);
    poly(c, x, y, s, a, H, 4, 0xFFF2F6FF, 0xFF7F93D0);
    poly(c, x, y, s, a, Q, 4, 0xFF6FC7FF, 0xFF2B62B8);
}

static void saucer(struct canvas *c, float x, float y, float s, float t) {
    p_begin(c), p_move(x + s * 0.5f, y - s * 0.2f), p_arc(x, y - s * 0.2f, s * 0.5f, s * 0.48f, 0, 6.2831853f),
        p_close(), p_fill_grad(0xFFD8FFF4, 0xFF4FBFA8, 0, y - s * 0.7f, 0, y + s * 0.3f);
    p_begin(c), p_move(x + s, y + s * 0.08f), p_arc(x, y + s * 0.08f, s, s * 0.34f, 0, 6.2831853f), p_close(),
        p_fill_grad(0xFFB7F28C, 0xFF3F7A34, 0, y - s * 0.3f, 0, y + s * 0.4f);
    for (int i = -2; i < 3; i++)
        disc(c, x + i * s * 0.34f, y + s * (0.14f - 0.03f * i * i), s * 0.08f,
            (int)(t * 6 + i + 9) % 3 ? 0xFFFFE08A : 0xFFFF6B6B);
}

static void m_frame(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF05060F);
    struct view v = view_begin(u, r, 960, 600);
    struct canvas *c = u->c;
    M.jet = 0;
    if (G.dt > 0) {
        float turn = (game_down(u, KEY_RIGHT, 32) ? 1 : 0) - (game_down(u, KEY_LEFT, 30) ? 1 : 0);
        M.a += turn * 4.3f * G.dt;
        if (game_down(u, KEY_UP, 17)) {
            M.vx += cosf(M.a) * 380 * G.dt, M.vy += sinf(M.a) * 380 * G.dt, M.jet = 0.6f + 0.4f * sinf(G.t * 50);
            static float puff;
            if ((puff -= G.dt) < 0) puff = 0.09f, blip(W_NOISE, 420, 200, 0.12f, 0.1f);
        }
        float d = powf(0.55f, G.dt), sp = hypotf(M.vx, M.vy);
        M.vx *= d, M.vy *= d;
        if (sp > 460) M.vx *= 460 / sp, M.vy *= 460 / sp;
        if (game_down(u, KEY_SPACE, 0) && M.cool <= 0)
            M.cool = 0.2f, m_fire(M.x + cosf(M.a) * 18, M.y + sinf(M.a) * 18, M.a, 560, false), sfx(SFX_SHOT);
        if ((game_key(u, KEY_DOWN) || game_key(u, 'S')) && M.safe <= 0)
            bits(M.x, M.y, 20, 160, 3, 0.5f, 0xFF8FD0FF), M.x = rndf(60, 900), M.y = rndf(60, 540), M.vx = M.vy = 0,
                                                          bits(M.x, M.y, 20, 160, 3, 0.5f, 0xFF8FD0FF), sfx(SFX_POWER);
    }
    for (int i = 0; i < G.steps && !G.over; i++) m_step();
    round_grad(c, R(0, 0, 960, 600), 0, 0xFF0F1230, 0xFF05060F);
    haze(c, 200, 110, 330, 190, 0x334F6BE8);
    haze(c, 790, 470, 320, 200, 0x2AE85A9A);
    for (int i = 0; i < 80; i++)
        disc(c, mess1(i) * 960, mess1(i + 90) * 600, 0.6f + mess1(i + 180),
            alpha(0xFFFFFFFF, 0.3f + 0.4f * mess1(i + 270)));
    for (int i = 0; i < M.n; i++) rock(c, &M.r[i]);
    for (int i = 0; i < M.ns; i++)
        glow(c, M.s[i].x, M.s[i].y, 11, M.s[i].foe ? 0xFF9BF07C : 0xFF8FD0FF),
            disc(c, M.s[i].x, M.s[i].y, 3, 0xFFFFFFFF);
    if (M.ufo.on) saucer(c, M.ufo.x, M.ufo.y, 26, G.t);
    if (!G.over) {
        if (M.safe <= 0 || fmodf(M.safe, 0.24f) < 0.15f) rocket(c, M.x, M.y, 17, M.a, M.jet);
        if (M.safe > 0) ring(c, M.x, M.y, 28, 1.5f, 0x668FD0FF);
    }
    bits_draw(c, 0);
    hearts(c, 14, 12, M.lives);
    view_end(u, &v);
}

static void m_tile(struct canvas *c, float t) {
    for (int i = 0; i < 30; i++) disc(c, mess1(i) * 160, mess1(i + 90) * 100, 0.5f + 0.5f * mess1(i + 180), 0x88FFFFFF);
    struct rock a = { 34, 30, 0, 0, t * 0.3f, 0, 22, 5, 3 }, b = { 122, 26, 0, 0, -t * 0.5f, 0, 13, 9, 2 },
                d = { 128, 74, 0, 0, t * 0.8f, 0, 9, 2, 1 }, e = { 26, 78, 0, 0, -t * 0.6f, 0, 8, 7, 1 };
    rock(c, &a), rock(c, &b), rock(c, &d), rock(c, &e);
    float x = 80, y = 62, g = -0.6f + 0.3f * sinf(t);
    rocket(c, x, y, 11, g, 0.5f + 0.5f * sinf(t * 30));
    for (int i = 0; i < 3; i++)
        disc(c, x + cosf(g) * (18 + i * 11 + fmodf(t * 50, 11)), y + sinf(g) * (18 + i * 11 + fmodf(t * 50, 11)), 1.4f,
            0xFFBFE4FF);
}

// ---- Paper Plane --------------------------------------------------------------------------------
static struct {
    float y, vy, x, next, tilt;
    int n, passed;
    bool up;
    struct gate {
        float x, y, gap;
        bool done, star, moves;
        int seed;
    } g[8];
} A;

static void a_start(void) {
    memset(&A, 0, sizeof(A));
    A.y = 260, A.next = 700;
}

static void hills_(
    struct canvas *c, float x, float w, float base, float amp, float len, int seed, color top, color low) {
    p_begin(c);
    p_move(0, 700);
    for (int i = 0; i <= 40; i++) {
        float px = w * i / 40, k = (px + x) / len;
        p_line(px, base - amp * (0.5f + 0.32f * sinf(k + seed) + 0.18f * sinf(k * 2.3f + seed * 2)));
    }
    p_line(w, 700), p_close();
    p_fill_grad(top, low, 0, base - amp, 0, base + 120);
}

static void plane_(struct canvas *c, float x, float y, float s, float a) {
    static const float L[][2] = { { 1.2f, 0 }, { -1, -0.62f }, { -0.55f, 0.02f } },
                       D[][2] = { { 1.2f, 0 }, { -0.55f, 0.02f }, { -0.62f, 0.5f }, { -0.3f, 0.16f } },
                       Q[][2] = { { 1.2f, 0 }, { -0.3f, 0.16f }, { -0.85f, 0.34f }, { -0.55f, 0.02f } };
    poly(c, x, y, s, a, L, 3, 0xFFFFFFFF, 0xFFDDE4F2);
    poly(c, x, y, s, a, D, 4, 0xFFB9C4DC, 0xFF8E9BB8);
    poly(c, x, y, s, a, Q, 4, 0xFFE9EEF8, 0xFFC6D0E4);
}

static void gate(struct canvas *c, const struct gate *g, float x) {  // two crayons, one from above and one from below
    static const color C[] = { 0xFFF2617A, 0xFFF79A4B, 0xFFF6C545, 0xFF5CC98A, 0xFF4FA8E8, 0xFF9B7BF0 };
    color k = C[g->seed % LEN(C)];
    for (int i = 0; i < 2; i++) {
        float y0 = i ? g->y + g->gap / 2 : -20, y1 = i ? 640 : g->y - g->gap / 2, tip = i ? y0 : y1, d = i ? 1 : -1;
        p_begin(c);
        p_move(x - 34, tip + d * 58), p_line(x + 34, tip + d * 58), p_line(x + 34, i ? y1 : y0),
            p_line(x - 34, i ? y1 : y0), p_close();
        p_fill_grad(LIGHTER(k, 0.2f), DARKER(k, 0.18f), x - 34, 0, x + 34, 0);
        fill(c, R(x - 12, i ? tip + 58 : y0, 3, i ? y1 - tip - 58 : tip - 58 - y0), 0x44FFFFFF),
            fill(c, R(x + 11, i ? tip + 58 : y0, 3, i ? y1 - tip - 58 : tip - 58 - y0), 0x22000000);
        p_begin(c);
        p_move(x - 34, tip + d * 58), p_quad(x - 17, tip + d * 50, x, tip + d * 58),
            p_quad(x + 17, tip + d * 50, x + 34, tip + d * 58), p_line(x + 9, tip + d * 15),
            p_line(x - 9, tip + d * 15), p_close();
        p_fill_grad(0xFFF7DDB4, 0xFFDDB681, x - 34, 0, x + 34, 0);
        p_begin(c), p_move(x - 9, tip + d * 15), p_line(x + 9, tip + d * 15), p_quad(x + 2, tip, x, tip),
            p_quad(x - 2, tip, x - 9, tip + d * 15), p_close(), p_fill(DARKER(k, 0.1f));
    }
}

static void star5(struct canvas *c, float x, float y, float r, float a, color col) {
    p_begin(c);
    for (int i = 0; i < 10; i++) {
        float q = i & 1 ? r * 0.45f : r, g = a - 1.5708f + i * 0.62832f;
        if (i) p_line(x + cosf(g) * q, y + sinf(g) * q);
        else p_move(x + cosf(g) * q, y + sinf(g) * q);
    }
    p_close();
    p_fill_grad(LIGHTER(col, 0.4f), DARKER(col, 0.12f), 0, y - r, 0, y + r);
}

static void a_frame(struct ui *u, struct rect r) {
    static const color SKY[][2] = { { 0xFF6FC3F2, 0xFFE6F6FF }, { 0xFFF29A6B, 0xFFFFE3B0 }, { 0xFF3A3F86, 0xFFE07AA0 },
        { 0xFF12173A, 0xFF3F4A86 }, { 0xFF5A86D0, 0xFFFFD6C0 } };
    float day = A.passed / 12.0f;
    int i0 = (int)day % 5, i1 = (i0 + 1) % 5;
    float k = clampf((day - floorf(day)) * 3 - 2, 0, 1);
    color top = mix(SKY[i0][0], SKY[i1][0], k), low = mix(SKY[i0][1], SKY[i1][1], k);
    fill(u->c, r, mix(top, 0xFF000000, 0.35f));
    struct view v = view_begin(u, r, 960, 600);
    struct canvas *c = u->c;
    if (G.dt > 0) {
        float speed = 210 + MIN(A.passed, 60) * 2.4f;
        if (VCLICK || game_key(u, ' ') || game_key(u, KEY_UP) || game_key(u, 'W'))
            A.vy = -330, A.up = true, sfx_pitch(SFX_JUMP, 1.1f);
        if (A.up) A.vy += 980 * G.dt, A.y += A.vy * G.dt;
        else A.y = 260 + sinf(G.t * 3) * 10;
        if (A.up) A.x += speed * G.dt;
        A.tilt += (clampf(A.vy / 620, -0.5f, 0.9f) - A.tilt) * MIN(1, G.dt * 9);
        if (A.up && A.x + 960 > A.next && A.n < 8) {
            float gap = MAX(158, 215 - A.passed * 1.3f);
            A.g[A.n++] = (struct gate){ A.next + 80, rndf(80 + gap / 2, 520 - gap / 2), gap, false, rnd(3) == 0,
                A.passed > 14 && rnd(3) == 0, rnd(999) };
            A.next += MAX(240, 330 - A.passed);
        }
        for (int i = 0; i < A.n; i++) {
            struct gate *g = &A.g[i];
            float x = g->x - A.x;
            if (g->moves)
                g->y = clampf(g->y + sinf(G.t * 1.6f + g->seed) * 46 * G.dt, 70 + g->gap / 2, 530 - g->gap / 2);
            if (!g->done && x < 190)
                g->done = true, A.passed++, G.score++, sfx_pitch(SFX_COIN, 0.8f + 0.04f * (A.passed % 10));
            if (g->star && fabsf(x - 200) < 26 && fabsf(g->y - A.y) < 34)
                g->star = false, G.score += 2, bits(200, g->y, 14, 150, 3, 0.6f, 0xFFFFD75A),
                bits_pop(200, g->y - 24, "+2", 0xFFFFFFFF), sfx(SFX_POWER);
            float half = fabsf(x - 200) < 44 ? g->gap / 2 + clampf(fabsf(x - 200) - 14, 0, 26) * 1.4f
                                             : 1000;  // the tips are pointed
            if (fabsf(A.y - g->y) > half - 9 && !G.over) {
                bits(200, A.y, 24, 220, 4, 0.9f, 0xFFFFFFFF);
                sfx(SFX_BAD);
                game_end(false, "Crumpled up", A.passed == 1 ? "One gate." : sfmt("%d gates.", A.passed));
            }
            if (x < -90) A.g[i--] = A.g[--A.n];
        }
        if ((A.y > 580 || A.y < -60) && !G.over)
            sfx(SFX_BAD),
                game_end(false, A.y < 0 ? "Lost in the clouds" : "Down on the meadow",
                    A.passed == 1 ? "One gate." : sfmt("%d gates.", A.passed));
    }
    round_grad(c, R(0, 0, 960, 600), 0, top, low);
    bool night = luma(top) < 0.32f;
    if (night)
        for (int i = 0; i < 50; i++) disc(c, mess1(i) * 960, mess1(i + 60) * 360, 0.7f + mess1(i + 120), 0x99FFFFFF);
    glow(c, 740, 150, 120, night ? 0xFFDDE6FF : 0xFFFFF0B8), disc(c, 740, 150, 42, night ? 0xFFEFF3FF : 0xFFFFF6D8);
    for (int i = 0; i < 6; i++) {
        float x = fmodf(mess1(i + 7) * 1300 - A.x * (0.08f + 0.05f * mess1(i)) - G.t * 6 + 13000, 1300) - 170,
              y = 50 + mess1(i + 30) * 230, s = 26 + 22 * mess1(i + 50);
        color w = alpha(night ? 0xFF8C98C8 : 0xFFFFFFFF, night ? 0.35f : 0.75f);
        round_fill(c, R(x - s * 2, y, s * 4, s), s / 2, w), disc(c, x - s * 0.6f, y, s * 0.72f, w),
            disc(c, x + s * 0.5f, y - s * 0.2f, s * 0.9f, w);
    }
    hills_(c, A.x * 0.16f, 960, 470, 170, 210, 3, mix(low, 0xFF3F6E8A, 0.35f), mix(low, 0xFF3F6E8A, 0.5f));
    hills_(c, A.x * 0.34f, 960, 540, 130, 150, 9, mix(low, 0xFF2F7A56, 0.55f), mix(low, 0xFF1F5A40, 0.7f));
    for (int i = 0; i < A.n; i++) {
        gate(c, &A.g[i], A.g[i].x - A.x);
        if (A.g[i].star) star5(c, A.g[i].x - A.x, A.g[i].y, 15, sinf(G.t * 3) * 0.3f, 0xFFFFC83A);
    }
    hills_(c, A.x, 960, 606, 40, 70, 5, mix(low, 0xFF2B8A4C, 0.75f), mix(low, 0xFF14502E, 0.85f));
    for (int i = 1; i < 5; i++)
        disc(c, 200 - i * 17, A.y + sinf(G.t * 9 + i) * 2 - A.tilt * -i * 11, 2.6f - i * 0.4f,
            alpha(0xFFFFFFFF, 0.5f - i * 0.1f));
    if (!G.over) plane_(c, 200, A.y, 30, A.tilt);
    bits_draw(c, 300);
    if (!A.up && G.dt > 0)
        vtext(c, 480, 420, 18, F_BOLD, "Click or press Space to fly", alpha(0xFFFFFFFF, 0.65f + 0.3f * sinf(G.t * 4)));
    vtext(c, 480, 60, 44, F_BOLD, sfmt("%d", G.score), 0xE6FFFFFF);
    view_end(u, &v);
}

static void a_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox *= 6, c->oy *= 6, c->s /= 6;
    glow(c, 740, 130, 130, 0xFFFFF0B8), disc(c, 740, 130, 46, 0xFFFFF6D8);
    hills_(c, t * 20, 960, 500, 170, 210, 3, 0xFFA6CFE0, 0xFF8FBFD4);
    struct gate g = { .y = 260, .gap = 230, .seed = 1 }, h = { .y = 340, .gap = 230, .seed = 4 };
    gate(c, &g, 620 - fmodf(t * 20, 30)), gate(c, &h, 890 - fmodf(t * 20, 30));
    hills_(c, t * 60, 960, 610, 40, 70, 5, 0xFF63B47C, 0xFF3E8C5A);
    plane_(c, 280, 290 + 26 * sinf(t * 2), 74, 0.16f * cosf(t * 2));
    c->ox = o.ox, c->oy = o.oy, c->s = o.s;
}

// ---- Roof Runner --------------------------------------------------------------------------------
static struct {
    float x, y, vy, v, slide, dead, hurt;
    bool air, second, hold_;
    int n, no, coins;
    float next;
    struct roof {
        float x, w, y;
        int seed;
    } r[8];
    struct thing {
        float x, y;
        int kind;  // 0 crate, 1 chimney, 2 a washing line to slide under, 3 a coin
        bool gone;
    } o[60];
} N;

static void n_roof(void) {
    if (N.n >= 8) return;
    struct roof *last = N.n ? &N.r[N.n - 1] : NULL;
    float gap = last ? rndf(70, 90 + N.v * 0.16f) : 0, x = last ? last->x + last->w + gap : -200,
          y = last ? clampf(last->y + rndf(-70, 60), 330, 480) : 430, w = last ? rndf(420, 900) : 1100;
    N.r[N.n++] = (struct roof){ x, w, y, rnd(9999) };
    float from = x + (last ? 190 : 760);
    while (from < x + w - 150 && N.no < 52) {
        int k = rnd(3);
        N.o[N.no++] = (struct thing){ from, y, k };
        if (rnd(2))
            for (int i = 0; i < 5; i++)
                N.o[N.no++] =
                    (struct thing){ from + (i - 2) * 34, y - (k == 2 ? 22 : 120 - (i - 2) * (i - 2) * 12), 3 };
        from += rndf(250, 380) + N.v * 0.3f;
    }
}

static void n_start(void) {
    memset(&N, 0, sizeof(N));
    N.v = 330, N.y = 430;
    for (int i = 0; i < 4; i++) n_roof();
}

static void runner(
    struct canvas *c, float x, float y, float s, float t, bool air, bool slide, float vy) {  // a fox with a scarf
    const color coat = 0xFFF08A3C, dark = 0xFFB85A1E, white = 0xFFFFF1E2;
    if (slide) {
        x -= s * 0.1f;
        p_begin(c), p_move(x - s * 0.75f, y - s * 0.12f),
            p_quad(x - s * 1.5f, y - s * 0.7f, x - s * 1.55f, y - s * 0.16f),
            p_quad(x - s * 1.2f, y + s * 0.02f, x - s * 0.7f, y), p_close(), p_fill(coat);
        round_grad(c, R(x - s * 0.9f, y - s * 0.46f, s * 1.5f, s * 0.44f), s * 0.2f, coat, dark);
        y -= s * 0.02f;
        disc(c, x + s * 0.75f, y - s * 0.36f, s * 0.3f, coat);
        p_begin(c), p_move(x + s * 0.92f, y - s * 0.5f), p_line(x + s * 1.35f, y - s * 0.26f),
            p_line(x + s * 0.8f, y - s * 0.14f), p_close(), p_fill(white);
        disc(c, x + s * 1.33f, y - s * 0.27f, s * 0.06f, 0xFF2A1A12),
            disc(c, x + s * 0.84f, y - s * 0.44f, s * 0.05f, 0xFF2A1A12);
        return;
    }
    float g = air ? 0.9f : sinf(t), h = air ? -0.5f : cosf(t), bob = air ? 0 : fabsf(sinf(t)) * s * 0.07f,
          lean = air ? clampf(vy / 1400, -0.25f, 0.3f) : 0;
    y -= bob;
    for (int i = 0; i < 2; i++) {  // legs
        float q = i ? g : h, px = x - s * 0.42f, qx = x + s * 0.38f;
        line(c, px, y - s * 0.42f, px + q * s * 0.36f, y + (air ? -s * 0.08f : bob), s * 0.16f, i ? coat : dark);
        line(c, qx, y - s * 0.42f, qx - q * s * 0.36f, y + (air ? -s * 0.12f : bob), s * 0.15f, i ? coat : dark);
    }
    float wag = sinf(t * 0.5f) * s * 0.12f;
    p_begin(c), p_move(x - s * 0.5f, y - s * 0.62f),
        p_cubic(
            x - s * 1.0f, y - s * 0.9f + wag, x - s * 1.5f, y - s * 1.05f + wag, x - s * 1.62f, y - s * 0.55f + wag),
        p_cubic(x - s * 1.3f, y - s * 0.35f + wag, x - s * 0.9f, y - s * 0.4f, x - s * 0.5f, y - s * 0.4f), p_close(),
        p_fill_grad(coat, dark, 0, y - s, 0, y - s * 0.3f);
    disc(c, x - s * 1.5f, y - s * 0.58f + wag, s * 0.14f, white);
    round_grad(c, R(x - s * 0.62f, y - s * 0.78f, s * 1.2f, s * 0.46f), s * 0.22f, coat, dark);
    float hx = x + s * 0.72f, hy = y - s * 0.94f + lean * s;
    for (int i = 0; i < 2; i++)
        p_begin(c), p_move(hx - s * 0.26f + i * s * 0.2f, hy - s * 0.16f),
            p_line(hx - s * 0.2f + i * s * 0.2f, hy - s * 0.56f), p_line(hx + s * 0.06f + i * s * 0.14f, hy - s * 0.2f),
            p_close(), p_fill(i ? coat : dark);
    disc(c, hx, hy, s * 0.31f, coat);
    p_begin(c), p_move(hx + s * 0.12f, hy - s * 0.14f), p_line(hx + s * 0.62f, hy + s * 0.1f),
        p_quad(hx + s * 0.2f, hy + s * 0.34f, hx - s * 0.08f, hy + s * 0.26f), p_close(), p_fill(white);
    disc(c, hx + s * 0.6f, hy + s * 0.08f, s * 0.065f, 0xFF2A1A12),
        disc(c, hx + s * 0.1f, hy - s * 0.06f, s * 0.055f, 0xFF2A1A12);
    float fl = sinf(t * 0.8f) * s * 0.1f;
    p_begin(c), p_move(x + s * 0.44f, y - s * 0.74f),
        p_quad(x - s * 0.1f, y - s * 1.0f + fl, x - s * 0.62f, y - s * 0.98f - fl),
        p_line(x - s * 0.6f, y - s * 0.82f - fl), p_quad(x, y - s * 0.8f + fl, x + s * 0.5f, y - s * 0.6f), p_close(),
        p_fill(0xFFE8455E);
    round_fill(c, R(x + s * 0.36f, y - s * 0.8f, s * 0.3f, s * 0.2f), s * 0.1f, 0xFFC7304A);
}

static void skyline_(
    struct canvas *c, float x, float base, float h, float w, int seed, color col, color lit, bool win_) {
    int first = (int)floorf(x / w);
    for (int i = first; i * w < x + 980; i++) {
        float bh = h * (0.45f + 0.55f * mess1(i * 31 + seed)), bx = i * w - x, by = base - bh,
              bw = w * (0.72f + 0.28f * mess1(i * 17 + seed));
        fill(c, R(bx, by, bw, 620 - by), col);
        if (mess1(i * 7 + seed) > 0.6f) fill(c, R(bx + bw * 0.4f, by - 22, 3, 22), col);
        for (int k = 0; win_ && k < 12; k++) {
            u32 m = mess(i * 97 + k * 13 + seed);
            if (m & 1)
                fill(c, R(bx + 8 + (m >> 3) % 4 * (bw - 16) / 4, by + 14 + k * 19, bw / 9, 8),
                    alpha(lit, 0.3f + (m >> 9 & 7) * 0.08f));
        }
    }
}

static void n_things(struct canvas *c, const struct thing *o, float x, float t) {
    if (o->kind == 0) {
        struct rect q = R(x - 21, o->y - 40, 42, 40);
        round_grad(c, q, 4, 0xFFC98A52, 0xFF7E4E28);
        round_line(c, inset(q, 2), 3, 3, 0xFF5E381B), line(c, q.x + 5, q.y + 5, q.x + 37, q.y + 35, 3, 0xFF5E381B);
    } else if (o->kind == 1) {
        round_grad(c, R(x - 15, o->y - 60, 30, 60), 3, 0xFFB85A4E, 0xFF6E2E2C),
            round_fill(c, R(x - 20, o->y - 68, 40, 12), 3, 0xFF8E423C);
        for (int i = 0; i < 3; i++) {
            float k = fmodf(t * 0.5f + i / 3.0f, 1);
            disc(c, x + 10 * k, o->y - 74 - 44 * k, 5 + 9 * k, alpha(0xFFB9C0E0, 0.3f * (1 - k)));
        }
    } else if (o->kind == 2) {
        fill(c, R(x - 74, o->y - 118, 4, 118), 0xFF2A2F52), fill(c, R(x + 70, o->y - 118, 4, 118), 0xFF2A2F52);
        p_begin(c), p_move(x - 72, o->y - 112), p_quad(x, o->y - 98, x + 72, o->y - 112), p_stroke(2, 0xFFCAD2F0);
        static const color CC[] = { 0xFF6FC7E8, 0xFFF2F2FA, 0xFFF29AB4 };
        for (int i = 0; i < 3; i++) {
            float s = sinf(t * 2.4f + i) * 4;
            p_begin(c), p_move(x - 56 + i * 40, o->y - 106), p_line(x - 24 + i * 40, o->y - 106),
                p_line(x - 24 + i * 40 + s, o->y - 46), p_line(x - 56 + i * 40 + s, o->y - 46), p_close(),
                p_fill_grad(CC[i], DARKER(CC[i], 0.2f), 0, o->y - 106, 0, o->y - 46);
        }
    } else {
        float w = fabsf(cosf(t * 4 + o->x * 0.02f));
        p_begin(c), p_move(x + 9 * w + 1, o->y), p_arc(x, o->y, 9 * w + 1, 10, 0, 6.2831853f), p_close(),
            p_fill_grad(0xFFFFE68A, 0xFFE8A32C, 0, o->y - 10, 0, o->y + 10);
    }
}

static void n_frame(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF0E1030);
    struct view v = view_begin(u, r, 960, 600);
    struct canvas *c = u->c;
    bool jump = G.dt > 0 && (VCLICK || game_key(u, ' ') || game_key(u, KEY_UP) || game_key(u, 'W'));
    bool hold = G.dt > 0 && (u->down || game_down(u, KEY_SPACE, KEY_UP) || game_down(u, 17, 0));
    if (jump) {
        if (!N.air) N.vy = -620, N.air = true, N.second = true, N.slide = 0, sfx(SFX_JUMP);
        else if (N.second)
            N.vy = -540, N.second = false, sfx_pitch(SFX_JUMP, 1.4f), bits(200, N.y, 10, 90, 3, 0.4f, 0x99FFFFFF);
    }
    if (G.dt > 0 && game_down(u, KEY_DOWN, 31)) {
        if (N.air) N.vy += 2600 * G.dt;
        else N.slide = 0.12f;
    }
    for (int s = 0; s < G.steps && !G.over; s++) {
        const float dt = 1 / 120.0f;
        N.v = MIN(330 + N.x * 0.011f, 700);
        N.x += N.v * dt;
        N.slide -= dt;
        float ground = 9999;
        for (int i = 0; i < N.n; i++) {
            float a = N.r[i].x - N.x;
            if (a < 214 && a + N.r[i].w > 186) ground = MIN(ground, N.r[i].y);
        }
        if (N.air || ground > N.y + 1) {
            if (!N.air) N.air = true, N.second = true;
            N.vy += (N.vy < 0 && hold ? 1250 : 2100) * dt;
            float was = N.y;
            N.y += N.vy * dt;
            if (N.vy > 0 && was <= ground + 2 && N.y >= ground) {
                N.y = ground, N.vy = 0, N.air = false;
                sfx_pitch(SFX_DROP, 1.5f), bits(200, N.y, 6, 70, 3, 0.4f, 0x88FFFFFF);
            } else if (was > ground + 14 && ground < 9000) {  // against a wall
                bits(214, N.y - 20, 30, 220, 4, 0.8f, 0xFFF08A3C), sfx(SFX_BAD);
                game_end(false, "Against the wall", sfmt("%d m, %d coins.", (int)(N.x / 40), N.coins));
            }
        }
        if (N.y > 660 && !G.over)
            sfx(SFX_BAD), game_end(false, "Between the houses", sfmt("%d m, %d coins.", (int)(N.x / 40), N.coins));
        for (int i = 0; i < N.no && !G.over; i++) {
            struct thing *o = &N.o[i];
            float x = o->x - N.x;
            if (x < -120) {
                N.o[i--] = N.o[--N.no];
                continue;
            }
            if (o->gone) continue;
            float d = fabsf(x - 206);
            if (o->kind == 3) {
                if (d < 30 && fabsf(o->y - (N.y - 28)) < 40)
                    o->gone = true, N.coins++, G.score += 10, sfx_pitch(SFX_COIN, 1 + 0.03f * (N.coins % 8)),
                    bits(x, o->y, 6, 100, 2.5f, 0.4f, 0xFFFFD75A);
            } else if ((o->kind == 0 && d < 34 && N.y > o->y - 36) || (o->kind == 1 && d < 28 && N.y > o->y - 60) ||
                (o->kind == 2 && d < 62 && N.slide <= 0 && N.y > o->y - 72 && N.y - 52 < o->y - 48)) {
                bits(214, N.y - 24, 30, 240, 4, 0.8f, 0xFFF08A3C), sfx(SFX_BAD);
                game_end(false, o->kind == 2 ? "Caught in the washing" : "That was in the way",
                    sfmt("%d m, %d coins.", (int)(N.x / 40), N.coins));
            }
        }
        if (N.r[0].x + N.r[0].w < N.x - 60) memmove(N.r, N.r + 1, --N.n * sizeof(*N.r));
        if (N.r[N.n - 1].x < N.x + 1400) n_roof();
        int m = (int)(N.x / 40);
        static int was_m;
        if (m != was_m) was_m = m, G.score++;
    }
    round_grad(c, R(0, 0, 960, 360), 0, 0xFF1A1B4B, 0xFF6A4A8E),
        round_grad(c, R(0, 360, 960, 240), 0, 0xFF6A4A8E, 0xFFE58A7A);
    for (int i = 0; i < 60; i++)
        disc(c, mess1(i) * 960, mess1(i + 60) * 300, 0.6f + mess1(i + 120),
            alpha(0xFFFFFFFF, 0.3f + 0.4f * mess1(i + 9)));
    glow(c, 760, 130, 130, 0xFFFFE9C4), disc(c, 760, 130, 50, 0xFFFFF3DC), disc(c, 744, 118, 9, 0x22A08060),
        disc(c, 778, 142, 12, 0x22A08060);
    skyline_(c, N.x * 0.06f, 460, 230, 74, 3, 0xFF4A3F7E, 0, false);
    skyline_(c, N.x * 0.16f, 520, 260, 96, 41, 0xFF332F64, 0xFFFFD98A, true);
    skyline_(c, N.x * 0.34f, 580, 240, 124, 77, 0xFF24234E, 0xFFFFC46B, true);
    for (int i = 0; i < N.n; i++) {
        struct roof *q = &N.r[i];
        float x = q->x - N.x;
        if (x > 970) continue;
        round_grad(c, R(x + 8, q->y, q->w - 16, 620 - q->y), 0, 0xFF2C3164, 0xFF171A3C);
        round_grad(c, R(x, q->y, q->w, 13), 4, 0xFF8290D8, 0xFF4A559A);
        for (int k = 0; k < (int)(q->w / 74); k++)
            for (int j = 0; j < 3; j++) {
                float wx = x + 30 + k * 74, wy = q->y + 40 + j * 58;
                if (wx < -40 || wx > 960) continue;
                bool lit = mess(q->seed + k * 5 + j) & 1;
                round_fill(c, R(wx, wy, 32, 36), 3, lit ? 0xFFFFCB73 : 0xFF11142F);
                if (lit) fill(c, R(wx + 15, wy, 2, 36), 0xFF6E4E20), fill(c, R(wx, wy + 16, 32, 2), 0xFF6E4E20);
            }
    }
    for (int i = 0; i < N.no; i++)
        if (!N.o[i].gone && N.o[i].x - N.x < 1050) n_things(c, &N.o[i], N.o[i].x - N.x, G.t);
    if (!G.over) runner(c, 200, N.y, 32, N.x * 0.045f, N.air, N.slide > 0 && !N.air, N.vy);
    bits_draw(c, 500);
    icon(c, "circle", R(18, 14, 0, 0), 0), disc(c, 28, 26, 9, 0xFFFFD25A),
        text_in(c, R(44, 14, 90, 24), 0, F_BOLD, 16, sfmt("%d", N.coins), 0xFFFFFFFF);
    text_in(c, R(800, 14, 144, 24), A_RIGHT, F_BOLD, 16, sfmt("%d m", (int)(N.x / 40)), 0xFFFFFFFF);
    view_end(u, &v);
}

static void n_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox *= 5, c->oy *= 5, c->s /= 5;
    glow(c, 620, 120, 130, 0xFFFFE9C4), disc(c, 620, 120, 50, 0xFFFFF3DC);
    skyline_(c, t * 20, 440, 260, 96, 41, 0xFF332F64, 0xFFFFD98A, true);
    round_grad(c, R(0, 400, 800, 200), 0, 0xFF2C3164, 0xFF171A3C),
        round_grad(c, R(0, 400, 800, 16), 0, 0xFF8290D8, 0xFF4A559A);
    struct thing a = { 0, 400, 0, false }, b = { 0, 400, 1, false };
    n_things(c, &a, 520, t), n_things(c, &b, 700, t);
    runner(c, 270, 400, 66, t * 9, false, false, 0);
    c->ox = o.ox, c->oy = o.oy, c->s = o.s;
}

#ifdef VX_HOST
static void b_bot(void) {
    int low = -1;
    for (int i = 0; i < 8; i++)
        if (B.ball[i].on && (low < 0 || (B.ball[i].vy > 0 && B.ball[i].y > B.ball[low].y) || B.ball[low].vy < 0))
            low = i;
    if (low >= 0) B.x += clampf(B.ball[low].x + 26 * sinf(G.t * 3) - B.x, -14, 14);
    bot_key(' ', (int)(G.t * 10) % 5 == 0);
}

static void s_bot(void) {
    int k = 0;
    for (int i = 0; i < S.n; i++)
        if (S.e[i].y > S.e[k].y) k = i;
    float to = S.n ? S.e[k].x : 320;
    for (int i = 0; i < S.nh; i++)
        if (fabsf(S.h[i].x - S.x) < 30 && S.y - S.h[i].y < 150 && S.h[i].y < S.y)
            to = S.x + (S.h[i].x > S.x ? -90 : 90);
    if (S.n && S.e[k].mode == 2 && S.e[k].y > 380 && fabsf(S.e[k].x - S.x) < 60)
        to = S.x + (S.e[k].x > S.x ? -120 : 120);
    bot_key(KEY_LEFT, to < S.x - 6), bot_key(KEY_RIGHT, to > S.x + 6), bot_key(KEY_SPACE, true),
        bot_key('B', S.boss && S.bombs && (int)G.t % 9 == 0);
}

static void m_bot(void) {
    float near_ = 1e9f, a = 0;
    for (int i = 0; i < M.n; i++) {
        float t = hypotf(M.r[i].x - M.x, M.r[i].y - M.y) / 560, x = M.r[i].x + M.r[i].vx * t - M.x,
              y = M.r[i].y + M.r[i].vy * t - M.y, d = hypotf(x, y);
        if (d < near_) near_ = d, a = atan2f(y, x);
    }
    float d = remainderf(a - M.a, 6.2831853f);
    bot_key(KEY_LEFT, d < -0.04f), bot_key(KEY_RIGHT, d > 0.04f), bot_key(KEY_SPACE, fabsf(d) < 0.12f);
}

static void a_bot(void) {
    float y = 300;
    for (int i = 0; i < A.n; i++)
        if (A.g[i].x - A.x > 150) {
            y = A.g[i].y;
            break;
        }
    bot_key(' ', A.y > y + 26 && A.vy > -50);
}

static void n_bot(void) {
    bool jump = false, slide = false;
    for (int i = 0; i < N.no; i++) {
        float d = N.o[i].x - N.x - 206, near_ = N.v * 0.24f;
        if (N.o[i].gone || d < -40) continue;
        if (N.o[i].kind < 2 && d < near_ && d > 0) jump = true;
        if (N.o[i].kind == 2 && d < near_ + 40) slide = true;
    }
    for (int i = 0; i < N.n; i++) {
        float e = N.r[i].x + N.r[i].w - N.x - 206;
        if (e > 0 && e < N.v * 0.07f) jump = true;
    }
    bool high = N.air && N.second && N.vy > 250;
    if (high) {  // over the gap a second time, if the next roof would be missed
        high = false;
        for (int i = 0; i < N.n; i++)
            high |= N.r[i].x - N.x > 214 && N.r[i].x - N.x < 214 + N.v * 0.3f && N.y > N.r[i].y - 90;
    }
    static int wait;
    wait--;
    bool go = (jump && !N.air) || high;
    if (go && wait < 0) wait = 8;
    bot_key(' ', go), bot_key(KEY_SPACE, N.air && N.vy < 0), bot_key(KEY_DOWN, slide && !jump);
}
#endif

const struct game GS_ARCADE[] = {
    { "blocks", "Falling Blocks", "Fill whole lines before it is too late", G_ARCADE, 0xFF2A2F6E, 0xFF14163A,
        .keys = "Left, Right\tmove\nUp or X, Z\tturn right, left\nDown\tfaster\nSpace\tdrop\nC\tkeep it for later",
        .res = RES_HIGH, .start = f_start, .frame = f_frame, .tile = f_tile, BOT(f_bot) },
    { "bricks", "Brick Breaker", "Knock down one wall after the other", G_ARCADE, 0xFF232A5C, 0xFF10132C,
        .keys = "Mouse or arrows\tmove\nClick or Space\tstart the ball", .res = RES_HIGH, .start = b_start,
        .frame = b_frame, .tile = b_tile, BOT(b_bot) },
    { "stars", "Star Defender", "Wave after wave, and then the mother ship", G_ARCADE, 0xFF1E1A52, 0xFF08081A,
        .keys = "Mouse or arrows\tfly\nHold Space\tfire\nB or right click\ta bomb", .res = RES_HIGH, .start = s_start,
        .frame = s_frame, .tile = s_tile, BOT(s_bot) },
    { "runner", "Roof Runner", "A fox above the city at dusk", G_ARCADE, 0xFF3A2F6E, 0xFFD07A78,
        .keys = "Space or Up\tjump, twice in the air\nDown\tslide", .res = RES_HIGH, .start = n_start, .frame = n_frame,
        .tile = n_tile, BOT(n_bot) },
    { "plane", "Paper Plane", "Between the crayons, gate after gate", G_ARCADE, 0xFF6FC3F2, 0xFFE6F6FF,
        .keys = "Space or click\ta little higher", .res = RES_HIGH, .start = a_start, .frame = a_frame, .tile = a_tile,
        BOT(a_bot) },
    { "meteors", "Meteors", "Turn, thrust, and shoot the rocks to dust", G_ARCADE, 0xFF161A44, 0xFF070816,
        .keys = "Left, Right\tturn\nUp\tthrust\nSpace\tfire\nDown\tjump to another place", .res = RES_HIGH,
        .start = m_start, .frame = m_frame, .tile = m_tile, BOT(m_bot) },
    { 0 }
};
