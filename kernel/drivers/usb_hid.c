// SPDX-License-Identifier: GPL-3.0-or-later
// USB keyboards, mice, tablets and touch screens. Reports are decoded from the device's own report descriptor.
#include "usb.h"

struct run {
    u32 usage;
    u16 n;
};

struct field {
    u8 id, size;
    bool var, rel;
    u8 kind;
    u16 off, count, run, nrun;
    s32 lmin, lmax;
};

#define MAXF 96
#define MAXR 512

struct hid {
    struct usb_dev *d;
    struct urb u;
    u8 *buf;
    int buflen, ifn, nf, nr, nrep, errors;
    bool ids, kbd;
    u8 led_id;
    struct field f[MAXF];
    struct run r[MAXR];
    struct {
        u8 id;
        u32 down[24];
    } rep[16];
    struct urb led;
    u8 *ledbuf;
    bool ledbusy;
    int ledwant;
    struct list link;
};

static struct list hids = LIST_INIT(hids);
static int leds;
enum { K_OTHER, K_KEYS, K_POINTER, K_TOUCH };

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

static const u16 media[][2] = { { 0xE2, 113 }, { 0xE9, 115 }, { 0xEA, 114 }, { 0xCD, 164 }, { 0xB5, 163 },
    { 0xB6, 165 }, { 0xB7, 166 }, { 0x6F, 225 }, { 0x70, 224 }, { 0x192, 140 }, { 0x194, 157 }, { 0x18A, 155 },
    { 0x196, 150 }, { 0x183, 171 }, { 0x221, 217 }, { 0x223, 172 }, { 0x224, 158 }, { 0x225, 159 }, { 0x227, 173 },
    { 0x30, 116 }, { 0x32, 142 } };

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
    if (u == 0xD0042) return 0x110;  // finger or pen touches the surface
    if (u == 0xD0044) return 0x111;
    return 0;
}

static void parse(struct hid *h, const u8 *p, int len) {
    struct {
        u32 page, size, count;
        s32 lmin, lmax;
        u8 id;
    } g = { 0 }, st[4];
    int sp = 0, depth = 0, nl = 0, kind = K_OTHER;
    u32 umin = 0;
    struct run loc[64];
    u16 *bits = kzalloc(512);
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
        switch (b & 0xFC) {
        case 0x04: g.page = v; break;
        case 0x14: g.lmin = s; break;
        // many devices write unsigned maxima
        case 0x24: g.lmax = g.lmin >= 0 && s < 0 ? (s32)v : s; break;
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
            if (nl < 64) loc[nl++] = (struct run){ n == 4 ? v : g.page << 16 | v, 1 };
            break;
        case 0x18: umin = n == 4 ? v : g.page << 16 | v; break;
        case 0x28: {
            u32 m = n == 4 ? v : g.page << 16 | v;
            if (nl < 64 && m >= umin && m - umin < 4096) loc[nl++] = (struct run){ umin, m - umin + 1 };
            break;
        }
        case 0xA0: {
            u32 u = nl ? loc[0].usage : 0;
            if (!depth || (v == 1 && u))
                kind = u == 0x10002 || u == 0x10001                                ? K_POINTER
                    : u == 0x10006 || u == 0x10007 || u == 0xC0001 || u == 0x10080 ? K_KEYS
                    : u >> 16 == 13                                                ? K_TOUCH
                                                                                   : K_OTHER;
            depth++;
            nl = 0;
            break;
        }
        case 0xC0:
            if (depth) depth--;
            nl = 0;
            break;
        case 0x80:
            if (!(v & 1) && kind != K_OTHER && g.size && g.size <= 32 && g.count && g.count < 1024 && nl &&
                h->nf < MAXF && h->nr + nl <= MAXR) {
                h->f[h->nf++] = (struct field){ .id = g.id,
                    .size = g.size,
                    .var = v & 2,
                    .rel = v & 4,
                    .kind = kind,
                    .off = bits[g.id],
                    .count = g.count,
                    .run = h->nr,
                    .nrun = nl,
                    .lmin = g.lmin,
                    .lmax = g.lmax };
                memcpy(&h->r[h->nr], loc, nl * sizeof(*loc));
                h->nr += nl;
                if (loc[0].usage >> 16 == 7) h->kbd = true;
            }
            bits[g.id] += g.size * g.count;
            nl = 0;
            break;
        case 0x90:
            if (nl && loc[0].usage >> 16 == 8) h->led_id = g.id;
            nl = 0;
            break;
        case 0xB0: nl = 0; break;
        }
    }
    kfree(bits);
}

static u32 usage_at(struct hid *h, struct field *f, u32 i) {
    for (int k = 0; k < f->nrun; k++) {
        struct run *r = &h->r[f->run + k];
        if (i < r->n) return r->usage + i;
        i -= r->n;
    }
    // the last usage applies to all that follow
    return f->var ? h->r[f->run + f->nrun - 1].usage + h->r[f->run + f->nrun - 1].n - 1 : 0;
}

static u32 get_bits(const u8 *p, u32 off, int size) {
    u64 v = 0;
    for (u32 i = off / 8, k = 0; i <= (off + size - 1) / 8; i++, k++) v |= (u64)p[i] << (k * 8);
    v >>= off % 8;
    return size == 32 ? (u32)v : (u32)v & ((1u << size) - 1);
}

static void report(struct hid *h, const u8 *p, int len) {  // interrupt context
    u8 id = 0;
    u32 now[24] = { 0 };
    bool any = false, gx = false, gy = false, tip = false;
    int k;
    if (h->ids) {
        if (len < 1) return;
        id = *p++;
        len--;
    }
    s32 rel[2] = { 0 }, wheel = 0, pan = 0, ab[2] = { 0 };
    for (int n = 0; n < h->nf; n++) {
        struct field *f = &h->f[n];
        if (f->id != id) continue;
        for (u32 i = 0; i < f->count; i++) {
            u32 o = f->off + i * f->size;
            if (o + f->size > (u32)len * 8) break;
            u32 raw = get_bits(p, o, f->size);
            s32 v = f->lmin < 0 && f->size < 32 && raw >> (f->size - 1) ? (s32)(raw | ~0u << f->size) : (s32)raw;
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
                    ab[a] = (s32)((s64)(MIN(MAX(v, f->lmin), f->lmax) - f->lmin) * 65535 / (f->lmax - f->lmin));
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

static void release_all(struct hid *h) {
    for (int r = 0; r < h->nrep; r++)
        for (int c = 0; c < 768; c++)
            if (h->rep[r].down[c / 32] >> (c % 32) & 1) input_event(VX_KEY, c, 0);
    h->nrep = 0;
    memset(h->rep, 0, sizeof(h->rep));
}

static void hid_irq(struct urb *u) {
    struct hid *h = u->ctx;
    if (u->status == -ENODEV) return;
    if (!u->status) {
        h->errors = 0;
        report(h, h->buf, u->actual);
        usb_submit(u);
    } else {  // the USB thread clears the error
        h->errors++;
        usb_kick();
    }
}

bool hid_poll(void) {
    struct hid *h;
    bool again = false;
    list_for_each(h, &hids, link) if (h->errors && h->u.done) {
        release_all(h);
        if (h->errors > 10) {
            h->errors = 0;
            h->u.done = false;
            kprintf("usb: %s: too many errors, input ignored\n", h->d->name);
            continue;
        }
        ksleep_ms(20);
        usb_clear_halt(h->d, h->u.ep);
        usb_submit(&h->u);
        again = true;
        break;
    }
    return again;
}

static void led_send(struct hid *h) {
    int n = 0;
    if (h->led_id) h->ledbuf[n++] = h->led_id;
    h->ledwant = leds;
    h->ledbuf[n++] = leds;
    h->ledbusy = true;
    memcpy(h->led.setup, (u8[8]){ 0x21, 9, h->led_id, 2, h->ifn, 0, n, 0 }, 8);
    h->led.len = n;
    if (usb_submit(&h->led)) h->ledbusy = false;
}

static void led_done(struct urb *u) {
    struct hid *h = u->ctx;
    h->ledbusy = false;
    if (!u->status && h->ledwant != leds) led_send(h);
}

void hid_leds(int mask) {
    struct hid *h;
    u64 f = irq_save();
    leds = mask;
    list_for_each(h, &hids, link) if (h->kbd && !h->ledbusy) led_send(h);
    irq_restore(f);
}

static void hid_remove(void *a) {
    struct hid *h = a;
    u64 f = irq_save();
    list_del(&h->link);
    irq_restore(f);
    release_all(h);
    dma_free(h->buf, h->buflen);
    dma_free(h->ledbuf, 8);
    kfree(h);
}

bool hid_probe(struct usb_dev *d, struct usb_if *i) {
    int len = 0, ep = -1;
    for (const u8 *p = i->desc; p + 9 <= i->end; p += p[0])
        if (p[1] == 0x21 && p[0] >= 9) {
            len = p[7] | p[8] << 8;
            break;
        }
    for (int k = 0; k < i->neps && ep < 0; k++)
        if ((i->ep[k].attr & 3) == 3 && (i->ep[k].addr & 0x80)) ep = k;
    if (len <= 0 || len > 4096 || ep < 0) return false;
    struct hid *h = kzalloc(sizeof(*h));
    u8 *desc = kmalloc(len);
    if (!h || !desc) {
        kfree(h);
        kfree(desc);
        return false;
    }
    h->d = d;
    h->ifn = i->num;
    int r = usb_control(d, 0x81, 6, 0x2200, i->num, desc, len);
    if (r > 0) parse(h, desc, r);
    kfree(desc);
    // nothing we understand, a game pad for example
    if (!h->nf || usb_use(d, i)) {
        kfree(h);
        return false;
    }
    if (i->sub == 1) usb_control(d, 0x21, 11, 1, i->num, NULL, 0);  // full reports instead of the BIOS format
    usb_control(d, 0x21, 10, 0, i->num, NULL, 0);                   // report only changes
    h->buflen = MAX((i->ep[ep].maxpkt & 0x7ff) * 4, 64);
    h->buf = dma_alloc(h->buflen, &h->u.phys);
    h->u.dev = d;
    h->u.ep = i->ep[ep].addr;
    h->u.len = i->ep[ep].maxpkt & 0x7ff;
    h->u.complete = hid_irq;
    h->u.ctx = h;
    int longest = 0;
    for (int k = 0; k < h->nf; k++)
        longest = MAX(longest, (h->f[k].off + h->f[k].size * h->f[k].count + 7) / 8 + h->ids);
    if (longest > (int)h->u.len && longest <= h->buflen) h->u.len = longest;  // a report may span several packets
    h->ledbuf = dma_alloc(8, &h->led.phys);
    h->led.dev = d;
    h->led.complete = led_done;
    h->led.ctx = h;
    if (!h->buf || !h->ledbuf) {
        kfree(h);
        return false;
    }
    u64 f = irq_save();
    list_add_tail(&hids, &h->link);
    irq_restore(f);
    usb_func_add(d, hid_remove, h);
    usb_submit(&h->u);
    if (h->kbd) hid_leds(leds);
    hotplug_notify(HP_INPUT);
    return true;
}
