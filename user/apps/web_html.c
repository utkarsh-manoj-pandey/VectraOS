// SPDX-License-Identifier: GPL-3.0-or-later
#include "web.h"

// ---- memory -------------------------------------------------------------------------------------
struct chunk {
    struct chunk *next;
    size_t size;
};

void *get(struct arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (n > a->left) {
        size_t want = n > 16384 ? n : 65536 - 64;
        struct chunk *c = calloc(1, sizeof(*c) + 16 + want);
        if (!c) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
        c->size = want;
        c->next = a->head;
        a->total += want;
        a->head = c;
        char *p = (char *)(((uintptr_t)(c + 1) + 15) & ~(uintptr_t)15);
        if (n > 16384) return p;
        a->at = p;
        a->left = want;
    }
    char *p = a->at;
    a->at += n;
    a->left -= n;
    return p;
}

char *keep(struct arena *a, const char *s, int n) {
    if (n < 0) n = strlen(s);
    char *o = get(a, n + 1);
    if (n) memcpy(o, s, n);
    return o;
}

void arena_free(struct arena *a) {
    for (struct chunk *c = a->head, *t; c; c = t) {
        t = c->next;
        free(c);
    }
    memset(a, 0, sizeof(*a));
}

// ---- characters ---------------------------------------------------------------------------------
static const char LATIN[] =
    "nbsp iexcl cent pound curren yen brvbar sect uml copy ordf laquo not shy reg macr deg plusmn sup2 sup3 acute micro para middot cedil sup1 ordm raquo frac14 frac12 frac34 iquest Agrave Aacute Acirc Atilde Auml Aring AElig Ccedil Egrave Eacute Ecirc Euml Igrave Iacute Icirc Iuml ETH Ntilde Ograve Oacute Ocirc Otilde Ouml times Oslash Ugrave Uacute Ucirc Uuml Yacute THORN szlig agrave aacute acirc atilde auml aring aelig ccedil egrave eacute ecirc euml igrave iacute icirc iuml eth ntilde ograve oacute ocirc otilde ouml divide oslash ugrave uacute ucirc uuml yacute thorn yuml";
static const char GREEK[] =
    "Alpha Beta Gamma Delta Epsilon Zeta Eta Theta Iota Kappa Lambda Mu Nu Xi Omicron Pi Rho . Sigma Tau Upsilon Phi Chi Psi Omega . . . . . . . alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu nu xi omicron pi rho sigmaf sigma tau upsilon phi chi psi omega";

static const struct {
    const char *n;
    u16 c;
} ENT[] = { { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "AMP", '&' },
    { "LT", '<' }, { "GT", '>' }, { "QUOT", '"' }, { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "lsquo", 0x2018 },
    { "rsquo", 0x2019 }, { "sbquo", 0x201A }, { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bdquo", 0x201E },
    { "dagger", 0x2020 }, { "Dagger", 0x2021 }, { "bull", 0x2022 }, { "hellip", 0x2026 }, { "permil", 0x2030 },
    { "prime", 0x2032 }, { "Prime", 0x2033 }, { "lsaquo", 0x2039 }, { "rsaquo", 0x203A }, { "oline", 0x203E },
    { "frasl", 0x2044 }, { "euro", 0x20AC }, { "trade", 0x2122 }, { "larr", 0x2190 }, { "uarr", 0x2191 },
    { "rarr", 0x2192 }, { "darr", 0x2193 }, { "harr", 0x2194 }, { "crarr", 0x21B5 }, { "lArr", 0x21D0 },
    { "rArr", 0x21D2 }, { "hArr", 0x21D4 }, { "forall", 0x2200 }, { "part", 0x2202 }, { "exist", 0x2203 },
    { "empty", 0x2205 }, { "nabla", 0x2207 }, { "isin", 0x2208 }, { "notin", 0x2209 }, { "ni", 0x220B },
    { "prod", 0x220F }, { "sum", 0x2211 }, { "minus", 0x2212 }, { "lowast", 0x2217 }, { "radic", 0x221A },
    { "prop", 0x221D }, { "infin", 0x221E }, { "ang", 0x2220 }, { "and", 0x2227 }, { "or", 0x2228 }, { "cap", 0x2229 },
    { "cup", 0x222A }, { "int", 0x222B }, { "there4", 0x2234 }, { "sim", 0x223C }, { "cong", 0x2245 },
    { "asymp", 0x2248 }, { "ne", 0x2260 }, { "equiv", 0x2261 }, { "le", 0x2264 }, { "ge", 0x2265 }, { "sub", 0x2282 },
    { "sup", 0x2283 }, { "sube", 0x2286 }, { "supe", 0x2287 }, { "oplus", 0x2295 }, { "otimes", 0x2297 },
    { "perp", 0x22A5 }, { "sdot", 0x22C5 }, { "loz", 0x25CA }, { "spades", 0x2660 }, { "clubs", 0x2663 },
    { "hearts", 0x2665 }, { "diams", 0x2666 }, { "check", 0x2713 }, { "cross", 0x2717 }, { "star", 0x2606 },
    { "starf", 0x2605 }, { "OElig", 0x152 }, { "oelig", 0x153 }, { "Scaron", 0x160 }, { "scaron", 0x161 },
    { "Yuml", 0x178 }, { "fnof", 0x192 }, { "circ", 0x2C6 }, { "tilde", 0x2DC }, { "ensp", 0x2002 }, { "emsp", 0x2003 },
    { "thinsp", 0x2009 }, { "zwnj", 0x200C }, { "zwj", 0x200D }, { "lrm", 0x200E }, { "rlm", 0x200F },
    { "NewLine", '\n' }, { "Tab", '\t' }, { "colon", ':' }, { "comma", ',' }, { "period", '.' }, { "lpar", '(' },
    { "rpar", ')' }, { "lbrack", '[' }, { "rbrack", ']' }, { "lbrace", '{' }, { "rbrace", '}' }, { "num", '#' },
    { "dollar", '$' }, { "percnt", '%' }, { "ast", '*' }, { "plus", '+' }, { "sol", '/' }, { "bsol", '\\' },
    { "semi", ';' }, { "equals", '=' }, { "quest", '?' }, { "excl", '!' }, { "commat", '@' }, { "lowbar", '_' },
    { "vert", '|' }, { "verbar", '|' }, { "grave", '`' }, { "Hat", '^' }, { "hyphen", 0x2010 }, { "dash", 0x2010 },
    { "caron", 0x2C7 }, { "thetasym", 0x3D1 }, { "piv", 0x3D6 }, { "image", 0x2111 }, { "real", 0x211C },
    { "alefsym", 0x2135 }, { "phone", 0x260E }, { "male", 0x2642 }, { "female", 0x2640 }, { "nbhy", 0x2011 },
    { "ccaron", 0x10D }, { "Ccaron", 0x10C }, { "zcaron", 0x17E }, { "Zcaron", 0x17D }, { "ecaron", 0x11B },
    { "rcaron", 0x159 }, { "inodot", 0x131 } };

static int in_words(const char *l, const char *s, int n) {
    int i = 0;
    for (const char *p = l; *p; i++) {
        int k = strcspn(p, " ");
        if (k == n && !memcmp(p, s, n)) return i;
        p += k;
        while (*p == ' ') p++;
    }
    return -1;
}

static u32 win1252(u8 c) {
    static const u16 W[32] = { 0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160,
        0x2039, 0x152, 0x8D, 0x17D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122,
        0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178 };
    return c >= 0x80 && c < 0xA0 ? W[c - 0x80] : c;
}

int html_entity(const char *s, int n, u32 cp[2]) {
    cp[0] = cp[1] = 0;
    if (n < 3 || s[0] != '&') return 0;
    int i = 1;
    if (s[1] == '#') {
        bool hex = n > 2 && (s[2] | 32) == 'x';
        i = hex ? 3 : 2;
        int b = i;
        u32 v = 0;
        while (i < n && (hex ? isxdigit((u8)s[i]) : isdigit((u8)s[i]))) {
            int d = s[i] <= '9' ? s[i] - '0' : (s[i] | 32) - 'a' + 10;
            if (v < 0x200000) v = v * (hex ? 16 : 10) + d;
            i++;
        }
        if (i == b) return 0;
        if (i < n && s[i] == ';') i++;
        cp[0] = v >= 0x80 && v < 0xA0 ? win1252(v) : !v || v > 0x10FFFF || (v >= 0xD800 && v < 0xE000) ? 0xFFFD : v;
        return i;
    }
    while (i < n && i < 32 && isalnum((u8)s[i])) i++;
    int k = i - 1;
    if (!k) return 0;
    bool semi = i < n && s[i] == ';';
    for (int m = k; m >= (semi ? k : 2); m--) {
        if (m < k && m > 6) continue;
        int g = in_words(LATIN, s + 1, m);
        if (g >= 0) {
            cp[0] = 160 + g;
            return 1 + m + (m == k && semi);
        }
        if (m == k && semi && (g = in_words(GREEK, s + 1, m)) >= 0) {
            cp[0] = 0x391 + g;
            return 2 + m;
        }
        for (int j = 0; j < (semi ? LEN(ENT) : 9); j++)
            if ((int)strlen(ENT[j].n) == m && !memcmp(ENT[j].n, s + 1, m)) {
                cp[0] = ENT[j].c;
                return 1 + m + (m == k && semi);
            }
        if (semi) break;
    }
    return 0;
}

static char *decode(struct arena *a, const char *s, int n, int *len, bool in_attr) {
    char *o = get(a, n + 5);
    int k = 0;
    for (int i = 0; i < n;) {
        if (s[i] == '&') {
            u32 c[2];
            int m = html_entity(s + i, n - i, c);
            if (m && !(in_attr && s[i + m - 1] != ';' && i + m < n && (s[i + m] == '=' || isalnum((u8)s[i + m])))) {
                k += utf8_put(o + k, c[0]);
                i += m;
                continue;
            }
        }
        if (s[i]) o[k++] = s[i];
        i++;
    }
    o[k] = 0;
    if (len) *len = k;
    return o;
}

char *to_utf8(const char *s, size_t n, const char *cs, const char *type, size_t *out) {
    char m[32] = "";
    if (cs && *cs) snprintf(m, sizeof(m), "%s", cs);
    bool bom = n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3);
    if (bom) {
        s += 3;
        n -= 3;
        strcpy(m, "utf-8");
    }
    if (n >= 2 && ((u8)s[0] == 0xFF || (u8)s[0] == 0xFE) && ((u8)s[1] == 0xFE || (u8)s[1] == 0xFF))
        strcpy(m, (u8)s[0] == 0xFF ? "utf-16le" : "utf-16be");
    if (!*m && (!type || !*type || strstr(type, "html"))) {
        size_t l = MIN(n, 2048);
        char h[2049];
        memcpy(h, s, l);
        h[l] = 0;
        for (char *p = h; (p = strcasestr(p, "charset=")); p++) {
            char *q = p + 8;
            while (*q == '"' || *q == '\'' || *q == ' ') q++;
            snprintf(m, sizeof(m), "%.*s", (int)strcspn(q, "\"' ;/>"), q);
            if (*m) break;
        }
    }
    if (*m && !strncasecmp(m, "utf-16", 6)) {
        bool be = !strcasecmp(m, "utf-16be");
        char *o = malloc(n * 2 + 8);
        size_t k = 0;
        for (size_t i = 0; i + 1 < n; i += 2) {
            u32 c = be ? (u8)s[i] << 8 | (u8)s[i + 1] : (u8)s[i + 1] << 8 | (u8)s[i];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
                u32 d = be ? (u8)s[i + 2] << 8 | (u8)s[i + 3] : (u8)s[i + 3] << 8 | (u8)s[i + 2];
                c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
                i += 2;
            }
            if (c != 0xFEFF && c && c <= 0x10FFFF) k += utf8_put(o + k, c);
        }
        o[k] = 0;
        *out = k;
        return o;
    }
    int valid = 1;
    for (size_t i = 0; i < n && valid;) {
        u8 c = s[i];
        int l = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (!l) valid = 0;
        for (int j = 1; j < l && valid; j++)
            if (i + j < n && ((u8)s[i + j] & 0xC0) != 0x80) valid = 0;
        i += l ? l : 1;
    }
    bool utf = !*m || !strcasecmp(m, "utf-8") || !strcasecmp(m, "utf8");
    int cp = cp_of(m);
    if (!cp) cp = 1252;
    if (valid || (utf && *m)) {
        char *o = malloc(n + 1);
        memcpy(o, s, n);
        o[n] = 0;
        *out = n;
        return o;
    }
    char *o = malloc(n * 3 + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        u8 c = s[i];
        u32 u = c >= 0x80 ? cp_char(cp, c) : c;
        if (u) k += utf8_put(o + k, u);
    }
    o[k] = 0;
    *out = k;
    return o;
}

// ---- the parser ---------------------------------------------------------------------------------
static const char *const NAMES[] = { "",
#define X(n) #n,
    TAGS(X)
#undef X
};

static int tag_of(const char *s, int n) {
    static u8 h[1024];
    static bool up;
    if (!up) {
        for (int i = 1; i < T_COUNT; i++) {
            u32 k = 5381;
            for (const char *p = NAMES[i]; *p; p++) k = k * 33 + (u8)*p;
            k &= 1023;
            while (h[k]) k = (k + 1) & 1023;
            h[k] = i;
        }
        up = true;
    }
    u32 k = 5381;
    for (int i = 0; i < n; i++) k = k * 33 + (u8)s[i];
    for (k &= 1023; h[k]; k = (k + 1) & 1023)
        if ((int)strlen(NAMES[h[k]]) == n && !memcmp(NAMES[h[k]], s, n)) return h[k];
    return T_NONE;
}

_Static_assert(T_COUNT < 256, "tags fit into a byte");

const char *attr(const struct node *n, const char *name) {
    for (const struct attr *a = n->attrs; a; a = a->next)
        if (!strcmp(a->name, name)) return a->val;
    return NULL;
}

struct node *next_node(struct node *n, struct node *root) {
    if (n->first) return n->first;
    while (n != root && !n->next) n = n->parent;
    return n == root ? NULL : n->next;
}

static void append(struct node *p, struct node *n) {
    n->parent = p;
    n->prev = p->last;
    if (p->last) p->last->next = n;
    else p->first = n;
    p->last = n;
}

#define SET(...) \
    (u8[T_COUNT]) { __VA_ARGS__ }
static const u8 VOID[T_COUNT] = { [T_area] = 1,
    [T_base] = 1,
    [T_br] = 1,
    [T_col] = 1,
    [T_embed] = 1,
    [T_hr] = 1,
    [T_img] = 1,
    [T_input] = 1,
    [T_link] = 1,
    [T_meta] = 1,
    [T_param] = 1,
    [T_source] = 1,
    [T_track] = 1,
    [T_wbr] = 1,
    [T_frame] = 1 };
static const u8 CLOSE_P[T_COUNT] = { [T_address] = 1,
    [T_article] = 1,
    [T_aside] = 1,
    [T_blockquote] = 1,
    [T_center] = 1,
    [T_details] = 1,
    [T_dialog] = 1,
    [T_dir] = 1,
    [T_div] = 1,
    [T_dl] = 1,
    [T_dd] = 1,
    [T_dt] = 1,
    [T_fieldset] = 1,
    [T_figcaption] = 1,
    [T_figure] = 1,
    [T_footer] = 1,
    [T_form] = 1,
    [T_h1] = 1,
    [T_h2] = 1,
    [T_h3] = 1,
    [T_h4] = 1,
    [T_h5] = 1,
    [T_h6] = 1,
    [T_header] = 1,
    [T_hgroup] = 1,
    [T_hr] = 1,
    [T_li] = 1,
    [T_main] = 1,
    [T_menu] = 1,
    [T_nav] = 1,
    [T_ol] = 1,
    [T_p] = 1,
    [T_pre] = 1,
    [T_search] = 1,
    [T_section] = 1,
    [T_summary] = 1,
    [T_table] = 1,
    [T_ul] = 1,
    [T_xmp] = 1 };
static const u8 FORMAT[T_COUNT] = { [T_a] = 1,
    [T_b] = 1,
    [T_big] = 1,
    [T_code] = 1,
    [T_em] = 1,
    [T_font] = 1,
    [T_i] = 1,
    [T_s] = 1,
    [T_small] = 1,
    [T_strike] = 1,
    [T_strong] = 1,
    [T_tt] = 1,
    [T_u] = 1,
    [T_span] = 1,
    [T_abbr] = 1,
    [T_cite] = 1,
    [T_kbd] = 1,
    [T_label] = 1,
    [T_mark] = 1,
    [T_q] = 1,
    [T_samp] = 1,
    [T_sub] = 1,
    [T_sup] = 1,
    [T_time] = 1,
    [T_var] = 1,
    [T_del] = 1,
    [T_ins] = 1 };
static const u8 SCOPE[T_COUNT] = { [T_table] = 1,
    [T_td] = 1,
    [T_th] = 1,
    [T_caption] = 1,
    [T_button] = 1,
    [T_object] = 1,
    [T_html] = 1,
    [T_template] = 1,
    [T_svg] = 1 };

struct parse {
    struct arena *a;
    struct node *html, *head, *body, *open[600];
    int n;
    bool in_body, svg;
};

static struct node *cur(struct parse *p) { return p->open[p->n - 1]; }

static struct node *make(struct parse *p, int tag, const char *name, struct attr *at) {
    struct node *n = get(p->a, sizeof(*n));
    n->tag = tag;
    n->name = tag ? NAMES[tag] : name;
    n->attrs = at;
    if (at) {
        n->id = attr(n, "id");
        n->cls = attr(n, "class");
        if (attr(n, "open")) n->flags |= NF_OPEN;
    }
    return n;
}

static struct node *push(struct parse *p, struct node *n) {
    append(cur(p), n);
    if (p->n < LEN(p->open)) p->open[p->n++] = n;
    return n;
}

static bool pop_to(struct parse *p, const u8 *want, const u8 *stop) {
    for (int i = p->n - 1; i > 0; i--) {
        int t = p->open[i]->tag;
        if (want[t]) {
            p->n = i;
            return true;
        }
        if (stop && stop[t]) return false;
    }
    return false;
}

static void need_body(struct parse *p) {
    if (p->in_body) return;
    p->in_body = true;
    p->n = 1;
    if (!p->body) {
        p->body = make(p, T_body, NULL, NULL);
        append(p->html, p->body);
    }
    p->open[p->n++] = p->body;
}

static void start(struct parse *p, int t, const char *name, struct attr *at, bool self) {
    if (p->svg) {
        struct node *n = make(p, t, name, at);
        if (self) append(cur(p), n);
        else push(p, n);
        return;
    }
    if (t == T_html) {
        for (struct attr *a = at, *x; a; a = x) {
            x = a->next;
            if (!attr(p->html, a->name)) {
                a->next = p->html->attrs;
                p->html->attrs = a;
            }
        }
        p->html->id = attr(p->html, "id");
        p->html->cls = attr(p->html, "class");
        return;
    }
    if (t == T_head) return;
    if (t == T_body) {
        bool had = p->body != NULL;
        need_body(p);
        if (!had || !p->body->attrs) {
            p->body->attrs = at;
            p->body->id = attr(p->body, "id");
            p->body->cls = attr(p->body, "class");
        }
        return;
    }
    static const u8 HEAD[T_COUNT] = { [T_title] = 1,
        [T_meta] = 1,
        [T_link] = 1,
        [T_style] = 1,
        [T_script] = 1,
        [T_base] = 1,
        [T_noscript] = 1,
        [T_template] = 1 };
    if (!p->in_body && !(t && HEAD[t]) && !(p->n > 2)) need_body(p);
    if (t == T_image) t = T_img;
    if (CLOSE_P[t]) pop_to(p, SET([T_p] = 1), SCOPE);
    if (t >= T_h1 && t <= T_h6 && cur(p)->tag >= T_h1 && cur(p)->tag <= T_h6) p->n--;
    switch (t) {
    case T_li:
        pop_to(p, SET([T_li] = 1),
            SET([T_ul] = 1, [T_ol] = 1, [T_menu] = 1, [T_dir] = 1, [T_table] = 1, [T_td] = 1, [T_th] = 1,
                [T_html] = 1));
        break;
    case T_dd:
    case T_dt:
        pop_to(p, SET([T_dd] = 1, [T_dt] = 1), SET([T_dl] = 1, [T_table] = 1, [T_td] = 1, [T_th] = 1, [T_html] = 1));
        break;
    case T_option:
    case T_optgroup:
        pop_to(p, SET([T_option] = 1), SET([T_select] = 1, [T_optgroup] = t == T_option));
        if (t == T_optgroup) pop_to(p, SET([T_optgroup] = 1), SET([T_select] = 1));
        break;
    case T_a: pop_to(p, SET([T_a] = 1), SCOPE); break;
    case T_button: pop_to(p, SET([T_button] = 1), SET([T_table] = 1, [T_td] = 1, [T_th] = 1)); break;
    case T_tr:
        pop_to(p, SET([T_tr] = 1), SET([T_table] = 1));
        pop_to(p, SET([T_caption] = 1), SET([T_table] = 1));
        break;
    case T_td:
    case T_th:
        pop_to(p, SET([T_td] = 1, [T_th] = 1), SET([T_table] = 1, [T_tr] = 1));
        if (cur(p)->tag == T_table || cur(p)->tag == T_tbody || cur(p)->tag == T_thead || cur(p)->tag == T_tfoot)
            push(p, make(p, T_tr, NULL, NULL));
        break;
    case T_tbody:
    case T_thead:
    case T_tfoot:
    case T_caption:
    case T_colgroup:
        pop_to(
            p, SET([T_tbody] = 1, [T_thead] = 1, [T_tfoot] = 1, [T_caption] = 1, [T_colgroup] = 1), SET([T_table] = 1));
        break;
    }
    struct node *n = make(p, t, name, at);
    if (VOID[t] || (self && t == T_NONE)) append(cur(p), n);
    else push(p, n);
    if (t == T_svg) {
        p->svg = true;
        if (self) {
            p->n--;
            p->svg = false;
        }
    }
}

static void end(struct parse *p, int t, const char *name) {
    if (p->svg) {
        for (int i = p->n - 1; i > 0; i--) {
            struct node *k = p->open[i];
            bool hit = t ? k->tag == t : !strcmp(k->name, name);
            if (hit) {
                p->n = i;
                if (k->tag == T_svg) p->svg = false;
                return;
            }
            if (k->tag == T_svg) return;
        }
        return;
    }
    if (t == T_br) {
        need_body(p);
        append(cur(p), make(p, T_br, NULL, NULL));
        return;
    }
    if (t == T_html || t == T_body || (t && VOID[t])) return;
    if (t == T_head) {
        if (!p->in_body) p->n = 2;
        return;
    }
    int i = p->n - 1;
    for (; i > 0; i--) {
        struct node *k = p->open[i];
        if (t ? k->tag == t || (t >= T_h1 && t <= T_h6 && k->tag >= T_h1 && k->tag <= T_h6)
              : !k->tag && !strcmp(k->name, name))
            break;
        if (t && FORMAT[t] ? SCOPE[k->tag]
                           : (k->tag == T_table && t != T_table) ||
                    ((k->tag == T_td || k->tag == T_th) && t != T_table && t != T_tr && t != T_tbody && t != T_thead &&
                        t != T_tfoot)) {
            return;
        }
    }
    if (i <= 0) {
        if (t == T_p) {
            need_body(p);
            append(cur(p), make(p, T_p, NULL, NULL));
        }
        return;
    }
    if (p->open[i] == p->body || p->open[i] == p->head) return;
    if (t && FORMAT[t]) {
        struct node *again[16];
        int m = 0;
        bool ok = true;
        for (int k = i + 1; k < p->n; k++) {
            if (!FORMAT[p->open[k]->tag]) ok = false;
            else if (m < LEN(again)) again[m++] = p->open[k];
        }
        if (!ok) {
            int k = p->n - 1;
            (void)k;
            p->n = i;
            return;
        }
        p->n = i;
        for (int k = 0; k < m; k++) push(p, make(p, again[k]->tag, NULL, again[k]->attrs));
        return;
    }
    p->n = i;
}

static void text_node(struct parse *p, const char *s, int n, bool raw) {
    if (!n) return;
    bool blank = true;
    for (int i = 0; i < n && blank; i++) blank = isspace((u8)s[i]);
    if (blank && !p->in_body && p->n <= 2) return;
    if (!blank && !p->in_body && p->n <= 2) need_body(p);
    int t = cur(p)->tag;
    if (blank &&
        (t == T_table || t == T_tbody || t == T_tr || t == T_thead || t == T_tfoot || t == T_ul || t == T_ol ||
            t == T_select || t == T_dl))
        return;
    struct node *k = get(p->a, sizeof(*k));
    k->text_node = 1;
    k->name = "#text";
    if (raw) {
        k->text = keep(p->a, s, n);
        k->len = strlen(k->text);
    } else k->text = decode(p->a, s, n, &k->len, false);
    append(cur(p), k);
}

struct node *html_parse(struct arena *a, const char *s, size_t n, bool *quirks) {
    if (quirks) {
        size_t k = 0;
        while (k < n && (isspace((u8)s[k]) || (n - k > 4 && !memcmp(s + k, "<!--", 4))))
            if (s[k] == '<') {
                const char *e = memmem(s + k, n - k, "-->", 3);
                k = e ? (size_t)(e - s) + 3 : n;
            } else k++;
        *quirks = !(n - k > 9 && !strncasecmp(s + k, "<!doctype", 9));
    }
    struct parse *p = calloc(1, sizeof(*p));
    p->a = a;
    p->html = make(p, T_html, NULL, NULL);
    p->open[p->n++] = p->html;
    p->head = make(p, T_head, NULL, NULL);
    append(p->html, p->head);
    p->open[p->n++] = p->head;
    size_t i = 0, from = 0;
#define FLUSH(z) text_node(p, s + from, (z) - from, false)
    while (i < n) {
        if (s[i] != '<') {
            i++;
            continue;
        }
        if (i + 1 >= n) {
            i++;
            continue;
        }
        char c = s[i + 1];
        if (c == '!' || c == '?') {
            FLUSH(i);
            if (i + 3 < n && s[i + 2] == '-' && s[i + 3] == '-') {
                const char *e = i + 4 < n ? memmem(s + i + 4, n - i - 4, "-->", 3) : NULL;
                if (!e && i + 4 < n && s[i + 4] == '>') e = s + i + 2;
                i = e ? (size_t)(e - s) + 3 : n;
            } else if (p->svg && n - i > 9 && !memcmp(s + i, "<![CDATA[", 9)) {
                const char *e = memmem(s + i, n - i, "]]>", 3);
                size_t z = e ? (size_t)(e - s) : n;
                text_node(p, s + i + 9, z - i - 9, true);
                i = e ? z + 3 : n;
            } else {
                while (i < n && s[i] != '>') i++;
                if (i < n) i++;
            }
            from = i;
            continue;
        }
        bool close = c == '/';
        size_t j = i + 1 + close;
        if (j >= n || !isalpha((u8)s[j])) {
            i++;
            continue;
        }
        FLUSH(i);
        char nm[64];
        int k = 0;
        while (j < n && !isspace((u8)s[j]) && s[j] != '>' && s[j] != '/') {
            if (k < 63) nm[k++] = p->svg ? s[j] : tolower((u8)s[j]);
            j++;
        }
        nm[k] = 0;
        int t = tag_of(nm, k);
        if (p->svg && !t) {
            char lo[64];
            for (int q = 0; q <= k; q++) lo[q] = tolower((u8)nm[q]);
            if (!strcmp(lo, "svg")) t = T_svg;
        }
        struct attr *first = NULL, **tail = &first;
        bool self = false;
        int cnt = 0;
        while (j < n && s[j] != '>') {
            if (isspace((u8)s[j]) || s[j] == '/') {
                self = s[j] == '/';
                j++;
                continue;
            }
            self = false;
            size_t b = j;
            while (j < n && !isspace((u8)s[j]) && s[j] != '=' && s[j] != '>' &&
                !(s[j] == '/' && j + 1 < n && s[j + 1] == '>'))
                j++;
            int l = j - b;
            if (!l) {
                j++;
                continue;
            }
            char *an = keep(a, s + b, l);
            if (!p->svg)
                for (char *q = an; *q; q++) *q = tolower((u8)*q);
            while (j < n && isspace((u8)s[j])) j++;
            const char *v = "";
            if (j < n && s[j] == '=') {
                j++;
                while (j < n && isspace((u8)s[j])) j++;
                if (j < n && (s[j] == '"' || s[j] == '\'')) {
                    char q = s[j++];
                    b = j;
                    const char *e = memchr(s + j, q, n - j);
                    j = e ? (size_t)(e - s) : n;
                    v = decode(a, s + b, j - b, NULL, true);
                    if (j < n) j++;
                } else {
                    b = j;
                    while (j < n && !isspace((u8)s[j]) && s[j] != '>') j++;
                    v = decode(a, s + b, j - b, NULL, true);
                }
            }
            if (!close && ++cnt < 200) {
                bool dup = false;
                for (struct attr *q = first; q && !dup; q = q->next) dup = !strcmp(q->name, an);
                if (!dup) {
                    struct attr *q = get(a, sizeof(*q));
                    q->name = an;
                    q->val = v;
                    *tail = q;
                    tail = &q->next;
                }
            }
        }
        i = from = j < n ? j + 1 : n;
        if (close) {
            end(p, t, nm);
            continue;
        }
        bool svg = p->svg;
        start(p, t, t ? NULL : keep(a, nm, k), first, self);
        if (svg) continue;
        // everything up to the end tag is text
        if (t == T_script || t == T_style || t == T_textarea || t == T_title || t == T_xmp || t == T_iframe ||
            t == T_noframes || t == T_plaintext) {
            if (t == T_plaintext) {
                text_node(p, s + i, n - i, true);
                i = from = n;
                break;
            }
            size_t z = i;
            while (z < n) {
                const char *e = memchr(s + z, '<', n - z);
                if (!e) {
                    z = n;
                    break;
                }
                z = e - s;
                if (z + 2 + k <= n && s[z + 1] == '/' && !strncasecmp(s + z + 2, nm, k) &&
                    (z + 2 + k == n || !isalnum((u8)s[z + 2 + k])))
                    break;
                z++;
            }
            size_t b = i;
            if (t == T_textarea && b < z && s[b] == '\n') b++;
            if (t != T_script) text_node(p, s + b, z - b, t != T_textarea && t != T_title);
            struct node *me = cur(p);
            if (me->tag == t) p->n--;
            while (z < n && s[z] != '>') z++;
            i = from = z < n ? z + 1 : n;
        } else if (t == T_pre && i < n && s[i] == '\n') from = ++i;
    }
    FLUSH(n);
    if (!p->body) need_body(p);
    struct node *r = p->html;
    free(p);
    return r;
}

// ---- Markdown -----------------------------------------------------------------------------------
void put(struct str *o, const char *s, int n) {
    if (n < 0) n = strlen(s);
    if (o->n + n + 1 > o->cap) o->b = realloc(o->b, o->cap = (o->n + n) * 2 + 1024);
    memcpy(o->b + o->n, s, n);
    o->n += n;
    o->b[o->n] = 0;
}

void esc(struct str *o, const char *s, int n) {
    if (n < 0) n = strlen(s);
    for (int i = 0; i < n; i++)
        if (s[i] == '<') put(o, "&lt;", 4);
        else if (s[i] == '>') put(o, "&gt;", 4);
        else if (s[i] == '&') put(o, "&amp;", 5);
        else if (s[i] == '"') put(o, "&quot;", 6);
        else put(o, s + i, 1);
}

void putf(struct str *o, const char *f, ...) {
    char b[4096];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(b, sizeof(b), f, ap);
    va_end(ap);
    put(o, b, MIN(n, (int)sizeof(b) - 1));
}

// "[name]: address" lines, used by [text][name]
struct mdref {
    const char *name, *url;
    int nn, nu;
};
static _Thread_local struct mdref *md_ref;
static _Thread_local int md_nref;

static bool md_def(const char *s, int a, int e, struct mdref *r) {  // s[a..e) is such a line
    if (s[a] != '[' || (a + 1 < e && s[a + 1] == '^')) return false;
    int j = a + 1;
    while (j < e && s[j] != ']') j++;
    if (j + 1 >= e || s[j + 1] != ':' || j == a + 1) return false;
    *r = (struct mdref){ .name = s + a + 1, .nn = j - a - 1 };
    for (j += 2; j < e && s[j] == ' ';) j++;
    if (j < e && s[j] == '<') j++;
    r->url = s + j;
    while (j < e && !strchr(" >\r\t", s[j])) j++;
    r->nu = s + j - r->url;
    return r->nu > 0;
}

static const struct mdref *md_find(const char *s, int n) {
    for (int i = 0; i < md_nref; i++)
        if (md_ref[i].nn == n && !strncasecmp(md_ref[i].name, s, n)) return &md_ref[i];
    return NULL;
}

static void inline_md(struct str *o, const char *s, int n, int depth) {
    for (int i = 0; i < n;) {
        char c = s[i];
        if (c == '\\' && i + 1 < n && ispunct((u8)s[i + 1])) {
            esc(o, s + i + 1, 1);
            i += 2;
            continue;
        }
        if (c == '`') {
            int m = 1;
            while (i + m < n && s[i + m] == '`') m++;
            int j = i + m;
            while (j + m <= n && memcmp(s + j, s + i, m)) j++;
            if (j + m <= n) {
                put(o, "<code>", 6);
                esc(o, s + i + m, j - i - m);
                put(o, "</code>", 7);
                i = j + m;
                continue;
            }
        }
        if (c == '*' && i + 6 < n && s[i + 1] == '*' && s[i + 2] == '*' && s[i + 3] != ' ' && s[i + 3] != '*' &&
            depth < 6) {
            int j = i + 3;
            while (j + 2 < n && memcmp(s + j, "***", 3)) j++;
            if (j + 2 < n) {
                put(o, "<strong><em>", -1);
                inline_md(o, s + i + 3, j - i - 3, depth + 1);
                put(o, "</em></strong>", -1);
                i = j + 3;
                continue;
            }
        }
        if ((c == '*' || c == '_') && depth < 6) {
            int m = i + 1 < n && s[i + 1] == c ? 2 : 1, j = i + m;
            if (j < n && s[j] != ' ' && !(c == '_' && i && isalnum((u8)s[i - 1]))) {
                while (j < n &&
                    !(s[j] == c && s[j - 1] != ' ' &&
                        (m == 1 ? !(j + 1 < n && s[j + 1] == c) || 0 : j + 1 < n && s[j + 1] == c)))
                    j++;
                if (j < n && j > i + m) {
                    put(o, m == 2 ? "<strong>" : "<em>", -1);
                    inline_md(o, s + i + m, j - i - m, depth + 1);
                    put(o, m == 2 ? "</strong>" : "</em>", -1);
                    i = j + m;
                    continue;
                }
            }
        }
        if (c == '~' && i + 1 < n && s[i + 1] == '~') {
            int j = i + 2;
            while (j + 1 < n && !(s[j] == '~' && s[j + 1] == '~')) j++;
            if (j + 1 < n) {
                put(o, "<del>", 5);
                inline_md(o, s + i + 2, j - i - 2, depth + 1);
                put(o, "</del>", 6);
                i = j + 2;
                continue;
            }
        }
        if ((c == '[' || (c == '!' && i + 1 < n && s[i + 1] == '[')) && depth < 6) {
            bool img = c == '!';
            int b = i + 1 + img, j = b, d = 1;
            while (j < n && d) {
                d += s[j] == '[';
                d -= s[j] == ']';
                j++;
            }
            if (!d && j < n && s[j] == '(') {
                int e = j + 1, z = e, q = 1;
                while (z < n && q) {
                    q += s[z] == '(';
                    q -= s[z] == ')';
                    z++;
                }
                if (!q) {
                    int l = z - 1 - e, ul = 0;
                    while (ul < l && s[e + ul] != ' ') ul++;
                    put(o, img ? "<img src=\"" : "<a href=\"", -1);
                    esc(o, s + e, ul);
                    put(o, "\"", 1);
                    if (img) {
                        put(o, " alt=\"", 6);
                        esc(o, s + b, j - 1 - b);
                        put(o, "\">", 2);
                    } else {
                        put(o, ">", 1);
                        inline_md(o, s + b, j - 1 - b, depth + 1);
                        put(o, "</a>", 4);
                    }
                    i = z;
                    continue;
                }
            }
            if (!d && md_nref) {  // [text][name], [name][] or [name]; "[name]: address" stands somewhere else
                int e = j, f = b, l = j - 1 - b;
                if (j < n && s[j] == '[') {
                    while (e < n && s[e] != ']') e++;
                    if (e < n) {
                        if (e > j + 1) f = j + 1, l = e - j - 1;
                        e++;
                    } else e = j;
                }
                const struct mdref *r = md_find(s + f, l);
                if (r) {
                    put(o, img ? "<img src=\"" : "<a href=\"", -1);
                    esc(o, r->url, r->nu);
                    put(o, img ? "\" alt=\"" : "\">", -1);
                    if (img) {
                        esc(o, s + b, j - 1 - b);
                        put(o, "\">", 2);
                    } else {
                        inline_md(o, s + b, j - 1 - b, depth + 1);
                        put(o, "</a>", 4);
                    }
                    i = e;
                    continue;
                }
            }
        }
        if (c == '<' && i + 1 < n && (isalpha((u8)s[i + 1]) || s[i + 1] == '/')) {
            const char *e = memchr(s + i, '>', n - i);
            if (e) {
                int l = e - s - i + 1;
                if (l > 9 && !memcmp(s + i + 1, "http", 4)) {
                    put(o, "<a href=\"", 9);
                    esc(o, s + i + 1, l - 2);
                    put(o, "\">", 2);
                    esc(o, s + i + 1, l - 2);
                    put(o, "</a>", 4);
                } else put(o, s + i, l);
                i += l;
                continue;
            }
        }
        if (c == 'h' && n - i > 8 && (!memcmp(s + i, "http://", 7) || !memcmp(s + i, "https://", 8)) &&
            (!i || !isalnum((u8)s[i - 1]))) {
            int j = i;
            while (j < n && !isspace((u8)s[j]) && !strchr("<>)\"", s[j])) j++;
            while (j > i && strchr(".,;:!?", s[j - 1])) j--;
            put(o, "<a href=\"", 9);
            esc(o, s + i, j - i);
            put(o, "\">", 2);
            esc(o, s + i, j - i);
            put(o, "</a>", 4);
            i = j;
            continue;
        }
        if (c == '\n') {
            if (i >= 2 && s[i - 1] == ' ' && s[i - 2] == ' ') put(o, "<br>", 4);
            put(o, "\n", 1);
            i++;
            continue;
        }
        if (c == '&') {
            u32 cp[2];
            int m = html_entity(s + i, n - i, cp);
            if (m) {
                put(o, s + i, m);
                i += m;
                continue;
            }
        }
        esc(o, s + i, 1);
        i++;
    }
}

static void blocks(struct str *o, const char *s, int n, int depth);

static int line_end(const char *s, int i, int n) {
    const char *e = memchr(s + i, '\n', n - i);
    return e ? e - s : n;
}

static int spaces(const char *s, int i, int n) {
    int k = 0;
    while (i + k < n && s[i + k] == ' ') k++;
    return k;
}

static int bullet(const char *s, int i, int n, bool *num) {
    int k = i;
    *num = false;
    if (k < n && strchr("-*+", s[k]) && k + 1 < n && s[k + 1] == ' ') return 2;
    while (k < n && isdigit((u8)s[k])) k++;
    if (k > i && k - i < 10 && k + 1 < n && (s[k] == '.' || s[k] == ')') && s[k + 1] == ' ') {
        *num = true;
        return k - i + 2;
    }
    return 0;
}

static void row_md(struct str *o, const char *s, int n, const char *tag, const char *al) {
    int i = 0, col = 0;
    while (i < n && s[i] == ' ') i++;
    if (i < n && s[i] == '|') i++;
    while (n > i && (s[n - 1] == ' ' || s[n - 1] == '|' || s[n - 1] == '\r')) n--;
    put(o, "<tr>", 4);
    while (i <= n) {
        int j = i;
        bool code = false;
        while (j < n && (s[j] != '|' || code)) {
            if (s[j] == '`') code = !code;
            if (s[j] == '\\') j++;
            j++;
        }
        j = MIN(j, n);
        int a = i, b = j;
        while (a < b && s[a] == ' ') a++;
        while (b > a && s[b - 1] == ' ') b--;
        put(o, "<", 1);
        put(o, tag, -1);
        char at = col < 32 ? al[col++] : 0;
        put(o, at == 'r' ? " style=\"text-align:right\">" : at == 'c' ? " style=\"text-align:center\">" : ">", -1);
        struct str t = { 0 };
        for (int q = a; q < b; q++)
            if (!(s[q] == '\\' && q + 1 < b && s[q + 1] == '|')) put(&t, s + q, 1);
        if (t.n) inline_md(o, t.b, t.n, 0);
        free(t.b);
        put(o, "</", 2);
        put(o, tag, -1);
        put(o, ">", 1);
        if (j >= n) break;
        i = j + 1;
    }
    put(o, "</tr>\n", 6);
}

static void blocks(struct str *o, const char *s, int n, int depth) {
    for (int i = 0; i < n;) {
        int e = line_end(s, i, n), sp = spaces(s, i, e), a = i + sp;
        if (a >= e || (e - a == 1 && s[a] == '\r')) {
            i = e + 1;
            continue;
        }
        bool num;
        struct mdref def;
        if (sp < 4 && md_nref && md_def(s, a, e, &def)) {
            i = e + 1;
            continue;
        }
        if (e - a >= 3 && (!memcmp(s + a, "```", 3) || !memcmp(s + a, "~~~", 3))) {
            char f[4] = { s[a], s[a], s[a], 0 };
            put(o, "<pre><code>", 11);
            i = e + 1;
            while (i < n) {
                int z = line_end(s, i, n), k = spaces(s, i, z);
                if (z - i - k >= 3 && !memcmp(s + i + k, f, 3)) {
                    i = z + 1;
                    break;
                }
                k = MIN(k, sp);
                esc(o, s + i + k, z - i - k);
                put(o, "\n", 1);
                i = z + 1;
            }
            put(o, "</code></pre>\n", 14);
            continue;
        }
        if (s[a] == '#') {
            int k = 0;
            while (a + k < e && s[a + k] == '#') k++;
            if (k <= 6 && a + k < e && s[a + k] == ' ') {
                int z = e;
                while (z > a + k && (s[z - 1] == '#' || s[z - 1] == ' ' || s[z - 1] == '\r')) z--;
                char id[80];
                int m = 0;
                for (int q = a + k + 1; q < z && m < 78; q++)
                    if (isalnum((u8)s[q]) || (u8)s[q] >= 128 || s[q] == '_' || s[q] == '-') id[m++] = tolower((u8)s[q]);
                    else if (s[q] == ' ') id[m++] = '-';
                id[m] = 0;
                put(o, sfmt("<h%d id=\"%s\">", k, id), -1);
                inline_md(o, s + a + k + 1, MAX(z - a - k - 1, 0), 0);
                put(o, sfmt("</h%d>\n", k), -1);
                i = e + 1;
                continue;
            }
        }
        if (strchr("-*_", s[a])) {
            int k = 0, q = a;
            while (q < e && (s[q] == s[a] || s[q] == ' ' || s[q] == '\r')) k += s[q++] == s[a];
            if (q == e && k >= 3) {
                put(o, "<hr>\n", 5);
                i = e + 1;
                continue;
            }
        }
        if (s[a] == '>' && depth < 12) {
            struct str q = { 0 };
            put(&q, "", 0);
            while (i < n) {
                int z = line_end(s, i, n), k = i + spaces(s, i, z);
                if (k >= z) break;
                if (s[k] == '>') {
                    k++;
                    if (k < z && s[k] == ' ') k++;
                }
                put(&q, s + k, z - k);
                put(&q, "\n", 1);
                i = z + 1;
            }
            put(o, "<blockquote>\n", 13);
            blocks(o, q.b, q.n, depth + 1);
            put(o, "</blockquote>\n", 14);
            free(q.b);
            continue;
        }
        // an item: its first line and everything that is indented below it
        int bl = bullet(s, a, e, &num);
        if (bl && depth < 12) {
            bool ord = num;
            int from = ord ? atoi(s + a) : 1;
            if (from != 1) putf(o, "<ol start=\"%d\">\n", from);
            else put(o, ord ? "<ol>\n" : "<ul>\n", 5);
            while (i < n) {
                int z = line_end(s, i, n), k = spaces(s, i, z);
                bool q;
                int m = k >= sp && k < sp + 4 ? bullet(s, i + k, z, &q) : 0;
                if (!m || q != ord) break;
                int ind = k + m;
                struct str it = { 0 };
                put(&it, s + i + ind, MAX(z - i - ind, 0));
                put(&it, "\n", 1);
                i = z + 1;
                bool loose = false;
                while (i < n) {
                    z = line_end(s, i, n);
                    k = spaces(s, i, z);
                    if (i + k >= z) {
                        int y = z + 1;
                        while (y < n && y + spaces(s, y, n) < n && s[y + spaces(s, y, n)] == '\n')
                            y = line_end(s, y, n) + 1;
                        if (y < n && spaces(s, y, n) >= ind) {
                            put(&it, "\n", 1);
                            loose = true;
                            i = z + 1;
                            continue;
                        }
                        break;
                    }
                    bool q2;
                    if (k < ind && (bullet(s, i + k, z, &q2) || k < 2)) break;
                    k = MIN(k, ind);
                    put(&it, s + i + k, z - i - k);
                    put(&it, "\n", 1);
                    i = z + 1;
                }
                const char *b = it.b;
                int bn = it.n;
                put(o, "<li>", 4);
                if (bn > 3 && b[0] == '[' && b[2] == ']') {
                    put(o, b[1] == ' ' ? "☐ " : "☑ ", -1);
                    b += 4;
                    bn -= 4;
                }
                struct str in = { 0 };
                put(&in, "", 0);
                blocks(&in, b, bn, depth + 1);
                if (!loose && in.n > 7 && !memcmp(in.b, "<p>", 3)) {
                    char *pe = strstr(in.b, "</p>");
                    if (pe) {
                        put(o, in.b + 3, pe - in.b - 3);
                        put(o, pe + 4, -1);
                    } else put(o, in.b, in.n);
                } else put(o, in.b, in.n);
                free(in.b);
                free(it.b);
                put(o, "</li>\n", 6);
                while (i < n && s[i] == '\n') {
                    int y = i;
                    while (y < n && s[y] == '\n') y++;
                    bool q3;
                    if (y < n && bullet(s, y + spaces(s, y, n), n, &q3) && spaces(s, y, n) >= sp) i = y;
                    else break;
                }
            }
            put(o, ord ? "</ol>\n" : "</ul>\n", 6);
            continue;
        }
        if (sp >= 4 && depth < 2) {
            put(o, "<pre><code>", 11);
            while (i < n) {
                int z = line_end(s, i, n), k = spaces(s, i, z);
                if (k < 4 && i + k < z) break;
                k = MIN(k, 4);
                esc(o, s + i + k, z - i - k);
                put(o, "\n", 1);
                i = z + 1;
            }
            put(o, "</code></pre>\n", 14);
            continue;
        }
        if (s[a] == '<' && a + 1 < e && (isalpha((u8)s[a + 1]) || s[a + 1] == '!' || s[a + 1] == '/')) {
            while (i < n) {
                int z = line_end(s, i, n);
                if (i + spaces(s, i, z) >= z) break;
                put(o, s + i, z - i);
                put(o, "\n", 1);
                i = z + 1;
            }
            continue;
        }
        if (memchr(s + a, '|', e - a) && e + 1 < n) {
            int z = line_end(s, e + 1, n);
            bool ok = z > e + 1;
            int bars = 0;
            for (int q = e + 1; q < z && ok; q++) {
                ok = strchr("|-: \r", s[q]) != NULL;
                bars += s[q] == '-';
            }
            if (ok && bars) {
                char al[32] = { 0 };
                int c = 0;
                for (int q = e + 1; q < z && c < 32;) {
                    while (q < z && strchr("| \r", s[q])) q++;
                    if (q >= z) break;
                    bool l = s[q] == ':', r = false;
                    while (q < z && s[q] != '|') {
                        if (s[q] == ':') r = true;
                        else if (s[q] == '-') r = false;
                        q++;
                    }
                    al[c++] = r ? l ? 'c' : 'r' : 0;
                }
                put(o, "<table><thead>", 14);
                row_md(o, s + a, e - a, "th", al);
                put(o, "</thead><tbody>\n", 16);
                i = z + 1;
                while (i < n) {
                    z = line_end(s, i, n);
                    if (!memchr(s + i, '|', z - i)) break;
                    row_md(o, s + i, z - i, "td", al);
                    i = z + 1;
                }
                put(o, "</tbody></table>\n", 17);
                continue;
            }
        }
        int z = e;
        while (z < n) {
            int y = z + 1;
            if (y >= n) break;
            int ye = line_end(s, y, n), k = y + spaces(s, y, ye);
            if (k >= ye || s[k] == '#' || s[k] == '>' ||
                (ye - k >= 3 && (!memcmp(s + k, "```", 3) || !memcmp(s + k, "---", 3) || !memcmp(s + k, "===", 3))) ||
                bullet(s, k, ye, &num))
                break;
            z = ye;
        }
        if (z + 1 < n && (s[z + 1] == '=' || s[z + 1] == '-')) {
            int ye = line_end(s, z + 1, n), q = z + 1;
            while (q < ye && s[q] == s[z + 1]) q++;
            if (q == ye && ye - z > 2) {
                put(o, s[z + 1] == '=' ? "<h1>" : "<h2>", 4);
                inline_md(o, s + a, z - a, 0);
                put(o, s[z + 1] == '=' ? "</h1>\n" : "</h2>\n", 6);
                i = ye + 1;
                continue;
            }
        }
        put(o, "<p>", 3);
        inline_md(o, s + a, z - a, 0);
        put(o, "</p>\n", 5);
        i = z + 1;
    }
}

char *markdown_html(const char *s, size_t n) {
    struct str o = { 0 };
    bool fence = false;
    for (int i = 0, e; i < (int)n; i = e + 1) {
        e = line_end(s, i, n);
        int a = i + spaces(s, i, e);
        struct mdref r;
        if (e - a >= 3 && (!memcmp(s + a, "```", 3) || !memcmp(s + a, "~~~", 3))) fence = !fence;
        if (a >= e || fence || a - i > 3 || !md_def(s, a, e, &r)) continue;
        md_ref = realloc(md_ref, (md_nref + 1) * sizeof(*md_ref));
        md_ref[md_nref++] = r;
    }
    put(&o, "", 0);
    blocks(&o, s, n, 0);
    free(md_ref);
    md_ref = NULL;
    md_nref = 0;
    return o.b;
}
