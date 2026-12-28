// SPDX-License-Identifier: GPL-3.0-or-later
// Writer: text documents on pages. Reads docx, odt, rtf, html, md and txt; writes docx, pdf, html, md and txt.
#include "office.h"

static struct rdoc *d;
static float zoom = 1, side_w = 220, sx;
static struct scroll sc, out_sc;
static bool side, finding, cased, setup, grid_open, link_open, fit = true, signs_open, para_open, count_open;
static int tab;  // of the ribbon
// the look that "Copy the look" has taken: 1 for one place, 2 until Esc
static int brush;
static struct cattr brush_c;
static struct pattr brush_p;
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
    X_CLEAR,
    X_BRUSH,
    X_CONTENTS,
    X_CAPTION,
    X_PARA,
    X_COUNT,
    X_LOOKUP,
    X_ALL,
    X_TIME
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
    doc_band(u->c, p[i], 0, k.x, k.y, z, 0);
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
    .reads = "docx docm dotx odt ott rtf doc dot epub html htm md markdown txt",
    .writes = "docx odt rtf epub html htm md markdown txt text",
    .kinds =
        "docx Word document|odt OpenDocument text|rtf Rich text|epub E-book|pdf PDF document|html Web page|md Markdown|txt Plain text",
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

// ---- contents, captions, the copied look --------------------------------------------------------
#define TOC_MARK "Contents"

static bool toc_line(const struct para *p) {  // an entry: "text<tab>number" with the dotted right stop
    return p->a.tab[0] && TAB_HOW(p->a.tab[0]) == TS_RIGHT && TAB_LEAD(p->a.tab[0]) && strchr(p->s, '\t');
}

static int toc_at(int *end) {  // first line of the list of contents, -1 = none
    for (int i = 0; i < d->np; i++) {
        if (!toc_line(d->p[i])) continue;
        int z = i;
        while (z + 1 < d->np && toc_line(d->p[z + 1])) z++;
        if (z > i || (i && !strcmp(d->p[i - 1]->s, TOC_MARK))) {
            *end = z;
            return i;
        }
    }
    return -1;
}

static void contents(void) {
    rd_layout(d);
    int end = -1, at = toc_at(&end), n = 0;
    for (int i = 0; i < d->np; i++) n += d->st[d->p[i]->a.style].outline > 0 && d->p[i]->n && !d->p[i]->a.tbl;
    if (!n) {
        say("There are no headings yet. Give the titles of your parts the style “Heading 1” or “Heading 2”.", true);
        return;
    }
    if (at < 0 && d->p[d->c.p]->a.tbl) {
        say("Put the cursor outside of the table.", true);
        return;
    }
    // twice: the list itself moves the headings to later pages
    for (int turn = 0; turn < 2; turn++) {
        rd_layout(d);
        struct str o = { 0 };
        u8 lev[2000];
        int k = 0;
        for (int i = 0; i < d->np && k < LEN(lev); i++) {
            struct para *p = d->p[i];
            int l = d->st[p->a.style].outline;
            if (!l || !p->n || p->a.tbl) continue;
            if (k) put(&o, "\n", 1);
            if (*p->mark) putf(&o, "%s ", p->mark);
            for (const char *s = p->s; *s; s++) put(&o, *s == '\v' || *s == '\t' ? " " : s, 1);
            putf(&o, "\t%d", rd_page_of(d, p->l ? p->l[0].y : p->y) + 1);
            lev[k++] = l;
        }
        put(&o, "", 1);
        if (!turn) rd_group(d);
        if (at >= 0) {
            rd_select(d, (struct rpos){ at, 0 }, (struct rpos){ end, d->p[end]->n });
            rd_insert(d, o.b, -1);
        } else {
            if (d->p[d->c.p]->n) {
                rd_select(d, (struct rpos){ d->c.p, 0 }, (struct rpos){ d->c.p, 0 });
                rd_insert(d, "\n", 1);
                rd_select(d, (struct rpos){ d->c.p - 1, 0 }, (struct rpos){ d->c.p - 1, 0 });
            }
            int h = d->c.p;
            rd_insert(d, TOC_MARK "\n", -1);
            at = d->c.p;
            rd_insert(d, o.b, -1);
            struct rpos z = d->c;
            rd_select(d, (struct rpos){ h, 0 }, (struct rpos){ h, d->p[h]->n });
            rd_paras(d, RP_STYLE, (struct pattr){ .style = S_NORMAL });
            rd_chars(d, RC_BOLD | RC_SIZE, (struct cattr){ .fl = C_BOLD, .size = 32 });
            d->c = z;
        }
        end = at + k - 1;
        float wide = d->pw - d->ml - d->mr;
        for (int i = 0; i < k; i++) {
            rd_select(d, (struct rpos){ at + i, 0 }, (struct rpos){ at + i, d->p[at + i]->n });
            struct pattr a = { .style = S_NORMAL, .left = (lev[i] - 1) * 18.0f, .after = 3 };
            a.tab[0] = (int)(wide * 2 + 0.5f) | TS_RIGHT << 12 | 1 << 14;
            rd_paras(d, RP_STYLE, a);
            rd_paras(d, RP_LEFT | RP_AFTER | RP_TABS, a);
        }
        rd_select(d, (struct rpos){ end, d->p[end]->n }, (struct rpos){ end, d->p[end]->n });
        free(o.b);
    }
    say(sfmt("Contents: %d headings", n), false);
}

static void caption_here(void) {
    int n = 1;
    for (int i = 0; i < d->np; i++)
        if (i < d->c.p && d->p[i]->a.style == S_CAPTION && !strncmp(d->p[i]->s, "Figure ", 7)) n++;
    rd_group(d);
    if (d->p[d->c.p]->n || d->p[d->c.p]->a.tbl) {
        if (d->p[d->c.p]->a.tbl) {
            say("Put the cursor below the table or picture.", true);
            return;
        }
        rd_select(d, (struct rpos){ d->c.p, d->p[d->c.p]->n }, (struct rpos){ d->c.p, d->p[d->c.p]->n });
        rd_insert(d, "\n", 1);
    }
    rd_paras(d, RP_STYLE, (struct pattr){ .style = S_CAPTION });
    rd_insert(d, sfmt("Figure %d: ", n), -1);
}

static void brush_take(bool stay) {
    brush = stay ? 2 : 1;
    brush_c = rd_look(d);
    brush_p = d->p[d->c.p]->a;
    say(stay ? "Select texts, one after the other. Esc ends it." : "Now select the text that shall look the same.",
        false);
}

static void brush_use(void) {
    int last = brush;
    rd_group(d);
    brush_c.pic = 0;
    rd_chars(d, RC_BOLD | RC_ITALIC | RC_UNDER | RC_STRIKE | RC_SUPER | RC_SUB | RC_FONT | RC_SIZE | RC_COLOR | RC_HI,
        brush_c);
    if (d->a.p != d->c.p || abs(d->a.i - d->c.i) == d->p[d->c.p]->n)
        rd_paras(d, RP_ALIGN | RP_LINE | RP_BEFORE | RP_AFTER | RP_SHADE, brush_p);
    if (last == 1) brush = 0;
}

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
    case X_PIC:
        of_pick(PICK_OTHER, "Insert a picture", "png jpg jpeg jfif gif bmp webp tif tiff ico svg wmf emf");
        break;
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
    case X_BRUSH:
        if (brush) brush = 0;
        else brush_take(false);
        O->take_focus = true;
        break;
    case X_CONTENTS:
        contents();
        O->take_focus = true;
        break;
    case X_CAPTION:
        caption_here();
        O->take_focus = true;
        break;
    case X_PARA: para_open = true; break;
    case X_COUNT: count_open = true; break;
    case X_LOOKUP: {
        char *t = rd_some(d) ? rd_text(d, true) : NULL, w[80] = "";
        if (t) snprintf(w, sizeof(w), "%.*s", (int)strcspn(t, "\n\t"), t);
        free(t);
        if (!*w) {  // the word at the cursor
            const char *s = d->p[d->c.p]->s;
            int a = d->c.i, z = a;
            while (a > 0 && (isalpha((u8)s[a - 1]) || (u8)s[a - 1] >= 0x80)) a--;
            while (isalpha((u8)s[z]) || (u8)s[z] >= 0x80) z++;
            snprintf(w, sizeof(w), "%.*s", MIN(z - a, 79), s + a);
        }
        if (*w) launch(sfmt("dictionary %s", shell_quote(w)));
        else say("Put the cursor into a word first.", false);
        break;
    }
    case X_ALL:
        rd_select(d, (struct rpos){ 0, 0 }, (struct rpos){ d->np - 1, d->p[d->np - 1]->n });
        O->take_focus = true;
        break;
    case X_TIME:
        strftime(day, sizeof(day), "%H:%M", &m);
        rd_group(d);
        rd_insert(d, day, -1);
        O->take_focus = true;
        break;
    }
}

static const char *TABLE_MENU =
    "Row above|Row below|Column to the left|Column to the right|-|Join or split cells|Header row on or off|Lines on or off|Fit columns to the text|-|align-top:Text at the top|align-middle:Text in the middle|align-bottom:Text at the bottom|-|align-left:Table at the left|align-center:Table in the middle|align-right:Table at the right|-|trash:Delete row|trash:Delete column|trash:Delete table";

static void table_menu(int m) {
    static const int W[] = { RT_ROW_ABOVE, RT_ROW_BELOW, RT_COL_LEFT, RT_COL_RIGHT, -1, RT_JOIN, RT_HEAD, RT_LINES,
        RT_FIT, -1, RT_TOP, RT_MIDDLE, RT_BOTTOM, -1, RT_LEFT, RT_CENTER, RT_RIGHT, -1, RT_DEL_ROW, RT_DEL_COL,
        RT_DEL };
    if (m >= 0 && m < LEN(W) && W[m] >= 0) {
        rd_table_do(d, W[m], 0);
        O->take_focus = true;
    }
}

// ---- parts of the window ------------------------------------------------------------------------
static void set_page(float w, float h) {
    d->pw = w;
    d->ph = h;
    d->stale = true;
    d->rev++;
    d->saved = -2;
    O->take_focus = true;
}

static void set_margins(float tb, float lr) {
    d->mt = d->mb = tb * 28.3465f;
    d->ml = d->mr = lr * 28.3465f;
    set_page(d->pw, d->ph);
}

// the styles, each in its own look
static void style_gallery(struct ribbon *b, const struct pattr *p) {
    struct ui *u = b->u;
    static const u8 S[] = { S_NORMAL, S_TITLE, S_SUBTITLE, S_H1, S_H2, S_H3, S_QUOTE, S_CODE };
    for (int i = 0; i < LEN(S); i++) {
        const struct rstyle *s = &d->st[S[i]];
        struct rect q = rb_space(b, 74), k = R(q.x, q.y + 1, q.w - 2, 54);
        bool on = p->style == S[i];
        NOTE("button\t%s", s->name);
        int h = ui_hit(u, ui_id(u, s->name, 0, 0), k);
        round_fill(u->c, k, 5, RGB(0xFFFFFF));
        round_line(u->c, k, 5, on ? 2 : 1, on || h & H_HOVER ? T.accent : T.line);
        struct box old = clip_to(u->c, inset(k, 2));
        float z = clampf(s->c.size / 2.0f, 9, 19);
        int f = rd_face(d, &s->c);
        const char *w = S[i] == S_CODE ? "x = 1" : "AaBb";
        text_in(u->c, R(k.x, k.y + 2, k.w, 34), A_CENTER, f, z, w, s->c.col ? s->c.col : RGB(0x14171F));
        text_in(u->c, R(k.x + 2, k.y + 36, k.w - 4, 15), A_CENTER, F_REG, T.fs - 3, s->name, RGB(0x59647C));
        u->c->clip = old;
        if (h & H_CLICK) {
            rd_paras(d, RP_STYLE, (struct pattr){ .style = S[i] });
            O->take_focus = true;
        }
        tooltip(u, k,
            sfmt("Style “%s”%s", s->name,
                i == 0                             ? " (Ctrl+0)"
                    : S[i] >= S_H1 && S[i] <= S_H3 ? sfmt(" (Ctrl+%d)", S[i] - S_H1 + 1)
                                                   : ""));
    }
}

static void ribbon(struct ui *u, struct rect *r) {
    struct pattr p = d->p[d->c.p]->a;
    bool tb = p.tbl;
    enum { HOME, INSERT, LAYOUT, REFS, REVIEW, VIEW, TABLE };
    static bool was_tb;
    if (!tb && tab == TABLE) tab = HOME;
    if (tb && !was_tb && tab == INSERT) tab = TABLE;  // a table was just made
    was_tb = tb;
    struct ribbon b;
    if (!rb_begin(&b, u, r,
            tb ? "Home|Insert|Layout|References|Review|View|*Table" : "Home|Insert|Layout|References|Review|View",
            &tab))
        return;
    color c;
    int m;
    switch (tab) {
    case HOME:
        if (rb_big(&b, "paste", "Paste", "Paste (Ctrl+V)", 0)) rd_clip(d, CLIP_PASTE), O->take_focus = true;
        m = rb_lines(&b, 124,
            rd_some(d)  ? brush ? "cut:Cut|copy:Copy|brush:*Copy the look" : "cut:Cut|copy:Copy|brush:Copy the look"
                : brush ? "cut:!Cut|copy:!Copy|brush:*Copy the look"
                        : "cut:!Cut|copy:!Copy|brush:Copy the look");
        if (m == 0 || m == 1) rd_clip(d, m ? CLIP_COPY : CLIP_CUT), O->take_focus = true;
        if (m == 2) do_it(u, X_BRUSH);
        rb_name(&b, "Clipboard");
        if (rb_font(&b, d)) O->take_focus = true;
        if (rb_para(&b, d, true)) O->take_focus = true;
        style_gallery(&b, &p);
        {
            static char st[2600];
            int n = 0;
            *st = 0;
            for (int i = 0; i < d->nst; i++)
                n += snprintf(st + n, sizeof(st) - n, "%s%.40s", i ? "|" : "", d->st[i].name);
            static int s;
            s = p.style;
            struct rect q = rb_space(&b, 126);
            if (dropdown(u, center(cut_top(&q, 29), 122, 27), st, &s)) {
                rd_paras(d, RP_STYLE, (struct pattr){ .style = s });
                O->take_focus = true;
            }
            struct rect k = center(q, 122, 25);
            if (button(u, k, "wand|Change style", B_SMALL | B_GHOST)) do_it(u, X_STYLE);
            tooltip(u, k, "The style of this paragraph becomes what the paragraph looks like");
        }
        rb_name(&b, "Styles");
        m = rb_lines(&b, 104,
            finding ? "search:*Find|replace:Replace|check:Select all" : "search:Find|replace:Replace|check:Select all");
        if (m == 0 && finding) finding = false, O->take_focus = true;
        else if (m == 0 || m == 1) do_it(u, X_FIND);
        else if (m == 2) do_it(u, X_ALL);
        rb_name(&b, "Edit");
        break;
    case INSERT:
        if (rb_big(&b, "page-break", "Page\nbreak", "The text goes on on a new page (Ctrl+Enter)", tb ? B_OFF : 0))
            do_it(u, X_BREAK);
        rb_name(&b, "Pages");
        {
            float x = b.x;
            if (rb_big(&b, "table", "Table", "Rows and columns", tb ? B_OFF : grid_open ? B_ON : 0)) {
                grid_open = true;
                grid_at = R(x + 4, b.in.y, 50, 62);
                u->again = true;
            }
        }
        rb_name(&b, "Tables");
        if (rb_big(&b, "image", "Picture", "Insert a picture from a file", 0)) do_it(u, X_PIC);
        if (rb_big(&b, "minus", "Line", "A line across the page", tb ? B_OFF : 0)) do_it(u, X_RULE);
        rb_name(&b, "Pictures");
        if (rb_big(&b, "link", "Link", "To a web page or a mail address (Ctrl+K)", 0)) do_it(u, X_LINK);
        rb_name(&b, "Links");
        if (rb_big(&b, "layout", "Header\nand footer", "Texts at the top and bottom of every page", 0))
            do_it(u, X_SETUP);
        rb_name(&b, "Every page");
        {
            float x = b.x;
            if (rb_big(&b, "hash", "Sign", "Letters and signs that no key has", signs_open ? B_ON : 0)) {
                signs_open = true;
                grid_at = R(x + 4, b.in.y, 50, 62);
                u->again = true;
            }
        }
        if (rb_big(&b, "calendar", "Date", "Today", 0)) do_it(u, X_DATE);
        if (rb_big(&b, "clock", "Time", "Now", 0)) do_it(u, X_TIME);
        rb_name(&b, "Text");
        break;
    case LAYOUT: {
        if (rb_big(&b, "maximize", "Margins", "The empty space around the text", 0)) menu_open(u, "margins");
        m = menu(u, "margins", "Normal: 2.5 cm|Narrow: 1.3 cm|Medium: 2 and 1.9 cm|Wide: 2.5 and 5 cm|-|Own margins…");
        if (m == 0) set_margins(2.5f, 2.5f);
        else if (m == 1) set_margins(1.27f, 1.27f);
        else if (m == 2) set_margins(2.54f, 1.91f);
        else if (m == 3) set_margins(2.54f, 5.08f);
        else if (m == 5) do_it(u, X_SETUP);
        bool wide = d->pw > d->ph;
        if (rb_big(&b, wide ? "display" : "phone", wide ? "Sideways" : "Upright", "Turn the paper", 0))
            set_page(d->ph, d->pw);
        if (rb_big(&b, "file", "Paper", "Size of the paper", 0)) menu_open(u, "paper");
        static const float PP[][2] = { { 595.3f, 841.9f }, { 419.5f, 595.3f }, { 841.9f, 1190.6f }, { 612, 792 },
            { 612, 1008 } };
        static char it[200];
        int now = -1;
        for (int i = 0; i < 5; i++)
            if (fabsf(PP[i][0] - MIN(d->pw, d->ph)) < 3 && fabsf(PP[i][1] - MAX(d->pw, d->ph)) < 3) now = i;
        snprintf(it, sizeof(it),
            "%sA4\t21 × 29.7 cm|%sA5\t14.8 × 21 cm|%sA3\t29.7 × 42 cm|%sLetter\t8.5 × 11 in|%sLegal\t8.5 × 14 in",
            now == 0 ? "*" : "", now == 1 ? "*" : "", now == 2 ? "*" : "", now == 3 ? "*" : "", now == 4 ? "*" : "");
        m = menu(u, "paper", it);
        if (m >= 0) set_page(PP[m][wide], PP[m][!wide]);
        if (rb_big(&b, "sliders", "Page\nsetup", "Paper, margins, header and footer", 0)) do_it(u, X_SETUP);
        rb_name(&b, "Page");
        struct rect q = rb_space(&b, 316), r1 = cut_top(&q, 29), r2 = q;
        static char f[4][12];
        const float V[4] = { p.left / 28.3465f, p.right / 28.3465f, p.before, p.after };
        static const char *const N[] = { "Left, cm", "Right, cm", "Before, pt", "After, pt" };
        for (int i = 0; i < 4; i++) {
            struct rect *row = i & 1 ? &r2 : &r1, k = cut_left(row, 158);
            text_in(u->c, cut_left(&k, 74), A_LEFT, F_REG, T.fs - 1, N[i], T.dim);
            if (u->focus != ptr_id(u, f[i])) snprintf(f[i], sizeof(f[i]), "%.4g", roundf(V[i] * 100) / 100);
            if (textbox(u, center(cut_left(&k, 72), 70, 25), f[i], sizeof(f[i]), "0", E_NUMBER) == 1) {
                char z[12];
                snprintf(z, sizeof(z), "%s", f[i]);
                for (char *s = z; *s; s++)
                    if (*s == ',') *s = '.';
                float v = clampf(atof(z), 0, i < 2 ? 14 : 200);
                struct pattr a = { .left = v * 28.3465f, .right = v * 28.3465f, .before = v, .after = v };
                rd_paras(d, (int[]){ RP_LEFT, RP_RIGHT, RP_BEFORE, RP_AFTER }[i], a);
            }
        }
        if (rb_big(&b, "indent", "More…", "Indents, spacing, tab stops, lines around the paragraph", 0))
            do_it(u, X_PARA);
        rb_name(&b, "Paragraph");
        break;
    }
    case REFS: {
        int end;
        bool have = toc_at(&end) >= 0;
        if (rb_big(&b, "list-number", have ? "Update\ncontents" : "Contents", "A list of the headings with their pages",
                0))
            do_it(u, X_CONTENTS);
        if (rb_big(&b, "sidebar", "Outline", "The headings beside the text", side ? B_ON : 0)) do_it(u, X_OUTLINE);
        rb_name(&b, "Contents");
        if (rb_big(&b, "tag", "Caption", "“Figure 1:” below a picture or table", 0)) do_it(u, X_CAPTION);
        rb_name(&b, "Captions");
        break;
    }
    case REVIEW:
        if (rb_big(&b, "hash", "Count\nwords", "Words, letters, pages, time to read", 0)) do_it(u, X_COUNT);
        rb_name(&b, "Text");
        if (rb_big(&b, "book", "Look up", "The word at the cursor in the dictionary", 0)) do_it(u, X_LOOKUP);
        rb_name(&b, "Words");
        if (rb_big(&b, "search", "Find", "Find (Ctrl+F)", finding ? B_ON : 0)) do_it(u, X_FIND);
        rb_name(&b, "Find");
        break;
    case VIEW:
        if (rb_big(&b, "zoom-in", "Larger", "Ctrl++", 0)) set_zoom(zoom * 1.15f, R(0, 0, 0, 400));
        if (rb_big(&b, "zoom-out", "Smaller", "Ctrl+−", 0)) set_zoom(zoom / 1.15f, R(0, 0, 0, 400));
        if (rb_big(&b, "file", "100 %", "As large as on paper", 0)) set_zoom(1, R(0, 0, 0, 400));
        if (rb_big(&b, "maximize", "Fit", "As wide as the window", fit ? B_ON : 0)) fit = true;
        rb_name(&b, "Size");
        if (rb_big(&b, "sidebar", "Outline", "The headings beside the text", side ? B_ON : 0)) do_it(u, X_OUTLINE);
        if (rb_big(&b, "fullscreen", "Full\nscreen", "F11", u->state & 4 ? B_ON : 0)) do_it(u, X_FULL);
        rb_name(&b, "Window");
        break;
    case TABLE:
        m = rb_lines(&b, 132, "arrow-up:Row above|arrow-down:Row below|trash:Delete the row");
        if (m >= 0) table_menu((int[]){ 0, 1, 17 }[m]);
        m = rb_lines(&b, 144, "arrow-left:Column to the left|arrow-right:Column to the right|trash:Delete the column");
        if (m >= 0) table_menu((int[]){ 2, 3, 18 }[m]);
        rb_name(&b, "Rows and columns");
        if (rb_big(&b, "merge", "Join or\nsplit", "Join the selected cells, or split a joined one", 0)) table_menu(5);
        if (rb_big(&b, "columns", "Fit to\nthe text", "Columns as wide as their text", 0)) table_menu(8);
        rb_name(&b, "Cells");
        if (rb_big(&b, "layout", "Header\nrow", "The first row comes again on every page", 0)) table_menu(6);
        if (rb_big(&b, "borders", "Lines", "Lines on or off", 0)) table_menu(7);
        {
            struct rect q = rb_space(&b, 34), k = cut_top(&q, 40);
            if (color_tool(u, &k, "bucket", "Colour of the cell", "cell", p.shade, "None", &c)) {
                rd_table_do(d, RT_SHADE, c);
                O->take_focus = true;
            }
        }
        rb_name(&b, "Look");
        m = rb_lines(&b, 92, "align-top:Top|align-middle:Middle|align-bottom:Bottom");
        if (m >= 0) table_menu(10 + m);
        rb_name(&b, "Text in the cell");
        m = rb_lines(&b, 116, "align-left:At the left|align-center:In the middle|align-right:At the right");
        if (m >= 0) table_menu(14 + m);
        if (rb_big(&b, "trash", "Delete\nthe table", NULL, 0)) table_menu(19);
        rb_name(&b, "Whole table");
        break;
    }
    rb_end(&b);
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
        snprintf(t, sizeof(t), "%s%s%s", p->mark, *p->mark ? "  " : "", p->s);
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
    if (brush && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
        u->cursor = CUR_CROSS;
        if (u->released && rd_some(d)) brush_use();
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
        doc_band(u->c, d, g, p.x, p.y, z, RGB(0x667085));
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
    static char m[4][12], h[2][3][90], h0[2][3][90], title[200], author[100];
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
            char own[200];
            if (d->band[k].np) rd_band_text(d, k, own), s = own;
            for (int i = 0; i < 3; i++) {
                int n = strcspn(s, i < 2 ? "|" : "");
                snprintf(h[k][i], sizeof(h[k][i]), "%.*s", n, s);
                s += n;
                if (*s == '|') s++;
            }
        }
        memcpy(h0, h, sizeof(h));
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
        bool rich = d->band[0].np || d->band[1].np || d->band[2].np || d->band[3].np, same = !memcmp(h0, h, sizeof(h));
        if (rich && !same) rd_band_drop(d);  // new words take the place of what another program made
        snprintf(d->title, sizeof(d->title), "%s", title);
        snprintf(d->author, sizeof(d->author), "%s", author);
        for (int k = 0; k < 2 && !(rich && same); k++) {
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

// everything about a paragraph
static void para_dialog(struct ui *u) {
    static char f[6][12], ts[RD_TABS][12];
    static int kind[RD_TABS], lead[RD_TABS], first, keep, line;
    static bool was;
    static const float LH[] = { 1, 1.15f, 1.3f, 1.5f, 2 };
    const struct pattr *p = &d->p[d->c.p]->a;
    if (!was) {
        was = true;
        snprintf(f[0], 12, "%.4g", p->left / 28.3465f);
        snprintf(f[1], 12, "%.4g", p->right / 28.3465f);
        first = p->first > 0.5f ? 1 : p->first < -0.5f ? 2 : 0;
        snprintf(f[2], 12, "%.4g", first ? fabsf(p->first) / 28.3465f : 1.25f);
        snprintf(f[3], 12, "%.4g", p->before);
        snprintf(f[4], 12, "%.4g", p->after);
        line = 5;
        for (int i = 0; i < 5; i++)
            if (!p->fix && fabsf(p->line - LH[i]) < 0.03f) line = i;
        snprintf(f[5], 12, "%.3g", p->line);
        keep = p->keep;
        for (int i = 0; i < RD_TABS; i++) {
            u16 v = p->tab[i];
            if (v) snprintf(ts[i], 12, "%.4g", TAB_AT(v) / 28.3465f);
            else *ts[i] = 0;
            kind[i] = v ? TAB_HOW(v) : 0;
            lead[i] = v && TAB_LEAD(v);
        }
    }
    struct rect q = modal(u, 560, 428, "Paragraph"), l;
    static const char *const A_[] = { "Left, cm", "Right, cm", "", "Before, pt", "After, pt" };
    for (int row = 0; row < 3; row++) {
        l = cut_top(&q, 32);
        cut_top(&q, 8);
        text_in(u->c, cut_left(&l, 90), 0, F_MED, T.fs,
            row == 0       ? "Indents"
                : row == 1 ? "First line"
                           : "Spacing",
            T.text);
        if (row == 1) {
            dropdown(u, cut_left(&l, 170), "Like the others|Further in|Further out", &first);
            cut_left(&l, 12);
            if (first) textbox(u, cut_left(&l, 70), f[2], 12, "1.25", E_NUMBER);
            if (first) text_in(u->c, inset2(l, 8, 0), 0, F_REG, T.fs - 1, "cm", T.dim);
            continue;
        }
        for (int k = 0; k < 2; k++) {
            int i = row ? 3 + k : k;
            text_in(u->c, cut_left(&l, 72), 0, F_REG, T.fs - 1, A_[i], T.dim);
            textbox(u, cut_left(&l, 70), f[i], 12, "0", E_NUMBER);
            cut_left(&l, 14);
        }
    }
    l = cut_top(&q, 32);
    text_in(u->c, cut_left(&l, 90), 0, F_MED, T.fs, "Lines", T.text);
    dropdown(u, cut_left(&l, 170), "Single|1.15|1.3|1.5|Double|Other", &line);
    cut_left(&l, 12);
    if (line == 5) textbox(u, cut_left(&l, 70), f[5], 12, "1.0", E_NUMBER);
    cut_top(&q, 10);
    l = cut_top(&q, 28);
    cut_left(&l, 90);
    checkbox(u, cut_left(&l, 220), "Keep with the next paragraph", &keep);
    cut_top(&q, 8);
    text_in(u->c, R(q.x, q.y, 90, 28), 0, F_MED, T.fs, "Tab stops", T.text);
    for (int i = 0; i < 3; i++) {
        l = cut_top(&q, 32);
        cut_left(&l, 90);
        textbox(u, cut_left(&l, 70), ts[i], 12, "cm", E_NUMBER);
        cut_left(&l, 8);
        dropdown(u, cut_left(&l, 130), "Left|Centre|Right|Decimal", &kind[i]);
        cut_left(&l, 12);
        checkbox(u, l, "Dots up to it", &lead[i]);
        cut_top(&q, 5);
    }
    struct rect bt = cut_bottom(&q, 34);
    bool ok = button(u, cut_right(&bt, 90), "Apply", B_PRIMARY) || ui_accept(u);
    cut_right(&bt, 10);
    bool no = button(u, cut_right(&bt, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (ok) {
        for (int i = 0; i < 6; i++)
            for (char *s = f[i]; *s; s++)
                if (*s == ',') *s = '.';
        struct pattr a = { 0 };
        a.left = clampf(atof(f[0]), 0, 15) * 28.3465f;
        a.right = clampf(atof(f[1]), 0, 12) * 28.3465f;
        a.first = first ? clampf(atof(f[2]), 0, 10) * (first == 1 ? 28.3465f : -28.3465f) : 0;
        a.before = clampf(atof(f[3]), 0, 300);
        a.after = clampf(atof(f[4]), 0, 300);
        a.line = line < 5 ? LH[line] : clampf(atof(f[5]), 0.5f, 6);
        a.keep = keep;
        int n = 0;
        for (int i = 0; i < 3; i++) {
            for (char *s = ts[i]; *s; s++)
                if (*s == ',') *s = '.';
            float at = atof(ts[i]) * 28.3465f;
            if (at >= 4 && at < 2000) a.tab[n++] = (int)(at * 2 + 0.5f) | kind[i] << 12 | (lead[i] ? 1 : 0) << 14;
        }
        for (int i = 3; i < RD_TABS && n < RD_TABS; i++)
            if (p->tab[i]) a.tab[n++] = p->tab[i];
        for (int i = 1; i < n; i++)
            for (int k = i; k > 0 && TAB_AT(a.tab[k - 1]) > TAB_AT(a.tab[k]); k--) {
                u16 v = a.tab[k];
                a.tab[k] = a.tab[k - 1], a.tab[k - 1] = v;
            }
        rd_group(d);
        rd_paras(d, RP_LEFT | RP_RIGHT | RP_FIRST | RP_BEFORE | RP_AFTER | RP_LINE | RP_KEEP | RP_TABS, a);
    }
    if (ok || no) {
        para_open = was = false;
        O->take_focus = true;
        u->again = true;
    }
}

static void count_dialog(struct ui *u) {
    int letters, words = rd_words(d, false, &letters), all = 0, paras = 0;
    for (int i = 0; i < d->np; i++) {
        paras += d->p[i]->n > 0;
        for (const char *s = d->p[i]->s; *s; s++) all += (*s & 0xC0) != 0x80;
    }
    struct rect q = modal(u, 380, 312, "Count words");
    static const char *const N[] = { "Pages", "Words", "Letters without spaces", "Letters with spaces", "Paragraphs",
        "Time to read", "Time to read aloud" };
    const int V[] = { d->npages, words, letters, all, paras, (words + 115) / 230, (words + 65) / 130 };
    for (int i = 0; i < 7; i++) {
        struct rect l = cut_top(&q, 28);
        text_in(u->c, l, A_LEFT, F_REG, T.fs, N[i], T.dim);
        text_in(u->c, l, A_RIGHT, F_MED, T.fs,
            i < 5      ? sfmt("%d", V[i])
                : V[i] ? sfmt("%d min", V[i])
                       : "less than a minute",
            T.text);
        fill(u->c, R(l.x, l.y + 27, l.w, 1), T.line);
    }
    struct rect bt = cut_bottom(&q, 34);
    bool ok = button(u, cut_right(&bt, 90), "Close", B_PRIMARY) || ui_accept(u) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (ok) {
        count_open = false;
        O->take_focus = true;
        u->again = true;
    }
}

static void dialogs(struct ui *u) {
    int rows, cols;
    if (signs_open) {
        const char *s = sign_grid(u, grid_at, &signs_open);
        if (s) {
            rd_insert(d, s, -1);
            O->take_focus = true;
        }
    }
    if (para_open) para_dialog(u);
    if (count_open) count_dialog(u);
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
    bool modal_on = of_blocked() || setup || link_open || para_open || count_open;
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
        if (brush && ui_key(u, 0, KEY_ESC)) brush = 0;
        ribbon(u, &r);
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
            { M_CTRL, 'H', X_REPLACE }, { M_CTRL, 'K', X_LINK }, { M_CTRL | M_SHIFT, 'C', X_BRUSH },
            { 0, KEY_F9, X_CONTENTS }, { 0, KEY_F7, X_LOOKUP }, { 0, KEY_F11, X_FULL } };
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

const struct office *office_writer(void) { return &of; }

int app_writer(int c, char **v) {
    rd_paste_pic = insert_pic;
    prefs_load();
    d = rd_new();
    rd_ready(d);
    return of_main(&of, c, v, frame);
}
