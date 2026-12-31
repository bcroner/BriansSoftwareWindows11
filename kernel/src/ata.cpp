// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "ata.hpp"
#include "kutil.hpp"

namespace {

using namespace BriansKernel;

constexpr uint16_t ATA_DATA       = 0x1F0;
constexpr uint16_t ATA_SECCOUNT   = 0x1F2;
constexpr uint16_t ATA_LBA_LO     = 0x1F3;
constexpr uint16_t ATA_LBA_MID    = 0x1F4;
constexpr uint16_t ATA_LBA_HI     = 0x1F5;
constexpr uint16_t ATA_DRIVE_HEAD = 0x1F6;
constexpr uint16_t ATA_STATUS_CMD = 0x1F7;
constexpr uint16_t ATA_CONTROL    = 0x3F6;

constexpr uint8_t ST_ERR = 0x01, ST_DRQ = 0x08, ST_DF = 0x20, ST_BSY = 0x80;

uint32_t g_sectors = 0;

// Each status read takes roughly a microsecond, so this allows several seconds.
bool wait_idle() {
    for (int i = 0; i < 4; ++i) (void)inb(ATA_CONTROL); // 400 ns for the status to settle
    for (int i = 0; i < 5000000; ++i) {
        if ((inb(ATA_STATUS_CMD) & ST_BSY) == 0) return true;
    }
    return false;
}

bool wait_data() {
    if (!wait_idle()) return false;
    for (int i = 0; i < 5000000; ++i) {
        uint8_t st = inb(ATA_STATUS_CMD);
        if (st & (ST_ERR | ST_DF)) return false;
        if ((st & (ST_BSY | ST_DRQ)) == ST_DRQ) return true;
    }
    return false;
}

bool command(uint32_t lba, uint32_t count, uint8_t cmd) {
    if (!wait_idle()) return false;
    outb(ATA_DRIVE_HEAD, static_cast<uint8_t>(0xE0 | ((lba >> 24) & 0x0F)));
    if (!wait_idle()) return false;
    outb(ATA_SECCOUNT, static_cast<uint8_t>(count)); // 0 means 256
    outb(ATA_LBA_LO, static_cast<uint8_t>(lba));
    outb(ATA_LBA_MID, static_cast<uint8_t>(lba >> 8));
    outb(ATA_LBA_HI, static_cast<uint8_t>(lba >> 16));
    outb(ATA_STATUS_CMD, cmd);
    return true;
}

bool range_ok(uint32_t lba, uint32_t count) {
    return count <= g_sectors && lba <= g_sectors - count;
}

} // namespace

namespace BriansKernel {

bool ata_init() {
    g_sectors = 0;
    if (inb(ATA_STATUS_CMD) == 0xFF) return false; // no controller
    outb(ATA_CONTROL, 0x02);                       // polled mode: no interrupts
    outb(ATA_DRIVE_HEAD, 0xE0);
    if (!wait_idle()) return false;
    outb(ATA_SECCOUNT, 0);
    outb(ATA_LBA_LO, 0);
    outb(ATA_LBA_MID, 0);
    outb(ATA_LBA_HI, 0);
    outb(ATA_STATUS_CMD, 0xEC); // IDENTIFY DEVICE
    if (inb(ATA_STATUS_CMD) == 0 || !wait_data()) return false; // empty bay, or an ATAPI drive

    uint16_t id[256];
    for (uint16_t& w : id) w = inw(ATA_DATA);
    g_sectors = (static_cast<uint32_t>(id[61]) << 16) | id[60];
    return g_sectors != 0;
}

bool ata_is_present() { return g_sectors != 0; }
uint32_t ata_sector_count() { return g_sectors; }

bool ata_read(uint32_t lba, uint32_t count, void* out) {
    if (!range_ok(lba, count)) return false;
    auto* dst = static_cast<uint8_t*>(out);
    while (count > 0) {
        uint32_t n = count > 256 ? 256 : count;
        if (!command(lba, n, 0x20)) return false;
        for (uint32_t s = 0; s < n; ++s, dst += 512) {
            if (!wait_data()) return false;
            void* d = dst;
            size_t words = 256;
            asm volatile("rep insw" : "+D"(d), "+c"(words) : "d"(ATA_DATA) : "memory");
        }
        lba += n;
        count -= n;
    }
    return true;
}

bool ata_write(uint32_t lba, uint32_t count, const void* in) {
    if (!range_ok(lba, count)) return false;
    const auto* src = static_cast<const uint8_t*>(in);
    while (count > 0) {
        uint32_t n = count > 256 ? 256 : count;
        if (!command(lba, n, 0x30)) return false;
        for (uint32_t s = 0; s < n; ++s, src += 512) {
            if (!wait_data()) return false;
            const void* p = src;
            size_t words = 256;
            asm volatile("rep outsw" : "+S"(p), "+c"(words) : "d"(ATA_DATA) : "memory");
        }
        if (!wait_idle() || (inb(ATA_STATUS_CMD) & (ST_ERR | ST_DF))) return false;
        lba += n;
        count -= n;
    }
    return true;
}

bool ata_flush() {
    if (!g_sectors) return false;
    outb(ATA_STATUS_CMD, 0xE7); // FLUSH CACHE
    return wait_idle() && (inb(ATA_STATUS_CMD) & (ST_ERR | ST_DF)) == 0;
}

} // namespace BriansKernel
