// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

namespace BriansKernel {

// Selector order is fixed by SYSRETQ: user data must sit directly below user code.
constexpr uint64_t KERNEL_CS = 0x08;
constexpr uint64_t KERNEL_DS = 0x10;
constexpr uint64_t USER_DS   = 0x18 | 3;
constexpr uint64_t USER_CS   = 0x20 | 3;

void usermode_init();
void usermode_set_kernel_stack(uint64_t top); // used by both SYSCALL and interrupts

struct SyscallFrame { uint64_t rax, rdi, rsi, rdx, r10, r8, r9, rflags, rip, rsp; };

} // namespace BriansKernel
