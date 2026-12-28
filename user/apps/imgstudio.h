// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Image Studio: the window (imgstudio.c), its panels (imgpanel.c) and many pictures at once (imgbatch.c). What
// is done to the picture itself is in studio.h.
#pragma once
#include "edit.h"
#include "studio.h"

enum {
    TL_LOOKS,
    TL_ADJUST,
    TL_FX,
    TL_CROP,
    TL_SIZE,
    TL_HEAL,
    TL_HIDE,
    TL_TEXT,
    TL_DRAW,
    TL_SHAPES,
    TL_PIC,
    TL_FRAME,
    TL_LAYERS,
    NTL
};
enum { MOST_STEPS = 80, OWN_LOOKS = 24 };

struct studio {
    struct win *win;
    char path[PATH_MAX], name[256];
    const void *map;  // the file; or malloc'ed
    size_t mapn;
    bool mapped, open, batch;
    struct ssrc src;
    struct sdoc *d, *past[MOST_STEPS], *next[MOST_STEPS];
    int npast, nnext;
    const void *held;  // what the mouse is changing: one step for all of it
    u32 rev, saved;
    int tool, sel;    // the chosen object, -1
    float z, cx, cy;  // pixels of the screen for one of the picture, and its middle
    bool fit, compare;
    int ratio;              // of the crop, 0: free
    float brush;            // retouching: radius in parts of the picture
    int group, curve, hue;  // of the panel Adjust
    int pen, shape, hide;   // what is drawn next
    color ink, fill;
    float width, opacity;
    bool picking;      // the next click takes a colour
    struct edit text;  // of the chosen object
    int text_of;
    u32 hist[4][256];
    struct {
        char name[40];
        struct slook l;
    } own[OWN_LOOKS];
    int nown;
    struct image *thumb[64];
    u32 thumbs_of;  // the shape of the picture they show
    bool busy;      // the file is being written
};
extern struct studio I;

// imgstudio.c
void is_keep(const void *what);  // before something changes: it can be undone
void is_changed(void);
void is_undo(bool redo);
void is_add(struct sobj o);  // on top, and chosen
void is_picture(const char *path);
void is_turn(int quarter);  // 1 right, -1 left
void is_mirror(bool down);
void is_crop_to(float ratio);
void is_fit_text(struct sobj *o);
void is_view(float *w, float *h);  // what the view shows, in its pixels
bool is_open(const char *path);
void is_ask(int what);  // the dialogs for files
enum { ASK_OPEN, ASK_PICTURE, ASK_BATCH, ASK_EXPORT, ASK_FOLDER };
extern const char *const TOOL_NAME[NTL];
void looks_save(void);

// imgpanel.c
void panel(struct ui *u, struct rect r);
bool color_row(struct ui *u, struct rect *r, const char *name, color *c, bool none);
bool amount(struct ui *u, struct rect *r, const char *name, float *v, float lo, float hi);

// imgbatch.c
void batch_view(struct ui *u, struct rect r);
void batch_add(const char *path);
void batch_folder(const char *path);
bool batch_leave(void);                  // false: it is still at work
int batch_words(int argc, char **argv);  // the command without a window; -1: these are no words for it
