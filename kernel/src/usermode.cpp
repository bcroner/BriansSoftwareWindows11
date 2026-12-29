// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "usermode.hpp"
#include "pmm.hpp"
#include "keyboard.hpp"
#include "fat32.hpp"
#include "net.hpp"
#include "scheduler.hpp"
#include "compositor.hpp"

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

volatile uint64_t g_kernel_tick_counter = 0;

uint64_t syscall_dispatch_c(uint64_t syscallNum, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    if (syscallNum == 1) { // SYS_WRITE_CONSOLE(const char* msg)
        const char* msg = reinterpret_cast<const char*>(arg1);
        if (msg) BriansKernel::console_print(msg);
        return 1;
    }
    if (syscallNum == 2) { // SYS_GET_TICKS()
        return g_kernel_tick_counter;
    }
    if (syscallNum == 3) { // SYS_FAT32_READ(const char* name83, uint8_t* buf, uint32_t maxLen)
        const char* name = reinterpret_cast<const char*>(arg1);
        auto* buf = reinterpret_cast<uint8_t*>(arg2);
        uint32_t maxLen = static_cast<uint32_t>(arg3);
        uint32_t outSz = 0;
        if (name && buf && BriansKernel::fat32_read_file_83(name, buf, maxLen, &outSz)) {
            return outSz;
        }
        return 0;
    }
    if (syscallNum == 4) { // SYS_FAT32_WRITE(const char* name83, const uint8_t* buf, uint32_t len)
        const char* name = reinterpret_cast<const char*>(arg1);
        const auto* buf = reinterpret_cast<const uint8_t*>(arg2);
        uint32_t len = static_cast<uint32_t>(arg3);
        if (name && buf && BriansKernel::fat32_write_file_83(name, buf, len)) {
            return 1;
        }
        return 0;
    }
    if (syscallNum == 5) { // SYS_DNS_LOOKUP(const char* host, uint8_t outIp[4])
        const char* host = reinterpret_cast<const char*>(arg1);
        auto* outIp = reinterpret_cast<uint8_t*>(arg2);
        if (host && outIp && BriansKernel::net_dns_lookup(host, outIp)) {
            return 1;
        }
        return 0;
    }
    if (syscallNum == 6) { // SYS_HTTP_GET(const char* host)
        const char* host = reinterpret_cast<const char*>(arg1);
        if (host && BriansKernel::net_http_get(host)) {
            return 1;
        }
        return 0;
    }
    if (syscallNum == 7) { // SYS_GUI_CREATE_WINDOW(title, w, h)
        const char* title = reinterpret_cast<const char*>(arg1);
        return BriansKernel::compositor_create_user_window(
            title, static_cast<uint32_t>(arg2), static_cast<uint32_t>(arg3));
    }
    if (syscallNum == 8) { // SYS_GUI_DRAW_TEXT(hwnd, x, y, text, fgColor)
        BriansKernel::compositor_draw_user_text(
            static_cast<uint32_t>(arg1),
            static_cast<uint32_t>(arg2),
            static_cast<uint32_t>(arg3),
            reinterpret_cast<const char*>(arg4),
            static_cast<uint32_t>(arg5));
        return 1;
    }
    if (syscallNum == 9) { // SYS_GUI_FILL_RECT(hwnd, x, y, w, h, color)
        // Packed w|h in arg4 (low32=w, high32=h)
        uint32_t w = static_cast<uint32_t>(arg4 & 0xFFFFFFFFULL);
        uint32_t h = static_cast<uint32_t>((arg4 >> 32) & 0xFFFFFFFFULL);
        BriansKernel::compositor_fill_user_rect(
            static_cast<uint32_t>(arg1),
            static_cast<uint32_t>(arg2),
            static_cast<uint32_t>(arg3),
            w, h,
            static_cast<uint32_t>(arg5));
        return 1;
    }
    if (syscallNum == 10) { // SYS_SLEEP_TICKS(ticks) via TSC (~15M cycles per 10ms tick)
        uint64_t totalCycles = arg1 * 400000ULL;
        uint32_t lo = 0, hi = 0;
        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        uint64_t start = (static_cast<uint64_t>(hi) << 32) | lo;
        while (true) {
            asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
            uint64_t now = (static_cast<uint64_t>(hi) << 32) | lo;
            if (now - start >= totalCycles) break;
            asm volatile("pause");
        }
        return 1;
    }
    if (syscallNum == 99) { // SYS_EXIT_BG_PROCESS
        BriansKernel::scheduler_exit_current_ring3();
    }
    return 0; // SYS_EXIT
}
}

namespace BriansKernel {

void usermode_init() {
    auto* sysStack = static_cast<uint8_t*>(kmalloc(8192));
    auto* irqStack = static_cast<uint8_t*>(kmalloc(8192));
    g_kernel_syscall_rsp = reinterpret_cast<uint64_t>(sysStack + 8192);

    g_tss.rsp0 = reinterpret_cast<uint64_t>(irqStack + 8192);
    g_tss.iomapBase = sizeof(TSS64);

    g_gdt.kernelCode = {0, 0, 0, 0x9A, 0x20, 0};
    g_gdt.kernelData = {0, 0, 0, 0x92, 0x00, 0};
    g_gdt.userData   = {0, 0, 0, 0xF2, 0x00, 0};
    g_gdt.userCode   = {0, 0, 0, 0xFA, 0x20, 0};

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

    constexpr uint32_t MSR_EFER  = 0xC0000080;
    constexpr uint32_t MSR_STAR  = 0xC0000081;
    constexpr uint32_t MSR_LSTAR = 0xC0000082;
    constexpr uint32_t MSR_FMASK = 0xC0000084;

    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | 1ULL);
    uint64_t star = (0x0010ULL << 48) | (0x0008ULL << 32);
    wrmsr(MSR_STAR, star);
    wrmsr(MSR_LSTAR, reinterpret_cast<uint64_t>(&syscall_entry_stub));
    wrmsr(MSR_FMASK, 0x200);
}

void usermode_exec_entry(uint64_t userRip, uint64_t userRsp) {
    enter_ring3_trampoline(userRip, userRsp);
}

void usermode_run_ring3_demo() {
    auto* userPage = static_cast<uint8_t*>(kmalloc(8192));
    if (!userPage) return;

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
