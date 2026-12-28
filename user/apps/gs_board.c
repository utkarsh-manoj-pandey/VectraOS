// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, board games: checkers, four in a row, reversi, ludo. (Chess is in gs_chess.c.)
#include "gs.h"

// The first three are games of two sides on squares, and share one opponent, which looks some moves ahead.
struct bd {
    i8 c[64], side;  // side: 1 or -1, whose turn it is
    u8 quiet;        // moves since something has changed for good
};
struct mv {
    u8 n, at[14];  // the way: from … to; reversi and four in a row: only one place; n = 0 passes
};
struct rules {
    int (*moves)(const struct bd *b, struct mv *m);  // 0: the game is over
    void (*make)(struct bd *b, const struct mv *m);
    int (*value)(const struct bd *b, bool over);  // for the side that moves
    int depth[3];
    bool (*loud)(const struct bd *b, const struct mv *m);  // looks further, because something is taken
};

static struct {
    const struct rules *r;
    struct bd b;
    struct mv best;
    int level, rnd;
    double end;
    long nodes;
    volatile bool stop;
} A;
static struct task job;
static bool thinks;
enum { FAR = 1 << 20 };

static int look(const struct bd *b, int depth, int al, int be, int ply) {
    if (!(++A.nodes & 511) && now_s() > A.end) A.stop = true;
    if (A.stop) return 0;
    struct mv m[80];
    int n = A.r->moves(b, m), top = -FAR;
    if (!n) {
        int v = A.r->value(b, true);
        return v > 5000 ? v - ply : v < -5000 ? v + ply : v;
    }
    if (depth <= 0 && (ply > 24 || !A.r->loud || !A.r->loud(b, m))) return A.r->value(b, false);
    for (int i = 0; i < n; i++) {
        struct bd q = *b;
        A.r->make(&q, &m[i]);
        int far = ply || !A.rnd ? 0 : A.level ? 5 : 25, v = -look(&q, depth - 1, -be, -MAX(al - far, -FAR), ply + 1);
        if (A.stop) return 0;
        if (far) v += rnd(far) - far / 2;
        if (v > top) {
            top = v;
            if (!ply) A.best = m[i];
        }
        al = MAX(al, v);
        if (al >= be) break;
    }
    return top;
}

static void think(struct task *t) {
    (void)t;
    A.stop = false, A.nodes = 0, A.end = now_s() + 1.6;
    struct mv m[80];
    if (!A.r->moves(&A.b, m)) return;
    A.best = m[0];
    for (int d = 1; d <= A.r->depth[A.level] && !A.stop; d++) {
        struct mv keep = A.best;
        look(&A.b, d, -FAR, FAR, 0);
        if (A.stop && d < 3) A.best = keep;
    }
}

// What the three have in common: the position, the way back, whose turn it is, a move that is still being shown
static struct game2 {
    const struct rules *r;
    struct bd b, was[400];
    struct mv m[80], last;
    int n, nm, me;  // positions before this one; possible moves
    double t;       // when the last move was made
    struct mv hint;
    bool hinted, asks;
    int sel, way[14], nway;
} S;

static void s_begin(const struct rules *r) {
    A.stop = true;
    int me = S.me ? S.me : 1;
    memset(&S, 0, sizeof(S));
    S.r = r, S.me = me, S.b.side = 1, S.sel = -1;
}

static void s_ready(void) { S.nm = S.r->moves(&S.b, S.m), S.sel = -1, S.nway = 0, S.hinted = false; }

static void s_move(const struct mv *m) {
    struct mv k = *m;
    if (S.n == LEN(S.was)) memmove(S.was, S.was + 1, sizeof(S.was) - sizeof(*S.was)), S.n--;
    S.was[S.n++] = S.b;
    S.last = k;
    S.r->make(&S.b, &k);
    S.t = now_s();
    s_ready();
}

static void s_thought(struct task *t) {
    t->state = 0, thinks = false;
    if (memcmp(&A.b, &S.b, sizeof(A.b)) || A.r != S.r || G.over) return;
    if (S.asks) S.hint = A.best, S.hinted = true;
    else s_move(&A.best);
}

static void s_ask(bool hint) {
    if (thinks) return;
    A.r = S.r, A.b = S.b, A.level = hint ? 2 : CLAMP(G.mode, 0, 2), A.rnd = !hint && (S.n < 8 || !A.level);
    S.asks = hint, thinks = true;
    task_start(&job, think, s_thought, NULL);
}

static bool s_mine(void) { return G.mode == 3 || S.b.side == S.me; }

static void s_back(void) {
    A.stop = true;
    int n = G.mode == 3 || S.b.side != S.me ? 1 : 2;
    while (n && S.n) S.b = S.was[--S.n], n -= G.mode == 3 || n == 1 || S.b.side == S.me || !S.n;
    while (S.n && G.mode != 3 && S.b.side != S.me) S.b = S.was[--S.n];
    S.t = 0, S.last.n = 0;
    s_ready();
}

static int s_save(char *b, int n) {
    if (!S.n) return 0;
    int o = snprintf(b, n, "%d %d %d ", S.me, S.b.side, S.b.quiet);
    for (int i = 0; i < 64; i++) b[o++] = 'c' + S.b.c[i];
    b[o] = 0;
    return o;
}

static bool s_load(char *b) {
    int me, side, quiet, n = 0;
    if (sscanf(b, "%d %d %d %n", &me, &side, &quiet, &n) != 3 || !n || strlen(b + n) < 64) return false;
    S.me = me < 0 ? -1 : 1, S.b.side = side < 0 ? -1 : 1, S.b.quiet = quiet;
    for (int i = 0; i < 64; i++) S.b.c[i] = CLAMP(b[n + i] - 'c', -2, 2);
    s_ready();
    return true;
}

// the column beside the board; the names of the two sides
static void s_side(struct ui *u, struct side *s, const char *one, const char *two, bool busy) {
    int have[2] = { 0 };
    for (int i = 0; i < 64; i++) have[0] += S.b.c[i] > 0, have[1] += S.b.c[i] < 0;
    if (!s->row) {
        const char *who = G.over ? ""
            : thinks && !S.asks  ? "The computer thinks …"
            : G.mode == 3        ? sfmt("It is the turn of %s", S.b.side > 0 ? one : two)
            : s_mine()           ? "Your move"
                                 : "";
        text_in(u->c, cut_top(&s->r, 28), 0, F_BOLD, T.fs + 1, who, T.text);
    }
    if (S.r->loud || S.r->depth[2] == 7) {
        side_fact(u, s, G.mode == 3 ? one : S.me > 0 ? "You" : "Computer", sfmt("%d", have[0]));
        side_fact(u, s, G.mode == 3 ? two : S.me > 0 ? "Computer" : "You", sfmt("%d", have[1]));
    }
    side_gap(s, 10);
    if (side_button(u, s, "undo|Take back (Z)", S.n && !busy ? 0 : B_OFF) || (S.n && !busy && game_undo(u))) s_back();
    if (side_button(u, s, "bulb|Hint", s_mine() && !thinks && !G.over && !busy ? 0 : B_OFF)) s_ask(true);
    if (G.mode != 3 && side_button(u, s, S.me > 0 ? "swap|Let the other begin" : "swap|I begin", 0)) {
        S.me = -S.me, G.over = false, G.t = 0;
        game_again();
    }
    if (!G.over && !s_mine() && !thinks && !busy && G.dt > 0) s_ask(false);
}

// ---- checkers ---------------------------------------------------------------------------------------
// 1 a man, 2 a king; positive ones begin at the bottom and move up. Whoever can take has to.
static const i8 DX4[] = { -1, 1, -1, 1 }, DY4[] = { -1, -1, 1, 1 };

static int k_jumps(const struct bd *b, struct mv *m, int n, struct mv *way, int at, int v, u64 gone) {
    bool more = false;
    for (int d = 0; d < 4; d++) {
        if (v == 1 && d > 1) continue;
        if (v == -1 && d < 2) continue;
        int x = at % 8 + 2 * DX4[d], y = at / 8 + 2 * DY4[d];
        if (x < 0 || y < 0 || x > 7 || y > 7) continue;
        int to = y * 8 + x, mid = (at + to) / 2;
        if ((b->c[to] && to != way->at[0]) || b->c[mid] * b->side >= 0 || gone >> mid & 1 || way->n >= 13) continue;
        more = true;
        way->at[way->n++] = to;
        n = k_jumps(b, m, n, way, to, v, gone | 1ull << mid);
        way->n--;
    }
    if (!more && way->n > 1 && n < 60) m[n++] = *way;
    return n;
}

static int k_moves(const struct bd *b, struct mv *m) {
    int n = 0;
    if (b->quiet > 79) return 0;
    for (int i = 0; i < 64; i++)
        if (b->c[i] * b->side > 0) {
            struct mv w = { 1, { i } };
            n = k_jumps(b, m, n, &w, i, b->c[i], 0);
        }
    if (n) return n;
    for (int i = 0; i < 64; i++) {
        if (b->c[i] * b->side <= 0) continue;
        for (int d = 0; d < 4; d++) {
            if ((b->c[i] == 1 && d > 1) || (b->c[i] == -1 && d < 2)) continue;
            int x = i % 8 + DX4[d], y = i / 8 + DY4[d];
            if (x >= 0 && y >= 0 && x < 8 && y < 8 && !b->c[y * 8 + x]) m[n++] = (struct mv){ 2, { i, y * 8 + x } };
        }
    }
    return n;
}

static void k_make(struct bd *b, const struct mv *m) {
    int v = b->c[m->at[0]], end = m->at[m->n - 1];
    b->c[m->at[0]] = 0;
    b->quiet = abs(v) == 1 ? 0 : b->quiet + 1;
    for (int i = 1; i < m->n; i++)
        if (abs(m->at[i] / 8 - m->at[i - 1] / 8) == 2) b->c[(m->at[i] + m->at[i - 1]) / 2] = 0, b->quiet = 0;
    if ((v == 1 && end / 8 == 0) || (v == -1 && end / 8 == 7)) v *= 2;
    b->c[end] = v;
    b->side = -b->side;
}

static int k_value(const struct bd *b, bool over) {
    if (over) return b->quiet > 79 ? 0 : -10000;
    int v = 0, n = 0;
    for (int i = 0; i < 64; i++) {
        int c = b->c[i], y = c > 0 ? 7 - i / 8 : i / 8, x = i % 8, w;
        if (!c) continue;
        n++;
        if (abs(c) == 2)
            w = 165 + (x > 0 && x < 7) * 6 + (i / 8 > 0 && i / 8 < 7) * 6 +
                (x > 1 && x < 6 && i / 8 > 1 && i / 8 < 6) * 6;
        else w = 100 + y * 3 + (x > 1 && x < 6 && y > 1 && y < 6) * 4 + (y == 0) * 9;
        v += c > 0 ? w : -w;
    }
    int k = v * b->side;
    return k + (k > 60 ? 24 - n : k < -60 ? n - 24 : 0);  // whoever is ahead likes to exchange pieces
}

static bool k_loud(const struct bd *b, const struct mv *m) {
    return (void)b, m->n > 1 && abs(m->at[1] / 8 - m->at[0] / 8) == 2;
}
static const struct rules CHECKERS = { k_moves, k_make, k_value, { 2, 5, 11 }, k_loud };

static void k_start(void) {
    s_begin(&CHECKERS);
    for (int i = 0; i < 64; i++)
        if ((i % 8 + i / 8) & 1) S.b.c[i] = i / 8 < 3 ? -1 : i / 8 > 4 ? 1 : 0;
    s_ready();
}

static void draught(struct canvas *c, float x, float y, float r, int v, float a) {
    color k = v > 0 ? 0xFFF3E6CF : 0xFFB5372F;
    disc(c, x, y + r * 0.2f, r, alpha(0xFF000000, 0.35f * a));
    disc(c, x, y + r * 0.1f, r, alpha(DARKER(k, 0.4f), a));
    p_begin(c), p_move(x + r, y - r * 0.04f), p_arc(x, y - r * 0.04f, r, r, 0, 6.2831853f), p_close(),
        p_fill_grad(alpha(LIGHTER(k, 0.25f), a), alpha(DARKER(k, 0.12f), a), 0, y - r, 0, y + r);
    ring(c, x, y - r * 0.04f, r * 0.76f, r * 0.07f, alpha(DARKER(k, 0.25f), a)),
        ring(c, x, y - r * 0.04f, r * 0.5f, r * 0.05f, alpha(DARKER(k, 0.18f), a));
    if (abs(v) < 2) return;
    float q = r / 20;
    p_begin(c), p_svg("M-11 7l-2-13 7 5 6-9 6 9 7-5-2 13z", x, y - r * 0.02f, q),
        p_fill_grad(alpha(0xFFFFE28A, a), alpha(0xFFE09A1E, a), 0, y - 10 * q, 0, y + 8 * q);
    p_begin(c), p_svg("M-11 7l-2-13 7 5 6-9 6 9 7-5-2 13z", x, y - r * 0.02f, q),
        p_stroke(1.3f * q, alpha(0xFF7A4A10, a));
}

static void table(struct canvas *c, struct rect r, color light, color dark) {
    float q = r.w / 8;
    for (int i = 0; i < 64; i++) fill(c, R(r.x + i % 8 * q, r.y + i / 8 * q, q, q), (i % 8 + i / 8) & 1 ? dark : light);
}

static void who_won(int v) {  // for the side that would have to move
    bool one = (v > 0) == (S.b.side > 0);
    if (!v) game_end(false, "A draw", "Nobody wins this time.");
    else if (G.mode == 3) game_end(true, one ? "The first player wins" : "The second player wins", "");
    else if (one == (S.me > 0)) game_end(true, "You win!", sfmt("After %d moves.", (S.n + 1) / 2));
    else game_end(false, "The computer wins", "Once more?");
}

static void k_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 210);
    round_grad(u->c, r, 0, 0xFF3F4A44, 0xFF1C2420);
    struct view v = view_begin(u, inset(r, 12), 520, 520);
    struct canvas *c = u->c;
    round_fill(c, R(0, 4, 520, 516), 14, 0x66000000), round_grad(c, R(0, 0, 520, 516), 14, 0xFF6E4A30, 0xFF4A301E);
    table(c, R(20, 18, 480, 480), 0xFFE7D3B1, 0xFF4F7A5C);
    bool flip = G.mode != 3 && S.me < 0, in = VX >= 20 && VY >= 18 && VX < 500 && VY < 498;
    int over = in ? (int)((VY - 18) / 60) * 8 + (int)((VX - 20) / 60) : -1;
    if (flip && in) over = 63 - over;
#define SX(q) (20 + (flip ? 7 - (q) % 8 : (q) % 8) * 60 + 30)
#define SY(q) (18 + (flip ? 7 - (q) / 8 : (q) / 8) * 60 + 30)
    float steps = MAX(S.last.n - 1, 0), k = P.anim && !headless && S.t > 0 ? (now_s() - S.t) / 0.2f : 99;
    bool busy = k < steps;
    if (busy) ui_wake(u, 0.012);
    for (int i = 0; i < S.last.n && S.n; i++)
        fill(c, R(SX(S.last.at[i]) - 30, SY(S.last.at[i]) - 30, 60, 60), 0x44F4D03F);
    bool mine = s_mine() && !G.over && !busy && G.dt > 0;
    if (mine && !thinks)
        for (int i = 0; i < S.nm; i++) {  // what can be moved, and where to
            const struct mv *m = &S.m[i];
            if (S.sel < 0) ring(c, SX(m->at[0]), SY(m->at[0]), 26, 3, 0x90FFE27A);
            bool same = m->at[0] == S.sel;
            for (int j = 0; j < S.nway; j++) same &= m->at[j + 1] == S.way[j];
            for (int j = S.nway + 1; same && j < m->n; j++)
                disc(c, SX(m->at[j]), SY(m->at[j]), j == S.nway + 1 ? 10 : 6, 0xB0FFE27A);
        }
    if (S.sel >= 0) ring(c, SX(S.sel), SY(S.sel), 27, 4, 0xFFFFE27A);
    if (S.hinted)
        for (int i = 0; i < S.hint.n; i++) ring(c, SX(S.hint.at[i]), SY(S.hint.at[i]), 27, 4, 0xFF56C8FF);
    const struct bd *b = &S.b;
    for (int i = 0; i < 64; i++) {
        int w = b->c[i];
        if (busy) {
            const struct bd *o = &S.was[S.n - 1];
            for (int j = 1; j < S.last.n; j++)  // those that are jumped over go one after the other
                if (o->c[i] && !w && (S.last.at[j] + S.last.at[j - 1]) / 2 == i &&
                    abs(S.last.at[j] / 8 - S.last.at[j - 1] / 8) == 2)
                    draught(c, SX(i), SY(i), 23, o->c[i], 1 - clampf(k - j + 1, 0, 1));
            if (i == S.last.at[S.last.n - 1]) continue;
        }
        if (w) draught(c, SX(i), SY(i), 23, w, 1);
    }
    if (busy) {
        int j = (int)k, p = S.last.at[j], q = S.last.at[j + 1], w = S.was[S.n - 1].c[S.last.at[0]];
        float f = smooth(k - j), up = abs(p / 8 - q / 8) == 2 ? sinf(f * 3.14f) * 16 : 0;
        draught(c, lerpf(SX(p), SX(q), f), lerpf(SY(p), SY(q), f) - up, 23 + up * 0.15f, w, 1);
        static int heard;
        if (heard != S.n * 16 + j) heard = S.n * 16 + j, sfx(up ? SFX_HIT : SFX_DROP);
    }
#undef SX
#undef SY
    if (mine && !thinks && VCLICK && over >= 0) {
        bool done = false;
        for (int i = 0; i < S.nm && !done; i++) {
            const struct mv *m = &S.m[i];
            bool same = m->at[0] == S.sel;
            for (int j = 0; j < S.nway; j++) same &= m->at[j + 1] == S.way[j];
            if (!same) continue;
            if (m->at[m->n - 1] == over && m->n > S.nway + 1) s_move(m), done = true;
            else if (m->n > S.nway + 1 && m->at[S.nway + 1] == over) S.way[S.nway++] = over, done = true, sfx(SFX_TICK);
        }
        if (!done) {
            S.sel = -1, S.nway = 0;
            for (int i = 0; i < S.nm; i++)
                if (S.m[i].at[0] == over) S.sel = over;
            sfx(S.sel >= 0 ? SFX_CLICK : SFX_TICK);
        }
    }
    view_end(u, &v);
    if (!S.nm && !busy && !G.over) who_won(k_value(&S.b, true));
    s_side(u, &s, "white", "red", busy);
}

static void k_tile(struct canvas *c, float t) {
    table(c, R(0, -30, 160, 160), 0xFFE7D3B1, 0xFF4F7A5C);
    float k = smooth(fmodf(t, 3) - 1.02f), up = sinf(k * 3.14f) * 8;
    draught(c, 50, 20, 8.5f, -1, 1), draught(c, 90, 20, 8.5f, -1, 1), draught(c, 130, 20, 8.5f, -2, 1),
        draught(c, 110, 40, 8.5f, -1, 1);
    draught(c, 70, 40, 8.5f, -1, 1 - k);
    draught(c, 30, 80, 8.5f, 1, 1), draught(c, 110, 80, 8.5f, 1, 1), draught(c, 130, 60, 8.5f, 2, 1);
    draught(c, 50 + 40 * k, 60 - 40 * k - up, 8.5f + up * 0.1f, 1, 1);
}

// ---- four in a row -------------------------------------------------------------------------------------
static int f_four(const struct bd *b, int *at) {  // the side that has four, 0 nobody
    static const int D[] = { 1, 8, 9, 7 };
    for (int i = 0; i < 48; i++) {
        int c = b->c[i];
        if (!c) continue;
        for (int d = 0; d < 4; d++) {
            int x = i % 8 + (d == 3 ? -3 : d == 1 ? 0 : 3), y = i / 8 + (d ? 3 : 0);
            if (x < 0 || x > 6 || y > 5) continue;
            if (b->c[i + D[d]] == c && b->c[i + 2 * D[d]] == c && b->c[i + 3 * D[d]] == c) {
                for (int k = 0; at && k < 4; k++) at[k] = i + k * D[d];
                return c;
            }
        }
    }
    return 0;
}

static int f_moves(const struct bd *b, struct mv *m) {
    static const u8 X
    [] = { 3, 2, 4, 1, 5, 0, 6 };
    int n = 0;
    if (f_four(b, NULL)) return 0;
    for (int i = 0; i < 7; i++)
        for (int y = 5; y >= 0; y--)
            if (!b->c[y * 8 + X[i]]) {
                m[n++] = (struct mv){ 1, { y * 8 + X[i] } };
                break;
            }
    return n;
}

static void f_make(struct bd *b, const struct mv *m) { b->c[m->at[0]] = b->side, b->side = -b->side; }

static int f_value(const struct bd *b, bool over) {
    if (over) return f_four(b, NULL) * b->side * 10000;
    static const int D[] = { 1, 8, 9, 7 }, W[] = { 0, 1, 6, 30, 0 };
    int v = 0;
    for (int i = 0; i < 48; i++)
        for (int d = 0; d < 4 && i % 8 < 7; d++) {
            int x = i % 8 + (d == 3 ? -3 : d == 1 ? 0 : 3), y = i / 8 + (d ? 3 : 0), p = 0, q = 0;
            if (x < 0 || x > 6 || y > 5) continue;
            for (int k = 0; k < 4; k++) p += b->c[i + k * D[d]] > 0, q += b->c[i + k * D[d]] < 0;
            v += !q ? W[p] : !p ? -W[q] : 0;
        }
    for (int y = 0; y < 6; y++) v += b->c[y * 8 + 3] * 3;
    return v * b->side;
}

static const struct rules FOUR = { f_moves, f_make, f_value, { 2, 5, 9 }, NULL };

static void f_start(void) { s_begin(&FOUR), s_ready(); }

static void chip(struct canvas *c, float x, float y, float r, int v, float a) {
    color k = v > 0 ? 0xFFF8C73A : 0xFFEF4B5C;
    p_begin(c), p_move(x + r, y), p_arc(x, y, r, r, 0, 6.2831853f), p_close(),
        p_fill_grad(alpha(LIGHTER(k, 0.2f), a), alpha(DARKER(k, 0.18f), a), 0, y - r, 0, y + r);
    ring(c, x, y, r * 0.7f, r * 0.09f, alpha(DARKER(k, 0.22f), a)),
        ring(c, x, y + r * 0.04f, r * 0.7f, r * 0.04f, alpha(0xFFFFFFFF, 0.4f * a));
}

static void f_grid(struct canvas *c, struct rect r, float q, float rad) {  // the front, with holes
    p_begin(c);
    p_move(r.x + 18, r.y), p_line(r.x + r.w - 18, r.y), p_quad(r.x + r.w, r.y, r.x + r.w, r.y + 18),
        p_line(r.x + r.w, r.y + r.h - 18), p_quad(r.x + r.w, r.y + r.h, r.x + r.w - 18, r.y + r.h);
    p_line(r.x + 18, r.y + r.h), p_quad(r.x, r.y + r.h, r.x, r.y + r.h - 18), p_line(r.x, r.y + 18),
        p_quad(r.x, r.y, r.x + 18, r.y), p_close();
    float x0 = r.x + (r.w - 7 * q) / 2 + q / 2, y0 = r.y + (r.h - 6 * q) / 2 + q / 2;
    for (int i = 0; i < 42; i++)
        p_move(x0 + i % 7 * q + rad, y0 + i / 7 * q), p_arc(x0 + i % 7 * q, y0 + i / 7 * q, rad, rad, 0, 6.2831853f),
            p_close();
    p_fill_grad_eo(0xFF4E86F7, 0xFF2348B8, 0, r.y, 0, r.y + r.h);
    for (int i = 0; i < 42; i++) ring(c, x0 + i % 7 * q, y0 + i / 7 * q, rad + q * 0.02f, q * 0.05f, 0xFF1D3C9E);
}

static void f_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 210);
    round_grad(u->c, r, 0, 0xFF9CCBF5, 0xFFE8F3FD);
    struct view v = view_begin(u, inset(r, 12), 580, 580);
    struct canvas *c = u->c;
    struct rect b = R(10, 84, 560, 482);
    float q = 78, x0 = 290 - 3 * q, y0 = b.y + b.h / 2 - 2.5f * q;
    round_fill(c, R(30, 560, 520, 16), 8, 0x33203060);
    round_grad(c, inset(b, 4), 16, 0xFF6FA3E8, 0xFFB9D3F3);
    float fall = P.anim && !headless && S.t > 0 && S.n ? now_s() - S.t : 9;
    int at = S.n && S.last.n ? S.last.at[0] : -1,
        col = VX > x0 - q / 2 && VX < x0 + 6.5f * q && VY > 0 ? (int)((VX - x0 + q / 2) / q) : -1;
    float from = b.y - 38, to = at >= 0 ? y0 + at / 8 * q : 0, y = from + 1500 * fall * fall,
          land = sqrtf((to - from) / 1500);
    bool busy = at >= 0 && fall < land + 0.25f;
    static int heard;
    if (y > to) {  // it jumps up again a little
        float f = fall - land;
        y = f < 0.2f ? to - 14 * sinf(f / 0.2f * 3.14f) * (to - from) / 480 : to;
        if (at >= 0 && heard != S.n && fall < 8) heard = S.n, sfx(SFX_DROP);
    }
    if (busy) ui_wake(u, 0.012);
    for (int i = 0; i < 48; i++)
        if (S.b.c[i]) chip(c, x0 + i % 8 * q, i == at ? y : y0 + i / 8 * q, 33, S.b.c[i], 1);
    bool mine = s_mine() && !G.over && !busy && !thinks && G.dt > 0;
    int free_ = -1;
    for (int i = 0; i < S.nm; i++)
        if (S.m[i].at[0] % 8 == col) free_ = i;
    static int kx = 3;
    static bool keys;
    if (fabsf(u->dx) + fabsf(u->dy) > 0) keys = false;
    if (game_key(u, KEY_LEFT)) kx = MAX(kx - 1, 0), keys = true;
    if (game_key(u, KEY_RIGHT)) kx = MIN(kx + 1, 6), keys = true;
    if (keys)
        for (int i = free_ = -1; i < S.nm; i++)
            if (i >= 0 && S.m[i].at[0] % 8 == kx) free_ = i;
    bool go = VCLICK || (keys && (game_key(u, ' ') || game_key(u, KEY_ENTER) || game_key(u, KEY_DOWN)));
    if (mine && free_ >= 0) {
        int w = S.m[free_].at[0];
        chip(c, x0 + w % 8 * q, from, 33, S.b.side, 1);
        chip(c, x0 + w % 8 * q, y0 + w / 8 * q, 33, S.b.side, 0.25f);
    }
    if (S.hinted) chip(c, x0 + S.hint.at[0] % 8 * q, y0 + S.hint.at[0] / 8 * q, 33, S.b.side, 0.5f);
    f_grid(c, b, q, 30);
    int w[4];
    if (!busy && f_four(&S.b, w)) {
        for (int i = 0; i < 4; i++) ring(c, x0 + w[i] % 8 * q, y0 + w[i] / 8 * q, 31, 6, 0xFFFFFFFF);
        line(c, x0 + w[0] % 8 * q, y0 + w[0] / 8 * q, x0 + w[3] % 8 * q, y0 + w[3] / 8 * q, 5, 0xC0FFFFFF);
    }
    view_end(u, &v);
    if (mine && free_ >= 0 && go) s_move(&S.m[free_]), ui_wake(u, 0);
    else if (!S.nm && !busy && !G.over) who_won(f_value(&S.b, true));
    s_side(u, &s, "yellow", "red", busy);
}

static void f_tile(struct canvas *c, float t) {
    static const char Z[] = "......./......./......./...21../..1212./.212112";
    for (int i = 0; i < 42; i++) {
        char k = Z[i / 7 * 8 + i % 7];
        if (k != '.') chip(c, 38 + i % 7 * 14, 15 + i / 7 * 14, 6, k == '1' ? 1 : -1, 1);
    }
    float f = fmodf(t, 2.5f) - 0.9f;
    chip(c, 38 + 2 * 14, MIN(5 + 220 * MAX(f, 0) * MAX(f, 0), 15 + 3 * 14), 6, 1, 1);
    f_grid(c, R(28, 5, 104, 90), 14, 5.4f);
}

// ---- reversi --------------------------------------------------------------------------------------------
static u64 r_flips(const struct bd *b, int i) {
    u64 all = 0;
    if (b->c[i]) return 0;
    for (int d = 0; d < 9; d++) {
        int dx = d % 3 - 1, dy = d / 3 - 1, x = i % 8 + dx, y = i / 8 + dy;
        u64 f = 0;
        if (d == 4) continue;
        while (x >= 0 && y >= 0 && x < 8 && y < 8 && b->c[y * 8 + x] == -b->side)
            f |= 1ull << (y * 8 + x), x += dx, y += dy;
        if (f && x >= 0 && y >= 0 && x < 8 && y < 8 && b->c[y * 8 + x] == b->side) all |= f;
    }
    return all;
}

static const i8 PLACE[] = { 100, -20, 10, 5, -20, -50, -2, -2, 10, -2, 4, 2, 5, -2, 2, 0 };  // one quarter of the board
static int r_place(int i) {
    int x = i % 8, y = i / 8;
    return PLACE[(y < 4 ? y : 7 - y) * 4 + (x < 4 ? x : 7 - x)];
}

static int r_moves(const struct bd *b, struct mv *m) {
    int n = 0;
    for (int pass = 0; pass < 3; pass++)  // the good places first
        for (int i = 0; i < 64; i++) {
            int w = r_place(i);
            if ((w > 5 ? 0 : w > -10 ? 1 : 2) == pass && r_flips(b, i)) m[n++] = (struct mv){ 1, { i } };
        }
    if (n) return n;
    struct bd q = *b;
    q.side = -q.side;
    for (int i = 0; i < 64; i++)
        if (r_flips(&q, i)) return m[0].n = 0, 1;
    return 0;
}

static void r_make(struct bd *b, const struct mv *m) {
    if (m->n) {
        u64 f = r_flips(b, m->at[0]) | 1ull << m->at[0];
        for (int i = 0; i < 64; i++)
            if (f >> i & 1) b->c[i] = b->side;
    }
    b->side = -b->side;
}

static int r_value(const struct bd *b, bool over) {
    int n = 0, sum = 0, w = 0, can = 0;
    for (int i = 0; i < 64; i++) n += b->c[i] != 0, sum += b->c[i], w += b->c[i] * r_place(i);
    if (over) return sum * b->side * 1000;
    struct bd q = *b;
    q.side = -q.side;
    for (int i = 0; i < 64; i++) can += (r_flips(b, i) != 0) - (r_flips(&q, i) != 0);
    return (w + (n > 48 ? sum * (n - 46) : -sum)) * b->side + can * 9;
}

static const struct rules REVERSI = { r_moves, r_make, r_value, { 1, 3, 7 }, NULL };

static void r_start(void) {
    s_begin(&REVERSI);
    S.b.c[27] = S.b.c[36] = -1, S.b.c[28] = S.b.c[35] = 1;
    s_ready();
}

static void r_disc(
    struct canvas *c, float x, float y, float r, int v, float turn_) {  // turn_: 0 the old side, 1 the new one
    float w = fabsf(cosf(turn_ * 3.1416f));
    if (turn_ < 0.5f) v = -v;
    color k = v > 0 ? 0xFF23262F : 0xFFF4F6FA;
    p_begin(c), p_move(x + r, y + r * 0.13f), p_arc(x, y + r * 0.13f, r, r, 0, 6.2831853f), p_close(),
        p_fill(0x50000000);
    p_begin(c), p_move(x + r * MAX(w, 0.12f), y), p_arc(x, y, r * MAX(w, 0.12f), r, 0, 6.2831853f), p_close();
    p_fill_grad(v > 0 ? 0xFF4A4F60 : 0xFFFFFFFF, v > 0 ? 0xFF14161D : 0xFFC9D0DE, 0, y - r, 0, y + r);
    if (w > 0.4f)
        p_begin(c), p_move(x + r * 0.72f * w, y), p_arc(x, y, r * 0.72f * w, r * 0.72f, 0, 6.2831853f), p_close(),
            p_fill(alpha(v > 0 ? LIGHTER(k, 0.12f) : DARKER(k, 0.05f), 0.8f));
}

static void r_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 210);
    round_grad(u->c, r, 0, 0xFF2B3A4A, 0xFF131B25);
    struct view v = view_begin(u, inset(r, 12), 520, 520);
    struct canvas *c = u->c;
    round_fill(c, R(0, 4, 520, 516), 14, 0x66000000), round_grad(c, R(0, 0, 520, 516), 14, 0xFF3A2C22, 0xFF241A13);
    round_grad(c, R(18, 16, 484, 484), 4, 0xFF2F9C63, 0xFF1F7A4A);
    for (int i = 0; i < 9; i++)
        fill(c, R(20 + i * 60 - 0.8f, 18, 1.6f, 480), 0x66062A18),
            fill(c, R(20, 18 + i * 60 - 0.8f, 480, 1.6f), 0x66062A18);
    for (int i = 0; i < 4; i++) disc(c, 140 + i % 2 * 240, 138 + i / 2 * 240, 4, 0x88062A18);
    float k = P.anim && !headless && S.t > 0 ? now_s() - S.t : 99;
    bool busy = false, moved = S.n && S.last.n;
    int at = moved ? S.last.at[0] : 0,
        over = VX >= 20 && VY >= 18 && VX < 500 && VY < 498 ? (int)((VY - 18) / 60) * 8 + (int)((VX - 20) / 60) : -1;
    for (int i = 0; i < 64; i++) {
        float x = 50 + i % 8 * 60, y = 48 + i / 8 * 60, f = 1;
        if (!S.b.c[i]) continue;
        if (moved && i != at && S.was[S.n - 1].c[i] == -S.b.c[i]) {  // one after the other
            f = clampf((k - 0.06f * MAX(abs(i % 8 - at % 8), abs(i / 8 - at / 8))) / 0.3f, 0, 1);
            busy |= f < 1;
        }
        r_disc(c, x, y, 25, S.b.c[i], f);
        if (moved && i == at) disc(c, x, y, 4, 0xFFFF5A5A);
    }
    if (busy) ui_wake(u, 0.012);
    static int heard;
    if (moved && heard != S.n && k < 1) heard = S.n, sfx(SFX_DROP);
    bool mine = s_mine() && !G.over && !busy && !thinks && G.dt > 0;
    int go = -1;
    for (int i = 0; i < S.nm && mine; i++) {
        if (!S.m[i].n) {  // no place: it is the turn of the other one
            bits_pop(260, 250, "Pass", 0xFFFFFFFF);
            go = i;
            continue;
        }
        int p = S.m[i].at[0];
        disc(c, 50 + p % 8 * 60, 48 + p / 8 * 60, over == p ? 25 : 6,
            over == p ? (S.b.side > 0 ? 0x6623262F : 0x66F4F6FA) : 0x66FFFFFF);
        if (over == p && VCLICK) go = i;
    }
    if (S.hinted && S.hint.n) ring(c, 50 + S.hint.at[0] % 8 * 60, 48 + S.hint.at[0] / 8 * 60, 24, 4, 0xFFFFE27A);
    bits_draw(c, 0);
    if (bits_busy()) ui_wake(u, 0.016);
    view_end(u, &v);
    if (go >= 0) s_move(&S.m[go]), ui_wake(u, 0);
    else if (!S.nm && !busy && !G.over) who_won(r_value(&S.b, true));
    s_side(u, &s, "black", "white", busy);
}

static void r_tile(struct canvas *c, float t) {
    round_grad(c, R(0, 0, 160, 100), 0, 0xFF2F9C63, 0xFF1F7A4A);
    for (int i = 1; i < 8; i++)
        fill(c, R(i * 20 - 0.4f, 0, 0.8f, 100), 0x66062A18), fill(c, R(0, i * 20 - 0.4f, 160, 0.8f), 0x66062A18);
    static const char Z[] = "..........12....1.121.2..2211...1.......";
    float k = clampf(fmodf(t, 3) * 2 - 2.05f, 0, 1);
    for (int i = 0; i < 40; i++)
        if (Z[i] != '.')
            r_disc(c, 10 + i % 8 * 20, 10 + i / 8 * 20, 8.2f, Z[i] == '1' ? 1 : -1,
                (i / 8 == 2 && i % 8 > 1) || i == 11 ? (k > 0 ? k : 1) : 1);
}

// ---- ludo -------------------------------------------------------------------------------------------------
static const color LCOL[] = { 0xFFE5394A, 0xFF2FA85A, 0xFFF2B32C, 0xFF3B7DEB };
static const char *const LNAME[] = { "Red", "Green", "Yellow", "Blue" };
enum { L_ROLL, L_ROLLING, L_CHOOSE, L_MOVE, L_NEXT };
static struct {
    i8 at[4][4];  // -1 in the yard, 0 to 50 on the way, 51 to 55 the last steps, 56 home
    u8 plays[4];  // 0 nobody, 1 a person, 2 the computer
    int turn_, dice, state, sixes, piece, from, to, place[4], done;
    double t;
    float x[4][4], y[4][4];
    char note[60];
} L;

static void l_cell(int p, float *x, float *y) {  // the 52 places of the way
    static const u8 X
    [] = { 1, 2, 3, 4, 5, 6, 6, 6, 6, 6, 6, 7, 8 }, Y[] = { 6, 6, 6, 6, 6, 5, 4, 3, 2, 1, 0, 0, 0 };
    p = (p + 52) % 52;
    int q = p / 13, a = X
    [p % 13] - 7, b = Y[p % 13] - 7;
    for (int i = 0; i < q; i++) {  // a quarter turn for every colour
        int t = a;
        a = -b, b = t;
    }
    *x = a + 7, *y = b + 7;
}

static void l_place(int k, int i, int at, float *x, float *y) {
    if (at < 0) {
        float a = (i % 2 ? 1 : -1) * 1.0f, b = (i / 2 ? 1 : -1) * 1.0f;
        *x = (k == 0 || k == 3 ? 2.5f : 11.5f) + a, *y = (k < 2 ? 2.5f : 11.5f) + b;
    } else if (at < 51) l_cell(k * 13 + at, x, y);
    else {
        float d = at < 56 ? at - 50 : 6;
        *x = k == 0 ? d : k == 2 ? 14 - d : 7, *y = k == 1 ? d : k == 3 ? 14 - d : 7;
        if (at == 56)
            *x += (i % 2 - 0.5f) * 0.5f * (k % 2 ? 1 : 0.5f), *y += (i / 2 - 0.5f) * 0.5f * (k % 2 ? 0.5f : 1);
    }
}

static bool l_safe(int k, int at) { return at > 50 || at < 0 || (k * 13 + at) % 13 == 0 || (k * 13 + at) % 13 == 8; }
static bool l_can(int k, int i, int d) { return L.at[k][i] < 0 ? d == 6 : L.at[k][i] + d <= 56; }

static void l_start(void) {
    memset(&L, 0, sizeof(L));
    static const u8 WHO[][4] = { { 1, 0, 2, 0 }, { 1, 2, 2, 2 }, { 1, 0, 1, 0 }, { 1, 1, 1, 1 } };
    memcpy(L.plays, WHO[G.mode], 4);
    memset(L.at, -1, sizeof(L.at));
    L.dice = 6, L.t = now_s();
    for (int i = 0; i < 16; i++) l_place(i / 4, i % 4, -1, &L.x[i / 4][i % 4], &L.y[i / 4][i % 4]);
}

static int l_save(char *b, int n) {
    int o = snprintf(b, n, "%d %d", L.turn_, L.done);
    for (int i = 0; i < 4; i++) o += snprintf(b + o, n - o, " %d", L.place[i]);
    for (int i = 0; i < 16; i++) o += snprintf(b + o, n - o, " %d", L.at[i / 4][i % 4]);
    return o;
}

static bool l_load(char *b) {
    L.turn_ = CLAMP(strtol(b, &b, 10), 0, 3), L.done = CLAMP(strtol(b, &b, 10), 0, 3);
    for (int i = 0; i < 4; i++) L.place[i] = strtol(b, &b, 10);
    for (int i = 0; i < 16; i++)
        L.at[i / 4][i % 4] = CLAMP(strtol(b, &b, 10), -1, 56),
                        l_place(i / 4, i % 4, L.at[i / 4][i % 4], &L.x[i / 4][i % 4], &L.y[i / 4][i % 4]);
    return L.plays[L.turn_] != 0;
}

static int l_danger(int k, int at) {  // how many of the others are less than seven places behind
    int n = 0;
    if (l_safe(k, at)) return 0;
    for (int o = 0; o < 4; o++)
        for (int i = 0; i < 4 && o != k && L.plays[o]; i++) {
            int a = L.at[o][i];
            if (a < 0 || a > 50) continue;
            int d = ((k * 13 + at) - (o * 13 + a) + 104) % 52;
            n += d > 0 && d < 7 && a + d < 51;
        }
    return n;
}

static int l_hits(int k, int at) {  // who is there and can be sent home
    if (l_safe(k, at)) return -1;
    for (int o = 0; o < 16; o++)
        if (o / 4 != k && L.plays[o / 4] && L.at[o / 4][o % 4] >= 0 && L.at[o / 4][o % 4] < 51 &&
            (o / 4 * 13 + L.at[o / 4][o % 4]) % 52 == (k * 13 + at) % 52)
            return o;
    return -1;
}

static int l_choice(int k, int d) {  // the computer: takes, brings to safety, goes on with the first one
    int best = -1;
    float top = -1e9f;
    for (int i = 0; i < 4; i++) {
        if (!l_can(k, i, d)) continue;
        int a = L.at[k][i], to = a < 0 ? 0 : a + d;
        float v = to * 0.12f + rndf(0, 0.5f);
        int h = l_hits(k, to);
        if (h >= 0) v += 12 + L.at[h / 4][h % 4] * 0.3f;
        if (a < 0) v += 8;
        if (to == 56) v += 9;
        else if (to > 50 && a < 51) v += 6;
        if (l_safe(k, to) && to < 51) v += 4;
        v += (l_danger(k, a) - l_danger(k, to)) * (3 + to * 0.12f);
        if (v > top) top = v, best = i;
    }
    return best;
}

static void l_next(bool again) {
    L.state = L_ROLL, L.t = now_s();
    if (again) return;
    L.sixes = 0;
    do L.turn_ = (L.turn_ + 1) % 4;
    while (!L.plays[L.turn_] || L.place[L.turn_]);
}

static void l_take(int i) {
    L.piece = i, L.from = L.at[L.turn_][i], L.to = L.from < 0 ? 0 : L.from + L.dice;
    L.state = L_MOVE, L.t = now_s();
}

static void token(struct canvas *c, float x, float y, float r, color k) {  // x, y: where it stands
    p_begin(c), p_move(x + r * 1.05f, y + r * 0.25f), p_arc(x, y + r * 0.25f, r * 1.05f, r * 0.5f, 0, 6.2831853f),
        p_close(), p_fill(0x50000000);
    p_begin(c), p_move(x - r * 0.95f, y + r * 0.1f), p_quad(x, y + r * 0.75f, x + r * 0.95f, y + r * 0.1f),
        p_quad(x + r * 0.45f, y - r * 0.5f, x + r * 0.32f, y - r * 1.5f), p_line(x - r * 0.32f, y - r * 1.5f),
        p_quad(x - r * 0.45f, y - r * 0.5f, x - r * 0.95f, y + r * 0.1f), p_close();
    p_fill_grad(LIGHTER(k, 0.25f), DARKER(k, 0.3f), x - r, y, x + r, y);
    disc(c, x, y - r * 1.75f, r * 0.68f, DARKER(k, 0.35f));
    ball3d(c, x, y - r * 1.8f, r * 0.62f, k);
}

static void die(struct canvas *c, float x, float y, float s, int n, float a) {  // turned by a
    float ca = cosf(a), sa = sinf(a), h = s / 2, q = h * 0.72f;
#define PT(px, py) x + (px) * ca - (py) * sa, y + (px) * sa + (py) * ca
    for (int i = 0; i < 2; i++) {
        float d = i ? 0 : s * 0.07f;
        p_begin(c), p_move(PT(-q, -h)), p_line(PT(q, -h)), p_quad(PT(h, -h), PT(h, -q)), p_line(PT(h, q)),
            p_quad(PT(h, h), PT(q, h)), p_line(PT(-q, h)), p_quad(PT(-h, h), PT(-h, q)), p_line(PT(-h, -q)),
            p_quad(PT(-h, -h), PT(-q, -h)), p_close();
        i ? p_fill_grad(0xFFFFFFFF, 0xFFDCE1EC, x, y - h, x, y + h) : p_fill(0x60000000);
        if (!i) y -= d;
    }
    static const u16 DOT[] = { 0, 0x010, 0x044, 0x054, 0x145, 0x155, 0x16D };
    for (int i = 0; i < 9; i++)
        if (DOT[n] >> i & 1)
            disc(c, PT((i % 3 - 1) * s * 0.27f, (i / 3 - 1) * s * 0.27f), s * 0.085f, n == 1 ? 0xFFE5394A : 0xFF2A2F45);
#undef PT
}

static void l_board(struct canvas *c, float q) {
    round_fill(c, R(-q * 0.35f, -q * 0.25f, 15.7f * q, 15.7f * q), q * 0.5f, 0x55000000),
        round_fill(c, R(-q * 0.35f, -q * 0.35f, 15.7f * q, 15.7f * q), q * 0.5f, 0xFF7A5236);
    fill(c, R(0, 0, 15 * q, 15 * q), 0xFFFBF8F1);
    for (int k = 0; k < 4; k++) {
        float x = k == 0 || k == 3 ? 0 : 9 * q, y = k < 2 ? 0 : 9 * q;
        round_grad(c, R(x, y, 6 * q, 6 * q), 0, LIGHTER(LCOL[k], 0.1f), DARKER(LCOL[k], 0.1f));
        round_fill(c, R(x + q, y + q, 4 * q, 4 * q), q * 0.6f, 0xFFFFFFFF);
        for (int i = 0; i < 4; i++)
            disc(c, x + (2 + i % 2 * 2) * q, y + (2 + i / 2 * 2) * q, q * 0.62f, LIGHTER(LCOL[k], 0.55f)),
                ring(c, x + (2 + i % 2 * 2) * q, y + (2 + i / 2 * 2) * q, q * 0.62f, q * 0.06f, LCOL[k]);
        for (int p = 0; p < 13; p++) {
            float cx, cy;
            l_cell(k * 13 + p, &cx, &cy);
            struct rect z = R(cx * q, cy * q, q, q);
            if (p == 0) fill(c, z, LCOL[k]);
            round_line(c, z, 0, q * 0.03f, 0xFFB9B3A5);
            if (p == 0 || p == 8) icon(c, "star", inset(z, q * 0.16f), p ? 0xFF9A93A8 : 0xFFFFFFFF);
        }
        for (int p = 51; p < 56; p++) {
            float cx, cy;
            l_place(k, 0, p, &cx, &cy);
            fill(c, R(cx * q, cy * q, q, q), LCOL[k]),
                round_line(c, R(cx * q, cy * q, q, q), 0, q * 0.03f, DARKER(LCOL[k], 0.2f));
        }
        static const float TX[] = { 6, 6, 9, 9, 6 }, TY[] = { 9, 6, 6, 9, 9 };
        p_begin(c), p_move(TX[k] * q, TY[k] * q), p_line(TX[k + 1] * q, TY[k + 1] * q), p_line(7.5f * q, 7.5f * q),
            p_close(), p_fill(LCOL[k]);
    }
}

static void l_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 210);
    round_grad(u->c, r, 0, 0xFF4A6A8A, 0xFF22344A);
    struct view v = view_begin(u, inset(r, 6), 640, 640);
    struct canvas *c = u->c;
    double t = now_s();
    float q = 40, age = P.anim && !headless ? t - L.t : 9;
    c->ox += 20, c->oy += 20;
    l_board(c, q);
    int k = L.turn_;
    bool man = L.plays[k] == 1, busy = L.state == L_ROLLING || L.state == L_MOVE;
    float gx = (VX - 20) / q, gy = (VY - 20) / q;
    int click = -1;
    // whose turn it is
    round_line(c, R((k == 0 || k == 3 ? 0 : 9) * q + 3, (k < 2 ? 0 : 9) * q + 3, 6 * q - 6, 6 * q - 6), 8, 5,
        alpha(0xFFFFFFFF, 0.6f + 0.4f * sinf(t * 5)));
    int order[16];
    for (int i = 0; i < 16; i++) order[i] = i;
    for (int i = 0; i < 16; i++) {
        int o = i / 4, j = i % 4;
        float x, y;
        if (!L.plays[o]) continue;
        l_place(o, j, L.at[o][j], &x, &y);
        if (L.state == L_MOVE && o == k && j == L.piece) {
            float f = L.from < 0 ? clampf(age / 0.25f, 0, 1) : MIN(age / 0.13f, L.to - L.from);
            int a = (int)f;
            float x1, y1;
            l_place(o, j, L.from < 0 ? -1 : L.from + a, &x, &y),
                l_place(o, j, L.from < 0 ? 0 : MIN(L.from + a + 1, L.to), &x1, &y1);
            float g = L.from < 0 ? f : f - a;
            L.x[o][j] = lerpf(x, x1, g), L.y[o][j] = lerpf(y, y1, g) - 0.35f * sinf(g * 3.14f);
            static int heard = -1;
            if (heard != a) heard = a, sfx_pitch(SFX_TICK, 1 + a * 0.05f);
            continue;
        }
        int same = 0, mine = 0;  // several at one place stand beside each other
        for (int n = 0; n < 16; n++) {
            float a, b;
            if (!L.plays[n / 4] || L.at[n / 4][n % 4] < 0 || L.at[n / 4][n % 4] > 55) continue;
            l_place(n / 4, n % 4, L.at[n / 4][n % 4], &a, &b);
            if (fabsf(a - x) + fabsf(b - y) < 0.1f) mine += n < i, same++;
        }
        if (same > 1 && L.at[o][j] >= 0 && L.at[o][j] < 56)
            x += (mine - (same - 1) / 2.0f) * 0.32f, y += (mine % 2 - 0.5f) * 0.22f;
        float f = P.anim && !headless ? 1 - expf(-14 * MAX(G.dt, 0.016f)) : 1;
        if (fabsf(x - L.x[o][j]) + fabsf(y - L.y[o][j]) > 0.01f)
            L.x[o][j] += (x - L.x[o][j]) * f, L.y[o][j] += (y - L.y[o][j]) * f, ui_wake(u, 0.016);
    }
    for (int i = 1; i < 16; i++)  // from the back to the front
        for (int j = i; j > 0 && L.y[order[j] / 4][order[j] % 4] < L.y[order[j - 1] / 4][order[j - 1] % 4]; j--) {
            int z = order[j];
            order[j] = order[j - 1], order[j - 1] = z;
        }
    for (int i = 0; i < 16; i++) {
        int o = order[i] / 4, j = order[i] % 4;
        if (!L.plays[o]) continue;
        float x = (L.x[o][j] + 0.5f) * q, y = (L.y[o][j] + 0.62f) * q, up = 0;
        bool can = L.state == L_CHOOSE && man && o == k && l_can(k, j, L.dice);
        if (can) {
            up = 5 * fabsf(sinf(t * 5)), ring(c, x, y, 18, 3, alpha(0xFF20243A, 0.7f));
            if (fabsf(gx * q - x) < 16 && gy * q > y - 40 && gy * q < y + 14)
                up = 8, u->cursor = CUR_HAND, click = VCLICK ? j : click;
        }
        token(c, x, y - up, L.at[o][j] == 56 ? 8 : 12, LCOL[o]);
    }
    // the die lies in the yard of the player
    float dx = (k == 0 || k == 3 ? 3 : 12) * q, dy = (k < 2 ? 3 : 12) * q;
    bool roll = false, on = hypotf(gx * q - dx, gy * q - dy) < 26;
    if (L.state == L_ROLLING && age < 0.6f) {
        float f = age / 0.6f;
        die(c, dx + 20 * sinf(age * 24) * (1 - f), dy - 40 * fabsf(sinf(f * 9)) * (1 - f), 40, 1 + (int)(age * 23) % 6,
            age * 11 * (1 - f * 0.5f));
    } else die(c, dx, dy, on && man && L.state == L_ROLL ? 43 : 40, L.dice, 0);
    if (L.state == L_ROLL && man) ring(c, dx, dy, 32 + 2 * sinf(t * 5), 3, 0xB020243A);
    bits_draw(c, 300);
    view_end(u, &v);
    if (G.dt > 0 && !G.over) {
        if (L.state == L_ROLL) {
            roll = man ? (VCLICK && on) || game_key(u, ' ') || game_key(u, KEY_ENTER) : age > 0.45f;
            if (roll) L.state = L_ROLLING, L.t = t, L.dice = 1 + rnd(6), *L.note = 0, sfx(SFX_ROLL);
        } else if (L.state == L_ROLLING && age > 0.75f) {
            int n = 0, one = -1;
            L.sixes = L.dice == 6 ? L.sixes + 1 : 0;
            for (int i = 0; i < 4; i++)
                if (l_can(k, i, L.dice)) n++, one = i;
            bool alike = true;  // all that can move stand at the same place
            for (int i = 0; i < 4; i++) alike &= !l_can(k, i, L.dice) || L.at[k][i] == L.at[k][one];
            if (L.sixes > 2)
                snprintf(L.note, sizeof(L.note), "Three sixes: the turn is over"), sfx(SFX_BAD), L.state = L_NEXT,
                                                                                                 L.t = t;
            else if (!n) L.state = L_NEXT, L.t = t;
            else if (n == 1 || alike) l_take(one);
            else L.state = L_CHOOSE, L.t = t;
        } else if (L.state == L_NEXT && age > 0.55f) l_next(false);
        else if (L.state == L_CHOOSE) {
            if (!man && age > 0.35f) l_take(l_choice(k, L.dice));
            else if (man && click >= 0) l_take(click);
            for (int i = 0; i < 4 && man; i++)
                if (game_key(u, '1' + i) && l_can(k, i, L.dice)) l_take(i);
        } else if (L.state == L_MOVE && age > (L.from < 0 ? 0.25f : 0.13f * (L.to - L.from))) {
            int h = l_hits(k, L.to);
            bool again = L.dice == 6;
            L.at[k][L.piece] = L.to;
            for (; (h = l_hits(k, L.to)) >= 0; again = true) {
                bits((L.x[k][L.piece] + 0.5f) * q, (L.y[k][L.piece] + 0.5f) * q, 18, 150, 5, 0.7f, LCOL[h / 4]);
                snprintf(L.note, sizeof(L.note), "%s sends %s home", LNAME[k], LNAME[h / 4]);
                L.at[h / 4][h % 4] = -1, sfx(SFX_BOOM);
            }
            if (L.to == 56) again = true, sfx(SFX_COIN), bits(7.5f * q, 7.5f * q, 24, 170, 5, 0.9f, LCOL[k]);
            int home = 0, left = 0;
            for (int i = 0; i < 4; i++) home += L.at[k][i] == 56;
            if (home == 4)
                L.place[k] = ++L.done, again = false, snprintf(L.note, sizeof(L.note), "%s is home", LNAME[k]);
            for (int i = 0; i < 4; i++) left += L.plays[i] && !L.place[i];
            if (home == 4 && (left < 2 || G.mode == 0 || (G.mode == 1 && (k == 0 || L.done == 1)))) {
                bool won = G.mode > 1 || k == 0;
                game_end(won, won ? sfmt("%s wins!", LNAME[k]) : sfmt("%s is home first", LNAME[k]),
                    won ? "All four pieces are home." : "Good luck next time.");
            } else l_next(again);
        }
        ui_wake(u, busy || L.state == L_CHOOSE || L.state == L_ROLL ? 0.02 : 0.1);
    }
    if (!s.row) {
        text_in(u->c, cut_top(&s.r, 28), 0, F_BOLD, T.fs + 1,
            G.over    ? ""
                : man ? (L.state == L_ROLL            ? "Throw the die (Space)"
                                : L.state == L_CHOOSE ? "Which piece?"
                                                      : "")
                      : sfmt("%s plays", LNAME[k]),
            T.text);
        text_wrap(u->c, cut_top(&s.r, 40), 0, F_REG, T.fs, L.note, T.dim);
    }
    for (int i = 0; i < 4; i++) {
        if (!L.plays[i]) continue;
        int home = 0;
        for (int j = 0; j < 4; j++) home += L.at[i][j] == 56;
        side_fact(u, &s,
            sfmt("%s%s", LNAME[i],
                L.plays[i] == 2  ? ""
                    : G.mode < 2 ? " (you)"
                                 : ""),
            sfmt("%d home", home));
    }
}

static void l_tile(struct canvas *c, float t) {
    struct canvas o = *c;
    c->ox += 30, c->oy -= 6;
    l_board(c, 7.4f);
    token(c, 26, 24, 3.4f, LCOL[0]), token(c, 85, 18, 3.4f, LCOL[1]), token(c, 90, 96, 3.4f, LCOL[2]),
        token(c, 48 + 7.4f * floorf(fmodf(t, 4)) * 0, 60 - 7.4f * floorf(fmodf(t, 5)), 3.4f, LCOL[3]);
    die(c, 55.5f, 56, 17, 1 + (int)(t * 1.2f + 4) % 6, 0.2f);
    *c = o;
}

const struct game GS_BOARD[] = { { "checkers", "Checkers", "Jump over them all", G_BOARD, 0xFF5B8A68, 0xFF2C4A38,
                                     "Easy|Middle|Hard|Two players",
                                     "Click\ta piece, then its place\nMust take\twhoever can take has to\nZ\ttake back",
                                     RES_WINS, NULL, k_start, k_frame, k_tile, true, s_save, s_load },
    { "four", "Four in a Row", "Four of your colour in one line", G_BOARD, 0xFFAFD6F8, 0xFFE8F3FD,
        "Easy|Middle|Hard|Two players", "Click\tdrop a piece\nArrows, Space\twithout the mouse\nZ\ttake back", RES_WINS,
        NULL, f_start, f_frame, f_tile, true, s_save, s_load },
    { "reversi", "Reversi", "Turn the pieces of the other side", G_BOARD, 0xFF2F9C63, 0xFF1F7A4A,
        "Easy|Middle|Hard|Two players", "Click\ta marked place\nZ\ttake back", RES_WINS, NULL, r_start, r_frame, r_tile,
        true, s_save, s_load },
    { "ludo", "Ludo", "Bring your four pieces home first", G_BOARD, 0xFF4A6A8A, 0xFF22344A,
        "Against one|Against three|Two players|Four players",
        "Space or click\tthrow the die\nClick or 1 to 4\tmove a piece\nSix\tone more throw\nStar\ta safe place",
        RES_WINS, NULL, l_start, l_frame, l_tile, true, l_save, l_load },
    { 0 } };

#ifdef VX_HOST
int board_check(void);
int board_check(void) {  // the numbers of positions are known; and the harder level has to win
    static const struct {
        const struct rules *r;
        void (*start)(void);
        int d;
        long n;
        const char *name;
    } Q[] = { { &CHECKERS, k_start, 6, 36768 }, { &FOUR, f_start, 6, 117649 }, { &REVERSI, r_start, 6, 8200 } };
    static const char *const NAME[] = { "checkers", "four", "reversi" };
    int bad = 0;
    for (int g = 0; g < 3; g++) {
        Q[g].start();
        struct bd *l = malloc(400000 * sizeof(*l)), *m = malloc(400000 * sizeof(*m));
        long n = 1;
        l[0] = S.b;
        for (int d = 0; d < Q[g].d; d++) {
            long k = 0;
            for (long i = 0; i < n; i++) {
                struct mv w[80];
                for (int j = Q[g].r->moves(&l[i], w); j-- && k < 400000;) m[k] = l[i], Q[g].r->make(&m[k++], &w[j]);
            }
            struct bd *x = l;
            l = m, m = x, n = k;
        }
        if (n != Q[g].n) printf("%s: %ld positions after %d moves instead of %ld\n", NAME[g], n, Q[g].d, Q[g].n), bad++;
        free(l), free(m);
        int won = 0;
        for (int k = 0; k < 4; k++) {
            Q[g].start();
            struct mv w[80];
            int moves = 0;
            for (; moves < 200 && Q[g].r->moves(&S.b, w); moves++) {
                A.r = Q[g].r, A.b = S.b, A.level = (S.b.side > 0) == (k & 1) ? 1 : 0, A.rnd = 1;
                think(NULL);
                Q[g].r->make(&S.b, &A.best);
            }
            int v = Q[g].r->value(&S.b, !Q[g].r->moves(&S.b, w)) * S.b.side * (k & 1 ? 1 : -1);
            won += v > 0 ? 2 : v == 0;
        }
        printf("%s: the middle level gets %d of 8 points against the easy one\n", NAME[g], won);
        bad += won < 5;
    }
    return bad;
}
#endif
