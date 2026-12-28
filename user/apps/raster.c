// SPDX-License-Identifier: GPL-3.0-or-later
// Turns outlines into coverage, see pdfpaint.h. Every edge adds the area to its right to the pixels it passes; the sum
// along a row is how often a pixel is covered. Lines are made of one box for each piece and one wedge for each corner,
// all turning the same way, so that sums above one mean "covered".
#include "pdfpaint.h"
#include <emmintrin.h>

enum { SLICE = 16 };

void sh_reset(struct shape *s, float top, float bot) {
    s->n = 0, s->top = top, s->bot = bot;
    s->x0 = s->y0 = 1e9f, s->x1 = s->y1 = -1e9f;
}

void sh_free(struct shape *s) {
    free(s->e), free(s->acc), free(s->cov), free(s->pt), free(s->pk);
    memset(s, 0, sizeof(*s));
}

void sh_edge(struct shape *s, float x0, float y0, float x1, float y1) {
    if (!(fabsf(x0) < 1e8f && fabsf(y0) < 1e8f && fabsf(x1) < 1e8f && fabsf(y1) < 1e8f) || y0 == y1) return;
    if ((y0 <= s->top && y1 <= s->top) || (y0 >= s->bot && y1 >= s->bot)) return;
    if (MIN(y0, y1) < s->top || MAX(y0, y1) > s->bot) {  // only the part that is wanted
        double k = ((double)x1 - x0) / ((double)y1 - y0);
        float a = clampf(y0, s->top, s->bot), b = clampf(y1, s->top, s->bot);
        x1 = x0 + ((double)b - y0) * k, x0 = x0 + ((double)a - y0) * k;
        y0 = a, y1 = b;
        if (y0 == y1) return;
    }
    if (s->n == s->c) {
        s->c = s->c ? s->c * 2 : 256;
        s->e = realloc(s->e, s->c * sizeof(*s->e));
        if (!s->e) abort();
    }
    s->e[s->n++] = (struct edge){ x0, y0, x1, y1 };
    s->x0 = MIN(s->x0, MIN(x0, x1)), s->x1 = MAX(s->x1, MAX(x0, x1));
    s->y0 = MIN(s->y0, MIN(y0, y1)), s->y1 = MAX(s->y1, MAX(y0, y1));
}

void mat_box(const float *m, const float *b, float *o) {
    o[0] = o[1] = 1e30f, o[2] = o[3] = -1e30f;
    for (int i = 0; i < 4; i++) {
        float x, y;
        mat_pt(m, b[i & 1 ? 2 : 0], b[i & 2 ? 3 : 1], &x, &y);
        o[0] = MIN(o[0], x), o[1] = MIN(o[1], y), o[2] = MAX(o[2], x), o[3] = MAX(o[3], y);
    }
}

// how many straight pieces a curve needs; d: how far its middle is away from a line
static int pieces(float d) { return d < .2f ? 1 : d > 40000 ? 400 : (int)ceilf(sqrtf(d * 7.5f)); }

void sh_path(struct shape *s, const struct ppath *p, const float *m) {
    const float *v = p->v;
    float x = 0, y = 0, sx = 0, sy = 0, a, b, c, d, e, f;
    for (int i = 0; i < p->n; i++) switch (p->op[i]) {
        case P_M:
            sh_edge(s, x, y, sx, sy);
            mat_pt(m, v[0], v[1], &x, &y), v += 2;
            sx = x, sy = y;
            break;
        case P_L:
            mat_pt(m, v[0], v[1], &a, &b), v += 2;
            sh_edge(s, x, y, a, b), x = a, y = b;
            break;
        case P_Q: {
            mat_pt(m, v[0], v[1], &a, &b), mat_pt(m, v[2], v[3], &c, &d), v += 4;
            float ex = x - 2 * a + c, ey = y - 2 * b + d;
            int n = pieces((fabsf(ex) + fabsf(ey)) / 3);
            float qx = x, qy = y;
            for (int k = 1; k <= n; k++) {
                float t = (float)k / n, u = 1 - t;
                float nx = k == n ? c : u * u * x + 2 * u * t * a + t * t * c,
                      ny = k == n ? d : u * u * y + 2 * u * t * b + t * t * d;
                sh_edge(s, qx, qy, nx, ny), qx = nx, qy = ny;
            }
            x = c, y = d;
            break;
        }
        case P_C: {
            mat_pt(m, v[0], v[1], &a, &b), mat_pt(m, v[2], v[3], &c, &d), mat_pt(m, v[4], v[5], &e, &f), v += 6;
            float q1 = fabsf(x - 2 * a + c) + fabsf(y - 2 * b + d), q2 = fabsf(a - 2 * c + e) + fabsf(b - 2 * d + f);
            int n = pieces(MAX(q1, q2));
            float qx = x, qy = y;
            for (int k = 1; k <= n; k++) {
                float t = (float)k / n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t,
                      k3 = t * t * t;
                float nx = k == n ? e : k0 * x + k1 * a + k2 * c + k3 * e,
                      ny = k == n ? f : k0 * y + k1 * b + k2 * d + k3 * f;
                sh_edge(s, qx, qy, nx, ny), qx = nx, qy = ny;
            }
            x = e, y = f;
            break;
        }
        case P_Z: sh_edge(s, x, y, sx, sy), x = sx, y = sy; break;
        }
    sh_edge(s, x, y, sx, sy);
}

bool sh_boxes(struct shape *s, const struct ppath *p, const float *m) {
    bool a = fabsf(m[1]) < 1e-5f && fabsf(m[2]) < 1e-5f, b = fabsf(m[0]) < 1e-5f && fabsf(m[3]) < 1e-5f;
    if ((!a && !b) || p->n < 4 || p->n > 4000) return false;
    const float *v = p->v;
    for (int pass = 0; pass < 2; pass++) {
        v = p->v;
        for (int i = 0; i < p->n;) {
            float q[8];
            int k = 0;
            if (p->op[i] != P_M) return false;
            q[k++] = v[0], q[k++] = v[1], v += 2, i++;
            while (i < p->n && p->op[i] == P_L && k < 8) q[k++] = v[0], q[k++] = v[1], v += 2, i++;
            if (i < p->n && p->op[i] == P_L) {  // back to the start
                if (fabsf(v[0] - q[0]) > 1e-4f || fabsf(v[1] - q[1]) > 1e-4f) return false;
                v += 2, i++;
            }
            if (i < p->n && p->op[i] == P_Z) i++;
            if (k != 8) return false;
            bool h = q[1] == q[3] && q[2] == q[4] && q[5] == q[7] && q[6] == q[0],
                 u = q[0] == q[2] && q[3] == q[5] && q[4] == q[6] && q[7] == q[1];
            if (!h && !u) return false;
            if (!pass) continue;
            float x[4], y[4], ax = 1e30f, bx = -1e30f, ay = 1e30f, by = -1e30f;
            for (int t = 0; t < 4; t++) {
                mat_pt(m, q[t * 2], q[t * 2 + 1], &x[t], &y[t]);
                ax = MIN(ax, x[t]), bx = MAX(bx, x[t]), ay = MIN(ay, y[t]), by = MAX(by, y[t]);
            }
            float X0 = rintf(ax), X1 = rintf(bx), Y0 = rintf(ay), Y1 = rintf(by);
            if (X1 <= X0) X0 = floorf((ax + bx) / 2), X1 = X0 + 1;
            if (Y1 <= Y0) Y0 = floorf((ay + by) / 2), Y1 = Y0 + 1;
            for (int t = 0; t < 4; t++) {
                int w = (t + 1) & 3;
                float mx = (ax + bx) / 2, my = (ay + by) / 2;
                // which corner this is; thin boxes have two corners at one place
                bool rt = bx - ax > 0 ? x[t] > mx : t == 1 || t == 2, dn = by - ay > 0 ? y[t] > my : t >= 2;
                bool rw = bx - ax > 0 ? x[w] > mx : w == 1 || w == 2, dw = by - ay > 0 ? y[w] > my : w >= 2;
                sh_edge(s, rt ? X1 : X0, dn ? Y1 : Y0, rw ? X1 : X0, dw ? Y1 : Y0);
            }
        }
    }
    return true;
}

// ---- lines
// --------------------------------------------------------------------------------------------------------------
enum { K_START = 1, K_SMOOTH = 2, K_CLOSED = 4 };

static void point(struct shape *s, float x, float y, int k) {
    if (s->np == s->cp) {
        s->cp = s->cp ? s->cp * 2 : 128;
        s->pt = realloc(s->pt, s->cp * 2 * sizeof(float)), s->pk = realloc(s->pk, s->cp);
        if (!s->pt || !s->pk) abort();
    }
    s->pt[s->np * 2] = x, s->pt[s->np * 2 + 1] = y, s->pk[s->np++] = k;
}

static bool flat(
    struct shape *s, const struct ppath *p, float scale) {  // points in the units of the path; true: no curves
    const float *v = p->v;
    float x = 0, y = 0;
    int first = -1;
    bool straight = true, open = false;
    s->np = 0;
    for (int i = 0; i < p->n; i++) switch (p->op[i]) {
        case P_M: x = v[0], y = v[1], v += 2, open = false; break;
        case P_L:
            if (!open) first = s->np, point(s, x, y, K_START), open = true;
            x = v[0], y = v[1], v += 2, point(s, x, y, 0);
            break;
        case P_Q:
        case P_C: {
            float c[8] = { x, y };
            if (p->op[i] == P_C) memcpy(c + 2, v, 24), v += 6;
            else {
                c[2] = x + (v[0] - x) * 2 / 3, c[3] = y + (v[1] - y) * 2 / 3;
                c[4] = v[2] + (v[0] - v[2]) * 2 / 3, c[5] = v[3] + (v[1] - v[3]) * 2 / 3, c[6] = v[2], c[7] = v[3],
                v += 4;
            }
            if (!open) first = s->np, point(s, x, y, K_START), open = true;
            straight = false;
            float q1 = fabsf(c[0] - 2 * c[2] + c[4]) + fabsf(c[1] - 2 * c[3] + c[5]);
            float q2 = fabsf(c[2] - 2 * c[4] + c[6]) + fabsf(c[3] - 2 * c[5] + c[7]);
            int n = MAX(pieces(MAX(q1, q2) * scale), 4);
            for (int k = 1; k <= n; k++) {
                float t = (float)k / n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t,
                      k3 = t * t * t;
                if (k == n) point(s, c[6], c[7], 0);
                else
                    point(s, k0 * c[0] + k1 * c[2] + k2 * c[4] + k3 * c[6],
                        k0 * c[1] + k1 * c[3] + k2 * c[5] + k3 * c[7], K_SMOOTH);
            }
            x = c[6], y = c[7];
            break;
        }
        case P_Z:
            if (!open && first < 0 && !i) break;
            if (!open) first = s->np, point(s, x, y, K_START);
            if (first >= 0) s->pk[first] |= K_CLOSED, x = s->pt[first * 2], y = s->pt[first * 2 + 1];
            open = false;
            break;
        }
    return straight;
}

struct strk {
    struct shape *s;
    const float *m;
    float r;     // half of the width
    float step;  // angle between two points of an arc
    const struct pen *pen;
};

static void ring_of(struct strk *k, const float *q, int n) {  // a polygon, always the same way round
    float a = 0, x0, y0, x1, y1, sx, sy;
    for (int i = 0; i < n; i++) {
        int j = i + 1 < n ? i + 1 : 0;
        a += (q[i * 2] - q[0]) * (q[j * 2 + 1] - q[1]) - (q[j * 2] - q[0]) * (q[i * 2 + 1] - q[1]);
    }
    if (a == 0) return;
    mat_pt(k->m, q[0], q[1], &sx, &sy), x0 = sx, y0 = sy;
    for (int i = 1; i <= n; i++) {
        int j = i % n;
        if (j) mat_pt(k->m, q[j * 2], q[j * 2 + 1], &x1, &y1);
        else x1 = sx, y1 = sy;
        if (a > 0) sh_edge(k->s, x0, y0, x1, y1);
        else sh_edge(k->s, x1, y1, x0, y0);
        x0 = x1, y0 = y1;
    }
}

static void pie(struct strk *k, float x, float y, float from, float to) {
    float q[2 * 66];
    int n = CLAMP((int)ceilf(fabsf(to - from) / k->step), 2, 64);
    q[0] = x, q[1] = y;
    for (int i = 0; i <= n; i++) {
        float a = from + (to - from) * i / n;
        q[2 + i * 2] = x + cosf(a) * k->r, q[3 + i * 2] = y + sinf(a) * k->r;
    }
    ring_of(k, q, n + 2);
}

static void cap(struct strk *k, float x, float y, float dx, float dy) {  // at the end of a line that comes from d
    float r = k->r;
    if (k->pen->cap == 1) {
        float a = atan2f(dy, dx);
        pie(k, x, y, a - (float)M_PI_2, a + (float)M_PI_2);
    } else if (k->pen->cap == 2) {
        float nx = -dy * r, ny = dx * r;
        ring_of(k,
            (float[]){
                x + nx, y + ny, x + nx + dx * r, y + ny + dy * r, x - nx + dx * r, y - ny + dy * r, x - nx, y - ny },
            4);
    }
}

static void corner(struct strk *k, float x, float y, float ax, float ay, float bx, float by, bool smooth) {
    float c = ax * by - ay * bx, d = ax * bx + ay * by, r = k->r;
    if (fabsf(c) < 1e-4f && d > 0) return;
    float o = c > 0 ? -1 : 1;  // the outer side
    float n0x = -ay * r * o, n0y = ax * r * o, n1x = -by * r * o, n1y = bx * r * o;
    int join = smooth ? 1 : k->pen->join;
    if (smooth && d > .7f) join = 0;
    if (join == 1) {
        float a = atan2f(n0y, n0x), b = atan2f(n1y, n1x);
        while (b - a > (float)M_PI) b -= 2 * (float)M_PI;
        while (b - a < -(float)M_PI) b += 2 * (float)M_PI;
        pie(k, x, y, a, b);
        return;
    }
    // how far the tip is away: 1 / cos of half the angle
    float h = (1 + d) / 2;
    if (join == 0 && h > 1e-6f && 1 / h <= k->pen->miter * k->pen->miter) {
        float tx = (n0x + n1x) / (1 + d), ty = (n0y + n1y) / (1 + d);
        ring_of(k, (float[]){ x, y, x + n0x, y + n0y, x + tx, y + ty, x + n1x, y + n1y }, 4);
    } else ring_of(k, (float[]){ x, y, x + n0x, y + n0y, x + n1x, y + n1y }, 3);
}

// one connected line; pt: points, all different from the one before
static void run_of(struct strk *k, const float *pt, const u8 *pk, int n, bool closed) {
    float r = k->r, fx = 0, fy = 0, lx = 0, ly = 0;
    if (n < 2) return;
    int segs = closed ? n : n - 1;
    for (int i = 0; i < segs; i++) {
        int j = (i + 1) % n;
        float x0 = pt[i * 2], y0 = pt[i * 2 + 1], x1 = pt[j * 2], y1 = pt[j * 2 + 1], dx = x1 - x0, dy = y1 - y0,
              l = sqrtf(dx * dx + dy * dy);
        if (!(l > 0)) continue;
        dx /= l, dy /= l;
        float nx = -dy * r, ny = dx * r;
        ring_of(k, (float[]){ x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny }, 4);
        if (i) corner(k, x0, y0, lx, ly, dx, dy, pk[i] & K_SMOOTH);
        else fx = dx, fy = dy;
        lx = dx, ly = dy;
    }
    if (closed) corner(k, pt[0], pt[1], lx, ly, fx, fy, false);
    else cap(k, pt[0], pt[1], -fx, -fy), cap(k, pt[n * 2 - 2], pt[n * 2 - 1], lx, ly);
}

static void dashed(struct strk *k, const float *pt, const u8 *pk, int n, bool closed) {
    const struct pen *p = k->pen;
    float sum = 0;
    for (int i = 0; i < p->nd; i++) sum += p->dash[i];
    float at = fmodf(p->phase, sum * (p->nd & 1 ? 2 : 1));
    if (at < 0) at += sum * (p->nd & 1 ? 2 : 1);
    int di = 0;
    bool on = true;
    while (at >= p->dash[di % p->nd]) {
        at -= p->dash[di % p->nd], di++, on = !on;
        if (di > 1000) break;
    }
    float left = p->dash[di % p->nd] - at, *q = malloc((n + 3) * 2 * sizeof(float));
    u8 *qk = malloc(n + 3);
    int m = 0, segs = closed ? n : n - 1, made = 0;
    if (!q || !qk) abort();
    if (on) q[0] = pt[0], q[1] = pt[1], qk[0] = 0, m = 1;
    for (int i = 0; i < segs && made < 100000; i++) {
        int j = (i + 1) % n;
        float x0 = pt[i * 2], y0 = pt[i * 2 + 1], dx = pt[j * 2] - x0, dy = pt[j * 2 + 1] - y0,
              l = sqrtf(dx * dx + dy * dy), pos = 0;
        if (!(l > 0)) continue;
        dx /= l, dy /= l;
        while (l - pos > left && made < 100000) {
            pos += left, made++;
            float x = x0 + dx * pos, y = y0 + dy * pos;
            if (on) {
                if (m && (x != q[m * 2 - 2] || y != q[m * 2 - 1])) q[m * 2] = x, q[m * 2 + 1] = y, qk[m++] = 0;
                if (m > 1) run_of(k, q, qk, m, false);
                else if (m == 1 && p->cap) cap(k, x, y, dx, dy), cap(k, x, y, -dx, -dy);
                m = 0;
            } else q[0] = x, q[1] = y, qk[0] = 0, m = 1;
            on = !on, di++;
            left = p->dash[di % p->nd];
        }
        left -= l - pos;
        if (on) q[m * 2] = pt[j * 2], q[m * 2 + 1] = pt[j * 2 + 1], qk[m++] = pk[j] & K_SMOOTH;
    }
    if (on && m > 1) run_of(k, q, qk, m, false);
    free(q), free(qk);
}

void sh_stroke(struct shape *s, const struct ppath *p, const float *m, const struct pen *pen0) {
    static const float ONE[6] = { 1, 0, 0, 1, 0, 0 };
    struct pen pen = *pen0;
    float scale = mat_scale(m), px = pen.w * scale;
    if (scale < 1e-9f) {  // squeezed to nothing: still a line
        scale = MAX(hypotf(m[0], m[1]), hypotf(m[2], m[3]));
        if (scale < 1e-9f) return;
        px = pen.w * scale;
    }
    bool straight = flat(s, p, scale),
         upright = (fabsf(m[1]) < 1e-5f && fabsf(m[2]) < 1e-5f) || (fabsf(m[0]) < 1e-5f && fabsf(m[3]) < 1e-5f);
    float thin = px;
    if (px < 1) pen.w = 1 / scale, px = 1;
    float sum = 0;
    for (int i = 0; i < pen.nd; i++) sum += pen.dash[i];
    if (!(sum * scale > .1f)) pen.nd = 0;
    // horizontal and vertical lines stand on whole pixels
    if (straight && upright && s->np > 1) {
        for (int i = 1; i < s->np && upright; i++)
            if (!(s->pk[i] & K_START))
                upright = s->pt[i * 2] == s->pt[i * 2 - 2] || s->pt[i * 2 + 1] == s->pt[i * 2 - 1];
    } else upright = false;
    if (upright) {
        float w = px < 8 ? MAX(1, rintf(px)) : px, off = px < 8 && (int)w & 1 ? .5f : 0;
        for (int i = 0, z; i < s->np; i = z) {
            for (z = i + 1; z < s->np && !(s->pk[z] & K_START); z++);
            float *q = s->pt + i * 2;
            int n = z - i;
            for (int t = 0; t < n; t++) mat_pt(m, q[t * 2], q[t * 2 + 1], &q[t * 2], &q[t * 2 + 1]);
            float a[4] = { q[0], q[1], q[n * 2 - 2], q[n * 2 - 1] };
            for (int t = 0; t < n * 2; t++) q[t] = off ? floorf(q[t] + 1e-3f) + off : rintf(q[t]);
            if (n > 1 && !(s->pk[i] & K_CLOSED) && !pen.cap) {  // the ends: along the line on whole pixels
                int e = n * 2 - 2, fa = q[0] == q[2] && fabsf(a[1] - a[3]) >= 0 && q[1] != q[3],
                    la = q[e] == q[e - 2] && q[e + 1] != q[e - 1];
                q[fa] = rintf(a[fa]), q[e + la] = rintf(a[2 + la]);
                if (n == 2 && q[0] == q[2] && q[1] == q[3]) q[2 + (fabsf(a[3] - a[1]) > fabsf(a[2] - a[0]))] += 1;
            }
        }
        m = ONE;
        pen.w = w, pen.phase *= scale;
        for (int i = 0; i < pen.nd; i++) pen.dash[i] *= scale;
        scale = 1, px = w;
    } else if (thin > 0 && thin < 1) px = MAX(thin, .5f), pen.w = px / scale;  // a slanted line may be lighter
    struct strk k = { s, m, pen.w / 2, 0, &pen };
    k.step = 2 * acosf(MAX(0, 1 - .1f / MAX(px / 2, .11f)));
    if (k.step < .05f) k.step = .05f;
    for (int i = 0, z; i < s->np; i = z) {
        for (z = i + 1; z < s->np && !(s->pk[z] & K_START); z++);
        bool closed = s->pk[i] & K_CLOSED;
        float *q = s->pt + i * 2;
        u8 *f = s->pk + i;
        int n = 1;
        for (int t = 1; t < z - i; t++)  // points at the same place are one
            if (q[t * 2] != q[n * 2 - 2] || q[t * 2 + 1] != q[n * 2 - 1])
                q[n * 2] = q[t * 2], q[n * 2 + 1] = q[t * 2 + 1], f[n++] = f[t] & ~K_START;
        if (closed && n > 1 && q[0] == q[n * 2 - 2] && q[1] == q[n * 2 - 1]) n--;
        if (n == 1) {  // a dot
            if (pen.cap) cap(&k, q[0], q[1], 1, 0), cap(&k, q[0], q[1], -1, 0);
            continue;
        }
        if (pen.nd) dashed(&k, q, f, n, closed);
        else run_of(&k, q, f, n, closed && n > 2);
        if (closed && n == 2 && !pen.nd) cap(&k, q[0], q[1], -1, 0);
    }
}

// ---- coverage
// -----------------------------------------------------------------------------------------------------------
static inline void lay(float *a, float x0, float x1, float d) {  // d: the height, signed, between x0 and x1
    if (x0 > x1) {
        float t = x0;
        x0 = x1, x1 = t;
    }
    int l = (int)x0, r = (int)x1;
    if (l == r) {
        float c = d * ((x0 + x1) * .5f - l);
        a[l] += d - c, a[l + 1] += c;
        return;
    }
    float s = d / (x1 - x0), w = l + 1 - x0, h = w * s, c = h * w * .5f;
    a[l] += c;
    float v = h + s * .5f;
    if (l + 1 < r) {
        a[l + 1] += v - c, c = v;
        for (int i = l + 2; i < r; i++) a[i] += s;
        c += s * (r - l - 2);
    }
    w = x1 - r;
    v = d - w * s * w * .5f;
    a[r] += v - c, a[r + 1] += d - v;
}

void sh_scan(struct shape *s, int x0, int y0, int x1, int y1, bool eo, spanfn fn, void *arg) {
    if (!s->n) return;
    x0 = MAX(x0, (int)floorf(clampf(s->x0, -1e6f, 1e6f))), x1 = MIN(x1, (int)ceilf(clampf(s->x1, -1e6f, 1e6f)));
    y0 = MAX(y0, (int)floorf(clampf(s->y0, -1e6f, 1e6f))), y1 = MIN(y1, (int)ceilf(clampf(s->y1, -1e6f, 1e6f)));
    if (x0 >= x1 || y0 >= y1) return;
    int w = x1 - x0, st = (w + 2 + 15) & ~7;
    if (st * SLICE > s->ca) {
        free(s->acc);
        s->ca = st * SLICE, s->acc = malloc(s->ca * sizeof(float));
        if (!s->acc) abort();
    }
    if (w + 16 > s->cc) {
        free(s->cov);
        s->cc = w + 16, s->cov = malloc(s->cc);
        if (!s->cov) abort();
    }
    for (int t = y0; t < y1; t += SLICE) {
        int z = MIN(t + SLICE, y1);
        u32 hit = 0;
        memset(s->acc, 0, (size_t)st * (z - t) * sizeof(float));
        for (const struct edge *e = s->e, *end = e + s->n; e < end; e++) {
            float ya = e->y0, yb = e->y1, xa = e->x0, xb = e->x1, dir = 1;
            if (ya > yb) ya = e->y1, yb = e->y0, xa = e->x1, xb = e->x0, dir = -1;
            if (yb <= t || ya >= z) continue;
            float k = (xb - xa) / (yb - ya);
            int r = MAX(t, (int)ya), last = MIN(z, (int)ceilf(yb));
            float y = MAX(ya, r), x = xa + (y - ya) * k - x0, wide = w;
            for (; r < last; r++) {
                float ny = MIN(yb, r + 1), nx = xa + (ny - ya) * k - x0, d = (ny - y) * dir;
                float *a = s->acc + (size_t)st * (r - t);
                hit |= 1u << (r - t);
                if (x >= 0 && nx >= 0 && x < wide && nx < wide) lay(a, x, nx, d);
                else if (x <= 0 && nx <= 0) a[0] += d;
                else if (x < wide || nx < wide) {  // partly outside: the pieces one by one
                    float lo = MIN(x, nx), hi = MAX(x, nx), sl = d / (hi - lo);
                    if (lo < 0) a[0] += -lo * sl, lo = 0;
                    if (hi > wide) hi = wide;
                    if (hi > lo) lay(a, lo, MIN(hi, wide - .0001f), (hi - lo) * sl);
                }
                x = nx, y = ny;
            }
        }
        for (int r = 0; r < z - t; r++) {
            if (!(hit >> r & 1)) continue;
            const float *a = s->acc + (size_t)st * r;
            u8 *c = s->cov;
            float sum = 0;
            int v = 0;
            const __m128 zero = _mm_setzero_ps();
            for (int x = 0; x < w;) {
                if (_mm_movemask_ps(_mm_cmpneq_ps(_mm_loadu_ps(a + x), zero)) == 0) {  // nothing changes
                    memset(c + x, v, 4);
                    x += 4;
                    continue;
                }
                for (int e = x + 4; x < e; x++) {
                    sum += a[x];
                    float q = fabsf(sum);
                    if (eo) {
                        q = fmodf(q, 2);
                        if (q > 1) q = 2 - q;
                    } else if (q > 1) q = 1;
                    v = (int)(q * 255 + .5f);
                    c[x] = v;
                }
            }
            fn(arg, t + r, x0, x1, c);
        }
    }
}
