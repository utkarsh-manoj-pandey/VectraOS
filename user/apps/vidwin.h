// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Video Studio, the window: vidstudio.c (preview, timeline, saving), vidpanel.c (the lists on the left, the
// settings on the right).
#pragma once
#include "edit.h"
#include "vid.h"

enum { VSTEPS = 60 };
enum { VP_CLIP, VP_LOOK, VP_ADJUST, VP_SOUND, VP_CHANGE };
struct vstudio {
    struct win *win;
    struct vproj *p, *past[VSTEPS], *next[VSTEPS];
    int npast, nnext;
    const void *held;  // what the mouse is changing: one step for all of it
    u32 rev, saved;
    char path[PATH_MAX];  // of the project file
    bool open, busy, playing;
    int sel, item;  // the chosen clip, or the chosen title, picture or sound; -1
    double t;       // the moment that is seen
    float pps;      // pixels for a second on the timeline
    double left;    // where its view begins
    bool fit;
    int tab, part;
    struct edit text;  // of the chosen title
    u32 text_of;
    struct image *looks[40];  // small pictures of the chosen clip with every look
    u64 looks_of;
    double looks_t;
};
extern struct vstudio V;

void vs_keep(const void *what);  // before something changes: it can be undone
void vs_changed(void);
void vs_undo(bool redo);
void vs_seek(double t, bool rough);
void vs_play(bool on);
bool vs_file(const char *path);  // into the list on the left; the first one also into the film
enum { VS_END, VS_HERE, VS_OVER };
void vs_use(int media, int how);  // into the film
void vs_choose(int clip, int item);
void vs_split(void);
void vs_delete(void);
void vs_again(void);    // the same once more
void vs_ask(int what);  // dialogs for files
enum { VS_ADD = 1, VS_OPEN, VS_SAVE, VS_FOLDER };
void vs_voice(void);  // starts or ends recording
bool vs_voice_on(void);
const char *vs_clock(double t);
const struct image *vs_thumb(int media, double t, double apart);  // a small picture; NULL: it comes later
void vs_apply_change(int kind, float len, bool all);

// vidpanel.c
void vs_left(struct ui *u, struct rect r);
void vs_right(struct ui *u, struct rect r);
void vs_title(int style);
bool color_row(struct ui *u, struct rect *r, const char *name, color *c, bool none);  // imgpanel.c
