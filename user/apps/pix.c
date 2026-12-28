// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures: copying, cutting, colours, saving, animations, thumbnails, the clipboard.
#include "pix.h"

struct image *pix_copy(const struct image *m) {
    struct image *o = image_new(m->w, m->h);
    if (o) memcpy(o->px, m->px, (size_t)m->w * m->h * 4);
    return o;
}

struct image *pix_crop(const struct image *m, int x, int y, int w, int h) {
    struct image *o = image_new(w, h);
    if (!o) return NULL;
    int a = MAX(0, -x), b = MIN(w, m->w - x);
    if (b > a)
        for (int j = MAX(0, -y); j < MIN(h, m->h - y); j++)
            memcpy(o->px + (size_t)j * w + a, m->px + (size_t)(y + j) * m->w + x + a, (size_t)(b - a) * 4);
    return o;
}

static inline u32 mix4(u32 a, u32 b, u32 t) {
    u32 rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF,
        ag = ((a >> 8 & 0xFF00FF) * (256 - t) + (b >> 8 & 0xFF00FF) * t) & 0xFF00FF00;
    return rb | ag;
}

struct image *pix_tilt(const struct image *m, float deg) {
    struct image *o = image_new(m->w, m->h);
    if (!o) return NULL;
    float a = deg * (float)M_PI / 180, c = cosf(a), s = sinf(a),
          k = 1 / (fabsf(c) + fabsf(s) * MAX((float)m->w / m->h, (float)m->h / m->w)), cx = (m->w - 1) / 2.0f,
          cy = (m->h - 1) / 2.0f;
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            float dx = (x - cx) * k, dy = (y - cy) * k, u = clampf(cx + dx * c + dy * s, 0, m->w - 1),
                  v = clampf(cy - dx * s + dy * c, 0, m->h - 1);
            int i = (int)u, j = (int)v, i1 = MIN(i + 1, m->w - 1), j1 = MIN(j + 1, m->h - 1);
            u32 fx = (u - i) * 256, fy = (v - j) * 256;
            const u32 *p = m->px + (size_t)j * m->w, *q = m->px + (size_t)j1 * m->w;
            o->px[(size_t)y * m->w + x] = mix4(mix4(p[i], p[i1], fx), mix4(q[i], q[i1], fx), fy);
        }
    return o;
}

// ---- colours ------------------------------------------------------------------------------------
const char *const FX_NAME[NFX] = { "Original", "Vivid", "Warm", "Cool", "Faded", "Black and white", "Noir", "Sepia" };

bool pix_same(const struct grade *g) {
    return !g->light && !g->contrast && !g->color && !g->warm && !g->sharp && !g->filter;
}

static void sharpen(struct image *m, float k) {
    int w = m->w, h = m->h;
    if (w < 3 || h < 3) return;
    struct image *s = pix_copy(m);
    if (!s) return;
    int a = (int)(k * 220);
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x < w - 1; x++) {
            size_t i = (size_t)y * w + x;
            u32 p = s->px[i], al = p >> 24, o = al << 24;
            for (int sh = 0; sh < 24; sh += 8) {
                int v = p >> sh & 255,
                    n = (s->px[i - 1] >> sh & 255) + (s->px[i + 1] >> sh & 255) + (s->px[i - w] >> sh & 255) +
                    (s->px[i + w] >> sh & 255);
                o |= (u32)CLAMP(v + (4 * v - n) * a / 512, 0, (int)al) << sh;
            }
            m->px[i] = o;
        }
    image_free(s);
}

void pix_adjust(struct image *m, const struct grade *g0) {
    if (pix_same(g0)) return;
    struct grade g = *g0;
    bool mono = false;
    float sep = 0, lift = 0;
    switch (g.filter) {
    case FX_VIVID:
        g.contrast += 0.12f;
        g.color += 0.4f;
        break;
    case FX_WARM:
        g.warm += 0.35f;
        g.color += 0.08f;
        break;
    case FX_COOL: g.warm -= 0.35f; break;
    case FX_FADE:
        g.contrast -= 0.22f;
        g.color -= 0.25f;
        lift = 0.07f;
        break;
    case FX_MONO: mono = true; break;
    case FX_NOIR:
        mono = true;
        g.contrast += 0.4f;
        g.light -= 0.04f;
        break;
    case FX_SEPIA:
        mono = true;
        sep = 1;
        break;
    }
    u8 lut[3][256];
    float co = g.contrast >= 0 ? 1 + g.contrast * 1.6f : 1 + g.contrast * 0.85f, gam = exp2f(-g.light * 1.1f);
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 256; i++) {
            float v = i / 255.0f;
            v = powf(v, gam);
            v = (v - 0.5f) * co + 0.5f;
            v *= 1 + (c == 2 ? 0.18f : c == 1 ? 0.03f : -0.2f) * g.warm;
            if (sep) v = c == 2 ? v * 1.05f + 0.03f : c == 1 ? v * 0.9f + 0.015f : v * 0.7f;
            v = lift + v * (1 - lift * 1.4f);
            lut[c][i] = clampf(v, 0, 1) * 255 + 0.5f;
        }
    int sat = (int)((mono ? 0 : g.color >= 0 ? 1 + g.color * 1.3f : 1 + g.color) * 256);
    size_t n = (size_t)m->w * m->h;
    for (size_t i = 0; i < n; i++) {
        u32 p = m->px[i], a = p >> 24;
        if (!a) continue;
        int r = p >> 16 & 255, gr = p >> 8 & 255, b = p & 255;
        if (a < 255) {
            r = MIN(r * 255 / a, 255u);
            gr = MIN(gr * 255 / a, 255u);
            b = MIN(b * 255 / a, 255u);
        }
        if (sat != 256) {
            int y = (r * 77 + gr * 150 + b * 29) >> 8;
            r = CLAMP(y + ((r - y) * sat >> 8), 0, 255);
            gr = CLAMP(y + ((gr - y) * sat >> 8), 0, 255);
            b = CLAMP(y + ((b - y) * sat >> 8), 0, 255);
        }
        m->px[i] = premul(a << 24 | (u32)lut[2][r] << 16 | (u32)lut[1][gr] << 8 | lut[0][b]);
    }
    if (g.sharp > 0) sharpen(m, g.sharp);
    else if (g.sharp < 0) image_blur(m, (int)ceilf(-g.sharp * MAX(m->w, m->h) / 160.0f));
}

void pix_mosaic(struct image *m, int x, int y, int w, int h, int size) {
    int x1 = MIN(x + w, m->w), y1 = MIN(y + h, m->h);
    x = MAX(x, 0);
    y = MAX(y, 0);
    size = MAX(size, 2);
    for (int j = y; j < y1; j += size)
        for (int i = x; i < x1; i += size) {
            u32 s[4] = { 0 }, k = 0;
            int ie = MIN(i + size, x1), je = MIN(j + size, y1);
            for (int b = j; b < je; b++)
                for (int a = i; a < ie; a++, k++) {
                    u32 p = m->px[(size_t)b * m->w + a];
                    for (int c = 0; c < 4; c++) s[c] += p >> (c * 8) & 255;
                }
            u32 v = 0;
            for (int c = 0; c < 4; c++) v |= s[c] / k << (c * 8);
            for (int b = j; b < je; b++)
                for (int a = i; a < ie; a++) m->px[(size_t)b * m->w + a] = v;
        }
}

// ---- files --------------------------------------------------------------------------------------
int pix_save(const struct image *m, const char *path, int quality) {
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    int r;
    bool jpg = ext_in(path, "jpg jpeg"), bmp = ext_in(path, "bmp");
    if (jpg || bmp) {  // these have no transparency: white below
        struct image *o = pix_copy(m);
        if (!o) return -1;
        size_t n = (size_t)m->w * m->h, len = 0;
        for (size_t i = 0; i < n; i++)
            if (o->px[i] >> 24 != 255) o->px[i] = over(0xFFFFFFFF, o->px[i]);
        void *b = NULL;
        if (jpg) b = image_jpeg(o, quality, &len);
        else {
            size_t row = ((size_t)m->w * 3 + 3) & ~(size_t)3;
            len = 54 + row * m->h;
            u8 *d = b = calloc(1, len);
            if (d) {
                d[0] = 'B';
                d[1] = 'M';
                u32 h[13] = { len, 0, 54, 40, m->w, m->h, 1 | 24 << 16, 0, row * m->h, 2835, 2835, 0, 0 };
                memcpy(d + 2, h, 52);
                for (int y = 0; y < m->h; y++) {
                    u8 *q = d + 54 + row * (m->h - 1 - y);
                    for (int x = 0; x < m->w; x++) {
                        u32 v = o->px[(size_t)y * m->w + x];
                        *q++ = v;
                        *q++ = v >> 8;
                        *q++ = v >> 16;
                    }
                }
            }
        }
        image_free(o);
        r = b ? write_file(path, b, len) : -1;
        free(b);
        return r;
    }
    r = image_save_png(m, tmp);
    if (!r) {
        struct stat st;
        if (!stat(path, &st)) chmod(tmp, st.st_mode & 07777);
        r = rename(tmp, path);
    }
    if (r) {
        int e = errno;
        unlink(tmp);
        errno = e;
    }
    return r ? -1 : 0;
}

static int gif_count(const u8 *d, size_t n) {  // the pictures in a GIF file, without unpacking them
    if (n < 13) return 0;
    size_t i = 13 + (d[10] & 0x80 ? 3u << ((d[10] & 7) + 1) : 0);
    int k = 0;
    while (i < n) {
        if (d[i] == 0x21) i += 2;
        else if (d[i] == 0x2C) {
            if (i + 10 >= n) break;
            k++;
            i += 10 + (d[i + 9] & 0x80 ? 3u << ((d[i + 9] & 7) + 1) : 0) + 1;
        } else break;
        while (i < n && d[i]) i += d[i] + 1;
        i++;
    }
    return k;
}

bool pix_frames(const char *path, struct frames *f) {
    *f = (struct frames){ 0 };
    size_t n;
    char *d = read_file(path, &n);
    if (!d) return false;
    int k = n > 6 && !memcmp(d, "GIF8", 4) ? gif_count((u8 *)d, n) : 1;
    if (k > 1) {
        u32 w = (u8)d[6] | (u8)d[7] << 8, h = (u8)d[8] | (u8)d[9] << 8;
        f->cut = (u64)w * h * k > 40000000;
        if (!f->cut) f->n = image_decode_all(d, n, &f->m, &f->ms);
    }
    if (n > 30 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBPVP8X", 8) && d[20] & 2)
        f->n = webp_all(d, n, &f->m, &f->ms, 40e6f);
    if (f->n < 1) {
        struct image *m = image_decode(d, n);
        if (m) {
            f->m = malloc(sizeof(*f->m));
            f->ms = calloc(1, sizeof(int));
            f->m[0] = m;
            f->n = 1;
        }
    }
    free(d);
    return f->n > 0;
}

void frames_free(struct frames *f) {
    for (int i = 0; i < f->n; i++) image_free(f->m[i]);
    free(f->m);
    free(f->ms);
    *f = (struct frames){ 0 };
}

// ---- on the screen ------------------------------------------------------------------------------
void pix_checker(struct canvas *c, struct rect r) {
    struct box b = clip_to(c, r);
    fill(c, r, T.dark ? RGB(0x2A2C33) : RGB(0xFFFFFF));
    color k = T.dark ? RGB(0x34363E) : RGB(0xE3E5EA);
    struct box p = c->clip;
    float x0 = p.x0 / c->s - c->ox, y0 = p.y0 / c->s - c->oy, x1 = p.x1 / c->s - c->ox, y1 = p.y1 / c->s - c->oy;
    for (int j = MAX(0, (int)((y0 - r.y) / 8)); r.y + j * 8 < y1; j++)
        for (int i = MAX(0, (int)((x0 - r.x) / 8)); r.x + i * 8 < x1; i++)
            if ((i + j) & 1) fill(c, R(r.x + i * 8, r.y + j * 8, 8, 8), k);
    c->clip = b;
}

void view_drop(struct view *v) {
    image_free(v->im);
    *v = (struct view){ 0 };
}

// a picture that is shown much larger than it is: pixels with clear edges
struct coarse {
    struct image m;
    struct box b;
};

static void coarse_draw(struct canvas *c, const void *p) {
    const struct coarse *q = p;
    const struct image *m = &q->m;
    struct box b = q->b;
    int w = b.x1 - b.x0, h = b.y1 - b.y0, x0 = MAX(b.x0, c->clip.x0), x1 = MIN(b.x1, c->clip.x1),
        y0 = MAX(b.y0, c->clip.y0), y1 = MIN(b.y1, c->clip.y1), was = -1;
    if (x1 <= x0) return;
    u32 *row = malloc((size_t)(x1 - x0) * 4);
    for (int y = y0; row && y < y1; y++) {
        int sy = (long)(y - b.y0) * m->h / h;
        if (sy != was)
            for (int x = x0; x < x1; x++) row[x - x0] = m->px[(size_t)sy * m->w + (long)(x - b.x0) * m->w / w];
        was = sy;
        span_over(c->px + (size_t)y * c->stride + x0, row, x1 - x0, 255);
    }
    free(row);
}

void view_draw(struct canvas *c, struct view *v, const struct image *m, struct rect r, bool moving) {
    // larger than the picture: clear edges from four times on
    struct box b = to_px(c, r);
    int w = b.x1 - b.x0, h = b.y1 - b.y0;
    if (w < 1 || h < 1) return;
    if (w >= m->w && h >= m->h) {
        if (w < m->w * 4) {
            draw_image(c, m, r, 0, 1);
            return;
        }
        struct coarse q = { *m, b };
        draw_call(c, r, coarse_draw, &q, sizeof(q), hash_bytes(m->px, (size_t)m->w * m->h * 4, 1));
        return;
    }
    if (moving && (v->of != m || v->w != w || v->h != h)) {
        draw_image(c, v->of == m && v->im ? v->im : m, r, 0, 1);
        return;
    }
    if (v->of != m || v->w != w || v->h != h || !v->im) {
        image_free(v->im);
        v->im = image_scaled(m, w, h);
        v->of = m;
        v->w = w;
        v->h = h;
    }
    if (v->im) blit(c, v->im->px, w, h, w, b.x0, b.y0, 255);
}

// ---- thumbnails: made in the background, the last ones are kept ---------------------------------
// st: 1 wanted, 2 ready, 3 failed
static struct th {
    char path[PATH_MAX];
    time_t m;
    struct image *volatile im;
    volatile int st;
    int used;
} *TH;

static int nth, tick;
static struct task thumbs;
enum { NTH = 160 };

static void thumb_work(struct task *t) {
    for (;;) {
        struct th *w = NULL;
        for (int i = 0; i < nth; i++)
            if (TH[i].st == 1) {
                w = &TH[i];
                break;
            }
        if (!w || t->stop) return;
        struct image *s = image_load_fit(w->path, 224, 168);
        w->im = s;
        __sync_synchronize();
        w->st = s ? 2 : 3;
        task_wake(t);
    }
}

void pix_thumb_tick(void) { tick++; }

struct image *pix_thumb(const char *p, time_t m, off_t size) {
    if (size > 24 << 20 || !ext_in(p, PIX_EXTS)) return NULL;
    if (!TH) TH = calloc(NTH, sizeof(*TH));
    for (int i = 0; i < nth; i++)
        if (TH[i].st && TH[i].m == m && !strcmp(TH[i].path, p)) {
            TH[i].used = tick;
            return TH[i].st == 2 ? TH[i].im : NULL;
        }
    struct th *t = NULL;
    if (nth < NTH) t = &TH[nth];
    else
        for (int i = 0; i < NTH; i++)
            if (TH[i].st > 1 && TH[i].used < tick - 2 && (!t || TH[i].used < t->used)) t = &TH[i];
    if (!t) return NULL;
    image_free(t->im);
    t->im = NULL;
    snprintf(t->path, PATH_MAX, "%s", p);
    t->m = m;
    t->used = tick;
    __sync_synchronize();
    t->st = 1;
    if (nth < NTH) nth++;
    if (!thumbs.state) {
        if (headless) thumb_work(&thumbs);
        else task_start(&thumbs, thumb_work, NULL, NULL);
    }
    return t->st == 2 ? t->im : NULL;
}

// ---- the clipboard holds text; a picture is a file that has been "copied" -----------------------
int pix_to_clip(const struct image *m) {
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/.cache/aura/clipboard", home_dir());
    mkdirs(p);
    strncat(p, "/Picture.png", sizeof(p) - strlen(p) - 1);
    if (pix_save(m, p, 95)) return -1;
    clipboard_set(sfmt(CLIP_FILES "copy\n%s", p), -1);
    return 0;
}

const char *clip_picture(void) {
    static char p[PATH_MAX];
    const char *s = clipboard_get();
    if (strncmp(s, CLIP_FILES, strlen(CLIP_FILES)) || !(s = strchr(s, '\n'))) return NULL;
    s++;
    int n = strcspn(s, "\n");
    if (n < 2 || n >= PATH_MAX) return NULL;
    memcpy(p, s, n);
    p[n] = 0;
    struct stat st;
    return ext_in(p, PIX_EXTS) && !stat(p, &st) ? p : NULL;
}
