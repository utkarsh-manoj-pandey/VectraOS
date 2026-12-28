// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Game Studio: chess, with an opponent of its own.
#include "gs.h"

enum { PAWN = 1, KNIGHT, BISHOP, ROOK, QUEEN, KING };
// 16 columns, of which 8 are used: a square is on the board when (s & 0x88) is 0; row 0 is that of the white king
struct pos {
    i8 b[128], side, ep;  // white pieces are positive; ep: the square behind a pawn that has made two steps, or -1
    u8 castle, half, king[2];
    u64 key;
};
// a move: from | to << 7 | promotion << 14
#define FROM(m)   ((m) & 127)
#define TO(m)     ((m) >> 7 & 127)
#define PROMO(m)  ((m) >> 14 & 7)
#define KSQ(p, s) (p)->king[(s) < 0]

static u64 ZK[13][128], ZS;
static const i8 STEP[][8] = { { -33, -31, -18, -14, 14, 18, 31, 33 }, { -17, -15, 15, 17 }, { -16, -1, 1, 16 },
    { -17, -16, -15, -1, 1, 15, 16, 17 } };

static u64 scramble(u64 x) {
    x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ x >> 27) * 0x94D049BB133111EBull;
    return x ^ x >> 31;
}

static void c_setup(struct pos *p, const char *fen) {
    if (!ZS) {
        for (int i = 0; i < 13 * 128; i++) ZK[i / 128][i % 128] = scramble(i * 0x9E3779B97F4A7C15ull + 7);
        ZS = scramble(99);
    }
    memset(p, 0, sizeof(*p));
    int r = 7, f = 0;
    for (; *fen && *fen != ' '; fen++) {
        if (*fen == '/') r--, f = 0;
        else if (isdigit(*fen)) f += *fen - '0';
        else {
            int t = strchr("pnbrqk", tolower(*fen)) - "pnbrqk" + 1, s = isupper(*fen) ? 1 : -1;
            p->b[r * 16 + f] = t * s;
            if (t == KING) KSQ(p, s) = r * 16 + f;
            f++;
        }
    }
    p->side = fen[1] == 'b' ? -1 : 1;
    p->ep = -1;
    for (fen += 3; *fen && *fen != ' '; fen++)
        p->castle |= *fen == 'K' ? 1 : *fen == 'Q' ? 2 : *fen == 'k' ? 4 : *fen == 'q' ? 8 : 0;
    if (*fen && fen[1] >= 'a' && fen[1] <= 'h') p->ep = (fen[2] - '1') * 16 + fen[1] - 'a';
    for (int i = 0; i < 128; i++)
        if (!(i & 0x88) && p->b[i]) p->key ^= ZK[p->b[i] + 6][i];
    p->key ^= (p->side < 0 ? ZS : 0) ^ ZK[6][p->castle] ^ (p->ep >= 0 ? ZK[6][(p->ep + 64) & 127] : 0);
}

static bool c_hit(const struct pos *p, int s, int by) {  // does this side reach the square?
    int f = s - 16 * by;
    if (!((f - 1) & 0x88) && p->b[f - 1] == PAWN * by) return true;
    if (!((f + 1) & 0x88) && p->b[f + 1] == PAWN * by) return true;
    for (int k = 0; k < 8; k++) {
        int t = s + STEP[0][k];
        if (!(t & 0x88) && p->b[t] == KNIGHT * by) return true;
        int d = STEP[3][k], line_ = k == 1 || k == 3 || k == 4 || k == 6 ? ROOK : BISHOP;
        t = s + d;
        if (!(t & 0x88) && p->b[t] == KING * by) return true;
        for (; !(t & 0x88); t += d) {
            int q = p->b[t] * by;
            if (!q) continue;
            if (q == line_ || q == QUEEN) return true;
            break;
        }
    }
    return false;
}

static int c_moves(const struct pos *p, int *m, bool takes) {  // may leave the own king in check
    int n = 0, s = p->side;
#define ADD(a, b, c) m[n++] = (a) | (b) << 7 | (c) << 14
    for (int a = 0; a < 120; a++) {
        if (a & 0x88) {
            a += 7;
            continue;
        }
        int t = p->b[a] * s;
        if (t <= 0) continue;
        if (t == PAWN) {
            int to = a + 16 * s, last = s > 0 ? 7 : 0;
            if (!p->b[to]) {
                if (to >> 4 == last)
                    ADD(a, to, QUEEN), takes ? 0 : (ADD(a, to, KNIGHT), ADD(a, to, ROOK), ADD(a, to, BISHOP));
                else if (!takes) {
                    ADD(a, to, 0);
                    if (a >> 4 == (s > 0 ? 1 : 6) && !p->b[to + 16 * s]) ADD(a, to + 16 * s, 0);
                }
            }
            for (int d = -1; d < 2; d += 2) {
                int q = to + d;
                if (q & 0x88 || !(p->b[q] * s < 0 || q == p->ep)) continue;
                if (q >> 4 == last) ADD(a, q, QUEEN), ADD(a, q, KNIGHT), ADD(a, q, ROOK), ADD(a, q, BISHOP);
                else ADD(a, q, 0);
            }
            continue;
        }
        const i8 *st = STEP[t == KNIGHT ? 0 : t == BISHOP ? 1 : t == ROOK ? 2 : 3];
        for (int k = 0; k < (t == BISHOP || t == ROOK ? 4 : 8); k++)
            for (int q = a + st[k]; !(q & 0x88); q += st[k]) {
                int x = p->b[q] * s;
                if (x > 0) break;
                if (x < 0 || !takes) ADD(a, q, 0);
                if (x || t == KNIGHT || t == KING) break;
            }
        if (t == KING && !takes) {
            int r = s > 0 ? 0 : 0x70, c = s > 0 ? p->castle : p->castle >> 2;
            if (a == r + 4 && c && !c_hit(p, a, -s)) {
                if (c & 1 && !p->b[r + 5] && !p->b[r + 6] && !c_hit(p, r + 5, -s)) ADD(a, r + 6, 0);
                if (c & 2 && !p->b[r + 3] && !p->b[r + 2] && !p->b[r + 1] && !c_hit(p, r + 3, -s)) ADD(a, r + 2, 0);
            }
        }
    }
#undef ADD
    return n;
}

static void c_put(struct pos *p, int s, int v) {
    if (p->b[s]) p->key ^= ZK[p->b[s] + 6][s];
    p->b[s] = v;
    if (v) p->key ^= ZK[v + 6][s];
}

static bool c_do(struct pos *p, int m) {  // false: the own king would be taken
    int a = FROM(m), b = TO(m), s = p->side, v = p->b[a], t = v * s;
    p->key ^= ZK[6][p->castle] ^ (p->ep >= 0 ? ZK[6][(p->ep + 64) & 127] : 0) ^ ZS;
    p->half = t == PAWN || p->b[b] ? 0 : p->half + 1;
    if (t == PAWN && b == p->ep) c_put(p, b - 16 * s, 0);
    p->ep = t == PAWN && abs(b - a) == 32 ? (a + b) / 2 : -1;
    c_put(p, a, 0);
    c_put(p, b, PROMO(m) ? PROMO(m) * s : v);
    if (t == KING) {
        KSQ(p, s) = b;
        if (b - a == 2) c_put(p, b + 1, 0), c_put(p, b - 1, ROOK * s);
        if (a - b == 2) c_put(p, b - 2, 0), c_put(p, b + 1, ROOK * s);
    }
#define GONE(q) (a == (q) || b == (q))
    if (GONE(4) || GONE(7)) p->castle &= ~1;
    if (GONE(4) || GONE(0)) p->castle &= ~2;
    if (GONE(0x74) || GONE(0x77)) p->castle &= ~4;
    if (GONE(0x74) || GONE(0x70)) p->castle &= ~8;
#undef GONE
    p->side = -s;
    p->key ^= ZK[6][p->castle] ^ (p->ep >= 0 ? ZK[6][(p->ep + 64) & 127] : 0);
    return !c_hit(p, KSQ(p, s), -s);
}

static bool c_check(const struct pos *p) { return c_hit(p, KSQ(p, p->side), -p->side); }

static int c_legal(const struct pos *p, int *m) {
    int n = c_moves(p, m, false), k = 0;
    for (int i = 0; i < n; i++) {
        struct pos q = *p;
        if (c_do(&q, m[i])) m[k++] = m[i];
    }
    return k;
}

// ---- the opponent ---------------------------------------------------------------------------------
static int c_value(const struct pos *p) {  // hundredths of a pawn, for the side that moves
    static const int MG[] = { 0, 85, 330, 350, 480, 1010, 0 }, EG[] = { 0, 105, 285, 305, 525, 950, 0 },
                     PH[] = { 0, 0, 1, 1, 2, 4, 0 };
    static const u8 UP[] = { 0, 0, 4, 10, 22, 45, 90, 0 };  // a free pawn on its way
    int mg = 0, eg = 0, phase = 0, bishops[2] = { 0 };
    u8 low[2][10], n[2][10] = { { 0 } };  // the pawn of a file that is farthest back
    memset(low, 9, sizeof(low));
    for (int i = 0; i < 128; i++) {
        if (i & 0x88) {
            i += 7;
            continue;
        }
        int v = p->b[i];
        if (v == PAWN) n[0][(i & 7) + 1]++, low[0][(i & 7) + 1] = MIN(low[0][(i & 7) + 1], i >> 4);
        if (v == -PAWN) n[1][(i & 7) + 1]++, low[1][(i & 7) + 1] = MIN(low[1][(i & 7) + 1], 7 - (i >> 4));
    }
    for (int i = 0; i < 128; i++) {
        if (i & 0x88) {
            i += 7;
            continue;
        }
        int v = p->b[i];
        if (!v) continue;
        int s = v > 0 ? 1 : -1, t = v * s, w = s < 0, f = i & 7, r = w ? 7 - (i >> 4) : i >> 4;
        int cf = f < 4 ? 3 - f : f - 4, cr = r < 4 ? 3 - r : r - 4;  // 0 in the middle, 3 at the edge
        int a = MG[t], e = EG[t];
        phase += PH[t];
        if (t == PAWN) {
            a += (3 - cf) * (r > 1 ? r * 3 - 2 : 0) - (cf == 0 && r == 1 ? 16 : 0), e += r * 4;
            if (n[w][f + 1] > 1) a -= 8, e -= 14;
            if (!n[w][f] && !n[w][f + 2]) a -= 11, e -= 11;
            int o = !w;
            bool free_ = true;  // nothing of the other side ahead on three files
            for (int g = f; g <= f + 2; g++)
                if (n[o][g] && 7 - low[o][g] > r) free_ = false;
            if (free_) a += UP[r] / 2, e += UP[r] + 8;
        } else if (t == KNIGHT) a += 14 - 9 * (cf + cr) - (r == 0 ? 6 : 0), e += 10 - 8 * (cf + cr);
        else if (t == BISHOP) {
            bishops[w]++;
            a += 8 - 4 * (cf + cr) - (r == 0 ? 8 : 0), e += 6 - 3 * (cf + cr);
        } else if (t == ROOK) {
            if (!n[w][f + 1]) a += n[!w][f + 1] ? 12 : 24, e += 10;
            if (r == 6) a += 16, e += 22;
            a += cf < 2 ? 5 : 0;
        } else if (t == QUEEN) a += r == 0 ? 0 : -4 - (r > 1 ? 4 : 0), e += 12 - 6 * (cf + cr);
        else {
            a += r == 0 ? (cf >= 2 ? 24 : cf == 1 && f < 4 ? 14 : -6) : -18 * r;
            for (int g = f; g <= f + 2; g++) a += n[w][g] && low[w][g] < 3 ? 9 : -10;
            e += 34 - 13 * (cf + cr);
        }
        if (t >= BISHOP && t <= QUEEN) {  // how far it can move
            const i8 *st = STEP[t == BISHOP ? 1 : t == ROOK ? 2 : 3];
            int m = 0;
            for (int k = 0; k < (t == QUEEN ? 8 : 4); k++)
                for (int q = i + st[k]; !(q & 0x88); q += st[k]) {
                    m++;
                    if (p->b[q]) break;
                }
            a += (t == QUEEN ? 1 : t == ROOK ? 2 : 4) * m, e += (t == QUEEN ? 2 : 4) * m;
        }
        mg += a * s, eg += e * s;
    }
    if (bishops[0] > 1) mg += 25, eg += 40;
    if (bishops[1] > 1) mg -= 25, eg -= 40;
    phase = MIN(phase, 24);
    return (mg * phase + eg * (24 - phase)) / 24 * p->side + 10;
}

enum { NTT = 1 << 15, MATE = 30000 };
struct tt {
    u64 key;
    i16 v;
    i8 depth;
    u8 kind;  // 1 exact, 2 at least, 3 at most
    int m;
};
static struct brain {
    struct pos p;
    struct tt *tt;
    u64 path[1200];
    int npath, killer[64][2], hist[13][128];
    long nodes;
    double end;
    volatile bool stop;
    int level, best, score, rnd;
    bool hint;
} A;
static struct task job;

static bool c_late(void) {
    if (!(++A.nodes & 1023) && now_s() > A.end) A.stop = true;
    return A.stop;
}

static int c_pick(int *m, int *v, int i, int n) {  // the most promising one of the rest
    int b = i;
    for (int k = i + 1; k < n; k++)
        if (v[k] > v[b]) b = k;
    int x = m[b], y = v[b];
    m[b] = m[i], v[b] = v[i], v[i] = y;
    return m[i] = x;
}

static int c_quiet(const struct pos *p, int al, int be, int ply) {  // only takes, until nothing hangs
    if (c_late()) return 0;
    int v = c_value(p);
    if (v >= be || ply > 60) return v;
    al = MAX(al, v);
    static const int W[] = { 0, 100, 320, 340, 500, 950, 9999 };
    int m[256], s[256], n = c_moves(p, m, true);
    for (int i = 0; i < n; i++) s[i] = W[abs(p->b[TO(m[i])])] * 16 - W[abs(p->b[FROM(m[i])])] + PROMO(m[i]) * 2000;
    for (int i = 0; i < n; i++) {
        int k = c_pick(m, s, i, n);
        if (v + W[abs(p->b[TO(k)])] + 220 < al && !PROMO(k)) continue;
        struct pos q = *p;
        if (!c_do(&q, k)) continue;
        int x = -c_quiet(&q, -be, -al, ply + 1);
        if (A.stop) return 0;
        if (x >= be) return x;
        al = MAX(al, x);
    }
    return al;
}

static int c_search(const struct pos *p, int depth, int al, int be, int ply, bool null_) {
    if (c_late()) return 0;
    A.path[A.npath + ply] = p->key;
    if (ply) {
        if (p->half > 99) return 0;
        for (int i = A.npath + ply - 2, k = 0; i >= 0 && k <= p->half; i -= 2, k += 2)
            if (A.path[i] == p->key) return 0;
    }
    bool check = c_check(p);
    if (check) depth++;
    if (depth <= 0) return c_quiet(p, al, be, ply);
    if (ply > 60) return c_value(p);
    struct tt *t = &A.tt[p->key & (NTT - 1)];
    int first = 0, was = al;
    if (t->key == p->key) {
        first = t->m;
        int v = t->v > MATE - 200 ? t->v - ply : t->v < -MATE + 200 ? t->v + ply : t->v;
        if (ply && t->depth >= depth && (t->kind == 1 || (t->kind == 2 && v >= be) || (t->kind == 3 && v <= al)))
            return v;
    }
    bool pieces = false;
    for (int i = 0; i < 120 && !pieces; i++)
        pieces = !(i & 0x88) && p->b[i] * p->side > PAWN && p->b[i] * p->side < KING;
    if (null_ && ply && !check && depth > 2 && pieces && be < MATE - 200 && c_value(p) >= be) {  // even without a move?
        struct pos q = *p;
        q.key ^= ZS ^ (q.ep >= 0 ? ZK[6][(q.ep + 64) & 127] : 0);
        q.side = -q.side, q.ep = -1;
        int v = -c_search(&q, depth - 3, -be, -be + 1, ply + 1, false);
        if (A.stop) return 0;
        if (v >= be) return be;
    }
    static const int W[] = { 0, 1, 3, 3, 5, 9, 20 };
    int m[256], s[256], n = c_moves(p, m, false), best = -MATE * 2, bm = 0, seen = 0;
    for (int i = 0; i < n; i++) {
        int k = m[i], x = p->b[TO(k)];
        s[i] = k == first            ? 1 << 30
            : x || PROMO(k) == QUEEN ? (1 << 28) + (W[abs(x)] + PROMO(k)) * 64 - W[abs(p->b[FROM(k)])]
            : k == A.killer[ply][0]  ? 1 << 27
            : k == A.killer[ply][1]  ? (1 << 27) - 1
                                     : A.hist[p->b[FROM(k)] + 6][TO(k)];
    }
    for (int i = 0; i < n; i++) {
        int k = c_pick(m, s, i, n), v;
        struct pos q = *p;
        bool calm = !p->b[TO(k)] && !PROMO(k);
        if (!c_do(&q, k)) continue;
        seen++;
        if (!ply && A.rnd) {  // a little luck decides between moves of nearly the same worth
            int far = A.level ? 13 : 111;
            v = -c_search(&q, depth - 1, -be, -MAX(best - far, -MATE * 2), 1, true);
            v += (int)(scramble(k * 977 + A.rnd) % far) - far / 2;
        } else if (seen == 1) v = -c_search(&q, depth - 1, -be, -al, ply + 1, true);
        else {
            int less = calm && !check && seen > 4 && depth > 2 ? 1 + (seen > 14 && depth > 4) : 0;
            v = -c_search(&q, depth - 1 - less, -al - 1, -al, ply + 1, true);
            if (v > al && less) v = -c_search(&q, depth - 1, -al - 1, -al, ply + 1, true);
            if (v > al && v < be) v = -c_search(&q, depth - 1, -be, -al, ply + 1, true);
        }
        if (A.stop) return 0;
        if (v > best) best = v, bm = k;
        if (v > al) al = v;
        if (al >= be) {
            if (calm) {
                if (A.killer[ply][0] != k) A.killer[ply][1] = A.killer[ply][0], A.killer[ply][0] = k;
                int *h = &A.hist[p->b[FROM(k)] + 6][TO(k)];
                *h = MIN(*h + depth * depth, 1 << 20);
            }
            break;
        }
    }
    if (!seen) return check ? -MATE + ply : 0;
    if (!ply) A.best = bm, A.score = best;
    *t = (struct tt){ p->key,
        best > MATE - 200        ? best + ply
            : best < -MATE + 200 ? best - ply
                                 : best,
        MIN(depth, 100),
        best >= be       ? 2
            : best > was ? 1
                         : 3,
        bm };
    return best;
}

static void c_think(struct task *t) {
    (void)t;
    static const int DEPTH[] = { 2, 4, 40 };
    static const float SECS[] = { 0.5f, 1, 2.2f };
    A.stop = false, A.nodes = 0, A.end = now_s() + (A.hint ? 1 : SECS[A.level]);
    memset(A.killer, 0, sizeof(A.killer)), memset(A.hist, 0, sizeof(A.hist));
    memset(A.tt, 0, NTT * sizeof(*A.tt));
    int m[256];
    if (!c_legal(&A.p, m)) return;
    A.best = m[0];
    for (int d = 1; d <= (A.hint ? 40 : DEPTH[A.level]) && !A.stop; d++) {
        int keep = A.best;
        c_search(&A.p, d, -MATE * 2, MATE * 2, 0, false);
        if (A.stop && !A.best) A.best = keep;
        if (abs(A.score) > MATE - 100 && !A.stop) break;
    }
}

// ---- the game ---------------------------------------------------------------------------------------
static struct {
    struct pos p;
    int m[1000], n;
    char san[1000][9];
    u64 keys[1001];
    int legal[256], nl;
    int sel, promo, drag, hint, hint2, me;  // sel, promo: squares, -1 none
    double t;                               // when the last move was made
    bool flip, thinks;
    struct scroll sc;
    int shown;
} C = { .me = 1 };
#define START "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -"

static void c_name(const struct pos *p, int m, char *o) {  // "Nbd7+"; p before the move
    int a = FROM(m), b = TO(m), t = abs(p->b[a]), n = 0, l[256];
    bool take = p->b[b] || (t == PAWN && (a & 7) != (b & 7));
    if (t == KING && abs(a - b) == 2) n = sprintf(o, b > a ? "O-O" : "O-O-O");
    else {
        if (t != PAWN) o[n++] = "  NBRQK"[t];
        else if (take) o[n++] = 'a' + (a & 7);
        bool other = false, file = false, row = false;
        for (int k = c_legal(p, l); t != PAWN && k--;)
            if (TO(l[k]) == b && FROM(l[k]) != a && p->b[FROM(l[k])] == p->b[a])
                other = true, file |= (FROM(l[k]) & 7) == (a & 7), row |= FROM(l[k]) >> 4 == a >> 4;
        if (other && (!file || row)) o[n++] = 'a' + (a & 7);
        if (other && file) o[n++] = '1' + (a >> 4);
        if (take) o[n++] = 'x';
        o[n++] = 'a' + (b & 7), o[n++] = '1' + (b >> 4);
        if (PROMO(m)) o[n++] = '=', o[n++] = "  NBRQ"[PROMO(m)];
    }
    struct pos q = *p;
    c_do(&q, m);
    if (c_check(&q)) o[n++] = c_legal(&q, l) ? '+' : '#';
    o[n] = 0;
}

static void c_after(void) {  // is it over?
    C.nl = c_legal(&C.p, C.legal);
    C.sel = C.promo = C.drag = -1, C.hint = 0;
    if (!C.nl) {
        bool mate = c_check(&C.p), mine = G.mode == 3 ? C.p.side < 0 : C.p.side != C.me;
        game_end(mate && (mine || G.mode == 3), mate ? "Checkmate" : "Stalemate",
            !mate             ? "Nobody wins: there is no move left."
                : G.mode == 3 ? (C.p.side < 0 ? "White wins." : "Black wins.")
                : mine        ? sfmt("You win after %d moves.", (C.n + 1) / 2)
                              : "This time the computer wins.");
        return;
    }
    int same = 0, minor = 0, other = 0;
    for (int i = 0; i <= C.n; i++) same += C.keys[i] == C.p.key;
    for (int i = 0; i < 120; i++) {
        int t = i & 0x88 ? 0 : abs(C.p.b[i]);
        minor += t == KNIGHT || t == BISHOP, other += t == PAWN || t == ROOK || t == QUEEN;
    }
    const char *why = same > 2 ? "The same position for the third time."
        : C.p.half > 99        ? "Fifty moves without taking a piece or moving a pawn."
        : !other && minor < 2  ? "Nobody has enough pieces left to win."
                               : NULL;
    if (why) game_end(false, "A draw", why);
}

static void c_move(int m) {
    if (C.n == LEN(C.m)) return;
    bool take = C.p.b[TO(m)] != 0;
    c_name(&C.p, m, C.san[C.n]);
    C.m[C.n++] = m;
    c_do(&C.p, m);
    C.keys[C.n] = C.p.key;
    C.t = now_s();
    sfx_pitch(take ? SFX_HIT : SFX_DROP, take ? 0.9f : 1.2f);
    if (C.san[C.n - 1][strlen(C.san[C.n - 1]) - 1] == '+') sfx(SFX_TICK);
    c_after();
}

static void c_replay(int n) {
    int m[1000];
    memcpy(m, C.m, n * sizeof(int));
    c_setup(&C.p, START);
    C.n = 0, C.keys[0] = C.p.key;
    for (int i = 0; i < n; i++) {
        int l[256], k = c_legal(&C.p, l);
        while (k > 0 && l[k - 1] != m[i]) k--;
        if (!k) break;
        c_name(&C.p, m[i], C.san[C.n]);
        C.m[C.n++] = m[i];
        c_do(&C.p, m[i]);
        C.keys[C.n] = C.p.key;
    }
    C.t = 0;
    c_after();
}

static void c_wait(void) {  // until the thoughts of the opponent have ended
    A.stop = true;
    if (C.thinks) pthread_join(job.t, NULL), job.state = 0, C.thinks = false;
}

static void c_thought(struct task *t) {
    t->state = 0;
    C.thinks = false;
    free(A.tt), A.tt = NULL;
    if (A.p.key != C.p.key || G.over) return;
    if (A.hint) C.hint = A.best;
    else c_move(A.best);
}

static void c_ask(bool hint) {
    if (C.thinks) return;
    A.p = C.p, A.hint = hint, A.level = CLAMP(G.mode, 0, 2), A.best = 0;
    A.rnd = hint ? 0 : C.n < 12 || !A.level ? rnd(1 << 20) + 1 : 0;
    A.tt = calloc(NTT, sizeof(*A.tt));
    A.npath = C.n;
    memcpy(A.path, C.keys, (C.n + 1) * sizeof(u64));
    C.thinks = true;
    task_start(&job, c_think, c_thought, NULL);
}

static void c_start(void) {
    A.stop = true;
    c_setup(&C.p, START);
    C.n = 0, C.keys[0] = C.p.key, C.t = 0;
    C.flip = G.mode != 3 && C.me < 0;
    c_after();
}

static int c_save(char *b, int n) {
    int o = snprintf(b, n, "%d", C.me);
    for (int i = 0; i < C.n && o < n - 8; i++) o += snprintf(b + o, n - o, " %x", C.m[i]);
    return C.n ? o : 0;
}

static bool c_load(char *b) {
    C.me = strtol(b, &b, 10) < 0 ? -1 : 1;
    int n = 0;
    while (*b == ' ' && n < LEN(C.m)) C.m[n++] = strtol(b, &b, 16);
    C.flip = G.mode != 3 && C.me < 0;
    c_replay(n);
    return true;
}

static void piece(struct canvas *c, int v, float x, float y, float s, float a) {
    static const char *const P_[] = {
        "",
        "M22.500 8.500a5 5 0 0 0-3.400 8.700c-2.500 1.400-4.100 3.700-4.100 6.400 0 2 .8 3.800 2.200 5.200-4.200 1.600-7.700 4.700-7.700 9.200h26c0-4.500-3.500-7.600-7.700-9.200 1.400-1.400 2.200-3.200 2.200-5.200 0-2.700-1.600-5-4.100-6.400A5 5 0 0 0 22.500 8.500z",
        "M12.500 38c0-7 8.500-9.500 9-16.500-2.200 1.600-4.600 1.500-6 3.200-1.200 1.500-2.600 2.800-4.300 2.200-2.200-.8-3.200-3-2.500-4.700 1.300-3.200 3.800-5.300 4.600-8.700.4-1.700 1.300-3.200 2.700-4.200L15.500 5l4.500 3c8.500.2 14.500 6.500 15 16 .3 5-.3 10-.8 14z",
        "M22.500 5.500a2.500 2.500 0 0 1 1.700 4.300c4.300 3 7.300 7.700 7.300 12.200 0 3-1.500 5.500-4 7l1.500 4.500h6c1 0 1.500 1 1.500 4.500h-28c0-3.500.5-4.500 1.500-4.500h6l1.500-4.500c-2.500-1.500-4-4-4-7 0-4.500 3-9.200 7.300-12.200A2.500 2.500 0 0 1 22.500 5.500z",
        "M10.500 38h24v-4l-3.500-3V18l3-3V8.500h-4.500v3.500h-4V8.500h-6v3.500h-4V8.500H11v6.500l3 3v13l-3.500 3z",
        "M8 14l5 17-1 7h21l-1-7 5-17-6.500 8.500L30 10.500l-4.800 10.500L22.500 9l-2.700 12L15 10.500l-.5 12z",
        "M22.500 14c3-3.500 12.500-3.500 13 3.500.4 5-4 8.500-5 13.500l1 7h-18l1-7c-1-5-5.400-8.500-5-13.500.5-7 10-7 13-3.500z"
    };
    int t = abs(v);
    bool w = v > 0;
    float k = s / 45;
    color top = w ? 0xFFFFFFFF : 0xFF666C82, low = w ? 0xFFD8CFBF : 0xFF282B38, edge = w ? 0xFF5A4C3E : 0xFF12131A,
          in = w ? 0xFF8A7860 : 0xFF9AA2BE;
    p_begin(c), p_svg(P_[t], x, y + 1.6f * k, k), p_fill(alpha(0xFF000000, 0.3f * a));
    p_begin(c), p_svg(P_[t], x, y, k), p_fill_grad(alpha(top, a), alpha(low, a), 0, y + 8 * k, 0, y + 38 * k);
    p_begin(c), p_svg(P_[t], x, y, k), p_stroke(1.5f * k, alpha(edge, a));
#define P2(px, py) x + (px) * k, y + (py) * k
    if (t == KNIGHT)
        disc(c, P2(16.8f, 14.6f), 1.5f * k, alpha(edge, a)),
            arc(c, P2(20.5f, 24), 10.5f * k, -1.2f, 0.5f, 1.6f * k, alpha(in, 0.7f * a));
    if (t == BISHOP) line(c, P2(24.6f, 13), P2(20.8f, 19.4f), 1.8f * k, alpha(edge, a));
    if (t == BISHOP || t == ROOK)
        line(c, P2(t == ROOK ? 14.5f : 16.5f, t == ROOK ? 31 : 33), P2(t == ROOK ? 30.5f : 28.5f, t == ROOK ? 31 : 33),
            1.3f * k, alpha(in, a));
    if (t == ROOK) line(c, P2(14.5f, 18), P2(30.5f, 18), 1.3f * k, alpha(in, a));
    if (t == QUEEN) {
        static const float X
        [] = { 8, 15, 22.5f, 30, 37 }, Y[] = { 12.5f, 9, 7.5f, 9, 12.5f };
        for (int i = 0; i < 5; i++)
            disc(c, P2(X[i], Y[i]), 2.6f * k, alpha(edge, a)), disc(c, P2(X[i], Y[i]), 1.7f * k, alpha(top, a));
        line(c, P2(13, 31), P2(32, 31), 1.4f * k, alpha(in, a));
    }
    if (t == KING) {
        for (int i = 0; i < 2; i++) {
            float q = (i ? 1.5f : 3.4f) * k;
            line(c, P2(22.5f, 4.2f), P2(22.5f, 12.5f), q, alpha(i ? top : edge, a)),
                line(c, P2(19, 7.4f), P2(26, 7.4f), q, alpha(i ? top : edge, a));
        }
        line(c, P2(14.8f, 31), P2(30.2f, 31), 1.4f * k, alpha(in, a)),
            line(c, P2(22.5f, 15), P2(22.5f, 26), 1.3f * k, alpha(in, 0.8f * a));
    }
#undef P2
}

static void c_board(struct canvas *c, struct rect b, bool names, bool flip) {
    float q = b.w / 8;
    for (int i = 0; i < 64; i++) {
        bool dark = (i % 8 + i / 8) & 1;
        fill(c, R(b.x + i % 8 * q, b.y + i / 8 * q, q, q), dark ? 0xFFA97C56 : 0xFFEEDFC8);
        if (!names) continue;
        color col = dark ? 0xCCEEDFC8 : 0xCCA97C56;
        if (i / 8 == 7)
            text_in(c, R(b.x + i % 8 * q, b.y + 8 * q - 16, q - 4, 14), A_RIGHT, F_BOLD, 11,
                sfmt("%c", 'a' + (flip ? 7 - i % 8 : i % 8)), col);
        if (i % 8 == 0)
            text_in(c, R(b.x + 4, b.y + i / 8 * q + 2, q, 14), 0, F_BOLD, 11, sfmt("%d", flip ? i / 8 + 1 : 8 - i / 8),
                col);
    }
}

static void c_frame(struct ui *u, struct rect r) {
    struct side s = game_side(u, &r, 236);
    round_grad(u->c, r, 0, 0xFF3A3F55, 0xFF1D2030);
    struct view v = view_begin(u, inset(r, 12), 520, 520);
    struct canvas *c = u->c;
    round_fill(c, R(0, 4, 520, 516), 14, 0x66000000), round_grad(c, R(0, 0, 520, 516), 14, 0xFF7A5236, 0xFF553622);
    struct rect b = R(20, 18, 480, 480);
    c_board(c, b, true, C.flip);
#define SX(q) (b.x + (C.flip ? 7 - ((q) & 7) : (q) & 7) * 60)
#define SY(q) (b.y + (C.flip ? (q) >> 4 : 7 - ((q) >> 4)) * 60)
    bool in = VX >= b.x && VY >= b.y && VX < b.x + 480 && VY < b.y + 480;
    int fx = (VX - b.x) / 60, fy = (VY - b.y) / 60,
        over = in ? (C.flip ? fy : 7 - fy) * 16 + (C.flip ? 7 - fx : fx) : -1;
    bool turn_ = G.mode == 3 || C.p.side == C.me;
    int last = C.n ? C.m[C.n - 1] : 0;
    if (last)
        fill(c, R(SX(FROM(last)), SY(FROM(last)), 60, 60), 0x66F4D03F),
            fill(c, R(SX(TO(last)), SY(TO(last)), 60, 60), 0x80F4D03F);
    if (c_check(&C.p)) {
        int k = KSQ(&C.p, C.p.side);
        haze(c, SX(k) + 30, SY(k) + 30, 34, 34, 0xFFFF2A2A);
    }
    if (C.sel >= 0) fill(c, R(SX(C.sel), SY(C.sel), 60, 60), 0x804FA3FF);
    int go = 0;
    if (G.dt > 0 && turn_ && !G.over && C.promo < 0) {
        bool mine = over >= 0 && C.p.b[over] * C.p.side > 0;
        if (VCLICK || (u->released && C.drag >= 0 && over != C.drag)) {
            int found = 0;
            for (int i = 0; i < C.nl; i++)
                if (C.sel >= 0 && FROM(C.legal[i]) == C.sel && TO(C.legal[i]) == over) found = C.legal[i];
            if (found) {
                if (PROMO(found)) C.promo = over;
                else go = found, C.t = C.drag >= 0 ? -1 : 0;
            } else if (u->pressed) C.sel = mine && over != C.sel ? over : -1, C.drag = C.sel;
        }
        if (!u->down) C.drag = -1;
        if (mine) u->cursor = CUR_HAND;
    }
    for (int i = 0; i < C.nl && C.sel >= 0 && turn_; i++) {
        int m = C.legal[i], t = TO(m);
        if (FROM(m) != C.sel || (PROMO(m) && PROMO(m) != QUEEN)) continue;
        if (C.p.b[t]) ring(c, SX(t) + 30, SY(t) + 30, 25, 5, 0x9030A060);
        else disc(c, SX(t) + 30, SY(t) + 30, over == t ? 12 : 8.5f, 0x9030A060);
    }
    float k = P.anim && !headless && C.t > 0 ? smooth((now_s() - C.t) / 0.22) : 1;
    if (k < 1) ui_wake(u, 0.012);
    for (int i = 0; i < 120; i++) {
        if (i & 0x88 || !C.p.b[i] || i == C.drag) continue;
        float x = SX(i), y = SY(i);
        if (last && k < 1) {  // it is still on its way
            int f = i == TO(last) ? FROM(last) : -1;
            if (abs(C.p.b[i]) == ROOK && abs(C.p.b[TO(last)]) == KING && abs(FROM(last) - TO(last)) == 2 &&
                i == (FROM(last) + TO(last)) / 2)
                f = TO(last) > FROM(last) ? TO(last) + 1 : TO(last) - 2;
            if (f >= 0) x = lerpf(SX(f), x, k), y = lerpf(SY(f), y, k);
        }
        piece(c, C.p.b[i], x + 2, y + 2, 56, 1);
    }
    if (C.hint) {
        float x0 = SX(FROM(C.hint)) + 30, y0 = SY(FROM(C.hint)) + 30, x1 = SX(TO(C.hint)) + 30,
              y1 = SY(TO(C.hint)) + 30, l = hypotf(x1 - x0, y1 - y0), dx = (x1 - x0) / l, dy = (y1 - y0) / l;
        line(c, x0, y0, x1 - dx * 16, y1 - dy * 16, 9, 0xB02FA36B);
        p_begin(c), p_move(x1, y1), p_line(x1 - dx * 24 - dy * 14, y1 - dy * 24 + dx * 14),
            p_line(x1 - dx * 24 + dy * 14, y1 - dy * 24 - dx * 14), p_close(), p_fill(0xB02FA36B);
    }
    if (C.drag >= 0) piece(c, C.p.b[C.drag], VX - 32, VY - 34, 64, 1);
    if (C.promo >= 0) {  // what shall the pawn become?
        fill(c, b, 0x77000000);
        round_fill(c, R(120, 208, 280, 90), 16, 0xFFF4EDE0);
        for (int i = 0; i < 4; i++) {
            struct rect q = R(130 + i * 66, 220, 62, 66);
            static const u8 K[] = { QUEEN, ROOK, BISHOP, KNIGHT };
            if (inside(q, VX, VY)) round_fill(c, q, 10, 0x403F7FE0);
            piece(c, K[i] * C.p.side, q.x + 2, q.y + 4, 58, 1);
            if (VCLICK && inside(q, VX, VY)) go = C.sel | C.promo << 7 | K[i] << 14;
        }
        if (ui_key(u, 0, KEY_ESC)) C.promo = -1;
    }
#undef SX
#undef SY
    view_end(u, &v);
    if (go) {
        bool drag = C.t < 0;
        c_move(go);
        if (drag) C.t = 0;
    }
    if (!G.over && G.mode != 3 && C.p.side != C.me && !C.thinks && k >= 1) c_ask(false);
    // beside the board
    const char *who = G.over  ? ""
        : C.thinks && !A.hint ? "The computer thinks …"
        : G.mode == 3         ? (C.p.side > 0 ? "White to move" : "Black to move")
                              : "Your move";
    if (!s.row) {
        text_in(u->c, cut_top(&s.r, 26), 0, F_BOLD, T.fs + 1, who, T.text);
        struct rect q = cut_top(&s.r, 44);
        int have[2][7] = { { 0 } };
        static const int ALL[] = { 0, 8, 2, 2, 2, 1, 1 };
        for (int i = 0; i < 120; i++)
            if (!(i & 0x88) && C.p.b[i]) have[C.p.b[i] < 0][abs(C.p.b[i])]++;
        for (int w = 0; w < 2; w++) {
            float x = q.x - 3;
            for (int t = 5; t > 0; t--)
                for (int i = have[w][t]; i < ALL[t]; i++)
                    piece(u->c, w ? -t : t, x, q.y + w * 21, 21, 1), x += t == PAWN ? 9 : 13;
        }
    }
    if (side_button(u, &s, "undo|Take back (Z)", C.n && (G.mode == 3 || C.n > 1 || C.me > 0) ? 0 : B_OFF) ||
        (C.n && game_undo(u))) {
        c_wait();
        free(A.tt), A.tt = NULL;
        c_replay(MAX(0, C.n - (G.mode == 3 || (C.p.side != C.me) ? 1 : 2)));
    }
    if (side_button(u, &s, "bulb|Hint", turn_ && !C.thinks && !G.over ? 0 : B_OFF)) c_ask(true);
    if (side_button(u, &s, "repeat|Turn the board", 0)) C.flip = !C.flip;
    if (G.mode != 3 && side_button(u, &s, C.me > 0 ? "swap|Play black" : "swap|Play white", 0)) {
        c_wait();
        free(A.tt), A.tt = NULL;
        C.me = -C.me, G.over = false, G.t = 0;
        c_start();
    }
    if (s.row || s.r.h < 80) return;
    if (side_button(u, &s, "copy|Copy the moves", C.n ? 0 : B_OFF)) {
        char o[12000];
        int n = 0;
        for (int i = 0; i < C.n && n < (int)sizeof(o) - 30; i++)
            n +=
                i % 2 ? sprintf(o + n, " %s", C.san[i]) : sprintf(o + n, "%s%d. %s", i ? " " : "", i / 2 + 1, C.san[i]);
        clipboard_set(o, n);
    }
    struct rect l = s.r;
    round_fill(u->c, l, T.rad_s, T.field);
    l = inset(l, 6);
    int rows = (C.n + 1) / 2;
    if (C.shown != C.n) C.shown = C.n, C.sc.to = 1e6f;
    struct rect in_ = scroll_begin(u, l, &C.sc);
    for (int i = 0; i < rows; i++) {
        struct rect q = R(in_.x, in_.y + i * 22, in_.w, 22);
        if (q.y > l.y + l.h || q.y + 22 < l.y) continue;
        text_in(u->c, cut_left(&q, 30), A_RIGHT, F_REG, T.fs - 1, sfmt("%d.", i + 1), T.faint);
        cut_left(&q, 10);
        for (int k_ = 0; k_ < 2 && i * 2 + k_ < C.n; k_++) {
            struct rect z = cut_left(&q, 68);
            if (i * 2 + k_ == C.n - 1) round_fill(u->c, inset2(R(z.x - 6, z.y, z.w - 4, z.h), 0, 1), 5, T.sel);
            text_in(u->c, z, 0, F_MED, T.fs, C.san[i * 2 + k_], T.text);
        }
    }
    scroll_end(u, l, &C.sc, rows * 22);
}

static void c_tile(struct canvas *c, float t) {
    c_board(c, R(30, -14, 128, 128), false, false);
    fill(c, R(0, 0, 30, 100), 0xFF6B472E), fill(c, R(158, 0, 2, 100), 0xFF6B472E);
    static const i8 S[] = { 0, 0, -4, 0, -6, 0, 0, 0, 0, -1, 0, 0, -5, -1, 0, 0, 0, 0, -2, 0, 0, 0, 0, 0, 0, 0, 3, 0, 1,
        0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 1, 6, 0 };
    float k = smooth(fmodf(t, 3) - 1.05f);
    for (int i = 0; i < 48; i++)
        if (S[i])
            piece(c, S[i], 30 + (i % 8 + (S[i] == 3 ? 3 * k : 0)) * 16 - 1,
                2 + (i / 8 - (S[i] == 3 ? 3 * k : 0)) * 16 - 1, 18,
                S[i] == -1 && i == 13 ? 1 - clampf(k * 5 - 4, 0, 1) : 1);
}

#ifdef VX_HOST
static long perft(const struct pos *p, int d) {
    int m[256], n = c_moves(p, m, false);
    long s = 0;
    for (int i = 0; i < n; i++) {
        struct pos q = *p;
        if (c_do(&q, m[i])) s += d > 1 ? perft(&q, d - 1) : 1;
    }
    return s;
}

int chess_check(void);
int chess_check(void) {  // the numbers of positions after so many moves are known
    static const struct {
        const char *fen;
        int d;
        long n;
    } T_[] = { { START, 4, 197281 }, { "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq -", 3, 97862 },
        { "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - -", 5, 674624 },
        { "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq -", 4, 422333 },
        { "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ -", 3, 62379 } };
    static const struct {
        const char *fen, *best;
    } M_[] = { { "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - -", "Rd8#" },
        { "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq -", "Qxf7#" },
        { "6k1/8/6K1/8/8/8/8/R7 w - -", "Ra8#" }, { "4k3/8/8/3q4/8/4N3/8/4K3 w - -", "Nxd5" } };
    int bad = 0;
    double t = now_s();
    long all = 0;
    for (int i = 0; i < LEN(T_); i++) {
        struct pos p;
        c_setup(&p, T_[i].fen);
        long n = perft(&p, T_[i].d);
        all += n;
        if (n != T_[i].n) printf("chess position %d: %ld moves instead of %ld\n", i, n, T_[i].n), bad++;
    }
    printf("chess: %ld positions in %.1f s\n", all, now_s() - t);
    A.tt = calloc(NTT, sizeof(*A.tt)), A.level = 2, A.rnd = 0, A.npath = 0;
    for (int i = 0; i < LEN(M_); i++) {
        c_setup(&A.p, M_[i].fen);
        c_think(NULL);
        char o[12];
        c_name(&A.p, A.best, o);
        if (strcmp(o, M_[i].best)) printf("chess task %d: %s instead of %s\n", i, o, M_[i].best), bad++;
    }
    c_setup(&A.p, START);
    A.end = 1e18;
    c_think(NULL);
    printf("chess: %ld positions looked at in %.1f s\n", A.nodes, 2.2);
    // strong against weak: the levels must differ
    int wins = 0;
    for (int g = 0; g < 2; g++) {
        struct pos p;
        c_setup(&p, START);
        int m[256], moves = 0;
        for (; moves < 160 && c_legal(&p, m) && p.half < 100; moves++) {
            A.p = p, A.level = (p.side > 0) == (g == 0) ? 1 : 0, A.rnd = moves * 7 + g + 1, A.path[0] = p.key;
            c_think(NULL);
            c_do(&p, A.best);
        }
        bool mate = !c_legal(&p, m) && c_check(&p);
        int v = c_value(&p) * p.side * (g ? -1 : 1);
        printf("chess: middle against easy: %s after %d moves (%+d)\n", mate ? "mate" : "no mate", moves, v);
        wins += mate ? (p.side < 0) == (g == 0) : v > 300;
    }
    if (wins < 2) bad++;
    free(A.tt), A.tt = NULL;
    return bad;
}
#endif

const struct game GS_CHESS[] = { { "chess", "Chess", "Against the computer, or two players", G_BOARD, 0xFF8A5E3E,
                                     0xFF4A3020, "Easy|Middle|Hard|Two players",
                                     "Click or drag\tmove a piece\nZ\ttake back\nHint\tshows a good move", RES_WINS,
                                     NULL, c_start, c_frame, c_tile, true, c_save, c_load },
    { 0 } };
