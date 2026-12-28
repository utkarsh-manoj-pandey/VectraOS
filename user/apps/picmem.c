// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures in documents. What a document keeps is the file of a picture; pixels are made when it is drawn, about as
// many as can be seen, and those that nobody has drawn for the longest time are forgotten when it becomes too much.
#include "rich.h"

static struct made {
    const void *key;
    u64 form;  // 0: the whole picture, else what somebody has made of it
    struct image *im;
    u32 used;
} *M;
static int nm;
static u32 clock_;
size_t pm_most = 24u << 20;

static size_t room(const struct image *m) { return m ? (size_t)m->w * m->h * 4 : 0; }

static void drop(int i) {
    image_free(M[i].im);
    M[i] = M[--nm];
}

static struct made *look(const void *key, u64 form) {
    for (int i = 0; i < nm; i++)
        if (M[i].key == key && M[i].form == form) return M[i].used = ++clock_, &M[i];
    return NULL;
}

static struct image *hold(const void *key, u64 form, struct image *m) {
    size_t all = room(m);
    for (int i = 0; i < nm; i++) all += room(M[i].im);
    while (nm && (all > pm_most || nm > 400)) {
        int old = 0;
        for (int i = 1; i < nm; i++)
            if (M[i].used < M[old].used) old = i;
        all -= room(M[old].im);
        drop(old);
    }
    M = realloc(M, (nm + 1) * sizeof(*M));
    M[nm++] = (struct made){ key, form, m, ++clock_ };
    return m;
}

struct image *pm_image(const u8 *data, size_t n, float w, float h) {
    struct made *k = look(data, 0);
    int iw, ih;
    if (k && (k->im->w >= w * .97f || k->im->h >= h * .97f)) return k->im;
    if (!image_size(data, n, &iw, &ih)) iw = ih = 1;
    if (k && (k->im->w >= iw || k->im->w * (float)k->im->h > 2.3e6f)) return k->im;
    if (k) drop(k - M);
    // some more than now, so that a larger view does not begin again at once
    float z = clampf(MAX(w / iw, h / ih), .02f, 1), step = 1;
    while (step * .7f >= z) step *= .7f;
    struct image *m = image_decode_most(data, n, MIN(2.4e6f, MAX(iw * step * ih * step, 64)), NULL, NULL);
    if (!m) {  // broken: a gray area
        if (!(m = image_new(1, 1))) abort();
        *m->px = 0xFFC0C4CC;
    }
    return hold(data, 0, m);
}

struct image *pm_form(const void *key, u64 form, struct image *(*make)(void *), void *arg) {
    struct made *k = look(key, form);
    if (k) return k->im;
    struct image *m = make(arg);
    return m ? hold(key, form, m) : NULL;
}

void pm_drop(const void *key) {
    for (int i = nm - 1; i >= 0; i--)
        if (M[i].key == key) drop(i);
}

// crop: parts of the picture that are cut off, left, top, right, bottom (0..1), or NULL
void pm_draw(struct canvas *c, const u8 *data, size_t n, struct rect r, const float *crop, float al) {
    struct box was = c->clip;
    struct rect q = r;
    if (crop &&
        (fabsf(crop[0]) > .0005f || fabsf(crop[1]) > .0005f || fabsf(crop[2]) > .0005f || fabsf(crop[3]) > .0005f)) {
        float w = r.w / MAX(1 - crop[0] - crop[2], .01f), h = r.h / MAX(1 - crop[1] - crop[3], .01f);
        q = R(r.x - crop[0] * w, r.y - crop[1] * h, w, h);
        clip_to(c, r);
    }
    struct image f = { .src = data, .srcn = n };
    if (c->sink && c->sink->placed && image_size(data, n, &f.w, &f.h))
        draw_image(c, &f, q, 0, al);  // a file takes it as it is
    else draw_image(c, pm_image(data, n, q.w * c->s, q.h * c->s), q, 0, al);
    c->clip = was;
}
