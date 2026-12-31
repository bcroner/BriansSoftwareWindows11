// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

struct [[gnu::packed]] IDTEntry {
    uint16_t offsetLow;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  typeAttr;
    uint16_t offsetMid;
    uint32_t offsetHigh;
    uint32_t zero;
};

struct [[gnu::packed]] IDTPointer {
    uint16_t limit;
    uint64_t base;
};

// Matches the push order in interrupts.S followed by the CPU's IRETQ frame.
struct [[gnu::packed]] InterruptFrame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t intNo, errCode;
    uint64_t rip, cs, rflags, rsp, ss;
};

void idt_init();

} // namespace BriansKernel
