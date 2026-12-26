// SPDX-License-Identifier: GPL-3.0-or-later
// The decoders for songs and films on the build machine, for tests/media.py:
//   sound FILE OUT.raw [SEEK] | tags FILE | film FILE | frame FILE SECONDS OUT.png | filmsound FILE OUT.raw [SEEK] |
//   write OUT.avi | stretch SPEED IN OUT.raw | fuzz SEED SECONDS FILES…
#include "../user/apps/media.h"
#include "../user/apps/pix.h"

static u32 rnd_ = 1;

static u32 rnd(u32 n) {
    rnd_ ^= rnd_ << 13;
    rnd_ ^= rnd_ >> 17;
    rnd_ ^= rnd_ << 5;
    return n ? rnd_ % n : 0;
}

static void put_raw(FILE *f, const float *b, int n) {
    for (int i = 0; i < n * 2; i++) {
        i16 v = (i16)lrintf(clampf(b[i], -1, 1) * 32767);
        fwrite(&v, 2, 1, f);
    }
}

static u64 sum(const struct image *m) {
    u64 h = 1469598103934665603ull;
    for (int i = 0; i < m->w * m->h; i += 7) h = (h ^ m->px[i]) * 1099511628211ull;
    return h;
}

static void whole(const char *p, bool say) {  // reads everything that is in a file, with jumps
    static float b[4096 * 2];
    struct tags t;
    struct image *c = NULL;
    if (tags_read(p, &t, &c) && say)
        printf("%s | %s | %s | %s | %d %d %d | %.3f | %s\n", t.title, t.artist, t.album, t.genre, t.track, t.disc,
            t.year, t.secs, c ? sfmt("%dx%d", c->w, c->h) : "-");
    image_free(c);
    if (say) return;
    struct track *k = track_open(p);
    if (k) {
        double end = now_s() + 0.4;
        for (int i = 0; i < 40; i++) track_read(k, b, 4096);
        for (int i = 0; i < 6 && now_s() < end; i++) {
            track_seek(k, track_secs(k) * rnd(1000) / 1000.0);
            for (int j = 0; j < 4; j++) track_read(k, b, 4096);
        }
        track_close(k);
    }
    char e[400];
    struct movie *m = movie_open(p, e, sizeof(e));
    if (m) {
        double end = now_s() + 0.6, at;
        for (int r = 0; r < 3; r++) {
            for (int i = 0; i < 12 && now_s() < end; i++) {
                struct packet q;
                if (!movie_next(m, &q)) break;
                packet_open(m, &q);
                image_free(q.im);
                free(q.d);
                movie_sound(m, b, 4096, &at);
            }
            double t = m->secs * rnd(1000) / 1000.0;
            if (!(t < 1e6)) t = 0;
            movie_seek(m, t, false);
            movie_seek(m, t, true);
        }
        movie_close(m);
    }
}

int main(int c, char **v) {
    static float b[4096 * 2];
    const char *w = c > 2 ? v[1] : "";
    char e[400] = "";
    headless = true;
    if (!strcmp(w, "sound")) {
        struct track *t = track_open(v[2]);
        if (!t) {
            puts("no");
            return 1;
        }
        if (c > 4) track_seek(t, atof(v[4]));
        FILE *f = fopen(v[3], "wb");
        int n, all = 0;
        while ((n = track_read(t, b, 1 + rnd(4096))) > 0) {
            put_raw(f, b, n);
            all += n;
        }
        fclose(f);
        printf("%s | %.4f | %d\n", track_info(t), track_secs(t), all);
        track_close(t);
        return 0;
    }
    if (!strcmp(w, "tags")) {
        for (int i = 2; i < c; i++) whole(v[i], true);
        return 0;
    }
    if (!strcmp(w, "film")) {
        struct movie *m = movie_open(v[2], e, sizeof(e));
        if (!m) {
            puts(e);
            return 1;
        }
        printf("%s | %.3f s | sound %d\n", m->what, m->secs, m->sound);
        struct packet p;
        int n = 0, same = 0;
        double last = 0;
        u64 old = 0;
        int kinds = 0;
        double t0 = now_s();
        while (movie_next(m, &p)) {
            packet_open(m, &p);
            if (p.same) same++;
            else {
                u64 h = sum(p.im);
                kinds += h != old;
                old = h;
            }
            last = p.at;
            n++;
            image_free(p.im);
        }
        printf("%d pictures, %d different, %d repeated, the last at %.3f\n", n, kinds, same, last);
        fprintf(stderr, "%.1f ms each\n", (now_s() - t0) * 1000 / MAX(n, 1));
        movie_close(m);
        return 0;
    }
    if (!strcmp(w, "frame")) {
        struct movie *m = movie_open(v[2], e, sizeof(e));
        if (!m) {
            puts(e);
            return 1;
        }
        double t = atof(v[3]);
        movie_seek(m, t, false);
        struct packet p;
        struct image *im = NULL;
        double at = -1;
        while (movie_next(m, &p) && (at < 0 || p.at <= t + 0.001)) {
            packet_open(m, &p);
            if (p.im) {
                image_free(im);
                im = p.im;
            }
            at = p.at;
        }
        printf("%.3f\n", at);
        if (im) image_save_png(im, v[4]);
        image_free(im);
        movie_close(m);
        return !im;
    }
    if (!strcmp(w, "filmsound")) {
        struct movie *m = movie_open(v[2], e, sizeof(e));
        if (!m) {
            puts(e);
            return 1;
        }
        if (c > 4) movie_seek(m, atof(v[4]), true);
        FILE *f = fopen(v[3], "wb");
        int n, all = 0;
        double at, first = -1;
        while ((n = movie_sound(m, b, 1 + rnd(4096), &at)) > 0) {
            if (first < 0) first = at;
            put_raw(f, b, n);
            all += n;
        }
        fclose(f);
        printf("%.4f | %d\n", first, all);
        movie_close(m);
        return 0;
    }
    if (!strcmp(w, "stretch")) {
        struct track *t = track_open(v[3]);
        static struct stretch s;
        static float o[65536 * 2];
        FILE *f = fopen(v[4], "wb");
        int n;
        while ((n = track_read(t, b, 2048)) > 0) {
            n = stretch_run(&s, b, n, atof(v[2]), o, 65536);
            put_raw(f, o, n);
        }
        fclose(f);
        track_close(t);
        return 0;
    }
    if (!strcmp(w, "write")) {
        struct avi *a = avi_create(v[2], 321, 201, 10, true);
        struct image *m = image_new(321, 201);
        struct canvas k = image_canvas(m, 1);
        int bad = 0;
        for (int i = 0; i < 50; i++) {
            clear(&k, hsv(i / 50.0f, 0.8f, 0.9f));
            fill(&k, R(i * 6, 40, 20, 100), 0xFFFFFFFF);
            size_t n;
            void *j = image_jpeg(m, 90, &n);
            bad |= avi_picture(a, j, i % 5 == 4 ? 0 : n);
            free(j);
            i16 s[4800];
            for (int q = 0; q < 4800; q++) s[q] = 12000 * sinf(2 * M_PI * 440 * (i * 4800 + q) / 48000.0f);
            bad |= avi_sound(a, s, 4800);
        }
        bad |= avi_close(a);
        return bad ? 1 : 0;
    }
    if (!strcmp(w, "fuzz")) {
        rnd_ = atoi(v[2]) * 2654435761u + 1;
        double end = now_s() + atof(v[3]);
        int n = 0;
        char p[64];
        snprintf(p, sizeof(p), "build/dev/media/fuzz_%d", getpid());
        for (; now_s() < end; n++) {
            size_t l;
            char *d = read_file(v[4 + rnd(c - 4)], &l);
            if (!d || l < 16) return 2;
            int k = 1 + rnd(12);
            for (int i = 0; i < k; i++) {
                size_t at = rnd(3) ? rnd(MIN(l, (size_t)2000)) : rnd(l);
                switch (rnd(4)) {
                case 0: d[at] ^= 1 << rnd(8); break;
                case 1: d[at] = rnd(2) ? 0xFF : 0; break;
                case 2: d[at] = rnd(256); break;
                case 3:
                    if (at + 8 < l) {
                        u32 x = rnd(3) ? rnd(~0u) : rnd(2) ? 0x7FFFFFFF : 0xFFFFFFFF;
                        memcpy(d + at, &x, 4);
                    }
                }
            }
            if (!rnd(4)) l = 16 + rnd(l - 16);
            write_file(p, d, l);
            free(d);
            whole(p, false);
        }
        unlink(p);
        printf("%d damaged files\n", n);
        return 0;
    }
    fprintf(stderr, "see the first lines of tests/media_host.c\n");
    return 2;
}
