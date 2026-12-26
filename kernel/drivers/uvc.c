// SPDX-License-Identifier: GPL-3.0-or-later
// USB cameras (USB Video Class 1.0 to 1.5): /dev/video0, /dev/video1 and so on. The light of a camera is on only
// between VXCAM_START and VXCAM_STOP or close().
#include "usb.h"
#include "sched.h"

enum { URBS = 6, PACKETS = 32, PICS = 3, BIGGEST = 32 << 20 };
enum { SET_CUR = 1, GET_CUR = 0x81, GET_MIN, GET_MAX, GET_RES, GET_DEF = 0x87, PROBE = 0x100, COMMIT = 0x200 };

// one size in one format, with the numbers that the camera has for them
struct shape {
    struct vx_cam_mode m;
    u8 format, frame;
    u32 interval, size;
};

struct pic {
    u8 *d;
    u32 n, seq;
    u64 time;
    bool bad;
};

struct cam {
    struct usb_dev *d;
    struct mutex lock;
    struct waitq wq;
    char name[64];
    int no, vc, vs;
    u16 version;
    bool open, on, bulk;
    // numbers and abilities of the picture processor and of the lens
    u8 unit, lens;
    u32 unit_can, lens_can;
    struct shape s[64];
    int ns, cur;
    u8 ep;
    struct {
        struct urb u;
        u8 *b;
        u32 len;
        struct urb_iso iso[PACKETS];
    } r[URBS];
    int running;
    // one is filled, one is the last whole one, one may be read
    struct pic p[PICS];
    u32 room, seq, seen;
    int fill, ready, reading, fid, broken;
};

static u32 get32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static int get16(const u8 *p) { return p[0] | p[1] << 8; }

// ---- putting the pictures together, in interrupt context ----------------------------------------
static void picture_done(struct cam *c) {
    struct pic *p = &c->p[c->fill];
    struct shape *s = &c->s[c->cur];
    bool whole =
        !p->bad && (s->m.format == VX_CAM_JPEG ? p->n > 100 && p->d[0] == 0xFF && p->d[1] == 0xD8 : p->n >= s->size);
    if (whole || (++c->broken > 5 && p->n > 1000)) {  // damaged ones only when nothing better comes
        if (whole) c->broken = 0;
        p->seq = ++c->seq;
        p->time = now_ns();
        p->bad = !whole;
        c->ready = c->fill;
        for (c->fill = 0; c->fill == c->ready || c->fill == c->reading;) c->fill++;
        wake_all(&c->wq);
    }
    c->p[c->fill].n = 0;
    c->p[c->fill].bad = false;
}

static void payload(struct cam *c, const u8 *b, u32 n) {  // every packet begins with a small header
    if (n < 2 || b[0] < 2 || b[0] > n) return;
    // the next picture begins, and the end of the last one was lost
    if (c->fid != (b[1] & 1) && c->p[c->fill].n) picture_done(c);
    c->fid = b[1] & 1;
    struct pic *p = &c->p[c->fill];
    u32 k = n - b[0];
    if (b[1] & 0x40) p->bad = true;
    if (k > c->room - p->n) {
        k = c->room - p->n;
        p->bad = true;
    }
    memcpy(p->d + p->n, b + b[0], k);
    p->n += k;
    if (b[1] & 2 && p->n) picture_done(c);
}

static void arrived(struct urb *u) {
    struct cam *c = u->ctx;
    int k = 0;
    while (&c->r[k].u != u) k++;
    if (c->on && !u->status) {
        for (int i = 0; i < u->niso; i++) {
            if (u->iso[i].status) c->p[c->fill].bad = true;
            payload(c, c->r[k].b + u->iso[i].off, u->iso[i].actual);
        }
        if (!u->niso) payload(c, c->r[k].b, u->actual);
        if (!usb_submit(u)) return;
    }
    c->running--;
    wake_all(&c->wq);
}

// ---- starting and stopping ----------------------------------------------------------------------
static bool find(struct cam *c, int alt, struct usb_if *o) {
    for (int n = 0; usb_iface(c->d, n, o); n++)
        if (o->num == c->vs && o->alt == alt) return true;
    return false;
}

static void stop(struct cam *c) {
    struct usb_if i;
    if (!c->r[0].b && !c->p[0].d) return;
    if (c->on) hotplug_in_use(HP_CAMERAS, -1);
    c->on = false;
    if (c->d) {
        usb_cancel(c->d, c->ep);
        if (c->bulk) usb_clear_halt(c->d, c->ep);
        if (find(c, 0, &i)) usb_use(c->d, &i);
    }
    for (int k = 0; k < URBS; k++)
        if (c->r[k].b) {
            dma_free(c->r[k].b, c->r[k].len);
            c->r[k].b = NULL;
        }
    for (int k = 0; k < PICS; k++) {
        vfree(c->p[k].d);
        c->p[k].d = NULL;
    }
    wake_all(&c->wq);
}

static u32 capacity(struct usb_dev *d, const struct usb_ep *e) {  // bytes per interval
    u32 mps = e->maxpkt & 0x7ff;
    if (d->speed >= USB_SUPER) return e->bytes ? e->bytes : mps * (e->burst + 1) * (e->mult + 1);
    return d->speed == USB_HIGH ? mps * ((e->maxpkt >> 11 & 3) + 1) : mps;
}

static int start(struct cam *c, int k) {
    struct usb_dev *d = c->d;
    struct shape *s = &c->s[k];
    u8 b[48] = { 1 };
    int len = c->version >= 0x150 ? 48 : c->version >= 0x110 ? 34 : 26, r;
    struct usb_if i, use;
    struct usb_ep e = { 0 };
    stop(c);
    // propose, listen to the answer, accept it
    b[2] = s->format;
    b[3] = s->frame;
    for (int n = 0; n < 4; n++) b[4 + n] = s->interval >> n * 8;
    if ((r = usb_control(d, 0x21, SET_CUR, PROBE, c->vs, b, len)) < 0) return r;
    if ((r = usb_control(d, 0xA1, GET_CUR, PROBE, c->vs, b, len)) < 26) return r < 0 ? r : -EIO;
    if ((r = usb_control(d, 0x21, SET_CUR, COMMIT, c->vs, b, MIN(r, len))) < 0) return r;
    u32 size = get32(b + 18), want = get32(b + 22), have = 0;
    // the narrowest channel that is wide enough
    for (int n = 0; usb_iface(d, n, &i); n++)
        for (int q = 0; i.num == c->vs && q < i.neps; q++) {
            int type = i.ep[q].attr & 3;
            u32 can = type == 1 ? capacity(d, &i.ep[q]) : want;
            if (!(i.ep[q].addr & 0x80) || (type != 1 && type != 2)) continue;
            if (!have || (have < want ? can > have : can >= want && can < have)) {
                use = i;
                e = i.ep[q];
                have = can;
            }
        }
    if (!have) return -ENXIO;
    c->bulk = (e.attr & 3) == 2;
    c->ep = e.addr;
    c->cur = k;
    c->room = MAX(s->size, size && size <= BIGGEST ? size : 0);
    for (int n = 0; n < PICS; n++) {
        c->p[n] = (struct pic){ .d = vmalloc(c->room) };
        if (!c->p[n].d) {
            stop(c);
            return -ENOMEM;
        }
    }
    int packets = c->bulk ? 0 : CLAMP((int)(131072 / have), 4, PACKETS);
    u32 mps = e.maxpkt & 0x7ff;
    u32 bytes = c->bulk ? DIV_ROUND_UP(CLAMP(want, 512u, 262144u), mps) * mps
        : have > 32768  ? (packets + 1) * 65536
                        : packets * have + (packets * have / 65536 + 2) * have;
    for (int n = 0; n < URBS; n++) {
        struct urb *u = &c->r[n].u;
        memset(u, 0, sizeof(*u));
        if (!(c->r[n].b = dma_alloc(c->r[n].len = bytes, &u->phys))) {
            stop(c);
            return -ENOMEM;
        }
        u->dev = d;
        u->ep = e.addr;
        u->len = bytes;
        u->complete = arrived;
        u->ctx = c;
        u->niso = packets;
        u->iso = c->r[n].iso;
        u32 at = 0;
        for (int q = 0; q < packets; q++, at += have) {  // the controller cannot cross a border of 64 KB
            u32 left = 65536 - (u32)((u->phys + at) & 65535);
            if (left < have) at += left;
            c->r[n].iso[q] = (struct urb_iso){ .off = at, .len = have };
        }
    }
    // too much for this port together with the others
    if ((r = usb_use(d, &use))) {
        stop(c);
        return r == -EIO ? -ENOSPC : r;
    }
    c->fill = 0;
    c->ready = c->reading = -1;
    c->fid = -1;
    c->seq = c->seen = 0;
    c->broken = 0;
    c->running = 0;
    c->on = true;
    hotplug_in_use(HP_CAMERAS, 1);
    for (int n = 0; n < URBS; n++)
        if (!usb_submit(&c->r[n].u)) c->running++;
    return c->running ? 0 : -EIO;
}

// ---- brightness, focus and so on ----------------------------------------------------------------
static const struct {
    bool lens;
    u8 bit, sel, size;
    bool sign;
} CTL[VX_CAM_CONTROLS] = { [VX_CAM_BRIGHTNESS] = { 0, 0, 2, 2, true },
    [VX_CAM_CONTRAST] = { 0, 1, 3, 2 },
    [VX_CAM_SATURATION] = { 0, 3, 7, 2 },
    [VX_CAM_HUE] = { 0, 2, 6, 2, true },
    [VX_CAM_SHARPNESS] = { 0, 4, 8, 2 },
    [VX_CAM_GAMMA] = { 0, 5, 9, 2 },
    [VX_CAM_BACKLIGHT] = { 0, 8, 1, 2 },
    [VX_CAM_GAIN] = { 0, 9, 4, 2 },
    [VX_CAM_FLICKER] = { 0, 10, 5, 1 },
    [VX_CAM_WHITE_AUTO] = { 0, 12, 11, 1 },
    [VX_CAM_WHITE] = { 0, 6, 10, 2 },
    [VX_CAM_EXPOSURE_AUTO] = { 1, 1, 2, 1 },
    [VX_CAM_EXPOSURE] = { 1, 3, 4, 4 },
    [VX_CAM_FOCUS_AUTO] = { 1, 17, 8, 1 },
    [VX_CAM_FOCUS] = { 1, 5, 6, 2 },
    [VX_CAM_ZOOM] = { 1, 9, 11, 2 } };

static bool can(struct cam *c, u32 id) {
    return (CTL[id].lens ? c->lens && c->lens_can >> CTL[id].bit & 1 : c->unit && c->unit_can >> CTL[id].bit & 1);
}

static int ask(struct cam *c, u32 id, int req, s32 *v) {
    u8 b[4] = { *v, *v >> 8, *v >> 16, *v >> 24 };
    int n = CTL[id].size,
        r = usb_control(c->d, req & 0x80 ? 0xA1 : 0x21, req, CTL[id].sel << 8,
            (CTL[id].lens ? c->lens : c->unit) << 8 | c->vc, b, n);
    if (r < 0) return r;
    if (req & 0x80) *v = n == 1 ? b[0] : n == 2 ? (CTL[id].sign ? (s16)get16(b) : get16(b)) : (s32)get32(b);
    return 0;
}

static int control_get(struct cam *c, struct vx_cam_control *k) {
    if (k->id >= VX_CAM_CONTROLS || !can(c, k->id)) return -EINVAL;
    k->min = 0;
    k->max = k->id == VX_CAM_FLICKER ? 2 : 1;
    k->step = 1;
    k->def = k->value = 0;
    if (CTL[k->id].size > 1) {
        ask(c, k->id, GET_MIN, &k->min);
        ask(c, k->id, GET_MAX, &k->max);
        ask(c, k->id, GET_RES, &k->step);
    }
    ask(c, k->id, GET_DEF, &k->def);
    int r = ask(c, k->id, GET_CUR, &k->value);
    // 1 manual, 2 automatic, 4 only the time is set, 8 only the opening
    if (k->id == VX_CAM_EXPOSURE_AUTO) {
        k->def = !!(k->def & 10);
        k->value = !!(k->value & 10);
    }
    return r;
}

static int control_set(struct cam *c, struct vx_cam_control *k) {
    if (k->id >= VX_CAM_CONTROLS || !can(c, k->id)) return -EINVAL;
    s32 v = k->value, modes = 0;
    if (k->id == VX_CAM_EXPOSURE_AUTO) {
        if (ask(c, k->id, GET_RES, &modes)) modes = 11;
        v = v ? (modes & 2 ? 2 : 8) : (modes & 1 ? 1 : 4);
    }
    return ask(c, k->id, SET_CUR, &v);
}

// ---- /dev/videoN --------------------------------------------------------------------------------
static int cam_open(struct file *f) {
    struct cam *c = f->inode->priv;
    if (!pledged(PL_CAMERA)) return -EPERM;
    if (c->open) return -EBUSY;
    c->open = true;
    f->priv = c;
    return 0;
}

static void cam_release(struct file *f) {
    struct cam *c = f->priv;
    mutex_lock(&c->lock);
    stop(c);
    c->open = false;
    bool gone = !c->d;
    mutex_unlock(&c->lock);
    if (gone) kfree(c);
}

static bool waiting(struct cam *c) {
    return c->d && c->on && c->running && (c->ready < 0 || c->p[c->ready].seq == c->seen);
}

static ssize_t cam_read(struct file *f, void *buf, size_t n, s64 *pos) {
    struct cam *c = f->priv;
    (void)pos;
    if (waiting(c)) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(c->wq, !waiting(c));
        if (e) return e;
    }
    mutex_lock(&c->lock);
    ssize_t r = !c->d ? -ENODEV : !c->on ? -EINVAL : c->ready < 0 || c->p[c->ready].seq == c->seen ? -EIO : 0;
    if (!r) {
        u64 fl = irq_save();
        struct pic *p = &c->p[c->reading = c->ready];
        irq_restore(fl);
        struct vx_cam_mode *m = &c->s[c->cur].m;
        struct vx_cam_frame h = { .size = p->n,
            .seq = p->seq,
            .w = m->w,
            .h = m->h,
            .format = m->format,
            .damaged = p->bad,
            .time_ns = p->time };
        if (n < sizeof(h) + p->n) r = -EMSGSIZE;
        else
            r = copy_to_user(buf, &h, sizeof(h)) || copy_to_user((u8 *)buf + sizeof(h), p->d, p->n)
                ? -EFAULT
                : (ssize_t)(sizeof(h) + p->n);
        c->seen = p->seq;
        c->reading = -1;
    }
    mutex_unlock(&c->lock);
    return r;
}

static u32 cam_poll(struct file *f, struct poll_table *pt) {
    struct cam *c = f->priv;
    poll_wait(&c->wq, pt);
    return waiting(c) ? 0 : POLLIN | POLLRDNORM | (c->d ? 0 : POLLHUP);
}

static long cam_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct cam *c = f->priv;
    struct vx_cam_control k;
    long r = 0;
    mutex_lock(&c->lock);
    if (!c->d) r = -ENODEV;
    else if (cmd == VXCAM_INFO) {
        struct vx_cam_info *i = kzalloc(sizeof(*i));
        if (i) {
            strlcpy(i->name, c->name, sizeof(i->name));
            i->nmodes = c->ns;
            for (int q = 0; q < VX_CAM_CONTROLS; q++)
                if (can(c, q)) i->controls |= 1u << q;
            for (int q = 0; q < c->ns; q++) i->mode[q] = c->s[q].m;
            r = copy_to_user((void *)arg, i, sizeof(*i)) ? -EFAULT : 0;
            kfree(i);
        } else r = -ENOMEM;
    } else if (cmd == VXCAM_START) r = arg < (u64)c->ns ? start(c, arg) : -EINVAL;
    else if (cmd == VXCAM_STOP) stop(c);
    else if (cmd == VXCAM_GET || cmd == VXCAM_SET) {
        if (copy_from_user(&k, (void *)arg, sizeof(k))) r = -EFAULT;
        else if (cmd == VXCAM_SET) r = control_set(c, &k);
        else if (!(r = control_get(c, &k)) && copy_to_user((void *)arg, &k, sizeof(k))) r = -EFAULT;
    } else r = -ENOTTY;
    mutex_unlock(&c->lock);
    return r;
}

static const struct file_ops cam_ops = {
    .open = cam_open, .release = cam_release, .read = cam_read, .poll = cam_poll, .ioctl = cam_ioctl
};

// ---- finding cameras ----------------------------------------------------------------------------
static u32 numbers;  // which /dev/videoN exist

static u32 bits(const u8 *p, int n) {
    u32 v = 0;
    for (int i = 0; i < n && i < 4; i++) v |= (u32)p[i] << i * 8;
    return v;
}

static void modes(struct cam *c, const struct usb_if *i) {
    int format = 0, number = 0;
    for (const u8 *p = i->desc; p + 3 <= i->end && p[0] >= 3 && p + p[0] <= i->end; p += p[0]) {
        if (p[1] != 0x24) continue;
        if (p[2] == 1 && p[0] >= 7) c->ep = p[6];
        else if (p[2] == 4 && p[0] >= 21) {
            number = p[3];
            format = !memcmp(p + 5, "YUY2", 4) ? VX_CAM_YUYV : !memcmp(p + 5, "NV12", 4) ? VX_CAM_NV12 : 0;
        } else if (p[2] == 6) {
            number = p[3];
            format = VX_CAM_JPEG;
        } else if (p[2] == 0x10) format = 0;  // H.264 and others
        else if ((p[2] == 5 || p[2] == 7) && format && p[0] >= 30 && c->ns < 64) {
            int w = get16(p + 5), h = get16(p + 7), n = p[25];
            u32 best = 0;
            if (!n) best = p[0] >= 34 ? CLAMP(333333u, get32(p + 26), MAX(get32(p + 26), get32(p + 30))) : 333333;
            // 60 pictures per second are enough
            for (int k = 0; k < n && 30 + k * 4 <= p[0]; k++) {
                u32 v = get32(p + 26 + k * 4);
                if (v >= 166000 && (!best || v < best)) best = v;
            }
            if (!best || !w || !h || w > 8192 || h > 8192) continue;
            c->s[c->ns++] =
                (struct shape){ .m = { .w = w, .h = h, .format = format, .fps = (10000000 + best / 2) / best },
                    .format = number,
                    .frame = p[3],
                    .interval = best,
                    .size = (u32)w * h * (format == VX_CAM_NV12 ? 3 : 4) / 2 };
        }
    }
}

static void cam_remove(void *a) {
    struct cam *c = a;
    char n[16];
    mutex_lock(&c->lock);
    c->d = NULL;
    stop(c);
    bool open = c->open;
    mutex_unlock(&c->lock);
    snprintf(n, sizeof(n), "video%d", c->no);
    devfs_remove(n);
    numbers &= ~(1u << c->no);
    hotplug_notify(HP_VIDEO);
    if (open) wake_all(&c->wq);
    else kfree(c);
}

bool uvc_probe(struct usb_dev *d, struct usb_if *v) {
    struct cam *c = kzalloc(sizeof(*c));
    struct usb_if i;
    char n[16];
    u8 vs[8];
    int nvs = 0;
    if (!c) return false;
    c->d = d;
    c->vc = v->num;
    mutex_init(&c->lock);
    waitq_init(&c->wq);
    strlcpy(c->name, d->name, sizeof(c->name));
    for (const u8 *p = v->desc; p + 3 <= v->end && p[0] >= 3 && p + p[0] <= v->end; p += p[0]) {
        if (p[1] != 0x24) continue;
        if (p[2] == 1 && p[0] >= 12) {
            c->version = get16(p + 3);
            for (int k = 0; k < p[11] && 12 + k < p[0] && nvs < 8; k++) vs[nvs++] = p[12 + k];
        } else if (p[2] == 2 && p[0] >= 15 && get16(p + 4) == 0x0201) {
            c->lens = p[3];
            c->lens_can = bits(p + 15, MIN((int)p[14], p[0] - 15));
        } else if (p[2] == 5 && p[0] >= 8) {
            c->unit = p[3];
            c->unit_can = bits(p + 8, MIN((int)p[7], p[0] - 8));
        }
    }
    for (int k = 0; k < nvs && !c->ns; k++) {
        c->vs = vs[k];
        if (find(c, 0, &i)) modes(c, &i);
    }
    while (c->no < 32 && numbers >> c->no & 1) c->no++;
    snprintf(n, sizeof(n), "video%d", c->no);
    if (!c->ns || c->no == 32 || devfs_add(n, S_IFCHR | 0666, make_dev(81, c->no), &cam_ops, c)) {
        if (!c->ns) kprintf("uvc: %s has no format that VectraOS knows\n", d->name);
        kfree(c);
        return false;
    }
    numbers |= 1u << c->no;
    kprintf("uvc: %s is /dev/%s, with %d modes\n", c->name, n, c->ns);
    usb_func_add(d, cam_remove, c);
    hotplug_notify(HP_VIDEO);
    return true;
}
