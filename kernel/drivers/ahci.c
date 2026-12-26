// SPDX-License-Identifier: GPL-3.0-or-later
// AHCI: SATA disks and optical drives.
#include "drivers.h"
#include "fs.h"

struct ahci {
    volatile u32 *r;
    struct pci_dev *pci;
    bool dma64;
    int nslots;
    struct ahci_port *port[32];
};

struct ahci_port {
    struct ahci *h;
    volatile u32 *r;
    int no, lost;
    u32 *cl;
    u8 *fis, *tab;
    u64 cl_phys, fis_phys, tab_phys;
    u8 *bounce;
    u64 bounce_phys;
    struct waitq wq;
    struct mutex lock;
    struct blkdev bd;
    bool atapi, lba48;
    volatile u32 err;
};

enum { P_CLB = 0, P_CLBU, P_FB, P_FBU, P_IS, P_IE, P_CMD, P_TFD = 8, P_SIG, P_SSTS, P_SCTL, P_SERR, P_SACT, P_CI };
#define BOUNCE (128 * KB)

static bool until(volatile u32 *reg, u32 mask, u32 want, int ms) {
    u64 end = now_ns() + ms * NSEC_PER_MSEC;
    while ((*reg & mask) != want) {
        if (now_ns() > end) return false;
        if (ms > 5) ksleep_ns(200000);
        else udelay(5);
    }
    return true;
}

static bool port_stop(struct ahci_port *p) {
    p->r[P_CMD] &= ~1u;
    if (!until(&p->r[P_CMD], 1u << 15, 0, 500)) return false;
    p->r[P_CMD] &= ~16u;
    return until(&p->r[P_CMD], 1u << 14, 0, 500);
}

static void port_start(struct ahci_port *p) {
    until(&p->r[P_CMD], 1u << 15, 0, 500);
    p->r[P_SERR] = ~0u;
    p->r[P_IS] = ~0u;
    p->r[P_CMD] |= 16;
    p->r[P_CMD] |= 1;
}

// Runs one command in slot 0. cdb != NULL sends an ATAPI packet.
static int port_cmd(
    struct ahci_port *p, u8 cmd, u64 lba, u32 count, u64 phys, u32 len, bool write, const u8 *cdb, u64 timeout) {
    u8 *f = p->tab;
    memset(f, 0, 0x80 + 16);
    f[0] = 0x27;
    f[1] = 0x80;
    f[2] = cmd;
    f[4] = lba;
    f[5] = lba >> 8;
    f[6] = lba >> 16;
    f[7] = 0x40;
    f[8] = lba >> 24;
    f[9] = lba >> 32;
    f[10] = lba >> 40;
    if (!p->lba48 && !cdb) {
        f[7] |= (lba >> 24) & 15;
        f[8] = f[9] = f[10] = 0;
    }
    f[12] = count;
    f[13] = count >> 8;
    if (cdb) {
        f[3] = len ? 1 : 0;
        f[5] = 0;
        f[6] = 0xfe;
        f[7] = 0;
        memcpy(p->tab + 0x40, cdb, 12);
    }
    u32 *prd = (u32 *)(p->tab + 0x80);
    prd[0] = phys;
    prd[1] = phys >> 32;
    prd[3] = (len - 1) | 1u << 31;
    p->cl[0] = 5 | (cdb ? 1 << 5 : 0) | (write ? 1 << 6 : 0) | (len ? 1u << 16 : 0);
    p->cl[1] = 0;
    p->cl[2] = p->tab_phys;
    p->cl[3] = p->tab_phys >> 32;
    p->err = 0;
    if (p->r[P_TFD] & 0x88 && !until(&p->r[P_TFD], 0x88, 0, 1000)) goto fail;
    mfence();
    p->r[P_CI] = 1;
#define FATAL (p->err | (p->r[P_IS] & 0x78000000))
    if (!wait_hw(p->wq, !(p->r[P_CI] & 1) || FATAL, timeout, p->lost) || FATAL || (p->r[P_TFD] & 1)) goto fail;
    return 0;

fail:
    port_stop(p);
    if (p->r[P_TFD] & 0x88) {
        p->r[P_SCTL] = (p->r[P_SCTL] & ~15u) | 1;
        ksleep_ms(2);
        p->r[P_SCTL] &= ~15u;
        until(&p->r[P_SSTS], 15, 3, 1000);
    }
    port_start(p);
    return -EIO;
}

static int ahci_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w) {
    struct ahci_port *p = bd->priv;
    u32 len = n * bd->sector_size;
    u64 phys = virt_to_phys((void *)buf);
    int e;
    mutex_lock(&p->lock);
    bool b = p->bounce && phys + len > 0xffffffffUL;
    if (b) {
        phys = p->bounce_phys;
        if (w) memcpy(p->bounce, (void *)buf, len);
    }
    if (p->atapi) {
        u8 c[12] = { 0xA8, 0, lba >> 24, lba >> 16, lba >> 8, lba, n >> 24, n >> 16, n >> 8, n };
        e = port_cmd(p, 0xA0, 0, 0, phys, len, false, c, 20 * NSEC_PER_SEC);
    } else
        e = port_cmd(
            p, p->lba48 ? (w ? 0x35 : 0x25) : (w ? 0xCA : 0xC8), lba, n, phys, len, w, NULL, 20 * NSEC_PER_SEC);
    if (b && !w && !e) memcpy((void *)buf, p->bounce, len);
    mutex_unlock(&p->lock);
    return e;
}

static int ahci_flush(struct blkdev *bd) {
    struct ahci_port *p = bd->priv;
    mutex_lock(&p->lock);
    int e = port_cmd(p, p->lba48 ? 0xEA : 0xE7, 0, 0, 0, 0, false, NULL, 30 * NSEC_PER_SEC);
    mutex_unlock(&p->lock);
    return e;
}

static void ahci_irq(void *arg) {
    struct ahci *h = arg;
    u32 is = h->r[2];
    for (int i = 0; i < 32; i++)
        if ((is >> i & 1) && h->port[i]) {
            struct ahci_port *p = h->port[i];
            u32 s = p->r[P_IS];
            p->err |= s & 0x78000000;
            p->r[P_IS] = s;
            wake_all(&p->wq);
        }
    h->r[2] = is;
}

void ata_string(char *out, const u16 *w, int words) {
    int n = 0;
    for (int i = 0; i < words; i++) {
        out[n++] = w[i] >> 8;
        out[n++] = w[i];
    }
    while (n && (out[n - 1] == ' ' || !out[n - 1])) n--;
    out[n] = 0;
}

static void ahci_attach(void *arg) {
    struct ahci_port *p = arg;
    struct blkdev *bd = &p->bd;
    static int nd, nc;
    u64 phys;
    if (!until(&p->r[P_TFD], 0x88, 0, 10000)) {
        kprintf("ahci: port %d: device not ready\n", p->no);
        return;
    }
    p->atapi = p->r[P_SIG] == 0xEB140101;
    if (!p->atapi && p->r[P_SIG] != 0x00000101 && p->r[P_SIG] != 0xffffffff) return;  // port multiplier or enclosure
    port_start(p);
    u16 *id = dma_alloc(4096, &phys);
    if (port_cmd(p, p->atapi ? 0xA1 : 0xEC, 0, 0, phys, 512, false, NULL, 5 * NSEC_PER_SEC)) {
        kprintf("ahci: port %d: no answer to IDENTIFY\n", p->no);
        return;
    }
    ata_string(bd->model, id + 27, 20);
    bd->priv = p;
    bd->rw = ahci_rw;
    bd->max_sectors = 256;
    if (p->atapi) {
        u8 cap[12] = { 0x25 }, tur[12] = { 0 };
        u32 *c = (u32 *)id;
        int e = -EIO;
        for (int i = 0; i < 60 && e; i++) {  // a disc may need several seconds to spin up
            e = port_cmd(p, 0xA0, 0, 0, 0, 0, false, tur, 5 * NSEC_PER_SEC)
                ?: port_cmd(p, 0xA0, 0, 0, phys, 8, false, cap, 5 * NSEC_PER_SEC);
            if (!e) break;
            u8 sense[12] = { 3, 0, 0, 0, 18 };
            // no disc
            if (!port_cmd(p, 0xA0, 0, 0, phys, 18, false, sense, 5 * NSEC_PER_SEC) && ((u8 *)id)[12] == 0x3A) break;
            ksleep_ms(i < 4 ? 20 : 300);
        }
        if (e) return;  // empty drive
        snprintf(bd->name, sizeof(bd->name), "sr%d", nc++);
        bd->sectors = (u64)__builtin_bswap32(c[0]) + 1;
        bd->sector_size = 2048;
        bd->max_sectors = 64;
        bd->readonly = bd->removable = true;
    } else {
        p->lba48 = id[83] & (1 << 10);
        bd->sectors = p->lba48 ? *(u64 *)(id + 100) : *(u32 *)(id + 60);
        bd->sector_size = 512;
        bd->flush = ahci_flush;
        if ((id[106] & 0xD000) == 0x5000) bd->sector_size = (id[117] | (u32)id[118] << 16) * 2;
        extern int next_sd;
        snprintf(bd->name, sizeof(bd->name), "sd%c", 'a' + next_sd++);
        (void)nd;
    }
    dma_free(id, 4096);
    if (bd->sectors) blkdev_register(bd);
}

int next_sd;

static bool ahci_probe(struct pci_dev *d) {
    if (d->class != 1 || d->subclass != 6 || d->progif != 1 || !d->bar[5].base) return false;
    pci_enable(d);
    struct ahci *h = kzalloc(sizeof(*h));
    h->pci = d;
    h->r = pci_map_bar(d, 5);
    if (!h->r) return false;
    // take over from the firmware
    if (h->r[9] & 1) {
        h->r[10] |= 2;
        until(&h->r[10], 1, 0, 100);
    }
    h->r[1] |= 1u << 31;
    h->r[1] &= ~2u;
    h->dma64 = h->r[0] >> 31;
    u32 pi = h->r[3], seen = 0;
    if (!pi) pi = (1u << ((h->r[0] & 31) + 1)) - 1;
    for (int i = 0; i < 32; i++)
        if (pi >> i & 1) {
            volatile u32 *r = h->r + 0x40 + i * 0x20;
            r[P_CMD] |= 6;
            if (!(r[P_SSTS] & 15)) { r[P_SCTL] = (r[P_SCTL] & ~15u) | 1; }
        }
    ksleep_ms(2);
    for (int i = 0; i < 32; i++)
        if (pi >> i & 1) {
            volatile u32 *r = h->r + 0x40 + i * 0x20;
            if (r[P_SCTL] & 15) r[P_SCTL] &= ~15u;
        }
    ksleep_ms(30);
    for (int i = 0; i < 32; i++) {
        volatile u32 *r = h->r + 0x40 + i * 0x20;
        if (!(pi >> i & 1) || !(r[P_SSTS] & 15) || !until(&r[P_SSTS], 15, 3, 1000)) continue;
        struct ahci_port *p = kzalloc(sizeof(*p));
        p->h = h;
        p->no = i;
        p->r = r;
        waitq_init(&p->wq);
        mutex_init(&p->lock);
        u8 *m = dma_alloc(4096 + 256, &p->cl_phys);
        p->cl = (u32 *)m;
        p->fis = m + 1024;
        p->fis_phys = p->cl_phys + 1024;
        p->tab = m + 2048;
        p->tab_phys = p->cl_phys + 2048;
        if (!h->dma64) p->bounce = dma_alloc(BOUNCE, &p->bounce_phys);
        if (!port_stop(p)) {
            kprintf("ahci: port %d does not stop\n", i);
            continue;
        }
        r[P_CLB] = p->cl_phys;
        r[P_CLBU] = p->cl_phys >> 32;
        r[P_FB] = p->fis_phys;
        r[P_FBU] = p->fis_phys >> 32;
        r[P_SERR] = ~0u;
        r[P_IS] = ~0u;
        r[P_CMD] |= 16;
        r[P_IE] = 0x7840007F;
        if (r[P_SIG] == 0xEB140101) r[P_CMD] |= 1u << 24;
        h->port[i] = p;
        seen |= 1u << i;
    }
    bool irq = pci_enable_irq(d, ahci_irq, h, "ahci");
    h->r[2] = ~0u;
    h->r[1] |= 2;
    for (int i = 0; i < 32; i++)
        if (seen >> i & 1) {
            if (!irq) h->port[i]->lost = 4;
            if (h->port[i]->r[P_SIG] == 0xEB140101) kthread_create(ahci_attach, h->port[i], "ahci-cd");
            else ahci_attach(h->port[i]);
        }
    return true;
}

PCI_DRIVER("ahci", ahci_probe);
