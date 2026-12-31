// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "kutil.hpp"

extern "C" void* memset(void* dest, int val, size_t len) {
    void* d = dest;
    asm volatile("rep stosb" : "+D"(d), "+c"(len) : "a"(val) : "memory");
    return dest;
}

extern "C" void* memcpy(void* dest, const void* src, size_t len) {
    void* d = dest;
    size_t quads = len / 8;
    size_t tail = len % 8;
    asm volatile("rep movsq" : "+D"(d), "+S"(src), "+c"(quads) : : "memory");
    asm volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(tail) : : "memory");
    return dest;
}

extern "C" void* memmove(void* dest, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dest);
    const auto* s = static_cast<const uint8_t*>(src);
    if (d <= s || d >= s + len) return memcpy(dest, src, len);
    asm volatile("std; rep movsb; cld" : : "D"(d + len - 1), "S"(s + len - 1), "c"(len) : "memory");
    return dest;
}

extern "C" int memcmp(const void* a, const void* b, size_t len) {
    const auto* x = static_cast<const uint8_t*>(a);
    const auto* y = static_cast<const uint8_t*>(b);
    for (size_t i = 0; i < len; ++i) {
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    }
    return 0;
}

namespace BriansKernel {

namespace {
constexpr uint16_t COM1 = 0x3F8;
bool g_serialOk = false;
}

void serial_init() {
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80); // DLAB: 38400 baud
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); // 8N1
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
    g_serialOk = inb(COM1 + 5) != 0xFF; // floating bus: no UART on this machine
}

void serial_putc(char c) {
    if (!g_serialOk) return;
    for (int i = 0; i < 100000 && (inb(COM1 + 5) & 0x20) == 0; ++i) {}
    outb(COM1, static_cast<uint8_t>(c));
}

void serial_print(const char* s) {
    for (; *s; ++s) {
        if (*s == '\n') serial_putc('\r');
        serial_putc(*s);
    }
}

int serial_getc() {
    if (!g_serialOk || (inb(COM1 + 5) & 0x01) == 0) return -1;
    return inb(COM1);
}

} // namespace BriansKernel
