// SPDX-License-Identifier: GPL-3.0-or-later
// Documents of one kind become documents of another kind, see convert.h.
#include "convert.h"
#include "odf.h"
#include "pdf.h"
#include "pixout.h"

const struct ckind CKIND[NCK] = {
    [CK_PDF] = { "pdf", "PDF document", "pdf", CG_PDF },
    [CK_DOCX] = { "docx", "Word document", "docx word", CG_TEXT },
    [CK_ODT] = { "odt", "OpenDocument text", "odt", CG_TEXT },
    [CK_RTF] = { "rtf", "Rich text", "rtf", CG_TEXT },
    [CK_EPUB] = { "epub", "E-book", "epub ebook", CG_TEXT },
    [CK_HTML] = { "html", "Web page", "html htm web", CG_TEXT },
    [CK_MD] = { "md", "Markdown", "md markdown", CG_TEXT },
    [CK_TXT] = { "txt", "Plain text", "txt text", CG_TEXT },
    [CK_XLSX] = { "xlsx", "Excel workbook", "xlsx excel", CG_TABLE },
    [CK_ODS] = { "ods", "OpenDocument table", "ods", CG_TABLE },
    [CK_CSV] = { "csv", "Values, comma", "csv", CG_TABLE },
    [CK_TSV] = { "tsv", "Values, tab", "tsv tab", CG_TABLE },
    [CK_PPTX] = { "pptx", "PowerPoint slides", "pptx powerpoint", CG_SLIDES },
    [CK_ODP] = { "odp", "OpenDocument slides", "odp", CG_SLIDES },
    [CK_PNG] = { "png", "PNG pictures", "png", CG_PICTURE },
    [CK_JPG] = { "jpg", "JPEG pictures", "jpg jpeg", CG_PICTURE },
    [CK_WEBP] = { "webp", "WebP pictures", "webp", CG_PICTURE },
    [CK_TIFF] = { "tiff", "TIFF pictures", "tiff tif", CG_PICTURE },
    [CK_GIF] = { "gif", "GIF pictures", "gif", CG_PICTURE },
    [CK_BMP] = { "bmp", "BMP pictures", "bmp", CG_PICTURE },
};
void (*cv_tell)(float part, const char *what);
static float done_, each_ = 1;  // the current step among all steps
static struct str *notes_;
static const char *file_;

int ck_of(const char *w) {
    while (*w == '.') w++;
    for (int i = 0; i < NCK; i++) {
        int n = strlen(w);
        for (const char *p = CKIND[i].also; *p; p += strcspn(p, " "), p += *p == ' ')
            if ((int)strcspn(p, " ") == n && !strncasecmp(p, w, n)) return i;
    }
    return -1;
}

void cv_part(float p) {
    static float last = -1;
    float v = done_ + each_ * clampf(p, 0, 1);
    if (cv_tell && fabsf(v - last) >= .004f) cv_tell(last = v, file_ ? file_ : "");
}

void cv_note(const char *f, ...) {
    char t[400];
    va_list a;
    va_start(a, f);
    vsnprintf(t, sizeof(t), f, a);
    va_end(a);
    if (!notes_) return;
    for (const char *p = notes_->b; p && *p; p += strcspn(p, "\n"), p += *p == '\n')  // once is enough
        if ((int)strcspn(p, "\n") == (int)strlen(t) && !strncmp(p, t, strlen(t))) return;
    putf(notes_, "%s\n", t);
}

// ---- what a file is -----------------------------------------------------------------------------
static int zip_group(const u8 *b, size_t n, const char **what) {
    struct zipf *z = zip_open(b, n);
    if (!z) return CG_NONE;
    int g = CG_NONE;
    char *m = zip_get(z, "mimetype", NULL);
    if (m) {
        if (strstr(m, "opendocument.text")) g = CG_TEXT, *what = "OpenDocument text";
        else if (strstr(m, "opendocument.spreadsheet")) g = CG_TABLE, *what = "OpenDocument table";
        else if (strstr(m, "opendocument.presentation")) g = CG_SLIDES, *what = "OpenDocument slides";
        else if (strstr(m, "epub")) g = CG_TEXT, *what = "E-book";
    }
    free(m);
    const char *q;
    for (int i = 0; !g && (q = zip_name(z, i)); i++) {
        if (!strcmp(q, "word/document.xml")) g = CG_TEXT, *what = "Word document";
        else if (!strcmp(q, "xl/workbook.xml")) g = CG_TABLE, *what = "Excel workbook";
        else if (!strcmp(q, "ppt/presentation.xml")) g = CG_SLIDES, *what = "PowerPoint slides";
        else if (!strcmp(q, "META-INF/container.xml")) g = CG_TEXT, *what = "E-book";
    }
    zip_close(z);
    return g;
}

static int group_of(const char *path, const char **what) {
    size_t n;
    static const char *none;
    if (!what) what = &none;
    *what = "";
    const u8 *b = file_map(path, &n);
    if (!b) return CG_NONE;
    int g = CG_NONE, w, h;
    const char *e = file_ext(path);
    if (n > 4 && !memcmp(b, "PK\3\4", 4)) g = zip_group(b, n, what);
    else if (n > 8 && !memcmp(b, "\xD0\xCF\x11\xE0", 4)) {
        g = ole_kind(b, n);
        *what = g == CG_TEXT ? "Word 97 document"
            : g == CG_TABLE  ? "Excel 97 workbook"
            : g == CG_SLIDES ? "PowerPoint 97 slides"
                             : "";
    } else if (memmem(b, MIN(n, 1100), "%PDF-", 5)) g = CG_PDF, *what = "PDF document";
    else if (n > 5 && !memcmp(b, "{\\rtf", 5)) g = CG_TEXT, *what = "Rich text";
    else if (image_size(b, n, &w, &h)) {
        g = CG_PICTURE;
        static char t[40];
        snprintf(t, sizeof(t), "Picture, %d × %d", w, h);
        *what = t;
    } else if (n > 8 && b[0] == 9 && b[1] <= 8 && b[2] <= 16 && !b[3]) g = CG_TABLE, *what = "Excel workbook, very old";
    else if (!n || memchr(b, 0, MIN(n, 8000))) {
        if (n > 2 && b[0] >= 0xFE && b[1] >= 0xFE)
            g = CG_TEXT, *what = is_page((const char *)b, n) ? "Web page" : "Plain text";  // UTF-16
        if (n > 2 && g && !strcasecmp(e, "csv")) g = CG_TABLE, *what = "Values";
        if (!n && ext_in(path, "txt md csv tsv html")) g = CG_TEXT, *what = "Empty file";
    } else if (ext_in(path, "csv tsv tab")) g = CG_TABLE, *what = "Values";
    else if (x2003_is((const char *)b, n)) g = CG_TABLE, *what = "Excel 2003 table";
    else if (ext_in(path, "html htm xhtml") || is_page((const char *)b, n)) g = CG_TEXT, *what = "Web page";
    else g = CG_TEXT, *what = ext_in(path, "md markdown") ? "Markdown" : "Plain text";
    file_unmap(b, n);
    return g;
}

int cv_group(const char *path) { return group_of(path, NULL); }

const char *cv_what(const char *path) {
    const char *w;
    group_of(path, &w);
    return w;
}

bool cv_can(int g, int kind) {
    if (g == CG_NONE) return false;
    if (g == CG_PICTURE) return CKIND[kind].group != CG_TABLE && kind != CK_TXT;
    return true;
}

// ---- small things ---------------------------------------------------------------------------------
static void stem(const char *path, char *o, int n) {  // "report" of "/a/b/report.docx"
    snprintf(o, n, "%s", base_name(path));
    char *d = strrchr(o, '.');
    if (d && d > o) *d = 0;
}

static struct rdoc *new_doc(const char *path) {
    struct rdoc *d = rd_new();
    stem(path, d->title, sizeof(d->title));
    return d;
}

static struct para *line_new(struct rdoc *d, int style, const char *s, int n) {
    struct para *p = rp_new(d, style);
    struct str t = { 0 };
    if (n < 0) n = strlen(s);
    put(&t, "", 0);
    for (int i = 0; i < n; i++) put(&t, s[i] == '\n' ? "\v" : s + i, 1);
    if (t.n) rp_add(p, t.b, t.n, p->r[0].a);
    free(t.b);
    return p;
}

static void in_cell(struct para *p, u32 tbl, int row, int col, int span, bool head) {
    p->a.tbl = tbl;
    p->a.row = row;
    p->a.col = col;
    p->a.span = MAX(1, span);
    p->a.head = head;
    p->a.after = 0;
    if (head) p->a.shade = RGB(0xEEF1F6);
}

static void bold(struct para *p) {
    for (int i = 0; i < p->nr; i++) p->r[i].a.fl |= C_BOLD;
}

u8 *png_of(struct image *m, size_t *n) {
    char t[] = "/tmp/vx-pic-XXXXXX";
    int fd = mkstemp(t);
    u8 *b = NULL;
    if (fd >= 0) {
        close(fd);
        struct pixout *o = po_open(t, PO_PNG, m->w, m->h, &(struct pohow){ .alpha = true }, (char[200]){ 0 }, 200);
        bool ok = o && po_rows(o, m->px, m->h, m->w);
        if (o && po_close(o, ok, (char[200]){ 0 }, 200) && ok) b = (u8 *)read_file(t, n);
        unlink(t);
    }
    image_free(m);
    return b;
}

u8 *chart_png(struct book *b, const struct chart *k, float w, float h, size_t *n) {
    struct image *m = image_new(w * 2, h * 2);
    if (!m) return NULL;
    struct canvas c = image_canvas(m, 1);
    clear(&c, RGB(0xFFFFFF));
    chart_draw(&c, b, k, R(0, 0, w * 2, h * 2), 2, false);
    return png_of(m, n);
}

static void fit_pic(struct rdoc *d, int pic, float room) {
    struct rpic *g = &d->pic[pic - 1];
    float w = d->pw - d->ml - d->mr, h = room > 0 ? room : (d->ph - d->mt - d->mb) * .8f,
          q = MIN(1, MIN(w / g->w, h / g->h));
    g->w *= q;
    g->h *= q;
}

static void add_pic(struct rdoc *d, const u8 *b, size_t n, const char *ext, float w, float h, struct pattr *cell) {
    int k = rd_pic(d, b, n, ext, w, h);
    if (!k) return;
    fit_pic(d, k, 0);
    struct para *p = rp_new(d, 0);
    struct cattr a = p->r[0].a;
    a.pic = k;
    rp_add(p, "\xEF\xBF\xBC", 3, a);
    if (cell) p->a = *cell;
    rd_push(d, p);
}

// ---- tables become text -----------------------------------------------------------------------------
enum { CELLS = 150000 };

static struct rdoc *book_doc(struct book *b, const char *path, char *err, int en) {
    struct rdoc *d = new_doc(path);
    double cells = 0;
    int shown = 0, wide = 0;
    for (int s = 0; s < b->ns; s++) {
        struct area u = area_used(b->s[s]);
        if (b->s[s]->hidden || u.r1 < 0) continue;
        shown++;
        cells += (u.r1 + 1.0) * (u.c1 + 1);
        wide = MAX(wide, u.c1 + 1);
    }
    if (cells > CELLS) {
        snprintf(err, en,
            "This table has %.0f cells, too many for a text document. Excel workbooks, OpenDocument tables, CSV and web pages take any number.",
            cells);
        rd_free(d);
        return NULL;
    }
    // a wide table: the sheet of paper on its side
    float need = 0;
    for (int s = 0; s < b->ns; s++) {
        struct area u = area_used(b->s[s]);
        if (b->s[s]->hidden || u.r1 < 0) continue;
        pos_ready(b, s);
        need = MAX(need, col_x(u.c1 + 1));
    }
    if (need > 460 || wide > 7) {
        float t = d->pw;
        d->pw = d->ph;
        d->ph = t;
        d->ml = d->mr = 42;
        d->mt = d->mb = 50;
    }
    float room = d->pw - d->ml - d->mr;
    for (int s = 0; s < b->ns; s++) {
        struct ws *w = b->s[s];
        struct area u = area_used(w);
        if (w->hidden) {
            cv_note("The hidden table “%s” is left out", w->name);
            continue;
        }
        if (u.r1 < 0 && !w->nch) continue;
        if (shown > 1 || strncasecmp(w->name, "Sheet", 5)) {
            struct para *p = line_new(d, S_H1, w->name, -1);
            rd_push(d, p);
        }
        pos_ready(b, s);
        int first = 0;
        while (u.r1 >= 0 && first <= u.c1) {  // too many columns go into several tables
            int last = first;
            float sum = 0;
            while (last <= u.c1 && last - first < 32) {
                float cw = MAX(col_x(last + 1) - col_x(last), 12);
                if (last > first && sum + cw > room * 1.9f) break;
                sum += cw;
                last++;
            }
            struct rtable *t = rd_table(d, 0);
            u32 id = t->id;
            t->ncol = last - first;
            float z = MIN(1, room / MAX(sum, 1));
            if (first == 0 && last > u.c1 && sum < room) z = MIN(room / sum, 1.6f);
            for (int c = first; c < last; c++) t->w[c - first] = MAX(col_x(c + 1) - col_x(c), 12) * z;
            t->pad = 3;
            for (int r = 0; r <= u.r1; r++) {
                const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
                if (q && (q->hidden || q->filtered)) continue;
                for (int c = first; c < last;) {
                    const struct area *j = join_at(w, r, c);
                    int span = 1;
                    bool under = false;
                    if (j) {
                        span = MIN(j->c1, last - 1) - c + 1;
                        under = r > j->r0;
                    }
                    char t8[4096];
                    struct val v;
                    color col = 0;
                    const char *s8 = t8;
                    cell_text(b, s, r, c, t8, sizeof(t8), &col, &v);
                    if (v.t == V_TEXT && v.s) s8 = v.s;
                    const struct xf *x = &b->xf[xf_at(w, r, c)];
                    struct para *p = line_new(d, 0, under ? "" : s8, -1);
                    in_cell(p, id, r, c - first, span, r < MAX(w->fr, 0));
                    p->a.vjoin = under;
                    p->a.shade = x->bg ? x->bg : 0;
                    p->a.va = x->valign == CV_TOP ? VC_TOP : x->valign == CV_MIDDLE ? VC_MIDDLE : VC_BOTTOM;
                    p->a.high = q && q->h > 0 ? CLAMP((int)(q->h * z * 2), 0, 1600) : 0;
                    p->a.align = x->align == CA_CENTER                                  ? A_CENTER
                        : x->align == CA_RIGHT || (x->align == CA_AUTO && v.t == V_NUM) ? A_RIGHT
                                                                                        : A_LEFT;
                    for (int i = 0; i < p->nr; i++) {
                        struct cattr *a = &p->r[i].a;
                        a->fl = x->fl;
                        a->col = col ? col : x->col;
                        a->size = CLAMP((int)(x->size * MIN(1, z * 1.15f)), 11, 40);
                    }
                    rd_push(d, p);
                    c += span;
                }
                if (!(r & 255)) cv_part(.7f * r / (u.r1 + 1));
            }
            rd_push(d, rp_new(d, 0));
            first = last;
        }
        for (int i = 0; i < w->nch; i++) {
            size_t n;
            if (w->ch[i]->sh < 0) continue;
            u8 *g = chart_png(b, w->ch[i], w->ch[i]->w, w->ch[i]->h, &n);
            if (g) add_pic(d, g, n, "png", w->ch[i]->w, w->ch[i]->h, NULL);
            free(g);
        }
    }
    rd_ready(d);
    return d;
}

static void css_of(struct str *o, const struct book *b, const struct xf *x, color col, bool num) {
    static const char *const S[] = { "top", "right", "bottom", "left" },
                             *const K[] = { "", "1px solid", "2px solid", "1px dashed", "3px double" };
    if (x->bg) putf(o, "background:#%06x;", x->bg & 0xFFFFFF);
    if (col || x->col) putf(o, "color:#%06x;", (col ? col : x->col) & 0xFFFFFF);
    if (x->align == CA_CENTER) put(o, "text-align:center;", -1);
    else if (x->align == CA_RIGHT || (x->align == CA_AUTO && num)) put(o, "text-align:right;", -1);
    if (x->fl & C_BOLD) put(o, "font-weight:bold;", -1);
    if (x->fl & C_ITALIC) put(o, "font-style:italic;", -1);
    if (x->fl & (C_UNDER | C_STRIKE))
        putf(o, "text-decoration:%s%s;", x->fl & C_UNDER ? "underline " : "", x->fl & C_STRIKE ? "line-through" : "");
    if (x->size != b->xf[0].size) putf(o, "font-size:%gpt;", x->size / 2.0);
    for (int i = 0; i < 4; i++)
        if (x->b[i]) putf(o, "border-%s:%s #%06x;", S[i], K[MIN(x->b[i], 4)], x->bc & 0xFFFFFF);
}

static int book_html(struct book *b, const char *path, const char *title) {  // any number of rows
    char part[PATH_MAX];
    snprintf(part, sizeof(part), "%s.%d.part", path, getpid());
    FILE *f = fopen(part, "w");
    if (!f) return -1;
    struct str o = { 0 };
    put(&o, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>", -1);
    esc(&o, title, -1);
    put(&o,
        "</title>\n<style>body{font:10.5pt/1.35 Inter,sans-serif;margin:2em}table{border-collapse:collapse;margin:0 0 2em}td{border:1px solid #d5d9e0;padding:3px 7px;vertical-align:bottom}h2{font-size:15pt}img{max-width:100%}</style></head><body>\n",
        -1);
    bool ok = true;
    for (int s = 0; s < b->ns && ok; s++) {
        struct ws *w = b->s[s];
        struct area u = area_used(w);
        if (w->hidden || (u.r1 < 0 && !w->nch)) continue;
        put(&o, "<h2>", 4);
        esc(&o, w->name, -1);
        put(&o, "</h2>\n<table>\n", -1);
        for (int i = 0; i < w->njoin; i++) u.r1 = MAX(u.r1, w->join[i].r1), u.c1 = MAX(u.c1, w->join[i].c1);
        for (int r = 0; r <= u.r1 && ok; r++) {
            const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
            if (q && (q->hidden || q->filtered)) continue;
            put(&o, "<tr>", 4);
            for (int c = 0; c <= u.c1; c++) {
                const struct area *j = join_at(w, r, c);
                if (j && (j->r0 != r || j->c0 != c)) continue;
                if (c < w->ncol && w->col[c].hidden) continue;
                char t[4096];
                struct val v;
                color col = 0;
                cell_text(b, s, r, c, t, sizeof(t), &col, &v);
                put(&o, "<td", 3);
                if (j && j->c1 > j->c0) putf(&o, " colspan=\"%d\"", j->c1 - j->c0 + 1);
                if (j && j->r1 > j->r0) putf(&o, " rowspan=\"%d\"", j->r1 - j->r0 + 1);
                struct str css = { 0 };
                css_of(&css, b, &b->xf[xf_at(w, r, c)], col, v.t == V_NUM);
                if (css.n) putf(&o, " style=\"%s\"", css.b);
                free(css.b);
                put(&o, ">", 1);
                const char *x = v.t == V_TEXT && v.s ? v.s : t;
                while (*x) {
                    int l = strcspn(x, "\n");
                    esc(&o, x, l);
                    x += l;
                    if (*x) put(&o, "<br>", 4), x++;
                }
                put(&o, "</td>", 5);
            }
            put(&o, "</tr>\n", 6);
            if (o.n > 1 << 18) ok = fwrite(o.b, 1, o.n, f) == o.n, o.n = 0, cv_part((float)r / (u.r1 + 1));
        }
        put(&o, "</table>\n", -1);
        for (int i = 0; i < w->nch; i++) {
            size_t n;
            if (w->ch[i]->sh < 0) continue;
            u8 *g = chart_png(b, w->ch[i], w->ch[i]->w, w->ch[i]->h, &n);
            if (!g) continue;
            putf(&o, "<p><img alt=\"\" width=\"%.0f\" src=\"data:image/png;base64,", w->ch[i]->w * 4 / 3);
            static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            for (size_t k = 0; k < n; k += 3) {
                u32 x = g[k] << 16 | (k + 1 < n ? g[k + 1] << 8 : 0) | (k + 2 < n ? g[k + 2] : 0);
                put(&o,
                    (char[]){
                        A[x >> 18], A[x >> 12 & 63], k + 1 < n ? A[x >> 6 & 63] : '=', k + 2 < n ? A[x & 63] : '=' },
                    4);
            }
            put(&o, "\"></p>\n", -1);
            free(g);
        }
    }
    put(&o, "</body></html>\n", -1);
    ok = ok && fwrite(o.b, 1, o.n, f) == o.n;
    ok = !fclose(f) && ok;
    free(o.b);
    if (ok && !rename(part, path)) return 0;
    int e = errno;
    unlink(part);
    errno = e;
    return -1;
}

static int book_txt(struct book *b, const char *path) {  // columns below each other
    struct str o = { 0 };
    put(&o, "", 0);
    int shown = 0;
    for (int s = 0; s < b->ns; s++) shown += !b->s[s]->hidden && area_used(b->s[s]).r1 >= 0;
    for (int s = 0; s < b->ns; s++) {
        struct ws *w = b->s[s];
        struct area u = area_used(w);
        if (w->hidden || u.r1 < 0) continue;
        if (shown > 1) putf(&o, "%s%s\n\n", o.n ? "\n" : "", w->name);
        int *cw = calloc(u.c1 + 1, sizeof(int));
        char t[4096];
        struct val v;
        for (int pass = 0; pass < 2; pass++)
            for (int r = 0; r <= u.r1; r++) {
                int gap = 0;
                for (int c = 0; c <= u.c1; c++) {
                    cell_text(b, s, r, c, t, sizeof(t), NULL, &v);
                    for (char *p = t; *p; p++)
                        if (*p == '\n' || *p == '\t') *p = ' ';
                    int l = text_cols(t, sizeof(t));
                    if (!pass) {
                        cw[c] = MAX(cw[c], MIN(l, 60));
                        continue;
                    }
                    if (v.t == V_NUM) gap += MAX(0, cw[c] - l);
                    if (l) {
                        for (; gap > 0; gap--) put(&o, " ", 1);
                        put(&o, t, -1);
                    }
                    gap += (v.t == V_NUM ? 0 : MAX(0, cw[c] - l)) + 2;
                }
                if (pass) put(&o, "\n", 1);
            }
        free(cw);
        if (w->nch) cv_note("Charts are left out, plain text has no place for them");
    }
    int r = write_file(path, o.b, o.n);
    free(o.b);
    return r;
}

// ---- texts become tables ------------------------------------------------------------------------------
static bool number_like(const char *s) {  // "1,234.50", "-12 %", "$ 5", "2026-12-27", "3 May 2026"; not "1/2" or "12-3"
    const char *fmt = NULL;
    double v;
    if (strlen(s) > 40 || !num_parse(s, &v, &fmt)) return false;
    if (*s == '0' && isdigit((u8)s[1]) && !strpbrk(s, ".,:-/")) return false;  // telephone and post numbers
    if (fmt && fmt_date(fmt)) {
        int d = 0, dash = 0, colon = 0, word = 0;
        for (const char *p = s; *p; p++)
            d += isdigit((u8)*p) != 0, dash += *p == '-' || *p == '/' || *p == '.', colon += *p == ':',
                word += isalpha((u8)*p) != 0;
        if (!colon && !strchr(fmt, 'y')) return false;  // which year?
        return word >= 3 || colon || (dash == 2 && d >= 6);
    }
    int d = 0;
    for (const char *p = s; *p; p++) d += isdigit((u8)*p) != 0;
    return d <= 15;
}

static void cell_put(struct book *b, int sh, int r, int c, const char *s) {
    if (!*s) return;
    if (number_like(s)) {
        cell_type(b, sh, r, c, s);
        struct xf x = b->xf[xf_at(b->s[sh], r, c)];
        const char *f = fmt_exact(s);
        if (f && strcmp(f, b->fmt[x.fmt])) {
            x.fmt = fmt_id(b, f);
            cell_own(b->s[sh], r, c)->xf = xf_id(b, x);
        }
        return;
    }
    struct sstr *t = ss_new(s, strlen(s));
    cell_set(b->s[sh], r, c, (struct val){ .t = V_TEXT, .s = t->s });
    ss_free(t);
}

static char *para_text(const struct para *p, bool mark) {  // with the sign of its list
    struct str o = { 0 };
    put(&o, "", 0);
    if (mark && p->a.list) {
        for (int i = 0; i < p->a.level && !(p->mw > 0); i++) put(&o, "    ", 4);
        if (*p->mark) putf(&o, "%s ", p->mark);
    }
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        if (!p->r[r].a.pic)
            for (int i = at; i < at + p->r[r].n; i++)
                put(&o, p->s[i] == '\v' ? "\n" : p->s[i] == '\t' ? " " : p->s + i, 1);
        at += p->r[r].n;
    }
    return o.b;
}

static void col_wide(struct ws *w, int c, float pt) {
    if (c >= w->ncol) {
        w->col = realloc(w->col, (c + 1) * sizeof(*w->col));
        memset(w->col + w->ncol, 0, (c + 1 - w->ncol) * sizeof(*w->col));
        w->ncol = c + 1;
    }
    w->col[c].w = clampf(pt, 20, 500);
}

static int commas(const struct rdoc *d, int i) {  // 1.234,50 or 1,234.50? What the numbers of the table say
    int sum = 0;
    for (u32 id = d->p[i]->a.tbl; i < d->np && d->p[i]->a.tbl == id; i++) sum += decimal_vote(d->p[i]->s, d->p[i]->n);
    return sum > 0 ? 2 : 0;
}

// programs do not measure joined cells: when the rows are too low for a text, the last one gets what is missing
static float cell_high(struct book *b, int sh, struct area g) {
    struct ws *w = b->s[sh];
    float wide = 0, sum = 0, z;
    for (int c = g.c0; c <= g.c1; c++) wide += c < w->ncol && w->col[c].w > 0 ? w->col[c].w : w->dw;
    const struct wcell *k = cell_at(w, g.r0, g.c0);
    if (!k || k->t != V_TEXT || !k->s) return 0;
    const struct xf *x = &b->xf[k->xf];
    int f = cell_face(b, x, &z);
    for (const char *q = k->s->s; *q; q += strcspn(q, "\n"), q += *q == '\n')
        sum +=
            (x->wrap ? MAX(1, ceilf(text_wn(f, z, q, strcspn(q, "\n")) * 1.06f / MAX(wide - 8, 20))) : 1) * z * 1.32f;
    return sum + 3;
}

static void joined_high(struct book *b, int sh, int top, int last) {
    struct ws *w = b->s[sh];
    int nj = 0;
    for (int i = 0; i < w->njoin; i++)
        nj += w->join[i].r1 > w->join[i].r0 && w->join[i].r0 >= top && w->join[i].r1 <= last;
    if (!nj || last - top > 5000) return;
    float *h = calloc(last - top + 1, sizeof(*h));
    if (!h) return;
    for (int r = top; r <= last; r++) {
        h[r - top] = w->dh;
        const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
        for (int i = 0; q && i < q->n; i++) {
            bool in = false;
            for (int k = 0; k < w->njoin && !in; k++)
                in = w->join[k].r0 <= r && w->join[k].r1 >= r && w->join[k].c0 <= q->c[i].col &&
                    w->join[k].c1 >= q->c[i].col;
            if (!in) h[r - top] = MAX(h[r - top], cell_high(b, sh, (struct area){ r, q->c[i].col, r, q->c[i].col }));
        }
        if (q && q->h > 0) h[r - top] = q->h;
    }
    for (int i = 0; i < w->njoin; i++) {
        struct area g = w->join[i];
        if (g.r0 < top || g.r1 > last) continue;
        float need = cell_high(b, sh, g), have = 0;
        for (int r = g.r0; r <= g.r1; r++) have += h[r - top];
        if (need > have + 2) own_row(w, g.r1)->h = h[g.r1 - top] = clampf(h[g.r1 - top] + need - have, 15, 400);
    }
    free(h);
}

static int table_cells(
    struct book *b, int sh, int row, struct rdoc *d, int i, bool wide) {  // the table at paragraph i; the row after it
    struct ws *w = b->s[sh];
    u32 id = d->p[i]->a.tbl;
    int was = comma_decimal;
    comma_decimal = commas(d, i);
    struct rtable *t = rd_table(d, id);
    int top = row, last = row;
    if (wide && t)
        for (int c = 0; c < t->ncol; c++) {
            float have = c < w->ncol && w->col[c].w > 0 ? w->col[c].w : 0;
            col_wide(w, c, MAX(have, t->w[c]));
        }
    while (i < d->np && d->p[i]->a.tbl == id) {
        struct pattr a = d->p[i]->a;
        struct str s = { 0 };
        put(&s, "", 0);
        struct cattr look = d->p[i]->r[0].a;
        bool pics = false;
        for (; i < d->np && d->p[i]->a.tbl == id && d->p[i]->a.row == a.row && d->p[i]->a.col == a.col; i++) {
            char *q = para_text(d->p[i], true);
            if (s.n) put(&s, "\n", 1);
            put(&s, q, -1);
            free(q);
            for (int r = 0; r < d->p[i]->nr; r++) pics |= d->p[i]->r[r].a.pic != 0;
        }
        if (pics) cv_note("Pictures are left out, a table has no place for them");
        int r = top + a.row, c = a.col;
        last = MAX(last, r);
        cell_put(b, sh, r, c, s.b);
        struct area g = { r, c, r, c };
        if (a.span > 1) {
            g.c1 = c + a.span - 1;
            area_join(b, sh, g, true);
        }
        struct xf x = { .fl = look.fl & (C_BOLD | C_ITALIC | C_UNDER | C_STRIKE),
            .bg = a.shade ? a.shade : 0,
            .col = look.col,
            .wrap = strlen(s.b) > 30 || strchr(s.b, '\n'),
            .align = a.align == A_CENTER ? CA_CENTER
                : a.align == A_RIGHT     ? CA_RIGHT
                                         : CA_AUTO,
            .valign = a.va == VC_MIDDLE ? CV_MIDDLE
                : a.va == VC_BOTTOM     ? CV_BOTTOM
                                        : CV_TOP,
            .bc = t && t->grid ? t->grid : RGB(0xB0B5C0) };
        if (a.head) x.fl |= C_BOLD;
        area_look(b, sh, g, XF_FL | XF_COL | XF_BG | XF_ALIGN | XF_WRAP | XF_VALIGN, x,
            C_BOLD | C_ITALIC | C_UNDER | C_STRIKE);
        if (t && t->lines) area_look(b, sh, g, XF_BORDER, x, BO_ALL);
        free(s.b);
        if (a.vjoin) {  // goes on from the cell above
            for (int k = 0; k < w->njoin; k++)
                if (w->join[k].c0 == c && w->join[k].r1 == r - 1) {
                    w->join[k].r1 = r;
                    goto joined;
                }
            area_join(b, sh, (struct area){ r - 1, c, r, MAX(g.c1, c) }, true);
        joined:;
        }
    }
    joined_high(b, sh, top, last);
    comma_decimal = was;
    return last + 1;
}

static void sheet_name(struct book *b, int sh, const char *want) {
    char n[64];
    int k = 0;
    for (const char *p = want; *p && k < 28; p++) n[k++] = strchr("[]*?:/\\\n\v\t", *p) ? ' ' : *p;
    while (k && ((u8)n[k - 1] >= 0x80 || n[k - 1] == ' ') && k >= 27) k--;
    n[k] = 0;
    if (!*n) strcpy(n, "Table");
    char t[80];
    snprintf(t, sizeof(t), "%s", n);
    for (int i = 2; ws_find(b, t, -1) >= 0 && ws_find(b, t, -1) != sh; i++) snprintf(t, sizeof(t), "%s %d", n, i);
    snprintf(b->s[sh]->name, sizeof(b->s[sh]->name), "%s", t);
}

static void one_wide(struct book *b, const struct rdoc *d) {  // on paper as wide as the page of the document
    for (int i = 0; i < b->ns; i++) {
        struct wpage *g = &b->s[i]->pg;
        g->fit = 1;
        if (!d || d->ph <= 0) continue;
        g->turn = d->pw > d->ph ? 2 : 1;
        for (int k = 0; k < LEN(PAPERS); k++)
            if (fabsf(MIN(d->pw, d->ph) - PAPERS[k].w) < 4 && fabsf(MAX(d->pw, d->ph) - PAPERS[k].h) < 4) g->paper = k;
        g->ml = clampf(d->ml, 18, 150), g->mr = clampf(d->mr, 18, 150), g->mt = clampf(d->mt, 18, 150),
        g->mb = clampf(d->mb, 18, 150);
    }
}

void doc_cells(struct book *b, struct rdoc *d, bool alone) {
    int ntab = 0, texts = 0, cols = 1;
    if (d->stale) rd_layout(d);
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->a.tbl) {
            if (!i || d->p[i - 1]->a.tbl != d->p[i]->a.tbl) ntab++;
            cols = MAX(cols, d->p[i]->a.col + d->p[i]->a.span);
        } else texts += d->p[i]->n > 0;
    if (alone && ntab) {
        int k = 0;
        char head[80] = "";
        for (int i = 0; i < d->np;) {
            if (!d->p[i]->a.tbl) {
                char *t = d->p[i]->n &&
                        (d->st[d->p[i]->a.style].outline || d->p[i]->a.style == S_CAPTION ||
                            d->p[i]->a.style == S_TITLE)
                    ? para_text(d->p[i], false)
                    : NULL;
                if (t && *t) snprintf(head, sizeof(head), "%s", t);
                free(t);
                i++;
                continue;
            }
            if (k) ws_new(b, NULL, k);
            sheet_name(b, k, *head ? head : sfmt("Table %d", k + 1));
            *head = 0;
            table_cells(b, k, 0, d, i, true);
            u32 id = d->p[i]->a.tbl;
            while (i < d->np && d->p[i]->a.tbl == id) i++;
            k++;
        }
        if (texts) cv_note("The text around the tables is left out");
        one_wide(b, d);
        bk_ready(b);
        return;
    }
    // everything below each other; long texts lie across all columns
    char name[64];
    snprintf(name, sizeof(name), "%s", d->title);
    sheet_name(b, 0, *name ? name : "Document");
    struct ws *w = b->s[0];
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->a.tbl && (!i || d->p[i - 1]->a.tbl != d->p[i]->a.tbl)) {
            struct rtable *t = rd_table(d, d->p[i]->a.tbl);
            for (int c = 0; t && c < t->ncol; c++) col_wide(w, c, MAX(c < w->ncol ? w->col[c].w : 0, t->w[c]));
        }
    if (cols == 1 && (!w->ncol || w->col[0].w < 480)) col_wide(w, 0, 480);
    float wide = 0;
    for (int c = 0; c < cols; c++) wide += c < w->ncol && w->col[c].w > 0 ? w->col[c].w : w->dw;
    while (wide < 430 && cols < 12) wide += w->dw, cols++;
    int row = 0;
    bool pics = false;
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i];
        if (p->a.tbl) {
            if (row) row++;
            row = table_cells(b, 0, row, d, i, false) + 1;
            u32 id = p->a.tbl;
            while (i < d->np && d->p[i]->a.tbl == id) i++;
            continue;
        }
        i++;
        for (int r = 0; r < p->nr; r++) pics |= p->r[r].a.pic != 0;
        char *s = para_text(p, true);
        if (*s) {
            int h = d->st[p->a.style].outline;
            struct cattr k = p->r[0].a;
            if (h || p->a.style == S_TITLE) {
                if (row) row++;
            }
            struct sstr *t = ss_new(s, strlen(s));
            cell_set(w, row, 0, (struct val){ .t = V_TEXT, .s = t->s });
            ss_free(t);
            struct xf x = { .size = CLAMP((int)k.size, 14, 48),
                .fl = k.fl & (C_BOLD | C_ITALIC | C_UNDER | C_STRIKE),
                .col = k.col,
                .wrap = 1,
                .valign = CV_TOP,
                .align = p->a.align == A_CENTER ? CA_CENTER
                    : p->a.align == A_RIGHT     ? CA_RIGHT
                                                : CA_LEFT,
                .bg = p->a.shade };
            struct area g = { row, 0, row, cols - 1 };
            if (cols > 1) area_join(b, 0, g, true);
            area_look(b, 0, g, XF_SIZE | XF_FL | XF_COL | XF_WRAP | XF_VALIGN | XF_ALIGN | XF_BG, x,
                C_BOLD | C_ITALIC | C_UNDER | C_STRIKE);
            // programs do not measure joined cells: the height that the text needs
            float z = x.size / 2.0f, tw = 0;
            int f = k.fl & C_BOLD ? F_BOLD : F_REG, lines = 0;
            for (char *q = s; *q; q += strcspn(q, "\n"), q += *q == '\n') {
                tw = text_wn(f, z, q, strcspn(q, "\n"));
                lines += MAX(1, (int)ceilf(tw * 1.06f / MAX(wide - 8, 20)));
            }
            own_row(w, row)->h = clampf(lines * z * 1.32f + 5, 15, 400);
            row++;
        }
        free(s);
    }
    if (pics) cv_note("Pictures are left out, a table has no place for them");
    one_wide(b, d);
    bk_ready(b);
}

static struct book *doc_book(struct rdoc *d, bool alone) {
    struct book *b = bk_new();
    doc_cells(b, d, alone);
    return b;
}

// ---- texts become slides ----------------------------------------------------------------------------------
static struct obj *role(struct slide *s, int r, int nth) {
    for (int i = 0; i < s->n; i++)
        if (s->o[i]->role == r && !nth--) return s->o[i];
    return NULL;
}

static void obj_line(struct obj *o, const struct rdoc *d, const struct para *q, int list, int level,
    bool strong) {  // a paragraph of a text into a box
    struct rdoc *t = o->t;
    struct para *p = rp_new(t, 0);
    p->a.list = list;
    p->a.level = MIN(level, 8);
    p->a.checked = q ? q->a.checked : 0;
    struct cattr a = t->st[0].c;
    a.size = box_size(t, level);
    if (strong) a.fl |= C_BOLD;
    p->r[0].a = a;
    int at = 0;
    for (int r = 0; q && r < q->nr; r++) {
        struct cattr k = q->r[r].a, b = a;
        if (!k.pic && q->r[r].n) {
            b.fl |= k.fl & (C_BOLD | C_ITALIC | C_UNDER | C_STRIKE | C_SUPER | C_SUB);
            if (k.link && k.link <= d->nlink)
                b.link = rd_link(t, d->link[k.link - 1]), b.col = t->lcol, b.fl |= C_UNDER;
            if (rd_family(d->font[k.font < d->nfont ? k.font : 0]) == 2) b.font = rd_font(t, "JetBrains Mono");
            struct str s = { 0 };
            for (int i = at; i < at + q->r[r].n; i++) put(&s, q->s[i] == '\t' ? " " : q->s + i, 1);
            rp_add(p, s.b, s.n, b);
            free(s.b);
        }
        at += q->r[r].n;
    }
    if (t->np == 1 && !t->p[0]->n) {
        rp_free(t->p[0]);
        t->p[0] = p;
        t->stale = true;
    } else rd_push(t, p);
}

static void obj_words(struct obj *o, const char *s) {
    if (!o || !*s) return;
    struct rdoc *t = o->t;
    while (t->np > 1) rp_free(t->p[--t->np]);
    struct para *p = rp_new(t, 0);
    struct cattr a = t->st[0].c;
    a.size = box_size(t, 0);
    p->a.align = t->st[0].p.align;
    p->r[0].a = a;
    rp_add(p, s, -1, a);
    rp_free(t->p[0]);
    t->p[0] = p;
    rd_ready(t);
}

static float text_high(struct obj *o) {  // of the text, compared with its box
    struct rect r = shape_inner(o);
    float w = r.w - o->ml - o->mr, h = r.h - o->mt - o->mb;
    o->t->pw = MAX(w, 10);
    o->t->stale = true;
    rd_layout(o->t);
    return o->t->height / MAX(h, 1);
}

struct build {
    struct deck *k;
    struct slide *s;
    struct obj *body;
    char title[300];
    int part;
    bool fresh;
};

static void slide_put_(struct build *x, int lay) {
    if (x->fresh && x->k->ns == 1 && x->s) {
        slide_drop(x->k, 0);
        x->fresh = false;
    }
    x->s = slide_new(x->k, lay);
    slide_put(x->k, x->k->ns, x->s);
    x->part++;
    obj_words(role(x->s, RO_TITLE, 0), x->part > 1 ? sfmt("%s (%d)", x->title, x->part) : x->title);
    x->body = role(x->s, RO_BODY, 0);
}

static void drop_last(struct rdoc *t) { rp_free(t->p[--t->np]); }

static void slide_text(struct build *x, const struct rdoc *d, const struct para *p, int list, int level, bool strong) {
    if (!x->body) slide_put_(x, 1);
    obj_line(x->body, d, p, list, level, strong);
    if (x->body->t->np > 1 && text_high(x->body) > 1.18f) {  // full: this one starts the next slide
        drop_last(x->body->t);
        rd_ready(x->body->t);
        slide_put_(x, 1);
        obj_line(x->body, d, p, list, level, strong);
    }
}

static void table_slides(struct build *x, struct rdoc *d, int i, int end) {
    u32 id = d->p[i]->a.tbl;
    struct rtable *t = rd_table(d, id);
    int cols = t ? t->ncol : 1, rows = 0, at = 0;
    for (int k = i; k < end; k++) rows = MAX(rows, d->p[k]->a.row + 1);
    const int most = 11;
    bool head = true;
    while (at < rows) {
        slide_put_(x, 5);
        int n = MIN(rows - at, most - (at > 0));
        if (rows - at - n == 1) n++;
        struct obj *o = obj_new(OB_TABLE);
        struct obj *tt = role(x->s, RO_TITLE, 0);
        o->x = 56;
        o->y = 126;
        if (tt) o->x = tt->x + 7, o->y = MAX(o->y, tt->y + tt->h + 14);
        o->w = x->k->w - 2 * o->x;
        o->h = 34 * (n + (at > 0));
        obj_table(x->k, x->s, o, n + (at > 0), cols);
        struct rtable *g = &o->t->tb[0];
        float sum = 0;
        for (int c = 0; t && c < cols; c++) sum += t->w[c];
        for (int c = 0; t && sum > 0 && c < cols; c++) g->w[c] = o->w * t->w[c] / sum;
        for (int k = i; k < end; k++) {
            struct para *p = d->p[k];
            int r = p->a.row >= at && p->a.row < at + n ? p->a.row - at + (at > 0) : at && !p->a.row && head ? 0 : -1;
            if (r < 0) continue;
            for (int q = 0; q < o->t->np; q++)
                if (o->t->p[q]->a.row == r && o->t->p[q]->a.col == p->a.col) {
                    struct para *c = o->t->p[q];
                    struct cattr a = c->r[0].a;
                    int from = 0;
                    if (c->n) rp_add(c, "\v", 1, a);
                    for (int m = 0; m < p->nr; m++) {
                        struct cattr b = a;
                        b.fl |= p->r[m].a.fl & (C_BOLD | C_ITALIC | C_UNDER | C_STRIKE);
                        if (!p->r[m].a.pic && p->r[m].n) rp_add(c, p->s + from, p->r[m].n, b);
                        from += p->r[m].n;
                    }
                    c->a.align = p->a.align;
                    if (p->a.span > 1) c->a.span = p->a.span;
                    break;
                }
        }
        // cells below a wide one go away
        for (int q = o->t->np - 1; q > 0; q--)
            for (int m = q - 1; m >= 0 && o->t->p[m]->a.row == o->t->p[q]->a.row; m--)
                if (o->t->p[m]->a.span > 1 && o->t->p[m]->a.col + o->t->p[m]->a.span > o->t->p[q]->a.col) {
                    rp_free(o->t->p[q]);
                    memmove(o->t->p + q, o->t->p + q + 1, (--o->t->np - q) * sizeof(*o->t->p));
                    break;
                }
        for (int size = 32; size >= 14; size -= 2) {
            for (int q = 0; q < o->t->np; q++)
                for (int m = 0; m < o->t->p[q]->nr; m++) o->t->p[q]->r[m].a.size = size;
            for (int q = 0; q < o->t->np; q++) o->t->p[q]->lw = 0;
            g->minh = size * 1.0f;
            o->t->stale = true;
            rd_layout(o->t);
            if (o->t->height <= x->k->h - o->y - 40) break;
        }
        rd_ready(o->t);
        rd_layout(o->t);
        o->h = o->t->height;
        obj_add(x->s, o);
        x->body = NULL;
        at += n;
    }
}

static void pic_slide(struct build *x, const u8 *b, size_t n, const char *ext, float w, float h, bool alone) {
    slide_put_(x, alone ? 7 : 5);
    struct obj *t = role(x->s, RO_TITLE, 0), *o = obj_new(OB_PIC);
    float top = alone ? 0
        : t           ? t->y + t->h + 12
                      : 126,
          side = alone ? 0 : 56, rw = x->k->w - 2 * side, rh = x->k->h - top - (alone ? 0 : 40),
          z = MIN(rw / w, rh / h);
    if (!alone) z = MIN(z, 2.2f);
    o->pic = pict_new(b, n, ext);
    if (!o->pic) {
        obj_free(o);
        return;
    }
    o->w = w * z;
    o->h = h * z;
    o->x = side + (rw - o->w) / 2;
    o->y = top + (rh - o->h) / 2;
    o->lw = 0;
    obj_add(x->s, o);
    x->body = NULL;
}

static struct deck *doc_deck(struct rdoc *d, const struct cvopt *op) {
    struct deck *k = deck_new(CLAMP(op->design, 0, ndesigns() - 1));
    if (d->stale) rd_layout(d);
    char title[300] = "", sub[300] = "";
    int start = 0, skip = -1;
    for (int i = 0; i < d->np && i < 12; i++) {  // the title of the text
        struct para *p = d->p[i];
        if (!p->n || p->a.tbl) continue;
        char *t = para_text(p, false);
        if (!*title && (p->a.style == S_TITLE || (p->a.style == S_H1 && i < 3))) {
            // a first heading only when it is the only one of its size
            int same = 0;
            for (int j = 0; j < d->np; j++) same += d->p[j]->a.style == p->a.style;
            if (p->a.style == S_TITLE || same == 1) {
                snprintf(title, sizeof(title), "%s", t);
                start = i + 1;
                skip = i;
            }
        } else if (*title && !*sub && p->a.style == S_SUBTITLE) {
            snprintf(sub, sizeof(sub), "%s", t);
            start = i + 1;
        }
        free(t);
        if (*title && (*sub || i > skip)) break;
    }
    if (!*title) snprintf(title, sizeof(title), "%s", d->title);
    struct slide *s0 = own_slide(k, 0);
    obj_words(role(s0, RO_TITLE, 0), title);
    obj_words(role(s0, RO_SUB, 0), *sub ? sub : d->author);
    struct build x = { .k = k };
    snprintf(x.title, sizeof(x.title), "%s", title);
    int split = 2;  // headings down to this size start a slide
    int h1 = 0;
    for (int i = start; i < d->np; i++) h1 += d->st[d->p[i]->a.style].outline == 1;
    (void)h1;
    for (int i = start; i < d->np;) {
        struct para *p = d->p[i];
        cv_part(.8f * i / d->np);
        int h = d->st[p->a.style].outline;
        if (p->a.tbl) {
            int e = i;
            while (e < d->np && d->p[e]->a.tbl == p->a.tbl) e++;
            table_slides(&x, d, i, e);
            i = e;
            continue;
        }
        if (h && h <= split && p->n) {
            char *t = para_text(p, false);
            snprintf(x.title, sizeof(x.title), "%s", t);
            free(t);
            x.part = 0;
            x.body = NULL;
            // nothing below it: a slide between two parts
            int e = i + 1;
            while (e < d->np && !d->p[e]->n && !d->p[e]->a.tbl) e++;
            int next = e < d->np && !d->p[e]->a.tbl ? d->st[d->p[e]->a.style].outline : 0;
            if (e >= d->np || (next && next <= h + 1 && next <= split)) {
                slide_put_(&x, 2);
                x.body = NULL;
                x.part = 0;
            }
            i++;
            continue;
        }
        bool pic = false;
        for (int r = 0; r < p->nr; r++) {
            struct cattr a = p->r[r].a;
            if (a.pic && a.pic <= d->npic && p->r[r].n >= 3) {
                struct rpic *g = &d->pic[a.pic - 1];
                pic_slide(&x, g->data, g->n, g->ext, g->w, g->h, false);
                pic = true;
            }
        }
        char *t = para_text(p, false);
        bool any = false;
        for (char *q = t; *q; q++) any |= *q != ' ' && *q != '\n';
        free(t);
        if (any) {
            if (pic || (p->a.style == S_CAPTION && x.s && !x.body)) {  // the words below a picture
                struct obj *o = obj_text(k, x.s, OB_BOX);
                o->x = 56;
                o->w = k->w - 112;
                o->y = k->h - 44;
                o->h = 30;
                o->va = VA_M;
                o->fill = 0;
                o->lw = 0;
                o->fit = FIT_SHRINK;
                o->t->st[0].c.size = 28;
                o->t->st[0].p.align = A_CENTER;
                obj_line(o, d, p, 0, 0, false);
                for (int m = 0; m < o->t->np; m++) o->t->p[m]->a.align = A_CENTER;
                rd_ready(o->t);
                obj_add(x.s, o);
            } else
                slide_text(&x, d, p,
                    h ? 0
                        : p->a.list ? p->a.list
                                    : LS_BULLET,
                    h ? 0
                        : p->a.list ? p->a.level
                                    : 0,
                    h > 0);
        }
        i++;
    }
    for (int i = 0; i < k->ns; i++)
        for (int j = 0; j < k->s[i]->n; j++)
            if (k->s[i]->o[j]->t) rd_ready(k->s[i]->o[j]->t);
    // empty places of the design do not stay
    for (int i = 0; i < k->ns; i++) {
        struct slide *s = k->s[i];
        for (int j = s->n - 1; j >= 0; j--)
            if (s->o[j]->role && obj_empty(s->o[j]) && s->o[j]->role != RO_TITLE) {
                obj_free(s->o[j]);
                memmove(s->o + j, s->o + j + 1, (--s->n - j) * sizeof(*s->o));
            }
    }
    snprintf(k->title, sizeof(k->title), "%s", title);
    snprintf(k->author, sizeof(k->author), "%s", d->author);
    deck_ready(k);
    return k;
}

// ---- tables become slides ------------------------------------------------------------------------------------
// the numbers of a chart as a table from A1 on, names above and on the left; `g` shows it from there
static void chart_cells(struct book *b, const struct chart *k, struct book *to, int sh, struct chart *g) {
    struct cser *s;
    struct cref cat;
    int ns = chart_parts(b, k, &s, &cat), np = 0;
    struct ws *w = own_ws(to, sh);
    for (int i = 0; i < ns; i++) {
        char t[60];
        chart_name(b, &s[i], i, t);
        cell_set(w, 0, i + 1, (struct val){ .t = V_TEXT, .s = t });
        for (int col = 0; col < 2; col++) {  // the names once, the values of every series
            const struct cref *q = !col ? k->kind == CH_SCATTER ? &s[0].at[CR_X] : &cat : &s[i].at[CR_VAL];
            if ((!col && i) || q->sh < 0) continue;
            int n = 0, c1 = !col && k->kind != CH_SCATTER && q->g.r1 > q->g.r0 ? q->g.c0 : q->g.c1;
            for (int r = q->g.r0; r <= q->g.r1 && n < 2000; r++)
                for (int c = q->g.c0; c <= c1 && n < 2000; c++, n++) {
                    struct val v = bk_val(b, q->sh, r, c);
                    const char *f = b->fmt[b->xf[xf_at(b->s[q->sh], r, c)].fmt];
                    if (v.t == V_NONE || v.t == V_ERR) continue;
                    if (!col && k->kind != CH_SCATTER) {
                        char d[200];
                        cell_text(b, q->sh, r, c, d, sizeof(d), NULL, NULL);
                        struct sstr *z = ss_new(d, strlen(d));
                        cell_set(w, n + 1, 0, (struct val){ .t = V_TEXT, .s = z->s });
                        ss_free(z);
                        continue;
                    }
                    cell_set(w, n + 1, col ? i + 1 : 0, v);
                    if (v.t == V_NUM && strcasecmp(f, "General"))
                        cell_own(w, n + 1, col ? i + 1 : 0)->xf = xf_id(to, (struct xf){ .fmt = fmt_id(to, f) });
                }
            np = MAX(np, n);
        }
    }
    g->kind = k->kind;
    g->sh = sh;
    g->data = (struct area){ 0, 0, np, MAX(ns, 1) };
    g->head_row = true;
    g->head_col = k->kind != CH_SCATTER || (ns && s[0].at[CR_X].sh >= 0) || cat.sh >= 0;
    if (!g->head_col && ns) g->data.c0 = 1;
    g->by_row = false;
    g->stacked = k->stacked;
    g->legend = k->legend;
    g->labels = k->labels;
    g->smooth = k->smooth;
    g->lined = k->lined;
    memcpy(g->xt, k->xt, sizeof(g->xt));
    memcpy(g->yt, k->yt, sizeof(g->yt));
    free(s);
}

static struct deck *book_deck(struct book *b, const char *path, const struct cvopt *op, char *err, int en) {
    struct deck *k = deck_new(CLAMP(op->design, 0, ndesigns() - 1));
    char title[200];
    stem(path, title, sizeof(title));
    obj_words(role(own_slide(k, 0), RO_TITLE, 0), title);
    snprintf(k->title, sizeof(k->title), "%s", title);
    struct build x = { .k = k };
    double rows = 0;
    for (int s = 0; s < b->ns; s++) rows += b->s[s]->hidden ? 0 : MAX(0, area_used(b->s[s]).r1 + 1);
    if (rows > 2000) {
        snprintf(err, en,
            "This table has %.0f rows. That would become %.0f slides; slides are possible up to 2000 rows.", rows,
            rows / 11);
        deck_free(k);
        return NULL;
    }
    for (int s = 0; s < b->ns; s++) {
        struct ws *w = b->s[s];
        struct area u = area_used(w);
        if (w->hidden) {
            cv_note("The hidden table “%s” is left out", w->name);
            continue;
        }
        snprintf(x.title, sizeof(x.title), "%s", w->name);
        x.part = 0;
        for (int i = 0; i < w->nch; i++) {
            const struct chart *g = w->ch[i];
            if (g->sh < 0) continue;
            slide_put_(&x, 5);
            struct obj *t = role(x.s, RO_TITLE, 0), *o = obj_new(OB_CHART);
            if (*g->title) obj_words(t, g->title);
            o->bk = bk_new();
            obj_chart(k, o, g->kind);
            chart_cells(b, g, o->bk, 0, o->ch);
            bk_ready(o->bk);
            o->x = 56;
            o->y = t ? MAX(126, t->y + t->h + 12) : 126;
            o->w = k->w - 112;
            o->h = k->h - o->y - 40;
            obj_add(x.s, o);
        }
        if (u.r1 < 0) continue;
        if (w->nch) x.part = 0;
        // a line above the table with one cell is its title
        int from = 0;
        for (int r = 0, any = 0; r <= u.r1 && u.c1 > 0; r++) {
            const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
            int n = 0, c = 0;
            for (int i = 0; q && i < q->n; i++)
                if (q->c[i].t != V_NONE) n++, c = q->c[i].col;
            if (n > 1) break;
            if (!n) continue;
            char t8[200];
            cell_text(b, s, r, c, t8, sizeof(t8), NULL, NULL);
            int e = r + 1;
            while (e <= u.r1 && (e >= w->nrow || !w->row[e] || !w->row[e]->n)) e++;
            if (e > u.r1 || any > 1) break;  // nothing but such lines: they are the table
            if (!any++) snprintf(x.title, sizeof(x.title), "%s", t8);
            else snprintf(x.title + strlen(x.title), sizeof(x.title) - strlen(x.title), " – %s", t8);
            from = r + 1;
        }
        // through a text document with the same table: its slides look the same
        for (int c0 = 0; c0 <= u.c1; c0 += 9) {
            struct rdoc *d = rd_new();
            struct rtable *t = rd_table(d, 0);
            u32 id = t->id;
            t->ncol = MIN(9, u.c1 - c0 + 1);
            pos_ready(b, s);
            for (int c = 0; c < t->ncol; c++) t->w[c] = MAX(20, col_x(c0 + c + 1) - col_x(c0 + c));
            int row = 0;
            for (int r = from; r <= u.r1; r++) {
                const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
                bool any = false;
                for (int i = 0; q && i < q->n; i++) any |= q->c[i].t != V_NONE;
                if (!any || q->hidden || q->filtered) continue;
                for (int c = 0; c < MIN(9, u.c1 - c0 + 1); c++) {
                    char t8[600];
                    struct val v;
                    cell_text(b, s, r, c0 + c, t8, sizeof(t8), NULL, &v);
                    struct para *p = line_new(d, 0, t8, -1);
                    in_cell(p, id, row, c, 1, !row);
                    p->a.align = v.t == V_NUM ? A_RIGHT : A_LEFT;
                    if (b->xf[xf_at(w, r, c0 + c)].fl & C_BOLD) bold(p);
                    rd_push(d, p);
                }
                row++;
            }
            rd_ready(d);
            int i = 0;
            while (i < d->np && !d->p[i]->a.tbl) i++;
            int e = i;
            while (e < d->np && d->p[e]->a.tbl) e++;
            if (e > i) table_slides(&x, d, i, e);
            rd_free(d);
        }
    }
    deck_ready(k);
    return k;
}

// ---- slides become text ------------------------------------------------------------------------------------------
static int by_place(const void *a, const void *b) {
    const struct obj *p = *(struct obj *const *)a, *q = *(struct obj *const *)b;
    int t = (q->role == RO_TITLE) - (p->role == RO_TITLE), u = (q->role == RO_SUB) - (p->role == RO_SUB);
    if (t || u) return t ? t : u;
    if (fabsf(p->y - q->y) > 24) return p->y < q->y ? -1 : 1;
    return p->x < q->x ? -1 : p->x > q->x;
}

static struct para *take(struct rdoc *d, const struct rdoc *t, const struct para *q,
    int style) {  // words and their marks, not the sizes of the slide
    struct para *p = rp_new(d, style);
    struct cattr base = p->r[0].a;
    int at = 0;
    for (int r = 0; r < q->nr; r++) {
        struct cattr k = q->r[r].a, a = base;
        if (q->r[r].n && !k.pic) {
            a.fl |= k.fl & (style ? C_ITALIC | C_UNDER | C_STRIKE | C_SUPER | C_SUB : 0x3F);
            if (k.link && k.link <= t->nlink && t->link[k.link - 1][0] != '#')
                a.link = rd_link(d, t->link[k.link - 1]), a.col = RGB(0x1A5FD0), a.fl |= C_UNDER;
            if (rd_family(t->font[k.font < t->nfont ? k.font : 0]) == 2) a.font = 2;
            rp_add(p, q->s + at, q->r[r].n, a);
        }
        at += q->r[r].n;
    }
    return p;
}

static struct rdoc *deck_doc(struct deck *k, const char *path, const struct cvopt *op) {
    struct rdoc *d = new_doc(path);
    if (*k->title) snprintf(d->title, sizeof(d->title), "%s", k->title);
    snprintf(d->author, sizeof(d->author), "%s", k->author);
    float z = (d->pw - d->ml - d->mr) / k->w;
    for (int i = 0; i < k->ns; i++) {
        struct slide *s = k->s[i];
        cv_part(.8f * i / k->ns);
        struct obj **o = malloc(MAX(1, s->n) * sizeof(*o));
        memcpy(o, s->o, s->n * sizeof(*o));
        qsort(o, s->n, sizeof(*o), by_place);
        for (int j = 0; j < s->n; j++) {
            struct obj *q = o[j];
            if (obj_empty(q)) continue;
            if (q->kind == OB_PIC && q->pic) add_pic(d, q->pic->data, q->pic->n, q->pic->ext, q->w * z, q->h * z, NULL);
            else if (q->kind == OB_CHART && q->bk && q->ch) {
                size_t n;
                struct chart g = *q->ch;
                g.ink = 0;
                u8 *b = chart_png(q->bk, &g, q->w * .75f, q->h * .75f, &n);
                if (b) add_pic(d, b, n, "png", q->w * z, q->h * z, NULL);
                free(b);
            } else if (q->kind == OB_TABLE && q->t && q->t->ntb) {
                struct rtable *g = &q->t->tb[0], *t = rd_table(d, 0);
                u32 id = t->id;
                t->ncol = MIN(g->ncol, 32);
                float sum = 0;
                for (int c = 0; c < t->ncol; c++) sum += g->w[c];
                for (int c = 0; c < t->ncol; c++) t->w[c] = g->w[c] * MIN((d->pw - d->ml - d->mr) / MAX(sum, 1), .75f);
                for (int m = 0; m < q->t->np; m++) {
                    struct para *p = take(d, q->t, q->t->p[m], 0);
                    struct pattr a = q->t->p[m]->a;
                    in_cell(p, id, a.row, a.col, a.span, a.head);
                    p->a.vjoin = a.vjoin;
                    p->a.va = a.va ? a.va : g->top ? VC_TOP : VC_MIDDLE;
                    p->a.align = a.align;
                    rd_push(d, p);
                }
                rd_push(d, rp_new(d, 0));
            } else if (q->t)
                for (int m = 0; m < q->t->np; m++) {
                    struct para *w = q->t->p[m];
                    if (!w->n) continue;
                    struct para *p = take(d, q->t, w,
                        q->role == RO_TITLE     ? i ? S_H1 : S_TITLE
                            : q->role == RO_SUB ? S_SUBTITLE
                                                : 0);
                    if (!p->a.style) {
                        p->a.list = w->a.list;
                        p->a.level = w->a.level;
                        p->a.checked = w->a.checked;
                    }
                    rd_push(d, p);
                }
        }
        free(o);
        if (s->notes && op->notes) {
            bool first = true;
            for (int m = 0; m < s->notes->np; m++)
                if (s->notes->p[m]->n) {
                    struct para *p = take(d, s->notes, s->notes->p[m], S_QUOTE);
                    if (first) {
                        struct para *h = rp_new(d, S_QUOTE);
                        struct cattr a = h->r[0].a;
                        a.fl |= C_BOLD;
                        rp_add(h, "Notes: ", -1, a);
                        rp_add(h, p->s, p->n, p->r[0].a);
                        rp_free(p);
                        p = h;
                        first = false;
                    }
                    rd_push(d, p);
                }
        } else if (s->notes && s->notes->np && s->notes->p[0]->n) cv_note("The notes of the slides are left out");
    }
    rd_ready(d);
    return d;
}

static struct book *deck_book(struct deck *k, const struct cvopt *op) {
    struct book *b = bk_new();
    int sh = 0;
    if (!op->alone) {  // what is on the slides, one row for each
        sheet_name(b, 0, "Slides");
        static const char *const H[] = { "Slide", "Title", "Text", "Notes" };
        static const float W[] = { 40, 170, 330, 220 };
        for (int c = 0; c < 4; c++) cell_type(b, 0, 0, c, H[c]), col_wide(b->s[0], c, W[c]);
        for (int i = 0; i < k->ns; i++) {
            struct slide *s = k->s[i];
            struct str t = { 0 };
            put(&t, "", 0);
            char title[300] = "";
            struct obj **o = malloc(MAX(1, s->n) * sizeof(*o));
            memcpy(o, s->o, s->n * sizeof(*o));
            qsort(o, s->n, sizeof(*o), by_place);
            for (int j = 0; j < s->n; j++) {
                if (!o[j]->t || o[j]->kind == OB_TABLE || obj_empty(o[j])) continue;
                char *q = rd_text(o[j]->t, false);
                if (o[j]->role == RO_TITLE && !*title) snprintf(title, sizeof(title), "%s", q);
                else putf(&t, "%s%s", t.n ? "\n" : "", q);
                free(q);
            }
            free(o);
            char *nt = s->notes ? rd_text(s->notes, false) : NULL;
            cell_set(b->s[0], i + 1, 0, (struct val){ .t = V_NUM, .n = i + 1 });
            const char *v[3] = { title, t.b, nt ? nt : "" };
            for (int c = 0; c < 3; c++)
                if (*v[c]) {
                    struct sstr *q = ss_new(v[c], strlen(v[c]));
                    cell_set(b->s[0], i + 1, c + 1, (struct val){ .t = V_TEXT, .s = q->s });
                    ss_free(q);
                }
            free(t.b);
            free(nt);
        }
        area_look(
            b, 0, (struct area){ 0, 0, 0, 3 }, XF_FL | XF_BG, (struct xf){ .fl = C_BOLD, .bg = RGB(0xEEF1F6) }, C_BOLD);
        area_look(
            b, 0, (struct area){ 0, 0, k->ns, 3 }, XF_WRAP | XF_VALIGN, (struct xf){ .wrap = 1, .valign = CV_TOP }, 0);
        b->s[0]->fr = 1;
        sh = 1;
    }
    for (int i = 0; i < k->ns; i++)
        for (int j = 0; j < k->s[i]->n; j++) {
            struct obj *o = k->s[i]->o[j];
            if (o->kind != OB_TABLE && o->kind != OB_CHART) continue;
            char name[60], t[60];
            slide_title(k, i, t, sizeof(t));
            snprintf(name, sizeof(name), "%.40s", *t ? t : sfmt("Slide %d", i + 1));
            if (sh) ws_new(b, NULL, sh);
            sheet_name(b, sh, name);
            if (o->kind == OB_TABLE && o->t) table_cells(b, sh, 0, o->t, 0, true);
            else if (o->bk && o->ch) {
                struct chart *g = calloc(1, sizeof(*g));
                g->ref = 1;
                chart_cells(o->bk, o->ch, b, sh, g);
                memcpy(g->title, o->ch->title, sizeof(g->title));
                struct ws *w = b->s[sh];
                g->x = (g->data.c1 + 2) * w->dw;
                g->y = 10;
                g->w = 380;
                g->h = 230;
                if (!*g->title) snprintf(g->title, sizeof(g->title), "%s", name);
                w->ch = realloc(w->ch, (w->nch + 1) * sizeof(*w->ch));
                w->ch[w->nch++] = g;
            }
            sh++;
        }
    if (!sh) sheet_name(b, 0, "Slides");
    one_wide(b, NULL);
    bk_ready(b);
    return b;
}

// ---- pictures become documents
// ---------------------------------------------------------------------------------------
static struct rdoc *pics_doc(char *const *in, int n, const struct cvopt *op, char *err, int en) {
    struct rdoc *d = new_doc(in[0]);
    if (op->paper == 2) d->pw = 612, d->ph = 792;
    d->ml = d->mr = d->mt = d->mb = 40;
    int good = 0;
    for (int i = 0; i < n; i++) {
        size_t m;
        const u8 *b = file_map(in[i], &m);
        int k = b ? rd_pic(d, b, m, file_ext(in[i]), 0, 0) : 0;
        if (b) file_unmap(b, m);
        cv_part(.7f * i / n);
        if (!k) {
            cv_note("“%s” is no picture that can be read", base_name(in[i]));
            continue;
        }
        struct rpic *g = &d->pic[k - 1];
        float w = d->pw - 80, h = d->ph - 96, z = MIN(w / g->w, h / g->h);
        z = MIN(z, 4.0f / 3);  // not larger than 72 dots per inch
        g->w *= z;
        g->h *= z;
        struct para *p = rp_new(d, 0);
        struct cattr a = p->r[0].a;
        a.pic = k;
        rp_add(p, "\xEF\xBF\xBC", 3, a);
        p->a.align = A_CENTER;
        p->a.after = 0;
        p->a.page_break = good++ > 0;
        rd_push(d, p);
    }
    if (!good) {
        snprintf(err, en, "The picture cannot be read.");
        rd_free(d);
        return NULL;
    }
    rd_ready(d);
    return d;
}

static struct deck *pics_deck(char *const *in, int n, const struct cvopt *op, char *err, int en) {
    struct deck *k = deck_new(CLAMP(op->design, 0, ndesigns() - 1));
    struct build x = { .k = k, .fresh = true, .s = k->s[0] };
    int good = 0;
    for (int i = 0; i < n; i++) {
        size_t m;
        int w, h;
        const u8 *b = file_map(in[i], &m);
        if (b && image_size(b, m, &w, &h)) {
            pic_slide(&x, b, m, file_ext(in[i]), w, h, true);
            good++;
        } else cv_note("“%s” is no picture that can be read", base_name(in[i]));
        if (b) file_unmap(b, m);
        cv_part(.7f * i / n);
    }
    if (!good) {
        snprintf(err, en, "The picture cannot be read.");
        deck_free(k);
        return NULL;
    }
    stem(in[0], k->title, sizeof(k->title));
    deck_ready(k);
    return k;
}

static int pics_pdf(char *const *in, int n, const char *out, const struct cvopt *op, char *err, int en) {
    char t[200];
    stem(in[0], t, sizeof(t));
    struct pdf *f = pdf_new(t);
    pdf_to(f, out);
    int good = 0;
    for (int i = 0; i < n; i++) {
        size_t m;
        int w, h;
        const u8 *b = file_map(in[i], &m);
        if (b && image_size(b, m, &w, &h)) {
            float pw = op->paper == 2 ? 612 : 595.3f, ph = op->paper == 2 ? 792 : 841.9f, edge = 24;
            if (w > h) {
                float q = pw;
                pw = ph;
                ph = q;
            }
            float z = MIN((pw - 2 * edge) / w, (ph - 2 * edge) / h);
            if (op->paper == 1) {  // the page is the picture: 150 dots per inch, but no wall paper
                z = MIN(.48f, 2000.0f / MAX(w, h));
                pw = w * z;
                ph = h * z;
            }
            struct canvas *c = pdf_page(f, pw, ph);
            pm_draw(c, b, m, R((pw - w * z) / 2, (ph - h * z) / 2, w * z, h * z), NULL, 1);
            pm_drop(b);
            good++;
        } else cv_note("“%s” is no picture that can be read", base_name(in[i]));
        if (b) file_unmap(b, m);
        cv_part((float)(i + 1) / n);
    }
    if (!good) {
        pdf_page(f, 100, 100);
        pdf_save(f, out);
        unlink(out);
        snprintf(err, en, "The picture cannot be read.");
        return -1;
    }
    if (pdf_save(f, out)) {
        snprintf(err, en, "%s", strerror(errno));
        return -1;
    }
    return 0;
}

static int pic_pic(const char *in, const char *out, int kind, const struct cvopt *op, char *err, int en) {
    size_t n;
    const u8 *b = file_map(in, &n);
    if (!b) {
        snprintf(err, en, "%s", strerror(errno));
        return -1;
    }
    struct pohow how = { .quality = op->quality, .alpha = true };
    int po = po_kind(sfmt("x.%s", CKIND[kind].ext)), r = -1;
    struct pixin *p = pixin_open(b, n, 1);
    if (p && pixin_turn(p) <= 1) {  // row by row
        int w = pixin_w(p), h = pixin_h(p);
        struct pixout *o = po_open(out, po, w, h, &how, err, en);
        u32 *row = malloc(w * 4);
        bool ok = o != NULL;
        for (int k = 0; ok && k < po_passes(o); k++) {
            if (k) pixin_close(p), ok = (p = pixin_open(b, n, 1)) != NULL;
            for (int y = 0; ok && y < h; y++) {
                ok = pixin_row(p, row) && po_rows(o, row, 1, w);
                if (!(y & 63)) cv_part((k + (float)y / h) / po_passes(o));
            }
        }
        if (o && po_close(o, ok, err, en) && ok) r = 0;
        else if (o && !ok) snprintf(err, en, "The picture is damaged.");
        free(row);
    } else {
        struct image *m = image_decode_most(b, n, 9e6f, NULL, NULL);
        if (m) {
            struct pixout *o = po_open(out, po, m->w, m->h, &how, err, en);
            if (o) {
                bool ok = true;
                for (int k = 0; ok && k < po_passes(o); k++) ok = po_rows(o, m->px, m->h, m->w);
                if (po_close(o, ok, err, en) && ok) r = 0;
            }
            image_free(m);
        } else snprintf(err, en, "The picture cannot be read.");
    }
    if (p) pixin_close(p);
    file_unmap(b, n);
    return r;
}

// ---- reading and writing
// -------------------------------------------------------------------------------------------------
struct hub {
    struct rdoc *d;
    struct book *b;
    struct deck *k;
};

static void hub_free(struct hub *h) {
    rd_free(h->d);
    if (h->b) bk_free(h->b);
    if (h->k) deck_free(h->k);
    *h = (struct hub){ 0 };
}

static void lost_note(const struct hub *h) {
    static const char *const D[] = { "footnotes", "comments", "drawings", "tracked changes", "fields", "columns" },
                             *const B[] = { "notes", "pictures", "some colour rules", "pivot tables", "macros",
                                 "some charts", "drop-down lists", "links", "formulas that are not known here" },
                             *const K[] = { "sound or video", "animations", "comments", "special drawings",
                                 "special charts", "actions" };
    int f = h->d ? h->d->lost : h->b ? h->b->lost : h->k ? h->k->lost : 0, n = h->d ? LEN(D) : h->b ? LEN(B) : LEN(K);
    struct str s = { 0 };
    if (h->d && f & LOST_NOTES) {
        cv_note("The footnotes are at the end of the text");
        f &= ~LOST_NOTES;
    }
    for (int i = 0; i < n; i++)
        if (f & 1 << i) putf(&s, "%s%s", s.n ? ", " : "", h->d ? D[i] : h->b ? B[i] : K[i]);
    if (s.n) cv_note("Not kept: %s", s.b);
    free(s.b);
}

static int hub_load(struct hub *h, const char *path, int g, char *err, int en) {
    int r = -1;
    if (g == CG_TEXT) {
        h->d = rd_new();
        r = doc_load(h->d, path, err, en);
        if (!r && !*h->d->title) stem(path, h->d->title, sizeof(h->d->title));
    } else if (g == CG_TABLE) {
        h->b = bk_new();
        r = book_load(h->b, path, err, en);
    } else if (g == CG_SLIDES) {
        h->k = deck_new(0);
        r = deck_load(h->k, path, err, en);
    }
    if (r) hub_free(h);
    else lost_note(h);
    return r;
}

static void made_one(struct str *made, const char *path) { putf(made, "%s\n", path); }

static int csv_sheets(struct book *b, const char *out, int kind, bool alone, struct str *made, char *err,
    int en) {  // every table is a file
    int shown = 0;
    for (int i = 0; i < b->ns; i++) shown += area_used(b->s[i]).r1 >= 0;
    if (shown < 2 || !alone) {
        if (shown > 1) {
            for (int i = 0, k = 0; i < b->ns; i++)
                if (area_used(b->s[i]).r1 >= 0 && !k++) b->cur = i;
            cv_note("Only the first table: choose “every table in a file of its own” for the others");
        } else
            for (int i = 0; i < b->ns; i++)
                if (area_used(b->s[i]).r1 >= 0) b->cur = i;
        if (book_save(b, out, err, en)) return -1;
        made_one(made, out);
        return 0;
    }
    char base[PATH_MAX], path[PATH_MAX + 100];
    snprintf(base, sizeof(base), "%s", out);
    char *dot = strrchr(base, '.');
    if (dot && !strchr(dot, '/')) *dot = 0;
    for (int i = 0; i < b->ns; i++) {
        if (area_used(b->s[i]).r1 < 0) continue;
        char nm[64];
        snprintf(nm, sizeof(nm), "%s", b->s[i]->name);
        for (char *p = nm; *p; p++)
            if (*p == '/') *p = '-';
        snprintf(path, sizeof(path), "%s - %s.%s", base, nm, CKIND[kind].ext);
        b->cur = i;
        if (book_save(b, path, err, en)) return -1;
        made_one(made, path);
    }
    return 0;
}

static int hub_save(struct hub *h, const char *in, const char *out, int kind, const struct cvopt *op, struct str *made,
    char *err, int en) {
    int g = CKIND[kind].group, r = -1;
    if (h->b && kind == CK_HTML) {
        r = book_html(h->b, out, base_name(in));
        if (r) snprintf(err, en, "%s", strerror(errno));
    } else if (h->b && kind == CK_TXT) {
        r = book_txt(h->b, out);
        if (r) snprintf(err, en, "%s", strerror(errno));
    } else if (kind == CK_PDF)
        r = h->d ? doc_save(h->d, out, err, en) : h->b ? book_save(h->b, out, err, en) : deck_pdf(h->k, out);
    else if (g == CG_TEXT) {
        if (!h->d) {
            h->d = h->b ? book_doc(h->b, in, err, en) : deck_doc(h->k, in, op);
            if (h->b) bk_free(h->b), h->b = NULL;
            if (h->k) deck_free(h->k), h->k = NULL;
        }
        cv_part(.8f);
        r = h->d ? doc_save(h->d, out, err, en) : -1;
    } else if (g == CG_TABLE) {
        if (!h->b) {
            h->b = h->d ? doc_book(h->d, op->alone || ((kind == CK_CSV || kind == CK_TSV) && op->alone))
                        : deck_book(h->k, op);
            rd_free(h->d);
            h->d = NULL;
            if (h->k) deck_free(h->k), h->k = NULL;
        }
        cv_part(.8f);
        if (h->b && (kind == CK_CSV || kind == CK_TSV)) return csv_sheets(h->b, out, kind, op->alone, made, err, en);
        r = h->b ? book_save(h->b, out, err, en) : -1;
    } else if (g == CG_SLIDES) {
        if (!h->k) {
            h->k = h->d ? doc_deck(h->d, op) : book_deck(h->b, in, op, err, en);
            rd_free(h->d);
            h->d = NULL;
            if (h->b) bk_free(h->b), h->b = NULL;
        }
        cv_part(.8f);
        r = h->k ? deck_save(h->k, out, err, en) : -1;
    }
    if (r && !*err) snprintf(err, en, "%s", strerror(errno));
    if (!r) made_one(made, out);
    return r;
}

static int one(const char *in, const char *out, int kind, const struct cvopt *op, struct str *made, char *err, int en) {
    int g = cv_group(in), to = CKIND[kind].group;
    if (g == CG_NONE) {
        struct stat st;
        if (stat(in, &st)) snprintf(err, en, "%s", strerror(errno));
        else
            snprintf(err, en, S_ISDIR(st.st_mode) ? "This is a folder." : "This is no document that can be read here.");
        return -1;
    }
    if (g == CG_PICTURE) {
        char *f[1] = { (char *)in };
        if (to == CG_TABLE || kind == CK_TXT) {
            snprintf(err, en, "A picture has no text or table that could be taken out of it.");
            return -1;
        }
        if (to == CG_PICTURE) {
            if (pic_pic(in, out, kind, op, err, en)) return -1;
            made_one(made, out);
            return 0;
        }
        if (kind == CK_PDF) {
            if (pics_pdf(f, 1, out, op, err, en)) return -1;
            made_one(made, out);
            return 0;
        }
        struct hub h = { 0 };
        if (to == CG_TEXT) h.d = pics_doc(f, 1, op, err, en);
        else h.k = pics_deck(f, 1, op, err, en);
        int r = h.d || h.k ? hub_save(&h, in, out, kind, op, made, err, en) : -1;
        hub_free(&h);
        return r;
    }
    if (g == CG_PDF) {
        struct hub h = { 0 };
        if (to == CG_PICTURE) return pdf_pages(in, op, out, kind, made, err, en);
        if (kind == CK_PDF) {
            if (pdf_join(&(char *){ (char *)in }, 1, out, op, err, en)) return -1;
            made_one(made, out);
            return 0;
        }
        if (to == CG_TEXT) h.d = pdf_doc(in, op, kind != CK_TXT ? PD_PICTURES : 0, err, en);
        else if (to == CG_TABLE) h.d = pdf_doc(in, op, PD_TABLES, err, en);
        else h.k = pdf_deck(in, op, err, en);
        int r = h.d || h.b || h.k ? hub_save(&h, in, out, kind, op, made, err, en) : -1;
        hub_free(&h);
        return r;
    }
    struct hub h = { 0 };
    cv_part(0);
    if (hub_load(&h, in, g, err, en)) return -1;
    cv_part(.3f);
    int r;
    if (to == CG_PICTURE) {  // over a PDF file
        char t[PATH_MAX];
        snprintf(t, sizeof(t), "%s/vx-pages-%d.pdf", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid());
        struct str no = { 0 };
        r = hub_save(&h, in, t, CK_PDF, op, &no, err, en);
        free(no.b);
        hub_free(&h);
        cv_part(.5f);
        if (!r) r = pdf_pages(t, op, out, kind, made, err, en);
        unlink(t);
        return r;
    }
    r = hub_save(&h, in, out, kind, op, made, err, en);
    hub_free(&h);
    return r;
}

static int join_all(
    char *const *in, int n, const char *out, const struct cvopt *op, char *err, int en) {  // everything as one PDF file
    const char *dir = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    char **f = calloc(n, sizeof(*f));
    int r = 0;
    for (int i = 0; i < n && !r; i++) {
        done_ = .85f * i / n;
        each_ = .85f / n;
        file_ = in[i];
        if (cv_group(in[i]) == CG_PDF) continue;
        char t[PATH_MAX];
        snprintf(t, sizeof(t), "%s/vx-join-%d-%d.pdf", dir, getpid(), i);
        f[i] = strdup(t);
        struct str no = { 0 };
        r = one(in[i], t, CK_PDF, op, &no, err, en);
        free(no.b);
        if (r) {
            char why[300];
            snprintf(why, sizeof(why), "%s", err);
            snprintf(err, en, "“%s”: %s", base_name(in[i]), why);
        }
    }
    done_ = .85f;
    each_ = .15f;
    if (!r) {
        char **g = calloc(n, sizeof(*g));
        for (int i = 0; i < n; i++) g[i] = f[i] ? f[i] : (char *)in[i];
        r = pdf_join(g, n, out, op, err, en);
        free(g);
    }
    for (int i = 0; i < n; i++)
        if (f[i]) {
            unlink(f[i]);
            free(f[i]);
        }
    free(f);
    return r;
}

int cv_run(char *const *in, int n, const char *out, int kind, const struct cvopt *op, struct str *made,
    struct str *notes, char *err, int en) {
    static const struct cvopt none;
    if (!op) op = &none;
    notes_ = notes;
    done_ = 0;
    each_ = 1;
    *err = 0;
    file_ = in[0];
    pm_most = 8u << 20;  // pictures are written one after the other
    int r;
    bool pics = true;
    for (int i = 0; i < n && pics; i++) pics = cv_group(in[i]) == CG_PICTURE;
    if (n == 1) r = one(in[0], out, kind, op, made, err, en);
    else if (pics && kind == CK_PDF) {
        r = pics_pdf(in, n, out, op, err, en);
        if (!r) made_one(made, out);
    } else if (pics && (CKIND[kind].group == CG_TEXT || CKIND[kind].group == CG_SLIDES) && kind != CK_TXT) {
        struct hub h = { 0 };
        if (CKIND[kind].group == CG_TEXT) h.d = pics_doc(in, n, op, err, en);
        else h.k = pics_deck(in, n, op, err, en);
        r = h.d || h.k ? hub_save(&h, in[0], out, kind, op, made, err, en) : -1;
        hub_free(&h);
    } else if (kind == CK_PDF) {
        r = join_all(in, n, out, op, err, en);
        if (!r) made_one(made, out);
    } else {
        snprintf(err, en, "Several files can become one PDF document; pictures also one text or one presentation.");
        r = -1;
    }
    cv_part(1);
    notes_ = NULL;
    return r;
}
