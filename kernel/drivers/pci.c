// SPDX-License-Identifier: GPL-3.0-or-later
// PCI enumeration, BARs, MSI/MSI-X, and matching devices to drivers.
#include "drivers.h"
#include "sched.h"

struct pci_dev pci_devs[128];
int pci_count;
extern const struct driver __drivers_start[], __drivers_end[];

static u32 cfg_addr(struct pci_dev *d, int off) {
    return 0x80000000u | (u32)d->bus << 16 | (u32)d->dev << 11 | (u32)d->fn << 8 | (off & 0xFC);
}

u32 pci_read32(struct pci_dev *d, int off) {
    u64 f = irq_save();
    outl(0xCF8, cfg_addr(d, off));
    u32 v = inl(0xCFC);
    irq_restore(f);
    return v;
}

u16 pci_read16(struct pci_dev *d, int off) { return pci_read32(d, off) >> ((off & 2) * 8); }
u8 pci_read8(struct pci_dev *d, int off) { return pci_read32(d, off) >> ((off & 3) * 8); }

void pci_write32(struct pci_dev *d, int off, u32 v) {
    u64 f = irq_save();
    outl(0xCF8, cfg_addr(d, off));
    outl(0xCFC, v);
    irq_restore(f);
}

void pci_write16(struct pci_dev *d, int off, u16 v) {
    u64 f = irq_save();
    outl(0xCF8, cfg_addr(d, off));
    outw(0xCFC + (off & 2), v);
    irq_restore(f);
}

void pci_write8(struct pci_dev *d, int off, u8 v) {
    u64 f = irq_save();
    outl(0xCF8, cfg_addr(d, off));
    outb(0xCFC + (off & 3), v);
    irq_restore(f);
}

int pci_find_cap(struct pci_dev *d, int id) {
    if (!(pci_read16(d, 6) & 0x10)) return 0;
    int p = pci_read8(d, 0x34) & 0xFC;
    for (int i = 0; i < 48 && p; i++) {
        if (pci_read8(d, p) == id) return p;
        p = pci_read8(d, p + 1) & 0xFC;
    }
    return 0;
}

void pci_enable(struct pci_dev *d) {
    int pm = pci_find_cap(d, 1);
    if (pm && (pci_read16(d, pm + 4) & 3)) {
        pci_write16(d, pm + 4, pci_read16(d, pm + 4) & ~3);
        udelay(10000);
    }
    pci_write16(d, 4, pci_read16(d, 4) | 7);
}

void *pci_map_bar(struct pci_dev *d, int n) {
    return n < 6 && d->bar[n].base && !d->bar[n].io ? mmio_map(d->bar[n].base, d->bar[n].size, CACHE_UC) : NULL;
}

bool pci_enable_msi(struct pci_dev *d, irq_handler_t fn, void *arg, const char *name) {
    if (cmdline_has("nomsi")) return false;
    int msix = pci_find_cap(d, 0x11), msi = pci_find_cap(d, 5);
    if (!msix && !msi) return false;
    int v = irq_alloc_vector(fn, arg, name);
    if (v < 0) return false;
    u32 addr = 0xFEE00000 | cpus[0].lapic << 12;
    if (msix) {
        u32 t = pci_read32(d, msix + 4);
        int bar = t & 7;
        if (bar < 6 && d->bar[bar].base) {
            volatile u32 *tab = mmio_map(d->bar[bar].base + (t & ~7u), 16, CACHE_UC);
            // enabled but masked while programming
            pci_write16(d, msix + 2, (pci_read16(d, msix + 2) & 0x7ff) | 0xC000);
            tab[0] = addr;
            tab[1] = 0;
            tab[2] = v;
            tab[3] = 0;
            pci_write16(d, msix + 2, (pci_read16(d, msix + 2) & 0x7ff) | 0x8000);
            pci_write16(d, 4, pci_read16(d, 4) | 0x400);
            return true;
        }
        if (!msi) {
            irq_free_vector(v);
            return false;
        }
    }
    u16 c = pci_read16(d, msi + 2);
    pci_write32(d, msi + 4, addr);
    if (c & 0x80) {
        pci_write32(d, msi + 8, 0);
        pci_write16(d, msi + 12, v);
    } else pci_write16(d, msi + 8, v);
    pci_write16(d, msi + 2, (c & ~0x70) | 1);
    pci_write16(d, 4, pci_read16(d, 4) | 0x400);
    return true;
}

// Legacy interrupts: without an AML interpreter the I/O APIC routing is unknown, so use the line the firmware assigned
// through the 8259-compatible mapping. Shared lines call every registered handler.
static struct {
    irq_handler_t fn;
    void *arg;
    int next;
} shared[32];

static int nshared, line_head[16];
static bool line_on[16];

static void shared_irq(void *a) {
    for (int i = line_head[(u64)a]; i; i = shared[i - 1].next) shared[i - 1].fn(shared[i - 1].arg);
}

bool pci_enable_irq(struct pci_dev *d, irq_handler_t fn, void *arg, const char *name) {
    if (pci_enable_msi(d, fn, arg, name)) return true;
    int l = d->irq_line;
    if (!d->irq_pin || !l || l > 15 || nshared >= 32) return false;
    extern int irq_route_pci(int line, irq_handler_t fn, void *arg, const char *name);
    shared[nshared] = (typeof(shared[0])){ fn, arg, line_head[l] };
    line_head[l] = ++nshared;
    if (!line_on[l]) {
        if (irq_route_pci(l, shared_irq, (void *)(u64)l, name) < 0) return false;
        line_on[l] = true;
    }
    return true;
}

static void read_bars(struct pci_dev *d) {
    u16 cmd = pci_read16(d, 4);
    pci_write16(d, 4, cmd & ~3);  // stop decoding while sizing
    for (int i = 0; i < 6; i++) {
        int off = 0x10 + i * 4;
        u32 v = pci_read32(d, off);
        pci_write32(d, off, ~0u);
        u32 m = pci_read32(d, off);
        pci_write32(d, off, v);
        if (!m || m == ~0u) {
            if (!m) continue;
        }
        if (v & 1) {
            d->bar[i].io = true;
            d->bar[i].base = v & ~3u;
            d->bar[i].size = (~(m & ~3u) + 1) & 0xffff;
            continue;
        }
        d->bar[i].prefetch = v & 8;
        if ((v & 6) == 4 && i < 5) {
            u32 hi = pci_read32(d, off + 4);
            pci_write32(d, off + 4, ~0u);
            u32 mh = pci_read32(d, off + 4);
            pci_write32(d, off + 4, hi);
            u64 mask = ((u64)mh << 32) | (m & ~15u);
            d->bar[i].is64 = true;
            d->bar[i].base = ((u64)hi << 32) | (v & ~15u);
            d->bar[i].size = ~mask + 1;
            i++;
        } else {
            d->bar[i].base = v & ~15u;
            d->bar[i].size = (u32)(~(m & ~15u) + 1);
        }
    }
    pci_write16(d, 4, cmd);
}

static void scan_bus(int bus, int depth) {
    for (int dev = 0; dev < 32; dev++)
        for (int fn = 0; fn < 8; fn++) {
            struct pci_dev t = { .bus = bus, .dev = dev, .fn = fn };
            u32 id = pci_read32(&t, 0);
            if ((id & 0xffff) == 0xffff || !id) {
                if (!fn) break;
                continue;
            }
            u8 ht = pci_read8(&t, 0x0E);
            if (pci_count < 128) {
                struct pci_dev *d = &pci_devs[pci_count++];
                *d = t;
                d->vendor = id;
                d->device = id >> 16;
                u32 c = pci_read32(d, 8);
                d->rev = c;
                d->progif = c >> 8;
                d->subclass = c >> 16;
                d->class = c >> 24;
                if ((ht & 0x7f) == 0) {
                    read_bars(d);
                    d->subvendor = pci_read16(d, 0x2C);
                    d->subdevice = pci_read16(d, 0x2E);
                }
                d->irq_line = pci_read8(d, 0x3C);
                d->irq_pin = pci_read8(d, 0x3D);
            }
            if ((ht & 0x7f) == 1 && depth < 16) {
                int sec = pci_read8(&t, 0x19);
                if (sec > bus) scan_bus(sec, depth + 1);
            }
            if (!fn && !(ht & 0x80)) break;
        }
}

void pci_init(void) {
    scan_bus(0, 0);
    if (pci_count == 0) {
        kprintf("pci: no devices found\n");
        return;
    }
    struct pci_dev root = { 0 };
    if (pci_read8(&root, 0x0E) & 0x80)
        for (int f = 1; f < 8; f++) {
            struct pci_dev h = { .fn = f };
            if (pci_read16(&h, 0) != 0xffff && pci_read8(&h, 0x0B) == 6 && pci_read8(&h, 0x0A) == 0) scan_bus(f, 0);
        }
    for (int i = 0; i < pci_count; i++) {
        struct pci_dev *d = &pci_devs[i];
        for (const struct driver *r = __drivers_start; r < __drivers_end; r++)
            if (r->probe(d)) {
                d->driver = r->name;
                break;
            }
        kprintf("pci: %02x:%02x.%d %04x:%04x class %02x%02x%s%s\n", d->bus, d->dev, d->fn, d->vendor, d->device,
            d->class, d->subclass, d->driver ? " -> " : "", d->driver ? d->driver : "");
    }
}
