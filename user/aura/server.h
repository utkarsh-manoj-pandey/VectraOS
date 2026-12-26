// SPDX-License-Identifier: GPL-3.0-or-later
// The desktop process "aura": compositor, window manager, panel, dock, launcher, notifications, login and lock screen.
//   server.c  screen, event loop, apps, windows, input        shell.c   everything around the windows
//   greet.c   login, lock, splash, disk passphrase            cursor.c, sound.c, keymap.c
#pragma once
#include "proto.h"

struct client {
    int fd;
    pid_t pid;
    char app[32];
    bool dead, hide;
    int clip;
    double close_asked;
    struct qmsg *out, **out_end;
    int nout;
    struct client *next;
};

struct sbuf {
    u32 *px;
    int w, h;
};

enum { AN_NONE, AN_OPEN, AN_CLOSE, AN_MIN, AN_UNMIN, AN_GEOM };

struct window {
    int id;
    struct client *cl;
    char title[128], app[32];
    int flags, ws, cursor;
    int x, y, w, h;         // where it is, in device pixels
    struct box goal, rest;  // where it should be, and where it returns to from being maximised
    struct sbuf *buf[2], *front;
    // waiting: the app wants to know when its picture is on the screen
    bool shown, min, max, full, snapped, closing, waiting, cfg_out, keep_r, keep_b, want_an;
    int cfg_w, cfg_h, cfg_state;
    double told;
    int an;
    double an_t, an_len;
    struct rect an_from;
    struct image *thumb;
};

enum {
    Z_DESKTOP = 0,
    Z_WIDGET = 1,
    Z_WINDOWS = 10,
    Z_PANEL = 20,
    Z_DOCK,
    Z_TOAST = 30,
    Z_POPUP = 40,
    Z_MENU = 50,
    Z_OVER = 60,
    Z_LOCK = 100
};

struct surf {  // a picture of the desktop itself, drawn with the same toolkit as the apps
    const char *name;
    struct ui ui;
    struct image *px;
    struct evq q;
    int x, y, w, h, z;
    bool on, dirty, keys, opaque, drawing, gone;
    void (*frame)(struct ui *, void *);
    void *data;
    // parts through which the blurred wallpaper shows
    struct rect glass[4];
    float glass_rad[4];
    int nglass;
    // parts that take the mouse, none = all
    struct rect hit[4];
    int nhit;
    // fade: 1 appearing, -1 leaving; vis: the part that is not empty
    double t0;
    int fade;
    float slide_x, slide_y;
    struct rect vis;
    double outside;
};

struct desk {
    // screen in pixels, scale, pictures, space for windows
    int w, h;
    float s;
    struct image *back, *wall, *blur;
    struct box work;
    int mx, my, mods, ws;
    double t, last_input, busy;  // busy: until when the pointer says that something is starting
    pid_t starting;              // what it waits for
    double tick;  // when shell_tick() comes next; whoever cannot wait that long sets it to an earlier time
    struct window *focus;
    bool test, live, locked, blank;
    int cursor;
    struct window *win[256];
    int nwin;
    struct client *clients;
    struct surf *surf[64];
    int nsurf;
    char user[64];
    double captured;
};

extern struct desk D;

// server.c
void damage_box(int x0, int y0, int x1, int y1);
void damage_all(void);
void draw_glass(struct canvas *c, struct box b, float rad, color tint, int a);  // device pixels
void launch_cmd(const char *cmd);
void ws_go(int n);
void win_focus(struct window *w);
void win_ask_close(struct window *w);
void win_minimize(struct window *w, bool on);
void win_maximize(struct window *w, int on);  // -1 = toggle
void win_full(struct window *w, int on);
void win_snap(struct window *w, int where);  // 1 left, 2 right, 4 top, 8 bottom, corners are sums
void win_to_ws(struct window *w, int ws);
bool win_here(const struct window *w);  // on this workspace and not minimised
struct image *win_thumb(struct window *w, int maxw, int maxh);
struct surf *surf_new(const char *name, int z, void (*frame)(struct ui *, void *), void *data);
void surf_place(struct surf *s, float x, float y, float w, float h);  // logical units
void surf_show(struct surf *s, bool on);
void surf_drop(struct surf *s);
void surf_touch(struct surf *s);             // draw it again
void desk_reload(void);                      // the settings changed
void desk_shot(int x, int y, int w, int h);  // screenshot into the Pictures folder
void session_end(int what);                  // 2 log out, 3 restart, 4 power off
void drop_root(const char *user);
void session_start(void);  // loads the settings of the user
void screen_start(void);   // applies P
void sound_play(const char *name);
i16 *sound_render(const char *name, int theme, int *frames);

// shell.c
void shell_init(void);
void shell_layout(void);  // after a change of the settings or the screen
struct box shell_work(void);
void shell_windows(void);                               // the list of windows changed
double shell_tick(double t);                            // returns the time of the next call
int shell_eye(void);                                    // descriptor that tells about changed folders, or -1
void shell_news(void);                                  // something was changed in them
void key_to(struct window *w, int code);                // for keys that belong to a certain app, wherever the focus is
bool shell_key(int code, int mods, u32 ch, bool down);  // true when it was a shortcut
void shell_super(void);                                 // the Super key was tapped
void shell_mods(int mods);
void shell_notify(const char *title, const char *text, const char *icon, const char *app);
void shell_menu(int x, int y, const char *items, void (*fn)(int, void *), void *data);
void shell_window_menu(struct window *w);
void shell_snap(struct box b);  // preview while dragging, empty = none
void shell_ask_session(int what);
void shell_hotplug(const struct vx_hotplug *old, const struct vx_hotplug *now);
void shell_desktop_click(int button, bool dbl);
void shell_popups_off(void);
void shell_pointer(void);                      // hot corner, hidden dock
void shell_start(void);                        // the session begins
struct rect shell_dock_spot(const char *app);  // where a minimised window goes, device pixels
int volume_change(int delta);                  // percent; 0 toggles mute

// greet.c
void greet_unlock(const char *dev);  // passphrase of the encrypted disk
void greet_start(void);              // decides between login screen and session
void lock_screen(void);
bool greet_active(void);
