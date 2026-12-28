// SPDX-License-Identifier: GPL-3.0-or-later
// What the firmware says about devices: which there are, where they are, and how touchpads are connected.
#pragma once
#include "aml.h"

struct acpi_res {  // the first of each kind; 0 or -1 if there is none
    u64 mem, mem_len;
    u32 port[2];
    int irq, irq_flags;  // 1 level, 2 active low
    // a connection over I2C, and the pin that tells of news
    int address, speed, pin, pin_flags;
    struct aml_node *bus, *pins;
};

void acpi_start(void);  // after the tables have been loaded: the firmware prepares its devices
bool acpi_is(struct aml_node *n, const char *id);
struct aml_node *acpi_find(struct aml_node *after, const char *id);  // NULL: the first one
int acpi_status(struct aml_node *n);                                 // bit 0 present, 3 works, 4 battery is in
void acpi_resources(struct aml_node *n, struct acpi_res *r);
void acpi_on(struct aml_node *n);
int acpi_pads(struct vx_i2c_hid *out, int max, bool all);  // touchpads and the like; all: even if they are switched off
