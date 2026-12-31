// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "rtc.hpp"
#include "kutil.hpp"

namespace {
uint8_t cmos(uint8_t reg) {
    BriansKernel::outb(0x70, static_cast<uint8_t>(0x80 | reg));
    return BriansKernel::inb(0x71);
}
}

namespace BriansKernel {

WallClock rtc_now() {
    static constexpr uint8_t REGS[7] = { 0x00, 0x02, 0x04, 0x07, 0x08, 0x09, 0x32 };
    uint8_t a[7] = {}, b[7] = {};
    // Read until two passes agree, so an update in progress is never half seen.
    for (int attempt = 0; attempt < 5; ++attempt) {
        for (int i = 0; i < 100000 && (cmos(0x0A) & 0x80); ++i) {}
        for (int i = 0; i < 7; ++i) a[i] = cmos(REGS[i]);
        for (int i = 0; i < 100000 && (cmos(0x0A) & 0x80); ++i) {}
        for (int i = 0; i < 7; ++i) b[i] = cmos(REGS[i]);
        if (memcmp(a, b, sizeof(a)) == 0) break;
    }
    uint8_t mode = cmos(0x0B);
    bool pm = !(mode & 0x02) && (b[2] & 0x80);
    b[2] &= 0x7F;
    if (!(mode & 0x04)) {
        for (uint8_t& v : b) v = static_cast<uint8_t>((v >> 4) * 10 + (v & 0x0F));
    }
    if (!(mode & 0x02)) b[2] = static_cast<uint8_t>(b[2] % 12 + (pm ? 12 : 0));

    WallClock t{};
    t.second = b[0];
    t.minute = b[1];
    t.hour = b[2];
    t.day = b[3];
    t.month = b[4];
    t.year = static_cast<uint16_t>((b[6] >= 19 && b[6] <= 21 ? b[6] : 20) * 100 + b[5]);
    static constexpr uint8_t SHIFT[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y = t.year - (t.month < 3 ? 1 : 0);
    if (t.month >= 1 && t.month <= 12) t.weekday = static_cast<uint16_t>((y + y / 4 - y / 100 + y / 400 + SHIFT[t.month - 1] + t.day) % 7);
    return t;
}

} // namespace BriansKernel
