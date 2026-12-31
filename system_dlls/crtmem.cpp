// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

// The memory primitives a compiler may call on its own; linked into every binary.
#include <stddef.h>

extern "C" {
int _fltused = 0;

void* memset(void* d, int v, size_t n) {
    void* p = d;
    asm volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(v) : "memory");
    return d;
}
void* memcpy(void* d, const void* s, size_t n) {
    void* p = d;
    asm volatile("rep movsb" : "+D"(p), "+S"(s), "+c"(n) : : "memory");
    return d;
}
void* memmove(void* d, const void* s, size_t n) {
    char* a = (char*)d;
    const char* b = (const char*)s;
    if (a <= b || a >= b + n) return memcpy(d, s, n);
    while (n--) a[n] = b[n];
    return d;
}
int memcmp(const void* a, const void* b, size_t n) {
    const unsigned char* x = (const unsigned char*)a;
    const unsigned char* y = (const unsigned char*)b;
    for (; n; --n, ++x, ++y) if (*x != *y) return *x - *y;
    return 0;
}
}
