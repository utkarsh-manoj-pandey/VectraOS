// SPDX-License-Identifier: GPL-3.0-or-later
// Decodes the reports of keyboards, mice, touchpads and touch screens with the device's own report descriptor.
#include "hid.h"
#include "mm.h"

struct run {
    u32 usage;
    u16 n;
};

struct field {
    u8 id, size, kind, finger;  // finger: which one of the report, from 1 on
    bool var, rel;
    u16 off, count, run, nrun;
    s32 lmin, lmax;
};

#define MAXF    128
#define MAXR    512
#define FINGERS 10

struct hid {
    const struct hid_bus *bus;
    void *priv;
    int nf, nr, nrep, kinds;
    bool ids, keys;
    struct field f[MAXF];
    struct run r[MAXR];
    struct {
        u8 id;
        u32 down[24];
    } rep[16];
    // lights
    u8 led_id;
    u16 led_len, led_off[3];
    // settings of touchpads and touch screens
    struct {
        u8 id, size;
        u16 usage, off, len;
    } set[12];
    int nset;
    // the fingers of one moment may come in several reports
    struct {
        u32 at;
        u8 id;
        bool palm;
    } finger[FINGERS];
    int want, got, nfinger, buttons;
    u32 pad_size;
};

enum { K_OTHER, K_KEYS, K_POINTER, K_TOUCH, K_PAD };

// Usage page 7 (keyboard) to evdev key codes.
static const u8 keys[0xE8] = { // a to z
    0, 0, 0, 0, 30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44,
    // digits, punctuation, caps lock
    2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 28, 1, 14, 15, 57, 12, 13, 26, 27, 43, 43, 39, 40, 41, 51, 52, 53, 58,
    // F1 to F12, navigation
    59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88, 99, 70, 119, 110, 102, 104, 111, 107, 109, 106, 105, 108, 103,
    // keypad, 102nd key, menu, power
    69, 98, 55, 74, 78, 96, 79, 80, 81, 75, 76, 77, 71, 72, 73, 82, 83, 86, 127, 116, 117, 183, 184, 185, 186, 187, 188,
    189, 190, 191, 192, 193, 194, 134, 138, 130, 132, 128, 129, 131, 137, 133, 135, 136, 113, 115, 114, 0, 0, 0, 121, 0,
    89, 93, 124, 92, 94, 95, 0, 0, 0, 122, 123, 90, 91, 85, [0xE0] = 29, 42, 56, 125, 97, 54, 100, 126
};

static const u16 media[][2] = { { 0xE2, 113 }, { 0xE9, 115 }, { 0xEA, 114 }, { 0xCD, 164 }, { 0xB0, 207 },
    { 0xB1, 201 }, { 0xB3, 208 }, { 0xB4, 168 }, { 0xB5, 163 }, { 0xB6, 165 }, { 0xB7, 166 }, { 0xB8, 161 },
    { 0x6F, 225 }, { 0x70, 224 }, { 0x30, 116 }, { 0x32, 142 }, { 0x40, 139 }, { 0x183, 171 }, { 0x18A, 155 },
    { 0x192, 140 }, { 0x194, 157 }, { 0x196, 150 }, { 0x19E, 152 }, { 0x208, 210 }, { 0x21A, 131 }, { 0x21B, 133 },
    { 0x21C, 137 }, { 0x21D, 135 }, { 0x221, 217 }, { 0x223, 172 }, { 0x224, 158 }, { 0x225, 159 }, { 0x226, 128 },
    { 0x227, 173 }, { 0x22A, 156 } };

static int keycode(u32 u) {
    u32 page = u >> 16, id = u & 0xffff;
    if (page == 7) return id < sizeof(keys) ? keys[id] : 0;
    if (page == 9) return id >= 1 && id <= 8 ? 0x10F + (int)id : 0;  // left, right, middle, side, extra ...
    if (page == 12) {
        for (u32 i = 0; i < ARRAY_LEN(media); i++)
            if (media[i][0] == id) return media[i][1];
        return 0;
    }
    if (u == 0x10081) return 116;
    if (u == 0x10082) return 142;
    if (u == 0x10083) return 143;
    if (u == 0xD0042) return 0x110;  // finger or pen touches the surface
    if (u == 0xD0044) return 0x111;
    return 0;
}

// ---- the report descriptor ----------------------------------------------------------------------
struct globals {
    u32 page, size, count, unit;
    s32 lmin, lmax, pmin, pmax;
    int exp;
    u8 id;
};

// The width or height behind an axis in tenths of a millimetre, 0 when the device does not say.
static int length_of(const struct globals *g) {
    s64 v = (s64)g->pmax - g->pmin, unit = g->unit & 0xff;
    if (v <= 0 || (unit != 0x11 && unit != 0x13)) return 0;
    v *= unit == 0x11 ? 100 : 254;
    for (int e = g->exp; e > 0 && v < 1000000; e--) v *= 10;
    for (int e = g->exp; e < 0; e++) v /= 10;
    return v >= 200 && v <= 4000 ? (int)v : 0;
}

static int kind_of(u32 u) {
    switch (u) {
    case 0x10001:
    case 0x10002: return K_POINTER;
    case 0x10006:
    case 0x10007:
    case 0x1000C:
    case 0x10080:
    case 0xC0001: return K_KEYS;
    case 0xD0005: return K_PAD;
    default: return u >> 16 == 13 ? K_TOUCH : K_OTHER;
    }
}

static void parse(struct hid *h, const u8 *p, int len) {
    struct globals g = { 0 }, st[4];
    struct {
        struct run r;
        bool whole;  // came with its page
    } loc[64];
    int sp = 0, depth = 0, nl = 0, kind = K_OTHER, finger = 0, finger_depth = 0, w = 0, ht = 0;
    u32 umin = 0;
    u8 fingers[256] = { 0 };
    u16(*bits)[256] = kzalloc(4 * sizeof(*bits));
    const u8 *e = p + len;
    if (!bits) return;
    while (p < e) {
        u8 b = *p++;
        int n = b & 3;
        u32 v = 0;
        if (b == 0xFE) {
            if (p >= e) break;
            p += 2 + p[0];
            continue;
        }
        if (n == 3) n = 4;
        if (p + n > e) break;
        for (int k = 0; k < n; k++) v |= (u32)p[k] << (k * 8);
        s32 s = n == 1 ? (s8)v : n == 2 ? (s16)v : (s32)v;
        p += n;
        // Before an item that uses them, usages get the page that was named last, even when that came after them.
        if ((b & 0x0C) == 0)
            for (int k = nl - 1; k >= 0; k--) {
                if (loc[k].whole) continue;
                if (loc[k].r.usage >> 16 == g.page) break;
                loc[k].r.usage = g.page << 16 | (loc[k].r.usage & 0xffff);
            }
        switch (b & 0xFC) {
        case 0x04: g.page = v & 0xffff; break;
        case 0x14: g.lmin = s; break;
        // many devices write unsigned maxima
        case 0x24: g.lmax = g.lmin >= 0 && s < 0 ? (s32)v : s; break;
        case 0x34: g.pmin = s; break;
        case 0x44: g.pmax = g.pmin >= 0 && s < 0 ? (s32)v : s; break;
        case 0x54: g.exp = (v & 15) > 7 ? (int)(v & 15) - 16 : (int)(v & 15); break;
        case 0x64: g.unit = v; break;
        case 0x74: g.size = v; break;
        case 0x94: g.count = v; break;
        case 0x84:
            g.id = v;
            h->ids = true;
            break;
        case 0xA4:
            if (sp < 4) st[sp++] = g;
            break;
        case 0xB4:
            if (sp) g = st[--sp];
            break;
        case 0x08:
            if (nl < 64) {
                loc[nl].whole = n == 4;
                loc[nl++].r = (struct run){ n == 4 ? v : g.page << 16 | v, 1 };
            }
            break;
        case 0x18: umin = v; break;
        case 0x28: {
            u32 lo = umin & 0xffff, hi = v & 0xffff;
            if (nl < 64 && hi >= lo && hi - lo < 4096) {
                loc[nl].whole = n == 4;
                loc[nl++].r = (struct run){ (n == 4 ? v & 0xffff0000 : g.page << 16) | lo, hi - lo + 1 };
            }
            break;
        }
        case 0xA0: {
            u32 u = nl ? loc[0].r.usage : 0;
            if (!depth || (v == 1 && u)) kind = kind_of(u);
            depth++;
            if (u == 0xD0022 && !finger_depth) {
                finger_depth = depth;
                finger = ++fingers[g.id];
            }
            nl = 0;
            break;
        }
        case 0xC0:
            if (depth == finger_depth) finger = finger_depth = 0;
            if (depth) depth--;
            nl = 0;
            break;
        case 0x80:
        case 0x90:
        case 0xB0: {
            int type = (b & 0xFC) == 0x80 ? HID_INPUT : (b & 0xFC) == 0x90 ? HID_OUTPUT : HID_FEATURE;
            u16 off = bits[type][g.id];
            if (!g.size || g.size > 32 || g.count >= 4096) {
                bits[type][g.id] += g.size * g.count;
                nl = 0;
                break;
            }
            bits[type][g.id] += g.size * g.count;
            if ((v & 1) || !nl || !g.count) {
                nl = 0;
                break;
            }
            u32 first = loc[0].r.usage;
            if (type == HID_INPUT && (kind != K_OTHER || first >> 16 == 7) && h->nf < MAXF && h->nr + nl <= MAXR) {
                struct field *f = &h->f[h->nf++];
                *f = (struct field){ .id = g.id,
                    .size = g.size,
                    .kind = kind,
                    .finger = finger,
                    .var = v & 2,
                    .rel = v & 4,
                    .off = off,
                    .count = g.count,
                    .run = h->nr,
                    .nrun = nl,
                    .lmin = g.lmin,
                    .lmax = g.lmax };
                for (int k = 0; k < nl; k++) h->r[h->nr++] = loc[k].r;
                if (first >> 16 == 7) h->keys = true;
                h->kinds |= 1 << kind;
                if (kind == K_PAD && first == 0x10030 && !w) w = length_of(&g);
                if (kind == K_PAD && first == 0x10031 && !ht) ht = length_of(&g);
            }
            for (u32 i = 0, k = 0, at = 0; type != HID_INPUT && i < g.count && i < 64;
                i++) {  // which usage is which bit
                while (k + 1 < (u32)nl && at >= loc[k].r.n) at = 0, k++;
                u32 u = loc[k].r.usage + MIN(at, loc[k].r.n - 1u);
                at++;
                if (type == HID_OUTPUT && u >= 0x80001 && u <= 0x80003 && (v & 2) &&
                    (!h->led_len || h->led_id == g.id)) {
                    h->led_id = g.id;
                    h->led_len = 1;
                    h->led_off[u - 0x80001] = off + i * g.size + 1;
                }
                if (type == HID_FEATURE && h->nset < (int)ARRAY_LEN(h->set) &&
                    (u == 0xD0052 || u == 0xD0057 || u == 0xD0058 || u == 0xD0060 ||
                        (u == 0xFF0000C5 && kind >= K_TOUCH))) {
                    h->set[h->nset].id = g.id;
                    h->set[h->nset].size = g.size;
                    h->set[h->nset].usage = u & 0xffff;
                    h->set[h->nset++].off = off + i * g.size;
                    if (u == 0xFF0000C5) break;
                }
            }
            nl = 0;
            break;
        }
        }
    }
    for (int i = 0; i < h->nset; i++) h->set[i].len = (bits[HID_FEATURE][h->set[i].id] + 7) / 8;
    if (h->led_len) h->led_len = (bits[HID_OUTPUT][h->led_id] + 7) / 8;
    if (!w) w = 1050;
    if (!ht) ht = w * 62 / 100;
    h->pad_size = w | ht << 16;
    kfree(bits);
}

struct hid *hid_new(const u8 *desc, int len, const struct hid_bus *bus, void *priv) {
    struct hid *h = kzalloc(sizeof(*h));
    if (!h) return NULL;
    h->bus = bus;
    h->priv = priv;
    parse(h, desc, len);
    if (h->nf) return h;
    kfree(h);
    return NULL;
}

void hid_free(struct hid *h) { kfree(h); }
bool hid_has_keys(struct hid *h) { return h->keys; }

const char *hid_kind(struct hid *h) {
    int k = h->kinds;
    return k & 1 << K_PAD               ? "touchpad"
        : k & 1 << K_TOUCH              ? "touch screen or pen"
        : h->keys && k & 1 << K_POINTER ? "keyboard and mouse"
        : h->keys                       ? "keyboard"
        : k & 1 << K_POINTER            ? "mouse"
                                        : "buttons";
}

int hid_length(struct hid *h) {
    int n = 0;
    for (int k = 0; k < h->nf; k++) n = MAX(n, (h->f[k].off + h->f[k].size * h->f[k].count + 7) / 8 + h->ids);
    return n;
}

// ---- settings -----------------------------------------------------------------------------------
static void put_bits(u8 *p, u32 off, int size, u32 v) {
    for (int i = 0; i < size; i++, off++)
        if (v >> i & 1) p[off / 8] |= 1 << (off % 8);
}

void hid_lights(struct hid *h, int mask) {
    u8 b[34] = { h->led_id };
    int ids = h->led_id != 0;
    if (!h->led_len || h->led_len > 32) return;
    for (int i = 0; i < 3; i++)
        if (h->led_off[i] && mask >> i & 1) put_bits(b + ids, h->led_off[i] - 1, 1, 1);
    h->bus->set(h->priv, HID_OUTPUT, h->led_id, b, h->led_len + ids);
}

// Touchpads start as simple mice. They are told to report every finger, after a look at their certificate: some insist
// on that.
void hid_start(struct hid *h) {
    int mode = h->kinds & 1 << K_PAD ? 3 : h->kinds & 1 << K_TOUCH ? 2 : 0;
    if (!mode) return;
    for (int i = 0; i < h->nset; i++) {
        int id = h->set[i].id, n = h->set[i].len + (id != 0);
        bool done = n > 1024;
        for (int k = 0; k < i; k++) done |= h->set[k].id == id;
        u8 *b = done ? NULL : kzalloc(n);
        if (!b) continue;
        b[0] = id;
        if (h->set[i].usage == 0xC5) {
            h->bus->get(h->priv, HID_FEATURE, id, b, n);
            kfree(b);
            continue;
        }
        for (int k = i; k < h->nset; k++) {
            int u = h->set[k].usage, v = u == 0x52 ? mode : u == 0x60 ? 0 : 1;
            if (h->set[k].id == id && u != 0xC5) put_bits(b + (id != 0), h->set[k].off, h->set[k].size, v);
        }
        h->bus->set(h->priv, HID_FEATURE, id, b, n);
        kfree(b);
    }
}

// ---- reports ------------------------------------------------------------------------------------
static u32 usage_at(struct hid *h, const struct field *f, u32 i) {
    for (int k = 0; k < f->nrun; k++) {
        struct run *r = &h->r[f->run + k];
        if (i < r->n) return r->usage + i;
        i -= r->n;
    }
    // the last usage applies to all that follow
    return f->var ? h->r[f->run + f->nrun - 1].usage + h->r[f->run + f->nrun - 1].n - 1 : 0;
}

static bool value(const struct field *f, u32 i, const u8 *p, int len, s32 *out) {
    u32 o = f->off + i * f->size;
    u64 v = 0;
    if (o + f->size > (u32)len * 8) return false;
    for (u32 b = o / 8, k = 0; b <= (o + f->size - 1) / 8; b++, k++) v |= (u64)p[b] << (k * 8);
    v >>= o % 8;
    u32 raw = f->size == 32 ? (u32)v : (u32)v & ((1u << f->size) - 1);
    *out = f->lmin < 0 && f->size < 32 && raw >> (f->size - 1) ? (s32)(raw | ~0u << f->size) : (s32)raw;
    return true;
}

static u32 scale(const struct field *f, s32 v) {  // 0 to 65535
    if (f->lmax <= f->lmin) return 0;
    return (s64)(MIN(MAX(v, f->lmin), f->lmax) - (s64)f->lmin) * 65535 / ((s64)f->lmax - f->lmin);
}

static void fingers_done(struct hid *h) {
    for (int i = 0; i < h->nfinger; i++)
        input_event(VX_TOUCH, h->finger[i].id | (h->finger[i].palm ? 0x100 : 0), h->finger[i].at);
    input_event(VX_TOUCH_END, h->nfinger << 8 | h->buttons, h->pad_size);
}

static void pad_report(struct hid *h, int id, const u8 *p, int len) {
    struct {
        u32 x, y;
        s32 id;
        bool tip, palm, gx, gy;
    } c[FINGERS] = { 0 };
    int count = -1, slots = 0, tips = 0;
    h->buttons = 0;
    for (int n = 0; n < h->nf; n++) {
        const struct field *f = &h->f[n];
        s32 v;
        if (f->id != id || f->kind != K_PAD || !f->var) continue;
        int s = f->finger - 1;
        if (s >= FINGERS) continue;
        if (s >= 0) slots = MAX(slots, s + 1);
        for (u32 i = 0; i < f->count && value(f, i, p, len, &v); i++) {
            u32 u = usage_at(h, f, i);
            if (u >> 16 == 9 && (u & 0xffff) - 1 < 8) h->buttons |= !!v << ((u & 0xffff) - 1);
            else if (u == 0xD0054) count = v;
            else if (s < 0) continue;
            else if (u == 0xD0042) c[s].tip = v;
            else if (u == 0xD0047) c[s].palm = !v;
            else if (u == 0xD0051) c[s].id = v;
            else if (u == 0x10030 && !c[s].gx) c[s].x = scale(f, v), c[s].gx = true;
            else if (u == 0x10031 && !c[s].gy) c[s].y = scale(f, v), c[s].gy = true;
        }
    }
    for (int s = 0; s < slots; s++) tips += c[s].tip;
    if (count < 0) count = tips;
    // The first report of several says how many fingers there are, the others say 0.
    if (count > 0 || h->got >= h->want) {
        h->want = MIN(count, FINGERS);
        h->got = h->nfinger = 0;
    }
    for (int s = 0; s < slots && h->got < h->want; s++) {
        h->got++;
        if (!c[s].tip) continue;
        h->finger[h->nfinger].at = c[s].x | c[s].y << 16;
        h->finger[h->nfinger].id = c[s].id;
        h->finger[h->nfinger++].palm = c[s].palm;
    }
    if (h->got >= h->want) fingers_done(h);
}

void hid_report(struct hid *h, const u8 *p, int len) {
    u8 id = 0;
    u32 now[24] = { 0 };
    bool any = false, gx = false, gy = false, tip = false;
    int k;
    if (h->ids) {
        if (len < 1) return;
        id = *p++;
        len--;
    }
    s32 rel[2] = { 0 }, wheel = 0, pan = 0, ab[2] = { 0 }, v;
    for (int n = 0; n < h->nf; n++) {
        const struct field *f = &h->f[n];
        if (f->id != id) continue;
        if (f->kind == K_PAD) {
            pad_report(h, id, p, len);
            return;
        }
        for (u32 i = 0; i < f->count && value(f, i, p, len, &v); i++) {
            any = true;
            if (!f->var) {  // a list of the keys that are down
                if (v < f->lmin || v > f->lmax) continue;
                u32 u = usage_at(h, f, v - f->lmin);
                int c = keycode(u);
                if (u == 0x70001) return;  // too many keys at once: keep the last state
                if (c) now[c / 32] |= 1u << (c % 32);
                continue;
            }
            u32 u = usage_at(h, f, i);
            if (u == 0x10030 || u == 0x10031) {
                int a = u & 1;
                bool *g = a ? &gy : &gx;
                if (f->rel) rel[a] += v;
                else if (!*g && f->lmax > f->lmin) {  // the first finger
                    ab[a] = scale(f, v);
                    *g = true;
                }
            } else if (u == 0x10038) wheel += v;
            else if (u == 0xC0238) pan += v;
            else if (u == 0xD0042) {
                if (!tip && v) now[0x110 / 32] |= 1u << (0x110 % 32);
                tip = true;
            } else if (v && (k = keycode(u))) now[k / 32] |= 1u << (k % 32);
        }
    }
    if (!any) return;
    if (gx) input_event(VX_ABS, 0, ab[0]);
    if (gy) input_event(VX_ABS, 1, ab[1]);
    if (rel[0]) input_event(VX_REL, 0, rel[0]);
    if (rel[1]) input_event(VX_REL, 1, rel[1]);
    if (wheel) input_event(VX_REL, 8, wheel);
    if (pan) input_event(VX_REL, 6, pan);
    int r = 0;
    while (r < h->nrep && h->rep[r].id != id) r++;
    if (r == h->nrep) {
        if (r == 16) return;
        h->rep[h->nrep++].id = id;
    }
    for (int w = 0; w < 24; w++) {
        u32 diff = h->rep[r].down[w] ^ now[w];
        h->rep[r].down[w] = now[w];
        for (; diff; diff &= diff - 1) {
            int b = __builtin_ctz(diff);
            input_event(VX_KEY, w * 32 + b, now[w] >> b & 1);
        }
    }
}

void hid_release(struct hid *h) {
    for (int r = 0; r < h->nrep; r++)
        for (int c = 0; c < 768; c++)
            if (h->rep[r].down[c / 32] >> (c % 32) & 1) input_event(VX_KEY, c, 0);
    h->nrep = 0;
    memset(h->rep, 0, sizeof(h->rep));
    if (h->nfinger || h->buttons) {
        h->nfinger = h->buttons = h->want = h->got = 0;
        fingers_done(h);
    }
}
