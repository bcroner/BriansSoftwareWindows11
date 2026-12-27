// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "fat32.hpp"
#include "ata.hpp"
#include "keyboard.hpp"

namespace {

#pragma pack(push, 1)
struct FAT32BootSector {
    uint8_t  jmpBoot[3];
    char     oemName[8];
    uint16_t bytesPerSec;
    uint8_t  secPerClus;
    uint16_t rsvdSecCnt;
    uint8_t  numFATs;
    uint16_t rootEntCnt;
    uint16_t totSec16;
    uint8_t  media;
    uint16_t fatSz16;
    uint16_t secPerTrk;
    uint16_t numHeads;
    uint32_t hiddSec;
    uint32_t totSec32;
    uint32_t fatSz32;
    uint16_t extFlags;
    uint16_t fsVer;
    uint32_t rootClus;
    uint16_t fsInfo;
    uint16_t bkBootSec;
    uint8_t  reserved[12];
    uint8_t  drvNum;
    uint8_t  reserved1;
    uint8_t  bootSig;
    uint32_t volID;
    char     volLab[11];
    char     filSysType[8];
    uint8_t  bootCode[420];
    uint16_t trailSig; // 0xAA55
};

struct FAT32DirEntry {
    char     name[11]; // 8.3 uppercase padded with spaces
    uint8_t  attr;
    uint8_t  ntRes;
    uint8_t  crtTimeTenth;
    uint16_t crtTime;
    uint16_t crtDate;
    uint16_t lstAccDate;
    uint16_t fstClusHI;
    uint16_t wrtTime;
    uint16_t wrtDate;
    uint16_t fstClusLO;
    uint32_t fileSize;
};
#pragma pack(pop)

constexpr uint32_t RSVD_SECTORS = 32;
constexpr uint32_t FAT_SECTORS  = 128;
constexpr uint32_t DATA_START_LBA = RSVD_SECTORS + FAT_SECTORS; // LBA 160 = Cluster 2

bool g_fat32Mounted = false;

void to_fat_name83(const char* input, char out11[11]) {
    for (int i = 0; i < 11; ++i) out11[i] = ' ';
    int dst = 0;
    for (int i = 0; input[i] != '\0'; ++i) {
        char c = input[i];
        if (c == '.') {
            dst = 8;
            continue;
        }
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        if (dst < 11) out11[dst++] = c;
    }
}

void from_fat_name83(const char in11[11], char outName[16]) {
    int p = 0;
    for (int i = 0; i < 8 && in11[i] != ' '; ++i) outName[p++] = in11[i];
    if (in11[8] != ' ') {
        outName[p++] = '.';
        for (int i = 8; i < 11 && in11[i] != ' '; ++i) outName[p++] = in11[i];
    }
    outName[p] = '\0';
}

bool name83_eq(const char a[11], const char b[11]) {
    for (int i = 0; i < 11; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

uint32_t cluster_to_lba(uint32_t cluster) {
    return DATA_START_LBA + (cluster - 2);
}

void print_u32(uint32_t val) {
    char buf[16];
    int idx = 0;
    if (val == 0) {
        BriansKernel::console_putchar('0');
        return;
    }
    while (val > 0 && idx < 15) {
        buf[idx++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    while (idx > 0) BriansKernel::console_putchar(buf[--idx]);
}

} // namespace

namespace BriansKernel {

bool fat32_mount_or_format() {
    if (!ata_is_present()) return false;

    uint8_t sec0[512] = {};
    if (!ata_read_sector(0, sec0)) return false;

    auto* bpb = reinterpret_cast<FAT32BootSector*>(sec0);
    if (bpb->trailSig == 0xAA55 &&
        bpb->filSysType[0] == 'F' && bpb->filSysType[1] == 'A' &&
        bpb->filSysType[2] == 'T' && bpb->filSysType[3] == '3' && bpb->filSysType[4] == '2') {
        g_fat32Mounted = true;
        return true;
    }

    // Format 16 MiB ATA disk with a clean-room FAT32 BPB
    for (int i = 0; i < 512; ++i) sec0[i] = 0;
    bpb->jmpBoot[0] = 0xEB; bpb->jmpBoot[1] = 0x58; bpb->jmpBoot[2] = 0x90;
    const char* oem = "BRIANOS ";
    for (int i = 0; i < 8; ++i) bpb->oemName[i] = oem[i];
    bpb->bytesPerSec = 512;
    bpb->secPerClus  = 1;
    bpb->rsvdSecCnt  = RSVD_SECTORS;
    bpb->numFATs     = 1;
    bpb->media       = 0xF8;
    bpb->totSec32    = 32768; // 16 MiB
    bpb->fatSz32     = FAT_SECTORS;
    bpb->rootClus    = 2;
    bpb->fsInfo      = 1;
    bpb->bkBootSec   = 6;
    bpb->drvNum      = 0x80;
    bpb->bootSig     = 0x29;
    bpb->volID       = 0x20261227;
    const char* lab = "BRIANSWIN11";
    const char* fst = "FAT32   ";
    for (int i = 0; i < 11; ++i) bpb->volLab[i] = lab[i];
    for (int i = 0; i < 8; ++i)  bpb->filSysType[i] = fst[i];
    bpb->trailSig    = 0xAA55;

    if (!ata_write_sector(0, sec0)) return false;

    // Initialize FAT sector 0 (Cluster 0, Cluster 1, Cluster 2 = Root Dir EOC)
    uint8_t fatSec[512] = {};
    auto* fat32 = reinterpret_cast<uint32_t*>(fatSec);
    fat32[0] = 0x0FFFFFF8;
    fat32[1] = 0x0FFFFFFF;
    fat32[2] = 0x0FFFFFFF;
    if (!ata_write_sector(RSVD_SECTORS, fatSec)) return false;

    // Zero root directory cluster (Cluster 2 -> LBA 160)
    uint8_t zeroSec[512] = {};
    if (!ata_write_sector(cluster_to_lba(2), zeroSec)) return false;

    g_fat32Mounted = true;
    return true;
}

void fat32_list_root() {
    if (!g_fat32Mounted) {
        console_print("[FAT32] Volume not mounted.\n");
        return;
    }

    uint8_t rootSec[512] = {};
    if (!ata_read_sector(cluster_to_lba(2), rootSec)) return;

    auto* entries = reinterpret_cast<FAT32DirEntry*>(rootSec);
    console_print("FAT32 Root Volume (BRIANSWIN11):\n");
    for (int i = 0; i < 16; ++i) {
        uint8_t first = static_cast<uint8_t>(entries[i].name[0]);
        if (first == 0x00) break;
        if (first == 0xE5 || (entries[i].attr & 0x08)) continue;

        char nameBuf[16];
        from_fat_name83(entries[i].name, nameBuf);
        print_u32(entries[i].fileSize);
        console_print(" B   ");
        console_print(nameBuf);
        console_putchar('\n');
    }
}

bool fat32_write_file_83(const char* name83, const uint8_t* data, uint32_t size) {
    if (!g_fat32Mounted || size > 512) return false;

    char target83[11];
    to_fat_name83(name83, target83);

    uint8_t fatSec[512] = {};
    uint8_t rootSec[512] = {};
    if (!ata_read_sector(RSVD_SECTORS, fatSec)) return false;
    if (!ata_read_sector(cluster_to_lba(2), rootSec)) return false;

    auto* fat32 = reinterpret_cast<uint32_t*>(fatSec);
    auto* entries = reinterpret_cast<FAT32DirEntry*>(rootSec);

    // Find existing entry or first free slot in Root Dir
    int slot = -1;
    uint32_t clus = 0;
    for (int i = 0; i < 16; ++i) {
        uint8_t first = static_cast<uint8_t>(entries[i].name[0]);
        if (first != 0x00 && first != 0xE5 && name83_eq(entries[i].name, target83)) {
            slot = i;
            clus = (static_cast<uint32_t>(entries[i].fstClusHI) << 16) | entries[i].fstClusLO;
            break;
        }
        if (slot < 0 && (first == 0x00 || first == 0xE5)) {
            slot = i;
        }
    }
    if (slot < 0) return false;

    if (clus < 3) {
        for (uint32_t c = 3; c < 128; ++c) {
            if (fat32[c] == 0) {
                clus = c;
                fat32[c] = 0x0FFFFFFF;
                break;
            }
        }
    }
    if (clus < 3) return false;

    uint8_t dataSec[512] = {};
    for (uint32_t i = 0; i < size; ++i) dataSec[i] = data[i];
    if (!ata_write_sector(cluster_to_lba(clus), dataSec)) return false;

    for (int i = 0; i < 11; ++i) entries[slot].name[i] = target83[i];
    entries[slot].attr = 0x20; // ARCHIVE
    entries[slot].fstClusHI = static_cast<uint16_t>((clus >> 16) & 0xFFFF);
    entries[slot].fstClusLO = static_cast<uint16_t>(clus & 0xFFFF);
    entries[slot].fileSize  = size;

    return ata_write_sector(RSVD_SECTORS, fatSec) && ata_write_sector(cluster_to_lba(2), rootSec);
}

bool fat32_read_file_83(const char* name83, uint8_t* outBuf, uint32_t maxBuf, uint32_t* outSize) {
    if (!g_fat32Mounted) return false;

    char target83[11];
    to_fat_name83(name83, target83);

    uint8_t rootSec[512] = {};
    if (!ata_read_sector(cluster_to_lba(2), rootSec)) return false;

    auto* entries = reinterpret_cast<FAT32DirEntry*>(rootSec);
    for (int i = 0; i < 16; ++i) {
        uint8_t first = static_cast<uint8_t>(entries[i].name[0]);
        if (first == 0x00) break;
        if (first == 0xE5) continue;

        if (name83_eq(entries[i].name, target83)) {
            uint32_t clus = (static_cast<uint32_t>(entries[i].fstClusHI) << 16) | entries[i].fstClusLO;
            uint32_t sz = entries[i].fileSize;
            if (sz > maxBuf || sz > 512) return false;

            uint8_t dataSec[512] = {};
            if (!ata_read_sector(cluster_to_lba(clus), dataSec)) return false;
            for (uint32_t b = 0; b < sz; ++b) outBuf[b] = dataSec[b];
            *outSize = sz;
            return true;
        }
    }
    return false;
}

} // namespace BriansKernel
