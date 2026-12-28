// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra System Guide: every command of VectraOS, what it does, its options and examples that can be tried. Finds them
// by what somebody wants to do, and takes apart a command line that was found elsewhere.
#include "gbook.h"

static struct win *win;
static const struct book *G;
static char q[300], kept[4096];
static struct hit found[60];
static struct part part[40];
static int nfound, nparts, group, cur = -1, hist[64], nhist, hat;  // cur: the entry on the page, -1 the first page
static enum { P_ENTRY, P_EXPLAIN } page;
static struct scroll lsc, psc, gsc;
static bool reveal;

static const char *const ICONS[] = { "compass", "folder", "text", "cpu", "user", "globe", "package", "terminal", "code",
    "grid" };

static const char *kind_name(const struct entry *x) {
    static const char *const K[][2] = { { "", "Command" }, { "shell", "Part of the shell" }, { "code", "Programming" },
        { "apps", "App" }, { "topic", "How it works" }, { "system", "System" }, { "users", "Accounts" },
        { "disks", "Disks" } };
    for (int i = 0; i < LEN(K); i++)
        if (!strcmp(K[i][0], x->kind)) return K[i][1];
    return "";
}

// ---- kept entries -------------------------------------------------------------------------------
static void kept_load(void) {
    char *t = read_file(config_path("guide"), NULL);
    snprintf(kept, sizeof(kept), "\n%s", t ? t : "");
    free(t);
}

static bool is_kept(const char *name) {
    char k[120];
    snprintf(k, sizeof(k), "\n%s\n", name);
    return strstr(kept, k) != NULL;
}

static void keep(const char *name) {
    char k[120], b[sizeof(kept)];
    snprintf(k, sizeof(k), "\n%s\n", name);
    char *at = strstr(kept, k);
    if (at) memmove(at, at + strlen(k) - 1, strlen(at + strlen(k) - 1) + 1);
    else {
        snprintf(b, sizeof(b), "\n%s%s", name, kept);
        strcpy(kept, b);
    }
    write_file(config_path("guide"), kept + 1, strlen(kept + 1));
}

// ---- finding ------------------------------------------------------------------------------------
static void go(int i, bool remember) {
    if (i < 0 || i >= G->n) return;
    cur = i;
    page = P_ENTRY;
    psc = (struct scroll){ 0 };
    reveal = true;
    if (!*q) group = G->e[i].group;
    if (remember && (!nhist || hist[hat] != i)) {
        if (nhist && hat < nhist - 1) nhist = hat + 1;
        if (nhist == LEN(hist)) memmove(hist, hist + 1, sizeof(hist) - sizeof(*hist)), nhist--;
        hist[hat = nhist++] = i;
    }
}

static void search(void) {
    lsc = (struct scroll){ 0 };
    nparts = 0;
    nfound = *q ? book_find(q, found, LEN(found)) : 0;
    if (looks_like_command(q)) {
        nparts = explain(q, part, LEN(part));
        page = P_EXPLAIN;
        psc = (struct scroll){ 0 };
    } else if (nfound && strlen(q) > 1) {
        cur = found[0].entry;
        page = P_ENTRY;
        psc = (struct scroll){ 0 };
    }
}

// ---- the page -----------------------------------------------------------------------------------
static void try_it(const char *cmd) { launch(sfmt("terminal --type %s", shell_quote(cmd))); }

static float code(
    struct ui *u, struct rect r, const char *cmd, const char *what, bool run) {  // a line to copy or try; its height
    struct rect t = R(r.x + 14, r.y + 10, r.w - 28 - (run ? 116 : 40), 1000);
    float h = text_wrap(NULL, t, 0, F_MONO, T.fs - 0.5f, cmd, T.text), box = MAX(h + 20, 40);
    round_fill(u->c, R(r.x, r.y, r.w, box), T.rad_s, T.dark ? RGB(0x0B0D12) : mix(T.bg, RGB(0x101828), 0.05f));
    round_line(u->c, R(r.x, r.y, r.w, box), T.rad_s, 1, T.line);
    text_wrap(u->c, R(t.x, r.y + (box - h) / 2, t.w, h + 4), 0, F_MONO, T.fs - 0.5f, cmd, T.text);
    float x = r.x + r.w - (run ? 112 : 38);
    if (icon_button(u, R(x, r.y + 5, 30, 30), "copy", "Copy", 0)) {
        clipboard_set(cmd, strlen(cmd));
        say("Copied", false);
    }
    if (run) {
        if (button(u, R(x + 36, r.y + 6, 70, 28), "terminal|Try", B_SMALL)) try_it(cmd);
        tooltip(u, R(x + 36, r.y + 6, 70, 28), "Writes it into a terminal. It runs when you press Enter there.");
    }
    h = box + 4;
    if (what && *what)
        h += text_wrap(u->c, R(r.x + 14, r.y + h, r.w - 28, 200), 0, F_REG, T.fs - 0.5f, what, T.dim) + 2;
    char why[160];
    if (run && dangerous(cmd, why, sizeof(why))) {
        icon(u->c, "warning", R(r.x + 14, r.y + h + 2, 15, 15), T.warn);
        text_in(u->c, R(r.x + 35, r.y + h, r.w - 40, 20), 0, F_REG, T.fs - 0.5f, why,
            T.dark ? T.warn : mix(T.warn, RGB(0), 0.35f));
        h += 22;
    }
    return h + 8;
}

static void title(struct ui *u, struct rect *a, const char *s) {
    cut_top(a, 12);
    text_in(u->c, cut_top(a, 28), 0, F_BOLD, T.fs + 1, s, T.text);
}

static void chips(struct ui *u, struct rect *a, const char *names) {
    float x = a->x, y = a->y;
    int to = -1;
    for (const char *p = names; *p;) {
        int n = strcspn(p, " "), i = book_index(p, n);
        if (i >= 0) {
            float w = text_w(F_MED, T.fs - 0.5f, G->e[i].name) + 24;
            if (x + w > a->x + a->w) x = a->x, y += 34;
            if (button(u, R(x, y, w, 28), G->e[i].name, B_SMALL | B_ROUND)) to = i;
            x += w + 6;
        }
        p += n + (p[n] == ' ');
    }
    a->y = y + 34;
    if (to >= 0) go(to, true);
}

static void options(struct ui *u, struct rect *a, const struct entry *x, int from, int to) {
    float kw = 60;
    for (int i = from; i < to; i++) kw = MAX(kw, MIN(text_w(F_MONO, T.fs - 0.5f, line_text(x->line[i])), 170));
    kw += 26;
    float y0 = a->y;
    for (int i = from; i < to; i++) {
        const char *k = line_text(x->line[i]), *t = second(x->line[i]);
        float w = text_w(F_MONO, T.fs - 0.5f, k);
        bool wide = w > 170;
        struct rect b = R(a->x + 14, a->y + 8, a->w - 28, 1000);
        text_in(u->c, R(b.x, b.y - 1, MIN(w + 4, b.w), 20), 0, F_MONO, T.fs - 0.5f, k,
            T.dark ? mix(T.accent, RGB(0xFFFFFF), 0.4f) : T.accent);
        if (wide) b.y += 20;
        float h = text_wrap(u->c, R(b.x + kw, b.y, b.w - kw, 1000), 0, F_REG, T.fs, t, T.text);
        h = MAX(h, 18) + 14 + (wide ? 20 : 0);
        a->y += h;
        if (i + 1 < to) fill(u->c, R(a->x + 14, a->y, a->w - 28, 1 / u->c->s), T.line);
    }
    round_line(u->c, R(a->x, y0, a->w, a->y - y0), T.rad_s, 1, T.line);
    a->y += 8;
}

static void entry_page(struct ui *u, struct rect r) {
    const struct entry *x = &G->e[cur];
    bool topic = !strcmp(x->kind, "topic"), app = !strcmp(x->kind, "apps");
    struct rect c = scroll_begin(u, r, &psc), a = c;
    a.w = MIN(a.w - 14, 760);
    struct rect t = cut_top(&a, 40);
    if (icon_button(u, cut_right(&t, 34), is_kept(x->name) ? "star-fill" : "star",
            is_kept(x->name) ? "Do not keep it any more" : "Keep it in the list on the left",
            is_kept(x->name) ? B_ON : 0))
        keep(x->name);
    if (app && strcmp(x->name, "installer") && button(u, center(cut_right(&t, 96), 84, 32), "Open", B_PRIMARY))
        launch(x->name);
    text_in(u->c, t, 0, topic || app ? F_BOLD : F_MONOBOLD, 23, x->name, T.text);
    t = cut_top(&a, 26);
    float w = text_w(F_MED, T.fs - 2, kind_name(x)) + 16;
    round_fill(u->c, R(t.x, t.y + 3, w, 20), 10, alpha(T.accent, 0.16f));
    text_in(u->c, R(t.x, t.y + 3, w, 20), A_CENTER, F_MED, T.fs - 2, kind_name(x),
        T.dark ? mix(T.accent, RGB(0xFFFFFF), 0.45f) : T.accent);
    text_in(u->c, R(t.x + w + 10, t.y, t.w - w - 10, 26), 0, F_REG, T.fs + 0.5f, x->what, T.dim);
    cut_top(&a, 12);
    if (*x->use) { cut_top(&a, code(u, a, x->use, NULL, false)); }
    char last = 0;
    for (int i = 0; i < x->n; i++) {
        const char *l = x->line[i];
        char k = strchr("-*$>~", *l) && *l ? *l == '*' ? '-' : *l : 'p';
        if (k == '-') {
            int e = i;
            while (e < x->n && (x->line[e][0] == '-' || x->line[e][0] == '*')) e++;
            if (!topic) title(u, &a, "What you can add");
            else cut_top(&a, 6);
            options(u, &a, x, i, e);
            i = e - 1;
        } else if (k == '$') {
            if (last != '$') title(u, &a, "Examples");
            cut_top(&a, code(u, a, line_text(l), second(l), true));
        } else if (k == '>') {
            text_in(u->c, cut_top(&a, 24), 0, F_MED, T.fs, sfmt("%c%s", toupper((u8)*line_text(l)), line_text(l) + 1),
                T.text);
            cut_top(&a, code(u, a, second(l), NULL, true) + 2);
        } else if (k == '~') {
            title(u, &a, "See also");
            chips(u, &a, l + 2);
        } else cut_top(&a, text_wrap(u->c, R(a.x, a.y, a.w, 2000), 0, F_REG, T.fs + 0.5f, l, T.text) + 8);
        last = k;
    }
    scroll_end(u, r, &psc, a.y - c.y + 20);
}

static void explain_page(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &psc), a = c;
    a.w = MIN(a.w - 14, 760);
    text_in(u->c, cut_top(&a, 34), 0, F_BOLD, 20, "What this command does", T.text);
    cut_top(&a, 6);
    cut_top(&a, code(u, a, q, NULL, true) + 4);
    int to = -1;
    for (int i = 0; i < nparts; i++) {
        const struct part *p = &part[i];
        float in = p->kind == 0 || p->kind == 3 || p->kind == 4 ? 0 : 26, kw = 168;
        if (p->kind == 0 && i) cut_top(&a, 6);
        struct rect b = R(a.x + in, a.y, a.w - in, 32);
        color col = p->kind == 0 ? T.dark ? mix(T.accent, RGB(0xFFFFFF), 0.4f) : T.accent
            : p->kind == 4       ? T.warn
            : p->kind == 3       ? T.dim
                                 : T.text;
        NOTE("row\t%s", p->text);
        if (p->kind == 0 && list_row(u, b, p, false) & H_CLICK) to = p->entry;
        float w = text_w(p->kind ? F_MONO : F_MONOBOLD, T.fs, p->text);
        text_in(u->c, R(b.x + 8, b.y, MIN(w + 4, b.w - 16), 32), 0, p->kind ? F_MONO : F_MONOBOLD, T.fs, p->text, col);
        float x = w + 20 > kw - in ? b.x + w + 24 : a.x + kw;
        if (x > a.x + a.w - 160) a.y += 24, x = a.x + kw;
        float h = text_wrap(
            u->c, R(x, a.y + 7, a.x + a.w - x - 8, 400), 0, F_REG, T.fs, p->what, p->kind == 3 ? T.dim : T.text);
        a.y += MAX(32, h + 12);
    }
    scroll_end(u, r, &psc, a.y - c.y + 20);
    if (to >= 0) {
        *q = 0;
        go(to, true);
    }
}

static void first_page(struct ui *u, struct rect r) {
    struct rect c = scroll_begin(u, r, &psc), a = c;
    a.w = MIN(a.w - 14, 820);
    text_in(u->c, cut_top(&a, 36), 0, F_BOLD, 23, "What would you like to do?", T.text);
    int cmds = 0;
    for (int i = 0; i < G->n; i++) cmds += strcmp(G->e[i].kind, "topic") && strcmp(G->e[i].kind, "apps");
    cut_top(&a,
        text_wrap(u->c, a, 0, F_REG, T.fs,
            sfmt(
                "Everything that can be typed in a terminal of VectraOS is here: %d commands, with examples you can try. Search for a name or for what you want, or paste a command you have found somewhere to see what each part of it does.",
                cmds),
            T.dim) +
            14);
    int n = a.w > 620 ? 2 : 1, k = 0, to = -1;
    float w = (a.w - (n - 1) * 12) / n;
    for (int g = 0; g < G->ngroups; g++, k++) {
        struct rect b = R(a.x + k % n * (w + 12), a.y + k / n * 72, w, 62);
        NOTE("card\t%s", G->group[g]);
        int h = ui_hit(u, ptr_id(u, G->group[g]), b);
        card(u, b);
        if (h & H_HOVER) round_fill(u->c, b, T.rad, T.hover), u->cursor = CUR_HAND;
        round_fill(u->c, R(b.x + 12, b.y + 12, 38, 38), 10, alpha(T.accent, 0.16f));
        icon(u->c, ICONS[g % LEN(ICONS)], R(b.x + 21, b.y + 21, 20, 20), T.accent);
        text_in(u->c, R(b.x + 62, b.y + 11, b.w - 70, 20), 0, F_MED, T.fs + 0.5f, G->group[g], T.text);
        text_in(u->c, R(b.x + 62, b.y + 31, b.w - 70, 20), 0, F_REG, T.fs - 1,
            sfmt("%d %s", G->first[g + 1] - G->first[g], g ? "entries" : "short lessons"), T.dim);
        if (h & H_CLICK) to = g;
    }
    cut_top(&a, (k + n - 1) / n * 72 + 4);
    title(u, &a, "Something new");
    int any = (time(NULL) / 86400 * 7919) % G->n;
    for (int i = 0; i < G->n && (!G->e[any].n || !strcmp(G->e[any].kind, "topic") || !strcmp(G->e[any].kind, "apps"));
        i++)
        any = (any + 1) % G->n;
    const struct entry *x = &G->e[any];
    struct rect b = cut_top(&a, 34);
    if (list_row(u, b, x, false) & H_CLICK) go(any, true);
    float tw = text_in(
        u->c, inset2(b, 8, 0), 0, F_MONOBOLD, T.fs, x->name, T.dark ? mix(T.accent, RGB(0xFFFFFF), 0.4f) : T.accent);
    text_in(u->c, R(b.x + 24 + tw, b.y, b.w - tw - 30, 34), 0, F_REG, T.fs, x->what, T.text);
    for (int i = 0; i < x->n; i++)
        if (*x->line[i] == '$') {
            cut_top(&a, code(u, a, line_text(x->line[i]), second(x->line[i]), true));
            break;
        }
    scroll_end(u, r, &psc, a.y - c.y + 20);
    if (to >= 0) group = to, go(G->first[to], true);
}

// ---- window -------------------------------------------------------------------------------------
static void list(struct ui *u, struct rect s) {
    fill(u->c, s, T.dark ? mix(T.bg, RGB(0xFFFFFF), 0.015f) : mix(T.bg, RGB(0), 0.012f));
    s = inset2(s, 6, 6);
    struct rect c = scroll_begin(u, s, &lsc);
    int n = 0, sel = -1, to = -1, idx[400], move = ui_key(u, 0, KEY_DOWN) ? 1 : ui_key(u, 0, KEY_UP) ? -1 : 0;
    if (*q) n = nfound;
    else if (group < 0) {
        for (int i = 0; i < G->n && n < LEN(idx); i++)
            if (is_kept(G->e[i].name)) idx[n++] = i;
    } else
        for (int i = G->first[group]; i < G->first[group + 1] && n < LEN(idx); i++) idx[n++] = i;
    for (int i = 0; i < n; i++) {
        const struct hit *h = *q ? &found[i] : NULL;
        const struct entry *x = &G->e[h ? h->entry : idx[i]];
        bool task = h && h->line >= 0, topic = !strcmp(x->kind, "topic"),
             on = page == P_ENTRY && x == &G->e[MAX(cur, 0)] && cur >= 0 && sel < 0;
        struct rect b = R(c.x, c.y + i * 50, c.w - 8, 47);
        if (on) sel = i;
        if (on && reveal) {
            float y = i * 50;
            if (y < lsc.to || y > lsc.to + s.h - 50) lsc.to = MAX(0, y - s.h / 2 + 25);
            reveal = false;
        }
        if (b.y > s.y + s.h || b.y + b.h < s.y) continue;
        const char *a = task ? line_text(x->line[h->line]) : x->name, *t = task ? second(x->line[h->line]) : x->what;
        NOTE("row\t%s", a);
        if (list_row(u, b, a, on) & H_CLICK) to = i;
        text_in(u->c, R(b.x + 10, b.y + 5, b.w - 18, 20), 0,
            task || topic || !strcmp(x->kind, "apps") ? F_MED : F_MONOBOLD, T.fs,
            task ? sfmt("%c%s", toupper((u8)*a), a + 1) : a, T.text);
        text_in(u->c, R(b.x + 10, b.y + 24, b.w - 18, 18), 0, task ? F_MONO : F_REG, T.fs - 1.5f, t, T.dim);
    }
    scroll_end(u, s, &lsc, n * 50);
    if (!n)
        empty_state(u, s, *q ? "search" : "star", *q ? "Nothing found" : "Nothing kept yet",
            *q ? "Try another word, or only one." : "The star on a page keeps it here.");
    if (move && n) {
        to = sel < 0 ? 0 : (sel + move + n) % n;
        reveal = true;
    }
    if (to >= 0) {
        int e = *q ? found[to].entry : idx[to], g = group;
        go(e, true);
        if (g < 0) group = g;
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect bar, r = header_bar(u, 48, &bar);
    if (!G) {
        text_in(u->c, bar, 0, F_BOLD, T.fs + 1, "Vectra System Guide", T.text);
        empty_state(u, r, "book", "The guide is missing", "It belongs into the folder /system/share.");
        return;
    }
    if (icon_button(u, R(bar.x, bar.y + 8, 32, 32), "arrow-left", "Back", hat > 0 ? 0 : B_OFF) ||
        (hat > 0 && ui_key(u, M_ALT, KEY_LEFT)))
        *q = 0, go(hist[--hat], false);
    if (icon_button(u, R(bar.x + 34, bar.y + 8, 32, 32), "arrow-right", "Forward", hat < nhist - 1 ? 0 : B_OFF) ||
        (hat < nhist - 1 && ui_key(u, M_ALT, KEY_RIGHT)))
        *q = 0, go(hist[++hat], false);
    static bool first = true;
    bool f = ui_key(u, M_CTRL, 'F');
    if (f) u->focus = 0;
    struct rect e = R(bar.x + 74, bar.y + 8, MIN(bar.w - 190, 460), 32);
    int k = textbox(u, e, q, sizeof(q), "A command, or what you want to do", first || f ? E_FOCUS : 0);
    first = false;
    if (*q && icon_button(u, R(e.x + e.w - 30, e.y + 2, 28, 28), "close", "Clear", B_SMALL)) *q = 0, k = 1;
    if (*q && ui_key(u, 0, KEY_ESC)) *q = 0, k = 1;
    if (k == 1) search();
    if (k == 2 && nfound && page == P_ENTRY) go(found[0].entry, true);
    float x = e.x + e.w + 10;
    if (icon_button(u, R(x, bar.y + 8, 32, 32), "home", "First page", cur < 0 && !*q ? B_ON : 0)) {
        *q = 0;
        cur = -1;
        page = P_ENTRY;
        psc = (struct scroll){ 0 };
    }
    if (icon_button(u, R(x + 36, bar.y + 8, 32, 32), "terminal", "Open a terminal", 0)) launch("terminal");

    bool wide = u->w >= 900;
    if (wide) {
        struct rect s = cut_left(&r, 218);
        fill(u->c, s, T.side);
        s = inset2(s, 8, 8);
        struct rect c = scroll_begin(u, s, &gsc);
        for (int g = 0; g <= G->ngroups; g++) {
            int id = g < G->ngroups ? g : -1;
            struct rect b = R(c.x, c.y + g * 36 + (id < 0 ? 10 : 0), c.w - 4, 33);
            bool on = !*q && cur >= 0 && group == id;
            NOTE("row\t%s", id < 0 ? "Kept" : G->group[g]);
            if (list_row(u, b, &ICONS[id < 0 ? 0 : g] + (id < 0 ? 100 : 0), on) & H_CLICK) {
                *q = 0;
                group = id;
                lsc = (struct scroll){ 0 };
                if (id >= 0) go(G->first[g], true);
                else if (cur < 0) cur = 0;
            }
            icon(u->c, id < 0 ? "star" : ICONS[g % LEN(ICONS)], R(b.x + 9, b.y + 8, 17, 17), on ? T.accent : T.dim);
            text_in(u->c, R(b.x + 34, b.y, b.w - 38, b.h), 0, on ? F_MED : F_REG, T.fs, id < 0 ? "Kept" : G->group[g],
                T.text);
        }
        scroll_end(u, s, &gsc, G->ngroups * 36 + 48);
    }
    if ((cur >= 0 || *q) && !(page == P_EXPLAIN && !nfound)) {
        struct rect l = cut_left(&r, wide ? 286 : MIN(250, u->w * 0.36f));
        if (!wide && !*q) {
            struct rect d = cut_top(&l, 44);
            char all[600] = "";
            for (int g = 0; g < G->ngroups; g++) strcat(strcat(all, G->group[g]), "|");
            strcat(all, "Kept");
            int g = group < 0 ? G->ngroups : group;
            if (dropdown(u, inset2(d, 6, 6), all, &g)) {
                group = g == G->ngroups ? -1 : g;
                lsc = (struct scroll){ 0 };
                if (group >= 0) go(G->first[group], true);
            }
        }
        list(u, l);
        fill(u->c, cut_left(&r, 1 / u->c->s), T.line);
    }
    r = inset2(r, 26, 0);
    r.y += 18, r.h -= 18;
    if (page == P_EXPLAIN) explain_page(u, r);
    else if (*q && !nfound)
        empty_state(u, r, "search", "Nothing fits", "Try a single word, or look through the groups.");
    else if (cur < 0) first_page(u, r);
    else entry_page(u, r);
    say_frame(u);
}

int app_guide(int argc, char **argv) {
    G = book_open();
    if (argc > 2 && !strcmp(argv[1], "--find") && G) {  // for scripts and tests
        int n = book_find(argv[2], found, 8);
        for (int i = 0; i < n; i++) {
            const struct entry *x = &G->e[found[i].entry];
            printf("%s: %s%s%s\n", x->name, found[i].line < 0 ? x->what : line_text(x->line[found[i].line]),
                found[i].line < 0 ? "" : ": ", found[i].line < 0 ? "" : second(x->line[found[i].line]));
        }
        return n ? 0 : 1;
    }
    if (argc > 2 && !strcmp(argv[1], "--explain") && G) {
        int n = explain(argv[2], part, LEN(part));
        for (int i = 0; i < n; i++)
            printf("%s%s\t%s\n", part[i].kind == 1 || part[i].kind == 2 ? "  " : "", part[i].text, part[i].what);
        return n ? 0 : 1;
    }
    prefs_load();
    kept_load();
    if (G && argc > 1) {
        int i = book_index(argv[1], -1);
        if (i >= 0) go(i, true);
        else {
            snprintf(q, sizeof(q), "%s", argv[1]);
            search();
        }
    }
    win = win_open("Vectra System Guide", "guide", 1060, 680, 0, frame, NULL);
    return app_run();
}
