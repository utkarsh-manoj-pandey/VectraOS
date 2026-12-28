// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Image Studio: many pictures at once, in the window and as a command.
#include "imgstudio.h"

struct item {
    char *path;
    int state;  // 0 waits, 1 now, 2 done, 3 failed
    char note[160];
};
static struct {
    struct item *f;
    int n;
    int look, kind, quality, size, limit, small, strip;  // size: 0 as it is, 1 longest side, 2 part
    char side[8], part[8], dir[PATH_MAX], mark[80], suffix[32];
    int corner;
    struct task t;
    bool on;
    int at, good;
} B = { .kind = 1, .quality = 85, .side = "1600", .part = "50", .corner = 3, .suffix = "" };
static const int EK[] = { PO_PNG, PO_JPEG, PO_WEBP, PO_GIF, PO_TIFF, PO_BMP, PO_ICO };

void batch_add(const char *path) {
    struct stat st;
    if (B.on || stat(path, &st)) return;
    if (S_ISDIR(st.st_mode)) {  // all pictures in it
        struct dirent **e;
        int n = scandir(path, &e, NULL, alphasort);
        for (int i = 0; i < n; i++) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", path, e[i]->d_name);
            if (*e[i]->d_name != '.' && ext_in(p, PIX_EXTS) && !stat(p, &st) && S_ISREG(st.st_mode)) batch_add(p);
            free(e[i]);
        }
        if (n >= 0) free(e);
        return;
    }
    for (int i = 0; i < B.n; i++)
        if (!strcmp(B.f[i].path, path)) return;
    B.f = realloc(B.f, (B.n + 1) * sizeof(*B.f));
    B.f[B.n++] = (struct item){ .path = strdup(path) };
}

void batch_folder(const char *path) { snprintf(B.dir, sizeof(B.dir), "%s", path); }
bool batch_leave(void) { return !B.on; }

// one file from beginning to end; 0 or -1
static int one(const char *in, const char *out, int kind, const struct slook *look, int side, float part, int quality,
    const char *mark, int corner, volatile float *p, volatile bool *stop, char *err, int en) {
    size_t n;
    const void *d = file_map(in, &n);
    if (!d) return snprintf(err, en, "%s", strerror(errno)), -1;
    struct ssrc s;
    int r = -1, w, h;
    if (st_open(&s, d, n, err, en)) {
        struct sdoc k;
        st_fresh(&k);
        if (look) k.l = *look;
        st_out(&s, &k, &w, &h);
        float f = side ? MIN(1, (float)side / MAX(w, h)) : part;
        if (kind == PO_ICO) f = MIN(f, 256.f / MAX(w, h));
        if (f != 1) k.out_w = MAX(1, lroundf(w * f));
        if (mark && *mark) {
            float z = MAX(w, h) * .028f, m = z * .8f;
            struct sobj o = { .kind = SO_TEXT,
                .text = strdup(mark),
                .font = F_MED,
                .size = z,
                .alpha = .85f,
                .col = 0xFFFFFF,
                .shadow = true };
            is_fit_text(&o);
            o.x = corner & 1 ? w - o.w - m : m, o.y = corner & 2 ? h - o.h - m : m;
            st_add(&k, o);
        }
        st_out(&s, &k, &w, &h);
        r = st_save(
            &k, &s, out, kind, &(struct pohow){ .quality = quality, .alpha = kind != PO_BMP }, w, h, p, stop, err, en);
        st_wipe(&k), st_close(&s);
    }
    file_unmap(d, n);
    draw_done();
    return r;
}

static void name_for(char *o, int n, const char *dir, const char *in, const char *suffix, int kind) {
    const char *b = base_name(in), *dot = strrchr(b, '.');
    char name[300];
    snprintf(name, sizeof(name), "%.*s%s.%s", (int)MIN(dot && dot > b ? dot - b : (long)strlen(b), 200), b, suffix,
        po_ext(kind));
    snprintf(o, n, "%s/%s", dir, name);
    if (!access(o, F_OK)) snprintf(o, n, "%s", free_name(dir, name));
}

static struct slook chosen;
static bool has;

static void work(struct task *t) {
    for (B.at = 0; B.at < B.n && !t->stop; B.at++) {
        struct item *f = &B.f[B.at];
        char out[PATH_MAX], err[160] = "";
        f->state = 1, t->progress = 0;
        task_wake(t);
        name_for(out, sizeof(out), B.dir, f->path, B.suffix, EK[B.kind]);
        int r = one(f->path, out, EK[B.kind], has ? &chosen : NULL, B.size == 1 ? atoi(B.side) : 0,
            B.size == 2 ? clampf(atoi(B.part) / 100.f, .01f, 4) : 1, B.quality, B.mark, B.corner, &t->progress,
            &t->stop, err, sizeof(err));
        struct stat a, b;
        if (r) f->state = 3, snprintf(f->note, sizeof(f->note), "%s", err);
        else
            f->state = 2, B.good++, stat(f->path, &a), stat(out, &b),
            snprintf(f->note, sizeof(f->note), "%s, %s", base_name(out), size_str(b.st_size));
        task_wake(t);
    }
}

static void over_(struct task *t) {
    B.on = false;
    for (int i = 0; i < B.n; i++)
        if (B.f[i].state == 1) B.f[i].state = 0;
    say(B.good == B.n ? sfmt("%d picture%s saved in “%s”", B.good, B.good == 1 ? "" : "s", short_path(B.dir))
                      : sfmt("%d of %d pictures saved in “%s”", B.good, B.n, short_path(B.dir)),
        B.good < B.n && !t->stop);
}

static void go(void) {
    if (!*B.dir) snprintf(B.dir, sizeof(B.dir), "%s/Pictures/Studio", home_dir());
    if (mkdirs(B.dir) && access(B.dir, W_OK)) return say(sfmt("“%s” cannot be written to", short_path(B.dir)), true);
    struct sdoc f;
    st_fresh(&f);
    has = B.look > 0;
    chosen = f.l;
    if (B.look > 0 && B.look < ST_PRESETS) chosen.preset = B.look;
    else if (B.look >= ST_PRESETS && B.look - ST_PRESETS < I.nown) chosen = I.own[B.look - ST_PRESETS].l;
    for (int i = 0; i < B.n; i++) B.f[i].state = 0, *B.f[i].note = 0;
    B.on = true, B.good = 0;
    task_start(&B.t, work, over_, NULL);
}

void batch_view(struct ui *u, struct rect r) {
    static struct scroll sc;
    struct rect side = cut_right(&r, 330), top = inset2(cut_top(&r, 48), 16, 6);
    fill(u->c, side, T.side), fill(u->c, R(side.x, side.y, 1 / u->c->s, side.h), T.line);
    if (button(u, cut_left(&top, 150), "plus|Add pictures", 0) && !B.on) is_ask(ASK_BATCH);
    cut_left(&top, 8);
    if (B.n && !B.on && button(u, cut_left(&top, 120), "trash|Empty list", 0)) {
        for (int i = 0; i < B.n; i++) free(B.f[i].path);
        B.n = 0;
    }
    text_in(u->c, top, A_RIGHT, F_REG, T.fs, sfmt("%d picture%s", B.n, B.n == 1 ? "" : "s"), T.dim);
    struct rect in = scroll_begin(u, r, &sc);
    in = inset2(in, 16, 0);
    float y0 = in.y;
    in.h = 1e6f;
    if (!B.n) empty_state(u, r, "image", "No pictures yet", "Add pictures or drag files and folders into this window.");
    pix_thumb_tick();
    for (int i = 0; i < B.n; i++) {
        struct rect q = cut_top(&in, 50);
        if (q.y > r.y + r.h || q.y + q.h < r.y) continue;
        struct item *f = &B.f[i];
        struct stat st = { 0 };
        stat(f->path, &st);
        round_fill(u->c, inset2(q, 0, 2), T.rad_s, T.card);
        q = inset2(q, 8, 6);
        struct rect p = cut_left(&q, 50);
        struct image *m = pix_thumb(f->path, st.st_mtime, st.st_size);
        if (m) {
            float k = MIN(p.w / m->w, p.h / m->h);
            draw_image(u->c, m, center(p, m->w * k, m->h * k), 3, 1);
        } else file_icon(u->c, f->path, false, center(p, 30, 30));
        cut_left(&q, 10);
        struct rect e = cut_right(&q, 34);
        if (f->state == 1) spinner(u, center(e, 20, 20)), ui_wake(u, .05);
        else if (f->state)
            icon(u->c, f->state == 2 ? "check-circle" : "warning", center(e, 18, 18), f->state == 2 ? T.good : T.bad);
        else if (!B.on && icon_button(u, center(e, 28, 28), "close", "Take it off the list", B_GHOST)) {
            free(f->path), memmove(f, f + 1, (--B.n - i) * sizeof(*f));
            break;
        }
        text_in(u->c, cut_top(&q, q.h / 2), A_LEFT, F_MED, T.fs, base_name(f->path), T.text);
        text_in(
            u->c, q, A_LEFT, F_REG, T.fs - 1, *f->note ? f->note : size_str(st.st_size), f->state == 3 ? T.bad : T.dim);
    }
    scroll_end(u, r, &sc, in.y - y0 + 16);
    // what happens to them
    static char looks[1600], kinds[120];
    if (!*kinds)
        for (int i = 0; i < LEN(EK); i++)
            snprintf(kinds + strlen(kinds), sizeof(kinds) - strlen(kinds), "%s%s", i ? "|" : "", po_name(EK[i]));
    snprintf(looks, sizeof(looks), "As they are");
    for (int i = 1; i < ST_PRESETS + I.nown; i++)
        snprintf(looks + strlen(looks), sizeof(looks) - strlen(looks), "|%s",
            i < ST_PRESETS ? ST_PRESET[i] : I.own[i - ST_PRESETS].name);
    struct rect b = cut_bottom(&side, 64), s;
    side = inset2(side, 16, 12);
#define ROW(name) \
    (s = cut_top(&side, 36), text_in(u->c, cut_left(&s, 84), A_LEFT, F_REG, T.fs, name, T.dim), inset2(s, 0, 2))
    dropdown(u, ROW("Look"), looks, &B.look);
    segmented(u, ROW("Size"), "Same|Longest side|Part", &B.size);
    if (B.size) {
        struct rect q = ROW(B.size == 1 ? "Pixels" : "Percent");
        textbox(u, q, B.size == 1 ? B.side : B.part, 8, "", E_NUMBER);
        if (B.size == 1) caption(u, cut_top(&side, 20), "Smaller pictures stay as they are.", A_LEFT);
    }
    dropdown(u, ROW("Kind"), kinds, &B.kind);
    if (EK[B.kind] == PO_JPEG || EK[B.kind] == PO_WEBP) {
        struct rect q = ROW("Quality");
        float v = B.quality;
        text_in(u->c, cut_right(&q, 34), A_RIGHT, F_REG, T.fs, sfmt("%d", B.quality), T.text);
        if (slider(u, inset2(q, 0, 5), &v, 10, 100)) B.quality = lroundf(v);
    }
    textbox(u, ROW("Signature"), B.mark, sizeof(B.mark), "Text on every picture", 0);
    if (*B.mark) dropdown(u, ROW("Corner"), "Left, top|Right, top|Left, bottom|Right, bottom", &B.corner);
    textbox(u, ROW("Add to name"), B.suffix, sizeof(B.suffix), "for example -small", 0);
    if (button(u, ROW("Folder"), sfmt("folder|%s", *B.dir ? short_path(B.dir) : "~/Pictures/Studio"), B_LEFT) && !B.on)
        is_ask(ASK_FOLDER);
#undef ROW
    b = inset2(b, 16, 12);
    if (B.on) {
        struct rect c = cut_right(&b, 90);
        cut_right(&b, 10);
        progress(u, center(b, b.w, 8), (B.at + clampf(B.t.progress, 0, 1)) / MAX(B.n, 1));
        if (button(u, c, "stop|Stop", 0)) B.t.stop = true;
    } else if (button(u, b, "play|Start", B_PRIMARY | (B.n && !strchr(B.suffix, '/') ? 0 : B_OFF)) && B.n &&
        !strchr(B.suffix, '/'))
        go();
}

int batch_words(int argc, char **argv) {
    const char *to = NULL, *out = NULL, *look = NULL, *mark = NULL, *files[1000];
    int n = 0, side = 0, quality = 0, r = 0;
    float part = 1;
    bool any = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            printf(
                "usage: imgstudio [FILE]\n       imgstudio --many FILES…\n       imgstudio --to KIND [--look NAME] [--size PIXELS | --scale PERCENT] [--quality 1-100]\n                 [--text TEXT] [--out FOLDER] FILES…\n\nKINDS: png jpg webp gif tiff bmp ico tga ppm qoi\nLOOKS: ");
            for (int k = 1; k < ST_PRESETS + I.nown; k++)
                printf("%s%s", k > 1 ? ", " : "", k < ST_PRESETS ? ST_PRESET[k] : I.own[k - ST_PRESETS].name);
            return puts(""), 0;
        }
        if (strncmp(a, "--", 2)) {
            if (n < LEN(files)) files[n++] = a;
            continue;
        }
        if (!strcmp(a, "--many")) return -1;
        if (!v) return fprintf(stderr, "imgstudio: %s needs a value\n", a), 2;
        any = true, i++;
        if (!strcmp(a, "--to")) to = v;
        else if (!strcmp(a, "--look")) look = v;
        else if (!strcmp(a, "--size")) side = atoi(v);
        else if (!strcmp(a, "--scale")) part = atof(v) / 100;
        else if (!strcmp(a, "--quality")) quality = CLAMP(atoi(v), 1, 100);
        else if (!strcmp(a, "--text")) mark = v;
        else if (!strcmp(a, "--out")) out = v;
        else return fprintf(stderr, "imgstudio: unknown option %s, see imgstudio --help\n", a), 2;
    }
    if (!any) return -1;
    struct sdoc f;
    st_fresh(&f);
    if (look) {
        int k = 0;
        for (int i = 1; i < ST_PRESETS + I.nown; i++)
            if (!strcasecmp(look, i < ST_PRESETS ? ST_PRESET[i] : I.own[i - ST_PRESETS].name)) k = i;
        if (!k) return fprintf(stderr, "imgstudio: there is no look “%s”, see imgstudio --help\n", look), 2;
        if (k < ST_PRESETS) f.l.preset = k;
        else f.l = I.own[k - ST_PRESETS].l;
    }
    if (!n) return fprintf(stderr, "imgstudio: which pictures?\n"), 2;
    if (part <= 0 || part > 20 || side < 0) return fprintf(stderr, "imgstudio: this size is not possible\n"), 2;
    int kind = to ? po_kind(sfmt("x.%s", to)) : -1;
    if (to && kind < 0) return fprintf(stderr, "imgstudio: “%s” is no kind of picture that can be written\n", to), 2;
    if (out && mkdirs(out) && access(out, W_OK)) return fprintf(stderr, "imgstudio: %s: %s\n", out, strerror(errno)), 1;
    for (int i = 0; i < n; i++) {
        char p[PATH_MAX], err[200] = "", dir[PATH_MAX];
        int k = kind >= 0 ? kind : po_kind(files[i]) >= 0 ? po_kind(files[i]) : PO_PNG;
        const char *b = base_name(files[i]);
        snprintf(dir, sizeof(dir), "%s",
            out ? out
                : b > files[i] ? sfmt("%.*s", (int)(b - files[i] - 1), files[i])
                               : ".");
        name_for(p, sizeof(p), *dir ? dir : "/", files[i], "", k);
        if (one(files[i], p, k, look ? &f.l : NULL, side, part, quality, mark, 3, NULL, NULL, err, sizeof(err)))
            fprintf(stderr, "imgstudio: %s: %s\n", files[i], err), r = 1;
        else printf("%s\n", p);
    }
    return r;
}
