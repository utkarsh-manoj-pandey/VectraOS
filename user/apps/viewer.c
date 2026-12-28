// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Documents: shows PDF files, and everything the converter can turn into one; marks, notes, drawings, forms,
// signatures, changes to the text itself, pages in another order. See viewer.h for the other files.
#include "viewer.h"

struct viewer VW = {
    .cols = 1, .fit = FIT_WIDTH, .side = SIDE_PAGES, .last_side = SIDE_PAGES, .side_w = 176, .z = 1.25f, .tint = true
};
static struct vinfo I[8];
static u32 pic;  // number of the picture
static char err[300];

// the look of what is drawn next
static struct style {
    u32 rgb;
    float w, op;
} ST[NTL] = { [TL_MARK] = { 0xFFE045, 1, 1 },
    [TL_UNDER] = { 0x16A34A, 1, 1 },
    [TL_STRIKE] = { 0xDC2626, 1, 1 },
    [TL_PEN] = { 0x1D4ED8, 2, 1 },
    [TL_LINE] = { 0xDC2626, 2, 1 },
    [TL_ARROW] = { 0xDC2626, 2, 1 },
    [TL_BOX] = { 0xDC2626, 2, 1 },
    [TL_OVAL] = { 0xDC2626, 2, 1 },
    [TL_TEXT] = { 0x1E293B, 12, 1 },
    [TL_NOTE] = { 0xFFD43B, 1, 1 },
    [TL_SIGN] = { 0x1E3A8A, 1, 1 },
    [TL_STAMP] = { 0xC71A1A, 1, 1 } };

static struct {  // chosen text, from one place to another
    bool on, drag;
    int p0, i0, p1, i1;
    double at;
} Q;
static struct {  // what the pointer is doing
    int what, page;
    float x0, y0, x1, y1;
    int num, grip;
    struct rect from;
} D;
enum { DO_NOTHING, DO_PAN, DO_TEXT, DO_SHAPE, DO_PEN, DO_MOVE, DO_SIZE, DO_RUB };
static struct {
    float x, y;
} *ink;
static int nink;
static struct {  // a field of a form that is being filled in
    int page, num;
    char b[8000];
    struct edit e;
    bool many, take, open;  // open: the list of choices
    struct pfield f;
} FF;
static struct {  // text of the page that is being changed
    int page, a, b;
    char s[2000];
    bool take;
} RT;
static struct place_ {
    int page;
    float y;
} trail[40];
static int ntrail, trail_at;
static char pic_path[PATH_MAX], page_box[24];
static bool pw_bad, again_find;
static char pw[128];
static int menu_page;
static float menu_x, menu_y;

static const char *conf(void) { return config_path("viewer"); }
static const char *recent_file(void) { return config_path("viewer-recent"); }

static void prefs_keep(void) {
    FILE *f = fopen(conf(), "we");
    if (!f) return;
    fprintf(f, "%d %d %d %d %d %d %.0f %d %d\n", VW.side, VW.last_side, VW.fit == FIT_PAGE ? 2 : 1, VW.cols, VW.cover,
        VW.look, VW.side_w, VW.tint, VW.editing);
    fprintf(f, "%s\n", VW.author);
    fclose(f);
}

void vw_keep(void) { prefs_keep(); }

static void prefs_get(void) {
    char *b = read_file(conf(), NULL), *n;
    int s, l, f, c, v, k, t, e;
    float w;
    if (b && sscanf(b, "%d %d %d %d %d %d %f %d %d", &s, &l, &f, &c, &v, &k, &w, &t, &e) == 9) {
        VW.side = CLAMP(s, 0, SIDE_NOTES), VW.last_side = CLAMP(l, 1, SIDE_NOTES), VW.fit = CLAMP(f, 1, 2),
        VW.cols = CLAMP(c, 1, 2), VW.cover = v != 0;
        VW.look = CLAMP(k, 0, PV_SEPIA), VW.side_w = clampf(w, 130, 380), VW.tint = t, VW.editing = e;
        if ((n = strchr(b, '\n'))) snprintf(VW.author, sizeof(VW.author), "%.*s", (int)strcspn(n + 1, "\n"), n + 1);
    }
    free(b);
}

// ---- files that were open: "PAGE PATH", the last one first
// ----------------------------------------------------------------
static struct {
    char *path;
    int page;
    time_t m;
} R_[30];
static int nr;

static void recent_load(void) {
    for (int i = 0; i < nr; i++) free(R_[i].path);
    nr = 0;
    char *b = read_file(recent_file(), NULL), *save = NULL;
    for (char *l = b ? strtok_r(b, "\n", &save) : NULL; l && nr < LEN(R_); l = strtok_r(NULL, "\n", &save)) {
        char *p;
        int page = strtol(l, &p, 10);
        struct stat s;
        if (*p != ' ' || stat(p + 1, &s)) continue;
        R_[nr].path = strdup(p + 1), R_[nr].page = page, R_[nr++].m = s.st_mtime;
    }
    free(b);
}

static void recent_save(void) {
    char *o;
    size_t l;
    FILE *f = open_memstream(&o, &l);
    for (int i = 0; i < nr; i++) fprintf(f, "%d %s\n", R_[i].page, R_[i].path);
    fclose(f), write_file(recent_file(), o, l), free(o);
}

static void remember(void) {  // where we are in the document
    const char *p = *VW.made_from ? VW.made_from : VW.path;
    if (!*p || !VW.e || strchr(p, '\n')) return;
    recent_load();
    int k = 0;
    while (k < nr && strcmp(R_[k].path, p)) k++;
    if (k == nr) {
        if (nr == LEN(R_)) free(R_[--nr].path);
        k = nr++, R_[k].path = strdup(p);
    }
    char *path = R_[k].path;
    memmove(R_ + 1, R_, k * sizeof(*R_));
    R_[0].path = path, R_[0].page = VW.cur, R_[0].m = time(NULL);
    recent_save();
}

// ---- the document
// ------------------------------------------------------------------------------------------------------
static void info_free(struct vinfo *f) {
    pe_notes_free(f->n, f->nn), pe_fields_free(f->f, f->nf), pd_links_free(f->l, f->nl);
    memset(f, 0, sizeof(*f));
}

struct vinfo *vw_info(int page) {
    if (!VW.e || page < 0 || page >= VW.e->npg) return NULL;
    int src = VW.e->pg[page].src, num = VW.e->pg[page].num, k = 0;
    for (int i = 0; i < LEN(I); i++) {
        if (I[i].num == num && I[i].src == src && I[i].news == VW.e->news) return I[i].seen = pic, &I[i];
        if (I[i].seen < I[k].seen) k = i;
    }
    if (VW.job.state) return NULL;
    struct vinfo *f = &I[k];
    info_free(f);
    pv_hold();
    struct pdpage p;
    struct pdfin *d = pe_d(VW.e, page);
    int at = pe_i(VW.e, page);
    pd_page(d, at, &p);
    pd_matrix(&p, f->m), mat_inv(f->back, f->m);
    f->w = p.w, f->h = p.h, f->turn = p.turn;
    f->nn = pe_notes(VW.e, page, &f->n), f->nf = pe_fields(VW.e, page, &f->f), f->nl = pd_links(d, at, &f->l);
    pv_go();
    f->src = src, f->num = num, f->news = VW.e->news, f->seen = pic;
    return f;
}

void vw_refresh(void) {  // the sizes of all pages
    VW.npg = VW.e->npg;
    free(VW.pg), VW.pg = calloc(VW.npg + 1, sizeof(*VW.pg));
    if (!VW.pg) abort();
    pv_hold();
    for (int i = 0; i < VW.npg; i++) {
        struct pdpage p;
        struct pdfin *d = pe_d(VW.e, i);
        VW.pg[i] = pd_page(d, pe_i(VW.e, i), &p) ? (struct vpage){ MAX(p.w, 1), MAX(p.h, 1), 0, 0 }
                                                 : (struct vpage){ 595, 842, 0, 0 };
        if (d->work.all > 600000) pd_trim(d);
    }
    pv_go();
    VW.news = VW.e->news;
    VW.cur = CLAMP(VW.cur, 0, MAX(VW.npg - 1, 0));
}

void vw_did(int page) {
    pv_change(page);
    all_dirty();
}

bool vw_may(int what) {
    for (int i = 0; i < VW.e->nsrc; i++)
        if (!pd_may(VW.e->src[i].d, what)) {
            VW.ask = ASK_OWNER;
            return false;
        }
    return true;
}

const char *vw_label(int page) {
    static char b[24];
    if (page < 0 || page >= VW.e->npg) return "";
    if (!VW.nlabel || VW.e->pg[page].src) return snprintf(b, sizeof(b), "%d", page + 1), b;
    pd_label(VW.label, VW.nlabel, pd_page_of(VW.e->src[0].d, VW.e->pg[page].num), b, sizeof(b));
    return b;
}

static void title(void) {
    static char was[300];
    const char *t = VW.e ? sfmt("%s%s – Vectra Documents", pe_dirty(VW.e) ? "• " : "", VW.name) : "Vectra Documents";
    if (strcmp(was, t)) snprintf(was, sizeof(was), "%s", t), win_title(VW.win, was);
}

void vw_note(int page, int num) {
    if (VW.e && (VW.note != num || VW.page_note != page)) VW.e->shut = true;
    VW.page_note = page, VW.note = num;
}

void vw_leave(void) {
    if (!VW.e) return;
    remember();
    pv_open(NULL);
    for (int i = 0; i < LEN(I); i++) info_free(&I[i]);
    pe_close(VW.e), VW.e = NULL;
    free(VW.pg), VW.pg = NULL, VW.npg = 0, free(VW.label), VW.label = NULL, VW.nlabel = 0;
    *VW.path = *VW.name = *VW.made_from = *VW.query = 0, VW.organise = VW.finding = VW.showing = Q.on = false,
    VW.note = 0, FF.num = 0, RT.b = 0, VW.ask = 0, VW.cur = 0;
    D.what = 0, ntrail = trail_at = 0;
    vw_side_reset();
    recent_load();
}

static void ready(void) {  // it is open and not locked
    pv_open(VW.e), pv_look(VW.look);
    pv_hold();
    VW.nlabel = pd_labels(VW.e->src[0].d, &VW.label);
    pv_go();
    VW.cur = 0, vw_refresh(), vw_side_reset();
    VW.sc = (struct scroll){ 0 }, VW.sx = 0;
    const char *p = *VW.made_from ? VW.made_from : VW.path;
    recent_load();
    for (int i = 0; i < nr; i++)
        if (*p && !strcmp(R_[i].path, p) && R_[i].page < VW.npg) VW.cur = R_[i].page, vw_go(VW.cur, 0, -1);
    remember();
}

static struct task making;
static char made_path[PATH_MAX];

static void make_run(struct task *t) {  // another kind of document becomes a PDF file
    int st = 0;
    char *o =
        run_capture((const char *const[]){ "converter", "--to", "pdf", "--out", made_path, VW.made_from, NULL }, &st);
    snprintf(t->note, sizeof(t->note), "%s", st ? o && *o ? o : "This document cannot be shown" : "");
    free(o);
}

static void make_done(struct task *t) {
    char from[PATH_MAX];
    snprintf(from, sizeof(from), "%s", VW.made_from);
    if (*t->note) {
        say(t->note, true), *VW.made_from = 0;
        return;
    }
    struct pdoc *e = pe_open(made_path, err, sizeof(err));
    unlink(made_path);
    if (!e) {
        say(err, true), *VW.made_from = 0;
        return;
    }
    VW.e = e;
    snprintf(VW.name, sizeof(VW.name), "%s", base_name(from));
    ready();
}

#define OTHERS "docx odt rtf md markdown html htm txt text log xlsx ods csv tsv pptx odp epub"

void vw_open(const char *path) {
    char full[PATH_MAX];
    if (making.state || VW.job.state) return;
    if (VW.e && pe_dirty(VW.e)) {  // this window is in use
        launch(sfmt("viewer %s", shell_quote(path)));
        return;
    }
    if (!realpath(path, full)) snprintf(full, sizeof(full), "%s", path);
    if (ext_in(full, OTHERS)) {
        vw_leave();
        snprintf(VW.made_from, sizeof(VW.made_from), "%s", full);
        snprintf(made_path, sizeof(made_path), "/tmp/vectra-%d-%d.pdf", getpid(), (int)(now_s() * 10) % 100000);
        if (headless) make_run(&making), make_done(&making);
        else task_start(&making, make_run, make_done, NULL);
        return;
    }
    if (ext_in(full, "png jpg jpeg jfif gif bmp webp tif tiff ico svg psd tga ppm qoi wmf emf")) {
        vw_leave();
        if (vw_new(595, 842))
            vw_insert(full, 0), pv_hold(), pe_delete(VW.e, (int[]){ 1 }, 1), pv_go(), vw_did(-1), vw_refresh();
        return;
    }
    struct pdoc *e = pe_open(full, err, sizeof(err));
    if (!e) {
        say(err, true);
        return;
    }
    vw_leave();
    VW.e = e;
    snprintf(VW.path, sizeof(VW.path), "%s", full), snprintf(VW.name, sizeof(VW.name), "%s", base_name(full));
    *pw = 0, pw_bad = false;
    if (!e->src[0].d->locked) ready();
}

bool vw_new(float w, float h) {
    char p[64];
    snprintf(p, sizeof(p), "/tmp/vectra-new-%d.pdf", getpid());
    char *o;
    size_t l;
    long at[4];
    FILE *f = open_memstream(&o, &l);
    fprintf(f, "%%PDF-1.7\n"), fflush(f), at[1] = l;
    fprintf(f, "1 0 obj\n<</Type/Catalog/Pages 2 0 R>>\nendobj\n"), fflush(f), at[2] = l;
    fprintf(f, "2 0 obj\n<</Type/Pages/Kids[3 0 R]/Count 1>>\nendobj\n"), fflush(f), at[3] = l;
    fprintf(f, "3 0 obj\n<</Type/Page/Parent 2 0 R/MediaBox[0 0 %g %g]/Resources<<>>>>\nendobj\n", w, h), fflush(f);
    long x = l;
    fprintf(f, "xref\n0 4\n0000000000 65535 f \n");
    for (int i = 1; i < 4; i++) fprintf(f, "%010ld 00000 n \n", at[i]);
    fprintf(f, "trailer\n<</Size 4/Root 1 0 R>>\nstartxref\n%ld\n%%%%EOF\n", x);
    fclose(f);
    int bad = write_file(p, o, l);
    free(o);
    struct pdoc *e = bad ? NULL : pe_open(p, err, sizeof(err));
    unlink(p);
    if (!e) return say(bad ? "There is no room in /tmp" : err, true), false;
    vw_leave();
    VW.e = e;
    snprintf(VW.name, sizeof(VW.name), "New document.pdf");
    ready();
    return true;
}

void vw_insert(const char *path, int at) {  // another file, or a picture as a page of its own
    pv_hold();
    int n = VW.e->npg;
    bool ok = false;
    *err = 0;
    if (ext_in(path, "png jpg jpeg jfif gif bmp webp tif tiff ico svg psd tga ppm qoi wmf emf")) {
        size_t len;
        const void *p = file_map(path, &len);
        int w = 0, h = 0;
        ok = p && image_size(p, len, &w, &h) && w > 0 && h > 0;
        if (p) file_unmap(p, len);
        if (ok) {
            float k = MIN(595.f / MIN(w, h), 842.f / MAX(w, h)), pwid = w * k, phei = h * k;
            pe_step(VW.e, "Insert a picture"), pe_blank(VW.e, at, pwid, phei);
            int pw_, ph_, num = pe_picture(VW.e, VW.e->pg[at].src, path, &pw_, &ph_, err, sizeof(err));
            char ops[100], ref[24];
            snprintf(ops, sizeof(ops), "q %.3f 0 0 %.3f 0 0 cm /VxIm Do Q", pwid, phei),
                snprintf(ref, sizeof(ref), "%d 0 R", num);
            if (num) pe_overlay(VW.e, at, ops, strlen(ops), (const char *const[]){ "XObject", "VxIm", ref }, 1, false);
            ok = num != 0;
        } else snprintf(err, sizeof(err), "This picture cannot be read");
    } else {
        char made[PATH_MAX] = "";
        if (ext_in(path, OTHERS)) {
            int st = 0;
            snprintf(made, sizeof(made), "/tmp/vectra-in-%d.pdf", getpid());
            char *o = run_capture((const char *const[]){ "converter", "--to", "pdf", "--out", made, path, NULL }, &st);
            if (st) snprintf(err, sizeof(err), "%s", o && *o ? o : "This document cannot be read");
            free(o);
        }
        int src = *err ? -1 : pe_add(VW.e, *made ? made : path, err, sizeof(err));
        if (*made) unlink(made);
        if (src >= 0 && VW.e->src[src].d->locked)
            snprintf(err, sizeof(err),
                "This file is locked with a password. Open it, save a copy without one, and take that"),
                src = -1;
        if (src >= 0) pe_step(VW.e, "Insert a file"), pe_insert(VW.e, at, src, NULL, 0), ok = true;
    }
    n = VW.e->npg - n;
    pv_go();
    if (!ok) say(*err ? err : "This file cannot be read", true);
    else say(sfmt("%d page%s inserted", n, n == 1 ? "" : "s"), false);
    vw_refresh(), vw_did(-1);
}

// ---- writing files
// ---------------------------------------------------------------------------------------------------------
static struct {
    char path[PATH_MAX], user[128], owner[128];
    struct pmade how;
    int *list;
    volatile int done;
    volatile bool stop;
    bool main_, ok;
} SV;

static void save_run(struct task *t) {
    (void)t;
    pv_lock();
    SV.ok = pe_save(VW.e, SV.path, &SV.how, err, sizeof(err));
    pv_unlock();
}

static void save_done(struct task *t) {
    (void)t;
    free(SV.list), SV.list = NULL;
    if (VW.after) VW.after();
    if (!SV.ok) {
        if (!SV.stop) say(sfmt("Could not save: %s", err), true);
        VW.leaving = false;
        return;
    }
    if (SV.main_) {
        VW.e->saved = VW.e->at;
        snprintf(VW.path, sizeof(VW.path), "%s", SV.path), snprintf(VW.name, sizeof(VW.name), "%s", base_name(SV.path)),
            *VW.made_from = 0;
        remember();
        if (VW.leaving) {
            VW.leaving = false;
            vw_close(false);
            return;
        }
    }
    struct stat s;
    say(sfmt("Saved “%s”%s", base_name(SV.path), stat(SV.path, &s) ? "" : sfmt(", %s", size_str(s.st_size))), false);
}

void vw_save(const char *path, const struct pmade *how, bool main_) {
    if (VW.job.state) return;
    static const struct pmade NONE;
    SV.how = how ? *how : NONE;
    snprintf(SV.path, sizeof(SV.path), "%s", path);
    if (!ext_in(path, "pdf")) snprintf(SV.path, sizeof(SV.path), "%.4000s.pdf", path);
    if (SV.how.user) snprintf(SV.user, sizeof(SV.user), "%s", SV.how.user), SV.how.user = SV.user;
    if (SV.how.owner) snprintf(SV.owner, sizeof(SV.owner), "%s", SV.how.owner), SV.how.owner = SV.owner;
    SV.list = NULL;
    if (SV.how.list) {
        SV.list = malloc((SV.how.n + 1) * sizeof(int));
        if (!SV.list) abort();
        SV.how.list = memcpy(SV.list, SV.how.list, SV.how.n * sizeof(int));
    }
    SV.done = 0, SV.stop = false, SV.how.done = &SV.done, SV.how.stop = &SV.stop, SV.main_ = main_;
    VW.job_name = "Saving";
    if (headless) save_run(&VW.job), save_done(&VW.job);
    else task_start(&VW.job, save_run, save_done, NULL);
}

void vw_pick(int what, const char *title_, const char *exts, bool save, const char *name) {
    VW.pick_for = what;
    VW.pick = (struct picker){ .open = true, .save = save, .title = title_, .exts = exts };
    if (what == FOR_EXPORT) VW.pick.dirs = true;
    if (*VW.path || *VW.made_from) {
        snprintf(VW.pick.dir, sizeof(VW.pick.dir), "%s", *VW.path ? VW.path : VW.made_from);
        char *s = strrchr(VW.pick.dir, '/');
        if (s) s[s == VW.pick.dir] = 0;
    }
    if (name) snprintf(VW.pick.name, sizeof(VW.pick.name), "%s", name);
}

static const char *stem(const char *end) {
    static char b[300];
    snprintf(b, sizeof(b), "%s", VW.name);
    char *p = strrchr(b, '.');
    if (p && p > b) *p = 0;
    snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s", end);
    return b;
}

static void save(void) {
    if (*VW.path) vw_save(VW.path, NULL, true);
    else vw_pick(FOR_SAVE, "Save the PDF file", "pdf", true, stem(".pdf"));
}

static bool window_goes;  // not only the document

void vw_close(bool keep) {
    if (keep) {
        VW.leaving = true;
        return save();
    }
    if (window_goes) win_close(VW.win);
    else vw_leave();
}

static bool may_close(void *d) {
    (void)d;
    if (VW.job.state) return false;
    if (VW.e && !VW.e->src[0].d->locked && pe_dirty(VW.e)) {
        VW.ask = ASK_CLOSE, window_goes = true;
        return false;
    }
    return true;
}

// ---- where the pages are
// ---------------------------------------------------------------------------------------------------
static float snap(const struct ui *u, float v) { return roundf(v * u->c->s) / u->c->s; }

static int row_of(int i, int *n) {  // the first page of a row, and how many there are
    int a = i, k = 1;
    if (VW.cols == 2) {
        if (!VW.cover) a = i & ~1, k = 2;
        else if (i) a = ((i - 1) & ~1) + 1, k = 2;
    }
    *n = MIN(k, VW.npg - a);
    return a;
}

static void arrange(struct rect v) {
    enum { GAP = 12, PAD = 14 };
    float most = 1, high = 1, two = 0;
    for (int i = 0, n; i < VW.npg; i += n) {
        row_of(i, &n);
        float w = 0, h = 0;
        for (int k = 0; k < n; k++) w += VW.pg[i + k].w, h = MAX(h, VW.pg[i + k].h);
        if (VW.cols == 2 && VW.cover && !i) w *= 2;
        if (w > most) most = w;
        if (VW.cur >= i && VW.cur < i + n) high = h, two = w;
    }
    float room = v.w - 2 * PAD - (VW.cols - 1) * GAP - 6;
    if (VW.fit == FIT_WIDTH) VW.z = room / most;
    if (VW.fit == FIT_PAGE) VW.z = MIN(room / MAX(two, 1), (v.h - 2 * PAD) / high);
    VW.z = clampf(VW.z, .06f, 16);
    float y = PAD;
    VW.wide = most * VW.z + 2 * PAD + (VW.cols - 1) * GAP;
    for (int i = 0, n; i < VW.npg; i += n) {
        row_of(i, &n);
        float w = (n - 1) * GAP, h = 0;
        for (int k = 0; k < n; k++) w += VW.pg[i + k].w * VW.z, h = MAX(h, VW.pg[i + k].h * VW.z);
        float x = (VW.wide - w) / 2;
        if (VW.cols == 2 && n == 1 && VW.npg > 1)
            x = VW.wide / 2 + (VW.cover && !i ? GAP / 2 : -GAP / 2 - w);  // like an open book
        for (int k = 0; k < n; k++)
            VW.pg[i + k].x = x, VW.pg[i + k].y = y + (h - VW.pg[i + k].h * VW.z) / 2, x += VW.pg[i + k].w * VW.z + GAP;
        y += h + GAP;
    }
    VW.tall = y - GAP + PAD;
}

static float left(void) { return VW.wide < VW.view.w ? (VW.view.w - VW.wide) / 2 : -VW.sx; }

static struct rect on_screen(const struct ui *u, int i) {
    return R(snap(u, VW.view.x + left() + VW.pg[i].x), snap(u, VW.view.y - floorf(VW.sc.y + .5f) + VW.pg[i].y),
        VW.pg[i].w * VW.z, VW.pg[i].h * VW.z);
}

static int page_near(float y) {  // by the height in the long sheet
    int a = 0, z = VW.npg - 1;
    while (a < z) {
        int m = (a + z) / 2;
        if (VW.pg[m].y + VW.pg[m].h * VW.z < y) a = m + 1;
        else z = m;
    }
    return a;
}

static bool point(
    const struct ui *u, float mx, float my, int *page, float *x, float *y) {  // in points; false: beside of the pages
    int i = page_near(my - VW.view.y + VW.sc.y), best = i;
    float far = 1e9f;
    bool in = false;
    for (int k = i; k < MIN(i + 2, VW.npg); k++) {
        struct rect r = on_screen(u, k);
        float dx = MAX(MAX(r.x - mx, mx - r.x - r.w), 0), dy = MAX(MAX(r.y - my, my - r.y - r.h), 0);
        if (dx + dy < far) far = dx + dy, best = k, in = dx + dy <= 0;
    }
    if (!VW.npg) return false;
    struct rect r = on_screen(u, best);
    *page = best, *x = (mx - r.x) / VW.z, *y = (my - r.y) / VW.z;
    return in;
}

static void zoom_to(float z, float ax, float ay) {  // the point ax, ay of the view stays where it is
    if (!VW.npg) return;
    float y = VW.sc.y + ay, x = ax - left();
    int i = page_near(y);
    float py = (y - VW.pg[i].y) / VW.z, px = (x - VW.pg[i].x) / VW.z;
    VW.fit = FIT_NOT, VW.z = clampf(z, .06f, 16);
    arrange(VW.view);
    VW.sc.h = VW.tall;
    VW.sc.y = VW.sc.to = clampf(VW.pg[i].y + py * VW.z - ay, 0, MAX(0, VW.tall - VW.view.h));
    VW.sx = clampf(VW.pg[i].x + px * VW.z - ax, 0, MAX(0, VW.wide - VW.view.w));
}

static void fit_to(int how) {
    int i = VW.cur;
    VW.fit = how;
    if (VW.view.w > 0) arrange(VW.view), VW.sc.y = VW.sc.to = MAX(0, VW.pg[i].y - 8), VW.sx = 0;
    prefs_keep();
}

static void trail_add(void) {
    ntrail = trail_at;
    if (ntrail == LEN(trail)) memmove(trail, trail + 1, sizeof(trail) - sizeof(*trail)), ntrail--;
    trail[ntrail++] = (struct place_){ VW.cur, (VW.sc.y - VW.pg[VW.cur].y) / VW.z };
    trail_at = ntrail;
}

static void trail_go(int by) {
    if (by < 0 && trail_at > 0) {
        if (trail_at == ntrail && ntrail < LEN(trail))
            trail[ntrail++] = (struct place_){ VW.cur, (VW.sc.y - VW.pg[VW.cur].y) / VW.z };
        trail_at--;
    } else if (by > 0 && trail_at + 1 < ntrail) trail_at++;
    else return;
    struct place_ t = trail[trail_at];
    if (t.page < VW.npg) VW.sc.to = MAX(0, VW.pg[t.page].y + t.y * VW.z);
}

static struct {
    int page;
    float x, y;
} want_ = { -1, 0, 0 };

void vw_go(int page, float x, float y) {
    if (!VW.npg) return;
    page = CLAMP(page, 0, VW.npg - 1);
    want_.page = page, want_.x = x, want_.y = y;
    VW.cur = page;
}

static void go_now(void) {  // when the place of the pages is known
    if (want_.page < 0 || want_.page >= VW.npg) return;
    const struct vpage *p = &VW.pg[want_.page];
    float to = p->y + (want_.y > 0 ? want_.y * VW.z - VW.view.h * .12f : -8);
    if (fabsf(to - VW.sc.y) > 4 * VW.view.h)
        VW.sc.y = clampf(
            to + (to > VW.sc.y ? -200 : 200), 0, MAX(0, VW.tall - VW.view.h));  // do not fly over a hundred pages
    VW.sc.h = VW.tall, VW.sc.to = clampf(to, 0, MAX(0, VW.tall - VW.view.h));
    if (want_.y > 0) {
        float x = p->x + want_.x * VW.z;
        if (x < VW.sx + 20 || x > VW.sx + VW.view.w - 60)
            VW.sx = clampf(x - VW.view.w * .3f, 0, MAX(0, VW.wide - VW.view.w));
    }
    want_.page = -1;
}

// ---- notes
// -----------------------------------------------------------------------------------------------------------------
struct rect vw_rect(const struct vinfo *f, const float *r) {
    float o[4];
    mat_box(f->m, r, o);
    return R(o[0], o[1], o[2] - o[0], o[3] - o[1]);
}

static void to_page(const struct vinfo *f, struct rect r, float *o) {
    mat_box(f->back, (float[]){ r.x, r.y, r.x + r.w, r.y + r.h }, o);
}

void vw_rgb(struct text *t, const char *key, u32 c) {
    tx_f(t, "/%s[%.3f %.3f %.3f]", key, (c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f);
}

static void open_dict(struct text *t, const char *kind, const float *r) {
    tx_f(t, "<</Subtype/%s/F 4/Rect[%.2f %.2f %.2f %.2f]", kind, r[0], r[1], r[2], r[3]);
    if (*VW.author) tx_f(t, "/T "), tx_say(t, VW.author);
}

static int add_note(int page, struct text *t, const char *label_) {
    tx_f(t, ">>");
    pv_hold();
    pe_step(VW.e, label_);
    int num = pe_note_add(VW.e, page, t->s, t->n);
    pv_go();
    free(t->s);
    vw_did(page);
    return num;
}

static const struct pnote *note_of(int page, int num) {
    const struct vinfo *f = num ? vw_info(page) : NULL;
    for (int i = 0; f && i < f->nn; i++)
        if (f->n[i].num == num) return &f->n[i];
    return NULL;
}

static const struct pnote *note_at(int page, float x, float y) {  // the smallest one there
    const struct vinfo *f = vw_info(page);
    const struct pnote *best = NULL;
    float least = 1e18f, more = 3 / VW.z;
    for (int i = 0; f && i < f->nn; i++) {
        struct rect r = inset(vw_rect(f, f->n[i].r), -more);
        if (!strcmp(f->n[i].kind, "Text")) r.w = MAX(r.w, 20), r.h = MAX(r.h, 20);
        if (inside(r, x, y) && r.w * r.h <= least) least = r.w * r.h, best = &f->n[i];
    }
    return best;
}

static int own_note(int page, const struct pnote *n) {  // its object; notes that stand in the list itself get one
    if (n->num) return n->num;
    pv_hold(), pe_step(VW.e, "Change a note");
    int num = pe_note_own(VW.e, page, n->at);
    pv_go();
    return num;
}

static void remove_note(int page, int num) {
    pv_hold(), pe_step(VW.e, "Delete a note"), pe_note_delete(VW.e, page, num), pv_go();
    if (VW.note == num) vw_note(0, 0);
    vw_did(page);
}

static void order(int *p0, int *i0, int *p1, int *i1) {
    bool swap = Q.p0 > Q.p1 || (Q.p0 == Q.p1 && Q.i0 > Q.i1);
    *p0 = swap ? Q.p1 : Q.p0, *i0 = swap ? Q.i1 : Q.i0, *p1 = swap ? Q.p0 : Q.p1, *i1 = swap ? Q.i0 : Q.i1;
}

static bool chosen(int page, const struct ptext *t, int *a, int *b) {  // which letters of a page
    int p0, i0, p1, i1;
    if (!Q.on) return false;
    order(&p0, &i0, &p1, &i1);
    if (page < p0 || page > p1 || !t) return false;
    *a = page == p0 ? MIN(i0, t->n) : 0, *b = page == p1 ? MIN(i1, t->n) : t->n;
    return *a < *b;
}

static char *chosen_text(void) {
    struct text o = { 0 };
    int p0, i0, p1, i1, a, b;
    order(&p0, &i0, &p1, &i1);
    for (int p = p0; Q.on && p <= p1; p++) {
        const struct ptext *t = pv_text_now(p);
        if (p > p0) tx_add(&o, "\n", 1);
        if (chosen(p, t, &a, &b)) pt_copy(t, a, b, &o);
    }
    tx_add(&o, "", 1);
    return o.s;
}

static void copy_text(void) {
    if (!Q.on || !vw_may(PD_COPY)) return;
    char *s = chosen_text();
    if (*s) clipboard_set(s, strlen(s)), say("Copied", false);
    free(s);
}

static void mark_text(const char *kind, u32 rgb, const char *words) {  // a mark over the chosen text
    int p0, i0, p1, i1, a, b, last = 0, on = 0;
    if (!Q.on || !vw_may(PD_NOTES)) return;
    order(&p0, &i0, &p1, &i1);
    pv_hold();
    pe_step(VW.e, !strcmp(kind, "Highlight") ? "Highlight" : !strcmp(kind, "Underline") ? "Underline" : "Strike out");
    for (int p = p0; p <= p1; p++) {
        const struct ptext *t = pv_text_now(p);
        if (!chosen(p, t, &a, &b)) continue;
        const struct vinfo *f = vw_info(p);
        float (*q)[8] = malloc(400 * sizeof(*q));
        if (!q || !f) abort();
        int n = pt_boxes(t, a, b, q, 400);
        float r[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
        struct text d = { 0 }, k = { 0 };
        for (int i = 0; i < n; i++)
            for (int j = 0; j < 4; j++) {
                float x, y;
                mat_pt(f->back, q[i][2 * j], q[i][2 * j + 1], &x, &y);
                tx_f(&k, "%.2f %.2f ", x, y);
                r[0] = MIN(r[0], x), r[1] = MIN(r[1], y), r[2] = MAX(r[2], x), r[3] = MAX(r[3], y);
            }
        free(q);
        if (n) {
            open_dict(&d, kind, r), vw_rgb(&d, "C", rgb), tx_f(&d, "/QuadPoints["), tx_add(&d, k.s, k.n), tx_f(&d, "]");
            if (words && p == p0) tx_f(&d, "/Contents "), tx_say(&d, words);
            tx_f(&d, ">>");
            last = pe_note_add(VW.e, p, d.s, d.n), on = p;
            pv_change(p);
        }
        free(d.s), free(k.s);
    }
    pv_go();
    Q.on = false;
    if (words && last) vw_note(on, last), vw_card_take();
    all_dirty();
}

static void add_shape(int page, float x0, float y0, float x1, float y1) {
    const struct vinfo *f = vw_info(page);
    const struct style *s = &ST[VW.tool];
    struct text d = { 0 };
    float r[4], a[2], b[2], w = s->w;
    if (!f) return;
    bool line_ = VW.tool == TL_LINE || VW.tool == TL_ARROW;
    if (hypotf(x1 - x0, y1 - y0) * VW.z < 4) x1 = x0 + (line_ ? 120 : 100), y1 = y0 + (line_ ? 0 : 60);
    mat_pt(f->back, x0, y0, a, a + 1), mat_pt(f->back, x1, y1, b, b + 1);
    r[0] = MIN(a[0], b[0]), r[1] = MIN(a[1], b[1]), r[2] = MAX(a[0], b[0]), r[3] = MAX(a[1], b[1]);
    if (line_) r[0] -= w * 3, r[1] -= w * 3, r[2] += w * 3, r[3] += w * 3;
    open_dict(&d, line_ ? "Line" : VW.tool == TL_BOX ? "Square" : "Circle", r);
    vw_rgb(&d, "C", s->rgb), tx_f(&d, "/BS<</W %.1f>>/CA %.2f", w, s->op);
    if (line_) tx_f(&d, "/L[%.2f %.2f %.2f %.2f]", a[0], a[1], b[0], b[1]);
    if (VW.tool == TL_ARROW) tx_f(&d, "/LE[/None/ClosedArrow]"), vw_rgb(&d, "IC", s->rgb);
    int num = add_note(page, &d, "Draw a shape");
    vw_note(page, num);
}

static void add_ink(int page) {
    const struct vinfo *f = vw_info(page);
    const struct style *s = &ST[TL_PEN];
    struct text d = { 0 }, k = { 0 };
    float r[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
    if (!f || !nink) return;
    if (nink == 1) ink = realloc(ink, 2 * sizeof(*ink)), ink[1] = ink[0], ink[1].x += .1f, nink = 2;
    float lx = 1e9f, ly = 1e9f;
    for (int i = 0; i < nink; i++) {
        if (i && i < nink - 1 && hypotf(ink[i].x - lx, ink[i].y - ly) < .7f) continue;
        lx = ink[i].x, ly = ink[i].y;
        float x, y;
        mat_pt(f->back, lx, ly, &x, &y);
        tx_f(&k, "%.2f %.2f ", x, y);
        r[0] = MIN(r[0], x), r[1] = MIN(r[1], y), r[2] = MAX(r[2], x), r[3] = MAX(r[3], y);
    }
    for (int i = 0; i < 4; i++) r[i] += i < 2 ? -s->w : s->w;
    open_dict(&d, "Ink", r), vw_rgb(&d, "C", s->rgb);
    tx_f(&d, "/BS<</W %.1f>>/CA %.2f/InkList[[", s->w, s->op), tx_add(&d, k.s, k.n), tx_f(&d, "]]");
    free(k.s);
    add_note(page, &d, "Draw");
    nink = 0;
}

static void add_words(int page, float x, float y) {  // a box to write in
    const struct vinfo *f = vw_info(page);
    const struct style *s = &ST[TL_TEXT];
    struct text d = { 0 };
    float r[4];
    if (!f) return;
    to_page(f, R(x, y - s->w * .7f, MIN(200, MAX(60, f->w - x - 10)), s->w * 1.17f + 8), r);
    open_dict(&d, "FreeText", r);
    tx_f(&d, "/DA(%.3f %.3f %.3f rg /Helv %.1f Tf)/BS<</W 0>>/Contents()", (s->rgb >> 16 & 255) / 255.f,
        (s->rgb >> 8 & 255) / 255.f, (s->rgb & 255) / 255.f, s->w);
    if (f->turn) tx_f(&d, "/Rotate %d", f->turn);
    int num = add_note(page, &d, "Write");
    vw_note(page, num), vw_card_take();
}

static void add_sticker(int page, float x, float y) {
    const struct vinfo *f = vw_info(page);
    struct text d = { 0 };
    float r[4];
    if (!f) return;
    to_page(f, R(x - 10, y - 10, 20, 20), r);
    open_dict(&d, "Text", r), vw_rgb(&d, "C", ST[TL_NOTE].rgb), tx_f(&d, "/Name/Comment/Contents()");
    int num = add_note(page, &d, "Add a note");
    vw_note(page, num), vw_card_take();
}

static void add_stamp(int page, float x, float y) {
    const struct vinfo *f = vw_info(page);
    const char *s = vw_stamp();
    struct text d = { 0 };
    float r[4], w = clampf(strlen(s) * 13 + 30, 90, 300);
    if (!f) return;
    to_page(f, R(x - w / 2, y - 19, w, 38), r);
    open_dict(&d, "Stamp", r), vw_rgb(&d, "C", ST[TL_STAMP].rgb), tx_f(&d, "/Name"), tx_name(&d, s);
    if (f->turn) tx_f(&d, "/Rotate %d", f->turn);
    int num = add_note(page, &d, "Stamp");
    vw_note(page, num);
}

static void add_sign(int page, float x, float y) {
    const struct vinfo *f = vw_info(page);
    const struct vsign *s = vw_sign();
    struct text d = { 0 }, k = { 0 };
    float r[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
    if (!f || !s) return;
    float w = 150, z = w / s->w;
    bool open = false;
    for (int i = 0; i < s->n; i++) {
        if (s->p[i].x < 0) {
            if (open) tx_f(&k, "]"), open = false;
            continue;
        }
        float px, py;
        mat_pt(f->back, x - w / 2 + s->p[i].x * z, y - s->h * z / 2 + s->p[i].y * z, &px, &py);
        if (!open) tx_f(&k, "["), open = true;
        tx_f(&k, "%.2f %.2f ", px, py);
        r[0] = MIN(r[0], px), r[1] = MIN(r[1], py), r[2] = MAX(r[2], px), r[3] = MAX(r[3], py);
    }
    if (open) tx_f(&k, "]");
    for (int i = 0; i < 4; i++) r[i] += i < 2 ? -2 : 2;
    open_dict(&d, "Ink", r), vw_rgb(&d, "C", ST[TL_SIGN].rgb), tx_f(&d, "/BS<</W 1.4>>/InkList["), tx_add(&d, k.s, k.n),
        tx_f(&d, "]");
    free(k.s);
    int num = add_note(page, &d, "Sign");
    vw_note(page, num), vw_tool(TL_SELECT);
}

static void add_picture(int page, struct rect at) {
    const struct vinfo *f = vw_info(page);
    if (!f || !*pic_path) return;
    int w = 0, h = 0, num, note = 0;
    pv_hold();
    pe_step(VW.e, "Insert a picture");
    num = pe_picture(VW.e, VW.e->pg[page].src, pic_path, &w, &h, err, sizeof(err));
    if (num) {
        if (at.w < 8 || at.h < 8) {  // only a click
            float k = MIN(220.f / w, 220.f / h);
            at = R(at.x - w * k / 2, at.y - h * k / 2, w * k, h * k);
        } else {
            float k = MIN(at.w / w, at.h / h);
            at = R(at.x + (at.w - w * k) / 2, at.y + (at.h - h * k) / 2, w * k, h * k);
        }
        float r[4], W, H;
        to_page(f, at, r), W = r[2] - r[0], H = r[3] - r[1];
        static const float T[4][6] = { { 1, 0, 0, 1, 0, 0 }, { 0, 1, -1, 0, 1, 0 }, { -1, 0, 0, -1, 1, 1 },
            { 0, -1, 1, 0, 0, 1 } };  // upright on a turned page
        const float *q = T[f->turn / 90 & 3];
        struct text d = { 0 }, o = { 0 }, c = { 0 };
        tx_f(&d, "<</Type/XObject/Subtype/Form/BBox[%.2f %.2f %.2f %.2f]/Resources<</XObject<</Im0 %d 0 R>>>>>>", r[0],
            r[1], r[2], r[3], num);
        tx_f(&c, "q %.3f 0 0 %.3f %.3f %.3f cm %g %g %g %g %g %g cm /Im0 Do Q", W, H, r[0], r[1], q[0], q[1], q[2],
            q[3], q[4], q[5]);
        int form = pe_new(VW.e, VW.e->pg[page].src, d.s, d.n, c.s, c.n);
        open_dict(&o, "Stamp", r), tx_f(&o, "/Name/Picture/AP<</N %d 0 R>>>>", form);
        note = pe_note_add(VW.e, page, o.s, o.n);
        free(d.s), free(c.s), free(o.s);
    }
    pv_go();
    if (!num) return say(*err ? err : "This picture cannot be read", true);
    vw_did(page), vw_note(page, note), vw_tool(TL_SELECT);
}

void vw_tool(int t) {
    VW.tool = t, D.what = 0, RT.b = 0;
    if (t != TL_SELECT) vw_note(0, 0), Q.on = false;
    if (t == TL_SIGN && !vw_sign()) VW.ask = ASK_SIGN;
    if (t == TL_STAMP) VW.ask = ASK_STAMP;
    if (t == TL_PICTURE)
        vw_pick(FOR_PICTURE, "Choose a picture",
            "png jpg jpeg jfif gif bmp webp tif tiff ico svg psd tga ppm qoi wmf emf", false, NULL);
    all_dirty();
}

static void undo(bool more) {
    pv_hold();
    const char *s = pe_undo(VW.e, more);
    pv_go();
    if (!s) return;
    say(sfmt("%s: %s", more ? "Done again" : "Taken back", s), false);
    vw_note(0, 0), FF.num = 0, RT.b = 0;
    vw_did(-1);
}

// ---- forms
// -----------------------------------------------------------------------------------------------------------------
static void fill_out(int page, const struct pfield *f, const char *value) {
    pv_hold(), pe_step(VW.e, "Fill in"), pe_fill(VW.e, page, f, value), pv_go();
    vw_did(page);
}

static void field_shut(bool keep) {
    if (!FF.num) return;
    const struct vinfo *f = vw_info(FF.page);
    for (int i = 0; keep && f && i < f->nf; i++) {
        if (f->f[i].num != FF.num) continue;
        size_t n;
        char *s = FF.many ? ed_text(&FF.e, &n) : FF.b;
        if (strcmp(s, f->f[i].value ? f->f[i].value : "")) fill_out(FF.page, &f->f[i], s);
        if (FF.many) free(s);
        break;
    }
    if (FF.many) ed_free(&FF.e);
    FF.num = 0;
}

static void field_open(int page, const struct pfield *f, bool click) {
    field_shut(true);
    if (f->fixed || !vw_may(PD_FILL)) return;
    if (f->kind == PF_CHECK || f->kind == PF_RADIO) {
        fill_out(page, f, f->on && f->kind == PF_CHECK ? "" : f->state);
        return;
    }
    if (f->kind == PF_BUTTON)
        return say("Buttons of forms run programs of the file. That is switched off here.", false);
    if (f->kind == PF_SIGN)
        return say(f->on ? "This field has been signed" : "Sign with the signature tool: it puts your handwriting here",
            false);
    FF.page = page, FF.num = f->num, FF.many = f->kind == PF_TEXT && f->many, FF.take = true, FF.open = click;
    snprintf(FF.b, sizeof(FF.b), "%s", f->value ? f->value : "");
    if (FF.many)
        ed_init(&FF.e), FF.e.nums = false, ed_set(&FF.e, FF.b, strlen(FF.b)), FF.e.wrap = true, FF.e.font = F_REG,
                        FF.e.plain = true;
}

static void next_field(int by) {
    int page = FF.page, num = FF.num;
    field_shut(true);
    for (int tries = 0; tries < 3 && page >= 0 && page < VW.npg; tries++) {
        const struct vinfo *f = vw_info(page);
        int at = by > 0 ? -1 : f ? f->nf : 0;
        for (int i = 0; f && num && i < f->nf; i++)
            if (f->f[i].num == num) at = i;
        for (int i = at + by; f && i >= 0 && i < f->nf; i += by)
            if (!f->f[i].fixed && (f->f[i].kind == PF_TEXT || f->f[i].kind == PF_COMBO)) {
                struct rect r = vw_rect(f, f->f[i].r);
                struct pfield g = f->f[i];
                float y = VW.pg[page].y + r.y * VW.z;
                if (y < VW.sc.y + 20 || y > VW.sc.y + VW.view.h - 60) vw_go(page, r.x, r.y);
                field_open(page, &g, false);
                return;
            }
        page += by, num = 0;
    }
}

static void field_box(struct ui *u) {  // the field that is being filled in, on top of the page
    const struct vinfo *f = FF.num ? vw_info(FF.page) : NULL;
    const struct pfield *p = NULL;
    for (int i = 0; f && i < f->nf; i++)
        if (f->f[i].num == FF.num) p = &f->f[i];
    if (!p) {
        FF.num = 0;
        return;
    }
    struct rect g = on_screen(u, FF.page), r = vw_rect(f, p->r);
    r = R(g.x + r.x * VW.z, g.y + r.y * VW.z, r.w * VW.z, r.h * VW.z);
    if (r.y + r.h < VW.view.y || r.y > VW.view.y + VW.view.h) return;
    r = R(r.x - 3, r.y - 3, MAX(r.w + 6, 90), MAX(r.h + 6, FF.many ? 70 : 30));
    if ((p->kind == PF_COMBO || p->kind == PF_LIST) && !FF.open) {  // reached with the Tab key
        int at = -1, by = 0;
        for (int i = 0; i < p->nopt; i++)
            if (!strcmp(p->opt[i], FF.b)) at = i;
        if (u->key && !u->key_used && !(u->mods & 15) && u->layer >= u->top_layer) {
            if (u->key == KEY_DOWN) by = 1;
            else if (u->key == KEY_UP) by = -1;
            if (by || u->key == KEY_ENTER || u->key == KEY_KPENTER || u->ch == ' ') {
                u->key_used = u->again = true;
                if (!by && u->ch != ' ') return next_field(1);
                if (!by) FF.open = true;
            }
        }
        if (by && p->nopt) snprintf(FF.b, sizeof(FF.b), "%s", p->opt[CLAMP(at + by, 0, p->nopt - 1)]);
        NOTE("choice\t%s", FF.b);
        if (ui_hit(u, ui_id(u, "choice", 0, 0), r) & H_CLICK) FF.open = true;
        shadow(u->c, r, 6, 14, 3, 0x50000000), round_fill(u->c, r, 6, T.card), round_line(u->c, r, 6, 1.5f, T.accent);
        icon(u->c, "chevron-down", R(r.x + r.w - 24, r.y + r.h / 2 - 8, 16, 16), T.dim);
        text_in(u->c, R(r.x + 9, r.y, r.w - 36, r.h), 0, F_REG, T.fs, FF.b, T.text);
        return;
    }
    if (p->kind == PF_COMBO || p->kind == PF_LIST) {
        bool open = true;
        float h = MIN(p->nopt * 28 + 30, 320);
        static struct scroll sc;
        struct rect q = popover(u, R(r.x, r.y, r.w, r.h), MAX(r.w, 180), h, &open), c = scroll_begin(u, q, &sc);
        char *got = NULL;
        for (int i = 0; i < p->nopt; i++) {
            struct rect k = R(c.x, c.y + i * 28, c.w - 8, 27);
            bool on = p->value && !strcmp(p->opt[i], p->value);
            if (list_row(u, k, p->opt[i], on) & H_CLICK) got = strdup(p->opt[i]);
            text_in(u->c, inset2(k, 10, 0), 0, on ? F_MED : F_REG, T.fs, p->opt[i], T.text);
        }
        scroll_end(u, q, &sc, p->nopt * 28);
        popover_end(u);
        if (got) {
            struct pfield y = *p;
            fill_out(FF.page, &y, got);
            free(got), FF.num = 0;
        } else if (!open) FF.num = 0;
        return;
    }
    // before the toolkit takes these keys for itself
    if (ui_key(u, 0, KEY_ESC)) return field_shut(false);
    if (u->key == KEY_TAB && !u->key_used && !(u->mods & (M_CTRL | M_ALT | M_SUPER)) && u->layer >= u->top_layer &&
        (!FF.many || u->mods & M_SHIFT)) {
        u->key_used = u->again = true;
        return next_field(u->mods & M_SHIFT ? -1 : 1);
    }
    shadow(u->c, r, 6, 14, 3, 0x50000000);
    if (FF.many) {
        round_fill(u->c, r, 6, T.card), round_line(u->c, r, 6, 1.5f, T.accent);
        FF.e.size = clampf((p->size > 0 ? p->size : 11) * VW.z, 11, 28);
        if (FF.take) u->focus = ptr_id(u, &FF.e), FF.take = false;
        if (ui_key(u, M_CTRL, KEY_ENTER)) return next_field(1);
        ed_view(u, inset(r, 4), &FF.e);
    } else {
        round_fill(u->c, r, 6, T.card);
        if (FF.take) u->focus = u->tb.id = 0;  // everything is chosen in the new field
        int limit = p->limit > 0 ? MIN(p->limit * 4 + 1, (int)sizeof(FF.b)) : (int)sizeof(FF.b);
        int k = textbox(u, r, FF.b, limit, p->tip ? p->tip : "", E_FOCUS | (p->secret ? E_PASSWORD : 0));
        if (p->limit > 0) {  // characters, not bytes
            int n = 0;
            char *s = FF.b;
            for (u32 cp; *s && n < p->limit; n++) s += utf8_get(s, &cp);
            *s = 0;
        }
        FF.take = false;
        if (k == 2) next_field(1);
    }
}

// ---- changing text that is on the page
// ----------------------------------------------------------------------------------------
static void retype_open(int page, float x, float y) {
    if (!vw_may(PD_EDIT)) return;
    const struct ptext *t = pv_text_now(page);
    int i = t ? pt_at(t, x, y, 6) : -1;
    if (i < 0 || !t->n) return say("There is no text here. Words in a scanned picture cannot be changed.", false);
    const struct pline *l = &t->l[pt_line(t, MIN(i, t->n - 1))];
    pv_hold();
    bool ok = pe_can_type(VW.e, page, t, l->a, l->a + l->n);
    pv_go();
    if (!ok)
        return say(l->rtl ? "Text that is written from right to left cannot be changed yet"
                          : "This text belongs to a drawing or a note and cannot be changed here",
            false);
    struct text o = { 0 };
    pt_copy(t, l->a, l->a + l->n, &o), tx_add(&o, "", 1);
    if (o.n > sizeof(RT.s)) say("This line is too long", true);
    else
        RT.page = page, RT.a = l->a, RT.b = l->a + l->n, RT.take = true, snprintf(RT.s, sizeof(RT.s), "%s", o.s),
        RT.s[strcspn(RT.s, "\n")] = 0;
    free(o.s);
}

static void retype(const char *s) {
    const struct ptext *t = pv_text_now(RT.page);
    pv_hold();
    pe_step(VW.e, "Change the text");
    bool ok = t && pe_retype(VW.e, RT.page, t, RT.a, RT.b, s, err, sizeof(err));
    pv_go();
    if (!ok) return say(err, true);
    vw_did(RT.page), RT.b = 0;
}

static void retype_box(struct ui *u) {
    const struct ptext *t = pv_text(RT.page);
    if (!RT.b || !t || RT.b > t->n) return;
    struct rect g = on_screen(u, RT.page), v = VW.view;
    const struct pline *l = &t->l[pt_line(t, RT.a)];
    struct rect r = R(g.x + l->x0 * VW.z, g.y + l->y0 * VW.z, (l->x1 - l->x0) * VW.z, (l->y1 - l->y0) * VW.z);
    round_line(u->c, inset(r, -3), 4, 1.5f, T.accent);
    float w = clampf(r.w + 60, 320, v.w - 24), x = clampf(r.x - 12, v.x + 12, v.x + v.w - w - 12), y = r.y + r.h + 10;
    if (y + 92 > v.y + v.h) y = r.y - 102;
    struct rect q = R(x, y, w, 92);
    ui_hit(u, ui_id(u, "retype", 0, 0), q);
    shadow(u->c, q, 10, 22, 6, 0x60000000), round_fill(u->c, q, 10, T.card), round_line(u->c, q, 10, 1, T.line);
    q = inset(q, 10);
    if (textbox(u, cut_top(&q, 32), RT.s, sizeof(RT.s), "Nothing: the line is deleted", E_FOCUS) == 2)
        return retype(RT.s);
    cut_top(&q, 8);
    if (button(u, cut_right(&q, 90), "Change", B_PRIMARY)) return retype(RT.s);
    cut_right(&q, 6);
    if (button(u, cut_right(&q, 80), "Cancel", 0) || ui_key(u, 0, KEY_ESC)) RT.b = 0;
    else if (button(u, cut_left(&q, 120), "trash|Delete line", B_GHOST)) retype("");
}

// ---- the pages
// --------------------------------------------------------------------------------------------------------------------
static void boxes(struct ui *u, struct rect g, const struct ptext *t, int a, int b, color col) {
    float (*q)[8] = malloc(300 * sizeof(*q));
    if (!q) return;
    int n = pt_boxes(t, a, b, q, 300);
    for (int i = 0; i < n; i++) {
        const float *p = q[i];
        if (fabsf(p[1] - p[3]) < .1f && fabsf(p[0] - p[4]) < .1f) {
            fill(u->c, R(g.x + p[0] * VW.z, g.y + p[1] * VW.z, (p[2] - p[0]) * VW.z, (p[5] - p[1]) * VW.z), col);
            continue;
        }
        p_begin(u->c);
        p_move(g.x + p[0] * VW.z, g.y + p[1] * VW.z), p_line(g.x + p[2] * VW.z, g.y + p[3] * VW.z),
            p_line(g.x + p[6] * VW.z, g.y + p[7] * VW.z), p_line(g.x + p[4] * VW.z, g.y + p[5] * VW.z);
        p_close(), p_fill(col);
    }
    free(q);
}

static struct rect note_box(const struct ui *u, int page, const struct pnote *n) {  // on the screen
    const struct vinfo *f = vw_info(page);
    struct rect g = on_screen(u, page), r = f ? vw_rect(f, n->r) : R(0, 0, 0, 0);
    if (!strcmp(n->kind, "Text")) r.w = MAX(r.w, 20), r.h = MAX(r.h, 20);
    return R(g.x + r.x * VW.z, g.y + r.y * VW.z, r.w * VW.z, r.h * VW.z);
}

static struct rect grip(struct rect r, int k) {
    return R(r.x + (k & 1 ? r.w : 0) - 5, r.y + (k & 2 ? r.h : 0) - 5, 10, 10);
}

static int found_at = -1;  // the match that was visited last
int vw_found(void) { return found_at; }

static void paper(struct ui *u, int i) {
    struct canvas *c = u->c;
    struct rect g = on_screen(u, i);
    int w, h;
    pv_size(VW.pg[i].w, VW.pg[i].h, VW.z * c->s, &w, &h);
    g.w = w / c->s, g.h = h / c->s;
    shadow(c, g, 1, 9, 2, T.dark ? 0x70000000 : 0x38000000);
    fill(c, g, VW.look == PV_NIGHT ? 0xFF1B1B1E : VW.look == PV_SEPIA ? 0xFFFAF0DA : 0xFFFFFFFF);
    pv_draw(c, g.x, g.y, i, VW.z * c->s);
    const struct vinfo *f = vw_info(i);
    const struct ptext *t = Q.on || VW.finding || VW.tool == TL_SELECT || VW.tool == TL_RETYPE || VW.tool == TL_MARK ||
            VW.tool == TL_UNDER || VW.tool == TL_STRIKE
        ? pv_text(i)
        : NULL;
    for (int k = 0; f && VW.tint && k < f->nf; k++) {  // fields can be seen
        const struct pfield *p = &f->f[k];
        struct rect r = vw_rect(f, p->r);
        if (!p->fixed && p->kind != PF_BUTTON)
            fill(c, R(g.x + r.x * VW.z, g.y + r.y * VW.z, r.w * VW.z, r.h * VW.z),
                p->needed && !(p->value && *p->value) && p->kind != PF_CHECK ? 0x28E04040 : 0x223B82F6);
    }
    if (VW.finding && t) {
        const struct phit *l;
        bool done;
        int n = pv_hits(&l, &done), a = 0, z = n;
        while (a < z) {  // the first one on this page
            int m = (a + z) / 2;
            if (l[m].page < i) a = m + 1;
            else z = m;
        }
        for (; a < n && l[a].page == i; a++)
            boxes(u, g, t, MIN(l[a].a, t->n), MIN(l[a].b, t->n), a == found_at ? 0x90FF8A00 : 0x70FFD400);
    }
    int a, b;
    if (chosen(i, t, &a, &b)) boxes(u, g, t, a, b, alpha(T.accent, .32f));
}

int vw_where(int page) {
    static int *at, n;
    static u32 news;
    static const struct pdoc *e;
    const struct pdfin *d = VW.e->src[0].d;
    if (e != VW.e || news != VW.e->news || !at) {
        int most = 0;
        for (int i = 0; i < d->npage; i++) most = MAX(most, d->page[i]);
        int *by = malloc((most + 1) * sizeof(*by));  // by the number of the object
        free(at), at = malloc(MAX(1, d->npage) * sizeof(*at)), n = d->npage, news = VW.e->news, e = VW.e;
        if (!by || !at) abort();
        memset(by, -1, (most + 1) * sizeof(*by));
        for (int i = VW.e->npg - 1; i >= 0; i--)
            if (!VW.e->pg[i].src && VW.e->pg[i].num <= most) by[VW.e->pg[i].num] = i;
        for (int i = 0; i < n; i++) at[i] = by[d->page[i]];
        free(by);
    }
    return page >= 0 && page < n ? at[page] : -1;
}

static void follow(const struct plink *l) {
    if (l->to.page >= 0) {
        int i = vw_where(l->to.page);
        if (i >= 0) trail_add(), vw_go(i, l->to.x, l->to.y);
        else say("This page is not in the document any more", false);
    } else if (l->url) {
        if (strncasecmp(l->url, "http://", 7) && strncasecmp(l->url, "https://", 8) && strncasecmp(l->url, "www.", 4))
            say(sfmt("The link leads to: %s", l->url), false);
        else launch(sfmt("browser %s", shell_quote(l->url)));
    }
}

static void shape_now(struct ui *u) {  // what is being drawn
    struct rect g = on_screen(u, D.page);
    const struct style *s = &ST[VW.tool];
    color col = alpha(RGB(s->rgb), s->op);
    float x0 = g.x + D.x0 * VW.z, y0 = g.y + D.y0 * VW.z, x1 = g.x + D.x1 * VW.z, y1 = g.y + D.y1 * VW.z,
          w = MAX(1, s->w * VW.z);
    struct rect r = R(MIN(x0, x1), MIN(y0, y1), fabsf(x1 - x0), fabsf(y1 - y0));
    if (VW.tool == TL_LINE || VW.tool == TL_ARROW) {
        line(u->c, x0, y0, x1, y1, w, col);
        float l = hypotf(x1 - x0, y1 - y0);
        if (VW.tool == TL_ARROW && l > 4) {
            float dx = (x1 - x0) / l * w * 4.5f, dy = (y1 - y0) / l * w * 4.5f;
            p_begin(u->c), p_move(x1, y1), p_line(x1 - dx - dy * .45f, y1 - dy + dx * .45f),
                p_line(x1 - dx + dy * .45f, y1 - dy - dx * .45f), p_close(), p_fill(col);
        }
    } else if (VW.tool == TL_OVAL)
        p_begin(u->c), p_arc(r.x + r.w / 2, r.y + r.h / 2, r.w / 2, r.h / 2, 0, 6.2832f), p_close(), p_stroke(w, col);
    else if (VW.tool == TL_BOX) round_line(u->c, r, 0, w, col);
    else if (VW.tool == TL_PICTURE) round_line(u->c, r, 0, 1, T.accent);
    else fill(u->c, r, alpha(RGB(s->rgb), .4f));
}

static void rub(int page, float x, float y) {
    const struct pnote *n = note_at(page, x, y);
    if (n) remove_note(page, own_note(page, n));
}

static void pages(struct ui *u, struct rect v) {
    static float vw_, vh_;
    if (VW.job.state) D.what = 0;
    if (VW.npg && (v.w != vw_ || v.h != vh_ || VW.view.x != v.x)) {  // another size: the same words stay at the top
        int i = page_near(VW.sc.y + 1);
        float at = VW.view.w > 0 && VW.z > 0 ? (VW.sc.y - VW.pg[i].y) / VW.z : 0;
        VW.view = v, arrange(v);
        if (vw_ > 0 && want_.page < 0)
            VW.sc.h = VW.tall, VW.sc.y = VW.sc.to = clampf(VW.pg[i].y + at * VW.z, 0, MAX(0, VW.tall - v.h));
        vw_ = v.w, vh_ = v.h;
    } else VW.view = v, arrange(v);
    go_now();
    bool over = inside(v, u->mx, u->my) && u->layer >= u->top_layer;
    if (over && u->wheel && u->mods & M_CTRL)
        zoom_to(VW.z * powf(1.13f, -u->wheel), u->mx - v.x, u->my - v.y), u->wheel = 0, u->again = true;
    if (over && (u->wheel_x || (u->wheel && u->mods & M_SHIFT))) {
        VW.sx += (u->wheel_x ? u->wheel_x : u->wheel) * 64;
        if (u->mods & M_SHIFT) u->wheel = 0;
        u->wheel_x = 0, u->again = true;
    }
    VW.sx = clampf(VW.sx, 0, MAX(0, VW.wide - v.w));
    fill(u->c, v, T.dark ? 0xFF17181C : 0xFFDDE0E6);
    u64 id = ui_id(u, "pages", 0, 0);
    int h = ui_hit(u, id, v), page = 0;
    float x = 0, y = 0;
    bool on = point(u, u->mx, u->my, &page, &x, &y);
    if (h & H_PRESS && u->focus && !FF.num) u->focus = 0;
    scroll_begin(u, v, &VW.sc);
    int first = page_near(VW.sc.y);
    if (VW.cols == 2 && first) first--;
    for (int i = first; i < VW.npg && VW.pg[i].y - VW.sc.y < v.h; i++) paper(u, i);
    // the page we are on
    if (want_.page < 0 && fabsf(VW.sc.to - VW.sc.y) < 40) {
        int k = page_near(VW.sc.y + v.h * .35f);
        if (VW.sc.y >= VW.tall - v.h - 2 && VW.npg > 1 && v.h < VW.tall) k = VW.npg - 1;
        if (VW.cols == 1 || (VW.cur != k && VW.cur != k + 1)) VW.cur = k;
    }

    // the note that is chosen
    const struct pnote *sel = VW.note ? note_of(VW.page_note, VW.note) : NULL;
    int hit_grip = -1;
    struct rect sr = R(0, 0, 0, 0);
    if (sel) {
        sr = note_box(u, VW.page_note, sel);
        if (D.what == DO_MOVE || D.what == DO_SIZE) {
            struct rect g = on_screen(u, D.page);
            sr = R(g.x + D.from.x * VW.z, g.y + D.from.y * VW.z, D.from.w * VW.z, D.from.h * VW.z);
        }
        round_line(u->c, inset(sr, -2), 2, 1.5f, T.accent);
        if (sel->movable && strcmp(sel->kind, "Text"))
            for (int k = 0; k < 4; k++) {
                struct rect q = grip(sr, k);
                if (over && inside(inset(q, -3), u->mx, u->my)) hit_grip = k;
                round_fill(u->c, q, 3, 0xFFFFFFFF), round_line(u->c, q, 3, 1.5f, T.accent);
            }
    }

    // what is under the pointer
    const struct pnote *n = NULL;
    const struct pfield *fd = NULL;
    const struct plink *lk = NULL;
    const struct vinfo *f = on && over ? vw_info(page) : NULL;
    bool sel_tool = VW.tool == TL_SELECT;
    const struct ptext *t = f ? pv_text(page) : NULL;
    int letter = t ? pt_at(t, x, y, 5) : -1;
    if (f && sel_tool) {
        n = note_at(page, x, y);
        for (int i = 0; i < f->nf; i++)
            if (inside(vw_rect(f, f->f[i].r), x, y)) fd = &f->f[i];
        for (int i = 0; i < f->nl; i++)
            if (inside(vw_rect(f, f->l[i].r), x, y)) lk = &f->l[i];
    }
    if (h & H_HOVER && !D.what) {
        u->cursor = VW.tool == TL_HAND ? CUR_MOVE
            : hit_grip >= 0            ? (hit_grip == 0 || hit_grip == 3 ? CUR_NWSE : CUR_NESW)
            : fd && !fd->fixed         ? CUR_HAND
            : n                        ? CUR_MOVE
            : lk                       ? CUR_HAND
            : (sel_tool || VW.tool == TL_RETYPE || VW.tool == TL_MARK || VW.tool == TL_UNDER || VW.tool == TL_STRIKE)
            ? (letter >= 0 ? CUR_TEXT : CUR_ARROW)
            : CUR_CROSS;
        if (lk && !n && !fd)
            tooltip(u, R(u->mx, u->my, 1, 16), lk->url ? lk->url : sfmt("Page %s", vw_label(lk->to.page)));
        else if (n && n->text && *n->text && !VW.note) tooltip(u, R(u->mx, u->my, 1, 16), n->text);
        else if (fd && fd->tip) tooltip(u, R(u->mx, u->my, 1, 16), fd->tip);
    }
    if (VW.tool == TL_RETYPE && t && letter >= 0 && !RT.b && over) {
        const struct pline *l = &t->l[pt_line(t, MIN(letter, t->n - 1))];
        struct rect g = on_screen(u, page);
        round_line(u->c,
            inset(R(g.x + l->x0 * VW.z, g.y + l->y0 * VW.z, (l->x1 - l->x0) * VW.z, (l->y1 - l->y0) * VW.z), -2), 3, 1,
            alpha(T.accent, .7f));
    }

    // presses
    static double dbl_at;
    static int dbl_line;
    if (h & H_PRESS) {
        field_shut(true);
        D.page = page, D.x0 = D.x1 = x, D.y0 = D.y1 = y, D.what = DO_NOTHING;
        bool marker = VW.tool == TL_MARK || VW.tool == TL_UNDER || VW.tool == TL_STRIKE;
        if (u->mods & M_ALT || VW.tool == TL_HAND || (!on && !sel)) D.what = DO_PAN, Q.on = false, vw_note(0, 0);
        else if (hit_grip >= 0)
            D.what = DO_SIZE, D.grip = hit_grip, D.page = VW.page_note, D.num = VW.note,
            D.from = vw_rect(vw_info(D.page), sel->r);
        else if (sel_tool && fd) {
            struct pfield g = *fd;
            vw_note(0, 0), Q.on = false, field_open(page, &g, true);
        } else if (sel_tool && n) {
            bool move = n->movable;
            struct rect r = vw_rect(f, n->r);
            int num = own_note(page, n);
            Q.on = false, vw_note(page, num);
            if (move && vw_may(PD_NOTES)) D.what = DO_MOVE, D.num = num, D.from = r;
        } else if (sel_tool && lk) D.what = DO_NOTHING, vw_note(0, 0);
        else if (sel_tool || marker) {
            const struct ptext *w = pv_text_now(page);
            int i = w ? pt_at(w, x, y, marker ? 12 : 8) : -1;
            vw_note(0, 0);
            if (i < 0 && marker && VW.tool == TL_MARK && vw_may(PD_NOTES))
                D.what = DO_SHAPE;  // a scanned page: a box will do
            else if (i < 0) D.what = DO_PAN, Q.on = false;
            else if (u->mods & M_SHIFT && Q.on) Q.p1 = page, Q.i1 = i, D.what = DO_TEXT;
            else {
                Q.on = false, Q.p0 = Q.p1 = page, Q.i0 = Q.i1 = i, D.what = DO_TEXT;
                if (u->dbl) {
                    pt_word(w, MIN(i, w->n - 1), &Q.i0, &Q.i1), Q.on = Q.i0 < Q.i1, D.what = 0, dbl_at = u->t,
                                                                dbl_line = i, Q.at = u->t;
                } else if (u->t - dbl_at < .4 && abs(i - dbl_line) < 40) {
                    const struct pline *l = &w->l[pt_line(w, MIN(i, w->n - 1))];
                    Q.i0 = l->a, Q.i1 = l->a + l->n, Q.on = true, D.what = 0, Q.at = u->t;
                }
            }
        } else if (VW.tool == TL_RETYPE) RT.b = 0, retype_open(page, x, y);
        else if (!vw_may(PD_NOTES)) D.what = 0;
        else if (VW.tool == TL_PEN) D.what = DO_PEN, nink = 0;
        else if (VW.tool == TL_ERASE) D.what = DO_RUB, rub(page, x, y);
        else if (VW.tool == TL_TEXT) add_words(page, x, y), vw_tool(TL_SELECT);
        else if (VW.tool == TL_NOTE) add_sticker(page, x, y), VW.tool = TL_SELECT;
        else if (VW.tool == TL_STAMP) add_stamp(page, x, y);
        else if (VW.tool == TL_SIGN) add_sign(page, x, y);
        else D.what = DO_SHAPE;
        u->again = true;
    }
    if (u->mpressed && over) D.what = DO_PAN;
    bool held = u->down || (D.what == DO_PAN && u->btn);
    if (D.what) {
        struct rect g = on_screen(u, D.page);
        float px = (u->mx - g.x) / VW.z, py = (u->my - g.y) / VW.z;  // may lie outside of the page
        if (D.what == DO_PAN) {
            u->cursor = CUR_MOVE;
            VW.sc.to = VW.sc.y = clampf(VW.sc.y - u->dy, 0, MAX(0, VW.tall - v.h)),
            VW.sx = clampf(VW.sx - u->dx, 0, MAX(0, VW.wide - v.w));
        } else if (D.what == DO_TEXT) {
            u->cursor = CUR_TEXT;
            const struct ptext *w = pv_text_now(page);
            int i = w ? pt_at(w, x, y, 1e6f) : -1;
            if (i >= 0) Q.p1 = page, Q.i1 = i, Q.on = Q.p0 != Q.p1 || Q.i0 != Q.i1, Q.drag = true;
            float out = u->my < v.y + 10 ? u->my - v.y - 10 : u->my > v.y + v.h - 10 ? u->my - v.y - v.h + 10 : 0;
            if (out && held)
                VW.sc.to = VW.sc.y = clampf(VW.sc.y + out * .4f, 0, MAX(0, VW.tall - v.h)), ui_wake(u, .03);
        } else if (D.what == DO_PEN) {
            px = clampf(px, 0, VW.pg[D.page].w), py = clampf(py, 0, VW.pg[D.page].h);
            if (!nink || ink[nink - 1].x != px || ink[nink - 1].y != py) {
                if (nink % 256 == 0 && !(ink = realloc(ink, (nink + 256) * sizeof(*ink)))) abort();
                ink[nink].x = px, ink[nink++].y = py;
            }
            p_begin(u->c);
            for (int i = 0; i < nink; i++)
                if (i) p_line(g.x + ink[i].x * VW.z, g.y + ink[i].y * VW.z);
                else p_move(g.x + ink[i].x * VW.z, g.y + ink[i].y * VW.z);
            p_stroke(MAX(1, ST[TL_PEN].w * VW.z), alpha(RGB(ST[TL_PEN].rgb), ST[TL_PEN].op));
        } else if (D.what == DO_SHAPE) {
            D.x1 = clampf(px, 0, VW.pg[D.page].w), D.y1 = clampf(py, 0, VW.pg[D.page].h);
            if (u->mods & M_SHIFT) {
                float dx = D.x1 - D.x0, dy = D.y1 - D.y0, m = MAX(fabsf(dx), fabsf(dy));
                if (VW.tool == TL_LINE || VW.tool == TL_ARROW) {
                    float a = roundf(atan2f(dy, dx) / (float)(M_PI / 4)) * (float)(M_PI / 4), l = hypotf(dx, dy);
                    D.x1 = D.x0 + cosf(a) * l, D.y1 = D.y0 + sinf(a) * l;
                } else D.x1 = D.x0 + copysignf(m, dx), D.y1 = D.y0 + copysignf(m, dy);
            }
            shape_now(u);
        } else if (D.what == DO_RUB) {
            u->cursor = CUR_CROSS;
            if (on && held && (u->dx || u->dy)) rub(page, x, y);
        } else if (sel && (D.what == DO_MOVE || D.what == DO_SIZE)) {
            struct rect r = vw_rect(vw_info(D.page), sel->r);
            float dx = px - D.x0, dy = py - D.y0;
            u->cursor = CUR_MOVE;
            if (D.what == DO_MOVE) r.x += dx, r.y += dy;
            else {
                float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h, k = r.h > 0 ? r.w / r.h : 1;
                if (D.grip & 1) x1 = MAX(x0 + 6, x1 + dx);
                else x0 = MIN(x1 - 6, x0 + dx);
                if (D.grip & 2) y1 = MAX(y0 + 6, y1 + dy);
                else y0 = MIN(y1 - 6, y0 + dy);
                if (sel->picture || u->mods & M_SHIFT) {  // pictures keep their shape
                    if (D.grip & 2) y1 = y0 + (x1 - x0) / k;
                    else y0 = y1 - (x1 - x0) / k;
                }
                r = R(x0, y0, x1 - x0, y1 - y0);
            }
            D.from = r;
            if (!held && (fabsf(dx) + fabsf(dy)) * VW.z > 2) {
                float o[4];
                to_page(vw_info(D.page), r, o);
                pv_hold(), pe_step(VW.e, D.what == DO_MOVE ? "Move" : "Change the size"),
                    pe_note_place(VW.e, D.page, D.num, o), pv_go();
                vw_did(D.page);
            }
        }
        if (!held) {
            if (D.what == DO_PEN) add_ink(D.page);
            else if (D.what == DO_SHAPE && VW.tool == TL_PICTURE)
                add_picture(D.page, R(MIN(D.x0, D.x1), MIN(D.y0, D.y1), fabsf(D.x1 - D.x0), fabsf(D.y1 - D.y0)));
            else if (D.what == DO_SHAPE && VW.tool == TL_MARK) {
                const struct vinfo *k = vw_info(D.page);
                struct rect r = R(MIN(D.x0, D.x1), MIN(D.y0, D.y1), fabsf(D.x1 - D.x0), fabsf(D.y1 - D.y0));
                if (k && r.w * VW.z > 4 && r.h * VW.z > 4) {
                    float o[4];
                    struct text d = { 0 };
                    to_page(k, r, o), open_dict(&d, "Highlight", o), vw_rgb(&d, "C", ST[TL_MARK].rgb);
                    tx_f(&d, "/QuadPoints[%.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f]", o[0], o[3], o[2], o[3], o[0], o[1],
                        o[2], o[1]);
                    add_note(D.page, &d, "Highlight");
                }
            } else if (D.what == DO_SHAPE)
                add_shape(D.page, D.x0, D.y0, D.x1, D.y1), vw_tool(TL_SELECT), u->again = true;
            else if (D.what == DO_TEXT) {
                Q.drag = false, Q.at = u->t;
                if (VW.tool == TL_MARK) mark_text("Highlight", ST[TL_MARK].rgb, NULL);
                else if (VW.tool == TL_UNDER) mark_text("Underline", ST[TL_UNDER].rgb, NULL);
                else if (VW.tool == TL_STRIKE) mark_text("StrikeOut", ST[TL_STRIKE].rgb, NULL);
            }
            D.what = 0, u->again = true;
        }
    }
    if (h & H_CLICK && sel_tool && lk && !n && !fd) follow(lk);
    if (h & H_RCLICK && on) {
        menu_page = page, menu_x = x, menu_y = y;
        if (n) vw_note(page, own_note(page, n));
        menu_open(u, "page");
    }
    field_box(u);
    scroll_end(u, v, &VW.sc, VW.tall);
    if (VW.wide > v.w + 1) {  // the bar at the bottom
        float w = MAX(28, v.w * v.w / VW.wide), k = (v.w - w) * VW.sx / (VW.wide - v.w);
        struct rect b = R(v.x + k, v.y + v.h - 9, w, 6);
        static float hold_;
        int hb = ui_hit(u, ui_id(u, "across", 0, 0), R(b.x, b.y - 3, b.w, 12));
        if (hb & H_PRESS) hold_ = u->mx - b.x;
        if (hb & H_DOWN)
            VW.sx = clampf((u->mx - hold_ - v.x) / (v.w - w) * (VW.wide - v.w), 0, VW.wide - v.w), u->again = true;
        round_fill(u->c, b, 3, alpha(T.text, hb & (H_HOVER | H_DOWN) ? .5f : .28f));
    }

    // a small bar next to the chosen text
    int p0, i0, p1, i1, a, b;
    order(&p0, &i0, &p1, &i1);
    if (Q.on && !Q.drag && sel_tool && p1 < VW.npg && !VW.ask) {
        const struct ptext *w = pv_text(p1);
        float q[1][8];
        if (chosen(p1, w, &a, &b) && pt_boxes(w, MAX(a, b - 1), b, q, 1)) {
            struct rect g = on_screen(u, p1),
                        k = R(clampf(g.x + q[0][0] * VW.z - 60, v.x + 8, v.x + v.w - 214), g.y + q[0][5] * VW.z + 8,
                            206, 36);
            if (k.y + 40 > v.y + v.h) k.y = g.y + q[0][1] * VW.z - 46;
            if (k.y > v.y && k.y + 36 < v.y + v.h) {
                ui_hit(u, ui_id(u, "mini", 0, 0), k);
                shadow(u->c, k, 9, 16, 4, 0x50000000), round_fill(u->c, k, 9, T.card),
                    round_line(u->c, k, 9, 1, T.line);
                struct rect s = inset(k, 3);
                if (icon_button(u, cut_left(&s, 40), "copy", "Copy (Ctrl+C)", 0)) copy_text();
                else if (icon_button(u, cut_left(&s, 40), "highlighter", "Highlight", 0))
                    mark_text("Highlight", ST[TL_MARK].rgb, NULL);
                else if (icon_button(u, cut_left(&s, 40), "underline", "Underline", 0))
                    mark_text("Underline", ST[TL_UNDER].rgb, NULL);
                else if (icon_button(u, cut_left(&s, 40), "strike", "Strike out", 0))
                    mark_text("StrikeOut", ST[TL_STRIKE].rgb, NULL);
                else if (icon_button(u, cut_left(&s, 40), "note", "Highlight and write a note", 0))
                    mark_text("Highlight", ST[TL_MARK].rgb, "");
            }
        }
    }
    retype_box(u);
    vw_card(u, v);
    int k = menu(u, "page",
        VW.note ? "trash:Delete\tDel|copy:Copy its text"
            : Q.on
            ? "copy:Copy\tCtrl+C|highlighter:Highlight|underline:Underline|strike:Strike out|-|book:Look it up in the dictionary|search:Search for it here|globe:Search for it in the web"
            : "note:Write a note here|text:Write text here|-|list-check:Select all text of the page|copy:Copy the whole page as text|-|rotate:Turn the page to the right|rotate-left:Turn the page to the left|-|info:Properties");
    if (k >= 0) {
        if (VW.note) {
            const struct pnote *m = note_of(VW.page_note, VW.note);
            if (k == 0 && vw_may(PD_NOTES)) remove_note(VW.page_note, VW.note);
            if (k == 1 && m && m->text) clipboard_set(m->text, strlen(m->text));
        } else if (Q.on) {
            char *s = chosen_text(), *e = s + MIN(strlen(s), 120);
            *e = 0, s[strcspn(s, "\n")] = 0;
            if (k == 0) copy_text();
            if (k == 1) mark_text("Highlight", ST[TL_MARK].rgb, NULL);
            if (k == 2) mark_text("Underline", ST[TL_UNDER].rgb, NULL);
            if (k == 3) mark_text("StrikeOut", ST[TL_STRIKE].rgb, NULL);
            if (k == 5) launch(sfmt("dictionary %s", shell_quote(s)));
            if (k == 6) VW.finding = again_find = true, snprintf(VW.query, sizeof(VW.query), "%s", s);
            if (k == 7) launch(sfmt("browser %s", shell_quote(s)));
            free(s);
        } else if (k == 0 && vw_may(PD_NOTES)) add_sticker(menu_page, menu_x, menu_y);
        else if (k == 1 && vw_may(PD_NOTES)) add_words(menu_page, menu_x, menu_y);
        else if (k == 3 || k == 4) {
            const struct ptext *w = pv_text_now(menu_page);
            Q.on = w && w->n, Q.p0 = Q.p1 = menu_page, Q.i0 = 0, Q.i1 = w ? w->n : 0;
            if (k == 4) copy_text(), Q.on = false;
        } else if ((k == 6 || k == 7) && vw_may(PD_PAGES)) {
            pv_hold(), pe_step(VW.e, "Turn"), pe_turn(VW.e, &menu_page, 1, k == 6 ? 90 : 270), pv_go(), vw_refresh(),
                vw_did(menu_page);
        } else if (k == 9) VW.ask = ASK_FACTS;
        u->again = true;
    }
}

// ---- looking for words
// -------------------------------------------------------------------------------------------------------
void vw_visit(int i) {
    const struct phit *l;
    bool done;
    int n = pv_hits(&l, &done);
    if (!n) return;
    found_at = (i % n + n) % n;
    const struct ptext *t = pv_text_now(l[found_at].page);
    float q[1][8];
    if (t && pt_boxes(t, MIN(l[found_at].a, t->n), MIN(l[found_at].b, t->n), q, 1))
        vw_go(l[found_at].page, q[0][0], MAX(q[0][1], .1f));
    else vw_go(l[found_at].page, 0, -1);
}

static void find_row(struct ui *u, struct rect r) {
    static bool jump;
    static char was[200];
    static int mode;
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y + r.h - 1, r.w, 1), T.line);
    r = inset2(r, 12, 7);
    struct rect b = cut_left(&r, MIN(300, r.w * .45f));
    if (again_find) u->focus = ptr_id(u, VW.query);
    int k = textbox(u, b, VW.query, sizeof(VW.query), "Find in the document", E_FOCUS);
    cut_left(&r, 8);
    int now_ = VW.whole * 2 + VW.exact;
    const struct phit *l;
    bool done;
    if (strcmp(was, VW.query) || mode != now_ || again_find) {
        snprintf(was, sizeof(was), "%s", VW.query), mode = now_, again_find = false;
        pv_find(VW.query, VW.whole, VW.exact, VW.cur), found_at = -1, jump = true;
        if (*VW.query && VW.side) VW.side = SIDE_FOUND;
    }
    int n = pv_hits(&l, &done);
    if (jump && n) {
        for (int i = 0; i < n && jump; i++)
            if (l[i].page >= VW.cur) vw_visit(i), jump = false;
        if (jump && done) vw_visit(0), jump = false;
    }
    bool typing = u->focus == ptr_id(u, VW.query);
    if (icon_button(u, cut_left(&r, 32), "chevron-up", "The one before (Shift+Enter)", n ? 0 : B_OFF) ||
        ui_key(u, M_SHIFT, KEY_F3) || (typing && ui_key(u, M_SHIFT, KEY_ENTER)))
        vw_visit(found_at < 0 ? n - 1 : found_at - 1);
    if (icon_button(u, cut_left(&r, 32), "chevron-down", "The next one (Enter)", n ? 0 : B_OFF) || k == 2 ||
        ui_key(u, 0, KEY_F3))
        vw_visit(found_at + 1);
    cut_left(&r, 8);
    text_in(u->c, cut_left(&r, 110), 0, F_REG, T.fs - .5f,
        !*VW.query          ? ""
            : !n            ? (done ? "Not found" : "Looking…")
            : found_at >= 0 ? sfmt("%d of %d%s", found_at + 1, n, done ? "" : " …")
                            : sfmt("%d%s", n, done ? "" : " …"),
        n || !done ? T.dim : T.bad);
    if (icon_button(u, cut_right(&r, 32), "close", "Close (Esc)", 0) || (typing && ui_key(u, 0, KEY_ESC))) {
        VW.finding = false, *was = 0, pv_find("", false, false, 0);
        if (VW.side == SIDE_FOUND) VW.side = VW.last_side;
    }
    int cs = VW.exact, wh = VW.whole;
    if (r.w > 230)
        checkbox(u, cut_left(&r, 120), "Exactly so", &cs), checkbox(u, cut_left(&r, 120), "Whole words", &wh);
    VW.exact = cs, VW.whole = wh;
    if (!done) ui_wake(u, .2);
}

// ---- the bars at the top
// -----------------------------------------------------------------------------------------------------
static double moved;  // the pointer, on the whole screen

static void present(bool on) {
    if (on == VW.showing) return;
    VW.showing = on, moved = now_s();
    win_state(VW.win, 3);
    if (!on) vw_go(VW.cur, 0, -1);
}

static void bar(struct ui *u, struct rect b) {
    bool open = VW.e && !VW.e->src[0].d->locked;
    cut_left(&b, 8);
    struct rect r = inset2(b, 0, (b.h - 32) / 2);
    if (open &&
        icon_button(u, cut_left(&r, 34), "sidebar", VW.side ? "Hide the side (F9)" : "Pages, contents, notes (F9)",
            VW.side ? B_ON : 0)) {
        if (VW.side) VW.last_side = VW.side == SIDE_FOUND ? VW.last_side : VW.side, VW.side = 0;
        else VW.side = VW.last_side;
        prefs_keep();
    }
    cut_left(&r, 4);
    if (icon_button(u, cut_left(&r, 34), "folder-open", "Open (Ctrl+O)", 0))
        vw_pick(FOR_OPEN, "Open a document", "pdf " OTHERS, false, NULL);
    if (!open) {
        text_in(u->c, inset2(r, 10, 0), 0, F_MED, T.fs, VW.e ? VW.name : "Vectra Documents", T.text);
        return;
    }
    if (pe_dirty(VW.e) || !*VW.path) {
        cut_left(&r, 4);
        if (icon_button(u, cut_left(&r, 34), "save", "Save (Ctrl+S)", 0)) save();
    }
    int k = menu_button(u, cut_right(&r, 34), "more|",
        sfmt(
            "folder-open:Open…\tCtrl+O|window:New window|-|save:Save\tCtrl+S|copy:Save as…\tCtrl+Shift+S|lock:Save a protected or smaller copy…|external:Export as pictures or text…|-|"
            "layout:Put the pages in order…|page-break:Headers, footers, page numbers…|droplet:Watermark…|-|%scolumns:One page in a row|%scolumns:Two pages in a row|%sbook:Two pages, the cover alone|-|"
            "%smoon:Dark pages|%scup:Warm paper|%slist-check:Show the fields of forms|user:My name on notes…|-|info:Properties…|%sfolder:Show in Files|-|close:Close the document\tCtrl+W",
            VW.cols == 1 ? "*" : "", VW.cols == 2 && !VW.cover ? "*" : "", VW.cols == 2 && VW.cover ? "*" : "",
            VW.look == PV_NIGHT ? "*" : "", VW.look == PV_SEPIA ? "*" : "", VW.tint ? "*" : "",
            *VW.path || *VW.made_from ? "" : "!"));
    if (k == 0) vw_pick(FOR_OPEN, "Open a document", "pdf " OTHERS, false, NULL);
    if (k == 1) launch("viewer");
    if (k == 3) save();
    if (k == 4) vw_pick(FOR_SAVE, "Save the PDF file", "pdf", true, stem(".pdf"));
    if (k == 5) VW.ask = ASK_LOCK;
    if (k == 6) VW.ask = ASK_EXPORT;
    if (k == 8) VW.organise = true;
    if (k == 9 && vw_may(PD_EDIT)) VW.ask = ASK_BAND;
    if (k == 10 && vw_may(PD_EDIT)) VW.ask = ASK_WATER;
    if (k >= 12 && k <= 14) VW.cols = k == 12 ? 1 : 2, VW.cover = k == 14, vw_go(VW.cur, 0, -1), prefs_keep();
    if (k == 16) VW.look = VW.look == PV_NIGHT ? 0 : PV_NIGHT, pv_look(VW.look), prefs_keep();
    if (k == 17) VW.look = VW.look == PV_SEPIA ? 0 : PV_SEPIA, pv_look(VW.look), prefs_keep();
    if (k == 18) VW.tint = !VW.tint, prefs_keep();
    if (k == 19) VW.ask = ASK_NAME;
    if (k == 21) VW.ask = ASK_FACTS;
    if (k == 22) launch(sfmt("files --select %s", shell_quote(*VW.path ? VW.path : VW.made_from)));
    if (k == 24) {
        if (pe_dirty(VW.e)) VW.ask = ASK_CLOSE, window_goes = false;
        else return vw_leave();
    }
    if (VW.organise) {
        if (button(u, cut_right(&r, 84), "check|Done", B_PRIMARY)) VW.organise = false;
        text_in(u->c, inset2(r, 12, 0), 0, F_MED, T.fs, sfmt("%s%s", pe_dirty(VW.e) ? "• " : "", VW.name), T.text);
        return;
    }
    if (icon_button(u, cut_right(&r, 34), "present", "Full screen, page by page (F5)", 0)) present(true);
    if (icon_button(u, cut_right(&r, 34), "search", "Find (Ctrl+F)", VW.finding ? B_ON : 0))
        VW.finding = !VW.finding, again_find = VW.finding;
    cut_right(&r, 4);
    if (button(u, cut_right(&r, 74), "edit|Edit", VW.editing ? B_ON : 0))
        VW.editing = !VW.editing, vw_tool(TL_SELECT), prefs_keep();
    cut_right(&r, 8);
    if (icon_button(u, cut_right(&r, 30), "zoom-in", "Larger (Ctrl++)", 0))
        zoom_to(VW.z * 1.2f, VW.view.w / 2, VW.view.h * .3f);
    int m = menu_button(u, cut_right(&r, 56), sfmt("%.0f%%", VW.z * 75),
        sfmt(
            "%sfullscreen:As wide as the window\tCtrl+2|%sfile:Whole page\tCtrl+1|-|50 %%|75 %%|100 %%\tCtrl+0|125 %%|150 %%|200 %%|300 %%|400 %%|800 %%",
            VW.fit == FIT_WIDTH ? "*" : "", VW.fit == FIT_PAGE ? "*" : ""));
    static const float Z[] = { .5f, .75f, 1, 1.25f, 1.5f, 2, 3, 4, 8 };
    if (m == 0 || m == 1) fit_to(m ? FIT_PAGE : FIT_WIDTH);
    if (m >= 3) zoom_to(Z[m - 3] / .75f, VW.view.w / 2, VW.view.h * .3f);
    if (icon_button(u, cut_right(&r, 30), "zoom-out", "Smaller (Ctrl+-)", 0))
        zoom_to(VW.z / 1.2f, VW.view.w / 2, VW.view.h * .3f);
    if (r.w > 190) {
        cut_right(&r, 8);
        float w = MAX(30, text_w(F_REG, T.fs, sfmt("%d", VW.npg)) + 20),
              more_ = text_w(F_REG, T.fs - 1, sfmt("/ %d", VW.npg)) + 10;
        struct rect n = cut_right(&r, 56 + w + more_);
        if (icon_button(u, cut_right(&n, 26), "chevron-down", "The next page", VW.cur + 1 < VW.npg ? 0 : B_OFF))
            vw_go(VW.cur + VW.cols, 0, -1);
        if (icon_button(u, cut_left(&n, 26), "chevron-up", "The page before", VW.cur ? 0 : B_OFF))
            vw_go(VW.cur - VW.cols, 0, -1);
        bool in = u->focus == ptr_id(u, page_box);
        if (!in) snprintf(page_box, sizeof(page_box), "%s", vw_label(VW.cur));
        struct rect q = inset2(n, 2, 1);
        text_in(u->c, R(q.x + w + 4, q.y, more_, q.h), 0, F_REG, T.fs - 1, sfmt("/ %d", VW.npg), T.dim), q.w = w;
        if (textbox(u, q, page_box, sizeof(page_box), "", E_CENTER | E_PLAIN) == 2) {
            int to = -1;
            for (int i = 0; i < VW.npg && to < 0 && VW.npg < 5000; i++)
                if (!strcasecmp(vw_label(i), page_box)) to = i;
            if (to < 0 && atoi(page_box) > 0 && atoi(page_box) <= VW.npg) to = atoi(page_box) - 1;
            if (to >= 0) trail_add(), vw_go(to, 0, -1);
            else say("There is no such page", true);
            u->focus = 0;
        }
    }
    text_in(u->c, inset2(r, 10, 0), 0, F_MED, T.fs, sfmt("%s%s", pe_dirty(VW.e) ? "• " : "", VW.name), T.text);
}

static const struct {
    const char *icon, *tip;
    int tool;
} TOOLS[] = { { "cursor", "Choose: text, notes, fields (V)", TL_SELECT }, { "hand", "Move the page (H)", TL_HAND },
    { NULL, NULL, 0 }, { "highlighter", "Highlight", TL_MARK }, { "underline", "Underline", TL_UNDER },
    { "strike", "Strike out", TL_STRIKE }, { "note", "Note", TL_NOTE }, { NULL, NULL, 0 }, { "edit", "Pen", TL_PEN },
    { "line", "Line", TL_LINE }, { "arrow-right", "Arrow", TL_ARROW }, { "square", "Rectangle", TL_BOX },
    { "circle", "Oval", TL_OVAL }, { NULL, NULL, 0 }, { "text", "Write on the page", TL_TEXT },
    { "text-cursor", "Change text of the page", TL_RETYPE }, { "image", "Picture", TL_PICTURE },
    { "feather", "Signature", TL_SIGN }, { "stamp", "Stamp", TL_STAMP },
    { "eraser", "Rub out notes and drawings", TL_ERASE } };

static void tools(struct ui *u, struct rect r) {
    fill(u->c, r, T.side), fill(u->c, R(r.x, r.y + r.h - 1, r.w, 1), T.line);
    r = inset2(r, 8, 6);
    const char *a = pe_label(VW.e, false), *b = pe_label(VW.e, true);
    if (icon_button(u, cut_right(&r, 32), "redo", b ? sfmt("Again: %s (Ctrl+Y)", b) : "Again (Ctrl+Y)", b ? 0 : B_OFF))
        undo(true);
    if (icon_button(
            u, cut_right(&r, 32), "undo", a ? sfmt("Take back: %s (Ctrl+Z)", a) : "Take back (Ctrl+Z)", a ? 0 : B_OFF))
        undo(false);
    cut_right(&r, 6);
    float each = clampf((r.w - 130) / LEN(TOOLS), 24, 33);
    for (int i = 0; i < LEN(TOOLS); i++) {
        if (!TOOLS[i].icon) {
            struct rect q = cut_left(&r, 9);
            fill(u->c, R(q.x + 4, q.y + 4, 1, q.h - 8), T.line);
        } else if (r.w >= each &&
            icon_button(u, cut_left(&r, each), TOOLS[i].icon, TOOLS[i].tip, VW.tool == TOOLS[i].tool ? B_ON : 0))
            vw_tool(TOOLS[i].tool);
    }
    struct style *s = &ST[VW.tool];
    if (!s->w || VW.tool == TL_NOTE || r.w < 60) return;
    static bool look_open;
    struct rect q = R(r.x + 8, r.y, 52, r.h);
    if (button(u, q, "chevron-down|", B_GHOST)) look_open = true;
    disc(u->c, q.x + 12, q.y + q.h / 2, 8, RGB(s->rgb)), ring(u->c, q.x + 12, q.y + q.h / 2, 8, 1, alpha(T.text, .25f));
    tooltip(u, q, "Colour and thickness");
    if (!look_open) return;
    bool line_ = VW.tool >= TL_PEN && VW.tool <= TL_OVAL, words = VW.tool == TL_TEXT;
    struct rect p = popover(u, q, 236, line_ ? 164 : words ? 124 : 74, &look_open);
    static const u32 COL[] = { 0x111827, 0xDC2626, 0xEA580C, 0xFFE045, 0x65C94A, 0x16A34A, 0x38BDF8, 0x1D4ED8, 0x7C3AED,
        0xEC4899, 0x78716C, 0xFFFFFF };
    for (int i = 0; i < 12; i++) {
        struct rect k = R(p.x + i % 6 * 36, p.y + i / 6 * 30, 28, 26);
        NOTE("colour\t%06X", COL[i]);
        if (ui_hit(u, ui_id(u, "colour", i, 0), k) & H_CLICK) s->rgb = COL[i];
        disc(u->c, k.x + 14, k.y + 13, 11, RGB(COL[i])), ring(u->c, k.x + 14, k.y + 13, 11, 1, alpha(T.text, .25f));
        if (s->rgb == COL[i]) ring(u->c, k.x + 14, k.y + 13, 13.5f, 2, T.accent);
    }
    cut_top(&p, 66);
    if (line_ || words) {
        struct rect k = cut_top(&p, 26);
        label(u, cut_left(&k, 70), words ? "Size" : "Thickness", 0);
        text_in(u->c, cut_right(&k, 34), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f", s->w), T.dim);
        if (slider(u, k, &s->w, words ? 6 : 1, words ? 48 : 14)) s->w = roundf(s->w);
    }
    if (line_) {
        cut_top(&p, 8);
        struct rect k = cut_top(&p, 26);
        label(u, cut_left(&k, 70), "Opacity", 0);
        text_in(u->c, cut_right(&k, 38), A_RIGHT, F_REG, T.fs - 1, sfmt("%.0f%%", s->op * 100), T.dim);
        slider(u, k, &s->op, .1f, 1);
    }
    popover_end(u);
}

// ---- without a document
// --------------------------------------------------------------------------------------------------------
static void start(struct ui *u, struct rect r) {
    static struct scroll sc;
    fill(u->c, r, T.bg);
    if (making.state) {
        struct rect q = center(r, 320, 100);
        spinner(u, center(cut_top(&q, 50), 32, 32));
        text_in(u->c, q, A_CENTER, F_REG, T.fs, sfmt("Preparing “%s” …", base_name(VW.made_from)), T.dim);
        ui_wake(u, .05);
        return;
    }
    struct rect c = center(r, MIN(r.w - 48, 700), r.h);
    cut_top(&c, 26);
    app_icon(u->c, "viewer", cut_left(&(struct rect){ c.x, c.y, c.w, 56 }, 56));
    text_in(u->c, R(c.x + 72, c.y + 2, c.w - 72, 30), 0, F_BOLD, 22, "Vectra Documents", T.text);
    text_in(u->c, R(c.x + 72, c.y + 32, c.w - 72, 20), 0, F_REG, T.fs,
        "Read, mark, fill in, sign and change PDF files. Office documents open here too.", T.dim);
    cut_top(&c, 78);
    static const struct {
        const char *icon, *name, *about;
    } W[] = { { "folder-open", "Open a file", "PDF, Word, Excel …" },
        { "file-plus", "Empty document", "A4, ready to write on" }, { "layers", "Join files", "Several become one" },
        { "image", "Pictures to PDF", "One picture on a page" } };
    struct rect b = cut_top(&c, 84);
    float w = (b.w - 30) / 4;
    for (int i = 0; i < 4; i++) {
        struct rect k = R(b.x + i * (w + 10), b.y, w, b.h);
        NOTE("start\t%s", W[i].name);
        int h = ui_hit(u, ui_id(u, W[i].name, 0, 0), k);
        round_fill(u->c, k, T.rad,
            i ? h & H_HOVER ? T.hover : T.card
                : h & H_HOVER ? mix(T.accent, 0xFFFFFFFF, .1f)
                              : T.accent);
        if (i) round_line(u->c, k, T.rad, 1, h & H_HOVER ? T.accent : T.line);
        icon(u->c, W[i].icon, R(k.x + 12, k.y + 12, 22, 22), i ? T.accent : T.on_accent);
        text_in(u->c, R(k.x + 12, k.y + 40, k.w - 18, 18), 0, F_MED, T.fs, W[i].name, i ? T.text : T.on_accent);
        text_in(u->c, R(k.x + 12, k.y + 58, k.w - 18, 16), 0, F_REG, T.fs - 2, W[i].about,
            i ? T.dim : alpha(T.on_accent, .8f));
        if (!(h & H_CLICK)) continue;
        if (i == 0) vw_pick(FOR_OPEN, "Open a document", "pdf " OTHERS, false, NULL);
        else if (i == 1) vw_new(595, 842);
        else if (i == 2) vw_pick(FOR_FILE, "The first file", "pdf " OTHERS, false, NULL);
        else
            vw_pick(FOR_FILE, "The first picture",
                "png jpg jpeg jfif gif bmp webp tif tiff ico svg psd tga ppm qoi wmf emf", false, NULL);
    }
    cut_top(&c, 22);
    struct rect l = cut_top(&c, 24);
    if (nr) heading(u, l, "Read lately");
    if (nr && button(u, cut_right(&l, 70), "Forget", B_SMALL | B_GHOST)) {
        for (int i = 0; i < nr; i++) free(R_[i].path);
        nr = 0, unlink(recent_file());
    }
    cut_top(&c, 6);
    cut_bottom(&c, 10);
    if (!nr) {
        empty_state(u, c, "file-text", "No files yet", "Drop a document here, or open one with the button above.");
        return;
    }
    struct rect q = scroll_begin(u, c, &sc);
    for (int i = 0; i < nr; i++) {
        struct rect k = R(q.x, q.y + i * 46, q.w - 10, 44);
        int h = list_row(u, k, R_[i].path, false);
        file_icon(u->c, R_[i].path, false, R(k.x + 8, k.y + 7, 30, 30));
        text_in(u->c, R(k.x + 50, k.y + 5, k.w - 200, 18), 0, F_MED, T.fs, base_name(R_[i].path), T.text);
        char d[PATH_MAX];
        snprintf(d, sizeof(d), "%s", short_path(R_[i].path));
        char *s = strrchr(d, '/');
        if (s) s[s == d] = 0;
        text_in(u->c, R(k.x + 50, k.y + 23, k.w - 200, 16), 0, F_REG, T.fs - 1.5f, d, T.dim);
        text_in(u->c, R(k.x + k.w - 150, k.y, 140, k.h), A_RIGHT, F_REG, T.fs - 1, sfmt("page %d", R_[i].page + 1),
            T.faint);
        if (h & H_CLICK) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s", R_[i].path);
            scroll_end(u, c, &sc, nr * 46);
            vw_open(p), u->again = true;
            return;
        }
    }
    scroll_end(u, c, &sc, nr * 46);
}

static void locked(struct ui *u, struct rect r) {
    fill(u->c, r, T.bg);
    struct rect c = center(r, 340, 230);
    icon(u->c, "lock", center(cut_top(&c, 60), 44, 44), T.accent);
    text_in(u->c, cut_top(&c, 26), A_CENTER, F_BOLD, T.fs + 3, "This file is protected", T.text);
    text_in(u->c, cut_top(&c, 24), A_CENTER, F_REG, T.fs, "Its password is needed to read it.", T.dim);
    cut_top(&c, 12);
    int k = textbox(u, cut_top(&c, 36), pw, sizeof(pw), "Password", E_PASSWORD | E_FOCUS);
    text_in(u->c, cut_top(&c, 22), A_CENTER, F_REG, T.fs - 1, pw_bad ? "That is not the password" : "", T.bad);
    if (k == 1) pw_bad = false;
    struct rect b = center(cut_top(&c, 34), 220, 34);
    if (button(u, cut_left(&b, 106), "Close", 0)) return vw_leave();
    if (button(u, cut_right(&b, 106), "Open", B_PRIMARY) || k == 2) {
        if (pe_unlock(VW.e, 0, pw)) memset(pw, 0, sizeof(pw)), ready();
        else pw_bad = true, memset(pw, 0, sizeof(pw));
        u->again = true;
    }
}

// ---- one page after the other on the whole screen
// ------------------------------------------------------------------------------
static void show(struct ui *u) {
    struct rect r = R(0, 0, u->w, u->h);
    clear(u->c, 0xFF000000);
    const struct vpage *p = &VW.pg[VW.cur];
    float z = MIN(r.w / p->w, r.h / p->h), s = u->c->s;
    struct rect g = R(roundf((r.w - p->w * z) / 2 * s) / s, roundf((r.h - p->h * z) / 2 * s) / s, p->w * z, p->h * z);
    fill(u->c, g, VW.look == PV_NIGHT ? 0xFF1B1B1E : 0xFFFFFFFF);
    pv_draw(u->c, g.x, g.y, VW.cur, z * s);
    if (VW.cur + 1 < VW.npg) pv_soon(VW.cur + 1, MIN(r.w / VW.pg[VW.cur + 1].w, r.h / VW.pg[VW.cur + 1].h) * s);
    int h = ui_hit(u, ui_id(u, "show", 0, 0), r), by = 0;
    if (u->dx || u->dy) moved = u->t;
    if (u->t - moved > 1.5) u->cursor = CUR_NONE;
    else {
        struct rect q = R(r.w / 2 - 45, r.h - 44, 90, 30);
        round_fill(u->c, q, 15, 0xB0202024),
            text_in(u->c, q, A_CENTER, F_MED, 13, sfmt("%d / %d", VW.cur + 1, VW.npg), 0xFFE8E8EC);
        ui_wake(u, 1.6);
    }
    if (h & H_CLICK) by = u->mx < r.w * .25f ? -1 : 1;
    if (h & H_RCLICK) by = -1;
    by += wheel_steps(u, 1);
    static const int NEXT_[] = { KEY_RIGHT, KEY_DOWN, KEY_PGDN, KEY_SPACE, KEY_ENTER, ' ' },
                     BACK[] = { KEY_LEFT, KEY_UP, KEY_PGUP, KEY_BACKSPACE };
    for (int i = 0; i < LEN(NEXT_); i++) by += ui_key(u, 0, NEXT_[i]);
    for (int i = 0; i < LEN(BACK); i++) by -= ui_key(u, 0, BACK[i]);
    if (ui_key(u, 0, KEY_HOME)) by = -VW.cur;
    if (ui_key(u, 0, KEY_END)) by = VW.npg;
    if (by) VW.cur = CLAMP(VW.cur + by, 0, VW.npg - 1), u->again = true;
    if (ui_key(u, 0, KEY_ESC) || ui_key(u, 0, KEY_F5) || ui_key(u, 0, KEY_F11) ||
        (!headless && !(u->state & 4) && u->t - moved > 3))
        present(false);
}

// ---- everything
// ------------------------------------------------------------------------------------------------------------------
static void keys(struct ui *u) {
    if (VW.pick.open || VW.ask || VW.job.state) return;
    if (ui_key(u, M_CTRL, 'O')) vw_pick(FOR_OPEN, "Open a document", "pdf " OTHERS, false, NULL);
    if (!VW.e || VW.e->src[0].d->locked) return;
    if (ui_key(u, M_CTRL, 'S')) return field_shut(true), save();
    if (ui_key(u, M_CTRL | M_SHIFT, 'S'))
        return field_shut(true), vw_pick(FOR_SAVE, "Save the PDF file", "pdf", true, stem(".pdf"));
    if (ui_key(u, M_CTRL, 'F')) VW.finding = again_find = true;
    if (ui_key(u, M_CTRL, 'W')) {
        if (pe_dirty(VW.e)) VW.ask = ASK_CLOSE, window_goes = false;
        else return vw_leave();
    }
    if (ui_key(u, 0, KEY_F9)) VW.side = VW.side ? 0 : VW.last_side;
    if (ui_key(u, 0, KEY_F5) || ui_key(u, 0, KEY_F11)) present(true);
    if (ui_key(u, M_CTRL, '+') || ui_key(u, M_CTRL, '=')) zoom_to(VW.z * 1.2f, VW.view.w / 2, VW.view.h * .3f);
    if (ui_key(u, M_CTRL, '-')) zoom_to(VW.z / 1.2f, VW.view.w / 2, VW.view.h * .3f);
    if (ui_key(u, M_CTRL, '0')) zoom_to(1 / .75f, VW.view.w / 2, VW.view.h * .3f);
    if (ui_key(u, M_CTRL, '1')) fit_to(FIT_PAGE);
    if (ui_key(u, M_CTRL, '2')) fit_to(FIT_WIDTH);
    if (ui_key(u, M_ALT, KEY_LEFT)) trail_go(-1);
    if (ui_key(u, M_ALT, KEY_RIGHT)) trail_go(1);
    if (u->was_typing || u->pop.id || FF.num) return;
    if (ui_key(u, M_CTRL, 'Z')) undo(false);
    if (ui_key(u, M_CTRL, 'Y') || ui_key(u, M_CTRL | M_SHIFT, 'Z')) undo(true);
    if (VW.organise) return;
    if (ui_key(u, M_CTRL, 'C')) copy_text();
    if (ui_key(u, M_CTRL, 'A')) {
        const struct ptext *t = pv_text_now(VW.npg - 1);
        Q.on = true, Q.p0 = Q.i0 = 0, Q.p1 = VW.npg - 1, Q.i1 = t ? t->n : 0;
    }
    if (VW.note && (ui_key(u, 0, KEY_DELETE) || ui_key(u, 0, KEY_BACKSPACE)) && vw_may(PD_NOTES))
        remove_note(VW.page_note, VW.note);
    if (ui_key(u, 0, KEY_ESC)) {
        if (VW.note || Q.on) vw_note(0, 0), Q.on = false;
        else if (VW.tool) vw_tool(TL_SELECT);
        else if (VW.finding) VW.finding = false, pv_find("", false, false, 0);
    }
    if (VW.editing && ui_key(u, 0, 'V')) vw_tool(TL_SELECT);
    if (VW.editing && ui_key(u, 0, 'H')) vw_tool(TL_HAND);
    float to = 0, h = VW.view.h * .92f;
    bool one = VW.fit == FIT_PAGE;
    if (ui_key(u, 0, KEY_DOWN)) to = 60;
    if (ui_key(u, 0, KEY_UP)) to = -60;
    if (ui_key(u, 0, KEY_PGDN) || ui_key(u, 0, ' ')) to = h;
    if (ui_key(u, 0, KEY_PGUP) || ui_key(u, M_SHIFT, ' ')) to = -h;
    if (one && fabsf(to) == h) {
        vw_go(VW.cur + (to > 0 ? VW.cols : -VW.cols), 0, -1);
        return;
    }
    if (ui_key(u, 0, KEY_RIGHT)) {
        if (VW.wide > VW.view.w + 1) VW.sx += 60;
        else vw_go(VW.cur + VW.cols, 0, -1);
    }
    if (ui_key(u, 0, KEY_LEFT)) {
        if (VW.wide > VW.view.w + 1) VW.sx -= 60;
        else vw_go(VW.cur - VW.cols, 0, -1);
    }
    if (ui_key(u, 0, KEY_HOME) || ui_key(u, M_CTRL, KEY_HOME)) VW.sc.to = 0;
    if (ui_key(u, 0, KEY_END) || ui_key(u, M_CTRL, KEY_END)) VW.sc.to = MAX(0, VW.tall - VW.view.h);
    if (to) VW.sc.to = clampf(VW.sc.to + to, 0, MAX(0, VW.tall - VW.view.h));
}

static void picked(const char *p) {
    static bool more;
    switch (VW.pick_for) {
    case FOR_OPEN: vw_open(p); break;
    case FOR_SAVE: vw_save(p, NULL, true); break;
    case FOR_COPY: vw_lock_save(p); break;
    case FOR_PART: vw_part_save(p); break;
    case FOR_ATTACHED: vw_attached(p); break;
    case FOR_INSERT: vw_insert(p, CLAMP(VW.cur + 1, 0, VW.npg)); break;
    case FOR_PICTURE:
        snprintf(pic_path, sizeof(pic_path), "%s", p),
            VW.tool = TL_PICTURE, say("Click where the picture belongs, or draw a box for it", false);
        break;
    case FOR_EXPORT: vw_export(p); break;
    case FOR_FILE:
        more = true;
        vw_open(p), VW.organise = more && VW.e;
        if (VW.e)
            *VW.path = 0, snprintf(VW.name, sizeof(VW.name), "Joined.pdf"), VW.e->saved = -1,
            say("“Insert a file” adds the next one", false);
        break;
    }
}

static void frame(struct ui *u, void *data) {
    (void)data;
    pic++;
    bool open = VW.e && !VW.e->src[0].d->locked;
    if (open) pv_begin();
    if (open && VW.news != VW.e->news && !VW.job.state) vw_refresh();
    if (open && VW.showing) {
        show(u), pv_end(u);
        return;
    }
    struct rect b, r = header_bar(u, 46, &b);
    keys(u);
    bar(u, b);
    open = VW.e && !VW.e->src[0].d->locked;
    if (!VW.e) start(u, r);
    else if (!open) locked(u, r);
    else if (VW.organise) vw_organise(u, r);
    else {
        if (VW.editing) tools(u, cut_top(&r, 44));
        if (VW.finding) find_row(u, cut_top(&r, 46));
        struct rect side = R(0, 0, 0, 0);
        if (VW.side) {
            VW.side_w = clampf(VW.side_w, 130, MIN(380, r.w * .5f));
            side = cut_left(&r, VW.side_w);
        }
        pages(u, r);
        if (VW.side && VW.e) {
            static float was;
            vw_side(u, side);
            splitter(u, R(side.x, side.y, u->w, side.h), &VW.side_w, 130, MIN(380, u->w * .5f), true);
            if (!was) was = VW.side_w;
            if (was != VW.side_w && !u->btn) was = VW.side_w, prefs_keep();
        }
        if (VW.e && !D.what) pv_soon(VW.cur + 1, VW.z * u->c->s);
    }
    if (VW.pick.open) {
        if (filepick(u, &VW.pick)) picked(VW.pick.path), u->again = true;
        else if (!VW.pick.open) VW.leaving = false;
    }
    vw_dialogs(u);
    if (VW.job.state) {
        struct rect m = modal(u, 340, 130, VW.job_name);
        progress(u, cut_top(&m, 8), !strcmp(VW.job_name, "Saving") ? SV.done / 1000.f : VW.job.progress);
        if (button(u, R(m.x + m.w - 90, m.y + m.h - 34, 90, 34), "Cancel", 0)) SV.stop = VW.job.stop = true;
        modal_end(u);
        ui_wake(u, .1);
    }
    if (u->dropped) {
        if (VW.organise && open) vw_insert(u->dropped, VW.npg);
        else vw_open(u->dropped);
    }
    if (VW.e && !VW.e->src[0].d->locked && !VW.job.state) pv_end(u);
    say_frame(u);
    title();
}

int app_viewer(int c, char **v) {
    prefs_load();
    prefs_get();
    recent_load();
    int page = 0;
    const char *file = NULL;
    for (int i = 1; i < c; i++)
        if (!strcmp(v[i], "--page") && i + 1 < c) page = atoi(v[++i]);
        else if (!file) file = v[i];
        else launch(sfmt("viewer %s", shell_quote(v[i])));
    VW.win = win_open("Vectra Documents", "viewer", 940, 660, 0, frame, NULL);
    win_least(VW.win, 560, 380);
    VW.win->may_close = may_close;
    if (file) vw_open(file);
    if (page > 0 && VW.e && VW.npg) vw_go(page - 1, 0, -1);
    int r = app_run();
    if (VW.e && !VW.e->src[0].d->locked) remember(), pv_open(NULL);
    return r;
}
