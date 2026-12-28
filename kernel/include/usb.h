// SPDX-License-Identifier: GPL-3.0-or-later
// USB core: devices, transfers and what class drivers need. One kernel thread does all enumeration and removal.
#pragma once
#include "drivers.h"
#include "fs.h"

enum { USB_FULL = 1, USB_LOW, USB_HIGH, USB_SUPER, USB_SUPERPLUS };
struct usb_dev;

struct urb {
    // endpoint address, bit 7 = in
    struct usb_dev *dev;
    u8 ep;
    // physically contiguous buffer
    u64 phys;
    u32 len, actual;
    // 0, -EPIPE (stall), -EIO, -ENODEV
    int status;
    volatile bool done;
    // runs in interrupt context; NULL wakes dev->wq
    void (*complete)(struct urb *u);
    void *ctx;
    // zlp: end an exact multiple of the packet size with an empty packet
    u8 setup[8];
    bool zlp;
    int trbs, niso;
    struct urb_iso {
        u32 off, len, actual;
        int status;
    } *iso;
};

// bytes: per interval, SuperSpeed only
struct usb_ep {
    u8 addr, attr, interval, burst, mult, ifnum;
    u16 maxpkt, bytes;
    bool open, halted;
};

struct usb_if {
    u8 num, alt, cls, sub, proto, neps;
    const u8 *desc, *end;
    struct usb_ep ep[8];
};

struct usb_func {
    struct list link;
    void (*remove)(void *priv);
    void *priv;
};

struct usb_hc;

struct usb_hc_ops {
    int (*attach)(struct usb_dev *d, bool named);  // assigns an address, or leaves the device at address 0
    void (*detach)(struct usb_dev *d);             // fails every outstanding transfer and frees the controller's state
    int (*configure)(struct usb_dev *d);           // makes the active endpoints match d->ep[], updates hub information
    int (*ep0_size)(struct usb_dev *d, int size);
    int (*submit)(struct urb *u);
    int (*reset_ep)(struct usb_dev *d, int ep, bool toggle);  // cancels what is queued; toggle: restart at DATA0
    void (*poll)(struct usb_hc *hc);                          // handle completions now
    void (*ports)(struct usb_hc *hc);                         // look at root port changes, called from the USB thread
};

struct usb_hc {
    const char *name;
    const struct usb_hc_ops *ops;
    void *priv;
    int lost;
    bool dma64;
    struct list link;
    volatile bool port_change;
};

struct usb_dev {
    struct usb_hc *hc;
    struct usb_dev *parent;
    struct list link, funcs;
    int port, root_port, speed, slot, depth;
    u32 route;
    int tt_slot, tt_port;
    bool gone;
    int hub_ports, hub_ttt;
    // index: number * 2 + in, 0 = control
    u8 desc[18];
    u8 *cfg;
    int cfglen;
    struct usb_ep *ep[32];
    // conf: while endpoints change
    u16 vendor, product;
    char name[64];
    void *hcd;
    struct waitq wq;
    struct mutex ctl, conf;
};

extern struct list usb_devs;
void usb_hc_register(struct usb_hc *hc);
void usb_kick(void);
// attempt: counts from 0, they differ in the order of things. reset(arg) resets the port the device is connected to.
struct usb_dev *usb_attach(struct usb_hc *hc, struct usb_dev *parent, int port, int speed, int attempt,
    bool (*reset)(void *arg, int port), void *arg);
void usb_detach(struct usb_dev *d);
// bytes or error; any kernel buffer
int usb_control(struct usb_dev *d, int type, int req, int val, int idx, void *buf, int len);
int usb_bulk(struct usb_dev *d, int ep, u64 phys, u32 len, int ms);  // bytes or error
int usb_submit(struct urb *u);
bool usb_iface(struct usb_dev *d, int n, struct usb_if *out);  // n-th interface descriptor, alternates included
int usb_use(struct usb_dev *d, const struct usb_if *i);        // selects this alternate and opens its endpoints
int usb_clear_halt(struct usb_dev *d, int ep);
void usb_cancel(struct usb_dev *d, int ep);  // ends everything that waits on this endpoint
int usb_string(struct usb_dev *d, int idx, char *out, int n);
void usb_func_add(struct usb_dev *d, void (*remove)(void *), void *priv);

static inline struct usb_ep **usb_epp(struct usb_dev *d, int addr) {
    return &d->ep[addr & 15 ? (addr & 15) * 2 + !!(addr & 0x80) : 0];
}

bool hid_probe(struct usb_dev *d, struct usb_if *i);
bool hid_poll(void);  // recovers from errors and sets the lights; true: call again
bool msc_probe(struct usb_dev *d, struct usb_if *i);
bool msc_poll(void);  // looks for inserted cards; true: call again later
bool ecm_probe(struct usb_dev *d, struct usb_if *i);
bool rndis_probe(struct usb_dev *d, struct usb_if *i);
bool uvc_probe(struct usb_dev *d, struct usb_if *i);
