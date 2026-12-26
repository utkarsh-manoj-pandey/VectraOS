// SPDX-License-Identifier: GPL-3.0-or-later
// USB sticks, disks, card readers and optical drives: SCSI commands over the bulk-only transport.
#include "usb.h"

struct msc;

struct lun {
    struct msc *m;
    struct blkdev *bd;
    int no;
    u8 type;
    bool slot, wp;
};

struct msc {
    struct usb_dev *d;
    struct mutex lock;
    u8 in, out;
    int ifn, nlun;
    u32 tag, max, bounce_len;
    u8 *cbw, *bounce;
    u64 cbwp, bouncep;
    u8 sense[3];
    struct lun lun[8];
    struct list link;
};

static struct list mscs = LIST_INIT(mscs);
// sr8 and up, so that names never collide with SATA drives
extern int next_sd;
static int next_cd = 8;

static void recover(struct msc *m) {
    usb_control(m->d, 0x21, 0xFF, 0, m->ifn, NULL, 0);
    usb_clear_halt(m->d, m->in);
    usb_clear_halt(m->d, m->out);
}

// bytes moved, -EREMOTEIO when the device reports a failure
static int bot(struct msc *m, int lun, const u8 *cmd, int clen, u64 phys, u32 len, bool in, int ms) {
    u32 *c = (u32 *)m->cbw;
    int r, moved = 0;
    memset(c, 0, 32);
    c[0] = 0x43425355;
    c[1] = ++m->tag;
    c[2] = len;
    m->cbw[12] = in ? 0x80 : 0;
    m->cbw[13] = lun;
    m->cbw[14] = clen;
    memcpy(m->cbw + 15, cmd, clen);
    r = usb_bulk(m->d, m->out, m->cbwp, 31, 5000);
    if (r != 31) {
        if (r != -ENODEV) recover(m);
        return r == -ENODEV ? r : -EIO;
    }
    if (len) {
        r = usb_bulk(m->d, in ? m->in : m->out, phys, len, ms);
        if (r == -EPIPE) usb_clear_halt(m->d, in ? m->in : m->out);  // the status tells what went wrong
        else if (r < 0) {
            if (r != -ENODEV) recover(m);
            return r;
        } else moved = r;
    }
    u32 *s = (u32 *)(m->cbw + 64);
    u64 sp = m->cbwp + 64;
    for (int t = 0; t < 3; t++) {
        r = usb_bulk(m->d, m->in, sp, 13, ms);
        // some devices end the data with an extra empty packet
        if (r == -EPIPE) usb_clear_halt(m->d, m->in);
        else if (r) break;
    }
    if (r == -ENODEV) return r;
    if (r != 13 || s[0] != 0x53425355 || s[1] != m->tag || m->cbw[64 + 12] > 1) {
        recover(m);
        return -EIO;
    }
    return m->cbw[64 + 12] ? -EREMOTEIO : moved;
}

static int scsi(struct msc *m, int lun, const u8 *cmd, int clen, u64 phys, u32 len, bool in, int ms) {
    int r = bot(m, lun, cmd, clen, phys, len, in, ms);
    m->sense[0] = 0;
    if (r != -EREMOTEIO) return r;
    int q = bot(m, lun, (u8[6]){ 3, 0, 0, 0, 18 }, 6, m->cbwp + 128, 18, true, 5000);
    if (q >= 13) {
        m->sense[0] = m->cbw[128 + 2] & 15;
        m->sense[1] = m->cbw[128 + 12];
        m->sense[2] = m->cbw[128 + 13];
    }
    return m->sense[0] == 2 && m->sense[1] == 0x3A ? -ENOMEDIUM : r;
}

static int msc_rw(struct blkdev *bd, u64 lba, u32 count, u64 buf, bool write) {
    struct lun *l = bd->priv;
    struct msc *m = l->m;
    u32 len = count * bd->sector_size;
    int r = -ENODEV;
    mutex_lock(&m->lock);
    if (!m->d || l->bd != bd) goto out;
    u64 phys = virt_to_phys((void *)buf);
    bool via = !m->d->hc->dma64 && phys + len > 1UL << 32;
    if (via) {
        if (len > m->bounce_len) goto out;
        if (write) memcpy(m->bounce, (void *)buf, len);
        phys = m->bouncep;
    }
    u8 c[16] = { 0 };
    int n = 10;
    if (lba + count <= 0xffffffff) {
        c[0] = write ? 0x2A : 0x28;
        for (int i = 0; i < 4; i++) c[2 + i] = lba >> (24 - i * 8);
        c[7] = count >> 8;
        c[8] = count;
    } else {
        n = 16;
        c[0] = write ? 0x8A : 0x88;
        for (int i = 0; i < 8; i++) c[2 + i] = lba >> (56 - i * 8);
        for (int i = 0; i < 4; i++) c[10 + i] = count >> (24 - i * 8);
    }
    r = scsi(m, l->no, c, n, phys, len, !write, 30000);
    if (r == (int)len) {
        r = 0;
        if (via && !write) memcpy((void *)buf, m->bounce, len);
    } else if (r >= 0) r = -EIO;
    if (r == -ENOMEDIUM || r == -ENODEV) bd->dead = true;

out:
    mutex_unlock(&m->lock);
    return r;
}

static int msc_flush(struct blkdev *bd) {
    struct lun *l = bd->priv;
    struct msc *m = l->m;
    int r = 0;
    mutex_lock(&m->lock);
    if (m->d && l->bd == bd) r = scsi(m, l->no, (u8[10]){ 0x35 }, 10, 0, 0, false, 30000);
    mutex_unlock(&m->lock);
    return r == -ENODEV || r == -EIO ? -EIO : 0;  // devices without a cache reject the command
}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void lun_free(struct blkdev *bd) { kfree(bd); }
// Looks whether a medium is present and registers the disk. Called from the USB thread.
static bool lun_scan(struct msc *m, struct lun *l, bool first) {
    u8 *b = m->cbw + 256;
    u64 bp = m->cbwp + 256;
    int r = -EIO, cap = 0;
    mutex_lock(&m->lock);
    for (int t = 0; t < (first ? 40 : 2); t++) {  // disks need time to spin up
        r = scsi(m, l->no, (u8[6]){ 0 }, 6, 0, 0, false, 5000);
        if (r >= 0 || r == -ENODEV || r == -ENOMEDIUM) break;
        if (first) ksleep_ms(m->sense[0] == 6 ? 5 : 100);
    }
    if (r < 0) goto none;
    if ((r = scsi(m, l->no, (u8[10]){ 0x25 }, 10, bp, 8, true, 5000)) < 8) goto none;
    cap = 1;
    u64 last = be32(b);
    u32 ss = be32(b + 4);
    if (last == 0xffffffff && scsi(m, l->no, (u8[16]){ 0x9E, 0x10, [13] = 32 }, 16, bp, 32, true, 5000) >= 12) {
        last = (u64)be32(b) << 32 | be32(b + 4);
        ss = be32(b + 8);
    }
    if (ss < 512 || ss > 4096 || (ss & (ss - 1))) goto none;
    bool wp = l->type == 5;
    if (!wp && scsi(m, l->no, (u8[6]){ 0x1A, 0, 0x3F, 0, 192 }, 6, bp, 192, true, 5000) >= 4) wp = b[2] & 0x80;
    char id[48] = "";
    int n = 0;
    if (scsi(m, l->no, (u8[6]){ 0x12, 0, 0, 0, 36 }, 6, bp, 36, true, 5000) >= 36)
        for (int i = 8; i < 32; i++) {
            char ch = b[i];
            if (ch < 32 || ch > 126) ch = ' ';
            if (ch != ' ' || (n && id[n - 1] != ' ')) id[n++] = ch;
        }
    while (n && id[n - 1] == ' ') n--;
    id[n] = 0;
    struct blkdev *bd = kzalloc(sizeof(*bd));
    if (!bd) goto none;
    if (l->type == 5) snprintf(bd->name, sizeof(bd->name), "sr%d", next_cd++);
    else snprintf(bd->name, sizeof(bd->name), next_sd < 26 ? "sd%c" : "sda%c", 'a' + next_sd % 26), next_sd++;
    strlcpy(bd->model, *id ? id : m->d->name, sizeof(bd->model));
    bd->sectors = last + 1;
    bd->sector_size = ss;
    bd->readonly = wp;
    bd->removable = true;
    bd->rw = msc_rw;
    bd->flush = msc_flush;
    bd->priv = l;
    bd->free = lun_free;
    bd->max_sectors = m->max / ss;
    l->bd = bd;
    mutex_unlock(&m->lock);
    blkdev_register(bd);
    return true;

none:
    if (cap || r != -ENOMEDIUM) l->slot = l->slot || !first;
    else l->slot = true;
    mutex_unlock(&m->lock);
    return false;
}

static void lun_gone(struct lun *l) {
    struct blkdev *bd = l->bd;
    if (!bd) return;
    bd->opens++;  // keeps it until the end of this function
    blkdev_unregister(bd);
    // waits for a transfer in progress
    mutex_lock(&l->m->lock);
    l->bd = NULL;
    mutex_unlock(&l->m->lock);
    // still mounted or open: every access fails from now on
    bd->opens--;
    blkdev_put(bd);
}

bool msc_poll(void) {
    static u64 next;
    struct msc *m;
    bool any = false;
    list_for_each(m, &mscs, link) for (int i = 0; i < m->nlun; i++) if (m->lun[i].slot) any = true;
    if (!any || now_ns() < next) return any;
    list_for_each(m, &mscs, link) for (int i = 0; i < m->nlun; i++) {
        struct lun *l = &m->lun[i];
        if (!l->slot) continue;
        if (l->bd) {  // still there?
            mutex_lock(&m->lock);
            int r = m->d ? scsi(m, l->no, (u8[6]){ 0 }, 6, 0, 0, false, 5000) : -ENODEV;
            bool changed = m->sense[0] == 6 && m->sense[1] == 0x28;
            mutex_unlock(&m->lock);
            if (r == -ENOMEDIUM || changed || l->bd->dead) lun_gone(l);
        }
        if (!l->bd) lun_scan(m, l, false);
    }
    next = now_ns() + 2 * NSEC_PER_SEC;
    return true;
}

static void msc_remove(void *a) {
    struct msc *m = a;
    bool busy = false;
    list_del(&m->link);
    for (int i = 0; i < m->nlun; i++) {
        busy |= m->lun[i].bd && blkdev_busy(m->lun[i].bd);
        lun_gone(&m->lun[i]);
    }
    mutex_lock(&m->lock);
    m->d = NULL;
    mutex_unlock(&m->lock);
    dma_free(m->cbw, 4096);
    if (m->bounce) dma_free(m->bounce, m->bounce_len);
    if (!busy) kfree(m);
}

bool msc_probe(struct usb_dev *d, struct usb_if *i) {
    if (i->proto != 0x50 || (i->sub != 6 && i->sub != 5 && i->sub != 2)) return false;
    struct msc *m = kzalloc(sizeof(*m));
    u8 max = 0;
    if (!m) return false;
    for (int k = 0; k < i->neps; k++)
        if ((i->ep[k].attr & 3) == 2) {
            if (i->ep[k].addr & 0x80) m->in = i->ep[k].addr;
            else m->out = i->ep[k].addr;
        }
    // only for controllers that cannot reach all memory
    m->max = d->speed >= USB_SUPER ? 512 * KB : 120 * KB;
    m->bounce_len = d->hc->dma64 ? 0 : 512 * KB;
    if (!m->in || !m->out || usb_use(d, i) || !(m->cbw = dma_alloc(4096, &m->cbwp))) {
        kfree(m);
        return false;
    }
    if (m->bounce_len && !(m->bounce = dma_alloc(m->bounce_len, &m->bouncep))) {
        dma_free(m->cbw, 4096);
        kfree(m);
        return false;
    }
    m->d = d;
    m->ifn = i->num;
    mutex_init(&m->lock);
    if (usb_control(d, 0xA1, 0xFE, 0, i->num, &max, 1) < 1) max = 0;
    m->nlun = MIN((max & 15) + 1, 8);
    list_add_tail(&mscs, &m->link);
    usb_func_add(d, msc_remove, m);
    for (int k = 0; k < m->nlun; k++) {
        struct lun *l = &m->lun[k];
        l->m = m;
        l->no = k;
        mutex_lock(&m->lock);
        int r = scsi(m, k, (u8[6]){ 0x12, 0, 0, 0, 36 }, 6, m->cbwp + 256, 36, true, 5000);
        u8 t = m->cbw[256] & 31;
        mutex_unlock(&m->lock);
        if (r == -ENODEV) break;
        if (r < 5 || (t != 0 && t != 5 && t != 7 && t != 14)) continue;
        l->type = t;
        lun_scan(m, l, true);
    }
    return true;
}
