// SPDX-License-Identifier: GPL-3.0-or-later
// The engine of Vectra Video Studio, see vid.h.
#include "vid.h"

struct vmedia *VM[VMEDIA];
int nvm;
const char *const VT_NAME[NVT] = { "Cut", "Crossfade", "Via black", "Via white", "Wipe", "Slide over", "Push", "Zoom",
    "Circle", "Blur" };
const char *const VA_NAME[NVA] = { "None", "Fade", "From below", "From above", "From the left", "From the right",
    "Grow", "Letter by letter" };

// ---- the files
// --------------------------------------------------------------------------------------------------------------------
int vid_media(const char *path, char *err, int en) {
    char p[PATH_MAX];
    if (!realpath(path, p)) return snprintf(err, en, "%s", strerror(errno)), -1;
    for (int i = 0; i < nvm; i++)
        if (!strcmp(VM[i]->path, p) && !VM[i]->gone) return i;
    if (nvm == VMEDIA) return snprintf(err, en, "A film can be made of at most %d files.", VMEDIA), -1;
    struct vmedia *m = calloc(1, sizeof(*m));
    struct film_info i = { 0 };
    bool pic = ext_in(p, PIX_EXTS), song = ext_in(p, "mp3 flac wav");
    if (pic && ext_in(p, "gif") && film_there() && film_info(p, &i) && i.video && i.secs > .15) pic = false;
    if (pic) {
        size_t n;
        const void *d = file_map(p, &n);
        bool ok = d && image_size(d, n, &m->w, &m->h);
        if (!ok && d) {  // kinds that do not say it in front
            struct image *q = image_decode_fit(d, n, 4096, 4096);
            if (q) m->w = q->w, m->h = q->h, ok = true;
            image_free(q);
        }
        if (d) file_unmap(d, n);
        if (!ok) return snprintf(err, en, "“%s” cannot be read as a picture.", base_name(p)), free(m), -1;
        m->kind = VM_PIC;
        snprintf(m->what, sizeof(m->what), "%d × %d", m->w, m->h);
    } else if (song) {
        struct track *t = track_open(p);
        if (!t) return snprintf(err, en, "“%s” cannot be played.", base_name(p)), free(m), -1;
        m->kind = VM_SOUND, m->sound = true, m->secs = track_secs(t);
        snprintf(m->what, sizeof(m->what), "%s", track_info(t));
        track_close(t);
    } else {
        char e[200] = "";
        if (!i.ok && !film_info(p, &i))
            return snprintf(err, en, "“%s”: %s", base_name(p),
                       !film_there() ? "The part of VectraOS that reads films is missing."
                           : *i.err  ? i.err
                                     : "The file cannot be read."),
                   free(m), -1;
        if (i.video) {
            struct film *f = film_open(p, NULL, e, sizeof(e));
            if (!f) return snprintf(err, en, "“%s”: %s", base_name(p), e), free(m), -1;
            film_close(f);
        }
        if (!i.video && !i.audio)
            return snprintf(err, en, "“%s” has neither pictures nor sound.", base_name(p)), free(m), -1;
        m->kind = i.video ? VM_FILM : VM_SOUND, m->w = i.w, m->h = i.h, m->secs = i.secs,
        m->fps = i.den ? (double)i.num / i.den : 25, m->sound = i.audio;
        if (m->secs <= 0) m->secs = m->kind == VM_FILM ? 10 : 60;  // some files do not say it
        snprintf(m->what, sizeof(m->what), "%s", i.what);
    }
    m->path = strdup(p);
    VM[nvm] = m;
    return nvm++;
}

static bool media_ok(int i, int kind) { return i >= 0 && i < nvm && VM[i]->kind == kind && !VM[i]->gone; }

// ---- the project
// ------------------------------------------------------------------------------------------------------------------
u32 vid_id(void) {
    static u32 n;
    return __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
}

struct vproj *vid_new(void) {
    struct vproj *p = calloc(1, sizeof(*p));
    *p = (struct vproj){ .ref = 1, .w = 1920, .h = 1080, .num = 30, .den = 1, .volume = 1 };
    return p;
}

struct vproj *vid_ref(struct vproj *p) {
    if (p) __atomic_add_fetch(&p->ref, 1, __ATOMIC_ACQ_REL);
    return p;
}

void vid_unref(struct vproj *p) {
    if (p && !__atomic_sub_fetch(&p->ref, 1, __ATOMIC_ACQ_REL)) free(p->c), free(p->it), free(p);
}

struct vproj *vid_clone(const struct vproj *p) {
    struct vproj *q = malloc(sizeof(*q));
    *q = *p, q->ref = 1;
    q->c = malloc((p->nc + 1) * sizeof(*p->c)), q->it = malloc((p->ni + 1) * sizeof(*p->it));
    if (p->nc) memcpy(q->c, p->c, p->nc * sizeof(*p->c));
    if (p->ni) memcpy(q->it, p->it, p->ni * sizeof(*p->it));
    return q;
}

struct vclip vid_clip(int media) {
    struct sdoc f;
    st_fresh(&f);
    struct vclip c = { .id = vid_id(),
        .kind = media < 0               ? VC_COLOR
            : VM[media]->kind == VM_PIC ? VC_PIC
                                        : VC_FILM,
        .src = media,
        .speed = 1,
        .volume = 1,
        .zoom = { 1, 1 },
        .tlen = 1,
        .look = f.l };
    c.out = c.kind == VC_FILM ? VM[media]->secs : 5;
    if (c.kind == VC_COLOR) c.col[0] = 0x1B2A49, c.col[1] = 0x0B1020;
    return c;
}

struct vclip *vid_put(struct vproj *p, int at, struct vclip c) {
    at = CLAMP(at, 0, p->nc);
    p->c = realloc(p->c, (p->nc + 1) * sizeof(*p->c));
    memmove(p->c + at + 1, p->c + at, (p->nc - at) * sizeof(*p->c));
    p->c[at] = c, p->nc++;
    return &p->c[at];
}

void vid_take(struct vproj *p, int i) { memmove(p->c + i, p->c + i + 1, (--p->nc - i) * sizeof(*p->c)); }

struct vitem *vid_add(struct vproj *p, struct vitem it) {
    p->it = realloc(p->it, (p->ni + 1) * sizeof(*p->it));
    p->it[p->ni] = it;
    return &p->it[p->ni++];
}

void vid_drop(struct vproj *p, int i) { memmove(p->it + i, p->it + i + 1, (--p->ni - i) * sizeof(*p->it)); }
double vid_len(const struct vclip *c) { return MAX((c->out - c->in) / c->speed, .02); }

double vid_trans(const struct vproj *p, int i) {
    if (i < 0 || i >= p->nc - 1 || !p->c[i].trans) return 0;
    return MIN((double)p->c[i].tlen, MIN(vid_len(&p->c[i]), vid_len(&p->c[i + 1])) * .49);
}

double vid_start(const struct vproj *p, int i) {
    double t = 0;
    for (int k = 0; k < i && k < p->nc; k++) t += vid_len(&p->c[k]) - vid_trans(p, k);
    return t;
}

double vid_end(const struct vproj *p) {
    double t = vid_start(p, p->nc);
    for (int i = 0; i < p->ni; i++) t = MAX(t, p->it[i].at + p->it[i].len);
    return t;
}

int vid_at(const struct vproj *p, double t) {
    double a = 0;
    for (int i = 0; i < p->nc; i++) {
        double b = a + vid_len(&p->c[i]) - vid_trans(p, i);
        if (t < b - 1e-6) return i;
        a = b;
    }
    return -1;
}

// ---- several cores for one picture
// ----------------------------------------------------------------------------------------------------
struct band {
    void (*fn)(void *arg, int y0, int y1);
    void *arg;
    int y0, y1;
};

static void *band_run(void *a) {
    struct band *b = a;
    b->fn(b->arg, b->y0, b->y1);
    return NULL;
}

static void bands(void (*fn)(void *, int, int), void *arg, int w, int h) {
    static int cores;
    if (!cores) cores = CLAMP((int)sysconf(_SC_NPROCESSORS_ONLN), 1, 4);
    int n = (long)w * h < 200000 ? 1 : cores;
    struct band b[4];
    pthread_t t[4];
    bool on[4] = { 0 };
    for (int i = 0; i < n; i++) b[i] = (struct band){ fn, arg, h * i / n, h * (i + 1) / n };
    for (int i = 1; i < n; i++) on[i] = !pthread_create(&t[i], NULL, band_run, &b[i]);
    band_run(&b[0]);
    for (int i = 1; i < n; i++)
        if (on[i]) pthread_join(t[i], NULL);
        else band_run(&b[i]);
}

// ---- pictures out of files
// ----------------------------------------------------------------------------------------------------------------
struct vread {
    int src, w, h;
    struct film *f;
    struct image *m;
    double at, len;
    u32 used;
    bool end;
};
struct vstill {
    int src, w, h;
    struct image *m;
    u32 used;
};
struct vlook {
    struct slook l;
    struct cube *c;
    u32 used;
};
struct vpool {
    struct vread r[4];
    struct vstill s[6];
    struct vlook k[4];
    u32 now;
};

struct vpool *vpool_new(void) { return calloc(1, sizeof(struct vpool)); }

static void read_close(struct vread *r) {
    film_close(r->f), image_free(r->m);
    *r = (struct vread){ 0 };
}

void vpool_rest(struct vpool *q) {
    for (int i = 0; i < LEN(q->r); i++) read_close(&q->r[i]);
    for (int i = 0; i < LEN(q->s); i++) image_free(q->s[i].m), q->s[i] = (struct vstill){ 0 };
    for (int i = 0; i < LEN(q->k); i++) free(q->k[i].c), q->k[i] = (struct vlook){ 0 };
}

void vpool_free(struct vpool *q) {
    if (q) vpool_rest(q);
    free(q);
}

static const struct image *film_at(struct vpool *q, int src, double t, int w, int h, bool rough) {
    struct vread *r = NULL;
    double cost = 1e9;
    t = CLAMP(t, 0, MAX(0, VM[src]->secs));
#define COVERS(r) \
    ((r)->m && (r)->w == w && (r)->h == h && t >= (r)->at - 1e-4 && (t < (r)->at + (r)->len - 1e-4 || (r)->end))
    for (int i = 0; i < LEN(q->r); i++) {
        struct vread *k = &q->r[i];
        if (!k->f || k->src != src || k->used == q->now) continue;
        double c = COVERS(k) ? 0 : t >= k->at && t < k->at + 2 ? .1 + t - k->at : 5;
        if (c < cost) cost = c, r = k;
    }
    if (!r) {
        for (int i = 0; i < LEN(q->r); i++)
            if (q->r[i].used != q->now && (!r || !q->r[i].f || (r->f && q->r[i].used < r->used))) r = &q->r[i];
        if (!r) return NULL;
        read_close(r);
        char err[200];
        if (!(r->f = film_open(VM[src]->path, NULL, err, sizeof(err)))) {
            if (access(VM[src]->path, R_OK)) VM[src]->gone = true;
            return NULL;
        }
        r->src = src, r->at = 0;
    }
    r->used = q->now;
    if (COVERS(r)) return r->m;
    bool same = r->w == w && r->h == h;
    if (rough) film_seek(r->f, t, 1);
    else film_seek(r->f, t, (!r->m && t < 2) || (same && t >= r->at) ? 2 : 0);
    struct image *m;
    double at, len;
    r->w = w, r->h = h, r->end = false;
    if (film_next(r->f, w, h, &m, &at, &len)) image_free(r->m), r->m = m, r->at = at, r->len = len;
    else {  // after the last picture that one stays; when there is none in this size yet, a little before it
        if (!same || !r->m) {
            for (double back = .2; back < 4 && t - back > -2; back *= 2) {
                film_seek(r->f, MAX(0, t - back), 1);
                bool got = false;
                while (film_next(r->f, w, h, &m, &at, &len))
                    image_free(r->m), r->m = m, r->at = at, r->len = len, got = true;
                if (got) break;
            }
        }
        r->end = true;
    }
    return r->m;
}

static const struct image *still_at(struct vpool *q, int src, int w, int h) {
    struct vstill *s = &q->s[0];
    for (int i = 0; i < LEN(q->s); i++) {
        struct vstill *k = &q->s[i];
        if (k->m && k->src == src && k->w >= w && k->h >= h && k->w <= w * 2 + 64) return k->used = q->now, k->m;
        if (k->used < s->used) s = k;
    }
    struct image *m = image_load_fit(VM[src]->path, w, h);
    if (!m) return VM[src]->gone = access(VM[src]->path, R_OK), NULL;
    image_free(s->m), *s = (struct vstill){ src, w, h, m, q->now };
    return m;
}

static void cube_band(void *a, int y0, int y1) {
    void **v = a;
    const struct image *m = v[1];
    struct image part = { .w = m->w, .h = y1 - y0, .px = m->px + (size_t)y0 * m->w };
    cube_run(v[0], &part);
}

static void looked(struct vpool *q, const struct slook *l, struct image *m, float k) {
    struct vlook *v = &q->k[0];
    for (int i = 0; i < LEN(q->k); i++) {
        if (q->k[i].used && !memcmp(&q->k[i].l, l, sizeof(*l))) {
            v = &q->k[i];
            break;
        }
        if (q->k[i].used < v->used) v = &q->k[i];
    }
    if (!v->used || memcmp(&v->l, l, sizeof(*l))) free(v->c), v->l = *l, v->c = cube_make(l);
    v->used = q->now;
    struct where a = { 0, 0, m->w, m->h, k };
    fx_early(l, m, &a);
    if (v->c) bands(cube_band, (void *[]){ v->c, m }, m->w, m->h);
    fx_run(l, m, &a);
}

struct placed {
    struct image *o;
    const struct image *m;
    float x, y, w, h;
    u32 back;
    bool keep;  // what is around it stays
};

static void place_band(void *a, int y0, int y1) {
    const struct placed *p = a;
    const struct image *m = p->m;
    int W = p->o->w, x0 = CLAMP((int)ceilf(p->x - .5f), 0, W), x1 = CLAMP((int)ceilf(p->x + p->w - .5f), 0, W);
    float kx = m->w / p->w, ky = m->h / p->h;
    bool same = fabsf(p->w - m->w) < .51f && fabsf(p->h - m->h) < .51f && fabsf(p->x - roundf(p->x)) < .02f &&
        fabsf(p->y - roundf(p->y)) < .02f;
    for (int y = y0; y < y1; y++) {
        u32 *o = p->o->px + (size_t)y * W;
        float v = (y + .5f - p->y) * ky - .5f;
        bool in = y + .5f >= p->y && y + .5f < p->y + p->h && x1 > x0;
        if (!p->keep) {
            int l = in ? x0 : W;
            for (int x = 0; x < l; x++) o[x] = p->back;
            for (int x = in ? x1 : W; x < W; x++) o[x] = p->back;
        }
        if (!in) continue;
        if (same) {
            int sy = CLAMP(y - (int)roundf(p->y), 0, m->h - 1), sx = x0 - (int)roundf(p->x),
                n = MIN(x1 - x0, m->w - sx);
            memcpy(o + x0, m->px + (size_t)sy * m->w + sx, (size_t)n * 4);
            for (int x = x0 + n; x < x1; x++) o[x] = o[x0 + n - 1];
            continue;
        }
        int j = floorf(v), fy = (v - j) * 256, j1 = CLAMP(j + 1, 0, m->h - 1);
        j = CLAMP(j, 0, m->h - 1);
        const u32 *A = m->px + (size_t)j * m->w, *B = m->px + (size_t)j1 * m->w;
        long u = lrintf(((x0 + .5f - p->x) * kx - .5f) * 65536), du = lrintf(kx * 65536);
        for (int x = x0; x < x1; x++, u += du) {
            int i = u >> 16, fx = u >> 8 & 255, i1 = CLAMP(i + 1, 0, m->w - 1);
            i = CLAMP(i, 0, m->w - 1);
            u32 a0 = A[i], b0 = A[i1], c0 = B[i], d0 = B[i1];
            u32 rb = ((a0 & 0xFF00FF) * (256 - fx) + (b0 & 0xFF00FF) * fx) >> 8 & 0xFF00FF,
                ag = ((a0 >> 8 & 0xFF00FF) * (256 - fx) + (b0 >> 8 & 0xFF00FF) * fx) >> 8 & 0xFF00FF;
            u32 rb2 = ((c0 & 0xFF00FF) * (256 - fx) + (d0 & 0xFF00FF) * fx) >> 8 & 0xFF00FF,
                ag2 = ((c0 >> 8 & 0xFF00FF) * (256 - fx) + (d0 >> 8 & 0xFF00FF) * fx) >> 8 & 0xFF00FF;
            o[x] = ((rb * (256 - fy) + rb2 * fy) >> 8 & 0xFF00FF) | ((ag * (256 - fy) + ag2 * fy) & 0xFF00FF00);
        }
    }
}

static void place(struct image *o, const struct image *m, float x, float y, float w, float h, u32 back) {
    struct placed p = { o, m, x, y, w, h, back, false };
    bands(place_band, &p, o->w, o->h);
}

static float eased(float k) { return k * k * (3 - 2 * k); }
static bool plain(const struct slook *l) {
    struct sdoc f;
    st_fresh(&f);
    return st_same_look(&f.l, l);
}

static void paint_clip(const struct vclip *c, struct vpool *q, double lt, struct image *o, u32 back, bool rough) {
    int W = o->w, H = o->h;
    if (c->kind == VC_COLOR) {
        for (int y = 0; y < H; y++) {
            u32 p = mix(0xFF000000 | c->col[0], 0xFF000000 | c->col[1], (y + .5f) / H), *r = o->px + (size_t)y * W;
            for (int x = 0; x < W; x++) r[x] = p;
        }
        return;
    }
    const struct vmedia *v = VM[c->src];
    float e = eased(clampf(lt / vid_len(c), 0, 1)), z = c->zoom[0] + (c->zoom[1] - c->zoom[0]) * e,
          px = c->cx[0] + (c->cx[1] - c->cx[0]) * e, py = c->cy[0] + (c->cy[1] - c->cy[0]) * e;
    int sw = MAX(1, c->turn & 1 ? v->h : v->w), sh = MAX(1, c->turn & 1 ? v->w : v->h);
    float kw = (float)W / sw, kh = (float)H / sh, k = c->fill ? MAX(kw, kh) : MIN(kw, kh),
          big = MAX(c->zoom[0], c->zoom[1]);
    if (big > z * 2) big = z * 2;  // only when it moves a lot; then the size changes
    if (c->zoom[0] != c->zoom[1]) big = MIN(MAX(c->zoom[0], c->zoom[1]), 2);
    int rw = MAX(1, (int)lrintf(sw * k * big)), rh = MAX(1, (int)lrintf(sh * k * big));
    double at = c->in + lt * c->speed;
    if (c->turn & 1) {
        int t = rw;
        rw = rh, rh = t;
    }
    const struct image *m =
        c->kind == VC_PIC ? still_at(q, c->src, rw, rh) : film_at(q, c->src, MIN(at, c->out - .001), rw, rh, rough);
    if (!m) {
        for (size_t i = 0; i < (size_t)W * H; i++) o->px[i] = back;
        return;
    }
    struct image *own = NULL;
    if (!plain(&c->look) && (own = image_new(m->w, m->h))) {
        memcpy(own->px, m->px, (size_t)m->w * m->h * 4);
        looked(q, &c->look, own, (float)m->w / MAX(1, v->w));
        m = own;
    }
    if (c->turn || c->fx || c->fy) {
        static const int HOW[] = { 1, 6, 3, 8 };
        for (int i = 0; i < 3; i++) {
            if (i ? !(i == 1 ? c->fx : c->fy) : !c->turn) continue;
            struct image *t = image_turn(m, i ? i == 1 ? 2 : 4 : HOW[c->turn & 3]);
            image_free(own), own = t;
            if (!t) return;
            m = t;
        }
    }
    float dw = sw * k * z, dh = sh * k * z;
    float x = (W - dw) / 2, y = (H - dh) / 2;
    if (dw > W) x *= 1 + px;
    if (dh > H) y *= 1 + py;
    if (z == 1) dw = roundf(dw), dh = roundf(dh), x = roundf(x), y = roundf(y);
    if (c->kind == VC_PIC)  // parts one can look through
        for (size_t i = 0, n = MIN(64, (size_t)m->w * m->h); i < n; i++)
            if (m->px[i * ((size_t)m->w * m->h / n)] >> 24 < 255) {
                if (!own && (own = image_new(m->w, m->h))) memcpy(own->px, m->px, (size_t)m->w * m->h * 4), m = own;
                for (size_t j = 0; own && j < (size_t)m->w * m->h; j++) own->px[j] = over(back, own->px[j]);
                break;
            }
    place(o, m, x, y, dw, dh, back);
    image_free(own);
}

// ---- from one clip to the next
// --------------------------------------------------------------------------------------------------------------
struct mixing {
    int kind;
    float k;
    struct image *a;
    const struct image *b;
};

static inline u32 between(u32 a, u32 b, u32 t) {  // t 0..256
    return (((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF) |
        (((a >> 8 & 0xFF00FF) * (256 - t) + (b >> 8 & 0xFF00FF) * t) & 0xFF00FF00);
}

static void mix_band(void *arg, int y0, int y1) {
    const struct mixing *x = arg;
    int W = x->a->w, H = x->a->h;
    float k = x->k, e = eased(k), full = hypotf(W, H) / 2, soft = MAX(W, H) * .03f;
    for (int y = y0; y < y1; y++) {
        u32 *a = x->a->px + (size_t)y * W;
        const u32 *b = x->b ? x->b->px + (size_t)y * W : NULL;
        switch (x->kind) {
        case VT_FADE:
        case VT_ZOOM:
        case VT_BLUR: {
            u32 t = lrintf(k * 256);
            for (int i = 0; i < W; i++) a[i] = between(a[i], b[i], t);
            break;
        }
        case VT_BLACK:
        case VT_WHITE: {  // k: how much is left of the picture
            u32 c = x->kind == VT_BLACK ? 0xFF000000 : 0xFFFFFFFF, t = lrintf(k * 256);
            for (int i = 0; i < W; i++) a[i] = between(c, a[i], t);
            break;
        }
        case VT_WIPE: {
            float at = k * (W + 2 * soft) - soft;
            for (int i = 0; i < W; i++) a[i] = between(a[i], b[i], clampf((at - i) / soft * .5f + .5f, 0, 1) * 256);
            break;
        }
        case VT_CIRCLE: {
            float r = k * (full + 2 * soft) - soft, dy = y - H / 2.f;
            for (int i = 0; i < W; i++)
                a[i] = between(a[i], b[i], clampf((r - hypotf(i - W / 2.f, dy)) / soft * .5f + .5f, 0, 1) * 256);
            break;
        }
        case VT_SLIDE:
        case VT_PUSH: {
            int at = CLAMP(W - (int)lrintf(e * W), 0, W);
            if (x->kind == VT_PUSH && at < W) memmove(a, a + (W - at), (size_t)at * 4);
            if (x->kind == VT_SLIDE)  // a shadow at its edge
                for (int i = 1, n = W / 40; i <= n && at - i >= 0 && at < W; i++)
                    a[at - i] = between(a[at - i], 0xFF000000, 96 - 96 * i / n);
            memcpy(a + at, b, (size_t)(W - at) * 4);
            break;
        }
        }
    }
}

static void blend(int kind, float k, struct image *a, const struct image *b) {
    struct mixing m = { kind, k, a, b };
    bands(mix_band, &m, a->w, a->h);
}

static void base_picture(const struct vproj *p, struct vpool *q, double t, struct image *o, bool rough) {
    u32 back = 0xFF000000 | p->back;
    int i = vid_at(p, t), j = -1;
    double a = 0, len = 0;
    if (i >= 0) {
        a = vid_start(p, i);
        // the clip before may still be going
        if (i > 0 && t < a + vid_trans(p, i - 1)) j = i, i--, len = vid_trans(p, i), a = vid_start(p, i);
        else if (vid_trans(p, i) && t >= a + vid_len(&p->c[i]) - vid_trans(p, i)) j = i + 1, len = vid_trans(p, i);
    } else if (p->nc && vid_start(p, p->nc) >= t - 1e-6) i = p->nc - 1, a = vid_start(p, i);  // the very end
    if (i < 0) {
        for (size_t n = 0; n < (size_t)o->w * o->h; n++) o->px[n] = back;
        return;
    }
    const struct vclip *A = &p->c[i];
    if (j < 0) return paint_clip(A, q, t - a, o, back, rough);
    const struct vclip *B = &p->c[j];
    double b = vid_start(p, j);
    float k = clampf((t - b) / len, 0, 1);
    if (A->trans == VT_BLACK || A->trans == VT_WHITE) {
        if (k < .5f) paint_clip(A, q, t - a, o, back, rough), blend(A->trans, 1 - 2 * k, o, NULL);
        else paint_clip(B, q, t - b, o, back, rough), blend(A->trans, 2 * k - 1, o, NULL);
        return;
    }
    struct image *m = image_new(o->w, o->h);
    if (!m) return paint_clip(A, q, t - a, o, back, rough);
    paint_clip(A, q, t - a, o, back, rough), paint_clip(B, q, t - b, m, back, rough);
    if (A->trans == VT_ZOOM) {
        float z = 1 + eased(k) * 1.4f;
        struct image *g = image_new(o->w, o->h);
        if (g)
            place(g, o, o->w * (1 - z) / 2, o->h * (1 - z) / 2, o->w * z, o->h * z, back),
                memcpy(o->px, g->px, (size_t)o->w * o->h * 4);
        image_free(g);
    } else if (A->trans == VT_BLUR) {
        float r = MAX(o->w, o->h) * .03f * sinf(k * 3.14159f);
        if (r >= 1) image_blur(o, r), image_blur(m, r);
        for (size_t n = 0; r >= 1 && n < (size_t)o->w * o->h; n++) o->px[n] |= 0xFF000000, m->px[n] |= 0xFF000000;
        k = eased(clampf(k * 2 - .5f, 0, 1));
    }
    blend(A->trans, k, o, m);
    image_free(m);
}

// ---- what lies over it
// --------------------------------------------------------------------------------------------------------------------------
enum { UNITS = 1000 };  // the height of every film, for titles

static void wrapped(const struct vitem *it, float most, char *o, int size) {  // long lines get a break between words
    int n = 0;
    for (const char *s = it->text; *s && n < size - 2;) {
        int l = strcspn(s, "\n");
        while (l > 0 && n < size - 2) {
            int f = text_wn(it->font, it->size, s, l) <= most ? l : MAX(text_fit(it->font, it->size, s, l, most), 1),
                k = f;
            if (f < l) {
                while (k > 0 && s[k] != ' ') k--;
                if (!k)
                    for (k = f; k < l && (s[k] & 0xC0) == 0x80;) k++;
            }
            k = MIN(k, size - 2 - n), memcpy(o + n, s, k), n += k, s += k, l -= k;
            if (l > 0) {
                o[n++] = '\n';
                if (*s == ' ') s++, l--;
            }
        }
        if (*s == '\n' && n < size - 1) o[n++] = *s++;
    }
    o[n] = 0;
}

static void text_size(const struct vitem *it, const char *s, float *w, float *h) {
    *w = *h = 0;
    for (;;) {
        int n = strcspn(s, "\n");
        *w = MAX(*w, text_wn(it->font, it->size, s, n)), *h += line_h(it->font, it->size);
        if (!s[n]) break;
        s += n + 1;
    }
}

void vid_title_box(const struct vproj *p, const struct vitem *it, float *w, float *h) {
    float W = (float)UNITS * p->w / p->h;
    if (it->kind != VI_TITLE) {
        const struct vmedia *v = it->src >= 0 ? VM[it->src] : NULL;
        *w = it->w, *h = v && v->w ? it->w * W * v->h / v->w / UNITS : it->w;
        return;
    }
    char t[VTEXT * 2];
    wrapped(it, W * .94f, t, sizeof(t));
    text_size(it, t, w, h);
    *w /= W, *h /= UNITS;
}

static void paint_item(
    const struct vproj *p, const struct vitem *it, struct vpool *q, double t, struct image *o, bool rough) {
    double lt = t - it->at;
    float s = (float)o->h / UNITS, W = o->w / s, al = it->alpha, dx = 0, dy = 0, z = 1, typed = 1;
    if (it->kind == VI_SOUND || lt < 0 || lt >= it->len || al <= 0) return;
    for (int e = 0; e < 2; e++) {
        int how = e ? it->go : it->come;
        float d = e ? it->go_s : it->come_s, k = d > 0 ? (e ? it->len - lt : lt) / d : 1;
        if (!how || k >= 1) continue;
        float g = 1 - (1 - k) * (1 - k) * (1 - k), f = 1 - g;
        if (how == VA_TYPE) typed = MIN(typed, k);
        else al *= MIN(k * 1.6f, 1);
        if (how == VA_UP) dy += f * UNITS * .16f;
        if (how == VA_DOWN) dy -= f * UNITS * .16f;
        if (how == VA_LEFT) dx -= f * W * .25f;
        if (how == VA_RIGHT) dx += f * W * .25f;
        if (how == VA_GROW) z *= .5f + .5f * g;
    }
    struct canvas c = image_canvas(o, s);
    float cx = it->x * W + dx, cy = it->y * UNITS + dy;
    if (it->kind == VI_TITLE) {
        char b[VTEXT * 2];
        wrapped(it, W * .94f, b, sizeof(b));
        float w, h;
        text_size(it, b, &w, &h);
        if (it->roll) cy = UNITS + h / 2 - (UNITS + h) * lt / it->len;
        if (typed < 1) {  // the box stays as large as it will be
            int all = 0, n = 0;
            u32 cp;
            for (const char *r = b; *r; r += utf8_get(r, &cp)) all++;
            const char *r = b;
            for (int show = all * typed; n < show && *r; n++) r += utf8_get(r, &cp);
            b[r - b] = 0;
        }
        struct sobj g = { .kind = SO_TEXT,
            .w = w * z,
            .h = h * z,
            .x = cx - w * z / 2,
            .y = cy - h * z / 2,
            .turn = it->turn,
            .col = it->col,
            .fill = it->back,
            .size = it->size * z,
            .alpha = al,
            .font = it->font,
            .align = it->align,
            .shadow = it->shadow,
            .edge = it->edge,
            .edge_c = it->edge_c,
            .text = b };
        st_draw(&c, &g);
        return;
    }
    const struct vmedia *v = VM[it->src];
    if (!v->w || v->gone) return;
    float w = it->w * W, h = w * v->h / v->w;
    int pw = MAX(1, (int)lrintf(w * s)), ph = MAX(1, (int)lrintf(h * s));
    const struct image *m =
        it->kind == VI_PIC ? still_at(q, it->src, pw, ph) : film_at(q, it->src, it->in + lt * it->speed, pw, ph, rough);
    if (!m) return;
    w *= z, h *= z;
    struct rect r = R(cx - w / 2, cy - h / 2, w, h);
    struct turn tn;
    struct canvas k = it->turn ? turned(&c, &tn, r, it->turn, false, false) : c;
    if (it->shadow) shadow(&k, r, it->round ? MIN(w, h) * .08f : 0, 26, 6, alpha(0xFF000000, .5f * al));
    draw_image(&k, m, r, it->round ? MIN(w, h) * .08f : 0, al);
}

struct image *vid_frame(const struct vproj *p, struct vpool *q, double t, int w, int h, bool rough) {
    struct image *o = image_new(w, h);
    if (!o) return NULL;
    q->now++;
    base_picture(p, q, t, o, rough);
    for (int i = 0; i < p->ni; i++) paint_item(p, &p->it[i], q, t, o, rough);
    double end = vid_end(p);
    float k = 1;
    if (p->fade_in > 0) k = MIN(k, t / p->fade_in);
    if (p->fade_out > 0) k = MIN(k, (end - t) / p->fade_out);
    if (k < 1) blend(VT_BLACK, MAX(k, 0), o, NULL);
    for (int i = 0; i < LEN(q->r); i++)  // a second film is only needed for a short time
        if (q->r[i].f && q->now - q->r[i].used > 40) read_close(&q->r[i]);
    return o;
}

struct image *vid_clip_picture(const struct vclip *c, struct vpool *q, double part, int w, int h) {
    struct image *o = image_new(w, h);
    q->now++;
    if (o) paint_clip(c, q, part * vid_len(c), o, 0xFF000000, true);
    return o;
}

struct image *vm_picture(int media, double t, int w, int h) {  // the file is opened only once for many of them
    static struct vpool *q;
    if (media < 0) {
        if (q) vpool_free(q), q = NULL;
        return NULL;
    }
    if (!q) q = vpool_new();
    struct vclip c = vid_clip(media);
    c.fill = true, c.in = t, c.out = t + 1;
    q->now++;
    struct image *o = image_new(w, h);
    if (o) paint_clip(&c, q, 0, o, 0xFF202228, true);
    return o;
}

// ---- sound
// ------------------------------------------------------------------------------------------------------------------------------------------
struct source {
    struct track *t;
    struct fsound *f;
};
struct voice {
    u32 id, used;
    int src;
    struct source s;
    struct stretch st;
    float *fifo;
    int have, cap;
    double next;
    bool end;
};
struct vsound {
    struct voice v[12];
    u32 now;
    double t;
};
struct part_ {
    u32 id;
    int src;
    double a, len, in;
    float speed, volume, fi, fo, ti, to;  // fades, and the changes from and to other clips
};

static bool source_open(struct source *s, int src) {
    char err[200];
    *s = (struct source){ 0 };
    if (ext_in(VM[src]->path, "mp3 flac wav")) s->t = track_open(VM[src]->path);
    else s->f = fsound_open(VM[src]->path, NULL, err, sizeof(err));
    return s->t || s->f;
}

static int source_read(struct source *s, float *o, int n) {
    if (s->t) return track_read(s->t, o, n);
    if (!s->f) return 0;
    i16 b[2048 * 2];
    int k = fsound_read(s->f, b, MIN(n, 2048));
    for (int i = 0; i < k * 2; i++) o[i] = b[i] / 32768.f;
    return k;
}

static void source_seek(struct source *s, double t) {
    if (s->t) track_seek(s->t, t);
    if (s->f) fsound_seek(s->f, t);
}

static void source_close(struct source *s) {
    if (s->t) track_close(s->t);
    fsound_close(s->f), *s = (struct source){ 0 };
}

struct vsound *vsound_new(void) { return calloc(1, sizeof(struct vsound)); }

static void voice_close(struct voice *v) {
    source_close(&v->s), free(v->fifo), free(v->st.in);
    *v = (struct voice){ 0 };
}

void vsound_free(struct vsound *s) {
    for (int i = 0; s && i < LEN(s->v); i++) voice_close(&s->v[i]);
    free(s);
}

static void sing_part(struct vsound *s, const struct part_ *p, double t, float *out, int n) {
    double end = t + (double)n / RATE;
    if (p->a >= end || p->a + p->len <= t || p->volume <= 0) return;
    int i0 = CLAMP((int)lrint((p->a - t) * RATE), 0, n), i1 = CLAMP((int)lrint((p->a + p->len - t) * RATE), 0, n),
        need = i1 - i0;
    if (need <= 0) return;
    double t0 = t + (double)i0 / RATE;
    struct voice *v = NULL, *old = &s->v[0];
    for (int i = 0; i < LEN(s->v); i++) {
        if (s->v[i].id == p->id && s->v[i].src == p->src) v = &s->v[i];
        if (s->v[i].used < old->used) old = &s->v[i];
    }
    if (!v) {
        v = old, voice_close(v);
        v->id = p->id, v->src = p->src, v->next = -1;
        if (!source_open(&v->s, p->src)) v->end = true;
    }
    v->used = s->now;
    if (fabs(v->next - t0) > .003)
        source_seek(&v->s, p->in + (t0 - p->a) * p->speed), stretch_reset(&v->st), v->have = 0,
                                                                                   v->end = !v->s.t && !v->s.f;
    while (v->have < need && !v->end) {
        if (v->cap < v->have + 20000) v->fifo = realloc(v->fifo, (size_t)(v->cap = v->have + 24000) * 8);
        if (p->speed == 1) {
            int k = source_read(&v->s, v->fifo + v->have * 2, MIN(2048, need - v->have));
            v->have += k;
            if (!k) v->end = true;
        } else {
            float in[1024 * 2];
            int k = source_read(&v->s, in, 1024);
            if (!k) v->end = true;
            else v->have += stretch_run(&v->st, in, k, p->speed, v->fifo + v->have * 2, v->cap - v->have);
        }
    }
    int k = MIN(need, v->have);
    for (int i = 0; i < k; i += 64) {
        float g[2];
        int m = MIN(64, k - i);
        for (int e = 0; e < 2; e++) {
            double x = t0 + (double)(i + e * m) / RATE - p->a, y = p->len - x;
            float q = p->volume;
            if (p->fi > 0) q *= clampf(x / p->fi, 0, 1);
            if (p->fo > 0) q *= clampf(y / p->fo, 0, 1);
            if (p->ti > 0) q *= sqrtf(clampf(x / p->ti, 0, 1));
            if (p->to > 0) q *= sqrtf(clampf(y / p->to, 0, 1));
            g[e] = q;
        }
        for (int j = 0; j < m; j++) {
            float q = g[0] + (g[1] - g[0]) * j / m;
            out[(i0 + i + j) * 2] += v->fifo[(i + j) * 2] * q,
                out[(i0 + i + j) * 2 + 1] += v->fifo[(i + j) * 2 + 1] * q;
        }
    }
    v->have -= k;
    if (v->have) memmove(v->fifo, v->fifo + k * 2, (size_t)v->have * 8);
    v->next = t0 + (double)need / RATE;
}

void vid_mix(const struct vproj *p, struct vsound *s, double t, float *out, int n) {
    memset(out, 0, (size_t)n * 8);
    s->now++;
    double a = 0;
    for (int i = 0; i < p->nc; i++) {
        const struct vclip *c = &p->c[i];
        double len = vid_len(c), to = vid_trans(p, i);
        if (c->kind == VC_FILM && !c->mute && VM[c->src]->sound)
            sing_part(s,
                &(struct part_){ c->id, c->src, a, len, c->in, c->speed, c->volume, c->fade_in, c->fade_out,
                    vid_trans(p, i - 1), to },
                t, out, n);
        a += len - to;
    }
    for (int i = 0; i < p->ni; i++) {
        const struct vitem *it = &p->it[i];
        if ((it->kind == VI_SOUND || it->kind == VI_FILM) && !it->mute && VM[it->src]->sound)
            sing_part(s,
                &(struct part_){
                    it->id, it->src, it->at, it->len, it->in, it->speed, it->volume, it->fade_in, it->fade_out, 0, 0 },
                t, out, n);
    }
    double end = vid_end(p);
    for (int i = 0; i < n; i++) {
        float g = p->volume;
        if (p->fade_in > 0) g *= clampf((t + (double)i / RATE) / p->fade_in, 0, 1);
        if (p->fade_out > 0) g *= clampf((end - t - (double)i / RATE) / p->fade_out, 0, 1);
        out[i * 2] *= g, out[i * 2 + 1] *= g;
    }
    for (int i = 0; i < LEN(s->v); i++)
        if (s->v[i].used && s->now - s->v[i].used > 200) voice_close(&s->v[i]);
}

void vm_listen(int media, volatile bool *stop) {
    struct vmedia *m = VM[media];
    struct source s;
    if (!m->sound || m->waved || !source_open(&s, media)) {
        m->waved = true;
        return;
    }
    int most = CLAMP(m->secs + 2, 1, 4 * 3600) * WAVE, step = RATE / WAVE, n = 0, k = 0;
    if (!m->wave) m->wave = calloc(most, 1);
    float b[2048 * 2], top = 0;
    for (int got; !*stop && n < most && (got = source_read(&s, b, 2048)) > 0;)
        for (int i = 0; i < got && n < most; i++) {
            top = MAX(top, MAX(fabsf(b[i * 2]), fabsf(b[i * 2 + 1])));
            if (++k == step) m->wave[n++] = sqrtf(MIN(top, 1)) * 255, m->nwave = n, k = 0, top = 0;
        }
    if (!*stop) m->waved = true;
    source_close(&s);
}

// ---- the finished film
// ----------------------------------------------------------------------------------------------------------------------------------
int vid_write(
    const struct vproj *p, const struct vhow *how, volatile float *part, volatile bool *stop, char *err, int en) {
    struct film_out o = { .quality = how->quality, .sound = how->sound, .threads = 3, .kbit = 192 };
    snprintf(o.path, sizeof(o.path), "%s", how->path), snprintf(o.kind, sizeof(o.kind), "%s", how->kind);
    bool only = !strcmp(o.kind, "m4a") || !strcmp(o.kind, "wav") || !strcmp(o.kind, "flac"),
         gif = !strcmp(o.kind, "gif");
    o.num = how->num ? how->num : p->num, o.den = how->num ? how->den : p->den;
    if (gif && o.num > 50 * o.den) o.num = 50, o.den = 1;
    double from = MAX(how->from, 0), end = vid_end(p), to = how->to > 0 ? MIN(how->to, end) : end;
    if (to - from < .01) return snprintf(err, en, "There is nothing in it yet."), -1;
    if (!only) {
        o.w = how->w ? how->w : p->w, o.h = how->h ? how->h : p->h;
        if (!gif) o.w = MAX(16, (o.w + 1) & ~1), o.h = MAX(16, (o.h + 1) & ~1);
    }
    if (gif) o.sound = 0;
    if (only) o.sound = 1;
    struct filmout *f = filmout_open(&o, err, en);
    if (!f) return -1;
    struct vpool *q = vpool_new();
    struct vsound *s = vsound_new();
    static __thread float mixd[8192 * 2];
    static __thread i16 pcm[8192 * 2];
    long all = MAX(1, (long)ceil((to - from) * o.num / o.den - 1e-6)), done = 0, sound = lrint((to - from) * RATE);
    int r = 0;
    for (long n = 0; !r && (only ? done < sound : n < all) && !(stop && *stop); n++) {
        if (!only) {
            struct image *m = vid_frame(p, q, from + (double)n * o.den / o.num, o.w, o.h, false);
            r = m ? filmout_picture(f, m) : -1;
            image_free(m);
        }
        long until = only ? done + 8192 : n == all - 1 ? sound : (long)((double)(n + 1) * o.den / o.num * RATE);
        while (o.sound && !r && done < MIN(until, sound)) {
            int k = MIN(8192, MIN(until, sound) - done);
            vid_mix(p, s, from + (double)done / RATE, mixd, k);
            for (int i = 0; i < k * 2; i++) pcm[i] = clampf(mixd[i], -1, 1) * 32767;
            r = filmout_sound(f, pcm, k), done += k;
        }
        if (part) *part = only ? (float)done / sound : (float)(n + 1) / all;
    }
    vpool_free(q), vsound_free(s), draw_done();
    bool stopped = stop && *stop;
    int e = filmout_close(f, !stopped && !r, err, en);
    if (stopped) return snprintf(err, en, "Stopped."), -1;
    return e;
}

// ---- project files
// ------------------------------------------------------------------------------------------------------------------------------------------
int vid_save(const struct vproj *p, const char *path) {
    char *b = NULL;
    size_t n;
    FILE *f = open_memstream(&b, &n);
    fprintf(f, "vectra-video 1\nfilm %d %d %d %d %06x %g %g %g\n", p->w, p->h, p->num, p->den, p->back & 0xFFFFFF,
        p->volume, p->fade_in, p->fade_out);
    int num[VMEDIA], k = 0;
    for (int i = 0; i < nvm; i++) {
        bool used = false;
        for (int c = 0; c < p->nc; c++) used |= p->c[c].kind != VC_COLOR && p->c[c].src == i;
        for (int c = 0; c < p->ni; c++) used |= p->it[c].kind != VI_TITLE && p->it[c].src == i;
        num[i] = used ? k++ : -1;
        if (used) fprintf(f, "file %s\n", VM[i]->path);
    }
    for (int i = 0; i < p->nc; i++) {
        const struct vclip *c = &p->c[i];
        fprintf(f, "clip %d %d %.6f %.6f %g %g %g %g %d %d %d %d %d %g %g %g %g %g %g %d %g %06x %06x\n", c->kind,
            c->kind == VC_COLOR ? -1 : num[c->src], c->in, c->out, c->speed, c->volume, c->fade_in, c->fade_out,
            c->mute, c->fx, c->fy, c->fill, c->turn, c->zoom[0], c->zoom[1], c->cx[0], c->cx[1], c->cy[0], c->cy[1],
            c->trans, c->tlen, c->col[0] & 0xFFFFFF, c->col[1] & 0xFFFFFF);
        if (plain(&c->look)) continue;
        fprintf(f, "look %d ", (int)sizeof(c->look));
        for (size_t j = 0; j < sizeof(c->look); j++) fprintf(f, "%02x", ((const u8 *)&c->look)[j]);
        fputc('\n', f);
    }
    for (int i = 0; i < p->ni; i++) {
        const struct vitem *t = &p->it[i];
        fprintf(f,
            "item %d %d %.6f %.6f %.6f %g %g %g %g %d %d %d %g %06x %08x %06x %d %d %d %d %g %g %g %g %g %d %d %g %g\n",
            t->kind, t->kind == VI_TITLE ? -1 : num[t->src], t->at, t->len, t->in, t->volume, t->fade_in, t->fade_out,
            t->speed, t->mute, t->font, t->align, t->size, t->col & 0xFFFFFF, t->back, t->edge_c & 0xFFFFFF, t->edge,
            t->shadow, t->round, t->roll, t->x, t->y, t->w, t->alpha, t->turn, t->come, t->go, t->come_s, t->go_s);
        if (t->kind != VI_TITLE) continue;
        fputs("text ", f);
        for (const char *s = t->text; *s; s++)
            if (*s == '\n') fputs("\\n", f);
            else if (*s == '\\') fputs("\\\\", f);
            else fputc(*s, f);
        fputc('\n', f);
    }
    fclose(f);
    int r = write_file(path, b, n);
    free(b);
    return r;
}

static bool look_ok(const struct slook *l) {  // from a file that somebody may have changed
    const float *f = &l->expo;
    for (int k = 0; k < 10; k++)
        if (!(f[k] >= -2 && f[k] <= 2)) return false;
    for (int i = 0; i < HUES * 3; i++)
        if (!(l->mix[0][i] >= -2 && l->mix[0][i] <= 2)) return false;
    for (int k = 0; k < 4; k++) {
        if (l->curve[k].n < 0 || l->curve[k].n > CPTS || !(l->tone[k] >= -2 && l->tone[k] <= 2)) return false;
        for (int i = 0; i < CPTS; i++)
            if (!(fabsf(l->curve[k].x[i]) <= 2 && fabsf(l->curve[k].y[i]) <= 2)) return false;
    }
    const float g[] = { l->fade, l->amount, l->clarity, l->haze, l->sharp, l->noise, l->vignette, l->grain, l->fx_a,
        l->fx_b, l->blur_a, l->bx, l->by, l->bw, l->bturn / 360, l->glow, l->key_a, l->key_soft };
    for (int i = 0; i < LEN(g); i++)
        if (!(g[i] >= -2 && g[i] <= 2)) return false;
    return l->preset >= 0 && l->preset < ST_PRESETS && l->fx >= 0 && l->fx < NFXS && l->blur >= 0 && l->blur < NSB;
}

struct vproj *vid_load(const char *path, char *err, int en, int *lost) {
    size_t n;
    char *b = read_file(path, &n), dir[PATH_MAX];
    if (!b) return snprintf(err, en, "%s", strerror(errno)), NULL;
    if (strncmp(b, "vectra-video 1\n", 15))
        return snprintf(err, en, "This is no project of Vectra Video Studio."), free(b), NULL;
    snprintf(dir, sizeof(dir), "%.*s", (int)MAX(1, base_name(path) - path - 1), path);
    struct vproj *p = vid_new();
    int num[VMEDIA], k = 0;
    struct vclip *lc = NULL;
    struct vitem *li = NULL;
    *lost = 0;
    for (char *s = b, *e; s && *s; s = e) {
        e = strchr(s, '\n');
        if (e) *e++ = 0;
        int i[12];
        double d[3];
        float f[12];
        u32 c[3];
        if (sscanf(s, "film %d %d %d %d %x %g %g %g", &i[0], &i[1], &i[2], &i[3], &c[0], &f[0], &f[1], &f[2]) == 8) {
            p->w = CLAMP(i[0], 16, 7680) & ~1, p->h = CLAMP(i[1], 16, 7680) & ~1, p->num = CLAMP(i[2], 1, 120000),
            p->den = CLAMP(i[3], 1, 1001), p->back = c[0] & 0xFFFFFF;
            if (p->num > 120 * p->den) p->num = 30, p->den = 1;
            p->volume = clampf(f[0], 0, 4), p->fade_in = clampf(f[1], 0, 60), p->fade_out = clampf(f[2], 0, 60);
        } else if (!strncmp(s, "file ", 5) && k < VMEDIA) {
            char q[PATH_MAX], er[300];
            snprintf(q, sizeof(q), "%s", s + 5);
            if (access(q, R_OK))
                snprintf(q, sizeof(q), "%s/%s", dir, base_name(s + 5));  // moved together with the project
            num[k] = vid_media(q, er, sizeof(er));
            if (num[k] < 0) ++*lost, snprintf(err, en, "%s", base_name(s + 5));
            k++;
        } else if (!strncmp(s, "clip ", 5)) {
            struct vclip v = vid_clip(-1);
            lc = NULL;
            if (sscanf(s, "clip %d %d %lf %lf %g %g %g %g %d %d %d %d %d %g %g %g %g %g %g %d %g %x %x", &i[0], &i[1],
                    &d[0], &d[1], &f[0], &f[1], &f[2], &f[3], &i[2], &i[3], &i[4], &i[5], &i[6], &f[4], &f[5], &f[6],
                    &f[7], &f[8], &f[9], &i[7], &f[10], &c[0], &c[1]) != 23)
                continue;
            int src = i[1] >= 0 && i[1] < k ? num[i[1]] : -1, kind = i[0];
            if (kind < 0 || kind > VC_COLOR ||
                (kind != VC_COLOR && !media_ok(src, kind == VC_PIC ? VM_PIC : VM_FILM)) ||
                !(d[0] >= 0 && d[1] > d[0] && d[1] < 1e6) || p->nc > 2000)
                continue;
            v.kind = kind, v.src = src, v.in = d[0], v.out = d[1], v.speed = clampf(f[0], .1f, 16),
            v.volume = clampf(f[1], 0, 4), v.fade_in = clampf(f[2], 0, 3600), v.fade_out = clampf(f[3], 0, 3600);
            v.mute = i[2], v.fx = i[3], v.fy = i[4], v.fill = i[5], v.turn = i[6] & 3, v.zoom[0] = clampf(f[4], 1, 8),
            v.zoom[1] = clampf(f[5], 1, 8);
            v.cx[0] = clampf(f[6], -1, 1), v.cx[1] = clampf(f[7], -1, 1), v.cy[0] = clampf(f[8], -1, 1),
            v.cy[1] = clampf(f[9], -1, 1), v.trans = CLAMP(i[7], 0, NVT - 1), v.tlen = clampf(f[10], .05f, 20),
            v.col[0] = c[0] & 0xFFFFFF, v.col[1] = c[1] & 0xFFFFFF;
            lc = vid_put(p, p->nc, v);
        } else if (!strncmp(s, "look ", 5) && lc) {
            int size, at = 0;
            struct slook l;
            if (sscanf(s, "look %d %n", &size, &at) != 1 || size != sizeof(l) || (int)strlen(s + at) != size * 2)
                continue;
            for (int j = 0; j < size; j++) {
                unsigned x = 0;
                sscanf(s + at + j * 2, "%2x", &x), ((u8 *)&l)[j] = x;
            }
            if (look_ok(&l)) lc->look = l;
        } else if (!strncmp(s, "item ", 5)) {
            struct vitem v = { .id = vid_id() };
            int q[4], cg[2];
            float g[7];
            li = NULL;
            if (sscanf(s,
                    "item %d %d %lf %lf %lf %g %g %g %g %d %d %d %g %x %x %x %d %d %d %d %g %g %g %g %g %d %d %g %g",
                    &i[0], &i[1], &d[0], &d[1], &d[2], &f[0], &f[1], &f[2], &f[3], &i[2], &i[3], &i[4], &f[4], &c[0],
                    &c[1], &c[2], &q[0], &q[1], &q[2], &q[3], &g[0], &g[1], &g[2], &g[3], &g[4], &cg[0], &cg[1], &g[5],
                    &g[6]) != 29)
                continue;
            int src = i[1] >= 0 && i[1] < k ? num[i[1]] : -1, kind = i[0];
            if (kind < 0 || kind > VI_SOUND ||
                (kind != VI_TITLE &&
                    (src < 0 ||
                        VM[src]->kind !=
                            (kind == VI_PIC           ? VM_PIC
                                    : kind == VI_FILM ? VM_FILM
                                                      : VM[src]->kind))) ||
                !(d[0] >= 0 && d[0] < 1e6 && d[1] > 0 && d[1] < 1e6 && d[2] >= 0) || p->ni > 2000)
                continue;
            if (kind == VI_SOUND && !VM[src]->sound) continue;
            v.kind = kind, v.src = src, v.at = d[0], v.len = d[1], v.in = d[2], v.volume = clampf(f[0], 0, 4),
            v.fade_in = clampf(f[1], 0, 3600), v.fade_out = clampf(f[2], 0, 3600), v.speed = clampf(f[3], .1f, 16),
            v.mute = i[2];
            v.font = CLAMP(i[3], 0, NFONTS - 1), v.align = CLAMP(i[4], 0, 2), v.size = clampf(f[4], 4, 900),
            v.col = c[0] & 0xFFFFFF, v.back = c[1], v.edge_c = c[2] & 0xFFFFFF, v.edge = q[0], v.shadow = q[1],
            v.round = q[2], v.roll = q[3];
            v.x = clampf(g[0], -2, 3), v.y = clampf(g[1], -2, 3), v.w = clampf(g[2], .01f, 4),
            v.alpha = clampf(g[3], 0, 1), v.turn = clampf(g[4], -360, 360), v.come = CLAMP(cg[0], 0, NVA - 1),
            v.go = CLAMP(cg[1], 0, NVA - 1);
            v.come_s = clampf(g[5], 0, 60), v.go_s = clampf(g[6], 0, 60);
            li = vid_add(p, v);
        } else if (!strncmp(s, "text ", 5) && li) {
            int j = 0;
            for (const char *t = s + 5; *t && j < VTEXT - 1; t++)
                if (*t == '\\' && t[1]) t++, li->text[j++] = *t == 'n' ? '\n' : *t;
                else li->text[j++] = *t;
            li->text[j] = 0;
        }
    }
    free(b);
    return p;
}
