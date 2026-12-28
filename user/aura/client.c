// SPDX-License-Identifier: GPL-3.0-or-later
// Windows of an app: connection to the desktop, painting of what has changed, and a headless mode that draws into a
// picture for tests.
#include "proto.h"

struct wbuf {
    u8 *mem;  // the strips, shared with the desktop
    size_t size;
    int fd, w, h, n;
    struct strip *s, *old;  // old: replaced, but the desktop may still be drawing them
    u64 *sum;               // what the strips show
    int nold;
    bool ready, waiting, grown;  // waiting: the desktop has not shown the last picture yet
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
    if (b->mem) {
        munmap(b->mem, b->size);
        close(b->fd);
    }
    free(b->s);
    free(b->old);
    free(b->sum);
    b->mem = NULL;
    b->s = b->old = NULL;
    b->sum = NULL;
    b->n = b->nold = 0;
    b->size = 0;
}

static void no_memory(void) {
    fprintf(stderr, "aura: out of memory for a window\n");
    exit(1);
}

static void size_buffers(struct win *w, int pw, int ph) {
    struct wbuf *b = w->b;
    if (b->n && b->w == pw && b->h == ph) return;
    int n = (ph + STRIP - 1) / STRIP;
    struct strip *s = calloc(n, sizeof(*s)), *old = calloc(b->nold + b->n + n, sizeof(*old));
    u64 *sum = calloc(n, sizeof(*sum));
    if (!s || !old || !sum) no_memory();
    if (b->nold) memcpy(old, b->old, b->nold * sizeof(*old));
    for (int i = 0; i < b->n; i++)
        if (b->s[i].len) old[b->nold++] = b->s[i];
    free(b->s);
    free(b->old);
    free(b->sum);
    b->s = s;
    b->old = old;
    b->sum = sum;
    b->n = n;
    b->w = pw;
    b->h = ph;
}

static int by_place(const void *a, const void *b) {
    const struct strip *x = a, *y = b;
    return (x->off > y->off) - (x->off < y->off);
}

// Room for a strip in the first gap that is large enough; the memory grows when there is none.
static u32 strip_place(struct wbuf *b, struct strip *used, int *n, size_t len) {
    size_t at = 0;
    int i = 0;
    len = (len + 15) & ~15ul;
    for (; i < *n; i++) {
        if (used[i].off >= at + len) break;
        at = MAX(at, used[i].off + ((used[i].len + 15) & ~15ul));
    }
    memmove(used + i + 1, used + i, (*n - i) * sizeof(*used));
    used[i] = (struct strip){ at, len };
    ++*n;
    if (at + len > b->size) {
        size_t size = (at + len + (at + len) / 8 + 16384 + 4095) & ~4095ul;
        if (!b->mem) {
            b->mem = share_open(size, &b->fd);
            if (!b->mem) no_memory();
        } else {
            munmap(b->mem, b->size);
            if (ftruncate(b->fd, size) ||
                (b->mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0)) == MAP_FAILED)
                no_memory();
        }
        b->size = size;
        b->grown = true;
    }
    return at;
}

// what is different between the new pixels and the strip that is there now
static void difference(const struct wbuf *b, const u32 *px, int rows, struct strip s, struct news *d) {
    int x0 = b->w, x1 = 0, y0 = rows, y1 = 0, w = b->w;
    u32 *tmp = s.len ? malloc((size_t)w * 4) : NULL;
    for (int y = 0; tmp && y < rows; y++) {
        const u32 *p = px + (size_t)y * w, *q = strip_row(b->mem, b->size, s, w, y, 0, w, tmp);
        if (!memcmp(p, q, (size_t)w * 4)) continue;
        y0 = MIN(y0, y);
        y1 = y + 1;
        int x = 0;
        while (x + 16 <= x0 && !memcmp(p + x, q + x, 64)) x += 16;
        while (x < x0 && p[x] == q[x]) x++;
        x0 = MIN(x0, x);
        x = w;
        while (x - 16 >= x1 && !memcmp(p + x - 16, q + x - 16, 64)) x -= 16;
        while (x > x1 && p[x - 1] == q[x - 1]) x--;
        x1 = MAX(x1, x);
    }
    if (!tmp) x0 = y0 = 0, x1 = w, y1 = rows;
    free(tmp);
    d->x0 = x0;
    d->x1 = MAX(x1, x0);
    d->y0 = y0;
    d->y1 = MAX(y1, y0);
}

static void tidy(struct wbuf *b, struct news *nw, int *n) {  // smaller memory when most of it is not needed any more
    size_t live = 0;
    for (int i = 0; i < b->n; i++) live += (b->s[i].len + 15) & ~15ul;
    struct news all[512];
    if (b->size < 384 << 10 || b->size < live * 3 || b->n > LEN(all)) return;
    int fd;
    size_t size = (live + live / 8 + 16384 + 4095) & ~4095ul, at = 0;
    u8 *mem = share_open(size, &fd);
    if (!mem) return;
    int k = 0;
    for (int i = 0; i < b->n; i++) {
        memcpy(mem + at, b->mem + b->s[i].off, b->s[i].len);
        all[i] = (struct news){ .at = i };
        if (k < *n && nw[k].at == i) all[i] = nw[k++];
        all[i].s = b->s[i] = (struct strip){ at, b->s[i].len };
        at += (b->s[i].len + 15) & ~15ul;
    }
    memcpy(nw, all, b->n * sizeof(*nw));
    *n = b->n;
    munmap(b->mem, b->size);
    close(b->fd);
    b->mem = mem;
    b->fd = fd;
    b->size = size;
    b->nold = 0;
    b->grown = true;
}

static u32 *px;   // a strip while it is painted,
static u8 *out;   // the same one packed
static int room;  // pixels

static void paint_rest(void) { free(px), free(out), px = NULL, out = NULL, room = 0; }

// Paints the strips of the window that look different now, and tells the desktop.
static void paint(struct win *w, const struct rec *k) {
    struct wbuf *b = w->b;
    int nu = 0, nn = 0;
    struct strip *used = NULL;
    struct news *nw = NULL;
    for (int i = 0; i < b->n; i++) {
        int y0 = i * STRIP, rows = MIN(STRIP, b->h - y0);
        u64 sum = rec_sum(k, y0, y0 + rows);
        if (b->s[i].len && sum == b->sum[i]) continue;
        if (b->w > room) {
            room = b->w;
            free(px);
            free(out);
            px = malloc((size_t)room * STRIP * 4);
            out = malloc(strip_room(room));
            if (!px || !out) no_memory();
        }
        memset(px, 0, (size_t)b->w * rows * 4);
        rec_paint(k, px, b->w, b->h, y0, y0 + rows);
        size_t len = strip_pack(px, b->w, rows, out);
        b->sum[i] = sum;
        if (b->s[i].len == len && !memcmp(b->mem + b->s[i].off, out, len)) continue;
        if (!used) {  // the first one: which parts of the memory are taken
            used = malloc((b->n * 2 + b->nold + 1) * sizeof(*used));
            nw = malloc(b->n * sizeof(*nw));
            b->old = realloc(b->old, (b->nold + b->n) * sizeof(*b->old));
            if (!used || !nw || !b->old) no_memory();
            memcpy(used, b->old, b->nold * sizeof(*used));
            nu = b->nold;
            for (int j = 0; j < b->n; j++)
                if (b->s[j].len) used[nu++] = b->s[j];
            qsort(used, nu, sizeof(*used), by_place);
        }
        struct news *d = &nw[nn++];
        d->at = i;
        difference(b, px, rows, b->s[i], d);
        if (b->s[i].len) b->old[b->nold++] = b->s[i];
        u32 at = strip_place(b, used, &nu, len);
        memcpy(b->mem + at, out, len);
        d->s = b->s[i] = (struct strip){ at, len };
    }
    if (nn) {
        tidy(b, nw, &nn);
        if (b->grown) send_(C_BUFFER, w->id, b->size, 0, 0, 0, NULL, 0, b->fd);
        b->grown = false;
        send_(C_COMMIT, w->id, b->w, b->h, 0, 0, nw, nn * sizeof(*nw), -1);
        b->waiting = sock >= 0;
        b->ready = !b->waiting;
    }
    if (sock < 0) b->nold = 0;
    free(used);
    free(nw);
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
        size_buffers(n, (n->next ? w : hl_w) * scale, (n->next ? h : hl_h) * scale);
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

void win_state(struct win *w, int what) {
    if (headless) w->ui.state ^= what == 3 ? 4 : what == 2 ? 2 : 0;
    send_(C_STATE, w->id, what, 0, 0, 0, NULL, 0, -1);
}

void win_keys(struct win *w) { send_(C_STATE, w->id, 6, 0, 0, 0, NULL, 0, -1); }
void win_least(struct win *w, int lw, int lh) { send_(C_STATE, w->id, 7, lw, lh, 0, NULL, 0, -1); }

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

#ifdef VX_HOST
static struct image *direct;  // tests compare what is painted in strips with the same window drawn at once
#endif

static void draw(struct win *w) {
    static struct rec rec;
    struct wbuf *b = w->b;
    if (!b->n) return;
    struct canvas c = rec_begin(&rec, b->w, b->h, scale);
#ifdef VX_HOST
    if (headless && getenv("AURA_DIRECT")) {
        rec_end(&rec);
        image_free(direct);
        direct = image_new(b->w, b->h);
        c = image_canvas(direct, scale);
        w->dirty = false;
        ui_run(&w->ui, &c, w->alpha ? 0 : T.bg, &b->q, w->frame, w->data, after, w);
        return;
    }
#endif
    int cur = w->ui.cursor;
    w->dirty = false;
    ui_run(&w->ui, &c, w->alpha ? 0 : T.bg, &b->q, w->frame, w->data, after, w);
    if (w->ui.cursor != cur) send_(C_CURSOR, w->id, w->ui.cursor, 0, 0, 0, NULL, 0, -1);
    if (!w->closing) paint(w, &rec);
    rec_end(&rec);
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
static void (*on_media)(int, int);
static struct box boxes[64];
static int nboxes;

static void held_key(struct win *w, int k, bool down) {
    u8 bit = 1 << (k & 7), *h = &w->ui.held[k >> 3 & 31];
    *h = down ? *h | bit : *h & ~bit;
    if (down) w->ui.tapped[k >> 3 & 31] |= bit;
    w->dirty = true;
}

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
                w->b->ready = !w->b->waiting;
            }
            break;
        case S_FRAME:
            if (w) {
                w->b->ready = w->b->n > 0;
                w->b->waiting = false;
                w->b->nold = 0;
            }
            break;
        case S_CLIP:
            take_clip(fd, m->a);
            fd = -1;
            break;
        case S_CAPTURED: captured = m->a ? 1 : -1; break;
        case S_MEDIA:
            if (on_media) on_media(m->a, m->b);
            for (w = wins; w; w = w->next) w->dirty = true;
            break;
        case S_WINDOWS:
            nboxes = CLAMP(m->a, 0, MIN(LEN(boxes), (int)(m->len / sizeof(*boxes))));
            memcpy(boxes, m->data, nboxes * sizeof(*boxes));
            told_boxes = 1;
            break;
        case S_HELD:
            if (w) held_key(w, m->a, m->b);
            break;
        case S_FOCUS:
            if (w) {
                memset(w->ui.held, 0, sizeof(w->ui.held));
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
        drop_buffers(w->b);
        for (int i = 0; i < w->b->q.n; i++) free(w->b->q.e[i].data);
        free(w->b->q.e);
        free(w->b);
        ui_forget(&w->ui);
        free(w);
    }
}

int malloc_trim(size_t keep);  // user/lib/heap.c

static void wait_events(double max) {
    struct pollfd p[LEN(watch) + 1];
    if (max < 0 || max > 0.2) {  // nothing to do for a while
        paint_rest();
#ifndef VX_HOST
        malloc_trim(8192);
#endif
    }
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
    struct wbuf *b = w->b;
    struct image *m = image_new(b->w, b->h);
    size_t used = 0;
    for (int y = 0; m && y < m->h; y++) {
        u32 *d = m->px + (size_t)y * m->w;
        const u32 *p = strip_row(b->mem, b->size, b->s[y / STRIP], b->w, y % STRIP, 0, b->w, d);
        if (p != d) memcpy(d, p, (size_t)m->w * 4);
        for (int x = 0; w->alpha && x < m->w; x++) d[x] = over(0xFF1B2030, d[x]);
        if (!(y % STRIP)) used += b->s[y / STRIP].len;
    }
#ifdef VX_HOST
    if (direct && m)
        for (int i = 0; i < m->w * m->h; i++) m->px[i] = w->alpha ? over(0xFF1B2030, direct->px[i]) : direct->px[i];
#endif
    if (getenv("AURA_SIZES"))
        fprintf(stderr, "picture: %d x %d, %zu kB packed, %zu kB shared\n", b->w, b->h, used >> 10, b->size >> 10);
    if (m) image_save_png(m, path);
    image_free(m);
}

#ifdef VX_HOST
// "click @Save", "right @letter.txt", "double @Notes#2": the place of a control by its name instead of two numbers
static void by_name(char *cmd, size_t size) {
    char *at = strstr(cmd, " @"), file[] = "/tmp/aura-list-XXXXXX", *end, *sv, *t;
    int f = at && wins ? mkstemp(file) : -1, best = 0, nth = 1;
    if (f < 0) return;
    close(f);
    if ((end = strrchr(at, '#')) && end > at + 2 && isdigit((u8)end[1]) && !end[2]) nth = end[1] - '0', *end = 0;
    if ((ui_list = fopen(file, "w"))) {
        ui_tips = true;
        draw(wins);
        ui_tips = false;
        fclose(ui_list);
    }
    ui_list = NULL;
    t = read_file(file, NULL);
    unlink(file);
    const char *want = at + 2;
    float bx = 0, by = 0;
    int left = 0;
    for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) {
        float x, y, w, h;
        char kind[32];
        int n = 0;
        if (sscanf(l, "%f\t%f\t%f\t%f\t%31[^\t]\t%n", &x, &y, &w, &h, kind, &n) < 5 || !n) continue;
        const char *a = l + n, *bar = strchr(a, '|'), *sp = strchr(a, ' ');
        bool text = !strcmp(kind, "written");
        int k = !strcmp(a, want) || (bar && !strcmp(bar + 1, want)) || (sp && !strcmp(sp + 1, want)) ? 4
            : strstr(a, want)                                                                        ? 2
                                                                                                     : 0;
        if (k && text) k--;
        if (!k || k < best) continue;
        if (k > best) best = k, left = nth;
        if (left-- != 1) continue;
        bx = text ? x + 4 : x + w / 2;
        by = text ? y + 8 : y + h / 2;
    }
    free(t);
    if (best && left <= 0) snprintf(at, size - (at - cmd), " %.1f %.1f", bx, by);
}
#endif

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
#ifdef VX_HOST
        by_name(cmd, sizeof(cmd));
#endif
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
        } else if (sscanf(cmd, "hold %1000s %f", a, &x) == 2 || sscanf(cmd, "wait %f", &x) == 1) {
            double end = now_s() + x;
            int k = 0, m;  // several keys: hold left+space 0.5
            u32 ch;
            for (char *q = a, *e; *cmd == 'h' && *q && wins; q = e) {
                e = q + strcspn(q, "+");
                if (*e) *e++ = 0;
                if (key_parse(q, &k, &m, &ch)) held_key(wins, k, true);
            }
            while ((wins || held) && now_s() < end) {
                wait_events(MIN(0.05, end - now_s()));
                if (wins) draw(wins);
                reap();
            }
            if (*cmd == 'h' && wins) memset(wins->ui.held, 0, sizeof(wins->ui.held));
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
static void copy_out(const char *s, int n, int seconds) {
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
    send_(C_COPY, 0, n, seconds, 0, 0, NULL, 0, fd);
    close(fd);
}

void clipboard_set(const char *s, int n) { copy_out(s, n < 0 ? (int)strlen(s) : n, 0); }
void clipboard_secret(const char *s, int seconds) { copy_out(s, strlen(s), seconds); }

void media_keys(void (*fn)(int, int)) { on_media = fn; }

void media_state(int state, const char *title, const char *txt, int volume, bool tracks) {
    static char was[200];
    static int w[3];
    char d[200] = "";
    int n = MIN(snprintf(d, 96, "%s", title ? title : ""), 95) + 1;
    n += MIN(snprintf(d + n, 96, "%s", txt ? txt : ""), 95) + 1;
    if (w[0] == state && w[1] == volume && w[2] == tracks && !memcmp(was, d, sizeof(d))) return;
    memcpy(was, d, sizeof(d));
    w[0] = state;
    w[1] = volume;
    w[2] = tracks;
    if (sock >= 0) send_(C_MEDIA, 0, state, volume, tracks, 0, d, n, -1);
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
