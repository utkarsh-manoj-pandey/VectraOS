// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Sound Recorder: the microphone, what the computer plays, or both. Goes straight to the disk, so that nothing
// is lost and the memory stays small. Recordings can be cut, renamed and converted.
#include <sys/ioctl.h>
#include "media.h"

int cam_ear(void);  // the microphone (camera.c)

enum { PEAK = RATE / 50, SRC_MIC = 1, SRC_MIX };  // one column of the wave: 20 ms

struct wave {  // the loudest sample of every column
    u8 *v;
    int n, cap;
    double secs;
};

static void wave_add(struct wave *w, int v) {
    if (w->n == w->cap) w->v = realloc(w->v, w->cap = w->cap ? w->cap * 2 : 4096);
    w->v[w->n++] = MIN(255, v >> 7);
}

// ---- recording ----------------------------------------------------------------------------------
static struct {
    pthread_t t;
    pthread_mutex_t m;
    volatile bool on, paused, stop, failed;
    int src, gain;
    bool clean;
    struct sndout *out;
    char path[PATH_MAX];
    struct wave w;
    u64 frames;
    float level;
    int mark[64], nmark;
} rec = { .m = PTHREAD_MUTEX_INITIALIZER, .src = SRC_MIC, .gain = 100 };

static struct ear ears[2];

static void *rec_run(void *a) {
    (void)a;
    i16 b[PEAK];
    float hp = 0, last = 0, gate = 0, quiet = 200;
    double t0 = now_s(), idle = t0;
    u64 sent = 0;
    while (!rec.stop) {
        usleep(15000);
        bool keep = !rec.paused;
        for (int k = 0; k < 2; k++) ear_listen(&ears[k], keep);
        u32 have = 0;
        for (int k = 0; k < 2; k++)
            if (ears[k].fd >= 0) have = MAX(have, ears[k].head - ears[k].tail);
        if (have) idle = now_s();
        else if (keep && now_s() - idle > 0.5) have = PEAK;  // a source that is silent sends nothing
        while (have >= PEAK) {
            int top = 0;
            for (int i = 0; i < PEAK; i++) {
                float v = (ears[0].fd >= 0 ? ear_next(&ears[0]) : 0) + (ears[1].fd >= 0 ? ear_next(&ears[1]) : 0);
                v *= rec.gain / 100.0f;
                if (rec.clean) {  // no rumble, and silence where nobody speaks
                    hp = 0.987f * (hp + v - last);
                    last = v;
                    v = hp;
                    float l = fabsf(v);
                    quiet += (l < quiet ? 0.0005f : 0.000004f) * (l - quiet) + (l < quiet ? 0 : 0.0006f);
                    float want = l > quiet * 4 + 60 ? 1 : 0.12f;
                    gate += (want - gate) * (want > gate ? 0.02f : 0.00008f);
                    v *= gate;
                }
                b[i] = CLAMP((int)v, -32768, 32767);
                top = MAX(top, abs(b[i]));
            }
            have -= PEAK;
            pthread_mutex_lock(&rec.m);
            if (sndout_write(rec.out, b, PEAK)) rec.failed = rec.stop = true;
            wave_add(&rec.w, MIN(top, 32767));
            rec.frames += PEAK;
            if (rec.frames % RATE == 0 && sndout_keep(rec.out)) rec.failed = rec.stop = true;
            rec.level = top / 32768.0f;
            pthread_mutex_unlock(&rec.m);
            sent += PEAK;
        }
        for (int k = 0; k < 2; k++) ear_catch_up(&ears[k]);
    }
    (void)sent;
    (void)t0;
    return NULL;
}

// ---- the recordings -----------------------------------------------------------------------------
static struct take {
    char name[128];
    time_t at;
    off_t size;
    double secs;
} *list;

static int nlist, sel = -1;
static char dir[PATH_MAX], query[64], fresh_name[128];
static struct win *win;
static int format;  // 0 FLAC, 1 WAV
static struct scroll sc;
static const char *path_of(const char *n) { return sfmt("%s/%s", dir, n); }
static const char *marks_of(const char *n) { return sfmt("%s/.marks/%s", dir, n); }

static int newest(const void *a, const void *b) {
    const struct take *x = a, *y = b;
    return x->at != y->at ? (x->at < y->at ? 1 : -1) : strcmp(x->name, y->name);
}

static void load(const char *keep) {
    char k[128] = "";
    snprintf(k, sizeof(k), "%s", keep ? keep : sel >= 0 ? list[sel].name : "");
    nlist = 0;
    sel = -1;
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        struct stat s;
        if (*e->d_name == '.' || !ext_in(e->d_name, SONG_EXTS) || stat(path_of(e->d_name), &s)) continue;
        list = realloc(list, (nlist + 1) * sizeof(*list));
        struct take *t = &list[nlist++];
        struct tags g;
        *t = (struct take){
            .at = s.st_mtime, .size = s.st_size, .secs = tags_read(path_of(e->d_name), &g, NULL) ? g.secs : 0
        };
        snprintf(t->name, sizeof(t->name), "%s", e->d_name);
    }
    if (d) closedir(d);
    if (nlist) qsort(list, nlist, sizeof(*list), newest);
    for (int i = 0; i < nlist; i++)
        if (!strcmp(list[i].name, k)) sel = i;
}

// ---- playing ------------------------------------------------------------------------------------
static struct {
    pthread_t t;
    pthread_mutex_t m;
    bool run;  // the thread exists
    volatile bool play, stop, over;
    volatile double seek, at;
    volatile float speed, volume;
    struct track *in;
    struct wave w;
    double secs;
    float a, b;  // the chosen part, 0..1
    float mark[64];
    int nmark;
} pl = { .m = PTHREAD_MUTEX_INITIALIZER, .speed = 1, .volume = 0.9f, .seek = -1 };

static struct task scan;

static void *pl_run(void *x) {
    (void)x;
    struct aout o;
    struct stretch st = { 0 };
    static float in[2048], out[2048 * 4];
    static i16 pcm[2048 * 4];
    if (!aout_open(&o)) {
        pl.over = true;
        return NULL;
    }
    float vol = -1;
    double pos = pl.at;
    while (!pl.stop) {
        if (pl.seek >= 0) {
            aout_flush(&o);
            track_seek(pl.in, pos = pl.seek);
            pl.at = pos;
            pl.seek = -1;
            stretch_reset(&st);
        }
        if (vol != pl.volume) aout_volume(&o, vol = pl.volume);
        if (!pl.play) {
            usleep(20000);
            continue;
        }
        int n = track_read(pl.in, in, 1024);
        double end = pl.b > pl.a ? pl.b * pl.secs : 1e9;
        if (n <= 0 || pos >= end) {
            while (!pl.stop && pl.seek < 0 && aout_delay(&o) > 0.02) usleep(10000);
            if (pl.stop || pl.seek >= 0) continue;
            pl.play = false;
            pl.over = true;
            track_seek(pl.in, pos = pl.b > pl.a ? pl.a * pl.secs : 0);
            pl.at = pos;
            win_redraw(win);
            continue;
        }
        pos += n / (double)RATE;
        int k = stretch_run(&st, in, n, pl.speed, out, 4096);
        for (int i = 0; i < k * 2; i++) pcm[i] = CLAMP((int)(out[i] * 32767), -32768, 32767);
        aout_write(&o, pcm, k);
        pl.at = MAX(0, pos - aout_delay(&o) * pl.speed);
    }
    aout_flush(&o);
    aout_close(&o);
    free(st.in);
    return NULL;
}

static void pl_close(void) {
    if (scan.state) {
        scan.stop = true;
        pthread_join(scan.t, NULL);
        scan.state = 0;
    }
    if (pl.run) {
        pl.stop = true;
        pthread_join(pl.t, NULL);
        pl.run = false;
    }
    if (pl.in) track_close(pl.in);
    pl.in = NULL;
    pl.play = pl.stop = false;
    pl.at = 0;
    pl.seek = -1;
    pl.w.n = 0;
    pl.a = pl.b = 0;
}

static void scan_fn(struct task *t) {  // the wave of a finished recording
    struct track *k = track_open(t->arg);
    float b[PEAK * 2];
    int n, i = 0;
    while (k && !t->stop && (n = track_read(k, b, PEAK)) > 0) {
        float m = 0;
        for (int j = 0; j < n * 2; j++) m = MAX(m, fabsf(b[j]));
        pthread_mutex_lock(&pl.m);
        wave_add(&pl.w, MIN((int)(m * 32767), 32767));
        pthread_mutex_unlock(&pl.m);
        if (!(++i & 1023)) task_wake(t);
    }
    if (k) track_close(k);
}

static void scan_done(struct task *t) { free(t->arg); }

static void pick(int i) {
    pl_close();
    sel = i;
    if (i < 0) return;
    pl.in = track_open(path_of(list[i].name));
    if (!pl.in) return;
    pl.secs = track_secs(pl.in);
    list[i].secs = pl.secs;
    pl.run = !pthread_create(&pl.t, NULL, pl_run, NULL);
    pl.nmark = 0;
    FILE *f = fopen(marks_of(list[i].name), "re");
    while (f && pl.nmark < LEN(pl.mark) && fscanf(f, "%f", &pl.mark[pl.nmark]) == 1) pl.nmark++;
    if (f) fclose(f);
    scan = (struct task){ 0 };
    task_start(&scan, scan_fn, scan_done, strdup(path_of(list[i].name)));
}

static void play(void) {
    if (!pl.run) return;
    if (!pl.play && pl.b > pl.a && (pl.at < pl.a * pl.secs - 0.05 || pl.at >= pl.b * pl.secs - 0.05))
        pl.seek = pl.a * pl.secs;
    pl.over = false;
    pl.play = !pl.play;
}

// ---- cutting and converting ---------------------------------------------------------------------
struct job {
    char from[PATH_MAX], to[PATH_MAX];
    double a, b;  // this part
    bool without, over;
    int loud;  // percent, 0 = as loud as it can be
};

static struct task work;

static void work_fn(struct task *t) {
    struct job *j = t->arg;
    float b[2048];
    i16 o[2048];
    float k = j->loud / 100.0f;
    int n;
    struct track *in = track_open(j->from);
    if (in && !j->loud) {
        float top = 0;
        while (!t->stop && (n = track_read(in, b, 1024)) > 0)
            for (int i = 0; i < n * 2; i++) top = MAX(top, fabsf(b[i]));
        k = top > 0.001f ? 0.97f / top : 1;
        track_seek(in, 0);
    }
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%.*s.part%s", (int)(strrchr(j->to, '.') - j->to), j->to, strrchr(j->to, '.'));
    struct sndout *out = in ? sndout_open(tmp, 1) : NULL;
    u64 at = 0, a = j->a * RATE, e = j->b * RATE, all = MAX(1, track_secs(in) * RATE);
    bool ok = out != NULL;
    while (ok && !t->stop && (n = track_read(in, b, 1024)) > 0) {
        int m = 0;
        for (int i = 0; i < n; i++, at++)
            if ((at >= a && at < e) != j->without)
                o[m++] = CLAMP((int)lrintf((b[i * 2] + b[i * 2 + 1]) / 2 * k * 32768), -32768, 32767);
        if (m && sndout_write(out, o, m)) ok = false;
        t->progress = (float)at / all;
    }
    if (out && sndout_close(out)) ok = false;
    if (in) track_close(in);
    if (!ok || t->stop || rename(tmp, j->to)) {
        snprintf(t->note, sizeof(t->note), "%s", t->stop ? "Stopped" : strerror(errno));
        unlink(tmp);
        t->stop = true;
    } else if (j->over) {
        if (strcmp(j->from, j->to)) unlink(j->from);
        if (j->a > 0 || j->b < 1e8) unlink(marks_of(base_name(j->from)));  // they would point to other places
    }
}

static void work_done(struct task *t) {
    struct job *j = t->arg;
    if (t->stop) say(t->note, true);
    else {
        snprintf(fresh_name, sizeof(fresh_name), "%s", base_name(j->to));
        load(fresh_name);
        pick(sel);
        say(j->over ? "Done" : sfmt("Saved as %s", fresh_name), false);
    }
    free(j);
    t->state = 0;
}

static void start_job(bool without, bool over, int loud, const char *ext) {
    if (sel < 0 || work.state) return;
    struct job *j = calloc(1, sizeof(*j));
    snprintf(j->from, sizeof(j->from), "%s", path_of(list[sel].name));
    char stem[128];
    snprintf(stem, sizeof(stem), "%s", list[sel].name);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    if (!ext) ext = dot ? strrchr(list[sel].name, '.') + 1 : "flac";
    if (!ext_in(sfmt("x.%s", ext), "wav flac")) ext = "flac";
    if (over) snprintf(j->to, sizeof(j->to), "%s", path_of(sfmt("%s.%s", stem, ext)));
    else snprintf(j->to, sizeof(j->to), "%s", free_name(dir, sfmt("%s.%s", stem, ext)));
    bool part = pl.b > pl.a;
    j->a = part ? pl.a * pl.secs : 0;
    j->b = part ? pl.b * pl.secs : 1e9;
    if (!part) without = false;
    j->without = without;
    j->over = over;
    j->loud = loud;
    pl_close();
    work = (struct task){ 0 };
    task_start(&work, work_fn, work_done, j);
}

// ---- begin and end ------------------------------------------------------------------------------
static void rec_start(void) {
    if (rec.on) return;
    pl_close();
    sel = -1;
    for (int k = 0; k < 2; k++) ears[k].head = ears[k].tail = 0;
    ears[0].fd = rec.src & SRC_MIC ? cam_ear() : -1;
    ears[1].fd = rec.src & SRC_MIX ? open("/dev/audiomix", O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    if (ears[0].fd < 0 && ears[1].fd < 0) {
        say("There is no microphone. Plug one in, or record what the computer plays.", true);
        return;
    }
    mkdirs(dir);
    char n[96];
    time_t t = time(NULL);
    strftime(n, sizeof(n), format ? "Recording %Y-%m-%d %H.%M.wav" : "Recording %Y-%m-%d %H.%M.flac", localtime(&t));
    snprintf(rec.path, sizeof(rec.path), "%s", free_name(dir, n));
    rec.out = sndout_open(rec.path, 1);
    if (!rec.out) {
        say(sfmt("The recording cannot be saved: %s", strerror(errno)), true);
        for (int k = 0; k < 2; k++)
            if (ears[k].fd >= 0) close(ears[k].fd);
        return;
    }
    rec.w.n = 0;
    rec.frames = 0;
    rec.nmark = 0;
    rec.level = 0;
    rec.stop = rec.paused = rec.failed = false;
    rec.on = true;
    pthread_create(&rec.t, NULL, rec_run, NULL);
}

static void rec_stop(void) {
    if (!rec.on) return;
    rec.stop = true;
    pthread_join(rec.t, NULL);
    for (int k = 0; k < 2; k++)
        if (ears[k].fd >= 0) close(ears[k].fd), ears[k].fd = -1;
    if (sndout_close(rec.out)) rec.failed = true;
    rec.on = false;
    if (rec.failed) say(sfmt("The disk is full or cannot be written: %s", strerror(errno)), true);
    if (rec.nmark) {
        mkdirs(sfmt("%s/.marks", dir));
        FILE *f = fopen(marks_of(base_name(rec.path)), "we");
        for (int i = 0; f && i < rec.nmark; i++) fprintf(f, "%.2f\n", rec.mark[i] / 50.0);
        if (f) fclose(f);
    }
    load(base_name(rec.path));
    pick(sel);
}

static void mark(void) {
    if (rec.on && rec.nmark < LEN(rec.mark)) rec.mark[rec.nmark++] = rec.w.n;
}

// ---- the window ---------------------------------------------------------------------------------
static const char *clock_str(double s, bool tenths) {
    int t = (int)s;
    const char *h = t >= 3600 ? sfmt("%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60) : sfmt("%d:%02d", t / 60, t % 60);
    return tenths ? sfmt("%s.%d", h, (int)(s * 10) % 10) : h;
}

struct wavepic {
    struct rect r;
    int n;
    float at, a, b;
    color col, dim, sel;
    u8 v[1024];
};

static void wave_draw(struct canvas *c, struct rect r, const u8 *v, int n, float at, float a, float b) {
    // two pixels for a column, one between them
    float y = r.y + r.h / 2;
    if (b > a) round_fill(c, R(r.x + a * r.w, r.y, (b - a) * r.w, r.h), 4, alpha(T.accent, 0.16f));
    for (int i = 0; i < n; i++) {
        float x = (i + 0.5f) / n, h = MAX(1, powf(v[i] / 255.0f, 0.6f) * r.h / 2 - 2);
        bool in = b <= a || (x >= a && x <= b);
        fill(c, R(r.x + x * r.w - 1, y - h, 2, 2 * h), x <= at ? T.accent : in ? T.dim : alpha(T.dim, 0.4f));
    }
}

static void level_bar(struct ui *u, struct rect r, float v) {
    round_fill(u->c, r, r.h / 2, T.hover);
    float k = v > 0.001f ? clampf(1 + log10f(v) / 2.6f, 0, 1) : 0;
    if (k > 0.02f) round_fill(u->c, R(r.x, r.y, r.w * k, r.h), r.h / 2, k > 0.96f ? T.bad : k > 0.8f ? T.warn : T.good);
}

static void recording(struct ui *u, struct rect r) {
    static u8 v[1024];
    int cols = CLAMP((int)(r.w - 40) / 3, 10, 1024), n;
    pthread_mutex_lock(&rec.m);
    n = MIN(rec.w.n, cols);
    if (n) memcpy(v, rec.w.v + rec.w.n - n, n);
    float l = rec.level;
    double s = rec.frames / (double)RATE;
    int from = rec.w.n - n;
    pthread_mutex_unlock(&rec.m);
    struct rect t = cut_top(&r, 90);
    text_in(u->c, R(t.x, t.y + 14, t.w, 50), A_CENTER, F_MED, 40, clock_str(s, true), T.text);
    text_in(u->c, R(t.x, t.y + 64, t.w, 20), A_CENTER, F_REG, T.fs, rec.paused ? "Paused" : "Recording",
        rec.paused ? T.warn : T.bad);
    struct rect b = cut_bottom(&r, 110), w = inset2(r, 20, 10);
    round_fill(u->c, w, T.rad, T.side);
    struct rect q = inset2(w, 0, 10);
    float x0 = q.x + q.w - n * 3;
    wave_draw(u->c, R(x0, q.y, n * 3, q.h), v, n, 2, 0, 0);
    for (int i = 0; i < rec.nmark; i++)
        if (rec.mark[i] >= from) {
            float x = x0 + (rec.mark[i] - from) * 3;
            fill(u->c, R(x, q.y, 1.5f, q.h), T.warn);
            text_in(u->c, R(x + 4, q.y, 40, 16), 0, F_MED, 11, sfmt("%d", i + 1), T.warn);
        }
    level_bar(u, R(w.x, b.y + 6, w.w, 6), rec.paused ? 0 : l);
    struct rect k = center(R(b.x, b.y + 20, b.w, 80), 280, 64);
    if (button(u, R(k.x, k.y + 12, 84, 40), "flag|Mark", 0) || ui_key(u, 0, 'M')) mark();
    struct rect m = R(k.x + 108, k.y, 64, 64);
    NOTE("button\tStop");
    int h = ui_hit(u, 50, m);
    disc(u->c, m.x + 32, m.y + 32, 32, h & H_HOVER ? mix(T.bad, 0xFFFFFFFF, 0.15f) : T.bad);
    round_fill(u->c, center(m, 22, 22), 5, 0xFFFFFFFF);
    tooltip(u, m, "Stop and save (Enter)");
    if (button(u, R(k.x + 196, k.y + 12, 100, 40), rec.paused ? "play|Continue" : "pause|Pause", 0) ||
        ui_key(u, 0, ' ')) {
        rec.paused = !rec.paused;
        u->again = true;
    }
    if (h & H_CLICK || ui_key(u, 0, KEY_ENTER) || ui_key(u, 0, 'R') || rec.stop) {
        rec_stop();
        u->again = true;
    }
    ui_wake(u, 0.04);
}

static void ready(struct ui *u, struct rect r) {
    struct rect b = center(R(r.x, r.y, r.w, r.h - 150), 120, 120);
    NOTE("button\tRecord");
    int h = ui_hit(u, 51, b);
    float a = ui_anim(u, 52, h & H_HOVER ? 1 : 0, 12);
    disc(u->c, b.x + 60, b.y + 60, 60, alpha(T.bad, 0.16f + 0.1f * a));
    disc(u->c, b.x + 60, b.y + 60, 44 + 3 * a, T.bad);
    icon(u->c, "mic", center(b, 36, 36), 0xFFFFFFFF);
    tooltip(u, b, "Record (R)");
    text_in(u->c, R(r.x, b.y + 130, r.w, 24), A_CENTER, F_MED, T.fs + 2, "Press to record", T.text);
    if (h & H_CLICK || (!u->focus && ui_key(u, 0, 'R'))) {
        rec_start();
        u->again = true;
        return;
    }
    struct rect o = center(R(r.x, r.y + r.h - 168, r.w, 156), MIN(430, r.w - 24), 150), l;
    card(u, o);
    o = inset2(o, 14, 8);
    int s = rec.src - 1;
    l = cut_top(&o, 34);
    label(u, l, "Record", 0);
    if (dropdown(u, inset2(cut_right(&l, 210), 0, 2), "Microphone|What the computer plays|Both together", &s))
        rec.src = s + 1;
    l = cut_top(&o, 34);
    label(u, l, "Save as", 0);
    dropdown(u, inset2(cut_right(&l, 210), 0, 2), "FLAC, without loss, small|WAV, for every program", &format);
    l = cut_top(&o, 34);
    label(u, l, "Louder", 0);
    float g = rec.gain;
    text_in(u->c, cut_right(&l, 48), A_RIGHT, F_MED, T.fs, sfmt("%d%%", rec.gain), T.dim);
    if (slider(u, cut_right(&l, 162), &g, 50, 400)) rec.gain = (int)(g / 10 + 0.5f) * 10;
    l = cut_top(&o, 32);
    label(u, l, "Remove rumble and noise", 0);
    int c = rec.clean;
    if (toggle(u, cut_right(&l, 44), &c)) rec.clean = c;
}

static bool renaming, asking;
static char nname[128];

static void playing(struct ui *u, struct rect r) {
    static u8 v[1024];
    struct take *k = &list[sel];
    struct rect t = cut_top(&r, 66);
    char stem[128];
    snprintf(stem, sizeof(stem), "%s", k->name);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    struct rect x = inset2(cut_right(&t, 150), 12, 16);
    if (icon_button(u, cut_right(&x, 34), "trash", "Move to the trash", 0)) asking = true;
    if (icon_button(u, cut_right(&x, 34), "edit", "Another name (F2)", 0) || ui_key(u, 0, KEY_F2)) {
        renaming = true;
        snprintf(nname, sizeof(nname), "%s", stem);
    }
    if (icon_button(u, cut_right(&x, 34), "folder", "Show in Files", 0)) launch(sfmt("files %s", shell_quote(dir)));
    text_in(u->c, R(t.x + 20, t.y + 12, t.w - 20, 26), 0, F_BOLD, T.fs + 4, stem, T.text);
    text_in(u->c, R(t.x + 20, t.y + 38, t.w - 20, 20), 0, F_REG, T.fs - 1,
        sfmt("%s, %s, %s", when_str(k->at), pl.in ? track_info(pl.in) : "", size_str(k->size)), T.dim);
    if (!pl.in) {
        empty_state(u, r, "warning", "This recording cannot be played", "The file is damaged or empty.");
        return;
    }
    struct rect b = cut_bottom(&r, 150), w = inset2(r, 20, 8);
    round_fill(u->c, w, T.rad, T.side);
    struct rect q = inset2(w, 10, 10);
    int cols = CLAMP((int)q.w / 3, 10, 1024);
    double at = pl.at;
    pthread_mutex_lock(&pl.m);
    int all = MAX((int)(pl.secs * 50), 1);
    for (int i = 0; i < cols; i++) {
        int a = (int)((i64)all * i / cols), e = MAX(a + 1, (int)((i64)all * (i + 1) / cols)), m = 0;
        for (int j = a; j < e && j < pl.w.n; j++) m = MAX(m, pl.w.v[j]);
        v[i] = m;
    }
    pthread_mutex_unlock(&pl.m);
    wave_draw(u->c, q, v, cols, pl.secs > 0 ? at / pl.secs : 0, pl.a, pl.b);
    fill(u->c, R(q.x + q.w * (pl.secs > 0 ? clampf(at / pl.secs, 0, 1) : 0) - 1, w.y + 4, 2, w.h - 8), T.accent);
    for (int i = 0; i < pl.nmark && pl.secs > 0; i++) {
        struct rect f = R(q.x + q.w * pl.mark[i] / pl.secs - 7, w.y + 3, 18, 18);
        fill(u->c, R(f.x + 7, w.y + 4, 1.5f, w.h - 8), T.warn);
        if (icon_button(u, f, "flag", sfmt("Mark at %s", clock_str(pl.mark[i], true)), 0))
            pl.seek = pl.mark[i], u->again = true;
    }
    NOTE("wave\t%s", k->name);
    int h = ui_hit(u, 60, w);
    static float a0;
    float here = clampf((u->mx - q.x) / q.w, 0, 1);
    if (h & H_PRESS) a0 = here;
    if (h & H_DOWN && fabsf(u->mx - u->press_x) > 4) pl.a = MIN(a0, here), pl.b = MAX(a0, here);
    else if (h & H_CLICK) {
        if (fabsf(u->mx - u->press_x) <= 4) {
            if (here < pl.a || here > pl.b) pl.a = pl.b = 0;
            pl.seek = here * pl.secs;
            pl.at = pl.seek;
        }
    }
    bool part = pl.b > pl.a;
    struct rect l = cut_top(&b, 24);
    text_in(u->c, R(l.x + 22, l.y, 120, 20), 0, F_MED, T.fs, clock_str(at, true), T.text);
    text_in(u->c, R(l.x, l.y, l.w, 20), A_CENTER, F_REG, T.fs - 1,
        part ? sfmt("Chosen: %s to %s", clock_str(pl.a * pl.secs, true), clock_str(pl.b * pl.secs, true))
             : "Drag over the wave to choose a part",
        T.dim);
    text_in(u->c, R(l.x, l.y, l.w - 22, 20), A_RIGHT, F_REG, T.fs, clock_str(pl.secs, true), T.dim);
    struct rect c = center(cut_top(&b, 66), 300, 60);
    if (icon_button(u, R(c.x + 40, c.y + 12, 36, 36), "undo", "Five seconds back (Left)", 0) || ui_key(u, 0, KEY_LEFT))
        pl.seek = MAX(0, at - 5);
    struct rect m = R(c.x + 120, c.y, 60, 60);
    NOTE("button\t%s", pl.play ? "Pause" : "Play");
    h = ui_hit(u, 61, m);
    disc(u->c, m.x + 30, m.y + 30, 28, h & H_HOVER ? mix(T.accent, 0xFFFFFFFF, 0.12f) : T.accent);
    icon(u->c, pl.play ? "pause" : "play", center(m, 24, 24), T.on_accent);
    tooltip(u, m, "Space");
    if (h & H_CLICK || ui_key(u, 0, ' ')) play();
    if (icon_button(u, R(c.x + 224, c.y + 12, 36, 36), "redo", "Five seconds on (Right)", 0) || ui_key(u, 0, KEY_RIGHT))
        pl.seek = MIN(pl.secs - 0.1, at + 5);
    struct rect o = inset2(b, 20, 4);
    static const float SP[] = { 0.5f, 0.75f, 1, 1.25f, 1.5f, 2 };
    int s = 2;
    for (int i = 0; i < LEN(SP); i++)
        if (pl.speed == SP[i]) s = i;
    if (dropdown(u, R(o.x, o.y, 92, 32), "0.5 ×|0.75 ×|1 ×|1.25 ×|1.5 ×|2 ×", &s)) pl.speed = SP[s];
    cut_left(&o, 100);
    icon(u->c, "volume-low", R(o.x, o.y + 8, 16, 16), T.dim);
    float vol = pl.volume;
    if (slider(u, R(o.x + 20, o.y, 90, 32), &vol, 0, 1)) pl.volume = vol;
    int g = -1;
    struct rect e = cut_right(&o, 116);
    if (button(u, R(e.x, e.y, e.w, 32), "cut|Edit", 0)) menu_open_at(u, "edit", e.x, e.y - 250);
    g = menu(u, "edit",
        sfmt(
            "%scut:Keep only the chosen part|%seraser:Remove the chosen part|%scopy:Save the part as a new recording|-|volume:As loud as possible|volume-low:Half as loud|-|music:A copy as WAV|music:A copy as FLAC",
            part ? "" : "!", part ? "" : "!", part ? "" : "!"));
    if (g == 0) start_job(false, true, 100, NULL);
    else if (g == 1) start_job(true, true, 100, NULL);
    else if (g == 2) start_job(false, false, 100, NULL);
    else if (g == 4) pl.a = pl.b = 0, start_job(false, true, 0, NULL);
    else if (g == 5) pl.a = pl.b = 0, start_job(false, true, 50, NULL);
    else if (g == 7) pl.a = pl.b = 0, start_job(false, false, 100, "wav");
    else if (g == 8) pl.a = pl.b = 0, start_job(false, false, 100, "flac");
    if (pl.play || scan.state == 1) ui_wake(u, 0.05);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 42, &b);
    text_in(u->c, inset2(b, 8, 0), A_LEFT, F_BOLD, T.fs, "Vectra Sound Recorder", u->state & 1 ? T.text : T.dim);
    if (sel >= 0 && !rec.on && button(u, inset2(cut_right(&b, 156), 4, 6), "mic|New recording", B_PRIMARY)) {
        pick(-1);
        u->again = true;
    }
    if (!rec.on) {
        struct rect l = cut_left(&r, MIN(230, r.w * 0.38f));
        fill(u->c, l, T.side);
        fill(u->c, R(l.x + l.w - 1, l.y, 1, l.h), T.line);
        struct rect q = inset2(cut_top(&l, 46), 10, 7);
        textbox(u, q, query, sizeof(query), "Search", 0);
        struct rect c = scroll_begin(u, l, &sc);
        int k = 0, go = -1;
        for (int i = 0; i < nlist; i++) {
            if (*query && !strcasestr(list[i].name, query)) continue;
            struct rect a = R(c.x + 6, c.y + k++ * 52, c.w - 14, 49);
            if (a.y > l.y + l.h || a.y + a.h < l.y) continue;
            NOTE("row\t%s", list[i].name);
            if (list_row(u, a, (void *)(long)(700 + i), i == sel) & H_PRESS) go = i;
            text_in(u->c, R(a.x + 10, a.y + 6, a.w - 20, 18), 0, F_MED, T.fs,
                sfmt("%.*s", (int)(strrchr(list[i].name, '.') - list[i].name), list[i].name), T.text);
            text_in(u->c, R(a.x + 10, a.y + 25, a.w - 70, 16), 0, F_REG, T.fs - 1.5f, when_str(list[i].at), T.dim);
            text_in(u->c, R(a.x + 10, a.y + 25, a.w - 20, 16), A_RIGHT, F_REG, T.fs - 1.5f,
                clock_str(list[i].secs, false), T.dim);
        }
        if (!k)
            text_wrap(u->c, R(l.x + 16, l.y + 20, l.w - 32, 80), A_CENTER, F_REG, T.fs,
                nlist ? "Nothing found" : "Your recordings will be listed here.", T.dim);
        scroll_end(u, l, &sc, k * 52 + 8);
        if (go >= 0 && go != sel) pick(go), u->again = true;
    }
    if (rec.on) recording(u, r);
    else if (sel >= 0) playing(u, r);
    else ready(u, r);
    if (work.state) {
        struct rect m = modal(u, 360, 120, "One moment");
        progress(u, R(m.x, m.y + 14, m.w, 8), work.progress);
        if (button(u, R(m.x + m.w - 90, m.y + m.h - 34, 90, 32), "Cancel", 0)) work.stop = true;
        modal_end(u);
        ui_wake(u, 0.1);
    }
    if (renaming) {
        int a = ask_text(u, "Another name", "Name", nname, sizeof(nname), "Rename");
        if (a) renaming = false;
        if (a == 1 && *nname && !strchr(nname, '/')) {
            char from[PATH_MAX], to[160];
            snprintf(from, sizeof(from), "%s", path_of(list[sel].name));
            snprintf(to, sizeof(to), "%s%s", nname, strrchr(list[sel].name, '.'));
            if (!access(path_of(to), F_OK)) say("There is a recording with this name.", true);
            else if (rename(from, path_of(to))) say(strerror(errno), true);
            else {
                snprintf(from, sizeof(from), "%s", marks_of(list[sel].name));
                rename(from, marks_of(to));
                load(to);
            }
        }
    }
    if (asking) {
        int a = confirm(u, "Move the recording to the trash?", "It can be restored from the trash.",
            "Move to the trash", "Cancel", B_DANGER);
        if (a) asking = false;
        if (a == 1) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s", path_of(list[sel].name));
            pl_close();
            if (trash_file(p)) say(sfmt("This did not work: %s", strerror(errno)), true);
            sel = -1;
            load("");
        }
    }
    media_state(rec.on ? (rec.paused ? 2 : 1)
            : pl.in    ? (pl.play ? 1 : 2)
                       : 0,
        rec.on         ? "Recording"
            : sel >= 0 ? list[sel].name
                       : "",
        "Vectra Sound Recorder", rec.on ? -1 : (int)(pl.volume * 100 + 0.5f), false);
    say_frame(u);
}

static void from_desk(int what, int value) {
    if (what == MEDIA_PLAY && rec.on) rec.paused = !rec.paused;
    else if (what == MEDIA_PLAY) play();
    else if (what == MEDIA_VOLUME) pl.volume = value / 100.0f;
}

int app_soundrec(int c, char **v) {
    prefs_load();
    snprintf(dir, sizeof(dir), "%s/Music/Recordings", home_dir());
    ears[0].fd = ears[1].fd = -1;
    load("");
    media_keys(from_desk);
    win = win_open("Vectra Sound Recorder", "soundrec", 780, 520, 0, frame, NULL);
    if (c > 1 && !strcmp(v[1], "--start")) rec_start();
    int r = app_run();
    rec_stop();
    pl_close();
    return r;
}
