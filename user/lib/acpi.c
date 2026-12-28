// SPDX-License-Identifier: GPL-3.0-or-later
#include "acpi.h"

typedef struct aml_node node;
typedef struct aml_obj obj;
#define hw aml_hw

// ---- devices ------------------------------------------------------------------------------------
static bool same_id(obj *o, const char *id) {
    if (!o) return false;
    if (o->type == AML_STR) return !strcmp((char *)o->b.p, id);
    if (o->type == AML_INT && strlen(id) == 7) {  // letters of 5 bits and four digits, the highest byte first
        u32 v = __builtin_bswap32(o->i);
        char s[12];
        snprintf(s, sizeof(s), "%c%c%c%04X", (v >> 26 & 31) + 64, (v >> 21 & 31) + 64, (v >> 16 & 31) + 64, v & 0xFFFF);
        return !strcmp(s, id);
    }
    bool hit = false;
    for (u32 i = 0; o->type == AML_PKG && i < o->pkg.n && !hit; i++) {
        obj *e = aml_at(o, i);
        hit = e && e->type != AML_PKG && same_id(e, id);
        aml_put(e);
    }
    return hit;
}

bool acpi_is(node *n, const char *id) {
    bool hit = false;
    for (int k = 0; k < 2 && !hit; k++) {
        obj *o = aml_eval(n, k ? "_CID" : "_HID", 0, NULL);
        hit = same_id(o, id);
        aml_put(o);
    }
    return hit;
}

node *acpi_find(node *n, const char *id) {
    if (!n) n = &aml_root;
    while ((n = aml_next(n, &aml_root)))
        if (n->o && n->o->type == AML_DEVICE && !n->alias && acpi_is(n, id)) return n;
    return NULL;
}

int acpi_status(node *n) {
    u64 v = 15;
    if (aml_child(n, "_STA") && !aml_int(n, "_STA", &v)) v = 0;
    return v;
}

static void prepare(node *top) {  // _INI of everything that is there, from the outside to the inside
    for (node *n = top->child; n; n = n->next) {
        if (!n->o || n->alias || n->o->type < AML_DEVICE ||
            (n->o->type != AML_DEVICE && n->o->type != AML_CPU && n->o->type != AML_THERMAL))
            continue;
        int s = acpi_status(n);
        if (!(s & 1) && !(s & 8)) continue;
        if (s & 1) aml_put(aml_eval(n, "_INI", 0, NULL));
        prepare(n);
    }
}

void acpi_start(void) {
    static const char *const scopes[] = { "_SB_", "_TZ_", "_PR_", "_GPE" };
    obj *one = aml_number(1);
    aml_put(aml_eval(&aml_root, "_INI", 0, NULL));
    for (int i = 0; i < 4; i++) {
        node *n = aml_child(&aml_root, scopes[i]);
        if (!n) continue;
        if (acpi_status(n) & 1) aml_put(aml_eval(n, "_INI", 0, NULL));
        prepare(n);
    }
    // ports, memory and the embedded controller can be used from now on
    for (node *n = &aml_root; (n = aml_next(n, &aml_root));) {
        if (memcmp(n->name, "_REG", 4) || !n->o || n->o->type != AML_METHOD || n->o->m.args != 2) continue;
        for (int space = 0; space <= AML_EC; space++) {
            bool used = space == AML_EC && acpi_is(n->parent, "PNP0C09");
            for (node *c = n->parent->child; c && !used; c = c->next)
                used = c->o && c->o->type == AML_REGION && c->o->r.space == space;
            obj *a[] = { aml_number(space), one };
            if (used) aml_put(aml_eval(n, NULL, 2, a));
            aml_put(a[0]);
        }
    }
    aml_put(aml_eval(&aml_root, "_PIC", 1, &one));  // interrupts come through the I/O APIC
    aml_put(one);
}

void acpi_on(node *n) {
    obj *o = aml_eval(n, "_PR0", 0, NULL);
    for (u32 i = 0; o && o->type == AML_PKG && i < o->pkg.n; i++) {
        node *p = aml_node_of(o, i);
        u64 on = 0;
        if (p && p->o && p->o->type == AML_POWER && (!aml_int(p, "_STA", &on) || !on))
            aml_put(aml_eval(p, "_ON", 0, NULL));
    }
    aml_put(o);
    aml_put(aml_eval(n, "_PS0", 0, NULL));
}

// ---- resources ----------------------------------------------------------------------------------
static u32 le(const u8 *p, int n) {
    u32 v = 0;
    for (int i = 0; i < n; i++) v |= (u32)p[i] << (i * 8);
    return v;
}

static node *source(node *n, const u8 *p, const u8 *end) {  // the name of the controller at the end of an entry
    char b[256];
    int k = 0;
    while (p < end && *p && k < 255) b[k++] = *p++;
    b[k] = 0;
    return k ? aml_find(n, b) : NULL;
}

void acpi_resources(node *n, struct acpi_res *r) {
    *r = (struct acpi_res){ .irq = -1, .address = -1, .pin = -1 };
    obj *o = aml_eval(n, "_CRS", 0, NULL);
    int ports = 0;
    for (u32 i = 0; o && o->type == AML_BUF && i < o->b.len;) {
        const u8 *p = o->b.p + i;
        u32 len = *p & 0x80 ? (o->b.len - i > 2 ? 3 + le(p + 1, 2) : 0) : 1u + (*p & 7);
        if (!len || len > o->b.len - i || (*p & 0xF8) == 0x78) break;
        const u8 *end = p + len;
        i += len;
        switch (*p & 0x80 ? *p : *p & 0x78) {
        case 0x20:  // up to 16 interrupts as bits
            if (r->irq >= 0 || len < 3 || !le(p + 1, 2)) break;
            r->irq = __builtin_ctz(le(p + 1, 2));
            r->irq_flags = len > 3 ? (p[3] & 1 ? 0 : 1) | (p[3] >> 2 & 2) : 0;
            break;
        case 0x40:
            if (len > 7 && ports < 2) r->port[ports++] = le(p + 2, 2);
            break;
        case 0x48:
            if (len > 3 && ports < 2) r->port[ports++] = le(p + 1, 2);
            break;
        case 0x85:
            if (!r->mem && len >= 20) r->mem = le(p + 4, 4), r->mem_len = le(p + 16, 4);
            break;
        case 0x86:
            if (!r->mem && len >= 12) r->mem = le(p + 4, 4), r->mem_len = le(p + 8, 4);
            break;
        case 0x87:
            if (!r->mem && len >= 26 && !p[3]) r->mem = le(p + 10, 4), r->mem_len = le(p + 22, 4);
            break;
        case 0x8A:
            if (r->mem || len < 46 || p[3]) break;
            memcpy(&r->mem, p + 14, 8);
            memcpy(&r->mem_len, p + 38, 8);
            break;
        case 0x89:
            if (r->irq >= 0 || len < 9 || !p[4]) break;
            r->irq = le(p + 5, 4);
            r->irq_flags = (p[3] & 2 ? 0 : 1) | (p[3] >> 1 & 2);
            break;
        case 0x8C:  // pins
            if (len < 25 || p[4] || r->pin >= 0 || le(p + 14, 2) + 2 > len || le(p + 17, 2) >= len) break;
            r->pin = le(p + le(p + 14, 2), 2);
            r->pin_flags = (p[7] & 1 ? 0 : 1) | ((p[7] >> 1 & 3) == 1 ? 2 : 0);
            r->pins = source(n, p + le(p + 17, 2), end);
            break;
        case 0x8E:  // I2C
            if (len < 18 || p[5] != 1 || r->address >= 0 || 12 + le(p + 10, 2) >= len) break;
            r->speed = le(p + 12, 4);
            r->address = le(p + 16, 2);
            r->bus = source(n, p + 12 + le(p + 10, 2), end);
            break;
        }
    }
    aml_put(o);
}

// ---- touchpads ----------------------------------------------------------------------------------
static int descriptor(node *n) {  // the register with the description of the device
    static const u8 uuid[] = { 0xF7, 0xF6, 0xDF, 0x3C, 0x67, 0x42, 0x55, 0x45, 0xAD, 0x05, 0xB3, 0x0A, 0x3D, 0x89, 0x38,
        0xDE };
    obj *a[] = { aml_bytes(uuid, 16), aml_number(1), aml_number(1), aml_nothing() };
    obj *o = aml_eval(n, "_DSM", 4, a);
    int v = o && o->type == AML_INT && o->i < 65536 ? (int)o->i : 1;
    aml_put(o);
    for (int i = 0; i < 4; i++) aml_put(a[i]);
    return v;
}

static bool controller(node *n, struct vx_i2c_hid *w) {
    static const struct {
        const char *id;
        u32 clock;
    } amd[] = { { "AMDI0010", 150000000 }, { "AMDI0019", 150000000 }, { "AMDI0510", 150000000 },
        { "AMD0010", 133000000 } };
    struct acpi_res r;
    acpi_on(n);
    acpi_resources(n, &r);
    w->irq = r.irq;
    w->irq_flags = r.irq_flags;
    w->regs = r.mem;
    for (int i = 0; i < LEN(amd); i++)
        if (acpi_is(n, amd[i].id)) w->clock = amd[i].clock;
    if (!r.mem && aml_child(n, "_ADR")) {  // a PCI function; Intel's
        u32 at = aml_pci(n), id = hw->read(AML_PCI, at, 4), bar = hw->read(AML_PCI, at | 0x10, 4), cap = 0;
        if (!at || id == ~0u || !id || bar & 1) return false;
        w->regs = bar & ~15u;
        if ((bar & 6) == 4) w->regs |= hw->read(AML_PCI, at | 0x14, 4) << 32;
        w->irq = -1;
        if (hw->read(AML_PCI, at | 6, 2) & 0x10) cap = hw->read(AML_PCI, at | 0x34, 1) & 0xFC;
        for (int i = 0; i < 48 && cap && hw->read(AML_PCI, at | cap, 1) != 1; i++)
            cap = hw->read(AML_PCI, at | (cap + 1), 1) & 0xFC;
        if (cap) {
            u32 pm = hw->read(AML_PCI, at | (cap + 4), 2);
            if (pm & 3) {
                hw->write(AML_PCI, at | (cap + 4), 2, pm & ~3u);
                hw->sleep(12000);
            }
        }
        if (w->regs) hw->write(AML_PCI, at | 4, 2, hw->read(AML_PCI, at | 4, 2) | 6);
    }
    obj *t = aml_eval(n, "FMCN", 0, NULL);  // Microsoft's way to tell the timing at 400 kHz
    if (t && t->type == AML_PKG && t->pkg.n >= 3) {
        obj *e[3];
        u16 *to[] = { &w->high, &w->low, &w->hold };
        for (int i = 0; i < 3; i++) {
            e[i] = aml_at(t, i);
            if (e[i] && e[i]->type == AML_INT) *to[i] = e[i]->i;
            aml_put(e[i]);
        }
        if (!w->high || !w->low) w->high = w->low = 0;
    }
    aml_put(t);
    return w->regs != 0;
}

int acpi_pads(struct vx_i2c_hid *out, int max, bool all) {
    int n = 0;
    for (node *d = &aml_root; n < max && (d = aml_next(d, &aml_root));) {
        if (!d->o || d->o->type != AML_DEVICE || d->alias || (!acpi_is(d, "PNP0C50") && !acpi_is(d, "ACPI0C50")))
            continue;
        if (!all && !(acpi_status(d) & 1)) continue;
        struct vx_i2c_hid w = { .irq = -1, .news = -1 };
        struct acpi_res r;
        acpi_resources(d, &r);
        if (r.address < 0 || !r.bus || (!controller(r.bus, &w) && !all)) continue;
        acpi_on(d);
        aml_path(d, w.name, sizeof(w.name));
        w.address = r.address;
        w.descriptor = descriptor(d);
        w.news = r.irq;
        w.news_flags = r.irq_flags;
        if (r.pin >= 0 && r.pins &&
            (acpi_is(r.pins, "AMDI0030") || acpi_is(r.pins, "AMDI0031") || acpi_is(r.pins, "AMD0030"))) {
            struct acpi_res g;
            acpi_resources(r.pins, &g);
            w.pin = r.pin;
            w.pins = g.mem;
            w.news = g.irq;
            w.news_flags = g.irq_flags;
        } else if (r.pin >= 0) {
            w.news = -1;  // Intel's pins have another layout in every generation: such devices are asked
        }
        bool twice = false;
        for (int i = 0; i < n; i++) twice |= out[i].regs == w.regs && out[i].address == w.address;
        if (!twice || all) out[n++] = w;
    }
    return n;
}
