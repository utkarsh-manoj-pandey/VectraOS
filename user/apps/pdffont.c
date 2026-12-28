// SPDX-License-Identifier: GPL-3.0-or-later
// Fonts of PDF files, see pdffont.h
#include "pdffont.h"
#include "glyphs.h"

// ---- outlines -------------------------------------------------------------------------------------------------------
void pp_add(struct ppath *p, int op, const float *v) {
    static const u8 N[] = { 2, 2, 4, 6, 0 };
    if (p->n == p->c) {
        p->c = p->c ? p->c * 2 : 16;
        p->op = realloc(p->op, p->c);
        if (!p->op) abort();
    }
    if (p->nv + 6 > p->cv) {
        p->cv = p->cv ? p->cv * 2 : 48;
        p->v = realloc(p->v, p->cv * sizeof(float));
        if (!p->v) abort();
    }
    p->op[p->n++] = op;
    if (N[op]) memcpy(p->v + p->nv, v, N[op] * sizeof(float));
    p->nv += N[op];
}

void pp_reset(struct ppath *p) { p->n = p->nv = 0; }

void pp_free(struct ppath *p) {
    free(p->v), free(p->op);
    memset(p, 0, sizeof(*p));
}

static void mv(struct ppath *p, float x, float y) { pp_add(p, P_M, (float[]){ x, y }); }
static void ln(struct ppath *p, float x, float y) { pp_add(p, P_L, (float[]){ x, y }); }
static void cu(struct ppath *p, float a, float b, float c, float d, float e, float f) {
    pp_add(p, P_C, (float[]){ a, b, c, d, e, f });
}
static void zz(struct ppath *p) {
    if (p->n && p->op[p->n - 1] != P_Z) pp_add(p, P_Z, NULL);
}

// ---- reading numbers, never outside of the file
// -----------------------------------------------------------------------
static u32 r8(const struct pfont *f, size_t o) { return o < f->len ? f->data[o] : 0; }
static u32 r16(const struct pfont *f, size_t o) { return o + 2 <= f->len ? f->data[o] << 8 | f->data[o + 1] : 0; }
static int s16(const struct pfont *f, size_t o) { return (i16)r16(f, o); }
static u32 r32(const struct pfont *f, size_t o) { return r16(f, o) << 16 | r16(f, o + 2); }

// ---- names ----------------------------------------------------------------------------------------------------------
static int name_find(const char *s, int n) {  // number in glyphs.h, -1
    int a = 0, z = NGLYPHS - 1;
    while (a <= z) {
        int m = (a + z) / 2, c = strncmp(s, GN + GO[m], n);
        if (!c) c = -(u8)GN[GO[m] + n];
        if (!c) return m;
        if (c < 0) z = m - 1;
        else a = m + 1;
    }
    return -1;
}

static int hex_run(const char *s, int n, u32 *v) {  // hex digits in capitals
    int k = 0;
    for (*v = 0; k < n && isxdigit((u8)s[k]); k++)
        *v = *v << 4 | (isdigit((u8)s[k]) ? s[k] - '0' : (s[k] | 32) - 'a' + 10);
    return k;
}

u32 pf_name_unicode(const char *s, u32 *more, int *nm) {
    int n = strlen(s), k = 0;
    const char *dot = strchr(s + (*s != 0), '.');
    if (dot) n = dot - s;
    if (nm) *nm = 0;
    int i = name_find(s, n);
    if (i >= 0) return GU[i];
    u32 first = 0, v;
    if (n >= 7 && !strncmp(s, "uni", 3) && hex_run(s + 3, 4, &v) == 4) {
        for (int p = 3; p + 4 <= n && hex_run(s + p, 4, &v) == 4; p += 4) {
            if (!first) first = v;
            else if (more && k < 7) more[k++] = v;
        }
        if (nm) *nm = k;
        return first;
    }
    if (n >= 5 && *s == 'u' && hex_run(s + 1, 6, &v) == n - 1 && v < 0x110000) return v;
    if (memchr(s, '_', n)) {  // f_f_i
        for (const char *p = s, *e = s + n; p < e;) {
            const char *q = memchr(p, '_', e - p);
            if (!q) q = e;
            char b[40];
            snprintf(b, sizeof(b), "%.*s", (int)(q - p), p);
            v = memchr(b, '_', strlen(b)) ? 0 : pf_name_unicode(b, NULL, NULL);
            if (v && !first) first = v;
            else if (v && more && k < 7) more[k++] = v;
            p = q + 1;
        }
        if (nm) *nm = k;
        return first;
    }
    // names of the programs that made the font: g12, cid34, glyph5 say nothing
    return 0;
}

const char *pf_name_for(u32 c, char *b, int n) {
    if (c < 0x250 || (c >= 0x2010 && c < 0x2200))
        for (int i = 0; i < (int)LEN(GU); i++)
            if (GU[i] == c && !strstr(GN + GO[i], "afii") && !strstr(GN + GO[i], "SF"))
                return snprintf(b, n, "%s", GN + GO[i]), b;
    snprintf(b, n, c < 0x10000 ? "uni%04X" : "u%05X", c);
    return b;
}

static u32 name_means(const struct pfont *f, const char *s, u32 *more, int *n) {
    int a = 0, z;
    while (a < 3 && isalpha((u8)s[a])) a++;
    for (z = a; isdigit((u8)s[z]);) z++;
    if (!f->dings && a && a < 3 && !s[z] && z - a >= 2 &&
        z - a <= 3) {  // a224: the program numbered them. Only the font of signs has such names
        int v = atoi(s + a);
        if (n) *n = 0;
        return v >= 32 && v < 256 && ENC[1][v] ? GU[ENC[1][v] - 1] : 0;
    }
    return pf_name_unicode(s, more, n);
}

static const char *name_of(const struct pfont *f, int code) {  // of a code, "" when it has none
    if (f->xname && f->xname[code]) return f->xname[code];
    return f->nm && f->nm[code] ? GN + GO[f->nm[code] - 1] : "";
}

// ---- TrueType -------------------------------------------------------------------------------------------------------
static bool tt_open(struct pfont *f) {
    u32 at = 0;
    if (r32(f, 0) == 0x74746366) at = r32(f, 12);  // a collection: the first one
    int n = r16(f, at + 4);
    u32 head = 0, maxp = 0, hhea = 0, cmap = 0, maxp_n = 0;
    for (int i = 0; i < n && i < 100; i++) {
        size_t e = at + 12 + 16 * i;
        u32 tag = r32(f, e), o = r32(f, e + 8), l = r32(f, e + 12);
        if (o >= f->len) continue;
        l = MIN(l, f->len - o);
        if (tag == 0x68656164) head = o;
        else if (tag == 0x6D617870) maxp = o, maxp_n = l;
        else if (tag == 0x68686561) hhea = o;
        else if (tag == 0x636D6170) cmap = o;
        else if (tag == 0x676C7966) f->glyf = o, f->glyf_n = l;
        else if (tag == 0x6C6F6361) f->loca = o, f->loca_n = l;
        else if (tag == 0x686D7478) f->hmtx = o, f->hmtx_n = l;
        else if (tag == 0x706F7374) f->post = o, f->post_n = l;
    }
    if (!f->glyf || !f->loca) return false;
    // bytes were lost on the way: nothing lies where it should
    if (head && maxp && r32(f, head + 12) != 0x5F0F3CF5 && r32(f, maxp) != 0x10000 && r32(f, maxp) != 0x5000)
        return false;
    f->em = head ? r16(f, head + 18) : 1000;
    if (f->em < 16 || f->em > 16384) f->em = 1000;
    f->long_loca = head && r16(f, head + 50);
    int most = f->loca_n / (f->long_loca ? 4 : 2) - 1;
    f->nglyph = maxp && maxp_n >= 6 ? (int)r16(f, maxp + 4) : most;
    // some files say the wrong length for the places of the letters
    if (!f->long_loca && f->nglyph > 0 && f->nglyph * 4 + 4 <= (int)f->loca_n) {
        bool fits = true;
        for (int i = 0; i <= f->nglyph && fits; i++) fits = r32(f, f->loca + 4 * (size_t)i) <= f->glyf_n + 4;
        if (fits) f->long_loca = true, most = f->loca_n / 4 - 1;
    } else if (f->long_loca && f->nglyph > most && f->nglyph * 2 + 2 <= (int)f->loca_n + 2) {
        bool fits = most > 0;  // a file may also just count too many letters
        for (int i = 0; i < most && fits; i++)
            fits = r32(f, f->loca + 4 * (size_t)i) <= r32(f, f->loca + 4 * (size_t)i + 4) &&
                r32(f, f->loca + 4 * (size_t)i + 4) <= f->glyf_n + 4;
        if (!fits) f->long_loca = false, most = f->loca_n / 2 - 1;
    }
    f->nglyph = MAX(0, MIN(f->nglyph, most));
    f->nhm = hhea ? r16(f, hhea + 34) : 0;
    for (int k = 0; cmap > 4 && k < 7; k++) {  // it does not always start where the file says
        u32 at = cmap + (k & 1 ? -(k + 1) / 2 : k / 2), m = r16(f, at + 2);
        if (r16(f, at) || !m || m > 40 || r32(f, at + 8) < 4 + 8 * m || at + r32(f, at + 8) >= f->len) continue;
        cmap = at;
        break;
    }
    n = cmap ? r16(f, cmap + 2) : 0;
    for (int i = 0; i < n && i < 40; i++) {
        size_t e = cmap + 4 + 8 * i;
        u32 p = r16(f, e), c = r16(f, e + 2), o = cmap + r32(f, e + 4);
        if (o >= f->len || o < cmap) continue;
        if (p == 3 && (c == 1 || c == 10)) f->cm31 = f->cm31 && c == 1 ? f->cm31 : o;
        else if (p == 3 && !c) f->cm30 = o;
        else if (p == 1 && !c) f->cm10 = o;
        else if (!p) f->cmu = o;
    }
    f->m[0] = f->m[3] = 1.0f / f->em;
    f->m[1] = f->m[2] = f->m[4] = f->m[5] = 0;
    return f->nglyph > 0;
}

static int tt_char(const struct pfont *f, u32 t, u32 c) {
    if (!t) return 0;
    int kind = r16(f, t);
    if (kind == 0) return c < 256 ? r8(f, t + 6 + c) : 0;
    if (kind == 6) {
        u32 a = r16(f, t + 6), n = r16(f, t + 8);
        return c >= a && c < a + n ? r16(f, t + 10 + 2 * (c - a)) : 0;
    }
    if (kind == 4 && c < 65536) {
        int n = r16(f, t + 6) / 2, a = 0, z = n - 1;
        while (a < z) {
            int m = (a + z) / 2;
            if (r16(f, t + 14 + 2 * m) < c) a = m + 1;
            else z = m;
        }
        size_t s = t + 16 + 2 * n;
        for (; a < n && a <= z + 1; a++) {
            u32 end = r16(f, t + 14 + 2 * a), start = r16(f, s + 2 * a), ro = r16(f, s + 4 * n + 2 * a), g;
            if (c > end) continue;
            if (c < start) return 0;
            if (!ro) return (c + r16(f, s + 2 * n + 2 * a)) & 65535;
            g = r16(f, s + 4 * n + 2 * a + ro + 2 * (c - start));
            return g ? (g + r16(f, s + 2 * n + 2 * a)) & 65535 : 0;
        }
        return 0;
    }
    if (kind == 12 || kind == 10) {
        if (kind == 10) {
            u32 a = r32(f, t + 12), n = r32(f, t + 16);
            return c >= a && c - a < n ? r16(f, t + 20 + 2 * (c - a)) : 0;
        }
        u32 n = MIN(r32(f, t + 12), (u32)(f->len / 12)), a = 0, z = n;
        while (a < z) {
            u32 m = (a + z) / 2;
            size_t e = t + 16 + 12 * (size_t)m;
            if (c < r32(f, e)) z = m;
            else if (c > r32(f, e + 4)) a = m + 1;
            else return r32(f, e + 8) + c - r32(f, e);
        }
    }
    return 0;
}

// Fonts of Apple and Microsoft start with the same 226 letters: the order of MacRoman without its gaps
static int usual_glyph(int name) {  // name: number + 1
    for (int k = 32; name && k < 256; k++)
        if (ENC[2][k] == name) return k < 127 ? k - 29 : k > 127 ? k - 30 : 0;
    return 0;
}
static u32 usual_unicode(u32 g) {
    int k = g >= 3 && g < 98 ? g + 29 : g >= 98 && g < 226 ? g + 30 : 0;
    return k && ENC[2][k] ? GU[ENC[2][k] - 1] : 0;
}

static int tt_post(const struct pfont *f, const char *name) {  // a glyph by its name
    if (!f->post) return 0;
    int n = r16(f, f->post + 32), want = strlen(name), first = usual_glyph(name_find(name, want) + 1);
    if (r32(f, f->post) == 0x10000) return first < f->nglyph ? first : 0;
    if (r32(f, f->post) != 0x20000) return 0;
    for (int i = 0; first && i < n; i++)
        if ((int)r16(f, f->post + 34 + 2 * i) == first) return i;
    size_t p = f->post + 34 + 2 * (size_t)n, e = f->post + f->post_n;
    for (int k = 0; p < e && k < 65536; k++) {
        int l = r8(f, p);
        if (l == want && p + 1 + l <= f->len && !memcmp(f->data + p + 1, name, l))
            for (int i = 0; i < n; i++)
                if ((int)r16(f, f->post + 34 + 2 * i) == 258 + k) return i;
        p += 1 + l;
    }
    return 0;
}

static float tt_adv(const struct pfont *f, int g) {
    if (!f->nhm || !f->hmtx) return 0;
    return r16(f, f->hmtx + 4 * (size_t)MIN(g, f->nhm - 1)) / (float)f->em;
}

static void tt_shape(const struct pfont *f, int g, const float *m, struct ppath *o, int deep, int *left) {
    if (g < 0 || g >= f->nglyph || deep > 6 || --*left < 0) return;
    u32 a = f->long_loca ? r32(f, f->loca + 4 * (size_t)g) : r16(f, f->loca + 2 * (size_t)g) * 2;
    u32 z = f->long_loca ? r32(f, f->loca + 4 * (size_t)g + 4) : r16(f, f->loca + 2 * (size_t)g + 2) * 2;
    if (z == a || a + 10 > f->glyf_n) return;
    size_t p = f->glyf + a, end = f->glyf + (z > a ? MIN(z, f->glyf_n) : f->glyf_n);  // not always in order
    int nc = s16(f, p);
    p += 10;
    if (nc < 0) {
        for (int k = 0; k < 64; k++) {
            int fl = r16(f, p), sub = r16(f, p + 2);
            float t[6] = { 1, 0, 0, 1, 0, 0 }, q[6];
            p += 4;
            if (fl & 1) {
                if (fl & 2) t[4] = s16(f, p), t[5] = s16(f, p + 2);
                p += 4;
            } else {
                if (fl & 2) t[4] = (i8)r8(f, p), t[5] = (i8)r8(f, p + 1);
                p += 2;
            }
            if (fl & 8) t[0] = t[3] = s16(f, p) / 16384.f, p += 2;
            else if (fl & 0x40) t[0] = s16(f, p) / 16384.f, t[3] = s16(f, p + 2) / 16384.f, p += 4;
            else if (fl & 0x80)
                t[0] = s16(f, p) / 16384.f, t[1] = s16(f, p + 2) / 16384.f, t[2] = s16(f, p + 4) / 16384.f,
                t[3] = s16(f, p + 6) / 16384.f, p += 8;
            for (int i = 0; i < 3; i++) {
                q[i * 2] = t[i * 2] * m[0] + t[i * 2 + 1] * m[2] + (i == 2 ? m[4] : 0);
                q[i * 2 + 1] = t[i * 2] * m[1] + t[i * 2 + 1] * m[3] + (i == 2 ? m[5] : 0);
            }
            tt_shape(f, sub, q, o, deep + 1, left);
            if (!(fl & 0x20) || p >= end) break;
        }
        return;
    }
    if (!nc || nc > 2000) return;
    size_t ends = p;
    int np = r16(f, p + 2 * (nc - 1)) + 1;
    p += 2 * nc;
    p += 2 + r16(f, p);
    if (np > 20000 || p >= end) return;
    u8 *fl = malloc(np * (1 + 2 * sizeof(float)) + 8);
    if (!fl) return;
    float *xy = (float *)(((uintptr_t)fl + np + 7) & ~(uintptr_t)3);
    for (int i = 0; i < np;) {
        int v = r8(f, p++), rep = v & 8 ? (int)r8(f, p++) : 0;
        for (; rep >= 0 && i < np; rep--) fl[i++] = v;
    }
    for (int axis = 0; axis < 2; axis++) {
        int v = 0, sh = axis ? 4 : 2, same = axis ? 32 : 16;
        for (int i = 0; i < np; i++) {
            if (fl[i] & sh) {
                int k = r8(f, p++);
                v += fl[i] & same ? k : -k;
            } else if (!(fl[i] & same)) v += s16(f, p), p += 2;
            xy[i * 2 + axis] = v;
        }
    }
    for (int i = 0; i < np; i++) {
        float x = xy[i * 2], y = xy[i * 2 + 1];
        xy[i * 2] = x * m[0] + y * m[2] + m[4];
        xy[i * 2 + 1] = x * m[1] + y * m[3] + m[5];
    }
    for (int c = 0, s = 0; c < nc; c++) {
        int e = r16(f, ends + 2 * c), n = e - s + 1;
        if (e >= np || n < 1) break;
        if (n >= 2) {
#define PX(k) xy[(s + (k) % n) * 2]
#define PY(k) xy[(s + (k) % n) * 2 + 1]
#define ON(k) (fl[s + (k) % n] & 1)
            int b = 0;
            float sx, sy;
            while (b < n && !ON(b)) b++;
            if (b < n) sx = PX(b), sy = PY(b);
            else b = 0, sx = (PX(0) + PX(n - 1)) / 2, sy = (PY(0) + PY(n - 1)) / 2;
            bool half = !ON(b);
            mv(o, sx, sy);
            for (int k = half ? 0 : 1; k < n + (half ? 0 : 1);) {
                if (ON(b + k)) {
                    ln(o, PX(b + k), PY(b + k));
                    k++;
                    continue;
                }
                float x = PX(b + k), y = PY(b + k), x2, y2;
                bool last = k + 1 >= n + (half ? 0 : 1);
                if (last) x2 = sx, y2 = sy;
                else if (ON(b + k + 1)) x2 = PX(b + k + 1), y2 = PY(b + k + 1);
                else x2 = (x + PX(b + k + 1)) / 2, y2 = (y + PY(b + k + 1)) / 2;
                pp_add(o, P_Q, (float[]){ x, y, x2, y2 });
                k += !last && ON(b + k + 1) ? 2 : 1;
            }
            zz(o);
#undef PX
#undef PY
#undef ON
        }
        s = e + 1;
    }
    free(fl);
}

// ---- CFF ------------------------------------------------------------------------------------------------------------
static struct cffidx cff_index(const struct pfont *f, size_t p, size_t *next) {
    struct cffidx x = { .at = p, .n = r16(f, p), .z = r8(f, p + 2) };
    if (!x.n || x.z < 1 || x.z > 4 || p + 3 + (size_t)(x.n + 1) * x.z > f->len) {
        x.n = 0;
        *next = p + 2;
        return x;
    }
    x.data = p + 2 + (x.n + 1) * x.z;
    u32 e = 0;
    for (int i = 0; i < x.z; i++) e = e << 8 | r8(f, p + 3 + (size_t)x.n * x.z + i);
    x.end = MIN((u64)x.data + e, (u64)f->len);
    *next = x.end;
    return x;
}

static bool cff_item(const struct pfont *f, const struct cffidx *x, int i, u32 *a, u32 *z) {
    if (i < 0 || i >= x->n) return false;
    u32 v[2] = { 0, 0 };
    for (int k = 0; k < 2; k++)
        for (int j = 0; j < x->z; j++) v[k] = v[k] << 8 | r8(f, x->at + 3 + (size_t)(i + k) * x->z + j);
    if (v[0] < 1 || v[1] < v[0] || (u64)x->data + v[1] > x->end) return false;
    *a = x->data + v[0], *z = x->data + v[1];
    return true;
}

struct cffdict {
    float v[20][8];
    u8 n[20];
};

enum { CT_CHARSET, CT_ENC, CT_CHARS, CT_PRIV, CT_MATRIX, CT_ROS, CT_FDA, CT_FDS, CT_SUBRS, CT_DW, CT_NW, CT_MAX };

static void cff_dict(const struct pfont *f, u32 p, u32 e, struct cffdict *d) {
    static const struct {
        u16 op;
        u8 to;
    } O[] = { { 15, CT_CHARSET }, { 16, CT_ENC }, { 17, CT_CHARS }, { 18, CT_PRIV }, { 1207, CT_MATRIX },
        { 1230, CT_ROS }, { 1236, CT_FDA }, { 1237, CT_FDS }, { 19, CT_SUBRS }, { 20, CT_DW }, { 21, CT_NW } };
    float st[48];
    int n = 0;
    memset(d, 0, sizeof(*d));
    while (p < e) {
        int b = r8(f, p++);
        if (b <= 21) {
            int op = b == 12 ? 1200 + (int)r8(f, p++) : b;
            for (int i = 0; i < (int)LEN(O); i++)
                if (O[i].op == op) {
                    d->n[O[i].to] = MIN(n, 8);
                    memcpy(d->v[O[i].to], st, d->n[O[i].to] * sizeof(float));
                }
            n = 0;
            continue;
        }
        float v = 0;
        if (b == 28) v = s16(f, p), p += 2;
        else if (b == 29) v = (i32)r32(f, p), p += 4;
        else if (b == 30) {
            char t[40];
            int k = 0;
            for (bool end = false; !end && p < e;) {
                int c = r8(f, p++);
                for (int h = 4; h >= 0 && !end; h -= 4) {
                    int q = c >> h & 15;
                    if (q == 15) end = true;
                    else if (k < 36) {
                        t[k++] = "0123456789.EE -"[q];
                        if (q == 12) t[k++] = '-';
                    }
                }
            }
            t[k] = 0;
            v = strtof(t, NULL);
        } else if (b >= 32 && b <= 246) v = b - 139;
        else if (b >= 247 && b <= 250) v = (b - 247) * 256 + (int)r8(f, p++) + 108;
        else if (b >= 251 && b <= 254) v = -(b - 251) * 256 - (int)r8(f, p++) - 108;
        if (n < 48) st[n++] = v;
    }
}

static void cff_private(struct pfont *f, const struct cffdict *t, struct cffpriv *p) {
    if (t->n[CT_PRIV] < 2 || t->v[CT_PRIV][0] < 0 || t->v[CT_PRIV][1] < 0) return;
    u32 at = t->v[CT_PRIV][1], n = t->v[CT_PRIV][0];
    if ((u64)at + n > f->len) return;
    struct cffdict d;
    cff_dict(f, at, at + n, &d);
    p->dw = d.v[CT_DW][0], p->nw = d.v[CT_NW][0];
    size_t next;
    if (d.n[CT_SUBRS] && d.v[CT_SUBRS][0] > 0) p->sub = cff_index(f, at + (u32)d.v[CT_SUBRS][0], &next);
}

static void mul(float *o, const float *a, const float *b) {  // first a, then b
    float r[6] = { a[0] * b[0] + a[1] * b[2], a[0] * b[1] + a[1] * b[3], a[2] * b[0] + a[3] * b[2],
        a[2] * b[1] + a[3] * b[3], a[4] * b[0] + a[5] * b[2] + b[4], a[4] * b[1] + a[5] * b[3] + b[5] };
    memcpy(o, r, sizeof(r));
}

static bool cff_open(struct pfont *f) {
    if (r32(f, 0) == 0x4F54544F) {  // the table of an OpenType font
        int n = r16(f, 4);
        for (int i = 0; i < n; i++) {
            size_t e = 12 + 16 * (size_t)i;
            u32 tag = r32(f, e), o = r32(f, e + 8), l = r32(f, e + 12);
            if (tag == 0x43464620 && o < f->len) {
                // everything in a CFF table is counted from its beginning
                size_t len = MIN((size_t)l, f->len - o);
                u8 *t = malloc(len + 1);
                if (!t) return false;
                memcpy(t, f->data + o, len);
                if (f->own) free((void *)f->data);
                f->data = t, f->len = len, f->own = true;
                break;
            }
        }
        if (r32(f, 0) == 0x4F54544F) return false;
    }
    if (r8(f, 0) != 1) return false;
    size_t p = r8(f, 2);
    cff_index(f, p, &p);
    struct cffidx top = cff_index(f, p, &p);
    f->strs = cff_index(f, p, &p);
    f->gsub = cff_index(f, p, &p);
    u32 a, z;
    if (!cff_item(f, &top, 0, &a, &z)) return false;
    struct cffdict d;
    cff_dict(f, a, z, &d);
    if (!d.n[CT_CHARS]) return false;
    f->chars = cff_index(f, (u32)MAX(d.v[CT_CHARS][0], 0), &p);
    f->nglyph = f->chars.n;
    if (!f->nglyph) return false;
    f->charset = MAX(d.v[CT_CHARSET][0], 0), f->encoding = MAX(d.v[CT_ENC][0], 0);
    f->cid_keyed = d.n[CT_ROS] > 0;
    static const float UNIT[6] = { .001f, 0, 0, .001f, 0, 0 };
    bool own = d.n[CT_MATRIX] == 6 && (d.v[CT_MATRIX][0] || d.v[CT_MATRIX][1]);
    memcpy(f->m, own ? d.v[CT_MATRIX] : UNIT, sizeof(UNIT));
    if (f->cid_keyed) {
        f->fdsel = MAX(d.v[CT_FDS][0], 0);
        f->fds = cff_index(f, (u32)MAX(d.v[CT_FDA][0], 0), &p);
        f->npriv = CLAMP(f->fds.n, 1, 256);
        f->priv = calloc(f->npriv, sizeof(*f->priv));
        if (!f->priv) abort();
        for (int i = 0; i < f->fds.n && i < 256; i++) {
            struct cffdict e;
            if (!cff_item(f, &f->fds, i, &a, &z)) continue;
            cff_dict(f, a, z, &e);
            cff_private(f, &e, &f->priv[i]);
            if (e.n[CT_MATRIX] == 6 && (e.v[CT_MATRIX][0] || e.v[CT_MATRIX][1])) {
                f->priv[i].has = true;
                if (own) mul(f->priv[i].m, e.v[CT_MATRIX], f->m);
                else memcpy(f->priv[i].m, e.v[CT_MATRIX], sizeof(f->m));
            }
        }
    } else {
        f->npriv = 1;
        f->priv = calloc(1, sizeof(*f->priv));
        if (!f->priv) abort();
        cff_private(f, &d, f->priv);
    }
    return true;
}

static int cff_sid(const struct pfont *f, int g) {  // name (or CID) of a glyph
    if (g <= 0) return 0;
    if (f->charset <= 2 && !f->cid_keyed) {
        static const u16 EXPERT[][2] = { { 1, 1 }, { 229, 238 }, { 13, 15 }, { 99, 99 }, { 239, 248 }, { 27, 28 },
            { 249, 266 }, { 109, 110 }, { 267, 318 }, { 158, 158 }, { 155, 155 }, { 163, 163 }, { 319, 326 },
            { 150, 150 }, { 164, 164 }, { 169, 169 }, { 327, 378 } };
        static const u16 SUBSET[][2] = { { 1, 1 }, { 231, 232 }, { 235, 238 }, { 13, 15 }, { 99, 99 }, { 239, 248 },
            { 27, 28 }, { 249, 251 }, { 253, 266 }, { 109, 110 }, { 267, 270 }, { 272, 272 }, { 300, 302 },
            { 305, 305 }, { 314, 315 }, { 158, 158 }, { 155, 155 }, { 163, 163 }, { 320, 326 }, { 150, 150 },
            { 164, 164 }, { 169, 169 }, { 327, 346 } };
        if (!f->charset) return g <= 228 ? g : 0;
        const u16(*t)[2] = f->charset == 1 ? EXPERT : SUBSET;
        int n = f->charset == 1 ? LEN(EXPERT) : LEN(SUBSET);
        g--;
        for (int i = 0; i < n; i++) {
            int k = t[i][1] - t[i][0] + 1;
            if (g < k) return t[i][0] + g;
            g -= k;
        }
        return 0;
    }
    if (f->charset <= 2) return g;
    size_t p = f->charset;
    int kind = r8(f, p++), at = 1;
    if (!kind) return r16(f, p + 2 * (size_t)(g - 1));
    while (at < f->nglyph && p < f->len) {
        int first = r16(f, p), left = kind == 1 ? r8(f, p + 2) : r16(f, p + 2);
        p += kind == 1 ? 3 : 4;
        if (g <= at + left) return first + g - at;
        at += left + 1;
    }
    return 0;
}

static int cff_of_sid(const struct pfont *f, int sid) {  // the glyph with this name or CID, -1
    if (!sid) return 0;
    if (f->charset <= 2) {
        if (f->cid_keyed || (!f->charset && sid <= 228)) return sid < f->nglyph ? sid : -1;
        for (int g = 1; g < f->nglyph; g++)
            if (cff_sid(f, g) == sid) return g;
        return -1;
    }
    size_t p = f->charset;
    int kind = r8(f, p++), at = 1;
    if (!kind) {
        for (; at < f->nglyph; at++, p += 2)
            if ((int)r16(f, p) == sid) return at;
        return -1;
    }
    while (at < f->nglyph && p < f->len) {
        int first = r16(f, p), left = kind == 1 ? r8(f, p + 2) : r16(f, p + 2);
        p += kind == 1 ? 3 : 4;
        if (sid >= first && sid <= first + left) return at + sid - first < f->nglyph ? at + sid - first : -1;
        at += left + 1;
    }
    return -1;
}

static int cff_by_name(const struct pfont *f, const char *s) {
    int n = strlen(s), k = name_find(s, n);
    if (k >= 0)
        for (int i = 1; i < 391; i++)
            if (CFFSTR[i] == k + 1) {
                int g = cff_of_sid(f, i);
                if (g >= 0) return g;
                break;
            }
    for (int i = 0; i < f->strs.n; i++) {
        u32 a, z;
        if (cff_item(f, &f->strs, i, &a, &z) && (int)(z - a) == n && !memcmp(f->data + a, s, n)) {
            int g = cff_of_sid(f, 391 + i);
            if (g >= 0) return g;
        }
    }
    return -1;
}

static void cff_name(const struct pfont *f, int sid, char *b, int n) {
    u32 a, z;
    *b = 0;
    if (sid < 391) snprintf(b, n, "%s", CFFSTR[sid] ? GN + GO[CFFSTR[sid] - 1] : "");
    else if (cff_item(f, &f->strs, sid - 391, &a, &z))
        snprintf(b, n, "%.*s", (int)MIN(z - a, 100u), (const char *)f->data + a);
}

static int cff_fd(const struct pfont *f, int g) {
    if (!f->cid_keyed || !f->fdsel) return 0;
    int kind = r8(f, f->fdsel);
    if (!kind) return r8(f, f->fdsel + 1 + g);
    if (kind == 3) {
        int n = r16(f, f->fdsel + 1), a = 0, z = n - 1;
        while (a < z) {
            int m = (a + z + 1) / 2;
            if ((int)r16(f, f->fdsel + 3 + 3 * (size_t)m) <= g) a = m;
            else z = m - 1;
        }
        return r8(f, f->fdsel + 5 + 3 * (size_t)a);
    }
    return 0;
}

struct cs {  // running a letter
    const struct pfont *f;
    struct ppath *o;
    const float *m;
    float x, y, st[192], ps[24], wid, lsb;
    int n, nps, hints, left;
    bool open, wide, end, flex;
    float fx[14];
    int nfx;
    const struct cffpriv *pv;
};

static void cs_pt(struct cs *c, float x, float y, float *o) {
    o[0] = x * c->m[0] + y * c->m[2] + c->m[4];
    o[1] = x * c->m[1] + y * c->m[3] + c->m[5];
}

static void cs_move(struct cs *c, float dx, float dy) {
    c->x += dx, c->y += dy;
    if (c->flex) {
        if (c->nfx < 14) c->fx[c->nfx++] = c->x, c->fx[c->nfx++] = c->y;
        return;
    }
    if (c->open) zz(c->o);
    float p[2];
    cs_pt(c, c->x, c->y, p);
    mv(c->o, p[0], p[1]);
    c->open = true;
}

static void cs_line(struct cs *c, float dx, float dy) {
    if (!c->open) cs_move(c, 0, 0);
    c->x += dx, c->y += dy;
    float p[2];
    cs_pt(c, c->x, c->y, p);
    ln(c->o, p[0], p[1]);
}

static void cs_curve(struct cs *c, float a, float b, float d, float e, float g, float h) {
    if (!c->open) cs_move(c, 0, 0);
    float p[6], x1 = c->x + a, y1 = c->y + b, x2 = x1 + d, y2 = y1 + e;
    c->x = x2 + g, c->y = y2 + h;
    cs_pt(c, x1, y1, p), cs_pt(c, x2, y2, p + 2), cs_pt(c, c->x, c->y, p + 4);
    cu(c->o, p[0], p[1], p[2], p[3], p[4], p[5]);
}

static void cff_run(struct cs *c, u32 p, u32 e, int deep) {
    const struct pfont *f = c->f;
#define ARGS(k)                                                                               \
    if (!c->wide) {                                                                           \
        c->wide = true;                                                                       \
        if (c->n > (k)) c->wid = c->st[0], memmove(c->st, c->st + 1, --c->n * sizeof(float)); \
    }
    while (p < e && !c->end) {
        if (--c->left < 0) {
            c->end = true;
            return;
        }
        int b = r8(f, p++), i = 0;
        float *s = c->st;
        if (b >= 32 || b == 28) {
            float v;
            if (b == 28) v = s16(f, p), p += 2;
            else if (b <= 246) v = b - 139;
            else if (b <= 250) v = (b - 247) * 256 + (int)r8(f, p++) + 108;
            else if (b <= 254) v = -(b - 251) * 256 - (int)r8(f, p++) - 108;
            else v = (i32)r32(f, p) / 65536.f, p += 4;
            if (c->n < 190) s[c->n++] = v;
            continue;
        }
        int n = c->n;
        switch (b) {
        case 1:
        case 3:
        case 18:
        case 23:
            if (!c->wide) {
                c->wide = true;
                if (n & 1) c->wid = s[0], n--;
            }
            c->hints += n / 2;
            c->n = 0;
            break;
        case 19:
        case 20:
            if (!c->wide) {
                c->wide = true;
                if (n & 1) c->wid = s[0], n--;
            }
            c->hints += n / 2;
            p += (c->hints + 7) / 8;
            c->n = 0;
            break;
        case 21:
            ARGS(2);
            if (c->n >= 2) cs_move(c, s[0], s[1]);
            c->n = 0;
            break;
        case 22:
            ARGS(1);
            if (c->n >= 1) cs_move(c, s[0], 0);
            c->n = 0;
            break;
        case 4:
            ARGS(1);
            if (c->n >= 1) cs_move(c, 0, s[0]);
            c->n = 0;
            break;
        case 5:
            for (; i + 1 < n; i += 2) cs_line(c, s[i], s[i + 1]);
            c->n = 0;
            break;
        case 6:
        case 7:
            for (bool h = b == 6; i < n; i++, h = !h) cs_line(c, h ? s[i] : 0, h ? 0 : s[i]);
            c->n = 0;
            break;
        case 8:
        case 24:
            for (; i + 5 < n; i += 6) cs_curve(c, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            if (b == 24 && i + 1 < n) cs_line(c, s[i], s[i + 1]);
            c->n = 0;
            break;
        case 25:
            for (; i + 7 < n; i += 2) cs_line(c, s[i], s[i + 1]);
            if (i + 5 < n) cs_curve(c, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            c->n = 0;
            break;
        case 26: {
            float dx = n & 1 ? s[i++] : 0;
            for (; i + 3 < n; i += 4, dx = 0) cs_curve(c, dx, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
            c->n = 0;
            break;
        }
        case 27: {
            float dy = n & 1 ? s[i++] : 0;
            for (; i + 3 < n; i += 4, dy = 0) cs_curve(c, s[i], dy, s[i + 1], s[i + 2], s[i + 3], 0);
            c->n = 0;
            break;
        }
        case 30:
        case 31:
            for (bool h = b == 31; i + 3 < n; i += 4, h = !h) {
                float last = n - i == 5 ? s[i + 4] : 0;
                if (h) cs_curve(c, s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
                else cs_curve(c, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
            }
            c->n = 0;
            break;
        case 10:
        case 29: {
            const struct cffidx *x = b == 29 ? &f->gsub : &c->pv->sub;
            u32 a, z;
            if (n < 1 || deep > 10) return;
            int k = (int)s[--c->n] + (x->n < 1240 ? 107 : x->n < 33900 ? 1131 : 32768);
            if (cff_item(f, x, k, &a, &z)) cff_run(c, a, z, deep + 1);
            break;
        }
        case 11: return;
        case 14:
            if (!c->wide) {
                c->wide = true;
                if (n == 1 || n == 5) c->wid = s[0], memmove(s, s + 1, (n - 1) * sizeof(float)), n--;
            }
            if (n >= 4 && deep < 8) {  // a letter and its accent
                int g[2];
                float at[2] = { s[n - 4], s[n - 3] };
                for (int k = 0; k < 2; k++) {
                    int code = (int)CLAMP(s[n - 2 + k], 0, 255), sid = 0;
                    for (int j = 1; j < 391 && !sid; j++)
                        if (ENC[0][code] && CFFSTR[j] == ENC[0][code]) sid = j;
                    g[k] = cff_of_sid(f, sid);
                }
                for (int k = 0; k < 2; k++) {
                    u32 a, z;
                    c->n = 0, c->hints = 0, c->x = k ? at[0] : 0, c->y = k ? at[1] : 0, c->end = false, c->wide = true;
                    if (c->open) zz(c->o), c->open = false;
                    float keep = c->wid;
                    c->wide = false;
                    if (g[k] > 0 && cff_item(f, &f->chars, g[k], &a, &z)) cff_run(c, a, z, deep + 8);
                    c->wid = keep;
                }
            }
            c->end = true;
            break;
        case 12: {
            int q = r8(f, p++);
            if (q == 35 && n >= 13) {
                cs_curve(c, s[0], s[1], s[2], s[3], s[4], s[5]), cs_curve(c, s[6], s[7], s[8], s[9], s[10], s[11]);
                c->n = 0;
            } else if (q == 34 && n >= 7) {
                cs_curve(c, s[0], 0, s[1], s[2], s[3], 0), cs_curve(c, s[4], 0, s[5], -s[2], s[6], 0);
                c->n = 0;
            } else if (q == 36 && n >= 9) {
                cs_curve(c, s[0], s[1], s[2], s[3], s[4], 0),
                    cs_curve(c, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
                c->n = 0;
            } else if (q == 37 && n >= 11) {
                float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
                bool h = fabsf(dx) > fabsf(dy);
                cs_curve(c, s[0], s[1], s[2], s[3], s[4], s[5]);
                cs_curve(c, s[6], s[7], s[8], s[9], h ? s[10] : -dx, h ? -dy : s[10]);
                c->n = 0;
            } else if (n >= 1 && (q == 9 || q == 14 || q == 18 || q == 26 || q == 27)) {
                if (q == 9) s[n - 1] = fabsf(s[n - 1]);
                else if (q == 14) s[n - 1] = -s[n - 1];
                else if (q == 18) c->n--;
                else if (q == 26) s[n - 1] = sqrtf(MAX(s[n - 1], 0.f));
                else s[c->n++] = s[n - 1];
            } else if (n >= 2 && (q == 10 || q == 11 || q == 12 || q == 24 || q == 28)) {
                float a = s[n - 2], d = s[n - 1];
                c->n--;
                if (q == 10) s[n - 2] = a + d;
                else if (q == 11) s[n - 2] = a - d;
                else if (q == 12) s[n - 2] = d ? a / d : 0;
                else if (q == 24) s[n - 2] = a * d;
                else s[n - 2] = d, s[n - 1] = a, c->n++;
            } else c->n = 0;
            break;
        }
        default: c->n = 0;
        }
    }
}

static float cff_shape(const struct pfont *f, int g, struct ppath *o) {  // returns the width in its own units
    u32 a, z;
    if (!cff_item(f, &f->chars, g, &a, &z)) return 0;
    int fd = CLAMP(cff_fd(f, g), 0, f->npriv - 1);
    const struct cffpriv *p = &f->priv[fd];
    struct cs c = { .f = f, .o = o, .m = p->has ? p->m : f->m, .left = 100000, .pv = p, .wid = NAN };
    cff_run(&c, a, z, 0);
    if (c.open) zz(o);
    return isnan(c.wid) ? p->dw : p->nw + c.wid;
}

// ---- Type 1 ---------------------------------------------------------------------------------------------------------
static void t1_decrypt(u8 *p, size_t n, u16 r) {
    for (size_t i = 0; i < n; i++) {
        u8 c = p[i];
        p[i] = c ^ r >> 8;
        r = (u16)(((u32)c + r) * 52845u + 22719);
    }
}

static const char *t1_find(const u8 *b, size_t n, const char *w) { return memmem(b, n, w, strlen(w)); }

static bool t1_open(struct pfont *f) {
    if (!f->own) {  // it is changed in memory
        u8 *t = malloc(f->len + 1);
        if (!t) return false;
        memcpy(t, f->data, f->len);
        f->data = t, f->own = true;
    }
    u8 *b = (u8 *)f->data;
    size_t n = f->len;
    if (n > 6 && b[0] == 0x80) {  // in pieces with a head each
        size_t o = 0, p = 0;
        while (p + 6 <= n && b[p] == 0x80 && b[p + 1] != 3) {
            size_t l = b[p + 2] | b[p + 3] << 8 | b[p + 4] << 16 | (size_t)b[p + 5] << 24;
            l = MIN(l, n - p - 6);
            memmove(b + o, b + p + 6, l);
            o += l, p += l + 6;
        }
        n = f->len = o;
    }
    const char *ex = t1_find(b, n, "eexec");
    if (!ex) return false;
    size_t clear = (const u8 *)ex - b, p = clear + 5;
    while (p < n && (b[p] == ' ' || b[p] == '\n' || b[p] == '\r' || b[p] == '\t')) p++;
    bool hex = n - p > 8;
    for (int i = 0; i < 4 && hex; i++) hex = isxdigit(b[p + i]);
    size_t pn = n - p;
    if (hex) {
        size_t o = p;
        int hi = -1;
        for (size_t i = p; i < n; i++) {
            int c = b[i], v = isdigit(c) ? c - '0' : isxdigit(c) ? (c | 32) - 'a' + 10 : -1;
            if (v < 0) continue;
            if (hi < 0) hi = v;
            else b[o++] = hi << 4 | v, hi = -1;
        }
        pn = o - p;
    }
    t1_decrypt(b + p, pn, 55665);
    // the clear part
    static const float UNIT[6] = { .001f, 0, 0, .001f, 0, 0 };
    memcpy(f->m, UNIT, sizeof(UNIT));
    const char *m = t1_find(b, clear, "/FontMatrix");
    if (m) {
        const char *q = memchr(m, '[', b + clear - (const u8 *)m);
        float v[6];
        char t[200];
        if (q) {
            snprintf(t, sizeof(t), "%.*s", (int)MIN(190, (const char *)b + clear - q - 1), q + 1);
            if (sscanf(t, "%f %f %f %f %f %f", v, v + 1, v + 2, v + 3, v + 4, v + 5) == 6 && v[0])
                memcpy(f->m, v, sizeof(v));
        }
    }
    // the secret part: Subrs and CharStrings
    size_t e = p + pn, q = p;
    int iv = 4, room = 0;
    const char *l = t1_find(b + p, pn, "/lenIV");
    if (l) iv = CLAMP(atoi(l + 6), -1, 16);
    const char *cs = t1_find(b + p, pn, "/CharStrings");
    const char *sb = t1_find(b + p, pn, "/Subrs");
    if (!cs) return false;
    if (sb) {
        f->nsubr = CLAMP(atoi(sb + 6), 0, 60000);
        f->subr = calloc(f->nsubr + 1, sizeof(*f->subr));
        if (!f->subr) abort();
        q = (const u8 *)sb - b + 6;
        for (int k = 0; k < f->nsubr; k++) {
            const char *u = memmem(b + q, e - q, "dup", 3);
            if (!u || (sb < cs && u > cs)) break;
            char *w;
            long i = strtol(u + 3, &w, 10), len = strtol(w, &w, 10);
            while (w < (char *)b + e && *w == ' ') w++;
            while (w < (char *)b + e && *w != ' ') w++;  // RD or -|
            size_t at = w + 1 - (char *)b;
            if (len < 0 || at + len > e) break;
            if (i >= 0 && i < f->nsubr && len <= 65535 && !f->subr[i].at) {
                if (iv >= 0) t1_decrypt(b + at, len, 4330);
                int skip = MAX(iv, 0);
                f->subr[i].at = at + MIN(skip, len), f->subr[i].n = MAX(len - skip, 0);
            }
            q = at + len;
        }
    }
    q = (const u8 *)cs - b + 12;
    while (q < e) {
        while (q < e && b[q] != '/') {
            if (b[q] == 'e' && q + 3 < e && !memcmp(b + q, "end", 3) && f->ncs) goto done;
            q++;
        }
        size_t nm = ++q;
        while (q < e && !isspace(b[q])) q++;
        size_t nl = q - nm;
        if (q >= e || nl > 200) break;
        char *w;
        long len = strtol((char *)b + q, &w, 10);
        if (w == (char *)b + q) continue;
        while (w < (char *)b + e && *w == ' ') w++;
        while (w < (char *)b + e && *w != ' ') w++;
        size_t at = w + 1 - (char *)b;
        if (len < 0 || at + len > e || len > 65535) break;
        if (f->ncs == room) {
            room = room ? room * 2 : 64;
            f->cs = realloc(f->cs, room * sizeof(*f->cs));
            if (!f->cs) abort();
        }
        if (iv >= 0) t1_decrypt(b + at, len, 4330);
        int skip = MIN(MAX(iv, 0), len);
        f->cs[f->ncs++] = (struct t1cs){ nm, at + skip, len - skip, nl };
        q = at + len;
    }
done:
    f->nglyph = f->ncs;
    return f->ncs > 0;
}

static int t1_by_name(const struct pfont *f, const char *s) {
    int n = strlen(s);
    for (int i = 0; i < f->ncs; i++)
        if (f->cs[i].nn == n && !memcmp(f->data + f->cs[i].name, s, n)) return i;
    return -1;
}

static void t1_run(struct cs *c, u32 p, u32 e, int deep) {
    const struct pfont *f = c->f;
    while (p < e && !c->end) {
        if (--c->left < 0) {
            c->end = true;
            return;
        }
        int b = r8(f, p++), n = c->n;
        float *s = c->st;
        if (b >= 32) {
            float v;
            if (b <= 246) v = b - 139;
            else if (b <= 250) v = (b - 247) * 256 + (int)r8(f, p++) + 108;
            else if (b <= 254) v = -(b - 251) * 256 - (int)r8(f, p++) - 108;
            else v = (i32)r32(f, p), p += 4;
            if (n < 100) s[c->n++] = v;
            continue;
        }
        switch (b) {
        case 13:
            if (n >= 2) c->lsb = s[0], c->wid = s[1], c->x += s[0];
            c->n = 0;
            break;
        case 21:
            if (n >= 2) cs_move(c, s[n - 2], s[n - 1]);
            c->n = 0;
            break;
        case 22:
            if (n >= 1) cs_move(c, s[n - 1], 0);
            c->n = 0;
            break;
        case 4:
            if (n >= 1) cs_move(c, 0, s[n - 1]);
            c->n = 0;
            break;
        case 5:
            if (n >= 2) cs_line(c, s[0], s[1]);
            c->n = 0;
            break;
        case 6:
            if (n >= 1) cs_line(c, s[0], 0);
            c->n = 0;
            break;
        case 7:
            if (n >= 1) cs_line(c, 0, s[0]);
            c->n = 0;
            break;
        case 8:
            if (n >= 6) cs_curve(c, s[0], s[1], s[2], s[3], s[4], s[5]);
            c->n = 0;
            break;
        case 30:
            if (n >= 4) cs_curve(c, 0, s[0], s[1], s[2], s[3], 0);
            c->n = 0;
            break;
        case 31:
            if (n >= 4) cs_curve(c, s[0], 0, s[1], s[2], 0, s[3]);
            c->n = 0;
            break;
        case 9:
            if (c->open) zz(c->o);
            c->open = false;
            c->n = 0;
            break;
        case 10: {
            if (n < 1 || deep > 12) return;
            int k = (int)s[--c->n];
            if (k >= 0 && k < f->nsubr && f->subr[k].at)
                t1_run(c, f->subr[k].at, f->subr[k].at + f->subr[k].n, deep + 1);
            break;
        }
        case 11: return;
        case 14: c->end = true; break;
        case 12: {
            int q = r8(f, p++);
            if (q == 7) {
                if (n >= 4) c->lsb = s[0], c->x += s[0], c->y += s[1], c->wid = s[2];
                c->n = 0;
            } else if (q == 12) {
                if (n >= 2) s[n - 2] = s[n - 1] ? s[n - 2] / s[n - 1] : 0, c->n--;
            } else if (q == 16) {  // callothersubr
                if (n < 2) return;
                int k = (int)s[n - 1], a = CLAMP((int)s[n - 2], 0, n - 2);
                c->n = n - 2 - a;
                c->nps = 0;
                if (k == 1) c->flex = true, c->nfx = 0;
                else if (k == 0 && c->flex) {
                    c->flex = false;
                    if (c->nfx == 14) {
                        float *v = c->fx, x0 = v[0], y0 = v[1];
                        (void)x0, (void)y0;
                        float t[6];
                        if (!c->open) {
                            float r[2];
                            cs_pt(c, v[0], v[1], r), mv(c->o, r[0], r[1]), c->open = true;
                        }
                        cs_pt(c, v[2], v[3], t), cs_pt(c, v[4], v[5], t + 2), cs_pt(c, v[6], v[7], t + 4);
                        cu(c->o, t[0], t[1], t[2], t[3], t[4], t[5]);
                        cs_pt(c, v[8], v[9], t), cs_pt(c, v[10], v[11], t + 2), cs_pt(c, v[12], v[13], t + 4);
                        cu(c->o, t[0], t[1], t[2], t[3], t[4], t[5]);
                        c->x = v[12], c->y = v[13];
                    }
                    c->ps[c->nps++] = c->y, c->ps[c->nps++] = c->x;
                } else if (k == 3) c->ps[c->nps++] = 3;
                else if (k != 2)
                    for (int i = 0; i < a && c->nps < 24; i++) c->ps[c->nps++] = s[n - 3 - i];
            } else if (q == 17) {
                if (n < 100) s[c->n++] = c->nps ? c->ps[--c->nps] : 0;
            } else if (q == 33) {
                if (n >= 2) c->x = s[0], c->y = s[1];
                c->n = 0;
            } else if (q == 6 && n >= 5 && deep < 8) {  // seac: a letter and its accent
                float asb = s[0], ax = s[1], ay = s[2], keep = c->wid, lsb = c->lsb;
                int code[2] = { (int)CLAMP(s[3], 0, 255), (int)CLAMP(s[4], 0, 255) };
                for (int k = 0; k < 2; k++) {
                    int g = ENC[0][code[k]] ? t1_by_name(f, GN + GO[ENC[0][code[k]] - 1]) : -1;
                    if (c->open) zz(c->o), c->open = false;
                    c->n = 0, c->end = false;
                    c->x = k ? lsb - asb + ax : 0, c->y = k ? ay : 0;
                    if (g >= 0) t1_run(c, f->cs[g].at, f->cs[g].at + f->cs[g].n, deep + 8);
                }
                c->wid = keep, c->end = true;
            } else c->n = 0;
            break;
        }
        default: c->n = 0;
        }
    }
}

static float t1_shape(const struct pfont *f, int g, struct ppath *o) {
    if (g < 0 || g >= f->ncs) return 0;
    struct cs c = { .f = f, .o = o, .m = f->m, .left = 100000 };
    t1_run(&c, f->cs[g].at, f->cs[g].at + f->cs[g].n, 0);
    if (c.open) zz(o);
    return c.wid;
}

// ---- tables from codes to CIDs or characters ------------------------------------------------------------------------
struct crange {
    u32 lo, hi, to;  // to: the first one; with TEXT: a place in the pool
};
enum { TEXT = 0x80000000 };

struct cmap {
    struct {
        u8 n;
        u32 lo, hi;
    } sp[40];
    int nsp, n, c, np, cp;
    struct crange *r;
    u16 *pool;                  // length, characters
    bool ident, vertical, uni;  // uni: the codes are characters already
};

static void cm_free(struct cmap *m) {
    if (m) free(m->r), free(m->pool), free(m);
}

static void cm_add(struct cmap *m, u32 lo, u32 hi, u32 to) {
    if (m->n > 2000000) return;
    if (m->n == m->c) {
        m->c = m->c ? m->c * 2 : 64;
        m->r = realloc(m->r, m->c * sizeof(*m->r));
        if (!m->r) abort();
    }
    m->r[m->n++] = (struct crange){ lo, hi, to };
}

static u32 code_of(const struct obj *o) {
    u32 v = 0;
    if (o->t == O_NUM) return (u32)CLAMP(o->v, 0, 4e9);
    if (o->t == O_STR)
        for (int i = 0; i < o->n && i < 4; i++) v = v << 8 | (u8)o->s[i];
    return v;
}

static u32 chars_of(struct cmap *m, const struct obj *o, int plus) {  // UTF-16 -> a character or a place in the pool
    if (o->t == O_NAME) return pf_name_unicode(o->s, NULL, NULL);
    if (o->t != O_STR) return 0;
    const u8 *s = (const u8 *)o->s;
    u32 u[8];
    int n = 0;
    if (o->n == 1) u[n++] = s[0];
    for (int i = 0; i + 1 < o->n && n < 8; i += 2) {
        u32 c = s[i] << 8 | s[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < o->n)
            c = 0x10000 + ((c & 0x3FF) << 10) + ((s[i + 2] << 8 | s[i + 3]) & 0x3FF), i += 2;
        u[n++] = c;
    }
    if (!n) return 0;
    u[n - 1] += plus;
    if (n == 1) return u[0];
    if (m->np + n * 2 + 1 > m->cp) {
        m->cp = m->cp ? m->cp * 2 : 256;
        m->pool = realloc(m->pool, m->cp * sizeof(u16));
        if (!m->pool) abort();
    }
    u32 at = m->np;
    m->pool[m->np++] = n;
    for (int i = 0; i < n; i++) m->pool[m->np++] = u[i] < 65536 ? u[i] : 0xFFFD;
    return TEXT | at;
}

static int by_lo(const void *a, const void *b) {
    const struct crange *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo;
}

static bool cm_named(struct cmap *m, const char *name) {
    int n = strlen(name);
    m->vertical = n > 2 && !strcmp(name + n - 2, "-V");
    if (!strncmp(name, "Identity", 8)) return m->ident = true;
    m->uni = strstr(name, "UCS2") || strstr(name, "UTF16");
    char p[PATH_MAX];  // the tables for Chinese, Japanese and Korean lie in the extra pack
    const char *dir = getenv("AURA_EXTRA");
    snprintf(p, sizeof(p), "%s/cmaps/%s", dir ? dir : "/packs/extra", name);
    size_t len;
    u8 *b = strchr(name, '/') ? NULL : (u8 *)read_file(p, &len);
    if (b && len > 8 && !memcmp(b, "CMP1", 4)) {  // spaces: n lo hi; ranges: lo hi cid
        u32 *w = (u32 *)(void *)b, ns = w[1] & 255, nr = w[1] >> 8;
        if (len >= 8 + 12 * (size_t)ns + 12 * (size_t)nr && ns <= 40) {
            for (u32 i = 0; i < ns; i++)
                m->sp[m->nsp].n = w[2 + 3 * i], m->sp[m->nsp].lo = w[3 + 3 * i], m->sp[m->nsp++].hi = w[4 + 3 * i];
            for (u32 i = 0; i < nr; i++) cm_add(m, w[2 + 3 * (ns + i)], w[3 + 3 * (ns + i)], w[4 + 3 * (ns + i)]);
        }
    }
    free(b);
    if (!m->nsp) m->sp[0].n = 2, m->sp[0].hi = 0xFFFF, m->nsp = 1;
    return m->n > 0;
}

static void cm_parse(struct pdfin *d, struct cmap *m, const struct obj *o, bool text, int deep) {
    if (o->t == O_NAME) {
        cm_named(m, o->s);
        return;
    }
    struct flow *f = pd_flow(d, o, NULL, NULL);
    if (!f) return;
    const struct obj *use = pd_get(d, o, "UseCMap");
    if (use->t != O_NULL && deep < 5) cm_parse(d, m, use, text, deep + 1);
    if (pd_int(pd_get(d, o, "WMode"), 0) == 1) m->vertical = true;
    struct lex l;
    struct mem mm = { 0 };
    struct obj was = pd_nil;
    char name[64] = "";
    lex_flow(&l, d, &mm, f);
    for (;;) {
        struct obj t = lex_next(&l);
        if (t.t == O_KEY) {
            if (t.n < 0) break;
            const char *k = l.key;
            int mode = !strncmp(k, "begincodespace", 14) ? 1
                : !strncmp(k, "begincidrange", 13)       ? 2
                : !strncmp(k, "begincidchar", 12)        ? 3
                : !strncmp(k, "beginbfrange", 12)        ? 4
                : !strncmp(k, "beginbfchar", 11)         ? 5
                                                         : 0;
            if (!strcmp(k, "usecmap") && *name && deep < 5) {
                struct obj n = { O_NAME, strlen(name), { .s = name } };
                cm_parse(d, m, &n, text, deep + 1);
            }
            while (mode) {
                struct obj a = lex_next(&l);
                if (a.t == O_KEY) break;
                struct obj b = lex_next(&l);
                if (b.t == O_KEY) break;
                if (mode == 1) {
                    if (m->nsp < (int)LEN(m->sp) && a.t == O_STR && a.n >= 1 && a.n <= 4)
                        m->sp[m->nsp].n = a.n, m->sp[m->nsp].lo = code_of(&a), m->sp[m->nsp++].hi = code_of(&b);
                } else if (mode == 3) cm_add(m, code_of(&a), code_of(&a), code_of(&b));
                else if (mode == 5) cm_add(m, code_of(&a), code_of(&a), chars_of(m, &b, 0));
                else {
                    struct obj c = lex_next(&l);
                    u32 lo = code_of(&a), hi = code_of(&b);
                    if (c.t == O_KEY) break;
                    if (hi < lo || hi - lo > 0xFFFFFF) continue;
                    if (mode == 2) cm_add(m, lo, hi, code_of(&c));
                    else if (c.t == O_ARR)
                        for (int i = 0; i < c.n && lo + i <= hi; i++)
                            cm_add(m, lo + i, lo + i, chars_of(m, &c.a[i], 0));
                    else {
                        u32 to = chars_of(m, &c, 0);
                        if (!(to & TEXT)) cm_add(m, lo, hi, to);
                        else
                            for (u32 i = 0; i <= hi - lo && i < 256; i++)
                                cm_add(m, lo + i, lo + i, i ? chars_of(m, &c, i) : to);
                    }
                }
                mem_reset(&mm);
            }
        } else if (t.t == O_NAME) snprintf(name, sizeof(name), "%s", t.s);
        else if (t.t == O_NUM && was.t == O_NAME && !strcmp(name, "WMode")) m->vertical = t.v == 1;
        was = t;
        if (t.t != O_NAME) mem_reset(&mm);
    }
    lex_done(&l), mem_free(&mm), flow_close(f);
    if (m->n) qsort(m->r, m->n, sizeof(*m->r), by_lo);
}

static bool cm_find(const struct cmap *m, u32 c, u32 *to) {
    int a = 0, z = m->n - 1;
    while (a <= z) {
        int k = (a + z) / 2;
        if (c < m->r[k].lo) z = k - 1;
        else if (c > m->r[k].hi) a = k + 1;
        else return *to = m->r[k].to & TEXT ? m->r[k].to : m->r[k].to + c - m->r[k].lo, true;
    }
    return false;
}

int pf_next(const struct pfont *f, const u8 *s, int n, u32 *code, u32 *cid) {
    if (n < 1) return 0;
    if (!f->cid) return *code = *cid = s[0], 1;
    const struct cmap *m = f->enc;
    if (!m || m->ident || !m->nsp) {
        *code = *cid = n > 1 ? s[0] << 8 | s[1] : s[0];
        return MIN(n, 2);
    }
    u32 c = 0;
    int least = 4;
    for (int k = 1; k <= 4 && k <= n; k++) {
        c = c << 8 | s[k - 1];
        for (int i = 0; i < m->nsp; i++) {
            if (m->sp[i].n < least) least = m->sp[i].n;
            if (m->sp[i].n != k) continue;
            bool in = true;
            for (int b = 0; b < k; b++) {
                u8 v = c >> 8 * b, lo = m->sp[i].lo >> 8 * b, hi = m->sp[i].hi >> 8 * b;
                in &= v >= lo && v <= hi;
            }
            if (!in) continue;
            *code = c;
            if (!cm_find(m, c, cid)) *cid = 0;
            return k;
        }
    }
    *code = *cid = 0;
    return MIN(MAX(least, 1), n);
}

// ---- our own fonts --------------------------------------------------------------------------------------------------
const u8 *pf_own(
    bool serif, bool mono, bool bold, bool italic, size_t *n) {  // as wide as Times New Roman, Courier New and Arial
    return font_data((mono ? F_COURIER : serif ? F_TIMES : F_ARIAL) + (bold | italic << 1), n);
}

static const struct pfont *other_font(u32 c, int *g) {  // one of our fonts that has this character
    static struct pfont f[4];
    static bool tried;
    if (!tried) {
        static const int WHAT[] = { F_MONO, F_REG, F_SERIF, F_OTHER };
        tried = true;
        for (int i = 0; i < 4; i++) {
            f[i].data = font_data(WHAT[i], &f[i].len);
            if (f[i].data && tt_open(&f[i])) f[i].kind = FK_TT;
        }
    }
    for (int i = 0; i < 4; i++)
        if (f[i].kind && (*g = tt_char(&f[i], f[i].cm31 ? f[i].cm31 : f[i].cmu, c))) return &f[i];
    return NULL;
}

static bool has_word(const char *s, const char *list) {  // one of the words is part of s, small letters
    char low[64];
    int i = 0;
    for (; s[i] && i < 63; i++) low[i] = tolower((u8)s[i]);
    low[i] = 0;
    for (const char *p = list; *p;) {
        char w[24];
        int n = strcspn(p, " ");
        snprintf(w, sizeof(w), "%.*s", n, p);
        if (strstr(low, w)) return true;
        p += n + (p[n] == ' ');
    }
    return false;
}

static void look_of(struct pfont *f, const char *name, int flags, double weight) {
    const char *plus = strchr(name, '+');
    if (plus && plus - name == 6) name = plus + 1;
    snprintf(f->name, sizeof(f->name), "%s", name);
    f->signs = sign_font(name);
    f->mono = flags & 1 ||
        has_word(name,
            "courier mono consol typewriter lucidacons fixed menlo cmtt sftt lmmono nimbusmon inconsolata monaco");
    bool sans = has_word(name,
        "arial helvet sans calibri verdana tahoma segoe roboto univers gothic futura frutiger myriad trebuchet gill");
    f->serif = !f->mono && !sans &&
        ((flags & 2) ||
            has_word(name,
                "times roman serif georgia garamond cambria palatino book century minion bodoni cmr caslon nimbusrom cmb cmti cmsl cmcsc cmmi sfrm sfti sfbx sfsl lmr charter utopia pagella pallad termes bonum schola libertin stix baskerv didot"));
    f->bold = flags & 1 << 18 || weight >= 600 || has_word(name, "bold black heavy demi cmbx cmssbx sfbx") ||
        (has_word(name, "medi") && !has_word(name, "medium"));
    f->italic = flags & 64 || has_word(name, "italic oblique slant ital cmti cmsl cmmi sfti sfsl lmri");
}

static bool use_own(struct pfont *f) {
    if (f->own) free((void *)f->data);
    f->own = false, f->sub = true, f->kind = FK_NONE;
    f->data = pf_own(f->serif, f->mono, f->bold, f->italic, &f->len);
    if (f->data && tt_open(f)) f->kind = FK_TT;
    return f->kind;
}

// ---- opening a font -------------------------------------------------------------------------------------------------
static bool program(struct pdfin *d, struct pfont *f, const struct obj *desc) {
    static const char *const K[] = { "FontFile2", "FontFile3", "FontFile" };
    for (int i = 0; i < 3; i++) {
        const struct obj *o = pd_get(d, desc, K[i]);
        if (o->t != O_STREAM) continue;
        size_t n;
        u8 *b = pd_bytes(d, o, &n, 48 << 20);
        if (!b) continue;
        f->data = b, f->len = n, f->own = true;
        u32 h = r32(f, 0);
        bool ok = false;
        if (h == 0x4F54544F ||
            (r8(f, 0) == 1 && !r8(f, 1) && r8(f, 2) >= 4 && r8(f, 3) >= 1 && r8(f, 3) <= 4 && h != 0x00010000)) {
            if ((ok = cff_open(f))) f->kind = FK_CFF;
        } else if (h == 0x00010000 || h == 0x74727565 || h == 0x74746366 || h == 0x00020000) {
            if ((ok = tt_open(f))) f->kind = FK_TT;
        } else if (n > 2 && (b[0] == 0x80 || !memcmp(b, "%!", 2) || t1_find(b, MIN(n, (size_t)4096), "/FontType"))) {
            if ((ok = t1_open(f))) f->kind = FK_T1;
        } else if (i == 0) {
            if ((ok = tt_open(f))) f->kind = FK_TT;
        } else if (i == 1) {
            if ((ok = cff_open(f))) f->kind = FK_CFF;
        } else if ((ok = t1_open(f))) f->kind = FK_T1;
        if (ok) return true;
        if (f->own) free((void *)f->data);
        free(f->priv), free(f->cs), free(f->subr);
        f->priv = NULL, f->cs = NULL, f->subr = NULL, f->npriv = f->ncs = f->nsubr = 0;
        f->data = NULL, f->own = false, f->len = 0;
    }
    return false;
}

static void set_name(struct pfont *f, int code, const char *s) {
    if (code < 0 || code > 255) return;
    int k = name_find(s, strlen(s));
    f->nm[code] = k >= 0 ? k + 1 : 0;
    if (f->xname) free(f->xname[code]), f->xname[code] = NULL;
    if (k < 0) {
        if (!f->xname) f->xname = calloc(256, sizeof(char *));
        if (!f->xname) abort();
        f->xname[code] = strdup(s);
    }
}

static int by_name(const struct pfont *f, const char *s) {
    return f->kind == FK_CFF ? cff_by_name(f, s) : t1_by_name(f, s);
}

static int by_any_name(const struct pfont *f, const char *s) {
    static const char *const SAME[][2] = { { "nbspace", "space" }, { "hyphen", "minus" }, { "sfthyphen", "hyphen" },
        { "Delta", "increment" }, { "Omega", "Ohm" }, { "mu", "mu1" }, { "mu", "micro" }, { "fi", "f_i" },
        { "fl", "f_l" }, { "Euro", "euro" }, { "periodcentered", "middot" }, { "macron", "overscore" },
        { "quotesingle", "quoteright" }, { "bar", "brokenbar" }, { "Tcommaaccent", "Tcedilla" },
        { "tcommaaccent", "tcedilla" } };
    int g = by_name(f, s);
    for (int i = 0; g < 0 && i < (int)LEN(SAME); i++)
        for (int k = 0; k < 2 && g < 0; k++)
            if (!strcmp(s, SAME[i][k])) g = by_name(f, SAME[i][!k]);
    if (g < 0 && *s) {  // the same character under another name
        u32 u = pf_name_unicode(s, NULL, NULL);
        char b[16];
        if (u) snprintf(b, sizeof(b), "uni%04X", u), g = by_name(f, b);
    }
    return g;
}

static void simple(struct pdfin *d, struct pfont *f, const struct obj *o) {
    const struct obj *desc = pd_get(d, o, "FontDescriptor"), *enc = pd_get(d, o, "Encoding");
    int flags = pd_int(pd_get(d, desc, "Flags"), 0);
    char name[128];
    pd_str(pd_get(d, o, "BaseFont"), name, sizeof(name));
    look_of(f, name, flags, pd_num(pd_get(d, desc, "FontWeight"), 0));
    bool dings = f->dings = has_word(f->name, "dingbat"), sym = !strncmp(f->name, "Symbol", 6),
         embedded = program(d, f, desc);
    f->nm = calloc(256, sizeof(u16)), f->gid = calloc(256, sizeof(u16)), f->uni = calloc(256, sizeof(u32)),
    f->w = malloc(256 * sizeof(float));
    if (!f->nm || !f->gid || !f->uni || !f->w) abort();
    if (!embedded) use_own(f);
    f->symbolic = flags & 4 && !(flags & 32);
    // names of the codes
    const struct obj *base = enc->t == O_DICT ? pd_get(d, enc, "BaseEncoding") : enc,
                     *diff = pd_get(d, enc, "Differences");
    int e = pd_is(base, "WinAnsiEncoding") ? 1
        : pd_is(base, "MacRomanEncoding")  ? 2
        : pd_is(base, "StandardEncoding")  ? 0
                                           : -1;
    bool named = e >= 0, inside = false;
    if (!embedded && dings) e = 4;
    else if (!embedded && sym) e = 3;
    else if (e < 0 && !embedded) e = 0, named = true;
    else if (e < 0 && f->kind == FK_TT && !f->symbolic) e = 0;
    if (e >= 0) memcpy(f->nm, ENC[e], sizeof(ENC[e]));
    else if (f->kind == FK_CFF && f->encoding > 1) {  // the font has its own table
        size_t p = f->encoding;
        int kind = r8(f, p), n = r8(f, p + 1), g = 1;
        inside = true, p += 2;
        for (int i = 0; i < n; i++) {
            int c = r8(f, p++), left = kind & 127 ? r8(f, p++) : 0;
            for (; left >= 0 && c < 256; left--, c++, g++) {
                char b[104];
                if (g >= f->nglyph) break;
                f->gid[c] = g + 1;
                if (!f->cid_keyed) {
                    cff_name(f, cff_sid(f, g), b, sizeof(b));
                    if (*b) set_name(f, c, b);
                }
            }
        }
        if (kind & 128)
            for (int i = r8(f, p++); i > 0; i--, p += 3) {
                char b[104];
                cff_name(f, r16(f, p + 1), b, sizeof(b));
                if (*b) set_name(f, r8(f, p), b);
            }
    } else if (f->kind == FK_T1 && f->ncs) {
        const char *s = t1_find(f->data, f->cs[0].name, "/Encoding"), *z = (const char *)f->data + f->len;
        inside = true;
        if (s && (t1_find((const u8 *)s, MIN(z - s, 60), "StandardEncoding"))) memcpy(f->nm, ENC[0], sizeof(ENC[0]));
        else if (s) {
            const char *q = s, *stop = t1_find((const u8 *)s, z - s, "readonly"),
                       *def = t1_find((const u8 *)s, z - s, "\ndef");
            const char *cl = t1_find((const u8 *)s, z - s, "eexec");
            if (cl) z = cl;
            (void)stop, (void)def;
            while ((q = memmem(q, z - q, "dup", 3))) {
                char *w, b[104];
                long c = strtol(q + 3, &w, 10);
                q += 3;
                if (w == q || w - q > 12) continue;
                if (*w == '#') c = strtol(w + 1, &w, c == 8 ? 8 : 16);
                while (w < z && *w == ' ') w++;
                if (*w != '/') continue;
                int k = 0;
                for (w++; w < z && !isspace((u8)*w) && k < 100; w++) b[k++] = *w;
                b[k] = 0;
                set_name(f, c, b);
                q = w;
            }
        } else memcpy(f->nm, ENC[0], sizeof(ENC[0]));
    } else if (f->kind == FK_CFF) memcpy(f->nm, ENC[0], sizeof(ENC[0]));
    bool changed = false;
    if (diff->t == O_ARR)
        for (int i = 0, c = 0; i < diff->n; i++) {
            const struct obj *x = pd_at(d, diff, i);
            if (x->t == O_NUM) c = pd_int(x, 0);
            else if (x->t == O_NAME) {
                if (c >= 0 && c < 256) f->gid[c] = 0;
                set_name(f, c++, x->s), changed = true;
            }
        }
    // glyphs
    u32 cm = f->cm31 ? f->cm31 : f->cmu;
    for (int c = 0; c < 256; c++) {
        const char *s = name_of(f, c);
        u32 u = *s ? name_means(f, s, NULL, NULL) : 0;
        int g = f->gid[c] ? f->gid[c] - 1 : -1;
        f->uni[c] = u;
        if (f->kind == FK_CFF || f->kind == FK_T1) {
            if (g < 0 && *s && strcmp(s, ".notdef")) g = by_any_name(f, s);
            if (g < 0 && f->kind == FK_CFF && f->cid_keyed) g = c < f->nglyph ? c : -1;
            f->gid[c] = g >= 0 ? g + 1 : 0;
            continue;
        }
        if (f->kind != FK_TT) continue;
        g = 0;
        if (f->sub) {
            if (u) g = tt_char(f, cm, u);
            f->gid[c] = g ? g + 1 : 0;
            continue;
        }
        bool names = (named || changed) && (!f->symbolic || (!f->cm30 && (named || changed)));
        if (names && *s) {
            if (cm && u) g = tt_char(f, cm, u);
            if (!g && f->cm10)
                for (int k = 0; k < 256 && !g; k++)
                    if (ENC[2][k] && f->nm[c] == ENC[2][k]) g = tt_char(f, f->cm10, k);
            if (!g && f->cm30) g = tt_char(f, f->cm30, 0xF000 + c);
            if (!g) g = tt_post(f, s);
            if (!g && u && u < 256 && f->cm30) g = tt_char(f, f->cm30, 0xF000 + u);
            if (!g) {  // g12, glyph12, cid12: programs that give letters numbers
                const char *q = s + strcspn(s, "0123456789");
                if (*q && q > s && q - s <= 5 && !u) g = atoi(q) < f->nglyph ? atoi(q) : 0;
            }
        }
        if (!g && f->cm30) {
            static const int HI[] = { 0xF000, 0, 0xF100, 0xF200 };
            for (int k = 0; k < 4 && !g; k++) g = tt_char(f, f->cm30, HI[k] + c);
        }
        if (!g && f->cm10) g = tt_char(f, f->cm10, c);
        if (!g && !names && cm) {
            g = tt_char(f, cm, c);
            if (!g && ENC[1][c]) g = tt_char(f, cm, GU[ENC[1][c] - 1]);
            if (!g) g = tt_char(f, cm, 0xF000 + c);
        }
        if (!g && !cm && !f->cm30 && !f->cm10) {
            g = f->nglyph > 100 ? usual_glyph(f->nm[c]) : 0;
            if (!g && c < f->nglyph && f->nglyph <= 256) g = c;
        }
        f->gid[c] = g ? g + 1 : 0;
        if (!u && c >= 32 && !names) f->uni[c] = ENC[1][c] ? GU[ENC[1][c] - 1] : 0;
    }
    (void)inside;
    // widths
    const struct obj *w = pd_get(d, o, "Widths");
    int first = pd_int(pd_get(d, o, "FirstChar"), 0);
    float miss = pd_num(pd_get(d, desc, "MissingWidth"), -1);
    int face = f->serif ? 2 + f->bold + 2 * f->italic : f->bold;
    for (int c = 0; c < 256; c++) {
        double v = w->t == O_ARR && c >= first && c - first < w->n ? pd_num(pd_at(d, w, c - first), -1) : miss;
        if (v < 0 && w->t != O_ARR) {
            if (dings) v = DINGW[c];
            else if (sym) v = SYMW[c];
            else if (f->mono) v = 600;
            else if (f->nm[c] && !embedded) {
                int a = 0, z = LEN(WG) - 1, k = f->nm[c] - 1;
                while (a <= z) {
                    int q = (a + z) / 2;
                    if (WG[q] == k) {
                        v = WV[face][q];
                        break;
                    }
                    if (WG[q] < k) a = q + 1;
                    else z = q - 1;
                }
            }
            if (v < 0 && f->gid[c]) {
                int g = f->gid[c] - 1;
                struct ppath p = { 0 };
                v = f->kind == FK_TT    ? tt_adv(f, g) * 1000
                    : f->kind == FK_CFF ? cff_shape(f, g, &p) * f->m[0] * 1000
                                        : t1_shape(f, g, &p) * f->m[0] * 1000;
                pp_free(&p);
            }
        }
        f->w[c] = v < 0 ? 0 : v / 1000;
    }
}

static void type3(struct pdfin *d, struct pfont *f, const struct obj *o) {
    const struct obj *cp = pd_get(d, o, "CharProcs"), *diff = pd_get(d, pd_get(d, o, "Encoding"), "Differences"),
                     *w = pd_get(d, o, "Widths");
    f->kind = FK_T3;
    f->proc = calloc(256, sizeof(int)), f->w = calloc(256, sizeof(float)), f->nm = calloc(256, sizeof(u16)),
    f->uni = calloc(256, sizeof(u32));
    if (!f->proc || !f->w || !f->nm || !f->uni) abort();
    float m[6];
    if (pd_floats(d, pd_get(d, o, "FontMatrix"), m, 6) < 6) m[0] = m[3] = .001f, m[1] = m[2] = m[4] = m[5] = 0;
    memcpy(f->m, m, sizeof(m));
    float b[4] = { 0 };
    pd_floats(d, pd_get(d, o, "FontBBox"), b, 4);
    f->box[0] = MIN(b[0], b[2]), f->box[1] = MIN(b[1], b[3]), f->box[2] = MAX(b[0], b[2]), f->box[3] = MAX(b[1], b[3]);
    int first = pd_int(pd_get(d, o, "FirstChar"), 0);
    if (diff->t == O_ARR)
        for (int i = 0, c = 0; i < diff->n; i++) {
            const struct obj *x = pd_at(d, diff, i);
            if (x->t == O_NUM) c = pd_int(x, 0);
            else if (x->t == O_NAME) {
                if (c >= 0 && c < 256) {
                    const struct obj *p = pd_raw(cp, x->s);
                    f->proc[c] = p->t == O_REF ? p->ref : 0;
                    f->uni[c] = name_means(f, x->s, NULL, NULL);
                }
                c++;
            }
        }
    for (int c = 0; c < 256; c++)
        if (w->t == O_ARR && c >= first && c - first < w->n) {
            float v = pd_num(pd_at(d, w, c - first), 0);
            f->w[c] = v * m[0], v = fabsf(v);
            f->box[0] = MIN(f->box[0], -v), f->box[1] = MIN(f->box[1], -v), f->box[2] = MAX(f->box[2], 2 * v),
            f->box[3] = MAX(f->box[3], 2 * v);
        }
}

static void wide_add(struct pfont *f, int lo, int hi, float w) {
    if (f->ncw && f->cw[f->ncw - 1].w == w && f->cw[f->ncw - 1].hi + 1 == lo) {
        f->cw[f->ncw - 1].hi = hi;
        return;
    }
    if (f->ncw % 64 == 0) {
        f->cw = realloc(f->cw, (f->ncw + 64) * sizeof(*f->cw));
        if (!f->cw) abort();
    }
    f->cw[f->ncw++] = (struct cwidth){ lo, hi, w };
}

static int by_cid(const void *a, const void *b) {
    return ((const struct cwidth *)a)->lo - ((const struct cwidth *)b)->lo;
}

static void composite(struct pdfin *d, struct pfont *f, const struct obj *o) {
    const struct obj *k = pd_at(d, pd_get(d, o, "DescendantFonts"), 0), *desc;
    if (k->t != O_DICT) k = pd_get(d, o, "DescendantFonts");
    desc = pd_get(d, k, "FontDescriptor");
    f->cid = true;
    char name[128];
    pd_str(pd_get(d, k, "BaseFont"), name, sizeof(name));
    look_of(f, name, pd_int(pd_get(d, desc, "Flags"), 0), pd_num(pd_get(d, desc, "FontWeight"), 0));
    f->enc = calloc(1, sizeof(*f->enc));
    if (!f->enc) abort();
    cm_parse(d, f->enc, pd_get(d, o, "Encoding"), false, 0);
    f->vertical = f->enc->vertical;
    if (!program(d, f, desc)) use_own(f);
    f->dw = pd_num(pd_get(d, k, "DW"), 1000) / 1000;
    f->dw2[0] = .88f, f->dw2[1] = -1;
    float v2[2];
    if (pd_floats(d, pd_get(d, k, "DW2"), v2, 2) == 2) f->dw2[0] = v2[0] / 1000, f->dw2[1] = v2[1] / 1000;
    const struct obj *w = pd_get(d, k, "W");
    if (w->t == O_ARR) {
        for (int i = 0; i + 1 < w->n;) {
            int c = CLAMP(pd_int(pd_at(d, w, i), 0), 0, 65535);
            const struct obj *x = pd_at(d, w, i + 1);
            if (x->t == O_ARR) {
                for (int j = 0; j < x->n && c + j < 65536; j++)
                    wide_add(f, c + j, c + j, pd_num(pd_at(d, x, j), 0) / 1000);
                i += 2;
            } else {
                if (i + 2 >= w->n) break;
                int e = CLAMP(pd_int(x, 0), 0, 65535);
                if (e >= c) wide_add(f, c, e, pd_num(pd_at(d, w, i + 2), 0) / 1000);
                i += 3;
            }
        }
        if (f->ncw) qsort(f->cw, f->ncw, sizeof(*f->cw), by_cid);
    }
    const struct obj *map = pd_get(d, k, "CIDToGIDMap");
    if (map->t == O_STREAM && !f->sub &&
        (f->kind == FK_TT || (f->kind == FK_CFF && pd_is(pd_get(d, k, "Subtype"), "CIDFontType2"))))
        f->c2g = pd_bytes(d, map, &f->c2gn, 131072);
}

struct pfont *pf_get(struct pdfin *d, const struct obj *raw) {
    int num = raw->t == O_REF ? raw->ref : 0;
    const struct obj *o = pd_real(d, raw);
    if (num <= 0) {  // written into the page: known by its text
        struct text t = { 0 };
        u32 h = 2166136261u;
        pd_spell(&t, o, NULL);
        for (size_t i = 0; i < t.n; i++) h = (h ^ (u8)t.s[i]) * 16777619u;
        free(t.s);
        num = -(int)(h % 0x7E000000) - 0x1000002;  // below those of pf_plain
    }
    for (struct pfont *f = d->fonts; f; f = f->next)
        if (f->num == num) return f->used = d->tick, f;
    struct pfont *f = calloc(1, sizeof(*f));
    if (!f) abort();
    f->num = num, f->used = d->tick, f->next = d->fonts;
    d->fonts = f;
    const char *kind = pd_name(pd_get(d, o, "Subtype"));
    if (!strcmp(kind, "Type3")) type3(d, f, o);
    else {
        if (!strcmp(kind, "Type0") || pd_get(d, o, "DescendantFonts")->t == O_ARR) composite(d, f, o);
        else simple(d, f, o);
    }
    const struct obj *tu = pd_get(d, o, "ToUnicode");
    if (tu->t == O_STREAM || (tu->t == O_NAME && f->cid)) {
        f->touni = calloc(1, sizeof(*f->touni));
        if (!f->touni) abort();
        cm_parse(d, f->touni, tu, true, 0);
    }
    f->bytes = (f->own ? f->len : 0) + f->c2gn + f->ncw * sizeof(*f->cw) +
        (f->touni ? f->touni->c * sizeof(struct crange) : 0) + (f->enc ? f->enc->c * sizeof(struct crange) : 0) + 4000;
    d->font_bytes += f->bytes;
    return f;
}

struct pfont *pf_plain(struct pdfin *d, const char *name) {
    u32 sum = 0;
    for (const char *p = name; *p; p++) sum = sum * 31 + (u8)*p;
    int h = -(int)(sum & 0xFFFFFF) - 1;
    for (struct pfont *f = d->fonts; f; f = f->next)
        if (f->num == h) return f->used = d->tick, f;
    struct obj a[4] = { { O_NAME, 8, { .s = "BaseFont" } }, { O_NAME, strlen(name), { .s = name } },
        { O_NAME, 8, { .s = "Encoding" } }, { O_NAME, 15, { .s = "WinAnsiEncoding" } } },
               o = { O_DICT, 2, { .a = a } };
    struct pfont *f = calloc(1, sizeof(*f));
    if (!f) abort();
    f->num = h, f->used = d->tick, f->next = d->fonts, d->fonts = f;
    simple(d, f, &o);
    return f;
}

static void slots_free(struct pfont *f) {
    if (f->slot)
        for (int i = 0; i < 128; i++) pp_free(&f->slot[i].p);
    free(f->slot);
    f->slot = NULL;
}

static void font_free(struct pfont *f) {
    slots_free(f);
    if (f->own) free((void *)f->data);
    if (f->xname)
        for (int i = 0; i < 256; i++) free(f->xname[i]);
    free(f->xname), free(f->priv), free(f->cs), free(f->subr), free(f->gid), free(f->nm), free(f->uni), free(f->w),
        free(f->cw), free(f->c2g), free(f->proc);
    cm_free(f->enc), cm_free(f->touni);
    free(f);
}

void pd_fonts_free(struct pdfin *d) {
    for (struct pfont *f = d->fonts, *n; f; f = n) n = f->next, font_free(f);
    d->fonts = NULL, d->font_bytes = 0;
}

void pf_forget(struct pdfin *d, int num) {  // it was changed; those in the page may name it
    for (struct pfont **p = &d->fonts; *p;) {
        struct pfont *f = *p;
        if (f->num == num || f->num < -0x1000001) *p = f->next, d->font_bytes -= f->bytes, font_free(f);
        else p = &f->next;
    }
}

void pf_trim(struct pdfin *d) {
    bool full = d->font_bytes > 500000;
    for (struct pfont **p = &d->fonts; *p;) {
        struct pfont *f = *p;
        if (full && f->used + 1 < d->tick) {
            *p = f->next;
            d->font_bytes -= f->bytes;
            font_free(f);
        } else p = &f->next;
    }
}

// ---- what a letter looks like and means -----------------------------------------------------------------------------
float pf_width(struct pfont *f, u32 code, u32 cid) {
    if (!f->cid) return f->w && code < 256 ? f->w[code] : 0;
    int a = 0, z = f->ncw - 1;
    while (a <= z) {
        int m = (a + z) / 2;
        if (cid < f->cw[m].lo) z = m - 1;
        else if (cid > f->cw[m].hi) a = m + 1;
        else return f->cw[m].w;
    }
    return f->dw;
}

int sign_font(const char *name) {
    const char *wing = strcasestr(name, "wingdings");
    if (wing)
        return wing[9] == '2' || (wing[9] && wing[10] == '2') ? 3
            : wing[9] == '3' || (wing[9] && wing[10] == '3')  ? 0
                                                              : 2;
    return strcasestr(name, "webdings") ? 4 : !strncmp(name, "Symbol", 6) && strncmp(name + 6, "a", 1);
}

u32 sign_of(int font, u32 c) {
    static const u16 WING[224] = {
        0,
        0x270F,
        0x2702,
        0x2701,
        0,
        0,
        0,
        0,
        0x260E,
        0x2706,
        0x2709,
        0x2709,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0x231B,
        0x2328,
        0,
        0,
        0,
        0,
        0,
        0,
        0x2707,
        0x270D,
        0x270D,
        0x270C,
        0,
        0,
        0,
        0x261C,
        0x261E,
        0x261D,
        0x261F,
        0x270B,
        0x263A,
        0,
        0x2639,
        0,
        0x2620,
        0x2690,
        0x2691,
        0x2708,
        0x263C,
        0,
        0x2744,
        0x271D,
        0x271E,
        0x2719,
        0x2720,
        0x2721,
        0x262A,
        0x262F,
        0x950,
        0x2638,
        0x2648,
        0x2649,
        0x264A,
        0x264B,
        0x264C,
        0x264D,
        0x264E,
        0x264F,
        0x2650,
        0x2651,
        0x2652,
        0x2653,
        0x26,
        0x26,
        0x25CF,
        0x274D,
        0x25A0,
        0x25A1,
        0x25A1,
        0x2751,
        0x2752,
        0x25C6,
        0x25C6,
        0x25C6,
        0x2756,
        0x25C6,
        0x2612,
        0,
        0x2318,
        0x2740,
        0x273F,
        0x275D,
        0x275E,
        0,
        0x24EA,
        0x2460,
        0x2461,
        0x2462,
        0x2463,
        0x2464,
        0x2465,
        0x2466,
        0x2467,
        0x2468,
        0x2469,
        0x24FF,
        0x2776,
        0x2777,
        0x2778,
        0x2779,
        0x277A,
        0x277B,
        0x277C,
        0x277D,
        0x277E,
        0x277F,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0xB7,
        0x2022,
        0x25AA,
        0x25CB,
        0x25CB,
        0x25CB,
        0x25C9,
        0x25CE,
        0x25CB,
        0x25AA,
        0x25A1,
        0,
        0x2726,
        0x2605,
        0x2736,
        0x2734,
        0x2739,
        0x2735,
        0,
        0x2316,
        0x27E1,
        0x2311,
        0,
        0x272A,
        0x2730,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0x232B,
        0x2326,
        0x25C4,
        0x27A2,
        0x25B2,
        0x25BC,
        0,
        0x27B2,
        0,
        0,
        0x2190,
        0x2192,
        0x2191,
        0x2193,
        0x2196,
        0x2197,
        0x2199,
        0x2198,
        0x2190,
        0x2794,
        0x2191,
        0x2193,
        0x2196,
        0x2197,
        0x2199,
        0x2198,
        0x21E6,
        0x21E8,
        0x21E7,
        0x21E9,
        0x21D4,
        0x21D5,
        0x2196,
        0x2197,
        0x2199,
        0x2198,
        0x25AD,
        0x25AB,
        0x2717,
        0x2713,
        0x2612,
        0x2611,
        0,
    };
    static const struct {
        u8 font, c;
        u16 u;
    } MORE[] = { { 3, 0x4F, 0x2717 }, { 3, 0x50, 0x2713 }, { 3, 0x51, 0x2612 }, { 3, 0x52, 0x2611 },
        { 3, 0x53, 0x2612 }, { 3, 0x54, 0x2612 }, { 3, 0x95, 0x25CF }, { 3, 0x96, 0x2022 }, { 3, 0x97, 0x25CF },
        { 3, 0x98, 0x25CF }, { 3, 0x9E, 0x25CE }, { 3, 0xA0, 0x25A0 }, { 3, 0xA2, 0x25A0 }, { 3, 0xA3, 0x25A1 },
        { 3, 0xAE, 0x25C6 }, { 3, 0xF5, 0x2217 }, { 4, 0x33, 0x25C4 }, { 4, 0x34, 0x25BA }, { 4, 0x35, 0x25B2 },
        { 4, 0x36, 0x25BC }, { 4, 0x3C, 0x25A0 }, { 4, 0x61, 0x2713 }, { 4, 0x63, 0x25A1 }, { 4, 0x67, 0x25A0 },
        { 4, 0x6E, 0x25CF }, { 4, 0x72, 0x2717 } };
    if (c < 0x20 || c > 0xFF) return 0;
    if (font == 1) return ENC[3][c] ? GU[ENC[3][c] - 1] : 0;
    if (font == 2) return WING[c - 0x20];
    for (int i = 0; i < LEN(MORE); i++)
        if (MORE[i].font == font && MORE[i].c == c) return MORE[i].u;
    return 0;
}

static int meaning(struct pfont *f, u32 code, u32 cid, u32 *out, bool *told) {
    u32 to = 0;
    if (f->touni && cm_find(f->touni, code, &to) && to) {
        *told = true;
        if (to & TEXT) {
            const u16 *p = f->touni->pool + (to & ~TEXT);
            int n = MIN(p[0], 8);
            for (int i = 0; i < n; i++) out[i] = p[i + 1];
            return n;
        }
        return out[0] = to, 1;
    }
    if (f->touni && f->touni->ident) return out[0] = code, 1;
    if (!f->cid) {
        if (code > 255) return 0;
        const char *s = f->kind == FK_T3 ? "" : name_of(f, code);
        int n = 0;
        if (*s) {
            u32 more[8];
            u32 u = name_means(f, s, more, &n);
            if (u) {
                out[0] = u;
                memcpy(out + 1, more, n * sizeof(u32));
                return n + 1;
            }
        }
        if (f->uni && f->uni[code]) return out[0] = f->uni[code], 1;
        return code >= 32 && code < 127 ? out[0] = code, 1 : 0;
    }
    if (f->enc && f->enc->uni) return out[0] = code, 1;
    if (f->kind == FK_TT && !f->sub && (f->cm31 || f->cmu)) {  // which character leads to this glyph?
        u32 g = f->c2g ? cid * 2 + 1 < f->c2gn ? f->c2g[cid * 2] << 8 | f->c2g[cid * 2 + 1] : 0 : cid;
        if (!f->uni) {
            f->uni = calloc(f->nglyph + 1, sizeof(u32));
            if (!f->uni) abort();
            for (u32 c = 0xFFFD; c >= 32; c--) {
                int k = tt_char(f, f->cm31 ? f->cm31 : f->cmu, c);
                if (k > 0 && k < f->nglyph) f->uni[k] = c;
            }
        }
        if (g && (int)g < f->nglyph && f->uni[g]) return out[0] = f->uni[g], 1;
    }
    if (f->sub && f->enc && f->enc->ident && (out[0] = usual_unicode(cid))) return 1;
    return 0;
}

int pf_unicode(struct pfont *f, u32 code, u32 cid, u32 *out) {  // up to 8 characters
    bool told = false;
    int n = meaning(f, code, cid, out, &told);
    if (!f->signs || n > 1) return n;
    u32 c = n ? out[0] : 0;
    bool own = c >= 0xF020 && c <= 0xF0FF;  // the place of a letter that only this font knows
    if (!own && c > 0xFF) return n;
    if (!own && !told && !f->cid) c = code;
    else if (!own && told && f->signs == 1 && c > 0x7F && c != code) return n;
    if ((c = sign_of(f->signs, c & 0xFF))) return out[0] = c, 1;
    return n;
}

const struct ppath *pf_outline(struct pfont *f, u32 code, u32 cid, float *stretch) {
    if (stretch) *stretch = 1;
    if (f->kind == FK_NONE || f->kind == FK_T3) return NULL;
    if (!f->slot) f->slot = calloc(128, sizeof(*f->slot));
    if (!f->slot) return NULL;
    u32 c = f->cid ? cid : code;
    if (f->cid && f->sub) c = code;
    struct gslot *s = &f->slot[(c ^ c >> 7) & 127];
    if (s->key != c + 1) {
        int g = -1;
        pp_reset(&s->p);
        s->key = c + 1, s->adv = 0;
        const struct pfont *from = f;
        if (!f->cid) g = code < 256 && f->gid[code] ? f->gid[code] - 1 : -1;
        else if (f->sub) {
            u32 u[8];
            g = pf_unicode(f, code, cid, u) ? tt_char(f, f->cm31 ? f->cm31 : f->cmu, u[0]) : 0;
            if (!g) g = -1;
        } else if (f->kind == FK_CFF && !f->c2g) g = f->cid_keyed ? cff_of_sid(f, cid) : (int)cid;
        else if (f->c2g) g = cid * 2 + 1 < f->c2gn ? f->c2g[cid * 2] << 8 | f->c2g[cid * 2 + 1] : 0;
        else if (f->enc && !f->enc->ident && f->enc->uni && !f->enc->n)
            g = tt_char(f, f->cm31 ? f->cm31 : f->cmu, code);
        else g = cid;
        if (g < 0 && f->sub) {  // our own font does not have it, another one may
            u32 u[8];
            if (pf_unicode(f, code, cid, u) && u[0] > 32) from = other_font(u[0], &g);
            if (!from) g = -1, from = f;
        }
        if (g < 0 && !f->sub && !f->cid && f->kind != FK_TT) g = -1;
        else if (g < 0 && !f->sub) g = 0;
        if (g >= 0) {
            int left = 100;
            if (from->kind == FK_TT) tt_shape(from, g, from->m, &s->p, 0, &left), s->adv = tt_adv(from, g);
            else if (from->kind == FK_CFF) s->adv = cff_shape(from, g, &s->p) * from->m[0];
            else s->adv = t1_shape(from, g, &s->p) * from->m[0];
        }
    }
    if (f->sub && stretch && s->adv > 0) {
        float w = pf_width(f, code, cid);
        if (w > 0 && fabsf(w - s->adv) > .01f) *stretch = clampf(w / s->adv, .4f, 1.3f);
    }
    return s->p.n ? &s->p : NULL;
}

int pf_code(struct pfont *f, u32 u, u8 *b) {
    u32 out[8];
    if (f->vertical || f->kind == FK_NONE) return 0;
    if (!f->cid) {
        for (int c = 0; c < 256; c++) {
            if (pf_unicode(f, c, c, out) != 1 || out[0] != u) continue;
            const struct ppath *p = f->kind == FK_T3 ? NULL : pf_outline(f, c, c, NULL);
            bool there = f->kind == FK_T3 ? f->proc && f->proc[c] : (p && p->n) || (u == ' ' && pf_width(f, c, c) > 0);
            if (there) return b[0] = c, 1;
        }
        return 0;
    }
    if (!f->enc || !f->enc->ident) return 0;  // two bytes, the number of the letter
    for (u32 c = 1; c < 65536; c++) {
        if (pf_unicode(f, c, c, out) != 1 || out[0] != u) continue;
        const struct ppath *p = pf_outline(f, c, c, NULL);
        if ((p && p->n) || (u == ' ' && pf_width(f, c, c) > 0)) return b[0] = c >> 8, b[1] = c, 2;
    }
    return 0;
}

int pf_glyph(struct pfont *f, u32 u) {
    u32 cm = f->cm31 ? f->cm31 : f->cmu;
    return f->kind == FK_TT && cm ? MAX(tt_char(f, cm, u), 0) : 0;
}
