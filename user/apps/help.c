// SPDX-License-Identifier: GPL-3.0-or-later
// Help: the pages in /system/share/help, drawn by the engine of Veil. The first line of a page is <!-- group | icon |
// title | more words to find it -->. Links lead to other pages (install.md), to the web, or to an app
// (run:settings%20sound); the last kind works only here, where all pages belong to the system.
#include "web.h"
#include <dirent.h>

static struct topic {
    char *id, *group, *icon, *title, *words, *text;
} *L;

static int nt, cur = -1, back[64], nback;
static struct page *pg;
static struct win *win;
static struct scroll ls;
static char query[80], went[400];

static struct found {
    int t, score;
    char *line;
} F[64];

static int nf;
static u32 look_;
static bool reveal;

static const char *dir(void) { return share("help"); }

static int by_name(const void *a, const void *b) {
    return strcmp(((const struct topic *)a)->id, ((const struct topic *)b)->id);
}

static void load(void) {
    DIR *d = opendir(dir());
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n < 6 || strcmp(e->d_name + n - 3, ".md")) continue;
        char *t = read_file(sfmt("%s/%s", dir(), e->d_name), &n), *z = t ? strstr(t, "-->") : NULL;
        if (!z || strncmp(t, "<!--", 4)) {
            free(t);
            continue;
        }
        *z = 0;
        char *p = t + 4, *f[4];
        for (int i = 0; i < 4; i++) {
            char *s = strsep(&p, "|");
            if (!s) s = "";
            while (*s == ' ') s++;
            size_t k = strlen(s);
            while (k && s[k - 1] == ' ') s[--k] = 0;
            f[i] = s;
        }
        L = realloc(L, (nt + 1) * sizeof(*L));
        L[nt++] = (struct topic){ strdup(e->d_name), f[0], f[1], f[2], f[3], z + 3 };
    }
    if (d) closedir(d);
    qsort(L, nt, sizeof(*L), by_name);
    // the numbers are only for the order
    for (int i = 0; i < nt; i++) {
        char *s = L[i].id;
        while (isdigit((u8)*s) || *s == '-') s++;
        memmove(L[i].id, s, strlen(s) + 1);
    }
    for (int i = 1; i < nt; i++) {  // the pages of a group stand together, at the place of its first page
        int k = i;
        while (k > 0 && strcmp(L[k - 1].group, L[i].group)) k--;
        if (!k || k == i) continue;
        struct topic t = L[i];
        memmove(L + k + 1, L + k, (i - k) * sizeof(*L));
        L[k] = t;
    }
}

static int topic(const char *id) {
    size_t n = strcspn(id, "#");
    for (int i = 0; i < nt; i++)
        if (!strncmp(L[i].id, id, n) && (!L[i].id[n] || !strcmp(L[i].id + n, ".md"))) return i;
    return -1;
}

// ---- the page -----------------------------------------------------------------------------------
// there are no pictures and no style sheets
static void need(void *a, struct page *p, const char *url, int kind) { page_got(p, url, kind, NULL, 0, NULL, 0, 0); }
static void go(void *a, const char *url, const char *body, int how) { snprintf(went, sizeof(went), "%s", url); }

static void menu_no(void *a, struct node *link, struct node *img, const char *sel) {
    if (sel) {
        clipboard_set(sel, -1);
        say("Copied.", false);
    }
}

static bool seen_no(void *a, const char *url) { return false; }
#define HEX(c) ((c) & 0xFFFFFF)
static color solid(color c) { return mix(T.bg | 0xFF000000, c | 0xFF000000, (c >> 24) / 255.0f); }

static void show(int i, const char *anchor) {
    struct str o = { 0 };
    color ln = solid(T.line);
    reveal = cur != i;
    cur = i;
    look_ = T.bg ^ T.accent * 3 ^ T.text * 7 ^ (u32)(T.fs * 100);
    put(&o, "<!DOCTYPE html><meta charset=utf-8><style>", -1);
    putf(&o,
        "body{margin:0;background:#%06x;color:#%06x;font:%.1fpx/1.62 sans-serif}.w{max-width:680px;margin:0 auto;padding:26px 30px 60px}a{color:#%06x;text-decoration:none}a:hover{text-decoration:underline}h1{font-size:%.0fpx;line-height:1.3;margin:0 0 14px}h2{font-size:%.0fpx;margin:30px 0 8px}p{margin:10px 0}li{margin:6px 0}ul,ol{padding-left:24px;margin:10px 0}",
        HEX(T.bg), HEX(T.text), T.fs + 1, HEX(T.accent), T.fs * 1.95f, T.fs * 1.3f);
    putf(&o,
        "table{border-collapse:separate;border-spacing:0;margin:14px 0;width:100%%;background:#%06x;border:1px solid #%06x;border-radius:12px}th{text-align:left;font-weight:500;color:#%06x;font-size:%.1fpx}th,td{padding:8px 14px;vertical-align:top}td{border-top:1px solid #%06x}code{font-family:monospace;font-size:.92em;background:#%06x;border-radius:5px;padding:1px 5px}pre{background:#%06x;border-radius:10px;padding:12px 14px;overflow:auto}pre code{background:none;padding:0}</style><div class=w>",
        HEX(solid(T.card)), HEX(ln), HEX(T.dim), T.fs - 0.5f, HEX(ln), HEX(solid(T.press)), HEX(solid(T.card)));
    char *h = markdown_html(L[i].text, strlen(L[i].text));
    put(&o, h, -1);
    free(h);
    int k = i + 1;
    if (k < nt) {
        put(&o, "<p style=\"margin-top:44px\">Next: <a href=\"", -1);
        esc(&o, L[k].id, -1);
        put(&o, "\">", -1);
        esc(&o, L[k].title, -1);
        put(&o, "</a></p>", -1);
    }
    put(&o, "</div>", -1);
    struct page_host host = { NULL, need, go, menu_no, seen_no, false };
    if (pg) page_free(pg);
    pg = page_new(sfmt("help://pages/%s", L[i].id), o.b, o.n, &host);
    free(o.b);
    if (anchor && *anchor) page_anchor(pg, anchor);
}

static void visit(int i, const char *anchor) {
    if (i < 0) return;
    if (cur >= 0 && cur != i) {
        if (nback == LEN(back)) memmove(back, back + 1, sizeof(*back) * --nback);
        back[nback++] = cur;
    }
    show(i, anchor);
}

static void follow(void) {
    char u[400];
    snprintf(u, sizeof(u), "%s", went);
    *went = 0;
    char *q = u;
    for (char *p = u; *p; p++)
        if (*p == '%' && isxdigit((u8)p[1]) && isxdigit((u8)p[2])) {
            char x[3] = { p[1], p[2], 0 };
            *q++ = strtol(x, NULL, 16);
            p += 2;
        } else *q++ = *p;
    *q = 0;
    if (!strncmp(u, "run:", 4)) launch(u + 4);
    else if (!strncmp(u, "help://pages/", 13)) {
        const char *a = strchr(u, '#');
        int i = topic(u + 13);
        if (i == cur && a) page_anchor(pg, a + 1);
        else if (i >= 0) visit(i, a ? a + 1 : NULL);
        else say("This page does not exist.", true);
    } else launch(sfmt("browser %s", shell_quote(u)));
}

// ---- search -------------------------------------------------------------------------------------
static int by_score(const void *a, const void *b) {
    const struct found *x = a, *y = b;
    return x->score != y->score ? y->score - x->score : x->t - y->t;
}

static void search(void) {
    for (int i = 0; i < nf; i++) free(F[i].line);
    nf = 0;
    char w[sizeof(query)], *sv;
    if (strlen(query) < 2) return;
    for (int i = 0; i < nt && nf < LEN(F); i++) {
        int s = 0;
        const char *at = NULL;
        snprintf(w, sizeof(w), "%s", query);
        for (char *k = strtok_r(w, " ", &sv); k; k = strtok_r(NULL, " ", &sv)) {
            int m = 0;
            if (strcasestr(L[i].title, k)) m += 40;
            if (strcasestr(L[i].words, k)) m += 20;
            const char *p = L[i].text;
            int n = 0;
            while ((p = strcasestr(p, k)) && n < 12) {
                if (!at) at = p;
                const char *b = p;
                while (b > L[i].text && b[-1] != '\n') b--;
                m += *b == '#' ? 10 : 1;
                n++;
                p++;
            }
            if (!m) {
                s = 0;
                break;
            }
            s += m;
        }
        if (!s) continue;
        struct str o = { 0 };
        put(&o, "", 0);
        if (at) {
            const char *b = at;
            while (b > L[i].text && b[-1] != '\n' && at - b < 28) b--;
            if (b > L[i].text && b[-1] != '\n') {
                while (*b && *b != ' ' && b < at) b++;
                put(&o, "…", -1);
            }
            for (int d = 0; *b && *b != '\n' && o.n < 90; b++)
                if (*b == ']' && b[1] == '(') d = 1;
                else if (d) d = *b != ')';
                else if (!strchr("*`#|[", *b)) put(&o, b, 1);
        }
        char *l = o.b;
        while (*l == ' ') l++;
        memmove(o.b, l, strlen(l) + 1);
        F[nf++] = (struct found){ i, s, o.b };
    }
    qsort(F, nf, sizeof(*F), by_score);
}

static void open_found(int i) {
    visit(F[i].t, NULL);
    char w[80];
    snprintf(w, sizeof(w), "%.*s", (int)strcspn(query, " "), query);
    if (pg) { page_find(pg, w, 0); }
}

// ---- window -------------------------------------------------------------------------------------
static void side(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    struct rect q = R(r.x + 10, r.y + 10, r.w - 20, 32);
    int k = textbox(u, q, query, sizeof(query), "Search", E_FOCUS);
    if (k == 1) search();
    if (k == 2 && nf) open_found(0);
    r.y += 52;
    r.h -= 52;
    struct rect c = scroll_begin(u, r, &ls);
    float y = c.y, x = c.x + 8, w = c.w - 16;
    if (strlen(query) >= 2) {
        for (int i = 0; i < nf; i++, y += 60) {
            struct rect a = R(x, y, w, 56);
            if (list_row(u, a, &L[F[i].t], F[i].t == cur) & H_CLICK) open_found(i);
            icon(u->c, L[F[i].t].icon, R(a.x + 9, a.y + 9, 18, 18), T.accent);
            text_in(u->c, R(a.x + 36, a.y + 7, a.w - 42, 20), A_LEFT, F_MED, T.fs, L[F[i].t].title, T.text);
            text_in(u->c, R(a.x + 36, a.y + 28, a.w - 42, 18), A_LEFT, F_REG, T.fs - 2, F[i].line, T.dim);
        }
        if (!nf) {
            text_in(u->c, R(x + 8, y, w - 8, 30), A_LEFT, F_REG, T.fs, "Nothing found", T.dim);
            y += 30;
        }
    } else
        for (int i = 0; i < nt; i++) {
            if (!i || strcmp(L[i].group, L[i - 1].group)) {
                if (i) y += 10;
                text_in(u->c, R(x + 10, y, w, 22), A_LEFT, F_MED, T.fs - 2, L[i].group, T.dim);
                y += 24;
            }
            struct rect a = R(x, y, w, 32);
            if (i == cur && reveal) {
                reveal = false;
                float at = y - c.y;
                if (at < ls.to + 10 || at > ls.to + r.h - 50) {
                    ls.to = MAX(0, at - r.h / 2);
                    u->again = true;
                }
            }
            if (list_row(u, a, &L[i], i == cur) & H_CLICK) visit(i, NULL);
            icon(u->c, L[i].icon, R(a.x + 9, a.y + 7, 18, 18), i == cur ? T.accent : T.dim);
            text_in(u->c, R(a.x + 36, a.y, a.w - 40, 32), A_LEFT, i == cur ? F_MED : F_REG, T.fs, L[i].title, T.text);
            y += 34;
        }
    scroll_end(u, r, &ls, y - c.y + 10);
}

static void frame(struct ui *u, void *data) {
    if (cur >= 0 && look_ != (T.bg ^ T.accent * 3 ^ T.text * 7 ^ (u32)(T.fs * 100))) {
        float at = pg->sc.y;
        show(cur, NULL);
        pg->sc.y = pg->sc.to = at;
    }
    if (*went) {
        follow();
        u->again = true;
    }
    struct rect bar, r = header_bar(u, 42, &bar);
    if (icon_button(u, R(bar.x + 6, bar.y + 6, 30, 30), "arrow-left", "Back (Alt+Left)", nback ? 0 : B_OFF) ||
        (nback && ui_key(u, M_ALT, KEY_LEFT)))
        if (nback) show(back[--nback], NULL);
    text_in(u->c, R(bar.x + 46, bar.y, bar.w - 50, bar.h), A_LEFT, F_MED, T.fs, "Help", T.text);
    if (ui_key(u, M_CTRL, 'F')) {
        *query = 0;
        u->focus = 0;
    }
    side(u, cut_left(&r, u->w < 760 ? 210 : 264));
    fill(u->c, cut_left(&r, 1 / u->c->s), T.line);
    if (pg) page_view(u, r, pg);
    else empty_state(u, r, "help", "The help pages are missing", "They belong into the folder /system/share/help.");
    say_frame(u);
}

int app_help(int argc, char **argv) {
    prefs_load();
    load();
    int i = argc > 1 ? topic(argv[1]) : -1;
    if (nt) show(i < 0 ? 0 : i, argc > 2 ? argv[2] : NULL);
    win = win_open("Help", "help", 960, 640, 0, frame, NULL);
    return app_run();
}
