// SPDX-License-Identifier: GPL-3.0-or-later
// Shows pages of PDF files, see pdfview.h. A page is kept as strips of 32 rows, packed like the contents of windows: a
// page of text takes a tenth of its pixels. Strips are painted when they come into view and forgotten when they have
// not been seen for a while.
#include "pdfview.h"
#include "../aura/proto.h"

enum { MOST = 500 << 10, BAND = 512 << 10, TEXTS = 4, HITS = 3000 };

struct leaf {
    u8 *b;
    u32 n, ver, id;
};
struct sheet {  // a page in one size
    bool old;  // the page was turned or cut since: another one takes its place
    struct sheet *next;
    int src, num, w, h, ns;
    float dots;
    u32 seen, id;
    size_t bytes;
    struct leaf *s;
};
struct wish {
    int page, src, num, y0, y1;
    float dots;
    u32 ver;
};

static struct pdoc *E;
// K: the document. C: everything in this file; it is never held for long
static pthread_mutex_t K = PTHREAD_MUTEX_INITIALIZER, C = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t some = PTHREAD_COND_INITIALIZER;
static struct task painter;
static volatile bool waiting;  // the window wants the document
static int blocked;            // it has it, so often
static struct sheet *S;
static struct wish W[40], now;
static int nw, look, nwt;
static struct {
    int page, src, num;
    u32 ver;
} wt[TEXTS];  // whose words are wanted
static bool busy;
static u32 frame_no = 1, count_ = 1, base = 1;
static struct {
    int src, num;
    u32 ver;
} *own;  // pages that have changed
static int nown;
static struct words_ {
    int src, num;
    u32 ver, seen;
    struct ptext *t;
} X
[TEXTS];
static struct {
    u32 w[200];
    int n, at, left, wrapped, run;
    bool whole, exact;
    struct phit *hit;
    int nhit;
} F;

static u32 ver_of(int src, int num) {
    for (int i = 0; i < nown; i++)
        if (own[i].src == src && own[i].num == num) return MAX(own[i].ver, base);
    return base;
}

static void stop(bool on) {
    for (int i = 0; E && i < E->nsrc; i++) E->src[i].d->stop = on;
}

void pv_lock(void) {
    waiting = true;
    stop(true);
    pthread_mutex_lock(&K);
    waiting = false;
    stop(false);
}

void pv_unlock(void) {
    for (int i = 0; E && i < E->nsrc; i++)
        if (E->src[i].d->work.all > 400000) pd_trim(E->src[i].d);
    pthread_mutex_unlock(&K);
    pthread_mutex_lock(&C), pthread_cond_signal(&some), pthread_mutex_unlock(&C);
}

void pv_hold(void) {
    if (!blocked++) pv_lock();
}

void pv_go(void) {
    if (blocked && !--blocked) pv_unlock();
}

static void tell(void) {  // the window draws again
    char c = 0;
    if (painter.state) write(painter.pipe[1], &c, 1);
}

// ---- the packed pages
// ---------------------------------------------------------------------------------------------------
static void sheet_free(struct sheet *s) {
    for (int i = 0; i < s->ns; i++) free(s->s[i].b);
    free(s->s), free(s);
}

static struct sheet *sheet_of(int src, int num, float dots) {
    for (struct sheet *s = S; s; s = s->next)
        if (s->src == src && s->num == num && s->dots == dots && !s->old) return s;
    return NULL;
}

static void put_leaf(const struct wish *q, int w, int h, int k, const u8 *b, size_t n) {
    pthread_mutex_lock(&C);
    struct sheet *s = sheet_of(q->src, q->num, q->dots);
    if (s && (s->w != w || s->h != h)) s->old = true, s = NULL;  // the window may be drawing it, pv_begin() frees it
    if (!s) {
        s = calloc(1, sizeof(*s));
        if (!s) abort();
        s->src = q->src, s->num = q->num, s->dots = q->dots, s->w = w, s->h = h, s->ns = (h + STRIP - 1) / STRIP,
        s->seen = frame_no;
        s->s = calloc(s->ns, sizeof(*s->s));
        if (!s->s) abort();
        s->next = S, S = s;
    }
    if (s->w == w && k < s->ns) {
        struct leaf *l = &s->s[k];
        s->bytes -= l->n;
        free(l->b);
        l->b = malloc(n);
        if (!l->b) abort();
        memcpy(l->b, b, n);
        l->n = n, l->ver = q->ver, l->id = ++count_, s->id = count_;
        s->bytes += n;
    }
    pthread_mutex_unlock(&C);
}

static void recolor(u32 *px, size_t n) {
    u32 was = 0, to = 0;
    for (size_t i = 0; i < n; i++) {
        u32 p = px[i];
        if (i && p == was) {
            px[i] = to;
            continue;
        }
        int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
        was = p;
        if (look == PV_NIGHT) {  // light turns to dark, blue stays blue
            int d = 255 - MAX(r, MAX(g, b)) - MIN(r, MIN(g, b));
            r = 27 + (r + d) * 201 / 255, g = 27 + (g + d) * 201 / 255, b = 30 + (b + d) * 201 / 255;
        } else r = r * 250 / 255, g = g * 240 / 255, b = b * 218 / 255;
        px[i] = to = 0xFF000000 | r << 16 | g << 8 | b;
    }
}

// ---- the second thread
// ------------------------------------------------------------------------------------------------
static bool same_wish(const struct wish *a, const struct wish *b) {
    return a->src == b->src && a->num == b->num && a->dots == b->dots && a->ver == b->ver;
}

static bool missing(const struct wish *q, int *a, int *b) {  // which strips have to be painted; C is held
    const struct sheet *s = sheet_of(q->src, q->num, q->dots);
    int x = q->y0 / STRIP, z = (q->y1 + STRIP - 1) / STRIP;
    if (s) {
        z = MIN(z, s->ns);
        while (x < z && s->s[x].ver == q->ver) x++;
        while (z > x && s->s[z - 1].ver == q->ver) z--;
    }
    *a = x, *b = z;
    return x < z;
}

static bool there(int page, int src, int num) {
    return page >= 0 && page < E->npg && E->pg[page].src == src && E->pg[page].num == num;
}

static void tidy_doc(struct pdfin *d) {
    if (d->work.all > 300000) pd_trim(d);
    pf_trim(d);
}

static bool paint_one(void) {
    int a = 0, b = 0;
    struct wish q = { 0 };
    pthread_mutex_lock(&C);
    bool found = false;
    for (int i = 0; i < nw && !found; i++)
        if (missing(&W[i], &a, &b)) q = W[i], found = true;
    if (found) now = q;
    pthread_mutex_unlock(&C);
    if (!found) return false;
    while (waiting) usleep(500);
    pthread_mutex_lock(&K);
    if (!E || !there(q.page, q.src, q.num)) {  // the pages have moved: the next picture asks again
        pthread_mutex_unlock(&K);
        pthread_mutex_lock(&C);
        for (int i = 0; i < nw; i++)
            if (same_wish(&W[i], &q)) W[i--] = W[--nw];
        pthread_mutex_unlock(&C);
        return true;
    }
    struct pdfin *d = E->src[q.src].d;
    d->stop = false;
    struct prjob *j = pr_begin(d, pe_i(E, q.page), q.dots, 0, PR_NOTES, NULL);
    int w = pr_w(j), h = pr_h(j), per = MAX(1, BAND / 4 / STRIP / w);
    b = MIN(b, (h + STRIP - 1) / STRIP);
    per = MIN(per, MAX(1, b - a));
    u32 *px = malloc((size_t)w * per * STRIP * 4);
    u8 *out = malloc(strip_room(w));
    if (!px || !out) abort();
    if (a >= b) {  // nothing of it is in sight: remember that
        pthread_mutex_lock(&C);
        for (int i = 0; i < nw; i++)
            if (same_wish(&W[i], &q)) W[i--] = W[--nw];
        pthread_mutex_unlock(&C);
    }
    while (a < b) {
        int n = MIN(per, b - a), rows = MIN(n * STRIP, h - a * STRIP);
        pr_rows(j, a * STRIP, rows, px, w);
        if (d->stop) break;
        if (look) recolor(px, (size_t)w * rows);
        for (int i = 0; i < n; i++)
            put_leaf(
                &q, w, h, a + i, out, strip_pack(px + (size_t)i * STRIP * w, w, MIN(STRIP, rows - i * STRIP), out));
        a += n;
        tell();
        if (waiting) break;
        pthread_mutex_lock(&C);
        int x, z;
        bool on = false;
        for (int i = 0; i < nw && !on; i++)
            if (same_wish(&W[i], &q))
                on = missing(&W[i], &x, &z) && z > a, b = on ? MIN(z, (h + STRIP - 1) / STRIP) : b,
                a = on ? MAX(x, a) : a;
        pthread_mutex_unlock(&C);
        if (!on) break;
    }
    free(px), free(out);
    pr_end(j);
    tidy_doc(d);
    pthread_mutex_unlock(&K);
    pthread_mutex_lock(&C), memset(&now, 0, sizeof(now)), pthread_mutex_unlock(&C);
    return true;
}

static bool text_one(void) {
    pthread_mutex_lock(&C);
    int page = -1, src = 0, num = 0, at = -1;
    u32 ver = 0;
    for (int i = 0; i < nwt && page < 0; i++) {
        src = wt[i].src, num = wt[i].num, ver = wt[i].ver;
        bool have = false;
        for (int k = 0; k < TEXTS; k++) have |= X
        [k].t &&X
        [k].src == src &&X
        [k].num == num &&X
        [k].ver == ver;
        if (!have) page = wt[i].page;
    }
    for (int k = 0; k < TEXTS && at < 0; k++)
        if (!X[k].t) at = k;
    pthread_mutex_unlock(&C);
    if (page < 0 || at < 0) return false;  // a full table is emptied by the next picture
    while (waiting) usleep(500);
    pthread_mutex_lock(&K);
    bool ok = E && there(page, src, num);
    struct ptext *t = NULL;
    if (ok) {
        struct pdfin *d = E->src[src].d;
        d->stop = false, t = pt_load(d, pe_i(E, page), PR_NOTES), tidy_doc(d);
        if (t && d->stop) pt_free(t), t = NULL;
    } else {  // the pages have moved: the next picture asks again
        pthread_mutex_lock(&C);
        for (int i = 0; i < nwt; i++)
            if (wt[i].page == page) wt[i--] = wt[--nwt];
        pthread_mutex_unlock(&C);
    }
    pthread_mutex_unlock(&K);
    if (t) {
        pthread_mutex_lock(&C);
        if (X[at].t) pt_free(t);
        else X
        [at] = (struct words_){ src, num, ver, frame_no, t };
        pthread_mutex_unlock(&C);
        tell();
    }
    return true;
}

static char *around(const struct ptext *t, int a, int b, int *from, int *to) {  // the words before and behind
    const struct pline *l = &t->l[pt_line(t, a)];
    int x = MAX(l->a, a - 28), z = MIN(l->a + l->n, b + 60);
    while (x > l->a && x < a && t->c[x - 1].u > 32) x++;
    struct text o = { 0 };
    char u[8];
    if (x > l->a) tx_add(&o, "… ", strlen("… "));
    for (int i = x; i < z; i++) {
        if (i == a) *from = o.n;
        if (i == b) *to = o.n;
        if (t->c[i].u >= 32) tx_add(&o, u, utf8_put(u, t->c[i].u));
    }
    if (a >= z) *from = 0;
    if (b >= z) *to = o.n;
    tx_add(&o, "", 1);
    char *s = realloc(o.s, o.n);  // there may be thousands
    return s ? s : o.s;
}

static bool find_one(void) {  // one page
    pthread_mutex_lock(&C);
    int page = F.at, run = F.run;
    if (!F.n || !F.left || F.nhit >= HITS) {
        F.left = 0;
        pthread_mutex_unlock(&C);
        return false;
    }
    pthread_mutex_unlock(&C);
    while (waiting) usleep(500);
    pthread_mutex_lock(&K);
    struct ptext *t = NULL;
    if (page < E->npg) {
        struct pdfin *d = pe_d(E, page);
        d->stop = false;
        t = pt_load(d, pe_i(E, page), PR_NOTES), tidy_doc(d);
        if (d->stop) {  // once more later
            pt_free(t);
            pthread_mutex_unlock(&K);
            return true;
        }
    }
    int npg = E->npg;
    pthread_mutex_unlock(&K);
    pthread_mutex_lock(&C);
    if (run == F.run) {  // still the same words
        int a, b, before = F.nhit;
        for (int from = 0; t && F.nhit < HITS && pt_find(t, F.w, F.n, from, F.whole, F.exact, &a, &b);
            from = MAX(b, a + 1)) {
            if (F.nhit % 64 == 0 && !(F.hit = realloc(F.hit, (F.nhit + 64) * sizeof(*F.hit)))) abort();
            struct phit h = { page, a, b, NULL, 0, 0 };
            h.line = around(t, a, b, &h.from, &h.to);
            if (F.wrapped >= 0) {  // pages before the one where it began: they come first in the list
                memmove(F.hit + F.wrapped + 1, F.hit + F.wrapped, (F.nhit - F.wrapped) * sizeof(*F.hit));
                F.hit[F.wrapped++] = h, F.nhit++;
            } else F.hit[F.nhit++] = h;
        }
        F.left--;
        if (++F.at >= npg) F.at = 0, F.wrapped = 0;
        if (F.nhit != before || !F.left || F.left % 16 == 0) tell();
    }
    pthread_mutex_unlock(&C);
    if (t) pt_free(t);
    return true;
}

static void work(struct task *t) {
    while (!t->stop) {
        if (paint_one() || text_one() || find_one()) continue;
        pthread_mutex_lock(&C);
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts), ts.tv_sec++;
        bool late = pthread_cond_timedwait(&some, &C, &ts) == ETIMEDOUT;
        pthread_mutex_unlock(&C);
        if (late && !waiting && !pthread_mutex_trylock(&K)) {  // nothing to do: use less memory
            for (int i = 0; E && i < E->nsrc; i++) pd_rest(E->src[i].d);
            pthread_mutex_unlock(&K);
            tell();
            pthread_mutex_lock(&C);
            if (!t->stop) pthread_cond_wait(&some, &C);
            pthread_mutex_unlock(&C);
        }
    }
    draw_done();
}

// ---- for the window
// -----------------------------------------------------------------------------------------------------
static void find_clear(void) {
    for (int i = 0; i < F.nhit; i++) free(F.hit[i].line);
    free(F.hit);
    int run = F.run + 1;
    memset(&F, 0, sizeof(F));
    F.run = run;
}

void pv_open(struct pdoc *e) {
    if (painter.state) {
        painter.stop = true;
        waiting = true, stop(true);
        pthread_mutex_lock(&C), nw = nwt = 0, pthread_cond_signal(&some), pthread_mutex_unlock(&C);
        waiting = false;
        pthread_join(painter.t, NULL);
        app_watch(painter.pipe[0], NULL, NULL);
        close(painter.pipe[0]), close(painter.pipe[1]);
        stop(false);
        memset(&painter, 0, sizeof(painter));
    }
    while (S) {
        struct sheet *s = S;
        S = s->next, sheet_free(s);
    }
    for (int i = 0; i < TEXTS; i++)
        if (X[i].t) pt_free(X[i].t), X
    [i].t = NULL;
    find_clear();
    free(own), own = NULL, nown = 0, nw = nwt = 0, base = ++count_;
    E = e;
}

void pv_change(int page) {
    pthread_mutex_lock(&C);
    if (page < 0 || page >= E->npg) base = ++count_;
    else {
        int k = 0;
        while (k < nown && (own[k].src != E->pg[page].src || own[k].num != E->pg[page].num)) k++;
        if (k == nown) {
            if (nown % 32 == 0 && !(own = realloc(own, (nown + 32) * sizeof(*own)))) abort();
            own[nown].src = E->pg[page].src, own[nown++].num = E->pg[page].num;
        }
        own[k].ver = ++count_;
    }
    for (int i = 0; i < nw; i++) W[i].ver = ver_of(W[i].src, W[i].num);  // drawn before in this frame: not as it was
    pthread_mutex_unlock(&C);
}

void pv_look(int l) {
    if (l == look) return;
    pv_hold(), look = l, pv_go();
    pthread_mutex_lock(&C), base = ++count_, pthread_mutex_unlock(&C);
}

void pv_begin(void) {
    pthread_mutex_lock(&C);
    frame_no++, nw = nwt = 0, busy = false;
    size_t all = 0;
    for (struct sheet **p = &S, *s; (s = *p);)
        if (s->old) *p = s->next, sheet_free(s);
        else all += s->bytes, p = &s->next;
    while (true) {  // forget what was not seen for the longest time, when it is too much
        struct sheet **old = NULL;
        for (struct sheet **p = &S; *p; p = &(*p)->next)
            if ((*p)->seen + 1 < frame_no && (!old || (*p)->seen < (*old)->seen)) old = p;
        if (!old || (all <= MOST && (*old)->seen + 400 > frame_no)) break;
        struct sheet *s = *old;
        *old = s->next, all -= s->bytes, sheet_free(s);
    }
    int full = 0;
    for (int i = 0; i < TEXTS; i++) {
        if (!X[i].t) continue;
        bool stale = X
        [i].ver != ver_of(X[i].src, X[i].num);
        if (stale || X[i].seen + 300 < frame_no) pt_free(X[i].t), X
        [i].t = NULL;
        else full++; }
    if (full == TEXTS) {
        int k = 0;
        for (int i = 1; i < TEXTS; i++)
            if (X[i].seen < X[k].seen) k = i;
        pt_free(X[k].t), X
        [k].t = NULL;
    }
    pthread_mutex_unlock(&C);
}

struct shown {
    struct sheet *s;
    int k, x, y, w, h, rows;
    u32 id;
};

static void paint_leaf(struct canvas *c, const void *arg) {  // a strip as it is
    const struct shown *q = arg;
    int x0 = MAX(c->clip.x0, q->x), x1 = MIN(c->clip.x1, q->x + q->s->w), y0 = MAX(c->clip.y0, q->y),
        y1 = MIN(c->clip.y1, q->y + q->rows);
    if (x0 >= x1 || y0 >= y1) return;
    u32 *tmp = malloc((size_t)(x1 - x0) * 4);
    if (!tmp) return;
    pthread_mutex_lock(&C);
    const struct leaf *l = &q->s->s[q->k];
    for (int y = y0; l->b && y < y1; y++)
        memcpy(c->px + (size_t)y * c->stride + x0,
            strip_row(l->b, l->n, (struct strip){ 0, l->n }, q->s->w, y - q->y, x0 - q->x, x1 - x0, tmp),
            (size_t)(x1 - x0) * 4);
    pthread_mutex_unlock(&C);
    free(tmp);
}

static void paint_other(
    struct canvas *c, const void *arg) {  // from a page in another size, until the right one is there
    const struct shown *q = arg;
    const struct sheet *s = q->s;
    int x0 = MAX(c->clip.x0, q->x), x1 = MIN(c->clip.x1, q->x + q->w), y0 = MAX(c->clip.y0, q->y + q->k * STRIP),
        y1 = MIN(c->clip.y1, q->y + q->k * STRIP + q->rows);
    if (x0 >= x1 || y0 >= y1) return;
    u32 *tmp = malloc((size_t)s->w * 4);
    if (!tmp) return;
    pthread_mutex_lock(&C);
    for (int y = y0; y < y1; y++) {
        int sy = MIN((int)(((i64)(y - q->y) * 2 + 1) * s->h / (2 * q->h)), s->h - 1);
        const struct leaf *l = &s->s[sy / STRIP];
        if (!l->b) continue;
        const u32 *p = strip_row(l->b, l->n, (struct strip){ 0, l->n }, s->w, sy % STRIP, 0, s->w, tmp);
        u32 *o = c->px + (size_t)y * c->stride;
        u64 step = ((u64)s->w << 32) / q->w, at = step * (x0 - q->x) + step / 2;
        for (int x = x0; x < x1; x++, at += step) o[x] = p[MIN((int)(at >> 32), s->w - 1)];
    }
    pthread_mutex_unlock(&C);
    free(tmp);
}

void pv_size(float w, float h, float dots, int *pw, int *ph) {
    *pw = MAX(1, (int)lrintf(w * dots)), *ph = MAX(1, (int)lrintf(h * dots));
}

void pv_draw(struct canvas *c, float x, float y, int page, float dots) {
    int px = lrintf((x + c->ox) * c->s), py = lrintf((y + c->oy) * c->s), src = E->pg[page].src, num = E->pg[page].num;
    pthread_mutex_lock(&C);
    struct sheet *s = sheet_of(src, num, dots), *o = NULL;
    int w = 1, h = 1;
    u32 ver = ver_of(src, num);
    int top = MAX(0, c->clip.y0 - py), bot = c->clip.y1 - py;
    if (s) w = s->w, h = s->h, bot = MIN(bot, h);
    if (bot > top && nw < LEN(W)) W[nw++] = (struct wish){ page, src, num, top, bot, dots, ver };
    for (struct sheet *q = S; q; q = q->next)  // the best of the others: the sharpest one that has something here
        if (q != s && !q->old && q->src == src && q->num == num && q->bytes &&
            (!o || fabsf(q->dots - dots) < fabsf(o->dots - dots)))
            o = q;
    if (!s && o)
        w = MAX(1, (int)lrintf(o->w / o->dots * dots)), h = MAX(1, (int)lrintf(o->h / o->dots * dots)),
        bot = MIN(bot, h);
    if (s) s->seen = frame_no;
    bool lack = !s;
    for (int k = top / STRIP; k * STRIP < bot && (s || o); k++) {
        const struct leaf *l = s && k < s->ns ? &s->s[k] : NULL;
        int rows = MIN(STRIP, h - k * STRIP);
        if (rows <= 0) break;
        struct rect r = { px / c->s - c->ox, (py + k * STRIP) / c->s - c->oy, w / c->s, rows / c->s };
        if (l && l->b) {
            struct shown q = { s, k, px, py + k * STRIP, w, h, rows, l->id };
            draw_call(c, r, paint_leaf, &q, sizeof(q), l->id);
        } else if (o) {
            struct shown q = { o, k, px, py, w, h, rows, o->id };
            o->seen = frame_no;
            draw_call(c, r, paint_other, &q, sizeof(q), o->id);
        }
        lack |= !l || l->ver != ver;
    }
    busy |= lack;
    pthread_mutex_unlock(&C);
}

void pv_soon(int page, float dots) {
    if (page < 0 || page >= E->npg) return;
    pthread_mutex_lock(&C);
    int src = E->pg[page].src, num = E->pg[page].num;
    if (nw < LEN(W)) W[nw++] = (struct wish){ page, src, num, 0, 1 << 20, dots, ver_of(src, num) };
    struct sheet *s = sheet_of(src, num, dots);
    if (s) s->seen = frame_no;
    pthread_mutex_unlock(&C);
}

struct ptext *pv_text(int page) {
    if (page < 0 || page >= E->npg) return NULL;
    int src = E->pg[page].src, num = E->pg[page].num;
    struct ptext *t = NULL;
    pthread_mutex_lock(&C);
    for (int i = 0; i < TEXTS; i++)
        if (X[i].t && X[i].src == src && X[i].num == num && X[i].ver == ver_of(src, num)) X
    [i].seen = frame_no, t = X
    [i].t;
    bool in = false;
    for (int i = 0; i < nwt; i++) in |= wt[i].page == page;
    if (!t && !in && nwt < TEXTS)
        wt[nwt].page = page, wt[nwt].src = src, wt[nwt].num = num, wt[nwt++].ver = ver_of(src, num);
    pthread_mutex_unlock(&C);
    return t;
}

struct ptext *pv_text_now(int page) {
    struct ptext *t = pv_text(page);
    if (t || page < 0 || page >= E->npg) return t;
    pv_hold();
    t = pt_load(pe_d(E, page), pe_i(E, page), PR_NOTES);
    pv_go();
    pthread_mutex_lock(&C);
    int k = 0;
    for (int i = 0; i < TEXTS; i++)
        if (!X[i].t) k = i;
        else if (X[k].t && X[i].seen < X[k].seen) k = i;
    if (X[k].t) pt_free(X[k].t);
    X
    [k] = (struct words_){ E->pg[page].src, E->pg[page].num, ver_of(E->pg[page].src, E->pg[page].num), frame_no, t };
    pthread_mutex_unlock(&C);
    return t;
}

bool pv_busy(void) { return busy; }

void pv_end(struct ui *u) {
    if (!E) return;
    if (headless) {  // tests: everything is ready in the next picture
        bool did = false;
        while (paint_one() || text_one() || find_one()) did = true;
        if (did) u->again = true;
        return;
    }
    pthread_mutex_lock(&C);
    if (now.dots > 0) {  // what is being painted is not wanted any more
        bool on = false;
        for (int i = 0; i < nw; i++) on |= same_wish(&W[i], &now);
        if (!on && now.src < E->nsrc) E->src[now.src].d->stop = true;
    }
    pthread_cond_signal(&some);
    pthread_mutex_unlock(&C);
    if (!painter.state) task_start(&painter, work, NULL, NULL);
}

void pv_find(const char *words, bool whole, bool exact, int from) {
    pthread_mutex_lock(&C);
    find_clear();
    F.n = pt_fold(words, F.w, LEN(F.w), exact), F.whole = whole, F.exact = exact;
    F.at = from, F.left = F.n ? E->npg : 0, F.wrapped = -1;
    pthread_cond_signal(&some);
    pthread_mutex_unlock(&C);
}

int pv_hits(const struct phit **l, bool *done) {
    pthread_mutex_lock(&C);
    static struct phit *copy;  // the list may move while it grows
    static int n, run = -1;
    if (n != F.nhit || run != F.run) {
        n = F.nhit, run = F.run;
        free(copy), copy = malloc((n + 1) * sizeof(*copy));
        if (!copy) abort();
        if (n) memcpy(copy, F.hit, n * sizeof(*copy));
    }
    *l = copy, *done = !F.left;
    int k = n;
    pthread_mutex_unlock(&C);
    return k;
}

size_t pv_bytes(void) {
    size_t n = 0;
    pthread_mutex_lock(&C);
    for (struct sheet *s = S; s; s = s->next) n += s->bytes;
    pthread_mutex_unlock(&C);
    return n;
}
