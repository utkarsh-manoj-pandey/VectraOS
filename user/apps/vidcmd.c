// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Video Studio as a command: vidstudio --to KIND … FILES
#include "vid.h"

static double when(const char *s) {  // 75, 1:15, 0:01:15.5
    double t = 0;
    for (char *e;; s = e + 1) {
        t = t * 60 + strtod(s, &e);
        if (e == s) return -1;
        if (*e != ':') return *e ? -1 : t;
    }
}

static bool size_of(const char *s, int *w, int *h, const struct vproj *p) {  // 1280x720, 720p, 50%
    int a, b;
    char x;
    if (sscanf(s, "%d%c%d", &a, &x, &b) == 3 && (x == 'x' || x == 'X') && a >= 16 && b >= 16 && a <= 7680 && b <= 7680)
        return *w = a, *h = b, true;
    if (sscanf(s, "%d%c", &a, &x) == 2 && (x == 'p' || x == '%') && a > 0) {
        double k = x == '%' ? a / 100. : (double)a / MIN(p->w, p->h);
        *w = lrint(p->w * k), *h = lrint(p->h * k);
        return *w >= 16 && *h >= 16 && *w <= 7680 && *h <= 7680;
    }
    return false;
}

static int help(void) {
    printf("Vectra Video Studio cuts films, joins them and changes their size, speed, colours and kind.\n\n"
           "usage: vidstudio [FILE or PROJECT.vvs]        opens the window\n"
           "       vidstudio --to KIND [OPTIONS] FILE …   writes a new film; several files are put one after another\n"
           "       vidstudio --picture TIME FILE          saves the picture that is seen then\n"
           "       vidstudio --info FILE …\n\n"
           "KIND: mp4 mkv mov avi gif, or only the sound: m4a wav flac\n"
           "  --out FILE       where it goes; otherwise beside the first file\n"
           "  --from T         begins there: 75, 1:15 or 0:01:15.5\n"
           "  --until T        ends there\n"
           "  --size SIZE      1280x720, 720p or 50%%\n"
           "  --fps N          pictures in a second\n"
           "  --quality N      1 to 100, otherwise 75\n"
           "  --speed N        0.25 to 4: slower or faster, voices keep their pitch\n"
           "  --turn DIRECTION right, left or 180\n"
           "  --mirror         left becomes right\n"
           "  --look NAME      one of the looks of Vectra Image Studio, for example Vivid or \"Black and white\"\n"
           "  --fade SECONDS   crossfades between the files\n"
           "  --text TEXT      a line at the bottom\n"
           "  --music FILE     under the sound of the film\n"
           "  --mute           without the sound of the films\n"
           "  --volume N       in percent\n");
    return 0;
}

static int fail(const char *s) { return fprintf(stderr, "vidstudio: %s\n", s), 1; }
static volatile bool halt;
static void on_int(int s) { (void)s, halt = true; }

struct going {
    const struct vproj *p;
    const struct vhow *how;
    volatile float part;
    volatile int state;
    int r;
    char err[300];
};
static void *write_run(void *a) {
    struct going *g = a;
    g->r = vid_write(g->p, g->how, &g->part, &halt, g->err, sizeof(g->err)), g->state = 1;
    return NULL;
}

int vid_words(int argc, char **argv) {
    const char *to = NULL, *out = NULL, *size = NULL, *text = NULL, *look = NULL, *music = NULL, *turn = NULL,
               *pic = NULL, *from = NULL, *until = NULL;
    double fps = 0, speed = 1, fade = 0;
    int quality = 75, volume = 100, nf = 0, info = 0;
    bool mute = false, mirror = false, words = false;
    char **files = calloc(argc + 1, sizeof(*files)), err[400] = "";
    for (int i = 1; i < argc; i++) {
        char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        const struct {
            const char *name, **to;
        } S[] = { { "--to", &to }, { "--out", &out }, { "--size", &size }, { "--text", &text }, { "--look", &look },
            { "--music", &music }, { "--turn", &turn }, { "--picture", &pic }, { "--from", &from },
            { "--until", &until } };
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) return free(files), help();
        if (strncmp(a, "--", 2)) {
            files[nf++] = a;
            continue;
        }
        words = true;
        int k = 0;
        while (k < LEN(S) && strcmp(a, S[k].name)) k++;
        if (k < LEN(S)) {
            if (!v) return fail(sfmt("%s needs a value after it", a));
            *S[k].to = v, i++;
        } else if (!strcmp(a, "--mute")) mute = true;
        else if (!strcmp(a, "--mirror")) mirror = true;
        else if (!strcmp(a, "--info")) info = 1;
        else if (!strcmp(a, "--fps") || !strcmp(a, "--speed") || !strcmp(a, "--fade") || !strcmp(a, "--quality") ||
            !strcmp(a, "--volume")) {
            char *e;
            double x = v ? strtod(v, &e) : 0;
            if (!v || e == v || *e) return fail(sfmt("%s needs a number after it", a));
            i++;
            if (a[2] == 'f' && a[3] == 'p') fps = x;
            else if (a[2] == 's') speed = x;
            else if (a[2] == 'f') fade = x;
            else if (a[2] == 'q') quality = x;
            else volume = x;
        } else return fail(sfmt("“%s” is not known. vidstudio --help shows all words.", a));
    }
    if (!words) return free(files), -1;
    if (!nf) return fail("Which file? vidstudio --help shows how it is used.");
    if (info) {
        int bad = 0;
        for (int i = 0; i < nf; i++) {
            struct film_info x;
            if (!film_there()) return fail("The part of VectraOS that reads films is missing.");
            if (!film_info(files[i], &x)) printf("%s: %s\n", files[i], *x.err ? x.err : "It cannot be read."), bad = 1;
            else
                printf("%s: %d:%05.2f, %s%s%s\n", files[i], (int)x.secs / 60, fmod(x.secs, 60), x.what,
                    *x.title ? ", " : "", x.title);
        }
        return bad;
    }
    if (!to && !pic) return fail("--to KIND says what it shall become, for example --to mp4");
    static const char KINDS[] = "mp4 mkv mov avi gif m4a wav flac";
    if (to && !ext_in(sfmt("x.%s", to), KINDS)) return fail(sfmt("“%s” cannot be written. There are: %s", to, KINDS));
    if (speed < .25 || speed > 4) return fail("--speed goes from 0.25 to 4");
    struct vproj *p;
    if (nf == 1 && ext_in(files[0], "vvs")) {
        int lost = 0;
        if (!(p = vid_load(files[0], err, sizeof(err), &lost))) return fail(err);
        if (lost) return fail(sfmt("A file of this project is missing: %s", err));
    } else {
        p = vid_new();
        int preset = 0;
        if (look) {
            for (int i = 1; i < ST_PRESETS; i++)
                if (!strcasecmp(look, ST_PRESET[i])) preset = i;
            if (!preset && strcasecmp(look, ST_PRESET[0])) {
                fprintf(stderr, "vidstudio: There is no look “%s”. There are:", look);
                for (int i = 1; i < ST_PRESETS; i++) fprintf(stderr, "%s %s", i > 1 ? "," : "", ST_PRESET[i]);
                return fputc('\n', stderr), 1;
            }
        }
        int first = -1;
        double at = 0;
        for (int i = 0; i < nf; i++) {
            int m = vid_media(files[i], err, sizeof(err));
            if (m < 0) return fail(err);
            if (VM[m]->kind == VM_SOUND) {  // sounds one after another
                vid_add(p,
                    (struct vitem){ .id = vid_id(),
                        .kind = VI_SOUND,
                        .src = m,
                        .at = at,
                        .len = VM[m]->secs / speed,
                        .volume = 1,
                        .speed = speed }),
                    at += VM[m]->secs / speed;
                continue;
            }
            struct vclip c = vid_clip(m);
            c.speed = speed, c.mute = mute, c.fx = mirror, c.trans = fade > 0 ? VT_FADE : 0,
            c.tlen = fade > 0 ? fade : 1, c.look.preset = preset, c.look.amount = 1;
            if (turn) c.turn = !strcmp(turn, "right") ? 1 : !strcmp(turn, "180") ? 2 : !strcmp(turn, "left") ? 3 : 0;
            if (turn && !c.turn) return fail("--turn needs right, left or 180");
            if (first < 0) {
                first = m, p->w = c.turn & 1 ? VM[m]->h : VM[m]->w, p->h = c.turn & 1 ? VM[m]->w : VM[m]->h;
                if (MAX(p->w, p->h) > 7680) p->h = p->h * 7680L / MAX(p->w, p->h), p->w = MIN(p->w, 7680);
                p->w = MAX(16, p->w & ~1), p->h = MAX(16, p->h & ~1);
                double f = VM[m]->fps > 0 ? VM[m]->fps : 30;
                if (fabs(f - round(f)) < .005) p->num = CLAMP(lrint(f), 1, 120), p->den = 1;
                else p->num = lrint(f * 1001), p->den = 1001;
            }
            vid_put(p, p->nc, c);
        }
        if (first < 0 && to && !ext_in(sfmt("x.%s", to), "m4a wav flac"))
            return fail("There are no pictures in these files, only sound: --to m4a, wav or flac");
        if (text) {
            struct vitem t = { .id = vid_id(),
                .kind = VI_TITLE,
                .src = -1,
                .len = vid_end(p),
                .size = 62,
                .col = 0xFFFFFF,
                .shadow = true,
                .x = .5f,
                .y = .9f,
                .w = .5f,
                .alpha = 1,
                .font = F_BOLD,
                .align = A_CENTER,
                .volume = 1,
                .speed = 1 };
            snprintf(t.text, sizeof(t.text), "%s", text), vid_add(p, t);
        }
        if (music) {
            int m = vid_media(music, err, sizeof(err));
            if (m < 0) return fail(err);
            if (!VM[m]->sound) return fail(sfmt("“%s” has no sound", music));
            for (double t = 0, end = vid_end(p); t < end - .05 && VM[m]->secs > .1; t += VM[m]->secs)
                vid_add(p,
                    (struct vitem){ .id = vid_id(),
                        .kind = VI_SOUND,
                        .src = m,
                        .at = t,
                        .len = MIN(VM[m]->secs, end - t),
                        .volume = .6f,
                        .speed = 1,
                        .fade_out = t + VM[m]->secs >= end ? 1.5f : 0 });
        }
        p->volume = CLAMP(volume, 0, 400) / 100.f;
    }
    double T[2] = { 0, 0 };
    const char *const W[] = { from, until };
    for (int i = 0; i < 2; i++)
        if (W[i] && (T[i] = when(W[i])) < 0) return fail(sfmt("“%s” is no time. Write 75, 1:15 or 0:01:15.5", W[i]));
    char dir[PATH_MAX], stem[256];
    const char *slash = strrchr(files[0], '/'), *name = base_name(files[0]), *dot = strrchr(name, '.');
    snprintf(dir, sizeof(dir), "%.*s", slash ? (int)MAX(1, slash - files[0]) : 1, slash ? files[0] : ".");
    snprintf(stem, sizeof(stem), "%.*s", dot && dot > name ? (int)(dot - name) : 200, name);
    if (pic) {
        double t = when(pic);
        if (t < 0) return fail(sfmt("“%s” is no time. Write 75, 1:15 or 0:01:15.5", pic));
        struct vpool *q = vpool_new();
        int w = p->w, h = p->h;
        if (size && !size_of(size, &w, &h, p)) return fail(sfmt("“%s” is no size. Write 1280x720, 720p or 50%%", size));
        struct image *m = vid_frame(p, q, MIN(t, MAX(0, vid_end(p) - .001)), w, h, false);
        vpool_free(q);
        char f[PATH_MAX];
        snprintf(f, sizeof(f), "%s", out ? out : free_name(dir, sfmt("%s.png", stem)));
        int k = po_kind(f);
        if (k < 0) return fail(sfmt("%s: this kind of picture cannot be written", f));
        struct pixout *x = m
            ? po_open(f, k, w, h, &(struct pohow){ .quality = quality > 0 ? MAX(quality, 1) : 88 }, err, sizeof(err))
            : NULL;
        if (!x) return fail(err);
        bool good = true;
        for (int i = 0; good && i < po_passes(x); i++) good = po_rows(x, m->px, h, w);
        if (!po_close(x, true, err, sizeof(err))) return fail(err);
        printf("%s\n", f);
        return 0;
    }
    struct vhow how = { .quality = CLAMP(quality, 1, 100), .sound = true, .from = T[0], .to = T[1] };
    snprintf(how.kind, sizeof(how.kind), "%s", to);
    if (!strcmp(to, "gif") && !size && p->w > 640) how.w = 640, how.h = MAX(16, (int)(640L * p->h / p->w));
    if (!strcmp(to, "gif") && !fps && p->num > 15 * p->den) fps = 15;
    if (size && !size_of(size, &how.w, &how.h, p))
        return fail(sfmt("“%s” is no size. Write 1280x720, 720p or 50%%", size));
    if (fps) {
        if (fps < 1 || fps > 120) return fail("--fps goes from 1 to 120");
        if (fabs(fps - round(fps)) < .001) how.num = lrint(fps), how.den = 1;
        else how.num = lrint(fps * 1001), how.den = 1001;
    }
    if (how.to && how.to <= how.from) return fail("--until must be later than --from");
    snprintf(how.path, sizeof(how.path), "%s", out ? out : free_name(dir, sfmt("%s.%s", stem, to)));
    for (int i = 0; i < nf; i++) {
        struct stat a, b;
        if (!stat(files[i], &a) && !stat(how.path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev)
            return fail("The new film cannot take the place of a file it is made of");
    }
    signal(SIGINT, on_int);
    struct going g = { .p = p, .how = &how };
    pthread_t t;
    if (pthread_create(&t, NULL, write_run, &g)) write_run(&g);
    else {
        bool tty = isatty(1);
        for (int last = -1; !g.state; usleep(100000)) {
            int k = g.part * 100;
            if (tty && k != last) printf("\r%3d %%  %s ", k, base_name(how.path)), fflush(stdout), last = k;
        }
        pthread_join(t, NULL);
        if (tty) printf("\r\033[K");
    }
    if (g.r) return fail(g.err);
    printf("%s\n", how.path);
    vid_unref(p), free(files);
    return 0;
}
