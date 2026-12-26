// SPDX-License-Identifier: GPL-3.0-or-later
// Random keys for the text engine of Forge and Notes. After every step the text has to be well formed; undoing
// everything has to give back the first text and redoing everything the last one; and the colours computed step by step
// have to equal those computed from scratch.
#include "../user/apps/edit.c"

static u64 rs;

static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (u32)(rs >> 20) % n;
}

static int fail(const char *what, int seed, int step) {
    printf("seed %d, step %d: %s\n", seed, step, what);
    return 1;
}

static const char *const WORDS[] = { "int ", "foo", "(", ")", "{", "}", "\"", "'", "/*", "*/", "// x", " ", "    ",
    "\t", "ä", "€", "😀", "if ", ":", "#", "[", "]", "```", "<b>", "</script>", "<script>", "x = 1", "," };

static void hl_all(struct edit *e) {
    static u8 kd[1 << 16];
    while (e->hl_ok < e->nl) {
        struct eline *q = &e->ln[e->hl_ok - 1];
        e->ln[e->hl_ok].st = q->n > (int)sizeof(kd) ? 0 : hl_line(e->lang, q->s, q->n, q->st, kd);
        e->hl_ok++;
    }
}

int main(int argc, char **argv) {
    int from = argc > 1 ? atoi(argv[1]) : 1, count = argc > 2 ? atoi(argv[2]) : 40, bad = 0;
    headless = true;
    prefs_load();
    static const int K[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN, KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN,
        KEY_BACKSPACE, KEY_DELETE, KEY_ENTER, KEY_TAB, KEY_ESC };
    static const char C[] = "zyacxvdk/][l";
    for (int seed = from; seed < from + count && !bad; seed++) {
        rs = seed * 0x9E3779B97F4A7C15ull + 1;
        struct edit e;
        ed_init(&e);
        struct canvas cv = canvas_for(malloc(64 * 64 * 4), 64, 64, 64, 1);
        struct ui u = { .c = &cv, .w = 64, .h = 64 };
        e.lang = &langs[rnd(nlangs)];
        e.wrap = rnd(3) == 0;
        e.wrap_w = 40 + rnd(400);
        e.size = 13;
        e.code = rnd(5) != 0;
        e.complete = rnd(2);
        e.spaces = rnd(3) != 0;
        e.tab = 2 << rnd(3);
        clipboard_set("clip\nboard", -1);
        char init[4000];
        int n = 0;
        for (int i = rnd(60); i > 0; i--) {
            const char *w = WORDS[rnd(LEN(WORDS))];
            n += snprintf(init + n, sizeof(init) - n, "%s%s", w, rnd(4) ? "" : "\n");
        }
        init[n] = 0;
        ed_set(&e, init, n);
        int steps = 300 + rnd(500);
        for (int s = 0; s < steps && !bad; s++) {
            u.key = u.ch = u.mods = 0;
            u.t = now_s();
            int k = rnd(100);
            if (k < 40) {
                const char *w = WORDS[rnd(LEN(WORDS))];
                for (const char *p = w; *p;) {
                    u32 cp;
                    p += utf8_get(p, &cp);
                    u.key = cp < 128 ? (int)cp : 200;
                    u.ch = cp;
                    if (cp == '\t') {
                        u.key = KEY_TAB;
                        u.ch = 0;
                    }
                    keys(&u, &e, 10, first_row(&e, e.nl));
                }
            } else if (k < 80) {
                u.key = K[rnd(LEN(K))];
                u.mods = (rnd(3) ? 0 : M_SHIFT) | (rnd(4) ? 0 : M_CTRL) | (rnd(8) ? 0 : M_ALT);
                keys(&u, &e, 10, first_row(&e, e.nl));
            } else if (k < 95) {
                u.ch = u.key = C[rnd(sizeof(C) - 1)];
                u.mods = M_CTRL | (rnd(3) ? 0 : M_SHIFT);
                keys(&u, &e, 10, first_row(&e, e.nl));
            } else if (k < 97) ed_do(&u, &e, ED_UPPER + rnd(4));
            else if (k < 98) {
                strcpy(e.find, rnd(2) ? "foo" : "o");
                strcpy(e.repl, rnd(2) ? "" : "foo\nbar");
                if (rnd(2)) ed_replace(&e, true);
                else {
                    ed_find(&e, rnd(2) ? 1 : -1, rnd(2));
                    ed_replace(&e, false);
                }
            } else if (e.nc < LEN(e.c)) {
                struct pos p = clip(&e, (struct pos){ rnd(e.nl), rnd(20) });
                e.c[e.nc++] = (struct caret){ p, p, -1 };
                tidy(&e);
            }
            e.last -= 10 * (rnd(5) == 0);
            if (e.nc < 1 || e.nc > LEN(e.c)) bad = fail("number of cursors", seed, s);
            for (int i = 0; i < e.nc && !bad; i++)
                for (int j = 0; j < 2; j++) {
                    struct pos p = j ? e.c[i].a : e.c[i].p;
                    if (p.l < 0 || p.l >= e.nl || p.c < 0 || p.c > e.ln[p.l].n)
                        bad = fail("a cursor is outside of the text", seed, s);
                    else if (p.c < e.ln[p.l].n && ((u8)e.ln[p.l].s[p.c] & 0xC0) == 0x80)
                        bad = fail("a cursor is inside of a character", seed, s);
                }
            for (int i = 0; i < e.nl && !bad; i++)
                if (e.ln[i].n && memchr(e.ln[i].s, '\n', e.ln[i].n)) bad = fail("a line end inside of a line", seed, s);
            for (int i = 1; i < e.nc && !bad; i++)
                if (cmp(hi(&e.c[i - 1]), lo(&e.c[i])) > 0)
                    bad = fail(sfmt("cursors overlap after key %d (%c), modifiers %d, choice %d", u.key,
                                   u.ch < 128 && u.ch > 31 ? (int)u.ch : ' ', u.mods, k),
                        seed, s);
            if (!bad && rnd(6) == 0) {
                hl_all(&e);
                u8 *was = malloc(e.nl);
                for (int i = 0; i < e.nl; i++) was[i] = e.ln[i].st;
                e.hl_ok = 1;
                hl_all(&e);
                for (int i = 0; i < e.nl && !bad; i++)
                    if (was[i] != e.ln[i].st)
                        bad = fail(
                            sfmt("colours of line %d (%s): %d, should be %d", i + 1, e.lang->name, was[i], e.ln[i].st),
                            seed, s);
                free(was);
            }
            if (!bad && e.wrap && rnd(6) == 0)
                for (int i = 0; i < e.nl && !bad; i++)
                    if (e.ln[i].rows) {
                        int r = e.ln[i].rows;
                        e.ln[i].rows = 0;
                        if (rows(&e, i) != r) bad = fail("rows of a wrapped line", seed, s);
                    }
            if (e.nl > 5000) break;
        }
        if (bad) {
            ed_free(&e);
            free(cv.px);
            break;
        }
        int guard = 0;
        while (e.at < e.nu && guard++ < 100000) ed_undo(&e, true);
        char *last = ed_text(&e, NULL);
        guard = 0;
        while (e.at > 0 && guard++ < 100000) ed_undo(&e, false);
        char *first = ed_text(&e, NULL);
        if (strcmp(first, init)) bad = fail("undoing everything does not give back the first text", seed, -1);
        while (e.at < e.nu && guard++ < 200000) ed_undo(&e, true);
        char *again = ed_text(&e, NULL);
        if (strcmp(again, last)) bad = fail("redoing everything does not give back the last text", seed, -1);
        free(last);
        free(first);
        free(again);
        ed_free(&e);
        free(cv.px);
    }
    if (!bad) printf("edit: seeds %d to %d are fine\n", from, from + count - 1);
    return bad;
}
