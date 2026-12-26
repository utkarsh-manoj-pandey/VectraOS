// SPDX-License-Identifier: GPL-3.0-or-later
// Style sheets: the parser, selectors, the cascade and computed styles.
#include "web.h"
#include "http.h"

// clang-format off
#define PROPS(X) X(align_content) X(align_items) X(align_self) X(all) X(animation) X(animation_fill_mode) \
    X(aspect_ratio) X(background) X(background_color) X(background_image) X(background_position) X(background_repeat) \
    X(background_size) X(block_size) X(border) X(border_block) X(border_block_end) X(border_block_start) \
    X(border_bottom) X(border_bottom_color) X(border_bottom_left_radius) X(border_bottom_right_radius) \
    X(border_bottom_style) X(border_bottom_width) X(border_collapse) X(border_color) X(border_inline) \
    X(border_inline_end) X(border_inline_start) X(border_left) X(border_left_color) X(border_left_style) \
    X(border_left_width) X(border_radius) X(border_right) X(border_right_color) X(border_right_style) \
    X(border_right_width) X(border_spacing) X(border_style) X(border_top) X(border_top_color) \
    X(border_top_left_radius) X(border_top_right_radius) X(border_top_style) X(border_top_width) X(border_width) \
    X(bottom) X(box_shadow) X(box_sizing) X(caption_side) X(clear) X(clip) X(clip_path) X(color) X(color_scheme) \
    X(column_gap) X(content) X(display) X(fill) X(flex) X(flex_basis) X(flex_direction) X(flex_flow) X(flex_grow) \
    X(flex_shrink) X(flex_wrap) X(float) X(font) X(font_family) X(font_size) X(font_style) X(font_weight) X(gap) \
    X(grid) X(grid_area) X(grid_auto_columns) X(grid_auto_flow) X(grid_auto_rows) X(grid_column) X(grid_column_end) \
    X(grid_column_gap) X(grid_column_start) X(grid_gap) X(grid_row) X(grid_row_end) X(grid_row_gap) X(grid_row_start) \
    X(grid_template) X(grid_template_areas) X(grid_template_columns) X(grid_template_rows) X(height) X(inline_size) \
    X(inset) X(inset_block) X(inset_block_end) X(inset_block_start) X(inset_inline) X(inset_inline_end) \
    X(inset_inline_start) X(justify_content) X(justify_items) X(justify_self) X(left) X(letter_spacing) \
    X(line_height) X(list_style) X(list_style_position) X(list_style_type) X(margin) X(margin_block) \
    X(margin_block_end) X(margin_block_start) X(margin_bottom) X(margin_inline) X(margin_inline_end) \
    X(margin_inline_start) X(margin_left) X(margin_right) X(margin_top) X(mask) X(mask_image) X(mask_size) \
    X(max_block_size) X(max_height) X(max_inline_size) X(max_width) X(min_block_size) X(min_height) \
    X(min_inline_size) X(min_width) X(object_fit) X(opacity) X(order) X(overflow) X(overflow_wrap) X(overflow_x) \
    X(overflow_y) X(padding) X(padding_block) X(padding_block_end) X(padding_block_start) X(padding_bottom) \
    X(padding_inline) X(padding_inline_end) X(padding_inline_start) X(padding_left) X(padding_right) X(padding_top) \
    X(place_content) X(place_items) X(place_self) X(position) X(right) X(row_gap) X(stroke) X(table_layout) \
    X(text_align) X(text_decoration) X(text_decoration_color) X(text_decoration_line) X(text_indent) X(text_overflow) \
    X(text_transform) X(text_wrap) X(top) X(transform) X(translate) X(vertical_align) X(visibility) X(white_space) \
    X(width) X(word_break) X(word_spacing) X(word_wrap) X(z_index) X(_webkit_line_clamp) X(line_clamp) \
    X(_webkit_text_fill_color)

// clang-format on
enum {
    PR_none,
    PR_custom,
#define X(n) PR_##n,
    PROPS(X)
#undef X
        PR_COUNT
};

static const char *const PNAME[] = { "", "",
#define X(n) #n,
    PROPS(X)
#undef X
};

// op: 0 = px + pc %, + - * min(i) max(a)
struct lx {
    char op;
    const struct lx *a, *b;
    float px, pc;
};

struct decl {
    u8 p;
    bool imp, var;
    u32 key;
    const char *v;
};

struct block {
    struct decl *d;
    int n;
};

struct vars {
    const struct vars *up;
    int cap;
    struct var {
        u32 k;
        const char *v;
    } *t;
};

enum {
    C_CLASS,
    C_ATTR,
    C_NTH,
    C_NOT,
    C_IS,
    C_HAS,
    C_ROOT,
    C_EMPTY,
    C_LINK,
    C_CHECKED,
    C_DISABLED,
    C_ENABLED,
    C_LANG,
    C_NEVER,
    C_OPEN,
    C_TARGET,
    C_VISITED
};

struct cond {
    u8 k, op;
    bool ci, last, type;
    u32 h;
    const char *a, *b;
    int x, y;
    struct sel *sub;
    struct cond *next;
};

struct sel {
    u16 tag;
    const char *tname;
    u32 idh, spec, need[4];
    u8 comb, pseudo, nneed;
    struct cond *c;
    struct sel *left, *next;
};

struct mq {
    const char *q;
    struct mq *up, *all;
    bool on;
};

struct src {
    const char *base;
    double pos;
    int rank;
    struct src *next;
};

struct rule {
    struct sel *s;
    struct block *b;
    struct mq *mq;
    struct src *src;
    struct rule *next;
    u32 idx;
    u16 layer;
};

struct shared {
    u32 h;
    int n;
    struct rule **r;
    const struct style *up;
    struct style *st;
    struct shared *next;
};

struct sheet {
    struct arena *a, st;
    struct rule *ids[128], *cls[1024], *tags[T_COUNT], *any;
    struct mq *mqs;
    struct src *srcs;
    u32 idx;
    const char *layer[64];
    int nlayer;
    struct media m;
    float rem;
    bool scheme, quirks, uses_state;
    u32 target;
    const char *base;
    long steps;
    struct shared *share[1024];
    struct style initial;
    bool ua;
    void (*import)(void *, const char *, const char *, double);
    void *arg;
    double sub;
};

static u32 hash(const char *s, int n) {
    u32 h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (u8)s[i]) * 16777619u;
    return h ? h : 1;
}

static bool is(const char *a, const char *b) { return !strcasecmp(a, b); }

// ---- words, numbers, lengths --------------------------------------------------------------------
static char *scan(char *p, const char *stop) {  // to the next of these characters outside of quotes and brackets
    for (int d = 0; *p; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            char q = *p;
            for (p++; *p && *p != q && *p != '\n'; p++)
                if (*p == '\\' && p[1]) p++;
            if (!*p) return p;
            continue;
        }
        if (!d && strchr(stop, *p)) return p;
        if (*p == '(' || *p == '[') d++;
        else if ((*p == ')' || *p == ']') && d) d--;
    }
    return p;
}

bool css_word(const char **p, char *out, int size) {
    const char *s = *p;
    while (isspace((u8)*s)) s++;
    if (!*s) {
        *p = s;
        *out = 0;
        return false;
    }
    const char *b = s;
    if (*s == ',' || *s == '/') s++;
    else s = scan((char *)s, " \t\n\r\f,/");
    int n = MIN((int)(s - b), size - 1);
    memcpy(out, b, n);
    out[n] = 0;
    *p = s;
    return true;
}

static float number(const char *s, const char **e) {
    const char *b = s;
    bool neg = *s == '-';
    if (*s == '-' || *s == '+') s++;
    double v = 0, f = 1;
    bool any = false;
    while (isdigit((u8)*s)) {
        v = v * 10 + (*s++ - '0');
        any = true;
    }
    if (*s == '.' && isdigit((u8)s[1])) {
        s++;
        while (isdigit((u8)*s)) {
            v = v * 10 + (*s++ - '0');
            f *= 10;
            any = true;
        }
    }
    if (!any) {
        if (e) *e = b;
        return 0;
    }
    if ((*s | 32) == 'e' && (isdigit((u8)s[1]) || ((s[1] == '-' || s[1] == '+') && isdigit((u8)s[2])))) {
        int x = atoi(s + 1);
        s++;
        if (*s == '-' || *s == '+') s++;
        while (isdigit((u8)*s)) s++;
        f *= pow(10, -clampf(x, -30, 30));
    }
    if (e) *e = s;
    v /= f;
    v = v > 1e7 ? 1e7 : v;
    return neg ? -v : v;
}

struct cx {
    struct sheet *s;
    struct style *st;
    const struct style *up;
    struct node *n;
    const char *base;
    float em;
};

struct lv {
    float px, pc;
    bool num, bad;
    const struct lx *x;
};

static float eval(const struct lx *x, float base) {
    switch (x->op) {
    case 0: return x->px + x->pc * base / 100;
    case '+': return eval(x->a, base) + eval(x->b, base);
    case '-': return eval(x->a, base) - eval(x->b, base);
    case '*': return eval(x->a, base) * x->px;
    case 'i': return fminf(eval(x->a, base), eval(x->b, base));
    default: return fmaxf(eval(x->a, base), eval(x->b, base));
    }
}

float css_len(struct length l, float base) {
    return l.k == L_LEN ? l.px + (l.pc ? l.pc * base / 100 : 0) : l.k == L_EXPR ? eval(l.x, base) : 0;
}

static struct length PXL(float v) {
    return (struct length){ .px = v, .k = L_LEN };
} static bool unit(struct cx *c, const char *u, int n, float v, struct lv *o) {  // a number with this unit
    static const struct {
        const char *n;
        float f;
    } FIX[] = { { "px", 1 }, { "pt", 4 / 3.0f }, { "pc", 16 }, { "in", 96 }, { "cm", 96 / 2.54f }, { "mm", 96 / 25.4f },
        { "q", 96 / 101.6f } };
    *o = (struct lv){ 0 };
    const struct media *m = &c->s->m;
    if (!n) {
        o->px = v;
        o->num = true;
        return true;
    }
    if (n == 1 && *u == '%') {
        o->pc = v;
        return true;
    }
    char b[8];
    if (n > 7) return false;
    for (int i = 0; i < n; i++) b[i] = tolower((u8)u[i]);
    b[n] = 0;
    for (int i = 0; i < LEN(FIX); i++)
        if (!strcmp(b, FIX[i].n)) {
            o->px = v * FIX[i].f;
            return true;
        }
    if (!strcmp(b, "em")) o->px = v * c->em;
    else if (!strcmp(b, "rem")) o->px = v * c->s->rem;
    else if (!strcmp(b, "ch")) o->px = v * c->em * (c->st && c->st->family == FA_MONO ? 0.6f : 0.56f);
    else if (!strcmp(b, "ex")) o->px = v * c->em * 0.52f;
    else if (!strcmp(b, "lh") || !strcmp(b, "rlh")) o->px = v * c->em * 1.3f;
    else if (!strcmp(b, "fr")) return false;
    else {
        const char *k = b;
        if (n == 3 && strchr("sld", *k)) k++;
        if (!strcmp(k, "vw") || !strcmp(k, "vi") || !strcmp(b, "cqw") || !strcmp(b, "cqi")) o->px = v * m->w / 100;
        else if (!strcmp(k, "vh") || !strcmp(k, "vb") || !strcmp(b, "cqh")) o->px = v * m->h / 100;
        else if (!strcmp(b, "vmin")) o->px = v * MIN(m->w, m->h) / 100;
        else if (!strcmp(b, "vmax")) o->px = v * MAX(m->w, m->h) / 100;
        else return !strcmp(b, "s") || !strcmp(b, "ms") || !strcmp(b, "deg");
    }
    return true;
}

static const struct lx *leaf(struct cx *c, struct lv v) {
    if (v.x) return v.x;
    struct lx *x = get(&c->s->st, sizeof(*x));
    x->px = v.px;
    x->pc = v.pc;
    return x;
}

static struct lv pair(struct cx *c, char op, struct lv a, struct lv b) {
    if (a.bad || b.bad) return (struct lv){ .bad = true };
    struct lv r = { .num = a.num && b.num };
    bool plain = !a.x && !b.x;
    switch (op) {
    case '+':
    case '-':
        if (plain) {
            r.px = op == '+' ? a.px + b.px : a.px - b.px;
            r.pc = op == '+' ? a.pc + b.pc : a.pc - b.pc;
            return r;
        }
        break;
    case '*':
        if (!a.num) {
            struct lv t = a;
            a = b;
            b = t;
        }
        if (!a.num) return (struct lv){ .bad = true };
        if (!b.x) {
            r.px = a.px * b.px;
            r.pc = a.px * b.pc;
            return r;
        }
        {
            struct lx *x = get(&c->s->st, sizeof(*x));
            x->op = '*';
            x->a = b.x;
            x->px = a.px;
            r.x = x;
            return r;
        }
    case '/':
        if (!b.num || !b.px) return (struct lv){ .bad = true };
        b.px = 1 / b.px;
        return pair(c, '*', b, a);
    default:
        if (plain && !a.pc && !b.pc) {
            r.px = op == 'i' ? fminf(a.px, b.px) : fmaxf(a.px, b.px);
            return r;
        }
        if (plain && a.px == b.px && a.pc && b.pc && !a.px) {
            r.pc = op == 'i' ? fminf(a.pc, b.pc) : fmaxf(a.pc, b.pc);
            return r;
        }
    }
    struct lx *x = get(&c->s->st, sizeof(*x));
    x->op = op;
    x->a = leaf(c, a);
    x->b = leaf(c, b);
    r.x = x;
    return r;
}

static struct lv sum(struct cx *c, const char **p, int depth);

static struct lv atom(struct cx *c, const char **p, int depth) {
    const char *s = *p;
    while (isspace((u8)*s)) s++;
    struct lv r = { .bad = true };
    if (depth > 24) return r;
    if (isdigit((u8)*s) || *s == '.' || ((*s == '-' || *s == '+') && (isdigit((u8)s[1]) || s[1] == '.'))) {
        const char *e;
        float v = number(s, &e);
        int n = 0;
        while (isalpha((u8)e[n]) || e[n] == '%') n++;
        *p = e + n;
        if (e == s || !unit(c, e, n, v, &r)) r.bad = true;
        return r;
    }
    if (*s == '-' && s[1] == '(') {
        *p = s + 1;
        struct lv m1 = { .px = -1, .num = true };
        return pair(c, '*', m1, atom(c, p, depth + 1));
    }
    int n = 0;
    while (isalpha((u8)s[n]) || s[n] == '-') n++;
    if (s[n] != '(') {
        if (n == 2 && !strncasecmp(s, "pi", 2)) {
            *p = s + 2;
            return (struct lv){ .px = 3.14159265f, .num = true };
        }
        return r;
    }
    const char *f = s;
    s += n + 1;
    struct lv a[8];
    int k = 0;
    for (;;) {
        struct lv v = sum(c, &s, depth + 1);
        if (k < 8) a[k++] = v;
        while (isspace((u8)*s)) s++;
        if (*s != ',') break;
        s++;
    }
    if (*s != ')') return r;
    *p = s + 1;
    if (!n || (n == 4 && !strncasecmp(f, "calc", 4)) || (n > 5 && !strncasecmp(f + n - 4, "calc", 4))) return a[0];
    if (n == 3 && !strncasecmp(f, "min", 3)) {
        r = a[0];
        for (int i = 1; i < k; i++) r = pair(c, 'i', r, a[i]);
        return r;
    }
    if (n == 3 && !strncasecmp(f, "max", 3)) {
        r = a[0];
        for (int i = 1; i < k; i++) r = pair(c, 'a', r, a[i]);
        return r;
    }
    if (n == 5 && !strncasecmp(f, "clamp", 5) && k == 3) return pair(c, 'a', a[0], pair(c, 'i', a[1], a[2]));
    if (n == 5 && !strncasecmp(f, "round", 5)) return a[0];
    if (n == 3 && !strncasecmp(f, "abs", 3)) {
        a[0].px = fabsf(a[0].px);
        return a[0];
    }
    if (n == 11 && !strncasecmp(f, "fit-content", 11)) return a[0];
    return r;
}

static struct lv product(struct cx *c, const char **p, int depth) {
    struct lv v = atom(c, p, depth);
    for (;;) {
        const char *s = *p;
        while (isspace((u8)*s)) s++;
        if (*s != '*' && *s != '/') return v;
        *p = s + 1;
        v = pair(c, *s, v, atom(c, p, depth));
    }
}

static struct lv sum(struct cx *c, const char **p, int depth) {
    struct lv v = product(c, p, depth);
    for (;;) {
        const char *s = *p;
        while (isspace((u8)*s)) s++;
        if ((*s != '+' && *s != '-') || v.bad) return v;
        *p = s + 1;
        v = pair(c, *s, v, product(c, p, depth));
    }
}

static bool length(struct cx *c, const char *v, struct length *o) {  // false when it is not a length
    if (!*v) return false;
    if (isdigit((u8)*v) || (strchr("+-.", *v) && !isalpha((u8)v[1])) || strchr(v, '(')) {
        const char *p = v;
        struct lv r = atom(c, &p, 0);
        if (r.bad || (r.num && r.px && !strchr(v, '(') && !c->s->quirks)) return false;
        if (r.x) *o = (struct length){ .x = r.x, .k = L_EXPR };
        else *o = (struct length){ .px = r.px, .pc = r.pc, .k = L_LEN };
        return true;
    }
    static const struct {
        const char *n;
        u8 k;
    } W[] = { { "auto", L_AUTO }, { "none", L_NONE }, { "min-content", L_MIN }, { "max-content", L_MAX },
        { "fit-content", L_FIT }, { "-moz-fit-content", L_FIT }, { "-webkit-fit-content", L_FIT },
        { "stretch", L_AUTO }, { "-webkit-fill-available", L_AUTO }, { "normal", L_AUTO }, { "content", L_AUTO } };
    for (int i = 0; i < LEN(W); i++)
        if (is(v, W[i].n)) {
            *o = (struct length){ .k = W[i].k };
            return true;
        }
    return false;
}

static bool pixels(struct cx *c, const char *v, float base, float *o) {
    struct length l;
    if (!length(c, v, &l) || !is_len(l)) return false;
    *o = css_len(l, base);
    return true;
}

static bool plain_num(struct cx *c, const char *v, float *o) {
    if (strchr(v, '(')) {
        const char *p = v;
        struct lv r = atom(c, &p, 0);
        if (r.bad || !r.num) return false;
        *o = r.px;
        return true;
    }
    const char *e;
    *o = number(v, &e);
    return e != v && !*e;
}

// ---- colours ------------------------------------------------------------------------------------
static const struct {
    const char *n;
    u32 c;
} CNAMES[] = { { "aliceblue", 0xF0F8FF }, { "antiquewhite", 0xFAEBD7 }, { "aqua", 0x00FFFF },
    { "aquamarine", 0x7FFFD4 }, { "azure", 0xF0FFFF }, { "beige", 0xF5F5DC }, { "bisque", 0xFFE4C4 },
    { "black", 0x000000 }, { "blanchedalmond", 0xFFEBCD }, { "blue", 0x0000FF }, { "blueviolet", 0x8A2BE2 },
    { "brown", 0xA52A2A }, { "burlywood", 0xDEB887 }, { "cadetblue", 0x5F9EA0 }, { "chartreuse", 0x7FFF00 },
    { "chocolate", 0xD2691E }, { "coral", 0xFF7F50 }, { "cornflowerblue", 0x6495ED }, { "cornsilk", 0xFFF8DC },
    { "crimson", 0xDC143C }, { "cyan", 0x00FFFF }, { "darkblue", 0x00008B }, { "darkcyan", 0x008B8B },
    { "darkgoldenrod", 0xB8860B }, { "darkgray", 0xA9A9A9 }, { "darkgreen", 0x006400 }, { "darkgrey", 0xA9A9A9 },
    { "darkkhaki", 0xBDB76B }, { "darkmagenta", 0x8B008B }, { "darkolivegreen", 0x556B2F }, { "darkorange", 0xFF8C00 },
    { "darkorchid", 0x9932CC }, { "darkred", 0x8B0000 }, { "darksalmon", 0xE9967A }, { "darkseagreen", 0x8FBC8F },
    { "darkslateblue", 0x483D8B }, { "darkslategray", 0x2F4F4F }, { "darkslategrey", 0x2F4F4F },
    { "darkturquoise", 0x00CED1 }, { "darkviolet", 0x9400D3 }, { "deeppink", 0xFF1493 }, { "deepskyblue", 0x00BFFF },
    { "dimgray", 0x696969 }, { "dimgrey", 0x696969 }, { "dodgerblue", 0x1E90FF }, { "firebrick", 0xB22222 },
    { "floralwhite", 0xFFFAF0 }, { "forestgreen", 0x228B22 }, { "fuchsia", 0xFF00FF }, { "gainsboro", 0xDCDCDC },
    { "ghostwhite", 0xF8F8FF }, { "gold", 0xFFD700 }, { "goldenrod", 0xDAA520 }, { "gray", 0x808080 },
    { "green", 0x008000 }, { "greenyellow", 0xADFF2F }, { "grey", 0x808080 }, { "honeydew", 0xF0FFF0 },
    { "hotpink", 0xFF69B4 }, { "indianred", 0xCD5C5C }, { "indigo", 0x4B0082 }, { "ivory", 0xFFFFF0 },
    { "khaki", 0xF0E68C }, { "lavender", 0xE6E6FA }, { "lavenderblush", 0xFFF0F5 }, { "lawngreen", 0x7CFC00 },
    { "lemonchiffon", 0xFFFACD }, { "lightblue", 0xADD8E6 }, { "lightcoral", 0xF08080 }, { "lightcyan", 0xE0FFFF },
    { "lightgoldenrodyellow", 0xFAFAD2 }, { "lightgray", 0xD3D3D3 }, { "lightgreen", 0x90EE90 },
    { "lightgrey", 0xD3D3D3 }, { "lightpink", 0xFFB6C1 }, { "lightsalmon", 0xFFA07A }, { "lightseagreen", 0x20B2AA },
    { "lightskyblue", 0x87CEFA }, { "lightslategray", 0x778899 }, { "lightslategrey", 0x778899 },
    { "lightsteelblue", 0xB0C4DE }, { "lightyellow", 0xFFFFE0 }, { "lime", 0x00FF00 }, { "limegreen", 0x32CD32 },
    { "linen", 0xFAF0E6 }, { "magenta", 0xFF00FF }, { "maroon", 0x800000 }, { "mediumaquamarine", 0x66CDAA },
    { "mediumblue", 0x0000CD }, { "mediumorchid", 0xBA55D3 }, { "mediumpurple", 0x9370DB },
    { "mediumseagreen", 0x3CB371 }, { "mediumslateblue", 0x7B68EE }, { "mediumspringgreen", 0x00FA9A },
    { "mediumturquoise", 0x48D1CC }, { "mediumvioletred", 0xC71585 }, { "midnightblue", 0x191970 },
    { "mintcream", 0xF5FFFA }, { "mistyrose", 0xFFE4E1 }, { "moccasin", 0xFFE4B5 }, { "navajowhite", 0xFFDEAD },
    { "navy", 0x000080 }, { "oldlace", 0xFDF5E6 }, { "olive", 0x808000 }, { "olivedrab", 0x6B8E23 },
    { "orange", 0xFFA500 }, { "orangered", 0xFF4500 }, { "orchid", 0xDA70D6 }, { "palegoldenrod", 0xEEE8AA },
    { "palegreen", 0x98FB98 }, { "paleturquoise", 0xAFEEEE }, { "palevioletred", 0xDB7093 }, { "papayawhip", 0xFFEFD5 },
    { "peachpuff", 0xFFDAB9 }, { "peru", 0xCD853F }, { "pink", 0xFFC0CB }, { "plum", 0xDDA0DD },
    { "powderblue", 0xB0E0E6 }, { "purple", 0x800080 }, { "rebeccapurple", 0x663399 }, { "red", 0xFF0000 },
    { "rosybrown", 0xBC8F8F }, { "royalblue", 0x4169E1 }, { "saddlebrown", 0x8B4513 }, { "salmon", 0xFA8072 },
    { "sandybrown", 0xF4A460 }, { "seagreen", 0x2E8B57 }, { "seashell", 0xFFF5EE }, { "sienna", 0xA0522D },
    { "silver", 0xC0C0C0 }, { "skyblue", 0x87CEEB }, { "slateblue", 0x6A5ACD }, { "slategray", 0x708090 },
    { "slategrey", 0x708090 }, { "snow", 0xFFFAFA }, { "springgreen", 0x00FF7F }, { "steelblue", 0x4682B4 },
    { "tan", 0xD2B48C }, { "teal", 0x008080 }, { "thistle", 0xD8BFD8 }, { "tomato", 0xFF6347 },
    { "turquoise", 0x40E0D0 }, { "violet", 0xEE82EE }, { "wheat", 0xF5DEB3 }, { "white", 0xFFFFFF },
    { "whitesmoke", 0xF5F5F5 }, { "yellow", 0xFFFF00 }, { "yellowgreen", 0x9ACD32 } };

static const struct {
    const char *n;
    u32 light, dark;
} SYSCOL[] = { { "canvas", 0xFFFFFF, 0x16161A }, { "canvastext", 0x111114, 0xE8E8EC },
    { "linktext", 0x2456D8, 0x8AB4FF }, { "visitedtext", 0x6B3FA0, 0xC58AF9 }, { "buttonface", 0xEFEFF2, 0x33333A },
    { "buttontext", 0x111114, 0xE8E8EC }, { "buttonborder", 0xC4C4CC, 0x55555F }, { "field", 0xFFFFFF, 0x222228 },
    { "fieldtext", 0x111114, 0xE8E8EC }, { "graytext", 0x77777F, 0x90909A }, { "highlight", 0xB4D0FF, 0x2F4F8F },
    { "highlighttext", 0x000000, 0xFFFFFF }, { "mark", 0xFFF3A3, 0x6B5E12 }, { "marktext", 0x000000, 0xFFFFFF },
    { "accentcolor", 0x3B6FF5, 0x7AA2FF }, { "accentcolortext", 0xFFFFFF, 0x000000 }, { "window", 0xFFFFFF, 0x16161A },
    { "windowtext", 0x111114, 0xE8E8EC } };
static bool sys_dark;  // while a page is styled: it uses its dark look

static u32 rgbf(float r, float g, float b, float a) {
    return (u32)(clampf(a, 0, 1) * 255 + 0.5f) << 24 | (u32)(clampf(r, 0, 1) * 255 + 0.5f) << 16 |
        (u32)(clampf(g, 0, 1) * 255 + 0.5f) << 8 | (u32)(clampf(b, 0, 1) * 255 + 0.5f);
}

static float gam(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }

static u32 oklab(float L, float a, float b, float al) {
    float l = L + 0.3963377774f * a + 0.2158037573f * b, m = L - 0.1055613458f * a - 0.0638541728f * b,
          s = L - 0.0894841775f * a - 1.2914855480f * b;
    l = l * l * l;
    m = m * m * m;
    s = s * s * s;
    return rgbf(gam(4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s),
        gam(-1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s),
        gam(-0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s), al);
}

static u32 cielab(float L, float a, float b, float al) {
    float fy = (L + 16) / 116, fx = fy + a / 500, fz = fy - b / 200, k = 24389 / 27.0f, e = 216 / 24389.0f;
    float x = 0.96422f * (fx * fx * fx > e ? fx * fx * fx : (116 * fx - 16) / k), y = L > 8 ? fy * fy * fy : L / k,
          z = 0.82521f * (fz * fz * fz > e ? fz * fz * fz : (116 * fz - 16) / k);
    return rgbf(gam(fmaxf(3.1338561f * x - 1.6168667f * y - 0.4906146f * z, 0)),
        gam(fmaxf(-0.9787684f * x + 1.9161415f * y + 0.0334540f * z, 0)),
        gam(fmaxf(0.0719453f * x - 0.2289914f * y + 1.4052427f * z, 0)), al);
}

static u32 hsl(float h, float s, float l, float a) {
    h = fmodf(h, 360);
    if (h < 0) h += 360;
    float o[3];
    for (int i = 0; i < 3; i++) {
        float k = fmodf((i == 0 ? 0 : i == 1 ? 8 : 4) + h / 30, 12), q = s * fminf(l, 1 - l);
        o[i] = l - q * fmaxf(-1, fminf(fminf(k - 3, 9 - k), 1));
    }
    return rgbf(o[0], o[1], o[2], a);
}

bool css_color(const char *s, color cur, color *out) {
    if (*s == '#') {
        int n = strspn(s + 1, "0123456789abcdefABCDEF");
        if (s[1 + n]) return false;
        u32 v = strtoul(s + 1, NULL, 16);
        if (n == 3) {
            *out = 0xFF000000 | (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
            return true;
        }
        if (n == 4) {
            *out = (v & 15) * 0x11000000 | (v >> 12 & 15) * 0x110000 | (v >> 8 & 15) * 0x1100 | (v >> 4 & 15) * 0x11;
            return true;
        }
        if (n == 6) {
            *out = 0xFF000000 | v;
            return true;
        }
        if (n == 8) {
            *out = v << 24 | v >> 8;
            return true;
        }
        return false;
    }
    const char *par = strchr(s, '(');
    if (!par) {
        if (is(s, "transparent")) {
            *out = 0;
            return true;
        }
        if (is(s, "currentcolor")) {
            *out = cur;
            return true;
        }
        int lo = 0, hi = LEN(CNAMES) - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2, d = strcasecmp(s, CNAMES[m].n);
            if (!d) {
                *out = 0xFF000000 | CNAMES[m].c;
                return true;
            }
            if (d < 0) hi = m - 1;
            else lo = m + 1;
        }
        for (int i = 0; i < LEN(SYSCOL); i++)
            if (is(s, SYSCOL[i].n)) {
                *out = 0xFF000000 | (sys_dark ? SYSCOL[i].dark : SYSCOL[i].light);
                return true;
            }
        return false;
    }
    char fn[16];
    int fl = par - s;
    if (fl > 15) return false;
    for (int i = 0; i < fl; i++) fn[i] = tolower((u8)s[i]);
    fn[fl] = 0;
    char in[512];
    snprintf(in, sizeof(in), "%s", par + 1);
    char *e = strrchr(in, ')');
    if (e) *e = 0;
    const char *p = in;
    char w[160];
    if (!strcmp(fn, "light-dark")) {
        char *q = scan(in, ",");
        if (!*q) return false;
        *q = 0;
        char *a = in, *b = q + 1;
        if (sys_dark) a = b;
        while (isspace((u8)*a)) a++;
        char *z = a + strlen(a);
        while (z > a && isspace((u8)z[-1])) *--z = 0;
        return css_color(a, cur, out);
    }
    if (!strcmp(fn, "color-mix")) {
        char *q = scan(in, ",");
        if (!*q) return false;
        p = q + 1;
        color c[2] = { 0, 0 };
        float pc[2] = { -1, -1 };
        int k = 0;
        while (css_word(&p, w, sizeof(w))) {
            if (*w == ',') {
                if (++k > 1) return false;
                continue;
            }
            const char *ne;
            float v = number(w, &ne);
            if (ne != w && *ne == '%') pc[k] = v;
            else if (!css_color(w, cur, &c[k])) return false;
        }
        if (k != 1) return false;
        if (pc[0] < 0 && pc[1] < 0) pc[0] = pc[1] = 50;
        else if (pc[0] < 0) pc[0] = 100 - pc[1];
        else if (pc[1] < 0) pc[1] = 100 - pc[0];
        float t = pc[0] + pc[1];
        if (t <= 0) return false;
        float a0 = (c[0] >> 24) / 255.0f, a1 = (c[1] >> 24) / 255.0f, w0 = pc[0] / t, w1 = pc[1] / t,
              al = a0 * w0 + a1 * w1, o[3];
        for (int i = 0; i < 3; i++) {
            int sh = 16 - 8 * i;
            o[i] = al > 0 ? ((c[0] >> sh & 255) * a0 * w0 + (c[1] >> sh & 255) * a1 * w1) / al / 255 : 0;
        }
        *out = rgbf(o[0], o[1], o[2], al * fminf(t / 100, 1));
        return true;
    }
    float v[4] = { 0, 0, 0, 1 };
    bool pct[4] = { 0 };
    int k = 0;
    bool srgb = !strcmp(fn, "color"), from = false;
    if (srgb && !css_word(&p, w, sizeof(w))) return false;
    while (css_word(&p, w, sizeof(w))) {
        if (*w == ',') continue;
        if (*w == '/') {
            k = 3;
            continue;
        }
        if (!k && is(w, "from")) {
            from = true;
            color b;
            if (!css_word(&p, w, sizeof(w)) || !css_color(w, cur, &b)) return false;
            *out = b;
            continue;
        }
        if (k > 3) return false;
        const char *ne;
        v[k] = number(w, &ne);
        if (ne == w && !is(w, "none") && !from) return false;
        pct[k] = *ne == '%';
        if (!strncasecmp(ne, "turn", 4)) v[k] *= 360;
        else if (!strncasecmp(ne, "rad", 3)) v[k] *= 57.29578f;
        k++;
    }
    float a = pct[3] ? v[3] / 100 : v[3];
    if (from) {
        *out = alpha(*out | 0xFF000000, a);
        return true;
    }
    if (k < 3) return false;
    if (!strncmp(fn, "rgb", 3)) {
        for (int i = 0; i < 3; i++) v[i] = pct[i] ? v[i] / 100 : v[i] / 255;
        *out = rgbf(v[0], v[1], v[2], a);
        return true;
    }
    if (!strncmp(fn, "hsl", 3)) {
        *out = hsl(v[0], clampf(v[1] / 100, 0, 1), clampf(v[2] / 100, 0, 1), a);
        return true;
    }
    if (!strcmp(fn, "hwb")) {
        float w0 = v[1] / 100, b0 = v[2] / 100;
        if (w0 + b0 > 1) {
            float t = w0 + b0;
            w0 /= t;
            b0 /= t;
        }
        u32 h = hsl(v[0], 1, 0.5f, 1);
        *out = rgbf((h >> 16 & 255) / 255.0f * (1 - w0 - b0) + w0, (h >> 8 & 255) / 255.0f * (1 - w0 - b0) + w0,
            (h & 255) / 255.0f * (1 - w0 - b0) + w0, a);
        return true;
    }
    if (srgb) {
        for (int i = 0; i < 3; i++)
            if (pct[i]) v[i] /= 100;
        *out = rgbf(v[0], v[1], v[2], a);
        return true;
    }
    bool ok = !strncmp(fn, "ok", 2);
    if (ok && pct[0]) v[0] /= 100;
    if (!strcmp(fn + (ok ? 2 : 0), "lch")) {
        if (pct[1]) v[1] *= ok ? 0.004f : 1.5f;
        float h = v[2] * (float)M_PI / 180, ch = v[1];
        v[1] = ch * cosf(h);
        v[2] = ch * sinf(h);
    } else if (strcmp(fn + (ok ? 2 : 0), "lab")) return false;
    else
        for (int i = 1; i < 3; i++)
            if (pct[i]) v[i] *= ok ? 0.004f : 1.25f;
    *out = ok ? oklab(v[0], v[1], v[2], a) : cielab(v[0], v[1], v[2], a);
    return true;
}

// ---- media queries ------------------------------------------------------------------------------
static float mlen(const struct media *m, const char *v) {
    struct sheet s = { .m = *m, .rem = 16 };
    struct cx c = { .s = &s, .em = 16 };
    float o = 0;
    const char *p = v;
    struct lv r = atom(&c, &p, 0);
    if (!r.bad) o = r.px;
    arena_free(&s.st);
    return o;
}

static bool feature(const struct media *m, char *f) {  // "min-width: 600px", "400px <= width < 700px", "hover"
    while (isspace((u8)*f)) f++;
    char *e = f + strlen(f);
    while (e > f && isspace((u8)e[-1])) *--e = 0;
    char *c = strchr(f, ':');
    if (!c && strpbrk(f, "<>=")) {
        char *a = f;
        bool ok = true;
        float left = 0;
        bool has = false;
        int op = 0;
        for (;;) {
            char *b = strpbrk(a, "<>="), t[64];
            int n = b ? b - a : (int)strlen(a);
            snprintf(t, sizeof(t), "%.*s", n, a);
            char *q = t;
            while (isspace((u8)*q)) q++;
            for (char *z = q + strlen(q); z > q && isspace((u8)z[-1]);) *--z = 0;
            float v = is(q, "width") || is(q, "inline-size") ? m->w
                : is(q, "height") || is(q, "block-size")     ? m->h
                                                             : mlen(m, q);
            if (has)
                ok = ok &&
                    (op == 1          ? left < v
                            : op == 2 ? left > v
                            : op == 3 ? left <= v
                            : op == 4 ? left >= v
                                      : fabsf(left - v) < 0.5f);
            left = v;
            has = true;
            if (!b) return ok;
            op = *b == '<' ? 1 : *b == '>' ? 2 : 5;
            b++;
            if (*b == '=') {
                if (op < 3) op += 2;
                b++;
            }
            a = b;
        }
    }
    char v[64] = "";
    if (c) {
        *c = 0;
        char *q = c + 1;
        while (isspace((u8)*q)) q++;
        snprintf(v, sizeof(v), "%s", q);
        for (char *z = f + strlen(f); z > f && isspace((u8)z[-1]);) *--z = 0;
    }
    if (is(f, "min-width") || is(f, "min-device-width") || is(f, "min-inline-size")) return m->w >= mlen(m, v);
    if (is(f, "max-width") || is(f, "max-device-width") || is(f, "max-inline-size")) return m->w <= mlen(m, v);
    if (is(f, "min-height") || is(f, "min-device-height")) return m->h >= mlen(m, v);
    if (is(f, "max-height") || is(f, "max-device-height")) return m->h <= mlen(m, v);
    if (is(f, "width")) return !*v || fabsf(m->w - mlen(m, v)) < 0.5f;
    if (is(f, "height")) return !*v || fabsf(m->h - mlen(m, v)) < 0.5f;
    if (is(f, "orientation")) return is(v, m->w >= m->h ? "landscape" : "portrait");
    if (is(f, "prefers-color-scheme")) return is(v, m->dark ? "dark" : "light");
    if (is(f, "prefers-reduced-motion")) return !*v || is(v, "reduce");
    if (is(f, "scripting")) return is(v, "none");
    if (is(f, "hover") || is(f, "any-hover")) return !*v || is(v, "hover");
    if (is(f, "pointer") || is(f, "any-pointer")) return !*v || is(v, "fine");
    if (is(f, "color") || is(f, "min-color")) return true;
    if (is(f, "display-mode")) return is(v, "browser");
    if (is(f, "update")) return is(v, "fast");
    if (is(f, "prefers-contrast") || is(f, "prefers-reduced-transparency") || is(f, "prefers-reduced-data"))
        return is(v, "no-preference");
    if (is(f, "forced-colors") || is(f, "inverted-colors")) return is(v, "none");
    if (is(f, "min-aspect-ratio") || is(f, "max-aspect-ratio")) {
        float a = atof(v), b = strchr(v, '/') ? atof(strchr(v, '/') + 1) : 1, r = b > 0 ? a / b : 1;
        return is(f, "min-aspect-ratio") ? m->w / m->h >= r : m->w / m->h <= r;
    }
    if (is(f, "max-resolution") || is(f, "-webkit-max-device-pixel-ratio")) return true;
    if (is(f, "min-resolution") || strstr(f, "min-device-pixel-ratio") || strstr(f, "min--moz-device-pixel-ratio"))
        return atof(v) <= 1 || (strstr(v, "dpi") && atof(v) <= 96);
    return false;
}

static bool m_or(const struct media *m, char *q);

static bool m_term(const struct media *m, char **p) {  // "(…)", "not (…)", "screen"
    char *s = *p;
    while (isspace((u8)*s)) s++;
    if (!strncasecmp(s, "not", 3) && (isspace((u8)s[3]) || s[3] == '(')) {
        *p = s + 3;
        return !m_term(m, p);
    }
    if (!strncasecmp(s, "only ", 5)) s += 5;
    while (isspace((u8)*s)) s++;
    if (*s == '(') {
        char *e = s + 1;
        int d = 1;
        for (; *e && d; e++) d += *e == '(' ? 1 : *e == ')' ? -1 : 0;
        if (d) {
            *p = e;
            return false;
        }
        char t[512];
        snprintf(t, sizeof(t), "%.*s", (int)(e - s - 2), s + 1);
        *p = e;
        char *i = t;
        while (isspace((u8)*i)) i++;
        return *i == '(' || !strncasecmp(i, "not ", 4) ? m_or(m, i) : feature(m, i);
    }
    char *e = s;
    while (*e && !isspace((u8)*e) && *e != '(') e++;
    int n = e - s;
    *p = e;
    if (*e == '(') {
        char *z = scan(e + 1, ")");
        *p = *z ? z + 1 : z;
        return true;
    }
    return (n == 3 && !strncasecmp(s, "all", 3)) || (n == 6 && !strncasecmp(s, "screen", 6));
}

static bool m_or(const struct media *m, char *q) {
    static int deep;
    if (deep > 20) return false;
    deep++;
    bool v = m_term(m, &q);
    for (;;) {
        while (isspace((u8)*q)) q++;
        if (!strncasecmp(q, "and", 3) && !isalnum((u8)q[3])) {
            q += 3;
            bool b = m_term(m, &q);
            v = v && b;
        } else if (!strncasecmp(q, "or", 2) && !isalnum((u8)q[2])) {
            q += 2;
            bool b = m_term(m, &q);
            v = v || b;
        } else break;
    }
    deep--;
    return v;
}

static bool m_eval(const struct media *m, const char *q) {
    char t[2048];
    snprintf(t, sizeof(t), "%s", q);
    char *p = t;
    while (isspace((u8)*p)) p++;
    if (!*p) return true;
    while (*p) {
        char *e = scan(p, ",");
        bool more = *e;
        *e = 0;
        if (m_or(m, p)) return true;
        p = more ? e + 1 : e;
    }
    return false;
}

// ---- selectors ----------------------------------------------------------------------------------
static int ident(char **p, char *o, int size) {  // a name, without its escapes
    char *s = *p;
    int n = 0;
    while (*s) {
        if (*s == '\\' && s[1]) {
            s++;
            if (isxdigit((u8)*s)) {
                u32 v = 0;
                for (int i = 0; i < 6 && isxdigit((u8)*s); i++, s++)
                    v = v * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
                if (isspace((u8)*s)) s++;
                if (n < size - 5) n += utf8_put(o + n, v && v < 0x110000 ? v : 0xFFFD);
            } else if (n < size - 1) o[n++] = *s++;
            else s++;
            continue;
        }
        if (!isalnum((u8)*s) && *s != '-' && *s != '_' && !((u8)*s & 0x80)) break;
        if (n < size - 1) o[n++] = *s;
        s++;
    }
    o[n] = 0;
    *p = s;
    return n;
}

static int tag_id(const char *n) {
    static const char *const N[] = { "",
#define X(n) #n,
        TAGS(X)
#undef X
    };
    static u8 h[512];
    static bool up;
    if (!up) {
        for (int i = 1; i < T_COUNT; i++) {
            u32 k = hash(N[i], strlen(N[i])) & 511;
            while (h[k]) k = (k + 1) & 511;
            h[k] = i;
        }
        up = true;
    }
    for (u32 k = hash(n, strlen(n)) & 511; h[k]; k = (k + 1) & 511)
        if (!strcmp(N[h[k]], n)) return h[k];
    return 0;
}

static struct sel *selectors(struct sheet *s, char *t, struct sel *outer, int depth);

static u32 most(const struct sel *q) {
    u32 m = 0;
    for (; q; q = q->next) m = MAX(m, q->spec);
    return m;
}

static void nth(const char *t, struct cond *c) {
    while (isspace((u8)*t)) t++;
    if (!strncasecmp(t, "odd", 3)) {
        c->x = 2;
        c->y = 1;
        return;
    }
    if (!strncasecmp(t, "even", 4)) {
        c->x = 2;
        return;
    }
    char b[32];
    int n = 0;
    for (; *t && n < 31; t++) {
        if (isspace((u8)*t)) {
            if (!strncasecmp(t + 1, "of ", 3)) break;
            continue;
        }
        b[n++] = tolower((u8)*t);
    }
    b[n] = 0;
    char *k = strchr(b, 'n');
    if (k) {
        *k = 0;
        c->x = !*b || !strcmp(b, "+") ? 1 : !strcmp(b, "-") ? -1 : atoi(b);
        c->y = atoi(k + 1);
    } else c->y = atoi(b);
}

// NULL when it can never match
static struct sel *compound_sel(struct sheet *s, char **pp, struct sel *outer, int depth) {
    char *p = *pp, nm[256];
    struct sel *q = get(s->a, sizeof(*q));
    bool ok = true;
    struct cond **tail = &q->c;
#define COND(kind)                                \
    ({                                            \
        struct cond *k_ = get(s->a, sizeof(*k_)); \
        k_->k = kind;                             \
        *tail = k_;                               \
        tail = &k_->next;                         \
        k_;                                       \
    })
    if (*p == '*') {
        p++;
        if (*p == '|') p++;
    }
    if (isalpha((u8)*p) || *p == '_' || *p == '\\' || ((u8)*p & 0x80)) {
        ident(&p, nm, sizeof(nm));
        if (*p == '|' && p[1] != '=') {
            p++;
            ident(&p, nm, sizeof(nm));
        }
        char lo[256];
        for (int i = 0; (lo[i] = tolower((u8)nm[i])); i++) {}
        q->tag = tag_id(lo);
        if (!q->tag) q->tname = keep(s->a, nm, -1);
        q->spec += 1;
    }
    for (;;) {
        if (*p == '.') {
            p++;
            int n = ident(&p, nm, sizeof(nm));
            if (!n) {
                ok = false;
                break;
            }
            COND(C_CLASS)->h = hash(nm, n);
            q->spec += 1 << 8;
        } else if (*p == '#') {
            p++;
            int n = ident(&p, nm, sizeof(nm));
            if (!n) {
                ok = false;
                break;
            }
            q->idh = hash(nm, n);
            q->spec += 1 << 18;
        } else if (*p == '&') {
            p++;
            if (outer) {
                COND(C_IS)->sub = outer;
                q->spec += most(outer);
            }
        } else if (*p == '[') {
            p++;
            while (isspace((u8)*p)) p++;
            ident(&p, nm, sizeof(nm));
            if (*p == '|' && p[1] != '=') {
                p++;
                ident(&p, nm, sizeof(nm));
            }
            for (char *z = nm; *z; z++) *z = tolower((u8)*z);
            struct cond *c = COND(C_ATTR);
            c->a = keep(s->a, nm, -1);
            q->spec += 1 << 8;
            while (isspace((u8)*p)) p++;
            if (*p && *p != ']') {
                if (*p != '=') c->op = *p++;
                else c->op = '=';
                if (*p == '=') p++;
                while (isspace((u8)*p)) p++;
                if (*p == '"' || *p == '\'') {
                    char w = *p++;
                    int n = 0;
                    while (*p && *p != w) {
                        if (*p == '\\' && p[1]) {
                            char *z = p;
                            char one[8];
                            int l = 0;
                            if (isxdigit((u8)p[1])) {
                                u32 v = 0;
                                z++;
                                for (int i = 0; i < 6 && isxdigit((u8)*z); i++, z++)
                                    v = v * 16 + (*z <= '9' ? *z - '0' : (*z | 32) - 'a' + 10);
                                if (isspace((u8)*z)) z++;
                                l = utf8_put(one, v && v < 0x110000 ? v : 0xFFFD);
                            } else {
                                one[l++] = p[1];
                                z += 2;
                            }
                            if (n + l < 255) {
                                memcpy(nm + n, one, l);
                                n += l;
                            }
                            p = z;
                            continue;
                        }
                        if (n < 255) nm[n++] = *p;
                        p++;
                    }
                    nm[n] = 0;
                    if (*p) p++;
                } else ident(&p, nm, sizeof(nm));
                c->b = keep(s->a, nm, -1);
                while (isspace((u8)*p)) p++;
                if ((*p | 32) == 'i') {
                    c->ci = true;
                    p++;
                } else if ((*p | 32) == 's') p++;
                while (isspace((u8)*p)) p++;
            }
            if (*p == ']') p++;
            else {
                ok = false;
                break;
            }
        } else if (*p == ':') {
            p++;
            bool el = *p == ':';
            if (el) p++;
            ident(&p, nm, sizeof(nm));
            for (char *z = nm; *z; z++) *z = tolower((u8)*z);
            char *arg = NULL;
            if (*p == '(') {
                char *e = scan(p + 1, ")");
                if (!*e) {
                    ok = false;
                    break;
                }
                arg = keep(s->a, p + 1, e - p - 1);
                p = e + 1;
            }
            if (is(nm, "before") || is(nm, "after")) {
                q->pseudo = is(nm, "before") ? 1 : 2;
                q->spec += 1;
                continue;
            }
            if (el || is(nm, "first-line") || is(nm, "first-letter")) {
                ok = false;
                continue;
            }
            if (is(nm, "not") || is(nm, "is") || is(nm, "where") || is(nm, "matches") || is(nm, "-webkit-any") ||
                is(nm, "-moz-any") || is(nm, "has")) {
                char *a = arg ? arg : "";
                struct sel *sub = depth < 8 ? selectors(s, a, outer, depth + 1) : NULL;
                struct cond *c = COND(nm[0] == 'n' ? C_NOT : is(nm, "has") ? C_HAS : C_IS);
                c->sub = sub;
                if (!is(nm, "where")) q->spec += most(sub);
                if (!sub && nm[0] != 'n') ok = false;
                continue;
            }
            struct cond *c = COND(C_NEVER);
            if (!is(nm, "root")) q->spec += 1 << 8;
            if (is(nm, "root") || is(nm, "scope")) {
                c->k = C_ROOT;
                q->spec += 1 << 8;
            } else if (is(nm, "host") && !arg) c->k = C_ROOT;
            else if (is(nm, "empty")) c->k = C_EMPTY;
            else if (is(nm, "link") || is(nm, "any-link") || is(nm, "-webkit-any-link")) c->k = C_LINK;
            else if (is(nm, "checked")) {
                c->k = C_CHECKED;
                s->uses_state = true;
            } else if (is(nm, "target")) {
                c->k = C_TARGET;
                s->uses_state = true;
            } else if (is(nm, "visited") && s->ua) c->k = C_VISITED;
            else if (is(nm, "disabled")) c->k = C_DISABLED;
            else if (is(nm, "enabled")) c->k = C_ENABLED;
            else if (is(nm, "open")) c->k = C_OPEN;
            else if (is(nm, "defined")) {
                c->k = C_NOT;
            } else if (is(nm, "lang") && arg) {
                c->k = C_LANG;
                c->b = arg;
            } else {
                static const struct {
                    const char *n;
                    u8 last, type, one;
                } NTH[] = { { "nth-child", 0, 0, 0 }, { "nth-last-child", 1, 0, 0 }, { "nth-of-type", 0, 1, 0 },
                    { "nth-last-of-type", 1, 1, 0 }, { "first-child", 0, 0, 1 }, { "last-child", 1, 0, 1 },
                    { "first-of-type", 0, 1, 1 }, { "last-of-type", 1, 1, 1 }, { "only-child", 0, 0, 2 },
                    { "only-of-type", 0, 1, 2 } };
                for (int i = 0; i < LEN(NTH); i++)
                    if (is(nm, NTH[i].n)) {
                        c->k = C_NTH;
                        c->last = NTH[i].last;
                        c->type = NTH[i].type;
                        if (NTH[i].one) {
                            c->y = 1;
                            if (NTH[i].one == 2) {
                                struct cond *d = COND(C_NTH);
                                d->last = true;
                                d->type = c->type;
                                d->y = 1;
                            }
                        } else {
                            nth(arg ? arg : "0", c);
                            char *of = arg ? strstr(arg, " of ") : NULL;
                            if (of && depth < 8) c->sub = selectors(s, of + 4, outer, depth + 1);
                        }
                        break;
                    }
            }
        } else break;
    }
    if (p == *pp && !(p > *pp)) ok = false;
    *pp = p;
    return ok ? q : NULL;
}

static struct sel *selectors(struct sheet *s, char *t, struct sel *outer, int depth) {  // a list, separated by commas
    struct sel *list = NULL, **tail = &list;
    while (*t) {
        char *e = scan(t, ",");
        bool more = *e;
        *e = 0;
        char *p = t;
        t = more ? e + 1 : e;
        struct sel *cur = NULL;
        char comb = 0;
        bool ok = true, amp = strchr(p, '&') != NULL;
        int parts = 0;
        while (isspace((u8)*p)) p++;
        if (!*p) continue;
        if (outer && !amp && !depth) {
            cur = get(s->a, sizeof(*cur));
            struct cond *c = get(s->a, sizeof(*c));
            c->k = C_IS;
            c->sub = outer;
            cur->c = c;
            cur->spec = most(outer);
            comb = ' ';
        }
        if (*p == '>' || *p == '+' || *p == '~') {
            comb = *p++;
            while (isspace((u8)*p)) p++;
        }
        while (*p && ok) {
            struct sel *q = compound_sel(s, &p, outer, depth);
            if (!q || ++parts > 40) {
                ok = false;
                break;
            }
            if (cur || comb) {
                q->comb = comb ? comb : ' ';
                q->left = cur;
                if (cur) q->spec += cur->spec;
            }
            cur = q;
            bool sp = false;
            while (isspace((u8)*p)) {
                p++;
                sp = true;
            }
            if (!*p) break;
            if (*p == '>' || *p == '+' || *p == '~') {
                comb = *p++;
                while (isspace((u8)*p)) p++;
                if (!*p) ok = false;
            } else if (sp) comb = ' ';
            else ok = false;
            if (cur->pseudo) ok = false;
        }
        if (!ok || !cur || !parts) continue;
        for (struct sel *k = cur; k->left && (k->comb == ' ' || k->comb == '>'); k = k->left) {
            struct sel *l = k->left;
            if (l->idh && cur->nneed < 4) cur->need[cur->nneed++] = l->idh;
            for (struct cond *c = l->c; c && cur->nneed < 4; c = c->next)
                if (c->k == C_CLASS) cur->need[cur->nneed++] = c->h;
            if (l->tag && !l->idh && !l->c && cur->nneed < 4) cur->need[cur->nneed++] = 0x9E370001u * l->tag;
        }
        *tail = cur;
        tail = &cur->next;
    }
    return list;
}

static const struct node *prev_el(const struct node *n) {
    do n = n->prev;
    while (n && n->text_node);
    return n;
}

static const struct node *next_el(const struct node *n) {
    do n = n->next;
    while (n && n->text_node);
    return n;
}

static bool match(struct sheet *s, const struct sel *q, const struct node *n);

static bool any_match(struct sheet *s, const struct sel *q, const struct node *n) {
    for (; q; q = q->next)
        if (match(s, q, n)) return true;
    return false;
}

static bool attr_match(const struct cond *c, const char *v) {
    const char *w = c->b;
    int n = strlen(v), m = w ? strlen(w) : 0;
    int (*cmp)(const char *, const char *, size_t) = c->ci ? strncasecmp : strncmp;
    switch (c->op) {
    case 0: return true;
    case '=': return n == m && !cmp(v, w, n);
    case '^': return m && n >= m && !cmp(v, w, m);
    case '$': return m && n >= m && !cmp(v + n - m, w, m);
    case '*': return m && (c->ci ? strcasestr(v, w) : strstr(v, w)) != NULL;
    case '|': return n >= m && !cmp(v, w, m) && (n == m || v[m] == '-');
    case '~':
        if (!m) return false;
        for (const char *p = v; *p;) {
            while (isspace((u8)*p)) p++;
            int k = strcspn(p, " \t\n\r\f");
            if (k == m && !cmp(p, w, m)) return true;
            p += k;
        }
        return false;
    }
    return false;
}

static bool same_type(const struct node *a, const struct node *b) {
    return a->tag == b->tag && (a->tag || !strcmp(a->name, b->name));
}

static bool fits(struct sheet *s, const struct cond *c, const struct node *n) {
    switch (c->k) {
    case C_CLASS:
        for (int i = 0; i < n->nch; i++)
            if (n->ch[i] == c->h) return true;
        return false;
    case C_ATTR: {
        const char *v = attr(n, c->a);
        return v && attr_match(c, v);
    }
    case C_NOT: return !any_match(s, c->sub, n);
    case C_IS: return any_match(s, c->sub, n);
    case C_NTH: {
        int i = 1;
        if (!c->last && !c->type && !c->sub) i = n->idx;
        else
            for (const struct node *k = c->last ? next_el(n) : prev_el(n); k; k = c->last ? next_el(k) : prev_el(k)) {
                s->steps++;
                if ((!c->type || same_type(k, n)) && (!c->sub || any_match(s, c->sub, k))) i++;
            }
        if (c->sub && !any_match(s, c->sub, n)) return false;
        int d = i - c->y;
        return c->x ? d % c->x == 0 && d / c->x >= 0 : !d;
    }
    case C_HAS:
        for (const struct sel *q = c->sub; q; q = q->next) {
            const struct sel *top = q;
            while (top->left) top = top->left;
            if (top->comb == '+' || top->comb == '~') {
                for (const struct node *k = next_el(n); k; k = top->comb == '+' ? NULL : next_el(k))
                    if (match(s, q, k)) return true;
                continue;
            }
            for (struct node *k = n->first ? n->first : NULL; k; k = next_node(k, (struct node *)n)) {
                if (k->text_node || (top == q && top->comb == '>' && k->parent != n)) continue;
                if (s->steps > 30000000) return false;
                if (match(s, q, k)) return true;
            }
        }
        return false;
    case C_ROOT: return !n->parent;
    case C_EMPTY:
        for (const struct node *k = n->first; k; k = k->next)
            if (!k->text_node || k->len) return false;
        return true;
    case C_LINK: return (n->tag == T_a || n->tag == T_area) && attr(n, "href");
    case C_CHECKED: return n->ctl ? n->ctl->checked : attr(n, n->tag == T_option ? "selected" : "checked") != NULL;
    case C_TARGET: return n->idh && n->idh == s->target;
    case C_VISITED: return n->flags & NF_VISITED;
    case C_DISABLED: return attr(n, "disabled") != NULL;
    case C_ENABLED:
        return (n->tag == T_input || n->tag == T_button || n->tag == T_select || n->tag == T_textarea) &&
            !attr(n, "disabled");
    case C_OPEN: return n->flags & NF_OPEN;
    case C_LANG:
        for (const struct node *k = n; k; k = k->parent) {
            const char *v = attr(k, "lang");
            if (v) {
                int m = strlen(c->b);
                return !strncasecmp(v, c->b, m) && (!v[m] || v[m] == '-');
            }
        }
        return false;
    }
    return false;
}

static bool match(struct sheet *s, const struct sel *q, const struct node *n) {
    if (s->steps++ > 30000000) return false;
    if (q->tag ? n->tag != q->tag : q->tname && (n->tag || strcasecmp(n->name, q->tname))) return false;
    if (q->idh && n->idh != q->idh) return false;
    for (const struct cond *c = q->c; c; c = c->next)
        if (!fits(s, c, n)) return false;
    const struct sel *l = q->left;
    if (!l) return true;
    switch (q->comb) {
    case '>': return n->parent && match(s, l, n->parent);
    case '+': {
        const struct node *k = prev_el(n);
        return k && match(s, l, k);
    }
    case '~':
        for (const struct node *k = prev_el(n); k; k = prev_el(k))
            if (match(s, l, k)) return true;
        return false;
    default:
        for (const struct node *k = n->parent; k; k = k->parent)
            if (match(s, l, k)) return true;
        return false;
    }
}

// ---- the parser ---------------------------------------------------------------------------------
static int prop_id(const char *s, int n) {
    static u8 h[1024];
    static bool up;
    if (!up) {
        for (int i = 2; i < PR_COUNT; i++) {
            u32 k = hash(PNAME[i], strlen(PNAME[i])) & 1023;
            while (h[k]) k = (k + 1) & 1023;
            h[k] = i;
        }
        up = true;
    }
    char b[48];
    if (n > 47 || n < 1) return 0;
    for (int i = 0; i < n; i++) b[i] = s[i] == '-' ? '_' : tolower((u8)s[i]);
    b[n] = 0;
    u32 k = hash(b, n) & 1023;
    for (; h[k]; k = (k + 1) & 1023)
        if (!strcmp(PNAME[h[k]], b)) return h[k];
    if (!strncmp(b, "_webkit_", 8) || !strncmp(b, "_moz_", 5)) {
        const char *q = b + (b[1] == 'w' ? 8 : 5);
        static const char *const OK[] = { "box_shadow", "box_sizing", "border_radius", "flex", "flex_direction",
            "flex_wrap", "flex_flow", "flex_grow", "flex_shrink", "flex_basis", "align_items", "align_self",
            "align_content", "justify_content", "order", "transform", "column_gap", "mask", "mask_image", "mask_size" };
        for (int i = 0; i < LEN(OK); i++)
            if (!strcmp(q, OK[i])) return prop_id(q, strlen(q));
    }
    return 0;
}

_Static_assert(PR_COUNT < 256, "properties fit into a byte");

static bool declaration(char *p, struct decl *d) {  // "name: value !important"
    while (isspace((u8)*p)) p++;
    char *c = strchr(p, ':');
    if (!c || c == p) return false;
    char *ne = c;
    while (ne > p && isspace((u8)ne[-1])) ne--;
    char *v = c + 1;
    while (isspace((u8)*v)) v++;
    char *e = v + strlen(v);
    while (e > v && isspace((u8)e[-1])) e--;
    *d = (struct decl){ 0 };
    char *im = memrchr(v, '!', e - v);
    if (im && !strncasecmp(im + 1 + strspn(im + 1, " \t"), "important", 9)) {
        d->imp = true;
        e = im;
        while (e > v && isspace((u8)e[-1])) e--;
    }
    *e = 0;
    if (p[0] == '-' && p[1] == '-') {
        d->p = PR_custom;
        d->key = hash(p, ne - p);
    } else {
        d->p = prop_id(p, ne - p);
        if (!d->p || !*v) return false;
    }
    d->v = v;
    d->var = strstr(v, "var(") != NULL || strstr(v, "env(") != NULL;
    return true;
}

static char *strip(struct arena *a, const char *t, int n) {  // a copy without comments
    char *o = get(a, n + 1);
    int k = 0;
    for (int i = 0; i < n;) {
        if (t[i] == '/' && i + 1 < n && t[i + 1] == '*') {
            const char *e = i + 2 < n ? memmem(t + i + 2, n - i - 2, "*/", 2) : NULL;
            o[k++] = ' ';
            i = e ? (int)(e - t) + 2 : n;
            continue;
        }
        if (t[i] == '"' || t[i] == '\'') {
            char q = t[i];
            o[k++] = t[i++];
            while (i < n && t[i] != q && t[i] != '\n') {
                if (t[i] == '\\' && i + 1 < n) o[k++] = t[i++];
                o[k++] = t[i++] ?: ' ';
            }
            if (i < n) o[k++] = t[i++];
            continue;
        }
        o[k++] = t[i] ? t[i] : ' ';
        i++;
    }
    o[k] = 0;
    return o;
}

static char *close_of(char *p) {
    int d = 1;
    for (;;) {
        p = scan(p, "{}");
        if (!*p) return p;
        d += *p == '{' ? 1 : -1;
        if (!d) return p;
        p++;
    }
}

static void add_rule(
    struct sheet *s, struct sel *q, struct block *b, struct src *src, struct mq *mq, int layer, u32 idx) {
    struct rule *r = get(s->a, sizeof(*r));
    r->s = q;
    r->b = b;
    r->mq = mq;
    r->src = src;
    r->layer = layer;
    r->idx = idx;
    struct rule **at = &s->any;
    if (q->idh) at = &s->ids[q->idh & 127];
    else {
        const struct cond *c = q->c;
        while (c && c->k != C_CLASS) c = c->next;
        if (c) at = &s->cls[c->h & 1023];
        else if (q->tag) at = &s->tags[q->tag];
    }
    r->next = *at;
    *at = r;
}

static int layer_no(struct sheet *s, const char *n, int len) {
    while (len && isspace((u8)*n)) {
        n++;
        len--;
    }
    while (len && isspace((u8)n[len - 1])) len--;
    for (int i = 0; i < s->nlayer; i++)
        if ((int)strlen(s->layer[i]) == len && !memcmp(s->layer[i], n, len)) return i + 1;
    if (s->nlayer >= 64) return 64;
    s->layer[s->nlayer++] = keep(s->a, n, len);
    return s->nlayer;
}

static void rules(struct sheet *s, char *p, struct src *src, struct mq *mq, int layer, struct sel *outer, int depth);

// returns the place behind it
static char *at_rule(struct sheet *s, char *p, struct src *src, struct mq *mq, int layer, struct sel *outer, int depth,
    void (*inner)(struct sheet *, char *, struct src *, struct mq *, int, struct sel *, int)) {
    char *n = p + 1;
    int nl = 0;
    while (isalnum((u8)n[nl]) || n[nl] == '-') nl++;
    char *q = n + nl, *e = scan(q, ";{");
    bool open = *e == '{', more = *e;
    *e = 0;
    while (isspace((u8)*q)) q++;
    char *end = e;
    if (open) {
        end = close_of(e + 1);
        more = *end;
        *end = 0;
    }
#define AT(w) (nl == sizeof(w) - 1 && !strncasecmp(n, w, nl))
    if (AT("media") || AT("container")) {
        if (open) {
            if (AT("container"))
                while (*q && *q != '(') q++;
            struct mq *m = get(s->a, sizeof(*m));
            m->q = q;
            m->up = mq;
            m->all = s->mqs;
            s->mqs = m;
            inner(s, e + 1, src, m, layer, outer, depth + 1);
        }
    } else if (AT("supports")) {
        if (open && strncasecmp(q, "not", 3)) inner(s, e + 1, src, mq, layer, outer, depth + 1);
    } else if (AT("scope") || AT("document")) {
        if (open) inner(s, e + 1, src, mq, layer, outer, depth + 1);
    } else if (AT("layer")) {
        if (open) {
            char nm[16];
            if (!*q) snprintf(nm, sizeof(nm), " %d", s->nlayer);
            inner(s, e + 1, src, mq, layer_no(s, *q ? q : nm, strlen(*q ? q : nm)), outer, depth + 1);
        } else
            while (*q) {
                int k = strcspn(q, ",");
                layer_no(s, q, k);
                q += k;
                if (*q) q++;
            }
    } else if (AT("import") && !open && s->import && !outer) {
        char w[2048];
        const char *t = q;
        if (css_word(&t, w, sizeof(w))) {
            char *u = w;
            int l = strlen(u);
            if (!strncasecmp(u, "url(", 4)) {
                u += 4;
                l = strlen(u);
                if (l && u[l - 1] == ')') u[--l] = 0;
                while (isspace((u8)*u)) u++;
                l = strlen(u);
                while (l && isspace((u8)u[l - 1])) u[--l] = 0;
            }
            if (l > 1 && (*u == '"' || *u == '\'')) {
                u[l - 1] = 0;
                u++;
            }
            while (isspace((u8)*t)) t++;
            if (!strncasecmp(t, "layer", 5)) {
                t += 5;
                if (*t == '(') {
                    t = scan((char *)t + 1, ")");
                    if (*t) t++;
                }
            }
            while (isspace((u8)*t)) t++;
            if (!strncasecmp(t, "supports(", 9)) {
                t = scan((char *)t + 9, ")");
                if (*t) t++;
            }
            char full[2048];
            if (*u && !url_join(src->base, u, full, sizeof(full)))
                s->import(s->arg, full, t, src->pos - 1 + (s->sub += 0.001));
        }
    }
    return more ? end + 1 : end;
}

// the inside of a rule: declarations and nested rules
static void body(struct sheet *s, char *p, struct src *src, struct mq *mq, int layer, struct sel *sel, int depth) {
    // colour themes come with a thousand variables in one rule
    if (!sel || depth > 16) return;
    struct decl few[64], *tmp = few;
    int n = 0, cap = LEN(few);
    u32 idx = s->idx++;
    while (*p) {
        while (isspace((u8)*p) || *p == ';' || *p == '}') p++;
        if (!*p) break;
        if (*p == '@') {
            p = at_rule(s, p, src, mq, layer, sel, depth, body);
            continue;
        }
        char *q = scan(p, ";{");
        if (*q == '{' && !(p[0] == '-' && p[1] == '-')) {
            *q = 0;
            char *e = close_of(q + 1);
            bool more = *e;
            *e = 0;
            body(s, q + 1, src, mq, layer, selectors(s, p, sel, 0), depth + 1);
            p = more ? e + 1 : e;
            continue;
        }
        if (*q == '{') q = scan(close_of(q + 1), ";");
        bool more = *q;
        *q = 0;
        if (n == cap) {
            struct decl *t = malloc((cap *= 4) * sizeof(*t));
            memcpy(t, tmp, n * sizeof(*t));
            if (tmp != few) free(tmp);
            tmp = t;
        }
        if (declaration(p, &tmp[n])) n++;
        p = more ? q + 1 : q;
    }
    if (!n) {
        if (tmp != few) free(tmp);
        return;
    }
    struct block *b = get(s->a, sizeof(*b));
    b->n = n;
    b->d = get(s->a, n * sizeof(*tmp));
    memcpy(b->d, tmp, n * sizeof(*tmp));
    if (tmp != few) free(tmp);
    for (struct sel *q = sel, *t; q; q = t) {
        t = q->next;
        add_rule(s, q, b, src, mq, layer, idx);
    }
}

static void rules(struct sheet *s, char *p, struct src *src, struct mq *mq, int layer, struct sel *outer, int depth) {
    if (depth > 16) return;
    while (*p) {
        while (isspace((u8)*p) || *p == ';' || *p == '}') p++;
        if (!strncmp(p, "<!--", 4)) {
            p += 4;
            continue;
        }
        if (!strncmp(p, "-->", 3)) {
            p += 3;
            continue;
        }
        if (!*p) break;
        if (*p == '@') {
            p = at_rule(s, p, src, mq, layer, outer, depth, rules);
            continue;
        }
        char *q = scan(p, "{;");
        if (*q == ';') {
            p = q + 1;
            continue;
        }
        if (!*q) break;
        *q = 0;
        char *e = close_of(q + 1);
        bool more = *e;
        *e = 0;
        body(s, q + 1, src, mq, layer, selectors(s, p, outer, 0), depth + 1);
        p = more ? e + 1 : e;
    }
}

void css_add(struct sheet *s, const char *text, int n, const char *base, const char *media, double pos,
    void (*import)(void *, const char *, const char *, double), void *arg) {
    struct src *r = get(s->a, sizeof(*r));
    r->base = keep(s->a, base ? base : "", -1);
    r->pos = pos;
    r->next = s->srcs;
    s->srcs = r;
    struct mq *m = NULL;
    if (media && *media) {
        m = get(s->a, sizeof(*m));
        m->q = keep(s->a, media, -1);
        m->all = s->mqs;
        s->mqs = m;
    }
    s->import = import;
    s->arg = arg;
    s->sub = 0;
    s->idx = 1;
    rules(s, strip(s->a, text, n), r, m, s->ua ? 0 : 0xFFF, NULL, 0);
}

// ---- the style sheet every page starts with -----------------------------------------------------
static const char UA[] =
    "html,address,article,aside,blockquote,body,center,dd,details,dialog,dir,div,dl,dt,fieldset,figcaption,figure,footer,form,frameset,h1,h2,h3,h4,h5,h6,header,hgroup,hr,legend,main,menu,nav,ol,p,plaintext,pre,search,section,summary,ul,xmp,optgroup,option{display:block}"
    "head,script,style,template,title,meta,link,base,param,source,track,area,datalist,noframes,col,colgroup,map,dialog:not([open]),[hidden]{display:none}map{display:inline}"
    "body{margin:8px}p,dl,ul,ol,menu,dir,blockquote,figure,pre,xmp,plaintext{margin:1em 0}ul ul,ul ol,ol ul,ol ol,menu ul{margin:0}blockquote,figure{margin-left:40px;margin-right:40px}dd{margin-left:40px}"
    "h1{font-size:2em;margin:.67em 0}h2{font-size:1.5em;margin:.83em 0}h3{font-size:1.17em;margin:1em 0}h4{margin:1.33em 0}h5{font-size:.83em;margin:1.67em 0}h6{font-size:.67em;margin:2.33em 0}h1,h2,h3,h4,h5,h6,b,strong,th,optgroup{font-weight:700}h1,h2{line-height:1.25}"
    "i,em,cite,var,dfn,address{font-style:italic}code,kbd,samp,tt,pre,xmp,plaintext{font-family:monospace;font-size:.9em}pre code,pre kbd,pre samp,pre tt,code code{font-size:1em}pre,xmp,plaintext{white-space:pre;overflow-x:auto}"
    "u,ins{text-decoration:underline}s,strike,del{text-decoration:line-through}small,sub,sup{font-size:.83em}big{font-size:1.2em}sub{vertical-align:sub}sup{vertical-align:super}mark{background:mark;color:marktext}abbr[title]{text-decoration:underline}q::before{content:open-quote}q::after{content:close-quote}center{text-align:-webkit-center}"
    "a:link{color:linktext;text-decoration:underline}a:visited{color:visitedtext}hr{border:0;border-top:1px solid;border-color:color-mix(in srgb,currentcolor 25%,transparent);margin:.6em 0}ul,ol,menu,dir{padding-left:40px}ul,menu,dir{list-style-type:disc}ol{list-style-type:decimal}ul ul,ol ul{list-style-type:circle}ul ul ul,ol ul ul,ul ol ul,ol ol ul{list-style-type:square}li{display:list-item}"
    "table{display:table;border-spacing:2px;text-indent:0;}tr{display:table-row;vertical-align:inherit}thead,tbody,tfoot{display:table-row-group;vertical-align:middle}td,th{display:table-cell;padding:1px;vertical-align:inherit}th{text-align:center}caption{display:table-caption;text-align:center}"
    "fieldset{border:1px solid buttonborder;border-radius:8px;padding:.5em .9em .8em;margin:0 2px}legend{padding:0 4px;font-weight:600}summary{display:list-item;list-style:disclosure-closed inside}details>summary:first-of-type{cursor:pointer}details[open]>summary{list-style-type:disclosure-open}"
    "input,select,textarea,button,meter,progress{display:inline-block;font-size:13.5px;font-family:sans-serif;font-weight:400;font-style:normal;line-height:normal;letter-spacing:normal;word-spacing:0;text-transform:none;text-indent:0;text-align:start;color:fieldtext;box-sizing:border-box;margin:1px;white-space:nowrap}"
    "input,select,textarea{background:field;border:1px solid buttonborder;border-radius:6px;padding:4px 7px}textarea{white-space:pre-wrap;vertical-align:bottom}select{padding-right:22px}button,input[type=submit],input[type=button],input[type=reset]{background:buttonface;color:buttontext;border:1px solid buttonborder;border-radius:7px;padding:5px 13px;text-align:center}button{white-space:normal}"
    "input[type=checkbox],input[type=radio],input[type=range],input[type=color]{border:0;padding:0;background:transparent;margin:3px 4px}input[type=image]{border:0;padding:0;background:transparent}input[type=hidden]{display:none}option,optgroup{display:none}"
    "img,svg,video,audio,iframe,canvas,object,embed{display:inline-block}iframe,video,audio{border:1px solid buttonborder;border-radius:8px}picture{display:inline}noscript{display:inline}slot{display:contents}wbr{display:inline}ruby{display:inline}rt{font-size:.5em}rp{display:none}frame{display:block;margin:8px}";

struct sheet *css_new(struct arena *a, bool quirks) {
    struct sheet *s = calloc(1, sizeof(*s));
    s->a = a;
    s->ua = true;
    css_add(s, UA, sizeof(UA) - 1, "", NULL, -1e9, NULL, NULL);
    if (quirks) {
        static const char Q[] =
            "table{text-align:start;line-height:normal;font-weight:400;font-size:16px;font-style:normal;white-space:normal}";
        css_add(s, Q, sizeof(Q) - 1, "", NULL, -1e8, NULL, NULL);
    }
    s->ua = false;
    s->quirks = quirks;
    return s;
}

bool css_uses_state(const struct sheet *s) { return s->uses_state; }

void css_free(struct sheet *s) {
    if (s) {
        arena_free(&s->st);
        free(s);
    }
}

bool css_dark(const struct sheet *s) { return s->scheme; }

bool css_media_changed(struct sheet *s, const struct media *m) {
    for (struct mq *q = s->mqs; q; q = q->all)
        if (m_eval(m, q->q) != q->on) return true;
    return false;
}

// ---- variables ----------------------------------------------------------------------------------
static const char *var_get(const struct vars *v, u32 k) {
    for (; v; v = v->up)
        for (u32 h = k & (v->cap - 1); v->t[h].k; h = (h + 1) & (v->cap - 1))
            if (v->t[h].k == k) return v->t[h].v;
    return NULL;
}

static void var_set(struct vars *v, u32 k, const char *s) {
    u32 h = k & (v->cap - 1);
    while (v->t[h].k && v->t[h].k != k) h = (h + 1) & (v->cap - 1);
    v->t[h].k = k;
    v->t[h].v = s;
}

struct sbuf {
    char *b;
    int n, cap;
};

static bool out(struct sbuf *o, const char *s, int n) {
    if (o->n + n > 65536) return false;
    if (o->n + n + 1 > o->cap) o->b = realloc(o->b, o->cap = (o->n + n + 256) * 2);
    memcpy(o->b + o->n, s, n);
    o->n += n;
    o->b[o->n] = 0;
    return true;
}

// puts the values of var(--x, …) into the text; false when one is missing
static bool expand(const struct vars *v, const char *s, struct sbuf *o, int depth) {
    if (depth > 24) return false;
    while (*s) {
        const char *a = strstr(s, "var("), *b = strstr(s, "env(");
        if (b && (!a || b < a)) a = b;
        if (!a) return out(o, s, strlen(s));
        bool env = *a == 'e';
        if (a > s && (isalnum((u8)a[-1]) || a[-1] == '-')) {
            if (!out(o, s, a + 4 - s)) return false;
            s = a + 4;
            continue;
        }
        if (!out(o, s, a - s)) return false;
        const char *n = a + 4;
        while (isspace((u8)*n)) n++;
        const char *e = n;
        while (*e && *e != ',' && *e != ')' && !isspace((u8)*e)) e++;
        const char *f = e;
        while (isspace((u8)*f)) f++;
        const char *z = scan((char *)f + (*f == ','), ")");
        const char *val = env ? NULL : var_get(v, hash(n, e - n));
        if (val && !strstr(val, "var(")) {
            if (!out(o, val, strlen(val))) return false;
        } else if (val) {
            if (!expand(v, val, o, depth + 1)) return false;
        } else if (*f == ',') {
            char *t = strndup(f + 1, z - f - 1);
            bool ok = expand(v, t, o, depth + 1);
            free(t);
            if (!ok) return false;
        } else if (env) {
            if (!out(o, "0px", 3)) return false;
        } else return false;
        s = *z ? z + 1 : z;
    }
    return true;
}

const char *css_vars(const struct style *s, const char *v) {
    static struct sbuf o;
    if (!s || !strstr(v, "var(")) return v;
    o.n = 0;
    if (o.b) *o.b = 0;
    return expand(s->vars, v, &o, 0) && o.b ? o.b : "";
}

// ---- one declaration ----------------------------------------------------------------------------
static int pick_word(const char *v, const char *list) {
    int i = 0, n = strlen(v);
    for (const char *p = list; *p; i++) {
        int k = strcspn(p, "|");
        if (k == n && !strncasecmp(p, v, n)) return i;
        p += k;
        if (*p) p++;
    }
    return -1;
}

static bool one_color(struct cx *c, const char *v, color *o) { return css_color(v, c->st->col, o); }

static bool line_style(const char *w, u8 *o) {
    int i = pick_word(w, "none|hidden|solid|dashed|dotted|double|groove|ridge|inset|outset");
    if (i < 0) return false;
    *o = i < 2 ? 0 : i == 3 ? 2 : i == 4 ? 3 : i == 5 ? 4 : 1;
    return true;
}

static bool line_width(struct cx *c, const char *w, float *o) {
    int i = pick_word(w, "thin|medium|thick");
    if (i >= 0) {
        *o = i == 0 ? 1 : i == 1 ? 3 : 5;
        return true;
    }
    return pixels(c, w, 0, o);
}

static void border(struct cx *c, const char *v, int mask) {
    float w = 3;
    u8 s = 0;
    color k = c->st->col;
    char t[256];
    while (css_word(&v, t, sizeof(t)))
        if (!line_style(t, &s) && !line_width(c, t, &w) && !one_color(c, t, &k)) return;
    for (int i = 0; i < 4; i++)
        if (mask >> i & 1) {
            c->st->bw[i] = w;
            c->st->bstyle[i] = s;
            c->st->bcol[i] = k;
        }
}

static int sides(const char *v, char t[4][160]) {
    int n = 0;
    while (n < 4 && css_word(&v, t[n], 160))
        if (*t[n] != ',') n++;
    if (!n) return 0;
    if (n == 1) strcpy(t[1], t[0]);
    if (n < 3) strcpy(t[2], t[0]);
    if (n < 4) strcpy(t[3], t[1]);
    return n;
}

static void lens(struct cx *c, const char *v, struct length *o, bool neg) {
    char t[4][160];
    if (!sides(v, t)) return;
    struct length l[4];
    for (int i = 0; i < 4; i++)
        if (!length(c, t[i], &l[i]) || (!neg && l[i].k == L_LEN && l[i].px < 0 && !l[i].pc)) return;
    memcpy(o, l, sizeof(l));
}

static void two(struct cx *c, const char *v, struct length *a, struct length *b) {
    char t[4][160];
    struct length l[2];
    if (sides(v, t) && length(c, t[0], &l[0]) && length(c, t[1], &l[1])) {
        *a = l[0];
        *b = l[1];
    }
}

static void one_len(struct cx *c, const char *v, struct length *o) {
    struct length l;
    if (length(c, v, &l)) *o = l;
}

// percentages are negative
static void radii(struct cx *c, const char *v, float *r) {
    char t[4][160];
    if (!sides(v, t)) return;
    for (int i = 0; i < 4; i++) {
        if (*t[i] == '/') return;
        struct length l;
        if (!length(c, t[i], &l)) return;
        r[i] = l.k == L_LEN && l.pc ? -l.pc : css_len(l, 0);
    }
}

static const char *url_of(struct cx *c, const char *w) {  // url("…") made absolute, NULL when it is none
    if (strncasecmp(w, "url(", 4)) return NULL;
    const char *u = w + 4;
    while (isspace((u8)*u)) u++;
    int n = strlen(u);
    while (n && (isspace((u8)u[n - 1]) || u[n - 1] == ')')) n--;
    if (n > 1 && (*u == '"' || *u == '\'')) {
        u++;
        n -= 2;
    }
    if (n <= 0 || *u == '#') return NULL;
    if (!strncasecmp(u, "data:", 5)) return keep(&c->s->st, u, n);
    char r[2048], f[2048];
    if (n >= (int)sizeof(r)) return NULL;
    memcpy(r, u, n);
    r[n] = 0;
    return url_join(c->base ? c->base : "", r, f, sizeof(f)) ? NULL : keep(&c->s->st, f, -1);
}

static bool gradient(struct cx *c, const char *w) {  // the first and the last colour are enough
    const char *p = strstr(w, "gradient(");
    if (!p) return false;
    bool lin = strcasestr(w, "linear-") != NULL;
    char in[2048];
    snprintf(in, sizeof(in), "%s", p + 9);
    char *z = strrchr(in, ')');
    if (z) *z = 0;
    color a = 0, b = 0;
    int n = 0;
    float ang = 180;
    const char *q = in;
    char t[256];
    bool to = false;
    float dx = 0, dy = 0;
    while (css_word(&q, t, sizeof(t))) {
        color k;
        if (is(t, "to")) {
            to = true;
            continue;
        }
        if (to && *t != ',') {
            if (is(t, "left")) dx = -1;
            if (is(t, "right")) dx = 1;
            if (is(t, "top")) dy = -1;
            if (is(t, "bottom")) dy = 1;
            continue;
        }
        if (*t == ',') {
            to = false;
            continue;
        }
        if (!n && (isdigit((u8)*t) || *t == '-')) {
            const char *e;
            float v = number(t, &e);
            if (!strncasecmp(e, "deg", 3)) {
                ang = v;
                continue;
            }
            if (!strncasecmp(e, "turn", 4)) {
                ang = v * 360;
                continue;
            }
        }
        if (one_color(c, t, &k)) {
            if (!n) a = k;
            b = k;
            n++;
        }
    }
    if (!n) return false;
    if (dx || dy) ang = atan2f(dx, -dy) * 57.29578f;
    if (!(a >> 24)) a = b & 0xFFFFFF;
    else if (!(b >> 24)) b = a & 0xFFFFFF;
    c->st->grad[0] = a;
    c->st->grad[1] = b;
    c->st->grad_angle = ang;
    c->st->grad_kind = lin ? 1 : 2;
    return true;
}

static void position(struct cx *c, const char *w, int *k) {
    struct style *s = c->st;
    struct length l;
    int i = pick_word(w, "left|right|top|bottom|center");
    if (i == 0 || i == 1) {
        s->bg_x = (struct length){ .pc = i * 100, .k = L_LEN };
        *k = MAX(*k, 1);
        return;
    }
    if (i == 2 || i == 3) {
        s->bg_y = (struct length){ .pc = (i - 2) * 100, .k = L_LEN };
        if (!*k) *k = 1;
        return;
    }
    if (i == 4) l = (struct length){ .pc = 50, .k = L_LEN };
    else if (!length(c, w, &l) || !is_len(l)) return;
    if (!*k) {
        s->bg_x = l;
        if (s->bg_y.k == L_LEN && !s->bg_y.pc && !s->bg_y.px) s->bg_y = (struct length){ .pc = 50, .k = L_LEN };
    } else s->bg_y = l;
    ++*k;
}

static void size_bg(struct cx *c, const char *v) {
    struct style *s = c->st;
    char w[160];
    int k = 0;
    while (k < 2 && css_word(&v, w, sizeof(w)) && *w != ',') {
        if (is(w, "cover")) {
            s->bg_fit = 1;
            return;
        }
        if (is(w, "contain")) {
            s->bg_fit = 2;
            return;
        }
        struct length l;
        if (length(c, w, &l)) {
            if (!k) {
                s->bg_w = l;
                s->bg_h = (struct length){ .k = L_AUTO };
            } else s->bg_h = l;
            k++;
        }
    }
    if (k) s->bg_fit = 3;
}

static void mask_size(struct cx *c, const char *v) {
    struct style *s = c->st;
    struct length w = s->bg_w, h = s->bg_h;
    u8 f = s->bg_fit;
    s->bg_fit = 0;
    size_bg(c, v);
    s->mask_fit = s->bg_fit;
    s->mask_w = s->bg_w;
    s->mask_h = s->bg_h;
    s->bg_w = w;
    s->bg_h = h;
    s->bg_fit = f;
}

static bool repeat_bg(struct style *s, const char *w) {
    int i = pick_word(w, "repeat|repeat-x|repeat-y|no-repeat|space|round");
    if (i < 0) return false;
    s->bg_rep = i == 1 ? 1 : i == 2 ? 2 : i == 3 ? 0 : 3;
    return true;
}

static void background(struct cx *c, const char *v) {
    struct style *s = c->st;
    s->bg = 0;
    s->bg_img = NULL;
    s->grad_kind = 0;
    s->bg_fit = 0;
    s->bg_rep = 3;
    s->bg_x = s->bg_y = PXL(0);
    char w[4096];
    bool size = false;
    int pos = 0, layer = 0;
    color k;
    char sz[340] = "";
    while (css_word(&v, w, sizeof(w))) {
        if (*w == ',') {
            layer++;
            size = false;
            if (*sz && layer == 1) size_bg(c, sz);
            continue;
        }
        if (*w == '/') {
            size = true;
            continue;
        }
        const char *u;
        if (!strncasecmp(w, "url(", 4)) {
            if (!s->bg_img && (u = url_of(c, w))) s->bg_img = u;
        } else if (strcasestr(w, "gradient(")) {
            if (!s->grad_kind) gradient(c, w);
        } else if (one_color(c, w, &k)) s->bg = k;
        else if (layer) continue;
        else if (repeat_bg(s, w)) continue;
        else if (size) snprintf(sz + strlen(sz), sizeof(sz) - strlen(sz), "%s ", w);
        else position(c, w, &pos);
    }
    if (*sz && !layer) size_bg(c, sz);
}

static void family(struct style *s, const char *v) {
    static const char *const SERIF[] = { "serif", "times", "georgia", "cambria", "palatino", "garamond", "libertine",
        "merriweather", "baskerville", "charter", "iowan", "lora", "playfair", "noto serif", "source serif", "pt serif",
        "ui-serif", "bookman", "didot", "crimson", "tiempos", "freight", "cheltenham", "utopia" },
                             *const MONO[] = { "monospace", "courier", "consolas", "menlo", "monaco", "mono", "sfmono",
                                 "fira code", "source code", "hack", "inconsolata", "ui-monospace", "lucida console" };
    char w[160];
    while (*v) {
        const char *e = scan((char *)v, ",");
        int n = MIN((int)(e - v), 159);
        memcpy(w, v, n);
        w[n] = 0;
        for (char *z = w; *z; z++) *z = tolower((u8)*z);
        v = *e ? e + 1 : e;
        if (strstr(w, "icon") || strstr(w, "awesome") || strstr(w, "material symbols") || strstr(w, "glyph")) {
            s->family = FA_ICONS;
            return;
        }
        if (strstr(w, "sans") || strstr(w, "arial") || strstr(w, "helvetica") || strstr(w, "system-ui") ||
            strstr(w, "inter") || strstr(w, "roboto") || strstr(w, "verdana") || strstr(w, "segoe") ||
            strstr(w, "apple-system")) {
            s->family = FA_SANS;
            return;
        }
        for (int i = 0; i < LEN(MONO); i++)
            if (strstr(w, MONO[i])) {
                s->family = FA_MONO;
                return;
            }
        for (int i = 0; i < LEN(SERIF); i++)
            if (strstr(w, SERIF[i])) {
                s->family = FA_SERIF;
                return;
            }
    }
}

static bool font_size(struct cx *c, const char *v, float *o) {
    float up = c->up->fs;
    static const float K[] = { 9, 10, 13, 16, 18, 24, 32, 48 };
    int i = pick_word(v, "xx-small|x-small|small|medium|large|x-large|xx-large|xxx-large");
    if (i >= 0) {
        *o = K[i];
        return true;
    }
    if (is(v, "smaller") || is(v, "larger")) {
        *o = up * (is(v, "smaller") ? 0.83f : 1.2f);
        return true;
    }
    struct cx q = *c;
    q.em = up;
    float f;
    if (!pixels(&q, v, up, &f) || f < 0) return false;
    *o = MIN(f, 2000);
    return true;
}

static bool font_weight(struct cx *c, const char *v) {
    float n;
    if (is(v, "bold")) c->st->weight = 7;
    else if (is(v, "normal")) c->st->weight = 4;
    else if (is(v, "bolder")) c->st->weight = c->up->weight < 6 ? 7 : 9;
    else if (is(v, "lighter")) c->st->weight = c->up->weight > 5 ? 4 : 1;
    else if (plain_num(c, v, &n) && n >= 1 && n <= 1000) c->st->weight = (n + 50) / 100;
    else return false;
    return true;
}

static void line_height(struct cx *c, const char *v) {
    float n;
    if (is(v, "normal")) c->st->lh = 0;
    else if (plain_num(c, v, &n)) c->st->lh = n > 0 ? -n : -0.01f;
    else if (pixels(c, v, c->em, &n)) c->st->lh = n > 0 ? n : 0.01f;
}

static void font(struct cx *c, const char *v) {
    struct style *s = c->st;
    char w[160];
    s->italic = 0;
    s->weight = 4;
    s->lh = 0;
    float f;
    while (css_word(&v, w, sizeof(w))) {
        if (is(w, "italic") || is(w, "oblique")) {
            s->italic = 1;
            continue;
        }
        if (is(w, "normal") || is(w, "small-caps") || is(w, "condensed") || is(w, "expanded")) continue;
        if (!strpbrk(w, "%pxemrtvwh(") && font_weight(c, w)) continue;
        if (is(w, "bold") || is(w, "bolder") || is(w, "lighter")) {
            font_weight(c, w);
            continue;
        }
        if (font_size(c, w, &f)) {
            s->fs = f;
            while (isspace((u8)*v)) v++;
            if (*v == '/') {
                v++;
                if (css_word(&v, w, sizeof(w))) {
                    struct cx q = *c;
                    q.em = f;
                    line_height(&q, w);
                }
            }
            s->family = FA_SANS;
            family(s, v);
            return;
        }
        if (is(w, "caption") || is(w, "menu") || is(w, "message-box")) return;
    }
}

static int align_of(const char *v) {
    char w[64];
    if (!css_word(&v, w, sizeof(w))) return -1;
    if (is(w, "safe") || is(w, "unsafe") || is(w, "first") || is(w, "last") || is(w, "legacy"))
        if (!css_word(&v, w, sizeof(w))) return -1;
    static const struct {
        const char *n;
        u8 v;
    } A[] = { { "auto", AL_AUTO }, { "normal", AL_AUTO }, { "start", AL_START }, { "flex-start", AL_START },
        { "self-start", AL_START }, { "left", AL_START }, { "end", AL_END }, { "flex-end", AL_END },
        { "self-end", AL_END }, { "right", AL_END }, { "center", AL_CENTER }, { "stretch", AL_STRETCH },
        { "baseline", AL_BASE }, { "space-between", AL_BETWEEN }, { "space-around", AL_AROUND },
        { "space-evenly", AL_EVENLY } };
    for (int i = 0; i < LEN(A); i++)
        if (is(w, A[i].n)) return A[i].v;
    return -1;
}

static bool track(struct cx *c, const char *w, struct track *t) {  // "1fr", "minmax(0, 1fr)", "200px", "auto"
    memset(t, 0, sizeof(*t));
    t->min.k = t->max.k = L_AUTO;
    const char *e;
    if (isdigit((u8)*w) || *w == '.') {
        float v = number(w, &e);
        if (is(e, "fr")) {
            t->fr = v;
            return true;
        }
    }
    if (!strncasecmp(w, "minmax(", 7)) {
        char in[256];
        snprintf(in, sizeof(in), "%s", w + 7);
        char *z = strrchr(in, ')');
        if (z) *z = 0;
        char *m = scan(in, ",");
        if (!*m) return false;
        *m = 0;
        struct track a, b;
        char x[128], y[128];
        const char *p = in, *q = m + 1;
        if (!css_word(&p, x, sizeof(x)) || !css_word(&q, y, sizeof(y)) || !track(c, x, &a) || !track(c, y, &b))
            return false;
        t->min = a.min;
        t->max = b.max;
        t->fr = b.fr;
        if (b.fr && a.min.k == L_AUTO) t->min.k = L_AUTO;
        return true;
    }
    if (!strncasecmp(w, "fit-content(", 12)) {
        struct length l;
        if (length(c, w, &l)) {
            t->max = l;
            return true;
        }
        return false;
    }
    struct length l;
    if (!length(c, w, &l)) return false;
    t->min = t->max = l;
    return true;
}

struct tl {
    struct track t[256];
    struct gname nm[200];
    int n, nn, fill;
    bool fit;
};

static void track_list(struct cx *c, const char *v, struct tl *o, int depth) {
    char w[1024];
    while (o->n < 200 && css_word(&v, w, sizeof(w))) {
        if (*w == ',' || *w == '/') continue;
        if (*w == '[') {
            for (char *p = w + 1; *p && *p != ']';) {
                int n = strcspn(p, " \t\n\r\f]");
                if (n && o->nn < LEN(o->nm)) o->nm[o->nn++] = (struct gname){ keep(&c->s->st, p, n), o->n };
                p += n;
                while (isspace((u8)*p)) p++;
            }
            continue;
        }
        if (!strncasecmp(w, "repeat(", 7) && depth < 3) {
            char *z = strrchr(w, ')');
            if (z) *z = 0;
            char *m = scan(w + 7, ",");
            if (!*m) continue;
            *m = 0;
            char k[32];
            const char *p = w + 7;
            if (!css_word(&p, k, sizeof(k))) continue;
            bool a = !strncasecmp(k, "auto-fi", 7);
            int times = a ? 1 : MIN(atoi(k), 100);
            if (a) {
                o->fill = o->n;
                o->fit = !strncasecmp(k, "auto-fit", 8);
            }
            for (int i = 0; i < times; i++) track_list(c, m + 1, o, depth + 1);
            continue;
        }
        if (track(c, w, &o->t[o->n])) o->n++;
    }
}

static struct grid *tracks(struct cx *c, const char *v) {
    if (is(v, "none") || is(v, "auto") || is(v, "subgrid")) return NULL;
    static struct tl o;
    o.n = o.nn = 0;
    o.fill = -1;
    o.fit = false;
    track_list(c, v, &o, 0);
    if (!o.n) return NULL;
    struct arena *a = &c->s->st;
    struct grid *g = get(a, sizeof(*g));
    g->n = o.n;
    g->fill = o.fill;
    g->fit = o.fit;
    g->t = get(a, o.n * sizeof(*g->t));
    memcpy(g->t, o.t, o.n * sizeof(*g->t));
    g->nnames = o.nn;
    if (o.nn) {
        g->names = get(a, o.nn * sizeof(*g->names));
        memcpy(g->names, o.nm, o.nn * sizeof(*g->names));
    }
    return g;
}

static struct grid *areas(struct cx *c, const char *v) {  // "a a" "b c"
    const char *cell[400];
    int rows = 0, cols = 0, k = 0;
    while (*v) {
        while (*v && *v != '"' && *v != '\'') v++;
        if (!*v) break;
        char q = *v++;
        int n = 0;
        while (*v && *v != q) {
            while (isspace((u8)*v)) v++;
            int l = 0;
            while (v[l] && v[l] != q && !isspace((u8)v[l])) l++;
            if (!l) break;
            if (k < 400 && (!rows || n < cols)) {
                cell[k++] = *v == '.' ? "" : keep(&c->s->st, v, l);
                n++;
            }
            v += l;
        }
        if (*v) v++;
        if (!rows) cols = n;
        else
            while (n < cols && k < 400) {
                cell[k++] = "";
                n++;
            }
        if (n < cols || !cols) break;
        rows++;
    }
    if (!rows) return NULL;
    struct grid *g = get(&c->s->st, sizeof(*g));
    g->fill = -1;
    g->rows = rows;
    g->cols = cols;
    g->area = get(&c->s->st, rows * cols * sizeof(char *));
    memcpy(g->area, cell, rows * cols * sizeof(char *));
    return g;
}

// "3", "-1", "span 2", "main-start", "wide 2", "auto"
static void grid_line(struct cx *c, const char *v, struct gline *o) {
    char w[64];
    *o = (struct gline){ 0 };
    while (css_word(&v, w, sizeof(w)) && !is(w, "auto")) {
        const char *e;
        float f = number(w, &e);
        if (is(w, "span")) o->span = 1;
        else if (e != w) o->n = clampf(f, -900, 900);
        else o->name = keep(&c->s->st, w, -1);
    }
    if (o->span) {
        o->span = clampf(o->n, 1, 500);
        o->n = 0;
    }
}

static void grid_lines(struct cx *c, const char *v, struct gline *a, struct gline *b) {
    char t[256];
    snprintf(t, sizeof(t), "%s", v);
    char *s = strchr(t, '/');
    if (s) *s++ = 0;
    grid_line(c, t, a);
    if (s) grid_line(c, s, b);
    else *b = a->name && !a->n && !a->span ? *a : (struct gline){ 0 };
}

static const char *content(struct cx *c, const char *v) {  // NULL: there is no such element
    if (is(v, "none") || is(v, "normal")) return NULL;
    struct sbuf o = { 0 };
    out(&o, "", 0);
    char w[1024];
    while (css_word(&v, w, sizeof(w))) {
        if (*w == '/') break;
        if (*w == '"' || *w == '\'') {
            int n = strlen(w);
            if (n > 1 && w[n - 1] == *w) w[--n] = 0;
            char *p = w + 1;
            while (*p) {
                if (*p == '\\' && p[1]) {
                    p++;
                    if (isxdigit((u8)*p)) {
                        u32 k = 0;
                        for (int i = 0; i < 6 && isxdigit((u8)*p); i++, p++)
                            k = k * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
                        if (isspace((u8)*p)) p++;
                        char b[8];
                        int l = utf8_put(b, k && k < 0x110000 ? k : 0xFFFD);
                        out(&o, b, l);
                    } else if (*p == '\n') p++;
                    else out(&o, p++, 1);
                } else out(&o, p++, 1);
            }
        } else if (!strncasecmp(w, "attr(", 5)) {
            char a[64];
            char *p = w + 5;
            while (isspace((u8)*p)) p++;
            ident(&p, a, sizeof(a));
            const char *x = c->n ? attr(c->n, a) : NULL;
            if (x) out(&o, x, strlen(x));
        } else if (is(w, "open-quote")) out(&o, "“", 3);
        else if (is(w, "close-quote")) out(&o, "”", 3);
    }
    const char *r = keep(&c->s->st, o.b, o.n);
    free(o.b);
    return r;
}

static void shadows(struct cx *c, const char *v) {
    c->st->shadow = NULL;
    if (is(v, "none")) return;
    struct shade **t = &c->st->shadow;
    char w[160];
    struct shade s = { .c = 0x40000000 };
    int k = 0, n = 0;
    bool any = false;
    for (;;) {
        bool more = css_word(&v, w, sizeof(w));
        if (!more || *w == ',') {
            if (any && k >= 2 && n++ < 6 && s.c >> 24) {
                *t = get(&c->s->st, sizeof(s));
                **t = s;
                t = &(*t)->next;
            }
            s = (struct shade){ .c = 0x40000000 };
            k = 0;
            any = false;
            if (!more) break;
            continue;
        }
        float f;
        any = true;
        if (is(w, "inset")) s.inset = true;
        else if (pixels(c, w, 0, &f)) {
            if (k == 0) s.x = f;
            else if (k == 1) s.y = f;
            else if (k == 2) s.blur = MAX(f, 0);
            else if (k == 3) s.spread = f;
            k++;
        } else one_color(c, w, &s.c);
    }
}

static void transform(struct cx *c, const char *v) {
    struct style *s = c->st;
    s->tx = s->ty = PXL(0);
    s->moves = false;
    char w[256];
    while (css_word(&v, w, sizeof(w))) {
        char *p = strchr(w, '(');
        if (!p) continue;
        *p++ = 0;
        char *z = strrchr(p, ')');
        if (z) *z = 0;
        char *m = scan(p, ",");
        bool two_ = *m;
        *m = 0;
        struct length a, b = PXL(0);
        char q[128];
        const char *t = p;
        if (is(w, "translate") || is(w, "translatex") || is(w, "translatey") || is(w, "translate3d")) {
            if (!css_word(&t, q, sizeof(q)) || !length(c, q, &a) || !is_len(a)) continue;
            if (two_) {
                char *m2 = scan(m + 1, ",");
                *m2 = 0;
                t = m + 1;
                if (css_word(&t, q, sizeof(q))) length(c, q, &b);
            }
            if (is(w, "translatey")) {
                s->ty = a;
            } else {
                s->tx = a;
                if (two_) s->ty = b;
            }
            s->moves = true;
        } else if (!strncasecmp(w, "scale", 5) && atof(p) == 0 && isdigit((u8)*p)) s->hidden = 1;
    }
}

static int display_of(const char *v) {
    static const struct {
        const char *n;
        u8 d;
    } D[] = { { "none", D_NONE }, { "block", D_BLOCK }, { "inline", D_INLINE }, { "inline-block", D_IBLOCK },
        { "list-item", D_LIST }, { "table", D_TABLE }, { "inline-table", D_ITABLE }, { "table-row", D_ROW },
        { "table-row-group", D_ROWS }, { "table-header-group", D_ROWS }, { "table-footer-group", D_ROWS },
        { "table-cell", D_CELL }, { "table-caption", D_CAPTION }, { "table-column", D_COL },
        { "table-column-group", D_COL }, { "flex", D_FLEX }, { "-webkit-flex", D_FLEX }, { "-ms-flexbox", D_FLEX },
        { "inline-flex", D_IFLEX }, { "-webkit-inline-flex", D_IFLEX }, { "grid", D_GRID }, { "inline-grid", D_IGRID },
        { "contents", D_CONTENTS }, { "flow-root", D_BLOCK }, { "-webkit-box", D_BLOCK },
        { "-webkit-inline-box", D_IBLOCK }, { "ruby", D_INLINE }, { "ruby-text", D_INLINE }, { "block flow", D_BLOCK },
        { "block flex", D_FLEX }, { "block grid", D_GRID } };
    for (int i = 0; i < LEN(D); i++)
        if (is(v, D[i].n)) return D[i].d;
    return -1;
}

static void list_type(struct style *s, const char *v) {
    static const struct {
        const char *n;
        u8 t;
    } L[] = { { "none", 0 }, { "disc", 1 }, { "circle", 2 }, { "square", 3 }, { "decimal", 4 },
        { "decimal-leading-zero", 5 }, { "lower-alpha", 6 }, { "lower-latin", 6 }, { "upper-alpha", 7 },
        { "upper-latin", 7 }, { "lower-roman", 8 }, { "upper-roman", 9 }, { "lower-greek", 10 },
        { "disclosure-closed", 11 }, { "disclosure-open", 12 } };
    for (int i = 0; i < LEN(L); i++)
        if (is(v, L[i].n)) {
            s->list = L[i].t;
            return;
        }
    if (*v == '"' || *v == '\'') s->list = 0;
}

static void deco(struct cx *c, const char *v) {
    struct style *s = c->st;
    char w[160];
    u8 d = 0;
    color k;
    s->dcol = 0;
    while (css_word(&v, w, sizeof(w))) {
        if (is(w, "underline")) d |= 1;
        else if (is(w, "line-through")) d |= 2;
        else if (is(w, "overline")) d |= 4;
        else if (one_color(c, w, &k)) s->dcol = k;
    }
    s->deco = d;
}

static void clip_of(const char *v, u8 *o) {
    int i = pick_word(v, "visible|hidden|clip|auto|scroll|overlay");
    if (i >= 0) *o = i == 0 ? 0 : i < 3 ? 1 : 2;
}

static void copy(struct style *d, const struct style *s, int p) {  // inherit, initial, unset
#define C(f) memcpy(&d->f, &s->f, sizeof(d->f))
    switch (p) {
    case PR_color: C(col); break;
    case PR_font:
        C(fs);
        C(lh);
        C(weight);
        C(italic);
        C(family);
        break;
    case PR_font_size: C(fs); break;
    case PR_font_family: C(family); break;
    case PR_font_weight: C(weight); break;
    case PR_font_style: C(italic); break;
    case PR_line_height: C(lh); break;
    case PR_display: C(display); break;
    case PR_position: C(pos); break;
    case PR_float: C(flt); break;
    case PR_clear: C(clr); break;
    case PR_visibility: C(hidden); break;
    case PR_white_space:
    case PR_text_wrap: C(ws); break;
    case PR_text_align:
        C(align);
        C(xcenter);
        break;
    case PR_vertical_align:
        C(valign);
        C(vlen);
        break;
    case PR_text_transform: C(upper); break;
    case PR_text_decoration:
    case PR_text_decoration_line:
        C(deco);
        C(dcol);
        break;
    case PR_background:
        C(bg);
        C(bg_img);
        C(grad);
        C(grad_kind);
        C(bg_fit);
        break;
    case PR_background_color: C(bg); break;
    case PR_background_image:
        C(bg_img);
        C(grad);
        C(grad_kind);
        break;
    case PR_width:
    case PR_inline_size: C(w); break;
    case PR_height:
    case PR_block_size: C(h); break;
    case PR_min_width: C(minw); break;
    case PR_max_width: C(maxw); break;
    case PR_min_height: C(minh); break;
    case PR_max_height: C(maxh); break;
    case PR_margin: C(m); break;
    case PR_margin_top: C(m[0]); break;
    case PR_margin_right: C(m[1]); break;
    case PR_margin_bottom: C(m[2]); break;
    case PR_margin_left: C(m[3]); break;
    case PR_padding: C(p); break;
    case PR_padding_top: C(p[0]); break;
    case PR_padding_right: C(p[1]); break;
    case PR_padding_bottom: C(p[2]); break;
    case PR_padding_left: C(p[3]); break;
    case PR_top: C(inset[0]); break;
    case PR_right: C(inset[1]); break;
    case PR_bottom: C(inset[2]); break;
    case PR_left: C(inset[3]); break;
    case PR_inset: C(inset); break;
    case PR_border:
        C(bw);
        C(bstyle);
        C(bcol);
        break;
    case PR_border_color: C(bcol); break;
    case PR_border_width: C(bw); break;
    case PR_border_style: C(bstyle); break;
    case PR_border_radius: C(r); break;
    case PR_border_collapse: C(collapse); break;
    case PR_border_spacing: C(bspace); break;
    case PR_box_sizing: C(border_box); break;
    case PR_box_shadow: C(shadow); break;
    case PR_opacity: C(opacity); break;
    case PR_overflow:
        C(clip_x);
        C(clip_y);
        break;
    case PR_overflow_x: C(clip_x); break;
    case PR_overflow_y: C(clip_y); break;
    case PR_z_index:
        C(z);
        C(z_auto);
        break;
    case PR_list_style:
    case PR_list_style_type:
        C(list);
        C(list_in);
        break;
    case PR_letter_spacing: C(spacing); break;
    case PR_word_spacing: C(wspacing); break;
    case PR_text_indent: C(indent); break;
    case PR_word_break:
    case PR_overflow_wrap:
    case PR_word_wrap: C(brk); break;
    case PR_flex:
        C(grow);
        C(shrink);
        C(basis);
        break;
    case PR_flex_direction: C(fdir); break;
    case PR_flex_wrap: C(fwrap); break;
    case PR_align_items: C(items); break;
    case PR_align_self: C(self); break;
    case PR_justify_content: C(justify); break;
    case PR_gap: C(gap); break;
    case PR_grid_template_columns: C(cols); break;
    case PR_grid_template_rows: C(rows); break;
    case PR_grid_area: C(gl); break;
    case PR_content: C(content); break;
    case PR_transform:
        C(tx);
        C(ty);
        C(moves);
        break;
    case PR_mask:
    case PR_mask_image: C(mask); break;
    case PR_mask_size:
        C(mask_fit);
        C(mask_w);
        C(mask_h);
        break;
    case PR_object_fit: C(fit); break;
    case PR_aspect_ratio: C(ratio); break;
    case PR_order: C(order); break;
    }
}

static bool inherits(int p) {
    switch (p) {
    case PR_color:
    case PR_font:
    case PR_font_size:
    case PR_font_family:
    case PR_font_weight:
    case PR_font_style:
    case PR_line_height:
    case PR_visibility:
    case PR_white_space:
    case PR_text_align:
    case PR_text_transform:
    case PR_border_collapse:
    case PR_border_spacing:
    case PR_list_style:
    case PR_list_style_type:
    case PR_letter_spacing:
    case PR_word_spacing:
    case PR_text_indent:
    case PR_word_break:
    case PR_overflow_wrap: return true;
    }
    return false;
}

static void start(struct style *s, const struct style *up, const struct style *ini);

static void set(struct cx *c, int p, const char *v) {
    struct style *s = c->st;
    float f;
    color k;
    int i;
    char w[256];
    const char *q = v;
    if ((*v | 32) == 'i' || (*v | 32) == 'u' || (*v | 32) == 'r') {
        if (is(v, "inherit")) {
            copy(s, c->up, p);
            return;
        }
        if (is(v, "initial")) {
            copy(s, &c->s->initial, p);
            return;
        }
        if (is(v, "unset") || is(v, "revert") || is(v, "revert-layer")) {
            if (is(v, "unset") || inherits(p)) copy(s, inherits(p) ? c->up : &c->s->initial, p);
            return;
        }
    }
    switch (p) {
    case PR_display: {
        if (is(v, "flow-root")) s->root = 1;
        int d = display_of(v);
        if (d >= 0) s->display = d;
        break;
    }
    case PR_position:
        if ((i = pick_word(v, "static|relative|absolute|fixed|sticky|-webkit-sticky")) >= 0)
            s->pos = i == 5 ? PO_STICKY : i;
        break;
    case PR_float:
        if ((i = pick_word(v, "none|left|right|inline-start|inline-end")) >= 0) s->flt = i > 2 ? i - 2 : i;
        break;
    case PR_clear:
        if ((i = pick_word(v, "none|left|right|both|inline-start|inline-end")) >= 0) s->clr = i > 3 ? i - 3 : i;
        break;
    case PR_box_sizing: s->border_box = is(v, "border-box"); break;
    case PR_visibility: s->hidden = !is(v, "visible"); break;
    case PR_opacity: {
        struct length l;
        if (plain_num(c, v, &f)) s->opacity = clampf(f, 0, 1);
        else if (length(c, v, &l) && l.k == L_LEN) s->opacity = clampf(l.pc / 100, 0, 1);
        break;
    }
    case PR_overflow:
        if (css_word(&q, w, sizeof(w))) {
            clip_of(w, &s->clip_x);
            s->clip_y = s->clip_x;
            if (css_word(&q, w, sizeof(w))) clip_of(w, &s->clip_y);
        }
        break;
    case PR_overflow_x: clip_of(v, &s->clip_x); break;
    case PR_overflow_y: clip_of(v, &s->clip_y); break;
    case PR_color: {
        struct sheet *sh = c->s;
        (void)sh;
        if (css_color(v, c->up->col, &k)) s->col = k;
        break;
    }
    case PR__webkit_text_fill_color:
        if (one_color(c, v, &k) && k >> 24 > 40) s->col = k;
        break;
    case PR_color_scheme:
        if (c->n && !c->n->parent) { c->s->scheme = strcasestr(v, "dark") && c->s->m.dark; }
        break;
    case PR_font_size:
        if (font_size(c, v, &f)) s->fs = f;
        break;
    case PR_font: font(c, v); break;
    case PR_font_family:
        s->family = c->up->family;
        family(s, v);
        break;
    case PR_font_weight: font_weight(c, v); break;
    case PR_font_style: s->italic = !strncasecmp(v, "italic", 6) || !strncasecmp(v, "oblique", 7); break;
    case PR_line_height: line_height(c, v); break;
    case PR_letter_spacing:
        if (is(v, "normal")) s->spacing = 0;
        else if (pixels(c, v, c->em, &f)) s->spacing = f;
        break;
    case PR_word_spacing:
        if (is(v, "normal")) s->wspacing = 0;
        else if (pixels(c, v, c->em, &f)) s->wspacing = f;
        break;
    case PR_text_indent:
        one_len(c, v, &s->indent);
        if (!is_len(s->indent)) s->indent = PXL(0);
        break;
    case PR_text_align:
        i = pick_word(v,
            "start|left|end|right|center|justify|-webkit-center|-moz-center|-webkit-left|-webkit-right|match-parent");
        if (i >= 0) {
            s->align = i < 2 || i == 8 ? AL_START : i < 4 || i == 9 ? AL_END : i == 5 ? AL_JUSTIFY : AL_CENTER;
            s->xcenter = i == 6 || i == 7;
        }
        break;
    case PR_vertical_align:
        if ((i = pick_word(v, "baseline|sub|super|top|middle|bottom|text-top|text-bottom")) >= 0) s->valign = i;
        else if (is(v, "inherit")) s->valign = c->up->valign;
        else if (pixels(c, v, c->em * 1.2f, &f)) {
            s->valign = VA_LEN;
            s->vlen = f;
        }
        break;
    case PR_white_space:
        while (css_word(&q, w, sizeof(w)))
            if ((i = pick_word(w, "normal|nowrap|pre|pre-wrap|pre-line|break-spaces")) >= 0)
                s->ws = i == 5 ? WS_PREWRAP : i;
        break;
    case PR_text_wrap:
        if (is(v, "nowrap") && s->ws == WS_NORMAL) s->ws = WS_NOWRAP;
        else if (is(v, "wrap") && s->ws == WS_NOWRAP) s->ws = WS_NORMAL;
        break;
    case PR_text_transform:
        if ((i = pick_word(v, "none|uppercase|lowercase|capitalize")) >= 0) s->upper = i;
        break;
    case PR_text_decoration:
    case PR_text_decoration_line: deco(c, v); break;
    case PR_text_decoration_color:
        if (one_color(c, v, &k)) s->dcol = k;
        break;
    case PR_text_overflow: s->ellipsis = strcasestr(v, "ellipsis") != NULL; break;
    case PR__webkit_line_clamp:
    case PR_line_clamp: s->clamp = plain_num(c, v, &f) ? clampf(f, 0, 250) : 0; break;
    case PR_word_break: s->brk = is(v, "break-all") || is(v, "break-word"); break;
    case PR_overflow_wrap:
    case PR_word_wrap: s->brk = is(v, "anywhere") || is(v, "break-word"); break;
    case PR_list_style: {
        bool typed = false;
        s->list_in = 0;
        while (css_word(&q, w, sizeof(w))) {
            if (is(w, "inside")) s->list_in = 1;
            else if (!is(w, "outside") && strncasecmp(w, "url(", 4)) {
                list_type(s, w);
                typed = true;
            }
        }
        if (!typed) s->list = 1;
        break;
    }
    case PR_list_style_type: list_type(s, v); break;
    case PR_list_style_position: s->list_in = is(v, "inside"); break;
    case PR_background: background(c, v); break;
    case PR_background_color:
        if (one_color(c, v, &k)) s->bg = k;
        break;
    case PR_background_image: {
        char *t = strndup(v, 1 << 16);
        const char *z = t;
        char *b = malloc(1 << 16);
        s->bg_img = NULL;
        s->grad_kind = 0;
        while (css_word(&z, b, 1 << 16)) {
            const char *u;
            if (!s->bg_img && (u = url_of(c, b))) s->bg_img = u;
            else if (!s->grad_kind) gradient(c, b);
        }
        free(b);
        free(t);
        break;
    }
    case PR_mask:
    case PR_mask_image: {
        char *t = strndup(v, 1 << 16);
        const char *z = t;
        char *b = malloc(1 << 16);
        s->mask = NULL;
        s->maskw = NULL;
        while (css_word(&z, b, 1 << 16)) {
            const char *u = s->mask ? NULL : url_of(c, b);
            if (u) s->mask = u;
            else if (*b == '/' && !b[1] && p == PR_mask) mask_size(c, z);
        }
        free(b);
        free(t);
        break;
    }
    case PR_mask_size: mask_size(c, v); break;
    case PR_background_size: size_bg(c, v); break;
    case PR_background_repeat:
        if (css_word(&q, w, sizeof(w))) repeat_bg(s, w);
        break;
    case PR_background_position: {
        int n = 0;
        s->bg_x = s->bg_y = PXL(0);
        while (css_word(&q, w, sizeof(w)) && *w != ',') position(c, w, &n);
        break;
    }
    case PR_border: border(c, v, 15); break;
    case PR_border_top:
    case PR_border_block_start: border(c, v, 1); break;
    case PR_border_right:
    case PR_border_inline_end: border(c, v, 2); break;
    case PR_border_bottom:
    case PR_border_block_end: border(c, v, 4); break;
    case PR_border_left:
    case PR_border_inline_start: border(c, v, 8); break;
    case PR_border_block: border(c, v, 5); break;
    case PR_border_inline: border(c, v, 10); break;
    case PR_border_width: {
        char t[4][160];
        if (sides(v, t))
            for (i = 0; i < 4; i++) line_width(c, t[i], &s->bw[i]);
        break;
    }
    case PR_border_style: {
        char t[4][160];
        if (sides(v, t))
            for (i = 0; i < 4; i++) line_style(t[i], &s->bstyle[i]);
        break;
    }
    case PR_border_color: {
        char t[4][160];
        if (sides(v, t))
            for (i = 0; i < 4; i++) one_color(c, t[i], &s->bcol[i]);
        break;
    }
    case PR_border_top_width: line_width(c, v, &s->bw[0]); break;
    case PR_border_right_width: line_width(c, v, &s->bw[1]); break;
    case PR_border_bottom_width: line_width(c, v, &s->bw[2]); break;
    case PR_border_left_width: line_width(c, v, &s->bw[3]); break;
    case PR_border_top_style: line_style(v, &s->bstyle[0]); break;
    case PR_border_right_style: line_style(v, &s->bstyle[1]); break;
    case PR_border_bottom_style: line_style(v, &s->bstyle[2]); break;
    case PR_border_left_style: line_style(v, &s->bstyle[3]); break;
    case PR_border_top_color: one_color(c, v, &s->bcol[0]); break;
    case PR_border_right_color: one_color(c, v, &s->bcol[1]); break;
    case PR_border_bottom_color: one_color(c, v, &s->bcol[2]); break;
    case PR_border_left_color: one_color(c, v, &s->bcol[3]); break;
    case PR_border_radius: radii(c, v, s->r); break;
    case PR_border_top_left_radius:
    case PR_border_top_right_radius:
    case PR_border_bottom_right_radius:
    case PR_border_bottom_left_radius: {
        float r[4];
        memcpy(r, s->r, sizeof(r));
        radii(c, v, r);
        i = p == PR_border_top_left_radius       ? 0
            : p == PR_border_top_right_radius    ? 1
            : p == PR_border_bottom_right_radius ? 2
                                                 : 3;
        s->r[i] = r[0];
        break;
    }
    case PR_border_collapse: s->collapse = is(v, "collapse"); break;
    case PR_border_spacing: {
        char t[4][160];
        if (sides(v, t)) {
            pixels(c, t[0], 0, &s->bspace[0]);
            pixels(c, t[1], 0, &s->bspace[1]);
        }
        break;
    }
    case PR_table_layout: s->table_fixed = is(v, "fixed"); break;
    case PR_caption_side: s->caption_low = is(v, "bottom"); break;
    case PR_box_shadow: shadows(c, v); break;
    case PR_width:
    case PR_inline_size: one_len(c, v, &s->w); break;
    case PR_height:
    case PR_block_size: one_len(c, v, &s->h); break;
    case PR_min_width:
    case PR_min_inline_size: one_len(c, v, &s->minw); break;
    case PR_max_width:
    case PR_max_inline_size: one_len(c, v, &s->maxw); break;
    case PR_min_height:
    case PR_min_block_size: one_len(c, v, &s->minh); break;
    case PR_max_height:
    case PR_max_block_size: one_len(c, v, &s->maxh); break;
    case PR_margin: lens(c, v, s->m, true); break;
    case PR_margin_top:
    case PR_margin_block_start: one_len(c, v, &s->m[0]); break;
    case PR_margin_right:
    case PR_margin_inline_end: one_len(c, v, &s->m[1]); break;
    case PR_margin_bottom:
    case PR_margin_block_end: one_len(c, v, &s->m[2]); break;
    case PR_margin_left:
    case PR_margin_inline_start: one_len(c, v, &s->m[3]); break;
    case PR_margin_block: two(c, v, &s->m[0], &s->m[2]); break;
    case PR_margin_inline: two(c, v, &s->m[3], &s->m[1]); break;
    case PR_padding: lens(c, v, s->p, false); break;
    case PR_padding_top:
    case PR_padding_block_start: one_len(c, v, &s->p[0]); break;
    case PR_padding_right:
    case PR_padding_inline_end: one_len(c, v, &s->p[1]); break;
    case PR_padding_bottom:
    case PR_padding_block_end: one_len(c, v, &s->p[2]); break;
    case PR_padding_left:
    case PR_padding_inline_start: one_len(c, v, &s->p[3]); break;
    case PR_padding_block: two(c, v, &s->p[0], &s->p[2]); break;
    case PR_padding_inline: two(c, v, &s->p[3], &s->p[1]); break;
    case PR_inset: lens(c, v, s->inset, true); break;
    case PR_top:
    case PR_inset_block_start: one_len(c, v, &s->inset[0]); break;
    case PR_right:
    case PR_inset_inline_end: one_len(c, v, &s->inset[1]); break;
    case PR_bottom:
    case PR_inset_block_end: one_len(c, v, &s->inset[2]); break;
    case PR_left:
    case PR_inset_inline_start: one_len(c, v, &s->inset[3]); break;
    case PR_inset_block: two(c, v, &s->inset[0], &s->inset[2]); break;
    case PR_inset_inline: two(c, v, &s->inset[3], &s->inset[1]); break;
    case PR_z_index:
        if (is(v, "auto")) s->z_auto = true, s->z = 0;
        else if (plain_num(c, v, &f)) {
            s->z = clampf(f, -1e6f, 1e6f);
            s->z_auto = false;
        }
        break;
    case PR_order:
        if (plain_num(c, v, &f)) s->order = clampf(f, -1e6f, 1e6f);
        break;
    case PR_flex: {
        float n[2];
        int m = 0;
        struct length b, l;
        bool hb = false;
        if (is(v, "none")) {
            s->grow = s->shrink = 0;
            s->basis = (struct length){ .k = L_AUTO };
            break;
        }
        if (is(v, "auto")) {
            s->grow = s->shrink = 1;
            s->basis = (struct length){ .k = L_AUTO };
            break;
        }
        while (css_word(&q, w, sizeof(w)))
            if (m < 2 && plain_num(c, w, &f)) n[m++] = f;
            else if (length(c, w, &l)) {
                b = l;
                hb = true;
            }
        if (!m && !hb) break;
        s->grow = m ? n[0] : 1;
        s->shrink = m > 1 ? n[1] : 1;
        s->basis = hb ? (b.k == L_LEN && !b.pc && strchr(v, '%') ? (struct length){ .pc = 1e-5f, .k = L_LEN } : b)
                      : (struct length){ .pc = 1e-5f, .k = L_LEN };
        break;
    }
    case PR_flex_grow:
        if (plain_num(c, v, &f)) s->grow = MAX(f, 0);
        break;
    case PR_flex_shrink:
        if (plain_num(c, v, &f)) s->shrink = MAX(f, 0);
        break;
    case PR_flex_basis:
        one_len(c, v, &s->basis);
        if (s->basis.k == L_LEN && !s->basis.pc && strchr(v, '%')) s->basis.pc = 1e-5f;
        break;
    case PR_flex_direction:
    case PR_flex_wrap:
    case PR_flex_flow:
        while (css_word(&q, w, sizeof(w))) {
            if ((i = pick_word(w, "row|row-reverse|column|column-reverse")) >= 0) s->fdir = i;
            else if ((i = pick_word(w, "nowrap|wrap|wrap-reverse")) >= 0) s->fwrap = i;
        }
        break;
    case PR_justify_content:
        if ((i = align_of(v)) >= 0) s->justify = i;
        break;
    case PR_align_items:
        if ((i = align_of(v)) >= 0) s->items = i;
        break;
    case PR_align_self:
        if ((i = align_of(v)) >= 0) s->self = i;
        break;
    case PR_align_content:
        if ((i = align_of(v)) >= 0) s->content_al = i;
        break;
    case PR_justify_items:
        if ((i = align_of(v)) >= 0) s->jitems = i;
        break;
    case PR_justify_self:
        if ((i = align_of(v)) >= 0) s->jself = i;
        break;
    case PR_place_items:
    case PR_place_content:
    case PR_place_self: {
        int a = -1, b = -1;
        if (css_word(&q, w, sizeof(w))) a = align_of(w);
        b = css_word(&q, w, sizeof(w)) ? align_of(w) : a;
        if (a < 0 || b < 0) break;
        if (p == PR_place_items) {
            s->items = a;
            s->jitems = b;
        } else if (p == PR_place_content) {
            s->content_al = a;
            s->justify = b;
        } else {
            s->self = a;
            s->jself = b;
        }
        break;
    }
    case PR_gap:
    case PR_grid_gap: two(c, v, &s->gap[0], &s->gap[1]); break;
    case PR_row_gap:
    case PR_grid_row_gap: one_len(c, v, &s->gap[0]); break;
    case PR_column_gap:
    case PR_grid_column_gap: one_len(c, v, &s->gap[1]); break;
    case PR_grid_template_columns: s->cols = tracks(c, v); break;
    case PR_grid_template_rows: s->rows = tracks(c, v); break;
    case PR_grid_template_areas: s->areas = areas(c, v); break;
    case PR_grid_template:
    case PR_grid: {
        const char *z = scan((char *)v, "/");
        if (!*z) {
            if (is(v, "none")) s->cols = s->rows = NULL;
            break;
        }
        char *a = strndup(v, z - v);
        if (strpbrk(a, "\"'")) {
            s->areas = areas(c, a);
            char *o = a;
            for (char *x = a; *x;)
                if (*x == '"' || *x == '\'') {
                    char e = *x++;
                    while (*x && *x != e) x++;
                    if (*x) x++;
                    *o++ = ' ';
                } else *o++ = *x++;
            *o = 0;
            s->rows = tracks(c, a);
        } else if (!strstr(a, "auto-flow")) s->rows = tracks(c, a);
        free(a);
        z++;
        while (isspace((u8)*z)) z++;
        if (!strstr(z, "auto-flow")) s->cols = tracks(c, z);
        break;
    }
    case PR_grid_auto_flow:
        s->rowflow = strcasestr(v, "column") != NULL;
        s->dense = strcasestr(v, "dense") != NULL;
        break;
    case PR_grid_auto_columns:
        if (css_word(&q, w, sizeof(w))) track(c, w, &s->acol);
        break;
    case PR_grid_auto_rows:
        if (css_word(&q, w, sizeof(w))) track(c, w, &s->arow);
        break;
    case PR_grid_column: grid_lines(c, v, &s->gl[1], &s->gl[3]); break;
    case PR_grid_row: grid_lines(c, v, &s->gl[0], &s->gl[2]); break;
    case PR_grid_column_start: grid_line(c, v, &s->gl[1]); break;
    case PR_grid_column_end: grid_line(c, v, &s->gl[3]); break;
    case PR_grid_row_start: grid_line(c, v, &s->gl[0]); break;
    case PR_grid_row_end: grid_line(c, v, &s->gl[2]); break;
    case PR_grid_area: {
        char t[256];
        snprintf(t, sizeof(t), "%s", v);
        char *x = t;
        for (i = 0; i < 4; i++) {
            struct gline *l = &s->gl[i];
            if (x) {
                char *z = strchr(x, '/');
                if (z) *z++ = 0;
                grid_line(c, x, l);
                x = z;
            } else {
                const struct gline *f = &s->gl[i == 3 ? 1 : 0];
                *l = f->name && !f->n && !f->span ? *f : (struct gline){ 0 };
            }
        }
        break;
    }
    case PR_content: s->content = content(c, v); break;
    case PR_object_fit:
        if ((i = pick_word(v, "fill|contain|cover|none|scale-down")) >= 0) s->fit = i;
        break;
    case PR_aspect_ratio: {
        float a = 0, b = 1;
        int n = 0;
        while (css_word(&q, w, sizeof(w))) {
            if (*w == '/') continue;
            if (plain_num(c, w, &f)) {
                if (!n) a = f;
                else b = f;
                n++;
            }
        }
        s->ratio = n && b > 0 ? a / b : 0;
        break;
    }
    case PR_fill:
    case PR_stroke: {
        bool no = is(v, "none");
        if (!no && !one_color(c, v, &k)) break;
        if (no) k = 0;
        if (p == PR_fill) {
            s->fill = k;
            s->paint |= 1;
        } else {
            s->stroke = k;
            s->paint |= 2;
        }
        break;
    }
    case PR_transform: transform(c, v); break;
    case PR_translate: {
        struct length a, b;
        if (css_word(&q, w, sizeof(w)) && length(c, w, &a) && is_len(a)) {
            s->tx = a;
            s->ty = css_word(&q, w, sizeof(w)) && length(c, w, &b) && is_len(b) ? b : PXL(0);
            s->moves = true;
        }
        break;
    }
    case PR_clip:
        if (strstr(v, "rect(") && !strstr(v, "auto") && !strpbrk(v, "23456789")) s->hidden = 2;
        break;
    case PR_clip_path:
        if (!strncasecmp(v, "inset(50%", 9) || !strncasecmp(v, "inset(100%", 10) || is(v, "circle(0)")) s->hidden = 2;
        break;
    case PR_all:
        if (is(v, "unset") || is(v, "initial") || is(v, "revert")) {
            struct vars *vs = s->vars;
            float fs = s->fs;
            color col = s->col;
            int d = s->display;
            start(s, c->up, &c->s->initial);
            s->vars = vs;
            s->fs = fs;
            s->col = col;
            if (is(v, "revert")) s->display = d;
        }
        break;
    case PR_animation:
        if (strstr(v, "forwards") || strstr(v, "both")) s->moves |= 2;
        break;
    }
}

// ---- the cascade --------------------------------------------------------------------------------
static bool dim(const char *v, struct length *o) {
    const char *e;
    while (isspace((u8)*v)) v++;
    float f = number(v, &e);
    if (e == v || f < 0) return false;
    *o = *e == '%' ? (struct length){ .pc = f, .k = L_LEN } : PXL(f);
    return true;
}

static bool old_color(const char *v, color *o) {
    while (isspace((u8)*v)) v++;
    if (css_color(v, 0, o)) return true;
    int n = strspn(v, "0123456789abcdefABCDEF");
    if ((n == 6 || n == 3) && !v[n]) {
        char t[8] = "#";
        memcpy(t + 1, v, n + 1);
        return css_color(t, 0, o);
    }
    return false;
}

static void hints(struct cx *c) {  // attributes that are really styles: <table width=…>
    struct node *n = c->n;
    struct style *s = c->st;
    const char *v;
    color k;
    struct length l;
    for (struct attr *a = n->attrs; a; a = a->next) {
        const char *m = a->name;
        v = a->val;
        switch (*m) {
        case 'w':
            if (!strcmp(m, "width") &&
                (n->tag == T_table || n->tag == T_td || n->tag == T_th || n->tag == T_img || n->tag == T_col ||
                    n->tag == T_hr || n->tag == T_iframe || n->tag == T_video || n->tag == T_canvas ||
                    n->tag == T_object || n->tag == T_embed || n->tag == T_svg || n->tag == T_input) &&
                dim(v, &l) && !(n->tag == T_input && !is(attr(n, "type") ?: "", "image"))) {
                if (l.px || l.pc) s->w = l;
            }
            break;
        case 'h':
            if (!strcmp(m, "height") &&
                (n->tag == T_table || n->tag == T_tr || n->tag == T_td || n->tag == T_th || n->tag == T_img ||
                    n->tag == T_iframe || n->tag == T_video || n->tag == T_canvas || n->tag == T_object ||
                    n->tag == T_embed || n->tag == T_svg) &&
                dim(v, &l))
                s->h = l;
            else if (!strcmp(m, "hspace") && dim(v, &l)) s->m[1] = s->m[3] = l;
            break;
        case 'b':
            if (!strcmp(m, "bgcolor") && old_color(v, &k)) s->bg = k;
            else if (!strcmp(m, "border") && (n->tag == T_table || n->tag == T_img)) {
                float b = *v ? atof(v) : 1;
                for (int i = 0; i < 4; i++) {
                    s->bw[i] = MIN(b, 40);
                    s->bstyle[i] = b > 0;
                    s->bcol[i] = 0xFF9A9AA2;
                }
            } else if (!strcmp(m, "background") && *v) {
                char f[2048];
                if (!url_join(c->base ? c->base : "", v, f, sizeof(f))) s->bg_img = keep(&c->s->st, f, -1);
            }
            break;
        case 'a':
            if (strcmp(m, "align")) break;
            if (n->tag == T_table) {
                if (is(v, "center")) s->m[1] = s->m[3] = (struct length){ .k = L_AUTO };
                else if (is(v, "left") || is(v, "right")) s->flt = is(v, "left") ? 1 : 2;
            } else if (n->tag == T_img || n->tag == T_iframe || n->tag == T_object) {
                if (is(v, "left") || is(v, "right")) {
                    s->flt = is(v, "left") ? 1 : 2;
                } else if (is(v, "middle") || is(v, "absmiddle")) s->valign = VA_MIDDLE;
                else if (is(v, "top")) s->valign = VA_TOP;
            } else if (n->tag == T_hr) break;
            else if (is(v, "center") || is(v, "middle")) {
                s->align = AL_CENTER;
                s->xcenter = 1;
            } else if (is(v, "right")) s->align = AL_END;
            else if (is(v, "left")) {
                s->align = AL_START;
                s->xcenter = 0;
            } else if (is(v, "justify")) s->align = AL_JUSTIFY;
            break;
        case 'v':
            if (!strcmp(m, "valign"))
                s->valign = is(v, "top") ? VA_TOP
                    : is(v, "bottom")    ? VA_BOTTOM
                    : is(v, "baseline")  ? VA_BASE
                                         : VA_MIDDLE;
            else if (!strcmp(m, "vspace") && dim(v, &l)) s->m[0] = s->m[2] = l;
            break;
        case 'c':
            if (!strcmp(m, "color") && n->tag == T_font && old_color(v, &k)) s->col = k;
            else if (!strcmp(m, "cellspacing")) s->bspace[0] = s->bspace[1] = clampf(atof(v), 0, 200);
            else if (!strcmp(m, "clear") && n->tag == T_br) s->clr = is(v, "left") ? 1 : is(v, "right") ? 2 : 3;
            break;
        case 'f':
            if (!strcmp(m, "face") && n->tag == T_font) family(s, v);
            break;
        case 't':
            if (!strcmp(m, "text") && n->tag == T_body && old_color(v, &k)) s->col = k;
            else if (!strcmp(m, "type") && (n->tag == T_ol || n->tag == T_ul || n->tag == T_li))
                s->list = *v == '1'   ? 4
                    : *v == 'a'       ? 6
                    : *v == 'A'       ? 7
                    : *v == 'i'       ? 8
                    : *v == 'I'       ? 9
                    : is(v, "circle") ? 2
                    : is(v, "square") ? 3
                    : is(v, "disc")   ? 1
                                      : s->list;
            break;
        case 's':
            if (!strcmp(m, "size") && n->tag == T_font) {
                static const float F[] = { 10, 13, 16, 18, 24, 32, 48 };
                int z = atoi(v);
                if (*v == '+' || *v == '-') z += 3;
                s->fs = F[(int)clampf(z, 1, 7) - 1];
            }
            break;
        case 'n':
            if (!strcmp(m, "nowrap") && s->ws == WS_NORMAL) s->ws = WS_NOWRAP;
            break;
        }
    }
    if (n->tag == T_td || n->tag == T_th) {
        struct node *t = n->parent;
        while (t && t->tag != T_table) t = t->parent;
        if (t) {
            if ((v = attr(t, "cellpadding")))
                for (int i = 0; i < 4; i++) s->p[i] = PXL(clampf(atof(v), 0, 200));
            if ((v = attr(t, "border")) && (!*v || atoi(v) > 0))
                for (int i = 0; i < 4; i++) {
                    s->bw[i] = 1;
                    s->bstyle[i] = 1;
                    s->bcol[i] = 0xFF9A9AA2;
                }
        }
    }
}

// what a child takes from its parent
static void start(struct style *s, const struct style *up, const struct style *ini) {
    *s = *ini;
    s->col = up->col;
    s->fs = up->fs;
    s->lh = up->lh;
    s->family = up->family;
    s->weight = up->weight;
    s->italic = up->italic;
    s->align = up->align;
    s->xcenter = up->xcenter;
    s->indent = up->indent;
    s->ws = up->ws;
    s->list = up->list;
    s->list_in = up->list_in;
    s->upper = up->upper;
    s->spacing = up->spacing;
    s->wspacing = up->wspacing;
    s->hidden = up->hidden;
    s->collapse = up->collapse;
    s->bspace[0] = up->bspace[0];
    s->bspace[1] = up->bspace[1];
    s->brk = up->brk;
    s->vars = up->vars;
    s->fill = up->fill;
    s->stroke = up->stroke;
    s->paint = up->paint;
    s->caption_low = up->caption_low;
    for (int i = 0; i < 4; i++) s->bcol[i] = up->col;
}

struct style *css_anon(struct sheet *s, const struct style *up, int display) {
    struct style *o = get(&s->st, sizeof(*o));
    start(o, up, &s->initial);
    o->display = display;
    o->deco = up->deco;
    o->dcol = up->dcol;
    o->hidden = up->hidden;
    return o;
}

struct hit {
    u64 key;
    struct rule *r;
};

static void use(struct cx *c, const struct decl *d, const char *base) {
    c->base = base;
    if (!d->var) {
        set(c, d->p, d->v);
        return;
    }
    struct sbuf o = { 0 };
    if (expand(c->st->vars, d->v, &o, 0) && o.b) {
        char *b = o.b;
        while (isspace((u8)*b)) b++;
        for (int n = strlen(b); n && isspace((u8)b[n - 1]);) b[--n] = 0;
        if (*b) set(c, d->p, b);
    }
    free(o.b);
}

static void block(struct cx *c, const struct block *b, const char *base, bool imp, bool first) {
    for (int i = 0; i < b->n; i++) {
        const struct decl *d = &b->d[i];
        if (d->imp != imp || d->p <= PR_custom) continue;
        bool early =
            d->p == PR_font_size || d->p == PR_color || d->p == PR_color_scheme || d->p == PR__webkit_text_fill_color;
        if (first ? early || d->p == PR_font || d->p == PR_all : !early) use(c, d, base);
    }
}

// in rising importance: built-in rules, attributes of old pages, the sheets of the page, style="…", !important. First
// the size and the colour of the text, which the rest refers to
static void cascade(struct cx *c, struct hit *h, int nh, const struct block *in, bool attrs, bool first) {
    int i = 0;
    for (; i < nh && !h[i].r->layer; i++) block(c, h[i].r->b, h[i].r->src->base, false, first);
    if (attrs) {
        float fs = c->st->fs;
        color col = c->st->col;
        hints(c);
        if (!first) {
            c->st->fs = fs;
            c->st->col = col;
        }
    }
    for (; i < nh; i++) block(c, h[i].r->b, h[i].r->src->base, false, first);
    block(c, in, c->s->base, false, first);
    for (i = 0; i < nh; i++) block(c, h[i].r->b, h[i].r->src->base, true, first);
    block(c, in, c->s->base, true, first);
}

static struct style *compute(
    struct sheet *s, struct node *n, const struct style *up, struct hit *h, int nh, const char *inl, int pseudo) {
    struct style *st = get(&s->st, sizeof(*st));
    start(st, up, &s->initial);
    struct cx c = { .s = s, .st = st, .up = up, .n = n, .em = up->fs };
    struct block in = { 0 };
    if (inl && *inl) {
        static struct decl tmp[200];
        char *t = strip(&s->st, inl, strlen(inl));
        while (*t && in.n < LEN(tmp)) {
            char *e = scan(t, ";");
            bool more = *e;
            *e = 0;
            if (declaration(t, &tmp[in.n])) in.n++;
            t = more ? e + 1 : e;
        }
        in.d = get(&s->st, in.n * sizeof(*tmp) + 1);
        memcpy(in.d, tmp, in.n * sizeof(*tmp));
    }
    int nv = 0;
    for (int i = 0; i <= nh; i++) {
        const struct block *b = i < nh ? h[i].r->b : &in;
        for (int j = 0; j < b->n; j++) nv += b->d[j].p == PR_custom;
    }
    if (nv) {  // custom properties first, everything else may use them
        struct vars *v = get(&s->st, sizeof(*v));
        v->cap = 8;
        while (v->cap < nv * 2) v->cap *= 2;
        v->t = get(&s->st, v->cap * sizeof(*v->t));
        v->up = up->vars;
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i <= nh; i++) {
                const struct block *b = i < nh ? h[i].r->b : &in;
                for (int j = 0; j < b->n; j++)
                    if (b->d[j].p == PR_custom && b->d[j].imp == pass) var_set(v, b->d[j].key, b->d[j].v);
            }
        for (int i = 0; i < v->cap; i++)
            if (v->t[i].k) {
                const char *q = v->t[i].v;
                if (is(q, "initial")) v->t[i].v = NULL;
                else if (is(q, "inherit") || is(q, "unset")) v->t[i].v = var_get(up->vars, v->t[i].k);
                else if (strstr(q, "var(")) {
                    struct sbuf o = { 0 };
                    bool ok = expand(v, q, &o, 0);
                    v->t[i].v = ok ? keep(&s->st, o.b ? o.b : "", -1) : NULL;
                    free(o.b);
                }
            }
        st->vars = v;
    }
    bool attrs = n && !pseudo;
    cascade(&c, h, nh, &in, attrs, true);
    if (n && !n->parent && !pseudo) s->rem = st->fs;
    c.em = st->fs;
    float fs = st->fs;
    color col = st->col;
    for (int i = 0; i < 4; i++) st->bcol[i] = col;
    cascade(&c, h, nh, &in, attrs, false);
    st->fs = fs;
    st->col = col;
    for (int i = 0; i < 4; i++)
        if (!st->bstyle[i]) st->bw[i] = 0;
    if (st->pos == PO_ABS || st->pos == PO_FIXED) st->flt = 0;
    if (st->flt || st->pos == PO_ABS || st->pos == PO_FIXED || (n && !n->parent)) switch (st->display) {
        case D_INLINE:
        case D_IBLOCK:
        case D_ROW:
        case D_ROWS:
        case D_CELL:
        case D_CAPTION:
        case D_COL:
        case D_CONTENTS: st->display = D_BLOCK; break;
        case D_IFLEX: st->display = D_FLEX; break;
        case D_IGRID: st->display = D_GRID; break;
        case D_ITABLE: st->display = D_TABLE; break;
        }
    else if (st->display != D_IBLOCK && st->display != D_ITABLE && st->display != D_IFLEX && st->display != D_IGRID) {
        st->deco |= up->deco;
        if (!st->dcol) st->dcol = up->dcol;
    }
    if (st->opacity < 0.05f && (st->moves & 2)) st->opacity = 1;
    st->moves &= 1;
    if (st->clip_x && !st->clip_y) st->clip_y = st->clip_x == 2 ? 2 : 0;
    if (st->clip_y && !st->clip_x) st->clip_x = st->clip_y;
    return st;
}

static int by_key(const void *a, const void *b) {
    u64 x = ((const struct hit *)a)->key, y = ((const struct hit *)b)->key;
    return x < y ? -1 : x > y;
}

static void collect(struct sheet *s, struct rule *r, struct node *n, const u64 *f, struct hit *h, int *nh, int max) {
    for (; r; r = r->next) {
        if (r->mq) {
            bool on = true;
            for (struct mq *m = r->mq; m && on; m = m->up) on = m->on;
            if (!on) continue;
        }
        const struct sel *q = r->s;
        bool can = true;
        for (int i = 0; i < q->nneed && can; i++) {
            u32 k = q->need[i];
            can = f[k >> 6 & 7] >> (k & 63) & 1 && f[k >> 15 & 7] >> (k >> 9 & 63) & 1;
        }
        if (!can || !match(s, q, n) || *nh >= max) continue;
        h[*nh].r = r;
        h[*nh].key = (u64)r->layer << 52 | (u64)MIN(q->spec >> 18, 63u) << 46 | (u64)(q->spec >> 8 & 1023) << 36 |
            (u64)(q->spec & 255) << 28 | (u64)r->src->rank << 20 | (r->idx & 0xFFFFF);
        ++*nh;
    }
}

// the same rules below the same parent give the same style
static struct style *shared(
    struct sheet *s, struct node *n, const struct style *up, struct hit *h, int nh, int pseudo, bool own) {
    u32 k = (u32)((uintptr_t)up >> 4) * 31 + nh;
    for (int i = 0; i < nh; i++) k = k * 1000003 + (u32)((uintptr_t)h[i].r >> 4);
    if (!own)
        for (struct shared *q = s->share[k & 1023]; q; q = q->next)
            if (q->h == k && q->n == nh && q->up == up) {
                int i = 0;
                while (i < nh && q->r[i] == h[i].r) i++;
                if (i == nh) return q->st;
            }
    struct style *st = compute(s, n, up, h, nh, pseudo ? NULL : attr(n, "style"), pseudo);
    if (!own) {
        struct shared *q = get(&s->st, sizeof(*q));
        q->h = k;
        q->n = nh;
        q->up = up;
        q->st = st;
        q->r = get(&s->st, (nh + 1) * sizeof(*q->r));
        for (int i = 0; i < nh; i++) q->r[i] = h[i].r;
        q->next = s->share[k & 1023];
        s->share[k & 1023] = q;
    }
    return st;
}

static void walk(struct sheet *s, struct node *n, const struct style *up, const u64 *f, int depth) {
    if (!n->ch && n->cls) {
        u32 t[128];
        int k = 0;
        for (const char *p = n->cls; *p && k < 128;) {
            while (isspace((u8)*p)) p++;
            int l = strcspn(p, " \t\n\r\f");
            if (l) t[k++] = hash(p, l);
            p += l;
        }
        n->nch = k;
        n->ch = get(s->a, k * sizeof(u32) + 4);
        memcpy(n->ch, t, k * sizeof(u32));
    }
    if (n->id && !n->idh) n->idh = hash(n->id, strlen(n->id));
    static struct hit h[1200], m[3][400];
    int nh = 0;
    collect(s, s->any, n, f, h, &nh, LEN(h));
    if (n->tag) collect(s, s->tags[n->tag], n, f, h, &nh, LEN(h));
    for (int i = 0; i < n->nch; i++) {
        bool dup = false;
        for (int j = 0; j < i; j++) dup |= (n->ch[j] & 1023) == (n->ch[i] & 1023);
        if (!dup) collect(s, s->cls[n->ch[i] & 1023], n, f, h, &nh, LEN(h));
    }
    if (n->idh) collect(s, s->ids[n->idh & 127], n, f, h, &nh, LEN(h));
    int nm[3] = { 0 };
    bool own = false;
    for (int i = 0; i < nh; i++) {
        int p = h[i].r->s->pseudo;
        if (nm[p] < 400) m[p][nm[p]++] = h[i];
    }
    for (int i = 0; i < 3; i++)
        if (nm[i] > 1) qsort(m[i], nm[i], sizeof(struct hit), by_key);
    for (struct attr *a = n->attrs; a && !own; a = a->next) {
        static const char *const H[] = { "style", "width", "height", "align", "valign", "bgcolor", "border",
            "background", "color", "face", "size", "type", "nowrap", "text", "cellspacing", "clear", "hspace",
            "vspace" };
        for (int i = 0; i < LEN(H) && !own; i++) own = !strcmp(a->name, H[i]);
    }
    if (n->tag == T_td || n->tag == T_th || !n->parent) own = true;
    n->st = shared(s, n, up, m[0], nm[0], 0, own);
    n->before = n->after = NULL;
    for (int i = 1; i < 3; i++)
        if (nm[i]) {
            bool attrs = false;
            for (int j = 0; j < nm[i] && !attrs; j++)
                for (int d = 0; d < m[i][j].r->b->n; d++)
                    attrs |= m[i][j].r->b->d[d].p == PR_content && strstr(m[i][j].r->b->d[d].v, "attr(");
            struct style *p = shared(s, n, n->st, m[i], nm[i], i, attrs);
            if (p->content && p->display != D_NONE) {
                if (i == 1) n->before = p;
                else n->after = p;
            }
        }
    if (n->st->display == D_NONE || depth > 560) return;
    u64 g[8];
    memcpy(g, f, sizeof(g));
#define MARK(k_)                                 \
    do {                                         \
        u32 k = k_;                              \
        g[k >> 6 & 7] |= 1ull << (k & 63);       \
        g[k >> 15 & 7] |= 1ull << (k >> 9 & 63); \
    } while (0)
    if (n->idh) MARK(n->idh);
    for (int i = 0; i < n->nch; i++) MARK(n->ch[i]);
    if (n->tag) MARK(0x9E370001u * n->tag);
    int idx = 0;
    for (struct node *k = n->first; k; k = k->next)
        if (!k->text_node) {
            k->idx = ++idx;
            k->st = NULL;
        }
    for (struct node *k = n->first; k; k = k->next)
        if (!k->text_node) walk(s, k, n->st, g, depth + 1);
}

void css_style(struct sheet *s, struct node *root, const struct media *m, const char *base, const char *target) {
    // the old styles are thrown away below, and nodes inside of hidden ones get no new ones
    for (struct node *n = root; n; n = next_node(n, root)) n->st = n->before = n->after = NULL;
    s->m = *m;
    s->base = base;
    s->target = target && *target ? hash(target, strlen(target)) : 0;
    for (struct mq *q = s->mqs; q; q = q->all) q->on = m_eval(m, q->q);
    int rank = 0;
    for (double last = -1e18;;) {
        double best = 1e18;
        for (struct src *r = s->srcs; r; r = r->next)
            if (r->pos > last && r->pos < best) best = r->pos;
        if (best == 1e18) break;
        for (struct src *r = s->srcs; r; r = r->next)
            if (r->pos == best) r->rank = MIN(rank, 255);
        rank++;
        last = best;
    }
    s->scheme = false;
    if (m->dark && root->first)
        for (struct node *n = root->first->first; n; n = n->next)
            if (n->tag == T_meta && is(attr(n, "name") ?: "", "color-scheme"))
                s->scheme = strcasestr(attr(n, "content") ?: "", "dark") != NULL;
    // the first round only looks at <html>: does the page have a dark look?
    struct style *i = &s->initial;
    u64 f[8] = { 0 };
    root->idx = 1;
    for (int round = 0; round < 2; round++) {
        arena_free(&s->st);
        memset(s->share, 0, sizeof(s->share));
        s->rem = 16;
        s->steps = 0;
        sys_dark = s->scheme;
        memset(i, 0, sizeof(*i));
        i->display = D_INLINE;
        i->col = s->scheme ? 0xFFE8E8EC : 0xFF111114;
        i->fs = 16;
        i->weight = 4;
        i->align = AL_START;
        i->opacity = 1;
        i->shrink = 1;
        i->z_auto = true;
        i->list = 1;
        i->bg_rep = 3;
        i->bg_x = i->bg_y = i->tx = i->ty = i->indent = PXL(0);
        for (int k = 0; k < 4; k++) i->m[k] = i->p[k] = PXL(0);
        i->gap[0] = i->gap[1] = PXL(0);
        i->maxw.k = i->maxh.k = L_NONE;
        struct node *first = root->first;
        if (!round) root->first = NULL;
        root->st = NULL;
        walk(s, root, i, f, 0);
        root->first = first;
    }
    sys_dark = false;
}
