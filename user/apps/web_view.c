// SPDX-License-Identifier: GPL-3.0-or-later
// A page on the screen: its parts, drawing, links, forms, selecting and searching.
#include "web.h"
#include "http.h"

// ---- the parts of a page ------------------------------------------------------------------------
static bool has_word(const char *list, const char *w) {
    int n = strlen(w);
    for (const char *p = list; p && *p;) {
        while (isspace((u8)*p)) p++;
        int k = strcspn(p, " \t\n\r\f");
        if (k == n && !strncasecmp(p, w, n)) return true;
        p += k;
    }
    return false;
}

static void imported(void *arg, const char *url, const char *media, double pos) {
    struct page *p = arg;
    if (p->nsheets >= 100) return;
    p->sheets = realloc(p->sheets, (p->nsheets + 1) * sizeof(*p->sheets));
    struct wsheet *w = &p->sheets[p->nsheets++];
    memset(w, 0, sizeof(*w));
    w->url = keep(&p->a, url, -1);
    w->media = keep(&p->a, media ? media : "", -1);
    w->pos = pos;
    w->state = 1;
    p->host.need(p->host.arg, p, w->url, 1);
}

static bool absolute(struct page *p, const char *ref, char *o, int size) {
    while (isspace((u8)*ref)) ref++;
    if (!strncasecmp(ref, "data:", 5) || !strncasecmp(ref, "about:", 6) || !strncasecmp(ref, "mailto:", 7) ||
        !strncasecmp(ref, "javascript:", 11) || !strncasecmp(ref, "tel:", 4)) {
        if ((int)strlen(ref) >= size) return false;
        strcpy(o, ref);
        return true;
    }
    char t[2048];
    int n = 0;
    for (; *ref && n < 2040; ref++)
        if (*ref == ' ' && ref[strspn(ref, " ")]) {
            memcpy(t + n, "%20", 3);
            n += 3;
        } else if (*ref != '\n' && *ref != '\r' && *ref != '\t' && *ref != ' ') t[n++] = *ref;
    t[n] = 0;
    return !url_join(p->base, t, o, size);
}

static const char ADS[] =
    "ins.adsbygoogle,.adsbygoogle,.ad-slot,.ad-slot-container,.js-ad-slot,.ad-container,.ad-wrapper,.ad-unit,.ad-banner,.ad-placeholder,.ad-box,.ads-container,.ads-wrapper,.ad-leaderboard,.leaderboard-ad,.sidebar-ad,.sticky-ad,.native-ad,.banner-ad,.google-ad,.gpt-ad,.dfp-ad,.dfp-slot,.dotcom-ad,.advert,.advert-container,.advertisement,.advertising,.top-banner-ad-container,.top-fronts-banner-ad-container,.outbrain,.OUTBRAIN,.taboola,.trc_related_container,"
    ".carbon-wrap,.adthrive-ad,.mntl-gpt-adunit,#carbonads,#ad-top,#top-ad,#sidebar-ad,#banner-ad,[id^=google_ads],[id^=div-gpt-ad],[id^=gpt-ad],[id^=dfp-ad],[id^=taboola-],[class^=ad-container],[class*=AdSlot],[class*=AdContainer],[class*=AdUnit],[class*=AdBanner],[class*=\"-ad-container\"],[data-ad-slot],[data-ad-client],[data-ad-unit],[data-google-query-id],[data-freestar-ad],amp-ad,amp-embed[type=taboola]{display:none!important}";

struct page *page_new(const char *url, const char *html, size_t n, const struct page_host *h) {
    struct page *p = calloc(1, sizeof(*p));
    snprintf(p->url, sizeof(p->url), "%s", url);
    snprintf(p->base, sizeof(p->base), "%s", url);
    p->host = *h;
    p->zoom = 1;
    p->born = now_s();
    p->restyle = true;
    p->canvas = 0xFFFFFFFF;
    p->find_at = -1;
    char *f = strchr(p->base, '#');
    if (f) {
        snprintf(p->target, sizeof(p->target), "%s", f + 1);
        p->jump = *p->target;
        *f = 0;
    }
    p->root = html_parse(&p->a, html, n, &p->quirks);
    p->css = css_new(&p->a, p->quirks);
    double pos = 0;
    for (struct node *k = p->root; k; k = next_node(k, p->root))
        if (k->tag == T_base) {
            const char *u = attr(k, "href");
            char b[2048];
            if (u && absolute(p, u, b, sizeof(b))) snprintf(p->base, sizeof(p->base), "%s", b);
            break;
        }
    for (struct node *k = p->root; k; k = next_node(k, p->root)) {
        const char *v;
        char b[2048];
        switch (k->tag) {
        case T_body:
            if (!p->body) p->body = k;
            break;
        case T_title:
            if (!*p->title && k->first && k->first->text_node && (!k->parent || k->parent->tag != T_svg)) {
                int m = 0;
                for (const char *s = k->first->text; *s && m < 250; s++) {
                    char c = isspace((u8)*s) ? ' ' : *s;
                    if (c == ' ' && (!m || p->title[m - 1] == ' ')) continue;
                    p->title[m++] = c;
                }
                while (m && p->title[m - 1] == ' ') m--;
                p->title[m] = 0;
            }
            break;
        case T_style: {
            v = attr(k, "media");
            pos += 1;
            for (struct node *t = k->first; t; t = t->next)
                css_add(p->css, t->text, t->len, p->base, v, pos, imported, p);
            break;
        }
        case T_link: {
            const char *rel = attr(k, "rel"), *m = attr(k, "media"), *on = attr(k, "onload"), *u = attr(k, "href");
            if (!rel || !u || !*u || has_word(rel, "alternate")) break;
            bool late = on && strstr(on, "media"),
                 pre = has_word(rel, "preload") && attr(k, "as") && !strcasecmp(attr(k, "as"), "style") && on;
            if (!has_word(rel, "stylesheet") && !pre) break;
            if (late) m = NULL;
            if (m && !strcasecmp(m, "print")) break;
            pos += 1;
            if (absolute(p, u, b, sizeof(b))) imported(p, b, m, pos);
            break;
        }
        case T_meta:
            v = attr(k, "http-equiv");
            if (v && !strcasecmp(v, "refresh") && (v = attr(k, "content")) && !*p->refresh) {
                const char *u = strcasestr(v, "url=");
                p->refresh_s = atof(v);
                if (u) {
                    u += 4;
                    char t[2048];
                    while (*u == '\'' || *u == '"' || *u == ' ') u++;
                    snprintf(t, sizeof(t), "%.*s", (int)strcspn(u, "'\""), u);
                    if (!absolute(p, t, p->refresh, sizeof(p->refresh))) *p->refresh = 0;
                }
            }
            break;
        case T_a:
            if (h->visited && (v = attr(k, "href")) && absolute(p, v, b, sizeof(b)) && h->visited(h->arg, b))
                k->flags |= NF_VISITED;
            break;
        }
    }
    // the places of advertisements that are never fetched
    if (h->no_ads) css_add(p->css, ADS, sizeof(ADS) - 1, "", NULL, 1e9, NULL, NULL);
    return p;
}

void page_free(struct page *p) {
    if (!p) return;
    for (struct node *k = p->root; k && p->neds; k = next_node(k, p->root))
        if (k->ctl && k->ctl->ed) ed_free(k->ctl->ed);
    for (struct node *k = p->root; k; k = next_node(k, p->root))
        if (k->tag == T_svg && k->img) {
            image_free(k->img->m);
            k->img = NULL;
        }
    for (struct wimg *w = p->imgs; w; w = w->next) image_free(w->m);
    css_free(p->css);
    arena_free(&p->a);
    arena_free(&p->ba);
    arena_free(&p->la);
    arena_free(&p->sa);
    free(p->sheets);
    free(p->hots);
    free(p->runs);
    free(p->pics);
    free(p->found);
    free(p);
}

void page_sleep(struct page *p) {
    for (struct wimg *w = p->imgs; w; w = w->next)
        if (w->state == 2) {
            image_free(w->m);
            w->m = NULL;
            w->state = 0;
        }
    for (struct node *k = p->root; k; k = next_node(k, p->root))
        if (k->tag == T_svg && k->img) {
            image_free(k->img->m);
            k->img->m = NULL;
        }
}

struct wimg *page_picture(struct page *p, const char *url) {
    char b[2048];
    const char *u = url;
    if (strncasecmp(url, "data:", 5)) {
        if (!absolute(p, url, b, sizeof(b))) return NULL;
        u = b;
    }
    for (struct wimg *w = p->imgs; w; w = w->next)
        if (!strcmp(w->url, u)) return w;
    struct wimg *w = get(&p->a, sizeof(*w));
    w->url = keep(&p->a, u, -1);
    w->next = p->imgs;
    p->imgs = w;
    return w;
}

static void need(struct page *p, struct wimg *w) {
    if (w->state) return;
    w->state = 1;
    w->asked = now_s();
    p->host.need(p->host.arg, p, w->url, 2);
}

void page_got(struct page *p, const char *url, int kind, const char *data, size_t n, struct image *m, int w, int h) {
    if (kind == 1) {
        for (int i = 0; i < p->nsheets; i++)
            if (p->sheets[i].state == 1 && !strcmp(p->sheets[i].url, url)) {
                p->sheets[i].state = data ? 2 : 3;
                if (!data) continue;
                char *u = p->sheets[i].url, *me = p->sheets[i].media;
                css_add(p->css, data, n, u, me, p->sheets[i].pos, imported, p);
                p->restyle = true;
            }
        return;
    }
    for (struct wimg *q = p->imgs; q; q = q->next)
        if (!strcmp(q->url, url)) {
            if (q->state == 2 || !m) {
                if (q->state == 2) {
                    image_free(m);
                    return;
                }
                q->state = 3;
                p->relayout = true;
                return;
            }
            bool knew = q->w > 0;
            q->m = m;
            q->state = 2;
            q->w = w;
            q->h = h;
            if (!knew) p->relayout = true;
            return;
        }
    image_free(m);
}

bool page_waits(const struct page *p) {
    if (now_s() - p->born > 5) return false;
    for (int i = 0; i < p->nsheets; i++)
        if (p->sheets[i].state == 1) return true;
    return false;
}

static struct image *ico(const u8 *d, size_t n) {  // the biggest picture (up to 64 pixels) of an icon file
    int k = d[4] | d[5] << 8, best = -1, bw = 0, bb = 0;
    for (int i = 0; i < k && 6 + i * 16 + 16 <= (int)n; i++) {
        const u8 *e = d + 6 + i * 16;
        int w = e[0] ? e[0] : 256, b = e[6] | e[7] << 8;
        if (best < 0 || (w <= 64 ? bw > 64 || w > bw || (w == bw && b > bb) : bw > 64 && w < bw)) {
            best = i;
            bw = w;
            bb = b;
        }
    }
    if (best < 0) return NULL;
    const u8 *e = d + 6 + best * 16;
    u32 len = e[8] | e[9] << 8 | e[10] << 16 | (u32)e[11] << 24,
        off = e[12] | e[13] << 8 | e[14] << 16 | (u32)e[15] << 24;
    if (off >= n || len > n - off || len < 40) return NULL;
    const u8 *p = d + off;
    if (!memcmp(p, "\x89PNG", 4)) return image_decode(p, len);
    int w = p[4] | p[5] << 8, h = (p[8] | p[9] << 8) / 2, bits = p[14] | p[15] << 8, hs = p[0] | p[1] << 8,
        nc = p[32] | p[33] << 8;
    if (w < 1 || h < 1 || w > 256 || h > 256 || (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32) ||
        hs < 40)
        return NULL;
    if (bits <= 8 && !nc) nc = 1 << bits;
    if (bits > 8) nc = 0;
    size_t row = (w * bits + 31) / 32 * 4, mrow = (w + 31) / 32 * 4, at = hs + nc * 4;
    if (nc > 256 || at + row * h > len) return NULL;
    bool mask = at + row * h + mrow * h <= len, any = false;
    struct image *m = image_new(w, h);
    if (!m) return NULL;
    for (int y = 0; y < h; y++) {
        const u8 *q = p + at + row * (h - 1 - y), *a = p + at + row * h + mrow * (h - 1 - y);
        for (int x = 0; x < w; x++) {
            u32 c;
            if (bits == 32) {
                c = q[x * 4] | q[x * 4 + 1] << 8 | q[x * 4 + 2] << 16 | (u32)q[x * 4 + 3] << 24;
                any |= c >> 24;
            } else if (bits == 24) c = q[x * 3] | q[x * 3 + 1] << 8 | q[x * 3 + 2] << 16 | 0xFF000000;
            else {
                int v = q[x * bits / 8] >> (8 - bits - x * bits % 8) & ((1 << bits) - 1);
                if (v >= nc) v = 0;
                const u8 *g = p + hs + v * 4;
                c = g[0] | g[1] << 8 | g[2] << 16 | 0xFF000000;
            }
            if (bits < 32 && mask && a[x / 8] >> (7 - x % 8) & 1) c = 0;
            m->px[y * w + x] = c;
        }
    }
    for (int i = 0; i < w * h; i++) m->px[i] = premul(bits == 32 && !any ? m->px[i] | 0xFF000000 : m->px[i]);
    return m;
}

struct image *web_picture(const char *d, size_t n, const char *type, int *w, int *h) {
    if (n > 22 && !memcmp(d, "\0\0\1\0", 4)) {
        struct image *m = ico((const u8 *)d, n);
        if (m) {
            *w = m->w;
            *h = m->h;
        }
        return m;
    }
    size_t i = 0;
    while (i < n && isspace((u8)d[i])) i++;
    if ((type && strstr(type, "svg")) || (n - i > 5 && d[i] == '<' && memmem(d, MIN(n, 4096), "<svg", 4)) ||
        (n > 3 && !memcmp(d, "\xEF\xBB\xBF<", 4))) {
        struct arena a = { 0 };
        struct node *s = svg_parse(&a, d, n);
        struct image *m = NULL;
        if (s) {
            float x, y;
            svg_size(s, &x, &y);
            if (x >= 1 && y >= 1) {
                float k = MIN(MAX(1, 256 / MAX(x, y)), 1600 / MAX(x, y));
                if (x * k * 2 <= 1600) k *= 2;
                *w = ceilf(x);
                *h = ceilf(y);
                m = svg_image(s, ceilf(x * k), ceilf(y * k), 0xFF000000);
            }
        }
        arena_free(&a);
        draw_done();
        return m;
    }
    struct image *m = image_decode(d, n);
    if (!m) return NULL;
    *w = m->w;
    *h = m->h;
    float k = sqrtf(2.4e6f / ((float)m->w * m->h));
    if (k < 1) {
        struct image *t = image_scaled(m, MAX(1, m->w * k), MAX(1, m->h * k));
        if (t) {
            image_free(m);
            m = t;
        }
    }
    return m;
}

// ---- styles and layout when something changed ---------------------------------------------------
static struct wbox *box_of(struct wbox *b, const struct node *n) {
    if (b->n == n && b->k != K_TEXT && b->s == n->st) return b;
    for (struct wbox *c = b->first; c; c = c->next) {
        struct wbox *r = box_of(c, n);
        if (r) return r;
    }
    return NULL;
}

static float top_of(struct page *p, struct node *n) {
    for (int i = 0; n && i < 400; n = next_node(n, p->root), i++) {
        if (n->text_node || !n->st) continue;
        struct wbox *b = box_of(p->box, n);
        if (b) return b->k == K_INLINE ? b->ay + b->y : b->ay;
    }
    return -1;
}

static struct node *named(struct page *p, const char *name) {
    char d[256];
    int n = 0;
    for (const char *s = name; *s && n < 255; s++)
        if (*s == '%' && isxdigit((u8)s[1]) && isxdigit((u8)s[2])) {
            char h[3] = { s[1], s[2], 0 };
            d[n++] = strtol(h, NULL, 16);
            s += 2;
        } else d[n++] = *s;
    d[n] = 0;
    for (struct node *k = p->root; k; k = next_node(k, p->root)) {
        if (k->id && (!strcmp(k->id, d) || !strcmp(k->id, name))) return k;
        const char *a = k->tag == T_a ? attr(k, "name") : NULL;
        if (a && !strcmp(a, d)) return k;
    }
    return NULL;
}

void page_anchor(struct page *p, const char *name) {
    snprintf(p->target, sizeof(p->target), "%s", name);
    p->jump = true;
    if (css_uses_state(p->css)) p->restyle = true;
}

static void prepare(struct page *p, float vw, float vh) {
    struct media m = { vw, vh, T.dark };
    bool other = p->media.w != vw || p->media.h != vh || p->media.dark != m.dark;
    if (other && !p->restyle && (!p->box || p->media.dark != m.dark || css_media_changed(p->css, &m)))
        p->restyle = true;
    if (other) p->relayout = true;
    p->media = m;
    if (!p->restyle && !p->relayout) return;
    int keep_ = -1;
    float was = 0;
    if (p->box && p->sc.y > 0 && !p->jump)
        for (int i = 0; i < p->nruns; i++)
            if (p->runs[i].r.y * p->zoom >= p->sc.y) {
                keep_ = i;
                was = p->runs[i].r.y;
                break;
            }
    int runs = p->nruns;
    p->vw = vw;
    p->vh = vh;
    if (p->restyle) {
        css_style(p->css, p->root, &p->media, p->base, p->target);
        p->dark = css_dark(p->css);
        p->box = box_build(p);
        const struct style *a = p->root->st, *b = p->body ? p->body->st : NULL;
        bool ha = a && (a->bg >> 24 || a->bg_img || a->grad_kind);
        p->back = ha ? a : b;
        color c = p->dark ? 0xFF16161A : 0xFFFFFFFF;
        if (p->back && p->back->bg >> 24)
            c = p->back->bg >> 24 == 255 ? p->back->bg : mix(c, p->back->bg | 0xFF000000, (p->back->bg >> 24) / 255.0f);
        p->canvas = c;
    }
    box_layout(p, vw, vh);
    p->restyle = p->relayout = false;
    p->find_stale = true;
    if (runs != p->nruns) memset(&p->sel, 0, sizeof(p->sel));
    if (keep_ >= 0 && runs == p->nruns) {
        float d = (p->runs[keep_].r.y - was) * p->zoom;
        if (fabsf(d) > 0.5f) {
            p->sc.y += d;
            p->sc.to += d;
        }
    }
    p->sc.h = p->h * p->zoom;
}

// ---- drawing ------------------------------------------------------------------------------------
// while a page is drawn; the canvas and the mouse are in page units
static struct {
    struct ui *u;
    struct canvas *c;
    struct page *p;
    bool inside;
} G;

struct late {
    struct wbox *b;
    float dx, dy, op;
    struct rect clip;
    struct box px;
    int z, seq;
};

struct pile {
    struct late *v;
    int n, cap;
};

static struct rect both(struct rect a, struct rect b) {
    float x0 = MAX(a.x, b.x), y0 = MAX(a.y, b.y), x1 = MIN(a.x + a.w, b.x + b.w), y1 = MIN(a.y + a.h, b.y + b.h);
    return R(x0, y0, MAX(x1 - x0, 0), MAX(y1 - y0, 0));
}

static bool out(struct rect r) {
    struct rect c = G.u->clip;
    return r.y > c.y + c.h || r.y + r.h < c.y || r.x > c.x + c.w || r.x + r.w < c.x;
}

static bool unseen(const struct wbox *b, float dx, float dy) {
    return out(R(b->ext.x0 + dx, b->ext.y0 + dy, b->ext.x1 - b->ext.x0, b->ext.y1 - b->ext.y0));
}

static void hot(struct rect r, struct node *n) {
    struct page *p = G.p;
    r = both(r, G.u->clip);
    if (r.w <= 0 || r.h <= 0) return;
    if (p->nhots == p->caphots) p->hots = realloc(p->hots, (p->caphots = p->caphots * 2 + 64) * sizeof(*p->hots));
    p->hots[p->nhots++] = (struct hot){ r, n };
}

static float radius(const struct style *s, int i, struct rect r) {
    float v = s->r[i], m = MIN(r.w, r.h);
    if (v < 0) v = -v * m / 100;
    return clampf(v, 0, m / 2);
}

static bool even(const struct style *s) { return s->r[0] == s->r[1] && s->r[1] == s->r[2] && s->r[2] == s->r[3]; }

static void corners(struct rect r, const float k[4], bool back) {  // the outline of a box with different corners
    const float q = (float)M_PI / 2;
    float x1 = r.x + r.w, y1 = r.y + r.h;
    if (!back) {
        p_move(r.x, r.y + k[0]);
        p_arc(r.x + k[0], r.y + k[0], k[0], k[0], 2 * q, 3 * q);
        p_arc(x1 - k[1], r.y + k[1], k[1], k[1], 3 * q, 4 * q);
        p_arc(x1 - k[2], y1 - k[2], k[2], k[2], 0, q);
        p_arc(r.x + k[3], y1 - k[3], k[3], k[3], q, 2 * q);
    } else {
        p_move(r.x, r.y + k[0]);
        p_arc(r.x + k[3], y1 - k[3], k[3], k[3], 2 * q, q);
        p_arc(x1 - k[2], y1 - k[2], k[2], k[2], q, 0);
        p_arc(x1 - k[1], r.y + k[1], k[1], k[1], 4 * q, 3 * q);
        p_arc(r.x + k[0], r.y + k[0], k[0], k[0], 3 * q, 2 * q);
    }
    p_close();
}

static void shape(const struct style *s, struct rect r) {
    p_begin(G.c);
    if (even(s) && s->r[0] <= -50 && fabsf(r.w - r.h) > 1) {
        p_move(r.x + r.w, r.y + r.h / 2);
        p_arc(r.x + r.w / 2, r.y + r.h / 2, r.w / 2, r.h / 2, 0, 2 * (float)M_PI);
        p_close();
        return;
    }
    float k[4];
    for (int i = 0; i < 4; i++) k[i] = radius(s, i, r);
    corners(r, k, false);
}

static bool oval(const struct style *s, struct rect r) { return even(s) && s->r[0] <= -50 && fabsf(r.w - r.h) > 1; }

// the background colour in the shape of a picture: how many sites draw their icons
static void masked(const struct style *s, struct rect r, float op) {
    struct wimg *w = s->maskw;
    if (!w) {
        w = page_picture(G.p, s->mask);
        ((struct style *)s)->maskw = w;
    }
    if (!w) return;
    need(G.p, w);
    if (!w->m || !(s->bg >> 24)) return;
    float iw = w->w, ih = w->h;
    if (s->mask_fit == 1 || s->mask_fit == 2) {
        float a = r.w / iw, b = r.h / ih, q = s->mask_fit == 1 ? MAX(a, b) : MIN(a, b);
        iw *= q;
        ih *= q;
    } else if (s->mask_fit == 3) {
        float a = is_len(s->mask_w) ? css_len(s->mask_w, r.w) : -1,
              b = is_len(s->mask_h) ? css_len(s->mask_h, r.h) : -1;
        if (a < 0 && b >= 0) a = iw * b / ih;
        else if (b < 0 && a >= 0) b = ih * a / iw;
        if (a >= 0) {
            iw = a;
            ih = b;
        }
    }
    struct image *t = image_new(w->m->w, w->m->h);
    if (!t) return;
    u32 p = premul(alpha(s->bg, op));
    for (int i = 0; i < t->w * t->h; i++) t->px[i] = scale8(p, w->m->px[i] >> 24);
    struct box old = clip_to(G.c, r);
    draw_image(G.c, t, center(r, iw, ih), 0, 1);
    G.c->clip = old;
    image_free(t);
}

// colour, gradient and picture; area: where the picture is laid out
static void backdrop(const struct style *s, struct rect r, float op, struct rect area) {
    if (s->mask) {
        masked(s, r, op);
        return;
    }
    struct canvas *c = G.c;
    float k = radius(s, 0, r);
    bool simple = even(s) && !oval(s, r);
    if (s->bg >> 24) {
        if (simple) round_fill(c, r, k, alpha(s->bg, op));
        else {
            shape(s, r);
            p_fill(alpha(s->bg, op));
        }
    }
    if (s->grad_kind) {
        color a = alpha(s->grad[0], op), b = alpha(s->grad[1], op);
        shape(s, r);
        float t = s->grad_kind == 1 ? s->grad_angle * (float)M_PI / 180 : (float)M_PI, sx = sinf(t), sy = -cosf(t),
              l = (fabsf(r.w * sx) + fabsf(r.h * sy)) / 2, mx = r.x + r.w / 2, my = r.y + r.h / 2;
        p_fill_grad(a, b, mx - sx * l, my - sy * l, mx + sx * l, my + sy * l);
    }
    if (s->bg_img) {
        struct wimg *w = s->bgw;
        if (!w) {
            w = page_picture(G.p, s->bg_img);
            ((struct style *)s)->bgw = w;
        }
        if (!w) return;
        need(G.p, w);
        if (!w->m || area.w <= 0 || area.h <= 0) return;
        float iw = w->w, ih = w->h;
        if (s->bg_fit == 1 || s->bg_fit == 2) {
            float a = area.w / iw, b = area.h / ih, q = s->bg_fit == 1 ? MAX(a, b) : MIN(a, b);
            iw *= q;
            ih *= q;
        } else if (s->bg_fit == 3) {
            float a = is_len(s->bg_w) ? css_len(s->bg_w, area.w) : -1,
                  b = is_len(s->bg_h) ? css_len(s->bg_h, area.h) : -1;
            if (a < 0 && b >= 0) a = iw * b / ih;
            else if (b < 0 && a >= 0) b = ih * a / iw;
            if (a >= 0) {
                iw = a;
                ih = b;
            }
        }
        if (iw < 0.5f || ih < 0.5f) return;
        float x = area.x + css_len(s->bg_x, area.w - iw), y = area.y + css_len(s->bg_y, area.h - ih);
        bool rx = s->bg_rep & 1, ry = s->bg_rep & 2;
        struct box old = clip_to(c, r);
        struct rect v = both(r, G.u->clip);
        float x1 = x + iw, y1 = y + ih;
        if (rx) {
            if (w->w == 1) {
                x = r.x;
                iw = r.w;
                x1 = x + iw;
            } else {
                x -= ceilf((x - v.x) / iw) * iw;
                x1 = v.x + v.w;
            }
        }
        if (ry) {
            if (w->h == 1) {
                y = r.y;
                ih = r.h;
                y1 = y + ih;
            } else {
                y -= ceilf((y - v.y) / ih) * ih;
                y1 = v.y + v.h;
            }
        }
        int guard = 0;
        bool one = !rx && !ry;
        if (s->bg_fit == 1 && simple && k > 0) {
            draw_image(c, w->m, R(x, y, iw, ih), 0, op);
        } else
            for (float b = y; b < y1 && guard < 6000; b += ih)
                for (float a = x; a < x1 && guard < 6000; a += iw, guard++)
                    draw_image(c, w->m, R(a, b, iw, ih), one && simple && iw >= r.w ? k : 0, op);
        c->clip = old;
    }
}

// one border line, slanted at the corners
static void side(struct rect r, const float b[4], int i, int style, color col) {
    struct canvas *c = G.c;
    if (b[i] <= 0 || !(col >> 24)) return;
    float x1 = r.x + r.w, y1 = r.y + r.h;
    bool h = i == 0 || i == 2;
    float w = b[i];
    if (style == 2 || style == 3) {
        float len = h ? r.w : r.h, dash = style == 2 ? MAX(w * 3, 3) : w, gap = style == 2 ? MAX(w * 2, 3) : w,
              n = MAX(1, floorf((len + gap) / (dash + gap))), step = n > 1 ? (len - dash) / (n - 1) : 0;
        if (n > 2000) return;
        for (int k = 0; k < n; k++) {
            float a = k * step;
            struct rect q = h ? R(r.x + a, i == 0 ? r.y : y1 - w, dash, w) : R(i == 3 ? r.x : x1 - w, r.y + a, w, dash);
            if (style == 3 && w > 2) disc(c, q.x + q.w / 2, q.y + q.h / 2, w / 2, col);
            else fill(c, q, col);
        }
        return;
    }
    if (style == 4 && w >= 3) {
        float t[4];
        for (int k = 0; k < 4; k++) t[k] = b[k] / 3;
        side(r, t, i, 1, col);
        struct rect q =
            R(r.x + b[3] * 2 / 3, r.y + b[0] * 2 / 3, r.w - (b[1] + b[3]) * 2 / 3, r.h - (b[0] + b[2]) * 2 / 3);
        side(q, t, i, 1, col);
        return;
    }
    bool plain = h ? b[1] + b[3] == 0 : b[0] + b[2] == 0;
    if (plain || (w <= 1.5f && MAX(h ? b[1] : b[0], h ? b[3] : b[2]) <= 1.5f)) {
        fill(c,
            i == 0       ? R(r.x, r.y, r.w, w)
                : i == 2 ? R(r.x, y1 - w, r.w, w)
                : i == 3 ? R(r.x, r.y + b[0], w, r.h - b[0] - b[2])
                         : R(x1 - w, r.y + b[0], w, r.h - b[0] - b[2]),
            col);
        return;
    }
    p_begin(c);
    float ix0 = r.x + b[3], iy0 = r.y + b[0], ix1 = x1 - b[1], iy1 = y1 - b[2];
    switch (i) {
    case 0:
        p_move(r.x, r.y);
        p_line(x1, r.y);
        p_line(ix1, iy0);
        p_line(ix0, iy0);
        break;
    case 1:
        p_move(x1, r.y);
        p_line(x1, y1);
        p_line(ix1, iy1);
        p_line(ix1, iy0);
        break;
    case 2:
        p_move(x1, y1);
        p_line(r.x, y1);
        p_line(ix0, iy1);
        p_line(ix1, iy1);
        break;
    default:
        p_move(r.x, y1);
        p_line(r.x, r.y);
        p_line(ix0, iy0);
        p_line(ix0, iy1);
    }
    p_close();
    p_fill(col);
}

static void frame(const struct style *s, const float b[4], struct rect r, float op) {
    if (b[0] + b[1] + b[2] + b[3] <= 0) return;
    bool same = b[0] == b[1] && b[1] == b[2] && b[2] == b[3] && s->bstyle[0] == s->bstyle[1] &&
        s->bstyle[1] == s->bstyle[2] && s->bstyle[2] == s->bstyle[3] && s->bcol[0] == s->bcol[1] &&
        s->bcol[1] == s->bcol[2] && s->bcol[2] == s->bcol[3];
    float k = radius(s, 0, r);
    if (same && s->bstyle[0] == 1 && even(s) && !oval(s, r)) {
        if (s->bcol[0] >> 24) round_line(G.c, r, k, b[0], alpha(s->bcol[0], op));
        return;
    }
    if (same && (s->r[0] || s->r[1] || s->r[2] || s->r[3])) {
        if (!(s->bcol[0] >> 24)) return;
        shape(s, r);
        struct rect q = inset(r, b[0]);
        if (oval(s, r)) {
            p_move(q.x + q.w, q.y + q.h / 2);
            p_arc(q.x + q.w / 2, q.y + q.h / 2, q.w / 2, q.h / 2, 0, 2 * (float)M_PI);
        } else {
            float t[4];
            for (int i = 0; i < 4; i++) t[i] = MAX(radius(s, i, r) - b[0], 0);
            corners(q, t, false);
        }
        p_close();
        p_fill_eo(alpha(s->bcol[0], op));
        return;
    }
    for (int i = 0; i < 4; i++) side(r, b, i, s->bstyle[i], alpha(s->bcol[i], op));
}

static void shades(const struct style *s, struct rect r, float op, bool inner) {
    for (const struct shade *q = s->shadow; q; q = q->next) {
        if (q->inset != inner) continue;
        color c = alpha(q->c, op);
        float k = radius(s, 0, r);
        if (inner) {
            if (q->blur > 3) continue;
            float w = MAX(q->spread, 0);
            if (w > 0 && !q->x && !q->y) round_line(G.c, r, k, w, c);
            if (q->y > 0) fill(G.c, R(r.x, r.y, r.w, q->y), c);
            if (q->y < 0) fill(G.c, R(r.x, r.y + r.h + q->y, r.w, -q->y), c);
            if (q->x > 0) fill(G.c, R(r.x, r.y, q->x, r.h), c);
            if (q->x < 0) fill(G.c, R(r.x + r.w + q->x, r.y, -q->x, r.h), c);
            continue;
        }
        struct rect o = inset(r, -q->spread);
        if (o.w <= 0 || o.h <= 0) continue;
        if (q->blur < 0.5f) {
            if (!q->x && !q->y) {
                if (q->spread > 0) round_line(G.c, o, k ? k + q->spread : 0, q->spread, c);
            } else if (s->bg >> 24 == 255) round_fill(G.c, R(o.x + q->x, o.y + q->y, o.w, o.h), k, c);
            continue;
        }
        if (fabsf(q->x) > 3) o.x += q->x;
        shadow(G.c, o, k ? k + MAX(q->spread, 0) : 0, q->blur, q->y, c);
    }
}

static bool is_canvas(const struct wbox *b) { return b->s == G.p->back; }

static void skin(struct wbox *b, float dx, float dy, float op) {  // shadow, background and border of a box
    const struct style *s = b->s;
    if (s->hidden) return;
    struct rect r = R(b->ax + dx, b->ay + dy, b->w, b->h);
    if (b->k == K_TABLE && b->sh > 0) {
        r.y += b->sh;
        r.h -= b->sh;
    }
    if (b->k == K_ROW && b->gs && b->gs->bg >> 24) fill(G.c, r, alpha(b->gs->bg, op));
    if (s->shadow) shades(s, r, op, false);
    if (!is_canvas(b) && (s->bg >> 24 || s->bg_img || s->grad_kind))
        backdrop(s, r, op, R(r.x + b->b[3], r.y + b->b[0], r.w - b->b[1] - b->b[3], r.h - b->b[0] - b->b[2]));
    if (s->shadow) shades(s, r, op, true);
    if (b->k == K_ROW) {
        if (b->parent->s->collapse)
            for (int i = 0; i < 4; i++)
                if (s->bw[i] > 0) side(r, s->bw, i, s->bstyle[i], alpha(s->bcol[i], op));
        return;
    }
    frame(s, b->b, r, op);
    if (b->link && b->link == b->n && b->k != K_INLINE) hot(r, b->link);
}

static float x_at(const struct run *r, int n) { return box_text_w(r->st, r->s, CLAMP(n, 0, r->n)); }

static void stripe(int run, const struct mark *m, struct rect r, color col) {
    if (run < m->r0 || run > m->r1) return;
    const struct run *q = &G.p->runs[run];
    float a = run == m->r0 ? x_at(q, m->c0) : 0, b = run == m->r1 ? x_at(q, m->c1) : r.w;
    if (b > a) fill(G.c, R(r.x + a, r.y, b - a, r.h), col);
}

static void letters(struct frag *f, float dx, float dy, float op) {
    const struct style *s = f->b->s;
    if (s->hidden) return;
    struct page *p = G.p;
    struct rect r = R(f->b->ax + f->x + dx, f->b->ay + f->y + dy, f->w, f->h);
    if (f->run >= 0) p->runs[f->run].r = r;
    if (out(r)) return;
    if (f->b->link) hot(r, f->b->link);
    if (f->run >= 0) {
        if (p->sel.r1 > p->sel.r0 || p->sel.c1 > p->sel.c0) stripe(f->run, &p->sel, r, alpha(T.accent, 0.32f));
        if (p->find_n) {
            int lo = 0, hi = p->find_n;
            while (lo < hi) {
                int m = (lo + hi) / 2;
                if (p->found[m].r1 < f->run) lo = m + 1;
                else hi = m;
            }
            for (; lo < p->find_n && p->found[lo].r0 <= f->run; lo++)
                stripe(f->run, &p->found[lo], r, lo == p->find_at ? 0xFFFF9632 : 0x88FFD84D);
        }
    }
    int font = box_font(s);
    color col = alpha(s->col, op);
    if (s->spacing || s->wspacing) {
        float x = r.x;
        for (int i = 0; i < f->n;) {
            u32 cp;
            int l = utf8_get(f->s + i, &cp);
            if (l < 1) l = 1;
            text_n(G.c, font, s->fs, x, r.y, f->s + i, l, col);
            x += box_text_w(s, f->s + i, l);
            i += l;
        }
    } else text_n(G.c, font, s->fs, r.x, r.y, f->s, f->n, col);
    if (s->deco) {
        color d = s->dcol ? alpha(s->dcol, op) : col;
        float a = font_asc(font, s->fs), t = MAX(1, s->fs / 15);
        if (s->deco & 1) fill(G.c, R(r.x, r.y + a + MAX(1.2f, s->fs * 0.09f), r.w, t), d);
        if (s->deco & 2) fill(G.c, R(r.x, r.y + a - s->fs * 0.28f, r.w, t), d);
        if (s->deco & 4) fill(G.c, R(r.x, r.y + a - s->fs * 0.92f, r.w, t), d);
    }
}

static void flow(struct wbox *b, float dx, float dy, float op);
static void context(struct wbox *b, float dx, float dy, float op);

static struct node *form_of(struct page *p, struct node *n) {
    const char *f = attr(n, "form");
    if (f) return named(p, f);
    for (n = n->parent; n && n->tag != T_form; n = n->parent) {}
    return n;
}

static void submit(struct page *p, struct node *form, struct node *by);

static void changed(struct page *p) {
    if (css_uses_state(p->css)) p->restyle = true;
    G.u->again = true;
}

static void check(struct page *p, struct node *n) {
    struct control *c = n->ctl;
    if (attr(n, "disabled")) return;
    if (c->kind == CT_CHECK) c->checked = !c->checked;
    else {
        const char *nm = attr(n, "name");
        struct node *f = form_of(p, n);
        if (nm)
            for (struct node *k = p->root; k; k = next_node(k, p->root))
                if (k->ctl && k->ctl->kind == CT_RADIO && k != n && attr(k, "name") && !strcmp(attr(k, "name"), nm) &&
                    form_of(p, k) == f)
                    k->ctl->checked = false;
        c->checked = true;
    }
    changed(p);
}

// form controls: the box comes from the style sheet, the inside from the toolkit
static void field(struct wbox *b, struct rect r, struct rect in, float op) {
    struct ui *u = G.u;
    struct node *n = b->n;
    struct control *c = n->ctl;
    const struct style *s = b->s;
    struct theme old = T;
    bool off = attr(n, "disabled") != NULL;
    T.fs = s->fs;
    T.text = alpha(s->col, off ? op * 0.5f : op);
    T.faint = alpha(s->col, 0.45f * op);
    T.dim = alpha(s->col, 0.7f * op);
    u64 id = (u64)(uintptr_t)n * 0x9E3779B97F4A7C15ull | 1;
    if (b->k == K_ATOM && op < 0.02f && c->kind != CT_CHECK && c->kind != CT_RADIO) {
        T = old;
        return;
    }
    switch (c->kind) {
    case CT_TEXT:
    case CT_PASSWORD: {
        struct rect q = R(in.x - 2, r.y, in.w + 4, r.h);
        const char *h = attr(n, "placeholder");
        if (off || attr(n, "readonly")) {
            text_in(G.c, in, A_LEFT, F_REG, s->fs, *c->buf ? c->buf : h ? h : "", *c->buf ? T.text : T.faint);
            break;
        }
        int e = textbox(u, q, c->buf, c->size, h,
            E_PLAIN | (c->kind == CT_PASSWORD ? E_PASSWORD : 0) |
                (s->align == AL_CENTER       ? E_CENTER
                        : s->align == AL_END ? E_RIGHT
                                             : 0) |
                (attr(n, "autofocus") && !G.p->started ? E_FOCUS : 0));
        if (e == 1 && attr(n, "maxlength")) {
            int m = atoi(attr(n, "maxlength")), i = 0;
            while (c->buf[i] && (m > 0 || (c->buf[i] & 0xC0) == 0x80)) {
                m -= (c->buf[i] & 0xC0) != 0x80;
                i++;
            }
            if (atoi(attr(n, "maxlength")) > 0) c->buf[i] = 0;
        }
        if (e == 2) {
            struct node *f = form_of(G.p, n);
            if (f) submit(G.p, f, NULL);
        }
        break;
    }
    case CT_CHECK:
    case CT_RADIO: {
        float z = MIN(MIN(r.w, r.h), 22);
        struct rect q = center(r, z, z);
        bool round = c->kind == CT_RADIO;
        int h = off ? 0 : ui_hit(u, id, r);
        bool f = !off && focusable(u, id, q);
        if (h & H_CLICK || (f && ui_key(u, 0, KEY_SPACE))) check(G.p, n);
        if (op < 0.02f) break;
        float k = round ? z / 2 : z * 0.24f;
        color a = alpha(old.accent, op * (off ? 0.5f : 1));
        if (c->checked) {
            round_fill(G.c, q, k, a);
            if (round) disc(G.c, q.x + z / 2, q.y + z / 2, z * 0.2f, alpha(old.on_accent, op));
            else icon(G.c, "check", inset(q, z * 0.1f), alpha(old.on_accent, op));
        } else {
            round_fill(G.c, q, k, alpha(G.p->dark ? 0xFF222228 : 0xFFFFFFFF, op));
            round_line(G.c, q, k, 1.2f, alpha(G.p->dark ? 0xFF6A6A76 : 0xFF8E8E9A, op * (h & H_HOVER ? 1 : 0.85f)));
        }
        if (h & H_HOVER) u->cursor = CUR_HAND;
        break;
    }
    case CT_SELECT: {
        int h = off ? 0 : ui_hit(u, id, r);
        bool f = !off && focusable(u, id, r);
        const char *p = c->items;
        for (int i = 0; i < c->sel && *p; i++) {
            p += strcspn(p, "|");
            if (*p) p++;
        }
        char t[200];
        snprintf(t, sizeof(t), "%.*s", (int)strcspn(p, "|"), *p == ' ' ? p + 1 : p);
        t[strcspn(t, "|")] = 0;
        text_in(G.c, R(in.x, r.y, in.w, r.h), A_LEFT, box_font(s), s->fs, t, T.text);
        icon(G.c, "chevron-down", R(r.x + r.w - 19, r.y + r.h / 2 - 6, 12, 12), T.dim);
        if (h & H_HOVER) u->cursor = CUR_HAND;
        struct page *pg = G.p;
        float zm = pg->zoom;
        struct rect at = R((r.x * zm) - pg->sx, r.y * zm - floorf(pg->sc.y + 0.5f), r.w * zm, r.h * zm);
        if ((h & H_PRESS || (f && (ui_key(u, 0, KEY_SPACE) || ui_key(u, 0, KEY_ENTER) || ui_key(u, 0, KEY_DOWN)))) &&
            u->pop.id != id && c->size) {
            u->pop = (struct popup){ .id = id, .sel = c->sel, .hover = c->sel, .t = u->t, .fresh = true };
            u->pop_result_id = 0;
            u->active = 0;
            u->again = true;
        }
        if (u->pop.id == id) {
            u->pop.items = c->items;
            u->pop.at = R(at.x, at.y, at.w, at.h);
            pg->press = n;
        }
        if (u->pop_result_id == id) {
            u->pop_result_id = 0;
            if (u->pop_result >= 0) c->sel = u->pop_result;
            changed(pg);
        }
        break;
    }
    case CT_AREA: {
        struct edit *e = c->ed;
        e->size = s->fs;
        e->font = s->family == FA_MONO ? F_MONO : F_REG;
        e->ro = off || attr(n, "readonly");
        struct rect q = R(r.x - 6, r.y + 3, r.w + 8, r.h - 6);
        struct rect cl = u->clip;
        struct box bx = clip_to(G.c, r);
        ed_view(u, q, e);
        G.c->clip = bx;
        u->clip = cl;
        if (e->nl == 1 && !e->ln[0].n && attr(n, "placeholder"))
            text_wrap(G.c, R(in.x + 4, r.y + 6, in.w - 8, r.h - 8), 0, F_REG, s->fs, attr(n, "placeholder"), T.faint);
        break;
    }
    case CT_RANGE: {
        const char *lo = attr(n, "min"), *hi = attr(n, "max");
        T.accent = old.accent;
        slider(u, r, &c->v, lo ? atof(lo) : 0, hi ? atof(hi) : 100);
        break;
    }
    case CT_FILE:
        icon(G.c, "lock", R(in.x, in.y + in.h / 2 - 7, 14, 14), T.dim);
        text_in(G.c, R(in.x + 20, in.y, in.w - 20, in.h), A_LEFT, F_REG, s->fs - 1,
            "Veil cannot read or send your files", T.dim);
        break;
    case CT_BAR:
        T.line = alpha(s->col, 0.18f);
        progress(u, center(in, in.w, MIN(in.h, 8)), c->v);
        break;
    default: break;
    }
    T = old;
}

static void picture(struct wbox *b, struct rect r, struct rect in, float op) {
    struct node *n = b->n;
    const struct style *s = b->s;
    struct canvas *c = G.c;
    int t = n->tag;
    if (in.w < 0.5f || in.h < 0.5f) return;
    if (t == T_svg) {
        int w = ceilf(in.w * c->s), h = ceilf(in.h * c->s);
        if (w < 1 || h < 1 || w > 3000 || h > 3000) return;
        struct wimg *q = n->img;
        if (!q) q = n->img = get(&G.p->a, sizeof(*q));
        if (!q->m || q->w != w || q->h != h || q->state != (int)(s->col & 0x7FFFFFFF)) {
            image_free(q->m);
            q->m = svg_image(n, w, h, s->col);
            q->w = w;
            q->h = h;
            q->state = s->col & 0x7FFFFFFF;
        }
        if (q->m) draw_image(c, q->m, in, 0, op);
        return;
    }
    if (t == T_img || t == T_input || (t == T_video && b->img)) {
        struct wimg *w = b->img;
        if (w && w->m) {
            float k = radius(s, 0, r), iw = w->w, ih = w->h;
            struct rect q = in;
            if (s->fit && iw > 0 && ih > 0) {
                float a = in.w / iw, e = in.h / ih,
                      z = s->fit == 2 ? MAX(a, e)
                    : s->fit == 3     ? 1
                    : s->fit == 4     ? MIN(1, MIN(a, e))
                                      : MIN(a, e);
                q = center(in, iw * z, ih * z);
            }
            bool cut = q.w > in.w + 0.5f || q.h > in.h + 0.5f;
            float dw = q.w * c->s, dh = q.h * c->s;
            if (w->m->w > dw * 2.2f && w->m->h > dh * 2.2f && dw >= 1 && dh >= 1) {
                struct image *z = image_scaled(w->m, MAX(1, dw * 1.5f), MAX(1, dh * 1.5f));
                if (z) {
                    image_free(w->m);
                    w->m = z;
                }
            } else if (dw > w->m->w * 1.4f && w->w > w->m->w * 1.2f && G.u->t - w->asked > 3 &&
                (float)w->m->w * w->m->h < 2e6f) {
                w->state = 0;
                w->asked = G.u->t;
                image_free(w->m);
                w->m = NULL;
                need(G.p, w);
                return;
            }
            if (cut) {
                struct image *z = NULL;
                if (k > 1 && in.w * c->s < 1500 && in.h * c->s < 1500 &&
                    (z = image_new(ceilf(in.w * c->s), ceilf(in.h * c->s)))) {
                    struct canvas zc = image_canvas(z, 1);
                    draw_image(&zc, w->m, R((q.x - in.x) * c->s, (q.y - in.y) * c->s, dw, dh), 0, 1);
                    draw_image(c, z, in, k, op);
                    image_free(z);
                } else {
                    struct box o = clip_to(c, in);
                    draw_image(c, w->m, q, 0, op);
                    c->clip = o;
                }
            } else draw_image(c, w->m, q, k, op);
            if (t != T_video) return;
        } else {
            if (w && w->state < 2) {
                need(G.p, w);
                if (in.w > 30 && in.h > 20) round_fill(c, in, MIN(radius(s, 0, r), 8), alpha(s->col, 0.05f * op));
                return;
            }
            if (t != T_video) {
                const char *alt = attr(n, "alt");
                if (in.w > 14 && in.h > 12 && !(alt && !*alt)) {
                    color k = alpha(s->col, 0.6f * op);
                    if (in.w > 60 && in.h > 30) round_line(c, in, 4, 1, alpha(s->col, 0.15f * op));
                    icon(c, "image",
                        in.h > 60 ? center(R(in.x, in.y, in.w, in.h - 20), 22, 22)
                                  : R(in.x + 2, in.y + in.h / 2 - 8, 16, 16),
                        k);
                    if (alt && in.w > 40) {
                        if (in.h > 60)
                            text_in(c, R(in.x + 6, in.y + in.h / 2 + 6, in.w - 12, 18), A_CENTER, F_REG, 12, alt, k);
                        else text_in(c, R(in.x + 21, in.y, in.w - 22, in.h), A_LEFT, F_REG, 12.5f, alt, k);
                    }
                }
                return;
            }
        }
    }
    const char *src = attr(n, "src"),
               *what = t == T_video ? "Video"
        : t == T_audio              ? "Sound"
                                    : "Page inside this page",
               *ic = t == T_video ? "play"
        : t == T_audio            ? "music"
                                  : "globe";
    if (!src)
        for (struct node *k = n->first; k && !src; k = next_node(k, n))
            if (k->tag == T_source) src = attr(k, "src");
    char host[256] = "";
    if (src) {
        char a[2048];
        if (absolute(G.p, src, a, sizeof(a)) && strstr(a, "://"))
            snprintf(host, sizeof(host), "%.*s", (int)strcspn(strstr(a, "://") + 3, "/"), strstr(a, "://") + 3);
    }
    bool shown = t == T_video && b->img && b->img->m;
    if (!shown) round_fill(c, in, 7, alpha(s->col, 0.05f * op));
    if (in.h < 60) {
        icon(c, ic, R(in.x + 10, in.y + in.h / 2 - 9, 18, 18), alpha(s->col, op));
        text_in(c, R(in.x + 36, in.y, in.w - 44, in.h), A_LEFT, F_MED, 13,
            *host ? sfmt("%s from %s", what, host) : what, alpha(s->col, 0.8f * op));
        return;
    }
    float y = in.y + in.h / 2;
    disc(c, in.x + in.w / 2, y - 14, 20, shown ? 0xC0000000 : alpha(s->col, 0.1f * op));
    icon(c, ic, R(in.x + in.w / 2 - 10, y - 24, 20, 20), shown ? 0xFFFFFFFF : alpha(s->col, op));
    if (!shown) {
        text_in(c, R(in.x + 8, y + 12, in.w - 16, 18), A_CENTER, F_MED, 13, what, alpha(s->col, 0.85f * op));
        if (*host) text_in(c, R(in.x + 8, y + 30, in.w - 16, 16), A_CENTER, F_REG, 12, host, alpha(s->col, 0.6f * op));
    }
}

static void atom(struct wbox *b, float dx, float dy, float op) {
    if (b->s->hidden) return;
    struct rect r = R(b->ax + dx, b->ay + dy, b->w, b->h);
    if (out(r)) return;
    skin(b, dx, dy, op);
    struct rect in = R(r.x + b->b[3] + b->p[3], r.y + b->b[0] + b->p[0], r.w - b->b[1] - b->b[3] - b->p[1] - b->p[3],
        r.h - b->b[0] - b->b[2] - b->p[0] - b->p[2]);
    if (b->n->ctl && b->n->ctl->kind != CT_IMAGE) {
        field(b, r, in, op);
        return;
    }
    picture(b, r, in, op);
    if (b->link) hot(r, b->link);
    if (b->n->tag == T_img && inside(both(r, G.u->clip), G.u->mx, G.u->my)) G.p->pic = b->n;
}

static bool apart(const struct wbox *b) {
    const struct style *s = b->s;
    return b->k != K_TEXT && b->k != K_BR && b->k != K_WBR && (s->pos != PO_STATIC || s->opacity < 1 || s->moves) &&
        !(b->n == NULL);
}

static bool own_stack(const struct wbox *b) {
    return !b->s->z_auto || b->s->opacity < 1 || b->s->moves || b->s->pos >= PO_FIXED;
}

struct cut {
    struct rect clip;
    struct box px;
    bool on;
};

static struct cut cut_in(struct wbox *b, float *dx, float *dy) {  // clips to a box that hides what sticks out
    struct cut k = { 0 };
    const struct style *s = b->s;
    if (!(s->clip_x || s->clip_y) || b->k == K_INLINE || b->grown || b->k == K_ATOM || b->k == K_TEXT ||
        b->k == K_TABLE || (b->n && (b->n->tag == T_html || b->n->tag == T_body)))
        return k;
    struct rect r = R(b->ax + *dx + b->b[3], b->ay + *dy + b->b[0], b->w - b->b[1] - b->b[3], b->h - b->b[0] - b->b[2]);
    k.on = true;
    k.clip = G.u->clip;
    k.px = clip_to(G.c, r);
    G.u->clip = both(k.clip, r);
    if (s->clip_x == 2 || s->clip_y == 2) {
        struct node *n = b->n;
        if (n) {
            n->sx = clampf(n->sx, 0, MAX(b->sw - r.w, 0));
            n->sy = clampf(n->sy, 0, MAX(b->sh - r.h, 0));
            *dx -= n->sx;
            *dy -= n->sy;
        }
    }
    return k;
}

static void cut_out(struct wbox *b, struct cut *k, float dx, float dy, bool bars) {
    if (!k->on) return;
    const struct style *s = b->s;
    struct ui *u = G.u;
    struct rect r = R(b->ax + dx + b->b[3], b->ay + dy + b->b[0], b->w - b->b[1] - b->b[3], b->h - b->b[0] - b->b[2]);
    if (bars && b->n && (s->clip_x == 2 || s->clip_y == 2)) {
        struct node *n = b->n;
        float mx = b->sw - r.w, my = b->sh - r.h;
        bool over = inside(both(r, k->clip), u->mx, u->my) && u->layer >= u->top_layer;
        if (over && my > 1 && s->clip_y == 2 && u->wheel && !(u->mods & M_SHIFT)) {
            float t = clampf(n->sy + u->wheel * 60, 0, my);
            if (t != n->sy) {
                n->sy = t;
                u->wheel = 0;
                u->again = true;
            }
        }
        if (over && mx > 1) {
            float d = u->wheel_x + (u->mods & M_SHIFT || my <= 1 ? 0 : 0) + (u->mods & M_SHIFT ? u->wheel : 0);
            if (d) {
                float t = clampf(n->sx + d * 60, 0, mx);
                if (t != n->sx) {
                    n->sx = t;
                    u->wheel_x = 0;
                    if (u->mods & M_SHIFT) u->wheel = 0;
                    u->again = true;
                }
            }
        }
        color c = alpha(s->col, over ? 0.4f : 0.22f);
        if (my > 1 && s->clip_y == 2) {
            float h = MAX(20, r.h * r.h / b->sh);
            round_fill(G.c, R(r.x + r.w - 6, r.y + (r.h - h) * n->sy / my + 1, 4, h - 2), 2, c);
        }
        if (mx > 1 && s->clip_x == 2) {
            float w = MAX(24, r.w * r.w / b->sw), x = r.x + (r.w - w) * n->sx / mx;
            struct rect q = R(r.x, r.y + r.h - 9, r.w, 9);
            u64 id = (u64)(uintptr_t)n * 0x9E3779B97F4A7C15ull | 3;
            int h = ui_hit(u, id, q);
            if (h & H_DOWN) {
                n->sx = clampf((u->mx - r.x - w / 2) / MAX(r.w - w, 1), 0, 1) * mx;
                u->again |= u->dx != 0;
            }
            round_fill(G.c, R(x + 1, r.y + r.h - 6, w - 2, 4), 2, c);
        }
    }
    G.c->clip = k->px;
    u->clip = k->clip;
}

static void blocks(struct wbox *b, float dx, float dy, float op) {  // first the backgrounds of all blocks …
    struct cut k = cut_in(b, &dx, &dy);
    if (!b->lines)
        for (struct wbox *c = b->first; c; c = c->next)
            if (!c->abs && !c->flt && !c->inl && !apart(c) && c->k != K_ATOM && !unseen(c, dx, dy)) {
                skin(c, dx, dy, op);
                blocks(c, dx, dy, op);
            }
    if (k.on) {
        G.c->clip = k.px;
        G.u->clip = k.clip;
    }
}

static void floats(struct wbox *b, float dx, float dy, float op) {  // … then what stands at the sides …
    struct cut k = cut_in(b, &dx, &dy);
    for (struct wbox *c = b->first; c; c = c->next) {
        if (c->k == K_TEXT || c->abs || apart(c) || (c->k != K_INLINE && unseen(c, dx, dy))) continue;
        if (c->flt) {
            if (c->k == K_ATOM) atom(c, dx, dy, op);
            else flow(c, dx, dy, op);
        } else if (c->k == K_INLINE || (!c->inl && c->k != K_ATOM)) floats(c, dx, dy, op);
    }
    if (k.on) {
        G.c->clip = k.px;
        G.u->clip = k.clip;
    }
}

static void content(struct wbox *b, float dx, float dy, float op) {  // … and then text and pictures
    float ox = dx, oy = dy;
    struct cut k = cut_in(b, &dx, &dy);
    if (b->mark && !b->s->hidden && b->base1 >= 0) {
        const struct style *s = b->s;
        int f = box_font(s);
        if (f != F_MONO && f != F_MONOBOLD && *b->mark & 0x80) f = F_REG;
        float w = text_w(f, s->fs, b->mark), z = s->fs;
        if (s->list >= 1 && s->list <= 3) z *= 1.15f;
        text(G.c, f, z, b->ax + ox + b->b[3] + b->p[3] - w - (s->list <= 3 ? 9 : 7),
            b->ay + oy + b->base1 - font_asc(f, z), b->mark, alpha(s->col, op));
    }
    if (b->lines) {
        for (int i = 0; i < b->nfrags; i++) {
            struct frag *f = &b->frags[i];
            if (f->k == FR_TEXT) {
                bool in = false;
                for (struct wbox *q = f->b->parent; q && q != b && !in; q = q->parent)
                    in = apart(q) && q->s->opacity < 1;
                letters(f, dx, dy, in ? op * f->b->parent->s->opacity : op);
            } else if (f->k == FR_DECO) {
                const struct style *s = f->b->s;
                if (s->hidden) continue;
                struct rect r = R(f->b->ax + f->x + dx, f->b->ay + f->y + dy, f->w, f->h);
                if (out(r)) continue;
                if (s->shadow) shades(s, r, op, false);
                backdrop(s, r, op, r);
                frame(s, s->bw, r, op);
                if (f->b->link) hot(r, f->b->link);
            } else if (!apart(f->b)) {
                if (f->b->k == K_ATOM) atom(f->b, dx, dy, op);
                else if (!unseen(f->b, dx, dy)) flow(f->b, dx, dy, op);
            }
        }
    } else
        for (struct wbox *c = b->first; c; c = c->next) {
            if (c->abs || c->flt || apart(c) || unseen(c, dx, dy)) continue;
            if (c->k == K_ATOM) atom(c, dx, dy, op);
            else content(c, dx, dy, op);
        }
    cut_out(b, &k, ox, oy, true);
}

static void flow(struct wbox *b, float dx, float dy, float op) {
    skin(b, dx, dy, op);
    blocks(b, dx, dy, op);
    floats(b, dx, dy, op);
    content(b, dx, dy, op);
}

// everything below b that is painted on its own, with its place and clip
static void gather(struct wbox *b, float dx, float dy, float op, struct pile *l) {
    struct rect clip = G.u->clip;
    struct box px = G.c->clip;
    struct cut k = cut_in(b, &dx, &dy);
    for (struct wbox *c = b->first; c; c = c->next) {
        if (c->k == K_TEXT || c->k == K_BR || c->k == K_WBR) continue;
        bool on = apart(c);
        if (on && c->k == K_INLINE) on = false;
        if (c->k != K_INLINE && !on && unseen(c, dx, dy)) continue;
        if (on) {
            bool esc = k.on && c->abs && b->s->pos == PO_STATIC;
            if (l->n == l->cap) l->v = realloc(l->v, (l->cap = l->cap * 2 + 32) * sizeof(*l->v));
            l->v[l->n] = (struct late){ c, dx, dy, op, esc ? clip : G.u->clip, esc ? px : G.c->clip,
                c->s->z_auto ? 0 : c->s->z, l->n };
            l->n++;
            if (own_stack(c)) continue;
        }
        if (c->k != K_ATOM) gather(c, dx, dy, op, l);
    }
    if (k.on) {
        G.c->clip = k.px;
        G.u->clip = k.clip;
    }
}

static int by_z(const void *a, const void *b) {
    const struct late *x = a, *y = b;
    return x->z != y->z ? (x->z < y->z ? -1 : 1) : x->seq - y->seq;
}

static void one(struct late *t) {
    struct wbox *b = t->b;
    struct rect c = G.u->clip;
    struct box px = G.c->clip;
    G.u->clip = t->clip;
    G.c->clip = t->px;
    float op = t->op * b->s->opacity;
    if (op > 0.01f && !unseen(b, t->dx, t->dy)) {
        if (b->k == K_ATOM) atom(b, t->dx, t->dy, op);
        else if (own_stack(b)) context(b, t->dx, t->dy, op);
        else flow(b, t->dx, t->dy, op);
    } else if (b->k == K_ATOM && b->n->ctl && !unseen(b, t->dx, t->dy)) atom(b, t->dx, t->dy, 0);
    G.u->clip = c;
    G.c->clip = px;
}

static void context(struct wbox *b, float dx, float dy, float op) {
    static int deep;
    if (deep > 40) return;
    deep++;
    struct pile l = { 0 };
    gather(b, dx, dy, op, &l);
    if (l.n > 1) qsort(l.v, l.n, sizeof(*l.v), by_z);
    skin(b, dx, dy, op);
    int i = 0;
    for (; i < l.n && l.v[i].z < 0; i++) one(&l.v[i]);
    blocks(b, dx, dy, op);
    floats(b, dx, dy, op);
    content(b, dx, dy, op);
    for (; i < l.n; i++) one(&l.v[i]);
    free(l.v);
    deep--;
}

// ---- forms and links ----------------------------------------------------------------------------
static void enc(struct str *o, const char *s) {
    for (; *s; s++)
        if (isalnum((u8)*s) || strchr("-_.*", *s)) put(o, s, 1);
        else if (*s == ' ') put(o, "+", 1);
        else if (*s == '\n') put(o, "%0D%0A", 6);
        else {
            char b[8];
            snprintf(b, sizeof(b), "%%%02X", (u8)*s);
            put(o, b, 3);
        }
}

static void pair(struct str *o, const char *k, const char *v) {
    if (o->n) put(o, "&", 1);
    enc(o, k);
    put(o, "=", 1);
    enc(o, v);
}

static bool is_field(struct page *p, struct node *n, struct node *form) {
    return (n->tag == T_input || n->tag == T_select || n->tag == T_textarea || n->tag == T_button) &&
        !attr(n, "disabled") && form_of(p, n) == form;
}

static char *option_value(struct node *n, int sel) {  // what the chosen line of a list stands for
    int i = 0;
    for (struct node *o = n->first; o; o = next_node(o, n))
        if (o->tag == T_option && i++ == sel) {
            const char *v = attr(o, "value");
            if (v) return strdup(v);
            struct str q = { 0 };
            put(&q, "", 0);
            for (struct node *t = o->first; t; t = next_node(t, o))
                if (t->text_node)
                    for (int z = 0; z < t->len; z++) {
                        bool sp = isspace((u8)t->text[z]);
                        if (!sp || (q.n && q.b[q.n - 1] != ' ')) put(&q, sp ? " " : t->text + z, 1);
                    }
            while (q.n && q.b[q.n - 1] == ' ') q.b[--q.n] = 0;
            return q.b;
        }
    return strdup("");
}

// the first field that is not filled in as the page asks for
static struct node *unfit(struct page *p, struct node *form, const char **why) {
    for (struct node *n = p->root; n; n = next_node(n, p->root)) {
        if (!is_field(p, n, form) || n->tag == T_button || attr(n, "readonly")) continue;
        struct control *c = page_control(p, n);
        bool must = attr(n, "required") != NULL, bad = false;
        *why = "Fill in this field first";
        const char *t = attr(n, "type"), *ml = attr(n, "minlength");
        switch (c->kind) {
        case CT_TEXT:
        case CT_PASSWORD: {
            int k = 0;
            for (const char *s = c->buf; *s; s++) k += (*s & 0xC0) != 0x80;
            bad = must && !k;
            if (bad || !k || !t) break;
            if (!strcasecmp(t, "email")) {
                const char *a = strchr(c->buf, '@');
                bad = !a || a == c->buf || !a[1] || strchr(c->buf, ' ');
                *why = "This is not an e-mail address";
            } else if (!strcasecmp(t, "url")) {
                bad = !strstr(c->buf, ":");
                *why = "This is not a complete address (https://…)";
            } else if (!strcasecmp(t, "number")) {
                char *e;
                strtod(c->buf, &e);
                bad = *e;
                *why = "This is not a number";
            }
            if (!bad && ml && k < atoi(ml)) {
                bad = true;
                *why = "This is too short";
            }
            break;
        }
        case CT_AREA:
            if (must) {
                char *x = ed_text(c->ed, NULL);
                bad = !*x;
                free(x);
            }
            break;
        case CT_CHECK:
            bad = must && !c->checked;
            *why = "This box has to be ticked";
            break;
        case CT_SELECT:
            if (must) {
                char *x = option_value(n, c->sel);
                bad = !*x;
                free(x);
                *why = "Choose something here first";
            }
            break;
        case CT_RADIO:
            if (must) {
                const char *nm = attr(n, "name");
                bad = true;
                for (struct node *q = p->root; q && bad; q = next_node(q, p->root))
                    if (q->tag == T_input && q->ctl && q->ctl->kind == CT_RADIO && q->ctl->checked &&
                        form_of(p, q) == form && nm && attr(q, "name") && !strcmp(attr(q, "name"), nm))
                        bad = false;
                *why = "Choose one of these first";
            }
            break;
        }
        if (bad) return n;
    }
    return NULL;
}

static void submit(struct page *p, struct node *form, struct node *by) {
    const char *why, *act = by && attr(by, "formaction") ? attr(by, "formaction") : attr(form, "action"),
                     *me = by && attr(by, "formmethod") ? attr(by, "formmethod") : attr(form, "method"),
                     *ty = by && attr(by, "formenctype") ? attr(by, "formenctype") : attr(form, "enctype");
    bool post = me && !strcasecmp(me, "post"), parts = post && ty && !strcasecmp(ty, "multipart/form-data");
    if (!attr(form, "novalidate") && !(by && attr(by, "formnovalidate"))) {
        struct node *n = unfit(p, form, &why);
        if (n) {
            say(why, true);
            p->focus = n;
            float y = top_of(p, n) * p->zoom;
            if (y >= 0 && (y < p->sc.y + 10 || y > p->sc.y + p->vh - 60)) p->sc.to = MAX(y - 120, 0);
            return;
        }
    }
    struct str q = { 0 };
    put(&q, "", 0);
    char line[64];
    if (parts) {
        u32 r[3];
        if (getrandom(r, sizeof(r), 0) < 0) return;
        snprintf(line, sizeof(line), "--------------------%08x%08x%08x", r[0], r[1], r[2]);
    }
#define PAIR(k, v)                                                       \
    do {                                                                 \
        const char *k_ = k, *v_ = v;                                     \
        if (!parts) {                                                    \
            pair(&q, k_, v_);                                            \
            break;                                                       \
        }                                                                \
        putf(&q, "%s\r\nContent-Disposition: form-data; name=\"", line); \
        for (const char *s_ = k_; *s_; s_++)                             \
            if (*s_ == '"') put(&q, "%22", 3);                           \
            else if (*s_ != '\n' && *s_ != '\r') put(&q, s_, 1);         \
        put(&q, "\"\r\n\r\n", 5);                                        \
        for (const char *s_ = v_; *s_; s_++)                             \
            if (*s_ == '\n') put(&q, "\r\n", 2);                         \
            else put(&q, s_, 1);                                         \
        put(&q, "\r\n", 2);                                              \
    } while (0)
    for (struct node *n = p->root; n; n = next_node(n, p->root)) {
        if (!is_field(p, n, form)) continue;
        const char *nm = attr(n, "name"), *v = attr(n, "value");
        struct control *c = page_control(p, n);
        if (!nm) nm = "";
        if (!*nm && c->kind != CT_IMAGE) continue;
        switch (c->kind) {
        case CT_TEXT:
        case CT_PASSWORD: PAIR(nm, c->buf); break;
        case CT_HIDDEN: PAIR(nm, v ? v : ""); break;
        case CT_CHECK:
        case CT_RADIO:
            if (c->checked) PAIR(nm, v ? v : "on");
            break;
        case CT_RANGE: {
            char b[32];
            snprintf(b, sizeof(b), "%g", roundf(c->v * 100) / 100);
            PAIR(nm, b);
            break;
        }
        case CT_AREA: {
            char *t = ed_text(c->ed, NULL);
            PAIR(nm, t);
            free(t);
            break;
        }
        case CT_SELECT:
            if (c->size) {
                char *o = option_value(n, c->sel);
                PAIR(nm, o);
                free(o);
            }
            break;
        case CT_SUBMIT:
            if (n == by) PAIR(nm, v ? v : "");
            break;
        case CT_IMAGE:
            if (n == by) {
                char b[80];
                snprintf(b, sizeof(b), "%.70s%sx", nm, *nm ? "." : "");
                PAIR(b, "1");
                b[strlen(b) - 1] = 'y';
                PAIR(b, "1");
            }
            break;
        }
    }
#undef PAIR
    char u[8192], t[2048];
    if (parts) putf(&q, "%s--\r\n", line);
    if (!act || !*act) snprintf(t, sizeof(t), "%s", p->url);
    else if (!absolute(p, act, t, sizeof(t))) {
        free(q.b);
        return;
    }
    t[strcspn(t, "#")] = 0;
    int how = attr(form, "target") && !strcasecmp(attr(form, "target"), "_blank");
    if (post) p->host.go(p->host.arg, t, q.b, how);
    else {
        t[strcspn(t, "?")] = 0;
        snprintf(u, sizeof(u), "%s?%s", t, q.b);
        p->host.go(p->host.arg, u, NULL, how);
    }
    free(q.b);
}

static void activate(struct page *p, struct node *n, int how) {
    const char *v;
    switch (n->tag) {
    case T_a:
    case T_area: {
        char u[4096];
        if (!(v = attr(n, "href")) || !absolute(p, v, u, sizeof(u)) || !strncasecmp(u, "javascript:", 11)) {
            if (v && !strncasecmp(v, "javascript:", 11))
                say("This link only works with scripts, which Veil does not run", false);
            return;
        }
        if (!how && *v == '#') {
            page_anchor(p, v + 1);
            char b[2048];
            snprintf(b, sizeof(b), "%.*s%s", (int)strcspn(p->url, "#"), p->url, v);
            snprintf(p->url, sizeof(p->url), "%s", b);
            return;
        }
        if (!how && attr(n, "download")) how = 2;
        p->host.go(p->host.arg, u, NULL, how);
        return;
    }
    case T_label: {
        const char *f = attr(n, "for");
        struct node *t = f ? named(p, f) : NULL;
        if (!t)
            for (struct node *k = n->first; k && !t; k = next_node(k, n))
                if (k->ctl && k->ctl->kind != CT_HIDDEN) t = k;
        if (!t || !t->ctl) return;
        if (t->ctl->kind == CT_CHECK || t->ctl->kind == CT_RADIO) check(p, t);
        else if (t->ctl->kind == CT_TEXT || t->ctl->kind == CT_PASSWORD) p->focus = t;
        else if (t->ctl->kind == CT_SUBMIT) activate(p, t, how);
        return;
    }
    case T_summary:
        n->parent->flags ^= NF_OPEN;
        p->restyle = true;
        return;
    case T_button:
    case T_input: {
        struct node *f = form_of(p, n);
        if (attr(n, "disabled") || !f || !n->ctl) return;
        if (n->ctl->kind == CT_SUBMIT || n->ctl->kind == CT_IMAGE) submit(p, f, n);
        else if (n->ctl->kind == CT_RESET)
            for (struct node *k = p->root; k; k = next_node(k, p->root))
                if (k->ctl && form_of(p, k) == f) {
                    struct control *c = k->ctl;
                    c->checked = c->checked0;
                    c->sel = c->sel0;
                    if (c->kind == CT_TEXT || c->kind == CT_PASSWORD) snprintf(c->buf, c->size, "%s", c->init);
                    if (c->ed) ed_set(c->ed, c->init, strlen(c->init));
                }
        return;
    }
    default: {
        v = attr(n, "src");
        if (!v)
            for (struct node *k = n->first; k && !v; k = next_node(k, n))
                if (k->tag == T_source) v = attr(k, "src");
        char u[2048];
        if (v && absolute(p, v, u, sizeof(u)))
            p->host.go(p->host.arg, u, NULL, n->tag == T_video || n->tag == T_audio ? 3 : how);
    }
    }
}

// ---- selecting and searching --------------------------------------------------------------------
static bool spot(struct page *p, float x, float y, int *run, int *at) {  // the character closest to a point
    int best = -1;
    float bd = 1e18f;
    for (int i = 0; i < p->nruns; i++) {
        struct rect r = p->runs[i].r;
        if (!p->runs[i].n) continue;
        float dy = y < r.y  ? r.y - y
            : y > r.y + r.h ? y - r.y - r.h
                            : 0,
              dx = x < r.x  ? r.x - x
            : x > r.x + r.w ? x - r.x - r.w
                            : 0,
              d = dy * 40 + dx;
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    if (best < 0) return false;
    struct run *q = &p->runs[best];
    float w = x - q->r.x, a = 0;
    int i = 0;
    if (y > q->r.y + q->r.h + 2) w = 1e9f;
    while (i < q->n) {
        u32 cp;
        int l = utf8_get(q->s + i, &cp);
        if (l < 1) l = 1;
        float z = box_text_w(q->st, q->s + i, l);
        if (a + z / 2 > w) break;
        a += z;
        i += l;
    }
    *run = best;
    *at = MIN(i, q->n);
    return true;
}

static const char *glue(const struct run *a, const struct run *b) {
    if (b->gap == 2) return "\n";
    if (a->blk != b->blk) return fabsf(a->r.y - b->r.y) < 3 && b->r.x > a->r.x ? "\t" : "\n";
    return b->gap || (b->r.y > a->r.y + a->r.h * 0.7f && a->n && a->s[a->n - 1] != ' ' && a->s[a->n - 1] != '-') ? " "
                                                                                                                 : "";
}

char *page_selected(struct page *p) {
    struct mark m = p->sel;
    if (m.r1 < m.r0 || (m.r0 == m.r1 && m.c1 <= m.c0) || m.r1 >= p->nruns) return NULL;
    struct str o = { 0 };
    put(&o, "", 0);
    for (int i = m.r0; i <= m.r1; i++) {
        struct run *r = &p->runs[i];
        if (i > m.r0) put(&o, glue(&p->runs[i - 1], r), -1);
        int a = i == m.r0 ? m.c0 : 0, b = i == m.r1 ? m.c1 : r->n;
        if (b > a) put(&o, r->s + a, b - a);
    }
    return o.b;
}

static u32 low(u32 c) {
    return c < 128 ? (u32)tolower(c)
        : (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F) ? c + 32
                                                                                                            : c;
}

static void search(struct page *p) {
    free(p->found);
    p->found = NULL;
    p->find_n = 0;
    p->find_stale = false;
    if (!*p->find) return;
    u32 w[128];
    int n = 0;
    for (const char *s = p->find; *s && n < 127;) {
        u32 c;
        int l = utf8_get(s, &c);
        s += l < 1 ? 1 : l;
        w[n++] = low(c);
    }
    size_t cap = 0, k = 0;
    for (int i = 0; i < p->nruns; i++) cap += p->runs[i].n + 2;
    u32 *t = malloc((cap + 1) * sizeof(*t));
    int *r = malloc((cap + 1) * sizeof(int) * 2), *c = r + cap + 1;
    for (int i = 0; i < p->nruns; i++) {
        struct run *q = &p->runs[i];
        if (i) {
            const char *g = glue(&p->runs[i - 1], q);
            if (*g) {
                t[k] = *g == ' ' ? ' ' : '\n';
                r[k] = i;
                c[k++] = 0;
            }
        }
        for (int j = 0; j < q->n;) {
            u32 cp;
            int l = utf8_get(q->s + j, &cp);
            if (l < 1) l = 1;
            t[k] = cp == 0xA0 ? ' ' : low(cp);
            r[k] = i;
            c[k++] = j;
            j += l;
        }
    }
    r[k] = p->nruns - 1;
    c[k] = p->nruns ? p->runs[p->nruns - 1].n : 0;
    int m = 0;
    for (size_t i = 0; n && i + n <= k && p->find_n < 5000; i++) {
        if (t[i] != w[0] || memcmp(t + i, w, n * sizeof(*w))) continue;
        if (p->find_n == m) p->found = realloc(p->found, (m = m * 2 + 64) * sizeof(*p->found));
        int e = i + n - 1;
        u32 cp;
        int l = r[e] < p->nruns && c[e] < p->runs[r[e]].n ? utf8_get(p->runs[r[e]].s + c[e], &cp) : 0;
        p->found[p->find_n++] = (struct mark){ r[i], c[i], r[e], c[e] + l };
        i += n - 1;
    }
    free(t);
    free(r);
    if (p->find_at >= p->find_n) p->find_at = p->find_n - 1;
}

void page_find(struct page *p, const char *what, int dir) {
    bool same = !strcmp(p->find, what);
    if (!same) {
        snprintf(p->find, sizeof(p->find), "%s", what);
        p->find_at = -1;
        p->find_stale = true;
    }
    if (p->find_stale) search(p);
    if (!p->find_n) {
        p->find_at = -1;
        return;
    }
    if (p->find_at < 0) {
        p->find_at = 0;
        for (int i = 0; i < p->find_n; i++)
            if (p->runs[p->found[i].r0].r.y * p->zoom >= p->sc.y - 2) {
                p->find_at = i;
                break;
            }
    } else if (same && dir) p->find_at = (p->find_at + dir + p->find_n) % p->find_n;
    p->find_jump = true;
}

// ---- the widget ---------------------------------------------------------------------------------
void page_view(struct ui *u, struct rect r, struct page *p) {
    float z = p->zoom, vw = r.w / z, vh = r.h / z;
    prepare(p, vw, vh);
    if (p->restyle || p->relayout) prepare(p, vw, vh);
    if (p->find_stale && *p->find) search(p);
    if (p->jump) {
        p->jump = false;
        struct node *n = *p->target ? named(p, p->target) : NULL;
        float y = n ? top_of(p, n) : !*p->target || !strcasecmp(p->target, "top") ? 0 : -1;
        if (y >= 0) {
            p->sc.h = p->h * z;
            p->sc.to = y * z;
            p->sc.y = p->sc.to;
        }
    }
    if (p->find_jump && p->find_at >= 0) {
        p->find_jump = false;
        struct rect q = p->runs[p->found[p->find_at].r0].r;
        float y = q.y * z;
        if (y < p->sc.to + 20 || y > p->sc.to + r.h - 60) p->sc.to = MAX(y - r.h * 0.35f, 0);
        if (q.x * z < p->sx || q.x * z > p->sx + r.w - 40) p->sx = MAX(q.x * z - 60, 0);
    }
    if (!u->was_typing && !u->key_used && !u->pop.id && u->layer >= u->top_layer) {
        int k = u->key;
        if (ui_key(u, 0, KEY_DOWN)) p->sc.to += 50;
        else if (ui_key(u, 0, KEY_UP)) p->sc.to -= 50;
        else if (k == KEY_SPACE && ui_key(u, 0, KEY_SPACE)) p->sc.to += r.h * 0.85f;
        else if (k == KEY_SPACE && ui_key(u, M_SHIFT, KEY_SPACE)) p->sc.to -= r.h * 0.85f;
        else if (ui_key(u, 0, KEY_PGDN)) p->sc.to += r.h * 0.9f;
        else if (ui_key(u, 0, KEY_PGUP)) p->sc.to -= r.h * 0.9f;
        else if (ui_key(u, 0, KEY_HOME)) p->sc.to = 0;
        else if (ui_key(u, 0, KEY_END)) p->sc.to = p->h * z;
        else if (ui_key(u, 0, KEY_RIGHT)) p->sx += 50;
        else if (ui_key(u, 0, KEY_LEFT)) p->sx -= 50;
        else if (ui_key(u, M_CTRL, 'A') && p->nruns)
            p->sel = (struct mark){ 0, 0, p->nruns - 1, p->runs[p->nruns - 1].n };
        else if (ui_key(u, M_CTRL, 'C')) {
            char *s = page_selected(p);
            if (s) {
                clipboard_set(s, -1);
                free(s);
            }
        }
    }
    float wide = MAX(p->w * z - r.w, 0);
    if (wide < 2) wide = 0;
    p->sx = clampf(p->sx, 0, wide);
    struct rect all = scroll_begin(u, r, &p->sc);
    (void)all;
    float sy = floorf(p->sc.y + 0.5f), sx = floorf(p->sx + 0.5f);
    u64 id = (u64)(uintptr_t)p * 0x9E3779B97F4A7C15ull | 1;
    int h = ui_hit(u, id, r);
    struct canvas *c = u->c, zc = *c;
    struct {
        float mx, my, dx, dy, px, py;
        struct rect clip;
    } old = { u->mx, u->my, u->dx, u->dy, u->press_x, u->press_y, u->clip };
    zc.s = c->s * z;
    zc.ox = (r.x + c->ox - sx) / z;
    zc.oy = (r.y + c->oy - sy) / z;
    float mx = u->mx = (old.mx - r.x + sx) / z, my = u->my = (old.my - r.y + sy) / z;
    u->dx /= z;
    u->dy /= z;
    u->press_x = (old.px - r.x + sx) / z;
    u->press_y = (old.py - r.y + sy) / z;
    u->clip = R((old.clip.x - r.x + sx) / z, (old.clip.y - r.y + sy) / z, old.clip.w / z, old.clip.h / z);
    u->c = &zc;
    G.u = u;
    G.c = &zc;
    G.p = p;
    p->nhots = 0;
    p->pic = NULL;
    if (h & H_PRESS) u->focus = 0;
    fill(&zc, u->clip, p->canvas);
    if (p->back && (p->back->grad_kind || p->back->bg_img)) {
        struct style s = *p->back;
        s.bg = 0;
        memset(s.r, 0, sizeof(s.r));
        backdrop(&s, R(0, 0, MAX(p->w, vw), MAX(p->h, vh)), 1,
            R(0, 0, MAX(p->w, vw), s.bg_fit == 1 ? MAX(vh, p->h) : MAX(p->h, vh)));
        ((struct style *)p->back)->bgw = s.bgw;
    }
    context(p->box, 0, 0, 1);
    struct node *over = NULL;
    if (h & (H_HOVER | H_DOWN) || u->mpressed)
        for (int i = p->nhots - 1; i >= 0 && !over; i--)
            if (inside(p->hots[i].r, mx, my)) over = p->hots[i].n;
    struct node *last = NULL;
    for (int i = 0; i < p->nhots; i++) {
        struct hot *q = &p->hots[i];
        if (q->n == last || q->n->tag == T_label) continue;
        last = q->n;
        u64 li = (u64)(uintptr_t)q->n * 0x9E3779B97F4A7C15ull | 1;
        if (focusable(u, li, q->r) && (ui_key(u, 0, KEY_ENTER) || (q->n->tag != T_a && ui_key(u, 0, KEY_SPACE)))) {
            activate(p, q->n, 0);
            u->again = true;
            break;
        }
    }
    p->started = true;
    if (p->focus) {
        struct control *k = p->focus->ctl;
        if (k && k->buf) u->focus = ptr_id(u, k->buf);
        p->focus = NULL;
        u->again = true;
    }
    bool popped = u->pop.id && p->press && p->press->ctl && p->press->ctl->kind == CT_SELECT;
    if (popped) {
        u->pop.at.x += r.x;
        u->pop.at.y += r.y;
    }
    u->c = c;
    u->mx = old.mx;
    u->my = old.my;
    u->dx = old.dx;
    u->dy = old.dy;
    u->press_x = old.px;
    u->press_y = old.py;
    u->clip = old.clip;
    char was[8];
    snprintf(was, sizeof(was), "%.7s", p->over);
    *p->over = 0;
    if (over && (h & H_HOVER)) {
        u->cursor = CUR_HAND;
        const char *v = over->tag == T_a || over->tag == T_area ? attr(over, "href") : NULL;
        if (v) absolute(p, v, p->over, sizeof(p->over));
    } else if (h & (H_HOVER | H_DOWN) && u->cursor == CUR_ARROW)
        for (int i = 0; i < p->nruns; i++)
            if (inside(p->runs[i].r, mx, my)) {
                u->cursor = CUR_TEXT;
                break;
            }
    if (h & H_PRESS) {
        static double lt;
        static float lx;
        int a, b;
        p->press = over;
        p->selecting = false;
        bool ok = spot(p, mx, my, &a, &b);
        if (ok && u->mods & M_SHIFT && p->sel.r1 >= 0 && !over) {
            struct mark *m = &p->sel;
            if (a > m->r0 || (a == m->r0 && b >= m->c0)) {
                m->r1 = a;
                m->c1 = b;
            } else {
                m->r0 = a;
                m->c0 = b;
            }
        } else {
            memset(&p->sel, 0, sizeof(p->sel));
            if (ok && !over) {
                p->selecting = true;
                p->sel = (struct mark){ a, b, a, b };
                struct run *q = &p->runs[a];
                if (u->dbl) {
                    int x = MIN(b, q->n), y = x;
                    while (x > 0 && (isalnum((u8)q->s[x - 1]) || q->s[x - 1] & 0x80 || q->s[x - 1] == '_')) x--;
                    while (y < q->n && (isalnum((u8)q->s[y]) || q->s[y] & 0x80 || q->s[y] == '_')) y++;
                    p->sel = (struct mark){ a, x, a, y };
                    p->selecting = false;
                    lt = u->t;
                    lx = u->mx;
                } else if (u->t - lt < 0.45 && fabsf(u->mx - lx) < 6) {
                    int s = a, e = a;
                    while (s > 0 && p->runs[s - 1].blk == q->blk) s--;
                    while (e + 1 < p->nruns && p->runs[e + 1].blk == q->blk) e++;
                    p->sel = (struct mark){ s, 0, e, p->runs[e].n };
                    p->selecting = false;
                }
                p->sel.r0 = MAX(p->sel.r0, 0);
            }
        }
    }
    static struct mark from;
    if (h & H_PRESS) from = p->sel;
    if (h & H_DOWN && p->selecting && u->down && (fabsf(u->mx - u->press_x) > 2 || fabsf(u->my - u->press_y) > 2)) {
        int a, b;
        if (u->my < r.y || u->my > r.y + r.h) {
            p->sc.to =
                clampf(p->sc.to + (u->my < r.y ? u->my - r.y : u->my - r.y - r.h) * 0.5f, 0, MAX(p->h * z - r.h, 0));
            ui_wake(u, 0.03);
        }
        if (spot(p, mx, my, &a, &b)) {
            bool fwd = a > from.r0 || (a == from.r0 && b >= from.c0);
            struct mark m = fwd ? (struct mark){ from.r0, from.c0, a, b } : (struct mark){ a, b, from.r0, from.c0 };
            if (memcmp(&m, &p->sel, sizeof(m))) {
                p->sel = m;
                u->again = true;
            }
        }
    }
    if (h & H_CLICK && over && over == p->press) {
        activate(p, over, u->mods & M_CTRL ? 1 : 0);
        u->again = true;
    }
    if (u->mpressed && over && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
        activate(p, over, 1);
        u->again = true;
    }
    if (h & H_RCLICK && p->host.menu) {
        char *s = page_selected(p);
        p->host.menu(p->host.arg, over && (over->tag == T_a || over->tag == T_area) ? over : NULL, p->pic, s);
        free(s);
    }
    // far away pictures are loaded again when they come closer
    for (int i = 0; i < p->npics; i++) {
        struct wbox *b = p->pics[i];
        if (!b->img->state) {
            float y = b->ay * z;
            if (y < sy + r.h * 3 && y + b->h * z > sy - r.h) need(p, b->img);
        }
    }
    if (u->t - p->shrunk > 2) {
        p->shrunk = u->t;
        size_t sum = 0;
        for (struct wimg *w = p->imgs; w; w = w->next)
            if (w->m) sum += (size_t)w->m->w * w->m->h * 4;
        if (sum > 48u << 20)
            for (int i = 0; i < p->npics; i++) {
                struct wbox *b = p->pics[i];
                float y = b->ay * z;
                if (b->img->m && (y > sy + r.h * 5 || y + b->h * z < sy - r.h * 4)) {
                    image_free(b->img->m);
                    b->img->m = NULL;
                    b->img->state = 0;
                }
            }
    }
    if (wide && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
        float d = u->wheel_x + (u->mods & M_SHIFT ? u->wheel : 0);
        if (d) {
            p->sx = clampf(p->sx + d * 60, 0, wide);
            u->wheel_x = 0;
            if (u->mods & M_SHIFT) u->wheel = 0;
            u->again = true;
        }
    }
    if (wide) {
        float w = MAX(30, r.w * r.w / (p->w * z)), x = r.x + (r.w - w) * p->sx / wide;
        struct rect t = R(r.x, r.y + r.h - 10, r.w - 12, 10);
        int g = ui_hit(u, id + 2, t);
        if (g & H_DOWN) {
            p->sx = clampf((u->mx - r.x - w / 2) / MAX(r.w - w, 1), 0, 1) * wide;
            u->again |= u->dx != 0;
        }
        round_fill(
            u->c, R(x + 2, r.y + r.h - 6, w - 4, 4), 2, alpha(p->dark ? 0xFFFFFFFF : 0xFF000000, g ? 0.45f : 0.25f));
    }
    scroll_end(u, r, &p->sc, MAX(p->h * z, r.h));
    if (p->restyle || p->relayout) u->again = true;
}

// ---- the main text of a page --------------------------------------------------------------------
static int text_len(struct node *n) {
    int k = 0;
    for (struct node *t = n->first; t; t = next_node(t, n))
        if (t->text_node && !blank(t->text, t->len)) k += t->len;
    return k;
}

static bool junk(const struct node *n) {
    static const char *const BAD[] = { "share", "related", "comment", "sidebar", "promo", "newsletter", "social",
        "breadcrumb", "cookie", "advert", "subscribe", "toolbar", "navbox", "mw-editsection", "noprint", "footer",
        "menu", "hidden", "popup", "banner" };
    switch (n->tag) {
    case T_nav:
    case T_aside:
    case T_footer:
    case T_form:
    case T_script:
    case T_style:
    case T_button:
    case T_svg:
    case T_noscript:
    case T_template:
    case T_iframe:
    case T_select:
    case T_input:
    case T_textarea:
    case T_menu:
    case T_dialog: return true;
    }
    if (n->st && n->st->display == D_NONE) return true;
    char b[256];
    snprintf(b, sizeof(b), "%s %s", n->cls ? n->cls : "", n->id ? n->id : "");
    for (char *q = b; *q; q++) *q = tolower((u8)*q);
    if (n->tag == T_article || n->tag == T_main || n->tag == T_body) return false;
    for (int i = 0; i < LEN(BAD); i++)
        if (strstr(b, BAD[i])) return true;
    return false;
}

static void simple(struct page *p, struct str *o, struct node *n, int depth) {
    static const u8 KEEP[T_COUNT] = { [T_p] = 1,
        [T_h2] = 1,
        [T_h3] = 1,
        [T_h4] = 1,
        [T_h5] = 1,
        [T_h6] = 1,
        [T_ul] = 1,
        [T_ol] = 1,
        [T_li] = 1,
        [T_pre] = 1,
        [T_code] = 1,
        [T_blockquote] = 1,
        [T_table] = 1,
        [T_tr] = 1,
        [T_td] = 1,
        [T_th] = 1,
        [T_b] = 1,
        [T_i] = 1,
        [T_em] = 1,
        [T_strong] = 1,
        [T_br] = 1,
        [T_hr] = 1,
        [T_figure] = 1,
        [T_figcaption] = 1,
        [T_sub] = 1,
        [T_sup] = 1,
        [T_dl] = 1,
        [T_dt] = 1,
        [T_dd] = 1,
        [T_kbd] = 1,
        [T_samp] = 1,
        [T_mark] = 1,
        [T_q] = 1,
        [T_div] = 1 };
    for (struct node *k = n->first; k; k = k->next) {
        if (k->text_node) {
            for (int i = 0; i < k->len; i++)
                if (k->text[i] == '<') put(o, "&lt;", 4);
                else if (k->text[i] == '&') put(o, "&amp;", 5);
                else put(o, k->text + i, 1);
            continue;
        }
        if (depth > 80 || junk(k)) continue;
        char u[4096];
        const char *v;
        int t = k->tag == T_h1 ? T_h2 : k->tag;
        if (t == T_a && (v = attr(k, "href")) && absolute(p, v, u, sizeof(u))) {
            put(o, "<a href=\"", 9);
            for (const char *q = u; *q; q++) put(o, *q == '"' ? "%22" : *q == '&' ? "&amp;" : (char[]){ *q, 0 }, -1);
            put(o, "\">", 2);
            simple(p, o, k, depth + 1);
            put(o, "</a>", 4);
            continue;
        }
        if (t == T_img) {
            struct wbox *b = NULL;
            for (int i = 0; i < p->npics && !b; i++)
                if (p->pics[i]->n == k) b = p->pics[i];
            if (b && b->img && b->w > 60 && b->h > 40) {
                put(o, "<img src=\"", 10);
                for (const char *q = b->img->url; *q; q++)
                    put(o, *q == '"' ? "%22" : *q == '&' ? "&amp;" : (char[]){ *q, 0 }, -1);
                put(o, "\">", 2);
            }
            continue;
        }
        bool on = t && KEEP[t];
        const char *nm = t == T_h2 ? "h2" : k->name;
        if (on) {
            put(o, "<", 1);
            put(o, nm, -1);
            put(o, ">", 1);
        }
        simple(p, o, k, depth + 1);
        if (on && t != T_br && t != T_hr) {
            put(o, "</", 2);
            put(o, nm, -1);
            put(o, ">", 1);
        }
    }
}

char *page_article(struct page *p) {
    struct node *best = NULL;
    float top = 0;
    for (struct node *n = p->body ? p->body : p->root; n; n = next_node(n, p->root)) {
        if (n->text_node || n->tag == T_p || junk(n)) continue;
        float s = 0;
        for (struct node *k = n->first; k; k = k->next) {
            if (k->tag == T_p) {
                int l = text_len(k);
                if (l > 30) s += l;
            } else if (!k->text_node && k->first && !junk(k))
                for (struct node *q = k->first; q; q = q->next)
                    if (q->tag == T_p) {
                        int l = text_len(q);
                        if (l > 30) s += l * 0.55f;
                    }
        }
        if (n->tag == T_article) s *= 1.6f;
        if (n->tag == T_main) s *= 1.2f;
        if (s > top) {
            top = s;
            best = n;
        }
    }
    if (!best || top < 250) return NULL;
    struct str o = { 0 };
    put(&o, "", 0);
    simple(p, &o, best, 0);
    return o.b;
}
