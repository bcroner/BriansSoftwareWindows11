// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "fat32.hpp"
#include "ata.hpp"
#include "kutil.hpp"
#include "pmm.hpp"
#include "rtc.hpp"

using namespace BriansAbi;

namespace {

using namespace BriansKernel;

struct [[gnu::packed]] BootSector {
    uint8_t  jmp[3];
    char     oem[8];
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
    uint16_t signature;
};
static_assert(sizeof(BootSector) == 512);

struct [[gnu::packed]] RawEntry {
    char     name[11];
    uint8_t  attr;
    uint8_t  ntRes; // 0x08 lower-case base, 0x10 lower-case extension
    uint8_t  crtTenth;
    uint16_t crtTime, crtDate, accDate, clusHi, wrtTime, wrtDate, clusLo;
    uint32_t size;
};
static_assert(sizeof(RawEntry) == 32);

constexpr uint8_t  ATTR_DIR = 0x10, ATTR_VOLUME = 0x08, ATTR_LFN = 0x0F, ATTR_ARCHIVE = 0x20, ATTR_READONLY = 0x01;
constexpr uint32_t CLUS_MASK = 0x0FFFFFFF;

struct Volume {
    uint32_t start;      // first sector of the volume
    uint32_t spc;        // sectors per cluster
    uint32_t fatStart, fatSize, numFats;
    uint32_t dataStart;
    uint32_t clusters;   // valid cluster numbers are 2 .. clusters + 1
    uint32_t root;
    uint32_t fsInfo;     // 0 when the volume has none
    uint32_t freeCount, nextFree;
};

Volume     g_vol{};
Fat32State g_state = Fat32State::NoDisk;

alignas(16) uint8_t g_fatBuf[512];
uint32_t g_fatBufSector = 0xFFFFFFFF;
bool     g_fatBufDirty = false;

bool valid_cluster(uint32_t c) { return c >= 2 && c < g_vol.clusters + 2; }
uint32_t cluster_lba(uint32_t c) { return g_vol.dataStart + (c - 2) * g_vol.spc; }

bool fat_writeback() {
    if (!g_fatBufDirty) return true;
    for (uint32_t i = 0; i < g_vol.numFats; ++i) {
        if (!ata_write(g_vol.fatStart + i * g_vol.fatSize + g_fatBufSector, 1, g_fatBuf)) return false;
    }
    g_fatBufDirty = false;
    return true;
}

uint32_t* fat_slot(uint32_t c) {
    uint32_t sector = c / 128;
    if (sector != g_fatBufSector) {
        if (!fat_writeback()) return nullptr;
        g_fatBufSector = 0xFFFFFFFF;
        if (!ata_read(g_vol.fatStart + sector, 1, g_fatBuf)) return nullptr;
        g_fatBufSector = sector;
    }
    return reinterpret_cast<uint32_t*>(g_fatBuf) + c % 128;
}

// Next cluster in a chain, or 0 at the end or on a damaged link.
uint32_t fat_next(uint32_t c) {
    uint32_t* s = fat_slot(c);
    uint32_t v = s ? *s & CLUS_MASK : 0;
    return valid_cluster(v) ? v : 0;
}

bool fat_set(uint32_t c, uint32_t v) {
    uint32_t* s = fat_slot(c);
    if (!s) return false;
    *s = (*s & ~CLUS_MASK) | v;
    g_fatBufDirty = true;
    return true;
}

uint32_t alloc_cluster(uint32_t prev) {
    uint32_t c = valid_cluster(g_vol.nextFree) ? g_vol.nextFree : 2;
    for (uint32_t i = 0; i < g_vol.clusters; ++i, c = c + 1 < g_vol.clusters + 2 ? c + 1 : 2) {
        uint32_t* s = fat_slot(c);
        if (!s) return 0;
        if ((*s & CLUS_MASK) != 0) continue;
        if (!fat_set(c, CLUS_MASK) || (prev && !fat_set(prev, c))) return 0;
        --g_vol.freeCount;
        g_vol.nextFree = c + 1;
        return c;
    }
    return 0;
}

void free_chain(uint32_t c) {
    // The bound stops a damaged, circular chain from looping forever.
    for (uint32_t i = 0; valid_cluster(c) && i < g_vol.clusters; ++i) {
        uint32_t next = fat_next(c);
        if (!fat_set(c, 0)) return;
        ++g_vol.freeCount;
        c = next;
    }
}

bool sync() {
    bool ok = fat_writeback();
    if (g_vol.fsInfo) {
        uint8_t s[512];
        if (ata_read(g_vol.fsInfo, 1, s) && *reinterpret_cast<uint32_t*>(s) == 0x41615252) {
            *reinterpret_cast<uint32_t*>(s + 488) = g_vol.freeCount;
            *reinterpret_cast<uint32_t*>(s + 492) = g_vol.nextFree;
            ok = ata_write(g_vol.fsInfo, 1, s) && ok;
        }
    }
    return ata_flush() && ok;
}

// ---- Names -------------------------------------------------------------

bool valid_83_char(char c) {
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
    for (const char* p = "!#$%&'()-@^_`{}~"; *p; ++p) if (c == *p) return true;
    return false;
}

bool make_83(const char* name, size_t len, char out[11], uint8_t& ntRes) {
    memset(out, ' ', 11);
    ntRes = 0;
    size_t dot = len;
    for (size_t i = 0; i < len; ++i) if (name[i] == '.') dot = i;
    size_t extLen = dot < len ? len - dot - 1 : 0;
    if (dot == 0 || dot > 8 || extLen > 3 || (dot < len && extLen == 0)) return false;
    bool lower[2] = {}, upper[2] = {};
    for (size_t i = 0; i < len; ++i) {
        if (i == dot) continue;
        int part = i > dot;
        char c = name[i];
        if (c >= 'a' && c <= 'z') lower[part] = true;
        if (c >= 'A' && c <= 'Z') upper[part] = true;
        c = to_upper(c);
        if (!valid_83_char(c)) return false;
        out[part ? 8 + i - dot - 1 : i] = c;
    }
    if (lower[0] && !upper[0]) ntRes |= 0x08;
    if (lower[1] && !upper[1]) ntRes |= 0x10;
    return true;
}

void short_name(const RawEntry& e, char out[13]) {
    size_t n = 0;
    for (int i = 0; i < 8 && e.name[i] != ' '; ++i) out[n++] = (e.ntRes & 0x08) ? to_lower(e.name[i]) : e.name[i];
    if (n && static_cast<uint8_t>(out[0]) == 0x05) out[0] = static_cast<char>(0xE5);
    if (e.name[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11 && e.name[i] != ' '; ++i) out[n++] = (e.ntRes & 0x10) ? to_lower(e.name[i]) : e.name[i];
    }
    out[n] = '\0';
}

uint8_t lfn_checksum(const char name[11]) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; ++i) sum = static_cast<uint8_t>(((sum & 1) << 7) + (sum >> 1) + static_cast<uint8_t>(name[i]));
    return sum;
}

// ---- Directories -------------------------------------------------------

struct Slot { uint32_t lba; uint32_t index; };

struct Found {
    RawEntry raw;
    char     name[256]; // long name when there is one
    char     alias[13]; // short name
    Slot     slot;
    Slot     lfn[20];
    int      lfnCount;
};

uint32_t first_cluster(const RawEntry& e) { return (static_cast<uint32_t>(e.clusHi) << 16) | e.clusLo; }

// Calls visit(Found&) for every live entry until it returns true.
template <typename F>
bool walk_dir(uint32_t clus, F visit) {
    uint8_t buf[512];
    Found f;
    f.lfnCount = 0;
    char longName[261] = {};
    uint8_t longSum = 0;
    int longNext = 0; // sequence number expected next, 0 when no long name is pending

    for (uint32_t guard = 0; valid_cluster(clus) && guard < g_vol.clusters; ++guard, clus = fat_next(clus)) {
        for (uint32_t s = 0; s < g_vol.spc; ++s) {
            uint32_t lba = cluster_lba(clus) + s;
            if (!ata_read(lba, 1, buf)) return false;
            auto* e = reinterpret_cast<RawEntry*>(buf);
            for (uint32_t i = 0; i < 16; ++i) {
                uint8_t first = static_cast<uint8_t>(e[i].name[0]);
                if (first == 0) return false;
                if (first == 0xE5) { longNext = 0; f.lfnCount = 0; continue; }
                if ((e[i].attr & 0x3F) == ATTR_LFN) {
                    const auto* raw = reinterpret_cast<const uint8_t*>(&e[i]);
                    int seq = raw[0] & 0x1F;
                    if (raw[0] & 0x40) {
                        memset(longName, 0, sizeof(longName));
                        longSum = raw[13];
                        f.lfnCount = 0;
                    } else if (seq != longNext || raw[13] != longSum) {
                        longNext = 0;
                        f.lfnCount = 0;
                        continue;
                    }
                    if (seq < 1 || seq > 20) { longNext = 0; continue; }
                    static constexpr uint8_t AT[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                    for (int c = 0; c < 13; ++c) {
                        uint16_t u = static_cast<uint16_t>(raw[AT[c]] | (raw[AT[c] + 1] << 8));
                        if (u == 0 || u == 0xFFFF) break;
                        longName[(seq - 1) * 13 + c] = u < 127 ? static_cast<char>(u) : '_';
                    }
                    f.lfn[f.lfnCount++] = { lba, i };
                    longNext = seq - 1;
                    if (longNext == 0) longNext = -1; // complete: belongs to the next short entry
                    continue;
                }
                bool haveLong = longNext == -1 && lfn_checksum(e[i].name) == longSum;
                longNext = 0;
                if (!haveLong) f.lfnCount = 0;
                if (!(e[i].attr & ATTR_VOLUME) && first != '.') {
                    f.raw = e[i];
                    f.slot = { lba, i };
                    short_name(e[i], f.alias);
                    str_copy(f.name, haveLong ? longName : f.alias, sizeof(f.name));
                    if (visit(f)) return true;
                }
                f.lfnCount = 0;
            }
        }
    }
    return false;
}

struct Lookup {
    bool        found;
    bool        parentOk;
    uint32_t    parent; // cluster of the directory holding (or that would hold) it
    const char* leaf;
    Found       entry;
};

bool name_matches(const char* have, const char* want, size_t len) {
    if (str_len(have) != len) return false;
    for (size_t i = 0; i < len; ++i) if (to_lower(have[i]) != to_lower(want[i])) return false;
    return true;
}

void lookup(const char* path, Lookup& r) {
    r.found = false;
    r.parentOk = false;
    r.parent = g_vol.root;
    r.leaf = path;
    uint32_t dir = g_vol.root;
    for (;;) {
        size_t len = 0;
        while (path[len] && path[len] != '\\') ++len;
        r.parent = dir;
        r.leaf = path;
        r.parentOk = path[len] == '\0';
        bool hit = walk_dir(dir, [&](Found& f) {
            if (!name_matches(f.name, path, len) && !name_matches(f.alias, path, len)) return false;
            r.entry = f;
            return true;
        });
        if (!hit) return;
        if (path[len] == '\0') { r.found = true; return; }
        if (!(r.entry.raw.attr & ATTR_DIR)) return;
        dir = first_cluster(r.entry.raw);
        path += len + 1;
    }
}

int missing(const Lookup& r) { return r.parentOk ? ST_NOT_FOUND : ST_PATH_NOT_FOUND; }

bool resolve_dir(const char* path, uint32_t& clus) {
    if (!*path) { clus = g_vol.root; return true; }
    static Lookup r; // large, and the kernel never re-enters here
    lookup(path, r);
    if (!r.found || !(r.entry.raw.attr & ATTR_DIR)) return false;
    clus = first_cluster(r.entry.raw);
    return true;
}

void stamp(RawEntry& e) {
    WallClock t = rtc_now();
    int year = t.year < 1980 ? 1980 : t.year;
    e.wrtDate = static_cast<uint16_t>(((year - 1980) << 9) | (t.month << 5) | t.day);
    e.wrtTime = static_cast<uint16_t>((t.hour << 11) | (t.minute << 5) | (t.second / 2));
    e.accDate = e.wrtDate;
}

bool store_entry(const Slot& at, const RawEntry& e) {
    uint8_t buf[512];
    if (!ata_read(at.lba, 1, buf)) return false;
    reinterpret_cast<RawEntry*>(buf)[at.index] = e;
    return ata_write(at.lba, 1, buf);
}

bool zero_cluster(uint32_t c) {
    uint8_t z[512] = {};
    for (uint32_t s = 0; s < g_vol.spc; ++s) if (!ata_write(cluster_lba(c) + s, 1, z)) return false;
    return true;
}

// Finds an unused directory slot, adding a cluster when the directory is full.
int free_slot(uint32_t clus, Slot& out) {
    uint8_t buf[512];
    uint32_t last = clus;
    for (uint32_t guard = 0; valid_cluster(clus) && guard < g_vol.clusters; ++guard) {
        for (uint32_t s = 0; s < g_vol.spc; ++s) {
            uint32_t lba = cluster_lba(clus) + s;
            if (!ata_read(lba, 1, buf)) return ST_IO_ERROR;
            for (uint32_t i = 0; i < 16; ++i) {
                uint8_t first = buf[i * 32];
                if (first == 0 || first == 0xE5) { out = { lba, i }; return ST_OK; }
            }
        }
        last = clus;
        clus = fat_next(clus);
    }
    uint32_t added = alloc_cluster(last);
    if (!added) return ST_DISK_FULL;
    if (!zero_cluster(added)) return ST_IO_ERROR;
    out = { cluster_lba(added), 0 };
    return ST_OK;
}

int write_chain(const uint8_t* data, size_t len, uint32_t& first) {
    first = 0;
    size_t clusBytes = g_vol.spc * 512;
    if ((len + clusBytes - 1) / clusBytes > g_vol.freeCount) return ST_DISK_FULL;
    uint32_t prev = 0;
    for (size_t off = 0; off < len;) {
        uint32_t c = alloc_cluster(prev);
        if (!c) { free_chain(first); return ST_DISK_FULL; }
        if (!first) first = c;
        prev = c;
        size_t n = len - off < clusBytes ? len - off : clusBytes;
        uint32_t whole = static_cast<uint32_t>(n / 512);
        bool ok = whole == 0 || ata_write(cluster_lba(c), whole, data + off);
        if (ok && n % 512) {
            uint8_t tail[512] = {};
            memcpy(tail, data + off + whole * 512, n % 512);
            ok = ata_write(cluster_lba(c) + whole, 1, tail);
        }
        if (!ok) { free_chain(first); return ST_IO_ERROR; }
        off += n;
    }
    return ST_OK;
}

void set_cluster(RawEntry& e, uint32_t c) {
    e.clusHi = static_cast<uint16_t>(c >> 16);
    e.clusLo = static_cast<uint16_t>(c);
}

int make_entry(const Lookup& r, uint8_t attr, uint32_t clus, size_t size) {
    RawEntry e{};
    if (!make_83(r.leaf, str_len(r.leaf), e.name, e.ntRes)) return ST_BAD_NAME;
    e.attr = attr;
    e.size = static_cast<uint32_t>(size);
    set_cluster(e, clus);
    stamp(e);
    e.crtDate = e.wrtDate;
    e.crtTime = e.wrtTime;
    Slot at;
    if (int st = free_slot(r.parent, at)) return st;
    return store_entry(at, e) ? ST_OK : ST_IO_ERROR;
}

void fill(const Found& f, DirEntry& out) {
    str_copy(out.name, f.name, sizeof(out.name));
    out.isDirectory = (f.raw.attr & ATTR_DIR) != 0;
    out.size = out.isDirectory ? 0 : f.raw.size;
}

bool mount_at(uint32_t start) {
    uint8_t sec[512];
    if (!ata_read(start, 1, sec)) return false;
    const auto& b = *reinterpret_cast<const BootSector*>(sec);
    if (b.signature != 0xAA55 || b.bytesPerSec != 512 || b.fatSz16 != 0 || b.fatSz32 == 0 || b.rootEntCnt != 0) return false;
    if (b.secPerClus == 0 || (b.secPerClus & (b.secPerClus - 1)) || b.numFATs == 0 || b.numFATs > 2 || b.rsvdSecCnt == 0) return false;

    uint32_t total = b.totSec32 ? b.totSec32 : b.totSec16;
    uint64_t overhead = b.rsvdSecCnt + static_cast<uint64_t>(b.numFATs) * b.fatSz32;
    if (overhead >= total || static_cast<uint64_t>(start) + total > ata_sector_count()) return false;

    Volume v{};
    v.start = start;
    v.spc = b.secPerClus;
    v.numFats = b.numFATs;
    v.fatSize = b.fatSz32;
    v.fatStart = start + b.rsvdSecCnt;
    v.dataStart = start + static_cast<uint32_t>(overhead);
    v.clusters = (total - static_cast<uint32_t>(overhead)) / v.spc;
    uint64_t fatEntries = static_cast<uint64_t>(v.fatSize) * 128;
    if (v.clusters + 2ULL > fatEntries) v.clusters = static_cast<uint32_t>(fatEntries - 2);
    v.root = b.rootClus;
    v.fsInfo = b.fsInfo && b.fsInfo < b.rsvdSecCnt ? start + b.fsInfo : 0;
    g_vol = v;
    if (!valid_cluster(v.root)) return false;

    // Count free clusters instead of trusting FSInfo, which may be stale.
    g_fatBufSector = 0xFFFFFFFF;
    g_fatBufDirty = false;
    constexpr uint32_t CHUNK = 64;
    auto* chunk = static_cast<uint32_t*>(kmalloc(CHUNK * 512));
    if (!chunk) return false;
    uint32_t end = v.clusters + 2;
    bool ok = true;
    for (uint32_t s = 0; s < v.fatSize && s * 128 < end && ok; s += CHUNK) {
        uint32_t n = v.fatSize - s < CHUNK ? v.fatSize - s : CHUNK;
        ok = ata_read(v.fatStart + s, n, chunk);
        for (uint32_t i = 0; i < n * 128 && ok; ++i) {
            uint32_t c = s * 128 + i;
            if (c < 2 || c >= end || (chunk[i] & CLUS_MASK)) continue;
            if (!g_vol.nextFree) g_vol.nextFree = c;
            ++g_vol.freeCount;
        }
    }
    kfree(chunk);
    return ok;
}

} // namespace

namespace BriansKernel {

Fat32State fat32_mount() {
    g_state = Fat32State::NoDisk;
    uint8_t sec[512];
    if (!ata_is_present() || !ata_read(0, 1, sec)) return g_state;
    if (mount_at(0)) return g_state = Fat32State::Mounted;

    bool blank = true;
    for (uint8_t b : sec) blank = blank && b == 0;
    if (blank) return g_state = Fat32State::Blank;

    if (sec[510] == 0x55 && sec[511] == 0xAA) {
        for (int i = 0; i < 4; ++i) {
            const uint8_t* p = sec + 446 + i * 16;
            uint32_t lba;
            memcpy(&lba, p + 8, 4);
            if ((p[4] == 0x0B || p[4] == 0x0C) && lba && mount_at(lba)) return g_state = Fat32State::Mounted;
        }
    }
    return g_state = Fat32State::Foreign;
}

Fat32State fat32_state() { return g_state; }
bool fat32_is_mounted() { return g_state == Fat32State::Mounted; }

void fat32_usage(uint64_t& total, uint64_t& free) {
    total = fat32_is_mounted() ? static_cast<uint64_t>(g_vol.clusters) * g_vol.spc * 512 : 0;
    free = fat32_is_mounted() ? static_cast<uint64_t>(g_vol.freeCount) * g_vol.spc * 512 : 0;
}

bool fat32_format() {
    uint32_t total = ata_sector_count();
    constexpr uint32_t RSVD = 32;
    if (total < 66600) return false; // FAT32 needs at least 65525 clusters (about 33 MiB)
    uint32_t spc = total < 532480 ? 1 : total < 16777216 ? 8 : total < 33554432 ? 16 : total < 67108864 ? 32 : 64;
    uint32_t fatSz = static_cast<uint32_t>((static_cast<uint64_t>(total - RSVD) + 2ULL * spc) / (128ULL * spc + 2) + 1);

    uint8_t s[512] = {};
    auto& b = *reinterpret_cast<BootSector*>(s);
    memcpy(b.jmp, "\xEB\x58\x90", 3);
    memcpy(b.oem, "BRIANOS ", 8);
    b.bytesPerSec = 512;
    b.secPerClus = static_cast<uint8_t>(spc);
    b.rsvdSecCnt = RSVD;
    b.numFATs = 2;
    b.media = 0xF8;
    b.secPerTrk = 63;
    b.numHeads = 255;
    b.totSec32 = total;
    b.fatSz32 = fatSz;
    b.rootClus = 2;
    b.fsInfo = 1;
    b.bkBootSec = 6;
    b.drvNum = 0x80;
    b.bootSig = 0x29;
    b.volID = 0x20261229 + static_cast<uint32_t>(rtc_now().second);
    memcpy(b.volLab, "BRIANSWIN11", 11);
    memcpy(b.filSysType, "FAT32   ", 8);
    b.signature = 0xAA55;

    uint8_t info[512] = {};
    *reinterpret_cast<uint32_t*>(info) = 0x41615252;
    *reinterpret_cast<uint32_t*>(info + 484) = 0x61417272;
    *reinterpret_cast<uint32_t*>(info + 488) = (total - RSVD - 2 * fatSz) / spc - 1;
    *reinterpret_cast<uint32_t*>(info + 492) = 3;
    *reinterpret_cast<uint32_t*>(info + 508) = 0xAA550000;

    constexpr uint32_t CHUNK = 128;
    auto* zero = static_cast<uint8_t*>(kmalloc(CHUNK * 512));
    if (!zero) return false;
    memset(zero, 0, CHUNK * 512);
    bool ok = true;
    uint32_t clearEnd = RSVD + 2 * fatSz + spc; // reserved area, both FATs, root directory
    for (uint32_t lba = 0; lba < clearEnd && ok; lba += CHUNK) {
        ok = ata_write(lba, clearEnd - lba < CHUNK ? clearEnd - lba : CHUNK, zero);
    }
    kfree(zero);

    uint8_t fat[512] = {};
    auto* f = reinterpret_cast<uint32_t*>(fat);
    f[0] = 0x0FFFFFF8;
    f[1] = 0x0FFFFFFF;
    f[2] = 0x0FFFFFFF;
    uint8_t label[512] = {};
    auto& vol = *reinterpret_cast<RawEntry*>(label);
    memcpy(vol.name, "BRIANSWIN11", 11);
    vol.attr = ATTR_VOLUME;
    stamp(vol);
    ok = ok && ata_write(RSVD, 1, fat) && ata_write(RSVD + fatSz, 1, fat) && ata_write(RSVD + 2 * fatSz, 1, label)
            && ata_write(1, 1, info) && ata_write(7, 1, info) && ata_write(6, 1, s) && ata_write(0, 1, s) && ata_flush();
    return ok && fat32_mount() == Fat32State::Mounted;
}

int fat32_stat(const char* path, DirEntry& out) {
    if (!fat32_is_mounted()) return ST_PATH_NOT_FOUND;
    static Lookup r;
    lookup(path, r);
    if (!r.found) return missing(r);
    fill(r.entry, out);
    return ST_OK;
}

int fat32_list(const char* dir, size_t index, DirEntry& out) {
    uint32_t clus;
    if (!fat32_is_mounted() || !resolve_dir(dir, clus)) return ST_PATH_NOT_FOUND;
    bool hit = walk_dir(clus, [&](Found& f) {
        if (index-- != 0) return false;
        fill(f, out);
        return true;
    });
    return hit ? ST_OK : ST_NO_MORE_FILES;
}

int fat32_read(const char* path, void* buf, size_t len) {
    if (!fat32_is_mounted()) return ST_PATH_NOT_FOUND;
    static Lookup r;
    lookup(path, r);
    if (!r.found) return missing(r);
    if (r.entry.raw.attr & ATTR_DIR) return ST_ACCESS_DENIED;
    if (len > r.entry.raw.size) len = r.entry.raw.size;
    auto* dst = static_cast<uint8_t*>(buf);
    uint32_t c = first_cluster(r.entry.raw);
    size_t clusBytes = g_vol.spc * 512;
    for (size_t off = 0; off < len; c = fat_next(c)) {
        if (!valid_cluster(c)) return ST_IO_ERROR; // chain shorter than the recorded size
        size_t n = len - off < clusBytes ? len - off : clusBytes;
        uint32_t whole = static_cast<uint32_t>(n / 512);
        if (whole && !ata_read(cluster_lba(c), whole, dst + off)) return ST_IO_ERROR;
        if (n % 512) {
            uint8_t tail[512];
            if (!ata_read(cluster_lba(c) + whole, 1, tail)) return ST_IO_ERROR;
            memcpy(dst + off + whole * 512, tail, n % 512);
        }
        off += n;
    }
    return ST_OK;
}

int fat32_write(const char* path, const void* data, size_t len) {
    if (!fat32_is_mounted()) return ST_PATH_NOT_FOUND;
    static Lookup r;
    lookup(path, r);
    if (r.found && (r.entry.raw.attr & (ATTR_DIR | ATTR_READONLY))) return ST_ACCESS_DENIED;
    if (!r.found && !r.parentOk) return ST_PATH_NOT_FOUND;
    char check[11];
    uint8_t nt;
    if (!r.found && !make_83(r.leaf, str_len(r.leaf), check, nt)) return ST_BAD_NAME;

    // New contents go to fresh clusters and the old ones are released only after
    // the directory entry points at the new chain, so a failure keeps the old file.
    uint32_t first;
    if (int st = write_chain(static_cast<const uint8_t*>(data), len, first)) { sync(); return st; }
    if (!fat_writeback()) return ST_IO_ERROR;
    int st = ST_OK;
    if (r.found) {
        uint32_t old = first_cluster(r.entry.raw);
        RawEntry e = r.entry.raw;
        set_cluster(e, first);
        e.size = static_cast<uint32_t>(len);
        e.attr |= ATTR_ARCHIVE;
        stamp(e);
        if (store_entry(r.entry.slot, e)) free_chain(old);
        else st = ST_IO_ERROR;
    } else {
        st = make_entry(r, ATTR_ARCHIVE, first, len);
    }
    if (st) free_chain(first);
    return sync() ? st : ST_IO_ERROR;
}

int fat32_mkdir(const char* path) {
    if (!fat32_is_mounted()) return ST_PATH_NOT_FOUND;
    static Lookup r;
    lookup(path, r);
    if (r.found) return ST_EXISTS;
    if (!r.parentOk) return ST_PATH_NOT_FOUND;
    char check[11];
    uint8_t nt;
    if (!make_83(r.leaf, str_len(r.leaf), check, nt)) return ST_BAD_NAME;
    uint32_t c = alloc_cluster(0);
    if (!c) return ST_DISK_FULL;
    if (!zero_cluster(c)) { free_chain(c); return ST_IO_ERROR; }

    RawEntry dot{};
    memset(dot.name, ' ', 11);
    dot.name[0] = '.';
    dot.attr = ATTR_DIR;
    set_cluster(dot, c);
    stamp(dot);
    RawEntry up = dot;
    up.name[1] = '.';
    set_cluster(up, r.parent == g_vol.root ? 0 : r.parent);
    bool ok = store_entry({ cluster_lba(c), 0 }, dot) && store_entry({ cluster_lba(c), 1 }, up);
    int st = ok ? make_entry(r, ATTR_DIR, c, 0) : static_cast<int>(ST_IO_ERROR);
    if (st) free_chain(c);
    return sync() ? st : ST_IO_ERROR;
}

int fat32_delete(const char* path) {
    if (!fat32_is_mounted()) return ST_PATH_NOT_FOUND;
    static Lookup r;
    lookup(path, r);
    if (!r.found) return missing(r);
    if (r.entry.raw.attr & ATTR_READONLY) return ST_ACCESS_DENIED;
    uint32_t first = first_cluster(r.entry.raw);
    if ((r.entry.raw.attr & ATTR_DIR) && walk_dir(first, [](Found&) { return true; })) return ST_DIR_NOT_EMPTY;

    RawEntry gone = r.entry.raw;
    gone.name[0] = static_cast<char>(0xE5);
    if (!store_entry(r.entry.slot, gone)) return ST_IO_ERROR;
    for (int i = 0; i < r.entry.lfnCount; ++i) {
        uint8_t buf[512];
        if (!ata_read(r.entry.lfn[i].lba, 1, buf)) break;
        buf[r.entry.lfn[i].index * 32] = 0xE5;
        if (!ata_write(r.entry.lfn[i].lba, 1, buf)) break;
    }
    free_chain(first);
    return sync() ? ST_OK : ST_IO_ERROR;
}

} // namespace BriansKernel
