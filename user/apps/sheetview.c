// SPDX-License-Identifier: GPL-3.0-or-later
// Cells on the screen and on paper: places of rows and columns, texts, colours, borders.
#include "sheet.h"

static struct {
    const struct ws *w;
    u32 gen, id, stamp;
    double *y, *x;
    int nr, nc, cr, cc;
    float dw, dh;
} P_;

static u32 stamp;

int cell_face(const struct book *b, const struct xf *x, float *size) {
    const char *n = b->font[x->font];
    int f = fnt_face(b->ft[x->font], x->fl);
    if (size) {  // without the extra pack another face stands there that is wider than these, and the columns were made
                 // for them
        int kind = font_there(f) ? 0 : 1 + rd_family(n);
        float k = strcasestr(n, "narrow")                          ? 0.84f
            : !kind || kind == 3                                   ? 1
            : kind == 2                                            ? strcasestr(n, "cambria") ? 1.05f : 1
            : strcasestr(n, "calibri") || strcasestr(n, "carlito") ? 0.88f
            : strcasestr(n, "verdana")                             ? 1
                                                                   : 0.94f;
        *size = x->size / 2.0f * k;
    }
    return f;
}

struct area join_or(const struct ws *w, int r, int c) {
    const struct area *j = w->njoin ? join_at(w, r, c) : NULL;
    return j ? *j : (struct area){ r, c, r, c };
}

void pos_dirty(void) { stamp++; }

static float cw(const struct ws *w, int c) {
    return c < w->ncol ? w->col[c].hidden ? 0 : w->col[c].w > 0 ? w->col[c].w : w->dw : w->dw;
}

float text_height(struct book *b, int sh, int r) {
    const struct ws *w = b->s[sh];
    const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
    float h = w->dh;
    if (!q) return h;
    char t[4096];
    for (int i = 0; i < q->n; i++) {
        const struct wcell *k = &q->c[i];
        if (k->t == V_NONE) continue;
        const struct xf *x = &b->xf[k->xf];
        if (!x->wrap && x->size <= 22) continue;
        if (w->njoin) {
            const struct area *j = join_at(w, r, k->col);
            if (j && j->r1 > j->r0) continue;
        }
        float size;
        int f = cell_face(b, x, &size);
        float lh = line_h(f, size), n = lh;
        if (x->wrap) {
            struct val v;
            cell_text(b, sh, r, k->col, t, sizeof(t), NULL, &v);
            struct area a = join_or(w, r, k->col);
            float wd = 0;
            for (int c = a.c0; c <= a.c1; c++) wd += cw(w, c);
            if (v.t == V_TEXT) n = text_wrap(NULL, R(0, 0, MAX(wd - 5, 8), 1e6), 0, f, size, t, 0);
        }
        h = MAX(h, n + 3);
    }
    return MIN(h, 400);
}

float text_width(struct book *b, int sh, int c) {
    const struct ws *w = b->s[sh];
    float m = 0;
    char t[1024];
    for (int r = 0; r < w->nrow; r++) {
        const struct wcell *k = cell_at(w, r, c);
        if (!k || k->t == V_NONE) continue;
        struct area a = join_or(w, r, c);
        if (a.c1 > a.c0) continue;
        struct val v;
        cell_text(b, sh, r, c, t, sizeof(t), NULL, &v);
        float size;
        int f = cell_face(b, &b->xf[k->xf], &size);
        for (char *p = t; p;) {
            char *e = strchr(p, '\n');
            if (e) *e++ = 0;
            m = MAX(m, text_w(f, size, p));
            p = e;
        }
        m = MAX(m, 0) + 0;
    }
    return m ? m + 7 : 0;
}

void pos_ready(struct book *b, int sh) {
    const struct ws *w = b->s[sh];
    if (P_.w == w && P_.gen == b->gen && P_.id == b->id && P_.stamp == stamp) return;
    P_.w = w;
    P_.gen = b->gen;
    P_.id = b->id;
    P_.stamp = stamp;
    P_.dw = w->dw;
    P_.dh = w->dh;
    P_.nr = w->nrow;
    P_.nc = w->ncol;
    if (P_.nr + 1 > P_.cr) P_.y = realloc(P_.y, (P_.cr = P_.nr + P_.nr / 2 + 64) * sizeof(double));
    if (P_.nc + 1 > P_.cc) P_.x = realloc(P_.x, (P_.cc = P_.nc + 64) * sizeof(double));
    double at = 0;
    for (int c = 0; c < P_.nc; c++) {
        P_.x[c] = at;
        at += cw(w, c);
    }
    P_.x[P_.nc] = at;
    at = 0;
    for (int r = 0; r < P_.nr; r++) {
        P_.y[r] = at;
        const struct wrow *q = w->row[r];
        at += !q ? w->dh : q->hidden || q->filtered ? 0 : q->h > 0 ? q->h : text_height(b, sh, r);
    }
    P_.y[P_.nr] = at;
}

double row_y(int r) { return r <= P_.nr ? P_.y[r] : P_.y[P_.nr] + (r - P_.nr) * (double)P_.dh; }
double col_x(int c) { return c <= P_.nc ? P_.x[c] : P_.x[P_.nc] + (c - P_.nc) * (double)P_.dw; }

static int place_at(const double *a, int n, float step, int lim, double v) {
    if (v < 0) return 0;
    if (v >= a[n]) return MIN(lim - 1, n + (int)MIN((v - a[n]) / step, 2e6));
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        int m = (lo + hi + 1) / 2;
        if (a[m] <= v) lo = m;
        else hi = m - 1;
    }
    return lo;
}

int row_at(double y) { return place_at(P_.y, P_.nr, P_.dh, MAXROW, y); }
int col_at(double x) { return place_at(P_.x, P_.nc, P_.dw, MAXCOL, x); }

static float snap(const struct canvas *c, double v) {
    return c->sink ? v : floor((v + c->ox) * c->s + 0.5) / c->s - c->ox;
}

// one border line
static void edge(struct canvas *c, float x0, float y0, float x1, float y1, int kind, color col, float z) {
    float w = MAX(kind == 2 ? 1.6f * z : 0.75f * z, 1 / c->s);
    bool across = y0 == y1;
    if (!c->sink) w = MAX(1, floorf(w * c->s + 0.3f)) / c->s;
    if (kind == 3) {
        for (float t = 0, len = across ? x1 - x0 : y1 - y0; t < len; t += 5 * w) {
            float d = MIN(3 * w, len - t);
            fill(c, across ? R(x0 + t, y0 - w / 2, d, w) : R(x0 - w / 2, y0 + t, w, d), col);
        }
        return;
    }
    float o = kind == 4 ? w : 0;
    for (int i = o ? -1 : 0; i <= (o ? 1 : 0); i += 2) {
        float a = snap(c, (across ? y0 : x0) - (w > 1.5f / c->s || o ? w / 2 : 0) + i * o);
        fill(c, across ? R(x0, a, x1 - x0 + w / 2, w) : R(a, y0, w, y1 - y0 + w / 2), col);
        if (!o) break;
    }
}

struct lay {
    struct xf x;
    struct val v;
    float bar;
    color barcol, col;
    char *t;
};

static bool bare(const struct ws *w, int r, int c) {
    const struct wcell *k = cell_at(w, r, c);
    return (!k || k->t == V_NONE) && !(w->njoin && join_at(w, r, c));
}

static void text_line(struct canvas *c, float x, float y, int f, float size, const char *t, color col, int fl) {
    float w = text(c, f, size, x, y, t, col), a = y + font_asc(f, size), th = MAX(size / 15, 0.7f);
    if (fl & C_UNDER) fill(c, R(x, a + size * 0.12f, w, th), col);
    if (fl & C_STRIKE) fill(c, R(x, a - size * 0.28f, w, th), col);
}

static void cell_draw(struct canvas *c, struct book *b, int sh, const struct ws *w, int r, int col, double x, double y,
    float z, struct rect k, bool paper, bool text_too) {
    static char t[8192];
    struct val v = { 0 };
    struct xf q = b->xf[xf_at(w, r, col)];
    color ink = q.col ? q.col : RGB(0x14171F), own = 0;
    int n = text_too ? cell_text(b, sh, r, col, t, sizeof(t), &own, &v) : 0;
    float bar = 0;
    color bc = 0;
    if (w->ncf) {
        if (!text_too) v = bk_val(b, sh, r, col);
        struct xf p = cond_xf(b, sh, r, col, &v, q, &bar, &bc);
        if (p.col != q.col) ink = p.col;
        q = p;
    }
    if (own) ink = own;  // "[Red]-0.00" counts more than the look of the cell
    float px = 1 / c->s;
    if (!text_too) {
        if (q.bg) fill(c, paper ? k : R(k.x - px, k.y - px, k.w + px, k.h + px), q.bg | 0xFF000000);
        if (bar > 0) {
            struct rect f = inset2(k, 2 * px, 2 * px);
            round_fill(c, R(f.x, f.y, f.w * bar, f.h), 2 * z, alpha(bc, 0.35f));
        }
        return;
    }
    if (!n) return;
    float size;
    int f = cell_face(b, &q, &size);
    size *= z;
    float lh = line_h(f, size), pad = 2.4f * z, ind = q.indent * 7 * z;
    int al = q.align;
    if (al == CA_AUTO) al = v.t == V_NUM ? CA_RIGHT : v.t == V_TEXT ? CA_LEFT : CA_CENTER;
    if (q.wrap && v.t != V_NUM) {
        struct rect in = R(k.x + pad + (al == CA_LEFT ? ind : 0), k.y, k.w - 2 * pad - ind, k.h);
        float h = text_wrap(NULL, R(0, 0, MAX(in.w, 4), 1e6), 0, f, size, t, 0),
              ty = q.valign == CV_TOP || h > k.h ? k.y + z
            : q.valign == CV_MIDDLE              ? k.y + (k.h - h) / 2
                                                 : k.y + k.h - h - z;
        struct box o = clip_to(c, k);
        text_wrap(c, R(in.x, ty, MAX(in.w, 4), h + lh),
            al == CA_CENTER      ? A_CENTER
                : al == CA_RIGHT ? A_RIGHT
                                 : A_LEFT,
            f, size, t, ink);
        c->clip = o;
        return;
    }
    for (char *p = t; *p; p++)
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    float tw = text_w(f, size, t), room = k.w - 2 * pad - ind;
    float ty = q.valign == CV_TOP ? k.y + z : q.valign == CV_MIDDLE ? k.y + (k.h - lh) / 2 : k.y + k.h - lh - 0.8f * z;
    if (v.t == V_NUM && tw > room + pad) {
        bool gen = !q.fmt;
        for (int d = 10; gen && d >= 1; d--) {
            fmt_general(t, sizeof(t), v.n, d);
            tw = text_w(f, size, t);
            if (tw <= room + pad) break;
            if (fabs(v.n) >= pow(10, d)) break;
        }
        if (tw > room + pad) {
            float hw = text_w(f, size, "#");
            int m = CLAMP((int)(room / hw), 0, 200);
            memset(t, '#', m);
            t[m] = 0;
            tw = m * hw;
        }
    }
    float tx = al == CA_RIGHT ? k.x + k.w - pad - ind - tw : al == CA_CENTER ? k.x + (k.w - tw) / 2 : k.x + pad + ind;
    struct rect see = k;
    if (tw > room && v.t != V_NUM) {
        struct area a = join_or(w, r, col);
        float l = tx - pad, rr = tx + tw + pad;
        int i = a.c1 + 1;
        while (see.x + see.w < rr && i < MAXCOL && bare(w, r, i)) {
            float cx = snap(c, x + col_x(i) * z), nx = snap(c, x + col_x(i + 1) * z);
            if (!paper && !b->xf[xf_at(w, r, i)].bg && !w->nolines)
                fill(c, R(cx - px, k.y, px, k.h - px), q.bg ? q.bg | 0xFF000000 : RGB(0xFFFFFF));
            see.w = nx - see.x;
            i++;
        }
        i = a.c0 - 1;
        while (see.x > l && i >= 0 && bare(w, r, i)) {
            float cx = snap(c, x + col_x(i) * z);
            see.w += see.x - cx;
            see.x = cx;
            i--;
        }
    }
    bool cut = tx < see.x || tx + tw > see.x + see.w || lh > k.h;
    struct box o = c->clip;
    if (cut) clip_to(c, see);
    text_line(c, tx, ty, f, size, t, ink, q.fl);
    c->clip = o;
    (void)y;
}

void cells_draw(
    struct canvas *c, struct book *b, int sh, struct area g, double x, double y, float z, int flags, int er, int ec) {
    const struct ws *w = b->s[sh];
    pos_ready(b, sh);
    bool paper = (flags & CD_PAPER) && !(flags & CD_LINES), lined = flags & CD_LINES || (!paper && !w->nolines);
    float px = 1 / c->s;
    float X0 = snap(c, x + col_x(g.c0) * z), Y0 = snap(c, y + row_y(g.r0) * z), X1 = snap(c, x + col_x(g.c1 + 1) * z),
          Y1 = snap(c, y + row_y(g.r1 + 1) * z);
#define CELL(r, q)                                                                             \
    ({                                                                                         \
        float _x = snap(c, x + col_x(q) * z), _y = snap(c, y + row_y(r) * z);                  \
        R(_x, _y, snap(c, x + col_x((q) + 1) * z) - _x, snap(c, y + row_y((r) + 1) * z) - _y); \
    })
#define JOINED(a)                                                                                    \
    ({                                                                                               \
        float _x = snap(c, x + col_x((a).c0) * z), _y = snap(c, y + row_y((a).r0) * z);              \
        R(_x, _y, snap(c, x + col_x((a).c1 + 1) * z) - _x, snap(c, y + row_y((a).r1 + 1) * z) - _y); \
    })
    if (!paper) {
        fill(c, R(X0, Y0, X1 - X0, Y1 - Y0), RGB(0xFFFFFF));
        if (lined) {
            color l = RGB(flags & CD_LINES ? 0x9AA1AD : 0xE2E5EA);
            if (flags & CD_LINES)
                fill(c, R(X0 - px, Y0 - px, X1 - X0 + px, px), l), fill(c, R(X0 - px, Y0, px, Y1 - Y0), l);
            for (int q = g.c0; q <= g.c1; q++) {
                float e = snap(c, x + col_x(q + 1) * z);
                if (e > X0) fill(c, R(e - px, Y0, px, Y1 - Y0), l);
            }
            for (int r = g.r0; r <= g.r1; r++) {
                float e = snap(c, y + row_y(r + 1) * z);
                if (e > Y0) fill(c, R(X0, e - px, X1 - X0, px), l);
            }
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int r = g.r0; r <= g.r1; r++) {
            const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
            if (row_y(r + 1) <= row_y(r)) continue;
            // texts that run in from outside
            if (pass && q) {
                for (int dir = -1; dir <= 1; dir += 2)
                    for (int k = dir < 0 ? g.c0 - 1 : g.c1 + 1, n = 0; k >= 0 && k < MAXCOL && n < 40; k += dir, n++)
                        if (!bare(w, r, k)) {
                            const struct wcell *t = cell_at(w, r, k);
                            if (t && t->t != V_NONE && !(w->njoin && join_at(w, r, k)) && !(r == er && k == ec))
                                cell_draw(c, b, sh, w, r, k, x, y, z, CELL(r, k), paper, true);
                            break;
                        }
            }
            for (int k = g.c0; k <= g.c1; k++) {
                if (pass && (!q || !cell_at(w, r, k))) continue;
                if (!pass && !w->ncf && !b->xf[xf_at(w, r, k)].bg) continue;
                if (w->njoin && join_at(w, r, k)) continue;
                if (pass && r == er && k == ec) continue;
                if (col_x(k + 1) <= col_x(k)) continue;
                cell_draw(c, b, sh, w, r, k, x, y, z, CELL(r, k), paper, pass);
            }
        }
        for (int i = 0; i < w->njoin; i++) {
            struct area a = w->join[i];
            if (a.r0 > g.r1 || a.r1 < g.r0 || a.c0 > g.c1 || a.c1 < g.c0) continue;
            struct rect k = JOINED(a);
            if (k.w <= 0 || k.h <= 0) continue;
            if (!pass && !paper) fill(c, R(k.x, k.y, k.w - px, k.h - px), RGB(0xFFFFFF));
            if (!(pass && a.r0 == er && a.c0 == ec)) cell_draw(c, b, sh, w, a.r0, a.c0, x, y, z, k, paper, pass);
        }
    }
    for (int r = MAX(0, g.r0 - 1); r <= MIN(g.r1 + 1, MAXROW - 1); r++) {
        const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
        if (row_y(r + 1) <= row_y(r)) continue;
        for (int k = MAX(0, g.c0 - 1); k <= MIN(g.c1 + 1, MAXCOL - 1); k++) {
            const struct wcell *t = q ? cell_at(w, r, k) : NULL;
            const struct xf *f = &b->xf[t ? t->xf : xf_at(w, r, k)];
            if (!(f->b[0] | f->b[1] | f->b[2] | f->b[3])) continue;
            struct rect e = CELL(r, k);
            if (e.w <= 0) continue;
            const struct area *j = w->njoin ? join_at(w, r, k) : NULL;
            color l = f->bc ? f->bc : RGB(0x14171F);
            if (f->b[BD_TOP] && !(j && r > j->r0)) edge(c, e.x, e.y, e.x + e.w, e.y, f->b[BD_TOP], l, z);
            if (f->b[BD_BOTTOM] && !(j && r < j->r1))
                edge(c, e.x, e.y + e.h, e.x + e.w, e.y + e.h, f->b[BD_BOTTOM], l, z);
            if (f->b[BD_LEFT] && !(j && k > j->c0)) edge(c, e.x, e.y, e.x, e.y + e.h, f->b[BD_LEFT], l, z);
            if (f->b[BD_RIGHT] && !(j && k < j->c1))
                edge(c, e.x + e.w, e.y, e.x + e.w, e.y + e.h, f->b[BD_RIGHT], l, z);
        }
    }
}
