// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, sport on a table: pool, carrom, mini golf. Discs that roll, knock and fall into pockets.
#include "gs.h"

struct puck {
    float x, y, vx, vy, r, m;
    bool on;
};
struct wall {
    float x0, y0, x1, y1;
    float cx, cy, w, vx, vy;  // walls that move: they turn around cx, cy, or slide
};
struct table {
    struct puck d[20];
    int n, npocket, nwall;
    float pocket[6][3];
    struct wall wall[96];
    float x0, y0, x1, y1;        // in here are no walls
    float slow, drag;            // speed that is lost per second, by rubbing and by air
    float knock, rim;            // what a knock and a cushion leave of it
    float top, side;             // spin of disc 0
    int first, nfell, fell[20];  // of this shot: the first disc that disc 0 has touched, and what fell
    float loud, dull;            // the hardest knock, and at a wall
};

static float t_step(struct table *t) {  // one small step; returns its time in seconds, 0 when everything rests
    float v2 = 0;
    for (int i = 0; i < t->n; i++)
        if (t->d[i].on) v2 = MAX(v2, t->d[i].vx * t->d[i].vx + t->d[i].vy * t->d[i].vy);
    if (v2 <= 0) return 0;
    float dt = clampf(2.4f / sqrtf(v2), 1 / 1200.0f, 1 / 240.0f);
    for (int i = 0; i < t->n; i++) {
        struct puck *p = &t->d[i];
        if (!p->on || (!p->vx && !p->vy)) continue;
        float v = sqrtf(p->vx * p->vx + p->vy * p->vy), k = (v - (t->slow + t->drag * v) * dt) / v;
        if (v * k < 3) {
            p->vx = p->vy = 0;
            continue;
        }
        p->vx *= k, p->vy *= k, p->x += p->vx * dt, p->y += p->vy * dt;
        if (p->x > t->x0 && p->x < t->x1 && p->y > t->y0 && p->y < t->y1) continue;
        for (int w = 0; w < t->nwall; w++) {
            const struct wall *q = &t->wall[w];
            float dx = q->x1 - q->x0, dy = q->y1 - q->y0,
                  a = clampf(((p->x - q->x0) * dx + (p->y - q->y0) * dy) / (dx * dx + dy * dy + 1e-6f), 0, 1);
            float px = q->x0 + dx * a, py = q->y0 + dy * a, nx = p->x - px, ny = p->y - py, d = nx * nx + ny * ny;
            if (d >= p->r * p->r || d < 1e-9f) continue;
            d = sqrtf(d), nx /= d, ny /= d;
            p->x = px + nx * p->r, p->y = py + ny * p->r;
            float wx = q->vx - q->w * (py - q->cy), wy = q->vy + q->w * (px - q->cx),
                  vn = (p->vx - wx) * nx + (p->vy - wy) * ny;
            if (vn >= 0) continue;
            p->vx -= (1 + t->rim) * vn * nx, p->vy -= (1 + t->rim) * vn * ny;
            if (!i && t->side)
                p->vx += -ny * t->side * vn * -0.45f, p->vy += nx * t->side * vn * -0.45f, t->side *= 0.4f;
            t->dull = MAX(t->dull, -vn);
        }
    }
    for (int i = 0; i < t->n; i++)
        for (int j = i + 1; j < t->n; j++) {
            struct puck *a = &t->d[i], *b = &t->d[j];
            if (!a->on || !b->on || (!a->vx && !a->vy && !b->vx && !b->vy)) continue;
            float nx = b->x - a->x, ny = b->y - a->y, d = nx * nx + ny * ny, r = a->r + b->r;
            if (d >= r * r || d < 1e-9f) continue;
            d = sqrtf(d), nx /= d, ny /= d;
            float ma = b->m / (a->m + b->m), mb = 1 - ma, vn = (b->vx - a->vx) * nx + (b->vy - a->vy) * ny;
            a->x -= nx * (r - d) * ma, a->y -= ny * (r - d) * ma, b->x += nx * (r - d) * mb, b->y += ny * (r - d) * mb;
            if (vn >= 0) continue;
            float ax = a->vx, ay = a->vy, z = (1 + t->knock) * vn;
            a->vx += z * ma * nx, a->vy += z * ma * ny, b->vx -= z * mb * nx, b->vy -= z * mb * ny;
            if (!i && !t->first) t->first = j, a->vx += ax * t->top, a->vy += ay * t->top, t->top = 0;
            t->loud = MAX(t->loud, -vn);
        }
    for (int i = 0; i < t->n; i++)
        for (int k = 0; k < t->npocket && t->d[i].on; k++) {
            float dx = t->d[i].x - t->pocket[k][0], dy = t->d[i].y - t->pocket[k][1];
            if (dx * dx + dy * dy > t->pocket[k][2] * t->pocket[k][2]) continue;
            t->d[i].on = false, t->d[i].vx = t->d[i].vy = 0, t->fell[t->nfell++] = i;
        }
    return dt;
}

static void t_wall(struct table *t, float x0, float y0, float x1, float y1) {
    if (t->nwall < LEN(t->wall)) t->wall[t->nwall++] = (struct wall){ x0, y0, x1, y1 };
}

static bool t_free(const struct table *t, float x0, float y0, float x1, float y1, float wide, int a,
    int b) {  // no disc but a and b on this way
    float dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy;
    for (int i = 1; i < t->n; i++) {
        if (!t->d[i].on || i == a || i == b) continue;
        float k = clampf(((t->d[i].x - x0) * dx + (t->d[i].y - y0) * dy) / (l + 1e-6f), 0, 1);
        if (hypotf(t->d[i].x - x0 - dx * k, t->d[i].y - y0 - dy * k) < t->d[i].r + wide) return false;
    }
    return true;
}

static void t_shoot(struct table *t, float aim, float v) {
    t->d[0].vx = cosf(aim) * v, t->d[0].vy = sinf(aim) * v, t->first = t->nfell = 0, t->loud = t->dull = 0;
}

static void t_noise(struct table *t, float f) {  // the knocks since the last picture
    if (t->loud > 25)
        blip(W_SINE, 2100 * f, 1500 * f, 0.03f, clampf(t->loud / 900, 0.04f, 0.5f)),
            blip(W_NOISE, 3000, 1500, 0.015f, clampf(t->loud / 2600, 0.01f, 0.2f));
    if (t->dull > 40) blip(W_TRI, 210 * f, 130 * f, 0.06f, clampf(t->dull / 1500, 0.03f, 0.4f));
    t->loud = t->dull = 0;
}

// Aiming, the same everywhere: the mouse shows where to, pull back and let go; or arrows and Space
static struct {
    float aim, power, pull, x, y, mx, my, turn_;
    bool held, still;  // still: where the mouse happens to be does not count yet
} K;

static bool aims(struct ui *u, float x, float y) {
    if (G.dt <= 0) return K.held = false;
    int d = game_down(u, KEY_RIGHT, 0) - game_down(u, KEY_LEFT, 0),
        p = game_down(u, KEY_UP, 0) - game_down(u, KEY_DOWN, 0);
    K.turn_ = d ? MIN(K.turn_ + G.dt * 1.1f, 1.6f) : 0.04f;
    K.aim += d * K.turn_ * G.dt, K.power = clampf(K.power + p * G.dt * 0.5f, 0.05f, 1);
    if (!K.held && !K.still && (fabsf(u->mx - K.mx) > 0.5f || fabsf(u->my - K.my) > 0.5f) && hypotf(VX - x, VY - y) > 6)
        K.aim = atan2f(VY - y, VX - x);
    if (K.still) K.still = false;
    K.mx = u->mx, K.my = u->my;
    if (VCLICK) K.held = true, K.x = VX, K.y = VY, K.pull = 0;
    if (K.held) {
        K.pull = clampf(-((VX - K.x) * cosf(K.aim) + (VY - K.y) * sinf(K.aim)) / 190, 0, 1);
        if (!u->down) {
            K.held = false;
            if (K.pull > 0.03f) return K.power = K.pull, K.pull = 0, true;
        }
    }
    return game_key(u, ' ') || game_key(u, KEY_ENTER);
}

static void dashes(struct canvas *c, float x0, float y0, float x1, float y1, float w, color col) {
    float l = hypotf(x1 - x0, y1 - y0);
    for (float a = 4; a < l; a += 11)
        line(c, lerpf(x0, x1, a / l), lerpf(y0, y1, a / l), lerpf(x0, x1, MIN(a + 5, l) / l),
            lerpf(y0, y1, MIN(a + 5, l) / l), w, col);
}

static void power_bar(struct canvas *c, struct rect r) {
    float p = K.held ? K.pull : K.power;
    round_fill(c, r, r.h / 2, 0x66000000);
    if (p > 0.02f)
        round_grad(c, R(r.x + 2, r.y + 2, MAX((r.w - 4) * p, r.h - 4), r.h - 4), (r.h - 4) / 2,
            p > 0.7f ? 0xFFFF7A5A : 0xFFFFC04A, p > 0.7f ? 0xFFE5394A : 0xFFF09A2A);
    text_in(c, R(r.x, r.y - 18, r.w, 16), A_CENTER, F_MED, 11.5f, K.held ? "Let go to shoot" : "Strength", 0xBBFFFFFF);
}

static struct task job;
static bool thinks;
static unsigned games, asked;  // an answer for a game that was left counts for nothing
struct shot {
    float x, y, aim, v, top, side, score;
};
static float gauss(void) { return rndf(-1, 1) + rndf(-1, 1) + rndf(-1, 1); }

// ---- Pool ---------------------------------------------------------------------------------------------------
enum { AIM, ROLL, PLACE, THINK, CUE };
#define BR 10.5f
static struct {
    struct table t;
    float rot[16][3][3];
    struct image *pic[16];
    float px[16], py[16];
    int phase, turn_, group[2], next;  // group: 1 full, 2 half
    bool breaks, clear, mine_first;
    float wait, credit, say, sx, sy, from;
    struct shot todo;
    char text[80];
} PO;
static struct {
    struct table t;
    int group, level;
    bool breaks, hand;
    struct shot best;
} Q;
static const color POOL[] = { 0xFFF6F2E4, 0xFFF5C021, 0xFF2559CF, 0xFFDC332E, 0xFF6C36AC, 0xFFF27C22, 0xFF1D8C4C,
    0xFF8C2331, 0xFF1B1B21 };

static int kind(int i) { return i == 8 || !i ? 0 : i < 8 ? 1 : 2; }
static int p_left(const struct table *t, int g) {
    int n = 0;
    for (int i = 1; i < 16; i++) n += t->d[i].on && kind(i) == g;
    return n;
}

static void p_say(const char *s) { snprintf(PO.text, sizeof(PO.text), "%s", s), PO.say = 3.2f; }

static void p_table(struct table *t) {
    static const float SEGS[][4] = { { 30, 0, 377, 0 }, { 423, 0, 770, 0 }, { 0, 30, 0, 370 }, { 30, 0, 12, -18 },
        { 0, 30, -18, 12 }, { 770, 0, 788, -18 }, { 377, 0, 383, -20 }, { 423, 0, 417, -20 } };
    memset(t, 0, sizeof(*t));
    t->n = 16, t->slow = 78, t->drag = 0.42f, t->knock = 0.95f, t->rim = 0.72f;
    t->x0 = t->y0 = BR + 3, t->x1 = 800 - BR - 3, t->y1 = 400 - BR - 3;
    for (int i = 0; i < LEN(SEGS); i++) {
        const float *s = SEGS[i];
        t_wall(t, s[0], s[1], s[2], s[3]);
        if (i == 2 || i == 4) t_wall(t, 800 - s[0], s[1], 800 - s[2], s[3]);
        if (i != 2) t_wall(t, s[0], 400 - s[1], s[2], 400 - s[3]);
        if (i == 4) t_wall(t, 800 - s[0], 400 - s[1], 800 - s[2], 400 - s[3]);
    }
    for (int i = 0; i < 6; i++)
        t->pocket[i][0] = i % 3 == 0 ? -6
            : i % 3 == 1             ? 400
                                     : 806,
        t->pocket[i][1] = i % 3 == 1 ? (i < 3 ? -14 : 414)
            : i < 3                  ? -6
                                     : 406,
        t->pocket[i][2] = 17;
    t->npocket = 6;
}

static void p_start(void) {
    struct image *keep[16];
    memcpy(keep, PO.pic, sizeof(keep)), memset(&PO, 0, sizeof(PO)), memcpy(PO.pic, keep, sizeof(keep));
    p_table(&PO.t);
    int order[15], k = 0;
    for (int i = 0; i < 15; i++) order[i] = i + 1;
    for (int i = 14; i > 0; i--) {
        int j = rnd(i + 1), x = order[i];
        order[i] = order[j], order[j] = x;
    }
#define PUT(at, want)                           \
    for (int i = 0; i < 15; i++)                \
        if (want) {                             \
            int x = order[at];                  \
            order[at] = order[i], order[i] = x; \
            break;                              \
        }
    PUT(4, order[i] == 8);
    PUT(10, i != 4 && kind(order[i]) == 1);
    PUT(14, i != 4 && i != 10 && kind(order[i]) == 2);
#undef PUT
    for (int row = 0; row < 5; row++)
        for (int i = 0; i <= row; i++, k++)
            PO.t.d[order[k]] = (struct puck){ .x = 590 + row * (BR * 1.7321f + 0.3f) + rndf(-0.1f, 0.1f),
                .y = 200 + (i - row / 2.0f) * (BR * 2 + 0.3f),
                .r = BR,
                .m = 1,
                .on = true };
    PO.t.d[0] = (struct puck){ .x = 200, .y = 200, .r = BR, .m = 1, .on = true };
    for (int i = 0; i < 16; i++) {  // they lie as they happen to lie
        float a = rndf(0, 6.28f), b = rndf(-0.9f, 0.9f), ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
        float m[3][3] = { { ca, sa, 0 }, { -sa * cb, ca * cb, sb }, { sa * sb, -ca * sb, cb } };
        memcpy(PO.rot[i], m, sizeof(m)), PO.px[i] = -99;
    }
    PO.breaks = true, PO.phase = AIM, games++;
    K.aim = 0, K.power = 0.9f, K.held = false, K.still = true;
    PO.turn_ = G.mode < 3 && !rnd(2);
    if (PO.turn_ && G.mode < 3) PO.phase = THINK;
    p_say(PO.turn_ ? "The computer breaks" : "You break: pull back and let go");
}

static float p_try(const struct table *from, struct shot *s, int group, bool breaks) {
    struct table t = *from;
    t.d[0].x = s->x, t.d[0].y = s->y, t.d[0].on = true, t.top = 0.1f + s->top * 0.42f, t.side = s->side;
    bool clear = group && !p_left(&t, group);
    t_shoot(&t, s->aim, s->v);
    float dt, time = 0;
    while ((dt = t_step(&t)) > 0 && (time += dt) < 16) {}
    float v = rndf(0, 1);
    int first = t.first;
    bool foul =
        !t.d[0].on || !first || (!breaks && (clear ? first != 8 : first == 8 || (group && kind(first) != group)));
    for (int i = 0; i < t.nfell; i++) {
        int b = t.fell[i];
        if (b == 8 && !breaks) return clear && !foul ? 10000 : -10000;
        if (b) v += !group || kind(b) == group ? 100 : -45;
    }
    if (foul) return v - 260;
    float near_ = 0;  // where does the white ball lie for the next one?
    clear = group && !p_left(&t, group);
    for (int i = 1; i < 16; i++) {
        if (!t.d[i].on || (clear ? i != 8 : i == 8 || (group && kind(i) != group))) continue;
        for (int k = 0; k < 6; k++) {
            float dx = t.pocket[k][0] - t.d[i].x, dy = t.pocket[k][1] - t.d[i].y, l = hypotf(dx, dy),
                  ax = t.d[i].x - t.d[0].x, ay = t.d[i].y - t.d[0].y, m = hypotf(ax, ay);
            float cut = (dx * ax + dy * ay) / (l * m + 1e-3f);
            if (cut > 0.35f && t_free(&t, t.d[i].x, t.d[i].y, t.pocket[k][0], t.pocket[k][1], BR, i, 0) &&
                t_free(&t, t.d[0].x, t.d[0].y, t.d[i].x, t.d[i].y, BR, i, 0))
                near_ = MAX(near_, cut * 60 - (l + m) * 0.05f);
        }
    }
    return v + near_;
}

static void p_think(struct task *j) {
    (void)j;
    struct table *t = &Q.t;
    struct shot list[110], best = { .x = t->d[0].x, .y = t->d[0].y, .v = 700, .aim = rndf(0, 6.28f), .score = -1e9f };
    int n = 0;
    double end = now_s() + 1.2;
    if (Q.breaks) {
        best.x = 200, best.y = 200 + rndf(-60, 60), best.aim = atan2f(200 - best.y, 590 - best.x) + gauss() * 0.004f,
        best.v = 1640;
        Q.best = best;
        return;
    }
    bool clear = Q.group && !p_left(t, Q.group);
    for (int i = 1; i < 16; i++) {
        if (!t->d[i].on || (clear ? i != 8 : i == 8 || (Q.group && kind(i) != Q.group))) continue;
        for (int k = 0; k < 6; k++) {
            float bx = t->d[i].x, by = t->d[i].y, dx = t->pocket[k][0] - bx, dy = t->pocket[k][1] - by,
                  l = hypotf(dx, dy);
            dx /= l, dy /= l;
            float gx = bx - dx * 2 * BR, gy = by - dy * 2 * BR;  // here the white ball has to be when they touch
            if (gx < BR || gy < BR || gx > 800 - BR || gy > 400 - BR ||
                !t_free(t, bx, by, t->pocket[k][0], t->pocket[k][1], BR - 1, i, 0))
                continue;
            for (int h = 0; h < (Q.hand ? 3 : 1) && n < LEN(list); h++) {
                struct shot s = { .x = t->d[0].x, .y = t->d[0].y };
                if (Q.hand) {
                    s.x = gx - dx * (70 + h * 50), s.y = gy - dy * (70 + h * 50);
                    if (s.x < BR || s.y < BR || s.x > 800 - BR || s.y > 400 - BR ||
                        !t_free(t, s.x, s.y, s.x, s.y, BR + 1, 0, 0))
                        continue;
                }
                float ax = gx - s.x, ay = gy - s.y, m = hypotf(ax, ay), cut = (ax * dx + ay * dy) / (m + 1e-3f);
                if (cut < 0.2f || !t_free(t, s.x, s.y, gx, gy, BR - 0.5f, i, 0)) continue;
                if (k % 3 == 1 && fabsf(dy) < 0.55f) continue;
                float need = sqrtf(2 * t->slow * l) + t->drag * l, at = need / (cut * 0.97f);
                s.aim = atan2f(ay, ax),
                s.v = clampf((sqrtf(at * at + 2 * t->slow * m) + t->drag * m) * 1.12f + 30, 180, 1500),
                s.score = cut * 100 - (l + m) * 0.07f;
                list[n++] = s;
            }
        }
    }
    for (int i = 1; i < n; i++)  // the easy ones first
        for (int k = i; k > 0 && list[k].score > list[k - 1].score; k--) {
            struct shot x = list[k];
            list[k] = list[k - 1], list[k - 1] = x;
        }
    static const float SPEED[] = { 1, 1.35f, 1.9f };
    int look_ = Q.level == 0 ? 6 : Q.level == 1 ? 12 : 24;
    for (int i = 0; i < MIN(n, look_) && now_s() < end; i++)
        for (int k = 0; k < (Q.level ? 9 : 2); k++) {
            struct shot s = list[i];
            s.v = MIN(s.v * SPEED[k % 3], 1600), s.top = k < 3 ? 0 : k < 6 ? 0.7f : -0.7f;
            s.score = p_try(t, &s, Q.group, false);
            if (s.score > best.score) best = s;
        }
    if (best.score < 40)  // nothing falls: at least touch the right one, also by the cushion
        for (int i = 0; i < 260 && now_s() < end; i++) {
            struct shot s = { .x = t->d[0].x, .y = t->d[0].y, .aim = i * 0.02417f, .v = i & 1 ? 420 : 800 };
            if (Q.hand && !t->d[0].on) s.x = 200, s.y = 200;
            s.score = p_try(t, &s, Q.group, false);
            if (s.score > best.score) best = s;
        }
    static const float MISS[] = { 0.021f, 0.0085f, 0.0018f };
    best.aim += gauss() * MISS[Q.level], best.v *= 1 + gauss() * 0.03f;
    Q.best = best;
}

static void p_thought(struct task *j) { j->state = 0, thinks = false; }

static void p_next(bool other, bool hand) {
    if (other) PO.turn_ = !PO.turn_;
    PO.t.first = PO.t.nfell = 0, PO.sx = PO.sy = 0;
    bool robot = G.mode < 3 && PO.turn_;
    if (hand && !PO.t.d[0].on) {
        PO.t.d[0].on = true, PO.t.d[0].x = 200, PO.t.d[0].y = 200;
        for (int i = 0; i < 40 && !t_free(&PO.t, PO.t.d[0].x, PO.t.d[0].y, PO.t.d[0].x, PO.t.d[0].y, BR + 1, 0, 0); i++)
            PO.t.d[0].y = 40 + i * 8;
    }
    PO.phase = robot ? THINK : hand ? PLACE : AIM;
    PO.mine_first = hand, asked = 0;
    PO.wait = 0.5f;
}

static void p_after(void) {
    struct table *t = &PO.t;
    int me = PO.turn_, g = PO.group[me], fell[2] = { 0 };
    bool eight = false, one = me == 0, foul;
    for (int i = 0; i < t->nfell; i++) {
        int b = t->fell[i];
        if (b == 8) eight = true;
        else if (b) fell[kind(b) - 1]++;
    }
    foul = !t->d[0].on || !t->first ||
        (!PO.breaks && (PO.clear ? t->first != 8 : t->first == 8 || (g && kind(t->first) != g)));
    const char *who = G.mode == 3 ? (one ? "The first player" : "The second player") : one ? "You" : "The computer";
    if (eight && PO.breaks) {  // back to its place
        float x = 610;
        while (!t_free(t, x, 200, x, 200, BR + 0.5f, 0, 0) && x < 780) x += 4;
        t->d[8] = (struct puck){ .x = x, .y = 200, .r = BR, .m = 1, .on = true };
    } else if (eight) {
        bool won = PO.clear && !foul, first = won == one;
        const char *why = won ? "All balls and the black one: well played."
            : PO.clear        ? "The black ball fell together with a foul."
                              : "The black ball fell too early.";
        if (G.mode == 3) game_end(true, first ? "The first player wins" : "The second player wins", why);
        else game_end(first, first ? "You win" : "The computer wins", why);
        return;
    }
    bool was = PO.breaks;
    PO.breaks = false;
    if (!g && !was && !foul && fell[0] + fell[1]) {
        int k = 0;
        while (!kind(t->fell[k])) k++;
        PO.group[me] = g = kind(t->fell[k]), PO.group[!me] = 3 - g;
        p_say(sfmt("%s %s the %s balls", who, one && G.mode < 3 ? "have" : "has", g == 1 ? "full" : "striped"));
    }
    bool more = !foul && (g ? fell[g - 1] : fell[0] + fell[1]);
    if (foul) {
        sfx(SFX_BAD);
        p_say(!t->d[0].on   ? "Foul: the white ball fell"
                : !t->first ? "Foul: no ball was touched"
                            : "Foul: the wrong ball was touched first");
    } else if (g && !p_left(t, g) && more) p_say(sfmt("%s may play the black ball now", who));
    p_next(!more, foul);
}

static void p_paint(int i, float rad, float cx, float cy, int n) {  // a ball as it lies, seen from above
    static u8 *mask[16];
    if (i && !mask[i]) {
        struct image *m = image_new(26, 26);
        struct canvas k = image_canvas(m, 1);
        text_in(&k, R(-10, 0, 46, 26), A_CENTER, F_BOLD, i > 9 ? 16 : 20, sfmt("%d", i), 0xFFFFFFFF);
        mask[i] = malloc(26 * 26);
        for (int k2 = 0; k2 < 26 * 26; k2++) mask[i][k2] = m->px[k2] >> 24;
        image_free(m);
    }
    if (!PO.pic[i] || PO.pic[i]->w != n) image_free(PO.pic[i]), PO.pic[i] = image_new(n, n);
    float (*m)[3] = PO.rot[i];
    color own = POOL[i > 8 ? i - 8 : i];
    float cr = own >> 16 & 255, cg = own >> 8 & 255, cb = own & 255;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float r = 0, g = 0, b = 0, a = 0;
            for (int k = 0; k < 4; k++) {
                float fx = (x + (k & 1 ? 0.75f : 0.25f) - cx) / rad, fy = (y + (k & 2 ? 0.75f : 0.25f) - cy) / rad,
                      d = fx * fx + fy * fy;
                if (d >= 1) continue;
                float z = sqrtf(1 - d), lx = fx * m[0][0] + fy * m[0][1] + z * m[0][2],
                      ly = fx * m[1][0] + fy * m[1][1] + z * m[1][2], lz = fx * m[2][0] + fy * m[2][1] + z * m[2][2];
                float pr = cr, pg = cg, pb = cb;
                if (i > 8 && fabsf(ly) > 0.55f) pr = 246, pg = 242, pb = 228;
                if (i && fabsf(lz) > 0.87f) {
                    int tx = (lx * (lz > 0 ? 1 : -1) / 0.5f + 1) * 13, ty = (ly / 0.5f + 1) * 13;
                    float ink = tx >= 0 && ty >= 0 && tx < 26 && ty < 26 ? 1 - mask[i][ty * 26 + tx] / 255.0f : 1;
                    pr = 20 + 226 * ink, pg = 20 + 222 * ink, pb = 24 + 204 * ink;
                } else if (!i && (fabsf(lx) > 0.985f || fabsf(ly) > 0.985f || fabsf(lz) > 0.985f))
                    pr = 214, pg = 60, pb = 60;
                float li = 0.34f + 0.72f * MAX(0, -0.40f * fx - 0.52f * fy + 0.75f * z),
                      s = MAX(0, -0.27f * fx - 0.36f * fy + 0.893f * z);
                s *= s, s *= s, s *= s, s *= s, s *= s, s *= s;
                r += pr * li + 210 * s, g += pg * li + 210 * s, b += pb * li + 210 * s, a += 1;
            }
            PO.pic[i]->px[y * n + x] = a ? (u32)(a * 63.75f) << 24 | (u32)MIN(r / 4, a * 63.75f) << 16 |
                    (u32)MIN(g / 4, a * 63.75f) << 8 | (u32)MIN(b / 4, a * 63.75f)
                                         : 0;
        }
}

static void p_ball(struct canvas *c, int i) {
    const struct puck *p = &PO.t.d[i];
    float k = c->s, rad = BR * k, x = (p->x + c->ox) * k, y = (p->y + c->oy) * k;
    int n = (int)ceilf(rad * 2) + 3, x0 = (int)floorf(x - n / 2.0f), y0 = (int)floorf(y - n / 2.0f);
    if (PO.px[i] != x || PO.py[i] != y || !PO.pic[i] || PO.pic[i]->w != n)
        p_paint(i, rad, x - x0, y - y0, n), PO.px[i] = x, PO.py[i] = y;
    draw_image(c, PO.pic[i], R(x0 / k - c->ox, y0 / k - c->oy, n / k, n / k), 0, 1);
}

static void p_roll(float dt) {
    PO.credit = MIN(PO.credit + dt, 0.1f);
    float was[16][2], a;
    for (int i = 0; i < 16; i++) was[i][0] = PO.t.d[i].x, was[i][1] = PO.t.d[i].y;
    while (PO.credit > 0) {
        if ((a = t_step(&PO.t)) <= 0) {
            PO.credit = 0, p_after();
            break;
        }
        PO.credit -= a;
    }
    for (int i = 0; i < 16; i++) {  // turn it along its way
        float dx = PO.t.d[i].x - was[i][0], dy = PO.t.d[i].y - was[i][1], l = hypotf(dx, dy);
        if (!PO.t.d[i].on || l < 1e-4f || l > 200) continue;
        dx /= l, dy /= l;
        float ca = cosf(l / BR), sa = sinf(l / BR);
        for (int k = 0; k < 3; k++) {
            float *m = PO.rot[i][k], along = m[0] * dx + m[1] * dy, up = m[2], na = along * ca + up * sa;
            m[0] += (na - along) * dx, m[1] += (na - along) * dy, m[2] = up * ca - along * sa;
        }
    }
    t_noise(&PO.t, 1);
}

static void p_wood(struct canvas *c, struct rect r, float rad) {
    round_fill(c, R(r.x - 3, r.y + 5, r.w + 6, r.h + 6), rad + 3, 0x55000000);
    round_grad(c, r, rad, 0xFF7A4526, 0xFF4E2A17);
    round_line(c, inset(r, 1.5f), rad - 1.5f, 1.5f, 0x40FFD9A8);
}

static void p_felt(struct canvas *c, color felt) {
    p_wood(c, R(-40, -40, 880, 480), 26);
    round_fill(c, R(-21, -21, 842, 442), 8, DARKER(felt, 0.42f));
    fill(c, R(0, 0, 800, 400), felt);
    struct box old = clip_to(c, R(0, 0, 800, 400));
    for (int i = 0; i < 18; i++) {  // the lamp above it
        float k = 1.1f - i * 0.058f;
        p_begin(c), p_move(400 + 440 * k, 200), p_arc(400, 200, 440 * k, 250 * k, 0, 6.2831853f), p_close(),
            p_fill(0x05FFFFFF);
    }
    c->clip = old;
    static const float CU[][8] = { { 30, 0, 377, 0, 382, -17, 13, -17 }, { 423, 0, 770, 0, 787, -17, 418, -17 },
        { 0, 30, 0, 370, -17, 387, -17, 13 } };
    for (int i = 0; i < 6; i++) {
        const float *q = CU[i % 3];
        p_begin(c);
        for (int k = 0; k < 4; k++) {
            float x = q[k * 2], y = q[k * 2 + 1];
            if (i > 2) x = i == 5 ? 800 - x : x, y = i == 5 ? y : 400 - y;
            k ? p_line(x, y) : p_move(x, y);
        }
        p_close(), p_fill(i == 0 || i == 1 || i == 2 ? DARKER(felt, 0.22f) : LIGHTER(felt, 0.12f));
    }
    for (int i = 0; i < 6; i++) {
        float x = PO.t.pocket[i][0], y = PO.t.pocket[i][1];
        disc(c, x, y, 22, 0xFF2A1A12), disc(c, x, y, 19.5f, 0xFF08080C), p_begin(c), p_arc(x, y, 18, 18, 3.6f, 5.8f),
            p_stroke(1.5f, 0x30FFFFFF);
    }
    for (int i = 1; i < 8; i++)
        if (i != 4) disc(c, i * 100, -30, 2.4f, 0xFFF2E6CC), disc(c, i * 100, 430, 2.4f, 0xFFF2E6CC);
    for (int i = 1; i < 4; i++) disc(c, -30, i * 100, 2.4f, 0xFFF2E6CC), disc(c, 830, i * 100, 2.4f, 0xFFF2E6CC);
    fill(c, R(200, 1, 1.2f, 398), 0x33FFFFFF), disc(c, 200, 200, 2.2f, 0x55FFFFFF), disc(c, 600, 200, 2.2f, 0x55FFFFFF);
}

static void p_cue(struct canvas *c, float x, float y, float aim, float back) {
    float dx = cosf(aim), dy = sinf(aim);
    static const struct {
        float a, b, wa, wb;
        color c;
    } PART[] = { { 0, 3, 2.5f, 2.6f, 0xFF3F86D8 }, { 3, 12, 2.6f, 2.8f, 0xFFF4F1E8 },
        { 12, 250, 2.8f, 4.6f, 0xFFD9A566 }, { 250, 262, 4.6f, 4.7f, 0xFFF4F1E8 }, { 262, 400, 4.7f, 6.4f, 0xFF3A2030 },
        { 400, 408, 6.4f, 6.2f, 0xFF15151A } };
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < LEN(PART); i++) {
            float a = BR + 4 + back + PART[i].a, b = BR + 4 + back + PART[i].b, sx = pass ? 0 : 5, sy = pass ? 0 : 8;
            p_begin(c);
            p_move(x - dx * a - dy * PART[i].wa + sx, y - dy * a + dx * PART[i].wa + sy),
                p_line(x - dx * b - dy * PART[i].wb + sx, y - dy * b + dx * PART[i].wb + sy);
            p_line(x - dx * b + dy * PART[i].wb + sx, y - dy * b - dx * PART[i].wb + sy),
                p_line(x - dx * a + dy * PART[i].wa + sx, y - dy * a - dx * PART[i].wa + sy), p_close();
            p_fill(pass ? PART[i].c : 0x40000000);
            if (pass)
                line(c, x - dx * a + dy * PART[i].wa * 0.3f, y - dy * a - dx * PART[i].wa * 0.3f,
                    x - dx * b + dy * PART[i].wb * 0.3f, y - dy * b - dx * PART[i].wb * 0.3f, PART[i].wa * 0.4f,
                    0x40FFFFFF);
        }
}

static void small_ball(struct canvas *c, float x, float y, float r, int i) {
    color k = POOL[i > 8 ? i - 8 : i];
    ball3d(c, x, y, r, i > 8 ? 0xFFF0ECDE : k);
    if (i > 8) round_fill(c, R(x - r * 0.96f, y - r * 0.48f, r * 1.92f, r * 0.96f), r * 0.3f, k);
}

static void p_guide(
    struct canvas *c, float x, float y, float aim) {  // where the white ball goes, and what it does there
    float dx = cosf(aim), dy = sinf(aim), far = 2000, more = G.mode == 0 ? 130 : G.mode == 2 ? 26 : 70;
    int hit = 0;
    for (int i = 1; i < 16; i++) {
        if (!PO.t.d[i].on) continue;
        float ax = PO.t.d[i].x - x, ay = PO.t.d[i].y - y, along = ax * dx + ay * dy, off = fabsf(ax * dy - ay * dx);
        if (along <= 0 || off >= 2 * BR) continue;
        float d = along - sqrtf(4 * BR * BR - off * off);
        if (d < far) far = MAX(d, 0), hit = i;
    }
    float w = 2000;
    if (dx) w = MIN(w, ((dx > 0 ? 800 - BR : BR) - x) / dx);
    if (dy) w = MIN(w, ((dy > 0 ? 400 - BR : BR) - y) / dy);
    if (w < far) far = w, hit = 0;
    float gx = x + dx * far, gy = y + dy * far;
    dashes(c, x + dx * BR, y + dy * BR, gx, gy, 1.4f, 0xB0FFFFFF);
    ring(c, gx, gy, BR, 1.4f, 0xCCFFFFFF);
    if (!hit) return;
    float nx = (PO.t.d[hit].x - gx) / (2 * BR), ny = (PO.t.d[hit].y - gy) / (2 * BR), full = nx * dx + ny * dy;
    line(c, PO.t.d[hit].x + nx * BR, PO.t.d[hit].y + ny * BR, PO.t.d[hit].x + nx * (BR + more * full),
        PO.t.d[hit].y + ny * (BR + more * full), 1.8f, 0xE0FFE07A);
    float side = dx * -ny + dy * nx;
    if (more > 30)
        line(c, gx - ny * side * BR, gy + nx * side * BR, gx - ny * side * (BR + more * 0.5f),
            gy + nx * side * (BR + more * 0.5f), 1.4f, 0x90FFFFFF);
}

static void p_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF252A38, 0xFF14161F);
    struct view v = view_begin(u, r, 960, 640);
    struct canvas *c = u->c;
    c->clip = v.c.clip;
    c->ox += 80, c->oy += 116, VX -= 80, VY -= 116;
    struct puck *w = &PO.t.d[0];
    bool robot = G.mode < 3 && PO.turn_, busy = false;
    PO.say -= G.dt;
    struct rect spin = R(700, 456, 56, 56);
    if (!robot && !G.over && (PO.phase == AIM || PO.phase == PLACE)) {
        struct rect hit = R(spin.x - 8, spin.y - 8, 72, 72);
        if (u->down && G.dt > 0 && inside(hit, VX, VY) && !K.held) {  // where the cue touches the white ball
            PO.sx = (VX - spin.x - 28) / 28, PO.sy = (VY - spin.y - 28) / 28, busy = true;
            float l = hypotf(PO.sx, PO.sy);
            if (l > 0.8f) PO.sx *= 0.8f / l, PO.sy *= 0.8f / l;
        }
        if (PO.phase == PLACE && !busy && G.dt > 0) {
            float x = clampf(VX, BR, 800 - BR), y = clampf(VY, BR, 400 - BR);
            bool ok = t_free(&PO.t, x, y, x, y, BR + 0.5f, 0, 0);
            if (ok && VY < 440) w->x = x, w->y = y;
            if ((VCLICK && ok && VY < 440) || game_key(u, ' '))
                PO.phase = AIM, K.held = false, K.power = 0.5f, sfx(SFX_CLICK);
        } else if (PO.phase == AIM && !busy && aims(u, w->x, w->y))
            PO.todo =
                (struct shot){ .aim = K.aim, .v = 60 + K.power * K.power * 1640, .top = -PO.sy, .side = -PO.sx * 0.9f },
            PO.phase = CUE, PO.wait = 0.05f, PO.from = K.power * 120;
    }
    if (PO.phase == THINK && !G.over && G.dt > 0) {
        if (!thinks && asked != games)
            Q.t = PO.t, Q.group = PO.group[1], Q.level = CLAMP(G.mode, 0, 2), Q.breaks = PO.breaks,
            Q.hand = PO.mine_first, thinks = true, asked = games, task_start(&job, p_think, p_thought, NULL);
        else if (!thinks && (PO.wait -= G.dt) < 0) {
            if (PO.mine_first || PO.breaks) w->x = Q.best.x, w->y = Q.best.y;
            PO.todo = Q.best, PO.phase = CUE, PO.wait = 1.1f, PO.from = clampf(PO.todo.v / 14, 14, 110);
            asked = 0;
        }
    }
    float back = PO.phase == AIM ? (K.held ? K.pull * 120 : 5 + 2 * sinf(G.t * 3)) : 0;
    if (PO.phase == CUE && G.dt > 0) {
        PO.wait -= G.dt;
        if (robot) {
            float d = remainderf(PO.todo.aim - K.aim, 6.2831853f);
            K.aim += d * MIN(1, G.dt * 7);
            if (PO.wait < 0.06f) K.aim = PO.todo.aim;
        }
        if (PO.wait <= 0) {
            PO.clear = PO.group[PO.turn_] && !p_left(&PO.t, PO.group[PO.turn_]);
            PO.t.top = 0.1f + PO.todo.top * 0.42f, PO.t.side = PO.todo.side;
            t_shoot(&PO.t, PO.todo.aim, PO.todo.v), PO.phase = ROLL, PO.credit = 0;
            blip(W_TRI, 900, 500, 0.04f, 0.3f);
        }
    }
    if (PO.phase == CUE)
        back = robot ? PO.from * smooth((1.1f - PO.wait) / 0.9f) * (PO.wait < 0.08f ? PO.wait / 0.08f : 1)
                     : PO.from * PO.wait / 0.05f;
    if (PO.phase == ROLL && G.dt > 0) p_roll(G.dt);
    p_felt(c, 0xFF1F7F5C);
    for (int i = 0; i < 16; i++)
        if (PO.t.d[i].on)
            disc(c, PO.t.d[i].x + 3, PO.t.d[i].y + 4.5f, BR, 0x38000000),
                disc(c, PO.t.d[i].x + 2, PO.t.d[i].y + 3, BR * 0.94f, 0x38000000);
    if (PO.phase == AIM && !robot && !G.over) p_guide(c, w->x, w->y, K.aim);
    for (int i = 0; i < 16; i++)
        if (PO.t.d[i].on) p_ball(c, i);
    if (PO.phase == PLACE) ring(c, w->x, w->y, BR + 5 + sinf(G.t * 5), 1.6f, 0xCCFFFFFF);
    if ((PO.phase == AIM || PO.phase == CUE) && !G.over) p_cue(c, w->x, w->y, K.aim, back);
    for (int s = 0; s < 2; s++) {  // the players
        float x = s ? 520 : -40;
        bool on = PO.turn_ == s && !G.over;
        round_fill(c, R(x, -104, 320, 46), 14, on ? 0x33FFFFFF : 0x14FFFFFF);
        if (on) round_line(c, R(x, -104, 320, 46), 14, 1.5f, 0xFFFFE07A);
        text_in(c, R(x + 14, -104, 120, 46), 0, F_BOLD, 14.5f,
            G.mode == 3 ? (s ? "Second player" : "First player")
                : s     ? "Computer"
                        : "You",
            0xFFFFFFFF);
        if (!PO.group[s]) text_in(c, R(x + 14, -104, 292, 46), A_RIGHT, F_REG, 12.5f, "open table", 0x99FFFFFF);
        else {
            int n = 0;
            for (int i = 1; i < 16; i++)
                if (kind(i) == PO.group[s] && PO.t.d[i].on) small_ball(c, x + 304 - n++ * 24, -81, 9.5f, i);
            if (!n) small_ball(c, x + 304, -81, 9.5f, 8);
        }
    }
    text_in(c, R(-40, 462, 330, 40), 0, F_MED, 14.5f,
        PO.say > 0              ? PO.text
            : G.over            ? ""
            : robot             ? "The computer aims …"
            : PO.phase == PLACE ? "Put the white ball down"
            : PO.phase == AIM   ? "Aim, pull back and let go"
                                : "",
        0xEEFFFFFF);
    power_bar(c, R(310, 478, 220, 14));
    ball3d(c, spin.x + 28, spin.y + 28, 27, 0xFFECE7D8);
    line(c, spin.x + 28, spin.y + 6, spin.x + 28, spin.y + 50, 1, 0x30000000),
        line(c, spin.x + 6, spin.y + 28, spin.x + 50, spin.y + 28, 1, 0x30000000);
    disc(c, spin.x + 28 + PO.sx * 26, spin.y + 28 + PO.sy * 26, 5, 0xFF2F7FE0);
    text_in(c, R(spin.x - 110, spin.y, 98, 56), A_RIGHT, F_MED, 11.5f, "Spin", 0xBBFFFFFF);
    view_end(u, &v);
}

static int p_save(char *b, int n) {
    if (PO.phase == ROLL || PO.phase == CUE) return 0;
    int o = snprintf(
        b, n, "%d %d %d %d %d", PO.turn_, PO.group[0], PO.group[1], PO.breaks, PO.phase == PLACE || PO.mine_first);
    for (int i = 0; i < 16; i++)
        o += snprintf(
            b + o, n - o, " %d %d", PO.t.d[i].on ? (int)lroundf(PO.t.d[i].x * 10) : -1, (int)lroundf(PO.t.d[i].y * 10));
    return o;
}
static bool p_load(char *b) {
    p_start();
    PO.turn_ = strtol(b, &b, 10) != 0, PO.group[0] = CLAMP(strtol(b, &b, 10), 0, 2),
    PO.group[1] = CLAMP(strtol(b, &b, 10), 0, 2), PO.breaks = strtol(b, &b, 10);
    bool hand = strtol(b, &b, 10);
    for (int i = 0; i < 16; i++) {
        int x = strtol(b, &b, 10), y = strtol(b, &b, 10);
        PO.t.d[i].on = x >= 0, PO.t.d[i].x = clampf(x / 10.0f, 0, 800), PO.t.d[i].y = clampf(y / 10.0f, 0, 400);
    }
    p_next(false, hand), PO.say = 0;
    return PO.t.d[8].on;
}

static void p_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox = c->ox * 3.2f - 300, c->oy = c->oy * 3.2f - 40, c->s /= 3.2f;
    fill(c, R(300, 40, 520, 330), 0xFF1F7F5C), haze(c, 560, 200, 260, 170, 0x30FFFFFF);
    float a = fmodf(t, 3), x = 360 + MIN(a, 0.6f) * 180;
    for (int k = 0, row = 0; row < 4; row++)
        for (int i = 0; i <= row; i++, k++) {
            static const int B[] = { 1, 10, 3, 5, 8, 14, 2, 13, 7, 9 };
            float px = 560 + row * 37, py = 200 + (i - row / 2.0f) * 43;
            disc(c, px + 5, py + 8, 21, 0x44000000), small_ball(c, px, py, 21, B[k]);
        }
    disc(c, x + 5, 208, 21, 0x44000000), ball3d(c, x, 200, 21, 0xFFECE7D8);
    line(c, 200, 262, x - 34, 210, 7, 0xFFD9A566);
    *c = o;
}

// ---- Carrom -----------------------------------------------------------------------------------------------
#define CF 540  // the field
enum { QUEEN = 19 };
static struct {
    struct table t;
    int phase, turn_, queen, cover;  // queen: 0 lies on the board, 1 and 2: has it; cover: who still has to cover it
    float wait, credit, say, at[2];
    bool drag;
    struct shot todo;
    char text[90];
} C;
static struct {
    struct table t;
    int side, level;
    bool queen;
    struct shot best;
} W;

static int c_kind(int i) { return i == QUEEN ? 3 : i < 1 ? 0 : i < 10 ? 1 : 2; }
static int c_left(const struct table *t, int k) {
    int n = 0;
    for (int i = 1; i < 19; i++) n += t->d[i].on && c_kind(i) == k;
    return n;
}
static void c_say(const char *s) { snprintf(C.text, sizeof(C.text), "%s", s), C.say = 3.5f; }

static void c_board(struct table *t) {
    memset(t, 0, sizeof(*t));
    t->n = 20, t->slow = 150, t->drag = 0.5f, t->knock = 0.9f, t->rim = 0.78f;
    t->x0 = t->y0 = 20, t->x1 = t->y1 = CF - 20;
    t_wall(t, 0, 0, CF, 0), t_wall(t, 0, CF, CF, CF), t_wall(t, 0, 0, 0, CF), t_wall(t, CF, 0, CF, CF);
    for (int i = 0; i < 4; i++)
        t->pocket[i][0] = i & 1 ? CF - 18 : 18, t->pocket[i][1] = i & 2 ? CF - 18 : 18, t->pocket[i][2] = 14.5f;
    t->npocket = 4;
}

static void c_start(void) {
    memset(&C, 0, sizeof(C));
    c_board(&C.t);
    float d = 24.2f, z = rndf(0, 1.05f);
    int w = 1, b = 10;
    for (int i = 0; i < 18; i++) {
        float a = z +
            (i < 6 ? i
                    : i < 12 ? i - 6
                             : i - 11.5f) *
                1.0471976f,
              l = i < 6 ? d
            : i < 12    ? 2 * d
                        : d * 1.7321f;
        int who = (i < 6 ? i & 1 : i >= 12) ? b++ : w++;
        C.t.d[who] = (struct puck){ .x = CF / 2 + cosf(a) * l, .y = CF / 2 + sinf(a) * l, .r = 12, .m = 1, .on = true };
    }
    C.t.d[QUEEN] = (struct puck){ .x = CF / 2, .y = CF / 2, .r = 12, .m = 1, .on = true };
    C.t.d[0] = (struct puck){ .x = CF / 2, .y = CF - 86, .r = 15.5f, .m = 2.8f, .on = true };
    C.at[0] = C.at[1] = CF / 2, games++;
    K.aim = -1.5708f, K.power = 0.8f, K.held = false, K.still = true;
    c_say(G.mode == 3 ? "White begins" : "You have the white ones, and begin");
}

static float c_line(int side) { return side ? 86 : CF - 86; }
static void c_home(int side) {  // the striker on its line, where nothing lies
    float x = C.at[side];
    for (int i = 0; i < 60 && !t_free(&C.t, x, c_line(side), x, c_line(side), 15.6f, 0, 0); i++)
        x = clampf(C.at[side] + (i & 1 ? 1 : -1) * (i / 2 + 1) * 6, 112, CF - 112);
    C.t.d[0].x = C.at[side] = x, C.t.d[0].y = c_line(side), C.t.d[0].on = true, C.t.d[0].vx = C.t.d[0].vy = 0;
}

static float c_try(const struct table *from, struct shot *s, int k, bool queen, int side) {
    struct table t = *from;
    t.d[0].x = s->x, t.d[0].y = c_line(side), t.d[0].on = true;
    t_shoot(&t, s->aim, s->v);
    float dt, time = 0, v = rndf(0, 2);
    while ((dt = t_step(&t)) > 0 && (time += dt) < 12) {}
    if (!t.d[0].on) v -= 160;
    for (int i = 0; i < t.nfell; i++)
        v += !t.fell[i] ? 0 : c_kind(t.fell[i]) == k ? 100 : c_kind(t.fell[i]) == 3 ? (queen ? 140 : -20) : -70;
    for (int i = 1; i < 19; i++)  // own ones that lie near a pocket are good
        if (t.d[i].on)
            for (int p = 0; p < 4; p++) {
                float d = hypotf(t.d[i].x - t.pocket[p][0], t.d[i].y - t.pocket[p][1]);
                if (d < 90) v += (90 - d) * (c_kind(i) == k ? 0.12f : -0.09f);
            }
    return v;
}

static void c_think(struct task *j) {
    (void)j;
    struct table *t = &W.t;
    int k = W.side + 1, n = 0;
    static struct shot list[600];
    float y = c_line(W.side);
    double end = now_s() + 1.2;
    struct shot best = { .x = CF / 2 + rndf(-60, 60), .v = 1300, .score = -1e9f };
    best.aim = atan2f(CF / 2 - y, CF / 2 - best.x);
    for (int i = 1; i < 20; i++) {
        if (!t->d[i].on || (c_kind(i) != k && !(i == QUEEN && W.queen))) continue;
        for (int p = 0; p < 4; p++) {
            float dx = t->pocket[p][0] - t->d[i].x, dy = t->pocket[p][1] - t->d[i].y, l = hypotf(dx, dy);
            if (l < 1) continue;
            dx /= l, dy /= l;
            float gx = t->d[i].x - dx * 27.5f, gy = t->d[i].y - dy * 27.5f;
            if (gx < 15 || gy < 15 || gx > CF - 15 || gy > CF - 15 ||
                !t_free(t, t->d[i].x, t->d[i].y, t->pocket[p][0], t->pocket[p][1], 11.5f, i, 0))
                continue;
            for (float x = 112; x <= CF - 112 && n < LEN(list); x += 22) {
                float ax = gx - x, ay = gy - y, m = hypotf(ax, ay), cut = (ax * dx + ay * dy) / (m + 1e-3f);
                if (cut < 0.3f || !t_free(t, x, y, x, y, 15.6f, 0, 0) || !t_free(t, x, y, gx, gy, 15, i, 0)) continue;
                float need = sqrtf(2 * t->slow * l) + t->drag * l, at = need / (cut * 1.4f);
                list[n++] = (struct shot){ .x = x,
                    .aim = atan2f(ay, ax),
                    .v = clampf((sqrtf(at * at + 2 * t->slow * m) + t->drag * m) * 1.25f + 60, 250, 1700),
                    .score = cut * 100 - (l + m) * 0.08f + (i == QUEEN) * 15 };
            }
        }
    }
    int look_ = W.level == 0 ? 8 : W.level == 1 ? 30 : 90;
    for (int i = 0; i < MIN(n, look_) && now_s() < end; i++) {
        for (int q = i + 1; q < n; q++)
            if (list[q].score > list[i].score) {
                struct shot x = list[q];
                list[q] = list[i], list[i] = x;
            }
        for (int q = 0; q < 2; q++) {
            struct shot s = list[i];
            s.v = MIN(s.v * (q ? 1.5f : 1), 1800), s.score = c_try(t, &s, k, W.queen, W.side);
            if (s.score > best.score) best = s;
        }
    }
    if (best.score < 60)
        for (int i = 0; i < 160 && now_s() < end; i++) {
            struct shot s = { .x = 112 + rnd(17) * 19.7f, .v = rndf(700, 1750) };
            int o = 1 + rnd(19);
            if (!t->d[o].on || !t_free(t, s.x, y, s.x, y, 15.6f, 0, 0)) continue;
            s.aim = atan2f(t->d[o].y - y + rndf(-14, 14), t->d[o].x - s.x + rndf(-14, 14)),
            s.score = c_try(t, &s, k, W.queen, W.side);
            if (s.score > best.score) best = s;
        }
    static const float MISS[] = { 0.024f, 0.010f, 0.0022f };
    best.aim += gauss() * MISS[W.level], best.v *= 1 + gauss() * 0.03f;
    W.best = best;
}

static void c_back(int i) {  // a piece comes back to the middle
    struct puck *p = &C.t.d[i];
    p->on = false;
    for (int k = 0; k < 400; k++) {
        float a = k * 2.4f, l = 2.4f * sqrtf(k) * 2;
        p->x = CF / 2 + cosf(a) * l, p->y = CF / 2 + sinf(a) * l;
        if (t_free(&C.t, p->x, p->y, p->x, p->y, 12.2f, 0, 0)) break;
    }
    p->vx = p->vy = 0, p->on = true;
}

static void c_after(void) {
    struct table *t = &C.t;
    int me = C.turn_, k = me + 1, own = 0;
    bool foul = !t->d[0].on, queen = false, more = false;
    for (int i = 0; i < t->nfell; i++) queen |= t->fell[i] == QUEEN, own += c_kind(t->fell[i]) == k;
    const char *who = G.mode == 3 ? (me ? "Black" : "White") : me ? "The computer" : "You";
    int had = 9 - c_left(t, k) - own;
    if (foul) {
        int back = 0;
        for (int i = 1; i < 19 && back < own + 1; i++)
            if (c_kind(i) == k && !t->d[i].on) c_back(i), back++;
        if (queen || C.cover == k) c_back(QUEEN), C.cover = 0;
        c_say(back ? sfmt("Foul: the striker fell, %d %s back", back, back == 1 ? "piece comes" : "pieces come")
                   : "Foul: the striker fell"),
            sfx(SFX_BAD);
    } else {
        if (queen) {
            if (own)
                C.queen = k, C.cover = 0, more = true,
                c_say(sfmt("%s %s the queen, and it is covered", who, me || G.mode == 3 ? "has" : "have")),
                sfx(SFX_LEVEL);
            else if (had || c_left(t, k) == 0)
                C.cover = k, more = true, c_say("The queen: now cover it with an own piece");
            else c_back(QUEEN), c_say("The queen only after a first own piece");
        } else if (C.cover == k) {
            C.cover = 0;
            if (own) C.queen = k, more = true, c_say("The queen is covered"), sfx(SFX_LEVEL);
            else c_back(QUEEN), c_say("Not covered: the queen comes back");
        } else more = own > 0;
        for (int s = 1; s < 3; s++)
            if (!c_left(t, s) && !C.queen && t->d[QUEEN].on) {  // the last one, but the queen still lies there
                for (int i = 1; i < 19; i++)
                    if (c_kind(i) == s) {
                        c_back(i);
                        break;
                    }
                more = false, c_say("The queen has to go first: one piece comes back");
            }
    }
    for (int s = 0; s < 2; s++) {
        int q = s ? 3 - k : k;
        if (c_left(t, q)) continue;
        int points = c_left(t, 3 - q) + (C.queen == q ? 3 : 0);
        const char *say_ = sfmt("%d %s.", points, points == 1 ? "point" : "points");
        if (G.mode == 3) game_end(true, q == 1 ? "White wins" : "Black wins", say_);
        else game_end(q == 1, q == 1 ? "You win" : "The computer wins", say_);
        return;
    }
    if (!more) C.turn_ = !me;
    c_home(C.turn_);
    C.phase = G.mode < 3 && C.turn_ ? THINK : AIM, C.wait = 0.4f, asked = 0;
    K.aim = C.turn_ ? 1.5708f : -1.5708f;
}

static void c_piece(struct canvas *c, float x, float y, float r, int k) {
    static const color COL[] = { 0xFFF3F0FF, 0xFFF4E4C2, 0xFF3A3238, 0xFFD8323E };
    color a = COL[k];
    disc(c, x + 2, y + 3, r, 0x44000000);
    p_begin(c), p_move(x + r, y), p_arc(x, y, r, r, 0, 6.2831853f), p_close(),
        p_fill_grad(LIGHTER(a, 0.18f), DARKER(a, 0.14f), x, y - r, x, y + r);
    ring(c, x, y, r * 0.97f, r * 0.08f, DARKER(a, 0.3f));
    ring(c, x, y, r * 0.66f, r * 0.09f, k == 2 ? LIGHTER(a, 0.22f) : DARKER(a, 0.18f)),
        ring(c, x, y, r * 0.36f, r * 0.08f, k == 2 ? LIGHTER(a, 0.18f) : DARKER(a, 0.14f));
    if (!k) {
        for (int i = 0; i < 6; i++)
            disc(c, x + cosf(i * 1.0472f) * r * 0.66f, y + sinf(i * 1.0472f) * r * 0.66f, r * 0.13f, 0xFF5A6AF0);
        disc(c, x, y, r * 0.2f, 0xFF5A6AF0);
    }
}

static void c_draw(struct canvas *c) {
    round_fill(c, R(-42, -36, CF + 84, CF + 82), 18, 0x55000000),
        round_grad(c, R(-40, -40, CF + 80, CF + 80), 16, 0xFF5A3018, 0xFF37190C),
        round_line(c, R(-38.5f, -38.5f, CF + 77, CF + 77), 15, 1.5f, 0x40FFD9A8);
    round_grad(c, R(-6, -6, CF + 12, CF + 12), 4, 0xFF241008, 0xFF3A1C0E);
    round_grad(c, R(0, 0, CF, CF), 0, 0xFFF0CF98, 0xFFE4BB7C);
    for (int i = 0; i < 24; i++) fill(c, R(0, i * 22.5f + i * 7 % 5, CF, 1), 0x0C6A3A10);
    color ink = 0xFF2A1A18, red = 0xFFC8303A;
    for (int k = 0; k < 4; k++) {
        float a = k * 1.5707963f, ca = cosf(a), sa = sinf(a);
#define AT(px, py) \
    CF / 2 + ((px) - CF / 2) * ca - ((py) - CF / 2) * sa, CF / 2 + ((px) - CF / 2) * sa + ((py) - CF / 2) * ca
        line(c, AT(112, 74), AT(CF - 112, 74), 2.2f, ink), line(c, AT(112, 98), AT(CF - 112, 98), 1.3f, ink);
        float e[4] = { AT(112, 86), AT(CF - 112, 86) };
        for (int i = 0; i < 2; i++)
            disc(c, e[i * 2], e[i * 2 + 1], 11, red), ring(c, e[i * 2], e[i * 2 + 1], 11.5f, 1.4f, ink);
        line(c, AT(52, 52), AT(150, 150), 1.4f, ink), ring(c, AT(156, 156), 9, 1.4f, ink);
        for (int i = -1; i < 2; i += 2)
            line(c, AT(52, 52), AT(52 + (i > 0 ? 11 : 3), 52 + (i > 0 ? 3 : 11)), 1.4f, ink);
#undef AT
    }
    ring(c, CF / 2, CF / 2, 63, 2, ink), ring(c, CF / 2, CF / 2, 58, 1, ink), disc(c, CF / 2, CF / 2, 12, red);
    for (int i = 0; i < 8; i++) {
        float a = i * 0.7854f;
        p_begin(c), p_move(CF / 2 + cosf(a) * 56, CF / 2 + sinf(a) * 56),
            p_line(CF / 2 + cosf(a + 0.2f) * 26, CF / 2 + sinf(a + 0.2f) * 26),
            p_line(CF / 2 + cosf(a - 0.2f) * 26, CF / 2 + sinf(a - 0.2f) * 26), p_close(),
            p_fill(i & 1 ? 0xAAC8303A : 0xAA2A1A18);
    }
    for (int i = 0; i < 4; i++)
        disc(c, C.t.pocket[i][0], C.t.pocket[i][1], 18, 0xFF160A06),
            ring(c, C.t.pocket[i][0], C.t.pocket[i][1], 18, 1.5f, 0xFF6A3A1C);
}

static void c_guide(struct canvas *c, float x, float y, float aim) {
    float dx = cosf(aim), dy = sinf(aim), far = 2000, more = G.mode == 0 ? 110 : G.mode == 2 ? 22 : 60;
    int hit = 0;
    for (int i = 1; i < 20; i++) {
        if (!C.t.d[i].on) continue;
        float ax = C.t.d[i].x - x, ay = C.t.d[i].y - y, along = ax * dx + ay * dy, off = fabsf(ax * dy - ay * dx);
        if (along <= 0 || off >= 27.5f) continue;
        float d = along - sqrtf(27.5f * 27.5f - off * off);
        if (d < far) far = MAX(d, 0), hit = i;
    }
    float w = 2000;
    if (dx) w = MIN(w, ((dx > 0 ? CF - 15.5f : 15.5f) - x) / dx);
    if (dy) w = MIN(w, ((dy > 0 ? CF - 15.5f : 15.5f) - y) / dy);
    if (w < far) far = w, hit = 0;
    float gx = x + dx * far, gy = y + dy * far;
    dashes(c, x + dx * 16, y + dy * 16, gx, gy, 1.6f, 0xCC3A2A6E), ring(c, gx, gy, 15.5f, 1.4f, 0xAA3A2A6E);
    if (!hit) return;
    float nx = (C.t.d[hit].x - gx) / 27.5f, ny = (C.t.d[hit].y - gy) / 27.5f, full = nx * dx + ny * dy;
    line(c, C.t.d[hit].x, C.t.d[hit].y, C.t.d[hit].x + nx * (12 + more * full), C.t.d[hit].y + ny * (12 + more * full),
        2, 0xDD3A2A6E);
}

static void c_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF2B2622, 0xFF161210);
    struct view v = view_begin(u, r, 960, 640);
    struct canvas *c = u->c;
    c->ox += 210, c->oy += 50, VX -= 210, VY -= 50;
    struct puck *s = &C.t.d[0];
    bool robot = G.mode < 3 && C.turn_;
    C.say -= G.dt;
    if (!robot && !G.over && C.phase == AIM && G.dt > 0) {
        float x = s->x;
        if (VCLICK && hypotf(VX - s->x, VY - s->y) < 20) C.drag = true;
        if (!u->down) C.drag = false;
        if (C.drag) x = VX;
        x += (game_down(u, 'D', 0) - game_down(u, 'A', 0)) * 190 * G.dt - wheel_steps(u, 20) * 6.0f;
        x = clampf(x, 112, CF - 112);
        if (x != s->x && t_free(&C.t, x, s->y, x, s->y, 15.6f, 0, 0)) s->x = C.at[C.turn_] = x;
        if (C.drag) K.held = false;
        else if (aims(u, s->x, s->y)) {
            t_shoot(&C.t, K.aim, 80 + K.power * K.power * 1800);
            C.phase = ROLL, C.credit = 0, blip(W_TRI, 500, 260, 0.05f, 0.35f);
        }
    }
    if (C.phase == THINK && !G.over && G.dt > 0) {
        if (!thinks && asked != games)
            W.t = C.t, W.side = C.turn_, W.level = CLAMP(G.mode, 0, 2),
            W.queen = C.t.d[QUEEN].on && (c_left(&C.t, 2) < 9), thinks = true, asked = games,
            task_start(&job, c_think, p_thought, NULL);
        else if (!thinks && (C.wait -= G.dt) < 0) C.todo = W.best, C.phase = CUE, C.wait = 0.9f, asked = 0;
    }
    if (C.phase == CUE && G.dt > 0) {
        s->x += (C.todo.x - s->x) * MIN(1, G.dt * 9);
        if ((C.wait -= G.dt) <= 0)
            s->x = C.at[C.turn_] = C.todo.x, t_shoot(&C.t, C.todo.aim, C.todo.v), C.phase = ROLL, C.credit = 0,
            blip(W_TRI, 500, 260, 0.05f, 0.35f);
    }
    if (C.phase == ROLL && G.dt > 0) {
        C.credit = MIN(C.credit + G.dt, 0.1f);
        int was = C.t.nfell;
        float a;
        while (C.credit > 0) {
            if ((a = t_step(&C.t)) <= 0) {
                C.credit = 0, was = 99, c_after();
                break;
            }
            C.credit -= a;
        }
        if (C.t.nfell > was) sfx(SFX_DROP);
        t_noise(&C.t, 0.7f);
    }
    c_draw(c);
    if (C.phase == AIM && !robot && !G.over) c_guide(c, s->x, s->y, K.aim);
    for (int i = 1; i < 20; i++)
        if (C.t.d[i].on) c_piece(c, C.t.d[i].x, C.t.d[i].y, 12, c_kind(i));
    if (s->on) c_piece(c, s->x, s->y, 15.5f, 0);
    if (C.phase == AIM && !robot && !G.over) {
        ring(c, s->x, s->y, 19 + sinf(G.t * 4), 1.5f, 0x995A6AF0);
        if (K.held)
            line(c, s->x, s->y, s->x - cosf(K.aim) * K.pull * 90, s->y - sinf(K.aim) * K.pull * 90, 5, 0xAA5A6AF0);
    }
    for (int k = 0; k < 2; k++) {  // the players, with what they have taken
        float x = k ? CF + 56 : -196, y = k ? 0 : CF - 200;
        bool on = C.turn_ == k && !G.over;
        round_fill(c, R(x, y, 140, 200), 14, on ? 0x2EFFFFFF : 0x12FFFFFF);
        if (on) round_line(c, R(x, y, 140, 200), 14, 1.5f, 0xFFFFE07A);
        text_in(c, R(x + 14, y + 10, 112, 22), 0, F_BOLD, 14.5f,
            G.mode == 3 ? (k ? "Black" : "White")
                : k     ? "Computer"
                        : "You",
            0xFFFFFFFF);
        int left = c_left(&C.t, k + 1);
        text_in(c, R(x + 14, y + 32, 112, 18), 0, F_REG, 12, sfmt("%d left", left), 0xAAFFFFFF);
        for (int i = 0; i < 9 - left; i++) c_piece(c, x + 28 + i % 3 * 32, y + 76 + i / 3 * 32, 12, k + 1);
        if (C.queen == k + 1 || C.cover == k + 1) c_piece(c, x + 122, y + 26, 11, 3);
    }
    text_wrap(c, R(-196, 0, 140, 160), 0, F_MED, 14,
        C.say > 0            ? C.text
            : G.over         ? ""
            : robot          ? "The computer aims …"
            : C.phase == AIM ? "Drag the striker to its place, aim, pull back and let go"
                             : "",
        0xEEFFFFFF);
    power_bar(c, R(CF + 56, CF - 20, 140, 14));
    view_end(u, &v);
}

static int c_save(char *b, int n) {
    if (C.phase == ROLL || C.phase == CUE) return 0;
    int o = snprintf(b, n, "%d %d %d", C.turn_, C.queen, C.cover);
    for (int i = 1; i < 20; i++)
        o += snprintf(
            b + o, n - o, " %d %d", C.t.d[i].on ? (int)lroundf(C.t.d[i].x * 10) : -1, (int)lroundf(C.t.d[i].y * 10));
    return o;
}
static bool c_load(char *b) {
    c_start();
    C.turn_ = strtol(b, &b, 10) != 0, C.queen = CLAMP(strtol(b, &b, 10), 0, 2),
    C.cover = CLAMP(strtol(b, &b, 10), 0, 2);
    for (int i = 1; i < 20; i++) {
        int x = strtol(b, &b, 10), y = strtol(b, &b, 10);
        C.t.d[i].on = x >= 0, C.t.d[i].x = clampf(x / 10.0f, 0, CF), C.t.d[i].y = clampf(y / 10.0f, 0, CF);
    }
    c_home(C.turn_), C.phase = G.mode < 3 && C.turn_ ? THINK : AIM, asked = 0, C.say = 0;
    return c_left(&C.t, 1) && c_left(&C.t, 2);
}

static void c_tile(struct canvas *c, float t) {
    round_grad(c, R(0, 0, 160, 100), 0, 0xFFF0CF98, 0xFFE4BB7C);
    ring(c, 80, 50, 34, 1.4f, 0xFF2A1A18), line(c, 0, 92, 160, 92, 1.4f, 0xFF2A1A18);
    disc(c, 8, 8, 13, 0xFF160A06), disc(c, 152, 8, 13, 0xFF160A06);
    float k = fmodf(t, 2.4f), go = clampf(k - 0.4f, 0, 1);
    for (int i = 0; i < 6; i++) c_piece(c, 80 + cosf(i * 1.0472f) * 18, 48 + sinf(i * 1.0472f) * 18, 8.6f, 1 + (i & 1));
    c_piece(c, 80, 48, 8.6f, 3),
        c_piece(c, 112 + (go < 0.4f ? 0 : (go - 0.4f) * 40), 34 - (go < 0.4f ? 0 : (go - 0.4f) * 30), 8.6f, 1);
    c_piece(c, 60 + MIN(go, 0.4f) * 95, 86 - MIN(go, 0.4f) * 98, 11, 0);
}

// ---- Mini Golf ----------------------------------------------------------------------------------------------
// T the start, H the hole, O the edge, I an island, B a round post, S sand, W water, L a slope (x y w h, and its pull),
// M a bar that turns (x y length turns/s), V a block that slides (x y w h, how far, seconds), P par
static const char *const HOLES[] = {
    "Straight Ahead|P2 T190 330 H760 330 O4 120 250 840 250 840 410 120 410",
    "Round the Corner|P2 T165 490 H730 160 O7 100 420 660 420 660 90 800 90 800 490 730 560 100 560",
    "Two Hedges|P3 T170 330 H790 330 O4 100 180 860 180 860 480 100 480 I4 330 180 366 180 366 370 330 370 I4 570 290 606 290 606 480 570 480",
    "The Beach|P3 T170 330 H770 330 O4 100 170 860 170 860 490 100 490 S420 220 250 220 B370 330 22 B720 240 16 B720 420 16",
    "The Gate|P3 T170 330 H790 330 O12 100 220 430 220 430 280 530 280 530 220 860 220 860 440 530 440 530 380 430 380 430 440 100 440 V462 280 36 100 0 -100 2.6",
    "Between the Ponds|P3 T170 330 H790 330 O4 100 170 860 170 860 490 100 490 W300 170 300 120 W300 370 300 120 B680 330 18",
    "Pinball|P3 T170 500 H790 160 O6 100 420 300 100 860 100 860 420 700 560 100 560 B360 420 22 B470 300 22 B560 430 22 B640 230 22 B720 340 22 B420 190 18 B560 160 16",
    "Up the Hill|P3 T170 330 H770 330 O4 100 200 860 200 860 460 100 460 L380 200 200 260 -330 0 I4 640 200 664 200 664 290 640 290 I4 640 370 664 370 664 460 640 460",
    "The Long Way Back|P4 T160 190 H160 470 O12 100 120 720 120 820 170 870 260 870 400 820 490 720 540 100 540 100 400 640 400 640 270 100 270",
    "Carousel|P3 T170 330 H790 330 O12 100 260 260 260 330 120 630 120 700 260 860 260 860 400 700 400 630 540 330 540 260 400 100 400 M480 330 130 0.16",
    "Side Wind|P4 T160 480 H800 180 O8 100 400 420 400 420 100 860 100 860 260 560 260 560 560 100 560 L420 260 140 140 170 0 W540 420 20 140 B700 140 14 S610 100 70 80",
    "The Castle|P4 T150 330 H730 330 O4 90 100 870 100 870 560 90 560 I4 560 180 880 180 880 204 560 204 I4 560 456 880 456 880 480 560 480 I4 560 204 584 204 584 290 560 290 I4 560 370 584 370 584 456 560 456 V562 290 20 80 0 80 3 S420 270 90 120 B300 210 20 B300 450 20 W380 100 130 90 W380 470 130 90",
};
enum { NHOLE = LEN(HOLES) };
static struct {
    struct table t;
    char name[32];
    float tx, ty, hx, hy;
    int par, n, strokes, done[NHOLE];
    int nout, nisle, isle[8];  // the corners of the edge, and of every island
    float out[16][2], in[40][2], sand[4][4], water[4][4], hill[4][6], post[10][3], bar[3][4], block[3][7];
    int nsand, nwater, nhill, npost, nbar, nblock, still;  // still: walls that do not move
    float time, credit, wait, lx, ly, fall, sink;
    bool rolls, in_hole;
} F;

static float num(const char **s) {
    char *e;
    float v = strtof(*s, &e);
    return *s = e, v;
}

static void g_ring(float (*p)[2], int n) {
    for (int i = 0; i < n; i++) t_wall(&F.t, p[i][0], p[i][1], p[(i + 1) % n][0], p[(i + 1) % n][1]);
}

static void g_hole(int n) {
    int done[NHOLE];
    memcpy(done, F.done, sizeof(done)), memset(&F, 0, sizeof(F)), memcpy(F.done, done, sizeof(done));
    F.n = n, F.t.n = 1, F.t.slow = 95, F.t.drag = 0.55f, F.t.rim = 0.78f, F.t.x0 = 9999;
    const char *s = strchr(HOLES[n], '|');
    snprintf(F.name, sizeof(F.name), "%.*s", (int)(s - HOLES[n]), HOLES[n]);
    int corner = 0;
    for (s++; *s;) {
        char c = *s++;
        if (c == ' ') continue;
        if (c == 'P') F.par = num(&s);
        else if (c == 'T') F.tx = num(&s), F.ty = num(&s);
        else if (c == 'H') F.hx = num(&s), F.hy = num(&s);
        else if (c == 'O') {
            F.nout = num(&s);
            for (int i = 0; i < F.nout; i++) F.out[i][0] = num(&s), F.out[i][1] = num(&s);
            g_ring(F.out, F.nout);
        } else if (c == 'I') {
            int k = num(&s);
            for (int i = 0; i < k; i++) F.in[corner + i][0] = num(&s), F.in[corner + i][1] = num(&s);
            g_ring(F.in + corner, k), F.isle[F.nisle++] = k, corner += k;
        } else if (c == 'B') {
            float *b = F.post[F.npost++];
            for (int i = 0; i < 3; i++) b[i] = num(&s);
            for (int i = 0; i < 12; i++)
                t_wall(&F.t, b[0] + cosf(i * 0.5236f) * b[2], b[1] + sinf(i * 0.5236f) * b[2],
                    b[0] + cosf(i * 0.5236f + 0.5236f) * b[2], b[1] + sinf(i * 0.5236f + 0.5236f) * b[2]);
        } else {
            float *b = c == 'S' ? F.sand[F.nsand++]
                : c == 'W'      ? F.water[F.nwater++]
                : c == 'L'      ? F.hill[F.nhill++]
                : c == 'M'      ? F.bar[F.nbar++]
                                : F.block[F.nblock++];
            for (int i = 0; i < (c == 'L' ? 6 : c == 'V' ? 7 : 4); i++) b[i] = num(&s);
        }
    }
    F.still = F.t.nwall;
    F.t.d[0] = (struct puck){ .x = F.tx, .y = F.ty, .r = 7.5f, .m = 1, .on = true };
    F.lx = F.tx, F.ly = F.ty;
    K.aim = atan2f(F.hy - F.ty, F.hx - F.tx), K.power = 0.4f, K.held = false, K.still = true;
}

static void g_start(void) {
    memset(F.done, 0, sizeof(F.done));
    g_hole(0);
}

static void g_move(float time) {  // walls that move, where they are at this time
    F.t.nwall = F.still;
    for (int i = 0; i < F.nbar; i++) {
        float *b = F.bar[i], a = time * b[3] * 6.2831853f;
        for (int k = 0; k < 2; k++) {
            float ca = cosf(a + k * 1.5708f), sa = sinf(a + k * 1.5708f);
            for (int s = -1; s < 2; s += 2)
                F.t.wall[F.t.nwall++] = (struct wall){ b[0] - ca * b[2] - sa * 5 * s, b[1] - sa * b[2] + ca * 5 * s,
                    b[0] + ca * b[2] - sa * 5 * s, b[1] + sa * b[2] + ca * 5 * s, b[0], b[1], b[3] * 6.2831853f, 0, 0 };
        }
    }
    for (int i = 0; i < F.nblock; i++) {
        float *b = F.block[i], a = time * 6.2831853f / b[6], k = 0.5f - 0.5f * cosf(a),
              v = 0.5f * sinf(a) * 6.2831853f / b[6], x = b[0] + b[4] * k, y = b[1] + b[5] * k;
        float q[5][2] = { { x, y }, { x + b[2], y }, { x + b[2], y + b[3] }, { x, y + b[3] }, { x, y } };
        for (int e = 0; e < 4; e++)
            F.t.wall[F.t.nwall++] =
                (struct wall){ q[e][0], q[e][1], q[e + 1][0], q[e + 1][1], 0, 0, 0, b[4] * v, b[5] * v };
    }
}

static bool g_inside(float x, float y, float more);
static bool g_in(float (*z)[4], int n, float x, float y) {
    for (int i = 0; i < n; i++)
        if (x > z[i][0] && y > z[i][1] && x < z[i][0] + z[i][2] && y < z[i][1] + z[i][3]) return true;
    return false;
}

static int g_step(float *time) {  // 0 rests, 1 rolls, 2 in the hole, 3 in the water
    struct puck *p = &F.t.d[0];
    bool sand = g_in(F.sand, F.nsand, p->x, p->y);
    float ax = 0, ay = 0;
    for (int i = 0; i < F.nhill; i++) {
        float *h = F.hill[i];
        if (p->x > h[0] && p->y > h[1] && p->x < h[0] + h[2] && p->y < h[1] + h[3]) ax += h[4], ay += h[5];
    }
    F.t.slow = sand ? 420 : 95;
    if ((ax || ay) && !p->vx && !p->vy) p->vx = ax * 0.02f, p->vy = ay * 0.02f;
    if (F.nbar + F.nblock) g_move(*time);
    float dt = t_step(&F.t);
    if (!dt) return 0;
    *time += dt;
    p->vx += ax * dt, p->vy += ay * dt;
    for (int i = 0; i < F.nblock; i++) {  // a gate that closes on the ball puts it out at the nearer side
        float *b = F.block[i], k = 0.5f - 0.5f * cosf(*time * 6.2831853f / b[6]), x = b[0] + b[4] * k,
              y = b[1] + b[5] * k;
        if (p->x < x - 3 || p->x > x + b[2] + 3 || p->y < y - 3 || p->y > y + b[3] + 3) {
            if (g_inside(p->x, p->y, 0)) continue;
            p->y = clampf(p->y, y + p->r, y + b[3] - p->r);
        }
        bool left = p->x < x + b[2] / 2;
        p->x = left ? x - p->r - 0.5f : x + b[2] + p->r + 0.5f, p->vx = left ? -50 : 50, p->vy = 0;
    }
    float dx = p->x - F.hx, dy = p->y - F.hy, d = hypotf(dx, dy), v = hypotf(p->vx, p->vy);
    if (d < 11 && v < 430) return 2;
    if (d < 13)
        p->vx -= dx / 13 * 1500 * dt, p->vy -= dy / 13 * 1500 * dt;  // over the edge of the hole: it bends the way
    if (g_in(F.water, F.nwater, p->x, p->y)) return 3;
    return 1;
}

static void g_poly(struct canvas *c, float (*p)[2], int n, float dx, float dy) {
    p_begin(c);
    for (int i = 0; i < n; i++) i ? p_line(p[i][0] + dx, p[i][1] + dy) : p_move(p[i][0] + dx, p[i][1] + dy);
    p_close();
}

static void tree(struct canvas *c, float x, float y, float r, int k) {
    disc(c, x + 6, y + 8, r, 0x30000000);
    disc(c, x, y, r, k & 1 ? 0xFF2D7A4A : 0xFF266B40),
        disc(c, x - r * 0.18f, y - r * 0.2f, r * 0.74f, k & 1 ? 0xFF3A8F58 : 0xFF317F4C),
        disc(c, x - r * 0.3f, y - r * 0.34f, r * 0.42f, k & 1 ? 0xFF4DA56B : 0xFF429460);
}

static bool g_inside(float x, float y, float more) {  // on the course, or near it
    bool in = false;
    float near_ = 1e9f;
    for (int i = 0, j = F.nout - 1; i < F.nout; j = i++) {
        float *a = F.out[i], *b = F.out[j], dx = b[0] - a[0], dy = b[1] - a[1],
              k = clampf(((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy), 0, 1);
        if ((a[1] > y) != (b[1] > y) && x < dx * (y - a[1]) / dy + a[0]) in = !in;
        near_ = MIN(near_, hypotf(x - a[0] - dx * k, y - a[1] - dy * k));
    }
    return in || near_ < more;
}

static void g_course(struct canvas *c, float t) {
    srand(F.n * 77 + 5);
    for (int i = 0; i < 90; i++) {
        float x = rand() % 960, y = rand() % 640, s = 15 + rand() % 22;
        if (!g_inside(x, y, s + 20))
            i % 3 ? tree(c, x, y, s, i)
                  : (disc(c, x, y, 3, 0xFFF7D35A), disc(c, x + 9, y + 5, 2.6f, 0xFFF58AB0),
                        disc(c, x - 7, y + 8, 2.6f, 0xFFFFFFFF));
    }
    g_poly(c, F.out, F.nout, 5, 9), p_stroke(18, 0x40000000);
    g_poly(c, F.out, F.nout, 0, 0), p_stroke(17, 0xFF8A5A34);
    g_poly(c, F.out, F.nout, 0, -1.5f), p_stroke(12, 0xFFB87E4C);
    g_poly(c, F.out, F.nout, 0, 0), p_fill(0xFF63BE6A);
    float x0 = 999, y0 = 999, x1 = 0, y1 = 0;
    for (int i = 0; i < F.nout; i++)
        x0 = MIN(x0, F.out[i][0]), y0 = MIN(y0, F.out[i][1]), x1 = MAX(x1, F.out[i][0]), y1 = MAX(y1, F.out[i][1]);
    for (float x = x0; x < x1; x += 80) {  // mown in stripes
        struct box old = clip_to(c, R(x, y0, 40, y1 - y0));
        g_poly(c, F.out, F.nout, 0, 0), p_fill(0x18FFFFFF), c->clip = old;
    }
    for (int i = 0; i < F.nhill; i++) {
        float *h = F.hill[i];
        round_grad(c, R(h[0], h[1], h[2], h[3]), 0, 0x30FFFFFF, 0x30000000);
        float a = atan2f(h[5], h[4]);
        for (int k = 0; k < 24; k++) {
            float px = h[0] + 25 + k % 4 * (h[2] - 50) / 3, py = h[1] + 25 + k / 4 * (h[3] - 50) / 5,
                  go = fmodf(t * 26 + k * 7, 24) - 12;
            px += cosf(a) * go, py += sinf(a) * go;
            for (int s = -1; s < 2; s += 2)
                line(c, px, py, px - cosf(a + s * 0.7f) * 9, py - sinf(a + s * 0.7f) * 9, 2.2f,
                    alpha(0xFFFFFFFF, 0.5f - fabsf(go) / 30));
        }
    }
    for (int i = 0; i < F.nsand; i++) {
        struct rect q = R(F.sand[i][0], F.sand[i][1], F.sand[i][2], F.sand[i][3]);
        round_fill(c, q, 26, 0xFFD9BC7C), round_fill(c, inset(q, 5), 22, 0xFFEBD39A);
        for (int k = 0; k < 30; k++)
            disc(c, q.x + 14 + k * 37 % (int)(q.w - 28), q.y + 14 + k * 53 % (int)(q.h - 28), 1.4f, 0x55A8874A);
    }
    for (int i = 0; i < F.nwater; i++) {
        struct rect q = R(F.water[i][0], F.water[i][1], F.water[i][2], F.water[i][3]);
        round_fill(c, q, 18, 0xFF2F8FC0), round_grad(c, inset(q, 4), 15, 0xFF5CC0E8, 0xFF3A9ED0);
        struct box old = clip_to(c, q);
        for (int k = 0; k < 7; k++) {
            float wx = q.x + 20 + k * 61 % (int)MAX(q.w - 40, 1),
                  wy = q.y + 16 + k * 37 % (int)MAX(q.h - 30, 1) + 2 * sinf(t * 1.6f + k);
            p_begin(c), p_move(wx, wy), p_quad(wx + 7, wy - 5, wx + 14, wy), p_quad(wx + 21, wy + 5, wx + 28, wy),
                p_stroke(1.8f, 0x70FFFFFF);
        }
        c->clip = old;
    }
    for (int i = 0, at = 0; i < F.nisle; at += F.isle[i++]) {
        g_poly(c, F.in + at, F.isle[i], 4, 7), p_fill(0x38000000), g_poly(c, F.in + at, F.isle[i], 0, 0),
            p_fill(0xFFB87E4C), p_stroke(3, 0xFF8A5A34);
    }
    for (int i = 0; i < F.npost; i++)
        disc(c, F.post[i][0] + 4, F.post[i][1] + 7, F.post[i][2], 0x38000000),
            disc(c, F.post[i][0], F.post[i][1], F.post[i][2], 0xFFE5495A),
            disc(c, F.post[i][0], F.post[i][1], F.post[i][2] * 0.68f, 0xFFFFFFFF),
            disc(c, F.post[i][0], F.post[i][1], F.post[i][2] * 0.36f, 0xFFE5495A);
    disc(c, F.tx, F.ty, 13, 0x30FFFFFF), ring(c, F.tx, F.ty, 13, 1.5f, 0x70FFFFFF);
    disc(c, F.hx, F.hy, 13, 0xFF3F8A48), disc(c, F.hx, F.hy, 12, 0xFF14281A), p_begin(c),
        p_arc(F.hx, F.hy, 11.5f, 11.5f, 0.2f, 2.9f), p_stroke(1.6f, 0xCCFFFFFF);
}

static void g_over(struct canvas *c, float t) {  // what stands above the ball: bars, blocks, the flag
    for (int i = 0; i < F.nbar; i++) {
        float *b = F.bar[i], a = F.time * b[3] * 6.2831853f;
        for (int s = 0; s < 2; s++)
            for (int k = 0; k < 2; k++) {
                float ca = cosf(a + k * 1.5708f) * b[2], sa = sinf(a + k * 1.5708f) * b[2], o = s ? 0 : 6;
                line(c, b[0] - ca + o, b[1] - sa + o * 1.4f, b[0] + ca + o, b[1] + sa + o * 1.4f, 10,
                    s ? 0xFFF4F6FA : 0x38000000);
                if (s)
                    for (int m = -3; m < 4; m += 2)
                        line(c, b[0] + ca * (m - 0.5f) / 4, b[1] + sa * (m - 0.5f) / 4, b[0] + ca * (m + 0.3f) / 4,
                            b[1] + sa * (m + 0.3f) / 4, 10, 0xFFE5495A);
            }
        disc(c, b[0], b[1], 14, 0xFF8A5A34), disc(c, b[0], b[1], 8, 0xFFF7D35A);
    }
    for (int i = 0; i < F.nblock; i++) {
        float *b = F.block[i], k = 0.5f - 0.5f * cosf(F.time * 6.2831853f / b[6]);
        struct rect q = R(b[0] + b[4] * k, b[1] + b[5] * k, b[2], b[3]);
        round_fill(c, R(q.x + 4, q.y + 6, q.w, q.h), 5, 0x38000000), round_grad(c, q, 5, 0xFF9A7BE8, 0xFF6A4AC8),
            round_line(c, inset(q, 2), 4, 1.5f, 0x66FFFFFF);
    }
    float up = clampf(1 - hypotf(F.t.d[0].x - F.hx, F.t.d[0].y - F.hy) / 60, 0, 1) * 26, w = sinf(t * 3) * 3;
    line(c, F.hx, F.hy - up, F.hx, F.hy - 62 - up, 2.6f, 0xFFF4F6FA);
    p_begin(c), p_move(F.hx + 1, F.hy - 62 - up), p_quad(F.hx + 18, F.hy - 60 - up + w, F.hx + 36, F.hy - 50 - up),
        p_quad(F.hx + 18, F.hy - 44 - up + w, F.hx + 1, F.hy - 40 - up), p_close(), p_fill(0xFFE5394A);
}

static int g_total(void) {
    int n = 0;
    for (int i = 0; i < NHOLE; i++) n += F.done[i];
    return n;
}

static void g_ready(void) {
    int d = F.strokes - F.par;
    const char *s = F.strokes == 1 ? "Hole in one!"
        : d < -1                   ? "Eagle!"
        : d < 0                    ? "Birdie!"
        : d == 0                   ? "Par"
        : d == 1                   ? "One over par"
                                   : sfmt("%d over par", d);
    F.in_hole = true, F.wait = 1.9f, F.done[F.n] = F.strokes, G.score = g_total();
    bits_pop(F.hx, F.hy - 80, s, 0xFFFFFFFF), sfx(d <= 0 ? SFX_WIN : SFX_COIN);
    if (d < 1) bits(F.hx, F.hy, 40, 240, 6, 1.2f, 0xFFFFE07A);
}

static void g_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF4C9F5E, 0xFF3A8550);
    struct view v = view_begin(u, r, 960, 640);
    struct canvas *c = u->c;
    c->clip = v.c.clip;
    struct puck *p = &F.t.d[0];
    if (G.dt > 0) {
        if (!F.rolls) F.time += G.dt, g_move(F.time);
        if (F.in_hole) {
            F.sink = MIN(1, F.sink + G.dt * 4);
            if ((F.wait -= G.dt) <= 0) {
                if (F.n + 1 < NHOLE) g_hole(F.n + 1);
                else {
                    int par = 0;
                    for (int i = 0; i < NHOLE; i++) par += strtol(strchr(HOLES[i], '|') + 2, NULL, 10);
                    game_end(true, "The round is over", sfmt("%d strokes, par is %d.", g_total(), par));
                    return view_end(u, &v);
                }
            }
        } else if (F.fall > 0) {
            if ((F.fall -= G.dt) <= 0) p->x = F.lx, p->y = F.ly, p->vx = p->vy = 0, F.rolls = false;
        } else if (F.rolls) {
            F.credit = MIN(F.credit + G.dt, 0.1f);
            while (F.credit > 0) {
                float was = F.time;
                int s = g_step(&F.time);
                F.credit -= MAX(F.time - was, 0.001f);
                if (s == 1) continue;
                if (s == 0) F.rolls = false;
                else if (s == 2) F.rolls = false, g_ready();
                else
                    F.fall = 0.9f, F.strokes++, sfx(SFX_BAD), bits(p->x, p->y, 24, 120, 5, 0.7f, 0xFFD8F2FF),
                    bits_pop(p->x, p->y - 20, "Water: one more", 0xFFFFFFFF);
                break;
            }
            t_noise(&F.t, 0.6f);
            if (!F.rolls && !F.in_hole && F.strokes >= 10)
                F.in_hole = true, F.wait = 1.6f, F.done[F.n] = 10, G.score = g_total(),
                bits_pop(p->x, p->y - 30, "On to the next one", 0xFFFFFFFF);
        } else {
            for (int w = F.still; w < F.t.nwall && !F.rolls;
                w++) {  // something that moves pushes a ball that lies there
                struct wall *q = &F.t.wall[w];
                float dx = q->x1 - q->x0, dy = q->y1 - q->y0,
                      k = clampf(((p->x - q->x0) * dx + (p->y - q->y0) * dy) / (dx * dx + dy * dy), 0, 1);
                if (hypotf(p->x - q->x0 - dx * k, p->y - q->y0 - dy * k) < p->r)
                    p->vx = q->vx - q->w * (p->y - q->cy) + 4, p->vy = q->vy + q->w * (p->x - q->cx), F.rolls = true,
                    F.credit = 0;
            }
            if (!F.rolls && aims(u, p->x, p->y))
                F.lx = p->x, F.ly = p->y, t_shoot(&F.t, K.aim, 40 + K.power * 1010), F.rolls = true, F.credit = 0,
                F.strokes++, G.score = g_total() + F.strokes, blip(W_TRI, 700, 380, 0.05f, 0.3f);
        }
    }
    g_course(c, G.t);
    if (F.fall <= 0) {
        float q = 7.5f * (1 - F.sink * 0.45f), x = F.in_hole && F.sink > 0 ? lerpf(p->x, F.hx, F.sink) : p->x,
              y = F.in_hole && F.sink > 0 ? lerpf(p->y, F.hy, F.sink) : p->y;
        if (!F.in_hole) disc(c, x + 2.5f, y + 4, q, 0x44000000);
        if (F.sink < 1) ball3d(c, x, y, q, 0xFFF6F6F2);
        if (!F.rolls && !F.in_hole && !G.over) {
            float l = 30 + (K.held ? K.pull : K.power) * 130, ax = cosf(K.aim), ay = sinf(K.aim);
            dashes(c, x + ax * 12, y + ay * 12, x + ax * l, y + ay * l, 2.6f, 0xEEFFFFFF);
            for (int s = -1; s < 2; s += 2)
                line(c, x + ax * l, y + ay * l, x + ax * l - cosf(K.aim + s * 0.6f) * 11,
                    y + ay * l - sinf(K.aim + s * 0.6f) * 11, 2.6f, 0xEEFFFFFF);
        }
    }
    g_over(c, G.t);
    bits_draw(c, 160);
    round_fill(c, R(20, 14, 300, 54), 14, 0xD01B4029), round_fill(c, R(720, 14, 220, 54), 14, 0xD01B4029);
    text_in(c, R(36, 18, 270, 24), 0, F_BOLD, 15.5f, sfmt("%d  %s", F.n + 1, F.name), 0xFFFFFFFF),
        text_in(c, R(36, 40, 270, 22), 0, F_REG, 12.5f,
            sfmt("Par %d, stroke %d", F.par, F.strokes + (!F.rolls && !F.in_hole)), 0xCCFFFFFF);
    power_bar(c, R(736, 42, 188, 14));
    float bw = 34, bx = 480 - NHOLE * bw / 2;  // the card
    round_fill(c, R(bx - 8, 584, NHOLE * bw + 16, 46), 12, 0xD01B4029);
    for (int i = 0; i < NHOLE; i++) {
        if (i == F.n) round_fill(c, R(bx + i * bw + 1, 587, bw - 2, 40), 8, 0x55FFFFFF);
        text_in(c, R(bx + i * bw, 588, bw, 16), A_CENTER, F_REG, 10.5f, sfmt("%d", i + 1), 0xAAFFFFFF);
        text_in(c, R(bx + i * bw, 603, bw, 22), A_CENTER, F_BOLD, 14,
            F.done[i]      ? sfmt("%d", F.done[i])
                : i == F.n ? "…"
                           : "–",
            0xFFFFFFFF);
    }
    view_end(u, &v);
}

static int g_save(char *b, int n) {
    int o = snprintf(
        b, n, "%d %d %d %d", F.n, F.strokes, (int)(F.rolls ? F.lx : F.t.d[0].x), (int)(F.rolls ? F.ly : F.t.d[0].y));
    for (int i = 0; i < NHOLE; i++) o += snprintf(b + o, n - o, " %d", F.done[i]);
    return F.in_hole ? 0 : o;
}
static bool g_load(char *b) {
    int n = CLAMP(strtol(b, &b, 10), 0, NHOLE - 1), s = strtol(b, &b, 10), x = strtol(b, &b, 10), y = strtol(b, &b, 10);
    for (int i = 0; i < NHOLE; i++) F.done[i] = CLAMP(strtol(b, &b, 10), 0, 10);
    g_hole(n), F.strokes = CLAMP(s, 0, 9);
    if (!g_inside(x, y, 0)) return true;
    F.t.d[0].x = x, F.t.d[0].y = y, G.score = g_total() + F.strokes;
    return true;
}

static void g_tile(struct canvas *c, float t) {
    fill(c, R(0, 0, 160, 100), 0xFF4C9F5E);
    tree(c, 14, 12, 13, 0), tree(c, 150, 90, 15, 1), tree(c, 38, 4, 10, 1);
    round_fill(c, R(16, 32, 150, 50), 8, 0xFF8A5A34), round_fill(c, R(21, 36, 150, 41), 5, 0xFF63BE6A);
    round_fill(c, R(66, 36, 26, 41), 0, 0xFF5CC0E8), fill(c, R(64, 50, 30, 14), 0xFFB87E4C);
    disc(c, 132, 57, 5, 0xFF14281A), line(c, 132, 57, 132, 24, 1.6f, 0xFFF4F6FA);
    p_begin(c), p_move(132, 24), p_quad(141, 25 + sinf(t * 3) * 2, 150, 30), p_line(132, 36), p_close(),
        p_fill(0xFFE5394A);
    float a = clampf(fmodf(t, 3), 0, 1.4f) / 1.4f;
    if (a < 1) disc(c, 33 + a * 99, 59.5f, 4, 0x44000000), ball3d(c, 32 + a * 100, 57, 4, 0xFFF6F6F2);
}

#ifdef VX_HOST
int table_check(const char *part);
static int c_flow[64][96];
static bool g_solve(int hole, int *strokes) {  // can the ball get there?
    g_hole(hole), g_move(0);
    memset(c_flow, -1, sizeof(c_flow));
    int q[64 * 96], n = 0, hx = F.hx / 10, hy = F.hy / 10;
    q[n++] = hy * 96 + hx, c_flow[hy][hx] = 0;
    for (int i = 0; i < n; i++)
        for (int d = 0; d < 4; d++) {
            int x = q[i] % 96 + (d == 0) - (d == 1), y = q[i] / 96 + (d == 2) - (d == 3);
            float px = x * 10 + 5, py = y * 10 + 5;
            if (x < 0 || y < 0 || x > 95 || y > 63 || c_flow[y][x] >= 0 || !g_inside(px, py, 0) ||
                g_in(F.water, F.nwater, px, py))
                continue;
            bool wall = false;
            for (int w = 0; w < F.still; w++) {
                struct wall *o = &F.t.wall[w];
                float dx = o->x1 - o->x0, dy = o->y1 - o->y0,
                      k = clampf(((px - o->x0) * dx + (py - o->y0) * dy) / (dx * dx + dy * dy + 1e-6f), 0, 1);
                wall |= hypotf(px - o->x0 - dx * k, py - o->y0 - dy * k) < 7.5f;
            }
            if (!wall) c_flow[y][x] = c_flow[q[i] / 96][q[i] % 96] + 1, q[n++] = y * 96 + x;
        }
    float x = F.tx, y = F.ty, time = 0;
    for (int s = 1; s <= 10; s++) {
        float bx = x, by = y, bt = time, best = 1e9f;
        for (int k = 0; k < 300; k++) {
            F.t.d[0] = (struct puck){ .x = x, .y = y, .r = 7.5f, .m = 1, .on = true };
            float at = time + rndf(0, 3);
            t_shoot(&F.t, rndf(0, 6.2832f), 40 + rndf(0.05f, 1) * 1010);
            int z = 1;
            for (int i = 0; i < 9000 && z == 1; i++) z = g_step(&at);
            struct puck *p = &F.t.d[0];
            if (!g_inside(p->x, p->y, 1))
                return printf("hole %d: the ball left the course at %.0f %.0f\n", hole + 1, p->x, p->y), false;
            if (z == 2) return *strokes = s, true;
            int f = z == 3 ? -1 : c_flow[(int)p->y / 10][(int)p->x / 10];
            if (f >= 0 && f < best) best = f, bx = p->x, by = p->y, bt = at;
        }
        x = bx, y = by, time = bt;
    }
    return false;
}

int table_check(const char *part) {  // golf, pool or carrom
    int bad = 0;
    for (int i = 0; i < NHOLE && *part == 'g'; i++) {
        int s = 0, sum = 0, most = 0;
        for (int k = 0; k < 3; k++) {
            if (!g_solve(i, &s)) bad++, printf("hole %d (%s) was not finished\n", i + 1, F.name);
            sum += s, most = MAX(most, s);
        }
        printf("hole %2d  %-20s par %d, random play finds %.1f, at most %d\n", i + 1, F.name, F.par, sum / 3.0, most);
    }
    // the computer against itself: every game has to end, and the harder one should win
    for (int which = 0; which < 2; which++)
        for (int pair = 0; pair < 2 && *part == (which ? 'c' : 'p'); pair++) {
            int won = 0, shots = 0, games_ = 6;
            for (int g = 0; g < games_; g++) {
                int hard = g & 1, n;
                G.over = false, G.mode = 3;
                which ? c_start() : p_start();
                if (!which) PO.phase = AIM;
                for (n = 0; n < 400 && !G.over; n++) {
                    int turn_ = which ? C.turn_ : PO.turn_, level = turn_ == hard ? pair + 1 : pair;
                    if (which) {
                        W.t = C.t, W.side = C.turn_, W.level = level,
                        W.queen = C.t.d[QUEEN].on && c_left(&C.t, C.turn_ + 1) < 9;
                        c_think(NULL);
                        C.t.d[0].x = W.best.x, t_shoot(&C.t, W.best.aim, W.best.v);
                        while (t_step(&C.t) > 0) {}
                        for (int i = 0; i < 20; i++)
                            if (C.t.d[i].on && (C.t.d[i].x < 0 || C.t.d[i].y < 0 || C.t.d[i].x > CF || C.t.d[i].y > CF))
                                return printf("carrom: a piece left the board\n"), 1;
                        c_after();
                    } else {
                        Q.t = PO.t, Q.group = PO.group[PO.turn_], Q.level = level, Q.breaks = PO.breaks,
                        Q.hand = PO.mine_first;
                        p_think(NULL);
                        if (PO.mine_first || PO.breaks) PO.t.d[0].x = Q.best.x, PO.t.d[0].y = Q.best.y;
                        PO.clear = PO.group[PO.turn_] && !p_left(&PO.t, PO.group[PO.turn_]);
                        PO.t.top = 0.1f + Q.best.top * 0.42f, PO.t.side = 0;
                        t_shoot(&PO.t, Q.best.aim, Q.best.v);
                        while (t_step(&PO.t) > 0) {}
                        for (int i = 0; i < 16; i++)
                            if (PO.t.d[i].on &&
                                (PO.t.d[i].x < 0 || PO.t.d[i].y < 0 || PO.t.d[i].x > 800 || PO.t.d[i].y > 400))
                                return printf("pool: ball %d left the table\n", i), 1;
                        p_after();
                    }
                }
                shots += n;
                if (!G.over) bad++, printf("%s: game %d does not end\n", which ? "carrom" : "pool", g);
                won += (strstr(G.title, which ? "White" : "first") != NULL) == !hard;
            }
            printf("%s: %s wins %d of %d against %s, %d shots a game\n", which ? "carrom" : "pool",
                pair ? "Hard" : "Middle", won, games_, pair ? "Middle" : "Easy", shots / games_);
        }
    G.over = false;
    return bad;
}
#endif

#define AIMING "Mouse\taim\nPress, pull back, let go\tshoot\nArrows and Space\twithout the mouse"
const struct game GS_TABLE[] = { { "pool", "Pool", "Eight-ball: seven of your own, then the black one", G_SPORT,
                                     0xFF1F7F5C, 0xFF145A41, "Easy|Middle|Hard|Two players",
                                     AIMING "\nThe ball at the bottom\tspin", RES_WINS, NULL, p_start, p_frame, p_tile,
                                     false, p_save, p_load },
    { "carrom", "Carrom", "Nine pieces and the queen into the corners", G_SPORT, 0xFFF0CF98, 0xFFE4BB7C,
        "Easy|Middle|Hard|Two players", "Drag the striker, or A and D\tits place\n" AIMING, RES_WINS, NULL, c_start,
        c_frame, c_tile, false, c_save, c_load },
    { "golf", "Mini Golf", "Twelve holes with ponds, gates and a carousel", G_SPORT, 0xFF4C9F5E, 0xFF3A8550, NULL,
        AIMING, RES_LOW, "strokes", g_start, g_frame, g_tile, false, g_save, g_load },
    { 0 } };
