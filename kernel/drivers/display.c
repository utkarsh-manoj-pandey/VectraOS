// SPDX-License-Identifier: GPL-3.0-or-later
// Changing the resolution of virtual displays: Bochs/QEMU/VirtualBox (DISPI) and VMware SVGA II. Real graphics cards
// keep the mode their firmware set, which the bootloader chose from the monitor's own data.
#include "drivers.h"
#include "sched.h"

static struct pci_dev *dev;
static u64 vram;
static u16 io;

static void vbe(u16 i, u16 v) {
    outw(0x1CE, i);
    outw(0x1CF, v);
}

static u16 vbe_get(u16 i) {
    outw(0x1CE, i);
    return inw(0x1CF);
}

static int bochs_mode(u32 w, u32 h) {
    if ((u64)w * h * 4 > vram || w % 8) return -EINVAL;
    vbe(4, 0);
    vbe(1, w);
    vbe(2, h);
    vbe(3, 32);
    vbe(6, w);
    vbe(8, 0);
    vbe(9, 0);
    vbe(4, 0x41);
    if (vbe_get(1) != w || vbe_get(2) != h) return -EIO;
    fb_set_mode_info(dev->bar[0].base, w, h, vbe_get(6) * 4);
    return 0;
}

static bool bochs_probe(struct pci_dev *d) {
    if (!((d->vendor == 0x1234 && d->device == 0x1111) || (d->vendor == 0x80EE && d->device == 0xBEEF) ||
            (d->vendor == 0x1AF4 && d->device == 0x1050)) ||
        !d->bar[0].base || d->bar[0].io)
        return false;
    u16 id = vbe_get(0);
    if (id < 0xB0C2 || id > 0xB0CF) return false;
    dev = d;
    vram = d->bar[0].size;
    if (boot.fb_phys >= d->bar[0].base && boot.fb_phys < d->bar[0].base + vram) fb_modeset_hook = bochs_mode;
    return true;
}

PCI_DRIVER("bochs-display", bochs_probe);

static u32 svga(u32 r) {
    outl(io, r);
    return inl(io + 1);
}

static void svga_set(u32 r, u32 v) {
    outl(io, r);
    outl(io + 1, v);
}

static volatile u32 *fifo;
static u32 fifo_size;

static void svga_update(u32 x, u32 y, u32 w, u32 h) {  // the card redraws only what it is told about
    u32 cmd[5] = { 1, x, y, w, h }, next = fifo[2], max = fifo[1];
    for (int i = 0; i < 5; i++) {
        u32 after = next + 4 >= max ? fifo[0] : next + 4;
        // full: let it catch up
        if (after == fifo[3]) {
            svga_set(21, 1);
            for (int k = 0; k < 10000 && svga(22); k++);
            if (after == fifo[3]) return;
        }
        fifo[next / 4] = cmd[i];
        next = after;
    }
    barrier();
    fifo[2] = next;
}

static int svga_mode(u32 w, u32 h) {
    if (w > svga(4) || h > svga(5) || (u64)w * h * 4 > vram) return -EINVAL;
    svga_set(2, w);
    svga_set(3, h);
    svga_set(7, 32);
    svga_set(1, 1);
    if (!fb_flush_hook && fifo) {
        fifo[0] = 293 * 4;
        fifo[1] = fifo_size & ~3u;
        fifo[2] = fifo[3] = fifo[0];
        svga_set(20, 1);
        svga_set(45, 1);
        fb_flush_hook = svga_update;
    }
    fb_set_mode_info(svga(13) + svga(14), w, h, svga(12));
    svga_update(0, 0, w, h);
    return 0;
}

static bool svga_probe(struct pci_dev *d) {
    if (d->vendor != 0x15AD || d->device != 0x0405 || !d->bar[0].io) return false;
    pci_enable(d);
    dev = d;
    io = d->bar[0].base;
    svga_set(0, 0x90000002);
    if (svga(0) != 0x90000002) return false;
    vram = svga(15);
    fifo_size = svga(19);
    if (d->bar[2].base && fifo_size >= 65536) fifo = mmio_map(d->bar[2].base, fifo_size, CACHE_WB);
    if (!fifo) return false;
    fb_modeset_hook = svga_mode;
    return true;
}

PCI_DRIVER("vmware-svga", svga_probe);
