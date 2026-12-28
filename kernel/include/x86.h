// SPDX-License-Identifier: GPL-3.0-or-later
// Thin wrappers around x86-64 instructions, MSRs and descriptor layouts.
#pragma once
#include "kernel.h"

static inline u8 inb(u16 p) {
    u8 v;
    asm volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

static inline u16 inw(u16 p) {
    u16 v;
    asm volatile("inw %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

static inline u32 inl(u16 p) {
    u32 v;
    asm volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

static inline void outb(u16 p, u8 v) { asm volatile("outb %0,%1" ::"a"(v), "Nd"(p)); }
static inline void outw(u16 p, u16 v) { asm volatile("outw %0,%1" ::"a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { asm volatile("outl %0,%1" ::"a"(v), "Nd"(p)); }
static inline void io_wait(void) { outb(0x80, 0); }

static inline u64 rdmsr(u32 m) {
    u32 lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
    return ((u64)hi << 32) | lo;
}

static inline void wrmsr(u32 m, u64 v) { asm volatile("wrmsr" ::"c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }

static inline u64 rdtsc(void) {
    u32 lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

static inline void cpuid(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d) {
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

#define READ_CR(n)                                    \
    ({                                                \
        u64 _v;                                       \
        asm volatile("mov %%cr" #n ",%0" : "=r"(_v)); \
        _v;                                           \
    })
#define WRITE_CR(n, v) asm volatile("mov %0,%%cr" #n::"r"((u64)(v)) : "memory")
static inline void invlpg(u64 va) { asm volatile("invlpg (%0)" ::"r"(va) : "memory"); }
static inline void cpu_relax(void) { asm volatile("pause"); }
static inline void cli(void) { asm volatile("cli" ::: "memory"); }
static inline void sti(void) { asm volatile("sti" ::: "memory"); }

static inline u64 irq_save(void) {
    u64 f;
    asm volatile("pushfq; popq %0; cli" : "=r"(f)::"memory");
    return f;
}

static inline void irq_restore(u64 f) {
    if (f & 0x200) sti();
}

static inline bool irqs_on(void) {
    u64 f;
    asm volatile("pushfq; popq %0" : "=r"(f));
    return f & 0x200;
}

static inline void mfence(void) { asm volatile("mfence" ::: "memory"); }
static inline void wbinvd(void) { asm volatile("wbinvd" ::: "memory"); }

static inline u8 mmio8(volatile void *p) { return *(volatile u8 *)p; }
static inline u16 mmio16(volatile void *p) { return *(volatile u16 *)p; }
static inline u32 mmio32(volatile void *p) { return *(volatile u32 *)p; }

#define MSR_APIC_BASE      0x1B
#define MSR_PAT            0x277
#define MSR_TSC_DEADLINE   0x6E0
#define MSR_EFER           0xC0000080
#define MSR_STAR           0xC0000081
#define MSR_LSTAR          0xC0000082
#define MSR_CSTAR          0xC0000083
#define MSR_SFMASK         0xC0000084
#define MSR_FS_BASE        0xC0000100
#define MSR_GS_BASE        0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102

#define CR0_MP         (1UL << 1)
#define CR0_EM         (1UL << 2)
#define CR0_TS         (1UL << 3)
#define CR0_NE         (1UL << 5)
#define CR0_WP         (1UL << 16)
#define CR0_NW         (1UL << 29)
#define CR0_CD         (1UL << 30)
#define CR4_PGE        (1UL << 7)
#define CR4_OSFXSR     (1UL << 9)
#define CR4_OSXMMEXCPT (1UL << 10)
#define CR4_UMIP       (1UL << 11)
#define CR4_OSXSAVE    (1UL << 18)
#define CR4_SMEP       (1UL << 20)
#define CR4_SMAP       (1UL << 21)

// Same selector values as Linux, so programs that inspect CS/SS see what they expect.
#define KERNEL_CS 0x10
#define KERNEL_DS 0x18
#define USER_DS   0x2b
#define USER_CS   0x33
#define TSS_SEL   0x40

// Register frame pushed by every entry path; the layout matches Linux's pt_regs.
struct regs {
    u64 r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rax, rcx, rdx, rsi, rdi;
    u64 orig_rax;  // syscall number, or the CPU error code for traps
    u64 rip, cs, rflags, rsp, ss;
};

static inline bool from_user(const struct regs *r) { return (r->cs & 3) == 3; }

struct cpu_features {
    char vendor[13], model[49];
    bool nx, smep, smap, umip, xsave, avx, avx512, aesni, pclmul, rdrand, rdseed, sse42, gb_pages, x2apic, tsc_deadline,
        invariant_tsc, erms, hypervisor, pge, pat, sha;
    u32 xsave_size;
    u64 xcr0;
    u32 family, model_id, stepping;
    u32 phys_bits;
};

extern struct cpu_features cpu_feat;

// SMAP window: user memory is reachable from the kernel only between these two.
static inline void user_access_begin(void) {
    if (cpu_feat.smap) asm volatile("stac" ::: "memory");
}

static inline void user_access_end(void) {
    if (cpu_feat.smap) asm volatile("clac" ::: "memory");
}

// ---- interrupts ---------------------------------------------------------------------------------
#define VEC_TIMER    0xE0
#define VEC_RESCHED  0xE1
#define VEC_TLB      0xE2
#define VEC_HALT     0xE3
#define VEC_SPURIOUS 0xFF
#define VEC_IRQ_BASE 0x30  // first dynamically assigned device vector

typedef void (*irq_handler_t)(void *arg);
int irq_alloc_vector(irq_handler_t fn, void *arg, const char *name);  // returns a vector, or < 0
void irq_free_vector(int vec);
int irq_route_isa(int irq, irq_handler_t fn, void *arg, const char *name);  // legacy IRQ via I/O APIC
int irq_route_gsi(u32 gsi, bool level, bool low, irq_handler_t fn, void *arg, const char *name);
void ioapic_mask(u32 gsi, bool off);  // level triggered ones only: others are lost while they are off
void lapic_eoi(void);
void lapic_ipi(u32 lapic_id, int vec);
void lapic_ipi_others(int vec);
void lapic_timer_oneshot(u64 ns);
u32 lapic_id(void);

void cpu_detect(void);
void cpu_setup_this(int id);  // GDT, IDT, TSS, MSRs, FPU for the calling CPU
void apic_init_bsp(void);
void apic_init_ap(void);
void smp_start_others(void);
void machine_reboot(void) __noreturn;
void machine_poweroff(void) __noreturn;

void fpu_init_state(void *area);
void fpu_save(void *area);
void fpu_restore(void *area);
void kernel_fpu_begin(void);
void kernel_fpu_end(void);

// ---- time ---------------------------------------------------------------------------------------
void time_init(void);
u64 now_ns(void);       // monotonic since boot
s64 realtime_ns(void);  // since the Unix epoch
void set_realtime_ns(s64 t);
void udelay(u64 us);  // busy wait
