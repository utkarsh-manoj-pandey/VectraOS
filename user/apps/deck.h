// SPDX-License-Identifier: GPL-3.0-or-later
// Presentations: slides with objects, designs with layouts, undo and drawing. All lengths are points; a slide is 960 x
// 540 of them.
//
// Slides and objects are counted. The history keeps whole states, which share everything that did not change:
// own_slide() and own_obj() make a copy when somebody else still needs the old one.
#pragma once
#include "rich.h"
#include "sheet.h"

enum {
    SH_RECT,
    SH_ROUND,
    SH_ELLIPSE,
    SH_TRIANGLE,
    SH_RTRI,
    SH_DIAMOND,
    SH_PARA,
    SH_TRAP,
    SH_PENTAGON,
    SH_HEXAGON,
    SH_OCTAGON,
    SH_PLUS,
    SH_STAR4,
    SH_STAR5,
    SH_STAR8,
    SH_HEART,
    SH_BOLT,
    SH_MOON,
    SH_CLOUD,
    SH_DROP,
    SH_RIGHT,
    SH_LEFT,
    SH_UP,
    SH_DOWN,
    SH_BOTH,
    SH_CHEVRON,
    SH_HOME,
    SH_BUBBLE,
    SH_OBUBBLE,
    SH_CAN,
    SH_CUBE,
    SH_DONUT,
    SH_PIE,
    SH_ARC,
    SH_BLOCKARC,
    SH_FRAME,
    SH_FOLD,
    SH_WAVE,
    SH_ROUND2,
    SH_PATH,
    NSHAPE
};

// a: the usual adjustments
struct shape {
    const char *name, *preset;
    float a[3];
};

extern const struct shape SHAPES[NSHAPE];
enum { OB_BOX, OB_LINE, OB_PIC, OB_CHART, OB_TABLE };  // a shape with text, a line, …
enum { LN_LINE, LN_ELBOW, LN_CURVE };
enum { AH_NONE, AH_ARROW, AH_OPEN, AH_DOT, AH_DIAMOND, NAH };
enum { DA_SOLID, DA_DASH, DA_DOT, DA_DASHDOT, NDA };
enum { RO_NONE, RO_TITLE, RO_SUB, RO_BODY, RO_PIC, RO_NUM, RO_FOOT };  // what a place in a layout is for
enum { FIT_NONE, FIT_SHRINK, FIT_GROW };
enum { VA_T, VA_M, VA_B };

struct pict {
    int ref, w, h;
    u8 *data;
    size_t n;
    char ext[8];
};

// M L C Z with places from 0 to 1 in the box
struct gpath {
    int ref, n, nc;
    char *op;
    float *xy;
};

struct obj {
    // idx: number of the place in the layout; own: moved away from it
    int ref, grp;
    u8 kind, shape, role, idx, va, dash, head, tail, fit;
    bool own, mx, my, shadow, nowrap;
    // degrees, clockwise; fill2: end of a gradient; op: how opaque a picture is
    float x, y, w, h, rot, adj[3];
    color fill, fill2, line;
    float gdir, lw, ml, mt, mr, mb, op;
    // crop: left, top, right, bottom; alt: described for people who cannot see it;
    // preset, adjs: the name of a shape in the file that is only drawn roughly
    struct rdoc *t;
    struct pict *pic;
    float crop[4];
    struct book *bk;
    struct chart *ch;
    struct gpath *path;
    char preset[28], adjs[96], name[40], link[520], alt[200];
    // how much the text is shrunk, for this size and state
    float scale, fw, fh;
    u32 frev;
};

// b 0: one colour
struct bground {
    color a, b;
    float dir;
    struct pict *pic;
};

enum { TR_NONE, TR_FADE, TR_PUSH, TR_WIPE, TR_ZOOM, NTR };

// stay: goes on by itself after so many seconds, 0: never; uid: links to a slide are "#uid", "#next", "#prev",
// "#first", "#last"
struct slide {
    int ref, lay;
    u32 uid;
    struct obj **o;
    int n;
    struct bground bg;
    bool own_bg, hidden;
    u8 trans;
    float tsec, stay;
    struct rdoc *notes;
    u32 rev;
    struct image *th;
    u32 th_rev;
};

// objects with a role are places, the others are decoration
struct layout {
    char name[48], type[16];
    struct bground bg;
    color ink;
    struct obj **o;
    int n;
};

struct design {
    int ref;
    char name[40], head[48], body[48];
    color bg, ink, bg2, ink2, ac[6], link;
    bool dark;
    struct layout *l;
    int nl;
};

#define DSTATE         \
    struct slide **s;  \
    int ns, cur;       \
    struct design *dz; \
    float w, h;        \
    bool numbers;      \
    char foot[120];    \
    u32 id;

struct dstate {
    DSTATE
};

struct deck {
    DSTATE struct dstate *u;
    int nu, at;
    u32 saved, ids, rev;
    int lost, grps;
    char title[200], author[100];
};

// what a file contained that is not kept
enum { PL_VIDEO = 1, PL_ANIM = 2, PL_COMMENTS = 4, PL_DRAWINGS = 8, PL_CHARTS = 16, PL_LINKS = 32 };

// one title slide
struct deck *deck_new(int design);
void deck_free(struct deck *d);
void deck_begin(struct deck *d);
bool deck_undo(struct deck *d, bool redo);
void deck_ready(struct deck *d);
bool deck_dirty(const struct deck *d);
void deck_touch(struct deck *d);
struct slide *own_slide(struct deck *d, int i);
struct obj *own_obj(struct deck *d, int i, int k);
struct slide *slide_new(struct deck *d, int lay);
struct slide *slide_copy(const struct slide *s);
void slide_free(struct slide *s);
void slide_put(struct deck *d, int at, struct slide *s);
void slide_drop(struct deck *d, int at);
void slide_move(struct deck *d, int from, int to);
void slide_layout(struct deck *d, int i, int lay);  // moves the texts into the places of another layout
// with a text in the look of the design
struct obj *obj_new(int kind);
struct obj *obj_copy(const struct obj *o);
void obj_free(struct obj *o);
void obj_add(struct slide *s, struct obj *o);
struct obj *obj_text(struct deck *d, struct slide *s, int kind);
struct rdoc *box_text(const char *font, float size, int fl, color col, int align, float after, float line_);
u16 box_size(const struct rdoc *t, int level);
struct rdoc *notes_new(void);
void chart_look(struct chart *k, const struct design *z);
u32 new_uid(void);
struct pict *pict_new(const void *data, size_t n, const char *ext);
void pict_free(struct pict *p);
struct gpath *path_new(void);
void path_add(struct gpath *g, char op, const float *xy);
void path_free(struct gpath *g);
void obj_size(struct obj *o, float w, float h);  // also the columns of a table
void obj_grow(
    struct obj *o, float least);  // as large as its text, if it is one that grows; least: height of the text at least
void obj_table(struct deck *d, struct slide *s, struct obj *o, int rows, int cols);
void obj_chart(struct deck *d, struct obj *o, int kind);
const struct layout *lay_of(const struct deck *d, const struct slide *s);
struct bground bg_of(const struct deck *d, const struct slide *s);
color ink_of(const struct deck *d, const struct slide *s);
color paper_of(const struct deck *d, const struct slide *s);
void slide_title(const struct deck *d, int i, char *o, int n);  // what the slide is called in lists
bool obj_empty(const struct obj *o);                            // a place that nobody has used

extern const char *const TRANS[NTR];
// the deck takes over z
int ndesigns(void);
struct design *design_new(int k, float w, float h);
void design_free(struct design *z);
void deck_design(struct deck *d, struct design *z);
void deck_resize(struct deck *d, float w, float h);
color theme_color(const struct design *z, int i);  // 0 background, 1 text, 2 and 3 the second ones, 4.. accents
struct obj *place(struct layout *l, int role, int idx, float x, float y, float w, float h, float size, int va,
    int align, color col, const struct design *z);
int ntemplates(void);
const char *template_name(int k);
struct deck *template_deck(int k);
void deck_build(struct deck *d, const char *text);

// where the text starts in the object, and its scale
struct tplace {
    float x, y, z;
};

struct tplace text_place(struct obj *o);
struct rect shape_inner(const struct obj *o);
void shape_path(int shape, struct rect r, const float *a, const struct gpath *g);
void shape_preset(struct obj *o, const char *name, const double *v,
    int nv);                                       // the shape with this name in PowerPoint, v: its adjustments
int shape_adjs(int shape);                         // how many adjustments it has
bool shape_angle(int shape, int i);                // an adjustment in degrees, not a part of the size
struct gpath *shape_outline(const struct obj *o);  // the lines of its shape as they go into files
bool shape_knob(const struct obj *o, float *x, float *y);
void shape_knob_to(struct obj *o, float x, float y);
// x0 y0 x1 y1
void line_ends(const struct obj *o, float *p);
void line_set(struct obj *o, const float *p);
// a direction, clockwise; a place on the slide as seen from the corner of the object, which may be turned
void turn_xy(float deg, float *x, float *y);
void obj_local(const struct obj *o, float *x, float *y);
// the place belongs to the object; the box around a turned object
bool obj_has(const struct obj *o, float x, float y, float tol);
struct rect obj_bounds(const struct obj *o);
enum { DW_EDIT = 1, DW_MARKS = 2 };  // the empty places are shown; the selection in the text
void bg_draw(struct canvas *c, struct bground g, struct rect r);
void obj_draw(struct canvas *c, struct deck *d, struct slide *s, struct obj *o, float x, float y, float z, int flags);
// marked: the one with DW_MARKS
void slide_draw(
    struct canvas *c, struct deck *d, struct slide *s, float x, float y, float z, int flags, const struct obj *marked);
int deck_load(struct deck *d, const char *path, char *err, int n);
int deck_save(struct deck *d, const char *path, char *err, int n);
int deck_pdf(struct deck *d, const char *path);

// show.c: the slide show
// show_frame() draws the whole window, false: there is no show; show_at: the slide it has stopped at
void show_start(struct win *w, struct deck *d, int at);
bool show_frame(struct ui *u);
int show_at(void);
