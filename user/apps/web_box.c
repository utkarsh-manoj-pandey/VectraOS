// SPDX-License-Identifier: GPL-3.0-or-later
// From the styled tree to boxes with a place on the page: blocks, lines, floats, tables, flexible boxes and grids.
#include "web.h"

// the page that is being worked on and the size of the window
static struct page *PG;
static float VW, VH;
enum { IT_WORD, IT_SPACE, IT_OPEN, IT_CLOSE, IT_ATOM, IT_BREAK, IT_FLOAT, IT_ABS };

// a part of a line; brk: the line may end behind it
struct item {
    u8 k;
    bool brk;
    int n;
    struct wbox *b;
    const char *s;
    float w;
};

struct tcell {
    struct wbox *b;
    int r, c, rs, cs;
};

struct cells {
    struct tcell *v;
    struct wbox **row;
    int n, nr, nc;
    struct length *col;
};

struct flt {
    float x, y, w, h;
    u8 side;
};

// the floats that lines have to go around
struct bfc {
    struct flt *f;
    int n, cap;
};

// ---- text ---------------------------------------------------------------------------------------
int box_font(const struct style *s) {
    bool b = s->weight >= 6, i = s->italic;
    if (s->family == FA_SERIF) return b ? i ? F_SERIFBOLDITALIC : F_SERIFBOLD : i ? F_SERIFITALIC : F_SERIF;
    if (s->family == FA_MONO) return b ? F_MONOBOLD : F_MONO;
    return b ? i ? F_BOLDITALIC : F_BOLD : i ? F_ITALIC : s->weight == 5 ? F_MED : F_REG;
}

float box_text_w(const struct style *s, const char *t, int n) {
    float w = text_wn(box_font(s), s->fs, t, n);
    if (s->spacing || s->wspacing)
        for (int i = 0; i < n; i++) w += ((t[i] & 0xC0) != 0x80) * s->spacing + (t[i] == ' ') * s->wspacing;
    return w;
}

static float line_of(const struct style *s) {
    return s->lh > 0 ? s->lh : s->lh < 0 ? -s->lh * s->fs : line_h(box_font(s), s->fs);
}

static u32 upper(u32 c) {
    if (c < 128) return toupper(c);
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) || (c >= 0x430 && c <= 0x44F))
        return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x4FF) ||
        (c >= 0x1E00 && c <= 0x1EFF))
        return c & ~1u;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c : c - 1;
    return c == 0xFF ? 0x178 : c;
}

static u32 lower(u32 c) {
    if (c < 128) return tolower(c);
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F))
        return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x4FF)) return c | 1;
    return c;
}

// ---- building -----------------------------------------------------------------------------------
static struct wbox *mk(struct wbox *up, int k, struct node *n, const struct style *s) {
    struct wbox *b = get(&PG->ba, sizeof(*b));
    b->k = k;
    b->n = n;
    b->s = s;
    b->cspan = b->rspan = 1;
    if (up) {
        b->parent = up;
        b->link = up->link;
        if (up->last) up->last->next = b;
        else up->first = b;
        up->last = b;
    }
    return b;
}

static void add_text(struct wbox *up, const char *t, int len, const struct style *s) {
    if (!len) return;
    struct wbox *b = mk(up, K_TEXT, up->n, s);
    b->inl = true;
    b->text = t;
    b->len = len;
}

static void move_to(struct wbox *up, struct wbox *b) {
    b->next = NULL;
    b->parent = up;
    if (up->last) up->last->next = b;
    else up->first = b;
    up->last = b;
}

static struct wbox *wrap(struct wbox *up, int k, int display) {
    struct wbox *b = mk(NULL, k, up->n, css_anon(PG->css, up->s, display));
    b->parent = up;
    b->link = up->link;
    return b;
}

static bool is_blank(const struct wbox *b) {
    return b->k == K_TEXT && blank(b->text, b->len) && b->s->ws != WS_PRE && b->s->ws != WS_PREWRAP;
}

static bool in_flow(const struct wbox *b) { return !b->abs && !b->flt; }
static void finish(struct wbox *b);

static void blockify(struct wbox *b) {
    b->inl = false;
    if (b->k == K_INLINE) {
        b->k = K_BLOCK;
        finish(b);
    }
}

static void grid_of(struct wbox *t) {  // which cell stands where
    int cap = 0, nr = 0, nc = 0;
    struct tcell *v = NULL;
    int n = 0;
    for (struct wbox *r = t->first; r; r = r->next)
        if (r->k == K_ROW) nr++;
    struct cells *g = get(&PG->ba, sizeof(*g));
    g->row = get(&PG->ba, (nr + 1) * sizeof(*g->row));
    int left[1000] = { 0 }, y = 0;
    for (struct wbox *r = t->first; r; r = r->next)
        if (r->k == K_ROW) {
            g->row[y] = r;
            int x = 0;
            for (struct wbox *c = r->first; c; c = c->next) {
                if (c->k != K_CELL) continue;
                while (x < 999 && left[x] > 0) x++;
                if (x >= 999) break;
                int cs = MIN(c->cspan, 999 - x), rs = c->rspan ? MIN(c->rspan, nr - y) : nr - y;
                if (n == cap) v = realloc(v, (cap = cap * 2 + 32) * sizeof(*v));
                v[n++] = (struct tcell){ c, y, x, rs, cs };
                for (int i = 0; i < cs; i++) left[x + i] = rs;
                x += cs;
                nc = MAX(nc, x);
            }
            for (int i = 0; i < 999; i++)
                if (left[i] > 0) left[i]--;
            y++;
        }
    g->v = get(&PG->ba, (n + 1) * sizeof(*v));
    if (n) memcpy(g->v, v, n * sizeof(*v));
    free(v);
    g->n = n;
    g->nr = nr;
    g->nc = nc;
    g->col = get(&PG->ba, (nc + 1) * sizeof(*g->col));
    t->cells = g;
    int x = 0;
    for (struct node *k = t->n ? t->n->first : NULL; k; k = k->next)
        if (k->tag == T_colgroup || k->tag == T_col)
            for (struct node *c = k->tag == T_col ? k : k->first; c && x < nc; c = k->tag == T_col ? NULL : c->next)
                if (c->tag == T_col) {
                    const char *sp = attr(c, "span"), *w = attr(c, "width");
                    struct length l = { .k = L_AUTO };
                    if (c->st && is_len(c->st->w)) l = c->st->w;
                    else if (w && atof(w) > 0)
                        l = strchr(w, '%') ? (struct length){ .pc = atof(w), .k = L_LEN }
                                           : (struct length){ .px = atof(w), .k = L_LEN };
                    for (int i = 0; i < MAX(1, sp ? atoi(sp) : 1) && x < nc; i++) g->col[x++] = l;
                }
    if (t->s->collapse) {  // neighbours share one line
        int *bot = calloc(nc + 1, sizeof(int));
        for (int i = 0; i < g->n; i++) {
            struct tcell *q = &g->v[i];
            const struct style *s = q->b->s;
            if (s->bw[3] > 0)
                q->b->nl = q->c ? i && g->v[i - 1].r == q->r && g->v[i - 1].c + g->v[i - 1].cs == q->c &&
                        g->v[i - 1].b->s->bw[1] > 0
                                : t->s->bw[3] > 0;
            if (s->bw[0] > 0) q->b->nt = q->r ? bot[q->c] == q->r : t->s->bw[0] > 0;
            for (int k = 0; k < q->cs; k++) bot[q->c + k] = s->bw[2] > 0 ? q->r + q->rs : -1;
        }
        free(bot);
    }
}

static void finish(struct wbox *b) {  // gives every box children of one kind
    struct wbox *list = b->first, *next;
    if (b->k == K_TABLE) {  // captions and rows
        b->first = b->last = NULL;
        struct wbox *row = NULL, *cell = NULL;
        for (struct wbox *c = list; c; c = next) {
            next = c->next;
            if (c->k == K_ROWS) {
                row = cell = NULL;
                for (struct wbox *r = c->first, *t; r; r = t) {
                    t = r->next;
                    if (r->k == K_ROW) {
                        if (c->s->bg || c->s->hidden) r->gs = c->s;
                        move_to(b, r);
                        row = NULL;
                    } else if (!is_blank(r)) {
                        if (!row) {
                            row = wrap(b, K_ROW, D_ROW);
                            move_to(b, row);
                        }
                        if (r->k == K_CELL) move_to(row, r);
                        else {
                            struct wbox *q = wrap(row, K_CELL, D_CELL);
                            q->root = true;
                            move_to(row, q);
                            move_to(q, r);
                            finish(q);
                        }
                    }
                }
                row = NULL;
                continue;
            }
            if (c->k == K_ROW) {
                row = cell = NULL;
                move_to(b, c);
                continue;
            }
            if (c->s->display == D_CAPTION && c->k == K_BLOCK) {
                c->root = true;
                move_to(b, c);
                continue;
            }
            if (is_blank(c) || c->k == K_BR) continue;
            if (!row) {
                row = wrap(b, K_ROW, D_ROW);
                move_to(b, row);
                cell = NULL;
            }
            if (c->k == K_CELL) {
                move_to(row, c);
                cell = NULL;
                continue;
            }
            if (!cell) {
                cell = wrap(row, K_CELL, D_CELL);
                cell->root = true;
                move_to(row, cell);
            }
            move_to(cell, c);
            if (!next || next->k == K_CELL || next->k == K_ROW || next->k == K_ROWS) finish(cell);
        }
        grid_of(b);
        return;
    }
    if (b->k == K_ROW) {
        b->first = b->last = NULL;
        struct wbox *cell = NULL;
        for (struct wbox *c = list; c; c = next) {
            next = c->next;
            if (c->k == K_CELL) {
                move_to(b, c);
                cell = NULL;
                continue;
            }
            if (is_blank(c) && !cell) continue;
            if (!cell) {
                cell = wrap(b, K_CELL, D_CELL);
                cell->root = true;
                move_to(b, cell);
            }
            move_to(cell, c);
            if (!next || next->k == K_CELL) finish(cell);
        }
        return;
    }
    if (b->k == K_ROWS || b->k == K_INLINE || b->k == K_ATOM || b->k == K_TEXT) return;
    bool items = b->k == K_FLEX || b->k == K_GRID, block = false, any = false;
    if (items) {  // everything is an item of its own, text in a box without a name
        b->first = b->last = NULL;
        struct wbox *run = NULL;
        for (struct wbox *c = list; c; c = next) {
            next = c->next;
            if (c->k == K_TEXT || c->k == K_BR) {
                if (!run && is_blank(c)) continue;
                if (!run) {
                    run = wrap(b, K_BLOCK, D_BLOCK);
                    run->root = true;
                    move_to(b, run);
                }
                move_to(run, c);
                if (!next || (next->k != K_TEXT && next->k != K_BR)) {
                    finish(run);
                    run = NULL;
                }
                continue;
            }
            if (c->k == K_CELL || c->k == K_ROW || c->k == K_ROWS) {
                struct wbox *t = wrap(b, K_TABLE, D_TABLE);
                t->root = true;
                move_to(b, t);
                move_to(t, c);
                finish(t);
                continue;
            }
            blockify(c);
            c->flt = 0;
            if (!c->abs) c->root = true;
            move_to(b, c);
        }
        return;
    }
    for (struct wbox *c = list; c; c = c->next) {
        if (!in_flow(c)) {
            any = true;
            continue;
        }
        if (!c->inl) block = true;
        else if (!is_blank(c)) any = true;
    }
    if (!block) {
        b->lines = any;
        if (!any) b->first = b->last = NULL;
        return;
    }
    b->first = b->last = NULL;
    struct wbox *run = NULL, *tab = NULL;
    bool solid = false;
    for (struct wbox *c = list; c; c = next) {
        next = c->next;
        bool part = c->k == K_CELL || c->k == K_ROW || c->k == K_ROWS;
        if (part) {
            if (!tab) {
                tab = wrap(b, K_TABLE, D_TABLE);
                tab->root = true;
                move_to(b, tab);
            }
            move_to(tab, c);
            struct wbox *z = next;
            while (z && is_blank(z)) z = z->next;
            if (!z || (z->k != K_CELL && z->k != K_ROW && z->k != K_ROWS)) {
                finish(tab);
                tab = NULL;
            }
            run = NULL;
            continue;
        }
        if (c->inl || (run && !in_flow(c))) {
            if (!run) {
                if (is_blank(c)) continue;
                run = wrap(b, K_BLOCK, D_BLOCK);
                solid = false;
                move_to(b, run);
            }
            solid |= in_flow(c);
            move_to(run, c);
            run->lines = true;
            (void)solid;
            continue;
        }
        run = NULL;
        move_to(b, c);
    }
}

static int ordinal(struct node *n) {
    int k = 0;
    struct node *p = n;
    for (int guard = 0; p && guard < 5000; p = p->prev, guard++)
        if (p->tag == T_li) {
            const char *v = attr(p, "value");
            if (v && *v) return atoi(v) + k;
            k++;
        }
    const char *st = n->parent ? attr(n->parent, "start") : NULL;
    return k + (st && *st ? atoi(st) - 1 : 0);
}

static const char *marker(struct node *n, int type) {
    int v = n->tag == T_li ? ordinal(n) : n->idx;
    char b[64] = "";
    switch (type) {
    case 1: return "•";
    case 2: return "◦";
    case 3: return "▪";
    case 11: return "▸";
    case 12: return "▾";
    case 4: snprintf(b, sizeof(b), "%d.", v); break;
    case 5: snprintf(b, sizeof(b), "%02d.", v); break;
    case 6:
    case 7: {
        char t[16];
        int k = 15;
        t[k] = 0;
        for (int x = v; x > 0 && k; x = (x - 1) / 26) t[--k] = (type == 6 ? 'a' : 'A') + (x - 1) % 26;
        snprintf(b, sizeof(b), "%s.", t + k);
        break;
    }
    case 8:
    case 9: {
        static const struct {
            int v;
            const char *s;
        } R_[] = { { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" }, { 50, "l" },
            { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } };
        if (v < 1 || v > 3999) {
            snprintf(b, sizeof(b), "%d.", v);
            break;
        }
        for (int i = 0; i < LEN(R_); i++)
            while (v >= R_[i].v) {
                strcat(b, R_[i].s);
                v -= R_[i].v;
            }
        if (type == 9)
            for (char *p = b; *p; p++) *p = toupper(*p);
        strcat(b, ".");
        break;
    }
    case 10: {
        char u[8];
        u[utf8_put(u, 0x3B1 + (MAX(v, 1) - 1) % 24)] = 0;
        snprintf(b, sizeof(b), "%s.", u);
        break;
    }
    default: return NULL;
    }
    return keep(&PG->ba, b, -1);
}

// srcset: "a.jpg 320w, b.jpg 640w" or "a.png, b.png 2x"
static const char *best_of(const char *set, float want, char *out, int size) {
    float best = -1;
    *out = 0;
    while (*set) {
        while (isspace((u8)*set) || *set == ',') set++;
        int n = 0;
        while (set[n] && !isspace((u8)set[n])) n++;
        if (!n) break;
        int un = n;
        while (un > 0 && set[un - 1] == ',') un--;
        const char *d = set + n;
        while (*d == ' ' || *d == '\n' || *d == '\t') d++;
        float v = 1;
        bool w = false;
        if (un == n) {
            v = atof(d);
            int k = strcspn(d, ",");
            w = memchr(d, 'w', k) != NULL;
            if (!v) v = 1;
            d += k;
        }
        float score = w ? v >= want ? 1e6f / v : v / 1e4f : v > 1.01f ? 0.5f / v : 1;
        if (un < size && score > best) {
            best = score;
            memcpy(out, set, un);
            out[un] = 0;
        }
        set = d;
    }
    return *out ? out : NULL;
}

static const char *pic_url(struct node *n) {
    static char b[4096];
    const char *s = attr(n, "src"), *v;
    static const char *const LAZY[] = { "data-src", "data-original", "data-lazy-src", "data-lazy", "data-url",
        "data-img-src" },
                             *const SETS[] = { "data-srcset", "data-lazy-srcset", "srcset" };
    if (!s || !*s || !strncmp(s, "data:", 5) || attr(n, "data-src"))
        for (int i = 0; i < LEN(LAZY); i++)
            if ((v = attr(n, LAZY[i])) && *v && *v != '{') return v;
    if (s && *s && strncmp(s, "data:", 5)) return s;
    for (int i = 0; i < LEN(SETS); i++)
        if ((v = attr(n, SETS[i])) && best_of(v, MIN(VW, 900), b, sizeof(b))) return b;
    if (n->parent && n->parent->tag == T_picture)
        for (struct node *k = n->parent->first; k; k = k->next)
            if (k->tag == T_source) {
                const char *t = attr(k, "type");
                if (t && (strstr(t, "avif") || strstr(t, "jxl"))) continue;
                for (int i = 0; i < 2; i++)
                    if ((v = attr(k, i ? "srcset" : "data-srcset")) && best_of(v, MIN(VW, 900), b, sizeof(b))) return b;
            }
    return s && *s ? s : NULL;
}

static const char *input_type(struct node *n) {
    const char *t = attr(n, "type");
    return t ? t : "text";
}

static void text_of(struct node *n, char *o, int size) {
    int k = strlen(o);
    for (struct node *c = n->first; c; c = next_node(c, n))
        if (c->text_node)
            for (int i = 0; i < c->len && k < size - 1; i++) {
                char ch = c->text[i];
                if (isspace((u8)ch)) ch = ' ';
                if (ch == '|') ch = '/';
                if (ch == ' ' && (!k || o[k - 1] == ' ')) continue;
                o[k++] = ch;
            }
    while (k && o[k - 1] == ' ') k--;
    o[k] = 0;
}

static struct control *control(struct node *n) {  // the state of a form field, made when it is seen first
    if (n->ctl) return n->ctl;
    struct arena *a = &PG->a;
    struct control *c = n->ctl = get(a, sizeof(*c));
    const char *t = input_type(n), *v = attr(n, "value");
    c->init = c->buf = "";
    if (n->tag == T_select) {
        c->kind = CT_SELECT;
        size_t cap = 256, k = 0;
        char *o = malloc(cap);
        int i = 0;
        for (struct node *q = n->first; q; q = next_node(q, n))
            if (q->tag == T_option) {
                char b[160] = "";
                const char *l = attr(q, "label");
                if (l) snprintf(b, sizeof(b), "%s", l);
                else text_of(q, b, sizeof(b));
                int m = strlen(b);
                if (k + m + 4 > cap) o = realloc(o, cap = (cap + m) * 2);
                if (i) o[k++] = '|';
                o[k++] = ' ';
                memcpy(o + k, b, m);
                k += m;
                if (attr(q, "selected") && !c->sel) c->sel = c->sel0 = i;
                i++;
            }
        o[k] = 0;
        c->items = keep(a, o, k);
        c->size = i;
        free(o);
        return c;
    }
    if (n->tag == T_textarea) {
        c->kind = CT_AREA;
        char *b = keep(a, "", 0);
        int m = 0;
        for (struct node *q = n->first; q; q = q->next)
            if (q->text_node) {
                b = keep(a, q->text, q->len);
                m = q->len;
            }
        c->init = b;
        c->ed = get(a, sizeof(struct edit));
        ed_init(c->ed);
        ed_set(c->ed, b, m);
        c->ed->wrap = c->ed->plain = true;
        c->ed->nums = c->ed->code = c->ed->complete = false;
        c->ed->font = F_REG;
        PG->neds++;
        return c;
    }
    if (n->tag == T_progress || n->tag == T_meter) {
        c->kind = CT_BAR;
        const char *mx = attr(n, "max");
        c->v = v ? atof(v) / (mx && atof(mx) > 0 ? atof(mx) : 1) : n->tag == T_meter ? 0 : -1;
        return c;
    }
    if (n->tag == T_button) {
        c->kind = attr(n, "type") && !strcasecmp(t, "button") ? CT_BUTTON
            : !strcasecmp(t, "reset")                         ? CT_RESET
                                                              : CT_SUBMIT;
        return c;
    }
    static const struct {
        const char *n;
        u8 k;
    } K[] = { { "password", CT_PASSWORD }, { "checkbox", CT_CHECK }, { "radio", CT_RADIO }, { "submit", CT_SUBMIT },
        { "reset", CT_RESET }, { "button", CT_BUTTON }, { "range", CT_RANGE }, { "file", CT_FILE },
        { "hidden", CT_HIDDEN }, { "image", CT_IMAGE } };
    c->kind = CT_TEXT;
    for (int i = 0; i < LEN(K); i++)
        if (!strcasecmp(t, K[i].n)) c->kind = K[i].k;
    if (c->kind == CT_CHECK || c->kind == CT_RADIO) c->checked = c->checked0 = attr(n, "checked") != NULL;
    else if (c->kind == CT_RANGE) {
        const char *lo = attr(n, "min"), *hi = attr(n, "max");
        float a0 = lo ? atof(lo) : 0, b0 = hi ? atof(hi) : 100;
        c->v = v ? atof(v) : (a0 + b0) / 2;
    } else if (c->kind == CT_TEXT || c->kind == CT_PASSWORD) {
        int m = v ? strlen(v) : 0;
        const char *ml = attr(n, "maxlength");
        c->size = MAX(ml && atoi(ml) > 0 ? MIN(atoi(ml) * 4 + 1, 4096) : 1024, m + 1);
        c->buf = get(a, c->size);
        if (m) memcpy(c->buf, v, m);
        c->init = keep(a, v ? v : "", -1);
    }
    return c;
}

struct control *page_control(struct page *p, struct node *n) {
    PG = p;
    return control(n);
}

static void kids(struct wbox *b, struct node *n, int depth);

static void pseudo(struct wbox *up, struct node *n, const struct style *s) {  // ::before and ::after
    if (!s || s->display == D_NONE || s->hidden == 2 || (s->pos == PO_FIXED && !is_len(s->inset[0]))) return;
    bool inl = s->display == D_INLINE && !s->flt && s->pos < PO_ABS;
    struct wbox *b = mk(up, inl ? K_INLINE : s->display == D_FLEX || s->display == D_IFLEX ? K_FLEX : K_BLOCK, n, s);
    b->inl = inl || s->display == D_IBLOCK || s->display == D_IFLEX || s->display == D_ITABLE;
    b->abs = s->pos == PO_ABS || s->pos == PO_FIXED;
    b->flt = s->flt;
    b->root = !inl && (b->inl || b->abs || b->flt || s->clip_x || s->root || b->k == K_FLEX);
    if (b->abs || b->flt) b->inl = false;
    add_text(b, s->content, strlen(s->content), s);
    finish(b);
}

static void build(struct wbox *up, struct node *n, int depth) {
    // dots that only count visitors
    if (n->text_node) {
        add_text(up, n->text, n->len, n->parent->st);
        return;
    }
    const struct style *s = n->st;
    if (!s || s->display == D_NONE || s->hidden == 2 || depth > 500) return;
    int t = n->tag, d = s->display;
    if (t == T_img) {
        const char *w = attr(n, "width"), *h = attr(n, "height");
        if (w && h && atoi(w) < 2 && atoi(h) < 2 && isdigit((u8)*w) && isdigit((u8)*h) && !strchr(w, '%')) return;
    }
    // bars at the bottom of the window: nothing could close them without scripts
    if (s->pos == PO_FIXED && !is_len(s->inset[0]) && is_len(s->inset[2])) return;
    if (t == T_br) {
        struct wbox *b = mk(up, K_BR, n, s);
        b->inl = true;
        return;
    }
    if (t == T_wbr) {
        struct wbox *b = mk(up, K_WBR, n, s);
        b->inl = true;
        return;
    }
    if (d == D_COL) return;
    // the picture without scripts is there already
    if (t == T_noscript && n->first) {
        struct node *k = n->first;
        while (k && k->text_node && blank(k->text, k->len)) k = k->next;
        struct node *p = n->prev;
        while (p && p->text_node && blank(p->text, p->len)) p = p->prev;
        if (k && k->tag == T_img && p && (p->tag == T_img || p->tag == T_picture)) return;
    }
    if (d == D_CONTENTS) {
        pseudo(up, n, n->before);
        kids(up, n, depth);
        pseudo(up, n, n->after);
        return;
    }
    bool atom = t == T_img || t == T_svg || t == T_select || t == T_textarea || t == T_iframe || t == T_video ||
        t == T_audio || t == T_embed || t == T_frame || t == T_progress || t == T_meter,
         label = false;
    if (t == T_input) {
        struct control *c = control(n);
        if (c->kind == CT_HIDDEN) return;
        label = c->kind == CT_SUBMIT || c->kind == CT_RESET || c->kind == CT_BUTTON;
        atom = !label;
    }
    if (t == T_canvas && !n->first) return;
    int k = K_BLOCK;
    bool inl = false;
    switch (d) {
    case D_INLINE:
        k = K_INLINE;
        inl = true;
        break;
    case D_IBLOCK: inl = true; break;
    case D_FLEX: k = K_FLEX; break;
    case D_IFLEX:
        k = K_FLEX;
        inl = true;
        break;
    case D_GRID: k = K_GRID; break;
    case D_IGRID:
        k = K_GRID;
        inl = true;
        break;
    case D_TABLE: k = K_TABLE; break;
    case D_ITABLE:
        k = K_TABLE;
        inl = true;
        break;
    case D_ROWS: k = K_ROWS; break;
    case D_ROW: k = K_ROW; break;
    case D_CELL: k = K_CELL; break;
    }
    if (atom) {
        k = K_ATOM;
        inl = d == D_INLINE || d == D_IBLOCK || d == D_IFLEX || d == D_IGRID || d == D_ITABLE;
    } else if ((label || t == T_button) && k == K_INLINE) k = K_BLOCK;
    struct wbox *b = mk(up, k, n, s);
    b->abs = s->pos == PO_ABS || s->pos == PO_FIXED;
    b->flt = s->flt;
    b->inl = inl && !b->abs && !b->flt;
    b->root = k != K_INLINE &&
        (inl || b->abs || b->flt || k == K_TABLE || k == K_FLEX || k == K_GRID || k == K_CELL || k == K_ATOM ||
            s->clip_x || s->clip_y || s->root || t == T_button || t == T_fieldset);
    if ((t == T_a && attr(n, "href")) || t == T_button || t == T_label || label ||
        (t == T_input && n->ctl->kind == CT_IMAGE) || (t == T_summary && n->parent->tag == T_details))
        b->link = n;
    if (k == K_CELL) {
        const char *v = attr(n, "colspan"), *r = attr(n, "rowspan");
        b->cspan = v ? clampf(atoi(v), 1, 999) : 1;
        b->rspan = r ? clampf(atoi(r), 0, 5000) : 1;
    }
    if (atom) {
        if (t == T_select || t == T_textarea || t == T_progress || t == T_meter) control(n);
        const char *u = t == T_img                     ? pic_url(n)
            : t == T_input && n->ctl->kind == CT_IMAGE ? attr(n, "src")
            : t == T_video                             ? attr(n, "poster")
                                                       : NULL;
        if (u && *u) b->img = page_picture(PG, u);
        if ((t == T_img || t == T_svg) && PG->npics == PG->cappics)
            PG->pics = realloc(PG->pics, (PG->cappics = PG->cappics * 2 + 64) * sizeof(*PG->pics));
        if (b->img && PG->npics < PG->cappics) PG->pics[PG->npics++] = b;
        if (t == T_iframe || t == T_video || t == T_audio || t == T_embed || t == T_frame) b->link = n;
        return;
    }
    if (d == D_LIST && s->list) {
        b->mark = marker(n, s->list);
        if (b->mark && s->list_in) {
            char *m = get(&PG->ba, 80);
            snprintf(m, 80, "%s ", b->mark);
            struct wbox *q = mk(b, K_TEXT, n, s);
            q->inl = true;
            q->text = m;
            q->len = strlen(m);
            b->mark = NULL;
        }
    }
    if (label) {
        const char *v = attr(n, "value");
        if (!v) v = n->ctl->kind == CT_SUBMIT ? "Submit" : n->ctl->kind == CT_RESET ? "Reset" : "";
        add_text(b, v, strlen(v), s);
    } else {
        pseudo(b, n, n->before);
        kids(b, n, depth);
        pseudo(b, n, n->after);
    }
    if (t == T_button) control(n);
    if (k == K_INLINE)
        for (struct wbox *c = b->first; c; c = c->next)
            if (in_flow(c) && !c->inl) {
                b->k = K_BLOCK;
                b->inl = false;
                b->was_inl = true;
                break;
            }
    finish(b);
}

static void kids(struct wbox *b, struct node *n, int depth) {
    if (n->tag == T_details && !(n->flags & NF_OPEN)) {
        for (struct node *k = n->first; k; k = k->next)
            if (k->tag == T_summary) {
                build(b, k, depth + 1);
                return;
            }
        add_text(b, "▸ Details", 11, n->st);
        return;
    }
    for (struct node *k = n->first; k; k = k->next) build(b, k, depth + 1);
}

struct wbox *box_build(struct page *p) {
    PG = p;
    VW = p->vw;
    VH = p->vh;
    arena_free(&p->ba);
    p->npics = 0;
    const struct style *s = p->root->st;
    struct wbox *b = mk(NULL, K_BLOCK, p->root, s);
    b->root = true;
    if (s && s->display != D_NONE) {
        if (s->display == D_FLEX) b->k = K_FLEX;
        if (s->display == D_GRID) b->k = K_GRID;
        pseudo(b, p->root, p->root->before);
        kids(b, p->root, 0);
        finish(b);
    }
    return b;
}

// ---- the parts of lines -------------------------------------------------------------------------
struct flat {
    struct item *v;
    int n, cap, col;
    bool sp;
};

static struct item *drop_in(struct flat *f, int k, struct wbox *b) {
    if (f->n == f->cap) f->v = realloc(f->v, (f->cap = f->cap * 2 + 64) * sizeof(*f->v));
    struct item *i = &f->v[f->n++];
    memset(i, 0, sizeof(*i));
    i->k = k;
    i->b = b;
    return i;
}

static void word(struct flat *f, struct wbox *b, const char *s, int n, bool brk) {
    if (n <= 0) return;
    struct item *i = drop_in(f, IT_WORD, b);
    i->s = s;
    i->n = n;
    i->w = box_text_w(b->s, s, n);
    i->brk = brk;
}

static bool cjk(u32 c) {
    return (c >= 0x2E80 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) ||
        (c >= 0x20000 && c < 0x40000);
}

static void words(struct flat *f, struct wbox *b) {
    const struct style *s = b->s;
    if (s->family == FA_ICONS) return;
    const char *t = b->text;
    int n = b->len, tabs = 0;
    for (int i = 0; i < n; i++) tabs += t[i] == '\t';
    bool keep_ = s->ws == WS_PRE || s->ws == WS_PREWRAP, wrap_ = s->ws != WS_NOWRAP && s->ws != WS_PRE;
    char *o = get(&PG->ba, n + n / 2 + tabs * 8 + 8);
    int k = 0, from = 0;
    bool cap = true;
#define CUT(b_)                             \
    do {                                    \
        word(f, b, o + from, k - from, b_); \
        from = k;                           \
    } while (0)
    for (int i = 0; i < n;) {
        u8 c = t[i];
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f') {
            i++;
            cap = true;
            if (keep_) {
                if (c == '\r') continue;
                if (c == '\n') {
                    CUT(false);
                    drop_in(f, IT_BREAK, b);
                    f->col = 0;
                    f->sp = true;
                    continue;
                }
                int m = c == '\t' ? 8 - f->col % 8 : 1;
                f->col += m;
                if (s->ws == WS_PRE) {
                    while (m--) o[k++] = ' ';
                    continue;
                }
                CUT(false);
                while (m--) o[k++] = ' ';
                struct item *q = drop_in(f, IT_SPACE, b);
                q->s = o + from;
                q->n = k - from;
                q->w = box_text_w(s, q->s, q->n);
                q->brk = true;
                from = k;
                continue;
            }
            if (c == '\n' && s->ws == WS_PRELINE) {
                CUT(false);
                drop_in(f, IT_BREAK, b);
                f->sp = true;
                continue;
            }
            if (f->sp) continue;
            CUT(false);
            o[k++] = ' ';
            struct item *q = drop_in(f, IT_SPACE, b);
            q->s = o + from;
            q->n = 1;
            q->w = box_text_w(s, " ", 1);
            q->brk = wrap_;
            from = k;
            f->sp = true;
            continue;
        }
        u32 cp;
        int l = utf8_get(t + i, &cp);
        if (l < 1) l = 1;
        i += l;
        if (cp == 0x200B) {
            CUT(wrap_);
            continue;
        }
        if (cp == 0xAD || (cp >= 0x200C && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) || cp == 0x2060 ||
            cp == 0xFEFF || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xE000 && cp <= 0xF8FF) || cp >= 0xE0000 ||
            cp < 32)
            continue;
        if (s->upper == 1 || (s->upper == 3 && cap)) cp = upper(cp);
        else if (s->upper == 2) cp = lower(cp);
        cap = !(cp < 128 ? isalnum(cp) || cp == '\'' : true);
        f->sp = false;
        f->col++;
        if (wrap_ && cjk(cp) && k > from && !(cp >= 0x3001 && cp <= 0x3002) && cp != 0xFF0C && cp != 0xFF01 &&
            cp != 0xFF1F)
            CUT(true);
        k += utf8_put(o + k, cp);
        if (wrap_ &&
            (cjk(cp) || cp == 0x2013 || cp == 0x2014 ||
                (cp == '-' && k - from > 1 && isalnum((u8)o[k - 2]) && i < n && isalpha((u8)t[i]))))
            CUT(true);
    }
    CUT(false);
}

static void flat(struct flat *f, struct wbox *b) {
    if (b->abs) {
        drop_in(f, IT_ABS, b);
        return;
    }
    if (b->flt) {
        drop_in(f, IT_FLOAT, b);
        return;
    }
    switch (b->k) {
    case K_TEXT: words(f, b); return;
    case K_BR:
        drop_in(f, IT_BREAK, b);
        f->sp = true;
        f->col = 0;
        return;
    case K_WBR:
        if (f->n) f->v[f->n - 1].brk = true;
        return;
    case K_INLINE: {
        const struct style *s = b->s;
        struct item *i = drop_in(f, IT_OPEN, b);
        i->w = css_len(s->m[3], 0) + s->bw[3] + css_len(s->p[3], 0);
        for (struct wbox *c = b->first; c; c = c->next) flat(f, c);
        i = drop_in(f, IT_CLOSE, b);
        i->w = css_len(s->m[1], 0) + s->bw[1] + css_len(s->p[1], 0);
        return;
    }
    default: {
        bool w = b->parent->s->ws != WS_NOWRAP && b->parent->s->ws != WS_PRE;
        for (int j = f->n - 1; j >= 0 && w; j--)
            if (f->v[j].k != IT_OPEN) {
                if (f->v[j].k != IT_ABS) f->v[j].brk = true;
                break;
            }
        drop_in(f, IT_ATOM, b)->brk = w;
        f->sp = false;
    }
    }
}

static void items(struct wbox *b) {
    if (b->items) return;
    struct flat f = { .sp = true };
    for (struct wbox *c = b->first; c; c = c->next) flat(&f, c);
    b->items = get(&PG->ba, (f.n + 1) * sizeof(*f.v));
    if (f.n) memcpy(b->items, f.v, f.n * sizeof(*f.v));
    b->nitems = f.n;
    free(f.v);
}

// ---- sizes --------------------------------------------------------------------------------------
static void edges(struct wbox *b, float cbw) {  // margins, borders and padding in pixels
    const struct style *s = b->s;
    for (int i = 0; i < 4; i++) {
        b->b[i] = s->bw[i];
        b->p[i] = MAX(css_len(s->p[i], cbw), 0);
        b->m[i] = css_len(s->m[i], cbw);
    }
    if (b->was_inl) b->m[0] = b->m[2] = 0;
    if (b->k == K_CELL) {
        b->m[0] = b->m[1] = b->m[2] = b->m[3] = 0;
        if (b->nl) b->b[3] = 0;
        if (b->nt) b->b[0] = 0;
    }
    if (b->k == K_ROW) memset(b->b, 0, sizeof(b->b)), memset(b->p, 0, sizeof(b->p)), memset(b->m, 0, sizeof(b->m));
    if (b->k == K_TABLE && s->collapse) memset(b->p, 0, sizeof(b->p));
    bool plain = b->k == K_BLOCK && !b->root && !b->lines;
    b->ctop = plain && !b->b[0] && !b->p[0];
    b->cbot = plain && !b->b[2] && !b->p[2] && !is_len(s->h) &&
        !(is_len(s->minh) && s->minh.k == L_LEN && (s->minh.px || s->minh.pc));
}

static float padw(const struct wbox *b) { return b->b[1] + b->b[3] + b->p[1] + b->p[3]; }
static float padh(const struct wbox *b) { return b->b[0] + b->b[2] + b->p[0] + b->p[2]; }
static bool has_pc(struct length l) { return l.k == L_EXPR || (l.k == L_LEN && l.pc); }
static void measure(struct wbox *b);

static float fit(struct wbox *b, float room) {
    measure(b);
    return MIN(b->mx, MAX(b->mn, room));
}

static float one_w(struct wbox *b, struct length l, float cbw) {
    if (is_len(l)) return MAX(css_len(l, cbw) + (b->s->border_box ? 0 : padw(b)), padw(b));
    if (l.k == L_MIN || l.k == L_MAX || l.k == L_FIT) {
        bool z = b->sizedw;
        if (z) return -1;
        b->sizedw = true;
        measure(b);
        b->sizedw = false;
        return l.k == L_MIN ? b->mn : l.k == L_MAX ? b->mx : MIN(b->mx, MAX(b->mn, cbw - b->m[1] - b->m[3]));
    }
    return -1;
}

static float clamp_w(struct wbox *b, float w, float cbw) {
    float m = one_w(b, b->s->maxw, cbw);
    if (m >= 0 && w > m) w = m;
    m = one_w(b, b->s->minw, cbw);
    if (m >= 0 && w < m) w = m;
    return MAX(w, 0);
}

// the border box, -1 = automatic
static float css_w(struct wbox *b, float cbw) {
    float w = one_w(b, b->s->w, cbw);
    return w < 0 ? -1 : clamp_w(b, w, cbw);
}

static float one_h(struct wbox *b, struct length l, float ch) {
    if (!is_len(l) || (has_pc(l) && ch < 0)) return -1;
    return MAX(css_len(l, MAX(ch, 0)) + (b->s->border_box ? 0 : padh(b)), 0);
}

static float clamp_h(struct wbox *b, float h, float ch) {
    float m = one_h(b, b->s->maxh, ch);
    if (m >= 0 && h > m && !(b->s->clip_y == 2 && m >= VH * 0.6f)) h = m;
    m = one_h(b, b->s->minh, ch);
    if (m >= 0 && h < m) h = m;
    return h;
}

static float css_h(struct wbox *b, float ch) {
    if (b->k == K_INLINE) return -1;
    float h = one_h(b, b->s->h, ch);
    return h < 0 ? -1 : clamp_h(b, h, ch);
}

static void atom_size(struct wbox *b, float cbw, float ch, float *ow, float *oh) {  // pictures, fields: the border box
    struct node *n = b->n;
    const struct style *s = b->s;
    float iw = 0, ih = 0, pw = padw(b), ph = padh(b), ratio = s->ratio;
    bool field = false;
    const char *aw = attr(n, "width"), *ah = attr(n, "height");
    if (n->tag == T_img || (n->tag == T_input && n->ctl->kind == CT_IMAGE)) {
        if (b->img && b->img->w) {
            iw = b->img->w;
            ih = b->img->h;
        } else if (aw && ah && atof(aw) > 0 && atof(ah) > 0 && !strchr(aw, '%') && !strchr(ah, '%')) {
            iw = atof(aw);
            ih = atof(ah);
        } else {
            const char *alt = attr(n, "alt");
            if (b->img && b->img->state == 3 && alt && !*alt) iw = ih = 0;
            else {
                iw = b->img || (alt && *alt) ? MIN(text_w(F_REG, 13, alt ? alt : "") + 26, 260) : 0;
                ih = iw ? 24 : 0;
            }
            if (!iw) {
                *ow = MAX(css_w(b, cbw), 0);
                *oh = MAX(css_h(b, ch), 0);
                return;
            }
        }
        if (!ratio && ih > 0) ratio = iw / ih;
    } else if (n->tag == T_svg) {
        svg_size(n, &iw, &ih);
        if (ih > 0) ratio = iw / ih;
    } else if (n->tag == T_iframe || n->tag == T_embed) {
        iw = 300;
        ih = 150;
    } else if (n->tag == T_frame) {
        iw = VW - 40;
        ih = 60;
    } else if (n->tag == T_video) {
        iw = b->img && b->img->w ? b->img->w : 480;
        ih = b->img && b->img->w ? b->img->h : 270;
        ratio = iw / ih;
        if (!is_len(s->w) && iw > VW - 60) {
            iw = VW - 60;
            ih = iw / ratio;
        }
    } else if (n->tag == T_audio) {
        iw = 300;
        ih = 44;
    } else {
        struct control *c = n->ctl;
        float lh = line_h(F_REG, s->fs);
        field = true;
        const char *z = attr(n, "size");
        switch (c->kind) {
        case CT_CHECK:
        case CT_RADIO: iw = ih = 16; break;
        case CT_SELECT: {
            float m = 20;
            for (const char *p = c->items; *p;) {
                int k = strcspn(p, "|");
                m = MAX(m, box_text_w(s, p, k));
                p += k;
                if (*p) p++;
            }
            iw = MIN(m + 8, 420);
            ih = MAX(lh, line_of(s));
            break;
        }
        case CT_AREA: {
            const char *co = attr(n, "cols"), *ro = attr(n, "rows");
            iw = (co && atoi(co) > 0 ? atoi(co) : 24) * s->fs * 0.56f + 12;
            ih = (ro && atoi(ro) > 0 ? atoi(ro) : 3) * lh * 1.12f + 4;
            break;
        }
        case CT_RANGE:
            iw = 140;
            ih = 20;
            break;
        case CT_FILE:
            iw = 250;
            ih = lh;
            break;
        case CT_BAR:
            iw = 160;
            ih = 14;
            break;
        default: iw = (z && atoi(z) > 0 ? atoi(z) : 22) * s->fs * 0.52f; ih = MAX(lh, s->lh ? line_of(s) : 0);
        }
    }
    float w = css_w(b, cbw), h = css_h(b, ch);
    if (w < 0 && h < 0) {
        w = iw + pw;
        h = ih + ph;
        float c = clamp_w(b, w, cbw);
        if (c != w) {
            if (ratio) h = (c - pw) / ratio + ph;
            w = c;
        }
        c = clamp_h(b, h, ch);
        if (c != h) {
            if (ratio && !field) w = clamp_w(b, (c - ph) * ratio + pw, cbw);
            h = c;
        }
    } else if (h < 0) h = clamp_h(b, ratio ? (w - pw) / ratio + ph : ih + ph, ch);
    else if (w < 0) w = clamp_w(b, ratio ? (h - ph) * ratio + pw : iw + pw, cbw);
    *ow = MAX(w, 0);
    *oh = MAX(h, 0);
}

static void outer(struct wbox *c, float *mn, float *mx) {
    measure(c);
    float m = (c->s->m[1].k == L_LEN ? c->s->m[1].px : 0) + (c->s->m[3].k == L_LEN ? c->s->m[3].px : 0);
    *mn = MAX(c->mn + m, 0);
    *mx = MAX(c->mx + m, 0);
}

static void col_widths(struct wbox *b, float *mn, float *mx, float *pc);
static bool any_tracks(struct wbox *b, float cw, int *n, struct track **t, float gap);
static void settle(const struct style *s, const struct style *q, int axis, int n, int *at, int *sp);
static void measure(struct wbox *b) {  // the narrowest and the widest the box wants to be
    if (b->sized) return;
    b->sized = true;
    const struct style *s = b->s;
    edges(b, 0);
    float pw = padw(b), mn = 0, mx = 0, a, c;
    if (b->k == K_ATOM) {
        float w, h;
        atom_size(b, VW, -1, &w, &h);
        b->mx = w;
        b->mn = has_pc(s->w) || has_pc(s->maxw) ? pw : w;
        return;
    }
    bool fixed = s->w.k == L_LEN && !s->w.pc && b->k != K_TABLE && b->k != K_CELL;
    if (fixed) {
        mn = mx = s->w.px + (s->border_box ? 0 : pw);
        goto limit;
    }
    if (b->k == K_TABLE) {
        struct cells *g = b->cells;
        int n = g->nc;
        float *x = get(&PG->la, (n + 1) * 3 * sizeof(float));
        col_widths(b, x, x + n, x + 2 * n);
        for (int i = 0; i < n; i++) {
            mn += x[i];
            mx += x[n + i];
        }
        float sp = s->collapse ? 0 : (n + 1) * s->bspace[0];
        mn += sp;
        mx += sp;
        if (s->w.k == L_LEN && !s->w.pc) mx = mn = MAX(mn, s->w.px - (s->border_box ? pw : 0));
        for (struct wbox *q = b->first; q; q = q->next)
            if (q->k == K_BLOCK) {
                outer(q, &a, &c);
                mn = MAX(mn, a);
            }
        mx = MAX(mx, mn);
    } else if (b->k == K_FLEX) {
        bool row = s->fdir < 2;
        float gap = css_len(s->gap[row ? 1 : 0], 0);
        int k = 0;
        for (struct wbox *q = b->first; q; q = q->next) {
            if (q->abs) continue;
            outer(q, &a, &c);
            if (row && is_len(q->s->basis) && !has_pc(q->s->basis) && q->s->basis.px > 0)
                c = MAX(q->s->basis.px + (q->s->border_box ? 0 : padw(q)), a);
            if (!row) {
                mn = MAX(mn, a);
                mx = MAX(mx, c);
            } else {
                mx += c;
                if (s->fwrap) mn = MAX(mn, a);
                else mn += q->s->shrink > 0 || !fixed ? a : c;
            }
            k++;
        }
        if (row && k) {
            mx += gap * (k - 1);
            if (!s->fwrap) mn += gap * (k - 1);
        }
    } else if (b->k == K_GRID) {
        struct track *t;
        int n, nt;
        any_tracks(b, 0, &nt, &t, 0);
        n = MAX(nt, s->areas ? s->areas->cols : 1);
        float gap = css_len(s->gap[1], 0);
        float *x = get(&PG->la, n * 2 * sizeof(float));
        int i = 0;
        for (struct wbox *q = b->first; q; q = q->next) {
            if (q->abs) continue;
            outer(q, &a, &c);
            int sp, at;
            settle(s, q->s, 1, n, &at, &sp);
            if (at < 0 || at >= n) at = i % n;
            if (sp == 1) {
                x[at] = MAX(x[at], a);
                x[n + at] = MAX(x[n + at], c);
            } else mn = MAX(mn, a);
            i += sp;
        }
        float sn = 0, sx = 0;
        for (int j = 0; j < n; j++) {
            if (t && j < nt && t[j].min.k == L_LEN && !t[j].min.pc && t[j].max.k == L_LEN && !t[j].fr)
                x[j] = x[n + j] = t[j].min.px;
            sn += x[j];
            sx += x[n + j];
        }
        mn = MAX(mn, sn + gap * (n - 1));
        mx = MAX(sx + gap * (n - 1), mn);
    } else if (b->lines) {
        items(b);
        float run = 0, part = 0, sp = 0;
        for (int i = 0; i < b->nitems; i++) {
            struct item *t = &b->items[i];
            float lo = t->w, hi = t->w;
            if (t->k == IT_ABS) continue;
            if (t->k == IT_ATOM || t->k == IT_FLOAT) {
                outer(t->b, &lo, &hi);
                if (t->k == IT_FLOAT) {
                    mn = MAX(mn, lo);
                    run += hi;
                    continue;
                }
            }
            if (t->k == IT_BREAK) {
                mx = MAX(mx, run - sp);
                mn = MAX(mn, part);
                run = part = sp = 0;
                continue;
            }
            if (t->k == IT_SPACE) {
                if (t->brk) {
                    mn = MAX(mn, part);
                    part = 0;
                } else part += t->w;
                run += t->w;
                sp = t->w;
                continue;
            }
            if (t->k == IT_WORD && t->b->s->brk && s->ws != WS_NOWRAP) lo = MIN(lo, s->fs);
            part += lo;
            run += hi;
            if (t->w || hi) sp = 0;
            if (t->brk) {
                mn = MAX(mn, part);
                part = 0;
            }
        }
        mx = MAX(mx, run - sp);
        mn = MAX(mn, part);
        mx = MAX(mx, mn) + css_len(s->indent, 0);
    } else {
        float row = 0;
        for (struct wbox *q = b->first; q; q = q->next) {
            if (q->abs) continue;
            outer(q, &a, &c);
            mn = MAX(mn, a);
            if (q->flt) {
                row += c;
                mx = MAX(mx, row);
            } else {
                mx = MAX(mx, c);
                row = 0;
            }
        }
    }
    if (b->k == K_CELL && s->w.k == L_LEN && !s->w.pc) {
        float w = s->w.px - (s->border_box ? pw : 0);
        mx = MAX(w, mn);
        if (s->ws == WS_NOWRAP) mn = MAX(mn, MIN(w, mx));
    }
    mn += pw;
    mx += pw;

limit:
    if (s->maxw.k == L_LEN && !s->maxw.pc) {
        float m = s->maxw.px + (s->border_box ? 0 : pw);
        mx = MIN(mx, m);
        mn = MIN(mn, m);
    }
    if (s->minw.k == L_LEN && !s->minw.pc) {
        float m = s->minw.px + (s->border_box ? 0 : pw);
        mn = MAX(mn, m);
        mx = MAX(mx, m);
    }
    b->mn = ceilf(mn * 8) / 8;
    b->mx = ceilf(MAX(mx, mn) * 8) / 8;
}

// ---- floats -------------------------------------------------------------------------------------
static void room(const struct bfc *f, float y, float h, float x0, float x1, float *l, float *r) {
    *l = x0;
    *r = x1;
    for (int i = 0; f && i < f->n; i++) {
        const struct flt *q = &f->f[i];
        if (q->y < y + MAX(h, 0.01f) && q->y + q->h > y + 0.01f) {
            if (q->side == 1) *l = MAX(*l, q->x + q->w);
            else *r = MIN(*r, q->x);
        }
    }
}

static float below(const struct bfc *f, float y) {
    float b = 1e18;
    for (int i = 0; i < f->n; i++) {
        float e = f->f[i].y + f->f[i].h;
        if (e > y + 0.01f) b = MIN(b, e);
    }
    return b;
}

static float clear_y(const struct bfc *f, int side, float y) {
    for (int i = 0; f && i < f->n; i++)
        if (side & f->f[i].side) y = MAX(y, f->f[i].y + f->f[i].h);
    return y;
}

static void put_float(struct bfc *f, float w, float h, int side, float y, float x0, float x1, float *X, float *Y) {
    for (int i = 0; i < f->n; i++) y = MAX(y, f->f[i].y);
    float l, r;
    for (int guard = 0; guard < 1000; guard++) {
        room(f, y, 0, x0, x1, &l, &r);
        if (r - l + 0.01f >= w || (l <= x0 && r >= x1)) break;
        float n = below(f, y);
        if (n > 1e17) break;
        y = n;
    }
    if (f->n == f->cap) {
        struct flt *o = get(&PG->la, (f->cap * 2 + 8) * sizeof(*o));
        if (f->n) memcpy(o, f->f, f->n * sizeof(*o));
        f->f = o;
        f->cap = f->cap * 2 + 8;
    }
    *X
    = side == 1 ? l : r - w;
    *Y = y;
    if (h > 0 && w > 0) f->f[f->n++] = (struct flt) {
            *X
            , y, w, h, side
        };
}

// ---- layout -------------------------------------------------------------------------------------
// w: border box; fh: height it must have or -1; ch: height of the container or -1; ox, oy: its place among the floats
static void lay(struct wbox *b, float w, float fh, float ch, struct bfc *fc, float ox, float oy);
static float mg(struct mgn m) { return m.p + m.n; }

static void meet(struct mgn *a, float m) {
    if (m > a->p) a->p = m;
    if (m < a->n) a->n = m;
}

static void join(struct mgn *a, struct mgn b) {
    a->p = MAX(a->p, b.p);
    a->n = MIN(a->n, b.n);
}

static bool hollow(const struct wbox *b) {
    return b->k == K_BLOCK && !b->root && (!b->lines || b->base1 < 0) && b->h <= 0 && padh(b) == 0;
}

// its upper margin together with those of the first children
static struct mgn top_of(struct wbox *b, float cbw, int depth) {
    edges(b, cbw);
    struct mgn m = { 0 };
    meet(&m, b->m[0]);
    if (!b->ctop || depth > 60) return m;
    for (struct wbox *c = b->first; c; c = c->next) {
        if (!in_flow(c)) continue;
        if (!c->s->clr) join(&m, top_of(c, cbw, depth + 1));
        break;
    }
    return m;
}

static float width_in(struct wbox *c, float cw, float avail) {  // the width of a block in a container
    if (c->k == K_ATOM) {
        float w, h;
        atom_size(c, cw, -1, &w, &h);
        return w;
    }
    float w = css_w(c, cw);
    if (w >= 0 && c->k != K_TABLE) return w;
    if (c->k == K_TABLE) {
        measure(c);
        return w >= 0 ? MAX(w, c->mn) : clamp_w(c, MIN(c->mx, MAX(c->mn, avail)), cw);
    }
    if (c->n && c->k == K_BLOCK && (c->n->tag == T_button || c->n->tag == T_input))
        return clamp_w(c, fit(c, avail), cw);
    return clamp_w(c, avail, cw);
}

// x0, y0: the container among the floats
static void set_float(
    struct wbox *c, float cw, float ch, struct bfc *fc, float x0, float y0, float y, float *X, float *Y) {
    edges(c, cw);
    float w = c->k == K_ATOM ? width_in(c, cw, cw) : css_w(c, cw);
    if (w < 0 || c->k == K_TABLE) w = MAX(w, clamp_w(c, fit(c, cw - c->m[1] - c->m[3]), cw));
    lay(c, w, -1, ch, NULL, 0, 0);
    float ow = w + c->m[1] + c->m[3], oh = c->h + c->m[0] + c->m[2], fy = y0 + y;
    if (c->s->clr) fy = clear_y(fc, c->s->clr, fy);
    put_float(fc, MAX(ow, 0), oh, c->flt, fy, x0, x0 + cw, X, Y);
    *X
    += c->m[3] - x0;
    *Y += c->m[0] - y0;
}

// blocks below each other; cx, cy: the content among the floats
static float flow(struct wbox *b, float cw, float ch, struct bfc *fc, float cx, float cy) {
    float y = 0, x0 = b->b[3] + b->p[3], y0 = b->b[0] + b->p[0];
    struct mgn pend = { 0 };
    bool first = true;
    for (struct wbox *c = b->first; c; c = c->next) {
        if (c->abs) {
            c->x = x0;
            c->y = y0 + y + (first && b->ctop ? 0 : mg(pend));
            continue;
        }
        if (c->flt) {
            float X
            , Y;
            set_float(c, cw, ch, fc, cx, cy, y + (first && b->ctop ? 0 : mg(pend)), &X, &Y);
            c->x = x0 + X;
            c->y = y0 + Y;
            continue;
        }
        struct mgn t = top_of(c, cw, 0);
        float yy;
        if (first && b->ctop) yy = 0;
        else {
            join(&pend, t);
            yy = y + mg(pend);
        }
        if (c->s->clr) {
            float q = clear_y(fc, c->s->clr, -1e9f) - cy;
            if (q > yy) yy = q;
        }
        float avail = cw - c->m[1] - c->m[3], X
        = c->m[3], w = -1;
        bool al = c->s->m[3].k == L_AUTO, ar = c->s->m[1].k == L_AUTO;
        if (c->root && fc->n) {  // boxes that keep to themselves stand beside the floats
            for (int guard = 0; guard < 200; guard++) {
                float l, r;
                room(fc, cy + yy, 1, cx, cx + cw, &l, &r);
                float have = r - l;
                if (have >= cw - 0.01f) break;
                bool wide = css_w(c, cw) >= 0 || c->k == K_TABLE || c->k == K_ATOM;
                float need = wide ? width_in(c, cw, have - c->m[1] - c->m[3]) : (measure(c), MIN(c->mn, 200));
                if (need + c->m[1] + c->m[3] <= have + 0.01f) {
                    w = wide ? need : clamp_w(c, have - MAX(c->m[1], 0) - MAX(c->m[3], 0), cw);
                    X
                    = MAX(l - cx + (l > cx ? 0 : c->m[3]), c->m[3]);
                    break;
                }
                float n = below(fc, cy + yy);
                if (n > 1e17) break;
                yy = n - cy;
            }
        }
        bool own = w >= 0;
        if (w < 0) w = width_in(c, cw, avail);
        if (!own) {
            float left = avail - w;
            if (al && ar) X
            = MAX(left / 2, 0);
            else if (al) X = MAX(left, 0);
            else if (b->s->xcenter && left > 0 && (is_len(c->s->w) || c->k == K_TABLE || is_len(c->s->maxw))) X
            += left / 2;
        }
        c->x = x0 + X;
        c->y = y0 + yy;
        if (c->k == K_ATOM) {
            float aw, ah;
            atom_size(c, cw, ch, &aw, &ah);
            lay(c, aw, ah, ch, NULL, 0, 0);
        } else lay(c, w, -1, ch, c->root ? NULL : fc, cx + X, cy + yy);
        struct mgn bo = { 0 };
        meet(&bo, c->m[2]);
        if (c->cbot) join(&bo, c->bot);
        if (hollow(c)) {
            if (first && b->ctop) { continue; }
            join(&pend, bo);
            continue;
        }
        if (c->base1 >= 0) {
            if (b->base1 < 0) b->base1 = c->y + c->base1;
            b->base2 = c->y + c->base2;
        }
        y = yy + c->h;
        pend = bo;
        first = false;
    }
    if (b->cbot) {
        b->bot = pend;
        return y;
    }
    return y + (first && b->ctop ? 0 : MAX(mg(pend), 0));
}

// lines
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
struct buf {
    struct frag *v;
    int n, cap;
};

static struct frag *add_frag(struct buf *f) {
    if (f->n == f->cap) f->v = realloc(f->v, (f->cap = f->cap * 2 + 64) * sizeof(*f->v));
    struct frag *q = &f->v[f->n++];
    memset(q, 0, sizeof(*q));
    q->run = -1;
    return q;
}

// how far the baseline of an inline box is above that of the line
static float shift_of(const struct wbox *t, const struct wbox *block) {
    float s = 0;
    for (const struct wbox *p = t; p && p != block; p = p->parent) {
        if (p->k != K_INLINE) continue;
        float up = p->parent ? p->parent->s->fs : p->s->fs;
        switch (p->s->valign) {
        case VA_SUB: s -= up * 0.2f; break;
        case VA_SUPER: s += up * 0.36f; break;
        case VA_LEN: s += p->s->vlen; break;
        case VA_MIDDLE:
            s += (font_asc(box_font(p->parent->s), up) - line_h(box_font(p->parent->s), up) / 2) -
                (font_asc(box_font(p->s), p->s->fs) - line_h(box_font(p->s), p->s->fs) / 2);
            break;
        }
    }
    return s;
}

static bool shows(const struct style *s) {
    return s->bg >> 24 || s->bg_img || s->grad_kind || s->shadow || (s->bw[0] + s->bw[1] + s->bw[2] + s->bw[3]) > 0;
}

static float lines(struct wbox *b, float cw, float ch, struct bfc *fc, float cx, float cy) {
    items(b);
    struct item *v = b->items;
    int n = b->nitems, i = 0, skip = 0, count = 0;
    float y = 0, x0 = b->b[3] + b->p[3], y0 = b->b[0] + b->p[0];
    const struct style *s = b->s;
    struct buf fr = { 0 }, dec = { 0 };
    float gone = 0;
    struct wbox *open[64];
    float from[64];
    int nopen = 0, late[64], nlate = 0;
    bool first = true;
    u8 gap = 0;
    float strut = line_of(s), sa = font_asc(box_font(s), s->fs), sh = line_h(box_font(s), s->fs),
          sup = sa + (strut - sh) / 2, sdn = strut - sup;
    b->grown = false;
    bool cut_last = false;
    while (i < n || nlate) {
        for (int k = 0; k < nlate; k++) {
            struct wbox *c = v[late[k]].b;
            float X
            , Y;
            set_float(c, cw, ch, fc, cx, cy, y, &X, &Y);
            c->x = x0 + X;
            c->y = y0 + Y;
        }
        nlate = 0;
        if (!skip)
            while (i < n && v[i].k == IT_SPACE && v[i].b->s->ws != WS_PREWRAP) { i++; }
        if (i >= n) break;
        float l, r;
        room(fc, cy + y, strut, cx, cx + cw, &l, &r);
        float ind = first ? css_len(s->indent, cw) : 0, avail = r - l - ind, used = 0, end_used = 0;
        int j, end = -1, split = 0;
        bool forced = false, clr_retry = false;
        float tail = 0;
        for (j = i; j < n; j++) {
            struct item *t = &v[j];
            if (t->k == IT_ABS) continue;
            if (t->k == IT_BREAK) {
                end = j + 1;
                end_used = used - tail;
                forced = true;
                break;
            }
            if (t->k == IT_FLOAT) {
                struct wbox *c = t->b;
                if (c->serial == PG->serial && c->seen) continue;
                edges(c, cw);
                float w = c->k == K_ATOM ? width_in(c, cw, cw) : css_w(c, cw);
                if (w < 0) w = clamp_w(c, fit(c, cw - c->m[1] - c->m[3]), cw);
                if (used - tail + w + c->m[1] + c->m[3] <= avail + 0.01f || used == 0) {
                    float X
                    , Y;
                    set_float(c, cw, ch, fc, cx, cy, y, &X, &Y);
                    c->x = x0 + X;
                    c->y = y0 + Y;
                    c->seen = true;
                    room(fc, cy + y, strut, cx, cx + cw, &l, &r);
                    avail = r - l - ind;
                } else if (nlate < LEN(late)) {
                    late[nlate++] = j;
                    c->seen = true;
                }
                continue;
            }
            if (t->k == IT_SPACE) {
                used += t->w;
                tail += t->w;
                if (t->brk) {
                    end = j + 1;
                    end_used = used - tail;
                }
                continue;
            }
            if (t->k == IT_ATOM) {
                struct wbox *c = t->b;
                edges(c, cw);
                if (c->k == K_ATOM) {
                    float aw, ah;
                    atom_size(c, cw, ch, &aw, &ah);
                    lay(c, aw, ah, -1, NULL, 0, 0);
                } else {
                    float w = css_w(c, cw);
                    if (w < 0 || c->k == K_TABLE) w = MAX(w, clamp_w(c, fit(c, cw - c->m[1] - c->m[3]), cw));
                    lay(c, w, -1, ch, NULL, 0, 0);
                }
                t->w = c->w + c->m[1] + c->m[3];
            }
            float w = t->w;
            if (j == i && skip) {
                w = t->w - gone;
                if (w < avail * 2 + 100) w = box_text_w(t->b->s, t->s + skip, t->n - skip);
            }
            if (used + w > avail + 0.02f && w > 0) {
                if (end > i) break;
                if (fc->n && r - l < cw - 0.01f) {
                    float q = below(fc, cy + y);
                    if (q < 1e17) {
                        y = q - cy;
                        clr_retry = true;
                        break;
                    }
                }
                if (t->k == IT_WORD && t->b->s->brk && t->b->s->ws != WS_NOWRAP && t->b->s->ws != WS_PRE) {
                    int off = j == i ? skip : 0, m = 0;
                    float acc = 0;
                    while (off + m < t->n) {
                        u32 cp;
                        int q = utf8_get(t->s + off + m, &cp);
                        float a = box_text_w(t->b->s, t->s + off + m, q);
                        if (used + acc + a > avail && (m || used > 0)) break;
                        acc += a;
                        m += q;
                    }
                    if (m && off + m < t->n) {
                        gone = (off ? gone : 0) + acc;
                        split = off + m;
                        end = j;
                        end_used = used + acc;
                        break;
                    }
                    if (!m) {
                        end = j;
                        end_used = used;
                        if (j > i) break;
                    }
                }
            }
            used += w;
            if (w > 0 || t->k == IT_WORD) tail = 0;
            if (t->brk) {
                end = j + 1;
                end_used = used;
            }
        }
        if (clr_retry) {
            for (int k = 0; k < nlate; k++) v[late[k]].b->seen = false;
            nlate = 0;
            continue;
        }
        if (j >= n) {
            end = n;
            end_used = used - tail;
        }
        if (!split)
            while (end < n && v[end].k == IT_CLOSE) {
                end_used += v[end].w;
                end++;
            }
        bool last = forced || (end >= n && !split);
        // the line goes from item i (from byte `skip`) to item `end` (or to byte `split` of it)
        int stop = split ? end + 1 : end;
        float up = 0, dn = 0, extra = 0;
        bool text = false, real = false;
        for (int k = i; k < stop && !real; k++)
            real = v[k].k == IT_WORD || v[k].k == IT_ATOM || v[k].k == IT_BREAK ||
                (v[k].k == IT_SPACE && v[k].b->s->ws == WS_PREWRAP) ||
                ((v[k].k == IT_OPEN || v[k].k == IT_CLOSE) && v[k].w > 0);
        for (int k = i; k < stop; k++) {
            struct item *t = &v[k];
            if (t->k == IT_WORD) {
                text = true;
                const struct style *q = t->b->s;
                float lh = line_of(q), fa = font_asc(box_font(q), q->fs), fh = line_h(box_font(q), q->fs),
                      S = shift_of(t->b->parent, b), u = S + fa + (lh - fh) / 2;
                up = MAX(up, u);
                dn = MAX(dn, lh - u);
            } else if (t->k == IT_BREAK) text = true;
        }
        if (real && (text || !PG->quirks)) {
            up = MAX(up, sup);
            dn = MAX(dn, sdn);
        }
        float full = 0;
        for (int k = i; k < stop; k++)
            if (v[k].k == IT_ATOM) {
                struct wbox *c = v[k].b;
                float oh = c->h + c->m[0] + c->m[2], S = shift_of(c->parent, b), u;
                switch (c->s->valign) {
                case VA_TOP:
                case VA_BOTTOM: full = MAX(full, oh); continue;
                case VA_MIDDLE: u = oh / 2 + c->parent->s->fs * 0.26f; break;
                case VA_TTOP: u = sa; break;
                case VA_SUB: u = oh - s->fs * 0.2f; break;
                case VA_SUPER: u = oh + s->fs * 0.36f; break;
                default:
                    u = (c->k != K_ATOM && c->base2 >= 0 && !(c->s->clip_y && c->k == K_BLOCK) ? c->m[0] + c->base2
                                : c->k == K_ATOM && c->n->ctl && c->n->ctl->kind != CT_IMAGE &&
                                    c->n->ctl->kind != CT_AREA
                                ? c->m[0] + (c->h + font_asc(F_REG, c->s->fs) * 0.72f) / 2
                                : oh) +
                        (c->s->valign == VA_LEN ? c->s->vlen : 0);
                }
                u += S;
                up = MAX(up, u);
                dn = MAX(dn, oh - u);
            }
        float h = up + dn;
        if (full > h) {
            dn += full - h;
            h = full;
        }
        float free_ = avail - end_used, X
        = l - cx + ind;
        int spaces = 0;
        if (s->align == AL_CENTER) X
        += MAX(free_ / 2, 0);
        else if (s->align == AL_END) X += MAX(free_, 0);
        else if (s->align == AL_JUSTIFY && !last && free_ > 0) {
            int z = stop;
            while (z > i && (v[z - 1].k == IT_SPACE || v[z - 1].k == IT_CLOSE)) z--;
            for (int k = i; k < z; k++) spaces += v[k].k == IT_SPACE;
            if (spaces) extra = free_ / spaces;
        }
        float base = y + up;
        if (real) {
            if (b->base1 < 0) b->base1 = y0 + base;
            b->base2 = y0 + base;
        }
        dec.n = 0;
        int mark_ = fr.n;
        for (int k = 0; k < nopen; k++) from[k] = X;
        int lastk = stop;
        while (lastk > i &&
            (v[lastk - 1].k == IT_SPACE || v[lastk - 1].k == IT_CLOSE || v[lastk - 1].k == IT_BREAK ||
                v[lastk - 1].k == IT_ABS))
            lastk--;
        struct frag *cur = NULL;
        int cur_i = -1;
#define DECO(q, a_, z_)                                                                                  \
    do {                                                                                                 \
        struct wbox *w_ = (q);                                                                           \
        const struct style *t_ = w_->s;                                                                  \
        float fa_ = font_asc(box_font(t_), t_->fs), S_ = shift_of(w_, b),                                \
              top_ = base - S_ - fa_ - css_len(t_->p[0], cw) - t_->bw[0],                                \
              bot_ = base - S_ - fa_ + line_h(box_font(t_), t_->fs) + css_len(t_->p[2], cw) + t_->bw[2]; \
        if (!w_->wide) {                                                                                 \
            w_->x = x0 + (a_);                                                                           \
            w_->y = y0 + top_;                                                                           \
            w_->w = (z_) - (a_);                                                                         \
            w_->h = bot_ - top_;                                                                         \
            w_->wide = true;                                                                             \
        }                                                                                                \
        if (shows(t_)) {                                                                                 \
            struct frag *f_ = add_frag(&dec);                                                            \
            f_->k = FR_DECO;                                                                             \
            f_->b = w_;                                                                                  \
            f_->x = x0 + (a_);                                                                           \
            f_->y = y0 + top_;                                                                           \
            f_->w = (z_) - (a_);                                                                         \
            f_->h = bot_ - top_;                                                                         \
        }                                                                                                \
    } while (0)
        for (int k = i; k < stop; k++) {
            struct item *t = &v[k];
            switch (t->k) {
            case IT_OPEN:
                t->b->wide = false;
                t->b->x = x0 + X;
                t->b->y = y0 + base - font_asc(box_font(t->b->s), t->b->s->fs);
                if (nopen < LEN(open)) {
                    open[nopen] = t->b;
                    from[nopen++] = X
                    +css_len(t->b->s->m[3], 0);
                }
                X
                += t->w;
                cur = NULL;
                break;
            case IT_CLOSE:
                X
                += t->w;
                if (nopen && open[nopen - 1] == t->b) {
                    nopen--;
                    float z = X
                    -css_len(t->b->s->m[1], 0);
                    DECO(t->b, from[nopen], z);
                }
                cur = NULL;
                break;
            case IT_ABS:
                t->b->x = x0 + X;
                t->b->y = y0 + y;
                break;
            case IT_FLOAT: break;
            case IT_BREAK: gap = 2; break;
            case IT_SPACE:
                if (k >= lastk) {
                    if (t->b->s->ws != WS_PREWRAP) {
                        gap = MAX(gap, 1);
                        break;
                    }
                }
                if (cur && cur->b == t->b && cur_i == k - 1 && !extra && cur->s + cur->n == t->s) {
                    cur->n += t->n;
                    cur->w += t->w;
                    cur_i = k;
                } else {
                    cur = add_frag(&fr);
                    cur->k = FR_TEXT;
                    cur->b = t->b;
                    cur->s = t->s;
                    cur->n = t->n;
                    cur->x = x0 + X;
                    cur->w = t->w + extra;
                    cur->gap = gap;
                    gap = 0;
                    cur_i = extra ? -9 : k;
                    const struct style *q = t->b->s;
                    cur->h = line_h(box_font(q), q->fs);
                    cur->y = y0 + base - shift_of(t->b->parent, b) - font_asc(box_font(q), q->fs);
                }
                X
                += t->w + extra;
                break;
            case IT_WORD: {
                const char *ws = t->s;
                int wn = t->n;
                float w = t->w;
                int a = k == i ? skip : 0;
                if (split && k == end) wn = split;
                if (a || wn != t->n) {
                    ws += a;
                    wn -= a;
                    w = box_text_w(t->b->s, ws, wn);
                }
                if (cur && cur->b == t->b && cur_i == k - 1 && cur->s + cur->n == ws) {
                    cur->n += wn;
                    cur->w += w;
                    cur_i = k;
                } else {
                    cur = add_frag(&fr);
                    cur->k = FR_TEXT;
                    cur->b = t->b;
                    cur->s = ws;
                    cur->n = wn;
                    cur->x = x0 + X;
                    cur->w = w;
                    cur->gap = gap;
                    gap = 0;
                    cur_i = k;
                    const struct style *q = t->b->s;
                    cur->h = line_h(box_font(q), q->fs);
                    cur->y = y0 + base - shift_of(t->b->parent, b) - font_asc(box_font(q), q->fs);
                }
                X
                += w;
                break;
            }
            case IT_ATOM: {
                struct wbox *c = t->b;
                float oh = c->h + c->m[0] + c->m[2], S = shift_of(c->parent, b), top;
                switch (c->s->valign) {
                case VA_TOP: top = y; break;
                case VA_BOTTOM: top = y + h - oh; break;
                case VA_MIDDLE: top = base - S - oh / 2 - c->parent->s->fs * 0.26f; break;
                case VA_TTOP: top = base - sa; break;
                case VA_SUB: top = base - oh + s->fs * 0.2f; break;
                case VA_SUPER: top = base - oh - s->fs * 0.36f; break;
                default:
                    top = base - S -
                        (c->k != K_ATOM && c->base2 >= 0 && !(c->s->clip_y && c->k == K_BLOCK) ? c->m[0] + c->base2
                                : c->k == K_ATOM && c->n->ctl && c->n->ctl->kind != CT_IMAGE &&
                                    c->n->ctl->kind != CT_AREA
                                ? c->m[0] + (c->h + font_asc(F_REG, c->s->fs) * 0.72f) / 2
                                : oh) -
                        (c->s->valign == VA_LEN ? c->s->vlen : 0);
                }
                struct frag *q = add_frag(&fr);
                q->k = FR_ATOM;
                q->b = c;
                q->gap = gap;
                gap = 0;
                q->x = x0 + X;
                q->y = y0 + top;
                q->w = t->w;
                q->h = oh;
                c->x = x0 + X
                +c->m[3];
                c->y = y0 + top + c->m[0];
                X
                += t->w;
                cur = NULL;
                break;
            }
            }
        }
        for (int k = nopen - 1; k >= 0; k--) DECO(open[k], from[k], X);
        count += real;
        bool clamped = s->clamp && count >= s->clamp && end < n;
        if ((s->ellipsis && s->clip_x && end_used > avail + 1) || clamped) {  // "…" where the text is cut off
            float lim = x0 + l - cx + ind + avail;
            struct frag *q = NULL;
            int z = fr.n;
            for (int k = mark_; k < fr.n; k++)
                if (fr.v[k].k == FR_TEXT) {
                    struct frag *f = &fr.v[k];
                    const struct style *t = f->b->s;
                    float e = box_text_w(t, "…", 3);
                    if (f->x + f->w <= lim - (clamped ? e : 0) + 0.5f && !(clamped && k == fr.n - 1)) {
                        q = f;
                        continue;
                    }
                    int m = text_fit(box_font(t), t->fs, f->s, f->n, MAX(lim - e - f->x, 0));
                    char *o = get(&PG->la, m + 4);
                    memcpy(o, f->s, m);
                    memcpy(o + m, "…", 3);
                    f->s = o;
                    f->n = m + 3;
                    f->w = box_text_w(t, o, m + 3);
                    z = k + 1;
                    q = f;
                    break;
                }
            (void)q;
            if (!clamped) fr.n = z;
            cut_last = clamped;
        }
        // inner boxes were closed first and belong on top
        if (dec.n) {
            for (int k = 0; k < dec.n; k++) add_frag(&fr);
            memmove(fr.v + mark_ + dec.n, fr.v + mark_, (fr.n - dec.n - mark_) * sizeof(*fr.v));
            for (int k = 0; k < dec.n; k++) fr.v[mark_ + k] = dec.v[dec.n - 1 - k];
        }
        bool brk = end > i && v[end - 1].k == IT_BREAK;
        y += h;
        if (brk && v[end - 1].b->k == K_BR && v[end - 1].b->s->clr)
            y = MAX(y, clear_y(fc, v[end - 1].b->s->clr, cy + y) - cy);
        if (split) {
            i = end;
            skip = split;
            gap = 0;
        } else {
            i = end;
            skip = 0;
        }
        first = false;
        if (cut_last) break;
    }
    for (int k = 0; k < n; k++)
        if (v[k].k == IT_FLOAT) v[k].b->seen = false;
    b->nfrags = fr.n;
    b->frags = get(&PG->la, (fr.n + 1) * sizeof(*fr.v));
    if (fr.n) memcpy(b->frags, fr.v, fr.n * sizeof(*fr.v));
    free(fr.v);
    free(dec.v);
    return y;
}

// tables
// ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
static void col_widths(struct wbox *b, float *mn, float *mx, float *pc) {
    struct cells *g = b->cells;
    int n = g->nc;
    float sp = b->s->collapse ? 0 : b->s->bspace[0];
    for (int i = 0; i < n; i++)
        if (g->col[i].k == L_LEN) {
            if (g->col[i].pc) pc[i] = g->col[i].pc;
            else mx[i] = mn[i] = 0;
        }
    for (int pass = 1, more = 1; more; pass++) {
        more = 0;
        for (int i = 0; i < g->n; i++) {
            struct tcell *t = &g->v[i];
            if (t->cs < pass) continue;
            if (t->cs > pass) {
                more = 1;
                continue;
            }
            measure(t->b);
            const struct length w = t->b->s->w;
            if (w.k == L_LEN && w.pc && pass == 1) pc[t->c] = MAX(pc[t->c], w.pc);
            if (pass == 1) {
                mn[t->c] = MAX(mn[t->c], t->b->mn);
                mx[t->c] = MAX(mx[t->c], t->b->mx);
                continue;
            }
            float a = sp * (pass - 1), c = a, wt = 0;
            for (int k = 0; k < pass; k++) {
                a += mn[t->c + k];
                c += mx[t->c + k];
                wt += mx[t->c + k];
            }
            if (t->b->mn > a) {
                float d = t->b->mn - a;
                for (int k = 0; k < pass; k++) mn[t->c + k] += wt > 0 ? d * mx[t->c + k] / wt : d / pass;
            }
            if (t->b->mx > c) {
                float d = t->b->mx - c;
                for (int k = 0; k < pass; k++) mx[t->c + k] += wt > 0 ? d * mx[t->c + k] / wt : d / pass;
            }
        }
        if (pass > 1000) break;
    }
    for (int i = 0; i < n; i++) {
        if (g->col[i].k == L_LEN && !g->col[i].pc) mx[i] = MAX(mn[i], g->col[i].px);
        mx[i] = MAX(mx[i], mn[i]);
    }
}

static void nudge(struct wbox *b, float d) {
    for (int i = 0; i < b->nfrags; i++) b->frags[i].y += d;
    if (b->lines) {
        for (int i = 0; i < b->nitems; i++) {
            struct item *t = &b->items[i];
            if (t->k == IT_ATOM || t->k == IT_FLOAT || t->k == IT_ABS || t->k == IT_OPEN) t->b->y += d;
        }
    } else
        for (struct wbox *c = b->first; c; c = c->next) c->y += d;
    if (b->base1 >= 0) {
        b->base1 += d;
        b->base2 += d;
    }
}

static float table(struct wbox *b, float cw, float ch) {
    struct cells *g = b->cells;
    int n = g->nc, nr = g->nr;
    const struct style *s = b->s;
    float sx = s->collapse ? 0 : s->bspace[0], sy = s->collapse ? 0 : s->bspace[1], x0 = b->b[3] + b->p[3],
          y0 = b->b[0] + b->p[0], y = 0;
    float *m = get(&PG->la, (n + 1) * 5 * sizeof(float)), *mn = m, *mx = m + n, *pc = m + 2 * n, *w = m + 3 * n, *X
    = m + 4 * n;
    for (struct wbox *c = b->first; c; c = c->next)
        if (c->k == K_BLOCK && !c->s->caption_low) {
            edges(c, cw);
            float cwid = css_w(c, cw);
            if (cwid < 0) cwid = cw + padw(b) - c->m[1] - c->m[3];
            lay(c, cwid, -1, -1, NULL, 0, 0);
            c->x = c->m[3];
            c->y = y + c->m[0];
            y += c->h + c->m[0] + c->m[2];
        }
    b->base1 = -1;
    float cap = y;
    if (n) {
        float have = MAX(cw - sx * (n + 1), 0);
        if (s->table_fixed && is_len(s->w)) {
            float left = have;
            int autos = 0;
            for (int i = 0; i < n; i++) w[i] = -1;
            for (int i = 0; i < n; i++)
                if (is_len(g->col[i])) w[i] = css_len(g->col[i], have);
            for (int i = 0; i < g->n; i++)
                if (!g->v[i].r) {
                    struct wbox *c = g->v[i].b;
                    edges(c, cw);
                    if (is_len(c->s->w))
                        for (int k = 0; k < g->v[i].cs; k++)
                            if (w[g->v[i].c + k] < 0)
                                w[g->v[i].c + k] =
                                    (css_len(c->s->w, have) + (c->s->border_box || has_pc(c->s->w) ? 0 : padw(c))) /
                                    g->v[i].cs;
                }
            for (int i = 0; i < n; i++) {
                if (w[i] < 0) autos++;
                else left -= w[i];
            }
            for (int i = 0; i < n; i++)
                if (w[i] < 0) w[i] = MAX(left, 0) / autos;
            if (!autos && left > 0.5f)
                for (int i = 0; i < n; i++) w[i] += left / n;
        } else {
            col_widths(b, mn, mx, pc);
            float sum = 0, tot = 0;
            for (int i = 0; i < n; i++) {
                w[i] = mn[i];
                if (pc[i]) w[i] = MAX(mn[i], pc[i] * have / 100);
                sum += w[i];
            }
            if (sum > have) {
                float over_ = sum - have, slack = 0;
                for (int i = 0; i < n; i++) slack += w[i] - mn[i];
                if (slack > 0)
                    for (int i = 0; i < n; i++) w[i] -= (w[i] - mn[i]) * MIN(over_ / slack, 1);
            }
            sum = 0;
            for (int i = 0; i < n; i++) sum += w[i];
            float left = have - sum;
            if (left > 0) {
                float want = 0;
                for (int i = 0; i < n; i++)
                    if (!pc[i]) want += mx[i] - w[i];
                if (want > 0) {
                    float k = MIN(left / want, 1);
                    for (int i = 0; i < n; i++)
                        if (!pc[i]) w[i] += (mx[i] - w[i]) * k;
                    left -= want * k;
                }
            }
            if (left > 0.01f) {
                int fixed = 0;
                for (int i = 0; i < n; i++) {
                    bool fx = g->col[i].k == L_LEN && !g->col[i].pc;
                    for (int k = 0; k < g->n && !fx; k++)
                        if (g->v[k].c == i && g->v[k].cs == 1) {
                            fx = g->v[k].b->s->w.k == L_LEN && !g->v[k].b->s->w.pc;
                        }
                    if (fx || pc[i]) {
                        fixed++;
                        continue;
                    }
                    tot += MAX(mx[i], 1);
                }
                if (tot > 0 && fixed < n) {
                    for (int i = 0; i < n; i++) {
                        bool fx = g->col[i].k == L_LEN && !g->col[i].pc;
                        for (int k = 0; k < g->n && !fx; k++)
                            if (g->v[k].c == i && g->v[k].cs == 1)
                                fx = g->v[k].b->s->w.k == L_LEN && !g->v[k].b->s->w.pc;
                        if (!fx && !pc[i]) w[i] += left * MAX(mx[i], 1) / tot;
                    }
                } else {
                    float t = 0;
                    for (int i = 0; i < n; i++) t += w[i];
                    for (int i = 0; i < n; i++) w[i] += t > 0 ? left * w[i] / t : left / n;
                }
            }
        }
    }
    float x = sx;
    for (int i = 0; i < n; i++) {
        X
        [i] = x;
        x += w[i] + sx;
    }
    float *rh = get(&PG->la, (nr + 1) * 3 * sizeof(float)), *rb = rh + nr + 1;
    for (int i = 0; i < nr; i++) {
        struct wbox *r = g->row[i];
        edges(r, cw);
        if (is_len(r->s->h) && !has_pc(r->s->h)) rh[i] = r->s->h.px;
    }
    for (int i = 0; i < g->n; i++) {
        struct tcell *t = &g->v[i];
        struct wbox *c = t->b;
        edges(c, cw);
        float tw = sx * (t->cs - 1);
        for (int k = 0; k < t->cs; k++) tw += w[t->c + k];
        lay(c, tw, -1, -1, NULL, 0, 0);
        if (c->s->valign == VA_BASE && c->base1 >= 0 && t->rs == 1) rb[t->r] = MAX(rb[t->r], c->base1);
    }
    for (int i = 0; i < g->n; i++) {
        struct tcell *t = &g->v[i];
        struct wbox *c = t->b;
        float h = c->h;
        if (c->s->valign == VA_BASE && c->base1 >= 0 && t->rs == 1) h += rb[t->r] - c->base1;
        if (t->rs == 1) rh[t->r] = MAX(rh[t->r], h);
    }
    for (int i = 0; i < g->n; i++) {
        struct tcell *t = &g->v[i];
        if (t->rs < 2) continue;
        float h = sy * (t->rs - 1);
        for (int k = 0; k < t->rs; k++) h += rh[t->r + k];
        if (t->b->h > h) rh[t->r + t->rs - 1] += t->b->h - h;
    }
    float all = cap + sy;
    for (int i = 0; i < nr; i++) all += rh[i] + sy;
    if (ch > all && nr) {
        float sum = 0;
        for (int i = 0; i < nr; i++) sum += rh[i];
        for (int i = 0; i < nr; i++) rh[i] += sum > 0 ? (ch - all) * rh[i] / sum : (ch - all) / nr;
    }
    y += sy;
    float *ry = get(&PG->la, (nr + 1) * sizeof(float));
    for (int i = 0; i < nr; i++) {
        ry[i] = y;
        struct wbox *r = g->row[i];
        r->x = x0 + sx;
        r->y = y0 + y;
        r->w = MAX(x - 2 * sx, 0);
        r->h = rh[i];
        y += rh[i] + sy;
    }
    for (int i = 0; i < g->n; i++) {
        struct tcell *t = &g->v[i];
        struct wbox *c = t->b;
        float h = sy * (t->rs - 1);
        for (int k = 0; k < t->rs; k++) h += rh[t->r + k];
        c->x = X
        [t->c] - sx;
        c->y = 0;
        float d = h - c->h;
        if (c->s->valign == VA_MIDDLE) d /= 2;
        else if (c->s->valign == VA_BASE) d = c->base1 >= 0 && t->rs == 1 ? rb[t->r] - c->base1 : 0;
        else if (c->s->valign != VA_BOTTOM) d = 0;
        if (d > 0.01f) nudge(c, d);
        c->h = h;
        c->serial = 0;
        if (b->base1 < 0 && c->base1 >= 0) b->base1 = b->base2 = y0 + ry[t->r] + c->base1;
    }
    for (struct wbox *c = b->first; c; c = c->next)
        if (c->k == K_BLOCK && c->s->caption_low) {
            edges(c, cw);
            lay(c, cw + padw(b) - c->m[1] - c->m[3], -1, -1, NULL, 0, 0);
            c->x = c->m[3];
            c->y = y0 + y + b->p[2] + b->b[2] + c->m[0];
            y += c->h + c->m[0] + c->m[2];
        }
    b->sh = cap;
    return y;
}

// flexible boxes
// ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
struct fi {
    struct wbox *b;
    float base, main, cross, mn, mx, mm, cm;
    bool frozen;
    int line;
};

static void spread(int how, float free_, int n, float *at, float *gap) {
    *at = 0;
    *gap = 0;
    switch (how) {
    case AL_END: *at = free_; break;
    case AL_CENTER: *at = free_ / 2; break;
    case AL_BETWEEN:
        if (n > 1 && free_ > 0) *gap = free_ / (n - 1);
        break;
    case AL_AROUND:
        if (free_ > 0) {
            *gap = free_ / n;
            *at = *gap / 2;
        } else *at = free_ / 2;
        break;
    case AL_EVENLY:
        if (free_ > 0) *at = *gap = free_ / (n + 1);
        else *at = free_ / 2;
        break;
    }
}

static float flex(struct wbox *b, float cw, float ch) {
    const struct style *s = b->s;
    bool row = s->fdir < 2, rev = s->fdir & 1;
    float x0 = b->b[3] + b->p[3], y0 = b->b[0] + b->p[0], gm = css_len(s->gap[row ? 1 : 0], row ? cw : MAX(ch, 0)),
          gc = css_len(s->gap[row ? 0 : 1], row ? MAX(ch, 0) : cw), avail = row ? cw : ch;
    int n = 0;
    for (struct wbox *c = b->first; c; c = c->next)
        if (!c->abs) n++;
    struct fi *f = get(&PG->la, (n + 1) * sizeof(*f));
    n = 0;
    for (struct wbox *c = b->first; c; c = c->next) {
        if (c->abs) {
            c->x = x0;
            c->y = y0;
            continue;
        }
        int k = n++;
        while (k && f[k - 1].b->s->order > c->s->order) {
            f[k] = f[k - 1];
            k--;
        }
        f[k] = (struct fi){ .b = c };
    }
    b->base1 = b->base2 = -1;
    if (!n) return 0;
    for (int i = 0; i < n; i++) {
        struct fi *t = &f[i];
        struct wbox *c = t->b;
        const struct style *q = c->s;
        edges(c, cw);
        t->mm = row ? c->m[1] + c->m[3] : c->m[0] + c->m[2];
        t->cm = row ? c->m[0] + c->m[2] : c->m[1] + c->m[3];
        float pad = row ? padw(c) : padh(c);
        struct length bs = q->basis;
        bool set = is_len(bs) && !(has_pc(bs) && avail < 0);
        t->mx = 1e9f;
        if (row) {
            float m = one_w(c, q->maxw, cw);
            if (m >= 0) t->mx = m;
            m = one_w(c, q->minw, cw);
            if (m >= 0) t->mn = m;
            else if (q->clip_x || q->minw.k == L_LEN) t->mn = pad;
            else {
                measure(c);
                t->mn = c->mn;
                float w = css_w(c, cw);
                if (w >= 0) t->mn = MIN(t->mn, w);
                t->mn = MIN(t->mn, t->mx);
                if (c->k == K_ATOM && has_pc(q->maxw)) t->mn = 0;
            }
            if (set) t->base = css_len(bs, cw) + (q->border_box ? 0 : pad);
            else {
                float w = bs.k == L_AUTO ? css_w(c, cw) : -1;
                if (w < 0) {
                    if (c->k == K_ATOM) {
                        float h;
                        atom_size(c, cw, ch, &w, &h);
                    } else {
                        measure(c);
                        w = c->mx;
                    }
                }
                t->base = w;
            }
        } else {
            float w = c->k == K_ATOM ? width_in(c, cw, cw) : css_w(c, cw);
            int al = q->self ? q->self : s->items;
            if (w < 0)
                w = (al == AL_AUTO || al == AL_STRETCH) && q->m[1].k != L_AUTO && q->m[3].k != L_AUTO && !s->fwrap
                    ? clamp_w(c, cw - t->cm, cw)
                    : clamp_w(c, fit(c, cw - t->cm), cw);
            t->cross = w;
            float m = one_h(c, q->maxh, ch);
            if (m >= 0) t->mx = m;
            if (set) t->base = css_len(bs, MAX(ch, 0)) + (q->border_box ? 0 : pad);
            float h = css_h(c, ch), need = -1;
            if (c->k == K_ATOM) {
                float aw;
                atom_size(c, cw, ch, &aw, &need);
            } else if (!set || !q->clip_y) {
                lay(c, w, -1, ch, NULL, 0, 0);
                need = c->h;
            }
            if (!set) t->base = h >= 0 ? h : need;
            m = one_h(c, q->minh, ch);
            t->mn = m >= 0 ? m : q->clip_y ? pad : MIN(h >= 0 ? MIN(h, need) : need, t->mx);
            if (t->mn < 0) t->mn = pad;
        }
        t->base = MAX(t->base, pad);
    }
    int nl = 0;
    float used = 0;
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        float w = clampf(f[i].base, f[i].mn, MAX(f[i].mx, f[i].mn)) + f[i].mm;
        if (cnt && s->fwrap && avail >= 0 && used + gm + w > avail + 0.05f) {
            nl++;
            used = 0;
            cnt = 0;
        }
        f[i].line = nl;
        used += w + (cnt ? gm : 0);
        cnt++;
    }
    nl++;
    float *lc = get(&PG->la, nl * 4 * sizeof(float)), *lb = lc + nl, *lu = lb + nl;
    for (int l = 0; l < nl; l++) {
        int a = 0;
        while (f[a].line != l) a++;
        int z = a;
        while (z < n && f[z].line == l) z++;
        float gaps = gm * (z - a - 1), sum = gaps;
        for (int i = a; i < z; i++) {
            f[i].main = clampf(f[i].base, f[i].mn, MAX(f[i].mx, f[i].mn));
            sum += f[i].main + f[i].mm;
        }
        if (avail >= 0) {
            bool grow = sum < avail;
            for (int i = a; i < z; i++)
                f[i].frozen = grow ? f[i].b->s->grow <= 0 || f[i].base > f[i].main
                                   : f[i].b->s->shrink <= 0 || f[i].base < f[i].main;
            for (int guard = 0; guard <= z - a; guard++) {
                float free_ = avail - gaps, wt = 0;
                int open = 0;
                for (int i = a; i < z; i++) {
                    free_ -= f[i].mm + (f[i].frozen ? f[i].main : f[i].base);
                    if (!f[i].frozen) {
                        wt += grow ? f[i].b->s->grow : f[i].b->s->shrink * f[i].base;
                        open++;
                    }
                }
                if (!open || wt <= 0) break;
                if (grow && wt < 1) free_ *= wt;
                float viol = 0;
                for (int i = a; i < z; i++)
                    if (!f[i].frozen) {
                        float v = f[i].base + free_ * (grow ? f[i].b->s->grow : f[i].b->s->shrink * f[i].base) / wt,
                              q = clampf(v, f[i].mn, MAX(f[i].mx, f[i].mn));
                        viol += q - v;
                        f[i].main = q;
                        f[i].cross = row ? 0 : f[i].cross;
                    }
                bool any = false;
                for (int i = a; i < z; i++)
                    if (!f[i].frozen) {
                        float v = f[i].base + free_ * (grow ? f[i].b->s->grow : f[i].b->s->shrink * f[i].base) / wt;
                        if (fabsf(viol) < 0.01f || (viol > 0 ? f[i].main > v + 0.001f : f[i].main < v - 0.001f)) {
                            f[i].frozen = true;
                            any = true;
                        }
                    }
                if (!any || fabsf(viol) < 0.01f) break;
            }
        }
        for (int i = a; i < z; i++) {
            struct wbox *c = f[i].b;
            int al = c->s->self ? c->s->self : s->items;
            if (row) {
                float h = -1;
                if (c->k == K_ATOM) {
                    float aw, ah;
                    atom_size(c, cw, ch, &aw, &ah);
                    h = css_h(c, ch) < 0 && c->n->tag == T_img && ah > 0 && aw > 0 && fabsf(aw - f[i].main) > 0.5f
                        ? ah * f[i].main / aw
                        : ah;
                }
                lay(c, f[i].main, h, ch, NULL, 0, 0);
                f[i].cross = c->h;
                if (al == AL_BASE && c->base1 >= 0) lb[l] = MAX(lb[l], c->base1 + c->m[0]);
            } else lay(c, f[i].cross, f[i].main, ch, NULL, 0, 0);
            lc[l] = MAX(lc[l], f[i].cross + f[i].cm);
        }
        if (row)
            for (int i = a; i < z; i++) {
                struct wbox *c = f[i].b;
                int al = c->s->self ? c->s->self : s->items;
                if (al == AL_BASE && c->base1 >= 0) lc[l] = MAX(lc[l], lb[l] - c->base1 + c->h + c->m[2]);
            }
    }
    float cavail = row ? ch : cw, sum = gc * (nl - 1), at = 0, more = 0;
    for (int l = 0; l < nl; l++) sum += lc[l];
    if (cavail >= 0) {
        float free_ = cavail - sum;
        if (nl == 1 && (!s->fwrap || s->content_al == AL_AUTO || s->content_al == AL_STRETCH)) {
            if (free_ > 0 || !s->fwrap) lc[0] = MAX(lc[0] + free_, s->fwrap ? lc[0] : 0);
        } else if ((s->content_al == AL_AUTO || s->content_al == AL_STRETCH) && free_ > 0)
            for (int l = 0; l < nl; l++) lc[l] += free_ / nl;
        else spread(s->content_al, free_, nl, &at, &more);
    }
    float yy = at, big = 0, far = 0;
    for (int q = 0; q < nl; q++) {
        int l = s->fwrap == 2 ? nl - 1 - q : q, a = 0;
        while (f[a].line != l) a++;
        int z = a;
        while (z < n && f[z].line == l) z++;
        float tot = gm * (z - a - 1);
        int autos = 0;
        for (int i = a; i < z; i++) {  // stretch, and boxes that grew because they would have scrolled
            struct wbox *c = f[i].b;
            const struct style *t = c->s;
            int al = t->self ? t->self : s->items;
            bool st = al == AL_AUTO || al == AL_STRETCH;
            if (row && st && css_h(c, ch) < 0 && t->m[0].k != L_AUTO && t->m[2].k != L_AUTO &&
                !(c->k == K_ATOM && c->n->tag == T_img && t->ratio)) {
                float h = clamp_h(c, lc[l] - f[i].cm, ch);
                if (fabsf(h - c->h) > 0.05f) {
                    lay(c, f[i].main, h, ch, NULL, 0, 0);
                    if (c->h > h + 0.5f) lc[l] = MAX(lc[l], c->h + f[i].cm);
                }
            }
            if (!row && c->h > f[i].main + 0.5f) f[i].main = c->h;
            tot += f[i].main + f[i].mm;
            if (row) autos += (t->m[1].k == L_AUTO) + (t->m[3].k == L_AUTO);
            else autos += (t->m[0].k == L_AUTO) + (t->m[2].k == L_AUTO);
        }
        float free_ = avail >= 0 ? avail - tot : 0, x = 0, g = 0, share = 0;
        if (autos && free_ > 0) share = free_ / autos;
        else {
            int j = s->justify;
            if (rev && (j == AL_AUTO || j == AL_START)) j = AL_END;
            else if (rev && j == AL_END) j = AL_START;
            if (free_ < 0 && j != AL_CENTER && j != AL_END) j = AL_START;
            spread(j, free_, z - a, &x, &g);
        }
        lu[l] = tot;
        for (int k = 0; k < z - a; k++) {
            int i = rev ? z - 1 - k : a + k;
            struct wbox *c = f[i].b;
            const struct style *t = c->s;
            float ms = row ? c->m[3] : c->m[0], me = row ? c->m[1] : c->m[2];
            if ((row ? t->m[3] : t->m[0]).k == L_AUTO) ms = share;
            if ((row ? t->m[1] : t->m[2]).k == L_AUTO) me = share;
            x += ms;
            int al = t->self ? t->self : s->items;
            float cs = row ? c->m[0] : c->m[3], ce = row ? c->m[2] : c->m[1], cr = row ? c->h : c->w,
                  fr = lc[l] - cr - cs - ce, o;
            bool as = (row ? t->m[0] : t->m[3]).k == L_AUTO, ae = (row ? t->m[2] : t->m[1]).k == L_AUTO;
            if (as && ae) o = MAX(fr, 0) / 2;
            else if (as) o = MAX(fr, 0);
            else if (ae) o = 0;
            else
                o = al == AL_CENTER                         ? fr / 2
                    : al == AL_END                          ? fr
                    : al == AL_BASE && row && c->base1 >= 0 ? lb[l] - c->base1 - cs
                                                            : 0;
            o += cs;
            if (row) {
                c->x = x0 + x;
                c->y = y0 + yy + o;
            } else {
                c->x = x0 + yy + o;
                c->y = y0 + x;
            }
            if (c->base1 >= 0) {
                if (b->base1 < 0) b->base1 = c->y + c->base1;
                b->base2 = c->y + c->base2;
            }
            x += (row ? c->w : c->h) + me + gm + g;
            far = MAX(far, x - gm - g);
        }
        yy += lc[l] + gc + more;
        big = MAX(big, tot);
    }
    if (row) {
        float h = 0;
        for (int l = 0; l < nl; l++) h += lc[l];
        return h + gc * (nl - 1);
    }
    return MAX(big, far);
}

// grids
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// the columns, with "as many as fit" filled in
static bool any_tracks(struct wbox *b, float cw, int *n, struct track **t, float gap) {
    const struct grid *g = b->s->cols;
    *t = NULL;
    *n = 0;
    if (!g) return false;
    if (g->fill < 0 || cw <= 0) {
        *n = g->n;
        *t = g->t;
        return true;
    }
    float fixed = 0, m = 0;
    for (int i = 0; i < g->n; i++) {
        float v = MAX(
            css_len(g->t[i].min, cw), g->t[i].min.k == L_LEN && g->t[i].max.k == L_LEN ? css_len(g->t[i].max, cw) : 0);
        if (i == g->fill) m = MAX(v, 1);
        else fixed += v + gap;
    }
    int k = clampf(floorf((cw - fixed + gap + 0.01f) / (m + gap)), 1, 200);
    if (g->fit) {
        int c = 0;
        for (struct wbox *q = b->first; q; q = q->next) c += !q->abs;
        k = MIN(k, MAX(c - g->n + 1, 1));
    }
    *n = g->n - 1 + k;
    struct track *o = get(&PG->la, *n * sizeof(*o));
    for (int i = 0, j = 0; i < g->n; i++)
        for (int q = 0; q < (i == g->fill ? k : 1); q++) o[j++] = g->t[i];
    *t = o;
    return true;
}

struct gi {
    struct wbox *b;
    int c, r, cs, rs;
};

// where the nth line called so is (-1 the last one); tail: "-start" or "-end" behind the name
static int named(const struct grid *g, const char *name, const char *tail, int nth, int n) {
    int l = strlen(name), k = 0, all = 0;
    if (!g || !nth) return -1;
    for (int i = 0; i < g->nnames; i++)
        all += !strncmp(g->names[i].name, name, l) && !strcmp(g->names[i].name + l, tail);
    if (nth < 0) nth = all + 1 + nth;
    for (int i = 0; i < g->nnames; i++)
        if (!strncmp(g->names[i].name, name, l) && !strcmp(g->names[i].name + l, tail) && ++k == nth)
            return g->names[i].at > g->fill && g->fill >= 0 ? g->names[i].at + n - g->n : g->names[i].at;
    return all && nth > all ? n + nth - all : -1;
}

// a line of the grid s from 0; -1: not said
static int grid_at(const struct style *s, const struct gline *l, int axis, bool end, int n) {
    if (l->span) return -1;
    if (!l->name) return !l->n ? -1 : l->n > 0 ? l->n - 1 : MAX(n + 1 + l->n, 0);
    const struct grid *g = axis ? s->cols : s->rows, *a = s->areas;
    if (!l->n) {
        int lo = 9999, hi = -1;
        if (a)
            for (int i = 0; i < a->rows * a->cols; i++)
                if (!strcmp(a->area[i], l->name)) {
                    int k = axis ? i % a->cols : i / a->cols;
                    lo = MIN(lo, k);
                    hi = MAX(hi, k);
                }
        if (hi >= 0) return end ? hi + 1 : lo;
        int k = named(g, l->name, end ? "-end" : "-start", 1, n);
        if (k >= 0) return k;
    }
    // the areas give their edges names, too
    int k = named(g, l->name, "", l->n ? l->n : 1, n);
    if (k >= 0 || !a) return k;
    int m = strlen(l->name);
    bool z = m > 4 && !strcmp(l->name + m - 4, "-end");
    if (!z && !(m > 6 && !strcmp(l->name + m - 6, "-start"))) return -1;
    m -= z ? 4 : 6;
    int lo = 9999, hi = -1;
    for (int i = 0; i < a->rows * a->cols; i++)
        if (!strncmp(a->area[i], l->name, m) && !a->area[i][m]) {
            int q = axis ? i % a->cols : i / a->cols;
            lo = MIN(lo, q);
            hi = MAX(hi, q);
        }
    return hi < 0 ? -1 : z ? hi + 1 : lo;
}

// axis: 0 rows, 1 columns; n: tracks of the grid s; at: -1 = wherever there is room
static void settle(const struct style *s, const struct style *q, int axis, int n, int *at, int *sp) {
    const struct gline *a = &q->gl[axis], *z = &q->gl[axis + 2];
    int x = grid_at(s, a, axis, false, n), y = grid_at(s, z, axis, true, n);
    *at = -1;
    *sp = 1;
    if (x >= 0 && y >= 0) {
        *at = MIN(x, y);
        *sp = MAX(abs(y - x), 1);
        return;
    }
    if (x >= 0) {
        *at = x;
        *sp = MAX(z->span, 1);
        if (z->span && z->name) {
            const struct grid *g = axis ? s->cols : s->rows;
            for (int i = 1, k = 0; i < 200; i++) {
                int e = named(g, z->name, "", i, n);
                if (e < 0 || e > n) break;
                if (e > x && ++k == z->span) {
                    *sp = e - x;
                    break;
                }
            }
        }
        return;
    }
    if (y >= 0) {
        *sp = clampf(a->span, 1, MAX(y, 1));
        *at = MAX(y - *sp, 0);
        return;
    }
    *sp = a->span ? a->span : MAX(z->span, 1);
}

// w: result; mn, mx: what the contents want
static void size_tracks(
    const struct track *t, int n, float avail, float gap, float *w, const float *mn, const float *mx, bool stretch) {
    float sum = gap * (n - 1), frs = 0;
    float *lim = get(&PG->la, (n + 1) * sizeof(float));
    for (int i = 0; i < n; i++) {
        const struct track *k = &t[i];
        float base = is_len(k->min) && !(has_pc(k->min) && avail < 0) ? css_len(k->min, avail)
            : k->min.k == L_MAX                                       ? mx[i]
                                                                      : mn[i];
        float l = is_len(k->max) && !(has_pc(k->max) && avail < 0) ? css_len(k->max, avail)
            : k->max.k == L_MIN                                    ? mn[i]
                                                                   : mx[i];
        if (k->fr) {
            frs += k->fr;
            l = base;
        }
        w[i] = base;
        lim[i] = MAX(l, base);
        sum += base;
    }
    if (avail < 0) {
        if (frs > 0) {
            float u = 0;
            for (int i = 0; i < n; i++)
                if (t[i].fr) u = MAX(u, MAX(mx[i], w[i]) / t[i].fr);
            for (int i = 0; i < n; i++)
                if (t[i].fr) w[i] = u * t[i].fr;
        }
        for (int i = 0; i < n; i++)
            if (!t[i].fr) w[i] = lim[i];
        return;
    }
    float left = avail - sum;
    for (int guard = 0; guard < 40 && left > 0.01f; guard++) {
        int k = 0;
        for (int i = 0; i < n; i++) k += !t[i].fr && lim[i] > w[i] + 0.01f;
        if (!k) break;
        float d = left / k;
        for (int i = 0; i < n; i++)
            if (!t[i].fr && lim[i] > w[i] + 0.01f) {
                float a = MIN(d, lim[i] - w[i]);
                w[i] += a;
                left -= a;
            }
    }
    if (frs > 0) {
        float space = avail - gap * (n - 1);
        bool *hard = get(&PG->la, n + 1);
        for (int guard = 0; guard <= n; guard++) {
            float s = space, f = 0;
            for (int i = 0; i < n; i++)
                if (t[i].fr && !hard[i]) f += t[i].fr;
                else s -= w[i];
            if (f <= 0) break;
            float u = MAX(s, 0) / MAX(f, 1);
            bool again = false;
            for (int i = 0; i < n; i++)
                if (t[i].fr && !hard[i] && w[i] > u * t[i].fr + 0.01f) { hard[i] = again = true; }
            if (again) continue;
            for (int i = 0; i < n; i++)
                if (t[i].fr && !hard[i]) w[i] = u * t[i].fr;
            break;
        }
        return;
    }
    if (stretch && left > 0.01f) {
        int k = 0;
        for (int i = 0; i < n; i++) k += t[i].max.k == L_AUTO;
        if (k)
            for (int i = 0; i < n; i++)
                if (t[i].max.k == L_AUTO) w[i] += left / k;
    }
}

static float grid(struct wbox *b, float cw, float ch) {
    const struct style *s = b->s;
    float x0 = b->b[3] + b->p[3], y0 = b->b[0] + b->p[0], gx = css_len(s->gap[1], cw),
          gy = css_len(s->gap[0], MAX(ch, 0));
    int n = 0, nc, nr = MAX(s->rows ? s->rows->n : 0, s->areas ? s->areas->rows : 0), nt;
    struct track *ct;
    any_tracks(b, cw, &nt, &ct, gx);
    nc = MAX(nt, s->areas ? s->areas->cols : 0);
    int expl = nc;
    for (struct wbox *c = b->first; c; c = c->next)
        if (!c->abs) n++;
        else {
            c->x = x0;
            c->y = y0;
        }
    b->base1 = b->base2 = -1;
    if (!n) {
        float h = 0;
        for (int i = 0; s->rows && i < s->rows->n; i++) h += css_len(s->rows->t[i].min, MAX(ch, 0)) + (i ? gy : 0);
        return h;
    }
    struct gi *g = get(&PG->la, n * sizeof(*g));
    n = 0;
    for (struct wbox *c = b->first; c; c = c->next)
        if (!c->abs) {
            int k = n++;
            while (k && g[k - 1].b->s->order > c->s->order) {
                g[k] = g[k - 1];
                k--;
            }
            g[k] = (struct gi){ .b = c };
        }
    for (int i = 0; i < n; i++) {
        const struct style *q = g[i].b->s;
        settle(s, q, 1, expl, &g[i].c, &g[i].cs);
        settle(s, q, 0, nr, &g[i].r, &g[i].rs);
        nc = MAX(nc, g[i].c >= 0 ? g[i].c + g[i].cs : MIN(g[i].cs, 200));
    }
    if (nc < 1) nc = 1;
    if (nc > 400) nc = 400;
    for (int i = 0; i < n; i++) {
        g[i].cs = MIN(g[i].cs, nc);
        if (g[i].c >= 0) g[i].c = MIN(g[i].c, nc - g[i].cs);
        g[i].rs = MIN(g[i].rs, 400);
    }
    if (s->rowflow && !s->cols) {
        nc = 0;
        for (int i = 0; i < n; i++) nc += g[i].cs;
        nc = clampf(ceilf(nc / (float)MAX(nr, 1)), 1, 400);
    }
    int rows = 0, cap = 0;
    u8 *used = NULL;
#define NEED(r_)                                                        \
    do {                                                                \
        if ((r_) > cap) {                                               \
            int o_ = cap;                                               \
            cap = (r_) * 2 + 8;                                         \
            used = realloc(used, (size_t)cap * nc);                     \
            memset(used + (size_t)o_ * nc, 0, (size_t)(cap - o_) * nc); \
        }                                                               \
    } while (0)
#define FREE_AT(r_, c_, q_)                                                                               \
    ({                                                                                                    \
        bool f_ = (c_) + (q_)->cs <= nc;                                                                  \
        NEED((r_) + (q_)->rs);                                                                            \
        for (int a_ = 0; a_ < (q_)->rs && f_; a_++)                                                       \
            for (int e_ = 0; e_ < (q_)->cs && f_; e_++) f_ = !used[(size_t)((r_) + a_) * nc + (c_) + e_]; \
        f_;                                                                                               \
    })
#define TAKE(q_)                                                                                        \
    do {                                                                                                \
        NEED((q_)->r + (q_)->rs);                                                                       \
        for (int a_ = 0; a_ < (q_)->rs; a_++)                                                           \
            for (int e_ = 0; e_ < (q_)->cs; e_++) used[(size_t)((q_)->r + a_) * nc + (q_)->c + e_] = 1; \
        rows = MAX(rows, (q_)->r + (q_)->rs);                                                           \
    } while (0)
    for (int i = 0; i < n; i++)
        if (g[i].c >= 0 && g[i].r >= 0) {
            g[i].r = MIN(g[i].r, 5000);
            TAKE(&g[i]);
        }
    for (int i = 0; i < n; i++)
        if (g[i].c < 0 && g[i].r >= 0) {
            g[i].r = MIN(g[i].r, 5000);
            int c = 0;
            while (c + g[i].cs < nc && !FREE_AT(g[i].r, c, &g[i])) c++;
            g[i].c = c;
            TAKE(&g[i]);
        }
    int cr = 0, cc = 0, down = MAX(nr, 1);
    for (int i = 0; i < n; i++) {
        struct gi *q = &g[i];
        if (q->r >= 0) continue;
        if (s->dense) cr = cc = 0;
        if (q->c >= 0) {
            int r = cr + (q->c < cc ? 1 : 0);
            while (!FREE_AT(r, q->c, q)) r++;
            q->r = r;
            cr = r;
            cc = q->c + q->cs;
            TAKE(q);
            continue;
        }
        if (s->rowflow) {
            int c = cc, r = cr;
            for (;;) {
                if (r + q->rs > MAX(down, q->rs)) {
                    r = 0;
                    c++;
                }
                if (c + q->cs > nc) {
                    c = 0;
                    r = rows;
                    q->c = c;
                    break;
                }
                if (FREE_AT(r, c, q)) break;
                r++;
            }
            q->c = c;
            q->r = r;
            cc = c;
            cr = r + q->rs;
            TAKE(q);
            continue;
        }
        int r = cr, c = cc;
        for (;;) {
            if (c + q->cs > nc) {
                c = 0;
                r++;
            }
            if (FREE_AT(r, c, q)) break;
            c++;
        }
        q->r = r;
        q->c = c;
        cr = r;
        cc = c + q->cs;
        TAKE(q);
    }
    free(used);
    rows = MAX(rows, nr);
    float *m = get(&PG->la, (nc + 1) * 4 * sizeof(float)), *mn = m, *mx = m + nc, *w = m + 2 * nc, *X
    = m + 3 * nc;
    struct track *t = get(&PG->la, nc * sizeof(*t));
    for (int i = 0; i < nc; i++)
        if (ct && i < nt) t[i] = ct[i];
        else t[i] = s->acol;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            struct wbox *c = g[i].b;
            if ((g[i].cs > 1) != pass) continue;
            edges(c, cw);
            float a, z;
            outer(c, &a, &z);
            if (is_len(c->s->minw) || c->s->clip_x)
                a = MIN(a, MAX(one_w(c, c->s->minw, 0), padw(c)) + c->m[1] + c->m[3]);
            if (!pass) {
                mn[g[i].c] = MAX(mn[g[i].c], a);
                mx[g[i].c] = MAX(mx[g[i].c], z);
                continue;
            }
            float sa = gx * (g[i].cs - 1), sz = sa;
            int flexy = 0, autos = 0;
            for (int k = 0; k < g[i].cs; k++) {
                const struct track *q = &t[g[i].c + k];
                bool fix = q->min.k == L_LEN && q->max.k == L_LEN && !q->fr;
                sa += fix ? css_len(q->max, cw) : mn[g[i].c + k];
                sz += fix ? css_len(q->max, cw) : mx[g[i].c + k];
                flexy += q->fr > 0;
                autos += !fix && !q->fr;
            }
            for (int k = 0; k < g[i].cs; k++) {
                const struct track *q = &t[g[i].c + k];
                bool fix = q->min.k == L_LEN && q->max.k == L_LEN && !q->fr;
                if (fix || (flexy && !q->fr) || (q->fr && q->min.k == L_LEN)) continue;
                int d = flexy ? flexy : autos;
                if (a > sa) mn[g[i].c + k] += (a - sa) / d;
                if (z > sz) mx[g[i].c + k] += (z - sz) / d;
            }
        }
    size_tracks(t, nc, cw, gx, w, mn, mx, s->justify == AL_AUTO || s->justify == AL_STRETCH);
    float tot = gx * (nc - 1), at = 0, more = 0;
    for (int i = 0; i < nc; i++) tot += w[i];
    if (s->justify != AL_AUTO && s->justify != AL_STRETCH) spread(s->justify, cw - tot, nc, &at, &more);
    for (int i = 0; i < nc; i++) {
        X
        [i] = at;
        at += w[i] + gx + more;
    }
    float *rm = get(&PG->la, (rows + 1) * 4 * sizeof(float)), *rn = rm, *rh = rm + rows, *Y = rm + 2 * rows;
    struct track *rt = get(&PG->la, (rows + 1) * sizeof(*rt));
    for (int i = 0; i < rows; i++) rt[i] = s->rows && i < s->rows->n ? s->rows->t[i] : s->arow;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            struct gi *q = &g[i];
            struct wbox *c = q->b;
            if ((q->rs > 1) != pass) continue;
            float aw = X
            [q->c + q->cs - 1] + w[q->c + q->cs - 1] - X
            [q->c] - c->m[1] - c->m[3], wd = c->k == K_ATOM ? width_in(c, aw, aw) : css_w(c, aw + c->m[1] + c->m[3]);
            int j = c->s->jself ? c->s->jself : s->jitems;
            bool full = (j == AL_AUTO || j == AL_STRETCH) && c->s->m[1].k != L_AUTO && c->s->m[3].k != L_AUTO;
            if (wd < 0) wd = full ? clamp_w(c, aw, aw) : clamp_w(c, fit(c, aw), aw);
            float ah = -1;
            if (c->k == K_ATOM) {
                float z;
                atom_size(c, aw, -1, &z, &ah);
                wd = MIN(z, MAX(aw, z));
            }
            lay(c, MAX(wd, 0), ah, -1, NULL, 0, 0);
            float h = c->h + c->m[0] + c->m[2];
            if (!pass) {
                rn[q->r] = MAX(rn[q->r], h);
                continue;
            }
            float sum = gy * (q->rs - 1);
            int k = 0, last = -1;
            for (int r = q->r; r < q->r + q->rs; r++) {
                bool fix = is_len(rt[r].max) && is_len(rt[r].min);
                sum += fix ? css_len(rt[r].max, MAX(ch, 0)) : rn[r];
                if (!fix) {
                    k++;
                    last = r;
                }
            }
            if (h > sum && k) {
                bool fr = false;
                for (int r = q->r; r < q->r + q->rs; r++)
                    if (rt[r].fr) {
                        rn[r] += h - sum;
                        fr = true;
                        break;
                    }
                if (!fr) rn[last] += h - sum;
            }
        }
    size_tracks(rt, rows, ch, gy, rh, rn, rn, s->content_al == AL_AUTO || s->content_al == AL_STRETCH);
    tot = gy * (rows - 1);
    for (int i = 0; i < rows; i++) tot += rh[i];
    at = more = 0;
    if (ch >= 0 && s->content_al != AL_AUTO && s->content_al != AL_STRETCH)
        spread(s->content_al, ch - tot, rows, &at, &more);
    for (int i = 0; i < rows; i++) {
        Y[i] = at;
        at += rh[i] + gy + more;
    }
    for (int i = 0; i < n; i++) {
        struct gi *q = &g[i];
        struct wbox *c = q->b;
        const struct style *z = c->s;
        float aw = X
        [q->c + q->cs - 1] + w[q->c + q->cs - 1] - X
        [q->c], ah = Y[q->r + q->rs - 1] + rh[q->r + q->rs - 1] - Y[q->r];
        int al = z->self ? z->self : s->items, ju = z->jself ? z->jself : s->jitems;
        if ((al == AL_AUTO || al == AL_STRETCH) && c->k != K_ATOM && z->m[0].k != L_AUTO && z->m[2].k != L_AUTO) {
            float h = css_h(c, ah);
            if (h < 0) h = clamp_h(c, ah - c->m[0] - c->m[2], ah);
            if (fabsf(h - c->h) > 0.05f) lay(c, c->w, h, ah, NULL, 0, 0);
        }
        float fx = aw - c->w - c->m[1] - c->m[3], fy = ah - c->h - c->m[0] - c->m[2];
        float dx = z->m[3].k == L_AUTO && z->m[1].k == L_AUTO ? MAX(fx, 0) / 2
            : z->m[3].k == L_AUTO                             ? MAX(fx, 0)
            : ju == AL_CENTER                                 ? fx / 2
            : ju == AL_END                                    ? fx
                                                              : 0,
              dy = z->m[0].k == L_AUTO && z->m[2].k == L_AUTO ? MAX(fy, 0) / 2
            : z->m[0].k == L_AUTO                             ? MAX(fy, 0)
            : al == AL_CENTER                                 ? fy / 2
            : al == AL_END                                    ? fy
                                                              : 0;
        c->x = x0 + X
        [q->c] + c->m[3] + dx;
        c->y = y0 + Y[q->r] + c->m[0] + dy;
        if (c->base1 >= 0) {
            if (b->base1 < 0) b->base1 = c->y + c->base1;
            b->base2 = c->y + c->base2;
        }
    }
    return tot;
}

// ---- one box ------------------------------------------------------------------------------------
static void lay(struct wbox *b, float w, float fh, float ch, struct bfc *fc, float ox, float oy) {
    if (b->root && b->serial == PG->serial && b->lw == w && b->lfh == fh && b->lch == ch) return;
    b->serial = PG->serial;
    b->lw = w;
    b->lfh = fh;
    b->lch = ch;
    b->w = w;
    b->grown = false;
    b->bot = (struct mgn){ 0 };
    b->base1 = b->base2 = -1;
    const struct style *s = b->s;
    if (b->k == K_ATOM) {
        b->h = MAX(fh, 0);
        return;
    }
    float pw = padw(b), ph = padh(b), cw = MAX(w - pw, 0), dh = fh >= 0 ? fh : css_h(b, ch),
          in = dh >= 0 ? MAX(dh - ph, 0) : -1, h;
    struct bfc own = { 0 };
    if (b->root || !fc) {
        fc = &own;
        ox = oy = 0;
    }
    bool top = b->n && (b->n->tag == T_html || b->n->tag == T_body) && !b->n->st->pos;
    switch (b->k) {
    case K_TABLE: h = table(b, cw, in); break;
    case K_GRID:
    case K_FLEX:
        h = b->k == K_FLEX ? flex(b, cw, in) : grid(b, cw, in);
        if (dh < 0) {
            float c = clamp_h(b, h + ph, ch);
            if (fabsf(c - h - ph) > 0.5f)
                h = b->k == K_FLEX ? flex(b, cw, MAX(c - ph, 0)) : grid(b, cw, MAX(c - ph, 0));
        }
        break;
    default:
        h = b->lines ? lines(b, cw, in, fc, ox + b->b[3] + b->p[3], oy + b->b[0] + b->p[0])
                     : flow(b, cw, in, fc, ox + b->b[3] + b->p[3], oy + b->b[0] + b->p[0]);
    }
    if (fc == &own)
        for (int i = 0; i < own.n; i++) h = MAX(h, own.f[i].y + own.f[i].h - b->b[0] - b->p[0]);
    b->h = dh >= 0 ? dh : clamp_h(b, h + ph, ch);
    if (dh < 0 && s->ratio > 0 && b->k != K_TABLE) b->h = MAX(b->h, clamp_h(b, w / s->ratio, ch));
    if (b->k == K_TABLE) b->h = MAX(b->h, h + ph);
    // a window of its own inside the page: the page scrolls instead
    if (dh >= 0 && h + ph > dh + 0.5f &&
        (top || (s->clip_y == 2 && dh >= VH * 0.55f) || (s->clip_y == 1 && dh >= VH * 0.9f && dh <= VH * 1.1f))) {
        b->h = h + ph;
        b->grown = true;
    }
    if (b->n && b->n->tag == T_button && b->k == K_BLOCK && dh > h + ph + 0.5f) nudge(b, (dh - h - ph) / 2);
    else if (b->n && b->n->tag == T_input && dh > h + ph + 0.5f) nudge(b, (dh - h - ph) / 2);
}

// ---- the final places ---------------------------------------------------------------------------
// px, py: the page position of the box that b->x and b->y count from
static void place(struct wbox *b, float px, float py, const struct rect *cb) {
    const struct style *s = b->s;
    bool txt = b->k == K_TEXT || b->k == K_BR || b->k == K_WBR;
    if (b->abs) {
        struct rect view = R(0, 0, VW, VH);
        if (s->pos == PO_FIXED) cb = &view;
        edges(b, cb->w);
        const struct length *q = s->inset;
        bool l = is_len(q[3]), r = is_len(q[1]), t = is_len(q[0]), o = is_len(q[2]);
        float L = css_len(q[3], cb->w), Rr = css_len(q[1], cb->w), Tt = css_len(q[0], cb->h), B = css_len(q[2], cb->h),
              w, h = -1, mw = b->m[1] + b->m[3], mh = b->m[0] + b->m[2];
        if (b->k == K_ATOM) atom_size(b, cb->w, cb->h, &w, &h);
        else {
            w = css_w(b, cb->w);
            if (w < 0 && l && r && b->k != K_TABLE) w = clamp_w(b, MAX(cb->w - L - Rr - mw, 0), cb->w);
            if (w < 0)
                w = clamp_w(b,
                    fit(b,
                        MAX(l ? cb->w - L - mw
                                : r ? cb->w - Rr - mw
                                    : cb->x + cb->w - (px + b->x) - mw,
                            40)),
                    cb->w);
            if (css_h(b, cb->h) < 0 && t && o) h = clamp_h(b, MAX(cb->h - Tt - B - mh, 0), cb->h);
        }
        lay(b, w, h, cb->h, NULL, 0, 0);
        float x = px + b->x + b->m[3], y = py + b->y + b->m[0];
        if (l && r && s->m[1].k == L_AUTO && s->m[3].k == L_AUTO) x = cb->x + L + MAX(cb->w - L - Rr - w, 0) / 2;
        else if (l) x = cb->x + L + b->m[3];
        else if (r) x = cb->x + cb->w - Rr - b->m[1] - w;
        if (t && o && s->m[0].k == L_AUTO && s->m[2].k == L_AUTO) y = cb->y + Tt + MAX(cb->h - Tt - B - b->h, 0) / 2;
        else if (t) y = cb->y + Tt + b->m[0];
        else if (o) y = cb->y + cb->h - B - b->m[2] - b->h;
        b->ax = x;
        b->ay = y;
    } else if (txt || b->k == K_INLINE) {
        b->ax = px;
        b->ay = py;
    } else {
        b->ax = px + b->x;
        b->ay = py + b->y;
    }
    if (!txt) {
        if (s->pos == PO_REL) {
            const struct length *q = s->inset;
            const struct wbox *u = b->parent;
            while (u && u->k == K_INLINE) u = u->parent;
            float uw = u ? u->w : VW, uh = u ? u->h : VH;
            b->ax += is_len(q[3]) ? css_len(q[3], uw) : is_len(q[1]) ? -css_len(q[1], uw) : 0;
            b->ay += is_len(q[0]) ? css_len(q[0], uh) : is_len(q[2]) ? -css_len(q[2], uh) : 0;
        }
        if (s->moves && b->k != K_INLINE) {
            b->ax += css_len(s->tx, b->w);
            b->ay += css_len(s->ty, b->h);
        }
    }
    b->ext.x0 = b->ax;
    b->ext.y0 = b->ay;
    b->ext.x1 = b->ax;
    b->ext.y1 = b->ay;
    if (txt) return;
    if (b->k != K_INLINE) {
        b->ext.x1 += b->w;
        b->ext.y1 += b->h;
    }
    for (const struct shade *q = s->shadow; q; q = q->next)
        if (!q->inset) {
            float g = q->blur + q->spread + 2;
            b->ext.x0 = MIN(b->ext.x0, b->ax - g);
            b->ext.y0 = MIN(b->ext.y0, b->ay - g);
            b->ext.x1 = MAX(b->ext.x1, b->ax + b->w + g);
            b->ext.y1 = MAX(b->ext.y1, b->ay + b->h + g);
        }
    if (b->mark) b->ext.x0 -= 60;
    struct rect mine;
    if (s->pos != PO_STATIC || (s->moves && b->k != K_INLINE)) {
        mine = b->k == K_INLINE
            ? R(b->ax + b->x, b->ay + b->y, b->w, b->h)
            : R(b->ax + b->b[3], b->ay + b->b[0], b->w - b->b[1] - b->b[3], b->h - b->b[0] - b->b[2]);
        cb = &mine;
    }
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (struct wbox *c = b->first; c; c = c->next) {
        place(c, b->ax, b->ay, cb);
        if (c->k == K_TEXT || c->k == K_BR || c->k == K_WBR) continue;
        x0 = MIN(x0, c->ext.x0);
        y0 = MIN(y0, c->ext.y0);
        x1 = MAX(x1, c->ext.x1);
        y1 = MAX(y1, c->ext.y1);
    }
    for (int i = 0; i < b->nfrags; i++)
        if (b->frags[i].k != FR_ATOM) {
            struct frag *f = &b->frags[i];
            float X
            = f->b->ax + f->x, Y = f->b->ay + f->y;
            x0 = MIN(x0, X);
            y0 = MIN(y0, Y);
            x1 = MAX(x1, X + f->w);
            y1 = MAX(y1, Y + f->h);
        }
    bool clip = (s->clip_x || s->clip_y) && b->k != K_INLINE && !(b->n && (b->n->tag == T_html || b->n->tag == T_body));
    if (clip) {
        b->sw = MAX(x1 - b->ax - b->b[3] + b->p[1], 0);
        b->sh = MAX(y1 - b->ay - b->b[0] + b->p[2], 0);
        return;
    }
    if (x1 >= x0) {
        b->ext.x0 = MIN(b->ext.x0, x0);
        b->ext.y0 = MIN(b->ext.y0, y0);
        b->ext.x1 = MAX(b->ext.x1, x1);
        b->ext.y1 = MAX(b->ext.y1, y1);
    }
}

static void add_run(struct wbox *blk, struct frag *f, u8 gap) {
    struct page *p = PG;
    if (p->nruns == p->capruns) p->runs = realloc(p->runs, (p->capruns = p->capruns * 2 + 256) * sizeof(*p->runs));
    f->run = p->nruns;
    p->runs[p->nruns++] = (struct run){ .r = R(f->b->ax + f->x, f->b->ay + f->y, f->w, f->h),
        .s = f->s,
        .n = f->n,
        .st = f->b->s,
        .blk = blk,
        .link = f->b->link,
        .gap = gap };
}

static void runs_of(struct wbox *b);

static void loose(struct wbox *b) {
    for (struct wbox *c = b->first; c; c = c->next)
        if (c->abs || c->flt) runs_of(c);
        else if (c->k == K_INLINE) loose(c);
}

static void runs_of(struct wbox *b) {
    if (b->s->hidden) return;
    if (b->lines) {
        for (int i = 0; i < b->nfrags; i++) {
            struct frag *f = &b->frags[i];
            if (f->k == FR_TEXT) add_run(b, f, f->gap);
            else if (f->k == FR_ATOM) runs_of(f->b);
        }
        loose(b);
    } else
        for (struct wbox *c = b->first; c; c = c->next) runs_of(c);
}

static void fresh(struct wbox *b) {
    b->nfrags = 0;
    b->seen = b->sized = b->sizedw = b->wide = false;
    for (struct wbox *c = b->first; c; c = c->next) fresh(c);
}

void box_layout(struct page *p, float vw, float vh) {
    PG = p;
    VW = vw;
    VH = vh;
    arena_free(&p->la);
    p->serial++;
    p->nruns = 0;
    struct wbox *b = p->box;
    fresh(b);
    edges(b, vw);
    float w = css_w(b, vw);
    if (w < 0) w = vw - b->m[1] - b->m[3];
    if (b->s->display == D_NONE) {
        p->w = vw;
        p->h = vh;
        return;
    }
    lay(b, w, -1, vh, NULL, 0, 0);
    b->x = b->s->m[1].k == L_AUTO && b->s->m[3].k == L_AUTO ? MAX(vw - w, 0) / 2 : b->m[3];
    b->y = b->m[0];
    struct rect cb = R(0, 0, vw, vh);
    place(b, 0, 0, &cb);
    runs_of(b);
    p->w = MAX(vw, b->ext.x1);
    p->h = MAX(vh, MAX(b->ext.y1, b->ay + b->h + b->m[2]));
}
