// SPDX-License-Identifier: GPL-3.0-or-later
// Video Player. Some threads unpack pictures in advance, one plays the sound, and the window shows whatever belongs to
// the moment that is heard.
#include "media.h"
#include "filmio.h"
#include "pix.h"

// a ring in the order of the film; st: 1 being unpacked, 2 ready
enum { NQ = 10 };

static struct slot {
    struct packet p;
    int st;
} Q[NQ];

static int qh, qn;
static bool all_read;
// mu: the ring and the clock, rd: reading pictures, sm: reading sound
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, rd = PTHREAD_MUTEX_INITIALIZER, sm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t room = PTHREAD_COND_INITIALIZER, go = PTHREAD_COND_INITIALIZER;
static int gen;
static struct movie *mv;
static struct win *win;
static char path[PATH_MAX], err[500];
static struct image *now_im;
static bool playing, ended, has_sound, quitting;
static double base_, t0;
static float speed = 1, volume = 0.8f;
static bool muted, loop_, subs_on = true;
static struct aout out = { .fd = -1 };
// where in the film the sound ends that has been handed over
static double heard_end;
static bool heard;
static bool heard_all;

static struct sub {
    double a, b;
    char *t;
} *S;

static int ns;
static pthread_t th[4];
static int nth;
static double still, saved_t;
static struct picker pick;
static char **near_;
static int nnear, nat;
static double shown_at = -1;
static float drag = -1;
static double pos_locked(void) { return playing ? base_ + (now_s() - t0) * speed : base_; }

static double position(void) {
    pthread_mutex_lock(&mu);
    double p = pos_locked();
    pthread_mutex_unlock(&mu);
    return p;
}

static double length(void) { return mv ? mv->secs > 0 ? mv->secs : 0 : 0; }

// how many pictures wait: large ones take a lot of memory
static int most(void) {
    return !mv || !mv->far_
        ? NQ
        : CLAMP((int)(32e6 / ((mv->most_w ? mv->most_w : mv->w) * (mv->most_h ? mv->most_h : mv->h) * 4.0)), 3, NQ);
}

static void *unpack(void *a) {
    (void)a;
    for (;;) {
        pthread_mutex_lock(&rd);
        pthread_mutex_lock(&mu);
        while (!quitting && (qn >= most() || all_read)) {
            pthread_mutex_unlock(&rd);
            pthread_cond_wait(&room, &mu);
            pthread_mutex_unlock(&mu);
            pthread_mutex_lock(&rd);
            pthread_mutex_lock(&mu);
        }
        if (quitting) {
            pthread_mutex_unlock(&mu);
            pthread_mutex_unlock(&rd);
            return NULL;
        }
        int g = gen, i = (qh + qn) % NQ;
        Q[i] = (struct slot){ .st = 1 };
        qn++;
        pthread_mutex_unlock(&mu);
        struct packet p;
        bool ok = movie_next(mv, &p);
        if (!ok) {
            pthread_mutex_lock(&mu);
            qn--;
            all_read = true;
            pthread_mutex_unlock(&mu);
            pthread_mutex_unlock(&rd);
            continue;
        }
        pthread_mutex_unlock(&rd);
        packet_open(mv, &p);
        pthread_mutex_lock(&mu);
        if (g == gen) {
            Q[i].p = p;
            Q[i].st = 2;
        } else {
            image_free(p.im);
            free(p.d);
        }
        pthread_mutex_unlock(&mu);
    }
}

static void *sing(void *a) {
    (void)a;
    static float in[1024 * 2], st[8192 * 2];
    static i16 s[8192 * 2];
    static struct stretch z;
    int g = -1;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (!quitting && (!playing || !has_sound || heard_all)) pthread_cond_wait(&go, &mu);
        if (quitting) {
            pthread_mutex_unlock(&mu);
            return NULL;
        }
        int now = gen;
        float sp = speed, v = muted ? 0 : volume * volume;
        pthread_mutex_unlock(&mu);
        if (now != g) {
            stretch_reset(&z);
            g = now;
        }
        pthread_mutex_lock(&sm);
        double at = 0;
        int n = movie_sound(mv, in, 1024, &at);
        pthread_mutex_unlock(&sm);
        if (!n) {
            pthread_mutex_lock(&mu);
            if (g == gen) heard_all = true;
            pthread_mutex_unlock(&mu);
            continue;
        }
        double end = at + n / (double)RATE;
        float *o = in;
        int k = n;
        if (sp != 1) {
            k = stretch_run(&z, in, n, sp, st, 8192);
            o = st;
            end -= (z.n - z.pos) / RATE;
        } else if (z.started) stretch_reset(&z);
        for (int i = 0; i < k * 2; i++) s[i] = (i16)(clampf(o[i] * v, -1, 1) * 32767);
        if (!k) continue;
        pthread_mutex_lock(&mu);
        bool old = g != gen;
        pthread_mutex_unlock(&mu);
        if (old) continue;
        aout_write(&out, s, k);
        pthread_mutex_lock(&mu);
        if (g == gen) {
            heard_end = end;
            heard = true;
        }
        pthread_mutex_unlock(&mu);
    }
}

static void follow_sound(void) {  // the clock follows what is heard; small differences are caught up gently
    pthread_mutex_lock(&mu);
    if (playing && has_sound && heard && !heard_all) {
        double a = heard_end - aout_delay(&out) * speed, d = a - pos_locked();
        if (fabs(d) > 0.25) base_ += d;
        else if (fabs(d) > 0.015) base_ += d * 0.1;
    }
    pthread_mutex_unlock(&mu);
}

static void set_playing(bool on) {
    if (!mv || on == playing) return;
    pthread_mutex_lock(&mu);
    double p = pos_locked();
    base_ = p;
    t0 = now_s();
    playing = on;
    pthread_cond_broadcast(&go);
    pthread_mutex_unlock(&mu);
    aout_pause(&out, !on);
    if (on) ended = false;
    still = now_s();
}

static void seek(double t) {
    if (!mv) return;
    double l = length();
    t = l > 0 ? clampf(t, 0, MAX(0, l - 0.05)) : 0;
    pthread_mutex_lock(&rd);
    pthread_mutex_lock(&mu);
    gen++;
    while (qn) {
        struct slot *s = &Q[qh];
        if (s->st == 2) {
            image_free(s->p.im);
            free(s->p.d);
        }
        s->st = 0;
        qh = (qh + 1) % NQ;
        qn--;
    }
    all_read = false;
    pthread_mutex_unlock(&mu);
    movie_seek(mv, t, false);
    pthread_mutex_unlock(&rd);
    aout_flush(&out);
    pthread_mutex_lock(&sm);
    movie_seek(mv, t, true);
    pthread_mutex_unlock(&sm);
    pthread_mutex_lock(&mu);
    base_ = t;
    t0 = now_s();
    heard = heard_all = false;
    pthread_cond_broadcast(&room);
    pthread_cond_broadcast(&go);
    pthread_mutex_unlock(&mu);
    ended = false;
    shown_at = -1;
}

static void set_speed(float v) {
    pthread_mutex_lock(&mu);
    base_ = pos_locked();
    t0 = now_s();
    speed = v;
    pthread_mutex_unlock(&mu);
}

static void subs_add(double a, double e, char *t) {  // takes simple tags like <i> out
    static int cap;
    char *w = t;
    for (char *r = t; *r; r++) {
        char *g = *r == '<' ? strchr(r, '>') : NULL;
        if (g) r = g;
        else *w++ = *r;
    }
    *w = 0;
    if (!*t) return;
    if (ns == cap) S = realloc(S, (cap = cap * 2 + 64) * sizeof(*S));
    S[ns++] = (struct sub){ a, e, strdup(t) };
}

static void subs_read(const char *film) {
    for (int i = 0; i < ns; i++) free(S[i].t);
    ns = 0;
    char p[PATH_MAX];
    snprintf(p, sizeof(p) - 5, "%s", film);
    char *d = strrchr(p, '.');
    if (!d || strchr(d, '/')) return;
    strcpy(d, ".srt");
    char *b = read_file(p, NULL);
    if (!b) return;
    double a = 0, e = 0;
    bool in = false;
    char t[1000];
    int n = 0;
    for (char *q = b, *nl; q; q = nl ? nl + 1 : NULL) {
        nl = strchr(q, '\n');
        if (nl) *nl = 0;
        int len = strlen(q);
        if (len && q[len - 1] == '\r') q[--len] = 0;
        int h, m, s, ms, h2, m2, s2, ms2;
        if (sscanf(q, "%d:%d:%d%*[,.]%d --> %d:%d:%d%*[,.]%d", &h, &m, &s, &ms, &h2, &m2, &s2, &ms2) == 8) {
            a = h * 3600.0 + m * 60 + s + ms / 1000.0;
            e = h2 * 3600.0 + m2 * 60 + s2 + ms2 / 1000.0;
            in = true;
            n = 0;
            *t = 0;
            continue;
        }
        if (!in) continue;
        if (len) n = MIN(n + snprintf(t + n, sizeof(t) - n, "%s%s", n ? "\n" : "", q), (int)sizeof(t) - 1);
        if (!len || !nl) {
            subs_add(a, e, t);
            in = false;
        }
    }
    free(b);
}

static int by_name(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }

static void neighbours(void) {
    for (int i = 0; i < nnear; i++) free(near_[i]);
    nnear = 0;
    nat = -1;
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s", path);
    char *s = strrchr(d, '/');
    if (!s) return;
    s[s == d] = 0;
    DIR *q = opendir(d);
    static int cap;
    for (struct dirent *e; q && (e = readdir(q));)
        if (*e->d_name != '.' && ext_in(e->d_name, FILM_EXTS)) {
            if (nnear == cap) near_ = realloc(near_, (cap = cap * 2 + 32) * sizeof(*near_));
            near_[nnear++] = strdup(sfmt("%s/%s", strcmp(d, "/") ? d : "", e->d_name));
        }
    if (q) closedir(q);
    if (nnear) qsort(near_, nnear, sizeof(*near_), by_name);
    for (int i = 0; i < nnear; i++)
        if (!strcmp(near_[i], path)) nat = i;
}

static void stop_all(void) {
    if (!mv) return;
    pthread_mutex_lock(&mu);
    quitting = true;
    playing = false;
    pthread_cond_broadcast(&room);
    pthread_cond_broadcast(&go);
    pthread_mutex_unlock(&mu);
    aout_flush(&out);
    aout_pause(&out, false);
    for (int i = 0; i < nth; i++) pthread_join(th[i], NULL);
    nth = 0;
    quitting = false;
    while (qn) {
        struct slot *s = &Q[qh];
        if (s->st == 2) {
            image_free(s->p.im);
            free(s->p.d);
        }
        qh = (qh + 1) % NQ;
        qn--;
    }
    movie_close(mv);
    mv = NULL;
    image_free(now_im);
    now_im = NULL;
    aout_close(&out);
}

static void open_film(const char *p) {
    stop_all();
    *err = 0;
    char full[PATH_MAX];
    if (!realpath(p, full)) snprintf(full, sizeof(full), "%s", p);
    snprintf(path, sizeof(path), "%s", full);
    win_title(win, base_name(path));
    mv = movie_open(path, err, sizeof(err));
    subs_read(path);
    neighbours();
    if (!mv) return;
    has_sound = mv->sound && aout_open(&out);
    base_ = 0;
    t0 = now_s();
    all_read = heard = heard_all = ended = false;
    gen++;
    qh = qn = 0;
    shown_at = -1;
    saved_t = 0;
    int n = CLAMP((int)sysconf(_SC_NPROCESSORS_ONLN), 1, 3);
    for (int i = 0; i < n; i++)
        if (!pthread_create(&th[nth], NULL, unpack, NULL)) nth++;
    if (has_sound && !pthread_create(&th[nth], NULL, sing, NULL)) nth++;
    else has_sound = false;
    set_playing(true);
}

static void choose(void) {  // the newest picture whose time has come
    pthread_mutex_lock(&mu);
    double p = pos_locked();
    struct image *im = NULL;
    bool freed = false;
    while (qn && Q[qh].st == 2 && (Q[qh].p.at <= p + 0.004 || shown_at < 0)) {
        struct packet *q = &Q[qh].p;
        if (q->im) {
            image_free(im);
            im = q->im;
        }
        shown_at = q->at;
        Q[qh].st = 0;
        qh = (qh + 1) % NQ;
        qn--;
        freed = true;
        if (shown_at + 0.5 / mv->fps > p) break;
    }
    if (freed) pthread_cond_broadcast(&room);
    bool over = all_read && !qn;
    double end = MAX(shown_at + 1 / mv->fps, length());
    if (over && playing && (p >= end || length() <= 0)) {
        if (mv->secs <= 0) mv->secs = shown_at + 1 / mv->fps;
        base_ = end;
        t0 = now_s();
        ended = true;
    }
    double next = qn && Q[qh].st == 2 ? (Q[qh].p.at - p) / speed : 0.01;
    pthread_mutex_unlock(&mu);
    if (im) {
        image_free(now_im);
        now_im = im;
    }
    if (ended && playing) {
        if (loop_) {
            seek(0);
            set_playing(true);
        } else {
            set_playing(false);
            ended = true;
        }
    }
    if (playing || !now_im) ui_wake(&win->ui, clampf(next, 0.004f, 0.1f));
}

static const char *clock_(double t) {
    int s = (int)MAX(t, 0);
    return s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : sfmt("%d:%02d", s / 60, s % 60);
}

static void snapshot(void) {
    if (!now_im) return;
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s/Pictures", home_dir());
    mkdirs(d);
    char n[256];
    snprintf(n, sizeof(n), "%.200s", base_name(path));
    char *e = strrchr(n, '.');
    if (e) *e = 0;
    const char *p = free_name(d, sfmt("%s %d.png", n, (int)position()));
    struct film *f = mv->far_ ? film_open(path, NULL, (char[200]){ 0 }, 200) : NULL;  // once more, in its full size
    struct image *im = NULL;
    if (f) film_seek(f, shown_at, false), film_next(f, 8192, 8192, &im, NULL, NULL), film_close(f);
    if (im) image_free(now_im), now_im = im;
    say(pix_save(now_im, p, 95) ? sfmt("The picture could not be saved: %s", strerror(errno))
                                : sfmt("Saved in Pictures as “%s”", base_name(p)),
        false);
}

static void change_volume(float d) {
    volume = clampf(volume + d, 0, 1);
    muted = false;
    still = now_s();
}

static void toggle_play(void) {
    if (!mv) return;
    if (ended) {
        seek(0);
        set_playing(true);
    } else set_playing(!playing);
}

static void neighbour(int d) {  // the next film in the folder
    if (nnear < 2 || nat < 0) return;
    open_film(near_[(nat + d + nnear) % nnear]);
    win_redraw(win);
}

static void controls(struct ui *u, struct rect r, float a) {
    round_grad(u->c, R(r.x, r.y - 40, r.w, r.h + 40), 0, 0, alpha(0xD8000000, a));
    if (a < 0.05f) return;
    struct rect bar = R(r.x + 18, r.y + 4, r.w - 36, 18);
    double l = length(), p = drag >= 0 ? drag * l : position();
    float f = l > 0 ? clampf(p / l, 0, 1) : 0;
    int h = ui_hit(u, ptr_id(u, &drag), bar);
    bool big = h & (H_HOVER | H_DOWN);
    struct rect t = R(bar.x, bar.y + (big ? 6 : 7), bar.w, big ? 6 : 4);
    round_fill(u->c, t, 3, alpha(0x50FFFFFF, a));
    round_fill(u->c, R(t.x, t.y, MAX(t.w * f, 3), t.h), 3, alpha(T.accent, a));
    disc(u->c, t.x + t.w * f, t.y + t.h / 2, big ? 8 : 6, alpha(0xFFFFFFFF, a));
    if (l > 0 && h & (H_HOVER | H_DOWN)) {
        float m = clampf((u->mx - bar.x) / bar.w, 0, 1);
        struct rect k = R(clampf(u->mx - 32, r.x + 8, r.x + r.w - 72), bar.y - 26, 64, 22);
        round_fill(u->c, k, 6, 0xE0181A20);
        text_in(u->c, k, A_CENTER, F_MED, 11.5f, clock_(m * l), 0xFFFFFFFF);
        if (h & H_DOWN) {
            drag = m;
            static double last;
            static float lm;
            if (u->t - last > 0.15 && fabsf(lm - m) > 0.001f) {
                last = u->t;
                lm = m;
                seek(m * l);
            }
        }
    }
    if (drag >= 0 && !u->down) {
        seek(drag * l);
        drag = -1;
    }
    struct rect b = R(r.x + 14, r.y + 26, r.w - 28, 40);
#define IB(side, ic, tip, w) ib(u, center(cut_##side(&b, w), 36, 36), ic, tip, a)
    extern bool ib(struct ui *, struct rect, const char *, const char *, float);
    if (IB(left, ended ? "restart" : playing ? "pause" : "play", playing ? "Pause (Space)" : "Play (Space)", 42))
        toggle_play();
    if (nnear > 1 && r.w > 520) {
        if (IB(left, "prev", "Film before", 38) && nat >= 0) {
            open_film(near_[(nat + nnear - 1) % nnear]);
            return;
        }
        if (IB(left, "next", "Next film", 38) && nat >= 0) {
            open_film(near_[(nat + 1) % nnear]);
            return;
        }
    }
    if (mv && mv->sound) {
        if (IB(left,
                muted || !has_sound ? "volume-mute"
                    : volume > 0.5f ? "volume"
                                    : "volume-low",
                has_sound ? "Sound off (M)" : "There is no sound device", 38))
            muted = !muted;
        if (r.w > 420) {
            struct rect v = center(cut_left(&b, 90), 82, 18);
            int q = ui_hit(u, ptr_id(u, &volume), v);
            if (q & H_DOWN) {
                volume = clampf((u->mx - v.x) / v.w, 0, 1);
                muted = false;
            }
            round_fill(u->c, R(v.x, v.y + 7, v.w, 4), 2, alpha(0x50FFFFFF, a));
            round_fill(u->c, R(v.x, v.y + 7, v.w * (muted ? 0 : volume), 4), 2, alpha(0xFFFFFFFF, a));
            disc(u->c, v.x + v.w * (muted ? 0 : volume), v.y + 9, 6, alpha(0xFFFFFFFF, a));
        }
    }
    cut_left(&b, 8);
    text_in(
        u->c, b, A_LEFT, F_MED, 12.5f, l > 0 ? sfmt("%s / %s", clock_(p), clock_(l)) : clock_(p), alpha(0xFFFFFFFF, a));
    if (IB(right, u->state & 4 ? "fullscreen-exit" : "fullscreen", "Full screen (F)", 40)) win_state(win, 3);
    if (IB(right, "more", "More", 38)) menu_open(u, "film");
    if (speed != 1) text_in(u->c, cut_right(&b, 50), A_CENTER, F_MED, 12.5f, sfmt("%g×", speed), alpha(0xFFFFFFFF, a));
}

bool ib(struct ui *u, struct rect r, const char *ic, const char *tip, float a) {
    int h = ui_hit(u, ui_id(u, tip, r.x, 0), r);
    if (h & (H_HOVER | H_DOWN)) round_fill(u->c, r, 10, alpha(0x40FFFFFF, a));
    icon(u->c, ic, center(r, 21, 21), alpha(0xFFFFFFFF, a));
    tooltip(u, r, tip);
    return h & H_CLICK;
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (u->dropped) open_film(u->dropped);
    struct rect r;
    bool full = u->state & 4;
    if (full) r = R(0, 0, u->w, u->h);
    else {
        struct rect b;
        r = header_bar(u, 40, &b);
        if (icon_button(u, center(cut_left(&b, 34), 32, 32), "folder-open", "Open a film (Ctrl+O)", 0))
            pick = (struct picker){ .open = true, .exts = FILM_EXTS, .title = "Open a film" };
        text_in(u->c, b, A_CENTER, F_MED, T.fs, *path ? base_name(path) : "Video Player", T.text);
    }
    fill(u->c, r, 0xFF000000);
    if (u->dx || u->dy || u->pressed || u->wheel) still = u->t;
    if (mv) {
        follow_sound();
        choose();
    }
    if (mv && mv->far_) {  // no larger than they are shown
        float k = MIN(1, MIN(r.w * u->c->s / mv->w, r.h * u->c->s / mv->h));
        mv->most_w = MAX(160, lroundf(mv->w * k)), mv->most_h = MAX(90, lroundf(mv->h * k));
    }
    if (now_im) {
        float k = MIN(r.w / now_im->w, r.h / now_im->h);
        struct rect p = center(r, now_im->w * k, now_im->h * k);
        struct box b = clip_to(u->c, r);
        if (fabsf(k * u->c->s - 1) < 0.004f) {
            struct box q = to_px(u->c, p);
            blit(u->c, now_im->px, now_im->w, now_im->h, now_im->w, q.x0, q.y0, 255);
        } else draw_image(u->c, now_im, p, 0, 1);
        u->c->clip = b;
    } else if (mv) spinner(u, center(r, 40, 40));
    else {
        struct theme k = T;
        T.text = 0xFFFFFFFF;
        T.dim = 0xFFB8BCC8;
        T.faint = 0xFF7A7F8D;
        empty_state(u, r, *err ? "warning" : "video", *err ? "This film cannot be played" : "No film is open",
            *err ? err : "Drop a film here, or open one with Ctrl+O.");
        T = k;
    }
    float cy = r.y + r.h - 74;
    int h = ui_hit(u, ptr_id(u, &win), R(r.x, r.y, r.w, r.h - (mv ? 74 : 0)));
    static double click;
    if (mv) {
        if (h & H_DBL) {
            click = 0;
            win_state(win, 3);
        } else if (h & H_CLICK) click = u->t;
        if (click && u->t - click > 0.3) {
            click = 0;
            toggle_play();
        } else if (click) ui_wake(u, 0.31);
        if (h & H_RCLICK) menu_open(u, "film");
        if (inside(r, u->mx, u->my) && u->wheel) change_volume(-u->wheel * 0.05f);
    }
    if (subs_on && ns) {
        double p = position();
        for (int i = 0; i < ns; i++)
            if (p >= S[i].a && p < S[i].b) {
                float fs = clampf(r.h / 18, 15, 44), w = r.w * 0.86f,
                      th_ = text_wrap(NULL, R(0, 0, w, 1e4f), A_CENTER, F_MED, fs, S[i].t, 0);
                struct rect q =
                    R(r.x + (r.w - w) / 2, r.y + r.h - th_ - (u->t - still < 2.5 || !playing ? 92 : 28), w, th_);
                static const float O_[8][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 }, { 0, -1.5f }, { 0, 1.5f },
                    { -1.5f, 0 }, { 1.5f, 0 } };
                for (int k = 0; k < 8; k++)
                    text_wrap(u->c, R(q.x + O_[k][0] * fs / 18, q.y + O_[k][1] * fs / 18, q.w, q.h), A_CENTER, F_MED,
                        fs, S[i].t, 0xFF000000);
                text_wrap(u->c, q, A_CENTER, F_MED, fs, S[i].t, 0xFFFFFFFF);
            }
    }
    if (mv) {
        bool want =
            !playing || u->t - still < 2.5 || drag >= 0 || u->pop.id || (u->my > cy && u->mx >= 0 && u->my < r.y + r.h);
        float a = ui_anim(u, ui_id(u, "controls", 0, 0), want ? 1 : 0, 9);
        if (a > 0.02f) controls(u, R(r.x, cy, r.w, 74), a);
        if (!want && full) u->cursor = CUR_NONE;
    }
    static char it[600];
    snprintf(it, sizeof(it),
        "%srepeat:Play it again and again\tL|%s%s\tS|camera:Save this picture\tP|-|%s0.5× speed|%s0.75× speed|%sNormal speed|%s1.25× speed|%s1.5× speed|%s2× speed|-|info:About this film",
        loop_ ? "*" : "", ns ? subs_on ? "*text:" : "text:" : "text:!", "Subtitles", speed == 0.5f ? "*" : "",
        speed == 0.75f ? "*" : "", speed == 1 ? "*" : "", speed == 1.25f ? "*" : "", speed == 1.5f ? "*" : "",
        speed == 2 ? "*" : "");
    static bool about;
    int m = menu(u, "film", it);
    static const float V[] = { 0.5f, 0.75f, 1, 1.25f, 1.5f, 2 };
    if (m == 0) loop_ = !loop_;
    else if (m == 1) subs_on = !subs_on;
    else if (m == 2) snapshot();
    else if (m >= 4 && m <= 9) set_speed(V[m - 4]);
    else if (m == 11) about = true;
    if (about && mv) {
        struct rect q = modal(u, 440, 210, "About this film"), f = cut_bottom(&q, 34);
        text_wrap(u->c, q, A_LEFT, F_REG, T.fs,
            sfmt("%s\n\n%s\n%s%s", base_name(path), mv->what, mv->sound ? "with sound" : "without sound",
                ns ? sfmt(", %d subtitles", ns) : ""),
            T.text);
        if (button(u, cut_right(&f, 90), "Close", B_PRIMARY) || ui_accept(u) || ui_key(u, 0, KEY_ESC)) about = false;
        modal_end(u);
    }
    if (ui_key(u, M_CTRL, 'O')) pick = (struct picker){ .open = true, .exts = FILM_EXTS, .title = "Open a film" };
    if (filepick(u, &pick)) open_film(pick.path);
    if (!pick.open && !about && mv) {
        if (ui_key(u, 0, ' ') || ui_key(u, 0, 'K')) toggle_play();
        double d = ui_key(u, 0, KEY_RIGHT) ? 5
            : ui_key(u, 0, KEY_LEFT)       ? -5
            : ui_key(u, 0, KEY_PGUP)       ? 60
            : ui_key(u, 0, KEY_PGDN)       ? -60
                                           : 0;
        if (d) {
            seek(position() + d);
            still = u->t;
        }
        if (ui_key(u, 0, KEY_HOME)) seek(0);
        if (ui_key(u, 0, KEY_END)) seek(length());
        if (ui_key(u, 0, KEY_UP)) change_volume(0.05f);
        if (ui_key(u, 0, KEY_DOWN)) change_volume(-0.05f);
        if (ui_key(u, 0, 'M')) {
            muted = !muted;
            still = u->t;
        }
        if (ui_key(u, 0, 'F') || ui_key(u, 0, KEY_F11)) win_state(win, 3);
        if (full && ui_key(u, 0, KEY_ESC)) win_state(win, 3);
        if (ui_key(u, 0, 'L')) loop_ = !loop_;
        if (ui_key(u, 0, 'S')) subs_on = !subs_on;
        if (ui_key(u, 0, 'P')) snapshot();
        if (ui_key(u, 0, '+') || ui_key(u, 0, ']')) {
            for (int i = 0; i < 6; i++)
                if (V[i] > speed) {
                    set_speed(V[i]);
                    break;
                }
            still = u->t;
        }
        if (ui_key(u, 0, '-') || ui_key(u, 0, '[')) {
            for (int i = 5; i >= 0; i--)
                if (V[i] < speed) {
                    set_speed(V[i]);
                    break;
                }
            still = u->t;
        }
        for (int i = 0; i < 10; i++)
            if (ui_key(u, 0, '0' + i)) seek(length() * i / 10);
        if (ui_key(u, 0, 'N')) neighbour(1);
        if (ui_key(u, 0, 'B')) neighbour(-1);
    }
    media_state(!mv   ? 0
            : playing ? 1
                      : 2,
        mv ? base_name(path) : "", mv ? "Video Player" : "",
        mv && has_sound ? (int)((muted ? 0 : volume) * 100 + 0.5f) : -1, nnear > 1);
    if (mv && u->t - still < 2.6) ui_wake(u, 0.05);
    say_frame(u);
}

static void from_desk(int what, int value) {
    if (what == MEDIA_PLAY) toggle_play();
    else if (what == MEDIA_NEXT) neighbour(1);
    else if (what == MEDIA_PREV) neighbour(-1);
    else if (what == MEDIA_VOLUME) {
        volume = clampf(value / 100.0f, 0, 1);
        muted = false;
    }
}

int app_video(int argc, char **argv) {
    prefs_load();
    media_keys(from_desk);
    win = win_open("Video Player", "video", 900, 580, 0, frame, NULL);
    if (!headless && vx_pledge("stdio rpath wpath unix audio proc exec"))
        fprintf(stderr, "video: runs without a sandbox\n");
    if (argc > 1) open_film(argv[1]);
    int r = app_run();
    stop_all();
    return r;
}
