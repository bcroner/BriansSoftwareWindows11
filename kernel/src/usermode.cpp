// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "usermode.hpp"
#include "kutil.hpp"

namespace {

struct [[gnu::packed]] TSS64 {
    uint32_t reserved0;
    uint64_t rsp0, rsp1, rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomapBase;
};

struct [[gnu::packed]] GDTPointer {
    uint16_t limit;
    uint64_t base;
};

alignas(16) uint64_t g_gdt[7];
alignas(16) TSS64 g_tss;
alignas(16) uint8_t g_faultStack[16384]; // double faults get a stack that is known to be good

} // namespace

extern "C" {
uint64_t g_kernel_syscall_rsp = 0;
void syscall_entry_stub();
}

namespace BriansKernel {

void usermode_set_kernel_stack(uint64_t top) {
    g_kernel_syscall_rsp = top;
    g_tss.rsp0 = top;
}

void usermode_init() {
    g_tss.ist[0] = reinterpret_cast<uint64_t>(g_faultStack + sizeof(g_faultStack));
    g_tss.iomapBase = sizeof(TSS64);

    uint64_t tss = reinterpret_cast<uint64_t>(&g_tss);
    g_gdt[0] = 0;
    g_gdt[1] = 0x00209A0000000000ULL; // 0x08 kernel code
    g_gdt[2] = 0x0000920000000000ULL; // 0x10 kernel data
    g_gdt[3] = 0x0000F20000000000ULL; // 0x18 user data
    g_gdt[4] = 0x0020FA0000000000ULL; // 0x20 user code
    g_gdt[5] = (sizeof(TSS64) - 1) | ((tss & 0xFFFFFF) << 16) | (0x89ULL << 40) | (((tss >> 24) & 0xFF) << 56);
    g_gdt[6] = tss >> 32;

    GDTPointer gdtr{ static_cast<uint16_t>(sizeof(g_gdt) - 1), reinterpret_cast<uint64_t>(g_gdt) };
    asm volatile("lgdt %0" : : "m"(gdtr));
    asm volatile("ltr %w0" : : "r"(0x28));

    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1ULL);            // EFER.SCE
    wrmsr(0xC0000081, (0x10ULL << 48) | (0x08ULL << 32));   // STAR
    wrmsr(0xC0000082, reinterpret_cast<uint64_t>(&syscall_entry_stub)); // LSTAR
    wrmsr(0xC0000084, 0x40700);                             // FMASK: TF, IF, DF, AC
}

} // namespace BriansKernel
