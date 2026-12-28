// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures of fax machines (ITU T.4 and T.6), see pdfpaint.h: black and white, as the lengths of their runs or as the
// differences to the row above
#include "pdfpaint.h"

// the codes for runs, as text: length 0 .. 63, then 64, 128 .. 1728 and the common ones from 1792
static const char WHITE[] =
    "00110101 000111 0111 1000 1011 1100 1110 1111 10011 10100 00111 01000 001000 000011 110100 110101 101010 101011 0100111 "
    "0001100 0001000 0010111 0000011 0000100 0101000 0101011 0010011 0100100 0011000 00000010 00000011 00011010 00011011 00010010 00010011 00010100 "
    "00010101 00010110 00010111 00101000 00101001 00101010 00101011 00101100 00101101 00000100 00000101 00001010 00001011 01010010 01010011 01010100 "
    "01010101 00100100 00100101 01011000 01011001 01011010 01011011 01001010 01001011 00110010 00110011 00110100 "
    "11011 10010 010111 0110111 00110110 00110111 01100100 01100101 01101000 01100111 011001100 011001101 011010010 011010011 011010100 011010101 "
    "011010110 011010111 011011000 011011001 011011010 011011011 010011000 010011001 010011010 011000 010011011 ";
static const char BLACK[] =
    "0000110111 010 11 10 011 0011 0010 00011 000101 000100 0000100 0000101 0000111 00000100 00000111 000011000 0000010111 "
    "0000011000 0000001000 00001100111 00001101000 00001101100 00000110111 00000101000 00000010111 00000011000 000011001010 000011001011 000011001100 "
    "000011001101 000001101000 000001101001 000001101010 000001101011 000011010010 000011010011 000011010100 000011010101 000011010110 000011010111 "
    "000001101100 000001101101 000011011010 000011011011 000001010100 000001010101 000001010110 000001010111 000001100100 000001100101 000001010010 "
    "000001010011 000000100100 000000110111 000000111000 000000100111 000000101000 000001011000 000001011001 000000101011 000000101100 000001011010 "
    "000001100110 000001100111 "
    "0000001111 000011001000 000011001001 000001011011 000000110011 000000110100 000000110101 0000001101100 0000001101101 0000001001010 0000001001011 "
    "0000001001100 0000001001101 0000001110010 0000001110011 0000001110100 0000001110101 0000001110110 0000001110111 0000001010010 0000001010011 "
    "0000001010100 0000001010101 0000001011010 0000001011011 0000001100100 0000001100101 ";
static const char BOTH[] =
    "00000001000 00000001100 00000001101 000000010010 000000010011 000000010100 000000010101 000000010110 000000010111 000000011100 "
    "000000011101 000000011110 000000011111 ";

struct fax {
    struct source s;
    struct flow *f;
    const u8 *p, *e;  // bytes that wait
    size_t used;      // bytes that went into v
    u8 b[1024];
    int bits, pad;  // in v; how many of them are not in the file
    u64 v;
    bool dry;  // no more bytes
    int k, cols, rows, row;
    bool eol, align, eob, black1, two, over;
    int *ref, *cur;  // where the colour changes
    u16 *code[2];    // the next 13 bits -> length << 8 | which run + 1
};

static bool more(struct fax *f) {
    if (f->p < f->e) return true;
    int n = f->f && !f->dry ? f->f->read(f->f, f->b, sizeof(f->b)) : 0;
    f->p = f->b, f->e = f->b + MAX(n, 0), f->dry = n <= 0;
    return !f->dry;
}
static u32 look(struct fax *f, int n) {  // zeros behind the end
    while (f->bits < n) {
        if (more(f)) f->v = f->v << 8 | *f->p++, f->used++;
        else f->v <<= 8, f->pad += 8;
        f->bits += 8;
    }
    return f->v >> (f->bits - n) & ((1u << n) - 1);
}
static void eat(struct fax *f, int n) { f->bits -= MIN(n, f->bits); }
static bool ended(struct fax *f) {  // nothing but filling left
    look(f, 24);
    return f->pad && !(f->v & ((1ull << f->bits) - 1));
}
static void to_mark(struct fax *f, bool zeros) {  // skips zeros, or everything, up to the mark at the end of a row
    while ((zeros ? !look(f, 12) : look(f, 12) != 1) && !(f->pad && f->bits <= f->pad)) eat(f, 1);
}

static void codes(u16 *t, const char *s, int from) {
    for (int i = from; *s; i++) {
        int n = 0, v = 0;
        for (; *s != ' '; s++, n++) v = v << 1 | (*s - '0');
        s++;
        for (int k = 0; k < 1 << (13 - n); k++) t[v << (13 - n) | k] = n << 8 | (i + 1);
    }
}

static int run_of(struct fax *f, int color) {  // -1: no such code
    int all = 0;
    for (;;) {
        u16 c = f->code[color][look(f, 13)];
        if (!c) return -1;
        eat(f, c >> 8);
        int i = (c & 255) - 1;
        if (i < 64) return all + i;
        all += (i - 63) * 64;
        if (all > 1 << 20) return -1;
    }
}

static bool row_1d(struct fax *f, int *out, int *count) {
    int x = 0, n = 0, color = 0;
    while (x < f->cols) {
        int r = run_of(f, color);
        if (r < 0) {
            *count = n;
            return false;
        }
        x = MIN(x + r, f->cols), color = !color;
        if (n < f->cols + 2) out[n++] = x;
    }
    *count = n;
    return true;
}

static bool row_2d(struct fax *f, int *out, int *count) {
    const int *ref = f->ref;
    int a = -1, color = 0, n = 0, b = 0, cols = f->cols;
    bool ok = true;
    while (a < cols && n < cols + 2) {
        while (ref[b] <= a && ref[b] < cols) b += 2;
        u32 v = look(f, 7);
        int d;
        if (v & 64) d = 0, eat(f, 1);
        else if (v >> 4 == 3) d = 1, eat(f, 3);
        else if (v >> 4 == 2) d = -1, eat(f, 3);
        else if (v >> 4 == 1) {  // two runs
            eat(f, 3);
            int r = run_of(f, color), s = r < 0 ? -1 : run_of(f, !color);
            if (s < 0) {
                ok = false;
                break;
            }
            a = MIN(MAX(a, 0) + r, cols), out[n++] = a;
            a = MIN(a + s, cols), out[n++] = a;
            continue;
        } else if (v >> 3 == 1) {  // the run of the row above goes on
            eat(f, 4), a = ref[b + 1];
            if (ref[b] >= cols) a = cols;
            continue;
        } else if (v >> 1 == 3) d = 2, eat(f, 6);
        else if (v >> 1 == 2) d = -2, eat(f, 6);
        else if (v == 3) d = 3, eat(f, 7);
        else if (v == 2) d = -3, eat(f, 7);
        else {
            ok = false;
            break;
        }
        int x = CLAMP(ref[b] + d, MAX(a, 0), cols);
        out[n++] = a = x, color = !color;
        if (d >= 0) b++;
        else b = b ? b - 1 : b + 1;
        if (x >= cols) break;
    }
    *count = n;
    return ok;
}

static bool fax_row(struct source *s, u8 *out) {
    struct fax *f = (void *)s;
    if (f->over || (f->rows && f->row >= f->rows)) return false;
    if (!f->row) {  // zeros and a mark in front
        to_mark(f, true);
        if (look(f, 12) == 1 && look(f, 24) != 0x1001) eat(f, 12), f->eol = true;
        if (f->k > 0) f->two = !look(f, 1), eat(f, 1);
        else f->two = f->k < 0;
    }
    if (ended(f) || (f->eob && look(f, 24) == 0x1001)) return !(f->over = true);
    int n = 0;
    bool ok = f->two ? row_2d(f, f->cur, &n) : row_1d(f, f->cur, &n);
    if (!ok && (n & 1)) f->cur[n] = f->cur[n - 1], n++;  // damaged: the rest is white
    for (int i = n; i < n + 3; i++) f->cur[i] = f->cols;
    u8 white = f->black1 ? 0 : 1;  // 0 is black in PDF files
    memset(out, white, f->cols);
    for (int i = 0; i < n; i += 2)
        if (f->cur[i] < f->cols) memset(out + f->cur[i], !white, f->cur[i + 1] - f->cur[i]);
    int *t = f->ref;
    f->ref = f->cur, f->cur = t;
    f->row++;
    if (f->rows && f->row >= f->rows) return true;
    if (f->k < 0) {
        if (!ok) f->over = true;
        else if (f->align && !f->eol) eat(f, f->bits & 7);
        else if (!look(f, 11)) to_mark(f, true);
        if (look(f, 12) == 1 && look(f, 24) != 0x1001) eat(f, 12);
        return true;
    }
    bool mark = false;
    if (f->eol || !f->align) {
        to_mark(f, ok && !f->eol);
        if (look(f, 12) == 1) eat(f, 12), mark = true;
    }
    if (f->align && !mark) eat(f, f->bits & 7);
    if (f->k > 0) f->two = !look(f, 1), eat(f, 1);
    if (f->eob && mark && look(f, 12) == 1) f->over = true;  // several marks: the end
    return true;
}

static void fax_close(struct source *s) {
    struct fax *f = (void *)s;
    if (f->f) flow_close(f->f);
    free(f->ref), free(f->cur), free(f->code[0]), free(f->code[1]);
}

static struct fax *fax_new(int cols) {
    struct fax *f = calloc(1, sizeof(*f));
    if (!f) abort();
    f->s.row = fax_row, f->s.close = fax_close, f->cols = cols, f->s.w = cols, f->s.n = 1;
    f->ref = malloc((cols + 8) * sizeof(int)), f->cur = malloc((cols + 8) * sizeof(int));
    for (int i = 0; i < 2; i++) {
        f->code[i] = calloc(8192, sizeof(u16));
        if (!f->code[i]) abort();
        codes(f->code[i], i ? BLACK : WHITE, 0), codes(f->code[i], BOTH, 91);
    }
    if (!f->ref || !f->cur) abort();
    for (int i = 0; i < cols + 8; i++) f->ref[i] = cols;
    return f;
}

static bool yes(const struct obj *o, bool other) { return o->t == O_BOOL ? o->v : other; }

struct source *fax_open(struct pdfin *d, struct flow *q, const struct obj *p, int h) {
    int cols = pd_int(pd_get(d, p, "Columns"), 1728);
    if (cols < 1 || cols > 1 << 18) return flow_close(q), NULL;
    struct fax *f = fax_new(cols);
    f->f = q;
    f->k = pd_int(pd_get(d, p, "K"), 0);
    f->eol = yes(pd_get(d, p, "EndOfLine"), false), f->align = yes(pd_get(d, p, "EncodedByteAlign"), false);
    f->eob = yes(pd_get(d, p, "EndOfBlock"), true), f->black1 = yes(pd_get(d, p, "BlackIs1"), false);
    f->rows = f->eob ? 0 : pd_int(pd_get(d, p, "Rows"), 0);
    f->s.h = h;
    return &f->s;
}

// for JBIG2: rows of n bytes into out, one bit a pixel, 1 = black; returns how many bytes were used
size_t fax_bitmap(const u8 *p, size_t n, u8 *out, int w, int h, int stride) {
    struct fax *f = fax_new(w);
    u8 *row = malloc(w + 8);
    if (!row) abort();
    f->k = -1, f->eob = f->black1 = true, f->p = p, f->e = p + n;
    for (int y = 0; y < h && fax_row(&f->s, row); y++)
        for (int x = 0; x < w; x++)
            if (row[x]) out[(size_t)y * stride + (x >> 3)] |= 128 >> (x & 7);
    if (look(f, 24) == 0x1001) eat(f, 24);
    size_t used = f->used - MIN(f->used, (size_t)MAX(f->bits - f->pad, 0) / 8);
    free(row), fax_close(&f->s), free(f);
    return used;
}
