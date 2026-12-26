// SPDX-License-Identifier: GPL-3.0-or-later
// Paint: drawing on one sheet of pixels. Shapes and text stay movable until the next one is begun; every step can be
// undone.
#include "pix.h"

enum {
    T_SELECT,
    T_BRUSH,
    T_PENCIL,
    T_MARKER,
    T_ERASER,
    T_FILL,
    T_PICK,
    T_LINE,
    T_ARROW,
    T_RECT,
    T_ROUND,
    T_OVAL,
    T_TRI,
    T_STAR,
    T_TEXT,
    T_HIDE,
    NTOOLS
};

static const struct {
    const char *icon, *name;
    char key;
} TOOL[NTOOLS] = { { "select", "Select and move", 'S' }, { "brush", "Brush", 'B' }, { "edit", "Pencil", 'P' },
    { "highlighter", "Marker", 'M' }, { "eraser", "Eraser", 'E' }, { "bucket", "Fill an area", 'F' },
    { "pipette", "Take a colour from the picture", 'K' }, { "line", "Line", 'L' }, { "arrow-right", "Arrow", 'A' },
    { "square", "Rectangle", 'R' }, { "rounded", "Rounded rectangle", 'U' }, { "circle", "Ellipse", 'O' },
    { "triangle", "Triangle", 'T' }, { "star", "Star", '*' }, { "text", "Text", 'X' },
    { "grid", "Hide something behind blocks", 'H' } };
// px, py: middle of the view
static struct win *win;
static struct image *pic;
static struct view V;
static char path[PATH_MAX];
static int tool = T_BRUSH, size = 8, fills, rev, saved_rev;
static color ink = 0xFF1B1E27, paper = 0xFFFFFFFF, recent[8];
static float opacity = 1, zoom = 1, px, py;
static bool fit = true, soft;
static bool showing_new, showing_size, showing_color;
static int asking;
static char nw[8] = "1280", nh[8] = "800";
static int keep_ratio = 1, new_bg, scale_it = 1;
static struct picker pick;
static bool closing, then_new, then_open;
static char then_path[PATH_MAX];

// ---- undo: the part of the picture that a step changes, as it was before ------------------------
// all: the whole picture, also its size
struct step {
    int x, y, w, h;
    struct image *was;
    bool all;
};

static struct step U[200], Re[200];
static int nu, nr;
static size_t held;

static void step_free(struct step *s) {
    if (s->was) held -= (size_t)s->was->w * s->was->h * 4;
    image_free(s->was);
    s->was = NULL;
}

static struct step part(int x, int y, int w, int h, bool all) {
    if (all) {
        x = y = 0;
        w = pic->w;
        h = pic->h;
    }
    int x1 = MIN(x + w, pic->w), y1 = MIN(y + h, pic->h);
    x = MAX(x, 0);
    y = MAX(y, 0);
    struct step s = { x, y, x1 - x, y1 - y, NULL, all };
    if (s.w > 0 && s.h > 0) {
        s.was = pix_crop(pic, x, y, s.w, s.h);
        if (s.was) held += (size_t)s.w * s.h * 4;
    }
    return s;
}

static void before(int x, int y, int w, int h, bool all) {
    for (int i = 0; i < nr; i++) step_free(&Re[i]);
    nr = 0;
    while (nu && (nu == LEN(U) || held > (size_t)96 << 20)) {
        step_free(&U[0]);
        memmove(U, U + 1, --nu * sizeof(*U));
    }
    U[nu++] = part(x, y, w, h, all);
    rev++;
}

static void swap_step(struct step *from, int *nf, struct step *to, int *nt) {
    struct step s = from[--*nf];
    if (s.all) {
        to[(*nt)++] = part(0, 0, 0, 0, true);
        if (s.was) {
            held -= (size_t)s.was->w * s.was->h * 4;
            image_free(pic);
            pic = s.was;
        }
    } else {
        to[(*nt)++] = part(s.x, s.y, s.w, s.h, false);
        if (s.was)
            for (int j = 0; j < s.h; j++)
                memcpy(pic->px + (size_t)(s.y + j) * pic->w + s.x, s.was->px + (size_t)j * s.w, (size_t)s.w * 4);
        step_free(&s);
    }
    view_drop(&V);
}

// ---- the object that is still movable: a shape, a text or a cut-out -----------------------------
static struct {
    int kind;
    struct rect r;
    float x0, y0, x1, y1;
    struct image *im;
    char text[2000];
    int font, tsize;
    bool fresh;
} O = { .kind = -1, .tsize = 32 };

static int hold;
static struct rect hold_r;
static float hold_p[4];
static u64 text_id;
static struct canvas on_pic(void) { return image_canvas(pic, 1); }

static struct rect span(float x0, float y0, float x1, float y1) {
    return R(MIN(x0, x1), MIN(y0, y1), fabsf(x1 - x0), fabsf(y1 - y0));
}

static struct rect text_box(void) {
    float w = 40;
    const char *s = O.text;
    int lines = 1;
    for (const char *p = s;; p++)
        if (*p == '\n' || !*p) {
            w = MAX(w, text_wn(O.font, O.tsize, s, p - s) + 4);
            if (!*p) break;
            lines++;
            s = p + 1;
        }
    return R(O.r.x, O.r.y, w + 8, lines * line_h(O.font, O.tsize) + 4);
}

static void draw_object(struct canvas *c) {
    color k = alpha(ink, opacity);
    struct rect r = O.r;
    float w = size;
    if (O.kind == T_SELECT) {
        if (O.im) draw_image(c, O.im, r, 0, 1);
        return;
    }
    if (O.kind == T_TEXT) {
        float y = r.y + 2, lh = line_h(O.font, O.tsize);
        for (const char *s = O.text, *p = s;; p++)
            if (*p == '\n' || !*p) {
                text_n(c, O.font, O.tsize, r.x + 4, y, s, p - s, k);
                y += lh;
                if (!*p) break;
                s = p + 1;
            }
        return;
    }
    if (O.kind == T_LINE) {
        line(c, O.x0, O.y0, O.x1, O.y1, w, k);
        return;
    }
    if (O.kind == T_ARROW) {
        float dx = O.x1 - O.x0, dy = O.y1 - O.y0, l = hypotf(dx, dy);
        if (l < 1) return;
        dx /= l;
        dy /= l;
        float hl = MIN(l, 8 + w * 3.2f), hw = hl * 0.62f, bx = O.x1 - dx * hl, by = O.y1 - dy * hl;
        p_begin(c);
        float nx = -dy, ny = dx, a = w * 0.5f;
        p_move(O.x0 + nx * a * 0.35f, O.y0 + ny * a * 0.35f);
        p_line(bx + nx * a + dx * hl * 0.12f, by + ny * a + dy * hl * 0.12f);
        p_line(bx + nx * hw, by + ny * hw);
        p_line(O.x1, O.y1);
        p_line(bx - nx * hw, by - ny * hw);
        p_line(bx - nx * a + dx * hl * 0.12f, by - ny * a + dy * hl * 0.12f);
        p_line(O.x0 - nx * a * 0.35f, O.y0 - ny * a * 0.35f);
        p_close();
        p_fill(k);
        return;
    }
    for (int pass = 0; pass < 2; pass++) {
        if (pass ? fills == 1 : !fills) continue;
        struct rect q = pass ? inset(r, w / 2) : fills == 2 ? inset(r, w * 0.4f) : r;
        if (q.w < 0.5f || q.h < 0.5f) continue;
        color col = pass ? k : fills == 2 ? alpha(paper, opacity) : k;
        p_begin(c);
        float x = q.x, y = q.y, W = q.w, H = q.h;
        switch (O.kind) {
        case T_RECT:
            p_move(x, y);
            p_line(x + W, y);
            p_line(x + W, y + H);
            p_line(x, y + H);
            p_close();
            break;
        case T_OVAL:
            p_arc(x + W / 2, y + H / 2, W / 2, H / 2, 0, 2 * (float)M_PI);
            p_close();
            break;
        case T_TRI:
            p_move(x + W / 2, y);
            p_line(x + W, y + H);
            p_line(x, y + H);
            p_close();
            break;
        case T_ROUND: {
            float d = MIN(MIN(W, H) * 0.25f, 24 + w);
            p_arc(x + W - d, y + d, d, d, -(float)M_PI / 2, 0);
            p_arc(x + W - d, y + H - d, d, d, 0, (float)M_PI / 2);
            p_arc(x + d, y + H - d, d, d, (float)M_PI / 2, (float)M_PI);
            p_arc(x + d, y + d, d, d, (float)M_PI, 1.5f * (float)M_PI);
            p_close();
            break;
        }
        case T_STAR:
            for (int i = 0; i < 10; i++) {
                float a = -(float)M_PI / 2 + i * (float)M_PI / 5, z = i & 1 ? 0.4f : 1,
                      ax = x + W / 2 + cosf(a) * W / 2 * z, ay = y + H / 2 + sinf(a) * H / 2 * z;
                if (i) p_line(ax, ay);
                else p_move(ax, ay);
            }
            p_close();
            break;
        }
        if (pass) p_stroke(w, col);
        else p_fill(col);
    }
}

static bool has_object(void) { return O.kind >= 0; }

static void drop_object(bool keep_) {  // puts it onto the picture for good
    if (!has_object()) return;
    int k = O.kind;
    struct rect r = O.r;
    float m = size * 2 + 14;
    if (k == T_LINE || k == T_ARROW) r = span(O.x0, O.y0, O.x1, O.y1);
    else if (k == T_TEXT) r = text_box();
    else if (k == T_SELECT) m = 1;
    bool nothing = (k == T_TEXT && !*O.text) || (k == T_SELECT && !O.im);
    if (keep_ && !nothing) {
        if (k == T_ARROW) m += 8 + size * 2;
        r = inset(r, -m);
        before((int)r.x, (int)r.y, (int)r.w + 2, (int)r.h + 2, false);
        struct canvas c = on_pic();
        draw_object(&c);
        view_drop(&V);
    }
    image_free(O.im);
    O.im = NULL;
    O.kind = -1;
    *O.text = 0;
    hold = 0;
}

static void lift(void) {  // the selected part leaves the picture and can be moved
    if (O.kind != T_SELECT || O.im) return;
    struct rect r = O.r;
    int x = lroundf(r.x), y = lroundf(r.y), w = lroundf(r.w), h = lroundf(r.h);
    if (w < 1 || h < 1) return;
    before(x, y, w, h, false);
    O.im = pix_crop(pic, x, y, w, h);
    O.r = R(x, y, w, h);
    for (int j = MAX(0, y); j < MIN(y + h, pic->h); j++)
        for (int i = MAX(0, x); i < MIN(x + w, pic->w); i++) pic->px[(size_t)j * pic->w + i] = premul(paper);
    view_drop(&V);
}

static void undo(void) {
    if (has_object()) {
        bool lifted = O.kind == T_SELECT && O.im && !O.fresh;
        drop_object(false);
        if (!lifted) return;
    }
    if (nu) {
        swap_step(U, &nu, Re, &nr);
        rev++;
    }
}

static void redo_(void) {
    drop_object(true);
    if (nr) {
        swap_step(Re, &nr, U, &nu);
        rev++;
    }
}

// ---- strokes: drawn on a sheet of their own first, so that a half-transparent brush does not get darker where it
// crosses itself
static u8 *mask;
static int mw, mh;
static struct image *base;
static float sx, sy, lx, ly;
static bool stroking;
static struct box dirt;

static void dab(float x, float y, float r, float hard) {
    int x0 = MAX(0, (int)(x - r - 1)), x1 = MIN(mw - 1, (int)(x + r + 2)), y0 = MAX(0, (int)(y - r - 1)),
        y1 = MIN(mh - 1, (int)(y + r + 2));
    if (x1 < x0 || y1 < y0) return;
    for (int j = y0; j <= y1; j++)
        for (int i = x0; i <= x1; i++) {
            float d = hypotf(i + 0.5f - x, j + 0.5f - y),
                  a = hard >= 1 ? clampf(r - d + 0.5f, 0, 1)
                : d >= r        ? 0
                                : smooth((1 - d / r) / (1 - hard + 0.01f));
            int v = a * 255;
            u8 *p = &mask[(size_t)j * mw + i];
            if (v > *p) *p = v;
        }
    dirt.x0 = MIN(dirt.x0, x0);
    dirt.y0 = MIN(dirt.y0, y0);
    dirt.x1 = MAX(dirt.x1, x1 + 1);
    dirt.y1 = MAX(dirt.y1, y1 + 1);
}

static void stroke_to(float x, float y) {
    struct box now = dirt;
    dirt = (struct box){ INT_MAX, INT_MAX, 0, 0 };
    float r = tool == T_PENCIL ? MAX(0.5f, size / 6.0f) : size / 2.0f, hard = tool == T_BRUSH && soft ? 0.05f : 1,
          d = hypotf(x - lx, y - ly);
    if (tool == T_ERASER || tool == T_MARKER) r *= 1.6f;
    if (tool == T_MARKER) {
        for (int i = 0, n = (int)(d * 2) + 1; i <= n; i++) {
            float cx = lerpf(lx, x, (float)i / n), cy = lerpf(ly, y, (float)i / n);
            int x0 = MAX(0, (int)(cx - r * 0.35f)), x1 = MIN(mw - 1, (int)(cx + r * 0.35f)), y0 = MAX(0, (int)(cy - r)),
                y1 = MIN(mh - 1, (int)(cy + r));
            for (int j = y0; j <= y1; j++)
                if (x1 >= x0) memset(&mask[(size_t)j * mw + x0], 255, x1 - x0 + 1);
            if (x1 >= x0 && y1 >= y0) {
                dirt.x0 = MIN(dirt.x0, x0);
                dirt.y0 = MIN(dirt.y0, y0);
                dirt.x1 = MAX(dirt.x1, x1 + 1);
                dirt.y1 = MAX(dirt.y1, y1 + 1);
            }
        }
    } else {
        float gap = MAX(0.5f, r * (soft ? 0.12f : 0.18f));
        int n = (int)(d / gap) + 1;
        for (int i = 0; i <= n; i++) dab(lerpf(lx, x, (float)i / n), lerpf(ly, y, (float)i / n), r, hard);
    }
    lx = x;
    ly = y;
    float op = tool == T_MARKER ? 0.4f * opacity : opacity;
    color col = tool == T_ERASER ? paper : ink;
    for (int j = dirt.y0; j < dirt.y1; j++)
        for (int i = dirt.x0; i < dirt.x1; i++) {
            size_t k = (size_t)j * mw + i;
            if (!mask[k]) continue;
            u32 b = base->px[k];
            if (tool == T_ERASER) {
                u32 a = mask[k] * op;
                pic->px[k] = scale8(premul(col), a) + scale8(b, 255 - a);
            } else if (tool == T_MARKER) {
                u32 s = premul(alpha(0xFF000000 | ((b >> 16 & 255) * (col >> 16 & 255) / 255) << 16 |
                        ((b >> 8 & 255) * (col >> 8 & 255) / 255) << 8 | (b & 255) * (col & 255) / 255,
                    b >> 24 ? op + 0.35f : op));
                pic->px[k] = b >> 24 ? over(b, s) : premul(alpha(col, op));
            } else pic->px[k] = over(b, premul(alpha(col, mask[k] / 255.0f * op)));
        }
    if (dirt.x1) {
        if (now.x1) {
            dirt.x0 = MIN(dirt.x0, now.x0);
            dirt.y0 = MIN(dirt.y0, now.y0);
            dirt.x1 = MAX(dirt.x1, now.x1);
            dirt.y1 = MAX(dirt.y1, now.y1);
        }
    } else dirt = now;
    view_drop(&V);
}

static void stroke_begin(float x, float y) {
    free(mask);
    image_free(base);
    mw = pic->w;
    mh = pic->h;
    mask = calloc(mw, mh);
    base = pix_copy(pic);
    if (!mask || !base) {
        free(mask);
        mask = NULL;
        image_free(base);
        base = NULL;
        return;
    }
    stroking = true;
    dirt = (struct box){ 0 };
    sx = lx = x;
    sy = ly = y;
    stroke_to(x, y);
}

static void stroke_end(void) {
    if (!stroking) return;
    stroking = false;
    if (dirt.x1 > dirt.x0) {
        struct image *now = pic;
        pic = base;
        before(dirt.x0, dirt.y0, dirt.x1 - dirt.x0, dirt.y1 - dirt.y0, false);
        base = pic;
        pic = now;
    }
    free(mask);
    mask = NULL;
    image_free(base);
    base = NULL;
}

static bool near_(u32 a, u32 b) {
    int d = 0;
    for (int s = 0; s < 32; s += 8) d += abs((int)(a >> s & 255) - (int)(b >> s & 255));
    return d <= 42;
}

static void flood(int x, int y) {
    if (x < 0 || y < 0 || x >= pic->w || y >= pic->h) return;
    int w = pic->w, h = pic->h;
    u32 from = pic->px[(size_t)y * w + x], to = premul(alpha(ink, opacity));
    if (from == to) return;
    u8 *seen = calloc(w, h);
    int cap = 1024, n = 0, x0 = x, x1 = x, y0 = y, y1 = y;
    struct {
        int x, y;
    } *st = malloc(cap * sizeof(*st));
    if (!seen || !st) {
        free(seen);
        free(st);
        return;
    }
    st[n].x = x;
    st[n++].y = y;
    while (n) {
        int a = st[--n].x, b = st[n].y;
        size_t row = (size_t)b * w;
        if (seen[row + a]) continue;
        while (a > 0 && !seen[row + a - 1] && near_(pic->px[row + a - 1], from)) a--;
        bool up = false, dn = false;
        for (; a < w && !seen[row + a] && near_(pic->px[row + a], from); a++) {
            seen[row + a] = 1;
            x0 = MIN(x0, a);
            x1 = MAX(x1, a);
            y0 = MIN(y0, b);
            y1 = MAX(y1, b);
            if (n + 2 >= cap) st = realloc(st, (cap *= 2) * sizeof(*st));
            if (b > 0) {
                bool k = !seen[row - w + a] && near_(pic->px[row - w + a], from);
                if (k && !up) {
                    st[n].x = a;
                    st[n++].y = b - 1;
                }
                up = k;
            }
            if (b < h - 1) {
                bool k = !seen[row + w + a] && near_(pic->px[row + w + a], from);
                if (k && !dn) {
                    st[n].x = a;
                    st[n++].y = b + 1;
                }
                dn = k;
            }
        }
    }
    before(x0, y0, x1 - x0 + 1, y1 - y0 + 1, false);
    for (int j = y0; j <= y1; j++)
        for (int i = x0; i <= x1; i++)
            if (seen[(size_t)j * w + i]) {
                u32 *p = &pic->px[(size_t)j * w + i];
                *p = opacity < 1 ? over(*p, to) : to;
            }
    free(seen);
    free(st);
    view_drop(&V);
}

// ---- the picture as a whole ---------------------------------------------------------------------
static void set_title(void) { win_title(win, *path ? base_name(path) : "New picture"); }
static bool changed(void) { return rev != saved_rev || has_object(); }

static void take(struct image *m, const char *p) {
    drop_object(false);
    for (int i = 0; i < nu; i++) step_free(&U[i]);
    for (int i = 0; i < nr; i++) step_free(&Re[i]);
    nu = nr = 0;
    image_free(pic);
    pic = m;
    view_drop(&V);
    snprintf(path, sizeof(path), "%s", p ? p : "");
    rev = saved_rev = 0;
    fit = true;
    set_title();
}

static void new_pic(int w, int h, color bg) {
    struct image *m = image_new(w, h);
    if (!m) {
        say("There is not enough memory for this picture.", true);
        return;
    }
    u32 v = premul(bg);
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) m->px[i] = v;
    take(m, NULL);
}

static void open_pic(const char *p) {
    struct image *m = image_load(p);
    if (!m) {
        say(sfmt("“%s” cannot be opened as a picture.", base_name(p)), true);
        return;
    }
    char full[PATH_MAX];
    if (!realpath(p, full)) snprintf(full, sizeof(full), "%s", p);
    take(m, ext_in(p, "png jpg jpeg bmp") ? full : "");
}

static bool save_to(const char *p) {
    drop_object(true);
    if (pix_save(pic, p, 93)) {
        say(sfmt("The picture could not be saved: %s", strerror(errno)), true);
        return false;
    }
    if (p != path) snprintf(path, sizeof(path), "%s", p);
    saved_rev = rev;
    set_title();
    say("Saved", false);
    return true;
}

static void save_as(void) {
    pick = (struct picker){ .open = true, .save = true, .title = "Save the picture" };
    if (*path) {
        snprintf(pick.dir, sizeof(pick.dir), "%s", path);
        char *s = strrchr(pick.dir, '/');
        if (s) s[s == pick.dir] = 0;
    } else {
        snprintf(pick.dir, sizeof(pick.dir), "%s/Pictures", home_dir());
        mkdirs(pick.dir);
    }
    snprintf(
        pick.name, sizeof(pick.name), "%s", *path ? base_name(path) : base_name(free_name(pick.dir, "Drawing.png")));
}

static void whole(struct image *m) {
    if (!m) {
        say("There is not enough memory for this.", true);
        return;
    }
    before(0, 0, 0, 0, true);
    image_free(pic);
    pic = m;
    view_drop(&V);
}

static void turn_all(int how) {
    drop_object(true);
    whole(image_turn(pic, how));
}

static void paste_pic(void) {
    const char *p = clip_picture();
    struct image *m = p ? image_load(p) : NULL;
    if (!m) {
        const char *t = clipboard_get();
        if (*t && strncmp(t, CLIP_FILES, strlen(CLIP_FILES))) {
            drop_object(true);
            O.kind = tool = T_TEXT;
            O.r = R(MAX(4, px - 100), MAX(4, py - 20), 0, 0);
            snprintf(O.text, sizeof(O.text), "%s", t);
            O.fresh = true;
            return;
        }
        say("There is no picture on the clipboard.", true);
        return;
    }
    drop_object(true);
    O.kind = tool = T_SELECT;
    O.im = m;
    O.fresh = true;
    O.r = R(roundf(clampf(px - m->w / 2.0f, 0, MAX(0, pic->w - m->w))),
        roundf(clampf(py - m->h / 2.0f, 0, MAX(0, pic->h - m->h))), m->w, m->h);
}

static struct image *selected(void) {
    if (O.kind != T_SELECT) return NULL;
    return O.im ? pix_copy(O.im)
                : pix_crop(pic, lroundf(O.r.x), lroundf(O.r.y), MAX(1, lroundf(O.r.w)), MAX(1, lroundf(O.r.h)));
}

static void copy_pic(void) {
    struct image *s = selected();
    say(pix_to_clip(s ? s : pic) ? "The picture could not be copied."
            : s                  ? "Copied"
                                 : "The whole picture has been copied",
        false);
    image_free(s);
}

static void crop_to(void) {
    if (O.kind != T_SELECT || O.im) return;
    int x = MAX(0, lroundf(O.r.x)), y = MAX(0, lroundf(O.r.y)), w = MIN(lroundf(O.r.w), pic->w - x),
        h = MIN(lroundf(O.r.h), pic->h - y);
    O.kind = -1;
    if (w > 0 && h > 0) {
        whole(pix_crop(pic, x, y, w, h));
        fit = true;
    }
}

static void erase_sel(void) {
    if (O.kind == T_SELECT && !O.im) lift();
    drop_object(false);
}

static void select_all(void) {
    drop_object(true);
    tool = O.kind = T_SELECT;
    O.r = R(0, 0, pic->w, pic->h);
    O.fresh = false;
}

// ---- drawing area -------------------------------------------------------------------------------
static void zoom_at(struct ui *u, struct rect r, float z, float x, float y) {
    z = clampf(z, 0.05f, 32);
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2, ix = px + (x - cx) / zoom, iy = py + (y - cy) / zoom;
    zoom = z;
    px = ix - (x - cx) / z;
    py = iy - (y - cy) / z;
    fit = false;
    u->again = true;
}

static void type_text(struct ui *u) {
    int n = strlen(O.text);
    if (u->ch >= 32 && u->ch != 127 && !(u->mods & (M_CTRL | M_ALT))) {
        char b[5];
        int k = utf8_put(b, u->ch);
        if (n + k < (int)sizeof(O.text) - 1) {
            memcpy(O.text + n, b, k);
            O.text[n + k] = 0;
        }
        u->key_used = true;
    } else if (ui_key(u, 0, KEY_ENTER) && n < (int)sizeof(O.text) - 2) {
        O.text[n] = '\n';
        O.text[n + 1] = 0;
    } else if (ui_key(u, 0, KEY_BACKSPACE) && n) O.text[utf8_prev(O.text, n)] = 0;
    else if (ui_key(u, M_CTRL, 'V')) {
        const char *c = clipboard_get();
        if (strncmp(c, CLIP_FILES, strlen(CLIP_FILES))) snprintf(O.text + n, sizeof(O.text) - n, "%s", c);
    }
}

static void sheet_(struct ui *u, struct rect r) {
    fill(u->c, r, T.dark ? RGB(0x0F1015) : RGB(0xCDD1DA));
    struct rect a = inset(r, 18);
    if (fit) {
        zoom = clampf(MIN(a.w / pic->w, a.h / pic->h), 0.02f, 1);
        px = pic->w / 2.0f;
        py = pic->h / 2.0f;
    }
    float hw = r.w / 2 / zoom, hh = r.h / 2 / zoom, m = 40 / zoom;
    px = pic->w <= 2 * hw ? pic->w / 2.0f : clampf(px, hw - m, pic->w - hw + m);
    py = pic->h <= 2 * hh ? pic->h / 2.0f : clampf(py, hh - m, pic->h - hh + m);
    struct rect p =
        R(roundf(r.x + r.w / 2 - px * zoom), roundf(r.y + r.h / 2 - py * zoom), pic->w * zoom, pic->h * zoom);
    struct box b = clip_to(u->c, r);
    shadow(u->c, p, 0, 14, 4, 0x50000000);
    pix_checker(u->c, p);
    view_draw(u->c, &V, pic, p, stroking || u->active);
    struct canvas oc = *u->c;
    oc.s = u->c->s * zoom;
    oc.ox = (u->c->ox + p.x) / zoom;
    oc.oy = (u->c->oy + p.y) / zoom;
    if (has_object()) {
        struct box full = clip_to(u->c, p);
        oc.clip = u->c->clip;
        draw_object(&oc);
        u->c->clip = full;
    }
    u64 id = ptr_id(u, &tool);
    int h = ui_hit(u, id, r);
    float x = (u->mx - p.x) / zoom, y = (u->my - p.y) / zoom;
    static float gx, gy;
    static bool panning;
    if (h & H_HOVER && u->mods & M_CTRL && u->wheel) zoom_at(u, r, zoom * powf(1.18f, -u->wheel), u->mx, u->my);
    else if (h & H_HOVER && (u->wheel || u->wheel_x) && !fit) {
        float d = u->wheel * 60 / zoom;
        if (u->mods & M_SHIFT) px += d;
        else py += d;
        px += u->wheel_x * 60 / zoom;
        u->again = true;
    }
    struct rect ob = O.kind == T_TEXT           ? text_box()
        : O.kind == T_LINE || O.kind == T_ARROW ? span(O.x0, O.y0, O.x1, O.y1)
                                                : O.r;
    struct rect os = R(p.x + ob.x * zoom, p.y + ob.y * zoom, ob.w * zoom, ob.h * zoom);
    int g = 0;
    bool lin = O.kind == T_LINE || O.kind == T_ARROW;
    if (has_object() && O.kind != T_TEXT && !lin) {
        float k = 7;
        if (inside(inset(os, -k), u->mx, u->my)) {
            if (os.w > 20 || O.kind == T_SELECT) {
                if (u->mx < os.x + k) g |= 1;
                else if (u->mx > os.x + os.w - k) g |= 2;
                if (u->my < os.y + k) g |= 4;
                else if (u->my > os.y + os.h - k) g |= 8;
            }
            if (!g) g = 16;
        }
    } else if (lin) {
        float ax = p.x + O.x0 * zoom, ay = p.y + O.y0 * zoom, bx = p.x + O.x1 * zoom, by = p.y + O.y1 * zoom;
        g = hypotf(u->mx - bx, u->my - by) < 10 ? 64 : hypotf(u->mx - ax, u->my - ay) < 10 ? 32 : 0;
        if (!g) {
            float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy,
                  t = l2 > 0 ? clampf(((u->mx - ax) * dx + (u->my - ay) * dy) / l2, 0, 1) : 0;
            if (hypotf(ax + dx * t - u->mx, ay + dy * t - u->my) < 6 + size * zoom / 2) g = 16;
        }
    } else if (O.kind == T_TEXT && inside(inset(os, -6), u->mx, u->my)) g = 16;
    bool space = u->mods & M_ALT;
    if (h & H_PRESS) {
        u->focus = id;
        text_id = id;
        panning = space;
        gx = px;
        gy = py;
        if (!panning) {
            if (g) {
                hold = g;
                hold_r = O.r;
                hold_p[0] = O.x0;
                hold_p[1] = O.y0;
                hold_p[2] = O.x1;
                hold_p[3] = O.y1;
            } else {
                bool was_text = O.kind == T_TEXT;
                drop_object(true);
                if (tool >= T_BRUSH && tool <= T_ERASER) stroke_begin(x, y);
                else if (tool == T_FILL) flood((int)floorf(x), (int)floorf(y));
                else if (tool == T_PICK) {
                    if (x >= 0 && y >= 0 && x < pic->w && y < pic->h) {
                        u32 v = pic->px[(size_t)(int)y * pic->w + (int)x];
                        ink = 0xFF000000 | v;
                    }
                } else if (tool == T_TEXT) {
                    if (!was_text) {
                        O.kind = T_TEXT;
                        *O.text = 0;
                        O.r = R(x - 4, y - line_h(O.font, O.tsize) / 2, 0, 0);
                    }
                } else {
                    hold = 128;
                    O.kind = tool;
                    O.fresh = false;
                    O.r = R(x, y, 0, 0);
                    O.x0 = O.x1 = x;
                    O.y0 = O.y1 = y;
                }
            }
        }
    }
    if (h & H_DOWN && panning) {
        px = gx - (u->mx - u->press_x) / zoom;
        py = gy - (u->my - u->press_y) / zoom;
        fit = false;
        u->cursor = CUR_MOVE;
    } else if (h & H_DOWN && stroking) {
        if (u->mods & M_SHIFT) {
            if (fabsf(x - sx) > fabsf(y - sy)) y = sy;
            else x = sx;
        }
        if (x != lx || y != ly) stroke_to(x, y);
    } else if (h & H_DOWN && hold) {
        float dx = (u->mx - u->press_x) / zoom, dy = (u->my - u->press_y) / zoom;
        bool eq = u->mods & M_SHIFT;
        if (hold == 128) {
            float X
            = x, Y = y;
            if (eq) {
                if (lin || tool == T_LINE || tool == T_ARROW) {
                    float an = roundf(atan2f(Y - O.y0, X - O.x0) / ((float)M_PI / 12)) * (float)M_PI / 12,
                          l = hypotf(X - O.x0, Y - O.y0);
                    X
                    = O.x0 + cosf(an) * l;
                    Y = O.y0 + sinf(an) * l;
                } else {
                    float d = MAX(fabsf(X - O.x0), fabsf(Y - O.y0));
                    X
                    = O.x0 + (X < O.x0 ? -d : d);
                    Y = O.y0 + (Y < O.y0 ? -d : d);
                }
            }
            O.x1 = X;
            O.y1 = Y;
            O.r = span(O.x0, O.y0, X, Y);
            if (O.kind == T_SELECT || O.kind == T_HIDE) {
                float ax = clampf(floorf(O.r.x), 0, pic->w), ay = clampf(floorf(O.r.y), 0, pic->h),
                      bx = clampf(ceilf(O.r.x + O.r.w), 0, pic->w), by = clampf(ceilf(O.r.y + O.r.h), 0, pic->h);
                O.r = R(ax, ay, bx - ax, by - ay);
            }
        } else if (hold == 32) {
            O.x0 = hold_p[0] + dx;
            O.y0 = hold_p[1] + dy;
        } else if (hold == 64) {
            O.x1 = hold_p[2] + dx;
            O.y1 = hold_p[3] + dy;
        } else if (hold == 16) {
            if ((dx || dy) && O.kind == T_SELECT && !O.im) lift();
            O.r.x = hold_r.x + dx;
            O.r.y = hold_r.y + dy;
            if (O.kind == T_SELECT) {
                O.r.x = roundf(O.r.x);
                O.r.y = roundf(O.r.y);
            }
            O.x0 = hold_p[0] + dx;
            O.x1 = hold_p[2] + dx;
            O.y0 = hold_p[1] + dy;
            O.y1 = hold_p[3] + dy;
        } else {
            float x0 = hold_r.x, y0 = hold_r.y, x1 = x0 + hold_r.w, y1 = y0 + hold_r.h;
            if (hold & 1) x0 = MIN(x0 + dx, x1 - 1);
            if (hold & 2) x1 = MAX(x1 + dx, x0 + 1);
            if (hold & 4) y0 = MIN(y0 + dy, y1 - 1);
            if (hold & 8) y1 = MAX(y1 + dy, y0 + 1);
            if (eq && hold_r.w && hold_r.h && hold & 3 && hold & 12) {
                float k = MAX((x1 - x0) / hold_r.w, (y1 - y0) / hold_r.h);
                if (hold & 1) x0 = x1 - hold_r.w * k;
                else x1 = x0 + hold_r.w * k;
                if (hold & 4) y0 = y1 - hold_r.h * k;
                else y1 = y0 + hold_r.h * k;
            }
            if ((dx || dy) && O.kind == T_SELECT && !O.im) lift();
            O.r = R(x0, y0, x1 - x0, y1 - y0);
        }
    }
    if (!(h & H_DOWN) && !u->down) {
        if (stroking) {
            stroke_end();
            u->again = true;
        }
        if (hold == 128) {
            bool tiny = lin ? hypotf(O.x1 - O.x0, O.y1 - O.y0) < 2 : O.r.w < 2 || O.r.h < 2;
            if (O.kind == T_HIDE) {
                struct rect q = O.r;
                O.kind = -1;
                if (!tiny) {
                    before((int)q.x, (int)q.y, (int)q.w, (int)q.h, false);
                    pix_mosaic(pic, (int)q.x, (int)q.y, (int)q.w, (int)q.h, MAX(6, (int)(MIN(q.w, q.h) / 6)));
                    view_drop(&V);
                }
            } else if (tiny) O.kind = -1;
            u->again = true;
        }
        hold = 0;
        panning = false;
    }
    if (h & H_RCLICK) menu_open(u, "sheet");
    if (h & (H_HOVER | H_DOWN) && !panning)
        u->cursor = g == 16 && !(h & H_DOWN && hold == 128) ? CUR_MOVE
            : g == 32 || g == 64                            ? CUR_CROSS
            : g == 1 || g == 2                              ? CUR_EW
            : g == 4 || g == 8                              ? CUR_NS
            : g == 5 || g == 10                             ? CUR_NWSE
            : g                                             ? CUR_NESW
            : tool == T_TEXT                                ? CUR_TEXT
                                                            : CUR_CROSS;
    if (has_object()) {
        ob = O.kind == T_TEXT ? text_box() : O.r;
        os = R(p.x + ob.x * zoom, p.y + ob.y * zoom, ob.w * zoom, ob.h * zoom);
        if (O.kind == T_LINE || O.kind == T_ARROW) {
            if (hold != 128)
                for (int i = 0; i < 2; i++) {
                    float ax = p.x + (i ? O.x1 : O.x0) * zoom, ay = p.y + (i ? O.y1 : O.y0) * zoom;
                    disc(u->c, ax, ay, 5.5f, T.accent);
                    disc(u->c, ax, ay, 4, 0xFFFFFFFF);
                }
        } else {
            for (int i = 0; i < 2; i++) {
                p_begin(u->c);
                p_move(os.x, os.y);
                p_line(os.x + os.w, os.y);
                p_line(os.x + os.w, os.y + os.h);
                p_line(os.x, os.y + os.h);
                p_close();
                if (i) p_dash(4, 4);
                p_stroke(1.2f, i ? 0xFF000000 : 0xFFFFFFFF);
            }
            if (O.kind != T_TEXT && hold != 128 && os.w > 24 && os.h > 24)
                for (int i = 0; i < 4; i++) {
                    struct rect k = R(os.x + (i & 1 ? os.w : 0) - 4, os.y + (i & 2 ? os.h : 0) - 4, 8, 8);
                    round_fill(u->c, k, 2, T.accent);
                    round_fill(u->c, inset(k, 1.2f), 1.5f, 0xFFFFFFFF);
                }
        }
        if (O.kind == T_TEXT) {
            const char *ls = strrchr(O.text, '\n');
            ls = ls ? ls + 1 : O.text;
            int lines = 0;
            for (const char *q = O.text; *q; q++) lines += *q == '\n';
            float cx = os.x + (4 + text_w(O.font, O.tsize, ls)) * zoom, lh = line_h(O.font, O.tsize) * zoom;
            if (headless || fmod(u->t, 1) < 0.55)
                fill(u->c, R(cx, os.y + 2 * zoom + lines * lh, MAX(1.5f, zoom), lh), alpha(ink, 1));
            ui_wake(u, 0.3);
            if (text_focus(u, id) || u->focus == id) type_text(u);
        }
    }
    if (h & H_HOVER && !u->active && (tool == T_BRUSH || tool == T_ERASER) && !g && size * zoom > 6) {
        ring(u->c, u->mx, u->my, size * zoom / 2 * (tool == T_ERASER ? 1.6f : 1), 1, 0xA0000000);
        ring(u->c, u->mx, u->my, size * zoom / 2 * (tool == T_ERASER ? 1.6f : 1) + 1, 1, 0xA0FFFFFF);
        u->cursor = CUR_NONE;
    }
    u->c->clip = b;
}

// ---- tools and colours --------------------------------------------------------------------------
static const u32 PAL[] = { 0x1B1E27, 0x5C6370, 0x9AA1AE, 0xFFFFFF, 0xE5484D, 0xF47230, 0xF2A600, 0xFFE066, 0x30A46C,
    0x7BD389, 0x00B8A9, 0x8BE0F0, 0x257DE0, 0x8AB6F9, 0x6A4CE2, 0xC3B1FA, 0xD6409F, 0xF9B4D9, 0x8B5E3C, 0xE8CDB0 };

static void set_ink(color c) {
    ink = c | 0xFF000000;
    int i = 0;
    while (i < LEN(recent) - 1 && recent[i] != ink) i++;
    memmove(recent + 1, recent, i * sizeof(*recent));
    recent[0] = ink;
}

static bool swatch(struct ui *u, struct rect r, color c, const char *tip) {
    int h = ui_hit(u, ui_id(u, "sw", r.x, r.y), r);
    round_fill(u->c, r, 5, c);
    round_line(u->c, r, 5, 1, alpha(luma(T.bg) > 0.5f ? 0xFF000000 : 0xFFFFFFFF, h & H_HOVER ? 0.6f : 0.22f));
    if (c == ink) round_line(u->c, inset(r, -3), 7, 2, T.accent);
    if (tip) tooltip(u, r, tip);
    return h & H_CLICK;
}

static void color_panel(struct ui *u, struct rect at) {
    if (!showing_color) return;
    static float hs, sa = 1, va = 1;
    static color last;
    static char hex[8];
    if (last != ink) {
        last = ink;
        float r = (ink >> 16 & 255) / 255.0f, g = (ink >> 8 & 255) / 255.0f, b = (ink & 255) / 255.0f,
              mx = MAX(r, MAX(g, b)), mn = MIN(r, MIN(g, b)), d = mx - mn;
        va = mx;
        sa = mx > 0 ? d / mx : 0;
        if (d > 0) {
            float q = mx == r ? fmodf((g - b) / d + 6, 6) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
            hs = q / 6;
        }
        snprintf(hex, sizeof(hex), "%06X", ink & 0xFFFFFF);
    }
    struct rect r = popover(u, at, 232, 262, &showing_color), q = cut_top(&r, 140);
    int n = 24;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++)
            fill(u->c, R(q.x + i * q.w / n, q.y + j * q.h / n, q.w / n + 0.6f, q.h / n + 0.6f),
                hsv(hs, (i + 0.5f) / n, 1 - (j + 0.5f) / n));
    int h = ui_hit(u, ui_id(u, "sv", 0, 0), q);
    bool ch = false;
    if (h & H_DOWN) {
        sa = clampf((u->mx - q.x) / q.w, 0, 1);
        va = 1 - clampf((u->my - q.y) / q.h, 0, 1);
        ch = true;
    }
    ring(u->c, q.x + sa * q.w, q.y + (1 - va) * q.h, 6, 2, va > 0.6f && sa < 0.5f ? 0xFF000000 : 0xFFFFFFFF);
    cut_top(&r, 10);
    q = cut_top(&r, 14);
    for (int i = 0; i < 48; i++)
        fill(u->c, R(q.x + i * q.w / 48, q.y, q.w / 48 + 0.6f, q.h), hsv((i + 0.5f) / 48, 1, 1));
    h = ui_hit(u, ui_id(u, "hue", 0, 0), q);
    if (h & H_DOWN) {
        hs = clampf((u->mx - q.x) / q.w, 0, 0.9999f);
        ch = true;
    }
    round_line(u->c, R(q.x + hs * q.w - 4, q.y - 2, 8, q.h + 4), 3, 2, 0xFFFFFFFF);
    cut_top(&r, 12);
    q = cut_top(&r, 30);
    round_fill(u->c, cut_left(&q, 30), 6, ink);
    cut_left(&q, 8);
    if (textbox(u, q, hex, sizeof(hex), "RRGGBB", E_MONO) == 1 && strlen(hex) == 6 &&
        strspn(hex, "0123456789abcdefABCDEF") == 6) {
        ink = last = RGB(strtoul(hex, NULL, 16));
        last = 0;
    }
    if (ch) {
        ink = hsv(hs, sa, va);
        last = ink;
        snprintf(hex, sizeof(hex), "%06X", ink & 0xFFFFFF);
    }
    cut_top(&r, 8);
    q = cut_top(&r, 26);
    for (int i = 0; i < LEN(recent); i++) {
        struct rect k = cut_left(&q, 26);
        cut_left(&q, 1);
        if (recent[i] && swatch(u, inset(k, 2), recent[i], NULL)) ink = recent[i];
    }
    popover_end(u);
}

static void side(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x + r.w - 1 / u->c->s, r.y, 1 / u->c->s, r.h), T.line);
    static struct scroll sc;
    struct rect in = scroll_begin(u, r, &sc);
    in = inset2(in, 10, 10);
    float y0 = in.y, w = (in.w - 6) / 2;
    for (int i = 0; i < NTOOLS; i += 2) {
        struct rect q = cut_top(&in, 36);
        for (int k = i; k < MIN(i + 2, NTOOLS); k++) {
            if (icon_button(u, inset(cut_left(&q, w), 1), TOOL[k].icon, sfmt("%s (%c)", TOOL[k].name, TOOL[k].key),
                    tool == k ? B_ON : 0)) {
                drop_object(true);
                tool = k;
            }
            cut_left(&q, 6);
        }
    }
    cut_top(&in, 10);
    struct rect a = cut_top(&in, 44);
    struct rect pr = R(a.x + 26, a.y + 14, 34, 28), ir = R(a.x + 6, a.y, 34, 28);
    round_fill(u->c, pr, 6, paper);
    round_line(u->c, pr, 6, 1.5f, T.line);
    if (ui_hit(u, ptr_id(u, &paper), pr) & H_CLICK) {
        color t = ink;
        ink = paper;
        paper = t;
    }
    tooltip(u, pr, "The other colour: filling, eraser, background. Click to swap");
    round_fill(u->c, inset(ir, -2), 8, T.side);
    round_fill(u->c, ir, 6, ink);
    round_line(u->c, ir, 6, 1.5f, T.line);
    if (ui_hit(u, ptr_id(u, &ink), ir) & H_CLICK) showing_color = !showing_color;
    tooltip(u, ir, "Colour");
    cut_top(&in, 8);
    float s = (in.w - 6) / 2;
    for (int i = 0; i < LEN(PAL); i += 2) {
        struct rect q = cut_top(&in, 24);
        for (int k = 0; k < 2; k++) {
            if (swatch(u, inset2(R(q.x + k * (s + 6), q.y, s, 24), 1, 2), RGB(PAL[i + k]),
                    "Click: draw with it. Right click: filling and background"))
                set_ink(RGB(PAL[i + k]));
            if (u->rpressed && inside(R(q.x + k * (s + 6), q.y, s, 24), u->mx, u->my)) paper = RGB(PAL[i + k]);
        }
    }
    scroll_end(u, r, &sc, in.y - y0 + 20);
    color_panel(u, ir);
}

static void options(struct ui *u, struct rect b) {
    fill(u->c, b, T.bg);
    fill(u->c, R(b.x, b.y + b.h - 1 / u->c->s, b.w, 1 / u->c->s), T.line);
    b = inset2(b, 12, 0);
    int t = has_object() ? O.kind : tool;
    text_in(u->c, cut_left(&b, 0), A_LEFT, F_REG, 1, "", 0);
#define LAB(s)                                                              \
    {                                                                       \
        float w_ = text_w(F_REG, T.fs - 1, s) + 8;                          \
        text_in(u->c, cut_left(&b, w_), A_LEFT, F_REG, T.fs - 1, s, T.dim); \
    }
    if (t == T_SELECT) {
        bool sel = O.kind == T_SELECT;
        if (!sel) {
            LAB("Drag a frame around something to move, copy or cut it.");
            return;
        }
        struct {
            const char *l;
            int a;
        } B[] = { { "crop|Cut to this", 1 }, { "copy|Copy", 2 }, { "cut|Cut out", 3 }, { "trash|Delete", 4 } };
        for (int i = 0; i < 4; i++) {
            if (i == 0 && O.im) continue;
            float w = text_w(F_MED, T.fs, strchr(B[i].l, '|') + 1) + 48;
            if (button(u, center(cut_left(&b, w), w, 28), B[i].l, B_SMALL)) {
                if (B[i].a == 1) crop_to();
                else if (B[i].a == 2) copy_pic();
                else if (B[i].a == 3) {
                    copy_pic();
                    erase_sel();
                } else erase_sel();
                u->again = true;
                return;
            }
            cut_left(&b, 6);
        }
        text_in(u->c, b, A_RIGHT, F_REG, T.fs - 1, sfmt("%d × %d", (int)O.r.w, (int)O.r.h), T.dim);
        return;
    }
    if (t == T_FILL) { LAB("Fills an area of one colour."); }
    if (t == T_PICK) {
        LAB("Click on a colour in the picture to draw with it.");
        return;
    }
    if (t == T_HIDE) {
        LAB("Drag a frame over something that nobody should read.");
        return;
    }
    if (t == T_TEXT) {
        static const int F[] = { F_REG, F_BOLD, F_SERIF, F_MONO };
        int f = 0;
        for (int i = 0; i < 4; i++)
            if (F[i] == O.font) f = i;
        if (dropdown(u, center(cut_left(&b, 130), 130, 28), "Regular|Bold|Serif|Typewriter", &f)) O.font = F[f];
        cut_left(&b, 12);
        LAB("Size");
        float v = O.tsize;
        if (slider(u, center(cut_left(&b, 150), 150, 24), &v, 8, 200)) O.tsize = v;
        text_in(u->c, cut_left(&b, 40), A_CENTER, F_REG, T.fs - 1, sfmt("%d", O.tsize), T.text);
    } else if (t != T_FILL) {
        LAB("Size");
        float v = sqrtf(size);
        if (slider(u, center(cut_left(&b, 150), 150, 24), &v, 1, 14)) size = MAX(1, (int)lroundf(v * v));
        text_in(u->c, cut_left(&b, 40), A_CENTER, F_REG, T.fs - 1, sfmt("%d", size), T.text);
    }
    cut_left(&b, 8);
    if (t != T_ERASER && b.w > 200) {
        LAB("Strength");
        slider(u, center(cut_left(&b, 100), 100, 24), &opacity, 0.05f, 1);
        text_in(u->c, cut_left(&b, 46), A_CENTER, F_REG, T.fs - 1, sfmt("%d%%", (int)lroundf(opacity * 100)), T.text);
        cut_left(&b, 8);
    }
    if (t == T_BRUSH && b.w > 90) {
        int s = soft;
        if (checkbox(u, center(cut_left(&b, 90), 90, 24), "Soft", &s)) soft = s;
    }
    if (t >= T_RECT && t <= T_STAR && b.w > 200)
        segmented(u, center(cut_left(&b, 240), 240, 28), "Outline|Filled|Both", &fills);
}

// ---- dialogs and the frame ----------------------------------------------------------------------
static void size_dialog(struct ui *u) {
    bool nu_ = showing_new;
    struct rect r = modal(u, 340, nu_ ? 250 : 270, nu_ ? "New picture" : "Size of the picture"), f = cut_bottom(&r, 34);
    struct rect s = cut_top(&r, 34);
    float w = (s.w - 34) / 2;
    int a = textbox(u, cut_left(&s, w), nw, sizeof(nw), "Width", E_NUMBER | E_CENTER | E_FOCUS);
    text_in(u->c, cut_left(&s, 34), A_CENTER, F_REG, T.fs, "×", T.dim);
    int b = textbox(u, s, nh, sizeof(nh), "Height", E_NUMBER | E_CENTER);
    cut_top(&r, 12);
    if (nu_) {
        text_in(u->c, cut_top(&r, 22), A_LEFT, F_REG, T.fs - 1, "Background", T.dim);
        segmented(u, cut_top(&r, 32), "White|Second colour|Transparent", &new_bg);
    } else {
        if (keep_ratio && a == 1) snprintf(nh, sizeof(nh), "%d", MAX(1, (int)lroundf(atof(nw) * pic->h / pic->w)));
        if (keep_ratio && b == 1) snprintf(nw, sizeof(nw), "%d", MAX(1, (int)lroundf(atof(nh) * pic->w / pic->h)));
        checkbox(u, cut_top(&r, 28), "Keep the proportions", &keep_ratio);
        radio(u, cut_top(&r, 28), "Stretch the picture", &scale_it, 1);
        radio(u, cut_top(&r, 28), "Add or cut off at the edges", &scale_it, 0);
    }
    int W = atoi(nw), H = atoi(nh);
    bool ok = W > 0 && H > 0 && W <= 12000 && H <= 12000;
    if (button(u, cut_right(&f, 110), nu_ ? "Create" : "Change", B_PRIMARY | (ok ? 0 : B_OFF)) ||
        (ok && ui_accept(u))) {
        if (nu_) new_pic(W, H, new_bg == 0 ? 0xFFFFFFFF : new_bg == 1 ? paper : 0);
        else {
            drop_object(true);
            struct image *m =
                scale_it ? image_scaled(pic, W, H) : pix_crop(pic, (pic->w - W) / 2, (pic->h - H) / 2, W, H);
            if (m && !scale_it && paper >> 24) {
                u32 v = premul(paper);
                int x0 = (W - pic->w) / 2, y0 = (H - pic->h) / 2;
                for (int j = 0; j < H; j++)
                    for (int i = 0; i < W; i++)
                        if (i < x0 || j < y0 || i >= x0 + pic->w || j >= y0 + pic->h) m->px[(size_t)j * W + i] = v;
            }
            whole(m);
            fit = true;
        }
        showing_new = showing_size = false;
    }
    cut_right(&f, 8);
    if (button(u, cut_right(&f, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) showing_new = showing_size = false;
    modal_end(u);
}

static void want_new(void) {
    if (changed()) {
        then_new = true;
        asking = 1;
    } else {
        showing_new = true;
    }
}

static void want_open(const char *p) {
    snprintf(then_path, sizeof(then_path), "%s", p);
    if (changed()) {
        then_open = true;
        asking = 1;
    } else open_pic(p);
}

static void go_on(void) {
    if (closing) {
        win_close(win);
        return;
    }
    if (then_new) showing_new = true;
    if (then_open) open_pic(then_path);
    then_new = then_open = false;
}

static bool may_close(void *d) {
    (void)d;
    if (!changed()) return true;
    closing = true;
    asking = 1;
    win_redraw(win);
    return false;
}

static void pick_open(void) {
    pick = (struct picker){ .open = true, .exts = PIX_EXTS, .title = "Open a picture" };
    snprintf(pick.dir, sizeof(pick.dir), "%s/Pictures", home_dir());
    struct stat st;
    if (stat(pick.dir, &st)) snprintf(pick.dir, sizeof(pick.dir), "%s", home_dir());
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (u->dropped) want_open(u->dropped);
    struct rect b, r = header_bar(u, 42, &b);
#define TB(sd, ic, tip, fl) icon_button(u, center(cut_##sd(&b, 34), 32, 32), ic, tip, fl)
    if (TB(left, "menu", "Menu", 0)) menu_open(u, "main");
    if (TB(left, "save", "Save (Ctrl+S)", 0)) {
        if (*path) save_to(path);
        else save_as();
    }
    if (TB(left, "undo", "Undo (Ctrl+Z)", nu || has_object() ? 0 : B_OFF)) undo();
    if (TB(left, "redo", "Redo (Ctrl+Y)", nr ? 0 : B_OFF)) redo_();
    if (u->w > 560) {
        if (TB(right, "copy", "Copy the picture", 0)) copy_pic();
        if (TB(right, "paste", "Paste (Ctrl+V)", 0)) { paste_pic(); }
    }
    text_in(u->c, b, A_CENTER, F_MED, T.fs,
        sfmt("%s%s", *path ? base_name(path) : "New picture", changed() ? " •" : ""), T.text);
    struct rect sd = cut_left(&r, 88);
    options(u, cut_top(&r, 42));
    struct rect ft = cut_bottom(&r, 28);
    fill(u->c, ft, T.side);
    fill(u->c, R(ft.x, ft.y, ft.w, 1 / u->c->s), T.line);
    struct rect f = inset2(ft, 10, 0);
    text_in(u->c, cut_left(&f, 150), A_LEFT, F_REG, T.fs - 1, sfmt("%d × %d pixels", pic->w, pic->h), T.dim);
    if (icon_button(u, center(cut_right(&f, 28), 24, 24), "zoom-in", "Larger (Ctrl++)", B_SMALL))
        zoom_at(u, r, zoom * 1.25f, r.x + r.w / 2, r.y + r.h / 2);
    if (button(u, center(cut_right(&f, 56), 54, 22), sfmt("%d%%", (int)lroundf(zoom * 100)), B_GHOST | B_SMALL)) {
        if (fit) zoom_at(u, r, 1, r.x + r.w / 2, r.y + r.h / 2);
        else fit = true;
    }
    if (icon_button(u, center(cut_right(&f, 28), 24, 24), "zoom-out", "Smaller (Ctrl+-)", B_SMALL))
        zoom_at(u, r, zoom / 1.25f, r.x + r.w / 2, r.y + r.h / 2);
    sheet_(u, r);
    side(u, sd);
    int m = menu(u, "main",
        "file-plus:New…\tCtrl+N|folder-open:Open…\tCtrl+O|save:Save\tCtrl+S|save:Save as…\tCtrl+Shift+S|-|maximize:Size of the picture…|rotate:Turn to the right|rotate-left:Turn to the left|flip:Mirror|flip-v:Turn upside down|-|image:Open in Images");
    if (m >= 0) {
        u->again = true;
        if (m == 0) want_new();
        else if (m == 1) pick_open();
        else if (m == 2 && *path) save_to(path);
        else if (m == 2 || m == 3) save_as();
        else if (m == 5) {
            snprintf(nw, sizeof(nw), "%d", pic->w);
            snprintf(nh, sizeof(nh), "%d", pic->h);
            showing_size = true;
        } else if (m >= 6 && m <= 9) turn_all(m == 6 ? 6 : m == 7 ? 8 : m == 8 ? 2 : 4);
        else if (m == 11) {
            if (*path) launch(sfmt("images %s", shell_quote(path)));
            else say("Save the picture first.", true);
        }
    }
    m = menu(u, "sheet", "paste:Paste\tCtrl+V|copy:Copy\tCtrl+C|select:Select all\tCtrl+A");
    if (m == 0) paste_pic();
    else if (m == 1) copy_pic();
    else if (m == 2) select_all();
    if (m >= 0) u->again = true;
    if (showing_new || showing_size) size_dialog(u);
    if (asking) {
        int k = asking == 1
            ? confirm(u, "Save the changes?",
                  *path ? sfmt("“%s” has been changed.", base_name(path)) : "This picture has not been saved yet.",
                  "Save", "Do not save", 0)
            : 0;
        if (k == 1) {
            asking = 0;
            if (*path) {
                if (save_to(path)) go_on();
                else closing = false;
            } else {
                save_as();
            }
        } else if (k == 2) {
            asking = 0;
            if (u->key == KEY_ESC) closing = then_new = then_open = false;
            else go_on();
        }
    }
    if (filepick(u, &pick)) {
        if (pick.save) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s", pick.path);
            if (!ext_in(p, "png jpg jpeg bmp")) strncat(p, ".png", sizeof(p) - strlen(p) - 1);
            if (save_to(p) && (closing || then_new || then_open)) go_on();
        } else want_open(pick.path);
    } else if (!pick.open && !asking && closing) closing = false;
    if ((!u->was_typing || u->focus == text_id) && !pick.open && !asking && !showing_new && !showing_size &&
        !u->pop.id) {
        if (ui_key(u, M_CTRL, 'Z')) {
            undo();
            u->again = true;
        }
        if (ui_key(u, M_CTRL, 'Y') || ui_key(u, M_CTRL | M_SHIFT, 'Z')) {
            redo_();
            u->again = true;
        }
        if (ui_key(u, M_CTRL, 'S')) {
            if (*path) save_to(path);
            else save_as();
            u->again = true;
        }
        if (ui_key(u, M_CTRL | M_SHIFT, 'S')) {
            save_as();
            u->again = true;
        }
        if (ui_key(u, M_CTRL, 'N')) {
            want_new();
            u->again = true;
        }
        if (ui_key(u, M_CTRL, 'O')) {
            pick_open();
            u->again = true;
        }
        if (ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL, '=')) zoom_at(u, r, zoom * 1.25f, r.x + r.w / 2, r.y + r.h / 2);
        if (ui_key(u, M_CTRL, '-')) zoom_at(u, r, zoom / 1.25f, r.x + r.w / 2, r.y + r.h / 2);
        if (ui_key(u, M_CTRL, '0')) {
            fit = true;
            u->again = true;
        }
        if (ui_key(u, M_CTRL, '1')) zoom_at(u, r, 1, r.x + r.w / 2, r.y + r.h / 2);
        if (O.kind == T_TEXT) {
            if (ui_key(u, 0, KEY_ESC)) {
                drop_object(true);
                u->again = true;
            }
        } else {
            if (ui_key(u, M_CTRL, 'V')) {
                paste_pic();
                u->again = true;
            }
            if (ui_key(u, M_CTRL, 'C')) {
                copy_pic();
                u->again = true;
            }
            if (ui_key(u, M_CTRL, 'X') && O.kind == T_SELECT) {
                copy_pic();
                erase_sel();
                u->again = true;
            }
            if (ui_key(u, M_CTRL, 'A')) {
                select_all();
                u->again = true;
            }
            if (has_object() && (ui_key(u, 0, KEY_DELETE) || ui_key(u, 0, KEY_BACKSPACE))) {
                erase_sel();
                u->again = true;
            }
            if (has_object() && (ui_key(u, 0, KEY_ESC) || ui_key(u, 0, KEY_ENTER))) {
                drop_object(true);
                u->again = true;
            }
            if (has_object()) {
                int dx = ui_key(u, 0, KEY_RIGHT) - ui_key(u, 0, KEY_LEFT),
                    dy = ui_key(u, 0, KEY_DOWN) - ui_key(u, 0, KEY_UP);
                if (dx || dy) {
                    lift();
                    O.r.x += dx;
                    O.r.y += dy;
                    O.x0 += dx;
                    O.x1 += dx;
                    O.y0 += dy;
                    O.y1 += dy;
                    u->again = true;
                }
            }
            if (ui_key(u, 0, '[')) {
                size = MAX(1, size - MAX(1, size / 8));
                u->again = true;
            }
            if (ui_key(u, 0, ']')) {
                size = MIN(196, size + MAX(1, size / 8));
                u->again = true;
            }
            for (int i = 0; i < NTOOLS; i++)
                if (ui_key(u, 0, TOOL[i].key)) {
                    drop_object(true);
                    tool = i;
                    u->again = true;
                }
        }
    }
    say_frame(u);
}

int app_paint(int argc, char **argv) {
    prefs_load();
    win = win_open("Paint", "paint", 1040, 700, 0, frame, NULL);
    win->may_close = may_close;
    new_pic(1280, 800, 0xFFFFFFFF);
    if (argc > 1) open_pic(argv[1]);
    return app_run();
}
