// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

.section .text
.code64
.global syscall_entry_stub
.global enter_ring3_trampoline
.extern syscall_dispatch_c
.extern g_kernel_syscall_rsp
.extern g_saved_kernel_rsp

// SYSCALL entry (CPL=0): RCX = user RIP, R11 = user RFLAGS, RAX = syscall_num, RDI = arg1
syscall_entry_stub:
    mov %rsp, %r10
    mov g_kernel_syscall_rsp(%rip), %rsp

    push %r10          // Save user RSP
    push %rcx          // Save user RIP
    push %r11          // Save user RFLAGS
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15

    // Pass (syscall_num=RAX -> RDI, arg1=RDI -> RSI) to C handler
    mov %rdi, %rsi
    mov %rax, %rdi
    call syscall_dispatch_c

    // If syscall_num == 0 (SYS_EXIT), return back to kernel caller context
    cmp $0, %rax
    je syscall_exit_to_kernel

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    pop %r11
    pop %rcx
    pop %rsp
    sysretq

syscall_exit_to_kernel:
    mov g_saved_kernel_rsp(%rip), %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    ret

// void enter_ring3_trampoline(uint64_t user_rip, uint64_t user_rsp)
enter_ring3_trampoline:
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, g_saved_kernel_rsp(%rip)

    mov %rdi, %rcx           // Target user RIP for SYSRETQ
    mov $0x202, %r11         // User RFLAGS (IF=1)
    mov %rsi, %rsp           // Switch to Ring-3 user stack
    sysretq
