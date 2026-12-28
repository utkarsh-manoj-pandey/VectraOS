// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by all apps. Every app is a function app_NAME(argc, argv) in the program "vapps", which looks at the name it
// was started with.
#pragma once
#include "aura.h"

// clang-format off
#define APPS(X) X(files) X(browser) X(terminal) X(editor) X(writer) X(sheets) X(slides) X(notes) X(settings) \
    X(monitor) X(disks) X(installer) X(calculator) X(screenshot) X(recorder) X(images) X(video) X(music) X(camera) \
    X(paint) X(clock) X(calendar) X(archiver) X(languages) X(g2048) X(mines) X(snake) X(help) X(welcome) X(open) \
    X(gallery) X(notepad) X(viewer) X(converter) X(imgstudio) X(vidstudio) X(maps) X(wellbeing) X(ambience) X(soundrec) \
    X(guide) X(gamestudio) X(dbstudio) X(passwords) X(dictionary) X(assistant) X(cleaner) X(antivirus) X(office) \
    X(sqlite3)
// clang-format on
#define X(n) __attribute__((weak)) int app_##n(int argc, char **argv);
APPS(X)
#undef X

// common.c
const char *base_name(const char *path);
const char *share(const char *name);                      // a file that belongs to the system: /system/share/NAME
const char *shell_quote(const char *s);                   // for a command line, static buffer
char *run_capture(const char *const *argv, int *status);  // output of a program, malloc'ed

struct task {
    volatile int state;
    pthread_t t;
    void (*fn)(struct task *);
    void *arg;
    int pipe[2];
    void (*done)(struct task *);
    volatile float progress;
    volatile bool stop;
    char note[256];
};

// fn runs in a thread, done in the window's thread
void task_start(struct task *t, void (*fn)(struct task *), void (*done)(struct task *), void *arg);
void task_wake(struct task *t);    // from fn: draw the window again
void task_finish(struct task *t);  // waits until it is over and done() was called; set t->stop before
// at the cursor of the text field with the focus
void textbox_insert(struct ui *u, char *buf, int size, const char *s);
int copy_file(const char *from, const char *to, struct task *t);  // files, folders and links; 0 or -1
int remove_tree(const char *path);
int move_file(const char *from, const char *to, struct task *t);
// The same when TO exists: folders are merged, anything else is replaced, but the old one goes only after the new one
// is there.
int replace_file(const char *from, const char *to, struct task *t, bool copy);  // -2: FROM lies in the folder TO
int trash_file(const char *path);                                               // into ~/.local/share/Trash
const char *when_str(time_t t);                      // "Today 14:03", "3 May 2026", static buffer
char *free_name(const char *dir, const char *name);  // a name that does not exist yet: "photo 2.png"; static buffer
bool elevate(struct ui *u, const char *why);  // asks for the password of an administrator; true once when allowed
extern bool elevating;                        // the question is on the screen
// runs fn once an administrator has agreed; needs admin_frame() at the end of the frame function
void admin_do(const char *why, void (*fn)(void));
void admin_frame(struct ui *u);
void say(const char *text, bool bad);  // a short message at the bottom of the window; needs say_frame()
void say_frame(struct ui *u);
bool audio_get(struct vx_master *m);  // false without a sound device
void audio_set(const struct vx_master *m);
const char *first_line(const char *path);  // of a small file, static buffer, "" when missing
bool is_live(void);                        // started from the ISO, nothing is kept
// For apps that work on without a window: true for the first one of this user. Later ones hand their WORDS to FN of the
// first, false
bool app_alone(const char *name, const char *words, void (*fn)(char *words));

// office.c: a question with three answers; 0 open, 1 yes, 2 cancel, 3 the other way
int ask3(struct ui *u, const char *title, const char *text, const char *yes, const char *other);

// pix.c
struct image;
// a small picture of a picture file, NULL until it is ready
struct image *pix_thumb(const char *path, time_t changed, off_t size);
void pix_thumb_tick(void);               // once per frame, before the first pix_thumb()
int pix_to_clip(const struct image *m);  // puts a picture on the clipboard, as a file; 0 or -1
const char *clip_picture(void);          // the path of a copied picture, or NULL

// grab.c: the frozen screen, on which a part is chosen
enum { GRAB_AREA, GRAB_WINDOW, GRAB_ALL };
// takes over the picture; done: an empty box when it was cancelled; delay: look again after so many seconds
void grab_open(
    struct image *screen, const char *verb, int mode, bool delays, void (*done)(struct box b, int mode, int delay));
struct image *grab_screen(void);  // the picture given to grab_open(), until done() has returned

// zones.c
struct zone {
    const char *city, *country, *tz;
};

extern const struct zone zones[];
extern const int nzones;
struct tm zone_time(const char *tz, time_t t);
const char *zone_offset(const struct tm *m);
int zone_list(struct ui *u, struct rect r, struct scroll *sc, char *query, int qsize, const char *current);

// settings.c
void theme_preview(struct ui *u, struct rect r, const struct global_theme *g);  // a small desktop in this theme

// terminal.c
struct scheme {
    const char *name;
    u32 fg, bg, cur, c[16];
};

extern const struct scheme term_schemes[];
extern const int nterm_schemes;
struct term;                                               // a terminal inside another app
struct term *term_open(const char *dir, const char *cmd);  // runs cmd (NULL: a shell) in dir
void term_view(struct ui *u, struct rect r, struct term *t);
bool term_running(const struct term *t, int *code);
void term_stop(struct term *t);
void term_close(struct term *t);
char *term_text(struct term *t);  // everything it has printed, malloc'ed
