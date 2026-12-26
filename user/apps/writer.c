// SPDX-License-Identifier: GPL-3.0-or-later
// Writer: text documents on pages. Reads docx, odt, rtf, html, md and txt; writes docx, pdf, html, md and txt.
#include "office.h"

static struct rdoc *d;
static float zoom = 1, side_w = 220, sx;
static struct scroll sc, out_sc;
static bool side, finding, cased, setup, grid_open, link_open, fit = true;
static char find[200], repl[200], link_buf[500];
static int matches;
static struct rect grid_at;

enum {
    X_NEW = 1,
    X_OPEN,
    X_SAVE,
    X_SAVEAS,
    X_PDF,
    X_EXPORT,
    X_SETUP,
    X_FIND,
    X_REPLACE,
    X_OUTLINE,
    X_LINK,
    X_PIC,
    X_TABLE,
    X_BREAK,
    X_RULE,
    X_DATE,
    X_FULL,
    X_HOME,
    X_STYLE,
    X_UNDO,
    X_REDO,
    X_ZIN,
    X_ZOUT,
    X_ZFIT,
    X_Z100,
    X_CLEAR
};

// ---- templates ----------------------------------------------------------------------------------
static const struct tmpl {
    const char *name;
    color accent;
    int font;
    const char *foot, *text;
} TMPL

    [] = {
        { "Blank", 0, 0, "", "" },
        { "Letter", 0, 1, "",
            "Your name  \nStreet and number  \nCity\n\n\n{date}\n\n\nRecipient  \nStreet and number  \nCity\n\n\n**Subject of this letter**\n\nDear Sir or Madam,\n\nWrite here what the letter is about. The first paragraph says why you are writing, the next ones give the details.\n\nThe last paragraph says what you would like to happen next.\n\nYours faithfully,\n\n\nYour name\n" },
        { "Résumé", RGB(0x0F766E), 0, "",
            "<p class=title>Your Name</p>\n\n<p class=subtitle>What you do in one line</p>\n\nyou@example.com · 01234 567890 · City\n\n## Profile\n\nTwo or three sentences about what you are good at and what you are looking for.\n\n## Experience\n\n| | |\n|---|---|\n| **2023 – today** | **Position, Company**<br>What you are responsible for and what came out of it. |\n| **2020 – 2023** | **Position, Company**<br>What you were responsible for and what came out of it. |\n\n## Education\n\n| | |\n|---|---|\n| **2017 – 2020** | **Degree, University** |\n\n## Skills\n\n- Languages and how well you speak them\n- Tools you know well\n- Things that set you apart\n" },
        { "Report", RGB(0x1D4ED8), 0, "{title}||Page {page} of {pages}",
            "<p class=title>Title of the report</p>\n\n<p class=subtitle>Author, {date}</p>\n\n# Summary\n\nWhat was looked at, what was found and what should be done, in a few sentences.\n\n# Background\n\nWhy this report exists and what the reader needs to know first.\n\n# Results\n\n| Quarter | Income | Costs | Result |\n|---|---:|---:|---:|\n| First | 1200 | 900 | 300 |\n| Second | 1450 | 940 | 510 |\n| Third | 1600 | 1010 | 590 |\n\n## What the numbers say\n\n1. The most important result\n2. The second one\n3. The third one\n\n> A sentence that is worth remembering.\n\n# Next steps\n\n- [ ] First step\n- [ ] Second step\n" },
        { "Meeting notes",
            RGB(0xB45309), 0, "", "<p class=title>Meeting</p>\n\n<p class=subtitle>{date}</p>\n\n**Present:** names\n\n## Topics\n\n1. First topic\n2. Second topic\n\n## Decisions\n\n- What was decided\n\n## To do\n\n- [ ] Task, person, until when\n- [ ] Task, person, until when\n" },
        { "Invoice", RGB(0x7C3AED), 0, "|Bank · Account number · Tax number|",
            "<p class=title>Invoice</p>\n\nYour company · Street and number · City\n\n\nCustomer  \nStreet and number  \nCity\n\n\nInvoice number: 0001  \nDate: {date}\n\n| Description | Quantity | Price | Amount |\n|---|---:|---:|---:|\n| First item | 2 | 50.00 | 100.00 |\n| Second item | 1 | 80.00 | 80.00 |\n| **Total** | | | **180.00** |\n\nPlease pay within 14 days. Thank you for your order.\n" },
    };

static void fill_template(struct rdoc *o, int k) {
    const struct tmpl *t = &TMPL[k];
    time_t now = time(NULL);
    struct tm m;
    localtime_r(&now, &m);
    char day[40];
    strftime(day, sizeof(day), "%d %B %Y", &m);
    struct str s = { 0 };
    put(&s, "", 0);
    for (const char *p = t->text; *p;)
        if (!strncmp(p, "{date}", 6)) {
            put(&s, *day == '0' ? day + 1 : day, -1);
            p += 6;
        } else if (!strncmp(p, "\n\n\n", 3)) {
            put(&s, "\n\n&nbsp;\n\n", -1);
            p += 3;
        } else put(&s, p++, 1);
    for (int i = 0; i < S_FIXED; i++) {
        if (t->font && i != S_CODE) o->st[i].c.font = t->font;
        if (t->accent && (i == S_TITLE || (i >= S_H1 && i <= S_H4))) o->st[i].c.col = t->accent;
    }
    doc_markdown(o, s.b);
    free(s.b);
    snprintf(o->foot, sizeof(o->foot), "%s", t->foot);
    for (int i = 0; i < o->np; i++) {
        struct para *p = o->p[i];
        if (p->n == 2 && !memcmp(p->s, "\xC2\xA0", 2)) rp_cut(p, 0, 2);
    }
    if (k == 2)
        for (int i = 0; i < o->ntb; i++) {
            o->tb[i].lines = false;
            o->tb[i].w[0] = 100;
            o->tb[i].w[1] = o->pw - o->ml - o->mr - 100;
            o->tb[i].pad = 2;
        }
    if (k == 2) {
        int n = 0;
        for (int i = 0; i < o->np; i++) {
            struct para *p = o->p[i];
            if (p->a.tbl && p->a.head) {
                rp_free(p);
                continue;
            }
            o->p[n++] = p;
        }
        o->np = n;
    }
    if (k == 5)
        for (int i = 0; i < o->ntb; i++) {
            float w = o->pw - o->ml - o->mr;
            o->tb[i].w[0] = w * 0.46f;
            for (int c = 1; c < 4; c++) o->tb[i].w[c] = w * 0.18f;
        }
    rd_ready(o);
    if (t->font == 1) o->st[0].p.after = 6;
}

// ---- files --------------------------------------------------------------------------------------
static void show(struct rdoc *n) {
    rd_free(d);
    d = n;
    sc = (struct scroll){ 0 };
    sx = 0;
    finding = false;
    matches = 0;
}

static void fresh(int k) {
    struct rdoc *n = rd_new();
    fill_template(n, k);
    show(n);
}

static int load(const char *p, char *err, int size) {
    struct rdoc *n = rd_new();
    if (doc_load(n, p, err, size)) {
        rd_free(n);
        return -1;
    }
    show(n);
    return 0;
}

static int store(const char *p, char *err, int size) {
    int s = d->saved, r = doc_save(d, p, err, size);
    d->saved = s;
    return r;
}

static int to_pdf(const char *p) { return doc_pdf(d, p); }

static void saved(bool yes) {
    d->saved = yes ? d->at : -2;
    if (yes) d->lost = 0;
}

static bool dirty(void) { return rd_dirty(d); }
static u32 rev(void) { return d->rev; }

static const char *loss(void) {
    static char t[300];
    static const struct {
        int f;
        const char *n;
    } L[] = { { LOST_COMMENTS, "comments" }, { LOST_NOTES, "footnotes" }, { LOST_SHAPES, "drawings" },
        { LOST_CHANGES, "tracked changes" }, { LOST_FIELDS, "fields" }, { LOST_COLUMNS, "columns" } };
    *t = 0;
    int n = 0;
    for (int i = 0; i < LEN(L); i++)
        if (d->lost & L[i].f) n += snprintf(t + n, sizeof(t) - n, "%s%s", n ? ", " : "", L[i].n);
    return t;
}

static void suggest(char *b, int size) {
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->n) {
            int n = 0;
            for (const char *s = d->p[i]->s; *s && n < size && *s != '\v'; s++) b[n++] = *s;
            while (n == size && n && ((u8)b[n - 1] >= 0x80 || b[n - 1] == ' ')) b[--n] = 0;
            b[n] = 0;
            return;
        }
}

static const char *tmpl(int i) { return TMPL[i].name; }

static void preview(struct ui *u, struct rect k, int i) {
    static struct rdoc *p[LEN(TMPL)];
    if (!p[i]) {
        p[i] = rd_new();
        fill_template(p[i], i);
    }
    float z = k.w / p[i]->pw;
    rd_draw(u->c, p[i], k.x, k.y, z, 0, p[i]->ph, false);
    doc_band(u->c, p[i], 0, k.x, k.y, z);
}

static bool insert_pic(const char *p) {
    size_t n;
    char *b = read_file(p, &n);
    int k = b ? rd_pic(d, b, n,
                    ext_in(p, "jpeg jpg")  ? "jpg"
                        : ext_in(p, "gif") ? "gif"
                        : ext_in(p, "bmp") ? "bmp"
                                           : "png",
                    0, 0)
              : 0;
    free(b);
    if (!k) {
        say(sfmt("“%s” is no picture that Writer can read", base_name(p)), true);
        return false;
    }
    rd_insert_pic(d, k);
    O->take_focus = true;
    return true;
}

static void picked(int what, const char *p) {
    (void)what;
    insert_pic(p);
}

static struct office of = { .app = "writer",
    .title = "Writer",
    .what = "document",
    .ext = "docx",
    .reads = "docx odt rtf html htm md markdown txt",
    .writes = "docx html htm md markdown txt text",
    .ntmpl = LEN(TMPL),
    .tmpl = tmpl,
    .ratio = 1.32f,
    .preview = preview,
    .fresh = fresh,
    .load = load,
    .store = store,
    .pdf = to_pdf,
    .saved = saved,
    .dirty = dirty,
    .rev = rev,
    .loss = loss,
    .suggest = suggest,
    .picked = picked };

// ---- what menus and keys do ---------------------------------------------------------------------
static void set_zoom(float z, struct rect view) {
    z = clampf(z, 0.3f, 4);
    float mid = sc.to + view.h / 2, q = z / zoom;
    zoom = z;
    fit = false;
    sc.h *= q;
    sc.to = sc.y = MAX(0, mid * q - view.h / 2);
}

static void search(int dir) {
    struct rpos f = d->a, t = d->c;
    if (f.p > t.p || (f.p == t.p && f.i > t.i)) { f = d->c; }
    if (!dir) {
        rd_select(d, f, f);
        dir = 1;
    }
    matches = rd_find(d, find, dir, cased, false);
    if (*find && !matches) d->a = d->c;
}

static void do_it(struct ui *u, int x) {
    u->again = true;
    if (O->start && x != X_NEW && x != X_OPEN && x != X_FULL) return;
    time_t now = time(NULL);
    struct tm m;
    localtime_r(&now, &m);
    char day[40];
    switch (x) {
    case X_NEW: of_new_window(); break;
    case X_OPEN: of_pick(PICK_OPEN, NULL, NULL); break;
    case X_SAVE: of_save(); break;
    case X_SAVEAS: of_pick(PICK_SAVE, NULL, NULL); break;
    case X_PDF: of_pick(PICK_EXPORT, NULL, NULL); break;
    case X_SETUP: setup = true; break;
    case X_FIND:
    case X_REPLACE:
        finding = true;
        if (rd_some(d) && d->a.p == d->c.p) {
            char *t = rd_text(d, true);
            if (strlen(t) < sizeof(find)) strcpy(find, t);
            free(t);
        }
        u->focus = 0;
        if (*find) search(0);
        break;
    case X_OUTLINE: side = !side; break;
    case X_LINK: {
        const char *l = rd_link_at(d, d->c);
        snprintf(link_buf, sizeof(link_buf), "%s", l ? l : "https://");
        link_open = true;
        u->focus = 0;
        break;
    }
    case X_PIC: of_pick(PICK_OTHER, "Insert a picture", "png jpg jpeg gif bmp"); break;
    case X_BREAK: {
        rd_group(d);
        if (rd_some(d)) rd_delete(d);
        if (d->p[d->c.p]->a.tbl) {
            say("A table has no page breaks", true);
            break;
        }
        if (d->c.i) rd_insert(d, "\n", 1);
        rd_paras(d, RP_BREAK, (struct pattr){ .page_break = 1 });
        O->take_focus = true;
        break;
    }
    case X_RULE:
        rd_insert_rule(d);
        O->take_focus = true;
        break;
    case X_DATE:
        strftime(day, sizeof(day), "%d %B %Y", &m);
        rd_group(d);
        rd_insert(d, *day == '0' ? day + 1 : day, -1);
        O->take_focus = true;
        break;
    case X_FULL: win_state(u->win, 3); break;
    case X_HOME: of_home(); break;
    case X_STYLE:
        rd_style_from_here(d);
        say(sfmt("Style “%s” now looks like this paragraph", d->st[d->p[d->c.p]->a.style].name), false);
        break;
    case X_UNDO: rd_undo(d, false); break;
    case X_REDO: rd_undo(d, true); break;
    case X_CLEAR: rd_chars(d, RC_CLEAR, (struct cattr){ 0 }); break;
    }
}

static const char *TABLE_MENU =
    "Row above|Row below|Column to the left|Column to the right|-|Join or split cells|Header row on or off|Lines on or off|-|trash:Delete row|trash:Delete column|trash:Delete table";

static void table_menu(int m) {
    static const int W[] = { RT_ROW_ABOVE, RT_ROW_BELOW, RT_COL_LEFT, RT_COL_RIGHT, -1, RT_JOIN, RT_HEAD, RT_LINES, -1,
        RT_DEL_ROW, RT_DEL_COL, RT_DEL };
    if (m >= 0 && m < LEN(W) && W[m] >= 0) {
        rd_table_do(d, W[m], 0);
        O->take_focus = true;
    }
}

// ---- parts of the window ------------------------------------------------------------------------
static void toolbar(struct ui *u, struct rect b) {
    fill(u->c, b, T.side);
    fill(u->c, R(b.x, b.y + b.h - 1, b.w, 1), T.line);
    b = inset2(b, 8, 0);
    struct rect right = cut_right(&b, 62);
    struct pattr p = d->p[d->c.p]->a;
    static char st[2600];
    int n = 0;
    *st = 0;
    for (int i = 0; i < d->nst; i++) n += snprintf(st + n, sizeof(st) - n, "%s%.40s", i ? "|" : "", d->st[i].name);
    static int s;
    s = p.style;
    struct rect r = center(cut_left(&b, 112), 108, 29);
    if (dropdown(u, r, st, &s)) {
        rd_paras(d, RP_STYLE, (struct pattr){ .style = s });
        O->take_focus = true;
    }
    tooltip(u, r, "Paragraph style (Ctrl+0 to 4)");
    if (rich_tools(u, &b, d, true)) O->take_focus = true;
    tool_gap(u, &b);
    bool tb = p.tbl;
    if (b.w > 34 && tool(u, &b, "plus", "Insert a table, a picture, a link…", false)) {
        menu_open(u, "insert");
        grid_at = R(b.x - 31, b.y, 31, b.h);
    }
    int in = menu(u, "insert",
        tb ? "table:!Table…|image:Picture…|link:Link…\tCtrl+K|-|page-break:!Page break\tCtrl+Enter|minus:Line|calendar:Date"
           : "table:Table…|image:Picture…|link:Link…\tCtrl+K|-|page-break:Page break\tCtrl+Enter|minus:Line|calendar:Date");
    static const int IN[] = { 0, X_PIC, X_LINK, 0, X_BREAK, X_RULE, X_DATE };
    if (in == 0) {
        grid_open = true;
        u->again = true;
    } else if (in > 0) do_it(u, IN[in]);
    if (tb && tool(u, &b, "table", "Change this table", false)) menu_open(u, "table");
    table_menu(menu(u, "table", TABLE_MENU));
    color c;
    if (tb && color_tool(u, &b, "bucket", "Colour of the cell", "cell", p.shade, "None", &c)) {
        rd_table_do(d, RT_SHADE, c);
        O->take_focus = true;
    }
    if (tool(u, &right, "search", "Find and replace (Ctrl+F)", finding)) {
        if (finding) {
            finding = false;
            O->take_focus = true;
        } else do_it(u, X_FIND);
    }
    if (tool(u, &right, "sidebar", "Outline", side)) do_it(u, X_OUTLINE);
}

static void find_bar(struct ui *u, struct rect *r) {
    int w;
    if (!find_fields(u, r, find, sizeof(find), repl, sizeof(repl), &cased, matches, &w)) {
        finding = false;
        return;
    }
    if (w == FIND_TYPED || w == FIND_CASE) search(0);
    if (w == FIND_NEXT || w == FIND_PREV) search(w == FIND_NEXT ? 1 : -1);
    if (w == FIND_ONE) {
        rd_group(d);
        if (rd_some(d) && matches) rd_replace(d, repl);
        search(1);
    }
    if (w == FIND_ALL) {
        rd_group(d);
        int n = rd_find(d, find, 1, cased, true);
        for (int i = 0; i < n; i++) {
            rd_replace(d, repl);
            if (i + 1 < n) rd_find(d, find, 1, cased, false);
        }
        say(sfmt("%d replaced", n), false);
        matches = 0;
    }
}

static void outline(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    text_in(u->c, inset2(cut_top(&r, 34), 14, 0), A_LEFT, F_BOLD, T.fs - 1, "Outline", T.dim);
    struct rect c = scroll_begin(u, r, &out_sc);
    float y = c.y;
    int now = -1;
    for (int i = 0; i <= d->c.p; i++)
        if (d->st[d->p[i]->a.style].outline && d->p[i]->n) now = i;
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        int l = p->a.style == S_TITLE ? 1 : d->st[p->a.style].outline;
        if (!l || !p->n) continue;
        struct rect k = R(c.x + 6, y, c.w - 14, 28);
        y += 28;
        if (k.y > r.y + r.h || k.y + k.h < r.y) continue;
        if (list_row(u, k, p, i == now) & H_PRESS) {
            rd_select(d, (struct rpos){ i, 0 }, (struct rpos){ i, 0 });
            sc.to = p->l ? MAX(0, (p->l[0].y - 30) * zoom * 4 / 3) : sc.to;
            d->reveal = false;
            O->take_focus = true;
        }
        char t[200];
        snprintf(t, sizeof(t), "%s", p->s);
        for (char *q = t; *q; q++)
            if (*q == '\v' || *q == '\t') *q = ' ';
        text_in(u->c, R(k.x + 8 + (l - 1) * 14, k.y, k.w - 14 - (l - 1) * 14, k.h), A_LEFT, l == 1 ? F_MED : F_REG,
            T.fs, t, l == 1 ? T.text : T.dim);
    }
    if (y == c.y)
        text_wrap(u->c, R(r.x + 14, r.y + 4, r.w - 28, 80), 0, F_REG, T.fs - 1,
            "Headings show up here. Make one with the style “Heading 1” or by typing # and a space.", T.faint);
    scroll_end(u, r, &out_sc, y - c.y + 10);
}

static void pages(struct ui *u, struct rect r) {
    rd_layout(d);
    if (fit) {
        float want = (r.w - 60) / (d->pw * 4 / 3);
        zoom = clampf(MIN(want, 1.15f), 0.4f, 1.15f);
    }
    if (u->mods & M_CTRL && u->wheel && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
        set_zoom(zoom * (u->wheel < 0 ? 1.1f : 1 / 1.1f), r);
        u->wheel = 0;
    }
    float z = zoom * 4 / 3, top = 22, h = d->height * z + top * 2, pw = d->pw * z;
    float over = MAX(0, pw + 40 - (r.w - 12));
    if (u->wheel_x && inside(r, u->mx, u->my)) sx += u->wheel_x * 50;
    sx = clampf(sx, 0, over);
    fill(u->c, r, T.dark ? mix(T.bg, RGB(0), 0.25f) : mix(T.bg, RGB(0x1B2436), 0.09f));
    u64 id = ptr_id(u, d);
    if (O->take_focus && u->layer >= u->top_layer) {
        u->focus = id;
        O->take_focus = false;
    }
    bool foc = text_focus(u, id);
    if (ui_hit(u, id, R(r.x, r.y, r.w - 12, r.h)) & H_PRESS) {
        u->focus = id;
        foc = true;
    }
    sc.h = h;
    struct rect c = scroll_begin(u, r, &sc);
    float x = r.x + (over > 0 ? 20 - sx : (r.w - 12 - pw) / 2), y = c.y + top;
    if (u->rpressed && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
        struct rpos q = rd_hit(d, (u->mx - x) / z, (u->my - y) / z), f = d->a, t = d->c;
        if (f.p > t.p || (f.p == t.p && f.i > t.i)) {
            f = d->c;
            t = d->a;
        }
        if (q.p < f.p || q.p > t.p || (q.p == f.p && q.i < f.i) || (q.p == t.p && q.i > t.i)) rd_select(d, q, q);
        d->reveal = false;
        u->focus = id;
        menu_open(u, "page");
    }
    u32 rev = d->rev;
    bool was = d->reveal;
    if (rd_view(u, R(r.x, r.y, r.w - 12, r.h), d, x, y, z, foc) || d->rev != rev) {
        O->changed_at = u->t;
        ui_wake(u, 0.5);
    }
    if (d->height * z + top * 2 != sc.h) {
        sc.h = d->height * z + top * 2;
        u->again = true;
    }
    (void)was;
    if (d->reveal) {
        struct rect k = rd_caret(d);
        float ky = k.y * z + top, kh = k.h * z;
        d->reveal = false;
        if (ky < sc.to + 12) sc.to = MAX(0, ky - 40);
        else if (ky + kh > sc.to + r.h - 12) sc.to = ky + kh - r.h + 50;
        else ky = -1;
        float kx = k.x * z + 20;
        if (over > 0) {
            if (kx - sx < 20) sx = MAX(0, kx - 60);
            else if (kx - sx > r.w - 60) sx = MIN(over, kx - r.w + 120);
        }
        if (ky >= 0) u->again = true;
    }
    float step = d->ph + d->gap;
    for (int g = 0; g < d->npages; g++) {
        struct rect p = R(x, y + g * step * z, pw, d->ph * z);
        if (p.y > r.y + r.h || p.y + p.h < r.y) continue;
        shadow(u->c, p, 1, 10, 2, 0x38000000);
        fill(u->c, p, RGB(0xFFFFFF));
        doc_band(u->c, d, g, p.x, p.y, z);
        struct box b = clip_to(u->c, p);
        float from = MAX(g * step, (r.y - y) / z), to = MIN(g * step + d->ph, (r.y + r.h - y) / z);
        rd_draw(u->c, d, x, y, z, from, to, true);
        u->c->clip = b;
    }
    if (foc && !rd_some(d) && u->state & 1) {
        double t = u->t - d->blink;
        if (fmod(t, 1.06) < 0.53 || headless) {
            struct rect k = rd_caret(d);
            fill(u->c, R(x + k.x * z - 0.5f, y + k.y * z, MAX(1.5f, z), k.h * z),
                d->type.col && d->typing ? d->type.col : RGB(0x14171F));
        }
        ui_wake(u, 0.53 - fmod(t, 0.53) + 0.01);
    }
    scroll_end(u, r, &sc, h);
    static const int W[] = { CLIP_CUT, CLIP_COPY, CLIP_PASTE, CLIP_PASTE_PLAIN };
    bool tb = d->p[d->c.p]->a.tbl;
    static char it[900];
    const char *l = rd_link_at(d, d->c);
    snprintf(it, sizeof(it),
        "cut:%sCut\tCtrl+X|copy:%sCopy\tCtrl+C|paste:Paste\tCtrl+V|Paste without look\tCtrl+Shift+V|-|link:%s\tCtrl+K|eraser:Clear the look|wand:Style like this paragraph%s%s%s",
        rd_some(d) ? "" : "!", rd_some(d) ? "" : "!", l ? "Change the link…" : "Link…",
        l ? "|external:Open the link" : "", tb ? "|-|" : "", tb ? TABLE_MENU : "");
    int m = menu(u, "page", it);
    if (m >= 0) {
        O->take_focus = true;
        if (m < 4) rd_clip(d, W[m]);
        else if (m == 5) do_it(u, X_LINK);
        else if (m == 6) do_it(u, X_CLEAR);
        else if (m == 7) do_it(u, X_STYLE);
        else if (m == 8 && l) launch(sfmt("browser %s", shell_quote(l)));
        else table_menu(m - (l ? 10 : 9));
    }
}

static void status(struct ui *u, struct rect b) {
    fill(u->c, b, T.side);
    fill(u->c, R(b.x, b.y, b.w, 1), T.line);
    b = inset2(b, 12, 0);
    static u32 rev;
    static struct rpos a, c;
    static int words, sel, letters, sletters;
    static struct rdoc *of;
    if (of != d || rev != d->rev || memcmp(&a, &d->a, sizeof(a)) || memcmp(&c, &d->c, sizeof(c))) {
        if (of != d || rev != d->rev) words = rd_words(d, false, &letters);
        sel = rd_some(d) ? rd_words(d, true, &sletters) : 0;
        of = d;
        rev = d->rev;
        a = d->a;
        c = d->c;
    }
    struct rect z = cut_right(&b, 212);
    if (icon_button(u, center(cut_left(&z, 24), 22, 22), "minus", "Smaller (Ctrl+−)", 0))
        do_it(u, X_ZOUT), set_zoom(zoom / 1.15f, R(0, 0, 0, 400));
    struct rect s = cut_left(&z, 110);
    float v = zoom;
    if (slider(u, center(s, 100, 18), &v, 0.4f, 2.5f)) set_zoom(v, R(0, 0, 0, 400));
    if (icon_button(u, center(cut_left(&z, 24), 22, 22), "plus", "Larger (Ctrl++)", 0))
        set_zoom(zoom * 1.15f, R(0, 0, 0, 400));
    if (button(u, center(z, 50, 22), sfmt("%.0f%%", zoom * 100), B_GHOST | B_SMALL)) fit = true;
    tooltip(u, z, "Fit into the window");
    struct rect k = rd_caret(d);
    text_in(u->c, b, A_LEFT, F_REG, T.fs - 1.5f,
        sel ? sfmt("Page %d of %d   ·   %d of %d words   ·   %d characters selected", rd_page_of(d, k.y) + 1, d->npages,
                  sel, words, sletters)
            : sfmt("Page %d of %d   ·   %d word%s   ·   %d characters", rd_page_of(d, k.y) + 1, d->npages, words,
                  words == 1 ? "" : "s", letters),
        T.dim);
}

static void setup_dialog(struct ui *u) {
    static char m[4][12], h[2][3][90], title[200], author[100];
    static int paper, wide, skip;
    static bool was;
    static const struct {
        const char *n;
        float w, h;
    } P_[] = { { "A4", 595.3f, 841.9f }, { "A5", 419.5f, 595.3f }, { "A3", 841.9f, 1190.6f }, { "Letter", 612, 792 },
        { "Legal", 612, 1008 } };
    float *M[4] = { &d->mt, &d->mb, &d->ml, &d->mr };
    if (!was) {
        was = true;
        for (int i = 0; i < 4; i++) snprintf(m[i], sizeof(m[i]), "%.1f", *M[i] / 28.3465f);
        wide = d->pw > d->ph;
        float a = MIN(d->pw, d->ph), b = MAX(d->pw, d->ph);
        paper = 5;
        for (int i = 0; i < 5; i++)
            if (fabsf(P_[i].w - a) < 3 && fabsf(P_[i].h - b) < 3) paper = i;
        skip = d->skip_first;
        snprintf(title, sizeof(title), "%s", d->title);
        snprintf(author, sizeof(author), "%s", d->author);
        for (int k = 0; k < 2; k++) {
            const char *s = k ? d->foot : d->head;
            for (int i = 0; i < 3; i++) {
                int n = strcspn(s, i < 2 ? "|" : "");
                snprintf(h[k][i], sizeof(h[k][i]), "%.*s", n, s);
                s += n;
                if (*s == '|') s++;
            }
        }
    }
    struct rect q = modal(u, 540, 452, "Page setup"), l = cut_top(&q, 32);
    text_in(u->c, cut_left(&l, 90), 0, F_REG, T.fs, "Paper", T.text);
    dropdown(u, cut_left(&l, 170), paper == 5 ? "A4|A5|A3|Letter|Legal|Special size" : "A4|A5|A3|Letter|Legal", &paper);
    cut_left(&l, 14);
    segmented(u, l, "Upright|Sideways", &wide);
    cut_top(&q, 12);
    static const char *const N[] = { "Top", "Bottom", "Left", "Right" };
    l = cut_top(&q, 52);
    struct rect lab = cut_left(&l, 90);
    text_in(u->c, R(lab.x, lab.y + 20, lab.w, 32), 0, F_REG, T.fs, "Margins, cm", T.text);
    float w = (l.w - 30) / 4;
    for (int i = 0; i < 4; i++) {
        struct rect k = cut_left(&l, w);
        cut_left(&l, 10);
        text_in(u->c, cut_top(&k, 18), 0, F_REG, T.fs - 1.5f, N[i], T.dim);
        textbox(u, R(k.x, k.y + 2, k.w, 32), m[i], sizeof(m[i]), "2.5", E_NUMBER);
    }
    cut_top(&q, 14);
    for (int k = 0; k < 2; k++) {
        l = cut_top(&q, 32);
        text_in(u->c, cut_left(&l, 90), 0, F_REG, T.fs, k ? "Footer" : "Header", T.text);
        w = (l.w - 16) / 3;
        for (int i = 0; i < 3; i++) {
            textbox(u, cut_left(&l, w), h[k][i], sizeof(h[k][i]), i == 0 ? "Left" : i == 1 ? "Middle" : "Right", 0);
            cut_left(&l, 8);
        }
        cut_top(&q, 6);
    }
    l = cut_top(&q, 24);
    cut_left(&l, 90);
    text_in(u->c, l, 0, F_REG, T.fs - 1.5f, "{page} and {pages} for numbers, {title}, {date}", T.dim);
    l = cut_top(&q, 30);
    cut_left(&l, 90);
    checkbox(u, l, "Not on the first page", &skip);
    cut_top(&q, 10);
    l = cut_top(&q, 32);
    text_in(u->c, cut_left(&l, 90), 0, F_REG, T.fs, "Title", T.text);
    textbox(u, l, title, sizeof(title), "For the header and the PDF", 0);
    cut_top(&q, 6);
    l = cut_top(&q, 32);
    text_in(u->c, cut_left(&l, 90), 0, F_REG, T.fs, "Author", T.text);
    textbox(u, l, author, sizeof(author), "Your name", 0);
    struct rect b = cut_bottom(&q, 34);
    bool ok = button(u, cut_right(&b, 90), "Apply", B_PRIMARY) || ui_accept(u);
    cut_right(&b, 10);
    bool no = button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (ok) {
        if (paper < 5) {
            d->pw = wide ? P_[paper].h : P_[paper].w;
            d->ph = wide ? P_[paper].w : P_[paper].h;
        } else if (wide != (d->pw > d->ph)) {
            float t = d->pw;
            d->pw = d->ph;
            d->ph = t;
        }
        for (int i = 0; i < 4; i++) {
            for (char *c = m[i]; *c; c++)
                if (*c == ',') *c = '.';
            float v = atof(m[i]) * 28.3465f, max = (i < 2 ? d->ph : d->pw) * 0.42f;
            *M[i] = clampf(v, 0, max);
        }
        d->skip_first = skip;
        snprintf(d->title, sizeof(d->title), "%s", title);
        snprintf(d->author, sizeof(d->author), "%s", author);
        for (int k = 0; k < 2; k++) {
            char *o = k ? d->foot : d->head;
            bool any = *h[k][0] || *h[k][1] || *h[k][2];
            for (int i = 0; i < 3; i++)
                for (char *c = h[k][i]; *c; c++)
                    if (*c == '|') *c = '/';
            snprintf(o, sizeof(d->foot), "%s%s%s%s%s", h[k][0], any ? "|" : "", h[k][1], any ? "|" : "", h[k][2]);
        }
        d->stale = true;
        d->rev++;
        d->saved = -2;
    }
    if (ok || no) {
        setup = was = false;
        O->take_focus = true;
        u->again = true;
    }
}

static void dialogs(struct ui *u) {
    int rows, cols;
    if (grid_open && table_grid(u, grid_at, &grid_open, &rows, &cols)) {
        rd_insert_table(d, rows, cols);
        O->take_focus = true;
    }
    if (setup) setup_dialog(u);
    if (link_open) {
        int r = ask_text(u, "Link", "https://example.com", link_buf, sizeof(link_buf), "Use");
        if (r) {
            link_open = false;
            O->take_focus = true;
            if (r == 1) {
                char *l = link_buf;
                bool none = !*l || !strcmp(l, "https://");
                if (!none && !strstr(l, ":") && strchr(l, '.')) {
                    memmove(l + 8, l, strlen(l) + 1);
                    memcpy(l, "https://", 8);
                }
                int k = none ? 0 : rd_link(d, l);
                if (!rd_some(d) && rd_link_at(d, d->c)) {
                    struct para *p = d->p[d->c.p];
                    int at = 0;
                    for (int i = 0; i < p->nr; i++) {
                        if (p->r[i].a.link && d->c.i >= at && d->c.i <= at + p->r[i].n) {
                            rd_select(d, (struct rpos){ d->c.p, at }, (struct rpos){ d->c.p, at + p->r[i].n });
                            break;
                        }
                        at += p->r[i].n;
                    }
                }
                if (rd_some(d)) rd_chars(d, RC_LINK, (struct cattr){ .link = k });
                else if (k) {
                    rd_group(d);
                    int at = d->c.i;
                    rd_insert(d, l, -1);
                    rd_select(d, (struct rpos){ d->c.p, at }, d->c);
                    rd_chars(d, RC_LINK, (struct cattr){ .link = k });
                    rd_select(d, d->c, d->c);
                }
            }
        }
    }
}

// ---- the window ---------------------------------------------------------------------------------
static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 42, &b);
    bool modal_on = of_blocked() || setup || link_open;
    int o = of_bar(u, &b, d->at > 0, d->at < d->nu);
    static const int OB[] = { 0, 0, X_SAVE, X_UNDO, X_REDO, X_PDF };
    if (o == OF_MENU) menu_open(u, "file");
    else if (o) do_it(u, OB[o]);
    static const int FM[] = { X_NEW, X_OPEN, X_HOME, 0, X_SAVE, X_SAVEAS, X_PDF, 0, X_SETUP, X_FIND, X_OUTLINE, 0,
        X_LINK, X_RULE, X_DATE, X_BREAK, 0, X_STYLE, X_CLEAR, X_FULL };
    int m = menu(u, "file",
        O->start
            ? "file-plus:New document\tCtrl+N|folder-open:Open…\tCtrl+O"
            : "file-plus:New document\tCtrl+N|folder-open:Open…\tCtrl+O|home:Start page|-|save:Save\tCtrl+S|Save as…\tCtrl+Shift+S|download:Export as PDF…\tCtrl+P|-|file-text:Page setup…|search:Find and replace\tCtrl+F|sidebar:Outline|-|link:Insert a link…\tCtrl+K|minus:Insert a line|calendar:Insert the date|page-break:Insert a page break\tCtrl+Enter|-|wand:Style like this paragraph|eraser:Clear the look|fullscreen:Full screen\tF11");
    if (m >= 0 && m < LEN(FM)) do_it(u, FM[m]);
    if (O->start) of_start(u, r);
    else {
        toolbar(u, cut_top(&r, 40));
        if (finding) find_bar(u, &r);
        of_warn(u, &r);
        status(u, cut_bottom(&r, 26));
        if (side) {
            float w = splitter(u, r, &side_w, 140, MAX(150, r.w * 0.5f), true);
            struct rect s = cut_left(&r, w);
            outline(u, R(s.x, s.y, s.w - 1, s.h));
        }
        if (finding && O->take_focus) O->take_focus = false;
        pages(u, r);
        of_keep(u);
    }
    if (u->key && !u->key_used && !u->pop.id && !modal_on && !grid_open) {
        static const struct {
            int m, k, x;
        } K[] = { { M_CTRL, 'N', X_NEW }, { M_CTRL, 'O', X_OPEN }, { M_CTRL, 'S', X_SAVE },
            { M_CTRL | M_SHIFT, 'S', X_SAVEAS }, { M_CTRL, 'P', X_PDF }, { M_CTRL, 'F', X_FIND },
            { M_CTRL, 'H', X_REPLACE }, { M_CTRL, 'K', X_LINK }, { 0, KEY_F11, X_FULL } };
        for (int i = 0; i < LEN(K); i++)
            if (ui_key(u, K[i].m, K[i].k)) {
                do_it(u, K[i].x);
                break;
            }
        if (!O->start) {
            if (ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL, '=') || ui_key(u, M_CTRL | M_SHIFT, '+')) {
                set_zoom(zoom * 1.15f, r);
                u->again = true;
            }
            if (ui_key(u, M_CTRL, '-')) {
                set_zoom(zoom / 1.15f, r);
                u->again = true;
            }
            if (ui_key(u, 0, KEY_F3)) {
                search(1);
                u->again = true;
            }
            if (ui_key(u, M_SHIFT, KEY_F3)) {
                search(-1);
                u->again = true;
            }
        }
    }
    color_frame(u);
    dialogs(u);
    of_end(u);
}

int app_writer(int c, char **v) {
    rd_paste_pic = insert_pic;
    prefs_load();
    d = rd_new();
    rd_ready(d);
    return of_main(&of, c, v, frame);
}
