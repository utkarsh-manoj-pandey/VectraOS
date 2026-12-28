// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Converter: documents of one kind become documents of another kind. The window starts this program once more
// for every file, so that memory comes back after each one and a broken file cannot take the window with it.
#include "convert.h"

int app_converter_window(int argc, char **argv);  // convwin.c

static bool talk;  // for the window: lines with one letter in front

static void tell(float part, const char *what) {
    (void)what;
    printf("P %d\n", (int)(part * 1000));
    fflush(stdout);
}

static int usage(void) {
    fprintf(stderr,
        "usage: converter [FILE...]                       opens the window\n"
        "       converter --to KIND [OPTIONS] FILE...\n"
        "kinds: ");
    for (int i = 0; i < NCK; i++) fprintf(stderr, "%s%s", i ? " " : "", CKIND[i].ext);
    fprintf(stderr,
        "\n  --out FILE       where to (a folder for several files)\n"
        "  --join           all files become one\n"
        "  --pages A-B      only these pages of a PDF file\n"
        "  --password WORD  of a PDF file\n"
        "  --tables         only tables, each on a sheet or in a file of its own\n"
        "  --notes          the notes of slides too\n"
        "  --exact          PDF pages stay as they look\n"
        "  --dpi N          size of pictures, 150\n"
        "  --quality N      of JPEG pictures, 1 to 100\n"
        "  --paper NAME     a4, letter or picture: pages for pictures\n");
    return 2;
}

static void target(char *o, int n, const char *in, const char *out, int kind, bool many) {
    struct stat st;
    char name[300], dir[PATH_MAX];
    bool folder = out && (many || (*out && out[strlen(out) - 1] == '/') || (!stat(out, &st) && S_ISDIR(st.st_mode)));
    if (out && !folder) {
        snprintf(o, n, "%s", out);
        return;
    }
    snprintf(name, sizeof(name) - 8, "%s", base_name(in));
    char *dot = strrchr(name, '.');
    if (dot && dot > name) *dot = 0;
    strcat(name, ".");
    strcat(name, CKIND[kind].ext);
    if (folder) {
        mkdir(out, 0777);
        snprintf(dir, sizeof(dir), "%s", out);
        int l = strlen(dir);
        while (l > 1 && dir[l - 1] == '/') dir[--l] = 0;
    } else {
        snprintf(dir, sizeof(dir), "%s", in);
        char *s = strrchr(dir, '/');
        if (s == dir) s[1] = 0;
        else if (s) *s = 0;
        else strcpy(dir, ".");
    }
    snprintf(o, n, "%s", free_name(dir, name));
}

static int command(int argc, char **argv) {
    struct cvopt op = { 0 };
    int kind = -1, nf = 0, bad = 0;
    const char *out = NULL;
    char **f = calloc(argc, sizeof(*f));
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strncmp(a, "--", 2) || !a[2]) {
            if (strcmp(a, "--")) f[nf++] = argv[i];
            else
                while (++i < argc) f[nf++] = argv[i];
            continue;
        }
        a += 2;
        if (!strcmp(a, "join")) op.one = true;
        else if (!strcmp(a, "tables")) op.alone = true;
        else if (!strcmp(a, "notes")) op.notes = true;
        else if (!strcmp(a, "exact")) op.exact = true;
        else if (!strcmp(a, "talk")) talk = true;
        else if (!v) return free(f), usage();
        else {
            i++;
            if (!strcmp(a, "to")) kind = ck_of(v);
            else if (!strcmp(a, "out")) out = v;
            else if (!strcmp(a, "password")) snprintf(op.pw, sizeof(op.pw), "%s", v);
            else if (!strcmp(a, "dpi")) op.dpi = CLAMP(atoi(v), 20, 600);
            else if (!strcmp(a, "quality")) op.quality = CLAMP(atoi(v), 1, 100);
            else if (!strcmp(a, "design")) op.design = atoi(v);
            else if (!strcmp(a, "paper")) op.paper = !strcasecmp(v, "letter") ? 2 : !strcasecmp(v, "picture") ? 1 : 0;
            else if (!strcmp(a, "pages")) {
                op.from = atoi(v);
                const char *d = strchr(v, '-');
                op.to = !d ? op.from : d[1] ? atoi(d + 1) : 1 << 30;
                op.from = MAX(op.from, 1);
            } else return free(f), usage();
        }
    }
    if (kind < 0 || !nf) return free(f), usage();
    if (talk) cv_tell = tell;
    for (int i = 0; i < nf; i += op.one ? nf : 1) {
        char to[PATH_MAX], err[400] = "";
        struct str made = { 0 }, notes = { 0 };
        target(to, sizeof(to), f[i], out, kind, nf > 1 && !op.one);
        int r = cv_run(f + i, op.one ? nf : 1, to, kind, &op, &made, &notes, err, sizeof(err));
        for (char *p = notes.b; p && *p;) {
            int n = strcspn(p, "\n");
            fprintf(talk ? stdout : stderr, talk ? "N %.*s\n" : "converter: %.*s\n", n, p);
            p += n + (p[n] != 0);
        }
        for (char *p = made.b; p && *p && !r;) {
            int n = strcspn(p, "\n");
            printf(talk ? "F %.*s\n" : "%.*s\n", n, p);
            p += n + (p[n] != 0);
        }
        if (r) {
            bad = 1;
            if (talk) printf("E %s\n", err);
            else fprintf(stderr, "converter: %s: %s\n", base_name(f[i]), err);
        }
        fflush(stdout);
        free(made.b);
        free(notes.b);
    }
    free(f);
    return bad;
}

int app_converter(int argc, char **argv) {
    prefs_load();
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--to") || !strcmp(argv[i], "--help")) return command(argc, argv);
    return app_converter_window(argc, argv);
}
