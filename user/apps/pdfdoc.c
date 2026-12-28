// SPDX-License-Identifier: GPL-3.0-or-later
// PDF files for the converter: opening them, pictures of their pages, pages of several files put together. What their
// pages say is found out in pdflay.c.
#include "pdfdoc.h"
#include "pdfedit.h"
#include "pixout.h"

static bool open_it(struct pdfin *d, const char *password, char *err, int n) {
    if (!d->locked) {
        if (password && *password) pd_owner(d, password);
        return true;
    }
    if (password && *password && pd_unlock(d, password)) {
        pd_owner(d, password);
        return true;
    }
    snprintf(err, n,
        password && *password ? "This is not the password of the file." : "The file is locked with a password.");
    return false;
}

struct pbfile *pb_open(const char *path, const char *password, int from, int to, bool copy, char *err, int n) {
    struct pdfin *d = pd_open(path, err, n);
    if (!d) return NULL;
    if (!open_it(d, password, err, n)) {
        pd_close(d);
        return NULL;
    }
    if (copy && !pd_may(d, PD_COPY)) {
        snprintf(err, n,
            "The author of this file does not allow to take anything out of it. With the password of its owner it is possible.");
        pd_close(d);
        return NULL;
    }
    if (d->npage < 1) {
        snprintf(err, n, "The file has no pages.");
        pd_close(d);
        return NULL;
    }
    from = MAX(from, 1);
    if (to < 1) to = d->npage;
    if (from > d->npage || to < from) {
        snprintf(err, n, d->npage == 1 ? "The file has only one page." : "The file has only %d pages.", d->npage);
        pd_close(d);
        return NULL;
    }
    struct pbfile *f = calloc(1, sizeof(*f));
    if (!f) abort();
    *f = (struct pbfile){ d, d->npage, from - 1, MIN(to, d->npage) };
    return f;
}

void pb_close(struct pbfile *f) {
    if (f) pd_close(f->d), free(f);
}

int pb_pictures(struct pbfile *f, const char *out, int po, float dpi, int quality,
    void (*made)(void *arg, const char *path), void *arg, char *err, int en) {
    int all = f->to - f->from, wide = 1, per;
    if (dpi <= 0) dpi = 150;
    for (int k = f->to; k > 9; k /= 10) wide++;
    int cut = strlen(out);
    const char *dot = strrchr(base_name(out), '.');
    if (dot && dot > base_name(out)) cut = dot - out;
    for (int i = f->from; i < f->to; i++) {
        char p[PATH_MAX];
        if (all == 1) snprintf(p, sizeof(p), "%s", out);
        else snprintf(p, sizeof(p), "%.*s-%0*d.%s", MIN(cut, 3900), out, wide, i + 1, po_ext(po));
        struct pdpage q;
        pd_page(f->d, i, &q);
        float z = dpi / 72;
        while (MAX(q.w, q.h) * z > 30000) z *= .8f;  // posters
        struct prjob *j = pr_begin(f->d, i, z, 0, PR_NOTES, NULL);
        int w = pr_w(j), h = pr_h(j), rounds;
        per = CLAMP((512 << 10) / 4 / MAX(w, 1), 8, 256);
        struct pohow how = { .quality = quality ? quality : 90, .dpi = z * 72 };
        struct pixout *o = po_open(p, po, w, h, &how, err, en);
        u32 *px = malloc((size_t)w * per * 4);
        bool ok = o && px;
        rounds = o ? po_passes(o) : 1;
        for (int k = 0; k < rounds; k++) {
            if (k) pr_end(j), j = pr_begin(f->d, i, z, 0, PR_NOTES, NULL);
            for (int y = 0; ok && y < h; y += per) {
                int n = MIN(per, h - y);
                pr_rows(j, y, n, px, w);
                ok = po_rows(o, px, n, w);
                cv_part((i - f->from + (k + (float)(y + n) / h) / rounds) / all);
            }
        }
        pr_end(j), free(px);
        if (o && !po_close(o, ok, err, en)) ok = false;
        if (!ok) return -1;
        pd_rest(f->d);
        if (made) made(arg, p);
    }
    return 0;
}

int pb_join(char *const *in, int n, const char *out, const char *password, int from, int to, char *err, int en) {
    struct pdoc *e = pe_open(in[0], err, en);
    if (!e) return -1;
    int r = -1, *list = NULL, k = 0;
    bool free_ = false;
    char why[200];
    for (int i = 0; i < n; i++) {
        int s = i ? pe_add(e, in[i], why, sizeof(why)) : 0;
        if (s < 0) {
            snprintf(err, en, "“%s”: %s", base_name(in[i]), why);
            goto out;
        }
        struct pdfin *d = e->src[s].d;
        if (!d->locked && password && *password) pd_owner(d, password);
        if (d->locked && !(password && *password && pe_unlock(e, s, password))) {
            snprintf(why, sizeof(why),
                password && *password ? "This is not the password of the file."
                                      : "The file is locked with a password.");
            if (n > 1) snprintf(err, en, "“%s”: %s", base_name(in[i]), why);
            else snprintf(err, en, "%s", why);
            goto out;
        }
        if (password && *password) pd_owner(d, password);
        if (d->cr && !pd_may(d, PD_PAGES) && !pd_may(d, PD_EDIT)) {
            snprintf(err, en,
                "The author of “%s” does not allow to change its pages. With the password of its owner it is possible.",
                base_name(in[i]));
            goto out;
        }
        free_ |= d->cr && d->cr->owner;
        if (i) pe_insert(e, e->npg, s, NULL, 0);
        cv_part(.2f * (i + 1) / n);
    }
    from = MAX(from, 1) - 1;
    if (to < 1 || to > e->npg) to = e->npg;
    if (from >= to) {
        snprintf(err, en, e->npg == 1 ? "The file has only one page." : "The file has only %d pages.", e->npg);
        goto out;
    }
    if (!(list = malloc((to - from) * sizeof(int)))) abort();
    for (int i = from; i < to; i++) list[k++] = i;
    if (pe_save(e, out, &(struct pmade){ .open = free_, .list = list, .n = k }, err, en)) r = 0;
out:
    free(list);
    pe_close(e);
    return r;
}
