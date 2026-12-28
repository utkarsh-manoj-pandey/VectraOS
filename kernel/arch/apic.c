// SPDX-License-Identifier: GPL-3.0-or-later
// ACPI table parsing, local and I/O APICs, starting the other CPUs, reboot and power-off.
#include "drivers.h"
#include "sched.h"
#include "../../third_party/limine-protocol/limine.h"

struct acpi_info acpi;
extern volatile struct limine_mp_request mp_request;

struct sdt {
    char sig[4];
    u32 len;
    u8 rev, sum;
    char oem[6], oemtab[8];
    u32 oemrev, creator, crev;
} __packed;

struct rsdp {
    char sig[8];
    u8 sum;
    char oem[6];
    u8 rev;
    u32 rsdt;
    u32 len;
    u64 xsdt;
    u8 xsum, rsv[3];
} __packed;

static bool sum_ok(const void *p, size_t n) {
    u8 s = 0;
    const u8 *b = p;
    while (n--) s += *b++;
    return s == 0;
}

// Table number i of those that the firmware lists; the DSDT comes first. false behind the last one.
bool acpi_table(int i, void **table, u32 *len) {
    *table = NULL;
    if (!boot.rsdp_phys) return false;
    struct rsdp *r = phys_to_virt(boot.rsdp_phys);
    bool x = r->rev >= 2 && r->xsdt;
    struct sdt *root = phys_to_virt(x ? r->xsdt : r->rsdt);
    int n = (root->len - sizeof(*root)) / (x ? 8 : 4);
    u64 pa = 0;
    if (i > n) return false;
    if (i) memcpy(&pa, (u8 *)(root + 1) + (i - 1) * (x ? 8 : 4), x ? 8 : 4);
    else pa = acpi.dsdt_phys;
    struct sdt *t = pa ? phys_to_virt(pa) : NULL;
    if (!t || !sum_ok(t, t->len)) return true;  // damaged or not there
    *table = t;
    *len = t->len;
    return true;
}

void *acpi_find_table(const char *sig) {
    void *t;
    u32 len;
    for (int i = 1; acpi_table(i, &t, &len); i++)
        if (t && !memcmp(t, sig, 4)) return t;
    return NULL;
}

// The sleep type for S5 is a constant package in the DSDT; read it without a full AML interpreter.
static void find_s5(const u8 *dsdt) {
    const struct sdt *h = (const void *)dsdt;
    for (u32 i = sizeof(*h); i + 20 < h->len; i++) {
        const u8 *p = dsdt + i;
        if (memcmp(p, "_S5_", 4)) continue;
        if (!(p[-1] == 0x08 || (p[-2] == 0x08 && p[-1] == '\\')) || p[4] != 0x12) continue;
        p += 5;
        p += ((*p & 0xC0) >> 6) + 2;  // package length, element count
        if (*p == 0x0A) p++;
        acpi.s5a = *p++;
        if (*p == 0x0A) p++;
        acpi.s5b = *p;
        acpi.have_s5 = true;
        return;
    }
}

void acpi_init(void) {
    acpi.lapic_phys = 0xFEE00000;
    u8 *m = acpi_find_table("APIC");
    if (m) {
        struct sdt *h = (void *)m;
        acpi.lapic_phys = *(u32 *)(m + 36);
        for (u8 *p = m + 44; p + 2 <= m + h->len && p[1] >= 2; p += p[1]) {
            if (p[0] == 1 && acpi.nioapic < 8) {
                int i = acpi.nioapic++;
                acpi.ioapic[i].id = p[2];
                acpi.ioapic[i].phys = *(u32 *)(p + 4);
                acpi.ioapic[i].gsi_base = *(u32 *)(p + 8);
            } else if (p[0] == 2 && p[3] < 16) {
                acpi.iso[p[3]].gsi = *(u32 *)(p + 4);
                acpi.iso[p[3]].flags = *(u16 *)(p + 8);
                acpi.iso[p[3]].set = true;
            }
        }
    }
    u8 *f = acpi_find_table("FACP");
    if (f) {
        struct sdt *h = (void *)f;
        acpi.sci_irq = *(u16 *)(f + 46);
        acpi.smi_cmd = *(u32 *)(f + 48);
        acpi.acpi_enable = f[52];
        acpi.pm1a_cnt = *(u32 *)(f + 64);
        acpi.pm1b_cnt = *(u32 *)(f + 68);
        acpi.pm_timer = *(u32 *)(f + 76);
        acpi.century_reg = f[108];
        if (h->len >= 129 && (*(u32 *)(f + 112) & (1 << 10))) {
            acpi.reset_space = f[116];
            acpi.reset_addr = *(u64 *)(f + 120);
            acpi.reset_value = f[128];
        }
        acpi.dsdt_phys = h->len >= 148 ? *(u64 *)(f + 140) : 0;
        if (!acpi.dsdt_phys) acpi.dsdt_phys = *(u32 *)(f + 40);
        if (acpi.dsdt_phys) find_s5(phys_to_virt(acpi.dsdt_phys));
    }
    u8 *hp = acpi_find_table("HPET");
    if (hp) acpi.hpet_phys = *(u64 *)(hp + 44);
}

// ---- local APIC ---------------------------------------------------------------------------------
static volatile u32 *lapic_mmio;
static bool x2apic;
static u64 lapic_ticks_per_ms;

static u32 lapic_read(int reg) { return x2apic ? (u32)rdmsr(0x800 + (reg >> 4)) : lapic_mmio[reg / 4]; }

static void lapic_write(int reg, u32 v) {
    if (x2apic) wrmsr(0x800 + (reg >> 4), v);
    else lapic_mmio[reg / 4] = v;
}

u32 lapic_id(void) {
    u32 v = lapic_read(0x20);
    return x2apic ? v : v >> 24;
}

void lapic_eoi(void) { lapic_write(0xB0, 0); }

static void icr_send(u32 dest, u32 low) {
    u64 f = irq_save();
    if (x2apic) {
        mfence();
        wrmsr(0x830, ((u64)dest << 32) | low);
    } else {
        while (lapic_mmio[0x300 / 4] & (1 << 12)) cpu_relax();
        lapic_mmio[0x310 / 4] = dest << 24;
        lapic_mmio[0x300 / 4] = low;
    }
    irq_restore(f);
}

void lapic_ipi(u32 id, int vec) { icr_send(id, 0x4000 | vec); }
void lapic_ipi_others(int vec) { icr_send(0, 0xC4000 | vec); }

void lapic_timer_oneshot(u64 ns) {
    if (ns < 2000) ns = 2000;
    if (cpu_feat.tsc_deadline) {
        u64 per_ns = (boot.tsc_hz << 20) / NSEC_PER_SEC;  // 44.20 fixed point
        wrmsr(MSR_TSC_DEADLINE, rdtsc() + (u64)(((unsigned __int128)ns * per_ns) >> 20));
    } else {
        u64 t = ns * lapic_ticks_per_ms / NSEC_PER_MSEC;
        lapic_write(0x380, t > 0xffffffff ? 0xffffffff : (t ? t : 1));
    }
}

static void lapic_enable(void) {
    x2apic = rdmsr(MSR_APIC_BASE) & (1 << 10);
    lapic_write(0x80, 0);
    lapic_write(0xF0, 0x100 | VEC_SPURIOUS);
    lapic_write(0x350, 0x10000);
    lapic_write(0x360, 0x10000);
    if (cpu_feat.tsc_deadline) {
        lapic_write(0x320, VEC_TIMER | (2 << 17));
        mfence();
    } else {
        lapic_write(0x3E0, 0xB);  // divide by 1
        lapic_write(0x320, VEC_TIMER);
    }
}

// ---- I/O APIC -----------------------------------------------------------------------------------
static u32 ioapic_read(int i, u32 r) {
    acpi.ioapic[i].regs[0] = r;
    return acpi.ioapic[i].regs[4];
}

static void ioapic_write(int i, u32 r, u32 v) {
    acpi.ioapic[i].regs[0] = r;
    acpi.ioapic[i].regs[4] = v;
}

static bool ioapic_route(u32 gsi, int vec, bool level, bool low) {
    for (int i = 0; i < acpi.nioapic; i++) {
        u32 base = acpi.ioapic[i].gsi_base;
        if (gsi < base || gsi >= base + acpi.ioapic[i].count) continue;
        u32 pin = gsi - base;
        ioapic_write(i, 0x11 + pin * 2, cpus[0].lapic << 24);
        ioapic_write(i, 0x10 + pin * 2, vec | (low ? 1 << 13 : 0) | (level ? 1 << 15 : 0));
        return true;
    }
    return false;
}

void ioapic_mask(u32 gsi, bool off) {
    for (int i = 0; i < acpi.nioapic; i++) {
        u32 pin = gsi - acpi.ioapic[i].gsi_base;
        if (gsi < acpi.ioapic[i].gsi_base || pin >= acpi.ioapic[i].count) continue;
        u64 f = irq_save();
        u32 v = ioapic_read(i, 0x10 + pin * 2);
        ioapic_write(i, 0x10 + pin * 2, off ? v | 1 << 16 : v & ~(1 << 16));
        irq_restore(f);
    }
}

// An interrupt that the firmware describes by its number at the I/O APICs. It must not have a user yet.
int irq_route_gsi(u32 gsi, bool level, bool low, irq_handler_t fn, void *arg, const char *name) {
    for (int i = 0; i < acpi.nioapic; i++) {
        u32 pin = gsi - acpi.ioapic[i].gsi_base;
        if (gsi >= acpi.ioapic[i].gsi_base && pin < acpi.ioapic[i].count && (ioapic_read(i, 0x10 + pin * 2) & 0xFF))
            return -EBUSY;
    }
    int v = irq_alloc_vector(fn, arg, name);
    if (v < 0 || ioapic_route(gsi, v, level, low)) return v;
    irq_free_vector(v);
    return -ENODEV;
}

int irq_route_isa(int irq, irq_handler_t fn, void *arg, const char *name) {
    u32 gsi = irq;
    bool level = false, low = false;
    if (irq < 16 && acpi.iso[irq].set) {
        gsi = acpi.iso[irq].gsi;
        low = (acpi.iso[irq].flags & 3) == 3;
        level = ((acpi.iso[irq].flags >> 2) & 3) == 3;
    }
    int v = irq_alloc_vector(fn, arg, name);
    if (v < 0) return v;
    if (!ioapic_route(gsi, v, level, low)) {
        irq_free_vector(v);
        return -ENODEV;
    }
    return v;
}

// PCI interrupts: level triggered, active low
int irq_route_pci(int line, irq_handler_t fn, void *arg, const char *name) {
    int v = irq_alloc_vector(fn, arg, name);
    if (v < 0) return v;
    u32 gsi = acpi.iso[line].set ? acpi.iso[line].gsi : (u32)line;
    bool low = acpi.iso[line].set ? (acpi.iso[line].flags & 3) != 1 : true;
    if (!ioapic_route(gsi, v, true, low)) {
        irq_free_vector(v);
        return -ENODEV;
    }
    return v;
}

void apic_init_bsp(void) {
    // legacy PICs stay masked
    outb(0x21, 0xff);
    outb(0xA1, 0xff);
    if (!(rdmsr(MSR_APIC_BASE) & (1 << 10))) lapic_mmio = mmio_map(acpi.lapic_phys, 4096, CACHE_UC);
    lapic_enable();
    cpus[0].lapic = lapic_id();
    if (!cpu_feat.tsc_deadline) {
        lapic_write(0x380, 0xffffffff);
        udelay(10000);
        lapic_ticks_per_ms = (0xffffffff - lapic_read(0x390)) / 10;
        lapic_write(0x380, 0);
    }
    for (int i = 0; i < acpi.nioapic; i++) {
        acpi.ioapic[i].regs = mmio_map(acpi.ioapic[i].phys, 4096, CACHE_UC);
        acpi.ioapic[i].count = ((ioapic_read(i, 1) >> 16) & 0xff) + 1;
        for (u32 p = 0; p < acpi.ioapic[i].count; p++) ioapic_write(i, 0x10 + p * 2, 1 << 16);
    }
}

// ---- secondary CPUs -----------------------------------------------------------------------------
static void ap_main(void) {
    int id = this_cpu()->id;
    lapic_enable();
    cpus[id].lapic = lapic_id();
    bkl_lock();
    sched_init_ap();
    cpus[id].online = 1;
    idle_loop();
}

static void ap_entry(struct limine_mp_info *info) {
    int id = info->extra_argument;
    WRITE_CR(3, kernel_pml4_phys);
    cpu_setup_this(id);
    void *top = cpus[id].idle->kstack;
    asm volatile("mov %0,%%rsp; xor %%ebp,%%ebp; push $0; jmp *%1" ::"r"(top), "r"(ap_main));
    __builtin_unreachable();
}

void smp_start_others(void) {
    struct limine_mp_response *mp = mp_request.response;
    if (!mp || cmdline_has("nosmp")) return;
    int n = 1;
    for (u64 i = 0; i < mp->cpu_count && n < MAX_CPUS; i++) {
        struct limine_mp_info *in = mp->cpus[i];
        if (in->lapic_id == mp->bsp_lapic_id) continue;
        cpus[n].id = n;
        cpus[n].idle = kthread_create(NULL, NULL, "idle");
        in->extra_argument = n;
        __atomic_store_n(&in->goto_address, ap_entry, __ATOMIC_SEQ_CST);
        bkl_unlock();
        u64 end = now_ns() + 500 * NSEC_PER_MSEC;
        while (!cpus[n].online && now_ns() < end) cpu_relax();
        bkl_lock();
        if (!cpus[n].online) {
            kprintf("smp: cpu %d (apic %u) did not start\n", n, in->lapic_id);
            continue;
        }
        n++;
        ncpus = n;
    }
    kprintf("smp: %d CPU(s) online\n", ncpus);
}

// ---- power --------------------------------------------------------------------------------------
static struct {
    void (*fn)(void *);
    void *arg;
} hooks[32];

static int nhooks;

void at_shutdown(void (*fn)(void *), void *arg) {
    if (nhooks < 32) {
        hooks[nhooks].fn = fn;
        hooks[nhooks++].arg = arg;
    }
}

void run_shutdown_hooks(void) {
    while (nhooks > 0) {
        nhooks--;
        hooks[nhooks].fn(hooks[nhooks].arg);
    }
}

void __noreturn machine_reboot(void) {
    cli();
    if (acpi.reset_addr) {
        if (acpi.reset_space == 1) outb(acpi.reset_addr, acpi.reset_value);
        else if (acpi.reset_space == 0) *(volatile u8 *)phys_to_virt(acpi.reset_addr) = acpi.reset_value;
        udelay(50000);
    }
    for (int i = 0; i < 100 && (inb(0x64) & 2); i++) udelay(100);
    outb(0x64, 0xFE);
    udelay(50000);
    outb(0xCF9, 0x06);
    udelay(50000);
    struct {
        u16 l;
        u64 b;
    } __packed z = { 0, 0 };
    asm volatile("lidt %0; int3" ::"m"(z));
    for (;;) asm volatile("hlt");
}

void __noreturn machine_poweroff(void) {
    cli();
    if (acpi.have_s5 && acpi.pm1a_cnt) {
        if (acpi.smi_cmd && acpi.acpi_enable && !(inw(acpi.pm1a_cnt) & 1)) {
            outb(acpi.smi_cmd, acpi.acpi_enable);
            for (int i = 0; i < 300 && !(inw(acpi.pm1a_cnt) & 1); i++) udelay(1000);
        }
        outw(acpi.pm1a_cnt, (inw(acpi.pm1a_cnt) & 0xE3FF) | (acpi.s5a << 10) | (1 << 13));
        if (acpi.pm1b_cnt) outw(acpi.pm1b_cnt, (inw(acpi.pm1b_cnt) & 0xE3FF) | (acpi.s5b << 10) | (1 << 13));
        udelay(100000);
    }
    outw(0x604, 0x2000);  // QEMU, Bochs and VirtualBox fallbacks
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    kprintf("It is now safe to turn off your computer.\n");
    lapic_ipi_others(VEC_HALT);
    for (;;) asm volatile("cli; hlt");
}
