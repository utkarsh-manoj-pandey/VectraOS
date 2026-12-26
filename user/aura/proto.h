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
    C_BUFFER,     // win, a = index, b/c = size in pixels, descriptor: memfd
    C_COMMIT,     // win, a = index; data: damaged box (4 ints, pixels)
    C_TITLE,
    C_CLOSE,
    C_DRAG,     // C_DRAG: the pointer moves the window until the button is released
    C_STATE,    // a: 1 minimise, 2 maximise/restore, 3 full screen
    C_CURSOR,   // a = CUR_*
    C_COPY,     // a = length, descriptor: text for the clipboard
    C_NOTIFY,   // data: title \0 text \0 icon
    C_LAUNCH,   // data: command line
    C_CAPTURE,  // a,b = position, c,d = size in pixels, descriptor: buffer to fill; win = 1: with the pointer
    C_RELOAD,   // the settings file changed
    C_SESSION,  // a: 1 lock, 2 log out, 3 restart, 4 power off
    C_SOUND,    // data: name
    C_HIDE,     // a: 1 hide the windows of this app from screenshots, 0 show them again
    // data: path of a file that was dragged out of the window; goes to the window under the pointer or to the desktop
    C_DROP,
    C_WINDOWS,  // asks where the windows are
};

enum {              // desktop -> app
    S_HELLO = 100,  // a/b = screen size in pixels, x = scale
    // win, a/b = size in pixels, c = state (1 focused, 2 maximised, 4 full screen), x = scale; data: 2 floats, space
    // for the window buttons left and right
    S_CONFIGURE,
    S_FRAME,  // win: the last commit is on the screen, the other buffer is free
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
};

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
void menu_open_at(struct ui *u, const void *id, float x, float y);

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
