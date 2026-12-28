// SPDX-License-Identifier: GPL-3.0-or-later
// The page engine of Veil: HTML and CSS in, a page that can be drawn, scrolled, clicked and searched out. No scripts.
//   web_html.c   the parser: text to a tree of nodes
//   web_css.c    style sheets: parser, selectors, computed styles
//   web_box.c    boxes, lines, tables, flexible boxes and grids
//   web_svg.c    pictures made of lines
//   web_view.c   the page as a whole: loading, drawing, links, forms, selecting, searching
#pragma once
#include "edit.h"
#include <sys/random.h>

// ---- memory: everything that belongs to a page is freed together --------------------------------
struct arena {
    struct chunk *head;
    size_t left, total;
    char *at;
};

void *get(struct arena *a, size_t n);               // zeroed
char *keep(struct arena *a, const char *s, int n);  // a copy with a zero at the end; n < 0: the whole string
void arena_free(struct arena *a);

// a text that grows, malloc'ed
struct str {
    char *b;
    size_t n, cap;
};

void put(struct str *o, const char *s, int n);  // n < 0: the whole string
void putf(struct str *o, const char *f, ...) __attribute__((format(printf, 2, 3)));
void esc(struct str *o, const char *s, int n);  // with &lt; &gt; &amp; &quot;

// ---- the tree -----------------------------------------------------------------------------------
// clang-format off
#define TAGS(X) X(a) X(abbr) X(address) X(area) X(article) X(aside) X(audio) X(b) X(base) X(big) X(blockquote) \
    X(body) X(br) X(button) X(canvas) X(caption) X(center) X(cite) X(code) X(col) X(colgroup) X(dd) X(del) X(details) \
    X(dialog) X(dir) X(div) X(dl) X(dt) X(em) X(embed) X(fieldset) X(figcaption) X(figure) X(font) X(footer) X(form) \
    X(frame) X(frameset) X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(head) X(header) X(hgroup) X(hr) X(html) X(i) X(iframe) \
    X(image) X(img) X(input) X(ins) X(kbd) X(label) X(legend) X(li) X(link) X(main) X(map) X(mark) X(menu) X(meta) \
    X(meter) X(nav) X(noframes) X(noscript) X(object) X(ol) X(optgroup) X(option) X(p) X(param) X(picture) \
    X(plaintext) X(pre) X(progress) X(q) X(s) X(samp) X(script) X(search) X(section) X(select) X(slot) X(small) \
    X(source) X(span) X(strike) X(strong) X(style) X(sub) X(summary) X(sup) X(svg) X(table) X(tbody) X(td) \
    X(template) X(textarea) X(tfoot) X(th) X(thead) X(time) X(title) X(tr) X(track) X(tt) X(u) X(ul) X(var) X(video) \
    X(wbr) X(xmp)

// clang-format on
enum tag {
    T_NONE,
#define X(n) T_##n,
    TAGS(X)
#undef X
        T_COUNT
};

struct attr {
    const char *name, *val;
    struct attr *next;
};

struct node {
    // idh, ch: hashes for the selectors; idx: place among the siblings; sx, sy: how far its contents are scrolled
    u16 tag;
    u8 text_node, flags;
    const char *name;
    struct attr *attrs;
    const char *text;
    int len;
    const char *id, *cls;
    u32 idh, *ch;
    u16 nch;
    int idx;
    float sx, sy;
    struct node *parent, *first, *last, *prev, *next;
    struct style *st, *before, *after;
    struct control *ctl;
    struct wimg *img;
};

// UTF-8; returns the root <html>; quirks: a page without <!DOCTYPE>
struct node *html_parse(struct arena *a, const char *s, size_t n, bool *quirks);
const char *attr(const struct node *n, const char *name);   // NULL when missing
struct node *next_node(struct node *n, struct node *root);  // the whole tree below root, in the order of the text
// looks for <meta charset> as well; malloc'ed
char *to_utf8(const char *s, size_t n, const char *charset, const char *type, size_t *out);
// codepage.c: letters with one byte
u32 cp_char(int cp, u8 c);  // cp: 1252, 1251, 437, 28592 ...; 0: there is none
bool cp_known(int cp);
// fonts whose letters are signs: Symbol, Wingdings and the like; 0: no such font. What the letter c (up to 255) shows
// there, 0: not known (pdffont.c)
int sign_font(const char *name);
u32 sign_of(int font, u32 c);
int cp_of(const char *charset);                    // "iso-8859-2"; 0: not known
int cp_of_font(int set);                           // 204: 1251
char *cp_text(int cp, const void *p, int n);       // malloc'ed
int html_entity(const char *s, int n, u32 cp[2]);  // "&amp;…": bytes used, 0 when it is none
enum { NF_OPEN = 1, NF_HOVER = 2, NF_VISITED = 4 };

// ---- styles -------------------------------------------------------------------------------------
enum { L_AUTO, L_LEN, L_EXPR, L_NONE, L_MIN, L_MAX, L_FIT };

// L_LEN: px + pc percent; L_EXPR: min(), max() … with percentages
struct length {
    union {
        struct {
            float px, pc;
        };
        const struct lx *x;
    };
    u8 k;
};

float css_len(struct length l, float base);  // in pixels; 0 for the others
static inline bool is_len(struct length l) { return l.k == L_LEN || l.k == L_EXPR; }

enum {
    D_NONE,
    D_BLOCK,
    D_INLINE,
    D_IBLOCK,
    D_LIST,
    D_TABLE,
    D_ITABLE,
    D_ROW,
    D_ROWS,
    D_CELL,
    D_CAPTION,
    D_COL,
    D_FLEX,
    D_IFLEX,
    D_GRID,
    D_IGRID,
    D_CONTENTS
};

enum { AL_AUTO, AL_START, AL_END, AL_CENTER, AL_STRETCH, AL_BASE, AL_BETWEEN, AL_AROUND, AL_EVENLY, AL_JUSTIFY };
enum { VA_BASE, VA_SUB, VA_SUPER, VA_TOP, VA_MIDDLE, VA_BOTTOM, VA_TTOP, VA_TBOTTOM, VA_LEN };
enum { WS_NORMAL, WS_NOWRAP, WS_PRE, WS_PREWRAP, WS_PRELINE };
enum { PO_STATIC, PO_REL, PO_ABS, PO_FIXED, PO_STICKY };
enum { FA_SANS, FA_SERIF, FA_MONO, FA_ICONS };

struct track {
    struct length min, max;
    float fr;
};

// a line of a grid with a name; at: tracks before it
struct gname {
    const char *name;
    int at;
};

// a side of something in a grid: line n (from the end when negative), the n-th line called name, or so many tracks
// wide; all empty: wherever there is room
struct gline {
    short n, span;
    const char *name;
};

// fill: the track that is repeated as often as it fits, -1 = none; fit: but not more often than there are items
struct grid {
    struct track *t;
    int n, fill;
    bool fit;
    const char **area;
    int rows, cols, nnames;
    struct gname *names;
};

struct shade {
    float x, y, blur, spread;
    color c;
    bool inset;
    struct shade *next;
};

struct style {  // sides: 0 top, 1 right, 2 bottom, 3 left
    u8 display, pos, flt, clr, border_box, clip_x, clip_y, hidden, ws, align, valign, list, upper, deco, weight, italic,
        family, fdir, fwrap, justify, items, self, content_al, jself, jitems, bstyle[4], bg_fit, bg_rep, fit, brk,
        table_fixed, collapse, list_in, root, ellipsis, xcenter, clamp, caption_low, dense, rowflow;
    // lh: > 0 pixels, < 0 times the font size, 0 normal
    struct length w, h, minw, maxw, minh, maxh, m[4], p[4], inset[4], basis, gap[2], indent, bg_x, bg_y, bg_w, bg_h, tx,
        ty;
    float bw[4], r[4], fs, lh, spacing, wspacing, opacity, grow, shrink, vlen, ratio, bspace[2];
    int z, order, ncol;
    bool z_auto;
    u8 moves;
    // paint: 1 = fill is set, 2 = stroke is set (pictures made of lines); gl: first row, first column, last row, last
    // column
    color col, bg, bcol[4], grad[2], dcol;
    float grad_angle;
    u8 grad_kind;
    const char *bg_img, *content;
    struct shade *shadow;
    struct wimg *bgw, *maskw;
    const char *mask;
    u8 mask_fit;
    struct length mask_w, mask_h;
    struct grid *cols, *rows, *areas;
    struct track acol, arow;
    struct gline gl[4];
    struct vars *vars;
    color fill, stroke;
    u8 paint;
};

struct media {
    float w, h;
    bool dark;
};

struct sheet;  // all rules of a page
struct sheet *css_new(struct arena *a, bool quirks);
void css_free(struct sheet *s);
// a style sheet; pos: its place on the page
void css_add(struct sheet *s, const char *text, int n, const char *base, const char *media, double pos,
    void (*import)(void *arg, const char *url, const char *media, double pos), void *arg);
// computes the styles of the whole tree; target: the #name in the address
void css_style(struct sheet *s, struct node *root, const struct media *m, const char *base, const char *target);
bool css_uses_state(const struct sheet *s);                      // styles depend on checked boxes or the #name
bool css_media_changed(struct sheet *s, const struct media *m);  // some rules apply now that did not before
bool css_dark(const struct sheet *s);                            // the page has a dark look of its own and uses it
bool css_color(const char *s, color cur, color *out);
const char *css_vars(const struct style *s, const char *v);  // the text with var(…) filled in; good until the next call
bool css_word(const char **p, char *out, int size);  // the next word of a value; "," and "/" are words of their own
struct style *css_anon(struct sheet *s, const struct style *up, int display);  // for a box without an element

// ---- boxes (web_box.c) --------------------------------------------------------------------------
enum { K_BLOCK, K_INLINE, K_TEXT, K_ATOM, K_BR, K_WBR, K_TABLE, K_ROWS, K_ROW, K_CELL, K_FLEX, K_GRID };
enum { FR_DECO, FR_TEXT, FR_ATOM };

// a piece of a line; gap: 1 a space, 2 a new line before it when copied
struct frag {
    struct wbox *b;
    const char *s;
    int n, run;
    float x, y, w, h;
    u8 k, gap;
};

// margins that have met: the largest and the most negative one
struct mgn {
    float p, n;
};

struct wbox {
    struct wbox *parent, *first, *last, *next;
    struct node *n, *link;
    const struct style *s, *gs;
    struct item *items;
    struct frag *frags;
    struct cells *cells;
    const char *text, *mark;
    struct wimg *img;
    // root: contains its floats; ctop, cbot: margins of the first and last child go through
    int len, nitems, nfrags, serial, cspan, rspan;
    u8 k, flt;
    bool inl, lines, root, abs, was_inl, ctop, cbot, sized, sizedw, nt, nl, gone, wide, seen, grown;
    // x, y: from the parent; ax, ay: on the page; ext: with everything that sticks out
    float x, y, w, h, b[4], p[4], m[4], mn, mx, lw, lfh, lch, base1, base2, ax, ay, sw, sh;
    struct mgn top, bot;
    struct {
        float x0, y0, x1, y1;
    } ext;
};

struct page;
struct wbox *box_build(struct page *p);  // from the styled tree
void box_layout(struct page *p, float vw, float vh);
int box_font(const struct style *s);
float box_text_w(const struct style *s, const char *t, int n);

static inline bool blank(const char *s, int n) {
    for (int i = 0; i < n; i++)
        if (!isspace((u8)s[i])) return false;
    return true;
}

// ---- pages --------------------------------------------------------------------------------------
// state: 0 not asked, 1 on its way, 2 here, 3 failed; w, h: the real size
struct wimg {
    char *url;
    struct image *m;
    int state, w, h;
    double asked;
    struct wimg *next;
};

struct hot {
    struct rect r;
    struct node *n;
};

struct run {
    struct rect r;
    const char *s;
    int n;
    const struct style *st;
    struct wbox *blk;
    struct node *link;
    u8 gap;
};

// from byte c0 of run r0 to byte c1 of run r1      // a piece of text on the page
struct mark {
    int r0, c0, r1, c1;
};

enum {
    CT_TEXT,
    CT_PASSWORD,
    CT_CHECK,
    CT_RADIO,
    CT_SELECT,
    CT_AREA,
    CT_SUBMIT,
    CT_RESET,
    CT_BUTTON,
    CT_RANGE,
    CT_FILE,
    CT_HIDDEN,
    CT_IMAGE,
    CT_BAR
};

// the state of a form field
struct control {
    int kind, size, sel, sel0;
    bool checked, checked0;
    char *buf, *init, *items;
    struct edit *ed;
    float v;
};

struct page;

struct page_host {  // what a page needs from the program around it
    // kind: 1 style sheet, 2 picture; answer with page_got()
    void *arg;
    void (*need)(void *arg, struct page *p, const char *url, int kind);
    // a link or a form; body: POST data; how: 1 = in a new tab, 2 = download
    void (*go)(void *arg, const char *url, const char *body, int how);
    void (*menu)(void *arg, struct node *link, struct node *img, const char *selected);  // right click
    bool (*visited)(void *arg, const char *url);
    bool no_ads;  // hide the places of advertisements
};

// state: 1 on its way, 2 here, 3 failed
struct wsheet {
    char *url, *media, *text;
    int n, state;
    double pos;
};

struct page {
    struct arena a, ba, la, sa;
    struct node *root, *body;
    struct sheet *css;
    char url[2048], base[2048], title[256];
    struct page_host host;
    struct wimg *imgs;
    struct wsheet *sheets;
    int nsheets;
    double born;
    bool quirks, restyle, relayout, dark, internal;
    struct wbox *box;
    float vw, vh, w, h, zoom, sx;
    struct scroll sc;
    struct hot *hots;
    int nhots, caphots;
    struct run *runs;
    int nruns, capruns;
    struct wbox **pics;
    int npics, cappics;
    char refresh[2048];
    float refresh_s;
    char target[256];
    bool jump;
    struct node *focus;
    char over[2048];
    int serial, neds;
    struct media media;
    bool selecting;
    struct mark sel;
    char find[128];
    struct mark *found;
    int find_n, find_at;
    bool find_jump, find_stale;
    color canvas;
    const struct style *back;
    struct node *press, *pic;
    double shrunk;
    bool started;
};

struct wimg *page_picture(struct page *p, const char *url);  // the picture with this address, relative to the page
struct page *page_new(const char *url, const char *html, size_t n, const struct page_host *h);  // n bytes of UTF-8 HTML
void page_free(struct page *p);
void page_sleep(struct page *p);  // forgets the pictures, they are loaded again when the page is shown
// a style sheet (data) or a picture (m; w, h: its real size); neither: it could not be loaded
void page_got(struct page *p, const char *url, int kind, const char *data, size_t n, struct image *m, int w, int h);
// decodes a picture and makes it smaller when it is huge; may run in a thread
struct image *web_picture(const char *data, size_t n, const char *type, int *w, int *h);
bool page_waits(const struct page *p);                        // style sheets are missing, it should not be shown yet
void page_view(struct ui *u, struct rect r, struct page *p);  // draws and handles input
void page_anchor(struct page *p, const char *name);           // scrolls to #name
char *page_selected(struct page *p);                          // malloc'ed or NULL
// the state of a form field, also of one that is not shown
struct control *page_control(struct page *p, struct node *n);
char *page_article(struct page *p);  // the main text as simple HTML, NULL when there is none
void page_find(struct page *p, const char *what, int dir);
struct image *svg_image(struct node *svg, int w, int h, color cur);  // web_svg.c
struct node *svg_parse(struct arena *a, const char *s, size_t n);
void svg_size(struct node *svg, float *w, float *h);
char *markdown_html(const char *s, size_t n);  // web_html.c: Markdown to HTML, malloc'ed
