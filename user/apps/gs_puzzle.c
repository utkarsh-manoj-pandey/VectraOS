// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, puzzles: Sudoku, sliding tiles, a warehouse, jewels, bubbles, hidden pictures, five letters.
#include "gs.h"

static void poly(float x, float y, float r, int n, float rot) {
    for (int i = 0; i < n; i++) {
        float a = rot + i * 6.2831853f / n;
        if (i) p_line(x + cosf(a) * r, y + sinf(a) * r);
        else p_move(x + cosf(a) * r, y + sinf(a) * r);
    }
    p_close();
}

// ---- Sudoku -------------------------------------------------------------------------------------
static struct {
    u8 v[81], sol[81], given[81];
    u16 note[81];
    int sel, hints, nu;
    bool pen;
    double hot;  // when the last number was set
    struct {
        u8 at, v;
        u16 note;
    } undo[500];
} K;

static u16 k_free(const u8 *g, int i) {  // the numbers that fit there, as bits 1 to 9
    u16 m = 0;
    int x = i % 9, y = i / 9, bx = x / 3 * 3, by = y / 3 * 3;
    for (int k = 0; k < 9; k++) m |= 1 << g[y * 9 + k] | 1 << g[k * 9 + x] | 1 << g[(by + k / 3) * 9 + bx + k % 3];
    return ~m & 0x3FE;
}

static int k_solve(u8 *g, int limit) {  // counts solutions up to a limit; with the limit 1 it stays in g
    int at = -1, least = 10, found = 0, off = rnd(9);
    u16 bits_ = 0;
    for (int i = 0; i < 81; i++) {
        if (g[i]) continue;
        u16 m = k_free(g, i);
        int c = __builtin_popcount(m);
        if (c < least) least = c, at = i, bits_ = m;
    }
    if (at < 0) return 1;
    for (int k = 0; k < 9 && found < limit; k++) {
        int v = (k + off) % 9 + 1;
        if (!(bits_ >> v & 1)) continue;
        g[at] = v;
        found += k_solve(g, limit - found);
        if (limit == 1 && found) return 1;
        g[at] = 0;
    }
    return found;
}

static int k_cell(int unit, int k) {  // rows, columns, boxes
    int n = unit % 9;
    return unit < 9 ? n * 9 + k : unit < 18 ? k * 9 + n : n / 3 * 27 + n % 3 * 3 + k / 3 * 9 + k % 3;
}

static bool k_easy(const u8 *p) {  // two rules are enough: only one number fits, or it fits only here
    u8 g[81];
    memcpy(g, p, 81);
    for (bool news = true; news;) {
        news = false;
        for (int i = 0; i < 81; i++) {
            u16 m = g[i] ? 0 : k_free(g, i);
            if (m && !(m & (m - 1))) g[i] = __builtin_ctz(m), news = true;
        }
        for (int unit = 0; unit < 27; unit++)
            for (int v = 1; v < 10; v++) {
                int n = 0, at = 0;
                for (int k = 0; k < 9; k++) {
                    int i = k_cell(unit, k);
                    if (!g[i] && k_free(g, i) >> v & 1) n++, at = i;
                }
                if (n == 1) g[at] = v, news = true;
            }
    }
    return !memchr(g, 0, 81);
}

static void k_make(int mode) {
    static const int LEFT[] = { 42, 34, 29, 25 };
    for (int tries = 0;; tries++) {
        u8 g[81] = { 0 }, order[81];
        for (int b = 0; b < 81; b += 30) {  // three boxes that do not touch each other can be anything
            u8 n[9] = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
            for (int i = 8; i > 0; i--) {
                int j = rnd(i + 1), t = n[i];
                n[i] = n[j], n[j] = t;
            }
            for (int i = 0; i < 9; i++) g[b + i / 3 * 9 + i % 3] = n[i];
        }
        k_solve(g, 1);
        memcpy(K.sol, g, 81);
        for (int i = 0; i < 81; i++) order[i] = i;
        for (int i = 80; i > 0; i--) {
            int j = rnd(i + 1), t = order[i];
            order[i] = order[j], order[j] = t;
        }
        int left = 81;
        for (int i = 0; i < 81 && left > LEFT[mode]; i++) {
            u8 t[81];
            memcpy(t, g, 81);
            t[order[i]] = 0;
            if (mode < 2 && !k_easy(t)) continue;
            if (k_solve(t, 2) != 1) continue;
            g[order[i]] = 0, left--;
        }
        if (tries < 12 && (left > LEFT[mode] + 2 || (mode > 1 && k_easy(g)))) continue;
        memcpy(K.v, g, 81);
        for (int i = 0; i < 81; i++) K.given[i] = g[i] != 0;
        return;
    }
}

static void k_start(void) {
    memset(&K, 0, sizeof(K));
    K.sel = 40;
    k_make(G.mode);
}

static int k_save(char *b, int n) {
    int o = 0;
    for (int i = 0; i < 81; i++) b[o++] = K.given[i] ? '0' + K.v[i] : '.';
    b[o++] = '\n';
    for (int i = 0; i < 81; i++) b[o++] = '0' + K.v[i];
    b[o++] = '\n';
    for (int i = 0; i < 81; i++) o += snprintf(b + o, n - o, "%x ", K.note[i]);
    return o;
}

static bool k_load(char *b) {
    memset(&K, 0, sizeof(K));
    K.sel = 40;
    if (strlen(b) < 164 + 81) return false;
    for (int i = 0; i < 81; i++) {
        K.given[i] = b[i] >= '1' && b[i] <= '9';
        K.sol[i] = K.given[i] ? b[i] - '0' : 0;
        K.v[i] = CLAMP(b[82 + i] - '0', 0, 9);
    }
    char *p = b + 164;
    for (int i = 0; i < 81; i++) K.note[i] = strtoul(p, &p, 16);
    return k_solve(K.sol, 1) == 1;
}

static void k_set(int i, int v, u16 note) {
    if (K.given[i]) return;
    if (K.nu == LEN(K.undo)) memmove(K.undo, K.undo + 1, sizeof(K.undo) - sizeof(*K.undo)), K.nu--;
    K.undo[K.nu].at = i, K.undo[K.nu].v = K.v[i], K.undo[K.nu++].note = K.note[i];
    K.v[i] = v, K.note[i] = note;
    K.hot = now_s();
    sfx(v ? SFX_CLICK : SFX_TICK);
    if (!memcmp(K.v, K.sol, 81))
        game_end(
            true, "Solved!", K.hints ? sfmt("With %d hint%s.", K.hints, K.hints > 1 ? "s" : "") : "Without any help.");
}

static bool k_clash(int i) {
    int v = K.v[i];
    if (!v) return false;
    K.v[i] = 0;
    bool ok = k_free(K.v, i) >> v & 1;
    K.v[i] = v;
    return !ok;
}

static void k_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 216);
    float z = floorf(MIN(r.w, r.h) - 36);
    struct rect b = center(r, z, z);
    float q = z / 9;
    int n[10] = { 0 }, sv = K.v[K.sel];
    for (int i = 0; i < 81; i++) n[K.v[i]]++;
    shadow(u->c, b, 12, 24, 6, 0x40000000);
    round_fill(u->c, inset(b, -5), 12, T.card | 0xFF000000);
    round_line(u->c, inset(b, -5), 12, 1, T.line);
    int put = -1;
    if (G.dt > 0) {
        static const int DX[] = { -1, 1, 0, 0 }, DY[] = { 0, 0, -1, 1 },
                         KEY[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN };
        for (int d = 0; d < 4; d++)
            if (ui_key(u, 0, KEY[d])) K.sel = (K.sel / 9 + DY[d] + 9) % 9 * 9 + (K.sel % 9 + DX[d] + 9) % 9;
        for (int v = 0; v < 10; v++)
            if (ui_key(u, 0, '0' + v)) put = v;
        if (ui_key(u, 0, KEY_DELETE)) put = 0;
        if (ui_key(u, 0, 'N')) K.pen = !K.pen;
    }
    for (int i = 0; i < 81; i++) {
        struct rect c = R(b.x + i % 9 * q, b.y + i / 9 * q, q, q);
        int h = ui_hit(u, 2000 + i, c);
        if (h & H_PRESS && G.dt > 0) K.sel = i;
        bool same = i % 9 == K.sel % 9 || i / 9 == K.sel / 9 || (i / 27 == K.sel / 27 && i % 9 / 3 == K.sel % 9 / 3);
        color bg = i == K.sel    ? alpha(T.accent, 0.42f)
            : sv && K.v[i] == sv ? alpha(T.accent, 0.24f)
            : same               ? alpha(T.accent, 0.08f)
            : h & H_HOVER        ? T.hover
                                 : 0;
        if (bg) fill(u->c, c, bg);
        if (!G.dt && !G.over) continue;
        if (K.v[i]) {
            bool bad = k_clash(i);
            float k = i == K.sel && P.anim && !headless ? clampf((now_s() - K.hot) * 6, 0, 1) : 1;
            if (k < 1) ui_wake(u, 0.016);
            text_in(u->c, c, A_CENTER, K.given[i] ? F_BOLD : F_MED, q * (0.52f + 0.2f * (1 - k)), sfmt("%d", K.v[i]),
                bad ? T.bad
                    : K.given[i] ? T.text
                                 : T.accent);
        } else if (K.note[i]) {
            u16 can = k_free(K.v, i);
            for (int v = 1; v < 10; v++)
                if (K.note[i] >> v & 1 && can >> v & 1)
                    text_in(u->c,
                        R(c.x + 2 + (v - 1) % 3 * (q - 4) / 3, c.y + 2 + (v - 1) / 3 * (q - 4) / 3, (q - 4) / 3,
                            (q - 4) / 3),
                        A_CENTER, F_REG, q * 0.21f, sfmt("%d", v), v == sv ? T.accent : T.dim);
        }
    }
    for (int i = 0; i < 10; i++) {
        float w = i % 3 ? 1 : 2;
        color col = i % 3 ? T.line : alpha(T.text, 0.55f);
        fill(u->c, R(b.x + i * q - w / 2, b.y, w, z), col), fill(u->c, R(b.x, b.y + i * q - w / 2, z, w), col);
    }
    if (s.row) {
        for (int v = 1; v < 10; v++) {
            struct rect c = cut_left(&s.r, MIN(36, (s.r.w - 90) / (10 - v)));
            if (button(u, inset2(c, 2, 0), sfmt("%d", v), n[v] >= 9 ? B_OFF : 0) && G.dt > 0) put = v;
        }
        side_gap(&s, 0);
    } else {
        struct rect g = cut_top(&s.r, 180);
        float w = (g.w - 16) / 3;
        for (int v = 1; v < 10; v++) {
            struct rect c = R(g.x + (v - 1) % 3 * (w + 8), g.y + (v - 1) / 3 * 60, w, 52);
            if (button(u, c, "", (n[v] >= 9 ? B_OFF : 0) | (sv == v ? B_ON : 0)) && G.dt > 0) put = v;
            text_in(u->c, R(c.x, c.y + 4, c.w, 28), A_CENTER, F_BOLD, 20, sfmt("%d", v),
                n[v] >= 9   ? T.faint
                    : K.pen ? T.dim
                            : T.text);
            text_in(u->c, R(c.x, c.y + 31, c.w, 14), A_CENTER, F_REG, 10.5f,
                n[v] < 9 ? sfmt("%d left", 9 - n[v]) : "done", T.faint);
        }
        side_gap(&s, 6);
    }
    if (side_button(u, &s, "edit|Notes (N)", K.pen ? B_ON : 0)) K.pen = !K.pen;
    if (side_button(u, &s, "undo|Undo (Z)", K.nu ? 0 : B_OFF) || (K.nu && game_undo(u))) {
        K.nu--;
        int i = K.sel = K.undo[K.nu].at;
        K.v[i] = K.undo[K.nu].v, K.note[i] = K.undo[K.nu].note;
    }
    if (side_button(u, &s, "eraser|Clear", 0)) put = 0;
    if (side_button(u, &s, "bulb|Hint", 0) && G.dt > 0) {  // the chosen place, or the easiest one
        int at = !K.v[K.sel] || k_clash(K.sel) || K.v[K.sel] != K.sol[K.sel] ? K.sel : -1;
        for (int c = 1; c < 10 && at < 0; c++)
            for (int i = 0; i < 81 && at < 0; i++)
                if (!K.v[i] && __builtin_popcount(k_free(K.v, i)) <= c) at = i;
        if (at >= 0) K.sel = at, K.hints++, k_set(at, K.sol[at], 0);
    }
    if (put >= 0 && !G.over && !K.given[K.sel]) {
        if (!put) k_set(K.sel, 0, 0);
        else if (K.pen && !K.v[K.sel]) k_set(K.sel, 0, K.note[K.sel] ^ 1 << put);
        else k_set(K.sel, K.v[K.sel] == put ? 0 : put, K.note[K.sel]);
    }
}

static void k_tile(struct canvas *c, float t) {
    round_fill(c, R(38, 8, 84, 84), 5, 0xFFF7F8FF);
    static const char S[] = "5.26.7.1..4.9..837...1.5.2";
    int on = (int)(t * 1.5f) % 9;
    fill(c, R(38 + on % 3 * 28, 8 + on / 3 * 28, 28, 28), 0xFFDCE3FF);
    for (int i = 0; i < 4; i++)
        fill(c, R(37.4f + i * 28, 8, 1.2f, 84), 0xFF5A6AA8), fill(c, R(38, 7.4f + i * 28, 84, 1.2f), 0xFF5A6AA8);
    for (int i = 0; i < 9; i++)
        if (S[i * 2] != '.')
            text_in(c, R(38 + i % 3 * 28, 8 + i / 3 * 28, 28, 28), A_CENTER, F_BOLD, 17, sfmt("%c", S[i * 2]),
                i % 2 ? 0xFF6A5CF0 : 0xFF2A2F55);
}

// ---- sliding tiles ------------------------------------------------------------------------------
static struct {
    u8 t[25];
    int n, moves;
    float x[25], y[25];
    struct image *pic;
    int picture;
} V;

static bool v_done(void) {
    for (int i = 0; i < V.n * V.n - 1; i++)
        if (V.t[i] != i + 1) return false;
    return true;
}

static bool v_push(int i) {  // everything between this tile and the gap moves by one
    int n = V.n, e = 0;
    while (V.t[e]) e++;
    if (i == e || (i / n != e / n && i % n != e % n)) return false;
    int d = i / n == e / n ? (i > e ? 1 : -1) : i > e ? n : -n;
    for (; e != i; e += d) V.t[e] = V.t[e + d], V.moves++;
    V.t[i] = 0;
    return true;
}

static void v_start(void) {
    V.n = 3 + G.mode;
    int n = V.n, last = -1;
    for (int i = 0; i < n * n; i++) V.t[i] = (i + 1) % (n * n);
    do {
        for (int k = 0; k < 90 * n; k++) {
            int e = 0, d = rnd(4), i;
            while (V.t[e]) e++;
            i = d == 0 && e % n           ? e - 1
                : d == 1 && e % n < n - 1 ? e + 1
                : d == 2 && e >= n        ? e - n
                : d == 3 && e < n * n - n ? e + n
                                          : -1;
            if (i >= 0 && i != last) last = e, v_push(i);
        }
    } while (v_done());
    V.moves = 0;
    for (int i = 0; i < n * n; i++) V.x[V.t[i]] = i % n, V.y[V.t[i]] = i / n;
}

static int v_save(char *b, int n) {
    int o = snprintf(b, n, "%d", V.moves);
    for (int i = 0; i < V.n * V.n; i++) o += snprintf(b + o, n - o, " %d", V.t[i]);
    return o;
}

static bool v_load(char *b) {
    V.moves = strtol(b, &b, 10);
    u32 seen = 0;
    for (int i = 0; i < V.n * V.n; i++)
        V.t[i] = CLAMP(strtol(b, &b, 10), 0, V.n * V.n - 1), seen |= 1u << V.t[i], V.x[V.t[i]] = i % V.n,
        V.y[V.t[i]] = i / V.n;
    return seen == (1u << V.n * V.n) - 1;
}

static void v_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 190);
    round_grad(u->c, r, 0, T.dark ? 0xFF232743 : 0xFFDDE4FA, T.dark ? 0xFF14162A : 0xFFB9C6EE);
    struct view v = view_begin(u, inset(r, 14), 500, 500);
    struct canvas *c = u->c;
    int n = V.n, go = -1;
    round_grad(c, R(4, 4, 492, 492), 22, 0xFF9A6B45, 0xFF6E4527);
    round_fill(c, R(16, 16, 468, 468), 12, 0xFF2B1B12);
    float q = 460.0f / n;
    if (V.picture && !V.pic) V.pic = image_new(460, 460), wallpaper_draw(P.wallpaper, V.pic);
    int e = 0;
    while (V.t[e]) e++;
    if (game_key(u, KEY_LEFT) && e % n < n - 1) go = e + 1;
    if (game_key(u, KEY_RIGHT) && e % n) go = e - 1;
    if (game_key(u, KEY_UP) && e < n * n - n) go = e + n;
    if (game_key(u, KEY_DOWN) && e >= n) go = e - n;
    if (VCLICK && VX > 20 && VY > 20 && VX < 480 && VY < 480) go = (int)((VY - 20) / q) * n + (int)((VX - 20) / q);
    if (go >= 0 && !G.over && v_push(go)) {
        sfx(SFX_DROP);
        G.score = V.moves;
        if (v_done()) game_end(true, "In order!", sfmt("%d moves in %d:%02d.", V.moves, (int)G.t / 60, (int)G.t % 60));
    }
    bool moving = false;
    for (int i = 0; i < n * n; i++) {
        int k = V.t[i];
        if (!k && !G.over) continue;
        if (!k) k = n * n;
        float *px = &V.x[V.t[i]], *py = &V.y[V.t[i]], f = P.anim && !headless ? 1 - expf(-22 * MAX(G.dt, 0.016f)) : 1;
        *px += (i % n - *px) * f, *py += (i / n - *py) * f;
        if (fabsf(*px - i % n) + fabsf(*py - i / n) > 0.004f) moving = true;
        else *px = i % n, *py = i / n;
        struct rect b = inset(R(20 + *px * q, 20 + *py * q, q, q), 2);
        bool right = k == i + 1;
        if (V.picture && V.pic) {
            struct box old = clip_to(c, b);
            draw_image(c, V.pic, R(b.x - (k - 1) % n * q, b.y - (k - 1) / n * q, 460, 460), 0, 1);
            c->clip = old;
            round_line(c, b, 2, 2, 0x60FFFFFF);
            text_in(c, inset(b, 7), 0, F_BOLD, 13, "", 0);
        } else {
            color a = hsv(0.58f + 0.36f * (k - 1) / (n * n), 0.62f, 0.93f);
            panel3d(c, R(b.x, b.y, b.w, b.h - 4), 12, a);
            text_in(c, R(b.x, b.y, b.w, b.h - 4), A_CENTER, F_BOLD, q * 0.4f, sfmt("%d", k), 0xFFFFFFFF);
            if (right) disc(c, b.x + b.w - 14, b.y + 14, 3.5f, 0xB0FFFFFF);
        }
    }
    view_end(u, &v);
    if (moving) ui_wake(u, 0.016);
    side_fact(u, &s, "Moves", sfmt("%d", V.moves));
    side_fact(u, &s, "Time", sfmt("%d:%02d", (int)G.t / 60, (int)G.t % 60));
    side_gap(&s, 10);
    if (side_button(u, &s, V.picture ? "layers|Numbers" : "image|Picture", 0)) V.picture = !V.picture;
}

static void v_tile(struct canvas *c, float t) {
    static const u8 T_[] = { 1, 2, 3, 4, 5, 6, 7, 0, 8 };
    round_grad(c, R(36, 6, 88, 88), 7, 0xFF9A6B45, 0xFF6E4527), round_fill(c, R(41, 11, 78, 78), 4, 0xFF2B1B12);
    float k = smooth(fmodf(t, 2) * 2 - 1);
    for (int i = 0; i < 9; i++) {
        if (!T_[i]) continue;
        float x = i % 3 - (i == 8 ? k : 0);
        struct rect b = inset(R(42 + x * 25.4f, 12 + i / 3 * 25.4f, 25.4f, 25.4f), 1);
        panel3d(c, R(b.x, b.y, b.w, b.h - 1.5f), 4, hsv(0.58f + 0.04f * T_[i], 0.62f, 0.93f));
        text_in(c, b, A_CENTER, F_BOLD, 12, sfmt("%d", T_[i]), 0xFFFFFFFF);
    }
}

// ---- the warehouse: push every box to its place ---------------------------------------------------
// Rooms are made here, from the number of the level: a random room with boxes on their places, then all ways to pull
// them away again are tried out, and the farthest one is where the player begins. So every room can be solved.
typedef u64 cells;  // 8 x 8 places
static struct {
    cells floor, goal, box;
    int at, face, level, top, nm, need;
    char m[2000];  // the way so far: 0-3 a step, 4-7 a push
    float px, py, bx[64], by[64], walk, gone;
    int path[64], np;
} O;
static u32 o_seed;
static int o_rnd(int n) {
    o_seed = o_seed * 1664525u + 1013904223u;
    return (o_seed >> 12) % n;
}

#define BIT(i) (1ull << (i))
static cells o_step(cells s, int d) {
    return d == 0 ? s >> 1 & 0x7F7F7F7F7F7F7F7Full : d == 1 ? s << 1 & 0xFEFEFEFEFEFEFEFEull : d == 2 ? s >> 8 : s << 8;
}
static cells o_reach(cells from, cells open) {
    for (cells was = 0; was != from;) {
        was = from;
        for (int d = 0; d < 4; d++) from |= o_step(from, d) & open;
    }
    return from;
}

struct ost {
    cells box;
    u8 at;
};
static cells o_room(int w, int h, int walls) {
    for (;;) {
        cells f = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) f |= BIT(y * 8 + x);
        for (int k = 0; k < walls; k++) {
            int x = o_rnd(w), y = o_rnd(h), kind = o_rnd(3);
            f &= ~BIT(y * 8 + x);
            if (kind == 1 && x + 1 < w) f &= ~BIT(y * 8 + x + 1);
            if (kind == 2 && y + 1 < h) f &= ~BIT(y * 8 + x + 8);
        }
        if (__builtin_popcountll(f) < w * h * 6 / 10 || !f) continue;
        if (o_reach(f & -f, f) == f) return f;
    }
}

static int o_farthest(cells floor, cells goal, cells *box, int *at) {  // the number of pushes from there
    enum { MAXS = 24000, NH = 65536 };
    struct ost *q = malloc(MAXS * sizeof(*q));
    int *hash = calloc(NH, sizeof(int)), n = 0, i = 0, depth = 0, last = 0, end;
#define PUT(b, r)                                                                                       \
    do {                                                                                                \
        cells b_ = b;                                                                                   \
        int a_ = __builtin_ctzll(r), h_ = (b_ * 0x9E3779B97F4A7C15ull >> 40 ^ a_ * 977) % NH;           \
        while (hash[h_] && (q[hash[h_] - 1].box != b_ || q[hash[h_] - 1].at != a_)) h_ = (h_ + 1) % NH; \
        if (!hash[h_] && n < MAXS) q[n] = (struct ost){ b_, a_ }, hash[h_] = ++n;                       \
    } while (0)
    for (cells left = floor & ~goal; left;) {
        cells r = o_reach(left & -left, floor & ~goal);
        PUT(goal, r);
        left &= ~r;
    }
    end = n;
    while (i < n && n < MAXS) {
        if (i == end) depth++, last = end, end = n;
        cells b = q[i].box, r = o_reach(BIT(q[i].at), floor & ~b);
        i++;
        for (cells k = b; k; k &= k - 1) {
            cells one = k & -k;
            for (int d = 0; d < 4; d++) {
                cells p = o_step(one, d) & r, p2 = o_step(p, d) & floor & ~b;
                if (!p || !p2) continue;
                cells nb = (b & ~one) | p;
                PUT(nb, o_reach(p2, floor & ~nb));
            }
        }
    }
#undef PUT
    int good = -1, bad = 99;
    for (int k = last; k < n; k++) {  // of the farthest ones, the one with the least boxes at their place
        int on = __builtin_popcountll(q[k].box & goal);
        if (on < bad) bad = on, good = k;
    }
    *box = q[good].box, *at = q[good].at;
    free(q), free(hash);
    return depth * 4 - bad * 5;
}

static void o_make(int level) {
    int best = -999, nb = level < 4 ? 1 + level / 2 : MIN(2 + level / 7, 5), w = MIN(5 + level / 6, 8),
        h = MIN(4 + level / 5, 7);
    o_seed = level * 2654435761u + 12345;
    for (int k = 0; k < 8; k++) {
        cells f = o_room(w, h, 2 + w * h / 12), g = 0, b;
        int c, at;
        do c = o_rnd(64);
        while (!(f >> c & 1));
        g = BIT(c);
        for (int tries = 0; __builtin_popcountll(g) < nb && tries < 400; tries++) {
            int d = o_rnd(64);
            cells p = BIT(d) & f & ~g;
            bool near_ = false;
            for (int j = 0; j < 4; j++) near_ |= (o_step(p, j) & g) != 0;
            if (p && (near_ || tries > 200)) g |= p;
        }
        int v = o_farthest(f, g, &b, &at);
        if (v > best) best = v, O.floor = f, O.goal = g, O.box = b, O.at = at, O.need = v;
    }
}

static void o_start(void) {
    int level = MAX(O.level, 1), top = MAX(O.top, 1);
    memset(&O, 0, sizeof(O));
    O.level = level, O.top = top;
    o_make(level);
    O.px = O.at % 8, O.py = O.at / 8, O.face = 3;
    for (int i = 0; i < 64; i++) O.bx[i] = i % 8, O.by[i] = i / 8;
}

static bool o_go(int d) {
    static const int D[] = { -1, 1, -8, 8 };
    O.face = d;
    cells p = o_step(BIT(O.at), d) & O.floor;
    if (!p) return false;
    int to = O.at + D[d], push = 0;
    if (p & O.box) {
        if (!(o_step(p, d) & O.floor & ~O.box)) return false;
        O.box = (O.box & ~p) | o_step(p, d);
        O.bx[to + D[d]] = to % 8, O.by[to + D[d]] = to / 8;  // it slides from its old place
        push = 4;
    }
    O.at = to;
    if (O.nm < (int)sizeof(O.m) - 1) O.m[O.nm++] = '0' + d + push;
    return true;
}

static void o_back(void) {
    static const int D[] = { -1, 1, -8, 8 };
    if (!O.nm) return;
    int m = O.m[--O.nm] - '0', d = m & 3;
    O.m[O.nm] = 0;
    if (m > 3)
        O.box = (O.box & ~BIT(O.at + D[d])) | BIT(O.at), O.bx[O.at] = (O.at + D[d]) % 8, O.by[O.at] = (O.at + D[d]) / 8;
    O.at -= D[d], O.face = d, O.np = 0;
}

static int o_save(char *b, int n) { return snprintf(b, n, "%d %d %s", O.level, O.top, O.m); }

static bool o_load(char *b) {
    int n = 0;
    if (sscanf(b, "%d %d %n", &O.level, &O.top, &n) != 2) return false;
    O.level = CLAMP(O.level, 1, 9999), O.top = CLAMP(O.top, O.level, 9999);
    o_start();
    for (char *p = b + n; n && *p >= '0' && *p < '8'; p++)
        if (!o_go((*p - '0') & 3)) break;
    O.px = O.at % 8, O.py = O.at / 8;
    for (int i = 0; i < 64; i++) O.bx[i] = i % 8, O.by[i] = i / 8;
    return true;
}

static void o_way(int to) {  // the shortest way there without a push
    int from[64], q[64], n = 0;
    static const int D[] = { -1, 1, -8, 8 };
    memset(from, -1, sizeof(from));
    q[n++] = O.at, from[O.at] = 4;
    for (int i = 0; i < n; i++)
        for (int d = 0; d < 4; d++) {
            cells p = o_step(BIT(q[i]), d) & O.floor & ~O.box;
            if (!p || from[__builtin_ctzll(p)] >= 0) continue;
            q[n] = __builtin_ctzll(p), from[q[n++]] = d;
        }
    O.np = 0;
    if (from[to] < 0) return;
    for (int i = to; i != O.at; i -= D[from[i]]) O.path[O.np++] = from[i];
}

static void o_crate(struct canvas *c, float x, float y, float s, bool home) {
    color a = home ? 0xFF6FBF73 : 0xFFD79A55, d = DARKER(a, 0.42f);
    round_fill(c, R(x + s * 0.08f, y + s * 0.13f, s * 0.86f, s * 0.86f), s * 0.08f, 0x55000000);
    round_grad(c, R(x + s * 0.05f, y + s * 0.05f, s * 0.9f, s * 0.88f), s * 0.08f, LIGHTER(a, 0.2f), DARKER(a, 0.15f));
    for (int i = 1; i < 4; i++)
        fill(c, R(x + s * 0.12f, y + s * (0.05f + i * 0.22f), s * 0.76f, s * 0.025f), alpha(d, 0.7f));
    line(c, x + s * 0.17f, y + s * 0.17f, x + s * 0.83f, y + s * 0.81f, s * 0.1f, d),
        line(c, x + s * 0.17f, y + s * 0.17f, x + s * 0.83f, y + s * 0.81f, s * 0.06f, a);
    round_line(c, R(x + s * 0.09f, y + s * 0.09f, s * 0.82f, s * 0.8f), s * 0.05f, s * 0.09f, DARKER(a, 0.12f));
    round_line(c, R(x + s * 0.05f, y + s * 0.05f, s * 0.9f, s * 0.88f), s * 0.08f, s * 0.025f, d);
}

static void o_worker(struct canvas *c, float x, float y, float s, int face, float walk) {
    float cx = x + s / 2, b = y + s * 0.9f, st = sinf(walk * 9) * s * 0.07f, look = face == 0 ? -1 : face == 1 ? 1 : 0;
    round_fill(c, R(cx - s * 0.26f, b - s * 0.06f, s * 0.52f, s * 0.12f), s * 0.06f, 0x44000000);
    round_fill(c, R(cx - s * 0.16f, b - s * 0.18f + MAX(st, 0) * -1, s * 0.13f, s * 0.18f), s * 0.04f, 0xFF2B3357);
    round_fill(c, R(cx + s * 0.03f, b - s * 0.18f + MIN(st, 0), s * 0.13f, s * 0.18f), s * 0.04f, 0xFF2B3357);
    round_grad(c, R(cx - s * 0.23f, b - s * 0.5f, s * 0.46f, s * 0.38f), s * 0.12f, 0xFFFF9B4A, 0xFFE0662A);
    if (face != 2)
        fill(c, R(cx - s * 0.13f + look * s * 0.05f, b - s * 0.4f, s * 0.07f, s * 0.26f), 0xFFFFE07A),
            fill(c, R(cx + s * 0.06f + look * s * 0.05f, b - s * 0.4f, s * 0.07f, s * 0.26f), 0xFFFFE07A);
    disc(c, cx, b - s * 0.6f, s * 0.19f, 0xFFF3C9A2);
    p_begin(c), p_move(cx - s * 0.21f, b - s * 0.61f), p_arc(cx, b - s * 0.62f, s * 0.21f, s * 0.2f, 3.1416f, 6.2832f),
        p_close(), p_fill_grad(0xFFFFE27A, 0xFFF0B429, 0, b - s * 0.82f, 0, b - s * 0.6f);
    round_fill(c, R(cx - s * 0.25f + look * s * 0.05f, b - s * 0.64f, s * 0.5f, s * 0.05f), s * 0.02f, 0xFFE09A1E);
    if (face == 2) return;
    disc(c, cx - s * 0.065f + look * s * 0.07f, b - s * 0.545f, s * 0.026f, 0xFF2A2030),
        disc(c, cx + s * 0.065f + look * s * 0.07f, b - s * 0.545f, s * 0.026f, 0xFF2A2030);
}

static void o_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 200);
    round_grad(u->c, r, 0, 0xFF2C3350, 0xFF171A2C);
    int x0 = 8, x1 = 0, y0 = 8, y1 = 0;
    for (int i = 0; i < 64; i++)
        if (O.floor >> i & 1) x0 = MIN(x0, i % 8), x1 = MAX(x1, i % 8), y0 = MIN(y0, i / 8), y1 = MAX(y1, i / 8);
    int gw = x1 - x0 + 3, gh = y1 - y0 + 3;
    struct view v = view_begin(u, inset(r, 12), MAX(gw, 7) * 60, MAX(gh, 6) * 60);
    struct canvas *c = u->c;
    c->ox += (MAX(gw, 7) - gw) * 30 + (1 - x0) * 60, c->oy += (MAX(gh, 6) - gh) * 30 + (1 - y0) * 60;
    float mx = VX - (MAX(gw, 7) - gw) * 30 - (1 - x0) * 60, my = VY - (MAX(gh, 6) - gh) * 30 - (1 - y0) * 60;
#define OPEN(x, y) ((x) >= 0 && (y) >= 0 && (x) < 8 && (y) < 8 && O.floor >> ((y) * 8 + (x)) & 1)
    for (int y = -1; y < 9; y++)
        for (int x = -1; x < 9; x++) {
            if (OPEN(x, y)) {
                bool dark = (x + y) & 1;
                fill(c, R(x * 60, y * 60, 60, 60), dark ? 0xFFC9CFDF : 0xFFD5DAE7);
                if (!OPEN(x, y - 1)) round_grad(c, R(x * 60, y * 60, 60, 16), 0, 0x55202840, 0x00202840);
                if (O.goal >> (y * 8 + x) & 1) {
                    float k = 0.5f + 0.5f * sinf(G.t * 2.4f);
                    ring(c, x * 60 + 30, y * 60 + 30, 15, 4, 0xFFE8743B),
                        disc(c, x * 60 + 30, y * 60 + 30, 5 + k, 0xFFE8743B);
                }
                continue;
            }
            bool near_ = false;
            for (int k = 0; k < 9; k++) near_ |= OPEN(x + k % 3 - 1, y + k / 3 - 1);
            if (!near_) continue;
            struct rect q = R(x * 60, y * 60, 60, 60);
            fill(c, q, 0xFF56618C);
            if (OPEN(x, y + 1)) {  // the front of a wall is seen
                round_grad(c, R(q.x, q.y + 28, 60, 32), 0, 0xFF7C88B8, 0xFF5C6796);
                for (int j = 0; j < 3; j++)
                    fill(c, R(q.x, q.y + 38 + j * 10.6f, 60, 1.4f), 0x44202840),
                        fill(c, R(q.x + (j & 1 ? 14 : 34), q.y + 28 + j * 10.6f, 1.4f, 10.6f), 0x44202840);
                fill(c, R(q.x, q.y + 26, 60, 3), 0xFF98A4D2);
            }
        }
    bool moving = false;
    float f = P.anim && !headless ? 1 - expf(-20 * MAX(G.dt, 0.016f)) : 1;
    int home = __builtin_popcountll(O.box & O.goal), all = __builtin_popcountll(O.goal);
    float dx = O.at % 8 - O.px, dy = O.at / 8 - O.py;
    O.px += dx * f, O.py += dy * f;
    if (fabsf(dx) + fabsf(dy) > 0.02f) moving = true, O.walk += MAX(G.dt, 0.016f);
    else O.px = O.at % 8, O.py = O.at / 8;
    for (int y = 0; y < 8; y++) {  // from the back to the front
        for (int x = 0; x < 8; x++) {
            int i = y * 8 + x;
            if (!(O.box >> i & 1)) {
                O.bx[i] = x, O.by[i] = y;
                continue;
            }
            O.bx[i] += (x - O.bx[i]) * f, O.by[i] += (y - O.by[i]) * f;
            if (fabsf(O.bx[i] - x) + fabsf(O.by[i] - y) > 0.02f) moving = true;
            o_crate(c, O.bx[i] * 60, O.by[i] * 60, 60, O.goal >> i & 1);
        }
        if ((int)(O.py + 0.5f) == y) o_worker(c, O.px * 60, O.py * 60 - 6, 60, O.face, O.walk);
    }
#undef OPEN
    bits_draw(c, 300);
    static const int KEY[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN }, KEY2[] = { 'A', 'D', 'W', 'S' };
    int was = O.nm;
    for (int d = 0; d < 4 && O.gone <= 0; d++)
        if (game_key(u, KEY[d]) || game_key(u, KEY2[d])) O.np = 0, o_go(d);
    if (O.np && !moving && G.dt > 0) o_go(O.path[--O.np]);
    if (VCLICK && O.gone <= 0 && mx >= 0 && my >= 0 && mx < 480 && my < 480) {
        int to = (int)(my / 60) * 8 + (int)(mx / 60);
        cells t = BIT(to);
        for (int d = 0; d < 4; d++)
            if (o_step(BIT(O.at), d) & t & O.box) o_go(d), t = 0;  // a click on the box beside pushes it
        if (t & O.floor & ~O.box) o_way(to);
    }
    if (O.nm > was)
        sfx(O.m[O.nm - 1] > '3' ? (O.box & O.goal) && __builtin_popcountll(O.box & O.goal) > home ? SFX_COIN : SFX_DROP
                                : SFX_TICK);
    if (O.nm > was && O.box == O.goal) {
        O.gone = 1.1f, O.np = 0;
        for (int i = 0; i < 64; i++)
            if (O.goal >> i & 1) bits(i % 8 * 60 + 30, i / 8 * 60 + 30, 14, 150, 5, 0.9f, 0xFFFFD25A);
        sfx(SFX_LEVEL);
    }
    if (O.gone > 0) {
        O.gone -= MAX(G.dt, 0.001f);
        moving = true;
        if (O.gone <= 0) O.level++, O.top = MAX(O.top, O.level), o_start();
    }
    view_end(u, &v);
    if (moving || O.np || bits_busy()) ui_wake(u, 0.016);
    else ui_wake(u, 0.05);
    side_fact(u, &s, "Room", sfmt("%d", O.level));
    side_fact(u, &s, "In place", sfmt("%d of %d", home, all));
    side_fact(u, &s, "Steps", sfmt("%d", O.nm));
    side_gap(&s, 10);
    if (side_button(u, &s, "undo|Undo (Z)", O.nm ? 0 : B_OFF) || game_undo(u)) o_back();
    if (side_button(u, &s, "restart|From the start", O.nm ? 0 : B_OFF)) o_start();
    side_gap(&s, 10);
    if (side_button(u, &s, "chevron-right|Next room", O.level < O.top ? 0 : B_OFF)) O.level++, o_start();
    if (side_button(u, &s, "chevron-left|Room before", O.level > 1 ? 0 : B_OFF)) O.level--, o_start();
}

static void o_tile(struct canvas *c, float t) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 6; x++) fill(c, R(5 + x * 25, y * 25, 25, 25), (x + y) & 1 ? 0xFFC9CFDF : 0xFFD5DAE7);
    fill(c, R(0, 0, 160, 25), 0xFF56618C), round_grad(c, R(0, 12, 160, 13), 0, 0xFF7C88B8, 0xFF5C6796);
    float k = smooth(fmodf(t, 3) - 0.6f);
    ring(c, 118, 62, 7, 2, 0xFFE8743B), disc(c, 118, 62, 2.5f, 0xFFE8743B);
    o_crate(c, 43, 25, 25, false), o_crate(c, 80 + 25 * k, 50, 25, k > 0.95f);
    o_worker(c, 55 + 25 * k, 47, 25, 1, k < 1 && k > 0 ? t : 0);
}

// ---- jewels ---------------------------------------------------------------------------------------
static const struct {
    int n;
    float rot, size;
    color c;
} GEM[] = { { 8, 0.3927f, 1, 0xFFF0405A }, { 4, 0.7854f, 1.13f, 0xFF2FBF6B }, { 4, 0, 1.08f, 0xFF3E84F6 },
    { 3, -1.5708f, 1.2f, 0xFFF9C22E }, { 6, 0, 1.02f, 0xFFA45AF2 }, { 24, 0, 0.92f, 0xFFE9EEFF },
    { 5, -1.5708f, 1.06f, 0xFFF5813A } };

static void gem(struct canvas *c, float x, float y, float r, int k, int sp, float t) {
    int n = GEM[k].n;
    float q = r * GEM[k].size, rot = GEM[k].rot;
    color col = GEM[k].c;
    if (n == 3) y += r * 0.2f;
    p_begin(c), poly(x, y + r * 0.1f, q, n, rot), p_fill(0x50000000);
    p_begin(c), poly(x, y, q, n, rot), p_fill_grad(LIGHTER(col, 0.2f), DARKER(col, 0.35f), x, y - q, x, y + q);
    if (n < 20)
        for (int i = 0; i < n; i++) {
            float a = rot + i * 6.2831853f / n, b = rot + (i + 1) * 6.2831853f / n, m = (a + b) / 2,
                  l = -0.7f * sinf(m) - 0.55f * cosf(m);
            p_begin(c);
            p_move(x + cosf(a) * q, y + sinf(a) * q), p_line(x + cosf(b) * q, y + sinf(b) * q);
            p_line(x + cosf(b) * q * 0.58f, y + sinf(b) * q * 0.58f),
                p_line(x + cosf(a) * q * 0.58f, y + sinf(a) * q * 0.58f), p_close();
            p_fill(l > 0 ? alpha(0xFFFFFFFF, l * 0.5f) : alpha(0xFF000000, -l * 0.32f));
        }
    p_begin(c), poly(x, y, q * 0.58f, n, rot), p_fill_grad(LIGHTER(col, 0.42f), col, x, y - q * 0.6f, x, y + q * 0.6f);
    p_begin(c), p_move(x + r * 0.12f, y - r * 0.32f),
        p_arc(x - r * 0.12f, y - r * 0.32f, r * 0.24f, r * 0.11f, 0, 6.2831853f), p_close(), p_fill(0xB0FFFFFF);
    if (sp == 1 || sp == 2) {
        float g = 0.6f + 0.4f * sinf(t * 5);
        for (int i = -1; i < 2; i += 2)
            round_fill(c,
                sp == 1 ? R(x - r * 0.95f, y + i * r * 0.34f - r * 0.06f, r * 1.9f, r * 0.13f)
                        : R(x + i * r * 0.34f - r * 0.06f, y - r * 0.95f, r * 0.13f, r * 1.9f),
                r * 0.06f, alpha(0xFFFFFFFF, g));
    } else if (sp == 3)
        ring(c, x, y, r * (0.8f + 0.08f * sinf(t * 5)), r * 0.13f, 0xE0FFFFFF),
            ring(c, x, y, r * 0.5f, r * 0.08f, 0xC0FFFFFF);
}

static void star_gem(struct canvas *c, float x, float y, float r, float t) {
    for (int i = 0; i < 6; i++) {
        float a = t * 1.2f + i * 1.0472f;
        p_begin(c), p_move(x + cosf(a - 0.32f) * r * 0.42f, y + sinf(a - 0.32f) * r * 0.42f),
            p_line(x + cosf(a) * r * 1.08f, y + sinf(a) * r * 1.08f),
            p_line(x + cosf(a + 0.32f) * r * 0.42f, y + sinf(a + 0.32f) * r * 0.42f), p_close();
        p_fill(GEM[i].c);
    }
    ball3d(c, x, y, r * 0.52f, 0xFFFFFFFF);
}

enum { SP_ROW = 1, SP_COL, SP_BOMB, SP_STAR };
static struct {
    u8 g[8][8], sp[8][8];                  // kind + 1; what happens when it goes
    float off[8][8], vy[8][8], pop[8][8];  // above its place; how much is left while it vanishes
    int ax, ay, bx, by, combo, level, sel, hx, hy, htx, hty, moves;
    float swap, left, need, idle, shake;
    bool back, held;
} J;

static bool j_kill(int x, int y) {
    if (x < 0 || y < 0 || x > 7 || y > 7 || !J.g[y][x] || J.pop[y][x] > 0) return false;
    J.pop[y][x] = 1;
    G.score += 10 * MAX(J.combo, 1);
    J.need -= 1;
    if (G.mode == 1) J.left = MIN(J.left + 0.16f, 90);
    int s = J.sp[y][x];
    J.sp[y][x] = 0;
    bits(x * 60 + 30, y * 60 + 30, s ? 12 : 5, 150, 4.5f, 0.6f, s == SP_STAR ? 0xFFFFFFFF : GEM[J.g[y][x] - 1].c);
    if (s == SP_ROW || s == SP_COL) {
        sfx(SFX_POWER);
        for (int k = 0; k < 8; k++) s == SP_ROW ? j_kill(k, y) : j_kill(x, k);
    } else if (s == SP_BOMB) {
        sfx(SFX_BOOM), J.shake = 0.35f;
        for (int k = 0; k < 25; k++)
            if (abs(k % 5 - 2) + abs(k / 5 - 2) < 4) j_kill(x + k % 5 - 2, y + k / 5 - 2);
    } else if (s == SP_STAR) {
        int c = 1 + rnd(7);
        for (int k = 0; k < 64; k++)
            if (J.g[k / 8][k % 8] == c) j_kill(k % 8, k / 8);
    }
    return true;
}

static int j_run(int x, int y, int dx, int dy) {  // how many of the same kind begin here
    int n = 1, k = J.g[y][x];
    if (!k || J.sp[y][x] == SP_STAR) return 1;
    while (
        x + n * dx < 8 && y + n * dy < 8 && J.g[y + n * dy][x + n * dx] == k && J.sp[y + n * dy][x + n * dx] != SP_STAR)
        n++;
    return n;
}

static bool j_match(bool act) {
    u8 h[8][8] = { 0 }, w[8][8] = { 0 };
    bool any = false;
    for (int y = 0; y < 8; y++)
        for (int x = 0, n; x < 8; x += n)
            if ((n = j_run(x, y, 1, 0)) > 2)
                for (int k = any = true; k <= n; k++) h[y][x + k - 1] = n;
    for (int x = 0; x < 8; x++)
        for (int y = 0, n; y < 8; y += n)
            if ((n = j_run(x, y, 0, 1)) > 2)
                for (int k = any = true; k <= n; k++) w[y + k - 1][x] = n;
    if (!any || !act) return any;
    J.combo++;
    u8 make[8][8] = { 0 };  // long rows leave something behind, where the player has moved
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            int m = h[y][x] >= 5 || w[y][x] >= 5 ? SP_STAR
                : h[y][x] && w[y][x]             ? SP_BOMB
                : h[y][x] == 4                   ? SP_COL
                : w[y][x] == 4                   ? SP_ROW
                                                 : 0;
            if (!m) continue;
            bool mine = (x == J.ax && y == J.ay) || (x == J.bx && y == J.by);
            bool first =
                (h[y][x] > 3 && (!x || h[y][x - 1] != h[y][x])) || (w[y][x] > 3 && (!y || w[y - 1][x] != w[y][x]));
            bool other = (h[y][x] > 3 &&
                             ((y == J.ay && J.ax >= x && J.ax < x + h[y][x]) ||
                                 (y == J.by && J.bx >= x && J.bx < x + h[y][x]))) ||
                (w[y][x] > 3 &&
                    ((x == J.ax && J.ay >= y && J.ay < y + w[y][x]) || (x == J.bx && J.by >= y && J.by < y + w[y][x])));
            if (m == SP_BOMB || (J.combo == 1 && mine) || (first && !(J.combo == 1 && other))) make[y][x] = m;
        }
    int before = G.score;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            if (h[y][x] || w[y][x]) {
                int kind = J.g[y][x];
                j_kill(x, y);
                if (make[y][x]) J.pop[y][x] = 0, J.sp[y][x] = make[y][x], J.g[y][x] = kind;
            }
    int sx = 0, sy = 0, sn = 0;
    for (int k = 0; k < 64; k++)
        if (h[k / 8][k % 8] || w[k / 8][k % 8]) sx += k % 8, sy += k / 8, sn++;
    bits_pop(sx * 60.0f / sn + 30, sy * 60.0f / sn + 30, sfmt("+%d", G.score - before), 0xFFFFFFFF);
    if (J.combo > 2) bits_pop(240, 210, sfmt("%d in a row!", J.combo), 0xFFFFE08A);
    sfx_pitch(SFX_BREAK, 0.9f + 0.14f * MIN(J.combo, 8));
    return true;
}

static void j_swap(int ax, int ay, int bx, int by) {
    int t = J.g[ay][ax];
    J.g[ay][ax] = J.g[by][bx], J.g[by][bx] = t;
    t = J.sp[ay][ax], J.sp[ay][ax] = J.sp[by][bx], J.sp[by][bx] = t;
}

static bool j_can(void) {  // looks for a move, and keeps it as a hint
    for (int i = 0; i < 128; i++) {
        int x = i / 2 % 8, y = i / 16, bx = x + !(i & 1), by = y + (i & 1);
        if (bx > 7 || by > 7) continue;
        bool ok = J.sp[y][x] == SP_STAR || J.sp[by][bx] == SP_STAR;
        if (!ok) j_swap(x, y, bx, by), ok = j_match(false), j_swap(x, y, bx, by);
        if (ok) return J.hx = x, J.hy = y, J.htx = bx, J.hty = by, true;
    }
    return false;
}

static void j_fill(void) {
    do {
        for (int k = 0; k < 64; k++) J.g[k / 8][k % 8] = 1 + rnd(7), J.sp[k / 8][k % 8] = 0;
        for (int k = 0; k < 64; k++)
            while (
                j_run(k % 8 > 1 ? k % 8 - 2 : 0, k / 8, 1, 0) > 2 || j_run(k % 8, k / 8 > 1 ? k / 8 - 2 : 0, 0, 1) > 2)
                J.g[k / 8][k % 8] = 1 + rnd(7);
    } while (j_match(false) || !j_can());
}

static void j_start(void) {
    memset(&J, 0, sizeof(J));
    J.level = 1, J.sel = -1, J.left = 60, J.need = 60, J.ax = J.bx = -1;
    j_fill();
    for (int k = 0; k < 64; k++) J.off[k / 8][k % 8] = 500 + (7 - k / 8) * 34 + k % 8 * 12;
}

static void j_try(int ax, int ay, int bx, int by) {
    if (bx < 0 || by < 0 || bx > 7 || by > 7 || abs(ax - bx) + abs(ay - by) != 1) return;
    J.ax = ax, J.ay = ay, J.bx = bx, J.by = by, J.swap = 1, J.back = false, J.sel = -1, J.combo = 0;
    j_swap(ax, ay, bx, by);
    sfx(SFX_CLICK);
}

static bool j_step(float dt) {  // false when nothing moves any more
    if (J.swap > 0) {
        J.swap -= dt * 6;
        if (J.swap > 0) return true;
        J.swap = 0;
        if (J.back) return J.back = false, true;
        int s = J.sp[J.ay][J.ax] == SP_STAR ? 1 : J.sp[J.by][J.bx] == SP_STAR ? 2 : 0;
        if (s) {  // takes away all jewels of the other kind
            int x = s == 1 ? J.ax : J.bx, y = s == 1 ? J.ay : J.by, k = s == 1 ? J.g[J.by][J.bx] : J.g[J.ay][J.ax];
            bool both = J.sp[J.ay][J.ax] == SP_STAR && J.sp[J.by][J.bx] == SP_STAR;
            J.combo = 1, J.sp[y][x] = 0, J.shake = 0.3f;
            j_kill(x, y);
            for (int i = 0; i < 64; i++)
                if (both || J.g[i / 8][i % 8] == k) j_kill(i % 8, i / 8);
            sfx(SFX_POWER);
        } else if (!j_match(true)) j_swap(J.ax, J.ay, J.bx, J.by), J.swap = 1, J.back = true, sfx(SFX_BAD);
        else J.moves++;
        return true;
    }
    bool any = false;
    for (int k = 0; k < 64; k++)
        if (J.pop[k / 8][k % 8] > 0) {
            any = true;
            if ((J.pop[k / 8][k % 8] -= dt * 5) <= 0) J.pop[k / 8][k % 8] = 0, J.g[k / 8][k % 8] = 0;
        }
    if (any) return true;
    for (int x = 0; x < 8; x++) {
        int to = 7, fresh = 0;
        for (int y = 7; y >= 0; y--)
            if (J.g[y][x]) {
                if (to != y)
                    J.g[to][x] = J.g[y][x], J.sp[to][x] = J.sp[y][x], J.off[to][x] = J.off[y][x] + (to - y) * 60,
                    J.vy[to][x] = J.vy[y][x], J.g[y][x] = 0;
                to--;
            }
        for (int y = to; y >= 0; y--)
            J.g[y][x] = 1 + rnd(7), J.sp[y][x] = 0, J.off[y][x] = (to + 1) * 60 + fresh++ * 8, J.vy[y][x] = 0;
    }
    for (int k = 0; k < 64; k++) {
        float *o = &J.off[k / 8][k % 8], *vy = &J.vy[k / 8][k % 8];
        if (*o <= 0) continue;
        any = true;
        *vy += 2600 * dt, *o -= *vy * dt;
        if (*o <= 0) *o = *vy = 0;
    }
    if (any) return true;
    J.ax = J.bx = -1;
    if (j_match(true)) return true;
    J.combo = 0;
    if (J.need <= 0) {
        J.level++, J.need = 50 + J.level * 10;
        bits_pop(240, 240, sfmt("Level %d", J.level), 0xFFFFFFFF), sfx(SFX_LEVEL);
        G.score += 250 * J.level;
    }
    if (!j_can()) {
        if (G.mode == 0) return game_end(true, "No move is left", sfmt("Level %d, %d moves.", J.level, J.moves)), false;
        j_fill();
        for (int k = 0; k < 64; k++) J.off[k / 8][k % 8] = 500 + (7 - k / 8) * 34;
        return true;
    }
    return false;
}

static void j_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF3A2568, 0xFF171032);
    struct view v = view_begin(u, inset(r, 8), 640, 520);
    struct canvas *c = u->c;
    bool busy = false;
    for (int i = 0; i < MAX(G.steps, G.dt > 0); i++) busy = j_step(1 / 120.0f);
    float ox = 20, oy = 20;
    if (J.shake > 0) J.shake -= G.dt, ox += rndf(-6, 6) * J.shake * 3, oy += rndf(-6, 6) * J.shake * 3;
    c->ox += ox, c->oy += oy;
    round_fill(c, R(-10, -10, 500, 500), 18, 0x66000000), round_line(c, R(-10, -10, 500, 500), 18, 2, 0x55FFFFFF);
    float mx = VX - 20, my = VY - 20;
    int cx = (int)(mx / 60), cy = (int)(my / 60);
    bool in = mx >= 0 && my >= 0 && mx < 480 && my < 480;
    for (int k = 0; k < 64; k++)
        if ((k % 8 + k / 8) & 1) round_fill(c, R(k % 8 * 60 + 1, k / 8 * 60 + 1, 58, 58), 8, 0x14FFFFFF);
    J.idle = busy || !G.dt ? 0 : J.idle + G.dt;
    if (!busy && in && VCLICK) {
        if (J.sel >= 0 && abs(J.sel % 8 - cx) + abs(J.sel / 8 - cy) == 1) j_try(J.sel % 8, J.sel / 8, cx, cy);
        else J.sel = J.sel == cy * 8 + cx ? -1 : cy * 8 + cx, J.held = true, sfx(SFX_TICK);
    }
    if (!u->down) J.held = false;
    if (J.held && J.sel >= 0 && !busy) {  // pulled to the side
        float dx = mx - (J.sel % 8 * 60 + 30), dy = my - (J.sel / 8 * 60 + 30);
        if (hypotf(dx, dy) > 38)
            J.held = false,
            j_try(J.sel % 8, J.sel / 8, J.sel % 8 + (fabsf(dx) > fabsf(dy)) * (dx > 0 ? 1 : -1),
                J.sel / 8 + (fabsf(dx) <= fabsf(dy)) * (dy > 0 ? 1 : -1));
    }
    struct box old = clip_to(c, R(-8, -8, 496, 496));
    for (int k = 0; k < 64; k++) {
        int x = k % 8, y = k / 8;
        if (!J.g[y][x]) continue;
        float px = x * 60 + 30, py = y * 60 + 30 - J.off[y][x], q = 23 * (J.pop[y][x] > 0 ? J.pop[y][x] : 1);
        if (J.swap > 0) {
            float a = smooth(J.swap);
            if (x == J.ax && y == J.ay) px += (J.bx - J.ax) * 60 * a, py += (J.by - J.ay) * 60 * a;
            if (x == J.bx && y == J.by) px += (J.ax - J.bx) * 60 * a, py += (J.ay - J.by) * 60 * a;
        }
        if (k == J.sel) round_line(c, R(x * 60 + 3, y * 60 + 3, 54, 54), 10, 3, 0xFFFFFFFF), q *= 1.06f;
        if (J.idle > 6 && ((x == J.hx && y == J.hy) || (x == J.htx && y == J.hty))) py -= fabsf(sinf(J.idle * 4)) * 7;
        if (py < -40) continue;
        if (J.sp[y][x] == SP_STAR) star_gem(c, px, py, q, G.t);
        else gem(c, px, py, q, J.g[y][x] - 1, J.sp[y][x], G.t);
    }
    c->clip = old;
    bits_draw(c, 500);
    c->ox -= ox, c->oy -= oy;
    struct rect s = R(526, 14, 104, 490);
    text_in(c, R(s.x, s.y, s.w, 18), 0, F_MED, 13, "LEVEL", 0x99FFFFFF),
        text_in(c, R(s.x, s.y + 18, s.w, 40), 0, F_BOLD, 34, sfmt("%d", J.level), 0xFFFFFFFF);
    float k = clampf(1 - J.need / (J.level > 1 ? 50 + J.level * 10 : 60), 0, 1);
    struct rect b = R(s.x, s.y + 76, 26, 400);
    round_fill(c, b, 13, 0x55000000), round_line(c, b, 13, 1.5f, 0x55FFFFFF);
    float h = MAX(26, 396 * k);
    round_grad(c, R(b.x + 2, b.y + 398 - h, 22, h), 11, 0xFF6FE7FF, 0xFF7C5CFF);
    if (G.mode == 1) {
        if (G.dt > 0 && !G.over) J.left -= G.dt * (1 + J.level * 0.06f);
        b.x += 44;
        round_fill(c, b, 13, 0x55000000), round_line(c, b, 13, 1.5f, 0x55FFFFFF);
        h = MAX(26, 396 * clampf(J.left / 90, 0, 1));
        round_grad(c, R(b.x + 2, b.y + 398 - h, 22, h), 11, J.left < 10 ? 0xFFFF6A6A : 0xFFFFE07A,
            J.left < 10 ? 0xFFC22E4A : 0xFFF59540);
        if (J.left <= 0) game_end(true, "The time is over", sfmt("Level %d, %d moves.", J.level, J.moves));
    }
    view_end(u, &v);
}

static void j_tile(struct canvas *c, float t) {
    static const u8 S[] = { 0, 2, 4, 3, 1, 5, 3, 0, 6, 2, 4, 1, 2, 5, 0 };
    for (int i = 0; i < 15; i++)
        gem(c, 20 + i % 5 * 30, 19 + i / 5 * 31, 11.5f + (i == (int)(t * 2) % 15 ? 1.5f : 0), S[i], 0, t);
}

// ---- bubbles --------------------------------------------------------------------------------------
enum { BW = 12, BH = 15 };
static const color BCOL[] = { 0xFFF0455A, 0xFF3F86F5, 0xFFF7C02E, 0xFF35C46A, 0xFFA65CF0, 0xFFF5853A, 0xFF38C6D8 };
static struct {
    u8 g[BH][BW];  // colour + 1
    int par, cur, next, miss, level, nc;
    float a, x, y, vx, vy, slide;
    bool fly;
    struct {
        float x, y, vx, vy;
        int c;
    } fall[160];
    int nf;
} Q;

static int q_cols(int y) { return (y + Q.par) & 1 ? BW - 1 : BW; }
static float q_x(int x, int y) { return 20 + x * 40 + ((y + Q.par) & 1 ? 20 : 0); }
static float q_y(int y) { return 20 + y * 34.64f; }

static int q_near(int x, int y, int k, int *ny) {  // the six places around
    static const int DX[2][6] = { { -1, 1, -1, 0, -1, 0 }, { -1, 1, 0, 1, 0, 1 } }, DY[] = { 0, 0, -1, -1, 1, 1 };
    *ny = y + DY[k];
    int nx = x + DX[(y + Q.par) & 1][k];
    return *ny < 0 || *ny >= BH || nx < 0 || nx >= q_cols(*ny) ? -1 : nx;
}

static int q_color(void) {  // only colours that are still there
    int have[8] = { 0 }, n = 0;
    for (int i = 0; i < BW * BH; i++)
        if (Q.g[i / BW][i % BW]) have[Q.g[i / BW][i % BW] - 1] = 1;
    for (int i = 0; i < 7; i++) n += have[i];
    if (!n) return rnd(Q.nc);
    for (int k = rnd(n), i = 0; i < 7; i++)
        if (have[i] && !k--) return i;
    return 0;
}

static void q_level(void) {
    memset(Q.g, 0, sizeof(Q.g));
    Q.par = 0, Q.miss = 0, Q.nc = MIN(4 + Q.level / 2, 7);
    for (int y = 0; y < MIN(4 + Q.level, 8); y++)
        for (int x = 0; x < q_cols(y); x++) Q.g[y][x] = x && rnd(3) ? Q.g[y][x - 1] : 1 + rnd(Q.nc);
    Q.cur = q_color(), Q.next = q_color();
}

static void q_start(void) {
    memset(&Q, 0, sizeof(Q));
    Q.level = 1, Q.a = -1.5708f;
    q_level();
}

static int q_group(int x, int y, bool same, u8 *seen) {  // everything that hangs together; marks it
    int q[BW * BH], n = 0, col = Q.g[y][x];
    seen[y * BW + x] = 1, q[n++] = y * BW + x;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 6; k++) {
            int ny, nx = q_near(q[i] % BW, q[i] / BW, k, &ny);
            if (nx < 0 || seen[ny * BW + nx] || !Q.g[ny][nx] || (same && Q.g[ny][nx] != col)) continue;
            seen[ny * BW + nx] = 1, q[n++] = ny * BW + nx;
        }
    return n;
}

static void q_drop(int i, bool pop) {
    int x = i % BW, y = i / BW, c = Q.g[y][x] - 1;
    Q.g[y][x] = 0;
    if (pop) bits(q_x(x, y), q_y(y), 7, 160, 6, 0.5f, BCOL[c]);
    else if (Q.nf < LEN(Q.fall))
        Q.fall[Q.nf].x = q_x(x, y), Q.fall[Q.nf].y = q_y(y), Q.fall[Q.nf].vx = rndf(-50, 50),
        Q.fall[Q.nf].vy = rndf(-90, 0), Q.fall[Q.nf++].c = c;
}

static void q_stick(void) {
    int bx = -1, by = 0;
    float d = 1e9f;
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < q_cols(y); x++) {
            float e = hypotf(q_x(x, y) - Q.x, q_y(y) - Q.y);
            if (!Q.g[y][x] && e < d) d = e, bx = x, by = y;
        }
    Q.fly = false;
    Q.g[by][bx] = Q.cur + 1;
    Q.cur = Q.next;
    u8 seen[BW * BH] = { 0 };
    int n = q_group(bx, by, true, seen);
    if (n > 2) {
        for (int i = 0; i < BW * BH; i++)
            if (seen[i]) q_drop(i, true);
        u8 hang[BW * BH] = { 0 };
        for (int x = 0; x < q_cols(0); x++)
            if (Q.g[0][x] && !hang[x]) q_group(x, 0, false, hang);
        int f = 0;
        for (int i = 0; i < BW * BH; i++)
            if (Q.g[i / BW][i % BW] && !hang[i]) q_drop(i, false), f++;
        int p = n * 10 + (n - 3) * 10 + f * 30;
        G.score += p;
        bits_pop(q_x(bx, by), q_y(by), sfmt("+%d", p), 0xFFFFFFFF);
        sfx_pitch(SFX_BREAK, 1 + 0.05f * MIN(n + f, 14));
        if (f > 5) sfx(SFX_POWER);
    } else {
        sfx(SFX_HIT);
        if (++Q.miss >= MAX(7 - Q.level / 2, 4)) {  // the ceiling comes down
            Q.miss = 0;
            memmove(Q.g[1], Q.g[0], (BH - 1) * BW);
            Q.par ^= 1;
            memset(Q.g[0], 0, BW);
            for (int x = 0; x < q_cols(0); x++) Q.g[0][x] = 1 + rnd(Q.nc);
            Q.slide = 34.64f;
            sfx(SFX_ROLL);
        }
    }
    Q.next = q_color();
    bool any = false, low = false;
    for (int i = 0; i < BW * BH; i++) any |= Q.g[i / BW][i % BW] != 0, low |= i / BW > 13 && Q.g[i / BW][i % BW];
    if (!any) {
        G.score += 500 * Q.level++;
        bits_pop(240, 260, sfmt("Level %d", Q.level), 0xFFFFFFFF), sfx(SFX_LEVEL);
        q_level();
    } else if (low) game_end(false, "Down to the ground", sfmt("Level %d.", Q.level));
}

static bool q_hits(float x, float y) {
    if (y < 21) return true;
    for (int i = 0; i < BW * BH; i++)
        if (Q.g[i / BW][i % BW] && hypotf(q_x(i % BW, i / BW) - x, q_y(i / BW) - y) < 35) return true;
    return false;
}

static void bubble(struct canvas *c, float x, float y, float r, int k) {
    ball3d(c, x, y, r, BCOL[k]);
    arc(c, x, y, r * 0.78f, 0.4f, 1.9f, r * 0.12f, 0x60FFFFFF);
}

static void q_frame(struct ui *u, struct rect r) {
    round_grad(u->c, r, 0, 0xFF16324F, 0xFF0B1526);
    struct view v = view_begin(u, r, 640, 640);
    struct canvas *c = u->c;
    c->ox += 80;
    float mx = VX - 80;
    round_grad(c, R(0, 0, 480, 640), 0, 0xFF1F4D74, 0xFF11263F);
    fill(c, R(-4, 0, 4, 640), 0xFF4F8FC0), fill(c, R(480, 0, 4, 640), 0xFF4F8FC0);
    if (Q.slide > 0) Q.slide = MAX(0, Q.slide - G.dt * 200);
    fill(c, R(0, 14 * 34.64f + 4, 480, 2), 0x55FF7A7A);
    if (G.dt > 0) {
        if (fabsf(u->dx) + fabsf(u->dy) > 0) Q.a = atan2f(VY - 604, mx - 240);
        if (game_down(u, KEY_LEFT, 'A')) Q.a -= G.dt * 1.6f;
        if (game_down(u, KEY_RIGHT, 'D')) Q.a += G.dt * 1.6f;
        if (Q.a > 1.5708f) Q.a = -3.05f;
        Q.a = clampf(Q.a, -3.05f, -0.09f);
        if (!Q.fly && (VCLICK || game_key(u, ' ') || game_key(u, KEY_UP)))
            Q.fly = true, Q.x = 240, Q.y = 604, Q.vx = cosf(Q.a) * 960, Q.vy = sinf(Q.a) * 960, sfx(SFX_SHOT);
        else if (!Q.fly && ((u->rpressed && VY > 0) || game_key(u, KEY_DOWN))) {
            int t = Q.cur;
            Q.cur = Q.next, Q.next = t, sfx(SFX_CLICK);
        }
    }
    if (!Q.fly && !G.over) {  // where it would fly
        float x = 240, y = 604, dx = cosf(Q.a) * 6, dy = sinf(Q.a) * 6;
        for (int i = 0; i < 260 && !q_hits(x, y); i++) {
            if (i > 6 && (i + (int)(G.t * 14)) % 5 == 0) disc(c, x, y, 2.6f, alpha(0xFFFFFFFF, 0.75f - i * 0.0026f));
            x += dx, y += dy;
            if (x < 20 || x > 460) dx = -dx, x = clampf(x, 20, 460);
        }
    }
    for (int i = 0; i < G.steps * 2 && Q.fly; i++) {
        Q.x += Q.vx / 240, Q.y += Q.vy / 240;
        if (Q.x < 20 || Q.x > 460) Q.vx = -Q.vx, Q.x = clampf(Q.x, 20, 460), sfx(SFX_TICK);
        if (q_hits(Q.x, Q.y)) q_stick();
    }
    for (int i = 0; i < BW * BH; i++)
        if (Q.g[i / BW][i % BW]) bubble(c, q_x(i % BW, i / BW), q_y(i / BW) - Q.slide, 19.5f, Q.g[i / BW][i % BW] - 1);
    for (int i = 0; i < Q.nf; i++) {
        Q.fall[i].vy += 1100 * G.dt, Q.fall[i].x += Q.fall[i].vx * G.dt, Q.fall[i].y += Q.fall[i].vy * G.dt;
        if (Q.fall[i].y > 670) Q.fall[i--] = Q.fall[--Q.nf];
        else bubble(c, Q.fall[i].x, Q.fall[i].y, 19.5f, Q.fall[i].c);
    }
    if (Q.fly) bubble(c, Q.x, Q.y, 19.5f, Q.cur);
    p_begin(c), p_move(150, 640), p_quad(170, 580, 240, 576), p_quad(310, 580, 330, 640), p_close(),
        p_fill_grad(0xFF5B7FA8, 0xFF2B4465, 0, 576, 0, 640);
    p_begin(c);
    float ca = cosf(Q.a), sa = sinf(Q.a);
    p_move(240 + ca * 52 - sa * 7, 604 + sa * 52 + ca * 7), p_line(240 + ca * 68, 604 + sa * 68),
        p_line(240 + ca * 52 + sa * 7, 604 + sa * 52 - ca * 7), p_close(), p_fill(0xE0FFFFFF);
    ring(c, 240, 604, 26, 4, 0xFFB8D4F0);
    if (!Q.fly) bubble(c, 240, 604, 19.5f, Q.cur);
    bubble(c, 300, 620, 12, Q.fly ? Q.next : Q.next);
    int left = MAX(7 - Q.level / 2, 4) - Q.miss;
    for (int i = 0; i < left; i++) disc(c, 20 + i * 14, 624, 4.5f, 0xAAFFFFFF);
    bits_draw(c, 500);
    text_in(c, R(380, 612, 90, 22), A_RIGHT, F_MED, 14, sfmt("Level %d", Q.level), 0xCCFFFFFF);
    view_end(u, &v);
}

static void q_tile(struct canvas *c, float t) {
    static const char S[] = "0011223 012234 1103345";
    int row = 0, x = 0;
    for (const char *p = S; *p; p++) {
        if (*p == ' ') {
            row++, x = 0;
            continue;
        }
        bubble(c, 14 + x++ * 22 + (row & 1) * 11, 12 + row * 19, 10.5f, *p - '0');
    }
    float k = fmodf(t * 0.8f, 1);
    bubble(c, 80 + k * 28, 90 - k * 24, 9, 4);
    for (int i = 0; i < 4; i++) disc(c, 86 + i * 7, 82 - i * 6, 1.3f, 0xAAFFFFFF);
}

// ---- hidden pictures ------------------------------------------------------------------------------
static const struct {
    const char *name;
    color c;
    const char *p;  // rows; # is filled
} PIC[] = {
    { "Heart", 0xFFF0455A,
        ".##....##. ####..#### ########## ########## ########## .########. ..######.. ...####... ....##.... .........." },
    { "House", 0xFFE8803A,
        "....##.... ...####... ..######.. .########. ########## .########. .##....##. .##.##.##. .##.##.##. .##.##.##." },
    { "Tree", 0xFF35B45A,
        "....##.... ...####... ..######.. ...####... ..######.. .########. ..######.. ########## ....##.... ....##...." },
    { "Cat", 0xFF8A6CF0,
        "#........# ##......## ########## ########## #..####..# #..####..# ########## ####..#### .########. ..##..##.." },
    { "Fish", 0xFF3E9BF6,
        ".......... ...####..# .######.## ##.####### ########## ########## .######.## ...####..# .......... .........." },
    { "Sailing boat", 0xFF3AB7D8,
        "....#..... ....##.... ....###... .#..####.. ##..#####. ##..###### ....#..... ########## .########. ..######.." },
    { "Mushroom", 0xFFD9483B,
        "..######.. .##.##.##. ##.####.## ########## ########## #...##...# ....##.... ....##.... ...####... ...####..." },
    { "Umbrella", 0xFFB45AF0,
        "....##.... ..######.. .########. ########## ########## ##..##..## ....##.... ....##.... .#..##.... .#####...." },
    { "Cup", 0xFFA0643A,
        "..#..#.... ...#..#... ..#..#.... .......... ########.. ########## ########.# ########## .######... .######..." },
    { "Key", 0xFFE0A92E,
        ".#####.... ##...##... #.....#... ##...##... .#####.... ...##..... ...##..... ...#####.. ...##..... ...####..." },
    { "Car", 0xFF3F72F0,
        ".......... ...#####.. ..#..#..#. .##..#..## ########## ########## ########## .###..###. ..#....#.. .........." },
    { "Rocket", 0xFFF0576B,
        "....##.... ...####... ...#..#... ...#..#... ...####... ...####... ..######.. .########. .#.####.#. ....##...." },
    { "Star", 0xFFF2BE2A,
        "....##.... ....##.... ...####... ########## #########. .#######.. ..######.. .########. .###..###. ##......##" },
    { "Moon", 0xFFD9C46A,
        "...####... ..####.... .####..... .###...... ####...... ####...... ####....## .########. ..######.. ...####..." },
    { "Flower", 0xFFF06AA8,
        "...##..... .##..##... #..##..#.. #..##..#.. .##..##... ...##..#.. ...##.##.. .#.####... .####..... ...##....." },
    { "Apple", 0xFFE0394A,
        ".....##... ....##.... .###..###. ########## #######..# ########.# ########## .########. .########. ..###.###." },
    { "Duck", 0xFFF2B52A,
        "...###.... ..##.##... #######... #######... ...###...# ...####.## .######### .#######.. ..#####... ...##....." },
    { "Snail", 0xFF9A7A4A,
        ".......... .#.#..###. .#.#.#...# ..##.#.#.# ..##.#.### .###.#...# .####.###. .######### .########. .........." },
    { "Anchor", 0xFF4A6A98,
        "...####... ...#..#... ...####... ..######.. ....##.... ....##.... ##..##..## ###.##.### .########. ...####..." },
    { "Music", 0xFF5A62E8,
        "...####### ...####### ...#.....# ...#.....# ...#.....# ...#.....# .###...### ####..#### ####..#### .##....##." },
    { "Butterfly", 0xFFE86AC0,
        "##.#..#.## ###.##.### ########## .###..###. ..######.. ..######.. .###..###. ###.##.### ##.#..#.## ...#..#..." },
    { "Ghost", 0xFF7E8AB8,
        "...####... ..######.. .########. .#..##..#. .#..##..#. .########. .########. .########. .########. .#.##.##.." },
    { "Crown", 0xFFE8B52A,
        ".......... #...##...# #...##...# ##.####.## ########## ########## ########## .......... ########## ##########" },
    { "Lamp", 0xFFF29A3A,
        "...####... ..######.. ..######.. .########. .########. ########## ....##.... ....##.... ....##.... ..######.." },
    { "Owl", 0xFF9A6CD8,
        "##...........## ####.......#### ############### ##...#####...## #.....###.....# #.##..###..##.# #.##..###..##.# ##...#.#.#...## .#####.#.#####. .#############. .###.#.#.#.###. .##.#.#.#.#.##. .#############. ..###########.. ....##...##...." },
    { "Sailing ship", 0xFF3E8BE0,
        ".......#....... .......##...... .......###..... .....#.####.... ....##.#####... ...###.######.. ..####.#######. .#####.######## .......#....... .......#....... ############### .#############. ..###########.. ...#########... .#..#..#..#..#." },
    { "Teapot", 0xFFE0564A,
        "............... ......###...... .......#....... .....#####..... ...#########... .###########.## #############.# .###########.## ..############. ..###########.. ..###########.. ...#########... ....#######.... ...#########... ..............." },
    { "Elephant", 0xFF8A98B8,
        "............... ...#######..... ..###########.. .#############. .############## ##.###########. ############.#. ###########..#. ####.########.. ###..########.. ##...########.. ##...###..###.. .#...###..###.. .##..###..###.. ..............." },
    { "Castle", 0xFF7A8AA8,
        "##.##.....##.## #####.....##### #####..#..##### .###.#####.###. .###########.## .###.#####.###. .#############. .#####.#.#####. .####.....####. .###.......###. .###..###..###. .###.#####.###. .###.#####.###. .###.#####.###. ###############" },
    { "Turtle", 0xFF46A86A,
        "............... .....#####..... ...#########... ..###.###.###.. .####.###.####. .############## .#.###.#.###.## ##.###.#.###.## ############### ##############. .############.. ..####...####.. ..###.....###.. ..###.....###.. ..............." },
    { "Robot", 0xFF4AA0B8,
        ".......#....... .......#....... ...#########... ..###########.. ..##..###..##.. ..##..###..##.. ..###########.. ..####...####.. ...#########... ......###...... .#############. .#.#########.#. .#.#########.#. ...###...###... ..####...####.." },
    { "Tulips", 0xFFE8486A,
        ".#.#.......#.#. .###..#.#..###. .###..###..###. .###..###..###. ..#...###...#.. ..#....#....#.. ..#.#..#..#.#.. ..###..#..###.. ..##...#...##.. ..#..#.#.#..#.. ..#..#####..#.. ..#...###...#.. .############.. ..##########... ...########...." },
};

static struct {
    u8 v[225], sol[225];  // 1 filled, 2 marked as empty
    int n, id, paint, cx, cy, wrong;
    u8 done[LEN(PIC)];
    float shown;
    bool keys;
} N;
static int n_want = -1;

static int n_clue(const u8 *g, int n, int step, int *out) {  // the lengths of the groups in a line
    int k = 0, run = 0;
    for (int i = 0; i <= n; i++) {
        if (i < n && g[i * step] == 1) run++;
        else if (run) out[k++] = run, run = 0;
    }
    return k;
}

// What must be true in one line: tries all ways to put the groups there (0 unknown, 1 filled, 2 empty)
static bool n_line(const u8 *line_, int n, const int *cl, int nc, u8 *out) {
    static u8 ok[17][17];  // ok[g][i]: the groups from g on fit into the places from i on
    for (int g = nc; g >= 0; g--)
        for (int i = n + 1; i >= 0; i--) {
            bool can = false;
            if (i > n) can = g == nc;
            else if (g == nc) {
                can = true;
                for (int k = i; k < n; k++) can &= line_[k] != 1;
            } else {
                if (i < n && line_[i] != 1) can = ok[g][i + 1];
                if (!can && i + cl[g] <= n) {
                    can = i + cl[g] == n || line_[i + cl[g]] != 1;
                    for (int k = i; k < i + cl[g]; k++) can &= line_[k] != 2;
                    can = can && ok[g + 1][MIN(i + cl[g] + 1, n + 1)];
                }
            }
            ok[g][i] = can;
        }
    if (!ok[0][0]) return false;
    static u8 at[17][17];  // reached
    memset(at, 0, sizeof(at));
    u8 can1[16] = { 0 }, can2[16] = { 0 };
    at[0][0] = 1;
    for (int g = 0; g <= nc; g++)
        for (int i = 0; i <= n; i++) {
            if (!at[g][i]) continue;
            if (g == nc) {
                for (int k = i; k < n; k++) can2[k] = 1;
                continue;
            }
            if (i < n && line_[i] != 1 && ok[g][i + 1]) at[g][i + 1] = 1, can2[i] = 1;
            if (i + cl[g] > n) continue;
            bool c = (i + cl[g] == n || line_[i + cl[g]] != 1) && ok[g + 1][MIN(i + cl[g] + 1, n + 1)];
            for (int k = i; k < i + cl[g]; k++) c &= line_[k] != 2;
            if (!c) continue;
            for (int k = i; k < i + cl[g]; k++) can1[k] = 1;
            if (i + cl[g] < n) can2[i + cl[g]] = 1;
            at[g + 1][MIN(i + cl[g] + 1, n)] = 1;
        }
    for (int i = 0; i < n; i++) out[i] = can1[i] && can2[i] ? 0 : can1[i] ? 1 : 2;
    return true;
}

__attribute__((unused)) static bool n_solve(const u8 *sol, int n, u8 *g) {  // line by line, without guessing
    memset(g, 0, n * n);
    for (bool news = true; news;) {
        news = false;
        for (int l = 0; l < 2 * n; l++) {
            int cl[16], step = l < n ? 1 : n, from = l < n ? l * n : l - n;
            int nc = n_clue(sol + from, n, step, cl);
            u8 a[16], o[16];
            for (int i = 0; i < n; i++) a[i] = g[from + i * step];
            if (!n_line(a, n, cl, nc, o)) return false;
            for (int i = 0; i < n; i++)
                if (o[i] && !a[i]) g[from + i * step] = o[i], news = true;
        }
    }
    return !memchr(g, 0, n * n);
}

static int n_read(int id, u8 *g) {
    const char *p = PIC[id].p;
    int n = strcspn(p, " ");
    for (int i = 0; i < n * n; i++) g[i] = p[i / n * (n + 1) + i % n] == '#';
    return n;
}

static void n_found(bool save) {  // which ones have been found stays, whatever happens to the game
    if (save) {
        char b[LEN(PIC) + 1] = "";
        for (int i = 0; i < LEN(PIC); i++) b[i] = '0' + N.done[i];
        write_file(config_path("game-pictures-found"), b, LEN(PIC));
        return;
    }
    char *b = read_file(config_path("game-pictures-found"), NULL);
    for (int i = 0; b && i < LEN(PIC) && b[i]; i++) N.done[i] = b[i] == '1';
    free(b);
}

static void n_start(void) {
    if (!N.n) n_found(false);
    u8 done[LEN(PIC)];
    memcpy(done, N.done, sizeof(done));
    int id = n_want;
    n_want = -1;
    if (id < 0) {  // the next one of this size that has not been found
        int first = -1;
        for (int i = 0; i < LEN(PIC); i++) {
            bool big = strcspn(PIC[i].p, " ") > 10;
            if (big != (G.mode == 1)) continue;
            if (first < 0) first = i;
            if (id < 0 && !done[i]) id = i;
        }
        if (id < 0) id = first + rnd(G.mode ? LEN(PIC) - first : 24);
    }
    memset(&N, 0, sizeof(N));
    memcpy(N.done, done, sizeof(done));
    N.id = id;
    N.n = n_read(id, N.sol);
}

static int n_save(char *b, int n) {
    int o = snprintf(b, n, "%d ", N.id);
    for (int i = 0; i < N.n * N.n; i++) b[o++] = '0' + N.v[i];
    b[o] = 0;
    return o;
}

static bool n_load(char *b) {
    char v[240];
    int id;
    if (sscanf(b, "%d %239s", &id, v) != 2 || id < 0 || id >= LEN(PIC)) return false;
    memset(&N, 0, sizeof(N));
    n_found(false);
    N.id = id, N.n = n_read(id, N.sol);
    if ((int)strlen(v) != N.n * N.n) return false;
    for (int i = 0; i < N.n * N.n; i++) N.v[i] = CLAMP(v[i] - '0', 0, 2);
    return true;
}

static bool n_fits(int l) {  // the line has all of its groups
    int a[16], b[16], n = N.n, step = l < n ? 1 : n, from = l < n ? l * n : l - n;
    int na = n_clue(N.v + from, n, step, a), nb = n_clue(N.sol + from, n, step, b);
    return na == nb && !memcmp(a, b, na * sizeof(int));
}

static void n_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 190);
    round_grad(u->c, r, 0, T.dark ? 0xFF22263C : 0xFFF2F4FC, T.dark ? 0xFF161827 : 0xFFDDE2F2);
    int n = N.n, room = n == 10 ? 4 : 5;
    float q = 40, w = (n + room * 0.72f) * q;
    struct view v = view_begin(u, inset(r, 14), w, w);
    struct canvas *c = u->c;
    float o = w - n * q;
    int hx = VX >= o ? (int)((VX - o) / q) : -1, hy = VY >= o ? (int)((VY - o) / q) : -1;
    bool in = hx >= 0 && hy >= 0 && hx < n && hy < n && G.dt > 0;
    bool full = true, moved = fabsf(u->dx) + fabsf(u->dy) > 0;
    if (moved) N.keys = false;
    if (in && !N.keys) N.cx = hx, N.cy = hy;
    color ink = T.dark ? 0xFFE6EAFF : 0xFF2A3052;
    if (G.dt > 0) {
        static const int KEY[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN };
        for (int d = 0; d < 4; d++)
            if (ui_key(u, 0, KEY[d]))
                N.cx = CLAMP(N.cx + (d == 1) - (d == 0), 0, n - 1), N.cy = CLAMP(N.cy + (d == 3) - (d == 2), 0, n - 1),
                N.keys = true;
        u8 *p = &N.v[N.cy * n + N.cx];
        if (ui_key(u, 0, ' ') || ui_key(u, 0, KEY_ENTER)) *p = *p == 1 ? 0 : 1, sfx(SFX_CLICK), N.keys = true;
        if (ui_key(u, 0, 'X')) *p = *p == 2 ? 0 : 2, sfx(SFX_TICK), N.keys = true;
        if (in && (u->pressed || u->rpressed)) {
            int want = u->pressed ? 1 : 2;
            N.paint = N.v[hy * n + hx] == want ? 3 : want;  // 3: takes away
        }
        if (!u->down && !(u->btn & 2) && !u->rpressed) N.paint = 0;
        if (N.paint && in) {
            u8 *z = &N.v[hy * n + hx], to = N.paint == 3 ? 0 : N.paint;
            if (*z != to && (to == 0 || *z == 0 || u->pressed || u->rpressed))
                *z = to, sfx_pitch(to == 1 ? SFX_CLICK : SFX_TICK, 1 + 0.02f * hx);
        }
    }
    for (int l = 0; l < 2 * n; l++) {
        bool ok = n_fits(l);
        full &= ok;
        int a[16], step = l < n ? 1 : n, from = l < n ? l * n : l - n, na = n_clue(N.sol + from, n, step, a);
        bool here = !G.over && (l < n ? l == N.cy : l - n == N.cx);
        struct rect z = l < n ? R(2, o + l * q + 1, o - 6, q - 2) : R(o + (l - n) * q + 1, 2, q - 2, o - 6);
        round_fill(c, z, 7, here ? alpha(T.accent, 0.28f) : alpha(ink, 0.06f));
        for (int i = 0; i < na; i++) {
            float back = (na - 1 - i) * 19;
            text_in(c, l < n ? R(z.x + z.w - 26 - back, z.y, 20, z.h) : R(z.x, z.y + z.h - 24 - back, z.w, 20),
                A_CENTER, F_BOLD, 15, sfmt("%d", a[i]), ok ? alpha(ink, 0.3f) : ink);
        }
        if (!na)
            text_in(c, l < n ? R(z.x + z.w - 26, z.y, 20, z.h) : R(z.x, z.y + z.h - 24, z.w, 20), A_CENTER, F_BOLD, 15,
                "0", alpha(ink, 0.3f));
    }
    if (G.over && N.shown < 1) N.shown = P.anim && !headless ? MIN(1, N.shown + 0.03f) : 1, ui_wake(u, 0.016);
    round_fill(c, R(o - 2, o - 2, n * q + 4, n * q + 4), 6, T.dark ? 0xFF10121E : 0xFFFFFFFF);
    for (int i = 0; i < n * n; i++) {
        struct rect z = R(o + i % n * q, o + i / n * q, q, q);
        if (N.v[i] == 1) {
            color a = mix(T.dark ? 0xFFB9C4F2 : 0xFF3B4576, PIC[N.id].c, N.shown);
            if (N.shown > 0) a = mix(a, i / n & 1 ? LIGHTER(a, 0.1f) : a, N.shown);
            if (N.shown >= 1)
                round_grad(c, R(z.x, z.y, q + 0.5f, q + 0.5f), 0, LIGHTER(PIC[N.id].c, 0.22f - 0.32f * (i / n) / n),
                    LIGHTER(PIC[N.id].c, 0.18f - 0.32f * (i / n) / n));
            else panel3d(c, inset(z, 1.5f), 5, a);
        } else if (N.v[i] == 2 && N.shown <= 0) {
            line(c, z.x + 14, z.y + 14, z.x + q - 14, z.y + q - 14, 2.4f, alpha(ink, 0.35f)),
                line(c, z.x + q - 14, z.y + 14, z.x + 14, z.y + q - 14, 2.4f, alpha(ink, 0.35f));
        }
    }
    if (N.shown <= 0) {
        for (int i = 1; i < n; i++)
            fill(c, R(o + i * q - 0.5f, o, i % 5 ? 1 : 2.4f, n * q), alpha(ink, i % 5 ? 0.16f : 0.5f)),
                fill(c, R(o, o + i * q - 0.5f, n * q, i % 5 ? 1 : 2.4f), alpha(ink, i % 5 ? 0.16f : 0.5f));
        if (in || N.keys) round_line(c, inset(R(o + N.cx * q, o + N.cy * q, q, q), 1), 5, 2.5f, T.accent);
    }
    view_end(u, &v);
    int found = 0, all = 0;
    for (int i = 0; i < LEN(PIC); i++)
        if ((strcspn(PIC[i].p, " ") > 10) == (G.mode == 1)) all++, found += N.done[i];
    side_fact(u, &s, "Time", sfmt("%d:%02d", (int)G.t / 60, (int)G.t % 60));
    side_fact(u, &s, "Found", sfmt("%d of %d", found, all));
    side_gap(&s, 10);
    if (side_button(u, &s, "bulb|Hint", 0) && G.dt > 0) {  // a place that follows from what is there
        for (int k = 0, at = rnd(n * n); k < n * n; k++, at = (at + 1) % (n * n))
            if (N.sol[at] ? N.v[at] != 1 : N.v[at] == 1) {
                N.v[at] = N.sol[at] ? 1 : 2, N.wrong++, N.cx = at % n, N.cy = at / n, sfx(SFX_COIN);
                break;
            }
    }
    if (side_button(u, &s, "eraser|Clear all", 0) && !G.over) memset(N.v, 0, sizeof(N.v));
    if (side_button(u, &s, "chevron-right|Another one", 0)) {
        int k = N.id;
        do k = (k + 1) % LEN(PIC);
        while ((strcspn(PIC[k].p, " ") > 10) != (n > 10));
        n_want = k, n_start(), G.t = 0, G.over = false;
    }
    if (!s.row)
        text_wrap(u->c, R(s.r.x, s.r.y + 6, s.r.w, 90), 0, F_REG, T.fs - 1,
            "The numbers tell how long the filled groups in each line are. A right click marks a place that stays empty.",
            T.faint);
    if (full && !G.over) {
        N.done[N.id] = 1;
        game_end(true, PIC[N.id].name,
            N.wrong ? sfmt("Found with %d hint%s.", N.wrong, N.wrong > 1 ? "s" : "") : "Found without a hint.");
        n_found(true);
    }
}

static void n_tile(struct canvas *c, float t) {
    u8 g[225];
    int id = (int)(t / 2.5f) % 24, n = n_read(id, g);
    round_fill(c, R(37, 7, 86, 86), 5, 0xFFF4F6FF);
    int upto = (int)(fmodf(t, 2.5f) * 80);
    if (t < 1.01f) upto = 100;
    for (int i = 0; i < n * n && i < upto; i++)
        if (g[i]) fill(c, R(40 + i % n * 8, 10 + i / n * 8, 7.6f, 7.6f), PIC[id].c);
}

// ---- five letters ---------------------------------------------------------------------------------
static struct {
    char want[8], row[6][8];
    int n, at, streak;
    double flip, shake;
    char note[60];
    int from;
} L;

static void l_start(void) {
    int streak = L.streak, n = 0;
    memset(&L, 0, sizeof(L));
    L.streak = streak, L.flip = -9, L.shake = -9;
    static char last[8];
    for (int pass = 0, pick = 0; pass < 2; pass++) {  // counts the words with five letters, then takes one
        int k = 0;
        for (const char *p = word_list(), *e; *p; p = *e ? e + 1 : e) {
            e = strchrnul(p, ' ');
            if (e - p != 5) continue;
            if (pass && k == pick) memcpy(L.want, p, 5);
            k++;
        }
        if (!pass) n = k, pick = rnd(n);
        else if (!strcmp(last, L.want)) pass = 0, pick = (pick + 7) % n;
    }
    memcpy(last, L.want, 6);
}

static int l_save(char *b, int n) {
    int o = snprintf(b, n, "%s %d %d", L.want, L.streak, L.n);
    for (int i = 0; i < L.n; i++) o += snprintf(b + o, n - o, " %s", L.row[i]);
    return o;
}

static bool l_load(char *b) {
    int k = 0;
    if (sscanf(b, "%5s %d %d%n", L.want, &L.streak, &L.n, &k) != 3 || strlen(L.want) != 5 || L.n < 0 || L.n > 5)
        return false;
    for (int i = 0; i < L.n; i++) {
        int m = 0;
        if (sscanf(b + k, " %5s%n", L.row[i], &m) != 1 || strlen(L.row[i]) != 5) return false;
        k += m;
    }
    return true;
}

static void l_marks(const char *w, int *m) {  // 2 right place, 1 somewhere else, 0 not there
    int left[26] = { 0 };
    for (int i = 0; i < 5; i++) m[i] = w[i] == L.want[i] ? 2 : (left[L.want[i] - 'a']++, 0);
    for (int i = 0; i < 5; i++)
        if (!m[i] && left[w[i] - 'a'] > 0) m[i] = 1, left[w[i] - 'a']--;
}

static void l_letter(int k) {
    char *w = L.row[L.n];
    if (G.over || now_s() - L.flip < 1.1 * !headless) return;
    if (k == -1 && L.at) w[--L.at] = 0;
    else if (k >= 'a' && k <= 'z' && L.at < 5) w[L.at++] = k, sfx(SFX_TICK);
    else if (k == '\n') {
        bool listed = false;
        for (const char *p = word_list(); !listed && L.at == 5 && (p = strstr(p, w)); p++)
            listed = (p[5] == ' ' || !p[5]) && (p == word_list() || p[-1] == ' ');
        if (L.at < 5 || (!listed && dict_knows(w) == 0)) {
            snprintf(L.note, sizeof(L.note), L.at < 5 ? "Five letters, please" : "“%s” is not in the dictionary", w);
            L.shake = now_s(), sfx(SFX_BAD);
            return;
        }
        L.flip = now_s(), L.at = 0, L.n++, *L.note = 0;
        sfx(SFX_CARD);
        if (!strcmp(w, L.want)) G.score = L.n, L.streak++, L.from = 1;
        else if (L.n == 6) L.streak = 0, L.from = 2;
    }
}

static void l_frame(struct ui *u, struct rect r) {
    static const color C[] = { 0xFF6B7288, 0xFFE0A92E, 0xFF3FAE62 };
    round_grad(u->c, r, 0, T.dark ? 0xFF24213A : 0xFFFBF7FF, T.dark ? 0xFF171527 : 0xFFE6E0F6);
    struct view v = view_begin(u, inset(r, 8), 560, 620);
    struct canvas *c = u->c;
    double t = now_s();
    int know[26];
    memset(know, -1, sizeof(know));
    float age = P.anim && !headless ? (t - L.flip) : 9;
    if (G.dt > 0) {
        for (int k = 'A'; k <= 'Z'; k++)
            if (ui_key(u, 0, k) || ui_key(u, M_SHIFT, k)) l_letter(tolower(k));
        if (ui_key(u, 0, KEY_BACKSPACE)) l_letter(-1);
        if (ui_key(u, 0, KEY_ENTER)) l_letter('\n');
    }
    for (int y = 0; y < 6; y++) {
        int m[5];
        bool set = y < L.n;
        if (set) l_marks(L.row[y], m);
        float sh =
            y == L.n && t - L.shake < 0.4 && P.anim ? sinf((t - L.shake) * 50) * 7 * (1 - (t - L.shake) / 0.4) : 0;
        for (int x = 0; x < 5; x++) {
            float a = y == L.n - 1 ? clampf(age * 2.6f - x * 0.45f, 0, 1) : 1, k = set ? fabsf(1 - 2 * a) : 1;
            if (!set) a = 0;
            struct rect b = R(280 - 5 * 34 + x * 68 + sh + 2, 14 + y * 66 + 30 * (1 - k), 60, 60 * MAX(k, 0.03f));
            char ch = L.row[y][x];
            bool open = set && a >= 0.5f;
            if (open) round_grad(c, b, 9 * k, LIGHTER(C[m[x]], 0.12f), C[m[x]]);
            else
                round_fill(c, b, 9 * k, T.dark ? 0x22FFFFFF : 0xFFFFFFFF),
                    round_line(c, b, 9 * k, 2, ch ? alpha(T.text, 0.5f) : alpha(T.text, 0.18f));
            if (ch && k > 0.4f)
                text_in(c, b, A_CENTER, F_BOLD, 30 * k, sfmt("%c", toupper(ch)), open ? 0xFFFFFFFF : T.text);
            if (open) know[ch - 'a'] = MAX(know[ch - 'a'], m[x]);
        }
    }
    static const char *const KB[] = { "qwertyuiop", "asdfghjkl", "+zxcvbnm-" };
    float y = 432;
    for (int k = 0; k < 3; k++, y += 58) {
        int n = strlen(KB[k]);
        float w = 48, x = 280 - (n * w + (k == 2 ? 48 : 0)) / 2;
        for (int i = 0; i < n; i++) {
            char ch = KB[k][i];
            bool wide = ch == '+' || ch == '-';
            struct rect b = R(x + 2, y, w - 4 + (wide ? 24 : 0), 50);
            x += w + (wide ? 24 : 0);
            int s = wide ? -1 : know[ch - 'a'];
            bool over = inside(b, VX, VY) && G.dt > 0;
            round_fill(c, b, 8,
                s >= 0     ? (s ? C[s] : alpha(C[0], T.dark ? 0.35f : 0.55f))
                    : over ? alpha(T.text, 0.26f)
                           : alpha(T.text, 0.15f));
            if (ch == '-') icon(c, "arrow-left", center(b, 20, 20), T.text);
            else
                text_in(c, b, A_CENTER, F_BOLD, ch == '+' ? 13 : 18, ch == '+' ? "Enter" : sfmt("%c", toupper(ch)),
                    s > 0        ? 0xFFFFFFFF
                        : s == 0 ? alpha(T.text, 0.5f)
                                 : T.text);
            if (over && VCLICK) l_letter(ch == '+' ? '\n' : ch == '-' ? -1 : ch);
        }
    }
    text_in(c, R(0, 408, 560, 20), A_CENTER, F_MED, 14,
        *L.note && t - L.shake < 2.5 ? L.note
            : L.streak > 1           ? sfmt("%d words in a row", L.streak)
                                     : "",
        T.dim);
    view_end(u, &v);
    if (age < 1.4f || t - L.shake < 0.4) ui_wake(u, 0.016);
    else if (L.from == 1) {
        static const char *const W[] = { "At once!", "Brilliant!", "Great!", "Well done!", "Good!", "Just in time!" };
        L.from = 0, game_end(true, W[CLAMP(L.n - 1, 0, 5)], sfmt("The word was “%s”.", L.want));
    } else if (L.from == 2) L.from = 0, game_end(false, "Not this time", sfmt("The word was “%s”.", L.want));
}

static void l_tile(struct canvas *c, float t) {
    static const char *const W[] = { "HOUSE", "PLANT", "SMILE" };
    static const char *const M[] = { "00112", "01002", "22222" };
    static const color C[] = { 0xFF6B7288, 0xFFE0A92E, 0xFF3FAE62 };
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 5; x++) {
            float a = y < 2 || t < 1.01f ? 1 : clampf(fmodf(t, 3) * 2.2f - x * 0.4f, 0, 1), k = fabsf(1 - 2 * a);
            struct rect b = R(13 + x * 27.5f, 9 + y * 28 + 12.5f * (1 - k), 25, 25 * MAX(k, 0.05f));
            round_fill(c, b, 4 * k, a > 0.5f ? C[M[y][x] - '0'] : 0x44FFFFFF);
            if (k > 0.4f) text_in(c, b, A_CENTER, F_BOLD, 14 * k, sfmt("%c", W[y][x]), 0xFFFFFFFF);
        }
}

#ifdef VX_HOST
int gs_check(void) {
    int bad = 0;
    srand(5);
    for (int m = 0; m < 4; m++)
        for (int k = 0; k < 6; k++) {
            memset(&K, 0, sizeof(K));
            double t = now_s();
            k_make(m);
            u8 g[81];
            memcpy(g, K.v, 81);
            int n = k_solve(g, 2), left = 81 - (int)(memchr(K.v, 0, 1) != NULL);
            left = 0;
            for (int i = 0; i < 81; i++) left += K.v[i] != 0;
            if (!k || n != 1)
                printf("sudoku level %d: %d numbers, %d solution, %.0f ms\n", m, left, n, (now_s() - t) * 1000);
            bad += n != 1;
        }
    for (int i = 0; i < LEN(PIC); i++) {
        u8 s[225], g[225];
        const char *p = PIC[i].p;
        int n = strcspn(p, " ");
        if ((int)strlen(p) != n * (n + 1) - 1) {
            printf("picture %s: %d letters instead of %d\n", PIC[i].name, (int)strlen(p), n * (n + 1) - 1), bad++;
            for (int k = 0; *p; k++, p += strcspn(p, " "), p += *p == ' ')
                if ((int)strcspn(p, " ") != n) printf("  row %d has %d\n", k + 1, (int)strcspn(p, " "));
            continue;
        }
        n_read(i, s);
        if (!n_solve(s, n, g)) {
            printf("picture %s cannot be found without guessing\n", PIC[i].name), bad++;
            for (int k = 0; k < n * n; k++)
                printf("%c%s", g[k] ? (g[k] == 1 ? '#' : '.') : '?', k % n == n - 1 ? "\n" : "");
        }
    }
    double t = now_s(), most = 0;
    for (int l = 1; l <= 40; l++) {
        double a = now_s();
        O.level = l, o_start();
        most = MAX(most, now_s() - a);
        int nb = __builtin_popcountll(O.box);
        if (nb != __builtin_popcountll(O.goal) || (O.box & ~O.floor) || O.box == O.goal || O.need < 1)
            printf("room %d is wrong (%d)\n", l, O.need), bad++;
        if (l % 8 == 1) printf("room %d: %d boxes, difficulty %d\n", l, nb, O.need);
    }
    printf("40 rooms in %.1f s, the slowest %.0f ms\n", now_s() - t, most * 1000);
    return bad;
}

static void q_bot(void) {  // tries all directions
    if (Q.fly) return;
    float top = -1, best = Q.a;
    for (float a = -3; a < -0.12f; a += 0.03f) {
        float x = 240, y = 604, dx = cosf(a) * 8, dy = sinf(a) * 8;
        for (int i = 0; i < 200 && !q_hits(x, y); i++) {
            x += dx, y += dy;
            if (x < 20 || x > 460) dx = -dx, x = clampf(x, 20, 460);
        }
        float v = 0;
        for (int i = 0; i < BW * BH; i++)
            if (Q.g[i / BW][i % BW] == Q.cur + 1 && hypotf(q_x(i % BW, i / BW) - x, q_y(i / BW) - y) < 46)
                v += 2 - i / BW * 0.02f;
        v -= y * 0.001f;
        if (v > top || a < -2.99f) top = v, best = a;
    }
    Q.a = best;
    bot_key(' ', (int)(G.t * 20) % 4 == 0);
}

static void j_bot(void) {
    if (J.idle > 0.05f && J.swap <= 0) j_try(J.hx, J.hy, J.htx, J.hty);
}
#endif

const struct game GS_PUZZLE[] = { { "sudoku", "Sudoku", "Every number once in each row, column and box", G_PUZZLE,
                                      0xFF5B74F0, 0xFF33349A, "Easy|Middle|Hard|Master",
                                      "1 to 9\tset a number\nArrows\tmove\nN\tnotes on or off\nZ\tundo\nDel\tclear",
                                      RES_LOW, NULL, k_start, k_frame, k_tile, true, k_save, k_load },
    { "jewels", "Jewels", "Three in a row, and better: four and five", G_PUZZLE, 0xFF5A2F92, 0xFF23104A,
        "Calm|Against the clock",
        "Click two\tchange places\nor drag\tthe same\nFour in a row\tclears a line\nFive in a row\ta star for one kind",
        RES_HIGH, .start = j_start, .frame = j_frame, .tile = j_tile, BOT(j_bot) },
    { "warehouse", "Warehouse", "Push every box to its place, room after room", G_PUZZLE, 0xFF7C88B8, 0xFF56618C, NULL,
        "Arrows or click\twalk and push\nZ\tundo\nClick the floor\twalk there", RES_NONE, NULL, o_start, o_frame,
        o_tile, true, o_save, o_load },
    { "bubbles", "Bubbles", "Three of one colour burst", G_PUZZLE, 0xFF1F5D8C, 0xFF0F2440, NULL,
        "Mouse\taim\nClick or Space\tshoot\nRight click\tthe other colour", RES_HIGH, .start = q_start,
        .frame = q_frame, .tile = q_tile, BOT(q_bot) },
    { "pictures", "Hidden Pictures", "Numbers tell which squares are filled", G_PUZZLE, 0xFF4A9BC8, 0xFF2A5A90,
        "Small|Large", "Click or drag\tfill\nRight click\tstays empty\nArrows, Space, X\twithout the mouse", RES_NONE,
        NULL, n_start, n_frame, n_tile, true, n_save, n_load },
    { "letters", "Five Letters", "Find the word in six tries", G_PUZZLE, 0xFF4B3F86, 0xFF241E48, NULL,
        "Letters\ta word\nEnter\ttry it\nGreen\tright place\nYellow\tanother place", RES_LOW, "tries", l_start, l_frame,
        l_tile, true, l_save, l_load },
    { "tiles", "Sliding Tiles", "Bring the numbers in order", G_PUZZLE, 0xFFB98A5E, 0xFF6E4A2E, "3 × 3|4 × 4|5 × 5",
        "Arrows or click\tpush a tile", RES_LOW, "moves", v_start, v_frame, v_tile, true, v_save, v_load },
    { 0 } };
