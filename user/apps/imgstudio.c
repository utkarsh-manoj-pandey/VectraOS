// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Image Studio: the window with the picture, its tools and handles, the start page and the dialog that saves.
// The picture is never changed, only the list of what shall become of it (studio.h), so every step can be undone.
#include "imgstudio.h"

struct studio I = { .sel = -1,
    .text_of = -1,
    .fit = true,
    .z = 1,
    .brush = .015f,
    .ink = 0xFFE5484D,
    .width = .3f,
    .opacity = 1,
    .shape = SO_ARROW };
const char *const TOOL_NAME[NTL] = { "Looks", "Adjust", "Effects", "Crop and turn", "Size", "Retouch", "Hide", "Text",
    "Draw", "Shapes", "Picture", "Frame", "Layers" };
static const char *const TOOL_SHORT[NTL] = { "Looks", "Adjust", "Effects", "Crop", "Size", "Retouch", "Hide", "Text",
    "Draw", "Shapes", "Picture", "Frame", "Layers" };
static const char *const TOOL_ICON[NTL] = { "wand", "sliders", "sparkle", "crop", "fullscreen", "brush", "eye-off",
    "text", "edit", "shapes", "image", "square", "layers" };
static struct picker pick;
static int asking, leaving;  // leaving: 1 the window closes, 2 another picture comes, 3 the start page
static char then_path[PATH_MAX];

// ---- steps
// ----------------------------------------------------------------------------------------------------------------------
static void forget(struct sdoc **list, int *n) {
    while (*n) st_free(list[--*n]);
}

void is_keep(const void *what) {
    if (what && I.held == what) return;
    I.held = what;
    forget(I.next, &I.nnext);
    if (I.npast == MOST_STEPS) st_free(I.past[0]), memmove(I.past, I.past + 1, --I.npast * sizeof(*I.past));
    I.past[I.npast++] = st_clone(I.d);
}

void is_changed(void) { I.rev++; }

void is_undo(bool redo) {
    struct sdoc **from = redo ? I.next : I.past, **to = redo ? I.past : I.next;
    int *a = redo ? &I.nnext : &I.npast, *b = redo ? &I.npast : &I.nnext;
    if (!*a) return;
    if (*b == MOST_STEPS) st_free(to[0]), memmove(to, to + 1, --*b * sizeof(*to));
    to[(*b)++] = I.d, I.d = from[--*a];
    if (I.sel >= I.d->no) I.sel = -1;
    I.text_of = -1, I.held = NULL, is_changed();
}

void is_add(struct sobj o) { st_add(I.d, o), I.sel = I.d->no - 1, I.text_of = -1, is_changed(); }

void is_fit_text(struct sobj *o) {
    float w = 0, h = 0, m = o->x + o->w / 2;
    for (const char *s = o->text ? o->text : "";;) {
        int n = strcspn(s, "\n");
        w = MAX(w, text_wn(o->font, o->size, s, n)), h += line_h(o->font, o->size);
        if (!s[n]) break;
        s += n + 1;
    }
    w = MAX(w, o->size * .3f);
    if (o->w) o->x = m - w / 2;
    o->w = w, o->h = h;
}

// ---- looks of one's own
// ------------------------------------------------------------------------------------------------------------
void looks_save(void) {
    char *b = malloc(I.nown * (sizeof(struct slook) * 2 + 64) + 1), *p = b;
    for (int i = 0; i < I.nown; i++) {
        p += sprintf(p, "1 %d ", (int)sizeof(struct slook));
        for (size_t k = 0; k < sizeof(struct slook); k++) p += sprintf(p, "%02x", ((u8 *)&I.own[i].l)[k]);
        p += sprintf(p, " %s\n", I.own[i].name);
    }
    if (write_file(config_path("looks"), b, p - b)) say("The looks cannot be saved", true);
    free(b);
}

static void looks_load(void) {
    char *b = read_file(config_path("looks"), NULL);
    for (char *s = b, *e; s && *s && I.nown < OWN_LOOKS; s = e) {
        e = s + strcspn(s, "\n");
        if (*e) *e++ = 0;
        int v, size, at = 0;
        if (sscanf(s, "%d %d %n", &v, &size, &at) != 2 || v != 1 || size != sizeof(struct slook) ||
            (int)strlen(s) < at + size * 2 + 2)
            continue;
        struct slook l;
        bool ok = true;
        for (int k = 0; k < size; k++) {
            unsigned x;
            ok &= sscanf(s + at + k * 2, "%2x", &x) == 1, ((u8 *)&l)[k] = x;
        }
        const float *f = &l.expo;
        for (int k = 0; ok && k < 10; k++) ok = f[k] >= -2 && f[k] <= 2;
        for (int k = 0; ok && k < 4; k++) ok = l.curve[k].n >= 0 && l.curve[k].n <= CPTS;
        if (!ok || l.preset < 0 || l.preset >= ST_PRESETS || l.fx < 0 || l.fx >= NFXS || l.blur < 0 || l.blur >= NSB)
            continue;
        snprintf(I.own[I.nown].name, sizeof(I.own[0].name), "%s", s + at + size * 2 + 1), I.own[I.nown++].l = l;
    }
    free(b);
}

// ---- painting in the background
// ------------------------------------------------------------------------------------------------------
struct shot {  // a part of the result, or a small picture of a look
    struct image *m;
    float z;
    int x, y, x1, y1;
    u32 rev;
    int thumb;
    bool draft;
};
static struct shot seen, J;
static struct sdoc *Jd;
static struct task job;
static bool running, old_seen;
static u32 Jhist[4][256];
static double began, took;

static void paint_fn(struct task *t) {
    bool plain = J.z <= I.src.pk * 1.05f;
    J.m = st_see(Jd, &I.src, J.z, !J.draft && !plain, J.x, J.y, J.x1, J.y1, &t->stop);
    if (J.m && J.thumb < 0) st_hist(J.m, Jhist);
    draw_done();
}

static void paint_done(struct task *t) {
    running = false;
    st_free(Jd), Jd = NULL;
    if (!J.m) return;
    if (J.thumb >= 0) {
        image_free(I.thumb[J.thumb]), I.thumb[J.thumb] = J.m;
    } else {
        if (!J.draft) took = now_s() - began;
        image_free(seen.m), seen = J, old_seen = false;
        memcpy(I.hist, Jhist, sizeof(Jhist));
    }
    J.m = NULL;
}

static void paint_stop(void) {  // before the file changes
    if (!running) return;
    job.stop = true;
    task_finish(&job);
}

static struct sdoc *shown(void) {  // what the view shows: with the tool for cropping the whole picture
    struct sdoc *d = st_clone(I.d);
    if (I.tool == TL_CROP) d->g.x = d->g.y = 0, d->g.w = d->g.h = 1, d->frame = SF_NONE;
    if (I.compare) {
        struct sdoc f;
        struct sgeo g = d->g;
        st_wipe(d), st_fresh(&f), f.g = g, *d = f;
    }
    return d;
}

void is_view(float *w, float *h) {
    int a, b;
    struct sgeo g = I.d->g;
    if (I.tool == TL_CROP) g.x = g.y = 0, g.w = g.h = 1;
    st_size(&I.src, &g, &a, &b);
    *w = a, *h = b;
}

static u32 look_rev(void) { return I.rev * 4 + (I.tool == TL_CROP) * 2 + I.compare; }

static void want(struct ui *u, struct rect a) {
    float W, H, s = u->c->s;
    is_view(&W, &H);
    int x0 = CLAMP((int)floorf(I.cx * I.z - a.w * s / 2), 0, (int)(W * I.z)),
        y0 = CLAMP((int)floorf(I.cy * I.z - a.h * s / 2), 0, (int)(H * I.z)),
        x1 = CLAMP((int)ceilf(I.cx * I.z + a.w * s / 2), 0, MAX(1, (int)lroundf(W * I.z))),
        y1 = CLAMP((int)ceilf(I.cy * I.z + a.h * s / 2), 0, MAX(1, (int)lroundf(H * I.z)));
    if (x1 <= x0 || y1 <= y0 || I.busy) return;
    float z = MIN(I.z, 4);  // pixels larger than that are drawn as squares
    float f = z / I.z;
    x0 *= f, y0 *= f, x1 = ceilf(x1 * f), y1 = ceilf(y1 * f);
    u32 rev = look_rev();
    bool same = seen.m && seen.rev == rev,
         there = same && !seen.draft && fabsf(seen.z - z) < 1e-6f && seen.x <= x0 && seen.y <= y0 && seen.x1 >= x1 &&
        seen.y1 >= y1;
    if (running) {
        if (J.thumb < 0 && !J.draft && J.rev != rev) job.stop = true;
        return;
    }
    if (there) {  // time for the small pictures of the looks
        u32 g = hash_bytes(&I.d->g, sizeof(I.d->g), 5) | 1;
        if (I.tool != TL_LOOKS || u->down) return;
        static int at;
        if (I.thumbs_of != g) I.thumbs_of = g, at = 0;
        if (at >= ST_PRESETS) return;
        struct sdoc *d = malloc(sizeof(*d));
        st_fresh(d), d->g = I.d->g, d->l.preset = at;
        int w, h;
        st_size(&I.src, &d->g, &w, &h);
        float k = MAX(82 * s / w, 60 * s / h);
        int tw = MIN(82 * s, MAX(1, (int)(w * k))), th = MIN(60 * s, MAX(1, (int)(h * k))), tx = (w * k - tw) / 2,
            ty = (h * k - th) / 2;
        J = (struct shot){ .z = k, .x = tx, .y = ty, .x1 = tx + tw, .y1 = ty + th, .thumb = at++, .draft = true };
        Jd = d;
    } else {
        bool draft = !same && took > .06f && (x1 - x0) * (double)(y1 - y0) > 3e5;
        J = (struct shot){ .z = z, .x = x0, .y = y0, .x1 = x1, .y1 = y1, .rev = rev, .thumb = -1, .draft = draft };
        if (draft) {
            float q = sqrtf(2.2e5 / ((x1 - x0) * (double)(y1 - y0)));
            J.z *= q, J.x *= q, J.y *= q, J.x1 = ceilf(x1 * q), J.y1 = ceilf(y1 * q);
        } else {  // a little more than is seen, so that moving looks smooth
            int mx = (x1 - x0) / 8, my = (y1 - y0) / 8;
            J.x = MAX(0, x0 - mx), J.y = MAX(0, y0 - my), J.x1 = MIN((int)lroundf(W * z), x1 + mx),
            J.y1 = MIN((int)lroundf(H * z), y1 + my);
        }
        Jd = shown();
    }
    began = now_s(), running = true;
    task_start(&job, paint_fn, paint_done, NULL);
}

// ---- opening
// ------------------------------------------------------------------------------------------------------------------------------
static bool dirty(void) { return I.open && I.rev != I.saved; }

static void drop_file(void) {
    paint_stop();
    st_close(&I.src);
    if (I.map) {
        if (I.mapped) file_unmap(I.map, I.mapn);
        else free((void *)I.map);
    }
    I.map = NULL;
    st_free(I.d), I.d = NULL, forget(I.past, &I.npast), forget(I.next, &I.nnext);
    image_free(seen.m), seen = (struct shot){ 0 };
    for (int i = 0; i < LEN(I.thumb); i++) image_free(I.thumb[i]), I.thumb[i] = NULL;
    I.thumbs_of = 0, I.open = false, I.sel = I.text_of = -1, I.picking = I.compare = false, I.ratio = 0, *I.path = 0;
}

static void recent_add(const char *path) {
    char *old = read_file(config_path("imgstudio-recent"), NULL), *b = NULL;
    size_t n = 0;
    FILE *f = open_memstream(&b, &n);
    fprintf(f, "%s\n", path);
    int k = 0;
    for (char *s = old; s && *s; s += strcspn(s, "\n"), s += *s == '\n') {
        int l = strcspn(s, "\n");
        if (l && k < 11 && !((int)strlen(path) == l && !strncmp(path, s, l))) fprintf(f, "%.*s\n", l, s), k++;
    }
    fclose(f);
    write_file(config_path("imgstudio-recent"), b, n);
    free(b), free(old);
}

static bool begin(const void *d, size_t n, bool mapped, const char *path) {
    struct ssrc s;
    char err[200] = "";
    if (!st_open(&s, d, n, err, sizeof(err))) {
        say(err, true);
        if (mapped) file_unmap(d, n);
        else free((void *)d);
        return false;
    }
    drop_file();
    I.src = s, I.map = d, I.mapn = n, I.mapped = mapped, I.open = true;
    I.d = malloc(sizeof(*I.d)), st_fresh(I.d);
    I.saved = ++I.rev, I.fit = true, took = 0;
    snprintf(I.path, sizeof(I.path), "%s", path ? path : ""),
        snprintf(I.name, sizeof(I.name), "%s", path ? base_name(path) : "New picture");
    if (I.src.less) say(sfmt("This picture is very large. It is edited with %d × %d pixels.", s.w, s.h), false);
    return true;
}

bool is_open(const char *path) {
    char full[PATH_MAX];
    size_t n;
    if (!realpath(path, full)) snprintf(full, sizeof(full), "%s", path);
    const void *d = file_map(full, &n);
    if (!d) return say(sfmt("“%s”: %s", base_name(full), strerror(errno)), true), false;
    if (!begin(d, n, true, full)) return false;
    recent_add(full);
    return true;
}

static void fresh(int w, int h, u32 col) {  // an empty sheet
    char p[PATH_MAX], err[200] = "";
    snprintf(p, sizeof(p), "/tmp/.sheet-%d", getpid());
    struct pixout *o = po_open(p, PO_PNG, w, h, &(struct pohow){ .alpha = true }, err, sizeof(err));
    u32 *row = malloc((size_t)w * 4);
    for (int x = 0; row && x < w; x++) row[x] = col;
    for (int y = 0; o && row && y < h; y++) po_rows(o, row, 1, w);
    free(row);
    if (!o || !po_close(o, true, err, sizeof(err))) return say(err, true);
    size_t n;
    char *b = read_file(p, &n);
    unlink(p);
    if (b) begin(b, n, false, NULL), I.tool = TL_DRAW;
}

static void leave(int how, const char *path) {
    leaving = how, *then_path = 0;
    if (path) snprintf(then_path, sizeof(then_path), "%s", path);
    if (dirty()) return;
    if (how == 1) win_least(I.win, 0, 0), exit(0);
    if (how == 2) is_open(then_path);
    if (how == 3) drop_file();
    leaving = 0;
}

static bool may_close(void *x) {
    if (I.batch && !batch_leave()) return say("The pictures are still being written", false), false;
    if (I.busy) return say("The picture is still being written", false), false;
    if (!dirty()) return true;
    leaving = 1;
    return false;
}

void is_ask(int what) {
    asking = what;
    pick = (struct picker){ .open = true,
        .exts = PIX_EXTS,
        .title = what == ASK_PICTURE ? "Put a picture on it"
            : what == ASK_BATCH      ? "Add pictures"
                                     : "Open a picture" };
    if (what == ASK_FOLDER) pick.exts = NULL, pick.dirs = true, pick.title = "Where the pictures go";
    if (*I.path && what != ASK_FOLDER)
        snprintf(pick.dir, sizeof(pick.dir), "%.*s", (int)MAX(1, base_name(I.path) - I.path - 1), I.path);
}

void is_picture(const char *path) {
    size_t n;
    char *b = read_file(path, &n);
    int w, h, W, H;
    if (!b || !image_size(b, n, &w, &h)) {
        free(b);
        return say("This picture cannot be read", true);
    }
    float tw, th;
    st_canvas(&I.src, &I.d->g, &tw, &th), st_size(&I.src, &I.d->g, &W, &H);
    float k = MIN(W * .4f / w, H * .4f / h);
    struct sobj o = { .kind = SO_PIC, .w = w * k, .h = h * k, .alpha = 1, .s = sshare_new() };
    o.s->b = (u8 *)b, o.s->n = n;
    o.x = I.d->g.x * tw + (W - o.w) / 2, o.y = I.d->g.y * th + (H - o.h) / 2;
    is_keep(NULL), is_add(o);
}

// ---- turning: what lies on the picture goes along
// -----------------------------------------------------------------------------------------
static void obj_turn(struct sobj *o, float tw, float th, bool right) {
    if (o->kind == SO_LINE || o->kind == SO_ARROW) {
        float x = o->x, y = o->y, w = o->w, h = o->h;
        if (right) o->x = th - y, o->y = x, o->w = -h, o->h = w;
        else o->x = y, o->y = tw - x, o->w = h, o->h = -w;
        return;
    }
    float cx = o->x + o->w / 2, cy = o->y + o->h / 2, nx = right ? th - cy : cy, ny = right ? cx : tw - cx;
    if (o->kind == SO_AREA) {
        float w = o->w;
        o->w = o->h, o->h = w;
    } else {
        o->turn += right ? 90 : -90;
        if (o->turn > 180) o->turn -= 360;
        if (o->turn < -180) o->turn += 360;
    }
    o->x = nx - o->w / 2, o->y = ny - o->h / 2;
}

void is_turn(int q) {
    struct sgeo *g = &I.d->g, n = *g;
    float tw, th;
    st_canvas(&I.src, g, &tw, &th);
    is_keep(NULL), g = &I.d->g;
    n.turn = (g->turn + (q > 0 ? 1 : 3)) & 3;
    if (q > 0) n.x = 1 - g->y - g->h, n.y = g->x, n.px = -g->py, n.py = g->px;
    else n.x = g->y, n.y = 1 - g->x - g->w, n.px = g->py, n.py = -g->px;
    n.w = g->h, n.h = g->w, *g = n;
    for (int i = 0; i < I.d->no; i++) obj_turn(&I.d->o[i], tw, th, q > 0);
    if (I.d->out_w && I.d->out_h) q = I.d->out_w, I.d->out_w = I.d->out_h, I.d->out_h = q;
    I.fit = true, I.ratio = 0, is_changed();
}

void is_mirror(bool down) {
    is_keep(NULL);
    struct sgeo *g = &I.d->g;
    float tw, th;
    st_canvas(&I.src, g, &tw, &th);
    if (down ^ (g->turn & 1)) g->fy = !g->fy;
    else g->fx = !g->fx;
    g->angle = -g->angle;
    if (down) g->y = 1 - g->y - g->h, g->py = -g->py;
    else g->x = 1 - g->x - g->w, g->px = -g->px;
    for (int i = 0; i < I.d->no; i++) {
        struct sobj *o = &I.d->o[i];
        if (o->kind == SO_LINE || o->kind == SO_ARROW) {
            if (down) o->y = th - o->y, o->h = -o->h;
            else o->x = tw - o->x, o->w = -o->w;
        } else {
            if (down) o->y = th - o->y - o->h;
            else o->x = tw - o->x - o->w;
            o->turn = -o->turn;
        }
    }
    is_changed();
}

void is_crop_to(float ratio) {  // the largest part with this shape, around the present middle
    if (!ratio) return;
    is_keep(NULL);
    struct sgeo *g = &I.d->g;
    float tw, th;
    st_canvas(&I.src, g, &tw, &th);
    float w = MIN(1, th * ratio / tw), h = MIN(1, tw / ratio / th), cx = g->x + g->w / 2, cy = g->y + g->h / 2;
    g->w = w, g->h = h, g->x = clampf(cx - w / 2, 0, 1 - w), g->y = clampf(cy - h / 2, 0, 1 - h);
    is_changed();
}

// ---- the picture and what the mouse does with it
// --------------------------------------------------------------------------------------------
static struct rect A;   // the view
static float VS;        // units of the window for a pixel of the picture
static float VW_, VH_;  // its size in pixels
static float OX, OY;    // from what is shown to the turned picture

static float sx(float x) { return A.x + A.w / 2 + (x - I.cx) * VS; }
static float sy(float y) { return A.y + A.h / 2 + (y - I.cy) * VS; }
static float px(float x) { return (x - A.x - A.w / 2) / VS + I.cx; }
static float py(float y) { return (y - A.y - A.h / 2) / VS + I.cy; }

static void zoom_to(float z, float mx, float my, float s) {
    float x = px(mx), y = py(my);
    I.z = clampf(z, .02f, 32), I.fit = false, VS = I.z / s;
    I.cx = x - (mx - A.x - A.w / 2) / VS, I.cy = y - (my - A.y - A.h / 2) / VS;
}

static struct rect obj_rect(const struct sobj *o) {  // in the window; lines may go backwards
    float x = sx(MIN(o->x, o->x + o->w) - OX), y = sy(MIN(o->y, o->y + o->h) - OY);
    return R(x, y, fabsf(o->w) * VS, fabsf(o->h) * VS);
}

static void around(const struct sobj *o, float mx, float my, float *x,
    float *y) {  // a point of the window in the object's own directions
    struct rect r = obj_rect(o);
    float a = -o->turn / 57.29578f, dx = mx - r.x - r.w / 2, dy = my - r.y - r.h / 2;
    *x = r.x + r.w / 2 + dx * cosf(a) - dy * sinf(a), *y = r.y + r.h / 2 + dx * sinf(a) + dy * cosf(a);
}

static bool hits(const struct sobj *o, float mx, float my) {
    float x, y;
    around(o, mx, my, &x, &y);
    if (o->kind == SO_LINE || o->kind == SO_ARROW) {
        float x0 = sx(o->x - OX), y0 = sy(o->y - OY), x1 = sx(o->x + o->w - OX), y1 = sy(o->y + o->h - OY),
              l = (x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0),
              t = l > 0 ? clampf(((mx - x0) * (x1 - x0) + (my - y0) * (y1 - y0)) / l, 0, 1) : 0;
        return hypotf(mx - x0 - (x1 - x0) * t, my - y0 - (y1 - y0) * t) < MAX(7, o->line * VS / 2 + 3);
    }
    if (!inside(inset(obj_rect(o), -4), x, y)) return false;
    if ((o->kind == SO_PEN || o->kind == SO_MARKER) && o->s) {
        for (int i = 0; i < o->s->n; i++)
            if (hypotf(sx(o->x + o->s->v[i * 2] - OX) - x, sy(o->y + o->s->v[i * 2 + 1] - OY) - y) <
                MAX(9, o->line * VS / 2 + 4))
                return true;
        return false;
    }
    return true;
}

static int hit_object(float mx, float my, int a, int b) {
    for (int i = I.d->no - 1; i >= 0; i--)
        if (!I.d->o[i].hidden && I.d->o[i].kind >= a && I.d->o[i].kind <= b && hits(&I.d->o[i], mx, my)) return i;
    return -1;
}

static void knob(struct ui *u, float x, float y) {
    disc(u->c, x, y, 5.5f, 0xFFFFFFFF), ring(u->c, x, y, 5.5f, 1.5f, T.accent);
}

// handles 0..7 around a box from the left upper corner to the right, 8 the middle, 9 for turning; -1
static int handles(struct ui *u, struct rect r, float deg, bool turn, bool sides) {
    int at = -1;
    float a = deg / 57.29578f, cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    for (int i = 0; i < 8 + turn; i++) {
        static const float X
        [] = { 0, .5f, 1, 1, 1, .5f, 0, 0, .5f }, Y[] = { 0, 0, 0, .5f, 1, 1, 1, .5f, 0 };
        if (i < 8 && i & 1 && !sides) continue;
        float dx = (X[i] - .5f) * r.w, dy = (Y[i] - .5f) * r.h - (i == 8 ? 26 : 0),
              x = cx + dx * cosf(a) - dy * sinf(a), y = cy + dx * sinf(a) + dy * cosf(a);
        if (i == 8) line(u->c, cx + r.h / 2 * sinf(a), cy - r.h / 2 * cosf(a), x, y, 1.5f, T.accent);
        knob(u, x, y);
        if (hypotf(u->mx - x, u->my - y) < 9) at = i == 8 ? 9 : i;
    }
    return at;
}

static void outline_box(struct ui *u, struct rect r, float deg) {
    struct turn t;
    struct canvas c = turned(u->c, &t, r, deg, false, false);
    round_line(&c, r, 0, 1.5f, T.accent);
}

static struct {  // what the mouse holds
    int what;    // 0 nothing, 1 the view, 2 an object, 3 a handle of it, 4 the crop frame, 5 something new, 6 a line, 7
                 // the source of a spot, 8 the sharp part
    int k;
    float x, y;
    struct sobj o;
    struct sgeo g;
} H;

static void crop_drag(struct ui *u) {
    struct sgeo *g = &I.d->g;
    float dx = (px(u->mx) - H.x) / VW_, dy = (py(u->my) - H.y) / VH_, x0 = H.g.x, y0 = H.g.y, x1 = x0 + H.g.w,
          y1 = y0 + H.g.h, least = 8 / MIN(VW_, VH_);
    static const float S[][2] = { { 1, 0 }, { 1.5f, 0 }, { 1.3333f, 0 } };
    (void)S;
    if (H.k == 8) {
        float lo = MIN(0, x0), hi = MAX(1, x1), a = MIN(0, y0), b = MAX(1, y1);
        x0 = clampf(x0 + dx, lo, hi - H.g.w), y0 = clampf(y0 + dy, a, b - H.g.h), x1 = x0 + H.g.w, y1 = y0 + H.g.h;
    } else {
        int k = H.k;
        bool l = k == 0 || k == 6 || k == 7, r = k >= 2 && k <= 4, t = k <= 2, b = k >= 4 && k <= 6;
        if (l) x0 = clampf(x0 + dx, -1, x1 - least);
        if (r) x1 = clampf(x1 + dx, x0 + least, 2);
        if (t) y0 = clampf(y0 + dy, -1, y1 - least);
        if (b) y1 = clampf(y1 + dy, y0 + least, 2);
        float snap = 8 / VS;  // edges of the picture are easy to find
        if (l && fabsf(x0) * VW_ < snap) x0 = 0;
        if (r && fabsf(x1 - 1) * VW_ < snap) x1 = 1;
        if (t && fabsf(y0) * VH_ < snap) y0 = 0;
        if (b && fabsf(y1 - 1) * VH_ < snap) y1 = 1;
        if (I.ratio) {  // the shape stays
            float q = H.g.w * VW_ / (H.g.h * VH_), w = (x1 - x0) * VW_, h = (y1 - y0) * VH_;
            if ((l || r) && !(t || b)) h = w / q, y0 = H.g.y + H.g.h / 2 - h / VH_ / 2, y1 = y0 + h / VH_;
            else if ((t || b) && !(l || r)) w = h * q, x0 = H.g.x + H.g.w / 2 - w / VW_ / 2, x1 = x0 + w / VW_;
            else {
                if (w / h > q) w = h * q;
                else h = w / q;
                if (l) x0 = x1 - w / VW_;
                else x1 = x0 + w / VW_;
                if (t) y0 = y1 - h / VH_;
                else y1 = y0 + h / VH_;
            }
        }
    }
    if (g->x == x0 && g->y == y0 && g->w == x1 - x0 && g->h == y1 - y0) return;
    is_keep(&H), g = &I.d->g;
    g->x = x0, g->y = y0, g->w = x1 - x0, g->h = y1 - y0;  // the view shows the whole picture: nothing to paint again
    I.saved -= I.saved == I.rev;
}

static void obj_drag(struct ui *u) {
    struct sobj *o = &I.d->o[I.sel];
    float x = px(u->mx), y = py(u->my), dx = x - H.x, dy = y - H.y;
    if (!dx && !dy && H.what == 2) return;
    is_keep(&H), o = &I.d->o[I.sel];
    if (H.what == 2) {
        o->x = H.o.x + dx, o->y = H.o.y + dy;
        float cx = o->x + o->w / 2 - OX, cy = o->y + o->h / 2 - OY,
              s = 6 / VS;  // the middle of the picture is easy to find
        if (fabsf(cx - VW_ / 2) < s) o->x += VW_ / 2 - cx;
        if (fabsf(cy - VH_ / 2) < s) o->y += VH_ / 2 - cy;
    } else if (o->kind == SO_LINE || o->kind == SO_ARROW) {
        if (H.k == 0) o->x = H.o.x + dx, o->y = H.o.y + dy, o->w = H.o.w - dx, o->h = H.o.h - dy;
        else o->w = H.o.w + dx, o->h = H.o.h + dy;
    } else if (H.k == 9) {
        struct rect r = obj_rect(o);
        float a = atan2f(u->my - r.y - r.h / 2, u->mx - r.x - r.w / 2) * 57.29578f + 90;
        if (a > 180) a -= 360;
        if (u->mods & M_SHIFT) a = roundf(a / 15) * 15;
        else if (fabsf(a - roundf(a / 90) * 90) < 3) a = roundf(a / 90) * 90;
        o->turn = a;
    } else {  // sizes, in the object's own directions; the opposite side stays
        float a = H.o.turn / 57.29578f, co = cosf(a), si = sinf(a), ux = dx * co + dy * si, uy = -dx * si + dy * co,
              least = 4 / VS;
        int k = H.k;
        bool l = k == 0 || k == 6 || k == 7, r = k >= 2 && k <= 4, t = k <= 2, b = k >= 4 && k <= 6;
        float w = MAX(least, H.o.w + (l ? -ux : r ? ux : 0)), h = MAX(least, H.o.h + (t ? -uy : b ? uy : 0));
        bool keep = (l || r) && (t || b) &&
            (o->kind == SO_TEXT || o->kind == SO_PIC || o->kind == SO_PEN || o->kind == SO_MARKER || u->mods & M_SHIFT);
        if (keep) {
            float f = MAX(w / H.o.w, h / H.o.h);
            w = H.o.w * f, h = H.o.h * f;
        }
        if (o->kind == SO_TEXT) o->size = MAX(H.o.size * w / H.o.w, 3);
        if (o->kind == SO_PEN || o->kind == SO_MARKER) {  // the points themselves
            struct sshare *n = sshare_new();
            n->n = H.o.s->n, n->v = malloc(n->n * 8);
            for (int i = 0; i < n->n; i++)
                n->v[i * 2] = H.o.s->v[i * 2] * w / H.o.w, n->v[i * 2 + 1] = H.o.s->v[i * 2 + 1] * h / H.o.h;
            if (o->s != H.o.s) sshare_drop(o->s);
            o->s = n;
        }
        float mx = (l ? H.o.w - w
                           : r ? w - H.o.w
                               : 0) /
            2,
              my = (t ? H.o.h - h
                           : b ? h - H.o.h
                               : 0) /
            2,
              cx = H.o.x + H.o.w / 2 + mx * co - my * si, cy = H.o.y + H.o.h / 2 + mx * si + my * co;
        o->w = w, o->h = h, o->x = cx - w / 2, o->y = cy - h / 2;
        if (o->kind == SO_TEXT) o->w = 0, is_fit_text(o), o->x = cx - o->w / 2, o->y = cy - o->h / 2;
    }
    is_changed();
}

static void heal_at(float x, float y) {
    float ox, oy;
    st_back(&I.src, &I.d->g, x, y, &ox, &oy);
    struct spot p = { ox, oy, I.brush * MAX(I.src.w, I.src.h) };
    if (ox < 0 || oy < 0 || ox > I.src.w || oy > I.src.h || I.d->nsp >= 400) return;
    st_heal(&I.src, &p);
    I.d->sp = realloc(I.d->sp, (I.d->nsp + 1) * sizeof(p)), I.d->sp[I.d->nsp++] = p;
    is_changed();
}

static int drawn_kind(void) { return I.tool == TL_HIDE ? SO_AREA : I.shape & 255; }

static void mouse(struct ui *u) {
    NOTE("area\tPicture");
    int h = ui_hit(u, ui_id(u, "picture", 0, 0), A);
    float x = px(u->mx), y = py(u->my), big = MAX(VW_, VH_);
    bool objects = I.tool >= TL_HIDE && I.tool <= TL_LAYERS && I.tool != TL_FRAME;
    static double tapped;
    int grip = -1;
    // what can be taken hold of
    if (objects && I.sel >= 0 && I.sel < I.d->no) {
        struct sobj *o = &I.d->o[I.sel];
        struct rect r = obj_rect(o);
        if (o->kind == SO_LINE || o->kind == SO_ARROW) {
            float ex[] = { sx(o->x - OX), sx(o->x + o->w - OX) }, ey[] = { sy(o->y - OY), sy(o->y + o->h - OY) };
            for (int i = 0; i < 2; i++) {
                knob(u, ex[i], ey[i]);
                if (hypotf(u->mx - ex[i], u->my - ey[i]) < 9) grip = i;
            }
        } else {
            outline_box(u, r, o->turn);
            grip = handles(
                u, r, o->turn, o->kind != SO_AREA, o->kind != SO_TEXT && o->kind != SO_PEN && o->kind != SO_MARKER);
        }
    }
    if (I.tool == TL_CROP) {
        struct sgeo *g = &I.d->g;
        struct rect r = R(sx(g->x * VW_), sy(g->y * VH_), g->w * VW_ * VS, g->h * VH_ * VS);
        color dark = 0x99000000;
        fill(u->c, R(A.x, A.y, A.w, r.y - A.y), dark), fill(u->c, R(A.x, r.y + r.h, A.w, A.y + A.h - r.y - r.h), dark),
            fill(u->c, R(A.x, r.y, r.x - A.x, r.h), dark),
            fill(u->c, R(r.x + r.w, r.y, A.x + A.w - r.x - r.w, r.h), dark);
        for (int i = 1; i < 3; i++)
            fill(u->c, R(r.x + r.w * i / 3, r.y, 1 / u->c->s, r.h), 0x80FFFFFF),
                fill(u->c, R(r.x, r.y + r.h * i / 3, r.w, 1 / u->c->s), 0x80FFFFFF);
        round_line(u->c, r, 0, 1.5f, 0xFFFFFFFF);
        grip = handles(u, r, 0, false, true);
        if (grip < 0 && inside(r, u->mx, u->my)) grip = 8;
        int w, hh;
        st_size(&I.src, g, &w, &hh);
        struct rect t =
            center(R(r.x, r.y + r.h - 34, r.w, 24), text_w(F_MED, T.fs - 1, sfmt("%d × %d", w, hh)) + 20, 24);
        round_fill(u->c, t, 12, 0xB0000000),
            text_in(u->c, t, A_CENTER, F_MED, T.fs - 1, sfmt("%d × %d", w, hh), 0xFFFFFFFF);
    }
    struct slook *l = &I.d->l;
    bool round = I.tool == TL_FX && (l->blur == SB_ROUND || l->blur == SB_STRIPE);
    if (round) {
        float cx = sx(l->bx * VW_), cy = sy(l->by * VH_);
        ring(u->c, cx, cy, 9, 2, 0xFFFFFFFF), ring(u->c, cx, cy, 11, 1.5f, T.accent);
        if (hypotf(u->mx - cx, u->my - cy) < 14) grip = 0;
    }
    int spot = -1;
    if (I.tool == TL_HEAL && I.d->nsp) {  // only the last one can be moved; the others are rings
        const struct spot *p = &I.d->sp[I.d->nsp - 1];
        if (!I.d->g.angle && !I.d->g.px && !I.d->g.py && !I.d->g.lens) {
            // from the picture as it was opened to the view, by looking for it
            float ox, oy, ax, ay, bx, by;
            st_back(&I.src, &I.d->g, 0, 0, &ox, &oy), st_back(&I.src, &I.d->g, 100, 0, &ax, &ay),
                st_back(&I.src, &I.d->g, 0, 100, &bx, &by);
            float a = (ax - ox) / 100, b = (ay - oy) / 100, c = (bx - ox) / 100, d = (by - oy) / 100, q = a * d - b * c,
                  k[4];
            for (int e = 0; e < 2; e++) {
                float X
                = p->x + (e ? p->dx : 0) - ox, Y = p->y + (e ? p->dy : 0) - oy;
                k[e * 2] = sx((X * d - Y * c) / q), k[e * 2 + 1] = sy((Y * a - X * b) / q);
            }
            ring(u->c, k[0], k[1], p->r * VS, 1.5f, 0xFFFFFFFF), ring(u->c, k[2], k[3], p->r * VS, 1, 0xFFFFFFFF),
                ring(u->c, k[2], k[3], p->r * VS + 1.5f, 1, 0x80000000);
            if (hypotf(u->mx - k[2], u->my - k[3]) < p->r * VS && hypotf(u->mx - k[0], u->my - k[1]) > p->r * VS)
                spot = I.d->nsp - 1;
        }
    }
    if (h & (H_HOVER | H_DOWN)) {
        static const int C[] = { CUR_NWSE, CUR_NS, CUR_NESW, CUR_EW, CUR_NWSE, CUR_NS, CUR_NESW, CUR_EW, CUR_MOVE,
            CUR_HAND };
        if (I.picking) u->cursor = CUR_CROSS;
        else if (I.tool == TL_HEAL)
            u->cursor = spot >= 0 ? CUR_MOVE : CUR_NONE,
            spot < 0 ? ring(u->c, u->mx, u->my, I.brush * MAX(VW_, VH_) * VS, 1.5f, 0xFFFFFFFF),
            ring(u->c, u->mx, u->my, I.brush * MAX(VW_, VH_) * VS + 1.5f, 1, 0x80000000) : (void)0;
        else if (grip >= 0) u->cursor = round ? CUR_MOVE : C[grip];
        else if (objects && hit_object(u->mx, u->my, 0, NSO) >= 0) u->cursor = CUR_MOVE;
        else if ((I.tool == TL_HIDE || I.tool == TL_SHAPES || (I.tool == TL_DRAW && I.pen < 2))) u->cursor = CUR_CROSS;
        else if (!I.fit) u->cursor = CUR_HAND;
        if (u->wheel) zoom_to(I.z * powf(1.15f, -u->wheel), u->mx, u->my, u->c->s);
    }
    if (h & H_HOVER && u->mpressed) H.what = 1, H.x = u->mx, H.y = u->my;
    if (h & H_PRESS) {
        u->focus = 0, H.what = 0, H.x = x, H.y = y, H.k = grip;
        int on = objects ? hit_object(u->mx, u->my, 0, NSO) : -1;
        if (I.picking) {
            float ox, oy;
            st_back(&I.src, &I.d->g, x, y, &ox, &oy);
            if (ox >= 0 && oy >= 0 && ox < I.src.w && oy < I.src.h)
                is_keep(NULL), l = &I.d->l, l->key = true, l->key_c = st_color(&I.src, ox, oy) & 0xFFFFFF,
                               I.picking = false, is_changed();
        } else if (I.tool == TL_CROP) {
            if (grip >= 0) H.what = 4, H.g = I.d->g;
            else H.what = 1, H.x = u->mx, H.y = u->my;
        } else if (round && grip >= 0) H.what = 8;
        else if (I.tool == TL_HEAL) {
            if (spot >= 0) H.what = 7;
            else is_keep(NULL), heal_at(x, y), H.what = 9, H.x = x, H.y = y;
        } else if (objects && grip >= 0) H.what = 3, H.o = I.d->o[I.sel];
        else if (I.tool == TL_DRAW && I.pen == 2) {
            int i = hit_object(u->mx, u->my, SO_PEN, SO_MARKER);
            if (i >= 0) is_keep(NULL), st_drop(I.d, i), I.sel = -1, is_changed();
        } else if (I.tool == TL_DRAW) {
            is_keep(NULL);
            float t = I.width * I.width * big / 12 * (I.pen ? 3 : 1);
            struct sobj o = { .kind = I.pen ? SO_MARKER : SO_PEN,
                .x = x + OX,
                .y = y + OY,
                .w = 1,
                .h = 1,
                .col = I.ink & 0xFFFFFF,
                .line = MAX(t, 1),
                .alpha = 1,
                .s = sshare_new() };
            o.s->v = calloc(2, 8), o.s->n = 1;
            is_add(o), H.what = 6;
        } else if (on >= 0) {
            I.sel = on, H.what = 2, H.o = I.d->o[on];
            if (I.d->o[on].kind == SO_TEXT && I.tool != TL_LAYERS) I.tool = TL_TEXT;
            if (I.d->o[on].kind == SO_TEXT && u->t - tapped < .4) u->focus = ptr_id(u, &I.text);
            tapped = u->t;
        } else if (I.tool == TL_HIDE || I.tool == TL_SHAPES) H.what = 5, I.sel = -1;
        else I.sel = -1, H.what = 1, H.x = u->mx, H.y = u->my;
    }
    if (H.what == 5 && u->down &&
        hypotf(x - H.x, y - H.y) * VS > 4) {  // now it is there, and a corner of it is in the hand
        int k = drawn_kind();
        struct sobj o = { .kind = k,
            .x = H.x + OX,
            .y = H.y + OY,
            .w = 1,
            .h = 1,
            .alpha = 1,
            .line = MAX(I.width * I.width * big / 12, 1),
            .col = I.ink & 0xFFFFFF,
            .fill = I.fill ? 0xFF000000 | I.fill : 0,
            .round = I.shape >> 8 };
        if (k == SO_AREA) o.area = I.hide, o.amount = .5f, o.col = 0, o.round = I.hide == SA_REDEYE;
        is_keep(NULL), is_add(o), H.what = 10;
    }
    if (u->down || u->btn) {
        if (H.what == 1 && (u->dx || u->dy)) I.cx -= u->dx / VS, I.cy -= u->dy / VS, I.fit = false;
        if (H.what == 2 || H.what == 3) obj_drag(u);
        if (H.what == 4) crop_drag(u);
        if (H.what == 6 && I.sel >= 0 && (u->dx || u->dy)) {  // a line grows; its box starts at the first point
            struct sobj *o = &I.d->o[I.sel];
            struct sshare *s = sshare_new();  // whoever paints the old one keeps it
            float nx = x + OX - o->x, ny = y + OY - o->y, *v = o->s->v;
            int n = o->s->n;
            if (hypotf(nx - v[n * 2 - 2], ny - v[n * 2 - 1]) * VS > 1.5f) {
                s->v = malloc((n + 1) * 8), memcpy(s->v, v, n * 8), s->n = n + 1;
                float mx = MIN(0, nx), my = MIN(0, ny);
                s->v[n * 2] = nx, s->v[n * 2 + 1] = ny;
                for (int i = 0; i <= n; i++)
                    s->v[i * 2] -= mx, s->v[i * 2 + 1] -= my, o->w = MAX(o->w, s->v[i * 2]),
                                                              o->h = MAX(o->h, s->v[i * 2 + 1]);
                o->x += mx, o->y += my, sshare_drop(o->s), o->s = s, is_changed();
            } else sshare_drop(s);
        }
        if (H.what == 7 && I.d->nsp && (u->dx || u->dy)) {
            float ax, ay, bx, by;
            st_back(&I.src, &I.d->g, x, y, &ax, &ay),
                st_back(&I.src, &I.d->g, x - u->dx / VS, y - u->dy / VS, &bx, &by);
            is_keep(&H.what), I.d->sp[I.d->nsp - 1].dx += ax - bx, I.d->sp[I.d->nsp - 1].dy += ay - by, is_changed();
        }
        if (H.what == 8 && (u->dx || u->dy))
            is_keep(&l->bx), l = &I.d->l, l->bx = clampf(x / VW_, 0, 1), l->by = clampf(y / VH_, 0, 1), is_changed();
        if (H.what == 9 && hypotf(x - H.x, y - H.y) > I.brush * MAX(VW_, VH_) * .9f) heal_at(x, y), H.x = x, H.y = y;
        if (H.what == 10 && I.sel >= 0) {
            struct sobj *o = &I.d->o[I.sel];
            float w = x - H.x, hh = y - H.y;
            if (u->mods & M_SHIFT && o->kind != SO_LINE && o->kind != SO_ARROW)
                w = copysignf(MAX(fabsf(w), fabsf(hh)), w), hh = copysignf(fabsf(w), hh);
            if (o->kind == SO_LINE || o->kind == SO_ARROW) o->w = w, o->h = hh;
            else
                o->x = H.x + OX + MIN(w, 0), o->y = H.y + OY + MIN(hh, 0), o->w = MAX(fabsf(w), 1),
                o->h = MAX(fabsf(hh), 1);
            if (u->dx || u->dy) is_changed();
        }
    } else H.what = 0;
}

static void view(struct ui *u, struct rect r) {
    float s = u->c->s;
    A = r;
    fill(u->c, r, T.dark ? 0xFF15161B : 0xFFDADCE3);
    is_view(&VW_, &VH_);
    if (I.fit) {
        float m = I.tool == TL_CROP ? 44 : 20;
        I.z = MIN(1.f * s, MIN((r.w - 2 * m) / VW_, (r.h - 2 * m) / VH_) * s), I.cx = VW_ / 2, I.cy = VH_ / 2;
        if (I.tool == TL_CROP) {  // also what the frame has around the picture
            struct sgeo *g = &I.d->g;
            float x0 = MIN(0, g->x), y0 = MIN(0, g->y), x1 = MAX(1, g->x + g->w), y1 = MAX(1, g->y + g->h);
            if (!H.what)
                I.z = MIN(1.f * s, MIN((r.w - 2 * m) / VW_ / (x1 - x0), (r.h - 2 * m) / VH_ / (y1 - y0)) * s),
                I.cx = (x0 + x1) / 2 * VW_, I.cy = (y0 + y1) / 2 * VH_;
        }
    }
    VS = I.z / s;
    float tw, th;
    st_canvas(&I.src, &I.d->g, &tw, &th);
    OX = I.tool == TL_CROP ? 0 : I.d->g.x * tw, OY = I.tool == TL_CROP ? 0 : I.d->g.y * th;
    I.cx = clampf(I.cx, 0, VW_), I.cy = clampf(I.cy, 0, VH_);
    want(u, r);
    struct box old = clip_to(u->c, r);
    struct rect p = R(sx(0), sy(0), VW_ * VS, VH_ * VS);
    shadow(u->c, p, 0, 16, 3, 0x50000000);
    pix_checker(u->c, p);
    if (seen.m) {
        float k = VS / seen.z;
        draw_image(u->c, seen.m, R(sx(0) + seen.x * k, sy(0) + seen.y * k, seen.m->w * k, seen.m->h * k), 0, 1);
    }
    mouse(u);
    u->c->clip = old;
    if ((running && now_s() - began > .5) || I.busy) spinner(u, R(r.x + r.w - 34, r.y + 12, 22, 22)), ui_wake(u, .05);
}

// ---- saving
// -------------------------------------------------------------------------------------------------------------------------------------
static struct {
    bool show;
    int kind, quality, alpha, limit;
    color paper;
    char dir[PATH_MAX], name[256];
    struct task t;
    char path[PATH_MAX], err[200];
    volatile float part;
    struct sdoc *d;
    int r, W, H;
    struct pohow how;
    int then;
    u32 rev;
} X
= { .quality = 88, .paper = 0xFFFFFFFF, .alpha = 1 };
static const int EK[] = { PO_PNG, PO_JPEG, PO_WEBP, PO_GIF, PO_TIFF, PO_BMP, PO_ICO, PO_TGA, PO_PPM, PO_QOI };

static void export_open(void) {
    if (!I.open || I.busy) return;
    X
    .show = true;
    int k = po_kind(I.name);
    static bool once;
    if (!once) {
        once = true, X
        .kind = 0;
        for (int i = 0; i < LEN(EK); i++)
            if (EK[i] == k) X
        .kind = i;
    }
    char stem[200];
    const char *dot = strrchr(I.name, '.');
    snprintf(stem, sizeof(stem), "%.*s", (int)(dot && dot > I.name ? dot - I.name : (int)strlen(I.name)), I.name);
    if (*I.path) snprintf(X.dir, sizeof(X.dir), "%.*s", (int)MAX(1, base_name(I.path) - I.path - 1), I.path);
    else snprintf(X.dir, sizeof(X.dir), "%s/Pictures", home_dir());
    snprintf(X.name, sizeof(X.name), "%s", stem);
}

static void export_fn(struct task *t) {
    X
    .r = st_save(X.d, &I.src, X.path, EK[X.kind], &X.how, X.W, X.H, &X.part, &t->stop, X.err, sizeof(X.err)),
    draw_done();
}

static void export_done(struct task *t) {
    I.busy = false;
    st_free(X.d), X
    .d = NULL;
    if (X.r) {
        say(sfmt("“%s” was not saved: %s", base_name(X.path), X.err), true);
        X
        .then = 0;
        return;
    }
    struct stat st = { 0 };
    stat(X.path, &st);
    say(sfmt("Saved “%s”, %s", base_name(X.path), size_str(st.st_size)), false);
    I.saved = X
    .rev;
    if (X.then) {
        leaving = X
        .then, X
        .then = 0;
        leave(leaving, *then_path ? strdup(then_path) : NULL);
    }
}

static void export_start(void) {
    int w, h, k = EK[X.kind];
    st_out(&I.src, I.d, &w, &h);
    if (k == PO_ICO && MAX(w, h) > 256) {
        float f = 256.f / MAX(w, h);
        w = MAX(1, lroundf(w * f)), h = MAX(1, lroundf(h * f));
    }
    mkdirs(X.dir);
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s.%s", X.dir, X.name, po_ext(k));
    struct stat a, b;
    // over the opened file only when nobody reads it any more: it is replaced as a whole, and the old one stays
    // readable
    if (!stat(p, &a) && !(*I.path && !stat(I.path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev && X.limit))
        snprintf(p, sizeof(p), "%s", free_name(X.dir, sfmt("%s.%s", X.name, po_ext(k))));
    paint_stop();
    snprintf(X.path, sizeof(X.path), "%s", p);
    X
    .d = st_clone(I.d), X
    .W = w, X
    .H = h, X
    .part = 0, X
    .rev = I.rev;
    X
    .how = (struct pohow) {
        .quality = X
        .quality, .alpha = X
        .alpha &&k != PO_BMP, .paper = X
        .paper & 0xFFFFFF
    };
    X
    .show = false, I.busy = true;
    task_start(&X.t, export_fn, export_done, NULL);
}

static void export_view(struct ui *u) {
    if (!X.show) return;
    int k = EK[X.kind], w, h;
    static char kinds[200];
    if (!*kinds)
        for (int i = 0; i < LEN(EK); i++)
            snprintf(kinds + strlen(kinds), sizeof(kinds) - strlen(kinds), "%s%s", i ? "|" : "", po_name(EK[i]));
    st_out(&I.src, I.d, &w, &h);
    struct rect r = modal(u, 460, 372, "Save the picture"), s = cut_top(&r, 36);
    text_in(u->c, cut_left(&s, 90), A_LEFT, F_REG, T.fs, "Name", T.dim);
    bool go = textbox(u, inset2(s, 0, 2), X.name, sizeof(X.name), "Name of the file", E_FOCUS) == 2;
    s = cut_top(&r, 36), text_in(u->c, cut_left(&s, 90), A_LEFT, F_REG, T.fs, "Folder", T.dim);
    if (button(u, inset2(s, 0, 2), sfmt("folder|%s", short_path(X.dir)), B_LEFT))
        asking = ASK_EXPORT, pick = (struct picker){ .open = true, .dirs = true, .title = "Where the picture goes" },
        snprintf(pick.dir, sizeof(pick.dir), "%s", X.dir);
    s = cut_top(&r, 36), text_in(u->c, cut_left(&s, 90), A_LEFT, F_REG, T.fs, "Kind", T.dim);
    dropdown(u, inset2(s, 0, 2), kinds, &X.kind);
    static const char *const ABOUT[NPO] = { "Without loss, with transparent parts. For drawings and screenshots.",
        "Small files that everything can read. For photos.",
        "Smaller than JPEG, with transparent parts. 100 is without loss.", "At most 256 colours.",
        "Without loss, for printing and archives.", "Without loss, large, read by everything.",
        "Without loss, for games and 3D programs.", "Plain numbers, for programs.", "Without loss, very fast.",
        "An icon in all usual sizes up to 256 pixels." };
    text_in(u->c, cut_top(&r, 24), A_LEFT, F_REG, T.fs - 1, ABOUT[k], T.dim);
    if (k == PO_JPEG || k == PO_WEBP) {
        float v = X
        .quality;
        s = cut_top(&r, 34), text_in(u->c, cut_left(&s, 90), A_LEFT, F_REG, T.fs, "Quality", T.dim);
        text_in(u->c, cut_right(&s, 40), A_RIGHT, F_REG, T.fs, sfmt("%d", X.quality), T.text);
        if (slider(u, inset2(s, 0, 7), &v, 10, 100)) X
        .quality = lroundf(v);
    } else if (k != PO_BMP && k != PO_PPM) checkbox(u, cut_top(&r, 34), "Keep transparent parts", &X.alpha);
    if (k == PO_JPEG || k == PO_BMP || k == PO_PPM || !X.alpha) color_row(u, &r, "Behind it", &X.paper, false);
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s.%s", X.dir, X.name, po_ext(k));
    struct stat a, b;
    bool same = *I.path && !stat(p, &a) && !stat(I.path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev;
    if (same) checkbox(u, cut_top(&r, 30), "Replace the opened file (else a new name is taken)", &X.limit);
    struct rect e = cut_bottom(&r, 38);
    text_in(u->c, cut_bottom(&r, 24), A_LEFT, F_REG, T.fs - 1, sfmt("%d × %d pixels", w, h), T.dim);
    if ((button(u, cut_right(&e, 120), "download|Save", B_PRIMARY) || ui_accept(u) || go) && *X.name &&
        !strchr(X.name, '/') && !pick.open)
        export_start();
    cut_right(&e, 8);
    if (button(u, cut_right(&e, 100), "Cancel", 0) || (!pick.open && ui_key(u, 0, KEY_ESC))) X
    .show = false, X
    .then = 0;
    modal_end(u);
}

// ---- the start page
// ---------------------------------------------------------------------------------------------------------------------------------
static bool new_ask;

static void start(struct ui *u, struct rect r) {
    static char *list;
    static double read_at = -9;
    static struct scroll sc;
    if (u->t - read_at > 2) free(list), list = read_file(config_path("imgstudio-recent"), NULL), read_at = u->t;
    struct rect in = scroll_begin(u, r, &sc);
    float y0 = in.y, w = MIN(in.w - 48, 860);
    in = R(in.x + (in.w - w) / 2, in.y + 28, w, 1e6f);
    struct rect t = cut_top(&in, 76);
    app_icon(u->c, "imgstudio", cut_left(&t, 76)), cut_left(&t, 18);
    text_in(u->c, R(t.x, t.y + 8, t.w, 34), A_LEFT, F_BOLD, 26, "Vectra Image Studio", T.text);
    text_in(u->c, R(t.x, t.y + 42, t.w, 24), A_LEFT, F_REG, T.fs + 1,
        "Edit photos, add effects and text, change size and file type. The original stays as it is.", T.dim);
    cut_top(&in, 22);
    const char *const B[] = { "folder-open|Open a picture", "file-plus|New picture", "image|Many at once",
        "paste|From the clipboard" };
    t = cut_top(&in, 44);
    int n = clip_picture() ? 4 : 3;
    for (int i = 0; i < n; i++) {
        if (button(u, inset2(cut_left(&t, w / n), 4, 0), B[i], i ? 0 : B_PRIMARY)) {
            if (!i) is_ask(ASK_OPEN);
            if (i == 1) new_ask = true;
            if (i == 2) I.batch = true;
            if (i == 3) is_open(clip_picture());
        }
    }
    cut_top(&in, 26);
    if (list && *list) heading(u, cut_top(&in, 30), "Recent pictures");
    int k = 0, cols = MAX(2, (int)(w / 170));
    float cw = w / cols;
    struct rect row = { 0 };
    pix_thumb_tick();
    for (char *s = list; s && *s && k < 12; s += strcspn(s, "\n"), s += *s == '\n') {
        char p[PATH_MAX];
        struct stat st;
        snprintf(p, sizeof(p), "%.*s", (int)strcspn(s, "\n"), s);
        if (stat(p, &st)) continue;
        if (k++ % cols == 0) row = cut_top(&in, cw * .72f + 34);
        struct rect q = inset(cut_left(&row, cw), 5), m = q;
        m.h -= 24;
        NOTE("picture\t%s", base_name(p));
        int h = ui_hit(u, ui_id(u, p, 0, 0), q);
        round_fill(u->c, m, T.rad_s, h & H_HOVER ? T.hover : T.card);
        struct image *im = pix_thumb(p, st.st_mtime, st.st_size);
        if (im) {
            float f = MIN((m.w - 12) / im->w, (m.h - 12) / im->h);
            draw_image(u->c, im, center(m, im->w * f, im->h * f), 4, 1);
        } else file_icon(u->c, p, false, center(m, 44, 44));
        text_in(u->c, R(q.x, q.y + q.h - 22, q.w, 20), A_CENTER, F_REG, T.fs - 1, base_name(p), T.dim);
        tooltip(u, q, short_path(p));
        if (h & H_CLICK) is_open(p);
    }
    if (!k) caption(u, cut_top(&in, 30), "A picture can also be dragged into this window.", A_LEFT);
    scroll_end(u, r, &sc, in.y - y0 + 30);
}

static void new_view(struct ui *u) {
    static char w[8] = "1920", h[8] = "1080";
    static int back;
    if (!new_ask) return;
    static const struct {
        const char *name;
        int w, h;
    } S[] = { { "Full HD", 1920, 1080 }, { "Square", 1080, 1080 }, { "Story", 1080, 1920 },
        { "A4, 200 dpi", 1654, 2339 }, { "Icon", 256, 256 }, { "4K", 3840, 2160 } };
    struct rect r = modal(u, 400, 262, "New picture"), s = cut_top(&r, 36), a = cut_left(&s, (s.w - 24) / 2);
    textbox(u, inset2(a, 0, 1), w, sizeof(w), "Width", E_NUMBER | E_CENTER | E_FOCUS),
        text_in(u->c, cut_left(&s, 24), A_CENTER, F_REG, T.fs, "×", T.dim),
        textbox(u, inset2(s, 0, 1), h, sizeof(h), "Height", E_NUMBER | E_CENTER);
    cut_top(&r, 6);
    for (int i = 0; i < LEN(S); i++) {
        if (i % 3 == 0) s = cut_top(&r, 34);
        if (button(u, inset2(cut_left(&s, r.w / 3), 2, 2), S[i].name, B_SMALL))
            snprintf(w, sizeof(w), "%d", S[i].w), snprintf(h, sizeof(h), "%d", S[i].h);
    }
    cut_top(&r, 6);
    segmented(u, cut_top(&r, 32), "White|Transparent|Black", &back);
    s = cut_bottom(&r, 36);
    int W = atoi(w), Hh = atoi(h);
    if ((button(u, cut_right(&s, 110), "Create", B_PRIMARY | (W < 1 || Hh < 1 ? B_OFF : 0)) || ui_accept(u)) && W > 0 &&
        Hh > 0) {
        if (W > 20000 || Hh > 20000 || (double)W * Hh > 1e8)
            say("At most 20000 pixels on a side and 100 million in all", true);
        else new_ask = false, fresh(W, Hh, back == 1 ? 0 : back ? 0xFF000000 : 0xFFFFFFFF);
    }
    cut_right(&s, 8);
    if (button(u, cut_right(&s, 100), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) new_ask = false;
    modal_end(u);
}

// ---- the window
// ---------------------------------------------------------------------------------------------------------------------------------------
static void set_tool(int t) {
    if (t == I.tool) return;
    if ((t == TL_CROP) != (I.tool == TL_CROP)) I.fit = true;
    I.tool = t, I.picking = false;
    if (t == TL_CROP) I.sel = -1;
}

static void keys(struct ui *u) {
    if (I.batch || !I.open || u->pop.id || u->layer < u->top_layer) return;
    if (ui_key(u, M_CTRL, 'S') || ui_key(u, M_CTRL | M_SHIFT, 'S') || ui_key(u, M_CTRL, 'E')) export_open();
    if (u->was_typing && u->focus) {
        if (ui_key(u, 0, KEY_ESC)) u->focus = 0;
        return;
    }
    if (ui_key(u, M_CTRL, 'Z')) is_undo(false);
    if (ui_key(u, M_CTRL | M_SHIFT, 'Z') || ui_key(u, M_CTRL, 'Y')) is_undo(true);
    if (ui_key(u, M_CTRL, '0') || ui_key(u, 0, '0')) I.fit = true;
    if (ui_key(u, M_CTRL, '1') || ui_key(u, 0, '1')) zoom_to(1, A.x + A.w / 2, A.y + A.h / 2, u->c->s);
    if (ui_key(u, 0, '+') || ui_key(u, M_CTRL, '+') || ui_key(u, 0, '=') || ui_key(u, M_CTRL, '='))
        zoom_to(I.z * 1.25f, A.x + A.w / 2, A.y + A.h / 2, u->c->s);
    if (ui_key(u, 0, '-') || ui_key(u, M_CTRL, '-')) zoom_to(I.z / 1.25f, A.x + A.w / 2, A.y + A.h / 2, u->c->s);
    if (ui_key(u, M_CTRL, 'V') && clip_picture()) is_picture(clip_picture()), I.tool = TL_PIC;
    static const char K[NTL] = { 'L', 'A', 'E', 'C', 'S', 'R', 'H', 'T', 'D', 'O', 'P', 'F', 'Y' };
    for (int i = 0; i < NTL; i++)
        if (ui_key(u, 0, K[i])) set_tool(i);
    if (ui_key(u, 0, 'B')) I.compare = !I.compare;
    if (I.sel < 0 || I.sel >= I.d->no) return;
    struct sobj *o = &I.d->o[I.sel];
    float d = 1 / VS * (u->mods & M_SHIFT ? 10 : 1);
    int m = u->mods & M_SHIFT;
    static const int A_[] = { KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN };
    for (int i = 0; i < 4; i++)
        if (ui_key(u, m, A_[i]))
            is_keep(NULL), o = &I.d->o[I.sel], i < 2 ? (o->x += i ? d : -d) : (o->y += i == 3 ? d : -d), is_changed();
    if (ui_key(u, 0, KEY_DELETE) || ui_key(u, 0, KEY_BACKSPACE))
        is_keep(NULL), st_drop(I.d, I.sel), I.sel = I.text_of = -1, is_changed();
    else if (ui_key(u, 0, KEY_ESC)) I.sel = -1;
}

static void frame(struct ui *u, void *x) {
    struct rect b, r = header_bar(u, 48, &b);
    if (!u->down) I.held = NULL;
    if (u->dropped) {
        if (I.batch) batch_add(u->dropped);
        else if (I.open && I.tool == TL_PIC) is_picture(u->dropped);
        else leave(2, strdup(u->dropped));
    }
    if (I.batch) {
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "arrow-left", "Back", B_GHOST) && batch_leave())
            I.batch = false;
        text_in(u->c, inset2(b, 10, 0), A_LEFT, F_MED, T.fs + 1, "Many pictures at once", T.text);
        batch_view(u, r);
    } else if (!I.open) {
        text_in(u->c, inset2(b, 10, 0), A_LEFT, F_MED, T.fs + 1, "Vectra Image Studio", T.text);
        start(u, r);
    } else {
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "home", "Start page", B_GHOST)) leave(3, NULL);
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "folder-open", "Open a picture", B_GHOST))
            is_ask(ASK_OPEN);
        cut_left(&b, 6);
        if (icon_button(u, center(cut_left(&b, 36), 32, 32), "undo", "Undo (Ctrl+Z)", B_GHOST | (I.npast ? 0 : B_OFF)))
            is_undo(false);
        if (icon_button(
                u, center(cut_left(&b, 36), 32, 32), "redo", "Redo (Ctrl+Shift+Z)", B_GHOST | (I.nnext ? 0 : B_OFF)))
            is_undo(true);
        if (icon_button(
                u, center(cut_left(&b, 36), 32, 32), "eye", "Before and after (B)", B_GHOST | (I.compare ? B_ON : 0)))
            I.compare = !I.compare;
        if (button(u, center(cut_right(&b, 96), 92, 32), "download|Save", B_PRIMARY)) export_open();
        cut_right(&b, 8);
        if (icon_button(
                u, center(cut_right(&b, 34), 30, 30), "fullscreen", "Whole picture (0)", B_GHOST | (I.fit ? B_ON : 0)))
            I.fit = true;
        if (icon_button(u, center(cut_right(&b, 34), 30, 30), "zoom-in", "Larger (+)", B_GHOST))
            zoom_to(I.z * 1.25f, A.x + A.w / 2, A.y + A.h / 2, u->c->s);
        struct rect z = cut_right(&b, 48);
        text_in(u->c, z, A_CENTER, F_REG, T.fs - 1, sfmt("%.0f %%", I.z * 100), T.dim);
        if (icon_button(u, center(cut_right(&b, 34), 30, 30), "zoom-out", "Smaller (-)", B_GHOST))
            zoom_to(I.z / 1.25f, A.x + A.w / 2, A.y + A.h / 2, u->c->s);
        text_in(u->c, inset2(b, 10, 0), A_CENTER, F_MED, T.fs, sfmt("%s%s", I.name, dirty() ? " •" : ""), T.text);
        struct rect rail = cut_left(&r, 70), side = cut_right(&r, 300);
        fill(u->c, rail, T.side), fill(u->c, R(rail.x + rail.w - 1 / u->c->s, rail.y, 1 / u->c->s, rail.h), T.line);
        float h = MIN(54, (rail.h - 8) / NTL);
        cut_top(&rail, 4);
        for (int i = 0; i < NTL; i++) {
            struct rect q = inset2(cut_top(&rail, h), 5, 1.5f);
            NOTE("tool\t%s", TOOL_SHORT[i]);
            int k = ui_hit(u, ui_id(u, TOOL_NAME[i], 0, 0), q);
            if (I.tool == i) round_fill(u->c, q, T.rad_s, T.sel);
            else if (k & H_HOVER) round_fill(u->c, q, T.rad_s, T.hover);
            color c = I.tool == i ? T.accent : T.text;
            if (h > 40)
                icon(u->c, TOOL_ICON[i], R(q.x, q.y + 5, q.w, 20), c),
                    text_in(u->c, R(q.x, q.y + q.h - 21, q.w, 18), A_CENTER, F_REG, T.fs - 2.5f, TOOL_SHORT[i],
                        I.tool == i ? T.text : T.dim);
            else icon(u->c, TOOL_ICON[i], center(q, 19, 19), c), tooltip(u, q, TOOL_NAME[i]);
            if (k & H_CLICK) set_tool(i);
        }
        view(u, r);
        if (I.compare) {
            struct rect t = center(R(r.x, r.y + 10, r.w, 26), 100, 26);
            round_fill(u->c, t, 13, 0xB0000000), text_in(u->c, t, A_CENTER, F_MED, T.fs - 1, "Before", 0xFFFFFFFF);
        }
        if (I.busy) progress(u, R(r.x + 20, r.y + r.h - 20, r.w - 40, 6), X.part);
        panel(u, side);
        keys(u);
    }
    if (ui_key(u, M_CTRL, 'O')) is_ask(I.batch ? ASK_BATCH : ASK_OPEN);
    export_view(u), new_view(u);
    if (leaving && dirty() && !I.busy && !X.then) {
        int a = ask3(
            u, "Save the picture?", sfmt("“%s” has changes that are in no file yet.", I.name), "Save", "Do not save");
        if (a == 1) X
        .then = leaving, leaving = 0, export_open();
        else if (a == 2) leaving = 0;
        else if (a == 3) I.saved = I.rev, a = leaving, leave(a, *then_path ? strdup(then_path) : NULL); }
    if (filepick(u, &pick)) {
        if (asking == ASK_OPEN) leave(2, strdup(pick.path));
        else if (asking == ASK_PICTURE) is_picture(pick.path);
        else if (asking == ASK_BATCH) batch_add(pick.path);
        else if (asking == ASK_FOLDER) batch_folder(pick.path);
        else snprintf(X.dir, sizeof(X.dir), "%s", pick.path);
    }
    say_frame(u);
}

int app_imgstudio(int argc, char **argv) {
    prefs_load();
    looks_load();
    int r = batch_words(argc, argv);
    if (r >= 0) return r;
    ed_init(&I.text), I.text.wrap = true, I.text.nums = I.text.code = I.text.complete = false, I.text.font = F_REG,
                      I.text.size = 14;
    I.win = win_open("Vectra Image Studio", "imgstudio", 1200, 780, 0, frame, NULL);
    if (!I.win) return 1;
    win_least(I.win, 860, 520);
    I.win->may_close = may_close;
    if (argc > 1 && !strcmp(argv[1], "--many")) {
        I.batch = true;
        for (int i = 2; i < argc; i++) batch_add(argv[i]);
    } else if (argc > 1) is_open(argv[1]);
    return app_run();
}
