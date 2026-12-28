// SPDX-License-Identifier: GPL-3.0-or-later
// Touchpads, touch screens and keyboards of laptops that are connected over I2C and speak HID over I2C. The controllers
// of Intel and AMD are the same DesignWare core. Where everything is comes from the firmware's own code, which the
// service vacpi has run: it hands over one struct vx_i2c_hid for each device.
#include "fs.h"
#include "hid.h"

enum {
    CON = 0x00,
    TAR = 0x04,
    DATA = 0x10,
    SS_HIGH = 0x14,
    SS_LOW = 0x18,
    FS_HIGH = 0x1C,
    FS_LOW = 0x20,
    INTR = 0x2C,
    INTR_ON = 0x30,
    INTR_RAW = 0x34,
    RX_MARK = 0x38,
    TX_MARK = 0x3C,
    CLR_ALL = 0x40,
    CLR_ABORT = 0x54,
    ENABLE = 0x6C,
    TX_HAS = 0x74,
    RX_HAS = 0x78,
    SDA_HOLD = 0x7C,
    ABORT_WHY = 0x80,
    ENABLED = 0x9C,
    SPKLEN = 0xA0,
    PARAMS = 0xF4,
    TYPE = 0xFC
};
enum { I_RX = 1 << 2, I_TX = 1 << 4, I_ABORT = 1 << 6, I_STOP = 1 << 9 };

struct i2c {
    u64 phys;
    volatile u8 *r;
    struct mutex lock;
    struct waitq wq;
    int lost, users, tx, rx;  // lost > 3: interrupts do not arrive; size of the queues
    u32 mask;
    struct i2c *next;
};

struct ihid {
    struct vx_i2c_hid w;
    struct i2c *bus;
    struct hid *h;
    struct waitq wq;
    u16 reg_cmd, reg_data;
    int max, lights;
    u8 *buf;
    bool news, on;  // the interrupt has come; it is in use
    int idle;       // empty answers in a row
    struct ihid *next;
};

static struct i2c *buses;
static struct ihid *all;
static int leds;

static inline u32 rd(struct i2c *b, int reg) { return *(volatile u32 *)(b->r + reg); }
static inline void wr(struct i2c *b, int reg, u32 v) { *(volatile u32 *)(b->r + reg) = v; }

// ---- the I2C controller -------------------------------------------------------------------------
static void i2c_irq(void *arg) {
    struct i2c *b = arg;
    if (!rd(b, INTR)) return;
    wr(b, INTR_ON, 0);  // the line falls, so the next event is an edge again
    wake_all(&b->wq);
}

static void i2c_off(struct i2c *b) {
    wr(b, INTR_ON, 0);
    wr(b, ENABLE, 0);
    for (int i = 0; i < 100 && (rd(b, ENABLED) & 1); i++) ksleep_ns(100000);
}

static bool i2c_ready(struct i2c *b, int rx, int tx) {  // so many bytes have come, or no more than so many wait to go
    u32 s = rd(b, INTR_RAW);
    if (s & (I_ABORT | I_STOP) || (rx && (int)rd(b, RX_HAS) >= rx) || (tx >= 0 && (int)rd(b, TX_HAS) <= tx))
        return true;
    wr(b, INTR_ON, b->mask);
    return false;
}

// Sends wn bytes and then reads rn. Returns 0, -ENXIO when nobody answers, or another error.
static int i2c_xfer(struct i2c *b, int addr, const u8 *w, int wn, u8 *r, int rn) {
    int all_n = wn + rn, sent = 0, got = 0, e = 0;
    mutex_lock(&b->lock);
    i2c_off(b);
    wr(b, TAR, addr);
    wr(b, ENABLE, 1);
    rd(b, CLR_ALL);
    u64 end = now_ns() + (100 + all_n) * NSEC_PER_MSEC;  // devices may stretch the clock while they think
    while (!e) {
        while (sent < all_n && sent - got - MIN(sent, wn) < b->rx - 1 && (int)rd(b, TX_HAS) < b->tx) {
            u32 v = sent < wn ? w[sent] : 0x100 | (sent == wn && wn ? 0x400 : 0);
            wr(b, DATA, v | (sent == all_n - 1 ? 0x200 : 0));
            sent++;
        }
        while (got < rn && rd(b, RX_HAS)) r[got++] = rd(b, DATA);
        u32 s = rd(b, INTR_RAW);
        if (s & I_ABORT) {
            u32 why = rd(b, ABORT_WHY);
            e = why & 7 ? -ENXIO : why & 0x1000 ? -EAGAIN : -EIO;
        } else if (sent == all_n && got == rn && s & I_STOP) {
            break;
        } else if (now_ns() > end) {
            e = -ETIMEDOUT;
        } else {
            int want = rn - got ? MIN(MIN(rn - got, sent - got - MIN(sent, wn)), b->rx / 2) : 0;
            int tx = sent < all_n ? b->tx / 4 : -1;
            wr(b, RX_MARK, want ? want - 1 : 0);
            wr(b, TX_MARK, MAX(tx, 0));
            b->mask = I_ABORT | I_STOP | (want ? I_RX : 0) | (tx >= 0 ? I_TX : 0);
            // without interrupts: most of the time that it must take at least, 9 bits at 400 kHz for each byte
            if (b->lost > 3 && want > 4) ksleep_ns(want * 20000);
            wait_hw(b->wq, i2c_ready(b, want, tx), 30 * NSEC_PER_MSEC, b->lost);
        }
    }
    rd(b, CLR_ABORT);
    i2c_off(b);
    mutex_unlock(&b->lock);
    return e;
}

static struct i2c *i2c_get(const struct vx_i2c_hid *w) {
    struct i2c *b = buses;
    while (b && b->phys != w->regs) b = b->next;
    if (b) return b->users++, b;
    if (!(b = kzalloc(sizeof(*b)))) return NULL;
    b->phys = w->regs;
    b->r = mmio_map(w->regs, 0x1000, CACHE_UC);
    b->users = 1;
    mutex_init(&b->lock);
    waitq_init(&b->wq);
    static const u32 resets[][2] = { { 0x204, 7 }, { 0x804, 3 } };  // two generations of what Intel puts around it
    for (int i = 0; i < 2 && rd(b, TYPE) != 0x44570140; i++) {
        wr(b, resets[i][0], 0);
        udelay(10);
        wr(b, resets[i][0], resets[i][1]);
        ksleep_ms(2);
    }
    if (rd(b, TYPE) != 0x44570140) {
        kprintf("i2c: no known controller at %lx (%08x)\n", b->phys, rd(b, TYPE));
        b->r = NULL;
    } else {
        i2c_off(b);
        // Without better knowledge the counters are those for a fast clock: a slower one makes the bus slower, not
        // faster.
        u32 mhz = (w->clock ? w->clock : 216000000) / 1000000, p = rd(b, PARAMS);
        u32 high = w->high ? w->high : mhz * 600 / 1000 + mhz * 3 / 10,
            low = w->low ? w->low : mhz * 1300 / 1000 + mhz * 3 / 10;
        wr(b, FS_HIGH, MAX(high - MIN(high, 3u), 6u));
        wr(b, FS_LOW, MAX(low, 8u));
        wr(b, SS_HIGH, mhz * 4300 / 1000);
        wr(b, SS_LOW, mhz * 5000 / 1000);
        wr(b, SDA_HOLD, w->hold ? w->hold : (mhz * 300 / 1000) | (rd(b, SDA_HOLD) & 0xFF0000));
        wr(b, CON, 0x65);  // master, 400 kHz, repeated start, no slave
        b->tx = (p >> 16 & 0xFF) + 1;
        b->rx = (p >> 8 & 0xFF) + 1;
        if (b->tx < 4 || b->rx < 4) b->tx = b->rx = 16;
        b->lost = 4;
        int gsi = w->irq >= 0 && w->irq < 16 && acpi.iso[w->irq].set ? (int)acpi.iso[w->irq].gsi : w->irq;
        if (gsi >= 0 && irq_route_gsi(gsi, w->irq_flags & 1, w->irq_flags & 2, i2c_irq, b, "i2c") >= 0) b->lost = 0;
    }
    b->next = buses;
    buses = b;
    return b;
}

// ---- who tells of news --------------------------------------------------------------------------
// The pins of AMD's chipsets: 32 bits each, 4 of them share a bit of the two status words.
enum {
    PIN_LEVEL = 1 << 8,
    PIN_LOW = 1 << 9,
    PIN_ON = 1 << 11,
    PIN_TELL = 1 << 12,
    PIN_IS = 1 << 16,
    PIN_CAME = 1 << 28
};
static volatile u8 *pins;
static u64 pins_phys;
static inline volatile u32 *pin_reg(int n) { return (volatile u32 *)(pins + n * 4); }

static void pins_irq(void *arg) {
    (void)arg;
    u64 s = *(volatile u32 *)(pins + 0x2F8) | (u64) * (volatile u32 *)(pins + 0x2FC) << 32;
    for (int g = 0; g < 46; g++) {
        if (!(s >> g & 1)) continue;
        for (int n = g * 4; n < g * 4 + 4; n++) {
            u32 v = *pin_reg(n);
            if (!(v & PIN_CAME) || !(v & PIN_TELL)) continue;
            *pin_reg(n) = v & ~PIN_TELL;  // quiet until the thread has read the news; writing PIN_CAME clears it
            for (struct ihid *t = all; t; t = t->next)
                if (t->w.pins && t->w.pin == n) {
                    t->news = true;
                    wake_all(&t->wq);
                }
        }
    }
    *(volatile u32 *)(pins + 0xFC) |= 1u << 29;
}

static void news_irq(void *arg) {
    struct ihid *t = arg;
    ioapic_mask(t->w.news, true);
    t->news = true;
    wake_all(&t->wq);
}

static void news_on(struct ihid *t) {  // once more, after the last ones have been read
    t->news = false;
    if (!t->on) return;
    u64 f = irq_save();
    if (t->w.pins)
        *pin_reg(t->w.pin) = (*pin_reg(t->w.pin) & ~(3u << 9)) | PIN_LEVEL | PIN_LOW | PIN_ON | PIN_TELL | PIN_CAME;
    else ioapic_mask(t->w.news, false);
    irq_restore(f);
}

static void news_find(struct ihid *t) {
    if (t->w.pins) {
        if (!pins) {
            pins = mmio_map(t->w.pins, 0x400, CACHE_UC);
            pins_phys = t->w.pins;
            int e = t->w.news < 0
                ? -ENODEV
                : irq_route_gsi(t->w.news, t->w.news_flags & 1, t->w.news_flags & 2, pins_irq, NULL, "pins");
            if (e < 0) kprintf("i2c: interrupt %d of the pins cannot be used (error %d)\n", t->w.news, -e);
        }
        if (pins_phys != t->w.pins || t->w.pin > 183) t->w.pins = 0;
        t->on = t->w.pins;
    } else if (t->w.news >= 0 && t->w.news_flags & 1) {
        t->on = irq_route_gsi(t->w.news, true, t->w.news_flags & 2, news_irq, t, "touchpad") >= 0;
    }
}

// ---- HID over I2C -------------------------------------------------------------------------------
static int talk(struct ihid *t, const u8 *w, int wn, u8 *r, int rn) {
    int e = 0;
    for (int i = 0; i < 3; i++) {  // the first call may only wake the device
        if (!(e = i2c_xfer(t->bus, t->w.address, w, wn, r, rn))) break;
        ksleep_ms(1 + i * 4);
    }
    return e;
}

static int command(struct ihid *t, int op, int arg) {
    u8 b[4] = { t->reg_cmd, t->reg_cmd >> 8, arg, op };
    return talk(t, b, 4, NULL, 0);
}

static int head(struct ihid *t, u8 *b, int op, int type, int id) {
    int n = 0;
    b[n++] = t->reg_cmd;
    b[n++] = t->reg_cmd >> 8;
    b[n++] = type << 4 | MIN(id, 15);
    b[n++] = op;
    if (id >= 15) b[n++] = id;
    b[n++] = t->reg_data;
    b[n++] = t->reg_data >> 8;
    return n;
}

static int h_get(void *a, int type, int id, u8 *buf, int len) {
    struct ihid *t = a;
    u8 b[8], *r = kmalloc(len + 2);
    if (!r) return -ENOMEM;
    int e = talk(t, b, head(t, b, 2, type, id), r, len + 2);
    if (!e) {
        e = MIN((r[0] | r[1] << 8) - 2, len);
        if (e > 0) memcpy(buf, r + 2, e);
        else e = -EIO;
    }
    kfree(r);
    return e;
}

static int h_set(void *a, int type, int id, const u8 *buf, int len) {
    struct ihid *t = a;
    u8 *b = kmalloc(len + 12);
    if (!b) return -ENOMEM;
    int n = head(t, b, 3, type, id);
    b[n++] = len + 2;
    b[n++] = (len + 2) >> 8;
    memcpy(b + n, buf, len);
    int e = talk(t, b, n + len, NULL, 0);
    kfree(b);
    return e ? e : len;
}

static int look(struct ihid *t) {  // 1: there was a report, 0: nothing new
    int e = i2c_xfer(t->bus, t->w.address, NULL, 0, t->buf, t->max);
    if (e) return e;
    int n = t->buf[0] | t->buf[1] << 8;
    if (n <= 2 || n == 0xFFFF) return 0;
    hid_report(t->h, t->buf + 2, MIN(n, t->max) - 2);
    return 1;
}

static bool pin_quiet(struct ihid *t) { return t->w.pins && *pin_reg(t->w.pin) & PIN_IS; }

static void ihid_thread(void *a) {
    struct ihid *t = a;
    int lost = t->on ? 0 : 100, errors = 0, empty = 0, spurious = 0;
    u64 last = now_ns();  // when there was a report
    news_on(t);
    for (;;) {
        bool active = now_ns() - last < 500 * NSEC_PER_MSEC, sampling = lost >= 3;
        // Without a working interrupt the device is asked: often while somebody touches it, seldom otherwise.
        u64 nap = sampling ? (active ? 7 : 30) * NSEC_PER_MSEC : 500 * NSEC_PER_MSEC;
        wait_event_timeout(t->wq, t->news || t->lights != leds, nap);
        bool told = t->news;
        if (t->lights != leds) {
            t->lights = leds;
            if (hid_has_keys(t->h)) hid_lights(t->h, leds);
        }
        if (!told && pin_quiet(t)) continue;
        if (!told && !sampling && !t->w.pins && now_ns() - last > 10 * NSEC_PER_SEC && t->idle > 20) continue;
        int r = look(t);
        if (r > 0) {
            last = now_ns();
            errors = empty = spurious = 0;
            if (told) lost = sampling ? lost : 0;
            else if (!sampling && ++lost == 3) {
                t->on = false;
                kprintf("i2c: %s: interrupts do not arrive, asking for news\n", t->w.name);
            }
        } else if (r == 0) {
            t->idle++;
            if (active && now_ns() - last > 200 * NSEC_PER_MSEC && !empty++) hid_release(t->h);
            if (told && ++spurious == 200) {  // this line has nothing to do with us
                t->on = false;
                lost = 100;
                kprintf("i2c: %s: its interrupt tells nothing, asking for news\n", t->w.name);
            }
        } else if (++errors >= 20) {
            hid_release(t->h);
            kprintf("i2c: %s: does not answer any more (error %d), starting it again\n", t->w.name, -r);
            ksleep_ms(1000);
            command(t, 8, 0);
            ksleep_ms(60);
            command(t, 1, 0);
            ksleep_ms(200);
            look(t);
            hid_start(t->h);
            errors = 0;
        }
        if (told) news_on(t);
    }
}

static int describe(struct ihid *t, u16 reg, u8 *d) {
    u8 w[2] = { reg, reg >> 8 };
    int e = talk(t, w, 2, d, 30);
    if (e) return e;
    if (d[0] != 30 || d[1] || d[3] != 1) return -EPROTO;
    return 0;
}

int i2c_hid_add(const struct vx_i2c_hid *w) {
    static const struct hid_bus ops = { h_get, h_set };
    for (struct ihid *o = all; o; o = o->next)
        if (o->w.regs == w->regs && o->w.address == w->address) return -EEXIST;
    struct ihid *t = kzalloc(sizeof(*t));
    u8 d[30], *desc = NULL;
    if (!t) return -ENOMEM;
    t->w = *w;
    waitq_init(&t->wq);
    int e = -ENODEV;
    if (!(t->bus = i2c_get(w)) || !t->bus->r) goto out;
    // Its power may just have been switched on, and the first calls may only wake it.
    for (int i = 0; i < 6 && (e = describe(t, w->descriptor, d)) == -ENXIO; i++) ksleep_ms(10 << MIN(i, 4));
    // The firmware may name a wrong place: these two are what nearly all devices use.
    if (e && e != -ENXIO && (e = describe(t, 0x0001, d))) e = describe(t, 0x0020, d);
    if (e) goto out;
    int len = d[4] | d[5] << 8;
    u16 reg = d[6] | d[7] << 8;
    t->max = d[10] | d[11] << 8;
    t->reg_cmd = d[16] | d[17] << 8;
    t->reg_data = d[18] | d[19] << 8;
    u32 id = (u32)(d[20] | d[21] << 8) << 16 | d[22] | d[23] << 8;
    news_find(t);
    command(t, 8, 0);
    ksleep_ms(60);
    e = command(t, 1, 0);
    // It answers with an empty report, and tells of that like of any other. Some never do.
    for (int i = 0; i < 100; i++) {
        u8 z[2];
        ksleep_ms(10);
        if (pin_quiet(t)) continue;
        if (!i2c_xfer(t->bus, w->address, NULL, 0, z, 2) && !z[0] && !z[1] && (t->w.pins || i > 10)) break;
    }
    command(t, 8, 0);
    e = -EPROTO;
    if (len < 4 || len > 8192 || !(desc = kmalloc(len))) goto out;
    u8 rw[2] = { reg, reg >> 8 };
    if ((e = talk(t, rw, 2, desc, len))) goto out;
    e = -ENODEV;
    if (!(t->h = hid_new(desc, len, &ops, t))) goto out;
    t->max = CLAMP(MAX(t->max, hid_length(t->h) + 2), 4, 4096);
    if (!(t->buf = kmalloc(t->max))) goto out;
    kfree(desc);
    hid_start(t->h);
    t->next = all;
    all = t;
    kprintf("i2c: %s (%04x:%04x): %s, %s\n", t->w.name, id >> 16, id & 0xffff, hid_kind(t->h),
        !t->on          ? "asked for news"
            : t->w.pins ? "pin"
                        : "interrupt");
    kthread_create(ihid_thread, t, "touchpad");
    hotplug_notify(HP_INPUT);
    return 0;
out:
    if (t->h) hid_free(t->h);
    kfree(desc);
    kfree(t);
    return e;
}

void i2c_hid_leds(int mask) {
    leds = mask;
    for (struct ihid *t = all; t; t = t->next) wake_all(&t->wq);
}
