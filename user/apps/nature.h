// SPDX-License-Identifier: GPL-3.0-or-later
// Sounds of nature, places and quiet music, computed while they play: they never repeat and need no files.
#pragma once
#include "media.h"

enum { NBLOCK = 480 };  // frames that are made at a time: 10 ms

struct voice;

struct nkind {
    const char *id, *name, *icon;
    int group;
    const char *a, *b;  // what the two sliders change, NULL: nothing
    float da, db, gain;
    void (*run)(struct voice *v, int n);
};

extern const struct nkind nature[];
extern const int nnature;
extern const char *const nature_groups[];

struct svf {
    float x, y;
};

struct slow {
    float v, to, hold;
};

struct grain {  // a tone that dies away
    float y1, y2, k1, k2, l, r;
    int left, at;
};

struct chirp {  // a tone that glides
    float ph, w, up, amp, dec, l, r;
    int left, at, age;
};

struct bird {
    int kind, step, steps, phase;  // phase: 0 silent, 1 a note
    float t, len, f0, f1, amp, rate, depth, harm, ph, l, r;
};

struct talker {
    float ph, f0, f0to, bend, t, len, amp, F[3], to[3], hiss, l, r;
    int left;
    struct svf f[3];
};

struct voice {
    int kind;
    bool on;
    float vol, a, b, pan, far;  // 0..1, pan -1..1; may be changed at any time
    // inside
    u32 rnd;
    float env, gl, gr, lp[4];
    double t, next[8];
    float L[NBLOCK], R[NBLOCK], z[24];
    struct svf f[12];
    struct slow s[8];
    struct grain g[64];
    struct chirp c[32];
    int ng, nc, n[8];
    union {
        struct bird b[8];
        struct talker k[10];
    } u;
    struct track *file;  // a sound of the user instead
    float *head;         // its beginning, for a seam that nobody hears
    int nhead, at, len;
    char path[PATH_MAX];
};

struct room;
struct voice *voice_new(int kind);           // of nature[]
struct voice *voice_file(const char *path);  // a song or recording, over and over; NULL when it cannot be read
void voice_free(struct voice *v);
struct room *room_new(void);
void room_free(struct room *r);
float room_peak(const struct room *r);  // less than 1: it is being turned down, because all of it together is too loud
// adds NBLOCK frames, stereo; true while something can be heard
bool nature_mix(struct voice *const *v, int n, struct room *room, float volume, float *out);
extern volatile float nature_flash;  // jumps up when there is lightning, for the picture
