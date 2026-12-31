/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 Brian Croner / Brians Software */

.section .text, "ax"
.code64
.extern syscall_dispatch
.extern g_kernel_syscall_rsp    /* Entry point for the Ring-3 SYSCALL instruction. Interrupts arrive masked (FMASK). */
/* Each task has its own kernel stack, so a system call may sleep. */
.global syscall_entry_stub
syscall_entry_stub:
    mov %rsp, g_user_rsp_scratch(%rip)
    mov g_kernel_syscall_rsp(%rip), %rsp

    pushq g_user_rsp_scratch(%rip)
    push %rcx    /* user RIP */
    push %r11    /* user RFLAGS */
    push %r9
    push %r8
    push %r10
    push %rdx
    push %rsi
    push %rdi
    push %rax

    mov %rsp, %rdi    /* SyscallFrame* */
    sti
    call syscall_dispatch
    cli

    add $8, %rsp    /* result is already in RAX */
    pop %rdi
    pop %rsi
    pop %rdx
    pop %r10
    pop %r8
    pop %r9
    pop %r11
    pop %rcx
    pop %rsp
    sysretq

.section .bss, "aw", @nobits
.align 8
g_user_rsp_scratch:
    .skip 8

.section .note.GNU-stack, "", @progbits
