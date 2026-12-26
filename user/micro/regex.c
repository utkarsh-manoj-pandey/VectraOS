// SPDX-License-Identifier: GPL-3.0-or-later
// Regular expressions as Java and C++ (ECMAScript) write them: a tree that is matched with backtracking.
#include "micro.h"
#include "regex.h"
#include <wctype.h>

enum {
    R_CHAR,
    R_ANY,
    R_SET,
    R_BOL,
    R_EOL,
    R_WORDB,
    R_NWORDB,
    R_OPEN,
    R_CLOSE,
    R_ALT,
    R_REP,
    R_BACK,
    R_LOOK,
    R_END,
    R_NOP
};

struct range {
    u32 a, b;
};

struct rnode {
    u8 op, neg, lazy, poss, fold;
    int min, max, n, count;
    u32 ch;
    struct range *set;
    struct rnode *next, *a, *b, *up;
    const char *last;
};

struct rx {
    struct rnode *start;
    int ngroup, at;
    const char *err;
    struct sym *name[RX_GROUPS];
};

struct parse {
    const char *s, *e, *b;
    struct rx *r;
    bool icase, dotall, multi;
};

struct match {
    const char *s, *e;
    const char *cap[RX_GROUPS * 2];
    int steps;
    bool icase, whole;
};

static void bad(struct parse *p, const char *why, i64 at) {
    if (!p->r->err) p->r->err = why, p->r->at = (int)MAX(at, 0);
}

static struct rnode *node(int op) {
    struct rnode *n = calloc(1, sizeof *n);
    n->op = (u8)op;
    return n;
}

static void add_range(struct rnode *n, u32 a, u32 b) {
    n->set = realloc(n->set, (n->n + 1) * sizeof *n->set);
    n->set[n->n++] = (struct range){ a, b };
}

static bool class_escape(struct rnode *n, char c)  // \d \w \s and their opposites

{
    static const struct range d[] = { { '0', '9' } }, w[] = { { '0', '9' }, { 'A', 'Z' }, { '_', '_' }, { 'a', 'z' } },
                              s[] = { { 9, 13 }, { ' ', ' ' } };
    const struct range *r = (c | 32) == 'd' ? d : (c | 32) == 'w' ? w : (c | 32) == 's' ? s : NULL;
    if (!r) return false;
    int k = r == d ? 1 : r == w ? 4 : 2;
    if (c >= 'a')
        for (int i = 0; i < k; i++) add_range(n, r[i].a, r[i].b);
    else {
        u32 from = 0;
        for (int i = 0; i < k; i++) {
            if (r[i].a > from) add_range(n, from, r[i].a - 1);
            from = r[i].b + 1;
        }
        add_range(n, from, 0x10FFFF);
    }
    return true;
}

static u32 escape(struct parse *p) {
    char c = *p->s++;
    switch (c) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'f': return '\f';
    case 'v': return 11;
    case 'e': return 27;
    case '0': return 0;
    case 'x':
    case 'u': {
        u32 v = 0;
        for (int i = 0; i < (c == 'x' ? 2 : 4) && p->s < p->e && isxdigit((u8)*p->s); i++, p->s++)
            v = v * 16 + (*p->s <= '9' ? *p->s - '0' : (*p->s | 32) - 'a' + 10);
        return v;
    }
    }
    p->s--;
    return utf8_get(&p->s, p->e);
}

static bool named_class(struct rnode *n, const char *s, int len) {
    static const struct {
        const char *name;
        const char *set;
    } t[] = { { "alpha", "AZaz" }, { "Alpha", "AZaz" }, { "IsAlphabetic", "AZaz\xC0\xFF" }, { "L", "AZaz\xC0\xFF" },
        { "digit", "09" }, { "Digit", "09" }, { "alnum", "09AZaz" }, { "Alnum", "09AZaz" }, { "upper", "AZ" },
        { "Upper", "AZ" }, { "Lu", "AZ" }, { "lower", "az" }, { "Lower", "az" }, { "Ll", "az" },
        { "punct", "!/:@[`{~" }, { "Punct", "!/:@[`{~" }, { "space", "\t\r  " }, { "Space", "\t\r  " },
        { "xdigit", "09AFaf" }, { "XDigit", "09AFaf" } };
    for (int i = 0; i < LEN(t); i++)
        if ((int)strlen(t[i].name) == len && !memcmp(t[i].name, s, len)) {
            for (const char *q = t[i].set; *q; q += 2) add_range(n, (u8)q[0], (u8)q[1]);
            return true;
        }
    return false;
}

static struct rnode *parse_set(struct parse *p) {
    struct rnode *n = node(R_SET);
    n->fold = p->icase;
    if (p->s < p->e && *p->s == '^') n->neg = 1, p->s++;
    for (bool first = true; p->s < p->e && (*p->s != ']' || (first && lang == JAVA)); first = false) {
        if (*p->s == '[' && p->s + 1 < p->e && p->s[1] == ':') {
            const char *q = strstr(p->s, ":]");
            if (q && named_class(n, p->s + 2, (int)(q - p->s) - 2)) {
                p->s = q + 2;
                continue;
            }
        }
        if (*p->s == '[' && lang == JAVA) {  // a set within a set
            p->s++;
            struct rnode *in = parse_set(p);
            for (int i = 0; i < in->n; i++) add_range(n, in->set[i].a, in->set[i].b);
            continue;
        }
        if (*p->s == '&' && p->s[1] == '&' && lang == JAVA) {  // both sets
            p->s += 2;
            bool br = *p->s == '[';
            if (br) p->s++;
            struct rnode *in = parse_set(p);
            if (br && p->s < p->e && *p->s == ']') p->s++;
            n->a = in;
            return n;
        }
        u32 a, b;
        if (*p->s == '\\') {
            p->s++;
            if (*p->s == 'p' && p->s[1] == '{') {
                const char *q = strchr(p->s, '}');
                if (q && named_class(n, p->s + 2, (int)(q - p->s) - 2)) {
                    p->s = q + 1;
                    continue;
                }
            }
            if (class_escape(n, *p->s)) {
                p->s++;
                continue;
            }
            a = *p->s == 'b' ? (p->s++, 8) : escape(p);
        } else a = utf8_get(&p->s, p->e);
        b = a;
        if (p->s + 1 < p->e && *p->s == '-' && p->s[1] != ']') {
            p->s++;
            if (*p->s == '\\') p->s++, b = escape(p);
            else b = utf8_get(&p->s, p->e);
            if (b < a) bad(p, "Illegal character range", p->s - p->b - 1);
        }
        add_range(n, a, b);
    }
    if (p->s >= p->e) bad(p, "Unclosed character class", p->e - p->b - 1);
    else p->s++;
    return n;
}

static struct rnode *parse_alt(struct parse *p, struct rnode **tail);

static struct rnode *parse_atom(struct parse *p, struct rnode **tail) {
    char c = *p->s;
    struct rnode *n;
    if (c == '(') {
        int g = -1, look = 0;
        bool ic = p->icase, da = p->dotall, mu = p->multi;
        p->s++;
        if (*p->s == '?') {
            p->s++;
            if (*p->s == ':') p->s++;
            else if (*p->s == '=' || *p->s == '!') look = *p->s++ == '=' ? 1 : 2;
            else if (*p->s == '<' && (p->s[1] == '=' || p->s[1] == '!')) look = p->s[1] == '=' ? 3 : 4, p->s += 2;
            else if (*p->s == '<' || *p->s == 'P') {
                while (p->s < p->e && *p->s != '<') p->s++;
                const char *q = ++p->s;
                while (p->s < p->e && *p->s != '>') p->s++;
                g = p->r->ngroup < RX_GROUPS - 1 ? ++p->r->ngroup : 0;
                p->r->name[g] = intern(q, (int)(p->s - q));
                p->s++;
            } else {
                bool on = true;
                for (; p->s < p->e && *p->s != ')' && *p->s != ':'; p->s++) {
                    if (*p->s == '-') on = false;
                    else if (*p->s == 'i') p->icase = on;
                    else if (*p->s == 's') p->dotall = on;
                    else if (*p->s == 'm') p->multi = on;
                }
                if (p->s < p->e && *p->s++ == ')') return *tail = node(R_NOP);
            }
        } else g = p->r->ngroup < RX_GROUPS - 1 ? ++p->r->ngroup : 0;
        struct rnode *t, *in = parse_alt(p, &t);
        p->icase = ic, p->dotall = da, p->multi = mu;
        if (p->s >= p->e || *p->s != ')') {
            bad(p, "Unclosed group", p->e - p->b);
            return *tail = in;
        }
        p->s++;
        if (look) {
            t->next = node(R_END);
            n = node(R_LOOK), n->a = in, n->min = look;
            return *tail = n;
        }
        if (g < 0) return *tail = t, in;
        struct rnode *o = node(R_OPEN), *z = node(R_CLOSE);
        o->n = z->n = g, o->next = in, t->next = z;
        *tail = z;
        return o;
    }
    p->s++;
    if (c == '[') return *tail = parse_set(p);
    if (c == '.') n = node(R_ANY), n->neg = p->dotall;
    else if (c == '^') n = node(R_BOL), n->neg = p->multi;
    else if (c == '$') n = node(R_EOL), n->neg = p->multi;
    else if (c == '\\' && p->s < p->e) {
        char d = *p->s;
        n = node(R_SET);
        if (class_escape(n, d)) p->s++;
        else if (d == 'b' || d == 'B') p->s++, n->op = d == 'b' ? R_WORDB : R_NWORDB;
        else if (d == 'A') p->s++, n->op = R_BOL;
        else if (d == 'z' || d == 'Z') p->s++, n->op = R_EOL;
        else if (d >= '1' && d <= '9') p->s++, n->op = R_BACK, n->n = d - '0';
        else if ((d == 'p' || d == 'P') && p->s[1] == '{') {
            const char *q = strchr(p->s, '}');
            if (!q || !named_class(n, p->s + 2, (int)(q - p->s) - 2))
                bad(p, "Unknown character property name", p->s - p->b);
            else p->s = q + 1;
            n->neg = d == 'P';
        } else if (d == 'Q') {
            const char *q = strstr(p->s, "\\E"), *z = q && q < p->e ? q : p->e;
            struct rnode *first = node(R_NOP), *l = first;
            for (p->s++; p->s < z;) l = l->next = node(R_CHAR), l->ch = utf8_get(&p->s, z), l->fold = p->icase;
            p->s = q && q < p->e ? q + 2 : p->e;
            return *tail = l, first;
        } else n->op = R_CHAR, n->ch = escape(p);
    } else {
        if (c == '*' || c == '+' || c == '?')
            bad(p,
                c == '*'       ? "Dangling meta character '*'"
                    : c == '+' ? "Dangling meta character '+'"
                               : "Dangling meta character '?'",
                p->s - p->b - 1);
        p->s--;
        n = node(R_CHAR), n->ch = utf8_get(&p->s, p->e);
    }
    if (n->op == R_CHAR && p->icase) n->fold = 1, n->ch = (u32)towlower((wint_t)n->ch);
    return *tail = n;
}

static struct rnode *parse_seq(struct parse *p, struct rnode **tail) {
    struct rnode *first = node(R_NOP), *l = first;
    while (p->s < p->e && *p->s != '|' && *p->s != ')' && !p->r->err) {
        struct rnode *t, *a = parse_atom(p, &t);
        int min = 1, max = 1;
        if (p->s < p->e && strchr("*+?{", *p->s)) {
            char c = *p->s;
            if (c == '{' && !isdigit((u8)p->s[1])) goto plain;
            p->s++;
            if (c == '*') min = 0, max = -1;
            else if (c == '+') max = -1;
            else if (c == '?') min = 0;
            else {
                char *q;
                min = (int)strtol(p->s, &q, 10), max = min;
                if (*q == ',') max = isdigit((u8)q[1]) ? (int)strtol(q + 1, &q, 10) : (q++, -1);
                if (*q != '}') bad(p, "Unclosed counted closure", q - p->b);
                p->s = q + 1;
            }
            struct rnode *r = node(R_REP);
            r->min = min, r->max = max, r->a = a;
            if (p->s < p->e && *p->s == '?') r->lazy = 1, p->s++;
            else if (p->s < p->e && *p->s == '+') r->poss = 1, p->s++;
            struct rnode *end = node(R_END);
            end->up = r, t->next = end;
            a = t = r;
        }
    plain:
        l->next = a, l = t;
    }
    *tail = l;
    return first;
}

static struct rnode *parse_alt(struct parse *p, struct rnode **tail) {
    struct rnode *t, *a = parse_seq(p, &t);
    if (p->s >= p->e || *p->s != '|') return *tail = t, a;
    struct rnode *end = node(R_NOP), *alt = node(R_ALT);
    p->s++;
    alt->a = a, t->next = end;
    alt->b = parse_alt(p, &t);
    t->next = end;
    *tail = end;
    return alt;
}

struct rx *rx_new(const char *s, int n, int flags) {
    struct rx *r = calloc(1, sizeof *r);
    struct parse p = { .s = s,
        .e = s + n,
        .b = s,
        .r = r,
        .icase = flags & RX_ICASE,
        .dotall = flags & RX_DOTALL,
        .multi = flags & RX_MULTI };
    if (flags & RX_LITERAL) {
        struct rnode *l = r->start = node(R_NOP);
        while (p.s < p.e) l = l->next = node(R_CHAR), l->ch = utf8_get(&p.s, p.e), l->fold = p.icase;
        l->next = node(R_END);
        return r;
    }
    struct rnode *t;
    r->start = parse_alt(&p, &t);
    if (p.s < p.e) bad(&p, "Unmatched closing ')'", p.s - p.b - 1);
    t->next = node(R_END);
    return r;
}

const char *rx_error(struct rx *r, int *at) {
    if (at) *at = r->at;
    return r->err;
}

int rx_groups(struct rx *r) { return r->ngroup; }

int rx_named(struct rx *r, struct sym *s) {
    for (int i = 1; i <= r->ngroup; i++)
        if (r->name[i] == s) return i;
    return -1;
}

static bool in_set(struct rnode *n, u32 c) {
    bool in = false;
    for (int i = 0; i < n->n && !in; i++) in = c >= n->set[i].a && c <= n->set[i].b;
    if (!in && n->fold) {
        u32 l = (u32)towlower((wint_t)c), u = (u32)towupper((wint_t)c);
        for (int i = 0; i < n->n && !in; i++)
            in = (l >= n->set[i].a && l <= n->set[i].b) || (u >= n->set[i].a && u <= n->set[i].b);
    }
    if (in && n->a) in = in_set(n->a, c);
    return in != n->neg;
}

static bool wordc(const char *s, const char *lo, const char *hi) {
    return s >= lo && s < hi && (isalnum((u8)*s) || *s == '_');
}

static bool one(struct match *m, struct rnode *n, const char **s)  // one character, if it fits

{
    if (*s >= m->e) return false;
    const char *p = *s;
    u32 c = utf8_get(&p, m->e);
    bool ok = n->op == R_ANY ? n->neg || (c != '\n' && c != '\r')
        : n->op == R_SET     ? in_set(n, c)
                             : c == n->ch || (n->fold && (u32)towlower((wint_t)c) == n->ch);
    if (ok) *s = p;
    return ok;
}

static bool run(struct match *m, struct rnode *n, const char *s, const char **end) {
    if (UNLIKELY((char *)__builtin_frame_address(0) < c_limit)) stack_full();
    for (;; n = n->next) {
        if (!n) return *end = s, true;
        switch (n->op) {
        case R_NOP: break;
        case R_CHAR:
        case R_ANY:
        case R_SET:
            if (!one(m, n, &s)) return false;
            break;
        case R_BOL:
            if (s != m->s && !(n->neg && s[-1] == '\n')) return false;
            break;
        case R_EOL:
            if (s != m->e && !(n->neg && *s == '\n') && !(lang == JAVA && s + 1 == m->e && *s == '\n')) return false;
            break;
        case R_WORDB:
        case R_NWORDB:
            if ((wordc(s - 1, m->s, m->e) != wordc(s, m->s, m->e)) != (n->op == R_WORDB)) return false;
            break;
        case R_OPEN:
        case R_CLOSE: {
            const char **c = &m->cap[n->n * 2 + (n->op == R_CLOSE)], *old = *c;
            *c = s;
            if (run(m, n->next, s, end)) return true;
            *c = old;
            return false;
        }
        case R_BACK: {
            const char *a = m->cap[n->n * 2], *b = m->cap[n->n * 2 + 1];
            if (!a || !b || m->e - s < b - a || memcmp(a, s, b - a)) return false;
            s += b - a;
            break;
        }
        case R_ALT:
            if (run(m, n->a, s, end)) return true;
            n = n->b;
            if (run(m, n, s, end)) return true;
            return false;
        case R_LOOK: {
            const char *x;
            bool whole = m->whole, hit = false;
            m->whole = false;
            if (n->min <= 2) hit = run(m, n->a, s, &x);
            else
                for (const char *q = s; q >= m->s && !hit; q--) hit = run(m, n->a, q, &x) && x == s;
            m->whole = whole;
            if (hit != (n->min == 1 || n->min == 3)) return false;
            break;
        }
        case R_END: {
            struct rnode *r = n->up;
            if (!r) {
                if (m->whole && s != m->e) return false;
                return *end = s, true;
            }
            const char *last = r->last;
            int count = r->count;
            if (s == last && count >= r->min) return false;  // an empty round leads nowhere
            r->count++, r->last = s;
            bool ok = false;
            if (r->count < r->min) ok = run(m, r->a, s, end);
            else if (r->lazy)
                ok = run(m, r->next, s, end) || ((r->max < 0 || r->count < r->max) && run(m, r->a, s, end));
            else ok = ((r->max < 0 || r->count < r->max) && run(m, r->a, s, end)) || run(m, r->next, s, end);
            r->count = count, r->last = last;
            return ok;
        }
        case R_REP: {
            struct rnode *a = n->a;
            // the simple kind needs no recursion
            if ((a->op == R_CHAR || a->op == R_ANY || a->op == R_SET) && a->next->op == R_END) {
                int k = 0;
                const char *from = s;
                for (; k < n->min; k++)
                    if (!one(m, a, &s)) return false;
                if (n->lazy) {
                    for (;; k++) {
                        if (run(m, n->next, s, end)) return true;
                        if ((n->max >= 0 && k >= n->max) || !one(m, a, &s)) return false;
                    }
                }
                (void)from;
                const char *low = s;
                while ((n->max < 0 || k < n->max) && one(m, a, &s)) k++;
                if (n->poss) break;
                for (;;) {
                    if (run(m, n->next, s, end)) return true;
                    if (s <= low) return false;
                    for (s--; s > low && (*s & 0xC0) == 0x80; s--) {}
                }
            }
            int count = n->count;
            const char *last = n->last;
            n->count = 0, n->last = NULL;
            bool ok;
            if (n->min > 0) ok = run(m, a, s, end);
            else if (n->lazy) ok = run(m, n->next, s, end) || (n->max && run(m, a, s, end));
            else ok = (n->max && run(m, a, s, end)) || run(m, n->next, s, end);
            n->count = count, n->last = last;
            return ok;
        }
        }
    }
}

bool rx_at(struct rx *r, const char *s, int len, int from, bool whole, int *cap) {
    struct match m = { .s = s, .e = s + len, .whole = whole };
    const char *end;
    if (!run(&m, r->start, s + from, &end)) return false;
    cap[0] = from, cap[1] = (int)(end - s);
    for (int i = 1; i <= r->ngroup; i++) {
        bool set = m.cap[i * 2] && m.cap[i * 2 + 1];
        cap[i * 2] = set ? (int)(m.cap[i * 2] - s) : -1, cap[i * 2 + 1] = set ? (int)(m.cap[i * 2 + 1] - s) : -1;
    }
    return true;
}

bool rx_find(struct rx *r, const char *s, int len, int from, int *cap) {
    for (int i = from; i <= len; i++) {
        if (i < len && (s[i] & 0xC0) == 0x80) continue;
        if (rx_at(r, s, len, i, false, cap)) return true;
    }
    return false;
}
