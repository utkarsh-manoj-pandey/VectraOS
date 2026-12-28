// SPDX-License-Identifier: GPL-3.0-or-later
// Changed PDF files, see pdfedit.h. Nothing in the file on the disk is touched before pe_save(), which writes a new
// one: only what can be reached from the pages gets into it, so pages that were deleted are really gone.
#include "pdfedit.h"
#include <bearssl.h>
#include <sys/random.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

struct pstep {
    char label[48];
    struct pchg {
        int src, num;
        struct change *c;
    } *ch;  // what is not in force
    int nch, cch;
    struct ppage *pg;
    int npg;
    bool pages;
};

// ---- opening --------------------------------------------------------------------------------------------------------
static void all_pages(struct pdoc *e) {
    struct pdfin *d = e->src[0].d;
    free(e->pg);
    e->npg = d->npage;
    e->pg = malloc(MAX(1, e->npg) * sizeof(*e->pg));
    if (!e->pg) abort();
    for (int i = 0; i < e->npg; i++) e->pg[i] = (struct ppage){ 0, d->page[i] };
}

int pe_add(struct pdoc *e, const char *path, char *err, int n) {
    char *real = realpath(path, NULL);
    struct pdfin *d = pd_open(path, err, n);
    if (!d) {
        free(real);
        return -1;
    }
    if (!(e->src = realloc(e->src, (e->nsrc + 1) * sizeof(*e->src)))) abort();
    e->src[e->nsrc] = (struct psrc){ d, real ? real : strdup(path) };
    return e->nsrc++;
}

struct pdoc *pe_open(const char *path, char *err, int n) {
    struct pdoc *e = calloc(1, sizeof(*e));
    if (!e) abort();
    if (pe_add(e, path, err, n) < 0) {
        pe_close(e);
        return NULL;
    }
    all_pages(e);
    e->news = 1;
    return e;
}

bool pe_unlock(struct pdoc *e, int src, const char *password) {
    if (!pd_unlock(e->src[src].d, password)) return false;
    if (!src && !e->npg) all_pages(e);
    e->news++;
    return true;
}

static void step_free(struct pstep *s) {
    for (int i = 0; i < s->nch; i++) change_free(s->ch[i].c);
    free(s->ch), free(s->pg);
}

void pe_close(struct pdoc *e) {
    if (!e) return;
    for (int i = 0; i < e->nst; i++) step_free(&e->st[i]);
    for (int i = 0; i < e->nsrc; i++) pd_close(e->src[i].d), free(e->src[i].path);
    free(e->st), free(e->src), free(e->pg), free(e);
}

struct pdfin *pe_d(const struct pdoc *e, int page) { return e->src[e->pg[page].src].d; }
int pe_i(const struct pdoc *e, int page) { return pd_page_new(pe_d(e, page), e->pg[page].num); }
const struct obj *pe_dict(const struct pdoc *e, int page) { return pd_load(pe_d(e, page), e->pg[page].num); }
bool pe_dirty(const struct pdoc *e) { return e->at != e->saved; }

// ---- steps ----------------------------------------------------------------------------------------------------------
void pe_step(struct pdoc *e, const char *label) {
    while (e->nst > e->at) step_free(&e->st[--e->nst]);
    if (e->saved > e->at) e->saved = -1;
    if (e->nst && !e->st[e->nst - 1].nch && !e->st[e->nst - 1].pages) e->nst--, e->at--;  // the last one did nothing
    if (!(e->st = realloc(e->st, (e->nst + 1) * sizeof(*e->st)))) abort();
    struct pstep *s = &e->st[e->nst++];
    memset(s, 0, sizeof(*s));
    snprintf(s->label, sizeof(s->label), "%s", label);
    e->at = e->nst, e->shut = false;
    e->news++;
}

void pe_same(struct pdoc *e, const char *label) {
    if (!e->shut && e->at == e->nst && e->at && e->saved != e->at && !strcmp(e->st[e->at - 1].label, label)) e->news++;
    else pe_step(e, label);
}

const char *pe_label(const struct pdoc *e, bool again) {
    return again ? e->at < e->nst ? e->st[e->at].label : NULL : e->at ? e->st[e->at - 1].label : NULL;
}

const char *pe_undo(struct pdoc *e, bool again) {
    if (again ? e->at >= e->nst : !e->at) return NULL;
    struct pstep *s = &e->st[again ? e->at++ : --e->at];
    for (int i = 0; i < s->nch; i++) {
        struct pchg *c = &s->ch[i];
        c->c = pd_swap(e->src[c->src].d, c->num, c->c);
    }
    if (s->pages) {
        struct ppage *p = s->pg;
        int n = s->npg;
        s->pg = e->pg, s->npg = e->npg, e->pg = p, e->npg = n;
    }
    e->news++;
    return s->label;
}

void pe_put(struct pdoc *e, int src, int num, const char *text, size_t n, const void *bytes, size_t nb) {
    if (!e->at) pe_step(e, "Change");
    e->news++;
    struct pstep *s = &e->st[e->at - 1];
    struct pdfin *d = e->src[src].d;
    struct change *old = pd_swap(d, num, pd_make(d, num, text, n, bytes, nb));
    for (int i = 0; i < s->nch; i++)
        if (s->ch[i].src == src && s->ch[i].num == num) {  // only what was there before the step is kept
            change_free(old);
            return;
        }
    if (s->nch == s->cch) {
        s->cch = s->cch * 2 + 4;
        if (!(s->ch = realloc(s->ch, s->cch * sizeof(*s->ch)))) abort();
    }
    s->ch[s->nch++] = (struct pchg){ src, num, old };
}

int pe_new(struct pdoc *e, int src, const char *text, size_t n, const void *bytes, size_t nb) {
    int num = pd_fresh(e->src[src].d);
    pe_put(e, src, num, text, n, bytes, nb);
    return num;
}

static void pages_kept(struct pdoc *e) {  // before the list changes
    if (!e->at) pe_step(e, "Pages");
    e->news++;
    struct pstep *s = &e->st[e->at - 1];
    if (s->pages) return;
    s->pages = true, s->npg = e->npg, s->pg = malloc(MAX(1, e->npg) * sizeof(*s->pg));
    if (!s->pg) abort();
    memcpy(s->pg, e->pg, e->npg * sizeof(*s->pg));
}

// ---- pages ----------------------------------------------------------------------------------------------------------
static void page_with(struct pdoc *e, int page, const char *const *kv, int n) {
    struct text t = { 0 };
    pd_with(&t, pe_dict(e, page), n, kv);
    pe_put(e, e->pg[page].src, e->pg[page].num, t.s, t.n, NULL, 0);
    free(t.s);
}

void pe_move(struct pdoc *e, const int *list, int n, int to) {
    pages_kept(e);
    struct ppage *p = malloc(MAX(1, e->npg) * sizeof(*p));
    bool *gone = calloc(e->npg + 1, 1);
    if (!p || !gone) abort();
    int k = 0;
    for (int i = 0; i < n; i++) gone[list[i]] = true;
    for (int i = 0; i <= e->npg; i++) {
        if (i == to)
            for (int j = 0; j < n; j++) p[k++] = e->pg[list[j]];
        if (i < e->npg && !gone[i]) p[k++] = e->pg[i];
    }
    free(e->pg), free(gone), e->pg = p;
}

void pe_delete(struct pdoc *e, const int *list, int n) {
    pages_kept(e);
    bool *gone = calloc(e->npg + 1, 1);
    if (!gone) abort();
    for (int i = 0; i < n; i++) gone[list[i]] = true;
    int k = 0;
    for (int i = 0; i < e->npg; i++)
        if (!gone[i]) e->pg[k++] = e->pg[i];
    e->npg = k;
    free(gone);
}

void pe_turn(struct pdoc *e, const int *list, int n, int by) {
    for (int i = 0; i < n; i++) {
        struct pdpage p;
        char b[16];
        pd_page(pe_d(e, list[i]), pe_i(e, list[i]), &p);
        snprintf(b, sizeof(b), "%d", ((p.turn + by) % 360 + 360) % 360);
        page_with(e, list[i], (const char *const[]){ "Rotate", b }, 1);
    }
}

void pe_crop(struct pdoc *e, int page, const float *box) {
    struct text t = { 0 };
    for (int i = 0; box && i < 4; i++) tx_f(&t, i ? " " : "["), tx_num(&t, roundf(box[i] * 100) / 100);
    if (box) tx_f(&t, "]");
    page_with(e, page, (const char *const[]){ "CropBox", t.s }, 1);
    free(t.s);
}

static void room_at(struct pdoc *e, int at, int n) {
    pages_kept(e);
    if (!(e->pg = realloc(e->pg, (e->npg + n) * sizeof(*e->pg)))) abort();
    memmove(e->pg + at + n, e->pg + at, (e->npg - at) * sizeof(*e->pg));
    e->npg += n;
}

void pe_blank(struct pdoc *e, int at, float w, float h) {
    struct text t = { 0 };
    tx_f(&t, "<</Type/Page/MediaBox[0 0 "), tx_num(&t, w), tx_f(&t, " "), tx_num(&t, h),
        tx_f(&t, "]/Rotate 0/Resources<<>>>>");
    int num = pe_new(e, 0, t.s, t.n, NULL, 0);
    free(t.s);
    room_at(e, at, 1);
    e->pg[at] = (struct ppage){ 0, num };
}

void pe_insert(struct pdoc *e, int at, int src, const int *which, int n) {
    struct pdfin *d = e->src[src].d;
    if (!which) n = d->npage;
    room_at(e, at, n);
    for (int i = 0; i < n; i++) e->pg[at + i] = (struct ppage){ src, d->page[which ? which[i] : i] };
}

static int twin(struct pdoc *e, int page) {  // a page object with the same contents
    int src = e->pg[page].src;
    struct pdfin *d = e->src[src].d;
    struct pdpage p;
    pd_page(d, pe_i(e, page), &p);
    struct text t = { 0 }, notes = { 0 };
    const struct obj *an = pd_get(d, p.dict, "Annots");
    tx_f(&notes, "[");
    for (int i = 0; an->t == O_ARR && i < an->n; i++) {  // a note belongs to one page only
        const struct obj *a = pd_at(d, an, i);
        const char *kind = pd_name(pd_get(d, a, "Subtype"));
        if (a->t != O_DICT || !strcmp(kind, "Popup")) continue;
        struct text o = { 0 };
        if (!strcmp(kind,
                "Widget")) {  // two boxes with one value would need changes in the form: the copy is a picture of it
            const struct obj *ap = pd_get(d, a, "AP"), *nr = pd_raw(ap, "N"), *nn = pd_real(d, nr),
                             *as = pd_get(d, a, "AS");
            if (nn->t == O_DICT) nr = as->t == O_NAME ? pd_raw(nn, as->s) : &pd_nil;
            if (nr->t != O_REF) continue;
            tx_f(&o, "<</Type/Annot/Subtype/Stamp/F 4/Rect"), pd_spell(&o, pd_get(d, a, "Rect"), NULL),
                tx_f(&o, "/AP<</N %d 0 R>>>>", nr->ref);
        } else
            pd_with(&o, a, 5,
                (const char *const[]){ "P", NULL, "Popup", NULL, "NM", NULL, "IRT", NULL, "StructParent", NULL });
        tx_f(&notes, "%d 0 R ", pe_new(e, src, o.s, o.n, NULL, 0));
        free(o.s);
    }
    tx_f(&notes, "]");
    struct text res = { 0 }, media = { 0 }, crop = { 0 };
    char turn[12];
    pd_spell(&res, p.res, NULL), pd_spell(&media, pd_up(d, p.dict, "MediaBox"), NULL);
    snprintf(turn, sizeof(turn), "%d", p.turn);
    const struct obj *cb = pd_up(d, p.dict, "CropBox");
    if (cb->t == O_ARR) pd_spell(&crop, cb, NULL);
    pd_with(&t, p.dict, 8,
        (const char *const[]){ "Parent", NULL, "Annots", notes.s, "Resources", p.res->t == O_DICT ? res.s : "<<>>",
            "MediaBox", media.s, "CropBox", crop.s, "Rotate", turn, "StructParents", NULL, "B", NULL });
    int num = pe_new(e, src, t.s, t.n, NULL, 0);
    free(t.s), free(res.s), free(media.s), free(crop.s), free(notes.s);
    return num;
}

void pe_double(struct pdoc *e, const int *list, int n) {
    for (int i = 0; i < n; i++) {  // list grows from left to right
        int at = list[i] + i, num = twin(e, at);
        room_at(e, at + 1, 1);
        e->pg[at + 1] = (struct ppage){ e->pg[at].src, num };
    }
}

// ---- facts about the file -------------------------------------------------------------------------------------------
bool pe_info(struct pdoc *e, const char *key, char *b, int n) {
    struct pdfin *d = e->src[0].d;
    *b = 0;
    const struct obj *o = pd_get(d, pd_get(d, &d->trailer, "Info"), key);
    if (o->t == O_STR) pd_str(o, b, n);
    return *b;
}

void pe_inform(struct pdoc *e, const char *const *kv, int n) {
    struct pdfin *d = e->src[0].d;
    const struct obj *r = pd_raw(&d->trailer, "Info");
    const char *list[24];
    struct text v[12] = { { 0 } }, t = { 0 };
    n = MIN(n, 12);
    for (int i = 0; i < n; i++) {
        list[2 * i] = kv[2 * i], list[2 * i + 1] = NULL;
        if (kv[2 * i + 1] && *kv[2 * i + 1]) tx_say(&v[i], kv[2 * i + 1]), list[2 * i + 1] = v[i].s;
    }
    pd_with(&t, pd_real(d, r), n, list);
    if (r->t == O_REF) pe_put(e, 0, r->ref, t.s, t.n, NULL, 0);
    else {  // the file had none: a place for it in the trailer, which stays there
        int num = pe_new(e, 0, t.s, t.n, NULL, 0), k = d->trailer.t == O_DICT ? d->trailer.n : 0;
        struct obj *a = mem_get(&d->keep, (k + 1) * 2 * sizeof(*a));
        memcpy(a, d->trailer.a, k * 2 * sizeof(*a));
        a[2 * k] = (struct obj){ O_NAME, 4, { .s = "Info" } }, a[2 * k + 1] = (struct obj){ O_REF, 0, { .ref = num } };
        d->trailer = (struct obj){ O_DICT, k + 1, { .a = a } };
    }
    for (int i = 0; i < n; i++) free(v[i].s);
    free(t.s);
}

// ---- the new file ---------------------------------------------------------------------------------------------------
struct place {
    u8 kind;
    u16 idx;
    u32 at;
};  // 1: at in the file, 2: number idx in object stream at

struct pout {
    struct pdoc *e;
    const struct pmade *how;
    int fd;
    u8 *buf;
    size_t nb;
    i64 at;
    int error;
    int **map;
    u8 **page;  // bits: these objects are pages
    int src;    // whose references are being written
    struct {
        int src, num;
    } *q;
    int nq, cq, first;  // objects to write; their new numbers start at first
    struct place *x;
    int nx, cx;
    struct text head, body;  // the object stream that is being filled
    int inside, box[100];
    struct crypt *cr;
    int num;     // the object that is being written, for encryption
    bool plain;  // strings are not encrypted now
    u32 seed[4];
};

static void put_raw(struct pout *o, const void *p, size_t n) {
    const u8 *b = p;
    o->at += n;
    while (n) {
        size_t k = MIN(n, 65536 - o->nb);
        memcpy(o->buf + o->nb, b, k);
        o->nb += k, b += k, n -= k;
        if (o->nb == 65536) {
            for (size_t w = 0; w < o->nb && !o->error;) {
                ssize_t r = write(o->fd, o->buf + w, o->nb - w);
                if (r <= 0) o->error = errno ? errno : EIO;
                else w += r;
            }
            o->nb = 0;
        }
    }
}

static void put_flush(struct pout *o) {
    for (size_t w = 0; w < o->nb && !o->error;) {
        ssize_t r = write(o->fd, o->buf + w, o->nb - w);
        if (r <= 0) o->error = errno ? errno : EIO;
        else w += r;
    }
    o->nb = 0;
}

static void put_s(struct pout *o, const char *s) { put_raw(o, s, strlen(s)); }

static int number(struct pout *o) {  // a new one
    if (o->nx + 1 >= o->cx) {
        o->cx = o->cx * 2 + 1000;
        if (!(o->x = realloc(o->x, o->cx * sizeof(*o->x)))) abort();
        memset(o->x + o->nx, 0, (o->cx - o->nx) * sizeof(*o->x));
    }
    o->x[o->nx] = (struct place){ 0 };
    return o->nx++;
}

static bool known(const struct pdfin *d, int num) {
    if (num <= 0) return false;
    if (num < d->nx && d->x[num].kind) return true;
    int a = 0, z = d->nch;
    while (a < z) {
        int m = (a + z) / 2;
        if (d->ch[m]->num < num) a = m + 1;
        else z = m;
    }
    return a < d->nch && d->ch[a]->num == num;
}

static int map_ref(void *arg, int num) {
    struct pout *o = arg;
    const struct pdfin *d = o->e->src[o->src].d;
    int top = MAX(d->top, d->nx);
    if (num <= 0 || num >= top || !known(d, num)) return 0;
    if (o->map[o->src][num]) return o->map[o->src][num];
    if (o->page[o->src][num / 8] >> num % 8 & 1) return 0;  // a page that is not in the new file
    if (o->nq == o->cq) {
        o->cq = o->cq * 2 + 1000;
        if (!(o->q = realloc(o->q, o->cq * sizeof(*o->q)))) abort();
    }
    o->q[o->nq].src = o->src, o->q[o->nq].num = num, o->nq++;
    return o->map[o->src][num] = number(o);
}

static void aes_start(struct pout *o, br_aes_ct64_cbcenc_keys *a, u8 *iv, int num) {
    u8 key[32];
    int k = pd_objkey(o->cr, num, 0, true, key);
    br_aes_ct64_cbcenc_init(a, key, k);
    getrandom(iv, 16, 0);
}

static void put_text(void *arg, struct text *t, const char *b, int n) {
    struct pout *o = arg;
    if (!o->cr || o->plain || o->cr->str_none) {
        tx_str(t, b, n);
        return;
    }
    u8 key[32], *c = malloc(n + 32);
    if (!c) abort();
    if (o->cr->str_aes) {
        br_aes_ct64_cbcenc_keys a;
        u8 iv[16];
        aes_start(o, &a, iv, o->num);
        memcpy(c, iv, 16), memcpy(c + 16, b, n);
        int pad = 16 - n % 16;
        memset(c + 16 + n, pad, pad);
        br_aes_ct64_cbcenc_run(&a, iv, c + 16, n + pad);
        tx_str(t, c, 16 + n + pad);
    } else {
        int k = pd_objkey(o->cr, o->num, 0, false, key);
        pd_rc4(key, k, (const u8 *)b, c, n);
        tx_str(t, c, n);
    }
    free(c);
}

static void begin(struct pout *o, int num) {
    char b[32];
    o->x[num] = (struct place){ 1, 0, (u32)o->at };
    if (o->at > 0xFFFFFFF0) o->error = EFBIG;
    snprintf(b, sizeof(b), "%d 0 obj\n", num);
    put_s(o, b);
}

struct squeeze {  // deflates into the file, encrypting on the way
    struct pout *o;
    tdefl_compressor *z;
    br_aes_ct64_cbcenc_keys aes;
    u8 iv[16], left[16];
    int nl;
    struct prc4 rc;
    bool crypt;
};

static void cipher(struct squeeze *s, const u8 *b, size_t n) {
    struct pout *o = s->o;
    if (!s->crypt) {
        put_raw(o, b, n);
        return;
    }
    u8 t[4096];
    while (n) {
        if (o->cr->stm_aes) {
            size_t k = MIN(n, sizeof(t) - s->nl), all = s->nl + k, full = all / 16 * 16;
            memcpy(t, s->left, s->nl), memcpy(t + s->nl, b, k);
            br_aes_ct64_cbcenc_run(&s->aes, s->iv, t, full);
            put_raw(o, t, full);
            s->nl = all - full, memcpy(s->left, t + full, s->nl);
            b += k, n -= k;
        } else {
            size_t k = MIN(n, sizeof(t));
            pd_rc4_run(&s->rc, b, t, k);
            put_raw(o, t, k);
            b += k, n -= k;
        }
    }
}

static mz_bool squeezed(const void *b, int n, void *arg) {
    cipher(arg, b, n);
    return MZ_TRUE;
}

// dict: without Length and without its end; returns after "endobj". from or b: the bytes; pack: deflate them
static void put_stream(struct pout *o, int num, const struct text *dict, struct flow *from, const void *b, size_t n,
    bool pack, bool secret) {
    begin(o, num);
    put_raw(o, dict->s, dict->n);
    if (pack) put_s(o, "/Filter/FlateDecode");
    put_s(o, "/Length ");
    i64 hole = o->at;
    put_s(o, "0000000000>>stream\n");
    struct squeeze *s = calloc(1, sizeof(*s));
    if (!s) abort();
    s->o = o, s->crypt = o->cr && secret && !o->cr->stm_none;
    i64 at = o->at;
    if (s->crypt && o->cr->stm_aes) {
        aes_start(o, &s->aes, s->iv, num);
        put_raw(o, s->iv, 16);
    } else if (s->crypt) {
        u8 key[32];
        int k = pd_objkey(o->cr, num, 0, false, key);
        pd_rc4_key(&s->rc, key, k);
    }
    if (pack) {
        if (!(s->z = malloc(sizeof(*s->z)))) abort();
        tdefl_init(s->z, squeezed, s, TDEFL_WRITE_ZLIB_HEADER | 300);
    }
    u8 *t = from ? malloc(16384) : NULL;
    if (from && !t) abort();
    while (!o->error) {
        int k = 0;
        if (from) k = from->read(from, t, 16384);
        else k = MIN(n, 1 << 20), n -= k;
        if (k <= 0) break;
        if (pack) tdefl_compress_buffer(s->z, from ? t : b, k, TDEFL_NO_FLUSH);
        else cipher(s, from ? t : b, k);
        if (!from) b = (const u8 *)b + k;
    }
    if (pack) tdefl_compress_buffer(s->z, "", 0, TDEFL_FINISH);
    if (s->crypt && o->cr->stm_aes) {
        int pad = 16 - s->nl;
        memset(s->left + s->nl, pad, pad);
        br_aes_ct64_cbcenc_run(&s->aes, s->iv, s->left, 16);
        put_raw(o, s->left, 16);
    }
    i64 len = o->at - at;
    char l[24];
    snprintf(l, sizeof(l), "%010lld", (long long)len);
    if (hole >= o->at - (i64)o->nb) memcpy(o->buf + o->nb - (o->at - hole), l, MIN(10, (int)(o->at - hole)));
    else {
        put_flush(o);
        if (!o->error && pwrite(o->fd, l, 10, hole) != 10) o->error = errno;
    }
    put_s(o, "\nendstream\nendobj\n");
    free(s->z), free(s), free(t);
}

static void close_box(struct pout *o) {  // the object stream is full
    if (!o->inside) return;
    int num = number(o);
    struct text d = { 0 };
    tx_f(&d, "<</Type/ObjStm/N %d/First %zu", o->inside, o->head.n);
    for (int i = 0; i < o->inside; i++) o->x[o->box[i]].at = num;
    tx_add(&o->head, o->body.s, o->body.n);
    put_stream(o, num, &d, NULL, o->head.s, o->head.n, true, true);
    o->head.n = o->body.n = 0, o->inside = 0;
    free(d.s);
}

static void put_object(struct pout *o, int num, const struct text *t) {  // anything but a stream
    tx_f(&o->head, "%d %zu ", num, o->body.n);
    tx_add(&o->body, t->s, t->n), tx_add(&o->body, "\n", 1);
    o->x[num] = (struct place){ 2, o->inside, 0 }, o->box[o->inside++] = num;
    if (o->inside == 100 || o->body.n > 60000) close_box(o);
}

static void crypt_new(struct crypt *c, const char *user, const char *owner, int allow) {  // AES with 256 bits
    memset(c, 0, sizeof(*c));
    c->v = 5, c->r = 6, c->n = 32, c->stm_aes = c->str_aes = c->meta = true;
    c->p = (i32)(0xFFFFF0C0u | (allow & (PD_PRINT | PD_EDIT | PD_COPY | PD_NOTES | PD_FILL | PD_PAGES)) |
        (allow & PD_PRINT ? 2048 : 0) | 512);
    getrandom(c->key, 32, 0);
    int un = MIN(strlen(user), 127), on = MIN(strlen(owner), 127);
    u8 h[32], iv[16] = { 0 };
    br_aes_ct64_cbcenc_keys a;
    getrandom(c->u + 32, 16, 0);
    pd_hash6((const u8 *)user, un, c->u + 32, NULL, c->u);
    pd_hash6((const u8 *)user, un, c->u + 40, NULL, h);
    memcpy(c->ue, c->key, 32), br_aes_ct64_cbcenc_init(&a, h, 32), br_aes_ct64_cbcenc_run(&a, iv, c->ue, 32);
    getrandom(c->o + 32, 16, 0);
    pd_hash6((const u8 *)owner, on, c->o + 32, c->u, c->o);
    pd_hash6((const u8 *)owner, on, c->o + 40, c->u, h);
    memset(iv, 0, 16), memcpy(c->oe, c->key, 32), br_aes_ct64_cbcenc_init(&a, h, 32),
        br_aes_ct64_cbcenc_run(&a, iv, c->oe, 32);
}

static void crypt_text(struct text *t, const struct crypt *c) {
    int n = c->v == 5 ? 48 : 32;
    tx_f(t, "<</Filter/Standard/V %d/R %d/Length %d/P %d/O", c->v, c->r, c->n * 8, c->p), tx_str(t, c->o, n),
        tx_f(t, "/U"), tx_str(t, c->u, n);
    if (c->v >= 4) {
        const char *stm = c->stm_none ? "Identity" : "StdCF", *str = c->str_none ? "Identity" : "StdCF";
        bool two = !c->stm_none && !c->str_none && c->stm_aes != c->str_aes;
        const char *aes = c->v == 5 ? "AESV3" : "AESV2";
        tx_f(t, "/CF<</StdCF<</CFM/%s/AuthEvent/DocOpen/Length %d>>",
            (c->stm_none ? c->str_aes : c->stm_aes) ? aes : "V2", c->n);
        if (two) tx_f(t, "/Str2<</CFM/%s/AuthEvent/DocOpen/Length %d>>", c->str_aes ? aes : "V2", c->n);
        tx_f(t, ">>/StmF/%s/StrF/%s", stm, two ? "Str2" : str);
    }
    if (c->v == 5) {
        u8 b[16], iv[16] = { 0 };
        for (int i = 0; i < 8; i++) b[i] = i < 4 ? (u32)c->p >> 8 * i : 255;
        b[8] = c->meta ? 'T' : 'F', memcpy(b + 9, "adb", 3), getrandom(b + 12, 4, 0);
        br_aes_ct64_cbcenc_keys a;
        br_aes_ct64_cbcenc_init(&a, c->key, 32), br_aes_ct64_cbcenc_run(&a, iv, b, 16);
        tx_f(t, "/OE"), tx_str(t, c->oe, 32), tx_f(t, "/UE"), tx_str(t, c->ue, 32), tx_f(t, "/Perms"), tx_str(t, b, 16);
    }
    if (!c->meta) tx_f(t, "/EncryptMetadata false");
    tx_f(t, ">>");
}

static void stamp_time(char *b, int n) {
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    int off = m.tm_gmtoff / 60, k = strftime(b, n, "(D:%Y%m%d%H%M%S", &m);
    if (!off) snprintf(b + k, n - k, "Z)");
    else snprintf(b + k, n - k, "%c%02d'%02d')", off < 0 ? '-' : '+', abs(off) / 60, abs(off) % 60);
}

void pe_now(char *b, int n) { stamp_time(b, n); }

static bool fewer(struct pout *o, int num, const struct obj *s);

static void write_one(struct pout *o, int src, int num, int to) {
    struct pdfin *d = o->e->src[src].d;
    if (d->work.all > 1000000) pd_trim(d);
    struct spell how = { o, map_ref, put_text };
    const struct obj *v = pd_load(d, num);
    struct text t = { 0 };
    o->src = src, o->num = to;
    if (v->t != O_STREAM) {
        o->plain = true;
        pd_spell(&t, v, &how);
        put_object(o, to, &t);
        free(t.s);
        return;
    }
    if (o->how->dots && fewer(o, to, v)) return;
    const struct obj *di = &v->st->dict, *fl = pd_get(d, v, "Filter"), *dp = pd_get(d, v, "DecodeParms");
    bool crypt = pd_is(fl, "Crypt") || (fl->t == O_ARR && pd_is(pd_at(d, fl, 0), "Crypt")),
         meta = pd_is(pd_get(d, v, "Type"), "Metadata");
    bool secret = !(meta && o->cr && !o->cr->meta), pack = fl->t == O_NULL && !meta && v->st->len > 60;
    o->plain = false;
    tx_f(&t, "<<");
    for (int i = 0; i < di->n; i++) {
        const char *k = di->a[2 * i].s;
        if (!strcmp(k, "Length") || di->a[2 * i + 1].t == O_NULL ||
            (crypt && (!strcmp(k, "Filter") || !strcmp(k, "DecodeParms"))))
            continue;
        tx_name(&t, k), tx_f(&t, " "), pd_spell(&t, &di->a[2 * i + 1], &how);
    }
    if (crypt && fl->t == O_ARR && fl->n > 1) {  // the way it was encrypted goes, the rest stays
        for (int w = 0; w < 2; w++) {
            const struct obj *a = w ? dp : fl;
            if (a->t != O_ARR) continue;
            tx_f(&t, w ? "/DecodeParms[" : "/Filter[");
            for (int i = 1; i < a->n; i++) pd_spell(&t, &a->a[i], &how), tx_f(&t, " ");
            tx_f(&t, "]");
        }
    }
    struct flow *f = pd_straight(d, v);
    if (f) put_stream(o, to, &t, f, NULL, 0, pack, secret), flow_close(f);
    else put_stream(o, to, &t, NULL, "", 0, false, secret);
    free(t.s);
}

static bool fewer(
    struct pout *o, int num, const struct obj *s) {  // a large picture gets smaller; false: it stays as it is
    struct pdfin *d = o->e->src[o->src].d;
    int w, h;
    if (!pd_is(pd_get(d, s, "Subtype"), "Image") || !pic_size(d, s, &w, &h)) return false;
    const struct obj *im = pd_get(d, s, "ImageMask"), *cs = pd_get(d, s, "ColorSpace");
    if ((im->t == O_BOOL && im->v) || pd_int(pd_get(d, s, "BitsPerComponent"), 8) < 8 ||
        pd_get(d, s, "Mask")->t == O_ARR)
        return false;
    if (cs->t == O_ARR && pd_is(pd_at(d, cs, 0), "Indexed")) return false;
    int most = o->how->dots * 11.7f, big = MAX(w, h);
    if (s->st->len < 20000 || (i64)w * h < 40000) return false;
    float k = big > most ? (float)most / big : 1;
    int nw = MAX(1, (int)(w * k)), nh = MAX(1, (int)(h * k));
    struct mem m = { 0 };
    struct cspace *cache = NULL;
    struct source *q = src_open(d, &m, &cache, s, &pd_nil, big / most > 1 ? big / most : 1, false);
    if (!q || q->alpha || (q->n != 1 && q->n != 3)) {
        src_close(q), mem_free(&m);
        return false;
    }
    struct image *im2 = image_new(nw, nh);
    u8 *row = malloc((size_t)q->w * q->n);
    u32 *sum = calloc((size_t)nw * 4, 4);
    if (!im2 || !row || !sum) abort();
    int y = 0, at = 0;
    for (; at < q->h && q->row(q, row); at++) {  // the middle of the dots that become one
        int ny = (i64)at * nh / q->h;
        if (ny != y) {
            for (int x = 0; x < nw; x++) {
                u32 *c = sum + 4 * x, n = MAX(c[3], 1);
                im2->px[(size_t)y * im2->w + x] = 0xFF000000 | c[0] / n << 16 | c[1] / n << 8 | c[2] / n;
            }
            memset(sum, 0, (size_t)nw * 16), y = ny;
        }
        for (int x = 0; x < q->w; x++) {
            u32 *c = sum + 4 * (int)((i64)x * nw / q->w);
            const u8 *p = row + x * q->n;
            c[0] += p[0], c[1] += p[q->n == 3], c[2] += p[q->n == 3 ? 2 : 0], c[3]++;
        }
    }
    for (int x = 0; x < nw && y < nh; x++) {
        u32 *c = sum + 4 * x, n = MAX(c[3], 1);
        im2->px[(size_t)y * im2->w + x] = 0xFF000000 | c[0] / n << 16 | c[1] / n << 8 | c[2] / n;
    }
    bool ok = at == q->h;
    src_close(q), free(row), free(sum), mem_free(&m);
    size_t n = 0;
    u8 *jpeg = ok ? image_jpeg(im2, 80, &n) : NULL;
    image_free(im2);
    if (!jpeg || n >= s->st->len) {
        free(jpeg);
        return false;
    }
    struct spell how = { o, map_ref, put_text };
    struct text t = { 0 };
    o->plain = false;
    tx_f(&t,
        "<</Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/DCTDecode", nw,
        nh);
    const struct obj *sm = pd_raw(s, "SMask");
    if (sm->t == O_REF) tx_f(&t, "/SMask "), pd_spell(&t, sm, &how);
    put_stream(o, num, &t, NULL, jpeg, n, false, true);
    free(t.s), free(jpeg);
    return true;
}

static void write_page(struct pout *o, int src, int num, int to, int parent) {
    struct pdfin *d = o->e->src[src].d;
    struct spell how = { o, map_ref, put_text };
    static const char *const UP[] = { "Resources", "MediaBox", "CropBox", "Rotate" };
    const struct obj *p = pd_load(d, num);
    struct text t = { 0 };
    o->src = src, o->plain = true;
    tx_f(&t, "<</Type/Page/Parent %d 0 R", parent);
    for (int i = 0; p->t == O_DICT && i < p->n; i++) {
        const char *k = p->a[2 * i].s;
        if (!strcmp(k, "Type") || !strcmp(k, "Parent") || !strcmp(k, "Thumb") || !strcmp(k, "B") ||
            p->a[2 * i + 1].t == O_NULL)
            continue;
        tx_name(&t, k), tx_f(&t, " "), pd_spell(&t, &p->a[2 * i + 1], &how);
    }
    for (int i = 0; i < 4; i++) {
        const struct obj *v = pd_get(d, p, UP[i])->t == O_NULL ? pd_up(d, p, UP[i]) : &pd_nil;
        if (v->t != O_NULL) tx_name(&t, UP[i]), tx_f(&t, " "), pd_spell(&t, v, &how);
        else if (!i && pd_get(d, p, UP[0])->t == O_NULL) tx_f(&t, "/Resources<<>>");
        else if (i == 1 && pd_get(d, p, UP[1])->t == O_NULL) tx_f(&t, "/MediaBox[0 0 612 792]");
    }
    tx_f(&t, ">>");
    put_object(o, to, &t);
    free(t.s);
}

static void form_out(struct pout *o, struct text *t, const struct ppage *pg, int n,
    int only) {  // the fields that are on the pages of the new file
    struct {
        int src, num;
    } *root = NULL;
    int nr = 0, cr = 0, from = -1;
    for (int i = 0; i < n; i++) {
        if (only >= 0 && pg[i].src != only) continue;
        struct pdfin *d = o->e->src[pg[i].src].d;
        if (d->work.all > 1000000) pd_trim(d);
        const struct obj *an = pd_get(d, pd_load(d, pg[i].num), "Annots");
        for (int k = 0; an->t == O_ARR && k < an->n; k++) {
            const struct obj *a = pd_at(d, an, k);
            if (an->a[k].t != O_REF || !pd_is(pd_get(d, a, "Subtype"), "Widget")) continue;
            int num = an->a[k].ref;
            for (int up = 0; up < 40; up++) {
                const struct obj *pa = pd_raw(pd_load(d, num), "Parent");
                if (pa->t != O_REF || pd_load(d, pa->ref)->t != O_DICT) break;
                num = pa->ref;
            }
            int j = nr - 1;
            while (j >= 0 && (root[j].num != num || root[j].src != pg[i].src)) j--;
            if (j >= 0) continue;
            if (nr == cr && !(root = realloc(root, (cr = cr * 2 + 50) * sizeof(*root)))) abort();
            root[nr].src = pg[i].src, root[nr++].num = num;
            if (from < 0) from = pg[i].src;
        }
    }
    if (nr) {
        struct pdfin *d = o->e->src[from].d;
        const struct obj *f = pd_get(d, pd_get(d, &d->trailer, "Root"), "AcroForm");
        struct spell how = { o, map_ref, put_text };
        bool changed = d->nch > 0;
        tx_f(t, "/AcroForm<</Fields[");
        for (int i = 0; i < nr; i++) o->src = root[i].src, tx_f(t, "%d 0 R ", map_ref(o, root[i].num));
        tx_f(t, "]"), o->src = from;
        for (int i = 0; f->t == O_DICT && i < f->n; i++) {
            const char *k = f->a[2 * i].s;
            if (!strcmp(k, "Fields") || f->a[2 * i + 1].t == O_NULL || (changed && !strcmp(k, "XFA"))) continue;
            tx_name(t, k), tx_f(t, " "), pd_spell(t, &f->a[2 * i + 1], &how);
        }
        tx_f(t, ">>");
    }
    free(root);
}

bool pe_save(struct pdoc *e, const char *path, const struct pmade *how, char *err, int nerr) {
    static const struct pmade NONE;
    if (!how) how = &NONE;
    struct pout *o = calloc(1, sizeof(*o));
    struct ppage *pg = NULL;
    int n = how->list ? how->n : e->npg;
    char tmp[PATH_MAX], now[40];
    struct stat st;
    if (!o || !(pg = malloc(MAX(n, 1) * sizeof(*pg)))) abort();
    for (int i = 0; i < n; i++) pg[i] = e->pg[how->list ? how->list[i] : i];
    if (!n) return snprintf(err, nerr, "There are no pages"), free(pg), free(o), false;
    char real[PATH_MAX];
    if (realpath(path, real)) path = real;  // a link stays a link
    snprintf(tmp, sizeof(tmp), "%.4000s.%d.part", path, getpid());
    o->e = e, o->how = how;
    o->fd = open(tmp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, stat(path, &st) ? 0644 : st.st_mode & 0777);
    if (o->fd < 0) return snprintf(err, nerr, "%s", strerror(errno)), free(pg), free(o), false;
    o->buf = malloc(65536), o->map = calloc(e->nsrc, sizeof(*o->map)), o->page = calloc(e->nsrc, sizeof(*o->page));
    if (!o->buf || !o->map || !o->page) abort();
    struct crypt fresh, *old = e->src[0].d->cr;
    if (how->user || how->owner) {
        char rnd[33];
        u8 r[16];
        getrandom(r, 16, 0);
        for (int i = 0; i < 16; i++) snprintf(rnd + 2 * i, 3, "%02x", r[i]);
        crypt_new(&fresh, how->user ? how->user : "",
            how->owner && *how->owner                                    ? how->owner
                : how->user && *how->user && (how->allow & 1340) == 1340 ? how->user
                                                                         : rnd,
            how->allow);
        o->cr = &fresh;
    } else if (old && !how->open) o->cr = old;
    // numbers: 0, the catalogue, the root of the pages, facts, and all pages
    enum { CAT = 1, ROOT, INFO };
    for (int i = 0; i < 4; i++) number(o);
    bool all0 = !how->list, order = !how->list;  // all pages of the first file are there; in their order
    for (int i = 0; i < e->nsrc; i++) {
        struct pdfin *d = e->src[i].d;
        int top = MAX(d->top, d->nx) + 1;
        o->map[i] = calloc(top, sizeof(int)), o->page[i] = calloc(top / 8 + 1, 1);
        if (!o->map[i] || !o->page[i]) abort();
        for (int k = 0; k < d->npage; k++)
            if (d->page[k] < top) o->page[i][d->page[k] / 8] |= 1 << d->page[k] % 8;
    }
    int first = o->nx, many = n > 300 ? (n + 99) / 100 : 0;  // a tree with one more level when there are many
    for (int i = 0; i < n; i++) {
        int *m = &o->map[pg[i].src][pg[i].num], num = number(o);
        if (!*m) *m = num;
    }
    int nodes = o->nx;
    for (int i = 0; i < many; i++) number(o);
    o->first = o->nx;
    int at0 = 0;
    for (int i = 0; i < n; i++)
        if (!pg[i].src) order &= at0 < e->src[0].d->npage && e->src[0].d->page[at0] == pg[i].num, at0++;
    {
        // was the first file read with this many pages?
        int have = 0;
        struct pdfin *d = e->src[0].d;
        for (int k = 0; k < d->npage; k++) have += o->map[0][d->page[k]] || (d->page[k] >= d->nx);
        all0 &= have >= d->npage, order &= all0 && at0 == n;
    }
    put_s(o, "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    struct spell sp = { o, map_ref, put_text };
    struct pdfin *d0 = e->src[0].d;
    struct text t = { 0 };
    // the catalogue
    const struct obj *cat = pd_get(d0, &d0->trailer, "Root");
    o->src = 0, o->plain = true;
    tx_f(&t, "<</Type/Catalog/Pages %d 0 R", ROOT);
    bool ext = how->list;
    for (int i = 0; cat->t == O_DICT && i < cat->n; i++) {
        const char *k = cat->a[2 * i].s;
        const struct obj *v = &cat->a[2 * i + 1];
        static const char *const KEEP[] = { "ViewerPreferences", "PageMode", "PageLayout", "OCProperties", "Lang",
            "OutputIntents", "Version", "Extensions", "Names", "Dests", "URI", "Collection" },
                                 *const WHOLE[] = { "StructTreeRoot", "MarkInfo", "Outlines", "OpenAction", "AA",
                                     "Threads", "Metadata" };
        bool on = false;
        for (int q = 0; q < (int)LEN(KEEP); q++)
            on |= !strcmp(k, KEEP[q]) && (!ext || (strcmp(k, "Names") && strcmp(k, "Dests") && strcmp(k, "PageMode")));
        for (int q = 0; q < (int)LEN(WHOLE); q++) on |= !ext && !strcmp(k, WHOLE[q]) && (all0 || q >= 2);
        if (!strcmp(k, "PageLabels")) on = order;
        if (!strcmp(k, "Metadata") && d0->nch) {  // facts may be others now
            const struct obj *in = pd_raw(&d0->trailer, "Info");
            for (int q = 0; q < d0->nch; q++) on &= in->t != O_REF || d0->ch[q]->num != in->ref;
        }
        if (!strcmp(k, "Version") && v->t == O_NAME && strcmp(v->s, "1.7") < 0) on = false;
        if (on) tx_name(&t, k), tx_f(&t, " "), pd_spell(&t, v, &sp);
    }
    form_out(o, &t, pg, n, -1);
    tx_f(&t, ">>");
    put_object(o, CAT, &t);
    // facts
    t.n = 0, o->src = 0;
    stamp_time(now, sizeof(now));
    const struct obj *info = pd_get(d0, &d0->trailer, "Info");
    tx_f(&t, "<<");
    for (int i = 0; info->t == O_DICT && i < info->n; i++) {
        const char *k = info->a[2 * i].s;
        if (!strcmp(k, "ModDate") || !strcmp(k, "Producer") || info->a[2 * i + 1].t == O_NULL) continue;
        tx_name(&t, k), tx_f(&t, " "), pd_spell(&t, &info->a[2 * i + 1], &sp);
    }
    tx_f(&t, "/ModDate%s/Producer(Vectra)>>", now);
    put_object(o, INFO, &t);
    // the tree of pages
    t.n = 0;
    tx_f(&t, "<</Type/Pages/Count %d/Kids[", n);
    for (int i = 0; i < (many ? many : n); i++) tx_f(&t, "%d 0 R ", (many ? nodes : first) + i);
    tx_f(&t, "]>>"), put_object(o, ROOT, &t);
    for (int i = 0; i < many; i++) {
        t.n = 0;
        int k = MIN(100, n - i * 100);
        tx_f(&t, "<</Type/Pages/Parent %d 0 R/Count %d/Kids[", ROOT, k);
        for (int j = 0; j < k; j++) tx_f(&t, "%d 0 R ", first + i * 100 + j);
        tx_f(&t, "]>>"), put_object(o, nodes + i, &t);
    }
    bool stop = false;
    for (int i = 0; i < n && !o->error && !stop; i++) {
        write_page(o, pg[i].src, pg[i].num, first + i, many ? nodes + i / 100 : ROOT);
        stop = how->stop && *how->stop;
    }
    for (int i = 0; i < o->nq && !o->error && !stop; i++) {
        write_one(o, o->q[i].src, o->q[i].num, o->map[o->q[i].src][o->q[i].num]);
        if (how->done) *how->done = 1000 * (i64)i / MAX(o->nq, 1);
        stop = how->stop && *how->stop;
    }
    close_box(o);
    // passwords
    int crypt = 0;
    if (o->cr) {
        crypt = number(o), begin(o, crypt);
        t.n = 0, crypt_text(&t, o->cr);
        put_raw(o, t.s, t.n), put_s(o, "\nendobj\n");
    }
    // where everything is
    int xn = number(o);
    o->x[xn] = (struct place){ 1, 0, (u32)o->at };
    i64 start = o->at;
    u8 *x = malloc((size_t)o->nx * 8), prev[7] = { 0 }, id[32];
    if (!x) abort();
    for (int i = 0; i < o->nx; i++) {
        const struct place *p = &o->x[i];
        u8 r[7] = { p->kind, p->at >> 24, p->at >> 16, p->at >> 8, p->at, p->idx >> 8, p->idx };
        if (!i) r[5] = r[6] = 255;
        x[8 * i] = 2;
        for (int k = 0; k < 7; k++) x[8 * i + 1 + k] = r[k] - prev[k];
        memcpy(prev, r, 7);
    }
    getrandom(id, 32, 0);
    t.n = 0;
    tx_f(&t, "<</Type/XRef/Size %d/W[1 4 2]/Root %d 0 R/Info %d 0 R/DecodeParms<</Predictor 12/Columns 7>>/ID[", o->nx,
        CAT, INFO);
    if (o->cr && o->cr == old) tx_str(&t, old->id, old->idn);
    else tx_str(&t, id, 16);
    tx_str(&t, id + 16, 16), tx_f(&t, "]");
    if (crypt) tx_f(&t, "/Encrypt %d 0 R", crypt);
    if (o->cr == &fresh) memcpy(fresh.id, id, 16), fresh.idn = 16;
    put_stream(o, xn, &t, NULL, x, (size_t)o->nx * 8, true, false);
    t.n = 0;
    tx_f(&t, "startxref\n%lld\n%%%%EOF\n", (long long)start);
    put_raw(o, t.s, t.n), put_flush(o);
    if (!o->error && !stop && fsync(o->fd)) o->error = errno;
    close(o->fd);
    if (!o->error && !stop && rename(tmp, path)) o->error = errno;
    bool ok = !o->error && !stop;
    if (!ok) unlink(tmp);
    if (stop) snprintf(err, nerr, "Stopped");
    else if (o->error) snprintf(err, nerr, "%s", o->error == ENOSPC ? "The disk is full" : strerror(o->error));
    for (int i = 0; i < e->nsrc; i++) free(o->map[i]), free(o->page[i]), pd_trim(e->src[i].d);
    free(x), free(t.s), free(o->map), free(o->page), free(o->q), free(o->x), free(o->head.s), free(o->body.s),
        free(o->buf), free(pg), free(o);
    return ok;
}
