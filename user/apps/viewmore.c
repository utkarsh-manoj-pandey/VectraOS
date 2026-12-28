// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Documents, second part: what stands beside the pages, their order, the card of a note, the dialogs. See
// viewer.h
#include "viewer.h"
#include "pdfnote.h"
#include "pixout.h"

const char *const VW_KIND[][3] = { { "Highlight", "Highlight", "highlighter" },
    { "Underline", "Underline", "underline" }, { "StrikeOut", "Struck out", "strike" },
    { "Squiggly", "Wavy line", "underline" }, { "Text", "Note", "note" }, { "FreeText", "Text", "text" },
    { "Ink", "Drawing", "edit" }, { "Line", "Line", "line" }, { "Square", "Rectangle", "square" },
    { "Circle", "Oval", "circle" }, { "Polygon", "Shape", "shapes" }, { "PolyLine", "Lines", "chart-line" },
    { "Stamp", "Stamp", "stamp" }, { "Caret", "Insertion", "text-cursor" },
    { "FileAttachment", "Attached file", "file" }, { NULL, "Note", "note" } };

static int kind_of(const char *k) {
    int i = 0;
    while (VW_KIND[i][0] && strcmp(VW_KIND[i][0], k)) i++;
    return i;
}

static const u32 COLORS[] = { 0xFFE045, 0xFB923C, 0xDC2626, 0xEC4899, 0x7C3AED, 0x1D4ED8, 0x38BDF8, 0x16A34A, 0x65C94A,
    0x111827, 0x78716C, 0xFFFFFF };

static bool swatches(struct ui *u, struct rect r, int n, u32 *c) {  // round colours in rows of six
    bool ch = false;
    float w = r.w / 6;
    for (int i = 0; i < n; i++) {
        struct rect k = R(r.x + i % 6 * w, r.y + i / 6 * 28, w, 26);
        float x = k.x + k.w / 2, y = k.y + 13;
        NOTE("colour\t%06X", COLORS[i]);
        if (ui_hit(u, ui_id(u, "colour", i, r.y), k) & H_CLICK) *c = COLORS[i], ch = true;
        disc(u->c, x, y, 10, RGB(COLORS[i])), ring(u->c, x, y, 10, 1, alpha(T.text, .25f));
        if (*c == COLORS[i]) ring(u->c, x, y, 12.5f, 2, T.accent);
    }
    return ch;
}

int vw_range(const char *s, int *list, int most) {
    int n = 0;
    while (*s == ' ') s++;
    if (!*s || !strcasecmp(s, "all")) {
        for (int i = 0; i < VW.npg && n < most; i++) list[n++] = i;
        return n;
    }
    while (*s) {
        char *e;
        long a = strtol(s, &e, 10), b;
        if (e == s) {  // "-5": from the first one
            if (*s != '-') return 0;
            a = 1;
        }
        while (*e == ' ') e++;
        b = a;
        if (*e == '-') {
            s = e + 1, b = strtol(s, &e, 10);
            if (e == s) b = VW.npg;  // "3-": to the end
        }
        if (a < 1 || b < 1 || a > VW.npg || b > VW.npg) return 0;
        for (long i = a; n < most; i += a <= b ? 1 : -1) {
            list[n++] = i - 1;
            if (i == b) break;
        }
        while (*e == ' ' || *e == ',' || *e == ';') e++;
        s = e;
    }
    return n;
}

static int *range_of(const char *s, int *n) {  // malloc'ed; NULL and a message
    int *l = malloc((VW.npg * 2 + 1) * sizeof(*l));
    if (!l) abort();
    *n = vw_range(s, l, VW.npg * 2);
    if (*n) return l;
    free(l), say("Pages are written like this: 1-3, 7, 12-", true);
    return NULL;
}

// ---- pages: what can be done with several of them
// ------------------------------------------------------------------------------
static u8 *mark;  // which ones are chosen
static int nmark, anchor;
static u32 mark_news;
static int *part, npart;

static int chosen_list(int **out) {
    int n = 0, *l = malloc((VW.npg + 1) * sizeof(*l));
    if (!l) abort();
    for (int i = 0; i < VW.npg && i < nmark; i++)
        if (mark[i]) l[n++] = i;
    *out = l;
    return n;
}

static void marks_fit(void) {
    if (nmark == VW.npg && mark_news == VW.e->news && mark) return;
    free(mark), mark = calloc(VW.npg + 1, 1), nmark = VW.npg, mark_news = VW.e->news;
    if (!mark) abort();
}

static void choose(int from, int n) {
    marks_fit();
    memset(mark, 0, nmark);
    for (int i = from; i < from + n && i < nmark; i++) mark[i] = 1;
    anchor = from;
}

enum { PG_RIGHT, PG_LEFT, PG_DOUBLE, PG_BLANK, PG_DELETE, PG_PART };

static void pages_do(int what, const int *l, int n) {
    int at = n ? l[n - 1] + 1 : VW.npg, first = n ? l[0] : 0;
    if (what == PG_PART) {
        if (!n) return;
        free(part), part = malloc(n * sizeof(int)), npart = n;
        if (!part) abort();
        memcpy(part, l, n * sizeof(int));
        char b[300];
        snprintf(b, sizeof(b), "%.200s", VW.name);
        char *p = strrchr(b, '.');
        if (p && p > b) *p = 0;
        snprintf(b + strlen(b), sizeof(b) - strlen(b), n == 1 ? " page %d.pdf" : " part.pdf", first + 1);
        vw_pick(FOR_PART, n == 1 ? "Save this page as a file" : "Save these pages as a file", "pdf", true, b);
        return;
    }
    if (!vw_may(PD_PAGES)) return;
    if (what == PG_DELETE && n >= VW.npg) return say("A document needs one page at least", true);
    pv_hold();
    static const char *const NAME[] = { "Turn pages", "Turn pages", "Double pages", "Empty page", "Delete pages" };
    pe_step(VW.e, NAME[what]);
    if (what == PG_RIGHT) pe_turn(VW.e, l, n, 90);
    if (what == PG_LEFT) pe_turn(VW.e, l, n, 270);
    if (what == PG_DOUBLE) pe_double(VW.e, l, n);
    if (what == PG_BLANK) pe_blank(VW.e, at, VW.pg[MAX(at - 1, 0)].w, VW.pg[MAX(at - 1, 0)].h);
    if (what == PG_DELETE) pe_delete(VW.e, l, n);
    pv_go();
    u8 *keep = NULL;
    if (what <= PG_LEFT && mark && nmark == VW.npg) keep = malloc(nmark), memcpy(keep, mark, nmark);
    int was = nmark;
    vw_did(-1), vw_refresh();
    marks_fit();
    if (keep && was == nmark) memcpy(mark, keep, nmark);
    free(keep);
    if (what == PG_BLANK) choose(at, 1), VW.cur = at;
    if (what == PG_DELETE)
        VW.cur = CLAMP(first, 0, VW.npg - 1),
        say(n == 1 ? "The page is gone. Ctrl+Z brings it back" : sfmt("%d pages are gone. Ctrl+Z brings them back", n),
            false);
}

void vw_part_save(const char *path) {
    struct pmade how = { .list = part, .n = npart };
    vw_save(path, &how, false);
}

// ---- the side
// -------------------------------------------------------------------------------------------------------------------------
static struct scroll SP, SM, SN, SF, SO;
static struct pmark *mk;
static int nmk = -1, last_cur = -1;
static struct snote {
    int page, num, at, kind;
    u32 rgb;
    float y, r[4];
    char who[48];
    char *text;
    bool quote, asked;  // the words under it, not a comment; looked for them
} *sn;
static int nsn, scan = -1;
static u32 scan_news;

static void notes_drop(void) {
    for (int i = 0; i < nsn; i++) free(sn[i].text);
    free(sn), sn = NULL, nsn = 0;
}

void vw_side_reset(void) {
    if (nmk > 0) pd_marks_free(mk, nmk);
    mk = NULL, nmk = -1, scan = -1, last_cur = -1;
    notes_drop();
    SP = SM = SN = SF = SO = (struct scroll){ 0 };
    free(mark), mark = NULL, nmark = 0;
}

static float thumbs(float w, int i, float *h) {  // the height of a cell of the list
    const struct vpage *p = &VW.pg[i];
    float k = MIN(w / p->w, w * 1.5f / p->h);
    *h = p->h * k;
    return p->w * k;
}

static void side_pages(struct ui *u, struct rect r) {
    float w = r.w - 44, y = 8, h;
    static int menu_at;
    struct rect c = scroll_begin(u, r, &SP);
    int hit = -1;
    float cur_y = 0, cur_h = 0;
    for (int i = 0; i < VW.npg; i++) {
        float tw = thumbs(w, i, &h), cell = h + 30;
        if (i == VW.cur) cur_y = y, cur_h = cell;
        if (y + cell > SP.y && y < SP.y + r.h) {
            struct rect q = R(roundf((r.x + (r.w - 8 - tw) / 2) * u->c->s) / u->c->s,
                            roundf((c.y + y) * u->c->s) / u->c->s, tw, h),
                        all = R(r.x + 6, c.y + y - 5, r.w - 20, cell - 1);
            NOTE("page\t%d", i + 1);
            int k = ui_hit(u, ui_id(u, "side page", i, 0), all);
            if (i == VW.cur || k & H_HOVER) round_fill(u->c, all, 7, i == VW.cur ? alpha(T.accent, .16f) : T.hover);
            fill(u->c, q, VW.look == PV_NIGHT ? 0xFF1B1B1E : 0xFFFFFFFF);
            pv_draw(u->c, q.x, q.y, i, tw / VW.pg[i].w * u->c->s);
            round_line(u->c, inset(q, -1), 1, i == VW.cur ? 2 : 1, i == VW.cur ? T.accent : T.line);
            text_in(u->c, R(all.x, q.y + h + 4, all.w, 18), A_CENTER, i == VW.cur ? F_MED : F_REG, T.fs - 1.5f,
                vw_label(i), i == VW.cur ? T.text : T.dim);
            if (k & H_CLICK) hit = i;
            if (k & H_RCLICK) menu_at = i, menu_open(u, "side pages");
        }
        y += cell;
    }
    if (VW.cur != last_cur && !u->down) {  // the page we are on stays in sight
        if (last_cur >= 0 || VW.cur)
            if (cur_y < SP.to || cur_y + cur_h > SP.to + r.h)
                SP.to = cur_y < SP.to ? cur_y - 8 : cur_y + cur_h - r.h + 8;
        last_cur = VW.cur;
    }
    scroll_end(u, r, &SP, y + 6);
    if (hit >= 0) last_cur = hit, vw_go(hit, 0, -1);
    int k = menu(u, "side pages",
        "rotate:Turn to the right|rotate-left:Turn to the left|copy:Double|file-plus:Empty page behind it|external:Save as a file of its own…|-|trash:Delete|-|layout:Put the pages in order…");
    static const int WHAT[] = { PG_RIGHT, PG_LEFT, PG_DOUBLE, PG_BLANK, PG_PART, 0, PG_DELETE };
    if (k >= 0 && k < 7 && menu_at < VW.npg) pages_do(WHAT[k], &menu_at, 1);
    if (k == 8) VW.organise = true, choose(menu_at, 1);
}

static void side_marks(struct ui *u, struct rect r) {
    if (nmk < 0) pv_hold(), nmk = pd_outline(VW.e->src[0].d, &mk), pv_go();
    if (!nmk) {
        empty_state(u, r, "list", "No contents", "The author of this file has not made a table of contents.");
        return;
    }
    struct rect c = scroll_begin(u, r, &SM);
    float y = 6;
    int on = -1, shut = 99, now_ = -1;
    for (int i = 0; i < nmk; i++) {  // the one we are in: the last one that begins before here
        int p = vw_where(mk[i].to.page);
        if (p >= 0 && p <= VW.cur) on = i;
    }
    for (int i = 0; i < nmk; i++) {
        if (mk[i].level > shut) continue;
        shut = mk[i].kids && !mk[i].open ? mk[i].level : 99;
        if (i <= on) now_ = i;
    }
    shut = 99;
    for (int i = 0; i < nmk; i++) {
        if (mk[i].level > shut) continue;
        shut = mk[i].kids && !mk[i].open ? mk[i].level : 99;
        if (y + 26 > SM.y && y < SM.y + r.h) {
            float x = r.x + 8 + MIN(mk[i].level, 8) * 14;
            struct rect q = R(r.x + 4, c.y + y, r.w - 16, 26);
            int h = list_row(u, q, &mk[i], i == now_);
            if (mk[i].kids) {
                struct rect k = R(x - 2, q.y + 4, 18, 18);
                if (ui_hit(u, ui_id(u, "open mark", i, 0), k) & H_CLICK) mk[i].open = !mk[i].open, h = 0;
                icon(u->c, mk[i].open ? "chevron-down" : "chevron-right", inset(k, 3), T.dim);
            }
            text_in(u->c, R(x + 18, q.y, q.x + q.w - x - 24, 26), 0, mk[i].bold || i == now_ ? F_MED : F_REG,
                T.fs - .5f, mk[i].title, mk[i].to.page < 0 && !mk[i].url ? T.dim : T.text);
            tooltip(u, q, text_w(F_REG, T.fs - .5f, mk[i].title) > q.x + q.w - x - 24 ? mk[i].title : "");
            if (h & H_CLICK) {
                int p = vw_where(mk[i].to.page);
                if (p >= 0) vw_go(p, mk[i].to.x, mk[i].to.y);
                else if (mk[i].url && (!strncasecmp(mk[i].url, "http://", 7) || !strncasecmp(mk[i].url, "https://", 8)))
                    launch(sfmt("browser %s", shell_quote(mk[i].url)));
            }
        }
        y += 26;
    }
    scroll_end(u, r, &SM, y + 6);
}

static void scan_page(int i) {
    struct pnote *l;
    int n = pe_notes(VW.e, i, &l);
    if (n) {
        struct pdpage p;
        struct pdfin *d = pe_d(VW.e, i);
        float m[6];
        pd_page(d, pe_i(VW.e, i), &p), pd_matrix(&p, m);
        sn = realloc(sn, (nsn + n) * sizeof(*sn));
        if (!sn) abort();
        for (int k = 0; k < n; k++) {
            struct snote s = { .page = i, .num = l[k].num, .at = l[k].at, .kind = kind_of(l[k].kind), .rgb = l[k].rgb };
            mat_box(m, l[k].r, s.r);
            s.y = s.r[1];
            snprintf(s.who, sizeof(s.who), "%s", l[k].who);
            if (l[k].text && *l[k].text) s.text = strdup(l[k].text);
            for (char *q = s.text; q && *q; q++)
                if ((u8)*q < 32) *q = ' ';
            int at = nsn++;  // from the top to the bottom
            while (at && sn[at - 1].page == i && sn[at - 1].y > s.y) sn[at] = sn[at - 1], at--;
            sn[at] = s;
        }
    }
    pe_notes_free(l, n);
}

static void quote(struct snote *s) {  // the words under a mark
    const struct ptext *t = pv_text(s->page);
    if (!t) return;
    struct text o = { 0 };
    char b[8];
    s->asked = true;
    for (int i = 0; i < t->n && o.n < 90; i++) {
        float x = t->c[i].x + t->c[i].w / 2, y = t->c[i].y - t->c[i].size * .3f;
        if (x < s->r[0] || x > s->r[2] || y < s->r[1] || y > s->r[3]) continue;
        if (t->c[i].u >= 32) tx_add(&o, b, utf8_put(b, t->c[i].u));
        else if (o.n && o.s[o.n - 1] != ' ') tx_add(&o, " ", 1);
    }
    if (!o.n) return;
    tx_add(&o, "", 1), s->text = o.s, s->quote = true;
}

static void side_notes(struct ui *u, struct rect r) {
    if (scan < 0 || scan_news != VW.e->news) notes_drop(), scan = 0, scan_news = VW.e->news;
    if (scan < VW.npg && !VW.job.state) {
        double t = now_s();
        pv_hold();
        while (scan < VW.npg && (headless || now_s() - t < .012)) scan_page(scan++);
        pv_go();
        if (scan < VW.npg) ui_wake(u, .02);
    }
    if (!nsn) {
        if (scan < VW.npg) text_in(u->c, cut_top(&r, 60), A_CENTER, F_REG, T.fs, "Looking for notes…", T.dim);
        else empty_state(u, r, "note", "No notes", "Choose words on a page to mark them, or press Edit for all tools.");
        return;
    }
    struct rect b = inset2(cut_bottom(&r, 44), 10, 6);
    if (button(u, b, "copy|Copy all as text", B_SMALL)) {
        struct text o = { 0 };
        for (int i = 0; i < nsn; i++) {
            if (!sn[i].text && !sn[i].asked && sn[i].kind < 4) pv_text_now(sn[i].page), quote(&sn[i]);
            tx_f(&o, "Page %s: %s%s%s", vw_label(sn[i].page), VW_KIND[sn[i].kind][1],
                *sn[i].who ? sfmt(" (%s)", sn[i].who) : "", sn[i].text ? ": " : "");
            if (sn[i].text) tx_add(&o, sn[i].text, strlen(sn[i].text));
            tx_add(&o, "\n", 1);
        }
        clipboard_set(o.s, o.n), free(o.s), say(sfmt("%d note%s copied", nsn, nsn == 1 ? "" : "s"), false);
    }
    struct rect c = scroll_begin(u, r, &SN);
    float y = 4;
    for (int i = 0; i < nsn; i++) {
        if (!i || sn[i].page != sn[i - 1].page) {
            if (y + 26 > SN.y && y < SN.y + r.h)
                text_in(u->c, R(r.x + 12, c.y + y + 5, r.w - 24, 20), 0, F_MED, T.fs - 1.5f,
                    sfmt("Page %s", vw_label(sn[i].page)), T.dim);
            y += 26;
        }
        if (y + 44 > SN.y && y < SN.y + r.h) {
            struct snote *s = &sn[i];
            struct rect q = R(r.x + 4, c.y + y, r.w - 16, 42);
            if (!s->text && !s->asked && s->kind < 4) quote(s);
            int h = list_row(u, q, &sn[i], VW.note && VW.note == s->num && VW.page_note == s->page);
            disc(u->c, q.x + 17, q.y + 21, 11, alpha(RGB(s->rgb), .9f));
            icon(u->c, VW_KIND[s->kind][2], R(q.x + 11, q.y + 15, 12, 12),
                ((s->rgb >> 16 & 255) * 3 + (s->rgb >> 8 & 255) * 6 + (s->rgb & 255)) > 1500 ? 0xFF1E293B : 0xFFFFFFFF);
            text_in(u->c, R(q.x + 36, q.y + 4, q.w - 42, 18), 0, F_REG, T.fs - .5f,
                s->text ? s->text : VW_KIND[s->kind][1], s->quote ? T.dim : T.text);
            text_in(u->c, R(q.x + 36, q.y + 22, q.w - 42, 16), 0, F_REG, T.fs - 2,
                *s->who ? sfmt("%s · %s", VW_KIND[s->kind][1], s->who) : VW_KIND[s->kind][1], T.faint);
            if (h & H_CLICK) {
                int num = s->num, page = s->page, at = s->at;
                float x = s->r[0], top = MAX(s->y, .1f);
                if (!num)
                    pv_hold(), pe_step(VW.e, "Change a note"), num = pe_note_own(VW.e, page, at), pv_go(), vw_did(page);
                vw_go(page, x, top), vw_note(page, num);
                y = 0;
                break;  // the list may be another one now
            }
        }
        y += 44;
    }
    scroll_end(u, r, &SN, y > 0 ? y + 6 : SN.h);
}

static void side_found(struct ui *u, struct rect r) {
    const struct phit *l;
    bool done;
    int n = pv_hits(&l, &done), hit = -1;
    if (!n) {
        empty_state(u, r, "search",
            !*VW.query ? "Find words"
                : done ? "Not found"
                       : "Looking…",
            !*VW.query ? "Write above what you look for."
                : done ? "Scanned pages are pictures: there are no letters in them."
                       : "");
        return;
    }
    static int was = -1;
    struct rect c = scroll_begin(u, r, &SF);
    float y = 4, at = -1;
    for (int i = 0; i < n; i++) {
        if (!i || l[i].page != l[i - 1].page) {
            if (y + 26 > SF.y && y < SF.y + r.h)
                text_in(u->c, R(r.x + 12, c.y + y + 5, r.w - 24, 20), 0, F_MED, T.fs - 1.5f,
                    sfmt("Page %s", vw_label(l[i].page)), T.dim);
            y += 26;
        }
        if (i == vw_found()) at = y;
        if (y + 26 > SF.y && y < SF.y + r.h) {
            struct rect q = R(r.x + 4, c.y + y, r.w - 16, 25);
            const struct phit *p = &l[i];
            if (list_row(u, q, (const void *)(intptr_t)(i + 1), i == vw_found()) & H_CLICK) hit = i;
            struct box keep = u->c->clip;
            clip_to(u->c, q);
            char part_[200];
            float x = q.x + 10, room = q.w - 16;
            int from = CLAMP(p->from, 0, (int)strlen(p->line)), to = CLAMP(p->to, from, (int)strlen(p->line));
            const char *left = p->line;  // so many words before it that it can be seen itself
            float hit_w = text_w(F_MED, T.fs - .5f, sfmt("%.*s", MIN(to - from, 190), p->line + from)), w;
            snprintf(part_, sizeof(part_), "%.*s", MIN(from, 190), left);
            while ((w = text_w(F_REG, T.fs - .5f, part_)) + hit_w > room && left < p->line + from) {
                left += strcspn(left, " ") + 1;
                if (left > p->line + from) left = p->line + from;
                snprintf(part_, sizeof(part_), "… %.*s", MIN((int)(p->line + from - left), 180), left);
            }
            text(u->c, F_REG, T.fs - .5f, x, q.y + 4, part_, T.dim), x += w;
            snprintf(part_, sizeof(part_), "%.*s", MIN(to - from, 190), p->line + from);
            w = text_w(F_MED, T.fs - .5f, part_);
            round_fill(u->c, R(x - 1, q.y + 4, w + 2, 18), 3, alpha(0xFFFFB000, .35f));
            text(u->c, F_MED, T.fs - .5f, x, q.y + 4, part_, T.text), x += w;
            if (x < q.x + q.w) text(u->c, F_REG, T.fs - .5f, x, q.y + 4, sfmt("%.190s", p->line + to), T.dim);
            u->c->clip = keep;
        }
        y += 26;
    }
    if (was != vw_found() && at >= 0) {
        if (at < SF.to || at + 26 > SF.to + r.h) SF.to = MAX(0, at - r.h / 2);
    }
    was = vw_found();
    scroll_end(u, r, &SF, y + 6);
    if (hit >= 0) vw_visit(hit);
}

void vw_side(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect b = inset2(cut_top(&r, 40), 8, 5);
    static const char *const IC[] = { "file", "list", "note", "search" },
                             *const TIP[] = { "Pages", "Contents", "Notes", "Found" };
    int n = VW.finding ? 4 : 3;
    float w = MIN(44, b.w / n);
    for (int i = 0; i < n; i++)
        if (icon_button(u, inset2(cut_left(&b, w), 1, 0), IC[i], TIP[i], VW.side == i + 1 ? B_ON : 0)) VW.side = i + 1;
    fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line), cut_top(&r, 1);
    if (VW.side == SIDE_FOUND && !VW.finding) VW.side = SIDE_PAGES;
    if (VW.side == SIDE_PAGES) side_pages(u, r);
    else if (VW.side == SIDE_MARKS) side_marks(u, r);
    else if (VW.side == SIDE_NOTES) side_notes(u, r);
    else side_found(u, r);
}

// ---- the order of the pages
// -------------------------------------------------------------------------------------------------------------
void vw_organise(struct ui *u, struct rect r) {
    static float size = 130;
    static bool drag, may;
    static int press;
    marks_fit();
    struct rect b = cut_top(&r, 46);
    fill(u->c, b, T.side), fill(u->c, R(b.x, b.y + b.h - 1, b.w, 1), T.line);
    b = inset2(b, 10, 7);
    int *l, n = chosen_list(&l), k, all = 0;
    bool blocked_ = VW.ask || VW.pick.open || VW.job.state;
    k = menu_button(
        u, cut_left(&b, 92), "plus|Insert", "file:A file or document…|image:A picture…|file-plus:An empty page");
    int at = n ? l[n - 1] + 1 : VW.npg;
    if (k == 0)
        VW.cur = at - 1,
        vw_pick(FOR_INSERT, "Insert a file", "pdf docx odt rtf md html txt xlsx ods csv pptx", false, NULL);
    if (k == 1)
        VW.cur = at - 1,
        vw_pick(FOR_INSERT, "Insert a picture",
            "png jpg jpeg jfif gif bmp webp tif tiff ico svg psd tga ppm qoi wmf emf", false, NULL);
    if (k == 2) pages_do(PG_BLANK, l, n);
    cut_left(&b, 8);
    static const struct {
        const char *icon, *tip;
        int what;
    } W[] = { { "rotate-left", "Turn to the left", PG_LEFT }, { "rotate", "Turn to the right", PG_RIGHT },
        { "copy", "Double", PG_DOUBLE }, { "external", "Save as a file of their own", PG_PART },
        { "trash", "Delete (Del)", PG_DELETE } };
    int what = -1;
    for (int i = 0; i < LEN(W); i++)
        if (icon_button(u, cut_left(&b, 34), W[i].icon, W[i].tip, n ? 0 : B_OFF)) what = W[i].what;
    cut_left(&b, 8);
    if (button(u, cut_left(&b, 60), n == VW.npg ? "None" : "All", B_GHOST)) all = n == VW.npg ? 2 : 1;
    const char *un = pe_label(VW.e, false);
    if (icon_button(u, cut_left(&b, 34), "undo", "Take back (Ctrl+Z)", un ? 0 : B_OFF)) {
        pv_hold(), pe_undo(VW.e, false), pv_go(), vw_did(-1), vw_refresh(), marks_fit();
        free(l);
        return;
    }
    if (b.w > 260) slider(u, cut_right(&b, 120), &size, 70, 260);
    text_in(u->c, inset2(b, 12, 0), A_RIGHT, F_REG, T.fs - .5f,
        n ? sfmt("%d of %d pages chosen", n, VW.npg) : sfmt("%d page%s", VW.npg, VW.npg == 1 ? "" : "s"), T.dim);
    if (!blocked_ && !u->was_typing && !u->pop.id) {
        if (ui_key(u, M_CTRL, 'A')) all = 1;
        if (n && ui_key(u, 0, KEY_DELETE)) what = PG_DELETE;
        if (n && ui_key(u, 0, 'R')) what = PG_RIGHT;
        if (n && ui_key(u, M_SHIFT, 'R')) what = PG_LEFT;
        if (ui_key(u, 0, KEY_ESC)) VW.organise = n != 0, memset(mark, 0, nmark);
    }
    if (all) memset(mark, all == 1, nmark);
    if (what >= 0) {
        pages_do(what, l, n), free(l), u->again = true;
        return;
    }

    fill(u->c, r, T.bg);
    float cw = size + 26, ch = size * 1.42f + 38;
    int cols = MAX(1, (int)((r.w - 24) / cw)), over = -1, before = -1;
    float x0 = r.x + (r.w - 8 - cols * cw) / 2;
    u64 back = ui_id(u, "order", 0, 0);
    int hb = ui_hit(u, back, r);
    if (hb & H_CLICK && !drag) memset(mark, 0, nmark);
    struct rect c = scroll_begin(u, r, &SO);
    int tall = (VW.npg + cols - 1) / cols;
    if (drag) {  // the gap that is the nearest one
        int row = clampf((u->my - c.y - 8) / ch, 0, tall - 1), col = clampf((u->mx - x0) / cw + .5f, 0, cols);
        before = MIN(row * cols + col, VW.npg);
    }
    for (int i = MAX(0, (int)(SO.y / ch)) * cols; i < VW.npg && i / cols * ch < SO.y + r.h; i++) {
        struct rect q = R(x0 + i % cols * cw, c.y + 8 + i / cols * ch, cw, ch), in = inset(q, 4);
        const struct vpage *p = &VW.pg[i];
        float z = MIN(size / p->w, size * 1.42f / p->h), w = p->w * z, h = p->h * z, s = u->c->s;
        struct rect g =
            R(roundf((q.x + (cw - w) / 2) * s) / s, roundf((q.y + 10 + (size * 1.42f - h) / 2) * s) / s, w, h);
        NOTE("sheet\t%d", i + 1);
        int hit = ui_hit(u, ui_id(u, "sheet", i, 0), in);
        if (mark[i]) round_fill(u->c, in, 8, alpha(T.accent, .2f)), round_line(u->c, in, 8, 2, T.accent);
        else if (hit & H_HOVER && !drag) round_fill(u->c, in, 8, T.hover);
        shadow(u->c, g, 1, 6, 1, 0x40000000);
        fill(u->c, g, 0xFFFFFFFF);
        pv_draw(u->c, g.x, g.y, i, z * s);
        if (drag && mark[i]) fill(u->c, g, alpha(T.bg, .6f));
        text_in(u->c, R(q.x, q.y + ch - 25, cw, 18), A_CENTER, F_REG, T.fs - 1, sfmt("%d", i + 1), T.dim);
        if (hit & H_PRESS) {
            press = i, may = false;
            if (u->mods & M_SHIFT) {
                int a = MIN(anchor, i), e = MAX(anchor, i);
                if (!(u->mods & M_CTRL)) memset(mark, 0, nmark);
                for (int j = a; j <= e && j < nmark; j++) mark[j] = 1;
            } else if (u->mods & M_CTRL) mark[i] = !mark[i], anchor = i;
            else if (!mark[i]) memset(mark, 0, nmark), mark[i] = 1, anchor = i;
            else may = true;  // perhaps they are carried away
        }
        if (hit & H_DOWN && !drag && i == press && mark[i] && hypotf(u->mx - u->press_x, u->my - u->press_y) > 7 &&
            VW.npg > 1)
            drag = true;
        if (hit & H_CLICK && may && !drag) memset(mark, 0, nmark), mark[i] = 1, anchor = i;
        if (hit & H_DBL) VW.organise = false, over = i;
        if (hit & H_RCLICK) {
            if (!mark[i]) memset(mark, 0, nmark), mark[i] = 1, anchor = i;
            menu_open(u, "sheets");
        }
    }
    if (drag) {
        u->cursor = CUR_MOVE;
        int col = before % cols, row = before / cols;
        if (before && !col && u->mx > x0 + cw) col = cols, row--;
        fill(u->c, R(x0 + col * cw - 1.5f, c.y + 12 + row * ch, 3, ch - 14), T.accent);
        if (u->my < r.y + 30) SO.to = MAX(0, SO.to - 14), ui_wake(u, .03);
        if (u->my > r.y + r.h - 30) SO.to = MIN(MAX(0, tall * ch + 20 - r.h), SO.to + 14), ui_wake(u, .03);
        if (!u->down) {
            drag = false;
            int less = 0;
            for (int i = 0; i < n; i++) less += l[i] < before;
            bool same = n && l[n - 1] - l[0] == n - 1 && before >= l[0] && before <= l[n - 1] + 1;
            if (!same && vw_may(PD_PAGES)) {
                pv_hold(), pe_step(VW.e, n == 1 ? "Move a page" : "Move pages"), pe_move(VW.e, l, n, before), pv_go();
                vw_did(-1), vw_refresh(), choose(before - less, n);
            }
            u->again = true;
        }
    }
    scroll_end(u, r, &SO, tall * ch + 20);
    free(l);
    n = chosen_list(&l);
    k = menu(u, "sheets",
        "rotate:Turn to the right\tR|rotate-left:Turn to the left\tShift+R|copy:Double|file-plus:Empty page behind it|external:Save as a file…|-|trash:Delete\tDel");
    static const int WHAT[] = { PG_RIGHT, PG_LEFT, PG_DOUBLE, PG_BLANK, PG_PART, 0, PG_DELETE };
    if (k >= 0) pages_do(WHAT[k], l, n);
    free(l);
    if (over >= 0) vw_go(over, 0, -1);
}

// ---- the card of a note
// ------------------------------------------------------------------------------------------------------------------
static struct {
    int page, num, kind, face, align;
    u32 news, rgb;
    float w, op, size;
    int filled;
    struct edit e;
    bool take, edits;
    char who[64], when[40];
} CD;

void vw_card_take(void) { CD.take = true; }

static void card_load(const struct pnote *n) {
    bool other = CD.num != VW.note || CD.page != VW.page_note;
    if (!other && CD.news == VW.e->news) return;
    pv_hold();
    struct pdfin *d = pe_d(VW.e, VW.page_note);
    const struct obj *a = pd_load(d, VW.note), *bs = pd_get(d, a, "BS"), *bo = pd_get(d, a, "Border"),
                     *da = pd_get(d, a, "DA");
    CD.kind = kind_of(n->kind), CD.rgb = n->rgb,
    CD.w = pd_num(pd_get(d, bs, "W"), bo->t == O_ARR && bo->n > 2 ? pd_num(pd_at(d, bo, 2), 1) : 1),
    CD.op = pd_num(pd_get(d, a, "CA"), 1);
    CD.filled = pd_get(d, a, "IC")->t == O_ARR && pd_get(d, a, "IC")->n,
    CD.align = CLAMP(pd_int(pd_get(d, a, "Q"), 0), 0, 2);
    if (da->t == O_STR) {
        char s[200];
        snprintf(s, sizeof(s), "%.*s", MIN(da->n, 199), da->s);
        const char *f = strchr(s, '/');
        CD.face = f && (strstr(f, "Ti") || strstr(f, "Tim")) ? 1 : f && strstr(f, "Co") ? 2 : 0;
        if (f) CD.size = strtof(f + strcspn(f, " "), NULL);
        if (CD.size < 1) CD.size = 12;
        float c[3];
        const char *q = strstr(s, "rg");
        if (q && sscanf(f && f < q ? f + strcspn(f, "f") + 1 : s, "%f %f %f", c, c + 1, c + 2) == 3)
            CD.rgb = (u32)lrintf(clampf(c[0], 0, 1) * 255) << 16 | (u32)lrintf(clampf(c[1], 0, 1) * 255) << 8 |
                (u32)lrintf(clampf(c[2], 0, 1) * 255);
        else CD.rgb = 0;
    }
    pv_go();
    snprintf(CD.who, sizeof(CD.who), "%s", n->who);
    snprintf(CD.when, sizeof(CD.when), "%s", n->when);
    if (other || !CD.edits) {
        if (CD.edits || CD.e.ln) ed_free(&CD.e);
        ed_init(&CD.e), CD.e.nums = false, CD.e.wrap = true, CD.e.font = F_REG, CD.e.plain = true, CD.e.size = T.fs;
        ed_set(&CD.e, n->text ? n->text : "", n->text ? strlen(n->text) : 0);
    }
    CD.num = VW.note, CD.page = VW.page_note, CD.news = VW.e->news;
}

static const char *rgb_of(u32 c) {
    return sfmt("[%.3f %.3f %.3f]", (c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f);
}

static void set_note(const char *what, const char *const *kv, int n, bool look) {
    pv_hold(), pe_same(VW.e, what), pe_note_set(VW.e, CD.page, CD.num, kv, n, look), pv_go();
    if (look) vw_did(CD.page);
}

static const char *face_of(int f, u32 c, float size) {  // the DA of a text box
    static const char *const F[] = { "Helv", "TiRo", "Cour" };
    return sfmt("(%.3f %.3f %.3f rg /%s %.1f Tf)", (c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f,
        F[f], size);
}

static void grow(const char *words) {  // the box of a text is as high as its text
    const struct vinfo *f = vw_info(CD.page);
    const struct pnote *n = NULL;
    for (int i = 0; f && i < f->nn; i++)
        if (f->n[i].num == CD.num) n = &f->n[i];
    if (!n) return;
    struct rect r = vw_rect(f, n->r);
    static const char *const F[] = { "Helvetica", "Times", "Courier" };
    struct ntext t;
    struct nline *ln = malloc(2000 * sizeof(*ln));
    u8 *b = malloc(strlen(words) + 1);
    if (!ln || !b) abort();
    pv_hold();
    nt_begin(&t, pe_d(VW.e, CD.page), F[CD.face], false, false), nt_scan(&t, words), nt_ready(&t);
    int k = nt_code(&t, words, b, strlen(words)), lines = nt_wrap(&t, b, k, CD.size, r.w - 6, ln, 2000);
    nt_end(&t);
    float h = MAX(lines, 1) * CD.size * 1.17f + 7 + CD.size * .1f, o[4];
    if (fabsf(h - r.h) > .5f) {
        r.h = h;
        mat_box(f->back, (float[]){ r.x, r.y, r.x + r.w, r.y + r.h }, o);
        pe_same(VW.e, "Write"), pe_note_place(VW.e, CD.page, CD.num, o);
    }
    pv_go(), free(ln), free(b);
}

void vw_card(struct ui *u, struct rect v) {
    const struct vinfo *f = VW.note ? vw_info(VW.page_note) : NULL;
    const struct pnote *n = NULL;
    for (int i = 0; f && i < f->nn; i++)
        if (f->n[i].num == VW.note) n = &f->n[i];
    if (!n) {
        if (f) VW.note = 0;  // it was taken back
        if (CD.num && !VW.note) CD.num = 0;
        return;
    }
    if (VW.ask || (u->down && u->active == ui_id(u, "pages", 0, 0))) return;  // not in the way while something is moved
    card_load(n);
    const char *k = VW_KIND[CD.kind][0] ? VW_KIND[CD.kind][0] : "";
    bool words = !strcmp(k, "FreeText"), shape = !strcmp(k, "Square") || !strcmp(k, "Circle") || !strcmp(k, "Polygon"),
         line_ = shape || !strcmp(k, "Line") || !strcmp(k, "Ink") || !strcmp(k, "PolyLine"),
         stamp = !strcmp(k, "Stamp"), pict = stamp && n->picture && !strcmp(n->name, "Picture"),
         color_ = !pict && strcmp(k, "FileAttachment");
    float h = 40 + 96 + (color_ ? 62 : 0) + (line_ ? 30 : 0) + (words ? 66 : 0) +
        (!words && color_ && strcmp(k, "Text") ? 30 : 0) + (shape ? 28 : 0) + 6;
    struct rect g = R(v.x + v.w - 262, v.y + 10, 246, MIN(h, v.h - 20));
    ui_hit(u, ui_id(u, "card", 0, 0), g);
    shadow(u->c, g, 10, 24, 6, 0x50000000), round_fill(u->c, g, 10, T.card), round_line(u->c, g, 10, 1, T.line);
    NOTE("card\t%s", VW_KIND[CD.kind][1]);
    struct rect q = inset(g, 10), t = cut_top(&q, 26);
    icon(u->c, VW_KIND[CD.kind][2], R(t.x + 2, t.y + 4, 16, 16), T.dim);
    if (icon_button(u, cut_right(&t, 26), "close", "Close", 0)) return vw_note(0, 0);
    if (icon_button(u, cut_right(&t, 26), "trash", "Delete (Del)", 0) && vw_may(PD_NOTES)) {
        int page = VW.page_note, num = VW.note;
        vw_note(0, 0), pv_hold(), pe_step(VW.e, "Delete a note"), pe_note_delete(VW.e, page, num), pv_go(),
            vw_did(page);
        return;
    }
    bool from = *CD.who || *CD.when;
    text_in(u->c, R(t.x + 24, t.y - (from ? 2 : 0), t.w - 24, from ? 16 : 24), 0, F_MED, T.fs - .5f,
        pict ? "Picture" : VW_KIND[CD.kind][1], T.text);
    text_in(u->c, R(t.x + 24, t.y + 13, t.w - 24, 14), 0, F_REG, T.fs - 3,
        *CD.who && *CD.when ? sfmt("%s, %s", CD.who, CD.when)
            : *CD.who       ? CD.who
                            : CD.when,
        T.faint);
    cut_top(&q, 6);
    struct rect b = cut_top(&q, 88);
    round_fill(u->c, b, 6, T.field), round_line(u->c, b, 6, 1, u->focus == ptr_id(u, &CD.e) ? T.accent : T.line);
    if (CD.take && vw_may(PD_NOTES)) u->focus = ptr_id(u, &CD.e);
    CD.take = false;
    size_t len;
    if (u->focus == ptr_id(u, &CD.e) && ui_key(u, 0, KEY_ESC)) u->focus = 0, vw_note(0, 0);
    CD.e.ro = !pd_may(pe_d(VW.e, CD.page), PD_NOTES);
    if (!CD.e.ln[0].n && CD.e.nl == 1 && u->focus != ptr_id(u, &CD.e))
        text_in(u->c, R(b.x + 10, b.y + 6, b.w - 16, 18), 0, F_REG, T.fs, words ? "The text" : "A comment", T.faint);
    CD.edits = true;
    if (ed_view(u, inset(b, 3), &CD.e)) {
        char *s = ed_text(&CD.e, &len);
        struct text o = { 0 };
        tx_say(&o, s);
        set_note(words ? "Write" : "Write a comment", (const char *const[]){ "Contents", o.s }, 1, words);
        free(o.s);
        if (words) grow(s), vw_did(CD.page);
        free(s), CD.news = VW.e->news;
    }
    CD.edits = u->focus == ptr_id(u, &CD.e);
    cut_top(&q, 8);
    u32 c = CD.rgb;
    if (color_ && swatches(u, cut_top(&q, 58), 12, &c) && vw_may(PD_NOTES)) {
        CD.rgb = c;
        if (words) set_note("Change the colour", (const char *const[]){ "DA", face_of(CD.face, c, CD.size) }, 1, true);
        else {
            char a[64], i[64];
            snprintf(a, sizeof(a), "%s", rgb_of(c)), snprintf(i, sizeof(i), "%s", a);
            bool head = !strcmp(k, "Line") || (shape && CD.filled);
            set_note("Change the colour", (const char *const[]){ "C", a, "IC", i }, head ? 2 : 1, true);
        }
    }
    cut_top(&q, 4);
    if (line_) {
        struct rect w = cut_top(&q, 28);
        label(u, cut_left(&w, 70), "Thickness", 0);
        text_in(u->c, cut_right(&w, 26), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f", CD.w), T.dim);
        float was = CD.w;
        if (slider(u, w, &CD.w, 0, 16)) {
            CD.w = roundf(CD.w);
            if (CD.w != was)
                set_note("Change the thickness", (const char *const[]){ "BS", sfmt("<</W %.0f>>", CD.w) }, 1, true);
        }
        cut_top(&q, 2);
    }
    if (shape) {
        struct rect w = cut_top(&q, 26);
        if (checkbox(u, w, "Filled", &CD.filled))
            set_note("Fill", (const char *const[]){ "IC", CD.filled ? rgb_of(CD.rgb) : NULL }, 1, true);
        cut_top(&q, 2);
    }
    if (words) {
        struct rect w = cut_top(&q, 30);
        int face = CD.face, al = CD.align;
        struct rect a = cut_right(&w, 90);
        cut_right(&w, 6);
        if (dropdown(u, w, "Plain|Serif|Typewriter", &face)) {
            CD.face = face,
            set_note("Change the font", (const char *const[]){ "DA", face_of(face, CD.rgb, CD.size) }, 1, true);
            char *s = ed_text(&CD.e, &len);
            grow(s), free(s);
        }
        static const char *const IC[] = { "align-left", "align-center", "align-right" },
                                 *const TIP[] = { "Left", "Middle", "Right" };
        for (int i = 0; i < 3; i++)
            if (icon_button(u, cut_left(&a, 30), IC[i], TIP[i], al == i ? B_ON : 0))
                CD.align = i, set_note("Align", (const char *const[]){ "Q", sfmt("%d", i) }, 1, true);
        cut_top(&q, 6);
        w = cut_top(&q, 28);
        label(u, cut_left(&w, 40), "Size", 0);
        text_in(u->c, cut_right(&w, 26), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f", CD.size), T.dim);
        float was = CD.size;
        if (slider(u, w, &CD.size, 6, 60)) {
            CD.size = roundf(CD.size);
            if (CD.size != was) {
                set_note("Change the size", (const char *const[]){ "DA", face_of(CD.face, CD.rgb, CD.size) }, 1, true);
                char *s = ed_text(&CD.e, &len);
                grow(s), free(s);
            }
        }
    } else if (color_ && strcmp(k, "Text")) {
        struct rect w = cut_top(&q, 28);
        label(u, cut_left(&w, 70), "Opacity", 0);
        text_in(u->c, cut_right(&w, 38), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f%%", CD.op * 100), T.dim);
        if (slider(u, w, &CD.op, .05f, 1))
            set_note("Change the opacity", (const char *const[]){ "CA", sfmt("%.2f", CD.op) }, 1, true);
    }
    if (CD.news != VW.e->news) CD.news = 0;
}

// ---- signatures
// ---------------------------------------------------------------------------------------------------------------------------
static struct vsign SG[6];
static int nsg = -1, sg_at;

static void signs_load(void) {
    nsg = 0;
    char *b = read_file(config_path("signatures"), NULL), *save = NULL;
    for (char *l = b ? strtok_r(b, "\n", &save) : NULL; l && nsg < LEN(SG); l = strtok_r(NULL, "\n", &save)) {
        struct vsign s = { 0 };
        char *p = l, *e;
        s.w = strtof(p, &e), p = e, s.h = strtof(p, &e), p = e;
        while (true) {
            float x = strtof(p, &e);
            if (e == p) break;
            p = e;
            float y = strtof(p, &e);
            if (e == p) break;
            p = e;
            if (s.n % 128 == 0 && !(s.p = realloc(s.p, (s.n + 128) * sizeof(*s.p)))) abort();
            s.p[s.n].x = x, s.p[s.n++].y = y;
        }
        if (s.n > 1 && s.w > 0 && s.h > 0) SG[nsg++] = s;
        else free(s.p);
    }
    free(b);
}

static void signs_save(void) {
    struct text t = { 0 };
    for (int i = 0; i < nsg; i++) {
        tx_f(&t, "%.1f %.1f", SG[i].w, SG[i].h);
        for (int k = 0; k < SG[i].n; k++) tx_f(&t, " %.1f %.1f", SG[i].p[k].x, SG[i].p[k].y);
        tx_add(&t, "\n", 1);
    }
    const char *p = config_path("signatures");
    write_file(p, t.n ? t.s : "", t.n), chmod(p, 0600);  // nobody else's business
    free(t.s);
}

const struct vsign *vw_sign(void) {
    if (nsg < 0) signs_load();
    return nsg ? &SG[CLAMP(sg_at, 0, nsg - 1)] : NULL;
}

static void sign_draw(struct ui *u, struct rect r, const struct vsign *s, color c, float w) {
    float z = MIN(r.w / s->w, r.h / s->h), x = r.x + (r.w - s->w * z) / 2, y = r.y + (r.h - s->h * z) / 2;
    bool on = false;
    p_begin(u->c);
    for (int i = 0; i < s->n; i++) {
        if (s->p[i].x < 0) on = false;
        else if (on) p_line(x + s->p[i].x * z, y + s->p[i].y * z);
        else p_move(x + s->p[i].x * z, y + s->p[i].y * z), on = true;
    }
    p_stroke(w, c);
}

static void ask_sign(struct ui *u) {
    static struct vsign now_;
    static bool pen;
    vw_sign();
    struct rect q = modal(u, 500, nsg ? 400 : 330, "Signature");
    if (nsg) {
        struct rect k = cut_top(&q, 66);
        for (int i = 0; i < nsg; i++) {
            struct rect b = inset(cut_left(&k, k.h + 8), 3);
            NOTE("signature\t%d", i + 1);
            int h = ui_hit(u, ui_id(u, "signature", i, 0), b);
            round_fill(u->c, b, 6, 0xFFFFFFFF),
                round_line(u->c, b, 6, h & H_HOVER ? 2 : 1, h & H_HOVER ? T.accent : T.line);
            sign_draw(u, inset(b, 7), &SG[i], 0xFF1E3A8A, 1.2f);
            if (icon_button(u, R(b.x + b.w - 17, b.y - 2, 18, 18), "close", "Forget this signature", B_SMALL)) {
                free(SG[i].p), memmove(&SG[i], &SG[i + 1], (nsg - i - 1) * sizeof(*SG)), nsg--, sg_at = 0, signs_save();
                break;
            }
            if (h & H_CLICK) sg_at = i, VW.ask = 0, vw_tool(TL_SIGN), say("Click where the signature belongs", false);
        }
        cut_top(&q, 6);
    }
    caption(u, cut_top(&q, 20), "Write your name here with the mouse or the touchpad. It stays on this computer.", 0);
    struct rect pad = cut_top(&q, 170);
    NOTE("pad\t");
    int h = ui_hit(u, ui_id(u, "pad", 0, 0), pad);
    round_fill(u->c, pad, 8, 0xFFFFFFFF), round_line(u->c, pad, 8, 1, T.line);
    line(u->c, pad.x + 24, pad.y + 128, pad.x + pad.w - 24, pad.y + 128, 1, 0xFFC8CEDA);
    if (h & H_HOVER) u->cursor = CUR_CROSS;
    if (h & H_DOWN) {
        float x = clampf(u->mx - pad.x, 1, pad.w - 1), y = clampf(u->my - pad.y, 1, pad.h - 1);
        if (now_.n % 128 == 0 || now_.n % 128 == 127) {
            now_.p = realloc(now_.p, (now_.n + 130) * sizeof(*now_.p));
            if (!now_.p) abort();
        }
        if (!now_.n || now_.p[now_.n - 1].x != x || now_.p[now_.n - 1].y != y)
            now_.p[now_.n].x = x, now_.p[now_.n++].y = y;
        pen = true;
    } else if (pen) {
        now_.p = realloc(now_.p, (now_.n + 130) * sizeof(*now_.p));
        if (!now_.p) abort();
        now_.p[now_.n].x = now_.p[now_.n].y = -1, now_.n++, pen = false;
    }
    if (now_.n) now_.w = pad.w, now_.h = pad.h, sign_draw(u, pad, &now_, 0xFF1E3A8A, 2);
    struct rect b = cut_bottom(&q, 34);
    if (button(u, cut_right(&b, 120), "Use it", B_PRIMARY | (now_.n > 2 ? 0 : B_OFF))) {
        float x0 = 1e9f, y0 = 1e9f, x1 = 0, y1 = 0;
        for (int i = 0; i < now_.n; i++)
            if (now_.p[i].x >= 0)
                x0 = MIN(x0, now_.p[i].x), y0 = MIN(y0, now_.p[i].y), x1 = MAX(x1, now_.p[i].x),
                y1 = MAX(y1, now_.p[i].y);
        for (int i = 0; i < now_.n; i++)
            if (now_.p[i].x >= 0) now_.p[i].x -= x0, now_.p[i].y -= y0;
        now_.w = MAX(x1 - x0, 4), now_.h = MAX(y1 - y0, 4);
        if (nsg == LEN(SG)) free(SG[--nsg].p);
        memmove(SG + 1, SG, nsg * sizeof(*SG)), SG[0] = now_, nsg++, sg_at = 0, memset(&now_, 0, sizeof(now_));
        signs_save(), VW.ask = 0, vw_tool(TL_SIGN), say("Click where the signature belongs", false);
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) {
        free(now_.p), memset(&now_, 0, sizeof(now_)), VW.ask = 0;
        if (!nsg) vw_tool(TL_SELECT);
    }
    if (button(u, cut_left(&b, 90), "Clear", now_.n ? 0 : B_OFF)) now_.n = 0;
    modal_end(u);
}

// ---- stamps
// -----------------------------------------------------------------------------------------------------------------------------------
static char stamp_name[80] = "Approved";
const char *vw_stamp(void) { return stamp_name; }

static void ask_stamp(struct ui *u) {
    static const char *const S[] = { "Approved", "NotApproved", "Draft", "Final", "Confidential", "ForComment", "Paid",
        "Received", "Copy", "Urgent", "Void", "Checked" };
    static char own[60];
    struct rect q = modal(u, 440, 330, "Stamp");
    const char *got = NULL;
    for (int i = 0; i < 12; i++) {
        struct rect b = inset(R(q.x + i % 3 * (q.w / 3), q.y + i / 3 * 44, q.w / 3, 44), 3);
        NOTE("stamp\t%s", S[i]);
        int h = ui_hit(u, ui_id(u, S[i], 0, 0), b);
        round_fill(u->c, b, 7, h & H_HOVER ? T.hover : T.bg), round_line(u->c, inset(b, 2), 6, 2, 0xFFC71A1A);
        char t[40];
        int k = 0;
        for (const char *p = S[i]; *p; p++) {
            if (p > S[i] && isupper((u8)*p)) t[k++] = ' ';
            t[k++] = toupper((u8)*p);
        }
        t[k] = 0;
        text_in(u->c, b, A_CENTER, F_BOLD, T.fs - .5f, t, 0xFFC71A1A);
        if (h & H_CLICK) got = S[i];
    }
    cut_top(&q, 184);
    struct rect w = cut_top(&q, 34);
    int k = textbox(u, w, own, sizeof(own) - 20, "Other words", 0);
    struct rect b = cut_bottom(&q, 34);
    if (button(u, cut_right(&b, 110), "Take these", B_PRIMARY | (*own ? 0 : B_OFF)) || (k == 2 && *own)) got = own;
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) VW.ask = 0, vw_tool(TL_SELECT);
    if (button(u, cut_left(&b, 130), "calendar|Add the date", B_GHOST)) {
        char d[24];
        time_t now_ = time(NULL);
        struct tm m;
        strftime(d, sizeof(d), "%-d %b %Y", localtime_r(&now_, &m));
        if (!strstr(own, d)) snprintf(own + strlen(own), sizeof(own) - strlen(own), "%s%s", *own ? " " : "", d);
    }
    modal_end(u);
    if (got)
        snprintf(stamp_name, sizeof(stamp_name), "%s", got), VW.ask = 0, VW.tool = TL_STAMP,
                                                             say("Click where the stamp belongs", false);
}

// ---- what the file says about itself
// -------------------------------------------------------------------------------------------------------
static struct pfile *files;
static int nfiles = -1, take_file;

void vw_attached(const char *path) {
    if (take_file >= nfiles) return;
    pv_hold();
    struct pdfin *d = VW.e->src[0].d;
    size_t n;
    u8 *b = pd_bytes(d, pd_load(d, files[take_file].num), &n, 1u << 30);
    pv_go();
    if (b && !write_file(path, b, n)) say(sfmt("Saved “%s”", base_name(path)), false);
    else say("This file could not be saved", true);
    free(b);
}

static void ask_facts(struct ui *u) {
    static const char *const KEY[] = { "Title", "Author", "Subject", "Keywords" };
    static char v[4][300], was[4][300], made[200], by[200], begun[40], paper[80];
    static bool open;
    static struct scroll sc;
    if (!open) {
        open = true;
        pv_hold();
        for (int i = 0; i < 4; i++) pe_info(VW.e, KEY[i], v[i], sizeof(v[i])), memcpy(was[i], v[i], sizeof(v[i]));
        pe_info(VW.e, "Producer", made, sizeof(made)), pe_info(VW.e, "Creator", by, sizeof(by)),
            pe_info(VW.e, "CreationDate", begun, sizeof(begun));
        pd_files_free(files, MAX(nfiles, 0)), files = NULL, nfiles = pd_files(VW.e->src[0].d, &files);
        pv_go();
        float w = VW.pg[VW.cur].w * 25.4f / 72, h = VW.pg[VW.cur].h * 25.4f / 72;
        static const struct {
            const char *n;
            int w, h;
        } P_[] = { { "A3", 297, 420 }, { "A4", 210, 297 }, { "A5", 148, 210 }, { "Letter", 216, 279 },
            { "Legal", 216, 356 } };
        snprintf(paper, sizeof(paper), "%.0f × %.0f mm", w, h);
        for (int i = 0; i < LEN(P_); i++)
            if (fabsf(MIN(w, h) - P_[i].w) < 2 && fabsf(MAX(w, h) - P_[i].h) < 2)
                snprintf(paper, sizeof(paper), "%s%s, %.0f × %.0f mm", P_[i].n, w > h ? " across" : "", w, h);
    }
    float fh = nfiles > 0 ? 30 + MIN(nfiles, 4) * 30 : 0;
    struct rect q = modal(u, 500, 440 + fh, "Properties");
    for (int i = 0; i < 4; i++) {
        struct rect r = cut_top(&q, 34);
        label(u, cut_left(&r, 90), KEY[i], 0);
        textbox(u, inset2(r, 0, 1), v[i], sizeof(v[i]), "", 0);
        cut_top(&q, 5);
    }
    cut_top(&q, 6);
    struct stat s;
    int Y, M, D;
    char size[80] = "Not saved yet", when[40] = "";
    if (*VW.path && !stat(VW.path, &s)) snprintf(size, sizeof(size), "%s", size_str(s.st_size));
    if (sscanf(begun, "D:%4d%2d%2d", &Y, &M, &D) == 3 && M > 0 && M < 13)
        snprintf(when, sizeof(when), "%d %s %d", D,
            (const char *const[]){ "January", "February", "March", "April", "May", "June", "July", "August",
                "September", "October", "November", "December" }[M - 1],
            Y);
    const struct pdfin *d = VW.e->src[0].d;
    const char *const F[][2] = { { "File",
                                     *VW.path            ? short_path(VW.path)
                                         : *VW.made_from ? sfmt("Made from %s", base_name(VW.made_from))
                                                         : "Not saved yet" },
        { "Size", size }, { "Pages", sfmt("%d, this one %s", VW.npg, paper) }, { "Written with", *by ? by : made },
        { "Created", when },
        { "Protection",
            !d->cr                   ? "None"
                : pd_may(d, PD_EDIT) ? "Encrypted, changes are allowed"
                                     : "Encrypted, changes are not allowed" } };
    for (int i = 0; i < LEN(F); i++) {
        struct rect r = cut_top(&q, 23);
        text_in(u->c, cut_left(&r, 90), 0, F_REG, T.fs - .5f, F[i][0], T.dim),
            text_in(u->c, r, 0, F_REG, T.fs - .5f, *F[i][1] ? F[i][1] : "—", T.text);
    }
    if (nfiles > 0) {
        cut_top(&q, 8);
        text_in(u->c, cut_top(&q, 20), 0, F_MED, T.fs - .5f, "Files inside of this document", T.text);
        struct rect l = cut_top(&q, MIN(nfiles, 4) * 30), c = scroll_begin(u, l, &sc);
        for (int i = 0; i < nfiles; i++) {
            struct rect r = R(c.x, c.y + i * 30, c.w - 12, 28);
            if (button(u, cut_right(&r, 70), "Save…", B_SMALL))
                take_file = i, vw_pick(FOR_ATTACHED, "Save the attached file", "", true, files[i].name);
            file_icon(u->c, files[i].name, false, R(r.x, r.y + 4, 20, 20));
            text_in(u->c, R(r.x + 28, r.y, r.w - 110, 28), 0, F_REG, T.fs - .5f, files[i].name, T.text);
            if (files[i].size > 0)
                text_in(
                    u->c, inset2(cut_right(&r, 86), 10, 0), A_RIGHT, F_REG, T.fs - 1, size_str(files[i].size), T.dim);
        }
        scroll_end(u, l, &sc, nfiles * 30);
    }
    struct rect b = cut_bottom(&q, 34);
    bool news = false;
    for (int i = 0; i < 4; i++) news |= strcmp(v[i], was[i]) != 0;
    if (button(u, cut_right(&b, 100), news ? "Change" : "Close", B_PRIMARY) || ui_accept(u)) {
        if (news && vw_may(PD_EDIT)) {
            const char *kv[8];
            for (int i = 0; i < 4; i++) kv[2 * i] = KEY[i], kv[2 * i + 1] = v[i];
            pv_hold(), pe_step(VW.e, "Properties"), pe_inform(VW.e, kv, 4), pv_go();
        }
        open = false, VW.ask = VW.ask == ASK_FACTS ? 0 : VW.ask;
    }
    cut_right(&b, 8);
    if ((news && button(u, cut_right(&b, 90), "Cancel", 0)) || ui_key(u, 0, KEY_ESC)) open = false, VW.ask = 0;
    modal_end(u);
}

// ---- a protected or smaller copy
// ---------------------------------------------------------------------------------------------------------------
static struct {
    int read, limit, allow[5], dots, flat, open;
    char user[100], owner[100];
} LK = { .allow = { 1, 1, 0, 1, 1 } };

static void unflat(void) {  // the copy is written: here the notes stay notes
    VW.after = NULL;
    pv_hold(), pe_undo(VW.e, false), pv_go();
    vw_did(-1);
}

void vw_lock_save(const char *path) {
    static const int ALLOW[] = { PD_PRINT, PD_COPY, PD_EDIT | PD_PAGES, PD_NOTES, PD_FILL },
                     DOTS[] = { 0, 300, 200, 150, 100 };
    struct pmade how = { .dots = DOTS[LK.dots], .open = LK.open };
    if (LK.read) how.user = LK.user;
    if (LK.limit) {
        how.owner = LK.owner;
        for (int i = 0; i < 5; i++) how.allow |= LK.allow[i] ? ALLOW[i] : 0;
    } else how.allow = ~0;
    if (LK.flat) {
        pv_hold(), pe_step(VW.e, "Join notes with the pages");
        for (int i = 0; i < VW.npg; i++) pe_flatten(VW.e, i, false), pe_flatten(VW.e, i, true);
        pv_go(), VW.after = unflat;
    }
    vw_save(path, &how, false);
    memset(LK.user, 0, sizeof(LK.user)), memset(LK.owner, 0, sizeof(LK.owner)), LK.read = LK.limit = 0;
}

static void ask_lock(struct ui *u) {
    bool was = VW.e->src[0].d->cr != NULL;
    struct rect q = modal(u, 470, 452 + (was ? 30 : 0), "Protected or smaller copy"), r;
    checkbox(u, cut_top(&q, 26), "A password is needed to open it", &LK.read);
    if (LK.read) LK.open = 0;
    r = cut_top(&q, 38);
    cut_left(&r, 28);
    if (LK.read) textbox(u, inset2(r, 0, 2), LK.user, sizeof(LK.user), "Password for reading", E_PASSWORD);
    else text_in(u->c, r, 0, F_REG, T.fs - 1, "Without it nobody can read the file, not even you.", T.faint);
    checkbox(u, cut_top(&q, 26), "Only some things are allowed", &LK.limit);
    r = cut_top(&q, 38);
    cut_left(&r, 28);
    if (LK.limit)
        textbox(u, inset2(r, 0, 2), LK.owner, sizeof(LK.owner), "Password for everything else", E_PASSWORD),
            LK.open = 0;
    else text_in(u->c, r, 0, F_REG, T.fs - 1, "Programs are asked to keep to that; it is not a lock.", T.faint);
    static const char *const A[] = { "Print", "Copy text", "Change it", "Write notes", "Fill in forms" };
    for (int i = 0; i < 5; i++) {
        struct rect k = R(q.x + 28 + i % 2 * 190, q.y + i / 2 * 26, 180, 26);
        if (LK.limit) checkbox(u, k, A[i], &LK.allow[i]);
        else text_in(u->c, R(k.x + 28, k.y, 150, 26), 0, F_REG, T.fs, A[i], T.faint);
    }
    cut_top(&q, 84);
    if (was) {
        checkbox(u, cut_top(&q, 26), "Take the protection away", &LK.open), cut_top(&q, 4);
        if (LK.open) LK.read = LK.limit = 0;
    }
    separator(u, cut_top(&q, 9));
    r = cut_top(&q, 32);
    label(u, cut_left(&r, 90), "Pictures", 0);
    dropdown(u, r,
        "As they are|At most 300 dots per inch: for printing|At most 200 dots per inch|At most 150 dots per inch: for the screen|At most 100 dots per inch: very small",
        &LK.dots);
    cut_top(&q, 8);
    checkbox(u, cut_top(&q, 26), "Notes and forms become a part of the pages", &LK.flat);
    struct rect b = cut_bottom(&q, 34);
    bool ok = (!LK.read || *LK.user) && (!LK.limit || *LK.owner);
    if (button(u, cut_right(&b, 130), "Save a copy…", B_PRIMARY | (ok ? 0 : B_OFF))) {
        if (LK.open && !pd_may(VW.e->src[0].d, PD_EDIT)) VW.ask = ASK_OWNER;
        else {
            char n[300];
            snprintf(n, sizeof(n), "%.200s", VW.name);
            char *p = strrchr(n, '.');
            if (p && p > n) *p = 0;
            snprintf(n + strlen(n), sizeof(n) - strlen(n),
                LK.read || LK.limit ? " protected.pdf"
                    : LK.dots       ? " small.pdf"
                                    : " copy.pdf");
            VW.ask = 0, vw_pick(FOR_COPY, "Save a copy", "pdf", true, n);
        }
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) VW.ask = 0;
    modal_end(u);
}

// ---- pictures and text out of the pages
// ---------------------------------------------------------------------------------------------------------
static struct {
    int kind, dots, n, bad;
    int *list;
    char range[100], dir[PATH_MAX], stem[256], err[200];
} EX = { .dots = 2 };
static const int EDOTS[] = { 72, 100, 150, 200, 300, 600 };

static void export_run(struct task *t) {
    int npg = VW.npg, wide = npg > 999 ? 4 : npg > 99 ? 3 : npg > 9 ? 2 : 1;
    char p[PATH_MAX];
    EX.bad = 0, *EX.err = 0;
    if (EX.kind == 2) {
        snprintf(p, sizeof(p), "%s", free_name(EX.dir, sfmt("%s.txt", EX.stem)));
        FILE *f = fopen(p, "we");
        if (!f) {
            snprintf(EX.err, sizeof(EX.err), "%s", strerror(errno)), EX.bad = 1;
            return;
        }
        for (int i = 0; i < EX.n && !t->stop; i++) {
            struct text o = { 0 };
            pv_lock();
            struct ptext *x = pt_load(pe_d(VW.e, EX.list[i]), pe_i(VW.e, EX.list[i]), PR_NOTES);
            pv_unlock();
            if (x) pt_copy(x, 0, x->n, &o), pt_free(x);
            if (i) fputs("\n\f", f);
            fwrite(o.s ? o.s : "", 1, o.n, f), free(o.s);
            t->progress = (i + 1.f) / EX.n;
        }
        if (fclose(f)) snprintf(EX.err, sizeof(EX.err), "%s", strerror(errno)), EX.bad = 1;
        snprintf(EX.dir, sizeof(EX.dir), "%s", p);
        return;
    }
    float z = EDOTS[EX.dots] / 72.f;
    for (int i = 0; i < EX.n && !t->stop && !EX.bad; i++) {
        pv_lock();
        struct prjob *j = pr_begin(pe_d(VW.e, EX.list[i]), pe_i(VW.e, EX.list[i]), z, 0, PR_NOTES, NULL);
        int w = pr_w(j), h = pr_h(j), per = CLAMP((512 << 10) / 4 / MAX(w, 1), 8, 256);
        struct pohow how = { .quality = 90, .dpi = EDOTS[EX.dots] };
        snprintf(p, sizeof(p), "%.3800s/%.200s-%0*d.%s", EX.dir, EX.stem, wide, EX.list[i] + 1,
            po_ext(EX.kind ? PO_JPEG : PO_PNG));
        struct pixout *o = po_open(p, EX.kind ? PO_JPEG : PO_PNG, w, h, &how, EX.err, sizeof(EX.err));
        u32 *px = malloc((size_t)w * per * 4);
        bool ok = o && px;
        for (int y = 0; ok && y < h && !t->stop; y += per) {
            pr_rows(j, y, MIN(per, h - y), px, w), ok = po_rows(o, px, MIN(per, h - y), w);
            t->progress = (i + (float)y / h) / EX.n;
        }
        pr_end(j), free(px);
        pv_unlock();
        if (o && !po_close(o, ok && !t->stop, EX.err, sizeof(EX.err))) ok = false;
        if (!ok && !t->stop) EX.bad = 1;
    }
}

static void export_done(struct task *t) {
    if (t->stop) say("Stopped", false);
    else if (EX.bad) say(sfmt("Could not export: %s", EX.err), true);
    else if (EX.kind == 2) say(sfmt("Saved “%s”", base_name(EX.dir)), false);
    else say(sfmt("%d picture%s saved in “%s”", EX.n, EX.n == 1 ? "" : "s", base_name(EX.dir)), false);
    free(EX.list), EX.list = NULL;
}

void vw_export(const char *dir) {
    EX.list = range_of(EX.range, &EX.n);
    if (!EX.list) return;
    snprintf(EX.dir, sizeof(EX.dir), "%s", dir), snprintf(EX.stem, sizeof(EX.stem), "%.200s", VW.name);
    char *p = strrchr(EX.stem, '.');
    if (p && p > EX.stem) *p = 0;
    VW.job_name = "Exporting";
    if (headless) export_run(&VW.job), export_done(&VW.job);
    else task_start(&VW.job, export_run, export_done, NULL);
}

static void ask_export(struct ui *u) {
    struct rect q = modal(u, 430, 270, "Export the pages"), r = cut_top(&q, 34);
    label(u, cut_left(&r, 90), "As", 0);
    segmented(u, r, "PNG pictures|JPEG pictures|Text", &EX.kind);
    cut_top(&q, 10), r = cut_top(&q, 32);
    label(u, cut_left(&r, 90), "Pages", 0);
    textbox(u, r, EX.range, sizeof(EX.range), sfmt("All, or 1-3, 7 (of %d)", VW.npg), 0);
    cut_top(&q, 10), r = cut_top(&q, 32);
    if (EX.kind < 2) {
        label(u, cut_left(&r, 90), "Sharpness", 0);
        dropdown(u, r,
            "72 dots per inch: small|100 dots per inch|150 dots per inch: for the screen|200 dots per inch|300 dots per inch: for printing|600 dots per inch: very large",
            &EX.dots);
        cut_top(&q, 6);
        text_in(u->c, cut_top(&q, 20), A_RIGHT, F_REG, T.fs - 1,
            sfmt("%.0f × %.0f pixels", VW.pg[VW.cur].w * EDOTS[EX.dots] / 72, VW.pg[VW.cur].h * EDOTS[EX.dots] / 72),
            T.dim);
    } else text_in(u->c, r, 0, F_REG, T.fs - 1, "The words of all pages in one file, without pictures.", T.dim);
    struct rect b = cut_bottom(&q, 34);
    if (button(u, cut_right(&b, 150), "Choose a folder…", B_PRIMARY)) {
        int n, *l = vw_may(PD_COPY) ? range_of(EX.range, &n) : NULL;
        if (l) free(l), VW.ask = 0, vw_pick(FOR_EXPORT, "Where to?", "", false, NULL);
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) VW.ask = 0;
    modal_end(u);
}

// ---- headers, footers, watermark
// -----------------------------------------------------------------------------------------------------------------
static void ask_band(struct ui *u) {
    static char b6[6][120], range[100], first[12] = "1";
    static float size = 10;
    static int col;
    struct rect q = modal(u, 560, 396, "Headers and footers"), r;
    static const char *const HINT[] = { "Left", "Middle", "Right" };
    for (int i = 0; i < 2; i++) {
        text_in(u->c, cut_top(&q, 20), 0, F_MED, T.fs - .5f, i ? "At the bottom" : "At the top", T.text);
        r = cut_top(&q, 34);
        for (int k = 0; k < 3; k++) {
            NOTE("band\t%d", i * 3 + k + 1);
            textbox(u, inset2(cut_left(&r, q.w / 3), 2, 1), b6[i * 3 + k], sizeof(b6[0]), HINT[k], 0);
        }
        cut_top(&q, 8);
    }
    caption(u, cut_top(&q, 20), "%p: number of the page   %n: how many   %d: today   %f: name of the file", 0);
    r = cut_top(&q, 32);
    if (button(u, cut_left(&r, 170), "list-number|Page numbers", B_SMALL)) snprintf(b6[4], sizeof(b6[4]), "%%p / %%n");
    cut_left(&r, 8);
    if (button(u, cut_left(&r, 150), "calendar|Date and name", B_SMALL))
        snprintf(b6[0], sizeof(b6[0]), "%%f"), snprintf(b6[2], sizeof(b6[2]), "%%d");
    cut_left(&r, 8);
    if (button(u, cut_left(&r, 80), "Empty", B_SMALL)) memset(b6, 0, sizeof(b6));
    cut_top(&q, 10), r = cut_top(&q, 32);
    label(u, cut_left(&r, 50), "Size", 0);
    slider(u, cut_left(&r, 130), &size, 6, 24), size = roundf(size);
    text_in(u->c, cut_left(&r, 40), 0, F_REG, T.fs - 1, sfmt("%.0f", size), T.dim);
    segmented(u, r, "Black|Grey|Blue", &col);
    cut_top(&q, 8), r = cut_top(&q, 32);
    label(u, cut_left(&r, 50), "Pages", 0);
    textbox(u, cut_left(&r, 190), range, sizeof(range), "All, or 2-, or 1-3", 0);
    cut_left(&r, 14);
    label(u, cut_left(&r, 170), "The first one has number", 0);
    textbox(u, cut_left(&r, 60), first, sizeof(first), "1", E_NUMBER);
    struct rect b = cut_bottom(&q, 34);
    bool any = false;
    for (int i = 0; i < 6; i++) any |= *b6[i] != 0;
    if (button(u, cut_right(&b, 130), "Put them in", B_PRIMARY | (any ? 0 : B_OFF))) {
        int n, *l = range_of(range, &n);
        if (l) {
            pv_hold(), pe_step(VW.e, "Headers and footers");
            for (int i = 0; i < 6; i++)
                if (*b6[i])
                    pe_band(VW.e, l, n,
                        &(struct pband){ .text = b6[i],
                            .place = i,
                            .size = size,
                            .rgb = (const u32[]){ 0, 0x64748B, 0x1D4ED8 }[col],
                            .margin = 30,
                            .first = MAX(0, atoi(first)),
                            .alpha = 1 });
            pv_go(), free(l), vw_did(-1), VW.ask = 0;
        }
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) VW.ask = 0;
    modal_end(u);
}

static void ask_water(struct ui *u) {
    static char words[100], range[100];
    static float op = .18f;
    static u32 col = 0xDC2626;
    struct rect q = modal(u, 440, 330, "Watermark"), r = cut_top(&q, 34);
    int k = textbox(u, r, words, sizeof(words), "Words across every page: DRAFT, CONFIDENTIAL …", E_FOCUS);
    cut_top(&q, 12);
    swatches(u, cut_top(&q, 58), 12, &col);
    cut_top(&q, 6), r = cut_top(&q, 30);
    label(u, cut_left(&r, 70), "Strength", 0);
    text_in(u->c, cut_right(&r, 44), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f%%", op * 100), T.dim);
    slider(u, r, &op, .04f, .8f);
    cut_top(&q, 6), r = cut_top(&q, 32);
    label(u, cut_left(&r, 70), "Pages", 0);
    textbox(u, r, range, sizeof(range), "All, or 2-, or 1-3", 0);
    struct rect b = cut_bottom(&q, 34);
    if ((button(u, cut_right(&b, 120), "Put it in", B_PRIMARY | (*words ? 0 : B_OFF)) || k == 2) && *words) {
        int n, *l = range_of(range, &n);
        if (l) {
            pv_hold(), pe_step(VW.e, "Watermark");
            pe_band(VW.e, l, n,
                &(struct pband){ .text = words, .size = 144, .rgb = col, .first = 1, .big = true, .alpha = op });
            pv_go(), free(l), vw_did(-1), VW.ask = 0;
        }
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) VW.ask = 0;
    modal_end(u);
}

static void ask_owner(struct ui *u) {
    static char pw[100];
    static bool bad;
    struct rect q = modal(u, 420, 220, "Not allowed");
    text_wrap(u->c, cut_top(&q, 44), 0, F_REG, T.fs,
        "The author of this file does not allow that. With the author's password everything is allowed.", T.dim);
    int k = textbox(u, cut_top(&q, 34), pw, sizeof(pw), "Password of the author", E_PASSWORD | E_FOCUS);
    text_in(u->c, cut_top(&q, 22), 0, F_REG, T.fs - 1, bad ? "That is not the password" : "", T.bad);
    if (k == 1) bad = false;
    struct rect b = cut_bottom(&q, 34);
    if (button(u, cut_right(&b, 100), "Unlock", B_PRIMARY | (*pw ? 0 : B_OFF)) || (k == 2 && *pw)) {
        bool ok = false;
        pv_hold();
        for (int i = 0; i < VW.e->nsrc; i++) ok |= VW.e->src[i].d->cr && pd_owner(VW.e->src[i].d, pw);
        pv_go();
        if (ok) VW.ask = 0, say("Everything is allowed now", false);
        bad = !ok, memset(pw, 0, sizeof(pw));
    }
    cut_right(&b, 8);
    if (button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC))
        VW.ask = 0, bad = false, memset(pw, 0, sizeof(pw));
    modal_end(u);
}

void vw_dialogs(struct ui *u) {
    if (VW.pick.open || !VW.e || VW.job.state) return;
    switch (VW.ask) {
    case ASK_FACTS: ask_facts(u); break;
    case ASK_LOCK: ask_lock(u); break;
    case ASK_EXPORT: ask_export(u); break;
    case ASK_BAND: ask_band(u); break;
    case ASK_WATER: ask_water(u); break;
    case ASK_SIGN: ask_sign(u); break;
    case ASK_STAMP: ask_stamp(u); break;
    case ASK_OWNER: ask_owner(u); break;
    case ASK_NAME: {  // others see it on the notes in a file
        static char name[60];
        static bool open;
        if (!open) snprintf(name, sizeof(name), "%s", VW.author), open = true;
        int k = ask_text(u, "Your name on new notes", "Nothing: the notes have no name", name, sizeof(name), "Use");
        if (k == 1) snprintf(VW.author, sizeof(VW.author), "%s", name), vw_keep();
        if (k) VW.ask = 0, open = false;
        break;
    }
    case ASK_CLOSE: {
        int k = ask3(u, "Save the changes?", sfmt("“%s” has been changed.", VW.name), "Save", "Don't save");
        if (k) VW.ask = 0;
        if (k == 1) vw_close(true);
        if (k == 3) vw_close(false);
        break;
    }
    }
}
