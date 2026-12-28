// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra OS Assistant, the window: questions and answers one below the other. What an answer can hold is described in
// ask.h.
#include "ask.h"

enum { KEPT = 60 };
static struct talk {
    char *q, *a;
} H[KEPT];
static int nh;
static struct win *win;
static struct scroll sc;
static char typed[600], next_[600];
static int back;  // how far the arrow keys went back
static bool down_;
static double shown;

static void ask(const char *q) {
    while (*q == ' ') q++;
    if (!*q) return;
    if (nh == KEPT) free(H[0].q), free(H[0].a), memmove(H, H + 1, --nh * sizeof(*H));
    H[nh++] = (struct talk){ strdup(q), NULL };
    down_ = true, back = 0, shown = now_s();
    if (win) win_redraw(win);
}

static void answer(struct talk *t) {
    static const char *const YES[] = { "yes", "ok", "okay", "do it", "yes please", "sure", "haan", "ha", "go on" };
    char act[600];
    for (int i = 0; i < LEN(YES); i++)
        if (!strcasecmp(t->q, YES[i]) && ask_first_action(act, sizeof(act))) {
            if (!strncmp(act, "ask:", 4)) t->a = ask_answer(act + 4);
            else {
                const char *s = ask_do(act);
                t->a = strdup(s ? s : "Done.");
            }
            return;
        }
    t->a = ask_answer(t->q);
}

static void act(const char *a) {
    if (!strncmp(a, "ask:", 4)) {
        snprintf(next_, sizeof(next_), "%s", a + 4);
        return;
    }
    const char *s = ask_do(a);
    if (s) say(s, false);
}

// ---- drawing
// -----------------------------------------------------------------------------------------------------------------
// text with **bold** and `code`, broken into lines; returns its height
static float flow(struct canvas *c, struct rect r, const char *s, int n, float size, color col) {
    float x = r.x, y = r.y, lh = line_h(F_REG, size) * 1.18f;
    int font = F_REG;
    for (int i = 0; i < n;) {
        if (i + 1 < n && s[i] == '*' && s[i + 1] == '*') {
            font = font == F_BOLD ? F_REG : F_BOLD, i += 2;
            continue;
        }
        if (s[i] == '`') {
            font = font == F_MONO ? F_REG : F_MONO, i++;
            continue;
        }
        int k = i;
        while (k < n && s[k] == ' ') k++;
        int b = k;
        while (k < n && s[k] != ' ' && s[k] != '`' && strncmp(s + k, "**", 2)) k++;
        float sz = font == F_MONO ? size - 1 : size, sp = b > i ? text_wn(font, sz, " ", 1) : 0,
              w = text_wn(font, sz, s + b, k - b);
        if (x > r.x && x + sp + w > r.x + r.w) x = r.x, y += lh, sp = 0;
        while (w > r.w && k - b > 1) {  // a very long word
            int fit = MAX(text_fit(font, sz, s + b, k - b, r.w), 1);
            if (c) text_n(c, font, sz, r.x, y, s + b, fit, col);
            b += fit, y += lh, x = r.x, w = text_wn(font, sz, s + b, k - b);
        }
        if (c)
            text_n(c, font, sz, x + sp, y + (font == F_MONO ? .8f : 0), s + b, k - b, font == F_MONO ? T.accent : col);
        x += sp + w, i = MAX(k, i + 1);
    }
    return y - r.y + lh;
}

static float parts_(
    struct ui *u, struct rect r, const char *a, bool last) {  // an answer; with u->c only when it is in sight
    float y = r.y, bx = r.x;
    bool row = false;
    for (const char *p = a, *e; p && *p; p = *e ? e + 1 : e) {
        e = p + strcspn(p, "\n");
        int n = e - p;
        char kind = *p, b[1200];
        if (row && kind != '>' && kind != '?') y += 38, row = false, bx = r.x;
        if (!n) {
            y += 6;
            continue;
        }
        snprintf(b, sizeof(b), "%.*s", n, p);
        struct rect l = R(r.x, y, r.w, 0);
        if (kind == '#') {
            y += y > r.y ? 8 : 0;
            text_n(u->c, F_BOLD, T.fs + 2.5f, r.x, y, b + 2, text_fit(F_BOLD, T.fs + 2.5f, b + 2, n - 2, r.w), T.text),
                y += line_h(F_BOLD, T.fs + 2.5f) + 6;
        } else if (kind == '-' && p[1] == ' ') {
            disc(u->c, r.x + 6, y + line_h(F_REG, T.fs + 1) * .58f, 2.2f, T.accent);
            y += flow(u->c, R(r.x + 18, y, r.w - 18, 0), b + 2, n - 2, T.fs + 1, T.text) + 3;
        } else if (kind == '`') {
            l.h = 34;
            round_fill(u->c, l, 8, T.field), round_line(u->c, l, 8, 1, T.line);
            struct rect q = inset2(l, 10, 3);
            if (icon_button(u, center(cut_right(&q, 28), 26, 26), "copy", "Copy", B_GHOST))
                clipboard_set(b + 1, n - 1), say("Copied.", false);
            if (icon_button(u, center(cut_right(&q, 28), 26, 26), "terminal", "Type it into a terminal", B_GHOST))
                act(sfmt("type:%s", b + 1));
            text_in(u->c, q, A_LEFT, F_MONO, T.fs, b + 1, T.text), y += 40;
        } else if (kind == '=') {
            char *f[4] = { "", "", "", "" }, *z = b + 1;
            for (int i = 0; i < 4 && z; i++) f[i] = strsep(&z, "\t");
            bool bar = *f[3] != 0;
            l.h = bar ? 40 : 30;
            icon(u->c, f[0], R(l.x + 2, l.y + 6, 17, 17), T.accent);
            float w = text_w(F_MED, T.fs, f[2]);
            text_in(u->c, R(l.x + 28, l.y, l.w - 40 - MIN(w, l.w * .6f), 28), A_LEFT, F_REG, T.fs, f[1], T.text);
            text_in(u->c, R(l.x + l.w - MIN(w, l.w * .6f) - 2, l.y, MIN(w, l.w * .6f) + 2, 28), A_RIGHT, F_MED, T.fs,
                f[2], T.dim);
            if (bar) {
                float v = clampf(atof(f[3]), 0, 1);
                round_fill(u->c, R(l.x + 28, l.y + 29, l.w - 28, 5), 2.5f, T.field),
                    round_fill(u->c, R(l.x + 28, l.y + 29, MAX((l.w - 28) * v, 5), 5), 2.5f,
                        v > .9f && strcmp(f[0], "battery") && strcmp(f[0], "sun") && strcmp(f[0], "volume") &&
                                strcmp(f[0], "file") && strcmp(f[0], "cpu")
                            ? T.warn
                            : T.accent);
            }
            y += l.h + 2;
        } else if (kind == '!') {
            float h = flow(NULL, R(0, 0, r.w - 50, 0), b + 1, n - 1, T.fs + .5f, 0);
            l.h = h + 16, round_fill(u->c, l, 9, alpha(T.warn, .14f)),
            icon(u->c, "warning", R(l.x + 11, l.y + 9, 18, 18), T.warn);
            flow(u->c, R(l.x + 38, l.y + 8, r.w - 50, 0), b + 1, n - 1, T.fs + .5f, T.text), y += l.h + 7;
        } else if (kind == '@') {
            struct stat st;
            l.h = 44;
            bool there = !lstat(b + 1, &st);
            int h = list_row(u, l, ptr_id(u, p) ? p : p, false);
            if (h & H_CLICK && there) open_file(b + 1);
            struct rect q = inset2(l, 8, 5);
            file_icon(u->c, b + 1, there && S_ISDIR(st.st_mode), center(cut_left(&q, 34), 28, 28)), cut_left(&q, 6);
            char dir[PATH_MAX];
            snprintf(dir, sizeof(dir), "%s", b + 1);
            char *s = strrchr(dir, '/');
            if (s) *s = 0;
            if (icon_button(u, center(cut_right(&q, 30), 28, 28), "folder-open", "Show it in its folder", B_GHOST))
                launch(sfmt("files %s", shell_quote(dir)));
            text_in(u->c, cut_top(&q, 18), A_LEFT, F_MED, T.fs, base_name(b + 1), T.text);
            text_in(u->c, q, A_LEFT, F_REG, T.fs - 1.5f,
                there && S_ISREG(st.st_mode)
                    ? sfmt("%s · %s · %s", short_path(dir), size_str(st.st_size), when_str(st.st_mtime))
                    : short_path(dir),
                T.dim);
            y += 46;
        } else if (kind == '>' || kind == '?') {
            char *t = strchr(b, '\t');
            if (t) *t = 0;
            if (kind == '?' && !last) continue;  // only the newest answer proposes what to ask next
            float w = MIN(text_w(F_MED, T.fs, b + 1) + (kind == '?' ? 26 : 30), r.w);
            if (!row) y += 5, row = true, bx = r.x;
            if (bx > r.x && bx + w > r.x + r.w) bx = r.x, y += 38;
            struct rect q = R(bx, y, w, 32);
            if (kind == '>') {
                bool hot = t && (!strncmp(t + 1, "session:", 8) || !strncmp(t + 1, "trash:", 6));
                if (button(u, q, b + 1, hot ? B_DANGER : 0) && t) act(t + 1);
            } else {
                NOTE("button\t%s", b + 1);
                int h = ui_hit(u, ptr_id(u, p), q);
                round_fill(u->c, q, 16, h & H_HOVER ? alpha(T.accent, .2f) : alpha(T.accent, .09f)),
                    round_line(u->c, q, 16, 1, alpha(T.accent, .45f));
                text_in(u->c, inset2(q, 13, 0), A_LEFT, F_MED, T.fs, b + 1, T.accent);
                if (h & H_HOVER) u->cursor = CUR_HAND;
                if (h & H_CLICK) snprintf(next_, sizeof(next_), "%s", b + 1);
            }
            bx += w + 8;
        } else y += flow(u->c, l, b, n, T.fs + 1, T.text) + 4;
    }
    if (row) y += 38;
    return y - r.y;
}

static void start_page(struct ui *u, struct rect r) {
    static const struct {
        const char *icon, *name, *q[3];
    } G[] = { { "rocket", "Open and find", { "open Writer", "find my largest files", "what did I download last" } },
        { "palette", "Make it yours", { "turn on dark mode", "change the wallpaper to Fjord", "bigger text" } },
        { "bell", "Remember", { "set a timer for 10 minutes", "wake me at 7", "what is on my calendar" } },
        { "cpu", "This computer",
            { "is my computer all right", "how much memory is used", "which app uses most memory" } },
        { "terminal", "Commands",
            { "what does ls -la do", "how do I unpack a zip file", "command to find a word in files" } },
        { "help", "How does it work?",
            { "how do I connect to the internet", "how do I install VectraOS", "how do I take a screenshot" } } };
    float w = MIN(r.w - 40, 860), cw = (w - 24) / 3, ch = 164, x0 = r.x + (r.w - w) / 2;
    bool narrow = r.w < 720;
    if (narrow) cw = (w - 12) / 2;
    int cols = narrow ? 2 : 3, rows = (LEN(G) + cols - 1) / cols;
    struct rect c = scroll_begin(u, r, &sc);
    float y = c.y + MAX(16, (r.h - 130 - rows * (ch + 12)) / 2), y0 = c.y;
    app_icon(u->c, "assistant", R(r.x + r.w / 2 - 30, y, 60, 60)), y += 70;
    text_in(u->c, R(r.x, y, r.w, 30), A_CENTER, F_BOLD, T.fs + 9, "What can I do for you?", T.text), y += 32;
    text_in(u->c, R(r.x, y, r.w, 20), A_CENTER, F_REG, T.fs,
        "I know VectraOS and this computer. Everything stays here: no network, no account.", T.dim),
        y += 34;
    for (int i = 0; i < LEN(G); i++) {
        struct rect q = R(x0 + i % cols * (cw + 12), y + i / cols * (ch + 12), cw, ch);
        card(u, q), q = inset2(q, 12, 10);
        struct rect h = cut_top(&q, 26);
        icon(u->c, G[i].icon, center(cut_left(&h, 24), 18, 18), T.accent),
            text_in(u->c, inset2(h, 4, 0), A_LEFT, F_BOLD, T.fs + 1, G[i].name, T.text);
        cut_top(&q, 4);
        for (int k = 0; k < 3; k++)
            if (button(u, inset2(cut_top(&q, 36), 0, 2), G[i].q[k], B_LEFT | B_GHOST))
                snprintf(next_, sizeof(next_), "%s", G[i].q[k]);
    }
    scroll_end(u, r, &sc, y + rows * (ch + 12) - y0);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    struct rect b, r = header_bar(u, 48, &b);
    if (*next_) {
        char q[600];
        snprintf(q, sizeof(q), "%s", next_), *next_ = 0, ask(q);
    }
    if (nh && icon_button(u, center(cut_right(&b, 38), 32, 32), "home", "Start page", B_GHOST)) {
        while (nh) nh--, free(H[nh].q), free(H[nh].a);
        sc = (struct scroll){ 0 };
    }
    text_in(u->c, inset2(b, 10, 0), A_LEFT, F_MED, T.fs + 1, "Vectra OS Assistant", T.text);

    struct rect in = cut_bottom(&r, 66);
    fill(u->c, in, T.bg), fill(u->c, R(in.x, in.y, in.w, 1), T.line);
    float w = MIN(in.w - 28, 760);
    in = R(in.x + (in.w - w) / 2, in.y + 13, w, 40);
    if (icon_button(u, center(cut_right(&in, 44), 40, 40), "send", "Ask (Enter)", B_PRIMARY | (*typed ? 0 : B_OFF)))
        ask(typed), *typed = 0;
    cut_right(&in, 6);
    u64 tid = ptr_id(u, typed);
    if (u->focus == tid && nh && (u->key == KEY_UP || u->key == KEY_DOWN) && !u->pop.id) {
        back = CLAMP(back + (u->key == KEY_UP ? 1 : -1), 0, nh);
        snprintf(typed, sizeof(typed), "%s", back ? H[nh - back].q : ""), u->tb.cur = u->tb.sel = strlen(typed);
        u->key_used = true;
    }
    if (textbox(u, in, typed, sizeof(typed), "Ask, or tell me what to do …", E_FOCUS) == 2 && *typed)
        ask(typed), *typed = 0;

    if (!nh) start_page(u, r);
    else {
        struct rect c = scroll_begin(u, r, &sc);
        float y = c.y + 14, x = r.x + (r.w - w) / 2, before = 0;
        for (int i = 0; i < nh; i++) {
            struct talk *t = &H[i];
            before = y - c.y;
            float qw = MIN(text_w(F_REG, T.fs + 1, t->q) + 28, w * .8f),
                  qh = flow(NULL, R(0, 0, qw - 28, 0), t->q, strlen(t->q), T.fs + 1, 0) + 16;
            struct rect q = R(x + w - qw, y, qw, qh);
            round_fill(u->c, q, 14, T.accent);
            text_wrap(u->c, R(q.x + 14, q.y + 8, q.w - 26, q.h), A_LEFT, F_REG, T.fs + 1, t->q, T.on_accent),
                y += qh + 12;
            if (!t->a) {
                if (now_s() - shown < .06) {  // first the question is seen, then I think
                    app_icon(u->c, "assistant", R(x, y, 30, 30)), spinner(u, R(x + 42, y + 6, 18, 18)), y += 44,
                        ui_wake(u, .02);
                    continue;
                }
                answer(t);
            }
            app_icon(u->c, "assistant", R(x, y + 1, 30, 30));
            y += MAX(parts_(u, R(x + 44, y + 5, w - 44, 0), t->a, i == nh - 1), 32) + 22;
        }
        float all = y - c.y + 6;
        if (down_ && H[nh - 1].a) sc.to = clampf(before, 0, MAX(all - r.h, 0)), down_ = false;
        scroll_end(u, r, &sc, all);
    }
    if (ui_key(u, 0, KEY_ESC) && nh) nh--, free(H[nh].q), free(H[nh].a);
    say_frame(u);
}

static void plain(const char *a) {  // for the terminal
    bool tty = isatty(1);
    for (const char *p = a, *e; p && *p; p = *e ? e + 1 : e) {
        e = p + strcspn(p, "\n");
        char b[1200], *t;
        snprintf(b, sizeof(b), "%.*s", (int)(e - p), p);
        for (char *k; (k = strstr(b, "**"));) memmove(k, k + 2, strlen(k + 2) + 1);
        if (*b == '?') continue;
        if (*b == '=') {
            char *z = b + 1, *f[4] = { "", "", "", "" };
            for (int i = 0; i < 4 && z; i++) f[i] = strsep(&z, "\t");
            printf("%-28s %s\n", f[1], f[2]);
        } else if (*b == '>') {
            if ((t = strchr(b, '\t')) && (!strncmp(t, "\trun:", 5) || !strncmp(t, "\ttype:", 6)))
                *t = 0, printf("  > %s: %s\n", b + 1, strchr(t + 1, ':') + 1);
        } else if (*b == '#') printf(tty ? "\033[1m%s\033[0m\n" : "%s\n", b + 2);
        else if (*b == '`') printf("    %s\n", b + 1);
        else printf("%s\n", *b == '!' ? b + 1 : *b == '@' ? b + 1 : b);
    }
}

static void again(char *words) {  // somebody asked while the window was open
    words[strcspn(words, "\n")] = 0;
    if (*words) ask(words);
    if (win) win_state(win, 5);
}

int app_assistant(int argc, char **argv) {
    prefs_load();
    char q[600] = "";
    bool print = argc > 1 && !strcmp(argv[1], "--ask"), marks = argc > 1 && !strcmp(argv[1], "--markup");
    for (int i = 1 + (print || marks); i < argc; i++)
        snprintf(q + strlen(q), sizeof(q) - strlen(q), "%s%s", *q ? " " : "", argv[i]);
    // in the terminal it works without a desktop too
    if (!(print || marks) || getenv("AURA_HEADLESS") || !access("/run/aura.sock", F_OK)) app_connect("assistant");
    if (print || marks) {
        if (!*q) return fputs("usage: assistant [QUESTION] | assistant --ask QUESTION\n", stderr), 2;
        char *a = ask_answer(q);
        if (marks) fputs(a, stdout);
        else plain(a);
        return free(a), 0;
    }
    strcat(q, "\n");
    if (!getenv("AURA_HEADLESS") && !app_alone("assistant", q, again)) return 0;
    q[strlen(q) - 1] = 0;
    win = win_open("Vectra OS Assistant", "assistant", 920, 700, 0, frame, NULL);
    if (!win) return 1;
    win_least(win, 520, 440);
    ask(q);
    return app_run();
}
