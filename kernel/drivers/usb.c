// SPDX-License-Identifier: GPL-3.0-or-later
// USB core: enumeration, transfers, hubs. Everything that changes the device tree runs in the "usb" thread.
#include "usb.h"

struct list usb_devs = LIST_INIT(usb_devs);
static struct list hcs = LIST_INIT(hcs);
static struct waitq wq = { LIST_INIT(wq.head) };
static volatile bool kicked;

void usb_kick(void) {
    kicked = true;
    wake_all(&wq);
}

void usb_hc_register(struct usb_hc *hc) {
    list_add_tail(&hcs, &hc->link);
    usb_kick();
}

// ---- transfers ----------------------------------------------------------------------------------
int usb_submit(struct urb *u) { return u->dev->gone ? -ENODEV : u->dev->hc->ops->submit(u); }

static int run(struct urb *u, int ms) {  // submit and wait
    struct usb_dev *d = u->dev;
    int r = usb_submit(u);
    if (r) return r;
    if (!wait_hw(d->wq, (u->done || (d->hc->ops->poll(d->hc), u->done)), ms * NSEC_PER_MSEC, d->hc->lost)) {
        d->hc->ops->reset_ep(d, u->ep, false);  // cancels it
        return -ETIMEDOUT;
    }
    return u->status ? u->status : (int)u->actual;
}

int usb_bulk(struct usb_dev *d, int ep, u64 phys, u32 len, int ms) {
    struct urb u = { .dev = d, .ep = ep, .phys = phys, .len = len };
    return run(&u, ms);
}

int usb_control(struct usb_dev *d, int type, int req, int val, int idx, void *buf, int len) {
    struct urb u = { .dev = d, .len = len, .setup = { type, req, val, val >> 8, idx, idx >> 8, len, len >> 8 } };
    void *b = NULL;
    if (len) {
        if (!(b = dma_alloc(len, &u.phys))) return -ENOMEM;
        if (!(type & 0x80)) memcpy(b, buf, len);
    }
    mutex_lock(&d->ctl);
    if (d->ep[0]->halted) d->hc->ops->reset_ep(d, 0, false);
    int r = run(&u, 3000);
    if (d->ep[0]->halted) d->hc->ops->reset_ep(d, 0, false);
    mutex_unlock(&d->ctl);
    if (r > 0 && (type & 0x80)) memcpy(buf, b, r);
    if (b) dma_free(b, len);
    return r;
}

int usb_clear_halt(struct usb_dev *d, int ep) {
    int r = usb_control(d, 0x02, 1, 0, ep, NULL, 0);
    d->hc->ops->reset_ep(d, ep, true);
    return r;
}

int usb_string(struct usb_dev *d, int idx, char *out, int n) {
    u8 b[255];
    int k = 0, r = idx ? usb_control(d, 0x80, 6, 0x300 | idx, 0x409, b, sizeof(b)) : 0;
    for (int i = 2; i + 1 < r && i + 1 < b[0] && k < n - 1; i += 2) {
        u16 c = b[i] | b[i + 1] << 8;
        if (c >= 32) out[k++] = c < 127 ? c : '?';
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
    return k;
}

// ---- descriptors --------------------------------------------------------------------------------
bool usb_iface(struct usb_dev *d, int n, struct usb_if *o) {
    u8 *p = d->cfg, *e = p + d->cfglen;
    int k = -1;
    for (; p + 2 <= e && p[0] >= 2 && p + p[0] <= e; p += p[0]) {
        if (p[1] == 4 && p[0] >= 9) {
            if (k == n) break;
            if (++k == n) {
                memset(o, 0, sizeof(*o));
                o->num = p[2];
                o->alt = p[3];
                o->cls = p[5];
                o->sub = p[6];
                o->proto = p[7];
                o->desc = p;
            }
        } else if (k == n && p[1] == 5 && p[0] >= 7 && o->neps < 8)
            o->ep[o->neps++] = (struct usb_ep){
                .addr = p[2], .attr = p[3], .maxpkt = p[4] | p[5] << 8, .interval = p[6], .ifnum = o->num
            };
        else if (k == n && p[1] == 0x30 && p[0] >= 6 && o->neps) {
            struct usb_ep *q = &o->ep[o->neps - 1];
            q->burst = p[2];
            q->mult = p[3] & 3;
            q->bytes = p[4] | p[5] << 8;
        }
    }
    o->end = p;
    return k >= n;
}

static int use(struct usb_dev *d, const struct usb_if *i) {
    if (d->gone) return -ENODEV;
    for (int k = 2; k < 32; k++)
        if (d->ep[k] && d->ep[k]->ifnum == i->num) {
            kfree(d->ep[k]);
            d->ep[k] = NULL;
        }
    for (int k = 0; k < i->neps; k++) {
        struct usb_ep **e = usb_epp(d, i->ep[k].addr);
        if (!(i->ep[k].addr & 15) || !(i->ep[k].maxpkt & 0x7ff) || *e) continue;
        if (!(*e = kzalloc(sizeof(**e)))) return -ENOMEM;
        **e = i->ep[k];
    }
    struct usb_if o;
    bool alts = i->alt;
    for (int n = 0; usb_iface(d, n, &o); n++) alts |= o.num == i->num && o.alt != i->alt;
    int r = d->hc->ops->configure(d);
    if (!r && alts && (r = usb_control(d, 0x01, 11, i->alt, i->num, NULL, 0)) > 0) r = 0;
    return r;
}

int usb_use(struct usb_dev *d, const struct usb_if *i) {
    mutex_lock(&d->conf);
    int r = use(d, i);
    mutex_unlock(&d->conf);
    return r;
}

void usb_cancel(struct usb_dev *d, int ep) {
    mutex_lock(&d->conf);
    if (!d->gone) d->hc->ops->reset_ep(d, ep, false);
    mutex_unlock(&d->conf);
}

void usb_func_add(struct usb_dev *d, void (*remove)(void *), void *priv) {
    struct usb_func *f = kzalloc(sizeof(*f));
    if (f) {
        f->remove = remove;
        f->priv = priv;
        list_add(&d->funcs, &f->link);
    }
}

// ---- hubs ---------------------------------------------------------------------------------------
struct hub {
    struct usb_dev *d;
    struct urb u;
    u8 *buf;
    int buflen;
    volatile bool pending;
    bool ss;
    struct list link;
    struct usb_dev *child[33];
    u8 fails[33];
};

static struct list hubs = LIST_INIT(hubs);

static void hub_irq(struct urb *u) {
    struct hub *h = u->ctx;
    if (u->status != -ENODEV) {
        h->pending = true;
        usb_kick();
    }
}

static void hub_remove(void *a) {
    struct hub *h = a;
    list_del(&h->link);
    dma_free(h->buf, h->buflen);
    kfree(h);
}

static bool port_status(struct hub *h, int p, u32 *st) {
    u8 s[4];
    if (usb_control(h->d, 0xA3, 0, 0, p, s, 4) < 4) return false;
    *st = s[0] | s[1] << 8 | s[2] << 16 | (u32)s[3] << 24;
    return true;
}

static int port_feature(struct hub *h, int p, int feature, bool set) {
    return usb_control(h->d, 0x23, set ? 3 : 1, feature, p, NULL, 0);
}

static void port_clear(struct hub *h, int p, u32 st) {
    static const u8 usb3_feature[8] = { 16, 0, 0, 19, 20, 29, 25, 26 };
    for (int b = 0; b < 8; b++)
        if (st >> (16 + b) & 1) {
            int f = h->ss ? usb3_feature[b] : b < 5 ? 16 + b : 0;
            if (f) port_feature(h, p, f, false);
        }
}

static bool hub_reset(void *a, int p) {
    struct hub *h = a;
    u32 st = 0;
    port_feature(h, p, h->ss && h->fails[p] ? 28 : 4, true);
    for (int i = 0; i < 80; i++) {
        ksleep_ms(10);
        if (!port_status(h, p, &st)) return false;
        if (st & (1 << 20 | 1 << 21) || !(st & 1)) break;
    }
    port_clear(h, p, st & ~(1u << 16));
    ksleep_ms(12);
    return true;
}

static void hub_port(struct hub *h, int p) {
    u32 st;
    if (!port_status(h, p, &st)) return;
    port_clear(h, p, st);
    if (st & 1 << 16) h->fails[p] = 0;
    if (h->child[p] && (!(st & 1) || (st & 1 << 16))) {
        usb_detach(h->child[p]);
        h->child[p] = NULL;
    }
    if (!(st & 1) || h->child[p] || h->fails[p] >= 4) return;
    ksleep_ms(100);  // let the contacts settle
    if (!port_status(h, p, &st) || !(st & 1)) return;
    if ((!h->ss || !(st & 2) || h->fails[p]) && (!hub_reset(h, p) || !port_status(h, p, &st))) return;
    if ((st & 3) == 3)
        h->child[p] = usb_attach(h->d->hc, h->d, p,
            h->ss              ? h->d->speed
                : st & 1 << 9  ? USB_LOW
                : st & 1 << 10 ? USB_HIGH
                               : USB_FULL,
            h->fails[p], hub_reset, h);
    if (!h->child[p]) {
        h->fails[p]++;
        h->pending = true;
        usb_kick();
    }
}

static void hub_service(struct hub *h) {
    struct usb_dev *d = h->d;
    bool ok = !h->u.status;
    h->pending = false;
    if (!ok) usb_clear_halt(d, h->u.ep);
    for (int p = 1; p <= d->hub_ports; p++) hub_port(h, p);
    if (!h->pending) usb_submit(&h->u);
}

static bool hub_probe(struct usb_dev *d, struct usb_if *i) {
    u8 b[16];
    struct hub *h;
    bool ss = d->speed >= USB_SUPER;
    if (!i->neps || usb_control(d, 0xA0, 6, ss ? 0x2A00 : 0x2900, 0, b, ss ? 12 : 9) < 7 || !(h = kzalloc(sizeof(*h))))
        return false;
    d->hub_ports = MIN((int)b[2], ss ? 15 : 31);
    d->hub_ttt = d->speed == USB_HIGH ? b[3] >> 5 & 3 : 0;
    if (usb_use(d, i)) {
        kfree(h);
        return false;
    }
    if (ss) usb_control(d, 0x20, 12, d->depth, 0, NULL, 0);  // tells the hub which part of the route string is its own
    h->d = d;
    h->ss = ss;
    h->buflen = i->ep[0].maxpkt & 0x7ff;
    h->buf = dma_alloc(h->buflen, &h->u.phys);
    h->u.dev = d;
    h->u.ep = i->ep[0].addr;
    h->u.len = h->buflen;
    h->u.complete = hub_irq;
    h->u.ctx = h;
    for (int p = 1; p <= d->hub_ports; p++) port_feature(h, p, 8, true);
    ksleep_ms(MAX(b[5] * 2, 100));
    list_add_tail(&hubs, &h->link);
    usb_func_add(d, hub_remove, h);
    h->pending = true;
    usb_kick();
    return true;
}

// ---- attaching and removing devices -------------------------------------------------------------
static bool is_rndis(struct usb_if *i) {
    return (i->cls == 2 && i->sub == 2 && i->proto == 0xFF) || (i->cls == 0xE0 && i->sub == 1 && i->proto == 3) ||
        (i->cls == 0xEF && i->sub == 4 && i->proto == 1);
}

static int get_desc(struct usb_dev *d, int what, void *buf, int len, int least) {  // some need to be asked again
    int r = -EIO;
    for (int i = 0; i < 3 && r < least && !d->gone; i++) {
        if (i) ksleep_ms(20);
        r = usb_control(d, 0x80, 6, what, 0, buf, len);
    }
    return r >= least ? r : -EIO;
}

static int read_config(struct usb_dev *d, int n) {
    u8 h[9];
    if (get_desc(d, 0x200 | n, h, 9, 9) < 0) return -EIO;
    int len = h[2] | h[3] << 8;
    if (len < 9 || len > 8192) return -EIO;
    kfree(d->cfg);
    if (!(d->cfg = kzalloc(len))) return -ENOMEM;
    d->cfglen = get_desc(d, 0x200 | n, d->cfg, len, 9);
    if (d->cfglen < 9) return -EIO;
    // some adapters offer the same function in two dialects
    int best = 0;
    struct usb_if i;
    bool prefer = cmdline_has("rndis");
    for (int k = 0; usb_iface(d, k, &i); k++) {
        int s = i.cls == 3 || i.cls == 8 || i.cls == 9 ? 2
            : i.cls == 2 && i.sub == 6                 ? 4
            : is_rndis(&i)                             ? (prefer ? 5 : 3)
                                                       : 1;
        best = MAX(best, s);
    }
    return best;
}

static const char *const speeds[] = { "", "full speed", "low speed", "high speed", "SuperSpeed", "SuperSpeed+" };

// The device is asked for its descriptor at address 0 and is reset again before it gets an address. That is what
// Windows does, and the only order that some keyboards were ever tried with. Others need it the short way.
static int introduce(struct usb_dev *d, int attempt, bool (*reset)(void *, int), void *arg) {
    u8 *q = d->desc, first[64];
    const struct usb_hc_ops *ops = d->hc->ops;
    int mps = d->speed == USB_HIGH ? 64 : 8;
    if (d->speed >= USB_SUPER) {
        if (ops->attach(d, true)) return -EIO;
        ksleep_ms(10);
        return get_desc(d, 0x100, q, 18, 18);
    }
    if (attempt % 2 == 0) {
        if (ops->attach(d, false)) return -EIO;
        int r = usb_control(d, 0x80, 6, 0x100, 0, first, 64);
        if (r >= 8 && first[7] >= 8 && first[7] <= 64) mps = first[7];
        ops->detach(d);
        if (!reset(arg, d->port)) return -EIO;
    }
    if (attempt >= 2) ksleep_ms(200);
    if (ops->attach(d, true)) return -EIO;
    ksleep_ms(attempt >= 2 ? 100 : 10);
    if (mps != (d->speed == USB_HIGH ? 64 : 8) && ops->ep0_size(d, mps)) return -EIO;
    if (get_desc(d, 0x100, q, 8, 8) < 0) return -EIO;
    if (q[7] < 8 || (q[7] != mps && ops->ep0_size(d, q[7]))) return -EIO;
    return get_desc(d, 0x100, q, 18, 18);
}

struct usb_dev *usb_attach(struct usb_hc *hc, struct usb_dev *parent, int port, int speed, int attempt,
    bool (*reset)(void *arg, int port), void *arg) {
    struct usb_dev *d = kzalloc(sizeof(*d));
    u8 *q = d ? d->desc : NULL;
    if (!d) return NULL;
    d->hc = hc;
    d->parent = parent;
    d->port = port;
    d->speed = speed;
    d->root_port = parent ? parent->root_port : port;
    list_init(&d->funcs);
    list_init(&d->link);
    waitq_init(&d->wq);
    mutex_init(&d->ctl);
    mutex_init(&d->conf);
    d->ep[0] = kzalloc(sizeof(struct usb_ep));
    if (parent) {
        if (parent->depth >= 5) goto fail;
        d->depth = parent->depth + 1;
        d->route = parent->route | MIN(port, 15) << (parent->depth * 4);
        if (speed == USB_FULL || speed == USB_LOW) {  // a high-speed hub translates for slower devices behind it
            if (parent->speed == USB_HIGH) {
                d->tt_slot = parent->slot;
                d->tt_port = port;
            } else {
                d->tt_slot = parent->tt_slot;
                d->tt_port = parent->tt_port;
            }
        }
    }
    if (!d->ep[0] || introduce(d, attempt, reset, arg) < 0) goto fail;
    d->vendor = q[8] | q[9] << 8;
    d->product = q[10] | q[11] << 8;
    char a[40] = "", b[60] = "";
    usb_string(d, q[14], a, sizeof(a));
    usb_string(d, q[15], b, sizeof(b));
    if (*a && strncmp(b, a, strlen(a))) snprintf(d->name, sizeof(d->name), "%.30s %.32s", a, b);
    else strlcpy(d->name, *b ? b : "USB device", sizeof(d->name));
    int best = -1, bn = 0;
    for (int n = 0; n < q[17] && n < 8; n++) {
        int s = read_config(d, n);
        if (s > best) {
            best = s;
            bn = n;
        }
    }
    if (best < 0 || read_config(d, bn) < 0 || usb_control(d, 0x00, 9, d->cfg[5], 0, NULL, 0) < 0) goto fail;
    list_add_tail(&usb_devs, &d->link);
    kprintf("usb: %s (%04x:%04x, %s)\n", d->name, d->vendor, d->product, speeds[MIN(speed, 5)]);
    struct usb_if i;
    if (q[4] == 9) {
        if (usb_iface(d, 0, &i)) hub_probe(d, &i);
    } else
        for (int n = 0; usb_iface(d, n, &i); n++) {
            if (i.alt) continue;
            if (i.cls == 3) hid_probe(d, &i);
            else if (i.cls == 8) msc_probe(d, &i);
            else if (i.cls == 2 && i.sub == 6) ecm_probe(d, &i);
            else if (is_rndis(&i)) rndis_probe(d, &i);
            else if (i.cls == 14 && i.sub == 1) uvc_probe(d, &i);
        }
    return d;

fail:
    if (!d->gone) kprintf("usb: a device on port %d of the %s does not respond\n", port, parent ? "hub" : "computer");
    usb_detach(d);
    return NULL;
}

void usb_detach(struct usb_dev *d) {
    struct usb_func *f, *t;
    struct hub *h;
    list_for_each(h, &hubs, link) if (h->d == d) {
        for (int p = 1; p < 33; p++)
            if (h->child[p]) {
                usb_detach(h->child[p]);
                h->child[p] = NULL;
            }
        break;
    }
    d->gone = true;
    mutex_lock(&d->conf);
    d->hc->ops->detach(d);
    mutex_unlock(&d->conf);
    list_for_each_safe(f, t, &d->funcs, link) {
        list_del(&f->link);
        f->remove(f->priv);
        kfree(f);
    }
    if (!list_empty(&d->link)) {
        list_del(&d->link);
        kprintf("usb: %s removed\n", d->name);
    }
    for (int i = 0; i < 32; i++) kfree(d->ep[i]);
    kfree(d->cfg);
    kfree(d);
}

static void usb_thread(void *a) {
    (void)a;
    for (;;) {
        struct usb_hc *hc;
        struct hub *h;
        bool poll = false;
        u64 wait = 0;
        kicked = false;
        list_for_each(hc, &hcs, link) {
            if (hc->port_change) {
                hc->port_change = false;
                hc->ops->ports(hc);
            }
            // this controller's interrupts do not arrive
            if (hc->lost > 3) {
                hc->ops->poll(hc);
                poll = true;
            }
        }
    again:
        // may have changed the list
        list_for_each(h, &hubs, link) if (h->pending) {
            hub_service(h);
            goto again;
        }
        while (hid_poll()) {}
        if (msc_poll()) wait = 2 * NSEC_PER_SEC;
        if (poll) wait = 8 * NSEC_PER_MSEC;
        if (!wait) wait_event(wq, kicked);
        else wait_event_timeout(wq, kicked, wait);
    }
}

void usb_init(void) { kthread_create(usb_thread, NULL, "usb"); }
