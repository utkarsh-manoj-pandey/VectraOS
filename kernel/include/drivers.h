// SPDX-License-Identifier: GPL-3.0-or-later
// Device discovery and driver registration.
#pragma once
#include "x86.h"

extern volatile bool panicking;

// ---- ACPI ----
struct acpi_info {
    u32 lapic_phys;
    int nioapic;
    struct {
        u32 id, phys, gsi_base, count;
        volatile u32 *regs;
    } ioapic[8];
    // legacy IRQ overrides
    struct {
        u32 gsi;
        u16 flags;
        bool set;
    } iso[16];
    u64 hpet_phys, dsdt_phys;
    u32 pm1a_cnt, pm1b_cnt, pm_timer, smi_cmd, sci_irq;
    u8 acpi_enable, s5a, s5b;
    bool have_s5;
    u8 reset_space, reset_value;
    u64 reset_addr;
    u8 century_reg;
};

extern struct acpi_info acpi;
void acpi_init(void);
void *acpi_find_table(const char *sig);
bool acpi_table(int i, void **table, u32 *len);  // number i, NULL if damaged; false: there are no more
void acpi_dev_init(void);

// ---- PCI ----
struct pci_dev {
    u8 bus, dev, fn;
    u16 vendor, device;
    u8 class, subclass, progif, rev, irq_line, irq_pin;
    u16 subvendor, subdevice;
    struct {
        u64 base, size;
        bool io, is64, prefetch;
    } bar[6];
    const char *driver;
};

extern struct pci_dev pci_devs[128];
extern int pci_count;
u32 pci_read32(struct pci_dev *d, int off);
u16 pci_read16(struct pci_dev *d, int off);
u8 pci_read8(struct pci_dev *d, int off);
void pci_write32(struct pci_dev *d, int off, u32 v);
void pci_write16(struct pci_dev *d, int off, u16 v);
void pci_write8(struct pci_dev *d, int off, u8 v);
void pci_enable(struct pci_dev *d);           // memory + I/O decoding, bus mastering, D0
int pci_find_cap(struct pci_dev *d, int id);  // config offset or 0
bool pci_enable_msi(struct pci_dev *d, irq_handler_t fn, void *arg, const char *name);  // MSI-X or MSI
bool pci_enable_irq(struct pci_dev *d, irq_handler_t fn, void *arg, const char *name);  // MSI, else INTx; false = poll
void *pci_map_bar(struct pci_dev *d, int n);
void pci_init(void);

struct driver {
    const char *name;
    bool (*probe)(struct pci_dev *d);  // claims the device by returning true
};

#define PCI_DRIVER(nm, fn) static const struct driver __drv_##fn __attribute__((section(".drivers"), used)) = { nm, fn }

// ---- input ----
void input_event(int type, int code, int value);
void input_init(void);
void ps2_init(void);

// ---- display ----
void fb_init(void);
void fb_splash_progress(int percent);
void fb_console_write(const char *s, size_t n);
void fb_panic(const char *msg);
bool fb_owned_by_user(void);
extern int (*fb_modeset_hook)(u32 w, u32 h);
extern void (*fb_flush_hook)(u32 x, u32 y, u32 w, u32 h);  // set when the display has to be told what changed
void fb_set_mode_info(u64 phys, u32 w, u32 h, u32 pitch);

// ---- misc devices ----
void serial_init(void);
void serial_write(const char *s, size_t n);
void serial_late_init(void);
void rtc_write(s64 unix_time);
void dev_misc_init(void);
void usb_init(void);
void audio_init(void);

// ---- audio ----
struct audio_hw {
    // the card with the highest priority plays
    char name[48];
    void *priv;
    int priority;
    // playback; start fills its buffers through audio_mix()
    void (*start)(void *priv);
    void (*stop)(void *priv);
    void (*rec_start)(void *priv);
    void (*rec_stop)(void *priv);
    bool headphones;
};

void audio_register(struct audio_hw *hw);
bool audio_mix(s16 *out, int frames);  // from the interrupt handler; false: nothing has played for a while, stop
void audio_recorded(const s16 *in, int frames);

// ---- hot-plug notification ----
enum { HP_BLOCK, HP_NET, HP_INPUT, HP_AUDIO, HP_VIDEO, HP_CAMERAS, HP_MICROPHONES, HP_KINDS };
void hotplug_notify(int kind);
// HP_CAMERAS or HP_MICROPHONES: one more (1) or one less (-1) is switched on
void hotplug_in_use(int kind, int change);

// ---- network devices ----
struct netdev {
    char name[16];
    const char *driver;
    u8 mac[6];
    bool link;
    int mtu;
    int (*send)(struct netdev *nd, const void *frame, int len);
    void (*poll)(struct netdev *nd);  // drain the receive ring, called from the network thread
    void *priv;
    u64 rx_bytes, tx_bytes;
    u32 ip, mask, gateway, dns;  // network byte order
    bool dhcp, up;
    void *np;  // private to the IP stack
    struct netdev *next;
};

extern struct netdev *netdevs;
void netdev_register(struct netdev *nd);
void netdev_unregister(struct netdev *nd);
void netdev_kick(void);  // from an IRQ handler: work is waiting
void net_receive(struct netdev *nd, const void *frame, int len);
void net_init(void);

// ---- waiting for hardware ----
// Waits until cond holds, woken by the device's interrupt. If interrupts turn out not to arrive (wrong routing on some
// boards) it falls back to polling: *lost counts completions that were found without an interrupt.
#define wait_hw(wq, cond, ns, lost)                                                                \
    ({                                                                                             \
        u64 _end = now_ns() + (ns);                                                                \
        bool _ok;                                                                                  \
        for (;;) {                                                                                 \
            _ok = (cond);                                                                          \
            if (_ok || now_ns() >= _end) break;                                                    \
            long _t = __wait_event(wq, cond, T_SLEEP, now_ns() + ((lost) > 3 ? 50000 : 20000000)); \
            if (_t == -ETIMEDOUT && (cond) && (lost) <= 3) (lost)++;                               \
        }                                                                                          \
        _ok;                                                                                       \
    })
void at_shutdown(void (*fn)(void *), void *arg);  // run before power off or restart, newest first
void run_shutdown_hooks(void);

// ---- virtio (PCI, version 1) ----
struct vring_desc {
    u64 addr;
    u32 len;
    u16 flags, next;
};

struct vq {
    int index;
    u16 size, nfree, free_head, last_used;
    struct vring_desc *desc;
    volatile u16 *avail, *used;
    volatile u16 *doorbell;
    void **token;
};

struct vbuf {
    u64 phys;
    u32 len;
    bool device_writes;
};

struct virtio_dev {
    struct pci_dev *pci;
    volatile u8 *common, *isr, *cfg, *notify;
    u32 notify_mult;
    u64 features;
};

bool virtio_start(struct virtio_dev *v, struct pci_dev *d, u64 wanted);
bool virtio_queue(struct virtio_dev *v, struct vq *q, int index, int max_size);
void virtio_ready(struct virtio_dev *v);
bool vq_add(struct vq *q, const struct vbuf *b, int n, void *token);  // false: ring full
void vq_kick(struct vq *q);
void *vq_pop(struct vq *q, u32 *len);  // NULL: nothing finished
