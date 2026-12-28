// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Video Studio: the lists on the left, and on the right everything about the chosen clip, title, picture or
// sound.
#include "vidwin.h"

// ---- parts
// -------------------------------------------------------------------------------------------------------------------------
static bool bar_(
    struct ui *u, struct rect *r, const char *name, float *v, float lo, float hi, float zero, const char *shown) {
    struct rect a = cut_top(r, 20), b = cut_top(r, 22);
    float was = *v;
    NOTE("value\t%s", name);
    int h = ui_hit(u, ptr_id(u, (const char *)v + 1), a);
    text_in(u->c, a, A_LEFT, F_REG, T.fs - .5f, name, h & H_HOVER ? T.text : T.dim);
    text_in(u->c, a, A_RIGHT, F_REG, T.fs - 1, shown ? shown : sfmt(lo < 0 && was > 0 ? "+%.0f" : "%.0f", was * 100),
        fabsf(was - zero) > .004f ? T.accent : T.faint);
    bool ch = slider(u, inset2(b, 0, 2), v, lo, hi);
    if (h & H_DBL) *v = zero, ch = true;
    if (ch && fabsf(*v - zero) < (hi - lo) * .012f) *v = zero;
    if (!ch || *v == was) return false;
    float now = *v;
    *v = was, vs_keep(v), *v = now, vs_changed();
    return true;
}
#define BAR(name, v, lo, hi) bar_(u, r, name, v, lo, hi, 0, NULL)

static void title(struct ui *u, struct rect *r, const char *s) {
    cut_top(r, 8), text_in(u->c, cut_top(r, 24), A_LEFT, F_MED, T.fs, s, T.text);
}
static void hint(struct ui *u, struct rect *r, const char *s) {
    float h = text_wrap(NULL, R(0, 0, r->w, 999), A_LEFT, F_REG, T.fs - 1, s, T.dim);
    text_wrap(u->c, cut_top(r, h + 6), A_LEFT, F_REG, T.fs - 1, s, T.dim);
}

static bool tick(struct ui *u, struct rect *r, const char *name, bool *v) {
    int k = *v;
    if (!checkbox(u, cut_top(r, 28), name, &k)) return false;
    vs_keep(NULL), *v = k, vs_changed();
    return true;
}

static struct rect cell(struct rect *r, int cols, float h, int i) {
    static struct rect row;
    if (i % cols == 0) row = cut_top(r, h + 6);
    float w = (r->w - (cols - 1) * 6) / cols;
    return R(row.x + (i % cols) * (w + 6), row.y, w, h);
}

static bool colour(struct ui *u, struct rect *r, const char *name, u32 *v, bool none, int slot) {
    static color c[8];
    c[slot] = *v || !none ? RGB(*v & 0xFFFFFF) : 0;
    if (!color_row(u, r, name, &c[slot], none)) return false;
    vs_keep(v), *v = c[slot] ? (none ? 0xFF000000 : 0) | (c[slot] & 0xFFFFFF) : 0, vs_changed();
    return true;
}

static bool seconds(struct ui *u, struct rect *r, const char *name, float *v, float most) {
    return bar_(u, r, name, v, 0, most, 0, sfmt("%.1f s", *v));
}

// ---- left: files and titles
// -----------------------------------------------------------------------------------------------------------
static const char *const STYLE[] = { "Title", "Large title", "Name below", "Caption", "In a box", "Credits",
    "Typewriter", "Outlined" };

void vs_title(int s) {
    struct vitem t = { .id = vid_id(),
        .kind = VI_TITLE,
        .src = -1,
        .at = V.t,
        .len = s == 5 ? 10 : 4,
        .volume = 1,
        .speed = 1,
        .font = F_BOLD,
        .align = A_CENTER,
        .size = 84,
        .col = 0xFFFFFF,
        .shadow = true,
        .x = .5f,
        .y = .5f,
        .w = .5f,
        .alpha = 1,
        .come = VA_FADE,
        .go = VA_FADE,
        .come_s = .5f,
        .go_s = .5f };
    snprintf(t.text, sizeof(t.text), "%s",
        s == 2       ? "Name\nWhat they do"
            : s == 3 ? "What is being said"
            : s == 5 ? "Directed by\nName\n\nMusic\nName\n\nThank you for watching"
                     : "Title");
    if (s == 1) t.size = 190, t.come = VA_GROW;
    if (s == 2)
        t.size = 56, t.x = .2f, t.y = .82f, t.align = A_LEFT, t.back = 0xFF1B2A49, t.shadow = false, t.come = VA_LEFT,
        t.go = VA_LEFT;
    if (s == 3) t.size = 52, t.y = .9f, t.font = F_MED, t.edge = true, t.come = t.go = VA_NONE;
    if (s == 4) t.back = 0xFFFFC53D, t.col = 0x1B1E27, t.shadow = false, t.come = VA_UP;
    if (s == 5) t.size = 64, t.font = F_MED, t.roll = true, t.come = t.go = VA_NONE;
    if (s == 6) t.font = F_MONOBOLD, t.come = VA_TYPE, t.come_s = 1.5f;
    if (s == 7) t.size = 140, t.edge = true, t.edge_c = 0xE5484D, t.shadow = false;
    vs_keep(NULL), vid_add(V.p, t), vs_choose(-1, V.p->ni - 1), vs_changed();
    if (!V.playing) vs_seek(t.at + (t.roll ? 3 : t.come ? t.come_s + .05 : .05), false);  // so that it is seen
}

static void files(struct ui *u, struct rect r) {
    static struct scroll sc;
    struct rect t = cut_top(&r, 38);
    if (button(u, inset2(t, 0, 2), "plus|Films, pictures, sounds", B_PRIMARY)) vs_ask(VS_ADD);
    struct rect b = cut_bottom(&r, 36);
    if (button(u, inset2(b, 0, 2), "palette|Plain colour", 0)) {
        vs_keep(NULL);
        int at = V.sel >= 0 ? V.sel + 1 : V.p->nc;
        vid_put(V.p, at, vid_clip(-1)), vs_choose(at, -1), V.part = VP_CLIP, vs_changed();
    }
    cut_top(&r, 4);
    struct rect in = scroll_begin(u, r, &sc);
    float y0 = in.y;
    static int of = -1;
    if (!nvm) hint(u, &in, "Everything that is opened stands here. A click on + puts it at the end of the film.");
    for (int i = 0; i < nvm; i++) {
        struct vmedia *m = VM[i];
        struct rect q = cut_top(&in, 50), p = q;
        NOTE("file\t%s", base_name(m->path));
        int h = ui_hit(u, ui_id(u, "media", i, 0), q);
        if (h & H_HOVER) round_fill(u->c, q, 6, T.hover);
        struct rect im = inset(cut_left(&p, 72), 5);
        round_fill(u->c, im, 4, T.field);
        const struct image *t = m->kind == VM_SOUND || m->gone ? NULL : vs_thumb(i, MIN(1, m->secs / 3), 4);
        if (t) draw_image(u->c, t, im, 4, 1);
        else
            icon(u->c,
                m->kind == VM_SOUND     ? "music"
                    : m->kind == VM_PIC ? "image"
                                        : "video",
                center(im, 20, 20), T.dim);
        struct rect plus = center(cut_right(&p, 32), 26, 26);
        struct box old = clip_to(u->c, p);
        text(u->c, F_MED, T.fs - 1, p.x + 2, p.y + 7, base_name(m->path), m->gone ? T.bad : T.text);
        text(u->c, F_REG, T.fs - 2.5f, p.x + 2, p.y + 26,
            m->gone                 ? "The file is gone"
                : m->kind == VM_PIC ? m->what
                                    : sfmt("%d:%02d%s", (int)m->secs / 60, (int)m->secs % 60,
                                          m->kind == VM_FILM ? sfmt(", %d × %d", m->w, m->h) : ""),
            T.dim);
        u->c->clip = old;
        if (icon_button(u, plus, "plus", m->kind == VM_SOUND ? "Into the film, from here on" : "To the end of the film",
                B_SMALL))
            vs_use(i, m->kind == VM_SOUND ? VS_HERE : VS_END);
        tooltip(u, q, m->what);
        if (h & H_DBL) vs_use(i, m->kind == VM_SOUND ? VS_HERE : VS_END);
        if (h & H_RCLICK) of = i, menu_open(u, "vs-media");
    }
    scroll_end(u, r, &sc, in.y - y0 + 8);
    int k = menu(
        u, "vs-media", "plus:To the end of the film|arrow-down:Here|layers:Over the film|-|external:Show the file");
    if (k >= 0 && of >= 0 && of < nvm) {
        if (k < 3) vs_use(of, k == 0 ? VS_END : k == 1 ? VS_HERE : VS_OVER);
        if (k == 4) launch(sfmt("files %s", shell_quote(VM[of]->path)));
    }
}

void vs_left(struct ui *u, struct rect r) {
    fill(u->c, r, T.side), fill(u->c, R(r.x + r.w - 1 / u->c->s, r.y, 1 / u->c->s, r.h), T.line);
    r = inset(r, 10);
    segmented(u, cut_top(&r, 32), "Files|Titles", &V.tab);
    cut_top(&r, 6);
    if (!V.tab) return files(u, r);
    static struct scroll sc;
    struct rect in = scroll_begin(u, r, &sc);
    float y0 = in.y;
    for (int i = 0; i < LEN(STYLE); i++) {
        struct rect q = cell(&in, 2, 62, i);
        NOTE("button\t%s", STYLE[i]);
        int h = ui_hit(u, ui_id(u, STYLE[i], 0, 0), q);
        round_grad(u->c, q, 6, 0xFF3B4B7A, 0xFF1B2340);
        if (h & H_HOVER) round_line(u->c, q, 6, 2, T.accent);
        float fs = i == 1 ? 20 : i == 3 ? 10 : 13;
        struct rect t = i == 2 || i == 3 ? R(q.x + 8, q.y + q.h - 24, q.w - 16, 18) : q;
        if (i == 2 || i == 4) {
            struct rect k = i == 2 ? R(t.x - 4, t.y, 62, 18) : center(q, 58, 24);
            round_fill(u->c, k, 4, i == 2 ? 0xFF1B2A49 : 0xFFFFC53D);
        }
        text_in(u->c, t, i == 2 ? A_LEFT : A_CENTER, i == 6 ? F_MONOBOLD : F_BOLD, fs,
            i == 2       ? "Name"
                : i == 3 ? "What is said"
                : i == 5 ? "Credits ↑"
                         : "Title",
            i == 4 ? 0xFF1B1E27 : 0xFFFFFFFF);
        tooltip(u, q, STYLE[i]);
        if (h & H_CLICK) vs_title(i);
    }
    hint(u, &in, "A title begins at the red line. Drag it in the picture; its corners change the size.");
    scroll_end(u, r, &sc, in.y - y0 + 8);
}

// ---- right: a clip
// ------------------------------------------------------------------------------------------------------------------------
static void part_clip(struct ui *u, struct rect *r, struct vclip *c) {
    if (c->kind != VC_FILM) {
        float s = c->out;
        if (bar_(u, r, "Seen for", &s, .2f, 30, 5, sfmt("%.1f s", c->out))) c->out = s;
    }
    if (c->kind == VC_COLOR) {
        colour(u, r, "Above", &c->col[0], false, 0), colour(u, r, "Below", &c->col[1], false, 1);
        return;
    }
    if (c->kind == VC_FILM) {
        static const float S[] = { .25f, .5f, 1, 1.5f, 2, 4 };
        title(u, r, "Speed");
        for (int i = 0; i < LEN(S); i++)
            if (button(u, cell(r, 3, 28, i), sfmt("%.4g×", S[i]), B_SMALL | (c->speed == S[i] ? B_ON : 0)))
                vs_keep(NULL), c->speed = S[i], vs_changed();
        float l = log2f(c->speed);
        if (bar_(u, r, "Finely", &l, -2, 2, 0, sfmt("%.2f×", c->speed))) c->speed = l == 0 ? 1 : exp2f(l);
    }
    title(u, r, "Position");
    static const char *const I_[] = { "rotate-left", "rotate", "flip", "flip-v" },
                             *const N[] = { "To the left", "To the right", "Mirrored", "Upside down" };
    for (int i = 0; i < 4; i++) {
        bool on = i == 2 ? c->fx : i == 3 ? c->fy : false;
        if (!icon_button(u, cell(r, 4, 32, i), I_[i], N[i], on ? B_ON : B_PLAIN)) continue;
        vs_keep(NULL);
        if (i < 2) c->turn = (c->turn + (i ? 1 : 3)) & 3;
        else if (i == 2) c->fx ^= 1;
        else c->fy ^= 1;
        vs_changed();
    }
    int f = c->fill;
    if (segmented(u, inset2(cut_top(r, 36), 0, 2), "All of it|Fill the film", &f))
        vs_keep(NULL), c->fill = f, vs_changed();
    title(u, r, "Movement");
    static const char *const M[] = { "None", "Closer", "Away", "Right", "Left", "Up" };
    static const float K[][6] = { { 1, 1 }, { 1, 1.35f }, { 1.35f, 1 }, { 1.25f, 1.25f, -1, 1 },
        { 1.25f, 1.25f, 1, -1 }, { 1.25f, 1.25f, 0, 0, 1, -1 } };
    for (int i = 0; i < 6; i++) {
        bool on = c->zoom[0] == K[i][0] && c->zoom[1] == K[i][1] && c->cx[0] == K[i][2] && c->cx[1] == K[i][3] &&
            c->cy[0] == K[i][4] && c->cy[1] == K[i][5];
        if (button(u, cell(r, 3, 28, i), M[i], B_SMALL | (on ? B_ON : 0)))
            vs_keep(NULL), memcpy(c->zoom, K[i], 8), memcpy(c->cx, K[i] + 2, 8), memcpy(c->cy, K[i] + 4, 8),
                vs_changed();
    }
    static int end;
    segmented(u, inset2(cut_top(r, 34), 0, 2), "At its beginning|At its end", &end);
    bar_(u, r, "Zoom", &c->zoom[end], 1, 4, 1, sfmt("%.2f×", c->zoom[end]));
    if (c->zoom[end] > 1 || c->fill) BAR("Left, right", &c->cx[end], -1, 1), BAR("Up, down", &c->cy[end], -1, 1);
}

static void part_look(struct ui *u, struct rect *r, struct vclip *c) {
    if (c->kind == VC_COLOR) return hint(u, r, "A plain colour needs no look.");
    if (c->look.preset) BAR("Strength", &c->look.amount, 0, 1);
    for (int i = 0; i < ST_PRESETS; i++) {
        struct rect q = cell(r, 3, 70, i), m = R(q.x, q.y, q.w, 52);
        NOTE("button\t%s", ST_PRESET[i]);
        int h = ui_hit(u, ui_id(u, ST_PRESET[i], 0, 0), q);
        round_fill(u->c, m, 6, T.field);
        if (V.looks[i]) draw_image(u->c, V.looks[i], m, 6, 1);
        if (c->look.preset == i) round_line(u->c, inset(m, -1), 7, 2, T.accent);
        else if (h & H_HOVER) round_line(u->c, m, 6, 1.5f, alpha(T.text, .4f));
        text_in(u->c, R(q.x, q.y + 53, q.w, 16), A_CENTER, F_REG, T.fs - 2.5f, ST_PRESET[i],
            c->look.preset == i ? T.text : T.dim);
        if (h & H_CLICK) vs_keep(NULL), c->look.preset = i, c->look.amount = 1, vs_changed();
    }
    if (V.p->nc > 1 && button(u, cut_top(r, 32), "copy|This look for all clips", 0)) {
        vs_keep(NULL);
        for (int i = 0; i < V.p->nc; i++) V.p->c[i].look = c->look;
        vs_changed();
    }
}

static void part_adjust(struct ui *u, struct rect *r, struct vclip *c) {
    struct slook *l = &c->look;
    if (c->kind == VC_COLOR) return hint(u, r, "A plain colour needs no changes.");
    title(u, r, "Light");
    BAR("Exposure", &l->expo, -1, 1), BAR("Contrast", &l->contrast, -1, 1), BAR("Highlights", &l->high, -1, 1),
        BAR("Shadows", &l->shadow, -1, 1);
    title(u, r, "Colour");
    BAR("Warmth", &l->warm, -1, 1), BAR("Tint: green to pink", &l->tint, -1, 1), BAR("Vibrance", &l->vibrance, -1, 1),
        BAR("Saturation", &l->satur, -1, 1), BAR("Faded", &l->fade, 0, 1);
    title(u, r, "Effect");
    static const char N[] = "None|Pixels|Oil|Pencil|Ink|Comic|Poster|Two tones|Dots|Relief|Glitch|Threshold|Negative";
    static int fx;
    fx = l->fx;
    if (dropdown(u, inset2(cut_top(r, 34), 0, 2), N, &fx)) {
        vs_keep(NULL), l->fx = fx, l->fx_a = .8f, l->fx_b = .35f;
        if (fx == FXS_DUO) l->fx_c[0] = 0x1B1464, l->fx_c[1] = 0xFFB86B;
        vs_changed();
    }
    if (l->fx) BAR("Strength", &l->fx_a, 0, 1);
    if (l->fx && l->fx != FXS_INVERT && l->fx != FXS_DUO) BAR("Size", &l->fx_b, 0, 1);
    if (BAR("Blur", &l->blur_a, 0, 1)) l->blur = l->blur_a > 0 ? SB_WHOLE : SB_NONE;
    BAR("Sharpness", &l->sharp, 0, 1), BAR("Clarity", &l->clarity, -1, 1), BAR("Dark edges", &l->vignette, -1, 1),
        BAR("Glow", &l->glow, 0, 1), BAR("Grain", &l->grain, 0, 1), BAR("Remove noise", &l->noise, 0, 1);
    cut_top(r, 4);
    if (button(u, cut_top(r, 32), "undo|As it was", 0)) {
        struct sdoc f;
        st_fresh(&f), vs_keep(NULL), *l = f.l, vs_changed();
    }
}

static void part_sound(struct ui *u, struct rect *r, struct vclip *c) {
    if (c->kind != VC_FILM || !VM[c->src]->sound) return hint(u, r, "This clip has no sound.");
    tick(u, r, "Without its sound", &c->mute);
    bar_(u, r, "Volume", &c->volume, 0, 2, 1, sfmt("%.0f %%", c->volume * 100));
    float most = MIN(10, vid_len(c) / 2);
    seconds(u, r, "Becomes louder for", &c->fade_in, most), seconds(u, r, "Becomes quieter for", &c->fade_out, most);
    hint(u, r, "A right click on the clip can make its sound a part of its own, which can be moved.");
}

static void part_change(struct ui *u, struct rect *r, struct vclip *c) {
    if (V.sel >= V.p->nc - 1)
        return hint(u, r, "This is the last clip. A change stands between a clip and the one after it.");
    static const char *const I_[NVT] = { "cut", "layers", "moon", "sun", "sidebar", "copy", "arrow-left", "zoom-in",
        "circle", "droplet" };
    for (int i = 0; i < NVT; i++)
        if (button(u, cell(r, 2, 32, i), sfmt("%s|%s", I_[i], VT_NAME[i]), B_LEFT | (c->trans == i ? B_ON : 0)))
            vs_apply_change(i, c->tlen, false), vs_seek(MAX(0, vid_start(V.p, V.sel + 1) - .4), false), vs_play(i > 0);
    if (c->trans) bar_(u, r, "How long", &c->tlen, .1f, 5, 1, sfmt("%.1f s", vid_trans(V.p, V.sel)));
    cut_top(r, 4);
    if (V.p->nc > 2 && button(u, cut_top(r, 32), "copy|The same between all clips", 0))
        vs_apply_change(c->trans, c->tlen, true);
}

// ---- right: titles, pictures and sounds
// --------------------------------------------------------------------------------------------------------
static const struct {
    const char *name;
    int f[4];
} FONT[] = { { "Inter", { F_REG, F_BOLD, F_ITALIC, F_BOLDITALIC } },
    { "Liberation Serif", { F_SERIF, F_SERIFBOLD, F_SERIFITALIC, F_SERIFBOLDITALIC } },
    { "JetBrains Mono", { F_MONO, F_MONOBOLD, F_MONO, F_MONOBOLD } },
    { "Carlito", { F_CALIBRI, F_CALIBRI + 1, F_CALIBRI + 2, F_CALIBRI + 3 } },
    { "Caladea", { F_CAMBRIA, F_CAMBRIA + 1, F_CAMBRIA + 2, F_CAMBRIA + 3 } },
    { "Gelasio", { F_GEORGIA, F_GEORGIA + 1, F_GEORGIA + 2, F_GEORGIA + 3 } },
    { "Comic Neue", { F_COMIC, F_COMIC + 1, F_COMIC + 2, F_COMIC + 3 } } };

static void item_time(struct ui *u, struct rect *r, struct vitem *it) {
    float s = it->len,
          most = it->kind == VI_SOUND || it->kind == VI_FILM ? (VM[it->src]->secs - it->in) / it->speed : 30;
    if (bar_(u, r, "Lasts", &s, .1f, MAX(most, .2f), -1, sfmt("%.1f s, from %s", it->len, vs_clock(it->at))))
        it->len = s;
}

static void comes(struct ui *u, struct rect *r, struct vitem *it) {
    static char names[200];
    static int a, b;
    if (!*names)
        for (int i = 0; i < NVA; i++)
            snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", i ? "|" : "", VA_NAME[i]);
    title(u, r, "Movement");
    struct rect s = cut_top(r, 34);
    a = it->come, b = it->go;
    text_in(u->c, cut_left(&s, 62), A_LEFT, F_REG, T.fs - .5f, "Comes", T.dim);
    if (dropdown(u, inset2(s, 0, 2), names, &a))
        vs_keep(NULL), it->come = a, it->come_s = MAX(it->come_s, .3f), vs_changed();
    s = cut_top(r, 34), text_in(u->c, cut_left(&s, 62), A_LEFT, F_REG, T.fs - .5f, "Goes", T.dim);
    if (dropdown(u, inset2(s, 0, 2), names, &b)) vs_keep(NULL), it->go = b, it->go_s = MAX(it->go_s, .3f), vs_changed();
    if (it->come) seconds(u, r, "Coming", &it->come_s, MIN(5, it->len));
    if (it->go) seconds(u, r, "Going", &it->go_s, MIN(5, it->len));
}

static void part_item(struct ui *u, struct rect *r, struct vitem *it) {
    static const char *const N[] = { "Title", "Picture over the film", "Film over the film", "Sound" };
    title(u, r, N[it->kind]);
    if (it->kind == VI_TITLE) {
        if (V.text_of != it->id)
            ed_set(&V.text, it->text, strlen(it->text)), V.text_of = it->id, ed_do(u, &V.text, ED_ALL);
        struct rect b = cut_top(r, 82);
        round_fill(u->c, b, 6, T.field), round_line(u->c, b, 6, 1, u->focus == ptr_id(u, &V.text) ? T.accent : T.line);
        if (ed_view(u, inset(b, 4), &V.text)) {
            char *s = ed_text(&V.text, NULL);
            vs_keep(&V.text), snprintf(it->text, sizeof(it->text), "%s", s), free(s), vs_changed();
        }
        cut_top(r, 6);
        int fam = 0, st = 0;
        for (int i = 0; i < LEN(FONT); i++)
            for (int k = 3; k >= 0; k--)
                if (FONT[i].f[k] == it->font) fam = i, st = k;
        static int sel;
        static char names[200];
        if (!*names)
            for (int i = 0; i < LEN(FONT); i++)
                snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", i ? "|" : "", FONT[i].name);
        struct rect s = cut_top(r, 34);
        sel = fam;
        if (dropdown(u, inset2(cut_left(&s, s.w - 72), 0, 2), names, &sel))
            vs_keep(NULL), it->font = FONT[sel].f[st], vs_changed();
        for (int i = 0; i < 2; i++)
            if (icon_button(u, inset(cut_left(&s, 36), 2), i ? "italic" : "bold", i ? "Italic" : "Bold",
                    st >> i & 1 ? B_ON : 0))
                vs_keep(NULL), it->font = FONT[fam].f[st ^ (1 << i)], vs_changed();
        s = cut_top(r, 34);
        static const int AL[] = { A_LEFT, A_CENTER, A_RIGHT };
        static int al;
        for (int i = 0; i < 3; i++)
            if (AL[i] == it->align) al = i;
        if (segmented(u, inset2(s, 0, 2), "Left|Middle|Right", &al)) vs_keep(NULL), it->align = AL[al], vs_changed();
        bar_(u, r, "Size", &it->size, 16, 400, 84, sfmt("%.0f", it->size));
        colour(u, r, "Colour", &it->col, false, 2), colour(u, r, "Behind", &it->back, true, 3);
        tick(u, r, "Shadow", &it->shadow), tick(u, r, "Outline", &it->edge);
        if (it->edge) colour(u, r, "Outline", &it->edge_c, false, 4);
        tick(u, r, "Rolls from below to above", &it->roll);
    }
    item_time(u, r, it);
    if (it->kind != VI_SOUND) {
        if (it->kind != VI_TITLE)
            bar_(u, r, "Size", &it->w, .05f, 1.5f, .36f, sfmt("%.0f %%", it->w * 100)),
                tick(u, r, "Round corners", &it->round), tick(u, r, "Shadow", &it->shadow);
        bar_(u, r, "Opacity", &it->alpha, 0, 1, 1, sfmt("%.0f %%", it->alpha * 100));
        if (!it->roll) bar_(u, r, "Turned", &it->turn, -180, 180, 0, sfmt("%.0f°", it->turn)), comes(u, r, it);
    }
    if ((it->kind == VI_SOUND || it->kind == VI_FILM) && VM[it->src]->sound) {
        title(u, r, "Sound");
        tick(u, r, "Silent", &it->mute);
        bar_(u, r, "Volume", &it->volume, 0, 2, 1, sfmt("%.0f %%", it->volume * 100));
        float most = MIN(15, it->len / 2);
        seconds(u, r, "Becomes louder for", &it->fade_in, most),
            seconds(u, r, "Becomes quieter for", &it->fade_out, most);
        float l = log2f(it->speed);
        if (bar_(u, r, "Speed", &l, -2, 2, 0, sfmt("%.2f×", it->speed))) {
            double was = it->speed;
            it->speed = l == 0 ? 1 : exp2f(l), it->len = it->len * was / it->speed;
        }
    }
}

static void part_film(struct ui *u, struct rect *r) {
    static const struct {
        const char *n;
        int w, h;
    } S[] = { { "16:9 Full HD", 1920, 1080 }, { "16:9 HD", 1280, 720 }, { "16:9 4K", 3840, 2160 },
        { "9:16 upright", 1080, 1920 }, { "1:1 square", 1080, 1080 }, { "4:5 portrait", 1080, 1350 },
        { "4:3", 1440, 1080 }, { "21:9 cinema", 2560, 1080 } };
    title(u, r, "The film");
    hint(u, r,
        sfmt("%d × %d, %.4g pictures in a second, %s long", V.p->w, V.p->h, (double)V.p->num / V.p->den,
            vs_clock(vid_end(V.p))));
    for (int i = 0; i < LEN(S); i++)
        if (button(u, cell(r, 2, 30, i), S[i].n, B_SMALL | (V.p->w == S[i].w && V.p->h == S[i].h ? B_ON : 0)))
            vs_keep(NULL), V.p->w = S[i].w, V.p->h = S[i].h, vs_changed();
    title(u, r, "Pictures in a second");
    static const int FR[] = { 24, 25, 30, 50, 60 };
    for (int i = 0; i < LEN(FR); i++)
        if (button(u, cell(r, 5, 28, i), sfmt("%d", FR[i]), B_SMALL | (V.p->den == 1 && V.p->num == FR[i] ? B_ON : 0)))
            vs_keep(NULL), V.p->num = FR[i], V.p->den = 1, vs_changed();
    title(u, r, "Everything");
    colour(u, r, "Behind", &V.p->back, false, 5);
    bar_(u, r, "Volume", &V.p->volume, 0, 2, 1, sfmt("%.0f %%", V.p->volume * 100));
    float most = MAX(.2f, MIN(6, vid_end(V.p) / 2));
    seconds(u, r, "Comes out of black for", &V.p->fade_in, most),
        seconds(u, r, "Goes into black for", &V.p->fade_out, most);
    cut_top(r, 6);
    hint(u, r,
        "Space plays. S cuts at the red line, Q and W remove what is before and after it in the clip, T adds a title, P saves the picture. Ctrl and the wheel zoom the timeline.");
}

void vs_right(struct ui *u, struct rect r) {
    static struct scroll sc;
    static u64 of;
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y, 1 / u->c->s, r.h), T.line);
    r = inset(r, 12);
    struct vclip *c = V.sel >= 0 && V.sel < V.p->nc ? &V.p->c[V.sel] : NULL;
    struct vitem *it = V.item >= 0 && V.item < V.p->ni ? &V.p->it[V.item] : NULL;
    u64 now = it ? it->id : c ? (u64)c->id << 8 | V.part : 0;
    if (c && !it) segmented(u, cut_top(&r, 32), "Clip|Look|Adjust|Sound|Next", &V.part), cut_top(&r, 8);
    if (now != of) of = now, sc = (struct scroll){ 0 };
    struct rect in = scroll_begin(u, r, &sc);
    float y0 = in.y;
    in.w -= 6;
    if (it) part_item(u, &in, it);
    else if (c)
        (V.part == VP_CLIP            ? part_clip
                : V.part == VP_LOOK   ? part_look
                : V.part == VP_ADJUST ? part_adjust
                : V.part == VP_SOUND  ? part_sound
                                      : part_change)(u, &in, c);
    else part_film(u, &in);
    scroll_end(u, r, &sc, in.y - y0 + 12);
}
