// SPDX-License-Identifier: GPL-3.0-or-later
// USB keyboards, mice, touchpads, tablets and touch screens. hid.c knows what their reports mean.
#include "hid.h"
#include "usb.h"

struct uhid {
    struct usb_dev *d;
    struct hid *h;
    struct urb u;
    u8 *buf;
    int buflen, ifn, errors, lights;
    struct list link;
};

static struct list hids = LIST_INIT(hids);
static int leds;

// What every keyboard and mouse says while it follows the simple protocol that was made for the BIOS.
static const u8 boot_keyboard[] = { 5, 1, 9, 6, 0xA1, 1, 5, 7, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0, 0x25, 1, 0x75, 1, 0x95,
    8, 0x81, 2, 0x95, 1, 0x75, 8, 0x81, 1, 0x95, 5, 0x75, 1, 5, 8, 0x19, 1, 0x29, 5, 0x91, 2, 0x95, 1, 0x75, 3, 0x91, 1,
    0x95, 6, 0x75, 8, 0x15, 0, 0x26, 0xFF, 0, 5, 7, 0x19, 0, 0x29, 0xFF, 0x81, 0, 0xC0 };
static const u8 boot_mouse[] = { 5, 1, 9, 2, 0xA1, 1, 9, 1, 0xA1, 0, 5, 9, 0x19, 1, 0x29, 3, 0x15, 0, 0x25, 1, 0x95, 3,
    0x75, 1, 0x81, 2, 0x95, 1, 0x75, 5, 0x81, 1, 5, 1, 9, 0x30, 9, 0x31, 0x15, 0x81, 0x25, 0x7F, 0x75, 8, 0x95, 2, 0x81,
    6, 0xC0, 0xC0 };

static int u_get(void *a, int type, int id, u8 *b, int n) {
    struct uhid *t = a;
    return usb_control(t->d, 0xA1, 1, type << 8 | id, t->ifn, b, n);
}

static int u_set(void *a, int type, int id, const u8 *b, int n) {
    struct uhid *t = a;
    return usb_control(t->d, 0x21, 9, type << 8 | id, t->ifn, (void *)b, n);
}

static const struct hid_bus bus = { u_get, u_set };

static void uhid_irq(struct urb *u) {
    struct uhid *t = u->ctx;
    if (u->status == -ENODEV) return;
    if (!u->status) {
        t->errors = 0;
        hid_report(t->h, t->buf, u->actual);
        usb_submit(u);
    } else {  // the USB thread clears the error
        t->errors++;
        usb_kick();
    }
}

// Called by the USB thread, which is also the one that sets up devices: control transfers never mix.
bool hid_poll(void) {
    struct uhid *t;
    list_for_each(t, &hids, link) {
        if (t->lights != leds) {
            t->lights = leds;
            hid_lights(t->h, t->lights);
            return true;
        }
        if (!t->errors || !t->u.done) continue;
        hid_release(t->h);
        if (t->errors > 10) {
            t->errors = 0;
            t->u.done = false;
            kprintf("usb: %s: too many errors, input ignored\n", t->d->name);
            continue;
        }
        ksleep_ms(20);
        usb_clear_halt(t->d, t->u.ep);
        usb_submit(&t->u);
        return true;
    }
    return false;
}

void hid_leds(int mask) {
    if (leds == mask) return;
    leds = mask;
    usb_kick();
}

static void uhid_remove(void *a) {
    struct uhid *t = a;
    u64 f = irq_save();
    list_del(&t->link);
    irq_restore(f);
    hid_release(t->h);
    hid_free(t->h);
    dma_free(t->buf, t->buflen);
    kfree(t);
}

bool hid_probe(struct usb_dev *d, struct usb_if *i) {
    int len = 0, ep = -1, r = -1;
    for (const u8 *p = i->desc; p + 9 <= i->end; p += p[0])
        if (p[1] == 0x21 && p[0] >= 9) {
            len = p[7] | p[8] << 8;
            break;
        }
    for (int k = 0; k < i->neps && ep < 0; k++)
        if ((i->ep[k].attr & 3) == 3 && (i->ep[k].addr & 0x80)) ep = k;
    if (ep < 0) return false;
    struct uhid *t = kzalloc(sizeof(*t));
    u8 *desc = len > 0 && len <= 8192 ? kmalloc(len) : NULL;
    if (!t) {
        kfree(desc);
        return false;
    }
    t->d = d;
    t->ifn = i->num;
    usb_control(d, 0x21, 10, 0, i->num, NULL, 0);  // report only changes
    for (int n = 0; desc && n < 3 && r <= 0; n++) r = usb_control(d, 0x81, 6, 0x2200, i->num, desc, len);
    if (r > 0) t->h = hid_new(desc, r, &bus, t);
    kfree(desc);
    // A keyboard or mouse whose own words make no sense is asked to speak like those of old.
    if (i->sub == 1 && (i->proto == 1 ? !t->h || !hid_has_keys(t->h) : i->proto == 2 && !t->h)) {
        if (t->h) hid_free(t->h);
        t->h = i->proto == 1 ? hid_new(boot_keyboard, sizeof(boot_keyboard), &bus, t)
                             : hid_new(boot_mouse, sizeof(boot_mouse), &bus, t);
        usb_control(d, 0x21, 11, 0, i->num, NULL, 0);
        kprintf("usb: %s: using the simple %s protocol\n", d->name, i->proto == 1 ? "keyboard" : "mouse");
    }
    // nothing we understand, a game pad for example
    if (!t->h || usb_use(d, i)) {
        if (t->h) hid_free(t->h);
        kfree(t);
        return false;
    }
    int longest = hid_length(t->h), mps = i->ep[ep].maxpkt & 0x7ff;
    t->buflen = MAX(MAX(mps * 4, 64), ALIGN_UP(longest, mps));
    t->buf = dma_alloc(t->buflen, &t->u.phys);
    t->u.dev = d;
    t->u.ep = i->ep[ep].addr;
    t->u.len = MAX(mps, longest);  // a report may span several packets
    t->u.complete = uhid_irq;
    t->u.ctx = t;
    if (!t->buf) {
        hid_free(t->h);
        kfree(t);
        return false;
    }
    hid_start(t->h);
    u64 f = irq_save();
    list_add_tail(&hids, &t->link);
    irq_restore(f);
    t->lights = -1;
    usb_func_add(d, uhid_remove, t);
    usb_submit(&t->u);
    usb_kick();
    kprintf("usb: %s: %s (interface %d, %d bytes)\n", d->name, hid_kind(t->h), i->num, longest);
    hotplug_notify(HP_INPUT);
    return true;
}
