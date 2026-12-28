// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures, for Images, Paint, Screenshot and Camera.
#pragma once
#include "apps.h"

#define PIX_EXTS "png jpg jpeg jfif gif bmp webp tif tiff ico cur svg psd tga ppm pgm qoi wmf emf"
struct image *pix_copy(const struct image *m);
// parts outside of the picture are transparent
struct image *pix_crop(const struct image *m, int x, int y, int w, int h);
// same size, a little larger inside so that no corner stays empty
struct image *pix_tilt(const struct image *m, float degrees);

// all from -1 to 1, 0 changes nothing; filter: FX_*
struct grade {
    float light, contrast, color, warm, sharp;
    int filter;
};

enum { FX_NONE, FX_VIVID, FX_WARM, FX_COOL, FX_FADE, FX_MONO, FX_NOIR, FX_SEPIA, NFX };
extern const char *const FX_NAME[NFX];
bool pix_same(const struct grade *g);  // changes nothing
void pix_adjust(struct image *m, const struct grade *g);
void pix_mosaic(struct image *m, int x, int y, int w, int h, int size);  // hides what is written there
// the format follows from the name: jpg, bmp, otherwise png; 0 or -1
int pix_save(const struct image *m, const char *path, int quality);

// the pictures of an animation with their times; cut: only the first ones, the file is too large
struct frames {
    struct image **m;
    int *ms, n;
    bool cut;
};

bool pix_frames(const char *path, struct frames *f);  // any picture; false when it cannot be read
void frames_free(struct frames *f);
int webp_all(const void *d, size_t n, struct image ***out, int **ms,
    float most);                                    // pixmore.c: frames of a WebP file, up to so many pixels in all
void pix_checker(struct canvas *c, struct rect r);  // what shines through where a picture is transparent

// A picture at the size at which it is shown: scaled down once, properly, and kept.
struct view {
    const struct image *of;
    int w, h;
    struct image *im;
};

void view_draw(struct canvas *c, struct view *v, const struct image *m, struct rect r, bool moving);
void view_drop(struct view *v);
