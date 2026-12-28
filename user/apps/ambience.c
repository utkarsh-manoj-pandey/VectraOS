// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Ambience: rain, a fire, the sea and thirty-eight other sounds to work, rest or sleep with. They are computed
// while they play, can stand anywhere around you, and go on when the window is closed.
#include <sys/timerfd.h>
#include "nature.h"
#include "scenery.h"

enum { MAXV = 12 };  // sounds at the same time

struct item {
    int kind;  // of nature[], -1: a file
    float vol, a, b, pan, far;
    char *path;
};

enum { X_ROOM = 1, X_RIDE = 2, X_SNOW = 4, X_TREES = 8, X_CITY = 16, X_SEA = 32, X_FARM = 64, X_TENT = 128 };
static const char *const X_NAME[] = { "room", "ride", "snow", "trees", "city", "sea", "farm", "tent" };
static const char *const SKY_NAME[] = { "day", "dusk", "night", "storm", "grey", "winter", "forest", "space", "deep",
    "cave", "quiet" };

struct mix {
    char name[64], tags[8];
    int sky;  // -1: what fits the sounds
    u32 extra;
    struct item it[MAXV];
    int n;
};

// name|for what: s sleep, f focus, c calm, n nature, t on the way|picture|sound volume a b side distance;…
static const char *const SCENES[] = {
    "Rainy night|sc|night room|rain 60 55 30 0 20;thunder 36 25 20 -50 75;clock 22 60 0 60 40",
    "Cabin by the fire|cs|night room trees|fire 62 45 55 -45 15;wind 34 40 45 50 70;cat 32 50 40 10 10",
    "Morning in the woods|nf|forest trees|birds 60 55 70 -35 35;leaves 46 35 20 45 40;stream 36 30 30 70 55",
    "By the sea|nc|day|waves 60 55 25 0 25;gulls 34 40 30 55 65;wind 25 30 15 -60 50",
    "Summer night|ns|night trees|crickets 70 50 60 -45 35;frogs 46 45 40 60 55;owl 44 40 35 -75 75;leaves 30 25 15 25 55",
    "Corner café|f|day room city|cafe 62 60 50 0 30;piano 26 30 30 65 55",
    "Thunderstorm|s|storm trees|rain 52 85 35 0 10;thunder 56 60 65 -35 35;wind 36 70 55 55 45",
    "Mountain stream|nf|forest trees|stream 68 45 30 10 15;birds 34 30 80 -60 55;leaves 28 35 20 55 50",
    "Night train|st|night room ride trees|train 66 60 25 0 10;rain 32 40 20 45 45",
    "Deep focus|f|quiet|brown 46 35 0 0 5;beats 24 50 35 0 5;pads 28 30 35 0 40",
    "Library|f|dusk room city trees|clock 54 70 0 60 45;typing 50 35 25 -55 55;rain 48 35 15 30 65",
    "Meditation|c|quiet|bowls 54 35 35 0 30;pads 40 25 40 -40 40;stream 18 20 40 70 65",
    "Aeroplane|st|dusk room ride|plane 68 40 60 0 10;pads 22 25 30 0 60",
    "Under the sea|cs|deep|under 62 55 50 0 10;whales 40 45 50 -40 70",
    "Snowed in|sc|winter room snow trees|fire 56 35 40 -55 20;wind 46 60 55 45 60;vinyl 28 40 30 65 35;piano 30 25 45 65 40",
    "City at night|f|night city|city 54 35 75 0 40;rain 36 40 35 0 25",
    "Tropical beach|nc|day sea trees|waves 56 40 10 0 30;cicadas 28 40 60 55 55;birds 28 35 90 -55 60",
    "Zen garden|c|forest trees|chimes 58 40 90 50 30;drips 42 40 50 -45 20;birds 44 30 30 -65 60;stream 50 15 20 20 40",
    "Sleep well|s|night sea|brown 42 50 0 0 5;waves 44 40 15 0 40;pads 24 10 20 0 60",
    "Monsoon|n|grey trees|rain 52 95 40 0 5;thunder 40 45 45 40 60;frogs 38 75 50 -50 45",
    "Working late|f|night room city|typing 56 60 45 10 10;fan 46 30 40 -55 30;city 52 20 80 45 70",
    "Sailing|nt|day|boat 58 50 60 0 10;waves 50 60 20 0 30;wind 36 45 30 55 40;gulls 24 25 30 -60 70",
    "Winter walk|c|winter snow trees|steps 54 35 10 0 10;wind 42 40 35 -40 40",
    "Spaceship|fs|space|space 62 45 35 0 15;fan 22 20 50 55 40",
    "Waterfall|n|forest trees|waterfall 64 60 45 0 25;birds 32 35 60 55 55",
    "Farm morning|n|day farm trees|farm 62 50 50 35 40;birds 52 50 20 -45 40;leaves 34 30 20 -10 55",
    "Old records|c|dusk room trees|vinyl 46 55 40 0 15;piano 46 40 30 0 20;fire 32 30 40 -65 40",
    "Rain on the tent|sn|grey trees tent|rain 54 60 15 0 5;leaves 30 45 20 55 50;fire 38 25 45 -45 40",
    "Dripping cave|cf|cave|drips 60 45 45 10 35;stream 40 20 60 -55 75",
    "Road trip|t|dusk ride trees|ride 60 55 25 0 10;rain 24 30 40 0 30",
    "Summer afternoon|n|day trees|cicadas 62 55 60 -35 40;leaves 50 30 10 30 35;birds 42 30 30 65 55",
    "Small child asleep|s|night room|heart 42 20 60 0 10;pink 30 55 0 0 5;fan 24 25 30 50 40",
    "Laundry day|f|day room trees|washing 52 40 60 -20 20;birds 24 40 20 60 60;clock 20 30 0 55 40",
};

static struct mix now = { .sky = -1 };  // what is on
static struct mix *own;                 // saved by the user
static int nown;
static char **files;  // sounds of the user
static int nfiles;
static bool playing, changed, live = true, still;
static float volume = 0.7f;
static struct win *win;

// ---- mixes as text ------------------------------------------------------------------------------
static int kind_of(const char *id) {
    for (int i = 0; i < nnature; i++)
        if (!strcmp(nature[i].id, id)) return i;
    return -1;
}

static void mix_clear(struct mix *m) {
    for (int i = 0; i < m->n; i++) free(m->it[i].path);
    *m = (struct mix){ .sky = -1 };
}

static struct mix mix_copy(const struct mix *m) {
    struct mix k = *m;
    for (int i = 0; i < k.n; i++)
        if (k.it[i].path) k.it[i].path = strdup(k.it[i].path);
    return k;
}

static bool mix_parse(const char *line, struct mix *m) {
    char *b = strdup(line), *sv, *f[4], *p = b;
    int n = 0;
    while (n < 4 && p) f[n++] = strsep(&p, "|");
    *m = (struct mix){ .sky = -1 };
    if (n < 4) {
        free(b);
        return false;
    }
    snprintf(m->name, sizeof(m->name), "%s", f[0]);
    snprintf(m->tags, sizeof(m->tags), "%s", f[1]);
    for (char *w = strtok_r(f[2], " ", &sv); w; w = strtok_r(NULL, " ", &sv)) {
        for (int i = 0; i < NSKIES; i++)
            if (!strcmp(w, SKY_NAME[i])) m->sky = i;
        for (int i = 0; i < LEN(X_NAME); i++)
            if (!strcmp(w, X_NAME[i])) m->extra |= 1u << i;
    }
    for (char *w = strtok_r(f[3], ";", &sv); w && m->n < MAXV; w = strtok_r(NULL, ";", &sv)) {
        char id[PATH_MAX];
        float v, a, bb, pan, far;
        if (sscanf(w, "%4095s %f %f %f %f %f", id, &v, &a, &bb, &pan, &far) != 6) continue;
        struct item *it = &m->it[m->n];
        *it = (struct item){ .vol = clampf(v / 100, 0, 1),
            .a = clampf(a / 100, 0, 1),
            .b = clampf(bb / 100, 0, 1),
            .pan = clampf(pan / 100, -1, 1),
            .far = clampf(far / 100, 0, 1) };
        it->kind = *id == '@' ? -1 : kind_of(id);
        if (it->kind < 0 && *id != '@') continue;
        if (*id == '@') {
            char *o = it->path = strdup(id + 1);
            for (const char *s = id + 1; *s; s++) {
                unsigned x;
                if (*s == '%' && sscanf(s + 1, "%2x", &x) == 1) *o++ = (char)x, s += 2;
                else *o++ = *s;
            }
            *o = 0;
        }
        m->n++;
    }
    free(b);
    return m->n > 0;
}

static void mix_print(FILE *f, const struct mix *m) {
    fprintf(f, "%s|%s|%s", m->name, m->tags, m->sky >= 0 ? SKY_NAME[m->sky] : "");
    for (int i = 0; i < LEN(X_NAME); i++)
        if (m->extra >> i & 1) fprintf(f, " %s", X_NAME[i]);
    fputc('|', f);
    for (int i = 0; i < m->n; i++) {
        const struct item *it = &m->it[i];
        if (i) fputc(';', f);
        if (it->kind >= 0) fputs(nature[it->kind].id, f);
        else {
            fputc('@', f);
            for (const u8 *s = (const u8 *)it->path; *s; s++)
                if (*s <= ' ' || strchr("%;|", *s)) fprintf(f, "%%%02x", *s);
                else fputc(*s, f);
        }
        fprintf(f, " %d %d %d %d %d", (int)(it->vol * 100 + 0.5f), (int)(it->a * 100 + 0.5f), (int)(it->b * 100 + 0.5f),
            (int)lroundf(it->pan * 100), (int)(it->far * 100 + 0.5f));
    }
    fputc('\n', f);
}

static void save(void) {
    if (headless && !getenv("AURA_KEEP")) return;
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    snprintf(p, sizeof(p), "%s", config_path("ambience"));
    snprintf(tmp, sizeof(tmp), "%s.new", p);
    FILE *f = fopen(tmp, "we");
    if (!f) return;
    fprintf(f, "volume %d\nlive %d\nstill %d\n", (int)(volume * 100 + 0.5f), live, still);
    if (now.n) fputs("now ", f), mix_print(f, &now);
    for (int i = 0; i < nown; i++) fputs("mix ", f), mix_print(f, &own[i]);
    for (int i = 0; i < nfiles; i++) fprintf(f, "file %s\n", files[i]);
    if (!fclose(f)) rename(tmp, p);
}

static void load(void) {
    char *b = read_file(config_path("ambience"), NULL), *sv;
    for (char *l = b ? strtok_r(b, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        struct mix m;
        int v;
        if (sscanf(l, "volume %d", &v) == 1) volume = clampf(v / 100.0f, 0, 1);
        else if (sscanf(l, "live %d", &v) == 1) live = v;
        else if (sscanf(l, "still %d", &v) == 1) still = v;
        else if (!strncmp(l, "now ", 4)) {
            if (mix_parse(l + 4, &m)) mix_clear(&now), now = m;
            else mix_clear(&m);
        } else if (!strncmp(l, "mix ", 4)) {
            if (mix_parse(l + 4, &m)) own = realloc(own, (nown + 1) * sizeof(*own)), own[nown++] = m;
            else mix_clear(&m);
        } else if (!strncmp(l, "file ", 5))
            files = realloc(files, (nfiles + 1) * sizeof(*files)), files[nfiles++] = strdup(l + 5);
    }
    free(b);
}

// ---- the thread that plays ----------------------------------------------------------------------
static struct {
    pthread_t t;
    pthread_mutex_t m;
    pthread_cond_t c;
    struct voice *v[MAXV * 3];
    float base[MAXV * 3], drift[MAXV * 3], to[MAXV * 3];
    int n;
    bool on, quit, run;
    float want, level;  // the volume, and what it is at the moment
    struct aout out;
    volatile bool silent;  // no sound device
    float loud;            // for the picture and the display
} E = { .m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER };

static void drift(void) {  // a natural sound is never equally loud for long
    for (int i = 0; i < E.n; i++) {
        struct voice *v = E.v[i];
        if (rand() % 900 == 0) E.to[i] = (rand() % 2001 - 1000) / 1000.0f;
        E.drift[i] += (E.to[i] - E.drift[i]) * 0.0012f;
        v->vol = clampf(E.base[i] * (1 + (live ? 0.22f * E.drift[i] : 0)), 0, 1);
    }
}

static void *engine(void *x) {
    (void)x;
    struct room *room = room_new();
    float b[NBLOCK * 2];
    i16 pcm[NBLOCK * 2];
    bool paused = false;
    while (1) {
        pthread_mutex_lock(&E.m);
        while (!E.quit && !E.on && E.level < 0.001f) {
            if (!paused) aout_flush(&E.out), aout_pause(&E.out, paused = true);
            pthread_cond_wait(&E.c, &E.m);
        }
        if (E.quit) {
            pthread_mutex_unlock(&E.m);
            room_free(room);
            return NULL;
        }
        if (paused) aout_pause(&E.out, paused = false);
        float want = E.on ? E.want : 0;
        E.level += clampf(want - E.level, -0.012f, 0.012f);
        drift();
        nature_mix(E.v, E.n, room, E.level * E.level * 1.6f, b);
        for (int i = 0; i < E.n;)
            if (!E.v[i]->on && E.v[i]->env < 1e-4f) {
                voice_free(E.v[i]);
                E.n--;
                E.v[i] = E.v[E.n], E.base[i] = E.base[E.n], E.drift[i] = E.drift[E.n], E.to[i] = E.to[E.n];
            } else i++;
        pthread_mutex_unlock(&E.m);
        float top = 0;
        for (int i = 0; i < NBLOCK * 2; i++) {
            top = MAX(top, fabsf(b[i]));
            pcm[i] = (i16)lrintf(b[i] * 32767);
        }
        E.loud = MAX(top, E.loud * 0.96f);
        while (aout_delay(&E.out) > 0.07 && !E.quit) usleep(5000);
        aout_write(&E.out, pcm, NBLOCK);
    }
}

static void voice_like(struct voice *v, const struct item *it) {
    v->a = it->a;
    v->b = it->b;
    v->pan = it->pan;
    v->far = it->far;
    v->on = true;
}

static bool same(const struct voice *v, const struct item *it) {
    return v->kind == it->kind && (it->kind >= 0 || (it->path && !strcmp(v->path, it->path)));
}

static void sync_(void) {  // the voices follow `now`
    pthread_mutex_lock(&E.m);
    for (int j = 0; j < E.n; j++) E.v[j]->on = false;
    for (int i = 0; i < now.n; i++) {
        struct item *it = &now.it[i];
        int j = 0;
        while (j < E.n && (E.v[j]->on || !same(E.v[j], it))) j++;
        if (j == E.n) {
            struct voice *v = E.n < LEN(E.v) ? it->kind >= 0 ? voice_new(it->kind) : voice_file(it->path) : NULL;
            if (!v) continue;
            E.v[E.n] = v;
            E.drift[E.n] = E.to[E.n] = 0;
            E.n++;
        }
        voice_like(E.v[j], it);
        E.base[j] = it->vol;
    }
    pthread_cond_signal(&E.c);
    pthread_mutex_unlock(&E.m);
}

// ---- playing, and the clock that looks after it -------------------------------------------------
static struct {
    int fd;
    double stop;     // when it ends by itself, 0 = never
    bool soft;       // quieter and quieter in the last ten minutes
    time_t wake;     // when it begins by itself
    int work, rest;  // minutes of a round, 0 = no rounds
    double phase;    // when this part of the round ends
    bool resting;
    int rounds;
    double rise;  // slowly louder until then
    double idle;  // since when nothing plays
} C = { .fd = -1, .soft = true };

static float level_now(void) {
    double t = now_s();
    float k = 1;
    if (C.stop) {
        double left = C.stop - t, len = C.soft ? 600 : 15;
        if (left < len) k = clampf(left / len, 0, 1);
    }
    if (C.rise > t) k *= clampf(1 - (C.rise - t) / 180, 0.08f, 1);
    if (C.work && C.resting) k *= 0.45f;
    return volume * k;
}

static void tell(void) {
    pthread_mutex_lock(&E.m);
    E.on = playing;
    E.want = level_now();
    pthread_cond_signal(&E.c);
    pthread_mutex_unlock(&E.m);
    media_state(playing ? 1
            : now.n     ? 2
                        : 0,
        *now.name ? now.name : "My mix", "Vectra Ambience", (int)(volume * 100 + 0.5f), true);
}

static void beat(void) {  // a tick a second is needed as long as something is going on
    bool need = playing || C.wake || !win;
    if (C.fd < 0) return;
    struct itimerspec s = { 0 };
    if (need) s.it_value.tv_sec = s.it_interval.tv_sec = 1;
    timerfd_settime(C.fd, 0, &s, NULL);
}

static void play(bool on) {
    if (on && !now.n) mix_parse(SCENES[0], &now), sync_();
    if (on && !E.run) {
        E.silent = !aout_open(&E.out);
        if (E.silent && !headless) {
            say("There is no sound device. VectraOS did not find the sound chip of this computer.", true);
            return;
        }
        E.run = !pthread_create(&E.t, NULL, engine, NULL);
    }
    playing = on;
    if (!on) C.stop = C.phase = 0, C.work = 0;
    C.idle = now_s();
    tell();
    beat();
    changed = true;
    if (win) win_redraw(win);
}

static void rounds(int work, int rest) {
    C.work = work;
    C.rest = rest;
    C.resting = false;
    C.rounds = 0;
    C.phase = work ? now_s() + work * 60 : 0;
    C.stop = 0;
    if (work && !playing) play(true);
    tell();
}

static void set_mix(const struct mix *m, bool start) {
    struct mix k = mix_copy(m);
    mix_clear(&now);
    now = k;
    sync_();
    changed = true;
    if (start && !playing) play(true);
    tell();
}

static void step_scene(int d) {
    int at = -1;
    struct mix m;
    for (int i = 0; i < LEN(SCENES); i++)
        if (!strncmp(SCENES[i], now.name, strlen(now.name)) && SCENES[i][strlen(now.name)] == '|') at = i;
    at = at < 0 ? (d > 0 ? 0 : LEN(SCENES) - 1) : (at + d + LEN(SCENES)) % LEN(SCENES);
    if (mix_parse(SCENES[at], &m)) set_mix(&m, true);
    mix_clear(&m);
}

static void surprise(void) {
    struct mix m = { .sky = -1, .name = "Surprise" };
    static const char *const BASE[] = { "rain", "waves", "stream", "wind", "leaves", "waterfall", "fire", "crickets",
        "city", "cafe", "train", "under", "pads", "plane" };
    static const char *const MORE[] = { "thunder", "chimes", "birds", "frogs", "owl", "gulls", "cat", "clock", "vinyl",
        "piano", "bowls", "drips", "typing", "pads", "wind", "leaves", "crickets", "fire", "heart", "whales" };
    int n = 2 + rand() % 3;
    for (int i = 0; i < n; i++) {
        int k = kind_of(i ? MORE[rand() % LEN(MORE)] : BASE[rand() % LEN(BASE)]);
        bool twice = false;
        for (int j = 0; j < m.n; j++) twice |= m.it[j].kind == k;
        if (twice || k < 0) continue;
        m.it[m.n] = (struct item){ .kind = k,
            .vol = i ? 0.24f + 0.24f * (rand() % 100) / 100 : 0.62f,
            .a = 0.2f + 0.6f * (rand() % 100) / 100,
            .b = 0.2f + 0.6f * (rand() % 100) / 100,
            .pan = i ? (i & 1 ? -1 : 1) * (0.3f + 0.4f * (rand() % 100) / 100) : 0,
            .far = i ? 0.2f + 0.5f * (rand() % 100) / 100 : 0.15f };
        m.n++;
    }
    set_mix(&m, true);
}

static void second(int fd, void *d) {
    (void)d;
    u64 n;
    if (read(fd, &n, 8) < 0) return;
    double t = now_s();
    if (C.wake && time(NULL) >= C.wake) {
        C.wake = 0;
        if (!playing) {
            C.rise = t + 180;
            play(true);
        }
    }
    if (playing && C.stop && t >= C.stop) {
        play(false);
        if (!win) beat();
    }
    if (playing && C.work && t >= C.phase) {
        C.resting = !C.resting;
        if (C.resting) C.rounds++;
        C.phase = t + (C.resting ? C.rest : C.work) * 60;
        play_sound(C.resting ? "done" : "notify");
        notify(C.resting ? "Time for a break" : "On with it",
            C.resting
                ? sfmt("Round %d is done. %d minutes to stretch, drink and look out of the window.", C.rounds, C.rest)
                : sfmt("The next %d minutes are for one thing only.", C.work),
            "ambience");
    }
    if (playing) {
        C.idle = t;
        tell();
    }
    if (!win && !playing && !C.wake && t - C.idle > 900) app_quit(0);  // nobody needs it any more
    if (win && (playing || C.wake)) win_redraw(win);
}

// ---- the picture --------------------------------------------------------------------------------
static struct scenery look_of(const struct mix *m) {
    struct scenery s = { .sky = m->sky };
    bool night = false, home = false, water = false;
    for (int i = 0; i < m->n; i++) {
        const struct item *it = &m->it[i];
        if (it->kind < 0) {
            s.notes = 1;
            continue;
        }
        const char *id = nature[it->kind].id;
        float a = it->a, b = it->b;
#define IS(x) (!strcmp(id, x))
        if (IS("rain")) s.rain = 0.2f + 0.8f * a;
        else if (IS("wind")) s.wind = MAX(s.wind, 0.25f + 0.75f * a);
        else if (IS("leaves")) s.trees = MAX(s.trees, 0.7f), s.wind = MAX(s.wind, 0.1f + 0.5f * a);
        else if (IS("chimes")) s.chimes = 1;
        else if (IS("waves")) s.sea = 0.3f + 0.7f * a, water = true;
        else if (IS("stream")) s.stream = 1;
        else if (IS("waterfall")) s.fall = 0.3f + 0.7f * a;
        else if (IS("under")) s.bubbles = 0.2f + 0.8f * b;
        else if (IS("drips")) s.drips = 1;
        else if (IS("birds")) s.birds = 0.2f + 0.8f * a;
        else if (IS("crickets")) s.flies = 0.3f + 0.7f * a, night = true;
        else if (IS("cicadas")) s.trees = MAX(s.trees, 0.6f);
        else if (IS("frogs")) s.pond = 1;
        else if (IS("owl")) s.trees = MAX(s.trees, 0.7f), night = true;
        else if (IS("gulls")) s.gulls = 0.3f + 0.7f * a;
        else if (IS("whales")) s.whale = 1;
        else if (IS("farm")) s.farm = 1;
        else if (IS("cat")) s.cat = 1, home = true;
        else if (IS("fire")) s.fire = 1;
        else if (IS("clock")) s.clock = 1, home = true;
        else if (IS("fan")) s.fan = 1, home = true;
        else if (IS("washing")) s.drum = 1, home = true;
        else if (IS("heart")) s.heart = 1;
        else if (IS("vinyl")) s.disc = 1, home = true;
        else if (IS("train")) s.train = 1;
        else if (IS("plane")) s.plane = 1;
        else if (IS("ride")) s.road = 1;
        else if (IS("boat")) s.boat = 1, water = true;
        else if (IS("steps") && b < 0.5f) s.snow = 0.4f;
        else if (IS("cafe")) s.cup = 1, s.city = MAX(s.city, 0.5f), home = true;
        else if (IS("city")) s.city = 0.4f + 0.6f * a;
        else if (IS("typing")) s.laptop = 1, home = true;
        else if (IS("pads")) s.chords = it->vol;
        else if (IS("piano")) s.notes = 1;
        else if (IS("bowls")) s.rings = 1;
        else if (nature[it->kind].group == 7) s.noise = 1;
#undef IS
    }
    if (water && !s.sea) s.sea = 0.4f;
    if (m->extra & X_ROOM) s.room = true;
    if (m->extra & X_RIDE) s.ride = 1;
    if (m->extra & X_SNOW) s.snow = MAX(s.snow, 0.5f);
    if (m->extra & X_TREES) s.trees = MAX(s.trees, 0.7f);
    if (m->extra & X_CITY) s.city = MAX(s.city, 0.7f);
    if (m->extra & X_SEA) s.sea = MAX(s.sea, 0.4f);
    if (m->extra & X_FARM) s.farm = 1;
    if (m->extra & X_TENT) s.tent = 1;
    if (s.sky < 0) {  // by what is heard, or else by the time of day
        bool thunder = false, space = false, noise = s.noise || s.rings || s.chords;
        for (int i = 0; i < m->n; i++)
            if (m->it[i].kind >= 0) {
                thunder |= !strcmp(nature[m->it[i].kind].id, "thunder");
                space |= !strcmp(nature[m->it[i].kind].id, "space");
            }
        time_t t = time(NULL);
        int h = localtime(&t)->tm_hour;
        bool land = s.rain || s.wind || s.trees || s.sea || s.stream || s.fall || s.birds || s.pond || s.city ||
            s.fire || home || s.farm || s.train || s.plane || s.road;
        s.sky = s.bubbles       ? SKY_DEEP
            : space             ? SKY_SPACE
            : s.drips && !land  ? SKY_CAVE
            : thunder           ? SKY_STORM
            : night             ? SKY_NIGHT
            : s.snow            ? SKY_WINTER
            : noise && !land    ? SKY_QUIET
            : s.rain            ? SKY_GREY
            : s.birds && !s.sea ? SKY_FOREST
            : h < 6 || h >= 21  ? SKY_NIGHT
            : h >= 18 || h < 8  ? SKY_DUSK
                                : SKY_DAY;
        s.room = home;
        if (!s.trees && !s.city && !s.sea && !noise) s.trees = 0.5f;
    }
    if (s.room && s.train) s.ride = 1;
    if (s.room && s.city) s.trees = 0;
    return s;
}

static double pic_t;  // stands still while nothing plays
static float flash;

static void picture(struct ui *u, struct rect r) {
    static double last;
    double dt = clampf(u->t - last, 0, 0.25);
    last = u->t;
    if (playing && !still && u->state & 1) pic_t += dt;
    flash = MAX(flash - (float)dt * 3.2f, 0);
    if (nature_flash > 0) flash = MAX(flash, nature_flash), nature_flash = 0;
    struct scenery s = look_of(&now);
    s.flash = still ? 0 : flash;
    if (!now.n) s = (struct scenery){ .sky = SKY_QUIET, .noise = 1 };
    scenery_draw(u->c, r, &s, pic_t);
    if (playing && !still && u->state & 1) ui_wake(u, r.h > 400 ? 0.08 : 0.05);
}

// ---- saving as a file ---------------------------------------------------------------------------
struct job {
    struct mix m;
    char path[PATH_MAX];
    int secs;
};

static struct task work;
static bool ask_file, ask_name;
static int job_min = 1, job_kind;
static char job_name[64];

static bool render(const struct mix *m, const char *path, int secs, struct task *t) {
    struct voice *v[MAXV];
    int n = 0;
    for (int i = 0; i < m->n; i++) {
        struct voice *k = m->it[i].kind >= 0 ? voice_new(m->it[i].kind) : voice_file(m->it[i].path);
        if (!k) continue;
        voice_like(k, &m->it[i]);
        k->vol = m->it[i].vol;
        v[n++] = k;
    }
    struct room *room = room_new();
    struct sndout *out = sndout_open(path, 2);
    float b[NBLOCK * 2];
    i16 pcm[NBLOCK * 2];
    i64 all = (i64)secs * RATE / NBLOCK;
    bool ok = out != NULL;
    for (i64 i = -100; ok && i < all && !(t && t->stop); i++) {  // the first second is for the voices to begin
        nature_mix(v, n, room, volume * volume * 1.6f, b);
        if (i < 0) continue;
        float k = MIN(clampf(i / 200.0f, 0, 1), clampf((all - i) / 300.0f, 0, 1));
        for (int j = 0; j < NBLOCK * 2; j++) pcm[j] = (i16)lrintf(b[j] * 32767 * k);
        ok = !sndout_write(out, pcm, NBLOCK);
        if (t && !(i % 50)) t->progress = (float)i / all;
    }
    if (out && sndout_close(out)) ok = false;
    for (int i = 0; i < n; i++) voice_free(v[i]);
    room_free(room);
    if (t && t->stop) ok = false;
    if (!ok) unlink(path);
    return ok;
}

static void job_fn(struct task *t) {
    struct job *j = t->arg;
    if (!render(&j->m, j->path, j->secs, t))
        snprintf(t->note, sizeof(t->note), "%s",
            t->stop ? "Stopped" : sfmt("The file could not be written: %s", strerror(errno)));
}

static void job_done(struct task *t) {
    struct job *j = t->arg;
    say(*t->note ? t->note : sfmt("Saved as %s", short_path(j->path)), *t->note && !t->stop);
    mix_clear(&j->m);
    free(j);
    t->state = 0;
}

// ---- parts of the window ------------------------------------------------------------------------
static int page, chosen = -1;
static struct scroll sc, sc_list;
static char filter;
static const char *item_name(const struct item *it) {
    if (it->kind >= 0) return nature[it->kind].name;
    const char *n = base_name(it->path), *d = strrchr(n, '.');
    return sfmt("%.*s", d ? (int)(d - n) : (int)strlen(n), n);
}
static const char *item_icon(const struct item *it) { return it->kind >= 0 ? nature[it->kind].icon : "music"; }

static int find(int kind, const char *path) {
    for (int i = 0; i < now.n; i++)
        if (now.it[i].kind == kind && (kind >= 0 || !strcmp(now.it[i].path, path))) return i;
    return -1;
}

static void renamed(void) {  // it is not the scene any more that it was
    if (*now.tags && !strstr(now.name, " +")) {
        now.tags[0] = 0;
        size_t n = strlen(now.name);
        snprintf(now.name + n, sizeof(now.name) - n, " +");
    }
    changed = true;
}

static void drop(int i) {
    free(now.it[i].path);
    memmove(now.it + i, now.it + i + 1, (--now.n - i) * sizeof(now.it[0]));
    if (chosen == i) chosen = -1;
    else if (chosen > i) chosen--;
    renamed();
    if (!now.n) now.sky = -1, now.extra = 0, *now.name = 0;
    sync_();
    if (!now.n && playing) play(false);
}

static void add(int kind, const char *path) {
    int i = find(kind, path);
    if (i >= 0) {
        drop(i);
        return;
    }
    if (now.n == MAXV) {
        say(sfmt("%d sounds at a time are the most.", MAXV), true);
        return;
    }
    static const float SIDE[] = { 0, -0.45f, 0.45f, -0.2f, 0.7f, -0.7f, 0.25f, -0.9f, 0.9f, 0.1f, -0.55f, 0.55f };
    if (kind < 0) {
        struct track *t = track_open(path);
        if (!t) {
            say(sfmt("%s cannot be played.", base_name(path)), true);
            return;
        }
        track_close(t);
    }
    now.it[now.n] = (struct item){ .kind = kind,
        .vol = 0.5f,
        .a = kind >= 0 ? nature[kind].da : 0,
        .b = kind >= 0 ? nature[kind].db : 0,
        .pan = SIDE[now.n % LEN(SIDE)],
        .far = 0.15f + 0.08f * (now.n % 5),
        .path = path ? strdup(path) : NULL };
    chosen = now.n++;
    if (!*now.name) snprintf(now.name, sizeof(now.name), "My mix");
    renamed();
    sync_();
    if (!playing) play(true);
    tell();
}

static const char *left_str(double s) {
    int t = (int)ceil(s);
    return t >= 3600 ? sfmt("%d:%02d h", t / 3600, t / 60 % 60)
        : t >= 600   ? sfmt("%d min", (t + 59) / 60)
                     : sfmt("%d:%02d min", t / 60, t % 60);
}

static const char *state_line(void) {
    if (!now.n) return "Choose a scene, or put your own together from single sounds";
    static char b[160];
    int k = snprintf(b, sizeof(b), "%s", playing ? sfmt("%d %s", now.n, now.n == 1 ? "sound" : "sounds") : "Paused");
    if (playing && C.stop) k += snprintf(b + k, sizeof(b) - k, "  ·  ends in %s", left_str(C.stop - now_s()));
    if (playing && C.work)
        k += snprintf(b + k, sizeof(b) - k, "  ·  %s, %s left  ·  round %d", C.resting ? "break" : "focus",
            left_str(C.phase - now_s()), C.rounds + !C.resting);
    if (C.wake) {
        struct tm t = *localtime(&C.wake);
        snprintf(b + k, sizeof(b) - k, "  ·  begins at %02d:%02d", t.tm_hour, t.tm_min);
    }
    return b;
}

static bool white_button(struct ui *u, struct rect r, const char *ic, const char *tip, bool big) {  // on a picture
    NOTE("button\t%s", tip);
    int h = ui_hit(u, ui_id(u, ic, r.x, r.y), r);
    float a = ui_anim(u, ui_id(u, ic, r.x, r.y) + 1, h & H_HOVER ? 1 : 0, 14), s = MIN(r.w, r.h) / 2;
    disc(u->c, r.x + r.w / 2, r.y + r.h / 2, s,
        big ? alpha(0xFFFFFFFF, 0.9f + 0.1f * a) : alpha(0xFF000000, 0.35f + 0.2f * a));
    icon(u->c, ic, center(r, s * 0.95f, s * 0.95f), big ? 0xFF1B1D2A : 0xFFFFFFFF);
    tooltip(u, r, tip);
    return h & H_CLICK;
}

static bool timer_open;
static struct rect timer_at;
static int wake_h = 7, wake_m = 0;

static void timer_box(struct ui *u, struct rect at) {
    struct rect r = popover(u, at, 356, 282, &timer_open);
    if (!timer_open) {
        popover_end(u);
        return;
    }
    r = inset2(r, 6, 2);
    static const int MIN_[] = { 0, 15, 30, 60, 90 }, WORK[] = { 0, 25, 50, 90 }, REST[] = { 0, 5, 10, 20 };
    caption(u, cut_top(&r, 22), "Stop after so many minutes", 0);
    int s = 0;
    double left = C.stop ? (C.stop - now_s()) / 60 : 0;
    for (int i = 1; i < LEN(MIN_); i++)
        if (C.stop && left <= MIN_[i] + 0.01) {
            s = i;
            break;
        }
    if (segmented(u, cut_top(&r, 32), "Never|15|30|60|90", &s)) {
        C.stop = s ? now_s() + MIN_[s] * 60 : 0;
        if (s) C.work = 0, C.phase = 0;
        if (s && !playing) play(true);
        tell();
    }
    int soft = C.soft;
    if (checkbox(u, cut_top(&r, 34), "Quieter and quieter in the last ten minutes", &soft)) C.soft = soft, tell();
    cut_top(&r, 10);
    caption(u, cut_top(&r, 22), "Rounds of work and rest, quieter in the breaks", 0);
    s = 0;
    for (int i = 1; i < LEN(WORK); i++)
        if (C.work == WORK[i]) s = i;
    if (segmented(u, cut_top(&r, 32), "Off|25 + 5|50 + 10|90 + 20", &s)) rounds(WORK[s], REST[s]);
    cut_top(&r, 14);
    struct rect l = cut_top(&r, 34);
    int on = C.wake != 0;
    label(u, l, "Begin by itself, softly", 0);
    if (toggle(u, cut_right(&l, 44), &on)) {
        C.wake = 0;
        if (on) {
            time_t t = time(NULL);
            struct tm m = *localtime(&t);
            m.tm_hour = wake_h, m.tm_min = wake_m, m.tm_sec = 0, m.tm_isdst = -1;
            C.wake = mktime(&m);
            if (C.wake <= t) m.tm_mday++, C.wake = mktime(&m);
        }
        beat();
    }
    l = cut_top(&r, 34);
    static char hh[4], mm[4];
    if (!*hh) snprintf(hh, sizeof(hh), "%02d", wake_h), snprintf(mm, sizeof(mm), "%02d", wake_m);
    label(u, R(l.x, l.y, 130, l.h), "Time", 0);
    bool c = textbox(u, R(l.x + l.w - 118, l.y + 1, 50, 32), hh, sizeof(hh), "07", E_NUMBER | E_CENTER);
    text_in(u->c, R(l.x + l.w - 68, l.y, 18, l.h), A_CENTER, F_BOLD, T.fs + 2, ":", T.text);
    c |= textbox(u, R(l.x + l.w - 50, l.y + 1, 50, 32), mm, sizeof(mm), "00", E_NUMBER | E_CENTER);
    if (c) {
        wake_h = CLAMP(atoi(hh), 0, 23), wake_m = CLAMP(atoi(mm), 0, 59);
        if (C.wake) {
            struct tm m = *localtime(&C.wake);
            m.tm_hour = wake_h, m.tm_min = wake_m;
            C.wake = mktime(&m);
            if (C.wake <= time(NULL)) C.wake += 86400;
        }
    }
    popover_end(u);
}

static void hero(struct ui *u, struct rect r, bool full) {
    picture(u, r);
    struct rect g = R(r.x, r.y + r.h - 110, r.w, 110);
    static double moved;
    if (u->dx || u->dy || u->pressed || !full) moved = u->t;
    float a = full ? ui_anim(u, 901, u->t - moved < 3 ? 1 : 0, 6) : 1;
    if (full) {
        time_t t = time(NULL);
        struct tm m = *localtime(&t);
        float s = MIN(r.h * 0.11f, 96);
        text_in(u->c, R(r.x, r.y + r.h * 0.1f, r.w, s * 1.3f), A_CENTER, F_MED, s,
            P.clock24 ? sfmt("%02d:%02d", m.tm_hour, m.tm_min) : sfmt("%d:%02d", (m.tm_hour + 11) % 12 + 1, m.tm_min),
            0xEEFFFFFF);
        if (C.work || C.stop)
            text_in(u->c, R(r.x, r.y + r.h * 0.1f + s * 1.35f, r.w, 30), A_CENTER, F_REG, 18, state_line(), 0xDDFFFFFF);
        if (a < 0.02f) {
            u->cursor = CUR_NONE;
            return;
        }
    }
    round_grad(u->c, g, 0, 0x00000000, alpha(0xB0000000, a));
    if (a < 0.5f) return;
    struct rect t = R(r.x + 22, r.y + r.h - 66, r.w - 470, 60);
    text_in(u->c, R(t.x, t.y, t.w, 32), 0, F_BOLD, 23, now.n ? *now.name ? now.name : "My mix" : "Vectra Ambience",
        0xFFFFFFFF);
    text_in(u->c, R(t.x, t.y + 32, t.w, 20), 0, F_REG, T.fs, state_line(), 0xE0FFFFFF);
    float y = r.y + r.h - 62, x = r.x + r.w - 22;
    if (white_button(u, R(x - 38, y + 7, 38, 38), full ? "fullscreen-exit" : "fullscreen",
            full ? "Back to the window (Esc)" : "Only the picture (F11)", false) ||
        ui_key(u, 0, KEY_F11))
        win_state(u->win, 3);
    struct rect tr = R(x - 84, y + 7, 38, 38);
    if (white_button(u, tr, "timer", "Timer, rounds of focus, wake up", false)) timer_open = !timer_open;
    if (white_button(u, R(x - 130, y + 7, 38, 38), "dice", "Surprise me", false)) surprise();
    if (white_button(u, R(x - 176, y + 7, 38, 38), "next", "Next scene", false)) step_scene(1);
    if (white_button(
            u, R(x - 236, y, 52, 52), playing ? "pause" : "play", playing ? "Pause (Space)" : "Play (Space)", true) ||
        ui_key(u, 0, ' '))
        play(!playing);
    if (white_button(u, R(x - 282, y + 7, 38, 38), "prev", "Previous scene", false)) step_scene(-1);
    struct rect v = R(x - 424, y + 9, 132, 34);
    round_fill(u->c, v, 17, 0x59000000);
    icon(u->c, volume > 0.01f ? "volume-low" : "volume-mute", R(v.x + 10, v.y + 9, 16, 16), 0xFFFFFFFF);
    float f = volume;
    if (slider(u, R(v.x + 32, v.y + 1, v.w - 44, 32), &f, 0, 1)) volume = f, changed = true, tell();
    timer_at = tr;
}

static void corners(struct canvas *c, struct rect r, float q, color bg) {  // makes the corners of a picture round
    p_begin(c);
    for (int i = 0; i < 4; i++) {
        float x = i & 1 ? r.x + r.w : r.x, y = i & 2 ? r.y + r.h : r.y, dx = i & 1 ? -q : q, dy = i & 2 ? -q : q;
        p_move(x + (i & 1 ? 0.5f : -0.5f), y + (i & 2 ? 0.5f : -0.5f));
        p_line(x + dx, y + (i & 2 ? 0.5f : -0.5f));
        p_cubic(x + dx * 0.45f, y, x, y + dy * 0.45f, x + (i & 1 ? 0.5f : -0.5f), y + dy);
        p_close();
    }
    p_fill(bg);
}

// a scene: its picture, its name; returns H_* bits
static int scene_card(struct ui *u, struct rect r, const struct mix *m, bool on, int i) {
    NOTE("scene\t%s", m->name);
    int h = ui_hit(u, ptr_id(u, (void *)(long)(3000 + i)), r);
    float a = ui_anim(u, ptr_id(u, (void *)(long)(3000 + i)) + 1, h & H_HOVER ? 1 : 0, 12);
    struct scenery s = look_of(m);
    scenery_draw(u->c, r, &s, 14 + i * 3);
    round_grad(u->c, R(r.x, r.y + r.h - 46, r.w, 46), 0, 0x00000000, 0xC0000000);
    text_in(u->c, R(r.x + 12, r.y + r.h - 28, r.w - 24, 20), 0, F_MED, T.fs, m->name, 0xFFFFFFFF);
    if (on || a > 0.01f) {
        struct rect b = center(R(r.x, r.y, r.w, r.h - 14), 36, 36);
        float k = on ? 1 : a;
        disc(u->c, b.x + 18, b.y + 18, 18, alpha(on ? T.accent : 0xFF000000, on ? 0.95f : 0.55f * k));
        icon(u->c, on && playing ? "pause" : "play", inset(b, 10), alpha(on ? T.on_accent : 0xFFFFFFFF, k));
    }
    corners(u->c, r, T.rad_s, T.bg);
    if (on) round_line(u->c, inset(r, 1), T.rad_s, 2.5f, T.accent);
    return h;
}

static void scenes(struct ui *u, struct rect r) {
    static const struct {
        char k;
        const char *name;
    } F[] = { { 0, "All" }, { 'f', "Focus" }, { 's', "Sleep" }, { 'c', "Calm" }, { 'n', "Nature" },
        { 't', "On the way" } };
    struct rect l = cut_top(&r, 40);
    float x = l.x + 16;
    for (int i = 0; i < LEN(F); i++) {
        float w = text_w(F_MED, T.fs, F[i].name) + 26;
        if (button(u, R(x, l.y + 5, w, 30), F[i].name, B_ROUND | (filter == F[i].k ? B_PRIMARY : 0)))
            filter = F[i].k, sc.to = 0;
        x += w + 7;
    }
    struct rect c = scroll_begin(u, r, &sc);
    int cols = MAX(2, (int)((r.w - 20) / 205)), n = 0;
    float w = (r.w - 32 - (cols - 1) * 10) / cols, h = 108;
    for (int i = 0; i < LEN(SCENES); i++) {
        struct mix m;
        const char *tags = strchr(SCENES[i], '|') + 1;
        if (filter && !memchr(tags, filter, strcspn(tags, "|"))) continue;
        struct rect k = R(c.x + 16 + n % cols * (w + 10), c.y + 4 + n / cols * (h + 10), w, h);
        n++;
        if (k.y > r.y + r.h || k.y + h < r.y || !mix_parse(SCENES[i], &m)) continue;
        bool on = !strcmp(now.name, m.name);
        if (scene_card(u, k, &m, on, i) & H_CLICK) {
            if (on) play(!playing);
            else set_mix(&m, true);
        }
        mix_clear(&m);
    }
    scroll_end(u, r, &sc, (n + cols - 1) / cols * (h + 10) + 14);
}

static int sound_tile(struct ui *u, struct rect r, int kind, const char *path) {
    struct item it = { .kind = kind, .path = (char *)path };
    int at = find(kind, path);
    const char *name = item_name(&it);
    NOTE("sound\t%s", name);
    int h = ui_hit(u, ptr_id(u, kind >= 0 ? (const void *)&nature[kind] : path), R(r.x, r.y, r.w, at >= 0 ? 40 : r.h));
    round_fill(u->c, r, T.rad_s, at >= 0 ? T.sel : h & H_HOVER ? T.hover : T.card);
    if (at >= 0) round_line(u->c, r, T.rad_s, 1.5f, T.accent);
    icon(u->c, item_icon(&it), R(r.x + 12, r.y + (at >= 0 ? 11 : r.h / 2 - 9), 18, 18), at >= 0 ? T.accent : T.text);
    text_in(u->c, R(r.x + 40, r.y + (at >= 0 ? 10 : r.h / 2 - 10), r.w - 46, 20), 0, F_MED, T.fs, name, T.text);
    if (at >= 0) {
        float v = now.it[at].vol;
        if (slider(u, R(r.x + 10, r.y + 34, r.w - 20, 26), &v, 0, 1)) now.it[at].vol = v, sync_(), renamed();
    }
    if (h & H_CLICK) add(kind, path);
    return h;
}

static struct picker pick;

static void sounds(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &sc);
    float y = c.y + 4, x0 = c.x + 16;
    int cols = MAX(2, (int)((r.w - 20) / 172));
    float w = (r.w - 32 - (cols - 1) * 8) / cols;
    for (int g = 0; g < 9; g++) {
        int n = 0, kill = -1;
        caption(u, R(x0, y, r.w - 32, 26), g < 8 ? nature_groups[g] : "Your own", 0);
        y += 28;
        for (int i = 0; i < (g < 8 ? nnature : nfiles); i++) {
            if (g < 8 && nature[i].group != g) continue;
            struct rect k = R(x0 + n % cols * (w + 8), y + n / cols * 74, w, 66);
            n++;
            if (k.y > r.y + r.h || k.y + k.h < r.y) continue;
            int q = sound_tile(u, k, g < 8 ? i : -1, g < 8 ? NULL : files[i]);
            if (g == 8 && q & H_RCLICK) menu_open(u, files[i]);
            if (g == 8 && menu(u, files[i], "trash:Take out of the list") == 0) kill = i;
        }
        if (g == 8) {
            struct rect k = R(x0 + n % cols * (w + 8), y + n / cols * 74, w, 66);
            n++;
            if (button(u, k, "plus|Add a file …", B_GHOST))
                pick = (struct picker){ .open = true, .exts = SONG_EXTS, .title = "A sound of your own" };
        }
        if (kill >= 0) {
            int i = find(-1, files[kill]);
            if (i >= 0) drop(i);
            free(files[kill]);
            memmove(files + kill, files + kill + 1, (--nfiles - kill) * sizeof(*files));
            changed = true;
        }
        y += (n + cols - 1) / cols * 74 + 6;
    }
    scroll_end(u, r, &sc, y - c.y + 8);
}

static int renaming = -1, killing = -1;

static void mine(struct ui *u, struct rect r) {
    struct rect l = cut_top(&r, 44);
    if (button(u, R(l.x + 16, l.y + 6, 214, 32), "save|Save what is playing …", now.n ? B_PRIMARY : B_OFF))
        ask_name = true;
    if (!nown) {
        empty_state(u, r, "heart", "Nothing saved yet",
            "Put sounds together until it is right, then save them here under a name of your own.");
        return;
    }
    struct rect c = scroll_begin(u, r, &sc);
    int cols = MAX(2, (int)((r.w - 20) / 205));
    float w = (r.w - 32 - (cols - 1) * 10) / cols, h = 108;
    for (int i = 0; i < nown; i++) {
        struct rect k = R(c.x + 16 + i % cols * (w + 10), c.y + 4 + i / cols * (h + 10), w, h);
        if (k.y > r.y + r.h || k.y + h < r.y) continue;
        bool on = !strcmp(now.name, own[i].name);
        int q = scene_card(u, k, &own[i], on, 100 + i);
        if (q & H_CLICK) {
            if (on) play(!playing);
            else set_mix(&own[i], true);
        }
        if (q & H_RCLICK) menu_open(u, &own[i]);
        int m = menu(u, &own[i],
            sfmt("edit:Another name …|%scopy:Replace with what is playing|-|trash:Remove", now.n ? "" : "!"));
        if (m == 0) renaming = i, snprintf(job_name, sizeof(job_name), "%s", own[i].name);
        if (m == 1) {
            struct mix k2 = mix_copy(&now);
            snprintf(k2.name, sizeof(k2.name), "%s", own[i].name);
            mix_clear(&own[i]);
            own[i] = k2;
            changed = true;
        }
        if (m == 3) killing = i;
    }
    scroll_end(u, r, &sc, (nown + cols - 1) / cols * (h + 10) + 14);
}

static void around(struct ui *u, struct rect r) {  // where the sounds are
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, 1, r.h), T.line);
    struct rect t = cut_top(&r, 34);
    text_in(u->c, R(t.x + 16, t.y + 8, t.w - 32, 20), 0, F_BOLD, T.fs, "Around you", T.text);
    if (now.n) text_in(u->c, R(t.x + 16, t.y + 8, t.w - 32, 20), A_RIGHT, F_REG, T.fs - 1, "drag them", T.faint);
    struct rect p = inset2(cut_top(&r, MIN(184, r.h * 0.44f)), 14, 4);
    round_fill(u->c, p, T.rad_s, T.card);
    float cx = p.x + p.w / 2, cy = p.y + p.h - 22, q = MIN(p.w / 2 - 18, p.h - 42);
    struct box o = clip_to(u->c, inset(p, 1));
    for (int i = 1; i <= 3; i++) ring(u->c, cx, cy, q * (0.2f + 0.8f * i / 3), 1, T.line);
    u->c->clip = o;
    disc(u->c, cx, cy, 13, T.hover);
    icon(u->c, "headphones", center(R(cx - 13, cy - 13, 26, 26), 15, 15), T.dim);
    static int held = -1;
    if (!u->down) held = -1;
    if (held >= now.n) held = -1;
    for (int i = 0; i < now.n; i++) {
        struct item *it = &now.it[i];
        float g = it->pan * 1.45f, d = q * (0.2f + 0.8f * it->far), x = cx + sinf(g) * d, y = cy - cosf(g) * d;
        struct rect k = R(x - 15, y - 15, 30, 30);
        NOTE("place\t%s", item_name(it));
        int h = ui_hit(u, ptr_id(u, (void *)(long)(800 + i)), k);
        if (h & H_PRESS) held = i, chosen = i;
        if (held == i && (fabsf(u->mx - u->press_x) > 2 || fabsf(u->my - u->press_y) > 2)) {
            float dx = u->mx - cx, dy = MIN(u->my - cy, 0);
            it->pan = clampf(atan2f(dx, -dy) / 1.45f, -1, 1);
            it->far = clampf((sqrtf(dx * dx + dy * dy) / q - 0.2f) / 0.8f, 0, 1);
            sync_();
            renamed();
            u->cursor = CUR_MOVE;
        }
        disc(u->c, x, y, 15, i == chosen ? T.accent : mix(T.card, T.accent, 0.25f + 0.35f * it->vol));
        icon(u->c, item_icon(it), inset(k, 7.5f), i == chosen ? T.on_accent : T.text);
        tooltip(u, k, item_name(it));
        if (h & H_HOVER) u->cursor = CUR_MOVE;
    }
    cut_top(&r, 6);
    if (!now.n) {
        text_wrap(u->c, R(r.x + 24, r.y + 14, r.w - 48, 90), A_CENTER, F_REG, T.fs,
            "The sounds that play are listed here. Drag them in the half circle: to the left, to the right, near or far away.",
            T.dim);
        return;
    }
    struct rect c = scroll_begin(u, r, &sc_list);
    float y = c.y;
    int kill = -1;
    for (int i = 0; i < now.n; i++) {
        struct item *it = &now.it[i];
        const struct nkind *k = it->kind >= 0 ? &nature[it->kind] : NULL;
        bool open = i == chosen && k && k->a;
        float h = open ? k->b ? 144 : 104 : 58;
        struct rect b = R(c.x + 10, y, c.w - 20, h - 6);
        y += h;
        if (b.y > r.y + r.h || b.y + b.h < r.y) continue;
        NOTE("row\t%s", item_name(it));
        int g = ui_hit(u, ptr_id(u, (void *)(long)(850 + i)), R(b.x, b.y, b.w - 34, 26));
        round_fill(u->c, b, T.rad_s, open ? T.card : g & H_HOVER ? T.hover : 0);
        if (g & H_CLICK) chosen = chosen == i ? -1 : i;
        icon(u->c, item_icon(it), R(b.x + 10, b.y + 7, 15, 15), T.accent);
        text_in(u->c, R(b.x + 34, b.y + 4, b.w - 72, 20), 0, F_MED, T.fs, item_name(it), T.text);
        if (icon_button(u, R(b.x + b.w - 30, b.y + 2, 26, 26), "close", "Take it out", B_SMALL)) kill = i;
        float v = it->vol;
        if (slider(u, R(b.x + 8, b.y + 25, b.w - 16, 26), &v, 0, 1)) it->vol = v, sync_(), renamed();
        for (int j = 0; open && j < (k->b ? 2 : 1); j++) {
            const char *s = j ? k->b : k->a, *m = strchr(s, '|');
            float *f = j ? &it->b : &it->a, e = *f;
            struct rect z = R(b.x + 10, b.y + 54 + j * 42, b.w - 20, 40);
            text_in(u->c, R(z.x, z.y, z.w, 16), 0, F_REG, T.fs - 2, sfmt("%.*s", (int)(m - s), s), T.dim);
            text_in(u->c, R(z.x, z.y, z.w, 16), A_RIGHT, F_REG, T.fs - 2, m + 1, T.dim);
            if (slider(u, R(z.x - 2, z.y + 14, z.w + 4, 24), &e, 0, 1)) *f = e, sync_(), renamed();
        }
    }
    scroll_end(u, r, &sc_list, y - c.y + 8);
    if (kill >= 0) drop(kill);
}

static void dialogs(struct ui *u) {
    if (ask_name || renaming >= 0) {
        if (ask_name && !*job_name) snprintf(job_name, sizeof(job_name), "%.*s", (int)strcspn(now.name, "+"), now.name);
        int a = ask_text(u, ask_name ? "Save this mix" : "Another name", "Name", job_name, sizeof(job_name),
            ask_name ? "Save" : "Rename");
        if (a == 1 && *job_name) {
            for (char *p = job_name; *p; p++)
                if (*p == '|') *p = '/';
            if (ask_name) {
                int i = 0;
                while (i < nown && strcmp(own[i].name, job_name)) i++;
                if (i == nown) own = realloc(own, (nown + 1) * sizeof(*own)), own[nown++] = (struct mix){ 0 };
                mix_clear(&own[i]);
                own[i] = mix_copy(&now);
                own[i].tags[0] = 0;
                snprintf(own[i].name, sizeof(own[i].name), "%s", job_name);
                snprintf(now.name, sizeof(now.name), "%s", job_name);
                now.tags[0] = 0;
                page = 2;
                say("Saved", false);
            } else {
                if (!strcmp(now.name, own[renaming].name)) snprintf(now.name, sizeof(now.name), "%s", job_name);
                snprintf(own[renaming].name, sizeof(own[renaming].name), "%s", job_name);
            }
            changed = true;
        }
        if (a) ask_name = false, renaming = -1, *job_name = 0;
    }
    if (killing >= 0) {
        int a = confirm(u, sfmt("Remove “%s”?", own[killing].name), "The sounds in it stay, only this mix goes.",
            "Remove", "Cancel", B_DANGER);
        if (a == 1) {
            mix_clear(&own[killing]);
            memmove(own + killing, own + killing + 1, (--nown - killing) * sizeof(*own));
            changed = true;
        }
        if (a) killing = -1;
    }
    if (ask_file) {
        static const int M[] = { 1, 10, 30, 60 };
        struct rect r = modal(u, 420, 226, "Save as a sound file");
        caption(u, cut_top(&r, 20), "Minutes", 0);
        segmented(u, cut_top(&r, 32), "1|10|30|60", &job_min);
        cut_top(&r, 8);
        caption(u, cut_top(&r, 20), "Kind", 0);
        segmented(u, cut_top(&r, 32), "FLAC, without loss|WAV, for every program", &job_kind);
        struct rect b = cut_bottom(&r, 34);
        text_in(u->c, R(b.x, b.y, 200, 34), 0, F_REG, T.fs - 1,
            sfmt("About %s, in your Music folder", size_str(M[job_min] * 60.0 * RATE * 4 * (job_kind ? 1 : 0.62))),
            T.dim);
        if (button(u, cut_right(&b, 90), "Save", B_PRIMARY) || ui_accept(u)) {
            struct job *j = calloc(1, sizeof(*j));
            char dir[PATH_MAX], n[96];
            snprintf(dir, sizeof(dir), "%s/Music", home_dir());
            mkdirs(dir);
            snprintf(n, sizeof(n), "%s.%s", *now.name ? now.name : "Ambience", job_kind ? "wav" : "flac");
            for (char *p = n; *p; p++)
                if (*p == '/') *p = '-';
            j->m = mix_copy(&now);
            j->secs = M[job_min] * 60;
            snprintf(j->path, sizeof(j->path), "%s", free_name(dir, n));
            work = (struct task){ 0 };
            task_start(&work, job_fn, job_done, j);
            ask_file = false;
        }
        cut_right(&b, 8);
        if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) ask_file = false;
        modal_end(u);
    }
    if (work.state) {
        struct rect m = modal(u, 360, 120, "Writing the file");
        progress(u, R(m.x, m.y + 14, m.w, 8), work.progress);
        if (button(u, R(m.x + m.w - 90, m.y + m.h - 34, 90, 32), "Cancel", 0)) work.stop = true;
        modal_end(u);
        ui_wake(u, 0.1);
    }
    if (filepick(u, &pick)) {
        files = realloc(files, (nfiles + 1) * sizeof(*files));
        files[nfiles++] = strdup(pick.path);
        add(-1, pick.path);
        changed = true;
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    static bool side;
    if (u->state & 4) {
        hero(u, R(0, 0, u->w, u->h), true);
        if (timer_open) timer_box(u, timer_at);
        else if (ui_key(u, 0, KEY_ESC)) win_state(u->win, 3);
        if (playing) ui_wake(u, 1);
        say_frame(u);
        return;
    }
    struct rect b, r = header_bar(u, 42, &b);
    text_in(u->c, inset2(b, 8, 0), A_LEFT, F_BOLD, T.fs, "Vectra Ambience", u->state & 1 ? T.text : T.dim);
    struct rect k = cut_right(&b, 40);
    if (icon_button(u, center(k, 32, 32), "more", "More", 0)) menu_open_at(u, "more", k.x - 210, k.y + 38);
    int m = menu(u, "more",
        sfmt(
            "%ssave:Save this mix …\tCtrl+S|%sdownload:Save as a sound file …|plus:Add a sound of your own …|-|%sactivity:The volumes change by themselves|%simage:The picture stands still|-|help:Help",
            now.n ? "" : "!", now.n ? "" : "!", live ? "*" : "", still ? "*" : ""));
    if (m == 0 || (now.n && ui_key(u, M_CTRL, 'S'))) ask_name = true;
    if (m == 1) ask_file = true;
    if (m == 2) page = 1, pick = (struct picker){ .open = true, .exts = SONG_EXTS, .title = "A sound of your own" };
    if (m == 4) live = !live, changed = true;
    if (m == 5) still = !still, changed = true;
    if (m == 7) launch("help sounds");
    bool narrow = u->w < 800;
    if (narrow) {
        struct rect q = cut_right(&b, 128);
        if (button(u, center(q, 118, 30), "headphones|Around you", side ? B_ON : 0)) side = !side;
    }
    hero(u, cut_top(&r, CLAMP(r.h * 0.33f, 150, 230)), false);
    if (!narrow) around(u, cut_right(&r, 270));
    struct rect t = cut_top(&r, 46);
    if (segmented(u, R(t.x + 16, t.y + 9, 300, 32), "Scenes|Sounds|Mine", &page)) sc = (struct scroll){ 0 };
    if (page == 0) scenes(u, r);
    else if (page == 1) sounds(u, r);
    else mine(u, r);
    if (narrow && side) {
        struct rect q = popover(u, R(u->w - 170, 0, 118, 42), 290, MIN(u->h - 60, 420), &side);
        around(u, q);
        popover_end(u);
    }
    if (timer_open) timer_box(u, timer_at);
    dialogs(u);
    say_frame(u);
    if (changed && !u->down) {
        changed = false;
        save();
    }
}

// ---- begin and end ------------------------------------------------------------------------------
static bool closing(void *d) {
    (void)d;
    static bool told;
    save();
    win = NULL;
    bool stay = playing || C.wake;
    app_hold(stay);
    if (stay && !told && !headless) {
        told = true;
        notify(playing ? "The sounds go on" : "Vectra Ambience waits",
            playing ? "Pause them under the loudspeaker in the panel. A click on the name there brings the window back."
                    : "It begins at the time that you have set.",
            "ambience");
    }
    beat();
    return true;
}

static void show(void) {
    if (win) {
        win_state(win, 5);
        return;
    }
    win = win_open("Vectra Ambience", "ambience", 1000, 690, 0, frame, NULL);
    win->may_close = closing;
    app_hold(false);
    beat();
}

static bool named(const char *q, struct mix *m) {  // a mix of the user or a scene, also by a part of its name
    for (int part = 0; part < 2; part++) {
        for (int i = 0; i < nown; i++)
            if (part ? strcasestr(own[i].name, q) != NULL : !strcasecmp(own[i].name, q)) {
                *m = mix_copy(&own[i]);
                return true;
            }
        for (int i = 0; i < LEN(SCENES); i++) {
            struct mix k;
            if (!mix_parse(SCENES[i], &k)) continue;
            if (part ? strcasestr(k.name, q) != NULL : !strcasecmp(k.name, q)) {
                *m = k;
                return true;
            }
            mix_clear(&k);
        }
    }
    int k = kind_of(q);
    for (int i = 0; k < 0 && i < nnature; i++)
        if (!strcasecmp(nature[i].name, q)) k = i;
    if (k < 0) return false;
    *m = (struct mix){ .sky = -1, .n = 1 };
    snprintf(m->name, sizeof(m->name), "%s", nature[k].name);
    m->it[0] = (struct item){ .kind = k, .vol = 0.6f, .a = nature[k].da, .b = nature[k].db, .far = 0.15f };
    return true;
}

static void order(char *words) {  // from the command line, perhaps of a later start
    char *sv;
    bool open = false;
    for (char *l = strtok_r(words, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        struct mix m;
        if (!strcmp(l, "show")) open = true;
        else if (!strcmp(l, "stop")) {
            play(false);
            if (!win) app_quit(0);
        } else if (!strcmp(l, "pause")) play(!playing);
        else if (!strncmp(l, "for ", 4)) {
            C.stop = now_s() + atof(l + 4) * 60;
            C.work = 0;
            tell();
        } else if (!strncmp(l, "play ", 5) && named(l + 5, &m)) {
            set_mix(&m, true);
            mix_clear(&m);
        } else if (!strcmp(l, "play ")) play(true);
    }
    if (open) show();
    else if (!win) app_hold(true), beat();
}

static void from_desk(int what, int value) {
    if (what == MEDIA_PLAY) play(!playing);
    else if (what == MEDIA_NEXT) step_scene(1);
    else if (what == MEDIA_PREV) step_scene(-1);
    else if (what == MEDIA_VOLUME) volume = value / 100.0f, tell();
}

static const char USAGE[] =
    "usage: ambience [NAME]              open the window, and play a scene, a mix of yours or a sound\n"
    "       ambience --play [NAME]       the same without a window\n"
    "       ambience --for MINUTES …     … and stop after that time\n"
    "       ambience --pause | --stop\n"
    "       ambience --list              all names\n"
    "       ambience --render FILE SECONDS NAME   write it into a .wav or .flac file\n";

int app_ambience(int c, char **v) {
    char words[1024] = "";
    size_t n = 0;
    bool open = true;
    prefs_load();
    srand(time(NULL) ^ getpid());
    load();
    for (int i = 1; i < c; i++) {
        struct mix m;
        if (!strcmp(v[i], "--list")) {
            puts("Scenes");
            for (int j = 0; j < LEN(SCENES); j++) printf("  %.*s\n", (int)strcspn(SCENES[j], "|"), SCENES[j]);
            if (nown) puts("Yours");
            for (int j = 0; j < nown; j++) printf("  %s\n", own[j].name);
            puts("Sounds");
            for (int j = 0; j < nnature; j++) printf("  %-10s %s\n", nature[j].id, nature[j].name);
            return 0;
        }
        if (!strcmp(v[i], "--render")) {
            if (i + 3 >= c || atoi(v[i + 2]) < 1) return fputs(USAGE, stderr), 2;
            if (!named(v[i + 3], &m))
                return fprintf(stderr, "ambience: there is no “%s”. See: ambience --list\n", v[i + 3]), 1;
            if (render(&m, v[i + 1], atoi(v[i + 2]), NULL)) return 0;
            fprintf(stderr, "ambience: %s: %s\n", v[i + 1], strerror(errno));
            return 1;
        }
        if (!strcmp(v[i], "--stop") || !strcmp(v[i], "--pause"))
            n += snprintf(words + n, sizeof(words) - n, "%s\n", v[i] + 2), open = false;
        else if (!strcmp(v[i], "--for") && i + 1 < c) n += snprintf(words + n, sizeof(words) - n, "for %s\n", v[++i]);
        else if (!strcmp(v[i], "--play") && (i + 1 == c || v[i + 1][0] == '-'))
            n += snprintf(words + n, sizeof(words) - n, "play \n"), open = false;
        else if (v[i][0] == '-' && strcmp(v[i], "--play"))
            return fputs(USAGE, !strcmp(v[i], "--help") ? stdout : stderr), strcmp(v[i], "--help") ? 2 : 0;
        else {
            if (!strcmp(v[i], "--play")) open = false, i++;
            if (!named(v[i], &m)) return fprintf(stderr, "ambience: there is no “%s”. See: ambience --list\n", v[i]), 1;
            mix_clear(&m);
            n += snprintf(words + n, sizeof(words) - n, "play %s\n", v[i]);
        }
        n = MIN(n, sizeof(words) - 1);
    }
    if (open) snprintf(words + n, sizeof(words) - n, "show\n");
    app_connect("ambience");
    if (!app_alone("ambience", words, order)) return 0;
    if (!strcmp(words, "stop\n") || !strcmp(words, "pause\n")) return 0;  // nothing plays
    C.fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (C.fd >= 0) app_watch(C.fd, second, NULL);
    media_keys(from_desk);
    if (!headless && vx_pledge("stdio rpath wpath unix audio proc exec"))
        fprintf(stderr, "ambience: runs without a sandbox\n");
    sync_();
    tell();
    order(words);
    int r = app_run();
    win = NULL;
    save();
    if (E.run) {
        pthread_mutex_lock(&E.m);
        E.quit = true;
        pthread_cond_signal(&E.c);
        pthread_mutex_unlock(&E.m);
        aout_pause(&E.out, false);
        pthread_join(E.t, NULL);
        aout_flush(&E.out);
        aout_close(&E.out);
    }
    return r;
}
