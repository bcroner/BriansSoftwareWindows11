// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>

// The contract between the kernel and the Ring-3 system DLLs.
// Applications never see this: they call kernel32, user32, gdi32 or msvcrt.
// SYSCALL: number in RAX, arguments in RDI RSI RDX R10 R8, result in RAX.
// Every register except RAX, RCX and R11 is preserved.
namespace BriansAbi {

enum Syscall : uint64_t {
    SYS_EXIT = 0,        // (code)
    SYS_CONSOLE_WRITE,   // (buf, len)
    SYS_CONSOLE_READ,    // (buf, cap) -> length, one line including '\n'
    SYS_TICKS,           // () -> 100 Hz ticks since boot
    SYS_SLEEP,           // (milliseconds)
    SYS_OPEN,            // (path, OPEN_* flags) -> handle or -status
    SYS_READ,            // (handle, buf, len) -> bytes or -status
    SYS_WRITE,           // (handle, buf, len) -> bytes or -status
    SYS_SEEK,            // (handle, offset, whence) -> position or -status
    SYS_SIZE,            // (handle) -> size or -status
    SYS_TRUNCATE,        // (handle) cuts the file at the current position
    SYS_CLOSE,           // (handle) -> 0 or -status
    SYS_DELETE,          // (path) -> 0 or -status
    SYS_MKDIR,           // (path) -> 0 or -status
    SYS_LIST,            // (dir, index, DirEntry*) -> 0 or -status
    SYS_STAT,            // (path, DirEntry*) -> 0 or -status
    SYS_GETCWD,          // (buf, cap) -> length
    SYS_CHDIR,           // (path) -> 0 or -status
    SYS_VM_ALLOC,        // (hint, size, VM_* flags) -> address or 0
    SYS_VM_FREE,         // (address, size) -> 1 or 0
    SYS_VM_PROTECT,      // (address, size, VM_* flags) -> 1 or 0
    SYS_LOAD_MODULE,     // (name) -> base or 0
    SYS_TIME,            // (WallClock*)
    SYS_MEMINFO,         // (MemInfo*)
    SYS_SPAWN,           // (command line) -> pid or 0
    SYS_WAIT,            // (pid, timeout ms, uint32_t* code) -> 1 finished, 0 timeout, -status
    SYS_KILL,            // (pid) -> 1 or 0
    SYS_DNS,             // (host, uint8_t ip[4]) -> 1 or 0
    SYS_HTTP_GET,        // (url, buf, cap) -> body bytes or -1
    SYS_WIN_CREATE,      // (title, x, y, width, height) -> hwnd or 0
    SYS_WIN_DESTROY,     // (hwnd)
    SYS_WIN_DRAW,        // (hwnd, DrawOp*)
    SYS_WIN_POLL,        // (WinMsg*, timeout ms) -> 1 or 0
    SYS_WIN_INFO,        // (hwnd, WinInfo*) -> 1 or 0; hwnd 0 is the screen
    SYS_WIN_SET,         // (hwnd, WINSET_*, value or text) -> 1 or 0
    SYS_COUNT
};

// Status codes are the matching Win32 error numbers.
enum Status : int32_t {
    ST_OK = 0, ST_NOT_FOUND = 2, ST_PATH_NOT_FOUND = 3, ST_TOO_MANY_FILES = 4,
    ST_ACCESS_DENIED = 5, ST_BAD_HANDLE = 6, ST_NO_MEMORY = 8, ST_NO_MORE_FILES = 18,
    ST_IO_ERROR = 29, ST_EXISTS = 80, ST_BAD_PARAM = 87, ST_DISK_FULL = 112,
    ST_BAD_NAME = 123, ST_DIR_NOT_EMPTY = 145
};

enum : uint32_t {
    OPEN_READ = 1, OPEN_WRITE = 2, OPEN_CREATE = 4, OPEN_EXCLUSIVE = 8, OPEN_TRUNCATE = 16, OPEN_APPEND = 32,
    VM_WRITE = 1, VM_EXEC = 2,
    WINSET_TITLE = 1, WINSET_SHOW = 2, WINSET_INVALIDATE = 3, WINSET_MOVE = 4,
    DRAW_RECT = 1, DRAW_TEXT = 2, DRAW_LINE = 3, DRAW_BLIT = 4,
    DRAW_OPAQUE = 1 // text: also paint the background colour
};

struct DirEntry { char name[256]; uint64_t size; uint32_t isDirectory; uint32_t reserved; };
struct WallClock { uint16_t year, month, day, hour, minute, second, weekday, reserved; };
struct MemInfo { uint64_t totalBytes, freeBytes; };
struct DrawOp { uint32_t op, flags; int32_t x, y, w, h; uint32_t color, bg; const void* data; uint64_t len; };
struct WinMsg { uint32_t hwnd, message; uint64_t wParam; int64_t lParam; uint64_t tick; int32_t x, y; };
struct WinInfo { int32_t x, y, w, h; uint32_t visible, focused; };

// Read-only description of the process, mapped at PROCINFO_VA.
constexpr uint64_t TEB_VA      = 0x0000000210000000ULL;
constexpr uint64_t PEB_VA      = 0x0000000210001000ULL;
constexpr uint64_t PROCINFO_VA = 0x0000000210002000ULL;
constexpr uint32_t MAX_MODULES = 16;
struct ModuleInfo { uint64_t base; uint64_t entry; char name[32]; };
struct ProcInfo {
    uint64_t   exeBase, exeEntry;
    uint32_t   pid, moduleCount;
    ModuleInfo modules[MAX_MODULES]; // [0] is the program; DLLs in dependency order
    char       exePath[260];
    char       cmdLine[1024];
};

} // namespace BriansAbi
