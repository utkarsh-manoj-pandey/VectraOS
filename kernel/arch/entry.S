// SPDX-License-Identifier: GPL-3.0-or-later
// Every way into and out of the kernel: exceptions, interrupts, system calls, context switches.
// The frame built here is `struct regs` in x86.h.

.macro PUSH_REST            // everything after %rdi, which the caller has already pushed
    pushq %rsi
    pushq %rdx
    pushq %rcx
    pushq %rax
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
.endm

.macro POP_ALL
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rax
    popq %rcx
    popq %rdx
    popq %rsi
    popq %rdi
.endm

.section .text
// 256 stubs, 16 bytes apart. Each leaves [rdi][error code] on the stack and the vector in %edi.
.balign 16
.globl isr_stubs
isr_stubs:
.set vec, 0
.rept 256
    .balign 16
    .if (vec == 8) || (vec == 10) || (vec == 11) || (vec == 12) || (vec == 13) || (vec == 14) || (vec == 17) || (vec == 21) || (vec == 29) || (vec == 30)
    .else
    pushq $0
    .endif
    pushq %rdi
    movl $vec, %edi
    .if (vec == 2) || (vec == 8) || (vec == 18)
    jmp isr_paranoid
    .else
    jmp isr_common
    .endif
    .set vec, vec + 1
.endr

.balign 16
isr_common:
    cld
    testb $3, 24(%rsp)
    jz 1f
    swapgs
1:  PUSH_REST
    movl %edi, %esi
    movq %rsp, %rdi
    xorl %ebp, %ebp
    call trap_handler
.globl isr_return
isr_return:
    testb $3, 136(%rsp)      // regs.cs
    jz 1f
    swapgs
1:  POP_ALL
    addq $8, %rsp
    iretq

// NMI, double fault and machine check can hit anywhere, even between swapgs instructions,
// so look at the GS base itself instead of trusting the interrupted CS.
isr_paranoid:
    cld
    PUSH_REST
    movl %edi, %r12d
    movl $0xC0000101, %ecx
    rdmsr
    xorl %ebx, %ebx
    testl %edx, %edx
    js 1f
    swapgs
    movl $1, %ebx
1:  movq %rsp, %rdi
    movl %r12d, %esi
    call paranoid_handler
    testl %ebx, %ebx
    jz 2f
    swapgs
2:  POP_ALL
    addq $8, %rsp
    iretq

.balign 16
.globl syscall_entry
syscall_entry:
    swapgs
    movq %rsp, %gs:8
    movq %gs:16, %rsp
    pushq $0x2b
    pushq %gs:8
    pushq %r11
    pushq $0x33
    pushq %rcx
    pushq %rax
    pushq %rdi
    PUSH_REST
    movq %rsp, %rdi
    xorl %ebp, %ebp
    call syscall_handler
    testl %eax, %eax
    jz isr_return            // frame was modified: take the slow, fully general exit
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    addq $8, %rsp            // r11 is clobbered by the ABI
    popq %r10
    popq %r9
    popq %r8
    popq %rax
    addq $8, %rsp            // so is rcx
    popq %rdx
    popq %rsi
    popq %rdi
    movq 8(%rsp), %rcx
    movq 24(%rsp), %r11
    movq 32(%rsp), %rsp
    swapgs
    sysretq

// void switch_context(u64 *save_prev_ksp, u64 next_ksp)
.balign 16
.globl switch_context
switch_context:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

// First code run by a new user thread: its stack holds a complete struct regs.
.globl user_thread_start
user_thread_start:
    call sched_finish_switch
    movq %rsp, %rdi
    call user_thread_begin
    jmp isr_return

.globl kernel_thread_start
kernel_thread_start:
    call sched_finish_switch
    sti
    movq %r13, %rdi
    call *%r12
    xorl %edi, %edi
    call thread_exit

// long copy_user_raw(void *dst, const void *src, size_t n) -> bytes NOT copied
.balign 16
.globl copy_user_raw
copy_user_raw:
    movq %rdx, %rcx
1:  rep movsb
2:  movq %rcx, %rax
    ret
    .section __ex_table, "a"
    .long 1b - ., 2b - .
    .previous

// long clear_user_raw(void *dst, size_t n) -> bytes NOT cleared
.globl clear_user_raw
clear_user_raw:
    movq %rsi, %rcx
    xorl %eax, %eax
1:  rep stosb
2:  movq %rcx, %rax
    ret
    .section __ex_table, "a"
    .long 1b - ., 2b - .
    .previous

// int cmpxchg_user_raw(u32 *uaddr, u32 *expected_inout, u32 newval) -> 0 or -1 on fault
.globl cmpxchg_user_raw
cmpxchg_user_raw:
    movl (%rsi), %eax
1:  lock cmpxchgl %edx, (%rdi)
    movl %eax, (%rsi)
    xorl %eax, %eax
    ret
2:  movl $-1, %eax
    ret
    .section __ex_table, "a"
    .long 1b - ., 2b - .
    .previous

// Reload segment registers after a new GDT is installed.
.globl gdt_reload
gdt_reload:
    lgdt (%rdi)
    pushq $0x10
    leaq 1f(%rip), %rax
    pushq %rax
    lretq
1:  movw $0x18, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorl %eax, %eax
    movw %ax, %fs
    movw %ax, %gs
    ret

.section .note.GNU-stack, "", @progbits
