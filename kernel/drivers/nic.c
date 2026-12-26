// SPDX-License-Identifier: GPL-3.0-or-later
// Wired network cards: virtio-net, Intel e1000/e1000e, Realtek RTL8139 and RTL8169/8168/8111.
// Every driver only marks work in its interrupt handler; frames are taken off the ring by the network thread.
#include "drivers.h"
#include "sched.h"

#define BUF 2048

static void name_it(struct netdev *nd, const char *drv) {
    static int n;
    snprintf(nd->name, sizeof(nd->name), "eth%d", n++);
    nd->driver = drv;
    nd->mtu = 1500;
}

static bool irq_works(struct netdev *nd, struct pci_dev *d, irq_handler_t fn, void *arg);

// Cards whose interrupts cannot be routed are polled 200 times a second instead.
static struct {
    struct netdev *nd;
} polled[8];

static int npolled;

static void poller(void *a) {
    (void)a;
    for (;;) {
        ksleep_ms(5);
        netdev_kick();
    }
}

static bool irq_works(struct netdev *nd, struct pci_dev *d, irq_handler_t fn, void *arg) {
    if (pci_enable_irq(d, fn, arg, nd->driver)) return true;
    if (!npolled) kthread_create(poller, NULL, "netpoll");
    if (npolled < 8) polled[npolled++].nd = nd;
    return false;
}

// ---- virtio-net ---------------------------------------------------------------------------------
struct vnet {
    struct netdev nd;
    struct virtio_dev v;
    struct vq rx, tx;
    u8 *rxb, *txb;
    u64 rxp, txp;
    u64 txfree;
};

#define VRX 128
#define VTX 64

static void vnet_irq(void *a) {
    struct vnet *n = a;
    if (n->v.isr) (void)*n->v.isr;
    netdev_kick();
}

static void vnet_post(struct vnet *n, int i) {
    struct vbuf b = { n->rxp + i * BUF, BUF, true };
    vq_add(&n->rx, &b, 1, (void *)(u64)(i + 1));
}

static void vnet_poll(struct netdev *nd) {
    struct vnet *n = nd->priv;
    void *t;
    u32 len;
    bool any = false;
    while ((t = vq_pop(&n->tx, NULL))) n->txfree |= 1UL << ((u64)t - 1);
    for (int k = 0; k < 256 && (t = vq_pop(&n->rx, &len)); k++) {
        int i = (u64)t - 1;
        if (len > 12) net_receive(nd, n->rxb + i * BUF + 12, len - 12);
        vnet_post(n, i);
        any = true;
    }
    if (any) vq_kick(&n->rx);
    if (n->rx.last_used != n->rx.used[1]) netdev_kick();
    if (n->v.features & (1 << 16)) nd->link = *(volatile u16 *)(n->v.cfg + 6) & 1;
}

static int vnet_send(struct netdev *nd, const void *f, int len) {
    struct vnet *n = nd->priv;
    void *t;
    if (!n->txfree)
        while ((t = vq_pop(&n->tx, NULL))) n->txfree |= 1UL << ((u64)t - 1);
    if (!n->txfree || len > BUF - 12) return -ENOBUFS;
    int i = __builtin_ctzll(n->txfree);
    n->txfree &= ~(1UL << i);
    memset(n->txb + i * BUF, 0, 12);
    memcpy(n->txb + i * BUF + 12, f, len);
    struct vbuf b = { n->txp + i * BUF, len + 12, false };
    vq_add(&n->tx, &b, 1, (void *)(u64)(i + 1));
    vq_kick(&n->tx);
    return 0;
}

static bool vnet_probe(struct pci_dev *d) {
    if (d->vendor != 0x1AF4 || (d->device != 0x1000 && d->device != 0x1041)) return false;
    struct vnet *n = kzalloc(sizeof(*n));
    struct netdev *nd = &n->nd;
    if (!n || !virtio_start(&n->v, d, 1UL << 5 | 1UL << 16) || !virtio_queue(&n->v, &n->rx, 0, VRX) ||
        !virtio_queue(&n->v, &n->tx, 1, VTX))
        return false;
    n->rxb = dma_alloc(VRX * BUF, &n->rxp);
    n->txb = dma_alloc(VTX * BUF, &n->txp);
    n->txfree = ~0UL;
    n->tx.avail[0] = 1;  // no interrupts for finished transmissions
    name_it(nd, "virtio-net");
    nd->priv = n;
    nd->send = vnet_send;
    nd->poll = vnet_poll;
    nd->link = true;
    for (int i = 0; i < 6; i++) nd->mac[i] = n->v.cfg[i];
    irq_works(nd, d, vnet_irq, n);
    virtio_ready(&n->v);
    for (int i = 0; i < n->rx.size; i++) vnet_post(n, i);
    vq_kick(&n->rx);
    netdev_register(nd);
    return true;
}

PCI_DRIVER("virtio-net", vnet_probe);

// ---- Intel e1000 family -------------------------------------------------------------------------
struct e1000 {
    struct netdev nd;
    volatile u32 *r;
    struct {
        u64 addr;
        u16 len, csum;
        u8 status, err;
        u16 special;
    } *rx;
    struct {
        u64 addr;
        u16 len;
        u8 cso, cmd, status, css;
        u16 special;
    } *tx;
    u8 *rxb, *txb;
    u64 rxp, txp, rxd, txd;
    u32 rxi, txi;
};

#define E(o) (n->r[(o) / 4])
#define ERX  128
#define ETX  64

static void e1000_irq(void *a) {
    struct e1000 *n = a;
    u32 c = E(0xC0);
    if (c && c != ~0u) {
        E(0xC0) = c;
        netdev_kick();
    }
}

static void e1000_poll(struct netdev *nd) {
    struct e1000 *n = nd->priv;
    int k = 0;
    for (; k < 256 && (((volatile u8 *)&n->rx[n->rxi].status)[0] & 1); k++) {
        barrier();
        if ((n->rx[n->rxi].status & 2) && !(n->rx[n->rxi].err & 0x97) && n->rx[n->rxi].len <= BUF)
            net_receive(nd, n->rxb + n->rxi * BUF, n->rx[n->rxi].len);
        n->rx[n->rxi].status = 0;
        E(0x2818) = n->rxi;
        n->rxi = (n->rxi + 1) % ERX;
    }
    if (k == 256) netdev_kick();
    nd->link = E(8) & 2;
}

static int e1000_send(struct netdev *nd, const void *f, int len) {
    struct e1000 *n = nd->priv;
    u32 i = n->txi;
    if (len > BUF || !(((volatile u8 *)&n->tx[i].status)[0] & 1)) return -ENOBUFS;
    memcpy(n->txb + i * BUF, f, len);
    if (len < 60) {
        memset(n->txb + i * BUF + len, 0, 60 - len);
        len = 60;
    }
    // end of packet, insert checksum, report status
    n->tx[i].len = len;
    n->tx[i].status = 0;
    n->tx[i].cmd = 0x0B;
    n->txi = (i + 1) % ETX;
    mfence();
    E(0x3818) = n->txi;
    return 0;
}

static const u16 e1000_ids[] = { 0x1000, 0x1001, 0x1004, 0x1008, 0x1009, 0x100C, 0x100D, 0x100E, 0x100F, 0x1010, 0x1011,
    0x1012, 0x1013, 0x1014, 0x1015, 0x1016, 0x1017, 0x1018, 0x1019, 0x101A, 0x101D, 0x101E,
    // PCI
    0x1026, 0x1027, 0x1028, 0x1075, 0x1076, 0x1077, 0x1078, 0x1079, 0x107A, 0x107B, 0x107C, 0x108A, 0x1099, 0x10B5,
    // PCIe
    0x105E, 0x105F, 0x1060, 0x107D, 0x107E, 0x107F, 0x108B, 0x108C, 0x109A, 0x10A4, 0x10A5, 0x10B9, 0x10BA, 0x10BB,
    0x10BC, 0x10D3, 0x10D5, 0x10D9, 0x10DA, 0x10F6, 0x150C, 0x1049, 0x104A, 0x104B, 0x104C, 0x104D, 0x10BD, 0x10BF,
    0x10C0, 0x10C2, 0x10C3, 0x10C4, 0x10C5, 0x10CB, 0x10CC, 0x10CD, 0x10CE, 0x10DE, 0x10DF, 0x10E5, 0x10EA, 0x10EB,
    0x10EF, 0x10F0, 0x10F5, 0x1501, 0x1502, 0x1503, 0x1525, 0x153A, 0x153B, 0x155A, 0x1559, 0x15A0, 0x15A1, 0x15A2,
    0x15A3, 0x156F, 0x1570, 0x15B7, 0x15B8, 0x15B9, 0x15BB, 0x15BC, 0x15BD, 0x15BE, 0x15D6, 0x15D7, 0x15D8, 0x15DF,
    0x15E0, 0x15E1, 0x15E2, 0x15E3, 0x15F4, 0x15F5, 0x15F9, 0x15FA, 0x15FB, 0x15FC, 0x0D4C, 0x0D4D, 0x0D4E, 0x0D4F,
    0x0D53, 0x0D55, 0x1A1C, 0x1A1D, 0x1A1E, 0x1A1F };

static bool e1000_probe(struct pci_dev *d) {
    bool ok = false;
    if (d->vendor != 0x8086 || d->class != 2) return false;
    for (u32 i = 0; i < ARRAY_LEN(e1000_ids); i++) ok |= e1000_ids[i] == d->device;
    if (!ok) return false;
    pci_enable(d);
    struct e1000 *n = kzalloc(sizeof(*n));
    struct netdev *nd = &n->nd;
    if (!n || !(n->r = pci_map_bar(d, 0))) return false;
    u32 lo = E(0x5400), hi = E(0x5404);  // the firmware's address, before the reset clears it
    E(0xD8) = ~0u;
    E(0x100) = 0;
    E(0x400) = 0;
    udelay(10000);
    E(0) |= 1u << 26;
    ksleep_ms(20);
    for (int i = 0; i < 100 && (E(0) & (1u << 26)); i++) ksleep_ms(1);
    E(0xD8) = ~0u;
    (void)E(0xC0);
    E(0) = (E(0) & ~(1u << 3 | 1u << 31 | 1u << 7)) | 1u << 6 | 1u << 5;  // link up, automatic speed
    if (!(hi >> 31)) {
        lo = E(0x5400);
        hi = E(0x5404);
    }
    if (!(hi >> 31) || !lo) {  // read it from the EEPROM
        u16 w[3];
        for (int i = 0; i < 3; i++) {
            E(0x14) = 1 | i << 8;
            u32 v = 0;
            for (int k = 0; k < 1000 && !((v = E(0x14)) & 0x10); k++) udelay(10);
            w[i] = v >> 16;
        }
        lo = w[0] | (u32)w[1] << 16;
        hi = w[2];
    }
    for (int i = 0; i < 4; i++) nd->mac[i] = lo >> (i * 8);
    nd->mac[4] = hi;
    nd->mac[5] = hi >> 8;
    E(0x5400) = lo;
    E(0x5404) = (hi & 0xffff) | 1u << 31;
    for (int i = 0; i < 128; i++) E(0x5200 + i * 4) = 0;
    n->rx = dma_alloc(ERX * 16, &n->rxd);
    n->tx = dma_alloc(ETX * 16, &n->txd);
    n->rxb = dma_alloc(ERX * BUF, &n->rxp);
    n->txb = dma_alloc(ETX * BUF, &n->txp);
    if (!n->rx || !n->tx || !n->rxb || !n->txb) return false;
    for (int i = 0; i < ERX; i++) n->rx[i].addr = n->rxp + i * BUF;
    for (int i = 0; i < ETX; i++) {
        n->tx[i].addr = n->txp + i * BUF;
        n->tx[i].status = 1;
    }
    E(0x2800) = n->rxd;
    E(0x2804) = n->rxd >> 32;
    E(0x2808) = ERX * 16;
    E(0x2810) = 0;
    E(0x2818) = ERX - 1;
    E(0x3800) = n->txd;
    E(0x3804) = n->txd >> 32;
    E(0x3808) = ETX * 16;
    E(0x3810) = 0;
    E(0x3818) = 0;
    E(0x3828) = E(0x3828) | 1u << 22;
    E(0x410) = 0x0060200A;
    E(0x400) = 1u << 1 | 1u << 3 | 0x10u << 4 | 0x40u << 12 | 1u << 24;
    E(0x100) = 1u << 1 | 1u << 15 | 1u << 26;  // receive, accept broadcast, strip CRC
    name_it(nd, d->device == 0x10D3 || d->device > 0x10D3 ? "e1000e" : "e1000");
    nd->priv = n;
    nd->send = e1000_send;
    nd->poll = e1000_poll;
    irq_works(nd, d, e1000_irq, n);
    E(0xC4) = 200;  // at most about 20 000 interrupts per second
    u32 want = 1u << 7 | 1u << 6 | 1u << 4 | 1u << 2;
    // 82574: every cause goes to MSI-X vector 0
    if (d->device == 0x10D3 || d->device == 0x10F6) {
        E(0xE4) = 0x88888;
        want |= 1u << 20 | 1u << 24;
    }
    E(0xD0) = want;
    netdev_register(nd);
    return true;
}

PCI_DRIVER("e1000", e1000_probe);

// ---- Realtek 8139 -------------------------------------------------------------------------------
struct r8139 {
    struct netdev nd;
    u16 io;
    u8 *rx, *txb;
    u64 rxp, txp;
    u32 at, tx;
};

static void r8139_irq(void *a) {
    struct r8139 *n = a;
    u16 s = inw(n->io + 0x3E);
    if (s && s != 0xffff) {
        outw(n->io + 0x3E, s);
        netdev_kick();
    }
}

static void r8139_poll(struct netdev *nd) {
    struct r8139 *n = nd->priv;
    for (int k = 0; k < 256 && !(inb(n->io + 0x37) & 1); k++) {
        u8 *p = n->rx + n->at;
        u16 st = *(volatile u16 *)p, len = *(volatile u16 *)(p + 2);
        if (!(st & 1) || len < 8 || len > 1600) {
            outb(n->io + 0x37, 4);
            outl(n->io + 0x44, 0xF78E | 1 << 7);
            n->at = 0;
            outw(n->io + 0x38, 0xfff0);
            outb(n->io + 0x37, 12);
            break;
        }
        net_receive(nd, p + 4, len - 4);
        n->at = ((n->at + len + 4 + 3) & ~3u) % 32768;
        outw(n->io + 0x38, n->at - 16);
    }
    nd->link = !(inb(n->io + 0x58) & 4);
}

static int r8139_send(struct netdev *nd, const void *f, int len) {
    struct r8139 *n = nd->priv;
    int i = n->tx & 3;
    if (len > 1600 || !(inl(n->io + 0x10 + i * 4) & (1 << 13))) return -ENOBUFS;
    memcpy(n->txb + i * BUF, f, len);
    if (len < 60) {
        memset(n->txb + i * BUF + len, 0, 60 - len);
        len = 60;
    }
    outl(n->io + 0x20 + i * 4, n->txp + i * BUF);
    outl(n->io + 0x10 + i * 4, len);
    n->tx++;
    return 0;
}

static bool r8139_probe(struct pci_dev *d) {
    if (d->vendor != 0x10EC || d->device != 0x8139 || !d->bar[0].io) return false;
    pci_enable(d);
    struct r8139 *n = kzalloc(sizeof(*n));
    struct netdev *nd = &n->nd;
    n->io = d->bar[0].base;
    outb(n->io + 0x52, 0);
    outb(n->io + 0x37, 0x10);
    for (int i = 0; i < 1000 && (inb(n->io + 0x37) & 0x10); i++) udelay(10);
    n->rx = dma_alloc(32768 + 16 + 2048, &n->rxp);
    n->txb = dma_alloc(4 * BUF, &n->txp);
    for (int i = 0; i < 6; i++) nd->mac[i] = inb(n->io + i);
    outl(n->io + 0x30, n->rxp);
    outb(n->io + 0x37, 12);
    // 32 KB ring without wrapping, accept ours, multicast and broadcast
    outl(n->io + 0x44, 0xF700 | 1 << 12 | 1 << 7 | 0xE);
    outl(n->io + 0x40, 0x03000700);
    name_it(nd, "rtl8139");
    nd->priv = n;
    nd->send = r8139_send;
    nd->poll = r8139_poll;
    irq_works(nd, d, r8139_irq, n);
    outw(n->io + 0x3C, 0x0035);
    netdev_register(nd);
    return true;
}

PCI_DRIVER("rtl8139", r8139_probe);

// ---- Realtek 8169 family (gigabit) --------------------------------------------------------------
struct r8169 {
    struct netdev nd;
    volatile u8 *m;
    struct rtl_desc {
        u32 cmd, vlan;
        u64 addr;
    } *rx, *tx;
    u8 *rxb, *txb;
    u64 rxp, txp, rxd, txd;
    u32 rxi, txi;
};

#define R8(o)  (*(volatile u8 *)(n->m + (o)))
#define R16(o) (*(volatile u16 *)(n->m + (o)))
#define R32(o) (*(volatile u32 *)(n->m + (o)))
#define RRX    128
#define RTX    64

static void r8169_irq(void *a) {
    struct r8169 *n = a;
    u16 s = R16(0x3E);
    if (s && s != 0xffff) {
        R16(0x3E) = s;
        netdev_kick();
    }
}

static void r8169_poll(struct netdev *nd) {
    struct r8169 *n = nd->priv;
    int k = 0;
    for (; k < 256; k++) {
        struct rtl_desc *r = &n->rx[n->rxi];
        u32 c = *(volatile u32 *)&r->cmd;
        if (c >> 31) break;
        barrier();
        if (!(c & (1 << 21)) && (c & (3u << 28)) == (3u << 28) && (c & 0x3fff) > 4)
            net_receive(nd, n->rxb + n->rxi * BUF, (c & 0x3fff) - 4);
        r->vlan = 0;
        barrier();
        r->cmd = 1u << 31 | (n->rxi == RRX - 1 ? 1u << 30 : 0) | (BUF - 8);
        n->rxi = (n->rxi + 1) % RRX;
    }
    if (k == 256) netdev_kick();
    nd->link = R8(0x6C) & 2;
}

static int r8169_send(struct netdev *nd, const void *f, int len) {
    struct r8169 *n = nd->priv;
    struct rtl_desc *t = &n->tx[n->txi];
    if (len > BUF || (*(volatile u32 *)&t->cmd >> 31)) return -ENOBUFS;
    memcpy(n->txb + n->txi * BUF, f, len);
    if (len < 60) {
        memset(n->txb + n->txi * BUF + len, 0, 60 - len);
        len = 60;
    }
    t->vlan = 0;
    mfence();
    t->cmd = 1u << 31 | (n->txi == RTX - 1 ? 1u << 30 : 0) | 3u << 28 | len;
    n->txi = (n->txi + 1) % RTX;
    mfence();
    R8(0x38) = 0x40;
    return 0;
}

static bool r8169_probe(struct pci_dev *d) {
    if (!((d->vendor == 0x10EC &&
              (d->device == 0x8168 || d->device == 0x8169 || d->device == 0x8167 || d->device == 0x8161 ||
                  d->device == 0x8136)) ||
            (d->vendor == 0x1186 && (d->device == 0x4300 || d->device == 0x4302))))
        return false;
    pci_enable(d);
    struct r8169 *n = kzalloc(sizeof(*n));
    struct netdev *nd = &n->nd;
    int b = -1;
    for (int i = 0; i < 6 && b < 0; i++)
        if (d->bar[i].base && !d->bar[i].io && d->bar[i].size >= 256) b = i;
    if (b < 0 || !(n->m = pci_map_bar(d, b))) return false;
    R16(0x3C) = 0;
    R8(0x37) = 0x10;
    for (int i = 0; i < 1000 && (R8(0x37) & 0x10); i++) udelay(100);
    for (int i = 0; i < 6; i++) nd->mac[i] = R8(i);
    n->rx = dma_alloc(RRX * 16, &n->rxd);
    n->tx = dma_alloc(RTX * 16, &n->txd);
    n->rxb = dma_alloc(RRX * BUF, &n->rxp);
    n->txb = dma_alloc(RTX * BUF, &n->txp);
    if (!n->rx || !n->tx || !n->rxb || !n->txb) return false;
    for (int i = 0; i < RRX; i++) {
        n->rx[i].addr = n->rxp + i * BUF;
        n->rx[i].cmd = 1u << 31 | (i == RRX - 1 ? 1u << 30 : 0) | (BUF - 8);
    }
    for (int i = 0; i < RTX; i++) {
        n->tx[i].addr = n->txp + i * BUF;
        n->tx[i].cmd = i == RTX - 1 ? 1u << 30 : 0;
    }
    R8(0x50) = 0xC0;                         // unlock the configuration registers
    R16(0xE0) = (R16(0xE0) & ~0x60) | 0x08;  // no checksum or VLAN offload
    R16(0xDA) = BUF - 8;
    R8(0xEC) = 0x3B;
    R32(0x24) = n->txd >> 32;
    R32(0x20) = n->txd;
    R32(0xE8) = n->rxd >> 32;
    R32(0xE4) = n->rxd;
    if (d->device == 0x8169) R8(0x37) = 0x0C;
    R32(0x40) = 0x03000700;
    R32(0x44) = 0x0000E70E;
    R32(0x4C) = 0;
    // receive all multicast groups
    R32(0x08) = ~0u;
    R32(0x0C) = ~0u;
    R8(0x37) = 0x0C;
    R8(0x50) = 0;
    R32(0x60) = 1u << 31 | 0u << 16 | 0x1200;  // wake the PHY and negotiate
    name_it(nd, "rtl8169");
    nd->priv = n;
    nd->send = r8169_send;
    nd->poll = r8169_poll;
    irq_works(nd, d, r8169_irq, n);
    R16(0x3E) = 0xffff;
    R16(0x3C) = 0x0035 | 0x0040 | 0x0002;
    netdev_register(nd);
    return true;
}

PCI_DRIVER("rtl8169", r8169_probe);
