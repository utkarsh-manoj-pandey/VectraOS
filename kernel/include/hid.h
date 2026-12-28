// SPDX-License-Identifier: GPL-3.0-or-later
// Keyboards, mice, touchpads and touch screens that describe their own reports. They are connected over USB or I2C.
#pragma once
#include "drivers.h"

enum { HID_INPUT = 1, HID_OUTPUT, HID_FEATURE };
struct hid;

struct hid_bus {
    // Reports with a number carry it in their first byte. Both may sleep and return the length or an error.
    int (*get)(void *priv, int type, int id, u8 *buf, int len);
    int (*set)(void *priv, int type, int id, const u8 *buf, int len);
};

struct hid *hid_new(const u8 *desc, int len, const struct hid_bus *bus, void *priv);  // NULL: nothing we can use
void hid_free(struct hid *h);
void hid_start(struct hid *h);                         // makes a touchpad report its fingers; may sleep
void hid_report(struct hid *h, const u8 *p, int len);  // one input report, also from an interrupt handler
void hid_release(struct hid *h);                       // lets go of every key and finger
void hid_lights(struct hid *h, int mask);              // may sleep
int hid_length(struct hid *h);                         // bytes of the longest input report
bool hid_has_keys(struct hid *h);
const char *hid_kind(struct hid *h);

// bit 0 num, 1 caps, 2 scroll
void hid_leds(int mask);
void ps2_leds(int mask);
void i2c_hid_leds(int mask);

struct vx_i2c_hid;
int i2c_hid_add(const struct vx_i2c_hid *w);  // sleeps; -ENODEV if nothing answers there
