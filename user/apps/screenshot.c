// SPDX-License-Identifier: GPL-3.0-or-later
// Screenshot: freezes the screen, lets a part of it be chosen, saves it and offers what usually comes next.
#include "pix.h"
#include <sys/timerfd.h>

static struct win *win;
static struct image *shot;
static struct view V;
static char path[PATH_MAX];
static struct picker pick;
static int last_mode;
static void begin(void);

static void later(int fd, void *d) {
    (void)d;
    u64 n;
    if (read(fd, &n, 8) != 8) return;
    app_watch(fd, NULL, NULL);
    close(fd);
    begin();
}

static void begin_in(double s) {
    app_hold(true);
    int f = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
    struct itimerspec t = { .it_value = { (time_t)s, (long)((s - (time_t)s) * 1e9) } };
    timerfd_settime(f, 0, &t, NULL);
    app_watch(f, later, NULL);
}

static void frame(struct ui *u, void *data);

static void got(struct box b, int mode, int delay) {
    last_mode = mode;
    if (delay) {
        begin_in(delay);
        return;
    }
    app_hold(false);
    if (b.x1 <= b.x0) return;
    image_free(shot);
    shot = pix_crop(grab_screen(), b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
    if (!shot) return;
    for (size_t i = 0, n = (size_t)shot->w * shot->h; i < n; i++) shot->px[i] |= 0xFF000000;
    view_drop(&V);
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/Pictures", home_dir());
    mkdirs(dir);
    time_t t = time(NULL);
    char n[64];
    strftime(n, sizeof(n), "Screenshot %Y-%m-%d %H.%M.%S.png", localtime(&t));
    snprintf(path, sizeof(path), "%s", free_name(dir, n));
    play_sound("screenshot");
    if (pix_save(shot, path, 95)) {
        notify("The screenshot could not be saved", strerror(errno), "warning");
        *path = 0;
    }
    if (!win) win = win_open("Screenshot", "screenshot", 640, 480, 0, frame, NULL);
    else win_redraw(win);
}

static void begin(void) {
    struct image *m = capture_screen(0, 0, 0, 0, false);
    if (!m) {
        notify("Screenshot", "The screen could not be read.", "warning");
        app_hold(false);
        return;
    }
    grab_open(m, "Take picture", last_mode, true, got);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (!shot) return;
    struct rect r = header(u, "Screenshot", sfmt("%d × %d pixels", shot->w, shot->h)), f = cut_bottom(&r, 58);
    fill(u->c, f, T.side);
    fill(u->c, R(f.x, f.y, f.w, 1 / u->c->s), T.line);
    f = inset2(f, 14, 12);
    fill(u->c, r, T.dark ? RGB(0x101116) : RGB(0xE4E6EC));
    struct rect a = inset(r, 20);
    float k = MIN(1, MIN(a.w / shot->w, a.h / shot->h));
    struct rect p = center(a, shot->w * k, shot->h * k);
    shadow(u->c, p, 4, 16, 6, 0x60000000);
    view_draw(u->c, &V, shot, p, false);
    bool can = *path;
    if (button(u, cut_left(&f, 82), "copy|Copy", 0) || ui_key(u, M_CTRL, 'C'))
        say(pix_to_clip(shot) ? "The picture could not be copied." : "Copied", false);
    cut_left(&f, 8);
    if (button(u, cut_left(&f, 78), "brush|Edit", can ? 0 : B_OFF) || (can && ui_key(u, 0, 'E')))
        launch(sfmt("paint %s", shell_quote(path)));
    cut_left(&f, 8);
    if (button(u, cut_left(&f, 96), "save|Save as…", 0) || ui_key(u, M_CTRL, 'S')) {
        pick = (struct picker){ .open = true, .save = true, .title = "Save the screenshot" };
        snprintf(pick.dir, sizeof(pick.dir), "%s/Pictures", home_dir());
        snprintf(pick.name, sizeof(pick.name), "%s", *path ? base_name(path) : "Screenshot.png");
    }
    if (button(u, cut_right(&f, 90), "camera|New", B_PRIMARY) || ui_key(u, M_CTRL, 'N')) {
        win_close(win);
        win = NULL;
        begin_in(0.35);
        return;
    }
    cut_right(&f, 8);
    if (icon_button(u, cut_right(&f, 34), "trash", "Delete (Del)", can ? 0 : B_OFF) ||
        (can && ui_key(u, 0, KEY_DELETE))) {
        if (trash_file(path)) say(strerror(errno), true);
        else {
            play_sound("trash");
            win_close(win);
        }
    }
    cut_right(&f, 4);
    if (icon_button(u, cut_right(&f, 34), "folder", "Show in its folder", can ? 0 : B_OFF))
        launch(sfmt("files %s", shell_quote(path)));
    if (filepick(u, &pick)) {
        char q[PATH_MAX];
        snprintf(q, sizeof(q), "%s", pick.path);
        if (!ext_in(q, "png jpg jpeg bmp")) strncat(q, ".png", sizeof(q) - strlen(q) - 1);
        if (pix_save(shot, q, 93)) say(sfmt("The picture could not be saved: %s", strerror(errno)), true);
        else {
            if (*path && strcmp(path, q)) unlink(path);
            snprintf(path, sizeof(path), "%s", q);
            say(sfmt("Saved as “%s”", base_name(q)), false);
        }
    } else if (!pick.open && ui_key(u, 0, KEY_ESC)) win_close(win);
    say_frame(u);
}

int app_screenshot(int argc, char **argv) {
    last_mode = argc > 1 && !strcmp(argv[1], "--window") ? GRAB_WINDOW
        : argc > 1 && !strcmp(argv[1], "--screen")       ? GRAB_ALL
                                                         : GRAB_AREA;
    app_connect("screenshot");
    app_hold(true);
    begin();
    return app_run();
}
