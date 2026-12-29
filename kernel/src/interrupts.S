// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

.section .text
.code64

.extern isr_exception_handler
.extern keyboard_handle_irq
.extern mouse_handle_irq
.extern desktop_tick_timer
.extern scheduler_preempt_irq0

.global isr_stub_default
isr_stub_default:
    cli
    call isr_exception_handler
1:
    hlt
    jmp 1b

.global irq0_stub
irq0_stub:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15

    // Send EOI (0x20) to Master PIC before switching stacks
    mov $0x20, %al
    outb %al, $0x20

    call desktop_tick_timer

    // Pass current interrupt frame RSP in %rdi; receive next task RSP in %rax
    mov %rsp, %rdi
    call scheduler_preempt_irq0
    mov %rax, %rsp

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    iretq

.global irq1_stub
irq1_stub:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15

    call keyboard_handle_irq

    mov $0x20, %al
    outb %al, $0x20

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    iretq

.global irq12_stub
irq12_stub:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15

    call mouse_handle_irq

    mov $0x20, %al
    outb %al, $0xA0
    mov $0x20, %al
    outb %al, $0x20

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    iretq
