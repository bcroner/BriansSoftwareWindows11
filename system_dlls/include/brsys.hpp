// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
// System-call wrappers and small helpers private to the system DLLs.
#include "brians_abi.hpp"
#include <windows.h>

namespace br {

using namespace BriansAbi;

template <typename A = int, typename B = int, typename C = int, typename D = int, typename E = int>
inline int64_t sys(Syscall n, A a = {}, B b = {}, C c = {}, D d = {}, E e = {}) {
    uint64_t rax = n;
    register uint64_t r10 asm("r10") = (uint64_t)d;
    register uint64_t r8 asm("r8") = (uint64_t)e;
    asm volatile("syscall" : "+a"(rax)
                 : "D"((uint64_t)a), "S"((uint64_t)b), "d"((uint64_t)c), "r"(r10), "r"(r8)
                 : "rcx", "r11", "memory");
    return (int64_t)rax;
}

inline size_t len(const char* s) { size_t n = 0; while (s[n]) ++n; return n; }
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
inline bool ieq(const char* a, const char* b) {
    while (*a && lower(*a) == lower(*b)) { ++a; ++b; }
    return lower(*a) == lower(*b);
}
inline void copy(char* d, const char* s, size_t cap) {
    size_t i = 0;
    for (; s && s[i] && i + 1 < cap; ++i) d[i] = s[i];
    if (cap) d[i] = 0;
}
inline const ProcInfo& proc() { return *(const ProcInfo*)PROCINFO_VA; }
inline void* halloc(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
inline void hfree(void* p) { HeapFree(GetProcessHeap(), 0, p); }

// Drawing state shared by user32 (which creates DCs) and gdi32 (which uses them).
struct GdiObject { enum Type { Brush = 1, Pen, Font } type; COLORREF color; bool null, stock; };
struct DeviceContext { HWND hwnd; COLORREF text, back; int mode; GdiObject* brush; GdiObject* pen; GdiObject* font; POINT at; bool used; };
inline uint32_t argb(COLORREF c) { return 0xFF000000U | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); }
inline uint32_t hwnd32(HWND h) { return (uint32_t)(uintptr_t)h; }
inline void draw(HWND h, uint32_t op, int x, int y, int w, int hgt, uint32_t color, uint32_t bg = 0, uint32_t flags = 0,
                 const void* data = nullptr, uint64_t n = 0) {
    DrawOp o{ op, flags, x, y, w, hgt, color, bg, data, n };
    sys(SYS_WIN_DRAW, hwnd32(h), &o);
}

} // namespace br
