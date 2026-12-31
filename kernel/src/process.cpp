// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "process.hpp"
#include "kutil.hpp"
#include "pmm.hpp"
#include "terminal.hpp"

namespace BriansKernel {

void process_destroy(Process* p) {
    if (!p) return;
    for (OpenFile*& f : p->handles) {
        if (!f) continue;
        char path[VFS_MAX_PATH];
        str_copy(path, f->path, sizeof(path));
        if (int st = vfs_close(f)) {
            console_print("Could not save ");
            console_print(path);
            console_print(": ");
            console_print(vfs_status_text(st));
            console_print("\n");
        }
        f = nullptr;
    }
    vmm_destroy_process_space(p->space);
    kfree(p);
}

bool process_grow_stack(Process* p, uint64_t va) {
    if (!p || va >= USER_STACK_TOP || va < USER_STACK_TOP - USER_STACK_SIZE) return false;
    va &= ~0xFFFULL;
    if (vmm_user_pte(p->space, va)) return false;
    void* page = pmm_alloc_page();
    if (!page) return false;
    memset(page, 0, 4096);
    if (vmm_map_user_page(p->space, va, reinterpret_cast<uint64_t>(page), true, false)) return true;
    pmm_free_page(page);
    return false;
}

bool user_range_ok(Process* p, uint64_t va, size_t len, bool write) {
    if (len == 0) return true;
    if (!p || va < USER_SPACE_START || va >= USER_SPACE_END || len > USER_SPACE_END - va) return false;
    for (uint64_t page = va & ~0xFFFULL; page < va + len; page += 4096) {
        uint64_t pte = vmm_user_pte(p->space, page);
        if (!pte && process_grow_stack(p, page)) pte = vmm_user_pte(p->space, page);
        if (!pte || (write && !(pte & PAGE_WRITE))) return false;
    }
    return true;
}

bool user_copy_string(Process* p, uint64_t va, char* out, size_t cap) {
    for (size_t i = 0; i < cap; ++i) {
        if ((i == 0 || ((va + i) & 0xFFF) == 0) && !user_range_ok(p, va + i, 1, false)) break;
        out[i] = *reinterpret_cast<const char*>(va + i);
        if (!out[i]) return true;
    }
    if (cap) out[0] = '\0';
    return false;
}

} // namespace BriansKernel
