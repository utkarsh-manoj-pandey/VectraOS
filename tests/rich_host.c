// SPDX-License-Identifier: GPL-3.0-or-later
// Random editing of rich text: after every step the document must be consistent, and undoing everything must give back
// the beginning.
//   tools/dev/ctest.sh tests/rich_host.c [SEED] [SECONDS]
#include "aura.h"
#include "rich.h"
#include <time.h>

static u32 rs;

static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return n ? rs % n : 0;
}

static u64 hash_(u64 h, const void *p, size_t n) {
    const u8 *b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

static u64 print_(struct rdoc *d) {  // fingerprint of everything a user can see
    u64 h = 0xcbf29ce484222325ull;
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        h = hash_(h, p->s, p->n);
        for (int r = 0; r < p->nr; r++) h = hash_(h, &p->r[r], sizeof(p->r[r]));
        struct pattr a = p->a;
        h = hash_(h, &a.style, 8);
        h = hash_(h, &a.left, 24);
        h = hash_(h, &a.shade, sizeof(a.shade));
        h = hash_(h, &a.tbl, 4);
        h = hash_(h, &a.row, 8);
    }
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->a.tbl) {
            struct rtable *t = rd_table(d, d->p[i]->a.tbl);
            if (t) {
                h = hash_(h, &t->ncol, 4);
                h = hash_(h, t->w, t->ncol * 4);
                h = hash_(h, &t->lines, 1);
            }
        }
    return h;
}

static int step;
static const char *op;
#define NEED(C, ...)                                    \
    do {                                                \
        if (!(C)) {                                     \
            printf("step %d (%s): %s: ", step, op, #C); \
            printf(__VA_ARGS__);                        \
            puts("");                                   \
            abort();                                    \
        }                                               \
    } while (0)
static bool edge(const struct para *p, int i) { return i == 0 || i == p->n || (p->s[i] & 0xC0) != 0x80; }

static void check(struct rdoc *d) {
    NEED(d->np > 0, "empty");
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        int n = 0;
        NEED(p->nr > 0, "par %d", i);
        for (int r = 0; r < p->nr; r++) {
            n += p->r[r].n;
            NEED(p->nr == 1 || p->r[r].n > 0, "par %d run %d", i, r);
            NEED(p->r[r].a.font < d->nfont && p->r[r].a.pic <= d->npic && p->r[r].a.link <= d->nlink, "par %d", i);
        }
        NEED(n == p->n, "par %d: %d of %d", i, n, p->n);
        NEED(!p->s[p->n] && strlen(p->s) == (size_t)p->n, "par %d", i);
        NEED(!memchr(p->s, '\n', p->n), "par %d", i);
        int at = 0;
        for (int r = 0; r < p->nr; r++) {
            NEED(edge(p, at), "par %d: run inside a letter", i);
            at += p->r[r].n;
        }
        NEED(p->a.style < d->nst, "par %d", i);
        if (p->a.tbl) {
            struct rtable *t = rd_table(d, p->a.tbl);
            NEED(t, "par %d", i);
            NEED(p->a.col + MAX(1, p->a.span) <= t->ncol, "par %d: col %d+%d of %d", i, p->a.col, p->a.span, t->ncol);
            if (i && d->p[i - 1]->a.tbl == p->a.tbl) {
                struct pattr *b = &d->p[i - 1]->a;
                NEED(b->row < p->a.row || (b->row == p->a.row && b->col <= p->a.col), "par %d: order %d/%d after %d/%d",
                    i, p->a.row, p->a.col, b->row, b->col);
            }
        }
    }
    for (int i = 1; i < d->np; i++) {
        u32 t = d->p[i]->a.tbl;
        if (t && t != d->p[i - 1]->a.tbl)
            for (int k = 0; k < i; k++) NEED(d->p[k]->a.tbl != t, "table %u is in two pieces", t);
        if (t && t == d->p[i - 1]->a.tbl) NEED(d->p[i]->a.row - d->p[i - 1]->a.row <= 1, "par %d: a row is missing", i);
    }
    NEED(!d->p[d->np - 1]->a.tbl, "a table at the end");
    struct rpos q[2] = { d->c, d->a };
    for (int k = 0; k < 2; k++) {
        NEED(q[k].p >= 0 && q[k].p < d->np, "%d: %d of %d", k, q[k].p, d->np);
        struct para *p = d->p[q[k].p];
        NEED(q[k].i >= 0 && q[k].i <= p->n && edge(p, q[k].i), "%d: %d of %d", k, q[k].i, p->n);
    }
    rd_layout(d);
    float bottom = 0;
    NEED(d->npages > 0, "pages");
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        NEED(p->nl > 0, "par %d has no lines", i);
        int at = 0;
        for (int l = 0; l < p->nl; l++) {
            struct rline *x = &p->l[l];
            NEED(x->a == at && x->b >= x->a, "par %d line %d: %d..%d after %d", i, l, x->a, x->b, at);
            NEED(isfinite(x->y) && x->h > 0 && isfinite(x->x), "par %d line %d", i, l);
            at = x->b;
            if (d->ph > 0) NEED(x->y >= -1 && rd_page_of(d, x->y) < d->npages, "par %d line %d: y %f", i, l, x->y);
            bottom = MAX(bottom, x->y + x->h);
        }
        NEED(at == p->n, "par %d: lines end at %d of %d", i, at, p->n);
    }
    struct rect c = rd_caret(d);
    NEED(isfinite(c.x) && isfinite(c.y) && c.h > 0, "caret");
    struct rpos h = rd_hit(d, c.x + 0.01f, c.y + c.h / 2);
    NEED(h.p >= 0 && h.p < d->np && h.i <= d->p[h.p]->n, "hit");
}

static struct rpos any(struct rdoc *d) {
    int p = rnd(d->np), i = rnd(d->p[p]->n + 1);
    while (i && !edge(d->p[p], i)) i--;
    return (struct rpos){ p, i };
}

static const char *const WORDS[] = { "a", "the quick brown fox ", "Größe ", "日本語", "- ", "1. ", "# ", "[] ", "> ",
    " ", "\n", "one\ntwo\nthree", "\t", "e\xCC\x81", "Supercalifragilisticexpialidocious", "\xF0\x9F\x98\x80", ".",
    "\n\n", "x\vy" };
static int pic;

static void act(struct rdoc *d) {
    struct cattr v = { .col = rnd(2) ? RGB(rnd(0x1000000)) : 0,
        .hi = rnd(2) ? RGB(rnd(0x1000000)) : 0,
        .size = 8 + rnd(80),
        .font = rnd(d->nfont),
        .fl = rnd(64),
        .link = rnd(d->nlink + 1) };
    struct pattr a = { .style = rnd(d->nst),
        .align = rnd(4),
        .list = rnd(4),
        .level = rnd(9),
        .checked = rnd(2),
        .page_break = rnd(2),
        .left = rnd(100),
        .right = rnd(50),
        .first = (int)rnd(60) - 30,
        .before = rnd(40),
        .after = rnd(40),
        .line = 0.8f + rnd(20) / 10.f,
        .shade = rnd(2) ? RGB(rnd(0x1000000)) : 0 };
    switch (rnd(22)) {
    case 0:
    case 1:
    case 2:
    case 3:
        op = "insert";
        {
            const char *w = WORDS[rnd(LEN(WORDS))];
            rd_insert(d, w, strlen(w));
        }
        break;
    case 4:
        op = "type";
        {
            const char *w = "word and ";
            for (int i = 0; w[i]; i++) rd_insert(d, w + i, 1);
        }
        break;
    case 5:
        op = "delete";
        rd_delete(d);
        break;
    case 6:
    case 7:
        op = "select";
        rd_select(d, any(d), any(d));
        break;
    case 8:
        op = "cursor";
        {
            struct rpos q = any(d);
            rd_select(d, q, q);
        }
        break;
    case 9:
        op = "chars";
        rd_chars(d, 1 << rnd(12), v);
        break;
    case 10:
        op = "paras";
        rd_paras(d, 1 << rnd(11), a);
        break;
    case 11:
        op = "table";
        if (d->np < 400) rd_insert_table(d, 1 + rnd(4), 1 + rnd(5));
        break;
    case 12:
    case 13:
        op = "table edit";
        rd_table_do(d, rnd(RT_JOIN + 1), a.shade);
        break;
    case 14:
        op = "picture";
        if (pic) rd_insert_pic(d, pic);
        break;
    case 15:
        op = "rule";
        rd_insert_rule(d);
        break;
    case 16:
        op = "undo";
        for (int i = rnd(5); i >= 0; i--) rd_undo(d, false);
        break;
    case 17:
        op = "redo";
        for (int i = rnd(5); i >= 0; i--) rd_undo(d, true);
        break;
    case 18:
        op = "find";
        rd_find(d, rnd(2) ? "o" : "the", rnd(2) ? 1 : -1, rnd(2), rnd(2));
        break;
    case 19:
        op = "replace";
        if (rd_some(d)) rd_replace(d, "new text");
        break;
    case 20:
        op = "group";
        rd_group(d);
        break;
    case 21:
        op = "text";
        {
            char *t = rd_text(d, rnd(2));
            free(t);
            int l;
            rd_words(d, rnd(2), &l);
        }
        break;
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    u32 seed = argc > 1 ? atoi(argv[1]) : 1;
    double secs = argc > 2 ? atof(argv[2]) : 10;
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int rounds = 0;
    long steps = 0;
    for (;; rounds++) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (t.tv_sec - t0.tv_sec + (t.tv_nsec - t0.tv_nsec) / 1e9 > secs) break;
        rs = seed * 7919 + rounds * 104729 + 1;
        struct rdoc *d = rd_new();
        if (rnd(4) == 0) d->ph = 0;
        op = "start";
        step = 0;
        doc_markdown(d,
            "# Heading\n\nSome *text* with **bold** words and `code`.\n\n- one\n- two\n  1. three\n\n| a | b |\n|---|---|\n| c | d |\n\nEnd.");
        rd_link(d, "https://example.com/");
        struct image *im = NULL;
        (void)im;
        size_t n;
        char *png = read_file("build/share/icons/logo.png", &n);
        if (!png) png = read_file("build/dev/pic.png", &n);
        pic = png ? rd_pic(d, png, n, "png", 40, 30) : 0;
        free(png);
        rd_ready(d);
        check(d);
        u64 first = print_(d);
        int m = 20 + rnd(150);
        for (step = 1; step <= m; step++, steps++) {
            act(d);
            check(d);
        }
        op = "undo all";
        int guard = 0;
        while (d->at > 0 && guard++ < 100000) { rd_undo(d, false); }
        check(d);
        u64 back = print_(d);
        NEED(back == first || d->nu >= 1000, "seed %u round %d", seed, rounds);
        while (d->at < d->nu && guard++ < 200000) rd_undo(d, true);
        op = "redo all";
        check(d);
        rd_free(d);
    }
    printf("seed %u: %d documents, %ld steps, all consistent\n", seed, rounds, steps);
    return 0;
}
