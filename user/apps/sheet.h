// SPDX-License-Identifier: GPL-3.0-or-later
// The engine of Sheets: a book of tables with formulas.
//   formula.c    reading and computing formulas, all functions
//   numfmt.c     number formats ("#,##0.00", "d mmm yyyy") and what typed text means
//   book.c       cells, rows, undo, sorting, filling, inserting
//   sheetfmt.c   xlsx, csv, pdf; odsout.c: ods
//   chart.c      charts
//
// Rows and tables are shared between the undo history and the open book: whoever changes one gets a copy first
// (own_ws(), own_row()). Formulas are computed when their value is wanted, never in advance. Every change raises
// book.gen, and results of an older gen count as unknown, so there is no list of what depends on what that could be
// wrong.
#pragma once
#include "rich.h"

enum { MAXROW = 1048576, MAXCOL = 16384 };

// a text that several cells may share
struct sstr {
    int ref, n;
    char s[];
};

// what a cell or a result is; FORM only in cells, RANGE and ARRAY only while computing
enum { V_NONE, V_NUM, V_TEXT, V_BOOL, V_ERR, V_FORM, V_RANGE, V_ARRAY };
enum { E_NULL = 1, E_DIV, E_VALUE, E_REF, E_NAME, E_NUM, E_NA, E_CIRC };

// both ends belong to it
struct area {
    int r0, c0, r1, c1;
};

struct varr;

// BOOL: n is 0 or 1; ERR: n is the number of the error
struct val {
    u8 t;
    union {
        struct {
            double n;
            const char *s;
        };
        struct {
            int sh;
            struct area g;
        };
        struct varr *a;
    };
};

struct varr {
    int rows, cols;
    struct val v[];
};

// src without "="
struct formula {
    int ref;
    u32 gen;
    u8 state, t;
    double n;
    struct sstr *s;
    struct fnode *ast;
    char *pool;
    int root;
    char src[];
};

struct wcell {
    u16 col, xf;
    u8 t;
    union {
        double n;
        struct sstr *s;
        struct formula *f;
    };
};

// h 0: as high as the text needs
struct wrow {
    int ref, n, cap;
    float h;
    u16 xf;
    bool hidden, filtered;
    struct wcell c[];
};

// w 0: the usual width
struct wcol {
    float w;
    u16 xf;
    bool hidden;
};

// where the text of a cell is
enum { CA_AUTO, CA_LEFT, CA_CENTER, CA_RIGHT };
enum { CV_BOTTOM, CV_MIDDLE, CV_TOP };
enum { BD_TOP, BD_RIGHT, BD_BOTTOM, BD_LEFT };  // border kinds: 0 none, 1 thin, 2 thick, 3 dashed, 4 double

// a look of cells; size in half points, fl: C_BOLD …, colours 0 = usual
struct xf {
    color col, bg, bc;
    u16 fmt;
    u8 size, font, fl, align, valign, wrap, indent, b[4], pad;
};

enum { CH_COLUMN, CH_BAR, CH_LINE, CH_AREA, CH_PIE, CH_DONUT, CH_SCATTER, NCHART };

struct cref {  // cells of a table; sh < 0: none
    int sh;
    struct area g;
};

enum { CR_NAME, CR_VAL, CR_X };

struct cser {  // one series: where its name, its values and (points only) its places on the x axis are
    struct cref at[3];
    char name[60];  // when it is not in a cell
};

struct cset {  // series that do not lie side by side; copies of a chart share it: own_set() before a change
    int ref, n;
    struct cref cat;
    struct cser s[];
};

// ink: the text on a slide, 0: as the slide has it; own: colours of its own, own[0] = 0: the palette; data: with
// headings, set: used instead when it is there; lined: these series are lines in a chart of columns or areas;
// sh: its table; x, y: from the corner of the table
struct chart {
    int ref;
    u8 kind;
    bool stacked, by_row, head_row, head_col, legend, labels, smooth;
    int sh;
    struct area data;
    struct cset *set;
    u32 lined;
    char title[120], xt[80], yt[80];
    float x, y, w, h;
    int palette;
    color own[8], ink;
};

enum { CF_GREATER, CF_LESS, CF_BETWEEN, CF_EQUAL, CF_TEXT, CF_DOUBLE, CF_TOP, CF_SCALE, CF_BARS, NCF };

// a look that depends on the value
struct cond {
    struct area g;
    u8 kind;
    double a, b;
    char text[60];
    color col, bg;
};

// hide: the values that are not shown, separated by \n
struct filt {
    int col;
    bool blank;
    char *hide;
};

// how a table goes on paper. fit 1: as wide as the page, 2: all of it on one page; turn 1: upright, 2: on its side, 0:
// what suits; paper: number in PAPERS; lines: with lines between the cells; mid: in the middle of the page; zoom: per
// cent, 0: what suits; margins in points, all 0: half an inch
struct wpage {
    u8 fit, turn, paper;
    bool lines, mid;
    u16 zoom;
    float ml, mr, mt, mb;
};
struct paper {
    char name[12];
    float w, h;
    int no;  // in xlsx files
};
extern const struct paper PAPERS[5];

struct ws {
    int ref;
    char name[64];
    color tab;
    struct wrow **row;
    int nrow, crow, maxc;
    struct wcol *col;
    int ncol;
    struct area *join;
    int njoin;
    struct chart **ch;
    int nch;
    struct cond *cf;
    int ncf;
    struct area filter;
    struct filt *flt;
    int nflt;
    bool filtering, nolines, hidden;
    // usual width and height in points; frozen rows and columns; the cursor and the other end of the selection, the
    // scroll position
    float dw, dh, zoom;
    int fr, fc;
    int cr, cc, ar, ac;
    float sx, sy;
    struct wpage pg;
};

// a name for a range or a formula
struct bname {
    char name[64];
    struct formula *f;
};

#define BSTATE        \
    struct ws **s;    \
    int ns, cur;      \
    struct bname *nm; \
    int nnm;          \
    u32 id;

struct bstate {
    BSTATE
};

// the open state, then the history, then what all states share
struct book {
    BSTATE struct bstate *u;
    int nu, at;
    u32 saved, gen, ids;
    struct xf *xf;
    int nxf;
    char **fmt;
    int nfmt;
    char font[16][48];
    u8 ft[16];  // fnt_of() them
    int nfont;
    int lost;
};

// what a file contained that is not kept
enum {
    SL_NOTES = 1,
    SL_PICTURES = 2,
    SL_RULES = 4,
    SL_PIVOT = 8,
    SL_MACROS = 16,
    SL_CHARTS = 32,
    SL_LISTS = 64,
    SL_LINKS = 128,
    SL_FORMULAS = 256
};

// ---- values -------------------------------------------------------------------------------------
struct sstr *ss_new(const char *s, int n);
void ss_free(struct sstr *s);
struct formula *fm_new(const char *src);
void fm_free(struct formula *f);
struct val bk_val(struct book *b, int sh, int r, int c);  // the text stays valid until the next change
struct val bk_try(struct book *b, int sh, int r, int c, const char *formula);  // what a formula would give there
struct val fm_last(const struct formula *f);                                   // the result it had last
const char *err_name(int e);
int cmp_vals(const struct val *a, const struct val *b);  // numbers, then texts, then FALSE and TRUE, errors last
int cmp_text(const char *a, const char *b);              // capitals do not matter
u32 lower_cp(u32 c);
bool has_text(const char *s, const char *q);  // contains, capitals do not matter

// the list, NULL after the last one
struct func {
    const char *name, *args, *spec;
    int min, max;
    const char *about;
};

const struct func *func_at(int i);
const struct func *func_find(const char *name, int n);
bool func_new(const struct func *f);            // xlsx files write _xlfn. before its name
bool fm_ok(const char *src, char *err, int n);  // can it be read?
bool fm_known(const char *src);                 // and do we have all its functions?

// ---- references ---------------------------------------------------------------------------------
enum { TK_END, TK_NUM, TK_STR, TK_NAME, TK_FUNC, TK_REF, TK_OP, TK_ERR, TK_BAD };

// a..b = place in the text; sha, shn: name of the table before "!"; abs: 1 row0, 2 col0, 4 row1, 8 col1; whole columns:
// r0 0, r1 MAXROW - 1
struct tok {
    int t, a, b, sha, shn, op;
    double n;
    struct area g;
    u8 abs;
    bool range;
};

int fm_tok(const char *s, int at, struct tok *t);  // the next word; returns where it ends

// here: the formula stands in `sheet` itself, so references without a name mean it
struct shift {
    int kind;
    const char *sheet, *to;
    bool here;
    int dr, dc, at, n;
    struct area g;
};

bool span_shift(int *a, int *b, int at, int n, int lim);  // the same for one span; false: it is gone
// copied by dr, dc; rows/columns inserted (n > 0) or removed (n < 0) at `at`; g moved by dr, dc to table `to`; table
// renamed to `to`
enum { SH_COPY, SH_ROWS, SH_COLS, SH_MOVE, SH_NAME };
char *fm_shift(const char *src, const struct shift *s);  // malloc'ed, NULL when nothing changes
int col_name(char *o, int c);                            // "AB"; returns the length
const char *area_name(struct area g);                    // "B2:C5", rotating static buffer
bool area_parse(const char *s, struct area *g);
void put_sheet(struct str *o, const char *name);  // with quotes where they are needed, and "!"

// ---- number formats -----------------------------------------------------------------------------
// text of a value; col: what the format says, else unchanged
int fmt_val(char *o, int size, const struct val *v, const char *code, color *col);
int fmt_general(char *o, int size, double v, int digits);
bool fmt_date(const char *code);         // shows a day or a time
const char *fmt_builtin(int i);          // the numbers that Excel gives to usual formats; NULL
double round_dec(double x, int digits);  // half away from zero, as on paper: 1.005 gives 1.01
// what somebody has typed: number, date, share, TRUE, text; fmt: the format that goes with it or NULL
struct val typed(const char *s, const char **fmt);
bool num_parse(const char *s, double *d, const char **fmt);
const char *fmt_exact(
    const char *s);  // the format that shows this number with just the decimals it has here; NULL: the usual one
int decimal_vote(const char *s, int n);  // what the text says: -1 the dot is the decimal sign, 1 the comma, 0 nothing
// days since 1899-12-30; wd 0 = Sunday
double day_num(int y, int m, int d);
void day_split(double n, int *y, int *m, int *d, int *wd);
extern bool month_first;        // 12/24/2026
extern int comma_decimal;       // 1: 1,500 is one and a half; 2: and 1.500 is a thousand five hundred
const char *num_str(double v);  // the shortest text that gives the same number again, static buffer

// ---- the book -----------------------------------------------------------------------------------
struct book *bk_new(void);  // one empty table
void bk_free(struct book *b);
void bk_begin(struct book *b);  // before every change that can be undone
void bk_touch(struct book *b);  // values have changed
bool bk_undo(struct book *b, bool redo);
bool bk_dirty(const struct book *b);
void bk_ready(struct book *b);  // after loading: nothing to undo
void ws_free(struct ws *w);
struct ws *ws_new(struct book *b, const char *name, int at);  // in the open state; name NULL: "Sheet 2"
struct ws *own_ws(struct book *b, int sh);
struct wrow *own_row(struct ws *w, int r);
void ws_drop(struct book *b, int sh);
void ws_copy(struct book *b, int sh);
void ws_name(struct book *b, int sh, const char *name);
void ws_move(struct book *b, int from, int to);
int ws_find(const struct book *b, const char *name, int n);
const struct wcell *cell_at(const struct ws *w, int r, int c);
struct wcell *cell_own(struct ws *w, int r, int c);
// keep the look
void cell_set(struct ws *w, int r, int c, struct val v);
void cell_formula(struct ws *w, int r, int c, const char *src);
void cell_type(struct book *b, int sh, int r, int c, const char *text);  // as if typed: "=A1*2", "12 %", "'007"
char *cell_source(struct book *b, int sh, int r, int c);                 // what the input line shows, malloc'ed
// what the table shows
int cell_text(struct book *b, int sh, int r, int c, char *o, int size, color *col, struct val *v);
bool bk_name(struct book *b, const char *name, const char *src);  // src NULL: forget it; false: no possible name
int xf_at(const struct ws *w, int r, int c);                      // of the cell, else its row, else its column
int xf_id(struct book *b, struct xf x);
int fmt_id(struct book *b, const char *code);
int bk_font(struct book *b, const char *name);

enum {
    XF_FL = 1,
    XF_COL = 2,
    XF_BG = 4,
    XF_FMT = 8,
    XF_SIZE = 16,
    XF_FONT = 32,
    XF_ALIGN = 64,
    XF_VALIGN = 128,
    XF_WRAP = 256,
    XF_INDENT = 512,
    XF_BORDER = 1024,
    XF_ALL = 2048
};

// XF_FL: x.fl = new state of the C_ bits in `flags`; XF_BORDER: flags = enum below
void area_look(struct book *b, int sh, struct area g, int what, struct xf x, int flags);
enum { BO_NONE, BO_ALL, BO_OUTER, BO_INNER, BO_TOP, BO_BOTTOM, BO_LEFT, BO_RIGHT, BO_BOTTOM2 };
void area_clear(struct book *b, int sh, struct area g, bool look);  // contents, and the look
struct area area_used(const struct ws *w);                          // r1, c1 = -1 for an empty table
struct area area_clip(const struct ws *w, struct area g);           // without the empty end
const struct area *join_at(const struct ws *w, int r, int c);       // joined cells
void area_join(struct book *b, int sh, struct area g, bool on);
// while a file is read, cell after cell: "centred across cells" becomes joined cells; r -1: the end
struct across {
    int r, c0, c1;
    bool on;
};
void across_in(struct ws *w, struct across *g, int r, int c, bool on, bool text);
// n < 0 removes
void rows_insert(struct book *b, int sh, int at, int n);
void cols_insert(struct book *b, int sh, int at, int n);
// continues numbers, days, texts with numbers, formulas
void area_fill(struct book *b, int sh, struct area from, struct area to);
// false: joined cells are in the way
bool area_sort(struct book *b, int sh, struct area g, bool head, const int *by, const bool *down, int nby);
enum { PA_ALL, PA_VALUES, PA_LOOK, PA_TURN };
// from: also an older state of a table of this book
void area_paste(struct book *b, int sh, int r, int c, const struct ws *from, struct area g, int what);
// cut and paste: everything that points to it follows
void area_carry(struct book *b, int sh, int r, int c, int fsh, struct area g);
bool filter_hides(const struct filt *f, const char *text);
void filter_run(struct book *b, int sh);  // which rows the filter hides
// with the looks that depend on the value
struct xf cond_xf(struct book *b, int sh, int r, int c, const struct val *v, struct xf x, float *bar, color *barcol);

// ---- files and pictures -------------------------------------------------------------------------
int book_load(struct book *b, const char *path, char *err, int n);  // xlsx, ods, csv, tsv
char *book_bytes(struct book *b, size_t *n);                        // an xlsx file in memory
int book_save(struct book *b, const char *path, char *err, int n);  // xlsx, ods, csv, tsv, pdf
// sep 0: found out
int csv_read(struct book *b, int sh, int r, int c, const char *s, size_t n, char sep, struct area *g);
// shown: as the table shows it, else plain numbers
void csv_write(struct book *b, int sh, struct area g, char sep, struct str *o, bool shown);
int book_pdf(struct book *b, const char *path);                  // all tables, on A4 pages
struct chart *chart_new(struct book *b, int sh, struct area g);  // guesses what the range contains
struct chart *chart_copy(const struct chart *k);
void chart_drop(struct chart *k);
struct cset *cset_new(int n);
struct cset *own_set(struct chart *k);
void cset_drop(struct cset *s);
struct cref *cset_ref(struct cset *s, int i);  // all its places one after the other, then NULL
// what is drawn, for both ways: the series (free them) and the cells with the categories
int chart_parts(struct book *b, const struct chart *k, struct cser **s, struct cref *cat);
void chart_name(struct book *b, const struct cser *s, int i, char o[60]);
void chart_fit(struct book *b, struct chart *k);  // a set whose cells lie side by side becomes one area
bool ref_area(struct book *b, const char *s, int *sh,
    struct area *g);  // "Table1!$A$1:$B$5" and nothing else; sh stays when there is no name
bool chart_areas(struct book *b, struct chart *k, int sh, const char *list);       // "A1:A9, D1:E9"
void chart_where(struct book *b, const struct chart *k, int here, struct str *o);  // the same in words
void chart_colours(struct chart *k, const color *c);  // of the first 8 series, 0 = not said
// on a coloured background
void chart_draw_on(
    struct canvas *c, struct book *b, const struct chart *k, struct rect r, float z, color paper, color ink);
// the part "chart1.xml" of an Office file; ink: text on a transparent background, 0: a white card; tail: before the end
void chart_xml(struct str *o, struct book *b, const struct chart *k, color ink, const char *tail);
// from the values that the part itself contains, which go into the first table of b; NULL: another kind of chart
struct chart *chart_read(const char *xml, size_t n, struct book *b);
// z: size of one point
void chart_draw(struct canvas *c, struct book *b, const struct chart *k, struct rect r, float z, bool dark);
// what is under the pointer
bool chart_tip(struct book *b, const struct chart *k, struct rect r, float z, float mx, float my, char *o, int size,
    struct rect *mark);

// sheetview.c: where rows and columns are, in points, and how cells look
// before the next ones; dirty: after changing a width or height without bk_begin()
void pos_ready(struct book *b, int sh);
void pos_dirty(void);
double row_y(int r);
double col_x(int c);
int row_at(double y);
int col_at(double x);
// that the contents need
float text_height(struct book *b, int sh, int r);
float text_width(struct book *b, int sh, int c);
int cell_face(const struct book *b, const struct xf *x, float *size);  // F_*; size in points
enum { CD_PAPER = 1, CD_LINES = 2 };  // on paper: no lines between the cells, or with them
// x, y: corner of the table; er, ec: the cell that is being edited, -1
void cells_draw(
    struct canvas *c, struct book *b, int sh, struct area g, double x, double y, float z, int flags, int er, int ec);
struct area join_or(const struct ws *w, int r, int c);  // the joined cells or the cell itself
enum { NPALETTE = 5 };
extern const color chart_colors[NPALETTE][8];
u32 upper_cp(u32 c);  // the capital letter
