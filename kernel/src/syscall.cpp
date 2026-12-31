// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brians_abi.hpp"
#include "compositor.hpp"
#include "kutil.hpp"
#include "net.hpp"
#include "pe_exec.hpp"
#include "pmm.hpp"
#include "process.hpp"
#include "rtc.hpp"
#include "scheduler.hpp"
#include "terminal.hpp"
#include "usermode.hpp"

using namespace BriansAbi;

namespace {

using namespace BriansKernel;

constexpr uint64_t BAD = static_cast<uint64_t>(-static_cast<int64_t>(ST_BAD_PARAM));
uint64_t err(int status) { return static_cast<uint64_t>(-static_cast<int64_t>(status)); }

// Reads a path argument and makes it absolute.
int user_path(Process* p, uint64_t va, char out[VFS_MAX_PATH]) {
    char raw[VFS_MAX_PATH];
    if (!user_copy_string(p, va, raw, sizeof(raw))) return ST_BAD_PARAM;
    return vfs_normalize(p->cwd, raw, out);
}

OpenFile* handle(Process* p, uint64_t h) { return h >= 1 && h <= MAX_HANDLES ? p->handles[h - 1] : nullptr; }

uint64_t sys_open(Process* p, uint64_t pathVa, uint32_t flags) {
    char path[VFS_MAX_PATH];
    if (int st = user_path(p, pathVa, path)) return err(st);
    for (size_t i = 0; i < MAX_HANDLES; ++i) {
        if (p->handles[i]) continue;
        int st = vfs_open(path, flags, p->handles[i]);
        return st ? err(st) : i + 1;
    }
    return err(ST_TOO_MANY_FILES);
}

uint64_t sys_vm_alloc(Process* p, uint64_t hint, uint64_t size, uint32_t flags) {
    if (size == 0 || size > (1ULL << 30)) return 0;
    size = (size + 4095) & ~4095ULL;
    uint64_t base = hint & ~4095ULL;
    if (hint) {
        if (base < USER_VM_BASE || base + size > USER_SPACE_END) return 0;
        for (uint64_t v = base; v < base + size; v += 4096) if (vmm_user_pte(p->space, v)) return 0;
    } else {
        base = p->nextVmBase;
        if (base + size > USER_SPACE_END) return 0;
    }
    for (uint64_t v = base; v < base + size; v += 4096) {
        void* page = pmm_alloc_page();
        bool ok = page && vmm_map_user_page(p->space, v, reinterpret_cast<uint64_t>(page), flags & VM_WRITE, flags & VM_EXEC);
        if (!ok) {
            if (page) pmm_free_page(page);
            for (uint64_t u = base; u < v; u += 4096) vmm_unmap_user_page(p->space, u);
            return 0;
        }
        memset(page, 0, 4096);
    }
    // Allocations start on 64 KiB boundaries, as Windows guarantees.
    uint64_t next = (base + size + 0xFFFF) & ~0xFFFFULL;
    if (next > p->nextVmBase) p->nextVmBase = next;
    return base;
}

uint64_t sys_vm_change(Process* p, uint64_t va, uint64_t size, bool release, uint32_t flags) {
    if (va < USER_SPACE_START || va >= USER_SPACE_END || size == 0 || size > USER_SPACE_END - va) return 0;
    if (release && va < USER_VM_BASE) return 0; // images and the stack are not VirtualAlloc memory
    uint64_t end = va + size;
    for (uint64_t v = va & ~4095ULL; v < end; v += 4096) if (!vmm_user_pte(p->space, v)) return 0;
    for (uint64_t v = va & ~4095ULL; v < end; v += 4096) {
        if (release) vmm_unmap_user_page(p->space, v);
        else vmm_protect_user_page(p->space, v, flags & VM_WRITE, flags & VM_EXEC);
    }
    return 1;
}

uint64_t sys_draw(Process* p, uint32_t hwnd, uint64_t opVa) {
    if (!user_range_ok(p, opVa, sizeof(DrawOp), false)) return 0;
    DrawOp op = *reinterpret_cast<const DrawOp*>(opVa);
    if (op.op == DRAW_TEXT) {
        if (op.len > 4096 || !user_range_ok(p, reinterpret_cast<uint64_t>(op.data), op.len, false)) return 0;
    } else if (op.op == DRAW_BLIT) {
        if (op.w <= 0 || op.h <= 0 || op.w > 8192 || op.h > 8192) return 0;
        size_t bytes = static_cast<size_t>(op.w) * static_cast<size_t>(op.h) * 4;
        if (!user_range_ok(p, reinterpret_cast<uint64_t>(op.data), bytes, false)) return 0;
    }
    return compositor_draw(task_current_pid(), hwnd, op);
}

uint64_t sys_http(Process* p, uint64_t urlVa, uint64_t buf, uint64_t cap) {
    char url[1024];
    if (cap > VFS_MAX_FILE || !user_copy_string(p, urlVa, url, sizeof(url)) || !user_range_ok(p, buf, cap, true)) return ~0ULL;
    HttpResult r = net_http_get(url, reinterpret_cast<uint8_t*>(buf), cap);
    return r.ok ? r.bodyBytes : ~0ULL;
}

uint64_t dispatch(SyscallFrame* f) {
    Process* p = task_current_process();
    uint32_t pid = task_current_pid();
    uint64_t a = f->rdi, b = f->rsi, c = f->rdx, d = f->r10, e = f->r8;
    char path[VFS_MAX_PATH];

    switch (f->rax) {
        case SYS_EXIT:
            task_exit(static_cast<uint32_t>(a)); // does not return
        case SYS_CONSOLE_WRITE:
            if (!user_range_ok(p, a, b, false)) return BAD;
            console_write(reinterpret_cast<const char*>(a), b);
            return b;
        case SYS_CONSOLE_READ:
            if (!user_range_ok(p, a, b, true)) return BAD;
            return terminal_read_line(reinterpret_cast<char*>(a), b);
        case SYS_TICKS: return scheduler_ticks();
        case SYS_SLEEP: task_sleep_ms(a > 0x7FFFFFFF ? 0x7FFFFFFF : a); return 0;

        case SYS_OPEN: return sys_open(p, a, static_cast<uint32_t>(b));
        case SYS_READ: {
            OpenFile* h = handle(p, a);
            if (!h) return err(ST_BAD_HANDLE);
            if (!user_range_ok(p, b, c, true)) return BAD;
            return static_cast<uint64_t>(vfs_read(h, reinterpret_cast<void*>(b), c));
        }
        case SYS_WRITE: {
            OpenFile* h = handle(p, a);
            if (!h) return err(ST_BAD_HANDLE);
            if (!user_range_ok(p, b, c, false)) return BAD;
            return static_cast<uint64_t>(vfs_write(h, reinterpret_cast<const void*>(b), c));
        }
        case SYS_SEEK: {
            OpenFile* h = handle(p, a);
            if (!h) return err(ST_BAD_HANDLE);
            int64_t from = c == 0 ? 0 : c == 1 ? static_cast<int64_t>(h->pos) : static_cast<int64_t>(h->size);
            int64_t off = static_cast<int64_t>(b);
            int64_t limit = static_cast<int64_t>(VFS_MAX_FILE);
            if (c > 2 || off > limit || off < -limit || from + off < 0 || from + off > limit) return BAD;
            h->pos = static_cast<size_t>(from + off);
            return h->pos;
        }
        case SYS_SIZE: { OpenFile* h = handle(p, a); return h ? h->size : err(ST_BAD_HANDLE); }
        case SYS_TRUNCATE: { OpenFile* h = handle(p, a); return err(h ? vfs_truncate(h) : static_cast<int>(ST_BAD_HANDLE)); }
        case SYS_CLOSE: {
            OpenFile* h = handle(p, a);
            if (!h) return err(ST_BAD_HANDLE);
            p->handles[a - 1] = nullptr;
            return err(vfs_close(h));
        }
        case SYS_DELETE: { int st = user_path(p, a, path); return err(st ? st : vfs_delete(path)); }
        case SYS_MKDIR:  { int st = user_path(p, a, path); return err(st ? st : vfs_mkdir(path)); }
        case SYS_LIST: case SYS_STAT: {
            bool list = f->rax == SYS_LIST;
            uint64_t outVa = list ? c : b;
            if (!user_range_ok(p, outVa, sizeof(DirEntry), true)) return BAD;
            int st = user_path(p, a, path);
            auto& out = *reinterpret_cast<DirEntry*>(outVa);
            return err(st ? st : list ? vfs_list(path, b, out) : vfs_stat(path, out));
        }
        case SYS_GETCWD: {
            size_t n = str_len(p->cwd);
            if (b <= n || !user_range_ok(p, a, n + 1, true)) return 0;
            memcpy(reinterpret_cast<void*>(a), p->cwd, n + 1);
            return n;
        }
        case SYS_CHDIR: {
            DirEntry ent;
            int st = user_path(p, a, path);
            if (!st) st = vfs_stat(path, ent);
            if (!st && !ent.isDirectory) st = ST_PATH_NOT_FOUND;
            if (!st) str_copy(p->cwd, path, sizeof(p->cwd));
            return err(st);
        }

        case SYS_VM_ALLOC:   return sys_vm_alloc(p, a, b, static_cast<uint32_t>(c));
        case SYS_VM_FREE:    return sys_vm_change(p, a, b, true, 0);
        case SYS_VM_PROTECT: return sys_vm_change(p, a, b, false, static_cast<uint32_t>(c));
        case SYS_LOAD_MODULE: {
            char name[32];
            return user_copy_string(p, a, name, sizeof(name)) ? process_load_dll(p, name) : 0;
        }
        case SYS_TIME:
            if (!user_range_ok(p, a, sizeof(WallClock), true)) return BAD;
            *reinterpret_cast<WallClock*>(a) = rtc_now();
            return 0;
        case SYS_MEMINFO: {
            if (!user_range_ok(p, a, sizeof(MemInfo), true)) return BAD;
            MemoryStats s = pmm_get_stats();
            *reinterpret_cast<MemInfo*>(a) = { s.totalBytes, s.freeBytes };
            return 0;
        }
        case SYS_SPAWN: {
            char cmd[1024];
            return user_copy_string(p, a, cmd, sizeof(cmd)) ? process_spawn(cmd, p->cwd, false, true) : 0;
        }
        case SYS_WAIT: {
            if (c && !user_range_ok(p, c, 4, true)) return BAD;
            if (!task_exists(static_cast<uint32_t>(a))) return err(ST_BAD_HANDLE);
            uint32_t code = 0;
            uint64_t ticks = b >= 0xFFFFFFFF ? ~0ULL : (b * TIMER_HZ + 999) / 1000;
            if (!task_wait(static_cast<uint32_t>(a), ticks, &code)) return 0;
            if (c) *reinterpret_cast<uint32_t*>(c) = code;
            return 1;
        }
        case SYS_KILL: return task_kill(static_cast<uint32_t>(a));

        case SYS_DNS: {
            char host[256];
            if (!user_copy_string(p, a, host, sizeof(host)) || !user_range_ok(p, b, 4, true)) return 0;
            return net_dns_lookup(host, reinterpret_cast<uint8_t*>(b));
        }
        case SYS_HTTP_GET: return sys_http(p, a, b, c);

        case SYS_WIN_CREATE: {
            char title[64];
            if (!user_copy_string(p, a, title, sizeof(title))) str_copy(title, "Window", sizeof(title));
            return compositor_create_window(pid, title, static_cast<int>(b), static_cast<int>(c), static_cast<int>(d), static_cast<int>(e));
        }
        case SYS_WIN_DESTROY: return compositor_destroy_window(pid, static_cast<uint32_t>(a));
        case SYS_WIN_DRAW:    return sys_draw(p, static_cast<uint32_t>(a), b);
        case SYS_WIN_POLL: {
            if (!user_range_ok(p, a, sizeof(WinMsg), true)) return 0;
            uint64_t until = scheduler_ticks() + (b >= 0xFFFFFFFF ? 1ULL << 40 : (b * TIMER_HZ + 999) / 1000);
            for (;;) {
                if (compositor_poll(pid, *reinterpret_cast<WinMsg*>(a))) return 1;
                uint64_t now = scheduler_ticks();
                if (now >= until || task_abort_requested()) return 0;
                task_sleep(until - now); // a posted message wakes this task early
            }
        }
        case SYS_WIN_INFO:
            if (!user_range_ok(p, b, sizeof(WinInfo), true)) return 0;
            return compositor_window_info(pid, static_cast<uint32_t>(a), *reinterpret_cast<WinInfo*>(b));
        case SYS_WIN_SET: {
            uint32_t hwnd = static_cast<uint32_t>(a);
            if (b == WINSET_TITLE) {
                char title[64];
                return user_copy_string(p, c, title, sizeof(title)) && compositor_set_title(pid, hwnd, title);
            }
            if (b == WINSET_SHOW) return compositor_show(pid, hwnd, c != 0);
            if (b == WINSET_INVALIDATE) return compositor_invalidate(pid, hwnd);
            if (b == WINSET_MOVE) return compositor_move(pid, hwnd, static_cast<int>(c), static_cast<int>(d));
            return 0;
        }
        default: return BAD;
    }
}

} // namespace

extern "C" uint64_t syscall_dispatch(BriansKernel::SyscallFrame* frame) {
    uint64_t r = dispatch(frame);
    BriansKernel::task_check_abort();
    return r;
}
