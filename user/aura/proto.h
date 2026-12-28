// SPDX-License-Identifier: GPL-3.0-or-later
// Messages between the desktop and its apps: one packet each on a SOCK_SEQPACKET socket, window contents in shared
// memory.
#pragma once
#include "aura.h"
#define AURA_SOCK "/run/aura.sock"

struct msg {
    u32 type;
    i32 win, a, b, c, d;
    float x, y;
    u32 len, pad;
    char data[];
};

enum { MSG_MAX = 16384 };

enum {            // app -> desktop
    C_HELLO = 1,  // data: app id
    C_OPEN,       // win, a/b = size in logical units, c = W_* flags; data: title \0 app id
    C_BUFFER,     // win, a = bytes, descriptor: memfd for the strips from the next C_COMMIT on
    C_COMMIT,     // win, a/b = size in pixels; data: struct news for every strip that is new
    C_TITLE,
    C_CLOSE,
    C_DRAG,    // C_DRAG: the pointer moves the window until the button is released
    C_STATE,   // a: 1 minimise, 2 maximise/restore, 3 full screen, 4 window menu, 5 to the front, 6 keys that are held,
               // 7 not smaller than b x c
    C_CURSOR,  // a = CUR_*
    C_COPY,    // a = length, descriptor: text for the clipboard; b = seconds, for secrets: nobody keeps it any longer
    C_NOTIFY,  // data: title \0 text \0 icon
    C_LAUNCH,  // data: command line
    C_CAPTURE,  // a,b = position, c,d = size in pixels, descriptor: buffer to fill; win = 1: with the pointer
    C_RELOAD,   // the settings file changed
    C_SESSION,  // a: 1 lock, 2 log out, 3 restart, 4 power off
    C_SOUND,    // data: name
    C_HIDE,     // a: 1 hide the windows of this app from screenshots, 0 show them again
    // data: path of a file that was dragged out of the window; goes to the window under the pointer or to the desktop
    C_DROP,
    C_WINDOWS,  // asks where the windows are
    C_MEDIA,  // a: 0 nothing, 1 plays, 2 paused; b = volume in percent or -1; c = there are more pieces; data: title \0
              // text
};

enum {              // desktop -> app
    S_HELLO = 100,  // a/b = screen size in pixels, x = scale
    // win, a/b = size in pixels, c = state (1 focused, 2 maximised, 4 full screen), x = scale; data: 2 floats, space
    // for the window buttons left and right
    S_CONFIGURE,
    S_FRAME,  // win: the last commit is on the screen, strips that it has replaced are free
    S_MOTION,
    S_BUTTON,  // x/y logical, c = modifiers; a = button 1..3, b = pressed, d = double click
    S_WHEEL,
    S_KEY,  // a = key code, b = modifiers, c = character, d = repeat
    S_FOCUS,
    S_LEAVE,
    S_CLOSE,
    S_CLIP,
    S_THEME,
    S_CAPTURED,
    S_DROP,
    S_WINDOWS,  // a = number; data: boxes in pixels, the front one first
    S_MEDIA,    // a = MEDIA_*, b = volume
    S_HELD,     // win, a = key code, b = 1 down, 0 up; only for windows that have asked for it (C_STATE 6)
};

// Pictures of windows in shared memory (pack.c): strips of 32 rows, packed
enum { STRIP = 32 };

struct strip {
    u32 off, len;
};

struct news {
    u16 at, x0, x1;  // which strip, and what is different in it, in pixels
    u8 y0, y1;
    struct strip s;
};

size_t strip_room(int w);  // that a strip needs at most
size_t strip_pack(const u32 *px, int w, int rows, u8 *out);
const u32 *strip_row(const u8 *mem, size_t size, struct strip s, int w, int y, int x, int n, u32 *tmp);

// What a frame function has drawn (draw.c)
struct rec {
    u8 *b;
    size_t n, cap;
    struct image **own;  // freed by the app, but still needed
    int nown, cown;
};

struct op {  // without gaps, everything after kind is hashed
    u64 hash;
    u32 len, kind;
    int y0, y1;  // rows it can touch
    struct box clip;
    float s, ox, oy;
    int n, ns, w, h, stride;
    struct rect r;
    float v[4];
    color a, b;
    const void *p;
};

enum {
    OP_CLEAR,
    OP_FILL,
    OP_GRAD,
    OP_LINE,
    OP_SHADOW,
    OP_PATH,
    OP_STROKE,
    OP_BLIT,
    OP_IMAGE,
    OP_TURN,
    OP_TEXT,
    OP_CALL
};
struct canvas rec_begin(struct rec *k, int w, int h, float scale);
void rec_add(
    struct canvas *c, struct op o, float y0, float y1, const void *a, size_t na, const void *b, size_t nb, u64 seed);
u64 rec_sum(const struct rec *k, int y0, int y1);  // of everything that touches these rows
void rec_paint(const struct rec *k, u32 *px, int w, int h, int y0, int y1);
void rec_end(struct rec *k);
extern bool rec_painting;

// Input for the user interface, collected until the next frame.
struct ev {
    int type, a, b, c, d;
    float x, y;
    char *data;
};

struct evq {
    struct ev *e;
    int n, cap;
};

void evq_push(struct evq *q, struct ev e);
void ui_apply(struct ui *u, const struct ev *e);
// one frame per event, at least one; after() returns false to stop
void ui_run(struct ui *u, struct canvas *c, color bg, struct evq *q, void (*frame)(struct ui *, void *), void *data,
    bool (*after)(void *), void *arg);
bool key_parse(const char *s, int *code, int *mods, u32 *ch);  // "ctrl+shift+a", "f5": for test scripts

void menu_measure(const char *items, float *w, float *h);

// Keyboard layouts (keymap.c)
int keymap_count(void);
const char *keymap_id(int i);
const char *keymap_name(int i);
const char *keymap_title(const char *id);
void keymap_set(const char *id);
int keymap_text(int code, int mods, u32 out[2]);
u32 keymap_shortcut(int code, int mods);
int keymap_nav(int code);

int msg_send(int sock, const struct msg *m, const void *data, int len, int fd);  // 0 or -1
int msg_recv(int sock, struct msg *m, int *fd);  // m has room for MSG_MAX; 1 message, 0 nothing, -1 closed
u32 *share_new(size_t bytes, int *fd);           // sealed memfd, mapped
u8 *share_open(size_t bytes, int *fd);           // the same, but it may grow
