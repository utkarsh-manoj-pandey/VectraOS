// SPDX-License-Identifier: GPL-3.0-or-later
// Vectra Dictionary: the Open English WordNet (CC BY 4.0) in a file of small compressed blocks, see tools/mkdict.py.
// Only the list of blocks stays in memory; looking up a word unpacks two or three blocks of 24 kB.
#include <sys/random.h>
#include "apps.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

static struct {
    int fd;
    u32 words, senses, meanings, nw, nm;
    u8 *table;
    struct wb {
        u32 at, size;
        const char *first;
    } *w;
    struct mb {
        u32 at, size, first;
    } *m;
} D = { .fd = -1 };

static const char *const PLACES[] = { "/packs/extra/dictionary", NULL };
static const char *const KIND[] = { "noun", "verb", "adjective", "adjective", "adverb" };

// ---- the file -----------------------------------------------------------------------------------
struct block {
    u32 at;
    int n;
    double t;
    char *b;
};

static char *unpack(u32 at, u32 size, int *n) {  // malloc'ed
    enum { MAX_BLOCK = 128 << 10 };
    char *z = malloc(size), *b = malloc(MAX_BLOCK), *r = NULL;
    size_t k = pread(D.fd, z, size, at) == (ssize_t)size ? tinfl_decompress_mem_to_mem(b, MAX_BLOCK - 1, z, size, 0)
                                                         : TINFL_DECOMPRESS_MEM_TO_MEM_FAILED;
    free(z);
    if (k != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
        b[k] = 0;
        *n = k;
        r = realloc(b, k + 1);
    } else free(b);
    return r;
}

static const struct block *cached(
    u32 at, u32 size) {  // the window's thread only: stays until twelve others were asked for
    static struct block c[12];
    int old = 0;
    for (int i = 0; i < LEN(c); i++) {
        if (c[i].b && c[i].at == at) {
            c[i].t = now_s();
            return &c[i];
        }
        if (!c[i].b || (c[old].b && c[i].t < c[old].t)) old = i;
    }
    free(c[old].b);
    c[old].b = unpack(at, size, &c[old].n);
    c[old].at = at;
    c[old].t = now_s();
    return c[old].b ? &c[old] : NULL;
}

static bool dict_open(void) {
    if (D.fd >= 0) return true;
    const char *own = getenv("AURA_DICT");
    if (own) D.fd = open(own, O_RDONLY | O_CLOEXEC);
#ifdef VX_HOST
    if (getenv("AURA_EXTRA")) D.fd = open(sfmt("%s/dictionary", getenv("AURA_EXTRA")), O_RDONLY | O_CLOEXEC);
#endif
    for (int i = 0; D.fd < 0 && PLACES[i]; i++) D.fd = open(PLACES[i], O_RDONLY | O_CLOEXEC);
    u8 h[32];
    if (D.fd < 0) return false;
    if (pread(D.fd, h, 32, 0) != 32 || memcmp(h, "VXDICT1", 8)) goto bad;
    u32 n[6];
    memcpy(n, h + 8, 24);
    D.words = n[0], D.senses = n[1], D.meanings = n[2], D.nw = n[3], D.nm = n[4];
    if (n[5] > 1 << 20 || D.nw > 1 << 16 || D.nm > 1 << 16) goto bad;
    D.table = malloc(n[5] + 1);
    if (pread(D.fd, D.table, n[5], 32) != (ssize_t)n[5]) goto bad;
    D.table[n[5]] = 0;
    D.w = malloc(D.nw * sizeof(*D.w));
    D.m = malloc(D.nm * sizeof(*D.m));
    u8 *p = D.table;
    for (u32 i = 0; i < D.nw; i++) {
        memcpy(&D.w[i], p, 8);
        D.w[i].first = (char *)p + 8;
        p += 9 + strlen((char *)p + 8);
    }
    memcpy(D.m, p, D.nm * sizeof(*D.m));
    return true;
bad:
    close(D.fd);
    D.fd = -1;
    return false;
}

static u32 num(const char **p) {
    u32 v = 0;
    for (int s = 0;; s += 7) {
        u8 c = *(*p)++;
        v |= (u32)(c & 127) << s;
        if (c < 128 || s > 28) return v;
    }
}

static const char *str(const char **p) {
    const char *s = *p;
    *p += strlen(s) + 1;
    return s;
}

static char *fold(char *o, size_t max, const char *s) {  // small letters without accents, like mkdict.py
    static const char *const FROM = "àáâãäåçèéêëìíîïñòóôõöùúûüýÿ", *const TO = "aaaaaaceeeeiiiinooooouuuuyy";
    size_t n = 0;
    while (*s && n + 3 < max) {
        u32 cp, k;
        int l = utf8_get(s, &cp);
        if (cp < 128) o[n++] = tolower(cp);
        else if (cp == 0x2019) o[n++] = '\'';
        else if (cp == 0xDF) o[n++] = 's', o[n++] = 's';
        else if (cp == 0xE6 || cp == 0xC6) o[n++] = 'a', o[n++] = 'e';
        else if (cp == 0xF8 || cp == 0xD8) o[n++] = 'o';
        else {
            if (cp >= 0xC0 && cp < 0xDF) cp += 32;
            const char *f = FROM;
            int i = 0;
            bool hit = false;
            for (int m; *f && !hit; f += m, i++) m = utf8_get(f, &k), hit = k == cp;
            if (hit) o[n++] = TO[i - 1];
            else {
                if (n + l >= max) break;
                memcpy(o + n, s, l);
                n += l;
            }
        }
        s += l;
    }
    o[n] = 0;
    return o;
}

struct word {
    const char *w, *said, *forms, *body;  // body: the senses
    int n;
};

static bool next_word(const char **p, const char *end, struct word *w) {
    if (*p >= end) return false;
    w->w = str(p);
    w->said = str(p);
    w->forms = str(p);
    w->n = num(p);
    w->body = *p;
    for (int i = 0; i < w->n; i++) {
        ++*p;
        num(p);
        str(p);
    }
    return true;
}

static int block_of(const char *k) {  // the last block that begins with this word or an earlier one
    int a = 0, b = D.nw - 1;
    while (a < b) {
        int m = (a + b + 1) / 2;
        if (strcmp(D.w[m].first, k) < 0) a = m;  // several words can have the same folded spelling
        else b = m - 1;
    }
    return a;
}

// the words that begin with K, in order
static int words_with(const char *k, char (*out)[80], int max) {
    int n = 0, len = strlen(k);
    for (int b = block_of(k); b < (int)D.nw && n < max; b++) {
        const struct block *c = cached(D.w[b].at, D.w[b].size);
        if (!c) break;
        const char *p = c->b;
        struct word w;
        char f[128];
        while (next_word(&p, c->b + c->n, &w) && n < max) {
            int o = strncmp(fold(f, sizeof(f), w.w), k, len);
            if (o > 0) return n;
            if (!o) snprintf(out[n++], 80, "%s", w.w);
        }
    }
    return n;
}

// ---- what is on the page ------------------------------------------------------------------------
struct sense {
    int kind;
    char *words, *text, *ex, *more, *rel;
};

static struct {
    char word[80], said[200], forms[160];
    struct sense *s;
    int n;
} V;

static void view_drop(void) {
    for (int i = 0; i < V.n; i++) {
        free(V.s[i].words);
        free(V.s[i].text);
        free(V.s[i].ex);
        free(V.s[i].more);
        free(V.s[i].rel);
    }
    free(V.s);
    memset(&V, 0, sizeof(V));
}

static bool meaning(u32 id, struct sense *s) {
    int a = 0, b = D.nm - 1;
    while (a < b) {
        int m = (a + b + 1) / 2;
        if (D.m[m].first <= id) a = m;
        else b = m - 1;
    }
    const struct block *c = cached(D.m[a].at, D.m[a].size);
    if (!c) return false;
    const char *p = c->b, *end = c->b + c->n;
    for (u32 i = D.m[a].first; p < end; i++) {
        p += 2;
        const char *w = str(&p), *t = str(&p), *e = str(&p), *m = str(&p);
        if (i != id) continue;
        s->words = strdup(w);
        s->text = strdup(t);
        s->ex = strdup(e);
        s->more = strdup(m);
        return true;
    }
    return false;
}

static bool find_exact(const char *word, bool exact, struct word *out) {  // the text stays until the block is forgotten
    char k[128], f[128];
    fold(k, sizeof(k), word);
    struct word w, best = { 0 };
    for (int b = block_of(k); b < (int)D.nw; b++) {
        const struct block *c = cached(D.w[b].at, D.w[b].size);
        if (!c) return false;
        const char *p = c->b;
        while (next_word(&p, c->b + c->n, &w)) {
            int o = strcmp(fold(f, sizeof(f), w.w), k);
            if (o > 0) goto done;
            if (o) continue;
            if (!strcmp(w.w, word)) {
                *out = w;
                return true;
            }
            if (!best.w || islower((u8)*w.w)) best = w;
        }
    }
done:
    if (!best.w || exact) return false;
    *out = best;
    return true;
}

static bool show(const char *word, bool exact) {
    struct word w;
    if (!find_exact(word, exact, &w)) return false;
    char name[80], said[200], forms[160];
    snprintf(name, sizeof(name), "%s", w.w);
    snprintf(said, sizeof(said), "%s", w.said);
    snprintf(forms, sizeof(forms), "%s", w.forms);
    struct sense *s = calloc(MAX(w.n, 1), sizeof(*s));
    u32 *id = malloc((w.n + 1) * sizeof(*id));
    int n = 0;
    const char *p = w.body;
    for (int i = 0; i < w.n; i++) {
        s[i].kind = *p++;
        id[i] = num(&p);
        s[i].rel = strdup(str(&p));
    }
    for (int i = 0; i < w.n; i++)
        if (meaning(id[i], &s[i])) s[n++] = s[i];
        else free(s[i].rel);
    free(id);
    view_drop();
    memcpy(V.word, name, sizeof(name));
    memcpy(V.said, said, sizeof(said));
    memcpy(V.forms, forms, sizeof(forms));
    V.s = s;
    V.n = n;
    return true;
}

// "mice", "running", "better": the word it belongs to
static bool base_form(const char *word, char *out, size_t max) {
    static const struct {
        const char *end, *to;
    } R_[] = { { "ies", "y" }, { "ied", "y" }, { "ier", "y" }, { "iest", "y" }, { "ves", "f" }, { "ves", "fe" },
        { "es", "" }, { "es", "e" }, { "s", "" }, { "ed", "" }, { "ed", "e" }, { "ing", "" }, { "ing", "e" },
        { "er", "" }, { "er", "e" }, { "est", "" }, { "est", "e" }, { "ly", "" }, { "'s", "" } };
    char k[128], t[140];
    struct word w;
    int n = strlen(fold(k, sizeof(k), word));
    for (int i = 0; i < LEN(R_); i++) {
        int e = strlen(R_[i].end);
        if (n < e + 2 || strcmp(k + n - e, R_[i].end)) continue;
        snprintf(t, sizeof(t), "%.*s%s", n - e, k, R_[i].to);
        if (find_exact(t, false, &w)) goto yes;
        int m = n - e;
        if (!*R_[i].to && m > 3 && k[m - 1] == k[m - 2]) {  // "running"
            snprintf(t, sizeof(t), "%.*s", m - 1, k);
            if (find_exact(t, false, &w)) goto yes;
        }
    }
    return false;
yes:
    snprintf(out, max, "%s", w.w);
    return true;
}

// ---- looking through everything, in a thread ----------------------------------------------------
enum { S_SPELL, S_PATTERN, S_TEXT };
static struct task job;
static struct {
    int kind, n;
    char q[128];
    struct {
        char w[80], text[140];
        float far;
    } r[60];
} J, Jout;

int dict_knows(const char *w);
int dict_knows(const char *w) {  // for the word game: 1 yes, 0 no, -1 there is no dictionary
    struct word x;
    char b[80];
    return !dict_open() ? -1 : find_exact(w, false, &x) || base_form(w, b, sizeof(b));
}

static float distance(
    const char *a, const char *b, float limit) {  // of two spellings; neighbours that changed places count once
    int n = strlen(a), m = strlen(b);
    if (abs(n - m) > limit || n > 40 || m > 40) return 99;
    float d[3][42];
    for (int j = 0; j <= m; j++) d[0][j] = j;
    for (int i = 1; i <= n; i++) {
        float *c = d[i % 3], *p = d[(i + 2) % 3], *pp = d[(i + 1) % 3], low = 99;
        c[0] = i;
        for (int j = 1; j <= m; j++) {
            bool vowels = strchr("aeiouy", a[i - 1]) && strchr("aeiouy", b[j - 1]);
            float x = p[j - 1] + (a[i - 1] == b[j - 1] ? 0 : vowels ? 0.7f : 1);
            x = MIN(x, p[j] + (i > 1 && a[i - 1] == a[i - 2] ? 0.5f : 1));
            x = MIN(x, c[j - 1] + (j > 1 && b[j - 1] == b[j - 2] ? 0.5f : 1));
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) x = MIN(x, pp[j - 2] + 0.8f);
            c[j] = x;
            low = MIN(low, x);
        }
        if (low > limit) return 99;
    }
    return d[n % 3][m];
}

static bool like(const char *p, const char *s) {  // ? one letter, * any number
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (*p == '*') p++;
            if (!*p) return true;
            for (; *s; s++)
                if (like(p, s)) return true;
            return false;
        }
        if (!*s || (*p != '?' && *p != *s)) return false;
    }
    return !*s;
}

static void keep(const char *w, const char *text, float far) {  // the best ones, in order
    int i = J.n;
    while (i > 0 && J.r[i - 1].far > far) i--;
    if (i >= LEN(J.r)) return;
    if (J.n < LEN(J.r)) J.n++;
    memmove(&J.r[i + 1], &J.r[i], (J.n - 1 - i) * sizeof(J.r[0]));
    snprintf(J.r[i].w, sizeof(J.r[i].w), "%s", w);
    snprintf(J.r[i].text, sizeof(J.r[i].text), "%s", text);
    J.r[i].far = far;
}

static void job_fn(struct task *t) {
    char f[128], part[8][32];
    int np = 0, n;
    if (J.kind == S_TEXT) {
        char k[128], *sv;
        fold(k, sizeof(k), J.q);
        for (char *w = strtok_r(k, " ,;", &sv); w && np < 8; w = strtok_r(NULL, " ,;", &sv))
            if (strlen(w) > 2 || !np) snprintf(part[np++], 32, "%s", w);
        for (u32 b = 0; b < D.nm && !t->stop; b++) {
            char *c = unpack(D.m[b].at, D.m[b].size, &n);
            if (!c) continue;
            for (const char *p = c; p < c + n;) {
                p += 2;
                const char *w = str(&p), *d = str(&p);
                str(&p), str(&p);
                int hits = 0, early = 0;
                for (int i = 0; i < np; i++) {
                    const char *at = strcasestr(d, part[i]);
                    while (at && at > d && isalpha((u8)at[-1])) at = strcasestr(at + 1, part[i]);
                    if (at) hits++, early += at - d;
                }
                if (hits < np - (np > 2)) continue;  // of three words and more, one may be missing
                early += (np - hits) * 4000;
                char one[80];
                snprintf(one, sizeof(one), "%.*s", (int)strcspn(w, "\t"), w);
                keep(one, d, early / (float)np + strlen(d) * 0.5f);
            }
            free(c);
        }
        return;
    }
    fold(f, sizeof(f), J.q);
    float limit = strlen(f) < 5 ? 1.2f : 2.3f;
    for (u32 b = 0; b < D.nw && !t->stop; b++) {
        char *c = unpack(D.w[b].at, D.w[b].size, &n), k[128];
        const char *p = c;
        struct word w;
        while (c && next_word(&p, c + n, &w)) {
            fold(k, sizeof(k), w.w);
            if (J.kind == S_PATTERN) {
                if (like(f, k)) keep(w.w, "", J.n < LEN(J.r) ? J.n : 1e9f);
            } else {
                float d = distance(f, k, limit);
                if (*k != *f) d += 0.4f;
                if (d <= limit) keep(w.w, "", d - MIN(w.n, 20) * 0.02f);
                if (*w.forms && !d) continue;
                if (*w.forms) {  // irregular ones: mice, ran, best
                    char all[200], want[140];
                    snprintf(all, sizeof(all), ", %s,", w.forms);
                    snprintf(want, sizeof(want), ", %s,", J.q);
                    if (strcasestr(all, want)) keep(w.w, "", -5);
                }
            }
        }
        free(c);
    }
}

static struct win *win;
static bool today;  // the page shows the word of the day
static char q[80], list[200][80], asked[80];
static int nlist, page, hist_n, hist_at;  // page: 0 word, 1 meanings that contain it, 2 kept words, 3 quiz
static char hist[64][80];
static struct scroll lsc, vsc;

static void go(const char *w, bool remember);

static int next_kind = -1;
static char next_q[80];
static bool enter_;  // Enter was pressed while the search was still running
static void look(int kind, const char *s);

static void first_of_them(void) {  // Enter, and no word begins like that
    if (job.state) {
        enter_ = true;
        return;
    }
    enter_ = false;
    if (Jout.n && Jout.kind != S_TEXT) {
        char w[80];
        snprintf(w, sizeof(w), "%s", Jout.r[0].w);
        go(w, true);
    } else if (!strpbrk(q, "?*")) look(S_TEXT, q), page = 1;
}

static void job_done(struct task *t) {
    t->state = 0;
    if (next_kind >= 0) {  // something else was asked for in the meantime
        J.kind = next_kind;
        J.n = 0;
        snprintf(J.q, sizeof(J.q), "%s", next_q);
        next_kind = -1;
        job = (struct task){ 0 };
        task_start(&job, job_fn, job_done, NULL);
        return;
    }
    Jout = J;
    if (J.kind == S_SPELL && J.n && J.r[0].far < -4 && !strcmp(J.q, asked)) {  // "mice" is a form of "mouse"
        char w[80];
        snprintf(w, sizeof(w), "%s", J.r[0].w);
        go(w, true);
    } else if (enter_ && J.kind != S_TEXT && !strcmp(J.q, asked)) first_of_them();
    enter_ = false;
}

static void look(int kind, const char *s) {
    if (job.state) {
        next_kind = kind;
        snprintf(next_q, sizeof(next_q), "%s", s);
        job.stop = true;
        return;
    }
    J.kind = kind;
    J.n = 0;
    snprintf(J.q, sizeof(J.q), "%s", s);
    Jout.n = 0;
    job = (struct task){ 0 };
    task_start(&job, job_fn, job_done, NULL);
}

// ---- kept words and words seen ------------------------------------------------------------------
static char *kept;  // lines

static void kept_load(void) {
    free(kept);
    kept = read_file(config_path("dictionary"), NULL);
    if (!kept) kept = strdup("");
}

static bool is_kept(const char *w) {
    int n = strlen(w);
    for (const char *p = kept; (p = strstr(p, w)); p += n)
        if ((p == kept || p[-1] == '\n') && p[n] == '\n') return true;
    return false;
}

static void keep_word(const char *w) {
    char *t = NULL;
    size_t n;
    FILE *f = open_memstream(&t, &n);
    if (!is_kept(w)) fprintf(f, "%s\n%s", w, kept);
    else
        for (const char *p = kept; *p; p += strcspn(p, "\n") + 1) {
            int k = strcspn(p, "\n");
            if (k != (int)strlen(w) || strncmp(p, w, k)) fprintf(f, "%.*s\n", k, p);
        }
    fclose(f);
    free(kept);
    kept = t;
    write_file(config_path("dictionary"), kept, n);
}

static void go(const char *w, bool remember) {
    char to[80], base[80] = "";
    today = false;
    snprintf(to, sizeof(to), "%s", w);
    if (!show(to, true) && !show(to, false)) {
        if (!base_form(to, base, sizeof(base)) || !show(base, false)) return;
    }
    page = 0;
    vsc = (struct scroll){ 0 };
    if (remember && (!hist_n || strcmp(hist[hist_at], V.word))) {
        if (hist_n && hist_at < hist_n - 1) hist_n = hist_at + 1;
        if (hist_n == LEN(hist)) memmove(hist, hist + 1, sizeof(hist) - sizeof(hist[0])), hist_n--;
        snprintf(hist[hist_n], sizeof(hist[0]), "%s", V.word);
        hist_at = hist_n++;
    }
}

static void typed(void) {
    char k[128];
    fold(k, sizeof(k), q);
    nlist = 0;
    enter_ = false;
    lsc = (struct scroll){ 0 };
    snprintf(asked, sizeof(asked), "%s", q);
    if (!*k) return;
    if (strpbrk(k, "?*")) {
        look(S_PATTERN, q);
        return;
    }
    nlist = words_with(k, list, LEN(list));
    char base[80];
    if (nlist && !strcasecmp(list[0], q)) go(list[0], false);
    else if (base_form(q, base, sizeof(base))) go(base, false);
    if (!nlist) {
        look(S_SPELL, q);
        if (page == 0 && strcasecmp(V.word, q) && !base_form(q, base, sizeof(base))) view_drop();
    }
}

static void any_word(char *out, bool easy, u32 seed) {  // easy: one that people use, with more than one meaning
    for (int tries = 0; tries < 200; tries++) {
        if (!seed || tries) getrandom(&seed, 4, 0);
        const struct wb *w = &D.w[seed % D.nw];
        const struct block *c = cached(w->at, w->size);
        if (!c) return;
        const char *p = c->b;
        struct word x;
        for (int i = seed / D.nw % 128; i-- && next_word(&p, c->b + c->n, &x);) {}
        while (next_word(&p, c->b + c->n, &x)) {
            if (strchr(x.w, ' ') || strchr(x.w, '-') || !islower((u8)*x.w) || strlen(x.w) < 4 ||
                strpbrk(x.w, "0123456789."))
                continue;
            if (easy && (x.n < 3 || strlen(x.w) > 12)) continue;
            snprintf(out, 80, "%s", x.w);
            return;
        }
    }
}

// ---- a page about a word ------------------------------------------------------------------------
static char next_[80];  // a word of the page was clicked: it is opened when the page has been drawn

static float links(struct ui *u, struct rect r, const char *name, const char *items, char sep,
    bool draw) {  // words that can be clicked; the height
    char w[80];
    float x = r.x, y = r.y, h = 24;
    if (name) {
        if (draw) text_in(u->c, R(x, y, 200, h), 0, F_REG, T.fs - 1.5f, name, T.faint);
        x += text_w(F_REG, T.fs - 1.5f, name) + 8;
    }
    float left = x;
    int k = 0;
    bool any = false;
    for (const char *p = items; *p; k++) {
        int n = 0;
        while (p[n] && p[n] != sep && p[n] != '\n') n++;
        snprintf(w, sizeof(w), "%.*s", n, p);
        p += n;
        bool end = *p != sep;
        if (*p == sep) p++;
        if (*w && strcmp(w, V.word)) {
            float tw = text_w(F_REG, T.fs, w);
            if (any) {
                if (draw) text_in(u->c, R(x, y, 8, h), 0, F_REG, T.fs, ",", T.dim);
                x += 9;
            }
            any = true;
            if (x > left && x + tw > r.x + r.w) x = left, y += h;
            struct rect b = R(x, y, tw, h);
            if (draw) {
                NOTE("word\t%s", w);
                int s = ui_hit(u, ptr_id(u, items) + k * 977, b);
                if (s & H_HOVER) u->cursor = CUR_HAND, fill(u->c, R(x, y + h - 5, tw, 1), T.accent);
                if (s & H_CLICK) snprintf(next_, sizeof(next_), "%s", w);
                text_in(u->c, R(x, y, tw + 2, h), 0, F_REG, T.fs, w, T.dark ? mix(T.accent, T.text, 0.35f) : T.accent);
            }
            x += tw;
        }
        if (end) break;
    }
    return y + h - r.y;
}

static float line_of(struct ui *u, struct rect r, const char *all, char key, const char *name) {
    for (const char *p = all; *p; p += strcspn(p, "\n"), p += *p == '\n')
        if (*p == key && p[1] == ':') return links(u, r, name, p + 2, '\t', true);
    return 0;
}

static void word_page(struct ui *u, struct rect r) {
    if (!*V.word && *q) {
        empty_state(u, r, "search", sfmt("“%s” is not here", q),
            job.state    ? "Looking for words like it…"
                : Jout.n ? "Words that are written like it are on the left."
                         : "“In meanings” looks for it in the explanations of other words.");
        return;
    }
    if (!*V.word) {
        empty_state(u, r, "book", "Look up a word",
            sfmt("%u words with %u meanings are here, without the internet.", D.words, D.senses));
        return;
    }
    struct rect c = scroll_begin(u, r, &vsc), a = c;
    a.w -= 14;
    if (today) text_in(u->c, cut_top(&a, 20), 0, F_MED, T.fs - 1, "Word of the day", T.accent);
    float w = text(u->c, F_BOLD, 26, a.x, a.y, V.word, T.text);
    if (*V.said) text_in(u->c, R(a.x + w + 14, a.y + 6, a.w - w - 90, 26), 0, F_REG, T.fs + 1, V.said, T.dim);
    struct rect t = R(a.x + a.w - 70, a.y + 2, 32, 32);
    bool kept_ = is_kept(V.word);
    if (icon_button(
            u, t, kept_ ? "star-fill" : "star", kept_ ? "Forget this word" : "Keep this word", kept_ ? B_ON : 0))
        keep_word(V.word);
    t.x += 36;
    if (icon_button(u, t, "copy", "Copy the meanings", 0)) {
        char *b = NULL;
        size_t n;
        FILE *f = open_memstream(&b, &n);
        fprintf(f, "%s\n", V.word);
        for (int i = 0; i < V.n; i++) fprintf(f, "%d. (%s) %s\n", i + 1, KIND[V.s[i].kind % 5], V.s[i].text);
        fclose(f);
        clipboard_set(b, n);
        free(b);
        say("Copied", false);
    }
    cut_top(&a, 38);
    if (*V.forms) text_in(u->c, cut_top(&a, 22), 0, F_ITALIC, T.fs, V.forms, T.dim);
    int last = -1, no = 0;
    for (int i = 0; i < V.n; i++) {
        const struct sense *s = &V.s[i];
        int kind = s->kind == 3 ? 2 : s->kind;
        if (kind != last) {
            cut_top(&a, 10);
            struct rect h = cut_top(&a, 26);
            text_in(u->c, h, 0, F_BOLD, T.fs + 1, KIND[kind % 5], T.accent);
            fill(u->c,
                R(a.x + text_w(F_BOLD, T.fs + 1, KIND[kind % 5]) + 12, h.y + 13,
                    a.w - text_w(F_BOLD, T.fs + 1, KIND[kind % 5]) - 12, 1),
                T.line);
            last = kind;
            no = 0;
        }
        cut_top(&a, 6);
        text_in(u->c, R(a.x, a.y, 24, line_h(F_REG, T.fs + 0.5f)), 0, F_MED, T.fs, sfmt("%d", ++no), T.faint);
        struct rect b = R(a.x + 26, a.y, a.w - 26, 1e5f);
        char *def = s->text;
        cut_top(&b, text_wrap(u->c, b, 0, F_MED, T.fs + 0.5f, def, T.text) + 2);
        char *ex = strdup(s->ex), *sv;
        int k = 0;
        for (char *l = strtok_r(ex, "\n", &sv); l && k < 3; l = strtok_r(NULL, "\n", &sv), k++) {
            char *by = strchr(l, '\t');
            if (by) *by++ = 0;
            cut_top(
                &b, text_wrap(u->c, b, 0, F_ITALIC, T.fs, by ? sfmt("“%s” (%s)", l, by) : sfmt("“%s”", l), T.dim) + 1);
        }
        free(ex);
        if (strchr(s->words, '\t')) cut_top(&b, links(u, b, "synonyms", s->words, '\t', true));
        cut_top(&b, line_of(u, b, s->rel, 'a', "opposite"));
        cut_top(&b, line_of(u, b, s->more, 'l', "similar"));
        cut_top(&b, line_of(u, b, s->more, 'b', "a kind of"));
        cut_top(&b, line_of(u, b, s->more, 'n', "kinds"));
        cut_top(&b, line_of(u, b, s->more, 'p', "parts"));
        cut_top(&b, line_of(u, b, s->more, 'w', "part of"));
        cut_top(&b, line_of(u, b, s->rel, 'd', "related"));
        cut_top(&b, line_of(u, b, s->rel, 'p', "from"));
        cut_top(&b, line_of(u, b, s->more, 't', "topic"));
        a.y = b.y + 6;
    }
    cut_top(&a, 14);
    text_in(u->c, cut_top(&a, 20), 0, F_REG, T.fs - 2, "Open English WordNet 2026, CC BY 4.0, en-word.net", T.faint);
    scroll_end(u, r, &vsc, a.y - c.y + 10);
    if (*next_) {
        go(next_, true);
        *next_ = 0;
        u->again = true;
    }
}

static void results(struct ui *u, struct rect r, const char *none) {
    struct rect c = scroll_begin(u, r, &vsc);
    char to[80] = "";
    for (int i = 0; i < Jout.n; i++) {
        struct rect b = R(c.x, c.y + i * 48, c.w - 12, 44);
        NOTE("row\t%s", Jout.r[i].w);
        if (list_row(u, b, &Jout.r[i], false) & H_CLICK) snprintf(to, sizeof(to), "%s", Jout.r[i].w);
        text_in(u->c, R(b.x + 10, b.y + 3, b.w - 20, 20), 0, F_MED, T.fs, Jout.r[i].w, T.text);
        text_in(u->c, R(b.x + 10, b.y + 22, b.w - 20, 18), 0, F_REG, T.fs - 1, Jout.r[i].text, T.dim);
    }
    scroll_end(u, r, &vsc, Jout.n * 48);
    if (job.state) spinner(u, center(r, 32, 32));
    else if (!Jout.n) empty_state(u, r, "search", none, "");
    if (*to) go(to, true);
}

// ---- quiz ---------------------------------------------------------------------------------------
static struct {
    char w[4][80], text[400];
    int right, chosen, good, all;
} Z = { .right = -1 };

static void quiz_new(void) {
    int from_kept = 0;
    for (const char *p = kept; *p; p++) from_kept += *p == '\n';
    Z.chosen = -1;
    Z.right = -1;
    u32 r;
    getrandom(&r, 4, 0);
    for (int i = 0; i < 4; i++) do {
            any_word(Z.w[i], true, 0);
            for (int k = 0; k < i; k++)
                if (!strcmp(Z.w[k], Z.w[i])) *Z.w[i] = 0;
        } while (!*Z.w[i]);
    int at = r % 4;
    if (from_kept && r / 4 % 2) {  // every other question is about a word that was kept
        const char *p = kept;
        for (int k = r / 8 % from_kept; k--;) p = strchr(p, '\n') + 1;
        snprintf(Z.w[at], 80, "%.*s", (int)strcspn(p, "\n"), p);
    }
    char was[80];
    snprintf(was, sizeof(was), "%s", V.word);
    if (!show(Z.w[at], false) || !V.n) return;
    snprintf(Z.text, sizeof(Z.text), "(%s) %s", KIND[V.s[0].kind % 5], V.s[0].text);
    Z.right = at;
    if (*was) show(was, true);
    else view_drop();
}

static void quiz_page(struct ui *u, struct rect r) {
    if (Z.right < 0) quiz_new();
    if (Z.right < 0) return;
    r.w = MIN(r.w, 520);
    text_in(u->c, cut_top(&r, 30), 0, F_BOLD, 18, "Which word is it?", T.text);
    struct rect b = cut_top(&r, 110);
    card(u, b);
    text_wrap(u->c, inset(b, 16), 0, F_REG, T.fs + 2, Z.text, T.text);
    cut_top(&r, 12);
    for (int i = 0; i < 4; i++) {
        b = cut_top(&r, 42);
        bool over = Z.chosen >= 0;
        if (button(u, b, sfmt("%d  %s", i + 1, Z.w[i]),
                B_LEFT |
                    (over && i == Z.chosen && i != Z.right ? B_DANGER
                            : over && i == Z.right         ? B_PRIMARY
                                                           : 0)) ||
            (!over && ui_key(u, 0, '1' + i))) {
            if (!over) {
                Z.chosen = i;
                Z.all++;
                Z.good += i == Z.right;
                play_sound(i == Z.right ? "done" : "error");
            } else go(Z.w[i], true);
        }
        cut_top(&r, 6);
    }
    cut_top(&r, 8);
    b = cut_top(&r, 36);
    text_in(u->c, R(b.x, b.y, 200, 36), 0, F_REG, T.fs, Z.all ? sfmt("%d of %d right", Z.good, Z.all) : "", T.dim);
    if (Z.chosen >= 0 && (button(u, R(b.x + b.w - 110, b.y, 110, 36), "Next", B_PRIMARY) || ui_key(u, 0, KEY_ENTER)))
        quiz_new();
}

static void kept_page(struct ui *u, struct rect r) {
    if (!*kept) {
        empty_state(u, r, "star", "No words kept yet",
            "The star next to a word keeps it here. The quiz asks for these words more often.");
        return;
    }
    text_in(u->c, cut_top(&r, 34), 0, F_BOLD, 18, "Words you have kept", T.text);
    struct rect c = scroll_begin(u, r, &vsc);
    char to[80] = "", off[80] = "";
    int n = 0;
    for (const char *p = kept; *p; p += strcspn(p, "\n") + 1, n++) {
        char w[80];
        snprintf(w, sizeof(w), "%.*s", (int)strcspn(p, "\n"), p);
        struct rect b = R(c.x, c.y + n * 38, c.w - 12, 34);
        NOTE("row\t%s", w);
        if (list_row(u, R(b.x, b.y, b.w - 40, b.h), p, false) & H_CLICK) snprintf(to, sizeof(to), "%s", w);
        text_in(u->c, R(b.x + 10, b.y, b.w - 60, b.h), 0, F_MED, T.fs, w, T.text);
        if (icon_button(u, R(b.x + b.w - 34, b.y + 2, 30, 30), "close", "Forget", 0))
            snprintf(off, sizeof(off), "%s", w);
    }
    scroll_end(u, r, &vsc, n * 38);
    if (*off) keep_word(off);
    if (*to) go(to, true);
}

static void frame(struct ui *u, void *data) {
    (void)data;
    static bool first = true;
    struct rect bar, r = header_bar(u, 48, &bar), s = cut_left(&r, 230);
    if (D.fd < 0) {
        text_in(u->c, bar, 0, F_BOLD, T.fs + 1, "Vectra Dictionary", T.text);
        r.x -= 230, r.w += 230;
        empty_state(u, r, "book", "The words are not here",
            is_live() ? "They are on the medium VectraOS was started from. Leave it plugged in."
                      : "The file /packs/extra.img is missing. An update from the VectraOS medium brings it back.");
        return;
    }
    if (icon_button(u, R(bar.x, bar.y + 8, 32, 32), "arrow-left", "Back", hist_at > 0 ? 0 : B_OFF) ||
        (hist_at > 0 && ui_key(u, M_ALT, KEY_LEFT)))
        go(hist[--hist_at], false);
    if (icon_button(u, R(bar.x + 34, bar.y + 8, 32, 32), "arrow-right", "Forward", hist_at < hist_n - 1 ? 0 : B_OFF) ||
        (hist_at < hist_n - 1 && ui_key(u, M_ALT, KEY_RIGHT)))
        go(hist[++hist_at], false);
    struct rect e = R(bar.x + 74, bar.y + 8, MIN(bar.w - 330, 380), 32);
    int t = textbox(u, e, q, sizeof(q), "A word, or a pattern like b?ll*", first ? E_FOCUS : 0);
    first = false;
    if (t == 1) typed();
    if (t == 2 && *q) {
        if (nlist) go(list[0], true);
        else {
            char base[80];
            if (base_form(q, base, sizeof(base))) go(base, true);
            else first_of_them();
        }
    }
    float x = e.x + e.w + 8;
    if (button(u, R(x, bar.y + 8, 120, 32), "search|In meanings", *q ? 0 : B_OFF))
        look(S_TEXT, q), page = 1, vsc = (struct scroll){ 0 };
    x += 126;
    if (icon_button(u, R(x, bar.y + 8, 32, 32), "dice", "Any word", 0)) {
        char w[80] = "";
        any_word(w, false, 0);
        if (*w) go(w, true);
    }
    if (icon_button(u, R(x + 34, bar.y + 8, 32, 32), "star", "Words you have kept", page == 2 ? B_ON : 0))
        page = page == 2 ? 0 : 2, vsc = (struct scroll){ 0 };
    if (icon_button(u, R(x + 68, bar.y + 8, 32, 32), "brain", "Quiz", page == 3 ? B_ON : 0))
        page = page == 3 ? 0 : 3, u->focus = 0;

    fill(u->c, s, T.side);
    s = inset2(s, 8, 8);
    struct rect c = scroll_begin(u, s, &lsc);
    char to[80] = "";
    bool guess = *q && !nlist, pattern = strpbrk(q, "?*") != NULL;
    int n = *q ? guess ? (Jout.kind != S_TEXT ? Jout.n : 0) : nlist : hist_n;
    struct rect h = R(c.x, c.y, c.w, 24);
    text_in(u->c, R(h.x + 8, h.y, h.w, 24), 0, F_REG, T.fs - 1.5f,
        !*q ? hist_n ? "Seen today" : ""
            : pattern ? sfmt("%d words", n)
            : guess   ? job.state ? "Looking…"
                : n             ? "Did you mean"
                                : "Nothing like that"
                      : "",
        T.faint);
    float y0 = *q && !guess ? 0 : 26;
    int move = page == 0 && u->focus ? ui_key(u, 0, KEY_DOWN) ? 1 : ui_key(u, 0, KEY_UP) ? -1 : 0 : 0, sel = -1;
    for (int i = 0; i < n; i++) {
        const char *w = *q ? guess ? Jout.r[i].w : list[i] : hist[hist_n - 1 - i];
        struct rect b = R(c.x, c.y + y0 + i * 30, c.w - 8, 28);
        if (!strcmp(w, V.word)) sel = i;
        if (b.y > s.y + s.h || b.y + b.h < s.y) continue;
        NOTE("row\t%s", w);
        if (list_row(u, b, list[i % LEN(list)], page == 0 && !strcmp(w, V.word)) & H_CLICK)
            snprintf(to, sizeof(to), "%s", w);
        text_in(u->c, inset2(b, 8, 0), 0, F_REG, T.fs, w, T.text);
    }
    if (move && n) {
        sel = sel < 0 ? 0 : (sel + move + n) % n;
        snprintf(to, sizeof(to), "%s", *q ? guess ? Jout.r[sel].w : list[sel] : hist[hist_n - 1 - sel]);
        float y = y0 + sel * 30;
        lsc.to = clampf(lsc.to, y + 30 - s.h, y);
    }
    scroll_end(u, s, &lsc, y0 + n * 30);
    if (job.state) ui_wake(u, 0.1);
    r = inset2(r, 22, 16);
    if (page == 1) results(u, r, "No meaning contains all of these words");
    else if (page == 2) kept_page(u, r);
    else if (page == 3) quiz_page(u, r);
    else word_page(u, r);
    if (*to) go(to, true);
    say_frame(u);
}

static int print(const char *w) {  // dictionary --print WORD
    char base[80];
    if (!show(w, true) && !show(w, false) && (!base_form(w, base, sizeof(base)) || !show(base, false))) {
        J = (typeof(J)){ .kind = S_SPELL };
        snprintf(J.q, sizeof(J.q), "%s", w);
        struct task t = { 0 };
        job_fn(&t);
        if (J.n && J.r[0].far < -4) show(J.r[0].w, true);
        else {
            fprintf(stderr, "%s: not in the dictionary%s", w, J.n ? ", did you mean" : "\n");
            for (int i = 0; i < MIN(J.n, 6); i++)
                fprintf(stderr, "%s %s%s", i ? "," : "", J.r[i].w, i == MIN(J.n, 6) - 1 ? "?\n" : "");
            return 1;
        }
    }
    printf("%s  %s\n", V.word, V.said);
    for (int i = 0; i < V.n; i++) {
        printf("%3d. %s: %s\n", i + 1, KIND[V.s[i].kind % 5], V.s[i].text);
        if (*V.s[i].ex) printf("     \"%.*s\"\n", (int)strcspn(V.s[i].ex, "\t\n"), V.s[i].ex);
    }
    return 0;
}

int app_dictionary(int c, char **v) {
    bool there = dict_open();
    if (c > 2 && !strcmp(v[1], "--print")) {
        if (!there) return fprintf(stderr, "dictionary: the words are not here\n"), 2;
        int r = 0;
        for (int i = 2; i < c; i++) r |= print(v[i]);
        return r;
    }
    kept_load();
    win = win_open("Vectra Dictionary", "dictionary", 860, 580, 0, frame, NULL);
    if (there && c > 1 && *v[1] != '-') {
        snprintf(q, sizeof(q), "%s", v[1]);
        typed();
        if (nlist) go(list[0], true);
    } else if (there) {  // the word of the day
        time_t t = time(NULL);
        char w[80] = "";
        u32 day = localtime(&t)->tm_yday + 400 * localtime(&t)->tm_year;
        any_word(w, true, day * 2654435761u | 1);
        if (*w) go(w, true), today = true;
    }
    return app_run();
}
