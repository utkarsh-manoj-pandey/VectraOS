// SPDX-License-Identifier: GPL-3.0-or-later
// vsh: the VectraOS shell. A POSIX shell with functions, job control, arithmetic, here-documents and a line editor with
// history suggestions, completion and colours. Also installed as sh.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <limits.h>
#include <pwd.h>
#include <regex.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

// ---- memory: everything a command needs lives in an arena that is released when the command is done
struct chunk {
    struct chunk *prev;
    size_t used, size;
    char data[];
};

static struct chunk *arena;

static void *al(size_t n) {
    n = (n + 15) & ~15UL;
    if (!arena || arena->used + n > arena->size) {
        size_t s = n > 65000 ? n : 65000;
        struct chunk *c = malloc(sizeof(*c) + s);
        if (!c) {
            fputs("vsh: out of memory\n", stderr);
            _exit(2);
        }
        c->prev = arena;
        c->used = 0;
        c->size = s;
        arena = c;
    }
    void *p = arena->data + arena->used;
    arena->used += n;
    memset(p, 0, n);
    return p;
}

struct mark {
    struct chunk *c;
    size_t used;
};

static struct mark mark(void) {
    if (!arena) al(1);
    return (struct mark){ arena, arena->used };
}

static void release(struct mark m) {
#ifdef VSH_DEBUG
    for (struct chunk *c = arena; c; c = c->prev) {
        size_t from = c == m.c ? m.used : 0;
        memset(c->data + from, 0xDD, c->used - from);
        if (c == m.c) break;
    }
#endif
    while (arena != m.c) {
        struct chunk *c = arena;
        arena = c->prev;
        free(c);
    }
    arena->used = m.used;
}

static char *astr(const char *s, size_t n) {
    char *p = al(n + 1);
    memcpy(p, s, n);
    return p;
}

// ---- state --------------------------------------------------------------------------------------
struct var {
    struct var *next;
    char *name, *val;
    int exported, readonly, unset;
};

struct saved {
    struct saved *next;
    char *name, *val;
    int had, exported, level;
};

struct func {
    struct func *next;
    char *name;
    struct node *body;
    struct chunk *mem;
    int running, dead;
};

struct alias {
    struct alias *next;
    char *name, *val;
};

static struct var *vars[256];
static struct func *funcs;
static struct alias *aliases;
static struct saved *locals;
static int flevel;
static char **argv0;
static int nparam;
static char **param;
static char *shname = "vsh";
static int status, interactive, opt_e, opt_u, opt_x, opt_f, opt_n, opt_v, subshell, no_errexit, loop_depth;
static pid_t shpid, lastbg;
static char *traps[65];
static volatile sig_atomic_t pending[65], got_sig;
// unwinds loops and functions
enum { J_NONE, J_BREAK, J_CONTINUE, J_RETURN };
static int jump, jump_n;
static sigjmp_buf top;
static int top_ok;

static unsigned hash(const char *s) {
    unsigned h = 5381;
    while (*s) h = h * 33 ^ (uint8_t)*s++;
    return h & 255;
}

static struct var *vfind(const char *n) {
    for (struct var *v = vars[hash(n)]; v; v = v->next)
        if (!strcmp(v->name, n)) return v;
    return NULL;
}

static int isname(const char *s, size_t n) {
    if (!n || isdigit((uint8_t)*s)) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((uint8_t)s[i]) && s[i] != '_') return 0;
    return 1;
}

static void err(const char *f, ...) {
    va_list a;
    va_start(a, f);
    fprintf(stderr, "%s: ", shname);
    vfprintf(stderr, f, a);
    fputc('\n', stderr);
    va_end(a);
}

static void fatal(void) {
    if (interactive && top_ok && getpid() == shpid) siglongjmp(top, 1);
    exit(status ? status : 2);
}

static int vset(const char *n, const char *val, int export) {
    struct var *v = vfind(n);
    if (v && v->readonly) {
        err("%s: read-only variable", n);
        status = 1;
        return -1;
    }
    if (!v) {
        v = calloc(1, sizeof(*v));
        v->name = strdup(n);
        v->next = vars[hash(n)];
        vars[hash(n)] = v;
        v->unset = 1;
    }
    if (val) {
        char *o = v->val;
        v->val = strdup(val);
        free(o);
        v->unset = 0;
    }
    if (export) v->exported = 1;
    if (v->exported && !v->unset) setenv(n, v->val, 1);
    return 0;
}

static void vunset(const char *n) {
    struct var *v = vfind(n);
    if (!v) return;
    if (v->readonly) {
        err("%s: read-only variable", n);
        status = 1;
        return;
    }
    free(v->val);
    v->val = NULL;
    v->unset = 1;
    v->exported = 0;
    unsetenv(n);
}

static const char *vget(const char *n) {
    struct var *v = vfind(n);
    return v && !v->unset ? v->val : NULL;
}

// ---- strings under construction; every character remembers how it was quoted --------------------
enum { Q_LIT = 0, Q_QUOTED = 1, Q_EXP = 2, Q_BREAK = 3 };  // typed, quoted, from an expansion, field boundary

struct sb {
    char *s, *q;
    size_t n, cap;
};

static void put(struct sb *b, char c, int q) {
    if (b->n + 1 >= b->cap) {
        size_t c2 = b->cap ? b->cap * 2 : 64;
        char *s = al(c2), *t = al(c2);
        if (b->n) {
            memcpy(s, b->s, b->n);
            memcpy(t, b->q, b->n);
        }
        b->s = s;
        b->q = t;
        b->cap = c2;
    }
    b->s[b->n] = c;
    b->q[b->n++] = q;
    b->s[b->n] = 0;
}

static void puts_(struct sb *b, const char *s, int q) {
    while (*s) put(b, *s++, q);
}

// ---- parser -------------------------------------------------------------------------------------
enum {
    N_SIMPLE,
    N_COND,
    N_PIPE,
    N_AND,
    N_OR,
    N_SEQ,
    N_BG,
    N_NOT,
    N_SUB,
    N_GROUP,
    N_IF,
    N_WHILE,
    N_UNTIL,
    N_FOR,
    N_CASE,
    N_FUNC
};

struct word {
    struct word *next;
    char *s;
};

// op: < > + (>>) & (dup) h (here-document) r (<>) s (<<<) b (&>)
struct redir {
    struct redir *next;
    int fd, op;
    char *target;
    int quoted;
};

struct arm {
    struct arm *next;
    struct word *pats;
    struct node *body;
};

struct node {
    int type;
    struct node *a, *b, *c;
    struct word *words, *assigns;
    struct redir *redirs;
    char *name;
    struct arm *arms;
    int has_in;
};

enum { T_EOF, T_NL, T_WORD, T_OP };
static const char *src;
static size_t pos;
static int tok, tokfd, incomplete, syntax;
static char *text;
static char op[4];
static struct redir *heredocs;
static int alias_depth;
static int at_cmd;

struct pstate {
    const char *src;
    size_t pos;
    int tok, tokfd, incomplete, syntax, alias_depth, at_cmd;
    char *text;
    char op[4];
    struct redir *heredocs;
};

static struct pstate psave(void) {
    struct pstate p = { src, pos, tok, tokfd, incomplete, syntax, alias_depth, at_cmd, text, "", heredocs };
    memcpy(p.op, op, 4);
    return p;
}

static void prestore(const struct pstate *p) {
    src = p->src;
    pos = p->pos;
    tok = p->tok;
    tokfd = p->tokfd;
    incomplete = p->incomplete;
    syntax = p->syntax;
    alias_depth = p->alias_depth;
    at_cmd = p->at_cmd;
    text = p->text;
    memcpy(op, p->op, 4);
    heredocs = p->heredocs;
}

static void bad(const char *what) {
    if (syntax || incomplete) return;
    syntax = 1;
    err("syntax error near '%s'", what);
    status = 2;
}

static size_t skip_quoted(const char *s, size_t i);
static size_t skip_subst(const char *s, size_t i);

// s[i] is just after the opening one; returns the index after the closing one
static size_t skip_paren(const char *s, size_t i, char open, char close) {
    int d = 1;
    while (s[i]) {
        if (s[i] == '\\' && s[i + 1]) {
            i += 2;
            continue;
        }
        if (s[i] == '\'' || s[i] == '"' || s[i] == '`') {
            i = skip_quoted(s, i);
            continue;
        }
        if (s[i] == '$' && (s[i + 1] == '(' || s[i + 1] == '{')) {
            i = (s[i + 1] == '(' ? skip_subst(s, i + 2) : skip_paren(s, i + 2, '{', '}'));
            continue;
        }
        if (s[i] == '#' && open == '(' && i && isspace((uint8_t)s[i - 1])) {
            while (s[i] && s[i] != '\n') i++;
            continue;
        }
        if (s[i] == open) d++;
        else if (s[i] == close && --d == 0) return i + 1;
        i++;
    }
    incomplete = 1;
    return i;
}

static size_t skip_quoted(const char *s, size_t i) {
    char q = s[i++];
    while (s[i] && s[i] != q) {
        if (q != '\'' && s[i] == '\\' && s[i + 1]) {
            i += 2;
            continue;
        }
        if (q == '"' && s[i] == '$' && (s[i + 1] == '(' || s[i + 1] == '{')) {
            i = (s[i + 1] == '(' ? skip_subst(s, i + 2) : skip_paren(s, i + 2, '{', '}'));
            continue;
        }
        if (q == '"' && s[i] == '`') {
            i = skip_quoted(s, i);
            continue;
        }
        i++;
    }
    if (!s[i]) {
        incomplete = 1;
        return i;
    }
    return i + 1;
}

static struct node *list(const char *const *stop);
static void next(void);
static int is(const char *s);

// s[i] is just after "$("; only the real parser knows where a command ends (think of case patterns)
static size_t skip_subst(const char *s, size_t i) {
    if (s[i] == '(') {
        int inc = incomplete;
        incomplete = 0;
        size_t e = skip_paren(s, i + 1, '(', ')');
        int fits = !incomplete && s[e] == ')';
        incomplete = inc;
        if (fits) return e + 1;
    }
    struct pstate p = psave();
    src = s;
    pos = i;
    incomplete = syntax = 0;
    heredocs = NULL;
    alias_depth = 99;
    next();
    list((const char *[]){ ")", NULL });
    size_t e = pos;
    int inc = incomplete, syn = syntax;
    if (!inc && !syn && !is(")")) inc = 1;
    prestore(&p);
    incomplete |= inc;
    syntax |= syn;
    return inc || syn ? strlen(s) : e;
}

static char *unquote(const char *s, int *quoted) {
    char *o = al(strlen(s) + 1), *p = o;
    char q = 0;
    for (; *s; s++) {
        if (q ? *s == q : *s == '\'' || *s == '"') {
            q = q ? 0 : *s;
            *quoted = 1;
        } else if (*s == '\\' && q != '\'' && s[1]) {
            *p++ = *++s;
            *quoted = 1;
        } else *p++ = *s;
    }
    return o;
}

static void read_heredocs(void) {  // called right after a newline
    for (struct redir *r = heredocs, *nx; r; r = nx) {
        nx = (struct redir *)r->next;
        int strip = r->fd & 256;
        r->fd &= 255;
        char *delim = unquote(r->target, &r->quoted);
        size_t dl = strlen(delim);
        struct sb b = { 0 };
        put(&b, 0, 0);
        b.n = 0;
        int done = 0;
        while (src[pos]) {
            size_t e = pos;
            while (src[e] && src[e] != '\n') e++;
            size_t st = pos;
            if (strip)
                while (src[st] == '\t') st++;
            int hit = e - st == dl && !strncmp(src + st, delim, dl);
            size_t from = st;
            int nl = src[e] == '\n';
            pos = e + nl;
            if (hit) {
                done = 1;
                break;
            }
            for (size_t i = from; i < e; i++) put(&b, src[i], 0);
            put(&b, '\n', 0);
        }
        if (!done) incomplete = 1;
        r->target = b.s ? b.s : "";
        r->next = NULL;
    }
    heredocs = NULL;
}

static struct alias *afind(const char *n) {
    for (struct alias *a = aliases; a; a = a->next)
        if (!strcmp(a->name, n)) return a;
    return NULL;
}

static void next(void) {
again:
    while (src[pos] == ' ' || src[pos] == '\t' || (src[pos] == '\\' && src[pos + 1] == '\n'))
        pos += src[pos] == '\\' ? 2 : 1;
    if (src[pos] == '#')
        while (src[pos] && src[pos] != '\n') pos++;
    char c = src[pos];
    tokfd = -1;
    text = NULL;
    if (!c) {
        tok = T_EOF;
        return;
    }
    if (c == '\n') {
        pos++;
        tok = T_NL;
        if (heredocs) read_heredocs();
        return;
    }
    size_t d = pos;
    while (isdigit((uint8_t)src[d])) d++;
    if (d > pos && d - pos < 4 && (src[d] == '<' || src[d] == '>')) {
        tokfd = atoi(src + pos);
        pos = d;
        c = src[pos];
    }
    static const char *const ops[] = { "<<<", "<<-", "&>>", "&&", "||", ";;", "<<", ">>", ">&", "<&", "<>", ">|", "&>",
        "&", "|", ";", "<", ">", "(", ")" };
    for (size_t i = 0; i < sizeof(ops) / sizeof(*ops); i++) {
        size_t l = strlen(ops[i]);
        if (!strncmp(src + pos, ops[i], l)) {
            pos += l;
            strcpy(op, ops[i]);
            tok = T_OP;
            text = op;
            return;
        }
    }
    size_t s = pos;
    while (src[pos] && !strchr(" \t\n;&|<>()", src[pos])) {
        c = src[pos];
        if (c == '\\') {
            if (!src[pos + 1]) {
                incomplete = 1;
                pos++;
            } else pos += 2;
        } else if (c == '\'' || c == '"' || c == '`') pos = skip_quoted(src, pos);
        else if (c == '$' && src[pos + 1] == '\'') {
            pos += 2;
            while (src[pos] && src[pos] != '\'') pos += src[pos] == '\\' && src[pos + 1] ? 2 : 1;
            if (src[pos]) pos++;
            else incomplete = 1;
        } else if (c == '$' && (src[pos + 1] == '(' || src[pos + 1] == '{'))
            pos = src[pos + 1] == '(' ? skip_subst(src, pos + 2) : skip_paren(src, pos + 2, '{', '}');
        else pos++;
    }
    text = astr(src + s, pos - s);
    tok = T_WORD;
    struct alias *a;
    if (at_cmd && alias_depth < 8 && !strpbrk(text, "\\'\"$`") && (a = afind(text)) &&
        !(strncmp(a->val, text, strlen(text)) == 0 && alias_depth)) {
        // substitute and scan again
        size_t l = strlen(a->val), rest = strlen(src + pos);
        char *n = al(l + rest + 2);
        memcpy(n, a->val, l);
        memcpy(n + l, src + pos, rest);
        src = n;
        pos = 0;
        alias_depth++;
        goto again;
    }
}

static int is(const char *s) { return (tok == T_WORD || tok == T_OP) && !strcmp(text, s); }
static int isop(const char *s) { return tok == T_OP && !strcmp(op, s); }

static void skip_nl(void) {
    while (tok == T_NL) next();
}

static void want(const char *s) {
    if (!is(s)) {
        if (tok == T_EOF) incomplete = 1;
        else bad(tok == T_NL ? "newline" : text);
        return;
    }
    at_cmd = 1;
    next();
    at_cmd = 0;
}

static struct node *new (int type, struct node *a, struct node *b) {
    struct node *n = al(sizeof(*n));
    n->type = type;
    n->a = a;
    n->b = b;
    return n;
}

static struct node *list(const char *const *stop);
static struct node *andor(void);

static int stop_at(const char *const *stop) {
    if (tok == T_EOF) return 1;
    for (; stop && *stop; stop++)
        if (is(*stop)) return 1;
    return 0;
}

static struct redir *redirect(void) {
    if (tok != T_OP || !strchr("<>&", *op) || !strcmp(op, "&") || !strcmp(op, "&&")) return NULL;
    struct redir *r = al(sizeof(*r));
    char o[4];
    strcpy(o, op);
    r->fd = tokfd >= 0 ? tokfd : *o == '<' ? 0 : 1;
    r->op = !strcmp(o, "<")                    ? '<'
        : !strcmp(o, ">") || !strcmp(o, ">|")  ? '>'
        : !strcmp(o, ">>")                     ? '+'
        : !strcmp(o, ">&") || !strcmp(o, "<&") ? '&'
        : !strcmp(o, "<>")                     ? 'r'
        : !strcmp(o, "<<<")                    ? 's'
        : *o == '&'                            ? (o[2] ? 'B' : 'b')
                                               : 'h';
    int c = at_cmd;
    at_cmd = 0;
    next();
    at_cmd = c;
    if (tok != T_WORD) {
        if (tok == T_EOF) incomplete = 1;
        else bad(tok == T_NL ? "newline" : text);
        return r;
    }
    r->target = text;
    if (r->op == 'h') {
        if (o[2]) r->fd |= 256;
        struct redir **p = &heredocs;
        while (*p) p = &(*p)->next;
        *p = r;
    }
    return r;
}

static void add_word(struct word ***tail, char *s) {
    struct word *w = al(sizeof(*w));
    w->s = s;
    **tail = w;
    *tail = &w->next;
}

static struct node *compound(void);

static struct node *command(void) {
    static const char *const reserved[] = { "then", "else", "elif", "fi", "do", "done", "esac", "}", "in", NULL };
    if (tok == T_WORD) {
        for (int i = 0; reserved[i]; i++)
            if (!strcmp(text, reserved[i])) {
                bad(text);
                return NULL;
            }
    }
    struct node *n = compound();
    struct redir *r, *h = NULL, **rt = &h;
    if (n) {  // redirections may follow a compound command
        while (!syntax && !incomplete && (r = redirect())) {
            struct redir *c = al(sizeof(*c));
            *c = *r;
            if (r->op == 'h') { c = r; }
            *rt = c;
            if (c->op != 'h') rt = &c->next;
            else {
                struct redir *w = al(sizeof(*w));
                w->op = 'H';
                w->target = (char *)r;
                w->fd = r->fd & 255;
                *rt = w;
                rt = &w->next;
            }
            next();
        }
        if (h) {
            if (n->redirs) {
                struct node *g = new (N_GROUP, n, NULL);
                n = g;
            }
            n->redirs = h;
        }
        return n;
    }
    n = new (N_SIMPLE, NULL, NULL);
    struct word **wt = &n->words, **at = &n->assigns;
    rt = &n->redirs;
    int any = 0;
    while (!syntax && !incomplete) {
        if ((r = redirect())) {
            // here-documents are filled in at the next newline
            struct redir *c = al(sizeof(*c));
            if (r->op == 'h') {
                c->op = 'H';
                c->target = (char *)r;
                c->fd = r->fd & 255;
            } else *c = *r;
            *rt = c;
            rt = &c->next;
            any = 1;
            next();
            continue;
        }
        if (tok != T_WORD) break;
        char *eq = strchr(text, '=');
        if (!n->words && eq && eq > text &&
            (isname(text, eq - text) || (eq[-1] == '+' && isname(text, eq - text - 1)))) {
            add_word(&at, text);
            any = 1;
            at_cmd = 1;
            next();
            at_cmd = 0;
            continue;
        }
        char *w = text;
        add_word(&wt, w);
        any = 1;
        at_cmd = 0;
        next();
        if (n->words->next == NULL && isop("(")) {  // name() { ... }
            next();
            want(")");
            skip_nl();
            struct node *f = new (N_FUNC, NULL, NULL);
            f->name = w;
            f->a = command();
            if (!f->a && !syntax && tok == T_EOF) incomplete = 1;
            return f;
        }
    }
    if (!any) {
        if (tok == T_EOF) incomplete = 1;
        else bad(tok == T_NL ? "newline" : text);
    }
    return n;
}

static struct node *body(const char *const *stop) {
    struct node *n = list(stop);
    if (!n && !syntax && !incomplete) bad(tok == T_WORD || tok == T_OP ? text : "end");
    return n;
}

static void kw(void) {
    at_cmd = 1;
    next();
    at_cmd = 0;
}

static struct node *if_tail(void) {
    struct node *n = new (N_IF, NULL, NULL);
    kw();
    n->a = body((const char *[]){ "then", NULL });
    want("then");
    n->b = body((const char *[]){ "else", "elif", "fi", NULL });
    if (is("elif")) {
        n->c = if_tail();
        return n;
    }
    if (is("else")) {
        kw();
        n->c = body((const char *[]){ "fi", NULL });
    }
    want("fi");
    return n;
}

static struct node *compound(void) {
    struct node *n;
    if (isop("(")) {
        kw();
        n = new (N_SUB, body((const char *[]){ ")", NULL }), NULL);
        want(")");
        return n;
    }
    if (tok != T_WORD) return NULL;
    if (!strcmp(text, "{")) {
        kw();
        n = new (N_GROUP, body((const char *[]){ "}", NULL }), NULL);
        want("}");
        return n;
    }
    if (!strcmp(text, "[[")) {
        n = new (N_COND, NULL, NULL);
        struct word **t = &n->words;
        next();
        while (!syntax && !incomplete && !is("]]")) {
            if (tok == T_EOF) {
                incomplete = 1;
                break;
            }
            if (tok == T_NL) {
                next();
                continue;
            }
            char *w = text;
            if (tok == T_OP) {
                w = al(6);
                w[0] = 1;
                strcpy(w + 1, op);
            }
            add_word(&t, w);
            next();
        }
        next();
        return n;
    }
    if (!strcmp(text, "if")) return if_tail();
    if (!strcmp(text, "while") || !strcmp(text, "until")) {
        n = new (*text == 'w' ? N_WHILE : N_UNTIL, NULL, NULL);
        kw();
        n->a = body((const char *[]){ "do", NULL });
        want("do");
        n->b = body((const char *[]){ "done", NULL });
        want("done");
        return n;
    }
    if (!strcmp(text, "for")) {
        n = new (N_FOR, NULL, NULL);
        next();
        if (tok != T_WORD) {
            if (tok == T_EOF) incomplete = 1;
            else bad("for");
            return n;
        }
        n->name = text;
        next();
        skip_nl();
        struct word **t = &n->words;
        if (is("in")) {
            n->has_in = 1;
            next();
            while (tok == T_WORD) {
                add_word(&t, text);
                next();
            }
        }
        if (isop(";") || tok == T_NL) {
            at_cmd = 1;
            next();
            at_cmd = 0;
        }
        skip_nl();
        want("do");
        n->b = body((const char *[]){ "done", NULL });
        want("done");
        return n;
    }
    if (!strcmp(text, "case")) {
        n = new (N_CASE, NULL, NULL);
        next();
        if (tok != T_WORD) {
            if (tok == T_EOF) incomplete = 1;
            else bad("case");
            return n;
        }
        n->name = text;
        next();
        skip_nl();
        want("in");
        skip_nl();
        struct arm **t = &n->arms;
        while (!syntax && !incomplete && !is("esac")) {
            struct arm *a = al(sizeof(*a));
            struct word **p = &a->pats;
            if (isop("(")) next();
            for (;;) {
                if (tok != T_WORD) {
                    if (tok == T_EOF) incomplete = 1;
                    else bad(text ? text : "newline");
                    return n;
                }
                add_word(&p, text);
                next();
                if (!isop("|")) break;
                next();
            }
            want(")");
            skip_nl();
            if (!isop(";;") && !is("esac")) a->body = list((const char *[]){ ";;", "esac", NULL });
            if (isop(";;")) {
                next();
                skip_nl();
            } else if (!is("esac")) {
                if (tok == T_EOF) incomplete = 1;
                else bad(text ? text : "newline");
            }
            *t = a;
            t = &a->next;
        }
        want("esac");
        return n;
    }
    if (!strcmp(text, "function")) {
        next();
        n = new (N_FUNC, NULL, NULL);
        n->name = text;
        next();
        if (isop("(")) {
            next();
            want(")");
        }
        skip_nl();
        n->a = command();
        return n;
    }
    return NULL;
}

static struct node *pipeline(void) {
    int neg = 0;
    while (is("!")) {
        neg ^= 1;
        kw();
    }
    struct node *n = command();
    while (!syntax && !incomplete && isop("|")) {
        kw();
        skip_nl();
        n = new (N_PIPE, n, command());
    }
    return neg ? new (N_NOT, n, NULL) : n;
}

static struct node *andor(void) {
    struct node *n = pipeline();
    while (!syntax && !incomplete && (isop("&&") || isop("||"))) {
        int t = *op == '&' ? N_AND : N_OR;
        kw();
        skip_nl();
        if (tok == T_EOF) {
            incomplete = 1;
            break;
        }
        n = new (t, n, pipeline());
    }
    return n;
}

static struct node *list(const char *const *stop) {
    struct node *n = NULL;
    at_cmd = 1;
    skip_nl();
    at_cmd = 0;
    while (!syntax && !incomplete && !stop_at(stop)) {
        struct node *c = andor();
        if (isop("&")) {
            c = new (N_BG, c, NULL);
            kw();
        } else if (isop(";")) kw();
        else if (tok != T_NL && !stop_at(stop)) {
            if (!syntax && !incomplete) bad(text);
            break;
        }
        at_cmd = 1;
        skip_nl();
        at_cmd = 0;
        n = n ? new (N_SEQ, n, c) : c;
    }
    if (stop && tok == T_EOF && !syntax) incomplete = 1;
    return n;
}

// ---- expansion ----------------------------------------------------------------------------------
static int run_node(struct node *n);
static int run_cond(struct node *n);
static int run_string(const char *s, int whole);
static long arith(const char **p, int prec);
static char *expand_str(const char *s, int flags);  // no splitting, no globbing
static const char *ap;
static int arith_err;

static void aws(void) {
    while (isspace((uint8_t)*ap)) ap++;
}

static long num_of(const char *v) {
    if (!v || !*v) return 0;
    char *e;
    long r = strtol(v, &e, 0);
    while (isspace((uint8_t)*e)) e++;
    if (*e) {
        const char *s = ap;
        ap = v;
        r = arith(&ap, 0);
        ap = s;
    }
    return r;
}

static long aprim(void) {
    aws();
    if (*ap == '(') {
        ap++;
        long v = arith(&ap, 0);
        aws();
        if (*ap == ')') ap++;
        else arith_err = 1;
        return v;
    }
    if (*ap == '!' && ap[1] != '=') {
        ap++;
        return !aprim();
    }
    if (*ap == '~') {
        ap++;
        return ~aprim();
    }
    if ((*ap == '+' && ap[1] == '+') || (*ap == '-' && ap[1] == '-')) {
        int d = *ap == '+' ? 1 : -1;
        ap += 2;
        aws();
        size_t n = 0;
        while (isalnum((uint8_t)ap[n]) || ap[n] == '_') n++;
        char *nm = astr(ap, n);
        ap += n;
        long v = num_of(vget(nm)) + d;
        char b[24];
        sprintf(b, "%ld", v);
        vset(nm, b, 0);
        return v;
    }
    if (*ap == '-') {
        ap++;
        return -aprim();
    }
    if (*ap == '+') {
        ap++;
        return aprim();
    }
    if (isdigit((uint8_t)*ap)) {
        char *e;
        long v = strtol(ap, &e, 0);
        if (*e == '#') {
            ap = e + 1;
            v = strtol(ap, &e, v);
        }
        ap = e;
        return v;
    }
    if (isalpha((uint8_t)*ap) || *ap == '_') {
        size_t n = 0;
        while (isalnum((uint8_t)ap[n]) || ap[n] == '_') n++;
        char *nm = astr(ap, n), b[24];
        ap += n;
        aws();
        long v = num_of(vget(nm));
        static const char *const aops[] = { "<<=", ">>=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=" };
        if (*ap == '=' && ap[1] != '=') {
            ap++;
            v = arith(&ap, 1);
        } else if (ap[0] == '+' && ap[1] == '+') {
            ap += 2;
            sprintf(b, "%ld", v + 1);
            vset(nm, b, 0);
            return v;
        } else if (ap[0] == '-' && ap[1] == '-') {
            ap += 2;
            sprintf(b, "%ld", v - 1);
            vset(nm, b, 0);
            return v;
        } else {
            int k = 0;
            for (; k < 10; k++)
                if (!strncmp(ap, aops[k], strlen(aops[k]))) break;
            if (k == 10) return v;
            ap += strlen(aops[k]);
            long r = arith(&ap, 1);
            if ((k == 5 || k == 6) && !r) {
                arith_err = 1;
                return 0;
            }
            v = k == 0   ? v << r
                : k == 1 ? v >> r
                : k == 2 ? v + r
                : k == 3 ? v - r
                : k == 4 ? v * r
                : k == 5 ? v / r
                : k == 6 ? v % r
                : k == 7 ? (v & r)
                : k == 8 ? (v | r)
                         : (v ^ r);
        }
        sprintf(b, "%ld", v);
        vset(nm, b, 0);
        return v;
    }
    arith_err = 1;
    return 0;
}

static long arith(const char **pp, int prec) {
    ap = *pp;
    long a = aprim();
    static const struct {
        const char *s;
        int p;
    } bin[] = { { "||", 3 }, { "&&", 4 }, { "==", 8 }, { "!=", 8 }, { "<=", 9 }, { ">=", 9 }, { "<<", 10 },
        { ">>", 10 }, { "**", 13 }, { "|", 5 }, { "^", 6 }, { "&", 7 }, { "<", 9 }, { ">", 9 }, { "+", 11 },
        { "-", 11 }, { "*", 12 }, { "/", 12 }, { "%", 12 }, { "?", 2 }, { ",", 1 } };
    for (;;) {
        aws();
        int k = 0, N = sizeof(bin) / sizeof(*bin);
        for (; k < N; k++)
            if (!strncmp(ap, bin[k].s, strlen(bin[k].s))) break;
        if (k == N || bin[k].p <= prec || arith_err) break;
        const char *o = bin[k].s;
        ap += strlen(o);
        if (*o == '?') {
            long b = arith(&ap, 1);
            aws();
            if (*ap == ':') ap++;
            else arith_err = 1;
            long c = arith(&ap, 1);
            a = a ? b : c;
            continue;
        }
        long b = arith(&ap, bin[k].p - (o[0] == '*' && o[1] == '*'));
        if ((*o == '/' || *o == '%') && !b) {
            arith_err = 2;
            return 0;
        }
        switch (*o) {
        case '|': a = o[1] ? a || b : (a | b); break;
        case '&': a = o[1] ? a && b : (a & b); break;
        case '=': a = a == b; break;
        case '!': a = a != b; break;
        case '^': a ^= b; break;
        case ',': a = b; break;
        case '<': a = o[1] == '=' ? a <= b : o[1] == '<' ? a << b : a < b; break;
        case '>': a = o[1] == '=' ? a >= b : o[1] == '>' ? a >> b : a > b; break;
        case '+': a += b; break;
        case '-': a -= b; break;
        case '*':
            if (o[1]) {
                long r = 1;
                while (b-- > 0) r *= a;
                a = r;
            } else a *= b;
            break;
        case '/': a /= b; break;
        case '%': a %= b; break;
        }
    }
    *pp = ap;
    return a;
}

static long arith_eval(const char *s) {
    char *e = expand_str(s, 0);
    const char *p = e, *save = ap;
    arith_err = 0;
    while (isspace((uint8_t)*p)) p++;
    long v = *p ? arith(&p, 0) : 0;
    while (isspace((uint8_t)*p)) p++;
    ap = save;
    if (arith_err || *p) {
        err(arith_err == 2 ? "division by zero" : "arithmetic: cannot understand '%s'", e);
        status = 1;
        fatal();
    }
    return v;
}

static unsigned nsubst;  // how many substitutions have run

static char *capture(const char *cmd) {  // $(command)
    int p[2];
    if (pipe(p)) return "";
    fflush(NULL);
    pid_t c = fork();
    if (!c) {
        signal(SIGINT, SIG_DFL);
        interactive = 0;
        subshell = 1;
        top_ok = 0;
        dup2(p[1], 1);
        close(p[0]);
        if (p[1] != 1) close(p[1]);
        exit(run_string(cmd, 1));
    }
    close(p[1]);
    size_t n = 0, cap = 4096;
    char *b = al(cap);
    ssize_t r;
    while ((r = read(p[0], b + n, cap - n - 1)) > 0 || (r < 0 && errno == EINTR)) {
        if (r < 0) continue;
        n += r;
        if (cap - n < 2) {
            char *g = al(cap * 2);
            memcpy(g, b, n);
            b = g;
            cap *= 2;
        }
    }
    close(p[0]);
    int st;
    while (waitpid(c, &st, 0) < 0 && errno == EINTR);
    status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    nsubst++;
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (b[i]) b[k++] = b[i];
    while (k && b[k - 1] == '\n') k--;
    b[k] = 0;
    return b;
}

static const char *special(char c) {
    char *b = al(24);
    switch (c) {
    case '?': sprintf(b, "%d", status); return b;
    case '$': sprintf(b, "%d", shpid); return b;
    case '#': sprintf(b, "%d", nparam); return b;
    case '!':
        if (!lastbg) return NULL;
        sprintf(b, "%d", lastbg);
        return b;
    case '-':
        sprintf(b, "%s%s%s%s%s", interactive ? "i" : "", opt_e ? "e" : "", opt_u ? "u" : "", opt_x ? "x" : "",
            opt_f ? "f" : "");
        return b;
    }
    return NULL;
}

static const char *getp(const char *n) {  // variable, positional or special parameter
    if (isdigit((uint8_t)*n)) {
        int i = atoi(n);
        return i == 0 ? argv0[0] : i <= nparam ? param[i - 1] : NULL;
    }
    if (!isalpha((uint8_t)*n) && *n != '_') return special(*n);
    if (!strcmp(n, "RANDOM")) {
        char *b = al(8);
        sprintf(b, "%d", rand() & 32767);
        return b;
    }
    if (!strcmp(n, "SECONDS")) {
        char *b = al(24);
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        static long t0;
        if (!t0) t0 = t.tv_sec;
        sprintf(b, "%ld", (long)t.tv_sec - t0);
        return b;
    }
    return vget(n);
}

static char *pattern(const char *s) {  // expands a pattern, protecting quoted characters from fnmatch
    struct sb b = { 0 };
    put(&b, 0, 0);
    b.n = 0;
    extern void expand_into(struct sb *, const char *, int);
    expand_into(&b, s, 0);
    char *o = al(b.n * 2 + 1), *p = o;
    for (size_t i = 0; i < b.n; i++) {
        if (!b.s[i]) continue;
        if (b.q[i] == Q_QUOTED && strchr("*?[]\\", b.s[i])) *p++ = '\\';
        *p++ = b.s[i];
    }
    return o;
}

static char *trim(const char *v, const char *pat, int back, int longest) {
    size_t n = strlen(v);
    char *t = astr(v, n);
    for (size_t k = 0; k <= n; k++) {
        // length of the piece that is tried
        size_t l = longest ? n - k : k;
        char c;
        if (!back) {
            c = t[l];
            t[l] = 0;
            int m = !fnmatch(pat, t, 0);
            t[l] = c;
            if (m) return t + l;
        } else if (!fnmatch(pat, t + n - l, 0)) {
            t[n - l] = 0;
            return t;
        }
    }
    return t;
}

static void params_into(struct sb *b, int star, int dq) {  // $@ and $*
    const char *ifs = vget("IFS");
    char sep = ifs ? *ifs : ' ';
    for (int i = 0; i < nparam; i++) {
        if (i) {
            if (star && dq) {
                if (sep) put(b, sep, Q_QUOTED);
            } else put(b, ' ', Q_BREAK);
        }
        for (const char *p = param[i]; *p; p++) put(b, *p, dq ? Q_QUOTED : Q_EXP);
        if (!*param[i] && dq && !star) put(b, 0, Q_QUOTED);
    }
}

// s[i] is '$'; returns the index after the expansion
static size_t dollar(struct sb *b, const char *s, size_t i, int dq) {
    int q = dq ? Q_QUOTED : Q_EXP;
    char c = s[i + 1];
    if (c == '(') {
        size_t e = skip_subst(s, i + 2);
        if (s[i + 2] == '(' && s[e - 2] == ')') {
            size_t in = skip_paren(s, i + 3, '(', ')');
            if (in == e - 1) {
                char t[24];
                sprintf(t, "%ld", arith_eval(astr(s + i + 3, e - i - 5)));
                puts_(b, t, q);
                return e;
            }
        }
        puts_(b, capture(astr(s + i + 2, e - i - 3)), q);
        return e;
    }
    if (c == '{') {
        size_t e = skip_paren(s, i + 2, '{', '}'), p = i + 2, z = e - 1, n = 0;
        int len = 0;
        if (s[p] == '#' && s[p + 1] != '}' && !strchr(":-+=?%", s[p + 1])) {
            len = 1;
            p++;
        } else if (s[p] == '#' && s[p + 1] != '}' && z - p > 1 && (s[p + 1] == '?')) {
            len = 1;
            p++;
        }
        if (isalpha((uint8_t)s[p]) || s[p] == '_')
            while (isalnum((uint8_t)s[p + n]) || s[p + n] == '_') n++;
        else if (isdigit((uint8_t)s[p]))
            while (isdigit((uint8_t)s[p + n])) n++;
        else n = 1;
        char *nm = astr(s + p, n);
        p += n;
        if (len) {
            char t[24];
            const char *v = *nm == '@' || *nm == '*' ? NULL : getp(nm);
            size_t l = 0;
            if (*nm == '@' || *nm == '*') l = nparam;
            else
                for (const char *x = v ? v : ""; *x; x++) l += (*x & 0xC0) != 0x80;
            sprintf(t, "%zu", l);
            puts_(b, t, q);
            return e;
        }
        int all = *nm == '@' || *nm == '*';
        const char *v = all ? (nparam ? "x" : NULL) : getp(nm);
        if (p >= z) {
            if (all) params_into(b, *nm == '*', dq);
            else {
                if (!v && opt_u) {
                    err("%s: not set", nm);
                    status = 1;
                    fatal();
                }
                if (v) puts_(b, v, q);
            }
            return e;
        }
        int colon = s[p] == ':' && p + 1 < z && strchr("-=+?", s[p + 1]);
        char o = s[p + colon];
        char *arg = astr(s + p + colon + 1, z - p - colon - 1);
        int set = v && !(colon && !*v);
        extern void expand_into(struct sb *, const char *, int);
        switch (o) {
        case '-':
            if (set) {
                if (all) params_into(b, *nm == '*', dq);
                else puts_(b, v, q);
            } else expand_into(b, arg, dq ? 1 : 2);
            return e;
        case '+':
            if (set) expand_into(b, arg, dq ? 1 : 2);
            return e;
        case '=':
            if (!set) {
                char *x = expand_str(arg, 0);
                vset(nm, x, 0);
                v = vget(nm);
            }
            if (v) puts_(b, v, q);
            return e;
        case '?':
            if (!set) {
                char *x = expand_str(arg, 0);
                err("%s: %s", nm, *x ? x : "not set");
                status = 1;
                fatal();
            }
            puts_(b, v, q);
            return e;
        case '#':
        case '%': {
            int lg = *arg == o;
            char *pt = pattern(arg + lg);
            if (all) {
                for (int k = 0; k < nparam; k++) {
                    if (k) put(b, ' ', Q_BREAK);
                    char *x = trim(param[k], pt, o == '%', lg);
                    puts_(b, x, q);
                    if (!*x && dq) put(b, 0, Q_QUOTED);
                }
            } else if (v) puts_(b, trim(v, pt, o == '%', lg), q);
            return e;
        }
        case '/': {
            int g = *arg == '/', a1 = 0;
            if (g) arg++;
            else if (*arg == '#' || *arg == '%') a1 = *arg++;
            size_t k = 0;
            while (arg[k] && arg[k] != '/') {
                if (arg[k] == '\\' && arg[k + 1]) k++;
                else if (arg[k] == '\'' || arg[k] == '"') {
                    k = skip_quoted(arg, k);
                    continue;
                }
                k++;
            }
            char *pt = pattern(astr(arg, k)), *rep = arg[k] ? expand_str(arg + k + 1, 0) : "";
            const char *x = v ? v : "";
            int did = 0;
            while (*x) {
                size_t l = strlen(x), m = 0;
                char *t = astr(x, l);
                if ((!did || g) && *pt && !(a1 == '#' && x != v))
                    for (size_t y = l; y; y--) {
                        t[y] = 0;
                        if (!fnmatch(pt, t, 0) && !(a1 == '%' && x[y])) {
                            m = y;
                            break;
                        }
                    }
                if (m) {
                    puts_(b, rep, q);
                    x += m;
                    did = 1;
                } else put(b, *x++, q);
            }
            return e;
        }
        case ':': {
            long len2 = v ? (long)strlen(v) : 0;
            char *cl = strchr(arg, ':');
            if (cl) *cl++ = 0;
            long off = arith_eval(arg), n2 = cl ? arith_eval(cl) : len2;
            if (off < 0) off += len2;
            if (off < 0 || off > len2) return e;
            if (n2 < 0) n2 = len2 + n2 - off;
            if (n2 > len2 - off) n2 = len2 - off;
            for (long k = 0; k < n2; k++) put(b, v[off + k], q);
            return e;
        }
        case '^':
        case ',': {
            int g = *arg == o;
            for (size_t k = 0; v && v[k]; k++)
                put(b, k && !g ? v[k] : o == '^' ? toupper((uint8_t)v[k]) : tolower((uint8_t)v[k]), q);
            return e;
        }
        }
        err("${%.*s}: bad substitution", (int)(z - i - 2), s + i + 2);
        status = 1;
        fatal();
    }
    if (c == '@' || c == '*') {
        params_into(b, c == '*', dq);
        return i + 2;
    }
    size_t n = 0;
    if (isalpha((uint8_t)c) || c == '_') {
        while (isalnum((uint8_t)s[i + 1 + n]) || s[i + 1 + n] == '_') n++;
    } else if (isdigit((uint8_t)c) || (c && strchr("?$#!-", c))) n = 1;
    if (!n) {
        put(b, '$', dq ? Q_QUOTED : Q_LIT);
        return i + 1;
    }
    char *nm = astr(s + i + 1, n);
    const char *v = getp(nm);
    if (!v && opt_u) {
        err("%s: not set", nm);
        status = 1;
        fatal();
    }
    if (v) puts_(b, v, q);
    return i + 1 + n;
}

static size_t ansi_c(struct sb *b, const char *s, size_t i) {  // $'...'
    for (i += 2; s[i] && s[i] != '\''; i++) {
        if (s[i] != '\\') {
            put(b, s[i], Q_QUOTED);
            continue;
        }
        char c = s[++i];
        const char *f = "abefnrtv", *t = "\a\b\033\f\n\r\t\v", *p;
        if (c && (p = strchr(f, c))) put(b, t[p - f], Q_QUOTED);
        else if (c == 'E') put(b, 27, Q_QUOTED);
        else if (c == 'x') {
            int v = 0, k = 0;
            while (k < 2 && isxdigit((uint8_t)s[i + 1])) {
                char d = tolower(s[++i]);
                v = v * 16 + (isdigit((uint8_t)d) ? d - '0' : d - 'a' + 10);
                k++;
            }
            put(b, v, Q_QUOTED);
        } else if (c >= '0' && c <= '7') {
            int v = c - '0', k = 1;
            while (k < 3 && s[i + 1] >= '0' && s[i + 1] <= '7') {
                v = v * 8 + s[++i] - '0';
                k++;
            }
            put(b, v, Q_QUOTED);
        } else if (c) put(b, c, Q_QUOTED);
    }
    return s[i] ? i + 1 : i;
}

// mode 0: a word as typed; 1: inside double quotes; 2: the alternative of an unquoted ${x:-word}; 3: a here-document
void expand_into(struct sb *b, const char *s, int mode) {
    int dq = mode & 1;
    size_t i = 0;
    if (!mode && *s == '~') {
        size_t n = strcspn(s, "/:");
        char *u = astr(s + 1, n ? n - 1 : 0);
        if (!strpbrk(u, "\\'\"$`")) {
            const char *h = n <= 1 ? vget("HOME")
                : !strcmp(u, "+")  ? vget("PWD")
                : !strcmp(u, "-")  ? vget("OLDPWD")
                                   : NULL;
            struct passwd *pw;
            if (!h && n > 1 && (pw = getpwnam(u))) h = pw->pw_dir;
            if (h) {
                puts_(b, h, Q_QUOTED);
                i = n;
            }
        }
    }
    while (s[i]) {
        char c = s[i];
        if (c == '\\') {
            if (!s[i + 1]) {
                put(b, c, Q_QUOTED);
                break;
            }
            if (s[i + 1] == '\n') {
                i += 2;
                continue;
            }
            if (dq && !strchr(mode == 3 ? "$`\\" : "$`\"\\", s[i + 1])) put(b, '\\', Q_QUOTED);
            put(b, s[i + 1], Q_QUOTED);
            i += 2;
        } else if (c == '\'' && !dq) {
            for (i++; s[i] && s[i] != '\''; i++) put(b, s[i], Q_QUOTED);
            if (s[i]) i++;
            if (!b->n || b->q[b->n - 1] != Q_QUOTED) put(b, 0, Q_QUOTED);
        } else if (c == '"') {
            if (mode == 1) {
                i++;
                continue;
            }
            if (mode == 3) {
                put(b, c, Q_QUOTED);
                i++;
                continue;
            }
            size_t e = skip_quoted(s, i), n0 = b->n;
            char *in = astr(s + i + 1, e - i - 2);
            expand_into(b, in, 1);
            if (b->n == n0 && strcmp(in, "$@") && strcmp(in, "${@}")) put(b, 0, Q_QUOTED);
            i = e;
        } else if (c == '`') {
            size_t e = skip_quoted(s, i);
            char *in = al(e - i + 1), *o = in;
            for (size_t k = i + 1; k < e - 1; k++) {
                if (s[k] == '\\' && strchr(mode == 1 ? "`\\$\"" : "`\\$", s[k + 1])) k++;
                *o++ = s[k];
            }
            puts_(b, capture(in), dq ? Q_QUOTED : Q_EXP);
            i = e;
        } else if (c == '$' && s[i + 1] == '\'' && !dq) i = ansi_c(b, s, i);
        else if (c == '$' && s[i + 1] == '"' && !dq) i++;
        else if (c == '$') i = dollar(b, s, i, dq);
        else {
            put(b, c, dq ? Q_QUOTED : mode == 2 ? Q_EXP : Q_LIT);
            i++;
        }
    }
}

static char *expand_str(const char *s, int mode) {
    struct sb b = { 0 };
    put(&b, 0, 0);
    b.n = 0;
    expand_into(&b, s, mode);
    char *o = al(b.n + 1), *p = o;
    for (size_t i = 0; i < b.n; i++)
        if (b.s[i]) *p++ = b.s[i];
    return o;
}

struct args {
    char **v;
    int n, cap;
};

static void push(struct args *a, char *s) {
    if (a->n + 2 > a->cap) {
        int c = a->cap ? a->cap * 2 : 16;
        char **v = al(c * sizeof(char *));
        if (a->n) memcpy(v, a->v, a->n * sizeof(char *));
        a->v = v;
        a->cap = c;
    }
    a->v[a->n++] = s;
    a->v[a->n] = NULL;
}

static void finish_field(struct args *out, struct sb *f, int globs) {
    char *plain = al(f->n + 1), *p = plain;
    int magic = 0;
    for (size_t i = 0; i < f->n; i++) {
        if (f->s[i]) *p++ = f->s[i];
        if (f->q[i] != Q_QUOTED && strchr("*?[", f->s[i]) && f->s[i]) magic = 1;
    }
    if (magic && globs && !opt_f) {
        char *g = al(f->n * 2 + 1);
        p = g;
        for (size_t i = 0; i < f->n; i++) {
            if (!f->s[i]) continue;
            if (f->q[i] == Q_QUOTED && strchr("*?[]\\", f->s[i])) *p++ = '\\';
            *p++ = f->s[i];
        }
        glob_t gl;
        if (!glob(g, 0, NULL, &gl)) {
            for (size_t i = 0; i < gl.gl_pathc; i++) push(out, astr(gl.gl_pathv[i], strlen(gl.gl_pathv[i])));
            globfree(&gl);
            return;
        }
    }
    push(out, plain);
}

// a{b,c}d and {1..5}
static void brace_expand(struct args *out, const char *s, void (*emit)(struct args *, const char *)) {
    int d = 0;
    size_t i = 0;
    for (; s[i]; i++) {
        if (s[i] == '\\' && s[i + 1]) {
            i++;
            continue;
        }
        if (s[i] == '\'' || s[i] == '"' || s[i] == '`') {
            i = skip_quoted(s, i) - 1;
            continue;
        }
        if (s[i] == '$' && (s[i + 1] == '{' || s[i + 1] == '(')) {
            i = (s[i + 1] == '(' ? skip_subst(s, i + 2) : skip_paren(s, i + 2, '{', '}')) - 1;
            continue;
        }
        if (s[i] == '{') break;
    }
    if (!s[i]) {
        emit(out, s);
        return;
    }
    size_t open = i, e = i, commas = 0;
    for (; s[e]; e++) {
        if (s[e] == '\\' && s[e + 1]) {
            e++;
            continue;
        }
        if (s[e] == '\'' || s[e] == '"') {
            e = skip_quoted(s, e) - 1;
            continue;
        }
        if (s[e] == '{') d++;
        else if (s[e] == '}' && --d == 0) break;
        else if (s[e] == ',' && d == 1) commas++;
    }
    long a, b2;
    int used = 0;
    char c1, c2;
    if (s[e] && !commas) {
        char *in = astr(s + open + 1, e - open - 1);
        int num = sscanf(in, "%ld..%ld%n", &a, &b2, &used) == 2 && !in[used],
            chr = !num && sscanf(in, "%c..%c%n", &c1, &c2, &used) == 2 && !in[used];
        if (chr) {
            a = c1;
            b2 = c2;
        }
        if (num || chr) {
            for (long k = a;; k += a <= b2 ? 1 : -1) {
                char *t = al(strlen(s) + 32);
                if (num) sprintf(t, "%.*s%ld%s", (int)open, s, k, s + e + 1);
                else sprintf(t, "%.*s%c%s", (int)open, s, (char)k, s + e + 1);
                brace_expand(out, t, emit);
                if (k == b2) break;
            }
            return;
        }
    }
    if (!s[e] || !commas) {
        char *head = astr(s, open + 1);
        struct args sub = { 0 };
        (void)head;
        (void)sub;
        emit(out, s);
        return;
    }
    size_t st = open + 1;
    d = 0;
    for (size_t k = open + 1; k <= e; k++) {
        if (s[k] == '\\' && s[k + 1]) {
            k++;
            continue;
        }
        if (s[k] == '\'' || s[k] == '"') {
            k = skip_quoted(s, k) - 1;
            continue;
        }
        if (s[k] == '{') d++;
        else if ((s[k] == ',' && !d) || k == e) {
            char *t = al(strlen(s) + 1);
            sprintf(t, "%.*s%.*s%s", (int)open, s, (int)(k - st), s + st, s + e + 1);
            brace_expand(out, t, emit);
            st = k + 1;
        } else if (s[k] == '}') d--;
    }
}

static void expand_word(struct args *out, const char *s) {
    struct sb b = { 0 }, f = { 0 };
    put(&b, 0, 0);
    b.n = 0;
    expand_into(&b, s, 0);
    const char *ifs = vget("IFS");
    if (!ifs) ifs = " \t\n";
    put(&f, 0, 0);
    f.n = 0;
    int have = 0;
    for (size_t i = 0; i < b.n; i++) {
        if (b.q[i] == Q_BREAK) {
            if (have) finish_field(out, &f, 1);
            f.n = 0;
            have = 0;
            continue;
        }
        if (b.q[i] == Q_EXP && b.s[i] && strchr(ifs, b.s[i])) {
            int hard = !isspace((uint8_t)b.s[i]);
            if (have || hard) finish_field(out, &f, 1);
            f.n = 0;
            have = 0;
            // white space around a separator belongs to it
            if (!hard) {
                size_t k = i;
                while (k + 1 < b.n && b.q[k + 1] == Q_EXP && b.s[k + 1] && strchr(ifs, b.s[k + 1]) &&
                    isspace((uint8_t)b.s[k + 1]))
                    k++;
                if (k + 1 < b.n && b.q[k + 1] == Q_EXP && b.s[k + 1] && strchr(ifs, b.s[k + 1])) k++;
                i = k;
            }
            continue;
        }
        put(&f, b.s[i], b.q[i]);
        have = 1;
    }
    if (have) finish_field(out, &f, 1);
}

static struct args expand_words(struct word *w) {
    struct args a = { 0 };
    push(&a, NULL);
    a.n = 0;
    for (; w; w = w->next)
        if (strchr(w->s, '{')) brace_expand(&a, w->s, expand_word);
        else expand_word(&a, w->s);
    return a;
}

// ---- jobs ---------------------------------------------------------------------------------------
struct job {
    struct job *next;
    int id;
    pid_t pgid, pids[32];
    int st[32], n, stopped, notified, bg;
    char *cmd;
};

static struct job *jobs;
static struct termios tty_mode;
static int tty = -1;

static struct job *job_new(pid_t pg, const char *cmd) {
    struct job *j = calloc(1, sizeof(*j)), **p = &jobs;
    int id = 1;
    for (; *p; p = &(*p)->next)
        if ((*p)->id >= id) id = (*p)->id + 1;
    j->id = id;
    j->pgid = pg;
    j->cmd = strdup(cmd);
    *p = j;
    return j;
}

static void job_free(struct job *j) {
    struct job **p = &jobs;
    while (*p && *p != j) p = &(*p)->next;
    if (*p) *p = j->next;
    free(j->cmd);
    free(j);
}

static int job_done(struct job *j) {
    for (int i = 0; i < j->n; i++)
        if (j->pids[i]) return 0;
    return 1;
}

static int code(int st) {
    return WIFEXITED(st)  ? WEXITSTATUS(st)
        : WIFSIGNALED(st) ? 128 + WTERMSIG(st)
        : WIFSTOPPED(st)  ? 128 + WSTOPSIG(st)
                          : 0;
}

static void reaped(pid_t p, int st) {
    for (struct job *j = jobs; j; j = j->next)
        for (int i = 0; i < j->n; i++)
            if (j->pids[i] == p) {
                if (WIFSTOPPED(st)) j->stopped = 1;
                else if (WIFCONTINUED(st)) j->stopped = 0;
                else {
                    j->pids[i] = 0;
                    j->st[i] = st;
                }
            }
}

static int job_wait(struct job *j) {  // in the foreground, until it ends or stops
    int st;
    while (!job_done(j) && !j->stopped) {
        pid_t p = waitpid(-1, &st, interactive ? WUNTRACED : 0);
        if (p < 0) {
            if (errno == EINTR) {
                if (got_sig && !interactive) break;
                continue;
            }
            break;
        }
        reaped(p, st);
    }
    if (interactive && tty >= 0) {
        tcsetpgrp(tty, getpgrp());
        if (j->stopped) tcgetattr(tty, &(struct termios){ 0 });
        tcsetattr(tty, TCSADRAIN, &tty_mode);
    }
    if (j->stopped) {
        j->bg = 1;
        fprintf(stderr, "\n[%d]  Stopped    %s\n", j->id, j->cmd);
        return 148;
    }
    int last = j->n ? j->st[j->n - 1] : 0, r = code(last);
    if (WIFSIGNALED(last) && interactive) {
        int s = WTERMSIG(last);
        if (s == SIGINT) fputc('\n', stderr);
        else if (s != SIGPIPE) fprintf(stderr, "%s%s\n", strsignal(s), WCOREDUMP(last) ? " (core dumped)" : "");
    }
    job_free(j);
    return r;
}

static void job_poll(int report) {
    int st;
    pid_t p;
    while ((p = waitpid(-1, &st, WNOHANG | WUNTRACED | WCONTINUED)) > 0) reaped(p, st);
    for (struct job *j = jobs, *n; j; j = n) {
        n = j->next;
        if (job_done(j)) {
            if (report) fprintf(stderr, "[%d]  Done       %s\n", j->id, j->cmd);
            job_free(j);
        }
    }
}

static pid_t forked(pid_t pg, int fg) {  // fork; the child joins process group pg (0: its own) when job control is on
    fflush(NULL);
    pid_t p = fork();
    if (p < 0) {
        err("cannot start a process: %s", strerror(errno));
        return p;
    }
    if (!p) {
        if (interactive) {
            pid_t g = pg ? pg : getpid();
            setpgid(0, g);
            if (fg && tty >= 0) tcsetpgrp(tty, g);
        }
        for (int s = 1; s < 32; s++)
            if (s != SIGKILL && s != SIGSTOP && !(traps[s] && !*traps[s])) {
                if (interactive || traps[s]) signal(s, SIG_DFL);
            }
        for (int s = 0; s < 65; s++)
            if (traps[s] && *traps[s]) traps[s] = NULL;
        if (interactive && tty > 2) close(tty);
        interactive = 0;
        subshell = 1;
        top_ok = 0;
        jobs = NULL;
    } else if (interactive) setpgid(p, pg ? pg : p);
    return p;
}

// ---- running commands ---------------------------------------------------------------------------
static struct {
    int fd, copy;
} *saves;

static int nsaves, csaves;

static int do_redirs(struct redir *r, int save) {
    for (; r; r = r->next) {
        int fd = r->fd, f = -1, both = 0;
        char *t;
        if (r->op == 'H') {
            struct redir *h = (struct redir *)r->target;
            t = h->quoted ? h->target : expand_str(h->target, 3);
            goto text;
        }
        t = expand_str(r->target, 0);
        switch (r->op) {
        case '<': f = open(t, O_RDONLY | O_CLOEXEC); break;
        case '>': f = open(t, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666); break;
        case '+': f = open(t, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666); break;
        case 'r': f = open(t, O_RDWR | O_CREAT | O_CLOEXEC, 0666); break;
        case 'b':
        case 'B':
            both = 1;
            fd = 1;
            f = open(t, O_WRONLY | O_CREAT | (r->op == 'B' ? O_APPEND : O_TRUNC) | O_CLOEXEC, 0666);
            break;
        case '&':
            if (!strcmp(t, "-")) f = -2;
            else if (isdigit((uint8_t)*t)) {
                f = fcntl(atoi(t), F_DUPFD_CLOEXEC, 10);
            } else if (r->fd == 1) {
                both = 1;
                f = open(t, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
            } else errno = EBADF;
            break;
        case 's': {
            char *n = al(strlen(t) + 2);
            sprintf(n, "%s\n", t);
            t = n;
        text:;
            int p[2];
            size_t l = strlen(t);
            if (l < 60000 && !pipe(p)) {
                write(p[1], t, l);
                close(p[1]);
                f = p[0];
            } else {
                char nm[] = "/tmp/vshXXXXXX";
                f = mkstemp(nm);
                if (f >= 0) {
                    unlink(nm);
                    write(f, t, l);
                    lseek(f, 0, SEEK_SET);
                }
            }
            break;
        }
        }
        if (f >= 0 && f < 10) {
            int h = fcntl(f, F_DUPFD_CLOEXEC, 10);
            close(f);
            f = h;
        }
        if (f == -1) {
            err("%s: %s", r->op == '&' ? "bad file descriptor" : t, strerror(errno));
            return -1;
        }
        for (int k = 0; k <= both; k++) {
            int to = k ? 2 : fd;
            if (save) {
                if (nsaves == csaves) saves = realloc(saves, (csaves = csaves * 2 + 16) * sizeof(*saves));
                saves[nsaves].fd = to;
                saves[nsaves++].copy = fcntl(to, F_DUPFD_CLOEXEC, 100);
            }
            fflush(NULL);
            if (f == -2) close(to);
            else dup2(f, to);
        }
        if (f >= 0) close(f);
    }
    return 0;
}

static void undo_redirs(int from) {
    fflush(NULL);
    while (nsaves > from) {
        nsaves--;
        if (saves[nsaves].copy >= 0) {
            dup2(saves[nsaves].copy, saves[nsaves].fd);
            close(saves[nsaves].copy);
        } else close(saves[nsaves].fd);
    }
}

static char *find_cmd(const char *n) {
    static char b[PATH_MAX];
    if (strchr(n, '/')) return access(n, F_OK) ? NULL : (char *)n;
    const char *p = vget("PATH");
    if (!p) p = "/bin:/usr/bin";
    while (*p) {
        size_t l = strcspn(p, ":");
        snprintf(b, sizeof(b), "%.*s/%s", (int)(l ? l : 1), l ? p : ".", n);
        struct stat st;
        if (!access(b, X_OK) && !stat(b, &st) && S_ISREG(st.st_mode)) return b;
        p += l;
        if (*p) p++;
    }
    return NULL;
}

static void __attribute__((noreturn)) exec_cmd(char **av) {
    char *p = find_cmd(av[0]);
    extern char **environ;
    if (!p) {
        err("%s: command not found", av[0]);
        _exit(127);
    }
    execve(p, av, environ);
    if (errno == ENOEXEC) {
        int n = 0;
        while (av[n]) n++;
        char **v = al((n + 2) * sizeof(char *));
        v[0] = "sh";
        v[1] = p;
        for (int i = 1; i <= n; i++) v[i + 1] = av[i];
        execve("/bin/sh", v, environ);
    }
    struct stat st;
    if (errno == EACCES && !stat(p, &st) && S_ISDIR(st.st_mode)) errno = EISDIR;
    err("%s: %s", av[0], strerror(errno));
    _exit(errno == ENOENT ? 127 : 126);
}

static struct word *wcopy(struct word *w) {
    struct word *h = NULL, **t = &h;
    for (; w; w = w->next) add_word(&t, astr(w->s, strlen(w->s)));
    return h;
}

static struct redir *rcopy(struct redir *r) {
    struct redir *h = NULL, **t = &h;
    for (; r; r = r->next) {
        struct redir *c = al(sizeof(*c));
        *c = *r;
        c->next = NULL;
        c->target = r->op == 'H' ? (char *)rcopy((struct redir *)r->target) : astr(r->target, strlen(r->target));
        *t = c;
        t = &c->next;
    }
    return h;
}

static struct node *ncopy(struct node *n) {
    if (!n) return NULL;
    struct node *c = new (n->type, ncopy(n->a), ncopy(n->b));
    c->c = ncopy(n->c);
    c->words = wcopy(n->words);
    c->assigns = wcopy(n->assigns);
    c->redirs = rcopy(n->redirs);
    c->name = n->name ? astr(n->name, strlen(n->name)) : NULL;
    c->has_in = n->has_in;
    struct arm **t = &c->arms;
    for (struct arm *a = n->arms; a; a = a->next) {
        struct arm *d = al(sizeof(*d));
        d->pats = wcopy(a->pats);
        d->body = ncopy(a->body);
        *t = d;
        t = &d->next;
    }
    return c;
}

// a function may replace itself while it runs
static void ffree(struct func *f) {
    if (f->running) {
        f->dead = 1;
        return;
    }
    while (f->mem) {
        struct chunk *c = f->mem;
        f->mem = c->prev;
        free(c);
    }
    free(f->name);
    free(f);
}

static void fremove(const char *n) {
    struct func **p = &funcs;
    while (*p && strcmp((*p)->name, n)) p = &(*p)->next;
    if (*p) {
        struct func *f = *p;
        *p = f->next;
        ffree(f);
    }
}

static void fdefine(const char *name, struct node *body) {
    struct func *f = calloc(1, sizeof(*f));
    f->name = strdup(name);
    struct chunk *keep = arena;
    arena = NULL;
    f->body = ncopy(body);
    f->mem = arena;
    arena = keep;
    fremove(name);
    f->next = funcs;
    funcs = f;
}

static struct func *ffind(const char *n) {
    for (struct func *f = funcs; f; f = f->next)
        if (!strcmp(f->name, n)) return f;
    return NULL;
}

struct builtin {
    const char *name;
    int (*fn)(int, char **);
    int special;
};

static const struct builtin *bfind(const char *n);

static void pop_locals(int level) {
    while (locals && locals->level >= level) {
        struct saved *s = locals;
        locals = s->next;
        vunset(s->name);
        if (s->had) vset(s->name, s->val, s->exported);
        free(s->name);
        free(s->val);
        free(s);
    }
}

static int call(struct node *body, char **av) {
    char **op = param;
    int on = nparam, r;
    param = av + 1;
    for (nparam = 0; param[nparam]; nparam++);
    int ld = loop_depth;
    loop_depth = 0;
    flevel++;
    if (flevel > 800) {
        err("functions are nested too deeply");
        r = 1;
    } else r = run_node(body);
    pop_locals(flevel);
    flevel--;
    loop_depth = ld;
    if (jump == J_RETURN) {
        jump = J_NONE;
        r = status;
    }
    param = op;
    nparam = on;
    return r;
}

static char *cmd_text(struct node *n) {
    struct sb b = { 0 };
    put(&b, 0, 0);
    b.n = 0;
    if (n->type == N_PIPE) {
        puts_(&b, cmd_text(n->a), 0);
        puts_(&b, " | ", 0);
        puts_(&b, cmd_text(n->b), 0);
    } else if (n->type == N_SIMPLE)
        for (struct word *w = n->words; w; w = w->next) {
            puts_(&b, w->s, 0);
            if (w->next) put(&b, ' ', 0);
        }
    else puts_(&b, "(shell commands)", 0);
    return b.s;
}

static int assign(struct word *a, int export) {
    for (; a; a = a->next) {
        char *eq = strchr(a->s, '=');
        int plus = eq[-1] == '+';
        char *n = astr(a->s, eq - a->s - plus), *v = expand_str(eq + 1, 0);
        if (plus) {
            const char *o = vget(n);
            char *j = al(strlen(v) + (o ? strlen(o) : 0) + 1);
            sprintf(j, "%s%s", o ? o : "", v);
            v = j;
        }
        if (opt_x) fprintf(stderr, "+ %s=%s\n", n, v);
        if (vset(n, v, export)) return -1;
    }
    return 0;
}

static int run_simple(struct node *n, int in_child) {
    unsigned subs = nsubst;
    struct args a = expand_words(n->words);
    int from = nsaves, r;
    if (!a.n) {
        if (do_redirs(n->redirs, 1)) {
            undo_redirs(from);
            return 1;
        }
        // $? on the right side still means the command before this one
        r = assign(n->assigns, 0) ? 1 : nsubst != subs ? status : 0;
        undo_redirs(from);
        return r;
    }
    if (opt_x) {
        fputs("+", stderr);
        for (int i = 0; i < a.n; i++) fprintf(stderr, " %s", a.v[i]);
        fputc('\n', stderr);
    }
    if (!strcmp(a.v[0], "exec")) {
        if (do_redirs(n->redirs, 0)) return 1;
        if (a.n == 1) return 0;
        assign(n->assigns, 1);
        for (int s = 1; s < 32; s++)
            if (interactive) signal(s, SIG_DFL);
        exec_cmd(a.v + 1);
    }
    struct func *f = ffind(a.v[0]);
    const struct builtin *b = f ? NULL : bfind(a.v[0]);
    if (f || b) {
        if (do_redirs(n->redirs, 1)) {
            undo_redirs(from);
            return 1;
        }
        struct saved *keep = NULL;
        if (!(b && b->special))
            for (struct word *w = n->assigns; w; w = w->next) {
                char *nm = astr(w->s, strcspn(w->s, "+="));
                struct var *v = vfind(nm);
                struct saved *s = al(sizeof(*s));
                s->name = nm;
                s->had = v && !v->unset;
                s->val = s->had ? astr(v->val, strlen(v->val)) : NULL;
                s->exported = v && v->exported;
                s->next = keep;
                keep = s;
            }
        if (assign(n->assigns, !(b && b->special))) {
            undo_redirs(from);
            return 1;
        }
        if (f) {
            f->running++;
            r = call(f->body, a.v);
            if (!--f->running && f->dead) ffree(f);
        } else r = b->fn(a.n, a.v);
        for (; keep; keep = keep->next) {
            vunset(keep->name);
            if (keep->had) vset(keep->name, keep->val, keep->exported);
        }
        undo_redirs(from);
        return r;
    }
    if (in_child) {
        if (assign(n->assigns, 1) || do_redirs(n->redirs, 0)) _exit(1);
        exec_cmd(a.v);
    }
    pid_t p = forked(0, 1);
    if (!p) {
        if (assign(n->assigns, 1) || do_redirs(n->redirs, 0)) _exit(1);
        exec_cmd(a.v);
    }
    if (p < 0) return 126;
    struct job *j = job_new(p, interactive ? cmd_text(n) : "");
    j->pids[j->n++] = p;
    return job_wait(j);
}

// this process has nothing else to do
static int run_child(struct node *n) {
    if (n->type == N_SIMPLE) return run_simple(n, 1);
    return run_node(n);
}

static int run_pipe(struct node *n, int bg) {
    struct node *v[32];
    int c = 0;
    for (struct node *x = n;; x = x->a) {
        if (c == 31 || x->type != N_PIPE) {
            v[c++] = x;
            break;
        }
        v[c++] = x->b;
    }
    int in = -1;
    pid_t pg = 0;
    struct job *j = NULL;
    for (int i = c - 1; i >= 0; i--) {
        int p[2] = { -1, -1 };
        if (i && pipe(p)) {
            err("cannot create a pipe");
            return 1;
        }
        pid_t k = forked(pg, !bg);
        if (!k) {
            if (bg && in < 0 && !tty) {
                int z = open("/dev/null", O_RDONLY);
                dup2(z, 0);
            }
            if (in >= 0) {
                dup2(in, 0);
                close(in);
            }
            if (i) {
                dup2(p[1], 1);
                close(p[0]);
                close(p[1]);
            }
            int r = run_child(v[i]);
            fflush(NULL);
            if (traps[0]) run_string(traps[0], 1);
            _exit(r);
        }
        if (in >= 0) close(in);
        if (i) close(p[1]);
        in = p[0];
        if (k < 0) return 126;
        if (!pg) {
            pg = k;
            j = job_new(pg, interactive ? cmd_text(n) : "");
        }
        if (j->n < 32) j->pids[j->n++] = k;
        if (bg) lastbg = k;
    }
    if (bg) {
        j->bg = 1;
        if (interactive) fprintf(stderr, "[%d] %d\n", j->id, lastbg);
        return 0;
    }
    return job_wait(j);
}

static void check_traps(void) {
    if (!got_sig) return;
    got_sig = 0;
    for (int s = 1; s < 65; s++)
        if (pending[s]) {
            pending[s] = 0;
            if (traps[s]) {
                int st = status;
                run_string(traps[s], 1);
                status = st;
            }
        }
}

static int run_node(struct node *n) {
    int r = 0, from;
    struct mark m;
    if (!n || jump) return status;
    if (n->redirs && n->type != N_SIMPLE && n->type != N_FUNC) {
        from = nsaves;
        if (do_redirs(n->redirs, 1)) {
            undo_redirs(from);
            return status = 1;
        }
        struct redir *keep = n->redirs;
        n->redirs = NULL;
        r = run_node(n);
        n->redirs = keep;
        undo_redirs(from);
        return status = r;
    }
    switch (n->type) {
    case N_SIMPLE:
        m = mark();
        r = run_simple(n, 0);
        release(m);
        break;
    case N_COND:
        m = mark();
        r = run_cond(n);
        release(m);
        break;
    case N_PIPE: r = run_pipe(n, 0); break;
    case N_BG: r = run_pipe(n->a, 1); break;
    case N_NOT:
        no_errexit++;
        r = !run_node(n->a);
        no_errexit--;
        return status = r;
    case N_AND:
    case N_OR:
        no_errexit++;
        r = run_node(n->a);
        no_errexit--;
        status = r;
        if (jump || (n->type == N_AND ? r != 0 : r == 0)) return r;
        r = run_node(n->b);
        return status = r;
    case N_SEQ:
        run_node(n->a);
        if (jump) return status;
        r = run_node(n->b);
        return status = r;
    case N_SUB: {
        pid_t p = forked(0, 1);
        if (!p) {
            r = run_node(n->a);
            if (traps[0]) run_string(traps[0], 1);
            fflush(NULL);
            _exit(jump == J_RETURN ? status : r);
        }
        struct job *j = job_new(p, "(...)");
        j->pids[j->n++] = p;
        r = job_wait(j);
        break;
    }
    case N_GROUP: return status = run_node(n->a);
    case N_IF:
        no_errexit++;
        r = run_node(n->a);
        no_errexit--;
        if (jump) return status;
        return status = r == 0 ? run_node(n->b) : n->c ? run_node(n->c) : 0;
    case N_WHILE:
    case N_UNTIL:
        loop_depth++;
        r = 0;
        for (;;) {
            no_errexit++;
            int c = run_node(n->a);
            no_errexit--;
            if (jump == J_RETURN) break;
            if (!jump && (c == 0) != (n->type == N_WHILE)) break;
            if (!jump) r = run_node(n->b);
            if (jump == J_RETURN) break;
            if (jump) {
                if (--jump_n > 0) break;
                int b = jump == J_BREAK;
                jump = J_NONE;
                if (b) break;
            }
            check_traps();
        }
        loop_depth--;
        return status = jump == J_RETURN ? status : r;
    case N_FOR: {
        struct args a = { 0 };
        if (n->has_in) a = expand_words(n->words);
        else {
            a.v = param;
            a.n = nparam;
        }
        loop_depth++;
        r = 0;
        for (int i = 0; i < a.n; i++) {
            if (vset(n->name, a.v[i], 0)) {
                r = 1;
                break;
            }
            r = run_node(n->b);
            if (jump == J_RETURN) break;
            if (jump) {
                if (--jump_n > 0) break;
                int b = jump == J_BREAK;
                jump = J_NONE;
                if (b) break;
            }
            check_traps();
        }
        loop_depth--;
        return status = jump == J_RETURN ? status : r;
    }
    case N_CASE: {
        struct mark m = mark();
        struct arm *hit = NULL;
        char *w = expand_str(n->name, 0);
        for (struct arm *a = n->arms; a && !hit; a = a->next)
            for (struct word *p = a->pats; p && !hit; p = p->next)
                if (!fnmatch(pattern(p->s), w, 0)) hit = a;
        release(m);  // a loop around it may run for hours
        return status = hit && hit->body ? run_node(hit->body) : 0;
    }
    case N_FUNC: fdefine(n->name, n->a); return status = 0;
    }
    status = r;
    check_traps();
    if (r && opt_e && !no_errexit && !jump) {
        if (subshell || !interactive) exit(r);
    }
    return r;
}

// Runs all commands of a text. whole: an incomplete last command is an error. Returns the status, or -2 when more input
// is needed.
static int run_string(const char *s, int whole) {
    struct pstate saved = psave();
    const char *cur = s;
    size_t at = 0;
    int r = status, first = 1;
    for (;;) {
        struct mark m = mark();
        src = cur;
        pos = at;
        incomplete = syntax = 0;
        heredocs = NULL;
        alias_depth = 0;
        at_cmd = 1;
        next();
        at_cmd = 0;
        while (tok == T_NL) {
            at_cmd = 1;
            next();
            at_cmd = 0;
        }
        if (tok == T_EOF && !incomplete) {
            release(m);
            if (first) r = status;
            break;
        }
        struct node *n = NULL;
        while (!syntax && !incomplete && tok != T_NL && tok != T_EOF) {  // one line may hold several commands
            struct node *c = andor();
            if (isop("&")) {
                c = new (N_BG, c, NULL);
                kw();
            } else if (isop(";")) kw();
            else if (tok != T_NL && tok != T_EOF && !syntax && !incomplete) bad(text);
            n = n ? new (N_SEQ, n, c) : c;
        }
        if (heredocs && !syntax) incomplete = 1;
        if (incomplete && !syntax) {
            if (!whole) {
                release(m);
                r = -2;
                break;
            }
            err("unexpected end of input");
            status = r = 2;
            break;
        }
        if (syntax) {
            r = status = 2;
            if (!interactive && !subshell) {}
            break;
        }
        cur = src;
        at = pos;
        first = 0;
        if (alias_depth) {
            cur = strdup(src + pos);
            at = 0;
        }
        if (!opt_n) r = run_node(n);
        release(m);
        if (jump) break;
    }
    prestore(&saved);
    return r;
}

static int run_file(const char *path) {
    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f < 0) {
        err("%s: %s", path, strerror(errno));
        return 127;
    }
    size_t n = 0, cap = 65536;
    char *b = malloc(cap);
    ssize_t r;
    while ((r = read(f, b + n, cap - n - 1)) > 0) {
        n += r;
        if (cap - n < 2) b = realloc(b, cap *= 2);
    }
    close(f);
    b[n] = 0;
    if (r < 0) {
        err("%s: %s", path, strerror(errno));
        free(b);
        return 126;
    }
    int rc = run_string(b, 1);
    free(b);
    return rc;
}

static void leave(int st) {
    status = st;
    if (traps[0]) {
        char *t = traps[0];
        traps[0] = NULL;
        run_string(t, 1);
    }
    extern void history_save(void);
    if (!subshell) history_save();
    fflush(NULL);
    _exit(status = st);
}

// ---- builtins -----------------------------------------------------------------------------------
static int b_true(int c, char **v) {
    (void)c;
    (void)v;
    return 0;
}

static int b_false(int c, char **v) {
    (void)c;
    (void)v;
    return 1;
}

static int b_cd(int c, char **v) {
    int k = 1;
    while (k < c && (!strcmp(v[k], "-L") || !strcmp(v[k], "-P") || !strcmp(v[k], "--"))) k++;
    const char *d = k < c ? v[k] : vget("HOME");
    int show = 0;
    char b[PATH_MAX], old[PATH_MAX];
    if (!d) {
        err("cd: HOME is not set");
        return 1;
    }
    if (!strcmp(d, "-")) {
        d = vget("OLDPWD");
        show = 1;
        if (!d) {
            err("cd: no previous directory");
            return 1;
        }
    }
    if (!getcwd(old, sizeof(old))) *old = 0;
    if (chdir(d)) {
        err("cd: %s: %s", d, strerror(errno));
        return 1;
    }
    vset("OLDPWD", old, 1);
    if (getcwd(b, sizeof(b))) vset("PWD", b, 1);
    if (show) puts(b);
    return 0;
}

static int b_pwd(int c, char **v) {
    (void)c;
    (void)v;
    char b[PATH_MAX];
    if (!getcwd(b, sizeof(b))) {
        err("pwd: %s", strerror(errno));
        return 1;
    }
    puts(b);
    return 0;
}

static const char *esc(const char *s, char *out, int *stop) {  // one backslash escape; s points after the backslash
    const char *f = "abefnrtv\\", *t = "\a\b\033\f\n\r\t\v\\", *p;
    *out = 0;
    if (*s && (p = strchr(f, *s))) {
        *out = t[p - f];
        return s + 1;
    }
    if (*s == 'c') {
        *stop = 1;
        return s + 1;
    }
    if (*s == '0' || (*s >= '1' && *s <= '7')) {
        int v = 0, n = 0;
        if (*s == '0') s++;
        while (n < 3 && *s >= '0' && *s <= '7') {
            v = v * 8 + *s++ - '0';
            n++;
        }
        *out = v;
        return s;
    }
    if (*s == 'x' && isxdigit((uint8_t)s[1])) {
        int v = 0, n = 0;
        s++;
        while (n < 2 && isxdigit((uint8_t)*s)) {
            char d = tolower(*s++);
            v = v * 16 + (isdigit((uint8_t)d) ? d - '0' : d - 'a' + 10);
            n++;
        }
        *out = v;
        return s;
    }
    *out = '\\';
    return s;
}

static int b_echo(int c, char **v) {
    int nl = 1, e = 0, i = 1, stop = 0;
    for (; i < c && v[i][0] == '-' && v[i][1]; i++) {
        int ok = 1;
        for (char *p = v[i] + 1; *p; p++)
            if (!strchr("neE", *p)) ok = 0;
        if (!ok) break;
        for (char *p = v[i] + 1; *p; p++)
            if (*p == 'n') nl = 0;
            else e = *p == 'e';
    }
    for (int k = i; k < c && !stop; k++) {
        if (k > i) putchar(' ');
        if (!e) fputs(v[k], stdout);
        else
            for (const char *p = v[k]; *p && !stop;)
                if (*p == '\\') {
                    char o;
                    p = esc(p + 1, &o, &stop);
                    if (!stop) putchar(o);
                } else putchar(*p++);
    }
    if (nl && !stop) putchar('\n');
    return fflush(stdout) ? 1 : 0;
}

static int b_printf(int c, char **v) {
    if (c < 2) {
        err("printf: format missing");
        return 2;
    }
    int a = 2, bad_num = 0, stop = 0;
    const char *f = v[1];
    do {
        int used = a;
        for (const char *p = f; *p && !stop;) {
            if (*p == '\\') {
                char o;
                p = esc(p + 1, &o, &stop);
                if (!stop) putchar(o);
                continue;
            }
            if (*p != '%') {
                putchar(*p++);
                continue;
            }
            if (p[1] == '%') {
                putchar('%');
                p += 2;
                continue;
            }
            char spec[64] = "%";
            size_t n = 1;
            p++;
            while (*p && strchr("-+ #0", *p) && n < 40) spec[n++] = *p++;
            for (int k = 0; k < 2; k++) {
                if (*p == '*') {
                    n += snprintf(spec + n, 12, "%d", a < c ? atoi(v[a]) : 0);
                    a++;
                    p++;
                } else
                    while (isdigit((uint8_t)*p) && n < 40) spec[n++] = *p++;
                if (k == 0) {
                    if (*p != '.') break;
                    spec[n++] = *p++;
                }
            }
            const char *arg = a < c ? v[a] : NULL;
            char cv = *p ? *p++ : 0;
            a++;
            if (cv == 's') {
                spec[n++] = 's';
                spec[n] = 0;
                printf(spec, arg ? arg : "");
            } else if (cv == 'c') {
                if (arg && *arg) putchar(*arg);
            } else if (cv == 'b') {
                for (const char *q = arg ? arg : ""; *q && !stop;)
                    if (*q == '\\') {
                        char o;
                        q = esc(q + 1, &o, &stop);
                        if (!stop) putchar(o);
                    } else putchar(*q++);
            } else if (cv == 'q') {
                putchar('\'');
                for (const char *q = arg ? arg : ""; *q; q++)
                    if (*q == '\'') fputs("'\\''", stdout);
                    else putchar(*q);
                putchar('\'');
            } else if (cv && strchr("diouxX", cv)) {
                char *e = NULL;
                long x = 0;
                if (arg && (*arg == '\'' || *arg == '"')) x = (uint8_t)arg[1];
                else if (arg) {
                    x = strtoll(arg, &e, 0);
                    if (*e || !*arg) {
                        err("printf: %s: not a number", arg);
                        bad_num = 1;
                    }
                }
                spec[n++] = 'l';
                spec[n++] = cv;
                spec[n] = 0;
                printf(spec, x);
            } else if (cv && strchr("eEfFgGaA", cv)) {
                spec[n++] = cv;
                spec[n] = 0;
                printf(spec, arg ? strtod(arg, NULL) : 0.0);
            } else {
                err("printf: %%%c: not supported", cv);
                return 1;
            }
        }
        if (a == used) break;
    } while (a < c && !stop);
    fflush(stdout);
    return bad_num;
}

static int b_export(int c, char **v) {
    int ro = *v[0] == 'r', k = 1;
    if (k < c && !strcmp(v[k], "-p")) k++;
    if (k == c) {
        for (int h = 0; h < 256; h++)
            for (struct var *x = vars[h]; x; x = x->next)
                if (ro ? x->readonly : x->exported) printf("%s %s=\"%s\"\n", v[0], x->name, x->val ? x->val : "");
        return 0;
    }
    if (!strcmp(v[k], "-n")) {
        for (k++; k < c; k++) {
            struct var *x = vfind(v[k]);
            if (x) {
                x->exported = 0;
                unsetenv(v[k]);
            }
        }
        return 0;
    }
    int r = 0;
    for (; k < c; k++) {
        char *e = strchr(v[k], '=');
        size_t n = e ? (size_t)(e - v[k]) : strlen(v[k]);
        if (!isname(v[k], n)) {
            err("%s: %s: not a valid name", v[0], v[k]);
            r = 1;
            continue;
        }
        char *nm = astr(v[k], n);
        if (vset(nm, e ? e + 1 : NULL, !ro)) r = 1;
        if (ro) vfind(nm)->readonly = 1;
    }
    return r;
}

static int b_local(int c, char **v) {
    if (!flevel) {
        err("local: only inside a function");
        return 1;
    }
    for (int k = 1; k < c; k++) {
        char *e = strchr(v[k], '=');
        size_t n = e ? (size_t)(e - v[k]) : strlen(v[k]);
        if (!isname(v[k], n)) continue;
        char *nm = astr(v[k], n);
        struct var *x = vfind(nm);
        struct saved *s = calloc(1, sizeof(*s));
        s->name = strdup(nm);
        s->had = x && !x->unset;
        s->val = s->had ? strdup(x->val) : NULL;
        s->exported = x && x->exported;
        s->level = flevel;
        s->next = locals;
        locals = s;
        if (e) vset(nm, e + 1, 0);
        else vunset(nm);
    }
    return 0;
}

static int b_unset(int c, char **v) {
    int f = 0;
    for (int k = 1; k < c; k++) {
        if (!strcmp(v[k], "-f")) {
            f = 1;
            continue;
        }
        if (!strcmp(v[k], "-v")) continue;
        if (f) fremove(v[k]);
        else vunset(v[k]);
    }
    return 0;
}

static void set_params(int n, char **v) {
    char **p = malloc((n + 1) * sizeof(char *));
    for (int i = 0; i < n; i++) p[i] = strdup(v[i]);
    p[n] = NULL;
    param = p;
    nparam = n;
}

static int set_opt(char c, int on) {
    int *o = c == 'e' ? &opt_e
        : c == 'u'    ? &opt_u
        : c == 'x'    ? &opt_x
        : c == 'f'    ? &opt_f
        : c == 'n'    ? &opt_n
        : c == 'v'    ? &opt_v
                      : NULL;
    if (!o) return strchr("abhkmCBH", c) ? 0 : -1;
    *o = on;
    return 0;
}

static int cmpv(const void *a, const void *b) { return strcmp((*(struct var **)a)->name, (*(struct var **)b)->name); }

static int b_set(int c, char **v) {
    if (c == 1) {
        struct var *l[1024];
        int n = 0;
        for (int h = 0; h < 256; h++)
            for (struct var *x = vars[h]; x && n < 1024; x = x->next)
                if (!x->unset) l[n++] = x;
        qsort(l, n, sizeof(*l), cmpv);
        for (int i = 0; i < n; i++) printf("%s='%s'\n", l[i]->name, l[i]->val);
        return 0;
    }
    int k = 1;
    for (; k < c && (v[k][0] == '-' || v[k][0] == '+') && v[k][1]; k++) {
        if (!strcmp(v[k], "--")) {
            set_params(c - k - 1, v + k + 1);
            return 0;
        }
        int on = v[k][0] == '-';
        for (char *p = v[k] + 1; *p; p++)
            if (*p == 'o') {
                static const char *const nm[] = { "errexit", "nounset", "xtrace", "noglob", "noexec", "verbose" };
                const char *l = "euxfnv";
                if (k + 1 >= c) {
                    for (int i = 0; i < 6; i++) puts(nm[i]);
                    return 0;
                }
                k++;
                int i = 0;
                for (; i < 6; i++)
                    if (!strcmp(nm[i], v[k])) set_opt(l[i], on);
                break;
            } else if (set_opt(*p, on)) {
                err("set: -%c: unknown option", *p);
                return 2;
            }
    }
    if (k < c) set_params(c - k, v + k);
    return 0;
}

static int b_shift(int c, char **v) {
    int n = c > 1 ? atoi(v[1]) : 1;
    if (n < 0 || n > nparam) return 1;
    param += n;
    nparam -= n;
    return 0;
}

static int b_exit(int c, char **v) {
    int st = c > 1 ? atoi(v[1]) & 255 : status;
    leave(st);
    return st;
}

static int b_return(int c, char **v) {
    status = c > 1 ? atoi(v[1]) & 255 : status;
    jump = J_RETURN;
    return status;
}

static int b_break(int c, char **v) {
    if (!loop_depth) return 0;
    jump_n = c > 1 ? atoi(v[1]) : 1;
    if (jump_n > loop_depth) jump_n = loop_depth;
    if (jump_n < 1) jump_n = 1;
    jump = *v[0] == 'b' ? J_BREAK : J_CONTINUE;
    return 0;
}

static int b_eval(int c, char **v) {
    struct sb b = { 0 };
    put(&b, 0, 0);
    b.n = 0;
    for (int k = 1; k < c; k++) {
        if (k > 1) put(&b, ' ', 0);
        puts_(&b, v[k], 0);
    }
    char *s = strdup(b.s);
    int r = run_string(s, 1);
    free(s);
    return r == -1 ? 0 : r;
}

static int b_source(int c, char **v) {
    if (c < 2) {
        err("%s: file name missing", v[0]);
        return 2;
    }
    char *p = strchr(v[1], '/') ? v[1] : !access(v[1], R_OK) ? v[1] : find_cmd(v[1]);
    if (!p) {
        err("%s: %s: not found", v[0], v[1]);
        return 1;
    }
    char **op = param;
    int on = nparam;
    if (c > 2) {
        param = v + 2;
        nparam = c - 2;
    }
    p = strdup(p);
    int r = run_file(p);
    free(p);
    if (c > 2) {
        param = op;
        nparam = on;
    }
    if (jump == J_RETURN) {
        jump = J_NONE;
        r = status;
    }
    return r;
}

static int b_read(int c, char **v) {
    int raw = 0, k = 1, silent = 0, nch = -1;
    const char *prompt = NULL;
    for (; k < c && v[k][0] == '-' && v[k][1]; k++) {
        for (char *p = v[k] + 1; *p; p++) {
            if (*p == 'r') raw = 1;
            else if (*p == 's') silent = 1;
            else if (*p == 'p' || *p == 'n' || *p == 't') {
                const char *a = p[1] ? p + 1 : ++k < c ? v[k] : "";
                if (*p == 'p') prompt = a;
                else if (*p == 'n') nch = atoi(a);
                break;
            }
        }
    }
    if (prompt && isatty(0)) { fputs(prompt, stderr); }
    struct termios t, o;
    if (silent && !tcgetattr(0, &o)) {
        t = o;
        t.c_lflag &= ~ECHO;
        tcsetattr(0, TCSANOW, &t);
    } else silent = 0;
    struct sb b = { 0 };
    put(&b, 0, 0);
    b.n = 0;
    char ch;
    int got = 0;
    ssize_t r = 1;
    while ((nch < 0 || (int)b.n < nch) && ((r = read(0, &ch, 1)) == 1 || (r < 0 && errno == EINTR && !got_sig))) {
        if (r < 0) continue;
        got = 1;
        if (ch == '\n') break;
        if (ch == '\\' && !raw) {
            if (read(0, &ch, 1) != 1) break;
            if (ch != '\n') put(&b, ch, Q_QUOTED);
            continue;
        }
        if (ch) put(&b, ch, Q_EXP);
    }
    if (r != 1) got = 0;
    if (silent) {
        tcsetattr(0, TCSANOW, &o);
        fputc('\n', stderr);
    }
    const char *ifs = vget("IFS");
    if (!ifs) ifs = " \t\n";
    size_t i = 0;
    while (i < b.n && b.q[i] == Q_EXP && strchr(ifs, b.s[i]) && isspace((uint8_t)b.s[i])) i++;
    if (k == c) {
        vset("REPLY", b.s, 0);
        return !got;
    }
    for (; k < c; k++) {
        size_t st = i, e;
        if (k == c - 1) {
            e = b.n;
            while (e > st && b.q[e - 1] == Q_EXP && strchr(ifs, b.s[e - 1]) && isspace((uint8_t)b.s[e - 1])) e--;
            i = b.n;
        } else {
            while (i < b.n && !(b.q[i] == Q_EXP && strchr(ifs, b.s[i]))) i++;
            e = i;
            while (i < b.n && b.q[i] == Q_EXP && strchr(ifs, b.s[i]) && isspace((uint8_t)b.s[i])) i++;
            if (i < b.n && b.q[i] == Q_EXP && strchr(ifs, b.s[i])) {
                i++;
                while (i < b.n && b.q[i] == Q_EXP && strchr(ifs, b.s[i]) && isspace((uint8_t)b.s[i])) i++;
            }
        }
        vset(v[k], astr(b.s + st, e - st), 0);
    }
    return !got;
}

// test, [ and [[
static char **tv;
static int tc, ti, terr, tdbl;
static int t_or(void);

static bool later(const struct stat *a, const struct stat *b) {  // a was changed after b
    return a->st_mtim.tv_sec > b->st_mtim.tv_sec ||
        (a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec > b->st_mtim.tv_nsec);
}

static int t_num(const char *a, const char *o, const char *b) {
    char *e;
    long x = strtol(a, &e, 10);
    if (*e || !*a) {
        err("test: %s: not a number", a);
        terr = 1;
        return 0;
    }
    long y = strtol(b, &e, 10);
    if (*e || !*b) {
        err("test: %s: not a number", b);
        terr = 1;
        return 0;
    }
    return !strcmp(o, "-eq") ? x == y
        : !strcmp(o, "-ne")  ? x != y
        : !strcmp(o, "-lt")  ? x < y
        : !strcmp(o, "-le")  ? x <= y
        : !strcmp(o, "-gt")  ? x > y
                             : x >= y;
}

static int t_prim(void) {
    if (ti >= tc) {
        terr = 1;
        return 0;
    }
    char *a = tv[ti];
    struct stat s, z;
    if (!strcmp(a, "!") && ti + 1 < tc) {
        ti++;
        return !t_prim();
    }
    if (tdbl && !strcmp(a, "\1(")) {
        ti++;
        int r = t_or();
        if (ti < tc && !strcmp(tv[ti], "\1)")) ti++;
        else terr = 1;
        return r;
    }
    if (ti + 2 < tc + 0 && ti + 1 < tc) {
        char *o = tv[ti + 1], *b = ti + 2 < tc ? tv[ti + 2] : NULL;
        if (b) {
            int r = -1;
            if (!strcmp(o, "=") || !strcmp(o, "==")) r = tdbl ? !fnmatch(b, a, 0) : !strcmp(a, b);
            else if (!strcmp(o, "!=")) r = tdbl ? !!fnmatch(b, a, 0) : !!strcmp(a, b);
            else if (!strcmp(o + (*o == 1), "<")) r = strcmp(a, b) < 0;
            else if (!strcmp(o + (*o == 1), ">")) r = strcmp(a, b) > 0;
            else if (tdbl && !strcmp(o, "=~")) {
                regex_t re;
                if (regcomp(&re, b, REG_EXTENDED | REG_NOSUB)) {
                    terr = 1;
                    return 0;
                }
                r = !regexec(&re, a, 0, NULL, 0);
                regfree(&re);
            } else if (!strcmp(o, "-eq") || !strcmp(o, "-ne") || !strcmp(o, "-lt") || !strcmp(o, "-le") ||
                !strcmp(o, "-gt") || !strcmp(o, "-ge"))
                r = t_num(a, o, b);
            else if (!strcmp(o, "-nt")) r = !stat(a, &s) && (stat(b, &z) || later(&s, &z));
            else if (!strcmp(o, "-ot")) r = !stat(b, &z) && (stat(a, &s) || later(&z, &s));
            else if (!strcmp(o, "-ef"))
                r = !stat(a, &s) && !stat(b, &z) && s.st_dev == z.st_dev && s.st_ino == z.st_ino;
            if (r >= 0) {
                ti += 3;
                return r;
            }
        }
    }
    if (!strcmp(a, "(")) {
        ti++;
        int r = t_or();
        if (ti < tc && !strcmp(tv[ti], ")")) ti++;
        else terr = 1;
        return r;
    }
    if (a[0] == '-' && a[1] && !a[2] && ti + 1 < tc && strchr("bcdefghknoprstuvwxzLSOGN", a[1])) {
        char *f = tv[ti + 1];
        ti += 2;
        switch (a[1]) {
        case 'n': return *f != 0;
        case 'z': return !*f;
        case 'e': return !stat(f, &s);
        case 'f': return !stat(f, &s) && S_ISREG(s.st_mode);
        case 'd': return !stat(f, &s) && S_ISDIR(s.st_mode);
        case 'h':
        case 'L': return !lstat(f, &s) && S_ISLNK(s.st_mode);
        case 'r': return !access(f, R_OK);
        case 'w': return !access(f, W_OK);
        case 'x': return !access(f, X_OK);
        case 's': return !stat(f, &s) && s.st_size > 0;
        case 'b': return !stat(f, &s) && S_ISBLK(s.st_mode);
        case 'c': return !stat(f, &s) && S_ISCHR(s.st_mode);
        case 'p': return !stat(f, &s) && S_ISFIFO(s.st_mode);
        case 'S': return !stat(f, &s) && S_ISSOCK(s.st_mode);
        case 't': return isatty(atoi(f));
        case 'u': return !stat(f, &s) && (s.st_mode & S_ISUID);
        case 'g': return !stat(f, &s) && (s.st_mode & S_ISGID);
        case 'v': return vget(f) != NULL;
        case 'O': return !stat(f, &s) && s.st_uid == geteuid();
        }
        return 0;
    }
    ti++;
    return *a != 0;
}

static int t_and(void) {
    int r = t_prim();
    while (ti < tc && !strcmp(tv[ti], tdbl ? "\1&&" : "-a")) {
        ti++;
        r &= t_prim();
    }
    return r;
}

static int t_or(void) {
    int r = t_and();
    while (ti < tc && !strcmp(tv[ti], tdbl ? "\1||" : "-o")) {
        ti++;
        r |= t_and();
    }
    return r;
}

static int b_test(int c, char **v) {
    tdbl = 0;
    if (*v[0] == '[') {
        if (strcmp(v[c - 1], "]")) {
            err("[: closing bracket missing");
            return 2;
        }
        c--;
    }
    tv = v + 1;
    tc = c - 1;
    ti = 0;
    terr = 0;
    if (!tc) return 1;
    if (tc == 1) return !*tv[0];
    int r = t_or();
    if (terr || ti < tc) {
        if (!terr) err("test: cannot understand '%s'", tv[ti]);
        return 2;
    }
    return !r;
}

static int run_cond(struct node *n) {  // [[ ... ]]: no splitting, patterns on the right of ==
    struct args a = { 0 };
    int pat = 0;
    push(&a, NULL);
    a.n = 0;
    for (struct word *w = n->words; w; w = w->next) {
        push(&a, *w->s == 1 ? w->s : pat ? pattern(w->s) : expand_str(w->s, 0));
        pat = !strcmp(w->s, "==") || !strcmp(w->s, "=") || !strcmp(w->s, "!=");
    }
    tdbl = 1;
    tv = a.v;
    tc = a.n;
    ti = 0;
    terr = 0;
    if (!tc) return 2;
    int r = t_or();
    if (terr || ti < tc) {
        err("[[: cannot understand the condition");
        return 2;
    }
    return !r;
}

static int sig_of(const char *s) {
    static const char *const n[] = { "EXIT", "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL", "USR1",
        "SEGV", "USR2", "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT", "STOP", "TSTP", "TTIN", "TTOU", "URG", "XCPU",
        "XFSZ", "VTALRM", "PROF", "WINCH", "IO", "PWR", "SYS" };
    if (isdigit((uint8_t)*s)) return atoi(s);
    if (!strncmp(s, "SIG", 3)) s += 3;
    for (int i = 0; i < 32; i++)
        if (!strcasecmp(s, n[i])) return i;
    return -1;
}

static void on_trap(int s) {
    pending[s] = 1;
    got_sig = 1;
}

static int b_trap(int c, char **v) {
    if (c == 1) {
        for (int i = 0; i < 65; i++)
            if (traps[i]) printf("trap -- '%s' %d\n", traps[i], i);
        return 0;
    }
    int k = 1;
    if (!strcmp(v[k], "--")) k++;
    char *act = c - k > 1 ? v[k++] : NULL;
    if (act && !strcmp(act, "-")) act = NULL;
    int r = 0;
    for (; k < c; k++) {
        int s = sig_of(v[k]);
        if (s < 0 || s > 64) {
            err("trap: %s: unknown signal", v[k]);
            r = 1;
            continue;
        }
        traps[s] = act ? strdup(act) : NULL;
        if (s && s != SIGKILL && s != SIGSTOP) {
            struct sigaction sa = { .sa_handler = !act
                    ? (interactive && (s == SIGINT || s == SIGTSTP || s == SIGTTOU || s == SIGTTIN || s == SIGQUIT)
                              ? SIG_IGN
                              : SIG_DFL)
                    : !*act ? SIG_IGN
                            : on_trap };
            sigaction(s, &sa, NULL);
        }
    }
    return r;
}

static struct job *job_arg(int c, char **v) {
    struct job *j = jobs, *l = NULL;
    if (c > 1) {
        int id = atoi(v[1] + (*v[1] == '%'));
        for (; j; j = j->next)
            if (j->id == id || (*v[1] != '%' && j->pgid == id)) return j;
        err("%s: %s: no such job", v[0], v[1]);
        return NULL;
    }
    for (; j; j = j->next) l = j;
    if (!l) err("%s: no jobs", v[0]);
    return l;
}

static int b_jobs(int c, char **v) {
    (void)c;
    (void)v;
    job_poll(0);
    for (struct job *j = jobs; j; j = j->next)
        printf("[%d]  %-10s %s\n", j->id, j->stopped ? "Stopped" : "Running", j->cmd);
    return 0;
}

static int b_fg(int c, char **v) {
    struct job *j = job_arg(c, v);
    if (!j) return 1;
    puts(j->cmd);
    fflush(stdout);
    j->stopped = 0;
    j->bg = 0;
    if (tty >= 0) tcsetpgrp(tty, j->pgid);
    kill(-j->pgid, SIGCONT);
    return job_wait(j);
}

static int b_bg(int c, char **v) {
    struct job *j = job_arg(c, v);
    if (!j) return 1;
    j->stopped = 0;
    j->bg = 1;
    kill(-j->pgid, SIGCONT);
    printf("[%d] %s &\n", j->id, j->cmd);
    return 0;
}

static int b_wait(int c, char **v) {
    int r = 0, st;
    if (c == 1) {
        while (jobs && !got_sig) {
            pid_t p = waitpid(-1, &st, 0);
            if (p < 0 && errno != EINTR) break;
            if (p > 0) { reaped(p, st); }
            job_poll(0);
        }
        return 0;
    }
    for (int k = 1; k < c; k++) {
        struct job *j = NULL;
        pid_t pid = atoi(v[k] + (*v[k] == '%'));
        for (j = jobs; j; j = j->next) {
            if (*v[k] == '%' ? j->id == pid : 0) break;
            int hit = 0;
            for (int i = 0; i < j->n; i++) hit |= j->pids[i] == pid || (j->pgid == pid);
            if (*v[k] != '%' && hit) break;
        }
        if (!j) {
            r = 127;
            continue;
        }
        while (!job_done(j)) {
            pid_t p = waitpid(-1, &st, 0);
            if (p < 0) {
                if (errno == EINTR && !got_sig) continue;
                break;
            }
            reaped(p, st);
        }
        r = code(j->n ? j->st[j->n - 1] : 0);
        if (job_done(j)) job_free(j);
    }
    return r;
}

static int b_kill(int c, char **v) {
    int s = SIGTERM, k = 1, r = 0;
    if (k < c && !strcmp(v[k], "-l")) {
        puts(
            "HUP INT QUIT ILL TRAP ABRT BUS FPE KILL USR1 SEGV USR2 PIPE ALRM TERM STKFLT CHLD CONT STOP TSTP TTIN TTOU");
        return 0;
    }
    if (k < c && !strcmp(v[k], "-s") && k + 1 < c) {
        s = sig_of(v[k + 1]);
        k += 2;
    } else if (k < c && v[k][0] == '-' && v[k][1] && strcmp(v[k], "--")) s = sig_of(v[k++] + 1);
    if (k < c && !strcmp(v[k], "--")) k++;
    if (s < 0 || k >= c) {
        err("kill: usage: kill [-SIGNAL] PID | %%JOB ...");
        return 2;
    }
    for (; k < c; k++) {
        pid_t p = atoi(v[k]);
        if (*v[k] == '%') {
            char *av[2] = { "kill", v[k] };
            struct job *j = job_arg(2, av);
            if (!j) {
                r = 1;
                continue;
            }
            p = -j->pgid;
            if (j->stopped && s != SIGSTOP) kill(p, SIGCONT);
        }
        if (kill(p, s)) {
            err("kill: %s: %s", v[k], strerror(errno));
            r = 1;
        }
    }
    return r;
}

static int b_alias(int c, char **v) {
    if (c == 1) {
        for (struct alias *a = aliases; a; a = a->next) printf("alias %s='%s'\n", a->name, a->val);
        return 0;
    }
    int r = 0;
    for (int k = 1; k < c; k++) {
        char *e = strchr(v[k], '=');
        if (!e) {
            struct alias *a = afind(v[k]);
            if (a) printf("alias %s='%s'\n", a->name, a->val);
            else r = 1;
            continue;
        }
        char *n = astr(v[k], e - v[k]);
        struct alias *a = afind(n);
        if (!a) {
            a = calloc(1, sizeof(*a));
            a->name = strdup(n);
            a->next = aliases;
            aliases = a;
        }
        a->val = strdup(e + 1);
    }
    return r;
}

static int b_unalias(int c, char **v) {
    for (int k = 1; k < c; k++) {
        if (!strcmp(v[k], "-a")) {
            aliases = NULL;
            continue;
        }
        struct alias **p = &aliases;
        while (*p && strcmp((*p)->name, v[k])) p = &(*p)->next;
        if (*p) *p = (*p)->next;
    }
    return 0;
}

static int b_umask(int c, char **v) {
    mode_t m = umask(0);
    umask(m);
    if (c > 1) umask(strtol(v[1], NULL, 8));
    else printf("%04o\n", m);
    return 0;
}

static int describe(const char *n, int terse) {
    struct alias *a = afind(n);
    struct func *f = ffind(n);
    static const char *const kws[] = { "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done",
        "case", "esac", "in", "{", "}", "!", "function" };
    if (a) {
        printf(terse ? "alias %s='%s'\n" : "%s is an alias for %s\n", n, a->val);
        return 0;
    }
    for (size_t i = 0; i < sizeof(kws) / sizeof(*kws); i++)
        if (!strcmp(kws[i], n)) {
            printf(terse ? "%s\n" : "%s is a keyword of the shell\n", n);
            return 0;
        }
    if (f) {
        printf(terse ? "%s\n" : "%s is a function\n", n);
        return 0;
    }
    if (bfind(n)) {
        printf(terse ? "%s\n" : "%s is built into the shell\n", n);
        return 0;
    }
    char *p = find_cmd(n);
    if (p) {
        if (terse) puts(p);
        else printf("%s is %s\n", n, p);
        return 0;
    }
    if (!terse) err("%s: not found", n);
    return 1;
}

static int b_type(int c, char **v) {
    int r = 0;
    for (int k = 1; k < c; k++) r |= describe(v[k], 0);
    return r;
}

static int b_command(int c, char **v) {
    int k = 1;
    if (k < c && (!strcmp(v[k], "-v") || !strcmp(v[k], "-V"))) {
        int t = v[k][1] == 'v', r = 0;
        for (k++; k < c; k++) r |= describe(v[k], t);
        return r;
    }
    if (k < c && !strcmp(v[k], "-p")) k++;
    if (k >= c) return 0;
    const struct builtin *b = bfind(v[k]);
    if (b) return b->fn(c - k, v + k);
    pid_t p = forked(0, 1);
    if (!p) exec_cmd(v + k);
    struct job *j = job_new(p, v[k]);
    j->pids[j->n++] = p;
    return job_wait(j);
}

static int b_getopts(int c, char **v) {
    static int sub = 1, last;
    if (c < 3) return 2;
    const char *s = vget("OPTIND");
    int ind = s ? atoi(s) : 1;
    char b[24], o[2] = "?";
    char **a = c > 3 ? v + 3 : param;
    int n = c > 3 ? c - 3 : nparam;
    if (ind != last) sub = 1;
    if (ind < 1) ind = 1;
    if (ind > n || a[ind - 1][0] != '-' || !a[ind - 1][1]) {
        vset(v[2], "?", 0);
        return 1;
    }
    if (!strcmp(a[ind - 1], "--")) {
        sprintf(b, "%d", ind + 1);
        vset("OPTIND", b, 0);
        return 1;
    }
    char ch = a[ind - 1][sub++];
    const char *sp = v[1], *f = ch == ':' ? NULL : strchr(sp + (*sp == ':'), ch);
    o[0] = f ? ch : '?';
    int r = 0;
    vunset("OPTARG");
    if (!f) {
        if (*sp == ':') vset("OPTARG", (char[]){ ch, 0 }, 0);
        else err("illegal option -- %c", ch);
    } else if (f[1] == ':') {
        if (a[ind - 1][sub]) vset("OPTARG", a[ind - 1] + sub, 0);
        else if (ind < n) vset("OPTARG", a[ind++], 0);
        else {
            if (*sp == ':') {
                o[0] = ':';
                vset("OPTARG", (char[]){ ch, 0 }, 0);
            } else {
                o[0] = '?';
                err("option requires an argument -- %c", ch);
            }
        }
        ind++;
        sub = 1;
    }
    if (!f || f[1] != ':')
        if (!a[ind - 1][sub]) {
            ind++;
            sub = 1;
        }
    last = ind;
    sprintf(b, "%d", ind);
    vset("OPTIND", b, 0);
    vset(v[2], o, 0);
    return r;
}

static int b_times(int c, char **v) {
    (void)c;
    (void)v;
    struct tms t;
    times(&t);
    long h = sysconf(_SC_CLK_TCK);
    printf("%ldm%.2fs %ldm%.2fs\n%ldm%.2fs %ldm%.2fs\n", t.tms_utime / h / 60, (double)(t.tms_utime % (60 * h)) / h,
        t.tms_stime / h / 60, (double)(t.tms_stime % (60 * h)) / h, t.tms_cutime / h / 60,
        (double)(t.tms_cutime % (60 * h)) / h, t.tms_cstime / h / 60, (double)(t.tms_cstime % (60 * h)) / h);
    return 0;
}

static int b_ulimit(int c, char **v) {
    struct rlimit r;
    int res = RLIMIT_NOFILE, k = 1;
    if (k < c && v[k][0] == '-') {
        char o = v[k][strlen(v[k]) - 1];
        res = o == 's' ? RLIMIT_STACK
            : o == 'c' ? RLIMIT_CORE
            : o == 'v' ? RLIMIT_AS
            : o == 'u' ? RLIMIT_NPROC
            : o == 't' ? RLIMIT_CPU
            : o == 'f' ? RLIMIT_FSIZE
                       : RLIMIT_NOFILE;
        k++;
    }
    long unit = res == RLIMIT_STACK || res == RLIMIT_AS ? 1024 : 1;
    getrlimit(res, &r);
    if (k < c) {
        r.rlim_cur = !strcmp(v[k], "unlimited") ? RLIM_INFINITY : (rlim_t)atol(v[k]) * unit;
        if (setrlimit(res, &r)) {
            err("ulimit: %s", strerror(errno));
            return 1;
        }
        return 0;
    }
    if (r.rlim_cur == RLIM_INFINITY) puts("unlimited");
    else printf("%ld\n", (long)(r.rlim_cur / unit));
    return 0;
}

static int b_history(int c, char **v);
static int b_help(int c, char **v);
static const struct builtin builtins[] = { { ":", b_true, 1 }, { "true", b_true, 0 }, { "false", b_false, 0 },
    { "cd", b_cd, 0 }, { "pwd", b_pwd, 0 }, { "echo", b_echo, 0 }, { "printf", b_printf, 0 }, { "export", b_export, 1 },
    { "readonly", b_export, 1 }, { "local", b_local, 0 }, { "unset", b_unset, 1 }, { "set", b_set, 1 },
    { "shift", b_shift, 1 }, { "exit", b_exit, 1 }, { "return", b_return, 1 }, { "break", b_break, 1 },
    { "continue", b_break, 1 }, { "eval", b_eval, 1 }, { ".", b_source, 1 }, { "source", b_source, 0 },
    { "read", b_read, 0 }, { "test", b_test, 0 }, { "[", b_test, 0 }, { "trap", b_trap, 1 }, { "jobs", b_jobs, 0 },
    { "fg", b_fg, 0 }, { "bg", b_bg, 0 }, { "wait", b_wait, 0 }, { "kill", b_kill, 0 }, { "alias", b_alias, 0 },
    { "unalias", b_unalias, 0 }, { "umask", b_umask, 0 }, { "type", b_type, 0 }, { "command", b_command, 0 },
    { "getopts", b_getopts, 0 }, { "times", b_times, 1 }, { "ulimit", b_ulimit, 0 }, { "history", b_history, 0 },
    { "help", b_help, 0 }, { "hash", b_true, 0 } };

static const struct builtin *bfind(const char *n) {
    for (size_t i = 0; i < sizeof(builtins) / sizeof(*builtins); i++)
        if (!strcmp(builtins[i].name, n)) return &builtins[i];
    return NULL;
}

static int b_help(int c, char **v) {
    (void)c;
    (void)v;
    puts("Built into the shell:");
    int col = 0;
    for (size_t i = 0; i < sizeof(builtins) / sizeof(*builtins); i++) {
        col += printf("  %-10s", builtins[i].name);
        if (col > 66) {
            putchar('\n');
            col = 0;
        }
    }
    puts("\n\nPrograms are in /bin; type a name and press Tab to see what fits. 'help' of a program: NAME --help");
    return 0;
}

// ---- line editor --------------------------------------------------------------------------------
#define HMAX 2000
static char *hist[HMAX];
static int nhist, hist_loaded;
static char hist_path[PATH_MAX];

static void hist_add(const char *s) {
    if (!*s || *s == ' ' || (nhist && !strcmp(hist[nhist - 1], s))) return;
    if (nhist == HMAX) {
        free(hist[0]);
        memmove(hist, hist + 1, (HMAX - 1) * sizeof(*hist));
        nhist--;
    }
    hist[nhist++] = strdup(s);
}

static void hist_load(void) {
    const char *h = vget("HOME");
    snprintf(hist_path, sizeof(hist_path), "%s/.vsh_history", h ? h : "/root");
    FILE *f = fopen(hist_path, "r");
    char *l = NULL;
    size_t c = 0;
    ssize_t n;
    if (f) {
        while ((n = getline(&l, &c, f)) > 0) {
            if (l[n - 1] == '\n') l[n - 1] = 0;
            hist_add(l);
        }
        fclose(f);
        free(l);
    }
    hist_loaded = nhist;
}

void history_save(void) {
    if (!interactive || nhist <= 0) return;
    int f = open(hist_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (f < 0) return;
    for (int i = nhist > 1000 ? nhist - 1000 : 0; i < nhist; i++) dprintf(f, "%s\n", hist[i]);
    close(f);
}

static int b_history(int c, char **v) {
    if (c > 1 && !strcmp(v[1], "-c")) {
        nhist = 0;
        history_save();
        return 0;
    }
    for (int i = 0; i < nhist; i++) printf("%5d  %s\n", i + 1, hist[i]);
    return 0;
}

static char ed[8192];
static int en, ec, drawn_rows, drawn_at;
static const char *eprompt;

static int width(void) {
    struct winsize w;
    return !ioctl(tty, TIOCGWINSZ, &w) && w.ws_col ? w.ws_col : 80;
}

static int cols_of(const char *s, int n) {
    int w = 0, e = 0;
    for (int i = 0; i < n && s[i]; i++) {
        if (s[i] == 27) e = 1;
        else if (e) {
            if (isalpha((uint8_t)s[i])) e = 0;
        } else if ((s[i] & 0xC0) != 0x80) w++;
    }
    return w;
}

static const char *suggestion(void) {
    if (!en || ec != en) return NULL;
    for (int i = nhist - 1; i >= 0; i--)
        if (!strncmp(hist[i], ed, en) && hist[i][en]) return hist[i] + en;
    return NULL;
}

static void redraw(int final) {
    struct sb o = { 0 };
    put(&o, 0, 0);
    o.n = 0;
    char t[64];
    int W = width();
    if (drawn_at) {
        sprintf(t, "\033[%dA", drawn_at);
        puts_(&o, t, 0);
    }
    puts_(&o, "\r\033[J", 0);
    puts_(&o, eprompt, 0);
    size_t w0 = strspn(ed, " "), w1 = w0 + strcspn(ed + w0, " |;&<>()");
    int known = 1;
    if (w1 > w0) {
        char *n = astr(ed + w0, w1 - w0);
        known = strpbrk(n, "$'\"\\=~") || bfind(n) || ffind(n) || afind(n) || find_cmd(n) ||
            strstr("if then else elif fi for while until do done case esac { } ! function", n);
    }
    // colours: the command, strings, variables
    char q = 0;
    int color = 0;
    for (int i = 0; i < en; i++) {
        char c = ed[i];
        int k = i < (int)w1 ? (known ? 32 : 31) : q ? 33 : c == '$' ? 36 : strchr("|&;<>", c) ? 35 : 0;
        if (!q && (c == '\'' || c == '"')) {
            q = c;
            k = 33;
        } else if (q && c == q) {
            q = 0;
            k = 33;
        }
        if (k != color) {
            sprintf(t, "\033[%dm", k);
            puts_(&o, t, 0);
            color = k;
        }
        put(&o, c == '\n' ? ' ' : c, 0);
    }
    if (color) puts_(&o, "\033[0m", 0);
    const char *s = final ? NULL : suggestion();
    int pl = cols_of(eprompt, 1 << 20), tot = pl + cols_of(ed, en), cur = pl + cols_of(ed, ec), all = tot;
    if (s) {
        int room = W - 1 - tot % W;
        char *cut = astr(s, strlen(s));
        int k = 0, w = 0;
        while (cut[k] && w < room) {
            k++;
            while ((cut[k] & 0xC0) == 0x80) k++;
            w++;
        }
        cut[k] = 0;
        puts_(&o, "\033[90m", 0);
        puts_(&o, cut, 0);
        puts_(&o, "\033[0m", 0);
        all += w;
    }
    if (all && all % W == 0) puts_(&o, "\r\n", 0);
    int up = all / W - cur / W;
    if (up > 0) {
        sprintf(t, "\033[%dA", up);
        puts_(&o, t, 0);
    }
    sprintf(t, "\r");
    puts_(&o, t, 0);
    if (cur % W) {
        sprintf(t, "\033[%dC", cur % W);
        puts_(&o, t, 0);
    }
    drawn_rows = all / W;
    drawn_at = cur / W;
    write(1, o.s, o.n);
}

static void ins(const char *s, int n) {
    if (en + n >= (int)sizeof(ed) - 1) return;
    memmove(ed + ec + n, ed + ec, en - ec + 1);
    memcpy(ed + ec, s, n);
    en += n;
    ec += n;
}

static void del(int from, int to) {
    memmove(ed + from, ed + to, en - to + 1);
    en -= to - from;
    ec = from;
}

static int left(int p) {
    if (p > 0) do
            p--;
        while (p > 0 && (ed[p] & 0xC0) == 0x80);
    return p;
}

static int right(int p) {
    if (p < en) do
            p++;
        while (p < en && (ed[p] & 0xC0) == 0x80);
    return p;
}

static int wleft(int p) {
    while (p > 0 && !isalnum((uint8_t)ed[p - 1])) p--;
    while (p > 0 && isalnum((uint8_t)ed[p - 1])) p--;
    return p;
}

static int wright(int p) {
    while (p < en && !isalnum((uint8_t)ed[p])) p++;
    while (p < en && isalnum((uint8_t)ed[p])) p++;
    return p;
}

static int cmps(const void *a, const void *b) { return strcmp(*(char **)a, *(char **)b); }

static void complete(int list_all) {
    int st = ec;
    while (st > 0 && (!strchr(" |;&<>()=:\"'", ed[st - 1]) || (st > 1 && ed[st - 2] == '\\'))) st--;
    int cmd = 1;
    for (int i = st - 1; i >= 0; i--)
        if (ed[i] != ' ') {
            cmd = strchr("|;&(", ed[i]) != NULL;
            break;
        }
    char *w = astr(ed + st, ec - st), *raw = al(strlen(w) + 1), *p = raw;
    for (char *x = w; *x; x++) {
        if (*x == '\\' && x[1]) x++;
        *p++ = *x;
    }
    char **m = al(4096 * sizeof(char *));
    int n = 0;
    char *sl = strrchr(raw, '/');
    const char *base = sl ? sl + 1 : raw;
    size_t bl = strlen(base);
    if (*raw == '$') {
        for (int h = 0; h < 256; h++)
            for (struct var *v = vars[h]; v; v = v->next)
                if (!v->unset && !strncmp(v->name, raw + 1, strlen(raw) - 1) && n < 4000) {
                    char *t = al(strlen(v->name) + 2);
                    sprintf(t, "$%s", v->name);
                    m[n++] = t;
                }
        base = raw;
        bl = strlen(raw);
    } else if (cmd && !sl) {
        for (size_t i = 0; i < sizeof(builtins) / sizeof(*builtins); i++)
            if (!strncmp(builtins[i].name, raw, bl) && isalpha((uint8_t)*builtins[i].name))
                m[n++] = (char *)builtins[i].name;
        for (struct func *f = funcs; f; f = f->next)
            if (!strncmp(f->name, raw, bl)) m[n++] = f->name;
        for (struct alias *a = aliases; a; a = a->next)
            if (!strncmp(a->name, raw, bl)) m[n++] = a->name;
        const char *pa = vget("PATH");
        while (pa && *pa) {
            size_t l = strcspn(pa, ":");
            DIR *d = opendir(astr(pa, l));
            struct dirent *e;
            while (d && (e = readdir(d)))
                if (*e->d_name != '.' && !strncmp(e->d_name, raw, bl) && n < 4000)
                    m[n++] = astr(e->d_name, strlen(e->d_name));
            if (d) closedir(d);
            pa += l;
            if (*pa) pa++;
        }
    } else {
        char *dir = sl ? astr(raw, sl - raw + 1) : ".";
        if (*dir == '~') {
            const char *h = vget("HOME");
            char *t = al(strlen(dir) + strlen(h ? h : "") + 1);
            sprintf(t, "%s%s", h ? h : "", dir + 1);
            dir = t;
        }
        DIR *d = opendir(dir);
        struct dirent *e;
        int only_dirs = !strncmp(ed + strspn(ed, " "), "cd ", 3);
        while (d && (e = readdir(d))) {
            if (strncmp(e->d_name, base, bl) || (!bl && *e->d_name == '.') || !strcmp(e->d_name, ".") ||
                !strcmp(e->d_name, "..") || n >= 4000)
                continue;
            char *f = al(strlen(dir) + strlen(e->d_name) + 3);
            sprintf(f, "%s/%s", dir, e->d_name);
            struct stat s;
            int isd = !stat(f, &s) && S_ISDIR(s.st_mode);
            if (only_dirs && !isd) continue;
            char *t = al(strlen(e->d_name) + 2);
            sprintf(t, "%s%s", e->d_name, isd ? "/" : "");
            m[n++] = t;
        }
        if (d) closedir(d);
    }
    if (!n) {
        write(1, "\a", 1);
        return;
    }
    qsort(m, n, sizeof(*m), cmps);
    int u = 1;
    for (int i = 1; i < n; i++)
        if (strcmp(m[i], m[u - 1])) m[u++] = m[i];
    n = u;
    size_t common = strlen(m[0]);
    for (int i = 1; i < n; i++) {
        size_t k = 0;
        while (k < common && m[i][k] == m[0][k]) k++;
        common = k;
    }
    if (common > bl || n == 1) {
        char *o = al(common * 2 + 2), *q = o;
        for (size_t i = bl; i < common; i++) {
            if (strchr(" '\"\\$&|;()<>*?`#", m[0][i]) && *raw != '$') *q++ = '\\';
            *q++ = m[0][i];
        }
        if (n == 1 && (!common || m[0][common - 1] != '/')) *q++ = ' ';
        ins(o, q - o);
        return;
    }
    if (!list_all) {
        write(1, "\a", 1);
        return;
    }
    int mx = 0, W = width();
    for (int i = 0; i < n; i++) {
        int l = cols_of(m[i], 9999);
        if (l > mx) mx = l;
    }
    int per = W / (mx + 2);
    if (per < 1) per = 1;
    int rows = (n + per - 1) / per;
    ec = en;
    redraw(1);
    printf("\r\n");
    if (rows > 60) printf("%d possibilities\r\n", n);
    else
        for (int r = 0; r < rows; r++) {
            for (int c = 0; c < per && r + c * rows < n; c++) printf("%-*s", mx + 2, m[r + c * rows]);
            printf("\r\n");
        }
    fflush(stdout);
    drawn_at = 0;
}

static int getch(void) {
    unsigned char c;
    ssize_t r;
    do {
        r = read(0, &c, 1);
        if (r < 0 && errno == EINTR && got_sig) return -2;
    } while (r < 0 && errno == EINTR);
    return r == 1 ? c : -1;
}

static char *read_line(const char *prompt) {  // NULL at end of input, "\3" after Ctrl-C
    struct termios raw = tty_mode;
    raw.c_iflag &= ~(ICRNL | IXON | BRKINT | INPCK | ISTRIP);
    raw.c_lflag &= ~(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(tty, TCSADRAIN, &raw);
    en = ec = 0;
    *ed = 0;
    eprompt = prompt;
    drawn_at = 0;
    int h = nhist, tabs = 0, done = 0;
    char *keep = NULL, *kill_ = NULL;
    char *res = ed;
    write(1, "\033[?2004h", 8);
    redraw(0);
    while (!done) {
        struct mark m = mark();
        int c = getch(), tab = 0;
        char u[8];
        if (c == -1) {
            res = NULL;
            break;
        }
        if (c == -2) { continue; }
        switch (c) {
        case 1: ec = 0; break;
        case 5:
            if (ec == en) goto accept;
            ec = en;
            break;
        case 2: ec = left(ec); break;
        case 6:
            if (ec == en) goto accept;
            ec = right(ec);
            break;
        case 3:
            ec = en;
            redraw(1);
            write(1, "^C\r\n", 4);
            res = "\3";
            done = 1;
            continue;
        case 4:
            if (!en) {
                res = NULL;
                done = 1;
                continue;
            }
            if (ec < en) del(ec, right(ec));
            break;
        case 127:
        case 8:
            if (ec) del(left(ec), ec);
            break;
        case 11:
            free(kill_);
            kill_ = strdup(ed + ec);
            en = ec;
            ed[en] = 0;
            break;
        case 21:
            free(kill_);
            kill_ = strndup(ed, ec);
            del(0, ec);
            break;
        case 25:
            if (kill_) ins(kill_, strlen(kill_));
            break;
        case 23: {
            int p = ec;
            while (p > 0 && ed[p - 1] == ' ') p--;
            while (p > 0 && ed[p - 1] != ' ') p--;
            free(kill_);
            kill_ = strndup(ed + p, ec - p);
            del(p, ec);
            break;
        }
        case 12:
            write(1, "\033[H\033[2J", 7);
            drawn_at = 0;
            break;
        case 13:
        case 10: done = 1; continue;
        case 9:
            tab = 1;
            complete(tabs);
            break;
        case 16: goto up;
        case 14: goto down;
        case 18: {  // search backwards
            char q[128] = "";
            int qn = 0, at = nhist;
            for (;;) {
                char p[200];
                snprintf(p, sizeof(p), "\033[36msearch\033[0m '%s': ", q);
                const char *o = eprompt;
                eprompt = p;
                redraw(0);
                eprompt = o;
                int k = getch();
                if (k == 18) {
                    for (int i = at - 1; i >= 0; i--)
                        if (strstr(hist[i], q)) {
                            at = i;
                            break;
                        }
                } else if (k == 127 || k == 8) {
                    if (qn) q[--qn] = 0;
                    at = nhist;
                } else if (k >= 32 && qn < 120) {
                    q[qn++] = k;
                    q[qn] = 0;
                    at = nhist;
                } else {
                    if (k == 13) done = 1;
                    if (k == 3) {
                        en = ec = 0;
                        *ed = 0;
                    }
                    break;
                }
                if (k != 18)
                    for (int i = nhist - 1; i >= 0; i--)
                        if (strstr(hist[i], q)) {
                            at = i;
                            break;
                        }
                if (at < nhist && *q) {
                    snprintf(ed, sizeof(ed), "%s", hist[at]);
                    en = ec = strlen(ed);
                }
            }
            if (done) continue;
            break;
        }
        case 27: {
            int a = getch();
            if (a == 'b') {
                ec = wleft(ec);
                break;
            }
            if (a == 'f') {
                ec = wright(ec);
                break;
            }
            if (a == 'd') {
                del(ec, wright(ec));
                break;
            }
            if (a == 127) {
                del(wleft(ec), ec);
                break;
            }
            if (a != '[' && a != 'O') break;
            int n1 = 0, n2 = 0, k = getch();
            while (isdigit(k)) {
                n1 = n1 * 10 + k - '0';
                k = getch();
            }
            if (k == ';') {
                k = getch();
                while (isdigit(k)) {
                    n2 = n2 * 10 + k - '0';
                    k = getch();
                }
            }
            if (k == 'A') {
            up:
                if (h == nhist) {
                    free(keep);
                    keep = strndup(ed, en);
                }
                int i = h - 1;
                size_t kl = strlen(keep ? keep : "");
                while (i >= 0 && strncmp(hist[i], keep ? keep : "", kl)) i--;
                if (i >= 0) {
                    h = i;
                    snprintf(ed, sizeof(ed), "%s", hist[h]);
                    en = ec = strlen(ed);
                }
            } else if (k == 'B') {
            down:;
                int i = h + 1;
                size_t kl = strlen(keep ? keep : "");
                while (i < nhist && strncmp(hist[i], keep ? keep : "", kl)) i++;
                if (h < nhist) {
                    h = i;
                    snprintf(ed, sizeof(ed), "%s", h < nhist ? hist[h] : keep ? keep : "");
                    en = ec = strlen(ed);
                }
            } else if (k == 'C') {
                if (ec == en) {
                accept:;
                    const char *s = suggestion();
                    if (s) {
                        char *t = astr(s, strlen(s));
                        ins(t, strlen(t));
                    }
                } else ec = n2 == 5 ? wright(ec) : right(ec);
            } else if (k == 'D') ec = n2 == 5 ? wleft(ec) : left(ec);
            else if (k == 'H' || (k == '~' && (n1 == 1 || n1 == 7))) ec = 0;
            else if (k == 'F' || (k == '~' && (n1 == 4 || n1 == 8))) {
                if (ec == en) goto accept;
                ec = en;
            } else if (k == '~' && n1 == 3) {
                if (ec < en) del(ec, right(ec));
            } else if (k == '~' && n1 == 200) {  // pasted text is never run by itself
                char last[6] = "";
                for (;;) {
                    int x = getch();
                    if (x < 0) break;
                    memmove(last, last + 1, 5);
                    last[5] = x;
                    if (!memcmp(last, "\033[201~", 6)) {
                        del(ec - 5, ec);
                        break;
                    }
                    char y = x == 13 ? '\n' : x;
                    ins(&y, 1);
                }
            }
            break;
        }
        default:
            if (c >= 32) {
                u[0] = c;
                int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                for (int i = 1; i < n; i++) u[i] = getch();
                ins(u, n);
                h = nhist;
            }
        }
        tabs = tab;
        redraw(0);
        release(m);
    }
    if (res && res != ed) {
    } else if (res) {
        ec = en;
        redraw(1);
        write(1, "\r\n", 2);
    }
    write(1, "\033[?2004l", 8);
    tcsetattr(tty, TCSADRAIN, &tty_mode);
    free(keep);
    free(kill_);
    return res;
}

static char *prompt(void) {
    const char *ps = vget("PS1"), *h = vget("HOME"), *u = vget("USER");
    static char b[1024];
    char cwd[512], host[64] = "vectra";
    if (ps && *ps) {
        snprintf(b, sizeof(b), "%s", expand_str(ps, 1));
        return b;
    }
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "?");
    size_t l = h ? strlen(h) : 0;
    char *d = cwd;
    if (l > 1 && !strncmp(cwd, h, l) && (!cwd[l] || cwd[l] == '/')) {
        d = cwd + l - 1;
        *d = '~';
    }
    gethostname(host, sizeof(host));
    int root = !geteuid();
    snprintf(b, sizeof(b), "\033[1;%dm%s\033[0;90m@%s\033[0m \033[1;34m%s\033[0m \033[%dm%s\033[0m ", root ? 31 : 35,
        u ? u
            : root ? "root"
                   : "user",
        host, d, status ? 31 : 32, root ? "#" : "\u276f");
    return b;
}

static void on_int(int s) { (void)s; }

int main(int argc, char **argv) {
    extern char **environ;
    argv0 = argv;
    shpid = getpid();
    srand(shpid ^ time(NULL));
    int login = argv[0][0] == '-', k = 1;
    char *cmd = NULL, b[PATH_MAX];
    int force_i = 0, from_stdin = 0;
    for (char **e = environ; *e; e++) {
        char *q = strchr(*e, '=');
        if (q && isname(*e, q - *e)) {
            struct var *v = calloc(1, sizeof(*v));
            v->name = strndup(*e, q - *e);
            v->val = strdup(q + 1);
            v->exported = 1;
            v->next = vars[hash(v->name)];
            vars[hash(v->name)] = v;
        }
    }
    vset("IFS", " \t\n", 0);
    vset("OPTIND", "1", 0);
    if (!vget("PATH")) vset("PATH", "/bin:/usr/bin", 1);
    if (getcwd(b, sizeof(b))) vset("PWD", b, 1);
    sprintf(b, "%d", getppid());
    vset("PPID", b, 0);
    for (; k < argc && (argv[k][0] == '-' || argv[k][0] == '+') && argv[k][1]; k++) {
        if (!strcmp(argv[k], "--")) {
            k++;
            break;
        }
        if (!strcmp(argv[k], "--login")) {
            login = 1;
            continue;
        }
        if (!strcmp(argv[k], "--version")) {
            puts("vsh 1.0 (VectraOS)");
            return 0;
        }
        int want_cmd = 0, o = 0;
        for (char *p = argv[k] + 1; *p; p++)
            if (*p == 'c') want_cmd = 1;
            else if (*p == 'i') force_i = 1;
            else if (*p == 'l') login = 1;
            else if (*p == 's') from_stdin = 1;
            else if (*p == 'o') o = 1;
            else set_opt(*p, argv[k][0] == '-');
        if (o && k + 1 < argc) {
            char *sv[] = { "set", argv[k][0] == '-' ? "-o" : "+o", argv[++k], NULL };
            b_set(3, sv);
        }
        if (want_cmd) {
            if (k + 1 >= argc) {
                err("-c needs a command");
                return 2;
            }
            cmd = argv[++k];
            k++;
            break;
        }
    }
    if (cmd) {
        if (k < argc) {
            argv0 = argv + k;
            k++;
        }
        param = argv + (k < argc ? k : argc);
        nparam = argc - k > 0 ? argc - k : 0;
        if (login) run_file("/etc/profile");
        int r = run_string(cmd, 1);
        leave(jump == J_RETURN ? status : r);
    }
    if (k < argc && !from_stdin) {
        argv0 = argv + k;
        shname = argv[k];
        param = argv + k + 1;
        nparam = argc - k - 1;
        int r = run_file(argv[k]);
        leave(jump == J_RETURN ? status : r);
    }
    param = argv + k;
    nparam = argc - k;
    interactive = force_i || (isatty(0) && isatty(2));
    if (!interactive) {
        size_t n = 0, cap = 65536;
        char *t = malloc(cap);
        ssize_t r;
        while ((r = read(0, t + n, cap - n - 1)) > 0) {
            n += r;
            if (cap - n < 2) t = realloc(t, cap *= 2);
        }
        t[n] = 0;
        int rc = run_string(t, 1);
        leave(rc);
    }
    if (login) {
        if (!access("/etc/profile", R_OK)) run_file("/etc/profile");
        const char *h = vget("HOME");
        snprintf(b, sizeof(b), "%s/.profile", h ? h : "");
        if (!access(b, R_OK)) run_file(b);
    }
    tty = fcntl(0, F_DUPFD_CLOEXEC, 200);
    if (tty < 0) tty = 0;
    tcgetattr(tty, &tty_mode);
    tty_mode.c_iflag |= ICRNL;
    tty_mode.c_oflag |= OPOST | ONLCR;
    tty_mode.c_lflag |= ICANON | ECHO | ECHOE | ISIG | IEXTEN;
    int sigs[] = { SIGTSTP, SIGTTIN, SIGTTOU, SIGQUIT, SIGTERM };
    for (int i = 0; i < 5; i++) signal(sigs[i], SIG_IGN);
    struct sigaction sa = { .sa_handler = on_int };
    sigaction(SIGINT, &sa, NULL);
    if (getpgrp() != getpid() && getsid(0) != getpid()) setpgid(0, 0);
    tcsetpgrp(tty, getpgrp());
    hist_load();
    char *av[] = { "alias", "ls=ls --color", "ll=ls -l --color", "la=ls -la --color", "..=cd ..", "grep=grep --color",
        NULL };
    b_alias(6, av);
    const char *h = vget("HOME"), *pa = vget("PATH");
    snprintf(b, sizeof(b), "%s/bin", h ? h : "");
    if (h && *h && pa && !strstr(pa, b) && !access(b, X_OK)) {  // programs of the user
        char *both = al(strlen(pa) + strlen(b) + 2);
        sprintf(both, "%s:%s", pa, b);
        vset("PATH", both, 1);
    }
    snprintf(b, sizeof(b), "%s/.vshrc", h ? h : "");
    if (!access(b, R_OK)) run_file(b);
    char *buf = NULL;
    int st0;
    if ((st0 = sigsetjmp(top, 1))) {
        jump = J_NONE;
        undo_redirs(0);
        loop_depth = flevel = no_errexit = 0;
        free(buf);
        buf = NULL;
    }
    top_ok = 1;
    int eofs = 0;
    for (;;) {
        struct mark m = mark();
        job_poll(1);
        check_traps();
        tcsetpgrp(tty, getpgrp());
        char *l = read_line(buf ? "\033[90m\u2026\033[0m " : prompt());
        if (!l) {
            if (buf) {
                free(buf);
                buf = NULL;
                continue;
            }
            int stopped = 0;
            for (struct job *j = jobs; j; j = j->next) stopped |= j->stopped;
            if (stopped && !eofs++) {
                fprintf(stderr, "\nThere are stopped jobs.\n");
                continue;
            }
            write(1, "\r\n", 2);
            leave(status);
        }
        eofs = 0;
        if (*l == 3) {
            free(buf);
            buf = NULL;
            status = 130;
            release(m);
            continue;
        }
        size_t ol = buf ? strlen(buf) : 0, nl = strlen(l);
        char *nb = malloc(ol + nl + 2);
        memcpy(nb, buf ? buf : "", ol);
        memcpy(nb + ol, l, nl);
        strcpy(nb + ol + nl, "\n");
        free(buf);
        buf = nb;
        // needs another line
        int r = run_string(buf, 0);
        if (r == -2) {
            release(m);
            continue;
        }
        jump = J_NONE;
        for (char *p = buf; *p; p++)
            if (*p == '\n' && !p[1]) *p = 0;
        hist_add(buf);
        free(buf);
        buf = NULL;
        release(m);
        if (nhist % 20 == 0) history_save();
    }
}
