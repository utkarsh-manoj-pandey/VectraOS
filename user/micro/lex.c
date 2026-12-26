// SPDX-License-Identifier: GPL-3.0-or-later
// Reading the source: signs, names, numbers and strings of Java, C++ and Rust, the preprocessor of C++, and helpers for
// the parsers.
#include "micro.h"
#include "names.h"

struct tok *T;
int at, ntok;
static int captok;
const char *file_name, *source;
struct fctx *C;

void lex_reset(void) { T = NULL, ntok = captok = at = 0; }

static const char *const known_names[] = {
#define X(n) #n,
    "", NAMES(X)
#undef X
};

void names_init(void)  // the numbers of the known names follow from their order

{
    for (int i = 1; i < LEN(known_names); i++) intern(known_names[i], (int)strlen(known_names[i]));
}

struct sym *known_name(int id) { return intern(known_names[id], (int)strlen(known_names[id])); }

// ---- errors in the source -----------------------------------------------------------------------
static void show_line(struct str *o, int line, int col, const char *pre) {
    const char *s = source;
    for (int i = 1; i < line && s; i++) s = strchr(s, '\n'), s = s ? s + 1 : NULL;
    if (!s) return;
    int n = (int)strcspn(s, "\r\n");
    str_fmt(o, "%s%.*s\n", pre, n, s);
}

void syntax_error(int line, int col, const char *f, ...) {
    if (trying) longjmp(*trying, 1);
    char b[1000];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    gc_off = true;
    if (line >= 1 << 20) col = line >> 20, line &= 0xFFFFF;  // Rust keeps both in one number
    struct str *o = str_room(400);
    if (lang == JAVA) {
        char *more = strchr(b, '\n');  // "symbol: …" comes behind the line
        if (more) *more++ = 0;
        str_fmt(o, "%s:%d: error: %s\n", file_name, line, b);
        show_line(o, line, col, "");
        str_fmt(o, "%*s^\n%s%s1 error\n", MAX(col - 1, 0), "", more ? more : "", more ? "\n" : "");
    } else if (lang == CPP) {
        str_fmt(o, "%s:%d:%d: error: %s\n", file_name, line, col, b);
        char p[20];
        sprintf(p, "%5d | ", line);
        show_line(o, line, col, p);
        str_fmt(o, "      | %*s^\n", MAX(col - 1, 0), "");
    } else {
        int w = snprintf(NULL, 0, "%d", line);
        str_fmt(o, "error: %s\n%*s--> %s:%d:%d\n%*s |\n", b, w, "", file_name, line, col, w, "");
        char p[20];
        sprintf(p, "%d | ", line);
        show_line(o, line, col, p);
        str_fmt(o, "%*s | %*s^\n\nerror: could not run `%s` due to 1 previous error\n", w, "", MAX(col - 1, 0), "",
            file_name);
    }
    err_out(o->s, o->len);
    leave(1);
}

static const char *tok_text(struct tok *t) {
    static char b[80];
    if (t->t == TK_END) return lang == JAVA ? "end of file" : lang == CPP ? "end of input" : "<eof>";
    snprintf(b, sizeof b, "%.*s", MIN(t->len, 60), t->p);
    return b;
}

void unexpected(const char *what) {
    struct tok *t = &T[at];
    if (lang == JAVA) {
        if (t->t == TK_END)
            syntax_error(at ? T[at - 1].line : 1, at ? T[at - 1].col : 1, "reached end of file while parsing");
        if (*what && at) syntax_error(T[at - 1].line, T[at - 1].col + T[at - 1].len, "%s expected", what);
        syntax_error(t->line, t->col, "illegal start of expression");
    }
    if (lang == CPP)
        syntax_error(t->line, t->col,
            *what ? "expected %s before '%s'" : "expected primary-expression%s before '%s' token", what, tok_text(t));
    syntax_error(t->line, t->col, "expected %s, found `%s`", *what ? what : "expression", tok_text(t));
}

// ---- signs, names, numbers ----------------------------------------------------------------------
static struct tok *add(int t, const char *p, int line, int col) {
    if (ntok + 16 >= captok) {
        T = realloc(T, (captok = captok * 2 + 4096) * sizeof *T);
        if (!T) out_of_memory();
    }
    struct tok *k = &T[ntok++];
    *k = (struct tok){ .t = (u8)t, .p = p, .line = line, .col = col };
    return k;
}

static u32 hexval(const char **s, int max) {
    u32 v = 0;
    for (int i = 0; i < max && isxdigit((u8) * *s); i++, (*s)++)
        v = v * 16 + (**s <= '9' ? **s - '0' : (**s | 32) - 'a' + 10);
    return v;
}

static u32 escape(const char **s, int line, int col, bool *skip)  // behind the backslash

{
    char c = *(*s)++;
    *skip = false;
    switch (c) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case '0':
        if (lang == RUST) return 0;
        break;
    case 'b':
        if (lang != RUST) return '\b';
        break;
    case 'f':
        if (lang != RUST) return '\f';
        break;
    case 'a':
        if (lang == CPP) return 7;
        break;
    case 'v':
        if (lang == CPP) return 11;
        break;
    case 'e':
        if (lang == CPP) return 27;
        break;
    case 's':
        if (lang == JAVA) return ' ';
        break;
    case '\\':
    case '\'':
    case '"': return c;
    case '?':
        if (lang == CPP) return c;
        break;
    case 'x':
        if (lang != JAVA) return hexval(s, lang == RUST ? 2 : 8);
        break;
    case 'u':
        if (lang == RUST && **s == '{') {
            (*s)++;
            u32 v = hexval(s, 8);
            if (**s == '}') (*s)++;
            return v;
        }
        while (**s == 'u') (*s)++;
        return hexval(s, 4);
    case 'U': return hexval(s, 8);
    case '\n':
        *skip = true;
        if (lang == RUST)
            while (**s && strchr(" \t\r\n", **s)) (*s)++;
        return 0;
    }
    if (c >= '0' && c <= '7' && lang != RUST) {
        u32 v = c - '0';
        for (int i = 0; i < 2 && **s >= '0' && **s <= '7'; i++) v = v * 8 + (*(*s)++ - '0');
        return v;
    }
    syntax_error(line, col,
        lang == RUST       ? "unknown character escape: `%c`"
            : lang == JAVA ? "illegal escape character"
                           : "unknown escape sequence: '\\%c'",
        c);
}

static struct str *text_block(const char **ps, int line, int col)  // Java: """ … """

{
    const char *s = *ps;
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    if (*s == '\n') s++;
    const char *e = s;
    while (*e && strncmp(e, "\"\"\"", 3)) e += *e == '\\' && e[1] ? 2 : 1;
    if (!*e) syntax_error(line, col, "unclosed text block");
    int indent = 1000;
    for (const char *l = s; l <= e; l++) {  // what all lines have in front
        int n = 0;
        while (l < e && (*l == ' ' || *l == '\t')) l++, n++;
        const char *nl = memchr(l, '\n', e - l);
        if (nl != l && (l < e || !nl)) indent = MIN(indent, n);
        l = nl ? nl : e;
    }
    struct str *o = str_room((int)(e - s) + 1);
    for (const char *l = s; l < e;) {
        const char *nl = memchr(l, '\n', e - l), *end = nl ? nl : e;
        for (int i = 0; i < indent && l < end && (*l == ' ' || *l == '\t'); i++) l++;
        if (nl || end > l)
            while (
                end > l && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r') && !(end - 2 >= l && end[-2] == '\\'))
                end--;
        bool join = false;
        while (l < end) {
            if (*l != '\\') {
                str_add(o, l++, 1);
                continue;
            }
            l++;
            if (l >= end) {
                join = true;
                break;
            }
            bool skip;
            u32 c = escape(&l, line, col, &skip);
            if (skip) join = true;
            else str_ch(o, c);
        }
        if (!nl) break;
        if (!join) str_ch(o, '\n');
        l = nl + 1;
    }
    str_ascii(o);
    *ps = e + 3;
    return o;
}

static const char *number(const char *s, int line, int col, bool index) {
    const char *p = s, *start = s;
    char b[400];
    int n = 0, base = 10, tag16;
    bool flt = false;
    struct tok *k = add(TK_NUM, s, line, col);
    if (index) {
        while (isdigit((u8)*p)) p++;
        k->v = mk(T_INT, strtoll(s, NULL, 10)), k->len = (int)(p - s);
        return p;
    }
    if (*p == '0' && (p[1] | 32) == 'x') base = 16, p += 2;
    else if (*p == '0' && (p[1] | 32) == 'b') base = 2, p += 2;
    else if (*p == '0' && p[1] == 'o' && lang == RUST) base = 8, p += 2;
    else if (*p == '0' && (isdigit((u8)p[1]) || (lang == JAVA && p[1] == '_')) && lang != RUST) {
        const char *q = p;
        while (isalnum((u8)*q) || *q == '_' || *q == '\'') q++;
        if (*q != '.' && !memchr(p, 'e', q - p)) base = 8, p++;
    }
    for (; n < 390; p++) {
        if (*p == '_' || (*p == '\'' && lang == CPP && isxdigit((u8)p[1]))) continue;
        if (base == 16 ? isxdigit((u8)*p) : isdigit((u8)*p)) b[n++] = *p;
        else break;
    }
    if (base == 10) {
        if (*p == '.' && p[1] != '.' && !(lang == RUST && (isalpha((u8)p[1]) || p[1] == '_')) &&
            !(lang == JAVA && isalpha((u8)p[1]) && !strchr("eEfFdD", p[1]))) {
            flt = true, b[n++] = *p++;
            for (; n < 390 && (isdigit((u8)*p) || *p == '_' || (*p == '\'' && lang == CPP)); p++)
                if (isdigit((u8)*p)) b[n++] = *p;
        }
        if ((*p | 32) == 'e' && (isdigit((u8)p[1]) || ((p[1] == '-' || p[1] == '+') && isdigit((u8)p[2])))) {
            flt = true, b[n++] = 'e', p++;
            if (*p == '-' || *p == '+') b[n++] = *p++;
            for (; n < 390 && (isdigit((u8)*p) || *p == '_'); p++)
                if (*p != '_') b[n++] = *p;
        }
    }
    if (base == 16 && lang != RUST && n < 300 && (*p == '.' || (*p | 32) == 'p')) {  // 0x1.8p3
        const char *q = p + (*p == '.');
        while (isxdigit((u8)*q)) q++;
        if ((*q | 32) == 'p') {
            char *end;
            double d = strtod(s, &end);
            tag16 = (*end | 32) == 'f' ? T_F32 : T_F64;
            k->v = (val){ .t = (u8)tag16, .d = tag16 == T_F32 ? (float)d : d };
            if (tag16 == T_F32 || (*end | 32) == 'd' || (*end | 32) == 'l') end++;
            k->len = (int)(end - s);
            return end;
        }
    }
    b[n] = 0;
    if (!n) syntax_error(line, col, "invalid number");
    errno = 0;
    u64 u = flt ? 0 : strtoull(b, NULL, base);
    bool big = errno == ERANGE;
    int tag = flt ? lang == RUST ? T_FLT : T_F64 : lang == RUST ? T_INT : T_I32;
    if (lang == JAVA) {
        if ((*p | 32) == 'l' && !flt) tag = T_I64, p++;
        else if ((*p | 32) == 'f' && base == 10) tag = T_F32, p++;
        else if ((*p | 32) == 'd' && base == 10) tag = T_F64, p++;
        if (tag == T_I32 && (big || u > (base == 10 ? 0x80000000ull : 0xFFFFFFFFull)))
            syntax_error(line, col, "integer number too large");
        if (tag == T_I32 && base == 10 && u == 0x80000000ull &&
            !(ntok > 1 && T[ntok - 2].t == TK_OP && T[ntok - 2].id == '-'))
            syntax_error(line, col, "integer number too large");
        k->v = tag == T_I32 ? mk(tag, (i32)u) : mk(tag, (i64)u);
    } else if (lang == CPP) {
        bool uns = false, lng = false;
        if (flt || (*p | 32) == 'f') {
            if ((*p | 32) == 'f') tag = T_F32, p++;
            else if ((*p | 32) == 'l') p++, tag = T_F64;
        } else {
            if (!isalnum((u8)p[strspn(p, "uUlLzZ")]))  // (1500us is a time)
                for (; *p && strchr("uUlLzZ", *p); p++) (*p | 32) == 'u' ? (uns = true) : (lng = true);
            tag = uns                  ? lng || u > UINT32_MAX ? T_U64 : T_U32
                : lng || u > INT32_MAX ? base != 10 && !lng && u <= UINT32_MAX ? T_U32
                    : u > INT64_MAX                                            ? T_U64
                                                                               : T_I64
                                       : T_I32;
        }
        k->v = mk(tag, (i64)u);
    } else {
        static const struct {
            const char *s;
            int t;
        } suf[] = { { "i8", T_I8 }, { "i16", T_I16 }, { "i32", T_I32 }, { "i64", T_I64 }, { "isize", T_I64 },
            { "i128", N_i128 }, { "u8", T_U8 }, { "u16", T_U16 }, { "u32", T_U32 }, { "u64", T_U64 },
            { "usize", T_U64 }, { "u128", N_u128 }, { "f32", T_F32 }, { "f64", T_F64 } };
        for (int i = 0; i < LEN(suf); i++) {
            int l = (int)strlen(suf[i].s);
            if (!strncmp(p, suf[i].s, l) && !isalnum((u8)p[l])) {
                tag = suf[i].t, p += l;
                break;
            }
        }
        extern val rust_big(const char *digits, int base, int tag, int line, int col);
        if (tag == N_i128 || tag == N_u128 || (big && !flt && tag < T_F32)) k->v = rust_big(b, base, tag, line, col);
        else k->v = mk(tag, (i64)u);
    }
    if (tag == T_F32) k->v = (val){ .t = T_F32, .d = flt || base == 10 ? strtof(b, NULL) : (double)u };
    else if (tag == T_F64 || tag == T_FLT) k->v = (val){ .t = (u8)tag, .d = strtod(b, NULL) };
    k->len = (int)(p - start);
    if (isalpha((u8)*p) && lang != CPP)
        syntax_error(line, col, lang == JAVA ? "';' expected" : "invalid suffix `%.*s` for number literal",
            (int)strspn(p, "abcdefghijklmnopqrstuvwxyz0123456789"), p);
    return p;
}

static bool name_start(u8 c) { return isalpha(c) || c == '_' || c >= 0x80 || (c == '$' && lang == JAVA); }

void lex(const char *s) {
    static const char *const ops[] = { "<<=", "...", "<=>", "->*", "..=", "::", "->", "=>",
        "==", "!=", "<=", ">=", "&&", "||", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", "..",
        "##" };
    int line = 1;
    const char *ls = s;
    bool bol = true, spc = true;
    if (s[0] == '#' && s[1] == '!' && s[2] != '[')
        while (*s && *s != '\n') s++;
    if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
    while (*s) {
        if (*s == '\n') {
            s++, line++, ls = s, bol = spc = true;
            continue;
        }
        if (isspace((u8)*s)) {
            s++, spc = true;
            continue;
        }
        if (*s == '\\' && (s[1] == '\n' || (s[1] == '\r' && s[2] == '\n')) && lang == CPP) {
            s += s[1] == '\r' ? 3 : 2, line++, ls = s;
            continue;
        }
        if (*s == '/' && s[1] == '/') {
            while (*s && *s != '\n') s++;
            continue;
        }
        if (*s == '/' && s[1] == '*') {
            int depth = 1, l0 = line, c0 = (int)(s - ls) + 1;
            for (s += 2; *s && depth; s++) {
                if (*s == '\n') line++, ls = s + 1;
                else if (*s == '*' && s[1] == '/') depth--, s++;
                else if (*s == '/' && s[1] == '*' && lang == RUST) depth++, s++;
            }
            if (depth)
                syntax_error(l0, c0,
                    lang == RUST       ? "unterminated block comment"
                        : lang == JAVA ? "unclosed comment"
                                       : "unterminated comment");
            spc = true;
            continue;
        }
        const char *p = s;
        int col = (int)(s - ls) + 1, first = ntok;
        bool afterdot = ntok && T[ntok - 1].t == TK_OP && T[ntok - 1].id == '.';
        if (isdigit((u8)*s) || (*s == '.' && isdigit((u8)s[1]) && lang != RUST)) {
            s = number(s, line, col, lang == RUST && afterdot);
        } else if (*s == '"' ||
            (lang == RUST &&
                ((*s == 'r' && (s[1] == '"' || (s[1] == '#' && (s[2] == '"' || s[2] == '#')))) ||
                    (*s == 'b' && (s[1] == '"' || (s[1] == 'r' && (s[2] == '"' || s[2] == '#')))) ||
                    (*s == 'c' && s[1] == '"'))) ||
            (lang == CPP &&
                ((*s == 'R' && s[1] == '"') || ((*s == 'L' || *s == 'u' || *s == 'U') && s[1] == '"') ||
                    !strncmp(s, "u8\"", 3)))) {
            struct tok *k = add(TK_STR, s, line, col);
            bool raw = false;
            int hash = 0;
            char delim[40] = "";
            for (; *s != '"' && *s != '#'; s++) {
                if (*s == 'b') k->byte = 1;
                if (*s == 'r' || *s == 'R') raw = true;
            }
            for (; *s == '#'; s++) hash++;
            s++;
            struct str *o = NULL;
            if (lang == JAVA && s[0] == '"' && s[1] == '"') {
                s += 2;
                const char *b0 = s;
                o = text_block(&s, line, col);
                for (; b0 < s; b0++)
                    if (*b0 == '\n') line++, ls = b0 + 1;
            } else if (raw) {
                if (lang == CPP) {
                    int n = 0;
                    delim[n++] = ')';
                    while (*s && *s != '(' && n < 30) delim[n++] = *s++;
                    s++;
                    delim[n++] = '"', delim[n] = 0;
                } else {
                    delim[0] = '"';
                    for (int i = 1; i <= hash && i < 38; i++) delim[i] = '#';
                }
                const char *e = strstr(s, delim);
                if (!e) syntax_error(line, col, "unterminated raw string");
                o = str_new(s, (int)(e - s));
                for (; s < e; s++)
                    if (*s == '\n') line++, ls = s + 1;
                s = e + strlen(delim);
                k = &T[ntok - 1];
            } else {
                o = str_room(16);
                int l0 = line;
                while (*s && *s != '"') {
                    if (*s == '\n') {
                        if (lang != RUST)
                            syntax_error(
                                l0, col, lang == JAVA ? "unclosed string literal" : "missing terminating \" character");
                        line++, ls = s + 1;
                    }
                    if (*s != '\\') {
                        const char *e = s;
                        while (*e && *e != '"' && *e != '\\' && *e != '\n') e++;
                        if (e == s) e++;
                        str_add(o, s, (int)(e - s));
                        s = e;
                        continue;
                    }
                    const char *b0 = ++s;
                    bool skip;
                    u32 c = escape(&s, line, (int)(s - ls), &skip);
                    if (skip) {
                        for (; b0 < s; b0++)
                            if (*b0 == '\n') line++, ls = b0 + 1;
                    } else if ((*b0 == 'x' || isdigit((u8)*b0)) && lang != JAVA && c >= 0x80 && c < 256) {
                        char b = (char)c;
                        str_add(o, &b, 1);
                    } else str_ch(o, c);
                }
                if (!*s)
                    syntax_error(l0, col,
                        lang == RUST       ? "unterminated double quote string"
                            : lang == JAVA ? "unclosed string literal"
                                           : "missing terminating \" character");
                s++;
            }
            str_ascii(o);
            k->v = vS(o), k->len = (int)(s - p);
        } else if (*s == '\'' || (lang == RUST && *s == 'b' && s[1] == '\'') ||
            (lang == CPP && (*s == 'L' || *s == 'u' || *s == 'U') && s[1] == '\'')) {
            bool byte = *s != '\'' && lang == RUST;
            if (*s != '\'') s++;
            if (lang == RUST && !byte && name_start(s[1])) {  // 'a' or a lifetime
                const char *e = s + 1;
                utf8_get(&e, s + 1 + strnlen(s + 1, 4));
                if (*e != '\'') {
                    for (e = s + 1; name_start(*e) || isdigit((u8)*e); e++) {}
                    struct tok *k = add(TK_LIFE, s, line, col);
                    k->s = intern(s, (int)(e - s)), k->len = (int)(e - s);
                    k->spc = spc, spc = bol = false;
                    s = e;
                    continue;
                }
            }
            struct tok *k = add(TK_CHAR, s, line, col);
            s++;
            u32 c;
            bool skip;
            if (*s == '\\') s++, c = escape(&s, line, col, &skip);
            else {
                const char *e = s + strnlen(s, 4);
                c = utf8_get(&s, e);
                if (c == '\'')
                    syntax_error(line, col,
                        lang == RUST       ? "empty character literal"
                            : lang == JAVA ? "empty character literal"
                                           : "empty character constant");
            }
            if (*s != '\'')
                syntax_error(line, col,
                    lang == JAVA      ? "unclosed character literal"
                        : lang == CPP ? "missing terminating ' character"
                                      : "character literal may only contain one codepoint");
            s++;
            k->v = mk(byte ? T_U8 : T_CHAR, lang == CPP ? (i8)c : (i64)c), k->len = (int)(s - p);
        } else if (name_start((u8)*s)) {
            while (name_start((u8)*s) || isdigit((u8)*s)) s++;
            struct tok *k = add(TK_NAME, p, line, col);
            if (lang == RUST && s - p == 1 && *p == 'r' && *s == '#' && name_start((u8)s[1])) {
                for (p = ++s; name_start((u8)*s) || isdigit((u8)*s); s++) {}
                k->raw = 1;
            }
            k->len = (int)(s - p), k->s = intern(p, k->len), k->id = k->raw ? 0 : k->s->id;
        } else {
            struct tok *k = add(TK_OP, s, line, col);
            int n = 1;
            for (int i = 0; i < LEN(ops); i++)
                if (!strncmp(s, ops[i], strlen(ops[i]))) {
                    if (ops[i][0] == '-' && ops[i][2] == '*' && lang != CPP) continue;
                    if (!strcmp(ops[i], "..") && lang != RUST) continue;
                    if (!strcmp(ops[i], "<=>") && lang != CPP) continue;
                    if (!strcmp(ops[i], "=>") && lang != RUST) continue;
                    if (!strcmp(ops[i], "##") && lang != CPP) continue;
                    if ((!strcmp(ops[i], "++") || !strcmp(ops[i], "--")) && lang == RUST) continue;
                    n = (int)strlen(ops[i]);
                    break;
                }
            for (int i = 0; i < n; i++) k->id |= (int)(u8)s[i] << (i * 8);
            k->len = n, s += n;
            if (!strchr("+-*/%=<>!&|^~?:;,.(){}[]#@$", *p))
                syntax_error(line, col,
                    lang == JAVA       ? "illegal character: '%.*s'"
                        : lang == RUST ? "unknown start of token: %.*s"
                                       : "stray '%.*s' in program",
                    (*p & 0x80) ? 2 : 1, p);
        }
        for (int i = first; i < ntok; i++) T[i].spc = spc, T[i].bol = bol;
        spc = bol = false;
    }
    add(TK_END, s, line, (int)(s - ls) + 1);
    for (int i = 0; i < 10; i++) T[ntok + i] = T[ntok - 1];
}

// ---- the preprocessor of C++ --------------------------------------------------------------------
struct macro {
    struct sym *s;
    struct tok *t;
    int n, np, busy;
    bool call, vari;
    struct sym *ps[20];
    struct macro *next;
};

static struct macro *macros;

static struct macro *macro_of(struct sym *s) {
    for (struct macro *m = macros; m; m = m->next)
        if (m->s == s) return m;
    return NULL;
}

static void emit(struct tok k) {
    struct tok *t = add(0, "", 0, 0);
    *t = k;
}

static struct tok *stringify(struct tok *a, int n, struct tok *at) {
    static struct tok k;
    struct str *o = str_room(40);
    for (int i = 0; i < n; i++) {
        if (i && a[i].spc) str_ch(o, ' ');
        str_add(o, a[i].p, a[i].len);
    }
    k = *at, k.t = TK_STR, k.v = vS(o), k.s = NULL;
    return &k;
}

static void expand(struct tok *in, int n);
static int expand_one(struct tok *in, int n, int i)  // returns the index behind what was used

{
    struct macro *m = in[i].t == TK_NAME ? macro_of(in[i].s) : NULL;
    if (!m && in[i].t == TK_NAME && in[i].len > 7 && in[i].s->s[0] == '_') {
        struct tok k = in[i];
        const char *w = k.s->s;
        static int counter;
        time_t now = time(NULL);
        char b[32];
        if (!strcmp(w, "__LINE__")) k.t = TK_NUM, k.v = mk(T_I32, k.line);
        else if (!strcmp(w, "__COUNTER__")) k.t = TK_NUM, k.v = mk(T_I32, counter++);
        else if (!strcmp(w, "__FILE__")) k.t = TK_STR, k.v = vstr(file_name);
        else if (!strcmp(w, "__DATE__"))
            strftime(b, sizeof b, "%b %e %Y", localtime(&now)), k.t = TK_STR, k.v = vstr(b);
        else if (!strcmp(w, "__TIME__"))
            strftime(b, sizeof b, "%H:%M:%S", localtime(&now)), k.t = TK_STR, k.v = vstr(b);
        emit(k);
        return i + 1;
    }
    if (!m || m->busy || (m->call && !(i + 1 < n && in[i + 1].t == TK_OP && in[i + 1].id == '('))) {
        emit(in[i]);
        return i + 1;
    }
    struct {
        struct tok *t;
        int n;
    } arg[21] = { 0 };
    int na = 0, end = i + 1;
    if (m->call) {
        int depth = 0, j = i + 2, start = j;
        for (; j < n; j++) {
            bool op = in[j].t == TK_OP;
            if (op && (in[j].id == '(' || in[j].id == '[' || in[j].id == '{')) depth++;
            else if (op && depth && (in[j].id == ')' || in[j].id == ']' || in[j].id == '}')) depth--;
            else if (op && !depth && (in[j].id == ')' || (in[j].id == ',' && !(m->vari && na == m->np - 1)))) {
                if (na < 20) arg[na].t = in + start, arg[na++].n = j - start;
                start = j + 1;
                if (in[j].id == ')') break;
            }
        }
        if (j >= n) syntax_error(in[i].line, in[i].col, "unterminated argument list invoking macro \"%s\"", m->s->s);
        end = j + 1;
    }
    struct tok *b = malloc((m->n + 1) * sizeof *b), *res = NULL;  // body with the arguments put in
    int nr = 0, cr = 0;
#define PUSH(k)                                                             \
    do {                                                                    \
        if (nr == cr) res = realloc(res, (cr = cr * 2 + 32) * sizeof *res); \
        res[nr++] = (k);                                                    \
    } while (0)
    int len = 0, rest = m->vari ? m->np - 1 : -1;
    for (int j = 0; j < m->n; j++) {
        if (rest < 0 || m->t[j].t != TK_NAME || strcmp(m->t[j].s->s, "__VA_OPT__") || j + 1 >= m->n ||
            m->t[j + 1].id != '(') {
            b[len++] = m->t[j];
            continue;
        }
        int depth = 1;  // __VA_OPT__(…): only when there are more arguments
        for (j += 2; j < m->n; j++) {
            if (m->t[j].t == TK_OP && m->t[j].id == '(') depth++;
            if (m->t[j].t == TK_OP && m->t[j].id == ')' && !--depth) break;
            if (arg[rest].n) b[len++] = m->t[j];
        }
    }
    for (int j = 0; j < len; j++) {
        int p = -1, q = -1;
        bool hash = b[j].t == TK_OP && b[j].id == '#' && j + 1 < len && m->call;
        for (int a = 0; a < m->np; a++) {
            if (b[j].t == TK_NAME && b[j].s == m->ps[a]) p = a;
            if (hash && b[j + 1].t == TK_NAME && b[j + 1].s == m->ps[a]) q = a;
        }
        if (q >= 0) {
            PUSH(*stringify(arg[q].t, arg[q].n, &in[i]));
            j++;
        } else if (b[j].t == TK_OP && b[j].id == OP2('#', '#') && nr && j + 1 < len) {
            struct tok *l = &res[nr - 1], r = b[j + 1];
            int from = -1;
            for (int a = 0; a < m->np; a++)
                if (r.t == TK_NAME && r.s == m->ps[a]) from = a;
            // ", ##__VA_ARGS__": the comma goes when nothing follows
            if (l->t == TK_OP && l->id == ',' && from >= 0 && from == rest) {
                if (!arg[rest].n) nr--, j++;
                continue;
            }
            j++;
            if (from >= 0 && !arg[from].n) continue;
            if (from >= 0) r = arg[from].t[0];
            if (l->t == TK_NAME || (l->t == TK_NUM && r.t == TK_NUM)) {
                struct sym *s = internf("%.*s%.*s", l->len, l->p, r.len, r.p);
                if (l->t == TK_NUM) l->v = mk(T_I32, atoll(s->s));
                else l->s = s, l->id = s->id;
                l->p = s->s, l->len = s->len;
            } else PUSH(r);
            for (int a = 1; from >= 0 && a < arg[from].n; a++) PUSH(arg[from].t[a]);
        } else if (p >= 0) {
            bool paste = j + 1 < len && b[j + 1].t == TK_OP && b[j + 1].id == OP2('#', '#');
            struct tok *save = T;
            int sn = ntok, sc = captok;
            if (!paste) {
                T = NULL, ntok = captok = 0;
                expand(arg[p].t, arg[p].n);
                struct tok *x = T;
                int nx = ntok;
                T = save, ntok = sn, captok = sc;
                for (int a = 0; a < nx; a++) PUSH(x[a]);
                free(x);
            } else
                for (int a = 0; a < arg[p].n; a++) PUSH(arg[p].t[a]);
        } else PUSH(b[j]);
    }
    for (int j = 0; j < nr; j++) res[j].line = in[i].line, res[j].col = in[i].col;
    if (nr) res[0].spc = 1;
    m->busy++;
    int from = ntok;
    expand(res, nr);
    m->busy--;
    free(b), free(res);
    // the result may be the name of another macro with arguments behind it
    if (ntok > from && T[ntok - 1].t == TK_NAME && end < n) {
        struct macro *o = macro_of(T[ntok - 1].s);
        if (o && o != m && o->call && !o->busy && in[end].t == TK_OP && in[end].id == '(') {
            struct tok *x = malloc((n - end + 1) * sizeof *x);
            x[0] = T[--ntok];
            memcpy(x + 1, in + end, (n - end) * sizeof *x);
            int used = expand_one(x, n - end + 1, 0);
            free(x);
            return end + used - 1;
        }
    }
    return end;
}

static void expand(struct tok *in, int n) {
    for (int i = 0; i < n;) i = expand_one(in, n, i);
}

static i64 cond(struct tok *k, int *i, int n, int prec) {
    i64 v = 0;
    if (*i >= n) return 0;
    struct tok *t = &k[(*i)++];
    if (t->t == TK_NUM) v = t->v.i;
    else if (t->t == TK_NAME && !strcmp(t->s->s, "defined")) {
        bool par = *i < n && k[*i].id == '(' && k[*i].t == TK_OP;
        if (par) ++*i;
        v = *i < n && k[*i].s && macro_of(k[*i].s);
        *i += par ? 2 : 1;
    } else if (t->t == TK_NAME) {
        struct macro *m = macro_of(t->s);
        int j = 0;
        if (!strcmp(t->s->s, "__cplusplus")) v = 202302;
        else if (!strcmp(t->s->s, "__GNUC__")) v = 15;
        else if (!strncmp(t->s->s, "__has_", 6)) {
            v = 1;
            for (int d = 0; *i < n; ++*i) {
                if (k[*i].id == '(') d++;
                if (k[*i].id == ')' && !--d) {
                    ++*i;
                    break;
                }
            }
        } else if (m && m->n) v = cond(m->t, &j, m->n, 0);
        else if (!strcmp(t->s->s, "true")) v = 1;
    } else if (t->id == '!') v = !cond(k, i, n, 20);
    else if (t->id == '-') v = -cond(k, i, n, 20);
    else if (t->id == '(') v = cond(k, i, n, 0), ++*i;
    while (*i < n && k[*i].t == TK_OP) {
        int op = k[*i].id, p = 0, j = *i + 1;
        if (op == '>' && j < n && k[j].id == '=' && !k[j].spc) j++;
        switch (op) {
        case OP2('|', '|'): p = 1; break;
        case OP2('&', '&'): p = 2; break;
        case OP2('=', '='):
        case OP2('!', '='): p = 3; break;
        case '<':
        case '>':
        case OP2('<', '='):
        case OP2('>', '='): p = 4; break;
        case '+':
        case '-': p = 5; break;
        case '*':
        case '/':
        case '%': p = 6; break;
        }
        if (!p || p <= prec) break;
        *i = j;
        i64 r = cond(k, i, n, p);
        switch (op) {
        case OP2('|', '|'): v = v || r; break;
        case OP2('&', '&'): v = v && r; break;
        case OP2('=', '='): v = v == r; break;
        case OP2('!', '='): v = v != r; break;
        case '<': v = v < r; break;
        case '>': v = v > r; break;
        case OP2('<', '='): v = v <= r; break;
        case OP2('>', '='): v = v >= r; break;
        case '+': v += r; break;
        case '-': v -= r; break;
        case '*': v *= r; break;
        case '/': v = r ? v / r : 0; break;
        case '%': v = r ? v % r : 0; break;
        }
    }
    return v;
}

static struct {
    int line, n;
} packs[100];

static int npacks;
static void pragma(struct tok *k, int m)  // #pragma pack(push, 1) … #pragma pack(pop): structs without gaps

{
    static int old[20], nold;
    int now = npacks ? packs[npacks - 1].n : 0;
    if (m < 2 || k[1].t != TK_NAME || strcmp(k[1].s->s, "pack")) return;
    if (m == 4) now = 0;
    for (int i = 2; i < m; i++) {
        if (k[i].t == TK_NAME && !strcmp(k[i].s->s, "push") && nold < 20) old[nold++] = now;
        else if (k[i].t == TK_NAME && !strcmp(k[i].s->s, "pop") && nold) now = old[--nold];
        else if (k[i].t == TK_NUM) now = (int)k[i].v.i;
    }
    if (npacks < 100) packs[npacks].line = k->line, packs[npacks++].n = now;
}

int pack_at(int line) {
    int n = 0;
    for (int i = 0; i < npacks && packs[i].line < line; i++) n = packs[i].n;
    return n;
}

void preprocess(void) {
    struct tok *in = T;
    int n = ntok - 1;
    struct {
        bool on, done, up;
    } st[64] = { { true, true, true } };
    int d = 0;
    T = NULL, ntok = captok = 0;
    for (int i = 0; i < n;) {
        if (in[i].t == TK_OP && in[i].id == '#' && in[i].bol) {
            int e = i + 1;
            while (e < n && !in[e].bol) e++;
            struct tok *k = in + i + 1;
            int m = e - i - 1;
            const char *w = m && k[0].t == TK_NAME ? k[0].s->s : "";
            if (!strcmp(w, "if") || !strcmp(w, "ifdef") || !strcmp(w, "ifndef")) {
                if (d == 63) syntax_error(in[i].line, in[i].col, "#if nested too deeply");
                int j = 1;
                bool v = w[2] == 0 ? st[d].on && cond(k, &j, m, 0) != 0
                                   : m > 1 && k[1].s && (macro_of(k[1].s) != NULL) == (w[2] == 'd');
                d++;
                st[d].up = st[d - 1].on, st[d].on = st[d].up && v, st[d].done = v;
            } else if (!strcmp(w, "elif") && d) {
                int j = 1;
                bool v = st[d].up && !st[d].done && cond(k, &j, m, 0) != 0;
                st[d].on = v, st[d].done |= v;
            } else if (!strcmp(w, "else") && d) st[d].on = st[d].up && !st[d].done, st[d].done = true;
            else if (!strcmp(w, "endif") && d) d--;
            else if (st[d].on && !strcmp(w, "define") && m > 1 && k[1].t == TK_NAME) {
                struct macro *c = calloc(1, sizeof *c);
                c->s = k[1].s;
                int j = 2;
                if (j < m && k[j].t == TK_OP && k[j].id == '(' && !k[j].spc) {
                    c->call = true;
                    for (j++; j < m && k[j].id != ')'; j++) {
                        if (k[j].t == TK_NAME && c->np < 20) c->ps[c->np++] = k[j].s;
                        else if (k[j].id == OP3('.', '.', '.') && c->np < 20)
                            c->ps[c->np++] = intern("__VA_ARGS__", 11), c->vari = true;
                    }
                    j++;
                }
                c->n = m - j, c->t = malloc((c->n + 1) * sizeof *c->t);
                memcpy(c->t, k + j, c->n * sizeof *c->t);
                c->next = macros, macros = c;
            } else if (st[d].on && !strcmp(w, "undef") && m > 1 && k[1].s) {
                for (struct macro **q = &macros; *q; q = &(*q)->next)
                    if ((*q)->s == k[1].s) {
                        *q = (*q)->next;
                        break;
                    }
            } else if (st[d].on && !strcmp(w, "pragma")) pragma(k, m);
            else if (st[d].on && !strcmp(w, "error"))
                syntax_error(
                    in[i].line, in[i].col, "#error %.*s", m > 1 ? (int)strcspn(k[1].p, "\n") : 0, m > 1 ? k[1].p : "");
            else if (st[d].on && !strcmp(w, "include") && m > 1 && k[1].t == TK_STR)
                syntax_error(k[1].line, k[1].col,
                    "%s: Micro C++ runs programs of one file; for more files use the full C++ (g++)", k[1].v.s->s);
            i = e;
            continue;
        }
        if (!st[d].on) {
            i++;
            continue;
        }
        int e = i;  // up to the next line with a "#"
        while (e < n && !(in[e].t == TK_OP && in[e].id == '#' && in[e].bol)) e++;
        while (i < e) { i = expand_one(in, e, i); }
    }
    emit(in[n]);
    for (int i = 0; i < 10; i++) T[ntok + i] = T[ntok - 1];
    int o = 0;  // "a" "b" is one string
    for (int i = 0; i < ntok; i++) {
        if (T[i].t == TK_STR && o && T[o - 1].t == TK_STR) {
            struct str *s = str_room(T[o - 1].v.s->len + T[i].v.s->len);
            str_add(s, T[o - 1].v.s->s, T[o - 1].v.s->len), str_add(s, T[i].v.s->s, T[i].v.s->len);
            T[o - 1].v = vS(s);
        } else T[o++] = T[i];
    }
    ntok = o;
    for (int i = 0; i < 10; i++) T[ntok + i] = T[ntok - 1];
}

// ---- helpers of the parsers ---------------------------------------------------------------------
bool accept(int o) {
    if (!isop(o)) return false;
    at++;
    return true;
}

bool acceptn(int id) {
    if (!isname(id)) return false;
    at++;
    return true;
}

void expect(int o) {
    if (accept(o)) return;
    char b[8] = { lang == RUST ? '`' : '\'' };
    int n = 1;
    for (int i = o; i; i = (int)((u32)i >> 8)) b[n++] = (char)i;
    b[n++] = b[0], b[n] = 0;
    unexpected(b);
}

struct sym *expect_name(void) {
    if (T[at].t != TK_NAME) unexpected(lang == JAVA ? "<identifier>" : lang == CPP ? "unqualified-id" : "identifier");
    return T[at++].s;
}

void fctx_push(struct fctx *c, struct func *fn) {
    memset(c, 0, offsetof(struct fctx, v));
    c->up = C, c->fn = fn, c->nv = c->ncv = c->slots = c->max = c->mode = 0, c->edge = NULL;
    C = c;
}

void fctx_pop(void) {
    struct func *fn = C->fn;
    fn->nslots = C->max;
    fn->ncap = C->ncv;
    if (C->ncv) {
        fn->cap = mem(C->ncv * sizeof *fn->cap);
        memcpy(fn->cap, C->caps, C->ncv * sizeof *fn->cap);
    }
    C = C->up;
}

int declare(struct sym *s, struct type *ty, bool byref) {
    if (C->nv == LEN(C->v)) syntax_error(T[at].line, T[at].col, "too many variables in one function");
    C->v[C->nv++] = (struct var){ .s = s, .slot = C->slots++, .ty = ty, .byref = byref };
    C->max = MAX(C->max, C->slots);
    return C->slots - 1;
}

static struct var *look(struct fctx *c, struct sym *s, bool *cap) {
    *cap = false;
    for (int i = c->nv - 1; i >= 0; i--)
        if (c->v[i].s == s) return &c->v[i];
    *cap = true;
    for (int i = c->ncv - 1; i >= 0; i--)
        if (c->cv[i].s == s) return &c->cv[i];
    if (!c->up || c->closed || c->edge) return NULL;
    bool oc;
    struct var *o = look(c->up, s, &oc);
    if (!o) return NULL;
    if (c->ncv == LEN(c->cv)) syntax_error(T[at].line, T[at].col, "too many captured variables");
    o->captured = 1;
    if (!o->line) o->line = T[at].line;
    c->caps[c->ncv] = (struct capture){ .from = o->slot, .to = c->ncv, .byref = c->mode == 1, .fromcap = oc, .s = s };
    c->cv[c->ncv] = *o;
    c->cv[c->ncv].slot = c->ncv;
    return &c->cv[c->ncv++];
}

struct var *lookup(struct sym *s, bool *cap) { return look(C, s, cap); }

struct node *mknode(int op, int line) {
    struct node *n = mem(sizeof *n);
    n->op = (u16)op, n->line = line;
    return n;
}

struct node *var_node(struct sym *s, int line) {
    bool cap;
    struct var *v = C ? lookup(s, &cap) : NULL;
    if (!v) return NULL;
    struct node *n = mknode(cap ? E_CAP : lang == RUST ? E_LREF : E_LOCAL, line);
    n->slot = v->slot, n->s = s, n->ty = v->ty;
    return n;
}

struct node *bin(int op, struct node *a, struct node *b, int line) {
    struct node *n = mknode(op, line);
    n->a = a, n->b = b;
    return n;
}

struct node *konst(val v, int line) {
    struct node *n = mknode(E_CONST, line);
    n->v = v;
    return n;
}

struct type *mktype(int k) {
    struct type *t = mem(sizeof *t);
    t->k = (u8)k;
    return t;
}

struct type *prim(int tag) {
    static struct type *t[T_TAGS];
    if (!t[tag]) t[tag] = mktype(TY_PRIM), t[tag]->tag = (u8)tag;
    return t[tag];
}

struct type *named(struct sym *s) {
    struct type *t = mktype(TY_NAME);
    t->name = s;
    return t;
}
