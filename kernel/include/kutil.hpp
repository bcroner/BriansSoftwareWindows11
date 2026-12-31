// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stddef.h>
#include <stdint.h>

// Small helpers shared by every kernel subsystem.
extern "C" void* memset(void* dest, int val, size_t len);
extern "C" void* memcpy(void* dest, const void* src, size_t len);
extern "C" void* memmove(void* dest, const void* src, size_t len);
extern "C" int   memcmp(const void* a, const void* b, size_t len);

namespace BriansKernel {

inline void outb(uint16_t port, uint8_t v)  { asm volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
inline void outw(uint16_t port, uint16_t v) { asm volatile("outw %0, %1" : : "a"(v), "Nd"(port)); }
inline void outl(uint16_t port, uint32_t v) { asm volatile("outl %0, %1" : : "a"(v), "Nd"(port)); }
inline uint8_t  inb(uint16_t port) { uint8_t r;  asm volatile("inb %1, %0" : "=a"(r) : "Nd"(port)); return r; }
inline uint16_t inw(uint16_t port) { uint16_t r; asm volatile("inw %1, %0" : "=a"(r) : "Nd"(port)); return r; }
inline uint32_t inl(uint16_t port) { uint32_t r; asm volatile("inl %1, %0" : "=a"(r) : "Nd"(port)); return r; }

inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}
inline void wrmsr(uint32_t msr, uint64_t val) {
    asm volatile("wrmsr" : : "c"(msr), "a"(static_cast<uint32_t>(val)), "d"(static_cast<uint32_t>(val >> 32)));
}

inline char to_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }
inline char to_upper(char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 32) : c; }

inline size_t str_len(const char* s) { size_t n = 0; while (s[n]) ++n; return n; }

inline bool str_eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
inline bool str_ieq(const char* a, const char* b) {
    while (*a && to_lower(*a) == to_lower(*b)) { ++a; ++b; }
    return to_lower(*a) == to_lower(*b);
}
inline bool str_istarts(const char* s, const char* prefix) {
    while (*prefix) { if (to_lower(*s++) != to_lower(*prefix++)) return false; }
    return true;
}
inline bool str_iends(const char* s, const char* suffix) {
    size_t a = str_len(s), b = str_len(suffix);
    return a >= b && str_ieq(s + a - b, suffix);
}
// Copies with truncation; always terminates.
inline void str_copy(char* dst, const char* src, size_t cap) {
    if (cap == 0) return;
    size_t i = 0;
    for (; i + 1 < cap && src[i]; ++i) dst[i] = src[i];
    dst[i] = '\0';
}
inline void str_cat(char* dst, const char* src, size_t cap) {
    size_t n = str_len(dst);
    if (n < cap) str_copy(dst + n, src, cap - n);
}
// Writes val in decimal, left-padded with `pad` to `width`; returns the length.
inline size_t fmt_u64(char* out, uint64_t val, size_t width = 0, char pad = ' ') {
    char tmp[24];
    size_t n = 0;
    do { tmp[n++] = static_cast<char>('0' + val % 10); val /= 10; } while (val);
    while (n < width && n < sizeof(tmp) - 1) tmp[n++] = pad;
    for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
    out[n] = '\0';
    return n;
}
inline bool parse_u32(const char* s, uint32_t& out) {
    if (!*s) return false;
    uint64_t v = 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10 + static_cast<uint64_t>(*s - '0');
        if (v > 0xFFFFFFFFULL) return false;
    }
    out = static_cast<uint32_t>(v);
    return true;
}

void serial_init();
void serial_putc(char c);
void serial_print(const char* s);
int  serial_getc(); // -1 when nothing is waiting

} // namespace BriansKernel
