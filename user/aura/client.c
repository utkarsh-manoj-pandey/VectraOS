// SPDX-License-Identifier: GPL-3.0-or-later
// Windows of an app: connection to the desktop, double buffering, damage, and a headless mode that draws into a picture
// for tests.
#include "proto.h"

struct wbuf {
    u32 *px[2];
    int w, h, back;
    bool ready, shown;
    struct evq q;
};

static int sock = -1, status, scr_w, scr_h;
static float scale = 1;
static bool quit, held;
static struct win *wins;
static int next_id = 1;
static char *clip_text;
static void (*on_theme)(void);
bool headless;
static const char *hl_out;
static float hl_w, hl_h;

static struct {
    int fd;
    void (*fn)(int, void *);
    void *data;
} watch[32];

static int nwatch;

static void settings_saved(void) { desktop_call(C_RELOAD, 0, 0, NULL, 0, -1); }

static void send_(int type, int win, int a, int b, int c, int d, const void *data, int len, int fd) {
    if (sock < 0) return;
    struct msg m = { .type = type, .win = win, .a = a, .b = b, .c = c, .d = d };
    struct pollfd p = { sock, POLLOUT, 0 };
    while (msg_send(sock, &m, data, len, fd)) {
        if (errno != EAGAIN && errno != ENOBUFS) return;
        poll(&p, 1, 1000);
    }
}

int desktop_call(int type, int a, int b, const void *data, int len, int fd) {
    if (sock < 0) return -1;
    send_(type, 0, a, b, 0, 0, data, len, fd);
    return 0;
}

static void drop_buffers(struct wbuf *b) {
    for (int i = 0; i < 2; i++)
        if (b->px[i]) {
            munmap(b->px[i], (size_t)b->w * b->h * 4);
            b->px[i] = NULL;
        }
}

static void size_buffers(struct win *w, int pw, int ph) {
    struct wbuf *b = w->b;
    if (b->px[0] && b->w == pw && b->h == ph) return;
    drop_buffers(b);
    b->w = pw;
    b->h = ph;
    b->back = 0;
    b->shown = false;
    for (int i = 0; i < 2; i++) {
        int fd;
        b->px[i] = share_new((size_t)pw * ph * 4, &fd);
        if (!b->px[i]) {
            fprintf(stderr, "aura: out of memory for a window\n");
            exit(1);
        }
        send_(C_BUFFER, w->id, i, pw, ph, 0, NULL, 0, fd);
        close(fd);
    }
}

static struct win *find(int id) {
    for (struct win *w = wins; w; w = w->next)
        if (w->id == id) return w;
    return NULL;
}

static struct image *hl_screen;  // stands for the screen in tests

void app_connect(const char *app) {
    static bool started;
    if (started) return;
    started = true;
    signal(SIGPIPE, SIG_IGN);
    hl_out = getenv("AURA_HEADLESS");
    headless = hl_out != NULL;
    prefs_load();
    prefs_saved = settings_saved;
    if (headless) P.anim = 0;
    if (!headless) {
        struct sockaddr_un sa = { .sun_family = AF_UNIX };
        const char *p = getenv("AURA_SOCKET");
        snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", p ? p : AURA_SOCK);
        sock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (sock < 0 || connect(sock, (void *)&sa, sizeof(sa))) {
            fprintf(stderr, "%s: the desktop is not running (%s)\n", app, strerror(errno));
            exit(1);
        }
        send_(C_HELLO, 0, 0, 0, 0, 0, app, strlen(app), -1);
    } else {
        const char *g = getenv("AURA_SIZE");
        if (g) sscanf(g, "%fx%f@%f", &hl_w, &hl_h, &scale);
        if ((g = getenv("AURA_SCREEN_PICTURE"))) hl_screen = image_load(g);
    }
}

struct win *win_open(
    const char *title, const char *app, int w, int h, int flags, void (*frame)(struct ui *, void *), void *data) {
    app_connect(app);
    struct win *n = calloc(1, sizeof(*n));
    n->b = calloc(1, sizeof(*n->b));
    n->id = next_id++;
    n->frame = frame;
    n->data = data;
    n->alpha = flags & W_ALPHA;
    n->w_flags = flags;
    snprintf(n->title, sizeof(n->title), "%s", title);
    n->next = wins;
    wins = n;
    n->ui.win = n;
    n->ui.mx = n->ui.my = -100;
    n->dirty = true;
    if (headless) {
        if (hl_w <= 0) {
            hl_w = w;
            hl_h = h;
        }
        n->focused = true;
        n->ui.state = 1;
        n->ui.inset_r = 104;
        n->b->ready = true;
        n->b->w = (n->next ? w : hl_w) * scale;
        n->b->h = (n->next ? h : hl_h) * scale;
        n->b->px[0] = calloc((size_t)n->b->w * n->b->h, 4);
    } else {
        char d[256];
        int l = snprintf(d, 128, "%s", title) + 1;
        l = MIN(l, 128);
        l += snprintf(d + l, 64, "%s", app);
        send_(C_OPEN, n->id, w, h, flags, 0, d, l, -1);
    }
    return n;
}

void win_title(struct win *w, const char *t) {
    if (!strcmp(w->title, t)) return;
    snprintf(w->title, sizeof(w->title), "%s", t);
    send_(C_TITLE, w->id, 0, 0, 0, 0, w->title, strlen(w->title), -1);
}

void win_close(struct win *w) { w->closing = true; }
void win_redraw(struct win *w) { w->dirty = true; }

void all_dirty(void) {
    for (struct win *w = wins; w; w = w->next) w->dirty = true;
}

void win_state(struct win *w, int what) { send_(C_STATE, w->id, what, 0, 0, 0, NULL, 0, -1); }

void app_quit(int st) {
    quit = true;
    status = st;
}

void app_hold(bool on) { held = on; }
void app_theme_changed(void (*fn)(void)) { on_theme = fn; }

void app_watch(int fd, void (*fn)(int, void *), void *data) {
    for (int i = 0; i < nwatch; i++)
        if (watch[i].fd == fd) {
            if (fn) {
                watch[i].fn = fn;
                watch[i].data = data;
            } else watch[i] = watch[--nwatch];
            return;
        }
    if (fn && nwatch < LEN(watch)) {
        watch[nwatch].fd = fd;
        watch[nwatch].fn = fn;
        watch[nwatch++].data = data;
    }
}

static bool after(void *p) {  // what the title bar asked for during the frame
    struct win *w = p;
    struct ui *u = &w->ui;
    if (u->want) {
        send_(u->want == 1 ? C_DRAG : C_STATE, w->id, u->want == 3 ? 4 : u->want, 0, 0, 0, NULL, 0, -1);
        if (u->want == 1) u->down = false;
        u->want = 0;
    }
    return !w->closing;
}

static bool damage(const u32 *a, const u32 *b, int w, int h, int box[4]) {
    int y0 = 0, y1 = h;
    size_t l = (size_t)w * 4;
    while (y0 < h && !memcmp(a + (size_t)y0 * w, b + (size_t)y0 * w, l)) y0++;
    if (y0 == h) return false;
    while (!memcmp(a + (size_t)(y1 - 1) * w, b + (size_t)(y1 - 1) * w, l)) y1--;
    int x0 = w, x1 = 0;
    for (int y = y0; y < y1; y++) {
        const u32 *p = a + (size_t)y * w, *q = b + (size_t)y * w;
        int x = 0;
        while (x + 16 <= x0 && !memcmp(p + x, q + x, 64)) x += 16;
        while (x < x0 && p[x] == q[x]) x++;
        x0 = MIN(x0, x);
        x = w;
        while (x - 16 >= x1 && !memcmp(p + x - 16, q + x - 16, 64)) x -= 16;
        while (x > x1 && p[x - 1] == q[x - 1]) x--;
        x1 = MAX(x1, x);
    }
    box[0] = x0;
    box[1] = y0;
    box[2] = x1;
    box[3] = y1;
    return true;
}

static void draw(struct win *w) {
    struct wbuf *b = w->b;
    if (!b->px[b->back]) return;
    struct canvas c = canvas_for(b->px[b->back], b->w, b->h, b->w, scale);
    int cur = w->ui.cursor;
    w->dirty = false;
    ui_run(&w->ui, &c, w->alpha ? 0 : T.bg, &b->q, w->frame, w->data, after, w);
    if (w->ui.cursor != cur) send_(C_CURSOR, w->id, w->ui.cursor, 0, 0, 0, NULL, 0, -1);
    if (headless || w->closing) return;
    int box[4] = { 0, 0, b->w, b->h };
    if (b->shown && !damage(b->px[b->back], b->px[!b->back], b->w, b->h, box)) return;
    send_(C_COMMIT, w->id, b->back, 0, 0, 0, box, sizeof(box), -1);
    b->back = !b->back;
    b->shown = true;
    b->ready = false;
}

static void take_clip(int fd, int n) {
    if (fd < 0) return;
    char *t = malloc(n + 1);
    ssize_t r = 0, o = 0;
    while (o < n && (r = pread(fd, t + o, n - o, o)) > 0) o += r;
    t[o] = 0;
    free(clip_text);
    clip_text = t;
    close(fd);
}

static volatile int captured, told_boxes;
static struct box boxes[64];
static int nboxes;

static bool handle(void) {  // false: connection lost
    static char mb[MSG_MAX + 8] __attribute__((aligned(8)));
    struct msg *m = (void *)mb;
    int fd, r;
    while ((r = msg_recv(sock, m, &fd)) > 0) {
        struct win *w = m->win ? find(m->win) : NULL;
        switch (m->type) {
        case S_HELLO:
            scr_w = m->a;
            scr_h = m->b;
            scale = m->x;
            break;
        case S_THEME:
            prefs_load();
            if (on_theme) on_theme();
            for (w = wins; w; w = w->next) { w->dirty = true; }
            break;
        case S_CONFIGURE:
            if (w) {
                if (m->x > 0) scale = m->x;
                w->maximized = m->c & 2;
                w->full = m->c & 4;
                w->focused = m->c & 1;
                w->ui.state = m->c;
                if (m->len >= 8) {
                    memcpy(&w->ui.inset_l, m->data, 4);
                    memcpy(&w->ui.inset_r, m->data + 4, 4);
                }
                size_buffers(w, m->a, m->b);
                w->dirty = true;
                w->b->ready = true;
            }
            break;
        case S_FRAME:
            if (w) w->b->ready = true;
            break;
        case S_CLIP:
            take_clip(fd, m->a);
            fd = -1;
            break;
        case S_CAPTURED: captured = m->a ? 1 : -1; break;
        case S_WINDOWS:
            nboxes = CLAMP(m->a, 0, MIN(LEN(boxes), (int)(m->len / sizeof(*boxes))));
            memcpy(boxes, m->data, nboxes * sizeof(*boxes));
            told_boxes = 1;
            break;
        case S_FOCUS:
            if (w) {
                w->focused = m->a;
                w->ui.state = (w->ui.state & ~1) | (m->a ? 1 : 0);
                w->dirty = true;
                if (!m->a) {
                    w->ui.down = false;
                    w->ui.active = 0;
                }
            }
            break;
        case S_CLOSE:
            if (w && (!w->may_close || w->may_close(w->data))) w->closing = true;
            else if (w) w->dirty = true;
            break;
        default:
            if (w)
                evq_push(&w->b->q,
                    (struct ev){ m->type, m->a, m->b, m->c, m->d, m->x, m->y, m->len ? strdup(m->data) : NULL });
        }
        if (fd >= 0) close(fd);
    }
    return r == 0;
}

static void reap(void) {
    for (struct win **p = &wins; *p;) {
        struct win *w = *p;
        if (!w->closing) {
            p = &w->next;
            continue;
        }
        *p = w->next;
        send_(C_CLOSE, w->id, 0, 0, 0, 0, NULL, 0, -1);
        if (!headless) drop_buffers(w->b);
        else free(w->b->px[0]);
        for (int i = 0; i < w->b->q.n; i++) free(w->b->q.e[i].data);
        free(w->b->q.e);
        free(w->b);
        ui_forget(&w->ui);
        free(w);
    }
}

static void wait_events(double max) {
    struct pollfd p[LEN(watch) + 1];
    int n = 0;
    if (sock >= 0) p[n++] = (struct pollfd){ sock, POLLIN, 0 };
    int base = n, nw = nwatch;
    for (int i = 0; i < nw; i++) p[n++] = (struct pollfd){ watch[i].fd, POLLIN, 0 };
    int r = poll(p, n, max < 0 ? -1 : (int)ceil(max * 1000));
    if (r <= 0) return;
    for (int i = 0; i < nw; i++)
        if (p[base + i].revents)
            for (int k = 0; k < nwatch; k++)
                if (watch[k].fd == p[base + i].fd) {
                    watch[k].fn(watch[k].fd, watch[k].data);
                    break;
                }
}

// ---- headless: a small script drives the window, for tests and pictures -------------------------
static void hl_event(struct ev e) {
    struct win *w = wins;
    if (!w) {
        free(e.data);
        return;
    }
    evq_push(&w->b->q, e);
    draw(w);
    reap();
}

static void hl_shot(const char *path) {
    struct win *w = wins;
    if (!w) return;
    draw(w);
    struct image m = { w->b->w, w->b->h, w->b->px[0] };
    if (w->alpha)
        for (int i = 0; i < m.w * m.h; i++) m.px[i] = over(0xFF1B2030, m.px[i]);
    image_save_png(&m, path);
}

static int run_script(void) {
    const char *s = getenv("AURA_SCRIPT");
    char cmd[1024];
    if (wins) {
        draw(wins);
        draw(wins);
    }
    while (s && *s && (wins || held) && !quit) {
        while (*s == ' ' || *s == ';' || *s == '\n') s++;
        int n = 0;
        for (; *s && *s != ';' && *s != '\n'; s++) {
            if (*s == '\\' && s[1] == ';') s++;
            if (n < (int)sizeof(cmd) - 1) cmd[n++] = *s;
        }
        cmd[n] = 0;
        float x = 0, y = 0;
        char a[1024] = "";
        static struct ui none;
        struct ui *u = wins ? &wins->ui : &none;
        if (sscanf(cmd, "move %f %f", &x, &y) == 2) hl_event((struct ev){ .type = S_MOTION, .x = x, .y = y });
        else if (sscanf(cmd, "click %f %f", &x, &y) == 2 || sscanf(cmd, "double %f %f", &x, &y) == 2 ||
            sscanf(cmd, "right %f %f", &x, &y) == 2) {
            int b = *cmd == 'r' ? 2 : 1;
            hl_event((struct ev){ .type = S_MOTION, .x = x, .y = y });
            if (wins) hl_event((struct ev){ .type = S_BUTTON, .a = b, .b = 1, .x = x, .y = y, .d = *cmd == 'd' });
            if (wins) hl_event((struct ev){ .type = S_BUTTON, .a = b, .x = x, .y = y });
        } else if (sscanf(cmd, "drag %f %f %f %f", &x, &y, &u->press_x, &u->press_y) == 4) {
            float x1 = u->press_x, y1 = u->press_y;
            hl_event((struct ev){ .type = S_MOTION, .x = x, .y = y });
            hl_event((struct ev){ .type = S_BUTTON, .a = 1, .b = 1, .x = x, .y = y });
            for (int i = 1; i <= 8 && wins; i++)
                hl_event((struct ev){ .type = S_MOTION, .x = x + (x1 - x) * i / 8, .y = y + (y1 - y) * i / 8 });
            if (wins) hl_event((struct ev){ .type = S_BUTTON, .a = 1, .x = x1, .y = y1 });
        } else if (sscanf(cmd, "scroll %f", &y) == 1) hl_event((struct ev){ .type = S_WHEEL, .y = y });
        else if (!strncmp(cmd, "type ", 5))
            for (const char *p = cmd + 5; *p && wins;) {
                u32 cp;
                p += utf8_get(p, &cp);
                hl_event((struct ev){ .type = S_KEY, .a = 200, .b = cp < 128 && isupper(cp) ? M_SHIFT : 0, .c = cp });
            }
        else if (sscanf(cmd, "key %1000s", a) == 1) {
            int k, m;
            u32 ch;
            if (!key_parse(a, &k, &m, &ch)) {
                fprintf(stderr, "headless: unknown key %s\n", a);
                return 1;
            }
            hl_event((struct ev){ .type = S_KEY, .a = k, .b = m, .c = ch });
        } else if (sscanf(cmd, "wait %f", &x) == 1) {
            double end = now_s() + x;
            while ((wins || held) && now_s() < end) {
                wait_events(MIN(0.05, end - now_s()));
                if (wins) draw(wins);
                reap();
            }
        } else if (sscanf(cmd, "shot %1000s", a) == 1) hl_shot(a);
#ifdef VX_HOST
        else if (sscanf(cmd, "list %1000s", a) == 1) {  // what is written and what can be clicked in the next picture
            ui_list = fopen(a, "w");
            if (wins) draw(wins);
            if (ui_list) fclose(ui_list);
            ui_list = NULL;
        }
#endif
        else if (sscanf(cmd, "clip %1000s", a) == 1) {
            FILE *f = fopen(a, "w");
            if (f) {
                fputs(clipboard_get(), f);
                fclose(f);
            }
        } else if (sscanf(cmd, "setclip %1000s", a) == 1) {
            size_t n;
            char *t = read_file(a, &n);
            if (t) clipboard_set(t, n);
            free(t);
        } else if (!strncmp(cmd, "drop ", 5))
            hl_event((struct ev){ .type = S_DROP, .data = strdup(cmd + 5), .x = u->mx, .y = u->my });
        else if (*cmd) {
            fprintf(stderr, "headless: unknown command: %s\n", cmd);
            return 1;
        }
    }
    if (*hl_out) hl_shot(hl_out);
    while (wins) {
        wins->closing = true;
        reap();
    }
    return status;
}

int app_run(void) {
    if (headless) return run_script();
    while ((wins || held) && !quit) {
        double t = now_s(), next = -1;
        for (struct win *w = wins; w; w = w->next) {
            bool due = w->dirty || w->b->q.n || (w->ui.wake && w->ui.wake <= t);
            if (due && w->b->ready) next = 0;
            else if (w->ui.wake && w->b->ready) next = next < 0 ? w->ui.wake - t : MIN(next, w->ui.wake - t);
        }
        wait_events(next);
        if (!handle()) {
            fprintf(stderr, "aura: the desktop closed the connection\n");
            return 1;
        }
        t = now_s();
        for (struct win *w = wins; w; w = w->next)
            if (w->b->ready && (w->dirty || w->b->q.n || (w->ui.wake && w->ui.wake <= t + 0.001))) draw(w);
        reap();
    }
    return status;
}

// ---- services of the desktop --------------------------------------------------------------------
void clipboard_set(const char *s, int n) {
    if (n < 0) n = strlen(s);
    char *t = malloc(n + 1);
    memcpy(t, s, n);
    t[n] = 0;
    free(clip_text);
    clip_text = t;
    if (sock < 0) return;
    int fd = memfd_create("clip", MFD_CLOEXEC);
    if (fd < 0) return;
    int o = 0;
    while (o < n) {
        ssize_t r = write(fd, s + o, n - o);
        if (r <= 0) break;
        o += r;
    }
    send_(C_COPY, 0, n, 0, 0, 0, NULL, 0, fd);
    close(fd);
}

const char *clipboard_get(void) { return clip_text ? clip_text : ""; }

void notify(const char *title, const char *txt, const char *ic) {
    char d[1024];
    int n = snprintf(d, 200, "%s", title) + 1;
    n = MIN(n, 200);
    int k = snprintf(d + n, 700, "%s", txt ? txt : "") + 1;
    n += MIN(k, 700);
    n += snprintf(d + n, 40, "%s", ic ? ic : "info") + 1;
    if (headless) fprintf(stderr, "notify: %s: %s\n", title, txt ? txt : "");
    else desktop_call(C_NOTIFY, 0, 0, d, n, -1);
}

void launch(const char *cmd) {
    if (headless) fprintf(stderr, "launch: %s\n", cmd);
    else if (desktop_call(C_LAUNCH, 0, 0, cmd, strlen(cmd), -1)) {
        if (!fork()) {
            setsid();
            execl("/bin/sh", "sh", "-c", cmd, NULL);
            _exit(127);
        }
    }
}

static char *quoted(const char *p) {
    static char b[PATH_MAX * 2];
    int n = 0;
    b[n++] = '\'';
    for (; *p && n < (int)sizeof(b) - 6; p++)
        if (*p == '\'') {
            memcpy(b + n, "'\\''", 4);
            n += 4;
        } else b[n++] = *p;
    b[n++] = '\'';
    b[n] = 0;
    return b;
}

void open_file(const char *path) {
    struct stat st;
    if (stat(path, &st)) return;
    const struct app *a = S_ISDIR(st.st_mode) ? app_find("files") : app_for_file(path);
    if (!a && st.st_size < 4 << 20) {
        char b[1024];
        int f = open(path, O_RDONLY | O_CLOEXEC);
        ssize_t n = f >= 0 ? read(f, b, sizeof(b)) : 0;
        if (f >= 0) close(f);
        if (n >= 0 && !memchr(b, 0, n)) a = app_find("editor");
    }
    if (!a) {
        notify("No app for this file", short_path(path), "file");
        return;
    }
    char c[PATH_MAX * 2 + 64];
    snprintf(c, sizeof(c), "%s %s", a->id, quoted(path));
    launch(c);
}

void play_sound(const char *name) {
#ifdef VX_HOST
    if (getenv("VX_SOUND")) fprintf(stderr, "sound: %s\n", name);
#endif
    desktop_call(C_SOUND, 0, 0, name, strlen(name), -1);
}

static bool await(volatile int *flag) {
    double end = now_s() + 2;
    while (!*flag && now_s() < end) {
        struct pollfd q = { sock, POLLIN, 0 };
        poll(&q, 1, 100);
        if (!handle()) return false;
    }
    return *flag;
}

struct image *capture_screen(int x, int y, int w, int h, bool pointer) {
    if (hl_screen) {
        struct image *m = image_new(w > 0 ? w : hl_screen->w, w > 0 ? h : hl_screen->h);
        if (w <= 0) x = y = 0;
        for (int j = 0; m && j < MIN(m->h, hl_screen->h - y); j++)
            memcpy(m->px + (size_t)j * m->w, hl_screen->px + (size_t)(y + j) * hl_screen->w + x,
                (size_t)MIN(m->w, hl_screen->w - x) * 4);
        return m;
    }
    // the same memory again for the next picture, for films
    if (sock < 0) return NULL;
    if (w <= 0) {
        captured = 0;
        x = y = 0;
        double end = now_s() + 2;
        while (!scr_w && now_s() < end) {
            struct pollfd q = { sock, POLLIN, 0 };
            poll(&q, 1, 100);
            if (!handle()) return NULL;
        }
        w = scr_w;
        h = scr_h;
    }
    static int fd = -1;
    static size_t n;
    static u32 *p;
    size_t need = (size_t)w * h * 4;
    if (need != n && p) {
        munmap(p, n);
        close(fd);
        p = NULL;
    }
    n = need;
    if (!p && !(p = share_new(n, &fd))) return NULL;
    captured = 0;
    send_(C_CAPTURE, pointer, x, y, w, h, NULL, 0, fd);
    await(&captured);
    struct image *m = captured > 0 ? image_new(w, h) : NULL;
    if (m) memcpy(m->px, p, n);
    return m;
}

void capture_without_me(bool on) { desktop_call(C_HIDE, on, 0, NULL, 0, -1); }

int screen_windows(struct box *b, int max) {
    if (sock < 0) {
        if (hl_screen && max > 1) {
            b[0] = (struct box){ 100, 100, 400, 300 };
            b[1] = (struct box){ 300, 200, 700, 500 };
            return 2;
        }
        return 0;
    }
    nboxes = 0;
    told_boxes = 0;
    send_(C_WINDOWS, 0, 0, 0, 0, 0, NULL, 0, -1);
    if (!await(&told_boxes)) return 0;
    int n = MIN(nboxes, max);
    memcpy(b, boxes, n * sizeof(*b));
    return n;
}
