// SPDX-License-Identifier: GPL-3.0-or-later
// Tables of Excel up to 2003: BIFF8 (97 to 2003) and BIFF5 (5.0 and 95) with formulas, looks and charts, of older files
// the values. A file is a row of records (number, length, bytes); long ones go on in CONTINUE records.
#include "ole.h"

struct oldname {
    char *name;
    struct cut src;
    int sheet;
    bool own;  // it exists only in the file
};

struct oldbook {  // where a formula can point to: this file (1), functions of an add-in (2), other files (0)
    int kind, n;
    char **name;
};

struct bif {
    struct book *b;
    struct cut f;
    int ver, cp;
    bool y1904;
    char **sst;
    int nsst;
    struct xf *font;
    int nfont;
    int *xf, nxf;
    u8 *acr;  // centred across the empty cells behind it
    color pal[56];
    struct {
        int id;
        char *code;
    } *fm;
    int nfm;
    struct {
        char *name;
        u32 at;
        int kind, sh;  // sh: our number, -1: not taken
        bool hidden;
    } *sheet;
    int nsheet;
    struct oldbook *bk;
    int nbk;
    struct {
        int bk, a, z;
    } *ref;
    int nref;
    struct oldname *nm;
    int nnm;
    long total;
};

struct brec {
    struct cut f, c;
    size_t at;
    int id;
};

static bool rec(struct brec *r) {
    if (r->at + 4 > r->f.n) return false;
    r->id = g16(r->f, r->at);
    r->c = part_of(r->f, r->at + 4, g16(r->f, r->at + 2));
    r->at += 4 + g16(r->f, r->at + 2);
    return true;
}

enum { R_BOF = 0x809, R_EOF = 10, R_MORE = 0x3C };

static bool bof(const struct brec *r) { return r->id == R_BOF || r->id == 0x409 || r->id == 0x209 || r->id == 9; }

static void skip_part(struct brec *r) {  // up to the end that belongs to the start that was just read
    for (int deep = 1; deep && rec(r);) deep += bof(r) ? 1 : r->id == R_EOF ? -1 : 0;
}

// ---- texts --------------------------------------------------------------------------------------
static char *latin(struct cut c, size_t at, int n) {
    char *o = malloc(MAX(n, 0) * 3 + 1);
    int k = 0;
    for (int i = 0; i < n && at + i < c.n; i++) {
        u8 b = c.b[at + i];
        if (!b) break;
        k += utf8_put(o + k, b < 0x80 ? b : cp_char(1252, b) ? cp_char(1252, b) : b);
    }
    o[k] = 0;
    return o;
}

static char *letters(const struct bif *x, struct cut c, size_t *at, int n) {  // the length has been read
    char *s;
    if (x->ver < 8) {
        struct cut q = part_of(c, *at, n);
        s = cp_text(x->cp, q.b, q.n);
        *at += n;
        return s;
    }
    int fl = g8(c, (*at)++);
    size_t more = 0;
    if (fl & 8) more += 4 * g16(c, *at), *at += 2;
    if (fl & 4) more += g32(c, *at), *at += 4;
    s = fl & 1 ? u16_text(c, *at, n) : latin(c, *at, n);
    *at += (fl & 1 ? 2 : 1) * (size_t)n + more;
    return s;
}

static char *text8(const struct bif *x, struct cut c, size_t *at) {
    int n = g8(c, (*at)++);
    return letters(x, c, at, n);
}

static char *text16(const struct bif *x, struct cut c, size_t *at) {
    int n = g16(c, *at);
    *at += 2;
    return letters(x, c, at, n);
}

static int next_byte(struct brec *r, size_t *i) {  // goes on in the next record; -1: there is none
    while (*i >= r->c.n) {
        if (g16(r->f, r->at) != R_MORE || !rec(r)) return -1;
        *i = 0;
    }
    return r->c.b[(*i)++];
}

static void shared_texts(struct bif *x, struct brec *r) {
    size_t i = 8;
    int n = MIN(g32(r->c, 4), 2000000);
    x->sst = calloc(n + 1, sizeof(char *));
    struct str o = { 0 };
    while (x->sst && x->nsst < n) {
        int a = next_byte(r, &i), b = next_byte(r, &i), fl = next_byte(r, &i);
        if (fl < 0) break;
        int len = a | b << 8;
        long skip = 0;
        if (fl & 8) a = next_byte(r, &i) & 255, skip += 4L * (a | (next_byte(r, &i) & 255) << 8);
        if (fl & 4) {
            u32 v = 0;
            for (int k = 0; k < 4; k++) v |= (u32)(next_byte(r, &i) & 255) << 8 * k;
            skip += v;
        }
        o.n = 0;
        u32 hi = 0;
        for (int k = 0; k < len; k++) {
            if (i >= r->c.n) {  // the next record says again how its letters are written
                int f = next_byte(r, &i);
                if (f < 0) break;
                fl = f;
            }
            u32 u = next_byte(r, &i);
            if (fl & 1) u |= (u32)(next_byte(r, &i) & 255) << 8;
            else if (u >= 0x80 && u < 0xA0 && cp_char(1252, u)) u = cp_char(1252, u);
            if (u >= 0xD800 && u < 0xDC00) {
                hi = u;
                continue;
            }
            if (u >= 0xDC00 && u < 0xE000) u = hi ? 0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00) : 0xFFFD;
            hi = 0;
            char t[8];
            if (u) put(&o, t, utf8_put(t, u));
        }
        while (skip > 0) {
            if (i >= r->c.n) {
                if (next_byte(r, &i) < 0) break;
                skip--;
                continue;
            }
            long k = MIN(skip, (long)(r->c.n - i));
            i += k, skip -= k;
        }
        x->sst[x->nsst++] = strndup(o.n ? o.b : "", o.n);
    }
    free(o.b);
}

// ---- looks --------------------------------------------------------------------------------------
static color ink(const struct bif *x, int i) {  // 0: the usual one
    static const u32 F[] = { 0x000001, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF };
    return i >= 0 && i < 8 ? RGB(F[i]) : i >= 8 && i < 64 ? x->pal[i - 8] : 0;
}

static color fill_of(const struct bif *x, int kind, int fg, int bg) {  // a pattern is mixed into one colour
    static const u8 PART[] = { 0, 100, 50, 75, 25, 50, 50, 50, 50, 50, 50, 25, 25, 25, 25, 25, 25, 12, 6 };
    if (!kind || kind >= LEN(PART)) return 0;
    color f = ink(x, fg), b = ink(x, bg);
    if (kind == 1) return f ? f : fg == 64 ? RGB(0x000001) : 0;
    return mix(b ? b : RGB(0xFFFFFF), f ? f : RGB(0), PART[kind] / 100.0f);
}

static int line_kind(int k) { return !k ? 0 : k == 6 ? 4 : k == 2 || k == 5 ? 2 : k == 1 || k == 7 ? 1 : 3; }

static void a_font(struct bif *x, struct cut c) {
    struct xf o = { .size = CLAMP((g16(c, 0) + 5) / 10, 2, 250) };
    int fl = g16(c, 2);
    size_t at = x->ver < 5 ? 6 : 14;
    o.fl = (fl & 2 ? C_ITALIC : 0) | (fl & 8 ? C_STRIKE : 0);
    if (x->ver >= 5) {
        o.col = ink(x, g16(c, 4));
        if (g16(c, 6) >= 600) o.fl |= C_BOLD;
        if (g8(c, 10)) o.fl |= C_UNDER;
    } else o.fl |= (fl & 1 ? C_BOLD : 0) | (fl & 4 ? C_UNDER : 0);
    if ((o.col & 0xFFFFFF) <= 1) o.col = 0;
    char *s = text8(x, c, &at);
    if (*s) o.font = bk_font(x->b, s);
    free(s);
    x->font = realloc(x->font, (x->nfont + 1) * sizeof(*x->font));
    x->font[x->nfont++] = o;
}

static void an_xf(struct bif *x, struct cut c) {
    int f = g16(c, 0), m = g16(c, 2);
    if (f > 4) f--;  // number 4 does not exist
    struct xf o = { .size = 20 };
    if (f < x->nfont) o = x->font[f];
    int al = g8(c, 6);
    if (x->ver >= 5) {
        static const u8 H[] = { CA_AUTO, CA_LEFT, CA_CENTER, CA_RIGHT, CA_LEFT, CA_LEFT, CA_CENTER, CA_LEFT },
                        V[] = { CV_TOP, CV_MIDDLE, CV_BOTTOM, CV_TOP, CV_TOP };
        o.align = H[al & 7], o.wrap = al >> 3 & 1, o.valign = V[MIN(al >> 4 & 7, 4)];
        int b[4], q[4];
        if (x->ver == 8) {
            u32 u = g32(c, 10), v = g32(c, 14);
            o.indent = g8(c, 8) & 15;
            b[BD_LEFT] = u & 15, b[BD_RIGHT] = u >> 4 & 15, b[BD_TOP] = u >> 8 & 15, b[BD_BOTTOM] = u >> 12 & 15;
            q[BD_LEFT] = u >> 16 & 127, q[BD_RIGHT] = u >> 23 & 127, q[BD_TOP] = v & 127, q[BD_BOTTOM] = v >> 7 & 127;
            o.bg = fill_of(x, v >> 26 & 63, g16(c, 18) & 127, g16(c, 18) >> 7 & 127);
        } else {
            u32 u = g32(c, 8), v = g32(c, 12);
            b[BD_BOTTOM] = u >> 22 & 7, q[BD_BOTTOM] = u >> 25 & 127;
            b[BD_TOP] = v & 7, b[BD_LEFT] = v >> 3 & 7, b[BD_RIGHT] = v >> 6 & 7;
            q[BD_TOP] = v >> 9 & 127, q[BD_LEFT] = v >> 16 & 127, q[BD_RIGHT] = v >> 23 & 127;
            o.bg = fill_of(x, u >> 16 & 63, u & 127, u >> 7 & 127);
        }
        for (int i = 0; i < 4; i++) {
            o.b[i] = line_kind(b[i]);
            if (o.b[i] && !o.bc) o.bc = ink(x, q[i]);
        }
    }
    const char *code = NULL;
    for (int i = 0; i < x->nfm; i++)
        if (x->fm[i].id == m) code = x->fm[i].code;
    if (!code) code = fmt_builtin(m);
    if (m == 14 && month_first) code = "mm/dd/yyyy";
    o.fmt = fmt_id(x->b, code);
    if (x->nxf >= 65000) return;
    x->xf = realloc(x->xf, (x->nxf + 1) * sizeof(int));
    x->acr = realloc(x->acr, x->nxf + 1);
    x->acr[x->nxf] = x->ver >= 5 && (al & 7) == 6;
    if (!x->nxf) {
        x->b->xf[0] = o;
        x->xf[x->nxf++] = 0;
    } else x->xf[x->nxf++] = xf_id(x->b, o);
}

// ---- formulas: from the tokens to the text ------------------------------------------------------
// what the numbers of the functions mean; -1: the token says how many values follow
static const struct {
    u16 no;
    i8 n;
    char name[17];
} FN[] = { { 0, -1, "COUNT" }, { 1, -1, "IF" }, { 2, 1, "ISNA" }, { 3, 1, "ISERROR" }, { 4, -1, "SUM" },
    { 5, -1, "AVERAGE" }, { 6, -1, "MIN" }, { 7, -1, "MAX" }, { 8, -1, "ROW" }, { 9, -1, "COLUMN" }, { 10, 0, "NA" },
    { 11, -1, "NPV" }, { 12, -1, "STDEV" }, { 13, -1, "DOLLAR" }, { 14, -1, "FIXED" }, { 15, 1, "SIN" },
    { 16, 1, "COS" }, { 17, 1, "TAN" }, { 18, 1, "ATAN" }, { 19, 0, "PI" }, { 20, 1, "SQRT" }, { 21, 1, "EXP" },
    { 22, 1, "LN" }, { 23, 1, "LOG10" }, { 24, 1, "ABS" }, { 25, 1, "INT" }, { 26, 1, "SIGN" }, { 27, 2, "ROUND" },
    { 28, -1, "LOOKUP" }, { 29, -1, "INDEX" }, { 30, 2, "REPT" }, { 31, 3, "MID" }, { 32, 1, "LEN" },
    { 33, 1, "VALUE" }, { 34, 0, "TRUE" }, { 35, 0, "FALSE" }, { 36, -1, "AND" }, { 37, -1, "OR" }, { 38, 1, "NOT" },
    { 39, 2, "MOD" }, { 40, 3, "DCOUNT" }, { 41, 3, "DSUM" }, { 42, 3, "DAVERAGE" }, { 43, 3, "DMIN" },
    { 44, 3, "DMAX" }, { 45, 3, "DSTDEV" }, { 46, -1, "VAR" }, { 47, 3, "DVAR" }, { 48, 2, "TEXT" },
    { 49, -1, "LINEST" }, { 50, -1, "TREND" }, { 51, -1, "LOGEST" }, { 52, -1, "GROWTH" }, { 56, -1, "PV" },
    { 57, -1, "FV" }, { 58, -1, "NPER" }, { 59, -1, "PMT" }, { 60, -1, "RATE" }, { 61, 3, "MIRR" }, { 62, -1, "IRR" },
    { 63, 0, "RAND" }, { 64, -1, "MATCH" }, { 65, 3, "DATE" }, { 66, 3, "TIME" }, { 67, 1, "DAY" }, { 68, 1, "MONTH" },
    { 69, 1, "YEAR" }, { 70, -1, "WEEKDAY" }, { 71, 1, "HOUR" }, { 72, 1, "MINUTE" }, { 73, 1, "SECOND" },
    { 74, 0, "NOW" }, { 75, 1, "AREAS" }, { 76, 1, "ROWS" }, { 77, 1, "COLUMNS" }, { 78, -1, "OFFSET" },
    { 82, -1, "SEARCH" }, { 83, 1, "TRANSPOSE" }, { 86, 1, "TYPE" }, { 97, 2, "ATAN2" }, { 98, 1, "ASIN" },
    { 99, 1, "ACOS" }, { 100, -1, "CHOOSE" }, { 101, -1, "HLOOKUP" }, { 102, -1, "VLOOKUP" }, { 105, 1, "ISREF" },
    { 109, -1, "LOG" }, { 111, 1, "CHAR" }, { 112, 1, "LOWER" }, { 113, 1, "UPPER" }, { 114, 1, "PROPER" },
    { 115, -1, "LEFT" }, { 116, -1, "RIGHT" }, { 117, 2, "EXACT" }, { 118, 1, "TRIM" }, { 119, 4, "REPLACE" },
    { 120, -1, "SUBSTITUTE" }, { 121, 1, "CODE" }, { 124, -1, "FIND" }, { 125, -1, "CELL" }, { 126, 1, "ISERR" },
    { 127, 1, "ISTEXT" }, { 128, 1, "ISNUMBER" }, { 129, 1, "ISBLANK" }, { 130, 1, "T" }, { 131, 1, "N" },
    { 140, 1, "DATEVALUE" }, { 141, 1, "TIMEVALUE" }, { 142, 3, "SLN" }, { 143, 4, "SYD" }, { 144, -1, "DDB" },
    { 148, -1, "INDIRECT" }, { 162, 1, "CLEAN" }, { 163, 1, "MDETERM" }, { 164, 1, "MINVERSE" }, { 165, 2, "MMULT" },
    { 167, -1, "IPMT" }, { 168, -1, "PPMT" }, { 169, -1, "COUNTA" }, { 183, -1, "PRODUCT" }, { 184, 1, "FACT" },
    { 189, 3, "DPRODUCT" }, { 190, 1, "ISNONTEXT" }, { 193, -1, "STDEVP" }, { 194, -1, "VARP" }, { 195, 3, "DSTDEVP" },
    { 196, 3, "DVARP" }, { 197, -1, "TRUNC" }, { 198, 1, "ISLOGICAL" }, { 199, 3, "DCOUNTA" }, { 204, -1, "DOLLAR" },
    { 205, -1, "FINDB" }, { 206, -1, "SEARCHB" }, { 207, 4, "REPLACEB" }, { 208, -1, "LEFTB" }, { 209, -1, "RIGHTB" },
    { 210, 3, "MIDB" }, { 211, 1, "LENB" }, { 212, 2, "ROUNDUP" }, { 213, 2, "ROUNDDOWN" }, { 214, 1, "ASC" },
    { 215, 1, "DBCS" }, { 216, -1, "RANK" }, { 219, -1, "ADDRESS" }, { 220, -1, "DAYS360" }, { 221, 0, "TODAY" },
    { 222, -1, "VDB" }, { 227, -1, "MEDIAN" }, { 228, -1, "SUMPRODUCT" }, { 229, 1, "SINH" }, { 230, 1, "COSH" },
    { 231, 1, "TANH" }, { 232, 1, "ASINH" }, { 233, 1, "ACOSH" }, { 234, 1, "ATANH" }, { 235, 3, "DGET" },
    { 244, 1, "INFO" }, { 247, -1, "DB" }, { 252, 2, "FREQUENCY" }, { 261, 1, "ERROR.TYPE" }, { 269, -1, "AVEDEV" },
    { 270, -1, "BETADIST" }, { 271, 1, "GAMMALN" }, { 272, -1, "BETAINV" }, { 273, 4, "BINOMDIST" },
    { 274, 2, "CHIDIST" }, { 275, 2, "CHIINV" }, { 276, 2, "COMBIN" }, { 277, 3, "CONFIDENCE" },
    { 278, 3, "CRITBINOM" }, { 279, 1, "EVEN" }, { 280, 3, "EXPONDIST" }, { 281, 3, "FDIST" }, { 282, 3, "FINV" },
    { 283, 1, "FISHER" }, { 284, 1, "FISHERINV" }, { 285, 2, "FLOOR" }, { 286, 4, "GAMMADIST" }, { 287, 3, "GAMMAINV" },
    { 288, 2, "CEILING" }, { 289, 4, "HYPGEOMDIST" }, { 290, 3, "LOGNORMDIST" }, { 291, 3, "LOGINV" },
    { 292, 3, "NEGBINOMDIST" }, { 293, 4, "NORMDIST" }, { 294, 1, "NORMSDIST" }, { 295, 3, "NORMINV" },
    { 296, 1, "NORMSINV" }, { 297, 3, "STANDARDIZE" }, { 298, 1, "ODD" }, { 299, 2, "PERMUT" }, { 300, 3, "POISSON" },
    { 301, 3, "TDIST" }, { 302, 4, "WEIBULL" }, { 303, 2, "SUMXMY2" }, { 304, 2, "SUMX2MY2" }, { 305, 2, "SUMX2PY2" },
    { 306, 2, "CHITEST" }, { 307, 2, "CORREL" }, { 308, 2, "COVAR" }, { 309, 3, "FORECAST" }, { 310, 2, "FTEST" },
    { 311, 2, "INTERCEPT" }, { 312, 2, "PEARSON" }, { 313, 2, "RSQ" }, { 314, 2, "STEYX" }, { 315, 2, "SLOPE" },
    { 316, 4, "TTEST" }, { 317, -1, "PROB" }, { 318, -1, "DEVSQ" }, { 319, -1, "GEOMEAN" }, { 320, -1, "HARMEAN" },
    { 321, -1, "SUMSQ" }, { 322, -1, "KURT" }, { 323, -1, "SKEW" }, { 324, -1, "ZTEST" }, { 325, 2, "LARGE" },
    { 326, 2, "SMALL" }, { 327, 2, "QUARTILE" }, { 328, 2, "PERCENTILE" }, { 329, -1, "PERCENTRANK" },
    { 330, -1, "MODE" }, { 331, 2, "TRIMMEAN" }, { 332, 2, "TINV" }, { 336, -1, "CONCATENATE" }, { 337, 2, "POWER" },
    { 342, 1, "RADIANS" }, { 343, 1, "DEGREES" }, { 344, -1, "SUBTOTAL" }, { 345, -1, "SUMIF" }, { 346, 2, "COUNTIF" },
    { 347, 1, "COUNTBLANK" }, { 350, 4, "ISPMT" }, { 351, 3, "DATEDIF" }, { 352, 1, "DATESTRING" },
    { 353, 2, "NUMBERSTRING" }, { 354, -1, "ROMAN" }, { 358, -1, "GETPIVOTDATA" }, { 359, -1, "HYPERLINK" },
    { 360, 1, "PHONETIC" }, { 361, -1, "AVERAGEA" }, { 362, -1, "MAXA" }, { 363, -1, "MINA" }, { 364, -1, "STDEVPA" },
    { 365, -1, "VARPA" }, { 366, -1, "STDEVA" }, { 367, -1, "VARA" }, { 368, 1, "BAHTTEXT" } };

struct fx {
    const struct bif *x;
    struct cut c, data;  // the tokens; what belongs to them and stands behind
    size_t at, dat;
    int r, col;
    char *st[256];
    int n;
    bool bad;
};

static void push(struct fx *f, char *s) {
    if (!s || f->n >= LEN(f->st)) {
        f->bad = true;
        free(s);
    } else f->st[f->n++] = s;
}

static char *pop(struct fx *f) {
    if (f->n) return f->st[--f->n];
    f->bad = true;
    return strdup("0");
}

static void cell_put_(struct str *o, int r, int c, bool rr, bool cr) {
    char t[12];
    if (!cr) put(o, "$", 1);
    put(o, t, col_name(t, c));
    if (!rr) put(o, "$", 1);
    put(o, sfmt("%d", r + 1), -1);
}

// a place in a table; rel: how far it is from the cell of the formula
static void ref_put(struct fx *f, struct str *o, size_t at, bool area, bool rel) {
    int r0, r1, c0, c1;
    bool rr0, rr1, cr0, cr1, new_ = f->x->ver == 8;
    if (new_) {
        int k = area ? 2 : 0, a = g16(f->c, at + 2 + k), b = area ? (int)g16(f->c, at + 6) : a;
        r0 = g16(f->c, at), r1 = area ? (int)g16(f->c, at + 2) : r0;
        rr0 = a >> 15, cr0 = a >> 14 & 1, rr1 = b >> 15, cr1 = b >> 14 & 1, c0 = a & 255, c1 = b & 255;
        if (rel && rr0) r0 = (f->r + (i16)r0) & 0xFFFF;
        if (rel && rr1) r1 = (f->r + (i16)r1) & 0xFFFF;
    } else {
        int a = g16(f->c, at), b = area ? (int)g16(f->c, at + 2) : a;
        rr0 = a >> 15, cr0 = a >> 14 & 1, rr1 = b >> 15, cr1 = b >> 14 & 1, r0 = a & 0x3FFF, r1 = b & 0x3FFF;
        c0 = g8(f->c, at + (area ? 4 : 2)), c1 = area ? (int)g8(f->c, at + 5) : c0;
        if (rel && rr0) r0 = (f->r + (r0 & 0x2000 ? r0 - 0x4000 : r0)) & 0x3FFF;
        if (rel && rr1) r1 = (f->r + (r1 & 0x2000 ? r1 - 0x4000 : r1)) & 0x3FFF;
    }
    if (rel && cr0) c0 = (f->col + (i8)c0) & 255;
    if (rel && cr1) c1 = (f->col + (i8)c1) & 255;
    int last = new_ ? 65535 : 16383;
    char t[12];
    if (area && !r0 && r1 == last) {  // whole columns
        if (!cr0) put(o, "$", 1);
        put(o, t, col_name(t, c0));
        put(o, cr1 ? ":" : ":$", -1);
        put(o, t, col_name(t, c1));
        return;
    }
    if (area && !c0 && c1 == 255) {
        put(o, sfmt("%s%d:%s%d", rr0 ? "" : "$", r0 + 1, rr1 ? "" : "$", r1 + 1), -1);
        return;
    }
    cell_put_(o, r0, c0, rr0, cr0);
    if (!area) return;
    put(o, ":", 1);
    cell_put_(o, r1, c1, rr1, cr1);
}

static bool sheet_put(struct fx *f, struct str *o, int a, int z) {  // the name of a table; false: elsewhere, or several
    const struct bif *x = f->x;
    if (a < 0 || a >= x->nsheet || a != z || x->sheet[a].sh < 0) return false;
    put_sheet(o, x->b->s[x->sheet[a].sh]->name);
    return true;
}

static const char *plain_name(const char *s) {
    return !strncmp(s, "_xlfn.", 6) ? s + 6 : !strncmp(s, "_xll.", 5) ? s + 5 : s;
}

static void list_of(struct fx *f, struct str *o) {  // {1,2;3,4}
    int nc = g8(f->data, f->dat) + 1, nr = g16(f->data, f->dat + 1) + 1;
    if (f->x->ver < 8) nc = nc == 1 && !g8(f->data, f->dat) ? 256 : nc - 1, nr--;
    f->dat += 3;
    if ((long)nr * nc > 20000 || nr < 1 || nc < 1) {
        f->bad = true;
        return;
    }
    put(o, "{", 1);
    for (int r = 0; r < nr; r++)
        for (int c = 0; c < nc; c++) {
            if (c || r) put(o, c ? "," : ";", 1);
            int t = g8(f->data, f->dat++);
            if (f->dat > f->data.n) {
                f->bad = true;
                return;
            }
            if (t == 1) put(o, num_str(gf64(f->data, f->dat)), -1);
            else if (t == 2) {
                char *s = f->x->ver == 8 ? text16(f->x, f->data, &f->dat) : text8(f->x, f->data, &f->dat);
                put(o, "\"", 1);
                for (char *p = s; *p; p++) put(o, *p == '"' ? "\"\"" : p, *p == '"' ? 2 : 1);
                put(o, "\"", 1);
                free(s);
                continue;
            } else if (t == 4) put(o, g8(f->data, f->dat) ? "TRUE" : "FALSE", -1);
            else if (t == 16) put(o, "#N/A", 4);
            else put(o, "0", 1);
            f->dat += 8;
        }
    put(o, "}", 1);
}

static const char *error_word(int v) {
    return v == 0 ? "#NULL!"
        : v == 7  ? "#DIV/0!"
        : v == 15 ? "#VALUE!"
        : v == 23 ? "#REF!"
        : v == 29 ? "#NAME?"
        : v == 36 ? "#NUM!"
                  : "#N/A";
}

static void a_call(struct fx *f, const char *name, int n) {
    struct str o = { 0 };
    if (n > f->n) {
        f->bad = true;
        return;
    }
    put(&o, name, -1), put(&o, "(", 1);
    for (int i = f->n - n; i < f->n; i++) {
        if (i > f->n - n) put(&o, ",", 1);
        put(&o, f->st[i], -1), free(f->st[i]);
    }
    f->n -= n;
    put(&o, ")", 1);
    push(f, o.b);
}

// the text of a formula in the cell r, col, or NULL when there is something in it that we do not know
static char *formula_of(const struct bif *x, struct cut c, int len, int r, int col) {
    struct fx f = { .x = x, .c = part_of(c, 0, len), .data = part_of(c, len, SIZE_MAX), .r = r, .col = col };
    static const char *const OP[] = { "+", "-", "*", "/", "^", "&", "<", "<=", "=", ">=", ">", "<>", " ", ",", ":" };
    bool v8 = x->ver == 8;
    while (f.at < f.c.n && !f.bad) {
        int t = g8(f.c, f.at++);
        struct str o = { 0 };
        size_t at = f.at;
        if (t >= 0x20) t = ((t & 0x40 ? t | 0x20 : t) & 0x3F);
        switch (t) {
        case 3 ... 17: {
            char *b = pop(&f), *a = pop(&f);
            if (t == 15) f.bad = true;  // what two areas have in common
            put(&o, a, -1), put(&o, OP[t - 3], -1), put(&o, b, -1);
            free(a), free(b);
            push(&f, o.b);
            break;
        }
        case 0x12:
        case 0x13:
        case 0x14:
        case 0x15: {
            char *a = pop(&f);
            put(&o, t == 0x12 ? "+" : t == 0x13 ? "-" : t == 0x15 ? "(" : "", -1);
            put(&o, a, -1);
            put(&o, t == 0x14 ? "%" : t == 0x15 ? ")" : "", -1);
            free(a);
            push(&f, o.b);
            break;
        }
        case 0x16: push(&f, strdup("")); break;
        case 0x17: {
            char *s = text8(x, f.c, &f.at);
            put(&o, "\"", 1);
            for (char *p = s; *p; p++) put(&o, *p == '"' ? "\"\"" : p, *p == '"' ? 2 : 1);
            put(&o, "\"", 1);
            free(s);
            push(&f, o.b);
            break;
        }
        case 0x19: {
            int fl = g8(f.c, at), w = g16(f.c, at + 1);
            f.at += 3;
            if (fl & 4) f.at += 2 * (w + 1);
            if (fl & 16) a_call(&f, "SUM", 1);
            break;
        }
        case 0x1C: push(&f, strdup(error_word(g8(f.c, f.at++)))); break;
        case 0x1D: push(&f, strdup(g8(f.c, f.at++) ? "TRUE" : "FALSE")); break;
        case 0x1E:
            push(&f, strdup(sfmt("%d", g16(f.c, at))));
            f.at += 2;
            break;
        case 0x1F:
            push(&f, strdup(num_str(gf64(f.c, at))));
            f.at += 8;
            break;
        case 0x20:
            f.at += 7;
            list_of(&f, &o);
            push(&f, o.b);
            break;
        case 0x21:
        case 0x22: {
            int n = t == 0x22 ? g8(f.c, f.at++) & 127 : -1, no = g16(f.c, f.at) & 0x7FFF;
            f.at += 2;
            if (no == 255) {  // the name comes first
                if (n < 1 || n > f.n) {
                    f.bad = true;
                    break;
                }
                char *name = f.st[f.n - n];
                memmove(f.st + f.n - n, f.st + f.n - n + 1, (n - 1) * sizeof(char *));
                f.n--;
                a_call(&f, plain_name(name), n - 1);
                free(name);
                break;
            }
            const char *name = NULL;
            for (int i = 0; i < LEN(FN) && !name; i++)
                if (FN[i].no == no) {
                    name = FN[i].name;
                    if (n < 0) n = FN[i].n;
                }
            if (no == 70 && t == 0x21) n = 1;
            if (!name || n < 0) f.bad = true;
            else a_call(&f, name, n);
            break;
        }
        case 0x23: {
            int i = g16(f.c, at) - 1;
            f.at += v8 ? 4 : 14;
            if (i < 0 || i >= x->nnm || !*x->nm[i].name) f.bad = true;
            else push(&f, strdup(plain_name(x->nm[i].name)));
            break;
        }
        case 0x24:
        case 0x2C:
        case 0x25:
        case 0x2D:
            ref_put(&f, &o, at, t & 1, t >= 0x2C);
            f.at += t & 1 ? (v8 ? 8 : 6) : v8 ? 4 : 3;
            push(&f, o.b);
            break;
        case 0x26:
        case 0x27:
        case 0x28:
            f.at += 6;
            if (t == 0x26) f.dat += 2 + g16(f.data, f.dat) * (v8 ? 8 : 6);
            break;
        case 0x29:
        case 0x2E:
        case 0x2F: f.at += 2; break;
        case 0x2A:
        case 0x2B:
            f.at += t == 0x2B ? (v8 ? 8 : 6) : v8 ? 4 : 3;
            push(&f, strdup("#REF!"));
            break;
        case 0x39: {
            int q = g16(f.c, at), i = g16(f.c, at + (v8 ? 2 : 10)) - 1, bk = -1;
            f.at += v8 ? 6 : 24;
            if (v8) bk = q < x->nref ? x->ref[q].bk : -1;
            else bk = (i16)q > 0 ? (i16)q - 1 : -2;
            if (bk == -2 || (bk >= 0 && bk < x->nbk && x->bk[bk].kind == 1)) {  // a name of this file
                if (i >= 0 && i < x->nnm) push(&f, strdup(plain_name(x->nm[i].name)));
                else f.bad = true;
            } else if (bk >= 0 && bk < x->nbk && i >= 0 && i < x->bk[bk].n && x->bk[bk].kind == 2)
                push(&f, strdup(plain_name(x->bk[bk].name[i])));
            else f.bad = true;
            break;
        }
        case 0x3A:
        case 0x3B:
        case 0x3C:
        case 0x3D: {
            int a = -1, z = -1, size = t & 1 ? (v8 ? 8 : 6) : v8 ? 4 : 3;
            bool own = false;
            if (v8) {
                int q = g16(f.c, at);
                if (q < x->nref && x->ref[q].bk < x->nbk && x->bk[x->ref[q].bk].kind == 1)
                    own = true, a = x->ref[q].a, z = x->ref[q].z;
                f.at += 2;
            } else {
                own = (i16)g16(f.c, at) < 0, a = (i16)g16(f.c, at + 10), z = (i16)g16(f.c, at + 12);
                f.at += 14;
            }
            if (t >= 0x3C || (own && a == 0xFFFF)) put(&o, "#REF!", -1);
            else if (!own || !sheet_put(&f, &o, a, z)) f.bad = true;
            else ref_put(&f, &o, f.at, t & 1, false);
            f.at += size;
            push(&f, o.b ? o.b : strdup(""));
            break;
        }
        default: f.bad = true;
        }
    }
    char *o = !f.bad && f.n == 1 ? f.st[--f.n] : NULL;
    while (f.n) free(f.st[--f.n]);
    if (o && !fm_known(o)) {
        free(o);
        return NULL;
    }
    return o;
}

// a formula that is only a place: the cells of a chart
static bool place_of(const struct bif *x, struct cut c, int here, struct cref *o) {
    char *s = formula_of(x, c, c.n, 0, 0);
    int sh = here;
    struct area g;
    bool ok = s && ref_area(x->b, s, &sh, &g);
    if (ok) *o = (struct cref){ sh, g };
    free(s);
    return ok;
}

// ---- charts -------------------------------------------------------------------------------------
static struct chart *a_chart(struct bif *x, struct brec *r, int sh) {  // up to its end
    struct cset *set = cset_new(64);
    struct chart *k = calloc(1, sizeof(*k));
    k->ref = 1, k->sh = sh, k->kind = CH_COLUMN;
    int n = 0, deep = 0, in = -1, group = 0, kinds[8], own[64] = { 0 }, what = -1, whose = -1, spot = -1, at_deep = 0,
        fmt_deep = 0;
    bool extra[64] = { 0 };
    color area_[64] = { 0 }, line_[64] = { 0 }, part[8] = { 0 };
    char text[120] = "";
    memset(kinds, -1, sizeof(kinds));
    while (rec(r) && r->id != R_EOF) {
        struct cut c = r->c;
        switch (r->id) {
        case 0x1033: deep++; break;
        case 0x1034:
            deep--;
            if (in >= 0 && deep <= at_deep) in = -1;
            if (deep <= fmt_deep) whose = spot = -1;
            break;
        case 0x1003:
            if (n < 64) in = n++, at_deep = deep;
            what = -1;
            break;
        case 0x1051:  // where the values are
            what = g8(c, 0);
            if (in >= 0 && g8(c, 1) == 2) {
                struct cref p = { .sh = -1 };
                int len = g16(c, 6);
                if (place_of(x, part_of(c, 8, len), sh, &p)) {
                    if (what == 0) set->s[in].at[CR_NAME] = p;
                    else if (what == 1) set->s[in].at[CR_VAL] = p;
                    else if (what == 2) set->s[in].at[CR_X] = p;
                } else if (what == 1) x->b->lost |= SL_CHARTS;
            }
            break;
        case 0x100D: {
            size_t at = 2;
            char *s = text8(x, c, &at);
            if (in >= 0) {
                if (what == 0) snprintf(set->s[in].name, sizeof(set->s[in].name), "%s", s);
            } else snprintf(text, sizeof(text), "%s", s);
            free(s);
            break;
        }
        case 0x1025: *text = 0; break;
        case 0x1027: {
            int w = g16(c, 0);
            if (w == 1) snprintf(k->title, sizeof(k->title), "%s", text);
            else if (w == 2) snprintf(k->yt, sizeof(k->yt), "%s", text);
            else if (w == 3) snprintf(k->xt, sizeof(k->xt), "%s", text);
            break;
        }
        case 0x104A:
            if (in >= 0) extra[in] = true;  // a trend, not a series
            break;
        case 0x1045:
            if (in >= 0) own[in] = g16(c, 0);
            break;
        case 0x1006:  // how a series or one of its values looks
            whose = g16(c, 0) == 0xFFFF ? (int)g16(c, 2) : -1,
            spot = g16(c, 0) != 0xFFFF && !g16(c, 2) ? (int)g16(c, 0) : -1;
            fmt_deep = deep;
            break;
        case 0x100A: {
            color q = RGB(g8(c, 0) << 16 | g8(c, 1) << 8 | g8(c, 2));
            if (g16(c, 10) & 1 || g16(c, 8) != 1) break;
            if (whose >= 0 && whose < 64) area_[whose] = q;
            if (spot >= 0 && spot < 8) part[spot] = q;
            break;
        }
        case 0x1007:
            if (whose >= 0 && whose < 64 && !(g16(c, 8) & 1))
                line_[whose] = RGB(g8(c, 0) << 16 | g8(c, 1) << 8 | g8(c, 2));
            break;
        case 0x100C:
            if (g16(c, 0) & 31) k->labels = true;
            break;
        case 0x105D:
            if (g16(c, 0) & 1) k->smooth = true;
            break;
        case 0x1015: k->legend = true; break;
        case 0x1014: group++; break;
        case 0x1017 ... 0x101B:
        case 0x103E:
        case 0x103F:
        case 0x1040: {
            int q = r->id == 0x1017                  ? (g16(c, 4) & 1 ? CH_BAR : CH_COLUMN)
                : r->id == 0x1018 || r->id == 0x103E ? CH_LINE
                : r->id == 0x1019                    ? (g16(c, 2) ? CH_DONUT : CH_PIE)
                : r->id == 0x101B                    ? CH_SCATTER
                                                     : CH_AREA;
            if (r->id == 0x1017 && g16(c, 4) & 2) k->stacked = true;
            if ((r->id == 0x1018 || r->id == 0x101A) && g16(c, 0) & 1) k->stacked = true;
            if (group && group <= 8 && kinds[group - 1] < 0) kinds[group - 1] = q;
            break;
        }
        default:
            if (bof(r)) skip_part(r);
        }
    }
    int m = 0, first = -1;
    for (int i = 0; i < 8 && first < 0; i++) first = kinds[i];
    for (int i = 0; i < 8; i++)  // columns with lines: the columns say what it is
        if (kinds[i] >= 0 && first == CH_LINE && kinds[i] != CH_LINE) first = kinds[i];
    if (first >= 0) k->kind = first;
    for (int i = 0; i < n; i++) {
        if (extra[i] || set->s[i].at[CR_VAL].sh < 0) continue;
        set->s[m] = set->s[i];
        if (own[i] < 8 && kinds[own[i]] == CH_LINE && k->kind != CH_LINE && m < 32) k->lined |= 1u << m;
        if (m < 8) k->own[m] = k->kind == CH_LINE || k->kind == CH_SCATTER || (k->lined >> m & 1) ? line_[i] : area_[i];
        if (k->kind != CH_SCATTER) {
            if (set->cat.sh < 0) set->cat = set->s[m].at[CR_X];
            set->s[m].at[CR_X].sh = -1;
        }
        m++;
    }
    if (k->kind == CH_PIE || k->kind == CH_DONUT) memcpy(k->own, part, sizeof(part));
    color said[8];
    bool any = false;
    memcpy(said, k->own, sizeof(said));
    for (int i = 0; i < 8; i++) any |= said[i] != 0, k->own[i] = 0;
    if (any) chart_colours(k, said);
    set->n = m;
    if (!m) {
        cset_drop(set);
        free(k);
        x->b->lost |= SL_CHARTS;
        return NULL;
    }
    k->set = set;
    chart_fit(x->b, k);
    return k;
}

static void ws_chart(struct ws *w, struct chart *k) {
    w->ch = realloc(w->ch, (w->nch + 1) * sizeof(*w->ch));
    w->ch[w->nch++] = k;
}

static bool anchor_in(struct cut c, struct cut *o) {  // where a shape of a drawing is; its record may be cut
    bool found = false;
    for (size_t at = 0; at + 8 <= c.n;) {
        int type = g16(c, at + 2), ver = g16(c, at) & 15;
        u32 n = g32(c, at + 4);
        if (type == 0xF010) *o = part_of(c, at + 8, n), found = true;
        at += ver == 15 ? 8 : 8 + (size_t)n;
    }
    return found;
}

// ---- a table ------------------------------------------------------------------------------------
struct wait {  // cells whose formula is written somewhere else
    int r, c, r0, c0;
    int xf;
    struct val v;
    char *s;
};
struct sharing {
    struct area g;
    int r, c;
    struct cut src;
    int len;
    bool array;
};

struct oldsheet {
    struct bif *x;
    struct across acr;
    struct ws *w;
    int sh;
    struct wait *q;
    int nq;
    struct sharing *s;
    int ns;
};

static void cell_in(struct oldsheet *t, int r, int c, int xf, struct val v, const char *src) {
    struct bif *x = t->x;
    struct ws *w = t->w;
    if (r < 0 || c < 0 || r >= 65536 || c >= 256 || ++x->total > 20000000) return;
    int s = xf >= 0 && xf < x->nxf ? x->xf[xf] : 0;
    across_in(
        w, &t->acr, r, c, xf >= 0 && xf < x->nxf && x->acr[xf], src || (v.t != V_NONE && !(v.t == V_TEXT && !*v.s)));
    if (src) {
        cell_formula(w, r, c, src);
        cell_own(w, r, c)->xf = s;
        return;
    }
    if (x->y1904 && v.t == V_NUM && fmt_date(x->b->fmt[x->b->xf[s].fmt])) v.n += 1462;
    if (v.t == V_TEXT && !*v.s) v.t = V_NONE;
    if (v.t != V_NONE) cell_set(w, r, c, v);
    if (v.t != V_NONE || s || xf_at(w, r, c)) cell_own(w, r, c)->xf = s;
}

static struct val number_of(double d) { return (struct val){ .t = V_NUM, .n = isfinite(d) ? d : 0 }; }

static struct val rk(u32 v) {
    double d;
    if (v & 2) d = (int)v >> 2;
    else {
        u64 u = (u64)(v & ~3u) << 32;
        memcpy(&d, &u, 8);
    }
    return number_of(v & 1 ? d / 100 : d);
}

static struct val error_of(int v) {
    return (struct val){ .t = V_ERR,
        .n = v == 0   ? E_NULL
            : v == 7  ? E_DIV
            : v == 15 ? E_VALUE
            : v == 23 ? E_REF
            : v == 29 ? E_NAME
            : v == 36 ? E_NUM
                      : E_NA };
}

static void a_formula(struct oldsheet *t, struct brec *r) {
    struct bif *x = t->x;
    struct cut c = r->c;
    int row = g16(c, 0), col = g16(c, 2), xf = x->ver == 2 ? 0 : (int)g16(c, 4);
    size_t at = x->ver == 2 ? 7 : 6;
    struct val v = { 0 };
    char *text = NULL;
    if (g16(c, at + 6) == 0xFFFF) {
        int k = g8(c, at);
        if (k == 1) v = (struct val){ .t = V_BOOL, .n = g8(c, at + 2) != 0 };
        else if (k == 2) v = error_of(g8(c, at + 2));
        else if (k == 3) v = (struct val){ .t = V_TEXT, .s = "" };
        else {  // the text follows
            struct brec q = *r;
            for (int i = 0; i < 4 && rec(&q); i++) {
                if (q.id == 0x4BC || q.id == 0x221 || q.id == 0x21 || q.id == 0x236 || q.id == 0x36) continue;
                if (q.id == 0x207 || q.id == 7) {
                    size_t p = 0;
                    text = x->ver == 2 ? text8(x, q.c, &p) : text16(x, q.c, &p);
                }
                break;
            }
            v = (struct val){ .t = V_TEXT, .s = text ? text : "" };
        }
    } else v = number_of(gf64(c, at));
    char *src = NULL;
    if (x->ver >= 5) {
        int len = g16(c, 20);
        struct cut f = part_of(c, 22, SIZE_MAX);
        if (g8(f, 0) == 1 && len == 5) {  // it is written in the first cell of several
            t->q = realloc(t->q, (t->nq + 1) * sizeof(*t->q));
            t->q[t->nq++] = (struct wait){ row, col, g16(f, 1), g16(f, 3), xf, v, text };
            return;
        }
        src = formula_of(x, f, len, row, col);
        if (!src) x->b->lost |= SL_FORMULAS;
    }
    cell_in(t, row, col, xf, v, src);
    free(src), free(text);
}

static void shared_in(struct oldsheet *t) {
    struct bif *x = t->x;
    for (int i = 0; i < t->nq; i++) {
        struct wait *q = &t->q[i];
        const struct sharing *s = NULL;
        for (int k = 0; k < t->ns; k++)
            if (t->s[k].r == q->r0 && t->s[k].c == q->c0 && t->s[k].g.r0 <= q->r && t->s[k].g.r1 >= q->r &&
                t->s[k].g.c0 <= q->c && t->s[k].g.c1 >= q->c)
                s = &t->s[k];
        for (int k = 0; k < t->ns && !s; k++)
            if (t->s[k].g.r0 <= q->r && t->s[k].g.r1 >= q->r && t->s[k].g.c0 <= q->c && t->s[k].g.c1 >= q->c)
                s = &t->s[k];
        char *src = NULL;
        if (s && (!s->array || (q->r == s->g.r0 && q->c == s->g.c0))) {
            src = formula_of(x, s->src, s->len, q->r, q->c);
            if (!src) x->b->lost |= SL_FORMULAS;
        }
        cell_in(t, q->r, q->c, q->xf, q->v, src);
        free(src), free(q->s);
    }
    free(t->q), free(t->s);
    t->q = NULL, t->s = NULL, t->nq = t->ns = 0;
}

static void a_rule(struct oldsheet *t, struct brec *r) {  // looks that depend on the value: the ranges, then the rules
    struct bif *x = t->x;
    struct ws *w = t->w;
    struct cut h = r->c;
    int n = g16(h, 0), ng = MIN(g16(h, 12), 200);
    for (int i = 0; i < n; i++) {
        if (g16(r->f, r->at) != 0x1B1 || !rec(r)) break;
        struct cut c = r->c;
        int kind = g8(c, 0), op = g8(c, 1), n1 = g16(c, 2), n2 = g16(c, 4);
        u32 fl = g32(c, 6);
        size_t at = 12;
        struct cond q = { 0 };
        if (fl >> 25 & 1) at += g16(c, 10) & 1 ? MAX(g16(c, at), 2) : 2;
        if (fl >> 26 & 1) q.col = ink(x, g32s(c, at + 80)), at += 118;
        if (fl >> 27 & 1) at += 8;
        if (fl >> 28 & 1) at += 8;
        if (fl >> 29 & 1) {
            int k = g16(c, at) >> 10, u = g16(c, at + 2);
            q.bg = k <= 1 ? ink(x, u >> 7 & 127) : fill_of(x, k, u & 127, u >> 7 & 127);
            if (!q.bg) q.bg = ink(x, u & 127);
            at += 4;
        }
        if (fl >> 30 & 1) at += 2;
        char *a = formula_of(x, part_of(c, at, n1), n1, 0, 0),
             *b = n2 ? formula_of(x, part_of(c, at + n1, n2), n2, 0, 0) : NULL, *e;
        bool ok = kind == 1 && a;
        q.a = ok ? strtod(a, &e) : 0;
        bool num = ok && !*e && *a;
        if (op == 5 && num) q.kind = CF_GREATER;
        else if (op == 6 && num) q.kind = CF_LESS;
        else if (op == 1 && num && b) q.kind = CF_BETWEEN, q.b = atof(b);
        else if (op == 3 && num) q.kind = CF_EQUAL;
        else if (op == 3 && ok && *a == '"' && strlen(a) > 2)
            q.kind = CF_EQUAL, snprintf(q.text, sizeof(q.text), "%.*s", (int)strlen(a) - 2, a + 1);
        else ok = false;
        free(a), free(b);
        if (!ok) x->b->lost |= SL_RULES;
        for (int k = 0; k < ng && ok && w->ncf < 500; k++) {
            q.g = (struct area){ g16(h, 14 + 8 * k), g16(h, 18 + 8 * k), g16(h, 16 + 8 * k), g16(h, 20 + 8 * k) };
            if (q.g.r1 < q.g.r0 || q.g.c1 < q.g.c0 || q.g.c1 > 255) continue;
            w->cf = realloc(w->cf, (w->ncf + 1) * sizeof(*w->cf));
            w->cf[w->ncf++] = q;
        }
    }
}

static void a_sheet(struct bif *x, size_t at, int sh) {
    struct brec r = { .f = x->f, .at = at };
    if (!rec(&r) || !bof(&r)) return;
    struct ws *w = x->b->s[sh];
    struct oldsheet t = { .x = x, .w = w, .sh = sh };
    struct cut spot = { 0 };
    struct {
        struct chart *k;
        int c[8];
    } *ch = NULL;
    int nch = 0, objs = 0;
    bool page = false;
    w->dh = x->ver < 8 ? 12.75f : 12.75f, w->dw = 48;
    while (rec(&r) && r.id != R_EOF) {
        struct cut c = r.c;
        int row = g16(c, 0), col = g16(c, 2), xf = g16(c, 4);
        if (bof(&r)) {
            if (g16(c, 2) != 0x20) {
                skip_part(&r);
                continue;
            }
            struct chart *k = a_chart(x, &r, sh);
            if (!k) continue;
            ch = realloc(ch, (nch + 1) * sizeof(*ch));
            ch[nch].k = k;
            for (int i = 0; i < 8; i++)
                ch[nch].c[i] = spot.n >= 18 ? (int)g16(spot, 2 + 2 * i) : i == 4 ? 8 : i == 6 ? 18 : 0;
            nch++;
            continue;
        }
        switch (r.id) {
        case 0x201: cell_in(&t, row, col, xf, (struct val){ 0 }, NULL); break;
        case 0xBE:
            for (int i = 0; 6 + 2 * (size_t)i <= c.n && i < 256; i++)
                cell_in(&t, row, col + i, g16(c, 4 + 2 * i), (struct val){ 0 }, NULL);
            break;
        case 0x203: cell_in(&t, row, col, xf, number_of(gf64(c, 6)), NULL); break;
        case 3: cell_in(&t, row, col, -1, number_of(gf64(c, 7)), NULL); break;
        case 2: cell_in(&t, row, col, -1, number_of(g16(c, 7)), NULL); break;
        case 0x7E:
        case 0x27E: cell_in(&t, row, col, xf, rk(g32(c, 6)), NULL); break;
        case 0xBD:
            for (int i = 0; 4 + 6 * (size_t)i + 6 <= c.n; i++)
                cell_in(&t, row, col + i, g16(c, 4 + 6 * i), rk(g32(c, 6 + 6 * i)), NULL);
            break;
        case 0xFD: {
            u32 i = g32(c, 6);
            cell_in(&t, row, col, xf,
                i < (u32)x->nsst ? (struct val){ .t = V_TEXT, .s = x->sst[i] } : (struct val){ 0 }, NULL);
            break;
        }
        case 4:
        case 0xD6:
        case 0x204: {
            size_t p = r.id == 4 ? 7 : 6;
            char *s = r.id == 4 ? text8(x, c, &p) : text16(x, c, &p);
            cell_in(&t, row, col, r.id == 4 ? -1 : xf, (struct val){ .t = V_TEXT, .s = s }, NULL);
            free(s);
            break;
        }
        case 5:
        case 0x205: {
            size_t p = r.id == 5 ? 7 : 6;
            int v = g8(c, p);
            cell_in(&t, row, col, r.id == 5 ? -1 : xf,
                g8(c, p + 1) ? error_of(v) : (struct val){ .t = V_BOOL, .n = v != 0 }, NULL);
            break;
        }
        case 6:
        case 0x206:
        case 0x406: a_formula(&t, &r); break;
        case 0x4BC:
        case 0x221: {
            bool arr = r.id == 0x221;
            size_t p = arr ? 12 : 8;
            t.s = realloc(t.s, (t.ns + 1) * sizeof(*t.s));
            struct area g = { g16(c, 0), g8(c, 4), g16(c, 2), g8(c, 5) };
            int r0 = t.nq ? t.q[t.nq - 1].r : g.r0, c0 = t.nq ? t.q[t.nq - 1].c : g.c0;
            t.s[t.ns++] = (struct sharing){ g, r0, c0, part_of(c, p + 2, SIZE_MAX), g16(c, p), arr };
            break;
        }
        case 0x208:
            if (x->ver >= 3 && c.n >= 16) {
                u32 fl = g32(c, 12);
                int h = g16(c, 6), s = fl >> 16 & 0xFFF;
                bool own = fl & 0x80 && s < x->nxf && x->xf[s], high = fl & 0x40 && !(h & 0x8000) && h;
                if (row < 65536 && (own || fl & 0x20 || high)) {
                    struct wrow *q = own_row(w, row);
                    if (own) q->xf = x->xf[s];
                    q->hidden = fl >> 5 & 1;
                    if (high) q->h = MIN(h / 20.0f, 800);
                }
            }
            break;
        case 0x225:
            if (g16(c, 2)) w->dh = clampf(g16(c, 2) / 20.0f, 6, 200);
            break;
        case 0x25:
            if (row & 0x7FFF) w->dh = clampf((row & 0x7FFF) / 20.0f, 6, 200);
            break;
        case 0x55: w->dw = clampf(ceilf((row * 7 + 5) / 8.0f) * 6, 10, 800); break;
        case 0x99: w->dw = clampf(row * 5.25f / 256, 10, 800); break;
        case 0x7D: {
            int c0 = MIN(row, 255), c1 = CLAMP(col, c0, 255), s = g16(c, 6), fl = g16(c, 8);
            struct wcol o = {
                .w = clampf(xf * 5.25f / 256, 2, 1500), .xf = s < x->nxf ? x->xf[s] : 0, .hidden = fl & 1
            };
            if (!xf) o.w = 0, o.hidden = true;
            if (c1 == 255 && c0 && !o.xf && !o.hidden && c1 - c0 > 60) {
                w->dw = o.w;
                break;
            }
            if (c1 >= w->ncol) {
                w->col = realloc(w->col, (c1 + 1) * sizeof(*w->col));
                memset(w->col + w->ncol, 0, (c1 + 1 - w->ncol) * sizeof(*w->col));
                w->ncol = c1 + 1;
            }
            for (int i = c0; i <= c1; i++) w->col[i] = o;
            break;
        }
        case 0xE5:
            for (int i = 0; i < row && 2 + 8 * (size_t)i + 8 <= c.n; i++) {
                struct area g = { g16(c, 2 + 8 * i), g16(c, 6 + 8 * i), g16(c, 4 + 8 * i), g16(c, 8 + 8 * i) };
                bool bad = g.r1 < g.r0 || g.c1 < g.c0 || g.c1 > 255 || (g.r0 == g.r1 && g.c0 == g.c1);
                for (int k = 0; k < w->njoin && !bad && w->njoin < 3000; k++)
                    bad = w->join[k].r0 <= g.r1 && g.r0 <= w->join[k].r1 && w->join[k].c0 <= g.c1 &&
                        g.c0 <= w->join[k].c1;
                if (bad) continue;
                w->join = realloc(w->join, (w->njoin + 1) * sizeof(*w->join));
                w->join[w->njoin++] = g;
            }
            break;
        case 0x23E:
            w->nolines = !(row & 2);
            if (!(row & 8)) w->fr = w->fc = -1;  // parts that are not frozen
            break;
        case 0x41:
            if (w->fr >= 0) w->fc = CLAMP(row, 0, 50), w->fr = CLAMP(col, 0, 200);
            break;
        case 0xA0:
            if (col) w->zoom = clampf(row / (float)col, .4f, 3);
            break;
        case 0x1D:
            if (g8(c, 0) == 3 || !w->cr) w->cr = w->ar = g16(c, 1), w->cc = w->ac = MIN(g16(c, 3), 255);
            break;
        case 0x81:
            if (row & 0x100) page = true;
            break;
        case 0x2B: w->pg.lines = row; break;
        case 0x83: w->pg.mid = row; break;
        case 0x26: w->pg.ml = clampf(gf64(c, 0) * 72, 0, 300); break;
        case 0x27: w->pg.mr = clampf(gf64(c, 0) * 72, 0, 300); break;
        case 0x28: w->pg.mt = clampf(gf64(c, 0) * 72, 0, 300); break;
        case 0x29: w->pg.mb = clampf(gf64(c, 0) * 72, 0, 300); break;
        case 0xA1: {
            int fl = g16(c, 10);
            if (page) w->pg.fit = g16(c, 8) == 1 ? 2 : 1;
            if (fl & 4) break;  // nobody has chosen anything
            for (int i = 0; i < LEN(PAPERS); i++)
                if (PAPERS[i].no == row) w->pg.paper = i;
            if (!(fl & 0x40)) w->pg.turn = fl & 2 ? 1 : 2;
            if (!page && col >= 10 && col <= 400 && col != 100) w->pg.zoom = col;
            break;
        }
        case 0x862:
            if (g32(c, 16) >= 8 && g32(c, 16) < 64) w->tab = ink(x, g32(c, 16));
            break;
        case 0x9D: w->filtering = true; break;
        case 0x1B0: a_rule(&t, &r); break;
        case 0xEC: anchor_in(c, &spot); break;
        case 0x5D:
            if (x->ver == 8) {
                if (g16(c, 4) == 8) objs++;
            } else {  // the place is in the object
                spot = part_of(c, 8, 18);
                if (g16(c, 4) == 8) objs++;
            }
            break;
        case 0x1C: x->b->lost |= SL_NOTES; break;
        case 0x1B8: x->b->lost |= SL_LINKS; break;
        case 0x1B2:
            if (g32(c, 14)) x->b->lost |= SL_LISTS;
            break;
        case 0xB0: x->b->lost |= SL_PIVOT; break;
        }
    }
    across_in(w, &t.acr, -1, 0, false, false);
    shared_in(&t);
    t.acr.on = false;
    if (w->fr < 0) w->fr = w->fc = 0;
    if (objs) x->b->lost |= SL_PICTURES;
    if (nch) {
        bk_touch(x->b);
        pos_ready(x->b, sh);
        for (int i = 0; i < nch; i++) {
            const int *p = ch[i].c;
            struct chart *k = ch[i].k;
#define ACROSS(c, d) (col_x(MIN(c, 255)) + (col_x(MIN(c, 255) + 1) - col_x(MIN(c, 255))) * MIN(d, 1024) / 1024.0)
#define DOWN(r, d)   (row_y(r) + (row_y((r) + 1) - row_y(r)) * MIN(d, 256) / 256.0)
            k->x = ACROSS(p[0], p[1]), k->y = DOWN(p[2], p[3]);
            k->w = clampf(ACROSS(p[4], p[5]) - k->x, 80, 3000), k->h = clampf(DOWN(p[6], p[7]) - k->y, 60, 3000);
            ws_chart(w, k);
        }
    }
    free(ch);
}

static void chart_sheet(struct bif *x, size_t at, int sh) {  // a table with nothing but one chart
    struct brec r = { .f = x->f, .at = at };
    if (!rec(&r) || !bof(&r)) return;
    struct ws *w = x->b->s[sh];
    w->nolines = true;
    struct chart *k = a_chart(x, &r, sh);
    if (!k) return;
    k->x = 24, k->y = 24, k->w = 760, k->h = 440;
    w->pg.turn = 2, w->pg.fit = 2;
    ws_chart(w, k);
}

// ---- the file -----------------------------------------------------------------------------------
static void the_book(struct bif *x) {  // everything in front of the tables
    static const u32 P[] = { 0x000001, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000,
        0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF,
        0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080,
        0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99, 0x3366FF, 0x33CCCC,
        0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x003366, 0x339966, 0x003300, 0x333300, 0x993300,
        0x993366, 0x333399, 0x333333 };
    for (int i = 0; i < 56; i++) x->pal[i] = RGB(P[i]);
    struct brec r = { .f = x->f };
    if (!rec(&r)) return;
    // colours and number formats are named before they are told
    for (struct brec q = r; rec(&q) && q.id != R_EOF;) {
        if (q.id == 0x92)
            for (int i = 0; i < MIN((int)g16(q.c, 0), 56); i++) {
                u32 v = g8(q.c, 2 + 4 * i) << 16 | g8(q.c, 3 + 4 * i) << 8 | g8(q.c, 4 + 4 * i);
                x->pal[i] = RGB(v ? v : 1);
            }
        if (q.id == 0x42) x->cp = cp_known(g16(q.c, 0)) ? (int)g16(q.c, 0) : 1252;
    }
    while (rec(&r) && r.id != R_EOF) {
        struct cut c = r.c;
        size_t at = 0;
        switch (r.id) {
        case 0x22: x->y1904 = g16(c, 0); break;
        case 0x31:
        case 0x231: a_font(x, c); break;
        case 0x41E:
        case 0x1E:
            at = 2;
            x->fm = realloc(x->fm, (x->nfm + 1) * sizeof(*x->fm));
            x->fm[x->nfm].id = g16(c, 0);
            x->fm[x->nfm++].code = x->ver == 8 ? text16(x, c, &at) : text8(x, c, &at);
            break;
        case 0xE0: an_xf(x, c); break;
        case 0x85: {
            at = 6;
            x->sheet = realloc(x->sheet, (x->nsheet + 1) * sizeof(*x->sheet));
            int i = x->nsheet++;
            x->sheet[i].at = g32(c, 0), x->sheet[i].hidden = g8(c, 4) & 3, x->sheet[i].kind = g8(c, 5),
            x->sheet[i].sh = -1;
            x->sheet[i].name = text8(x, c, &at);
            break;
        }
        case 0xFC: shared_texts(x, &r); break;
        case 0x1AE:
            x->bk = realloc(x->bk, (x->nbk + 1) * sizeof(*x->bk));
            x->bk[x->nbk++] = (struct oldbook){ .kind = c.n >= 4 && g16(c, 2) == 0x401 ? 1
                    : c.n >= 4 && g16(c, 2) == 0x3A01                                  ? 2
                                                                                       : 0 };
            break;
        case 0x17:
            if (x->ver < 8) {
                x->bk = realloc(x->bk, (x->nbk + 1) * sizeof(*x->bk));
                x->bk[x->nbk++] = (struct oldbook){ 0 };
                break;
            }
            for (int i = 0; i < (int)g16(c, 0) && 2 + 6 * (size_t)i + 6 <= c.n; i++) {
                x->ref = realloc(x->ref, (x->nref + 1) * sizeof(*x->ref));
                x->ref[x->nref].bk = g16(c, 2 + 6 * i), x->ref[x->nref].a = g16(c, 4 + 6 * i),
                x->ref[x->nref++].z = g16(c, 6 + 6 * i);
            }
            break;
        case 0x23:
        case 0x223:
            if (x->nbk) {
                struct oldbook *k = &x->bk[x->nbk - 1];
                at = 6;
                k->name = realloc(k->name, (k->n + 1) * sizeof(char *));
                k->name[k->n++] = text8(x, c, &at);
            }
            break;
        case 0x18:
        case 0x218: {
            int fl = g16(c, 0), n = g8(c, 3), len = g16(c, 4);
            at = 14;
            char *s = letters(x, c, &at, n);
            x->nm = realloc(x->nm, (x->nnm + 1) * sizeof(*x->nm));
            struct oldname o = {
                .name = s, .src = part_of(c, at, len), .sheet = g16(c, 8), .own = fl & 0x2E
            };  // hidden, function, macro, built in
            if (fl & 0x20) {
                int k = x->ver == 8 ? g8(c, 15) : g8(c, 14);
                if (k == 13 && o.sheet) o.own = true;  // the range of the filter
                free(o.name);
                o.name = strdup(k == 13 ? "_FilterDatabase" : k == 6 ? "Print_Area" : k == 7 ? "Print_Titles" : "");
            }
            x->nm[x->nnm++] = o;
            break;
        }
        }
    }
    if (!x->nxf) x->xf = calloc(1, sizeof(int)), x->acr = calloc(1, 1), x->nxf = 1;
}

static void sheets_named(struct bif *x) {
    int n = 0;
    for (int i = 0; i < x->nsheet && n < 250; i++) {
        if (x->sheet[i].kind != 0 && x->sheet[i].kind != 2) {
            x->b->lost |= SL_MACROS;
            continue;
        }
        char name[64];
        snprintf(name, sizeof(name), "%s", *x->sheet[i].name ? x->sheet[i].name : "Sheet");
        if (n) ws_new(x->b, name, n);
        else snprintf(x->b->s[0]->name, 64, "%s", name);
        x->b->s[n]->hidden = x->sheet[i].hidden;
        x->sheet[i].sh = n++;
    }
}

static int xls_in(struct book *b, struct cut f, char *err, int en) {
    struct bif x = { .b = b, .f = f, .cp = 1252 };
    struct brec r = { .f = f };
    int out = -1;
    if (!rec(&r) || !bof(&r)) {
        snprintf(err, en, "The file is damaged.");
        return -1;
    }
    int v = g16(r.c, 0), kind = g16(r.c, 2);
    x.ver = r.id == 9 ? 2 : r.id == 0x209 ? 3 : r.id == 0x409 ? 4 : v >= 0x600 ? 8 : 5;
    for (struct brec q = r; rec(&q) && q.id != R_EOF;)
        if (q.id == 0x2F && x.ver >= 5) {
            snprintf(
                err, en, "This file is protected with a password. Save it without one in the program that made it.");
            return -1;
        }
    if (kind == 5 || kind == 0x100) {
        the_book(&x);
        sheets_named(&x);
        if (x.nsheet) out = 0;
        for (int i = 0; i < x.nnm; i++) {  // names of one table may exist several times
            char *s = x.nm[i].name;
            int same = 0;
            if (x.nm[i].own || !*s) continue;
            for (int k = 0; k < x.nnm; k++)
                same += k != i && !x.nm[k].own && !cmp_text(x.nm[k].name, s) &&
                    (k < i || (x.nm[i].sheet && !x.nm[k].sheet));
            if (!same) continue;
            x.nm[i].name = strdup(sfmt("%.40s_%d", s, x.nm[i].sheet ? x.nm[i].sheet : i + 1));
            free(s);
        }
        for (int i = 0; i < x.nnm; i++) {
            if (x.nm[i].own || !*x.nm[i].name || !strncmp(x.nm[i].name, "_xl", 3) || b->nnm > 2000) continue;
            char *s = formula_of(&x, x.nm[i].src, x.nm[i].src.n, 0, 0);
            if (s) bk_name(b, plain_name(x.nm[i].name), s);
            free(s);
        }
        for (int i = 0; i < x.nsheet; i++)
            if (x.sheet[i].sh >= 0) {
                if (x.sheet[i].kind == 2) chart_sheet(&x, x.sheet[i].at, x.sheet[i].sh);
                else a_sheet(&x, x.sheet[i].at, x.sheet[i].sh);
            }
        for (int i = 0; i < x.nnm; i++) {
            int s = x.nm[i].sheet - 1;
            if (strcmp(x.nm[i].name, "_FilterDatabase") || s < 0 || s >= x.nsheet || x.sheet[s].sh < 0) continue;
            struct ws *w = b->s[x.sheet[s].sh];
            struct cref p = { .sh = -1 };
            if (w->filtering && place_of(&x, x.nm[i].src, x.sheet[s].sh, &p)) w->filter = p.g;
        }
        for (int i = 0; i < b->ns; i++)
            if (b->s[i]->filtering && b->s[i]->filter.r1 <= b->s[i]->filter.r0) b->s[i]->filtering = false;
        if (out) snprintf(err, en, "There is no spreadsheet in this file.");
    } else {  // one table without a book around it
        x.xf = calloc(1, sizeof(int)), x.acr = calloc(1, 1), x.nxf = 1;
        static const u32 none[56];
        for (int i = 0; i < 56; i++) x.pal[i] = none[i];
        a_sheet(&x, 0, 0);
        out = 0;
    }
    if (!out) {
        bk_touch(b);
        b->cur = 0;
        for (int i = 0; i < b->ns; i++)
            if (!b->s[i]->hidden) {
                b->cur = i;
                break;
            }
        b->s[b->cur]->hidden = false;
    }
    for (int i = 0; i < x.nsst; i++) free(x.sst[i]);
    for (int i = 0; i < x.nfm; i++) free(x.fm[i].code);
    for (int i = 0; i < x.nsheet; i++) free(x.sheet[i].name);
    for (int i = 0; i < x.nnm; i++) free(x.nm[i].name);
    for (int i = 0; i < x.nbk; i++) {
        for (int k = 0; k < x.bk[i].n; k++) free(x.bk[i].name[k]);
        free(x.bk[i].name);
    }
    free(x.sst), free(x.fm), free(x.sheet), free(x.nm), free(x.bk), free(x.ref), free(x.font), free(x.xf), free(x.acr);
    return out;
}

int xls97_load(struct book *b, const u8 *f, size_t n, char *err, int en) {
    struct ole *o = ole_open(f, n);
    if (!o) return xls_in(b, (struct cut){ f, n }, err, en);
    struct cut c = ole_get(o, "Workbook");
    if (!c.n) c = ole_get(o, "Book");
    int r = -1;
    if (c.n) {
        r = xls_in(b, c, err, en);
        if (!r && ole_get(o, "_VBA_PROJECT_CUR/VBA/dir").n) b->lost |= SL_MACROS;
    } else if (ole_get(o, "EncryptedPackage").n)
        snprintf(err, en, "This file is protected with a password. Save it without one in the program that made it.");
    else snprintf(err, en, "There is no spreadsheet in this file.");
    ole_close(o);
    return r;
}
