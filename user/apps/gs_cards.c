// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio, cards: Klondike, FreeCell and Spider on one table.
#include "gs.h"

enum { KLONDIKE, FREECELL, SPIDER };
enum { P_STOCK, P_WASTE, P_FOUND, P_TAB, P_CELL };
enum { CW = 92, CH = 128, GAP = 12, NP = 16 };
// a card: 0 to 51 = suit * 13 + rank, 64 for the second pack, 128 when it lies face up
#define RANK(c) (((c) & 63) % 13)
#define SUIT(c) (((c) & 63) / 13)  // spades, hearts, clubs, diamonds: odd ones are red
#define UP      128

struct table {
    u8 c[NP][104], n[NP];
};
static struct {
    int game, np, cols, moves, limit;
    u8 kind[NP];
    float x[NP], y[NP];
    struct table t, *was;
    int nwas;
    int from, at;  // the cards that are being held: pile and index; from = -1 none
    float gx, gy, sx, sy;
    bool moved;
    float cx[128], cy[128];
    int hint_p, hint_i, hint_to;
    double hint_t, step_t;
    bool auto_;
    char note[60];
    double note_t;
} D;

static const color RED = 0xFFD8293C, BLACK = 0xFF23263A;

// ---- pictures of the cards --------------------------------------------------------------------------
static void suit(struct canvas *c, int s, float x, float y, float size, color col) {  // around x, y
    static const char *const P_[] = {
        "M12 2C17 7.500 22 10.500 22 15a4.500 4.500 0 0 1-8.500 2c.2 2 .8 3.500 2 5h-7c1.200-1.500 1.800-3 2-5A4.500 4.500 0 0 1 2 15C2 10.500 7 7.500 12 2z",
        "M12 21.500C5 15.500 2 11.500 2 7.800A5.200 5.200 0 0 1 12 6a5.200 5.200 0 0 1 10 1.800C22 11.500 19 15.500 12 21.500z",
        "M12 2a4.700 4.700 0 0 1 4.200 6.800 4.700 4.700 0 1 1-2.700 8.400c.2 1.800.8 3.300 2 4.800h-7c1.200-1.500 1.800-3 2-4.800A4.700 4.700 0 1 1 7.800 8.800 4.700 4.700 0 0 1 12 2z",
        "M12 1.500L20.500 12 12 22.500 3.500 12z"
    };
    p_begin(c), p_svg(P_[s], x - size / 2, y - size / 2, size / 24), p_fill(col);
}

static void half_court(
    struct canvas *c, float x, float y, int rank, int s) {  // the upper half; y: the middle of the card
    color a = s & 1 ? 0xFFD8394A : 0xFF3559B8, b = s & 1 ? 0xFF2F3F86 : 0xFFC23A48, gold = 0xFFF1BE3E,
          skin = 0xFFF6D3B0,
          hair = rank == 10 ? 0xFF9A5B2A
        : rank == 11        ? 0xFF7A3F1E
                            : 0xFFD9D3CB;
#define Q(px, py) x + (px), y + (py)
    if (rank == 11)
        p_begin(c), p_move(Q(-14, -34)), p_cubic(Q(-20, -20), Q(-17, -8), Q(-20, 0)), p_line(Q(20, 0)),
            p_cubic(Q(17, -8), Q(20, -20), Q(14, -34)), p_close(), p_fill(hair);
    p_begin(c), p_move(Q(-29, 0)), p_line(Q(-26, -14)), p_quad(Q(-14, -23), Q(0, -23)), p_quad(Q(14, -23), Q(26, -14)),
        p_line(Q(29, 0)), p_close(), p_fill_grad(LIGHTER(a, 0.12f), DARKER(a, 0.12f), 0, y - 23, 0, y);
    for (int i = -1; i < 2; i += 2)
        p_begin(c), p_move(Q(i * 26, -14)), p_line(Q(i * 29, 0)), p_line(Q(i * 21, 0)), p_line(Q(i * 19, -18.5f)),
            p_close(), p_fill(gold);
    p_begin(c), p_move(Q(-11, -22.5f)), p_line(Q(0, -6)), p_line(Q(11, -22.5f)), p_close(), p_fill(b);
    p_begin(c), p_move(Q(-11, -22.5f)), p_line(Q(0, -6)), p_line(Q(11, -22.5f)), p_stroke(2, gold);
    disc(c, Q(0, -3), 2.2f, gold);
    if (rank != 11)
        p_begin(c), p_move(Q(11.5f, -36)), p_arc(x, y - 34, 11.5f, 12.5f, 0, 6.2831853f), p_close(), p_fill(hair);
    if (rank == 12)
        p_begin(c), p_move(Q(-9.5f, -34)), p_quad(Q(-10, -20), Q(0, -14)), p_quad(Q(10, -20), Q(9.5f, -34)), p_close(),
            p_fill(hair);
    p_begin(c), p_move(Q(8.6f, -34)), p_arc(x, y - 34, 8.6f, 10, 0, 6.2831853f), p_close(), p_fill(skin);
    if (rank == 12)
        p_begin(c), p_move(Q(-8.6f, -31)), p_quad(Q(0, -33), Q(8.6f, -31)), p_quad(Q(8, -20), Q(0, -18)),
            p_quad(Q(-8, -20), Q(-8.6f, -31)), p_close(), p_fill(hair);
    disc(c, Q(-3.3f, -35), 1.1f, 0xFF2A2030), disc(c, Q(3.3f, -35), 1.1f, 0xFF2A2030);
    line(c, Q(-2, -28.6f), Q(2, -28.6f), 1.3f, rank == 11 ? 0xFFD0394A : 0xFFA05A4A);
    if (rank == 11) disc(c, Q(-5.6f, -31), 1.7f, 0x50E8505A), disc(c, Q(5.6f, -31), 1.7f, 0x50E8505A);
    if (rank == 10) {  // a cap with a feather
        p_begin(c), p_move(Q(-11.5f, -38)), p_quad(Q(-11, -49), Q(1, -48.5f)), p_quad(Q(12, -48), Q(11.5f, -38)),
            p_quad(Q(0, -43), Q(-11.5f, -38)), p_close(), p_fill(b);
        p_begin(c), p_move(Q(5, -43)), p_quad(Q(18, -51), Q(20, -40)), p_quad(Q(13, -42), Q(5, -43)), p_close(),
            p_fill(gold);
    } else {
        p_begin(c), p_move(Q(-11, -39)), p_line(Q(-13, -51)), p_line(Q(-6, -45.5f)), p_line(Q(0, -53)),
            p_line(Q(6, -45.5f)), p_line(Q(13, -51)), p_line(Q(11, -39)), p_quad(Q(0, -42.5f), Q(-11, -39)), p_close(),
            p_fill_grad(0xFFFFE28A, 0xFFE09A1E, 0, y - 53, 0, y - 39);
        for (int i = -1; i < 2; i++) disc(c, Q(i * 13, i ? -51.5f : -53.5f), 1.9f, rank == 11 ? 0xFFFFFFFF : b);
    }
#undef Q
}

static void card_face(struct canvas *c, float x, float y, int k) {
    int r = RANK(k), s = SUIT(k);
    color col = s & 1 ? RED : BLACK;
    static const char *const N[] = { "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K" };
    round_fill(c, R(x, y, CW, CH), 8, 0xFFB9BECB);
    round_grad(c, R(x + 0.8f, y + 0.8f, CW - 1.6f, CH - 1.6f), 7.3f, 0xFFFFFFFF, 0xFFF3F4F8);
    struct turn t;
    for (int i = 0; i < 2; i++) {
        struct canvas o, *d = c;
        if (i) o = turned(c, &t, R(x, y, CW, CH), 180, false, false), d = &o;
        text_in(d, R(x + 1, y + 5, 21, 18), A_CENTER, F_BOLD, r == 9 ? 15 : 17, N[r], col);
        suit(d, s, x + 11.5f, y + 31, 13, col);
        if (r < 10) continue;
        struct rect f = R(x + 23, y + 12, CW - 46, CH / 2 - 12);
        fill(d, f, s & 1 ? 0xFFFFF1EC : 0xFFEEF3FF);
        struct box old = clip_to(c, i ? R(f.x, y + CH / 2, f.w, f.h) : f);  // as it lies on the table
        half_court(d, x + CW / 2, y + CH / 2, r, s);
        c->clip = old;
        fill(d, R(f.x - 1, f.y - 1, f.w + 2, 1.2f), 0xFFC9A24A),
            fill(d, R(f.x - 1, f.y - 1, 1.2f, f.h + 1), 0xFFC9A24A),
            fill(d, R(f.x + f.w, f.y - 1, 1.2f, f.h + 1), 0xFFC9A24A);
        suit(d, s, x + 31, y + 21, 12, col);
    }
    if (r > 9) return;
    if (!r) return suit(c, s, x + CW / 2, y + CH / 2, s ? 38 : 50, col);
    static const char *const PIP[] = { "", "b0b8", "b0b4b8", "a0c0a8c8", "a0c0b4a8c8", "a0c0a4c4a8c8", "a0c0b2a4c4a8c8",
        "a0c0b2a4c4b6a8c8", "a0c0a3c3b4a5c5a8c8", "a0c0b1a3c3a5c5b7a8c8" };
    static const float YY[] = { 0, 0.165f, 0.25f, 0.333f, 0.5f, 0.667f, 0.75f, 0.835f, 1 };
    for (const char *p = PIP[r]; *p; p += 2) {
        float px = x + CW / 2 + (*p - 'b') * 18.5f, q = YY[p[1] - '0'], py = y + 24 + q * (CH - 48);
        if (q <= 0.5f) suit(c, s, px, py, 18, col);
        else {
            struct canvas d = turned(c, &t, R(px - 10, py - 10, 20, 20), 180, false, false);
            suit(&d, s, px, py, 18, col);
        }
    }
}

static void card_back(struct canvas *c, float x, float y) {
    round_fill(c, R(x, y, CW, CH), 8, 0xFFB9BECB),
        round_fill(c, R(x + 0.8f, y + 0.8f, CW - 1.6f, CH - 1.6f), 7.3f, 0xFFFFFFFF);
    round_grad(c, R(x + 5, y + 5, CW - 10, CH - 10), 5, 0xFF6A5CF0, 0xFF3A2FA8);
    p_begin(c);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 4; k++) {
            float px = x + 20 + i * 26, py = y + 21 + k * 28.7f;
            p_move(px, py - 13), p_line(px + 12, py), p_line(px, py + 13), p_line(px - 12, py), p_close();
        }
    p_stroke(1.1f, 0x55FFFFFF);
    disc(c, x + CW / 2, y + CH / 2, 19, 0xFF4A3EC8), ring(c, x + CW / 2, y + CH / 2, 19, 1.6f, 0xAAFFFFFF);
    logo(c, R(x + CW / 2 - 12, y + CH / 2 - 12, 24, 24), 0xFFFFFFFF, 0xFFD9D4FF);
    round_line(c, R(x + 5, y + 5, CW - 10, CH - 10), 5, 1, 0x66FFFFFF);
}

static void playing_card(struct canvas *c, float x, float y, int k, bool high) {
    if (high) shadow(c, R(x, y, CW, CH), 8, 16, 6, 0x70000000);
    else round_fill(c, R(x - 0.6f, y + 1.6f, CW + 1.2f, CH), 8, 0x38000000);
    if (k & UP) card_face(c, x, y, k);
    else card_back(c, x, y);
}

// ---- rules ----------------------------------------------------------------------------------------------
static int top_of(int p) { return D.t.n[p] ? D.t.c[p][D.t.n[p] - 1] : -1; }

static int room(int except) {  // FreeCell: how many cards can be moved at once
    int cells_ = 0, cols = 0;
    for (int p = 0; p < D.np; p++)
        cells_ += D.kind[p] == P_CELL && !D.t.n[p], cols += D.kind[p] == P_TAB && !D.t.n[p] && p != except;
    return (cells_ + 1) << cols;
}

static bool can_take(int p, int i) {
    int n = D.t.n[p];
    const u8 *c = D.t.c[p];
    if (i < 0 || i >= n || !(c[i] & UP) || D.kind[p] == P_STOCK || (D.kind[p] == P_FOUND && D.game == SPIDER))
        return false;
    if (D.kind[p] != P_TAB) return i == n - 1;
    for (int k = i; k + 1 < n; k++) {
        if (RANK(c[k]) != RANK(c[k + 1]) + 1) return false;
        if (D.game == SPIDER ? SUIT(c[k]) != SUIT(c[k + 1]) : ((SUIT(c[k]) ^ SUIT(c[k + 1])) & 1) == 0) return false;
    }
    return D.game != FREECELL || n - i <= room(-1);
}

static bool can_put(int from, int i, int p) {
    int k = D.t.c[from][i], n = D.t.n[from] - i, t = top_of(p);
    if (p == from) return false;
    if (D.kind[p] == P_CELL) return n == 1 && t < 0;
    if (D.kind[p] == P_FOUND)
        return D.game != SPIDER && n == 1 && (t < 0 ? RANK(k) == 0 : SUIT(t) == SUIT(k) && RANK(t) + 1 == RANK(k));
    if (D.kind[p] != P_TAB) return false;
    if (D.game == FREECELL && n > room(t < 0 ? p : -1)) return false;
    if (t < 0) return D.game != KLONDIKE || RANK(k) == 12;
    return RANK(t) == RANK(k) + 1 && (D.game == SPIDER || ((SUIT(t) ^ SUIT(k)) & 1));
}

static void remember(void) {
    if (!(D.nwas & 63)) D.was = realloc(D.was, (D.nwas + 64) * sizeof(*D.was));
    D.was[D.nwas++] = D.t;
    D.moves++;
}

static void tell(const char *s) { snprintf(D.note, sizeof(D.note), "%s", s), D.note_t = now_s(); }

static bool finished(void) {
    int n = 0;
    for (int p = 0; p < D.np; p++) n += D.kind[p] == P_FOUND ? D.t.n[p] : 0;
    return n == (D.game == SPIDER ? 104 : 52);
}

static void turn_up(int p) {  // the card that lies free now; Spider: whole suits go away
    if (D.t.n[p] && D.kind[p] == P_TAB) D.t.c[p][D.t.n[p] - 1] |= UP;
}

static void done_suits(void) {
    for (int p = 0; p < D.np && D.game == SPIDER; p++) {
        int n = D.t.n[p];
        if (D.kind[p] != P_TAB || n < 13 || RANK(D.t.c[p][n - 13]) != 12 || !can_take(p, n - 13)) continue;
        for (int k = 0; k < 13; k++) D.t.c[1][D.t.n[1]++] = D.t.c[p][--D.t.n[p]];
        turn_up(p);
        sfx(SFX_COIN), bits(D.x[1] + CW / 2, D.y[1] + CH / 2, 20, 170, 5, 0.9f, 0xFFFFE07A);
    }
}

static void put(int from, int i, int p) {
    remember();
    int n = D.t.n[from] - i;
    memcpy(D.t.c[p] + D.t.n[p], D.t.c[from] + i, n);
    D.t.n[p] += n, D.t.n[from] = i;
    turn_up(from), done_suits();
    sfx(D.kind[p] == P_FOUND ? SFX_COIN : SFX_CARD);
    if (D.kind[p] == P_FOUND) bits(D.x[p] + CW / 2, D.y[p] + CH / 2, 6, 110, 3.5f, 0.5f, 0xFFFFE07A);
}

static int best_place(int from, int i) {  // where a click sends the cards
    int best = -1, top = 0;
    for (int p = 0; p < D.np; p++) {
        if (!can_put(from, i, p)) continue;
        int t = top_of(p),
            v = D.kind[p] == P_FOUND                              ? 9
            : D.kind[p] == P_CELL                                 ? 1
            : t < 0                                               ? 2
            : D.game == SPIDER && SUIT(t) == SUIT(D.t.c[from][i]) ? 8
                                                                  : 5;
        if (t < 0 && D.kind[p] == P_TAB && i == 0 && D.kind[from] == P_TAB)
            continue;  // from one empty place to the other
        if (D.kind[from] == P_FOUND) continue;
        if (v > top) top = v, best = p;
    }
    return best;
}

static void stock(void) {
    if (D.game == KLONDIKE) {
        if (!D.t.n[0] && !D.t.n[1]) return;
        remember();
        if (D.t.n[0]) {
            for (int k = 0; k < (G.mode ? 3 : 1) && D.t.n[0]; k++) D.t.c[1][D.t.n[1]++] = D.t.c[0][--D.t.n[0]] | UP;
        } else
            while (D.t.n[1]) D.t.c[0][D.t.n[0]++] = D.t.c[1][--D.t.n[1]] & ~UP;
        sfx(SFX_CARD);
    } else if (D.game == SPIDER) {
        if (!D.t.n[0]) return;
        for (int p = 2; p < 12; p++)
            if (!D.t.n[p]) return tell("First fill the empty places"), sfx(SFX_BAD);
        remember();
        for (int p = 2; p < 12; p++) D.t.c[p][D.t.n[p]++] = D.t.c[0][--D.t.n[0]] | UP;
        done_suits(), sfx(SFX_CARD);
    }
}

static bool all_sorted(void) {  // nothing is hidden any more: the rest goes by itself
    if (D.game == SPIDER) return false;
    if (D.game == KLONDIKE && (D.t.n[0] || D.t.n[1])) return false;
    for (int p = 0; p < D.np; p++)
        for (int i = 0; i < D.t.n[p] && D.kind[p] == P_TAB; i++) {
            if (!(D.t.c[p][i] & UP)) return false;
            if (i && RANK(D.t.c[p][i]) > RANK(D.t.c[p][i - 1])) return false;
        }
    return true;
}

static bool to_top(void) {  // one card to its suit
    for (int p = 0; p < D.np; p++) {
        if ((D.kind[p] != P_TAB && D.kind[p] != P_CELL && D.kind[p] != P_WASTE) || !D.t.n[p]) continue;
        for (int q = 0; q < D.np; q++)
            if (D.kind[q] == P_FOUND && can_put(p, D.t.n[p] - 1, q)) return put(p, D.t.n[p] - 1, q), true;
    }
    return false;
}

static bool find_hint(void) {
    int top = 0;
    D.hint_t = now_s(), D.hint_p = -1;
    for (int p = 0; p < D.np; p++)
        for (int i = 0; i < D.t.n[p]; i++) {
            if (D.kind[p] == P_FOUND || !can_take(p, i)) continue;
            bool part = i && D.kind[p] == P_TAB && can_take(p, i - 1);  // of a row that belongs together
            for (int q = 0; q < D.np; q++) {
                if ((part && D.kind[q] != P_FOUND) || !can_put(p, i, q)) continue;
                int t = top_of(q),
                    v = D.kind[q] == P_FOUND       ? 40
                    : t >= 0 && D.kind[q] == P_TAB ? 8
                                                   : 1,
                    k = D.t.c[p][i];
                if (v < 40 && D.kind[p] == P_TAB) {
                    if (i && !(D.t.c[p][i - 1] & UP)) v += 9 + i;  // something hidden comes up
                    else if (!i) v = t < 0 ? 0 : v + 4;            // a place gets free
                    else if (D.game == KLONDIKE) v = 0;
                    else if (D.game == FREECELL) v = t >= 0 && !can_take(p, i - 1) ? 8 : t < 0 ? 1 : 0;
                } else if (v < 40 && D.kind[p] == P_WASTE) v = 5 + (t < 0);
                else if (v < 40 && D.kind[p] == P_CELL) v = t >= 0 ? 12 : 0;
                if (D.game == KLONDIKE && v == 40 && RANK(k) > 1) {  // others may still need it as a place
                    int low = 13;
                    for (int f = 0; f < D.np; f++)
                        if (D.kind[f] == P_FOUND) low = MIN(low, D.t.n[f]);
                    if (RANK(k) > low + 1) v = 7;
                }
                if (D.game == SPIDER && t >= 0)
                    v += SUIT(t) == SUIT(D.t.c[p][i]) ? 6 : i && SUIT(D.t.c[p][i - 1]) == SUIT(D.t.c[p][i]) ? -8 : 0;
                if (D.game == SPIDER && t >= 0 && i && D.t.c[p][i - 1] & UP &&
                    RANK(D.t.c[p][i - 1]) == RANK(D.t.c[p][i]) + 1 && SUIT(t) != SUIT(D.t.c[p][i]))
                    v = 0;
                if (v > top) top = v, D.hint_p = p, D.hint_i = i, D.hint_to = q;
            }
        }
    if (D.game == FREECELL && D.hint_p < 0)
        for (int p = 0; p < D.np && D.hint_p < 0; p++)
            if (D.kind[p] == P_TAB && D.t.n[p] > 1 && best_place(p, D.t.n[p] - 1) >= 0)
                D.hint_p = p, D.hint_i = D.t.n[p] - 1, D.hint_to = best_place(p, D.t.n[p] - 1);
    if (D.hint_p < 0 && D.game != FREECELL && (D.t.n[0] || (D.game == KLONDIKE && D.t.n[1])))
        D.hint_p = 0, D.hint_i = MAX(D.t.n[0] - 1, 0), D.hint_to = -1;
    if (D.hint_p < 0) tell("I do not see a move. Take some back?");
    return D.hint_p >= 0;
}

// ---- the table ----------------------------------------------------------------------------------------------
static void layout(int game) {
    int np = 0;
    D.game = game;
#define PILE(k, col, row) D.kind[np] = k, D.x[np] = 14 + (col) * (CW + GAP), D.y[np++] = 14 + (row) * (CH + 18)
    if (game == KLONDIKE) {
        D.cols = 7;
        PILE(P_STOCK, 0, 0), PILE(P_WASTE, 1, 0);
        for (int i = 0; i < 4; i++) PILE(P_FOUND, 3 + i, 0);
        for (int i = 0; i < 7; i++) PILE(P_TAB, i, 1);
    } else if (game == FREECELL) {
        D.cols = 8;
        for (int i = 0; i < 4; i++) PILE(P_CELL, i, 0);
        for (int i = 0; i < 4; i++) PILE(P_FOUND, 4 + i, 0);
        for (int i = 0; i < 8; i++) PILE(P_TAB, i, 1);
    } else {
        D.cols = 10;
        PILE(P_STOCK, 9, 0), PILE(P_FOUND, 0, 0);
        for (int i = 0; i < 10; i++) PILE(P_TAB, i, 1);
    }
#undef PILE
    D.np = np;
}

static void deal(int game) {
    free(D.was);
    memset(&D, 0, sizeof(D));
    layout(game);
    D.from = D.hint_p = -1;
    u8 c[104];
    int n = game == SPIDER ? 104 : 52;
    for (int i = 0; i < n; i++) {
        c[i] = i % 52 + (i > 51 ? 64 : 0);
        if (game == SPIDER) {  // with fewer suits; every card keeps a number of its own by its place
            int s = i / 13 % (G.mode == 0 ? 1 : G.mode == 1 ? 2 : 4);
            c[i] = s * 13 + i % 13;
        }
    }
    for (int i = n - 1; i > 0; i--) {
        int j = rnd(i + 1), t = c[i];
        c[i] = c[j], c[j] = t;
    }
    if (game == KLONDIKE) {
        for (int p = 0; p < 7; p++)
            for (int k = 0; k <= p; k++) D.t.c[6 + p][D.t.n[6 + p]++] = c[--n] | (k == p ? UP : 0);
        while (n) D.t.c[0][D.t.n[0]++] = c[--n];
    } else if (game == FREECELL)
        for (int i = 0; i < 52; i++) D.t.c[8 + i % 8][D.t.n[8 + i % 8]++] = c[i] | UP;
    else {
        for (int i = 0; i < 54; i++) D.t.c[2 + i % 10][D.t.n[2 + i % 10]++] = c[--n] | (i > 43 ? UP : 0);
        while (n) D.t.c[0][D.t.n[0]++] = c[--n];
    }
    sfx(SFX_CARD);
}

static void kl_start(void) { deal(KLONDIKE); }
static void fr_start(void) { deal(FREECELL); }
static void sp_start(void) { deal(SPIDER); }

static int save(char *b, int n) {
    if (!D.moves) return 0;
    int o = snprintf(b, n, "%d %d\n", D.game, D.moves);
    for (int p = 0; p < D.np; p++) {
        for (int i = 0; i < D.t.n[p]; i++) o += snprintf(b + o, n - o, "%02x", D.t.c[p][i]);
        b[o++] = '\n';
    }
    b[o] = 0;
    return o;
}

static bool load(char *b) {
    int game, moves, n = 0, all = 0;
    if (sscanf(b, "%d %d%n", &game, &moves, &n) != 2 || game != D.game) return false;
    memset(&D.t, 0, sizeof(D.t));
    D.moves = moves;
    b += n + 1;
    for (int p = 0; p < D.np; p++) {
        for (; isxdigit((u8)*b) && isxdigit((u8)b[1]) && D.t.n[p] < 104; b += 2, all++) {
            int k = 0;
            sscanf(b, "%2x", &k);
            if ((k & 63) > 51) return false;
            D.t.c[p][D.t.n[p]++] = k;
        }
        if (*b == '\n') b++;
    }
    return all == (game == SPIDER ? 104 : 52);
}

static void spot(int p, int i, float h, float *x, float *y) {  // where a card lies
    *x = D.x[p], *y = D.y[p];
    int n = D.t.n[p];
    if (D.kind[p] == P_WASTE) *x += MAX(0, i - MAX(n - (G.mode ? 3 : 1), 0)) * 24;
    if (D.kind[p] == P_STOCK && D.game == SPIDER) *x -= i / 10 * 9;
    if (D.kind[p] == P_FOUND && D.game == SPIDER) *x += i / 13 * 26;
    if (D.kind[p] != P_TAB) return;
    float down = 9, up = 30, sum = 0;
    for (int k = 0; k + 1 < n; k++) sum += D.t.c[p][k] & UP ? up : down;
    float f = MIN(1, (h - *y - CH - 8) / MAX(sum, 1));
    for (int k = 0; k < i; k++) *y += (D.t.c[p][k] & UP ? up : down) * f;
}

static void c_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 180);
    round_grad(u->c, r, 0,
        D.game == KLONDIKE       ? 0xFF1F7A58
            : D.game == FREECELL ? 0xFF2A6A8E
                                 : 0xFF6A3F78,
        D.game == KLONDIKE       ? 0xFF0E4A34
            : D.game == FREECELL ? 0xFF123E58
                                 : 0xFF38204A);
    float w = D.cols * (CW + GAP) + 16, h = clampf(w * r.h / r.w, 480, 900);
    struct view v = view_begin(u, r, w, h);
    struct canvas *c = u->c;
    struct table *t = &D.t;
    float glide = P.anim && !headless ? 1 - expf(-19 * MAX(G.dt, 0.016f)) : 1;
    bool moving = false;
    int over = -1, over_i = -1;
    for (int p = 0; p < D.np; p++) {  // the empty places
        struct rect q = R(D.x[p], D.y[p], CW, CH);
        if (D.kind[p] == P_WASTE) continue;
        round_fill(c, q, 8, 0x24000000), round_line(c, q, 8, 1.5f, 0x40FFFFFF);
        if (D.kind[p] == P_FOUND && D.game != SPIDER) text_in(c, q, A_CENTER, F_BOLD, 34, "A", 0x40FFFFFF);
        if (D.kind[p] == P_STOCK && D.game == KLONDIKE && !t->n[p] && t->n[1])
            icon(c, "restart", center(q, 36, 36), 0x80FFFFFF);
    }
    for (int p = 0; p < D.np; p++)
        for (int i = 0; i < t->n[p]; i++) {
            float x, y;
            spot(p, i, h, &x, &y);
            if (VX >= x && VX < x + CW && VY >= y && VY < y + CH) over = p, over_i = i;
        }
    for (int p = 0; p < D.np && over < 0; p++)
        if (VX >= D.x[p] && VX < D.x[p] + CW && VY >= D.y[p] && VY < (D.kind[p] == P_TAB ? h : D.y[p] + CH)) over = p;
    if (G.dt > 0 && !G.over && !D.auto_) {
        if (VCLICK && over >= 0) {
            if (D.kind[over] == P_STOCK) stock(), D.hint_p = -1;
            else if (over_i >= 0 && can_take(over, over_i)) {
                float x, y;
                spot(over, over_i, h, &x, &y);
                D.from = over, D.at = over_i, D.gx = VX - x, D.gy = VY - y, D.sx = VX, D.sy = VY, D.moved = false,
                D.hint_p = -1;
            }
        }
        if (D.from >= 0 && hypotf(VX - D.sx, VY - D.sy) > 5) D.moved = true;
        if (D.from >= 0 && !u->down) {
            int to = -1;
            if (!D.moved) to = best_place(D.from, D.at);
            else {  // the place that the card covers most
                float best = 0;
                for (int p = 0; p < D.np; p++) {
                    float x, y;
                    spot(p, MAX(t->n[p] - 1, 0), h, &x, &y);
                    float a = MAX(0, CW - fabsf(VX - D.gx - x)) * MAX(0, CH - fabsf(VY - D.gy - y));
                    if (a > best && can_put(D.from, D.at, p)) best = a, to = p;
                }
            }
            if (to >= 0) put(D.from, D.at, to);
            else if (!D.moved) sfx(SFX_TICK);
            D.from = -1;
        }
        if (game_key(u, ' ') && (D.game != FREECELL)) stock();
    } else if (!u->down) D.from = -1;
    bool wild = D.from >= 0 && D.moved;
    // every card glides to its place; those that move are drawn on top of the others
    static struct {
        float x, y;
        u8 k;
    } fly[104];
    int nf = 0;
    u8 used[128] = { 0 };
    for (int p = 0; p < D.np; p++) {
        int n = t->n[p],
            begin = D.kind[p] == P_STOCK               ? (D.game == SPIDER ? 0 : MAX(n - 1, 0))
            : D.kind[p] == P_WASTE                     ? MAX(n - 4, 0)
            : D.kind[p] == P_FOUND && D.game != SPIDER ? MAX(n - 2, 0)
                                                       : 0;
        for (int i = 0; i < n; i++) {
            int k = t->c[p][i], id = k & 127;
            if (D.game == SPIDER) {  // the same card may be there eight times
                while (used[id]) id = (id + 13) % 104;
                used[id] = 1;
            }
            float x, y, *cx = &D.cx[id], *cy = &D.cy[id];
            spot(p, i, h, &x, &y);
            bool held = wild && p == D.from && i >= D.at;
            if (held) *cx = VX - D.gx, *cy = VY - D.gy + (i - D.at) * 30;
            else if (D.game == SPIDER && D.kind[p] != P_TAB) *cx = x, *cy = y;
            else *cx += (x - *cx) * glide, *cy += (y - *cy) * glide;
            bool far = held || fabsf(*cx - x) + fabsf(*cy - y) > 0.7f;
            if (!far) *cx = x, *cy = y;
            else moving = true;
            if (D.game == SPIDER && D.kind[p] == P_STOCK && i % 10 != 9) continue;
            if (D.game == SPIDER && D.kind[p] == P_FOUND && i % 13 != 12) continue;
            if (i < begin && !far) continue;
            if (far && nf < LEN(fly)) fly[nf].x = *cx, fly[nf].y = *cy, fly[nf++].k = k;
            else playing_card(c, *cx, *cy, k, false);
            if (now_s() - D.hint_t < 2.2 && p == D.hint_p && i >= D.hint_i)
                round_line(c, R(*cx - 2, *cy - 2, CW + 4, CH + 4), 10, 4, 0xFFFFD84A), moving = true;
            if (now_s() - D.hint_t < 2.2 && D.hint_p >= 0 && p == D.hint_to && i == n - 1)
                round_line(c, R(*cx - 2, *cy - 2, CW + 4, CH + 4), 10, 4, 0xFF5AD1FF);
        }
        if (!n && now_s() - D.hint_t < 2.2 && D.hint_p >= 0 && p == D.hint_to)
            round_line(c, R(D.x[p] - 2, D.y[p] - 2, CW + 4, CH + 4), 10, 4, 0xFF5AD1FF);
    }
    for (int i = 0; i < nf; i++) playing_card(c, fly[i].x, fly[i].y, fly[i].k, true);
    bits_draw(c, 260);
    if (now_s() - D.note_t < 2.5 && *D.note) {
        float tw = text_w(F_MED, 17, D.note) + 40;
        round_fill(c, R(w / 2 - tw / 2, h - 60, tw, 40), 20, 0xD0101420),
            vtext(c, w / 2, h - 40, 17, F_MED, D.note, 0xFFFFFFFF), ui_wake(u, 0.2);
    }
    view_end(u, &v);
    if (moving || bits_busy()) ui_wake(u, 0.012);
    if (!G.over && G.dt > 0) {
        if (D.auto_ || (!moving && all_sorted())) {
            D.auto_ = true, ui_wake(u, 0.03);
            if (now_s() - D.step_t > 0.09) D.step_t = now_s(), D.auto_ = to_top();
        }
        if (finished() && !moving) {
            for (int i = 0; i < 12; i++)
                bits(rndf(60, w - 60), rndf(40, h - 200), 16, 220, 6, 1.4f, hsv(rndf(0, 1), 0.7f, 1));
            game_end(true, "All cards are home!", sfmt("%d moves in %d:%02d.", D.moves, (int)G.t / 60, (int)G.t % 60));
        }
    }
    side_fact(u, &s, "Moves", sfmt("%d", D.moves));
    side_fact(u, &s, "Time", sfmt("%d:%02d", (int)G.t / 60, (int)G.t % 60));
    if (D.game == SPIDER) side_fact(u, &s, "Suits done", sfmt("%d of 8", t->n[1] / 13));
    if (D.game == KLONDIKE) side_fact(u, &s, "In the pack", sfmt("%d", t->n[0] + t->n[1]));
    side_gap(&s, 10);
    if (side_button(u, &s, "undo|Undo (Z)", D.nwas ? 0 : B_OFF) || (D.nwas && game_undo(u)))
        D.t = D.was[--D.nwas], D.moves++, D.auto_ = false, D.from = -1, sfx(SFX_CARD);
    if (side_button(u, &s, "bulb|Hint (H)", 0) || (G.dt > 0 && ui_key(u, 0, 'H'))) find_hint();
    if (D.game != SPIDER && side_button(u, &s, "arrow-up|Up what fits", 0)) {
        int n = D.nwas;
        while (to_top()) {}
        if (D.nwas == n) tell("Nothing fits just now");
    }
    if (side_button(u, &s, "restart|Start again", D.nwas ? 0 : B_OFF))
        D.t = D.was[0], D.nwas = 0, D.moves = 0, G.t = 0, D.auto_ = false;
}

static void show(struct canvas *c, float x, float y, float k, int card_) {
    struct canvas o = *c;
    c->ox = (x + c->ox) / k, c->oy = (y + c->oy) / k, c->s *= k;
    playing_card(c, 0, 0, card_, false);
    c->ox = o.ox, c->oy = o.oy, c->s = o.s;
}

static void kl_tile(struct canvas *c, float t) {
    float k = smooth(fmodf(t, 3) - 1.02f);
    show(c, 10, 14, 0.5f, 20), show(c, 10, 26, 0.5f, 12 | UP), show(c, 10, 40, 0.5f, 24 | UP);
    show(c, 60, 14, 0.5f, 33), show(c, 60, 26, 0.5f, (26 + 11) | UP);
    show(c, 108 - 48 * k, 24 + 16 * k, 0.5f, (13 + 10) | UP), show(c, 108 - 48 * k, 38 + 16 * k, 0.5f, 9 | UP);
}

static void fr_tile(struct canvas *c, float t) {
    (void)t;
    for (int i = 0; i < 4; i++) round_line(c, R(8 + i * 37, 8, 33, 46), 3, 1, 0x60FFFFFF);
    show(c, 8, 8, 0.36f, (13 + 12) | UP), show(c, 82, 8, 0.36f, 0 | UP), show(c, 119, 8, 0.36f, (39 + 1) | UP);
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++)
            show(c, 8 + i * 37, 60 + k * 11, 0.36f, ((i + k) % 4 * 13 + (17 - i * 3 - k) % 13) | UP);
}

static void sp_tile(struct canvas *c, float t) {
    float k = smooth(fmodf(t, 3) - 1.02f);
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 3; j++) show(c, 7 + i * 38, 8 + j * 5, 0.38f, 1);
        for (int j = 0; j < 3; j++) show(c, 7 + i * 38, 23 + j * 12, 0.38f, (12 - i * 2 - j) | UP);
    }
    show(c, 7 + 114 * (1 - k), 59 + 0 * k, 0.38f, 9 | UP);
}

const struct game GS_CARDS[] = {
    { "klondike", "Klondike", "The solitaire that everybody knows", G_CARDS, 0xFF2A9A70, 0xFF0F5038,
        "One card|Three cards",
        "Click\tsends a card to the best place\nDrag\twhere you want it\nSpace\tthe next card\nZ\tundo\nH\ta hint",
        RES_WINS, NULL, kl_start, c_frame, kl_tile, true, save, load },
    { "freecell", "FreeCell", "All cards are seen, four places are free", G_CARDS, 0xFF2F7CA8, 0xFF143F5A, NULL,
        "Click\tsends a card to the best place\nDrag\twhere you want it\nZ\tundo\nH\ta hint", RES_WINS, NULL, fr_start,
        c_frame, fr_tile, true, save, load },
    { "spider", "Spider", "Two packs, eight suits from king to ace", G_CARDS, 0xFF7C4C8E, 0xFF3C2350,
        "One suit|Two suits|Four suits",
        "Click\tsends cards to the best place\nDrag\twhere you want them\nSpace\tten new cards\nZ\tundo\nH\ta hint",
        RES_WINS, NULL, sp_start, c_frame, sp_tile, true, save, load },
    { 0 }
};

#ifdef VX_HOST
int cards_check(void);
int cards_check(void) {  // plays by the hints; the cards must never get lost or doubled
    static void (*const START_[])(void) = { kl_start, fr_start, sp_start };
    static const char *const NAME[] = { "klondike", "freecell", "spider" };
    int bad = 0;
    for (int g = 0; g < 3; g++) {
        int won = 0, steps = 0, games_ = 60;
        for (int n = 0; n < games_; n++) {
            srand(n + 1);
            G.mode = 0;
            START_[g]();
            struct table first = D.t;
            for (int k = 0; k < 600 && !finished(); k++, steps++) {
                if (!find_hint()) break;
                if (D.hint_to < 0) stock();
                else if (!can_take(D.hint_p, D.hint_i) || !can_put(D.hint_p, D.hint_i, D.hint_to)) {
                    printf("%s: a wrong hint\n", NAME[g]), bad++;
                    break;
                } else put(D.hint_p, D.hint_i, D.hint_to);
                int have[52] = { 0 }, all = 0;
                for (int p = 0; p < D.np; p++)
                    for (int i = 0; i < D.t.n[p]; i++) have[D.t.c[p][i] & 63]++, all++;
                if (all != (g == SPIDER ? 104 : 52)) bad++;
                for (int i = 0; i < 52 && g != SPIDER; i++) bad += have[i] != 1;
            }
            won += finished();
            char b[2000];
            for (int p = 0; p < NP; p++) memset(D.t.c[p] + D.t.n[p], 0, sizeof(D.t.c[p]) - D.t.n[p]);
            struct table now = D.t;
            if (save(b, sizeof(b)) && (!load(b) || memcmp(&now, &D.t, sizeof(now))))
                printf("%s: the position was not kept\n", NAME[g]), bad++;
            if (D.nwas && memcmp(&D.was[0], &first, sizeof(first)))
                printf("%s: the way back is wrong\n", NAME[g]), bad++;
        }
        printf("%s: %d of %d games won by following the hints, %d moves\n", NAME[g], won, games_, steps);
    }
    return bad;
}
#endif
