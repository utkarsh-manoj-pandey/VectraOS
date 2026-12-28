// SPDX-License-Identifier: GPL-3.0-or-later
// Colours of PDF files, see pdfpaint.h: functions, colour spaces, shadings
#include "pdfpaint.h"

// ---- functions
// ----------------------------------------------------------------------------------------------------------
enum {
    X_NUM,
    X_IF,
    X_IFELSE,
    X_JUMP,
    X_ABS,
    X_ADD,
    X_ATAN,
    X_CEILING,
    X_COS,
    X_CVI,
    X_CVR,
    X_DIV,
    X_EXP,
    X_FLOOR,
    X_IDIV,
    X_LN,
    X_LOG,
    X_MOD,
    X_MUL,
    X_NEG,
    X_ROUND,
    X_SIN,
    X_SQRT,
    X_SUB,
    X_TRUNCATE,
    X_AND,
    X_BITSHIFT,
    X_EQ,
    X_FALSE,
    X_GE,
    X_GT,
    X_LE,
    X_LT,
    X_NE,
    X_NOT,
    X_OR,
    X_TRUE,
    X_XOR,
    X_COPY,
    X_DUP,
    X_EXCH,
    X_INDEX,
    X_POP,
    X_ROLL
};
static const char *const WORDS[] = { "", "if", "ifelse", "", "abs", "add", "atan", "ceiling", "cos", "cvi", "cvr",
    "div", "exp", "floor", "idiv", "ln", "log", "mod", "mul", "neg", "round", "sin", "sqrt", "sub", "truncate", "and",
    "bitshift", "eq", "false", "ge", "gt", "le", "lt", "ne", "not", "or", "true", "xor", "copy", "dup", "exch", "index",
    "pop", "roll" };

struct psop {
    int op, to;  // X_IF: skip to "to" when false, X_JUMP: go to "to"
    double v;
};

struct pscan {
    const u8 *p, *e;
    struct psop *o;
    int n, c;
};

static int ps_put(struct pscan *s, int op, double v) {
    if (s->n == s->c) {
        s->c = s->c ? s->c * 2 : 32;
        s->o = realloc(s->o, s->c * sizeof(*s->o));
        if (!s->o) abort();
    }
    s->o[s->n] = (struct psop){ op, 0, v };
    return s->n++;
}

static bool ps_word(struct pscan *s, char *w, int n) {
    for (;;) {
        while (s->p < s->e && (*s->p <= ' ')) s->p++;
        if (s->p < s->e && *s->p == '%')
            while (s->p < s->e && *s->p != '\n' && *s->p != '\r') s->p++;
        else break;
    }
    int k = 0;
    if (s->p >= s->e) return false;
    if (*s->p == '{' || *s->p == '}') return w[0] = *s->p++, w[1] = 0, true;
    while (s->p < s->e && *s->p > ' ' && *s->p != '{' && *s->p != '}' && *s->p != '%') {
        if (k < n - 1) w[k++] = *s->p;
        s->p++;
    }
    return w[k] = 0, true;
}

static bool ps_block(struct pscan *s, int deep) {  // up to the closing brace
    char w[32];
    int from[2] = { -1, -1 }, to[2] = { 0 };  // the last two blocks: where the jump in front of them is
    if (deep > 30) return false;
    while (ps_word(s, w, sizeof(w))) {
        if (*w == '}') return true;
        if (*w == '{') {
            from[0] = from[1], to[0] = to[1];
            from[1] = ps_put(s, X_IF, 0);
            if (!ps_block(s, deep + 1)) return false;
            to[1] = ps_put(s, X_JUMP, 0);
            s->o[to[1]].to = s->n;
            continue;
        }
        if (isdigit((u8)*w) || *w == '-' || *w == '.' || *w == '+') {
            ps_put(s, X_NUM, strtod(w, NULL));
            continue;
        }
        int k = 1;
        while (k < (int)LEN(WORDS) && strcmp(WORDS[k], w)) k++;
        if (k == LEN(WORDS)) return false;
        if (k == X_IF) {
            if (from[1] < 0) return false;
            s->o[from[1]].to = to[1];
            from[1] = -1;
        } else if (k == X_IFELSE) {  // the second block belongs to "false": the jump behind the first one leads over it
            if (from[0] < 0 || from[1] < 0) return false;
            s->o[from[0]].to = from[1];
            s->o[from[1]].op = X_NUM + 100;  // the start of the second block does nothing
            s->o[to[0]].to = to[1];
            from[0] = from[1] = -1;
        } else ps_put(s, k, 0);
    }
    return false;
}

static void ps_run(const struct func *f, const float *in, float *out) {
    double v[110];
    bool b[110];
    int n = 0, left = 100000;
    for (int i = 0; i < f->m; i++) v[n] = in[i], b[n++] = false;
#define NEED(k) \
    if (n < (k)) goto end
#define ROOM \
    if (n >= 100) goto end
    for (int pc = 0; pc < f->ncode && left-- > 0; pc++) {
        const struct psop *o = &f->code[pc];
        double x;
        int i, k;
        switch (o->op) {
        case X_NUM:
            ROOM;
            v[n] = o->v, b[n++] = false;
            break;
        case X_IF:
            NEED(1);
            if (!v[--n]) pc = o->to;
            break;
        case X_JUMP: pc = o->to - 1; break;
        case X_ABS:
            NEED(1);
            v[n - 1] = fabs(v[n - 1]);
            break;
        case X_ADD:
            NEED(2);
            n--, v[n - 1] += v[n];
            break;
        case X_SUB:
            NEED(2);
            n--, v[n - 1] -= v[n];
            break;
        case X_MUL:
            NEED(2);
            n--, v[n - 1] *= v[n];
            break;
        case X_DIV:
            NEED(2);
            n--, v[n - 1] = v[n] ? v[n - 1] / v[n] : 0;
            break;
        case X_ATAN:
            NEED(2);
            n--;
            x = atan2(v[n - 1], v[n]) * 180 / M_PI;
            v[n - 1] = x < 0 ? x + 360 : x;
            break;
        case X_CEILING:
            NEED(1);
            v[n - 1] = ceil(v[n - 1]);
            break;
        case X_FLOOR:
            NEED(1);
            v[n - 1] = floor(v[n - 1]);
            break;
        case X_ROUND:
            NEED(1);
            v[n - 1] = floor(v[n - 1] + .5);
            break;
        case X_TRUNCATE:
        case X_CVI:
            NEED(1);
            v[n - 1] = trunc(v[n - 1]);
            break;
        case X_CVR: break;
        case X_COS:
            NEED(1);
            v[n - 1] = cos(v[n - 1] * M_PI / 180);
            break;
        case X_SIN:
            NEED(1);
            v[n - 1] = sin(v[n - 1] * M_PI / 180);
            break;
        case X_EXP:
            NEED(2);
            n--;
            x = pow(v[n - 1], v[n]);
            v[n - 1] = isfinite(x) ? x : 0;
            break;
        case X_LN:
            NEED(1);
            v[n - 1] = v[n - 1] > 0 ? log(v[n - 1]) : 0;
            break;
        case X_LOG:
            NEED(1);
            v[n - 1] = v[n - 1] > 0 ? log10(v[n - 1]) : 0;
            break;
        case X_SQRT:
            NEED(1);
            v[n - 1] = v[n - 1] > 0 ? sqrt(v[n - 1]) : 0;
            break;
        case X_NEG:
            NEED(1);
            v[n - 1] = -v[n - 1];
            break;
        case X_IDIV:
            NEED(2);
            n--;
            v[n - 1] = trunc(v[n]) ? trunc(trunc(v[n - 1]) / trunc(v[n])) : 0;
            break;
        case X_MOD:
            NEED(2);
            n--;
            v[n - 1] = trunc(v[n]) ? fmod(trunc(v[n - 1]), trunc(v[n])) : 0;
            break;
#define BITS(e)                                                                         \
    NEED(2);                                                                            \
    n--;                                                                                \
    {                                                                                   \
        i64 p = (i64)clampf(v[n - 1], -2e9f, 2e9f), q = (i64)clampf(v[n], -2e9f, 2e9f); \
        v[n - 1] = (double)(i32)(e);                                                    \
    }                                                                                   \
    break
        case X_AND: BITS(p & q);
        case X_OR: BITS(p | q);
        case X_XOR: BITS(p ^ q);
        case X_BITSHIFT: BITS(q > 31 || q < -31 ? 0 : q >= 0 ? (i64)((u32)p << q) : (i64)((u32)p >> -q));
#undef BITS
        case X_NOT:
            NEED(1);
            v[n - 1] = b[n - 1] ? !v[n - 1] : (double)~(i32)clampf(v[n - 1], -2e9f, 2e9f);
            break;
#define TEST(e)                                  \
    NEED(2);                                     \
    n--;                                         \
    v[n - 1] = v[n - 1] e v[n], b[n - 1] = true; \
    break
        case X_EQ: TEST(==);
        case X_NE: TEST(!=);
        case X_GE: TEST(>=);
        case X_GT: TEST(>);
        case X_LE: TEST(<=);
        case X_LT: TEST(<);
#undef TEST
        case X_TRUE:
        case X_FALSE:
            ROOM;
            v[n] = o->op == X_TRUE, b[n++] = true;
            break;
        case X_COPY:
            NEED(1);
            k = v[--n];
            if (k < 0 || k > n || n + k > 100) goto end;
            for (i = 0; i < k; i++) v[n] = v[n - k], b[n] = b[n - k], n++;
            break;
        case X_DUP:
            NEED(1);
            ROOM;
            v[n] = v[n - 1], b[n] = b[n - 1], n++;
            break;
        case X_EXCH: {
            NEED(2);
            bool t = b[n - 1];
            x = v[n - 1], v[n - 1] = v[n - 2], v[n - 2] = x, b[n - 1] = b[n - 2], b[n - 2] = t;
            break;
        }
        case X_INDEX:
            NEED(1);
            k = v[n - 1];
            if (k < 0 || k + 2 > n) goto end;
            v[n - 1] = v[n - 2 - k], b[n - 1] = b[n - 2 - k];
            break;
        case X_POP:
            NEED(1);
            n--;
            break;
        case X_ROLL: {
            NEED(2);
            int j = v[--n];
            k = v[--n];
            if (k <= 0) break;
            if (k > n) goto end;
            double t[110];
            bool tb[110];
            j = (j % k + k) % k;
            for (i = 0; i < k; i++) t[(i + j) % k] = v[n - k + i], tb[(i + j) % k] = b[n - k + i];
            for (i = 0; i < k; i++) v[n - k + i] = t[i], b[n - k + i] = tb[i];
            break;
        }
        }
    }
end:
    for (int i = 0; i < f->n; i++) {
        int k = n - f->n + i;
        out[i] = k >= 0 && isfinite(v[k]) ? v[k] : 0;
    }
#undef NEED
#undef ROOM
}

static float sample(const struct func *f, size_t i) {  // 0 .. 1
    size_t bit = i * f->bps, at = bit >> 3;
    if (at + (f->bps + 7) / 8 > f->len) return 0;
    const u8 *p = f->data + at;
    switch (f->bps) {
    case 8: return p[0] / 255.f;
    case 16: return (p[0] << 8 | p[1]) / 65535.f;
    case 24: return (p[0] << 16 | p[1] << 8 | p[2]) / 16777215.f;
    case 32: return ((u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]) / 4294967295.f;
    case 12: return (bit & 4 ? (p[0] & 15) << 8 | p[1] : p[0] << 4 | p[1] >> 4) / 4095.f;
    default: return (p[0] >> (8 - f->bps - (bit & 7)) & ((1 << f->bps) - 1)) / (float)((1 << f->bps) - 1);
    }
}

static void fn_table(const struct func *f, const float *in, float *out) {
    int lo[FN_IN];
    float fr[FN_IN];
    size_t step[FN_IN], s = f->n;
    for (int i = 0; i < f->m; i++) {
        float d0 = f->dom[i * 2], d1 = f->dom[i * 2 + 1], x = clampf(in[i], d0, d1);
        x = d1 != d0 ? f->enc[i * 2] + (x - d0) * (f->enc[i * 2 + 1] - f->enc[i * 2]) / (d1 - d0) : f->enc[i * 2];
        x = clampf(x, 0, f->size[i] - 1);
        lo[i] = MIN((int)x, MAX(f->size[i] - 2, 0)), fr[i] = x - lo[i];
        step[i] = s, s *= f->size[i];
    }
    for (int k = 0; k < f->n; k++) out[k] = 0;
    for (int c = 0; c < 1 << f->m; c++) {
        float w = 1;
        size_t at = 0;
        for (int i = 0; i < f->m; i++) {
            bool up = c >> i & 1;
            w *= up ? fr[i] : 1 - fr[i];
            at += step[i] * MIN(lo[i] + up, f->size[i] - 1);
        }
        if (w == 0) continue;
        for (int k = 0; k < f->n; k++) out[k] += w * sample(f, at + k);
    }
    for (int k = 0; k < f->n; k++) out[k] = f->dec[k * 2] + out[k] * (f->dec[k * 2 + 1] - f->dec[k * 2]);
}

void fn_eval(const struct func *f, const float *in, float *out) {
    float v[FN_IN];
    for (int i = 0; i < f->m; i++) v[i] = clampf(isfinite(in[i]) ? in[i] : 0, f->dom[i * 2], f->dom[i * 2 + 1]);
    if (f->type == 0) fn_table(f, v, out);
    else if (f->type == 2) {
        float x = f->ex == 1 ? v[0] : v[0] <= 0 ? f->ex > 0 ? 0 : 1 : powf(v[0], f->ex);
        for (int i = 0; i < f->n; i++) out[i] = f->c0[i] + x * (f->c1[i] - f->c0[i]);
    } else if (f->type == 3) {
        int i = 0;
        while (i < f->k - 1 && v[0] >= f->bounds[i]) i++;
        float lo = i ? f->bounds[i - 1] : f->dom[0], hi = i < f->k - 1 ? f->bounds[i] : f->dom[1], e0 = f->enc3[i * 2],
              e1 = f->enc3[i * 2 + 1];
        float x = hi != lo ? e0 + (v[0] - lo) * (e1 - e0) / (hi - lo) : e0;
        fn_eval(f->sub[i], &x, out);
    } else ps_run(f, v, out);
    if (f->ranged)
        for (int i = 0; i < f->n; i++) out[i] = clampf(out[i], f->rng[i * 2], f->rng[i * 2 + 1]);
}

struct func *fn_load(struct pdfin *d, struct mem *m, const struct obj *o, int deep) {
    if ((o->t != O_DICT && o->t != O_STREAM) || deep > 8) return NULL;
    struct func *f = mem_get(m, sizeof(*f));
    memset(f, 0, sizeof(*f));
    f->type = pd_int(pd_get(d, o, "FunctionType"), -1);
    f->m = pd_floats(d, pd_get(d, o, "Domain"), f->dom, 2 * FN_IN) / 2;
    f->n = pd_floats(d, pd_get(d, o, "Range"), f->rng, 2 * FN_OUT) / 2;
    f->ranged = f->n > 0;
    if (!f->m) f->m = 1, f->dom[1] = 1;
    if (f->type == 0) {
        const struct obj *s = pd_get(d, o, "Size");
        double all = f->n;
        for (int i = 0; i < f->m; i++) {
            f->size[i] = CLAMP(pd_int(s->t == O_NUM ? s : pd_at(d, s, i), 1), 1, 100000);
            f->enc[i * 2] = 0, f->enc[i * 2 + 1] = f->size[i] - 1;
            all *= f->size[i];
        }
        pd_floats(d, pd_get(d, o, "Encode"), f->enc, 2 * f->m);
        memcpy(f->dec, f->rng, sizeof(f->dec));
        pd_floats(d, pd_get(d, o, "Decode"), f->dec, 2 * f->n);
        f->bps = pd_int(pd_get(d, o, "BitsPerSample"), 8);
        if (!f->n || all > 5e7 ||
            (f->bps != 1 && f->bps != 2 && f->bps != 4 && f->bps != 8 && f->bps != 12 && f->bps != 16 && f->bps != 24 &&
                f->bps != 32))
            return NULL;
        size_t n;
        u8 *b = pd_bytes(d, o, &n, (size_t)(all * f->bps / 8) + 8);
        if (!b) return NULL;
        f->data = mem_get(m, n + 1), f->len = n;
        memcpy(f->data, b, n);
        free(b);
    } else if (f->type == 2) {
        int a = pd_floats(d, pd_get(d, o, "C0"), f->c0, FN_OUT), b = pd_floats(d, pd_get(d, o, "C1"), f->c1, FN_OUT);
        if (!b) f->c1[0] = 1, b = 1;
        if (!f->n || f->n > MAX(a, b)) f->n = MAX(1, MAX(a, b)), f->ranged = f->ranged && f->n == MAX(a, b);
        f->ex = pd_num(pd_get(d, o, "N"), 1);
        f->m = 1;
    } else if (f->type == 3) {
        const struct obj *s = pd_get(d, o, "Functions");
        f->k = s->t == O_ARR ? MIN(s->n, 1000) : 0;
        f->m = 1;
        if (!f->k) return NULL;
        f->sub = mem_get(m, f->k * sizeof(*f->sub)), f->bounds = mem_get(m, f->k * sizeof(float)),
        f->enc3 = mem_get(m, f->k * 2 * sizeof(float));
        for (int i = 0; i < f->k; i++) {
            if (!(f->sub[i] = fn_load(d, m, pd_at(d, s, i), deep + 1)) || f->sub[i]->m != 1) return NULL;
            f->bounds[i] = f->dom[1], f->enc3[i * 2] = 0, f->enc3[i * 2 + 1] = 1;
            if (!i || f->sub[i]->n < f->n) f->n = f->sub[i]->n;
        }
        pd_floats(d, pd_get(d, o, "Bounds"), f->bounds, f->k - 1);
        pd_floats(d, pd_get(d, o, "Encode"), f->enc3, f->k * 2);
    } else if (f->type == 4) {
        size_t n;
        u8 *b = pd_bytes(d, o, &n, 1 << 20);
        struct pscan s = { b, b + n, NULL, 0, 0 };
        char w[32];
        bool ok = b && f->n && ps_word(&s, w, sizeof(w)) && *w == '{' && ps_block(&s, 0);
        if (ok)
            f->ncode = s.n, f->code = mem_get(m, (s.n + 1) * sizeof(*s.o)), memcpy(f->code, s.o, s.n * sizeof(*s.o));
        free(b), free(s.o);
        if (!ok) return NULL;
    } else return NULL;
    return f;
}

// ---- colour spaces
// ------------------------------------------------------------------------------------------------------
static struct cspace PLAIN[3] = { { .kind = CS_GRAY, .n = 1 }, { .kind = CS_RGB, .n = 3 },
    { .kind = CS_CMYK, .n = 4 } };
struct cspace *cs_plain(int n) { return &PLAIN[n == 1 ? 0 : n == 4 ? 2 : 1]; }

static inline u32 rgb8(float r, float g, float b) {
    return (u32)(clampf(r, 0, 1) * 255 + .5f) << 16 | (u32)(clampf(g, 0, 1) * 255 + .5f) << 8 |
        (u32)(clampf(b, 0, 1) * 255 + .5f);
}

u32 cmyk_rgb(float c, float m, float y, float k) {
    // what the sixteen mixtures of printers' inks look like on paper; everything else lies between them
    static const u32 INK[16] = { 0xFFFFFF, 0x231F20, 0xFFF200, 0x1C1A00, 0xEC008C, 0x240000, 0xED1C24, 0x220000,
        0x00ADEF, 0x000F24, 0x00A650, 0x001300, 0x2E3192, 0x000002, 0x363639, 0x000000 };
    c = clampf(c, 0, 1), m = clampf(m, 0, 1), y = clampf(y, 0, 1), k = clampf(k, 0, 1);
    float r = 0, g = 0, b = 0;
    for (int i = 0; i < 16; i++) {
        float w = (i & 8 ? c : 1 - c) * (i & 4 ? m : 1 - m) * (i & 2 ? y : 1 - y) * (i & 1 ? k : 1 - k);
        if (w == 0) continue;
        r += w * (INK[i] >> 16), g += w * (INK[i] >> 8 & 255), b += w * (INK[i] & 255);
    }
    return (u32)(r + .5f) << 16 | (u32)(g + .5f) << 8 | (u32)(b + .5f);
}

static u32 lab_rgb(const struct cspace *cs, const float *v) {
    float m = (clampf(v[0], 0, 100) + 16) / 116, l = m + clampf(v[1], cs->range[0], cs->range[1]) / 500,
          n = m - clampf(v[2], cs->range[2], cs->range[3]) / 200;
#define G(t) ((t) >= 6.f / 29 ? (t) * (t) * (t) : 108.f / 841 * ((t) - 4.f / 29))
    float x = cs->white[0] * G(l), y = cs->white[1] * G(m), z = cs->white[2] * G(n), c[3];
#undef G
    if (cs->white[2] < 1)
        c[0] = 3.1339f * x - 1.6169f * y - .4906f * z, c[1] = -.9785f * x + 1.9160f * y + .0333f * z,
        c[2] = .0720f * x - .2290f * y + 1.4057f * z;
    else
        c[0] = 3.2406f * x - 1.5372f * y - .4986f * z, c[1] = -.9689f * x + 1.8758f * y + .0415f * z,
        c[2] = .0557f * x - .2040f * y + 1.0570f * z;
    for (int i = 0; i < 3; i++) {
        float t = clampf(c[i], 0, 1);
        c[i] = t <= .0031308f ? 12.92f * t : 1.055f * powf(t, 1 / 2.4f) - .055f;
    }
    return rgb8(c[0], c[1], c[2]);
}

static u32 cal_rgb(const struct cspace *cs, const float *v) {
    static const float D65[3] = { .9505f, 1, 1.089f };
    float a[3], x[3], c[3];
    for (int i = 0; i < 3; i++) a[i] = powf(clampf(v[cs->n == 3 ? i : 0], 0, 1), cs->gamma[i]);
    for (int i = 0; i < 3; i++) {
        x[i] = cs->n == 3 ? cs->xyz[i] * a[0] + cs->xyz[3 + i] * a[1] + cs->xyz[6 + i] * a[2] : cs->white[i] * a[0];
        x[i] *= D65[i] / cs->white[i];  // white stays white
    }
    c[0] = 3.2406f * x[0] - 1.5372f * x[1] - .4986f * x[2], c[1] = -.9689f * x[0] + 1.8758f * x[1] + .0415f * x[2];
    c[2] = .0557f * x[0] - .2040f * x[1] + 1.0570f * x[2];
    for (int i = 0; i < 3; i++) {
        float t = clampf(c[i], 0, 1);
        c[i] = t <= .0031308f ? 12.92f * t : 1.055f * powf(t, 1 / 2.4f) - .055f;
    }
    return rgb8(c[0], c[1], c[2]);
}

u32 cs_rgb(const struct cspace *cs, const float *v) {
    float o[FN_OUT];
    switch (cs->kind) {
    case CS_GRAY: return rgb8(v[0], v[0], v[0]);
    case CS_RGB: return rgb8(v[0], v[1], v[2]);
    case CS_CMYK: return cmyk_rgb(v[0], v[1], v[2], v[3]);
    case CS_LAB: return lab_rgb(cs, v);
    case CS_CAL: return cal_rgb(cs, v);
    case CS_INDEX: {
        int i = CLAMP((int)(v[0] + .5f), 0, cs->hi);
        return cs->pal[i * 3] << 16 | cs->pal[i * 3 + 1] << 8 | cs->pal[i * 3 + 2];
    }
    case CS_TINT:
        if (!cs->fn) return rgb8(1 - v[0], 1 - v[0], 1 - v[0]);
        memset(o, 0, sizeof(o));
        fn_eval(cs->fn, v, o);
        return cs_rgb(cs->base, o);
    }
    return 0;
}

void cs_first(const struct cspace *cs, float *v) {
    memset(v, 0, FN_OUT * sizeof(float));
    if (cs->kind == CS_CMYK) v[3] = 1;
    if (cs->kind == CS_TINT)
        for (int i = 0; i < cs->n; i++) v[i] = 1;
    if (cs->kind == CS_LAB) v[1] = clampf(0, cs->range[0], cs->range[1]), v[2] = clampf(0, cs->range[2], cs->range[3]);
}

struct cspace *cs_load(
    struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *raw, const struct obj *res, int deep) {
    const struct obj *o = pd_real(d, raw);
    if (deep > 8) return NULL;
    if (o->t == O_NAME) {
        const char *s = o->s;
        if (!strcmp(s, "DeviceGray") || !strcmp(s, "G") || !strcmp(s, "CalGray")) return cs_plain(1);
        if (!strcmp(s, "DeviceRGB") || !strcmp(s, "RGB") || !strcmp(s, "CalRGB")) return cs_plain(3);
        if (!strcmp(s, "DeviceCMYK") || !strcmp(s, "CMYK") || !strcmp(s, "CalCMYK")) return cs_plain(4);
        if (!strcmp(s, "Pattern")) {
            static struct cspace p = { .kind = CS_PATTERN };
            return &p;
        }
        const struct obj *r = pd_get(d, pd_get(d, res, "ColorSpace"), s);
        return r->t == O_NULL || pd_is(r, s) ? NULL : cs_load(d, m, cache, r, res, deep + 1);
    }
    if (o->t == O_STREAM) {  // the profile alone
        int n = pd_int(pd_get(d, o, "N"), 3);
        return cs_plain(n);
    }
    if (o->t != O_ARR || !o->n) return NULL;
    for (struct cspace *c = *cache; c; c = c->next)
        if (c->key == o->a) return c;
    const char *s = pd_name(pd_at(d, o, 0));
    const struct obj *a = pd_at(d, o, 1);
    if (o->n == 1) return cs_load(d, m, cache, &o->a[0], res, deep + 1);
    struct cspace *c = mem_get(m, sizeof(*c));
    memset(c, 0, sizeof(*c));
    c->key = o->a;
    if (!strcmp(s, "CalGray") || !strcmp(s, "CalRGB")) {
        const struct obj *g = pd_get(d, a, "Gamma");
        c->n = s[3] == 'G' ? 1 : 3, c->kind = CS_CAL;
        c->gamma[0] = c->gamma[1] = c->gamma[2] = pd_num(g, 1);
        c->xyz[0] = c->xyz[4] = c->xyz[8] = 1;
        pd_floats(d, g, c->gamma, 3), pd_floats(d, pd_get(d, a, "Matrix"), c->xyz, 9);
        bool white = pd_floats(d, pd_get(d, a, "WhitePoint"), c->white, 3) == 3 && c->white[0] > .1f &&
            c->white[1] > .1f && c->white[2] > .1f;
        // what every screen does anyway: no need to calculate
        bool usual = !white || c->n == 1;
        for (int i = 0; i < c->n; i++) usual &= c->gamma[i] > 1.7f && c->gamma[i] < 2.5f;
        if (c->n == 3 && white && c->gamma[0] > 1.7f && c->gamma[0] < 2.5f) {
            static const float SRGB[9] = { .4124f, .2126f, .0193f, .3576f, .7152f, .1192f, .1805f, .0722f, .9505f };
            float off = 0;
            for (int i = 0; i < 9; i++)
                off = MAX(off, fabsf(c->xyz[i] - SRGB[i] * (i % 3 == 2 && c->white[2] < .9f ? .76f : 1)));
            usual = off < .06f;
        }
        if (usual || !white) return cs_plain(c->n);
        c->next = *cache, *cache = c;
        return c;
    }
    if (!strcmp(s, "ICCBased")) {
        int n = pd_int(pd_get(d, a, "N"), 0);
        const struct obj *alt = pd_get(d, a, "Alternate");
        struct cspace *b = alt->t == O_ARR || (alt->t == O_NAME && n != 1 && n != 3 && n != 4)
            ? cs_load(d, m, cache, alt, res, deep + 1)
            : NULL;
        if (b && b->kind == CS_LAB && b->n == n) return b;
        return n == 1 || n == 3 || n == 4 ? cs_plain(n) : b;
    }
    if (!strcmp(s, "Lab")) {
        c->kind = CS_LAB, c->n = 3;
        c->range[0] = c->range[2] = -100, c->range[1] = c->range[3] = 100;
        if (pd_floats(d, pd_get(d, a, "WhitePoint"), c->white, 3) < 3)
            c->white[0] = .9505f, c->white[1] = 1, c->white[2] = 1.089f;
        pd_floats(d, pd_get(d, a, "Range"), c->range, 4);
    } else if (!strcmp(s, "Indexed") || !strcmp(s, "I")) {
        c->kind = CS_INDEX, c->n = 1;
        c->base = cs_load(d, m, cache, a, res, deep + 1);
        c->hi = CLAMP(pd_int(pd_at(d, o, 2), 0), 0, 255);
        if (!c->base || c->base->kind == CS_PATTERN || c->base->kind == CS_INDEX) return NULL;
        const struct obj *t = pd_at(d, o, 3);
        size_t n = 0;
        u8 *b = t->t == O_STREAM ? pd_bytes(d, t, &n, 65536) : NULL;
        const u8 *p = b ? b : t->t == O_STR ? (n = t->n, (const u8 *)t->s) : NULL;
        c->pal = mem_get(m, (c->hi + 1) * 3);
        for (int i = 0; i <= c->hi; i++) {
            float v[FN_OUT] = { 0 };
            for (int k = 0; k < c->base->n; k++) {
                float x = (size_t)i * c->base->n + k < n ? p[i * c->base->n + k] / 255.f : 0;
                if (c->base->kind == CS_LAB)
                    x = k ? c->base->range[k * 2 - 2] + x * (c->base->range[k * 2 - 1] - c->base->range[k * 2 - 2])
                          : x * 100;
                v[k] = x;
            }
            u32 q = cs_rgb(c->base, v);
            c->pal[i * 3] = q >> 16, c->pal[i * 3 + 1] = q >> 8, c->pal[i * 3 + 2] = q;
        }
        free(b);
    } else if (!strcmp(s, "Separation") || !strcmp(s, "DeviceN")) {
        c->kind = CS_TINT, c->n = a->t == O_ARR ? CLAMP(a->n, 1, FN_IN) : 1;
        c->none = pd_is(a, "None"), c->all = pd_is(a, "All");
        if (a->t == O_ARR) {
            c->none = a->n > 0;
            for (int i = 0; i < a->n; i++) c->none &= pd_is(pd_at(d, a, i), "None");
        }
        c->base = cs_load(d, m, cache, pd_at(d, o, 2), res, deep + 1);
        c->fn = c->all ? NULL : fn_load(d, m, pd_at(d, o, 3), 0);
        if (!c->base || c->base->kind == CS_PATTERN || (c->fn && (c->fn->n < c->base->n || c->fn->m < c->n)))
            c->fn = NULL;
        if (!c->base) c->base = cs_plain(1);
    } else if (!strcmp(s, "Pattern")) {
        c->kind = CS_PATTERN;
        c->base = cs_load(d, m, cache, a, res, deep + 1);
        if (c->base && c->base->kind == CS_PATTERN) c->base = NULL;
    } else return cs_load(d, m, cache, &o->a[0], res, deep + 1);
    c->next = *cache, *cache = c;
    return c;
}

// ---- shadings
// -----------------------------------------------------------------------------------------------------------
static u32 shade_color(const struct shade *s, const float *in) {
    float v[FN_OUT] = { 0 };
    if (!s->nfn) memcpy(v, in, MIN(s->cs->n, FN_OUT) * sizeof(float));
    else if (s->nfn == 1) fn_eval(s->fn[0], in, v);
    else
        for (int i = 0; i < s->nfn; i++) {
            float t[FN_OUT] = { 0 };
            fn_eval(s->fn[i], in, t);
            v[i] = t[0];
        }
    return cs_rgb(s->cs, v);
}

bool shade_load(struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *o, const struct obj *res,
    struct shade *s) {
    memset(s, 0, sizeof(*s));
    s->o = o;
    s->type = pd_int(pd_get(d, o, "ShadingType"), 0);
    s->cs = cs_load(d, m, cache, pd_raw(o, "ColorSpace"), res, 0);
    if (!s->cs || s->cs->kind == CS_PATTERN || s->type < 1 || s->type > 7) return false;
    s->boxed = pd_floats(d, pd_get(d, o, "BBox"), s->box, 4) == 4;
    if (s->box[0] > s->box[2]) {
        float t = s->box[0];
        s->box[0] = s->box[2], s->box[2] = t;
    }
    if (s->box[1] > s->box[3]) {
        float t = s->box[1];
        s->box[1] = s->box[3], s->box[3] = t;
    }
    float v[FN_OUT] = { 0 };
    if (pd_floats(d, pd_get(d, o, "Background"), v, FN_OUT) >= s->cs->n) s->back = true, s->bg = cs_rgb(s->cs, v);
    const struct obj *f = pd_get(d, o, "Function");
    if (f->t == O_ARR) {
        for (int i = 0; i < f->n && i < FN_OUT; i++)
            if (!(s->fn[s->nfn++] = fn_load(d, m, pd_at(d, f, i), 0))) return false;
        if (s->nfn < s->cs->n) return false;
    } else if (f->t != O_NULL) {
        if (!(s->fn[0] = fn_load(d, m, f, 0))) return false;
        s->nfn = 1;
        if (s->fn[0]->n < s->cs->n && s->cs->n > 1) return false;
    }
    if (s->type == 1) {
        s->dom[1] = s->dom[3] = 1;
        pd_floats(d, pd_get(d, o, "Domain"), s->dom, 4);
        float a[6] = { 1, 0, 0, 1, 0, 0 };
        pd_floats(d, pd_get(d, o, "Matrix"), a, 6);
        if (!s->nfn || s->fn[0]->m < 2 || !mat_inv(s->inv, a)) return false;
    } else if (s->type < 4) {
        s->dom[1] = 1;
        pd_floats(d, pd_get(d, o, "Domain"), s->dom, 2);
        const struct obj *e = pd_get(d, o, "Extend");
        s->ex0 = pd_at(d, e, 0)->t == O_BOOL && pd_at(d, e, 0)->v,
        s->ex1 = pd_at(d, e, 1)->t == O_BOOL && pd_at(d, e, 1)->v;
        if (pd_floats(d, pd_get(d, o, "Coords"), s->c, 6) < (s->type == 2 ? 4 : 6) || !s->nfn) return false;
        for (int i = 0; i < 256; i++) {
            float t = s->dom[0] + (s->dom[1] - s->dom[0]) * i / 255;
            s->lut[i] = 0xFF000000 | shade_color(s, &t);
        }
    } else {
        if (s->nfn && s->fn[0]->m != 1) return false;
        if (s->nfn) {  // the colours of the corners are one number
            float r[2 + 2 * 3] = { 0 };
            pd_floats(d, pd_get(d, o, "Decode"), r, 0);
        }
    }
    return true;
}

void shade_row(
    const struct shade *s, const float *inv, int x0, int y, int n, u32 *out) {  // inv: pixels -> units of the shading
    u32 bg = s->back ? 0xFF000000 | s->bg : 0;
    for (int i = 0; i < n; i++) {
        float x, y1;
        mat_pt(inv, x0 + i + .5f, y + .5f, &x, &y1);
        if (s->boxed && (x < s->box[0] || x > s->box[2] || y1 < s->box[1] || y1 > s->box[3])) {
            out[i] = 0;
            continue;
        }
        if (s->type == 1) {
            float v[2];
            mat_pt(s->inv, x, y1, &v[0], &v[1]);
            bool in = v[0] >= s->dom[0] && v[0] <= s->dom[1] && v[1] >= s->dom[2] && v[1] <= s->dom[3];
            out[i] = in ? 0xFF000000 | shade_color(s, v) : bg;
        } else if (s->type == 2) {
            float dx = s->c[2] - s->c[0], dy = s->c[3] - s->c[1], l = dx * dx + dy * dy,
                  t = l > 0 ? ((x - s->c[0]) * dx + (y1 - s->c[1]) * dy) / l : 0;
            if ((t < 0 && !s->ex0) || (t > 1 && !s->ex1)) out[i] = bg;
            else out[i] = s->lut[(int)(clampf(t, 0, 1) * 255 + .5f)];
        } else {  // circles that grow from one to the other: the last one through this point
            double cx = s->c[0], cy = s->c[1], r0 = s->c[2], dx = s->c[3] - cx, dy = s->c[4] - cy, dr = s->c[5] - r0;
            double px = x - cx, py = y1 - cy, a = dx * dx + dy * dy - dr * dr, b = px * dx + py * dy + r0 * dr,
                   c = px * px + py * py - r0 * r0, t[2];
            int k = 0;
            if (fabs(a) < 1e-9 * (dx * dx + dy * dy + dr * dr + 1e-12)) {
                if (b != 0) t[k++] = c / (2 * b);
            } else {
                double q = b * b - a * c;
                if (q >= 0) {
                    q = sqrt(q);
                    t[0] = (b + q) / a, t[1] = (b - q) / a, k = 2;
                    if (t[0] < t[1]) {
                        double z = t[0];
                        t[0] = t[1], t[1] = z;
                    }
                }
            }
            out[i] = bg;
            for (int j = 0; j < k; j++) {
                if (r0 + t[j] * dr < 0 || (t[j] < 0 && !s->ex0) || (t[j] > 1 && !s->ex1)) continue;
                out[i] = s->lut[(int)(CLAMP(t[j], 0, 1) * 255 + .5)];
                break;
            }
        }
    }
}

// ---- shadings made of triangles and patches
// -------------------------------------------------------------------------------
enum { COMPS = 8 };
struct corner {
    float x, y, c[COMPS];
};

struct meshing {
    const struct shade *s;
    const float *m;
    u32 *px;
    int x0, y0, w, h, nc;
    u32 lut[256];
    float lo, hi;
};

static void triangle(struct meshing *g, const struct corner *a, const struct corner *b, const struct corner *c) {
    float d = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    if (!(fabsf(d) > 1e-6f)) return;
    float ymin = MIN(a->y, MIN(b->y, c->y)), ymax = MAX(a->y, MAX(b->y, c->y)), xmin = MIN(a->x, MIN(b->x, c->x)),
          xmax = MAX(a->x, MAX(b->x, c->x));
    int y0 = MAX(g->y0, (int)floorf(clampf(ymin, -1e6f, 1e6f))),
        y1 = MIN(g->y0 + g->h, (int)ceilf(clampf(ymax, -1e6f, 1e6f)));
    int x0 = MAX(g->x0, (int)floorf(clampf(xmin, -1e6f, 1e6f))),
        x1 = MIN(g->x0 + g->w, (int)ceilf(clampf(xmax, -1e6f, 1e6f)));
    if (x0 >= x1) return;
    // a pixel belongs to it when its middle does, and a little more so that no gaps remain
    float e = .02f, du = (c->y - a->y) / d, dv = -(b->y - a->y) / d;
    for (int y = y0; y < y1; y++) {
        u32 *o = g->px + (size_t)(y - g->y0) * g->w - g->x0;
        float py = y + .5f - a->y, px = x0 + .5f - a->x;
        float u = (px * (c->y - a->y) - (c->x - a->x) * py) / d, v = ((b->x - a->x) * py - px * (b->y - a->y)) / d;
        for (int x = x0; x < x1; x++, u += du, v += dv) {
            if (u < -e || v < -e || u + v > 1 + e) continue;
            float p = clampf(u, 0, 1), q = clampf(v, 0, 1 - p), t[FN_OUT] = { 0 };
            for (int i = 0; i < g->nc; i++) t[i] = a->c[i] + p * (b->c[i] - a->c[i]) + q * (c->c[i] - a->c[i]);
            if (g->s->nfn) o[x] = g->lut[(int)(clampf((t[0] - g->lo) / (g->hi - g->lo), 0, 1) * 255 + .5f)];
            else o[x] = 0xFF000000 | cs_rgb(g->s->cs, t);
        }
    }
}

struct bitin {
    struct flow *f;
    u64 v;
    int n;
    u8 b[512];
    int at, len;
    bool end;
};

static u32 bits_of(struct bitin *b, int n) {
    while (b->n < n) {
        if (b->at == b->len) b->len = b->f->read(b->f, b->b, sizeof(b->b)), b->at = 0;
        if (b->len <= 0) b->len = b->at = 0, b->end = true;
        b->v = b->v << 8 | (b->len ? b->b[b->at++] : 0), b->n += 8;
    }
    b->n -= n;
    return b->v >> b->n & (n == 32 ? 0xFFFFFFFFu : (1u << n) - 1);
}

struct vread {
    struct bitin b;
    int bc, bp, bf, nc;
    float dec[4 + 2 * COMPS];
    const float *m;
};

static void read_xy(struct vread *r, float *x, float *y) {
    double most = r->bc == 32 ? 4294967295. : (double)((1ull << r->bc) - 1);
    float a = r->dec[0] + bits_of(&r->b, r->bc) * (r->dec[1] - r->dec[0]) / most;
    float b = r->dec[2] + bits_of(&r->b, r->bc) * (r->dec[3] - r->dec[2]) / most;
    mat_pt(r->m, a, b, x, y);
}

static void read_color(struct vread *r, float *c) {
    double most = r->bp == 32 ? 4294967295. : (double)((1ull << r->bp) - 1);
    for (int i = 0; i < r->nc; i++)
        c[i] = r->dec[4 + i * 2] + bits_of(&r->b, r->bp) * (r->dec[5 + i * 2] - r->dec[4 + i * 2]) / most;
}

static void patch(struct meshing *g, float p[4][4][2], float c[4][COMPS]) {  // p[column][row]; colours of 00 03 33 30
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < 16; i++) {
        float *q = p[i >> 2][i & 3];
        x0 = MIN(x0, q[0]), x1 = MAX(x1, q[0]), y0 = MIN(y0, q[1]), y1 = MAX(y1, q[1]);
    }
    if (x1 < g->x0 || y1 < g->y0 || x0 > g->x0 + g->w || y0 > g->y0 + g->h) return;
    int n = CLAMP((int)(MAX(x1 - x0, y1 - y0) / 6), 4, 24);
    struct corner *row = calloc(2 * (n + 1), sizeof(*row));
    if (!row) return;
    for (int i = 0; i <= n; i++) {
        struct corner *now = row + (i & 1) * (n + 1), *was = row + (~i & 1) * (n + 1);
        float u = (float)i / n, a = 1 - u, bu[4] = { a * a * a, 3 * u * a * a, 3 * u * u * a, u * u * u };
        for (int j = 0; j <= n; j++) {
            float v = (float)j / n, e = 1 - v, bv[4] = { e * e * e, 3 * v * e * e, 3 * v * v * e, v * v * v }, x = 0,
                  y = 0;
            for (int k = 0; k < 16; k++)
                x += bu[k >> 2] * bv[k & 3] * p[k >> 2][k & 3][0], y += bu[k >> 2] * bv[k & 3] * p[k >> 2][k & 3][1];
            now[j].x = x, now[j].y = y;
            for (int k = 0; k < g->nc; k++)
                now[j].c[k] = (1 - u) * ((1 - v) * c[0][k] + v * c[1][k]) + u * ((1 - v) * c[3][k] + v * c[2][k]);
        }
        if (i)
            for (int j = 0; j < n; j++)
                triangle(g, &was[j], &was[j + 1], &now[j]), triangle(g, &now[j], &was[j + 1], &now[j + 1]);
    }
    free(row);
}

void shade_mesh(struct pdfin *d, const struct shade *s, const float *m, u32 *px, int x0, int y0, int w, int h) {
    struct meshing g = { s, m, px, x0, y0, w, h, s->nfn ? 1 : MIN(s->cs->n, COMPS), { 0 }, 0, 1 };
    struct vread r = { .m = m };
    const struct obj *o = s->o;
    r.b.f = pd_flow(d, o, NULL, NULL);
    if (!r.b.f) return;
    r.bc = CLAMP(pd_int(pd_get(d, o, "BitsPerCoordinate"), 8), 1, 32),
    r.bp = CLAMP(pd_int(pd_get(d, o, "BitsPerComponent"), 8), 1, 32);
    r.bf = CLAMP(pd_int(pd_get(d, o, "BitsPerFlag"), 8), 1, 32), r.nc = g.nc;
    if (pd_floats(d, pd_get(d, o, "Decode"), r.dec, 4 + 2 * r.nc) < 4 + 2 * r.nc) {
        flow_close(r.b.f);
        return;
    }
    if (s->nfn) {
        g.lo = r.dec[4], g.hi = r.dec[5] != r.dec[4] ? r.dec[5] : r.dec[4] + 1;
        for (int i = 0; i < 256; i++) {
            float t = g.lo + (g.hi - g.lo) * i / 255;
            g.lut[i] = 0xFF000000 | shade_color(s, &t);
        }
    }
    if (s->type == 4) {
        struct corner v[3] = { 0 };
        int have = 0;
        for (int k = 0; k < 3000000 && !d->stop; k++) {
            struct corner c = { 0 };
            int f = bits_of(&r.b, r.bf) & 3;
            read_xy(&r, &c.x, &c.y), read_color(&r, c.c);
            if (r.b.end) break;
            r.b.n -= r.b.n & 7;
            if (have < 3 || f == 0) {
                if (have >= 3) have = 0;
                v[have++] = c;
                if (have < 3) continue;
            } else {
                v[0] = f == 1 ? v[1] : v[0];
                v[1] = v[2], v[2] = c;
            }
            triangle(&g, &v[0], &v[1], &v[2]);
        }
    } else if (s->type == 5) {
        int n = CLAMP(pd_int(pd_get(d, o, "VerticesPerRow"), 2), 2, 100000);
        struct corner *v = calloc(2 * n, sizeof(*v));
        for (int i = 0; v && !r.b.end && !d->stop; i++) {
            struct corner *now = v + (i & 1) * n, *was = v + (~i & 1) * n;
            for (int k = 0; k < n && !r.b.end; k++)
                read_xy(&r, &now[k].x, &now[k].y), read_color(&r, now[k].c), r.b.n -= r.b.n & 7;
            if (r.b.end || !i) continue;
            for (int k = 0; k + 1 < n; k++)
                triangle(&g, &was[k], &was[k + 1], &now[k]), triangle(&g, &now[k], &was[k + 1], &now[k + 1]);
        }
        free(v);
    } else {
        // the way around the edge: twelve points, then (type 7) the four in the middle
        static const u8 WAY[12][2] = { { 0, 0 }, { 0, 1 }, { 0, 2 }, { 0, 3 }, { 1, 3 }, { 2, 3 }, { 3, 3 }, { 3, 2 },
            { 3, 1 }, { 3, 0 }, { 2, 0 }, { 1, 0 } };
        static const u8 MID[4][2] = { { 1, 1 }, { 1, 2 }, { 2, 2 }, { 2, 1 } };
        float p[4][4][2] = { 0 }, c[4][COMPS] = { 0 };
        for (int k = 0; k < 200000 && !d->stop; k++) {
            int f = bits_of(&r.b, r.bf) & 3, from = 0, cf = 0;
            if (!k) f = 0;
            if (f) {  // one side is shared with the patch before
                float q[4][2], t[2][COMPS];
                for (int i = 0; i < 4; i++) {
                    const u8 *w2 = WAY[(f * 3 + i) % 12];
                    memcpy(q[i], p[w2[0]][w2[1]], 8);
                }
                memcpy(t[0], c[f], sizeof(t[0])), memcpy(t[1], c[(f + 1) & 3], sizeof(t[0]));
                for (int i = 0; i < 4; i++) memcpy(p[WAY[i][0]][WAY[i][1]], q[i], 8);
                memcpy(c[0], t[0], sizeof(t[0])), memcpy(c[1], t[1], sizeof(t[0]));
                from = 4, cf = 2;
            }
            for (int i = from; i < 12; i++) read_xy(&r, &p[WAY[i][0]][WAY[i][1]][0], &p[WAY[i][0]][WAY[i][1]][1]);
            if (s->type == 7)
                for (int i = 0; i < 4; i++) read_xy(&r, &p[MID[i][0]][MID[i][1]][0], &p[MID[i][0]][MID[i][1]][1]);
            else
                for (int z = 0; z < 2; z++) {  // Coons: the points in the middle follow from the edge
#define P(i, j) p[i][j][z]
                    P(1, 1) = (-4 * P(0, 0) + 6 * (P(0, 1) + P(1, 0)) - 2 * (P(0, 3) + P(3, 0)) +
                                  3 * (P(3, 1) + P(1, 3)) - P(3, 3)) /
                        9;
                    P(1, 2) = (-4 * P(0, 3) + 6 * (P(0, 2) + P(1, 3)) - 2 * (P(0, 0) + P(3, 3)) +
                                  3 * (P(3, 2) + P(1, 0)) - P(3, 0)) /
                        9;
                    P(2, 1) = (-4 * P(3, 0) + 6 * (P(3, 1) + P(2, 0)) - 2 * (P(3, 3) + P(0, 0)) +
                                  3 * (P(0, 1) + P(2, 3)) - P(0, 3)) /
                        9;
                    P(2, 2) = (-4 * P(3, 3) + 6 * (P(3, 2) + P(2, 3)) - 2 * (P(3, 0) + P(0, 3)) +
                                  3 * (P(0, 2) + P(2, 0)) - P(0, 0)) /
                        9;
#undef P
                }
            for (int i = cf; i < 4; i++) read_color(&r, c[i]);
            if (r.b.end) break;
            r.b.n -= r.b.n & 7;
            patch(&g, p, c);
        }
    }
    flow_close(r.b.f);
}
