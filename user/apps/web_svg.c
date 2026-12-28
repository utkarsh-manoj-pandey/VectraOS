// SPDX-License-Identifier: GPL-3.0-or-later
// Vector pictures: the part of SVG that icons, logos and diagrams are made of. No filters, masks or animations.
#include "web.h"

// x' = a x + c y + e, y' = b x + d y + f
struct mat {
    float a, b, c, d, e, f;
};

// alpha 0 = not painted
struct look {
    color fill, stroke, cur;
    bool eo;
    float width, op, fop, sop, fs;
    int anchor;
    const char *grad;
};

struct draw {
    struct canvas *c;
    struct node *top, *css;
    int uses, shapes;
};

static struct mat mul(struct mat m, struct mat n) {
    return (struct mat){ m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
        m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f };
}

static bool named(const struct node *n, const char *s) { return n->name && !strcasecmp(n->name, s); }

static bool num(const char **p, float *o) {
    const char *s = *p;
    while (isspace((u8)*s) || *s == ',') s++;
    char *e;
    if (!(isdigit((u8)*s) || *s == '-' || *s == '+' || *s == '.')) {
        *p = s;
        return false;
    }
    const char *b = s;
    double v = 0, f = 1;
    bool neg = *s == '-', any = false;
    if (*s == '-' || *s == '+') s++;
    while (isdigit((u8)*s)) {
        v = v * 10 + *s++ - '0';
        any = true;
    }
    if (*s == '.') {
        s++;
        while (isdigit((u8)*s)) {
            v = v * 10 + *s++ - '0';
            f *= 10;
            any = true;
        }
    }
    if (!any) {
        *p = b;
        return false;
    }
    v /= f;
    if ((*s | 32) == 'e' && (isdigit((u8)s[1]) || ((s[1] == '-' || s[1] == '+') && isdigit((u8)s[2])))) {
        long x = strtol(s + 1, &e, 10);
        s = e;
        v *= pow(10, clampf(x, -30, 30));
    }
    v = v > 1e7 ? 1e7 : v;
    *o = neg ? -v : v;
    *p = s;
    return true;
}

static float len(const struct node *n, const char *name, float base, float def) {
    const char *v = attr(n, name);
    float f;
    if (!v || !num(&v, &f)) return def;
    return *v == '%'           ? f * base / 100
        : !strncmp(v, "em", 2) ? f * 16
        : !strncmp(v, "pt", 2) ? f * 4 / 3
        : !strncmp(v, "mm", 2) ? f * 3.78f
        : !strncmp(v, "cm", 2) ? f * 37.8f
        : !strncmp(v, "in", 2) ? f * 96
                               : f;
}

static struct mat transform(const char *t) {
    struct mat m = { 1, 0, 0, 1, 0, 0 };
    if (!t) return m;
    while (*t) {
        while (isspace((u8)*t) || *t == ',') t++;
        const char *f = t;
        while (isalpha((u8)*t)) t++;
        int n = t - f;
        while (isspace((u8)*t)) t++;
        if (*t != '(' || !n) break;
        t++;
        float v[6] = { 0 };
        int k = 0;
        while (k < 6 && num(&t, &v[k])) k++;
        while (*t && *t != ')') t++;
        if (*t) t++;
        struct mat q = { 1, 0, 0, 1, 0, 0 };
        if (!strncmp(f, "translate", 9)) {
            q.e = v[0];
            q.f = v[1];
        } else if (!strncmp(f, "scale", 5)) {
            q.a = v[0];
            q.d = k > 1 ? v[1] : v[0];
        } else if (!strncmp(f, "rotate", 6)) {
            float a = v[0] * (float)M_PI / 180, s = sinf(a), c = cosf(a);
            q = (struct mat){ c, s, -s, c, v[1] - c * v[1] + s * v[2], v[2] - s * v[1] - c * v[2] };
        } else if (!strncmp(f, "matrix", 6) && k == 6) q = (struct mat){ v[0], v[1], v[2], v[3], v[4], v[5] };
        else if (!strncmp(f, "skewX", 5)) q.c = tanf(v[0] * (float)M_PI / 180);
        else if (!strncmp(f, "skewY", 5)) q.b = tanf(v[0] * (float)M_PI / 180);
        m = mul(m, q);
    }
    return m;
}

static _Thread_local struct mat T_;
static float TX(float x, float y) { return T_.a * x + T_.c * y + T_.e; }
static float TY(float x, float y) { return T_.b * x + T_.d * y + T_.f; }

// the area of the shape so far, for gradients, and its last point
static _Thread_local struct {
    float x0, y0, x1, y1, x, y;
} BB;

static void seen(float x, float y) {
    BB.x0 = MIN(BB.x0, x);
    BB.y0 = MIN(BB.y0, y);
    BB.x1 = MAX(BB.x1, x);
    BB.y1 = MAX(BB.y1, y);
    BB.x = x;
    BB.y = y;
}

static void mv(float x, float y) {
    seen(x, y);
    p_move(TX(x, y), TY(x, y));
}

static void ln(float x, float y) {
    seen(x, y);
    p_line(TX(x, y), TY(x, y));
}

static void cu(float a, float b, float c, float d, float x, float y) {
    float px = BB.x, py = BB.y;
    for (int i = 1; i <= 6; i++) {
        float t = i / 6.0f, s = 1 - t;
        seen(s * s * s * px + 3 * s * s * t * a + 3 * s * t * t * c + t * t * t * x,
            s * s * s * py + 3 * s * s * t * b + 3 * s * t * t * d + t * t * t * y);
    }
    p_cubic(TX(a, b), TY(a, b), TX(c, d), TY(c, d), TX(x, y), TY(x, y));
}

// as cubic curves
static void arc_to(float x0, float y0, float rx, float ry, float rot, bool big, bool sweep, float x, float y) {
    if (!rx || !ry || (x0 == x && y0 == y)) {
        ln(x, y);
        return;
    }
    rx = fabsf(rx);
    ry = fabsf(ry);
    float p = rot * (float)M_PI / 180, cp = cosf(p), sp = sinf(p), dx = (x0 - x) / 2, dy = (y0 - y) / 2,
          a = cp * dx + sp * dy, b = -sp * dx + cp * dy, l = a * a / (rx * rx) + b * b / (ry * ry);
    if (l > 1) {
        rx *= sqrtf(l);
        ry *= sqrtf(l);
    }
    float n = rx * rx * ry * ry - rx * rx * b * b - ry * ry * a * a, d = rx * rx * b * b + ry * ry * a * a,
          k = d > 0 ? sqrtf(MAX(n, 0) / d) : 0;
    if (big == sweep) k = -k;
    float cx_ = k * rx * b / ry, cy_ = -k * ry * a / rx, cx = cp * cx_ - sp * cy_ + (x0 + x) / 2,
          cy = sp * cx_ + cp * cy_ + (y0 + y) / 2, t0 = atan2f((b - cy_) / ry, (a - cx_) / rx),
          t1 = atan2f((-b - cy_) / ry, (-a - cx_) / rx), dt = t1 - t0;
    if (sweep && dt < 0) dt += 2 * (float)M_PI;
    if (!sweep && dt > 0) dt -= 2 * (float)M_PI;
    int s = (int)ceilf(fabsf(dt) / 1.5708f - 0.001f);
    if (s < 1) s = 1;
    float h = dt / s, q = 4.0f / 3 * tanf(h / 4);
    for (int i = 0; i < s; i++) {
        float u = t0 + h * i, v = u + h, cu0 = cosf(u), su0 = sinf(u), cv = cosf(v), sv = sinf(v),
              ax = rx * (cu0 - q * su0), ay = ry * (su0 + q * cu0), bx = rx * (cv + q * sv), by = ry * (sv - q * cv),
              ex = rx * cv, ey = ry * sv;
        cu(cp * ax - sp * ay + cx, sp * ax + cp * ay + cy, cp * bx - sp * by + cx, sp * bx + cp * by + cy,
            cp * ex - sp * ey + cx, sp * ex + cp * ey + cy);
    }
}

static bool flag(const char **p, bool *o) {
    const char *s = *p;
    while (isspace((u8)*s) || *s == ',') s++;
    if (*s != '0' && *s != '1') return false;
    *o = *s == '1';
    *p = s + 1;
    return true;
}

static void path(const char *d) {
    char c = 0;
    float x = 0, y = 0, sx = 0, sy = 0, px = 0, py = 0;
    char last = 0;
    bool open = false;
    int guard = 0;
    while (*d && guard++ < 200000) {
        while (isspace((u8)*d) || *d == ',') d++;
        if (isalpha((u8)*d)) c = *d++;
        else if (!*d) break;
        else if (!c) break;
        bool r = islower((u8)c);
        float v[7];
        char C = toupper((u8)c);
        float ox = r ? x : 0, oy = r ? y : 0;
        if (C != 'Z' && C != 'M' && !open) {
            mv(x, y);
            open = true;
        }
#define GET(n)                                                         \
    ({                                                                 \
        bool ok_ = true;                                               \
        for (int i_ = 0; i_ < (n) && ok_; i_++) ok_ = num(&d, &v[i_]); \
        ok_;                                                           \
    })
        switch (C) {
        case 'M':
            if (!GET(2)) return;
            x = ox + v[0];
            y = oy + v[1];
            mv(x, y);
            sx = x;
            sy = y;
            open = true;
            c = r ? 'l' : 'L';
            break;
        case 'L':
            if (!GET(2)) return;
            x = ox + v[0];
            y = oy + v[1];
            ln(x, y);
            break;
        case 'H':
            if (!GET(1)) return;
            x = ox + v[0];
            ln(x, y);
            break;
        case 'V':
            if (!GET(1)) return;
            y = oy + v[0];
            ln(x, y);
            break;
        case 'C':
            if (!GET(6)) return;
            cu(ox + v[0], oy + v[1], ox + v[2], oy + v[3], ox + v[4], oy + v[5]);
            px = ox + v[2];
            py = oy + v[3];
            x = ox + v[4];
            y = oy + v[5];
            break;
        case 'S': {
            if (!GET(4)) return;
            float a = last == 'C' || last == 'S' ? 2 * x - px : x, b = last == 'C' || last == 'S' ? 2 * y - py : y;
            cu(a, b, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
            px = ox + v[0];
            py = oy + v[1];
            x = ox + v[2];
            y = oy + v[3];
            break;
        }
        case 'Q':
        case 'T': {
            float a, b, ex, ey;
            if (C == 'Q') {
                if (!GET(4)) return;
                a = ox + v[0];
                b = oy + v[1];
                ex = ox + v[2];
                ey = oy + v[3];
            } else {
                if (!GET(2)) return;
                a = last == 'Q' || last == 'T' ? 2 * x - px : x;
                b = last == 'Q' || last == 'T' ? 2 * y - py : y;
                ex = ox + v[0];
                ey = oy + v[1];
            }
            cu(x + (a - x) * 2 / 3, y + (b - y) * 2 / 3, ex + (a - ex) * 2 / 3, ey + (b - ey) * 2 / 3, ex, ey);
            px = a;
            py = b;
            x = ex;
            y = ey;
            break;
        }
        case 'A': {
            bool big, sw;
            if (!GET(3) || !flag(&d, &big) || !flag(&d, &sw) || !num(&d, &v[5]) || !num(&d, &v[6])) return;
            arc_to(x, y, v[0], v[1], v[2], big, sw, ox + v[5], oy + v[6]);
            x = ox + v[5];
            y = oy + v[6];
            break;
        }
        case 'Z':
            p_close();
            x = sx;
            y = sy;
            open = false;
            c = 0;
            break;
        default: return;
        }
        last = C;
    }
}

static struct node *by_id(struct node *root, const char *id) {
    if (*id == '#') id++;
    for (struct node *n = root; n; n = next_node(n, root))
        if (n->id && !strcmp(n->id, id)) return n;
    return NULL;
}

static void prop(struct look *l, const char *k, const char *v) {
    color c;
    float f;
    const char *q = v;
    while (isspace((u8)*v)) v++;
    if (!strcmp(k, "fill") || !strcmp(k, "stroke")) {
        color *o = *k == 'f' ? &l->fill : &l->stroke;
        if (*k == 'f') l->grad = NULL;
        if (!strncmp(v, "none", 4)) *o = 0;
        else if (!strncmp(v, "url(", 4)) {
            if (*k == 'f') l->grad = v + 4;
            *o = 0xFF808080;
        } else if (css_color(v, l->cur, &c)) *o = c;
    } else if (!strcmp(k, "stroke-width") && num(&q, &f)) l->width = f;
    else if (!strcmp(k, "opacity") && num(&q, &f)) l->op *= clampf(*q == '%' ? f / 100 : f, 0, 1);
    else if (!strcmp(k, "fill-opacity") && num(&q, &f)) l->fop = clampf(f, 0, 1);
    else if (!strcmp(k, "stroke-opacity") && num(&q, &f)) l->sop = clampf(f, 0, 1);
    else if (!strcmp(k, "fill-rule")) l->eo = !strncmp(v, "evenodd", 7);
    else if (!strcmp(k, "color") && css_color(v, l->cur, &c)) l->cur = c;
    else if (!strcmp(k, "font-size") && num(&q, &f)) l->fs = f;
    else if (!strcmp(k, "text-anchor")) l->anchor = *v == 'm' ? 1 : *v == 'e' ? 2 : 0;
    else if ((!strcmp(k, "display") && !strncmp(v, "none", 4)) ||
        (!strcmp(k, "visibility") && !strncmp(v, "hidden", 6)))
        l->op = 0;
}

static void props(struct look *l, const char *s) {
    while (*s) {
        while (isspace((u8)*s) || *s == ';') s++;
        const char *c = s;
        while (*c && *c != ':' && *c != ';') c++;
        if (*c != ':') {
            s = c;
            if (!*s) break;
            continue;
        }
        char k[32], v[256];
        int n = c - s;
        while (n && isspace((u8)s[n - 1])) n--;
        snprintf(k, sizeof(k), "%.*s", n, s);
        s = c + 1;
        while (isspace((u8)*s)) s++;
        n = strcspn(s, ";}");
        int m = n;
        while (m && isspace((u8)s[m - 1])) m--;
        snprintf(v, sizeof(v), "%.*s", m, s);
        prop(l, k, v);
        s += n;
        if (*s == '}') break;
    }
}

static void looks(struct draw *d, struct node *n, struct look *l) {
    for (struct attr *a = n->attrs; a; a = a->next) prop(l, a->name, css_vars(n->st, a->val));
    if (d->css && n->cls)
        for (const char *p = n->cls; *p;) {
            while (*p == ' ') p++;
            int m = strcspn(p, " ");
            if (!m) break;
            for (struct node *t = d->css->first; t; t = t->next)
                for (const char *q = t->text; q && (q = strchr(q, '.')); q++)
                    if (!strncmp(q + 1, p, m) && !isalnum((u8)q[1 + m]) && q[1 + m] != '-' && q[1 + m] != '_') {
                        const char *b = strchr(q, '{');
                        if (b) props(l, b + 1);
                    }
            p += m;
        }
    const char *s = attr(n, "style");
    if (s) props(l, css_vars(n->st, s));
    if (n->st && n->st->paint) {
        l->cur = n->st->col;
        if (n->st->paint & 1) {
            l->fill = n->st->fill;
            l->grad = NULL;
        }
        if (n->st->paint & 2) l->stroke = n->st->stroke;
    }
}

static bool gradient(struct draw *d, const char *ref, color *a, color *b, float v[4], bool *user) {
    char id[96];
    const char *r = ref;
    while (*r == '"' || *r == '\'' || *r == ' ') r++;
    snprintf(id, sizeof(id), "%.*s", (int)strcspn(r, ")\"'"), r);
    struct node *g = by_id(d->top, id);
    if (!g) return false;
    struct node *s = g;
    for (int i = 0; i < 4 && !s->first; i++) {
        const char *h = attr(s, "href");
        if (!h) h = attr(s, "xlink:href");
        struct node *t = h ? by_id(d->top, h) : NULL;
        if (!t) break;
        s = t;
    }
    int n = 0;
    for (struct node *k = s->first; k; k = k->next)
        if (!k->text_node && named(k, "stop")) {
            struct look l = { .cur = 0xFF000000 };
            color c = 0xFF000000;
            const char *v_ = attr(k, "stop-color"), *o = attr(k, "stop-opacity"), *st = attr(k, "style"), *x;
            char t[64];
            if (st && (x = strstr(st, "stop-color:"))) {
                x += 11;
                while (*x == ' ') x++;
                snprintf(t, sizeof(t), "%.*s", (int)strcspn(x, ";"), x);
                v_ = t;
            }
            if (v_) css_color(v_, l.cur, &c);
            if (o) c = alpha(c, atof(o));
            if (!n++) *a = c;
            *b = c;
        }
    if (!n) return false;
    const char *u = attr(g, "gradientUnits");
    *user = u && !strcmp(u, "userSpaceOnUse");
    bool lin = named(g, "linearGradient");
    v[0] = len(g, "x1", 1, 0);
    v[1] = len(g, "y1", 1, 0);
    v[2] = len(g, "x2", 1, lin ? 1 : 0);
    v[3] = len(g, "y2", 1, lin ? 0 : 1);
    return true;
}

static void walk(struct draw *d, struct node *n, struct mat m, struct look l, int depth);

static void shape(struct draw *d, struct node *n, struct mat m, const struct look *l) {
    float x, y, w, h, bx0, by0, bx1, by1;
    if (l->op <= 0.003f || d->shapes++ > 20000) return;
    T_ = m;
    float k = sqrtf(fabsf(m.a * m.d - m.b * m.c));
    bool openp = false;
    for (int pass = 0; pass < 2; pass++) {
        color c = pass ? alpha(l->stroke, l->op * l->sop) : alpha(l->fill, l->op * l->fop);
        if (!(c >> 24)) continue;
        if (pass && l->width <= 0) continue;
        p_begin(d->c);
        T_ = m;
        BB.x0 = BB.y0 = 1e9f;
        BB.x1 = BB.y1 = -1e9f;
        BB.x = BB.y = 0;
        if (named(n, "path")) {
            const char *q = attr(n, "d");
            if (!q) return;
            path(q);
        } else if (named(n, "rect")) {
            x = len(n, "x", 0, 0);
            y = len(n, "y", 0, 0);
            w = len(n, "width", 0, 0);
            h = len(n, "height", 0, 0);
            if (w <= 0 || h <= 0) return;
            float rx = len(n, "rx", 0, -1), ry = len(n, "ry", 0, -1);
            if (rx < 0) rx = MAX(ry, 0);
            if (ry < 0) ry = rx;
            rx = MIN(rx, w / 2);
            ry = MIN(ry, h / 2);
            const float K = 0.5523f;
            mv(x + rx, y);
            ln(x + w - rx, y);
            if (rx > 0) cu(x + w - rx + rx * K, y, x + w, y + ry - ry * K, x + w, y + ry);
            ln(x + w, y + h - ry);
            if (rx > 0) cu(x + w, y + h - ry + ry * K, x + w - rx + rx * K, y + h, x + w - rx, y + h);
            ln(x + rx, y + h);
            if (rx > 0) cu(x + rx - rx * K, y + h, x, y + h - ry + ry * K, x, y + h - ry);
            ln(x, y + ry);
            if (rx > 0) cu(x, y + ry - ry * K, x + rx - rx * K, y, x + rx, y);
            p_close();
        } else if (named(n, "circle") || named(n, "ellipse")) {
            bool ci = named(n, "circle");
            x = len(n, "cx", 0, 0);
            y = len(n, "cy", 0, 0);
            w = len(n, ci ? "r" : "rx", 0, 0);
            h = ci ? w : len(n, "ry", 0, 0);
            if (w <= 0 || h <= 0) return;
            const float K = 0.5523f;
            mv(x + w, y);
            cu(x + w, y + h * K, x + w * K, y + h, x, y + h);
            cu(x - w * K, y + h, x - w, y + h * K, x - w, y);
            cu(x - w, y - h * K, x - w * K, y - h, x, y - h);
            cu(x + w * K, y - h, x + w, y - h * K, x + w, y);
            p_close();
        } else if (named(n, "line")) {
            if (!pass) continue;
            mv(len(n, "x1", 0, 0), len(n, "y1", 0, 0));
            ln(len(n, "x2", 0, 0), len(n, "y2", 0, 0));
        } else {
            const char *q = attr(n, "points");
            if (!q) return;
            bool first = true;
            while (num(&q, &x) && num(&q, &y)) {
                if (first) mv(x, y);
                else ln(x, y);
                first = false;
            }
            if (first) return;
            if (named(n, "polygon")) p_close();
            else openp = true;
        }
        (void)openp;
        if (pass) {
            p_stroke(l->width * k, c);
            continue;
        }
        bx0 = BB.x0;
        by0 = BB.y0;
        bx1 = BB.x1;
        by1 = BB.y1;
        color a, b;
        float v[4];
        bool user;
        if (l->grad && gradient(d, l->grad, &a, &b, v, &user)) {
            a = alpha(a, l->op * l->fop);
            b = alpha(b, l->op * l->fop);
            if (!user) {
                if (bx1 > bx0) {
                    v[0] = bx0 + v[0] * (bx1 - bx0);
                    v[2] = bx0 + v[2] * (bx1 - bx0);
                    v[1] = by0 + v[1] * (by1 - by0);
                    v[3] = by0 + v[3] * (by1 - by0);
                } else {
                    p_fill(mix(a, b, 0.5f));
                    continue;
                }
            }
            (l->eo ? p_fill_grad_eo : p_fill_grad)(
                a, b, TX(v[0], v[1]), TY(v[0], v[1]), TX(v[2], v[3]), TY(v[2], v[3]));
        } else if (l->eo) p_fill_eo(c);
        else p_fill(c);
    }
}

static struct mat fit(struct node *n, float w, float h) {  // viewBox → w × h
    struct mat m = { 1, 0, 0, 1, 0, 0 };
    const char *v = attr(n, "viewBox");
    if (!v) v = attr(n, "viewbox");
    float b[4];
    if (!v || !num(&v, &b[0]) || !num(&v, &b[1]) || !num(&v, &b[2]) || !num(&v, &b[3]) || b[2] <= 0 || b[3] <= 0) {
        float iw = len(n, "width", 0, 0), ih = len(n, "height", 0, 0);
        if (iw > 0 && ih > 0) {
            m.a = w / iw;
            m.d = h / ih;
        }
        return m;
    }
    const char *a = attr(n, "preserveAspectRatio");
    if (a && !strncmp(a, "none", 4)) {
        m.a = w / b[2];
        m.d = h / b[3];
        m.e = -b[0] * m.a;
        m.f = -b[1] * m.d;
        return m;
    }
    float s = a && strstr(a, "slice") ? MAX(w / b[2], h / b[3]) : MIN(w / b[2], h / b[3]);
    float ax = a && strstr(a, "xMin") ? 0
        : a && strstr(a, "xMax")      ? 1
                                      : 0.5f,
          ay = a && strstr(a, "YMin") ? 0
        : a && strstr(a, "YMax")      ? 1
                                      : 0.5f;
    m.a = m.d = s;
    m.e = (w - b[2] * s) * ax - b[0] * s;
    m.f = (h - b[3] * s) * ay - b[1] * s;
    return m;
}

static void walk(struct draw *d, struct node *n, struct mat m, struct look l, int depth) {
    if (n->text_node || depth > 60 || (n->st && depth && n->st->display == D_NONE && attr(n, "class"))) return;
    static const char *const SKIP[] = { "defs", "clipPath", "mask", "symbol", "linearGradient", "radialGradient",
        "pattern", "marker", "filter", "style", "title", "desc", "metadata", "script", "foreignObject" };
    if (!(depth && named(n, "symbol") && d->uses))
        for (int i = 0; i < LEN(SKIP); i++)
            if (named(n, SKIP[i])) return;
    looks(d, n, &l);
    if (l.op <= 0.003f) return;
    m = mul(m, transform(attr(n, "transform")));
    if (named(n, "use")) {
        const char *h = attr(n, "href");
        if (!h) h = attr(n, "xlink:href");
        struct node *t = h && *h == '#' ? by_id(d->top, h) : NULL;
        if (!t || t == n || d->uses > 8) return;
        m = mul(m, (struct mat){ 1, 0, 0, 1, len(n, "x", 0, 0), len(n, "y", 0, 0) });
        d->uses++;
        if (named(t, "symbol") || named(t, "svg")) {
            float w = len(n, "width", 0, 0), h_ = len(n, "height", 0, 0);
            if (w <= 0 || h_ <= 0) {
                svg_size(t, &w, &h_);
                if (attr(t, "viewBox") && !attr(n, "width")) {
                    struct node *s = n->parent;
                    while (s && s->tag != T_svg) s = s->parent;
                    if (s && !attr(s, "viewBox")) {
                        float sw, sh;
                        svg_size(s, &sw, &sh);
                        w = sw;
                        h_ = sh;
                    }
                }
            }
            looks(d, t, &l);
            m = mul(m, fit(t, w, h_));
            for (struct node *k = t->first; k; k = k->next) walk(d, k, m, l, depth + 1);
        } else walk(d, t, m, l, depth + 1);
        d->uses--;
        return;
    }
    if (named(n, "g") || named(n, "a") || named(n, "switch") || named(n, "symbol")) {
        for (struct node *k = n->first; k; k = k->next) walk(d, k, m, l, depth + 1);
        return;
    }
    if (named(n, "svg")) {
        if (depth) {
            float w, h;
            svg_size(n, &w, &h);
            m = mul(mul(m, (struct mat){ 1, 0, 0, 1, len(n, "x", 0, 0), len(n, "y", 0, 0) }), fit(n, w, h));
        }
        for (struct node *k = n->first; k; k = k->next) walk(d, k, m, l, depth + 1);
        return;
    }
    if (named(n, "text")) {
        char b[512] = "";
        int k = 0;
        for (struct node *t = n->first; t; t = next_node(t, n))
            if (t->text_node)
                for (int i = 0; i < t->len && k < 500; i++) {
                    char c = isspace((u8)t->text[i]) ? ' ' : t->text[i];
                    if (c == ' ' && (!k || b[k - 1] == ' ')) continue;
                    b[k++] = c;
                }
        while (k && b[k - 1] == ' ') k--;
        b[k] = 0;
        struct node *ts = n->first;
        while (ts && ts->text_node) ts = ts->next;
        float x = len(n, "x", 0, ts ? len(ts, "x", 0, 0) : 0), y = len(n, "y", 0, ts ? len(ts, "y", 0, 0) : 0),
              s = sqrtf(fabsf(m.a * m.d - m.b * m.c)) * l.fs;
        if (s < 2 || s > 400) return;
        const char *w = attr(n, "font-weight");
        int f = w && (!strcmp(w, "bold") || atoi(w) >= 600) ? F_BOLD : F_REG;
        T_ = m;
        float tw = text_w(f, s, b), px = TX(x, y) - (l.anchor == 1 ? tw / 2 : l.anchor == 2 ? tw : 0);
        text(d->c, f, s, px, TY(x, y) - font_asc(f, s), b, alpha(l.fill, l.op * l.fop));
        return;
    }
    if (named(n, "path") || named(n, "rect") || named(n, "circle") || named(n, "ellipse") || named(n, "line") ||
        named(n, "polyline") || named(n, "polygon"))
        shape(d, n, m, &l);
}

void svg_size(struct node *n, float *w, float *h) {
    const char *v = attr(n, "viewBox"), *aw = attr(n, "width"), *ah = attr(n, "height");
    if (!v) v = attr(n, "viewbox");
    float b[4], vw = 0, vh = 0;
    if (v && num(&v, &b[0]) && num(&v, &b[1]) && num(&v, &b[2]) && num(&v, &b[3])) {
        vw = b[2];
        vh = b[3];
    }
    float x = aw && !strchr(aw, '%') ? len(n, "width", 0, 0) : 0,
          y = ah && !strchr(ah, '%') ? len(n, "height", 0, 0) : 0;
    if (x > 0 && y > 0) {
        *w = x;
        *h = y;
    } else if (x > 0 && vw > 0) {
        *w = x;
        *h = x * vh / vw;
    } else if (y > 0 && vh > 0) {
        *h = y;
        *w = y * vw / vh;
    } else if (vw > 0 && vh > 0) {
        *w = vw;
        *h = vh;
    } else {
        *w = x > 0 ? x : 300;
        *h = y > 0 ? y : 150;
    }
}

struct image *svg_image(struct node *svg, int w, int h, color cur) {
    if (w < 1 || h < 1 || w > 4096 || h > 4096) return NULL;
    struct image *im = image_new(w, h);
    if (!im) return NULL;
    struct canvas c = image_canvas(im, 1);
    struct node *top = svg;
    while (top->parent) top = top->parent;
    struct draw d = { .c = &c, .top = top };
    for (struct node *k = svg->first; k && !d.css; k = next_node(k, svg))
        if (!k->text_node && named(k, "style")) d.css = k;
    struct look l = { .fill = 0xFF000000, .cur = cur, .width = 1, .op = 1, .fop = 1, .sop = 1, .fs = 16 };
    walk(&d, svg, fit(svg, w, h), l, 0);
    return im;
}

struct node *svg_parse(struct arena *a, const char *s, size_t n) {
    struct node *r = html_parse(a, s, n, NULL);
    for (struct node *k = r; k; k = next_node(k, r))
        if (k->tag == T_svg) return k;
    return NULL;
}

// a file, for the programs that show pictures: at least so large that it looks good on a whole screen
bool svg_more(const void *data, size_t n, int *w, int *h, struct image **m) {
    const char *s = data;
    size_t i = 0;
    if (n > 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) i = 3;
    while (i < n && isspace((u8)s[i])) i++;
    if (i >= n || s[i] != '<' || n > 32 << 20 || !memmem(s, MIN(n, (size_t)65536), "<svg", 4)) return false;
    struct arena a = { 0 };
    struct node *k = svg_parse(&a, s, n);
    float x = 0, y = 0;
    if (k) svg_size(k, &x, &y);
    if (x > 0 && y > 0) {
        float f = MAX(x, y) < 1200 ? 1200 / MAX(x, y) : MIN(1, 4000 / MAX(x, y));
        *w = MAX(1, lroundf(x * f)), *h = MAX(1, lroundf(y * f));
        if (m) *m = svg_image(k, *w, *h, 0xFF000000);
    }
    arena_free(&a);
    return x > 0 && y > 0 && (!m || *m);
}
