// SPDX-License-Identifier: GPL-3.0-or-later
// xHCI host controller: USB 1 to 3 through one register interface.
#include "usb.h"

struct trb {
    u32 a, b, c, d;
};

#define NTRB 256

// deq: the oldest isochronous packet
struct ring {
    struct trb *t;
    u64 phys;
    u32 enq, deq, used, cycle;
    bool hold;
    struct urb *owner[NTRB];
};

struct xdev {
    u32 *in, *out;
    u64 in_phys, out_phys;
    struct ring *ring[32];
};

struct xhci {
    struct usb_hc hc;
    struct pci_dev *pci;
    volatile u8 *cap;
    volatile u32 *op, *rt, *db;
    int ports, slots, ctx, version;
    u64 *dcbaa;
    u64 dcbaa_phys;
    struct ring cmd;
    struct trb *ev;
    u64 ev_phys;
    u32 ev_i, ev_c;
    struct mutex cmdlock;
    struct waitq wq;
    volatile bool cmd_done;
    u32 cmd_code, cmd_slot;
    bool dead;
    struct usb_dev *dev[256], *root[256];
    u8 usb3[256], retry[256];
};

#define PORT(p) x->op[0x100 + ((p) - 1) * 4]
#define CHANGES 0x00FE0000u
#define KEEP(v) \
    ((v) & ~(CHANGES | 2u | 1u << 31 | 0xFu << 5 | 1u << 4 | 1u << 16))  // neutral value to write back to PORTSC
#define TYPE(t) ((t) << 10)

enum {
    NORMAL = 1,
    SETUP,
    DATA,
    STATUS,
    ISOCH,
    LINK,
    ENABLE_SLOT = 9,
    DISABLE_SLOT,
    ADDRESS,
    CONFIGURE,
    EVALUATE,
    RESET_EP,
    STOP_EP,
    SET_DEQ
};

enum { IOC = 1 << 5, ISP = 1 << 2, CHAIN = 1 << 4, BEI = 1 << 9 };  // BEI: reported with the next interrupt

static bool ring_init(struct ring *r) {
    if (!r->t && !(r->t = dma_alloc(NTRB * 16, &r->phys))) return false;
    memset(r->t, 0, NTRB * 16);
    r->cycle = 1;
    r->enq = r->deq = r->used = 0;
    // back to the start, toggling the cycle bit
    r->t[NTRB - 1] = (struct trb){ r->phys, r->phys >> 32, 0, TYPE(LINK) | 2 };
    return true;
}

static void ring_put(struct ring *r, u64 p, u32 c, u32 d, struct urb *u) {
    struct trb *t = &r->t[r->enq];
    t->a = p;
    t->b = p >> 32;
    t->c = c;
    barrier();
    t->d = d | (r->hold ? !r->cycle : r->cycle);  // the first entry of a batch becomes valid last
    r->hold = false;
    r->owner[r->enq] = u;
    if (++r->enq == NTRB - 1) {
        r->t[NTRB - 1].d = TYPE(LINK) | 2 | (d & CHAIN) | r->cycle;
        r->cycle ^= 1;
        r->enq = 0;
    }
}

static void finish(struct ring *r, struct urb *u, int status) {
    for (int i = 0; i < NTRB; i++)
        if (r->owner[i] == u) r->owner[i] = NULL;
    r->used -= u->trbs;
    u->status = status;
    u->done = true;
    if (u->complete) u->complete(u);
    else wake_all(&u->dev->wq);
}

static u64 trb_addr(struct trb *t) { return t->a | (u64)t->b << 32; }

// packet i of the ring is done, and all older ones that got no event of their own were skipped
static void iso_event(struct ring *r, int i, bool ok, u32 left) {
    for (bool last = false; !last;) {
        int k = r->deq, n = 0;
        struct urb *u = r->owner[k];
        u64 p = trb_addr(&r->t[k]);
        last = k == i;
        r->deq = k + 1 == NTRB - 1 ? 0 : k + 1;
        if (!u || !u->niso) continue;
        while (n < u->niso - 1 && u->phys + u->iso[n].off != p) n++;
        struct urb_iso *q = &u->iso[n];
        q->status = last && ok ? 0 : -EIO;
        q->actual = q->status ? 0 : q->len - MIN(left, q->len);
        r->owner[k] = NULL;
        if (n == u->niso - 1) finish(r, u, 0);
    }
}

static void on_transfer(struct xhci *x, struct trb *e) {
    int dci = (e->d >> 16) & 31, code = e->c >> 24;
    u32 left = e->c & 0xffffff;
    u64 p = trb_addr(e);
    struct usb_dev *d = x->dev[e->d >> 24];
    struct xdev *xd = d ? d->hcd : NULL;
    struct ring *r = xd ? xd->ring[dci] : NULL;
    if (!r || p < r->phys || p >= r->phys + NTRB * 16) return;
    int i = (p - r->phys) / 16;
    struct trb *t = &r->t[i];
    struct urb *u = r->owner[i];
    bool ok = code == 1 || code == 13;
    if (!u) return;  // already reported, for example after a short packet
    // isochronous packets fail one by one
    if (u->niso) {
        iso_event(r, i, ok, left);
        return;
    }
    if (!ok) {
        struct usb_ep *ep = d->ep[dci == 1 ? 0 : dci];
        if (ep && (code < 26 || code > 28)) ep->halted = true;
        finish(r, u, code == 6 ? -EPIPE : -EIO);
    } else if (dci == 1) {  // control transfers end with the status stage
        if ((t->d >> 10 & 63) == DATA) u->actual = u->len - MIN(left, u->len);
        else finish(r, u, 0);
    } else {
        u->actual = (trb_addr(t) - u->phys) + (t->c & 0x1ffff) - left;
        finish(r, u, 0);
    }
}

static void x_events(struct xhci *x) {
    u64 f = irq_save();
    int n = 0;
    while ((((volatile struct trb *)&x->ev[x->ev_i])->d & 1) == x->ev_c) {
        barrier();
        struct trb e = x->ev[x->ev_i];
        int type = e.d >> 10 & 63;
        if (++x->ev_i == NTRB) {
            x->ev_i = 0;
            x->ev_c ^= 1;
        }
        if (type == 32) on_transfer(x, &e);
        else if (type == 33) {
            x->cmd_code = e.c >> 24;
            x->cmd_slot = e.d >> 24;
            x->cmd_done = true;
            wake_all(&x->wq);
        } else if (type == 34) {
            x->hc.port_change = true;
            usb_kick();
        }
        if (++n % 32 == 0) {
            u64 p = x->ev_phys + x->ev_i * 16;
            x->rt[14] = p;
            x->rt[15] = p >> 32;
        }
    }
    if (n) {
        u64 p = x->ev_phys + x->ev_i * 16;
        x->rt[14] = (u32)p | 8;
        x->rt[15] = p >> 32;
    }
    irq_restore(f);
}

static void x_poll(struct usb_hc *hc) { x_events(hc->priv); }

static void x_irq(void *a) {
    struct xhci *x = a;
    if (x->op[1] & 8) x->op[1] = 8;
    x->rt[8] |= 1;
    x_events(x);
}

static int command(struct xhci *x, u64 p, u32 c, u32 d) {  // returns the completion code, 0 on timeout
    if (x->dead) return 0;
    mutex_lock(&x->cmdlock);
    x->cmd_done = false;
    ring_put(&x->cmd, p, c, d, NULL);
    mfence();
    x->db[0] = 0;
    int r = wait_hw(x->wq, (x_events(x), x->cmd_done), 3 * NSEC_PER_SEC, x->hc.lost) ? (int)x->cmd_code : 0;
    if (!r) {
        kprintf("xhci: the controller stopped answering (command %u)\n", d >> 10 & 63);
        x->dead = true;
    }
    mutex_unlock(&x->cmdlock);
    return r;
}

static u32 *ctx(struct xhci *x, void *base, int i) { return (u32 *)((u8 *)base + i * x->ctx); }
static int dci_of(int addr) { return addr & 15 ? (addr & 15) * 2 + !!(addr & 0x80) : 1; }

static int x_attach(struct usb_dev *d, bool named) {
    struct xhci *x = d->hc->priv;
    struct xdev *xd = kzalloc(sizeof(*xd));
    if (!xd) return -ENOMEM;
    if (command(x, 0, 0, TYPE(ENABLE_SLOT)) != 1) {
        kfree(xd);
        return -EIO;
    }
    d->slot = x->cmd_slot;
    d->hcd = xd;
    xd->in = dma_alloc(4096, &xd->in_phys);
    xd->out = dma_alloc(4096, &xd->out_phys);
    xd->ring[1] = kzalloc(sizeof(struct ring));
    if (!xd->in || !xd->out || !xd->ring[1] || !ring_init(xd->ring[1])) return -ENOMEM;
    x->dcbaa[d->slot] = xd->out_phys;
    x->dev[d->slot] = d;
    u32 *s = ctx(x, xd->in, 1), *e = ctx(x, xd->in, 2),
        mps = d->speed >= USB_SUPER ? 512
        : d->speed == USB_HIGH      ? 64
                                    : 8;
    xd->in[1] = 3;
    s[0] = d->route | d->speed << 20 | 1u << 27;
    s[1] = d->root_port << 16;
    s[2] = d->tt_slot | d->tt_port << 8;
    e[1] = 3 << 1 | 4 << 3 | mps << 16;
    e[2] = (u32)xd->ring[1]->phys | 1;
    e[3] = xd->ring[1]->phys >> 32;
    e[4] = 8;
    mfence();
    return command(x, xd->in_phys, 0, TYPE(ADDRESS) | (named ? 0 : 1 << 9) | d->slot << 24) == 1 ? 0 : -EIO;
}

static void x_detach(struct usb_dev *d) {
    struct xhci *x = d->hc->priv;
    struct xdev *xd = d->hcd;
    if (!xd) return;
    command(x, 0, 0, TYPE(DISABLE_SLOT) | d->slot << 24);
    u64 f = irq_save();
    x->dev[d->slot] = NULL;
    x->dcbaa[d->slot] = 0;
    for (int i = 1; i < 32; i++)
        if (xd->ring[i])
            for (int k = 0; k < NTRB; k++)
                if (xd->ring[i]->owner[k]) finish(xd->ring[i], xd->ring[i]->owner[k], -ENODEV);
    d->hcd = NULL;
    irq_restore(f);
    for (int i = 1; i < 32; i++)
        if (xd->ring[i]) {
            if (xd->ring[i]->t) dma_free(xd->ring[i]->t, NTRB * 16);
            kfree(xd->ring[i]);
        }
    if (xd->in) dma_free(xd->in, 4096);
    if (xd->out) dma_free(xd->out, 4096);
    kfree(xd);
}

static int x_ep0(struct usb_dev *d, int size) {
    struct xhci *x = d->hc->priv;
    struct xdev *xd = d->hcd;
    u32 *e = ctx(x, xd->in, 2);
    memset(xd->in, 0, 4096);
    xd->in[1] = 2;
    memcpy(e, ctx(x, xd->out, 1), 20);
    e[0] = 0;
    e[1] = (e[1] & 0xffff) | size << 16;
    return command(x, xd->in_phys, 0, TYPE(EVALUATE) | d->slot << 24) == 1 ? 0 : -EIO;
}

static void fill_ep(struct xhci *x, struct usb_dev *d, int i) {
    struct xdev *xd = d->hcd;
    struct usb_ep *ep = d->ep[i];
    struct ring *r = xd->ring[i];
    int type = ep->attr & 3, iv = 0, burst = ep->burst, mult = type == 1 && d->speed >= USB_SUPER ? ep->mult : 0,
        mps = ep->maxpkt & 0x7ff, v = MAX((int)ep->interval, 1);
    if (type == 1 || type == 3) {
        if (d->speed == USB_HIGH) burst = ep->maxpkt >> 11 & 3;
        if (d->speed >= USB_HIGH) iv = MIN(v, 16) - 1;
        else iv = type == 1 ? MIN(v, 16) + 2 : 3 + (31 - __builtin_clz(v));  // full speed counts in milliseconds
    }
    u32 *e = ctx(x, xd->in, i + 1), esit = ep->bytes ? ep->bytes : mps * (burst + 1) * (mult + 1);
    xd->in[1] |= 1u << i;
    e[0] = iv << 16 | mult << 8 | (type == 2 ? 0 : esit >> 16 << 24);
    e[1] = (type == 1 ? 0 : 3) << 1 | (type + (ep->addr & 0x80 ? 4 : 0)) << 3 | burst << 8 | mps << 16;
    e[2] = (u32)(r->phys + r->enq * 16) | r->cycle;
    e[3] = r->phys >> 32;
    e[4] = (type == 2 ? 3072 : MIN(esit, 65535u)) | (type == 2 ? 0 : esit << 16);
}

static int slot_ctx(struct xhci *x, struct usb_dev *d) {  // copies the slot context and issues Configure Endpoint
    struct xdev *xd = d->hcd;
    u32 *s = ctx(x, xd->in, 1);
    int last = 1;
    memcpy(s, ctx(x, xd->out, 0), 12);
    s[3] = 0;
    xd->in[1] |= 1;
    for (int i = 2; i < 32; i++)
        if (d->ep[i]) last = i;
    if (d->hub_ports) {
        s[0] |= 1u << 26;
        s[1] = (s[1] & 0xffffff) | d->hub_ports << 24;
        s[2] = (s[2] & ~0x30000u) | d->hub_ttt << 16;
    }
    s[0] = (s[0] & 0x07ffffff) | (u32)last << 27;
    mfence();
    int c = command(x, xd->in_phys, 0, TYPE(CONFIGURE) | d->slot << 24);
    if (c != 1) kprintf("xhci: cannot configure the endpoints of %s (code %d)\n", d->name, c);
    return c == 1 ? 0 : -EIO;
}

static int x_configure(struct usb_dev *d) {
    struct xhci *x = d->hc->priv;
    struct xdev *xd = d->hcd;
    if (!xd) return -ENODEV;
    memset(xd->in, 0, 4096);
    for (int i = 2; i < 32; i++) {
        if (!d->ep[i] && xd->ring[i]) xd->in[0] |= 1u << i;
        if (!d->ep[i] || d->ep[i]->open) continue;
        if (xd->ring[i]) xd->in[0] |= 1u << i;
        else if (!(xd->ring[i] = kzalloc(sizeof(struct ring)))) return -ENOMEM;
        if (!ring_init(xd->ring[i])) return -ENOMEM;
        fill_ep(x, d, i);
    }
    int e = slot_ctx(x, d);
    for (int i = 2; i < 32; i++) {
        if (d->ep[i]) {
            if (!e) d->ep[i]->open = true;
        } else if (xd->ring[i]) {
            struct ring *r = xd->ring[i];
            xd->ring[i] = NULL;
            dma_free(r->t, NTRB * 16);
            kfree(r);
        }
    }
    return e;
}

static int x_reset_ep(struct usb_dev *d, int addr, bool toggle) {
    struct xhci *x = d->hc->priv;
    struct xdev *xd = d->hcd;
    int dci = dci_of(addr), e;
    struct ring *r = xd ? xd->ring[dci] : NULL;
    if (!r) return -ENODEV;
    u32 st = *(volatile u32 *)ctx(x, xd->out, dci) & 7;
    if (st == 2) command(x, 0, 0, TYPE(RESET_EP) | dci << 16 | d->slot << 24);
    else if (st == 1) command(x, 0, 0, TYPE(STOP_EP) | dci << 16 | d->slot << 24);
    u64 f = irq_save();
    for (int k = 0; k < NTRB; k++)
        if (r->owner[k]) finish(r, r->owner[k], -EIO);
    r->deq = r->enq;
    irq_restore(f);
    // drop and add restarts the data toggle
    if (toggle && dci > 1) {
        memset(xd->in, 0, 4096);
        xd->in[0] = 1u << dci;
        fill_ep(x, d, dci);
        e = slot_ctx(x, d);
    } else
        e = command(x, (r->phys + r->enq * 16) | r->cycle, 0, TYPE(SET_DEQ) | dci << 16 | d->slot << 24) == 1 ? 0
                                                                                                              : -EIO;
    if (d->ep[dci == 1 ? 0 : dci]) d->ep[dci == 1 ? 0 : dci]->halted = false;
    return e;
}

static int x_submit(struct urb *u) {
    struct usb_dev *d = u->dev;
    struct xhci *x = d->hc->priv;
    struct xdev *xd = d->hcd;
    int dci = dci_of(u->ep), n = 0;
    struct ring *r;
    if (d->gone || !xd || !(r = xd->ring[dci])) return -ENODEV;
    if (u->niso) n = u->niso;
    else if (dci == 1) n = u->len ? 3 : 2;
    else {
        u64 p = u->phys, l = u->len;
        do {
            u64 c = MIN(l, 65536 - (p & 65535));
            p += c;
            l -= c;
            n++;
        } while (l);
        if (u->zlp) n++;
    }
    u64 f = irq_save();
    if (r->used + n > NTRB - 2) {
        irq_restore(f);
        return -EAGAIN;
    }
    u->done = false;
    u->actual = 0;
    u->status = 0;
    u->trbs = n;
    r->used += n;
    struct trb *first = &r->t[r->enq];
    r->hold = true;
    if (u->niso) {
        struct usb_ep *ep = d->ep[dci];
        u32 mps = ep->maxpkt & 0x7ff,
            group = (d->speed == USB_HIGH           ? ep->maxpkt >> 11 & 3
                            : d->speed >= USB_SUPER ? ep->burst
                                                    : 0) +
            1;
        // as soon as possible; how many packets there are, and how many in the last group
        for (int i = 0; i < n; i++) {
            u32 packets = MAX(DIV_ROUND_UP(u->iso[i].len, mps), 1u), rest = (packets - 1) % group;
            ring_put(r, u->phys + u->iso[i].off, u->iso[i].len,
                TYPE(ISOCH) | 1u << 31 | IOC | ISP | (x->version >= 0x100 && i % 8 != 7 && i < n - 1 ? BEI : 0) |
                    (DIV_ROUND_UP(packets, group) - 1) << 7 | rest << 16,
                u);
        }
    } else if (dci == 1) {
        u32 *s = (u32 *)u->setup;
        bool in = u->setup[0] & 0x80;
        ring_put(r, s[0] | (u64)s[1] << 32, 8, TYPE(SETUP) | 1 << 6 | (u->len ? (in ? 3 : 2) << 16 : 0), u);
        if (u->len) ring_put(r, u->phys, u->len, TYPE(DATA) | (in ? 1 << 16 : 0) | ISP, u);
        ring_put(r, 0, 0, TYPE(STATUS) | IOC | (u->len && in ? 0 : 1 << 16), u);
        u->actual = u->len;
    } else {
        u32 left = u->len, mps = d->ep[dci]->maxpkt & 0x7ff;
        u64 p = u->phys;
        do {  // one entry may not cross a 64 KB boundary
            u32 c = MIN((u64)left, 65536 - (p & 65535));
            left -= c;
            ring_put(r, p, c | MIN(DIV_ROUND_UP(left, mps), 31u) << 17,
                TYPE(NORMAL) |
                    (left ? CHAIN
                            : u->zlp ? 0
                                     : IOC) |
                    (u->ep & 0x80 ? ISP : 0),
                u);
            p += c;
        } while (left);
        if (u->zlp) ring_put(r, p, 0, TYPE(NORMAL) | IOC, u);
    }
    mfence();
    first->d ^= 1;
    mfence();
    x->db[d->slot] = dci;
    irq_restore(f);
    return 0;
}

static bool port_wait(struct xhci *x, int p, u32 bit) {
    u64 end = now_ns() + 800 * NSEC_PER_MSEC;
    while (!(PORT(p) & bit)) {
        if (now_ns() > end) return false;
        ksleep_ms(2);
    }
    return true;
}

static bool x_reset_port(void *a, int p) {
    struct xhci *x = a;
    if (!x->usb3[p]) {
        PORT(p) = KEEP(PORT(p)) | 1 << 4;
        port_wait(x, p, 1 << 21);
    } else {
        PORT(p) = KEEP(PORT(p)) | 1u << 31;
        port_wait(x, p, 1 << 19);
    }
    u32 v = PORT(p);
    PORT(p) = KEEP(v) | (v & CHANGES & ~(1u << 17));
    ksleep_ms(12);
    return (PORT(p) & 3) == 3;
}

static void x_ports(struct usb_hc *hc) {
    struct xhci *x = hc->priv;
    for (int p = 1; p <= x->ports && !x->dead; p++) {
        u32 v = PORT(p);
        // the controller itself was removed
        if (v == ~0u) {
            x->dead = true;
            return;
        }
        if (v & CHANGES) PORT(p) = KEEP(v) | (v & CHANGES);
        if (v & 1 << 17) x->retry[p] = 0;
        if (x->root[p] && (!(v & 1) || (v & 1 << 17))) {
            usb_detach(x->root[p]);
            x->root[p] = NULL;
        }
        if (!(v & 1) || x->root[p] || x->retry[p] >= 4) continue;
        if (x->retry[p]++) ksleep_ms(100);
        if (!x->usb3[p]) ksleep_ms(100);  // contacts settle
        if (!x->usb3[p] || !(v & 2) || x->retry[p] > 1) x_reset_port(x, p);
        v = PORT(p);
        if ((v & 3) == 3) x->root[p] = usb_attach(hc, NULL, p, v >> 10 & 15, x->retry[p] - 1, x_reset_port, x);
        if (!x->root[p]) hc->port_change = true;  // tried again, four times at most
    }
}

static const struct usb_hc_ops x_ops = { x_attach, x_detach, x_configure, x_ep0, x_submit, x_reset_ep, x_poll,
    x_ports };

static void x_stop(void *a) {
    struct xhci *x = a;
    x->op[0] &= ~1u;
}

static bool xhci_probe(struct pci_dev *pd) {
    if (pd->class != 0x0C || pd->subclass != 3 || pd->progif != 0x30) return false;
    pci_enable(pd);
    struct xhci *x = kzalloc(sizeof(*x));
    if (!x || !(x->cap = pci_map_bar(pd, 0))) return false;
    x->pci = pd;
    x->op = (void *)(x->cap + x->cap[0]);
    u32 h1 = *(volatile u32 *)(x->cap + 4), h2 = *(volatile u32 *)(x->cap + 8), hc = *(volatile u32 *)(x->cap + 0x10);
    x->version = *(volatile u32 *)x->cap >> 16;
    x->ports = h1 >> 24;
    x->slots = h1 & 255;
    x->ctx = hc & 4 ? 64 : 32;
    x->hc.dma64 = hc & 1;
    x->db = (void *)(x->cap + (*(volatile u32 *)(x->cap + 0x14) & ~3u));
    x->rt = (void *)(x->cap + (*(volatile u32 *)(x->cap + 0x18) & ~31u));
    for (u32 o = (hc >> 16) * 4, n = 0; o && n < 64; n++) {
        volatile u32 *e = (void *)(x->cap + o);
        if ((*e & 255) == 1) {  // the firmware may still be driving it
            *e |= 1 << 24;
            for (int i = 0; i < 1000 && (*e & 1 << 16); i++) ksleep_ms(1);
            e[1] = (e[1] & 0x1FFF1FEEu) | 0xE0000000u;  // and must not trap our accesses any more
        } else if ((*e & 255) == 2) {
            u32 first = e[2] & 255, cnt = e[2] >> 8 & 255;
            for (u32 p = first; p < first + cnt && p < 256; p++) x->usb3[p] = *e >> 24 == 3;
        }
        u32 nx = *e >> 8 & 255;
        o = nx ? o + nx * 4 : 0;
    }
    if (pd->vendor == 0x8086 &&
        (pd->device == 0x1E31 || pd->device == 0x8C31 || pd->device == 0x9C31 || pd->device == 0x9CB1)) {
        // these chipsets start with the ports wired to the USB 2 controller
        pci_write32(pd, 0xD8, pci_read32(pd, 0xDC));
        pci_write32(pd, 0xD0, pci_read32(pd, 0xD4));
    }
    x->op[0] &= ~1u;
    for (int i = 0; i < 100 && !(x->op[1] & 1); i++) ksleep_ms(1);
    x->op[0] |= 2;
    ksleep_ms(2);
    for (int i = 0; i < 1000 && ((x->op[0] & 2) || (x->op[1] & 1 << 11)); i++) ksleep_ms(1);
    if (x->op[1] & 1 << 11) {
        kprintf("xhci: the controller does not come out of reset\n");
        return false;
    }
    x->op[14] = x->slots;
    x->dcbaa = dma_alloc(4096, &x->dcbaa_phys);
    int sp = (h2 >> 21 & 31) << 5 | h2 >> 27;
    if (sp) {
        u64 ap, pp;
        u64 *a = dma_alloc(sp * 8, &ap);
        for (int i = 0; i < sp; i++) {
            if (!dma_alloc(4096, &pp)) return false;
            a[i] = pp;
        }
        x->dcbaa[0] = ap;
    }
    x->op[12] = x->dcbaa_phys;
    x->op[13] = x->dcbaa_phys >> 32;
    if (!ring_init(&x->cmd)) return false;
    x->op[6] = (u32)x->cmd.phys | 1;
    x->op[7] = x->cmd.phys >> 32;
    x->ev = dma_alloc(NTRB * 16, &x->ev_phys);
    x->ev_c = 1;
    u64 ep;
    u64 *erst = dma_alloc(64, &ep);
    erst[0] = x->ev_phys;
    erst[1] = NTRB;
    x->rt[10] = 1;
    x->rt[14] = x->ev_phys;
    x->rt[15] = x->ev_phys >> 32;
    x->rt[12] = ep;
    x->rt[13] = ep >> 32;
    mutex_init(&x->cmdlock);
    waitq_init(&x->wq);
    x->hc.name = "xhci";
    x->hc.ops = &x_ops;
    x->hc.priv = x;
    if (!pci_enable_irq(pd, x_irq, x, "xhci")) x->hc.lost = 4;
    // at most one interrupt every 40 us
    x->rt[9] = 160;
    x->rt[8] = 3;
    x->op[0] |= 1 | 4;
    for (int i = 0; i < 100 && (x->op[1] & 1); i++) ksleep_ms(1);
    for (int p = 1; p <= x->ports; p++)
        if (!(PORT(p) & 1 << 9)) PORT(p) = KEEP(PORT(p)) | 1 << 9;
    kprintf("xhci: USB controller %04x:%04x, %d ports\n", pd->vendor, pd->device, x->ports);
    at_shutdown(x_stop, x);
    x->hc.port_change = true;
    usb_hc_register(&x->hc);
    return true;
}

PCI_DRIVER("xhci", xhci_probe);
