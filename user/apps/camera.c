// SPDX-License-Identifier: GPL-3.0-or-later
// Camera: shows what a USB camera sees, takes photos, and films with the sound of the microphone. One thread owns the
// camera and does all the work with pictures and files; the window shows the newest picture and passes on what the user
// wants.
#include "media.h"
#include "pix.h"

// ---- the device ---------------------------------------------------------------------------------
#ifndef VX_HOST
int cam_open(int no) { return open(sfmt("/dev/video%d", no), O_RDONLY | O_CLOEXEC); }
int cam_call(int f, int what, void *arg) { return ioctl(f, what, arg); }
// readable when something was plugged in or pulled out
int cam_plugs(void) { return open("/dev/hotplug", O_RDONLY | O_CLOEXEC); }
int cam_ear(void) { return open("/dev/audio", O_RDONLY | O_NONBLOCK | O_CLOEXEC); }  // the microphone
#else  // on the build machine there is only the make-believe camera of the tests

__attribute__((weak)) int cam_open(int no) {
    (void)no;
    errno = ENOENT;
    return -1;
}

__attribute__((weak)) int cam_call(int f, int what, void *arg) {
    (void)f;
    (void)what;
    (void)arg;
    return -1;
}

__attribute__((weak)) int cam_plugs(void) { return -1; }
__attribute__((weak)) int cam_ear(void) { return -1; }
#endif

// ---- what the thread and the window tell each other ---------------------------------------------
enum { NONE, STARTING, LIVE, BUSY, TROUBLE };

struct size {
    int w, h, fps, mode;
};

struct shared {  // from the thread
    // no, name: of the camera that is open
    int state, no;
    char name[64], problem[200];
    struct {
        int no;
        char name[64];
    } cam[8];
    int ncam;
    // the sizes to choose from, the largest first
    struct size size[64];
    int nsize, now;
    // has: a bit for every control; fresh, photos and notes count up
    struct vx_cam_control ctl[VX_CAM_CONTROLS];
    u32 has;
    int fresh;
    // the newest picture; the last photo or film
    struct image *pic, *thumb;
    char last[PATH_MAX];
    bool filming, ear;
    double secs, bytes;
    float level;
    int photos;
    char note[300];
    bool bad;
    int notes;
};

// from the window, each one is done once
struct orders {
    bool quit, again, swap, resize, photo, film, stop;
    u32 set;
    int val[VX_CAM_CONTROLS];
};

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;  // for the next three
static struct shared S;
static struct orders ASK;

static struct {
    char name[64];
    int w, h;
} wish;

static int bell[2] = { -1, -1 }, gong[2] = { -1, -1 };  // pipes: bell wakes the thread, gong the window
static volatile int mirror = 1, sound = 1;

// ---- the thread: pictures -----------------------------------------------------------------------
static struct shared my;  // what the window will see after the next publish()
// seen: when the last picture came
static int fd = -1, tries;
static struct vx_cam_info info;
static u8 *buf;
static size_t room;
static double seen;

static void publish(void) {
    pthread_mutex_lock(&mu);
    // the window has not taken the picture before
    if (my.pic) image_free(S.pic);
    else my.pic = S.pic;
    if (my.thumb) image_free(S.thumb);
    else my.thumb = S.thumb;
    S = my;
    my.pic = my.thumb = NULL;
    pthread_mutex_unlock(&mu);
    (void)!write(gong[1], "", 1);
}

__attribute__((format(printf, 2, 3))) static void note(bool bad, const char *f, ...) {
    va_list a;
    va_start(a, f);
    vsnprintf(my.note, sizeof(my.note), f, a);
    va_end(a);
    my.bad = bad;
    my.notes++;
}

static inline u32 rgb(int y, int u, int v) {  // black is 16 and white is 235, as in television
    int c = 298 * (y - 16) + 128, r = (c + 409 * (v - 128)) >> 8, g = (c - 100 * (u - 128) - 208 * (v - 128)) >> 8,
        b = (c + 516 * (u - 128)) >> 8;
    return 0xFF000000u | (u32)CLAMP(r, 0, 255) << 16 | (u32)CLAMP(g, 0, 255) << 8 | (u32)CLAMP(b, 0, 255);
}

static struct image *unpack(const struct vx_cam_frame *h, const u8 *d) {
    if (h->format == VX_CAM_JPEG) return jpeg_open(d, h->size);
    int w = h->w & ~1, rows = h->h & ~1;
    bool nv = h->format == VX_CAM_NV12;
    struct image *m = image_new(w, rows);
    if (!m) return NULL;
    size_t line = nv ? h->w : h->w * 2;
    const u8 *uv = d + (size_t)h->w * h->h;
    for (int y = 0; y < rows; y++) {
        u32 *o = m->px + (size_t)y * w;
        const u8 *p = d + y * line, *q = uv + (y / 2) * line;
        // a damaged picture ends early
        if ((size_t)(p - d) + line > h->size || (nv && (size_t)(q - d) + line > h->size)) {
            for (int x = 0; x < w; x++) o[x] = 0xFF000000u;
            continue;
        }
        if (nv)
            for (int x = 0; x < w; x += 2) {
                o[x] = rgb(p[x], q[x], q[x + 1]);
                o[x + 1] = rgb(p[x + 1], q[x], q[x + 1]);
            }
        else
            for (int x = 0; x < w; x += 2, p += 4) {
                o[x] = rgb(p[0], p[1], p[3]);
                o[x + 1] = rgb(p[2], p[1], p[3]);
            }
    }
    return m;
}

static void flip(struct image *m) {
    for (int y = 0; y < m->h; y++)
        for (u32 *a = m->px + (size_t)y * m->w, *b = a + m->w - 1; a < b; a++, b--) {
            u32 t = *a;
            *a = *b;
            *b = t;
        }
}

static struct image *small(const struct image *m) {  // the middle of the picture, as a square
    int k = MIN(m->w, m->h);
    struct image *c = pix_crop(m, (m->w - k) / 2, (m->h - k) / 2, k, k), *s = c ? image_scaled(c, 112, 112) : NULL;
    image_free(c);
    return s;
}

static void new_file(char *path, const char *folder, const char *pattern) {
    char dir[PATH_MAX - 100], name[64];
    time_t t = time(NULL);
    struct tm tm;
    strftime(name, sizeof(name), pattern, localtime_r(&t, &tm));
    snprintf(dir, sizeof(dir), "%s/%s", home_dir(), folder);
    mkdirs(dir);
    snprintf(path, PATH_MAX, "%s", free_name(dir, name));
}

static void save_photo(const struct vx_cam_frame *h, const u8 *d, const struct image *m) {
    char path[PATH_MAX];
    size_t n = 0;
    void *j = h->format == VX_CAM_JPEG ? jpeg_whole(d, h->size, &n) : m ? image_jpeg(m, 95, &n) : NULL;
    new_file(path, "Pictures", "Photo %Y-%m-%d %H.%M.%S.jpg");
    if (!j) note(true, "There is not enough memory for this photo.");
    else if (write_file(path, j, n)) note(true, "The photo could not be saved: %s", strerror(errno));
    else {
        snprintf(my.last, sizeof(my.last), "%s", path);
        my.photos++;
        if (m) my.thumb = small(m);
    }
    free(j);
}

// ---- the thread: films --------------------------------------------------------------------------
static struct avi *film;
static char film_path[PATH_MAX];
static u64 film_t0, film_n, film_heard;
static int film_fps;
static struct ear ear = { .fd = -1 };
static struct image *film_thumb;

static void film_sound(bool all) {  // as much sound as belongs to the pictures so far; gaps become silence
    if (ear.fd < 0) return;
    ear_listen(&ear, true);
    i64 want = (i64)(film_n * RATE / film_fps) - (all ? 0 : RATE / 5) - (i64)film_heard;
    float top = 0;
    i16 o[1024];
    while (want > 0) {
        int n = MIN(want, (i64)LEN(o));
        for (int i = 0; i < n; i++) {
            o[i] = ear_next(&ear);
            top = MAX(top, abs(o[i]) / 32768.0f);
        }
        avi_sound(film, o, n);
        film_heard += n;
        want -= n;
    }
    my.level = MAX(top, my.level * 0.85f);
    ear_catch_up(&ear);
}

static void film_end(const char *why) {
    if (!film) return;
    film_sound(true);
    if (ear.fd >= 0) close(ear.fd);
    ear.fd = -1;
    bool ok = !avi_close(film);
    film = NULL;
    my.filming = false;
    my.level = 0;
    if (!film_n) {
        unlink(film_path);
        image_free(film_thumb);
        film_thumb = NULL;
        return;
    }
    snprintf(my.last, sizeof(my.last), "%s", film_path);
    image_free(my.thumb);
    my.thumb = film_thumb;
    film_thumb = NULL;
    if (!ok) note(true, "Not everything could be written. The disk may be full.");
    else if (why) note(true, "%s", why);
}

static void film_begin(const struct vx_cam_frame *h, const struct image *m) {
    new_file(film_path, "Videos", "Film %Y-%m-%d %H.%M.%S.avi");
    ear.head = ear.tail = 0;
    ear.fd = sound ? cam_ear() : -1;
    film_fps = CLAMP(my.size[my.now].fps, 1, 60);
    film = avi_create(film_path, h->w, h->h, film_fps, ear.fd >= 0);
    if (!film) {
        note(true, "The film cannot be written: %s", strerror(errno));
        if (ear.fd >= 0) close(ear.fd);
        ear.fd = -1;
        return;
    }
    film_t0 = h->time_ns;
    film_n = film_heard = 0;
    film_thumb = m ? small(m) : NULL;
    my.filming = true;
    my.ear = ear.fd >= 0;
}

static void film_picture(const struct vx_cam_frame *h, const u8 *d, const struct image *m) {
    double ahead = (i64)(h->time_ns - film_t0) * 1e-9 * film_fps - (double)film_n;  // of the film, in pictures
    if (ahead < -1.2 || (h->damaged && h->format == VX_CAM_JPEG)) return;           // the camera is faster than it said
    // or slower: the picture before stands a little longer
    for (; ahead > 1.2; ahead--) {
        avi_picture(film, NULL, 0);
        film_n++;
    }
    size_t n = h->size;
    void *j = NULL;
    if (h->format != VX_CAM_JPEG) {
        d = j = m ? image_jpeg(m, 88, &n) : NULL;
        if (!j) n = 0;
    }
    bool bad = avi_picture(film, d, n);
    film_n++;
    free(j);
    my.secs = film_n / (double)film_fps;
    my.bytes = avi_size(film);
    if (bad) film_end("Not everything could be written. The disk may be full.");
    else if (avi_size(film) > 3700000000u) film_end("A film can have 3.7 GB at most.");
}

// ---- the thread: the camera ---------------------------------------------------------------------
static bool is_auto(int id) { return id == VX_CAM_WHITE_AUTO || id == VX_CAM_EXPOSURE_AUTO || id == VX_CAM_FOCUS_AUTO; }

static void read_controls(void) {
    for (int i = 0; i < VX_CAM_CONTROLS; i++)
        if (my.has >> i & 1) {
            struct vx_cam_control c = { .id = i };
            if (cam_call(fd, VXCAM_GET, &c) || c.max <= c.min) my.has &= ~(1u << i);
            else my.ctl[i] = c;
        }
    my.fresh++;
}

static void set_controls(u32 which, const int *val) {
    bool again = false;
    for (int i = 0; i < VX_CAM_CONTROLS; i++)
        if (which & my.has & 1u << i) {
            struct vx_cam_control c = { .id = i, .value = val[i] };
            // refused: what the camera does by itself cannot be set by hand
            if (!cam_call(fd, VXCAM_SET, &c)) my.ctl[i].value = val[i];
            again |= is_auto(i);
        }
    if (again) read_controls();
}

static int by_size(const void *a, const void *b) {
    const struct size *x = a, *y = b;
    int d = y->w * y->h - x->w * x->h;
    return d ? d : y->w - x->w;
}

// many cameras offer the same size in two formats: the faster one, or the one that is a photo already
static void list_sizes(void) {
    my.nsize = 0;
    for (int i = 0; i < (int)MIN(info.nmodes, 64u); i++) {
        const struct vx_cam_mode *m = &info.mode[i];
        int k = 0;
        while (k < my.nsize && (my.size[k].w != m->w || my.size[k].h != m->h)) k++;
        if (k < my.nsize && (m->fps < my.size[k].fps || (m->fps == my.size[k].fps && m->format != VX_CAM_JPEG)))
            continue;
        my.size[k] = (struct size){ m->w, m->h, m->fps, i };
        my.nsize = MAX(my.nsize, k + 1);
    }
    qsort(my.size, my.nsize, sizeof(*my.size), by_size);
}

static int best_size(void) {  // as last time, or up to 1280 × 720 if it moves well, which old computers can show too
    pthread_mutex_lock(&mu);
    int w = wish.w, h = wish.h;
    pthread_mutex_unlock(&mu);
    for (int k = 0; k < my.nsize; k++)
        if (my.size[k].w == w && my.size[k].h == h) return k;
    for (int least = 24; least >= 0; least -= 12)
        for (int k = 0; k < my.nsize; k++)
            if (my.size[k].w * my.size[k].h <= 1280 * 720 && my.size[k].fps >= least) return k;
    return my.nsize - 1;
}

static void look_around(void);

static void lost(int e) {
    film_end(e == ENODEV ? "The camera was unplugged. The film is saved up to that moment."
                         : "The camera has stopped. The film is saved up to that moment.");
    close(fd);
    fd = -1;
    my.state = e == ENODEV ? NONE : TROUBLE;
    snprintf(my.problem, sizeof(my.problem), "%s",
        e == ENOSPC    ? "This USB port is too slow for it. Plug the camera into the computer itself, without a hub."
            : e == EIO ? "Pull it out and plug it in again. If that does not help, try another USB port."
                       : strerror(e));
    // perhaps there is another one
    if (e == ENODEV) look_around();
    else publish();
}

static bool start(int k) {  // or a smaller size when the USB port is too slow for this one
    int e = EIO;
    for (int q = MAX(k, 0); q < my.nsize; q++) {
        if (!cam_call(fd, VXCAM_START, (void *)(intptr_t)my.size[q].mode)) {
            if (q > k) note(true, "This USB port is too slow for larger pictures.");
            my.now = q;
            seen = now_s();
            return true;
        }
        if ((e = errno) != ENOSPC) break;
    }
    lost(e);
    return false;
}

// lists the cameras; when none is open, takes the one of last time or the first that is free
static void look_around(void) {
    static struct vx_cam_info in;
    int got = -1, no = -1, busy = 0;
    bool exact = false;
    char want[64];
    pthread_mutex_lock(&mu);
    snprintf(want, sizeof(want), "%s", wish.name);
    pthread_mutex_unlock(&mu);
    my.ncam = 0;
    for (int i = 0; i < LEN(my.cam); i++) {
        int f = -1;
        const char *name = NULL;
        if (fd >= 0 && i == my.no) name = info.name;
        else if ((f = cam_open(i)) >= 0) name = cam_call(f, VXCAM_INFO, &in) ? NULL : in.name;
        else if (errno == EBUSY) {
            name = "";
            busy++;
        }
        if (!name) {
            if (f >= 0) close(f);
            continue;
        }
        my.cam[my.ncam].no = i;
        snprintf(my.cam[my.ncam++].name, sizeof(my.cam[0].name), "%s", *name ? name : sfmt("Camera %d", i + 1));
        if (f >= 0 && fd < 0 && (got < 0 || (!exact && !strcmp(in.name, want)))) {
            if (got >= 0) close(got);
            got = f;
            no = i;
            exact = !strcmp(in.name, want);
            info = in;
        } else if (f >= 0) close(f);
    }
    if (fd < 0 && got >= 0) {
        fd = got;
        my.no = no;
        snprintf(my.name, sizeof(my.name), "%s", info.name);
        my.has = info.controls;
        list_sizes();
        read_controls();
        my.state = STARTING;
        tries = 0;
        if (!start(best_size())) return;
    } else if (fd < 0) my.state = busy ? BUSY : NONE;
    publish();
}

static void picture(bool *photo, bool *begin) {
    ssize_t n = read(fd, buf, room);
    struct vx_cam_frame h;
    if (n < 0 && errno == EMSGSIZE && room < 64 << 20) {
        u8 *b = realloc(buf, room * 2);
        if (b) {
            buf = b;
            room *= 2;
        }
        return;
    }
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
    if (n < (ssize_t)sizeof(h)) {
        int e = n < 0 ? errno : ENODEV;
        if (e != EIO || ++tries > 3) lost(e);
        else if (start(my.now)) publish();
        return;
    }
    memcpy(&h, buf, sizeof(h));
    const u8 *d = buf + sizeof(h);
    h.size = MIN(h.size, (u32)(n - sizeof(h)));
    seen = now_s();
    my.state = LIVE;
    if (!h.damaged) tries = 0;
    // a slow computer leaves pictures out
    pthread_mutex_lock(&mu);
    bool wanted = !S.pic;
    pthread_mutex_unlock(&mu);
    struct image *m = wanted || *photo || *begin || (film && h.format != VX_CAM_JPEG) ? unpack(&h, d) : NULL;
    if (*photo && !h.damaged) {
        save_photo(&h, d, m);
        *photo = false;
    }
    if (*begin && !film) {
        film_begin(&h, m);
        *begin = false;
    }
    if (film) film_picture(&h, d, m);
    if (m && wanted) {
        if (mirror) flip(m);
        my.pic = m;
    } else image_free(m);
    publish();
}

static void newest(const char *folder, const char *start_, time_t *best) {  // the last photo or film of earlier days
    char dir[PATH_MAX - 300], p[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/%s", home_dir(), folder);
    DIR *q = opendir(dir);
    struct stat st;
    for (struct dirent *e; q && (e = readdir(q));)
        if (!strncmp(e->d_name, start_, strlen(start_)) && !fstatat(dirfd(q), e->d_name, &st, 0) &&
            S_ISREG(st.st_mode) && st.st_mtime > *best) {
            snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
            *best = st.st_mtime;
            snprintf(my.last, sizeof(my.last), "%s", p);
        }
    if (q) closedir(q);
}

static void last_time(void) {
    time_t t = 0;
    newest("Pictures", "Photo ", &t);
    newest("Videos", "Film ", &t);
    if (!*my.last) return;
    struct image *m = NULL;
    if (!strcmp(file_ext(my.last), "avi")) {
        char e[200];
        struct packet p = { 0 };
        struct movie *v = movie_open(my.last, e, sizeof(e));
        if (v) {
            if (movie_next(v, &p)) {
                packet_open(v, &p);
                m = p.im;
                free(p.d);
            }
            movie_close(v);
        }
    } else m = image_load(my.last);
    if (m) {
        my.thumb = small(m);
        image_free(m);
    } else *my.last = 0;
}

static void *work(void *arg) {
    (void)arg;
    int plugs = cam_plugs();
    struct vx_hotplug hp = { 0 };
    u32 count = 0;
    bool photo = false, begin = false;
    room = 4 << 20;
    buf = malloc(room);
    if (plugs >= 0 && read(plugs, &hp, sizeof(hp)) == sizeof(hp)) count = hp.video;
    look_around();
    last_time();
    publish();
    for (double looked = now_s();;) {
        struct pollfd p[3] = { { bell[0], POLLIN, 0 }, { plugs, POLLIN, 0 }, { fd, POLLIN, 0 } };
        poll(p, 3, film ? 50 : my.state == BUSY ? 1000 : 2000);
        if (p[0].revents) {
            char b[64];
            while (read(bell[0], b, sizeof(b)) > 0) {}
        }
        pthread_mutex_lock(&mu);
        struct orders o = ASK;
        memset(&ASK, 0, sizeof(ASK));
        pthread_mutex_unlock(&mu);
        if (o.quit) break;
        if (p[1].revents) {
            if (read(plugs, &hp, sizeof(hp)) != sizeof(hp)) {
                close(plugs);
                plugs = -1;
            } else if (hp.video != count) {
                count = hp.video;
                o.again = true;
            }
        }
        if (o.stop) {
            film_end(NULL);
            begin = false;
            publish();
        }
        if (o.swap && fd >= 0 && !film) {
            close(fd);
            fd = -1;
        }
        if (o.again || o.swap || (fd < 0 && my.state == BUSY && now_s() - looked > 0.9)) {
            look_around();
            looked = now_s();
            continue;
        }
        photo |= o.photo;
        begin |= o.film;
        if (fd < 0) {
            photo = begin = false;
            continue;
        }
        if (o.resize && !film) {
            my.state = STARTING;
            if (!start(best_size())) continue;
            publish();
        }
        if (o.set) {
            set_controls(o.set, o.val);
            publish();
        }
        if (p[2].revents && !o.resize) picture(&photo, &begin);
        else if (now_s() - seen > 6) {
            if (++tries > 2) lost(EIO);
            else if (start(my.now)) publish();
        }
        if (film) film_sound(false);
    }
    film_end(NULL);
    if (fd >= 0) close(fd);
    fd = -1;
    free(buf);
    image_free(my.pic);
    image_free(my.thumb);
    return NULL;
}

// ---- the window ---------------------------------------------------------------------------------
static const int SECS[] = { 0, 3, 10 };
static struct win *win;
static struct shared V;
static struct image *shown, *thumb;
static int panel, films, timer, grid, photos, notes, fresh, last_n;
static double fire, flash = -9, still;
static float val[VX_CAM_CONTROLS];

#define ORDER(x) (pthread_mutex_lock(&mu), (x), pthread_mutex_unlock(&mu), (void)!write(bell[1], "", 1))

static void woken(int f, void *d) {
    char b[64];
    (void)d;
    while (read(f, b, sizeof(b)) > 0) {}
    if (win) win_redraw(win);
}

static void take(void) {
    pthread_mutex_lock(&mu);
    struct image *p = S.pic, *t = S.thumb;
    S.pic = S.thumb = NULL;
    V = S;
    pthread_mutex_unlock(&mu);
    if (p) {
        image_free(shown);
        shown = p;
    }
    if (t) {
        image_free(thumb);
        thumb = t;
    }
}

static void recall(void) {
    char *b = read_file(config_path("camera"), NULL);
    int v, w;
    if (!b) return;
    for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n")) {
        if (sscanf(l, "mirror %d", &v) == 1) mirror = !!v;
        else if (sscanf(l, "sound %d", &v) == 1) sound = !!v;
        else if (sscanf(l, "grid %d", &v) == 1) grid = !!v;
        else if (sscanf(l, "timer %d", &v) == 1) timer = CLAMP(v, 0, 2);
        else if (sscanf(l, "size %d %d", &v, &w) == 2) {
            wish.w = v;
            wish.h = w;
        } else if (!strncmp(l, "name ", 5)) snprintf(wish.name, sizeof(wish.name), "%s", l + 5);
    }
    free(b);
}

static void remember(void) {
    char b[300];
    int n = snprintf(b, sizeof(b), "mirror %d\nsound %d\ngrid %d\ntimer %d\n", mirror, sound, grid, timer);
    if (wish.w) n += snprintf(b + n, sizeof(b) - n, "size %d %d\n", wish.w, wish.h);
    if (*wish.name) n += snprintf(b + n, sizeof(b) - n, "name %s\n", wish.name);
    write_file(config_path("camera"), b, n);
}

static void shoot(void) {
    fire = 0;
    if (films) ORDER(ASK.film = true);
    else ORDER(ASK.photo = true);
}

static void press(void) {
    if (V.state != LIVE) return;
    if (V.filming) ORDER(ASK.stop = true);
    else if (fire) fire = 0;
    else if (timer) {
        fire = now_s() + SECS[timer];
        last_n = 0;
    } else shoot();
}

static const char *clock_(double t) {
    int s = (int)t;
    return s >= 3600 ? sfmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : sfmt("%d:%02d", s / 60, s % 60);
}

static void shutter(struct ui *u, float cx, float cy) {
    struct rect r = R(cx - 32, cy - 32, 64, 64);
    u64 id = ptr_id(u, &win);
    int h = ui_hit(u, id, r);
    bool on = V.state == LIVE, f = focusable(u, id, r);
    float a = ui_anim(u, id,
              h & H_DOWN        ? -1.5f
                  : h & H_HOVER ? 1.5f
                                : 0,
              18),
          go = ui_anim(u, id + 1, V.filming ? 1 : 0, 14);
    color c = films ? T.bad : T.accent;
    if (!on) c = alpha(T.faint, 0.6f);
    ring(u->c, cx, cy, 29, 3, on ? T.text : T.faint);
    if (f && u->show_focus) ring(u->c, cx, cy, 34, 2, T.accent);
    float s = lerpf(23 + a, 12 + a, go);
    round_fill(u->c, R(cx - s, cy - s, 2 * s, 2 * s), lerpf(s, 5, go), c);
    tooltip(u, r, V.filming ? "Stop (Space)" : films ? "Film (Space)" : "Take a photo (Space)");
    if (h & H_CLICK && on) press();
}

static void controls(struct ui *u, struct rect r) {
    float cy = r.y + r.h / 2, cx = r.x + r.w / 2;
    struct rect t = R(r.x + 18, cy - 26, 52, 52);
    if (thumb && *V.last) {  // the last photo or film
        int h = ui_hit(u, ptr_id(u, &thumb), t);
        float g = 1 + 0.12f * MAX(0, 1 - (float)(u->t - flash) / 0.3f) + (h & H_HOVER ? 0.04f : 0);
        struct rect k = center(t, t.w * g, t.h * g);
        shadow(u->c, k, 9, 8, 2, 0x50000000);
        draw_image(u->c, thumb, k, 9, 1);
        round_line(u->c, k, 9, 1, T.line);
        tooltip(u, t, base_name(V.last));
        if (!strcmp(file_ext(V.last), "avi")) {
            disc(u->c, k.x + k.w / 2, k.y + k.h / 2, 11, 0x90000000);
            icon(u->c, "play", center(k, 13, 13), 0xFFFFFFFF);
        }
        if (h & H_CLICK) {
            if (access(V.last, F_OK)) say("This file is not there any more.", true);
            else open_file(V.last);
        }
    }
    shutter(u, cx, cy);
    struct rect side = R(cx + 60, cy - 17, r.x + r.w - cx - 78, 34);
    if (V.filming) {
        disc(u->c, side.x + 10, cy, 5, alpha(T.bad, 0.6f + 0.4f * cosf((float)u->t * 4)));
        text_in(u->c, R(side.x + 24, side.y - 3, side.w - 24, 20), A_LEFT, F_BOLD, T.fs + 2, clock_(V.secs), T.text);
        text_in(u->c, R(side.x + 24, side.y + 17, side.w - 24, 18), A_LEFT, F_REG, T.fs - 1.5f,
            V.ear ? size_str(V.bytes) : sfmt("%s, without sound", size_str(V.bytes)), T.dim);
        if (V.ear && side.w > 190) {
            icon(u->c, "mic", R(side.x + side.w - 92, cy - 8, 16, 16), T.dim);
            progress(u, R(side.x + side.w - 70, cy - 3, 70, 6), clampf(sqrtf(V.level), 0, 1));
        }
        ui_wake(u, 0.05);
        return;
    }
    if (button(u, R(cx - 124, cy - 17, 74, 34), timer ? sfmt("clock|%d s", SECS[timer]) : "clock|Off", B_GHOST)) {
        timer = (timer + 1) % 3;
        fire = 0;
        remember();
    }
    tooltip(u, R(cx - 124, cy - 17, 74, 34), "Timer (T)");
    if (segmented(u, R(r.x + r.w - 18 - MIN(168, side.w), cy - 17, MIN(168, side.w), 34),
            side.w < 150 ? "camera:|video:" : "camera:Photo|video:Film", &films))
        fire = 0;
}

// ---- the panel with everything that can be set --------------------------------------------------
static bool switch_row(struct ui *u, struct rect *c, const char *name, int *v) {
    struct rect r = cut_top(c, 34);
    bool hit = toggle(u, cut_right(&r, 46), v);
    label(u, r, name, A_LEFT);
    return hit;
}

static void order_value(int id, int v) {
    pthread_mutex_lock(&mu);
    ASK.set |= 1u << id;
    ASK.val[id] = v;
    pthread_mutex_unlock(&mu);
    (void)!write(bell[1], "", 1);
}

// by_itself: the control that lets the camera decide
static void one_control(struct ui *u, struct rect *c, int id, const char *name, int by_itself) {
    if (!(V.has >> id & 1)) return;
    const struct vx_cam_control *k = &V.ctl[id];
    bool own = by_itself >= 0 && V.has >> by_itself & 1, off = own && val[by_itself] > 0.5f;
    // static: a widget is known by the address of its value
    if (own) {
        static int on[VX_CAM_CONTROLS];
        int *o = &on[id];
        *o = off;
        if (switch_row(u, c, sfmt("%s automatic", name), o)) {
            val[by_itself] = *o;
            order_value(by_itself, *o);
        }
        if (*o) return;
    }
    if (!own) label(u, cut_top(c, 24), name, A_LEFT);
    struct rect r = cut_top(c, 28);
    int step = MAX(k->step, 1);
    static double sent[VX_CAM_CONTROLS];
    static bool due[VX_CAM_CONTROLS];
    if (slider(u, r, &val[id], k->min, k->max)) due[id] = true;
    if (due[id] && u->t - sent[id] > 0.06) {
        due[id] = false;
        sent[id] = u->t;
        order_value(id, k->min + (int)lroundf((val[id] - k->min) / step) * step);
    } else if (due[id]) ui_wake(u, 0.07);
    cut_top(c, 4);
}

static void side_panel(struct ui *u, struct rect r) {
    static struct scroll sc;
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, 1, r.h), T.line);
    struct rect c = scroll_begin(u, r, &sc);
    float top = c.y;
    c = inset2(c, 16, 12);
    heading(u, cut_top(&c, 26), "Picture");
    if (V.nsize) {
        struct rect l = cut_top(&c, 26);
        label(u, l, "Size", A_LEFT);
        l = cut_top(&c, 34);
        if (V.filming)
            label(u, l, sfmt("%d × %d, %d per second", V.size[V.now].w, V.size[V.now].h, V.size[V.now].fps), A_LEFT);
        else {
            static char it[64 * 40];
            static int k;
            int n = 0;
            k = V.now;
            for (int i = 0; i < V.nsize; i++)
                n += snprintf(it + n, sizeof(it) - n, "%s%d × %d, %d per second", i ? "|" : "", V.size[i].w,
                    V.size[i].h, V.size[i].fps);
            if (dropdown(u, l, it, &k) && k != V.now) {
                ORDER((wish.w = V.size[k].w, wish.h = V.size[k].h, ASK.resize = true));
                remember();
            }
        }
        cut_top(&c, 6);
    }
    static int m, s;
    m = mirror;
    s = sound;
    if (switch_row(u, &c, "Mirror the view", &m)) {
        mirror = m;
        remember();
    }
    if (switch_row(u, &c, "Grid", &grid)) remember();
    if (switch_row(u, &c, "Sound in films", &s)) {
        sound = s;
        remember();
    }
    if (V.has && (V.state == LIVE || V.state == STARTING)) {
        cut_top(&c, 10);
        heading(u, cut_top(&c, 28), "Light and colour");
        cut_top(&c, 4);
        one_control(u, &c, VX_CAM_EXPOSURE, "Exposure", VX_CAM_EXPOSURE_AUTO);
        one_control(u, &c, VX_CAM_WHITE, "White balance", VX_CAM_WHITE_AUTO);
        one_control(u, &c, VX_CAM_FOCUS, "Focus", VX_CAM_FOCUS_AUTO);
        static const struct {
            int id;
            const char *name;
        } C[] = { { VX_CAM_ZOOM, "Zoom" }, { VX_CAM_BRIGHTNESS, "Brightness" }, { VX_CAM_CONTRAST, "Contrast" },
            { VX_CAM_SATURATION, "Colour" }, { VX_CAM_HUE, "Hue" }, { VX_CAM_SHARPNESS, "Sharpness" },
            { VX_CAM_GAMMA, "Gamma" }, { VX_CAM_BACKLIGHT, "Light from behind" }, { VX_CAM_GAIN, "Sensitivity" } };
        for (int i = 0; i < LEN(C); i++) one_control(u, &c, C[i].id, C[i].name, -1);
        if (V.has >> VX_CAM_FLICKER & 1) {
            static int f;
            f = CLAMP((int)val[VX_CAM_FLICKER], 0, 2);
            label(u, cut_top(&c, 26), "Against the flicker of lamps", A_LEFT);
            if (segmented(u, cut_top(&c, 32), "Off|50 Hz|60 Hz", &f)) {
                val[VX_CAM_FLICKER] = f;
                order_value(VX_CAM_FLICKER, f);
            }
        }
        cut_top(&c, 14);
        if (button(u, cut_top(&c, 32), "restart|Standard values", 0))
            for (int i = 0; i < VX_CAM_CONTROLS; i++)
                if (V.has >> i & 1) {
                    val[i] = V.ctl[i].def;
                    order_value(i, V.ctl[i].def);
                }
    }
    scroll_end(u, r, &sc, c.y - top + 14);
}

static void on_black(struct ui *u, struct rect r, const char *ic, const char *title, const char *t) {
    struct theme k = T;
    T.text = 0xFFFFFFFF;
    T.dim = 0xFFB8BCC8;
    T.faint = 0xFF7A7F8D;
    empty_state(u, r, ic, title, t);
    T = k;
}

static void view(struct ui *u, struct rect r) {
    fill(u->c, r, 0xFF000000);
    if (V.state == STARTING) {
        spinner(u, center(r, 40, 40));
        return;
    }
    if (V.state == BUSY) {
        on_black(u, r, "camera", "Another app is using the camera",
            "Close it there. The picture appears as soon as the camera is free.");
        return;
    }
    if (V.state == NONE) {
        on_black(u, r, "camera", "No camera is connected", "Plug in a USB camera, and its picture appears here.");
        return;
    }
    if (V.state == TROUBLE) {
        on_black(u, r, "warning", "The camera sends no pictures", V.problem);
        if (button(u, R(r.x + r.w / 2 - 70, r.y + r.h / 2 + 96, 140, 34), "refresh|Try again", 0))
            ORDER(ASK.again = true);
        return;
    }
    if (!shown) return;
    float k = MIN(r.w / shown->w, r.h / shown->h);
    struct rect p = center(r, shown->w * k, shown->h * k);
    draw_image(u->c, shown, p, 0, 1);
    if (grid)
        for (int i = 1; i < 3; i++) {
            fill(u->c, R(p.x + p.w * i / 3 - 0.5f, p.y, 1, p.h), 0x70FFFFFF);
            fill(u->c, R(p.x, p.y + p.h * i / 3 - 0.5f, p.w, 1), 0x70FFFFFF);
        }
    float a = 1 - (float)(u->t - flash) / 0.25f;
    if (a > 0) {
        fill(u->c, p, alpha(0xFFFFFFFF, a * 0.8f));
        ui_wake(u, 0.015);
    }
    if (fire) {
        int n = (int)ceil(fire - u->t);
        float g = (float)(n - (fire - u->t)), s = MIN(p.h * 0.36f, 170) * (1.15f - 0.15f * MIN(g * 4, 1));
        struct rect q = center(p, s * 2, s * 1.4f);
        disc(u->c, p.x + p.w / 2, p.y + p.h / 2, s * 0.72f, 0x70000000);
        text_in(u->c, q, A_CENTER, F_BOLD, s, sfmt("%d", n), 0xFFFFFFFF);
        ui_wake(u, 0.03);
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    take();
    if (V.photos != photos) {
        photos = V.photos;
        flash = u->t;
        play_sound("screenshot");
    }
    if (V.notes != notes) {
        notes = V.notes;
        say(V.note, V.bad);
    }
    if (V.fresh != fresh) {
        fresh = V.fresh;
        for (int i = 0; i < VX_CAM_CONTROLS; i++) val[i] = V.ctl[i].value;
    }
    if (V.state != LIVE) fire = 0;
    if (fire) {
        int n = (int)ceil(fire - u->t);
        if (n <= 0) shoot();
        else if (n != last_n) {
            last_n = n;
            play_sound("click");
        }
    }
    bool full = u->state & 4;
    struct rect r = R(0, 0, u->w, u->h), b;
    if (!full) {
        r = header_bar(u, 40, &b);
        if (icon_button(u, center(cut_right(&b, 36), 32, 32), "sliders", "Picture and light (A)", panel ? B_ON : 0))
            panel = !panel;
        if (icon_button(u, center(cut_right(&b, 36), 32, 32), "fullscreen", "Full screen (F)", 0)) win_state(win, 3);
        const char *name = V.state == LIVE || V.state == STARTING ? V.name : "Camera";
        float w = MIN(text_w(F_MED, T.fs, name) + 56, b.w);
        struct rect mid = R(clampf((u->w - w) / 2, b.x, b.x + b.w - w), b.y + 4, w, 32);
        if (V.ncam > 1 && !V.filming) {
            if (button(u, mid, sfmt("camera|%s", name), B_GHOST)) menu_open(u, "cams");
            tooltip(u, mid, "Another camera");
        } else text_in(u->c, mid, A_CENTER, F_MED, T.fs, name, T.text);
        static char it[8 * 80];
        int n = 0;
        for (int i = 0; i < V.ncam; i++)
            n += snprintf(it + n, sizeof(it) - n, "%s%s%s", i ? "|" : "",
                V.state == LIVE && V.cam[i].no == V.no ? "*" : "", V.cam[i].name);
        int k = menu(u, "cams", it);
        if (k >= 0 && k < V.ncam && V.cam[k].no != V.no) {
            ORDER((snprintf(wish.name, sizeof(wish.name), "%s", V.cam[k].name), ASK.swap = true));
            remember();
        }
        if (panel) side_panel(u, cut_right(&r, MIN(272, r.w * 0.5f)));
        struct rect s = cut_bottom(&r, 88);
        view(u, r);
        fill(u->c, s, T.bg);
        controls(u, s);
    } else {  // the controls lie on the picture and go away when the pointer rests
        if (u->dx || u->dy || u->pressed) still = u->t;
        view(u, r);
        bool want = u->t - still < 3 || V.state != LIVE;
        float a = ui_anim(u, ui_id(u, "strip", 0, 0), want ? 1 : 0, 10);
        struct rect s = R(r.w / 2 - 330, r.h - 108 + 120 * (1 - a), 660, 88);
        if (u->w < 700) {
            s.x = 10;
            s.w = u->w - 20;
        }
        if (a > 0.02f) {
            shadow(u->c, s, 20, 24, 6, 0x60000000);
            round_fill(u->c, s, 20, alpha(T.bg, 0.9f));
            controls(u, s);
            if (want) ui_wake(u, 0.2);
        } else u->cursor = CUR_NONE;
    }
    if (ui_key(u, 0, ' ') || ui_key(u, 0, KEY_ENTER)) press();
    if (ui_key(u, 0, KEY_ESC)) {
        if (fire) fire = 0;
        else if (full) win_state(win, 3);
    }
    if (ui_key(u, 0, 'F') || ui_key(u, 0, KEY_F11)) win_state(win, 3);
    if (ui_key(u, 0, 'A') && !full) panel = !panel;
    if (ui_key(u, 0, 'M')) {
        mirror = !mirror;
        remember();
    }
    if (ui_key(u, 0, 'G')) {
        grid = !grid;
        remember();
    }
    if (!V.filming) {
        if (ui_key(u, 0, 'T')) {
            timer = (timer + 1) % 3;
            fire = 0;
            remember();
        }
        if (ui_key(u, 0, 'V')) {
            films = !films;
            fire = 0;
        }
    }
    say_frame(u);
}

int app_camera(int argc, char **argv) {
    (void)argc;
    (void)argv;
    prefs_load();
    recall();
    win = win_open("Camera", "camera", 860, 640, 0, frame, NULL);
    if (!headless && vx_pledge("stdio rpath wpath unix audio camera"))
        fprintf(stderr, "camera: runs without a sandbox\n");
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 << 20);
    S.state = STARTING;
    if (pipe2(bell, O_CLOEXEC | O_NONBLOCK) || pipe2(gong, O_CLOEXEC | O_NONBLOCK) ||
        pthread_create(&th, &at, work, NULL)) {
        fprintf(stderr, "camera: %s\n", strerror(errno));
        return 1;
    }
    app_watch(gong[0], woken, NULL);
    int r = app_run();
    win = NULL;
    ORDER(ASK.quit = true);
    pthread_join(th, NULL);
    return r;
}
