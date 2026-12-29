// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

.section .text
.code64

.extern syscall_dispatch_c
.extern g_kernel_syscall_rsp
.extern g_saved_kernel_rsp

// void enter_ring3_trampoline(uint64_t user_rip, uint64_t user_rsp)
.global enter_ring3_trampoline
enter_ring3_trampoline:
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15

    mov %rsp, g_saved_kernel_rsp(%rip)

    mov %rdi, %rcx          // RCX = User RIP for SYSRETQ
    mov %rsi, %rsp          // RSP = User Stack
    mov $0x202, %r11        // R11 = User RFLAGS (IF=1)
    sysretq

// Entry point for Ring-3 SYSCALL instruction
// RAX = syscall_num, RDI = arg1, RSI = arg2, RDX = arg3
.global syscall_entry_stub
syscall_entry_stub:
    mov %rsp, %r10
    mov g_kernel_syscall_rsp(%rip), %rsp

    push %r10               // Save User RSP
    push %rcx               // Save User RIP
    push %r11               // Save User RFLAGS

    test %rax, %rax         // SYS_EXIT == 0
    jz .Lsys_exit

    // System V AMD64 C ABI: RDI=syscall_num, RSI=arg1, RDX=arg2, RCX=arg3, R8=arg4, R9=arg5
    // Ring-3 passes arg1=RDI, arg2=RSI, arg3=RDX, arg4=R8, arg5=R9
    mov %r8, %r8            // arg4 -> R8
    mov %rdx, %rcx          // arg3 -> RCX
    mov %rsi, %rdx          // arg2 -> RDX
    mov %rdi, %rsi          // arg1 -> RSI
    mov %rax, %rdi          // syscall_num -> RDI
    call syscall_dispatch_c

    pop %r11
    pop %rcx
    pop %rsp
    sysretq

.Lsys_exit:
    mov g_saved_kernel_rsp(%rip), %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    ret
