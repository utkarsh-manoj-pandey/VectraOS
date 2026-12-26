// SPDX-License-Identifier: GPL-3.0-or-later
// Sound: mixing of all playing programs, recording, and drivers for Intel High Definition Audio and AC'97.
#include "drivers.h"
#include "fs.h"

#define RING 16384  // frames per stream, a third of a second

// rec: from the microphone or, with tap, everything that is played
struct stream {
    struct list link;
    s16 *ring;
    u32 head, tail;
    int vol;
    bool paused, rec, tap;
    struct waitq wq;
    struct mutex turn;  // threads that share the descriptor
};

static struct list streams = LIST_INIT(streams);
static struct audio_hw *card;
static bool playing, recording;
static int quiet, recorders, taps;
static struct vx_master master = { .volume = 70, .mic_gain = 100 };
static int gain;

// ---- mixing, in interrupt context ---------------------------------------------------------------
bool audio_mix(s16 *out, int frames) {
    static s32 acc[2048];
    struct stream *s;
    bool any = false;
    u64 f = irq_save();
    frames = MIN(frames, 1024);
    memset(acc, 0, frames * 8);
    list_for_each(s, &streams, link) {
        if (s->rec || s->tap || s->paused) continue;
        int n = MIN((int)(s->head - s->tail), frames);
        for (int i = 0; i < n; i++) {
            u32 k = (s->tail + i) % RING * 2;
            acc[i * 2] += s->ring[k] * s->vol >> 8;
            acc[i * 2 + 1] += s->ring[k + 1] * s->vol >> 8;
        }
        s->tail += n;
        any |= n > 0;
        if (n) wake_all(&s->wq);
    }
    if (taps && any) list_for_each(s, &streams, link) if (s->tap) {  // before the volume of the loudspeakers
            for (int i = 0; i < frames; i++) {
                if (s->head - s->tail >= RING) s->tail++;
                u32 k = s->head++ % RING * 2;
                for (int c = 0; c < 2; c++) {
                    s32 v = acc[i * 2 + c];
                    s->ring[k + c] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
                }
            }
            wake_all(&s->wq);
        }
    int want = master.muted ? 0 : (int)(master.volume * master.volume * 65536 / 10000);  // loudness follows the square
    for (int i = 0; i < frames; i++) {
        // no clicks when the volume changes
        if (gain != want) {
            int d = want - gain;
            gain += d > 256 ? 256 : d < -256 ? -256 : d;
        }
        for (int c = 0; c < 2; c++) {
            s64 v = (s64)acc[i * 2 + c] * gain >> 16;
            out[i * 2 + c] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        }
    }
    quiet = any ? 0 : quiet + frames;
    if (quiet > 48000 * 2) playing = false;
    bool go = playing;
    irq_restore(f);
    return go;
}

void audio_recorded(const s16 *in, int frames) {
    struct stream *s;
    u64 f = irq_save();
    list_for_each(s, &streams, link) if (s->rec && !s->tap) {
        for (int i = 0; i < frames; i++) {
            if (s->head - s->tail >= RING) s->tail++;
            u32 k = s->head++ % RING * 2;
            for (int c = 0; c < 2; c++) {
                s32 v = in[i * 2 + c] * (s32)master.mic_gain / 100;
                s->ring[k + c] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
            }
        }
        wake_all(&s->wq);
    }
    irq_restore(f);
}

void audio_register(struct audio_hw *hw) {
    kprintf("audio: %s\n", hw->name);
    if (card && card->priority >= hw->priority) return;
    card = hw;
    hotplug_notify(HP_AUDIO);
}

// ---- /dev/audio ---------------------------------------------------------------------------------
static int open_stream(struct file *f, bool tap) {
    // "camera" stands for the microphone too
    bool rec = (f->flags & O_ACCMODE) == O_RDONLY;
    if (!pledged(tap ? PL_DEVICE : rec ? PL_CAMERA : PL_AUDIO)) return -EPERM;
    if (!card) return -ENODEV;
    struct stream *s = kzalloc(sizeof(*s));
    if (!s || !(s->ring = vmalloc(RING * 4))) {
        kfree(s);
        return -ENOMEM;
    }
    s->rec = rec;
    s->tap = tap;
    s->vol = 256;
    waitq_init(&s->wq);
    mutex_init(&s->turn);
    if (rec && !tap && !card->rec_start) {
        vfree(s->ring);
        kfree(s);
        return -ENODEV;
    }
    u64 fl = irq_save();
    list_add_tail(&streams, &s->link);
    irq_restore(fl);
    f->priv = s;
    if (tap) taps++;
    else if (rec) {
        hotplug_in_use(HP_MICROPHONES, 1);
        if (recorders++ == 0) {
            recording = true;
            card->rec_start(card->priv);
        }
    }
    return 0;
}

static int au_open(struct file *f) { return open_stream(f, false); }
static int mix_open(struct file *f) { return (f->flags & O_ACCMODE) == O_RDONLY ? open_stream(f, true) : -EACCES; }

static void au_release(struct file *f) {
    struct stream *s = f->priv;
    u64 end = now_ns() + 400 * NSEC_PER_MSEC;
    // let short sounds finish
    if (!s->rec && !s->paused && playing)
        while (s->head != s->tail && now_ns() < end) ksleep_ms(5);
    if (s->tap) taps--;
    else if (s->rec) {
        hotplug_in_use(HP_MICROPHONES, -1);
        if (--recorders == 0) {
            recording = false;
            card->rec_stop(card->priv);
        }
    }
    u64 fl = irq_save();
    list_del(&s->link);
    irq_restore(fl);
    vfree(s->ring);
    kfree(s);
}

static void kick(struct stream *s) {
    if (!playing && s->head != s->tail && !s->paused) {
        playing = true;
        quiet = 0;
        card->start(card->priv);
    }
}

static ssize_t au_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct stream *s = f->priv;
    size_t done = 0;
    n &= ~3UL;
    long e = 0;
    if (s->rec) return -EBADF;
    while (done < n && !e) {
        mutex_lock(&s->turn);
        u32 room = RING - (s->head - s->tail);
        if (room) {
            u32 at = s->head % RING, c = MIN(MIN(room, RING - at), (n - done) / 4);
            if (copy_from_user(s->ring + at * 2, (const u8 *)buf + done, c * 4)) e = -EFAULT;
            else {
                s->head += c;
                done += c * 4;
            }
        }
        mutex_unlock(&s->turn);
        if (room) continue;
        kick(s);
        e = f->flags & O_NONBLOCK ? -EAGAIN : wait_event_intr(s->wq, RING - (s->head - s->tail) >= 1024);
    }
    kick(s);
    return done ? (ssize_t)done : e;
}

static ssize_t au_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct stream *s = f->priv;
    if (!s->rec) return -EBADF;
    for (;;) {
        mutex_lock(&s->turn);
        if (s->head != s->tail) break;
        mutex_unlock(&s->turn);
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(s->wq, s->head != s->tail);
        if (e) return e;
    }
    u32 at = s->tail % RING, c = MIN(MIN(s->head - s->tail, RING - at), n / 4);
    int bad = copy_to_user(buf, s->ring + at * 2, c * 4);
    if (!bad) s->tail += c;
    mutex_unlock(&s->turn);
    return bad ? -EFAULT : (ssize_t)(c * 4);
}

static u32 au_poll(struct file *f, struct poll_table *pt) {
    struct stream *s = f->priv;
    poll_wait(&s->wq, pt);
    if (s->rec) return s->head != s->tail ? POLLIN | POLLRDNORM : 0;
    return RING - (s->head - s->tail) >= 1024 ? POLLOUT | POLLWRNORM : 0;
}

static long au_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct stream *s = f->priv;
    struct vx_master m;
    switch (cmd) {
    case VXAU_DELAY: return s->head - s->tail;
    case VXAU_VOLUME: s->vol = MIN((u32)arg, 512u); return 0;
    case VXAU_FLUSH:
        s->tail = s->head;
        wake_all(&s->wq);
        return 0;
    case VXAU_PAUSE:
        s->paused = arg;
        if (!arg) kick(s);
        return 0;
    case VXAU_DRAIN: kick(s); return s->paused ? -EINVAL : wait_event_intr(s->wq, s->head == s->tail);
    case VXAU_MASTER_GET:
        m = master;
        m.headphones = card->headphones;
        strlcpy(m.name, card->name, sizeof(m.name));
        return copy_to_user((void *)arg, &m, sizeof(m)) ? -EFAULT : 0;
    case VXAU_MASTER_SET:
        if (copy_from_user(&m, (void *)arg, sizeof(m))) return -EFAULT;
        master.volume = MIN(m.volume, 100u);
        master.muted = !!m.muted;
        master.mic_gain = MIN(m.mic_gain, 800u);
        hotplug_notify(HP_AUDIO);
        return 0;
    }
    return -ENOTTY;
}

static const struct file_ops au_ops = {
    .open = au_open, .release = au_release, .write = au_write, .read = au_read, .poll = au_poll, .ioctl = au_ioctl
};

static const struct file_ops mix_ops = {
    .open = mix_open, .release = au_release, .read = au_read, .poll = au_poll, .ioctl = au_ioctl
};

void audio_init(void) {
    devfs_add("audiomix", S_IFCHR | 0666, make_dev(14, 5), &mix_ops, NULL);
    devfs_add("audio", S_IFCHR | 0666, make_dev(14, 4), &au_ops, NULL);
}

#define PERIODS 4
#define PFRAMES 512  // 10.7 ms, so 43 ms from the mixer to the ear
#define PBYTES  (PFRAMES * 4)

// ---- Intel High Definition Audio ----------------------------------------------------------------
struct sd {
    volatile u8 *r;
    u32 *bdl;
    u64 bdl_phys;
    u8 *buf;
    u64 buf_phys;
    int next, tag;
    bool on;
};

struct widget {
    u32 caps, pincaps, cfg;
    u8 nconn;
    u8 conn[32];
};

struct hda {
    struct audio_hw hw;
    struct pci_dev *pci;
    volatile u8 *r;
    u32 *corb;
    u64 *rirb;
    u64 corbp, rirbp;
    int ncorb, nrirb, rp, iss;
    struct sd out, in;
    struct mutex lock;
    int codec, afg, first, count;
    struct widget w[128];
    u8 path[8];
    u8 dacs[8], ndac, outs[8], nout, hp[4], nhp, adc, mic;
    u32 vendor;
    bool digital, jack;
};

#define R8(o)  (*(volatile u8 *)(h->r + (o)))
#define R16(o) (*(volatile u16 *)(h->r + (o)))
#define R32(o) (*(volatile u32 *)(h->r + (o)))

static u32 verb(struct hda *h, int nid, u32 v) {  // v: 12-bit verb and 8-bit payload, or 4-bit verb and 16-bit payload
    int wp = (R16(0x48) + 1) % h->ncorb;
    h->corb[wp] = h->codec << 28 | nid << 20 | v;
    mfence();
    R16(0x48) = wp;
    for (int i = 0; i < 2000; i++) {
        if ((R16(0x58) & 255) % h->nrirb != h->rp) {
            h->rp = (h->rp + 1) % h->nrirb;
            barrier();
            u64 a = h->rirb[h->rp];
            R8(0x5D) = 5;
            // an unsolicited message, not our answer
            if (a >> 36 & 1) {
                i = 0;
                continue;
            }
            return a;
        }
        udelay(i < 100 ? 5 : 50);
    }
    return ~0u;
}

static u32 param(struct hda *h, int nid, int p) { return verb(h, nid, 0xF0000 | p); }

static void amp(struct hda *h, int nid, bool out, int index, bool on) {  // 0 dB or the closest the amplifier can do
    u32 c = h->w[nid].caps, cap = param(h, c & 8 ? nid : h->afg, out ? 0x12 : 0x0D);
    verb(h, nid, 0x30000 | (out ? 0x8000 : 0x4000) | 0x3000 | index << 8 | (on ? (cap & 0x7f) : 0x80));
}

static int kind(struct hda *h, int n) { return h->w[n].caps >> 20 & 15; }

// Depth-first search from an output pin to a converter; on success switches the whole path on.
static int route(struct hda *h, int nid, int depth, int want) {
    if (nid < h->first || nid >= h->first + h->count || depth > 6) return 0;
    struct widget *w = &h->w[nid];
    if (depth && kind(h, nid) == want) return nid;
    if (depth && kind(h, nid) != 2 && kind(h, nid) != 3) return 0;
    for (int i = 0; i < w->nconn; i++) {
        int d = kind(h, w->conn[i]) == want || depth < 6 ? route(h, w->conn[i], depth + 1, want) : 0;
        if (!d) continue;
        if (kind(h, nid) != 2 && w->nconn > 1) verb(h, nid, 0x70100 | i);
        if (w->caps & 2)
            for (int k = 0; k < w->nconn && k < 16; k++)
                if (k == i || kind(h, nid) == 2) amp(h, nid, false, kind(h, nid) == 2 || w->nconn > 1 ? k : 0, k == i);
        if (w->caps & 4) amp(h, nid, true, 0, true);
        return d;
    }
    return 0;
}

static void hda_scan(struct hda *h) {
    for (int n = h->first; n < h->first + h->count && n < 128; n++) {
        struct widget *w = &h->w[n];
        w->caps = param(h, n, 9);
        if (w->caps & 1 << 10) verb(h, n, 0x70500);
        if (kind(h, n) == 4) {
            w->pincaps = param(h, n, 0x0C);
            w->cfg = verb(h, n, 0xF1C00);
        }
        if (!(w->caps & 1 << 8)) continue;
        u32 l = param(h, n, 0x0E);
        int len = l & 127, prev = 0;
        bool wide = l & 128;
        for (int i = 0; i < len && w->nconn < 32; i++) {
            u32 e = verb(h, n, 0xF0200 | (i & (wide ? ~1 : ~3)));
            e = wide ? e >> (i % 2 * 16) & 0xffff : e >> (i % 4 * 8) & 0xff;
            bool range = e & (wide ? 0x8000 : 0x80);
            e &= wide ? 0x7fff : 0x7f;
            if (range)
                for (int k = prev + 1; k < (int)e && w->nconn < 32; k++) w->conn[w->nconn++] = k;
            if (w->nconn < 32) w->conn[w->nconn++] = e;
            prev = e;
        }
    }
}

static bool present(struct hda *h, int pin) { return verb(h, pin, 0xF0900) >> 31; }

static void pin_out(struct hda *h, int pin, bool on, bool phones) {
    verb(h, pin, 0x70700 | (on ? 0x40 | (phones ? 0x80 : 0) : 0));
}

static bool hda_codec(struct hda *h) {
    // analog outputs first, HDMI and S/PDIF only when there is nothing else
    for (int pass = 0; pass < 2 && !h->ndac; pass++) {
        static const u8 order[3] = { 1, 2, 0 };  // speaker, headphones, line out
        for (int o = 0; o < (pass ? 1 : 3); o++)
            for (int n = h->first; n < h->first + h->count && n < 128; n++) {
                struct widget *w = &h->w[n];
                int dev = w->cfg >> 20 & 15;
                if (kind(h, n) != 4 || !(w->pincaps & 16) || w->cfg >> 30 == 1) continue;
                if (pass ? !(w->caps & 1 << 9) : (w->caps & 1 << 9) || dev != order[o]) continue;
                int d = route(h, n, 0, 0);
                if (!d) continue;
                pin_out(h, n, true, dev == 2);
                if (w->pincaps & 1 << 16) verb(h, n, 0x70C02);  // external amplifier
                bool seen = false;
                for (int k = 0; k < h->ndac; k++) seen |= h->dacs[k] == d;
                if (!seen && h->ndac < 8) h->dacs[h->ndac++] = d;
                if (dev == 2 && !pass) {
                    if (h->nhp < 4 && (w->pincaps & 4)) h->hp[h->nhp++] = n;
                } else if (h->nout < 8) h->outs[h->nout++] = n;
            }
        h->digital = pass;
    }
    for (int k = 0; k < h->ndac; k++) {
        if (h->w[h->dacs[k]].caps & 4) amp(h, h->dacs[k], true, 0, true);
        verb(h, h->dacs[k], 0x20011);  // 48 kHz, 16 bits, stereo
        verb(h, h->dacs[k], 0x70600 | h->out.tag << 4);
        if (h->digital) verb(h, h->dacs[k], 0x70D01);
    }
    // microphone: any ADC that reaches a mic pin
    for (int want = 0; want < 3 && !h->adc; want++)
        for (int n = h->first; n < h->first + h->count && n < 128 && !h->adc; n++) {
            if (kind(h, n) != 1 || h->w[n].caps & 1 << 9) continue;
            for (int p = h->first; p < h->first + h->count && p < 128; p++) {
                struct widget *w = &h->w[p];
                int dev = w->cfg >> 20 & 15;
                if (kind(h, p) != 4 || !(w->pincaps & 32) || w->cfg >> 30 == 1 ||
                    (want == 0          ? dev != 10 || w->cfg >> 30 != 2
                            : want == 1 ? dev != 10
                                        : dev != 8))
                    continue;
                struct widget *a = &h->w[n];
                int via = 0;
                for (int i = 0; i < a->nconn && !h->adc; i++) {  // directly, or through one mixer or selector
                    int m = a->conn[i], at = -1;
                    if (m == p) at = 0;
                    else if (m >= h->first && m < h->first + h->count)
                        for (int j = 0; j < h->w[m].nconn; j++)
                            if (h->w[m].conn[j] == p) {
                                at = j;
                                via = m;
                            }
                    if (at < 0) continue;
                    if (a->nconn > 1) verb(h, n, 0x70100 | i);
                    if (via) {
                        if (kind(h, via) != 2) verb(h, via, 0x70100 | at);
                        for (int j = 0; j < h->w[via].nconn && j < 16 && (h->w[via].caps & 2); j++)
                            amp(h, via, false, j, j == at);
                        if (h->w[via].caps & 4) amp(h, via, true, 0, true);
                    }
                    if (a->caps & 2)
                        for (int j = 0; j < MAX((int)a->nconn, 1) && j < 16; j++)
                            amp(h, n, false, j, j == i || a->nconn < 2);
                    // bias voltage for the microphone
                    verb(h, p, 0x70700 | 0x20 | (w->pincaps & 1 << 12 ? 4 : w->pincaps & 1 << 9 ? 1 : 0));
                    // a little boost
                    if (w->caps & 2) {
                        u32 cap = param(h, w->caps & 8 ? p : h->afg, 0x0D);
                        verb(h, p, 0x30000 | 0x7000 | MIN(cap >> 8 & 0x7f, 2u));
                    }
                    verb(h, n, 0x20011);
                    verb(h, n, 0x70600 | h->in.tag << 4);
                    h->adc = n;
                    h->mic = p;
                }
            }
        }
    return h->ndac;
}

static bool sd_setup(struct hda *h, struct sd *s, int index, int tag) {
    s->r = h->r + 0x80 + index * 0x20;
    s->tag = tag;
    if (!(s->bdl = dma_alloc(4096, &s->bdl_phys)) || !(s->buf = dma_alloc(PERIODS * PBYTES, &s->buf_phys)))
        return false;
    for (int i = 0; i < PERIODS; i++) {
        u64 p = s->buf_phys + i * PBYTES;
        s->bdl[i * 4] = p;
        s->bdl[i * 4 + 1] = p >> 32;
        s->bdl[i * 4 + 2] = PBYTES;
        s->bdl[i * 4 + 3] = 1;
    }
    return true;
}

static void sd_stop(struct sd *s) {
    s->r[0] &= ~2;
    for (int i = 0; i < 1000 && (s->r[0] & 2); i++) udelay(10);
    s->on = false;
}

static void sd_start(struct sd *s) {
    sd_stop(s);
    // stream reset
    s->r[0] |= 1;
    for (int i = 0; i < 1000 && !(s->r[0] & 1); i++) udelay(10);
    s->r[0] &= ~1;
    for (int i = 0; i < 1000 && (s->r[0] & 1); i++) udelay(10);
    *(volatile u32 *)(s->r + 8) = PERIODS * PBYTES;
    *(volatile u16 *)(s->r + 0xC) = PERIODS - 1;
    *(volatile u16 *)(s->r + 0x12) = 0x11;
    *(volatile u32 *)(s->r + 0x18) = s->bdl_phys;
    *(volatile u32 *)(s->r + 0x1C) = s->bdl_phys >> 32;
    s->r[2] = (s->r[2] & 0x0f) | s->tag << 4;
    s->r[3] = 0x1C;
    s->next = 0;
    s->on = true;
    mfence();
    s->r[0] = 0x1E;
}

static void hda_start(void *a) {
    struct hda *h = a;
    for (int i = 0; i < PERIODS; i++) audio_mix((s16 *)(h->out.buf + i * PBYTES), PFRAMES);
    sd_start(&h->out);
}

static void hda_stop(void *a) {
    struct hda *h = a;
    sd_stop(&h->out);
}

static void hda_rec(void *a) {
    struct hda *h = a;
    sd_start(&h->in);
}

static void hda_rec_stop(void *a) {
    struct hda *h = a;
    sd_stop(&h->in);
}

static void hda_irq(void *a) {
    struct hda *h = a;
    u32 st = R32(0x24);
    if (!st || st == ~0u) return;
    struct sd *s = &h->out;
    if (s->on && (s->r[3] & 0x1C)) {
        s->r[3] = 0x1C;
        int at = *(volatile u32 *)(s->r + 4) / PBYTES % PERIODS;  // refill everything the card has passed
        for (int k = 0; k < PERIODS && s->next != at; k++) {
            if (!audio_mix((s16 *)(s->buf + s->next * PBYTES), PFRAMES)) {
                sd_stop(s);
                break;
            }
            s->next = (s->next + 1) % PERIODS;
        }
    }
    s = &h->in;
    if (s->on && (s->r[3] & 0x1C)) {
        s->r[3] = 0x1C;
        int at = *(volatile u32 *)(s->r + 4) / PBYTES % PERIODS;
        while (s->next != at) {
            audio_recorded((s16 *)(s->buf + s->next * PBYTES), PFRAMES);
            s->next = (s->next + 1) % PERIODS;
        }
    }
}

static void hda_jacks(void *a) {  // headphones plugged in: silence the speakers
    struct hda *h = a;
    for (;;) {
        bool in = false;
        for (int i = 0; i < h->nhp; i++) in |= present(h, h->hp[i]);
        if (in != h->jack) {
            h->jack = h->hw.headphones = in;
            for (int i = 0; i < h->nout; i++) pin_out(h, h->outs[i], !in, false);
            hotplug_notify(HP_AUDIO);
        }
        ksleep_ms(700);
    }
}

static bool hda_probe(struct pci_dev *d) {
    if (d->class != 4 ||
        !(d->subclass == 3 || (d->subclass == 1 && d->vendor == 0x8086 && !d->bar[0].io && d->device > 0x9000)) ||
        !d->bar[0].base)
        return false;
    pci_enable(d);
    struct hda *h = kzalloc(sizeof(*h));
    if (!h || !(h->r = pci_map_bar(d, 0))) return false;
    h->pci = d;
    if (d->vendor == 0x8086) pci_write16(d, 0x78, pci_read16(d, 0x78) & ~0x0800);
    else if (d->vendor == 0x1002 || d->vendor == 0x1022) pci_write8(d, 0x42, (pci_read8(d, 0x42) & ~7) | 2);
    else if (d->vendor == 0x10DE)
        pci_write8(d, 0x4E, pci_read8(d, 0x4E) | 0x0F);  // DMA has to look into the CPU caches
    R32(8) &= ~1u;
    for (int i = 0; i < 100 && (R32(8) & 1); i++) ksleep_ms(1);
    ksleep_ms(1);
    R32(8) |= 1;
    for (int i = 0; i < 100 && !(R32(8) & 1); i++) ksleep_ms(1);
    if (!(R32(8) & 1)) return false;
    ksleep_ms(2);
    u32 codecs = R16(0x0E), g = R16(0);
    int iss = g >> 8 & 15, oss = g >> 12 & 15;
    h->corb = dma_alloc(4096, &h->corbp);
    h->rirb = (u64 *)((u8 *)h->corb + 2048);
    h->rirbp = h->corbp + 2048;
    R8(0x4C) = 0;
    R8(0x5C) = 0;
    ksleep_ms(1);
    u8 cs = R8(0x4E), rs = R8(0x5E);
    h->ncorb = cs & 0x40 ? 256 : cs & 0x20 ? 16 : 2;
    h->nrirb = rs & 0x40 ? 256 : rs & 0x20 ? 16 : 2;
    R8(0x4E) = h->ncorb == 256 ? 2 : h->ncorb == 16 ? 1 : 0;
    R8(0x5E) = h->nrirb == 256 ? 2 : h->nrirb == 16 ? 1 : 0;
    R32(0x40) = h->corbp;
    R32(0x44) = h->corbp >> 32;
    R32(0x50) = h->rirbp;
    R32(0x54) = h->rirbp >> 32;
    R16(0x4A) = 0x8000;
    for (int i = 0; i < 100 && !(R16(0x4A) & 0x8000); i++) udelay(10);
    R16(0x4A) = 0;
    for (int i = 0; i < 100 && (R16(0x4A) & 0x8000); i++) udelay(10);
    R16(0x48) = 0;
    R16(0x58) = 0x8000;
    R16(0x5A) = 1;
    h->rp = 0;
    // response interrupts are latched, but stay masked below
    R8(0x4C) = 2;
    R8(0x5C) = 3;
    if (!oss || !sd_setup(h, &h->out, iss, 1) || (iss && !sd_setup(h, &h->in, 0, 2))) return false;
    bool found = false;
    for (int c = 0; c < 15 && !found; c++)
        if (codecs >> c & 1) {
            h->codec = c;
            h->vendor = param(h, 0, 0);
            u32 sub = param(h, 0, 4);
            if (h->vendor == ~0u || sub == ~0u) continue;
            for (int n = sub >> 16 & 255, e = n + (sub & 255); n < e && !found; n++)
                if ((param(h, n, 5) & 255) == 1) {
                    h->afg = n;
                    verb(h, n, 0x70500);
                    u32 s = param(h, n, 4);
                    h->first = s >> 16 & 255;
                    h->count = s & 255;
                    h->ndac = h->nout = h->nhp = h->adc = 0;
                    memset(h->w, 0, sizeof(h->w));
                    hda_scan(h);
                    found = hda_codec(h);
                }
        }
    if (!found) {
        kprintf("audio: HDA controller %04x:%04x has no usable output\n", d->vendor, d->device);
        return true;
    }
    if (!pci_enable_irq(d, hda_irq, h, "hda")) {
        kprintf("audio: no interrupt for %04x:%04x\n", d->vendor, d->device);
        return true;
    }
    R32(0x20) = 1u << 31 | 1u << iss | (iss ? 1 : 0);
    static const struct {
        u16 id;
        const char *name;
    } names[] = { { 0x10EC, "Realtek" }, { 0x1AF4, "QEMU" }, { 0x14F1, "Conexant" }, { 0x111D, "IDT" },
        { 0x8384, "SigmaTel" }, { 0x1002, "AMD HDMI" }, { 0x10DE, "NVIDIA HDMI" }, { 0x8086, "Intel HDMI" },
        { 0x1106, "VIA" }, { 0x11D4, "Analog Devices" }, { 0x1013, "Cirrus Logic" }, { 0x1102, "Creative" } };
    const char *nm = "HD Audio";
    for (u32 i = 0; i < ARRAY_LEN(names); i++)
        if (names[i].id == h->vendor >> 16) nm = names[i].name;
    snprintf(h->hw.name, sizeof(h->hw.name), "%s %04X%s", nm, h->vendor & 0xffff, h->digital ? " (digital)" : "");
    h->hw.priv = h;
    h->hw.priority = h->digital ? 1 : 3;
    h->hw.start = hda_start;
    h->hw.stop = hda_stop;
    if (h->adc) {
        h->hw.rec_start = hda_rec;
        h->hw.rec_stop = hda_rec_stop;
    }
    audio_register(&h->hw);
    if (h->nhp && h->nout) kthread_create(hda_jacks, h, "audio-jacks");
    return true;
}

PCI_DRIVER("hda", hda_probe);

// ---- AC'97 --------------------------------------------------------------------------------------
struct ac97 {
    struct audio_hw hw;
    u16 mix, bm;
    u32 *bdl;
    u64 bdlp;
    u8 *buf;
    u64 bufp;
    int next;
    bool on;
};

static void ac_stop(void *a) {
    struct ac97 *c = a;
    outb(c->bm + 0x1B, 0);
    c->on = false;
}

static void ac_start(void *a) {
    struct ac97 *c = a;
    outb(c->bm + 0x1B, 2);
    for (int i = 0; i < 1000 && (inb(c->bm + 0x1B) & 2); i++) udelay(10);
    for (int i = 0; i < 32; i++) {
        c->bdl[i * 2] = c->bufp + i % PERIODS * PBYTES;
        c->bdl[i * 2 + 1] = PBYTES / 2 | 1u << 31;
    }
    for (int i = 0; i < PERIODS; i++) audio_mix((s16 *)(c->buf + i * PBYTES), PFRAMES);
    outl(c->bm + 0x10, c->bdlp);
    outb(c->bm + 0x15, PERIODS - 1);
    outw(c->bm + 0x16, 0x1C);
    c->next = 0;
    c->on = true;
    outb(c->bm + 0x1B, 0x1D);
}

static void ac_irq(void *a) {
    struct ac97 *c = a;
    u16 st = inw(c->bm + 0x16);
    if (!(st & 0x1C)) return;
    outw(c->bm + 0x16, st & 0x1C);
    int at = inb(c->bm + 0x14);
    for (int k = 0; k < 32 && c->on && c->next != at; k++) {
        if (!audio_mix((s16 *)(c->buf + c->next % PERIODS * PBYTES), PFRAMES)) {
            ac_stop(c);
            return;
        }
        c->next = (c->next + 1) % 32;
    }
    if (c->on) outb(c->bm + 0x15, (at + PERIODS - 1) % 32);
}

static bool ac97_probe(struct pci_dev *d) {
    if (d->class != 4 || d->subclass != 1 || !d->bar[0].io || !d->bar[1].io) return false;
    pci_enable(d);
    struct ac97 *c = kzalloc(sizeof(*c));
    if (!c || !(c->bdl = dma_alloc(4096, &c->bdlp)) || !(c->buf = dma_alloc(PERIODS * PBYTES, &c->bufp))) return false;
    c->mix = d->bar[0].base;
    c->bm = d->bar[1].base;
    // out of cold reset
    outl(c->bm + 0x2C, 2);
    ksleep_ms(1);
    for (int i = 0; i < 500 && !(inl(c->bm + 0x30) & 0x100); i++) ksleep_ms(1);
    outw(c->mix, 0);
    ksleep_ms(1);
    // full output level, mixing happens in software
    outw(c->mix + 2, 0);
    outw(c->mix + 4, 0);
    outw(c->mix + 0x18, 0x0808);
    if (inw(c->mix + 0x28) & 1) {
        outw(c->mix + 0x2A, inw(c->mix + 0x2A) | 1);
        outw(c->mix + 0x2C, 48000);
    }
    strlcpy(c->hw.name, "AC'97 audio", sizeof(c->hw.name));
    c->hw.priv = c;
    c->hw.priority = 2;
    c->hw.start = ac_start;
    c->hw.stop = ac_stop;
    if (!pci_enable_irq(d, ac_irq, c, "ac97")) return false;
    audio_register(&c->hw);
    return true;
}

PCI_DRIVER("ac97", ac97_probe);
