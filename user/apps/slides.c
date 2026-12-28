// SPDX-License-Identifier: GPL-3.0-or-later
// Slides: presentations. Reads and writes pptx, exports PDF and pictures. The model is in deck.c, the slide show in
// show.c.
//
// One change is one deck_begin(), see change(). The text of the chosen object is worked on in a copy, E: it takes the
// place of the object as soon as something changes in it (text_live), so that typing has a history of its own and the
// deck gets one step for it. put_down() ends that.
#include "office.h"
#include "deck.h"

enum { ON_SLIDE, ON_LIST, ON_NOTES };
enum { DO_NONE, DO_TEXT, DO_MOVE, DO_SIZE, DO_TURN, DO_KNOB, DO_END, DO_BAND };
// chosen objects by number, chosen slides by uid; where the keys go
static struct deck *d;
static int pick[4096], npick;
static u32 *mark;
static int nmark;
static int where;
static u64 slide_id, list_id, notes_id;
// the text that is worked on, and the notes
static struct obj *E;
static int ek = -1;
static bool elive, typing;
static struct rdoc *N;
static bool nlive;
static u32 nof;

// the text to go on with after a change
static struct {
    bool on;
    int k;
    struct rpos a, c;
} back;

static u64 last_tag;
static u32 last_id;
static double last_t;
static float zoom, cx, cy, Z, SX, SY, list_w = 176, panel_w, notes_h;
static bool panel = true, notes_on, finding, cased, shapes_open, grid_open, link_open, data_open;
static int tab, seen_n;
static struct rect shapes_at, grid_at;
static struct scroll list_sc, notes_sc, panel_sc;
static bool list_show;

// what the mouse is doing; lx, ly: lines that something snapped to
static struct {
    int mode, h, k, nx, ny;
    bool moved, was, ctrl;
    float x, y, px, py, lx, ly;
    struct rect box;
    float p[4], gx[640], gy[640];
} G;

static struct {
    float x, y, w, h, rot;
} from[4096];

static char find[200], repl[200], link_buf[500];
static int matches, match_at_;

enum {
    X_NEW = 1,
    X_OPEN,
    X_SAVE,
    X_SAVEAS,
    X_PDF,
    X_PNG,
    X_HOME,
    X_FULL,
    X_FIND,
    X_UNDO,
    X_REDO,
    X_SHOW,
    X_SHOW_HERE,
    X_SLIDE,
    X_TEXT,
    X_PIC,
    X_LINK,
    X_NOTES,
    X_PANEL,
    X_CUT,
    X_COPY,
    X_PASTE,
    X_DUP,
    X_DEL,
    X_ALL,
    X_FRONT,
    X_FORWARD,
    X_BACKWARD,
    X_BACK,
    X_AL_L,
    X_AL_C,
    X_AL_R,
    X_AL_T,
    X_AL_M,
    X_AL_B,
    X_SPREAD_X,
    X_SPREAD_Y,
    X_GROUP,
    X_UNGROUP,
    X_FLIP_X,
    X_FLIP_Y,
    X_TURN,
    X_HIDE,
    X_DATA,
    X_EMPTY
};

static void do_it(struct ui *u, int x);
#define CM 28.3465f

// ---- choosing and changing ----------------------------------------------------------------------
static struct slide *here(void) { return d->s[d->cur]; }

static bool chosen(int k) {
    for (int i = 0; i < npick; i++)
        if (pick[i] == k) return true;
    return false;
}

static bool no_text(const struct rdoc *t) { return t->np == 1 && !t->p[0]->n && !t->p[0]->a.tbl; }

static bool texty(const struct obj *o) {
    return (o->kind == OB_BOX && o->role != RO_PIC && !o->pic) || o->kind == OB_TABLE;
}

static void drop_obj(struct slide *s, int k) {
    obj_free(s->o[k]);
    memmove(s->o + k, s->o + k + 1, (--s->n - k) * sizeof(*s->o));
    int n = 0;
    for (int i = 0; i < npick; i++)
        if (pick[i] != k) pick[n++] = pick[i] > k ? pick[i] - 1 : pick[i];
    npick = n;
}

static void unsaved(const struct rdoc *t) {
    if (rd_dirty(t) && !deck_dirty(d)) d->id = ++d->ids;
}

static void end_text(void) {
    if (E) {
        struct obj *o = E;
        int k = ek;
        bool stray = typing && !o->role && o->kind == OB_BOX && !o->fill && !o->line && no_text(o->t);
        E = NULL;
        ek = -1;
        typing = false;
        if (elive) {
            unsaved(o->t);
            rd_ready(o->t);
        }
        elive = false;
        obj_free(o);
        if (stray && k < here()->n) drop_obj(own_slide(d, d->cur), k);
    }
}

static void end_notes(void) {
    if (N) {
        if (!nlive) rd_free(N);
        else {
            unsaved(N);
            rd_ready(N);
            if (no_text(N)) {
                here()->notes = NULL;
                rd_free(N);
            }
        }
        N = NULL;
        nlive = false;
    }
}

// ends the work on the text and the notes
static void put_down(void) {
    end_text();
    end_notes();
}

static void take(int k) {  // the text of this object is the one that tools and keys change
    put_down();
    struct obj *o = here()->o[k];
    if (!texty(o)) return;
    E = obj_copy(o);
    ek = k;
    elive = false;
    if (!E->t) {
        struct obj *q = obj_text(d, here(), OB_BOX);
        E->t = q->t;
        q->t = NULL;
        obj_free(q);
        E->t->st[0].p.align = E->t->p[0]->a.align = A_CENTER;
        E->va = VA_M;
        if (E->fill) E->t->ink = on_color(E->fill);
    }
    struct rdoc *t = E->t;
    rd_select(t, (struct rpos){ 0, 0 }, (struct rpos){ t->np - 1, t->p[t->np - 1]->n });
    t->reveal = false;
}

static void type_in(int k, struct rpos a, struct rpos c) {
    npick = 1;
    pick[0] = k;
    if (!E || ek != k) take(k);
    if (!E) return;
    struct rdoc *t = E->t;
    a.p = CLAMP(a.p, 0, t->np - 1);
    c.p = CLAMP(c.p, 0, t->np - 1);
    a.i = CLAMP(a.i, 0, t->p[a.p]->n);
    c.i = CLAMP(c.i, 0, t->p[c.p]->n);
    rd_select(t, a, c);
    typing = true;
    where = ON_SLIDE;
    O->take_focus = true;
}

static void type_end(int k) { type_in(k, (struct rpos){ 1 << 20, 1 << 20 }, (struct rpos){ 1 << 20, 1 << 20 }); }

static void change(u64 tag) {  // before a change; the same tag again: still the same step
    if (typing && E) {
        back.on = true;
        back.k = ek;
        back.a = E->t->a;
        back.c = E->t->c;
    }
    put_down();
    if (!tag || tag != last_tag || d->id != last_id || now_s() - last_t > 4) deck_begin(d);
    last_tag = tag;
    last_id = d->id;
    last_t = O->changed_at = now_s();
}

static void grow(struct obj *o) {
    if (o->kind == OB_TABLE) {
        float w = 0;
        struct rtable *g = o->t->ntb ? &o->t->tb[0] : NULL;
        for (int i = 0; g && i < g->ncol; i++) w += g->w[i];
        if (w > 1) o->w = o->t->pw = w;
        o->t->stale = true;
        rd_layout(o->t);
        o->h = o->t->height;
        return;
    }
    obj_grow(o, 0);
}

static void tidy_text(struct rdoc *t) {  // pasted tables and pictures have no place in a text box
    for (int i = 0; i < t->np; i++) {
        struct para *p = t->p[i];
        if (p->a.tbl) {
            p->a.tbl = p->a.head = p->a.row = p->a.col = p->a.span = 0;
            p->lw = 0;
        }
        p->a.page_break = 0;
        for (int r = 0, at = 0; r < p->nr; r++) {
            if (p->r[r].a.pic) {
                rp_cut(p, at, at + p->r[r].n);
                r = -1;
                at = 0;
                p->lw = 0;
                continue;
            }
            at += p->r[r].n;
        }
    }
    t->c.i = MIN(t->c.i, t->p[t->c.p]->n);
    t->a.i = MIN(t->a.i, t->p[t->a.p]->n);
}

static void texted(struct ui *u) {  // after a change in E
    if (!elive) {
        if (nlive) end_notes();
        deck_begin(d);
        struct slide *s = own_slide(d, d->cur);
        obj_free(s->o[ek]);
        s->o[ek] = E;
        E->ref++;
        elive = true;
    } else own_slide(d, d->cur);
    if (E->kind == OB_BOX) tidy_text(E->t);
    else if (!E->t->p[0]->a.tbl) {
        int k = ek;
        put_down();
        drop_obj(own_slide(d, d->cur), k);
        O->changed_at = u->t;
        return;
    }
    grow(E);
    last_tag = 0;
    O->changed_at = u->t;
    ui_wake(u, 0.5);
    u->again = true;
}

static void pick_none(void) {
    put_down();
    npick = 0;
}

static void pick_add(int k) {
    struct slide *s = here();
    int g = s->o[k]->grp;
    for (int i = 0; i < s->n && npick < LEN(pick); i++)
        if ((i == k || (g && s->o[i]->grp == g)) && !chosen(i)) pick[npick++] = i;
}

static void pick_one(int k) {
    if (npick == 1 && pick[0] == k) return;
    put_down();
    npick = 0;
    pick_add(k);
}

static void pick_drop(int k) {
    put_down();
    int g = here()->o[k]->grp, n = 0;
    for (int i = 0; i < npick; i++)
        if (pick[i] != k && !(g && here()->o[pick[i]]->grp == g)) pick[n++] = pick[i];
    npick = n;
}

static bool marked(int i) {
    if (i == d->cur) return true;
    for (int k = 0; k < nmark; k++)
        if (mark[k] == d->s[i]->uid) return true;
    return false;
}

static void mark_add(int i) {
    if (marked(i) && i != d->cur) return;
    mark = realloc(mark, (nmark + 1) * sizeof(*mark));
    mark[nmark++] = d->s[i]->uid;
}

static int *all_marked(int *n) {
    int *v = malloc((d->ns + 1) * sizeof(*v));
    *n = 0;
    for (int i = 0; i < d->ns; i++)
        if (marked(i)) v[(*n)++] = i;
    return v;
}

static void go_to(int i) {
    i = CLAMP(i, 0, d->ns - 1);
    back.on = false;
    if (i != d->cur) {
        pick_none();
        d->cur = i;
        seen_n = -1;
    }
    nmark = 0;
    list_show = true;
}

static void add(struct obj *o) {
    change(0);
    back.on = false;
    struct slide *s = own_slide(d, d->cur);
    obj_add(s, o);
    npick = 1;
    pick[0] = s->n - 1;
    O->take_focus = true;
    where = ON_SLIDE;
}

static void settle(struct obj *o) {  // a new table, chart or picture takes an empty place for text, when there is one
    int at = -1;
    for (int i = 0; i < here()->n && at < 0; i++)
        if (here()->o[i]->role == RO_BODY && obj_empty(here()->o[i])) at = i;
    if (at >= 0) {
        const struct obj *q = here()->o[at];
        if (o->kind == OB_PIC) {
            float k = MIN(q->w / o->w, q->h / o->h);
            o->w *= k;
            o->h *= k;
            o->x = q->x + (q->w - o->w) / 2;
            o->y = q->y + (q->h - o->h) / 2;
        } else {
            o->x = q->x;
            o->y = q->y;
            if (o->kind == OB_TABLE) obj_size(o, q->w, MIN(o->h, q->h));
            else obj_size(o, q->w, q->h);
        }
    }
    add(o);
    if (at >= 0) { drop_obj(own_slide(d, d->cur), at); }
}

#define EACH(o)                        \
    for (int i_ = 0; i_ < npick; i_++) \
        for (struct obj *o = own_obj(d, d->cur, pick[i_]); o; o = NULL)
#define SEEN(o)                        \
    for (int i_ = 0; i_ < npick; i_++) \
        for (struct obj *o = here()->o[pick[i_]]; o; o = NULL)

static struct rect around(void) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    SEEN(o) {
        struct rect r = obj_bounds(o);
        x0 = MIN(x0, r.x);
        y0 = MIN(y0, r.y);
        x1 = MAX(x1, r.x + r.w);
        y1 = MAX(y1, r.y + r.h);
    }
    return npick ? R(x0, y0, x1 - x0, y1 - y0) : R(0, 0, 0, 0);
}

static void undo(struct ui *u, bool redo) {
    u->again = true;
    last_tag = 0;
    back.on = false;
    struct rdoc *t = where == ON_NOTES ? nlive ? N : NULL : elive ? E->t : NULL;
    if (t && (redo ? t->at < t->nu : t->at > 0)) {
        rd_undo(t, redo);
        if (t == N) own_slide(d, d->cur);
        else texted(u);
        return;
    }
    if (redo ? d->at >= d->nu : !d->at) return;
    u32 uid = here()->uid;
    int n = here()->n;
    put_down();
    if (t && !redo) deck_undo(d, false);
    deck_undo(d, redo);
    nmark = 0;
    if (here()->uid != uid || here()->n != n) npick = 0;
    list_show = true;
}

// ---- files --------------------------------------------------------------------------------------
static void open_deck(struct deck *n) {
    if (d) {
        put_down();
        deck_free(d);
    }
    d = n;
    npick = nmark = 0;
    zoom = 0;
    cx = d->w / 2;
    cy = d->h / 2;
    finding = false;
    list_sc = (struct scroll){ 0 };
    back.on = false;
    last_tag = 0;
    where = ON_SLIDE;
    data_open = link_open = false;
    seen_n = -1;
    notes_on = false;
    for (int i = 0; i < d->ns; i++) notes_on |= d->s[i]->notes != NULL;
}

static void fresh(int k) { open_deck(template_deck(k)); }

static int load(const char *p, char *err, int n) {
    struct deck *q = deck_new(0);
    if (deck_load(q, p, err, n)) {
        deck_free(q);
        return -1;
    }
    open_deck(q);
    return 0;
}

static int store(const char *p, char *err, int n) { return deck_save(d, p, err, n); }
static int to_pdf(const char *p) { return deck_pdf(d, p); }

static void saved(bool yes) {
    d->saved = yes ? d->id : 0;
    if (yes) {
        d->lost = 0;
        if (E) E->t->saved = E->t->at;
        if (N) N->saved = N->at;
        last_tag = 0;
    }
}

static bool dirty(void) { return deck_dirty(d) || (elive && rd_dirty(E->t)) || (nlive && rd_dirty(N)); }
static u32 rev(void) { return d->rev; }

static const char *loss(void) {
    static char t[300];
    static const struct {
        int f;
        const char *n;
    } L[] = { { PL_ANIM, "animations" }, { PL_VIDEO, "sound or video" }, { PL_COMMENTS, "comments" },
        { PL_DRAWINGS, "special drawings" }, { PL_CHARTS, "special charts" }, { PL_LINKS, "actions" } };
    *t = 0;
    int n = 0;
    for (int i = 0; i < LEN(L); i++)
        if (d->lost & L[i].f) n += snprintf(t + n, sizeof(t) - n, "%s%s", n ? ", " : "", L[i].n);
    return t;
}

static void suggest(char *b, int n) {
    slide_title(d, 0, b, n);
    if (!strcmp(b, "Slide 1")) *b = 0;
}

static void preview(struct ui *u, struct rect k, int i) {
    static struct deck *p[16];
    if (!p[i]) p[i] = template_deck(i);
    slide_draw(u->c, p[i], p[i]->s[0], k.x, k.y, k.w / p[i]->w, 0, NULL);
}

static struct pict *read_pict(const char *p) {
    size_t n;
    char *b = read_file(p, &n);
    struct pict *k = b ? pict_new(b, n,
                             ext_in(p, "jpeg jpg")  ? "jpg"
                                 : ext_in(p, "gif") ? "gif"
                                 : ext_in(p, "bmp") ? "bmp"
                                                    : "png")
                       : NULL;
    free(b);
    if (!k) say(sfmt("“%s” is no picture that Slides can read", base_name(p)), true);
    return k;
}

static void crop_to(struct obj *o) {
    float a = (float)o->pic->w / o->pic->h, b = o->w / MAX(o->h, 1);
    memset(o->crop, 0, sizeof(o->crop));
    if (a > b) o->crop[0] = o->crop[2] = (1 - b / a) / 2;
    else o->crop[1] = o->crop[3] = (1 - a / b) / 2;
}

// into the chosen picture or place, else into an empty place, else as a new object
static void put_pict(struct pict *p) {
    int at = -1;
    struct slide *s = here();
    if (npick == 1 && (s->o[pick[0]]->kind == OB_PIC || s->o[pick[0]]->role == RO_PIC)) at = pick[0];
    for (int i = 0; i < s->n && at < 0; i++)
        if (s->o[i]->role == RO_PIC && obj_empty(s->o[i])) at = i;
    if (at >= 0) {
        change(0);
        struct obj *o = own_obj(d, d->cur, at);
        pict_free(o->pic);
        o->pic = p;
        o->kind = OB_PIC;
        crop_to(o);
        npick = 1;
        pick[0] = at;
        return;
    }
    struct obj *o = obj_new(OB_PIC);
    o->pic = p;
    o->lw = 0;
    float w = p->w * 0.75f, h = p->h * 0.75f, q = MIN(1, MIN(d->w * 0.62f / w, d->h * 0.62f / h));
    o->w = w * q;
    o->h = h * q;
    o->x = (d->w - o->w) / 2;
    o->y = (d->h - o->h) / 2;
    o->shape = SH_RECT;
    settle(o);
}

enum { PICK_PICTURE = PICK_OTHER, PICK_BACK };

static void set_back(struct bground g, u64 tag) {
    change(tag);
    int n, *v = all_marked(&n);
    for (int i = 0; i < n; i++) {
        struct slide *s = own_slide(d, v[i]);
        pict_free(s->bg.pic);
        s->bg = g;
        if (g.pic) g.pic->ref++;
        s->own_bg = true;
    }
    free(v);
}

static void picked(int what, const char *path) {
    struct pict *p = read_pict(path);
    if (!p) return;
    if (what == PICK_BACK) {
        set_back((struct bground){ .pic = p }, 0);
        pict_free(p);
    } else put_pict(p);
    O->take_focus = true;
}

static struct office of = { .app = "slides",
    .title = "Slides",
    .what = "presentation",
    .ext = "pptx",
    .reads = "pptx potx ppsx pptm odp otp ppt pps pot",
    .writes = "pptx odp",
    .kinds = "pptx PowerPoint slides|odp OpenDocument slides|pdf PDF document",
    .tmpl = template_name,
    .ratio = 0.5625f,
    .preview = preview,
    .fresh = fresh,
    .load = load,
    .store = store,
    .pdf = to_pdf,
    .saved = saved,
    .dirty = dirty,
    .rev = rev,
    .loss = loss,
    .suggest = suggest,
    .picked = picked };

// ---- the clipboard: a small deck of its own -----------------------------------------------------
static struct deck *clip;
static char *clip_text;
static bool clip_slides;
static const char *clip_file(const char *ext) { return config_path(sfmt("slides-clip.%s", ext)); }

static struct deck *small_deck(void) {
    struct deck *n = calloc(1, sizeof(*n));
    n->w = d->w;
    n->h = d->h;
    n->dz = d->dz;
    n->dz->ref++;
    return n;
}

static void copy(void) {
    struct str t = { 0 };
    put(&t, "", 0);
    struct deck *n = small_deck();
    clip_slides = where == ON_LIST;
    put_down();
    if (clip_slides) {
        int m, *v = all_marked(&m);
        for (int i = 0; i < m; i++) {
            struct slide *s = d->s[v[i]];
            s->ref++;
            slide_put(n, i, s);
            char b[200];
            slide_title(d, v[i], b, sizeof(b));
            put(&t, b, -1);
            if (i + 1 < m) put(&t, "\n", 1);
        }
        free(v);
    } else {
        struct slide *s = calloc(1, sizeof(*s));
        s->ref = 1;
        s->uid = new_uid();
        s->lay = here()->lay;
        for (int i = 0; i < here()->n; i++)
            if (chosen(i)) {
                struct obj *o = here()->o[i];
                obj_add(s, obj_copy(o));
                if (o->t && !obj_empty(o)) {
                    char *b = rd_text(o->t, false);
                    if (t.n) put(&t, "\n", 1);
                    put(&t, b, -1);
                    free(b);
                }
            }
        slide_put(n, 0, s);
        if (!t.n) put(&t, s->n == 1 ? "Object" : sfmt("%d objects", s->n), -1);
    }
    deck_free(clip);
    clip = n;
    free(clip_text);
    clip_text = t.b;
    clipboard_set(t.b, t.n);
    char err[200];
    if (!deck_save(n, clip_file("pptx"), err, sizeof(err)))
        write_file(clip_file("txt"), sfmt("%c", clip_slides ? 'S' : 'O'), 1), write_file(clip_file("text"), t.b, t.n);
}

static int new_groups(int g) {
    static int was[64], now[64], n;
    if (g < 0) {
        n = 0;
        return 0;
    }
    if (!g) return 0;
    for (int i = 0; i < n; i++)
        if (was[i] == g) return now[i];
    if (n == 64) return ++d->grps;
    was[n] = g;
    return now[n++] = ++d->grps;
}

static void add_copies(struct obj *const *v, int n, float dx, float dy) {
    struct slide *s = own_slide(d, d->cur);
    npick = 0;
    new_groups(-1);
    for (int i = 0; i < n && npick < LEN(pick); i++) {
        struct obj *o = obj_copy(v[i]);
        o->x += dx;
        o->y += dy;
        o->role = 0;
        o->own = false;
        o->grp = new_groups(o->grp);
        obj_add(s, o);
        pick[npick++] = s->n - 1;
    }
}

static struct obj **chosen_objs(int *n) {
    struct slide *s = here();
    struct obj **v = calloc(npick + 1, sizeof(*v));
    *n = 0;
    for (int i = 0; i < s->n; i++)
        if (chosen(i)) {
            v[*n] = s->o[i];
            v[(*n)++]->ref++;
        }
    return v;
}

static void let_go(struct obj **v, int n) {
    for (int i = 0; i < n; i++) obj_free(v[i]);
    free(v);
}

static void duplicate(float dx, float dy) {
    if (!npick) return;
    change(0);
    back.on = false;
    int n = 0;
    struct obj **v = chosen_objs(&n);
    add_copies(v, n, dx, dy);
    let_go(v, n);
}

static void put_slides(struct slide **v, int n, int at) {
    nmark = 0;
    int first = at;
    for (int i = 0; i < n; i++) {
        struct slide *s = slide_copy(v[i]);
        s->uid = new_uid();
        slide_put(d, at++, s);
    }
    npick = 0;
    d->cur = first;
    for (int i = 1; i < n; i++) mark_add(first + i);
    list_show = true;
    seen_n = -1;
}

static bool paste_pic(const char *f) {
    struct pict *p = read_pict(f);
    if (p) {
        put_pict(p);
        O->take_focus = true;
    }
    return p != NULL;
}

static void paste(struct ui *u) {
    const char *f = clip_picture();
    if (f) {
        paste_pic(f);
        u->again = true;
        return;
    }
    const char *t = clipboard_text();
    if (!*t) return;
    struct deck *q = NULL;
    bool slides = clip_slides;
    if (clip && clip_text && !strcmp(t, clip_text)) {
        q = small_deck();
        design_free(q->dz);
        q->dz = clip->dz;
        q->dz->ref++;
        q->w = clip->w;
        q->h = clip->h;
        for (int i = 0; i < clip->ns; i++) {
            clip->s[i]->ref++;
            slide_put(q, i, clip->s[i]);
        }
    } else {
        char *was = read_file(clip_file("text"), NULL), *k = read_file(clip_file("txt"), NULL);
        if (was && k && !strcmp(was, t)) {
            slides = *k == 'S';
            char err[200];
            q = deck_new(0);
            if (deck_load(q, clip_file("pptx"), err, sizeof(err))) {
                deck_free(q);
                q = NULL;
            }
        }
        free(was);
        free(k);
    }
    if (!q) {
        if (*t == '/' && !strchr(t, '\n') && ext_in(t, "png jpg jpeg jfif gif bmp webp tif tiff ico svg wmf emf") &&
            !access(t, R_OK)) {
            struct pict *p = read_pict(t);
            if (p) put_pict(p);
            return;
        }
        struct obj *o = obj_text(d, here(), OB_BOX);
        o->w = d->w * 0.5f;
        o->fit = FIT_GROW;
        rd_insert(o->t, t, MIN(strlen(t), 200000));
        rd_ready(o->t);
        o->h = 40;
        grow(o);
        o->x = (d->w - o->w) / 2;
        o->y = MAX(0, (d->h - o->h) / 2);
        add(o);
        return;
    }
    if (q->w != d->w || q->h != d->h) deck_resize(q, d->w, d->h);
    if (q->dz != d->dz) {
        d->dz->ref++;
        deck_design(q, d->dz);
    }
    change(0);
    back.on = false;
    if (slides) {
        int at = d->cur;
        for (int i = at; i < d->ns; i++)
            if (marked(i)) at = i;
        put_slides(q->s, q->ns, at + 1);
        where = ON_LIST;
    } else {
        static u32 of_;
        static float step_;
        if (of_ == here()->uid) step_ += 14;
        else step_ = 0;
        bool same = false;
        for (int i = 0; i < here()->n && !same; i++)
            for (int k = 0; k < q->s[0]->n; k++)
                if (here()->o[i]->x == q->s[0]->o[k]->x + step_ && here()->o[i]->y == q->s[0]->o[k]->y + step_)
                    same = true;
        if (same) step_ += 14;
        of_ = here()->uid;
        add_copies(q->s[0]->o, q->s[0]->n, step_, step_);
        where = ON_SLIDE;
        O->take_focus = true;
    }
    deck_free(q);
    u->again = true;
}

// ---- order, places, groups ----------------------------------------------------------------------
static void reorder(int x) {  // the chosen objects move as one block; X_GROUP: to the topmost of them
    // below, over: how many others are below the lowest and below the topmost one
    change(0);
    back.on = false;
    struct slide *s = own_slide(d, d->cur);
    struct obj **v = malloc((s->n + 1) * sizeof(*v)), **rest = malloc((s->n + 1) * sizeof(*rest));
    int m = 0, n = 0, below = 0, over = 0;
    for (int i = 0; i < s->n; i++)
        if (chosen(i)) {
            if (!m) below = n;
            over = n;
            v[m++] = s->o[i];
        } else rest[n++] = s->o[i];
    int at = x == X_FRONT ? n
        : x == X_BACK     ? 0
        : x == X_GROUP    ? over
        : x == X_FORWARD  ? MIN(over + 1, n)
                          : MAX(below - 1, 0);
    if (x == X_FORWARD)
        while (at && at < n && rest[at]->grp && rest[at - 1]->grp == rest[at]->grp) at++;
    if (x == X_BACKWARD)
        while (at && at < n && rest[at]->grp && rest[at - 1]->grp == rest[at]->grp) at--;
    int k = 0;
    npick = 0;
    for (int i = 0; i <= n; i++) {
        if (i == at)
            for (int j = 0; j < m; j++) {
                if (npick < LEN(pick)) pick[npick++] = k;
                s->o[k++] = v[j];
            }
        if (i < n) s->o[k++] = rest[i];
    }
    free(v);
    free(rest);
}

struct unit {
    int grp, k;
    struct rect r;
    float dx, dy;
};

static struct unit *units(int *n) {
    struct unit *v = calloc(npick + 1, sizeof(*v));
    *n = 0;
    for (int i = 0; i < npick; i++) {
        struct obj *o = here()->o[pick[i]];
        struct rect r = obj_bounds(o);
        int k = 0;
        while (k < *n && !(o->grp && v[k].grp == o->grp)) k++;
        if (k == *n) {
            v[(*n)++] = (struct unit){ o->grp, pick[i], r, 0, 0 };
            continue;
        }
        struct rect *q = &v[k].r;
        float x1 = MAX(q->x + q->w, r.x + r.w), y1 = MAX(q->y + q->h, r.y + r.h);
        q->x = MIN(q->x, r.x);
        q->y = MIN(q->y, r.y);
        q->w = x1 - q->x;
        q->h = y1 - q->y;
    }
    return v;
}

static int by_x(const void *a, const void *b) {
    const struct unit *p = a, *q = b;
    float x = p->r.x + p->r.w / 2 - q->r.x - q->r.w / 2;
    return x < 0 ? -1 : x > 0;
}

static int by_y(const void *a, const void *b) {
    const struct unit *p = a, *q = b;
    float x = p->r.y + p->r.h / 2 - q->r.y - q->r.h / 2;
    return x < 0 ? -1 : x > 0;
}

static void line_up(int x) {
    int n;
    struct unit *v = units(&n);
    if (!n) {
        free(v);
        return;
    }
    struct rect a = n > 1 ? around() : R(0, 0, d->w, d->h);
    if (x == X_SPREAD_X || x == X_SPREAD_Y) {
        if (n < 3) {
            say("Choose three or more objects first", true);
            free(v);
            return;
        }
    }
    for (int i = 0; i < n; i++) {
        struct rect r = v[i].r;
        if (x == X_AL_L) v[i].dx = a.x - r.x;
        if (x == X_AL_C) v[i].dx = a.x + (a.w - r.w) / 2 - r.x;
        if (x == X_AL_R) v[i].dx = a.x + a.w - r.w - r.x;
        if (x == X_AL_T) v[i].dy = a.y - r.y;
        if (x == X_AL_M) v[i].dy = a.y + (a.h - r.h) / 2 - r.y;
        if (x == X_AL_B) v[i].dy = a.y + a.h - r.h - r.y;
    }
    if (x == X_SPREAD_X) {
        qsort(v, n, sizeof(*v), by_x);
        float sum = 0, at = a.x;
        for (int i = 0; i < n; i++) sum += v[i].r.w;
        float gap = (a.w - sum) / (n - 1);
        for (int i = 0; i < n; i++) {
            v[i].dx = at - v[i].r.x;
            at += v[i].r.w + gap;
        }
    }
    if (x == X_SPREAD_Y) {
        qsort(v, n, sizeof(*v), by_y);
        float sum = 0, at = a.y;
        for (int i = 0; i < n; i++) sum += v[i].r.h;
        float gap = (a.h - sum) / (n - 1);
        for (int i = 0; i < n; i++) {
            v[i].dy = at - v[i].r.y;
            at += v[i].r.h + gap;
        }
    }
    change(0);
    EACH(o) for (int i = 0; i < n; i++) if (v[i].grp ? v[i].grp == o->grp : v[i].k == pick[i_]) {
        if (fabsf(v[i].dx) + fabsf(v[i].dy) > 1e-3f) {
            o->x += v[i].dx;
            o->y += v[i].dy;
            if (o->role) o->own = true;
        }
        break;
    }
    free(v);
}

static void flip(bool down) {
    struct rect a = around();
    bool many = npick > 1;
    change(0);
    EACH(o) {
        if (down) o->my = !o->my;
        else o->mx = !o->mx;
        if (many) {
            if (down) o->y = 2 * a.y + a.h - o->y - o->h;
            else o->x = 2 * a.x + a.w - o->x - o->w;
        }
        if (o->rot) o->rot = fmodf(360 - o->rot, 360);
        if (o->role) o->own = true;
    }
}

static void turn_by(float w) {
    change(0);
    EACH(o) {
        if (o->kind == OB_LINE) {
            float p[4], x = o->x + o->w / 2, y = o->y + o->h / 2;
            line_ends(o, p);
            for (int i = 0; i < 4; i += 2) {
                p[i] -= x;
                p[i + 1] -= y;
                turn_xy(w, &p[i], &p[i + 1]);
                p[i] += x;
                p[i + 1] += y;
            }
            line_set(o, p);
        } else if (o->kind != OB_TABLE) o->rot = fmodf(o->rot + w + 360, 360);
        if (o->role) o->own = true;
    }
}

static void delete_objs(void) {  // a used place becomes empty again, an empty one goes
    if (!npick) return;
    bool full = false;
    SEEN(o) full |= o->role && !obj_empty(o) && !o->pic;
    bool lone = npick == 1 && full;
    change(0);
    back.on = false;
    if (lone) {
        struct obj *o = own_obj(d, d->cur, pick[0]);
        struct rdoc *t = o->t;
        rd_select(t, (struct rpos){ 0, 0 }, (struct rpos){ t->np - 1, t->p[t->np - 1]->n });
        if (rd_some(t)) rd_delete(t);
        struct para *p = t->p[0];
        p->a = t->st[0].p;
        p->r[0].a = t->st[0].c;
        p->r[0].a.size = box_size(t, 0);
        p->lw = 0;
        rd_ready(t);
        return;
    }
    struct slide *s = own_slide(d, d->cur);
    for (int i = s->n - 1; i >= 0; i--)
        if (chosen(i)) {
            struct obj *o = s->o[i];
            if (o->role == RO_PIC && o->pic) {
                o = own_obj(d, d->cur, i);
                pict_free(o->pic);
                o->pic = NULL;
                o->kind = OB_BOX;
                memset(o->crop, 0, sizeof(o->crop));
                continue;
            }
            drop_obj(s, i);
        }
    npick = 0;
}

static void delete_slides(void) {
    int n, *v = all_marked(&n);
    if (n == d->ns) {
        change(0);
        back.on = false;
        int lay = d->ns > 1 ? 0 : here()->lay;
        while (d->ns) slide_drop(d, d->ns - 1);
        slide_put(d, 0, slide_new(d, lay));
        d->cur = 0;
    } else {
        change(0);
        back.on = false;
        for (int i = n - 1; i >= 0; i--) slide_drop(d, v[i]);
        d->cur = CLAMP(v[0], 0, d->ns - 1);
        say(n > 1 ? sfmt("%d slides deleted. Ctrl+Z brings them back.", n) : "Slide deleted. Ctrl+Z brings it back.",
            false);
    }
    free(v);
    npick = nmark = 0;
    list_show = true;
    seen_n = -1;
}

static void new_slide(int lay) {
    change(0);
    back.on = false;
    if (lay < 0) {
        lay = here()->lay;
        const char *t = d->dz->l[CLAMP(lay, 0, d->dz->nl - 1)].type;
        if (!strcmp(t, "title") || !strcmp(t, "secHead") || !strcmp(t, "blank"))
            for (int i = 0; i < d->dz->nl; i++)
                if (!strcmp(d->dz->l[i].type, "obj")) lay = i;
    }
    struct slide *s = slide_new(d, lay);
    s->trans = here()->trans;
    s->tsec = here()->tsec;
    slide_put(d, d->cur + 1, s);
    npick = nmark = 0;
    d->cur++;
    list_show = true;
    seen_n = -1;
}

static struct obj *new_shape(int k) {
    struct obj *o = obj_text(d, here(), OB_BOX);
    bool wide = k == SH_RECT || k == SH_ROUND || k == SH_PARA || k == SH_TRAP || (k >= SH_RIGHT && k <= SH_OBUBBLE) ||
        k == SH_CLOUD || k == SH_WAVE || k == SH_FRAME || k == SH_ROUND2;
    o->shape = k;
    memcpy(o->adj, SHAPES[k].a, sizeof(o->adj));
    o->w = wide ? 200 : 140;
    o->h = wide ? 120 : 140;
    if (k == SH_UP || k == SH_DOWN) {
        o->w = 110;
        o->h = 160;
    }
    o->x = (d->w - o->w) / 2;
    o->y = (d->h - o->h) / 2;
    o->lw = 0;
    o->va = VA_M;
    o->fit = FIT_SHRINK;
    o->t->st[0].p.align = o->t->p[0]->a.align = A_CENTER;
    o->fill = d->dz->ac[0];
    o->t->ink = on_color(o->fill);
    if (k == SH_ARC) {
        o->fill = 0;
        o->line = d->dz->ac[0];
        o->lw = 4;
        o->t->ink = ink_of(d, here());
    }
    return o;
}

static void apart(struct obj *o) {
    for (bool hit = true; hit;) {
        hit = false;
        for (int i = 0; i < here()->n; i++)
            if (fabsf(here()->o[i]->x - o->x) < 1 && fabsf(here()->o[i]->y - o->y) < 1) hit = true;
        if (hit) {
            o->x += 16;
            o->y += 16;
        }
        if (o->x > d->w - 40 || o->y > d->h - 40) break;
    }
}

static void save_png(void) {
    put_down();
    char t[80], dir[PATH_MAX - 100], p[PATH_MAX + 300];
    snprintf(dir, sizeof(dir), "%s/Pictures", home_dir());
    mkdirs(dir);
    slide_title(d, d->cur, t, sizeof(t));
    for (char *q = t; *q; q++)
        if (*q == '/') *q = '-';
    int w = 1920, h = lroundf(1920 * d->h / d->w);
    struct image *m = image_new(w, h);
    struct canvas c = image_canvas(m, 1);
    clear(&c, RGB(0xFFFFFF));
    slide_draw(&c, d, here(), 0, 0, MAX(w / d->w, h / d->h), 0, NULL);
    snprintf(p, sizeof(p), "%s", free_name(dir, sfmt("%s.png", t)));
    if (image_save_png(m, p)) say(sfmt("The picture cannot be written: %s", strerror(errno)), true);
    else say(sfmt("“%s” is in Pictures", base_name(p)), false);
    image_free(m);
}

// ---- finding: all texts of all slides, one after the other --------------------------------------
static struct obj *nth_text(int *slide, int *k, int *nth) {
    for (int i = 0; i < d->ns; i++)
        for (int j = 0; j < d->s[i]->n; j++) {
            struct obj *o = d->s[i]->o[j];
            if (!o->t || obj_empty(o)) continue;
            int n = rd_find(o->t, find, 0, cased, true);
            if (*nth < n) {
                *slide = i;
                *k = j;
                return o;
            }
            *nth -= n;
        }
    return NULL;
}

static int count_from(int slide) {
    int n = 0;
    for (int i = 0; i < slide; i++)
        for (int j = 0; j < d->s[i]->n; j++) {
            struct obj *o = d->s[i]->o[j];
            if (o->t && !obj_empty(o)) n += rd_find(o->t, find, 0, cased, true);
        }
    return n;
}

static void search(int dir) {
    int before = count_from(d->cur);
    matches = count_from(d->ns);
    if (!matches) {
        pick_none();
        return;
    }
    if (!dir) match_at_ = before;
    else match_at_ += dir;
    match_at_ = (match_at_ % matches + matches) % matches;
    int s = 0, k = 0, nth = match_at_;
    if (!nth_text(&s, &k, &nth)) return;
    if (s != d->cur) go_to(s);
    npick = 1;
    pick[0] = k;
    take(k);
    if (!E) return;
    for (int i = 0; i <= nth; i++) rd_find(E->t, find, 1, cased, i == 0);
    typing = true;
}

static void replace_all(void) {
    change(0);
    back.on = false;
    int n = 0;
    for (int i = 0; i < d->ns; i++)
        for (int j = 0; j < d->s[i]->n; j++) {
            struct obj *o = d->s[i]->o[j];
            int m = o->t && !obj_empty(o) ? rd_find(o->t, find, 0, cased, true) : 0;
            if (!m) continue;
            o = own_obj(d, i, j);
            rd_find(o->t, find, 1, cased, true);
            for (int q = 0; q < m; q++) {
                rd_replace(o->t, repl);
                if (q + 1 < m) rd_find(o->t, find, 1, cased, false);
            }
            rd_ready(o->t);
            grow(o);
            n += m;
        }
    matches = 0;
    say(sfmt("%d replaced", n), false);
}

static void start_show(struct ui *u, int at) {
    put_down();
    show_start(u->win, d, at);
    u->again = true;
}

static void open_link(struct ui *u) {
    const char *l = NULL;
    if (typing && E) l = rd_link_at(E->t, E->t->c);
    else if (npick) l = here()->o[pick[0]]->link;
    else {
        say("Choose an object or a text first", true);
        return;
    }
    snprintf(link_buf, sizeof(link_buf), "%s", l && *l != '#' ? l : "");
    link_open = true;
    u->focus = 0;
}

static void do_it(struct ui *u, int x) {
    u->again = true;
    if (O->start && x != X_NEW && x != X_OPEN && x != X_FULL) return;
    struct slide *s = here();
    switch (x) {
    case X_NEW: of_new_window(); break;
    case X_OPEN: of_pick(PICK_OPEN, NULL, NULL); break;
    case X_SAVE: of_save(); break;
    case X_SAVEAS: of_pick(PICK_SAVE, NULL, NULL); break;
    case X_PDF: of_pick(PICK_EXPORT, NULL, NULL); break;
    case X_PNG: save_png(); break;
    case X_HOME: of_home(); break;
    case X_FULL: win_state(u->win, 3); break;
    case X_FIND:
        finding = true;
        if (typing && rd_some(E->t) && E->t->a.p == E->t->c.p) {
            char *t = rd_text(E->t, true);
            if (strlen(t) < sizeof(find)) strcpy(find, t);
            free(t);
        }
        u->focus = 0;
        if (*find) search(0);
        break;
    case X_UNDO: undo(u, false); break;
    case X_REDO: undo(u, true); break;
    case X_SHOW: start_show(u, 0); break;
    case X_SHOW_HERE: start_show(u, d->cur); break;
    case X_SLIDE:
        new_slide(-1);
        O->take_focus = true;
        where = ON_SLIDE;
        break;
    case X_TEXT: {
        struct obj *o = obj_text(d, s, OB_BOX);
        o->w = 320;
        o->h = 34;
        o->fit = FIT_GROW;
        o->x = (d->w - o->w) / 2;
        o->y = d->h * 0.42f;
        apart(o);
        add(o);
        grow(own_obj(d, d->cur, pick[0]));
        type_end(pick[0]);
        break;
    }
    case X_PIC:
        of_pick(PICK_PICTURE, "Insert a picture", "png jpg jpeg jfif gif bmp webp tif tiff ico svg wmf emf");
        break;
    case X_LINK: open_link(u); break;
    case X_NOTES: notes_on = !notes_on; break;
    case X_PANEL: panel = !panel; break;
    case X_CUT:
    case X_COPY:
        if (where == ON_SLIDE && !npick) break;
        copy();
        if (x == X_CUT) {
            if (where == ON_LIST) delete_slides();
            else {
                change(0);
                s = own_slide(d, d->cur);
                for (int i = s->n - 1; i >= 0; i--)
                    if (chosen(i)) drop_obj(s, i);
            }
        }
        break;
    case X_PASTE: paste(u); break;
    case X_DUP:
        if (where == ON_LIST) {
            change(0);
            int n, *v = all_marked(&n);
            struct slide **q = malloc(n * sizeof(*q));
            for (int i = 0; i < n; i++) {
                q[i] = d->s[v[i]];
                q[i]->ref++;
            }
            put_slides(q, n, v[n - 1] + 1);
            for (int i = 0; i < n; i++) slide_free(q[i]);
            free(q);
            free(v);
        } else duplicate(16, 16);
        break;
    case X_DEL:
        if (where == ON_LIST) delete_slides();
        else delete_objs();
        break;
    case X_ALL:
        if (where == ON_LIST) {
            for (int i = 0; i < d->ns; i++) mark_add(i);
            break;
        }
        put_down();
        npick = 0;
        for (int i = 0; i < s->n && npick < LEN(pick); i++) pick[npick++] = i;
        break;
    case X_FRONT:
    case X_FORWARD:
    case X_BACKWARD:
    case X_BACK:
        if (npick) reorder(x);
        break;
    case X_AL_L:
    case X_AL_C:
    case X_AL_R:
    case X_AL_T:
    case X_AL_M:
    case X_AL_B:
    case X_SPREAD_X:
    case X_SPREAD_Y: line_up(x); break;
    case X_GROUP:
        if (npick > 1) {
            reorder(X_GROUP);
            int g = ++d->grps;
            EACH(o) {
                o->grp = g;
                o->role = 0;
            }
        }
        break;
    case X_UNGROUP:
        if (npick) {
            change(0);
            EACH(o) o->grp = 0;
        }
        break;
    case X_FLIP_X:
    case X_FLIP_Y:
        if (npick) flip(x == X_FLIP_Y);
        break;
    case X_TURN:
        if (npick) turn_by(90);
        break;
    case X_HIDE: {
        change(0);
        bool h = !here()->hidden;
        int n, *v = all_marked(&n);
        for (int i = 0; i < n; i++) own_slide(d, v[i])->hidden = h;
        free(v);
        break;
    }
    case X_DATA: data_open = true; break;
    }
}

// ---- the slide ----------------------------------------------------------------------------------
static const signed char DX[8] = { -1, 0, 1, 1, 1, 0, -1, -1 }, DY[8] = { -1, -1, -1, 0, 1, 1, 1, 0 };

static bool key(struct ui *u, int m, int k) {
    if (!u->key || u->key_used || (u->mods & 15) != m ||
        !(k >= KEY_NAMED ? u->key == k : u->ch && u->ch < 128 && toupper((int)u->ch) == k))
        return false;
    u->key_used = u->again = true;
    return true;
}

// the object as it was when the mouse was pressed
static struct obj *before(int k) {
    struct slide *s = d->nu && d->at == d->nu ? d->u[d->nu - 1].s[MIN(d->cur, d->u[d->nu - 1].ns - 1)] : here();
    return s->o[MIN(k, s->n - 1)];
}

static int under(float x, float y) {
    struct slide *s = here();
    float tol = 4 / Z;
    for (int pass = 0; pass < 2; pass++)
        for (int k = s->n - 1; k >= 0; k--) {
            struct obj *o = s->o[k];
            if (!obj_has(o, x, y, tol)) continue;
            if (!pass && o->kind == OB_BOX && !o->fill && !o->pic && !obj_empty(o)) {
                float lx = x, ly = y;
                obj_local(o, &lx, &ly);
                if (o->line && (lx < tol || ly < tol || lx > o->w - tol || ly > o->h - tol)) return k;
                if (!o->t || !o->t->np) continue;
                struct tplace p = text_place(o);
                if (ly < p.y - tol || ly > p.y + o->t->height * p.z + tol) continue;
            }
            return k;
        }
    return -1;
}

static struct rect sel_box(float *rot) {
    *rot = 0;
    if (npick != 1) return around();
    const struct obj *o = here()->o[pick[0]];
    if (E && ek == pick[0]) o = E;
    *rot = o->kind == OB_LINE ? 0 : o->rot;
    return R(o->x, o->y, o->w, o->h);
}

static bool lone_line(void) { return npick == 1 && here()->o[pick[0]]->kind == OB_LINE; }

// 0..7 around the box, 8 turns, 9 the form, 10 and 11 the ends of a line; false: not there now
static bool grip(int h, float *x, float *y) {
    float rot;
    struct rect b = sel_box(&rot);
    const struct obj *o = here()->o[pick[0]];
    if (lone_line()) {
        if (h < 10) return false;
        float p[4];
        line_ends(o, p);
        *x = SX + p[(h - 10) * 2] * Z;
        *y = SY + p[(h - 10) * 2 + 1] * Z;
        return true;
    }
    if (h > 9) return false;
    float dx, dy;
    if (h < 8) {
        if ((!DX[h] && b.w * Z < 28) || (!DY[h] && b.h * Z < 28)) return false;
        dx = DX[h] * b.w / 2;
        dy = DY[h] * b.h / 2;
    } else if (h == 8) {
        if (npick > 1 || o->kind == OB_TABLE) return false;
        dx = 0;
        dy = -b.h / 2 - 24 / Z;
    } else {
        if (npick > 1 || !shape_knob(o, &dx, &dy)) return false;
        if (o->mx) dx = o->w - dx;
        if (o->my) dy = o->h - dy;
        dx -= b.w / 2;
        dy -= b.h / 2;
    }
    turn_xy(rot, &dx, &dy);
    *x = SX + (b.x + b.w / 2 + dx) * Z;
    *y = SY + (b.y + b.h / 2 + dy) * Z;
    return true;
}

static int grip_at(float mx, float my) {
    if (!npick) return -1;
    static const u8 ORDER[] = { 9, 10, 11, 8, 0, 2, 4, 6, 1, 3, 5, 7 };
    float x, y;
    for (int i = 0; i < 12; i++)
        if (grip(ORDER[i], &x, &y) && fabsf(mx - x) <= 7 && fabsf(my - y) <= 7) return ORDER[i];
    return -1;
}

static int grip_cursor(int h) {
    if (h == 8) return CUR_HAND;
    if (h > 8) return CUR_CROSS;
    float rot;
    sel_box(&rot);
    static const u8 C[] = { CUR_NWSE, CUR_NS, CUR_NESW, CUR_EW };
    return C[((h + (int)lroundf(rot / 45)) % 4 + 4) % 4];
}

static void guides(void) {
    G.nx = G.ny = 0;
    float gx[] = { 0, d->w / 2, d->w }, gy[] = { 0, d->h / 2, d->h };
    for (int i = 0; i < 3; i++) {
        G.gx[G.nx++] = gx[i];
        G.gy[G.ny++] = gy[i];
    }
    const struct layout *l = lay_of(d, here());
    for (int i = 0; i < l->n; i++)
        if (l->o[i]->role == RO_TITLE) {
            G.gx[G.nx++] = l->o[i]->x;
            G.gx[G.nx++] = l->o[i]->x + l->o[i]->w;
            break;
        }
    for (int i = 0; i < here()->n && G.nx < 630; i++) {
        if (chosen(i)) continue;
        struct rect r = obj_bounds(here()->o[i]);
        for (int k = 0; k < 3; k++) {
            G.gx[G.nx++] = r.x + r.w * k / 2;
            G.gy[G.ny++] = r.y + r.h * k / 2;
        }
    }
}

static float snap(const float *g, int n, const float *v, int nv, float *at) {
    float best = 6 / Z, by = 0;
    *at = -1e9f;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < nv; k++)
            if (fabsf(g[i] - v[k]) < best) {
                best = fabsf(g[i] - v[k]);
                by = g[i] - v[k];
                *at = g[i];
            }
    return by;
}

static void drag_begin(bool copy_) {
    if (copy_) duplicate(0, 0);
    else change(0);
    for (int i = 0; i < npick; i++) {
        struct obj *o = here()->o[pick[i]];
        from[i].x = o->x;
        from[i].y = o->y;
        from[i].w = o->w;
        from[i].h = o->h;
        from[i].rot = o->rot;
    }
    float rot;
    G.box = sel_box(&rot);
    guides();
    if (npick == 1) line_ends(here()->o[pick[0]], G.p);
    G.moved = true;
}

static void size_to(struct ui *u, float mx, float my) {
    struct rect b = G.box;
    int hx = DX[G.h], hy = DY[G.h];
    bool one = npick == 1, free_ = u->mods & M_ALT, mid = u->mods & M_CTRL, sh = u->mods & M_SHIFT;
    float rot = one ? from[0].rot : 0, dx = mx - G.x, dy = my - G.y;
    const struct obj *o0 = here()->o[pick[0]];
    bool hold = hx && hy && (one && o0->kind == OB_PIC ? !sh : sh);
    G.lx = G.ly = -1e9f;
    if (!rot && !free_) {
        if (hx) {
            float v = b.x + (hx > 0 ? b.w : 0) + dx;
            dx += snap(G.gx, G.nx, &v, 1, &G.lx);
        }
        if (hy && !hold) {
            float v = b.y + (hy > 0 ? b.h : 0) + dy;
            dy += snap(G.gy, G.ny, &v, 1, &G.ly);
        }
    }
    turn_xy(-rot, &dx, &dy);
    float w = b.w + hx * dx * (mid ? 2 : 1), h = b.h + hy * dy * (mid ? 2 : 1);
    if (hold) {
        float q = G.lx > -1e8f ? w / MAX(b.w, 1) : MAX(w / MAX(b.w, 1), h / MAX(b.h, 1));
        w = b.w * q;
        h = b.h * q;
    }
    w = MAX(w, 6);
    h = MAX(h, 6);
    float ox = mid ? 0 : hx * (w - b.w) / 2, oy = mid ? 0 : hy * (h - b.h) / 2;
    turn_xy(rot, &ox, &oy);
    float x = b.x + b.w / 2 + ox, y = b.y + b.h / 2 + oy, qx = w / MAX(b.w, 1), qy = h / MAX(b.h, 1);
    EACH(o) {
        if (o->role) o->own = true;
        if (o->kind == OB_TABLE) {
            const struct obj *q = before(pick[i_]);
            rd_free(o->t);
            o->t = rd_clone(q->t);
            o->w = q->w;
            o->h = q->h;
        }
        if (one) {
            obj_size(o, w, h);
            o->x = x - o->w / 2;
            o->y = hy < 0 && o->kind == OB_TABLE ? b.y + b.h - o->h : o->kind == OB_TABLE ? b.y : y - h / 2;
            if (o->fit == FIT_GROW && hx) {
                float top = o->y;
                grow(o);
                o->y = top;
            }
            continue;
        }
        float cx_ = x + (from[i_].x + from[i_].w / 2 - b.x - b.w / 2) * qx,
              cy_ = y + (from[i_].y + from[i_].h / 2 - b.y - b.h / 2) * qy;
        bool lies = fabsf(sinf(from[i_].rot * (float)M_PI / 180)) > 0.7f;
        float nw = from[i_].w * (lies ? qy : qx), nh = from[i_].h * (lies ? qx : qy);
        if (o->kind == OB_LINE) {
            o->w = nw;
            o->h = nh;
        } else obj_size(o, nw, nh);
        o->x = cx_ - o->w / 2;
        o->y = cy_ - o->h / 2;
    }
}

static void move_to(struct ui *u, float mx, float my) {
    float dx = mx - G.x, dy = my - G.y;
    if (u->mods & M_SHIFT) {
        if (fabsf(dx) > fabsf(dy)) dy = 0;
        else dx = 0;
    }
    G.lx = G.ly = -1e9f;
    if (!(u->mods & M_ALT)) {
        struct rect b = G.box;
        float rot = npick == 1 ? from[0].rot : 0;
        if (rot) {
            float w = rot * (float)M_PI / 180, c = fabsf(cosf(w)), s = fabsf(sinf(w));
            b = center(b, b.w * c + b.h * s, b.w * s + b.h * c);
        }
        float vx[] = { b.x + dx, b.x + b.w / 2 + dx, b.x + b.w + dx },
              vy[] = { b.y + dy, b.y + b.h / 2 + dy, b.y + b.h + dy };
        if (!(u->mods & M_SHIFT) || dx) dx += snap(G.gx, G.nx, vx, 3, &G.lx);
        if (!(u->mods & M_SHIFT) || dy) dy += snap(G.gy, G.ny, vy, 3, &G.ly);
    }
    EACH(o) {
        o->x = from[i_].x + dx;
        o->y = from[i_].y + dy;
        if (o->role) o->own = true;
    }
}

static void end_to(struct ui *u, float mx, float my) {
    float p[4];
    memcpy(p, G.p, sizeof(p));
    int e = (G.h - 10) * 2, f = 2 - e;
    G.lx = G.ly = -1e9f;
    if (u->mods & M_SHIFT) {
        float dx = mx - p[f], dy = my - p[f + 1], l = hypotf(dx, dy),
              w = roundf(atan2f(dy, dx) / (float)M_PI * 12) / 12 * (float)M_PI;
        mx = p[f] + cosf(w) * l;
        my = p[f + 1] + sinf(w) * l;
    } else if (!(u->mods & M_ALT)) {
        float best = 10 / Z;
        bool hit = false;
        float tx = mx, ty = my;
        for (int i = 0; i < here()->n; i++) {
            const struct obj *o = here()->o[i];
            if (chosen(i) || o->kind == OB_LINE) continue;
            for (int k = 1; k < 8; k += 2) {
                float x = DX[k] * o->w / 2, y = DY[k] * o->h / 2;
                turn_xy(o->rot, &x, &y);
                x += o->x + o->w / 2;
                y += o->y + o->h / 2;
                float l = hypotf(x - mx, y - my);
                if (l < best) {
                    best = l;
                    tx = x;
                    ty = y;
                    hit = true;
                }
            }
        }
        if (hit) {
            G.lx = tx;
            G.ly = ty;
        } else {
            if (fabsf(mx - p[f]) < 5 / Z) tx = p[f];
            if (fabsf(my - p[f + 1]) < 5 / Z) ty = p[f + 1];
        }
        mx = tx;
        my = ty;
    }
    p[e] = mx;
    p[e + 1] = my;
    line_set(own_obj(d, d->cur, pick[0]), p);
}

static void drag(struct ui *u, float mx, float my) {
    if (!G.moved) {
        if (hypotf(mx - G.x, my - G.y) * Z < 3.5f) return;
        if (G.mode == DO_BAND) G.moved = true;
        else drag_begin(G.mode == DO_MOVE && G.ctrl);
    }
    switch (G.mode) {
    case DO_MOVE:
        u->cursor = CUR_MOVE;
        move_to(u, mx, my);
        break;
    case DO_SIZE:
        u->cursor = grip_cursor(G.h);
        size_to(u, mx, my);
        break;
    case DO_END:
        u->cursor = CUR_CROSS;
        end_to(u, mx, my);
        break;
    case DO_KNOB: {
        struct obj *o = own_obj(d, d->cur, pick[0]);
        float x = mx, y = my;
        obj_local(o, &x, &y);
        if (o->mx) x = o->w - x;
        if (o->my) y = o->h - y;
        shape_knob_to(o, x, y);
        *o->preset = *o->adjs = 0;
        o->frev = 0;
        o->fw = 0;
        break;
    }
    case DO_TURN: {
        struct obj *o = own_obj(d, d->cur, pick[0]);
        float w = atan2f(my - o->y - o->h / 2, mx - o->x - o->w / 2) * 180 / (float)M_PI + 90, n = roundf(w / 45) * 45;
        if (u->mods & M_SHIFT) w = roundf(w / 15) * 15;
        else if (!(u->mods & M_ALT) && fabsf(w - n) < 3) w = n;
        o->rot = fmodf(w + 720, 360);
        if (o->role) o->own = true;
        u->cursor = CUR_HAND;
        break;
    }
    }
    O->changed_at = u->t;
    u->again = true;
}

static void click(struct ui *u, float mx, float my) {  // the mouse was pressed and released in one place
    if (G.mode != DO_MOVE || G.moved || G.k < 0 || G.k >= here()->n) return;
    struct obj *o = here()->o[G.k];
    if (G.ctrl) {
        if (G.was) pick_drop(G.k);
        return;
    }
    if (u->mods & M_SHIFT) return;
    if (G.was && npick > 1) {
        put_down();
        npick = 1;
        pick[0] = G.k;
        return;
    }
    if (o->role == RO_PIC && !o->pic) {
        of_pick(PICK_PICTURE, "Choose a picture", "png jpg jpeg jfif gif bmp webp tif tiff ico svg wmf emf");
        return;
    }
    if (!texty(o) || !(G.was || obj_empty(o))) return;
    take(G.k);
    if (!E) return;
    float x = mx, y = my;
    obj_local(E, &x, &y);
    if (E->my) {
        x = E->w - x;
        y = E->h - y;
    }
    struct tplace p = text_place(E);
    struct rpos q = rd_hit(E->t, (x - p.x) / p.z, (y - p.y) / p.z);
    type_in(G.k, q, q);
    u->again = true;
}

static void press(struct ui *u, int hits, float mx, float my) {
    where = ON_SLIDE;
    back.on = false;
    memset(&G, 0, offsetof(typeof(G), gx));
    G.lx = G.ly = -1e9f;
    G.x = mx;
    G.y = my;
    G.ctrl = u->mods & M_CTRL;
    int h = grip_at(u->mx, u->my);
    G.h = h;
    if (h >= 0) {
        G.mode = h < 8 ? DO_SIZE : h == 8 ? DO_TURN : h == 9 ? DO_KNOB : DO_END;
        return;
    }
    if (typing && E && obj_has(E, mx, my, 0)) {
        float x = mx, y = my, e = 5 / Z;
        obj_local(E, &x, &y);
        if (E->kind == OB_TABLE || (x > e && y > e && x < E->w - e && y < E->h - e)) {
            G.mode = DO_TEXT;
            return;
        }
    }
    int k = G.k = under(mx, my);
    if (k < 0) {
        put_down();
        if (!(u->mods & (M_SHIFT | M_CTRL))) npick = 0;
        G.mode = DO_BAND;
        return;
    }
    G.was = chosen(k);
    G.mode = DO_MOVE;
    struct obj *o = here()->o[k];
    if (u->mods & M_SHIFT) {
        if (G.was) {
            pick_drop(k);
            G.mode = DO_NONE;
        } else {
            put_down();
            pick_add(k);
        }
        return;
    }
    if (G.ctrl) {
        if (!G.was) {
            put_down();
            pick_add(k);
        }
        return;
    }
    if (hits & H_DBL) {
        if (npick > 1) {
            put_down();
            npick = 1;
            pick[0] = k;
        }
        if (o->kind == OB_CHART) {
            pick_one(k);
            data_open = true;
            G.mode = DO_NONE;
        } else if (o->kind == OB_PIC) {
            panel = true;
            tab = 1;
        }
        if (texty(o)) G.was = true;
    }
    if (!G.was) {
        put_down();
        npick = 0;
        pick_add(k);
    } else if (typing) {
        put_down();
    }
}

static void text_keys(struct ui *u, bool foc) {  // the mouse and the keys inside the text
    if (foc && u->key && !u->key_used) {
        if (key(u, 0, KEY_ESC)) {
            put_down();
            return;
        }
        if (key(u, M_CTRL, 'Z')) {
            undo(u, false);
            return;
        }
        if (key(u, M_CTRL, 'Y') || key(u, M_CTRL | M_SHIFT, 'Z')) {
            undo(u, true);
            return;
        }
        if (key(u, M_CTRL, KEY_ENTER)) {
            int k = ek + 1;
            while (k < here()->n && !(texty(here()->o[k]) && here()->o[k]->role)) k++;
            if (k < here()->n) type_end(k);
            else {
                new_slide(-1);
                for (k = 0; k < here()->n; k++)
                    if (texty(here()->o[k])) {
                        type_end(k);
                        break;
                    }
            }
            return;
        }
    }
    struct tplace p = text_place(E);
    float x = (u->mx - SX) / Z, y = (u->my - SY) / Z, mx = u->mx, my = u->my;
    obj_local(E, &x, &y);
    if (E->my) {
        x = E->w - x;
        y = E->h - y;
    }
    bool give = !(u->pressed && G.mode != DO_TEXT) && (G.mode == DO_NONE || G.mode == DO_TEXT);
    u32 r = E->t->rev;
    if (give && u->pressed && u->mods & M_CTRL) {
        const char *l = rd_link_at(E->t, rd_hit(E->t, (x - p.x) / p.z, (y - p.y) / p.z));
        if (l && *l == '#') {
            u32 id = strtoul(l + 1, NULL, 10);
            for (int i = 0; i < d->ns; i++)
                if (d->s[i]->uid == id) {
                    go_to(i);
                    u->again = true;
                    return;
                }
        }
    }
    u->mx = x * Z;
    u->my = y * Z;
    bool ch = rd_view(
        u, give ? R(-4, -4, E->w * Z + 8, E->h * Z + 8) : R(0, 0, -1, -1), E->t, p.x * Z, p.y * Z, Z * p.z, foc);
    u->mx = mx;
    u->my = my;
    if (ch || E->t->rev != r) texted(u);
    if (E) E->t->reveal = false;
}

static void slide_keys(struct ui *u) {
    if (!u->key || u->key_used) return;
    int m = u->mods & 15;
    struct slide *s = here();
    struct obj *o = npick == 1 ? s->o[pick[0]] : NULL;
    if (key(u, 0, KEY_ESC)) {
        if (finding) finding = false;
        else pick_none();
        return;
    }
    if (key(u, 0, KEY_DELETE) || key(u, 0, KEY_BACKSPACE)) {
        delete_objs();
        return;
    }
    if (o && (key(u, 0, KEY_ENTER) || key(u, 0, KEY_F2))) {
        if (texty(o)) type_end(pick[0]);
        else if (o->kind == OB_CHART) data_open = true;
        else if (o->role == RO_PIC && !o->pic) do_it(u, X_PIC);
        return;
    }
    if (m == 0 || m == M_SHIFT)
        if (u->key == KEY_TAB && s->n) {
            u->key_used = u->again = true;
            int k = npick ? pick[m ? 0 : npick - 1] : m ? 0 : -1;
            k = (k + (m ? s->n - 1 : 1)) % s->n;
            put_down();
            npick = 0;
            pick_add(k);
            return;
        }
    if (npick && (m == 0 || m == M_SHIFT || m == M_CTRL) &&
        (u->key == KEY_LEFT || u->key == KEY_RIGHT || u->key == KEY_UP || u->key == KEY_DOWN)) {
        float q = m == M_SHIFT ? 10
            : m == M_CTRL      ? 0.25f
                               : 2,
              dx = u->key == KEY_LEFT ? -q
            : u->key == KEY_RIGHT     ? q
                                      : 0,
              dy = u->key == KEY_UP ? -q
            : u->key == KEY_DOWN    ? q
                                    : 0;
        change(1);
        EACH(v) {
            v->x += dx;
            v->y += dy;
            if (v->role) v->own = true;
        }
        u->key_used = u->again = true;
        return;
    }
    if (!npick && !m) {
        if (key(u, 0, KEY_LEFT) || key(u, 0, KEY_UP)) {
            go_to(d->cur - 1);
            return;
        }
        if (key(u, 0, KEY_RIGHT) || key(u, 0, KEY_DOWN)) {
            go_to(d->cur + 1);
            return;
        }
        if (key(u, 0, KEY_HOME)) {
            go_to(0);
            return;
        }
        if (key(u, 0, KEY_END)) {
            go_to(d->ns - 1);
            return;
        }
    }
    // the letter itself goes to the text below
    if (u->ch >= 32 && u->ch != 127 && !(m & (M_CTRL | M_ALT | M_SUPER))) {
        int k = o && texty(o) ? pick[0] : -1;
        if (!npick)
            for (int i = 0; i < s->n && k < 0; i++)
                if (texty(s->o[i]) && obj_empty(s->o[i])) k = i;
        if (k >= 0) type_end(k);
    }
}

static const char *TABLE_MENU =
    "Row above|Row below|Column to the left|Column to the right|-|Join or split cells|Header row on or off|-|trash:Delete row|trash:Delete column";
static const u8 TABLE_DO[] = { RT_ROW_ABOVE, RT_ROW_BELOW, RT_COL_LEFT, RT_COL_RIGHT, 99, RT_JOIN, RT_HEAD, 99,
    RT_DEL_ROW, RT_DEL_COL };

static void table_do(struct ui *u, int what, color c) {
    if (!E || E->kind != OB_TABLE) return;
    rd_table_do(E->t, what, c);
    texted(u);
    O->take_focus = true;
}

static void menus(struct ui *u) {
    static char it[900];
    bool some = npick > 0, tb = E && typing && E->kind == OB_TABLE, grp = false;
    SEEN(o) grp |= o->grp != 0;
    if (typing)
        snprintf(it, sizeof(it),
            "cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|Paste without look\tCtrl+Shift+V|-|link:Link…\tCtrl+K|eraser:Clear the look%s%s",
            tb ? "|-|" : "", tb ? TABLE_MENU : "");
    else
        snprintf(it, sizeof(it),
            some
                ? "cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|layers:Duplicate\tCtrl+D|trash:Delete\tDel|-|arrow-up:Bring to front|arrow-down:Send to back|-|%s|link:Link…\tCtrl+K"
                : "paste:Paste\tCtrl+V|Choose everything\tCtrl+A|-|plus:New slide\tCtrl+M|image:Save this slide as a picture%s",
            some ? grp          ? "Ungroup\tCtrl+Shift+G"
                    : npick > 1 ? "Group\tCtrl+G"
                                : "!Group\tCtrl+G"
                 : "");
    int m = menu(u, "slide", it);
    if (m < 0) return;
    u->again = true;
    O->take_focus = true;
    if (typing && E) {
        static const int W[] = { CLIP_CUT, CLIP_COPY, CLIP_PASTE, CLIP_PASTE_PLAIN };
        u32 r = E->t->rev;
        if (m < 4) rd_clip(E->t, W[m]);
        else if (m == 5) do_it(u, X_LINK);
        else if (m == 6) rd_chars(E->t, RC_CLEAR, (struct cattr){ 0 });
        else if (m >= 8 && m - 8 < LEN(TABLE_DO) && TABLE_DO[m - 8] != 99) {
            table_do(u, TABLE_DO[m - 8], 0);
            return;
        }
        if (E && E->t->rev != r) texted(u);
        return;
    }
    static const int A[] = { X_CUT, X_COPY, X_PASTE, X_DUP, X_DEL, 0, X_FRONT, X_BACK, 0, X_GROUP, X_LINK },
                     B[] = { X_PASTE, X_ALL, 0, X_SLIDE, X_PNG };
    do_it(u, some ? A[m] == X_GROUP && grp ? X_UNGROUP : A[m] : B[m]);
}

static void outline(struct canvas *c, struct rect b, float rot, float w, color col) {
    float p[8];
    static const signed char Q[] = { -1, -1, 1, -1, 1, 1, -1, 1 };
    for (int i = 0; i < 4; i++) {
        float x = Q[i * 2] * b.w / 2, y = Q[i * 2 + 1] * b.h / 2;
        turn_xy(rot, &x, &y);
        p[i * 2] = SX + (b.x + b.w / 2 + x) * Z;
        p[i * 2 + 1] = SY + (b.y + b.h / 2 + y) * Z;
    }
    p_begin(c);
    p_move(p[0], p[1]);
    for (int i = 1; i < 4; i++) p_line(p[i * 2], p[i * 2 + 1]);
    p_close();
    p_stroke(w, col);
}

static void selection(struct ui *u) {
    struct canvas *c = u->c;
    SEEN(o) {
        if (E && ek == pick[i_]) o = E;
        if (o->kind == OB_LINE) {
            if (npick > 1) {
                float p[4];
                line_ends(o, p);
                line(c, SX + p[0] * Z, SY + p[1] * Z, SX + p[2] * Z, SY + p[3] * Z, 1.5f, alpha(T.accent, 0.7f));
            }
        } else outline(c, R(o->x, o->y, o->w, o->h), o->rot, typing ? 1 : 1.5f, alpha(T.accent, typing ? 0.65f : 1));
    }
    if (npick > 1) outline(c, around(), 0, 1, alpha(T.accent, 0.5f));
    if (!npick || (G.moved && G.mode == DO_MOVE)) return;
    float x, y, tx, ty;
    if (grip(8, &x, &y) && grip(1, &tx, &ty)) line(c, x, y, tx, ty, 1, alpha(T.accent, 0.8f));
    for (int h = 0; h < 12; h++) {
        if (!grip(h, &x, &y)) continue;
        if (h == 9) {
            p_begin(c);
            p_move(x, y - 6);
            p_line(x + 6, y);
            p_line(x, y + 6);
            p_line(x - 6, y);
            p_close();
            p_fill(RGB(0xFFC42E));
            p_begin(c);
            p_move(x, y - 6);
            p_line(x + 6, y);
            p_line(x, y + 6);
            p_line(x - 6, y);
            p_close();
            p_stroke(1, RGB(0x8A6100));
        } else if (h >= 8) {
            disc(c, x, y, 5.5f, T.accent);
            disc(c, x, y, 4, RGB(0xFFFFFF));
        } else {
            struct rect k = R(x - 4, y - 4, 8, 8);
            round_fill(c, k, 2, T.accent);
            round_fill(c, inset(k, 1.4f), 1, RGB(0xFFFFFF));
        }
    }
}

static void note_at(struct ui *u, const char *t) {
    float w = text_w(F_MED, T.fs - 1, t) + 16;
    struct rect k = R(MIN(u->mx + 16, u->w - w - 4), u->my + 18, w, 24);
    round_fill(u->c, k, 6, 0xD8181C28);
    text_in(u->c, k, A_CENTER, F_MED, T.fs - 1, t, RGB(0xFFFFFF));
}

static void set_zoom(float z, struct rect r, float mx, float my) {
    float now_ = Z;
    z = clampf(z, 0.15f, 8);
    float px = (mx - SX) / now_, py = (my - SY) / now_;
    zoom = z;
    cx = px + (r.x + r.w / 2 - mx) / z;
    cy = py + (r.y + r.h / 2 - my) / z;
}

static void slide_view(struct ui *u, struct rect r) {
    static struct image *pane;
    static u64 pane_key;
    float sc = u->c->s, fit = MAX(0.05f, MIN((r.w - 48) / d->w, (r.h - 44) / d->h));
    bool over = inside(r, u->mx, u->my) && u->layer >= u->top_layer;
    if (over && u->wheel && u->mods & M_CTRL && Z > 0) {
        int n = wheel_steps(u, 1);
        if (n) set_zoom((zoom > 0 ? zoom : fit) * powf(1.12f, -n), r, u->mx, u->my);
    }
    Z = zoom > 0 ? zoom : fit;
    float w = d->w * Z, h = d->h * Z;
    if (over && (u->wheel || u->wheel_x)) {
        if (h + 44 > r.h + 1 || w + 48 > r.w + 1) {
            bool side = u->mods & M_SHIFT;
            cx += (u->wheel_x + (side ? u->wheel : 0)) * 50 / Z;
            cy += (side ? 0 : u->wheel) * 50 / Z;
        } else if (u->wheel) {
            static double last;
            int n = wheel_steps(u, 1);
            if (n && u->t - last > 0.12) {
                last = u->t;
                go_to(d->cur + (n > 0 ? 1 : -1));
                u->again = true;
            }
        }
        u->wheel = u->wheel_x = 0;
    }
    float ex = (r.w - 48) / 2 / Z, ey = (r.h - 44) / 2 / Z;
    cx = w <= r.w - 47 ? d->w / 2 : clampf(cx, ex, d->w - ex);
    cy = h <= r.h - 43 ? d->h / 2 : clampf(cy, ey, d->h - ey);
    SX = r.x + roundf((r.w / 2 - cx * Z) * sc) / sc;
    SY = r.y + roundf((r.h / 2 - cy * Z) * sc) / sc;
    u64 id = slide_id = ptr_id(u, &d);
    if (back.on && !G.mode && !E) {
        back.on = false;
        if (back.k < here()->n && texty(here()->o[back.k])) {
            bool f = O->take_focus;
            type_in(back.k, back.a, back.c);
            O->take_focus = f;
        }
    }
    if (O->take_focus && u->layer >= u->top_layer && !finding) {
        u->focus = where == ON_NOTES && notes_on ? ptr_id(u, &N) : where == ON_LIST ? ptr_id(u, &mark) : id;
        O->take_focus = false;
    }
    bool foc = text_focus(u, id);
    int hits = ui_hit(u, id, r);
    if (hits & H_PRESS) {
        u->focus = id;
        foc = true;
    }
    if (foc) where = ON_SLIDE;
    float mx = (u->mx - SX) / Z, my = (u->my - SY) / Z;
    if (hits & H_PRESS) press(u, hits, mx, my);
    if (over && u->rpressed) {
        u->focus = id;
        where = ON_SLIDE;
        foc = true;
        G.mode = DO_NONE;
        int k = under(mx, my);
        if (!(typing && E && obj_has(E, mx, my, 0))) {
            if (k < 0) pick_none();
            else {
                if (!chosen(k)) {
                    put_down();
                    npick = 0;
                    pick_add(k);
                }
                if (here()->o[k]->kind == OB_TABLE) {
                    take(k);
                    struct rpos q = rd_hit(E->t, mx - E->x, my - E->y);
                    type_in(k, q, q);
                }
            }
        }
        menu_open(u, "slide");
        u->again = true;
    }
    if (G.mode && G.mode != DO_TEXT) {
        if (hits & H_DOWN && !u->pressed) drag(u, mx, my);
        if (!u->down) {
            if (hits & H_CLICK) click(u, mx, my);
            if (G.mode == DO_BAND && G.moved) {
                struct rect b = R(MIN(G.x, mx), MIN(G.y, my), fabsf(mx - G.x), fabsf(my - G.y));
                for (int i = 0; i < here()->n; i++) {
                    struct rect q = obj_bounds(here()->o[i]);
                    if (!chosen(i) && q.x >= b.x && q.y >= b.y && q.x + q.w <= b.x + b.w && q.y + q.h <= b.y + b.h)
                        pick_add(i);
                }
            }
            G.mode = DO_NONE;
            G.moved = false;
            u->again = true;
        }
    } else if (!u->down) G.mode = DO_NONE;
    if (foc && !typing) slide_keys(u);
    if (typing && E) text_keys(u, foc);
    if (!E && npick && !G.mode && !back.on)
        for (int i = 0; i < npick; i++)
            if (texty(here()->o[pick[i]])) {
                take(pick[i]);
                break;
            }
    struct slide *s = here();
    struct {
        const void *s, *z, *e;
        u32 rev, ids, trev;
        float zoom, x, y, w, h, sc;
        struct rpos a, c;
        int dark, n, typing;
    } key_;
    memset(&key_, 0, sizeof(key_));
    key_.s = s;
    key_.z = d->dz;
    key_.e = typing ? E : NULL;
    key_.rev = s->rev;
    key_.ids = s->uid;
    key_.zoom = Z;
    key_.x = SX;
    key_.y = SY;
    key_.w = r.w;
    key_.h = r.h;
    key_.sc = sc;
    key_.dark = T.dark;
    key_.n = d->numbers ? d->cur + 1 : 0;
    if (typing && E) {
        key_.a = E->t->a;
        key_.c = E->t->c;
        key_.trev = E->t->rev;
    }
    u64 q = 1469598103934665603ull ^ T.accent;
    for (size_t i = 0; i < sizeof(key_); i++) q = (q ^ ((u8 *)&key_)[i]) * 1099511628211ull;
    for (const char *f = d->foot; *f; f++) q = (q ^ (u8)*f) * 1099511628211ull;
    struct box px = to_px(u->c, r);
    int pw = px.x1 - px.x0, ph = px.y1 - px.y0;
    if (pw < 1 || ph < 1) return;
    if (!pane || pane->w != pw || pane->h != ph) {
        image_free(pane);
        pane = image_new(pw, ph);
        pane_key = 0;
    }
    if (!pane) return;
    if (pane_key != q) {
        pane_key = q;
        struct canvas k = image_canvas(pane, sc);
        k.ox = -r.x;
        k.oy = -r.y;
        clear(&k, (T.dark ? mix(T.bg, RGB(0), 0.25f) : mix(T.bg, RGB(0x1B2436), 0.09f)) | 0xFF000000);
        shadow(&k, R(SX, SY, w, h), 1, 14, 3, 0x48000000);
        struct obj *was = NULL;
        if (typing && E && ek < s->n) {
            was = s->o[ek];
            s->o[ek] = E;
        }
        slide_draw(&k, d, s, SX, SY, Z, DW_EDIT, typing ? E : NULL);
        if (was) s->o[ek] = was;
    }
    blit(u->c, pane->px, pw, ph, pw, px.x0, px.y0, 255);
    struct box b = clip_to(u->c, r);
    if (typing && E && foc && u->state & 1 && !rd_some(E->t)) {
        double t = u->t - E->t->blink;
        if (fmod(t, 1.06) < 0.53 || headless) {
            struct rect o = R(SX + E->x * Z, SY + E->y * Z, E->w * Z, E->h * Z);
            struct tplace p = text_place(E);
            struct rect k = rd_caret(E->t);
            k = R(o.x + (p.x + k.x * p.z) * Z - 0.5f, o.y + (p.y + k.y * p.z) * Z, MAX(1.5f, Z), k.h * p.z * Z);
            color col = E->t->typing && E->t->type.col ? E->t->type.col
                : rd_look(E->t).col                    ? rd_look(E->t).col
                : E->t->ink                            ? E->t->ink
                                                       : RGB(0x14171F);
            float w_ = E->rot + (E->my ? 180 : 0);
            if (w_) {
                struct turn tt;
                struct canvas kt = turned(u->c, &tt, o, w_, false, false);
                fill(&kt, k, col);
            } else fill(u->c, k, col);
        }
        ui_wake(u, 0.53 - fmod(t, 0.53) + 0.01);
    }
    selection(u);
    if (over && !G.mode && !u->pressed) {
        int g = grip_at(u->mx, u->my);
        if (g >= 0) u->cursor = grip_cursor(g);
        else if (typing && E && obj_has(E, mx, my, 0)) {
            float x = mx, y = my, e = 5 / Z;
            obj_local(E, &x, &y);
            if (E->kind != OB_TABLE && (x < e || y < e || x > E->w - e || y > E->h - e)) u->cursor = CUR_MOVE;
        } else if (under(mx, my) >= 0) u->cursor = CUR_MOVE;
        else u->cursor = CUR_ARROW;
    }
    if (G.mode && G.moved) {
        color g = RGB(0xFF3B8D);
        if (G.mode == DO_END) {
            if (G.lx > -1e8f) ring(u->c, SX + G.lx * Z, SY + G.ly * Z, 7, 2, g);
        } else {
            if (G.lx > -1e8f) fill(u->c, R(SX + G.lx * Z - 0.5f, SY, 1, h), g);
            if (G.ly > -1e8f) fill(u->c, R(SX, SY + G.ly * Z - 0.5f, w, 1), g);
        }
        if (G.mode == DO_BAND) {
            struct rect k = R(MIN(SX + G.x * Z, u->mx), MIN(SY + G.y * Z, u->my), fabsf(u->mx - SX - G.x * Z),
                fabsf(u->my - SY - G.y * Z));
            fill(u->c, k, alpha(T.accent, 0.14f));
            round_line(u->c, k, 0, 1, T.accent);
        } else if (npick) {
            float rot;
            struct rect k = sel_box(&rot);
            if (G.mode == DO_MOVE) note_at(u, sfmt("%.1f, %.1f cm", k.x / CM, k.y / CM));
            else if (G.mode == DO_SIZE) note_at(u, sfmt("%.1f × %.1f cm", k.w / CM, k.h / CM));
            else if (G.mode == DO_TURN) note_at(u, sfmt("%.0f°", rot));
        }
    }
    u->c->clip = b;
    menus(u);
}

// ---- the slides on the left ---------------------------------------------------------------------
static struct image *thumb(struct ui *u, int i, float w, double *spent) {  // drawn when it is seen, a few per frame
    struct slide *s = d->s[i];
    int pw = MAX(1, (int)(w * u->c->s + 0.5f)), ph = MAX(1, (int)lroundf(pw * d->h / d->w));
    u32 k = s->rev * 2654435761u ^ (d->numbers ? i * 977 : 0) ^ (u32)((uintptr_t)d->dz >> 4);
    for (const char *f = d->foot; *f; f++) k = k * 31 + (u8)*f;
    k |= 1;
    bool old = !s->th || s->th->w != pw || s->th->h != ph;
    if (!old && s->th_rev == k) return s->th;
    if (*spent > 0.03 || (!old && i == d->cur && (u->down || u->t - O->changed_at < 0.25))) {
        ui_wake(u, 0.05);
        return s->th;
    }
    double t = now_s();
    if (old) {
        image_free(s->th);
        s->th = image_new(pw, ph);
        if (!s->th) return NULL;
    }
    struct canvas c = image_canvas(s->th, 1);
    clear(&c, RGB(0xFFFFFF));
    slide_draw(&c, d, s, 0, 0, MAX(pw / d->w, ph / d->h), 0, NULL);
    s->th_rev = k;
    *spent += now_s() - t;
    return s->th;
}

static void list(struct ui *u, struct rect r) {
    static int held = -1, to;
    static bool moving;
    static float hx, hy;
    fill(u->c, r, T.side);
    float w = r.w - 50, h = roundf(w * d->h / d->w), row = h + 12;
    u64 id = list_id = ptr_id(u, &mark);
    bool foc = text_focus(u, id);
    if (ui_hit(u, id, r) & H_PRESS) {
        u->focus = id;
        where = ON_LIST;
        foc = true;
    }
    if (foc) where = ON_LIST;
    if (list_show) {
        list_show = false;
        float y = 8 + d->cur * row;
        if (y - 8 < list_sc.to) list_sc.to = y - 8;
        else if (y + row > list_sc.to + r.h) list_sc.to = y + row - r.h;
        list_sc.h = MAX(list_sc.h, d->ns * row + 16);
    }
    struct rect c = scroll_begin(u, r, &list_sc);
    double spent = 0;
    int drop = CLAMP((int)floorf((u->my - c.y - 8 + 6) / row + 0.5f), 0, d->ns), kept = 0;
    for (int i = 0; i < d->ns; i++) {
        struct slide *s = d->s[i];
        struct rect k = R(c.x + 34, c.y + 8 + i * row, w, h);
        if (k.y > r.y + r.h || k.y + k.h < r.y) {
            if (s->th && ++kept > 80) {
                image_free(s->th);
                s->th = NULL;
            }
            continue;
        }
        int hit = ui_hit(u, ui_id(u, "slide", s->uid, 1), R(r.x, k.y - 4, r.w - 12, row));
        bool on = i == d->cur, m = marked(i);
        if (m) round_fill(u->c, R(r.x + 5, k.y - 5, r.w - 18, row - 1), 8, alpha(T.accent, foc ? 0.32f : 0.18f));
        else if (hit & H_HOVER) round_fill(u->c, R(r.x + 5, k.y - 5, r.w - 18, row - 1), 8, T.hover);
        text_in(u->c, R(r.x + 6, k.y, 24, 18), A_RIGHT, on ? F_BOLD : F_REG, T.fs - 1.5f, sfmt("%d", i + 1),
            on ? T.text : T.dim);
        struct image *th = thumb(u, i, w, &spent);
        if (!th) fill(u->c, k, paper_of(d, s));
        else {
            struct box q = to_px(u->c, k);
            blit(u->c, th->px, th->w, th->h, th->w, q.x0, q.y0, s->hidden ? 90 : 255);
        }
        round_line(u->c, inset(k, on ? -2 : -0.5f), on ? 3 : 1, on ? 2 : 1,
            on ? T.accent
                : T.dark ? 0x38FFFFFF
                         : 0x28101828);
        if (s->hidden) icon(u->c, "eye-off", R(r.x + 14, k.y + 20, 15, 15), T.dim);
        else if (s->trans) icon(u->c, "play", R(r.x + 15, k.y + 21, 12, 12), T.faint);
        if (hit & H_PRESS) {
            u->focus = id;
            where = ON_LIST;
            if (u->mods & M_SHIFT) {
                int a = d->cur, step = i < a ? -1 : 1;
                nmark = 0;
                for (int j = a; j != i; j += step) mark_add(j + step);
                put_down();
            } else if (u->mods & M_CTRL) {
                u32 uid = s->uid;
                if (i == d->cur && nmark) {
                    for (int j = 0; j < d->ns; j++)
                        if (j != i && marked(j)) {
                            int n = 0;
                            for (int q = 0; q < nmark; q++)
                                if (mark[q] != uid && mark[q] != d->s[j]->uid) mark[n++] = mark[q];
                            pick_none();
                            d->cur = j;
                            nmark = n;
                            break;
                        }
                } else if (m) {
                    int n = 0;
                    for (int q = 0; q < nmark; q++)
                        if (mark[q] != uid) mark[n++] = mark[q];
                    nmark = n;
                } else {
                    u32 was = here()->uid;
                    pick_none();
                    d->cur = i;
                    int n = 0;
                    for (int q = 0; q < nmark; q++)
                        if (mark[q] != uid) mark[n++] = mark[q];
                    nmark = n;
                    mark = realloc(mark, (nmark + 1) * sizeof(*mark));
                    mark[nmark++] = was;
                }
            } else if (!m) go_to(i);
            held = i;
            hx = u->mx;
            hy = u->my;
            moving = false;
            u->again = true;
        }
        if (u->rpressed && hit & H_HOVER) {
            u->focus = id;
            where = ON_LIST;
            if (!m) go_to(i);
            menu_open(u, "list");
            u->again = true;
        }
    }
    if (held >= 0 && !u->down) {
        if (moving && to >= 0) {
            int n, *v = all_marked(&n), at = to;
            u32 cur = here()->uid;
            bool same = true;
            for (int i = 0; i < n; i++)
                if (v[i] != v[0] + i) same = false;
            if (!same || to < v[0] || to > v[0] + n) {
                change(0);
                back.on = false;
                struct slide **a = malloc(d->ns * sizeof(*a));
                int k = 0;
                for (int i = 0; i <= d->ns; i++) {
                    if (i == at)
                        for (int j = 0; j < n; j++) a[k++] = d->s[v[j]];
                    if (i < d->ns && !marked(i)) a[k++] = d->s[i];
                }
                memcpy(d->s, a, d->ns * sizeof(*a));
                free(a);
                for (int i = 0; i < d->ns; i++)
                    if (d->s[i]->uid == cur) d->cur = i;
                list_show = true;
            }
            free(v);
        } else if (held < d->ns && nmark && !(u->mods & (M_CTRL | M_SHIFT)) && !moving) go_to(held);
        held = -1;
        moving = false;
        u->again = true;
    }
    if (held >= 0 && u->down && !moving && hypotf(u->mx - hx, u->my - hy) > 6) moving = true;
    if (moving) {
        to = drop;
        u->cursor = CUR_MOVE;
        round_fill(u->c, R(r.x + 10, c.y + 8 + to * row - 7.5f, r.w - 28, 3), 1.5f, T.accent);
        if (u->my < r.y + 24) {
            list_sc.to -= 10;
            ui_wake(u, 0.02);
        }
        if (u->my > r.y + r.h - 24) {
            list_sc.to += 10;
            ui_wake(u, 0.02);
        }
    }
    scroll_end(u, r, &list_sc, d->ns * row + 16);
    static char it[400];
    snprintf(it, sizeof(it),
        "plus:New slide\tCtrl+M|layers:Duplicate\tCtrl+D|-|cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|trash:Delete\tDel|-|%s|play:Show from here\tShift+F5",
        here()->hidden ? "eye:Show it in the slide show" : "eye-off:Leave it out of the slide show");
    static const int A[] = { X_SLIDE, X_DUP, 0, X_CUT, X_COPY, X_PASTE, X_DEL, 0, X_HIDE, X_SHOW_HERE };
    int m = menu(u, "list", it);
    if (m >= 0) {
        where = ON_LIST;
        do_it(u, A[m]);
    }
    if (foc && u->key && !u->key_used) {
        bool sh = u->mods & M_SHIFT;
        int go = 0;
        if (key(u, 0, KEY_UP) || key(u, 0, KEY_LEFT)) go = -1;
        else if (key(u, 0, KEY_DOWN) || key(u, 0, KEY_RIGHT)) go = 1;
        else if (key(u, 0, KEY_HOME)) go = -d->ns;
        else if (key(u, 0, KEY_END)) go = d->ns;
        if (go) go_to(d->cur + go);
        else if (key(u, 0, KEY_DELETE) || key(u, 0, KEY_BACKSPACE)) delete_slides();
        else if (key(u, 0, KEY_ENTER)) {
            new_slide(-1);
        } else if (sh && (u->key == KEY_UP || u->key == KEY_DOWN)) {
            int i = d->cur + (u->key == KEY_UP ? -1 : 1);
            if (i >= 0 && i < d->ns) {
                u32 was = here()->uid;
                pick_none();
                d->cur = i;
                mark = realloc(mark, (nmark + 1) * sizeof(*mark));
                mark[nmark++] = was;
                list_show = true;
            }
            u->key_used = u->again = true;
        }
    }
}

// ---- the toolbar --------------------------------------------------------------------------------
static const char *LAYOUTS(void) {
    static char it[1800];
    int n = 0;
    *it = 0;
    for (int i = 0; i < d->dz->nl && n < (int)sizeof(it) - 60; i++) {
        char t[48];
        snprintf(t, sizeof(t), "%s", d->dz->l[i].name);
        for (char *q = t; *q; q++)
            if (*q == '|' || *q == ':') *q = ' ';
        n += snprintf(it + n, sizeof(it) - n, "%slayout:%s", i ? "|" : "", t);
    }
    return it;
}

static void set_fill(color c, bool second, u64 tag) {
    change(tag);
    EACH(o) {
        if (o->kind != OB_BOX) continue;
        color was = o->fill;
        if (second) {
            o->fill2 = c;
            if (c && !o->gdir) o->gdir = 90;
        } else {
            o->fill = c;
            if (!c) o->fill2 = 0;
            if (o->t) {
                bool own = was && o->t->ink == on_color(was);
                if (c && (own || o->t->ink == ink_of(d, here()))) {
                    o->t->ink = on_color(c);
                    o->t->stale = true;
                } else if (!c && own) {
                    o->t->ink = ink_of(d, here());
                    o->t->stale = true;
                }
            }
        }
    }
}

// the tools change E; with several objects the others get the same change
static void text_tools(struct ui *u, struct ribbon *rb) {
    struct rdoc *t = E->t;
    struct cattr a = rd_look(t);
    struct rpos f = t->a.p < t->c.p ? t->a : t->c;
    struct pattr p = t->p[f.p]->a;
    char font[48];
    snprintf(font, sizeof(font), "%s", t->font[a.font]);
    bool used = rb_font(rb, t);
    used |= rb_para(rb, t, false);
    if (!used) return;
    bool many = !typing;
    struct cattr n = rd_look(t);
    struct pattr q = t->p[MIN(f.p, t->np - 1)]->a;
    int k0 = ek;
    const char *fn = t->font[n.font];
    char nf[48];
    snprintf(nf, sizeof(nf), "%s", fn);
    texted(u);
    if (typing) {
        O->take_focus = true;
        return;
    }
    if (many && E) {
        put_down();
        EACH(o) {
            if (pick[i_] == k0 || !texty(o) || !o->t || obj_empty(o)) continue;
            struct rdoc *v = o->t;
            rd_select(v, (struct rpos){ 0, 0 }, (struct rpos){ v->np - 1, v->p[v->np - 1]->n });
            for (int bit = 1; bit <= C_SUB; bit <<= 1)
                if ((n.fl ^ a.fl) & bit) rd_chars(v, bit, n);
            if (n.size != a.size) rd_chars(v, RC_SIZE, n);
            if (n.col != a.col) rd_chars(v, RC_COLOR, n);
            if (n.hi != a.hi) rd_chars(v, RC_HI, n);
            if (strcmp(font, nf)) {
                struct cattr m = n;
                m.font = rd_font(v, nf);
                rd_chars(v, RC_FONT, m);
            }
            int w = (q.align != p.align ? RP_ALIGN : 0) | (q.list != p.list ? RP_LIST : 0) |
                (q.line != p.line ? RP_LINE : 0) | (q.after != p.after ? RP_AFTER : 0);
            if (w) rd_paras(v, w, q);
            if (q.left != p.left) rd_paras(v, RP_INDENT, (struct pattr){ .left = q.left - p.left });
            rd_ready(v);
            grow(o);
        }
    }
}

// one design as a small picture; NAME gets what it is called
static struct image *design_shot(int i, float w, float h, char name[40]) {
    struct deck *q = deck_new(i);
    snprintf(name, 40, "%s", q->dz->name);
    struct obj *o = own_obj(q, 0, 0);
    rd_insert(o->t, name, -1);
    rd_ready(o->t);
    struct image *m = image_new(w, h);
    if (m) {
        struct canvas cv = image_canvas(m, 1);
        clear(&cv, RGB(0xFFFFFF));
        slide_draw(&cv, q, q->s[0], 0, 0, MAX(w / q->w, h / q->h), 0, NULL);
    }
    deck_free(q);
    return m;
}

static void shot_of(struct ui *u, struct rect k, struct image *m, bool on, int hit);

static void insert_menus(struct ui *u) {
    int m = menu(u, "lines",
        "line:Line|arrow-right:Arrow|Double arrow|elbow:Elbow|Elbow with an arrow|curve:Curve|Curve with an arrow");
    if (m >= 0) {
        static const u8 K[][3] = { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 1, 0, 0 }, { 1, 0, 1 }, { 2, 0, 0 },
            { 2, 0, 1 } };
        struct obj *o = obj_new(OB_LINE);
        o->shape = K[m][0];
        o->head = K[m][1];
        o->tail = K[m][2];
        float y = d->h / 2, h = K[m][0] ? 50 : 0;
        line_set(o, (float[]){ d->w / 2 - 110, y - h, d->w / 2 + 110, y + h });
        o->line = d->dz->ac[0];
        o->lw = 2.5f;
        apart(o);
        add(o);
    }
    m = menu(u, "charts",
        "chart:Columns|chart-bar:Bars|chart-line:Lines|chart-area:Areas|chart-pie:Pie|chart-donut:Ring|chart-points:Points");
    if (m >= 0) {
        struct obj *o = obj_new(OB_CHART);
        o->w = d->w * 0.6f;
        o->h = d->h * 0.6f;
        o->x = (d->w - o->w) / 2;
        o->y = d->h * 0.26f;
        obj_chart(d, o, m);
        if (m == CH_PIE || m == CH_DONUT) {
            o->ch->data.c1 = 1;
            o->ch->labels = true;
        }
        settle(o);
        data_open = true;
    }
}

static void put_in(struct ribbon *rb, bool all) {  // what can stand on a slide
    struct ui *u = rb->u;
    if (rb_big(rb, "text", "Text", "A box to write in", 0)) do_it(u, X_TEXT);
    float x = rb->x;
    if (rb_big(rb, "shapes", "Shape", "Rectangles, circles, arrows, stars …", shapes_open ? B_ON : 0)) {
        shapes_open = true;
        shapes_at = R(x + 4, rb->in.y, 48, 62);
        u->again = true;
    }
    if (rb_big(rb, "image", "Picture", "From a file", 0)) do_it(u, X_PIC);
    if (!all) return;
    if (rb_big(rb, "line", "Line", "Lines, arrows and curves", 0)) menu_open(u, "lines");
    x = rb->x;
    if (rb_big(rb, "table", "Table", "Rows and columns", grid_open ? B_ON : 0)) {
        grid_open = true;
        grid_at = R(x + 4, rb->in.y, 48, 62);
        u->again = true;
    }
    if (rb_big(rb, "chart", "Chart", "Columns, lines, pies …", 0)) menu_open(u, "charts");
}

// the colours of the chosen objects and how they lie
static void format_group(struct ribbon *rb) {
    struct ui *u = rb->u;
    color c;
    bool box = false, lined = false;
    const struct obj *f = NULL, *l = NULL;
    SEEN(o) {
        if (o->kind == OB_BOX) {
            box = true;
            if (!f) f = o;
        }
        if (o->kind != OB_TABLE && o->kind != OB_CHART) {
            lined = true;
            if (!l) l = o;
        }
    }
    if (E && f && ek == pick[0]) f = E;
    bool cell = E && typing && E->kind == OB_TABLE;
    if (box || lined || cell) {
        struct rect q = rb_space(rb, 66), r1 = cut_top(&q, 29), r2 = q;
        if (box && color_tool(u, &r1, "bucket", "Fill", "fill", f->fill, "No fill", &c)) {
            set_fill(c, false, 0);
            O->take_focus = true;
        }
        if (lined &&
            color_tool(u, &r1, "edit", l->kind == OB_LINE ? "Colour of the line" : "Outline", "outline", l->line,
                l->kind == OB_LINE ? NULL : "No line", &c)) {
            change(0);
            EACH(o) if (o->kind != OB_TABLE && o->kind != OB_CHART) {
                o->line = c;
                if (c && o->lw <= 0) o->lw = 1.5f;
            }
            O->take_focus = true;
        }
        if (cell && color_tool(u, &r2, "table", "Colour of the cell", "cell", E->t->p[E->t->c.p]->a.shade, "None", &c))
            table_do(u, RT_SHADE, c);
        rb_name(rb, "Colours");
    }
    int m = rb_lines(rb, 112, "arrow-up:To the front|arrow-down:To the back|trash:Delete");
    if (m >= 0) do_it(u, (int[]){ X_FRONT, X_BACK, X_DEL }[m]), O->take_focus = true;
    if (rb_big(rb, "layers", "Arrange", "Order, align, group, mirror", 0)) menu_open(u, "arrange");
    static char it[700];
    bool grp = false;
    SEEN(o) grp |= o->grp != 0;
    int n;
    struct unit *v = units(&n);
    free(v);
    snprintf(it, sizeof(it),
        "arrow-up:Bring to front\tCtrl+Shift+]|Forward\tCtrl+]|Backward\tCtrl+[|arrow-down:Send to back\tCtrl+Shift+[|-|align-left:Align left|align-center:Align in the middle|align-right:Align right|align-top:Align at the top|align-middle:Align half way up|align-bottom:Align at the bottom|%sSame gaps across|%sSame gaps down|-|%sGroup\tCtrl+G|%sUngroup\tCtrl+Shift+G|-|flip:Mirror left and right|Mirror top and bottom|rotate:Turn by 90°",
        n > 2 ? "" : "!", n > 2 ? "" : "!", npick > 1 ? "" : "!", grp ? "" : "!");
    static const int A[] = { X_FRONT, X_FORWARD, X_BACKWARD, X_BACK, 0, X_AL_L, X_AL_C, X_AL_R, X_AL_T, X_AL_M, X_AL_B,
        X_SPREAD_X, X_SPREAD_Y, 0, X_GROUP, X_UNGROUP, 0, X_FLIP_X, X_FLIP_Y, X_TURN };
    m = menu(u, "arrange", it);
    if (m >= 0) {
        do_it(u, A[m]);
        O->take_focus = true;
    }
    rb_name(rb, "Arrange");
}

static void ribbon(struct ui *u, struct rect *r) {
    enum { HOME, INSERT, DESIGN, CHANGE, SHOW, VIEW };
    static int at;
    struct ribbon rb;
    insert_menus(u);
    int m = menu(u, "layouts", LAYOUTS());
    if (m >= 0) {
        new_slide(m);
        O->take_focus = true;
        where = ON_SLIDE;
    }
    if (!rb_begin(&rb, u, r, "Home|Insert|Design|Changes|Show|View", &at)) return;
    switch (at) {
    case HOME:
        if (rb_big(&rb, "paste", "Paste", "Paste (Ctrl+V)", 0)) do_it(u, X_PASTE);
        m = rb_lines(&rb, 92, "cut:Cut|copy:Copy|copy:Duplicate");
        if (m >= 0) do_it(u, (int[]){ X_CUT, X_COPY, X_DUP }[m]);
        rb_name(&rb, "Clipboard");
        if (rb_big(&rb, "plus", "New slide", "Ctrl+M", 0)) do_it(u, X_SLIDE);
        m = rb_lines(&rb, 116,
            here()->hidden ? "layout:With layout…|eye-off:*Leave it out|trash:Delete slide"
                           : "layout:With layout…|eye-off:Leave it out|trash:Delete slide");
        if (m == 0) menu_open(u, "layouts");
        else if (m == 1) do_it(u, X_HIDE);
        else if (m == 2) {
            where = ON_LIST;
            do_it(u, X_DEL);
        }
        rb_name(&rb, "Slides");
        if (E && !G.mode) text_tools(u, &rb);
        if (npick) format_group(&rb);
        put_in(&rb, false);
        rb_name(&rb, "Insert");
        m = rb_lines(&rb, 104, finding ? "search:*Find|check:Select all" : "search:Find|check:Select all");
        if (m == 0 && finding) finding = false, O->take_focus = true;
        else if (m == 0) do_it(u, X_FIND);
        else if (m == 1) do_it(u, X_ALL);
        rb_name(&rb, "Edit");
        break;
    case INSERT:
        if (rb_big(&rb, "plus", "New slide", "Ctrl+M", 0)) do_it(u, X_SLIDE);
        if (rb_big(&rb, "layout", "With\nlayout", "Title, two columns, picture …", 0)) menu_open(u, "layouts");
        rb_name(&rb, "Slides");
        put_in(&rb, true);
        rb_name(&rb, "On the slide");
        if (rb_big(&rb, "link", "Link", "To a web page or another slide (Ctrl+K)", npick || typing ? 0 : B_OFF))
            do_it(u, X_LINK);
        rb_name(&rb, "Links");
        if (rb_big(&rb, "note", "Notes", "What you want to say; only you see it", notes_on ? B_ON : 0))
            do_it(u, X_NOTES);
        rb_name(&rb, "For you");
        break;
    case DESIGN: {
        static struct image *dm[16];
        static char names[16][40];
        static float was;
        float w = 96, h = 54, sc = u->c->s;
        if (was != sc) {
            was = sc;
            for (int i = 0; i < 16; i++) {
                image_free(dm[i]);
                dm[i] = NULL;
            }
        }
        for (int i = 0; i < ndesigns() && i < 16; i++) {
            struct rect q = rb_space(&rb, w + 6), k = R(q.x + 3, q.y + 1, w, h);
            if (!dm[i]) dm[i] = design_shot(i, w * sc, h * sc, names[i]);
            NOTE("button\t%s", names[i]);
            int hit = ui_hit(u, ui_id(u, "rb_design", i, 0), k);
            shot_of(u, k, dm[i], !strcmp(names[i], d->dz->name), hit);
            tooltip(u, k, names[i]);
            if (hit & H_CLICK) {
                change(0);
                deck_design(d, design_new(i, d->w, d->h));
                u->again = true;
                seen_n = -1;
            }
        }
        rb_name(&rb, "Designs");
        if (rb_big(&rb, "bucket", "Background", "Colours, gradients, pictures, layouts, form of the slides",
                panel && !tab ? B_ON : 0)) {
            panel = !(panel && !tab);
            tab = 0;
        }
        rb_name(&rb, "More");
        break;
    }
    case CHANGE: {
        struct slide *s = here();
        static const char *const I[] = { "minus", "sun", "arrow-left", "columns", "zoom-in" };
        int to = -1;
        for (int i = 0; i < NTR; i++)
            if (rb_big(&rb, I[i], i ? TRANS[i] : "At once", "How this slide appears", s->trans == i ? B_ON : 0)) to = i;
        rb_name(&rb, "How the slide appears");
        static const float SEC[] = { 0.3f, 0.6f, 1, 2 }, STAY[] = { 0, 3, 5, 10, 30 };
        float sec = -1, stay = -1;
        static char a[160], b[200];
        snprintf(a, sizeof(a), "clock:%sQuick|clock:%sNormal|clock:%sSlow",
            s->trans && s->tsec < 0.45f ? "*"
                : s->trans              ? ""
                                        : "!",
            s->trans && s->tsec >= 0.45f && s->tsec < 0.9f ? "*"
                : s->trans                                 ? ""
                                                           : "!",
            s->trans && s->tsec >= 0.9f ? "*"
                : s->trans              ? ""
                                        : "!");
        m = rb_lines(&rb, 88, a);
        if (m >= 0) sec = SEC[m];
        rb_name(&rb, "Speed");
        if (rb_big(&rb, "timer", s->stay > 0 ? sfmt("After\n%.4g s", s->stay) : "With a\nclick",
                "When the next slide comes", 0))
            menu_open(u, "stay");
        int n = snprintf(b, sizeof(b), "%sWith a click", s->stay > 0 ? "" : "*");
        for (int i = 1; i < 5; i++)
            n += snprintf(
                b + n, sizeof(b) - n, "|%sAfter %.0f seconds", fabsf(s->stay - STAY[i]) < 0.05f ? "*" : "", STAY[i]);
        m = menu(u, "stay", b);
        if (m >= 0) stay = STAY[m];
        bool all = rb_big(&rb, "copy", "Same for\nall slides", "All slides appear like this one", 0);
        rb_name(&rb, "Next slide");
        if (to >= 0 || sec >= 0 || stay >= 0 || all) {
            u8 tr = to >= 0 ? to : s->trans;
            float se = sec >= 0 ? sec : s->tsec, st = stay >= 0 ? stay : s->stay;
            change(0);
            int k, *v = all_marked(&k);
            for (int i = 0; i < (all ? d->ns : k); i++) {
                struct slide *q = own_slide(d, all ? i : v[i]);
                q->trans = tr;
                q->tsec = se;
                q->stay = st;
            }
            free(v);
            if (all) say("All slides appear like this one", false);
            u->again = true;
        }
        break;
    }
    case SHOW:
        if (rb_big(&rb, "play", "From the\nbeginning", "F5", 0)) do_it(u, X_SHOW);
        if (rb_big(&rb, "play", "From this\nslide", "Shift+F5", 0)) do_it(u, X_SHOW_HERE);
        rb_name(&rb, "Start");
        if (rb_big(&rb, "eye-off", "Leave it\nout", "This slide is not shown", here()->hidden ? B_ON : 0))
            do_it(u, X_HIDE);
        if (rb_big(&rb, "note", "Notes", "What you want to say", notes_on ? B_ON : 0)) do_it(u, X_NOTES);
        rb_name(&rb, "Prepare");
        if (rb_big(&rb, "download", "PDF", "Ctrl+P", 0)) do_it(u, X_PDF);
        if (rb_big(&rb, "image", "Slide as\na picture", "PNG file", 0)) do_it(u, X_PNG);
        rb_name(&rb, "Export");
        break;
    case VIEW:
        if (rb_big(&rb, "sliders", "Details", "The panel at the right", panel ? B_ON : 0)) do_it(u, X_PANEL);
        if (rb_big(&rb, "note", "Notes", "Below the slide", notes_on ? B_ON : 0)) do_it(u, X_NOTES);
        if (rb_big(&rb, "fullscreen", "Full\nscreen", "F11", u->state & 4 ? B_ON : 0)) do_it(u, X_FULL);
        rb_name(&rb, "Window");
        break;
    }
    rb_end(&rb);
}

static void find_bar(struct ui *u, struct rect *r) {
    int w;
    if (!find_fields(u, r, find, sizeof(find), repl, sizeof(repl), &cased, matches, &w)) {
        finding = false;
        return;
    }
    if (w == FIND_TYPED || w == FIND_CASE) search(0);
    if (w == FIND_NEXT || w == FIND_PREV) search(w == FIND_NEXT ? 1 : -1);
    if (w == FIND_ONE) {
        if (E && typing && rd_some(E->t) && matches) {
            rd_replace(E->t, repl);
            texted(u);
            match_at_--;
        }
        search(1);
    }
    if (w == FIND_ALL) replace_all();
}

// ---- the panel on the right ---------------------------------------------------------------------
static void named(struct ui *u, struct rect *c, const char *t) {
    text_in(u->c, cut_top(c, 22), A_LEFT, F_BOLD, T.fs - 1, t, T.dim);
}

// a field that shows v as long as nobody types there
static bool number(struct ui *u, struct rect r, const char *name, char *b, float v, float *out) {
    text_in(u->c, cut_left(&r, 20), A_LEFT, F_REG, T.fs - 1, name, T.dim);
    if (u->focus != ptr_id(u, b)) {
        snprintf(b, 16, "%.2f", v);
        char *q = b + strlen(b) - 1;
        while (*q == '0') *q-- = 0;
        if (*q == '.') *q = 0;
        if (!strcmp(b, "-0")) strcpy(b, "0");
    }
    if (textbox(u, r, b, 16, "", E_NUMBER) != 1) return false;
    char t[16], *e;
    snprintf(t, sizeof(t), "%s", b);
    for (char *q = t; *q; q++)
        if (*q == ',') *q = '.';
    float n = strtof(t, &e);
    if (e == t || !isfinite(n)) return false;
    *out = clampf(n, -10000, 10000);
    return true;
}

static bool two(struct ui *u, struct rect *c, const char *na, char *ba, float *a, const char *nb, char *bb, float *b) {
    struct rect l = cut_top(c, 32), k = cut_left(&l, (l.w - 12) / 2);
    cut_left(&l, 12);
    bool r = number(u, k, na, ba, *a, a);
    r |= nb && number(u, l, nb, bb, *b, b);
    cut_top(c, 6);
    return r;
}

static void shot_of(struct ui *u, struct rect k, struct image *m, bool on, int hit) {
    if (m) {
        struct box q = to_px(u->c, k);
        blit(u->c, m->px, m->w, m->h, m->w, q.x0, q.y0, 255);
    }
    round_line(u->c,
        inset(k,
            on ? -2.5f
                : hit & H_HOVER ? -1.5f
                                : -0.5f),
        on ? 4 : 2, on ? 2 : 1,
        on ? T.accent
            : hit & H_HOVER ? alpha(T.accent, 0.6f)
                            : T.line);
}

static bool tab_design(struct ui *u, struct rect *c) {
    static struct image *dm[16], *lm[64];
    static const struct design *of_z;
    static float dw_, lw_;
    named(u, c, "Design");
    float g = 8, w = floorf((c->w - g) / 2), h = floorf(w * 0.5625f), sc = u->c->s;
    if (dw_ != w * sc) {
        dw_ = w * sc;
        for (int i = 0; i < 16; i++) {
            image_free(dm[i]);
            dm[i] = NULL;
        }
    }
    static char names[16][40];
    for (int i = 0; i < ndesigns(); i++) {
        struct rect k = R(c->x + i % 2 * (w + g), c->y + i / 2 * (h + g) + 2, w, h);
        if (!dm[i]) { dm[i] = design_shot(i, w * sc, h * sc, names[i]); }
        int hit = ui_hit(u, ui_id(u, "design", i, 0), k);
        shot_of(u, k, dm[i], !strcmp(names[i], d->dz->name), hit);
        tooltip(u, k, names[i]);
        if (hit & H_CLICK) {
            change(0);
            deck_design(d, design_new(i, d->w, d->h));
            u->again = true;
            seen_n = -1;
        }
    }
    cut_top(c, (ndesigns() + 1) / 2 * (h + g) + 8);
    named(u, c, "Layout of this slide");
    int nl = MIN(d->dz->nl, 64);
    w = floorf((c->w - 2 * g) / 3);
    h = floorf(w * d->h / d->w);
    if (of_z != d->dz || lw_ != w * sc) {
        of_z = d->dz;
        lw_ = w * sc;
        for (int i = 0; i < 64; i++) {
            image_free(lm[i]);
            lm[i] = NULL;
        }
    }
    for (int i = 0; i < nl; i++) {
        struct rect k = R(c->x + i % 3 * (w + g), c->y + i / 3 * (h + g) + 2, w, h);
        if (k.y > u->h || k.y + k.h < 0) continue;
        if (!lm[i]) {
            struct slide *s = slide_new(d, i);
            lm[i] = image_new(w * sc, h * sc);
            if (lm[i]) {
                struct canvas cv = image_canvas(lm[i], 1);
                clear(&cv, RGB(0xFFFFFF));
                slide_draw(&cv, d, s, 0, 0, MAX(w * sc / d->w, h * sc / d->h), DW_EDIT, NULL);
            }
            slide_free(s);
        }
        int hit = ui_hit(u, ui_id(u, "layout", i, 0), k);
        shot_of(u, k, lm[i], here()->lay == i, hit);
        tooltip(u, k, d->dz->l[i].name);
        if (hit & H_CLICK) {
            change(0);
            back.on = false;
            int n, *v = all_marked(&n);
            for (int j = 0; j < n; j++) slide_layout(d, v[j], i);
            free(v);
            npick = 0;
            seen_n = -1;
            u->again = true;
        }
    }
    cut_top(c, (nl + 2) / 3 * (h + g) + 8);
    named(u, c, "Background of this slide");
    struct bground q = bg_of(d, here());
    color col;
    struct rect l = cut_top(c, 32), row = l;
    if (color_tool(u, &row, "bucket", "Colour", "back1", q.pic ? 0 : q.a, NULL, &col))
        set_back((struct bground){ .a = col, .b = q.pic ? 0 : q.b, .dir = q.dir }, 0);
    if (!q.pic && color_tool(u, &row, "bucket", "Second colour, for a gradient", "back2", q.b, "One colour", &col))
        set_back((struct bground){ .a = q.a, .b = col, .dir = q.dir ? q.dir : 90 }, 0);
    cut_left(&row, 6);
    if (q.b && !q.pic) {
        static int dir;
        dir = ((int)lroundf(q.dir / 45) % 8 + 8) % 8;
        if (dropdown(u, center(cut_left(&row, 60), 56, 30), "→|↘|↓|↙|←|↖|↑|↗", &dir))
            set_back((struct bground){ .a = q.a, .b = q.b, .dir = dir * 45 }, 0);
        cut_left(&row, 4);
    }
    if (button(u, center(row, row.w, 30), row.w > 90 ? "image|Picture…" : "image|", 0))
        of_pick(PICK_BACK, "Picture behind the slide", "png jpg jpeg jfif gif bmp webp tif tiff ico svg wmf emf");
    cut_top(c, 6);
    l = cut_top(c, 30);
    row = cut_left(&l, (l.w - 8) / 2);
    cut_left(&l, 8);
    if (button(u, row, "For all slides", B_SMALL)) {
        struct bground a = q;
        if (a.pic) a.pic->ref++;
        change(0);
        for (int i = 0; i < d->ns; i++) {
            struct slide *s = own_slide(d, i);
            pict_free(s->bg.pic);
            s->bg = a;
            if (a.pic) a.pic->ref++;
            s->own_bg = true;
        }
        pict_free(a.pic);
        u->again = true;
    }
    if (button(u, l, "Like the layout", here()->own_bg ? B_SMALL : B_SMALL | B_OFF)) {
        change(0);
        int n, *v = all_marked(&n);
        for (int i = 0; i < n; i++) {
            struct slide *s = own_slide(d, v[i]);
            pict_free(s->bg.pic);
            s->bg = (struct bground){ 0 };
            s->own_bg = false;
        }
        free(v);
        u->again = true;
    }
    cut_top(c, 14);
    named(u, c, "On every slide");
    int nums = d->numbers;
    if (checkbox(u, cut_top(c, 28), "Slide numbers", &nums)) {
        change(0);
        d->numbers = nums;
        u->again = true;
    }
    cut_top(c, 4);
    static char foot[120];
    if (u->focus != ptr_id(u, foot)) snprintf(foot, sizeof(foot), "%s", d->foot);
    if (textbox(u, cut_top(c, 32), foot, sizeof(foot), "Text at the bottom", 0) == 1) {
        change((u64)(uintptr_t)foot);
        snprintf(d->foot, sizeof(d->foot), "%s", foot);
        d->rev++;
        u->again = true;
    }
    cut_top(c, 14);
    named(u, c, "Form of the slides");
    static int form;
    float a = d->w / d->h;
    int now_ = fabsf(a - 16 / 9.0f) < 0.01f ? 0
        : fabsf(a - 4 / 3.0f) < 0.01f       ? 1
        : fabsf(a - 1.6f) < 0.01f           ? 2
        : fabsf(a - 1) < 0.01f              ? 3
                                            : 4;
    form = now_;
    if (dropdown(u, cut_top(c, 32),
            now_ == 4 ? "Wide, 16 : 9|Classic, 4 : 3|16 : 10|Square|Special"
                      : "Wide, 16 : 9|Classic, 4 : 3|16 : 10|Square",
            &form) &&
        form < 4) {
        static const float W[] = { 960, 720, 864, 540 };
        change(0);
        deck_resize(d, W[form], 540);
        cx = d->w / 2;
        cy = d->h / 2;
        seen_n = -1;
        u->again = true;
    }
    return false;
}

#define TAG(x) ((u64)(uintptr_t)&(x))
static bool shape_change;
static const char *const KIND_ICON[] = { "chart", "chart-bar", "chart-line", "chart-area", "chart-pie", "chart-donut",
    "chart-points" };

static bool tab_chart(struct ui *u, struct rect *c, const struct obj *o) {
    struct chart n = *o->ch;
    bool ch = false;
    u64 tag = 0;
    float w = c->w / NCHART;
    named(u, c, "Chart");
    struct rect l = cut_top(c, 36);
    for (int i = 0; i < NCHART; i++) {
        static const char *const N_[] = { "Columns", "Bars", "Lines", "Areas", "Pie", "Ring", "Points" };
        if (icon_button(u, center(cut_left(&l, w), 30, 30), KIND_ICON[i], N_[i], n.kind == i ? B_ON : 0)) {
            n.kind = i;
            ch = true;
        }
    }
    cut_top(c, 4);
    if (button(u, cut_top(c, 32), "table|Change the data…", 0)) {
        data_open = true;
        u->again = true;
    }
    cut_top(c, 10);
    static char t[120], x[80], y[80];
    if (u->focus != ptr_id(u, t)) snprintf(t, sizeof(t), "%s", n.title);
    if (textbox(u, cut_top(c, 32), t, sizeof(t), "Title of the chart", 0) == 1) {
        snprintf(n.title, sizeof(n.title), "%s", t);
        ch = true;
        tag = TAG(t);
    }
    cut_top(c, 6);
    int v;
    bool round_ = n.kind == CH_PIE || n.kind == CH_DONUT;
#define CHECK(field, text)                       \
    v = n.field;                                 \
    if (checkbox(u, cut_top(c, 27), text, &v)) { \
        n.field = v;                             \
        ch = true;                               \
    }
    CHECK(legend, "Names of the colours")
    CHECK(labels, round_ ? "Shares" : "Values") if (n.kind <= CH_BAR || n.kind == CH_AREA) {
        CHECK(stacked, "On top of each other")
    }
    if (n.kind == CH_LINE) { CHECK(smooth, "Round lines") }
    if (!round_) {
        cut_top(c, 4);
        if (u->focus != ptr_id(u, x)) snprintf(x, sizeof(x), "%s", n.xt);
        if (textbox(u, cut_top(c, 32), x, sizeof(x), "Text below", 0) == 1) {
            snprintf(n.xt, sizeof(n.xt), "%s", x);
            ch = true;
            tag = TAG(x);
        }
        cut_top(c, 6);
        if (u->focus != ptr_id(u, y)) snprintf(y, sizeof(y), "%s", n.yt);
        if (textbox(u, cut_top(c, 32), y, sizeof(y), "Text at the side", 0) == 1) {
            snprintf(n.yt, sizeof(n.yt), "%s", y);
            ch = true;
            tag = TAG(y);
        }
    }
    cut_top(c, 12);
    if (!ch) return false;
    change(tag);
    EACH(q) if (q->ch) {
        if (npick > 1) q->ch->kind = n.kind;
        else *q->ch = n;
    }
    u->again = true;
    return true;
}

static const char *link_name(const char *l) {
    if (!*l) return "None";
    if (*l != '#') return l;
    if (!strcmp(l, "#next")) return "The next slide";
    if (!strcmp(l, "#prev")) return "The slide before";
    if (!strcmp(l, "#first")) return "The first slide";
    if (!strcmp(l, "#last")) return "The last slide";
    u32 id = strtoul(l + 1, NULL, 10);
    for (int i = 0; i < d->ns; i++)
        if (d->s[i]->uid == id) {
            char t[80];
            slide_title(d, i, t, sizeof(t));
            return sfmt("%d: %s", i + 1, t);
        }
    return "A slide that is gone";
}

// true: something has changed, the rest of the frame is left out
static bool tab_object(struct ui *u, struct rect *c) {
    if (!npick) {
        text_wrap(u->c, R(c->x, c->y + 6, c->w, 200), 0, F_REG, T.fs,
            "A click chooses an object on the slide, another click changes its text.\n\nWith Shift you choose several, with Ctrl you drag a copy.",
            T.dim);
        cut_top(c, 130);
        return false;
    }
    static char b[12][16];
    const struct obj *o = E && ek == pick[0] ? E : here()->o[pick[0]];
    struct rect q = npick == 1 ? R(o->x, o->y, o->w, o->h) : around();
    float v[4] = { q.x / CM, q.y / CM, q.w / CM, q.h / CM };
    bool line_ = o->kind == OB_LINE, pic = o->kind == OB_PIC && o->pic, box = o->kind == OB_BOX;
    color col;
    struct rect l, r;
#define DONE             \
    {                    \
        u->again = true; \
        return true;     \
    }
    named(u, c, "Place and size, cm");
    if (two(u, c, "x", b[0], &v[0], "y", b[1], &v[1])) {
        change(TAG(b[0]));
        EACH(p) {
            p->x += v[0] * CM - q.x;
            p->y += v[1] * CM - q.y;
            if (p->role) p->own = true;
        }
        DONE
    }
    if (npick == 1) {
        if (two(u, c, "w", b[2], &v[2], "h", b[3], &v[3]) && v[2] >= 0 && v[3] >= 0) {
            change(TAG(b[2]));
            EACH(p) {
                obj_size(p, v[2] * CM, v[3] * CM);
                if (p->role) p->own = true;
            }
            DONE
        }
        if (!line_ && o->kind != OB_TABLE) {
            float w = o->rot;
            if (two(u, c, "°", b[4], &w, NULL, NULL, NULL)) {
                change(TAG(b[4]));
                EACH(p) {
                    p->rot = fmodf(w + 7200, 360);
                    if (p->role) p->own = true;
                }
                DONE
            }
        }
    }
    cut_top(c, 8);
    if (box || line_ || pic) {
        named(u, c, line_ ? "Line" : "Look");
        if (box) {
            l = cut_top(c, 32);
            if (color_tool(u, &l, "bucket", "Fill", "pfill", o->fill, "No fill", &col)) {
                set_fill(col, false, 0);
                DONE
            }
            if (o->fill &&
                color_tool(u, &l, "bucket", "Second colour, for a gradient", "pfill2", o->fill2, "One colour", &col)) {
                set_fill(col, true, 0);
                DONE
            }
            if (o->fill2) {
                static int dir;
                dir = ((int)lroundf(o->gdir / 45) % 8 + 8) % 8;
                if (dropdown(u, center(cut_left(&l, 60), 56, 30), "→|↘|↓|↙|←|↖|↑|↗", &dir)) {
                    change(0);
                    EACH(p) p->gdir = dir * 45;
                    DONE
                }
            }
            cut_left(&l, 6);
            if (l.w > 70 && button(u, center(l, l.w, 30), "Shape…", 0)) {
                shapes_open = shape_change = true;
                shapes_at = l;
                DONE
            }
            cut_top(c, 6);
        }
        l = cut_top(c, 32);
        if (color_tool(u, &l, "edit", line_ ? "Colour" : "Outline", "pline", o->line, line_ ? NULL : "No line", &col)) {
            change(0);
            EACH(p) {
                p->line = col;
                if (col && p->lw <= 0) p->lw = 1.5f;
            }
            DONE
        }
        cut_left(&l, 6);
        if (o->line) {
            float w = o->lw;
            r = cut_left(&l, 78);
            if (number(u, r, "pt", b[5], w, &w)) {
                change(TAG(b[5]));
                EACH(p) p->lw = clampf(w, 0, 200);
                DONE
            }
            cut_left(&l, 6);
            static int dash;
            dash = o->dash;
            if (dropdown(u, center(l, l.w, 30), "Solid|Dashes|Dots|Dash, dot", &dash)) {
                change(0);
                EACH(p) p->dash = dash;
                DONE
            }
        }
        cut_top(c, 6);
        if (line_) {
            static int h, t;
            h = o->head;
            t = o->tail;
            l = cut_top(c, 32);
            r = cut_left(&l, (l.w - 8) / 2);
            cut_left(&l, 8);
            if (dropdown(u, r, "Plain|Arrow|Open arrow|Dot|Diamond", &h)) {
                change(0);
                EACH(p) if (p->kind == OB_LINE) p->head = h;
                DONE
            }
            if (dropdown(u, l, "Plain|Arrow|Open arrow|Dot|Diamond", &t)) {
                change(0);
                EACH(p) if (p->kind == OB_LINE) p->tail = t;
                DONE
            }
            cut_top(c, 6);
            static int form;
            form = o->shape;
            if (dropdown(u, cut_top(c, 32), "Straight|Elbow|Curve", &form)) {
                change(0);
                EACH(p) if (p->kind == OB_LINE) p->shape = form;
                DONE
            }
        } else {
            int s = o->shadow;
            if (checkbox(u, cut_top(c, 28), "Shadow", &s)) {
                change(0);
                EACH(p) p->shadow = s;
                DONE
            }
        }
        cut_top(c, 10);
    }
    if (pic) {
        named(u, c, "Picture");
        static int form;
        form = o->shape == SH_ROUND ? 1 : o->shape == SH_ELLIPSE ? 2 : 0;
        if (dropdown(u, cut_top(c, 32), "Sharp corners|Round corners|Ellipse", &form)) {
            change(0);
            EACH(p) if (p->pic) {
                p->shape = form == 1 ? SH_ROUND : form ? SH_ELLIPSE : SH_RECT;
                memcpy(p->adj, SHAPES[p->shape].a, sizeof(p->adj));
            }
            DONE
        }
        cut_top(c, 6);
        static const char *const S_[] = { "Opaque", "Cut left", "Cut top", "Cut right", "Cut below" };
        static float val[5];
        for (int i = 0; i < 5; i++) {
            float x = i ? o->crop[i - 1] : o->op;
            val[i] = x;
            l = cut_top(c, 26);
            text_in(u->c, cut_left(&l, 72), 0, F_REG, T.fs - 0.5f, S_[i], T.text);
            text_in(u->c, cut_right(&l, 38), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f%%", x * 100), T.dim);
            if (slider(u, l, &val[i], i ? 0 : 0.05f, i ? 0.9f : 1)) {
                change(TAG(val[i]));
                EACH(p) if (p->pic) {
                    if (!i) p->op = val[0];
                    else {
                        float room = 0.95f - p->crop[(i - 1) ^ 2], was = p->crop[i - 1],
                              full = 1 - p->crop[(i - 1) ^ 2] - was, nv = clampf(val[i], 0, room),
                              left = 1 - p->crop[(i - 1) ^ 2] - nv, k = full > 0.01f ? left / full : 1;
                        p->crop[i - 1] = nv;
                        if (i & 1) {
                            float w = p->w * k;
                            if (i == 1) p->x += p->w - w;
                            p->w = w;
                        } else {
                            float h = p->h * k;
                            if (i == 2) p->y += p->h - h;
                            p->h = h;
                        }
                        if (p->role) p->own = true;
                    }
                }
                DONE
            }
        }
        cut_top(c, 6);
        l = cut_top(c, 30);
        r = cut_left(&l, (l.w - 8) / 2);
        cut_left(&l, 8);
        if (button(u, r, "Other picture…", B_SMALL)) {
            of_pick(PICK_PICTURE, "Choose a picture", "png jpg jpeg jfif gif bmp webp tif tiff ico svg wmf emf");
            DONE
        }
        if (button(u, l, "Real shape", B_SMALL)) {
            change(0);
            EACH(p) if (p->pic) {
                float mx = p->x + p->w / 2, my = p->y + p->h / 2, a = (float)p->pic->w / p->pic->h;
                memset(p->crop, 0, sizeof(p->crop));
                if (p->w / a <= p->h) p->h = p->w / a;
                else p->w = p->h * a;
                p->x = mx - p->w / 2;
                p->y = my - p->h / 2;
                if (p->role) p->own = true;
            }
            DONE
        }
        cut_top(c, 12);
    }
    if (box && texty(o)) {
        named(u, c, "Text in the box");
        static int va, fit;
        va = o->va;
        fit = o->fit;
        if (segmented(u, cut_top(c, 34), "align-top:|align-middle:|align-bottom:", &va)) {
            change(0);
            EACH(p) if (texty(p)) p->va = va;
            DONE
        }
        cut_top(c, 6);
        if (dropdown(
                u, cut_top(c, 32), "May be larger than the box|Shrinks until it fits|The box grows with it", &fit)) {
            change(0);
            EACH(p) if (texty(p)) {
                p->fit = fit;
                p->fw = 0;
                grow(p);
            }
            DONE
        }
        cut_top(c, 6);
        float m = o->ml / CM;
        l = cut_top(c, 32);
        text_in(u->c, cut_left(&l, 100), 0, F_REG, T.fs - 0.5f, "Margin, cm", T.text);
        if (number(u, l, "", b[6], m, &m)) {
            change(TAG(b[6]));
            EACH(p) if (texty(p)) {
                p->ml = p->mr = clampf(m, 0, 10) * CM;
                p->mt = p->mb = p->ml / 2;
                p->fw = 0;
                grow(p);
            }
            DONE
        }
        cut_top(c, 12);
    }
    if (o->kind == OB_TABLE) {
        named(u, c, "Table");
        if (typing) {
            static const struct {
                const char *t;
                int x;
            } B[] = { { "Row above", RT_ROW_ABOVE }, { "Row below", RT_ROW_BELOW }, { "Column left", RT_COL_LEFT },
                { "Column right", RT_COL_RIGHT }, { "Delete row", RT_DEL_ROW }, { "Delete column", RT_DEL_COL },
                { "Join or split", RT_JOIN }, { "Header row", RT_HEAD } };
            for (int i = 0; i < LEN(B); i += 2) {
                l = cut_top(c, 30);
                r = cut_left(&l, (l.w - 8) / 2);
                cut_left(&l, 8);
                cut_top(c, 6);
                for (int k = 0; k < 2; k++)
                    if (button(u, k ? l : r, B[i + k].t, B_SMALL)) {
                        table_do(u, B[i + k].x, 0);
                        DONE
                    }
            }
        } else {
            text_wrap(u->c, R(c->x, c->y, c->w, 60), 0, F_REG, T.fs - 0.5f,
                "Click into a cell to add or delete rows and columns.", T.dim);
            cut_top(c, 42);
        }
        cut_top(c, 8);
    }
    if (o->kind == OB_CHART && o->ch && tab_chart(u, c, o)) return true;
    named(u, c, "Link");
    if (button(u, cut_top(c, 32), sfmt("link|%.60s", link_name(o->link)), B_LEFT)) {
        snprintf(link_buf, sizeof(link_buf), "%s", *o->link == '#' ? "" : o->link);
        if (typing) put_down();
        link_open = true;
        u->focus = 0;
        DONE
    }
    cut_top(c, 12);
    named(u, c, "Description");
    static char alt[200];
    if (u->focus != ptr_id(u, alt)) snprintf(alt, sizeof(alt), "%s", o->alt);
    if (textbox(u, cut_top(c, 32), alt, sizeof(alt), "For people who cannot see it", 0) == 1) {
        change(TAG(alt));
        EACH(p) snprintf(p->alt, sizeof(p->alt), "%s", alt);
        DONE
    }
    cut_top(c, 10);
    return false;
}

static bool tab_show(struct ui *u, struct rect *c) {
    struct slide *s = here();
    struct {
        int trans;
        float sec, stay;
        bool all;
    } n = { s->trans, s->tsec, s->stay, false };
    bool ch = false;
    u64 tag = 0;
    named(u, c, "When this slide appears");
    for (int i = 0; i < NTR; i++) {
        static const char *const I[] = { "minus", "sun", "arrow-left", "columns", "zoom-in" };
        struct rect k = cut_top(c, 34);
        int h = list_row(u, k, &TRANS[i], n.trans == i);
        icon(u->c, I[i], R(k.x + 10, k.y + 9, 16, 16), T.text);
        text_in(u->c, R(k.x + 36, k.y, k.w - 40, k.h), 0, F_REG, T.fs, i ? TRANS[i] : "At once", T.text);
        if (h & H_PRESS && n.trans != i) {
            n.trans = i;
            ch = true;
        }
    }
    cut_top(c, 6);
    if (n.trans) {
        static float sec;
        sec = n.sec;
        struct rect l = cut_top(c, 28);
        text_in(u->c, cut_left(&l, 60), 0, F_REG, T.fs, "Takes", T.text);
        text_in(u->c, cut_right(&l, 44), A_RIGHT, F_REG, T.fs - 1, sfmt("%.1f s", sec), T.dim);
        if (slider(u, l, &sec, 0.2f, 3)) {
            n.sec = roundf(sec * 10) / 10;
            ch = true;
            tag = TAG(sec);
        }
    }
    cut_top(c, 10);
    named(u, c, "Then");
    int by = n.stay > 0;
    if (checkbox(u, cut_top(c, 28), "Goes on by itself", &by)) {
        n.stay = by ? 5 : 0;
        ch = true;
    }
    if (n.stay > 0) {
        static char b[16];
        struct rect l = cut_top(c, 32);
        cut_left(&l, 26);
        text_in(u->c, cut_left(&l, 44), 0, F_REG, T.fs, "after", T.text);
        float v = n.stay;
        if (number(u, cut_left(&l, 84), "", b, v, &v) && v > 0) {
            n.stay = clampf(v, 0.1f, 3600);
            ch = true;
            tag = TAG(b);
        }
        text_in(u->c, l, 0, F_REG, T.fs, "  seconds", T.text);
    }
    int hid = s->hidden;
    cut_top(c, 4);
    if (checkbox(u, cut_top(c, 28), "Leave this slide out", &hid)) {
        do_it(u, X_HIDE);
        return true;
    }
    cut_top(c, 12);
    if (button(u, cut_top(c, 32), "All slides like this one", 0)) n.all = ch = true;
    cut_top(c, 8);
    if (button(u, cut_top(c, 32), "play|Show from here", 0)) {
        do_it(u, X_SHOW_HERE);
        return true;
    }
    cut_top(c, 16);
    text_wrap(u->c, R(c->x, c->y, c->w, 120), 0, F_REG, T.fs - 1,
        "During the show: Space or a click goes on, Backspace goes back, a number and Enter go to a slide, B makes the screen black, Ctrl is a light dot, Esc ends it.",
        T.dim);
    cut_top(c, 110);
    if (!ch) return false;
    change(tag);
    int k, *v = all_marked(&k);
    for (int i = 0; i < (n.all ? d->ns : k); i++) {
        struct slide *q = own_slide(d, n.all ? i : v[i]);
        q->trans = n.trans;
        q->tsec = n.sec;
        q->stay = n.stay;
    }
    free(v);
    u->again = true;
    return true;
}

static void side(struct ui *u, struct rect r) {
    fill(u->c, r, T.side);
    fill(u->c, R(r.x, r.y, 1, r.h), T.line);
    struct rect h = inset2(cut_top(&r, 46), 12, 7);
    if (segmented(u, h, "Design|Object|Show", &tab)) panel_sc = (struct scroll){ 0 };
    r = R(r.x + 1, r.y, r.w - 1, r.h);
    struct rect c = scroll_begin(u, r, &panel_sc);
    c = R(c.x + 14, c.y + 4, r.w - 36, 1e5f);
    float y0 = c.y - 4;
    bool cut = tab == 0 ? tab_design(u, &c) : tab == 1 ? tab_object(u, &c) : tab_show(u, &c);
    scroll_end(u, r, &panel_sc, cut ? panel_sc.h : c.y - y0 + 14);
}

// ---- notes, status, questions -------------------------------------------------------------------
static void notes(struct ui *u, struct rect r) {
    fill(u->c, r, T.card);
    if (!N || nof != here()->uid) {
        end_notes();
        N = here()->notes ? rd_clone(here()->notes) : notes_new();
        nof = here()->uid;
    }
    N->ink = T.text;
    N->lcol = T.accent;
    float z = T.fs / 13, w = (r.w - 40) / z;
    if (N->pw != w) {
        N->pw = w;
        N->stale = true;
    }
    u64 id = notes_id = ptr_id(u, &N);
    bool foc = text_focus(u, id);
    if (ui_hit(u, id, R(r.x, r.y, r.w - 12, r.h)) & H_PRESS) {
        u->focus = id;
        foc = true;
        if (typing) end_text();
    }
    if (foc) where = ON_NOTES;
    if (foc) {
        if (key(u, 0, KEY_ESC)) {
            where = ON_SLIDE;
            O->take_focus = true;
        }
        if (key(u, M_CTRL, 'Z')) {
            undo(u, false);
            if (!N) return;
        }
        if (key(u, M_CTRL, 'Y') || key(u, M_CTRL | M_SHIFT, 'Z')) {
            undo(u, true);
            if (!N) return;
        }
    }
    struct rect c = scroll_begin(u, r, &notes_sc);
    float x = r.x + 14, y = c.y + 8;
    u32 rv = N->rev;
    if (rd_view(u, R(r.x, r.y, r.w - 12, r.h), N, x, y, z, foc) || N->rev != rv) {
        if (!nlive) {
            if (E) end_text();
            deck_begin(d);
            struct slide *s = own_slide(d, d->cur);
            rd_free(s->notes);
            s->notes = N;
            nlive = true;
        } else own_slide(d, d->cur);
        tidy_text(N);
        O->changed_at = u->t;
        ui_wake(u, 0.5);
    }
    rd_layout(N);
    float h = N->height * z + 16;
    if (N->reveal) {
        struct rect k = rd_caret(N);
        float ky = k.y * z + 8, kh = k.h * z;
        N->reveal = false;
        if (ky < notes_sc.to + 4) notes_sc.to = MAX(0, ky - 8);
        else if (ky + kh > notes_sc.to + r.h - 4) {
            notes_sc.to = ky + kh - r.h + 8;
            notes_sc.h = MAX(notes_sc.h, h);
        }
        u->again = true;
    }
    rd_draw(u->c, N, x, y, z, (r.y - y) / z, (r.y + r.h - y) / z, true);
    if (no_text(N)) text(u->c, F_REG, T.fs, x, y, foc ? "" : "Notes for you. The audience does not see them.", T.faint);
    if (foc && !rd_some(N) && u->state & 1) {
        double t = u->t - N->blink;
        if (fmod(t, 1.06) < 0.53 || headless) {
            struct rect k = rd_caret(N);
            fill(u->c, R(x + k.x * z - 0.5f, y + k.y * z, 1.5f, k.h * z), T.text);
        }
        ui_wake(u, 0.53 - fmod(t, 0.53) + 0.01);
    }
    scroll_end(u, r, &notes_sc, h);
}

static void status(struct ui *u, struct rect b, struct rect view) {
    fill(u->c, b, T.side);
    fill(u->c, R(b.x, b.y, b.w, 1), T.line);
    b = inset2(b, 12, 0);
    struct rect z = cut_right(&b, 212), v = view;
    float mx = v.x + v.w / 2, my = v.y + v.h / 2;
    if (icon_button(u, center(cut_left(&z, 24), 22, 22), "minus", "Smaller (Ctrl+−)", 0)) {
        set_zoom(Z / 1.2f, v, mx, my);
        u->again = true;
    }
    static float s;
    s = Z;
    if (slider(u, center(cut_left(&z, 110), 100, 18), &s, 0.2f, 4)) set_zoom(s, v, mx, my);
    if (icon_button(u, center(cut_left(&z, 24), 22, 22), "plus", "Larger (Ctrl++)", 0)) {
        set_zoom(Z * 1.2f, v, mx, my);
        u->again = true;
    }
    if (button(u, center(z, 50, 22), sfmt("%.0f%%", Z * 75), B_GHOST | B_SMALL | (zoom > 0 ? 0 : B_ON))) {
        zoom = 0;
        u->again = true;
    }
    tooltip(u, z, "Fit into the window (Ctrl+0)");
    if (button(u, center(cut_right(&b, 84), 76, 22), "note|Notes", B_GHOST | B_SMALL | (notes_on ? B_ON : 0)))
        do_it(u, X_NOTES);
    text_in(u->c, b, A_LEFT, F_REG, T.fs - 1.5f,
        nmark           ? sfmt("%d slides chosen", ({
            int n;
            free(all_marked(&n));
            n;
        }))
            : npick > 1 ? sfmt("Slide %d of %d   ·   %d objects chosen", d->cur + 1, d->ns, npick)
                        : sfmt("Slide %d of %d   ·   %s%s", d->cur + 1, d->ns, lay_of(d, here())->name,
                              here()->hidden ? "   ·   left out of the show" : ""),
        T.dim);
}

static void shape_grid(struct ui *u) {
    struct rect q = popover(u, shapes_at, 360, 246, &shapes_open);
    if (shape_change && !npick) shapes_open = false;
    int hit = -1;
    float s = q.w / 8;
    for (int i = 0; i < NSHAPE - 1; i++) {
        struct rect k = inset(R(q.x + i % 8 * s, q.y + i / 8 * 43, s, 43), 2);
        int h = ui_hit(u, ui_id(u, "shape", i, 0), k);
        if (h & H_HOVER) round_fill(u->c, k, 6, T.hover);
        bool flat = i == SH_PARA || i == SH_TRAP || (i >= SH_RIGHT && i <= SH_OBUBBLE && i != SH_UP && i != SH_DOWN);
        struct rect f = center(k, k.w - 12, k.h - (flat ? 22 : 14));
        struct obj o = { .kind = OB_BOX,
            .shape = i,
            .x = f.x,
            .y = f.y,
            .w = f.w,
            .h = f.h,
            .fill = i == SH_ARC ? 0 : alpha(T.accent, 0.35f),
            .line = T.text,
            .lw = 1.3f,
            .op = 1 };
        memcpy(o.adj, SHAPES[i].a, sizeof(o.adj));
        obj_draw(u->c, d, here(), &o, 0, 0, 1, 0);
        tooltip(u, k, SHAPES[i].name);
        if (h & H_CLICK) hit = i;
    }
    popover_end(u);
    if (hit < 0) {
        if (!shapes_open) shape_change = false;
        return;
    }
    if (shape_change) {
        change(0);
        EACH(o) if (o->kind == OB_BOX) {
            o->shape = hit;
            memcpy(o->adj, SHAPES[hit].a, sizeof(o->adj));
            path_free(o->path);
            o->path = NULL;
            *o->preset = *o->adjs = 0;
            o->fw = 0;
        }
    } else {
        struct obj *o = new_shape(hit);
        apart(o);
        add(o);
    }
    shapes_open = shape_change = false;
    O->take_focus = true;
    u->again = true;
}

static void link_dialog(struct ui *u) {  // for the chosen objects, or for the marked text
    static struct scroll sc;
    struct rect q = modal(u, 460, MIN(470, u->h - 40), typing ? "Link for this text" : "Link for this object"),
                l = cut_top(&q, 34);
    int e = textbox(u, l, link_buf, sizeof(link_buf), "https://example.com", E_FOCUS);
    cut_top(&q, 10);
    text_in(u->c, cut_top(&q, 22), 0, F_REG, T.fs - 1, "or a place in this presentation:", T.dim);
    struct rect b = cut_bottom(&q, 34);
    cut_bottom(&q, 12);
    const char *use = NULL;
    static char own[520];
    struct rect c = scroll_begin(u, q, &sc);
    static const char *const S_[] = { "#next", "#prev", "#first", "#last" };
    for (int i = 0; i < d->ns + 4; i++) {
        struct rect k = R(c.x, c.y + i * 30, c.w - 12, 30);
        if (k.y > q.y + q.h || k.y + 30 < q.y) continue;
        const char *t = i < 4 ? S_[i] : sfmt("#%u", d->s[i - 4]->uid);
        if (list_row(u, k, i < 4 ? (const void *)S_[i] : d->s[i - 4], false) & H_CLICK) {
            snprintf(own, sizeof(own), "%s", t);
            use = own;
        }
        text_in(u->c, inset2(k, 10, 0), 0, F_REG, T.fs, link_name(t), T.text);
    }
    scroll_end(u, q, &sc, (d->ns + 4) * 30);
    bool ok = button(u, cut_right(&b, 90), "Use", B_PRIMARY) || e == 2, no;
    cut_right(&b, 10);
    no = button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    bool none = button(u, cut_left(&b, 110), "No link", 0);
    modal_end(u);
    if (no) {
        link_open = false;
        O->take_focus = u->again = true;
        return;
    }
    if (none) use = "";
    else if (!use && ok) {
        char *t = link_buf;
        while (*t == ' ') t++;
        bool bare = *t && !strchr(t, ':') && strchr(t, '.');
        snprintf(own, sizeof(own), "%s%s", bare ? "https://" : "", t);
        use = own;
    }
    if (!use) return;
    link_open = false;
    O->take_focus = u->again = true;
    if (!typing) {
        change(0);
        EACH(o) snprintf(o->link, sizeof(o->link), "%s", use);
        return;
    }
    if (!E) return;
    struct rdoc *t = E->t;
    int k = *use ? rd_link(t, use) : 0;
    if (!rd_some(t) && rd_link_at(t, t->c)) {
        struct para *p = t->p[t->c.p];
        int at = 0;
        for (int i = 0; i < p->nr; at += p->r[i++].n)
            if (p->r[i].a.link && t->c.i >= at && t->c.i <= at + p->r[i].n) {
                rd_select(t, (struct rpos){ t->c.p, at }, (struct rpos){ t->c.p, at + p->r[i].n });
                break;
            }
    }
    if (rd_some(t)) rd_chars(t, RC_LINK, (struct cattr){ .link = k });
    else if (k) {
        rd_group(t);
        char name[540];
        snprintf(name, sizeof(name), "%s", link_name(use));
        int at = t->c.i;
        rd_insert(t, name, -1);
        rd_select(t, (struct rpos){ t->c.p, at }, t->c);
        rd_chars(t, RC_LINK, (struct cattr){ .link = k });
        rd_select(t, t->c, t->c);
    }
    texted(u);
}

enum { DROWS = 300, DCOLS = 12 };

static void data_dialog(struct ui *u) {  // the numbers of a chart
    static char v[DROWS][DCOLS][48];
    static bool was;
    static struct scroll sc;
    if (npick != 1 || !here()->o[pick[0]]->ch) {
        data_open = was = false;
        return;
    }
    struct obj *o = here()->o[pick[0]];
    struct area a = o->ch->data;
    bool big = a.r1 - a.r0 >= DROWS || a.c1 - a.c0 >= DCOLS;
    if (!was) {
        was = true;
        memset(v, 0, sizeof(v));
        u->focus = 0;
        sc = (struct scroll){ 0 };
        for (int r = a.r0; r <= a.r1 && !big; r++)
            for (int c = a.c0; c <= a.c1; c++) {
                char *t = cell_source(o->bk, 0, r, c);
                if (t) snprintf(v[r - a.r0][c - a.c0], 48, "%s", *t == '\'' ? t + 1 : t);
                free(t);
            }
    }
    int rows = 0, cols = 0;
    for (int r = 0; r < DROWS; r++)
        for (int c = 0; c < DCOLS; c++)
            if (*v[r][c]) {
                rows = MAX(rows, r + 1);
                cols = MAX(cols, c + 1);
            }
    int fr = -1, fc = -1;
    bool go = false;
    struct rect q = modal(u, 640, MIN(480, u->h - 30), "Data of the chart");
    for (int r = 0; r < DROWS; r++)
        for (int c = 0; c < DCOLS; c++)
            if (u->focus == ptr_id(u, v[r][c])) {
                fr = r;
                fc = c;
            }
    go = u->key == KEY_ENTER && !u->key_used && u->mods & M_CTRL;
    if (go) u->key_used = true;
    const char *t = clipboard_get();
    if (fr >= 0 && u->key && !u->key_used && u->mods & M_CTRL && u->ch < 128 && toupper((int)u->ch) == 'V' &&
        strpbrk(t, "\t\n")) {
        u->key_used = true;
        int r = fr, c = fc;
        while (*t && r < DROWS) {
            int n = strcspn(t, "\t\r\n");
            if (c < DCOLS) snprintf(v[r][c], 48, "%.*s", n, t);
            t += n;
            if (*t == '\t') {
                c++;
                t++;
            } else {
                if (*t == '\r') t++;
                if (*t == '\n') t++;
                r++;
                c = fc;
            }
        }
        u->tb.id = 0;
        u->again = true;
    }
    text_in(u->c, cut_top(&q, 24), 0, F_REG, T.fs - 0.5f,
        big ? "This chart has more data than can be changed here."
            : "The first row names the colours, the first column names what is below the chart.",
        T.dim);
    struct rect b = cut_bottom(&q, 34);
    cut_bottom(&q, 12);
    int sr = MIN(rows + 1, DROWS), sc_ = MIN(MAX(cols + 1, 3), DCOLS);
    struct rect c = scroll_begin(u, q, &sc);
    float w = (c.w - 14) / sc_;
    if (!big)
        for (int r = 0; r < sr; r++)
            for (int k = 0; k < sc_; k++) {
                struct rect f = R(c.x + k * w, c.y + r * 33, w - 3, 30);
                if (f.y > q.y + q.h || f.y + 30 < q.y) continue;
                int e = textbox(u, f, v[r][k], 48,
                    !r && !k ? ""
                        : !r ? "Name"
                        : !k ? "Name"
                             : "",
                    (r && k ? E_RIGHT : 0) | (r == 1 && k == 1 ? E_FOCUS : 0));
                if (e == 2 && r + 1 < DROWS) {
                    u->focus = ptr_id(u, v[r + 1][k]);
                    u->again = true;
                    float y = (r + 2) * 33;
                    if (y > sc.to + q.h) sc.to = y - q.h + 33;
                    sc.h = MAX(sc.h, y + 33);
                }
            }
    scroll_end(u, q, &sc, sr * 33 + 2);
    bool ok = button(u, cut_right(&b, 90), "Use", big ? B_OFF : B_PRIMARY) || go, no;
    cut_right(&b, 10);
    no = button(u, cut_right(&b, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (!ok && !no) return;
    data_open = was = false;
    O->take_focus = u->again = true;
    if (no || big || !rows || cols < 1) return;
    change(0);
    o = own_obj(d, d->cur, pick[0]);
    struct book *n = bk_new();
    for (int r = 0; r < rows; r++)
        for (int k = 0; k < cols; k++)
            if (*v[r][k]) cell_type(n, 0, r, k, !r || !k ? sfmt("'%s", v[r][k]) : v[r][k]);
    bk_ready(n);
    bk_free(o->bk);
    o->bk = n;
    o->ch->sh = 0;
    o->ch->data = (struct area){ 0, 0, rows - 1, cols - 1 };
    o->ch->head_row = o->ch->head_col = true;
    o->ch->by_row = false;
}

// ---- the window ---------------------------------------------------------------------------------
static void frame(struct ui *u, void *data) {
    (void)data;
    static bool showing;
    if (show_frame(u)) {
        showing = true;
        return;
    }
    if (showing) {
        showing = false;
        go_to(show_at());
        O->take_focus = true;
        where = ON_SLIDE;
        u->key = 0;
        u->pressed = false;
    }
    struct rect b, r = header_bar(u, 42, &b), view = R(0, 0, 0, 0);
    bool modal_on = of_blocked() || link_open || data_open;
    if (!O->start && b.w > 420 && button(u, center(cut_right(&b, 96), 90, 29), "play|Show", B_PRIMARY))
        do_it(u, X_SHOW_HERE);
    bool can = d->at > 0 || (elive && E->t->at),
         redo = d->at < d->nu || (elive && E->t->at < E->t->nu) || (nlive && N->at < N->nu);
    int o = of_bar(u, &b, can, redo);
    static const int OB[] = { 0, 0, X_SAVE, X_UNDO, X_REDO, X_PDF };
    if (o == OF_MENU) menu_open(u, "file");
    else if (o) do_it(u, OB[o]);
    static const int FM[] = { X_NEW, X_OPEN, X_HOME, 0, X_SAVE, X_SAVEAS, X_PDF, X_PNG, 0, X_SHOW, X_SHOW_HERE, 0,
        X_SLIDE, X_FIND, X_LINK, X_NOTES, X_PANEL, 0, X_FULL };
    int m = menu(u, "file",
        O->start
            ? "file-plus:New presentation\tCtrl+N|folder-open:Open…\tCtrl+O"
            : "file-plus:New presentation\tCtrl+N|folder-open:Open…\tCtrl+O|home:Start page|-|save:Save\tCtrl+S|Save as…\tCtrl+Shift+S|download:Export as PDF…\tCtrl+P|image:Save this slide as a picture|-|play:Show from the beginning\tF5|Show from here\tShift+F5|-|plus:New slide\tCtrl+M|search:Find and replace\tCtrl+F|link:Link…\tCtrl+K|note:Notes|sliders:Design and details|-|fullscreen:Full screen\tF11");
    if (m >= 0 && m < LEN(FM)) do_it(u, FM[m]);
    if (O->start) of_start(u, r);
    else {
        ribbon(u, &r);
        if (finding) find_bar(u, &r);
        of_warn(u, &r);
        struct rect st = cut_bottom(&r, 26);
        if (panel_w < 1) panel_w = 262;
        if (panel && r.w > 480) side(u, cut_right(&r, panel_w));
        if (r.w > 380) {
            float w = splitter(u, r, &list_w, 110, MIN(320, r.w * 0.45f), true);
            struct rect l = cut_left(&r, w);
            list(u, R(l.x, l.y, l.w - 1, l.h));
        }
        if (finding && O->take_focus) O->take_focus = false;
        if (notes_on && r.h > 200) {
            if (notes_h < 1) notes_h = 92;
            static float at;
            at = r.h - notes_h;
            view = R(r.x, r.y, r.w, at);
            slide_view(u, view);
            splitter(u, r, &at, 120, r.h - 48, false);
            notes_h = r.h - at;
            notes(u, R(r.x, r.y + at + 1, r.w, notes_h - 1));
        } else {
            if (N) end_notes();
            if (where == ON_NOTES) where = ON_SLIDE;
            view = r;
            slide_view(u, r);
        }
        status(u, st, view);
        of_keep(u);
    }
    if (u->key && !u->key_used && !u->pop.id && !modal_on && !grid_open && !shapes_open) {
        static const struct {
            int m, k, x;
        } K[] = { { M_CTRL, 'N', X_NEW }, { M_CTRL, 'O', X_OPEN }, { M_CTRL, 'S', X_SAVE },
            { M_CTRL | M_SHIFT, 'S', X_SAVEAS }, { M_CTRL, 'P', X_PDF }, { M_CTRL, 'F', X_FIND },
            { M_CTRL, 'H', X_FIND }, { 0, KEY_F11, X_FULL }, { 0, KEY_F5, X_SHOW }, { M_SHIFT, KEY_F5, X_SHOW_HERE },
            { M_CTRL, 'M', X_SLIDE }, { M_CTRL, 'K', X_LINK }, { M_CTRL, 'Z', X_UNDO }, { M_CTRL, 'Y', X_REDO },
            { M_CTRL | M_SHIFT, 'Z', X_REDO }, { M_CTRL, 'D', X_DUP }, { M_CTRL, 'G', X_GROUP },
            { M_CTRL | M_SHIFT, 'G', X_UNGROUP }, { M_CTRL, ']', X_FORWARD }, { M_CTRL, '[', X_BACKWARD },
            { M_CTRL | M_SHIFT, ']', X_FRONT }, { M_CTRL | M_SHIFT, '[', X_BACK }, { M_CTRL | M_SHIFT, '}', X_FRONT },
            { M_CTRL | M_SHIFT, '{', X_BACK }, { M_CTRL, 'X', X_CUT }, { M_CTRL, 'C', X_COPY },
            { M_CTRL, 'V', X_PASTE }, { M_CTRL, 'A', X_ALL } };
        bool ours = u->focus == slide_id || u->focus == list_id || u->focus == notes_id || !u->focus;
        for (int i = 0; i < LEN(K); i++) {
            if (K[i].x >= X_CUT && !ours) continue;
            if (ui_key(u, K[i].m, K[i].k)) {
                do_it(u, K[i].x);
                break;
            }
        }
        if (!O->start) {
            float mx = view.x + view.w / 2, my = view.y + view.h / 2;
            if (ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL, '=') || ui_key(u, M_CTRL | M_SHIFT, '+')) {
                set_zoom(Z * 1.2f, view, mx, my);
                u->again = true;
            }
            if (ui_key(u, M_CTRL, '-')) {
                set_zoom(Z / 1.2f, view, mx, my);
                u->again = true;
            }
            if (ui_key(u, M_CTRL, '0')) {
                zoom = 0;
                u->again = true;
            }
            if (key(u, 0, KEY_F3)) search(1);
            if (key(u, M_SHIFT, KEY_F3)) search(-1);
            if (key(u, 0, KEY_PGUP)) go_to(d->cur - 1);
            if (key(u, 0, KEY_PGDN)) go_to(d->cur + 1);
        }
    }
    if (!O->start) {
        if (shapes_open) shape_grid(u);
        int rows, cols;
        if (grid_open && table_grid(u, grid_at, &grid_open, &rows, &cols)) {
            struct obj *t = obj_new(OB_TABLE);
            t->w = d->w * 0.8f;
            t->h = MIN(rows * 36, d->h * 0.7f);
            obj_table(d, here(), t, rows, cols);
            t->x = (d->w - t->w) / 2;
            t->y = MAX(d->h * 0.24f, 0);
            apart(t);
            settle(t);
            type_in(pick[0], (struct rpos){ 0, 0 }, (struct rpos){ 0, 0 });
        }
        if (link_open) link_dialog(u);
        if (data_open) data_dialog(u);
    }
    color_frame(u);
    of_end(u);
}

const struct office *office_slides(void) {
    of.ntmpl = ntemplates();
    return &of;
}

int app_slides(int c, char **v) {
    rd_paste_pic = paste_pic;
    prefs_load();
    of.ntmpl = ntemplates();
    d = deck_new(0);
    return of_main(&of, c, v, frame);
}
