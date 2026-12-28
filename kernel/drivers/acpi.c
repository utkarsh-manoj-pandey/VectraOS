// SPDX-License-Identifier: GPL-3.0-or-later
// /dev/acpi: tables, registers and the interrupt for the service that runs the firmware's own code (user/base/vacpi.c).
// That code is an interpreter of 1500 lines working on data nobody here has written, so it does not run in the kernel.
#include "fs.h"
#include "hid.h"

static struct waitq wq = { LIST_INIT(wq.head) };
static u32 events, seen, sci;
static bool ready, masked, level;

static void sci_irq(void *arg) {
    (void)arg;
    events++;
    if (level) {  // it stays on until the service has seen to its cause
        masked = true;
        ioapic_mask(sci, true);
    }
    wake_all(&wq);
}

static void arm(void) {
    if (!ready) {
        ready = true;
        int i = acpi.sci_irq & 15;
        bool own = acpi.sci_irq < 16 && acpi.iso[i].set, low = !own || (acpi.iso[i].flags & 3) != 1;
        level = !own || (acpi.iso[i].flags >> 2 & 3) != 1;
        sci = own ? acpi.iso[i].gsi : acpi.sci_irq;
        int e = irq_route_gsi(sci, level, low, sci_irq, NULL, "acpi");
        if (e < 0) kprintf("acpi: interrupt %u cannot be used (error %d)\n", sci, -e);
    } else if (masked) {
        masked = false;
        ioapic_mask(sci, false);
    }
}

static ssize_t acpi_read(struct file *f, void *buf, size_t n, s64 *pos) {
    (void)pos;
    u32 v = events - seen;
    if (n < sizeof(v)) return -EINVAL;
    if (!v) {
        arm();
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        long e = wait_event_intr(wq, events != seen);
        if (e) return e;
        v = events - seen;
    }
    seen += v;
    return copy_to_user(buf, &v, sizeof(v)) ? -EFAULT : (ssize_t)sizeof(v);
}

static u32 acpi_poll(struct file *f, struct poll_table *pt) {
    (void)f;
    poll_wait(&wq, pt);
    if (events != seen) return POLLIN | POLLRDNORM;
    arm();
    return 0;
}

static void *place(u64 phys) {  // cached or not: the firmware has told the CPU which kind of memory it is
    static struct {
        u64 page;
        void *at;
    } map[1024];
    static int n;
    u64 p = phys >> PAGE_SHIFT;
    int i = (p ^ p >> 10) & 1023;
    while (map[i].at && map[i].page != p) i = (i + 1) & 1023;
    if (!map[i].at) {
        if (n > 900) return NULL;
        n++;
        map[i].page = p;
        map[i].at = mmio_map(p << PAGE_SHIFT, PAGE_SIZE, CACHE_WB);
    }
    return (u8 *)map[i].at + (phys & (PAGE_SIZE - 1));
}

static int memory(struct vx_acpi_access *a) {
    u32 bits, x;
    cpuid(0x80000008, 0, &bits, &x, &x, &x);
    if (a->addr >> (bits & 0xff) || phys_is_ram(a->addr)) return -EPERM;
    u8 *p = place(a->addr);
    if (!p) return -ENOMEM;
    if (a->what == 2) {
        u32 was = a->expect;
        if (a->bytes != 4 || a->addr & 3) return -EINVAL;
        __atomic_compare_exchange_n((u32 *)p, &was, (u32)a->value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        a->value = was;
    } else if (a->addr & (a->bytes - 1)) {  // not aligned: byte by byte, over the end of a page if it must be
        u64 v = 0;
        for (u32 i = 0; i < a->bytes; i++) {
            struct vx_acpi_access b = {
                .bytes = 1, .what = a->what, .addr = a->addr + i, .value = a->value >> (i * 8)
            };
            int e = memory(&b);
            if (e) return e;
            v |= (b.value & 0xff) << (i * 8);
        }
        a->value = v;
    } else if (a->what) {
        if (a->bytes == 1) *(volatile u8 *)p = a->value;
        else if (a->bytes == 2) *(volatile u16 *)p = a->value;
        else if (a->bytes == 4) *(volatile u32 *)p = a->value;
        else *(volatile u64 *)p = a->value;
    } else {
        a->value = a->bytes == 1 ? *(volatile u8 *)p
            : a->bytes == 2      ? *(volatile u16 *)p
            : a->bytes == 4      ? *(volatile u32 *)p
                                 : *(volatile u64 *)p;
    }
    return 0;
}

static int ports(struct vx_acpi_access *a) {
    if (a->addr > 0xFFFF || a->bytes == 8 || a->what > 1) return -EINVAL;
    u16 p = a->addr;
    if (a->what) {
        if (a->bytes == 1) outb(p, a->value);
        else if (a->bytes == 2) outw(p, a->value);
        else outl(p, a->value);
    } else {
        a->value = a->bytes == 1 ? inb(p) : a->bytes == 2 ? inw(p) : inl(p);
    }
    return 0;
}

static int config(struct vx_acpi_access *a) {
    struct pci_dev d = { .bus = a->addr >> 20, .dev = a->addr >> 15 & 31, .fn = a->addr >> 12 & 7 };
    u32 reg = a->addr & 0xfff;
    if (a->what > 1 || a->addr >> 28 || a->bytes == 8 || reg & (a->bytes - 1)) return -EINVAL;
    if (reg > 0xFF) {  // only reachable through memory, at the place that the MCFG table gives
        u8 *t = acpi_find_table("MCFG");
        for (u32 i = 44; t && i + 16 <= *(u32 *)(t + 4); i += 16)
            if (!*(u16 *)(t + i + 8) && d.bus >= t[i + 10] && d.bus <= t[i + 11]) {
                struct vx_acpi_access m = *a;
                m.addr = *(u64 *)(t + i) + a->addr;
                int e = memory(&m);
                a->value = m.value;
                return e;
            }
        a->value = ~0UL;
        return 0;
    }
    if (a->what) {
        if (a->bytes == 1) pci_write8(&d, reg, a->value);
        else if (a->bytes == 2) pci_write16(&d, reg, a->value);
        else pci_write32(&d, reg, a->value);
    } else {
        a->value = a->bytes == 1 ? pci_read8(&d, reg) : a->bytes == 2 ? pci_read16(&d, reg) : pci_read32(&d, reg);
    }
    return 0;
}

static long acpi_ioctl(struct file *f, u32 cmd, u64 arg) {
    (void)f;
    if (cmd == VXACPI_TABLE) {
        struct vx_acpi_table t;
        void *p;
        u32 len;
        if (copy_from_user(&t, (void *)arg, sizeof(t))) return -EFAULT;
        if (t.index > 4096 || !acpi_table(t.index, &p, &len)) return -ENOENT;
        if (!p) return 0;
        return copy_to_user((void *)t.data, p, MIN(len, t.size)) ? -EFAULT : (long)len;
    }
    if (cmd == VXACPI_ACCESS) {
        struct vx_acpi_access a;
        if (copy_from_user(&a, (void *)arg, sizeof(a))) return -EFAULT;
        if (a.space > 2 || a.what > 2 || !a.bytes || a.bytes > 8 || a.bytes & (a.bytes - 1)) return -EINVAL;
        int e = a.space == 0 ? memory(&a) : a.space == 1 ? ports(&a) : config(&a);
        if (!e && copy_to_user((void *)arg, &a, sizeof(a))) e = -EFAULT;
        return e;
    }
    if (cmd == VXACPI_PAD) {
        struct vx_i2c_hid h;
        if (copy_from_user(&h, (void *)arg, sizeof(h))) return -EFAULT;
        h.name[sizeof(h.name) - 1] = 0;
        return i2c_hid_add(&h);
    }
    return -ENOTTY;
}

static int acpi_open(struct file *f) {
    static const struct file_ops ops = { .read = acpi_read, .poll = acpi_poll, .ioctl = acpi_ioctl };
    if (current->proc->cred.euid) return -EPERM;
    f->ops = &ops;
    return 0;
}

void acpi_dev_init(void) {
    static const struct file_ops dev = { .open = acpi_open };
    if (boot.rsdp_phys) devfs_add("acpi", S_IFCHR | 0600, make_dev(10, 62), &dev, NULL);
}
