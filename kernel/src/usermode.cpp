// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "usermode.hpp"
#include "pmm.hpp"
#include "keyboard.hpp"

namespace {

struct [[gnu::packed]] GDTEntry64 {
    uint16_t limitLow;
    uint16_t baseLow;
    uint8_t  baseMid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  baseHigh;
};

struct [[gnu::packed]] TSSDescriptor64 {
    uint16_t limitLow;
    uint16_t baseLow;
    uint8_t  baseMid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  baseHigh;
    uint32_t baseUpper;
    uint32_t reserved;
};

struct [[gnu::packed]] TSS64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomapBase;
};

struct [[gnu::packed]] GDTTable {
    GDTEntry64      nullDesc;     // 0x00
    GDTEntry64      kernelCode;   // 0x08
    GDTEntry64      kernelData;   // 0x10
    GDTEntry64      userData;     // 0x18 (DPL=3) - ordered before userCode for SYSRETQ
    GDTEntry64      userCode;     // 0x20 (DPL=3)
    TSSDescriptor64 tssDesc;      // 0x28
};

struct [[gnu::packed]] GDTPointer {
    uint16_t limit;
    uint64_t base;
};

alignas(16) GDTTable g_gdt{};
alignas(16) TSS64 g_tss{};
GDTPointer g_gdtr{};

inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

inline void wrmsr(uint32_t msr, uint64_t val) {
    uint32_t lo = static_cast<uint32_t>(val & 0xFFFFFFFF);
    uint32_t hi = static_cast<uint32_t>(val >> 32);
    asm volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

} // namespace

extern "C" {
uint64_t g_kernel_syscall_rsp = 0;
uint64_t g_saved_kernel_rsp = 0;

void syscall_entry_stub();
void enter_ring3_trampoline(uint64_t user_rip, uint64_t user_rsp);

uint64_t syscall_dispatch_c(uint64_t syscallNum, uint64_t arg1) {
    if (syscallNum == 1) { // SYS_WRITE_CONSOLE
        const char* msg = reinterpret_cast<const char*>(arg1);
        if (msg) {
            BriansKernel::console_print(msg);
        }
        return 1;
    }
    // syscallNum == 0 -> SYS_EXIT
    return 0;
}
}

namespace BriansKernel {

void usermode_init() {
    auto* kstack = static_cast<uint8_t*>(kmalloc(8192));
    g_kernel_syscall_rsp = reinterpret_cast<uint64_t>(kstack + 8192);

    g_tss.rsp0 = g_kernel_syscall_rsp;
    g_tss.iomapBase = sizeof(TSS64);

    // 0x08: Kernel Code (64-bit, DPL=0)
    g_gdt.kernelCode = {0, 0, 0, 0x9A, 0x20, 0};
    // 0x10: Kernel Data (DPL=0)
    g_gdt.kernelData = {0, 0, 0, 0x92, 0x00, 0};
    // 0x18: User Data (DPL=3 -> selector 0x1B)
    g_gdt.userData   = {0, 0, 0, 0xF2, 0x00, 0};
    // 0x20: User Code (64-bit, DPL=3 -> selector 0x23)
    g_gdt.userCode   = {0, 0, 0, 0xFA, 0x20, 0};

    // 0x28: 64-bit TSS Descriptor
    uint64_t tssAddr = reinterpret_cast<uint64_t>(&g_tss);
    uint32_t tssLimit = sizeof(TSS64) - 1;
    g_gdt.tssDesc.limitLow    = tssLimit & 0xFFFF;
    g_gdt.tssDesc.baseLow     = tssAddr & 0xFFFF;
    g_gdt.tssDesc.baseMid     = (tssAddr >> 16) & 0xFF;
    g_gdt.tssDesc.access      = 0x89;
    g_gdt.tssDesc.granularity = 0x00;
    g_gdt.tssDesc.baseHigh    = (tssAddr >> 24) & 0xFF;
    g_gdt.tssDesc.baseUpper   = (tssAddr >> 32) & 0xFFFFFFFF;
    g_gdt.tssDesc.reserved    = 0;

    g_gdtr.limit = sizeof(g_gdt) - 1;
    g_gdtr.base  = reinterpret_cast<uint64_t>(&g_gdt);

    asm volatile("lgdt %0" : : "m"(g_gdtr));
    asm volatile("ltr %%ax" : : "a"(static_cast<uint16_t>(0x28)));

    // Enable SYSCALL/SYSRET in IA32_EFER (bit 0 = SCE)
    constexpr uint32_t MSR_EFER  = 0xC0000080;
    constexpr uint32_t MSR_STAR  = 0xC0000081;
    constexpr uint32_t MSR_LSTAR = 0xC0000082;
    constexpr uint32_t MSR_FMASK = 0xC0000084;

    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | 1ULL);
    // STAR[47:32] = 0x08 (Kernel CS), STAR[63:48] = 0x10 (SYSRET loads CS=0x10+16=0x20|3, SS=0x10+8=0x18|3)
    uint64_t star = (0x0010ULL << 48) | (0x0008ULL << 32);
    wrmsr(MSR_STAR, star);
    wrmsr(MSR_LSTAR, reinterpret_cast<uint64_t>(&syscall_entry_stub));
    wrmsr(MSR_FMASK, 0x200); // Mask IF during syscall entry
}

void usermode_run_ring3_demo() {
    // Allocate a user-accessible page (below 16 MiB identity map where U/S=1)
    auto* userPage = static_cast<uint8_t*>(kmalloc(8192));
    if (!userPage) return;

    // Copy Ring-3 machine code + message into userPage
    // Machine code:
    //   mov eax, 1               (B8 01 00 00 00) -> SYS_WRITE_CONSOLE
    //   lea rdi, [rip + 0x12]    (48 8D 3D 12 00 00 00)
    //   syscall                  (0F 05)
    //   xor eax, eax             (31 C0) -> SYS_EXIT (0)
    //   syscall                  (0F 05)
    const char* msg = "[Ring-3 CPL=3] Hello from User Space via SYSCALL ABI!\n";
    size_t msgLen = 0;
    while (msg[msgLen] != '\0') ++msgLen;

    uint8_t stub[] = {
        0xB8, 0x01, 0x00, 0x00, 0x00,
        0x48, 0x8D, 0x3D, 0x09, 0x00, 0x00, 0x00,
        0x0F, 0x05,
        0x31, 0xC0,
        0x0F, 0x05
    };

    for (size_t i = 0; i < sizeof(stub); ++i) userPage[i] = stub[i];
    for (size_t i = 0; i <= msgLen; ++i) userPage[sizeof(stub) + i] = static_cast<uint8_t>(msg[i]);

    uint64_t userRip = reinterpret_cast<uint64_t>(userPage);
    uint64_t userRsp = reinterpret_cast<uint64_t>(userPage + 8192);

    enter_ring3_trampoline(userRip, userRsp);
    kfree(userPage);
}

} // namespace BriansKernel

namespace BriansKernel {

void usermode_enter_entry(uint64_t userRip, uint64_t userRsp) {
    enter_ring3_trampoline(userRip, userRsp);
}

} // namespace BriansKernel

namespace BriansKernel {
void usermode_exec_entry(uint64_t userRip, uint64_t userRsp) {
    enter_ring3_trampoline(userRip, userRsp);
}
} // namespace BriansKernel
