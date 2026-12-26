// SPDX-License-Identifier: GPL-3.0-or-later
// NVMe solid state drives: one admin and one I/O queue, up to 64 commands in flight.
#include "drivers.h"
#include "fs.h"

struct nvme_sqe {
    u32 cdw0, nsid, r[2];
    u64 mptr, prp1, prp2;
    u32 cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
};

struct nvme_cqe {
    u32 result, rsv;
    u16 sqhd, sqid, cid;
    volatile u16 status;
};

struct nvme_req {
    volatile bool done;
    bool busy;
    u16 status;
    u32 result;
    u64 *prp;
    u64 prp_phys;
};

struct nvme_queue {
    struct nvme_sqe *sq;
    struct nvme_cqe *cq;
    u64 sq_phys, cq_phys;
    volatile u32 *sqdb, *cqdb;
    int size, tail, head, phase, depth;
    struct nvme_req req[64];
};

struct nvme {
    volatile u32 *r;
    struct pci_dev *pci;
    struct nvme_queue adm, io;
    struct waitq wq;
    int lost, no;
    u32 max_bytes;
    bool dead;
    char model[41];
};

struct nvme_ns {
    struct nvme *n;
    u32 id;
    struct blkdev bd;
};

static void reap(struct nvme *n, struct nvme_queue *q) {
    u64 f = irq_save();
    bool any = false;
    while (q->cq && (q->cq[q->head].status & 1) == q->phase) {
        barrier();
        struct nvme_cqe *c = &q->cq[q->head];
        if (c->cid < 64) {
            q->req[c->cid].status = c->status >> 1;
            q->req[c->cid].result = c->result;
            q->req[c->cid].done = true;
        }
        if (++q->head == q->size) {
            q->head = 0;
            q->phase ^= 1;
        }
        any = true;
    }
    if (any) *q->cqdb = q->head;
    irq_restore(f);
}

static void nvme_irq(void *a) {
    struct nvme *n = a;
    reap(n, &n->adm);
    reap(n, &n->io);
    wake_all(&n->wq);
}

static bool queue_alloc(struct nvme *n, struct nvme_queue *q, int id, int size, int depth, int stride) {
    q->sq = dma_alloc(size * 64, &q->sq_phys);
    q->cq = dma_alloc(size * 16, &q->cq_phys);
    if (!q->sq || !q->cq) return false;
    q->size = size;
    q->phase = 1;
    q->tail = q->head = 0;
    q->depth = depth;
    q->sqdb = (void *)((u8 *)n->r + 0x1000 + (2 * id) * stride);
    q->cqdb = (void *)((u8 *)n->r + 0x1000 + (2 * id + 1) * stride);
    for (int i = 0; i < depth && id; i++)
        if (!(q->req[i].prp = dma_alloc(4096, &q->req[i].prp_phys))) return false;
    return true;
}

static int slot_get(struct nvme_queue *q) {
    for (int i = 0; i < q->depth; i++)
        if (!q->req[i].busy) {
            q->req[i].busy = true;
            return i;
        }
    return -1;
}

static int nvme_cmd(struct nvme *n, struct nvme_queue *q, struct nvme_sqe *c, u64 phys, u32 len, u32 *result) {
    int s = -1;
    if (n->dead) return -EIO;
    wait_event(n->wq, (s = slot_get(q)) >= 0);
    struct nvme_req *r = &q->req[s];
    c->cdw0 |= s << 16;
    c->prp1 = phys;
    c->prp2 = 0;
    u64 end = phys + len, p = (phys & ~4095UL) + 4096;
    if (end > p + 4096) {
        int k = 0;
        c->prp2 = r->prp_phys;
        for (; p < end; p += 4096) r->prp[k++] = p;
    } else if (end > p) c->prp2 = p;
    r->done = false;
    u64 f = irq_save();
    q->sq[q->tail] = *c;
    if (++q->tail == q->size) q->tail = 0;
    mfence();
    *q->sqdb = q->tail;
    irq_restore(f);
    if (!wait_hw(n->wq, (reap(n, q), r->done), 30 * NSEC_PER_SEC, n->lost)) {
        kprintf("nvme%d: command timed out\n", n->no);
        n->dead = true;
        return -EIO;
    }
    if (result) *result = r->result;
    int st = r->status;
    r->busy = false;
    wake_all(&n->wq);
    return st ? -EIO : 0;
}

static int nvme_rw(struct blkdev *bd, u64 lba, u32 cnt, u64 buf, bool w) {
    struct nvme_ns *ns = bd->priv;
    struct nvme_sqe c = { .cdw0 = w ? 1 : 2, .nsid = ns->id, .cdw10 = lba, .cdw11 = lba >> 32, .cdw12 = cnt - 1 };
    return nvme_cmd(ns->n, &ns->n->io, &c, virt_to_phys((void *)buf), cnt * bd->sector_size, NULL);
}

static int nvme_flush(struct blkdev *bd) {
    struct nvme_ns *ns = bd->priv;
    struct nvme_sqe c = { .cdw0 = 0, .nsid = ns->id };
    return nvme_cmd(ns->n, &ns->n->io, &c, 0, 0, NULL);
}

static void nvme_shutdown(void *a) {  // tells the drive to save its state before the power goes
    struct nvme *n = a;
    n->r[5] = (n->r[5] & ~0xC000u) | 0x4000;
    for (int i = 0; i < 2000 && (n->r[7] & 12) != 8; i++) udelay(1000);
}

static bool nvme_probe(struct pci_dev *d) {
    static int count;
    u32 v;
    if (d->class != 1 || d->subclass != 8 || d->progif != 2) return false;
    pci_enable(d);
    struct nvme *n = kzalloc(sizeof(*n));
    if (!n || !(n->r = pci_map_bar(d, 0))) return false;
    waitq_init(&n->wq);
    n->pci = d;
    n->no = count++;
    u64 cap = n->r[0] | (u64)n->r[1] << 32;
    int stride = 4 << ((cap >> 32) & 15), tmo = MAX((int)((cap >> 24) & 255), 2) * 500;
    n->r[5] &= ~1u;
    for (int i = 0; i < tmo && (n->r[7] & 1); i++) ksleep_ms(1);
    if (!queue_alloc(n, &n->adm, 0, 32, 1, stride)) return false;
    n->r[9] = 31 << 16 | 31;
    n->r[10] = n->adm.sq_phys;
    n->r[11] = n->adm.sq_phys >> 32;
    n->r[12] = n->adm.cq_phys;
    n->r[13] = n->adm.cq_phys >> 32;
    n->r[5] = 4 << 20 | 6 << 16 | 1;
    for (int i = 0; i < tmo && !(n->r[7] & 1); i++) ksleep_ms(1);
    if (!(n->r[7] & 1) || (n->r[7] & 2)) {
        kprintf("nvme%d: controller does not start (status %x)\n", n->no, n->r[7]);
        return false;
    }
    if (!pci_enable_irq(d, nvme_irq, n, "nvme")) n->lost = 4;
    u64 phys;
    u8 *id = dma_alloc(4096, &phys);
    struct nvme_sqe c = { .cdw0 = 6, .cdw10 = 1 };
    if (nvme_cmd(n, &n->adm, &c, phys, 4096, NULL)) return false;
    memcpy(n->model, id + 24, 40);
    for (int i = 39; i >= 0 && n->model[i] == ' '; i--) n->model[i] = 0;
    u32 nn = *(u32 *)(id + 516);
    n->max_bytes = id[77] && id[77] < 9 ? MIN(4096u << id[77], 1u << 20) : 1u << 20;
    c = (struct nvme_sqe){ .cdw0 = 9, .cdw10 = 7, .cdw11 = 0 };  // one submission and one completion queue
    nvme_cmd(n, &n->adm, &c, 0, 0, &v);
    int size = MIN((int)(cap & 0xffff) + 1, 128);
    if (!queue_alloc(n, &n->io, 1, size, MIN(size - 1, 32), stride)) return false;
    c = (struct nvme_sqe){ .cdw0 = 5, .cdw10 = (size - 1) << 16 | 1, .cdw11 = 3 };
    if (nvme_cmd(n, &n->adm, &c, n->io.cq_phys, 0, NULL)) return false;
    c = (struct nvme_sqe){ .cdw0 = 1, .cdw10 = (size - 1) << 16 | 1, .cdw11 = 1 << 16 | 1 };
    if (nvme_cmd(n, &n->adm, &c, n->io.sq_phys, 0, NULL)) return false;
    at_shutdown(nvme_shutdown, n);
    for (u32 i = 1; i <= MIN(nn, 16u); i++) {
        c = (struct nvme_sqe){ .cdw0 = 6, .nsid = i, .cdw10 = 0 };
        if (nvme_cmd(n, &n->adm, &c, phys, 4096, NULL) || !*(u64 *)id) continue;
        u32 fmt = *(u32 *)(id + 128 + 4 * (id[26] & 15)), sh = (fmt >> 16) & 255;
        if (sh < 9 || sh > 12 || (fmt & 0xffff)) {
            kprintf("nvme%dn%u: unsupported format\n", n->no, i);
            continue;
        }
        struct nvme_ns *ns = kzalloc(sizeof(*ns));
        struct blkdev *bd = &ns->bd;
        ns->n = n;
        ns->id = i;
        snprintf(bd->name, sizeof(bd->name), "nvme%dn%u", n->no, i);
        strlcpy(bd->model, n->model, sizeof(bd->model));
        bd->sectors = *(u64 *)id;
        bd->sector_size = 1u << sh;
        bd->max_sectors = n->max_bytes >> sh;
        bd->rw = nvme_rw;
        bd->flush = nvme_flush;
        bd->priv = ns;
        blkdev_register(bd);
    }
    dma_free(id, 4096);
    return true;
}

PCI_DRIVER("nvme", nvme_probe);
