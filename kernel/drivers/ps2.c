// SPDX-License-Identifier: GPL-3.0-or-later
// PS/2 keyboards, mice and touchpads behind an 8042 controller. In laptops that is a part of the embedded controller,
// and many of them do not mention it in the ACPI tables: it is always looked for.
#include "hid.h"
#include "sched.h"

enum { FULL = 1, BUSY = 2, FROM_AUX = 0x20, ACK = 0xFA, RESEND = 0xFE };

static bool have_kbd, raw;  // raw: the controller does not translate to scan code set 1
static int mouse_len = 3;
static volatile u32 irq_bytes;

// ---- keyboard -----------------------------------------------------------------------------------
static const u8 e0map[128] = { [0x1C] = 96,
    [0x1D] = 97,
    [0x35] = 98,
    [0x37] = 99,
    [0x38] = 100,
    [0x46] = 119,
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
    [0x5B] = 125,
    [0x5C] = 126,
    [0x5D] = 127,
    // media and power
    [0x20] = 113,
    [0x2E] = 114,
    [0x30] = 115,
    [0x10] = 165,
    [0x19] = 163,
    [0x22] = 164,
    [0x24] = 166,
    [0x6D] = 171,
    [0x21] = 140,
    [0x6B] = 157,
    [0x6C] = 155,
    [0x32] = 172,
    [0x65] = 217,
    [0x66] = 156,
    [0x67] = 173,
    [0x68] = 128,
    [0x69] = 159,
    [0x6A] = 158,
    [0x5E] = 116,
    [0x5F] = 142,
    [0x63] = 143,
    // brightness, on many notebooks
    [0x4C] = 224,
    [0x54] = 225 };
// what follows F12 is not in the order of the key codes
static const u8 high[128 - 0x59] = { [0] = 117,
    [0x5C - 0x59] = 95,
    [0x64 - 0x59] = 183,
    184,
    185,
    186,
    187,
    188,
    189,
    190,
    191,
    192,
    193,
    [0x70 - 0x59] = 93,
    [0x73 - 0x59] = 89,
    [0x76 - 0x59] = 194,
    [0x79 - 0x59] = 92,
    [0x7B - 0x59] = 94,
    [0x7D - 0x59] = 124,
    121 };
// scan code set 2, by the code of set 1
static const u8 set2[128] = { 0, 118, 22, 30, 38, 37, 46, 54, 61, 62, 70, 69, 78, 85, 102, 13, 21, 29, 36, 45, 44, 53,
    60, 67, 68, 77, 84, 91, 90, 20, 28, 27, 35, 43, 52, 51, 59, 66, 75, 76, 82, 14, 18, 93, 26, 34, 33, 42, 50, 49, 58,
    65, 73, 74, 89, 124, 17, 41, 88, 5, 6, 4, 12, 3, 11, 2, 10, 1, 9, 119, 126, 108, 117, 125, 123, 107, 115, 116, 121,
    105, 114, 122, 112, 113, 127, 96, 97, 120, 7, 15, 23, 31, 39, 47, 55, 63, 71, 79, 86, 94, 8, 16, 24, 32, 40, 48, 56,
    64, 72, 80, 87, 111, 19, 25, 57, 81, 83, 92, 95, 98, 99, 100, 101, 103, 104, 106, 109, 110 };

static void scan_code(u8 b) {
    static int e0, e1;
    static u8 down[256 / 8];
    if (b == 0xE0) {
        e0 = 1;
        return;
    }
    if (b == 0xE1) {
        e1 = 2;
        return;
    }
    if (e1) {  // Pause sends three bytes and no release
        if (--e1 == 0 && !(b & 0x80)) {
            input_event(VX_KEY, 119, 1);
            input_event(VX_KEY, 119, 0);
        }
        return;
    }
    int up = b & 0x80, code = b & 0x7f;
    if (e0) {
        e0 = 0;
        if (code == 0x2A || code == 0x36) return;  // shifts that only exist for very old programs
        code = e0map[code];
    } else if (code >= 0x59) {
        code = high[code - 0x59];
    }
    if (!code) return;
    bool was = down[code / 8] >> (code % 8) & 1;
    if (up) down[code / 8] &= ~(1 << (code % 8));
    else down[code / 8] |= 1 << (code % 8);
    if (up && !was) return;
    input_event(VX_KEY, code, up ? 0 : was ? 2 : 1);
}

static void raw_code(u8 b) {
    static bool up;
    if (b == 0xF0) {
        up = true;
        return;
    }
    if (b >= 0xE0) {
        scan_code(b);
        return;
    }
    int c = b == 0x83 ? 0x41 : b == 0x84 ? 0x54 : 0;
    for (int i = 1; i < 128 && !c; i++)
        if (set2[i] == b) c = i;
    if (c) scan_code(c | (up ? 0x80 : 0));
    up = false;
}

// The lights: a command and then the mask, each acknowledged by the keyboard. Nothing waits for that.
static int led_want, led_sent, led_step;
static u64 led_time;

static bool put(u8 b) {
    for (int i = 0; inb(0x64) & BUSY; i++) {
        if (i > 1000) return false;
        udelay(2);
    }
    outb(0x60, b);
    return true;
}

static void led_start(void) {
    led_time = now_ns();
    led_step = put(0xED);
}

static void led_answer(u8 b) {
    if (b == ACK && led_step == 1) {
        led_sent = led_want;
        led_step = put((led_sent & 1) << 1 | (led_sent & 2) << 1 | (led_sent & 4) >> 2) ? 2 : 0;
    } else {
        led_step = 0;
        if (b == ACK && led_sent != led_want) led_start();
    }
}

void ps2_leds(int m) {
    if (!have_kbd) return;
    u64 f = irq_save();
    led_want = m;
    if (!led_step || now_ns() - led_time > NSEC_PER_SEC / 2) led_start();
    irq_restore(f);
}

static void kbd_byte(u8 b) {
    if (b == ACK || b == RESEND) {
        if (led_step) led_answer(b);
    } else if (b == 0 || b == 0xFF) {  // it lost count of the keys
        return;
    } else if (raw) {
        raw_code(b);
    } else {
        scan_code(b);
    }
}

// ---- mouse, or a touchpad that acts like one ----------------------------------------------------
static void mouse_byte(u8 b) {
    static u8 p[4], btn;
    static int n;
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

// ---- controller ---------------------------------------------------------------------------------
static int drain(void) {
    int n = 0;
    for (u8 st; n < 64 && ((st = inb(0x64)) & FULL); n++) {
        u8 b = inb(0x60);
        if (st & FROM_AUX) mouse_byte(b);
        else kbd_byte(b);
    }
    return n;
}

static void ps2_irq(void *a) {
    (void)a;
    irq_bytes += drain();
}

static void ctl(u8 c) {
    for (int i = 0; i < 100 && (inb(0x64) & BUSY); i++) ksleep_ms(1);
    outb(0x64, c);
}

static void data(u8 b) {
    for (int i = 0; i < 100 && (inb(0x64) & BUSY); i++) ksleep_ms(1);
    outb(0x60, b);
}

enum { KBD, AUX, ANY };

static int get(int from, int ms) {  // the next byte from one of the two
    for (u64 end = now_ns() + ms * NSEC_PER_MSEC;;) {
        u8 st = inb(0x64);
        if (st & FULL) {
            u8 b = inb(0x60);
            if (from == ANY || from == !!(st & FROM_AUX)) return b;
            continue;
        }
        if (now_ns() > end) return -1;
        ksleep_ms(1);
    }
}

static bool cmd(int to, u8 c) {
    for (int tries = 0; tries < 3; tries++) {
        if (to == AUX) ctl(0xD4);
        data(c);
        int r = -1;
        for (int i = 0; i < 8 && (r = get(to, 250)) >= 0 && r != ACK && r != RESEND; i++) {}
        if (r == ACK) return true;
        if (r < 0) return false;
    }
    return false;
}

static int config(void) {  // read until it is the same twice: a key may have come in between
    int last = -1;
    for (int i = 0; i < 6; i++) {
        ctl(0x20);
        int v = get(ANY, 100);
        if (v >= 0 && v == last) return v;
        if (v < 0 && i >= 2) return -1;
        last = v;
    }
    return last;
}

static bool has_aux(void) {
    ctl(0xD3);  // a loop back that comes in as if the mouse had sent it
    data(0x5A);
    if (get(ANY, 100) == 0x5A) return true;
    ctl(0xA9);
    int r = get(ANY, 100);
    return r == 0 || r == ACK || r == 0xFF;
}

static bool mouse_start(void) {
    if (!has_aux()) return false;
    ctl(0xA8);
    if (!cmd(AUX, 0xF6)) {  // it may sleep, or wait for its first reset
        if (!cmd(AUX, 0xFF)) return false;
        if (get(AUX, 1500) != 0xAA) return false;
        get(AUX, 100);
    }
    static const u8 rates[] = { 200, 100, 80 };  // the IntelliMouse knock enables the wheel
    for (int i = 0; i < 3; i++) {
        cmd(AUX, 0xF3);
        cmd(AUX, rates[i]);
    }
    if (cmd(AUX, 0xF2) && get(AUX, 100) == 3) mouse_len = 4;
    cmd(AUX, 0xF3);
    cmd(AUX, 100);
    return cmd(AUX, 0xF4);
}

static void ps2_thread(void *a) {
    (void)a;
    int cfg = -1;
    for (int i = 0; i < 3 && inb(0x64) == 0xFF; i++) ksleep_ms(2);
    if (inb(0x64) == 0xFF) return;  // nothing at these ports
    ctl(0xAD);
    ctl(0xA7);
    for (int i = 0; i < 64 && (inb(0x64) & FULL); i++) {
        inb(0x60);
        udelay(50);
    }
    if ((cfg = config()) < 0) return;
    cfg = (cfg & ~0x13) | 0x40;  // no interrupts for now, translate to set 1
    ctl(0x60);
    data(cfg);
    int now = config();
    raw = now >= 0 && !(now & 0x40);
    bool mouse = mouse_start();
    ctl(0xA7);
    ctl(0xAE);
    // Some keyboards inside laptops ignore commands and work all the same.
    have_kbd = cmd(KBD, 0xF4);
    if (mouse) ctl(0xA8);
    u64 f = irq_save();
    int k = irq_route_isa(1, ps2_irq, NULL, "keyboard"), m = mouse ? irq_route_isa(12, ps2_irq, NULL, "mouse") : 0;
    irq_restore(f);
    ctl(0x60);
    data((cfg & ~0x30) | 1 | (mouse ? 2 : 0x20));
    kprintf("input: PS/2 controller, keyboard%s%s%s\n", have_kbd ? "" : " (silent)", raw ? " (not translated)" : "",
        !mouse               ? ""
            : mouse_len == 4 ? ", wheel mouse"
                             : ", mouse");
    // Interrupts do the work. Where they do not arrive (some boards describe them wrongly) this thread looks for
    // itself.
    int lost = k < 0 || m < 0 ? 2 : 0;
    for (u32 round = 0;; round++) {
        u32 seen = irq_bytes;
        ksleep_ms(lost >= 2 ? 8 : seen ? 2000 : round < 3000 ? 100 : 500);
        f = irq_save();
        if (seen != irq_bytes) lost = 0;
        else if (drain() && ++lost == 2) kprintf("input: PS/2 interrupts do not arrive, polling\n");
        irq_restore(f);
    }
}

void ps2_init(void) { kthread_create(ps2_thread, NULL, "ps2"); }
