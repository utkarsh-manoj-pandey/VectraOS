// SPDX-License-Identifier: GPL-3.0-or-later
// The desktop process: screen, compositor, event loop, connections to the apps, window management, keyboard and mouse.
// Everything runs in one thread; only wallpapers and sounds are computed next to it.
#include "server.h"
#include "userenv.h"
#include <emmintrin.h>
#include <grp.h>
#include <pthread.h>

struct desk D;
bool headless;
int malloc_trim(size_t keep);  // user/lib/heap.c

static int in_fd = -1, hp_fd = -1, listen_fd = -1, wake_fd[2];
static struct vx_hotplug hp;

// ---- screen -------------------------------------------------------------------------------------
static struct {
    int fd;
    u8 *px;
    size_t len;
    struct vx_fbinfo i;
    bool swap;
} fb = { .fd = -1 };

// the pointer as it is on the screen
static struct {
    struct image *m;
    int hx, hy, x, y;
    bool on;
} cur;

static bool night_on;  // the colours are changed on their way to the screen
static __m128i night_k;

static bool screen_map(void) {
    if (fb.px) munmap(fb.px, fb.len);
    fb.px = NULL;
    if (ioctl(fb.fd, VXFB_INFO, &fb.i) || fb.i.bpp != 32) return false;
    fb.len = (size_t)fb.i.pitch * fb.i.height;
    fb.px = mmap(NULL, fb.len, PROT_READ | PROT_WRITE, MAP_SHARED, fb.fd, 0);
    fb.swap = fb.i.rs == 0;
    if (fb.px == MAP_FAILED) fb.px = NULL;
    return fb.px != NULL;
}

static bool screen_open(void) {
    const char *t = getenv("AURA_SCREEN");
    int w, h;
    if (t && sscanf(t, "%dx%d", &w, &h) == 2) {
        D.test = true;
        fb.i = (struct vx_fbinfo){ .width = w, .height = h, .pitch = w * 4, .bpp = 32, .rs = 16, .gs = 8 };
        fb.px = calloc(h, w * 4);
        return true;
    }
    fb.fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    return fb.fd >= 0 && screen_map();
}

static void put_row(u32 *d, const u32 *s, int n) {  // to the graphics memory, with the night light
    int i = 0;
    if (night_on) {
        const __m128i z = _mm_setzero_si128();
        for (; i + 4 <= n; i += 4) {
            __m128i v = _mm_loadu_si128((const __m128i *)(s + i)),
                    a = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(v, z), night_k), 8),
                    b = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(v, z), night_k), 8);
            _mm_storeu_si128((__m128i *)(d + i), _mm_packus_epi16(a, b));
        }
        u16 k[8];
        _mm_storeu_si128((__m128i *)k, night_k);
        for (; i < n; i++)
            d[i] = (s[i] & 255) * k[0] >> 8 | ((s[i] >> 8 & 255) * k[1] >> 8) << 8 |
                ((s[i] >> 16 & 255) * k[2] >> 8) << 16;
    } else memcpy(d, s, (size_t)n * 4);
    if (fb.swap)
        for (i = 0; i < n; i++) d[i] = (s[i] & 0xFF00FF00) | (s[i] >> 16 & 255) | (s[i] & 255) << 16;
}

static void present(struct box b) {  // copies from the back buffer, the pointer on top
    static u32 row[8192];
    b.x0 = MAX(b.x0, 0);
    b.y0 = MAX(b.y0, 0);
    b.x1 = MIN(b.x1, D.w);
    b.y1 = MIN(b.y1, D.h);
    int n = b.x1 - b.x0;
    if (n <= 0 || b.y1 <= b.y0) return;
    struct box c =
        cur.on && cur.m ? (struct box){ cur.x, cur.y, cur.x + cur.m->w, cur.y + cur.m->h } : (struct box){ 0 };
    int x0 = MAX(c.x0, b.x0), x1 = MIN(c.x1, b.x1);
    for (int y = b.y0; y < b.y1; y++) {
        const u32 *s = D.back->px + (size_t)y * D.w + b.x0;
        if (D.blank) {
            memset(row, 0, n * 4);
            s = row;
        } else if (x1 > x0 && y >= c.y0 && y < c.y1) {
            memcpy(row, s, (size_t)n * 4);
            span_over(row + (x0 - b.x0), cur.m->px + (size_t)(y - c.y0) * cur.m->w + (x0 - c.x0), x1 - x0, 255);
            s = row;
        }
        put_row((u32 *)(fb.px + (size_t)y * fb.i.pitch) + b.x0, s, n);
    }
    if (fb.i.needs_flush && fb.fd >= 0) {
        u32 r[4] = { b.x0, b.y0, n, b.y1 - b.y0 };
        ioctl(fb.fd, VXFB_FLUSH, r);
    }
}

static void cursor_update(void) {
    static int shape = -1;
    static char theme[24];
    static float size;
    static double spin;
    static int nx, ny;
    int want = D.busy > D.t && D.cursor == CUR_ARROW ? CUR_WAIT : D.cursor;
    float sz = P.cursor_size * D.s;
    if (want != shape || strcmp(theme, P.cursor) || size != sz || (want == CUR_WAIT && D.t - spin > 0.04) || !cur.m) {
        struct box o = { cur.x, cur.y, cur.x + (cur.m ? cur.m->w : 0), cur.y + (cur.m ? cur.m->h : 0) };
        image_free(cur.m);
        cur.m = cursor_draw(want, P.cursor, sz, (float)fmod(D.t * 6, 2 * M_PI), &cur.hx, &cur.hy);
        shape = want;
        snprintf(theme, sizeof(theme), "%s", P.cursor);
        size = sz;
        spin = D.t;
        nx = -9999;
        if (cur.on) present(o);
    }
    if (nx == D.mx && ny == D.my && cur.on) return;
    struct box a = { cur.x, cur.y, cur.x + cur.m->w, cur.y + cur.m->h };
    bool was = cur.on;
    nx = D.mx;
    ny = D.my;
    cur.x = nx - cur.hx;
    cur.y = ny - cur.hy;
    cur.on = true;
    struct box b = { cur.x, cur.y, cur.x + cur.m->w, cur.y + cur.m->h };
    if (was && a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1)
        present((struct box){ MIN(a.x0, b.x0), MIN(a.y0, b.y0), MAX(a.x1, b.x1), MAX(a.y1, b.y1) });
    else {
        if (was) present(a);
        present(b);
    }
}

// ---- damage: the parts of the screen that have to be drawn again --------------------------------
static struct box dmg[24];
static int ndmg;
static long area(struct box b) { return (long)(b.x1 - b.x0) * (b.y1 - b.y0); }

static struct box joined(struct box a, struct box b) {
    return (struct box){ MIN(a.x0, b.x0), MIN(a.y0, b.y0), MAX(a.x1, b.x1), MAX(a.y1, b.y1) };
}

static bool overlap(struct box a, struct box b) { return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1; }

void damage_box(int x0, int y0, int x1, int y1) {
    struct box b = { MAX(x0, 0), MAX(y0, 0), MIN(x1, D.w), MIN(y1, D.h) };
    if (b.x1 <= b.x0 || b.y1 <= b.y0) return;
    for (int i = 0; i < ndmg;) {
        struct box u = joined(dmg[i], b);
        if (area(u) <= area(dmg[i]) + area(b) + 4096 || ndmg == LEN(dmg)) {
            b = u;
            dmg[i] = dmg[--ndmg];
            i = 0;
        } else i++;
    }
    dmg[ndmg++] = b;
}

void damage_all(void) { damage_box(0, 0, D.w, D.h); }

// ---- wallpaper: a small version at once, the real one from a second thread ----------------------
struct wjob {
    int serial, w, h;
    char name[256];
    struct image *full, *small;
};

static int wall_serial, fade_left;
static struct image *fade_to;
static char wall_now[300];

static struct image *blurred(const struct image *m) {
    struct image *s = image_scaled(m, MAX(D.w / 4, 2), MAX(D.h / 4, 2));
    image_blur(s, MAX(6, D.h / 70));
    image_blur(s, MAX(4, D.h / 110));
    return s;
}

static void *wall_thread(void *a) {
    struct wjob *j = a;
    j->full = image_new(j->w, j->h);
    if (j->full) {
        wallpaper_draw(j->name, j->full);
        j->small = blurred(j->full);
    }
    draw_done();
    write(wake_fd[1], &j, sizeof(j));
    return NULL;
}

static void wall_start(void) {
    char key[300];
    snprintf(key, sizeof(key), "%s %d %dx%d", P.wallpaper, P.wall_fit, D.w, D.h);
    if (!strcmp(key, wall_now)) return;
    snprintf(wall_now, sizeof(wall_now), "%s", key);
    if (!D.wall || D.wall->w != D.w || D.wall->h != D.h) {
        image_free(D.wall);
        image_free(D.blur);
        image_free(fade_to);
        fade_to = NULL;
        struct image *s = image_new(MAX(D.w / 8, 2), MAX(D.h / 8, 2));
        if (strchr(P.wallpaper, '/')) {
            struct canvas c = image_canvas(s, 1);
            clear(&c, T.bg);
        } else wallpaper_draw(P.wallpaper, s);
        D.wall = image_scaled(s, D.w, D.h);
        D.blur = blurred(D.wall);
        image_free(s);
    }
    struct wjob *j = calloc(1, sizeof(*j));
    j->serial = ++wall_serial;
    j->w = D.w;
    j->h = D.h;
    snprintf(j->name, sizeof(j->name), "%s", P.wallpaper);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 512 << 10);
    pthread_t t;
    if (pthread_create(&t, &at, wall_thread, j)) { wall_thread(j); }
    pthread_attr_destroy(&at);
}

static void surfs_dirty(void) {
    for (int i = 0; i < D.nsurf; i++) D.surf[i]->dirty = true;
}

static void wall_done(struct wjob *j) {
    if (j->serial == wall_serial && j->full && j->full->w == D.w && j->full->h == D.h) {
        image_free(D.blur);
        D.blur = j->small;
        j->small = NULL;
        image_free(fade_to);
        fade_to = j->full;
        j->full = NULL;
        fade_left = P.anim ? 12 : 1;
        surfs_dirty();
    }
    image_free(j->full);
    image_free(j->small);
    free(j);
}

static void wall_fade(void) {  // one step from the old to the new picture
    if (!fade_to) return;
    if (--fade_left <= 0) {
        image_free(D.wall);
        D.wall = fade_to;
        fade_to = NULL;
    } else {
        int k = 256 / (fade_left + 1);
        const __m128i z = _mm_setzero_si128(), kk = _mm_set1_epi16(k);
        size_t n = (size_t)D.w * D.h;
        u32 *a = D.wall->px;
        const u32 *b = fade_to->px;
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            __m128i p = _mm_loadu_si128((__m128i *)(a + i)), q = _mm_loadu_si128((__m128i *)(b + i)),
                    pl = _mm_unpacklo_epi8(p, z), ph = _mm_unpackhi_epi8(p, z), ql = _mm_unpacklo_epi8(q, z),
                    qh = _mm_unpackhi_epi8(q, z);
            pl = _mm_add_epi16(pl, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(ql, pl), kk), 8));
            ph = _mm_add_epi16(ph, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(qh, ph), kk), 8));
            _mm_storeu_si128((__m128i *)(a + i), _mm_or_si128(_mm_packus_epi16(pl, ph), _mm_set1_epi32(0xFF000000)));
        }
    }
    damage_all();
}

// ---- drawing ------------------------------------------------------------------------------------
static inline float corner(int x, int y, struct box b, float r) {  // how much of this pixel is inside the rounded box
    float px = x + 0.5f, py = y + 0.5f, cx = clampf(px, b.x0 + r, b.x1 - r), cy = clampf(py, b.y0 + r, b.y1 - r),
          dx = px - cx, dy = py - cy;
    if (dx == 0 || dy == 0) return 1;
    return clampf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0, 1);
}

static struct box clipped(struct box a, struct box b) {
    return (struct box){ MAX(a.x0, b.x0), MAX(a.y0, b.y0), MIN(a.x1, b.x1), MIN(a.y1, b.y1) };
}

// one row of a rounded picture
static void put_line(u32 *d, const u32 *s, int x0, int n, int y, struct box b, float r, bool opaque, int a) {
    int ri = (int)ceilf(r), i = 0, e = n;
    bool edge = ri && (y < b.y0 + ri || y >= b.y1 - ri);
    if (edge) {
        for (; i < n && x0 + i < b.x0 + ri; i++) {
            float q = corner(x0 + i, y, b, r);
            if (q > 0) d[i] = over(d[i], scale8(s[i], (u32)(q * a + 0.5f)));
        }
        for (; e > i && x0 + e - 1 >= b.x1 - ri; e--) {
            float q = corner(x0 + e - 1, y, b, r);
            if (q > 0) d[e - 1] = over(d[e - 1], scale8(s[e - 1], (u32)(q * a + 0.5f)));
        }
    }
    if (e > i) {
        if (opaque && a == 255) memcpy(d + i, s + i, (size_t)(e - i) * 4);
        else span_over(d + i, s + i, e - i, a);
    }
}

// the blurred wallpaper, tinted; 4 screen pixels per source pixel
void draw_glass(struct canvas *c, struct box b, float r, color tint, int a) {
    static u32 *tmp, *row;
    static int cap;
    struct box k = clipped(b, c->clip);
    const struct image *m = D.blur;
    if (k.x1 <= k.x0 || k.y1 <= k.y0 || !m) return;
    if (m->w + D.w > cap) {
        cap = m->w + D.w;
        tmp = realloc(tmp, (size_t)cap * 4 + 64);
        row = realloc(row, (size_t)cap * 4 + 64);
    }
    int n = k.x1 - k.x0, i0 = MAX((2 * k.x0 - 3) >> 3, 0), i1 = MIN(((2 * k.x1 - 3) >> 3) + 2, m->w);
    u32 t = premul(tint);
    r = MIN(r, MIN(b.x1 - b.x0, b.y1 - b.y0) / 2.0f);
    for (int y = k.y0; y < k.y1; y++) {
        int f = 2 * y - 3, j = CLAMP(f >> 3, 0, m->h - 1), j1 = MIN(j + 1, m->h - 1), v = f < 0 ? 0 : (f & 7) * 32;
        const u32 *p = m->px + (size_t)j * m->w, *q = m->px + (size_t)j1 * m->w;
#define MIX2(a, b, t)                                                             \
    ((((a) & 0xFF00FF) * (256 - (t)) + ((b) & 0xFF00FF) * (t)) >> 8 & 0xFF00FF) | \
        (((((a) >> 8) & 0xFF00FF) * (256 - (t)) + (((b) >> 8) & 0xFF00FF) * (t)) & 0xFF00FF00)
        for (int i = i0; i < i1; i++) {
            u32 e = MIX2(p[i], q[i], v);
            tmp[i] = over(e, t) | 0xFF000000;
        }
        for (int x = 0; x < n; x++) {
            int g = 2 * (k.x0 + x) - 3, i = CLAMP(g >> 3, 0, m->w - 1), h = g < 0 ? 0 : (g & 7) * 32;
            u32 e = tmp[i], w = tmp[MIN(i + 1, m->w - 1)];
            row[x] = MIX2(e, w, h);
        }
#undef MIX2
        put_line(c->px + (size_t)y * c->stride + k.x0, row, k.x0, n, y, b, r, true, a);
    }
}

static struct rect px_rect(const struct box b) {
    return R(b.x0 / D.s, b.y0 / D.s, (b.x1 - b.x0) / D.s, (b.y1 - b.y0) / D.s);
}

// The window buttons, drawn over the app's title bar.
static int deco_buttons(const struct window *w) {
    return w->flags & W_NODECO || w->full ? 0 : w->flags & W_DIALOG ? 1 : w->flags & W_FIXED ? 2 : 3;
}

static float deco_width(const struct window *w) {
    int n = deco_buttons(w), d = CLAMP(P.deco, 0, 5);
    return n ? n * DECO_W[d] + (d == 2 ? 0 : d == 1 ? 16 : 10) : 0;
}

// i counts from the outer end: 0 close, then maximise, minimise
static struct rect deco_rect(const struct window *w, int i) {
    int d = CLAMP(P.deco, 0, 5);
    float b = DECO_W[d], pad = d == 2 ? 0 : d == 1 ? 10 : 6, wx = w->w / D.s;
    return P.deco_left ? R(pad + i * b, 0, b, 42) : R(wx - pad - (i + 1) * b, 0, b, 42);
}

// 1 minimise, 2 maximise, 3 close
static int deco_kind(const struct window *w, int i) {
    int n = deco_buttons(w);
    return i == 0 ? 3 : n == 2 ? 1 : i == 1 ? 2 : 1;
}

static int deco_at(const struct window *w, int x, int y) {
    float lx = (x - w->x) / D.s, ly = (y - w->y) / D.s;
    for (int i = 0; i < deco_buttons(w); i++)
        if (inside(deco_rect(w, i), lx, ly)) return deco_kind(w, i);
    return 0;
}

static struct window *deco_win;
static int deco_hot, deco_down;

static void draw_deco(struct canvas *c, struct window *w) {
    float ox = c->ox, oy = c->oy;
    c->ox = w->x / D.s;
    c->oy = w->y / D.s;
    for (int i = 0; i < deco_buttons(w); i++) {
        int k = deco_kind(w, i);
        bool h = deco_win == w && deco_hot == k;
        deco_button(c, deco_rect(w, i), k, D.focus == w, h, h && deco_down == k, w->max);
    }
    c->ox = ox;
    c->oy = oy;
}

static float win_rad(const struct window *w) { return w->full || (w->max && !w->snapped) ? 0 : T.rad; }
static struct box win_box(const struct window *w) { return (struct box){ w->x, w->y, w->x + w->w, w->y + w->h }; }

static struct box with_shadow(struct box b) {
    int m = (int)(46 * D.s);
    return (struct box){ b.x0 - m, b.y0 - m, b.x1 + m, b.y1 + m };
}

static void damage_win(const struct window *w) {
    struct box b = with_shadow(win_box(w));
    damage_box(b.x0, b.y0, b.x1, b.y1);
}

static float ease(float t) {
    t = clampf(t, 0, 1);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

// sliding between workspaces: how many screens the picture is still off
static double ws_t;
static int ws_from;
static float ws_shift;

static struct box an_box(const struct window *w, float *al) {  // where an animated window is right now
    struct rect a = w->an_from, b = R(w->x, w->y, w->w, w->h), r = b;
    float t = ease((D.t - w->an_t) / w->an_len);
    *al = 1;
    switch (w->an) {
    case AN_OPEN: {
        float k = 0.93f + 0.07f * t;
        r = R(b.x + b.w * (1 - k) / 2, b.y + b.h * (1 - k) / 2, b.w * k, b.h * k);
        *al = t;
        break;
    }
    case AN_CLOSE: {
        float k = 1 - 0.07f * t;
        r = R(b.x + b.w * (1 - k) / 2, b.y + b.h * (1 - k) / 2, b.w * k, b.h * k);
        *al = 1 - t;
        break;
    }
    case AN_MIN:
        r = R(lerpf(b.x, a.x, t), lerpf(b.y, a.y, t), lerpf(b.w, a.w, t), lerpf(b.h, a.h, t));
        *al = 1 - t * t;
        break;
    case AN_UNMIN:
        r = R(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.w, b.w, t), lerpf(a.h, b.h, t));
        *al = t;
        break;
    case AN_GEOM: r = R(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.w, b.w, t), lerpf(a.h, b.h, t)); break;
    }
    return (struct box){ (int)r.x, (int)r.y, (int)(r.x + MAX(r.w, 4)), (int)(r.y + MAX(r.h, 4)) };
}

static int ws_off(const struct window *w) { return ws_t ? (int)(((w->ws - D.ws) + ws_shift) * D.w) : 0; }

// Part of a row of a window, in its memory or in d.
static const u32 *win_row(const struct sbuf *f, int y, int x, int n, u32 *d) {
    return strip_row(f->mem, f->size, f->s[y / STRIP], f->w, y % STRIP, x, n, d);
}

static struct image *win_picture(const struct window *w) {
    const struct sbuf *f = w->front;
    struct image *m = image_new(f->w, f->h);
    for (int y = 0; m && y < f->h; y++) {
        u32 *d = m->px + (size_t)y * f->w;
        const u32 *p = win_row(f, y, 0, f->w, d);
        if (p != d) memcpy(d, p, (size_t)f->w * 4);
    }
    return m;
}

// A window that is growing, shrinking or changing its shape right now.
static void draw_scaled(struct canvas *c, const struct sbuf *f, struct box b, float r, int a) {
    static u32 *row[3];  // two rows of the window, and the result
    static int cap, at[2];
    struct box k = clipped(b, c->clip);
    int w = b.x1 - b.x0, h = b.y1 - b.y0, n = k.x1 - k.x0;
    if (n <= 0 || k.y1 <= k.y0) return;
    if (MAX(f->w, D.w) > cap) {
        cap = MAX(f->w, D.w);
        for (int i = 0; i < 3; i++) row[i] = realloc(row[i], (size_t)cap * 4);
    }
    const u32 *l[2] = { 0 };
    at[0] = at[1] = -1;
    float st = (float)f->w / w * 256;
    for (int y = k.y0; y < k.y1; y++) {
        int fy = CLAMP((int)(((y - b.y0 + 0.5f) * f->h / h - 0.5f) * 256), 0, (f->h - 1) * 256), ty = fy & 255;
        for (int i = 0; i < 2; i++) {
            int j = MIN((fy >> 8) + i, f->h - 1), q = j & 1;  // neighbours are never in the same place
            if (at[q] != j) l[q] = win_row(f, at[q] = j, 0, f->w, row[q]);
        }
        const u32 *l0 = l[(fy >> 8) & 1], *l1 = l[MIN((fy >> 8) + 1, f->h - 1) & 1];
        for (int x = 0; x < n; x++) {
            int fx = CLAMP((int)((k.x0 + x - b.x0 + 0.5f) * st - 128), 0, (f->w - 1) * 256);
            int i = fx >> 8, j = MIN(i + 1, f->w - 1), tx = fx & 255;
#define L2(a, b, t)                                                               \
    ((((a) & 0xFF00FF) * (256 - (t)) + ((b) & 0xFF00FF) * (t)) >> 8 & 0xFF00FF) | \
        (((((a) >> 8) & 0xFF00FF) * (256 - (t)) + (((b) >> 8) & 0xFF00FF) * (t)) & 0xFF00FF00)
            u32 p = L2(l0[i], l0[j], tx), q = L2(l1[i], l1[j], tx);
            row[2][x] = L2(p, q, ty);
#undef L2
        }
        put_line(c->px + (size_t)y * c->stride + k.x0, row[2], k.x0, n, y, b, r, false, a);
    }
}

static void draw_window(struct canvas *c, struct window *w) {
    const struct sbuf *f = w->front;
    if (!f) return;
    float al = 1;
    struct box b = w->an ? an_box(w, &al) : win_box(w);
    int off = ws_off(w);
    b.x0 += off;
    b.x1 += off;
    struct box sh = with_shadow(b);
    if (!overlap(sh, c->clip)) return;
    float rad = win_rad(w);
    struct rect r = px_rect(b);
    bool foc = D.focus == w, scaled = b.x1 - b.x0 != f->w || b.y1 - b.y0 != f->h;
    bool alpha_ = w->flags & W_ALPHA;
    int a = (int)(al * 255 + 0.5f);
    if (rad > 0 || !w->max) {
        if (!w->full && !(w->max && !w->snapped)) {
            shadow(c, r, rad, foc ? 30 : 16, foc ? 10 : 5, alpha(0xFF000000, (foc ? 0.42f : 0.26f) * al));
        }
    }
    if (alpha_) {
        if (P.glass) draw_glass(c, b, rad * D.s, alpha(T.bg, T.dark ? 0.62f : 0.70f), a);
        else round_fill(c, r, rad, alpha(T.bg, al));
    }
    if (scaled) draw_scaled(c, f, b, rad * D.s, a);
    else {
        static u32 *tmp;
        static int cap;
        if (f->w > cap) {
            cap = f->w;
            tmp = realloc(tmp, (size_t)cap * 4);
        }
        struct box k = clipped(b, c->clip);
        int ri = (int)ceilf(rad * D.s), n = k.x1 - k.x0;
        for (int y = k.y0; y < k.y1 && n > 0; y++) {
            u32 *d = c->px + (size_t)y * c->stride + k.x0;
            // where nothing shines through, the row is unpacked right into the picture of the screen
            bool plain = !alpha_ && a == 255 && !(ri && (y < b.y0 + ri || y >= b.y1 - ri));
            const u32 *s = win_row(f, y - b.y0, k.x0 - b.x0, n, plain ? d : tmp);
            if (s != d) put_line(d, s, k.x0, n, y, b, rad * D.s, !alpha_, a);
        }
    }
    if (!w->full && !(w->max && !w->snapped))
        round_line(c, r, rad, 1 / D.s, alpha(T.dark ? 0x30FFFFFF : 0x30000000, al));
    if (!scaled && !off && !w->an) draw_deco(c, w);
    else if (!scaled) {
        int x = w->x;
        w->x = b.x0;
        draw_deco(c, w);
        w->x = x;
    }
}

static float surf_alpha(const struct surf *s, float *slide) {
    if (!s->fade) {
        *slide = 0;
        return s->on ? 1 : 0;
    }
    float t = ease((D.t - s->t0) / (s->fade > 0 ? 0.18 : 0.13));
    if (s->fade < 0) t = 1 - t;
    *slide = 1 - t;
    return t;
}

static struct box surf_box(const struct surf *s) {
    float k;
    surf_alpha(s, &k);
    int dx = (int)(s->slide_x * k * D.s), dy = (int)(s->slide_y * k * D.s);
    return (struct box){ s->x + dx, s->y + dy, s->x + s->w + dx, s->y + s->h + dy };
}

static void draw_surf(struct canvas *c, struct surf *s) {
    if ((!s->on && s->fade >= 0) || !s->px) return;
    struct box b = surf_box(s);
    if (!overlap(b, c->clip)) return;
    float sl;
    int a = (int)(surf_alpha(s, &sl) * 255 + 0.5f);
    for (int i = 0; i < s->nglass; i++) {
        struct rect g = s->glass[i];
        struct box q = { b.x0 + (int)(g.x * D.s + .5f), b.y0 + (int)(g.y * D.s + .5f),
            b.x0 + (int)((g.x + g.w) * D.s + .5f), b.y0 + (int)((g.y + g.h) * D.s + .5f) };
        if (P.glass) draw_glass(c, q, s->glass_rad[i] * D.s, alpha(T.side, T.dark ? 0.58f : 0.62f), a);
        else round_fill(c, px_rect(q), s->glass_rad[i], alpha(T.side, a / 255.0f));
    }
    struct box k = clipped(b, c->clip);
    for (int y = k.y0; y < k.y1; y++)
        if (k.x1 > k.x0) {
            u32 *d = c->px + (size_t)y * c->stride + k.x0;
            const u32 *p = s->px->px + (size_t)(y - b.y0) * s->w + (k.x0 - b.x0);
            if (s->opaque && a == 255) memcpy(d, p, (size_t)(k.x1 - k.x0) * 4);
            else span_over(d, p, k.x1 - k.x0, a);
        }
}

bool win_here(const struct window *w) { return w->shown && !w->min && (w->ws == D.ws || ws_t); }
static struct client *hidden;  // its windows are left out while it takes a picture of the screen

static bool win_drawn(const struct window *w) {
    return !(hidden && w->cl == hidden) && w->front && w->shown &&
        (w->ws == D.ws || (ws_t && (w->ws == ws_from || w->ws == D.ws))) && (!w->min || w->an == AN_MIN);
}

static bool full_on_top(void) { return D.focus && D.focus->full && win_here(D.focus) && !D.focus->an; }

static void compose(struct box b) {
    struct canvas c = image_canvas(D.back, D.s);
    c.clip = b;
    int from = 0;
    bool bare = true;
    struct surf *lock = NULL;
    for (int i = 0; i < D.nsurf; i++)
        if (D.surf[i]->z >= Z_LOCK && D.surf[i]->on && !D.surf[i]->fade && D.surf[i]->px) lock = D.surf[i];
    if (!lock)
        for (int i = D.nwin - 1; i >= 0 && !ws_t; i--) {  // nothing below an opaque window has to be drawn
            struct window *w = D.win[i];
            if (!win_drawn(w) || w->an || w->flags & W_ALPHA) continue;
            int r = (int)ceilf(win_rad(w) * D.s);
            if ((b.x0 >= w->x && b.x1 <= w->x + w->w && b.y0 >= w->y + r && b.y1 <= w->y + w->h - r) ||
                (b.x0 >= w->x + r && b.x1 <= w->x + w->w - r && b.y0 >= w->y && b.y1 <= w->y + w->h)) {
                from = i;
                bare = false;
                break;
            }
        }
    if (bare && !lock)
        for (int y = b.y0; y < b.y1; y++)
            memcpy(D.back->px + (size_t)y * D.w + b.x0, D.wall->px + (size_t)y * D.w + b.x0, (size_t)(b.x1 - b.x0) * 4);
    bool full = full_on_top();
    for (int z = 0, next; z < 1000; z = next) {  // surfaces and windows in their order
        next = 1000;
        if (z == Z_WINDOWS && !lock)
            for (int i = from; i < D.nwin; i++)
                if (win_drawn(D.win[i])) draw_window(&c, D.win[i]);
        for (int i = 0; i < D.nsurf; i++) {
            struct surf *s = D.surf[i];
            if (s->z == z && !(z < Z_WINDOWS && !bare) && !(lock && z < Z_LOCK) &&
                !(full && (z == Z_PANEL || z == Z_DOCK)))
                draw_surf(&c, s);
            if (s->z > z) next = MIN(next, s->z);
        }
        if (z < Z_WINDOWS) next = MIN(next, (int)Z_WINDOWS);
    }
}

// ---- surfaces of the desktop itself -------------------------------------------------------------
struct surf *surf_new(const char *name, int z, void (*frame)(struct ui *, void *), void *data) {
    struct surf *s = calloc(1, sizeof(*s));
    s->name = name;
    s->z = z;
    s->frame = frame;
    s->data = data;
    s->ui.mx = s->ui.my = -100;
    D.surf[D.nsurf++] = s;
    return s;
}

static void damage_surf(const struct surf *s) {
    struct box b = surf_box(s);
    if (s->vis.w > 0) {
        int x = b.x0, y = b.y0;
        b = (struct box){ x + (int)(s->vis.x * D.s) - 1, y + (int)(s->vis.y * D.s) - 1,
            x + (int)((s->vis.x + s->vis.w) * D.s) + 2, y + (int)((s->vis.y + s->vis.h) * D.s) + 2 };
    }
    damage_box(b.x0, b.y0, b.x1, b.y1);
}

// A click may close or resize the very surface that is being drawn. Then its picture goes when the drawing is over.
static void surf_free(struct surf *s) {
    s->gone = s->drawing;
    if (s->drawing) return;
    image_free(s->px);
    s->px = NULL;
}

void surf_place(struct surf *s, float x, float y, float w, float h) {
    int px = (int)roundf(x * D.s), py = (int)roundf(y * D.s), pw = MAX(1, (int)roundf(w * D.s)),
        ph = MAX(1, (int)roundf(h * D.s));
    if (px == s->x && py == s->y && pw == s->w && ph == s->h) return;
    if (s->on || s->fade) damage_surf(s);
    s->x = px;
    s->y = py;
    if (pw != s->w || ph != s->h) {
        surf_free(s);
        s->w = pw;
        s->h = ph;
    }
    s->dirty = true;
    if (s->on) damage_surf(s);
}

void surf_show(struct surf *s, bool on) {
    if (s->on == on) return;
    s->on = on;
    s->t0 = D.t;
    s->fade = P.anim && (s->slide_x || s->slide_y || s->z >= Z_TOAST) ? (on ? 1 : -1) : 0;
    if (on) {
        s->dirty = true;
        s->ui.focus = 0;
        s->ui.pop.id = 0;
        s->ui.active = 0;
        s->ui.down = false;
    } else {
        s->ui.mx = s->ui.my = -100;
        if (!s->fade) damage_surf(s);
        for (int i = 0; i < s->q.n; i++) free(s->q.e[i].data);
        s->q.n = 0;
    }
    if (!on && !s->fade) surf_free(s);
}

// gone at once, without an animation
void surf_drop(struct surf *s) {
    if (!s->on && !s->fade) return;
    damage_surf(s);
    surf_show(s, false);
    s->fade = 0;
    surf_free(s);
}

void surf_touch(struct surf *s) { s->dirty = true; }

static void surf_draw(struct surf *s) {
    if (!s->px) {
        s->px = image_new(s->w, s->h);
        if (!s->px) return;
    }
    struct rect old = s->vis;
    s->dirty = false;
    struct canvas c = image_canvas(s->px, D.s);
    s->nglass = 0;
    s->nhit = 0;
    damage_surf(s);
    s->drawing = true;
    ui_run(&s->ui, &c, 0, &s->q, s->frame, s->data, NULL, NULL);
    s->drawing = false;
    if (s->gone) {
        surf_free(s);
        s->dirty = s->on;
    }
    if (memcmp(&old, &s->vis, sizeof(old))) damage_surf(s);
}

// ---- apps: sending ------------------------------------------------------------------------------
struct qmsg {
    struct qmsg *next;
    int fd;
    struct msg m;
};

static void client_send(struct client *c, struct msg *m, const void *data, int len, int fd) {
    if (!c || c->dead) return;
    m->len = len;
    if (!c->out && !msg_send(c->fd, m, data, len, fd)) return;
    if (!c->out && errno != EAGAIN && errno != ENOBUFS) {
        c->dead = true;
        return;
    }
    if (m->type == S_MOTION || m->type == S_WHEEL) return;  // an app that hangs does not need old mouse movements
    if (c->nout > 400) {
        c->dead = true;
        return;
    }
    struct qmsg *q = malloc(sizeof(*q) + len + 1);
    q->next = NULL;
    q->fd = fd >= 0 ? fcntl(fd, F_DUPFD_CLOEXEC, 3) : -1;
    q->m = *m;
    if (len) memcpy(q->m.data, data, len);
    if (!c->out) c->out_end = &c->out;
    *c->out_end = q;
    c->out_end = &q->next;
    c->nout++;
}

static void client_flush(struct client *c) {
    while (c->out && !c->dead) {
        struct qmsg *q = c->out;
        if (msg_send(c->fd, &q->m, q->m.data, q->m.len, q->fd)) {
            if (errno != EAGAIN && errno != ENOBUFS) c->dead = true;
            return;
        }
        c->out = q->next;
        c->nout--;
        if (q->fd >= 0) close(q->fd);
        free(q);
    }
}

static void post(struct window *w, int type, int a, int b, int c, int d, float x, float y) {
    struct msg m = { .type = type, .win = w->id, .a = a, .b = b, .c = c, .d = d, .x = x, .y = y };
    client_send(w->cl, &m, NULL, 0, -1);
}

void win_key(struct window *w, int code, int ch) { post(w, S_KEY, code, 0, ch, 0, 0, 0); }

static int state_of(const struct window *w) {
    return (D.focus == w ? 1 : 0) | (w->max && !w->snapped ? 2 : 0) | (w->full ? 4 : 0);
}

static void configure(struct window *w) {  // tells the app its size; one at a time while it is being resized
    int pw = w->goal.x1 - w->goal.x0, ph = w->goal.y1 - w->goal.y0, st = state_of(w) & 6;
    if (w->cfg_out && D.t - w->told < 1) return;
    if (w->cfg_w == pw && w->cfg_h == ph && w->cfg_state == st) return;
    w->cfg_w = pw;
    w->cfg_h = ph;
    w->cfg_state = st;
    w->cfg_out = true;
    w->told = D.t;
    float in[2] = { P.deco_left ? deco_width(w) : 0, P.deco_left ? 0 : deco_width(w) };
    struct msg m = { .type = S_CONFIGURE, .win = w->id, .a = pw, .b = ph, .c = state_of(w), .x = D.s };
    client_send(w->cl, &m, in, sizeof(in), -1);
}

// ---- windows ------------------------------------------------------------------------------------
static void animate(struct window *w, int kind, float len) {
    if (!P.anim || w->flags & W_OVERLAY) {
        w->an = AN_NONE;
        return;
    }
    w->an = kind;
    w->an_t = D.t;
    w->an_len = len;
}

static void settle(struct window *w) {  // moves the window to its goal as far as its picture allows
    if (!w->front) return;
    struct box o = win_box(w);
    int fw = w->front->w, fh = w->front->h, nx = w->keep_r ? w->goal.x1 - fw : w->goal.x0,
        ny = w->keep_b ? w->goal.y1 - fh : w->goal.y0;
    // wait for the picture in the new size
    if (w->want_an && (fw != w->goal.x1 - w->goal.x0 || fh != w->goal.y1 - w->goal.y0)) return;
    if (nx == w->x && ny == w->y && fw == w->w && fh == w->h) {
        w->want_an = false;
        return;
    }
    damage_win(w);
    w->x = nx;
    w->y = ny;
    w->w = fw;
    w->h = fh;
    if (w->want_an) {
        w->an_from = R(o.x0, o.y0, o.x1 - o.x0, o.y1 - o.y0);
        animate(w, AN_GEOM, 0.2f);
        w->want_an = false;
    }
    damage_win(w);
}

static void set_goal(struct window *w, struct box b, bool anim) {
    w->goal = b;
    w->keep_r = w->keep_b = false;
    w->want_an = anim && P.anim;
    configure(w);
    settle(w);
}

static struct box snapped_box(int where) {
    struct box a = D.work;
    int g = P.tile_gap * D.s, mx = (a.x0 + a.x1) / 2, my = (a.y0 + a.y1) / 2, h = g / 2;
    struct box b = { a.x0 + g, a.y0 + g, a.x1 - g, a.y1 - g };
    if (where & 1) b.x1 = mx - h;
    if (where & 2) b.x0 = mx + h;
    if (where & 4) b.y1 = my - h;
    if (where & 8) b.y0 = my + h;
    return b;
}

static void raise_win(struct window *w) {
    int i = 0;
    while (i < D.nwin && D.win[i] != w) i++;
    if (i == D.nwin) return;
    int top = D.nwin - 1;
    if (!(w->flags & W_ONTOP))
        while (top > i && D.win[top]->flags & W_ONTOP) top--;
    if (i >= top) return;
    memmove(&D.win[i], &D.win[i + 1], (top - i) * sizeof(D.win[0]));
    D.win[top] = w;
    damage_win(w);
}

static void send_clip(struct client *c);

void win_focus(struct window *w) {
    if (w && w->min) win_minimize(w, false);
    if (w && w->ws != D.ws) ws_go(w->ws);
    if (w) raise_win(w);
    if (w == D.focus) return;
    struct window *o = D.focus;
    D.focus = w;
    if (o) {
        post(o, S_FOCUS, 0, 0, 0, 0, 0, 0);
        damage_win(o);
    }
    if (w) {
        send_clip(w->cl);
        post(w, S_FOCUS, 1, 0, 0, 0, 0, 0);
        damage_win(w);
    }
    shell_windows();
}

static void focus_next(void) {
    for (int i = D.nwin - 1; i >= 0; i--)
        if (win_here(D.win[i]) && D.win[i]->ws == D.ws && !D.win[i]->closing) {
            win_focus(D.win[i]);
            return;
        }
    win_focus(NULL);
}

void win_minimize(struct window *w, bool on) {
    if (w->min == on || w->flags & W_DIALOG) return;
    w->an_from = shell_dock_spot(w->app);
    damage_win(w);
    if (on) {
        w->min = true;
        animate(w, AN_MIN, 0.22f);
        if (D.focus == w) focus_next();
    } else {
        w->min = false;
        animate(w, AN_UNMIN, 0.22f);
    }
    shell_windows();
}

void win_maximize(struct window *w, int on) {
    if (w->flags & (W_FIXED | W_DIALOG)) return;
    bool was = w->max && !w->snapped;
    if (on < 0) on = !was;
    if (on == was) return;
    if (w->full) win_full(w, 0);
    if (on) {
        if (!w->max) w->rest = win_box(w);
        w->max = true;
        w->snapped = false;
        set_goal(w, D.work, true);
    } else {
        w->max = w->snapped = false;
        set_goal(w, w->rest, true);
    }
    damage_win(w);
}

void win_snap(struct window *w, int where) {
    if (w->flags & (W_FIXED | W_DIALOG)) return;
    if (!w->max) w->rest = win_box(w);
    w->max = w->snapped = true;
    set_goal(w, snapped_box(where), true);
}

void win_full(struct window *w, int on) {
    if (on < 0) on = !w->full;
    if (on == w->full) return;
    if (on) {
        if (!w->max) w->rest = win_box(w);
        w->full = true;
        raise_win(w);
        set_goal(w, (struct box){ 0, 0, D.w, D.h }, true);
    } else {
        w->full = false;
        set_goal(w, w->max && !w->snapped ? D.work : w->rest, true);
        if (w->snapped) w->max = w->snapped = false;
    }
    damage_all();
}

void win_to_ws(struct window *w, int n) {
    if (n < 0 || n >= P.workspaces || n == w->ws) return;
    damage_win(w);
    w->ws = n;
    if (D.focus == w) focus_next();
    shell_windows();
}

void ws_go(int n) {
    if (n < 0 || n >= P.workspaces || n == D.ws) return;
    ws_from = D.ws;
    ws_shift = n > D.ws ? 1 : -1;
    D.ws = n;
    ws_t = P.anim ? D.t : 0;
    if (!P.anim) ws_shift = 0;
    if (!D.focus || D.focus->ws != n) {
        struct window *o = D.focus;
        if (o) {
            D.focus = NULL;
            post(o, S_FOCUS, 0, 0, 0, 0, 0, 0);
        }
        focus_next();
    }
    damage_all();
    shell_windows();
}

// asking again after 3 seconds without an answer ends the app
void win_ask_close(struct window *w) {
    if (w->cl && w->cl->close_asked && D.t - w->cl->close_asked > 3 && w->cl->pid > 1) {
        kill(w->cl->pid, SIGKILL);
        return;
    }
    if (w->cl) w->cl->close_asked = D.t;
    post(w, S_CLOSE, 0, 0, 0, 0, 0, 0);
}

struct image *win_thumb(struct window *w, int maxw, int maxh) {
    if (!w->front) return NULL;
    float k = MIN(MIN((float)maxw / w->front->w, (float)maxh / w->front->h), 1);
    struct image *m = win_picture(w), *t = m ? image_scaled(m, MAX(1, w->front->w * k), MAX(1, w->front->h * k)) : NULL;
    image_free(m);
    if (t && w->flags & W_ALPHA)
        for (int i = 0; i < t->w * t->h; i++) t->px[i] = over(premul(T.bg), t->px[i]);
    return t;
}

static void win_free(struct window *w) {
    if (w->mem) munmap((void *)w->mem, w->size);
    if (w->front) {
        munmap((void *)w->front->mem, w->front->size);
        free(w->front->s);
        free(w->front);
    }
    image_free(w->thumb);
    for (int i = 0; i < D.nwin; i++)
        if (D.win[i] == w) {
            memmove(&D.win[i], &D.win[i + 1], (--D.nwin - i) * sizeof(D.win[0]));
            break;
        }
    free(w);
}

static struct {
    int kind, edge, x, y;
    struct box at;
    struct window *w;
    struct surf *s;
    int snap;
    bool moved;
} grab;

enum { G_NONE, G_MOVE, G_SIZE, G_APP, G_SURF, G_DECO };
static struct window *hover_win;
static struct surf *hover_surf;

static void win_gone(struct window *w) {  // the app closed it: fade out, then forget it
    if (w->closing) return;
    w->closing = true;
    w->cl = NULL;
    if (hover_win == w) hover_win = NULL;
    if (deco_win == w) deco_win = NULL;
    if (grab.w == w) {
        grab.kind = G_NONE;
        grab.w = NULL;
        shell_snap((struct box){ 0 });
    }
    damage_win(w);
    if (D.focus == w) {
        D.focus = NULL;
        focus_next();
    }
    if (w->shown && !w->min && w->ws == D.ws && P.anim && !(w->flags & W_OVERLAY)) animate(w, AN_CLOSE, 0.14f);
    else win_free(w);
    shell_windows();
}

static void first_place(struct window *w) {
    static int n;
    int bw = w->front->w, bh = w->front->h;
    struct box a = D.work;
    int fx = (a.x1 - a.x0 - bw) / 2, fy = (a.y1 - a.y0 - bh) / 2;
    if (w->full) {
        w->x = w->y = 0;
        w->w = bw;
        w->h = bh;
        return;
    }
    if (w->flags & W_DIALOG && D.focus && D.focus->cl == w->cl) {
        fx = D.focus->x + (D.focus->w - bw) / 2 - a.x0;
        fy = D.focus->y + (D.focus->h - bh) / 2 - a.y0;
    } else {
        int k = 0;
        for (int i = 0; i < D.nwin; i++)
            if (D.win[i] != w && win_here(D.win[i])) k++;
        if (k) {
            int st = (n++ % 6) + 1;
            fx += (st - 3) * 34 * D.s;
            fy += (st - 3) * 28 * D.s;
        }
    }
    w->x = a.x0 + CLAMP(fx, 0, MAX(0, a.x1 - a.x0 - bw));
    w->y = a.y0 + CLAMP(fy, 0, MAX(0, a.y1 - a.y0 - bh));
    w->w = bw;
    w->h = bh;
    w->goal = win_box(w);
    if (w->max) {
        w->x = a.x0;
        w->y = a.y0;
        w->goal = D.work;
        float rw = MIN(1000 * D.s, (a.x1 - a.x0) * .7f), rh = MIN(680 * D.s, (a.y1 - a.y0) * .75f);
        w->rest = (struct box){ a.x0 + (a.x1 - a.x0 - rw) / 2, a.y0 + (a.y1 - a.y0 - rh) / 2,
            a.x0 + (a.x1 - a.x0 + rw) / 2, a.y0 + (a.y1 - a.y0 + rh) / 2 };
    }
}

// The app has painted some strips. pw x ph: the size it knew then; strips that are missing after a change of the size
// stay empty.
static void on_commit(struct window *w, int pw, int ph, const struct news *nw, int n) {
    if (pw < 1 || ph < 1 || pw > 16384 || ph > 16384 || (!w->front && !w->mem)) return;
    struct sbuf *b = w->front;
    if (!b && !(w->front = b = calloc(1, sizeof(*b)))) return;
    bool sized = b->w != pw || b->h != ph;
    if (w->mem) {
        if (b->mem) munmap((void *)b->mem, b->size);
        b->mem = w->mem;
        b->size = w->size;
        w->mem = NULL;
    }
    if (sized) {
        free(b->s);
        b->n = (ph + STRIP - 1) / STRIP;
        b->s = calloc(b->n, sizeof(*b->s));
        b->w = pw;
        b->h = ph;
        if (!b->s) exit(1);
    }
    for (int i = 0; i < n; i++)
        if (nw[i].at < b->n) b->s[nw[i].at] = nw[i].s;
    w->waiting = true;
    if (w->cl) w->cl->close_asked = 0;
    if (!w->shown) {
        w->shown = true;
        w->ws = D.ws;
        first_place(w);
        animate(w, AN_OPEN, 0.18f);
        D.busy = 0;
        if (w->flags & W_ONTOP || !greet_active()) win_focus(w);
        damage_win(w);
        shell_windows();
    } else if (sized) settle(w);
    else if (win_drawn(w)) {
        if (w->an || ws_t) damage_win(w);
        else
            for (int i = 0; i < n; i++)
                if (nw[i].x1 > nw[i].x0) {
                    int y = w->y + nw[i].at * STRIP;
                    damage_box(w->x + nw[i].x0, MIN(y + nw[i].y0, w->y + w->h), w->x + MIN(nw[i].x1, w->w),
                        MIN(y + nw[i].y1, w->y + w->h));
                }
    }
    if (sized) {
        w->cfg_out = false;
        if (b->w != w->goal.x1 - w->goal.x0 || b->h != w->goal.y1 - w->goal.y0) {
            w->cfg_w = 0;
            configure(w);
        }
    } else if (w->cfg_w == b->w && w->cfg_h == b->h) w->cfg_out = false;
}

void surf_event_leave(struct surf *s);

// ---- apps: receiving ----------------------------------------------------------------------------
static struct {
    int fd, len, serial;
    char *own;
    double until;  // a secret, forgotten then
} clip = { .fd = -1 };

static void send_clip(struct client *c) {
    if (!c || clip.fd < 0 || c->clip == clip.serial) return;
    c->clip = clip.serial;
    struct msg m = { .type = S_CLIP, .a = clip.len };
    client_send(c, &m, NULL, 0, clip.fd);
}

void clipboard_set(const char *s, int n) {
    if (n < 0) n = strlen(s);
    int fd = memfd_create("clip", MFD_CLOEXEC);
    if (fd < 0) return;
    write(fd, s, n);
    if (clip.fd >= 0) close(clip.fd);
    clip.fd = fd;
    clip.len = n;
    clip.until = 0;
    clip.serial++;
    free(clip.own);
    clip.own = NULL;
    if (D.focus) send_clip(D.focus->cl);
}

const char *clipboard_get(void) {
    if (clip.fd < 0) return "";
    if (!clip.own) {
        int n = MIN(clip.len, 1 << 20);
        clip.own = calloc(1, n + 1);
        if (pread(clip.fd, clip.own, n, 0) < 0) *clip.own = 0;
    }
    return clip.own;
}

void notify(const char *t, const char *x, const char *i) { shell_notify(t, x, i, "aura"); }
void launch(const char *cmd) { launch_cmd(cmd); }
void play_sound(const char *n) { sound_play(n); }

void open_file(const char *path) {
    char c[PATH_MAX + 16];
    snprintf(c, sizeof(c), "open '%s'", path);
    if (!strchr(path, '\'')) launch_cmd(c);
}

static struct window *win_of(struct client *c, int id) {
    for (int i = 0; i < D.nwin; i++)
        if (D.win[i]->cl == c && D.win[i]->id == id) return D.win[i];
    return NULL;
}

static bool sealed(int fd, size_t need) {
    struct stat st;
    int s = fcntl(fd, F_GET_SEALS);
    return s >= 0 && s & F_SEAL_SHRINK && !fstat(fd, &st) && (size_t)st.st_size >= need;
}

static void capture(struct client *c, struct msg *m, int fd) {
    int x = m->a, y = m->b, w = m->c, h = m->d;
    bool ok = false;
    size_t n = (size_t)MAX(w, 0) * MAX(h, 0) * 4;
    if (fd >= 0 && x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= D.w && y + h <= D.h && !D.locked && sealed(fd, n)) {
        u32 *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
            struct box own[16];
            int no = 0;
            if (c->hide)
                for (int i = 0; i < D.nwin && no < LEN(own); i++)
                    if (win_drawn(D.win[i]) && D.win[i]->cl == c) {
                        struct box o = with_shadow(win_box(D.win[i]));
                        o = (struct box){ MAX(o.x0, x), MAX(o.y0, y), MIN(o.x1, x + w), MIN(o.y1, y + h) };
                        if (o.x0 < o.x1 && o.y0 < o.y1) own[no++] = o;
                    }
            hidden = c;
            for (int i = 0; i < no; i++) compose(own[i]);
            hidden = NULL;
            for (int j = 0; j < h; j++)
                memcpy(p + (size_t)j * w, D.back->px + (size_t)(y + j) * D.w + x, (size_t)w * 4);
            if (m->win & 1 && cur.on && cur.m)
                for (int j = MAX(0, y - cur.y); j < MIN(cur.m->h, y + h - cur.y); j++)
                    for (int i = MAX(0, x - cur.x); i < MIN(cur.m->w, x + w - cur.x); i++) {
                        u32 *d = &p[(size_t)(cur.y + j - y) * w + cur.x + i - x];
                        *d = over(*d, cur.m->px[j * cur.m->w + i]);
                    }
            for (int i = 0; i < no; i++) compose(own[i]);
            munmap(p, n);
            ok = true;
            if (strcmp(c->app, "screenshot")) D.captured = D.t;
        }
    }
    struct msg r = { .type = S_CAPTURED, .a = ok };
    client_send(c, &r, NULL, 0, -1);
}

static void tell_windows(struct client *c) {  // where the windows are, from the front to the back
    struct box b[64];
    int n = 0;
    if (!D.locked)
        for (int i = D.nwin - 1; i >= 0 && n < LEN(b); i--) {
            struct window *w = D.win[i];
            if (win_here(w) && w->ws == D.ws && !w->closing && !(w->flags & W_OVERLAY) && w->cl != c)
                b[n++] = win_box(w);
        }
    struct msg r = { .type = S_WINDOWS, .a = n };
    client_send(c, &r, b, n * sizeof(*b), -1);
}

static void begin_move(struct window *w) {
    if (w->full || grab.kind) {
        if (grab.kind != G_APP) return;
    }
    grab.kind = G_MOVE;
    grab.w = w;
    grab.x = D.mx;
    grab.y = D.my;
    grab.snap = 0;
    grab.moved = false;
    grab.at = win_box(w);
    if (w->max) {
        int rw = w->rest.x1 - w->rest.x0, rh = w->rest.y1 - w->rest.y0;
        float k = (float)(D.mx - w->x) / MAX(w->w, 1);
        int nx = D.mx - (int)(rw * k), ny = w->y;
        w->max = w->snapped = false;
        w->goal = (struct box){ nx, ny, nx + rw, ny + rh };
        grab.at = w->goal;
        w->keep_r = w->keep_b = false;
        w->want_an = false;
        configure(w);
    }
    if (w->cl) { post(w, S_BUTTON, 1, 0, 0, 0, -100, -100); }
}

static struct window *win_at(int x, int y, int *edge);

// Programs that have locked themselves in (see unveil and pledge) must not get out with the help of the desktop: they
// may only open what they have saved in Downloads, a page, or the settings.
static bool boxed(struct client *c) {
    char p[64], b[4096];
    snprintf(p, sizeof(p), "/proc/%d/status", c->pid);
    int f = open(p, O_RDONLY | O_CLOEXEC);
    if (f < 0) return true;
    ssize_t n = read(f, b, sizeof(b) - 1);
    close(f);
    if (n <= 0) return true;
    b[n] = 0;
    const char *k = strstr(b, "\nSandbox:");
    return k && atoi(k + 9);
}

// what a program in a sandbox may start: pages, settings, and the viewers for the folders that are meant for them
static bool harmless(const char *s) {
    char app[16], a[PATH_MAX];
    int n = strcspn(s, " ");
    if (n >= (int)sizeof(app)) return false;
    memcpy(app, s, n);
    app[n] = 0;
    s += n;
    while (*s == ' ') s++;
    size_t k = 0;
    if (*s == '\'') {
        for (s++; *s && k < sizeof(a) - 1;) {
            if (*s != '\'') a[k++] = *s++;
            else if (!strncmp(s, "'\\''", 4)) {
                a[k++] = '\'';
                s += 4;
            } else break;
        }
        if (*s != '\'' || s[1]) return false;
    } else
        for (; *s && k < sizeof(a) - 1; s++) {
            if (!isalnum((u8)*s) && !strchr("._-/:", *s)) return false;
            a[k++] = *s;
        }
    a[k] = 0;
    if (!strcmp(app, "browser") || !strcmp(app, "settings") || !strcmp(app, "help")) return *a != '-';
    const char *folder = !strcmp(app, "open") || !strcmp(app, "files") ? "Downloads"
        : !strcmp(app, "images")                                       ? "Pictures"
        : !strcmp(app, "video")                                        ? "Videos"
                                                                       : NULL;
    if (!folder) return false;
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s/%s", home_dir(), folder);
    size_t l = strlen(d);
    return !strncmp(a, d, l) && (!a[l] || a[l] == '/') && !strstr(a, "/../") && !(k > 3 && !strcmp(a + k - 3, "/.."));
}

static void handle(struct client *c, struct msg *m, int fd) {
    struct window *w = m->win ? win_of(c, m->win) : NULL;
    const char *s = m->data;
    switch (m->type) {
    case C_HELLO: {
        snprintf(c->app, sizeof(c->app), "%s", s);
        struct msg r = { .type = S_HELLO, .a = D.w, .b = D.h, .x = D.s };
        client_send(c, &r, NULL, 0, -1);
        break;
    }
    case C_OPEN:
        if (!w && D.nwin < LEN(D.win) && m->win > 0) {
            w = calloc(1, sizeof(*w));
            w->id = m->win;
            w->cl = c;
            w->flags = m->c;
            w->ws = D.ws;
            snprintf(w->title, sizeof(w->title), "%s", s);
            size_t l = strlen(s) + 1;
            snprintf(w->app, sizeof(w->app), "%s", l < m->len ? s + l : c->app);
            D.win[D.nwin++] = w;
            int aw = D.work.x1 - D.work.x0, ah = D.work.y1 - D.work.y0;
            int pw = CLAMP((int)(m->a * D.s), (int)(120 * D.s), aw), ph = CLAMP((int)(m->b * D.s), (int)(60 * D.s), ah);
            if (m->c & W_MAXIMIZED || (pw >= aw && ph >= ah && !(m->c & W_FIXED))) {
                w->max = true;
                pw = aw;
                ph = ah;
            }
            if (boxed(c)) w->flags &= ~(W_OVERLAY | W_ONTOP);
            w->goal = (struct box){ 0, 0, pw, ph };
            if (w->flags & W_OVERLAY) {
                w->flags |= W_NODECO | W_ONTOP | W_DIALOG | W_FIXED;
                w->full = true;
                w->max = false;
                w->goal = (struct box){ 0, 0, D.w, D.h };
            }
            configure(w);
        }
        break;
    case C_BUFFER:
        if (w && fd >= 0 && m->a > 0 && sealed(fd, m->a)) {
            void *p = mmap(NULL, m->a, PROT_READ, MAP_SHARED, fd, 0);
            if (p == MAP_FAILED) break;
            if (w->mem) munmap((void *)w->mem, w->size);
            w->mem = p;
            w->size = m->a;
        }
        break;
    case C_COMMIT:
        if (w && !w->closing) on_commit(w, m->a, m->b, (const struct news *)m->data, m->len / sizeof(struct news));
        break;
    case C_TITLE:
        if (w) {
            snprintf(w->title, sizeof(w->title), "%s", s);
            shell_windows();
        }
        break;
    case C_CLOSE:
        if (w) win_gone(w);
        break;
    case C_DRAG:
        if (w && D.focus == w && grab.kind == G_APP && grab.w == w) begin_move(w);
        break;
    case C_STATE:
        if (w) {
            if (m->a == 1) win_minimize(w, true);
            else if (m->a == 2) win_maximize(w, -1);
            else if (m->a == 3) win_full(w, -1);
            else if (m->a == 4) shell_window_menu(w);
            else if (m->a == 5) win_focus(w);
            else if (m->a == 6) w->held = true;
            else if (m->a == 7) w->least_w = CLAMP(m->b, 0, 4000), w->least_h = CLAMP(m->c, 0, 4000);
        }
        break;
    case C_CURSOR:
        if (w) {
            w->cursor = CLAMP(m->a, 0, NCURSORS - 1);
            if (hover_win == w && !grab.kind) D.cursor = w->cursor;
        }
        break;
    case C_COPY:
        if (fd >= 0) {
            if (clip.fd >= 0) close(clip.fd);
            clip.fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
            clip.len = MAX(m->a, 0);
            c->clip = ++clip.serial;
            free(clip.own);
            clip.own = NULL;
            clip.until = m->b > 0 ? D.t + m->b : 0;
            if (!clip.until && clip.len <= 64 << 10) {
                char *b = malloc(clip.len + 1);
                ssize_t n = b ? pread(clip.fd, b, clip.len, 0) : 0;
                if (n > 0) clip_note(b, n);
                free(b);
            }
        }
        break;
    case C_MEDIA: {
        size_t a = strlen(s) + 1;
        if (c->med != m->a) c->med_t = D.t;
        c->med = CLAMP(m->a, 0, 2);
        c->med_vol = CLAMP(m->b, -1, 100);
        c->med_tracks = m->c;
        snprintf(c->med_title, sizeof(c->med_title), "%s", s);
        snprintf(c->med_text, sizeof(c->med_text), "%s", a < m->len ? s + a : "");
        parts_touch();
        break;
    }
    case C_NOTIFY: {
        size_t a = strlen(s) + 1;
        const char *t = a < m->len ? s + a : "", *i = a + strlen(t) + 1 < m->len ? t + strlen(t) + 1 : "info";
        shell_notify(s, t, i, c->app);
        break;
    }
    case C_LAUNCH:
        if (!boxed(c) || harmless(s)) launch_cmd(s);
        else fprintf(stderr, "aura: %s is sandboxed and may not start: %.200s\n", c->app, s);
        break;
    case C_CAPTURE:
        if (!boxed(c)) capture(c, m, fd);
        break;
    case C_WINDOWS:
        if (!boxed(c)) tell_windows(c);
        break;
    case C_RELOAD:
        if (!boxed(c)) desk_reload();
        break;
    case C_SESSION:
        if (boxed(c)) break;
        if (m->a == 1) lock_screen();
        else if (m->a >= 2 && m->a <= 4) shell_ask_session(m->a);
        break;
    case C_SOUND: sound_play(s); break;
    case C_HIDE: c->hide = m->a; break;
    case C_DROP: {
        int e;
        struct window *t = win_at(D.mx, D.my, &e);
        char q[7800], one[4 * PATH_MAX + 4];
        int n = 0;
        while (*s) {  // a path on every line
            int l = strcspn(s, "\n"), k = 0;
            const char *next = s + l + (s[l] != 0);
            if (t) {
                struct msg r = { .type = S_DROP, .win = t->id, .x = (D.mx - t->x) / D.s, .y = (D.my - t->y) / D.s };
                snprintf(one, sizeof(one), "%.*s", l, s);
                client_send(t->cl, &r, one, strlen(one) + 1, -1);
            } else if (*s == '/' && l < PATH_MAX) {
                one[k++] = '\'';
                for (int i = 0; i < l; i++) {
                    if (s[i] == '\'') k += sprintf(one + k, "'\\''");
                    else one[k++] = s[i];
                }
                one[k++] = '\'';
                one[k] = 0;
                if (n && n + k + 2 > (int)sizeof(q)) launch_cmd(q), n = 0;
                if (!n) n = sprintf(q, "files --copy-to \"$HOME/Desktop\"");
                if (n + k + 2 < (int)sizeof(q)) n += sprintf(q + n, " %s", one);
            }
            s = next;
        }
        if (n) launch_cmd(q);
        if (t) win_focus(t);
        break;
    }
    }
}

static void client_drop(struct client *c) {
    for (int i = D.nwin - 1; i >= 0; i--)
        if (i < D.nwin && D.win[i]->cl == c) win_gone(D.win[i]);
    for (struct client **p = &D.clients; *p; p = &(*p)->next)
        if (*p == c) {
            *p = c->next;
            break;
        }
    while (c->out) {
        struct qmsg *q = c->out;
        c->out = q->next;
        if (q->fd >= 0) close(q->fd);
        free(q);
    }
    close(c->fd);
    bool played = c->med;
    free(c);
    if (played) parts_touch();
}

static void client_read(struct client *c) {
    static char mb[MSG_MAX + 8] __attribute__((aligned(8)));
    struct msg *m = (void *)mb;
    int fd, r = 0, n = 0;
    while (!c->dead && n++ < 64 && (r = msg_recv(c->fd, m, &fd)) > 0) {
        handle(c, m, fd);
        if (fd >= 0) close(fd);
    }
    if (n <= 64 && r < 0) c->dead = true;
}

static void client_new(void) {
    int s = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (s < 0) return;
    struct ucred u = { 0 };
    socklen_t l = sizeof(u);
    if (getsockopt(s, SOL_SOCKET, SO_PEERCRED, &u, &l) || (u.uid != getuid() && u.uid != 0)) {
        close(s);
        return;
    }
    struct client *c = calloc(1, sizeof(*c));
    c->fd = s;
    c->pid = u.pid;
    c->next = D.clients;
    D.clients = c;
}

void test_apps_env(void) {
    const char *a = getenv("AURA_APPS");
    if (a) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s:/usr/bin:/bin", a);
        setenv("PATH", p, 1);
    }
}

void launch_cmd(const char *cmd) {  // app names win over commands of the same name
#ifdef VX_HOST
    if (getenv("VX_LAUNCH") && *cmd != '!') {  // tests: nothing starts, except by the command "run !APP" of a script
        fprintf(stderr, "launch: %s\n", cmd);
        return;
    }
    cmd += *cmd == '!';
#endif
    char b[8192], id[32];
    int n = strcspn(cmd, " ");
    snprintf(id, sizeof(id), "%.*s", MIN(n, 31), cmd);
    const char *dir = getenv("AURA_APPS");
    bool app = app_find(id) != NULL;
    snprintf(b, sizeof(b), "exec %s%s", app ? dir ? dir : "/system/bin" : "", app ? "/" : "");
    snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s", cmd);
    if (!app) memmove(b, b + 5, strlen(b) - 4);
    // one window is enough for these
    if (app)
        for (int i = D.nwin - 1; i >= 0; i--)
            if (!cmd[n] && !strcmp(D.win[i]->app, id) && !D.win[i]->closing &&
                (!strcmp(id, "settings") || !strcmp(id, "installer") || !strcmp(id, "welcome") ||
                    !strcmp(id, "music") || !strcmp(id, "camera") || !strcmp(id, "recorder"))) {
                win_focus(D.win[i]);
                return;
            }
    pid_t p = fork();
    if (p) {
        if (p > 0 && app) D.busy = D.t + 5, D.starting = p;
        return;
    }
    setsid();
    signal(SIGPIPE, SIG_DFL);
    signal(SIGCHLD, SIG_DFL);
    int z = open("/dev/null", O_RDWR);
    dup2(z, 0);
    const char *h = getenv("HOME");
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/.cache", h ? h : "/tmp");
    mkdir(log, 0700);
    strcat(log, "/apps.log");
    struct stat st;
    int f = open(log, O_CREAT | O_WRONLY | O_APPEND | (!stat(log, &st) && st.st_size > 200000 ? O_TRUNC : 0), 0600);
    if (!D.test) {
        dup2(f >= 0 ? f : z, 1);
        dup2(f >= 0 ? f : z, 2);
    }
    execl("/bin/sh", "sh", "-c", b, NULL);
    _exit(127);
}

// ---- mouse --------------------------------------------------------------------------------------
static struct surf *surf_at(int x, int y) {
    struct surf *best = NULL;
    bool full = full_on_top();
    for (int i = 0; i < D.nsurf; i++) {
        struct surf *s = D.surf[i];
        if (!s->on || (best && s->z < best->z) || (D.locked && s->z < Z_LOCK) ||
            (full && (s->z == Z_PANEL || s->z == Z_DOCK)))
            continue;
        float lx = (x - s->x) / D.s, ly = (y - s->y) / D.s;
        bool in = !s->nhit && x >= s->x && y >= s->y && x < s->x + s->w && y < s->y + s->h;
        for (int k = 0; k < s->nhit; k++) in |= inside(s->hit[k], lx, ly);
        if (in) best = s;
    }
    return best;
}

static struct window *win_at(int x, int y, int *edge) {  // edge: 1 left, 2 right, 4 top, 8 bottom
    *edge = 0;
    int o = (int)(6 * D.s), in = (int)(3 * D.s), cn = (int)(16 * D.s);
    for (int i = D.nwin - 1; i >= 0; i--) {
        struct window *w = D.win[i];
        if (!win_here(w) || w->ws != D.ws || w->closing || w->an == AN_CLOSE) continue;
        struct box b = win_box(w);
        bool can = !(w->flags & (W_FIXED | W_DIALOG)) && !w->full && !(w->max && !w->snapped);
        int m = can ? o : 0;
        if (x < b.x0 - m || y < b.y0 - m || x >= b.x1 + m || y >= b.y1 + m) continue;
        if (can) {
            int e = (x < b.x0 + in ? 1 : x >= b.x1 - in ? 2 : 0) | (y < b.y0 + in ? 4 : y >= b.y1 - in ? 8 : 0);
            if (e & 3 && !(e & 12)) e |= y < b.y0 + cn ? 4 : y >= b.y1 - cn ? 8 : 0;
            else if (e & 12 && !(e & 3)) e |= x < b.x0 + cn ? 1 : x >= b.x1 - cn ? 2 : 0;
            *edge = e;
        }
        return w;
    }
    return NULL;
}

static int edge_cursor(int e) {
    return e == 1 || e == 2 ? CUR_EW : e == 4 || e == 8 ? CUR_NS : e == 5 || e == 10 ? CUR_NWSE : CUR_NESW;
}

static bool motion_due;
static double motion_t;

static void send_motion(void) {
    motion_due = false;
    motion_t = D.t;
    struct window *w = grab.kind == G_APP ? grab.w : hover_win;
    if (w && w->cl) post(w, S_MOTION, 0, 0, D.mods, 0, (D.mx - w->x) / D.s, (D.my - w->y) / D.s);
}

static void surf_send(struct surf *s, int type, int a, int b, int d, float y) {
    evq_push(&s->q,
        (struct ev){ .type = type,
            .a = a,
            .b = b,
            .c = D.mods,
            .d = d,
            .x = type == S_WHEEL ? 0 : (D.mx - s->x) / D.s,
            .y = type == S_WHEEL ? y : (D.my - s->y) / D.s });
    s->dirty = true;
}

static void snap_preview(void) {
    int m = (int)(10 * D.s), c = (int)(120 * D.s), e = 0;
    if (!grab.w || grab.w->flags & (W_FIXED | W_DIALOG)) return;
    if (D.mx <= m) e = 1;
    else if (D.mx >= D.w - m - 1) e = 2;
    if (e) e |= D.my < c ? 4 : D.my > D.h - c ? 8 : 0;
    else if (D.my <= m / 2) e = 16;
    if (e == grab.snap) return;
    grab.snap = e;
    shell_snap(!e ? (struct box){ 0 } : e == 16 ? D.work : snapped_box(e));
}

static void pointer_moved(void) {
    if (grab.kind == G_MOVE && grab.w) {
        int dx = D.mx - grab.x, dy = D.my - grab.y;
        if (!dx && !dy) return;
        grab.moved = true;
        struct window *w = grab.w;
        int bw = w->goal.x1 - w->goal.x0, bh = w->goal.y1 - w->goal.y0,
            ny = MAX(grab.at.y0 + dy, D.work.y0 - (int)(8 * D.s));
        ny = MIN(ny, D.h - (int)(30 * D.s));
        w->goal = (struct box){ grab.at.x0 + dx, ny, grab.at.x0 + dx + bw, ny + bh };
        settle(w);
        snap_preview();
        return;
    }
    if (grab.kind == G_SIZE && grab.w) {
        struct window *w = grab.w;
        struct box b = grab.at;
        int dx = D.mx - grab.x, dy = D.my - grab.y, mw = MIN((int)(MAX(280, w->least_w) * D.s), D.work.x1 - D.work.x0),
            mh = MIN((int)(MAX(180, w->least_h) * D.s), D.work.y1 - D.work.y0);
        if (grab.edge & 1) b.x0 = MIN(b.x0 + dx, b.x1 - mw);
        if (grab.edge & 2) b.x1 = MAX(b.x1 + dx, b.x0 + mw);
        if (grab.edge & 4) b.y0 = MAX(MIN(b.y0 + dy, b.y1 - mh), D.work.y0);
        if (grab.edge & 8) b.y1 = MAX(b.y1 + dy, b.y0 + mh);
        w->goal = b;
        w->keep_r = grab.edge & 1;
        w->keep_b = grab.edge & 4;
        configure(w);
        return;
    }
    if (grab.kind == G_SURF && grab.s) {
        surf_send(grab.s, S_MOTION, 0, 0, 0, 0);
        return;
    }
    if (grab.kind == G_APP) {
        motion_due = true;
        return;
    }
    struct surf *s = surf_at(D.mx, D.my);
    int e = 0;
    struct window *w = s && s->z > Z_WINDOWS ? NULL : win_at(D.mx, D.my, &e);
    if (D.locked) w = NULL;
    if (w) s = NULL;
    int hot = w && !e ? deco_at(w, D.mx, D.my) : 0;
    if (hot != deco_hot || (hot && w != deco_win)) {
        if (deco_win) damage_box(deco_win->x, deco_win->y, deco_win->x + deco_win->w, deco_win->y + (int)(44 * D.s));
        deco_hot = hot;
        deco_win = hot ? w : NULL;
        if (w) damage_box(w->x, w->y, w->x + w->w, w->y + (int)(44 * D.s));
    }
    if (e || hot || !w) {
        if (hover_win && hover_win->cl) post(hover_win, S_LEAVE, 0, 0, 0, 0, 0, 0);
        hover_win = NULL;
    } else {
        if (hover_win && hover_win != w && hover_win->cl) post(hover_win, S_LEAVE, 0, 0, 0, 0, 0, 0);
        hover_win = w;
        motion_due = true;
    }
    if (hover_surf && hover_surf != s) {
        evq_push(&hover_surf->q, (struct ev){ .type = S_LEAVE });
        hover_surf->dirty = true;
    }
    hover_surf = s;
    if (s) surf_send(s, S_MOTION, 0, 0, 0, 0);
    shell_pointer();
    D.cursor = e ? edge_cursor(e) : hot ? CUR_ARROW : hover_win ? hover_win->cursor : s ? s->ui.cursor : CUR_ARROW;
}

static void pointer_rests(void) {  // windows open, close and grow under a pointer that does not move
    if (grab.kind || D.locked) return;
    struct surf *s = surf_at(D.mx, D.my);
    int e = 0;
    struct window *w = s && s->z > Z_WINDOWS ? NULL : win_at(D.mx, D.my, &e);
    if (w && (e || deco_at(w, D.mx, D.my))) w = NULL;
    if (w != hover_win) pointer_moved();
}

#ifdef VX_HOST
#define TRACE(...)                              \
    do {                                        \
        static FILE *o;                         \
        const char *f = getenv("AURA_TRACE");   \
        if (f && (o = o ? o : fopen(f, "a"))) { \
            fprintf(o, __VA_ARGS__);            \
            fflush(o);                          \
        }                                       \
    } while (0)
#else
#define TRACE(...) (void)0
#endif

static double last;                    // press, for double clicks
static void press(int b, bool down) {  // 1 left, 2 right, 3 middle
    TRACE("%s %d at %d %d\n", down ? "press" : "release", b, D.mx, D.my);
    static int lx, ly, lb;
    bool dbl = false;
    if (down) {
        dbl = b == lb && D.t - last < P.dbl_ms / 1000.0 && abs(D.mx - lx) < 6 * D.s && abs(D.my - ly) < 6 * D.s;
        last = dbl ? 0 : D.t;
        lx = D.mx;
        ly = D.my;
        lb = b;
    }
    if (!down) {
        if (grab.kind == G_MOVE && b == 1) {
            struct window *w = grab.w;
            int e = grab.snap;
            grab.kind = G_NONE;
            shell_snap((struct box){ 0 });
            if (w && grab.moved && e) {
                if (e == 16) {
                    w->rest = grab.at;
                    w->max = true;
                    w->snapped = false;
                    set_goal(w, D.work, true);
                } else {
                    win_snap(w, e);
                    w->rest = grab.at;
                }
            }
        } else if (grab.kind == G_SIZE) {
            grab.kind = G_NONE;
            if (grab.w) {
                if (grab.w->snapped) grab.w->max = grab.w->snapped = false;
            }
        } else if (grab.kind == G_DECO && b == 1) {
            struct window *w = grab.w;
            int k = deco_down;
            deco_down = 0;
            grab.kind = G_NONE;
            if (w) {
                damage_win(w);
                if (deco_at(w, D.mx, D.my) == k) {
                    if (k == 3) win_ask_close(w);
                    else if (k == 2) win_maximize(w, -1);
                    else win_minimize(w, true);
                }
            }
        } else if (grab.kind == G_SURF) {
            if (grab.s) surf_send(grab.s, S_BUTTON, b, 0, 0, 0);
            if (b == 1 || !grab.s) grab.kind = G_NONE;
        } else if (grab.kind == G_APP) {
            if (grab.w && grab.w->cl) {
                if (motion_due) send_motion();
                post(grab.w, S_BUTTON, b, 0, D.mods, 0, (D.mx - grab.w->x) / D.s, (D.my - grab.w->y) / D.s);
            }
            grab.kind = G_NONE;
        }
        pointer_moved();
        return;
    }
    if (grab.kind) {
        if (grab.kind != G_APP && grab.kind != G_SURF) return;
        if (grab.kind == G_APP && grab.w && grab.w->cl) {
            post(grab.w, S_BUTTON, b, 1, D.mods, dbl, (D.mx - grab.w->x) / D.s, (D.my - grab.w->y) / D.s);
            return;
        }
        grab.kind = G_NONE;
    }
    struct surf *s = surf_at(D.mx, D.my);
    if (!s || s->z < Z_POPUP) shell_popups_off();
    s = surf_at(D.mx, D.my);
    int e;
    struct window *w = (s && s->z > Z_WINDOWS) || D.locked ? NULL : win_at(D.mx, D.my, &e);
    grab.moved = false;
    grab.x = D.mx;
    grab.y = D.my;
    if (w) {
        if (D.focus != w) win_focus(w);
        else raise_win(w);
        int k = e ? 0 : deco_at(w, D.mx, D.my);
        grab.w = w;
        bool mod = D.mods & (M_SUPER | M_ALT) && !(D.mods & M_CTRL);
        if (e && b == 1) {
            grab.kind = G_SIZE;
            grab.edge = e;
            grab.at = win_box(w);
            w->want_an = false;
        } else if (k && b == 1) {
            grab.kind = G_DECO;
            deco_down = k;
            damage_win(w);
        } else if (mod && b == 1 && !w->full) {
            grab.kind = G_APP;
            begin_move(w);
        } else if (mod && b == 2 && !(w->flags & (W_FIXED | W_DIALOG)) && !w->full && !w->max) {
            grab.kind = G_SIZE;
            grab.edge = (D.mx < w->x + w->w / 2 ? 1 : 2) | (D.my < w->y + w->h / 2 ? 4 : 8);
            grab.at = win_box(w);
        } else {
            grab.kind = G_APP;
            if (motion_due) send_motion();
            post(w, S_BUTTON, b, 1, D.mods, dbl, (D.mx - w->x) / D.s, (D.my - w->y) / D.s);
        }
    } else if (s) {
        grab.kind = G_SURF;
        grab.s = s;
        surf_send(s, S_BUTTON, b, 1, dbl, 0);
        if (s->z < Z_WINDOWS && !D.locked) win_focus(NULL);
    } else if (!D.locked) {
        win_focus(NULL);
        shell_desktop_click(b, dbl);
    }
}

static void scroll(float y, float x, int mods) {  // positive: down and to the right
    TRACE("scroll %.3f %.3f %d\n", y, x, mods);
    struct surf *s = surf_at(D.mx, D.my);
    int e;
    struct window *w = (s && s->z > Z_WINDOWS) || D.locked ? NULL : win_at(D.mx, D.my, &e);
    if (w && w->cl) {
        struct msg m = { .type = S_WHEEL, .win = w->id, .c = mods, .x = x, .y = y };
        client_send(w->cl, &m, NULL, 0, -1);
    } else if (s && y && mods == D.mods) surf_send(s, S_WHEEL, 0, 0, 0, y);
}

static void wheel(float y, float x) {  // of a mouse: positive is up and to the right
    if (P.natural_scroll) scroll(y, -x, D.mods);
    else scroll(-y, x, D.mods);
}

// ---- what touch.c makes of fingers --------------------------------------------------------------
void pad_move(float dx, float dy) {
    static float ax, ay;
    ax += dx * D.s;
    ay += dy * D.s;
    int x = (int)ax, y = (int)ay;
    ax -= x;
    ay -= y;
    if (!x && !y) return;
    D.mx = CLAMP(D.mx + x, 0, D.w - 1);
    D.my = CLAMP(D.my + y, 0, D.h - 1);
    pointer_moved();
}

void pad_press(int b, bool down, bool single) {
    if (single) last = 0;
    press(P.left_handed && b < 3 ? 3 - b : b, down);
}

void pad_wheel(float y, float x,
    bool zoom) {  // how the fingers move; the page follows them unless somebody wants it the other way
    if (zoom) scroll(-y, 0, D.mods | M_CTRL);
    else if (P.touch_natural) scroll(-y, -x, D.mods);
    else scroll(y, x, D.mods);
}

// ---- keyboard -----------------------------------------------------------------------------------
static struct {
    int code;
    double at;
} rep;

static bool super_alone, altgr;

static struct surf *key_surf(void) {
    struct surf *b = NULL;
    for (int i = 0; i < D.nsurf; i++)
        if (D.surf[i]->on && D.surf[i]->keys && (!b || D.surf[i]->z > b->z) && (!D.locked || D.surf[i]->z >= Z_LOCK))
            b = D.surf[i];
    return b;
}

static void leds(void) {
    if (in_fd >= 0) {
        struct vx_input e = { .type = VX_LED, .value = (D.mods & M_NUM ? 1 : 0) | (D.mods & M_CAPS ? 2 : 0) };
        write(in_fd, &e, sizeof(e));
    }
}

void media_send(struct client *c, int what, int value) {
    struct msg m = { .type = S_MEDIA, .a = what, .b = value };
    client_send(c, &m, NULL, 0, -1);
}

void desk_paste(void) {
    if (!D.focus || D.focus->closing || D.locked) return;
    send_clip(D.focus->cl);
    struct msg m = { .type = S_KEY,
        .win = D.focus->id,
        .a = 47,
        .b = M_CTRL | (strcmp(D.focus->app, "terminal") ? 0 : M_SHIFT),
        .c = 'v' };
    client_send(D.focus->cl, &m, NULL, 0, -1);
}

void key_to(struct window *w, int code) {
    struct msg m = { .type = S_KEY, .win = w->id, .a = code };
    client_send(w->cl, &m, NULL, 0, -1);
}

static void key_out(int code, u32 ch, bool repeat) {
    struct surf *s = key_surf();
    if (s) {
        evq_push(&s->q, (struct ev){ .type = S_KEY, .a = code, .b = D.mods & 15, .c = ch, .d = repeat });
        s->dirty = true;
    } else if (D.focus && !D.locked) {
        struct msg m = { .type = S_KEY, .win = D.focus->id, .a = code, .b = D.mods & 15, .c = ch, .d = repeat };
        client_send(D.focus->cl, &m, NULL, 0, -1);
    }
}

static void key_press(int code, bool repeat) {
    if (code >= 71 && code <= 83 && !(D.mods & M_NUM)) {
        int n = keymap_nav(code);
        if (n) code = n;
        else if (code == 76) return;
    }
    bool cmd = D.mods & (M_CTRL | M_SUPER) || (D.mods & M_ALT && !altgr);
    u32 c = cmd ? keymap_shortcut(code, D.mods) : 0;
    if (code == 28 || code == 96 || code == 14 || code == 15 || code == 1) c = 0;
    if (!D.locked && !repeat && shell_key(code, D.mods & 15, c, true)) return;
    if (D.locked && (code == 113 || code == 114 || code == 115 || code == 224 || code == 225)) {
        shell_key(code, 0, 0, true);
        return;
    }
    if (cmd || code == 28 || code == 96 || code == 14 || code == 15 || code == 1 || code == 111) {
        key_out(code, c, repeat);
        return;
    }
    u32 t[2];
    int n = keymap_text(code, (D.mods & (M_SHIFT | M_CAPS | M_NUM)) | (altgr ? 64 : 0), t);
    if (n)
        for (int i = 0; i < n; i++) key_out(code, t[i], repeat);
    else key_out(code, 0, repeat);
}

static void key_event(int code, int val) {
    if (val == 2 || code > 255) return;
    if (D.focus && D.focus->held && !D.locked && !key_surf()) {  // games
        struct msg m = { .type = S_HELD, .win = D.focus->id, .a = code, .b = val };
        client_send(D.focus->cl, &m, NULL, 0, -1);
    }
    int m = code == 42 || code == 54 ? M_SHIFT
        : code == 29 || code == 97   ? M_CTRL
        : code == 56                 ? M_ALT
        : code == 125 || code == 126 ? M_SUPER
                                     : 0;
    bool gr = code == 100;
    if (gr && !strcmp(P.keymap, "us")) {
        m = M_ALT;
        gr = false;
    }
    if (gr) altgr = val;
    if (m) {
        if (val) D.mods |= m;
        else D.mods &= ~m;
        if (m == M_SUPER) {
            if (val) super_alone = true;
            else if (super_alone && !D.locked && D.t - 0 >= 0) {
                super_alone = false;
                shell_super();
            }
        } else super_alone = false;
        if (!val) shell_mods(D.mods);
        return;
    }
    if (gr) return;
    if (val) {
        super_alone = false;
        touch_typing();
    }
    if (code == 58 || code == 69) {
        if (val) {
            D.mods ^= code == 58 ? M_CAPS : M_NUM;
            leds();
            parts_touch();
        }
        return;
    }
    if (val) {
        rep.code = code;
        rep.at = D.t + P.repeat_delay / 1000.0;
        key_press(code, false);
    } else {
        if (rep.code == code) rep.code = 0;
        if (!D.locked) shell_key(code, D.mods & 15, 0, false);
    }
}

static void input_read(void) {
    struct vx_input e[128];
    ssize_t n;
    static float ax, ay;
    bool moved = false;
    while (in_fd >= 0 && (n = read(in_fd, e, sizeof(e))) > 0)
        for (int i = 0; i < (int)(n / sizeof(e[0])); i++) {
            D.last_input = D.t;
            if (D.blank) {
                D.blank = false;
                damage_all();
                present((struct box){ 0, 0, D.w, D.h });
            }
            if (e[i].type == VX_TOUCH || e[i].type == VX_TOUCH_END) {
                touch_event(&e[i]);
                continue;
            }
            touch_stop();
            if (e[i].type == VX_REL && e[i].code < 2) {
                float d = e[i].value, a = fabsf(d),
                      k = P.mouse_speed * D.s * (a > 4 ? 1 + MIN((a - 4) * 0.045f, 1.2f) : 1);
                float *r = e[i].code ? &ay : &ax;
                *r += d * k;
                int t = (int)*r;
                *r -= t;
                if (e[i].code) D.my = CLAMP(D.my + t, 0, D.h - 1);
                else D.mx = CLAMP(D.mx + t, 0, D.w - 1);
                moved = true;
            } else if (e[i].type == VX_ABS && e[i].code < 2) {
                int v = e[i].value;
                if (e[i].code) D.my = CLAMP((int)((i64)v * D.h / 65536), 0, D.h - 1);
                else D.mx = CLAMP((int)((i64)v * D.w / 65536), 0, D.w - 1);
                moved = true;
            } else if (e[i].type == VX_REL) {
                if (moved) pointer_moved();
                moved = false;
                if (e[i].code == 8) wheel(e[i].value, 0);
                else if (e[i].code == 6) wheel(0, e[i].value);
            } else if (e[i].type == VX_KEY && e[i].code >= 272 && e[i].code <= 276) {
                if (moved) pointer_moved();
                moved = false;
                super_alone = false;
                int b = e[i].code - 271;
                if (b > 3) {
                    if (e[i].value && D.focus && !D.locked) {
                        u32 m = D.mods;
                        D.mods = M_ALT;
                        key_out(b == 4 ? 105 : 106, 0, false);
                        D.mods = m;
                    }
                    continue;
                }
                if (P.left_handed && b < 3) b = 3 - b;
                press(b, e[i].value);
            } else if (e[i].type == VX_KEY) {
                if (moved) pointer_moved();
                moved = false;
                key_event(e[i].code, e[i].value);
            }
        }
    if (moved) pointer_moved();
}

// ---- settings -----------------------------------------------------------------------------------
static void set_screen(void) {
    D.w = fb.i.width;
    D.h = fb.i.height;
    D.s = P.scale > 0.4f ? P.scale : D.h >= 2000 ? 2 : D.w >= 2500 && D.h >= 1400 ? 1.5f : 1;
    D.mx = CLAMP(D.mx, 0, D.w - 1);
    D.my = CLAMP(D.my, 0, D.h - 1);
    if (!D.back || D.back->w != D.w || D.back->h != D.h) {
        image_free(D.back);
        D.back = image_new(D.w, D.h);
        if (!D.back) {
            fprintf(stderr, "aura: out of memory\n");
            exit(1);
        }
        memset(D.back->px, 0, (size_t)D.w * D.h * 4);
    }
}

void light_update(void) {
    bool on = P.night == 1;
    if (P.night == 2) {
        time_t t = time(NULL);
        int h = localtime(&t)->tm_hour;
        on = h >= 20 || h < 7;
    }
    float w = on ? clampf(P.night_warm, 0, 1) : 0, k = 256 * CLAMP(P.bright, 20, 100) / 100.0f;
    static float was = -1, was_k = -1;
    if (w == was && k == was_k) return;
    was = w;
    was_k = k;
    night_on = w > 0 || k < 256;
    night_k = _mm_set_epi16(
        256, k, k * (1 - 0.28f * w), k * (1 - 0.68f * w), 256, k, k * (1 - 0.28f * w), k * (1 - 0.68f * w));
    night_k = _mm_shufflelo_epi16(_mm_shufflehi_epi16(night_k, _MM_SHUFFLE(3, 2, 1, 0)), _MM_SHUFFLE(3, 2, 1, 0));
    damage_all();
}

void light_save(void) {
    prefs_write();
    struct msg t = { .type = S_THEME };
    for (struct client *c = D.clients; c; c = c->next) client_send(c, &t, NULL, 0, -1);
}

static void set_mode(void) {  // the resolution from the settings, where the display can change it
    int w, h;
    if (fb.fd < 0 || !fb.i.can_modeset || sscanf(P.mode, "%dx%d", &w, &h) != 2 ||
        (w == (int)fb.i.width && h == (int)fb.i.height))
        return;
    u32 m[2] = { w, h }, old[2] = { fb.i.width, fb.i.height };
    if (ioctl(fb.fd, VXFB_SETMODE, m) || !screen_map()) {
        ioctl(fb.fd, VXFB_SETMODE, old);
        screen_map();
    }
}

static void apply_settings(void) {
    int w = D.w, h = D.h;
    float s = D.s;
    set_mode();
    set_screen();
    keymap_set(P.keymap);
    wall_start();
    light_update();
    shell_layout();
    struct box k = shell_work();
    bool changed = memcmp(&k, &D.work, sizeof(k)) || w != D.w || h != D.h || s != D.s;
    D.work = k;
    surfs_dirty();
    struct msg m = { .type = S_HELLO, .a = D.w, .b = D.h, .x = D.s }, t = { .type = S_THEME };
    for (struct client *c = D.clients; c; c = c->next) {
        client_send(c, &m, NULL, 0, -1);
        client_send(c, &t, NULL, 0, -1);
    }
    for (int i = 0; i < D.nwin; i++) {
        struct window *v = D.win[i];
        if (!v->shown) continue;
        float q = D.s / s;
        if (v->full) v->goal = (struct box){ 0, 0, D.w, D.h };
        else if (v->max && !v->snapped) v->goal = D.work;
        else if (changed) {
            int bw = MIN((int)(v->w * q), k.x1 - k.x0), bh = MIN((int)(v->h * q), k.y1 - k.y0),
                x = CLAMP(v->x, k.x0, MAX(k.x0, k.x1 - bw)), y = CLAMP(v->y, k.y0, MAX(k.y0, k.y1 - bh));
            v->goal = (struct box){ x, y, x + bw, y + bh };
        }
        v->cfg_w = 0;
        v->cfg_out = false;
        v->keep_r = v->keep_b = v->want_an = false;
        configure(v);
        settle(v);
    }
    damage_all();
}

void desk_reload(void) {
    prefs_load();
    apply_settings();
}

static void own_save(void) { apply_settings(); }

void desk_shot(int x, int y, int w, int h) {
    struct image *m = image_new(w, h);
    if (!m) return;
    for (int j = 0; j < h; j++) memcpy(m->px + (size_t)j * w, D.back->px + (size_t)(y + j) * D.w + x, (size_t)w * 4);
    char p[PATH_MAX];
    time_t t = time(NULL);
    snprintf(p, sizeof(p), "%s/Pictures", home_dir());
    mkdirs(p);
    strftime(p + strlen(p), 64, "/Screenshot %Y-%m-%d %H.%M.%S.png", localtime(&t));
    sound_play("screenshot");
    bool ok = !image_save_png(m, p);
    image_free(m);
    shell_notify(ok ? "Screenshot saved" : "The screenshot could not be saved", ok ? short_path(p) : strerror(errno),
        "g-shot", "screenshot");
}

// ---- the loop -----------------------------------------------------------------------------------
static bool step_animations(void) {  // marks what moves; true while something does
    bool on = false;
    if (ws_t) {
        float k = ease((D.t - ws_t) / 0.24);
        ws_shift = (D.ws > ws_from ? 1 : -1) * (1 - k);
        if (k >= 1) {
            ws_t = 0;
            ws_shift = 0;
        } else on = true;
        damage_all();
    }
    for (int i = D.nwin - 1; i >= 0; i--) {
        struct window *w = D.win[i];
        if (!w->an) continue;
        float a;
        static struct box last[LEN(D.win)];
        struct box b = with_shadow(an_box(w, &a));
        damage_box(b.x0, b.y0, b.x1, b.y1);
        damage_box(last[i].x0, last[i].y0, last[i].x1, last[i].y1);
        last[i] = b;
        if (D.t - w->an_t >= w->an_len) {
            int k = w->an;
            w->an = AN_NONE;
            damage_win(w);
            last[i] = (struct box){ 0 };
            if (k == AN_CLOSE) win_free(w);
        } else on = true;
    }
    for (int i = 0; i < D.nsurf; i++) {
        struct surf *s = D.surf[i];
        if (!s->fade) continue;
        struct box b = surf_box(s);
        int m = (int)(MAX(fabsf(s->slide_x), fabsf(s->slide_y)) * D.s) + 2;
        damage_box(b.x0 - m, b.y0 - m, b.x1 + m, b.y1 + m);
        if (D.t - s->t0 > (s->fade > 0 ? 0.18 : 0.13)) {
            s->fade = 0;
            if (!s->on) {
                image_free(s->px);
                s->px = NULL;
            }
        } else on = true;
    }
    if (fade_to) {
        wall_fade();
        on = fade_to != NULL || on;
    }
    return on;
}

static double next_frame;
static bool moving;

static void render(void) {
    for (int i = 0; i < D.nsurf; i++) {
        struct surf *s = D.surf[i];
        if (s->on && (s->dirty || s->q.n || (s->ui.wake && s->ui.wake <= D.t + 0.001))) {
            surf_draw(s);
            if (s == hover_surf && !grab.kind) D.cursor = s->ui.cursor;
        }
    }
    moving = step_animations();
    if (!D.blank) {
        struct box l[LEN(dmg)];
        int n = ndmg;
        memcpy(l, dmg, sizeof(l));
        ndmg = 0;
        for (int i = 0; i < n; i++) compose(l[i]);
        for (int i = 0; i < n; i++) present(l[i]);
    } else ndmg = 0;
    for (int i = 0; i < D.nwin; i++) {
        struct window *w = D.win[i];
        if (!w->waiting) continue;
        bool seen = win_here(w) && !D.blank && !(D.locked && !w->an);
        if (!seen && D.t - w->told < 0.25) continue;
        w->waiting = false;
        w->told = D.t;
        post(w, S_FRAME, 0, 0, 0, 0, 0, 0);
    }
}

static double min_t(double a, double b) { return a <= 0 ? b : b <= 0 ? a : MIN(a, b); }

// Tests run the desktop with AURA_SCREEN=1280x800 in memory; AURA_SCRIPT holds commands: move X Y, click [X Y], right,
// double, down, up, drag X Y X Y, scroll N, key ctrl+a, type TEXT, run COMMAND, wait SECONDS, shot FILE.png, quit
static const char *script;
static double script_t;

static void script_key(int code, int mods) {
    static const int mk[] = { 42, 29, 56, 125 };
    for (int i = 0; i < 4; i++)
        if (mods & 1 << i) key_event(mk[i], 1);
    key_event(code, 1);
    key_event(code, 0);
    for (int i = 3; i >= 0; i--)
        if (mods & 1 << i) key_event(mk[i], 0);
}

#ifdef VX_HOST
static void write_list(
    const char *file) {  // windows, and what the parts of the desktop show and where they can be clicked
    FILE *o = fopen(file, "w");
    char part[1100], l[4096], *e;
    snprintf(part, sizeof(part), "%s.part", file);
    fprintf(o, "%d\t%d\t0\t0\tpointer\tworkspace %d\n", D.mx, D.my, D.ws + 1);
    for (int i = 0; i < D.nwin; i++) {
        struct window *w = D.win[i];
        fprintf(o, "%d\t%d\t%d\t%d\twindow\t%s “%s” workspace %d%s%s%s%s%s\n", w->x, w->y, w->w, w->h, w->app, w->title,
            w->ws + 1, w->min ? " small" : "", w->max ? " large" : "", w->full ? " full" : "",
            w->flags & W_ONTOP ? " above" : "", D.focus == w ? " focus" : "");
    }
    for (int i = 0; i < D.nsurf; i++) {
        struct surf *s = D.surf[i];
        if (!s->on) continue;
        ui_list = fopen(part, "w");
        surf_draw(s);
        fclose(ui_list);
        ui_list = NULL;
        FILE *f = fopen(part, "r");
        while (fgets(l, sizeof(l), f)) {
            float x = strtof(l, &e), y = strtof(e, &e);
            fprintf(o, "%.0f\t%.0f%.*s\t%s\n", x + s->x / D.s, y + s->y / D.s, (int)strcspn(e, "\n"), e, s->name);
        }
        fclose(f);
    }
    fclose(o);
    unlink(part);
}
#endif

static bool script_step(void) {
    while (*script == ' ' || *script == ';' || *script == '\n') script++;
    if (!*script) return false;
    char c[1024], a[1024];
    int n = strcspn(script, ";\n"), x, y, x1, y1;
    float f, g;
    snprintf(c, sizeof(c), "%.*s", n, script);
    script += n;
    script_t = D.t + 0.03;
    D.last_input = D.t;
#define AT(px, py)                    \
    do {                              \
        D.mx = CLAMP(px, 0, D.w - 1); \
        D.my = CLAMP(py, 0, D.h - 1); \
        pointer_moved();              \
    } while (0)
    if (sscanf(c, "move %d %d", &x, &y) == 2) AT(x, y);
    else if (!strncmp(c, "click", 5) || !strncmp(c, "right", 5) || !strncmp(c, "double", 6)) {
        if (sscanf(c, "%*s %d %d", &x, &y) == 2) AT(x, y);
        int b = *c == 'r' ? 2 : 1;
        press(b, true);
        press(b, false);
        if (*c == 'd') {
            press(b, true);
            press(b, false);
        }
    } else if (!strcmp(c, "down")) press(1, true);
    else if (!strcmp(c, "up")) press(1, false);
    else if (sscanf(c, "drag %d %d %d %d", &x, &y, &x1, &y1) == 4) {
        AT(x, y);
        press(1, true);
        char t[600];
        int o = 0;
        for (int i = 1; i <= 10; i++)
            o += snprintf(t + o, sizeof(t) - o, "move %d %d;", x + (x1 - x) * i / 10, y + (y1 - y) * i / 10);
        char *all = malloc(strlen(script) + o + 8);
        sprintf(all, "%sup;%s", t, script);
        script = all;
    } else if (sscanf(c, "scroll %d", &x) == 1) wheel(-x, 0);
    else if (sscanf(c, "wait %f", &f) == 1) script_t = D.t + f;
    else if (!strncmp(c, "run ", 4)) launch_cmd(c + 4);
    else if (sscanf(c, "shot %1000s", a) == 1) {
        D.t = now_s();
        render();
        struct image m = { D.w, D.h, (u32 *)fb.px };
        for (int i = 0; i < D.w * D.h; i++) m.px[i] |= 0xFF000000;
        image_save_png(&m, a);
    }
#ifdef VX_HOST
    else if (sscanf(c, "list %1000s", a) == 1)
        write_list(a);
#endif
    else if (!strncmp(c, "type ", 5))
        for (const char *p = c + 5; *p; p++) {
            int k, m;
            u32 ch;
            char q[2] = { tolower(*p), 0 };
            static const char sh[] = "!1@2#3$4%5^6&7*8(9)0_-+={[}]:;\"'~`|\\<,>.?/";
            m = isupper(*p) ? M_SHIFT : 0;
            for (int i = 0; sh[i]; i += 2)
                if (sh[i] == *p) {
                    q[0] = sh[i + 1];
                    m = M_SHIFT;
                }
            int mm;
            if (*p == ' ') script_key(57, 0);
            else if (key_parse(q, &k, &mm, &ch)) script_key(k, m);
        }
    else if (sscanf(c, "key %1000s", a) == 1) {
        int k, m;
        u32 ch;
        if (!strcmp(a, "super")) {
            key_event(125, 1);
            key_event(125, 0);
        } else if (key_parse(a, &k, &m, &ch)) script_key(k, m);
    } else if (sscanf(c, "hold %1000s", a) == 1 || sscanf(c, "release %1000s", a) == 1)
        key_event(!strcmp(a, "alt") ? 56 : !strcmp(a, "super") ? 125 : 29, *c == 'h');
    else if (!strncmp(
                 c, "pad", 3)) {  // fingers on a pad of 110 x 60 mm, then the script waits 8 ms: pad X,Y [X,Y…] [press]
        struct vx_input ev = { .type = VX_TOUCH };
        const char *q = c + 3;
        static double pad_t;
        pad_t = MAX(pad_t + 0.008, D.t - 0.02);
        ev.time_ns = pad_t * 1e9;
        for (int id = 0, len; sscanf(q, " %f,%f%n", &f, &g, &len) == 2; q += len, id++) {
            ev.code = id;
            ev.value = (u32)(f / 110 * 65535) | (u32)(g / 60 * 65535) << 16;
            touch_event(&ev);
        }
        ev = (struct vx_input){
            .type = VX_TOUCH_END, .time_ns = ev.time_ns, .code = strstr(c, "press") != NULL, .value = 1100 | 600 << 16
        };
        touch_event(&ev);
        script_t = D.t + 0.006;
    } else if (!strcmp(c, "quit")) exit(0);
    else fprintf(stderr, "script: unknown command: %s\n", c);
#undef AT
    return true;
}

static void loop(void) {
    struct pollfd p[260];
    struct client *pc[260];
    for (;;) {
        D.t = now_s();
        double due = D.tick;
        if (rep.code) due = min_t(due, rep.at);
        if (motion_due) due = min_t(due, motion_t + 0.007);
        if (script) due = min_t(due, script_t);
        due = min_t(due, touch_due());
        if (clip.until) due = min_t(due, clip.until);
        bool draw = ndmg || moving;
        for (int i = 0; i < D.nsurf; i++) {
            struct surf *s = D.surf[i];
            if (!s->on) {
                draw |= s->fade != 0;
                continue;
            }
            draw |= s->dirty || s->q.n || s->fade;
            if (s->ui.wake) due = min_t(due, MAX(s->ui.wake, next_frame));
        }
        for (int i = 0; i < D.nwin; i++) {
            draw |= D.win[i]->an != 0;
            if (D.win[i]->waiting)
                due = min_t(due, win_here(D.win[i]) && !D.locked ? next_frame : D.win[i]->told + 0.26);
        }
        if (D.busy > D.t && kill(D.starting, 0) && errno == ESRCH) D.busy = due = 0;  // finished without a window
        if (D.busy > D.t) due = min_t(due, D.t + 0.045);
        if (draw || ws_t || fade_to) due = min_t(due, next_frame);
        int n = 0;
        p[n++] = (struct pollfd){ in_fd, POLLIN, 0 };
        p[n++] = (struct pollfd){ hp_fd, POLLIN, 0 };
        p[n++] = (struct pollfd){ listen_fd, POLLIN, 0 };
        p[n++] = (struct pollfd){ wake_fd[0], POLLIN, 0 };
        p[n++] = (struct pollfd){ shell_eye(), POLLIN, 0 };
        int first = n;
        for (struct client *c = D.clients; c && n < LEN(p); c = c->next) {
            pc[n] = c;
            p[n++] = (struct pollfd){ c->fd, POLLIN | (c->out ? POLLOUT : 0), 0 };
        }
        double left = due - now_s();
#ifndef VX_HOST
        if (left > 0.2) malloc_trim(16384);  // nothing to do for a while
#endif
        poll(p, n, left <= 0 ? 0 : (int)ceil(MIN(left, 60) * 1000));
        D.t = now_s();
        if (p[0].revents) input_read();
        touch_tick();
        if (clip.until && D.t >= clip.until) clipboard_set("", 0);
        if (rep.code && D.t >= rep.at) {
            rep.at = MAX(rep.at + 1.0 / MAX(P.repeat_rate, 1), D.t);
            key_press(rep.code, true);
        }
        if (script && D.t >= script_t && !script_step()) script = NULL;
        if (p[1].revents & POLLIN) {
            struct vx_hotplug h;
            if (read(hp_fd, &h, sizeof(h)) == sizeof(h)) {
                shell_hotplug(&hp, &h);
                hp = h;
            }
        }
        if (p[2].revents) client_new();
        if (p[3].revents) {
            struct wjob *j;
            if (read(wake_fd[0], &j, sizeof(j)) == sizeof(j)) wall_done(j);
        }
        if (p[4].revents) shell_news();
        for (int i = first; i < n; i++) {
            if (p[i].revents & POLLOUT) client_flush(pc[i]);
            if (p[i].revents & (POLLIN | POLLHUP | POLLERR)) client_read(pc[i]);
        }
        for (struct client *c = D.clients, *x; c; c = x) {
            x = c->next;
            if (c->dead) client_drop(c);
        }
        if (motion_due && D.t - motion_t >= 0.007) send_motion();
        if (D.t >= D.tick) {
            light_update();
            D.tick = D.t + 60;
            double next = shell_tick(D.t);
            D.tick = min_t(D.tick, next);
        }
        pointer_rests();
        cursor_update();
        if (D.t >= next_frame) {
            render();
            next_frame = D.t + 1 / 60.0;
        }
    }
}

// ---- start --------------------------------------------------------------------------------------
static void listen_up(int uid, int gid) {
    const char *p = getenv("AURA_SOCKET");
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", p ? p : AURA_SOCK);
    unlink(a.sun_path);
    listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    mode_t m = umask(0177);
    if (bind(listen_fd, (void *)&a, sizeof(a)) || listen(listen_fd, 16)) perror("aura: socket");
    umask(m);
    if (!getuid()) chown(a.sun_path, uid, gid);
}

void drop_root(const char *user) {  // the session belongs to the user; screen and input stay open
    struct passwd *pw = getpwnam(user);
    if (!pw) {
        listen_up(getuid(), getgid());
        snprintf(D.user, sizeof(D.user), "%s", getenv("USER") ? getenv("USER") : "user");
        test_apps_env();
        return;
    }
    listen_up(pw->pw_uid, pw->pw_gid);
    snprintf(D.user, sizeof(D.user), "%s", pw->pw_name);
    if (!getuid()) {
        if (initgroups(pw->pw_name, pw->pw_gid) || setgid(pw->pw_gid) || setuid(pw->pw_uid)) {
            perror("aura: setuid");
            exit(1);
        }
        setenv("HOME", pw->pw_dir, 1);
        setenv("USER", pw->pw_name, 1);
        setenv("LOGNAME", pw->pw_name, 1);
        user_env(pw->pw_dir);
        setenv("SHELL", pw->pw_shell && *pw->pw_shell ? pw->pw_shell : "/bin/sh", 1);
        setenv("TERM", "xterm-256color", 1);
        if (chdir(pw->pw_dir)) chdir("/");
    }
    test_apps_env();
}

static void ended(int s) {
    (void)s;
    _exit(0);
}

void session_start(void) {
    prefs_load();
    apply_settings();
}

void screen_start(void) { apply_settings(); }

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);
    signal(SIGTERM, ended);
    setenv("PATH", getenv("PATH") ? getenv("PATH") : "/bin:/usr/bin", 0);
    if (!screen_open()) {
        fprintf(stderr, "aura: no usable screen (/dev/fb0): %s\n", strerror(errno));
        return 1;
    }
    in_fd = D.test ? -1 : open("/dev/input/events", O_RDWR | O_CLOEXEC | O_NONBLOCK);
    hp_fd = open("/dev/hotplug", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (hp_fd >= 0) read(hp_fd, &hp, sizeof(hp));
    pipe2(wake_fd, O_CLOEXEC);
    D.live = !access("/run/live", F_OK);
    D.t = D.last_input = now_s();
    D.mods = M_NUM;
    touch_init();
    prefs_saved = own_save;
    theme_update();
    set_screen();
    D.mx = D.w / 2;
    D.my = D.h / 2;
    keymap_set(P.keymap);
    leds();
    script = getenv("AURA_SCRIPT");
    shell_init();  // for the passphrase, too: Shift, the volume keys and new devices lead into the shell
    if (argc > 2 && !strcmp(argv[1], "--unlock")) {
        wall_start();
        greet_unlock(argv[2]);
    } else greet_start();
    loop();
}
