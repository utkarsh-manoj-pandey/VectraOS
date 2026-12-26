// SPDX-License-Identifier: GPL-3.0-or-later
// Input: merges every keyboard and pointer into /dev/input/events, and drives PS/2 keyboards, mice and wheel mice.
#include "drivers.h"
#include "usb.h"

#define RING 1024

struct reader {
    struct vx_input q[RING];
    u32 head, tail;
    struct waitq wq;
    struct list link;
    bool grab;
};

static struct list readers = LIST_INIT(readers);

// ---- the event device ---------------------------------------------------------------------------
static ssize_t in_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    struct reader *r = f->priv;
    size_t done = 0;
    if (n < sizeof(struct vx_input)) return -EINVAL;
    if (r->head == r->tail) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(r->wq, r->head != r->tail);
        if (e) return e;
    }
    while (r->head != r->tail && done + sizeof(struct vx_input) <= n) {
        struct vx_input ev = r->q[r->tail % RING];
        r->tail++;
        if (copy_to_user((u8 *)buf + done, &ev, sizeof(ev))) return -EFAULT;
        done += sizeof(ev);
    }
    return done;
}

static u32 in_poll(struct file *f, struct poll_table *pt) {
    struct reader *r = f->priv;
    poll_wait(&r->wq, pt);
    return r->head != r->tail ? POLLIN | POLLRDNORM : 0;
}

static void in_release(struct file *f) {
    struct reader *r = f->priv;
    u64 fl = irq_save();
    list_del(&r->link);
    irq_restore(fl);
    vfree(r);
}

static void ps2_leds(int mask);

// lights: { .type = VX_LED, .value = mask }
static ssize_t in_write(struct file *f, const void *buf, size_t n, s64 *pos) {
    (void)f;
    (void)pos;
    struct vx_input ev;
    if (n < sizeof(ev)) return -EINVAL;
    if (copy_from_user(&ev, buf, sizeof(ev))) return -EFAULT;
    if (ev.type == VX_LED) {
        hid_leds(ev.value & 7);
        ps2_leds(ev.value & 7);
    }
    return sizeof(ev);
}

static const struct file_ops in_file_ops = {
    .read = in_read, .write = in_write, .poll = in_poll, .release = in_release
};

static int in_open(struct file *f) {
    struct reader *r = vmalloc(sizeof(*r));
    if (!r) return -ENOMEM;
    waitq_init(&r->wq);
    u64 fl = irq_save();
    list_add(&readers, &r->link);
    irq_restore(fl);
    f->ops = &in_file_ops;
    f->priv = r;
    return 0;
}

static const struct file_ops input_dev = { .open = in_open };

// Minimal US layout for the text console, used only while no desktop is running.
static const char keymap[2][58] = { { 0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 127, '\t', 'q',
                                        'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\r', 0, 'a', 's', 'd',
                                        'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v', 'b',
                                        'n', 'm', ',', '.', '/', 0, '*', 0, ' ' },
    { 0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 127, '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U',
        'I', 'O', 'P', '{', '}', '\r', 0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X',
        'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ' } };

static void console_key(int code, int v) {
    static bool shift, ctrl;
    if (code == 42 || code == 54) shift = v;
    else if (code == 29 || code == 97) ctrl = v;
    if (!v || code >= 58) {
        if (v && code >= 103 && code <= 108) {
            const char *s = code == 103 ? "\033[A"
                : code == 108           ? "\033[B"
                : code == 106           ? "\033[C"
                : code == 105           ? "\033[D"
                                        : "";
            while (*s) console_input(*s++);
        }
        return;
    }
    int c = keymap[shift][code];
    if (c) console_input(ctrl && c >= '@' ? c & 31 : c);
}

void input_event(int type, int code, int value) {  // interrupt or thread context, BKL held
    struct vx_input ev = { now_ns(), type, code, value };
    struct reader *r;
    random_add_entropy(((u64)type << 48) ^ ((u64)code << 32) ^ value);
    u64 f = irq_save();
    list_for_each(r, &readers, link) {
        if (r->head - r->tail >= RING) r->tail++;  // a stalled reader loses the oldest events
        r->q[r->head++ % RING] = ev;
        wake_all(&r->wq);
    }
    irq_restore(f);
    if (type == VX_KEY && list_empty(&readers)) console_key(code, value);
}

void input_init(void) { devfs_add("input/events", S_IFCHR | 0660, make_dev(13, 0), &input_dev, NULL); }

// ---- PS/2 controller ----------------------------------------------------------------------------
static bool wait_write(void) {
    for (int i = 0; i < 20000; i++) {
        if (!(inb(0x64) & 2)) return true;
        udelay(5);
    }
    return false;
}

static int read_data(int us) {
    for (int i = 0; i < us / 5; i++) {
        if (inb(0x64) & 1) return inb(0x60);
        udelay(5);
    }
    return -1;
}

static void ctl(u8 c) {
    wait_write();
    outb(0x64, c);
}

static int aux_cmd(u8 c) {
    ctl(0xD4);
    wait_write();
    outb(0x60, c);
    for (int i = 0; i < 5; i++) {
        int r = read_data(30000);
        if (r == 0xFA || r < 0) return r;
    }
    return -1;
}

static int kbd_cmd(u8 c) {
    wait_write();
    outb(0x60, c);
    for (int i = 0; i < 5; i++) {
        int r = read_data(30000);
        if (r == 0xFA || r < 0) return r;
    }
    return -1;
}

static const u8 e0map[128] = { [0x1C] = 96,
    [0x1D] = 97,
    [0x35] = 98,
    [0x37] = 99,
    [0x38] = 100,
    [0x47] = 102,
    [0x48] = 103,
    [0x49] = 104,
    [0x4B] = 105,
    [0x4D] = 106,
    [0x4F] = 107,
    [0x50] = 108,
    [0x51] = 109,
    [0x52] = 110,
    [0x53] = 111,
    [0x20] = 113,
    [0x2E] = 114,
    [0x30] = 115,
    [0x5E] = 116,
    [0x5B] = 125,
    [0x5C] = 126,
    [0x5D] = 127,
    [0x10] = 165,
    [0x19] = 163,
    [0x22] = 164,
    [0x24] = 166,
    [0x5F] = 142,
    [0x63] = 143 };
static u8 key_down[256 / 8];

static void kbd_byte(u8 b) {
    static int e0, e1;
    if (b == 0xE0) {
        e0 = 1;
        return;
    }
    if (b == 0xE1) {
        e1 = 2;
        return;
    }
    if (e1) {
        if (--e1 == 0) {
            if (!(b & 0x80)) {
                input_event(VX_KEY, 119, 1);
                input_event(VX_KEY, 119, 0);
            }
        }
        return;
    }
    int up = b & 0x80, code = b & 0x7f;
    if (e0) {
        e0 = 0;
        if (code == 0x2A || code == 0x36) return;
        code = e0map[code];
    }
    if (!code || (b == 0xFA) || (b == 0xFE)) return;
    bool was = key_down[code / 8] >> (code % 8) & 1;
    if (up) key_down[code / 8] &= ~(1 << (code % 8));
    else key_down[code / 8] |= 1 << (code % 8);
    input_event(VX_KEY, code, up ? 0 : was ? 2 : 1);
}

static bool have_kbd;

static void ps2_leds(int m) {
    if (!have_kbd) return;
    u64 f = irq_save();  // the interrupt handler must not eat the acknowledgements
    if (kbd_cmd(0xED) == 0xFA) kbd_cmd((m & 1) << 1 | (m & 2) << 1 | (m & 4) >> 2);
    irq_restore(f);
}

static int mouse_len = 3;

static void mouse_byte(u8 b) {
    static u8 p[4];
    static int n;
    static u8 btn;
    static u64 last;
    u64 now = now_ns();
    if (n && now - last > 100 * NSEC_PER_MSEC) n = 0;  // lost a byte: resynchronise
    last = now;
    if (n == 0 && !(b & 8)) return;
    p[n++] = b;
    if (n < mouse_len) return;
    n = 0;
    if (p[0] & 0xC0) return;  // overflow
    int dx = p[1] - ((p[0] & 0x10) << 4), dy = p[2] - ((p[0] & 0x20) << 3);
    if (dx) input_event(VX_REL, 0, dx);
    if (dy) input_event(VX_REL, 1, -dy);
    if (mouse_len == 4) {
        int z = (s8)(p[3] << 4) >> 4;
        if (z) input_event(VX_REL, 8, -z);
    }
    for (int i = 0; i < 3; i++)
        if ((btn ^ p[0]) >> i & 1) input_event(VX_KEY, 0x110 + i, p[0] >> i & 1);
    btn = p[0] & 7;
}

static void ps2_irq(void *a) {
    (void)a;
    u8 st;
    for (int i = 0; i < 32 && ((st = inb(0x64)) & 1); i++) {
        u8 b = inb(0x60);
        if (st & 0x20) mouse_byte(b);
        else kbd_byte(b);
    }
}

void ps2_init(void) {
    if (!acpi.have_8042 || inb(0x64) == 0xFF) return;
    ctl(0xAD);
    ctl(0xA7);
    for (int i = 0; i < 32 && (inb(0x64) & 1); i++) inb(0x60);
    ctl(0x20);
    int cfg = read_data(50000);
    if (cfg < 0) return;
    // interrupts off for now, translate to set 1
    cfg &= ~3;
    cfg |= 0x40;
    ctl(0x60);
    wait_write();
    outb(0x60, cfg);
    ctl(0xAE);
    have_kbd = kbd_cmd(0xF4) == 0xFA;
    ctl(0xA8);
    bool mouse = aux_cmd(0xF6) == 0xFA;
    if (mouse) {
        const u8 rates[] = { 200, 100, 80 };  // the IntelliMouse knock enables the wheel
        for (int i = 0; i < 3; i++) {
            aux_cmd(0xF3);
            aux_cmd(rates[i]);
        }
        aux_cmd(0xF2);
        if (read_data(20000) == 3) mouse_len = 4;
        aux_cmd(0xF3);
        aux_cmd(100);
        aux_cmd(0xF4);
    }
    irq_route_isa(1, ps2_irq, NULL, "keyboard");
    if (mouse) irq_route_isa(12, ps2_irq, NULL, "mouse");
    ctl(0x60);
    wait_write();
    outb(0x60, (cfg & ~0x30) | 1 | (mouse ? 2 : 0x20));
    kprintf("input: PS/2 keyboard%s\n", mouse ? mouse_len == 4 ? " and wheel mouse" : " and mouse" : "");
}
