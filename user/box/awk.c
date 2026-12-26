// SPDX-License-Identifier: GPL-3.0-or-later
// awk: a small implementation of the POSIX language, with a few common extensions (gensub, tolower, systime, strftime,
// length(array)).
#include "box.h"

// ---- values -------------------------------------------------------------------------------------
struct str {
    int rc;
    int n;
    char s[];
};

// t: 1 number known, 2 string known, 4 looks numeric (input)
typedef struct {
    u8 t;
    double n;
    struct str *s;
} val;

enum { NUM = 1, STR = 2, LOOK = 4 };

static struct str *snew(const char *p, int n) {
    struct str *s = xmalloc(sizeof(*s) + n + 1);
    s->rc = 1;
    s->n = n;
    if (p) memcpy(s->s, p, n);
    s->s[n] = 0;
    return s;
}

static struct str *sref(struct str *s) {
    s->rc++;
    return s;
}

static void sfree(struct str *s) {
    if (s && !--s->rc) free(s);
}

static void vfree(val v) {
    if (v.t & STR) sfree(v.s);
}

static val vnum(double d) { return (val){ NUM, d, NULL }; }
static val vstr(struct str *s) { return (val){ STR, 0, s }; }
static val vtext(const char *p) { return vstr(snew(p, strlen(p))); }

static val vdup(val v) {
    if (v.t & STR) v.s->rc++;
    return v;
}

static val vinput(const char *p, int n) {  // a string from outside: numeric when it looks like a number
    val v = vstr(snew(p, n));
    const char *a = v.s->s;
    while (isspace((u8)*a)) a++;
    if (*a == '+' || *a == '-') a++;
    if (!isdigit((u8)*a) && !(*a == '.' && isdigit((u8)a[1]))) return v;
    if (a[0] == '0' && (a[1] | 32) == 'x') return v;
    char *e;
    v.n = strtod(v.s->s, &e);
    while (isspace((u8)*e)) e++;
    if (!*e) v.t |= NUM | LOOK;
    return v;
}

static double tonum(val v) {
    if (v.t & NUM) return v.n;
    if (!(v.t & STR)) return 0;
    const char *p = v.s->s;
    while (isspace((u8)*p)) p++;
    const char *q = p + (*p == '-' || *p == '+');
    if (q[0] == '0' && (q[1] | 32) == 'x') return 0;
    if (!isdigit((u8)*q) && *q != '.') return 0;
    return strtod(p, NULL);
}

static const char *getfmt(int k);

static struct str *tostr2(val v, int out) {
    if (v.t & STR) return sref(v.s);
    if (!(v.t & NUM)) return snew("", 0);
    char b[400];
    if (v.n == floor(v.n) && isfinite(v.n)) snprintf(b, sizeof(b), "%.0f", v.n + 0.0);
    else snprintf(b, sizeof(b), getfmt(out), v.n);
    if (!strcmp(b, "-0")) strcpy(b, "0");
    return snew(b, strlen(b));
}

static struct str *tostr(val v) { return tostr2(v, 0); }

static int truth(val v) {
    if (v.t & NUM && (!(v.t & STR) || v.t & LOOK)) return v.n != 0;
    return v.t & STR ? v.s->n > 0 : 0;
}

// ---- arrays -------------------------------------------------------------------------------------
struct ent {
    struct ent *next;
    struct str *k;
    val v;
};

struct arr {
    int n, cap;
    struct ent **b;
};

static u32 ahash(const char *s, int n) {
    u32 h = 2166136261u;
    while (n--) h = (h ^ (u8)*s++) * 16777619u;
    return h;
}

static struct arr *anew(void) {
    struct arr *a = xmalloc(sizeof(*a));
    a->n = 0;
    a->cap = 16;
    a->b = calloc(16, sizeof(*a->b));
    return a;
}

static val *aget(struct arr *a, struct str *k, int make) {
    u32 h = ahash(k->s, k->n);
    struct ent *e;
    for (e = a->b[h & (a->cap - 1)]; e; e = e->next)
        if (e->k->n == k->n && !memcmp(e->k->s, k->s, k->n)) return &e->v;
    if (!make) return NULL;
    if (a->n >= a->cap * 2) {
        int c = a->cap * 4;
        struct ent **b = calloc(c, sizeof(*b));
        for (int i = 0; i < a->cap; i++)
            for (struct ent *x = a->b[i], *nx; x; x = nx) {
                nx = x->next;
                u32 q = ahash(x->k->s, x->k->n) & (c - 1);
                x->next = b[q];
                b[q] = x;
            }
        free(a->b);
        a->b = b;
        a->cap = c;
    }
    e = xmalloc(sizeof(*e));
    e->k = sref(k);
    e->v = (val){ 0 };
    e->next = a->b[h & (a->cap - 1)];
    a->b[h & (a->cap - 1)] = e;
    a->n++;
    return &e->v;
}

static void adel(struct arr *a, struct str *k) {
    u32 h = ahash(k->s, k->n) & (a->cap - 1);
    for (struct ent **p = &a->b[h]; *p; p = &(*p)->next)
        if ((*p)->k->n == k->n && !memcmp((*p)->k->s, k->s, k->n)) {
            struct ent *e = *p;
            *p = e->next;
            sfree(e->k);
            vfree(e->v);
            free(e);
            a->n--;
            return;
        }
}

static void aclear(struct arr *a) {
    for (int i = 0; i < a->cap; i++) {
        for (struct ent *e = a->b[i], *n; e; e = n) {
            n = e->next;
            sfree(e->k);
            vfree(e->v);
            free(e);
        }
        a->b[i] = NULL;
    }
    a->n = 0;
}

// ---- program ------------------------------------------------------------------------------------
enum {
    X_NUM = 1,
    X_STR,
    X_RE,
    X_VAR,
    X_LOCAL,
    X_FIELD,
    X_INDEX,
    X_ASSIGN,
    X_COND,
    X_OR,
    X_AND,
    X_IN,
    X_MATCH,
    X_NOMATCH,
    X_CMP,
    X_CAT,
    X_ADD,
    X_NEG,
    X_PLUS,
    X_NOT,
    X_PREINC,
    X_POSTINC,
    X_CALL,
    X_BUILTIN,
    X_GETLINE,
    X_GROUP,
    S_BLOCK,
    S_EXPR,
    S_PRINT,
    S_PRINTF,
    S_IF,
    S_WHILE,
    S_DO,
    S_FOR,
    S_FORIN,
    S_NEXT,
    S_NEXTFILE,
    S_EXIT,
    S_RETURN,
    S_BREAK,
    S_CONTINUE,
    S_DELETE
};

struct n {
    int op, i, k;
    struct n *a, *b, *c, *d, *next;
    double num;
    struct str *s;
    regex_t *re;
};

struct cell {
    val v;
    struct arr *a;
    struct cell *ref;
    int owned;
};

struct fn {
    char *name;
    struct n *body;
    int np;
    int defined;
};

static struct fn *fns;
static int nfn;

// kind 1 BEGIN, 2 END
struct rule {
    struct n *p, *q, *body;
    int kind, on;
};

static struct rule *rules;
static int nrules;
static struct cell *G;
static char **gname;
static int ng;
static char *lname[64];
static int nl_, infn;

enum {
    V_NF,
    V_NR,
    V_FNR,
    V_FS,
    V_OFS,
    V_ORS,
    V_RS,
    V_FILENAME,
    V_SUBSEP,
    V_RSTART,
    V_RLENGTH,
    V_CONVFMT,
    V_OFMT,
    V_ENVIRON,
    V_ARGC,
    V_ARGV,
    V_FIXED
};

static const char *const fixed[] = { "NF", "NR", "FNR", "FS", "OFS", "ORS", "RS", "FILENAME", "SUBSEP", "RSTART",
    "RLENGTH", "CONVFMT", "OFMT", "ENVIRON", "ARGC", "ARGV" };

static const char *getfmt(int k) {
    struct cell *c = &G[k ? V_OFMT : V_CONVFMT];
    return c->v.t & STR ? c->v.s->s : "%.6g";
}

// ---- lexer --------------------------------------------------------------------------------------
enum { K_NAME = 256, K_FUNC, K_NUMBER, K_STRING, K_BUILTIN, K_KW, K_NLINE, K_END_, K_OP2 };

enum {
    W_BEGIN = 1,
    W_END,
    W_FUNCTION,
    W_IF,
    W_ELSE,
    W_WHILE,
    W_FOR,
    W_DO,
    W_BREAK,
    W_CONTINUE,
    W_NEXT,
    W_NEXTFILE,
    W_EXIT,
    W_RETURN,
    W_DELETE,
    W_IN,
    W_GETLINE,
    W_PRINT,
    W_PRINTF
};

static const char *const words[] = { "", "BEGIN", "END", "function", "if", "else", "while", "for", "do", "break",
    "continue", "next", "nextfile", "exit", "return", "delete", "in", "getline", "print", "printf" };

enum {
    B_LENGTH = 1,
    B_SUBSTR,
    B_INDEX,
    B_SPLIT,
    B_SUB,
    B_GSUB,
    B_MATCH,
    B_SPRINTF,
    B_SIN,
    B_COS,
    B_ATAN2,
    B_EXP,
    B_LOG,
    B_SQRT,
    B_INT,
    B_RAND,
    B_SRAND,
    B_TOLOWER,
    B_TOUPPER,
    B_SYSTEM,
    B_CLOSE,
    B_FFLUSH,
    B_GENSUB,
    B_SYSTIME,
    B_STRFTIME,
    B_AND,
    B_OR,
    B_XOR,
    B_LSHIFT,
    B_RSHIFT
};

static const char *const bnames[] = { "", "length", "substr", "index", "split", "sub", "gsub", "match", "sprintf",
    "sin", "cos", "atan2", "exp", "log", "sqrt", "int", "rand", "srand", "tolower", "toupper", "system", "close",
    "fflush", "gensub", "systime", "strftime", "and", "or", "xor", "lshift", "rshift" };
static const char *P;
static int tk, tw, line_no = 1, last_tk;
static double tn;
static char *ts;
static int tsn;
static char o2[3];
static void lerr(const char *m) { die("line %d: %s", line_no, m); }

static void lex(void) {
    last_tk = tk;
    for (;;) {
        if (*P == ' ' || *P == '\t' || *P == '\r') P++;
        else if (*P == '\\' && P[1] == '\n') {
            P += 2;
            line_no++;
        } else if (*P == '\\' && P[1] == '\r' && P[2] == '\n') P += 3;
        else if (*P == '#')
            while (*P && *P != '\n') P++;
        else break;
    }
    char c = *P;
    if (!c) {
        tk = K_END_;
        return;
    }
    if (c == '\n') {
        P++;
        line_no++;
        tk = K_NLINE;
        return;
    }
    if (isdigit((u8)c) || (c == '.' && isdigit((u8)P[1]))) {
        char *e;
        if (c == '0' && (P[1] | 32) == 'x') tn = strtoull(P, &e, 16);
        else tn = strtod(P, &e);
        P = e;
        tk = K_NUMBER;
        return;
    }
    if (isalpha((u8)c) || c == '_') {
        const char *s = P;
        while (isalnum((u8)*P) || *P == '_') P++;
        tsn = P - s;
        ts = xmalloc(tsn + 1);
        memcpy(ts, s, tsn);
        ts[tsn] = 0;
        for (int i = 1; i < LEN(words); i++)
            if (!strcmp(ts, words[i])) {
                tk = K_KW;
                tw = i;
                return;
            }
        if (!strcmp(ts, "func")) {
            tk = K_KW;
            tw = W_FUNCTION;
            return;
        }
        for (int i = 1; i < LEN(bnames); i++)
            if (!strcmp(ts, bnames[i])) {
                tk = K_BUILTIN;
                tw = i;
                return;
            }
        tk = *P == '(' ? K_FUNC : K_NAME;
        return;
    }
    if (c == '"') {
        char *b = xmalloc(strlen(P) + 1);
        int n = 0;
        for (P++; *P && *P != '"'; P++) {
            if (*P == '\n') lerr("a string is not closed");
            if (*P != '\\') {
                b[n++] = *P;
                continue;
            }
            P++;
            const char *f = "abfnrtv\\\"/", *t = "\a\b\f\n\r\t\v\\\"/", *q;
            if (*P == '\n') {
                line_no++;
                continue;
            }
            if (*P && (q = strchr(f, *P))) b[n++] = t[q - f];
            else if (*P >= '0' && *P <= '7') {
                int v = 0, k = 0;
                while (k < 3 && *P >= '0' && *P <= '7') {
                    v = v * 8 + *P++ - '0';
                    k++;
                }
                P--;
                b[n++] = v;
            } else if (*P) {
                b[n++] = '\\';
                b[n++] = *P;
            } else break;
        }
        if (!*P) lerr("a string is not closed");
        P++;
        b[n] = 0;
        ts = b;
        tsn = n;
        tk = K_STRING;
        return;
    }
    static const char *const two[] = { "&&", "||", "==", "!=", "<=", ">=", "!~", "++", "--",
        "+=", "-=", "*=", "/=", "%=", "^=", ">>", "**" };
    for (int i = 0; i < LEN(two); i++)
        if (!strncmp(P, two[i], 2)) {
            P += 2;
            if (i == 16) {
                if (*P == '=') {
                    P++;
                    strcpy(o2, "^=");
                    tk = K_OP2;
                    return;
                }
                tk = '^';
                return;
            }
            strcpy(o2, two[i]);
            tk = K_OP2;
            return;
        }
    P++;
    tk = (u8)c;
}

static regex_t *recomp(const char *s) {
    regex_t *r = xmalloc(sizeof(*r));
    char *o = xmalloc(strlen(s) * 12 + 1), *p = o;
    int br = 0;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            const char *f = "abfnrtv", *t = "\a\b\f\n\r\t\v", *q = strchr(f, *s);
            if (q) *p++ = t[q - f];
            else if (*s == '/' || *s == '"' || *s == '&') *p++ = *s;
            else if (*s == 's' || *s == 'S' || *s == 'w' || *s == 'W') {
                const char *x = *s == 's' ? "[[:space:]]"
                    : *s == 'S'           ? "[^[:space:]]"
                    : *s == 'w'           ? "[[:alnum:]_]"
                                          : "[^[:alnum:]_]";
                if (br) x = *s == 's' ? "[:space:]" : "[:alnum:]_";
                strcpy(p, x);
                p += strlen(x);
            } else if (*s == 'y') {
                strcpy(p, "\\b");
                p += 2;
            } else {
                if (br) {
                    if (*s == '\\' || *s == ']') { *p++ = '\\'; }
                } else *p++ = '\\';
                *p++ = *s;
            }
            continue;
        }
        if (br && *s == '[' && s[1] == ':') {
            const char *e = strstr(s, ":]");
            if (e) {
                memcpy(p, s, e + 2 - s);
                p += e + 2 - s;
                s = e + 1;
                continue;
            }
        }
        if (!br && *s == '[') {
            br = 1;
            *p++ = *s;
            if (s[1] == '^') *p++ = *++s;
            if (s[1] == ']') *p++ = *++s;
            continue;
        }
        if (br && *s == ']') br = 0;
        *p++ = *s;
    }
    *p = 0;
    int e = regcomp(r, o, REG_EXTENDED);
    if (e) {
        char m[100];
        regerror(e, r, m, sizeof(m));
        die("regular expression /%s/: %s", o, m);
    }
    free(o);
    return r;
}

// ---- parser -------------------------------------------------------------------------------------
static struct n *node(int op, struct n *a, struct n *b) {
    struct n *x = calloc(1, sizeof(*x));
    x->op = op;
    x->a = a;
    x->b = b;
    return x;
}

static int is2(const char *s) { return tk == K_OP2 && !strcmp(o2, s); }
static int kw(int w) { return tk == K_KW && tw == w; }

static void need(int c) {
    if (tk != c) {
        char m[64];
        snprintf(m, sizeof(m), "'%c' expected", c);
        lerr(m);
    }
    lex();
}

static void nls(void) {
    while (tk == K_NLINE) lex();
}

static void ends(void) {
    while (tk == K_NLINE || tk == ';') lex();
}

static struct n *expr(int nogt), *stmt(void), *unary(int nogt);

static int global(const char *n) {
    for (int i = 0; i < ng; i++)
        if (!strcmp(gname[i], n)) return i;
    G = xrealloc(G, (ng + 1) * sizeof(*G));
    gname = xrealloc(gname, (ng + 1) * sizeof(char *));
    memset(&G[ng], 0, sizeof(*G));
    gname[ng] = xstrdup(n);
    return ng++;
}

static struct n *var(const char *n) {
    if (infn)
        for (int i = 0; i < nl_; i++)
            if (!strcmp(lname[i], n)) {
                struct n *x = node(X_LOCAL, NULL, NULL);
                x->i = i;
                return x;
            }
    struct n *x = node(X_VAR, NULL, NULL);
    x->i = global(n);
    return x;
}

static int func(const char *n) {
    for (int i = 0; i < nfn; i++)
        if (!strcmp(fns[i].name, n)) return i;
    fns = xrealloc(fns, (nfn + 1) * sizeof(*fns));
    memset(&fns[nfn], 0, sizeof(*fns));
    fns[nfn].name = xstrdup(n);
    return nfn++;
}

static int lvalue(struct n *x) { return x->op == X_VAR || x->op == X_LOCAL || x->op == X_FIELD || x->op == X_INDEX; }

static struct n *args(int close) {
    struct n *h = NULL, **t = &h;
    nls();
    while (tk != close) {
        *t = expr(0);
        t = &(*t)->next;
        nls();
        if (tk == ',') {
            lex();
            nls();
        } else if (tk != close) lerr("',' or ')' expected");
    }
    lex();
    return h;
}

static struct n *primary(int nogt) {
    struct n *x;
    char *s;
    switch (tk) {
    case K_NUMBER:
        x = node(X_NUM, NULL, NULL);
        x->num = tn;
        lex();
        return x;
    case K_STRING:
        x = node(X_STR, NULL, NULL);
        x->s = snew(ts, tsn);
        lex();
        return x;
    case '/':
    case K_OP2:
        if (tk == '/' || is2("/=")) {
            char *b = xmalloc(strlen(P) + 3);
            int n = 0, br = 0;
            if (tk == K_OP2) b[n++] = '=';
            while (*P && (*P != '/' || br)) {
                if (*P == '\n') lerr("a regular expression is not closed");
                if (*P == '\\' && P[1]) b[n++] = *P++;
                else if (*P == '[' && !br) {
                    br = 1;
                    b[n++] = *P++;
                    if (*P == '^') b[n++] = *P++;
                    if (*P == ']') b[n++] = *P++;
                    continue;
                } else if (*P == ']') br = 0;
                b[n++] = *P++;
            }
            if (!*P) lerr("a regular expression is not closed");
            P++;
            b[n] = 0;
            x = node(X_RE, NULL, NULL);
            x->re = recomp(b);
            x->s = snew(b, n);
            lex();
            return x;
        }
        if (is2("++") || is2("--")) {
            int d = *o2 == '+' ? 1 : -1;
            lex();
            x = node(X_PREINC, primary(nogt), NULL);
            x->i = d;
            if (!lvalue(x->a)) lerr("a variable is expected after ++ or --");
            return x;
        }
        break;
    case '$':
        lex();
        if (is2("++") || is2("--")) x = primary(nogt);
        else if (tk == '-') {
            lex();
            x = node(X_NEG, primary(nogt), NULL);
        } else x = primary(nogt);
        return node(X_FIELD, x, NULL);
    case '!':
    case '-':
    case '+': return unary(nogt);
    case '(':
        lex();
        nls();
        x = expr(0);
        nls();
        if (tk == ',') {
            struct n *h = x, **t = &x->next;
            while (tk == ',') {
                lex();
                nls();
                *t = expr(0);
                t = &(*t)->next;
                nls();
            }
            need(')');
            if (!kw(W_IN)) {
                x = node(X_GROUP, h, NULL);
                x->i = 1;
                return x;
            }
            lex();
            if (tk != K_NAME) lerr("an array is expected after in");
            x = node(X_IN, h, var(ts));
            lex();
            return x;
        }
        need(')');
        x = node(X_GROUP, x, NULL);
        return x;
    case K_FUNC:
        s = ts;
        lex();
        lex();
        x = node(X_CALL, args(')'), NULL);
        x->i = func(s);
        return x;
    case K_BUILTIN:
        x = node(X_BUILTIN, NULL, NULL);
        x->i = tw;
        lex();
        if (tk == '(') {
            lex();
            x->a = args(')');
        } else if (x->i != B_LENGTH) lerr("'(' expected");
        if ((x->i == B_SUB || x->i == B_GSUB) && x->a && x->a->next && x->a->next->next && !lvalue(x->a->next->next)) {
            struct n *g = x->a->next->next;
            if (g->op != X_GROUP) x->k = 1;
        }
        return x;
    case K_NAME:
        s = ts;
        lex();
        x = var(s);
        if (tk == '[') {
            lex();
            x = node(X_INDEX, x, args(']'));
            if (!x->b) lerr("an index is missing");
        }
        return x;
    case K_KW:
        if (tw == W_GETLINE) {
            lex();
            x = node(X_GETLINE, NULL, NULL);
            if (tk == '$' || tk == K_NAME) { x->a = primary(nogt); }
            if (tk == '<') {
                lex();
                x->b = primary(1);
                x->i = 1;
            }
            return x;
        }
    }
    lerr("syntax error");
    return NULL;
}

static struct n *postfix(int g) {
    struct n *x = primary(g);
    if (lvalue(x) && (is2("++") || is2("--"))) {
        struct n *y = node(X_POSTINC, x, NULL);
        y->i = *o2 == '+' ? 1 : -1;
        lex();
        return y;
    }
    return x;
}

static struct n *arith2(int op, struct n *a, struct n *b) {
    struct n *x = node(X_ADD, a, b);
    x->i = op;
    return x;
}

static struct n *power(int g) {
    struct n *x = postfix(g);
    if (tk == '^') {
        lex();
        struct n *y = tk == '-' || tk == '+' || tk == '!' ? unary(g) : power(g);
        return arith2('^', x, y);
    }
    return x;
}

static struct n *unary(int g) {
    if (tk == '!') {
        lex();
        return node(X_NOT, unary(g), NULL);
    }
    if (tk == '-') {
        lex();
        return node(X_NEG, unary(g), NULL);
    }
    if (tk == '+') {
        lex();
        return node(X_PLUS, unary(g), NULL);
    }
    return power(g);
}

static struct n *mul(int g) {
    struct n *x = unary(g);
    while (tk == '*' || tk == '/' || tk == '%') {
        int o = tk;
        lex();
        x = arith2(o, x, unary(g));
    }
    return x;
}

static struct n *add(int g) {
    struct n *x = mul(g);
    while (tk == '+' || tk == '-') {
        int o = tk;
        lex();
        x = arith2(o, x, mul(g));
    }
    return x;
}

static int starts(void) {
    return tk == K_NUMBER || tk == K_STRING || tk == K_NAME || tk == K_FUNC || tk == K_BUILTIN || tk == '$' ||
        tk == '!' || tk == '(' || tk == '-' || tk == '+' || is2("++") || is2("--");
}

static struct n *cat(int g) {
    struct n *x = add(g);
    while (starts() && !kw(W_IN)) x = node(X_CAT, x, add(g));
    return x;
}

static struct n *cmp(int g) {
    struct n *x = cat(g);
    for (;;) {
        if (tk == '|' && !g) {
            const char *sp = P;
            while (*sp == ' ' || *sp == '\t') sp++;
            if (strncmp(sp, "getline", 7)) return x;
            lex();
            lex();
            struct n *y = node(X_GETLINE, NULL, x);
            y->i = 2;
            if (tk == '$' || tk == K_NAME) y->a = primary(1);
            x = y;
            continue;
        }
        if (tk == '<' || (tk == '>' && !g) || is2("<=") || is2(">=") || is2("==") || is2("!=")) {
            int o = tk == '<'       ? 0
                : tk == '>'         ? 1
                : !strcmp(o2, "<=") ? 2
                : !strcmp(o2, ">=") ? 3
                : !strcmp(o2, "==") ? 4
                                    : 5;
            lex();
            x = node(X_CMP, x, cat(g));
            x->i = o;
            continue;
        }
        return x;
    }
}

static struct n *match(int g) {
    struct n *x = cmp(g);
    while (tk == '~' || is2("!~")) {
        int o = tk == '~' ? X_MATCH : X_NOMATCH;
        lex();
        x = node(o, x, cmp(g));
    }
    return x;
}

static struct n *inop(int g) {
    struct n *x = match(g);
    while (kw(W_IN)) {
        lex();
        if (tk != K_NAME) lerr("an array is expected after in");
        x = node(X_IN, x, var(ts));
        lex();
    }
    return x;
}

static struct n *andop(int g) {
    struct n *x = inop(g);
    while (is2("&&")) {
        lex();
        nls();
        x = node(X_AND, x, inop(g));
    }
    return x;
}

static struct n *orop(int g) {
    struct n *x = andop(g);
    while (is2("||")) {
        lex();
        nls();
        x = node(X_OR, x, andop(g));
    }
    return x;
}

static struct n *expr(int g) {
    struct n *x = orop(g);
    if (tk == '?') {
        lex();
        nls();
        struct n *a = expr(g);
        nls();
        if (tk != ':') lerr("':' expected");
        lex();
        nls();
        x = node(X_COND, x, a);
        x->c = expr(g);
        return x;
    }
    // "a b = c", "!x = y" and "$1 ~ x = y" bind the assignment to the rightmost variable
    struct n *t = x;
    if (tk == '=' || (tk == K_OP2 && o2[1] == '=' && strchr("+-*/%^", *o2))) {
        struct n **slot = &t;
        for (;;) {
            struct n *c = *slot;
            if (lvalue(c)) break;
            if (c->op == X_NOT || c->op == X_NEG || c->op == X_PLUS) slot = &c->a;
            else if (c->op == X_CAT || c->op == X_CMP || c->op == X_AND || c->op == X_OR || c->op == X_MATCH ||
                c->op == X_NOMATCH || c->op == X_ADD)
                slot = &c->b;
            else lerr("this cannot be assigned to");
        }
        int o = tk == '=' ? 0 : *o2;
        lex();
        nls();
        struct n *y = node(X_ASSIGN, *slot, expr(g));
        y->i = o;
        *slot = y;
        return t;
    }
    return x;
}

static struct n *block(void) {
    need('{');
    struct n *h = NULL, **t = &h;
    ends();
    while (tk != '}') {
        if (tk == K_END_) lerr("'}' is missing");
        *t = stmt();
        t = &(*t)->next;
        ends();
    }
    lex();
    return node(S_BLOCK, h, NULL);
}

static void endstmt(void) {
    if (tk == ';' || tk == K_NLINE) {
        lex();
        return;
    }
    if (tk != '}' && tk != K_END_) lerr("syntax error");
}

static struct n *simple(void) {
    struct n *x;
    if (kw(W_PRINT) || kw(W_PRINTF)) {
        x = node(tw == W_PRINT ? S_PRINT : S_PRINTF, NULL, NULL);
        lex();
        struct n **t = &x->a;
        if (tk != ';' && tk != K_NLINE && tk != '}' && tk != '>' && tk != '|' && !is2(">>") && tk != K_END_)
            for (;;) {
                *t = expr(1);
                t = &(*t)->next;
                if (tk != ',') break;
                lex();
                nls();
            }
        if (x->a && x->a->op == X_GROUP && x->a->i && !x->a->next) x->a = x->a->a;
        if (tk == '>' || tk == '|' || is2(">>")) {
            x->i = tk == '>' ? 1 : tk == '|' ? 3 : 2;
            lex();
            x->b = cat(1);
        }
        return x;
    }
    if (kw(W_DELETE)) {
        lex();
        if (tk != K_NAME) lerr("an array is expected after delete");
        struct n *v = var(ts);
        lex();
        x = node(S_DELETE, v, NULL);
        if (tk == '[') {
            lex();
            x->b = args(']');
        }
        return x;
    }
    return node(S_EXPR, expr(0), NULL);
}

static struct n *body1(void) {
    nls();
    if (tk == ';') {
        lex();
        return node(S_BLOCK, NULL, NULL);
    }
    return stmt();
}

static struct n *stmt(void) {
    struct n *x;
    if (tk == '{') return block();
    if (tk == ';') {
        lex();
        return node(S_BLOCK, NULL, NULL);
    }
    if (tk == K_KW) switch (tw) {
        case W_IF:
            lex();
            need('(');
            x = node(S_IF, expr(0), NULL);
            need(')');
            x->b = body1();
            {
                const char *sp = P;
                int st = tk, sw = tw, sl = line_no;
                char *ss = ts;
                while (tk == ';' || tk == K_NLINE) lex();
                if (kw(W_ELSE)) {
                    lex();
                    x->c = body1();
                } else {
                    P = sp;
                    tk = st;
                    tw = sw;
                    line_no = sl;
                    ts = ss;
                }
            }
            return x;
        case W_WHILE:
            lex();
            need('(');
            x = node(S_WHILE, expr(0), NULL);
            if (tk != ')') lerr("')' expected");
            lex();
            if (tk == ';') {
                lex();
                x->b = node(S_BLOCK, NULL, NULL);
            } else x->b = body1();
            return x;
        case W_DO:
            lex();
            x = node(S_DO, NULL, body1());
            ends();
            if (!kw(W_WHILE)) lerr("while expected");
            lex();
            need('(');
            x->a = expr(0);
            need(')');
            endstmt();
            return x;
        case W_FOR: {
            lex();
            need('(');
            if (tk == K_NAME) {
                const char *sp = P;
                char *s = ts;
                lex();
                if (kw(W_IN)) {
                    lex();
                    if (tk == K_NAME) {
                        struct n *ar = var(ts);
                        lex();
                        if (tk == ')') {
                            lex();
                            x = node(S_FORIN, var(s), ar);
                            x->c = body1();
                            return x;
                        }
                    }
                }
                P = sp;
                tk = K_NAME;
                ts = s;
            }
            x = node(S_FOR, NULL, NULL);
            if (tk != ';') x->a = simple();
            need(';');
            nls();
            if (tk != ';') x->b = expr(0);
            need(';');
            nls();
            if (tk != ')') x->c = simple();
            need(')');
            if (tk == ';') {
                lex();
                x->d = node(S_BLOCK, NULL, NULL);
            } else x->d = body1();
            return x;
        }
        case W_NEXT:
            lex();
            endstmt();
            return node(S_NEXT, NULL, NULL);
        case W_NEXTFILE:
            lex();
            endstmt();
            return node(S_NEXTFILE, NULL, NULL);
        case W_BREAK:
            lex();
            endstmt();
            return node(S_BREAK, NULL, NULL);
        case W_CONTINUE:
            lex();
            endstmt();
            return node(S_CONTINUE, NULL, NULL);
        case W_EXIT:
        case W_RETURN:
            x = node(tw == W_EXIT ? S_EXIT : S_RETURN, NULL, NULL);
            lex();
            if (tk != ';' && tk != K_NLINE && tk != '}' && tk != K_END_) x->a = expr(0);
            endstmt();
            return x;
        }
    x = simple();
    endstmt();
    return x;
}

static void program(const char *src) {
    P = src;
    tk = K_NLINE;
    lex();
    for (ends(); tk != K_END_; ends()) {
        if (kw(W_FUNCTION)) {
            lex();
            if (tk != K_NAME && tk != K_FUNC) lerr("a function name is expected");
            int f = func(ts);
            lex();
            need('(');
            nl_ = 0;
            while (tk != ')') {
                if (tk != K_NAME || nl_ >= 64) lerr("a parameter name is expected");
                lname[nl_++] = ts;
                lex();
                nls();
                if (tk == ',') {
                    lex();
                    nls();
                }
            }
            lex();
            nls();
            infn = 1;
            struct n *b = block();
            infn = 0;
            fns[f].body = b;
            fns[f].np = nl_;
            fns[f].defined = 1;
            continue;
        }
        struct rule r = { 0 };
        if (kw(W_BEGIN)) {
            r.kind = 1;
            lex();
        } else if (kw(W_END)) {
            r.kind = 2;
            lex();
        } else if (tk != '{') {
            r.p = expr(0);
            if (tk == ',') {
                lex();
                nls();
                r.q = expr(0);
            }
        }
        if (tk == '{') r.body = block();
        else if (r.kind) lerr("'{' expected");
        rules = xrealloc(rules, (nrules + 1) * sizeof(r));
        rules[nrules++] = r;
    }
    for (int i = 0; i < nfn; i++)
        if (!fns[i].defined) die("the function %s is not defined", fns[i].name);
}

// ---- records and fields -------------------------------------------------------------------------
static val *F;
static int nf, cf, split_ok, rec_ok = 1;
static struct cell *frame;
static int depth;
static struct cell pool_frame[8192];
static int fp;

static regex_t *dynre(struct str *s) {
    static struct {
        struct str *k;
        regex_t *r;
    } c[64];
    u32 h = ahash(s->s, s->n) & 63;
    if (c[h].k && c[h].k->n == s->n && !memcmp(c[h].k->s, s->s, s->n)) return c[h].r;
    if (c[h].k) {
        sfree(c[h].k);
        regfree(c[h].r);
        free(c[h].r);
    }
    c[h].k = sref(s);
    return c[h].r = recomp(s->s);
}

static void field_room(int n) {
    if (n + 1 >= cf) {
        int c = MAX(n + 2, cf * 2 + 32);
        F = xrealloc(F, c * sizeof(*F));
        memset(F + cf, 0, (c - cf) * sizeof(*F));
        cf = c;
    }
}

static int split_text(
    const char *s, int n, struct str *fs, regex_t *re, void (*put)(void *, int, const char *, int), void *arg) {
    int k = 0;
    const char *e = s + n;
    if (!n) return 0;
    if (!re && fs && fs->n == 1 && *fs->s == ' ') {
        while (s < e) {
            while (s < e && isspace((u8)*s)) s++;
            if (s == e) break;
            const char *b = s;
            while (s < e && !isspace((u8)*s)) s++;
            put(arg, ++k, b, s - b);
        }
        return k;
    }
    if (!re && fs && !fs->n) {
        while (s < e) {
            const char *b = s++;
            while (s < e && (*s & 0xC0) == 0x80) s++;
            put(arg, ++k, b, s - b);
        }
        return k;
    }
    if (!re && fs && fs->n == 1 && *fs->s != '\\') {
        for (;;) {
            const char *b = memchr(s, *fs->s, e - s);
            if (!b) b = e;
            put(arg, ++k, s, b - s);
            if (b == e) return k;
            s = b + 1;
        }
    }
    if (!re) re = dynre(fs);
    regmatch_t m[1];
    const char *from = s;
    int fl = 0;
    while (from <= e && !regexec(re, from, 1, m, fl)) {
        fl = REG_NOTBOL;
        if (m[0].rm_eo == m[0].rm_so) {
            if (from + m[0].rm_so >= e) break;
            from += m[0].rm_so + 1;
            continue;
        }
        put(arg, ++k, s, from + m[0].rm_so - s);
        s = from = from + m[0].rm_eo;
    }
    put(arg, ++k, s, e - s);
    return k;
}

static void put_field(void *a, int i, const char *s, int n) {
    (void)a;
    field_room(i);
    vfree(F[i]);
    F[i] = vinput(s, n);
}

static void need_fields(void) {
    if (split_ok) return;
    split_ok = 1;
    struct str *s = tostr(F[0]), *fs = tostr(G[V_FS].v);
    int para = G[V_RS].v.t & STR && !G[V_RS].v.s->n;
    if (para && !(fs->n == 1 && *fs->s == ' ')) {
        char b[300];
        snprintf(b, sizeof(b), fs->n == 1 && strchr(".[]()*+?{}|^$\\", *fs->s) ? "(\\%s)|\n" : "(%s)|\n", fs->s);
        struct str *x = snew(b, strlen(b));
        nf = split_text(s->s, s->n, x, NULL, put_field, NULL);
        sfree(x);
    } else nf = split_text(s->s, s->n, fs, NULL, put_field, NULL);
    sfree(s);
    sfree(fs);
    vfree(G[V_NF].v);
    G[V_NF].v = vnum(nf);
}

static void set_record(const char *s, int n) {
    field_room(0);
    vfree(F[0]);
    F[0] = vinput(s, n);
    split_ok = 0;
    rec_ok = 1;
}

static void need_record(void) {
    if (rec_ok) return;
    rec_ok = 1;
    struct str *ofs = tostr(G[V_OFS].v);
    int n = 0;
    struct str **t = xmalloc((nf + 1) * sizeof(*t));
    for (int i = 1; i <= nf; i++) {
        t[i] = tostr(F[i]);
        n += t[i]->n + (i > 1 ? ofs->n : 0);
    }
    struct str *r = snew(NULL, n);
    char *p = r->s;
    for (int i = 1; i <= nf; i++) {
        if (i > 1) {
            memcpy(p, ofs->s, ofs->n);
            p += ofs->n;
        }
        memcpy(p, t[i]->s, t[i]->n);
        p += t[i]->n;
        sfree(t[i]);
    }
    free(t);
    sfree(ofs);
    field_room(0);
    vfree(F[0]);
    F[0] = vstr(r);
}

static void set_nf(int n) {
    need_fields();
    if (n < 0) n = 0;
    field_room(n);
    for (int i = nf + 1; i <= n; i++) {
        vfree(F[i]);
        F[i] = vtext("");
    }
    nf = n;
    rec_ok = 0;
}

static struct arr *arr_of(struct n *x) {
    struct cell *c = x->op == X_LOCAL ? &frame[x->i] : &G[x->i];
    while (c->ref) c = c->ref;
    if (c->v.t) die("a plain variable is used as an array");
    if (!c->a) {
        c->a = anew();
        c->owned = 1;
    }
    return c->a;
}

static val eval(struct n *x);

static struct str *index_of(struct n *x) {
    val v = eval(x);
    struct str *s = tostr(v);
    vfree(v);
    for (x = x->next; x; x = x->next) {
        struct str *sep = tostr(G[V_SUBSEP].v), *b, *r;
        v = eval(x);
        b = tostr(v);
        vfree(v);
        r = snew(NULL, s->n + sep->n + b->n);
        memcpy(r->s, s->s, s->n);
        memcpy(r->s + s->n, sep->s, sep->n);
        memcpy(r->s + s->n + sep->n, b->s, b->n);
        sfree(s);
        sfree(sep);
        sfree(b);
        s = r;
    }
    return s;
}

static void assign(struct n *t, val v) {  // takes v
    if (t->op == X_VAR) {
        struct cell *c = &G[t->i];
        if (c->a) die("an array is used as a plain variable");
        vfree(c->v);
        c->v = v;
        if (t->i == V_NF) set_nf(tonum(v));
        return;
    }
    if (t->op == X_LOCAL) {
        struct cell *c = &frame[t->i];
        vfree(c->v);
        c->v = v;
        c->ref = NULL;
        return;
    }
    if (t->op == X_FIELD) {
        val i = eval(t->a);
        int k = tonum(i);
        vfree(i);
        if (k < 0 || k > 1 << 20) die("the field number %d is not valid", k);
        if (!k) {
            struct str *s = tostr(v);
            set_record(s->s, s->n);
            sfree(s);
            vfree(v);
            return;
        }
        need_fields();
        if (k > nf) {
            set_nf(k);
            vfree(G[V_NF].v);
            G[V_NF].v = vnum(k);
        }
        vfree(F[k]);
        F[k] = v;
        rec_ok = 0;
        return;
    }
    struct str *k = index_of(t->b);
    val *p = aget(arr_of(t->a), k, 1);
    vfree(*p);
    *p = v;
    sfree(k);
}

// ---- input and output ---------------------------------------------------------------------------
// kind 1 > 2 >> 3 | 4 < 5 |getline
struct rd {
    FILE *f;
    char *b;
    size_t n, cap, pos;
    int eof;
};

static struct rd in0;

static struct stream {
    char *name;
    int kind;
    FILE *f;
    struct rd r;
} *st;

static int nst;

static struct stream *stream(const char *name, int kind) {
    for (int i = 0; i < nst; i++)
        if (st[i].f && !strcmp(st[i].name, name) && (st[i].kind == kind || (st[i].kind < 3 && kind < 3))) return &st[i];
    fflush(stdout);
    FILE *f = kind < 3 ? !strcmp(name, "/dev/stdout") ? stdout
            : !strcmp(name, "/dev/stderr")            ? stderr
                                                      : fopen(name, kind == 1 ? "w" : "a")
        : kind == 3    ? popen(name, "w")
        : kind == 4    ? !strcmp(name, "-") ? stdin : fopen(name, "r")
                       : popen(name, "r");
    if (!f) return NULL;
    st = xrealloc(st, (nst + 1) * sizeof(*st));
    st[nst] = (struct stream){ xstrdup(name), kind, f, { f, NULL, 0, 0, 0, 0 } };
    return &st[nst++];
}

static int sclose(const char *name) {
    int r = -1;
    for (int i = 0; i < nst; i++)
        if (st[i].f && !strcmp(st[i].name, name)) {
            FILE *f = st[i].f;
            st[i].f = NULL;
            free(st[i].r.b);
            st[i].r.b = NULL;
            if (f == stdout || f == stderr || f == stdin) {
                fflush(f);
                r = 0;
                continue;
            }
            r = st[i].kind == 3 || st[i].kind == 5 ? pclose(f) : fclose(f);
            if (st[i].kind == 3 || st[i].kind == 5) r = WIFEXITED(r) ? WEXITSTATUS(r) : 256 + WTERMSIG(r);
        }
    return r;
}

static int fill(struct rd *r) {
    if (r->eof) return 0;
    if (r->pos) {
        memmove(r->b, r->b + r->pos, r->n - r->pos);
        r->n -= r->pos;
        r->pos = 0;
    }
    if (r->cap - r->n < 4097) r->b = xrealloc(r->b, r->cap = r->cap * 2 + 8192);
    ssize_t k;
    do k = read(fileno(r->f), r->b + r->n, r->cap - r->n - 1);
    while (k < 0 && errno == EINTR);
    if (k <= 0) {
        r->eof = 1;
        return 0;
    }
    r->n += k;
    r->b[r->n] = 0;
    return 1;
}

static int record(struct rd *r, const char **s, int *n) {  // next record; the text stays valid until the next call
    struct str *rs = tostr(G[V_RS].v);
    int res = 0;
    if (!r->b) fill(r);
    if (!r->b) {
        sfree(rs);
        return 0;
    }
    if (!rs->n) {
        for (;;) {
            while (r->pos < r->n && r->b[r->pos] == '\n') r->pos++;
            if (r->pos < r->n || !fill(r)) break;
        }
        size_t o = 0;
        for (;;) {
            char *p = r->pos + o < r->n ? strstr(r->b + r->pos + o, "\n\n") : NULL;
            if (p) {
                *s = r->b + r->pos;
                *n = p - *s;
                r->pos += *n + 2;
                res = 1;
                break;
            }
            o = r->n - r->pos ? r->n - r->pos - 1 : 0;
            if (!fill(r)) {
                if (r->pos < r->n) {
                    *s = r->b + r->pos;
                    *n = r->n - r->pos;
                    while (*n && (*s)[*n - 1] == '\n') (*n)--;
                    r->pos = r->n;
                    res = 1;
                }
                break;
            }
        }
    } else {
        size_t o = 0;
        regex_t *re = rs->n > 1 ? dynre(rs) : NULL;
        for (;;) {
            char *p = NULL;
            int l = 1;
            if (re) {
                regmatch_t m[1];
                if (r->pos < r->n && !regexec(re, r->b + r->pos, 1, m, 0) && m[0].rm_eo > m[0].rm_so &&
                    (r->eof || r->pos + m[0].rm_eo < r->n)) {
                    p = r->b + r->pos + m[0].rm_so;
                    l = m[0].rm_eo - m[0].rm_so;
                }
            } else if (r->pos + o < r->n) p = memchr(r->b + r->pos + o, *rs->s, r->n - r->pos - o);
            if (p) {
                *s = r->b + r->pos;
                *n = p - *s;
                r->pos += *n + l;
                res = 1;
                break;
            }
            o = r->n - r->pos;
            if (!fill(r)) {
                if (re && !regexec(re, r->b + r->pos, 0, NULL, 0) && r->pos < r->n && !o) continue;
                if (r->pos < r->n) {
                    *s = r->b + r->pos;
                    *n = r->n - r->pos;
                    r->pos = r->n;
                    res = 1;
                }
                break;
            }
        }
    }
    sfree(rs);
    return res;
}

static int argi = 1, used_file;

static int next_main(const char **s, int *n) {  // from the files on the command line
    for (;;) {
        if (in0.f) {
            if (record(&in0, s, n)) return 1;
            if (in0.f != stdin) fclose(in0.f);
            free(in0.b);
            memset(&in0, 0, sizeof(in0));
        }
        int ac = tonum(G[V_ARGC].v);
        char *file = NULL;
        while (argi < ac && !file) {
            char b[16];
            sprintf(b, "%d", argi++);
            struct str *k = snew(b, strlen(b));
            val *v = aget(G[V_ARGV].a, k, 0);
            sfree(k);
            if (!v) continue;
            struct str *a = tostr(*v);
            char *eq = strchr(a->s, '=');
            int ok = eq && eq > a->s && !isdigit((u8)*a->s);
            for (char *p = a->s; ok && p < eq; p++)
                if (!isalnum((u8)*p) && *p != '_') ok = 0;
            if (ok) {
                *eq = 0;
                struct n t = { .op = X_VAR, .i = global(a->s) };
                assign(&t, vinput(eq + 1, strlen(eq + 1)));
                *eq = '=';
            } else if (a->n) file = xstrdup(a->s);
            sfree(a);
        }
        if (!file) {
            if (used_file) return 0;
            file = "-";
        }
        used_file = 1;
        in0.f = !strcmp(file, "-") ? stdin : fopen(file, "r");
        if (!in0.f) {
            warn("%s", file);
            failed = 2;
            continue;
        }
        vfree(G[V_FILENAME].v);
        G[V_FILENAME].v = vtext(strcmp(file, "-") ? file : "");
        vfree(G[V_FNR].v);
        G[V_FNR].v = vnum(0);
    }
}

static void bump(int k) {
    double d = tonum(G[k].v) + 1;
    vfree(G[k].v);
    G[k].v = vnum(d);
}

struct ob {
    char *b;
    int n, cap;
};

static void oput(struct ob *o, const char *s, int n) {
    if (o->n + n + 1 > o->cap) o->b = xrealloc(o->b, o->cap = (o->n + n + 1) * 2);
    memcpy(o->b + o->n, s, n);
    o->n += n;
    o->b[o->n] = 0;
}

static int chars(const char *s, int n) {
    int c = 0;
    for (int i = 0; i < n; i++) c += (s[i] & 0xC0) != 0x80;
    return c;
}

static int offset(const char *s, int n, int c) {
    int i = 0;
    while (i < n && c > 0) {
        i++;
        while (i < n && (s[i] & 0xC0) == 0x80) i++;
        c--;
    }
    return i;
}

static struct str *format(struct n *a) {
    val fv = eval(a);
    struct str *f = tostr(fv);
    vfree(fv);
    a = a->next;
    struct ob o = { 0 };
    oput(&o, "", 0);
    for (const char *p = f->s; *p; p++) {
        if (*p != '%') {
            const char *q = strchrnul(p, '%');
            oput(&o, p, q - p);
            p = q - 1;
            continue;
        }
        if (p[1] == '%') {
            oput(&o, "%", 1);
            p++;
            continue;
        }
        char sp[64] = "%", b[512];
        int k = 1;
        p++;
        while (*p && strchr("-+ #0", *p) && k < 50) sp[k++] = *p++;
        for (int i = 0; i < 2; i++) {
            if (*p == '*') {
                val v = a ? eval(a) : (val){ 0 };
                if (a) a = a->next;
                k += sprintf(sp + k, "%d", (int)tonum(v));
                vfree(v);
                p++;
            } else
                while (isdigit((u8)*p) && k < 50) sp[k++] = *p++;
            if (i || *p != '.') break;
            sp[k++] = *p++;
        }
        while (*p == 'l' || *p == 'h') p++;
        char c = *p;
        if (!c) break;
        val v = a ? eval(a) : (val){ 0 };
        int has = a != NULL;
        if (a) a = a->next;
        if (c == 's') {
            struct str *s = tostr(v);
            sp[k++] = 's';
            sp[k] = 0;
            if (k == 2) oput(&o, s->s, s->n);
            else {
                const char *q = sp + 1;
                int left = 0, w = 0, pr = -1;
                for (; strchr("-+ #0", *q); q++) left |= *q == '-';
                while (isdigit((u8)*q)) w = w * 10 + *q++ - '0';
                if (*q == '.') {
                    pr = 0;
                    q++;
                    while (isdigit((u8)*q)) pr = pr * 10 + *q++ - '0';
                }
                int n = pr >= 0 ? offset(s->s, s->n, pr) : s->n, c2 = chars(s->s, n);
                for (int i = c2; !left && i < w; i++) oput(&o, " ", 1);
                oput(&o, s->s, n);
                for (int i = c2; left && i < w; i++) oput(&o, " ", 1);
            }
            sfree(s);
        } else if (c == 'c') {
            if (v.t & NUM && !(v.t & STR)) {
                int ch = v.n;
                char u[5];
                int l = 0;
                if (ch < 128) u[l++] = ch;
                else if (ch < 0x800) {
                    u[l++] = 0xC0 | ch >> 6;
                    u[l++] = 0x80 | (ch & 63);
                } else {
                    u[l++] = 0xE0 | ch >> 12;
                    u[l++] = 0x80 | (ch >> 6 & 63);
                    u[l++] = 0x80 | (ch & 63);
                }
                oput(&o, u, l);
            } else if (has && v.t & STR && v.s->n) oput(&o, v.s->s, 1);
        } else if (strchr("diouxX", c)) {
            double d = tonum(v);
            sp[k++] = 'l';
            sp[k++] = 'l';
            sp[k++] = c == 'i' ? 'd' : c;
            sp[k] = 0;
            int l = c == 'd' || c == 'i'
                ? snprintf(b, sizeof(b), sp, (long long)d)
                : snprintf(b, sizeof(b), sp, d < 0 ? (unsigned long long)(long long)d : (unsigned long long)d);
            oput(&o, b, MIN(l, 511));
        } else if (strchr("eEfFgGaA", c)) {
            sp[k++] = c;
            sp[k] = 0;
            int l = snprintf(b, sizeof(b), sp, tonum(v));
            oput(&o, b, MIN(l, 511));
        } else oput(&o, sp, k), oput(&o, &c, 1);
        vfree(v);
    }
    sfree(f);
    struct str *r = snew(o.b, o.n);
    free(o.b);
    return r;
}

// ---- evaluation ---------------------------------------------------------------------------------
enum { Q_OK, Q_BREAK, Q_CONTINUE, Q_NEXT, Q_NEXTFILE, Q_EXIT, Q_RETURN };
static val retval;
static int exit_code;
static int run(struct n *x);

static regex_t *re_of(struct n *x, struct str **tmp) {
    *tmp = NULL;
    if (x->op == X_RE) return x->re;
    val v = eval(x);
    struct str *s = tostr(v);
    vfree(v);
    *tmp = s;
    return dynre(s);
}

static double arith(int o, double a, double b) {
    switch (o) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/':
        if (!b) die("division by zero");
        return a / b;
    case '%':
        if (!b) die("division by zero");
        return fmod(a, b);
    case '^': return pow(a, b);
    }
    return 0;
}

struct spa {
    struct arr *a;
};

static void put_elem(void *a, int i, const char *s, int n) {
    char b[16];
    sprintf(b, "%d", i);
    struct str *k = snew(b, strlen(b));
    val *v = aget(((struct spa *)a)->a, k, 1);
    vfree(*v);
    *v = vinput(s, n);
    sfree(k);
}

static val builtin(struct n *x) {
    struct n *a = x->a, *b = a ? a->next : NULL, *c = b ? b->next : NULL;
    val v = { 0 }, w;
    struct str *s, *t, *tmp;
    double d;
#define N1 (v = a ? eval(a) : (val){ 0 }, d = tonum(v), vfree(v), d)
#define NEED(k)                                                  \
    do {                                                         \
        struct n *_p = a;                                        \
        for (int _i = 0; _i < (k); _i++) {                       \
            if (!_p) die("%s: too few arguments", bnames[x->i]); \
            _p = _p->next;                                       \
        }                                                        \
    } while (0)
    switch (x->i) {
    case B_LENGTH:
        if (a && (a->op == X_VAR || a->op == X_LOCAL)) {
            struct cell *q = a->op == X_LOCAL ? &frame[a->i] : &G[a->i];
            while (q->ref) q = q->ref;
            if (q->a) return vnum(q->a->n);
        }
        if (!a) need_record();
        v = a ? eval(a) : vdup(F[0]);
        s = tostr(v);
        vfree(v);
        d = chars(s->s, s->n);
        sfree(s);
        return vnum(d);
    case B_SUBSTR: {
        NEED(2);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        w = eval(b);
        double m = tonum(w);
        vfree(w);
        double l = 1e18;
        if (c) {
            w = eval(c);
            l = tonum(w);
            vfree(w);
        }
        m = MAX(trunc(m), 1);
        l = trunc(l);
        int L = chars(s->s, s->n);
        double e = m + l;
        if (e > L + 1) e = L + 1;
        if (!(e > m)) {
            sfree(s);
            return vtext("");
        }
        int i = offset(s->s, s->n, m - 1), j = i + offset(s->s + i, s->n - i, e - m);
        v = vstr(snew(s->s + i, j - i));
        sfree(s);
        return v;
    }
    case B_INDEX: {
        NEED(2);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        v = eval(b);
        t = tostr(v);
        vfree(v);
        char *p = memmem(s->s, s->n, t->s, t->n);
        d = p ? chars(s->s, p - s->s) + 1 : 0;
        sfree(s);
        sfree(t);
        return vnum(d);
    }
    case B_SPLIT: {
        NEED(2);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        struct spa q = { arr_of(b) };
        struct str *fs = NULL;
        regex_t *re = NULL;
        if (c && c->op == X_RE) re = c->re;
        else if (c) {
            v = eval(c);
            fs = tostr(v);
            vfree(v);
        } else fs = tostr(G[V_FS].v);
        aclear(q.a);
        d = split_text(s->s, s->n, fs, re, put_elem, &q);
        sfree(s);
        if (fs) sfree(fs);
        return vnum(d);
    }
    case B_SUB:
    case B_GSUB:
    case B_GENSUB: {
        NEED(2);
        regex_t *re = re_of(a, &tmp);
        v = eval(b);
        t = tostr(v);
        vfree(v);
        struct n *tg = c;
        int nth = 1, glob = x->i == B_GSUB, gen = x->i == B_GENSUB;
        if (gen) {
            NEED(3);
            v = eval(c);
            struct str *h = tostr(v);
            vfree(v);
            glob = *h->s == 'g' || *h->s == 'G';
            nth = glob ? 1 : MAX(atoi(h->s), 1);
            sfree(h);
            tg = c->next;
        }
        if (tg) v = eval(tg);
        else {
            need_record();
            v = vdup(F[0]);
        }
        s = tostr(v);
        vfree(v);
        struct ob o = { 0 };
        oput(&o, "", 0);
        int at = 0, k = 0, cnt = 0, fl = 0;
        regmatch_t m[10];
        int last_end = -1;
        while (at <= s->n && !regexec(re, s->s + at, 10, m, fl)) {
            fl = REG_NOTBOL;
            int i = at + m[0].rm_so, j = at + m[0].rm_eo;
            if (i == j && i == last_end) {
                if (i < s->n) oput(&o, s->s + i, 1);
                at = i + 1;
                last_end = -1;
                continue;
            }
            oput(&o, s->s + at, i - at);
            k++;
            if (k < nth) {
                oput(&o, s->s + i, j - i);
            } else {
                cnt++;
                for (const char *p = t->s; *p; p++) {
                    if (*p == '\\' && (p[1] == '&' || p[1] == '\\')) {
                        oput(&o, ++p, 1);
                        continue;
                    }
                    if (gen && *p == '\\' && isdigit((u8)p[1])) {
                        int g = *++p - '0';
                        if (m[g].rm_so >= 0) oput(&o, s->s + at + m[g].rm_so, m[g].rm_eo - m[g].rm_so);
                        continue;
                    }
                    if (*p == '&') oput(&o, s->s + i, j - i);
                    else oput(&o, p, 1);
                }
            }
            if (i == j) {
                if (i < s->n) oput(&o, s->s + i, 1);
                at = i + 1;
            } else {
                at = j;
                last_end = j;
            }
            if (cnt && !glob) break;
        }
        if (at < s->n) oput(&o, s->s + at, s->n - at);
        if (tmp) sfree(tmp);
        sfree(t);
        if (gen) {
            v = vstr(snew(o.b, o.n));
            free(o.b);
            sfree(s);
            return v;
        }
        sfree(s);
        if (cnt) {
            struct n f0 = { .op = X_FIELD }, z = { .op = X_NUM };
            f0.a = &z;
            if (tg && lvalue(tg)) assign(tg, vstr(snew(o.b, o.n)));
            else if (!tg) assign(&f0, vstr(snew(o.b, o.n)));
        }
        free(o.b);
        return vnum(cnt);
    }
    case B_MATCH: {
        NEED(2);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        regex_t *re = re_of(b, &tmp);
        regmatch_t m[10];
        int hit = !regexec(re, s->s, 10, m, 0);
        d = hit ? chars(s->s, m[0].rm_so) + 1 : 0;
        vfree(G[V_RSTART].v);
        G[V_RSTART].v = vnum(d);
        vfree(G[V_RLENGTH].v);
        G[V_RLENGTH].v = vnum(hit ? chars(s->s + m[0].rm_so, m[0].rm_eo - m[0].rm_so) : -1);
        if (c) {
            struct spa q = { arr_of(c) };
            aclear(q.a);
            for (int i = 0; hit && i < 10; i++)
                if (m[i].rm_so >= 0) put_elem(&q, i, s->s + m[i].rm_so, m[i].rm_eo - m[i].rm_so);
        }
        sfree(s);
        if (tmp) sfree(tmp);
        return vnum(d);
    }
    case B_SPRINTF: NEED(1); return vstr(format(a));
    case B_SIN: return vnum(sin(N1));
    case B_COS: return vnum(cos(N1));
    case B_ATAN2: {
        NEED(2);
        double p = N1;
        v = eval(b);
        d = tonum(v);
        vfree(v);
        return vnum(atan2(p, d));
    }
    case B_EXP: return vnum(exp(N1));
    case B_LOG: return vnum(log(N1));
    case B_SQRT: return vnum(sqrt(N1));
    case B_INT: return vnum(trunc(N1));
    case B_RAND: return vnum(drand48());
    case B_SRAND: {
        static double seed;
        double o = seed;
        seed = a ? N1 : time(NULL);
        srand48(seed);
        return vnum(o);
    }
    case B_TOLOWER:
    case B_TOUPPER: {
        NEED(1);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        t = snew(s->s, s->n);
        sfree(s);
        for (int i = 0; i < t->n; i++) t->s[i] = x->i == B_TOLOWER ? tolower((u8)t->s[i]) : toupper((u8)t->s[i]);
        return vstr(t);
    }
    case B_SYSTEM: {
        NEED(1);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        fflush(NULL);
        int r = system(s->s);
        sfree(s);
        return vnum(WIFEXITED(r) ? WEXITSTATUS(r) : 256 + WTERMSIG(r));
    }
    case B_CLOSE:
        NEED(1);
        v = eval(a);
        s = tostr(v);
        vfree(v);
        d = sclose(s->s);
        sfree(s);
        return vnum(d);
    case B_FFLUSH:
        if (a) vfree(eval(a));
        fflush(NULL);
        return vnum(0);
    case B_SYSTIME: return vnum(time(NULL));
    case B_STRFTIME: {
        char o[512];
        time_t z = time(NULL);
        s = NULL;
        if (a) {
            v = eval(a);
            s = tostr(v);
            vfree(v);
        }
        if (b) {
            v = eval(b);
            z = tonum(v);
            vfree(v);
        }
        if (!strftime(o, sizeof(o), s ? s->s : "%a %b %e %H:%M:%S %Z %Y", localtime(&z))) *o = 0;
        if (s) sfree(s);
        return vtext(o);
    }
    case B_AND:
    case B_OR:
    case B_XOR:
    case B_LSHIFT:
    case B_RSHIFT: {
        NEED(2);
        unsigned long long p = N1, q;
        v = eval(b);
        q = tonum(v);
        vfree(v);
        return vnum(x->i == B_AND  ? p & q
                : x->i == B_OR     ? p | q
                : x->i == B_XOR    ? p ^ q
                : x->i == B_LSHIFT ? p << q
                                   : p >> q);
    }
    }
    return v;
}

static int compare(val a, val b) {
    int na = (a.t & NUM && (!(a.t & STR) || a.t & LOOK)) || !a.t,
        nb = (b.t & NUM && (!(b.t & STR) || b.t & LOOK)) || !b.t;
    if (na && nb && (a.t || b.t)) return a.n < b.n ? -1 : a.n > b.n;
    if (!a.t && !b.t) return 0;
    struct str *x = tostr(a), *y = tostr(b);
    int r = memcmp(x->s, y->s, MIN(x->n, y->n));
    if (!r) r = x->n - y->n;
    sfree(x);
    sfree(y);
    return r;
}

static val eval(struct n *x) {
    val a, b;
    struct str *s, *t;
    switch (x->op) {
    case X_NUM: return vnum(x->num);
    case X_STR: return vstr(sref(x->s));
    case X_RE:
        need_record();
        s = tostr(F[0]);
        a = vnum(!regexec(x->re, s->s, 0, NULL, 0));
        sfree(s);
        return a;
    case X_GROUP:
        if (x->i) return vstr(index_of(x->a));
        a = eval(x->a);
        return a;
    case X_VAR:
        if (x->i == V_NF) need_fields();
        if (G[x->i].a) die("the array %s is used as a plain variable", gname[x->i]);
        return vdup(G[x->i].v);
    case X_LOCAL:
        if (frame[x->i].a || (frame[x->i].ref && frame[x->i].ref->a)) die("an array is used as a plain variable");
        return vdup(frame[x->i].v);
    case X_FIELD: {
        a = eval(x->a);
        int k = tonum(a);
        vfree(a);
        if (k < 0) die("the field number %d is not valid", k);
        if (!k) {
            need_record();
            return vdup(F[0]);
        }
        need_fields();
        return k <= nf ? vdup(F[k]) : (val){ 0 };
    }
    case X_INDEX:
        s = index_of(x->b);
        a = vdup(*aget(arr_of(x->a), s, 1));
        sfree(s);
        return a;
    case X_ASSIGN:
        b = eval(x->b);
        if (x->i) {
            a = eval(x->a);
            double d = arith(x->i, tonum(a), tonum(b));
            vfree(a);
            vfree(b);
            b = vnum(d);
        }
        assign(x->a, vdup(b));
        return b;
    case X_COND:
        a = eval(x->a);
        {
            int k = truth(a);
            vfree(a);
            return eval(k ? x->b : x->c);
        }
    case X_OR:
    case X_AND: {
        a = eval(x->a);
        int k = truth(a);
        vfree(a);
        if (k == (x->op == X_OR)) return vnum(k);
        b = eval(x->b);
        k = truth(b);
        vfree(b);
        return vnum(k);
    }
    case X_IN:
        s = index_of(x->a);
        a = vnum(aget(arr_of(x->b), s, 0) != NULL);
        sfree(s);
        return a;
    case X_MATCH:
    case X_NOMATCH: {
        a = eval(x->a);
        s = tostr(a);
        vfree(a);
        regex_t *re = re_of(x->b, &t);
        int hit = !regexec(re, s->s, 0, NULL, 0);
        sfree(s);
        if (t) sfree(t);
        return vnum(hit == (x->op == X_MATCH));
    }
    case X_CMP: {
        a = eval(x->a);
        b = eval(x->b);
        int c = compare(a, b);
        vfree(a);
        vfree(b);
        switch (x->i) {
        case 0: return vnum(c < 0);
        case 1: return vnum(c > 0);
        case 2: return vnum(c <= 0);
        case 3: return vnum(c >= 0);
        case 4: return vnum(!c);
        default: return vnum(c != 0);
        }
    }
    case X_CAT: {
        a = eval(x->a);
        s = tostr(a);
        vfree(a);
        b = eval(x->b);
        t = tostr(b);
        vfree(b);
        struct str *r = snew(NULL, s->n + t->n);
        memcpy(r->s, s->s, s->n);
        memcpy(r->s + s->n, t->s, t->n);
        sfree(s);
        sfree(t);
        return vstr(r);
    }
    case X_ADD: {
        a = eval(x->a);
        b = eval(x->b);
        double d = arith(x->i, tonum(a), tonum(b));
        vfree(a);
        vfree(b);
        return vnum(d);
    }
    case X_NEG:
        a = eval(x->a);
        b = vnum(-tonum(a));
        vfree(a);
        return b;
    case X_PLUS:
        a = eval(x->a);
        b = vnum(tonum(a));
        vfree(a);
        return b;
    case X_NOT:
        a = eval(x->a);
        b = vnum(!truth(a));
        vfree(a);
        return b;
    case X_PREINC:
    case X_POSTINC: {
        a = eval(x->a);
        double d = tonum(a);
        vfree(a);
        assign(x->a, vnum(d + x->i));
        return vnum(x->op == X_PREINC ? d + x->i : d);
    }
    case X_BUILTIN: return builtin(x);
    case X_CALL: {
        // arguments are evaluated in the frame of the caller
        struct fn *f = &fns[x->i];
        if (fp + f->np + 1 > LEN(pool_frame) || depth > 1000) die("functions are nested too deeply");
        struct cell *fr = &pool_frame[fp];
        memset(fr, 0, (f->np + 1) * sizeof(*fr));
        int i = 0, base = fp;
        fp += f->np;
        for (struct n *p = x->a; p; p = p->next, i++) {
            if (i >= f->np) die("%s: too many arguments", f->name);
            if (p->op == X_VAR || p->op == X_LOCAL) {
                struct cell *c = p->op == X_LOCAL ? &frame[p->i] : &G[p->i];
                while (c->ref) c = c->ref;
                if (p->op == X_VAR && p->i == V_NF) need_fields();
                if (c->a || !c->v.t) {
                    fr[i].ref = c;
                    continue;
                }
            }
            fr[i].v = eval(p);
        }
        struct cell *of = frame;
        frame = fr;
        depth++;
        retval = (val){ 0 };
        int r = run(f->body);
        depth--;
        frame = of;
        val v = r == Q_RETURN ? retval : (val){ 0 };
        retval = (val){ 0 };
        for (i = 0; i < f->np; i++) {
            vfree(fr[i].v);
            if (fr[i].owned && fr[i].a) {
                aclear(fr[i].a);
                free(fr[i].a->b);
                free(fr[i].a);
            }
        }
        fp = base;
        if (r == Q_EXIT) {
            fflush(NULL);
            exit(exit_code);
        }
        return v;
    }
    case X_GETLINE: {
        const char *p;
        int n, r;
        if (x->i) {
            a = eval(x->b);
            s = tostr(a);
            vfree(a);
            struct stream *q = stream(s->s, x->i == 1 ? 4 : 5);
            sfree(s);
            if (!q) return vnum(-1);
            r = record(&q->r, &p, &n);
        } else r = next_main(&p, &n);
        if (!r) return vnum(0);
        if (x->i != 1) bump(V_NR);
        if (!x->i) bump(V_FNR);
        if (x->a) assign(x->a, vinput(p, n));
        else set_record(p, n);
        return vnum(1);
    }
    }
    die("internal error");
    return (val){ 0 };
}

static int cond(struct n *x) {
    val v = eval(x);
    int r = truth(v);
    vfree(v);
    return r;
}

static int cmp_key(const void *a, const void *b) {
    const struct str *x = *(struct str *const *)a, *y = *(struct str *const *)b;
    char *e, *f;
    double u = strtod(x->s, &e), v = strtod(y->s, &f);
    if (!*e && !*f && x->n && y->n) return u < v ? -1 : u > v;
    return strcmp(x->s, y->s);
}

static int run(struct n *x) {
    int r;
    switch (x->op) {
    case S_BLOCK:
        for (x = x->a; x; x = x->next)
            if ((r = run(x))) return r;
        return Q_OK;
    case S_EXPR: vfree(eval(x->a)); return Q_OK;
    case S_PRINT:
    case S_PRINTF: {
        FILE *f = stdout;
        struct str *o = NULL;
        struct ob t = { 0 };
        if (x->op == S_PRINTF) {
            if (!x->a) die("printf needs a format");
            o = format(x->a);
        } else {
            struct str *ofs = tostr(G[V_OFS].v), *ors = tostr(G[V_ORS].v);
            oput(&t, "", 0);
            if (!x->a) {
                need_record();
                struct str *s = tostr(F[0]);
                oput(&t, s->s, s->n);
                sfree(s);
            }
            for (struct n *a = x->a; a; a = a->next) {
                val v = eval(a);
                struct str *s = tostr2(v, 1);
                vfree(v);
                oput(&t, s->s, s->n);
                sfree(s);
                if (a->next) oput(&t, ofs->s, ofs->n);
            }
            oput(&t, ors->s, ors->n);
            sfree(ofs);
            sfree(ors);
        }
        if (x->i) {
            val v = eval(x->b);
            struct str *s = tostr(v);
            vfree(v);
            struct stream *q = stream(s->s, x->i);
            if (!q) {
                warn("%s", s->s);
                exit(2);
            }
            f = q->f;
            sfree(s);
        }
        if (o) {
            fwrite(o->s, 1, o->n, f);
            sfree(o);
        } else {
            fwrite(t.b, 1, t.n, f);
            free(t.b);
        }
        if (f == stderr) fflush(f);
        return Q_OK;
    }
    case S_IF:
        if (cond(x->a)) return run(x->b);
        return x->c ? run(x->c) : Q_OK;
    case S_WHILE:
        while (cond(x->a)) {
            r = run(x->b);
            if (r == Q_BREAK) break;
            if (r > Q_CONTINUE) return r;
        }
        return Q_OK;
    case S_DO:
        do {
            r = run(x->b);
            if (r == Q_BREAK) break;
            if (r > Q_CONTINUE) return r;
        } while (cond(x->a));
        return Q_OK;
    case S_FOR:
        if (x->a) run(x->a);
        while (!x->b || cond(x->b)) {
            r = run(x->d);
            if (r == Q_BREAK) break;
            if (r > Q_CONTINUE) return r;
            if (x->c) run(x->c);
        }
        return Q_OK;
    case S_FORIN: {
        struct arr *a = arr_of(x->b);
        int n = 0;
        struct str **k = xmalloc((a->n + 1) * sizeof(*k));
        for (int i = 0; i < a->cap; i++)
            for (struct ent *e = a->b[i]; e; e = e->next) k[n++] = sref(e->k);
        qsort(k, n, sizeof(*k), cmp_key);
        int res = Q_OK, stop = 0;
        for (int i = 0; i < n; i++) {
            if (!stop && aget(a, k[i], 0)) {
                assign(x->a, vinput(k[i]->s, k[i]->n));
                r = run(x->c);
                if (r == Q_BREAK) stop = 1;
                else if (r > Q_CONTINUE) {
                    stop = 1;
                    res = r;
                }
            }
            sfree(k[i]);
        }
        free(k);
        return res;
    }
    case S_NEXT: return Q_NEXT;
    case S_NEXTFILE: return Q_NEXTFILE;
    case S_BREAK: return Q_BREAK;
    case S_CONTINUE: return Q_CONTINUE;
    case S_EXIT:
        if (x->a) {
            val v = eval(x->a);
            exit_code = tonum(v);
            vfree(v);
        }
        return Q_EXIT;
    case S_RETURN:
        if (x->a) {
            val v = eval(x->a);
            retval = v;
        } else retval = (val){ 0 };
        return Q_RETURN;
    case S_DELETE:
        if (!x->b) aclear(arr_of(x->a));
        else {
            struct str *s = index_of(x->b);
            adel(arr_of(x->a), s);
            sfree(s);
        }
        return Q_OK;
    }
    return Q_OK;
}

int awk_main(int argc, char **argv) {
    int o;
    char *src = NULL;
    for (int i = 0; i < V_FIXED; i++) global(fixed[i]);
    static const struct {
        int v;
        const char *s;
    } D[] = { { V_FS, " " }, { V_OFS, " " }, { V_ORS, "\n" }, { V_RS, "\n" }, { V_SUBSEP, "\034" },
        { V_CONVFMT, "%.6g" }, { V_OFMT, "%.6g" }, { V_FILENAME, "" } };
    for (int i = 0; i < LEN(D); i++) G[D[i].v].v = vtext(D[i].s);
    G[V_NR].v = G[V_FNR].v = G[V_NF].v = vnum(0);
    char *pre[64];
    int np = 0;
    while ((o = getopt(argc, argv, "+F:v:f:")) != -1) switch (o) {
        case 'F': {
            char *p = optarg;
            if (!strcmp(p, "\\t")) p = "\t";
            G[V_FS].v = vtext(p);
            break;
        }
        case 'v':
            if (np < 64) pre[np++] = optarg;
            break;
        case 'f': {
            FILE *f = open_in(optarg);
            if (!f) return 2;
            char *t = NULL;
            size_t c = 0;
            if (getdelim(&t, &c, 0, f) < 0) t = "";
            if (src) {
                src = xrealloc(src, strlen(src) + strlen(t) + 2);
                strcat(src, "\n");
                strcat(src, t);
            } else src = xstrdup(t);
            if (f != stdin) fclose(f);
            break;
        }
        default: return usage();
        }
    if (!src) {
        if (optind == argc) return usage();
        src = argv[optind++];
    }
    program(src);
    field_room(0);
    F[0] = vtext("");
    for (int i = 0; i < np; i++) {
        char *eq = strchr(pre[i], '=');
        if (!eq) return usage();
        *eq = 0;
        char *b = xmalloc(strlen(eq + 1) + 1), *q = b;
        for (char *p = eq + 1; *p; p++) {
            if (*p == '\\' && p[1]) {
                p++;
                const char *f = "abfnrtv\\\"/", *t = "\a\b\f\n\r\t\v\\\"/", *z = strchr(f, *p);
                if (z) *q++ = t[z - f];
                else {
                    *q++ = '\\';
                    *q++ = *p;
                }
            } else *q++ = *p;
        }
        *q = 0;
        struct n t = { .op = X_VAR, .i = global(pre[i]) };
        assign(&t, vinput(b, q - b));
    }
    G[V_ARGC].v = vnum(argc - optind + 1);
    G[V_ARGV].a = anew();
    G[V_ENVIRON].a = anew();
    struct spa av = { G[V_ARGV].a };
    put_elem(&av, 0, "awk", 3);
    for (int i = optind; i < argc; i++) put_elem(&av, i - optind + 1, argv[i], strlen(argv[i]));
    extern char **environ;
    for (char **e = environ; *e; e++) {
        char *q = strchr(*e, '=');
        if (!q) continue;
        struct str *k = snew(*e, q - *e);
        *aget(G[V_ENVIRON].a, k, 1) = vinput(q + 1, strlen(q + 1));
        sfree(k);
    }
    int r = Q_OK, main_ = 0, end = 0;
    for (int i = 0; i < nrules; i++) {
        if (rules[i].kind == 1 && r != Q_EXIT) r = run(rules[i].body);
        if (!rules[i].kind) main_ = 1;
        if (rules[i].kind == 2) end = 1;
    }
    const char *s;
    int n;
    if (r != Q_EXIT && (main_ || end))
        while (next_main(&s, &n)) {
            set_record(s, n);
            bump(V_NR);
            bump(V_FNR);
            for (int i = 0; i < nrules; i++) {
                struct rule *u = &rules[i];
                if (u->kind) continue;
                int go = 1;
                if (u->q) {
                    if (!u->on) {
                        go = cond(u->p);
                        if (go) u->on = !cond(u->q);
                    } else if (cond(u->q)) u->on = 0;
                } else if (u->p) go = cond(u->p);
                if (!go) continue;
                if (u->body) r = run(u->body);
                else {
                    need_record();
                    struct str *t = tostr(F[0]), *ors = tostr(G[V_ORS].v);
                    fwrite(t->s, 1, t->n, stdout);
                    fwrite(ors->s, 1, ors->n, stdout);
                    sfree(t);
                    sfree(ors);
                    r = Q_OK;
                }
                if (r == Q_NEXT || r == Q_NEXTFILE || r == Q_EXIT) break;
            }
            if (r == Q_NEXTFILE && in0.f) {
                if (in0.f != stdin) fclose(in0.f);
                free(in0.b);
                memset(&in0, 0, sizeof(in0));
            }
            if (r == Q_EXIT) break;
        }
    r = Q_OK;
    for (int i = 0; i < nrules && r != Q_EXIT; i++)
        if (rules[i].kind == 2) r = run(rules[i].body);
    fflush(stdout);
    for (int i = 0; i < nst; i++)
        if (st[i].f) sclose(st[i].name);
    return exit_code ? exit_code : failed;
}
