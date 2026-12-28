// SPDX-License-Identifier: GPL-3.0-or-later
// Numbers and signs of lists: how they count, how they are written, and what other programs call them.
#include "rich.h"

static const char *const AUTO[] = { "•", "◦", "▪" };
static const char *const SIGN[] = { NULL, "•", "◦", "▪", "–", "➤", "✓", "◆", "→", "★", "❖", "○", "■", "□", "✗", "☞" };

const char *list_sign(const struct pattr *a) {
    if (a->list == LS_CHECK) return a->checked ? "☑" : "☐";
    return a->mark & 15 ? SIGN[a->mark & 15] : AUTO[a->level % 3];
}

int list_sign_of(const char *s, int level) {  // the mark for the sign of another program; -1 empty box, -2 ticked box
    u32 c = 0;
    if (!s || !*s || utf8_get(s, &c) <= 0) return 0;
    // letters of the fonts Symbol and Wingdings
    static const struct {
        u32 from;
        const char *to;
    } W[] = { { 0xF0B7, "•" }, { 0xF0A7, "▪" }, { 0xF0D8, "➤" }, { 0xF0FC, "✓" }, { 0xF076, "❖" }, { 0xF0E0, "→" },
        { 0xF0F0, "→" }, { 0xF0D2, "→" }, { 0xF0A8, "□" }, { 0xF071, "□" }, { 0xF06F, "☐" }, { 0xF0FE, "☑" },
        { 0xF0FD, "☑" }, { 0xF02D, "–" }, { 0xF06C, "•" }, { 0xF06E, "■" }, { 0xF075, "◆" }, { 0xF0AB, "★" },
        { 0xF046, "☞" }, { 0xF0FB, "✗" }, { 0xF0B2, "◦" }, { 'o', "◦" }, { '-', "–" }, { '*', "•" }, { 0x2014, "–" },
        { 0x2212, "–" }, { 0x2010, "–" }, { 0x25CF, "•" }, { 0x25CB, "○" }, { 0x25A0, "■" }, { 0x25A1, "□" },
        { 0x2751, "☐" }, { 0x2612, "☑" }, { 0x2705, "☑" }, { 0x2714, "✓" }, { 0x25BA, "➤" }, { 0x27A2, "➤" },
        { 0x203A, "➤" }, { 0x25B6, "➤" }, { 0x2666, "◆" }, { 0x2B25, "◆" }, { 0x25C6, "◆" }, { 0x2043, "–" },
        { 0xB7, "•" }, { 0x2023, "➤" }, { 0x2192, "→" }, { 0x2605, "★" }, { 0x2717, "✗" }, { 0x2718, "✗" },
        { 0x261E, "☞" } };
    const char *t = s;
    for (int i = 0; i < LEN(W); i++)
        if (W[i].from == c) t = W[i].to;
    if (!strncmp(t, "☐", 3)) return -1;
    if (!strncmp(t, "☑", 3)) return -2;
    if (!strncmp(t, AUTO[level % 3], 3)) return 0;
    for (int i = 1; i < LEN(SIGN); i++)
        if (!strncmp(t, SIGN[i], strlen(SIGN[i]))) return i;
    return 0;
}

int list_kind(const struct pattr *a, bool head) {  // NK_* that is meant
    int k = a->mark & 7;
    if (k) return k;
    return head ? NK_ALL : a->level % 3 == 1 ? NK_LOWER : a->level % 3 == 2 ? NK_ROMAN : NK_DEC;
}

int list_end(const struct pattr *a, bool head) { return head && !a->mark ? NE_NONE : a->mark >> 4 & 3; }

u8 list_mark(int kind, int end, int level, bool head) {  // for pattr.mark; 0 when it would look like that anyway
    struct pattr a = { .level = level };
    if (head && !level && kind == NK_DEC) kind = NK_ALL;
    if (kind == list_kind(&a, head) && end == list_end(&a, head)) return 0;
    return kind | end << 4;
}

void list_word(int kind, int n, char *o) {  // one number: 3, c, iii; o has room for 24 bytes
    bool big = kind == NK_UPPER || kind == NK_BIGROMAN;
    if (n > 0 && (kind == NK_LOWER || kind == NK_UPPER)) {
        // z is followed by aa, bb: this is how all office programs count
        int m = MIN((n - 1) / 26 + 1, 12);
        memset(o, (big ? 'A' : 'a') + (n - 1) % 26, m);
        o[m] = 0;
        return;
    }
    if (n > 0 && n < 4000 && (kind == NK_ROMAN || kind == NK_BIGROMAN)) {
        static const struct {
            int v;
            const char *s;
        } M[] = { { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" }, { 50, "l" },
            { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } };
        char *p = o;
        for (int i = 0; i < LEN(M); i++)
            for (; n >= M[i].v; n -= M[i].v)
                for (const char *s = M[i].s; *s; s++) *p++ = big ? *s - 32 : *s;
        *p = 0;
        return;
    }
    sprintf(o, kind == NK_ZERO ? "%02d" : "%d", n);
}

static void write_mark(struct para *p, bool head, int l, const int *n) {
    char t[64] = "", *q = t;
    int k = list_kind(&p->a, head), e = list_end(&p->a, head);
    if (e == NE_BOTH) *q++ = '(';
    if (k == NK_ALL) {
        for (int i = 0; i <= l; i++)
            if (n[i]) q += sprintf(q, "%s%d", q > t && q[-1] != '(' ? "." : "", MIN(n[i], 9999));
    } else {
        list_word(k, n[l], q);
        q += strlen(q);
    }
    if (e != NE_NONE) *q++ = e == NE_DOT ? '.' : ')';
    *q = 0;
    snprintf(p->mark, sizeof(p->mark), "%s", t);
}

struct count {
    u16 id;
    int lid, n[9];
};

static bool same_place(const struct para *a, const struct para *b) {
    return a->a.tbl == b->a.tbl && (!a->a.tbl || (a->a.row == b->a.row && a->a.col == b->a.col));
}

void rd_number(struct rdoc *d) {
    struct count *v = NULL, own = { 0 }, heads = { 0 };  // lists with an id; the one here; all headings
    int nv = 0, last = 0, lists = 0;
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        const struct rstyle *s = &d->st[p->a.style];
        bool head = s->outline && !p->a.tbl;
        float mw = p->mw, wide = p->wide;
        p->num = p->lid = 0;
        p->mw = p->wide = 0;
        *p->mark = 0;
        if (i && !same_place(d->p[i - 1], p)) own = (struct count){ 0 };
        if (!p->a.list) {
            // a paragraph that starts below the text of an entry belongs to it, anything else ends the list
            if (p->a.left < RD_STEP - 1 || head) own = (struct count){ 0 };
            if (mw > 0 || wide > 0) p->lw = 0;
            continue;
        }
        struct count *c = &own;
        int l = MIN(p->a.level, 8);
        if (p->a.list == LS_NUMBER && p->a.lst) {
            if (last >= nv || v[last].id != p->a.lst)
                for (last = 0; last < nv && v[last].id != p->a.lst;) last++;
            if (last == nv) {
                if (!(nv & 15)) v = realloc(v, (nv + 16) * sizeof(*v));
                v[nv++] = (struct count){ .id = p->a.lst };
            }
            c = &v[last];
        } else if (p->a.list == LS_NUMBER && head) {
            c = &heads;
            l = MIN(s->outline - 1, 8);
        }
        for (int k = l + 1; k < 9; k++) c->n[k] = 0;
        if (p->a.list != LS_NUMBER) {
            c->n[l] = 0;
            if (!l) c->lid = 0;
            snprintf(p->mark, sizeof(p->mark), "%s", list_sign(&p->a));
            if (mw > 0 || wide > 0) p->lw = 0;
            continue;
        }
        if (p->a.start) {
            if (c->n[l] && !l) c->lid = 0;  // counts from somewhere else: a list of its own for other programs
            c->n[l] = p->a.start - 1;
        }
        if (!c->lid) c->lid = ++lists;
        p->lid = c->lid;
        p->num = ++c->n[l];
        write_mark(p, head, l, c->n);
        const struct cattr *a = p->n ? &p->r[0].a : &s->c;
        if (head && p->a.hang <= 0) p->mw = text_w(rd_face(d, a), a->size / 2.0f, p->mark) + a->size * 0.35f;
        else
            p->wide = MAX(0,
                text_w(rd_face(d, head ? a : &(struct cattr){ .font = a->font }), a->size / 2.0f, p->mark) +
                    MAX(2, a->size * 0.06f) -
                    (p->a.hang > 0        ? p->a.hang
                            : d->step > 0 ? d->step
                                          : RD_STEP));
        if (p->mw != mw || p->wide != wide) p->lw = 0;  // lines of another width
    }
    d->lists = lists;
    free(v);
}

// a paragraph without a sign that goes on below the text of a list entry; the level of that entry + 1, or 0
int rd_in_item(const struct rdoc *d, int i) {
    const struct para *p = d->p[i];
    if (p->a.list || p->a.left < RD_STEP - 1 || p->a.rule || d->st[p->a.style].outline) return 0;
    for (int k = i - 1; k >= 0 && k > i - 60; k--) {
        const struct para *b = d->p[k];
        if (!same_place(b, p)) return 0;
        if (b->a.list) return CLAMP((int)((p->a.left + 1) / RD_STEP), 1, b->a.level + 1);
        if (b->a.left < RD_STEP - 1) return 0;
    }
    return 0;
}

// "iv)", "(a)", "1.2.3", "B." or a sign, as it stands in front of an entry: what it means. was: the number of the entry
// before it, for letters that are roman numbers as well. The number, 0 for signs
int list_parse(const char *s, int was, struct pattr *a) {
    while (*s == ' ' || *s == '\t') s++;
    int n = strcspn(s, " \t"), end = NE_NONE, k = NK_DEC, v = 0, dots = 0;
    char t[32];
    snprintf(t, sizeof(t), "%.*s", MIN(n, 31), s);
    char *q = t;
    n = strlen(t);
    if (n && t[n - 1] == ')') end = *t == '(' ? NE_BOTH : NE_PAREN;
    else if (n && t[n - 1] == '.') end = NE_DOT;
    if (end != NE_NONE) t[--n] = 0;
    if (end == NE_BOTH) q++, n--;
    bool digits = n > 0, small = n > 0, big = n > 0;
    for (int i = 0; i < n; i++) {
        digits &= isdigit((u8)q[i]) || q[i] == '.';
        small &= q[i] >= 'a' && q[i] <= 'z';
        big &= q[i] >= 'A' && q[i] <= 'Z';
        dots += q[i] == '.';
    }
    if (digits) {
        const char *l = strrchr(q, '.');
        v = atoi(l ? l + 1 : q);
        k = dots ? NK_ALL : *q == '0' && n > 1 ? NK_ZERO : NK_DEC;
        if (dots) a->level = MIN(MAX(a->level, dots), 8);
    } else if (small || big) {
        int r = 0;
        bool roman = true;
        for (int i = 0; i < n && roman; i++) {
            static const char L[] = "ivxlcdm";
            static const int V[] = { 1, 5, 10, 50, 100, 500, 1000 };
            const char *f = strchr(L, tolower((u8)q[i])), *g = i + 1 < n ? strchr(L, tolower((u8)q[i + 1])) : NULL;
            if (!f || (i + 1 < n && !g)) roman = false;
            else r += g && V[g - L] > V[f - L] ? -V[f - L] : V[f - L];
        }
        bool same = true;
        for (int i = 1; i < n; i++) same &= q[i] == q[0];
        int abc = same ? (n - 1) * 26 + tolower((u8)*q) - 'a' + 1 : 0;
        if (roman && r > 0 &&
            (!abc || (r == was + 1 && abc != was + 1) || (r == 1 && !was) || (abc != was + 1 && r == was + 1)))
            v = r, k = big ? NK_BIGROMAN : NK_ROMAN;
        else if (abc) v = abc, k = big ? NK_UPPER : NK_LOWER;
    }
    if (v > 0) {
        a->list = LS_NUMBER;
        a->mark = list_mark(k, end, a->level, false);
        return v;
    }
    int m = list_sign_of(s, a->level);
    a->list = m < 0 ? LS_CHECK : LS_BULLET;
    a->checked = m == -2;
    a->mark = MAX(m, 0);
    return 0;
}

// ---- all lists of a document, for the files of other programs ------------------------------------
struct rlist *rd_lists(const struct rdoc *d) {
    struct rlist *v = calloc(d->lists + 2, sizeof(*v));
    for (int i = 0; i < d->np; i++) {
        const struct para *p = d->p[i];
        if (!p->lid) continue;
        struct rlist *l = &v[p->lid];
        bool head = p->mw > 0;
        int lv = head && !p->a.lst ? CLAMP(d->st[p->a.style].outline - 1, 0, 8) : MIN(p->a.level, 8);
        bool any = false;
        for (int k = 0; k < 9; k++) any |= l->seen[k];
        if (!any) l->first = lv;
        l->head |= head;
        if (!l->seen[lv]) l->start[lv] = p->num, l->mark[lv] = p->a.mark;
        l->seen[lv] = 1;
    }
    for (int k = 1; k <= d->lists + 1; k++)
        for (int l = 0; l < 9; l++)
            if (!v[k].start[l]) v[k].start[l] = 1;
    v[d->lists + 1].head = true;
    return v;
}

int rd_head_list(const struct rdoc *d) {
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->mw > 0 && d->p[i]->lid) return d->p[i]->lid;
    for (int i = S_H1; i <= S_H4; i++)
        if (d->st[i].p.list == LS_NUMBER) return d->lists + 1;
    return 0;
}

// ---- names in other formats ---------------------------------------------------------------------
static const char *const DOCX[] = { "", "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman", "decimal",
    "decimalZero" };
static const char *const PPTX[] = { "", "arabic", "alphaLc", "alphaUc", "romanLc", "romanUc", "arabic", "arabic" };

const char *list_docx(int kind) { return DOCX[kind & 7]; }

int list_docx_kind(const char *s) {
    for (int i = 1; s && i < 8; i++)
        if (!strcmp(s, DOCX[i])) return i;
    return NK_DEC;
}

void list_pptx(const struct pattr *a, char *o, int n) {
    static const char *const E[] = { "Period", "ParenR", "ParenBoth", "Plain" };
    int k = list_kind(a, false), e = list_end(a, false);
    snprintf(
        o, n, "%s%s", PPTX[k], E[e == NE_NONE && k != NK_DEC ? NE_DOT : e]);  // letters without anything do not exist
}

u8 list_pptx_mark(const char *t, int level) {
    if (!t) return list_mark(NK_DEC, NE_DOT, level, false);
    int k = NK_DEC;
    for (int i = 2; i < 6; i++)
        if (!strncmp(t, PPTX[i], strlen(PPTX[i]))) k = i;
    return list_mark(k,
        strstr(t, "ParenBoth")    ? NE_BOTH
            : strstr(t, "ParenR") ? NE_PAREN
            : strstr(t, "Plain")  ? NE_NONE
                                  : NE_DOT,
        level, false);
}

char list_letter(int kind) { return "11aAiI11"[kind & 7]; }  // as html and OpenDocument name them

int list_letter_kind(const char *s) {
    return !s || !*s ? NK_DEC
        : *s == 'a'  ? NK_LOWER
        : *s == 'A'  ? NK_UPPER
        : *s == 'i'  ? NK_ROMAN
        : *s == 'I'  ? NK_BIGROMAN
                     : NK_DEC;
}
