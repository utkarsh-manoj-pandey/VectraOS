// SPDX-License-Identifier: GPL-3.0-or-later
// Clock and Alarms: the time around the world, alarms, timers and a stopwatch. Alarms and timers are lines in
// ~/.config/aura/alarms (see aura.h); the desktop watches that file and starts "clock --ring TIME" when one is due, so
// they also work while this window is closed. The stopwatch writes down when it was started and needs no program
// either.
#include "apps.h"
#include "nature.h"
#include <pthread.h>

static struct win *win;
static int tab;

// behind the label, after a tab: the sound, minutes for "again later", 1 when it begins quietly, not before this time
static struct alarm {
    char kind;
    int h, m, days, on;
    long at, total;
    char label[80];
    int sound, snooze, gentle;
    long skip;
} A[64];

static int na;
static struct timespec seen;

static const char *conf(const char *n) {
    static char b[PATH_MAX];
    snprintf(b, sizeof(b), "%s/.config/aura/%s", home_dir(), n);
    return b;
}

static void load(void) {
    struct stat s;
    struct timespec m = stat(conf("alarms"), &s) ? (struct timespec){ 1, 0 } : s.st_mtim;
    if (!memcmp(&m, &seen, sizeof(m))) return;
    seen = m;
    na = 0;
    char *b = read_file(conf("alarms"), NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l && na < LEN(A); l = strtok_r(NULL, "\n", &sv)) {
        struct alarm a = { .kind = *l, .snooze = 5 };
        int k = 0;
        char *o = strchr(l, '\t');
        if (o) *o++ = 0, sscanf(o, "%d %d %d %ld", &a.sound, &a.snooze, &a.gentle, &a.skip);
        if (*l == 'a' && sscanf(l + 1, "%d %d %d %d%n", &a.h, &a.m, &a.days, &a.on, &k) == 4 && k) {
        } else if ((*l == 't' || *l == 'p') && sscanf(l + 1, "%ld %ld%n", &a.at, &a.total, &k) == 2 && k) {
        } else if (*l == 's' && sscanf(l + 1, "%ld%n", &a.at, &k) == 1 && k) {
        } else continue;
        const char *t = l + 1 + k;
        while (*t == ' ') t++;
        snprintf(a.label, sizeof(a.label), "%s", t);
        A[na++] = a;
    }
    free(b);
}

static const char *line_of(const struct alarm *a) {  // as it stands in the file
    static char l[256];
    int n = a->kind == 'a' ? snprintf(l, sizeof(l), "a %02d %02d %d %d %s", a->h, a->m, a->days, a->on, a->label)
        : a->kind == 's'   ? snprintf(l, sizeof(l), "s %ld %s", a->at, a->label)
                           : snprintf(l, sizeof(l), "%c %ld %ld %s", a->kind, a->at, a->total, a->label);
    if (a->sound || a->snooze != 5 || a->gentle || a->skip)
        snprintf(l + n, sizeof(l) - n, "\t%d %d %d %ld", a->sound, a->snooze, a->gentle, a->skip);
    return l;
}

static void save(void) {
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.new", conf("alarms"));
    FILE *f = fopen(tmp, "we");
    if (!f) return;
    for (int i = 0; i < na; i++) fprintf(f, "%s\n", line_of(&A[i]));
    if (!fclose(f)) rename(tmp, conf("alarms"));
    struct stat s;
    if (!stat(conf("alarms"), &s)) seen = s.st_mtim;
}

static void drop(int i) {
    memmove(A + i, A + i + 1, (na - i - 1) * sizeof(*A));
    na--;
}

static void plain(char *s) {  // a label is one line without tabs
    for (; *s; s++)
        if ((u8)*s < 32) *s = ' ';
}

static bool add(struct alarm a) {
    load();
    if (na == LEN(A)) return false;
    plain(a.label);
    A[na++] = a;
    save();
    return true;
}

// ---- what is heard --------------------------------------------------------------------------------------------------
struct tone {
    float at, hz, len, vol;
};

static const struct tune {
    const char *name;
    int voice;  // 0 soft, 1 bell, 2 beep, 3 string, 4 wood; -1 a sound of nature; -2 the desktop plays it
    float round;
    struct tone t[16];
    const char *nature;
    float a, b;
} TUNES[] = {
    { "Like the desktop", -2 },
    { "Morning light", 0, 6.4f,
        { { 0, 261.6f, 2.6f, .5f }, { .4f, 329.6f, 2.4f, .45f }, { .8f, 392, 2.4f, .45f }, { 1.2f, 493.9f, 2.6f, .4f },
            { 1.6f, 659.3f, 3, .45f }, { 3.2f, 220, 2.6f, .5f }, { 3.6f, 261.6f, 2.4f, .45f },
            { 4, 329.6f, 2.4f, .45f }, { 4.4f, 440, 2.6f, .4f }, { 4.8f, 587.3f, 3, .45f } } },
    { "Bells", 1, 4,
        { { 0, 659.3f, 3, .5f }, { .5f, 523.3f, 3, .5f }, { 1, 587.3f, 3, .5f }, { 1.5f, 392, 3.4f, .55f },
            { 2.4f, 392, 3, .4f } } },
    { "Harp", 3, 4.8f,
        { { 0, 196, 2, .6f }, { .15f, 246.9f, 2, .55f }, { .3f, 293.7f, 2, .55f }, { .45f, 392, 2, .55f },
            { .6f, 493.9f, 2, .5f }, { .75f, 587.3f, 2, .5f }, { .9f, 784, 2.4f, .55f }, { 2.4f, 174.6f, 2, .6f },
            { 2.55f, 220, 2, .55f }, { 2.7f, 261.6f, 2, .55f }, { 2.85f, 349.2f, 2, .55f }, { 3, 440, 2, .5f },
            { 3.15f, 523.3f, 2, .5f }, { 3.3f, 698.5f, 2.4f, .55f } } },
    { "Marimba", 4, 3.2f,
        { { 0, 523.3f, .6f, .7f }, { .2f, 659.3f, .6f, .6f }, { .4f, 784, .6f, .6f }, { .8f, 659.3f, .6f, .6f },
            { 1, 784, .6f, .6f }, { 1.2f, 1046.5f, .8f, .7f }, { 1.6f, 784, .6f, .6f }, { 1.8f, 659.3f, .6f, .6f },
            { 2, 587.3f, .9f, .6f } } },
    { "Digital", 2, 1.2f,
        { { 0, 2048, .07f, .5f }, { .13f, 2048, .07f, .5f }, { .26f, 2048, .07f, .5f }, { .39f, 2048, .07f, .5f } } },
    { "Birds", -1, .nature = "birds", .a = .7f, .b = .3f },
    { "Farmyard", -1, .nature = "farm", .a = .9f, .b = .4f },
    { "Waves", -1, .nature = "waves", .a = .6f, .b = .3f },
    { "Rain", -1, .nature = "rain", .a = .55f, .b = .3f },
    { "Slow piano", -1, .nature = "piano", .a = .7f, .b = .2f },
    { "Singing bowls", -1, .nature = "bowls", .a = .8f, .b = .4f },
};

static struct {
    pthread_t th;
    bool on;
    volatile bool stop;
    int tune;
    float rise;    // seconds until it is as loud as it gets
    double until;  // for trying it out
} S;

static float tone_(int voice, float f, float t, float len) {
    float k = t / len, p = 2 * (float)M_PI * f * t, in = clampf(t / .005f, 0, 1), end = clampf((1 - k) * 6, 0, 1);
    if (voice == 1)
        return in * end *
            (.6f * sinf(p) * expf(-2.2f * k) + .3f * sinf(2.76f * p) * expf(-4 * k) +
                .2f * sinf(5.4f * p) * expf(-8 * k) + .12f * sinf(8.93f * p) * expf(-14 * k));
    if (voice == 2) return in * end * .5f * (sinf(p) + .3f * sinf(3 * p));
    if (voice == 3)
        return in * end * expf(-3.4f * k) *
            (.6f * sinf(p) + .3f * sinf(2.003f * p) * expf(-3 * k) + .2f * sinf(3.007f * p) * expf(-6 * k) +
                .1f * sinf(4.01f * p) * expf(-9 * k));
    if (voice == 4)
        return in * end *
            (sinf(p) * expf(-5.5f * k) + .35f * sinf(3.93f * p) * expf(-16 * k) + .1f * sinf(9.2f * p) * expf(-30 * k));
    return clampf(t / .06f, 0, 1) * end * expf(-2.4f * k) *
        (.7f * sinf(p) + .16f * sinf(2 * p) + .08f * sinf(3 * p) + .1f * sinf(1.004f * p));
}

static void *sound_run(void *x) {
    (void)x;
    const struct tune *t = &TUNES[S.tune];
    struct aout o;
    if (!aout_open(&o)) return NULL;
    struct voice *v = NULL;
    struct room *room = NULL;
    if (t->voice == -1) {
        int k = 0;
        while (k < nnature - 1 && strcmp(nature[k].id, t->nature)) k++;
        if ((v = voice_new(k))) v->on = true, v->vol = .9f, v->a = t->a, v->b = t->b;
        room = room_new();
    }
    float b[NBLOCK * 2];
    i16 pcm[NBLOCK * 2];
    long at = 0, round = t->round * RATE;
    for (long n = 0; !S.stop; n++) {
        float level = S.rise > 0 ? clampf((float)n * NBLOCK / RATE / S.rise, .04f, 1) : 1;
        level *= level;
        memset(b, 0, sizeof(b));
        if (v) nature_mix(&v, 1, room, 1.5f, b);
        else
            for (int i = 0; i < NBLOCK; i++, at = (at + 1) % round) {
                float s = 0;
                for (const struct tone *q = t->t; q < t->t + LEN(t->t) && q->len > 0; q++) {
                    float w = (float)at / RATE - q->at;
                    if (w < 0 && n * NBLOCK >= round) w += t->round;  // it still sounds from the round before
                    if (w >= 0 && w < q->len) s += tone_(t->voice, q->hz, w, q->len) * q->vol;
                }
                b[i * 2] = b[i * 2 + 1] = tanhf(s * .9f);
            }
        for (int i = 0; i < NBLOCK * 2; i++) pcm[i] = (i16)lrintf(clampf(b[i] * level, -1, 1) * 30000);
        while (aout_delay(&o) > .08 && !S.stop) usleep(4000);
        aout_write(&o, pcm, NBLOCK);
    }
    for (int k = NBLOCK - 1, i = 0; i < NBLOCK; i++, k--)
        pcm[i * 2] = pcm[i * 2] * k / NBLOCK, pcm[i * 2 + 1] = pcm[i * 2 + 1] * k / NBLOCK;
    aout_write(&o, pcm, NBLOCK);
    aout_close(&o);
    if (v) voice_free(v), room_free(room);
    return NULL;
}

static void sound_stop(void) {
    if (S.on) S.stop = true, pthread_join(S.th, NULL);
    S.on = false;
}

static void sound_start(int tune, float rise) {
    sound_stop();
    S.tune = CLAMP(tune, 0, (int)LEN(TUNES) - 1), S.rise = rise, S.stop = false;
    if (TUNES[S.tune].voice == -2) return play_sound("alarm");
    S.on = !headless && !pthread_create(&S.th, NULL, sound_run, NULL);
}

static const char *tune_names(void) {
    static char b[300];
    if (!*b)
        for (int i = 0; i < LEN(TUNES); i++)
            snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s%s", i ? "|" : "", TUNES[i].name);
    return b;
}

// a field to choose a sound, with a button to hear it
static bool tune_field(struct ui *u, struct rect r, int *tune) {
    struct rect b = cut_right(&r, 34);
    cut_right(&r, 6);
    bool new_ = dropdown(u, r, tune_names(), tune), playing = S.until > u->t;
    if (icon_button(u, b, playing ? "stop" : "play", playing ? "Stop" : "Listen", 0) || (new_ && playing)) {
        if (playing && !new_) sound_stop(), S.until = 0;
        else sound_start(*tune, 0), S.until = u->t + (*tune ? 9 : 2.5);
    }
    return new_;
}

static void tune_tick(struct ui *u) {  // trying a sound out ends by itself
    if (!S.until) return;
    if (u->t >= S.until) sound_stop(), S.until = 0;
    else ui_wake(u, S.until - u->t + .01);
}

static const char *hm(int h, int m) {
    return P.clock24 ? sfmt("%02d:%02d", h, m) : sfmt("%d:%02d %s", (h + 11) % 12 + 1, m, h < 12 ? "AM" : "PM");
}

static const char *hms(double t, bool frac) {
    int s = (int)t;
    return frac     ? s >= 3600 ? sfmt("%d:%02d:%02d.%02d", s / 3600, s / 60 % 60, s % 60, (int)(fmod(t, 1) * 100))
                                : sfmt("%02d:%02d.%02d", s / 60, s % 60, (int)(fmod(t, 1) * 100))
        : s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60)
                    : sfmt("%d:%02d", s / 60, s % 60);
}

// ---- around the world ---------------------------------------------------------------------------
static int city[32], nc = -1;
static bool adding;
static char zq[100];
static struct scroll zs, sc[4];

static void cities_save(void) {
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    FILE *f = fopen(conf("clocks"), "we");
    if (!f) return;
    for (int i = 0; i < nc; i++) fprintf(f, "%s\n", zones[city[i]].city);
    fclose(f);
}

static void cities_load(void) {
    nc = 0;
    char *b = read_file(conf("clocks"), NULL), *sv;
    if (!b) b = strdup("London\nNew York\nTokyo\n");
    for (char *l = strtok_r(b, "\n", &sv); l && nc < LEN(city); l = strtok_r(NULL, "\n", &sv))
        for (int i = 0; i < nzones; i++)
            if (!strcmp(zones[i].city, l)) {
                city[nc++] = i;
                break;
            }
    free(b);
}

static float shift;  // minutes from now, to compare times
static bool night;   // the clock beside the bed
static bool night_full;

static void day_bar(
    struct ui *u, struct rect r, const struct tm *t) {  // the day of a place: dark, light, working hours, now
    round_fill(u->c, r, r.h / 2, alpha(0xFF4B5B9A, T.dark ? .5f : .35f));
    fill(u->c, R(r.x + r.w * 7 / 24, r.y, r.w * 14 / 24, r.h), alpha(0xFFF7C65B, .45f));
    fill(u->c, R(r.x + r.w * 9 / 24, r.y, r.w * 8 / 24, r.h), alpha(0xFFF7C65B, .95f));
    float x = r.x + r.w * (t->tm_hour * 60 + t->tm_min) / 1440;
    round_fill(u->c, R(x - 1.5f, r.y - 3, 3, r.h + 6), 1.5f, T.text);
}

static void face(struct ui *u, struct rect r, const struct tm *t, bool sec) {
    float x = r.x + r.w / 2, y = r.y + r.h / 2, k = r.w / 2;
    bool day = t->tm_hour >= 6 && t->tm_hour < 18;
    color bg = day ? 0xFFF6F7FB : 0xFF1C2136, fg = day ? 0xFF20242E : 0xFFE9ECF5;
    disc(u->c, x, y, k, bg);
    arc(u->c, x, y, k - 0.5f, 0, 6.2832f, 1, alpha(fg, 0.25f));
    for (int i = 0; i < 12; i++) {
        float a = i * 0.5236f, c = cosf(a), s = sinf(a), l = i % 3 ? 0.88f : 0.8f;
        line(u->c, x + c * k * l, y + s * k * l, x + c * k * 0.93f, y + s * k * 0.93f,
            i % 3 ? k * 0.02f + 0.5f : k * 0.03f + 0.8f, alpha(fg, 0.7f));
    }
    float h = (t->tm_hour % 12 + t->tm_min / 60.f) * 0.5236f - 1.5708f,
          m = (t->tm_min + t->tm_sec / 60.f) * 0.10472f - 1.5708f, s = t->tm_sec * 0.10472f - 1.5708f;
    line(u->c, x, y, x + cosf(h) * k * 0.5f, y + sinf(h) * k * 0.5f, k * 0.055f + 1, fg);
    line(u->c, x, y, x + cosf(m) * k * 0.74f, y + sinf(m) * k * 0.74f, k * 0.035f + 1, fg);
    if (sec)
        line(u->c, x - cosf(s) * k * 0.15f, y - sinf(s) * k * 0.15f, x + cosf(s) * k * 0.82f, y + sinf(s) * k * 0.82f,
            1.4f, T.accent);
    disc(u->c, x, y, k * 0.05f + 1.2f, sec ? T.accent : fg);
}

static void world(struct ui *u, struct rect r) {
    if (nc < 0) cities_load();
    time_t now = time(NULL) + (long)shift * 60;
    struct tm l = *localtime(&now);
    struct rect top = cut_top(&r, 178), f = center(cut_left(&top, 200), 150, 150);
    face(u, f, &l, !shift);
    if (icon_button(u, R(r.x + r.w - 48, top.y + 14, 30, 30), "moon", "Night clock: large and dim, for the bedside", 0))
        night = true;
    char d[64];
    strftime(d, sizeof(d), "%A, %d %B %Y", &l);
    text_in(u->c, R(top.x, top.y + 40, top.w, 62), A_LEFT, F_BOLD, 52, hm(l.tm_hour, l.tm_min), T.text);
    text_in(u->c, R(top.x + 2, top.y + 104, top.w, 20), A_LEFT, F_REG, T.fs + 1, d, T.dim);
    text_in(u->c, R(top.x + 2, top.y + 124, top.w, 18), A_LEFT, F_REG, T.fs - 1, zone_offset(&l), T.faint);
    struct rect b = cut_top(&r, 40);
    if (button(u, R(b.x + b.w - 132, b.y + 2, 112, 30), "plus|Add a city", B_SMALL)) {
        adding = true;
        *zq = 0;
        zs = (struct scroll){ 0 };
    }
    float at = shift;
    int m = abs((int)shift);
    text_in(u->c, R(b.x + 22, b.y + 2, 150, 30), 0, F_REG, T.fs - 1,
        !m ? "Compare: what time is it…"
           : sfmt("%s %s", shift > 0 ? "in" : "before",
                 m % 60 ? m < 60 ? sfmt("%d min", m) : sfmt("%d h %02d min", m / 60, m % 60) : sfmt("%d h", m / 60)),
        m ? T.accent : T.dim);
    if (slider(u, R(b.x + 176, b.y + 2, b.w - 176 - 216, 30), &at, -1440, 1440)) shift = lrintf(at / 15) * 15;
    if (fabsf(at) < 20) shift = 0;
    if (button(u, R(b.x + b.w - 200, b.y + 2, 60, 30), "Now", B_SMALL | (shift ? 0 : B_OFF))) shift = 0;
    struct rect c = scroll_begin(u, r, &sc[0]);
    int cols = MAX(1, (int)((r.w - 20) / 250));
    float w = (r.w - 32) / cols;
    int gone = -1;
    for (int i = 0; i < nc; i++) {
        const struct zone *z = &zones[city[i]];
        struct tm t = zone_time(z->tz, now);
        struct rect k = inset(R(c.x + 16 + i % cols * w, c.y + i / cols * 104, w, 104), 5);
        card(u, k);
        bool hov = ui_hit(u, ptr_id(u, z), k) & H_HOVER;
        face(u, R(k.x + 12, k.y + 11, 54, 54), &t, false);
        struct rect x = R(k.x + 78, k.y + 8, k.w - 88, 18);
        text_in(u->c, x, A_LEFT, F_MED, T.fs, z->city, T.text);
        x.y += 17;
        x.h = 26;
        text_in(u->c, x, A_LEFT, F_BOLD, 20, hm(t.tm_hour, t.tm_min), T.text);
        x.y += 25;
        x.h = 16;
        long diff = (t.tm_gmtoff - l.tm_gmtoff) / 60;
        int dd = t.tm_yday - l.tm_yday;
        if (t.tm_year != l.tm_year) dd = t.tm_year > l.tm_year ? 1 : -1;
        text_in(u->c, x, A_LEFT, F_REG, T.fs - 1.5f,
            sfmt("%s%s",
                !diff ? "The same time"
                      : sfmt(labs(diff) % 60 ? "%ld:%02ld h %s" : "%ld h%.0ld %s", labs(diff) / 60, labs(diff) % 60,
                            diff > 0 ? "ahead" : "behind"),
                dd > 0       ? shift ? ", the day after" : ", tomorrow"
                    : dd < 0 ? shift ? ", the day before" : ", yesterday"
                             : ""),
            T.dim);
        day_bar(u, R(k.x + 14, k.y + k.h - 17, k.w - 28, 6), &t);
        if (hov)
            if (icon_button(u, R(k.x + k.w - 30, k.y + 4, 26, 26), "close", "Remove", 0)) gone = i;
    }
    scroll_end(u, r, &sc[0], (nc + cols - 1) / cols * 104 + 10);
    if (gone >= 0) {
        memmove(city + gone, city + gone + 1, (nc - gone - 1) * sizeof(*city));
        nc--;
        cities_save();
        u->again = true;
    }
    if (adding) {
        struct rect m = modal(u, 420, 440, "Add a city"), g = cut_bottom(&m, 34);
        cut_bottom(&m, 8);
        int k = zone_list(u, m, &zs, zq, sizeof(zq), NULL);
        if (k >= 0 && nc < LEN(city)) {
            bool have = false;
            for (int i = 0; i < nc; i++) have |= city[i] == k;
            if (!have) {
                city[nc++] = k;
                cities_save();
            }
            adding = false;
        }
        if (button(u, cut_right(&g, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) adding = false;
        modal_end(u);
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ui_wake(u, 1.001 - ts.tv_nsec / 1e9);
}

// ---- beside the bed: large, dim, and never at the same place for long
// ----------------------------------------------------
static long next_alarm(long now) {
    long next = 0;
    for (int i = 0; i < na; i++) {
        if (A[i].kind != 'a' && A[i].kind != 's') continue;
        long t = alarm_time(line_of(&A[i]), now);
        if (t && (!next || t < next)) next = t;
    }
    return next;
}

static void night_view(struct ui *u) {
    static float dim = .55f;
    if (!night_full) night_full = true, win_state(win, 3);
    time_t now = time(NULL);
    struct tm t = *localtime(&now);
    struct rect r = R(0, 0, u->w, u->h);
    fill(u->c, r, 0xFF000000);
    if (u->wheel) dim = clampf(dim - u->wheel * .04f, .15f, 1);
    color col = alpha(0xFFFF8A5C, dim);  // red light keeps nobody awake
    float s = MIN(u->w / 3.4f, u->h * .5f), dx = sinf(now / 60 * .7f) * u->w * .05f,
          dy = cosf(now / 60 * .9f) * u->h * .08f;
    text_in(u->c, R(dx, u->h / 2 - s * .62f + dy, u->w, s), A_CENTER, F_BOLD, s, hm(t.tm_hour, t.tm_min), col);
    char d[80];
    strftime(d, sizeof(d), "%A, %d %B", &t);
    long a = next_alarm(now);
    struct tm k = a ? *localtime(&(time_t){ a }) : t;
    text_in(u->c, R(dx, u->h / 2 + s * .42f + dy, u->w, 40), A_CENTER, F_REG, MAX(14, s * .1f),
        a && a - now < 86400 ? sfmt("%s   ·   alarm at %s", d, hm(k.tm_hour, k.tm_min)) : d, alpha(col, dim * .7f));
    if (u->state & 4 || headless)
        text_in(u->c, R(0, u->h - 40, u->w, 20), A_CENTER, F_REG, 12,
            "The mouse wheel changes the brightness. A click or Escape goes back.",
            alpha(0xFFFFFFFF, u->mx > 0 && u->my > u->h - 120 ? .4f : .12f));
    if (ui_hit(u, ptr_id(u, &night), r) & H_CLICK || ui_key(u, 0, KEY_ESC) || ui_key(u, 0, KEY_F11) ||
        ui_key(u, 0, ' ')) {
        night = night_full = false, win_state(win, 3);
        u->again = true;
    }
    ui_wake(u, 60.02 - t.tm_sec);
}

// ---- alarms -------------------------------------------------------------------------------------
static int edit = -1;
static struct alarm E;

// a number with arrows above and below; the wheel works too
static int spin(struct ui *u, struct rect r, int v, int lo, int hi, const char *id, const char *shown) {
    int h = ui_hit(u, ui_id(u, id, 9, 9), r);
    int d = 0;
    if (h & H_HOVER && u->wheel) d = -wheel_steps(u, 1);
    struct rect a = cut_top(&r, 26), b = cut_bottom(&r, 26);
    if (button(u, center(a, r.w - 20, 26), "chevron-up|", B_GHOST | B_SMALL)) d = 1;
    round_fill(u->c, r, 10, T.field);
    text_in(u->c, r, A_CENTER, F_BOLD, 30, shown ? shown : sfmt("%02d", v), T.text);
    if (button(u, center(b, r.w - 20, 26), "chevron-down|", B_GHOST | B_SMALL)) d = -1;
    v += d;
    return v > hi ? lo : v < lo ? hi : v;
}

static const char *days_str(int d) {
    static char b[80];
    static const char *const N[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    if (!d) return "Once";
    if (d == 127) return "Every day";
    if (d == 62) return "Monday to Friday";
    if (d == 65) return "At the weekend";
    *b = 0;
    for (int i = 1; i < 8; i++)
        if (d >> i % 7 & 1) {
            if (*b) strcat(b, ", ");
            strcat(b, N[i % 7]);
        }
    return b;
}

static const char *in_str(long s) {
    s = (s + 59) / 60;
    return s < 60  ? sfmt("in %ld min", s)
        : s < 1440 ? sfmt("in %ld h %ld min", s / 60, s % 60)
                   : sfmt("in %ld day%s", s / 1440, s / 1440 == 1 ? "" : "s");
}

static const char *next_str(long at, long now) {  // "tomorrow at 07:30, in 9 h 12 min"
    struct tm a = *localtime(&(time_t){ at }), n = *localtime(&(time_t){ now });
    int d =
        (int)((mktime(&(struct tm){
                   .tm_year = a.tm_year, .tm_mon = a.tm_mon, .tm_mday = a.tm_mday, .tm_hour = 12, .tm_isdst = -1 }) -
                  mktime(&(struct tm){ .tm_year = n.tm_year,
                      .tm_mon = n.tm_mon,
                      .tm_mday = n.tm_mday,
                      .tm_hour = 12,
                      .tm_isdst = -1 })) /
                86400.0 +
            .5);
    static const char *const W[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    return sfmt("%s at %s, %s",
        !d ? "today"
            : d == 1 ? "tomorrow"
                     : W[a.tm_wday],
        hm(a.tm_hour, a.tm_min), in_str(at - now));
}

static int day_order(const struct alarm *a) { return a->kind == 's' ? -1 : a->h * 60 + a->m; }

static void alarms(struct ui *u, struct rect r) {
    struct rect b = cut_top(&r, 52);
    int n = 0;
    for (int i = 0; i < na; i++) n += A[i].kind == 'a';
    long now = time(NULL), next = next_alarm(now);
    text_in(u->c, R(b.x + 22, b.y + 10, b.w - 180, 32), A_LEFT, F_REG, T.fs,
        next    ? sfmt("The next one rings %s", next_str(next, now))
            : n ? "All alarms are off"
                : "",
        T.dim);
    if (button(u, R(b.x + b.w - 142, b.y + 10, 122, 32), "plus|New alarm", B_PRIMARY) || ui_key(u, M_CTRL, 'N')) {
        struct tm t = *localtime(&(time_t){ now });
        int sound = 0, snooze = 5, gentle = 0;  // like the one that was made last
        for (int i = 0; i < na; i++)
            if (A[i].kind == 'a') sound = A[i].sound, snooze = A[i].snooze, gentle = A[i].gentle;
        E = (struct alarm){
            .kind = 'a', .h = (t.tm_hour + 1) % 24, .on = 1, .sound = sound, .snooze = snooze, .gentle = gentle
        };
        edit = na;
    }
    if (!n)
        empty_state(u, r, "bell", "No alarms",
            "An alarm rings even when this window is closed, as long as the computer is on.");
    struct rect c = scroll_begin(u, r, &sc[1]);
    int k = 0, o[LEN(A)], no = 0;  // those that ring once more first, then by the time of day
    static int menu_of = -1;
    static const char mid[] = "alarm";
    for (int i = 0; i < na; i++) {
        if (A[i].kind != 'a' && A[i].kind != 's') continue;
        int j = no++;
        for (; j && day_order(&A[i]) < day_order(&A[o[j - 1]]); j--) o[j] = o[j - 1];
        o[j] = i;
    }
    for (int n_ = 0; n_ < no; n_++) {
        int i = o[n_];
        struct alarm *a = &A[i];
        struct rect q = R(c.x + 20, c.y + k++ * 76, c.w - 40, 68);
        card(u, q);
        bool later = a->kind == 's';
        long at = later ? a->at : alarm_time(line_of(a), now);
        struct rect t = center(R(q.x + q.w - 70, q.y, 60, q.h), 44, 24);
        if (later) {
            if (icon_button(u, R(q.x + q.w - 48, q.y + 19, 30, 30), "close", "Do not ring again", B_GHOST)) {
                drop(i), save();
                break;
            }
        } else {
            int was = a->on;
            toggle(u, t, &a->on);
            if (a->on != was) a->skip = 0, save();
        }
        int h = ui_hit(u, ui_id(u, "alarm", i, 1), R(q.x, q.y, q.w - 76, q.h));
        if (h & H_HOVER) round_line(u->c, q, T.rad_s, 1, T.accent);
        if (h & H_CLICK && !later) E = *a, edit = i;
        if (h & H_RCLICK && !later) menu_of = i, menu_open(u, mid);
        color col = a->on || later ? T.text : T.faint;
        struct tm lt = *localtime(&(time_t){ a->at });
        text_in(u->c, R(q.x + 18, q.y + 8, 170, 34), A_LEFT, F_BOLD, 27,
            later ? hm(lt.tm_hour, lt.tm_min) : hm(a->h, a->m), col);
        text_in(u->c, R(q.x + 18, q.y + 42, 210, 16), A_LEFT, F_REG, T.fs - 1, later ? "Once more" : days_str(a->days),
            a->on || later ? T.dim : T.faint);
        float x = q.x + 200, w = q.w - 290;
        text_in(u->c, R(x, q.y + (at ? 12 : 0), w, at ? 24 : q.h), A_LEFT, F_MED, T.fs,
            *a->label      ? a->label
                : a->sound ? TUNES[CLAMP(a->sound, 0, (int)LEN(TUNES) - 1)].name
                           : "Alarm",
            col);
        if (at)
            text_in(u->c, R(x, q.y + 34, w, 18), A_LEFT, F_REG, T.fs - 1.5f,
                sfmt("%s%s", a->skip > now ? "skips one, " : "", next_str(at, now)), a->skip > now ? T.warn : T.faint);
    }
    scroll_end(u, r, &sc[1], k * 76 + 8);
    if (menu_of >= 0 && menu_of < na) {
        struct alarm *a = &A[menu_of];
        int m = menu(u, mid,
            sfmt("edit:Change…|%sforward:Skip the next one|copy:Duplicate|-|trash:Delete",
                a->days && a->on && a->skip <= now ? ""
                    : a->skip > now                ? "*"
                                                   : "!"));
        if (m == 0) E = *a, edit = menu_of;
        if (m == 1) {
            if (a->skip > now) a->skip = 0;
            else {
                a->skip = alarm_time(line_of(a), now);
                say(sfmt("It rings again %s", next_str(alarm_time(line_of(a), now), now)), false);
            }
            save();
        }
        if (m == 2) add(*a);
        if (m == 4) drop(menu_of), save();
        if (m >= 0) menu_of = -1, u->again = true;
    }
    if (edit >= 0) {
        struct rect m = modal(u, 420, 472, edit < na ? "Change the alarm" : "New alarm"), f = cut_bottom(&m, 34),
                    t = center(cut_top(&m, 104), P.clock24 ? 190 : 270, 104);
        E.h = spin(u, cut_left(&t, 80), E.h, 0, 23, "h", P.clock24 ? NULL : sfmt("%d", (E.h + 11) % 12 + 1));
        text_in(u->c, cut_left(&t, 30), A_CENTER, F_BOLD, 28, ":", T.dim);
        E.m = spin(u, cut_left(&t, 80), E.m, 0, 59, "m", NULL);
        if (!P.clock24) {
            cut_left(&t, 10);
            if (button(u, center(t, 60, 40), E.h < 12 ? "AM" : "PM", 0)) E.h = (E.h + 12) % 24;
        }
        cut_top(&m, 14);
        struct rect d = center(cut_top(&m, 36), 7 * 46, 36);
        static const char *const N[] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };
        for (int i = 0; i < 7; i++) {
            int bit = 1 << (i + 1) % 7;
            if (button(u, inset(cut_left(&d, 46), 2), N[i], E.days & bit ? B_ON : 0)) E.days ^= bit;
        }
        cut_top(&m, 4);
        struct alarm probe = E;
        probe.on = 1, probe.skip = 0;
        text_in(u->c, cut_top(&m, 20), A_CENTER, F_REG, T.fs - 1,
            sfmt("%s, %s", days_str(E.days), in_str(alarm_time(line_of(&probe), now) - now)), T.dim);
        cut_top(&m, 10);
        textbox(u, cut_top(&m, 34), E.label, sizeof(E.label), "Label", E_FOCUS);
        cut_top(&m, 10);
        struct rect w = cut_top(&m, 32);
        label(u, cut_left(&w, 110), "Sound", 0);
        tune_field(u, w, &E.sound);
        cut_top(&m, 8), w = cut_top(&m, 32);
        label(u, cut_left(&w, 110), "Once more", 0);
        static const int MIN_[] = { 0, 5, 10, 15, 20, 30 };
        int s = 0;
        for (int i = 0; i < LEN(MIN_); i++)
            if (E.snooze >= MIN_[i]) s = i;
        if (dropdown(u, w,
                "Not offered|after 5 minutes|after 10 minutes|after 15 minutes|after 20 minutes|after 30 minutes", &s))
            E.snooze = MIN_[s];
        cut_top(&m, 8), w = cut_top(&m, 28);
        if (E.sound) checkbox(u, w, "Begins quietly and grows louder", &E.gentle);
        else text_in(u->c, w, 0, F_REG, T.fs - 1, "The other sounds can begin quietly.", T.faint);
        if (button(u, cut_right(&f, 90), "Save", B_PRIMARY) || ui_accept(u)) {
            E.on = 1, E.skip = 0;
            plain(E.label);
            load();
            if (edit < na) A[edit] = E;
            else if (na < LEN(A)) A[na++] = E;
            save();
            say(sfmt("It rings %s", next_str(alarm_time(line_of(&E), now), now)), false);
            edit = -1;
        }
        cut_right(&f, 8);
        if (button(u, cut_right(&f, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) edit = -1;
        if (edit >= 0 && edit < na && button(u, cut_left(&f, 90), "trash|Delete", 0)) {
            drop(edit);
            save();
            edit = -1;
        }
        modal_end(u);
        if (edit < 0) sound_stop(), S.until = 0, u->again = true;
    }
    ui_wake(u, 60.02 - now % 60);
}

// ---- timers
// ---------------------------------------------------------------------------------------------------------------
static int tH, tM = 5, tS, tsound;
static char tlabel[60];

static bool timer_form(struct ui *u, struct rect r, bool first) {  // true: it was started
    struct rect t = center(cut_top(&r, 112), 330, 112);
    tH = spin(u, cut_left(&t, 90), tH, 0, 23, "th", NULL);
    text_in(u->c, cut_left(&t, 30), A_CENTER, F_BOLD, 28, ":", T.dim);
    tM = spin(u, cut_left(&t, 90), tM, 0, 59, "tm", NULL);
    text_in(u->c, cut_left(&t, 30), A_CENTER, F_BOLD, 28, ":", T.dim);
    tS = spin(u, cut_left(&t, 90), tS, 0, 59, "ts", NULL);
    struct rect n = center(cut_top(&r, 22), 330, 22);
    caption(u, R(n.x, n.y, 90, 22), "hours", A_CENTER);
    caption(u, R(n.x + 120, n.y, 90, 22), "minutes", A_CENTER);
    caption(u, R(n.x + 240, n.y, 90, 22), "seconds", A_CENTER);
    cut_top(&r, 14);
    static const int Q[] = { 1, 3, 5, 10, 15, 30, 60 };
    struct rect q = center(cut_top(&r, 32), MIN(r.w, 7 * 66), 32);
    float w = q.w / 7;
    for (int i = 0; i < 7; i++)
        if (button(u, inset2(cut_left(&q, w), 3, 0), sfmt("%d min", Q[i]), B_SMALL))
            tH = Q[i] / 60, tM = Q[i] % 60, tS = 0;
    cut_top(&r, 6);
    static const struct {
        const char *name;
        int secs;
    } WHAT[] = { { "Tea", 240 }, { "Eggs", 420 }, { "Pasta", 600 }, { "Break", 900 }, { "Nap", 1200 },
        { "Laundry", 2700 } };
    q = center(cut_top(&r, 32), MIN(r.w, 7 * 66), 32), w = q.w / 6;
    for (int i = 0; i < 6; i++)
        if (button(
                u, inset2(cut_left(&q, w), 3, 0), WHAT[i].name, B_SMALL | (!strcmp(tlabel, WHAT[i].name) ? B_ON : 0)))
            tH = WHAT[i].secs / 3600, tM = WHAT[i].secs / 60 % 60, tS = WHAT[i].secs % 60,
            snprintf(tlabel, sizeof(tlabel), "%s", WHAT[i].name);
    cut_top(&r, 14);
    q = center(cut_top(&r, 34), MIN(r.w, 7 * 66 - 6), 34);
    textbox(u, cut_left(&q, q.w * .5f), tlabel, sizeof(tlabel), "What is it for?", first ? 0 : E_FOCUS);
    cut_left(&q, 8);
    tune_field(u, q, &tsound);
    cut_top(&r, 16);
    long k = tH * 3600 + tM * 60 + tS;
    struct rect go = first ? center(cut_top(&r, 40), 130, 40) : R(r.x + r.w - 100, r.y + r.h - 34, 100, 34);
    if (button(u, go, "play|Start", k ? B_PRIMARY : B_OFF) || (k && ui_accept(u))) {
        struct alarm a = { .kind = 't', .at = time(NULL) + k, .total = k, .sound = tsound, .snooze = 5 };
        snprintf(a.label, sizeof(a.label), "%s", tlabel);
        if (!add(a)) return say("There are too many alarms and timers", true), false;
        sound_stop(), S.until = 0, *tlabel = 0;
        return true;
    }
    return false;
}

static bool one_timer(struct ui *u, struct rect r, int i, double now) {  // false: the list has changed
    struct alarm *a = &A[i];
    double left = clampf(a->kind == 't' ? a->at - now : a->at, 0, a->total);
    bool wide = r.h > 300;
    float k = MIN(150, MIN(r.w * .4f, (r.h - (wide ? 90 : 64)) * .47f)), x = r.x + r.w / 2,
          y = r.y + k + (wide ? 24 : 14), thick = MAX(5, k * .07f);
    arc(u->c, x, y, k, 0, 6.2832f, thick, T.field);
    float f = a->total ? left / a->total : 0;
    color col = a->kind == 'p' ? T.dim : left < 10.5 ? T.warn : T.accent;
    if (f > 0) arc(u->c, x, y, k, -1.5708f, -1.5708f + 6.2832f * f, thick, col);
    text_in(u->c, R(x - k, y - k * .24f, 2 * k, k * .36f), A_CENTER, F_BOLD, k * .34f, hms(ceil(left), false), T.text);
    struct tm t = *localtime(&(time_t){ a->at });
    text_in(u->c, R(x - k + 14, y + k * .16f, 2 * k - 28, 20), A_CENTER, F_MED, T.fs,
        *a->label            ? a->label
            : a->kind == 'p' ? "Paused"
                             : "Timer",
        T.text);
    text_in(u->c, R(x - k + 14, y + k * .16f + 18, 2 * k - 28, 18), A_CENTER, F_REG, T.fs - 1.5f,
        a->kind == 'p' ? "waits" : sfmt("until %s", hm(t.tm_hour, t.tm_min)), T.dim);
    float bw = wide ? 400 : MIN(r.w - 20, 210), h = wide ? 40 : 30;
    struct rect b = R(x - bw / 2, y + k + (wide ? 26 : 12), bw, h);
    bool run = a->kind == 't', solo = wide;
    if (solo ? button(u, cut_left(&b, 128), run ? "pause|Pause" : "play|Continue", B_PRIMARY) || ui_key(u, 0, ' ')
             : icon_button(u, cut_left(&b, 48), run ? "pause" : "play", run ? "Pause" : "Continue", B_ON)) {
        if (run) a->kind = 'p', a->at = (long)ceil(left);
        else a->kind = 't', a->at += (long)now;
        return save(), false;
    }
    cut_left(&b, 6);
    if (button(u, cut_left(&b, solo ? 82 : 58), solo ? "+ 1 min" : "+1", 0))
        return a->at += 60, a->total = MAX(a->total, (long)left + 60), save(), false;
    cut_left(&b, 6);
    if (solo ? button(u, cut_left(&b, 92), "restart|Again", 0)
             : icon_button(u, cut_left(&b, 42), "restart", "From the beginning", 0)) {
        a->at = run ? (long)now + a->total : a->total;
        return save(), false;
    }
    cut_left(&b, 6);
    if (solo ? button(u, cut_left(&b, 80), "close|Stop", 0) : icon_button(u, cut_left(&b, 42), "close", "Stop", 0))
        return drop(i), save(), false;
    return true;
}

static void timer_tab(struct ui *u, struct rect r) {
    static bool more;
    int n = 0;
    for (int i = 0; i < na; i++) n += A[i].kind == 't' || A[i].kind == 'p';
    if (!n) {
        cut_top(&r, 20);
        timer_form(u, inset2(r, 15, 0), true);
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    double now = ts.tv_sec + ts.tv_nsec / 1e9;
    struct rect b = cut_top(&r, 52);
    text_in(u->c, R(b.x + 22, b.y + 10, 300, 32), 0, F_REG, T.fs, n > 1 ? sfmt("%d timers", n) : "", T.dim);
    if (button(u, R(b.x + b.w - 142, b.y + 10, 122, 32), "plus|New timer", 0) || ui_key(u, M_CTRL, 'N')) more = true;
    int cols = n == 1 ? 1 : MAX(2, MIN(n, (int)(r.w / 230))), k = 0;
    float w = (r.w - 20) / cols, h = n == 1 ? r.h : 262;
    struct rect c = scroll_begin(u, r, &sc[2]);
    double soon = 1e9;
    for (int i = 0; i < na; i++) {
        if (A[i].kind != 't' && A[i].kind != 'p') continue;
        struct rect q = R(c.x + 10 + k % cols * w, c.y + k / cols * h, w, h);
        k++;
        if (A[i].kind == 't') soon = MIN(soon, A[i].at - now);
        if (n > 1) q = inset(q, 5), card(u, q);
        if (!one_timer(u, q, i, now)) {
            u->again = true;
            break;
        }
    }
    scroll_end(u, r, &sc[2], n == 1 ? 0 : (n + cols - 1) / cols * h + 8);
    if (more) {
        struct rect m = modal(u, 520, 420, "New timer");
        if (timer_form(u, m, false) || ui_key(u, 0, KEY_ESC)) more = false, u->again = true;
        else if (button(u, R(m.x + m.w - 198, m.y + m.h - 34, 90, 34), "Cancel", 0)) more = false;
        modal_end(u);
    }
    if (soon < 1e8 && u->state & 1) ui_wake(u, soon > 0 ? MIN(n == 1 ? .1 : .2, soon + .01) : .5);
}

// ---- the stopwatch: "RUNNING BEGIN BEFORE LAP LAP …" in seconds; it goes on while no window is open
// --------------------------
static struct {
    bool on, read;
    double t0, acc, lap[200];
    int n;
} W;

static double real(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void watch_load(void) {
    W.read = true;
    char *b = read_file(conf("stopwatch"), NULL), *p = b;
    if (!b) return;
    W.on = strtol(p, &p, 10) != 0, W.t0 = strtod(p, &p), W.acc = strtod(p, &p);
    for (char *e; W.n < LEN(W.lap); p = e) {
        double v = strtod(p, &e);
        if (e == p) break;
        W.lap[W.n++] = v;
    }
    if (W.t0 > real() || W.t0 < 0 || W.acc < 0) memset(&W, 0, sizeof(W)), W.read = true;  // the clock was set back
    free(b);
}

static void watch_save(void) {
    if (!W.on && !W.acc) return (void)unlink(conf("stopwatch"));
    char b[8192];
    int n = snprintf(b, sizeof(b), "%d %.3f %.3f", W.on, W.t0, W.acc);
    for (int i = 0; i < W.n && n < (int)sizeof(b) - 24; i++) n += snprintf(b + n, sizeof(b) - n, " %.3f", W.lap[i]);
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    write_file(conf("stopwatch"), b, n);
}

static void watch_tab(struct ui *u, struct rect r) {
    if (!W.read) watch_load();
    double now = real(), v = W.acc + (W.on ? now - W.t0 : 0);
    text_in(u->c, cut_top(&r, 150), A_CENTER, F_BOLD, 60, hms(v, true), T.text);
    struct rect b = center(cut_top(&r, 40), 270, 40);
    if (button(u, cut_left(&b, 131),
            W.on        ? "pause|Stop"
                : v > 0 ? "play|Continue"
                        : "play|Start",
            B_PRIMARY) ||
        ui_key(u, 0, ' ')) {
        if (W.on) W.acc = v;
        else W.t0 = now;
        W.on = !W.on;
        watch_save();
    }
    if (button(u, cut_right(&b, 131), W.on ? "flag|Lap" : "restart|Reset", v > 0 ? 0 : B_OFF) ||
        (v > 0 && ui_key(u, 0, W.on ? 'L' : 'R'))) {
        if (W.on) {
            if (W.n < LEN(W.lap)) W.lap[W.n++] = v;
        } else W.acc = 0, W.n = 0;
        watch_save();
    }
    cut_top(&r, 14);
    int best = -1, worst = -1;
    double lo = 1e18, hi = 0;
    for (int i = 0; i < W.n; i++) {
        double d = W.lap[i] - (i ? W.lap[i - 1] : 0);
        if (d < lo) lo = d, best = i;
        if (d > hi) hi = d, worst = i;
    }
    if (W.n) {
        struct rect h = center(cut_top(&r, 28), MIN(420, r.w - 40), 28);
        text_in(
            u->c, h, 0, F_REG, T.fs - 1, sfmt("%d laps, %s on average", W.n, hms(W.lap[W.n - 1] / W.n, true)), T.dim);
        if (button(u, cut_right(&h, 80), "copy|Copy", B_SMALL)) {
            char *o;
            size_t l;
            FILE *f = open_memstream(&o, &l);
            fputs("Lap\tTime\tTogether\n", f);
            for (int i = 0; i < W.n; i++)
                fprintf(f, "%d\t%s\t", i + 1, hms(W.lap[i] - (i ? W.lap[i - 1] : 0), true)),
                    fprintf(f, "%s\n", hms(W.lap[i], true));
            fclose(f), clipboard_set(o, l), free(o), say("Copied, also for a spreadsheet", false);
        }
    } else if (!v)
        text_in(u->c, center(cut_top(&r, 28), r.w - 40, 28), A_CENTER, F_REG, T.fs - 1,
            "Space starts and stops, L is a lap. It goes on while this window is closed.", T.faint);
    struct rect c = scroll_begin(u, r, &sc[3]);
    for (int i = W.n - 1, k = 0; i >= 0; i--, k++) {
        struct rect q = center(R(c.x, c.y + k * 32, c.w, 32), MIN(420, c.w - 40), 32);
        double d = W.lap[i] - (i ? W.lap[i - 1] : 0);
        color col = W.n > 2 && i == best ? T.good : W.n > 2 && i == worst ? T.bad : T.text;
        text_in(u->c, q, A_LEFT, F_REG, T.fs, sfmt("Lap %d", i + 1), T.dim);
        text_in(u->c, q, A_CENTER, F_MED, T.fs + 1, hms(d, true), col);
        text_in(u->c, q, A_RIGHT, F_REG, T.fs, hms(W.lap[i], true), T.dim);
        fill(u->c, R(q.x, q.y + 31, q.w, 1 / u->c->s), T.line);
    }
    scroll_end(u, r, &sc[3], W.n * 32 + 8);
    if (W.on && u->state & 1) ui_wake(u, 0.03);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    load();
    if (night) return night_view(u);
    struct rect bar, r = header_bar(u, 46, &bar);
    segmented(u, center(bar, MIN(bar.w, 420), 32), "globe:World|bell:Alarms|clock:Timer|flag:Stopwatch", &tab);
    if (tab == 0) world(u, r);
    else if (tab == 1) alarms(u, r);
    else if (tab == 2) timer_tab(u, r);
    else watch_tab(u, r);
    for (int i = 0; i < 4; i++)
        if (ui_key(u, M_CTRL, '1' + i)) {
            tab = i;
            u->again = true;
        }
    if (ui_key(u, 0, KEY_F11)) night = true, u->again = true;
    tune_tick(u);
    say_frame(u);
}

// ---- it rings -----------------------------------------------------------------------------------
static char what[200];
static struct alarm now_;  // what rings
static double since, sound_at;

static void later(struct alarm a) {
    add(a);
    win_close(win);
}

static void ring_frame(struct ui *u, void *d) {
    (void)d;
    bool timer = now_.kind == 't';
    if (!since) {
        since = u->t;
        if (now_.sound) sound_start(now_.sound, now_.gentle ? 45 : 2);
    }
    if (!now_.sound && u->t >= sound_at) {
        play_sound("alarm");
        sound_at = u->t + 2.8;
    }
    if (u->t - since > 180) {
        notify(timer ? "The time was up" : "Missed alarm", what, "bell");
        win_close(win);
        return;
    }
    struct rect r = header(u, timer ? "Timer" : "Alarm", "");
    r = inset2(r, 20, 14);
    time_t n = time(NULL);
    struct tm t = *localtime(&n);
    struct rect i = cut_top(&r, 60);
    float a = sinf((float)(u->t - since) * 18) * 2.5f * (fmod(u->t - since, 2.8) < 1.6);
    disc(u->c, i.x + i.w / 2, i.y + 30, 28, alpha(T.accent, 0.18f));
    icon(u->c, timer ? "clock" : "bell", center(R(i.x + a, i.y, i.w, i.h), 30, 30), T.accent);
    text_in(u->c, cut_top(&r, 42), A_CENTER, F_BOLD, 30, hm(t.tm_hour, t.tm_min), T.text);
    text_in(u->c, cut_top(&r, 24), A_CENTER, F_MED, T.fs + 1, *what ? what : timer ? "The time is up" : "Alarm", T.dim);
    struct rect b = cut_bottom(&r, 40);
    if (timer) {
        b = center(b, 330, 40);
        if (button(u, cut_left(&b, 104), "+ 1 min", 0) || ui_key(u, 0, 'L'))
            later((struct alarm){ .kind = 't', .at = n + 60, .total = 60, .sound = now_.sound, .snooze = 5 }),
                snprintf(A[na - 1].label, 80, "%s", now_.label), save();
        cut_left(&b, 8);
        if (button(u, cut_left(&b, 104), "restart|Again", 0)) now_.at = n + now_.total, later(now_);
    } else {
        b = center(b, 290, 40);
        if (now_.snooze > 0) {
            if (button(u, cut_left(&b, 141), sfmt("restart|In %d minutes", now_.snooze), 0) || ui_key(u, 0, 'L')) {
                struct alarm s = now_;
                s.kind = 's', s.at = n + now_.snooze * 60, s.total = 0, s.skip = 0;
                later(s);
            }
        } else b = center(b, 0, 40), b.x -= 141 / 2.f, b.w = 141;
    }
    if (button(u, cut_right(&b, timer ? 104 : 141), "check|Stop", B_PRIMARY) || ui_accept(u) || ui_key(u, 0, KEY_ESC) ||
        ui_key(u, 0, ' '))
        win_close(win);
    ui_wake(u, 0.03);
}

static bool due(long now) {  // takes what is due out of the file
    bool any = false;
    load();
    for (int i = na - 1; i >= 0; i--) {
        struct alarm *a = &A[i];
        if (a->kind == 'p') continue;
        long t = alarm_time(line_of(a), now - 65);
        if (!t || t > now) continue;
        if (*a->label && !strstr(what, a->label)) {
            size_t n = strlen(what);
            snprintf(what + n, sizeof(what) - n, "%s%s", n ? ", " : "", a->label);
        }
        if (!any || a->kind != 't') now_ = *a;
        any = true;
        if (a->kind == 'a') {
            if (!a->days) a->on = 0;
        } else drop(i);
    }
    if (any) save();
    return any;
}

// ---- in the terminal
// ----------------------------------------------------------------------------------------------------------
static long span_of(const char *s) {  // 90, 90s, 5m, 1h30m, 1:30, 1:00:00
    long all = 0, part = 0;
    int colons = 0;
    bool unit = false;
    if (!isdigit((u8)*s)) return 0;
    for (; *s; s++) {
        if (isdigit((u8)*s)) part = MIN(part * 10 + *s - '0', 10000000);
        else if (*s == ':') all = (all + part) * 60, part = 0, colons++;
        else if (*s == 'h' || *s == 'm' || *s == 's') {
            all += part * (*s == 'h' ? 3600 : *s == 'm' ? 60 : 1), part = 0, unit = true;
            while (isalpha((u8)s[1])) s++;  // min, sec, hours
        } else return 0;
    }
    if (colons > 2 || (colons && unit)) return 0;
    all += part;
    return all > 0 && all < 100 * 3600 ? all : 0;
}

static int days_of(const char *s) {  // mon-fri, sat,sun, daily, weekend; -1: these are no days
    static const char *const N[] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };
    if (!strcasecmp(s, "daily") || !strcasecmp(s, "everyday")) return 127;
    if (!strcasecmp(s, "weekdays") || !strcasecmp(s, "workdays")) return 62;
    if (!strcasecmp(s, "weekend") || !strcasecmp(s, "weekends")) return 65;
    int d = 0, from = -1;
    while (*s) {
        int k = 0;
        while (k < 7 && strncasecmp(s, N[k], 3)) k++;
        if (k == 7) return -1;
        s += 3;
        while (isalpha((u8)*s)) s++;
        if (from >= 0)
            for (int i = from;; i = (i + 1) % 7) {
                d |= 1 << i;
                if (i == k) break;
            }
        d |= 1 << k, from = -1;
        if (*s == '-') from = k;
        else if (*s && *s != ',') return -1;
        if (*s) s++;
    }
    return from >= 0 || !d ? -1 : d;
}

static void words_of_label(struct alarm *a, int c, char **v, int i) {
    for (; i < c; i++)
        snprintf(a->label + strlen(a->label), sizeof(a->label) - strlen(a->label), "%s%s", *a->label ? " " : "", v[i]);
}

static int command(int c, char **v) {
    const char *o = v[1] + 2;
    long now = time(NULL);
    if (!strcmp(o, "timer") && c > 2) {
        long s = span_of(v[2]);
        if (!s) return fprintf(stderr, "clock: \"%s\" is no length of time. Examples: 90, 5m, 1h30m, 1:30\n", v[2]), 1;
        struct alarm a = { .kind = 't', .at = now + s, .total = s, .snooze = 5 };
        words_of_label(&a, c, v, 3);
        if (!add(a)) return fprintf(stderr, "clock: there are too many alarms and timers\n"), 1;
        struct tm t = *localtime(&(time_t){ a.at });
        return printf("The timer rings in %s, at %s\n", hms(s, false), hm(t.tm_hour, t.tm_min)), 0;
    }
    if (!strcmp(o, "alarm") && c > 2) {
        struct alarm a = { .kind = 'a', .on = 1, .snooze = 5 };
        char half[8] = "";
        int k = sscanf(v[2], "%d:%d%7s", &a.h, &a.m, half);
        if (k == 1) k = sscanf(v[2], "%d%7s", &a.h, half) + 1;
        bool pm = !strcasecmp(half, "pm"), am = !strcasecmp(half, "am");
        if ((*half && !am && !pm) || k < 2 || a.h < 0 || a.h > 23 || a.m < 0 || a.m > 59 ||
            ((am || pm) && (a.h < 1 || a.h > 12)) || (!strchr(v[2], ':') && !*half))
            return fprintf(stderr, "clock: \"%s\" is no time. Examples: 7:30, 19:05, 7pm\n", v[2]), 1;
        if (am || pm) a.h = a.h % 12 + (pm ? 12 : 0);
        int i = 3, d = i < c ? days_of(v[i]) : -1;
        if (d >= 0) a.days = d, i++;
        words_of_label(&a, c, v, i);
        if (!add(a)) return fprintf(stderr, "clock: there are too many alarms and timers\n"), 1;
        return printf("The alarm rings %s\n", next_str(alarm_time(line_of(&a), now), now)), 0;
    }
    if (!strcmp(o, "list")) {
        load();
        for (int i = 0; i < na; i++) {
            struct alarm *a = &A[i];
            long at = a->kind == 'p' ? 0 : alarm_time(line_of(a), now);
            printf("%-3d%-7s%-9s%-19s%s\n", i + 1,
                a->kind == 'a'       ? "alarm"
                    : a->kind == 's' ? "again"
                                     : "timer",
                a->kind == 'a' ? hm(a->h, a->m) : hms(a->kind == 'p' ? a->at : MAX(0, a->at - now), false),
                a->kind == 'a'       ? a->on ? days_str(a->days) : "off"
                    : a->kind == 'p' ? "paused"
                                     : in_str(at - now),
                a->label);
        }
        if (!na) puts("There are no alarms and timers");
        return 0;
    }
    if (!strcmp(o, "remove") && c > 2) {
        load();
        if (!strcmp(v[2], "timers"))
            for (int i = na - 1; i >= 0; i--) A[i].kind == 't' || A[i].kind == 'p' ? drop(i) : (void)0;
        else {
            int i = atoi(v[2]) - 1;
            if (i < 0 || i >= na) return fprintf(stderr, "clock: there is no number %s, see clock --list\n", v[2]), 1;
            drop(i);
        }
        return save(), 0;
    }
    fprintf(strcmp(o, "help") ? stderr : stdout,
        "usage: clock [world | alarms | timer | stopwatch | night]\n       clock --timer 5m|90|1:30 [LABEL]\n       clock --alarm 7:30 [mon-fri|daily|weekend|sat,sun] [LABEL]\n       clock --list\n       clock --remove NUMBER|timers\n");
    return strcmp(o, "help") ? 2 : 0;
}

int app_clock(int argc, char **argv) {
    prefs_load();
    if (argc > 2 && !strcmp(argv[1], "--ring")) {
        if (!due(atol(argv[2]))) return 0;
        bool timer = now_.kind == 't';
        win = win_open(*what ? what
                : timer      ? "Timer"
                             : "Alarm",
            "clock", 380, 260, W_FIXED | W_ONTOP | W_RINGS | (timer || now_.snooze ? W_LATER : 0), ring_frame, NULL);
        int r = app_run();
        sound_stop();
        return r;
    }
    if (argc > 1 && !strncmp(argv[1], "--", 2)) return command(argc, argv);
    if (argc > 1) {
        static const char *const N[] = { "world", "alarms", "timer", "stopwatch" };
        for (int i = 0; i < 4; i++)
            if (!strcmp(argv[1], N[i])) tab = i;
        night = !strcmp(argv[1], "night");
    }
    win = win_open("Clock and Alarms", "clock", 720, 580, 0, frame, NULL);
    win_least(win, 560, 540);
    int r = app_run();
    sound_stop();
    return r;
}
