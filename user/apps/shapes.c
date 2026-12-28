// SPDX-License-Identifier: GPL-3.0-or-later
// The outlines of the shapes in presentations. The adjustments mean the same as in Office files.
#include "deck.h"

const struct shape SHAPES[NSHAPE] = { { "Rectangle", "rect", { 0 } },
    { "Rounded rectangle", "roundRect", { 0.16667f } }, { "Ellipse", "ellipse", { 0 } },
    { "Triangle", "triangle", { 0.5f } }, { "Right triangle", "rtTriangle", { 0 } }, { "Diamond", "diamond", { 0 } },
    { "Parallelogram", "parallelogram", { 0.25f } }, { "Trapezoid", "trapezoid", { 0.25f } },
    { "Pentagon", "pentagon", { 0 } }, { "Hexagon", "hexagon", { 0.25f } }, { "Octagon", "octagon", { 0.29289f } },
    { "Cross", "plus", { 0.25f } }, { "Star", "star4", { 0.125f } }, { "Star", "star5", { 0.19098f } },
    { "Burst", "star8", { 0.375f } }, { "Heart", "heart", { 0 } }, { "Lightning", "lightningBolt", { 0 } },
    { "Moon", "moon", { 0.5f } }, { "Cloud", "cloud", { 0 } }, { "Drop", "teardrop", { 1 } },
    { "Arrow to the right", "rightArrow", { 0.5f, 0.5f } }, { "Arrow to the left", "leftArrow", { 0.5f, 0.5f } },
    { "Arrow up", "upArrow", { 0.5f, 0.5f } }, { "Arrow down", "downArrow", { 0.5f, 0.5f } },
    { "Double arrow", "leftRightArrow", { 0.5f, 0.5f } }, { "Chevron", "chevron", { 0.5f } },
    { "Step", "homePlate", { 0.5f } }, { "Speech bubble", "wedgeRoundRectCallout", { -0.20833f, 0.625f, 0.16667f } },
    { "Round speech bubble", "wedgeEllipseCallout", { -0.20833f, 0.625f } }, { "Cylinder", "can", { 0.25f } },
    { "Cube", "cube", { 0.25f } }, { "Ring", "donut", { 0.25f } }, { "Pie", "pie", { 0, 270 } },
    { "Arc", "arc", { 270, 0 } }, { "Arch", "blockArc", { 180, 0, 0.25f } }, { "Frame", "frame", { 0.125f } },
    { "Note", "foldedCorner", { 0.16667f } }, { "Flag", "wave", { 0.125f, 0 } },
    { "Tab", "round2SameRect", { 0.16667f, 0 } }, { "Drawing", "", { 0 } } };

int shape_adjs(int sh) {
    static const char N[] = "01010011011111100101"
                            "22222113211122311220";
    _Static_assert(sizeof(N) == NSHAPE + 1, "one digit for every shape");
    return sh < NSHAPE ? N[sh] - '0' : 0;
}

bool shape_angle(int sh, int i) { return sh == SH_PIE || sh == SH_ARC || (sh == SH_BLOCKARC && i < 2); }

struct gpath *path_new(void) {
    struct gpath *g = calloc(1, sizeof(*g));
    g->ref = 1;
    return g;
}

void path_add(struct gpath *g, char op, const float *xy) {
    int k = op == 'C' ? 6 : op == 'Z' ? 0 : 2;
    if (g->n > 200000) return;
    g->op = realloc(g->op, g->n + 1);
    g->op[g->n++] = op;
    g->xy = realloc(g->xy, (g->nc + k + 1) * sizeof(float));
    for (int i = 0; i < k; i++) g->xy[g->nc + i] = clampf(xy[i], -100, 100);
    g->nc += k;
}

void path_free(struct gpath *g) {
    if (g && --g->ref < 1) {
        free(g->op);
        free(g->xy);
        free(g);
    }
}

static void ell(float cx, float cy, float rx, float ry, float a, float b) { p_arc(cx, cy, rx, ry, a, b); }

// q: 0 right below, 1 left below, 2 left above, 3 right above
static void corner(float cx, float cy, float r, int q) {
    if (r > 0) ell(cx, cy, r, r, (float)M_PI / 2 * q, (float)M_PI / 2 * (q + 1));
    else p_line(cx, cy);
}

static void rounded(struct rect r, float a, float b) {
    p_move(r.x, r.y + a);
    corner(r.x + a, r.y + a, a, 2);
    corner(r.x + r.w - a, r.y + a, a, 3);
    corner(r.x + r.w - b, r.y + r.h - b, b, 0);
    corner(r.x + b, r.y + r.h - b, b, 1);
    p_close();
}

static void star(struct rect r, int n, float in, float turn, float hf, float vf, float up) {
    for (int i = 0; i < 2 * n; i++) {
        float a = -(float)M_PI / 2 + turn + i * (float)M_PI / n, q = i & 1 ? in : 0.5f,
              x = r.x + r.w / 2 + cosf(a) * q * r.w * hf, y = r.y + r.h * up + sinf(a) * q * r.h * vf;
        if (i) p_line(x, y);
        else p_move(x, y);
    }
    p_close();
}

void shape_path(int sh, struct rect r, const float *a, const struct gpath *g) {
    float x = r.x, y = r.y, w = r.w, h = r.h, x1 = x + w, y1 = y + h, ss = MIN(w, h), cx = x + w / 2, cy = y + h / 2;
    const float PI2 = 2 * (float)M_PI, D = (float)M_PI / 180;
#define P(k, ...)                                                       \
    do {                                                                \
        const float _p[] = { __VA_ARGS__ };                             \
        for (int _i = 0; _i < (int)(sizeof(_p) / 8); _i++) {            \
            float _x = x + _p[_i * 2] * w, _y = y + _p[_i * 2 + 1] * h; \
            if (_i) p_line(_x, _y);                                     \
            else p_move(_x, _y);                                        \
        }                                                               \
        if (k) p_close();                                               \
    } while (0)
    switch (sh) {
    case SH_ROUND: rounded(r, clampf(a[0], 0, 0.5f) * ss, clampf(a[0], 0, 0.5f) * ss); break;
    case SH_ROUND2: rounded(r, clampf(a[0], 0, 0.5f) * ss, clampf(a[1], 0, 0.5f) * ss); break;
    case SH_ELLIPSE:
        p_move(x1, cy);
        ell(cx, cy, w / 2, h / 2, 0, PI2);
        p_close();
        break;
    case SH_TRIANGLE: P(1, 0, 1, clampf(a[0], 0, 1), 0, 1, 1); break;
    case SH_RTRI: P(1, 0, 0, 1, 1, 0, 1); break;
    case SH_DIAMOND: P(1, 0.5f, 0, 1, 0.5f, 0.5f, 1, 0, 0.5f); break;
    case SH_PARA: {
        float q = clampf(a[0], 0, w / ss) * ss / w;
        P(1, q, 0, 1, 0, 1 - q, 1, 0, 1);
        break;
    }
    case SH_TRAP: {
        float q = clampf(a[0], 0, w / ss / 2) * ss / w;
        P(1, q, 0, 1 - q, 0, 1, 1, 0, 1);
        break;
    }
    case SH_PENTAGON: P(1, 0.5f, 0, 1, 0.38197f, 0.80902f, 1, 0.19098f, 1, 0, 0.38197f); break;
    case SH_HEXAGON: {
        float q = clampf(a[0], 0, w / ss / 2) * ss / w;
        P(1, q, 0, 1 - q, 0, 1, 0.5f, 1 - q, 1, q, 1, 0, 0.5f);
        break;
    }
    case SH_OCTAGON: {
        float q = clampf(a[0], 0, 0.5f) * ss, u = q / w, v = q / h;
        P(1, u, 0, 1 - u, 0, 1, v, 1, 1 - v, 1 - u, 1, u, 1, 0, 1 - v, 0, v);
        break;
    }
    case SH_PLUS: {
        float q = clampf(a[0], 0, 0.5f) * ss, u = q / w, v = q / h;
        P(1, u, 0, 1 - u, 0, 1 - u, v, 1, v, 1, 1 - v, 1 - u, 1 - v, 1 - u, 1, u, 1, u, 1 - v, 0, 1 - v, 0, v, u, v);
        break;
    }
    case SH_STAR4: star(r, 4, clampf(a[0], 0, 0.5f), 0, 1, 1, 0.5f); break;
    case SH_STAR5: star(r, 5, clampf(a[0], 0, 0.5f), 0, 1.05146f, 1.10557f, 0.55279f); break;
    case SH_STAR8: star(r, 8, clampf(a[0], 0, 0.5f), 0, 1, 1, 0.5f); break;
    case SH_HEART:
        p_move(cx, y + h / 4);
        p_cubic(cx + w * 10 / 48, y - h / 3, cx + w * 49 / 48, y + h / 4, cx, y1);
        p_cubic(cx - w * 49 / 48, y + h / 4, cx - w * 10 / 48, y - h / 3, cx, y + h / 4);
        p_close();
        break;
    case SH_BOLT:
        P(1, 0.392f, 0, 0.595f, 0.281f, 0.513f, 0.321f, 0.764f, 0.557f, 0.687f, 0.594f, 1, 1, 0.464f, 0.688f, 0.563f,
            0.635f, 0.232f, 0.449f, 0.352f, 0.385f, 0, 0.180f);
        break;
    case SH_MOON: {
        float q = clampf(a[0], 0, 0.875f) * w;
        p_move(x1, y);
        ell(x1, cy, w, h / 2, -(float)M_PI / 2, -3 * (float)M_PI / 2);
        ell(x1, cy, w - q, h / 2, (float)M_PI / 2, 3 * (float)M_PI / 2);
        p_close();
        break;
    }
    case SH_CLOUD: {
        static const float C[8][3] = { { 0.20f, 0.42f, 0.20f }, { 0.38f, 0.24f, 0.22f }, { 0.62f, 0.22f, 0.21f },
            { 0.82f, 0.38f, 0.18f }, { 0.84f, 0.64f, 0.16f }, { 0.64f, 0.78f, 0.21f }, { 0.38f, 0.79f, 0.20f },
            { 0.17f, 0.67f, 0.17f } };
        bool first = true;
        for (int i = 0; i < 8; i++) {
            const float *c = C[i], *b = C[(i + 7) % 8], *n = C[(i + 1) % 8];
            float t[2];
            for (int k = 0; k < 2; k++) {
                const float *o = k ? n : b;
                float dx = o[0] - c[0], dy = o[1] - c[1], l = hypotf(dx, dy),
                      m = (l * l + c[2] * c[2] - o[2] * o[2]) / (2 * l), s = sqrtf(MAX(c[2] * c[2] - m * m, 0)),
                      px = dx / l * m, py = dy / l * m;
                t[k] = k ? atan2f(py - dx / l * s, px + dy / l * s) : atan2f(py + dx / l * s, px - dy / l * s);
            }
            while (t[1] < t[0]) t[1] += PI2;
            if (first) p_move(x + (c[0] + cosf(t[0]) * c[2]) * w, y + (c[1] + sinf(t[0]) * c[2]) * h);
            first = false;
            ell(x + c[0] * w, y + c[1] * h, c[2] * w, c[2] * h, t[0], t[1]);
        }
        p_close();
        break;
    }
    case SH_DROP:
        p_move(x, cy);
        ell(cx, cy, w / 2, h / 2, (float)M_PI, 1.5f * (float)M_PI);
        {
            float q = clampf(a[0], 0, 2);
            p_quad(cx + w / 4 * q, y, cx + w / 2 * q, cy - h / 2 * q);
            p_quad(x1, cy - h / 4 * q, x1, cy);
        }
        ell(cx, cy, w / 2, h / 2, 0, (float)M_PI);
        p_close();
        break;
    case SH_RIGHT:
    case SH_LEFT: {
        float t = clampf(a[0], 0, 1) / 2, q = clampf(a[1], 0, w / ss) * ss / w;
        if (sh == SH_RIGHT)
            P(1, 0, 0.5f - t, 1 - q, 0.5f - t, 1 - q, 0, 1, 0.5f, 1 - q, 1, 1 - q, 0.5f + t, 0, 0.5f + t);
        else P(1, 1, 0.5f - t, q, 0.5f - t, q, 0, 0, 0.5f, q, 1, q, 0.5f + t, 1, 0.5f + t);
        break;
    }
    case SH_UP:
    case SH_DOWN: {
        float t = clampf(a[0], 0, 1) / 2, q = clampf(a[1], 0, h / ss) * ss / h;
        if (sh == SH_DOWN)
            P(1, 0.5f - t, 0, 0.5f + t, 0, 0.5f + t, 1 - q, 1, 1 - q, 0.5f, 1, 0, 1 - q, 0.5f - t, 1 - q);
        else P(1, 0.5f - t, 1, 0.5f + t, 1, 0.5f + t, q, 1, q, 0.5f, 0, 0, q, 0.5f - t, q);
        break;
    }
    case SH_BOTH: {
        float t = clampf(a[0], 0, 1) / 2, q = clampf(a[1], 0, w / ss / 2) * ss / w;
        P(1, 0, 0.5f, q, 0, q, 0.5f - t, 1 - q, 0.5f - t, 1 - q, 0, 1, 0.5f, 1 - q, 1, 1 - q, 0.5f + t, q, 0.5f + t, q,
            1);
        break;
    }
    case SH_CHEVRON:
    case SH_HOME: {
        float q = clampf(a[0], 0, w / ss) * ss / w;
        if (sh == SH_HOME) P(1, 0, 0, 1 - q, 0, 1, 0.5f, 1 - q, 1, 0, 1);
        else P(1, 0, 0, 1 - q, 0, 1, 0.5f, 1 - q, 1, 0, 1, q, 0.5f);
        break;
    }
    case SH_BUBBLE:
    case SH_OBUBBLE: {
        float tx = cx + a[0] * w, ty = cy + a[1] * h;
        if (sh == SH_OBUBBLE) {
            float t = atan2f((ty - cy) / h, (tx - cx) / w), d = 0.19f;
            p_move(cx + cosf(t + d) * w / 2, cy + sinf(t + d) * h / 2);
            ell(cx, cy, w / 2, h / 2, t + d, t - d + PI2);
            p_line(tx, ty);
            p_close();
            break;
        }
        float q = clampf(a[2], 0, 0.5f) * ss, dx = (tx - cx) / w, dy = (ty - cy) / h;
        bool side = fabsf(dx) > fabsf(dy);
        float u = (side ? dy : dx) < 0 ? 0.25f : 0.75f, p0 = u - 0.0833f - (u > 0.5f ? 0.0834f : 0), p1 = p0 + 0.25f;
        if (u > 0.5f) {
            p0 = 7 / 12.0f;
            p1 = 10 / 12.0f;
        } else {
            p0 = 2 / 12.0f;
            p1 = 5 / 12.0f;
        }
        p_move(x, y + q);
        corner(x + q, y + q, q, 2);
        if (!side && dy < 0) {
            p_line(x + p0 * w, y);
            p_line(tx, ty);
            p_line(x + p1 * w, y);
        }
        corner(x1 - q, y + q, q, 3);
        if (side && dx > 0) {
            p_line(x1, y + p0 * h);
            p_line(tx, ty);
            p_line(x1, y + p1 * h);
        }
        corner(x1 - q, y1 - q, q, 0);
        if (!side && dy >= 0) {
            p_line(x + p1 * w, y1);
            p_line(tx, ty);
            p_line(x + p0 * w, y1);
        }
        corner(x + q, y1 - q, q, 1);
        if (side && dx <= 0) {
            p_line(x, y + p1 * h);
            p_line(tx, ty);
            p_line(x, y + p0 * h);
        }
        p_close();
        break;
    }
    case SH_CAN: {
        float q = clampf(a[0], 0, 0.5f * h / ss) * ss / 2;
        p_move(x, y + q);
        ell(cx, y + q, w / 2, q, (float)M_PI, PI2);
        ell(cx, y1 - q, w / 2, q, 0, (float)M_PI);
        p_close();
        break;
    }
    case SH_CUBE: {
        float q = clampf(a[0], 0, 1) * ss, u = q / w, v = q / h;
        P(1, 0, v, u, 0, 1, 0, 1, 1 - v, 1 - u, 1, 0, 1);
        break;
    }
    case SH_DONUT: {
        float q = clampf(a[0], 0, 0.5f) * ss;
        p_move(x1, cy);
        ell(cx, cy, w / 2, h / 2, 0, PI2);
        p_close();
        p_move(x1 - q, cy);
        ell(cx, cy, w / 2 - q, h / 2 - q, PI2, 0);
        p_close();
        break;
    }
    case SH_PIE:
    case SH_ARC: {
        float f = a[0] * D, t = a[1] * D;
        while (t <= f) t += PI2;
        if (sh == SH_PIE) {
            p_move(cx, cy);
            p_line(cx + cosf(f) * w / 2, cy + sinf(f) * h / 2);
        } else p_move(cx + cosf(f) * w / 2, cy + sinf(f) * h / 2);
        ell(cx, cy, w / 2, h / 2, f, t);
        if (sh == SH_PIE) p_close();
        break;
    }
    case SH_BLOCKARC: {
        float f = a[0] * D, t = a[1] * D, q = clampf(a[2], 0, 0.5f) * ss;
        while (t <= f) t += PI2;
        p_move(cx + cosf(f) * w / 2, cy + sinf(f) * h / 2);
        ell(cx, cy, w / 2, h / 2, f, t);
        ell(cx, cy, w / 2 - q, h / 2 - q, t, f);
        p_close();
        break;
    }
    case SH_FRAME: {
        float q = clampf(a[0], 0, 0.5f) * ss, u = q / w, v = q / h;
        P(1, 0, 0, 1, 0, 1, 1, 0, 1);
        P(1, u, v, u, 1 - v, 1 - u, 1 - v, 1 - u, v);
        break;
    }
    case SH_FOLD: {
        float q = clampf(a[0], 0, 0.5f) * ss, u = q / w, v = q / h;
        P(1, 0, 0, 1, 0, 1, 1 - v, 1 - u, 1, 0, 1);
        break;
    }
    case SH_WAVE: {
        float q = clampf(a[0], 0, 0.2f) * h, k = q * 10 / 3;
        p_move(x, y + q);
        p_cubic(x + w / 3, y + q - k, x + w * 2 / 3, y + q + k, x1, y + q);
        p_line(x1, y1 - q);
        p_cubic(x + w * 2 / 3, y1 - q + k, x + w / 3, y1 - q - k, x, y1 - q);
        p_close();
        break;
    }
    case SH_PATH:
        if (g) {
            const float *q = g->xy;
            for (int i = 0; i < g->n; i++) switch (g->op[i]) {
                case 'M':
                    p_move(x + q[0] * w, y + q[1] * h);
                    q += 2;
                    break;
                case 'L':
                    if (!i) p_move(x + q[0] * w, y + q[1] * h);
                    else p_line(x + q[0] * w, y + q[1] * h);
                    q += 2;
                    break;
                case 'C':
                    if (!i) p_move(x + q[0] * w, y + q[1] * h);
                    p_cubic(x + q[0] * w, y + q[1] * h, x + q[2] * w, y + q[3] * h, x + q[4] * w, y + q[5] * h);
                    q += 6;
                    break;
                default: p_close();
                }
            break;
        }
        __attribute__((fallthrough));
    default: P(1, 0, 0, 1, 0, 1, 1, 0, 1);
    }
#undef P
}

struct outline {
    struct gpath *g;
    float w, h;
};

static void outline_add(void *arg, char op, const float *xy) {
    struct outline *k = arg;
    float p[6];
    for (int i = 0; i < (op == 'C' ? 6 : op == 'Z' ? 0 : 2); i++) p[i] = xy[i] / (i & 1 ? k->h : k->w);
    path_add(k->g, op, p);
}

struct gpath *shape_outline(const struct obj *o) {
    struct outline k = { path_new(), MAX(o->w, 0.01f), MAX(o->h, 0.01f) };
    p_record(outline_add, &k);
    shape_path(o->shape, R(0, 0, k.w, k.h), o->adj, o->path);
    p_record(NULL, NULL);
    return k.g;
}

struct rect shape_inner(const struct obj *o) {  // where text has room
    struct rect r = R(0, 0, o->w, o->h);
    float w = o->w, h = o->h, ss = MIN(w, h), a = o->adj[0];
    if (o->kind != OB_BOX) return r;
    switch (o->shape) {
    case SH_ELLIPSE:
    case SH_DROP:
    case SH_OBUBBLE:
    case SH_DONUT:
    case SH_CLOUD:
    case SH_PIE: return inset2(r, w * 0.14645f, h * 0.14645f);
    case SH_ROUND:
    case SH_BUBBLE: {
        float q = clampf(o->shape == SH_ROUND ? a : o->adj[2], 0, 0.5f) * ss * 0.29289f;
        return inset2(r, q, q);
    }
    case SH_TRIANGLE: return R(w * clampf(a, 0, 1) / 2, h / 2, w / 2, h / 2);
    case SH_RTRI: return R(w / 12, h * 7 / 12, w / 2, h / 3);
    case SH_DIAMOND: return inset2(r, w / 4, h / 4);
    case SH_PARA:
    case SH_TRAP:
    case SH_HEXAGON: return inset2(r, MIN(w * 0.3f, a * ss * 0.6f), h * 0.08f);
    case SH_PENTAGON: return R(w * 0.16f, h * 0.24f, w * 0.68f, h * 0.76f);
    case SH_OCTAGON: return inset2(r, a * ss / 2, a * ss / 2);
    case SH_STAR4: return inset2(r, w * 0.3f, h * 0.3f);
    case SH_STAR5: return R(w * 0.31f, h * 0.38f, w * 0.38f, h * 0.39f);
    case SH_STAR8: return inset2(r, w * 0.2f, h * 0.2f);
    case SH_HEART: return R(w / 6, h / 4, w * 2 / 3, h * 5 / 12);
    case SH_RIGHT: return R(0, h * (0.5f - a / 2), w - ss * o->adj[1] * (1 - a), h * a);
    case SH_LEFT: {
        float q = ss * o->adj[1] * (1 - a);
        return R(q, h * (0.5f - a / 2), w - q, h * a);
    }
    case SH_DOWN: return R(w * (0.5f - a / 2), 0, w * a, h - ss * o->adj[1] * (1 - a));
    case SH_UP: {
        float q = ss * o->adj[1] * (1 - a);
        return R(w * (0.5f - a / 2), q, w * a, h - q);
    }
    case SH_BOTH: return inset2(r, ss * o->adj[1] * (1 - a), h * (0.5f - a / 2));
    case SH_CHEVRON: {
        float q = MIN(a * ss, w * 0.45f);
        return R(q, 0, w - 2 * q, h);
    }
    case SH_HOME: return R(0, 0, w - MIN(a * ss / 2, w * 0.4f), h);
    case SH_CAN: return R(0, a * ss, w, h - a * ss * 1.5f);
    case SH_CUBE: return R(0, a * ss, w - a * ss, h - a * ss);
    case SH_FRAME: return inset2(r, a * ss, a * ss);
    case SH_FOLD: return R(0, 0, w, h - a * ss);
    case SH_WAVE: return inset2(r, 0, h * a * 2);
    }
    return r;
}

// The yellow handle that changes the form of a shape: one place that sets one or two adjustments.
bool shape_knob(const struct obj *o, float *x, float *y) {
    float w = o->w, h = o->h, ss = MIN(w, h), a = o->adj[0], b = o->adj[1];
    if (o->kind != OB_BOX) return false;
    switch (o->shape) {
    case SH_ROUND:
    case SH_ROUND2:
    case SH_PARA:
    case SH_TRAP:
    case SH_HEXAGON:
    case SH_OCTAGON:
    case SH_PLUS:
        *x = clampf(a * ss, 0, w);
        *y = 0;
        return true;
    case SH_TRIANGLE:
        *x = a * w;
        *y = 0;
        return true;
    case SH_FRAME:
        *x = a * ss;
        *y = a * ss;
        return true;
    case SH_DONUT:
        *x = a * ss;
        *y = h / 2;
        return true;
    case SH_STAR4:
    case SH_STAR8: {
        float t = -(float)M_PI / 2 + (float)M_PI / (o->shape == SH_STAR4 ? 4 : 8);
        *x = w / 2 + cosf(t) * a * w;
        *y = h / 2 + sinf(t) * a * h;
        return true;
    }
    case SH_STAR5: {
        float t = -(float)M_PI / 2 + (float)M_PI / 5;
        *x = w / 2 + cosf(t) * a * w * 1.05146f;
        *y = h * 0.55279f + sinf(t) * a * h * 1.10557f;
        return true;
    }
    case SH_RIGHT:
        *x = w - b * ss;
        *y = h * (0.5f - a / 2);
        return true;
    case SH_LEFT:
    case SH_BOTH:
        *x = b * ss;
        *y = h * (0.5f - a / 2);
        return true;
    case SH_UP:
        *x = w * (0.5f - a / 2);
        *y = b * ss;
        return true;
    case SH_DOWN:
        *x = w * (0.5f - a / 2);
        *y = h - b * ss;
        return true;
    case SH_CHEVRON:
    case SH_HOME:
        *x = w - a * ss;
        *y = 0;
        return true;
    case SH_BUBBLE:
    case SH_OBUBBLE:
        *x = w / 2 + a * w;
        *y = h / 2 + b * h;
        return true;
    case SH_CAN:
        *x = w / 2;
        *y = a * ss;
        return true;
    case SH_CUBE:
        *x = 0;
        *y = a * ss;
        return true;
    case SH_MOON:
        *x = a * w;
        *y = h / 2;
        return true;
    case SH_FOLD:
        *x = w - a * ss;
        *y = h;
        return true;
    case SH_WAVE:
        *x = 0;
        *y = a * h;
        return true;
    }
    return false;
}

void shape_knob_to(struct obj *o, float x, float y) {
    float w = o->w, h = o->h, ss = MAX(MIN(w, h), 1), *a = o->adj;
    switch (o->shape) {
    case SH_ROUND:
    case SH_ROUND2:
    case SH_OCTAGON:
    case SH_PLUS: a[0] = clampf(x / ss, 0, 0.5f); break;
    case SH_PARA: a[0] = clampf(x / ss, 0, w / ss); break;
    case SH_TRAP:
    case SH_HEXAGON: a[0] = clampf(x / ss, 0, w / ss / 2); break;
    case SH_TRIANGLE: a[0] = clampf(x / w, 0, 1); break;
    case SH_FRAME:
    case SH_DONUT: a[0] = clampf(x / ss, 0.01f, 0.5f); break;
    case SH_STAR4:
    case SH_STAR5:
    case SH_STAR8:
        a[0] = clampf(hypotf((x - w / 2) / w, (y - h * (o->shape == SH_STAR5 ? 0.55279f : 0.5f)) / h) /
                (o->shape == SH_STAR5 ? 1.08f : 1),
            0.02f, 0.5f);
        break;
    case SH_RIGHT:
        a[1] = clampf((w - x) / ss, 0, w / ss);
        a[0] = clampf(1 - 2 * y / h, 0.02f, 1);
        break;
    case SH_LEFT:
        a[1] = clampf(x / ss, 0, w / ss);
        a[0] = clampf(1 - 2 * y / h, 0.02f, 1);
        break;
    case SH_BOTH:
        a[1] = clampf(x / ss, 0, w / ss / 2);
        a[0] = clampf(1 - 2 * y / h, 0.02f, 1);
        break;
    case SH_UP:
        a[0] = clampf(1 - 2 * x / w, 0.02f, 1);
        a[1] = clampf(y / ss, 0, h / ss);
        break;
    case SH_DOWN:
        a[0] = clampf(1 - 2 * x / w, 0.02f, 1);
        a[1] = clampf((h - y) / ss, 0, h / ss);
        break;
    case SH_CHEVRON:
    case SH_HOME: a[0] = clampf((w - x) / ss, 0, w / ss); break;
    case SH_BUBBLE:
    case SH_OBUBBLE:
        a[0] = clampf(x / w - 0.5f, -4, 4);
        a[1] = clampf(y / h - 0.5f, -4, 4);
        break;
    case SH_CAN: a[0] = clampf(y / ss, 0, h / ss / 2); break;
    case SH_CUBE: a[0] = clampf(y / ss, 0, 1); break;
    case SH_MOON: a[0] = clampf(x / w, 0, 0.875f); break;
    case SH_FOLD: a[0] = clampf((w - x) / ss, 0, 0.5f); break;
    case SH_WAVE: a[0] = clampf(y / h, 0, 0.2f); break;
    }
}

void line_ends(const struct obj *o, float *p) {
    p[0] = o->mx ? o->x + o->w : o->x;
    p[1] = o->my ? o->y + o->h : o->y;
    p[2] = o->mx ? o->x : o->x + o->w;
    p[3] = o->my ? o->y : o->y + o->h;
}

void line_set(struct obj *o, const float *p) {
    o->mx = p[2] < p[0];
    o->my = p[3] < p[1];
    o->x = MIN(p[0], p[2]);
    o->y = MIN(p[1], p[3]);
    o->w = fabsf(p[2] - p[0]);
    o->h = fabsf(p[3] - p[1]);
}
