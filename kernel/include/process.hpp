// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "brians_abi.hpp"
#include "vfs.hpp"
#include "vmm.hpp"

namespace BriansKernel {

constexpr uint64_t USER_STACK_TOP  = 0x0000000200000000ULL;
constexpr uint64_t USER_STACK_SIZE = 2 * 1024 * 1024; // reserved; committed on first touch
constexpr uint64_t USER_DLL_BASE   = 0x0000000180000000ULL;
constexpr uint64_t USER_VM_BASE    = 0x0000000300000000ULL;
constexpr size_t   MAX_HANDLES     = 32;

struct Module {
    char     name[32];
    uint64_t base;
    uint32_t size;
    uint32_t entryRva;
    uint8_t* image; // the same bytes, through the kernel's identity map
};

struct Process {
    AddressSpace* space;
    Module   modules[BriansAbi::MAX_MODULES];
    uint32_t moduleCount;
    uint32_t initOrder[BriansAbi::MAX_MODULES];
    uint32_t initCount;
    uint64_t nextDllBase;
    uint64_t nextVmBase;
    OpenFile* handles[MAX_HANDLES];
    char     cwd[VFS_MAX_PATH];
    BriansAbi::ProcInfo* info; // kernel view of the page at PROCINFO_VA
};

void process_destroy(Process* p);

// Pointer validation for system calls. Touches stack pages in when needed.
bool user_range_ok(Process* p, uint64_t va, size_t len, bool write);
bool user_copy_string(Process* p, uint64_t va, char* out, size_t cap); // false if bad or too long
bool process_grow_stack(Process* p, uint64_t faultVa);

} // namespace BriansKernel
