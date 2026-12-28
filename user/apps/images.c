// SPDX-License-Identifier: GPL-3.0-or-later
// Images: looks at pictures and folders of pictures, animates GIFs, plays slide shows, and does the usual corrections
// (cut, turn, light, colours, size).
#include "pix.h"

// folders first, then pictures
static struct win *win;
static char dir[PATH_MAX];

static struct pic {
    char *name;
    bool is_dir;
    time_t m;
    off_t size;
} *L;

static int nl, cap, at = -1, ndirs;
// px, py: the middle of the view on the picture
static bool gallery, info, strip = true, showing, paused;
static struct scroll sg;
static double show_t, zoom_t, turn_t;
static bool fit = true;
static float zoom = 1, px, py;
static int frame_no;
static double frame_t;
static int asking;
static char newname[256];

// ---- loading: the picture and its neighbours, in the background ---------------------------------
// st: 1 wanted, 2 ready, 3 failed
enum { NS = 4 };

static struct slot {
    char path[PATH_MAX];
    time_t m;
    struct frames f;
    volatile int st;
    int used;
} S[NS];

static int stamp;
static struct task loader;
static struct view V, V2;

static void load_work(struct task *t) {
    for (;;) {
        struct slot *s = NULL;
        for (int i = 0; i < NS; i++)
            if (S[i].st == 1 && (!s || S[i].used > s->used)) s = &S[i];
        if (!s || t->stop) return;
        bool ok = pix_frames(s->path, &s->f);
        __sync_synchronize();
        s->st = ok ? 2 : 3;
        task_wake(t);
    }
}

static struct slot *want(const char *path, time_t m, int rank) {  // rank: the picture on the screen counts most
    for (int i = 0; i < NS; i++)
        if (S[i].st && S[i].m == m && !strcmp(S[i].path, path)) {
            S[i].used = stamp + rank;
            return &S[i];
        }
    struct slot *s = NULL;
    for (int i = 0; i < NS; i++)
        if (S[i].st != 1 && (!S[i].st || S[i].used < stamp) && (!s || S[i].used < s->used)) s = &S[i];
    if (!s) return NULL;
    for (int i = 0; i < s->f.n; i++) {
        if (V.of == s->f.m[i]) view_drop(&V);
        if (V2.of == s->f.m[i]) view_drop(&V2);
    }
    frames_free(&s->f);
    snprintf(s->path, sizeof(s->path), "%s", path);
    s->m = m;
    s->used = stamp + rank;
    __sync_synchronize();
    s->st = 1;
    if (!loader.state) {
        if (headless) load_work(&loader);
        else task_start(&loader, load_work, NULL, NULL);
    }
    return s;
}

static const char *full(int i) {
    static char p[PATH_MAX * 2];
    snprintf(p, sizeof(p), "%s/%s", strcmp(dir, "/") ? dir : "", L[i].name);
    return p;
}

static struct slot *now_(void) { return at >= 0 && at < nl && !L[at].is_dir ? want(full(at), L[at].m, 3) : NULL; }

static int step(int from, int d) {
    int n = nl - ndirs;
    return n < 1 ? -1 : ndirs + ((from - ndirs + d) % n + n) % n;
}

static int by_name(const void *a, const void *b) {
    const struct pic *x = a, *y = b;
    return x->is_dir != y->is_dir ? y->is_dir - x->is_dir : strverscmp(x->name, y->name);
}

static void scan(const char *d, const char *name) {
    char keep_[256];
    snprintf(keep_, sizeof(keep_), "%s", name ? name : at >= 0 && at < nl ? L[at].name : "");
    if (d != dir) snprintf(dir, sizeof(dir), "%s", d);
    size_t l = strlen(dir);
    while (l > 1 && dir[l - 1] == '/') dir[--l] = 0;
    for (int i = 0; i < nl; i++) free(L[i].name);
    nl = ndirs = 0;
    at = -1;
    DIR *q = opendir(dir);
    for (struct dirent *e; q && (e = readdir(q));) {
        if (*e->d_name == '.') continue;
        struct stat st;
        if (fstatat(dirfd(q), e->d_name, &st, 0)) continue;
        bool isd = S_ISDIR(st.st_mode);
        if (!isd && !ext_in(e->d_name, PIX_EXTS)) continue;
        if (nl == cap) L = realloc(L, (cap = cap * 2 + 64) * sizeof(*L));
        L[nl++] = (struct pic){ strdup(e->d_name), isd, st.st_mtime, st.st_size };
        ndirs += isd;
    }
    if (q) closedir(q);
    qsort(L, nl, sizeof(*L), by_name);
    for (int i = ndirs; i < nl; i++)
        if (!strcmp(L[i].name, keep_)) at = i;
    stamp += 8;
}

static void show(int i) {
    if (i < 0 || i >= nl) return;
    at = i;
    fit = true;
    px = py = 0;
    frame_no = 0;
    frame_t = 0;
    stamp += 8;
    gallery = false;
    win_title(win, L[i].name);
}

static void open_path(const char *p) {
    char d[PATH_MAX];
    struct stat st;
    if (!realpath(p, d) || stat(d, &st)) {
        say(sfmt("“%s” cannot be opened: %s", base_name(p), strerror(errno)), true);
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        scan(d, NULL);
        at = -1;
        gallery = true;
        win_title(win, "Images");
        return;
    }
    // a name without the usual ending
    char *s = strrchr(d, '/'), n[256];
    snprintf(n, sizeof(n), "%s", s + 1);
    s[s == d] = 0;
    scan(d, n);
    if (at >= 0) {
        show(at);
        return;
    }
    nl = MAX(nl, 0);
    if (nl == cap) L = realloc(L, (cap = cap * 2 + 64) * sizeof(*L));
    L[nl++] = (struct pic){ strdup(n), false, st.st_mtime, st.st_size };
    show(nl - 1);
}

// ---- corrections --------------------------------------------------------------------------------
// full_: as saved, small_: the same for the preview, seen: with the corrections
static bool editing, dirty;
static struct image *full_, *small_, *seen;
static struct view Ve;
static struct grade G;
static float tilt;
static struct rect cut_ = { 0, 0, 1, 1 };
static int ratio, tab_e, out_w, out_h;
static char sw[8], sh_[8];
static int lock_ = 1;
static struct scroll se;
static u64 seen_key;
static int grip;
static struct rect grip0;

static struct image *preview_of(const struct image *m) {
    float k = MIN(1, 1400.0f / MAX(m->w, m->h));
    return k < 1 ? image_scaled(m, MAX(1, m->w * k), MAX(1, m->h * k)) : pix_copy(m);
}

static void edit_sizes(void) {
    out_w = MAX(1, lroundf(cut_.w * full_->w));
    out_h = MAX(1, lroundf(cut_.h * full_->h));
    snprintf(sw, sizeof(sw), "%d", out_w);
    snprintf(sh_, sizeof(sh_), "%d", out_h);
}

static void edit_end(void) {
    image_free(full_);
    image_free(small_);
    image_free(seen);
    full_ = small_ = seen = NULL;
    view_drop(&Ve);
    editing = dirty = false;
    seen_key = 0;
}

static void edit_reset(void) {
    G = (struct grade){ 0 };
    tilt = 0;
    cut_ = R(0, 0, 1, 1);
    ratio = 0;
    dirty = false;
    seen_key = 0;
}

static void edit_begin(void) {
    struct slot *s = now_();
    if (!s || s->st != 2) return;
    if (s->f.n > 1 || s->f.cut) say("Only the first picture of an animation is edited.", false);
    full_ = pix_copy(s->f.m[0]);
    if (!full_) return;
    small_ = preview_of(full_);
    edit_reset();
    edit_sizes();
    tab_e = 0;
    editing = true;
    gallery = info = false;
    fit = true;
}

static void edit_turn(int how) {
    struct image *a = image_turn(full_, how), *b = image_turn(small_, how);
    if (!a || !b) {
        image_free(a);
        image_free(b);
        return;
    }
    image_free(full_);
    image_free(small_);
    full_ = a;
    small_ = b;
    struct rect c = cut_;
    if (how == 6) cut_ = R(1 - c.y - c.h, c.x, c.h, c.w);
    else if (how == 8) cut_ = R(c.y, 1 - c.x - c.w, c.h, c.w);
    else if (how == 2) cut_.x = 1 - c.x - c.w;
    else cut_.y = 1 - c.y - c.h;
    if (how < 5) tilt = -tilt;
    dirty = true;
    seen_key = 0;
    edit_sizes();
}

static void edit_see(void) {  // makes the preview again when something has changed
    u64 k = 1469598103934665603ull;
    const u8 *p = (const u8 *)&G;
    for (size_t i = 0; i < sizeof(G); i++) k = (k ^ p[i]) * 1099511628211ull;
    k = (k ^ (u64)(tilt * 1000 + 100000)) * 1099511628211ull;
    if (seen && k == seen_key) return;
    seen_key = k;
    image_free(seen);
    seen = tilt ? pix_tilt(small_, tilt) : pix_copy(small_);
    if (seen) pix_adjust(seen, &G);
    view_drop(&Ve);
}

static struct image *edit_result(void) {
    struct image *m = tilt ? pix_tilt(full_, tilt) : pix_copy(full_);
    if (!m) return NULL;
    pix_adjust(m, &G);
    int w = MAX(1, lroundf(cut_.w * m->w)), h = MAX(1, lroundf(cut_.h * m->h));
    if (w != m->w || h != m->h) {
        struct image *c = pix_crop(m, lroundf(cut_.x * m->w), lroundf(cut_.y * m->h), w, h);
        image_free(m);
        m = c;
    }
    if (m && (out_w != m->w || out_h != m->h)) {
        struct image *s = image_scaled(m, out_w, out_h);
        image_free(m);
        m = s;
    }
    return m;
}

static bool edit_save(const char *path) {
    struct image *m = edit_result();
    if (!m) {
        say("There is not enough memory for this picture.", true);
        return false;
    }
    int r = pix_save(m, path, 93);
    image_free(m);
    if (r) {
        say(sfmt("The picture could not be saved: %s", strerror(errno)), true);
        return false;
    }
    edit_end();
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", path);
    for (int i = 0; i < NS; i++)
        if (S[i].st != 1) S[i].used = -1;
    open_path(p);
    say(sfmt("Saved as “%s”", base_name(p)), false);
    return true;
}

static struct picker pick;

static void save_as(void) {
    snprintf(pick.dir, sizeof(pick.dir), "%s", dir);
    snprintf(pick.name, sizeof(pick.name), "%s", base_name(free_name(dir, L[at].name)));
    if (!ext_in(pick.name, "png jpg jpeg bmp")) {
        char *d = strrchr(pick.name, '.');
        if (d) *d = 0;
        strncat(pick.name, ".png", sizeof(pick.name) - strlen(pick.name) - 1);
    }
    pick.save = pick.open = true;
    pick.title = "Save the picture";
    pick.loaded = false;
}

static const float RATIO[] = { 0, 0, 1, 4 / 3.0f, 3 / 2.0f, 16 / 9.0f, 3 / 4.0f, 2 / 3.0f, 9 / 16.0f };
// of the pixels that remain
static float want_ratio(void) { return ratio == 1 ? (float)full_->w / full_->h : RATIO[ratio]; }

static void ratio_apply(void) {
    float r = want_ratio();
    if (!r) return;
    float rel = r * full_->h / full_->w, w = cut_.w, h = cut_.h;
    if (w / h > rel) w = h * rel;
    else h = w / rel;
    cut_ = R(cut_.x + (cut_.w - w) / 2, cut_.y + (cut_.h - h) / 2, w, h);
    edit_sizes();
}

static void crop_drag(struct ui *u, struct rect p) {  // p: where the picture is on the screen
    struct rect c = R(p.x + cut_.x * p.w, p.y + cut_.y * p.h, cut_.w * p.w, cut_.h * p.h);
    u64 id = ptr_id(u, &cut_);
    int g = 0;
    float m = 12;
    if (inside(inset(c, -m), u->mx, u->my)) {
        if (u->mx < c.x + m) g |= 1;
        else if (u->mx > c.x + c.w - m) g |= 2;
        if (u->my < c.y + m) g |= 4;
        else if (u->my > c.y + c.h - m) g |= 8;
        if (!g) g = 16;
    }
    int h = ui_hit(u, id, inset(p, -m));
    if (h & H_PRESS) {
        grip = g;
        grip0 = cut_;
    }
    if (!(h & H_DOWN) && !u->down) grip = 0;
    int q = grip ? grip : h & H_HOVER ? g : 0;
    if (q)
        u->cursor = q == 16     ? CUR_MOVE
            : q == 1 || q == 2  ? CUR_EW
            : q == 4 || q == 8  ? CUR_NS
            : q == 5 || q == 10 ? CUR_NWSE
                                : CUR_NESW;
    if (grip && h & H_DOWN && (u->mx != u->press_x || u->my != u->press_y)) {
        float dx = (u->mx - u->press_x) / p.w, dy = (u->my - u->press_y) / p.h, x0 = grip0.x, y0 = grip0.y,
              x1 = x0 + grip0.w, y1 = y0 + grip0.h, mw = MIN(1, 16.0f / full_->w), mh = MIN(1, 16.0f / full_->h),
              r = want_ratio() * full_->h / full_->w;
        if (grip == 16) {
            dx = clampf(dx, -x0, 1 - x1);
            dy = clampf(dy, -y0, 1 - y1);
            x0 += dx;
            x1 += dx;
            y0 += dy;
            y1 += dy;
        } else {
            if (grip & 1) x0 = clampf(x0 + dx, 0, x1 - mw);
            if (grip & 2) x1 = clampf(x1 + dx, x0 + mw, 1);
            if (grip & 4) y0 = clampf(y0 + dy, 0, y1 - mh);
            if (grip & 8) y1 = clampf(y1 + dy, y0 + mh, 1);
            if (r) {
                float w = x1 - x0, hh = y1 - y0;
                if (grip & 3 && !(grip & 12)) hh = w / r;
                else if (grip & 12 && !(grip & 3)) w = hh * r;
                else if (w / hh > r) hh = w / r;
                else w = hh * r;
                float room_x = grip & 1 ? x1 : 1 - x0, room_y = grip & 4 ? y1 : 1 - y0,
                      k = MIN(1, MIN(room_x / w, room_y / hh));
                w *= k;
                hh *= k;
                if (grip & 1) x0 = x1 - w;
                else x1 = x0 + w;
                if (grip & 4) y0 = y1 - hh;
                else y1 = y0 + hh;
            }
        }
        cut_ = R(x0, y0, x1 - x0, y1 - y0);
        dirty = true;
        edit_sizes();
    }
    c = R(p.x + cut_.x * p.w, p.y + cut_.y * p.h, cut_.w * p.w, cut_.h * p.h);
    color d = 0x90000000;
    fill(u->c, R(p.x, p.y, p.w, c.y - p.y), d);
    fill(u->c, R(p.x, c.y + c.h, p.w, p.y + p.h - c.y - c.h), d);
    fill(u->c, R(p.x, c.y, c.x - p.x, c.h), d);
    fill(u->c, R(c.x + c.w, c.y, p.x + p.w - c.x - c.w, c.h), d);
    for (int i = 1; i < 3; i++) {
        fill(u->c, R(c.x + c.w * i / 3, c.y, 1, c.h), 0x60FFFFFF);
        fill(u->c, R(c.x, c.y + c.h * i / 3, c.w, 1), 0x60FFFFFF);
    }
    round_line(u->c, c, 0, 1.5f, 0xFFFFFFFF);
    for (int i = 0; i < 4; i++) {
        float x = i & 1 ? c.x + c.w : c.x, y = i & 2 ? c.y + c.h : c.y, sx = i & 1 ? -1 : 1, sy = i & 2 ? -1 : 1;
        line(u->c, x - sx * 1.5f, y, x + sx * 18, y, 4, 0xFFFFFFFF);
        line(u->c, x, y - sy * 1.5f, x, y + sy * 18, 4, 0xFFFFFFFF);
    }
}

static bool amount(struct ui *u, struct rect *r, const char *name, float *v) {
    struct rect t = cut_top(r, 20);
    text_in(u->c, t, A_LEFT, F_REG, T.fs - 1, name, T.text);
    text_in(u->c, t, A_RIGHT, F_REG, T.fs - 1, sfmt("%+d", (int)lroundf(*v * 100)), *v ? T.text : T.faint);
    float was = *v;
    bool c = slider(u, cut_top(r, 22), v, -1, 1);
    if (fabsf(*v) < 0.04f) *v = 0;
    cut_top(r, 7);
    if (c && *v != was) {
        dirty = true;
        return true;
    }
    return false;
}

static void edit_panel(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, 1 / u->c->s, r.h), T.line);
    r = inset(r, 14);
    struct rect foot = cut_bottom(&r, 74);
    segmented(u, cut_top(&r, 32), "Frame|Light|Filters", &tab_e);
    cut_top(&r, 14);
    if (tab_e == 0) {
        struct rect a = cut_top(&r, 34);
        float w = (a.w - 18) / 4;
        static const struct {
            const char *i, *t;
            int h;
        } B[] = { { "rotate-left", "A quarter to the left", 8 }, { "rotate", "A quarter to the right", 6 },
            { "flip", "Mirrored", 2 }, { "flip-v", "Upside down", 4 } };
        for (int i = 0; i < 4; i++) {
            if (icon_button(u, cut_left(&a, w), B[i].i, B[i].t, 0)) edit_turn(B[i].h);
            cut_left(&a, 6);
        }
        cut_top(&r, 14);
        struct rect t = cut_top(&r, 20);
        text_in(u->c, t, A_LEFT, F_REG, T.fs - 1, "Straighten", T.text);
        text_in(u->c, t, A_RIGHT, F_REG, T.fs - 1, sfmt("%.1f°", tilt), tilt ? T.text : T.faint);
        if (slider(u, cut_top(&r, 22), &tilt, -15, 15)) {
            if (fabsf(tilt) < 0.4f) tilt = 0;
            tilt = roundf(tilt * 10) / 10;
            dirty = true;
        }
        cut_top(&r, 12);
        text_in(u->c, cut_top(&r, 20), A_LEFT, F_REG, T.fs - 1, "Shape of the picture", T.text);
        if (dropdown(u, cut_top(&r, 32), "Free|As it is|Square|4 : 3|3 : 2|16 : 9|3 : 4|2 : 3|9 : 16", &ratio)) {
            if (ratio) {
                cut_ = R(0, 0, 1, 1);
                ratio_apply();
                dirty = true;
            }
        }
        cut_top(&r, 14);
        text_in(u->c, cut_top(&r, 20), A_LEFT, F_REG, T.fs - 1, "Size in pixels", T.text);
        struct rect s = cut_top(&r, 32);
        float bw = (s.w - 34) / 2;
        int c1 = textbox(u, cut_left(&s, bw), sw, sizeof(sw), "", E_NUMBER | E_CENTER);
        text_in(u->c, cut_left(&s, 34), A_CENTER, F_REG, T.fs, "×", T.dim);
        int c2 = textbox(u, cut_left(&s, bw), sh_, sizeof(sh_), "", E_NUMBER | E_CENTER);
        float cw = cut_.w * full_->w, ch = cut_.h * full_->h;
        if (c1 == 1) {
            out_w = CLAMP(atoi(sw), 1, 16000);
            if (lock_) {
                out_h = CLAMP((int)lroundf(out_w * ch / cw), 1, 16000);
                snprintf(sh_, sizeof(sh_), "%d", out_h);
            }
            dirty = true;
        }
        if (c2 == 1) {
            out_h = CLAMP(atoi(sh_), 1, 16000);
            if (lock_) {
                out_w = CLAMP((int)lroundf(out_h * cw / ch), 1, 16000);
                snprintf(sw, sizeof(sw), "%d", out_w);
            }
            dirty = true;
        }
        cut_top(&r, 8);
        checkbox(u, cut_top(&r, 24), "Keep the proportions", &lock_);
    } else if (tab_e == 1) {
        amount(u, &r, "Brightness", &G.light);
        amount(u, &r, "Contrast", &G.contrast);
        amount(u, &r, "Colour", &G.color);
        amount(u, &r, "Warmth", &G.warm);
        amount(u, &r, "Sharpness", &G.sharp);
    } else {
        static struct image *fx[NFX];
        static const struct image *of;
        if (of != small_) {
            of = small_;
            float k = MIN(1, 200.0f / MAX(small_->w, small_->h));
            struct image *t = image_scaled(small_, MAX(1, small_->w * k), MAX(1, small_->h * k));
            for (int i = 0; i < NFX; i++) {
                image_free(fx[i]);
                fx[i] = t ? pix_copy(t) : NULL;
                if (fx[i]) pix_adjust(fx[i], &(struct grade){ .filter = i });
            }
            image_free(t);
        }
        struct rect in = scroll_begin(u, r, &se);
        float w = (r.w - 10) / 2, h = 92, y = in.y;
        for (int i = 0; i < NFX; i++) {
            struct rect c = R(in.x + (i & 1) * (w + 10), y + i / 2 * (h + 8), w, h), p = R(c.x, c.y, c.w, h - 22);
            int q = ui_hit(u, ptr_id(u, FX_NAME[i]), c);
            if (fx[i]) {
                struct box b = clip_to(u->c, p);
                float k = MAX(p.w / fx[i]->w, p.h / fx[i]->h);
                draw_image(u->c, fx[i], center(p, fx[i]->w * k, fx[i]->h * k), 0, 1);
                u->c->clip = b;
            }
            if (G.filter == i) round_line(u->c, inset(p, 1), 3, 2.5f, T.accent);
            else if (q & H_HOVER) round_line(u->c, inset(p, 1), 2, 1, T.dim);
            text_in(u->c, R(c.x, c.y + h - 20, c.w, 18), A_CENTER, G.filter == i ? F_MED : F_REG, T.fs - 2, FX_NAME[i],
                T.text);
            if (q & H_CLICK) {
                G.filter = i;
                dirty = true;
            }
        }
        scroll_end(u, r, &se, (NFX + 1) / 2 * (h + 8));
    }
    struct rect a = cut_top(&foot, 34);
    if (button(u, cut_left(&a, (a.w - 8) / 2), "Cancel", 0)) {
        edit_end();
        return;
    }
    cut_left(&a, 8);
    if (button(u, a, "Reset", dirty ? 0 : B_OFF)) {
        struct slot *s = now_();
        if (s && s->st == 2) {
            image_free(full_);
            image_free(small_);
            full_ = pix_copy(s->f.m[0]);
            small_ = full_ ? preview_of(full_) : NULL;
            edit_reset();
            if (!full_ || !small_) {
                edit_end();
                return;
            }
            edit_sizes();
        }
    }
    cut_top(&foot, 6);
    if (button(u, cut_left(&foot, (foot.w - 8) / 2), "Save as…", 0)) save_as();
    cut_left(&foot, 8);
    bool can = ext_in(L[at].name, "png jpg jpeg bmp");
    if (button(u, foot, "Save", B_PRIMARY | (dirty && can ? 0 : B_OFF))) edit_save(sfmt("%s", full(at)));
}

// ---- what the window can do ---------------------------------------------------------------------
enum { A_COPY, A_PAINT, A_WALL, A_FOLDER, A_NAME, A_SAVEAS, A_S1, A_INFO, A_TRASH };

static void leave_show(void) {
    if (showing) {
        showing = false;
        if (win->ui.state & 4) win_state(win, 3);
    }
}

static void start_show(void) {
    if (nl - ndirs < 1) return;
    if (at < 0) show(ndirs);
    gallery = false;
    showing = true;
    paused = false;
    show_t = now_s();
    if (!(win->ui.state & 4)) win_state(win, 3);
}

static void turn_file(int how) {  // turning is saved at once, that is what everybody expects from it
    struct slot *s = now_();
    if (!s || s->st != 2) return;
    if (!ext_in(L[at].name, "png jpg jpeg bmp")) {
        say("Pictures of this kind can only be looked at. Save it as PNG first.", true);
        return;
    }
    struct image *m = image_turn(s->f.m[0], how);
    if (!m || pix_save(m, full(at), 95)) say(sfmt("The picture could not be saved: %s", strerror(errno)), true);
    image_free(m);
    s->used = -1;
    scan(dir, NULL);
    fit = true;
}

static void act(int a) {
    if (at < 0 || L[at].is_dir) return;
    struct slot *s = now_();
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", full(at));
    switch (a) {
    case A_COPY:
        if (s && s->st == 2)
            say(pix_to_clip(s->f.m[frame_no % s->f.n]) ? "The picture could not be copied." : "Copied", false);
        break;
    case A_PAINT: launch(sfmt("paint %s", shell_quote(p))); break;
    case A_WALL:
        prefs_load();
        snprintf(P.wallpaper, sizeof(P.wallpaper), "%s", p);
        if (strlen(p) >= sizeof(P.wallpaper)) say("The path of this picture is too long.", true);
        else {
            prefs_save();
            say("This is your wallpaper now.", false);
        }
        break;
    case A_FOLDER: launch(sfmt("files %s", shell_quote(p))); break;
    case A_NAME:
        asking = 1;
        snprintf(newname, sizeof(newname), "%s", L[at].name);
        break;
    case A_SAVEAS: save_as(); break;
    case A_INFO: info = !info; break;
    case A_TRASH:
        if (trash_file(p)) {
            say(sfmt("The picture could not be moved to the trash: %s", strerror(errno)), true);
            break;
        }
        play_sound("trash");
        {
            int next = at + 1 < nl ? at + 1 : at - 1 >= ndirs ? at - 1 : -1;
            char n[256] = "";
            if (next >= 0) snprintf(n, sizeof(n), "%s", L[next].name);
            scan(dir, n);
            if (at >= 0) show(at);
            else {
                gallery = true;
                win_title(win, "Images");
            }
        }
        break;
    }
}

// the point under (x, y) stays where it is
static void zoom_at(struct ui *u, struct rect r, const struct image *m, float z, float x, float y) {
    z = clampf(z, MIN(0.05f, MIN(r.w / m->w, r.h / m->h)), 32);
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2, ix = px + (x - cx) / zoom, iy = py + (y - cy) / zoom;
    zoom = z;
    px = ix - (x - cx) / z;
    py = iy - (y - cy) / z;
    fit = false;
    zoom_t = u->t;
}

// ---- drawing ------------------------------------------------------------------------------------
static float fit_zoom(struct rect r, const struct image *m, bool grow) {
    float k = MIN(r.w / m->w, r.h / m->h);
    return grow ? k : MIN(k, 1);
}

static void picture(struct ui *u, struct rect r, bool big) {
    struct slot *s = now_();
    static struct slot *last;
    static double since;
    if (!s) return;
    stamp += 0;
    for (int d = 1; d >= -1 && nl - ndirs > 2; d -= 2) {
        int k = step(at, d);
        if (L[k].size < 60 << 20) want(full(k), L[k].m, 1);
    }
    if (s->st == 1) {
        if (last != s) {
            last = s;
            since = u->t;
        }
        if (u->t - since > 0.25f) spinner(u, center(r, 36, 36));
        ui_wake(u, 0.05);
        return;
    }
    last = NULL;
    if (s->st == 3) {
        empty_state(u, r, "image", "This picture cannot be shown",
            "The file is damaged, or it is of a kind that Images does not know.");
        return;
    }
    if (s->f.n > 1) {
        if (!frame_t) frame_t = u->t;
        int ms = MAX(20, s->f.ms[frame_no % s->f.n] > 10 ? s->f.ms[frame_no % s->f.n] : 100);
        if (u->t - frame_t >= ms / 1000.0) {
            frame_no = (frame_no + 1) % s->f.n;
            frame_t = u->t;
        }
        ui_wake(u, MAX(0.01, frame_t + ms / 1000.0 - u->t));
    }
    const struct image *m = s->f.m[frame_no % s->f.n];
    u64 id = ptr_id(u, &zoom);
    int h = ui_hit(u, id, r);
    static float ox, oy;
    if (fit) {
        zoom = fit_zoom(r, m, big);
        px = m->w / 2.0f;
        py = m->h / 2.0f;
    }
    if (h & H_HOVER && u->wheel && !showing) zoom_at(u, r, m, zoom * powf(1.18f, -u->wheel), u->mx, u->my);
    if (h & H_DBL && !big) {
        if (fit && zoom < 1) zoom_at(u, r, m, 1, u->mx, u->my);
        else if (fit) zoom_at(u, r, m, zoom * 3, u->mx, u->my);
        else fit = true;
        u->again = true;
    }
    bool wide = m->w * zoom > r.w + 1 || m->h * zoom > r.h + 1;
    if (h & H_PRESS) {
        ox = px;
        oy = py;
    }
    if (h & H_DOWN && wide) {
        u->cursor = CUR_MOVE;
        if (u->mx != u->press_x || u->my != u->press_y) fit = false;
        px = ox - (u->mx - u->press_x) / zoom;
        py = oy - (u->my - u->press_y) / zoom;
    }
    float hw = r.w / 2 / zoom, hh = r.h / 2 / zoom;
    px = m->w <= 2 * hw ? m->w / 2.0f : clampf(px, hw, m->w - hw);
    py = m->h <= 2 * hh ? m->h / 2.0f : clampf(py, hh, m->h - hh);
    struct rect p = R(roundf(r.x + r.w / 2 - px * zoom), roundf(r.y + r.h / 2 - py * zoom), m->w * zoom, m->h * zoom);
    struct box b = clip_to(u->c, r);
    bool moving = u->t - zoom_t < 0.15;
    if (moving) ui_wake(u, 0.16);
    if (!big &&
        (m->px[0] >> 24 < 255 || m->px[(size_t)m->w * m->h / 2] >> 24 < 255 ||
            m->px[(size_t)m->w * m->h - 1] >> 24 < 255))
        pix_checker(u->c, p);
    view_draw(u->c, s->f.n > 1 && zoom < 1 ? &V2 : &V, m, p, moving || (s->f.n > 1 && zoom < 1));
    u->c->clip = b;
    if (h & H_RCLICK) menu_open(u, "more");
    if (s->f.cut && !big)
        caption(u, R(r.x, r.y + r.h - 24, r.w, 20),
            "This animation is too large for the memory; only its first picture is shown.", A_CENTER);
}

static void open_entry(int i) {
    if (L[i].is_dir) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s", full(i));
        scan(p, NULL);
        at = -1;
        sg = (struct scroll){ 0 };
    } else show(i);
}

static void grid(struct ui *u, struct rect r) {
    fill(u->c, r, T.bg);
    if (!nl) {
        empty_state(u, r, "image", "No pictures here",
            "Pictures in this folder appear here. You can also drop a file or a folder onto the window.");
        return;
    }
    pix_thumb_tick();
    struct rect in = scroll_begin(u, r, &sg);
    in = inset2(in, 16, 0);
    float w = 168, h = 150;
    int cols = MAX(1, (int)(in.w / w));
    w = in.w / cols;
    float y0 = in.y + 12;
    static int cur = -1;
    for (int i = 0; i < nl; i++) {
        struct rect c = R(in.x + i % cols * w, y0 + i / cols * h, w, h);
        if (c.y > r.y + r.h || c.y + h < r.y) continue;
        c = inset(c, 5);
        int q = inside(r, u->mx, u->my) || u->active ? ui_hit(u, ui_id(u, L[i].name, 1, 1), c) : 0;
        if (i == cur || q & H_HOVER) round_fill(u->c, c, T.rad_s, q & H_HOVER ? T.hover : T.sel);
        struct rect p = inset(R(c.x, c.y, c.w, c.h - 24), 8);
        const struct image *m = L[i].is_dir ? NULL : pix_thumb(full(i), L[i].m, L[i].size);
        if (m) {
            float k = MIN(1, MIN(p.w / m->w, p.h / m->h));
            struct rect q1 = center(p, m->w * k, m->h * k);
            shadow(u->c, q1, 3, 6, 2, 0x38000000);
            draw_image(u->c, m, q1, 3, 1);
        } else file_icon(u->c, L[i].name, L[i].is_dir, center(p, 56, 56));
        text_in(u->c, inset2(R(c.x, c.y + c.h - 24, c.w, 20), 6, 0), A_CENTER, F_REG, T.fs - 1, L[i].name, T.text);
        if (q & H_CLICK) {
            open_entry(i);
            u->again = true;
            break;
        }
        if (q & H_HOVER) tooltip(u, c, L[i].name);
    }
    if (!u->was_typing) {
        int d = ui_key(u, 0, KEY_RIGHT) ? 1
            : ui_key(u, 0, KEY_LEFT)    ? -1
            : ui_key(u, 0, KEY_DOWN)    ? cols
            : ui_key(u, 0, KEY_UP)      ? -cols
                                        : 0;
        if (d) {
            cur = CLAMP(cur < 0 ? 0 : cur + d, 0, nl - 1);
            float y = 12 + cur / cols * h;
            sg.to = clampf(sg.to, y + h - r.h, y);
        }
        if (cur >= nl) cur = -1;
        if (cur >= 0 && ui_key(u, 0, KEY_ENTER)) {
            open_entry(cur);
            u->again = true;
        }
    }
    scroll_end(u, r, &sg, (nl + cols - 1) / cols * h + 24);
}

static void details(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, 1 / u->c->s, r.h), T.line);
    r = inset(r, 16);
    heading(u, cut_top(&r, 28), "Details");
    struct slot *s = now_();
    const struct image *m = s && s->st == 2 ? s->f.m[0] : NULL;
    const char *e = file_ext(L[at].name);
    char kind[24];
    snprintf(kind, sizeof(kind), "%s", !strcasecmp(e, "jpg") ? "JPEG" : e);
    for (char *q = kind; *q; q++) *q = toupper((u8)*q);
    struct {
        const char *n, *v;
    } I[] = { { "Name", L[at].name }, { "Kind", s && s->f.n > 1 ? sfmt("%s, %d pictures", kind, s->f.n) : kind },
        { "Size", m ? sfmt("%d × %d pixels", m->w, m->h) : "" },
        { "", m ? sfmt("%.1f megapixels", (double)m->w * m->h / 1e6) : "" },
        { "File", sfmt("%s", size_str(L[at].size)) }, { "Changed", sfmt("%s", when_str(L[at].m)) }, { "Folder", dir } };
    for (int i = 0; i < LEN(I); i++) {
        if (!*I[i].v) continue;
        if (*I[i].n) {
            cut_top(&r, 8);
            text_in(u->c, cut_top(&r, 18), A_LEFT, F_REG, T.fs - 2, I[i].n, T.dim);
        }
        float h = text_wrap(NULL, r, A_LEFT, F_REG, T.fs, I[i].v, 0);
        text_wrap(u->c, cut_top(&r, h), A_LEFT, F_REG, T.fs, I[i].v, T.text);
    }
}

static void film(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, r.w, 1 / u->c->s), T.line);
    pix_thumb_tick();
    int n = nl - ndirs;
    float w = 72, all = n * w, x = r.x + (all < r.w ? (r.w - all) / 2 : 0),
          to = all < r.w ? 0 : clampf((at - ndirs + 0.5f) * w - r.w / 2, 0, all - r.w);
    static float pos;
    if (fabsf(pos - to) > r.w * 2 || headless) pos = to;
    pos = lerpf(pos, to, 0.3f);
    if (fabsf(pos - to) > 0.5f) ui_wake(u, 0.016);
    else pos = to;
    struct box b = clip_to(u->c, r);
    for (int i = MAX(0, (int)(pos / w)); i < n && x + i * w - pos < r.x + r.w; i++) {
        struct rect c = inset(R(x + i * w - pos, r.y + 1, w, r.h - 1), 4);
        int k = i + ndirs, q = ui_hit(u, ui_id(u, L[k].name, 2, 2), c);
        const struct image *m = pix_thumb(full(k), L[k].m, L[k].size);
        struct rect p = inset(c, 2);
        if (m) {
            struct box b2 = clip_to(u->c, p);
            float z = MAX(p.w / m->w, p.h / m->h);
            draw_image(u->c, m, center(p, m->w * z, m->h * z), 0, k == at ? 1 : q & H_HOVER ? 0.9f : 0.6f);
            u->c->clip = b2;
        } else icon(u->c, "image", center(p, 20, 20), T.faint);
        if (k == at) round_line(u->c, inset(p, -1.5f), 4, 2, T.accent);
        if (q & H_CLICK) {
            show(k);
            u->again = true;
            break;
        }
    }
    u->c->clip = b;
}

static void side_button(struct ui *u, struct rect r, int d) {
    if (nl - ndirs < 2) return;
    struct rect z = d < 0 ? R(r.x, r.y, 84, r.h) : R(r.x + r.w - 84, r.y, 84, r.h);
    float a = ui_anim(u, ui_id(u, "side", d, 0), inside(r, u->mx, u->my) && u->t - turn_t < 2.5 ? 1 : 0, 10);
    if (u->dx || u->dy) turn_t = u->t;
    if (a < 0.02f && !inside(z, u->mx, u->my)) return;
    struct rect b = center(z, 44, 44);
    int h = ui_hit(u, ui_id(u, "side", d, 1), b);
    disc(u->c, b.x + 22, b.y + 22, 22,
        alpha(h & H_DOWN ? RGB(0x000000) : RGB(0x15161B), (h & H_HOVER ? 0.8f : 0.5f) * MAX(a, 0.02f)));
    icon(u->c, d < 0 ? "chevron-left" : "chevron-right", center(b, 22, 22), alpha(0xFFFFFFFF, a));
    if (h & H_CLICK) {
        show(step(at, d));
        u->again = true;
    }
    ui_wake(u, 2.6);
}

static void ask_picture(void) {
    pick = (struct picker){ .open = true, .exts = PIX_EXTS, .title = "Open a picture" };
    snprintf(pick.dir, sizeof(pick.dir), "%s", dir);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    if (u->dropped) {
        edit_end();
        open_path(u->dropped);
    }
    bool full_scr = u->state & 4;
    if (showing && !full_scr && !headless && u->t - show_t > 1) showing = false;
    struct rect all = R(0, 0, u->w, u->h);
    bool have = at >= 0 && at < nl && !gallery && !L[at].is_dir;
    if ((showing || full_scr) && have && !editing) {
        fill(u->c, all, 0xFF000000);
        static int was = -1;
        static double change;
        if (was != at) {
            was = at;
            change = u->t;
        }
        if (showing && !paused && u->t - show_t > 4) {
            struct slot *s = want(full(step(at, 1)), L[step(at, 1)].m, 1);
            if (!s || s->st != 1) {
                show(step(at, 1));
                show_t = u->t;
                u->again = true;
            }
        }
        picture(u, all, true);
        float f = P.anim ? 1 - clampf((u->t - change) / 0.35f, 0, 1) : 0;
        if (f > 0 && showing) {
            fill(u->c, all, alpha(0xFF000000, f));
            ui_wake(u, 0.016);
        }
        if (showing) ui_wake(u, 0.2);
        if (paused) {
            struct rect p = center(R(0, u->h - 70, u->w, 40), 120, 34);
            round_fill(u->c, p, 17, 0xA0000000);
            text_in(u->c, p, A_CENTER, F_MED, 13, "Paused", 0xFFFFFFFF);
        }
        static double still;
        if (u->dx || u->dy) still = u->t;
        if (u->t - still > 2) u->cursor = CUR_NONE;
        else ui_wake(u, 2.1);
        if (u->pressed && showing) {
            show(step(at, 1));
            show_t = u->t;
            u->again = true;
        }
        if (ui_key(u, 0, KEY_ESC) || ui_key(u, 0, KEY_F5)) {
            if (showing) leave_show();
            else win_state(win, 3);
        }
        if (ui_key(u, 0, ' ')) {
            if (showing) {
                paused = !paused;
                show_t = u->t;
            } else show(step(at, 1));
        }
        goto keys;
    }
    struct rect b, r = header_bar(u, 44, &b);
    cut_left(&b, 2);
    struct slot *s = have ? now_() : NULL;
    const struct image *m = s && s->st == 2 ? s->f.m[0] : NULL;
#define TB(side, ic, tip, fl) icon_button(u, center(cut_##side(&b, 34), 32, 32), ic, tip, fl)
    if (editing) {
        text_in(u->c, b, A_CENTER, F_MED, T.fs, sfmt("Edit “%s”", L[at].name), T.text);
    } else {
        if (gallery) {
            if (strcmp(dir, "/") && TB(left, "arrow-up", "Folder above", 0)) {
                char p[PATH_MAX], n[256];
                snprintf(p, sizeof(p), "%s", dir);
                char *q = strrchr(p, '/');
                snprintf(n, sizeof(n), "%s", q + 1);
                q[q == p] = 0;
                scan(p, NULL);
                at = -1;
                sg = (struct scroll){ 0 };
            }
            if (TB(left, "folder-open", "Open a picture (Ctrl+O)", 0)) ask_picture();
            if (TB(right, "play", "Slide show (F5)", nl - ndirs ? 0 : B_OFF)) start_show();
            text_in(u->c, b, A_CENTER, F_MED, T.fs, !strcmp(dir, home_dir()) ? "Home" : base_name(dir), T.text);
        } else if (have) {
            if (TB(left, "grid", "All pictures of the folder (G)", 0)) {
                gallery = true;
                win_title(win, "Images");
            }
            if (TB(right, "more", "More", 0)) menu_open(u, "more");
            if (TB(right, "play", "Slide show (F5)", 0)) start_show();
            if (TB(right, "sliders", "Edit (E)", m ? 0 : B_OFF)) edit_begin();
            if (TB(right, "rotate", "Turn to the right (R)", m ? 0 : B_OFF)) turn_file(6);
            if (u->w > 620) {
                cut_right(&b, 6);
                if (TB(right, "zoom-in", "Larger (+)", m ? 0 : B_OFF)) {
                    zoom_t = u->t;
                    zoom_at(u, r, m, zoom * 1.25f, r.x + r.w / 2, r.y + r.h / 2);
                }
                struct rect z = cut_right(&b, 54);
                if (m && button(u, center(z, 54, 28), sfmt("%d%%", (int)lroundf(zoom * 100)), B_GHOST | B_SMALL)) {
                    if (fit || fabsf(zoom - 1) > 0.001f) zoom_at(u, r, m, 1, r.x + r.w / 2, r.y + r.h / 2);
                    else fit = true;
                }
                tooltip(u, z, "Original size or whole picture");
                if (TB(right, "zoom-out", "Smaller (-)", m ? 0 : B_OFF))
                    zoom_at(u, r, m, zoom / 1.25f, r.x + r.w / 2, r.y + r.h / 2);
            }
            struct rect t = inset2(b, 8, 0);
            const char *c = nl - ndirs > 1 ? sfmt("%d of %d", at - ndirs + 1, nl - ndirs) : "";
            float cw = *c ? text_w(F_REG, T.fs - 1, c) + 10 : 0,
                  w = MIN(text_w(F_MED, T.fs, L[at].name), MAX(t.w - cw, 20));
            t = center(t, w + cw, t.h);
            text_in(u->c, cut_left(&t, w), A_LEFT, F_MED, T.fs, L[at].name, T.text);
            text_in(u->c, t, A_RIGHT, F_REG, T.fs - 1, c, T.dim);
        }
    }
    if (gallery || !have) {
        gallery = true;
        grid(u, r);
    } else if (editing) {
        struct rect p = cut_right(&r, MIN(250, u->w * 0.4f));
        fill(u->c, r, T.dark ? RGB(0x101116) : RGB(0xD9DCE3));
        edit_see();
        if (seen) {
            struct rect a = inset(r, 28);
            float k = MIN(a.w / full_->w, a.h / full_->h);
            k = MIN(k, MAX(1, 240.0f / MAX(full_->w, full_->h)));
            struct rect q = center(a, full_->w * k, full_->h * k);
            pix_checker(u->c, q);
            view_draw(u->c, &Ve, seen, q, false);
            if (tab_e == 0) {
                crop_drag(u, q);
                if (tilt && u->active)
                    for (int i = 1; i < 12; i++) {
                        fill(u->c, R(q.x, q.y + q.h * i / 12, q.w, 1), 0x30FFFFFF);
                        fill(u->c, R(q.x + q.w * i / 12, q.y, 1, q.h), 0x30FFFFFF);
                    }
            } else if (cut_.w < 1 || cut_.h < 1) {
                struct rect c = R(q.x + cut_.x * q.w, q.y + cut_.y * q.h, cut_.w * q.w, cut_.h * q.h);
                color d = T.dark ? RGB(0x101116) : RGB(0xD9DCE3);
                fill(u->c, R(q.x, q.y, q.w, c.y - q.y), d);
                fill(u->c, R(q.x, c.y + c.h, q.w, q.y + q.h - c.y - c.h), d);
                fill(u->c, R(q.x, c.y, c.x - q.x, c.h), d);
                fill(u->c, R(c.x + c.w, c.y, q.x + q.w - c.x - c.w, c.h), d);
            }
        }
        edit_panel(u, p);
    } else {
        if (info) details(u, cut_right(&r, 230));
        if (strip && nl - ndirs > 1 && r.h > 300) film(u, cut_bottom(&r, 62));
        fill(u->c, r, T.dark ? RGB(0x101116) : RGB(0xE4E6EC));
        picture(u, r, false);
        if (!gallery) {
            side_button(u, r, -1);
            side_button(u, r, 1);
        }
        int c = menu(u, "more",
            "copy:Copy\tCtrl+C|brush:Edit in Paint|image:Use as wallpaper|folder:Show in its folder|edit:Rename…\tF2|save:Save as…\tCtrl+Shift+S|-|info:Details\tI|trash:Move to the trash\tDel");
        if (c >= 0) {
            act(c);
            u->again = true;
        }
    }
    if (asking == 1) {
        int k = ask_text(u, "Rename", "Name of the picture", newname, sizeof(newname), "Rename");
        if (k == 1 && *newname && !strchr(newname, '/')) {
            char a[PATH_MAX], z[PATH_MAX + 260];
            snprintf(a, sizeof(a), "%s", full(at));
            snprintf(z, sizeof(z), "%s/%s", dir, newname);
            struct stat st;
            if (strcmp(a, z)) {
                if (!lstat(z, &st)) say("There is already a file with this name.", true);
                else if (rename(a, z)) say(sfmt("The picture could not be renamed: %s", strerror(errno)), true);
                else {
                    scan(dir, newname);
                    if (at >= 0) show(at);
                }
            }
            asking = 0;
        } else if (k == 2) asking = 0;
    }
    if (filepick(u, &pick)) {
        if (!pick.save) {
            open_path(pick.path);
        } else {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s", pick.path);
            if (!ext_in(p, "png jpg jpeg bmp")) strncat(p, ".png", sizeof(p) - strlen(p) - 1);
            if (editing) edit_save(p);
            else if (s && s->st == 2) {
                if (pix_save(s->f.m[0], p, 93)) say(sfmt("The picture could not be saved: %s", strerror(errno)), true);
                else {
                    open_path(p);
                    say(sfmt("Saved as “%s”", base_name(p)), false);
                }
            }
        }
    }

keys:
    if (u->was_typing || pick.open || asking) {
        say_frame(u);
        return;
    }
    if (editing) {
        if (ui_key(u, 0, KEY_ESC)) edit_end();
        else if (ui_key(u, M_CTRL, 'S') && dirty) edit_save(sfmt("%s", full(at)));
        say_frame(u);
        return;
    }
    if (ui_key(u, M_CTRL, 'O')) ask_picture();
    if (ui_key(u, 0, KEY_F5)) {
        if (showing) leave_show();
        else start_show();
    }
    if (ui_key(u, 0, KEY_F11) || ui_key(u, 0, 'F')) win_state(win, 3);
    if (gallery || !have) {
        if (ui_key(u, 0, KEY_ESC) && at >= 0) gallery = false;
        say_frame(u);
        return;
    }
    struct slot *q = now_();
    const struct image *im = q && q->st == 2 ? q->f.m[0] : NULL;
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    if (full_scr) {
        cx = u->w / 2;
        cy = u->h / 2;
        r = all;
    }
    int go = ui_key(u, 0, KEY_RIGHT) || ui_key(u, 0, KEY_PGDN) || (!showing && !full_scr && ui_key(u, 0, ' '))
        ? step(at, 1)
        : ui_key(u, 0, KEY_LEFT) || ui_key(u, 0, KEY_PGUP) || ui_key(u, 0, KEY_BACKSPACE) ? step(at, -1)
        : ui_key(u, 0, KEY_HOME)                                                          ? ndirs
        : ui_key(u, 0, KEY_END)                                                           ? nl - 1
                                                                                          : -1;
    if (go >= 0) {
        show(go);
        show_t = u->t;
        u->again = true;
    }
    if (im && (ui_key(u, 0, '+') || ui_key(u, 0, '=') || ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL, '='))) {
        zoom_at(u, r, im, zoom * 1.25f, cx, cy);
        u->again = true;
    }
    if (im && (ui_key(u, 0, '-') || ui_key(u, M_CTRL, '-'))) {
        zoom_at(u, r, im, zoom / 1.25f, cx, cy);
        u->again = true;
    }
    if (ui_key(u, 0, '0') || ui_key(u, M_CTRL, '0')) {
        fit = true;
        u->again = true;
    }
    if (im && (ui_key(u, 0, '1') || ui_key(u, M_CTRL, '1'))) {
        zoom_at(u, r, im, 1, cx, cy);
        u->again = true;
    }
    if (ui_key(u, 0, 'R')) {
        turn_file(6);
        u->again = true;
    }
    if (ui_key(u, M_SHIFT, 'R')) {
        turn_file(8);
        u->again = true;
    }
    if (ui_key(u, 0, 'I')) {
        info = !info;
        u->again = true;
    }
    if (ui_key(u, 0, 'G') || (!full_scr && ui_key(u, 0, KEY_ESC))) {
        gallery = true;
        win_title(win, "Images");
        u->again = true;
    }
    if (ui_key(u, 0, 'E') && im && !full_scr) {
        edit_begin();
        u->again = true;
    }
    if (ui_key(u, 0, 'T')) {
        strip = !strip;
        u->again = true;
    }
    if (ui_key(u, M_CTRL, 'C')) act(A_COPY);
    if (ui_key(u, 0, KEY_F2)) {
        act(A_NAME);
        u->again = true;
    }
    if (ui_key(u, M_CTRL | M_SHIFT, 'S')) {
        act(A_SAVEAS);
        u->again = true;
    }
    if (ui_key(u, 0, KEY_DELETE)) {
        act(A_TRASH);
        u->again = true;
    }
    say_frame(u);
}

static int by_path(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

// The next picture for the widget on the desktop, already in its size, as a file of its own.
static int frame_file(const char *size) {
    int w = 0, h = 0, n = 0, room = 0;
    if (sscanf(size, "%dx%d", &w, &h) != 2 || w < 20 || h < 20 || w > 4000 || h > 4000) return 2;
    char top[PATH_MAX], out[PATH_MAX], **l = NULL, last[PATH_MAX];
    snprintf(top, sizeof(top), "%s/Pictures", home_dir());
    snprintf(out, sizeof(out), "%s/.cache/aura", home_dir());
    mkdirs(out);
    strncat(out, "/frame.png", sizeof(out) - strlen(out) - 1);
    char dirs[24][PATH_MAX];
    int nd = 1;
    strcpy(dirs[0], top);
    for (int i = 0; i < nd; i++) {
        DIR *d = opendir(dirs[i]);
        struct dirent *e;
        while (d && (e = readdir(d)) && n < 5000) {
            char p[PATH_MAX];
            struct stat s;
            if (*e->d_name == '.' || snprintf(p, sizeof(p), "%s/%s", dirs[i], e->d_name) >= (int)sizeof(p) ||
                stat(p, &s))
                continue;
            if (S_ISDIR(s.st_mode) && nd < LEN(dirs)) strcpy(dirs[nd++], p);
            else if (S_ISREG(s.st_mode) && ext_in(p, PIX_EXTS) && s.st_size < 40 << 20) {
                if (n == room) l = realloc(l, (room = room * 2 + 64) * sizeof(*l));
                l[n++] = strdup(p);
            }
        }
        if (d) closedir(d);
    }
    if (!n) return 1;
    qsort(l, n, sizeof(*l), by_path);
    char *b = read_file(sfmt("%s.of", out), NULL);
    snprintf(last, sizeof(last), "%s", b ? b : "");
    free(b);
    int at = 0;
    while (at < n && strcmp(l[at], last) <= 0) at++;
    for (int i = 0; i < n; i++, at++) {
        const char *p = l[at % n];
        size_t z;
        const void *d = file_map(p, &z);
        int iw = 0, ih = 0;
        struct image *m = NULL, *o = image_new(w, h);
        float k = 1;
        if (d && image_size(d, z, &iw, &ih)) {
            k = MAX((float)w / iw, (float)h / ih);
            m = image_decode_fit(d, z, MAX(1, (int)(iw * k + 0.5f)), MAX(1, (int)(ih * k + 0.5f)));
        }
        file_unmap(d, z);
        if (m && o) {
            struct canvas c = image_canvas(o, 1);
            float f = MAX((float)w / m->w, (float)h / m->h);
            clear(&c, RGB(0));
            draw_image(&c, m, R((w - m->w * f) / 2, (h - m->h * f) / 2, m->w * f, m->h * f), 0, 1);
            write_file(sfmt("%s.of", out), p, strlen(p));
            char tmp[PATH_MAX];
            snprintf(tmp, sizeof(tmp), "%s.new", out);
            return image_save_png(o, tmp) || rename(tmp, out) ? 1 : 0;
        }
        image_free(m);
        image_free(o);
    }
    return 1;
}

int app_images(int argc, char **argv) {
    prefs_load();
    if (argc > 2 && !strcmp(argv[1], "--frame")) return frame_file(argv[2]);
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s/Pictures", home_dir());
    win = win_open("Images", "images", 940, 640, 0, frame, NULL);
    struct stat st;
    gallery = true;
    if (argc > 1) open_path(argv[1]);
    if (!nl && !*dir) scan(stat(d, &st) ? home_dir() : d, NULL);
    return app_run();
}
