// SPDX-License-Identifier: GPL-3.0-or-later
// Clock sources: the TSC drives now_ns(); HPET, ACPI PM timer or PIT calibrate it.
#include "drivers.h"
#include "mm.h"

static u64 tsc_base, tsc_mult;  // ns = (tsc - base) * mult >> 32
static s64 epoch_offset_ns;

u64 now_ns(void) { return ((unsigned __int128)(rdtsc() - tsc_base) * tsc_mult) >> 32; }
s64 realtime_ns(void) { return epoch_offset_ns + (s64)now_ns(); }
void set_realtime_ns(s64 t) { epoch_offset_ns = t - (s64)now_ns(); }

void udelay(u64 us) {
    u64 end = rdtsc() + us * boot.tsc_hz / 1000000;
    while (rdtsc() < end) cpu_relax();
}

static u64 calibrate_hpet(void) {
    volatile u64 *h = mmio_map(acpi.hpet_phys, 4096, CACHE_UC);
    u64 period_fs = h[0] >> 32;
    if (!period_fs || period_fs > 100000000) return 0;
    h[2] |= 1;
    u64 ticks = 20000000000000UL / period_fs;  // 20 ms
    u64 c0 = h[0xF0 / 8], spin = 0;
    while (h[0xF0 / 8] == c0)
        if (++spin > 1000000) return 0;  // wait for an edge; bail out if it is not counting
    c0 = h[0xF0 / 8];
    u64 t0 = rdtsc();
    while ((u32)(h[0xF0 / 8] - c0) < ticks)
        if (++spin > 100000000) return 0;
    u64 cycles = rdtsc() - t0, elapsed_ns = (u32)(h[0xF0 / 8] - c0) * period_fs / 1000000;
    return cycles * NSEC_PER_SEC / elapsed_ns;
}

static u64 calibrate_pit(void) {
    outb(0x61, (inb(0x61) & ~2) | 1);
    outb(0x43, 0xB0);
    outb(0x42, 59659 & 0xff);  // 50 ms at 1193182 Hz
    outb(0x42, 59659 >> 8);
    u64 t0 = rdtsc(), n = 0;
    while (!(inb(0x61) & 0x20))
        if (++n > 50000000) return 0;
    return (rdtsc() - t0) * 20;
}

void time_init(void) {
    u64 hz = boot.tsc_hz;
    u32 a, b, c, d;
    cpuid(0, 0, &a, &b, &c, &d);
    if (!hz && a >= 0x15) {
        cpuid(0x15, 0, &a, &b, &c, &d);
        if (a && b && c) hz = (u64)c * b / a;
    }
    if (!hz && acpi.hpet_phys) hz = calibrate_hpet();
    if (!hz) hz = calibrate_pit();
    if (!hz) hz = 2000000000UL;
    boot.tsc_hz = hz;
    tsc_mult = (NSEC_PER_SEC << 32) / hz;
    tsc_base = rdtsc();
    epoch_offset_ns = boot.boot_time * (s64)NSEC_PER_SEC;
    kprintf("time: TSC %lu.%03lu MHz\n", hz / 1000000, hz / 1000 % 1000);
}

// ---- CMOS clock ---------------------------------------------------------------------------------
static u8 cmos_read(int r) {
    outb(0x70, r);
    return inb(0x71);
}

static void cmos_write(int r, u8 v) {
    outb(0x70, r);
    outb(0x71, v);
}

void rtc_write(s64 t) {
    s64 days = t / 86400, sec = t % 86400;
    s64 z = days + 719468, era = z / 146097, doe = z - era * 146097;
    s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    s64 mp = (5 * doy + 2) / 153, day = doy - (153 * mp + 2) / 5 + 1, mon = mp < 10 ? mp + 3 : mp - 9;
    s64 year = yoe + era * 400 + (mon <= 2);
    int v[7] = { sec % 60, sec / 60 % 60, sec / 3600, day, mon, year % 100, year / 100 };
    const int reg[7] = { 0, 2, 4, 7, 8, 9, acpi.century_reg };
    u8 b = cmos_read(0x0B);
    cmos_write(0x0B, b | 0x80);
    for (int i = 0; i < 7; i++) {
        if (!reg[i]) continue;
        if (i == 6 && reg[i] == 0) continue;
        u8 x = (b & 4) ? v[i] : (v[i] / 10 << 4) | (v[i] % 10);
        cmos_write(reg[i], x);
    }
    cmos_write(0x0B, b & ~0x80);
}
