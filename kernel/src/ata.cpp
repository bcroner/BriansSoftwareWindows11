// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "ata.hpp"

namespace {

constexpr uint16_t ATA_DATA       = 0x1F0;
constexpr uint16_t ATA_SECCOUNT   = 0x1F2;
constexpr uint16_t ATA_LBA_LO     = 0x1F3;
constexpr uint16_t ATA_LBA_MID    = 0x1F4;
constexpr uint16_t ATA_LBA_HI     = 0x1F5;
constexpr uint16_t ATA_DRIVE_HEAD = 0x1F6;
constexpr uint16_t ATA_STATUS_CMD = 0x1F7;

constexpr uint8_t ATA_CMD_READ_PIO  = 0x20;
constexpr uint8_t ATA_CMD_WRITE_PIO = 0x30;
constexpr uint8_t ATA_CMD_IDENTIFY  = 0xEC;

bool g_ataPresent = false;

struct [[gnu::packed]] PersistentHeader {
    uint32_t magic;    // 0x42524653 ("BRFS")
    char     name[64];
    uint32_t size;
    uint8_t  reserved[440];
};

inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    asm volatile("inw %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline void outw(uint16_t port, uint16_t val) {
    asm volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

bool ata_wait_drq() {
    for (int i = 0; i < 100000; ++i) {
        uint8_t st = inb(ATA_STATUS_CMD);
        if (st & 0x01) return false; // ERR
        if (!(st & 0x80) && (st & 0x08)) return true; // !BSY && DRQ
    }
    return false;
}

void ata_wait_not_busy() {
    for (int i = 0; i < 100000; ++i) {
        if ((inb(ATA_STATUS_CMD) & 0x80) == 0) return;
    }
}

} // namespace

namespace BriansKernel {

bool ata_init() {
    outb(ATA_DRIVE_HEAD, 0xA0);
    outb(ATA_SECCOUNT, 0);
    outb(ATA_LBA_LO, 0);
    outb(ATA_LBA_MID, 0);
    outb(ATA_LBA_HI, 0);
    outb(ATA_STATUS_CMD, ATA_CMD_IDENTIFY);

    uint8_t status = inb(ATA_STATUS_CMD);
    if (status == 0 || status == 0xFF) {
        g_ataPresent = false;
        return false;
    }

    if (!ata_wait_drq()) {
        g_ataPresent = false;
        return false;
    }

    for (int i = 0; i < 256; ++i) {
        (void)inw(ATA_DATA);
    }

    g_ataPresent = true;
    return true;
}

bool ata_is_present() {
    return g_ataPresent;
}

bool ata_read_sector(uint32_t lba, uint8_t* out512) {
    if (!g_ataPresent || !out512) return false;

    ata_wait_not_busy();
    outb(ATA_DRIVE_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_SECCOUNT, 1);
    outb(ATA_LBA_LO, static_cast<uint8_t>(lba & 0xFF));
    outb(ATA_LBA_MID, static_cast<uint8_t>((lba >> 8) & 0xFF));
    outb(ATA_LBA_HI, static_cast<uint8_t>((lba >> 16) & 0xFF));
    outb(ATA_STATUS_CMD, ATA_CMD_READ_PIO);

    if (!ata_wait_drq()) return false;

    auto* words = reinterpret_cast<uint16_t*>(out512);
    for (int i = 0; i < 256; ++i) {
        words[i] = inw(ATA_DATA);
    }
    return true;
}

bool ata_write_sector(uint32_t lba, const uint8_t* in512) {
    if (!g_ataPresent || !in512) return false;

    ata_wait_not_busy();
    outb(ATA_DRIVE_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_SECCOUNT, 1);
    outb(ATA_LBA_LO, static_cast<uint8_t>(lba & 0xFF));
    outb(ATA_LBA_MID, static_cast<uint8_t>((lba >> 8) & 0xFF));
    outb(ATA_LBA_HI, static_cast<uint8_t>((lba >> 16) & 0xFF));
    outb(ATA_STATUS_CMD, ATA_CMD_WRITE_PIO);

    if (!ata_wait_drq()) return false;

    const auto* words = reinterpret_cast<const uint16_t*>(in512);
    for (int i = 0; i < 256; ++i) {
        outw(ATA_DATA, words[i]);
    }
    outb(ATA_STATUS_CMD, 0xE7); // Cache flush
    ata_wait_not_busy();
    return true;
}

bool ata_save_named_file(const char* name, const uint8_t* data, uint32_t size) {
    if (!g_ataPresent || size > 4096) return false;

    PersistentHeader hdr{};
    hdr.magic = 0x42524653;
    hdr.size = size;
    for (size_t i = 0; i < 63 && name[i] != '\0'; ++i) {
        hdr.name[i] = name[i];
    }

    if (!ata_write_sector(1, reinterpret_cast<const uint8_t*>(&hdr))) return false;

    uint8_t sector[512];
    uint32_t sectors = (size + 511) / 512;
    for (uint32_t s = 0; s < sectors; ++s) {
        for (int b = 0; b < 512; ++b) {
            uint32_t off = s * 512 + static_cast<uint32_t>(b);
            sector[b] = (off < size) ? data[off] : 0;
        }
        if (!ata_write_sector(2 + s, sector)) return false;
    }
    return true;
}

bool ata_load_named_file(char* outName, size_t maxName, uint8_t* outBuf, uint32_t maxBuf, uint32_t* outSize) {
    if (!g_ataPresent) return false;

    PersistentHeader hdr{};
    if (!ata_read_sector(1, reinterpret_cast<uint8_t*>(&hdr))) return false;
    if (hdr.magic != 0x42524653 || hdr.size > maxBuf) return false;

    for (size_t i = 0; i + 1 < maxName && hdr.name[i] != '\0'; ++i) {
        outName[i] = hdr.name[i];
        outName[i + 1] = '\0';
    }

    uint8_t sector[512];
    uint32_t sectors = (hdr.size + 511) / 512;
    for (uint32_t s = 0; s < sectors; ++s) {
        if (!ata_read_sector(2 + s, sector)) return false;
        for (int b = 0; b < 512; ++b) {
            uint32_t off = s * 512 + static_cast<uint32_t>(b);
            if (off < hdr.size) outBuf[off] = sector[b];
        }
    }
    *outSize = hdr.size;
    return true;
}

} // namespace BriansKernel
