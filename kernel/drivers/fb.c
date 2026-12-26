// SPDX-License-Identifier: GPL-3.0-or-later
// Framebuffer: boot splash, kernel console, panic screen, and /dev/fb0 for the desktop.
#include "drivers.h"
#include "fs.h"
#include "font8x16.h"
#include "logo.h"

static volatile u32 *fb;
static u32 W, H, S;  // S: stride in pixels
static bool user_owned, console_ready, console_shown;
int (*fb_modeset_hook)(u32 w, u32 h);
void (*fb_flush_hook)(u32 x, u32 y, u32 w, u32 h);

static inline u32 pack(u32 c) {
    return ((c >> 16 & 255) << boot.fb_rs) | ((c >> 8 & 255) << boot.fb_gs) | ((c & 255) << boot.fb_bs);
}

static u32 mix(u32 a, u32 b, u32 t) {  // t: 0..255
    u32 rb = ((a & 0xff00ff) * (255 - t) + (b & 0xff00ff) * t) / 255 & 0xff00ff;
    u32 r = ((a >> 16 & 255) * (255 - t) + (b >> 16 & 255) * t) / 255,
        g = ((a >> 8 & 255) * (255 - t) + (b >> 8 & 255) * t) / 255;
    (void)rb;
    return r << 16 | g << 8 | (((a & 255) * (255 - t) + (b & 255) * t) / 255);
}

static void px(u32 x, u32 y, u32 c) {
    if (x < W && y < H) fb[y * S + x] = pack(c);
}

static void rect(u32 x, u32 y, u32 w, u32 h, u32 c) {
    u32 p = pack(c);
    for (u32 j = y; j < y + h && j < H; j++)
        for (u32 i = x; i < x + w && i < W; i++) fb[j * S + i] = p;
}

static void glyph(u32 x, u32 y, char ch, u32 fg, u32 bg) {
    const u32 *g = console_font[(u8)ch < 32 || (u8)ch > 126 ? '?' - 32 : ch - 32];
    if (x + 8 > W || y + 16 > H) return;
    for (u32 j = 0; j < 16; j++)
        for (u32 i = 0; i < 8; i++) {
            u32 a = g[j] >> (i * 4) & 15;
            fb[(y + j) * S + x + i] = pack(a ? a == 15 ? fg : mix(bg, fg, a * 17) : bg);
        }
}

static void text(u32 x, u32 y, const char *s, u32 fg, u32 bg) {
    for (; *s; s++, x += 8) glyph(x, y, *s, fg, bg);
}

// ---- boot splash --------------------------------------------------------------------------------
enum { ANIM_BAR, ANIM_ORBIT, ANIM_DOTS, ANIM_WAVE, ANIM_NONE };

static const struct splash {
    const char *name;
    u32 top, bottom, glow, logo_a, logo_b, accent;
    int anim;
} splashes[] = {
    { "aurora", 0x0b0d1e, 0x1b1140, 0x4d3bd6, 0xffffff, 0xc9c4ff, 0x7c6cff, ANIM_BAR },
    { "orbit", 0x000000, 0x05070d, 0x123a5c, 0xffffff, 0x9fe8ff, 0x3cc8ff, ANIM_ORBIT },
    { "daylight", 0xf6f8fd, 0xdfe6f7, 0xffffff, 0x4b5cff, 0x00b4c8, 0x4b5cff, ANIM_BAR },
    { "neon", 0x07060d, 0x120518, 0x6b0f5c, 0xff4fd8, 0x35e0ff, 0xff4fd8, ANIM_WAVE },
    { "ember", 0x140806, 0x2a0d08, 0xa03a14, 0xffe3c2, 0xff8a3d, 0xff8a3d, ANIM_DOTS },
    { "forest", 0x06140f, 0x0b2a1e, 0x1f7a55, 0xeafff4, 0x5fe3a1, 0x5fe3a1, ANIM_DOTS },
    { "minimal", 0x000000, 0x000000, 0x000000, 0xffffff, 0xffffff, 0xffffff, ANIM_NONE },
};
static const struct splash *sp;
static int progress, shown_progress;
static bool splash_stop;

static u32 splash_bg(int x, int y) {
    u32 c = mix(sp->top, sp->bottom, (u32)y * 255 / H);
    int dx = x - (int)W / 2, dy = (y - (int)H * 42 / 100) * 5 / 4, r = (int)H / 2;
    s64 d2 = (s64)dx * dx + (s64)dy * dy, r2 = (s64)r * r;
    if (d2 < r2) {
        u32 t = (r2 - d2) * 160 / r2;
        c = mix(c, sp->glow, t * t / 255);
    }
    return c;
}

static const s8 sin32[32] = { 0, 25, 49, 71, 90, 106, 117, 125, 127, 125, 117, 106, 90, 71, 49, 25, 0, -25, -49, -71,
    -90, -106, -117, -125, -127, -125, -117, -106, -90, -71, -49, -25 };

static void disc(int cx, int cy, int r16, u32 col, u32 alpha) {  // r16: radius in 1/16 pixel, antialiased edge
    int r = r16 / 16 + 1;
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++) {
            int d2 = (x * x + y * y) * 256, r2 = r16 * r16;
            if (d2 > r2 + 32 * r16) continue;
            u32 a = d2 <= r2 - 32 * r16 ? alpha : alpha * (u32)(r2 + 32 * r16 - d2) / (u32)(64 * r16 + 1);
            px(cx + x, cy + y, mix(splash_bg(cx + x, cy + y), col, MIN(a, 255u)));
        }
}

static void splash_clear(int x0, int y0, int w, int h) {
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++) px(x, y, splash_bg(x, y));
}

static void splash_logo(void) {
    u32 sz = H >= 1400 ? 256 : 128, sc = sz / 128, x0 = W / 2 - sz / 2, y0 = H * 42 / 100 - sz / 2;
    for (u32 y = 0; y < sz; y++)
        for (u32 x = 0; x < sz; x++) {
            u32 lx = x / sc, ly = y / sc, a = logo_mask[ly * 64 + lx / 2] >> (lx & 1) * 4 & 15;
            if (a)
                px(x0 + x, y0 + y, mix(splash_bg(x0 + x, y0 + y), mix(sp->logo_a, sp->logo_b, y * 255 / sz), a * 17));
        }
}

static void splash_anim(u32 t) {
    int cx = W / 2, cy = H * 72 / 100;
    if (sp->anim == ANIM_BAR) {
        int bw = MIN((int)W / 4, 320), x0 = cx - bw / 2;
        shown_progress += (progress * 256 - shown_progress + 7) / 8;
        int f = bw * MIN(shown_progress, 25600) / 25600;
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < bw; x++) {
                bool corner = (x == 0 || x == bw - 1) && (y == 0 || y == 3);
                u32 b = splash_bg(x0 + x, cy + y);
                px(x0 + x, cy + y, corner ? b : x < f ? sp->accent : mix(b, sp->accent, 50));
            }
    } else if (sp->anim == ANIM_ORBIT) {
        splash_clear(cx - 30, cy - 30, 60, 60);
        for (int i = 0; i < 6; i++) {
            int k = (t * 2 / 3 - i * 2) & 31;
            disc(cx + sin32[(k + 8) & 31] * 22 / 127, cy + sin32[k] * 22 / 127, 56 - i * 6, sp->accent, 255 - i * 38);
        }
    } else if (sp->anim == ANIM_DOTS) {
        splash_clear(cx - 40, cy - 10, 80, 20);
        for (int i = 0; i < 4; i++) {
            int s = sin32[(t - i * 4) & 31];
            disc(cx - 30 + i * 20, cy, 64 + s / 6, sp->accent, 150 + s * 100 / 127);
        }
    } else if (sp->anim == ANIM_WAVE) {
        splash_clear(cx - 60, cy - 20, 120, 40);
        for (int i = 0; i < 15; i++) {
            int h = 4 + (sin32[(t + i * 5) & 31] + 127) * 14 / 254;
            for (int y = -h; y <= h; y++)
                for (int x = 0; x < 4; x++) px(cx - 58 + i * 8 + x, cy + y, mix(sp->logo_a, sp->logo_b, i * 17));
        }
    }
}

static void splash_thread(void *a) {
    (void)a;
    for (u32 t = 0; !splash_stop && !user_owned && !panicking; t++) {
        splash_anim(t);
        ksleep_ms(33);
    }
}

void fb_splash_progress(int p) {
    if (p == 0 && sp && fb) {
        kthread_create(splash_thread, NULL, "splash");
        return;
    }
    if (p > progress) progress = p;
}

// ---- text console -------------------------------------------------------------------------------
#define FG 0xc8d0e0
#define BG 0x0b0e14
static u32 cx_, cy_, cols, lines;
static char *shadow;  // reading video memory back is far too slow

static void console_open(void) {
    if (console_shown || !fb) return;
    console_shown = true;
    splash_stop = true;
    rect(0, 0, W, H, BG);
}

void fb_console_write(const char *s, size_t n) {
    if (!fb || !console_ready || user_owned) return;
    console_open();
    for (; n--; s++) {
        if (*s == '\n' || cx_ >= cols) {
            cx_ = 0;
            cy_++;
        }
        if (cy_ >= lines) {  // scroll a quarter of the screen at a time
            u32 k = lines / 4 + 1;
            memmove(shadow, shadow + k * cols, (lines - k) * cols);
            memset(shadow + (lines - k) * cols, ' ', k * cols);
            for (u32 y = 0; y < lines; y++)
                for (u32 x = 0; x < cols; x++) glyph(x * 8, y * 16, shadow[y * cols + x], FG, BG);
            cy_ -= k;
        }
        if (*s == '\n') continue;
        if ((u8)*s < 32) continue;
        shadow[cy_ * cols + cx_] = *s;
        glyph(cx_++ * 8, cy_ * 16, *s, FG, BG);
    }
}

void fb_panic(const char *msg) {
    static char tail[4096];
    if (!fb) return;
    const u32 bg = 0x101526;
    rect(0, 0, W, H, bg);
    rect(0, 0, W, 4, 0xff5470);
    u32 x = W > 1000 ? 80 : 24, y = 60;
    text(x, y, "VectraOS stopped to protect your data", 0xffffff, bg);
    y += 32;
    text(x, y, "The kernel ran into a problem it cannot recover from. Hold the power button, then start again.",
        0xa8b4d8, bg);
    y += 40;
    text(x, y, msg, 0xff8fa3, bg);
    y += 40;
    size_t n = klog_read(tail, 0, 0), total = 0;
    (void)n;
    extern size_t klog_tail(char *buf, size_t n);
    total = klog_tail(tail, sizeof(tail) - 1);
    tail[total] = 0;
    u32 room = (H - y - 40) / 16, have = 0;
    char *s = tail + total;
    while (s > tail && have <= room)
        if (*--s == '\n') have++;
    if (*s == '\n') s++;
    for (char *l = s; *l && y + 16 < H; y += 16) {
        char *e = strchr(l, '\n');
        u32 xx = x;
        for (char *c = l; *c && c != e && xx + 8 < W; c++, xx += 8) glyph(xx, y, *c, 0x7f8bb0, bg);
        if (!e) break;
        l = e + 1;
    }
    if (fb_flush_hook) fb_flush_hook(0, 0, W, H);
}

// ---- /dev/fb0 -----------------------------------------------------------------------------------
static const u32 modes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 },
    { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1680, 1050 }, { 1600, 1200 }, { 1920, 1080 },
    { 1920, 1200 }, { 2048, 1152 }, { 2560, 1440 }, { 2560, 1600 }, { 0, 0 } };

static int fb_mmap(struct file *f, struct mm *mm, u64 *addr, u64 len, int prot, int flags, u64 off) {
    (void)f;
    (void)flags;
    u64 size = ALIGN_UP((u64)boot.fb_pitch * boot.fb_height + (boot.fb_phys & 4095), PAGE_SIZE);
    if (!fb || off || len > size) return -EINVAL;
    return mm_map_pfn(mm, addr, ALIGN_DOWN(boot.fb_phys, PAGE_SIZE), len, prot, VM_PFN | VM_WC | VM_SHARED);
}

static long fb_ioctl(struct file *f, u32 cmd, u64 arg) {
    (void)f;
    if (cmd == VXFB_INFO) {
        struct vx_fbinfo i = { .width = W,
            .height = H,
            .pitch = boot.fb_pitch,
            .bpp = boot.fb_bpp,
            .rs = boot.fb_rs,
            .gs = boot.fb_gs,
            .bs = boot.fb_bs,
            .rsz = boot.fb_rsz,
            .gsz = boot.fb_gsz,
            .bsz = boot.fb_bsz,
            .can_modeset = fb_modeset_hook != NULL,
            .needs_flush = fb_flush_hook != NULL };
        return copy_to_user((void *)arg, &i, sizeof(i));
    }
    if (cmd == VXFB_SETMODE) {
        u32 m[2];
        if (copy_from_user(m, (void *)arg, 8)) return -EFAULT;
        if (!fb_modeset_hook) return -ENODEV;
        if (m[0] < 640 || m[1] < 480 || m[0] > 7680 || m[1] > 4320) return -EINVAL;
        return fb_modeset_hook(m[0], m[1]);
    }
    if (cmd == VXFB_FLUSH) {
        u32 r[4];
        if (copy_from_user(r, (void *)arg, 16)) return -EFAULT;
        if (fb_flush_hook && r[0] < W && r[1] < H) fb_flush_hook(r[0], r[1], MIN(r[2], W - r[0]), MIN(r[3], H - r[1]));
        return 0;
    }
    if (cmd == VXFB_MODES) {
        if (!fb_modeset_hook) return 0;
        return copy_to_user((void *)arg, modes, sizeof(modes)) ? -EFAULT : (long)ARRAY_LEN(modes) - 1;
    }
    return -ENOTTY;
}

static int fb_users;

static void fb_release(struct file *f) {
    (void)f;
    if (--fb_users <= 0) {
        fb_users = 0;
        user_owned = false;
    }
}

static ssize_t fb_read(struct file *f, void *b, size_t n, s64 *pos) {  // screenshots by reading the device
    (void)f;
    u64 size = (u64)boot.fb_pitch * H;
    if (!fb || *pos < 0 || (u64)*pos >= size) return 0;
    n = MIN(n, size - *pos);
    if (copy_to_user(b, (void *)((u64)fb + *pos), n)) return -EFAULT;
    *pos += n;
    return n;
}

static int fb_open(struct file *f) {
    (void)f;
    user_owned = true;
    splash_stop = true;
    fb_users++;
    return 0;
}

static const struct file_ops fb_ops = {
    .open = fb_open, .mmap = fb_mmap, .ioctl = fb_ioctl, .release = fb_release, .read = fb_read
};

bool fb_owned_by_user(void) { return user_owned; }

void fb_set_mode_info(u64 phys, u32 w, u32 h, u32 pitch) {  // a driver changed the video mode
    boot.fb_phys = phys;
    boot.fb_width = w;
    boot.fb_height = h;
    boot.fb_pitch = pitch;
    W = w;
    H = h;
    S = pitch / 4;
    fb = mmio_map(phys, (u64)pitch * h, CACHE_WC);
    cols = MIN(W / 8, cols);
    lines = MIN(H / 16, lines);
}

void fb_init(void) {
    if (!boot.fb_phys || boot.fb_bpp != 32) return;
    W = boot.fb_width;
    H = boot.fb_height;
    S = boot.fb_pitch / 4;
    fb = mmio_map(boot.fb_phys, (u64)boot.fb_pitch * H, CACHE_WC);
    cols = W / 8;
    lines = H / 16;
    char name[32] = "aurora";
    cmdline_get("splash", name, sizeof(name));
    bool verbose = cmdline_has("verbose") || !strcmp(name, "text");
    if (!verbose) {
        sp = &splashes[0];
        for (u32 i = 0; i < ARRAY_LEN(splashes); i++)
            if (!strcmp(splashes[i].name, name)) sp = &splashes[i];
        splash_clear(0, 0, W, H);
        splash_logo();
        klog_to_screen = false;
    }
    if ((shadow = kmalloc(cols * lines))) {
        memset(shadow, ' ', cols * lines);
        console_ready = true;
    }
}

void fb_dev_init(void) {
    if (fb) devfs_add("fb0", S_IFCHR | 0660, make_dev(29, 0), &fb_ops, NULL);
}
