#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Brian Croner / Brians Software

import os
import struct
import sys

RSVD_SECTORS = 32
FAT_SECTORS = 128
DATA_START_LBA = RSVD_SECTORS + FAT_SECTORS

def to_fat83(name: str) -> bytes:
    out = bytearray(b" " * 11)
    parts = name.upper().split(".", 1)
    base = parts[0][:8]
    ext = parts[1][:3] if len(parts) > 1 else ""
    out[0:len(base)] = base.encode("ascii")
    out[8:8 + len(ext)] = ext.encode("ascii")
    return bytes(out)

def ensure_fat32(disk_path: str):
    if not os.path.exists(disk_path):
        with open(disk_path, "wb") as f:
            f.write(b"\x00" * (16 * 1024 * 1024))

    with open(disk_path, "r+b") as f:
        sec0 = bytearray(f.read(512))
        if sec0[510:512] == b"\x55\xaa" and sec0[82:87] == b"FAT32":
            return

        sec0 = bytearray(512)
        sec0[0:3] = b"\xeb\x58\x90"
        sec0[3:11] = b"BRIANOS "
        struct.pack_into("<H", sec0, 11, 512)          # bytesPerSec
        sec0[13] = 1                                   # secPerClus
        struct.pack_into("<H", sec0, 14, RSVD_SECTORS) # rsvdSecCnt
        sec0[16] = 1                                   # numFATs
        sec0[21] = 0xF8                                # media
        struct.pack_into("<I", sec0, 32, 32768)        # totSec32
        struct.pack_into("<I", sec0, 36, FAT_SECTORS)  # fatSz32
        struct.pack_into("<I", sec0, 44, 2)            # rootClus
        struct.pack_into("<H", sec0, 48, 1)            # fsInfo
        struct.pack_into("<H", sec0, 50, 6)            # bkBootSec
        sec0[64] = 0x80
        sec0[66] = 0x29
        struct.pack_into("<I", sec0, 67, 0x20261229)
        sec0[71:82] = b"BRIANSWIN11"
        sec0[82:90] = b"FAT32   "
        sec0[510:512] = b"\x55\xaa"

        f.seek(0)
        f.write(sec0)

        fat = bytearray(512)
        struct.pack_into("<III", fat, 0, 0x0FFFFFF8, 0x0FFFFFFF, 0x0FFFFFFF)
        f.seek(RSVD_SECTORS * 512)
        f.write(fat)

        f.seek(DATA_START_LBA * 512)
        f.write(b"\x00" * 512)

def inject_file(disk_path: str, host_file: str, fat_name: str):
    ensure_fat32(disk_path)
    with open(host_file, "rb") as hf:
        data = hf.read()

    if len(data) == 0 or len(data) > 32768:
        raise ValueError(f"File size {len(data)} out of range (1..32768)")

    target83 = to_fat83(fat_name)
    with open(disk_path, "r+b") as f:
        f.seek(RSVD_SECTORS * 512)
        fat = bytearray(f.read(512))
        f.seek(DATA_START_LBA * 512)
        root = bytearray(f.read(512))

        slot = -1
        for i in range(16):
            off = i * 32
            first = root[off]
            if first != 0x00 and first != 0xE5 and root[off:off + 11] == target83:
                slot = i
                # Free existing cluster chain before rewriting
                hi = struct.unpack_from("<H", root, off + 20)[0]
                lo = struct.unpack_from("<H", root, off + 26)[0]
                old_c = (hi << 16) | lo
                while 3 <= old_c < 128:
                    nxt = struct.unpack_from("<I", fat, old_c * 4)[0] & 0x0FFFFFFF
                    struct.pack_into("<I", fat, old_c * 4, 0)
                    old_c = nxt
                break
            if slot < 0 and (first == 0x00 or first == 0xE5):
                slot = i

        if slot < 0:
            raise RuntimeError("Root directory full")

        needed = (len(data) + 511) // 512
        first_clus = 0
        prev_clus = 0
        allocated = 0

        for c in range(3, 128):
            if allocated >= needed:
                break
            val = struct.unpack_from("<I", fat, c * 4)[0]
            if val == 0:
                if first_clus == 0:
                    first_clus = c
                if prev_clus != 0:
                    struct.pack_into("<I", fat, prev_clus * 4, c)
                struct.pack_into("<I", fat, c * 4, 0x0FFFFFFF)
                prev_clus = c

                chunk = bytearray(512)
                slice_data = data[allocated * 512 : (allocated + 1) * 512]
                chunk[:len(slice_data)] = slice_data
                f.seek((DATA_START_LBA + (c - 2)) * 512)
                f.write(chunk)
                allocated += 1

        if allocated < needed:
            raise RuntimeError("Not enough free FAT32 clusters")

        off = slot * 32
        root[off:off + 11] = target83
        root[off + 11] = 0x20
        struct.pack_into("<H", root, off + 20, (first_clus >> 16) & 0xFFFF)
        struct.pack_into("<H", root, off + 26, first_clus & 0xFFFF)
        struct.pack_into("<I", root, off + 28, len(data))

        f.seek(RSVD_SECTORS * 512)
        f.write(fat)
        f.seek(DATA_START_LBA * 512)
        f.write(root)

if __name__ == "__main__":
    inject_file(sys.argv[1], sys.argv[2], sys.argv[3])
    print(f"[FAT32] Injected {sys.argv[2]} -> {sys.argv[1]} ({sys.argv[3]})")
