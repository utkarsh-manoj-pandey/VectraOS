// SPDX-License-Identifier: GPL-3.0-or-later
// Legacy IDE controllers: disks and optical drives, bus-master DMA with a programmed I/O fallback.
#include "drivers.h"
#include "fs.h"

struct ide_chan {
    u16 io, ctl, bm;
    struct waitq wq;
    struct mutex lock;
    volatile bool irq;
    int lost;
    u32 *prd;
    u8 *buf;
    u64 prd_phys, buf_phys;
};

struct ide_dev {
    struct ide_chan *c;
    int unit;
    bool atapi, lba48, dma;
    struct blkdev bd;
};

#define BUFSZ (64 * KB)
extern int next_sd;
void ata_string(char *out, const u16 *w, int words);

static void ide_irq(void *a) {
    struct ide_chan *c = a;
    u8 s = c->bm ? inb(c->bm + 2) : 4;
    (void)inb(c->io + 7);  // the drive lets go of the line
    // This may be late news: whoever waited has seen the end himself, and the next command is on its way already.
    if (!(s & 4)) return;
    if (c->bm) outb(c->bm + 2, s & ~2);  // the error bit stays for the one who waits
    c->irq = true;
    wake_all(&c->wq);
}

static bool not_busy(struct ide_chan *c, int ms) {
    u64 end = now_ns() + ms * NSEC_PER_MSEC;
    while (inb(c->ctl) & 0x80) {
        if (now_ns() > end) return false;
        if (ms > 10) ksleep_ns(100000);
        else udelay(2);
    }
    return true;
}

static bool wait_drq(struct ide_chan *c, int ms) {
    u64 end = now_ns() + ms * NSEC_PER_MSEC;
    for (;;) {
        u8 s = inb(c->ctl);
        if (!(s & 0x80)) {
            if (s & 0x21) return false;
            if (s & 8) return true;
        }
        if (now_ns() > end) return false;
        if (ms > 10) ksleep_ns(20000);
    }
}

static void select(struct ide_dev *d, u8 bits) {
    outb(d->c->io + 6, 0xA0 | d->unit << 4 | bits);
    for (int i = 0; i < 5; i++) inb(d->c->ctl);
}

// data goes through c->buf
static int transfer(struct ide_dev *d, u8 cmd, u64 lba, u32 count, u32 len, bool write, const u8 *cdb, int ms) {
    struct ide_chan *c = d->c;
    u16 io = c->io;
    if (!not_busy(c, 1000)) goto reset;
    select(d, cdb ? 0 : d->lba48 ? 0x40 : 0x40 | ((lba >> 24) & 15));
    if (!not_busy(c, 1000)) goto reset;
    bool dma = d->dma && len;
    if (dma) {
        c->prd[0] = c->buf_phys;
        c->prd[1] = (len & 0xffff) | 1u << 31;
        outl(c->bm + 4, c->prd_phys);
        outb(c->bm, write ? 0 : 8);
        outb(c->bm + 2, inb(c->bm + 2) | 6);
    }
    c->irq = false;
    if (cdb) {
        outb(io + 1, dma);
        outb(io + 4, 0);
        outb(io + 5, 0x80);
        outb(io + 7, 0xA0);
        if (!wait_drq(c, 100)) return -EIO;
        (void)inb(io + 7);  // some drives raise an interrupt here too: it does not count
        if (c->bm) outb(c->bm + 2, inb(c->bm + 2) | 4);
        c->irq = false;
        for (int i = 0; i < 6; i++) outw(io, ((const u16 *)cdb)[i]);
    } else {
        if (d->lba48) {
            outb(io + 2, count >> 8);
            outb(io + 3, lba >> 24);
            outb(io + 4, lba >> 32);
            outb(io + 5, lba >> 40);
        }
        outb(io + 2, count);
        outb(io + 3, lba);
        outb(io + 4, lba >> 8);
        outb(io + 5, lba >> 16);
        outb(io + 7, cmd);
    }
    if (dma) {
        outb(c->bm, (write ? 0 : 8) | 1);
        bool ok = wait_hw(c->wq, c->irq || !(inb(c->bm + 2) & 1) || (inb(c->bm + 2) & 6), ms * NSEC_PER_MSEC, c->lost);
        u8 bs = inb(c->bm + 2);
        outb(c->bm, 0);
        outb(c->bm + 2, bs | 6);
        if (!ok) goto reset;
        if (!not_busy(c, 1000)) goto reset;
        return (bs & 2) || (inb(io + 7) & 0x21) ? -EIO : 0;
    }
    u16 *p = (u16 *)c->buf;
    for (u32 left = len; left;) {
        if (!wait_drq(c, ms)) return -EIO;
        u32 n = cdb ? inb(io + 4) | inb(io + 5) << 8 : 512;
        n = MIN(n, left);
        if (!n) return -EIO;
        for (u32 i = 0; i < n / 2; i++)
            if (write) outw(io, *p++);
            else *p++ = inw(io);
        left -= n;
        for (int i = 0; i < 4; i++) inb(c->ctl);
    }
    if (!not_busy(c, ms)) goto reset;
    return inb(io + 7) & 0x21 ? -EIO : 0;

reset:
    outb(c->ctl, 4);
    udelay(10);
    outb(c->ctl, 0);
    ksleep_ms(3);
    not_busy(c, 5000);
    return -EIO;
}

static int ide_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w) {
    struct ide_dev *d = bd->priv;
    struct ide_chan *c = d->c;
    u32 len = n * bd->sector_size;
    int e;
    mutex_lock(&c->lock);
    if (w) memcpy(c->buf, (void *)buf, len);
    if (d->atapi) {
        u8 p[12] = { 0xA8, 0, lba >> 24, lba >> 16, lba >> 8, lba, n >> 24, n >> 16, n >> 8, n };
        e = transfer(d, 0, 0, 0, len, false, p, 20000);
    } else
        e = transfer(d,
            d->dma ? (d->lba48 ? (w ? 0x35 : 0x25) : (w ? 0xCA : 0xC8))
                   : (d->lba48 ? (w ? 0x34 : 0x24) : (w ? 0x30 : 0x20)),
            lba, n, len, w, NULL, 20000);
    if (!w && !e) memcpy((void *)buf, c->buf, len);
    mutex_unlock(&c->lock);
    return e;
}

static int ide_flush(struct blkdev *bd) {
    struct ide_dev *d = bd->priv;
    mutex_lock(&d->c->lock);
    int e = transfer(d, d->lba48 ? 0xEA : 0xE7, 0, 0, 0, false, NULL, 30000);
    mutex_unlock(&d->c->lock);
    return e;
}

static void ide_cd_attach(void *arg) {
    struct ide_dev *d = arg;
    struct ide_chan *c = d->c;
    struct blkdev *bd = &d->bd;
    static int nc;
    int e = -EIO;
    u32 cap[2];
    for (int i = 0; i < 60 && e; i++) {
        u8 tur[12] = { 0 }, rc[12] = { 0x25 }, rs[12] = { 3, 0, 0, 0, 18 };
        mutex_lock(&c->lock);
        bool dma = d->dma;
        d->dma = false;
        e = transfer(d, 0, 0, 0, 0, false, tur, 5000) ?: transfer(d, 0, 0, 0, 8, false, rc, 5000);
        memcpy(cap, c->buf, 8);
        bool empty = e && !transfer(d, 0, 0, 0, 18, false, rs, 5000) && c->buf[12] == 0x3A;
        d->dma = dma;
        mutex_unlock(&c->lock);
        if (empty) return;
        if (e) ksleep_ms(i < 4 ? 20 : 300);
    }
    if (e) return;
    snprintf(bd->name, sizeof(bd->name), "cd%d", nc++);
    bd->sectors = (u64)__builtin_bswap32(cap[0]) + 1;
    bd->sector_size = 2048;
    bd->max_sectors = BUFSZ / 2048 - 1;
    bd->readonly = bd->removable = true;
    blkdev_register(bd);
}

static struct ide_dev *ide_identify_locked(struct ide_chan *c, int unit) {
    struct ide_dev t = { .c = c, .unit = unit };
    select(&t, 0);
    ksleep_ns(50000);
    u8 st = inb(c->io + 7);
    if (st == 0xff || !(st & 0x40)) {
        if (st == 0xff || st == 0) {
            if (inb(c->io + 4) != 0x14) return NULL;
        }
    }
    if (!not_busy(c, 2000)) return NULL;
    outb(c->io + 7, 0xEC);
    if (!inb(c->ctl)) return NULL;
    if (!wait_drq(c, 1000)) {
        if (inb(c->io + 4) != 0x14 || inb(c->io + 5) != 0xEB) return NULL;
        t.atapi = true;
        outb(c->io + 7, 0xA1);
        if (!wait_drq(c, 1000)) return NULL;
    }
    u16 id[256];
    for (int i = 0; i < 256; i++) id[i] = inw(c->io);
    struct ide_dev *d = kzalloc(sizeof(*d));
    struct blkdev *bd = &d->bd;
    *d = t;
    d->lba48 = !t.atapi && (id[83] & (1 << 10));
    d->dma = c->bm && (id[49] & 0x100);
    ata_string(bd->model, id + 27, 20);
    bd->priv = d;
    bd->rw = ide_rw;
    if (d->atapi) return d;
    bd->sectors = d->lba48 ? *(u64 *)(id + 100) : *(u32 *)(id + 60);
    bd->sector_size = 512;
    bd->max_sectors = 127;
    bd->flush = ide_flush;
    snprintf(bd->name, sizeof(bd->name), "sd%c", 'a' + next_sd++);
    return d;
}

static void ide_identify(struct ide_chan *c, int unit) {
    mutex_lock(&c->lock);  // the other unit may already be busy
    struct ide_dev *d = ide_identify_locked(c, unit);
    mutex_unlock(&c->lock);
    if (d && d->atapi) kthread_create(ide_cd_attach, d, "ide-cd");
    else if (d && d->bd.sectors) blkdev_register(&d->bd);  // reads the partition table, which takes the lock
}

static bool ide_probe(struct pci_dev *d) {
    if (d->class != 1 || d->subclass != 1) return false;
    pci_enable(d);
    for (int ch = 0; ch < 2; ch++) {
        bool native = d->progif >> (ch * 2) & 1;
        struct ide_chan *c = kzalloc(sizeof(*c));
        c->io = native && d->bar[ch * 2].base ? d->bar[ch * 2].base : ch ? 0x170 : 0x1F0;
        c->ctl = native && d->bar[ch * 2 + 1].base ? d->bar[ch * 2 + 1].base + 2 : ch ? 0x376 : 0x3F6;
        if (d->bar[4].io && d->bar[4].base) c->bm = d->bar[4].base + ch * 8;
        waitq_init(&c->wq);
        mutex_init(&c->lock);
        c->prd = dma_alloc(4096, &c->prd_phys);
        c->buf = dma_alloc(BUFSZ, &c->buf_phys);
        if (!c->prd || !c->buf) return true;
        if (inb(c->io + 7) == 0xff && inb(c->ctl) == 0xff) continue;
        if (native ? !pci_enable_irq(d, ide_irq, c, "ide") : irq_route_isa(14 + ch, ide_irq, c, "ide") < 0) c->lost = 4;
        outb(c->ctl, 0);
        ide_identify(c, 0);
        ide_identify(c, 1);
    }
    return true;
}

PCI_DRIVER("ide", ide_probe);
