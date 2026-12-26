// SPDX-License-Identifier: GPL-3.0-or-later
// Ethernet over USB: phones sharing their connection (RNDIS, CDC-ECM) and CDC-ECM adapters.
#include "usb.h"

#define NRX 8
#define NTX 16

struct unet {
    struct netdev nd;
    struct usb_dev *d;
    bool rndis;
    int ifn, rxlen, mtu;
    u8 in, out;
    struct {
        struct urb u;
        u8 *b;
        bool ready;
    } rx[NRX];
    struct {
        struct urb u;
        u8 *b;
        bool busy;
    } tx[NTX];
    struct urb note;
    u8 *noteb;
    bool stalled_in, stalled_out;
};

static void rx_done(struct urb *u) {
    for (struct unet *n = u->ctx; n; n = NULL)
        for (int i = 0; i < NRX; i++)
            if (&n->rx[i].u == u && u->status != -ENODEV) {
                n->rx[i].ready = true;
                netdev_kick();
            }
}

static void tx_done(struct urb *u) {
    struct unet *n = u->ctx;
    for (int i = 0; i < NTX; i++)
        if (&n->tx[i].u == u) n->tx[i].busy = false;
    if (u->status == -EPIPE) n->stalled_out = true;
    netdev_kick();
}

static void note_done(struct urb *u) {  // the device reports whether it has a connection
    struct unet *n = u->ctx;
    if (u->status) return;
    if (u->actual >= 8 && n->noteb[1] == 0) n->nd.link = n->noteb[2];
    usb_submit(u);
}

static void unet_poll(struct netdev *nd) {
    struct unet *n = nd->priv;
    for (int i = 0; i < NRX; i++)
        if (n->rx[i].ready) {
            struct urb *u = &n->rx[i].u;
            u8 *b = n->rx[i].b;
            u32 len = u->actual;
            n->rx[i].ready = false;
            if (u->status) {
                if (u->status == -EPIPE && !n->stalled_in) {
                    n->stalled_in = true;
                    usb_clear_halt(n->d, n->in);
                    n->stalled_in = false;
                } else ksleep_ms(1);
            } else if (!n->rndis) {
                if (len >= 14) net_receive(nd, b, len);
            } else
                for (u32 o = 0; o + 44 <= len;) {  // one transfer may carry several frames
                    u32 *h = (u32 *)(b + o);
                    if (h[0] != 1 || h[1] < 44 || h[1] > len - o) break;
                    if (h[2] < h[1] && h[3] <= h[1] - 8 && h[2] + 8 + h[3] <= h[1])
                        net_receive(nd, b + o + 8 + h[2], h[3]);
                    o += h[1];
                }
            usb_submit(u);
        }
    if (n->stalled_out) {
        n->stalled_out = false;
        usb_clear_halt(n->d, n->out);
    }
}

static int unet_send(struct netdev *nd, const void *f, int len) {
    struct unet *n = nd->priv;
    int i = 0, h = n->rndis ? 44 : 0;
    while (i < NTX && n->tx[i].busy) i++;
    if (i == NTX || len > 1600) return -ENOBUFS;
    u8 *b = n->tx[i].b;
    struct urb *u = &n->tx[i].u;
    if (h) {
        u32 m[11] = { 1, len + 44, 36, len };
        memcpy(b, m, 44);
    }
    memcpy(b + h, f, len);
    u->len = len + h;
    u->zlp = u->len % ((*usb_epp(n->d, n->out))->maxpkt & 0x7ff) == 0;
    n->tx[i].busy = true;
    int r = usb_submit(u);
    if (r) n->tx[i].busy = false;
    return r;
}

static void unet_remove(void *a) {
    struct unet *n = a;
    netdev_unregister(&n->nd);
    for (int i = 0; i < NRX; i++) dma_free(n->rx[i].b, n->rxlen);
    for (int i = 0; i < NTX; i++) dma_free(n->tx[i].b, 2048);
    dma_free(n->noteb, 64);
    kfree(n);
}

static bool start(struct unet *n, struct usb_if *data, const char *drv) {
    static int no;
    struct netdev *nd = &n->nd;
    struct usb_dev *d = n->d;
    for (int k = 0; k < data->neps; k++)
        if ((data->ep[k].attr & 3) == 2) {
            if (data->ep[k].addr & 0x80) n->in = data->ep[k].addr;
            else n->out = data->ep[k].addr;
        }
    n->rxlen = n->rndis ? 16384 : 2048;
    for (int i = 0; i < NRX; i++) {
        struct urb *u = &n->rx[i].u;
        if (!(n->rx[i].b = dma_alloc(n->rxlen, &u->phys))) return false;
        u->dev = d;
        u->ep = n->in;
        u->len = n->rxlen;
        u->complete = rx_done;
        u->ctx = n;
    }
    for (int i = 0; i < NTX; i++) {
        struct urb *u = &n->tx[i].u;
        if (!(n->tx[i].b = dma_alloc(2048, &u->phys))) return false;
        u->dev = d;
        u->ep = n->out;
        u->complete = tx_done;
        u->ctx = n;
    }
    if (!(n->noteb = dma_alloc(64, &n->note.phys))) return false;
    snprintf(nd->name, sizeof(nd->name), "usb%d", no++);
    nd->driver = drv;
    nd->mtu = 1500;
    nd->priv = n;
    nd->send = unet_send;
    nd->poll = unet_poll;
    nd->link = true;
    netdev_register(nd);
    usb_func_add(d, unet_remove, n);
    for (int i = 0; i < NRX; i++) usb_submit(&n->rx[i].u);
    return true;
}

// the alternate setting that has bulk endpoints
static bool find_data(struct usb_dev *d, int num, struct usb_if *out) {
    for (int k = 0; usb_iface(d, k, out); k++)
        if (out->num == num && out->neps >= 2) return true;
    return false;
}

static void watch(struct unet *n, struct usb_if *c) {
    for (int k = 0; k < c->neps; k++)
        if ((c->ep[k].attr & 3) == 3 && (c->ep[k].addr & 0x80)) {
            n->note.dev = n->d;
            n->note.ep = c->ep[k].addr;
            n->note.len = MIN(c->ep[k].maxpkt & 0x7ff, 64);
            n->note.complete = note_done;
            n->note.ctx = n;
            usb_submit(&n->note);
            return;
        }
}

static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

bool ecm_probe(struct usb_dev *d, struct usb_if *c) {
    int data = c->num + 1, mac = 0;
    struct usb_if di;
    char s[16];
    for (const u8 *p = c->desc; p + 5 <= c->end && p[0]; p += p[0])
        if (p[1] == 0x24) {
            if (p[2] == 6) data = p[4];
            else if (p[2] == 0x0F) mac = p[3];
        }
    struct unet *n = kzalloc(sizeof(*n));
    if (!n || !find_data(d, data, &di) || usb_string(d, mac, s, sizeof(s)) != 12 || usb_use(d, c) || usb_use(d, &di)) {
        kfree(n);
        return false;
    }
    for (int i = 0; i < 6; i++) n->nd.mac[i] = hexval(s[i * 2]) << 4 | hexval(s[i * 2 + 1]);
    n->d = d;
    n->ifn = c->num;
    usb_control(d, 0x21, 0x43, 0x0E, c->num, NULL, 0);  // own address, broadcast, all multicast
    if (!start(n, &di, "usb-ecm")) return false;
    watch(n, c);
    return true;
}

static int rndis_cmd(struct unet *n, u32 *m, int len, u32 *reply, int rlen) {
    static u32 id;
    m[1] = len;
    m[2] = ++id;
    if (usb_control(n->d, 0x21, 0, 0, n->ifn, m, len) < 0) return -EIO;
    for (int t = 0; t < 50; t++) {
        ksleep_ms(t ? 20 : 2);
        int r = usb_control(n->d, 0xA1, 1, 0, n->ifn, reply, rlen);
        if (r == -ENODEV) return r;
        if (r >= 16 && reply[0] == (m[0] | 0x80000000) && reply[2] == id) return reply[3] ? -EIO : r;
    }
    return -ETIMEDOUT;
}

bool rndis_probe(struct usb_dev *d, struct usb_if *c) {
    struct usb_if di;
    int data = c->num + 1;
    for (const u8 *p = c->desc; p + 5 <= c->end && p[0]; p += p[0])
        if (p[1] == 0x24 && p[2] == 6) data = p[4];
    struct unet *n = kzalloc(sizeof(*n));
    u32 *r = kzalloc(1024);
    bool ok = false;
    if (!n || !r || !find_data(d, data, &di) || usb_use(d, c) || usb_use(d, &di)) goto out;
    n->d = d;
    n->ifn = c->num;
    n->rndis = true;
    if (rndis_cmd(n, (u32[6]){ 2, 0, 0, 1, 0, 16384 }, 24, r, 1024) < 0) goto out;
    int g = rndis_cmd(n, (u32[7]){ 4, 0, 0, 0x01010101, 0, 0, 0 }, 28, r, 1024);  // permanent address
    if (g < 30 || r[4] < 6 || r[5] + 8 + 6 > (u32)g) goto out;
    memcpy(n->nd.mac, (u8 *)r + 8 + r[5], 6);
    // directed, multicast and broadcast frames
    if (rndis_cmd(n, (u32[8]){ 5, 0, 0, 0x0001010E, 4, 20, 0, 0x0D }, 32, r, 1024) < 0) goto out;
    ok = start(n, &di, "usb-rndis");

out:
    kfree(r);
    if (!ok) kfree(n);
    return ok;
}
