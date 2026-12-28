// SPDX-License-Identifier: GPL-3.0-or-later
// The engine of Vectra Image Studio (studio.c, stfx.c). A picture is never changed: struct sdoc says what shall become
// of it, and st_see() shows any part of the result at any size. The same code writes the file, in bands of rows, so
// that a photo with 50 megapixels needs no more memory than a small one.
#pragma once
#include "apps.h"
#include "pix.h"
#include "pixout.h"

enum { HUES = 8, CPTS = 10 };
struct scurve {
    int n;  // 0: straight
    float x[CPTS], y[CPTS];
};

enum {
    FXS_NONE,
    FXS_PIXEL,
    FXS_OIL,
    FXS_SKETCH,
    FXS_INK,
    FXS_COMIC,
    FXS_POSTER,
    FXS_DUO,
    FXS_DOTS,
    FXS_EMBOSS,
    FXS_GLITCH,
    FXS_LIMIT,
    FXS_INVERT,
    NFXS
};
enum { SB_NONE, SB_WHOLE, SB_ROUND, SB_STRIPE, SB_MOTION, NSB };
struct slook {  // from -1 to 1 and 0 for no change, unless said
    float expo, contrast, high, shadow, white, black;
    float warm, tint, vibrance, satur;
    float mix[HUES][3];      // red orange yellow green aqua blue purple pink: hue, saturation, light
    float tone[4];           // colour of the shadows: hue 0..1 and amount 0..1; of the lights: the same
    float fade;              // 0..1
    struct scurve curve[4];  // all, red, green, blue
    int preset;
    float amount;                                        // of the preset, 0..1
    float clarity, haze, sharp, noise, vignette, grain;  // sharp, noise, grain from 0
    int fx;
    float fx_a, fx_b;  // how much, how large: 0..1
    u32 fx_c[2];
    int blur;
    float blur_a, bx, by, bw, bturn;  // the sharp place in parts of the result, its size, degrees
    float glow;
    bool key;  // this colour becomes transparent
    u32 key_c;
    float key_a, key_soft;
};

struct sgeo {
    int turn;  // quarters to the right, after the mirrors
    bool fx, fy;
    float angle, px, py, lens;  // degrees; -1..1
    float x, y, w, h;           // what stays, in parts of the turned picture; may be larger than it
    u32 back;                   // what is outside of it; 0: transparent
};

enum {
    SO_TEXT,
    SO_RECT,
    SO_OVAL,
    SO_LINE,
    SO_ARROW,
    SO_STAR,
    SO_HEART,
    SO_BUBBLE,
    SO_PEN,
    SO_MARKER,
    SO_PIC,
    SO_AREA,
    NSO
};
enum { SA_BLUR, SA_MOSAIC, SA_COVER, SA_LIGHT, SA_DARK, SA_COLOR, SA_GREY, SA_REDEYE, NSA };
struct sshare {  // points of a line, or the file of a picture
    int ref;
    float *v;
    int n;  // points, or bytes
    u8 *b;
    struct image *im;
};
struct sobj {  // on the turned picture, in its pixels
    int kind, area;
    float x, y, w, h, turn;  // turn: degrees around the middle
    u32 col, fill;           // fill 0: none
    float line, size, alpha, amount;
    int font, align;
    bool shadow, edge, hidden, round;
    u32 edge_c;
    char *text;
    struct sshare *s;
};

struct spot {  // a small part is replaced by its neighbourhood; in pixels of the turned-upright picture as it was
               // opened
    float x, y, r, dx, dy;
};

enum { SF_NONE, SF_LINE, SF_CARD, SF_ROUND, SF_INNER, SF_FILM, NSF };
struct sdoc {
    struct slook l;
    struct sgeo g;
    struct sobj *o;
    int no;
    struct spot *sp;
    int nsp;
    int frame;
    float frame_w;
    u32 frame_c;
    int out_w, out_h;  // the size of the file; 0: as large as it is, out_h 0: as the shape of the picture demands
};

struct ssrc {
    const u8 *data;  // the file
    size_t n;
    int w, h;              // upright
    int rw, rh, hold;      // as it lies in the file, and how the camera was held (1..8)
    struct image *proxy;   // smaller, as it lies in the file
    float pk;              // pixels of the proxy for a pixel of the picture
    struct image *healed;  // the proxy with all spots gone
    u32 healed_of;
    struct image *whole;  // kinds of files that cannot be read row by row
    bool less;            // it was too large, so it is smaller than in the file
};

// ---- the picture and what is done to it
bool st_open(struct ssrc *s, const void *data, size_t n, char *err, int en);  // data stays where it is
void st_close(struct ssrc *s);
void st_fresh(struct sdoc *d);
struct sdoc *st_clone(const struct sdoc *d);
void st_wipe(struct sdoc *d);  // frees what it holds
void st_free(struct sdoc *d);
bool st_same_look(const struct slook *a, const struct slook *b);
struct sobj *st_add(struct sdoc *d, struct sobj o);
void st_drop(struct sdoc *d, int i);
void st_draw(struct canvas *c, const struct sobj *o);  // everything but SO_AREA
struct sshare *sshare_new(void);
void sshare_drop(struct sshare *s);

void st_canvas(const struct ssrc *s, const struct sgeo *g, float *w, float *h);  // the size of the turned picture
void st_size(const struct ssrc *s, const struct sgeo *g, int *w, int *h);        // of the result
// from a point of the result (in pixels of st_size) to the picture as it was opened, upright
void st_back(const struct ssrc *s, const struct sgeo *g, float x, float y, float *ox, float *oy);

void st_out(const struct ssrc *s, const struct sdoc *d, int *w, int *h);  // of the file
u32 st_color(const struct ssrc *s, float x, float y);                     // as it was opened, there
void st_heal(const struct ssrc *s, struct spot *p);                       // looks for a place that fits around it

// a part of the result when that has k pixels for one; NULL: stopped, or no memory. fine: when the small copy is not
// good enough, from the file
struct image *st_see(
    const struct sdoc *d, struct ssrc *s, float k, bool fine, int x0, int y0, int x1, int y1, volatile bool *stop);
int st_save(const struct sdoc *d, struct ssrc *s, const char *path, int kind, const struct pohow *how, int w, int h,
    volatile float *part, volatile bool *stop, char *err, int en);

// ---- stfx.c: what is done to pixels
extern const char *const ST_PRESET[];
extern const int ST_PRESETS;
void st_preset(int i, struct slook *l);  // its values
struct cube;
struct cube *cube_make(const struct slook *l);  // NULL: changes nothing
void cube_run(const struct cube *c, struct image *m);
struct where {  // where a band lies in the result
    int x, y, W, H;
    float k;
};
int fx_margin(const struct slook *l, const struct where *a);                   // so many pixels around it are looked at
void fx_run(const struct slook *l, struct image *m, const struct where *a);    // everything but the cube
void fx_early(const struct slook *l, struct image *m, const struct where *a);  // before the colours
void area_run(
    const struct sobj *o, struct image *m, const struct where *a, const float *box);  // box: x y w h in pixels of m
int area_margin(const struct sobj *o, float k);
void st_auto(const struct image *m, struct slook *l);
void st_hist(const struct image *m, u32 h[4][256]);  // light, red, green, blue
void hue_rgb(float h, float s, float l, float *r, float *g, float *b);
u32 st_hash(u32 x, u32 y);
