// SPDX-License-Identifier: GPL-3.0-or-later
// Presentations on the build machine: pictures of the templates, files there and back, damaged files, random changes
// with undo.
//   tools/dev/ctest.sh tests/deck_host.c look OUT.png [TEMPLATE] | designs OUT.png | shapes OUT.png [OUT.pptx] | slides
//   OUT.png FILE [COLUMNS ZOOM] | round [FILES…] | random SEED SECONDS | undo SEED SECONDS | save TEMPLATE OUT |
//   convert FILE OUT | pdf TEMPLATE|FILE OUT.pdf | fuzz SEED SECONDS FILES…
#include "deck.h"

static struct image *sheet(struct deck **d, int nd, int cols, float z) {
    int n = 0;
    for (int i = 0; i < nd; i++) n += (d[i]->ns + cols - 1) / cols;
    float w = d[0]->w * z, h = d[0]->h * z, g = 8;
    struct image *m = image_new(cols * (w + g) + g, n * (h + g) + g);
    struct canvas c = image_canvas(m, 1);
    clear(&c, RGB(0x808080));
    int row = 0;
    for (int i = 0; i < nd; i++) {
        for (int s = 0; s < d[i]->ns; s++) {
            if (s && s % cols == 0) row++;
            slide_draw(&c, d[i], d[i]->s[s], g + s % cols * (w + g), g + row * (h + g), z, DW_EDIT, NULL);
        }
        row++;
    }
    return m;
}

static struct deck *load(const char *p) {
    struct deck *d = deck_new(0);
    char err[200] = "";
    if (deck_load(d, p, err, sizeof(err))) {
        printf("%s: %s\n", p, err);
        deck_free(d);
        return NULL;
    }
    return d;
}

static struct image *shot(struct deck *d, int s, float z) {
    struct image *m = image_new(d->w * z, d->h * z);
    struct canvas c = image_canvas(m, 1);
    slide_draw(&c, d, d->s[s], 0, 0, z, DW_EDIT, NULL);
    return m;
}

static double apart(const struct image *a, const struct image *b) {
    if (a->w != b->w || a->h != b->h) return 999;
    double s = 0;
    for (int i = 0; i < a->w * a->h; i++)
        for (int k = 0; k < 24; k += 8) s += abs((int)(a->px[i] >> k & 255) - (int)(b->px[i] >> k & 255));
    return s / (a->w * a->h * 3.0);
}

// every slide has to look the same after saving and opening
static int compare(struct deck *a, struct deck *b, const char *name) {
    int bad = 0;
    if (a->ns != b->ns) {
        printf("%s: %d slides became %d\n", name, a->ns, b->ns);
        return 1;
    }
    for (int i = 0; i < a->ns; i++) {
        struct image *x = shot(a, i, 0.5f), *y = shot(b, i, 0.5f);
        double q = apart(x, y);
        if (q > 0.35) {
            char o[200];
            snprintf(o, sizeof(o), "build/dev/shots/round_%s_%d.png", base_name(name), i + 1);
            struct image *m = image_new(x->w * 2 + 6, x->h);
            struct canvas c = image_canvas(m, 1);
            draw_image(&c, x, R(0, 0, x->w, x->h), 0, 1);
            draw_image(&c, y, R(x->w + 6, 0, y->w, y->h), 0, 1);
            image_save_png(m, o);
            image_free(m);
            printf("%s: slide %d differs by %.2f, see %s\n", name, i + 1, q, o);
            bad++;
        }
        image_free(x);
        image_free(y);
        struct slide *s = a->s[i], *t = b->s[i];
        if (s->trans != t->trans || fabsf(s->stay - t->stay) > 0.01f || s->hidden != t->hidden ||
            !s->notes != !t->notes || (s->n != t->n)) {
            printf("%s: slide %d: transition %d/%d, stay %g/%g, hidden %d/%d, notes %d/%d, objects %d/%d\n", name,
                i + 1, s->trans, t->trans, s->stay, t->stay, s->hidden, t->hidden, !!s->notes, !!t->notes, s->n, t->n);
            bad++;
        }
    }
    return bad;
}

static int save(struct deck *d, const char *p) {
    char err[200];
    if (deck_save(d, p, err, sizeof(err))) {
        printf("%s: %s\n", p, err);
        return 1;
    }
    return 0;
}

static u32 rnd_;

static int rnd(int n) {
    rnd_ = rnd_ * 1103515245 + 12345;
    return (rnd_ >> 8) % n;
}

static float rf(float a, float b) { return a + (b - a) * rnd(10001) / 10000.0f; }
static color rc(struct deck *d) { return rnd(3) ? theme_color(d->dz, rnd(10)) : RGB(rnd(1 << 24)); }

static struct pict *picture(void) {
    static size_t n;
    static char *png;
    if (!png) {
        struct image *m = image_new(120, 80);
        for (int i = 0; i < 9600; i++)
            m->px[i] = RGB((i % 120 * 2) << 16 | (i / 120 * 3) << 8 | (i % 120 / 10 + i / 1200) % 2 * 200);
        char f[80];
        snprintf(f, sizeof(f), "build/dev/slides/pic_%d.png", getpid());
        image_save_png(m, f);
        png = read_file(f, &n);
        unlink(f);
    }
    return pict_new(png, n, "png");
}

static void words(struct deck *d, struct obj *o) {
    static const char *const W[] = { "Plan & <build>", "Größe", "zwölf 12", "\"quoted\"", "a\vb", "Ünïcödé €",
        "one two three four five six" };
    struct rdoc *t = o->t;
    int n = 1 + rnd(3);
    for (int i = 0; i < n; i++) {
        if (i) rd_insert(t, "\n", 1);
        rd_insert(t, W[rnd(LEN(W))], -1);
    }
    rd_select(t, (struct rpos){ rnd(t->np), 0 }, (struct rpos){ t->np - 1, t->p[t->np - 1]->n });
    struct cattr a = rd_look(t);
    if (rnd(2)) {
        a.fl ^= 1 << rnd(6);
        rd_chars(t, a.fl ^ rd_look(t).fl, a);
    }
    if (rnd(2)) {
        a.size = 20 + rnd(40);
        rd_chars(t, RC_SIZE, a);
    }
    if (rnd(2)) {
        a.col = rc(d);
        rd_chars(t, RC_COLOR, a);
    }
    if (!rnd(4)) {
        a.link = rd_link(t, rnd(2) ? "https://example.com/?a=1&b=2" : "#next");
        rd_chars(t, RC_LINK, a);
    }
    if (!rnd(4)) {
        a.hi = rc(d);
        rd_chars(t, RC_HI, a);
    }
    if (rnd(2)) rd_paras(t, RP_ALIGN, (struct pattr){ .align = rnd(4) });
    if (rnd(2)) rd_paras(t, RP_LIST, (struct pattr){ .list = rnd(3) });
    if (!rnd(3)) rd_paras(t, RP_INDENT, (struct pattr){ .left = 24 });
    if (!rnd(3)) rd_paras(t, RP_LINE, (struct pattr){ .line = 1.5f });
    if (!rnd(3)) rd_paras(t, RP_AFTER, (struct pattr){ .after = 8 });
    rd_ready(t);
}

static struct obj *thing(struct deck *d, struct slide *s) {
    int k = rnd(9);
    struct obj *o;
    float x = rf(0, 700), y = rf(0, 380), w = rf(60, 260), h = rf(50, 200);
    if (k == 0) {
        o = obj_new(OB_LINE);
        o->shape = rnd(3);
        line_set(o, (float[]){ x, y, rf(0, 900), rf(0, 500) });
        o->line = rc(d);
        o->lw = 1 + rnd(5);
        o->head = rnd(NAH);
        o->tail = rnd(NAH);
        o->dash = rnd(NDA);
    } else if (k == 1) {
        o = obj_new(OB_PIC);
        o->pic = picture();
        o->x = x;
        o->y = y;
        o->w = w;
        o->h = h;
        o->lw = 0;
        for (int i = 0; i < 4; i++)
            if (!rnd(3)) o->crop[i] = rf(0, 0.45f);
        if (rnd(3) == 0) { o->shape = SH_ELLIPSE; }
        if (rnd(3) == 0) o->op = 0.6f;
        if (!rnd(3)) {
            o->line = rc(d);
            o->lw = 2;
        }
    } else if (k == 2) {
        o = obj_new(OB_TABLE);
        o->x = x;
        o->y = y;
        o->w = w + 200;
        o->h = h;
        obj_table(d, s, o, 1 + rnd(5), 1 + rnd(5));
        for (int i = 0; i < o->t->np; i += 1 + rnd(3)) {
            o->t->c = o->t->a = (struct rpos){ i, 0 };
            rd_insert(o->t, rnd(2) ? "cell & more" : "12", -1);
        }
        for (int i = rnd(4); i > 0; i--) {
            static const u8 A[] = { RT_ROW_ABOVE, RT_ROW_BELOW, RT_COL_LEFT, RT_COL_RIGHT, RT_SHADE, RT_JOIN };
            int a = rnd(o->t->np), b = rnd(o->t->np);
            rd_select(o->t, (struct rpos){ a, 0 }, (struct rpos){ b, 0 });
            rd_table_do(o->t, A[rnd(LEN(A))], rc(d));
        }
        float sum = 0;
        for (int i = 0; i < o->t->tb[0].ncol; i++) sum += o->t->tb[0].w[i];
        rd_ready(o->t);
        o->w = o->t->pw = sum;
        o->t->stale = true;
        rd_layout(o->t);
        o->h = o->t->height;
    } else if (k == 3) {
        o = obj_new(OB_CHART);
        o->x = x;
        o->y = y;
        o->w = w + 200;
        o->h = h + 100;
        obj_chart(d, o, rnd(NCHART));
        if (rnd(2)) strcpy(o->ch->title, "Income & costs");
        o->ch->legend = rnd(2);
        o->ch->labels = rnd(2);
        if (o->ch->kind <= CH_BAR || o->ch->kind == CH_AREA) o->ch->stacked = rnd(2);
        if (o->ch->kind == CH_LINE) o->ch->smooth = rnd(2);
        if (o->ch->kind < CH_PIE && !rnd(3)) strcpy(o->ch->xt, "below"), strcpy(o->ch->yt, "beside");
    } else {
        o = obj_text(d, s, OB_BOX);
        o->shape = rnd(NSHAPE - 1);
        memcpy(o->adj, SHAPES[o->shape].a, sizeof(o->adj));
        o->x = x;
        o->y = y;
        o->w = w;
        o->h = h;
        if (rnd(4)) o->fill = rc(d);
        if (o->fill && !rnd(3)) {
            o->fill2 = rc(d);
            o->gdir = rnd(8) * 45;
        }
        o->lw = rnd(4);
        if (o->lw && rnd(2)) o->line = rc(d);
        else o->lw = 0;
        o->dash = o->line ? rnd(NDA) : 0;
        if (!rnd(3)) o->rot = rnd(24) * 15;
        o->mx = !rnd(4);
        o->shadow = !rnd(4);
        o->va = rnd(3);
        o->fit = rnd(2) ? FIT_SHRINK : FIT_NONE;
        if (o->fill) o->t->ink = on_color(o->fill);
        float kx, ky;
        if (rnd(2) && shape_knob(o, &kx, &ky)) shape_knob_to(o, kx + rf(-15, 15), ky + rf(-15, 15));
        if (o->shape == SH_ARC) o->fill = o->fill2 = 0;
        if (rnd(4) || (!o->fill && !o->line)) words(d, o);
    }
    if (!rnd(6)) strcpy(o->link, rnd(2) ? "https://example.com/a?b=1&c=2" : "#last");
    if (!rnd(6)) strcpy(o->alt, "A \"picture\" & more");
    return o;
}

static struct deck *random_deck(void) {
    struct deck *d = deck_new(rnd(ndesigns()));
    int n = 1 + rnd(3);
    if (!rnd(4)) deck_resize(d, 720, 540);
    while (d->ns < n) slide_put(d, d->ns, slide_new(d, rnd(d->dz->nl)));
    d->numbers = rnd(2);
    if (rnd(2)) strcpy(d->foot, "Below & beside");
    for (int i = 0; i < n; i++) {
        struct slide *s = d->s[i];
        if (!rnd(3)) {
            s->own_bg = true;
            s->bg = (struct bground){ rc(d), rnd(2) ? rc(d) : 0, rnd(8) * 45, NULL };
            if (!rnd(3)) s->bg = (struct bground){ .pic = picture() };
        }
        for (int k = 0; k < s->n; k++) {
            struct obj *o = s->o[k];
            if (o->role == RO_PIC && rnd(2)) {
                o->pic = picture();
                o->kind = OB_PIC;
            } else if (o->t && o->role != RO_PIC && rnd(2)) words(d, o);
            if (!rnd(5)) {
                o->x += 20;
                o->y += 12;
                o->own = true;
            }
        }
        for (int k = rnd(5); k > 0; k--) obj_add(s, thing(d, s));
        if (!rnd(3)) {
            s->notes = notes_new();
            rd_insert(s->notes, "Say this\nand that", -1);
            rd_ready(s->notes);
        }
        s->trans = rnd(NTR);
        s->tsec = 0.5f;
        s->stay = rnd(2) * 3;
    }
    return d;
}

static u64 state(struct deck *d) {
    u64 q = 1469598103934665603ull;
    for (int i = 0; i < d->ns; i++) {
        struct image *m = shot(d, i, 0.12f);
        for (int k = 0; k < m->w * m->h; k++) q = (q ^ m->px[k]) * 1099511628211ull;
        image_free(m);
        q = (q ^ (u64)d->s[i]->uid ^ (u64)d->s[i]->n << 32 ^ (u64)d->s[i]->trans << 48) * 1099511628211ull;
    }
    return q ^ (u64)d->numbers ^ (u64)lroundf(d->w) << 20;
}

static void random_change(struct deck *d) {
    int i = d->cur = rnd(d->ns);
    switch (rnd(16)) {
    case 0: slide_put(d, i, slide_new(d, rnd(d->dz->nl))); break;
    case 1:
        if (d->ns > 1) slide_drop(d, i);
        break;
    case 2: slide_move(d, i, rnd(d->ns)); break;
    case 3: {
        struct slide *s = slide_copy(d->s[i]);
        s->uid = new_uid();
        slide_put(d, i + 1, s);
        break;
    }
    case 4: slide_layout(d, i, rnd(d->dz->nl)); break;
    case 5:
        if (!rnd(3)) deck_design(d, design_new(rnd(ndesigns()), d->w, d->h));
        break;
    case 6:
        if (!rnd(4)) deck_resize(d, rnd(2) ? 720 : 960, 540);
        break;
    case 7: d->numbers = !d->numbers; break;
    case 8: own_slide(d, i)->trans = rnd(NTR); break;
    case 9:
    case 10:
    case 11: {
        struct slide *s = own_slide(d, i);
        if (s->n < 9) obj_add(s, thing(d, s));
        break;
    }
    default: {
        if (!d->s[i]->n) break;
        int k = rnd(d->s[i]->n);
        struct obj *o = own_obj(d, i, k);
        switch (rnd(5)) {
        case 0:
            o->x += rf(-40, 40);
            o->y += rf(-40, 40);
            break;
        case 1: obj_size(o, rf(40, 400), rf(30, 300)); break;
        case 2:
            if (o->kind == OB_BOX) o->fill = rc(d);
            break;
        case 3:
            if (o->t && o->kind == OB_BOX && o->role != RO_PIC) words(d, o);
            break;
        default: {
            struct slide *s = own_slide(d, i);
            obj_free(s->o[k]);
            memmove(s->o + k, s->o + k + 1, (--s->n - k) * sizeof(*s->o));
        }
        }
    }
    }
}

int main(int argc, char **argv) {
    prefs_load();
    const char *what = argc > 1 ? argv[1] : "";
    if (!strcmp(what, "slides")) {
        struct deck *d = load(argv[3]);
        if (!d) return 1;
        printf("%d slides, %d layouts, design %s, lost %d\n", d->ns, d->dz->nl, d->dz->name, d->lost);
        image_save_png(sheet(&d, 1, argc > 4 ? atoi(argv[4]) : 4, argc > 5 ? atof(argv[5]) : 0.42f), argv[2]);
        return 0;
    }
    if (!strcmp(what, "each")) {
        struct deck *d = load(argv[5]);
        if (!d) return 1;
        for (int i = 0; i < MIN(d->ns, atoi(argv[4])); i++)
            image_save_png(shot(d, i, atof(argv[3]) / d->w), sfmt("%s%03d.png", argv[2], i));
        printf("lost %d", d->lost);
        return 0;
    }
    if (!strcmp(what, "save")) return save(template_deck(atoi(argv[2])), argv[3]);
    if (!strcmp(what, "convert")) {
        struct deck *d = load(argv[2]);
        return !d || save(d, argv[3]);
    }
    if (!strcmp(what, "round")) {
        int bad = 0;
        for (int i = 2; i < argc || (argc < 3 && i < ntemplates() + ndesigns() + 2); i++) {
            char tmp[300], name[80];
            struct deck *a;
            if (argc < 3) {
                int k = i - 2 - ntemplates();
                snprintf(name, sizeof(name), "%s%d", k < 0 ? "template" : "design", k < 0 ? i - 2 : k);
                a = k < 0 ? template_deck(i - 2) : deck_new(k);
                for (int l = 1; k >= 0 && l < a->dz->nl; l++) slide_put(a, l, slide_new(a, l));
                if (k >= 0) {
                    a->numbers = true;
                    strcpy(a->foot, "Below & beside");
                } else
                    for (int l = 0; l < a->ns; l++) {
                        a->s[l]->trans = l % NTR;
                        a->s[l]->stay = l & 1 ? 2.5f : 0;
                        a->s[l]->hidden = l == 3;
                    }
            } else {
                snprintf(name, sizeof(name), "%s", argv[i]);
                a = load(argv[i]);
                if (!a) {
                    bad++;
                    continue;
                }
            }
            snprintf(tmp, sizeof(tmp), "build/dev/slides/round_%d.pptx", getpid());
            struct deck *b = save(a, tmp) ? NULL : load(tmp);
            int k = b ? compare(a, b, name) : 1;
            printf("%s %s, %d slides, lost %d\n", k ? "FAIL" : "ok  ", name, a->ns, a->lost);
            bad += k > 0;
            deck_free(a);
            deck_free(b);
            unlink(tmp);
        }
        return bad > 0;
    }
    if (!strcmp(what, "random")) {
        int seed = atoi(argv[2]), n = 0, bad = 0;
        for (double end = now_s() + atof(argv[3]); now_s() < end && bad < 8; n++) {
            rnd_ = seed + n;
            struct deck *a = random_deck();
            char tmp[80], name[40];
            snprintf(tmp, sizeof(tmp), "build/dev/slides/random_%d.pptx", getpid());
            snprintf(name, sizeof(name), "random%d", seed + n);
            struct deck *b = save(a, tmp) ? NULL : load(tmp);
            bad += !b || compare(a, b, name);
            deck_free(a);
            deck_free(b);
            unlink(tmp);
        }
        printf("%d random presentations, %d differ after saving and opening\n", n, bad);
        return bad > 0;
    }
    if (!strcmp(what, "undo")) {  // whatever happens: every state comes back when it is undone and done again
        rnd_ = atoi(argv[2]);
        int decks = 0, steps = 0;
        for (double end = now_s() + atof(argv[3]); now_s() < end; decks++) {
            struct deck *d = random_deck();
            deck_ready(d);
            u64 was[60];
            int at = 0, top = 0;
            was[0] = state(d);
            for (int i = 0; i < 40; i++, steps++) {
                if (rnd(3) || !at) {
                    deck_begin(d);
                    random_change(d);
                    was[++at] = state(d);
                    top = at;
                } else {
                    bool redo = at < top && rnd(2);
                    if (!deck_undo(d, redo)) {
                        printf("nothing to undo\n");
                        return 1;
                    }
                    at += redo ? 1 : -1;
                    if (state(d) != was[at]) {
                        printf("deck %d, step %d: state %d of %d looks different after %s\n", decks, i, at, top,
                            redo ? "redo" : "undo");
                        return 1;
                    }
                }
            }
            while (at) {
                deck_undo(d, false);
                if (state(d) != was[--at]) {
                    printf("deck %d: state %d looks different at the end\n", decks, at);
                    return 1;
                }
            }
            while (at < top) {
                deck_undo(d, true);
                if (state(d) != was[++at]) {
                    printf("deck %d: state %d looks different when done again\n", decks, at);
                    return 1;
                }
            }
            deck_free(d);
        }
        printf("%d presentations, %d steps, all come back\n", decks, steps);
        return 0;
    }
    if (!strcmp(what, "pdf")) {
        struct deck *d = atoi(argv[2]) || !strcmp(argv[2], "0") ? template_deck(atoi(argv[2])) : load(argv[2]);
        return !d || deck_pdf(d, argv[3]);
    }
    if (!strcmp(what, "fuzz")) {
        rnd_ = atoi(argv[2]);
        double end = now_s() + atof(argv[3]);
        int n = 0;
        for (; now_s() < end; n++) {
            size_t len;
            char *b = read_file(argv[4 + rnd(argc - 4)], &len);
            struct zipf *z = zip_open(b, len);
            struct zipw *w = zip_new();
            int parts = 0;
            while (zip_name(z, parts)) parts++;
            int hit = rnd(parts), hit2 = rnd(parts);
            for (int i = 0; i < parts; i++) {
                char nm[300];
                snprintf(nm, sizeof(nm), "%s", zip_name(z, i));
                size_t m;
                char *p = zip_get(z, nm, &m);
                if (!p) continue;
                bool xml = strstr(nm, ".xml") != NULL;
                if ((i == hit || i == hit2 || !rnd(6)) && m > 20 && (xml || !rnd(4)))
                    for (int k = 1 + rnd(12); k > 0; k--) {
                        int at = rnd(m - 10);
                        switch (rnd(6)) {
                        case 0: p[at] = rnd(256); break;
                        case 1: {
                            char *q = memchr(p + at, '"', m - at);
                            if (q && q + 1 < p + m && isdigit((u8)q[1])) q[1] = "0123456789-"[rnd(11)];
                            break;
                        }
                        case 2: {
                            int l = MIN(rnd(200), (int)m - at);
                            memset(p + at, ' ', l);
                            break;
                        }
                        case 3: {
                            int f = rnd(m - 10), l = MIN(rnd(300), MIN((int)m - at, (int)m - f));
                            memmove(p + at, p + f, l);
                            break;
                        }
                        case 4: {
                            char *q = memchr(p + at, '"', m - at);
                            if (q && q + 9 < p + m) memcpy(q + 1, "99999999", 8);
                            break;
                        }
                        default: {
                            char *q = memchr(p + at, '<', m - at);
                            if (q && q + 2 < p + m) q[1] = '/';
                            break;
                        }
                        }
                    }
                zip_put(w, nm, p, m, false);
                free(p);
            }
            char tmp[80];
            snprintf(tmp, sizeof(tmp), "build/dev/slides/fuzz_%d.pptx", getpid());
            zip_write(w, tmp);
            zip_close(z);
            free(b);
            struct deck *d = deck_new(0);
            char err[200];
            if (!deck_load(d, tmp, err, sizeof(err))) {
                for (int i = 0; i < MIN(d->ns, 12); i++) image_free(shot(d, i, 0.25f));
                if (!rnd(4)) {
                    char o[80];
                    snprintf(o, sizeof(o), "build/dev/slides/fuzz_%d_o.pptx", getpid());
                    deck_save(d, o, err, sizeof(err));
                    struct deck *e = deck_new(0);
                    if (deck_load(e, o, err, sizeof(err))) {
                        printf("own file refused: %s\n", err);
                        return 1;
                    }
                    deck_free(e);
                }
            }
            deck_free(d);
        }
        printf("%d damaged files\n", n);
        return 0;
    }
    if (!strcmp(what, "look")) {
        struct deck *d[32];
        int n = 0;
        if (argc > 3) d[n++] = template_deck(atoi(argv[3]));
        else
            for (; n < ntemplates(); n++) d[n] = template_deck(n);
        image_save_png(sheet(d, n, 7, argc > 3 ? 0.6f : 0.28f), argv[2]);
        return 0;
    }
    if (!strcmp(what, "designs")) {
        struct deck *d[32];
        int n = 0;
        for (; n < ndesigns(); n++) {
            d[n] = deck_new(n);
            for (int i = 1; i < d[n]->dz->nl; i++) slide_put(d[n], i, slide_new(d[n], i));
            d[n]->numbers = true;
            strcpy(d[n]->foot, "Footer");
        }
        image_save_png(sheet(d, n, 8, 0.25f), argv[2]);
        return 0;
    }
    if (!strcmp(what, "shapes")) {
        struct deck *d = deck_new(0);
        struct slide *s = d->s[0];
        while (s->n) obj_free(s->o[--s->n]);
        s->lay = 7;
        for (int i = 0; i < NSHAPE - 1; i++) {
            struct obj *o = obj_text(d, s, OB_BOX);
            o->shape = i;
            memcpy(o->adj, SHAPES[i].a, sizeof(o->adj));
            o->x = 20 + i % 10 * 94;
            o->y = 20 + i / 10 * 100;
            o->w = 78;
            o->h = 74;
            o->fill = d->dz->ac[i % 6];
            o->line = d->dz->ink;
            o->lw = 1;
            o->va = VA_M;
            o->fit = FIT_SHRINK;
            o->t->st[0].c.size = 24;
            o->t->p[0]->r[0].a.size = 24;
            o->t->p[0]->a.align = A_CENTER;
            rp_add(o->t->p[0], "Text", -1, o->t->p[0]->r[0].a);
            o->t->stale = true;
            if (i > 19) {
                o->rot = 20;
                o->mx = i & 1;
            }
            o->shadow = i > 29;
            obj_add(s, o);
        }
        for (int k = 0; k < 3; k++)
            for (int j = 0; j < 4; j++) {
                struct obj *o = obj_new(OB_LINE);
                o->shape = k;
                line_set(o,
                    (float[]){ 40 + k * 300 + j * 60, 430 + (j & 1) * 80, 90 + k * 300 + j * 60 + j * 10,
                        510 - (j & 1) * 80 });
                o->line = d->dz->ink;
                o->lw = 1 + j;
                o->tail = j + 1;
                o->head = 4 - j;
                o->dash = j;
                obj_add(s, o);
            }
        image_save_png(sheet(&d, 1, 1, 1.5f), argv[2]);
        return argc > 3 && save(d, argv[3]);
    }
    return 1;
}
