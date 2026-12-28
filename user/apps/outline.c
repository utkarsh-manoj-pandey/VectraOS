// SPDX-License-Identifier: GPL-3.0-or-later
// The outline of a source file: functions, classes, headings, targets and the notes marked TODO. It reads line by line
// with the same colours as the editor, so names inside comments and texts do not count.
#include "edit.h"

static bool id_ch(int c) { return isalnum((u8)c) != 0 || c == '_' || c == '$' || (u8)c >= 0x80; }

static bool one_of(const char *w, int n, const char *list) {  // LIST is " a b c "
    char b[40];
    if (n > 30 || n < 1) return false;
    snprintf(b, sizeof(b), " %.*s ", n, w);
    return strstr(list, b);
}

static const char *const MODS =
    " export default async public private protected internal static final abstract inline extern const constexpr unsafe "
    "pub open override virtual sealed data local declare partial typedef readonly ";
static const char *const TYPES = " class struct enum union interface trait namespace module object record protocol "
                                 "extension impl mixin package message service defmodule ";
static const char *const FUNCS = " def fn func function fun sub proc method defp defmacro procedure macro ";
static const char *const NOTS =
    " if for while switch return else do catch new throw case goto assert sizeof defined and "
    "or not await yield delete using import from foreach unless until elif elseif elsif with "
    "in when match lock synchronized typeof print echo ";

struct line_at {
    const char *s;
    const u8 *k;
    int n;
};

// after the "(" at byte P of line L: does a body follow the closing bracket?
static bool has_body(const struct edit *e, int l, int p) {
    int deep = 0;
    bool shut = false;
    for (int i = l; i < e->nl && i < l + 40; i++, p = 0) {
        const struct eline *q = &e->ln[i];
        for (int k = p; k < q->n; k++) {
            char c = q->s[k];
            if (c == '/' && k + 1 < q->n && q->s[k + 1] == '/') break;
            if (c == '"' || c == '\'') {
                int z = k + 1;
                while (z < q->n && q->s[z] != c) z += q->s[z] == '\\' ? 2 : 1;
                if (z < q->n) k = z;
                continue;
            }
            if (c == '(') deep++;
            else if (c == ')') {
                if (!--deep) shut = true;
                if (deep < 0) return false;
            } else if (shut && !deep) {
                if (c == '{') return true;
                if (c == ';' || c == '=' || c == ',' || c == '}' || c == '?' || c == '+' || c == '|' || c == '&')
                    return false;
            }
        }
    }
    return false;
}

static int sym_type(const char *w, int n) { return one_of(w, n, " namespace module package ") ? 'm' : 'c'; }

// what line L defines: kind (0 = nothing) and the name
static int defines(const struct edit *e, int l, const u8 *k, char *name, size_t max) {
    const struct lang *L = e->lang;
    const char *s = e->ln[l].s;
    int n = e->ln[l].n, i = 0;
    while (i < n && isspace((u8)s[i])) i++;
    if (i >= n || k[i] == HK_COMMENT) return 0;
    int ind = i;
    const char *id = L->id;
#define NAME(A, B) snprintf(name, max, "%.*s", CLAMP((int)((B) - (A)), 0, 100), s + (A))
    if (L->flags & LF_MD) {
        if (s[i] != '#' || k[i] != HK_HEAD) return 0;
        int d = 0;
        while (i < n && s[i] == '#') i++, d++;
        while (i < n && s[i] == ' ') i++;
        while (n > i && (s[n - 1] == '#' || s[n - 1] == ' ')) n--;
        NAME(i, n);
        return *name ? '0' + MIN(d, 6) : 0;
    }
    if (L->flags & LF_CSS) {
        int z = n;
        while (z > i && isspace((u8)s[z - 1])) z--;
        const char *b = memchr(s + i, '{', n - i);
        if (!b || s[i] == '}') return 0;
        z = b - s;
        while (z > i && isspace((u8)s[z - 1])) z--;
        NAME(i, z);
        return *name ? 'k' : 0;
    }
    if (L->flags & LF_TAGS) {
        const char *t = memmem(s + i, n - i, "id=\"", 4);
        if (s[i] == '<' && i + 2 < n && (s[i + 1] | 32) == 'h' && s[i + 2] >= '1' && s[i + 2] <= '6') {
            int d = s[i + 2] - '0', a = i, o = 0;
            char b[100];
            bool in = false;
            for (; a < n && o < (int)sizeof(b) - 1; a++)
                if (s[a] == '<') in = true;
                else if (s[a] == '>') in = false;
                else if (!in) b[o++] = s[a];
            b[o] = 0;
            snprintf(name, max, "%s", b);
            return o ? '0' + d : 0;
        }
        if (!t) return 0;
        int a = t + 4 - s, z = a, w = a;
        while (z < n && s[z] != '"') z++;
        while (w > 0 && s[w] != '<') w--;
        int v = w + 1;
        while (v < n && id_ch(s[v])) v++;
        snprintf(name, max, "%.*s #%.*s", MIN(v - w - 1, 30), s + w + 1, MIN(z - a, 60), s + a);
        return 'k';
    }
    if (!strcmp(id, "make")) {
        if (ind || s[0] == '.' || s[0] == '\t' || s[0] == '-' || s[0] == '$') return 0;
        const char *c = memchr(s, ':', n);
        if (!c || (c + 1 < s + n && (c[1] == '=' || c[1] == ':')) || memchr(s, '=', c - s)) return 0;
        NAME(0, c - s);
        return 'f';
    }
    if (L->flags & LF_KEYS) {
        if (s[i] == '[' && strcmp(id, "json") && strcmp(id, "yaml")) {
            int z = i;
            while (z < n && s[z] == '[') z++;
            int a = z;
            while (z < n && s[z] != ']') z++;
            NAME(a, z);
            return *name ? 'm' : 0;
        }
        bool js = !strcmp(id, "json");
        if (js ? s[i] != '"' || ind > 4 : strcmp(id, "yaml") || ind > 2 || s[i] == '-') return 0;
        int a = i + js, z = a;
        while (z < n && (js ? s[z] != '"' : s[z] != ':')) z++;
        int c = z + js;
        while (c < n && s[c] == ' ') c++;
        if (c >= n || s[c] != ':') return 0;
        NAME(a, z);
        return *name ? 'k' : 0;
    }
    if (!strcmp(id, "asm")) {
        int z = 0;
        while (z < n && (id_ch(s[z]) || s[z] == '.')) z++;
        if (ind || !z || z >= n || s[z] != ':' || s[0] == '.') return 0;
        NAME(0, z);
        return 'f';
    }
    if (!strcmp(id, "sql")) {
        if (n - i < 8 || strncasecmp(s + i, "create ", 7)) return 0;
        i += 7;
        int kind = 0;
        while (i < n) {
            while (i < n && isspace((u8)s[i])) i++;
            int z = i;
            while (z < n && (id_ch(s[z]) || s[z] == '.' || s[z] == '"')) z++;
            if (z == i) return 0;
            char w[32];
            snprintf(w, sizeof(w), "%.*s", MIN(z - i, 31), s + i);
            for (char *p = w; *p; p++) *p = tolower((u8)*p);
            if (one_of(w, strlen(w), " table view ")) kind = 'c';
            else if (one_of(w, strlen(w), " index trigger function procedure ")) kind = 'f';
            else if (!one_of(w, strlen(w), " or replace temp temporary unique virtual if not exists materialized ")) {
                NAME(i, z);
                return kind;
            }
            i = z;
        }
        return 0;
    }
    if (!strcmp(id, "tex")) {
        static const char *const S[] = { "\\chapter", "\\section", "\\subsection", "\\subsubsection" };
        for (int j = 0; j < 4; j++) {
            int m = strlen(S[j]);
            if (n - i > m && !memcmp(s + i, S[j], m) && (s[i + m] == '{' || s[i + m] == '*')) {
                const char *a = memchr(s + i, '{', n - i), *z = a ? memchr(a, '}', s + n - a) : NULL;
                if (!a) return 0;
                NAME(a + 1 - s, z ? z - s : n);
                return '1' + j;
            }
        }
        return 0;
    }
    if (!strcmp(id, "text") || !strcmp(id, "diff") || !strcmp(id, "batch") || !strcmp(id, "docker")) return 0;
    if (k[i] == HK_STRING) return 0;
    if (n - i > 9 && !memcmp(s + i, "template", 8)) {  // template <typename T> class Box
        int z = i + 8, deep = 0;
        while (z < n && (deep || s[z] == ' ' || s[z] == '<')) {
            deep += s[z] == '<' ? 1 : s[z] == '>' ? -1 : 0;
            z++;
        }
        i = z;
        while (i < n && isspace((u8)s[i])) i++;
    }
    // words from the left: what the language calls it, then the name
    bool js = one_of(id, strlen(id), " js ts jsx ");
    for (int w = 0, p = i; w < 7 && p < n; w++) {
        while (p < n && isspace((u8)s[p])) p++;
        int a = p;
        while (p < n && id_ch(s[p])) p++;
        if (p == a) break;
        int z = p;
        while (p < n && isspace((u8)s[p])) p++;
        bool fn = one_of(s + a, z - a, FUNCS), ty = one_of(s + a, z - a, TYPES),
             al = one_of(s + a, z - a, " type ") && one_of(id, strlen(id), " go ts rust kotlin haskell ");
        if (fn || ty || al) {
            if (fn && p < n && s[p] == '(' && !strcmp(id, "go")) {  // func (r *T) Name(
                while (p < n && s[p] != ')') p++;
                p++;
                while (p < n && isspace((u8)s[p])) p++;
            }
            if (fn && p < n && s[p] == '*') p++;
            int b = p;
            bool im = one_of(s + a, z - a, " impl ");
            while (p < n &&
                (id_ch(s[p]) || (s[p] == '.' && p + 1 < n && id_ch(s[p + 1])) ||
                    (s[p] == ':' && p + 1 < n && id_ch(s[p + 1]) && strcmp(id, "python")) || (im && s[p] != '{') ||
                    (s[p] == ':' && p > b && s[p - 1] == ':') || (!strcmp(id, "ruby") && (s[p] == '?' || s[p] == '!'))))
                p++;
            if (im)
                while (p > b && isspace((u8)s[p - 1])) p--;
            if (p == b) break;
            int c = p;
            while (c < n && isspace((u8)s[c])) c++;
            int cz = c;
            while (cz < n && id_ch(s[cz])) cz++;
            if (ty && !im && c < n && !strchr("{:<(", s[c]) &&
                !one_of(
                    s + c, cz - c, " extends implements final permits where with is private constructor sealed do "))
                break;  // "struct a *b(" is a function, "struct a b;" a variable
            if (ty && memchr(s + c, ';', n - c) && !memchr(s + c, '{', n - c)) return 0;
            NAME(b, p);
            return fn ? 'f' : sym_type(s + a, z - a);
        }
        if (!one_of(s + a, z - a, MODS)) break;
    }
    if (js) {  // const name = (…) => and name: function
        int p = i;
        for (int w = 0; w < 4; w++) {
            int a = p;
            while (p < n && id_ch(s[p])) p++;
            if (p == a) break;
            if (!one_of(s + a, p - a, " export default const let var static async ")) {
                int z = p;
                while (p < n && isspace((u8)s[p])) p++;
                if (p < n && (s[p] == '=' || s[p] == ':') && (p + 1 >= n || s[p + 1] != '=') &&
                    (memmem(s + p, n - p, "=>", 2) || memmem(s + p, n - p, "function", 8))) {
                    NAME(a, z);
                    return 'f';
                }
                break;
            }
            while (p < n && isspace((u8)s[p])) p++;
        }
    }
    const char *b = memchr(s + i, '(', n - i);
    if (!b) return 0;
    int p = b - s, z = p;
    while (z > i && isspace((u8)s[z - 1])) z--;
    int a = z;
    while (a > i &&
        (id_ch(s[a - 1]) || (s[a - 1] == ':' && a - 2 >= i && (s[a - 2] == ':' || id_ch(s[a - 2]))) || s[a - 1] == '~'))
        a--;
    if (a == z || isdigit((u8)s[a]) || one_of(s + a, z - a, NOTS)) return 0;
    if (!strcmp(id, "shell") || !strcmp(id, "awk")) {
        int c = p + 1;
        while (c < n && s[c] == ' ') c++;
        if (a != i || c >= n || s[c] != ')') return 0;
        NAME(a, z);
        return 'f';
    }
    bool cls = one_of(id, strlen(id), " java cpp cs js ts jsx dart kotlin swift php groovy scala ");
    if (!one_of(id, strlen(id), " c cpp java cs js ts jsx dart groovy glsl ") || (ind && !cls)) return 0;
    if (k[a] == HK_KEYWORD || k[a] == HK_COMMENT || k[a] == HK_PRE || memchr(s + i, '=', p - i)) return 0;
    int w = i;
    while (w < n && id_ch(s[w])) w++;
    if (one_of(s + i, w - i, NOTS) || s[i] == '}' || s[i] == '.' || s[i] == '#') return 0;
    if (a == i &&
        !(ind && (js || !strcmp(id, "java") || !strcmp(id, "cs") || !strcmp(id, "cpp") || !strcmp(id, "dart"))) &&
        !memmem(s + a, z - a, "::", 2))
        return 0;  // no type before the name: a macro or a call
    if (memchr(s + i, '.', a - i) && !memmem(s + i, a - i, "...", 3) && js) return 0;
    if (!has_body(e, l, p)) return 0;
    NAME(a, z);
    return 'f';
#undef NAME
}

int code_outline(struct edit *e, struct sym *o, int max) {
    static u8 k[16384];
    int n = 0, st = 0, open[32], no = 0, todo = 0;
    bool md = e->lang->flags & LF_MD || !strcmp(e->lang->id, "tex") || e->lang->flags & LF_TAGS;
    for (int l = 0; l < e->nl && l < 200000 && n < max; l++) {
        struct eline *q = &e->ln[l];
        if (q->n > (int)sizeof(k)) {
            st = 0;
            continue;
        }
        int was = st;
        st = hl_line(e->lang, q->s, q->n, st, k);
        int ind = 0, i = 0;
        for (; i < q->n && (q->s[i] == ' ' || q->s[i] == '\t'); i++)
            ind = q->s[i] == '\t' ? (ind / e->tab + 1) * e->tab : ind + 1;
        if (i == q->n) continue;
        bool shut = strchr("})]{", q->s[i]) || (e->lang->flags & LF_PRE && q->s[i] == '#') ||
            one_of(q->s + i, MIN(q->n - i, 3), " end ");
        if (!md && !was && !shut && k[i] != HK_COMMENT)
            while (no && o[open[no - 1]].ind >= ind) o[open[--no]].end = l - 1;
        char name[128] = "";
        int d = was && k[i] != HK_TEXT && k[i] != HK_KEYWORD && k[i] != HK_TYPE && k[i] != HK_FUNC
            ? 0
            : defines(e, l, k, name, sizeof(name));
        if (d) {
            struct sym *y = &o[n];
            memset(y, 0, sizeof(*y));
            y->l = l;
            y->end = e->nl - 1;
            y->kind = d >= '1' && d <= '6' ? 'h' : d;
            y->ind = d >= '1' && d <= '6' ? d - '1' : ind;
            if (d >= '1' && d <= '6')
                while (no && o[open[no - 1]].ind >= y->ind) o[open[--no]].end = l - 1;
            y->depth = no;
            snprintf(y->name, sizeof(y->name), "%s", name);
            if (no < LEN(open)) open[no++] = n;
            n++;
        } else if (todo < 200)
            for (int c = i; c + 4 <= q->n; c++) {
                if (k[c] != HK_COMMENT || !isupper((u8)q->s[c]) || (c && id_ch(q->s[c - 1]))) continue;
                int z = c;
                while (z < q->n && isupper((u8)q->s[z])) z++;
                if ((z < q->n && id_ch(q->s[z])) || !one_of(q->s + c, z - c, " TODO FIXME XXX HACK BUG ")) {
                    c = z;
                    continue;
                }
                struct sym *y = &o[n++];
                memset(y, 0, sizeof(*y));
                y->l = y->end = l;
                y->kind = 't';
                y->depth = 0;
                int f = q->n;
                if (f > c + 2 && !memcmp(q->s + f - 2, "*/", 2)) f -= 2;
                snprintf(y->name, sizeof(y->name), "%.*s", MIN(f - c, 100), q->s + c);
                todo++;
                break;
            }
    }
    return n;
}
