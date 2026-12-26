// SPDX-License-Identifier: GPL-3.0-or-later
// Small devices: /dev/null and friends, the random generator, the kernel log and the serial port.
#include "crypto.h"
#include "drivers.h"
#include "fs.h"

// ---- random numbers: a ChaCha20 generator, rekeyed after every request --------------------------
static u32 rng_key[8];
static u64 rng_ctr;
static bool rng_ready;

void random_add_entropy(u64 v) {
    static u32 slot;
    u64 t = rdtsc() ^ (v * 0x9E3779B97F4A7C15UL);
    rng_key[slot++ & 7] ^= (u32)t ^ (u32)(t >> 32);
}

static void rng_seed(void) {
    for (int i = 0; i < 8; i++) {
        u64 v = 0;
        if (cpu_feat.rdrand)
            for (int k = 0; k < 10; k++) {
                u8 ok;
                asm volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok));
                if (ok) break;
            }
        rng_key[i] ^= (u32)v ^ (u32)(v >> 32) ^ (u32)rdtsc() ^ (u32)boot.entropy[i] ^ (u32)(boot.entropy[i] >> 32);
        for (int k = 0; k < 50; k++) cpu_relax();  // timing jitter between samples
    }
    rng_ready = true;
}

void random_bytes(void *buf, size_t n) {
    u64 f = irq_save();
    if (!rng_ready) rng_seed();
    u8 *p = buf, block[64];
    while (n) {
        chacha20_block(rng_key, rng_ctr++, 0, block);
        size_t c = MIN(n, sizeof(block));
        memcpy(p, block, c);
        p += c;
        n -= c;
    }
    chacha20_block(rng_key, rng_ctr++, 1, block);  // old output cannot be reconstructed from the new key
    for (int i = 0; i < 8; i++) rng_key[i] ^= ((u32 *)block)[i];
    memset(block, 0, sizeof(block));
    irq_restore(f);
}

ssize_t random_to_user(void *b, size_t n) {
    u8 t[1024];
    for (size_t o = 0, c; o < n; o += c) {
        c = MIN(n - o, sizeof(t));
        random_bytes(t, c);
        if (copy_to_user((u8 *)b + o, t, c)) return -EFAULT;
        if (!breathe() || signal_pending(current)) n = o + c;  // as much as there is
    }
    memset(t, 0, sizeof(t));
    return n;
}

static ssize_t null_read(struct file *f, void *b, size_t n, s64 *p) {
    (void)f;
    (void)b;
    (void)n;
    (void)p;
    return 0;
}

static ssize_t null_write(struct file *f, const void *b, size_t n, s64 *p) {
    (void)f;
    (void)b;
    (void)p;
    return n;
}

static ssize_t zero_read(struct file *f, void *b, size_t n, s64 *p) {
    (void)f;
    (void)p;
    for (size_t o = 0, c; o < n; o += c) {
        c = MIN(n - o, 64 * KB);
        if (clear_user((u8 *)b + o, c)) return -EFAULT;
        if (!breathe() || signal_pending(current)) return o + c;
    }
    return n;
}

static ssize_t full_write(struct file *f, const void *b, size_t n, s64 *p) {
    (void)f;
    (void)b;
    (void)n;
    (void)p;
    return -ENOSPC;
}

static ssize_t rnd_read(struct file *f, void *b, size_t n, s64 *p) {
    (void)f;
    (void)p;
    return random_to_user(b, n);
}

static ssize_t rnd_write(struct file *f, const void *b, size_t n, s64 *p) {
    (void)f;
    (void)p;
    u64 v;
    for (size_t o = 0; o + 8 <= n && o < 4096; o += 8) {
        if (copy_from_user(&v, (const u8 *)b + o, 8)) return -EFAULT;
        random_add_entropy(v);
    }
    return n;
}

static int zero_mmap(struct file *f, struct mm *mm, u64 *addr, u64 len, int prot, int flags, u64 off) {
    (void)f;
    (void)off;
    long r = mm_mmap(mm, *addr, len, prot, flags | MAP_ANONYMOUS | MAP_FIXED, NULL, 0);
    return r < 0 ? r : 0;
}

static const struct file_ops null_ops = { .read = null_read, .write = null_write },
                             zero_ops = { .read = zero_read, .write = null_write, .mmap = zero_mmap },
                             full_ops = { .read = zero_read, .write = full_write },
                             rnd_ops = { .read = rnd_read, .write = rnd_write };

// ---- kernel log ---------------------------------------------------------------------------------
static char klog[128 * KB];
static size_t klog_total;
bool klog_to_screen = true;
volatile bool panicking;

static void log_write(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) klog[klog_total++ % sizeof(klog)] = s[i];
    serial_write(s, n);
    if (klog_to_screen) fb_console_write(s, n);
}

size_t klog_read(char *buf, size_t n, size_t off) {
    size_t start = klog_total > sizeof(klog) ? klog_total - sizeof(klog) : 0, i = 0;
    for (size_t at = start + off; at < klog_total && i < n; at++) buf[i++] = klog[at % sizeof(klog)];
    return i;
}

size_t klog_tail(char *buf, size_t n) {
    size_t c = MIN(n, MIN(klog_total, sizeof(klog)));
    for (size_t i = 0; i < c; i++) buf[i] = klog[(klog_total - c + i) % sizeof(klog)];
    return c;
}

void kprintf(const char *fmt, ...) {
    char b[512], line[560];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    for (char *c = b; *c; c++)  // names come from programs: nothing that could steer the terminal that shows the log
        if (((u8)*c < ' ' && *c != '\n' && *c != '\t') || *c == 0x7f) *c = '?';
    u64 t = boot.tsc_hz ? now_ns() / 1000 : 0;
    int n = snprintf(line, sizeof(line), "[%4lu.%06lu] %s", t / 1000000, t % 1000000, b);
    u64 f = irq_save();
    log_write(line, MIN(n, (int)sizeof(line) - 1));
    irq_restore(f);
}

void backtrace(u64 rbp) {
    kprintf(" backtrace:");
    char b[32];
    for (int i = 0; i < 16 && rbp > 0xffff800000000000UL && !(rbp & 7); i++) {
        u64 *f = (u64 *)rbp;
        if (!f[1]) break;
        int n = snprintf(b, sizeof(b), " %lx", f[1] - boot.kernel_virt + 0xffffffff80000000UL);
        log_write(b, n);
        if (f[0] <= rbp) break;
        rbp = f[0];
    }
    log_write("\n", 1);
}

void __noreturn panic(const char *fmt, ...) {
    cli();
    char b[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (!atomic_xchg(&panicking, true)) {
        if (ncpus > 1) lapic_ipi_others(2 | 0x400);  // NMI: reaches CPUs that have interrupts off
        kprintf("KERNEL PANIC: %s\n", b);
        backtrace((u64)__builtin_frame_address(0));
        fb_panic(b);
        if (cmdline_has("panic=exit")) outl(0xf4, 0x7f);  // QEMU debug-exit device, used by the test harness
    }
    for (;;) asm volatile("cli; hlt");
}

// ---- serial port --------------------------------------------------------------------------------
static bool serial_ok;

void serial_init(void) {
    outb(0x3F8 + 1, 0);
    outb(0x3F8 + 3, 0x80);
    outb(0x3F8, 1);
    outb(0x3F8 + 1, 0);
    outb(0x3F8 + 3, 3);
    outb(0x3F8 + 2, 0xC7);
    outb(0x3F8 + 4, 0x1E);  // loopback test: is there a UART at all?
    outb(0x3F8, 0xAE);
    for (int i = 0; i < 1000 && !(inb(0x3F8 + 5) & 1); i++) io_wait();
    serial_ok = inb(0x3F8) == 0xAE;
    outb(0x3F8 + 4, 0x0F);
}

void serial_write(const char *s, size_t n) {
    if (!serial_ok) return;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n' && !(i && s[i - 1] == '\r')) {
            for (int k = 0; k < 100000 && !(inb(0x3FD) & 0x20); k++);
            outb(0x3F8, '\r');
        }
        for (int k = 0; k < 100000 && !(inb(0x3FD) & 0x20); k++);
        outb(0x3F8, s[i]);
    }
}

static void serial_irq(void *a) {
    (void)a;
    while (inb(0x3FD) & 1) console_input(inb(0x3F8));
}

void serial_late_init(void) {
    if (serial_ok) {
        irq_route_isa(4, serial_irq, NULL, "serial");
        outb(0x3F8 + 1, 1);
    }
}

// ---- hot-plug notification ----------------------------------------------------------------------
// in the order of struct vx_hotplug
static struct {
    u32 count[HP_KINDS];
    struct waitq wq;
} hp = { .wq = { LIST_INIT(hp.wq.head) } };

void hotplug_in_use(int kind, int change) {
    u64 f = irq_save();
    hp.count[kind] += change;
    wake_all(&hp.wq);
    irq_restore(f);
}

void hotplug_notify(int kind) { hotplug_in_use(kind, 1); }

static int hp_open(struct file *f) {
    f->priv = kzalloc(sizeof(struct vx_hotplug));
    return f->priv ? 0 : -ENOMEM;
}

static void hp_release(struct file *f) { kfree(f->priv); }

static ssize_t hp_read(struct file *f, void *b, size_t n, s64 *p) {
    (void)p;
    struct vx_hotplug v;
    _Static_assert(sizeof(v) == sizeof(hp.count), "one number for every kind");
    if (n < sizeof(v)) return -EINVAL;
    memcpy(&v, hp.count, sizeof(v));
    memcpy(f->priv, &v, sizeof(v));
    return copy_to_user(b, &v, sizeof(v)) ? -EFAULT : (ssize_t)sizeof(v);
}

static u32 hp_poll(struct file *f, struct poll_table *pt) {
    poll_wait(&hp.wq, pt);
    return memcmp(f->priv, hp.count, sizeof(hp.count)) ? POLLIN | POLLRDNORM : 0;
}

static const struct file_ops hp_ops = { .open = hp_open, .release = hp_release, .read = hp_read, .poll = hp_poll };

void dev_misc_init(void) {
    devfs_add("hotplug", S_IFCHR | 0666, make_dev(10, 61), &hp_ops, NULL);
    devfs_add("null", S_IFCHR | 0666, make_dev(1, 3), &null_ops, NULL);
    devfs_add("zero", S_IFCHR | 0666, make_dev(1, 5), &zero_ops, NULL);
    devfs_add("full", S_IFCHR | 0666, make_dev(1, 7), &full_ops, NULL);
    devfs_add("random", S_IFCHR | 0666, make_dev(1, 8), &rnd_ops, NULL);
    devfs_add("urandom", S_IFCHR | 0666, make_dev(1, 9), &rnd_ops, NULL);
}
