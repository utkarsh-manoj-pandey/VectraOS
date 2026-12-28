// SPDX-License-Identifier: GPL-3.0-or-later
// Paints the pages of PDF files (pdfpaint.c), with raster.c (shapes), pdfcolor.c (colours) and pdfpic.c (pictures).
// A page is painted in bands of some rows, so that it never has to be in memory as a whole.
#pragma once
#include "pdffont.h"

// ---- what programs use
// ------------------------------------------------------------------------------------------------
struct prglyph {  // a letter on the page; all places in pixels
    const u32 *u;
    int nu;
    float x, y, dx, dy, ux, uy;  // where it stands, the way to the next one, the way up (as long as the font is large)
    struct pfont *font;
    u32 rgb, code;
    int mode;    // as in the file: 0 filled, 3 invisible ...
    int op, at;  // for editors: which command of the page (-1: inside of something else), which letter in it
    float size;
    // as it stands in the file, 1 = size of the font: the way to the next letter, what of it is extra room, extra room
    // for a space
    float adv, gap, word;
    const u8 *raw;  // the bytes in the file, only valid during the call
    int nraw;
};
struct prpic {  // a picture on the page
    const struct obj *o, *res;
    int num;
    const float *m;  // unit square -> pixels
    float box[4];    // what can be seen of it, in pixels
    bool cut, hard;  // only a part of it is seen; mixed with what lies below
    bool mask;       // one colour through holes
    u32 rgb;
    float fa;
};
struct pen;
struct prshape {            // a path that is painted
    const struct ppath *p;  // NULL: colours that run into each other, everywhere in the box
    const float *m;         // its units -> pixels
    float box[4];           // what can be seen of it, in pixels
    bool fill, stroke, eo;
    bool cut, hard, odd;  // hard: with patterns, masks or mixed colours; odd: what cuts it off is no upright box
    u32 rgb, srgb;
    float fa, sa;  // 1: opaque
    const struct pen *pen;
};
struct prhook {
    void *arg;
    void (*glyph)(void *arg, const struct prglyph *g);
    bool (*picture)(void *arg, const struct prpic *p);  // true: it is not painted
    bool (*shape)(void *arg, const struct prshape *s);  // the same
    void (*op)(
        void *arg, int op, const char *key, const struct obj *v, int n, i64 from, i64 to);  // commands of the page
    void *garg;  // for glyph, when it is not the same
};

// annotations too; paint nothing; as on paper; no form fields; no letters; no shapes; nothing below what is painted; of
// the annotations only those that belong to the text
enum {
    PR_NOTES = 1,
    PR_BLANK = 2,
    PR_PRINT = 4,
    PR_NOFORMS = 8,
    PR_NOTEXT = 16,
    PR_NOSHAPES = 32,
    PR_CLEAR = 64,
    PR_FEW = 128
};

struct prjob *pr_begin(struct pdfin *d, int page, double scale, int turn, unsigned what, const struct prhook *hook);
int pr_w(const struct prjob *j);
int pr_h(const struct prjob *j);
void pr_rows(struct prjob *j, int y, int rows, u32 *px, int stride);  // y may only grow; white where nothing is
void pr_end(struct prjob *j);
void pr_matrix(const struct prjob *j, float *m);  // page -> pixels
void pr_only(struct prjob *j, int x0, int x1);    // the other columns are not wanted; rows are x1 - x0 pixels wide then
bool pr_box(const struct ppath *p, const float *m, float *b);  // an upright box and nothing else
struct flow *pr_contents(
    struct pdfin *d, const struct obj *page);  // the commands of a page, all parts one after the other

// ---- shapes
// ---------------------------------------------------------------------------------------------------------------
struct edge {
    float x0, y0, x1, y1;
};
struct shape {
    struct edge *e;
    int n, c;
    float x0, y0, x1, y1;  // bounds
    float top, bot;        // rows that are wanted
    float *acc, *pt;
    u8 *cov, *pk;
    int ca, cc, np, cp;
};
struct pen {
    float w, miter, dash[16], phase;
    int nd, cap, join;
};
typedef void (*spanfn)(void *arg, int y, int x0, int x1, const u8 *cov);

void sh_reset(struct shape *s, float top, float bot);
void sh_free(struct shape *s);
void sh_edge(struct shape *s, float x0, float y0, float x1, float y1);
void sh_path(struct shape *s, const struct ppath *p, const float *m);  // to be filled
void sh_stroke(struct shape *s, const struct ppath *p, const float *m, const struct pen *pen);
bool sh_boxes(struct shape *s, const struct ppath *p, const float *m);  // upright boxes only: on whole pixels
void sh_scan(struct shape *s, int x0, int y0, int x1, int y1, bool eo, spanfn fn, void *arg);

static inline void mat_mul(float *o, const float *a, const float *b) {  // first a, then b
    float r[6] = { a[0] * b[0] + a[1] * b[2], a[0] * b[1] + a[1] * b[3], a[2] * b[0] + a[3] * b[2],
        a[2] * b[1] + a[3] * b[3], a[4] * b[0] + a[5] * b[2] + b[4], a[4] * b[1] + a[5] * b[3] + b[5] };
    memcpy(o, r, sizeof(r));
}
static inline bool mat_inv(float *o, const float *m) {
    double d = (double)m[0] * m[3] - (double)m[1] * m[2];
    if (!(fabs(d) > 1e-20)) return false;
    float r[6] = { m[3] / d, -m[1] / d, -m[2] / d, m[0] / d, ((double)m[2] * m[5] - (double)m[3] * m[4]) / d,
        ((double)m[1] * m[4] - (double)m[0] * m[5]) / d };
    memcpy(o, r, sizeof(r));
    return true;
}
static inline void mat_pt(const float *m, float x, float y, float *ox, float *oy) {
    *ox = m[0] * x + m[2] * y + m[4], *oy = m[1] * x + m[3] * y + m[5];
}
static inline float mat_scale(const float *m) { return sqrtf(fabsf(m[0] * m[3] - m[1] * m[2])); }
void mat_box(const float *m, const float *b, float *o);  // the upright box around a turned one

// ---- colours
// ---------------------------------------------------------------------------------------------------------------
enum { FN_IN = 8, FN_OUT = 32 };
struct func {
    int type, m, n;
    float dom[2 * FN_IN], rng[2 * FN_OUT], enc[2 * FN_IN], dec[2 * FN_OUT];
    bool ranged;
    int size[FN_IN], bps;
    u8 *data;
    size_t len;
    float c0[FN_OUT], c1[FN_OUT], ex;
    int k;
    struct func **sub;
    float *bounds, *enc3;
    struct psop *code;
    int ncode;
};
struct func *fn_load(struct pdfin *d, struct mem *m, const struct obj *o, int deep);  // NULL: cannot be used
void fn_eval(const struct func *f, const float *in, float *out);

enum {
    CS_GRAY,
    CS_RGB,
    CS_CMYK,
    CS_LAB,
    CS_CAL,
    CS_INDEX,
    CS_TINT,
    CS_PATTERN
};  // CAL: gray or colours of a certain screen
struct cspace {
    u8 kind;
    int n;
    struct cspace *base;
    struct func *fn;
    u8 *pal;  // index: red, green, blue
    int hi;
    float white[3], range[4], gamma[3], xyz[9];
    bool none, all;
    const void *key;
    struct cspace *next;
};
struct cspace *cs_load(
    struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *o, const struct obj *res, int deep);
u32 cs_rgb(const struct cspace *cs, const float *v);
void cs_first(const struct cspace *cs, float *v);
struct cspace *cs_plain(int n);  // gray, RGB or CMYK
u32 cmyk_rgb(float c, float m, float y, float k);

struct shade {
    int type, nfn;
    struct cspace *cs;
    struct func *fn[FN_OUT];
    float box[4], c[6], dom[4], m[6], inv[6];
    bool boxed, back, ex0, ex1, bad;
    u32 bg, lut[256];
    const struct obj *o;
};
bool shade_load(
    struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *o, const struct obj *res, struct shade *s);
void shade_row(const struct shade *s, const float *inv, int x, int y, int n, u32 *out);  // premultiplied, 0: nothing
void shade_mesh(struct pdfin *d, const struct shade *s, const float *m, u32 *px, int x0, int y0, int w, int h);

// ---- pictures
// ----------------------------------------------------------------------------------------------------------------
struct source {   // gives a picture row by row, 8 bits for every colour
    int w, h, n;  // n: 1 gray or a mask, 3, 4 printers' colours
    bool alpha;   // n is 4: red, green, blue (times alpha), alpha
    bool (*row)(struct source *s, u8 *out);
    void (*close)(struct source *s);
};
struct source *src_open(struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *o,
    const struct obj *res, int small, bool mask);
void src_close(struct source *s);
bool pic_size(struct pdfin *d, const struct obj *o, int *w, int *h);

struct pcursor {  // a picture at its place on the page, one row of pixels after the other
    struct pcursor *next;
    int num;
    float m[6];
    bool mask;
    int x0, y0, x1, y1, n;  // the pixels it touches
    bool alpha, turned, done;
    // the way from the rows of the file to those of the page
    struct source *s;
    double fx, fy, sw, sh;  // where it starts, how much of the file one pixel is
    bool flip, soft;        // mirrored; soft: colours between the pixels of the file are mixed
    int at;                 // row of the file that lies in now
    u8 *line;
    u16 *now, *was;
    float *sum;
    struct cspan {
        int a, b;
        u16 wa, wb;
    } *col;
    float *norm;
    // turned pictures as a whole
    u8 *px;
    int pw, ph;
    float inv[6];
};
// NULL: cannot be shown. num: 0 when it is written into the page
struct pcursor *pic_open(struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *res,
    const struct obj *o, int num, const float *mat, bool mask);
bool pic_row(struct pcursor *c, int y, u8 *out);                // n bytes for each pixel from x0 to x1
void pic_done(struct pdfin *d, struct pcursor *c, int bottom);  // bottom: the first row that was not painted yet

// decoders (fax.c, jbig2.c, jpx.c); NULL when the data cannot be read
struct source *fax_open(
    struct pdfin *d, struct flow *f, const struct obj *parms, int h);  // black is 0, unless the file says so
struct source *jbig2_open(struct pdfin *d, const u8 *b, size_t n, const struct obj *parms);  // black is 0
// what: 0 the colours of the picture itself, 1 the file says what they are, 2 one number that stands for a colour.
// alpha: the opacity of the row that was read last, when the picture has it
struct source *jpx_open(struct pdfin *d, const u8 *b, size_t n, int small, int what, const u8 **alpha);
size_t fax_bitmap(const u8 *p, size_t n, u8 *out, int w, int h, int stride);

void pd_cursors_free(struct pdfin *d);

// ---- between the files
// ----------------------------------------------------------------------------------------------------------
struct layer {
    u32 *px;  // premultiplied
    int x0, y0, w, h;
    struct layer *under;
    bool alone, solid;  // isolated; the paper itself
};
