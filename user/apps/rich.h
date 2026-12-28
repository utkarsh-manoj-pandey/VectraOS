// SPDX-License-Identifier: GPL-3.0-or-later
// Rich text for Writer and Slides: paragraphs with styles, lists, tables, pictures, pages and undo. All lengths are
// points (1/72 inch).
//
// A document is a flat list of paragraphs. A paragraph in a table knows its table, row and column; paragraphs of one
// cell follow each other. Changed paragraphs are replaced, never edited in place, so the undo history just keeps the
// old ones (see put_paras() in rich.c).
#pragma once
#include "web.h"

enum { C_BOLD = 1, C_ITALIC = 2, C_UNDER = 4, C_STRIKE = 8, C_SUPER = 16, C_SUB = 32 };

// size in half points; col 0 = colour of the page; font, link, pic: numbers in the document (link and pic from 1)
struct cattr {
    color col, hi;
    u16 size;
    u8 font, fl;
    u16 link, pic;
};

// n bytes look like this
struct crun {
    int n;
    struct cattr a;
};

enum { LS_NONE, LS_BULLET, LS_NUMBER, LS_CHECK };
// how a number is written (NK_AUTO: 1 a i by the level, headings 1.2.3) and what stands around it
enum { NK_AUTO, NK_DEC, NK_LOWER, NK_UPPER, NK_ROMAN, NK_BIGROMAN, NK_ALL, NK_ZERO };
enum { NE_DOT, NE_PAREN, NE_BOTH, NE_NONE };
#define RD_STEP 20  // points that a list goes in for each level

// places where tabs stop: half points from the left edge of the text, which part of the text stands there, what leads
// to it
enum { RD_TABS = 6 };
enum { TS_LEFT, TS_CENTER, TS_RIGHT, TS_POINT };  // POINT: the decimal sign
enum { TL_NONE, TL_DOTS, TL_LINE, TL_DASHES };
#define TAB_AT(t)   (((t) & 4095) / 2.0f)
#define TAB_HOW(t)  ((t) >> 12 & 3)
#define TAB_LEAD(t) ((t) >> 14)

enum { VC_TOP, VC_MIDDLE, VC_BOTTOM };  // where the text of a table cell stands
enum {
    KP_NEXT = 1,
    KP_LINES = 2,
    KP_LONE = 4
};  // on one page with the next paragraph; all lines on one page; one line may stand alone on a page
enum { EDGE_TOP = 1, EDGE_BOTTOM = 2, EDGE_LEFT = 4, EDGE_RIGHT = 8, EDGE_ALL = 15 };  // lines around a paragraph

// align: A_LEFT.., A_JUSTIFY; shade: background of the paragraph or cell; mark: NK_* | NE_* << 4 or the number of a
// sign (lists.c); lst: numbers with the same id go on after other paragraphs, 0: a list ends with the next paragraph
// that is not in it; start: this entry has this number; high: least height of the table row, half points, 0: as high as
// its text; va: VC_* of the cell; fix > 0: exactly so many points from line to line, < 0: at least; hang > 0: the sign
// of a list entry stands so far left of its text, which begins at `left`, 0: both by the level; keep: KP_*; edge:
// EDGE_*, ewide thick in quarter points, eroom points away from the text; neighbours with the same lines have them
// together
struct pattr {
    u8 style, align, list, level, checked, page_break, rule, head;
    float left, first, right, before, after, line, fix, hang;
    color shade, ecol;
    u32 tbl;
    u16 row, col, span, vjoin, lst, start, high;
    u16 tab[RD_TABS];  // sorted, 0: no more
    u8 mark, va, keep, edge, ewide, eroom;
};

enum { A_JUSTIFY = 3 };

// bytes a..b; gap = added to every space of a justified line
struct rline {
    int a, b;
    float x, y, w, h, asc, gap;  // gap: more room for every space from the letter `wide` on
    int wide;
};

// lw = the width the lines were made for, 0 = not yet
struct para {
    char *s;
    int n;
    struct crun *r;
    int nr;
    struct pattr a;
    struct rline *l;
    int nl;
    float lw, x, y, h;
    // of its list entry: the number, which list it is (1..), the text in front, and its width in a heading
    int num, lid;
    char mark[24];
    float mw;
    float wide;  // how much later the first line of an entry starts because its number needs the room
};

struct rpos {
    int p, i;
};

// outline: 1.. for headings; next: style of the paragraph after Enter
struct rstyle {
    char name[40];
    struct cattr c;
    struct pattr p;
    int outline, next;
};

enum { S_NORMAL, S_TITLE, S_SUBTITLE, S_H1, S_H2, S_H3, S_H4, S_QUOTE, S_CODE, S_CAPTION, S_FIXED };

// at: A_LEFT, A_CENTER or A_RIGHT between the margins; left: how far it goes in from the left one, may be negative;
// pad: space above and below the text of a cell; side: left and right of it; minh: least height of a row (in Slides
// "before" of the first paragraph goes first); top: texts are not centred
struct rtable {
    u32 id;
    int ncol;
    float w[32], pad, side, minh, left;
    u8 at;
    bool lines, top;
    color grid;  // of the lines; 0: a soft one that suits the text
};

// several uses may share data
struct rpic {
    u8 *data;
    size_t n;
    char ext[8];
    float w, h;
    char *src, *alt;  // the file next to the document that it came from; what is to be seen; or NULL
};

// down: rows that it covers, 0: belongs to the cell above; a row on several pages has more than one entry for each
// cell; dy: this is the header row once more on another page, so much further down
struct rcell {
    int p0, p1, tbl, row, col, span;
    struct rect r;
    color shade;
    bool vjoin, more;  // more: goes on in the next row
    int down;
    float dy;
};

struct rundo {
    int at, nold, nnew;
    struct para **old;
    struct rpos c, a;
    u32 grp;
    struct rtable *tb;
    int ntb;
};

// a header or footer with everything that paragraphs can have, also {page} {pages} {title} {date}; pictures and so on
// are those of the document
struct rband {
    struct para **p;
    int np;
};
enum { BD_HEAD, BD_FOOT, BD_HEAD1, BD_FOOT1 };  // the last two for the first page when skip_first is set

struct rdoc {
    struct para **p;
    int np;
    struct rstyle st[48];
    int nst;
    char font[32][48];
    u8 ft[32];  // fnt_of() them
    int nfont;
    char **link;
    int nlink;
    struct rpic *pic;
    int npic;
    struct rtable *tb;
    int ntb;
    // ph 0: one endless page
    float pw, ph, ml, mr, mt, mb, gap;
    float tabs;  // from one tab to the next where a paragraph has no places of its own
    char head[200], foot[200], title[200], author[100];
    struct rband band[4];  // instead of head and foot
    float hy, fy;  // from the edge of the page to the header and the footer, 0: they are in the middle of the margin
    bool office;  // distances are those of other office programs, nothing is made smaller between the entries of a list
                  // or in cells
    bool larger;  // of the distances below and above the larger one counts, as in newer versions of Word; else both
    bool skip_first;
    u8 firm;    // 1 and 2: the text begins and ends where the margins say, whatever the header and footer need
    int lists;  // numbered lists, set by rd_number
    int lost;
    // the cursor, the other end of the selection, the look of the next letter
    struct rpos c, a;
    struct cattr type;
    bool typing;
    float want;
    bool reveal;
    double blink;
    int drag;
    struct rpos d0, d1;
    float rw, rh;
    struct rundo *u;
    int nu, at, saved;
    u32 grp, rev;
    int kind;
    double last;
    struct rcell *cell;
    int ncell, npages;
    int tpage;    // while a table is laid out: on the pages behind this one ...
    float thead;  // ... the top belongs to the header rows
    float height;
    color ink;
    bool stale, ro;
    // text boxes in Slides: width of a list level (0: 20), sizes that belong to the levels (half points), colour of the
    // bullets and links, nothing but one table
    float step;
    u16 lsize[9];
    color mark, lcol;
    bool only_table;
    bool even;  // lines are 1.2 times as high as their letters, whatever the font; more or less room is above them
};

// what a file contained that is not kept
enum { LOST_NOTES = 1, LOST_COMMENTS = 2, LOST_SHAPES = 4, LOST_CHANGES = 8, LOST_FIELDS = 16, LOST_COLUMNS = 32 };

struct rdoc *rd_new(void);  // one empty paragraph, A4
void rd_free(struct rdoc *d);
struct rdoc *rd_clone(const struct rdoc *d);  // without pictures and without the history
void rd_layout(struct rdoc *d);
int rd_font(struct rdoc *d, const char *name);  // number of a font name
int rd_family(const char *name);                // 0 sans, 1 serif, 2 mono
// how a font looks here: number of the entry in our table, its face F_*, the room of its lines above and below the base
// line
int fnt_of(const char *name);
int fnt_face(int fnt, int fl);
void fnt_rise(int fnt, float size, float *up, float *down);
struct ui;
struct rect;
struct image;
// drawings of Windows programs (meta.c); the size in points
bool meta_is(const void *data, size_t n);
struct image *meta_image(const void *data, size_t n, float *w, float *h);
u8 *meta_png(const void *data, size_t n, size_t *m, float *w, float *h);       // malloc'ed; NULL: it is none
bool meta_more(const void *data, size_t n, int *w, int *h, struct image **m);  // for image_more
const char *fnt_menu(struct ui *u, struct rect r, const char (*have)[48], int n,
    int now);                                  // the name when another one was chosen, else NULL
float pb_natural(const char *font, int kind);  // height of its lines, 1 = size of the letters; kind for unknown names
int rd_face(const struct rdoc *d, const struct cattr *a);  // F_*
int rd_link(struct rdoc *d, const char *url);              // from 1, 0 without room
// from 1, 0 when it is no picture; w 0: natural size
int rd_pic(struct rdoc *d, const void *data, size_t n, const char *ext, float w, float h);
struct para *rp_new(const struct rdoc *d, int style);  // building blocks for file formats
void rp_add(struct para *p, const char *s, int n, struct cattr a);
void rp_cut(struct para *p, int a, int b);  // removes the bytes a..b
struct para *rp_copy(const struct para *p);
void rp_free(struct para *p);
void rp_cell(struct para *p, const struct pattr *a);          // puts it into the table cell of a
void rd_push(struct rdoc *d, struct para *p);                 // at the end, without undo
struct rtable *rd_table(struct rdoc *d, u32 id);              // id 0: a new one
void tab_put(u16 *tab, float at, int how, int lead);          // how -1: takes away what is there
color rd_grid(const struct rdoc *d, const struct rtable *t);  // the colour of its lines
void rd_ready(struct rdoc *d);  // after loading: at least one paragraph, cursor at the start, nothing to undo
struct cattr rd_at(const struct rdoc *d, struct rpos q);  // look of the letter before the position
struct cattr rd_look(const struct rdoc *d);               // of the selection or the next letter
bool rd_some(const struct rdoc *d);                       // something is selected
char *rd_text(const struct rdoc *d, bool sel);            // plain text, malloc'ed
bool rd_dirty(const struct rdoc *d);

void rd_insert(struct rdoc *d, const char *s, int n);  // replaces the selection; line ends start paragraphs
void rd_delete(struct rdoc *d);                        // the selection
void rd_undo(struct rdoc *d, bool redo);

enum {
    RC_BOLD = 1,
    RC_ITALIC = 2,
    RC_UNDER = 4,
    RC_STRIKE = 8,
    RC_SUPER = 16,
    RC_SUB = 32,
    RC_FONT = 64,
    RC_SIZE = 128,
    RC_COLOR = 256,
    RC_HI = 512,
    RC_LINK = 1024,
    RC_CLEAR = 2048
};

void rd_chars(struct rdoc *d, int what, struct cattr v);  // for the C_ bits: v.fl says on or off

enum {
    RP_STYLE = 1,
    RP_ALIGN = 2,
    RP_LIST = 4,
    RP_INDENT = 8,
    RP_LINE = 16,
    RP_BEFORE = 32,
    RP_AFTER = 64,
    RP_BREAK = 128,
    RP_SHADE = 256,
    RP_CHECK = 512,
    RP_FIRST = 1024,
    RP_TABS = 2048,
    RP_FIX = 4096,
    RP_KEEP = 8192,
    RP_EDGE = 16384,
    RP_RIGHT = 32768,
    RP_LEFT = 65536  // the indent itself, not a step
};

void rd_paras(struct rdoc *d, int what, struct pattr v);  // for the paragraphs of the selection
void rd_style_from_here(struct rdoc *d);  // the style of this paragraph becomes what the paragraph looks like
void rd_insert_table(struct rdoc *d, int rows, int cols);

enum {
    RT_ROW_ABOVE,
    RT_ROW_BELOW,
    RT_COL_LEFT,
    RT_COL_RIGHT,
    RT_DEL_ROW,
    RT_DEL_COL,
    RT_DEL,
    RT_LINES,
    RT_SHADE,
    RT_HEAD,
    RT_JOIN,
    RT_LEFT,
    RT_CENTER,
    RT_RIGHT,
    RT_TOP,
    RT_MIDDLE,
    RT_BOTTOM,
    RT_FIT
};

void rd_table_do(struct rdoc *d, int what, color shade);
void rd_fit(struct rdoc *d, u32 id);  // columns as wide as their text wants, without undo
void rd_insert_pic(struct rdoc *d, int pic);
extern bool (*rd_paste_pic)(const char *path);  // what to do with a copied picture; true when it was used
void rd_insert_rule(struct rdoc *d);
bool rd_replace(struct rdoc *d, const char *with);  // the selection, keeping its look
// selects the next one; number of matches
int rd_find(struct rdoc *d, const char *q, int dir, bool cased, bool from_start);
void rd_select(struct rdoc *d, struct rpos a, struct rpos c);
int rd_words(const struct rdoc *d, bool sel, int *letters);
int rd_page_of(const struct rdoc *d, float y);
enum { CLIP_COPY, CLIP_CUT, CLIP_PASTE, CLIP_PASTE_PLAIN };
void rd_clip(struct rdoc *d, int what);
void rd_group(struct rdoc *d);  // following changes are undone together until the next one

// document point 0,0 at x,y; from..to = visible part in points; marks: selection
void rd_draw(struct canvas *c, struct rdoc *d, float x, float y, float zoom, float from, float to, bool marks);
// mouse and keys inside r; true when changed
bool rd_view(struct ui *u, struct rect r, struct rdoc *d, float x, float y, float zoom, bool focused);
struct rect rd_caret(struct rdoc *d);  // in points
struct rpos rd_hit(struct rdoc *d, float x, float y);
// the linked texts one after the other: starts with at = 0, returns the next at, 0 at the end
int rd_link_box(struct rdoc *d, int at, struct rect *r, const char **url);
const char *rd_link_at(struct rdoc *d, struct rpos q);

// docfmt.c
// docx odt rtf md html txt, by contents and name; 0 or -1
int doc_load(struct rdoc *d, const char *path, char *err, int n);
bool is_page(const char *s, size_t n);                             // starts like a web page
int doc_save(struct rdoc *d, const char *path, char *err, int n);  // docx md txt html pdf, by name
// lists.c
void rd_number(struct rdoc *d);  // called by rd_layout
struct rlist {  // a numbered list: marks and first numbers of its levels, the level it begins with, it belongs to
                // headings
    u8 mark[9], seen[9];
    u16 start[9];
    int first;
    bool head;
};
struct rlist *rd_lists(
    const struct rdoc *d);               // [1..d->lists]; one more for headings that have a number only in their style
int rd_head_list(const struct rdoc *d);  // the list that the headings are in, or 0
int rd_in_item(const struct rdoc *d, int i);      // a paragraph below a list entry: the level of the entry + 1
int list_kind(const struct pattr *a, bool head);  // NK_*, never NK_AUTO
int list_end(const struct pattr *a, bool head);
u8 list_mark(int kind, int end, int level, bool head);
void list_word(int kind, int n, char *o);
const char *list_sign(const struct pattr *a);
int list_sign_of(const char *s, int level);  // for pattr.mark; -1, -2: an empty or a ticked box
int list_parse(const char *s, int was, struct pattr *a);
const char *list_docx(int kind);
int list_docx_kind(const char *s);
void list_pptx(const struct pattr *a, char *o, int n);
u8 list_pptx_mark(const char *type, int level);
char list_letter(int kind);
int list_letter_kind(const char *s);

void doc_markdown(struct rdoc *d, const char *text);  // adds the text
struct zipf;
void doc_html_in(struct rdoc *d, const char *s, size_t n, struct zipf *z, const char *dir);  // adds a page of an e-book
// paragraphs from..to-1. src: XHTML, the name of the file of a picture; NULL: HTML with the pictures inside
void doc_html(struct rdoc *d, struct str *o, int from, int to, const char *(*src)(const struct rpic *k));
int doc_pdf(struct rdoc *d, const char *path);
struct pdf;
void doc_pages(struct rdoc *d, struct pdf *f);

void rd_bands_fit(struct rdoc *d);  // after loading: the text begins below the header and ends above the footer
struct rdoc *rd_band_doc(
    struct rdoc *d, int k, int page);  // BD_*, with the numbers of that page and laid out; for rd_band_end()
void rd_band_end(struct rdoc *b);
void rd_band_text(struct rdoc *d, int k, char o[200]);  // BD_* as a simple "left|centre|right"
void rd_band_drop(struct rdoc *d);                      // takes all of them away

// header and footer of a page whose corner is at x,y
void doc_band(struct canvas *c, struct rdoc *d, int page, float x, float y, float zoom, color ink);

// picmem.c: pictures are kept as the files they came in, pixels are made when they are drawn
struct image *pm_image(
    const u8 *data, size_t n, float w, float h);  // about so large on the screen; until another one is asked for
struct image *pm_form(
    const void *key, u64 form, struct image *(*make)(void *), void *arg);  // something made of it, kept too
void pm_draw(struct canvas *c, const u8 *data, size_t n, struct rect r, const float *crop, float al);
void pm_drop(const void *key);  // the file goes away
extern size_t pm_most;          // bytes that pixels may take

// rbar.c: buttons for a toolbar, shared by Writer, Sheets and Slides
// cuts a button from the left of b
// The ribbon: a row of tabs ("Home|Insert|…", *Table for a tab that comes and goes) and below it the groups of the open
// one. A double click on a tab folds it. Between rb_begin() and rb_end() come the parts; rb_name() ends a group.
struct ribbon {
    struct ui *u;
    struct rect in;
    float x, from;
};
bool rb_begin(struct ribbon *b, struct ui *u, struct rect *r, const char *tabs, int *tab);  // false: folded
struct rect rb_space(struct ribbon *b, float w);  // 58 high: two rows of tools
bool rb_big(struct ribbon *b, const char *icon, const char *label, const char *tip, int flags);  // B_ON, B_OFF
// up to three lines "icon:Words|…", ! before the words: not now, *: on; the number of the chosen one, else -1
int rb_lines(struct ribbon *b, float w, const char *items);
void rb_name(struct ribbon *b, const char *name);
void rb_end(struct ribbon *b);
// the groups Font and Paragraph for formatted text; true when something was used
bool rb_font(struct ribbon *b, struct rdoc *d);
bool rb_para(struct ribbon *b, struct rdoc *d, bool page);
// signs that no key has; the chosen one, else NULL
const char *sign_grid(struct ui *u, struct rect at, bool *open);
bool tool(struct ui *u, struct rect *b, const char *icon_name, const char *tip, bool on);
void tool_gap(struct ui *u, struct rect *b);
// true when a colour was chosen; none: name of the entry for 0
bool color_tool(struct ui *u, struct rect *b, const char *icon_name, const char *tip, const void *id, color now,
    const char *none, color *out);
void color_frame(struct ui *u);  // at the end of the frame function: the open palette
// the squares to choose the size of a new table; true once
bool table_grid(struct ui *u, struct rect at, bool *open, int *rows, int *cols);

// oxml.c: ZIP containers and XML
// name without prefix; at = name, value, name, value; text nodes have no name
struct xn {
    const char *name, *text;
    const char **at;
    int nat;
    struct xn *kid, *next, *up;
};

struct xml {
    char *b;
    struct arena *m;
    struct xn *root;
};

struct xml *xml_parse(const char *s, size_t n);  // keeps its own copy; NULL when nothing is in it
struct xml *xml_take(char *s, size_t n);         // the same with a malloc'ed text that belongs to it then; s[n] is 0
char *xml_decode(char *s);                       // &lt; and the like, in place
void xml_free(struct xml *x);
struct xn *xk(const struct xn *n, const char *path);   // first child: "pPr/ind"; NULL is allowed
struct xn *xnext(const struct xn *n);                  // the next one with the same name
const char *xa(const struct xn *n, const char *name);  // attribute, NULL when missing
double xnum(const struct xn *n, const char *name, double other);
void xtext(const struct xn *n, struct str *o);  // all text below
struct zipf;
struct zipf *zip_open(const void *data, size_t n);
char *zip_get(struct zipf *z, const char *name, size_t *n);  // malloc'ed, zero terminated, at most 256 MB
struct xml *zip_xml(struct zipf *z, const char *name);
const char *zip_name(struct zipf *z, int i);
void zip_close(struct zipf *z);
// a package that never was a file: the parts are made in memory (malloc'ed, they belong to it then), or by a function
// when somebody wants them
struct zipf *zip_made(void);
void zip_part(struct zipf *z, const char *name, char *data, size_t n);
void zip_lazy(struct zipf *z, const char *name, u8 *(*make)(void *arg, int i, size_t *n), void *arg, int i);
struct zipw;
struct zipw *zip_new(void);
void zip_put(struct zipw *w, const char *name, const void *data, size_t n, bool pack);
int zip_write(struct zipw *w, const char *path);  // frees w
char *zip_bytes(struct zipw *w, size_t *n);       // the same in memory
void xsafe(struct str *o, const char *s, int n);  // text for XML, without the control characters it does not allow
const char *rel_path(const char *dir, const char *target);  // "../charts/chart1.xml" seen from "xl/drawings"
// the relations of a part; where one leads to
struct xml *rels_for(struct zipf *z, const char *part);
const char *rel_of(const struct xml *rels, const char *id, const char *dir);
