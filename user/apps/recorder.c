// SPDX-License-Identifier: GPL-3.0-or-later
// Screen Recorder: films the screen as Motion JPEG in an AVI file, which every system can play. Pictures are packed by
// several threads; a picture that looks like the one before costs nothing.
#include "media.h"
#include "pix.h"
#include <sys/timerfd.h>

enum { READY, COUNT, REC, DONE };
enum { SND_NONE, SND_MIX, SND_MIC, SND_BOTH };
enum { NJ = 6 };
static struct win *win;
static int state, what, sound, quality = 1;
static bool paused;
static int with_pointer = 1;
static double count_to;
static struct box area;
static char path[PATH_MAX], trouble[200];
static bool has_mic, has_mix;
static struct avi *avi;
static int fps = 15, tick_fd = -1;
static u64 frames, lost;
static struct image *before, *first;
static struct view V;
static double took;
static u64 size_;

// jobs in their order; st: 0 to be packed, 1 being packed, 2 ready
static struct job {
    struct image *im;
    void *d;
    size_t n;
    int st;
} J[NJ];

static int jh, jc;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, wr = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work = PTHREAD_COND_INITIALIZER, idle = PTHREAD_COND_INITIALIZER;
static pthread_t th[3];
static int nth;
static bool quitting, failed;
static struct ear ear[2];
static u64 heard;
static float level;

static void write_ready(void) {  // whoever finishes a picture writes all that are due; one at a time
    pthread_mutex_lock(&wr);
    for (;;) {
        pthread_mutex_lock(&mu);
        struct job j = J[jh];
        bool due = jc && j.st == 2;
        if (due) {
            jh = (jh + 1) % NJ;
            jc--;
            pthread_cond_broadcast(&idle);
        }
        pthread_mutex_unlock(&mu);
        if (!due) break;
        if (avi_picture(avi, j.d, j.n)) failed = true;
        free(j.d);
    }
    pthread_mutex_unlock(&wr);
}

static void *pack(void *a) {
    (void)a;
    for (;;) {
        pthread_mutex_lock(&mu);
        int k = -1;
        for (;;) {
            for (int i = 0; i < jc && k < 0; i++)
                if (J[(jh + i) % NJ].st == 0) k = (jh + i) % NJ;
            if (k >= 0 || quitting) break;
            pthread_cond_wait(&work, &mu);
        }
        if (k < 0) {
            pthread_mutex_unlock(&mu);
            return NULL;
        }
        struct job *j = &J[k];
        j->st = 1;
        struct image *m = j->im;
        pthread_mutex_unlock(&mu);
        static const int Q[] = { 60, 80, 95 };
        size_t n = 0;
        void *d = m ? image_jpeg(m, Q[quality], &n) : NULL;
        image_free(m);
        pthread_mutex_lock(&mu);
        j->d = d;
        j->n = d ? n : 0;
        j->im = NULL;
        j->st = 2;
        pthread_mutex_unlock(&mu);
        write_ready();
    }
}

static void push(struct image *m) {
    pthread_mutex_lock(&mu);
    J[(jh + jc++) % NJ] = (struct job){ .im = m, .st = m ? 0 : 2 };
    pthread_cond_signal(&work);
    pthread_mutex_unlock(&mu);
    frames++;
    if (!m) write_ready();
}

static void write_sound(bool all) {  // as much sound as belongs to the pictures so far; gaps become silence
    if (!sound) return;
    i64 want = (i64)(frames * (u64)RATE / fps) - (all ? 0 : RATE / 5) - (i64)heard;
    i16 o[1024];
    float top = 0;
    while (want > 0) {
        int n = MIN(want, 1024);
        for (int i = 0; i < n; i++) {
            int v = ear_next(&ear[0]) + ear_next(&ear[1]);
            o[i] = CLAMP(v, -32768, 32767);
            top = MAX(top, abs(v) / 32768.f);
        }
        pthread_mutex_lock(&wr);
        if (avi_sound(avi, o, n)) failed = true;
        pthread_mutex_unlock(&wr);
        heard += n;
        want -= n;
    }
    level = MAX(top, level * 0.85f);
    ear_catch_up(&ear[0]);
    ear_catch_up(&ear[1]);
}

static void stop(const char *why) {
    if (state != REC) return;
    app_watch(tick_fd, NULL, NULL);
    close(tick_fd);
    tick_fd = -1;
    pthread_mutex_lock(&mu);
    while (jc) pthread_cond_wait(&idle, &mu);
    quitting = true;
    pthread_cond_broadcast(&work);
    pthread_mutex_unlock(&mu);
    for (int i = 0; i < nth; i++) pthread_join(th[i], NULL);
    nth = 0;
    quitting = false;
    for (int k = 0; k < 2; k++) { ear_listen(&ear[k], !paused); }
    write_sound(true);
    for (int k = 0; k < 2; k++)
        if (ear[k].fd >= 0) {
            close(ear[k].fd);
            ear[k].fd = -1;
        }
    size_ = avi_size(avi);
    took = frames / (double)fps;
    if (avi_close(avi)) failed = true;
    avi = NULL;
    image_free(before);
    before = NULL;
    view_drop(&V);
    state = DONE;
    capture_without_me(false);
    if (failed) snprintf(trouble, sizeof(trouble), "Not everything could be written. The disk may be full.");
    else snprintf(trouble, sizeof(trouble), "%s", why ? why : "");
    if (why || failed) notify("The recording has ended", trouble, "video");
    if (win) win_redraw(win);
}

static void tick(int fd, void *d) {
    (void)d;
    u64 n;
    if (read(fd, &n, 8) != 8) return;
    for (int k = 0; k < 2; k++) ear_listen(&ear[k], !paused);
    if (paused) return;
    pthread_mutex_lock(&mu);
    int room = NJ - jc;
    pthread_mutex_unlock(&mu);
    // missed: the picture before stands a little longer
    for (; n > 1; n--) {
        if (room > 1) {
            push(NULL);
            room--;
        } else {
            lost++;
            pthread_mutex_lock(&mu);
            while (jc == NJ) pthread_cond_wait(&idle, &mu);
            pthread_mutex_unlock(&mu);
            push(NULL);
        }
    }
    pthread_mutex_lock(&mu);
    while (jc == NJ) pthread_cond_wait(&idle, &mu);
    pthread_mutex_unlock(&mu);
    struct image *m = capture_screen(area.x0, area.y0, area.x1 - area.x0, area.y1 - area.y0, with_pointer);
    if (m && before && m->w == before->w && m->h == before->h && !memcmp(m->px, before->px, (size_t)m->w * m->h * 4)) {
        image_free(m);
        m = NULL;
    }
    if (m) {
        image_free(before);
        before = pix_copy(m);
        if (!first) first = pix_copy(m);
    }
    push(m);
    write_sound(false);
    if (failed) stop(NULL);
    else if (avi_size(avi) > 3700000000u) stop("A film can have 3.7 GB at most.");
    win_redraw(win);
}

static void start(void) {
    char dir[PATH_MAX], n[64];
    snprintf(dir, sizeof(dir), "%s/Videos", home_dir());
    mkdirs(dir);
    time_t t = time(NULL);
    strftime(n, sizeof(n), "Screen %Y-%m-%d %H.%M.%S.avi", localtime(&t));
    snprintf(path, sizeof(path), "%s", free_name(dir, n));
    int w = area.x1 - area.x0, h = area.y1 - area.y0;
    if (!(avi = avi_create(path, w, h, fps, sound))) {
        state = READY;
        say(sfmt("The film cannot be written: %s", strerror(errno)), true);
        return;
    }
    failed = paused = false;
    frames = lost = heard = 0;
    level = 0;
    image_free(first);
    first = NULL;
    jh = jc = 0;
    for (int k = 0; k < 2; k++) {
        ear[k].head = ear[k].tail = 0;
        ear[k].fd = sound & (k ? SND_MIC : SND_MIX)
            ? open(k ? "/dev/audio" : "/dev/audiomix", O_RDONLY | O_NONBLOCK | O_CLOEXEC)
            : -1;
    }
    int c = CLAMP((int)sysconf(_SC_NPROCESSORS_ONLN) - 1, 1, 3);
    for (int i = 0; i < c; i++)
        if (!pthread_create(&th[nth], NULL, pack, NULL)) nth++;
    if (!nth) {
        avi_close(avi);
        avi = NULL;
        unlink(path);
        state = READY;
        say("There is not enough memory.", true);
        return;
    }
    capture_without_me(true);
    state = REC;
    tick_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    long ns = 1000000000L / fps;
    struct itimerspec s = { { 0, ns }, { 0, ns } };
    timerfd_settime(tick_fd, 0, &s, NULL);
    app_watch(tick_fd, tick, NULL);
}

static void begin(struct box b) {
    b.x1 -= (b.x1 - b.x0) & 1;
    b.y1 -= (b.y1 - b.y0) & 1;
    if (b.x1 - b.x0 < 16 || b.y1 - b.y0 < 16) return;
    area = b;
    state = COUNT;
    count_to = now_s() + 3;
    if (win) win_redraw(win);
}

static void frame(struct ui *u, void *data);

static void show(void) {
    if (!win) win = win_open("Screen Recorder", "recorder", 480, 356, W_FIXED, frame, NULL);
}

static void chosen(struct box b, int mode, int delay) {
    (void)mode;
    (void)delay;
    show();
    app_hold(false);
    if (b.x1 > b.x0) begin(b);
}

static struct image *whole;

static void look(int fd, void *d) {
    (void)d;
    u64 n;
    if (fd >= 0) {
        if (read(fd, &n, 8) != 8) return;
        app_watch(fd, NULL, NULL);
        close(fd);
    }
    whole = capture_screen(0, 0, 0, 0, false);
    if (!whole) {
        show();
        app_hold(false);
        say("The screen cannot be read.", true);
        return;
    }
    grab_open(whole, "Record this", what == 1 ? GRAB_AREA : GRAB_WINDOW, false, chosen);
}

static void go(void) {
    if (what == 0) {
        struct image *m = capture_screen(0, 0, 0, 0, false);
        if (!m) {
            say("The screen cannot be read.", true);
            return;
        }
        struct box b = { 0, 0, m->w, m->h };
        image_free(m);
        begin(b);
        return;
    }
    // after its window has left the screen
    app_hold(true);
    win_close(win);
    win = NULL;
    int f = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
    struct itimerspec t = { .it_value = { 0, 300000000 } };
    timerfd_settime(f, 0, &t, NULL);
    app_watch(f, look, NULL);
}

static const char *time_str(double t) {
    int s = (int)t;
    return s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : sfmt("%d:%02d", s / 60, s % 60);
}

static void row(struct ui *u, struct rect *r, const char *name, struct rect *c) {
    struct rect l = cut_top(r, 34);
    cut_top(r, 8);
    label(u, cut_left(&l, 96), name, A_LEFT);
    *c = l;
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect r = header(u, "Screen Recorder", state == REC ? "Recording" : ""), c;
    r = inset2(r, 20, 14);
    if (state == READY) {
        row(u, &r, "Record", &c);
        segmented(u, c, "display:Screen|crop:Area|window:Window", &what);
        row(u, &r, "Sound", &c);
        if (!has_mix) {
            text_in(u->c, c, A_LEFT, F_REG, T.fs, "There is no sound device", T.dim);
            sound = 0;
        } else if (!has_mic) {
            static int two;
            two = sound != 0;
            if (segmented(u, c, "None|Computer", &two)) sound = two;
        } else segmented(u, c, "None|Computer|Microphone|Both", &sound);
        static int f = 1;
        static const int F[] = { 10, 15, 25 };
        row(u, &r, "Motion", &c);
        if (segmented(u, c, "10 fps|15 fps|25 fps", &f)) fps = F[f];
        row(u, &r, "Quality", &c);
        segmented(u, c, "Small file|Good|Best", &quality);
        struct rect k = cut_top(&r, 28);
        cut_left(&k, 96);
        checkbox(u, k, "Show the mouse pointer", &with_pointer);
        struct rect b = cut_bottom(&r, 40);
        if (button(u, center(b, 190, 40), "record|Start recording", B_PRIMARY) || ui_accept(u)) go();
    } else if (state == COUNT) {
        double t = count_to - now_s();
        if (t <= 0) {
            start();
            u->again = true;
            return;
        }
        float a = t - floor(t);
        struct rect b = cut_bottom(&r, 36);
        disc(u->c, u->w / 2, r.y + r.h / 2, 66 + 10 * a, alpha(T.accent, 0.12f + 0.1f * a));
        text_in(u->c, r, A_CENTER, F_BOLD, 64, sfmt("%d", (int)ceil(t)), T.accent);
        if (button(u, center(b, 110, 36), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) state = READY;
        ui_wake(u, 0.03);
    } else if (state == REC) {
        double t = frames / (double)fps;
        struct rect b = cut_bottom(&r, 44), z = cut_top(&r, 90);
        float on = paused ? 0.35f : 0.6f + 0.4f * cosf(u->t * 4);
        float w = text_w(F_BOLD, 46, time_str(t));
        disc(u->c, z.x + z.w / 2 - w / 2 - 24, z.y + z.h / 2 + 2, 8, alpha(T.bad, on));
        text_in(u->c, z, A_CENTER, F_BOLD, 46, time_str(t), T.text);
        text_in(u->c, cut_top(&r, 22), A_CENTER, F_REG, T.fs,
            sfmt("%s, %d × %d%s", size_str(avi_size(avi)), area.x1 - area.x0, area.y1 - area.y0,
                paused ? ", paused" : ""),
            T.dim);
        if (sound) {
            cut_top(&r, 14);
            struct rect l = cut_top(&r, 18);
            l = center(l, 220, 18);
            icon(u->c, sound & SND_MIC ? "mic" : "volume", R(l.x, l.y, 18, 18), T.dim);
            progress(u, R(l.x + 28, l.y + 6, l.w - 28, 6), clampf(sqrtf(level), 0, 1));
        }
        text_in(
            u->c, cut_bottom(&r, 30), A_CENTER, F_REG, T.fs - 1, "This window does not appear in the film.", T.faint);
        struct rect p = center(b, 260, 44);
        if (button(u, cut_left(&p, 126), "square|Stop", B_DANGER) || ui_key(u, 0, KEY_ESC)) {
            stop(NULL);
            return;
        }
        if (button(u, cut_right(&p, 126), paused ? "play|Continue" : "pause|Pause", 0) || ui_key(u, 0, ' '))
            paused = !paused;
        ui_wake(u, 0.1);
    } else {
        struct rect b = cut_bottom(&r, 36), i = cut_bottom(&r, *trouble ? 58 : 40);
        cut_bottom(&r, 10);
        if (first) {
            float k = MIN(1, MIN(r.w / first->w, r.h / first->h));
            struct rect p = center(r, first->w * k, first->h * k);
            view_draw(u->c, &V, first, p, false);
            round_line(u->c, p, 0, 1, T.line);
        }
        text_in(u->c, cut_top(&i, 20), A_CENTER, F_MED, T.fs, base_name(path), T.text);
        text_in(u->c, cut_top(&i, 18), A_CENTER, F_REG, T.fs - 1,
            sfmt("%s, %s, in the folder Videos", time_str(took), size_str(size_)), T.dim);
        if (*trouble) text_in(u->c, i, A_CENTER, F_REG, T.fs - 1, trouble, T.bad);
        if (button(u, cut_left(&b, 82), "play|Play", B_PRIMARY)) launch(sfmt("video %s", shell_quote(path)));
        cut_left(&b, 8);
        if (button(u, cut_left(&b, 92), "folder|Folder", 0)) launch(sfmt("files %s", shell_quote(path)));
        cut_left(&b, 8);
        static bool sure;
        if (icon_button(u, cut_left(&b, 36), "trash", "Delete the film", 0)) sure = true;
        if (button(u, cut_right(&b, 130), "restart|New recording", 0)) {
            state = READY;
            *trouble = 0;
        }
        if (sure) {
            int k = confirm(u, "Delete this film?", base_name(path), "Delete", "Keep it", B_DANGER);
            if (k) sure = false;
            if (k == 1) {
                if (trash_file(path)) say(strerror(errno), true);
                else {
                    play_sound("trash");
                    state = READY;
                }
            }
        }
    }
    say_frame(u);
}

int app_recorder(int argc, char **argv) {
    prefs_load();
    int f = open("/dev/audio", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    has_mic = f >= 0;
    if (f >= 0) close(f);
    f = open("/dev/audiomix", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    has_mix = f >= 0;
    if (f >= 0) close(f);
    ear[0].fd = ear[1].fd = -1;
    sound = has_mix ? SND_MIX : 0;
    show();
    (void)argc;
    (void)argv;
    int r = app_run();
    win = NULL;
    stop(NULL);
    return r;
}
