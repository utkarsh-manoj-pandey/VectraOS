// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Video Studio: the window with the preview, the timeline, the start page and the dialog that writes the film.
#include "vidwin.h"

struct vstudio V = { .sel = -1, .item = -1, .pps = 40, .fit = true };
static struct picker pick;
static int asking, leaving;  // leaving: 1 the window closes, 2 the start page, 3 another project comes
static char then_path[PATH_MAX];

const char *vs_clock(double t) {
    int c = MAX(0, (int)(t * 100 + .5)), s = c / 100;
    return s >= 3600 ? sfmt("%d:%02d:%02d.%02d", s / 3600, s / 60 % 60, s % 60, c % 100)
                     : sfmt("%d:%02d.%02d", s / 60, s % 60, c % 100);
}

// ---- preview: one thread paints pictures in advance, one mixes the sound, and the window shows what belongs to the
// moment that is heard
// ----------------------------------------------------------------------------------------------------------------------
enum { NQ = 8 };
static struct {
    pthread_mutex_t mu;
    pthread_cond_t go;
    pthread_t seer, singer;
    bool on, quit;
    struct vproj *p;  // its own copy
    u32 ask, done;    // resting: which picture is wanted, and which is there
    double want;
    bool rough;
    int w, h;
    bool playing;
    u32 gen;
    double base, t0, took;
    struct {
        struct image *m;
        double at;
    } q[NQ];
    int qh, qn;
    double next, sung, heard_end;
    bool heard;
    struct image *fresh;
    int pipe[2];
    struct aout out;
    bool sound;
} S = { .mu = PTHREAD_MUTEX_INITIALIZER, .go = PTHREAD_COND_INITIALIZER, .out = { .fd = -1 }, .w = 640, .h = 360 };
static struct image *shown;
static float volume = 1;
static bool muted, around;

static double pos_locked(void) { return S.playing ? S.base + (now_s() - S.t0) : S.base; }
static void poke(void) { (void)!write(S.pipe[1], "x", 1); }

static void *see(void *a) {
    (void)a;
    struct vpool *q = vpool_new();
    pthread_mutex_lock(&S.mu);
    while (!S.quit) {
        double step = S.p ? (double)S.p->den / S.p->num : .04, end = S.p ? vid_end(S.p) : 0;
        bool work = S.p && (S.playing ? S.qn < NQ && S.next < end : S.ask != S.done);
        if (!work) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts), ts.tv_sec += 20;
            if (pthread_cond_timedwait(&S.go, &S.mu, &ts) == ETIMEDOUT &&
                !S.playing) {  // nobody looks: the files are closed
                pthread_mutex_unlock(&S.mu), vpool_rest(q), pthread_mutex_lock(&S.mu);
            }
            continue;
        }
        u32 g = S.gen, k = S.ask;
        bool playing = S.playing, rough = S.rough;
        double t = S.want;
        if (playing) {
            double now = pos_locked();
            if (S.next < now - step * .5)
                S.next = ceil((now + S.took * .8) / step) * step;  // too slow for all of them: some are left out
            t = S.next, S.next += step;
        }
        struct vproj *p = vid_ref(S.p);
        int w = S.w, h = S.h;
        pthread_mutex_unlock(&S.mu);
        double t0 = now_s();
        struct image *m = vid_frame(p, q, MIN(t, MAX(0, end - 1e-4)), w, h, !playing && rough);
        vid_unref(p);
        pthread_mutex_lock(&S.mu);
        S.took = S.took * .8 + (now_s() - t0) * .2;
        if (playing && g == S.gen && S.playing) {
            S.q[(S.qh + S.qn) % NQ].m = m, S.q[(S.qh + S.qn++) % NQ].at = t;
        } else if (!playing && !S.playing) {
            if (g == S.gen || !S.fresh) image_free(S.fresh), S.fresh = m, m = NULL;
            S.done = k;
            image_free(m);
        } else image_free(m);
        poke();
    }
    pthread_mutex_unlock(&S.mu);
    vpool_free(q), draw_done();
    return NULL;
}

static void *sing(void *a) {
    (void)a;
    struct vsound *v = vsound_new();
    static float mixd[1024 * 2];
    static i16 pcm[1024 * 2];
    pthread_mutex_lock(&S.mu);
    while (!S.quit) {
        if (!S.playing || !S.sound || !S.p || S.sung > vid_end(S.p) + .1) {
            if (!S.playing) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts), ts.tv_sec += 20;
                if (pthread_cond_timedwait(&S.go, &S.mu, &ts) == ETIMEDOUT)
                    pthread_mutex_unlock(&S.mu), vsound_free(v), v = vsound_new(), pthread_mutex_lock(&S.mu);
            } else pthread_mutex_unlock(&S.mu), usleep(20000), pthread_mutex_lock(&S.mu);
            continue;
        }
        u32 g = S.gen;
        double t = S.sung;
        struct vproj *p = vid_ref(S.p);
        float g0 = muted ? 0 : volume;
        pthread_mutex_unlock(&S.mu);
        vid_mix(p, v, t, mixd, 1024);
        vid_unref(p);
        for (int i = 0; i < 2048; i++) pcm[i] = clampf(mixd[i] * g0, -1, 1) * 32767;
        pthread_mutex_lock(&S.mu);
        bool old = g != S.gen;
        pthread_mutex_unlock(&S.mu);
        if (!old) aout_write(&S.out, pcm, 1024);
        pthread_mutex_lock(&S.mu);
        if (g == S.gen) S.sung = t + 1024. / RATE, S.heard_end = S.sung, S.heard = true;
    }
    pthread_mutex_unlock(&S.mu);
    vsound_free(v);
    return NULL;
}

static void clear_ring(void) {
    while (S.qn) image_free(S.q[S.qh].m), S.q[S.qh].m = NULL, S.qh = (S.qh + 1) % NQ, S.qn--;
}

static void publish(void) {  // the threads work with a copy of what has changed
    static u32 of = ~0u;
    if (of == V.rev && S.p) return;
    of = V.rev;
    struct vproj *n = vid_clone(V.p), *old;
    pthread_mutex_lock(&S.mu);
    old = S.p, S.p = n, S.ask++;
    if (S.playing) clear_ring(), S.next = pos_locked();
    pthread_cond_broadcast(&S.go);
    pthread_mutex_unlock(&S.mu);
    vid_unref(old);
}

static void on_ring(int fd, void *x) {
    char b[64];
    while (read(fd, b, sizeof(b)) == sizeof(b)) {}
    if (V.win) win_redraw(V.win);
}

static void threads(void) {
    if (S.on) return;
    if (pipe2(S.pipe, O_CLOEXEC | O_NONBLOCK)) return;
    app_watch(S.pipe[0], on_ring, NULL);
    S.on = !pthread_create(&S.seer, NULL, see, NULL);
    if (S.on) pthread_create(&S.singer, NULL, sing, NULL);
}

void vs_seek(double t, bool rough) {
    V.t = CLAMP(t, 0, vid_end(V.p));
    pthread_mutex_lock(&S.mu);
    S.gen++, S.base = S.want = V.t, S.t0 = now_s(), S.rough = rough, S.ask++, S.heard = false;
    if (S.playing) clear_ring(), S.next = S.sung = V.t;
    pthread_cond_broadcast(&S.go);
    pthread_mutex_unlock(&S.mu);
    if (S.sound && S.playing) aout_flush(&S.out);
}

void vs_play(bool on) {
    if (on == V.playing || (on && vid_end(V.p) <= 0)) return;
    publish();
    if (on && !S.sound) S.sound = aout_open(&S.out);
    if (on && V.t >= vid_end(V.p) - .02) V.t = 0;
    pthread_mutex_lock(&S.mu);
    if (!on) V.t = CLAMP(pos_locked(), 0, vid_end(V.p));
    S.gen++, S.playing = V.playing = on, S.base = S.want = V.t, S.t0 = now_s(), S.heard = false;
    clear_ring(), S.next = S.sung = V.t, S.rough = false, S.ask++;
    pthread_cond_broadcast(&S.go);
    pthread_mutex_unlock(&S.mu);
    if (S.sound) {
        if (!on) aout_flush(&S.out);
        aout_pause(&S.out, !on);
        if (!on) aout_close(&S.out), S.sound = false;
    }
}

static void look_on(struct ui *u) {  // takes over what the threads have painted
    pthread_mutex_lock(&S.mu);
    struct image *m = NULL;
    if (S.playing) {
        if (S.sound && S.heard) {  // the clock follows what is heard
            double d = S.heard_end - aout_delay(&S.out) - pos_locked();
            if (fabs(d) > .25) S.base += d;
            else if (fabs(d) > .015) S.base += d * .1;
        }
        double p = pos_locked();
        while (S.qn && S.q[S.qh].at <= p + .004)
            image_free(m), m = S.q[S.qh].m, S.q[S.qh].m = NULL, S.qh = (S.qh + 1) % NQ, S.qn--,
                           pthread_cond_broadcast(&S.go);
        V.t = p;
    } else m = S.fresh, S.fresh = NULL;
    double next = S.qn ? S.q[S.qh].at - pos_locked() : .015;
    pthread_mutex_unlock(&S.mu);
    if (m) image_free(shown), shown = m;
    double end = vid_end(V.p);
    if (V.playing && V.t >= end) {
        if (around && end > .1) vs_seek(0, false);
        else vs_play(false), vs_seek(end, false);
    }
    if (V.playing) ui_wake(u, clampf(next, .004f, .05f));
}

// ---- steps
// ----------------------------------------------------------------------------------------------------------------------
static void forget(struct vproj **list, int *n) {
    while (*n) vid_unref(list[--*n]);
}

void vs_keep(const void *what) {
    if (what && V.held == what) return;
    V.held = what;
    forget(V.next, &V.nnext);
    if (V.npast == VSTEPS) vid_unref(V.past[0]), memmove(V.past, V.past + 1, --V.npast * sizeof(*V.past));
    V.past[V.npast++] = vid_clone(V.p);
}

void vs_changed(void) { V.rev++; }

void vs_choose(int clip, int item) {
    if (clip != V.sel) V.looks_of = 0;
    V.sel = clip, V.item = item, V.text_of = 0;
}

void vs_undo(bool redo) {
    struct vproj **from = redo ? V.next : V.past, **to = redo ? V.past : V.next;
    int *a = redo ? &V.nnext : &V.npast, *b = redo ? &V.npast : &V.nnext;
    if (!*a) return;
    if (*b == VSTEPS) vid_unref(to[0]), memmove(to, to + 1, --*b * sizeof(*to));
    to[(*b)++] = V.p, V.p = from[--*a];
    if (V.sel >= V.p->nc) V.sel = -1;
    if (V.item >= V.p->ni) V.item = -1;
    V.text_of = 0, V.looks_of = 0, V.held = NULL, vs_changed();
    if (V.t > vid_end(V.p)) vs_seek(vid_end(V.p), false);
}

static bool dirty(void) { return V.open && V.rev != V.saved; }

// ---- into the film
// -----------------------------------------------------------------------------------------------------------------
static void first_shape(int m) {  // the film becomes like its first file
    struct vmedia *v = VM[m];
    if (v->kind == VM_SOUND || !v->w) return;
    double k = MIN(1, 3840. / MAX(v->w, v->h));
    if (v->kind == VM_PIC) return;
    V.p->w = MAX(16, (int)(v->w * k) & ~1), V.p->h = MAX(16, (int)(v->h * k) & ~1);
    double f = v->fps > 0 && v->fps <= 120 ? v->fps : 30;
    if (fabs(f - round(f)) < .005) V.p->num = MAX(1, lrint(f)), V.p->den = 1;
    else V.p->num = lrint(f * 1001), V.p->den = 1001;
}

void vs_use(int m, int how) {
    struct vmedia *v = VM[m];
    vs_keep(NULL);
    if (v->kind == VM_SOUND || (how == VS_OVER && v->kind != VM_SOUND)) {
        struct vitem it = { .id = vid_id(),
            .kind = v->kind == VM_SOUND ? VI_SOUND
                : v->kind == VM_PIC     ? VI_PIC
                                        : VI_FILM,
            .src = m,
            .at = how == VS_END && v->kind == VM_SOUND ? 0 : V.t,
            .len = v->kind == VM_PIC ? 5 : v->secs,
            .volume = 1,
            .speed = 1,
            .x = .76f,
            .y = .27f,
            .w = .36f,
            .alpha = 1,
            .size = 60,
            .come_s = .5f,
            .go_s = .5f };
        if (v->kind == VM_SOUND && how == VS_END)  // after the other sounds
            for (int i = 0; i < V.p->ni; i++)
                if (V.p->it[i].kind == VI_SOUND && V.p->it[i].src == m)
                    it.at = MAX(it.at, V.p->it[i].at + V.p->it[i].len);
        vid_add(V.p, it), vs_choose(-1, V.p->ni - 1);
    } else {
        int at = V.p->nc;
        if (!V.p->nc) first_shape(m);
        if (how == VS_HERE && V.p->nc) {
            at = vid_at(V.p, V.t);
            if (at < 0) at = V.p->nc;
            else if (V.t - vid_start(V.p, at) > vid_len(&V.p->c[at]) / 2) at++;
        }
        vid_put(V.p, at, vid_clip(m)), vs_choose(at, -1);
    }
    vs_changed();
}

bool vs_file(const char *path) {
    char err[400] = "";
    if (ext_in(path, "vvs")) return false;
    int n = nvm, m = vid_media(path, err, sizeof(err));
    if (m < 0) return say(err, true), false;
    if (!V.open) V.open = true;
    if (!V.p->nc && !V.p->ni) vs_use(m, VS_END);
    else if (m < n) say("It is already in the list", false);
    else V.tab = 0;
    return true;
}

void vs_split(void) {
    double t = V.t;
    if (V.item >= 0) {
        struct vitem *it = &V.p->it[V.item];
        if (t > it->at + .05 && t < it->at + it->len - .05) {
            vs_keep(NULL);
            it = &V.p->it[V.item];
            struct vitem b = *it;
            double d = t - it->at;
            it->len = d, it->fade_out = 0, it->go = 0;
            b.id = vid_id(), b.at = t, b.len -= d, b.in += d * b.speed, b.fade_in = 0, b.come = 0;
            vid_add(V.p, b), vs_choose(-1, V.p->ni - 1), vs_changed();
            return;
        }
    }
    int i = vid_at(V.p, t);
    if (i < 0) return;
    double d = t - vid_start(V.p, i), len = vid_len(&V.p->c[i]);
    if (d < .04 || d > len - .04) return say("Here is a cut already", false);
    vs_keep(NULL);
    struct vclip b = V.p->c[i], *a = &V.p->c[i];
    float k = d / len;
    a->out = b.in = a->in + d * a->speed, a->trans = VT_NONE, a->fade_out = 0;
    if (b.kind != VC_FILM) b.out -= b.in, b.in = 0;
    b.id = vid_id(), b.fade_in = 0;
    k = k * k * (3 - 2 * k);
    a->zoom[1] = b.zoom[0] = a->zoom[0] + (a->zoom[1] - a->zoom[0]) * k,
    a->cx[1] = b.cx[0] = a->cx[0] + (a->cx[1] - a->cx[0]) * k,
    a->cy[1] = b.cy[0] = a->cy[0] + (a->cy[1] - a->cy[0]) * k;
    vid_put(V.p, i + 1, b), vs_choose(i + 1, -1), vs_changed();
}

void vs_delete(void) {
    if (V.item >= 0) vs_keep(NULL), vid_drop(V.p, V.item);
    else if (V.sel >= 0) vs_keep(NULL), vid_take(V.p, V.sel);
    else return;
    vs_choose(V.sel >= 0 && V.p->nc ? MIN(V.sel, V.p->nc - 1) : -1, -1), vs_changed();
    if (V.t > vid_end(V.p)) vs_seek(vid_end(V.p), false);
}

void vs_again(void) {
    if (V.item >= 0) {
        vs_keep(NULL);
        struct vitem b = V.p->it[V.item];
        b.id = vid_id(), b.at += b.len, vid_add(V.p, b), vs_choose(-1, V.p->ni - 1), vs_changed();
    } else if (V.sel >= 0) {
        vs_keep(NULL);
        struct vclip b = V.p->c[V.sel];
        b.id = vid_id(), vid_put(V.p, V.sel + 1, b), vs_choose(V.sel + 1, -1), vs_changed();
    }
}

void vs_apply_change(int kind, float len, bool all) {
    vs_keep(NULL);
    for (int i = 0; i < V.p->nc; i++)
        if (all || i == V.sel) V.p->c[i].trans = kind, V.p->c[i].tlen = len;
    vs_changed();
}

// ---- a voice for the film
// ----------------------------------------------------------------------------------------------------------------
static struct {
    struct ear e;
    struct sndout *o;
    char path[PATH_MAX];
    double at, loud;
    long n;
} R_ = { .e = { .fd = -1 } };
bool vs_voice_on(void) { return R_.o; }

static void voice_take(void) {
    if (!R_.o) return;
    ear_listen(&R_.e, true);
    i16 b[4096];
    while (R_.e.tail != R_.e.head) {
        int n = 0;
        double top = 0;
        while (n < LEN(b) && R_.e.tail != R_.e.head) b[n] = ear_next(&R_.e), top = MAX(top, abs(b[n]) / 32768.), n++;
        sndout_write(R_.o, b, n), R_.n += n, R_.loud = MAX(top, R_.loud * .9);
    }
}

void vs_voice(void) {
    if (R_.o) {
        voice_take();
        vs_play(false);
        close(R_.e.fd), R_.e.fd = -1;
        int r = sndout_close(R_.o);
        R_.o = NULL;
        char err[300];
        if (r || R_.n < RATE / 5) {
            unlink(R_.path);
            say(r ? "The recording could not be written" : "Nothing was recorded", true);
            return;
        }
        int m = vid_media(R_.path, err, sizeof(err));
        if (m < 0) return say(err, true);
        vs_keep(NULL);
        vid_add(V.p,
            (struct vitem){ .id = vid_id(),
                .kind = VI_SOUND,
                .src = m,
                .at = R_.at,
                .len = VM[m]->secs,
                .volume = 1,
                .speed = 1,
                .alpha = 1,
                .w = .3f,
                .size = 60 });
        vs_choose(-1, V.p->ni - 1), vs_changed();
        return;
    }
    R_.e = (struct ear){ .fd = open("/dev/audio", O_RDONLY | O_NONBLOCK | O_CLOEXEC) };
    if (R_.e.fd < 0) return say("No microphone was found", true);
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s/Music/Recordings", home_dir()), mkdirs(d);
    snprintf(R_.path, sizeof(R_.path), "%s", free_name(d, "Voice for a film.wav"));
    if (!(R_.o = sndout_open(R_.path, 1))) {
        close(R_.e.fd), R_.e.fd = -1;
        return say(sfmt("Recording is not possible: %s", strerror(errno)), true);
    }
    R_.at = V.t, R_.n = 0, R_.loud = 0;
    if (V.t < vid_end(V.p) - .05) vs_play(true);
}

// ---- small pictures and the shape of sounds, made in the background
// ----------------------------------------------------------------------------
enum { THUMBS = 170, TW = 96, TH = 56 };
struct thumb {
    int src, step;  // step: 1/4 s times 2^step between two of them
    long at;
    struct image *m;
    volatile int st;  // 1 wanted, 2 being made, 3 there
    u32 used;
};
static struct {
    pthread_mutex_t mu;
    pthread_cond_t go;
    pthread_t th;
    bool on, quit;
    struct thumb t[THUMBS];
    u32 now;
    u64 looks_want, looks_have;
    int src;
    double at;
    struct image *looks[40];
    volatile bool stop;
} B = { .mu = PTHREAD_MUTEX_INITIALIZER, .go = PTHREAD_COND_INITIALIZER };

static void *busy_bee(void *a) {
    (void)a;
    nice(5);
    pthread_mutex_lock(&B.mu);
    while (!B.quit) {
        struct thumb *t = NULL;
        for (int i = 0; i < THUMBS; i++)
            if (B.t[i].st == 1 && (!t || B.t[i].used > t->used || (B.t[i].used == t->used && B.t[i].at < t->at)))
                t = &B.t[i];
        int wave = -1;
        for (int i = 0; i < nvm && wave < 0; i++)
            if (VM[i]->sound && !VM[i]->waved) wave = i;
        if (B.looks_want != B.looks_have) {
            u64 k = B.looks_want;
            int src = B.src;
            double at = B.at;
            pthread_mutex_unlock(&B.mu);
            struct image *base = vm_picture(src, at, 84, 48), *l[40] = { 0 };
            for (int i = 0; base && i < ST_PRESETS && i < LEN(l) && B.looks_want == k; i++) {
                struct sdoc f;
                st_fresh(&f), f.l.preset = i, f.l.amount = 1;
                if (!(l[i] = image_new(base->w, base->h))) break;
                memcpy(l[i]->px, base->px, (size_t)base->w * base->h * 4);
                struct cube *c = cube_make(&f.l);
                if (c) cube_run(c, l[i]);
                free(c);
            }
            image_free(base);
            pthread_mutex_lock(&B.mu);
            for (int i = 0; i < LEN(l); i++) {
                struct image *o = B.looks[i];
                B.looks[i] = l[i], image_free(o);
            }
            B.looks_have = k;
        } else if (t) {
            t->st = 2;
            struct thumb w = *t;
            pthread_mutex_unlock(&B.mu);
            struct image *m = vm_picture(w.src, w.at * .25 * (1 << w.step), TW, TH);
            pthread_mutex_lock(&B.mu);
            t->m = m, t->st = 3;
        } else if (wave >= 0) {
            pthread_mutex_unlock(&B.mu);
            vm_picture(-1, 0, 0, 0);  // closes the file of the small pictures
            vm_listen(wave, &B.stop);
            pthread_mutex_lock(&B.mu);
        } else {
            pthread_mutex_unlock(&B.mu), vm_picture(-1, 0, 0, 0), pthread_mutex_lock(&B.mu);
            pthread_cond_wait(&B.go, &B.mu);
            continue;
        }
        poke();
    }
    pthread_mutex_unlock(&B.mu);
    vm_picture(-1, 0, 0, 0), draw_done();
    return NULL;
}

static void bee_wake(void) {
    if (!B.on && S.on) B.on = !pthread_create(&B.th, NULL, busy_bee, NULL);
    pthread_mutex_lock(&B.mu), pthread_cond_signal(&B.go), pthread_mutex_unlock(&B.mu);
}

const struct image *vs_thumb(int src, double t, double apart) {  // apart: how far the next one will be
    int step = 0;
    if (VM[src]->kind == VM_PIC) t = 0;
    while (step < 14 && .25 * (1 << step) < apart * .75) step++;
    long at = t / (.25 * (1 << step));
    struct thumb *o = NULL, *near = NULL;
    struct image *m = NULL;
    pthread_mutex_lock(&B.mu);
    for (int i = 0; i < THUMBS; i++) {
        struct thumb *k = &B.t[i];
        if (k->st && k->src == src) {
            if (k->step == step && k->at == at) {
                k->used = B.now, m = k->m;
                pthread_mutex_unlock(&B.mu);
                return m ? m : near ? near->m : NULL;
            }
            if (k->m &&
                (!near || fabs(k->at * .25 * (1 << k->step) - t) < fabs(near->at * .25 * (1 << near->step) - t)))
                near = k;
        }
        if (k->st != 2 && k->used != B.now && (!o || !k->st || (o->st && k->used < o->used))) o = k;
    }
    if (near) near->used = B.now, m = near->m;
    if (o && o != near) {
        struct image *old = o->m;
        *o = (struct thumb){ .src = src, .step = step, .at = at, .st = 1, .used = B.now };
        image_free(old);
        pthread_cond_signal(&B.go);
    }
    pthread_mutex_unlock(&B.mu);
    if (!B.on) bee_wake();
    return m;
}

static void looks_ready(void) {
    if (V.sel < 0 || V.sel >= V.p->nc || V.part != VP_LOOK) return;
    const struct vclip *c = &V.p->c[V.sel];
    if (c->kind == VC_COLOR) return;
    u64 k = (u64)c->id << 24 | ((u32)(c->in * 4) & 0xFFFF) << 8 | 1;
    pthread_mutex_lock(&B.mu);
    if (B.looks_want != k)
        B.looks_want = k, B.src = c->src, B.at = c->in + MIN(1., (c->out - c->in) / 3), pthread_cond_signal(&B.go);
    if (B.looks_have == k && V.looks_of != k)
        for (int i = 0; i < LEN(V.looks); i++)
            image_free(V.looks[i]), V.looks[i] = B.looks[i], B.looks[i] = NULL, V.looks_of = k;
    pthread_mutex_unlock(&B.mu);
    if (!B.on) bee_wake();
}

// ---- projects
// ---------------------------------------------------------------------------------------------------------------------------------
static void recent_add(const char *path) {
    char *old = read_file(config_path("vidstudio-recent"), NULL), *b = malloc(PATH_MAX * 13);
    size_t n = sprintf(b, "%s\n", path), k = 1;
    for (char *s = old, *e; s && *s && k < 12; s = e) {
        int l = strcspn(s, "\n");
        e = s + l + (s[l] == '\n');
        if (l && !(l == (int)strlen(path) && !memcmp(s, path, l)) && l < PATH_MAX)
            n += sprintf(b + n, "%.*s\n", l, s), k++;
    }
    write_file(config_path("vidstudio-recent"), b, n);
    free(b), free(old);
}

static void title_of(void) {
    win_title(V.win, *V.path ? sfmt("%s - Vectra Video Studio", base_name(V.path)) : "Vectra Video Studio");
}

static void fresh(void) {
    vs_play(false);
    forget(V.past, &V.npast), forget(V.next, &V.nnext);
    vid_unref(V.p), V.p = vid_new();
    vs_choose(-1, -1), V.t = 0, V.left = 0, V.fit = true, *V.path = 0, V.saved = ++V.rev;
    title_of();
}

static bool load(const char *path) {
    char err[400] = "", full[PATH_MAX];
    int lost = 0;
    if (!realpath(path, full)) return say(sfmt("“%s”: %s", base_name(path), strerror(errno)), true), false;
    struct vproj *p = vid_load(full, err, sizeof(err), &lost);
    if (!p) return say(sfmt("“%s”: %s", base_name(path), err), true), false;
    fresh();
    vid_unref(V.p), V.p = p, V.open = true, snprintf(V.path, sizeof(V.path), "%s", full);
    if (lost)
        say(sfmt(lost == 1 ? "“%s” is missing. Its parts were left out."
                           : "“%s” and others are missing. Their parts were left out.",
                err),
            true),
            V.rev++;
    else V.saved = ++V.rev;
    recent_add(full), title_of(), vs_seek(0, false);
    return true;
}

static bool save(void) {
    if (!*V.path) return vs_ask(VS_SAVE), false;
    if (vid_save(V.p, V.path))
        return say(sfmt("“%s” was not saved: %s", base_name(V.path), strerror(errno)), true), false;
    V.saved = V.rev, recent_add(V.path), title_of();
    say(sfmt("Saved “%s”", base_name(V.path)), false);
    return true;
}

static void leave(int how) {
    leaving = how;
    if (dirty() && (V.p->nc || V.p->ni)) return;
    leaving = 0;
    if (how == 1) V.win->may_close = NULL, win_close(V.win);
    else if (how == 2) fresh(), V.open = false;
    else if (load(then_path)) V.open = true;
}

static bool may_close(void *x) {
    if (V.busy) return say("The film is still being written", false), false;
    if (!dirty() || !(V.p->nc || V.p->ni)) return true;
    leaving = 1, win_redraw(V.win);
    return false;
}

void vs_ask(int what) {
    asking = what;
    static char all[600];
    if (!*all) snprintf(all, sizeof(all), "%s %s %s", FILM_EXTS, SONG_EXTS, PIX_EXTS);
    if (what == VS_ADD) pick = (struct picker){ .open = true, .exts = all, .title = "Films, pictures and sounds" };
    if (what == VS_OPEN) pick = (struct picker){ .open = true, .exts = "vvs", .title = "Open a project" };
    if (what == VS_SAVE) {
        pick = (struct picker){ .open = true, .save = true, .exts = "vvs", .title = "Save the project" };
        snprintf(pick.name, sizeof(pick.name), "%s",
            V.p->nc && V.p->c[0].src >= 0 ? sfmt("%.*s.vvs", (int)strcspn(base_name(VM[V.p->c[0].src]->path), "."),
                                                base_name(VM[V.p->c[0].src]->path))
                                          : "Film.vvs");
        snprintf(pick.dir, sizeof(pick.dir), "%s/Videos", home_dir()), mkdirs(pick.dir);
    }
}

static void take(const char *path) {  // dragged into the window, or given with the command
    if (ext_in(path, "vvs")) {
        snprintf(then_path, sizeof(then_path), "%s", path), leave(3);
        return;
    }
    bool empty = !V.p->nc && !V.p->ni;
    if (!vs_file(path) || empty) return;
    char err[200];
    int m = vid_media(path, err, sizeof(err));
    if (m >= 0) vs_use(m, VS_END);
}

// ---- the preview on the screen
// --------------------------------------------------------------------------------------------------------------------
static struct rect F;  // the film in the window
static struct {
    int what;
    float x, y, w, dx, dy;
    bool moved;
} H;

static struct rect item_box(const struct vitem *it) {
    float w, h;
    vid_title_box(V.p, it, &w, &h);
    return R(F.x + (it->x - w / 2) * F.w, F.y + (it->y - h / 2) * F.h, w * F.w, h * F.h);
}

static bool item_seen(const struct vitem *it) {
    return it->kind != VI_SOUND && V.t >= it->at - 1e-3 && V.t < it->at + it->len + 1e-3 && !it->roll;
}

static void view(struct ui *u, struct rect r) {
    fill(u->c, r, T.dark ? 0xFF101115 : 0xFFD6D8DF);
    float k = MIN((r.w - 20) / V.p->w, (r.h - 16) / V.p->h), s = u->c->s;
    if (k <= 0) return;
    F = center(r, floorf(V.p->w * k), floorf(V.p->h * k));
    int w = CLAMP((int)lrintf(F.w * s), 16, V.p->w), h = CLAMP((int)lrintf(F.h * s), 16, V.p->h);
    if (w != S.w || h != S.h) {
        pthread_mutex_lock(&S.mu);
        S.w = w, S.h = h, S.ask++;
        pthread_cond_broadcast(&S.go);
        pthread_mutex_unlock(&S.mu);
    }
    fill(u->c, F, 0xFF000000 | V.p->back);
    if (shown) draw_image(u->c, shown, F, 0, 1);
    NOTE("area\tPreview");
    int m = ui_hit(u, ui_id(u, "preview", 0, 0), r), hot = -1, corner = -1;
    struct vitem *it = V.item >= 0 && V.item < V.p->ni ? &V.p->it[V.item] : NULL;
    if (it && item_seen(it) && !V.playing) {
        struct rect b = item_box(it);
        round_line(u->c, inset(b, -3), 3, 1.5f, T.accent);
        for (int i = 0; i < 4; i++) {
            float x = i & 1 ? b.x + b.w + 3 : b.x - 3, y = i & 2 ? b.y + b.h + 3 : b.y - 3;
            disc(u->c, x, y, 5.5f, 0xFFFFFFFF), ring(u->c, x, y, 5.5f, 1.5f, T.accent);
            if (hypotf(u->mx - x, u->my - y) < 10) corner = i;
        }
    }
    for (int i = V.p->ni - 1; i >= 0 && hot < 0 && !V.playing; i--)
        if (item_seen(&V.p->it[i]) && inside(inset(item_box(&V.p->it[i]), -4), u->mx, u->my)) hot = i;
    if (m & (H_HOVER | H_DOWN)) {
        if (corner >= 0) u->cursor = corner == 0 || corner == 3 ? CUR_NWSE : CUR_NESW;
        else if (hot >= 0) u->cursor = CUR_MOVE;
    }
    if (m & H_PRESS) {
        H.what = 0, H.moved = false;
        if (corner >= 0 && it)
            H.what = 2, H.w = it->kind == VI_TITLE ? it->size : it->w,
            H.x = hypotf(u->mx - F.x - it->x * F.w, u->my - F.y - it->y * F.h);
        else if (hot >= 0)
            vs_choose(-1, hot), it = &V.p->it[hot], H.what = 1, H.dx = it->x - (u->mx - F.x) / F.w,
                                H.dy = it->y - (u->my - F.y) / F.h;
        else if (V.item >= 0) vs_choose(vid_at(V.p, V.t), -1);
        else if (!V.playing || inside(F, u->mx, u->my)) vs_choose(vid_at(V.p, V.t), -1);
        u->focus = 0;
    }
    if (m & H_DBL && hot >= 0 && V.p->it[hot].kind == VI_TITLE) u->focus = ptr_id(u, &V.text);
    if (H.what && (u->down || u->btn) && it) {
        if (u->dx || u->dy) H.moved = true;
        if (H.what == 1 && H.moved) {
            vs_keep(&H), it = &V.p->it[V.item];
            float x = (u->mx - F.x) / F.w + H.dx, y = (u->my - F.y) / F.h + H.dy;
            if (!(u->mods & M_ALT)) {  // the middle is easy to find
                if (fabsf(x - .5f) < .012f) x = .5f, fill(u->c, R(F.x + F.w / 2, F.y, 1, F.h), T.accent);
                if (fabsf(y - .5f) < .016f) y = .5f, fill(u->c, R(F.x, F.y + F.h / 2, F.w, 1), T.accent);
            }
            if (x != it->x || y != it->y) it->x = clampf(x, -.3f, 1.3f), it->y = clampf(y, -.3f, 1.3f), vs_changed();
        }
        if (H.what == 2 && H.moved && H.x > 2) {
            vs_keep(&H), it = &V.p->it[V.item];
            float q = hypotf(u->mx - F.x - it->x * F.w, u->my - F.y - it->y * F.h) / H.x;
            if (it->kind == VI_TITLE) it->size = clampf(H.w * q, 10, 600);
            else it->w = clampf(H.w * q, .03f, 3);
            vs_changed();
        }
    } else H.what = 0;
}

static void transport(struct ui *u, struct rect r) {
    double end = vid_end(V.p), step = (double)V.p->den / V.p->num;
    struct rect a = r;
    text_in(u->c, cut_left(&a, 190), A_LEFT, F_MONO, T.fs, sfmt("%s / %s", vs_clock(V.t), vs_clock(end)), T.text);
    if (icon_button(u, center(cut_right(&a, 36), 32, 32), V.win->ui.state & 4 ? "fullscreen-exit" : "fullscreen",
            "Only the film (F)", B_GHOST))
        win_state(V.win, 3);
    if (icon_button(
            u, center(cut_right(&a, 36), 32, 32), "repeat", "Again and again (L)", B_GHOST | (around ? B_ON : 0)))
        around = !around;
    struct rect s = cut_right(&a, 84);
    if (slider(u, inset2(s, 4, 7), &volume, 0, 1)) muted = false;
    if (icon_button(u, center(cut_right(&a, 34), 32, 32), muted || volume <= 0 ? "volume-mute" : "volume",
            "Sound of the preview", B_GHOST))
        muted = !muted;
    a = center(R(r.x, r.y, r.w, r.h), 210, r.h);
    if (icon_button(u, center(cut_left(&a, 42), 34, 34), "prev", "To the beginning (Home)", B_GHOST)) vs_seek(0, false);
    if (icon_button(u, center(cut_left(&a, 42), 34, 34), "chevron-left", "One picture back (Left)", B_GHOST))
        vs_play(false), vs_seek(V.t - step, false);
    if (icon_button(
            u, center(cut_left(&a, 42), 40, 40), V.playing ? "pause" : "play", "Play (Space)", B_PRIMARY | B_ROUND))
        vs_play(!V.playing);
    if (icon_button(u, center(cut_left(&a, 42), 34, 34), "chevron-right", "One picture on (Right)", B_GHOST))
        vs_play(false), vs_seek(V.t + step, false);
    if (icon_button(u, center(cut_left(&a, 42), 34, 34), "next", "To the end (End)", B_GHOST)) vs_seek(end, false);
}

// ---- the timeline
// ------------------------------------------------------------------------------------------------------------------------------------
enum { D_NONE, D_CLIP, D_IN, D_OUT, D_ITEM, D_AT, D_LEN, D_TIME };
static struct {
    int what, i, to;
    float x0;
    bool moved;
    struct vclip c;
    struct vitem it;
    double t;
} D;
static struct rect L;  // where it is drawn
static float at_x(double t) { return L.x + (t - V.left) * V.pps; }
static double at_t(float x) { return V.left + (x - L.x) / V.pps; }

static void closer(double v, double t, double *best, double *d) {
    if (fabs(v - t) < *d) *d = fabs(v - t), *best = v;
}

static double snapped(double t, const void *but) {  // cuts, titles and the playhead are easy to hit
    double best = t, d = 7 / V.pps;
    closer(0, t, &best, &d);
    if (D.what != D_TIME) closer(V.t, t, &best, &d);
    for (int i = 0; i <= V.p->nc; i++) closer(vid_start(V.p, i), t, &best, &d);
    for (int i = 0; i < V.p->ni; i++)
        if (&V.p->it[i] != but)
            closer(V.p->it[i].at, t, &best, &d), closer(V.p->it[i].at + V.p->it[i].len, t, &best, &d);
    return best;
}

static int lanes(bool sound, u8 *lane) {  // things at the same time lie in different rows
    double until[6] = { 0 };
    int n = 0;
    bool done[400] = { 0 };
    for (int k = 0; k < V.p->ni && k < 400; k++) {
        int b = -1;
        for (int i = 0; i < V.p->ni && i < 400; i++)
            if (!done[i] && (V.p->it[i].kind == VI_SOUND) == sound && (b < 0 || V.p->it[i].at < V.p->it[b].at)) b = i;
        if (b < 0) break;
        done[b] = true;
        int l = 0;
        while (l < 5 && until[l] > V.p->it[b].at + 1e-6) l++;
        until[l] = V.p->it[b].at + V.p->it[b].len, lane[b] = l, n = MAX(n, l + 1);
    }
    return n;
}

static void wave(
    struct ui *u, struct rect r, const struct vmedia *m, double from, double per_px, color col, float gain) {
    if (!m->nwave) return;
    float x0 = MAX(r.x, L.x), x1 = MIN(r.x + r.w, L.x + L.w), step = 2;
    p_begin(u->c);
    for (float x = x0; x < x1; x += step) {
        int a = (from + (x - r.x) * per_px) * WAVE, b = MAX(a + 1, (int)((from + (x + step - r.x) * per_px) * WAVE)),
            v = 0;
        for (int i = MAX(a, 0); i < b && i < m->nwave; i++) v = MAX(v, m->wave[i]);
        float h = MAX(1, MIN(1, v / 255.f * sqrtf(gain)) * r.h);
        p_move(x, r.y + r.h), p_line(x, r.y + r.h - h), p_line(x + step - .6f, r.y + r.h - h),
            p_line(x + step - .6f, r.y + r.h), p_close();
    }
    p_fill(col);
}

static void ruler(struct ui *u, struct rect r) {
    static const float S_[] = { .1f, .2f, .5f, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1200, 3600 };
    int k = 0;
    while (k < LEN(S_) - 1 && S_[k] * V.pps < 74) k++;
    float st = S_[k];
    int sub = k == 7 || k == 8 ? 3 : 5;
    for (long i = MAX(0, (long)(V.left / st)); at_x(i * (double)st) < r.x + r.w; i++) {
        float x = at_x(i * (double)st);
        fill(u->c, R(x, r.y + r.h - 9, 1, 9), T.dim);
        for (int j = 1; j < sub; j++) fill(u->c, R(at_x((i + (double)j / sub) * st), r.y + r.h - 4, 1, 4), T.faint);
        double t = i * (double)st;
        text(u->c, F_REG, T.fs - 3, x + 4, r.y + 3,
            st < 1          ? sfmt("%.1f s", t)
                : t >= 3600 ? sfmt("%d:%02d:%02d", (int)t / 3600, (int)t / 60 % 60, (int)t % 60)
                            : sfmt("%d:%02d", (int)t / 60, (int)t % 60),
            T.dim);
    }
}

static const char *clip_name(const struct vclip *c) {
    return c->kind == VC_COLOR ? "Colour" : base_name(VM[c->src]->path);
}

static void clip_out(struct ui *u, int i, struct rect r) {
    const struct vclip *c = &V.p->c[i];
    bool on = i == V.sel;
    struct box old = clip_to(u->c, r);
    if (c->kind == VC_COLOR) fill(u->c, r, 0xFF000000 | c->col[0]);
    else {
        fill(u->c, r, 0xFF2A2D36);
        const struct vmedia *m = VM[c->src];
        float th = r.h, tw = th * TW / TH;
        double per = c->speed / V.pps;
        for (float x = r.x + floorf(MAX(0, L.x - r.x) / tw) * tw; x < MIN(r.x + r.w, L.x + L.w); x += tw) {
            const struct image *q =
                vs_thumb(c->src, c->kind == VC_PIC ? 0 : c->in + (x - r.x + tw * .2f) * per, tw * per);
            if (q) draw_image(u->c, q, R(x, r.y, tw, th), 0, 1);
        }
        if (m->sound && c->kind == VC_FILM) {
            struct rect w = R(r.x, r.y + r.h - 18, r.w, 18);
            fill(u->c, w, 0x70000000);
            if (!c->mute && c->volume > 0) wave(u, w, m, c->in, per, 0xD070C8FF, c->volume);
        }
    }
    float x = MAX(r.x, L.x) + 6;
    const char *s = sfmt("%s%s%s", clip_name(c), c->speed != 1 ? sfmt("  %.4g×", c->speed) : "",
        c->mute && c->kind == VC_FILM ? "  without sound" : "");
    float w = MIN(text_w(F_MED, T.fs - 2.5f, s), r.x + r.w - x - 6);
    if (w > 14) {
        round_fill(u->c, R(x - 4, r.y + 3, w + 8, 17), 4, 0xA0000000);
        clip_to(u->c, R(x, r.y, w + 1, r.h)), text(u->c, F_MED, T.fs - 2.5f, x, r.y + 5, s, 0xFFFFFFFF);
    }
    u->c->clip = old;
    round_line(u->c, r, 5, on ? 2.5f : 1, on ? T.accent : 0x90000000);
}

static color item_color(int kind) { return (const color[]){ 0xFF7C5CFF, 0xFFE5823A, 0xFFD6409F, 0xFF12A594 }[kind]; }

static void item_out(struct ui *u, int i, struct rect r) {
    const struct vitem *it = &V.p->it[i];
    bool on = i == V.item;
    color c = item_color(it->kind);
    round_fill(u->c, r, 5, mix(c, T.bg, on ? .1f : .35f));
    struct box old = clip_to(u->c, r);
    if (it->kind == VI_SOUND && !it->mute)
        wave(u, inset2(r, 0, 2), VM[it->src], it->in, it->speed / V.pps, alpha(0xFFFFFFFF, .5f), it->volume);
    float x = MAX(r.x, L.x) + 5;
    icon(u->c,
        it->kind == VI_SOUND       ? it->mute ? "volume-mute" : "music"
            : it->kind == VI_TITLE ? "text"
            : it->kind == VI_PIC   ? "image"
                                   : "video",
        R(x, r.y, 14, r.h), 0xFFFFFFFF);
    char s[80];
    snprintf(s, sizeof(s), "%.70s", it->kind == VI_TITLE ? it->text : base_name(VM[it->src]->path));
    for (char *p = s; *p; p++)
        if (*p == '\n') *p = ' ';
    text_in(u->c, R(x + 19, r.y, MAX(0, r.x + r.w - x - 22), r.h), A_LEFT, F_MED, T.fs - 2.5f, s, 0xFFFFFFFF);
    u->c->clip = old;
    if (on) round_line(u->c, r, 5, 2, T.accent);
}

static void drag(struct ui *u) {
    if (!D.what) return;
    if (!u->down && !u->btn) {  // let go
        if (D.what == D_CLIP && D.moved && D.to != D.i && D.to != D.i + 1) {
            vs_keep(NULL);
            struct vclip c = V.p->c[D.i];
            vid_take(V.p, D.i);
            int to = D.to > D.i ? D.to - 1 : D.to;
            vid_put(V.p, to, c), vs_choose(to, -1), vs_changed();
        }
        if (D.what == D_IN || D.what == D_OUT || D.what == D_TIME) vs_seek(V.t, false);
        D.what = D_NONE;
        return;
    }
    if (fabsf(u->mx - D.x0) > 3) D.moved = true;
    double dt = (u->mx - D.x0) / V.pps;
    if (D.what == D_TIME) {
        static float last;
        if (u->mx != last || u->mpressed) last = u->mx, vs_seek(snapped(at_t(u->mx), NULL) - 0, true);
    }
    if (!D.moved) return;
    if (D.what == D_CLIP) {  // between which clips it falls
        D.to = V.p->nc;
        for (int i = V.p->nc - 1; i >= 0; i--)
            if (at_t(u->mx) < vid_start(V.p, i) + vid_len(&V.p->c[i]) / 2) D.to = i;
        return;
    }
    if (D.what == D_IN || D.what == D_OUT) {
        vs_keep(&D);
        struct vclip *c = &V.p->c[D.i];
        double most = c->kind == VC_FILM ? VM[c->src]->secs : 36000, step = (double)V.p->den / V.p->num * c->speed;
        if (c->kind != VC_FILM) c->out = CLAMP(D.c.out + (D.what == D_IN ? -dt : dt), .1, most);
        else if (D.what == D_IN) c->in = CLAMP(D.c.in + dt * c->speed, 0, c->out - step * 2);
        else {
            double a = vid_start(V.p, D.i), end = a + (D.c.out - c->in + dt * c->speed) / c->speed,
                   s = snapped(end, NULL);
            c->out =
                CLAMP(c->in + (fabs(s - a - vid_len(c)) < 1e-9 ? end - a : s - a) * c->speed, c->in + step * 2, most);
        }
        vs_changed();
        double a = vid_start(V.p, D.i);
        V.t = D.what == D_IN ? a : a + vid_len(c) - 1e-3;
        vs_seek(V.t, true);
        return;
    }
    if (D.what < D_ITEM || D.what > D_LEN) return;
    vs_keep(&D);
    struct vitem *it = &V.p->it[D.i];
    double most = it->kind == VI_SOUND || it->kind == VI_FILM ? VM[it->src]->secs : 0;
    if (D.what == D_ITEM) {
        double a = D.it.at + dt, s = snapped(a, it), e = snapped(a + it->len, it) - it->len;
        it->at = MAX(0, fabs(s - a) > 1e-9 ? s : e);
    } else if (D.what == D_LEN) {
        it->len = MAX(.1, snapped(D.it.at + D.it.len + dt, it) - it->at);
        if (most > 0) it->len = MIN(it->len, (most - it->in) / it->speed);
    } else {
        double a = CLAMP(snapped(D.it.at + dt, it), 0, D.it.at + D.it.len - .1), d = a - D.it.at;
        if (most > 0 && D.it.in + d * it->speed < 0) d = -D.it.in / it->speed;
        it->at = D.it.at + d, it->len = D.it.len - d;
        if (most > 0) it->in = D.it.in + d * it->speed;
    }
    vs_changed();
}

static void item_menu(struct ui *u) {
    static int of;
    (void)of;
    const struct vitem *it = V.item >= 0 && V.item < V.p->ni ? &V.p->it[V.item] : NULL;
    int m = menu(u, "vs-item",
        it && it->kind == VI_TITLE
            ? "cut:Cut here\tS|copy:The same again\tCtrl+D|-|arrow-up:In front of the others|trash:Delete\tDel"
            : "cut:Cut here\tS|copy:The same again\tCtrl+D|-|arrow-up:In front of the others|trash:Delete\tDel|-|volume-mute:Sound on or off");
    if (!it) return;
    if (m == 0) vs_split();
    if (m == 1) vs_again();
    if (m == 3) {
        vs_keep(NULL);
        struct vitem b = V.p->it[V.item];
        vid_drop(V.p, V.item), vid_add(V.p, b), vs_choose(-1, V.p->ni - 1), vs_changed();
    }
    if (m == 4) vs_delete();
    if (m == 6) vs_keep(NULL), V.p->it[V.item].mute ^= 1, vs_changed();
}

static void sound_off(void) {  // the sound of a clip becomes a thing of its own
    struct vclip *c = &V.p->c[V.sel];
    if (c->kind != VC_FILM || !VM[c->src]->sound) return;
    vs_keep(NULL), c = &V.p->c[V.sel];
    struct vitem it = { .id = vid_id(),
        .kind = VI_SOUND,
        .src = c->src,
        .at = vid_start(V.p, V.sel),
        .len = vid_len(c),
        .in = c->in,
        .volume = c->volume,
        .fade_in = c->fade_in,
        .fade_out = c->fade_out,
        .speed = c->speed,
        .alpha = 1,
        .w = .3f,
        .size = 60 };
    c->mute = true;
    vid_add(V.p, it), vs_choose(-1, V.p->ni - 1), vs_changed();
}

static void clip_menu(struct ui *u) {
    int m = menu(u, "vs-clip",
        "cut:Cut here\tS|copy:The same again\tCtrl+D|trash:Delete\tDel|-|chevron-right:The part before is not needed\tQ|chevron-left:The part after is not needed\tW|-|volume-mute:Sound on or off\tM|music:The sound as a part of its own|layers:Over the film instead");
    if (V.sel < 0 || V.sel >= V.p->nc) return;
    struct vclip *c = &V.p->c[V.sel];
    double d = V.t - vid_start(V.p, V.sel);
    if (m == 0) vs_split();
    if (m == 1) vs_again();
    if (m == 2) vs_delete();
    if ((m == 4 || m == 5) && d > .04 && d < vid_len(c) - .04) {
        vs_keep(NULL), c = &V.p->c[V.sel];
        if (c->kind != VC_FILM) c->out = m == 4 ? c->out - d : d;
        else if (m == 4) c->in += d * c->speed;
        else c->out = c->in + d * c->speed;
        vs_changed();
        if (m == 4) vs_seek(vid_start(V.p, V.sel), false);
    }
    if (m == 7 && c->kind == VC_FILM) vs_keep(NULL), V.p->c[V.sel].mute ^= 1, vs_changed();
    if (m == 8) sound_off();
    if (m == 9 && c->kind != VC_COLOR) {
        vs_keep(NULL), c = &V.p->c[V.sel];
        struct vitem it = { .id = vid_id(),
            .kind = c->kind == VC_PIC ? VI_PIC : VI_FILM,
            .src = c->src,
            .at = vid_start(V.p, V.sel),
            .len = vid_len(c),
            .in = c->in,
            .volume = c->volume,
            .speed = c->speed,
            .mute = c->mute,
            .x = .76f,
            .y = .27f,
            .w = .36f,
            .alpha = 1,
            .size = 60,
            .come_s = .5f,
            .go_s = .5f };
        vid_take(V.p, V.sel);
        vid_add(V.p, it), vs_choose(-1, V.p->ni - 1), vs_changed();
    }
}

static void timeline(struct ui *u, struct rect r) {
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line);
    struct rect bar = cut_top(&r, 40), b = inset2(bar, 8, 4);
    bool has = V.sel >= 0 || V.item >= 0;
    if (button(u, cut_left(&b, 76), "cut|Cut", B_GHOST)) vs_split();
    if (icon_button(u, center(cut_left(&b, 34), 30, 30), "trash", "Delete (Del)", B_GHOST | (has ? 0 : B_OFF)))
        vs_delete();
    if (icon_button(
            u, center(cut_left(&b, 34), 30, 30), "copy", "The same again (Ctrl+D)", B_GHOST | (has ? 0 : B_OFF)))
        vs_again();
    cut_left(&b, 8);
    if (button(u, cut_left(&b, 82), "text|Title", B_GHOST)) vs_title(0);
    if (button(u, cut_left(&b, vs_voice_on() ? 128 : 84),
            vs_voice_on() ? sfmt("stop|Stop  %s", vs_clock(R_.n / (double)RATE)) : "mic|Voice",
            vs_voice_on() ? B_DANGER : B_GHOST))
        vs_voice();
    if (icon_button(
            u, center(cut_right(&b, 34), 30, 30), "fullscreen", "The whole film (Z)", B_GHOST | (V.fit ? B_ON : 0)))
        V.fit = true;
    float z = logf(V.pps), z0 = z;
    if (icon_button(u, center(cut_right(&b, 32), 28, 28), "zoom-in", "Closer (+)", B_GHOST)) z += .4f;
    if (slider(u, inset2(cut_right(&b, 120), 4, 6), &z, logf(.2f), logf(400))) z0 = -99;
    if (icon_button(u, center(cut_right(&b, 32), 28, 28), "zoom-out", "Further away (-)", B_GHOST)) z -= .4f;
    struct rect gut = cut_left(&r, 34);
    L = r, L.x += 6, L.w -= 12;
    double end = vid_end(V.p);
    if (V.fit) V.pps = clampf((L.w - 60) / MAX(end, 1), .05f, 400), V.left = 0;
    if (z != z0) {
        double keep = V.t >= V.left && at_x(V.t) < L.x + L.w ? V.t : V.left + L.w / V.pps / 2;
        float x = at_x(keep);
        V.fit = false, V.pps = clampf(expf(z), .05f, 400), V.left = MAX(0, keep - (x - L.x) / V.pps);
    }
    struct box old = clip_to(u->c, r);
    struct rect rl = cut_top(&r, 24);
    ruler(u, rl);
    u8 lo[400] = { 0 }, ls[400] = { 0 };
    int no = MAX(1, lanes(false, lo)), ns = MAX(1, lanes(true, ls));
    float free_ = r.h - 10, hc = clampf(free_ * .42f, 40, 78), ho = clampf((free_ - hc) * .45f / no, 13, 27),
          hs = clampf((free_ - hc - ho * no) / ns, 13, 36);
    float y0 = r.y + 4, yc = y0 + no * (ho + 2) + 2, ys = yc + hc + 4;
    u->c->clip = old;
    icon(u->c, "text", center(R(gut.x, y0, gut.w, ho), 16, 16), T.faint),
        icon(u->c, "video", center(R(gut.x, yc, gut.w, hc), 16, 16), T.faint),
        icon(u->c, "music", center(R(gut.x, ys, gut.w, hs), 16, 16), T.faint);
    old = clip_to(u->c, R(L.x - 6, r.y - 24, L.w + 12, r.h + 24));
    // empty places
    NOTE("area\tTime");
    int h = ui_hit(u, ui_id(u, "ruler", 0, 0), rl);
    if (h & H_PRESS) D.what = D_TIME, D.x0 = u->mx, D.moved = true, vs_play(false), u->focus = 0;
    NOTE("area\tTimeline");
    int e = ui_hit(u, ui_id(u, "lanes", 0, 0), r);
    if (e & H_PRESS) vs_choose(-1, -1), D.what = D_TIME, D.x0 = u->mx, D.moved = true, vs_play(false), u->focus = 0;
    if (inside(R(rl.x, rl.y, rl.w, rl.h + r.h), u->mx, u->my) && u->wheel && u->layer >= u->top_layer) {
        if (u->mods & M_CTRL) {
            double t = at_t(u->mx);
            V.fit = false, V.pps = clampf(V.pps * powf(1.2f, -u->wheel), .05f, 400),
            V.left = MAX(0, t - (u->mx - L.x) / V.pps);
        } else if (!V.fit) V.left = CLAMP(V.left + u->wheel * 60 / V.pps, 0, MAX(0, end - L.w / V.pps * .3));
        u->wheel = 0;
    }
    round_fill(u->c, R(L.x - 4, yc, L.w + 8, hc), 5, alpha(T.text, .05f));
    if (!V.p->nc)
        text_in(u->c, R(L.x + 10, yc, L.w - 20, hc), A_LEFT, F_REG, T.fs - 1,
            "Films and pictures come here, one after another.", T.faint);
    if (lanes(false, lo) == 0)
        text_in(u->c, R(L.x + 10, y0, L.w - 20, ho), A_LEFT, F_REG, T.fs - 2, "Titles, and pictures over the film",
            T.faint);
    if (lanes(true, ls) == 0)
        text_in(u->c, R(L.x + 10, ys, L.w - 20, hs), A_LEFT, F_REG, T.fs - 2, "Music, voices and sounds", T.faint);
    // the clips
    int cut_ = -1;
    for (int i = 0; i < V.p->nc; i++) {
        double a = vid_start(V.p, i), len = vid_len(&V.p->c[i]);
        struct rect q = R(at_x(a), yc, MAX(2, len * V.pps), hc);
        if (q.x > L.x + L.w || q.x + q.w < L.x - 6) continue;
        if (D.what == D_CLIP && D.moved && D.i == i) q.y -= 5;
        clip_out(u, i, q);
        NOTE("clip\t%s", clip_name(&V.p->c[i]));
        int k = ui_hit(u, ui_id(u, "clip", V.p->c[i].id, 0), q);
        float g = MIN(9, q.w / 4);
        int edge = u->mx < q.x + g ? D_IN : u->mx > q.x + q.w - g ? D_OUT : D_CLIP;
        if (k & H_HOVER && !D.what) {
            u->cursor = edge == D_CLIP ? CUR_HAND : CUR_EW;
            if (edge != D_CLIP) round_fill(u->c, R(edge == D_IN ? q.x : q.x + q.w - 6, q.y, 6, q.h), 3, T.accent);
        }
        if (k & H_PRESS)
            vs_choose(i, -1), D.what = edge, D.i = D.to = i, D.x0 = u->mx, D.moved = false, D.c = V.p->c[i],
                              vs_play(false), u->focus = 0;
        if (k & H_RCLICK) vs_choose(i, -1), menu_open(u, "vs-clip");
        if (k & H_CLICK && !D.moved && edge == D_CLIP) vs_seek(at_t(u->mx), false);
    }
    for (int i = 0; i < V.p->nc - 1; i++) {  // how one goes over into the next
        double t = vid_start(V.p, i + 1), len = vid_trans(V.p, i);
        float x = at_x(t + len / 2);
        if (x < L.x - 10 || x > L.x + L.w + 10) continue;
        if (len > 0) {
            struct rect q = R(at_x(t), yc, len * V.pps, hc);
            fill(u->c, q, 0x60FFFFFF);
            line(u->c, q.x, q.y + q.h, q.x + q.w, q.y, 1.5f, 0xE0FFFFFF);
        }
        if (vid_len(&V.p->c[i]) * V.pps < 26 || vid_len(&V.p->c[i + 1]) * V.pps < 26) continue;
        struct rect q = center(R(x - 11, yc, 22, hc), 20, 20);
        NOTE("button\tChange %d", i + 1);
        int k = ui_hit(u, ui_id(u, "change", V.p->c[i].id, 0), q);
        round_fill(u->c, q, 10, len > 0 || k & H_HOVER ? T.accent : 0xFF50545F), round_line(u->c, q, 10, 1, 0xFFFFFFFF);
        icon(u->c, len > 0 ? "layers" : "plus", center(q, 12, 12), 0xFFFFFFFF);
        tooltip(u, q, len > 0 ? VT_NAME[V.p->c[i].trans] : "How one goes over into the next");
        if (k & H_CLICK) vs_choose(i, -1), V.part = VP_CHANGE;
        cut_ = i;
    }
    (void)cut_;
    // titles, pictures and sounds
    for (int i = 0; i < V.p->ni && i < 400; i++) {
        const struct vitem *it = &V.p->it[i];
        bool sd = it->kind == VI_SOUND;
        struct rect q =
            R(at_x(it->at), sd ? ys + ls[i] * (hs + 2) : y0 + lo[i] * (ho + 2), MAX(3, it->len * V.pps), sd ? hs : ho);
        if (q.x > L.x + L.w || q.x + q.w < L.x - 6) continue;
        item_out(u, i, q);
        NOTE("part\t%s", it->kind == VI_TITLE ? "Title" : base_name(VM[it->src]->path));
        int k = ui_hit(u, ui_id(u, "item", it->id, 0), q);
        float g = MIN(8, q.w / 4);
        int edge = u->mx < q.x + g ? D_AT : u->mx > q.x + q.w - g ? D_LEN : D_ITEM;
        if (k & H_HOVER && !D.what) u->cursor = edge == D_ITEM ? CUR_HAND : CUR_EW;
        if (k & H_PRESS)
            vs_choose(-1, i), D.what = edge, D.i = i, D.x0 = u->mx, D.moved = false, D.it = V.p->it[i], u->focus = 0;
        if (k & H_RCLICK) vs_choose(-1, i), menu_open(u, "vs-item");
        if (k & H_CLICK && !D.moved && !V.playing && !item_seen(it) && !sd)
            vs_seek(it->at + MIN(it->len / 2, it->come_s + .1), false);
    }
    drag(u);
    if (D.what == D_CLIP && D.moved) {
        float x = at_x(vid_start(V.p, D.to));
        round_fill(u->c, R(x - 2, yc - 4, 4, hc + 8), 2, T.accent), u->cursor = CUR_MOVE;
    }
    // now
    if (V.playing && !V.fit && !D.what) {
        float x = at_x(V.t);
        if (x > L.x + L.w - 50 || x < L.x) V.left = MAX(0, V.t - 40 / V.pps);
    }
    float x = at_x(V.t);
    if (x >= L.x - 6 && x <= L.x + L.w + 6) {
        fill(u->c, R(x - .75f, rl.y + 12, 1.5f, r.h + 14), T.bad);
        p_begin(u->c), p_move(x - 6, rl.y + 6), p_line(x + 6, rl.y + 6), p_line(x + 6, rl.y + 14), p_line(x, rl.y + 21),
            p_line(x - 6, rl.y + 14), p_close(), p_fill(T.bad);
    }
    u->c->clip = old;
    clip_menu(u), item_menu(u);
}

// ---- writing the film
// ------------------------------------------------------------------------------------------------------------------------------------
static const struct {
    const char *kind, *name, *about;
} EK[] = { { "mp4", "MP4 film", "H.264 and AAC: plays on every phone, television and computer." },
    { "mkv", "MKV film", "The same inside, for players on computers." },
    { "mov", "MOV film", "The same inside, for programs from Apple." },
    { "avi", "AVI film", "Motion JPEG: large, for old devices." },
    { "gif", "GIF, a moving picture", "Without sound and with few colours, for messages and web pages." },
    { "m4a", "Only the sound: M4A", "AAC, small." }, { "wav", "Only the sound: WAV", "Without loss, large." },
    { "flac", "Only the sound: FLAC", "Without loss, half as large." } };
static struct {
    bool show;
    int kind, size, fps, quality;
    int sound;
    char dir[PATH_MAX], name[200];
    struct task t;
    struct vproj *p;
    struct vhow how;
    volatile float part;
    char err[400], done[PATH_MAX];
    int r;
    double t0;
} X
= { .quality = 75, .sound = 1 };

static void export_open(void) {
    if (!V.open || V.busy || vid_end(V.p) <= 0) return;
    vs_play(false);
    if (!*X.dir) snprintf(X.dir, sizeof(X.dir), "%s/Videos", home_dir());
    const char *n = *V.path             ? base_name(V.path)
        : V.p->nc && V.p->c[0].src >= 0 ? base_name(VM[V.p->c[0].src]->path)
                                        : "Film";
    const char *dot = strrchr(n, '.');
    snprintf(X.name, sizeof(X.name), "%.*s", dot && dot > n ? (int)(dot - n) : (int)strlen(n), n);
    X
    .show = true;
}

static void export_fn(struct task *t) {
    X
    .r = vid_write(X.p, &X.how, &X.part, &t->stop, X.err, sizeof(X.err));
}

static void export_done(struct task *t) {
    V.busy = false;
    vid_unref(X.p), X
    .p = NULL;
    if (X.r) {
        say(t->stop ? "Stopped. Nothing was written." : sfmt("The film was not written: %s", X.err), !t->stop);
        return;
    }
    struct stat st = { 0 };
    stat(X.how.path, &st);
    snprintf(X.done, sizeof(X.done), "%s", X.how.path);
    say(sfmt("Written: “%s”, %s", base_name(X.how.path), size_str(st.st_size)), false);
    if (now_s() - X.t0 > 20) notify("The film is ready", base_name(X.how.path), "video");
}

static void export_start(int w, int h, int num, int den) {
    mkdirs(X.dir);
    X
    .how = (struct vhow) {
        .w = w, .h = h, .num = num, .den = den, .quality = X
        .quality, .sound = X
        .sound
    };
    snprintf(X.how.kind, sizeof(X.how.kind), "%s", EK[X.kind].kind);
    snprintf(X.how.path, sizeof(X.how.path), "%s", free_name(X.dir, sfmt("%s.%s", X.name, EK[X.kind].kind)));
    vs_play(false);
    X
    .p = vid_clone(V.p), X
    .part = 0, X
    .show = false, V.busy = true, X
    .t0 = now_s(), *X
    .done = 0;
    task_start(&X.t, export_fn, export_done, NULL);
}

static void export_view(struct ui *u) {
    if (V.busy) {
        struct rect r = modal(u, 420, 168, "The film is being written");
        float p = X
        .part;
        double gone = now_s() - X
        .t0, left = p > .02f ? gone / p * (1 - p) : 0;
        text_in(u->c, cut_top(&r, 28), A_LEFT, F_REG, T.fs, base_name(X.how.path), T.dim);
        progress(u, inset2(cut_top(&r, 22), 0, 7), p);
        struct rect b = cut_bottom(&r, 36);
        text_in(u->c, cut_top(&r, 24), A_LEFT, F_REG, T.fs - 1,
            sfmt("%d %%%s", (int)(p * 100),
                left > 1 ? sfmt(", about %s left",
                               left < 90 ? sfmt("%d s", (int)left + 1) : sfmt("%d min", (int)(left / 60 + 1)))
                         : ""),
            T.dim);
        if (button(u, cut_right(&b, 100), "Stop", 0)) X
        .t.stop = true;
        modal_end(u);
        ui_wake(u, .15);
        return;
    }
    if (!X.show) return;
    bool only = X
    .kind >= 5, gif = X
    .kind == 4;
    static char kinds[300], sizes[300];
    if (!*kinds)
        for (int i = 0; i < LEN(EK); i++)
            snprintf(kinds + strlen(kinds), sizeof(kinds) - strlen(kinds), "%s%s", i ? "|" : "", EK[i].name);
    static const int P_[] = { 0, 2160, 1440, 1080, 720, 480, 360, 240 }, FR[] = { 0, 24, 25, 30, 50, 60 },
                     GF[] = { 15, 10, 20, 25 };
    int small = MIN(V.p->w, V.p->h);
    *sizes = 0;
    for (int i = 0; i < LEN(P_); i++) {
        double k = i ? (double)P_[i] / small : 1;
        snprintf(sizes + strlen(sizes), sizeof(sizes) - strlen(sizes), "%s%s%d × %d",
            i ? "|" : "As it is: ", i ? sfmt("%dp: ", P_[i]) : "", (int)lrint(V.p->w * k / 2) * 2,
            (int)lrint(V.p->h * k / 2) * 2);
    }
    struct rect r = modal(u, 470, 388, "Write the film"), s = cut_top(&r, 36);
    text_in(u->c, cut_left(&s, 96), A_LEFT, F_REG, T.fs, "Name", T.dim);
    bool go = textbox(u, inset2(s, 0, 2), X.name, sizeof(X.name), "Name of the file", E_FOCUS) == 2;
    s = cut_top(&r, 36), text_in(u->c, cut_left(&s, 96), A_LEFT, F_REG, T.fs, "Folder", T.dim);
    if (button(u, inset2(s, 0, 2), sfmt("folder|%s", short_path(X.dir)), B_LEFT))
        asking = VS_FOLDER, pick = (struct picker){ .open = true, .dirs = true, .title = "Where the film goes" },
        snprintf(pick.dir, sizeof(pick.dir), "%s", X.dir);
    s = cut_top(&r, 36), text_in(u->c, cut_left(&s, 96), A_LEFT, F_REG, T.fs, "Kind", T.dim);
    if (dropdown(u, inset2(s, 0, 2), kinds, &X.kind) && X.kind == 4) X
    .size = small > 480 ? 5 : 0, X
    .fps = 0;
    text_in(u->c, cut_top(&r, 24), A_LEFT, F_REG, T.fs - 1, EK[X.kind].about, T.dim);
    if (!only) {
        s = cut_top(&r, 36), text_in(u->c, cut_left(&s, 96), A_LEFT, F_REG, T.fs, "Size", T.dim);
        dropdown(u, inset2(s, 0, 2), sizes, &X.size);
        s = cut_top(&r, 36), text_in(u->c, cut_left(&s, 96), A_LEFT, F_REG, T.fs, "Pictures", T.dim);
        X
        .fps = MIN(X.fps, gif ? LEN(GF) - 1 : LEN(FR) - 1);
        dropdown(u, inset2(s, 0, 2),
            gif ? "15 in a second|10 in a second|20 in a second|25 in a second"
                : sfmt(
                      "As it is: %.4g in a second|24 in a second|25 in a second|30 in a second|50 in a second|60 in a second",
                      (double)V.p->num / V.p->den),
            &X.fps);
        if (!gif) {
            float v = X
            .quality;
            s = cut_top(&r, 34), text_in(u->c, cut_left(&s, 96), A_LEFT, F_REG, T.fs, "Quality", T.dim);
            text_in(u->c, cut_right(&s, 84), A_RIGHT, F_REG, T.fs - 1,
                X.quality >= 90       ? "best"
                    : X.quality >= 65 ? "good"
                    : X.quality >= 40 ? "medium"
                                      : "small file",
                T.text);
            if (slider(u, inset2(s, 0, 7), &v, 10, 100)) X
            .quality = lroundf(v);
            checkbox(u, cut_top(&r, 30), "With sound", &X.sound);
        }
    }
    struct rect e = cut_bottom(&r, 38);
    text_in(u->c, cut_left(&e, 150), A_LEFT, F_REG, T.fs - 1, sfmt("%s long", vs_clock(vid_end(V.p))), T.dim);
    if ((button(u, cut_right(&e, 120), "download|Write", B_PRIMARY) || ui_accept(u) || go) && *X.name &&
        !strchr(X.name, '/') && !pick.open) {
        double k = X
        .size ? (double)P_[X.size] / small : 1;
        int f = gif ? GF[X.fps] : FR[X.fps];
        export_start((int)lrint(V.p->w * k / 2) * 2, (int)lrint(V.p->h * k / 2) * 2, f, f ? 1 : 0);
    }
    cut_right(&e, 8);
    if (button(u, cut_right(&e, 90), "Cancel", 0) || (!pick.open && ui_key(u, 0, KEY_ESC))) X
    .show = false;
    modal_end(u);
}

static void snapshot(void) {  // this moment, in the full size of the film
    struct vpool *q = vpool_new();
    char d[PATH_MAX], err[200] = "";
    snprintf(d, sizeof(d), "%s/Pictures", home_dir()), mkdirs(d);
    char f[PATH_MAX];
    snprintf(f, sizeof(f), "%s", free_name(d, "Film.png"));
    struct image *m = vid_frame(V.p, q, MIN(V.t, MAX(0, vid_end(V.p) - .001)), V.p->w, V.p->h, false);
    struct pixout *x = m ? po_open(f, PO_PNG, m->w, m->h, &(struct pohow){ 0 }, err, sizeof(err)) : NULL;
    bool ok = x;
    for (int i = 0; ok && i < po_passes(x); i++) ok = po_rows(x, m->px, m->h, m->w);
    if (x) ok = po_close(x, ok, err, sizeof(err));
    image_free(m), vpool_free(q);
    say(ok ? sfmt("Saved as “%s” in Pictures", base_name(f)) : sfmt("The picture was not saved: %s", err), !ok);
}

// ---- the start page
// -----------------------------------------------------------------------------------------------------------------------------------------
static void start(struct ui *u, struct rect r) {
    static char *list;
    static double read_at = -9;
    static struct scroll sc;
    if (u->t - read_at > 2) free(list), list = read_file(config_path("vidstudio-recent"), NULL), read_at = u->t;
    struct rect in = scroll_begin(u, r, &sc);
    float y0 = in.y, w = MIN(in.w - 48, 760);
    in = R(in.x + (in.w - w) / 2, in.y + 28, w, 1e6f);
    struct rect t = cut_top(&in, 76);
    app_icon(u->c, "vidstudio", cut_left(&t, 76)), cut_left(&t, 18);
    text_in(u->c, R(t.x, t.y + 8, t.w, 34), A_LEFT, F_BOLD, 26, "Vectra Video Studio", T.text);
    text_in(u->c, R(t.x, t.y + 42, t.w, 24), A_LEFT, F_REG, T.fs + 1,
        "Cut films, join them, add titles, music and effects. Your files stay as they are.", T.dim);
    cut_top(&in, 22);
    t = cut_top(&in, 44);
    if (button(u, inset2(cut_left(&t, w / 3), 4, 0), "video|Choose films or pictures", B_PRIMARY)) vs_ask(VS_ADD);
    if (button(u, inset2(cut_left(&t, w / 3), 4, 0), "file-plus|Empty film", 0)) fresh(), V.open = true;
    if (button(u, inset2(cut_left(&t, w / 3), 4, 0), "folder-open|Open a project", 0)) vs_ask(VS_OPEN);
    cut_top(&in, 26);
    if (!film_there())
        text_wrap(u->c, cut_top(&in, 50), A_LEFT, F_REG, T.fs,
            "The part of VectraOS that reads and writes films is not on this disk. It is on the medium that VectraOS was installed from.",
            T.warn);
    int k = 0;
    for (char *s = list; s && *s && k < 10; s += strcspn(s, "\n"), s += *s == '\n') {
        char p[PATH_MAX];
        struct stat st;
        snprintf(p, sizeof(p), "%.*s", (int)strcspn(s, "\n"), s);
        if (stat(p, &st)) continue;
        if (!k++) heading(u, cut_top(&in, 30), "Projects");
        struct rect q = cut_top(&in, 46);
        NOTE("row\t%s", base_name(p));
        int h = list_row(u, q, (const void *)(size_t)(ui_id(u, p, 0, 0) | 1), false);
        q = inset2(q, 10, 0);
        icon(u->c, "video", center(cut_left(&q, 30), 20, 20), T.accent);
        text_in(u->c, cut_right(&q, 150), A_RIGHT, F_REG, T.fs - 1, when_str(st.st_mtime), T.dim);
        text_in(u->c, R(q.x + 6, q.y + 4, q.w - 6, 20), A_LEFT, F_MED, T.fs, base_name(p), T.text);
        text_in(u->c, R(q.x + 6, q.y + 23, q.w - 6, 18), A_LEFT, F_REG, T.fs - 2, short_path(p), T.dim);
        if (h & H_CLICK) snprintf(then_path, sizeof(then_path), "%s", p), leave(3);
    }
    if (!k) caption(u, cut_top(&in, 30), "Files can also be dragged into this window.", A_LEFT);
    scroll_end(u, r, &sc, in.y - y0 + 30);
}

// ---- the window
// -----------------------------------------------------------------------------------------------------------------------------------------------
static void keys(struct ui *u) {
    if (!V.open || V.busy || u->pop.id || u->layer < u->top_layer) return;
    if (ui_key(u, M_CTRL, 'S')) save();
    if (ui_key(u, M_CTRL | M_SHIFT, 'S')) vs_ask(VS_SAVE);
    if (ui_key(u, M_CTRL, 'E')) export_open();
    if (ui_key(u, M_CTRL, 'I')) vs_ask(VS_ADD);
    if (u->was_typing && u->focus) {
        if (ui_key(u, 0, KEY_ESC)) u->focus = 0;
        return;
    }
    double step = (double)V.p->den / V.p->num;
    if (ui_key(u, M_CTRL, 'Z')) vs_undo(false);
    if (ui_key(u, M_CTRL | M_SHIFT, 'Z') || ui_key(u, M_CTRL, 'Y')) vs_undo(true);
    if (ui_key(u, 0, ' ') || ui_key(u, 0, 'K')) vs_play(!V.playing);
    if (ui_key(u, 0, KEY_LEFT)) vs_play(false), vs_seek(V.t - step, false);
    if (ui_key(u, 0, KEY_RIGHT)) vs_play(false), vs_seek(V.t + step, false);
    if (ui_key(u, M_SHIFT, KEY_LEFT)) vs_seek(V.t - 1, false);
    if (ui_key(u, M_SHIFT, KEY_RIGHT)) vs_seek(V.t + 1, false);
    if (ui_key(u, 0, KEY_HOME)) vs_seek(0, false);
    if (ui_key(u, 0, KEY_END)) vs_seek(vid_end(V.p), false);
    if (ui_key(u, 0, KEY_UP) || ui_key(u, 0, KEY_DOWN)) {  // from cut to cut
        double b = u->key == KEY_UP ? 0 : vid_end(V.p);
        for (int i = 0; i <= V.p->nc; i++) {
            double s = vid_start(V.p, i);
            if (u->key == KEY_UP ? s < V.t - 1e-3 && s > b : s > V.t + 1e-3 && s < b) b = s;
        }
        vs_seek(b, false);
    }
    if (ui_key(u, 0, 'S')) vs_split();
    if (ui_key(u, 0, 'T')) vs_title(0);
    if (ui_key(u, 0, 'Q') || ui_key(u, 0, 'W')) {
        int i = vid_at(V.p, V.t);
        if (i >= 0) {
            double d = V.t - vid_start(V.p, i);
            struct vclip *c = &V.p->c[i];
            if (d > .04 && d < vid_len(c) - .04) {
                bool front = u->key == 'q' || u->key == 'Q';
                vs_keep(NULL), c = &V.p->c[i];
                if (c->kind != VC_FILM) c->out = front ? c->out - d : d;
                else if (front) c->in += d * c->speed;
                else c->out = c->in + d * c->speed;
                vs_choose(i, -1), vs_changed();
                if (front) vs_seek(vid_start(V.p, i), false);
            }
        }
    }
    if (ui_key(u, 0, 'L')) around = !around;
    if (ui_key(u, 0, 'P')) snapshot();
    if (ui_key(u, 0, 'F') || ui_key(u, 0, KEY_F11)) win_state(V.win, 3);
    if (ui_key(u, 0, 'Z')) V.fit = true;
    if (ui_key(u, 0, '+') || ui_key(u, 0, '=') || ui_key(u, M_CTRL, '+')) V.fit = false, V.pps = MIN(V.pps * 1.4f, 400);
    if (ui_key(u, 0, '-') || ui_key(u, M_CTRL, '-')) V.fit = false, V.pps = MAX(V.pps / 1.4f, .05f);
    if (ui_key(u, M_CTRL, 'D')) vs_again();
    if (ui_key(u, 0, 'M')) {
        if (V.item >= 0) vs_keep(NULL), V.p->it[V.item].mute ^= 1, vs_changed();
        else if (V.sel >= 0) vs_keep(NULL), V.p->c[V.sel].mute ^= 1, vs_changed();
    }
    if (ui_key(u, 0, KEY_DELETE) || ui_key(u, 0, KEY_BACKSPACE)) vs_delete();
    if (ui_key(u, 0, KEY_ESC)) {
        if (u->state & 4) win_state(V.win, 3);
        else vs_choose(-1, -1);
    }
}

static void frame(struct ui *u, void *x) {
    B.now++;
    if (!u->down && !u->btn) V.held = NULL;
    voice_take();
    look_on(u);
    if (u->dropped) take(u->dropped);
    if (V.open && u->state & 4) {  // only the film
        struct rect r = R(0, 0, u->w, u->h), b = cut_bottom(&r, 48);
        fill(u->c, R(0, 0, u->w, u->h), 0xFF000000);
        view(u, r);
        fill(u->c, b, T.side);
        transport(u, inset2(b, 14, 0));
        keys(u), publish();
        return;
    }
    struct rect b, r = header_bar(u, 48, &b);
    if (!V.open) {
        text_in(u->c, inset2(b, 10, 0), A_LEFT, F_MED, T.fs + 1, "Vectra Video Studio", T.text);
        start(u, r);
    } else {
        static float side = 236, low = 250;
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "home", "Start page", B_GHOST)) leave(2);
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "folder-open", "Open a project (Ctrl+O)", B_GHOST))
            vs_ask(VS_OPEN);
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "save", "Save the project (Ctrl+S)", B_GHOST)) save();
        cut_left(&b, 6);
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "undo", "Undo (Ctrl+Z)", B_GHOST | (V.npast ? 0 : B_OFF)))
            vs_undo(false);
        if (icon_button(
                u, center(cut_left(&b, 36), 32, 32), "redo", "Redo (Ctrl+Shift+Z)", B_GHOST | (V.nnext ? 0 : B_OFF)))
            vs_undo(true);
        if (button(u, center(cut_right(&b, 124), 118, 32), "download|Write film",
                B_PRIMARY | (vid_end(V.p) > 0 ? 0 : B_OFF)))
            export_open();
        if (icon_button(u, center(cut_right(&b, 38), 32, 32), "camera", "This moment as a picture (P)",
                B_GHOST | (vid_end(V.p) > 0 ? 0 : B_OFF)))
            snapshot();
        if (*X.done && button(u, center(cut_right(&b, 112), 106, 30), "play|Play it", B_GHOST)) open_file(X.done);
        text_in(u->c, inset2(b, 10, 0), A_CENTER, F_MED, T.fs,
            sfmt("%s%s", *V.path ? base_name(V.path) : "New film", dirty() ? " •" : ""), T.text);
        low = splitter(u, r, &low, 190, MAX(200, r.h - 260), true) ? low : low;
        struct rect tl = cut_bottom(&r, clampf(low, 190, MAX(200, r.h - 220)));
        struct rect lp = cut_left(&r, side), rp = cut_right(&r, 292);
        vs_left(u, lp);
        struct rect tr = cut_bottom(&r, 46);
        view(u, r);
        fill(u->c, tr, T.bg), transport(u, inset2(tr, 12, 0));
        looks_ready();
        vs_right(u, rp);
        timeline(u, tl);
        keys(u);
        publish();
        if (V.p->nc || V.p->ni) bee_wake();
        if (vs_voice_on()) ui_wake(u, .05);
    }
    if (ui_key(u, M_CTRL, 'O')) vs_ask(V.open ? VS_OPEN : VS_ADD);
    export_view(u);
    if (leaving && dirty() && !V.busy) {
        int a = ask3(u, "Save the project?",
            "The film can only be changed later when its project is saved. The files it is made of stay as they are.",
            "Save", "Do not save");
        int how = leaving;
        if (a == 1) {
            if (save()) leave(how);
            else leaving = 0;  // the dialog for the name comes first
        } else if (a == 2) leaving = 0;
        else if (a == 3) V.saved = V.rev, leave(how);
    }
    if (filepick(u, &pick)) {
        if (asking == VS_ADD) vs_file(pick.path);
        else if (asking == VS_OPEN) take(pick.path);
        else if (asking == VS_SAVE)
            snprintf(V.path, sizeof(V.path), "%s%s", pick.path, ext_in(pick.path, "vvs") ? "" : ".vvs"), save();
        else snprintf(X.dir, sizeof(X.dir), "%s", pick.path);
    }
    say_frame(u);
}

int app_vidstudio(int argc, char **argv) {
    prefs_load();
    int r = vid_words(argc, argv);
    if (r >= 0) return r;
    setenv("FILM_THREADS", "2", 0);
    V.p = vid_new();
    ed_init(&V.text), V.text.wrap = true, V.text.nums = V.text.code = V.text.complete = false, V.text.font = F_REG,
                      V.text.size = 14;
    V.win = win_open("Vectra Video Studio", "vidstudio", 1240, 800, 0, frame, NULL);
    if (!V.win) return 1;
    win_least(V.win, 980, 600);
    V.win->may_close = may_close;
    threads();
    for (int i = 1; i < argc; i++) take(argv[i]);
    V.saved = argc > 1 && ext_in(argv[1], "vvs") ? V.saved : V.rev;
    r = app_run();
    if (V.busy) X
    .t.stop = true, task_finish(&X.t);  // the unfinished file goes
    if (vs_voice_on()) sndout_close(R_.o);
    pthread_mutex_lock(&S.mu), S.quit = true, S.gen++, pthread_cond_broadcast(&S.go), pthread_mutex_unlock(&S.mu);
    pthread_mutex_lock(&B.mu), B.quit = B.stop = true, pthread_cond_broadcast(&B.go), pthread_mutex_unlock(&B.mu);
    if (S.sound) aout_flush(&S.out);
    if (S.on) pthread_join(S.seer, NULL), pthread_join(S.singer, NULL);
    if (B.on) pthread_join(B.th, NULL);
    return r;
}
