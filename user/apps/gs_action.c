// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, action: a firefly in a garden at night, a tower of blocks, a drive along the coast.
#include "gs.h"

// ---- Firefly: collect all lights of the garden ------------------------------------------------------------
enum { MW = 19, MH = 21 };
static const char *const HALF[MH] = { "##########", "#........#", "#o##.###.#", "#.........", "#.##.#.###",
    "#....#...#", "####.###.#", "   #.#    ", "####.# ##=", "    .  #  ", "####.# ###", "   #.#    ", "####.# ###",
    "#........#", "#.##.###.#", "#o.#......", "##.#.#.###", "#....#...#", "#.######.#", "#.........", "##########" };
static const color SPIRIT[] = { 0xFFF0576B, 0xFF5CD0F0, 0xFFF59AE0, 0xFFF5A04A };
static struct {
    char m[MH][MW + 1];
    int left, level, lives, chain, eaten;
    float x, y;  // in places
    int dx, dy, nx, ny;
    float power, wait, die, say, fruit, phase;
    struct {
        float x, y, out;    // out: seconds until it leaves the house
        int dx, dy, state;  // 0 hunts, 1 afraid, 2 only eyes on the way home
        int tx, ty;
    } g[4];
} M;

static char m_at(int x, int y) { return y < 0 || y >= MH ? '#' : M.m[y][(x + MW) % MW]; }
static bool m_open(int x, int y, bool eyes) {
    char c = m_at(x, y);
    return c != '#' && (c != '=' || eyes);
}

static void m_places(void) {
    M.x = 9, M.y = 15, M.dx = M.nx = -1, M.dy = M.ny = 0, M.power = 0, M.wait = 1.8f, M.die = 0;
    for (int i = 0; i < 4; i++)
        M.g[i].x = i ? 8 + i - 1 : 9, M.g[i].y = i ? 9 : 7, M.g[i].out = i * 3.2f, M.g[i].state = 0,
        M.g[i].dx = i & 1 ? 1 : -1, M.g[i].dy = 0;
}

static void m_level(void) {
    M.left = 0;
    for (int y = 0; y < MH; y++)
        for (int x = 0; x < MW; x++) {
            char c = HALF[y][x < 10 ? x : 18 - x];
            M.m[y][x] = c;
            M.left += c == '.' || c == 'o';
        }
    if (M.m[15][9] == '.') M.m[15][9] = ' ', M.left--;
    M.fruit = 0, M.eaten = 0;
    m_places();
}

static void m_start(void) {
    memset(&M, 0, sizeof(M));
    M.level = 1, M.lives = 3;
    m_level();
}

static void m_turn(int i, float px, float py) {  // a spirit at a crossing chooses its way
    int x = lroundf(px), y = lroundf(py), tx, ty, best = -1;
    static const int DX[] = { 0, -1, 0, 1 }, DY[] = { -1, 0, 1, 0 };
    bool rest = fmodf(G.t, 27) < 6;  // now and then they go to their corners
    if (M.g[i].state == 2) tx = 9, ty = 8;
    else if (rest) tx = i & 1 ? 17 : 1, ty = i & 2 ? 19 : 1;
    else if (i == 0) tx = M.x, ty = M.y;
    else if (i == 1) tx = M.x + 4 * M.dx, ty = M.y + 4 * M.dy;
    else if (i == 2) tx = 2 * (M.x + 2 * M.dx) - M.g[0].x, ty = 2 * (M.y + 2 * M.dy) - M.g[0].y;
    else tx = hypotf(M.x - px, M.y - py) > 7 ? M.x : 1, ty = hypotf(M.x - px, M.y - py) > 7 ? M.y : 19;
    float near_ = 1e9f;
    for (int d = 0; d < 4; d++) {
        if (DX[d] == -M.g[i].dx && DY[d] == -M.g[i].dy && (DX[d] || DY[d])) continue;
        if (!m_open(x + DX[d], y + DY[d], M.g[i].state == 2 || (y >= 8 && y <= 9 && x > 7 && x < 11))) continue;
        if (y == 7 && DY[d] == 1 && x == 9 && M.g[i].state != 2) continue;
        float f = M.g[i].state == 1 ? rndf(0, 10) : hypotf(x + DX[d] - tx, y + DY[d] - ty);
        if (f < near_) near_ = f, best = d;
    }
    if (best < 0) M.g[i].dx = -M.g[i].dx, M.g[i].dy = -M.g[i].dy;
    else M.g[i].dx = DX[best], M.g[i].dy = DY[best];
}

static bool m_go(
    float *x, float *y, int dx, int dy, float way, int *cx, int *cy) {  // true: the middle of a place was crossed
    float ox = *x, oy = *y, mx = lroundf(ox), my = lroundf(oy);
    *x += dx * way, *y += dy * way;
    bool cross = (dx > 0 && ox <= mx && *x > mx) || (dx < 0 && ox >= mx && *x < mx) ||
        (dy > 0 && oy <= my && *y > my) || (dy < 0 && oy >= my && *y < my);
    *cx = mx, *cy = my;
    return cross;
}

static void m_step(float dt) {
    float v = (5.6f + MIN(M.level, 8) * 0.25f) * dt;
    if (M.nx == -M.dx && M.ny == -M.dy) M.dx = M.nx, M.dy = M.ny;
    int cx, cy;
    if (!M.dx && !M.dy) M.x = lroundf(M.x), M.y = lroundf(M.y);
    bool mid = m_go(&M.x, &M.y, M.dx, M.dy, v, &cx, &cy);
    if (mid || (!M.dx && !M.dy)) {
        if (!mid) cx = lroundf(M.x), cy = lroundf(M.y);
        float rest = fabsf(M.x - cx) + fabsf(M.y - cy);
        if ((M.nx != M.dx || M.ny != M.dy) && m_open(cx + M.nx, cy + M.ny, false))
            M.dx = M.nx, M.dy = M.ny, M.x = cx + M.dx * rest, M.y = cy + M.dy * rest;
        else if (!m_open(cx + M.dx, cy + M.dy, false)) M.x = cx, M.y = cy, M.dx = M.dy = 0;
    }
    if (M.x < -0.5f) M.x += MW;
    if (M.x > MW - 0.5f) M.x -= MW;
    int px = ((int)lroundf(M.x) + MW) % MW, py = lroundf(M.y);
    char *c = &M.m[py][px];
    if ((*c == '.' || *c == 'o') && hypotf(M.x - px, M.y - py) < 0.4f) {
        bool big = *c == 'o';
        *c = ' ';
        G.score += big ? 50 : 10, M.left--, M.eaten++;
        sfx_pitch(big ? SFX_POWER : SFX_TICK, big ? 1 : 1 + 0.2f * (M.eaten & 1));
        if (big) {
            M.power = MAX(7.5f - M.level * 0.6f, 2.5f), M.chain = 0;
            for (int i = 0; i < 4; i++)
                if (M.g[i].state == 0) M.g[i].state = 1, M.g[i].dx = -M.g[i].dx, M.g[i].dy = -M.g[i].dy;
        }
        if (M.eaten == 60 || M.eaten == 120) M.fruit = 9;
        if (!M.left) {
            G.score += 500 * M.level++, sfx(SFX_LEVEL);
            m_level();
            return;
        }
    }
    if (M.fruit > 0) {
        M.fruit -= dt;
        if (hypotf(M.x - 9, M.y - 11) < 0.6f)
            G.score += 100 * M.level, bits_pop(9 * 30 + 15, 11 * 30, sfmt("+%d", 100 * M.level), 0xFFFFE07A),
                M.fruit = 0, sfx(SFX_COIN);
    }
    if (M.power > 0 && (M.power -= dt) <= 0)
        for (int i = 0; i < 4; i++) M.g[i].state = M.g[i].state == 1 ? 0 : M.g[i].state;
    for (int i = 0; i < 4; i++) {
        typeof(&M.g[0]) g = &M.g[i];
        if (g->out > 0) {
            g->out -= dt, g->y = 9 + 0.18f * sinf(G.t * 5 + i);
            if (g->out <= 0) g->y = 9, g->dx = 8 + i - 1 < 9 ? 1 : -1, g->dy = 0;
            continue;
        }
        if (g->y > 7.05f && g->y < 9.5f && g->state != 2 && g->x > 7.4f && g->x < 10.6f) {  // out of the house
            float a = v * 0.6f;
            if (fabsf(g->x - 9) > 0.05f) g->x += clampf(9 - g->x, -a, a);
            else g->x = 9, g->y = MAX(7, g->y - a);
            if (g->y <= 7.05f) g->y = 7, g->dx = i & 1 ? 1 : -1, g->dy = 0;
            continue;
        }
        float w = v * (g->state == 2 ? 2 : g->state == 1 ? 0.55f : 0.86f + 0.02f * MIN(M.level, 6));
        if (m_go(&g->x, &g->y, g->dx, g->dy, w, &cx, &cy)) {
            float rest = fabsf(g->x - cx) + fabsf(g->y - cy);
            m_turn(i, cx, cy);
            g->x = cx + g->dx * rest, g->y = cy + g->dy * rest;
        }
        if (g->x < -0.5f) g->x += MW;
        if (g->x > MW - 0.5f) g->x -= MW;
        if (g->state == 2 && fabsf(g->x - 9) < 0.7f && fabsf(g->y - 8) < 0.7f)
            g->x = 9, g->y = 9, g->state = 0, g->out = 0.8f;
        if (hypotf(g->x - M.x, g->y - M.y) > 0.72f) continue;
        if (g->state == 1) {
            int p = 200 << MIN(M.chain++, 3);
            G.score += p, g->state = 2, sfx(SFX_BREAK);
            bits_pop(g->x * 30 + 15, g->y * 30, sfmt("+%d", p), 0xFF9AE8FF),
                bits(g->x * 30 + 15, g->y * 30 + 15, 14, 130, 5, 0.6f, 0xFF7A8CFF);
        } else if (g->state == 0) {
            M.die = 1.2f, sfx(SFX_LOSE);
            bits(M.x * 30 + 15, M.y * 30 + 15, 30, 170, 6, 1, 0xFFFFE07A);
            return;
        }
    }
}

static void hedge(struct canvas *c, float q) {
    for (int pass = 0; pass < 3; pass++) {
        color col = pass == 0 ? 0xFF0B2A1E : pass == 1 ? 0xFF1E6B45 : 0xFF2F9160;
        float w = q *
            (pass == 0          ? 0.78f
                    : pass == 1 ? 0.64f
                                : 0.26f),
              up = pass == 2 ? -q * 0.09f
            : pass == 0      ? q * 0.07f
                             : 0;
        for (int y = 0; y < MH; y++)
            for (int x = 0; x < MW; x++) {
                if (HALF[y][x < 10 ? x : 18 - x] != '#') continue;
                float px = (x + 0.5f) * q, py = (y + 0.5f) * q + up;
                disc(c, px, py, w / 2, col);
#define WALL(a, b) ((a) < MW && (b) < MH && HALF[b][(a) < 10 ? (a) : 18 - (a)] == '#')
                if (WALL(x + 1, y)) fill(c, R(px, py - w / 2, q, w), col);
                if (WALL(x, y + 1)) fill(c, R(px - w / 2, py, w, q), col);
                if (pass < 2 && WALL(x + 1, y) && WALL(x, y + 1) && WALL(x + 1, y + 1)) fill(c, R(px, py, q, q), col);
#undef WALL
            }
    }
}

static void firefly(struct canvas *c, float x, float y, float r, int dx, int dy, float t) {
    float f = 0.6f + 0.4f * fabsf(sinf(t * 22));
    haze(c, x, y, r * 2.6f, r * 2.6f, 0xFFFFE27A);
    float bx = -dx, by = -dy;
    if (!dx && !dy) by = 1;
    for (int i = -1; i < 2; i += 2) {
        p_begin(c);
        float wx = x + bx * r * 0.2f + by * i * r * 0.75f, wy = y + by * r * 0.2f - bx * i * r * 0.75f;
        p_move(wx + r * 0.62f, wy),
            p_arc(wx, wy, r * (fabsf(bx) > 0 ? 0.42f : 0.62f * f + 0.15f),
                r * (fabsf(bx) > 0 ? 0.62f * f + 0.15f : 0.42f), 0, 6.2831853f),
            p_close(), p_fill(0xA0D8F4FF);
    }
    disc(c, x + bx * r * 0.42f, y + by * r * 0.42f, r * 0.52f, 0xFFFFE04A),
        disc(c, x + bx * r * 0.42f, y + by * r * 0.42f, r * 0.3f, 0xFFFFFBD0);
    disc(c, x - bx * r * 0.22f, y - by * r * 0.22f, r * 0.46f, 0xFF5A3A2A);
    for (int i = -1; i < 2; i += 2)
        disc(c, x - bx * r * 0.42f + by * i * r * 0.2f, y - by * r * 0.42f - bx * i * r * 0.2f, r * 0.13f, 0xFFFFFFFF);
}

static void spirit(
    struct canvas *c, float x, float y, float r, color col, int state, int dx, int dy, float t, bool ends) {
    if (state == 1) col = ends && fmodf(t, 0.4f) < 0.2f ? 0xFFE8ECFF : 0xFF4456D8;
    if (state != 2) {
        haze(c, x, y, r * 1.7f, r * 1.7f, alpha(col, 0.5f));
        float w = sinf(t * 6) * r * 0.22f,
              lean = -dx * r * 0.45f;  // a small flame that flickers, and leans back when it runs
        p_begin(c), p_move(x - r * 0.96f, y + r * 0.12f),
            p_quad(x - r * 0.9f, y - r * 0.62f, x - r * 0.42f + lean * 0.5f, y - r * 0.92f),
            p_quad(x - r * 0.1f + lean, y - r * 1.2f, x + lean + w, y - r * 1.62f);
        p_quad(x + r * 0.42f + lean, y - r * 1.16f, x + r * 0.5f + lean * 0.4f, y - r * 0.86f),
            p_quad(x + r * 0.96f, y - r * 0.5f, x + r * 0.96f, y + r * 0.12f),
            p_quad(x + r * 0.9f, y + r * 0.98f, x, y + r * 0.98f),
            p_quad(x - r * 0.9f, y + r * 0.98f, x - r * 0.96f, y + r * 0.12f);
        p_close(), p_fill_grad(LIGHTER(col, 0.45f), col, 0, y - r * 1.5f, 0, y + r * 0.6f);
        disc(c, x, y + r * 0.42f, r * 0.42f, alpha(LIGHTER(col, 0.7f), 0.55f));
    }
    for (int i = -1; i < 2; i += 2) {
        if (state == 1) {
            disc(c, x + i * r * 0.35f, y - r * 0.15f, r * 0.13f, 0xFFFFE6C0);
            continue;
        }
        disc(c, x + i * r * 0.38f + dx * r * 0.08f, y - r * 0.15f + dy * r * 0.08f, r * 0.29f, 0xFFFFFFFF);
        disc(c, x + i * r * 0.38f + dx * r * 0.2f, y - r * 0.15f + dy * r * 0.2f, r * 0.15f, 0xFF20264A);
    }
    if (state == 1) line(c, x - r * 0.4f, y + r * 0.35f, x + r * 0.4f, y + r * 0.35f, r * 0.12f, 0xFFFFE6C0);
}

static void m_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF0C1B2A, 0xFF060E17);
    struct view v = view_begin(u, r, 700, 650);
    struct canvas *c = u->c;
    c->ox += 65, c->oy += 10;
    if (G.dt > 0) {
        static const int KEY[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN }, K2[] = { 'A', 'D', 'W', 'S' };
        for (int d = 0; d < 4; d++)
            if (game_down(u, KEY[d], K2[d])) M.nx = (d == 1) - (d == 0), M.ny = (d == 3) - (d == 2);
        if (M.wait > 0) M.wait -= G.dt;
        else if (M.die > 0) {
            if ((M.die -= G.dt) <= 0) {
                if (--M.lives < 1) game_end(false, "The light went out", sfmt("Garden %d.", M.level));
                else m_places();
            }
        } else
            for (int i = 0; i < MAX(G.steps, 1) && M.die <= 0 && M.wait <= 0; i++)
                m_step(MIN(G.dt / MAX(G.steps, 1), 0.012f));
    }
    round_grad(c, R(-6, -6, 582, 642), 16, 0xFF12283A, 0xFF0B1826);
    hedge(c, 30);
    round_fill(c, R(9 * 30, 8 * 30 + 12, 30, 6), 3, 0xFFB08AF0);
    for (int y = 0; y < MH; y++)
        for (int x = 0; x < MW; x++) {
            float px = x * 30 + 15, py = y * 30 + 15;
            if (M.m[y][x] == '.') disc(c, px, py, 5.5f, 0x30FFE88A), disc(c, px, py, 2.6f, 0xFFFFF0B0);
            if (M.m[y][x] == 'o') {
                float k = 1 + 0.12f * sinf(G.t * 5);
                for (int i = 0; i < 6; i++)
                    disc(c, px + cosf(i * 1.047f + G.t * 0.6f) * 6 * k, py + sinf(i * 1.047f + G.t * 0.6f) * 6 * k,
                        4.4f * k, 0xFFF58AD0);
                disc(c, px, py, 4.4f, 0xFFFFE27A);
            }
        }
    if (M.fruit > 0) {  // a moon flower
        for (int i = 0; i < 5; i++)
            disc(c, 285 + cosf(i * 1.2566f + 0.3f) * 7, 345 + sinf(i * 1.2566f + 0.3f) * 7, 6, 0xFFDDE8FF);
        disc(c, 285, 345, 5, 0xFF9AB4FF);
    }
    struct box old = clip_to(c, R(0, 0, 570, 630));
    for (int i = 0; i < 4 && M.die <= 0; i++)
        spirit(c, M.g[i].x * 30 + 15, M.g[i].y * 30 + 15, 12.5f, SPIRIT[i], M.g[i].state, M.g[i].dx, M.g[i].dy, G.t + i,
            M.power < 2);
    if (M.die <= 0) firefly(c, M.x * 30 + 15, M.y * 30 + 15, 12, M.dx, M.dy, M.dx || M.dy ? G.t : 0);
    c->clip = old;
    bits_draw(c, 60);
    if (M.wait > 0 && G.dt > 0) vtext(c, 285, 11 * 30 + 15, 21, F_BOLD, sfmt("Garden %d", M.level), 0xFFFFE27A);
    for (int i = 0; i < M.lives - 1; i++) firefly(c, 598, 30 + i * 46, 9, 0, -1, 0);
    view_end(u, &v);
}

static void m_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox -= 26, c->oy -= 38;
    hedge(c, 11);
    float x = 4 + fmodf(t * 3, 5);
    for (int i = 1; i < 9; i++)
        for (int k = 0; k < 2; k++) disc(c, (k ? 18 - i : i) * 11 + 5.5f, 13 * 11 + 5.5f, 1.1f, 0xFFFFF0B0);
    for (int i = 5; i < 14; i++) disc(c, i * 11 + 5.5f, 3 * 11 + 5.5f, 1.1f, 0xFFFFF0B0);
    firefly(c, 9 * 11 + 5.5f + (x - 6) * 11, 7 * 11 + 5.5f, 5, 1, 0, t);
    spirit(c, 6 * 11 + (x - 6) * 11, 7 * 11 + 5.5f, 4.8f, SPIRIT[0], 0, 1, 0, t, false),
        spirit(c, 13 * 11 + 5.5f, 5 * 11 + 5.5f, 4.8f, SPIRIT[1], 0, 0, 1, t, false);
    *c = o;
}

// ---- Sky Tower --------------------------------------------------------------------------------------------
static struct {
    struct {
        float x, z, w, d;  // the middle and the size
    } b[400];
    int n, exact, axis;
    float pos, dir, cam, fall_x, fall_z, fall_w, fall_d, fall_y, fall_v, flash;
} H;

static void h_start(void) {
    memset(&H, 0, sizeof(H));
    H.b[0].w = H.b[0].d = 200;
    H.n = 1, H.pos = -260, H.dir = 1;
}

static void h_point(float x, float y, float z, float *sx, float *sy) {
    *sx = 400 + (x - z) * 0.866f, *sy = 470 + (x + z) * 0.5f - y;
}

static void h_block(struct canvas *c, float x, float y, float z, float w, float d, float h, float hue, float a) {
    float p[8][2];
    for (int i = 0; i < 4; i++) {
        float ex = x + (i == 1 || i == 2 ? w : -w) / 2, ez = z + (i > 1 ? d : -d) / 2;
        h_point(ex, y + h, ez, &p[i][0], &p[i][1]), h_point(ex, y, ez, &p[i + 4][0], &p[i + 4][1]);
    }
    color col = hsv(fmodf(hue, 1), 0.5f, 0.96f);
#define FACE(i, j, k, l, A, B)                                                                \
    p_begin(c), p_move(p[i][0], p[i][1]), p_line(p[j][0], p[j][1]), p_line(p[k][0], p[k][1]), \
        p_line(p[l][0], p[l][1]), p_close(), p_fill_grad(alpha(A, a), alpha(B, a), 0, p[i][1], 0, p[k][1])
    FACE(3, 2, 6, 7, DARKER(col, 0.18f), DARKER(col, 0.26f));
    FACE(1, 2, 6, 5, DARKER(col, 0.36f), DARKER(col, 0.44f));
    FACE(0, 1, 2, 3, LIGHTER(col, 0.22f), col);
#undef FACE
}

static void h_frame(struct ui *u, struct rect r) {
    float high = H.n * 26;
    color a = hsv(fmodf(0.6f + high * 0.00012f, 1), 0.55f, 0.62f),
          b = hsv(fmodf(0.06f + high * 0.00012f, 1), 0.38f, 0.98f);
    round_grad(u->c, r, 0, a, b);
    H.cam += (MAX(0, H.n * 26 - 130) - H.cam) * MIN(1, G.dt * 4);
    struct box all = clip_to(u->c, r);
    for (int i = 0; i < 26; i++) {  // clouds and stars go by while the tower grows
        float x = r.x + i * 211 % 997 / 997.0f * r.w, y = r.y - 60 + fmodf(i * 173.3f + H.cam * 0.35f, r.h + 120),
              s = 14 + i % 4 * 5;
        if (H.cam < 2600) {
            color w = alpha(0xFFFFFFFF, 0.13f * clampf(2 - H.cam / 1300, 0, 1));
            round_fill(u->c, R(x - s * 2.4f, y, s * 4.8f, s), s / 2, w),
                round_fill(u->c, R(x - s * 1.3f, y - s * 0.62f, s * 2.4f, s * 1.2f), s * 0.6f, w);
        }
        if (H.cam > 900) disc(u->c, x, y, 1.6f, alpha(0xFFFFFFFF, clampf(H.cam / 1300 - 0.7f, 0, 0.9f)));
    }
    u->c->clip = all;
    struct view v = view_begin(u, r, 800, 640);
    struct canvas *c = u->c;
    struct canvas o = *c;
    c->oy += H.cam;
    typeof(&H.b[0]) top = &H.b[H.n - 1];
    float speed = 190 + MIN(H.n, 60) * 4.5f;
    if (G.dt > 0) {
        H.pos += H.dir * speed * G.dt;
        if (H.pos > 260) H.dir = -1;
        if (H.pos < -260) H.dir = 1;
        H.flash = MAX(0, H.flash - G.dt * 2);
        H.fall_v += 900 * G.dt, H.fall_y -= H.fall_v * G.dt;
        if (VCLICK || game_key(u, ' ') || game_key(u, KEY_DOWN)) {
            float at = H.axis ? top->z : top->x, size = H.axis ? top->d : top->w, off = H.pos;
            if (fabsf(off) < 5) off = 0;
            if (fabsf(off) >= size) {
                H.fall_x = H.axis ? top->x : at + off, H.fall_z = H.axis ? at + off : top->z, H.fall_w = top->w,
                H.fall_d = top->d, H.fall_y = H.n * 26, H.fall_v = 0;
                game_end(true, "It fell beside", sfmt("%d floors.", G.score));
            } else {
                float ns = size - fabsf(off), nm = at + off / 2;
                typeof(&H.b[0]) q = &H.b[MIN(H.n, 399)];
                *q = *top;
                if (H.axis) q->z = nm, q->d = ns;
                else q->x = nm, q->w = ns;
                if (off) {
                    float cut = at + off + (off > 0 ? 1 : -1) * (size - fabsf(off)) / 2;
                    H.fall_x = H.axis ? top->x : cut, H.fall_z = H.axis ? cut : top->z,
                    H.fall_w = H.axis ? top->w : fabsf(off), H.fall_d = H.axis ? fabsf(off) : top->d,
                    H.fall_y = H.n * 26, H.fall_v = 0;
                    H.exact = 0, sfx_pitch(SFX_DROP, 1 + (H.n % 12) * 0.03f);
                } else {
                    H.exact++, H.flash = 1;
                    sfx_pitch(SFX_COIN, 1 + MIN(H.exact, 12) * 0.08f);
                    if (H.exact > 2) q->w = MIN(q->w + 12, 200), q->d = MIN(q->d + 12, 200);
                    float sx, sy;
                    h_point(q->x, H.n * 26, q->z, &sx, &sy);
                    bits_pop(sx, sy - 40, H.exact > 1 ? sfmt("Exact x%d", H.exact) : "Exact!", 0xFFFFFFFF);
                }
                H.n = MIN(H.n + 1, 399), G.score++;
                H.axis = !H.axis, H.pos = rnd(2) ? 260 : -260, H.dir = H.pos > 0 ? -1 : 1;
            }
        }
        top = &H.b[H.n - 1];
    }
    h_block(c, 0, -420, 0, 200, 200, 420, 0.62f, 1);
    bool fell = H.fall_w > 0 && H.fall_y > H.cam - 300,
         behind = fell && (H.fall_x < top->x - 1 || H.fall_z < top->z - 1);
    if (fell && behind)
        h_block(c, H.fall_x, H.fall_y, H.fall_z, H.fall_w, H.fall_d, 26, 0.55f + H.n * 0.018f,
            clampf(1 - H.fall_v / 700, 0, 1));
    for (int i = MAX(0, H.n - 40); i < H.n; i++)
        h_block(c, H.b[i].x, i * 26, H.b[i].z, H.b[i].w, H.b[i].d, 26, 0.55f + i * 0.018f, 1);
    if (H.flash > 0) {
        float p[4][2];
        for (int i = 0; i < 4; i++)
            h_point(top->x + (i == 1 || i == 2 ? 1 : -1) * (top->w / 2 + 12 * (1 - H.flash)), H.n * 26 - 26,
                top->z + (i > 1 ? 1 : -1) * (top->d / 2 + 12 * (1 - H.flash)), &p[i][0], &p[i][1]);
        p_begin(c), p_move(p[0][0], p[0][1]), p_line(p[1][0], p[1][1]), p_line(p[2][0], p[2][1]),
            p_line(p[3][0], p[3][1]), p_close(), p_stroke(4, alpha(0xFFFFFFFF, H.flash));
    }
    if (fell && !behind)
        h_block(c, H.fall_x, H.fall_y, H.fall_z, H.fall_w, H.fall_d, 26, 0.55f + H.n * 0.018f,
            clampf(1 - H.fall_v / 700, 0, 1));
    if (!G.over)
        h_block(c, H.axis ? top->x : top->x + H.pos, H.n * 26, H.axis ? top->z + H.pos : top->z, top->w, top->d, 26,
            0.55f + H.n * 0.018f, 1);
    bits_draw(c, 0);
    *c = o;
    vtext(c, 400, 60, 58, F_BOLD, sfmt("%d", G.score), 0xE0FFFFFF);
    view_end(u, &v);
}

static void h_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox = (c->ox - 40) / 0.3f, c->oy = (c->oy - 42) / 0.3f, c->s *= 0.3f;
    h_block(c, 0, -200, 0, 200, 200, 200, 0.62f, 1);
    for (int i = 0; i < 5; i++)
        h_block(c, (i > 2) * 14, i * 26, (i > 1) * 10, 200 - (i > 2) * 28, 200 - (i > 1) * 20, 26, 0.6f + i * 0.04f, 1);
    float a = fmodf(t * 0.8f, 2), k = a < 1 ? a : 2 - a;
    h_block(c, 14 + 200 * (k - 0.3f), 130, 10, 172, 180, 26, 0.8f, 1);
    c->ox = o.ox, c->oy = o.oy, c->s = o.s;
}

// ---- Coast Drive --------------------------------------------------------------------------------------------
enum { SEG = 200, NSEG = 1600, SEE = 130, LANES = 3 };
static struct {
    float curve[NSEG], hill[NSEG];
    float z, x, v, sky, crash, left, sway, boost;
    int stage, passed, gear;
    struct {
        float z, x, v;
        int kind;
        bool done;
    } car[26];
} E;

static float e_hill(float z) {
    int i = (int)(z / SEG);
    float k = z / SEG - i;
    return lerpf(E.hill[i % NSEG], E.hill[(i + 1) % NSEG], k);
}

static void e_start(void) {
    memset(&E, 0, sizeof(E));
    float h = 0;
    for (int i = 0; i < NSEG;) {  // straight parts, curves and hills
        int n = 40 + rnd(60);
        float cu = i < 60 ? 0 : (rnd(3) ? (rnd(2) ? 1 : -1) * rndf(1.2f, 5) : 0),
              up = i < 40 || i > NSEG - 160 ? 0 : rndf(-900, 900) * (rnd(3) > 0);
        if (i > NSEG - 160) up = -h;  // the end joins the beginning
        n = MIN(n, NSEG - i);
        for (int k = 0; k < n; k++) {
            float t = (k + 1.0f) / n;
            E.curve[i + k] = cu * sinf(t * 3.1416f);
            E.hill[i + k] = h + up * smooth(t);
        }
        h += up, i += n;
    }
    for (int k = 0; k < 30; k++) E.hill[NSEG - 30 + k] = lerpf(E.hill[NSEG - 30 + k], E.hill[0], (k + 1) / 30.0f);
    for (int i = 0; i < LEN(E.car); i++)
        E.car[i].z = 5000 + i * NSEG * SEG / LEN(E.car), E.car[i].x = (rnd(LANES) - 1) * 0.66f,
        E.car[i].v = rndf(2200, 4200), E.car[i].kind = rnd(5);
    E.left = 45, E.stage = 1;
}

static void auto_(struct canvas *c, float x, float y, float w, int kind, float turn_,
    bool lights) {  // seen from behind; w: its width
    static const color COL[] = { 0xFFE5394A, 0xFF3B7DEB, 0xFFF2B32C, 0xFF2FA85A, 0xFFB45AF0, 0xFFF4F6FA };
    color k = COL[kind % 6];
    float h = w * 0.62f, s = turn_ * w * 0.06f;
    p_begin(c), p_move(x + w * 0.56f, y), p_arc(x, y, w * 0.56f, w * 0.07f, 0, 6.2831853f), p_close(),
        p_fill(0x60000000);
    round_fill(c, R(x - w * 0.47f, y - h * 0.3f, w * 0.17f, h * 0.32f), w * 0.03f, 0xFF15161C),
        round_fill(c, R(x + w * 0.3f, y - h * 0.3f, w * 0.17f, h * 0.32f), w * 0.03f, 0xFF15161C);
    p_begin(c), p_move(x - w * 0.36f + s, y - h * 0.6f),
        p_quad(x - w * 0.29f + s * 1.6f, y - h * 1.02f, x - w * 0.2f + s * 1.6f, y - h * 1.02f),
        p_line(x + w * 0.2f + s * 1.6f, y - h * 1.02f),
        p_quad(x + w * 0.29f + s * 1.6f, y - h * 1.02f, x + w * 0.36f + s, y - h * 0.6f), p_close(),
        p_fill_grad(LIGHTER(k, 0.15f), DARKER(k, 0.15f), 0, y - h, 0, y - h * 0.6f);
    p_begin(c), p_move(x - w * 0.29f + s, y - h * 0.62f), p_line(x - w * 0.21f + s * 1.5f, y - h * 0.94f),
        p_line(x + w * 0.21f + s * 1.5f, y - h * 0.94f), p_line(x + w * 0.29f + s, y - h * 0.62f), p_close(),
        p_fill_grad(0xFF9FC4E8, 0xFF3A4A66, 0, y - h, 0, y - h * 0.6f);
    round_grad(c, R(x - w / 2, y - h * 0.64f, w, h * 0.46f), w * 0.07f, LIGHTER(k, 0.1f), DARKER(k, 0.25f));
    fill(c, R(x - w * 0.46f, y - h * 0.4f, w * 0.92f, h * 0.03f), 0x40000000);
    round_fill(c, R(x - w * 0.13f, y - h * 0.38f, w * 0.26f, h * 0.13f), w * 0.01f, 0xFFF2F4F8);
    for (int i = -1; i < 2; i += 2) {
        float lx = x + i * w * 0.36f;
        if (lights) haze(c, lx, y - h * 0.5f, w * 0.2f, w * 0.14f, 0xFFFF3A2A);
        round_fill(
            c, R(lx - w * 0.1f, y - h * 0.56f, w * 0.2f, h * 0.12f), w * 0.02f, lights ? 0xFFFF6A5A : 0xFFC8202E);
    }
    round_fill(c, R(x - w * 0.5f, y - h * 0.24f, w, h * 0.1f), w * 0.03f, 0xFF2A2C36);
}

static void palm(struct canvas *c, float x, float y, float h, int kind) {
    if (kind == 2) {  // a post with an arrow
        fill(c, R(x - h * 0.02f, y - h * 0.4f, h * 0.04f, h * 0.4f), 0xFF9AA0B0),
            round_fill(c, R(x - h * 0.2f, y - h * 0.52f, h * 0.4f, h * 0.18f), h * 0.02f, 0xFFF2F4F8),
            round_fill(c, R(x - h * 0.18f, y - h * 0.5f, h * 0.36f, h * 0.14f), h * 0.01f, 0xFFE5394A);
        return;
    }
    if (kind == 1) {  // a bush
        for (int i = 0; i < 4; i++)
            disc(c, x + (i - 1.5f) * h * 0.13f, y - h * (i == 0 || i == 3 ? 0.08f : 0.14f), h * 0.13f,
                i & 1 ? 0xFF2E7A4E : 0xFF256A44);
        return;
    }
    p_begin(c), p_move(x - h * 0.03f, y), p_quad(x + h * 0.02f, y - h * 0.5f, x + h * 0.09f, y - h * 0.86f),
        p_line(x + h * 0.12f, y - h * 0.85f), p_quad(x + h * 0.07f, y - h * 0.45f, x + h * 0.03f, y), p_close(),
        p_fill(0xFF6A4A38);
    for (int i = 0; i < 7; i++) {
        float a = -3.5f + i * 0.62f, tx = x + h * 0.1f + cosf(a) * h * 0.36f,
              ty = y - h * 0.86f + sinf(a) * h * 0.18f + h * 0.12f;
        p_begin(c), p_move(x + h * 0.1f, y - h * 0.88f),
            p_quad((x + h * 0.1f + tx) / 2, y - h * 1.02f + (ty - y + h) * 0.2f, tx, ty),
            p_quad((x + h * 0.1f + tx) / 2, y - h * 0.9f + (ty - y + h) * 0.2f, x + h * 0.1f, y - h * 0.84f), p_close(),
            p_fill(i & 1 ? 0xFF2F8A56 : 0xFF236B45);
    }
}

static void quad(struct canvas *c, float x1, float w1, float y1, float x2, float w2, float y2, color col) {
    p_begin(c), p_move(x1 - w1, y1), p_line(x2 - w2, y2), p_line(x2 + w2, y2), p_line(x1 + w1, y1), p_close(),
        p_fill(col);
}

static void e_draw(struct canvas *c, bool still) {
    static const color SKY[][3] = { { 0xFF3A2A6E, 0xFFF0785A, 0xFFFFD08A }, { 0xFF101338, 0xFF4A3A86, 0xFFC86A9A },
        { 0xFF2A7AC8, 0xFF8FCBF2, 0xFFE8F6FF } };
    const color *sk = SKY[(E.stage - 1) % 3];
    round_grad(c, R(0, 0, 960, 210), 0, sk[0], sk[1]), round_grad(c, R(0, 210, 960, 130), 0, sk[1], sk[2]);
    haze(c, 640 - E.sky * 0.4f, 262, 120, 120, 0xFFFFE8B0), disc(c, 640 - E.sky * 0.4f, 262, 46, 0xFFFFF0C8);
    for (int k = 0; k < 2; k++) {  // hills far away
        p_begin(c), p_move(0, 340);
        for (int x = 0; x <= 960; x += 40)
            p_line(x,
                300 + k * 14 -
                    (28 - k * 8) *
                        (sinf((x + E.sky * (0.5f + k * 0.5f)) * 0.0075f + k * 2) +
                            0.6f * sinf((x + E.sky * (0.5f + k * 0.5f)) * 0.019f)));
        p_line(960, 340), p_close(), p_fill(mix(sk[1], 0xFF2A2F5E, 0.35f + k * 0.25f));
    }
    round_grad(c, R(0, 330, 960, 310), 0, 0xFF3A8FB0, 0xFF1F5F84);
    // the road, projected piece by piece; hills hide what lies behind them
    static struct {
        float x, y, w, s, top;
    } p[SEE + 1];
    int base = (int)(E.z / SEG);
    float cam = e_hill(E.z + 900) + 1050, off = E.z - base * SEG, dx = -E.curve[base % NSEG] * off / SEG, x = 0,
          low = 640;
    for (int i = 0; i <= SEE; i++) {
        float z = i * SEG - off + 1;
        float s = 0.86f / MAX(z, 180);
        p[i].s = s, p[i].x = 480 + (x - E.x * 2000) * s * 480,
        p[i].y = 330 + (cam - E.hill[(base + i) % NSEG]) * s * 320, p[i].w = 2000 * s * 480;
        x += dx, dx += E.curve[(base + i) % NSEG];
    }
    for (int i = 1; i <= SEE; i++) {
        p[i].top = low;
        float y1 = p[i - 1].y, y2 = p[i].y;
        if (y2 >= y1 || y2 >= low) continue;
        bool odd = (base + i) / 4 & 1;
        float f = clampf(i / (float)SEE * 1.6f - 0.6f, 0, 0.8f);
        color fog = sk[2];
        struct box old = clip_to(c, R(0, y2, 960, MIN(y1, low) - y2));
        float xa = p[i - 1].x + (p[i - 1].x - p[i].x) / (y1 - y2), wa = p[i - 1].w + (p[i - 1].w - p[i].w) / (y1 - y2),
              xb = p[i].x - (p[i - 1].x - p[i].x) / (y1 - y2), wb = p[i].w - (p[i - 1].w - p[i].w) / (y1 - y2);
        fill(c, R(p[i].x, y2 - 1, 2000, y1 - y2 + 2), mix(odd ? 0xFF4C9A5C : 0xFF459054, fog, f));
        quad(c, xa, wa * 1.6f, y1 + 1, xb, wb * 1.6f, y2 - 1, mix(odd ? 0xFFE8D6A8 : 0xFFDECB98, fog, f));
        quad(c, xa, wa * 1.12f, y1 + 1, xb, wb * 1.12f, y2 - 1, mix(odd ? 0xFFE5394A : 0xFFF4F6FA, fog, f));
        quad(c, xa, wa, y1 + 1, xb, wb, y2 - 1, mix(odd ? 0xFF565B6E : 0xFF505567, fog, f));
        if (odd && i < 90)
            for (int k = -1; k < 2; k += 2)
                quad(c, xa + k * wa / 3, wa * 0.018f, y1 + 1, xb + k * wb / 3, wb * 0.018f, y2 - 1,
                    mix(0xFFF4F6FA, fog, f));
        if ((base + i) % NSEG == 0) quad(c, xa, wa, y1 + 1, xb, wb, y2 - 1, 0xFFFFFFFF);
        c->clip = old;
        low = MIN(low, y2);
    }
    for (int i = SEE; i > 1; i--) {  // from far to near: trees and cars
        int seg = (base + i) % NSEG;
        struct box old = clip_to(c, R(0, 0, 960, p[i].top + 1));
        if (seg % 5 == 0 && i < 110) {
            int h = seg * 7919 % 97;
            bool bend = fabsf(E.curve[seg]) > 2.6f && seg % 10 == 0;
            float side = bend ? (E.curve[seg] > 0 ? -1.35f : 1.35f)
                : h & 1       ? 1.5f + h % 7 * 0.3f
                              : -1.5f - h % 5 * 0.12f;
            palm(c, p[i].x + side * p[i].w, p[i].y,
                p[i].s * 480 *
                    (bend ? 2400
                            : h % 3 ? 3900
                                    : 2600),
                bend        ? 2
                    : h % 3 ? 0
                            : 1);
        }
        for (int k = 0; k < LEN(E.car) && !still; k++) {
            float d = fmodf(E.car[k].z - E.z + 2.0f * NSEG * SEG, NSEG * SEG);
            if ((int)((d + off) / SEG) != i) continue;
            float q = (d + off) / SEG - i, w = lerpf(p[i].w, p[MIN(i + 1, SEE)].w, q);
            auto_(c, lerpf(p[i].x, p[MIN(i + 1, SEE)].x, q) + E.car[k].x * w, lerpf(p[i].y, p[MIN(i + 1, SEE)].y, q),
                w * 0.42f, E.car[k].kind, 0, false);
        }
        c->clip = old;
    }
}

static void e_frame(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF101338);
    struct view v = view_begin(u, r, 960, 640);
    struct canvas *c = u->c;
    float dt = G.dt, top = 11000 + E.stage * 300;
    bool gas = game_down(u, KEY_UP, 'W') || (u->down && VY > 0 && dt > 0),
         brake = game_down(u, KEY_DOWN, 'S') || game_down(u, KEY_SPACE, 0), l = game_down(u, KEY_LEFT, 'A'),
         rr = game_down(u, KEY_RIGHT, 'D');
    if (u->down && VY > 0 && dt > 0) l |= VX < 380, rr |= VX > 580;
    if (dt > 0) {
        float cu = E.curve[(int)(E.z / SEG) % NSEG], k = E.v / 11000;
        if (E.crash > 0) E.crash -= dt, E.v *= 1 - MIN(1, dt * 3);
        else E.v += (brake ? -11000 : gas ? 4200 * (1 - E.v / (top * 1.15f)) : -1800) * dt;
        E.v = clampf(E.v, 0, top);
        E.x += ((rr - l) * 1.7f * MIN(k * 2.2f, 1) - cu * k * k * 0.21f) * dt;
        if (fabsf(E.x) > 1.08f && E.v > 2600) E.v -= 9000 * dt, E.sway = 3;
        E.x = clampf(E.x, -1.9f, 1.9f);
        E.sway = MAX(0, E.sway - dt * 12);
        E.sky += cu * k * 60 * dt;
        float was = E.z;
        E.z += E.v * dt;
        if (E.z >= (float)NSEG * SEG) {
            E.z -= (float)NSEG * SEG, E.stage++;
            E.left += 34, G.score += 1000 * E.stage;
            bits_pop(480, 220, sfmt("Stage %d  +34 s", E.stage), 0xFFFFE07A), sfx(SFX_LEVEL);
        } else if ((int)(was / (NSEG * SEG / 4)) != (int)(E.z / (NSEG * SEG / 4)))
            E.left += 20, bits_pop(480, 240, "+20 seconds", 0xFFFFE07A), sfx(SFX_COIN);
        G.score += (int)(E.z / 1000) - (int)(was / 1000) > 0 ? (int)(E.z / 1000) - (int)(was / 1000) : 0;
        for (int i = 0; i < LEN(E.car); i++) {
            float d0 = fmodf(E.car[i].z - was + 2.0f * NSEG * SEG, NSEG * SEG);
            E.car[i].z = fmodf(E.car[i].z + E.car[i].v * dt, NSEG * SEG);
            float d = fmodf(E.car[i].z - E.z + 2.0f * NSEG * SEG, NSEG * SEG);
            if (d < 1100 && d > 500 && fabsf(E.car[i].x - E.x) < 0.44f && E.v > E.car[i].v && E.crash <= 0) {
                E.crash = 0.9f, E.v = E.car[i].v * 0.4f, E.left -= 2, sfx(SFX_BOOM);
                bits(480, 520, 26, 260, 7, 0.8f, 0xFFFFB04A), bits_pop(480, 420, "-2 s", 0xFFFF7A6A);
            } else if (d0 < 900 && d > NSEG * SEG / 2.0f) {
                E.passed++, G.score += 25;
                bits_pop(480 + (E.car[i].x - E.x) * 320, 470, "+25", 0xFFFFFFFF), sfx_pitch(SFX_CLICK, 1.4f);
                E.car[i].x = (rnd(LANES) - 1) * 0.66f, E.car[i].kind = rnd(5);
            }
        }
        if ((E.left -= dt) <= 0)
            E.left = 0, game_end(true, "The time is over", sfmt("Stage %d, %d cars passed.", E.stage, E.passed));
        static float hum;
        if ((hum -= dt) < 0) hum = 0.09f, blip(W_TRI, 46 + 120 * k, 44 + 122 * k, 0.12f, 0.10f);
        if (E.x > 1.08f || E.x < -1.08f) blip(W_NOISE, 300, 300, 0.05f, 0.05f * k);
    }
    e_draw(c, false);
    float bump = E.v > 100 ? sinf(E.z * 0.02f) * 1.2f : 0;
    auto_(c, 480 + rndf(-1, 1) * E.sway * (dt > 0), 600 + bump, 210, 5, (rr - l) * 0.8f, brake && E.v > 0);
    bits_draw(c, 300);
    round_fill(c, R(16, 14, 150, 52), 12, 0x77101338), round_fill(c, R(960 - 166, 14, 150, 52), 12, 0x77101338),
        round_fill(c, R(405, 10, 150, 62), 14, 0x99101338);
    text_in(c, R(28, 14, 126, 52), 0, F_BOLD, 26, sfmt("%d", (int)(E.v / 50)), 0xFFFFFFFF),
        text_in(c, R(28, 14, 126, 56), A_RIGHT, F_MED, 14, "km/h", 0xBBFFFFFF);
    vtext(c, 480, 34, 32, F_BOLD, sfmt("%d", (int)ceilf(E.left)), E.left < 8 ? 0xFFFF7A6A : 0xFFFFE07A),
        vtext(c, 480, 60, 11, F_MED, "SECONDS", 0xBBFFFFFF);
    text_in(c, R(960 - 154, 16, 126, 26), 0, F_MED, 14, sfmt("Stage %d", E.stage), 0xFFFFFFFF);
    round_fill(c, R(960 - 154, 46, 126, 8), 4, 0x55FFFFFF),
        round_fill(c, R(960 - 154, 46, MAX(8, 126 * E.z / (NSEG * SEG)), 8), 4, 0xFFFFE07A);
    view_end(u, &v);
}

static void e_tile(struct canvas *c, float t) {
    typeof(E) *keep = malloc(sizeof(E));  // a small road of its own
    memcpy(keep, &E, sizeof(E));
    memset(&E, 0, sizeof(E));
    for (int i = 0; i < NSEG; i++) E.curve[i] = i > 20 ? 2 * sinf(i * 0.03f) : 0, E.hill[i] = 260 * sinf(i * 0.05f);
    E.stage = 1, E.z = 4000 + (t - 1) * 5000;
    struct canvas o = *c;
    c->ox *= 6, c->oy = c->oy * 6 - 20, c->s /= 6;
    e_draw(c, true);
    auto_(c, 480, 590, 230, 5, 0, false);
    *c = o;
    memcpy(&E, keep, sizeof(E)), free(keep);
}

#ifdef VX_HOST
static void m_bot(void) {  // to the next light, and away from spirits
    int px = ((int)lroundf(M.x) + MW) % MW, py = lroundf(M.y);
    int q[MW * MH], n = 0;
    i8 from[MH][MW];
    static const int DX[] = { -1, 1, 0, 0 }, DY[] = { 0, 0, -1, 1 }, KEY[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN };
    memset(from, -1, sizeof(from));
    int go = -1, any = -1;
    for (int d = 0; d < 4; d++) {
        int x = (px + DX[d] + MW) % MW, y = py + DY[d];
        bool bad = false;
        for (int i = 0; i < 4; i++) bad |= M.g[i].state == 0 && hypotf(M.g[i].x - x, M.g[i].y - y) < 2.1f;
        if (!m_open(x, y, false)) continue;
        any = any < 0 ? d : any;
        if (bad) continue;
        any = d;
        from[y][x] = d, q[n++] = y * MW + x;
    }
    from[py][px] = 9;
    for (int i = 0; i < n && go < 0; i++) {
        int x = q[i] % MW, y = q[i] / MW;
        if (M.m[y][x] == '.' || M.m[y][x] == 'o') go = from[y][x];
        for (int d = 0; d < 4; d++) {
            int a = (x + DX[d] + MW) % MW, b = y + DY[d];
            if (m_open(a, b, false) && from[b][a] < 0) from[b][a] = from[y][x], q[n++] = b * MW + a;
        }
    }
    if (go < 0) go = any;
    for (int d = 0; d < 4; d++) bot_key(KEY[d], d == go);
}

static void h_bot(void) { bot_key(' ', fabsf(H.pos) < 6 + rnd(22) && !rnd(2)); }

static void e_bot(void) {
    float to = 0;
    for (int i = 0; i < LEN(E.car); i++) {
        float d = fmodf(E.car[i].z - E.z + 2.0f * NSEG * SEG, NSEG * SEG);
        if (d < 5200 && fabsf(E.car[i].x - to) < 0.5f)
            to = E.car[i].x > 0.1f ? -0.3f : E.car[i].x < -0.1f ? 0.35f : 0.68f;
    }
    bot_key(KEY_UP, true), bot_key(KEY_LEFT, E.x > to + 0.05f), bot_key(KEY_RIGHT, E.x < to - 0.05f);
}
#endif

const struct game GS_ACTION[] = { { "firefly", "Firefly", "All lights of the garden, and four spirits", G_ARCADE,
                                      0xFF16384A, 0xFF0B1826, .keys = "Arrows\tfly\nFlowers\tmake the spirits afraid",
                                      .res = RES_HIGH, .start = m_start, .frame = m_frame, .tile = m_tile, BOT(m_bot) },
    { "tower", "Sky Tower", "Floor on floor, as exactly as you can", G_ARCADE, 0xFF6A78C8, 0xFFF2C0A0,
        .keys = "Space or click\tdrop the floor\nThree exact ones\tmake it wider", .res = RES_HIGH, .unit = "floors",
        .start = h_start, .frame = h_frame, .tile = h_tile, BOT(h_bot) },
    { "drive", "Coast Drive", "Along the sea, past the others, against the clock", G_ARCADE, 0xFF3A2A6E, 0xFFF0785A,
        .keys = "Up\tgas\nLeft, Right\tsteer\nDown or Space\tbrake", .res = RES_HIGH, .start = e_start,
        .frame = e_frame, .tile = e_tile, BOT(e_bot) },
    { 0 } };
