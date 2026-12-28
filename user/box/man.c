// SPDX-License-Identifier: GPL-3.0-or-later
// man: the text of Vectra System Guide about a command. tools/mkguide.py describes the file.
#include "box.h"

static FILE *guide(void) {
    const char *s = getenv("AURA_SHARE");
    char *p = joinpath(s ? s : "/system/share", "guide");
    FILE *f = fopen(p, "r");
    if (!f) warn("%s", p);
    free(p);
    return f;
}

static int is_kind(const char *w) {  // the word after the name of an entry
    static const char *const K[] = { "shell", "code", "apps", "topic", "system", "users", "disks" };
    for (int i = 0; i < LEN(K); i++)
        if (!strcmp(w, K[i])) return 1;
    return 0;
}

static int width(const char *s) {  // on the screen
    int n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}

static void wrapped(
    FILE *o, const char *s, int left, int at, int w) {  // from column AT on, the next lines begin at LEFT
    int first = 1;
    while (*s) {
        int n = strcspn(s, " "), k = 0;
        for (int i = 0; i < n; i++) k += (s[i] & 0xC0) != 0x80;
        if (!first && at + 1 + k > w) {
            fprintf(o, "\n%*s", left, "");
            at = left;
        } else if (!first) {
            putc(' ', o);
            at++;
        }
        fwrite(s, 1, n, o);
        at += k;
        s += n + (s[n] == ' ');
        first = 0;
    }
    putc('\n', o);
}

static int entry(FILE *f, FILE *o, const char *name, int color) {
    const char *B = color ? "\033[1m" : "", *H = color ? "\033[1;34m" : "", *C = color ? "\033[36m" : "",
               *G = color ? "\033[32m" : "", *D = color ? "\033[2m" : "", *N = color ? "\033[0m" : "";
    int w = color ? MIN(term_width() - 2, 96) : 78, in = 0;
    char *b = NULL, group[80] = "", last = 0;
    size_t cap = 0;
    ssize_t n;
    rewind(f);
    while ((n = getline(&b, &cap, f)) > 0) {
        if (b[n - 1] == '\n') b[--n] = 0;
        if (*b == '#') {
            if (in) break;
            snprintf(group, sizeof(group), "%s", b + 2);
            continue;
        }
        if (*b == '@') {
            if (in) break;
            char *sp = strrchr(b, ' ');
            if (sp && is_kind(sp + 1)) *sp = 0;
            in = !strcasecmp(b + 1, name);
            if (in)
                fprintf(
                    o, "%s%s%s%*s%s%s%s\n\n", B, b + 1, N, MAX(2, w - width(b + 1) - width(group)), "", D, group, N);
            continue;
        }
        if (!in) continue;
        char *t = strchr(b, '\t');
        char kind = strchr("=:-*$>~", *b) && *b ? *b : 'p';
        if (kind == '*') kind = '-';
        if (kind != last) {
            const char *h = kind == ':' ? "Usage" : kind == '-' ? "Options and words" : kind == '$' ? "Examples" : NULL;
            if (kind == '-' && last == 'p' && !strchr(b, '-')) h = NULL;
            if (last && last != '=') putc('\n', o);
            if (h) fprintf(o, "%s%s%s\n", H, h, N);
        }
        if (t) *t++ = 0;
        switch (kind) {
        case '=':
            wrapped(o, b + 2, 0, 0, w);
            putc('\n', o);
            break;
        case ':':
            fputs("  ", o);
            wrapped(o, b + 2, 8, 2, w);
            break;
        case '-': {
            const char *k = *b == '*' ? b + 2 : b;
            int kw = width(k);
            fprintf(o, "  %s%s%s%*s", C, k, N, kw < 12 ? 13 - kw : 1, "");
            if (kw >= 22) fprintf(o, "\n%15s", "");
            wrapped(o, t ? t : "", 15, kw < 12 || kw >= 22 ? 15 : kw + 3, w);
            break;
        }
        case '$':
            fprintf(o, "  %s%s%s\n", G, b + 2 + (b[1] == '!'), N);
            if (t) {
                fputs("      ", o);
                wrapped(o, t, 6, 6, w);
            }
            break;
        case '>': fprintf(o, "  %s\n      %s%s%s\n", b + 2 + (b[1] == '!'), G, t ? t : "", N); break;
        case '~':
            fprintf(o, "%sSee also%s ", D, N);
            wrapped(o, b + 2, 2, 9, w);
            break;
        default: wrapped(o, b, 0, 0, w);
        }
        last = kind;
    }
    free(b);
    return in;
}

static int about(FILE *f, FILE *o, const char *word, int color) {  // -k: entries with this word
    char *b = NULL, name[80] = "", what[200] = "";
    size_t cap = 0;
    ssize_t n;
    int hits = 0, hit = 0;
    rewind(f);
    for (;;) {
        n = getline(&b, &cap, f);
        if (n <= 0 || *b == '@') {
            if (hit)
                fprintf(o, "%s%s%s%*s%s\n", color ? "\033[1m" : "", name, color ? "\033[0m" : "",
                    MAX(1, 16 - width(name)), "", what);
            hits += hit;
            hit = 0;
            if (n <= 0) break;
        }
        if (b[n - 1] == '\n') b[--n] = 0;
        if (*b == '@') {
            snprintf(name, sizeof(name), "%s", b + 1);
            char *sp = strrchr(name, ' ');
            if (sp && is_kind(sp + 1)) *sp = 0;
        }
        if (*b == '=') snprintf(what, sizeof(what), "%s", b + 2);
        if (*b != '#' && *b != '~' && strcasestr(b, word)) hit = 1;
    }
    free(b);
    return hits;
}

int man_main(int argc, char **argv) {
    int o, k = 0, bad = 0;
    while ((o = getopt(argc, argv, "k")) != -1)
        if (o == 'k') k = 1;
        else return usage();
    if (optind == argc) return usage();
    FILE *f = guide();
    if (!f) return 1;
    int color = isatty(1);
    char *text = NULL;
    size_t n = 0;
    FILE *out = open_memstream(&text, &n);
    for (int i = optind; i < argc; i++) {
        if (i > optind) fputs("\n", out);
        if (k ? about(f, out, argv[i], color) : entry(f, out, argv[i], color)) continue;
        bad = 1;
        fflush(out);
        warnx(k ? "nothing about '%s'" : "there is no page about '%s', try: man -k %s", argv[i], argv[i]);
    }
    fclose(out);
    fclose(f);
    if (!n) return 1;
    if (color && isatty(0)) {
        FILE *m = fmemopen(text, n, "r");
        page_text(m, argv[optind]);
    } else fwrite(text, 1, n, stdout);
    return bad;
}
