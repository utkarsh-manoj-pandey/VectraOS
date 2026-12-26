// SPDX-License-Identifier: GPL-3.0-or-later
// Per-CPU setup: feature detection, GDT/IDT/TSS, FPU state, and the exception dispatcher.
#include "drivers.h"
#include "fs.h"

struct cpu_features cpu_feat;
struct cpu cpus[MAX_CPUS];
int ncpus = 1;

struct idt_gate {
    u16 off0, sel;
    u8 ist, type;
    u16 off1;
    u32 off2, zero;
} __packed;

static struct idt_gate idt[256] __aligned(16);
extern char isr_stubs[], syscall_entry[];
void gdt_reload(void *gdtr);

void cpu_detect(void) {
    struct cpu_features *f = &cpu_feat;
    u32 a, b, c, d, max, xmax;
    cpuid(0, 0, &max, &b, &c, &d);
    memcpy(f->vendor, &b, 4);
    memcpy(f->vendor + 4, &d, 4);
    memcpy(f->vendor + 8, &c, 4);
    cpuid(1, 0, &a, &b, &c, &d);
    f->stepping = a & 15;
    f->model_id = (a >> 4) & 15;
    f->family = (a >> 8) & 15;
    if (f->family == 15) f->family += (a >> 20) & 0xff;
    if (f->family >= 6) f->model_id |= ((a >> 16) & 15) << 4;
    f->pge = d & (1 << 13);
    f->pat = d & (1 << 16);
    f->pclmul = c & (1 << 1);
    f->sse42 = c & (1 << 20);
    f->x2apic = c & (1 << 21);
    f->tsc_deadline = c & (1 << 24);
    f->aesni = c & (1 << 25);
    f->xsave = c & (1 << 26);
    f->avx = c & (1 << 28);
    f->rdrand = c & (1 << 30);
    f->hypervisor = c & (1u << 31);
    if (max >= 7) {
        cpuid(7, 0, &a, &b, &c, &d);
        f->smep = b & (1 << 7);
        f->erms = b & (1 << 9);
        f->avx512 = b & (1 << 16);
        f->rdseed = b & (1 << 18);
        f->smap = b & (1 << 20);
        f->sha = b & (1 << 29);
        f->umip = c & (1 << 2);
    }
    cpuid(0x80000000, 0, &xmax, &b, &c, &d);
    if (xmax >= 0x80000001) {
        cpuid(0x80000001, 0, &a, &b, &c, &d);
        f->nx = d & (1 << 20);
        f->gb_pages = d & (1 << 26);
    }
    if (xmax >= 0x80000004) {
        u32 *m = (u32 *)f->model;
        for (u32 i = 0; i < 3; i++) cpuid(0x80000002 + i, 0, &m[i * 4], &m[i * 4 + 1], &m[i * 4 + 2], &m[i * 4 + 3]);
        char *s = f->model;
        f->model[48] = 0;
        while (*s == ' ') s++;
        memmove(f->model, s, strlen(s) + 1);
        for (size_t n = strlen(f->model); n && f->model[n - 1] == ' '; n--) f->model[n - 1] = 0;
    }
    if (xmax >= 0x80000007) {
        cpuid(0x80000007, 0, &a, &b, &c, &d);
        f->invariant_tsc = d & (1 << 8);
    }
    f->phys_bits = 36;
    if (xmax >= 0x80000008) {
        cpuid(0x80000008, 0, &a, &b, &c, &d);
        f->phys_bits = a & 0xff;
    }
}

static void set_gate(int vec, int ist, int dpl) {
    u64 h = (u64)isr_stubs + vec * 16;
    idt[vec] = (struct idt_gate){ h & 0xffff, KERNEL_CS, ist, 0x8E | (dpl << 5), (h >> 16) & 0xffff, h >> 32, 0 };
}

// IST stacks: a fault with a broken kernel stack must still be able to report itself.
static u8 ist_stacks[MAX_CPUS][3][4096] __aligned(16);

void cpu_setup_this(int id) {
    struct cpu *c = &cpus[id];
    c->self = c;
    c->id = id;
    u64 base = (u64)&c->tss;
    c->gdt[0] = 0;
    c->gdt[1] = 0x00cf9b000000ffff;
    c->gdt[2] = 0x00af9b000000ffff;  // kernel code
    c->gdt[3] = 0x00cf93000000ffff;  // kernel data
    c->gdt[4] = 0x00cffb000000ffff;  // 32-bit user code (placeholder needed by SYSRET)
    c->gdt[5] = 0x00cff3000000ffff;  // user data
    c->gdt[6] = 0x00affb000000ffff;  // user code
    c->gdt[7] = 0;
    c->gdt[8] = (sizeof(struct tss) - 1) | ((base & 0xffffff) << 16) | (0x89UL << 40) | (((base >> 24) & 0xff) << 56);
    c->gdt[9] = base >> 32;
    for (int i = 0; i < 3; i++) c->tss.ist[i] = (u64)&ist_stacks[id][i][4096];
    c->tss.iomap = sizeof(struct tss);
    struct {
        u16 lim;
        u64 base;
    } __packed gdtr = { sizeof(c->gdt) - 1, (u64)c->gdt };
    gdt_reload(&gdtr);
    asm volatile("ltr %w0" ::"r"(TSS_SEL));
    if (id == 0) {
        for (int i = 0; i < 256; i++) set_gate(i, 0, i == 3 || i == 4 ? 3 : 0);
        set_gate(2, 1, 0);
        set_gate(8, 2, 0);
        set_gate(18, 3, 0);
    }
    struct {
        u16 lim;
        u64 base;
    } __packed idtr = { sizeof(idt) - 1, (u64)idt };
    asm volatile("lidt %0" ::"m"(idtr));
    wrmsr(MSR_GS_BASE, (u64)c);
    wrmsr(MSR_KERNEL_GS_BASE, 0);

    u64 cr4 = READ_CR(4) | CR4_OSFXSR | CR4_OSXMMEXCPT;
    if (cpu_feat.pge) cr4 |= CR4_PGE;
    if (cpu_feat.umip) cr4 |= CR4_UMIP;
    if (cpu_feat.smep) cr4 |= CR4_SMEP;
    if (cpu_feat.smap) cr4 |= CR4_SMAP;
    if (cpu_feat.xsave) cr4 |= CR4_OSXSAVE;
    WRITE_CR(4, cr4);
    // A processor comes out of its reset with the caches off (CD, NW); the boot loader may or may not have changed
    // that.
    WRITE_CR(0, (READ_CR(0) & ~(CR0_EM | CR0_TS | CR0_CD | CR0_NW)) | CR0_MP | CR0_NE | CR0_WP);
    if (cpu_feat.pat) wrmsr(MSR_PAT, 0x0000010500070406UL);  // WB, WT, UC-, UC, WP, WC, UC, UC
    if (cpu_feat.xsave) {
        u32 a, b, cx, d;
        cpuid(0xD, 0, &a, &b, &cx, &d);
        u64 xcr0 = 3;
        if (cpu_feat.avx && (a & 4)) xcr0 |= 4;
        if (cpu_feat.avx512 && (a & 0xE0) == 0xE0) xcr0 |= 0xE0;
        asm volatile("xsetbv" ::"c"(0), "a"((u32)xcr0), "d"(0));
        cpuid(0xD, 0, &a, &b, &cx, &d);
        cpu_feat.xsave_size = b;
        cpu_feat.xcr0 = xcr0;
    } else {
        cpu_feat.xsave_size = 512;
    }
    asm volatile("fninit");
    u64 efer = rdmsr(MSR_EFER) | 1;  // SYSCALL enable
    if (cpu_feat.nx) efer |= 1UL << 11;
    wrmsr(MSR_EFER, efer);
    wrmsr(MSR_STAR, (0x23UL << 48) | ((u64)KERNEL_CS << 32));
    wrmsr(MSR_LSTAR, (u64)syscall_entry);
    wrmsr(MSR_SFMASK, 0x47700);  // clear TF, IF, DF, IOPL, NT, AC on entry
}

// ---- FPU / vector state -------------------------------------------------------------------------
void fpu_init_state(void *area) {
    memset(area, 0, cpu_feat.xsave_size);
    *(u16 *)area = 0x37f;
    *(u32 *)((u8 *)area + 24) = 0x1f80;
}

void fpu_save(void *area) {
    if (cpu_feat.xsave) asm volatile("xsave64 (%0)" ::"r"(area), "a"((u32)cpu_feat.xcr0), "d"(0) : "memory");
    else asm volatile("fxsave64 (%0)" ::"r"(area) : "memory");
}

void fpu_restore(void *area) {
    if (cpu_feat.xsave) asm volatile("xrstor64 (%0)" ::"r"(area), "a"((u32)cpu_feat.xcr0), "d"(0) : "memory");
    else asm volatile("fxrstor64 (%0)" ::"r"(area) : "memory");
}

void kernel_fpu_begin(void) {
    struct cpu *c = this_cpu();
    if (c->fpu_depth++ == 0 && c->cur && c->cur->fpu) fpu_save(c->cur->fpu);
}

void kernel_fpu_end(void) {
    struct cpu *c = this_cpu();
    if (--c->fpu_depth == 0 && c->cur && c->cur->fpu) fpu_restore(c->cur->fpu);
}

// ---- interrupt vectors --------------------------------------------------------------------------
static struct {
    irq_handler_t fn;
    void *arg;
    const char *name;
} vectors[256];

int irq_alloc_vector(irq_handler_t fn, void *arg, const char *name) {
    for (int v = VEC_IRQ_BASE; v < VEC_TIMER; v++) {
        if (vectors[v].fn) continue;
        vectors[v].arg = arg;
        vectors[v].name = name;
        barrier();
        vectors[v].fn = fn;
        return v;
    }
    return -ENOSPC;
}

void irq_free_vector(int v) { vectors[v].fn = NULL; }

// ---- exceptions ---------------------------------------------------------------------------------
static const char *const exc_names[32] = {
    "divide error",
    "debug",
    "NMI",
    "breakpoint",
    "overflow",
    "bound range",
    "invalid opcode",
    "no FPU",
    "double fault",
    "coprocessor overrun",
    "invalid TSS",
    "segment not present",
    "stack fault",
    "general protection",
    "page fault",
    "reserved",
    "x87 error",
    "alignment check",
    "machine check",
    "SIMD error",
    "virtualization",
    "control protection",
};

// relative to each field: position independent
struct ex_entry {
    s32 insn, fixup;
};

extern struct ex_entry __ex_table_start[], __ex_table_end[];

static const struct ex_entry *find_fixup(u64 rip) {
    for (struct ex_entry *e = __ex_table_start; e < __ex_table_end; e++)
        if ((u64)&e->insn + e->insn == rip) return e;
    return NULL;
}

static void dump_regs(struct regs *r) {
    struct cpu *c = this_cpu();
    kprintf("CPU%d thread %d (%s) rip=%lx cs=%lx rflags=%lx rsp=%lx err=%lx cr2=%lx\n", c->id,
        c->cur ? c->cur->tid : -1, c->cur ? c->cur->name : "?", r->rip, r->cs, r->rflags, r->rsp, r->orig_rax,
        READ_CR(2));
    kprintf(" rax=%016lx rbx=%016lx rcx=%016lx rdx=%016lx\n rsi=%016lx rdi=%016lx rbp=%016lx r8 =%016lx\n", r->rax,
        r->rbx, r->rcx, r->rdx, r->rsi, r->rdi, r->rbp, r->r8);
    kprintf(" r9 =%016lx r10=%016lx r11=%016lx r12=%016lx\n r13=%016lx r14=%016lx r15=%016lx\n", r->r9, r->r10, r->r11,
        r->r12, r->r13, r->r14, r->r15);
}

void paranoid_handler(struct regs *r, int vec) {
    if (vec == 2) {
        if (READ_ONCE(panicking))
            for (;;) asm volatile("cli; hlt");
        return;
    }
    dump_regs(r);
    if (!from_user(r) && r->rbp - r->rsp < KSTACK_SIZE) backtrace(r->rbp);
    panic("%s", exc_names[vec]);
}

static void handle_exception(struct regs *r, int vec) {
    u64 cr2 = vec == 14 ? READ_CR(2) : 0;
    bool user = from_user(r);
    // Kernel code may only fault on user memory from the uaccess helpers, which all have fixup entries.
    const struct ex_entry *fix = user ? NULL : find_fixup(r->rip);
    if (r->rflags & 0x200) sti();
    if (vec == 14 && (user || fix) && current && current->proc && cr2 < USER_TOP) {
        struct mm *mm = current->proc->mm;
        int e = mm ? mm_fault(mm, cr2, r->orig_rax) : -EFAULT;
        if (e == 0) {
            cli();
            return;
        }
        if (user) {
            force_signal(e == -EIO ? SIGBUS : SIGSEGV, (r->orig_rax & 1) ? 2 : 1, cr2);
            cli();
            return;
        }
    }
    if (!user) {
        cli();
        if (fix) {
            r->rip = (u64)&fix->fixup + fix->fixup;
            return;
        }
        dump_regs(r);
        backtrace(r->rbp);
        panic("%s in kernel mode", vec < 32 && exc_names[vec] ? exc_names[vec] : "exception");
    }
    switch (vec) {
    case 0:
    case 16:
    case 19: force_signal(SIGFPE, vec == 0 ? 1 : 7, r->rip); break;
    case 1:
    case 3: force_signal(SIGTRAP, SI_KERNEL, r->rip); break;
    case 6: force_signal(SIGILL, 2, r->rip); break;
    case 12:
    case 17: force_signal(SIGBUS, 1, r->rip); break;
    case 14: force_signal(SIGSEGV, 1, cr2); break;
    default: force_signal(SIGSEGV, SI_KERNEL, 0); break;
    }
    cli();
}

void trap_handler(struct regs *r, int vec) {
    struct cpu *c = this_cpu();
    user_access_end();
    if (vec == VEC_TLB) {
        tlb_ipi();
        lapic_eoi();
        return;
    }
    if (vec == VEC_HALT) {
        for (;;) asm volatile("cli; hlt");
    }
    if (vec == VEC_SPURIOUS) return;
    if (vec == VEC_RESCHED) {
        lapic_eoi();
    } else {
        bool took = bkl_enter();
        if (vec < 32) {
            handle_exception(r, vec);
        } else if (vec == VEC_TIMER) {
            lapic_eoi();
            sched_tick();
        } else {
            c->irqs++;
            if (vectors[vec].fn) vectors[vec].fn(vectors[vec].arg);
            lapic_eoi();
        }
        if (took) bkl_unlock();
    }
    if (from_user(r)) exit_to_user(r);
}
