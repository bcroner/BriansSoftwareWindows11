// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include <stddef.h>
#include <stdint.h>

extern "C" void* memset(void* dest, int val, size_t len) {
    auto* ptr = static_cast<uint8_t*>(dest);
    uint8_t byteVal = static_cast<uint8_t>(val);
    for (size_t i = 0; i < len; ++i) {
        ptr[i] = byteVal;
    }
    return dest;
}

extern "C" void* memcpy(void* dest, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dest);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < len; ++i) {
        d[i] = s[i];
    }
    return dest;
}

extern "C" void* memmove(void* dest, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dest);
    const auto* s = static_cast<const uint8_t*>(src);
    if (d < s) {
        for (size_t i = 0; i < len; ++i) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = len; i > 0; --i) d[i - 1] = s[i - 1];
    }
    return dest;
}
