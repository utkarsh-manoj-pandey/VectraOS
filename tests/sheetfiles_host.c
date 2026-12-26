// SPDX-License-Identifier: GPL-3.0-or-later
// The file formats of Sheets.
//   tools/dev/ctest.sh tests/sheetfiles_host.c conv IN OUT             converts (csv: the first table; "text": what the
//   cells show) tools/dev/ctest.sh tests/sheetfiles_host.c demo OUT                a book with a bit of everything
//   tools/dev/ctest.sh tests/sheetfiles_host.c round FILES…            what is saved must come back the same
//   tools/dev/ctest.sh tests/sheetfiles_host.c fuzz SEED SECONDS FILES… damaged files: no crash, no hang
#include "aura.h"
#include "sheet.h"
#include <time.h>
static u32 rs;

static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return n ? rs % n : 0;
}

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static char *damage(const char *s, size_t *n) {
    char *b = malloc(*n * 2 + 256);
    memcpy(b, s, *n);
    size_t l = *n;
    int k = 1 + rnd(8);
    while (k-- && l > 4) {
        size_t a = rnd(l), m = 1 + rnd(rnd(4) ? 12 : 400);
        m = MIN(m, l - a);
        switch (rnd(6)) {
        case 0: b[a] = rnd(256); break;
        case 1:
            memmove(b + a, b + a + m, l - a - m);
            l -= m;
            break;
        case 2:
            if (l + m < *n * 2) {
                memmove(b + a + m, b + a, l - a);
                l += m;
            }
            break;
        case 3: {
            size_t c = rnd(l - m);
            memmove(b + a, b + c, m);
        } break;
        case 4: {
            while (a < l && !isdigit((u8)b[a])) a++;
            static const char *const V[] = { "-1", "0", "99999999999", "2147483648", "1e30", "65536", "", "1048576",
                "16384" };
            const char *v = V[rnd(9)];
            size_t e = a;
            while (e < l && isdigit((u8)b[e])) e++;
            size_t vl = strlen(v);
            if (a < l && l + vl < *n * 2) {
                memmove(b + a + vl, b + e, l - e);
                memcpy(b + a, v, vl);
                l = l - (e - a) + vl;
            }
        } break;
        case 5: l = MAX(5, a); break;
        }
    }
    *n = l;
    b[l] = 0;
    return b;
}

static void put_at(struct book *b, int sh, const char *at, const char *text) {
    struct area g;
    area_parse(at, &g);
    cell_type(b, sh, g.r0, g.c0, text);
}

static struct book *demo(void) {
    struct book *b = bk_new();
    struct ws *w;
    ws_name(b, 0, "Sales 2026");
    static const char *const M[] = { "January", "February", "March", "April", "May", "June" },
                             *const H[] = { "Month", "North", "South", "West", "Total", "Share" };
    char t[80], a[12];
    for (int i = 0; i < 6; i++) {
        snprintf(a, sizeof(a), "%c2", 'A' + i);
        put_at(b, 0, a, H[i]);
    }
    put_at(b, 0, "A1", "Sales by region");
    for (int i = 0; i < 6; i++) {
        int r = i + 3;
        snprintf(a, sizeof(a), "A%d", r);
        put_at(b, 0, a, M[i]);
        for (int c = 0; c < 3; c++) {
            snprintf(a, sizeof(a), "%c%d", 'B' + c, r);
            snprintf(t, sizeof(t), "%d", 1200 + (i * 731 + c * 977) % 1900 - (i == 3 && c == 1 ? 1500 : 0));
            put_at(b, 0, a, t);
        }
        snprintf(a, sizeof(a), "E%d", r);
        snprintf(t, sizeof(t), "=SUM(B%d:D%d)", r, r);
        put_at(b, 0, a, t);
        snprintf(a, sizeof(a), "F%d", r);
        snprintf(t, sizeof(t), "=E%d/$E$9", r);
        put_at(b, 0, a, t);
    }
    put_at(b, 0, "A9", "Total");
    for (int c = 0; c < 4; c++) {
        snprintf(a, sizeof(a), "%c9", 'B' + c);
        snprintf(t, sizeof(t), "=SUM(%c3:%c8)", 'B' + c, 'B' + c);
        put_at(b, 0, a, t);
    }
    put_at(b, 0, "A11", "24/12/2026");
    put_at(b, 0, "B11", "14:30");
    put_at(b, 0, "C11", "TRUE");
    put_at(b, 0, "D11", "=1/0");
    put_at(b, 0, "E11", "'007");
    put_at(b, 0, "F11", "12.5 %");
    put_at(b, 0, "A12", "Ümläut & <tags> \"quoted\" 日本 ₹");
    put_at(b, 0, "A13", "=IFS(B3>0,\"yes\",TRUE,\"no\")");
    put_at(b, 0, "B13", "=XLOOKUP(\"March\",A3:A8,E3:E8)");
    put_at(b, 0, "C13", "=CONCAT(\"a\",\" & \",\"b\")");
    put_at(b, 0, "D13", "=TODAY()-A11");
    struct xf x = b->xf[0];
    x.fl = C_BOLD;
    x.bg = RGB(0x257DE0);
    x.col = RGB(0xFFFFFF);
    x.align = CA_CENTER;
    area_look(b, 0, (struct area){ 1, 0, 1, 5 }, XF_FL | XF_BG | XF_COL | XF_ALIGN, x, C_BOLD);
    x = b->xf[0];
    x.size = 36;
    x.fl = C_BOLD;
    area_look(b, 0, (struct area){ 0, 0, 0, 0 }, XF_SIZE | XF_FL, x, C_BOLD);
    area_join(b, 0, (struct area){ 0, 0, 0, 5 }, true);
    x.fmt = fmt_id(b, "#,##0.00");
    area_look(b, 0, (struct area){ 2, 1, 8, 4 }, XF_FMT, x, 0);
    x.fmt = fmt_id(b, "0.0%");
    area_look(b, 0, (struct area){ 2, 5, 7, 5 }, XF_FMT, x, 0);
    x.b[0] = 2;
    x.bc = RGB(0x257DE0);
    area_look(
        b, 0, (struct area){ 8, 0, 8, 5 }, XF_BORDER, (struct xf){ .bc = RGB(0x257DE0), .b = { 2, 2, 2, 2 } }, BO_TOP);
    area_look(b, 0, (struct area){ 10, 0, 12, 5 }, XF_BORDER, (struct xf){ .bc = RGB(0x999999), .b = { 1, 1, 1, 1 } },
        BO_ALL);
    w = own_ws(b, 0);
    w->fr = 2;
    w->fc = 1;
    w->tab = RGB(0xF47230);
    w->col = calloc(1, sizeof(*w->col));
    w->ncol = 1;
    w->col[0].w = 90;
    w->cf = calloc(4, sizeof(*w->cf));
    w->ncf = 4;
    w->cf[0] =
        (struct cond){ .g = { 2, 1, 7, 3 }, .kind = CF_GREATER, .a = 2500, .bg = RGB(0xC8F0D8), .col = RGB(0x0B6B3A) };
    w->cf[1] = (struct cond){ .g = { 2, 4, 7, 4 }, .kind = CF_BARS, .bg = RGB(0x9CC8F5) };
    w->cf[2] = (struct cond){ .g = { 2, 5, 7, 5 }, .kind = CF_SCALE, .col = RGB(0xFFFFFF), .bg = RGB(0xF8C89C) };
    w->cf[3] = (struct cond){ .g = { 11, 0, 11, 0 }, .kind = CF_TEXT, .text = "tags", .bg = RGB(0xFFF2B0) };
    bk_name(b, "Year_total", "'Sales 2026'!$E$9");
    w->ch = calloc(NCHART, sizeof(*w->ch));
    for (int k = 0; k < NCHART; k++) {
        struct chart *c = chart_new(b, 0,
            k == CH_PIE || k == CH_DONUT ? (struct area){ 1, 0, 7, 1 }
                : k == CH_SCATTER        ? (struct area){ 1, 1, 7, 3 }
                                         : (struct area){ 1, 0, 7, 3 });
        c->kind = k;
        c->x = 430 + (k % 2) * 330;
        c->y = 10 + (k / 2) * 215;
        c->w = 320;
        c->h = 205;
        snprintf(c->title, sizeof(c->title), "%s",
            ((const char *[]){ "Columns", "Bars", "Lines", "Areas", "Parts", "Ring", "Points" })[k]);
        if (k == CH_AREA) c->stacked = true;
        w->ch[w->nch++] = c;
    }
    ws_new(b, "It's \"more\"", 1);
    put_at(b, 1, "A1", "Name");
    put_at(b, 1, "B1", "Points");
    for (int i = 0; i < 40; i++) {
        snprintf(a, sizeof(a), "A%d", i + 2);
        snprintf(t, sizeof(t), "Player %d", i % 7 + 1);
        put_at(b, 1, a, t);
        snprintf(a, sizeof(a), "B%d", i + 2);
        snprintf(t, sizeof(t), "%g", (i * 37 % 101) / 4.0);
        put_at(b, 1, a, t);
    }
    put_at(b, 1, "D1", "=Year_total*2");
    put_at(b, 1, "D2", "=SUMIF(A2:A41,\"Player 1\",B2:B41)");
    put_at(b, 1, "D3", "='Sales 2026'!A12&\"!\"");
    w = own_ws(b, 1);
    w->filter = (struct area){ 0, 0, 40, 1 };
    w->filtering = true;
    w->flt = calloc(1, sizeof(*w->flt));
    w->nflt = 1;
    w->flt[0].hide = strdup("Player 2\nPlayer 5\n");
    filter_run(b, 1);
    ws_new(b, "Hidden", 2);
    put_at(b, 2, "XFD1048576", "corner");
    own_ws(b, 2)->hidden = true;
    bk_touch(b);
    return b;
}

static bool same(struct book *a, struct book *b, bool looks) {
    if (a->ns != b->ns) {
        printf("  tables: %d, %d\n", a->ns, b->ns);
        return false;
    }
    static char s[70000], t[70000];
    int bad = 0;
    for (int sh = 0; sh < a->ns; sh++) {
        const struct ws *p = a->s[sh], *q = b->s[sh];
#define EQ(x, f)                                                    \
    if (p->x != q->x) {                                             \
        printf("  %s: " #x " " f ", " f "\n", p->name, p->x, q->x); \
        bad++;                                                      \
    }
        if (strcmp(p->name, q->name)) {
            printf("  name %s, %s\n", p->name, q->name);
            bad++;
        }
        EQ(fr, "%d");
        EQ(fc, "%d");
        EQ(tab, "%x");
        EQ(hidden, "%d");
        EQ(nolines, "%d");
        EQ(nch, "%d");
        EQ(ncf, "%d");
        EQ(njoin, "%d");
        EQ(nflt, "%d");
        EQ(filtering, "%d");
        if (fabs(p->dw - q->dw) > 0.01 || fabs(p->dh - q->dh) > 0.01) {
            printf("  usual size\n");
            bad++;
        }
        for (int i = 0; i < MIN(p->nch, q->nch); i++) {
            const struct chart *c = p->ch[i], *d = q->ch[i];
            if (c->kind != d->kind || memcmp(&c->data, &d->data, sizeof(c->data)) || c->by_row != d->by_row ||
                c->head_row != d->head_row || c->head_col != d->head_col || strcmp(c->title, d->title) ||
                c->stacked != d->stacked || c->legend != d->legend || fabs(c->x - d->x) > 1 || fabs(c->w - d->w) > 1 ||
                fabs(c->h - d->h) > 1) {
                printf(
                    "  %s: chart %d (kind %d %d, data %s %s, rows %d %d, heads %d%d %d%d, stacked %d %d, legend %d %d, x %g %g w %g %g h %g %g, title %s, %s)\n",
                    p->name, i, c->kind, d->kind, area_name(c->data), area_name(d->data), c->by_row, d->by_row,
                    c->head_row, c->head_col, d->head_row, d->head_col, c->stacked, d->stacked, c->legend, d->legend,
                    c->x, d->x, c->w, d->w, c->h, d->h, c->title, d->title);
                bad++;
            }
        }
        for (int i = 0; i < MIN(p->ncf, q->ncf); i++) {
            const struct cond *c = &p->cf[i], *d = &q->cf[i];
            if (c->kind != d->kind || c->a != d->a || c->b != d->b || strcmp(c->text, d->text) || c->bg != d->bg ||
                (looks && c->col != d->col) || memcmp(&c->g, &d->g, sizeof(c->g))) {
                printf("  %s: rule %d: %d %d\n", p->name, i, c->kind, d->kind);
                bad++;
            }
        }
        for (int r = 0; r < MAX(p->nrow, q->nrow) && bad < 12; r++) {
            const struct wrow *x = r < p->nrow ? p->row[r] : NULL, *y = r < q->nrow ? q->row[r] : NULL;
            if (!x && !y) continue;
            if (looks && ((x && (x->hidden || x->filtered)) != (y && (y->hidden || y->filtered)))) {
                printf("  %s: row %d hidden\n", p->name, r + 1);
                bad++;
            }
            for (int side = 0; side < 2; side++) {
                const struct wrow *z = side ? y : x;
                for (int i = 0; z && i < z->n; i++) {
                    int c = z->c[i].col;
                    struct val u, v;
                    cell_text(a, sh, r, c, s, sizeof(s), NULL, &u);
                    cell_text(b, sh, r, c, t, sizeof(t), NULL, &v);
                    struct area g = { r, c, r, c };
                    if (strcmp(s, t) || u.t != v.t) {
                        printf("  %s!%s: '%.60s' '%.60s'\n", p->name, area_name(g), s, t);
                        bad++;
                    }
                    char *f = cell_source(a, sh, r, c), *h = cell_source(b, sh, r, c);
                    if (strcmp(f, h)) {
                        printf("  %s!%s: source '%.60s' '%.60s'\n", p->name, area_name(g), f, h);
                        bad++;
                    }
                    free(f);
                    free(h);
                    if (looks) {
                        struct xf X = a->xf[xf_at(p, r, c)], Y = b->xf[xf_at(q, r, c)];
                        if (strcmp(a->fmt[X.fmt], b->fmt[Y.fmt]) || strcasecmp(a->font[X.font], b->font[Y.font]) ||
                            X.bg != Y.bg || X.col != Y.col || X.size != Y.size || X.fl != Y.fl || X.align != Y.align ||
                            X.valign != Y.valign || X.wrap != Y.wrap || memcmp(X.b, Y.b, 4)) {
                            printf("  %s!%s: look (%s %s, %x %x)\n", p->name, area_name(g), a->fmt[X.fmt],
                                b->fmt[Y.fmt], X.bg, Y.bg);
                            bad++;
                        }
                    }
                }
            }
        }
    }
    return !bad;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    char err[300] = "";
    if (argc < 3) return 2;
    const char *how = argv[1];
    if (!strcmp(how, "demo")) {
        struct book *b = demo();
        if (book_save(b, argv[2], err, sizeof(err))) {
            printf("%s\n", err);
            return 1;
        }
        bk_free(b);
        return 0;
    }
    if (!strcmp(how, "conv")) {
        struct book *b = bk_new();
        double t = now();
        if (book_load(b, argv[2], err, sizeof(err))) {
            printf("%s: %s\n", argv[2], err);
            return 1;
        }
        double u = now();
        if (!strcmp(argv[3], "text")) {
            for (int i = 0; i < b->ns; i++) {
                struct str o = { 0 };
                struct area g = area_used(b->s[i]);
                printf("== %s\n", b->s[i]->name);
                if (g.r1 >= 0 && g.r1 < 100000 && g.c1 < 500) csv_write(b, i, g, ',', &o, true);
                if (o.b) puts(o.b);
                free(o.b);
            }
        } else if (book_save(b, argv[3], err, sizeof(err))) {
            printf("%s: %s\n", argv[3], err);
            return 1;
        }
        fprintf(stderr, "loaded in %.2f s, saved in %.2f s, lost %d, %d looks\n", u - t, now() - u, b->lost, b->nxf);
        bk_free(b);
        return 0;
    }
    char out[300];
    snprintf(out, sizeof(out), "%s/sheet-%d.xlsx", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid());
    if (!strcmp(how, "round")) {
        int bad = 0;
        for (int i = 2; i < argc; i++) {
            struct book *a = !strcmp(argv[i], "demo") ? demo() : bk_new(), *b = bk_new();
            if (strcmp(argv[i], "demo") && book_load(a, argv[i], err, sizeof(err))) {
                printf("%s: %s\n", argv[i], err);
                bad++;
                continue;
            }
            if (book_save(a, out, err, sizeof(err)) || book_load(b, out, err, sizeof(err))) {
                printf("%s: %s\n", argv[i], err);
                bad++;
                continue;
            }
            bool ok = same(a, b, true);
            printf("%s %s\n", ok ? "ok  " : "FAIL", argv[i]);
            bad += !ok;
            bk_free(a);
            bk_free(b);
        }
        unlink(out);
        return bad != 0;
    }
    if (!strcmp(how, "fuzz") && argc > 4) {
        u32 seed = atoi(argv[2]);
        double secs = atof(argv[3]), t0 = now(), worst = 0;
        long runs = 0, good = 0;
        int nf = MIN(argc - 4, 64);
        size_t len[64];
        char *data[64];
        for (int i = 0; i < nf; i++)
            if (!(data[i] = read_file(argv[4 + i], &len[i]))) {
                printf("missing %s\n", argv[4 + i]);
                return 1;
            }
        *strrchr(out, '.') = 0;
        while (now() - t0 < secs) {
            rs = seed * 7919 + runs * 31337 + 1;
            int f = rnd(nf);
            char path[400];
            snprintf(path, sizeof(path), "%s.%s", out, file_ext(argv[4 + f]));
            size_t n = len[f];
            if (n > 4 && !memcmp(data[f], "PK\3\4", 4) && rnd(10)) {
                struct zipf *z = zip_open(data[f], n);
                struct zipw *w = zip_new();
                const char *nm;
                for (int i = 0; (nm = zip_name(z, i)); i++) {
                    size_t m;
                    char name[512];
                    snprintf(name, sizeof(name), "%s", nm);
                    char *b = zip_get(z, name, &m);
                    if (!b) continue;
                    if (strstr(name, ".xml") && rnd(3) == 0) {
                        char *d = damage(b, &m);
                        free(b);
                        b = d;
                    }
                    zip_put(w, name, b, m, false);
                    free(b);
                }
                zip_close(z);
                zip_write(w, path);
            } else {
                char *d = damage(data[f], &n);
                FILE *o = fopen(path, "wb");
                fwrite(d, 1, n, o);
                fclose(o);
                free(d);
            }
            double t = now();
            struct book *b = bk_new();
            if (!book_load(b, path, err, sizeof(err))) {
                good++;
                struct canvas c = { .px = NULL };
                for (int i = 0; i < b->ns; i++) {
                    struct area g = area_used(b->s[i]);
                    if (g.r1 >= 0) {
                        g.r1 = MIN(g.r1, 300);
                        g.c1 = MIN(g.c1, 40);
                        struct str o = { 0 };
                        csv_write(b, i, g, ',', &o, true);
                        free(o.b);
                    }
                }
                bk_begin(b);
                rows_insert(b, 0, rnd(20), rnd(2) ? 2 : -2);
                cols_insert(b, 0, rnd(6), rnd(2) ? 1 : -1);
                bk_undo(b, false);
                if (rnd(4) == 0) {
                    snprintf(path, sizeof(path), "%s.out.xlsx", out);
                    book_save(b, path, err, sizeof(err));
                }
                if (rnd(12) == 0) {
                    bool big = false;
                    for (int i = 0; i < b->ns; i++) big |= b->s[i]->nrow > 20000;
                    if (!big) {
                        snprintf(path, sizeof(path), "%s.out.pdf", out);
                        book_pdf(b, path);
                    }
                }
                (void)c;
            }
            bk_free(b);
            t = now() - t;
            if (t > worst) worst = t;
            if (t > 8) {
                printf("run %ld (%s): %.1f s\n", runs, argv[4 + f], t);
                return 1;
            }
            runs++;
        }
        printf("seed %u: %ld damaged files, %ld opened, slowest %.2f s\n", seed, runs, good, worst);
        return 0;
    }
    return 2;
}
