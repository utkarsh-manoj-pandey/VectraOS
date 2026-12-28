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
    // what it plays: 1 plays, 2 paused; volume in percent or -1; since when
    int med, med_vol;
    bool med_tracks;
    char med_title[96], med_text[96];
    double med_t;
    double close_asked;
    struct qmsg *out, **out_end;
    int nout;
    struct client *next;
};

struct sbuf {  // the picture of a window: strips in the memory of the app
    const u8 *mem;
    size_t size;
    int w, h, n;
    struct strip *s;
};

enum { AN_NONE, AN_OPEN, AN_CLOSE, AN_MIN, AN_UNMIN, AN_GEOM };

struct window {
    int id;
    struct client *cl;
    char title[128], app[32];
    int flags, ws, cursor;
    int x, y, w, h;         // where it is, in device pixels
    struct box goal, rest;  // where it should be, and where it returns to from being maximised
    struct sbuf *front;
    const u8 *mem;  // that the next picture is in, when it is a new one
    size_t size;
    // waiting: the app wants to know when its picture is on the screen
    bool shown, min, max, full, snapped, closing, waiting, cfg_out, keep_r, keep_b, want_an, held;
    int cfg_w, cfg_h, cfg_state, least_w, least_h;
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
void win_key(struct window *w, int code, int ch);  // as if it had been pressed there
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
void light_update(void);   // night light and brightness
void light_save(void);     // the brightness was changed: writes it down, the apps hear about it
void desk_paste(void);     // into the window with the focus
void media_send(struct client *c, int what, int value);
void sound_play(const char *name);
i16 *sound_render(const char *name, int theme, int *frames);

// touch.c: what fingers on a touchpad mean
void touch_init(void);
void touch_event(const struct vx_input *e);  // VX_TOUCH, VX_TOUCH_END
void touch_typing(void);                     // a key was pressed: hands may lie on the pad
void touch_stop(void);                       // something else is used
double touch_due(void);                      // when touch_tick() has something to do
void touch_tick(void);
// what it does with that; in server.c
void pad_move(float dx, float dy);              // logical pixels
void pad_press(int b, bool down, bool single);  // single: never the second one of a double click
void pad_wheel(float y, float x, bool zoom);

// shell.c
void shell_init(void);
void shell_overview(bool on);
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
enum { POP_NONE, POP_LAUNCH, POP_QUICK, POP_CAL, POP_CLIP, POP_SOUND, POP_POWER };
void pop_open(int kind);  // or closes it, when it is open
void pop_close(void);
void osd_show(const char *icon, const char *text, float value);  // a value below 0: the text
void parts_touch(void);  // something that the panel or a widget shows has changed
extern struct vx_master vol;
extern bool have_audio;
int audio_ctl(int cmd);  // VXAU_MASTER_GET or _SET with vol
const char *vol_icon(void);

struct tm tm_now(void);

// parts.c: pages of the panel, and widgets that go with them
enum {
    W_CLOCK,
    W_CALENDAR,
    W_SYSTEM,
    W_ANALOG,
    W_NOTE,
    W_DISK,
    W_PLAYER,
    W_BATTERY,
    W_CLIPS,
    W_SPEED,
    W_WORLD,
    W_QUOTE,
    W_WATER,
    W_TASKS,
    W_PHOTO,
    W_MOON,
    W_PASSED,
    NWIDGETS
};

struct power {  // percent: -1 without a battery; minutes: 0 unknown; health in percent, 0 unknown
    int percent, minutes, health, cycles;
    bool ac, lid;
    char state[16], model[32];
};

extern struct power power;
void power_read(void);
int brightness_change(int delta);
void battery_draw(struct canvas *c, struct rect r, color col);
const char *power_text(void);
void clip_note(const char *s, int n);  // somebody has copied this
void clips_load(void);
void speed_note(double rx, double tx);  // bytes in the last second
struct client *player_now(void);        // NULL when nothing plays
void parts_opened(int kind);
bool widget_drag(struct ui *u, int k, int h);  // in shell.c
void parts_size(int kind, float *w, float *h);
void parts_page(struct ui *u, struct rect r, int kind);
void parts_widget(struct ui *u, struct rect in, int k);
float quick_rows(struct ui *u, struct rect r);  // volume and brightness; returns the height

// greet.c
void greet_unlock(const char *dev);  // passphrase of the encrypted disk
void greet_start(void);              // decides between login screen and session
void lock_screen(void);
bool greet_active(void);
void greet_touch(void);
