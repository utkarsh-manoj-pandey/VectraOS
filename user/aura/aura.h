// SPDX-License-Identifier: GPL-3.0-or-later
// libaura: the toolkit of the VectraOS desktop. Drawing, text, icons, themes, an immediate-mode user interface and the
// connection to the desktop. Apps include this file only.
//
// Coordinates are logical units (floats); the canvas multiplies them by the display scale. Colours are 0xAARRGGBB, not
// premultiplied. An app opens a window with a frame function; the function is called for every event and draws
// everything:
//
//     static void frame(struct ui *u, void *data) {
//         struct rect r = header(u, "Hello", NULL);
//         if (button(u, center(r, 120, 36), "Press me", B_PRIMARY)) notify("Hello", "You pressed it", "smile");
//     }
//     int app_hello_main(int argc, char **argv) { win_open("Hello", "welcome", 400, 300, 0, frame, NULL); return
//     app_run(); }
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "vx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef u32 color;

struct rect {
    float x, y, w, h;
};

// device pixels, x1/y1 exclusive
struct box {
    int x0, y0, x1, y1;
};

// ---- small helpers ------------------------------------------------------------------------------
#define RGB(h) (0xFF000000u | (u32)(h))

static inline struct rect R(float x, float y, float w, float h) {
    return (struct rect){ x, y, w, h };
} static inline bool inside(struct rect r, float x, float y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
static inline struct rect inset(struct rect r, float d) { return R(r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d); }

static inline struct rect inset2(struct rect r, float dx, float dy) {
    return R(r.x + dx, r.y + dy, r.w - 2 * dx, r.h - 2 * dy);
}

static inline struct rect center(struct rect r, float w, float h) {
    return R(r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h);
}

static inline struct rect cut_top(struct rect *r, float h) {
    struct rect t = R(r->x, r->y, r->w, h);
    r->y += h;
    r->h -= h;
    return t;
}

static inline struct rect cut_bottom(struct rect *r, float h) {
    r->h -= h;
    return R(r->x, r->y + r->h, r->w, h);
}

static inline struct rect cut_left(struct rect *r, float w) {
    struct rect t = R(r->x, r->y, w, r->h);
    r->x += w;
    r->w -= w;
    return t;
}

static inline struct rect cut_right(struct rect *r, float w) {
    r->w -= w;
    return R(r->x + r->w, r->y, w, r->h);
}

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

static inline float smooth(float t) {
    t = clampf(t, 0, 1);
    return t * t * (3 - 2 * t);
}

static inline color alpha(color c, float a) { return (c & 0xFFFFFF) | (u32)((c >> 24) * clampf(a, 0, 1) + 0.5f) << 24; }
color mix(color a, color b, float t);
float luma(color c);                   // 0 (black) .. 1 (white)
color on_color(color bg);              // black or white text, whichever reads better
color hsv(float h, float s, float v);  // h in turns
double now_s(void);                    // monotonic seconds
int utf8_get(const char *s, u32 *cp);  // length of the first character (1 for broken bytes, 0 at the end)
int utf8_put(char *s, u32 cp);
int utf8_prev(const char *s, int i);                                   // start of the character before position i
char *sfmt(const char *f, ...) __attribute__((format(printf, 1, 2)));  // formats into a rotating static buffer
const char *size_str(double bytes);                                    // "4.2 MB", static buffer
char *read_file(const char *path, size_t *len);                        // malloc'ed and zero terminated, NULL on failure
int write_file(const char *path, const void *data, size_t len);        // atomic replacement; 0 or -1
const char *home_dir(void);
const char *short_path(const char *path);   // ~/… for files of the user
const char *config_path(const char *name);  // ~/.config/aura/NAME, the directory is created
int mkdirs(const char *path);
// tells about changes: the descriptor becomes readable when something in one of its folders was changed
int folder_eye(int fd, const char *dir);  // adds a folder, fd < 0: to a new descriptor; -1 when that is not possible
bool folder_news(int fd);                 // takes the messages, true when there were some
const char *file_ext(const char *path);   // "png", "" without extension
bool ext_in(const char *path, const char *list);  // list: "png jpg gif"

// ---- drawing ------------------------------------------------------------------------------------
// premultiplied ARGB; s = scale, ox/oy = origin in logical units
struct canvas {
    u32 *px;
    int w, h, stride;
    float s, ox, oy;
    struct box clip;
    struct sink *sink;
    struct rec *rec;  // of a window: only written down, painted later
};

// premultiplied ARGB
struct image {
    int w, h;
    u32 *px;
    const u8 *src;  // the picture file it was read from, when somebody keeps that: PDF files take it as it is
    size_t srcn;
};

// A canvas with a sink has no pixels: shapes, text and pictures go to the sink instead, in canvas pixels. PDF files are
// made this way.
struct sink {
    // grad: x0 y0 x1 y1 or NULL
    void (*path)(struct sink *k, struct canvas *c, const float *p, int n, const int *sub, int nsub, color a, color b,
        const float *grad, bool evenodd);
    void (*stroke)(
        struct sink *k, struct canvas *c, const float *p, int n, const int *sub, int nsub, float width, color col);
    void (*glyph)(
        struct sink *k, struct canvas *c, int font, float size, float x, float base, int glyph, u32 cp, color col);
    void (*picture)(struct sink *k, struct canvas *c, const struct image *m, struct rect r, float alpha);
    // Files only: a picture in any position, which may still be packed (px NULL, src set). q: where its left upper,
    // right upper and left lower corner go; seen: the four corners of the part that is shown, or NULL.
    void (*placed)(
        struct sink *k, struct canvas *c, const struct image *m, const float *q, const float *seen, float alpha);
};

// A turned or mirrored view of a canvas: whatever is drawn on the result lands turned on the original, on the screen
// and in a PDF file. in pixels: x' = a x + c y + x, y' = b x + d y + y
struct turn {
    struct sink k;
    struct canvas *to;
    float a, b, c, d, x, y;
};

// around the middle of r, clockwise
struct canvas turned(struct canvas *c, struct turn *t, struct rect r, float degrees, bool mirror_x, bool mirror_y);
struct canvas canvas_for(u32 *px, int w, int h, int stride, float scale);
void clear(struct canvas *c, color col);              // sets every pixel in the clip box
struct box clip_to(struct canvas *c, struct rect r);  // narrows the clip box, returns the old one
struct box to_px(const struct canvas *c, struct rect r);
void fill(struct canvas *c, struct rect r, color col);
void round_fill(struct canvas *c, struct rect r, float rad, color col);
void round_grad(struct canvas *c, struct rect r, float rad, color top, color bottom);
void round_line(struct canvas *c, struct rect r, float rad, float width, color col);
// soft shadow around r, nothing below r itself
void shadow(struct canvas *c, struct rect r, float rad, float blur, float dy, color col);
void line(struct canvas *c, float x0, float y0, float x1, float y1, float width, color col);
void disc(struct canvas *c, float cx, float cy, float r, color col);
void ring(struct canvas *c, float cx, float cy, float r, float width, color col);
// radians, 0 = right, clockwise
void arc(struct canvas *c, float cx, float cy, float r, float from, float to, float width, color col);
void draw_done(void);            // at the end of a thread that has drawn something
void p_begin(struct canvas *c);  // one path at a time (per thread)
void p_move(float x, float y);
void p_line(float x, float y);
void p_quad(float x1, float y1, float x, float y);
void p_cubic(float x1, float y1, float x2, float y2, float x, float y);
void p_arc(float cx, float cy, float rx, float ry, float from, float to);
void p_close(void);
void p_svg(const char *d, float x, float y, float scale);  // adds an SVG path string
void p_fill(color col);
void p_fill_eo(color col);  // even-odd rule
void p_fill_grad(color a, color b, float x0, float y0, float x1, float y1);
void p_fill_grad_eo(color a, color b, float x0, float y0, float x1, float y1);
void p_stroke(float width, color col);
void p_dash(float on, float off);      // turns the path into dashes, before p_stroke()
void p_dashes(const float *v, int n);  // on, off, on, off, …
// until p_record(NULL, NULL) the paths of this thread go to fn instead: M L C Z, curves stay curves
void p_record(void (*fn)(void *arg, char op, const float *xy), void *arg);
// adds the outline of a letter; font as given to a sink
void p_glyph(int font, int glyph, float size, float x, float base);
void squircle(struct canvas *c, struct rect r, float n, color a, color b);  // superellipse with a diagonal gradient
struct image *image_new(int w, int h);
struct image *image_load(const char *path);  // PNG, JPEG, BMP, GIF, TGA, PPM; NULL on failure
// the right way up, when a camera has written down how it was held
struct image *image_decode(const void *data, size_t n);
// the same, but never larger than w x h: large photos are made smaller while they are read and take no more memory
struct image *image_decode_fit(const void *data, size_t n, int w, int h);
struct image *image_load_fit(const char *path, int w, int h);
// with at most so many pixels; w, h (or NULL): how large it really is
struct image *image_decode_most(const void *data, size_t n, float most, int *w, int *h);
const void *file_map(const char *path, size_t *n);  // for reading; NULL on failure
void file_unmap(const void *p, size_t n);
bool image_size(const void *data, size_t n, int *w, int *h);  // without reading it; as it will be shown
// for kinds of pictures that only some programs can read: how large it is and, when m is there, the picture
extern bool (*image_more)(const void *data, size_t n, int *w, int *h, struct image **m);
// JPEG and PNG row by row. small: a JPEG picture may come out at 1/small of its size (1, 2, 4, 8). NULL: read it as a
// whole
struct pixin *pixin_open(const void *data, size_t n, int small);
bool pixin_row(struct pixin *p, u32 *row);
int pixin_w(const struct pixin *p);
int pixin_h(const struct pixin *p);
int pixin_turn(const struct pixin *p);   // for image_turn()
int pixin_parts(const struct pixin *p);  // of a JPEG file: how many numbers make one pixel (1, 3, 4)
bool pixin_raw(
    struct pixin *p, u8 *row, int plain);  // these numbers; plain: what PDF files say about mixed colours, -1
void pixin_close(struct pixin *p);
struct image *image_rows(int sw, int sh, int w, int h, bool (*next)(void *, u32 *), void *arg);  // from rows, scaled
int exif_turn(const void *data, size_t n);
// all pictures of an animated GIF and how long each one is shown; the number
int image_decode_all(const void *data, size_t n, struct image ***m, int **ms);
// numbers as in photos: 2 mirrored, 3 upside down, 4 flipped, 6 a quarter to the right, 8 to the left
struct image *image_turn(const struct image *m, int how);
int image_save_png(const struct image *m, const char *path);
void *image_jpeg(const struct image *m, int quality, size_t *n);  // malloc'ed; for pictures without transparent parts
struct image *image_scaled(const struct image *m, int w, int h);
void image_free(struct image *m);
void image_blur(struct image *m, int radius);
struct canvas image_canvas(struct image *m, float scale);
void draw_image(struct canvas *c, const struct image *m, struct rect r, float rad, float a);  // scaled into r
// What a window shows is written down first; then only the strips that have changed are painted. Shapes, text and
// pictures know that by themselves. A painter of your own that puts pixels into a canvas is called this way: FN with a
// copy of ARG, for every strip that R touches (on other canvases once, right now). NEWS is a number that changes
// together with whatever ARG points to.
void draw_call(struct canvas *c, struct rect r, void (*fn)(struct canvas *c, const void *arg), const void *arg,
    size_t n, u64 news);
u64 hash_bytes(const void *p, size_t n, u64 seed);
// device pixels, premultiplied "over"
void blit(struct canvas *c, const u32 *px, int w, int h, int stride, int dx, int dy, int a);
void span_over(u32 *d, const u32 *s, int n, int a);

static inline u32 premul(color c) {
    u32 a = c >> 24, rb = (c & 0xFF00FF) * a + 0x800080, g = (c >> 8 & 0xFF) * a + 0x80;
    return a == 255 ? c : a << 24 | ((rb + (rb >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF) | ((g + (g >> 8)) >> 8) << 8;
}

static inline u32 scale8(u32 c, u32 a) {
    u32 rb = (c & 0xFF00FF) * a + 0x800080, ag = (c >> 8 & 0xFF00FF) * a + 0x800080;
    return ((rb + (rb >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF) | ((ag + (ag >> 8 & 0xFF00FF)) & 0xFF00FF00);
}

static inline u32 over(u32 d, u32 s) { return s + scale8(d, 255 - (s >> 24)); }

// ---- text ---------------------------------------------------------------------------------------
enum {
    F_REG,
    F_MED,
    F_BOLD,
    F_ITALIC,
    F_BOLDITALIC,
    F_MONO,
    F_MONOBOLD,
    F_SERIF,
    F_SERIFBOLD,
    F_SERIFITALIC,
    F_SERIFBOLDITALIC,
    F_OTHER,  // signs and scripts that the others do not have; from the extra pack
    // For documents, as wide as the fonts of other office programs and without kerning, as they are printed there: each
    // regular, bold, italic, bold italic. All but F_TIMES from the extra pack.
    F_ARIAL,
    F_TIMES = F_ARIAL + 4,
    F_COURIER = F_TIMES + 4,
    F_CALIBRI = F_COURIER + 4,
    F_CAMBRIA = F_CALIBRI + 4,
    F_GEORGIA = F_CAMBRIA + 4,
    F_COMIC = F_GEORGIA + 4,
    F_VERDANA = F_COMIC + 4,
    NFONTS = F_VERDANA + 4
};

enum { A_LEFT = 0, A_CENTER = 1, A_RIGHT = 2 };
// y = top of the line; returns the width
float text(struct canvas *c, int font, float size, float x, float y, const char *s, color col);
float text_n(struct canvas *c, int font, float size, float x, float y, const char *s, int n, color col);
float text_w(int font, float size, const char *s);
float text_wn(int font, float size, const char *s, int n);
// one line, centred vertically, cut with "…"
float text_in(struct canvas *c, struct rect r, int align, int font, float size, const char *s, color col);
// returns the height; c may be NULL to measure
float text_wrap(struct canvas *c, struct rect r, int align, int font, float size, const char *s, color col);
int text_fit(int font, float size, const char *s, int n, float w);  // bytes that fit into w
int text_at(int font, float size, const char *s, float x);          // byte position closest to x
float line_h(int font, float size);
bool font_there(int font);             // the face is there itself, not another one in its place
float font_asc(int font, float size);  // from the top of a line to its baseline
bool has_glyph(int font, u32 cp);
const u8 *font_data(int font, size_t *n);  // the TrueType file

// ---- icons --------------------------------------------------------------------------------------
void icon(struct canvas *c, const char *name, struct rect r, color col);  // line icon, square, centred in r
const char *icon_name(int i);                                             // all line icons, NULL after the last one
bool icon_exists(const char *name);
void app_icon(struct canvas *c, const char *app, struct rect r);  // coloured icon in the current icon theme
void file_icon(struct canvas *c, const char *path, bool dir, struct rect r);
// the colour of a programming language, 0 when the file is something else
color code_color(const char *path, const char **abbr);
// lines in ~/.config/aura/alarms: "a HH MM DAYS ON label" (DAYS: bit 0 Sunday to bit 6 Saturday, 0 once), "t EPOCH
// SECONDS label" a running timer, "p LEFT SECONDS label" a paused one, "s EPOCH label" rings again
long alarm_time(const char *line, long after);  // when it rings next, 0 never
// Messages that come again and again, lines in ~/.config/aura/nudges: "EVERY FROM TO DAYS
// BEGIN\tTITLE\tTEXT\tICON\tCOMMAND", every so many minutes (0 once) from one minute of the day to another on these
// DAYS (bit 0 Sunday), not before the moment BEGIN; or "@MOMENT\tTITLE…" for a single one
long nudge_time(const char *line, long after);
void logo(struct canvas *c, struct rect r, color a, color b);  // the VectraOS logo

// ---- preferences and theme (theme.c) ------------------------------------------------------------
// clang-format off
#define PREFS(S, I, F) \
    /* S(name, size, default)  I(name, default)  F(name, default) */ \
    S(theme, 24, "Aurora") I(dark, 1) S(accent, 12, "7C5CFF") S(wallpaper, 256, "aurora") I(wall_fit, 0) \
    I(style, 0) S(icons, 24, "Aura") I(deco, 0) I(deco_left, 0) S(cursor, 24, "Aura") I(cursor_size, 24) \
    I(panel, 0) I(panel_side, 0) I(panel_hide, 0) I(dock_size, 48) I(dock_zoom, 1) I(glass, 1) I(anim, 1) \
    F(radius, 12) F(scale, 0) F(font_size, 13) S(sounds, 24, "Aura") I(ui_sounds, 1) I(splash, 0) \
    I(widgets, 7) S(widget_pos, 420, "") I(login, 0) I(clock24, 1) I(clock_sec, 0) I(date_fmt, 0) I(night, 0) \
    F(night_warm, 0.45) I(bright, 100) I(lid, 0) I(parts, 1803) I(battery_text, 1) I(guard, 1) \
    S(keymap, 16, "us") S(keymaps, 64, "us") I(repeat_delay, 400) I(repeat_rate, 30) F(mouse_speed, 1) \
    I(natural_scroll, 0) I(left_handed, 0) \
    F(touch_speed, 1) I(touch_tap, 1) I(touch_natural, 1) I(touch_typing, 1) I(touch_corner, 1) I(touch_zoom, 1) \
    I(touch_swipe, 1) \
    I(dbl_ms, 400) I(lock_min, 10) I(blank_min, 5) I(dnd, 0) I(show_hidden, 0) I(desktop_icons, 1) \
    S(pinned, 512, "files browser terminal editor writer settings") I(workspaces, 4) I(focus_mode, 0) I(tile_gap, 8) \
    S(term_theme, 24, "Aura") I(term_glass, 1) S(micro, 8, "auto") I(welcome, 1) S(search, 24, "DuckDuckGo") \
    I(tracker_block, 1) \
    S(mode, 16, "") S(home_page, 128, "about:start") I(hot_corner, 1)

// clang-format on
struct prefs {
#define S(n, z, d) char n[z];
#define I(n, d)    int n;
#define F(n, d)    float n;
    PREFS(S, I, F)
#undef S
#undef I
#undef F
};

enum {  // P.parts: what the panel shows besides the clock and the network
    PART_CLIP = 1,
    PART_SOUND = 2,
    PART_POWER = 8,
    PART_METER = 16,
    PART_NIGHT = 32,
    PART_SHOT = 64,
    PART_DESK = 128,
    PART_PLAYER = 256,
    PART_CAPS = 512,
    PART_BELL = 1024
};

struct theme {
    bool dark;
    color bg, side, card, field, line, text, dim, faint, accent, on_accent, hover, press, sel, good, warn, bad;
    // corner radii, font size, widget style
    float rad, rad_s, fs;
    int style;
};

enum { ST_SMOOTH, ST_FLAT, ST_OUTLINE, ST_GLASS, ST_CLASSIC, NSTYLES };
extern struct prefs P;
extern struct theme T;
extern const char *const style_names[], *const icon_themes[], *const cursor_themes[],
                                                                  *const deco_names[], *const panel_names[],
                                                                                           *const sound_themes[],
                                                                                               *const splash_names[],
                                                                                                   *const login_names[];
void prefs_load(void);                // from ~/.config/aura/settings.conf, then theme_update()
int prefs_text(char *b, size_t max);  // P as "key=value" lines
void set_dark(bool on);               // and the colours of the terminal, unless somebody has chosen others
void prefs_save(void);                // writes the file and tells the desktop
void prefs_write(void);               // only writes it
extern void (*prefs_saved)(void);     // how it is told
void theme_update(void);

struct global_theme {
    const char *name, *about;
    int dark;
    const char *accent, *wallpaper;
    int style;
    const char *icons;
    int deco, deco_left;
    const char *cursor;
    int panel;
    const char *sounds;
    float radius;
    int glass;
};

extern const struct global_theme global_themes[];
extern const int nglobal_themes;
void apply_global_theme(const struct global_theme *g);
extern const int nwallpapers;
const char *wallpaper_name(int i);
const char *wallpaper_title(int i);
void wallpaper_draw(const char *name, struct image *m);  // a built-in name or an image file, fills m
// Looks shared by the desktop and the previews in Settings (looks.c)
extern const float DECO_W[];  // width of one window button for every decoration style
// kind: 1 minimise, 2 maximise, 3 close
void deco_button(struct canvas *c, struct rect r, int kind, bool focused, bool hover, bool down, bool maximized);
void splash_draw(struct canvas *c, float w, float h, int style, float t, float end);
struct image *cursor_draw(int shape, const char *theme, float size, float phase, int *hx, int *hy);

// ---- user interface (ui.c) ----------------------------------------------------------------------
enum { M_SHIFT = 1, M_CTRL = 2, M_ALT = 4, M_SUPER = 8, M_CAPS = 16, M_NUM = 32 };

enum {  // named keys: the kernel's key codes + 256, so that they never look like a character
    KEY_NAMED = 256,
    KEY_ESC = 256 + 1,
    KEY_BACKSPACE = 256 + 14,
    KEY_TAB,
    KEY_ENTER = 256 + 28,
    KEY_SPACE = 256 + 57,
    KEY_F1 = 256 + 59,
    KEY_F2,
    KEY_F3,
    KEY_F4,
    KEY_F5,
    KEY_F6,
    KEY_F7,
    KEY_F8,
    KEY_F9,
    KEY_F10,
    KEY_F11 = 256 + 87,
    KEY_F12,
    KEY_KPENTER = 256 + 96,
    KEY_PRINT = 256 + 99,
    KEY_HOME = 256 + 102,
    KEY_UP,
    KEY_PGUP,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_END,
    KEY_DOWN,
    KEY_PGDN,
    KEY_INSERT,
    KEY_DELETE,
    // on keyboards with keys for music; the desktop sends them to the player
    KEY_NEXT = 256 + 163,
    KEY_PLAY,
    KEY_PREV,
    KEY_STOP,
};

struct popup {
    u64 id;
    struct rect at;
    const char *items;
    int kind, sel, hover;
    float w, scroll;
    double t;
    bool fresh;
};

struct ui {
    // drawing surface and content size
    struct canvas *c;
    struct win *win;
    float w, h;
    // mouse; dx/dy since the last frame
    float mx, my, dx, dy, wheel, wheel_x;
    int btn;
    bool down, pressed, released, rpressed, mpressed, dbl;
    // at most one key per frame
    int key;
    u32 ch;
    int mods;
    u8 held[32], tapped[32];  // one bit for each key code, see ui_held()
    bool key_used, repeat;
    const char *dropped;  // path dropped onto the window
    u64 hot, next_hot, active, focus, focus_below, focus_top, tab_first, tab_last;
    bool tab_take, tab_done, show_focus, typing, was_typing, entered;
    // corner: of the dialogs on the screen; the identities of widgets count from there
    int layer, top_layer, next_layer;
    struct rect clip;
    struct {
        float x, y;
    } corner[8];
    // time of this frame; next frame wanted at `wake`
    double t, wake;
    bool again;
    float press_x, press_y;
    struct popup pop;
    char *pop_text;
    u64 pop_result_id;
    int pop_result;
    const char *tip;
    struct rect tip_at;
    u64 tip_id;
    double tip_t;
    // state: 1 focused, 2 maximised, 4 full screen; want: 1 move, 2 maximise, 3 window menu
    float inset_l, inset_r;
    int cursor, state, want;
    u64 seed;
    int frame, nlocal;  // nlocal: elements of this picture whose value is a local variable
    void *anims;
    struct {
        u64 id;
        int cur, sel;
        float scroll;
        double blink;
    } tb;
};

enum {
    CUR_ARROW,
    CUR_TEXT,
    CUR_HAND,
    CUR_WAIT,
    CUR_MOVE,
    CUR_EW,
    CUR_NS,
    CUR_NWSE,
    CUR_NESW,
    CUR_CROSS,
    CUR_NONE,
    NCURSORS
};

#ifdef VX_HOST  // tests: a picture is written down as text, see the command "list" of AURA_SCRIPT in client.c
extern FILE *ui_list;
extern bool ui_tips;
void ui_note(const char *fmt, ...);  // kind and label of the area that the next ui_hit() asks about
#define NOTE(...)                          \
    do {                                   \
        if (ui_list) ui_note(__VA_ARGS__); \
    } while (0)
#else
#define NOTE(...) \
    do {          \
    } while (0)
#endif
void ui_clip(struct ui *u, struct rect r);  // until ui_unclip(): drawing and clicks only inside R
void ui_unclip(struct ui *u);
u64 ui_id(struct ui *u, const void *p, float x, float y);  // identity of a widget: from a text and a place
u64 ptr_id(struct ui *u, const void *p);                   // from an address (the text at that address may change)
enum { H_HOVER = 1, H_DOWN = 2, H_CLICK = 4, H_RCLICK = 8, H_DBL = 16, H_PRESS = 32, H_FOCUS = 64 };
int ui_hit(struct ui *u, u64 id, struct rect r);                 // mouse state of an area, H_* bits
float ui_anim(struct ui *u, u64 id, float target, float speed);  // value that moves smoothly to target
void ui_wake(struct ui *u, double seconds);                      // draw again after this time at the latest
bool ui_accept(struct ui *u);  // Enter in a dialog, also when it was pressed in a one-line text field drawn before
// true once when pressed: a KEY_ name, or a letter ('S', whatever the case)
bool ui_key(struct ui *u, int mods, int key_or_char);
// true while the key is down, or when it was pressed since the last picture: for games, after win_keys()
bool ui_held(struct ui *u, int key);
bool focusable(struct ui *u, u64 id, struct rect r);  // takes part in Tab navigation, true when focused
bool text_focus(struct ui *u, u64 id);                // the same for text areas, which use the Tab key themselves

enum {
    B_PLAIN = 0,
    B_PRIMARY = 1,
    B_DANGER = 2,
    B_GHOST = 4,
    B_LEFT = 8,
    B_SMALL = 16,
    B_ON = 32,
    B_OFF = 64,
    B_ROUND = 128
};

struct rect header(struct ui *u, const char *title, const char *subtitle);  // title bar; returns the area below it
// title bar without title; bar = space for the app's own controls
struct rect header_bar(struct ui *u, float h, struct rect *bar);
bool button(struct ui *u, struct rect r, const char *label, int flags);  // "icon|Label", "icon|" or "Label"
bool icon_button(struct ui *u, struct rect r, const char *icon_name, const char *tip, int flags);
bool toggle(struct ui *u, struct rect r, int *v);
bool checkbox(struct ui *u, struct rect r, const char *label, int *v);
bool radio(struct ui *u, struct rect r, const char *label, int *v, int val);
bool slider(struct ui *u, struct rect r, float *v, float lo, float hi);
int wheel_steps(struct ui *u, float each);

enum {
    E_PASSWORD = 1,
    E_PLAIN = 2,
    E_CENTER = 4,
    E_NUMBER = 8,
    E_MONO = 16,
    E_FOCUS = 32,
    E_LARGE = 64,
    E_RIGHT = 128
};

// 0 nothing, 1 changed, 2 Enter
int textbox(struct ui *u, struct rect r, char *buf, int size, const char *hint, int flags);
bool dropdown(struct ui *u, struct rect r, const char *items, int *sel);  // items: "One|Two|Three"
bool segmented(struct ui *u, struct rect r, const char *items, int *sel);
void menu_open(struct ui *u, const void *id);  // context menu at the pointer
void menu_open_at(struct ui *u, const void *id, float x, float y);
// a word that opens a menu below itself; the chosen index or -1
int menu_button(struct ui *u, struct rect r, const char *name, const char *items);
// chosen index or -1; "copy:Copy\tCtrl+C|-|trash:!Delete" (! = disabled, * = checked)
int menu(struct ui *u, const void *id, const char *items);
void tooltip(struct ui *u, struct rect r, const char *s);
void label(struct ui *u, struct rect r, const char *s, int align);
void caption(struct ui *u, struct rect r, const char *s, int align);  // small and dim
void heading(struct ui *u, struct rect r, const char *s);
void card(struct ui *u, struct rect r);
void separator(struct ui *u, struct rect r);
void progress(struct ui *u, struct rect r, float v);  // 0..1, negative = busy
void spinner(struct ui *u, struct rect r);
void graph(struct ui *u, struct rect r, const float *v, int n, int start, float max, color col);
int list_row(struct ui *u, struct rect r, const void *id, bool selected);  // draws the background, returns H_* bits

// y = position, h = content height
struct scroll {
    float y, to, h, drag;
};

// returns the content area, moved by the position
struct rect scroll_begin(struct ui *u, struct rect r, struct scroll *s);
void scroll_end(struct ui *u, struct rect r, struct scroll *s, float content);
// dims the window; everything until modal_end() is on top
struct rect modal(struct ui *u, float w, float h, const char *title);
void modal_end(struct ui *u);
// a panel below `at`, closed by Esc and by a click elsewhere; ends with popover_end()
struct rect popover(struct ui *u, struct rect at, float w, float h, bool *open);
void popover_end(struct ui *u);
// 0 open, 1 yes, 2 no
int confirm(struct ui *u, const char *title, const char *text, const char *yes, const char *no, int flags);
// 0 open, 1 yes, 2 cancelled
int ask_text(struct ui *u, const char *title, const char *hint, char *buf, int size, const char *yes);

struct picker {
    bool open, save, dirs;
    char dir[PATH_MAX], name[256], path[PATH_MAX];
    const char *exts, *title;
    const char *kinds;  // for saving, or NULL: "docx Word document|odt OpenDocument text"
    struct scroll sc;
    struct dent *e;
    int n, sel;
    bool loaded;
};

bool filepick(struct ui *u, struct picker *p);  // true once when a file was chosen (p->path)

struct split {
    float at;
};

float splitter(struct ui *u, struct rect r, float *at, float lo, float hi, bool vertical);
void empty_state(struct ui *u, struct rect r, const char *icon_name, const char *title, const char *text);

void ui_begin(struct ui *u, struct canvas *c, float w, float h);  // around every frame; done by the window code
bool ui_end(struct ui *u);                                        // true: run the frame again before showing it
void ui_forget(struct ui *u);                                     // frees what ui_anim() remembers

// ---- windows and the connection to the desktop (client.c) ---------------------------------------
struct win {
    int id, w_flags;
    struct ui ui;
    char title[128];
    bool focused, maximized, full, closing, dirty, alpha;
    void (*frame)(struct ui *, void *);
    bool (*may_close)(void *);
    void *data;
    struct win *next;
    struct wbuf *b;
};

// W_OVERLAY: covers the whole screen, panels too, without decoration
// W_RINGS: an alarm; its title and a button that closes it also stand on the lock screen, W_LATER: and one that sends L
enum {
    W_FIXED = 1,
    W_ALPHA = 2,
    W_DIALOG = 4,
    W_NODECO = 8,
    W_ONTOP = 16,
    W_MAXIMIZED = 32,
    W_OVERLAY = 64,
    W_RINGS = 128,
    W_LATER = 256
};
struct win *win_open(
    const char *title, const char *app, int w, int h, int flags, void (*frame)(struct ui *, void *), void *data);
void win_title(struct win *w, const char *title);
void win_close(struct win *w);
void win_redraw(struct win *w);
void all_dirty(void);                     // redraws every window of the app
void win_keys(struct win *w);             // tell ui_held() about the keys that are down
void win_state(struct win *w, int what);  // 1 minimise, 2 maximise or restore, 3 full screen on/off, 5 to the front
void win_least(struct win *w, int lw, int lh);  // it is not made smaller than this with the mouse
int app_run(void);                              // until the last window is closed
void app_quit(int status);
void app_hold(bool on);                                              // the app goes on without a window
void app_watch(int fd, void (*fn)(int fd, void *data), void *data);  // calls fn when fd is readable; fn = NULL stops
void clipboard_set(const char *s, int n);
void clipboard_secret(
    const char *s, int seconds);    // forgotten after this time, and never in the list of what was copied
const char *clipboard_get(void);    // never NULL
#define CLIP_FILES "vectra-files "  // files on the clipboard: this, then "copy" or "cut", then one path per line
const char *clipboard_text(void);   // the same for text fields: of copied files only their paths
void notify(const char *title, const char *text, const char *icon_name);
void launch(const char *cmd);      // starts a program, detached: "files /tmp"
void open_file(const char *path);  // with the app that fits
int desktop_call(int type, int a, int b, const void *data, int len, int fd);  // raw request to the desktop
// before the first window, for apps that look at the screen first; win_open() does it otherwise
void app_connect(const char *app);
struct image *capture_screen(int x, int y, int w, int h, bool pointer);  // whole screen when w is 0; NULL on failure
void capture_without_me(bool on);            // leaves the windows of this app out of its pictures of the screen
int screen_windows(struct box *b, int max);  // where the windows of the other apps are, the front one first
void app_theme_changed(void (*fn)(void));
extern bool headless;               // drawing to a file for tests, no desktop
void play_sound(const char *name);  // system sound in the current sound theme
// What the app is playing, for the panel, the media keys and the widget: 0 nothing, 1 plays, 2 paused; the volume in
// percent, or -1; tracks: there is a next and a previous one. The answers come through media_keys().
void media_state(int state, const char *title, const char *text, int volume, bool tracks);
enum { MEDIA_PLAY = 1, MEDIA_NEXT, MEDIA_PREV, MEDIA_VOLUME };
void media_keys(void (*fn)(int what, int value));

// The apps: id, title, icon, category, what they open
struct app {
    const char *id, *name, *about, *cat, *exts;
    int micro;
};

extern const struct app apps[];
extern const int napps;
const struct app *app_find(const char *id);
const struct app *app_for_file(const char *path);
