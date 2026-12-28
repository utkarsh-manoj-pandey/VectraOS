// SPDX-License-Identifier: GPL-3.0-or-later
// Music: everything in the folder Music by song, album and artist, playlists as .m3u files, and a queue. One thread
// plays; it is told the next song in advance, so that there is no gap between two songs.
#include "media.h"
#include "pix.h"
#include <sys/socket.h>
#include <sys/un.h>

struct song {
    char *path, *title, *artist, *album, *genre;
    int track, disc, year;
    float secs;
    long mtime, size;
    struct song *next;
};

struct album {
    char *name, *artist;
    int year, first, n;
};

struct plist {
    char *path, *name;
    struct song **s;
    int n, cap;
};

static struct win *win;
static char root[PATH_MAX], query[200];
static struct song *tab[4096];
static struct song **all;
static int nall;
static struct song **by_album;
static struct album *albums;
static int nalbums;
static struct song **by_artist;
static struct album *artists;
static int nartists;
static struct plist *lists;
static int nlists;
static bool scanned;
// the queue; q0: its order before it was mixed; repeat: 1 all, 2 one song
static struct song **q, **q0;
static int nq, at = -1;
static int shuffle, repeat_;
static float volume = 0.8f;
static bool silent_dev;

// ---- the thread that plays ----------------------------------------------------------------------
static struct {
    pthread_mutex_t m;
    pthread_cond_t c;
    char want[PATH_MAX], next[PATH_MAX];
    bool fresh, has_next, play, quit, open;
    double seek, secs, pos;
    char info[96];
    int ev[2];
    pthread_t t;
} E = { .m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER, .seek = -1 };

static struct aout out = { .fd = -1 };
static float spec[1 << 15];
static u32 spec_at;

static void tell(char c) {
    if (write(E.ev[1], &c, 1) < 0) return;
}

static void *player(void *a) {
    (void)a;
    struct track *t = NULL;
    static float b[1024 * 2];
    static i16 s[1024 * 2];
    for (;;) {
        pthread_mutex_lock(&E.m);
        while (!E.quit && !E.fresh && E.seek < 0 && !(E.play && t)) pthread_cond_wait(&E.c, &E.m);
        if (E.quit) {
            pthread_mutex_unlock(&E.m);
            track_close(t);
            return NULL;
        }
        if (E.fresh) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s", E.want);
            E.fresh = false;
            E.seek = MAX(E.seek, -1);
            pthread_mutex_unlock(&E.m);
            track_close(t);
            aout_flush(&out);
            t = track_open(p);
            pthread_mutex_lock(&E.m);
            E.open = t != NULL;
            E.pos = 0;
            E.secs = t ? track_secs(t) : 0;
            snprintf(E.info, sizeof(E.info), "%s", t ? track_info(t) : "");
            bool f = E.fresh;
            pthread_mutex_unlock(&E.m);
            if (!t && !f) tell('x');
            continue;
        }
        if (E.seek >= 0) {
            double k = E.seek;
            E.seek = -1;
            if (t) E.pos = k;
            pthread_mutex_unlock(&E.m);
            if (t) {
                track_seek(t, k);
                aout_flush(&out);
            }
            continue;
        }
        pthread_mutex_unlock(&E.m);
        int n = track_read(t, b, 1024);
        if (!n) {
            char p[PATH_MAX];
            pthread_mutex_lock(&E.m);
            bool go = E.has_next && !E.fresh;
            if (go) {
                snprintf(p, sizeof(p), "%s", E.next);
                E.has_next = false;
            } else if (!E.fresh) {
                E.play = false;
                E.pos = E.secs;
            }
            bool f = E.fresh;
            pthread_mutex_unlock(&E.m);
            if (f) continue;
            track_close(t);
            t = go ? track_open(p) : NULL;
            pthread_mutex_lock(&E.m);
            if (go) {
                E.pos = 0;
                E.secs = t ? track_secs(t) : 0;
                snprintf(E.info, sizeof(E.info), "%s", t ? track_info(t) : "");
            }
            E.open = t != NULL;
            pthread_mutex_unlock(&E.m);
            tell(go ? t ? 'n' : 'y' : 'e');
            continue;
        }
        for (int i = 0; i < n; i++) spec[(spec_at + i) & (LEN(spec) - 1)] = (b[i * 2] + b[i * 2 + 1]) / 2;
        __atomic_store_n(&spec_at, spec_at + n, __ATOMIC_RELEASE);
        for (int i = 0; i < n * 2; i++) s[i] = (i16)(clampf(b[i], -1, 1) * 32767);
        if (out.fd >= 0) aout_write(&out, s, n);
        else usleep(n * 1000000l / RATE);
        pthread_mutex_lock(&E.m);
        if (!E.fresh && E.seek < 0) E.pos += n / (double)RATE;
        pthread_mutex_unlock(&E.m);
    }
}

static double position(void) {
    pthread_mutex_lock(&E.m);
    double p = E.seek >= 0 ? E.seek : MAX(0, E.pos - (E.play ? aout_delay(&out) : 0));
    pthread_mutex_unlock(&E.m);
    return p;
}

static int next_at(void) {
    return at < 0 || !nq ? -1 : repeat_ == 2 ? at : at + 1 < nq ? at + 1 : repeat_ == 1 ? 0 : -1;
}

static void plan(void) {
    int n = next_at();
    pthread_mutex_lock(&E.m);
    E.has_next = n >= 0;
    if (n >= 0) snprintf(E.next, sizeof(E.next), "%s", q[n]->path);
    pthread_mutex_unlock(&E.m);
}

static void set_play(bool on) {
    pthread_mutex_lock(&E.m);
    E.play = on;
    pthread_cond_signal(&E.c);
    pthread_mutex_unlock(&E.m);
    aout_pause(&out, !on);
    if (win) win_redraw(win);
}

static void play_at(int i) {
    if (i < 0 || i >= nq) return;
    at = i;
    pthread_mutex_lock(&E.m);
    snprintf(E.want, sizeof(E.want), "%s", q[i]->path);
    E.fresh = E.play = true;
    E.seek = -1;
    E.pos = 0;
    E.secs = q[i]->secs;
    pthread_cond_signal(&E.c);
    pthread_mutex_unlock(&E.m);
    aout_flush(&out);
    aout_pause(&out, false);
    win_title(win, sfmt("%s - %s", q[i]->title, *q[i]->artist ? q[i]->artist : "Music"));
    plan();
    win_redraw(win);
}

static void seek(double t) {
    pthread_mutex_lock(&E.m);
    if (E.open) {
        E.seek = clampf(t, 0, MAX(0, E.secs - 0.1));
        pthread_cond_signal(&E.c);
    }
    pthread_mutex_unlock(&E.m);
    aout_flush(&out);
}

static void toggle_play(void) {
    if (at < 0) {
        if (nq) play_at(0);
        return;
    }
    pthread_mutex_lock(&E.m);
    bool over = !E.open && !E.fresh, on = E.play;
    pthread_mutex_unlock(&E.m);
    if (over) play_at(at);
    else set_play(!on);
}

static void step(int d) {
    if (!nq) return;
    if (d < 0 && position() > 3) {
        seek(0);
        return;
    }
    int n = at + d;
    if (n >= nq) n = repeat_ == 1 ? 0 : -1;
    else if (n < 0) n = repeat_ == 1 ? nq - 1 : 0;
    if (n >= 0) play_at(n);
    else {
        set_play(false);
        seek(0);
    }
}

// ---- the queue ----------------------------------------------------------------------------------
static void mix_up(void) {  // everything but the song that plays, which comes first
    if (nq < 2) return;
    if (at > 0) {
        struct song *t = q[0];
        q[0] = q[at];
        q[at] = t;
    }
    for (int i = nq - 1; i > 1; i--) {
        int j = 1 + random() % i;
        struct song *t = q[i];
        q[i] = q[j];
        q[j] = t;
    }
    if (at >= 0) at = 0;
}

static void set_shuffle(bool on) {
    shuffle = on;
    if (on) {
        memcpy(q0, q, nq * sizeof(*q));
        mix_up();
    } else if (nq) {
        struct song *s = at >= 0 ? q[at] : NULL;
        memcpy(q, q0, nq * sizeof(*q));
        if (s)
            for (at = 0; at < nq - 1 && q[at] != s;) at++;
    }
    plan();
}

static void q_room(int n) {
    q = realloc(q, (n + 1) * sizeof(*q));
    q0 = realloc(q0, (n + 1) * sizeof(*q0));
}

static void play_list(struct song **s, int n, int first, bool mixed) {
    if (!n) return;
    q_room(n);
    memmove(q, s, n * sizeof(*q));
    memcpy(q0, q, n * sizeof(*q));
    nq = n;
    if (mixed) shuffle = 1;
    at = first < 0 ? shuffle ? (int)(random() % n) : 0 : first;
    if (shuffle) mix_up();
    play_at(at);
}

static void q_add(struct song **s, int n, bool next) {
    q_room(nq + n);
    int p = next && at >= 0 ? at + 1 : nq;
    memmove(q + p + n, q + p, (nq - p) * sizeof(*q));
    memcpy(q + p, s, n * sizeof(*q));
    memcpy(q0 + nq, s, n * sizeof(*q));
    nq += n;
    plan();
    if (at < 0) play_at(0);
    say(n == 1 ? sfmt("“%s” is in the queue", s[0]->title) : sfmt("%d songs are in the queue", n), false);
}

static void q_drop(int i) {
    struct song *s = q[i];
    memmove(q + i, q + i + 1, (nq - i - 1) * sizeof(*q));
    for (int k = 0; k < nq; k++)
        if (q0[k] == s) {
            memmove(q0 + k, q0 + k + 1, (nq - k - 1) * sizeof(*q));
            break;
        }
    nq--;
    if (i < at) at--;
    else if (i == at) {
        if (nq) play_at(MIN(at, nq - 1));
        else {
            at = -1;
            set_play(false);
            aout_flush(&out);
            pthread_mutex_lock(&E.m);
            E.open = false;
            pthread_mutex_unlock(&E.m);
            win_title(win, "Music");
        }
    }
    plan();
}

static void events(int fd, void *d) {
    (void)d;
    char b[64];
    int n = read(fd, b, sizeof(b));
    for (int i = 0; i < n; i++) {
        if (b[i] == 'n' || b[i] == 'y') {
            int k = next_at();
            if (k >= 0) {
                at = k;
                win_title(win, sfmt("%s - %s", q[at]->title, *q[at]->artist ? q[at]->artist : "Music"));
                plan();
            }
        }
        if ((b[i] == 'x' || b[i] == 'y') && at >= 0) {
            say(sfmt("“%s” cannot be played.", base_name(q[at]->path)), true);
            static double last;
            double t = now_s();
            static int row;
            row = t - last < 2 ? row + 1 : 0;
            last = t;
            if (row < 20 && at + 1 < nq) play_at(at + 1);
            else set_play(false);
        }
        if (b[i] == 'e') set_play(false);
    }
    if (win) win_redraw(win);
}

// ---- the library --------------------------------------------------------------------------------
static u32 hash_(const char *s) {
    u32 h = 2166136261u;
    while (*s) h = (h ^ (u8)*s++) * 16777619u;
    return h;
}

static struct song *find_song(const char *p) {
    for (struct song *s = tab[hash_(p) % LEN(tab)]; s; s = s->next)
        if (!strcmp(s->path, p)) return s;
    return NULL;
}

static char *clean(const char *s) {
    char *r = strdup(s);
    for (char *p = r; *p; p++)
        if ((u8)*p < 32) *p = ' ';
    return r;
}

// what the file says about itself; the name of the file has to do otherwise: "03 Artist - Title.mp3"
static void fill_song(struct song *s) {
    struct tags t;
    tags_read(s->path, &t, NULL);
    if (!*t.title) {
        char n[256];
        snprintf(n, sizeof(n), "%s", base_name(s->path));
        char *e = strrchr(n, '.');
        if (e) *e = 0;
        char *p = n;
        int k = strspn(p, "0123456789");
        if (k && k < 4 && strspn(p + k, " .-_")) {
            if (!t.track) t.track = atoi(p);
            p += k;
            p += strspn(p, " .-_");
        }
        char *m = strstr(p, " - ");
        if (m && !*t.artist) {
            *m = 0;
            snprintf(t.artist, sizeof(t.artist), "%s", p);
            p = m + 3;
        }
        snprintf(t.title, sizeof(t.title), "%s", *p ? p : n);
    }
    s->title = clean(t.title);
    s->artist = clean(t.artist);
    s->album = clean(t.album);
    s->genre = clean(t.genre);
    s->track = t.track;
    s->disc = t.disc;
    s->year = t.year;
    s->secs = t.secs;
}

static struct song *intern(struct song *f) {  // songs live as long as the program: the queue points to them
    struct song *s = find_song(f->path);
    if (s) {
        if (f->title && (s->mtime != f->mtime || s->size != f->size)) {
            s->title = f->title;
            s->artist = f->artist;
            s->album = f->album;
            s->genre = f->genre;
            s->track = f->track;
            s->disc = f->disc;
            s->year = f->year;
            s->secs = f->secs;
            s->mtime = f->mtime;
            s->size = f->size;
        }
        return s;
    }
    u32 h = hash_(f->path) % LEN(tab);
    f->next = tab[h];
    return tab[h] = f;
}

static struct song *get_song(const char *p) {
    struct stat st;
    struct song *s = find_song(p);
    if (s) return s;
    if (stat(p, &st) || !S_ISREG(st.st_mode)) return NULL;
    s = calloc(1, sizeof(*s));
    s->path = strdup(p);
    s->mtime = st.st_mtime;
    s->size = st.st_size;
    fill_song(s);
    return intern(s);
}

static struct {
    struct song **s;
    int n, cap;
    char **m3u;
    int nm, capm;
    bool changed;
} S_;

static struct task scan_task;
static void cache_name(char *b, size_t n) { snprintf(b, n, "%s/.cache/aura/music", home_dir()); }

static void walk(struct task *t, const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) && !t->stop;) {
        if (*e->d_name == '.') continue;
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p)) continue;
        struct stat st;
        if (stat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 12) walk(t, p, depth + 1);
            continue;
        }
        if (ext_in(p, "m3u m3u8")) {
            if (S_.nm == S_.capm) S_.m3u = realloc(S_.m3u, (S_.capm = S_.capm * 2 + 16) * sizeof(char *));
            S_.m3u[S_.nm++] = strdup(p);
        } else if (ext_in(p, SONG_EXTS)) {
            if (S_.n == S_.cap) S_.s = realloc(S_.s, (S_.cap = S_.cap * 2 + 256) * sizeof(*S_.s));
            struct song *s = calloc(1, sizeof(*s));
            s->path = strdup(p);
            s->mtime = st.st_mtime;
            s->size = st.st_size;
            S_.s[S_.n++] = s;
        }
    }
    closedir(d);
}

static int path_cmp(const void *a, const void *b) {
    return strcmp((*(struct song *const *)a)->path, (*(struct song *const *)b)->path);
}

static void scan(struct task *t) {
    // what was found out the last time, a line per song
    S_.n = S_.nm = 0;
    S_.changed = false;
    walk(t, root, 0);
    if (S_.n) qsort(S_.s, S_.n, sizeof(*S_.s), path_cmp);
    char c[PATH_MAX];
    cache_name(c, sizeof(c));
    char *b = read_file(c, NULL);
    int known = 0;
    for (char *l = b, *nl; l && *l; l = nl ? nl + 1 : NULL) {
        nl = strchr(l, '\n');
        if (nl) *nl = 0;
        char *f[11], *p = l;
        int n = 0;
        while (n < 11 && p) f[n++] = strsep(&p, "\t");
        if (n < 11) continue;
        struct song k = { .path = f[0] }, *kp = &k, **r = bsearch(&kp, S_.s, S_.n, sizeof(*S_.s), path_cmp);
        if (!r || (*r)->title || (*r)->mtime != atol(f[1]) || (*r)->size != atol(f[2])) continue;
        struct song *s = *r;
        s->title = strdup(f[3]);
        s->artist = strdup(f[4]);
        s->album = strdup(f[5]);
        s->genre = strdup(f[6]);
        s->track = atoi(f[7]);
        s->disc = atoi(f[8]);
        s->year = atoi(f[9]);
        s->secs = atof(f[10]);
        known++;
    }
    free(b);
    for (int i = 0; i < S_.n && !t->stop; i++)
        if (!S_.s[i]->title) {
            fill_song(S_.s[i]);
            S_.changed = true;
            t->progress = (float)i / S_.n;
            task_wake(t);
        }
    if (t->stop) {
        for (int i = 0; i < S_.n; i++)
            if (!S_.s[i]->title) {
                S_.n = i;
                break;
            }
        return;
    }
    if (S_.changed || known != S_.n) {
        char d[PATH_MAX], tmp[PATH_MAX + 8];
        snprintf(d, sizeof(d), "%s/.cache/aura", home_dir());
        mkdirs(d);
        snprintf(tmp, sizeof(tmp), "%s.new", c);
        FILE *f = fopen(tmp, "we");
        if (f) {
            for (int i = 0; i < S_.n; i++) {
                struct song *s = S_.s[i];
                if (!strpbrk(s->path, "\t\n"))
                    fprintf(f, "%s\t%ld\t%ld\t%s\t%s\t%s\t%s\t%d\t%d\t%d\t%.2f\n", s->path, s->mtime, s->size, s->title,
                        s->artist, s->album, s->genre, s->track, s->disc, s->year, s->secs);
            }
            if (!fclose(f)) rename(tmp, c);
        }
    }
}

static const char *no_the(const char *s) { return !strncasecmp(s, "the ", 4) && s[4] ? s + 4 : s; }

static int folder_cmp(const struct song *a, const struct song *b) {
    const char *x = strrchr(a->path, '/'), *y = strrchr(b->path, '/');
    int n = x - a->path, m = y - b->path, c = strncmp(a->path, b->path, MIN(n, m));
    return c ? c : n - m;
}

static int track_cmp(const struct song *a, const struct song *b) {
    int c = a->disc - b->disc;
    return c ? c : (c = a->track - b->track) ? c : strverscmp(a->path, b->path);
}

#define PAIR                                                                        \
    const struct song *a = *(struct song *const *)x, *b = *(struct song *const *)y; \
    int c

static int cmp_title(const void *x, const void *y) {
    PAIR = strcasecmp(no_the(a->title), no_the(b->title));
    return c ? c : path_cmp(x, y);
}

static int cmp_album(const void *x, const void *y) {
    PAIR = strcasecmp(no_the(a->album), no_the(b->album));
    if (!c && strcasecmp(a->artist, b->artist)) c = folder_cmp(a, b);
    return c ? c : track_cmp(a, b);
}

static int cmp_artist(const void *x, const void *y) {
    PAIR = strcasecmp(no_the(a->artist), no_the(b->artist));
    return c ? c : (c = a->year - b->year) ? c : cmp_album(x, y);
}

static int cmp_secs(const void *x, const void *y) {
    PAIR = a->secs > b->secs ? 1 : a->secs < b->secs ? -1 : 0;
    return c ? c : cmp_title(x, y);
}

static bool same_album(const struct song *a, const struct song *b) {
    return !strcasecmp(a->album, b->album) && (!strcasecmp(a->artist, b->artist) || !folder_cmp(a, b));
}

static struct album *group(struct song **s, int n, bool art, int *out_n) {
    struct album *r = NULL;
    int k = 0, cap = 0;
    for (int i = 0; i < n;) {
        int j = i + 1;
        bool one = true;
        while (j < n &&
            (art ? !strcasecmp(s[j]->artist, s[i]->artist) : same_album(s[j], s[i]) || same_album(s[j], s[j - 1]))) {
            one &= !strcasecmp(s[j]->artist, s[i]->artist);
            j++;
        }
        if (*(art ? s[i]->artist : s[i]->album) || art) {
            if (k == cap) r = realloc(r, (cap = cap * 2 + 64) * sizeof(*r));
            r[k++] = (struct album){ art ? s[i]->artist : s[i]->album, one ? s[i]->artist : "Several artists",
                s[i]->year, i, j - i };
        }
        i = j;
    }
    *out_n = k;
    return r;
}

static void read_list(struct plist *l) {
    l->n = 0;
    char *b = read_file(l->path, NULL), dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", l->path);
    *strrchr(dir, '/') = 0;
    for (char *p = b, *nl; p && *p; p = nl ? nl + 1 : NULL) {
        nl = strchr(p, '\n');
        if (nl) *nl = 0;
        p[strcspn(p, "\r")] = 0;
        if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
        if (!*p || *p == '#') continue;
        char f[PATH_MAX * 2], r[PATH_MAX];
        if (*p == '/') snprintf(f, sizeof(f), "%s", p);
        else snprintf(f, sizeof(f), "%s/%s", dir, p);
        if (!realpath(f, r) || !ext_in(r, SONG_EXTS)) continue;
        struct song *s = get_song(r);
        if (!s) continue;
        if (l->n == l->cap) l->s = realloc(l->s, (l->cap = l->cap * 2 + 32) * sizeof(*l->s));
        l->s[l->n++] = s;
    }
    free(b);
}

static void write_list(struct plist *l) {  // with paths that still fit when the folder Music is copied
    char tmp[PATH_MAX + 8], dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", l->path);
    *strrchr(dir, '/') = 0;
    mkdirs(dir);
    snprintf(tmp, sizeof(tmp), "%s.new", l->path);
    FILE *f = fopen(tmp, "we");
    if (f) {
        fputs("#EXTM3U\n", f);
        for (int i = 0; i < l->n; i++) {
            struct song *s = l->s[i];
            fprintf(f, "#EXTINF:%d,%s%s%s\n", (int)(s->secs + 0.5f), s->artist, *s->artist ? " - " : "", s->title);
            int k = 0;
            while (dir[k] && dir[k] == s->path[k]) k++;
            if (dir[k] || s->path[k] != '/')
                while (k && dir[k - 1] != '/') k--;
            int up = 0;
            if (dir[k]) {
                up = 1;
                for (char *c = dir + k; *c; c++) up += *c == '/';
            }
            if (strncmp(s->path, root, strlen(root)) || strncmp(dir, root, strlen(root))) fprintf(f, "%s\n", s->path);
            else {
                for (int j = 0; j < up; j++) fputs("../", f);
                fprintf(f, "%s\n", s->path + k + (s->path[k] == '/'));
            }
        }
    }
    if (!f || fclose(f) || rename(tmp, l->path))
        say(sfmt("The playlist could not be saved: %s", strerror(errno)), true);
}

static int list_cmp(const void *a, const void *b) {
    return strcasecmp(((const struct plist *)a)->name, ((const struct plist *)b)->name);
}

enum { V_SONGS, V_ALBUMS, V_ARTISTS, V_QUEUE, V_NOW, V_LIST, V_ALBUM, V_ARTIST };
static int view, back, arg;
static char arg_name[256], arg_artist[256];
static struct song **L;
static int nL, sel = -1, sort_;
static bool stale = true, down;
static struct scroll sc, side;

static void add_list(const char *p) {
    lists = realloc(lists, (nlists + 1) * sizeof(*lists));
    struct plist *l = &lists[nlists++];
    *l = (struct plist){ .path = strdup(p), .name = strdup(base_name(p)) };
    char *e = strrchr(l->name, '.');
    if (e) *e = 0;
}

static void scan_done(struct task *t) {
    (void)t;
    free(all);
    free(by_album);
    free(by_artist);
    free(albums);
    free(artists);
    nall = S_.n;
    all = malloc((nall + 1) * sizeof(*all));
    for (int i = 0; i < nall; i++) all[i] = intern(S_.s[i]);
    by_album = malloc((nall + 1) * sizeof(*all));
    by_artist = malloc((nall + 1) * sizeof(*all));
    memcpy(by_album, all, nall * sizeof(*all));
    memcpy(by_artist, all, nall * sizeof(*all));
    qsort(all, nall, sizeof(*all), cmp_title);
    qsort(by_album, nall, sizeof(*all), cmp_album);
    qsort(by_artist, nall, sizeof(*all), cmp_artist);
    albums = group(by_album, nall, false, &nalbums);
    artists = group(by_artist, nall, true, &nartists);
    char *was = view == V_LIST && arg < nlists ? strdup(lists[arg].path) : NULL;
    for (int i = 0; i < nlists; i++) {
        free(lists[i].path);
        free(lists[i].name);
        free(lists[i].s);
    }
    nlists = 0;
    for (int i = 0; i < S_.nm; i++) {
        add_list(S_.m3u[i]);
        free(S_.m3u[i]);
    }
    if (nlists) qsort(lists, nlists, sizeof(*lists), list_cmp);
    for (int i = 0; i < nlists; i++) {
        read_list(&lists[i]);
        if (was && !strcmp(was, lists[i].path)) arg = i;
    }
    if (view == V_LIST && arg >= nlists) view = V_SONGS;
    free(was);
    scanned = stale = true;
    if (win) win_redraw(win);
}

static void rescan(void) {
    if (!scan_task.state) task_start(&scan_task, scan, scan_done, NULL);
}

// ---- covers: found and scaled by a thread, the last ones are kept -------------------------------
// st: 1 wanted, 2 there (im may be NULL)
enum { NCOV = 48, COV = 320 };

static struct cov {
    char *key;
    struct image *im;
    int st;
    u32 used;
} C[NCOV];

static u32 cov_tick;
static pthread_mutex_t cm = PTHREAD_MUTEX_INITIALIZER;
static struct task cov_task;

static struct image *cover_of(const char *path) {
    struct tags t;
    struct image *m = NULL;
    tags_read(path, &t, &m);
    if (!m) {
        char d[PATH_MAX];
        snprintf(d, sizeof(d), "%s", path);
        *strrchr(d, '/') = 0;
        DIR *q_ = opendir(d);
        char best[PATH_MAX] = "";
        for (struct dirent *e; q_ && (e = readdir(q_));)
            if (ext_in(e->d_name, "jpg jpeg png")) {
                bool good = !strncasecmp(e->d_name, "cover", 5) || !strncasecmp(e->d_name, "folder", 6) ||
                    !strncasecmp(e->d_name, "front", 5) || !strncasecmp(e->d_name, "album", 5);
                if (good) snprintf(best, sizeof(best), "%.3000s/%s", d, e->d_name);
            }
        if (q_) closedir(q_);
        if (*best) m = image_load_fit(best, 800, 800);
    }
    if (m) {
        int s = MIN(m->w, m->h);
        struct image *k = pix_crop(m, (m->w - s) / 2, (m->h - s) / 2, s, s);
        image_free(m);
        m = k;
        if (m && s > COV) {
            k = image_scaled(m, COV, COV);
            image_free(m);
            m = k;
        }
    }
    return m;
}

static void cov_work(struct task *t) {
    for (;;) {
        pthread_mutex_lock(&cm);
        int k = -1;
        for (int i = 0; i < NCOV; i++)
            if (C[i].st == 1 && (k < 0 || C[i].used > C[k].used)) k = i;
        char *p = k >= 0 ? strdup(C[k].key) : NULL;
        pthread_mutex_unlock(&cm);
        if (!p || t->stop) {
            free(p);
            return;
        }
        struct image *m = cover_of(p);
        pthread_mutex_lock(&cm);
        if (C[k].key && !strcmp(C[k].key, p)) {
            C[k].im = m;
            C[k].st = 2;
        } else image_free(m);
        pthread_mutex_unlock(&cm);
        free(p);
        task_wake(t);
    }
}

static void cov_done(struct task *t) {
    (void)t;
    if (win) win_redraw(win);
}

static struct image *cover(const struct song *s) {
    int k = -1, old = 0;
    struct image *m = NULL;
    pthread_mutex_lock(&cm);
    for (int i = 0; i < NCOV; i++) {
        if (C[i].key && !strcmp(C[i].key, s->path)) {
            k = i;
            break;
        }
        if (C[i].used < C[old].used) old = i;
    }
    if (k >= 0) {
        C[k].used = cov_tick;
        m = C[k].st == 2 ? C[k].im : NULL;
    } else if (C[old].used + 1 < cov_tick || !C[old].key) {
        free(C[old].key);
        image_free(C[old].im);
        C[old] = (struct cov){ strdup(s->path), NULL, 1, cov_tick };
        k = old;
    }
    bool todo = k >= 0 && C[k].st == 1;
    pthread_mutex_unlock(&cm);
    if (todo && !cov_task.state) task_start(&cov_task, cov_work, cov_done, NULL);
    return m;
}

static void draw_cover(struct ui *u, struct rect r, const struct song *s, float rad) {
    struct image *m = s ? cover(s) : NULL;
    if (m) {
        draw_image(u->c, m, r, rad, 1);
        return;
    }
    u32 h = hash_(s ? *s->album ? s->album : s->title : "x");
    float a = (h % 1000) / 1000.f;
    round_grad(u->c, r, rad, hsv(a, 0.45f, 0.72f), hsv(a + 0.08f, 0.6f, 0.42f));
    float k = MIN(r.w * 0.42f, 90);
    icon(u->c, "music", center(r, k, k), 0xC0FFFFFF);
}

// ---- the window ---------------------------------------------------------------------------------
static struct {
    struct song **s;
    int n;
} to_add;

static bool adding, naming;
static char new_name[200];
static int ren = -1, gone = -1;
static const struct song *about;

static const char *tm(double t) {
    int s = (int)(t + 0.5);
    return s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : sfmt("%d:%02d", s / 60, s % 60);
}

static bool hit_(const char *a) { return strcasestr(a, query) != NULL; }

static void go(int v, int a) {
    if (v == V_ALBUM || v == V_ARTIST) {
        if (view < V_ALBUM) back = view;
    }
    view = v;
    arg = a;
    if (v == V_ALBUM) {
        snprintf(arg_name, sizeof(arg_name), "%s", albums[a].name);
        snprintf(arg_artist, sizeof(arg_artist), "%s", albums[a].artist);
    }
    if (v == V_ARTIST) snprintf(arg_name, sizeof(arg_name), "%s", artists[a].name);
    stale = true;
    sel = -1;
    sc = (struct scroll){ 0 };
    if (v < V_LIST) *query = 0;
}

static void rows(void) {
    if (!stale) return;
    stale = false;
    struct song **s = all;
    int n = nall;
    L = realloc(L, (MAX(nall, nq) + 1) * sizeof(*L));
    if (view == V_QUEUE) s = q, n = nq;
    else if (view == V_LIST && arg < nlists) {
        s = lists[arg].s;
        n = lists[arg].n;
        L = realloc(L, (n + 1) * sizeof(*L));
    } else if (view == V_ALBUM || view == V_ARTIST) {
        struct album *g = view == V_ALBUM ? albums : artists;
        int k = view == V_ALBUM ? nalbums : nartists, i = 0;
        while (i < k && !(!strcmp(g[i].name, arg_name) && (view == V_ARTIST || !strcmp(g[i].artist, arg_artist)))) i++;
        if (i == k) {
            n = 0;
        } else {
            arg = i;
            s = (view == V_ALBUM ? by_album : by_artist) + g[i].first;
            n = g[i].n;
        }
    }
    nL = 0;
    for (int i = 0; i < n; i++)
        if (view == V_QUEUE || !*query || hit_(s[i]->title) || hit_(s[i]->artist) || hit_(s[i]->album)) L[nL++] = s[i];
    if (view == V_SONGS && nL) {
        qsort(L, nL, sizeof(*L), sort_ == 1 ? cmp_artist : sort_ == 2 ? cmp_album : sort_ == 3 ? cmp_secs : cmp_title);
        if (down)
            for (int i = 0; i < nL / 2; i++) {
                struct song *t = L[i];
                L[i] = L[nL - 1 - i];
                L[nL - 1 - i] = t;
            }
    }
}

static struct plist *own_list(void) { return view == V_LIST && arg < nlists ? &lists[arg] : NULL; }

static void add_to(struct song **s, int n) {
    free(to_add.s);
    to_add.s = malloc(n * sizeof(*s));
    memcpy(to_add.s, s, n * sizeof(*s));
    to_add.n = n;
    if (nlists) adding = true;
    else {
        naming = true;
        *new_name = 0;
    }
}

static void list_append(struct plist *l) {
    for (int i = 0; i < to_add.n; i++) {
        if (l->n == l->cap) l->s = realloc(l->s, (l->cap = l->cap * 2 + 32) * sizeof(*l->s));
        l->s[l->n++] = to_add.s[i];
    }
    write_list(l);
    stale = true;
    say(sfmt("Added to “%s”", l->name), false);
    to_add.n = 0;
}

static void bars(struct ui *u, struct rect r, int n, color col) {  // what is heard right now, low notes on the left
    static float v[64];
    static double last;
    if (u->t - last > 0.015) {
        last = u->t;
        enum { N = 2048 };
        static float re[N], im[N];
        u32 e = __atomic_load_n(&spec_at, __ATOMIC_ACQUIRE) - (u32)(aout_delay(&out) * RATE);
        for (int i = 0; i < N; i++) {
            int j = 0;
            for (int b = 0; b < 11; b++) j |= (i >> b & 1) << (10 - b);
            re[j] = spec[(e - N + i) & (LEN(spec) - 1)] * (0.5f - 0.5f * cosf(6.2831853f * i / N));
            im[j] = 0;
        }
        for (int m = 2; m <= N; m *= 2)
            for (int k = 0; k < m / 2; k++) {
                float c = cosf(-6.2831853f * k / m), s = sinf(-6.2831853f * k / m);
                for (int i = k; i < N; i += m) {
                    int j = i + m / 2;
                    float x = re[j] * c - im[j] * s, y = re[j] * s + im[j] * c;
                    re[j] = re[i] - x;
                    im[j] = im[i] - y;
                    re[i] += x;
                    im[i] += y;
                }
            }
        bool on = E.play && E.open;
        for (int i = 0; i < n; i++) {
            float f0 = 40 * powf(16000 / 40.f, (float)i / n), f1 = 40 * powf(16000 / 40.f, (i + 1.f) / n);
            int a = MAX(1, (int)(f0 * N / RATE)), b = MAX(a + 1, (int)(f1 * N / RATE));
            float p = 0;
            for (int k = a; k < b && k < N / 2; k++) p = MAX(p, re[k] * re[k] + im[k] * im[k]);
            float d = on ? clampf((10 * log10f(p / (N * N / 16.f) + 1e-9f) + 62 + i * 14.f / n) / 58, 0, 1) : 0;
            v[i] = d > v[i] ? v[i] + (d - v[i]) * 0.6f : MAX(d, v[i] - 0.035f);
        }
    }
    float w = r.w / n;
    for (int i = 0; i < n; i++) {
        float h = MAX(3, r.h * v[i]);
        round_fill(u->c, R(r.x + i * w + w * 0.15f, r.y + r.h - h, w * 0.7f, h), MIN(3, w * 0.3f),
            mix(col, 0xFFFFFFFF, v[i] * 0.35f));
    }
}

static bool ib(struct ui *u, struct rect r, const char *ic, const char *tip, bool on) {
    bool c = icon_button(u, r, ic, tip, on ? B_ON : 0);
    return c;
}

static void bottom(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line);
    struct song *s = at >= 0 && at < nq ? q[at] : NULL;
    bool wide = r.w > 640;
    float side_ = wide ? MIN(r.w * 0.28f, 280) : 0;
    struct rect a = inset2(cut_left(&r, wide ? side_ : 64), 12, 12),
                b = wide ? inset2(cut_right(&r, side_), 14, 12) : cut_right(&r, 10);
    if (s) {
        struct rect c = R(a.x, a.y, 48, 48);
        draw_cover(u, c, s, 7);
        int h = ui_hit(u, ui_id(u, "now", 0, 0), c);
        if (h & H_HOVER) u->cursor = CUR_HAND;
        tooltip(u, c, "Show large");
        if (h & H_CLICK) {
            static int was;
            if (view == V_NOW) go(was < V_NOW ? was : 0, 0);
            else {
                was = view;
                go(V_NOW, 0);
            }
        }
        if (wide) {
            struct rect t = R(a.x + 58, a.y + 5, a.w - 58, 18);
            text_in(u->c, t, A_LEFT, F_MED, T.fs, s->title, T.text);
            t.y += 19;
            text_in(u->c, t, A_LEFT, F_REG, T.fs - 1, s->artist, T.dim);
        }
    }
    pthread_mutex_lock(&E.m);
    bool on = E.play;
    double secs = E.secs;
    pthread_mutex_unlock(&E.m);
    double p = position();
    struct rect k = R(r.x + r.w / 2 - 110, r.y + 8, 220, 36);
    bool any = s || nL;
    if (ib(u, R(k.x, k.y + 2, 32, 32), "shuffle", "Mixed order (S)", shuffle)) set_shuffle(!shuffle);
    if (icon_button(u, R(k.x + 46, k.y + 2, 32, 32), "prev", "Previous", any ? 0 : B_OFF)) step(-1);
    struct rect m = R(k.x + 92, k.y, 36, 36);
    int h = ui_hit(u, ui_id(u, "play", 0, 0), m);
    disc(u->c, m.x + 18, m.y + 18, 18,
        any ? h & H_DOWN      ? mix(T.accent, 0xFF000000, 0.15f)
                : h & H_HOVER ? mix(T.accent, 0xFFFFFFFF, 0.12f)
                              : T.accent
            : T.line);
    icon(u->c, on ? "pause" : "play", center(m, 18, 18), T.on_accent);
    tooltip(u, m, on ? "Pause (Space)" : "Play (Space)");
    if (h & H_CLICK) {
        if (at < 0 && !nq && nL) play_list(L, nL, sel, false);
        else toggle_play();
    }
    if (icon_button(u, R(k.x + 142, k.y + 2, 32, 32), "next", "Next", any ? 0 : B_OFF)) step(1);
    {
        struct rect x = R(k.x + 188, k.y + 2, 32, 32);
        if (ib(u, x, "repeat",
                repeat_ == 2  ? "This song again and again (R)"
                    : repeat_ ? "Everything again and again (R)"
                              : "Repeat (R)",
                repeat_)) {
            repeat_ = (repeat_ + 1) % 3;
            plan();
        }
        if (repeat_ == 2) {
            disc(u->c, x.x + 25, x.y + 8, 6.5f, T.accent);
            text_in(u->c, R(x.x + 18, x.y + 1, 14, 14), A_CENTER, F_BOLD, 9, "1", T.on_accent);
        }
    }
    static float drag = -1;
    struct rect z = R(r.x + 52, r.y + 48, r.w - 104, 18);
    text_in(u->c, R(r.x, z.y, 46, 18), A_RIGHT, F_REG, 11, tm(floor(drag >= 0 ? drag * secs : p)), T.dim);
    text_in(u->c, R(z.x + z.w + 6, z.y, 46, 18), A_LEFT, F_REG, 11, tm(secs), T.dim);
    int g = ui_hit(u, ptr_id(u, &drag), z);
    float f = drag >= 0 ? drag : secs > 0 ? clampf(p / secs, 0, 1) : 0;
    round_fill(u->c, R(z.x, z.y + 7, z.w, 4), 2, T.line);
    if (s) round_fill(u->c, R(z.x, z.y + 7, z.w * f, 4), 2, T.accent);
    if (s && (g & (H_HOVER | H_DOWN))) disc(u->c, z.x + z.w * f, z.y + 9, 7, T.accent);
    if (s && g & H_DOWN) drag = clampf((u->mx - z.x) / z.w, 0, 1);
    else if (drag >= 0) {
        seek(drag * secs);
        drag = -1;
    }
    if (wide) {
        struct rect v = R(b.x + b.w - 110, b.y + 12, 110, 24);
        static float was;
        if (icon_button(u, R(v.x - 36, v.y - 4, 32, 32),
                volume <= 0         ? "volume-mute"
                    : volume > 0.5f ? "volume"
                                    : "volume-low",
                "Sound off (M)", 0) ||
            ui_key(u, 0, 'M')) {
            if (volume > 0) {
                was = volume;
                volume = 0;
            } else volume = was > 0 ? was : 0.8f;
            aout_volume(&out, volume);
        }
        if (slider(u, v, &volume, 0, 1)) aout_volume(&out, volume);
    }
}

static bool place(struct ui *u, struct rect *l, const char *ic, const char *name, bool on, bool small, int n) {
    struct rect r = cut_top(l, 34);
    cut_top(l, 2);
    int h = list_row(u, r, name, on);
    icon(u->c, ic, R(r.x + (small ? r.w / 2 - 9 : 10), r.y + 8, 18, 18), on ? T.accent : T.dim);
    if (small) tooltip(u, r, name);
    else {
        text_in(u->c, R(r.x + 38, r.y, r.w - 72, 34), A_LEFT, on ? F_MED : F_REG, T.fs, name, T.text);
        if (n) text_in(u->c, R(r.x, r.y, r.w - 10, 34), A_RIGHT, F_REG, T.fs - 2, sfmt("%d", n), T.faint);
    }
    return h & H_CLICK;
}

static void songs(struct ui *u, struct rect r) {
    bool wide = r.w > 560, album_col = wide && view != V_ALBUM, num = view == V_ALBUM;
    float rh = wide ? 36 : 48, cw = r.w - 24, tw = 58, aw = wide ? (cw - tw - 40) * (album_col ? 0.27f : 0.36f) : 0,
          bw = album_col ? aw : 0, nw = cw - tw - 40 - aw - bw;
    struct rect hd = cut_top(&r, 30);
    if (wide) {
        static const char *const H[] = { "Title", "Artist", "Album", "Length" };
        float x[] = { hd.x + 52, hd.x + 52 + nw, hd.x + 52 + nw + aw, hd.x + 12 + cw - tw }, w[] = { nw, aw, bw, tw };
        for (int i = 0; i < 4; i++) {
            if (w[i] <= 0) continue;
            struct rect c = R(x[i], hd.y, w[i], 30);
            int h = view == V_SONGS ? ui_hit(u, ui_id(u, H[i], 0, 0), c) : 0;
            if (h & H_CLICK) {
                if (sort_ == i) down = !down;
                else sort_ = i, down = false;
                stale = true;
                u->again = true;
            }
            bool on = view == V_SONGS && sort_ == i;
            text_in(u->c, c, A_LEFT, on ? F_MED : F_REG, T.fs - 1.5f, H[i], on || h & H_HOVER ? T.text : T.dim);
            if (on)
                icon(u->c, down ? "chevron-down" : "chevron-up",
                    R(c.x + text_w(F_MED, T.fs - 1.5f, H[i]) + 4, c.y + 9, 12, 12), T.dim);
        }
        fill(u->c, R(hd.x, hd.y + 29, hd.w, 1 / u->c->s), T.line);
    }
    static int menu_at;
    struct rect c = scroll_begin(u, r, &sc);
    int from = MAX(0, (int)(sc.y / rh) - 1), to = MIN(nL, (int)((sc.y + r.h) / rh) + 2);
    for (int i = from; i < to; i++) {
        struct song *s = L[i];
        struct rect k = R(c.x + 8, c.y + i * rh + 1, c.w - 20, rh - 2);
        bool now = view == V_QUEUE ? i == at : at >= 0 && at < nq && q[at] == s;
        int h = list_row(u, k, (void *)(size_t)(i * 8 + 1), i == sel);
        if (h & (H_PRESS | H_RCLICK)) sel = i;
        if (h & H_RCLICK) {
            menu_at = i;
            menu_open(u, "song");
        }
        if (h & H_DBL) {
            if (view == V_QUEUE) play_at(i);
            else play_list(L, nL, i, false);
        }
        struct rect n = R(k.x + 4, k.y, 34, k.h);
        if (now) icon(u->c, E.play ? "volume" : "pause", center(n, 16, 16), T.accent);
        else if (h & H_HOVER) icon(u->c, "play", center(n, 14, 14), T.dim);
        else text_in(u->c, n, A_CENTER, F_REG, T.fs - 1.5f, sfmt("%d", num && s->track ? s->track : i + 1), T.faint);
        if (now || h & H_HOVER)
            if (h & H_CLICK && inside(n, u->mx, u->my)) {
                if (now) toggle_play();
                else if (view == V_QUEUE) play_at(i);
                else play_list(L, nL, i, false);
            }
        color tc = now ? T.accent : T.text;
        text_in(u->c, R(k.x + 44, k.y + (wide ? 0 : 5), (wide ? nw : cw - tw - 50) - 10, wide ? k.h : 18), A_LEFT,
            now ? F_MED : F_REG, T.fs, s->title, tc);
        if (wide) {
            text_in(u->c, R(k.x + 44 + nw, k.y, aw - 10, k.h), A_LEFT, F_REG, T.fs, s->artist, T.dim);
            if (bw > 0) text_in(u->c, R(k.x + 44 + nw + aw, k.y, bw - 10, k.h), A_LEFT, F_REG, T.fs, s->album, T.dim);
        } else text_in(u->c, R(k.x + 44, k.y + 24, cw - tw - 60, 16), A_LEFT, F_REG, T.fs - 1.5f, s->artist, T.dim);
        text_in(
            u->c, R(k.x + k.w - tw - 6, k.y, tw, k.h), A_RIGHT, F_REG, T.fs - 1, s->secs > 0 ? tm(s->secs) : "", T.dim);
    }
    scroll_end(u, r, &sc, nL * rh + 8);
    struct plist *pl = own_list();
    bool edit = (pl && !*query) || view == V_QUEUE;
    int m = menu(u, "song",
        edit
            ? "play:Play\tEnter|arrow-right:Play next|list:Add to the queue|plus:Add to a playlist…|-|arrow-up:Move up\tAlt+Up|arrow-down:Move down\tAlt+Down|close:Take out of the list\tDel|-|info:About this song"
            : "play:Play\tEnter|arrow-right:Play next|list:Add to the queue|plus:Add to a playlist…|-|disk:Go to the album|user:Go to the artist|-|info:About this song");
    if (m >= 0 && menu_at < nL) {
        struct song *s = L[menu_at];
        if (m == 0) {
            if (view == V_QUEUE) play_at(menu_at);
            else play_list(L, nL, menu_at, false);
        } else if (m == 1) q_add(&s, 1, true), stale = true;
        else if (m == 2) q_add(&s, 1, false), stale = true;
        else if (m == 3) add_to(&s, 1);
        else if (m == (edit ? 9 : 8)) about = s;
        else if (!edit && m == 5) {
            for (int i = 0; i < nalbums; i++)
                for (int j = 0; j < albums[i].n; j++)
                    if (by_album[albums[i].first + j] == s) {
                        go(V_ALBUM, i);
                        return;
                    }
            say("This song does not say to which album it belongs.", false);
        } else if (!edit && m == 6) {
            for (int i = 0; i < nartists; i++)
                if (!strcasecmp(artists[i].name, s->artist)) {
                    go(V_ARTIST, i);
                    return;
                }
        }
    }
    int mv = 0;
    bool del = false;
    if (edit && m == 5) mv = -1, sel = menu_at;
    if (edit && m == 6) mv = 1, sel = menu_at;
    if (edit && m == 7) del = true, sel = menu_at;
    if (edit && !u->was_typing) {
        if (ui_key(u, M_ALT, KEY_UP)) mv = -1;
        if (ui_key(u, M_ALT, KEY_DOWN)) mv = 1;
        if (ui_key(u, 0, KEY_DELETE)) del = true;
    }
    if (sel >= 0 && sel < nL && (mv || del)) {
        if (view == V_QUEUE) {
            if (del) q_drop(sel);
            else if (sel + mv >= 0 && sel + mv < nq) {
                struct song *t = q[sel];
                q[sel] = q[sel + mv];
                q[sel + mv] = t;
                at = at == sel ? sel + mv : at == sel + mv ? sel : at;
                if (!shuffle) memcpy(q0, q, nq * sizeof(*q));
                sel += mv;
                plan();
            }
        } else if (del) {
            memmove(pl->s + sel, pl->s + sel + 1, (pl->n - sel - 1) * sizeof(*pl->s));
            pl->n--;
            write_list(pl);
        } else if (sel + mv >= 0 && sel + mv < pl->n) {
            struct song *t = pl->s[sel];
            pl->s[sel] = pl->s[sel + mv];
            pl->s[sel + mv] = t;
            sel += mv;
            write_list(pl);
        }
        stale = true;
        u->again = true;
    }
    if (!mv) {
        int d = ui_key(u, 0, KEY_DOWN) - ui_key(u, 0, KEY_UP) +
            (int)(r.h / rh - 1) * (ui_key(u, 0, KEY_PGDN) - ui_key(u, 0, KEY_PGUP));
        if (d && nL) {
            sel = CLAMP(sel + d, 0, nL - 1);
            float y = sel * rh;
            if (y < sc.to) sc.to = y;
            else if (y + rh > sc.to + r.h) sc.to = y + rh - r.h;
        }
    }
    if (sel >= 0 && sel < nL && !adding && !naming && ui_key(u, 0, KEY_ENTER)) {
        if (view == V_QUEUE) play_at(sel);
        else play_list(L, nL, sel, false);
    }
    if (sel >= nL) sel = nL - 1;
}

// above the songs of an album, an artist or a playlist
static void head(
    struct ui *u, struct rect *r, const char *title, const char *sub, const struct song *cov, bool round_) {
    struct rect h = cut_top(r, 128);
    h = inset2(h, 16, 14);
    if (view >= V_ALBUM) {
        struct rect b = cut_left(&h, 34);
        if (icon_button(u, R(b.x - 4, b.y, 30, 30), "arrow-left", "Back (Alt+Left)", 0) || ui_key(u, M_ALT, KEY_LEFT) ||
            ui_key(u, 0, KEY_BACKSPACE)) {
            go(back, 0);
            u->again = true;
            return;
        }
    }
    struct rect c = cut_left(&h, 100);
    draw_cover(u, c, cov, round_ ? 50 : 10);
    cut_left(&h, 18);
    text_in(u->c, R(h.x, h.y + 6, h.w, 26), A_LEFT, F_BOLD, 20, title, T.text);
    text_in(u->c, R(h.x, h.y + 34, h.w, 18), A_LEFT, F_REG, T.fs, sub, T.dim);
    struct rect b = R(h.x, h.y + 64, h.w, 34);
    int off = nL ? 0 : B_OFF;
    if (button(u, cut_left(&b, 84), "play|Play", B_PRIMARY | off)) play_list(L, nL, 0, false);
    cut_left(&b, 8);
    if (button(u, cut_left(&b, 90), "shuffle|Mixed", off)) play_list(L, nL, -1, true);
    cut_left(&b, 8);
    if (icon_button(u, cut_left(&b, 34), "list", "Add to the queue", off)) q_add(L, nL, false);
    cut_left(&b, 4);
    if (view != V_LIST) {
        if (icon_button(u, cut_left(&b, 34), "plus", "Add to a playlist", off)) add_to(L, nL);
    } else {
        if (icon_button(u, cut_left(&b, 34), "edit", "Rename", 0)) {
            ren = arg;
            snprintf(new_name, sizeof(new_name), "%s", lists[arg].name);
        }
        cut_left(&b, 4);
        if (icon_button(u, cut_left(&b, 34), "trash", "Delete the playlist", 0)) gone = arg;
    }
}

static void grid(struct ui *u, struct rect r, bool art) {
    struct album *g = art ? artists : albums;
    int n = art ? nartists : nalbums, k = 0, cols = MAX(2, (int)((r.w - 20) / 168));
    float w = (r.w - 28) / cols, h = w + 34;
    struct rect c = scroll_begin(u, r, &sc);
    int todo = -1;
    for (int i = 0; i < n; i++) {
        if (*query && !hit_(g[i].name) && (art || !hit_(g[i].artist))) continue;
        struct rect a = R(c.x + 10 + k % cols * w, c.y + 6 + k / cols * h, w, h);
        k++;
        if (a.y > r.y + r.h || a.y + a.h < r.y) continue;
        struct rect p = R(a.x + 8, a.y + 8, w - 16, w - 16);
        int f = ui_hit(u, ptr_id(u, &g[i]), a);
        if (f & (H_HOVER | H_DOWN)) round_fill(u->c, inset(a, 1), 12, T.hover);
        struct song *s = (art ? by_artist : by_album)[g[i].first];
        draw_cover(u, p, s, art ? p.w / 2 : 9);
        text_in(u->c, R(p.x + 2, p.y + p.h + 6, p.w - 4, 17), art ? A_CENTER : A_LEFT, F_MED, T.fs,
            *g[i].name ? g[i].name : "Unknown artist", T.text);
        text_in(u->c, R(p.x + 2, p.y + p.h + 22, p.w - 4, 15), art ? A_CENTER : A_LEFT, F_REG, T.fs - 1.5f,
            art ? g[i].n == 1 ? "1 song" : sfmt("%d songs", g[i].n) : g[i].artist, T.dim);
        if (f & H_HOVER) {
            struct rect b = R(p.x + p.w - 44, p.y + p.h - 44, 36, 36);
            int e = ui_hit(u, ui_id(u, "gp", i, 0), b);
            disc(u->c, b.x + 18, b.y + 18, 18, T.accent);
            icon(u->c, "play", center(b, 17, 17), T.on_accent);
            if (e & H_CLICK) {
                play_list((art ? by_artist : by_album) + g[i].first, g[i].n, 0, false);
                f = 0;
            }
        }
        if (f & H_CLICK) todo = i;
    }
    scroll_end(u, r, &sc, (k + cols - 1) / cols * h + 14);
    if (!k)
        empty_state(u, r, art ? "user" : "disk",
            *query    ? "Nothing found"
                : art ? "No artists"
                      : "No albums",
            *query ? "Try another word." : "The songs do not say to which album they belong.");
    if (todo >= 0) {
        go(art ? V_ARTIST : V_ALBUM, todo);
        u->again = true;
    }
}

static void now(struct ui *u, struct rect r) {
    struct song *s = at >= 0 && at < nq ? q[at] : NULL;
    if (!s) {
        empty_state(u, r, "music", "Nothing is playing", "Choose a song first.");
        return;
    }
    if (ui_key(u, 0, KEY_ESC)) {
        go(V_SONGS, 0);
        return;
    }
    float k = MIN(r.w * 0.5f, r.h - 220);
    k = clampf(k, 80, 340);
    bool tall = r.h > 330;
    struct rect c = R(r.x + (r.w - k) / 2, r.y + 22, k, k);
    shadow(u->c, c, 14, 30, 10, alpha(0xFF000000, 0.35f));
    draw_cover(u, c, s, 14);
    float y = c.y + k + 18;
    text_in(u->c, R(r.x + 20, y, r.w - 40, 28), A_CENTER, F_BOLD, 21, s->title, T.text);
    text_in(u->c, R(r.x + 20, y + 30, r.w - 40, 20), A_CENTER, F_REG, T.fs + 1,
        *s->album ? sfmt("%s, %s", s->artist, s->album) : s->artist, T.dim);
    if (tall) {
        char i[96];
        pthread_mutex_lock(&E.m);
        snprintf(i, sizeof(i), "%s", E.info);
        pthread_mutex_unlock(&E.m);
        text_in(u->c, R(r.x + 20, y + 52, r.w - 40, 16), A_CENTER, F_REG, T.fs - 2, i, T.faint);
    }
    float top = y + 74;
    if (r.y + r.h - top > 24) {
        bars(
            u, R(r.x + r.w / 2 - MIN(r.w * 0.45f, 280), top, MIN(r.w * 0.9f, 560), r.y + r.h - top - 14), 48, T.accent);
        if (E.play) ui_wake(u, 0.033);
    }
}

static void tell_desk(void) {  // for the panel and the media keys
    pthread_mutex_lock(&E.m);
    bool on = E.play;
    pthread_mutex_unlock(&E.m);
    struct song *k = at >= 0 && at < nq ? q[at] : NULL;
    media_state(!k ? 0 : on ? 1 : 2, k ? k->title : "", k ? k->artist : "", (int)(volume * 100 + 0.5f), nq > 1);
}

static void from_desk(int what, int value) {
    if (what == MEDIA_PLAY) toggle_play();
    else if (what == MEDIA_NEXT) step(1);
    else if (what == MEDIA_PREV) step(-1);
    else if (what == MEDIA_VOLUME) {
        volume = clampf(value / 100.0f, 0, 1);
        aout_volume(&out, volume);
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    cov_tick++;
    if (u->dropped) {
        struct song *s = get_song(u->dropped);
        if (s) q_add(&s, 1, true), step(at >= 0 && nq > 1);
        else say("This is not music.", true);
        stale = true;
    }
    struct rect bar, r = header_bar(u, 42, &bar);
    bool small = u->w < 700;
    struct rect foot = cut_bottom(&r, 76), s = cut_left(&r, small ? 52 : 190);
    if (stale) rows();
    {
        struct rect a = center(bar, MIN(bar.w - 60, 320), 30);
        if (view != V_NOW && view != V_QUEUE) {
            if (textbox(u, a, query, sizeof(query), "Search in your music", ui_key(u, M_CTRL, 'F') ? E_FOCUS : 0) ==
                1) {
                stale = true;
                sel = -1;
                sc.to = 0;
                u->again = true;
            }
        }
        if (u->was_typing && *query && ui_key(u, 0, KEY_ESC)) {
            *query = 0;
            stale = true;
            u->again = true;
        }
    }
    fill(u->c, s, T.side);
    fill(u->c, R(s.x + s.w, s.y, 1 / u->c->s, s.h), T.line);
    struct rect l = inset2(s, 8, 10);
    if (place(u, &l, "music", "Songs", view == V_SONGS, small, nall)) go(V_SONGS, 0);
    if (place(u, &l, "disk", "Albums", view == V_ALBUMS || view == V_ALBUM, small, nalbums)) go(V_ALBUMS, 0);
    if (place(u, &l, "user", "Artists", view == V_ARTISTS || view == V_ARTIST, small, nartists)) go(V_ARTISTS, 0);
    if (place(u, &l, "list", "Queue", view == V_QUEUE, small, nq)) go(V_QUEUE, 0);
    cut_top(&l, 10);
    {
        struct rect h = cut_top(&l, 26);
        if (!small) caption(u, R(h.x + 10, h.y, h.w - 40, 26), "Playlists", A_LEFT);
        if (icon_button(u, small ? center(h, 28, 26) : cut_right(&h, 28), "plus", "New playlist", B_SMALL)) {
            to_add.n = 0;
            naming = true;
            *new_name = 0;
        }
    }
    struct rect sl = l;
    l = scroll_begin(u, sl, &side);
    l.h = 1e6f;
    int open_ = -1;
    for (int i = 0; i < nlists; i++)
        if (place(u, &l, "note", lists[i].name, view == V_LIST && arg == i, small, lists[i].n)) open_ = i;
    scroll_end(u, sl, &side, nlists * 36);
    if (open_ >= 0) go(V_LIST, open_);
    if (stale) rows();
    if (silent_dev) {
        struct rect w = cut_top(&r, 32);
        fill(u->c, w, alpha(T.warn, 0.18f));
        text_in(u->c, w, A_CENTER, F_REG, T.fs, "There is no sound device, so nothing can be heard.", T.text);
    }
    if (!scanned && view != V_NOW && view != V_QUEUE) {
        struct rect c = center(r, 300, 80);
        spinner(u, center(cut_top(&c, 40), 32, 32));
        text_in(u->c, c, A_CENTER, F_REG, T.fs, "Looking through your music…", T.dim);
        if (scan_task.progress > 0) progress(u, R(c.x, c.y + 34, c.w, 4), scan_task.progress);
    } else if (view == V_NOW) now(u, r);
    else if (!nall && view < V_QUEUE)
        empty_state(
            u, r, "music", "No music yet", "Put songs into the folder Music (MP3, FLAC or WAV), or drop them here.");
    else if (view == V_ALBUMS || view == V_ARTISTS) grid(u, r, view == V_ARTISTS);
    else {
        double t = 0;
        for (int i = 0; i < nL; i++) t += L[i]->secs;
        const char *sum = sfmt("%d song%s, %s", nL, nL == 1 ? "" : "s",
            t >= 3600 ? sfmt("%d h %d min", (int)(t / 3600), (int)(t / 60) % 60) : sfmt("%d min", (int)(t / 60 + 0.5)));
        int v = view;
        if (view == V_ALBUM && nL)
            head(u, &r, arg_name, sfmt("%s%s, %s", arg_artist, L[0]->year ? sfmt(", %d", L[0]->year) : "", sum), L[0],
                false);
        else if (view == V_ARTIST) head(u, &r, *arg_name ? arg_name : "Unknown artist", sum, nL ? L[0] : NULL, true);
        else if (view == V_LIST && arg < nlists) head(u, &r, lists[arg].name, sum, nL ? L[0] : NULL, false);
        if (v == view) {
            if (nL) songs(u, r);
            else
                empty_state(u, r, view == V_QUEUE ? "list" : "search",
                    view == V_QUEUE ? "The queue is empty"
                        : *query    ? "Nothing found"
                                    : "This playlist is empty",
                    view == V_QUEUE ? "What you play next appears here."
                        : *query    ? "Try another word."
                                    : "Right-click a song and choose “Add to a playlist”.");
        }
    }
    bottom(u, foot);
    if (adding) {
        struct rect m = modal(
                        u, 340, MIN(400, 130 + nlists * 40), to_add.n == 1 ? "Add the song to" : "Add the songs to"),
                    f = cut_bottom(&m, 34);
        static struct scroll as;
        cut_bottom(&m, 8);
        struct rect c = scroll_begin(u, m, &as);
        for (int i = 0; i < nlists; i++) {
            struct rect k = R(c.x, c.y + i * 40, c.w - 10, 38);
            if (list_row(u, k, &lists[i], false) & H_CLICK) {
                list_append(&lists[i]);
                adding = false;
            }
            icon(u->c, "note", R(k.x + 10, k.y + 10, 18, 18), T.dim);
            text_in(u->c, R(k.x + 38, k.y, k.w - 44, 38), A_LEFT, F_REG, T.fs, lists[i].name, T.text);
        }
        scroll_end(u, m, &as, nlists * 40);
        if (button(u, cut_left(&f, 130), "plus|New playlist", 0)) {
            adding = false;
            naming = true;
            *new_name = 0;
        }
        if (button(u, cut_right(&f, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) adding = false;
        modal_end(u);
    }
    if (naming || ren >= 0) {
        int k = ask_text(u, ren >= 0 ? "Rename the playlist" : "New playlist", "Name", new_name, sizeof(new_name),
            ren >= 0 ? "Rename" : "Create");
        if (k == 1 && *new_name) {
            for (char *p = new_name; *p; p++)
                if (*p == '/') *p = '-';
            char d[PATH_MAX];
            if (ren >= 0) {
                snprintf(d, sizeof(d), "%s", lists[ren].path);
                snprintf(strrchr(d, '/') + 1, 260, "%s.m3u", new_name);
                if (!strcmp(d, lists[ren].path) || !access(d, F_OK) || rename(lists[ren].path, d)) {
                    if (strcmp(d, lists[ren].path)) say("There is already a playlist with this name.", true);
                } else {
                    free(lists[ren].path);
                    free(lists[ren].name);
                    lists[ren].path = strdup(d);
                    lists[ren].name = strdup(new_name);
                }
            } else {
                snprintf(d, sizeof(d), "%s/Playlists/%.200s.m3u", root, new_name);
                if (!access(d, F_OK)) say("There is already a playlist with this name.", true);
                else {
                    add_list(d);
                    if (to_add.n) list_append(&lists[nlists - 1]);
                    else {
                        write_list(&lists[nlists - 1]);
                        go(V_LIST, nlists - 1);
                    }
                }
            }
        }
        if (k) {
            naming = false;
            ren = -1;
            u->again = true;
        }
    }
    if (gone >= 0) {
        int k = confirm(u, "Delete this playlist?", sfmt("“%s” goes away, its songs stay.", lists[gone].name), "Delete",
            "Keep it", B_DANGER);
        if (k == 1) {
            unlink(lists[gone].path);
            free(lists[gone].path);
            free(lists[gone].name);
            free(lists[gone].s);
            memmove(lists + gone, lists + gone + 1, (nlists - gone - 1) * sizeof(*lists));
            nlists--;
            go(V_SONGS, 0);
        }
        if (k) {
            gone = -1;
            u->again = true;
        }
    }
    if (about) {
        struct rect m = modal(u, 460, 300, "About this song"), f = cut_bottom(&m, 34);
        const char *K[] = { "Title", "Artist", "Album", "Genre", "Year", "Length", "File" };
        char y[16], z[16];
        snprintf(y, sizeof(y), "%d", about->year);
        snprintf(z, sizeof(z), "%s", tm(about->secs));
        const char *V[] = { about->title, about->artist, about->album, about->genre, about->year ? y : "", z,
            about->path };
        for (int i = 0; i < 7; i++) {
            struct rect k = cut_top(&m, i == 6 ? 44 : 26);
            text_in(u->c, R(k.x, k.y, 76, 20), A_LEFT, F_REG, T.fs, K[i], T.dim);
            if (i == 6) text_wrap(u->c, R(k.x + 80, k.y + 2, k.w - 80, 42), A_LEFT, F_REG, T.fs - 1, V[i], T.text);
            else
                text_in(u->c, R(k.x + 80, k.y, k.w - 80, 20), A_LEFT, F_REG, T.fs, *V[i] ? V[i] : "Unknown",
                    *V[i] ? T.text : T.faint);
        }
        if (button(u, cut_right(&f, 90), "Close", B_PRIMARY) || ui_accept(u) || ui_key(u, 0, KEY_ESC)) about = NULL;
        modal_end(u);
    }
    if (ui_key(u, M_CTRL, KEY_RIGHT)) step(1);
    if (ui_key(u, M_CTRL, KEY_LEFT)) step(-1);
    tell_desk();
    if (ui_key(u, 0, ' ')) {
        if (at < 0 && !nq && nL) play_list(L, nL, sel, false);
        else toggle_play();
    }
    if (ui_key(u, 0, KEY_RIGHT)) seek(position() + 5);
    if (ui_key(u, 0, KEY_LEFT)) seek(position() - 5);
    if (ui_key(u, 0, 'S')) set_shuffle(!shuffle);
    if (ui_key(u, 0, 'R')) {
        repeat_ = (repeat_ + 1) % 3;
        plan();
    }
    if (ui_key(u, 0, KEY_F5) || ui_key(u, M_CTRL, 'R')) rescan();
    if (view == V_QUEUE) stale = true;
    if (E.play && E.open) ui_wake(u, 0.25);
    say_frame(u);
}

// ---- only one player: a second one hands its songs over -----------------------------------------
static void sock_name(struct sockaddr_un *a) {
    *a = (struct sockaddr_un){ .sun_family = AF_UNIX };
    const char *d = getenv("XDG_RUNTIME_DIR");
    snprintf(a->sun_path, sizeof(a->sun_path), "%s/music-%u", d && strlen(d) < 80 ? d : "/tmp", getuid());
}

static void take(const char *list) {
    struct song **s = NULL;
    int n = 0;
    char *b = strdup(list), *sv;
    for (char *p = strtok_r(b, "\n", &sv); p; p = strtok_r(NULL, "\n", &sv)) {
        if (ext_in(p, "m3u m3u8")) {
            struct plist l = { .path = p };
            read_list(&l);
            s = realloc(s, (n + l.n + 1) * sizeof(*s));
            memcpy(s + n, l.s, l.n * sizeof(*s));
            n += l.n;
            free(l.s);
            continue;
        }
        struct song *g = get_song(p);
        if (g) {
            s = realloc(s, (n + 1) * sizeof(*s));
            s[n++] = g;
        }
    }
    free(b);
    if (n) play_list(s, n, 0, false);
    free(s);
    stale = true;
    if (win) win_redraw(win);
}

static void visitor(int fd, void *d) {
    (void)d;
    int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    if (c < 0) return;
    struct timeval t = { 1, 0 };
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
    static char b[65536];
    int n = 0, k;
    while (n < (int)sizeof(b) - 1 && (k = read(c, b + n, sizeof(b) - 1 - n)) > 0) n += k;
    b[n] = 0;
    close(c);
    if (n) take(b);
}

static void conf_name(char *b, size_t n) { snprintf(b, n, "%s/.config/aura/music", home_dir()); }

static void remember(void) {
    char p[PATH_MAX];
    conf_name(p, sizeof(p));
    mkdirs(sfmt("%s/.config/aura", home_dir()));
    FILE *f = fopen(p, "we");
    if (!f) return;
    fprintf(f, "volume %g\nshuffle %d\nrepeat %d\nat %d\npos %.1f\n", volume, shuffle, repeat_, at, position());
    for (int i = 0; i < nq && i < 5000; i++) fprintf(f, "%s\n", q[i]->path);
    fclose(f);
}

static void recall(void) {  // the queue of the last time, waiting where it was
    char p[PATH_MAX];
    conf_name(p, sizeof(p));
    char *b = read_file(p, NULL), *sv;
    int a = -1;
    double pos = 0;
    if (!b) return;
    for (char *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
        if (*l == '/') {
            struct song *s = get_song(l);
            if (s) {
                q_room(nq + 1);
                q[nq] = q0[nq] = s;
                nq++;
            }
        } else {
            sscanf(l, "volume %f", &volume);
            sscanf(l, "shuffle %d", &shuffle);
            sscanf(l, "repeat %d", &repeat_);
            sscanf(l, "at %d", &a);
            sscanf(l, "pos %lf", &pos);
        }
    }
    free(b);
    if (a >= 0 && a < nq) {
        at = a;
        pthread_mutex_lock(&E.m);
        snprintf(E.want, sizeof(E.want), "%s", q[a]->path);
        E.fresh = true;
        E.seek = pos;
        E.secs = q[a]->secs;
        pthread_mutex_unlock(&E.m);
        plan();
    }
}

int app_music(int argc, char **argv) {
    app_connect("music");
    char *say_ = calloc(1, 65536);
    int k = 0;
    for (int i = 1; i < argc; i++) {
        char p[PATH_MAX];
        if (realpath(argv[i], p) && k + strlen(p) + 2 < 65536) k += sprintf(say_ + k, "%s\n", p);
    }
    struct sockaddr_un a;
    sock_name(&a);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (!headless && !connect(s, (void *)&a, sizeof(a))) {
        if (k) write(s, say_, k);
        close(s);
        return 0;
    }
    unlink(a.sun_path);
    if (!headless && !bind(s, (void *)&a, sizeof(a)) && !chmod(a.sun_path, 0600) && !listen(s, 8))
        app_watch(s, visitor, NULL);
    prefs_load();
    srandom(time(NULL) ^ getpid());
    snprintf(root, sizeof(root), "%s/Music", home_dir());
    mkdirs(root);
    if (pipe2(E.ev, O_CLOEXEC | O_NONBLOCK)) return 1;
    app_watch(E.ev[0], events, NULL);
    media_keys(from_desk);
    silent_dev = !aout_open(&out);
    win = win_open("Music", "music", 940, 620, 0, frame, NULL);
    if (!headless && vx_pledge("stdio rpath wpath unix audio proc exec"))
        fprintf(stderr, "music: runs without a sandbox\n");
    recall();
    aout_volume(&out, volume);
    pthread_create(&E.t, NULL, player, NULL);
    rescan();
    if (k) take(say_);
    free(say_);
    int r = app_run();
    win = NULL;
    remember();
    if (!headless) unlink(a.sun_path);
    pthread_mutex_lock(&E.m);
    E.quit = true;
    pthread_cond_signal(&E.c);
    pthread_mutex_unlock(&E.m);
    aout_flush(&out);
    aout_pause(&out, false);
    pthread_join(E.t, NULL);
    aout_close(&out);
    scan_task.stop = cov_task.stop = true;
    if (scan_task.state) pthread_join(scan_task.t, NULL);
    if (cov_task.state) pthread_join(cov_task.t, NULL);
    return r;
}
