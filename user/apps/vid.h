// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Video Studio. The engine (vidcore.c): a film is a list of clips one after another, with titles, pictures and
// sounds over them. Nothing is ever written into the opened files; vid_frame() paints any moment of the film at any
// size, and the same code writes the finished one. The window is in vidstudio.c, its panels in vidpanel.c, the command
// in vidcmd.c.
#pragma once
#include "filmio.h"
#include "media.h"
#include "studio.h"

enum { VMEDIA = 240, VTEXT = 400 };
enum { VM_FILM, VM_PIC, VM_SOUND };
struct vmedia {  // a file that is used; the list only grows
    char *path;
    int kind, w, h;
    double secs, fps;
    bool sound, gone;
    char what[120];
    struct image *thumb;
    u8 *wave;  // how loud it is, WAVE numbers in a second; made in the background
    volatile int nwave;
    volatile bool waved;
};
enum { WAVE = 20 };
extern struct vmedia *VM[VMEDIA];
extern int nvm;

enum { VC_FILM, VC_PIC, VC_COLOR };
enum { VT_NONE, VT_FADE, VT_BLACK, VT_WHITE, VT_WIPE, VT_SLIDE, VT_PUSH, VT_ZOOM, VT_CIRCLE, VT_BLUR, NVT };
struct vclip {
    u32 id;
    int kind, src;
    double in, out;                          // which part of the file, seconds; pictures and colours: from 0
    float speed, volume, fade_in, fade_out;  // the fades of its sound, seconds
    bool mute, fx, fy, fill;                 // fill: no bars at the sides, a part is cut off
    int turn;                                // quarters
    float zoom[2], cx[2], cy[2];             // at its beginning and its end: 1..4, which part: -1..1
    int trans;                               // how the next one comes
    float tlen;
    u32 col[2];
    struct slook look;
};

enum { VI_TITLE, VI_PIC, VI_FILM, VI_SOUND };
enum { VA_NONE, VA_FADE, VA_UP, VA_DOWN, VA_LEFT, VA_RIGHT, VA_GROW, VA_TYPE, NVA };
struct vitem {
    u32 id;
    int kind, src;
    double at, len, in;
    float volume, fade_in, fade_out, speed;
    bool mute;
    char text[VTEXT];
    int font, align;
    float size;                      // in 1/1000 of the height of the film
    u32 col, back, edge_c;           // back 0: none
    bool edge, shadow, round, roll;  // roll: from below to above, as at the end of a film
    float x, y, w;                   // the middle and the width, in parts of the film
    float alpha, turn;
    int come, go;  // VA_*
    float come_s, go_s;
};

struct vproj {
    int ref;
    int w, h, num, den;
    u32 back;                         // behind the pictures
    float volume, fade_in, fade_out;  // of the whole film
    struct vclip *c;
    int nc;
    struct vitem *it;
    int ni;
};

// ---- the project
extern const char *const VT_NAME[NVT], *const VA_NAME[NVA];
struct vproj *vid_new(void);
struct vproj *vid_ref(struct vproj *p);
void vid_unref(struct vproj *p);
struct vproj *vid_clone(const struct vproj *p);
int vid_media(const char *path, char *err, int en);  // its number, or -1
struct vclip vid_clip(int media);                    // the whole of it
struct vclip *vid_put(struct vproj *p, int at, struct vclip c);
void vid_take(struct vproj *p, int i);
struct vitem *vid_add(struct vproj *p, struct vitem it);
void vid_drop(struct vproj *p, int i);
u32 vid_id(void);
double vid_len(const struct vclip *c);                  // how long it is seen
double vid_trans(const struct vproj *p, int i);         // how long the change from clip i to the next is
double vid_start(const struct vproj *p, int i);         // when clip i begins; i = nc: when the last one ends
double vid_end(const struct vproj *p);                  // of everything
int vid_at(const struct vproj *p, double t);            // the clip that is seen then, -1
int vid_save(const struct vproj *p, const char *path);  // 0 or -1
struct vproj *vid_load(const char *path, char *err, int en, int *lost);

// ---- pictures: each user of this has its own readers, from one thread
struct vpool;
struct vpool *vpool_new(void);
void vpool_free(struct vpool *q);
void vpool_rest(struct vpool *q);  // closes the files, they are opened again when needed
struct image *vid_frame(const struct vproj *p, struct vpool *q, double t, int w, int h, bool rough);
struct image *vid_clip_picture(
    const struct vclip *c, struct vpool *q, double part, int w, int h);                 // without anything over it
void vid_title_box(const struct vproj *p, const struct vitem *it, float *w, float *h);  // in parts of the film
struct image *vm_picture(int media, double t, int w, int h);                            // a small one, for lists

// ---- sound
struct vsound;
struct vsound *vsound_new(void);
void vsound_free(struct vsound *s);
void vid_mix(const struct vproj *p, struct vsound *s, double t, float *out, int frames);  // stereo, 48 kHz
void vm_listen(int media, volatile bool *stop);                                           // fills in its wave

// ---- the finished film
struct vhow {
    char path[PATH_MAX], kind[8];
    int w, h, num, den, quality;  // 0: as the project
    bool sound;
    double from, to;  // to 0: the end
};
int vid_write(
    const struct vproj *p, const struct vhow *how, volatile float *part, volatile bool *stop, char *err, int en);

// vidcmd.c
int vid_words(int argc, char **argv);  // the command without a window; -1: these are no words for it
