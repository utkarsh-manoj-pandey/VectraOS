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

// align: A_LEFT.., A_JUSTIFY; shade: background of the paragraph or cell
struct pattr {
    u8 style, align, list, level, checked, page_break, rule, head;
    float left, first, right, before, after, line;
    color shade;
    u32 tbl;
    u16 row, col, span, vjoin;
};

enum { A_JUSTIFY = 3 };

// bytes a..b; gap = added to every space of a justified line
struct rline {
    int a, b;
    float x, y, w, h, asc, gap;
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
    int num;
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

// pad: space above and below the text of a cell; minh: least height of a row (in Slides "before" of the first paragraph
// goes first); top: texts are not centred
struct rtable {
    u32 id;
    int ncol;
    float w[32], pad, minh;
    bool lines, top;
};

// several uses may share im and data
struct rpic {
    struct image *im;
    u8 *data;
    size_t n;
    char ext[8];
    float w, h;
};

struct rcell {
    int p0, p1, tbl, row, col, span;
    struct rect r;
    color shade;
    bool vjoin;
};

struct rundo {
    int at, nold, nnew;
    struct para **old;
    struct rpos c, a;
    u32 grp;
    struct rtable *tb;
    int ntb;
};

struct rdoc {
    struct para **p;
    int np;
    struct rstyle st[48];
    int nst;
    char font[32][48];
    int nfont;
    char **link;
    int nlink;
    struct rpic *pic;
    int npic;
    struct rtable *tb;
    int ntb;
    // ph 0: one endless page
    float pw, ph, ml, mr, mt, mb, gap;
    char head[200], foot[200], title[200], author[100];
    bool skip_first;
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
    float height;
    color ink;
    bool stale, ro;
    // text boxes in Slides: width of a list level (0: 20), sizes that belong to the levels (half points), colour of the
    // bullets and links, nothing but one table
    float step;
    u16 lsize[9];
    color mark, lcol;
    bool only_table;
};

// what a file contained that is not kept
enum { LOST_NOTES = 1, LOST_COMMENTS = 2, LOST_SHAPES = 4, LOST_CHANGES = 8, LOST_FIELDS = 16, LOST_COLUMNS = 32 };

struct rdoc *rd_new(void);  // one empty paragraph, A4
void rd_free(struct rdoc *d);
struct rdoc *rd_clone(const struct rdoc *d);  // without pictures and without the history
void rd_layout(struct rdoc *d);
int rd_font(struct rdoc *d, const char *name);             // number of a font name
int rd_family(const char *name);                           // 0 sans, 1 serif, 2 mono
int rd_face(const struct rdoc *d, const struct cattr *a);  // F_*
int rd_link(struct rdoc *d, const char *url);              // from 1, 0 without room
// from 1, 0 when it is no picture; w 0: natural size
int rd_pic(struct rdoc *d, const void *data, size_t n, const char *ext, float w, float h);
struct para *rp_new(const struct rdoc *d, int style);  // building blocks for file formats
void rp_add(struct para *p, const char *s, int n, struct cattr a);
void rp_cut(struct para *p, int a, int b);  // removes the bytes a..b
struct para *rp_copy(const struct para *p);
void rp_free(struct para *p);
void rd_push(struct rdoc *d, struct para *p);     // at the end, without undo
struct rtable *rd_table(struct rdoc *d, u32 id);  // id 0: a new one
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
    RP_FIRST = 1024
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
    RT_JOIN
};

void rd_table_do(struct rdoc *d, int what, color shade);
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
int doc_save(struct rdoc *d, const char *path, char *err, int n);  // docx md txt html pdf, by name
void doc_markdown(struct rdoc *d, const char *text);               // adds the text
int doc_pdf(struct rdoc *d, const char *path);
struct pdf;
void doc_pages(struct rdoc *d, struct pdf *f);

// header and footer of a page whose corner is at x,y
void doc_band(struct canvas *c, struct rdoc *d, int page, float x, float y, float zoom);

// rbar.c: buttons for a toolbar, shared by Writer, Sheets and Slides
// cuts a button from the left of b
bool tool(struct ui *u, struct rect *b, const char *icon_name, const char *tip, bool on);
void tool_gap(struct ui *u, struct rect *b);
// true when a colour was chosen; none: name of the entry for 0
bool color_tool(struct ui *u, struct rect *b, const char *icon_name, const char *tip, const void *id, color now,
    const char *none, color *out);
void color_frame(struct ui *u);  // at the end of the frame function: the open palette
// font, size, look, alignment, lists; true when something was changed
bool rich_tools(struct ui *u, struct rect *b, struct rdoc *d, bool page);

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
