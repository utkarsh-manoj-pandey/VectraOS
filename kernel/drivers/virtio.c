// SPDX-License-Identifier: GPL-3.0-or-later
// Virtio 1.x over PCI: transport, split virtqueues, and the block device.
#include "drivers.h"
#include "fs.h"

#define C8(o)  (*(volatile u8 *)(v->common + (o)))
#define C16(o) (*(volatile u16 *)(v->common + (o)))
#define C32(o) (*(volatile u32 *)(v->common + (o)))

bool virtio_start(struct virtio_dev *v, struct pci_dev *d, u64 wanted) {
    v->pci = d;
    pci_enable(d);
    int p = (pci_read16(d, 6) & 0x10) ? pci_read8(d, 0x34) & 0xFC : 0;
    for (int i = 0; i < 48 && p; i++, p = pci_read8(d, p + 1) & 0xFC) {
        if (pci_read8(d, p) != 9) continue;
        int type = pci_read8(d, p + 3), bar = pci_read8(d, p + 4);
        u32 off = pci_read32(d, p + 8);
        if (type < 1 || type > 4 || bar > 5) continue;
        u8 *m = pci_map_bar(d, bar);
        if (!m) continue;
        m += off;
        if (type == 1 && !v->common) v->common = m;
        if (type == 2 && !v->notify) {
            v->notify = m;
            v->notify_mult = pci_read32(d, p + 16);
        }
        if (type == 3 && !v->isr) v->isr = m;
        if (type == 4 && !v->cfg) v->cfg = m;
    }
    if (!v->common || !v->notify) return false;
    C8(20) = 0;
    for (int i = 0; i < 1000 && C8(20); i++) udelay(10);
    // acknowledge, driver
    C8(20) = 1;
    C8(20) = 3;
    C32(0) = 0;
    u64 f = C32(4);
    C32(0) = 1;
    f |= (u64)C32(4) << 32;
    if (!(f & (1UL << 32))) return false;
    v->features = f & (wanted | 1UL << 32);
    C32(8) = 0;
    C32(12) = (u32)v->features;
    C32(8) = 1;
    C32(12) = v->features >> 32;
    C8(20) = 11;
    if (!(C8(20) & 8)) {
        C8(20) = 128;
        return false;
    }
    C16(16) = 0xffff;  // no interrupt for configuration changes
    return true;
}

bool virtio_queue(struct virtio_dev *v, struct vq *q, int index, int max) {
    C16(22) = index;
    int n = C16(24);
    if (!n) return false;
    while (n > max) n >>= 1;
    C16(24) = n;
    u64 phys;
    size_t used = ALIGN_UP(n * 16 + 6 + n * 2, 4096);
    u8 *m = dma_alloc(used + 6 + n * 8, &phys);
    q->token = kzalloc(n * sizeof(void *));
    if (!m || !q->token) return false;
    q->index = index;
    q->size = q->nfree = n;
    q->free_head = 0;
    q->last_used = 0;
    q->desc = (void *)m;
    q->avail = (void *)(m + n * 16);
    q->used = (void *)(m + used);
    for (int i = 0; i < n; i++) q->desc[i].next = i + 1;
    q->doorbell = (volatile u16 *)(v->notify + C16(30) * v->notify_mult);
    *(volatile u32 *)(v->common + 32) = phys;
    *(volatile u32 *)(v->common + 36) = phys >> 32;
    phys += n * 16;
    *(volatile u32 *)(v->common + 40) = phys;
    *(volatile u32 *)(v->common + 44) = phys >> 32;
    phys += used - n * 16;
    *(volatile u32 *)(v->common + 48) = phys;
    *(volatile u32 *)(v->common + 52) = phys >> 32;
    C16(26) = 0;  // the one MSI-X vector we program
    C16(28) = 1;
    return true;
}

void virtio_ready(struct virtio_dev *v) { C8(20) = 15; }

bool vq_add(struct vq *q, const struct vbuf *b, int n, void *token) {
    if (q->nfree < n) return false;
    u16 head = q->free_head, i = head;
    for (int k = 0; k < n; k++) {
        q->desc[i].addr = b[k].phys;
        q->desc[i].len = b[k].len;
        q->desc[i].flags = (b[k].device_writes ? 2 : 0) | (k < n - 1 ? 1 : 0);
        if (k == n - 1) q->free_head = q->desc[i].next;
        i = q->desc[i].next;
    }
    q->nfree -= n;
    q->token[head] = token;
    q->avail[2 + q->avail[1] % q->size] = head;
    barrier();
    q->avail[1]++;
    return true;
}

void vq_kick(struct vq *q) {
    mfence();
    if (!(q->used[0] & 1)) *q->doorbell = q->index;
}

void *vq_pop(struct vq *q, u32 *len) {
    if (q->last_used == q->used[1]) return NULL;
    barrier();
    volatile u32 *e = (volatile u32 *)(q->used + 2) + (q->last_used % q->size) * 2;
    u16 head = e[0], i = head;
    int n = 1;
    if (len) *len = e[1];
    while (q->desc[i].flags & 1) {
        i = q->desc[i].next;
        n++;
    }
    q->desc[i].next = q->free_head;
    q->free_head = head;
    q->nfree += n;
    q->last_used++;
    return q->token[head];
}

// ---- block device -------------------------------------------------------------------------------
struct vblk_req {
    struct {
        u32 type, rsv;
        u64 sector;
    } h;
    u8 status;
    volatile bool done;
};

struct vblk {
    struct virtio_dev v;
    struct vq q;
    struct blkdev bd;
    struct waitq wq;
    struct vblk_req *req;
    u64 req_phys;
    u64 busy;
    int lost;
};

#define VBLK_REQS 16

static void vblk_reap(struct vblk *b) {
    u64 f = irq_save();
    struct vblk_req *r;
    while ((r = vq_pop(&b->q, NULL))) r->done = true;
    irq_restore(f);
}

static void vblk_irq(void *arg) {
    struct vblk *b = arg;
    if (b->v.isr) (void)*b->v.isr;
    vblk_reap(b);
    wake_all(&b->wq);
}

static int vblk_do(struct vblk *b, u32 type, u64 sector, u64 phys, u32 len) {
    int s;
    wait_event(b->wq, ~b->busy & ((1UL << VBLK_REQS) - 1));
    s = __builtin_ctzll(~b->busy);
    b->busy |= 1UL << s;
    struct vblk_req *r = &b->req[s];
    u64 rp = b->req_phys + s * sizeof(*r);
    r->h.type = type;
    r->h.rsv = 0;
    r->h.sector = sector;
    r->status = 0xff;
    r->done = false;
    struct vbuf v[3] = { { rp, 16, false }, { phys, len, type == 0 },
        { rp + offsetof(struct vblk_req, status), 1, true } };
    if (!len) v[1] = v[2];
    u64 f = irq_save();
    bool ok = vq_add(&b->q, v, len ? 3 : 2, r);
    if (ok) vq_kick(&b->q);
    irq_restore(f);
    if (ok) ok = wait_hw(b->wq, (vblk_reap(b), r->done), 30 * NSEC_PER_SEC, b->lost) && r->status == 0;
    // the device still owns the buffer
    if (r->done) {
        b->busy &= ~(1UL << s);
        wake_all(&b->wq);
    } else b->bd.dead = true;
    return ok ? 0 : -EIO;
}

static int vblk_rw(struct blkdev *bd, u64 lba, u32 n, u64 buf, bool w) {
    return vblk_do(bd->priv, w, lba, virt_to_phys((void *)buf), n * 512);
}

static int vblk_flush(struct blkdev *bd) { return vblk_do(bd->priv, 4, 0, 0, 0); }

static bool vblk_probe(struct pci_dev *d) {
    static int n;
    if (d->vendor != 0x1AF4 || (d->device != 0x1001 && d->device != 0x1042)) return false;
    struct vblk *b = kzalloc(sizeof(*b));
    if (!b || !virtio_start(&b->v, d, 1UL << 5 | 1UL << 9) || !virtio_queue(&b->v, &b->q, 0, 128)) {
        kfree(b);
        return false;
    }
    waitq_init(&b->wq);
    b->req = dma_alloc(VBLK_REQS * sizeof(struct vblk_req), &b->req_phys);
    if (!pci_enable_irq(d, vblk_irq, b, "virtio-blk")) b->lost = 4;
    virtio_ready(&b->v);
    struct blkdev *bd = &b->bd;
    snprintf(bd->name, sizeof(bd->name), "vd%c", 'a' + n++);
    strlcpy(bd->model, "Virtual disk", sizeof(bd->model));
    bd->sectors = *(volatile u32 *)b->v.cfg | (u64) * (volatile u32 *)(b->v.cfg + 4) << 32;
    bd->sector_size = 512;
    bd->max_sectors = 1024;
    bd->readonly = b->v.features & (1 << 5);
    bd->rw = vblk_rw;
    if (b->v.features & (1 << 9)) bd->flush = vblk_flush;
    bd->priv = b;
    blkdev_register(bd);
    return true;
}

PCI_DRIVER("virtio-blk", vblk_probe);
