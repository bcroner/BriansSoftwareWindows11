#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Brian Croner / Brians Software
"""Create a FAT32 disk image, or put files into one, without any host tools.

    fat32_image.py create IMAGE [SIZE_MIB]       # refuses to overwrite
    fat32_image.py put IMAGE FILE[=NAME.EXT] ... # adds or replaces, 8.3 names
"""
import os
import re
import struct
import sys
import time

END = 0x0FFFFFFF


def create(path, mib):
    total = mib * 2048
    rsvd, spc = 32, 1
    if total < 66600:
        raise SystemExit("FAT32 needs at least 33 MiB")
    while (total // spc) > 520000:
        spc *= 2
    fatsz = (total - rsvd + 2 * spc) // (128 * spc + 2) + 1
    boot = bytearray(512)
    struct.pack_into("<3s8sHBHBHHBHHHII", boot, 0, b"\xeb\x58\x90", b"BRIANOS ", 512, spc, rsvd, 2, 0, 0, 0xF8, 0, 63, 255, 0, total)
    struct.pack_into("<IHHIHH", boot, 36, fatsz, 0, 0, 2, 1, 6)
    struct.pack_into("<BBBI11s8s", boot, 64, 0x80, 0, 0x29, int(time.time()) & 0xFFFFFFFF, b"BRIANSWIN11", b"FAT32   ")
    boot[510:512] = b"\x55\xaa"
    info = bytearray(512)
    struct.pack_into("<I", info, 0, 0x41615252)
    struct.pack_into("<III", info, 484, 0x61417272, (total - rsvd - 2 * fatsz) // spc - 1, 3)
    struct.pack_into("<I", info, 508, 0xAA550000)
    fat = struct.pack("<III", 0x0FFFFFF8, END, END)
    with open(path, "xb") as f:
        f.truncate(total * 512)
        for lba, data in ((0, boot), (1, info), (6, boot), (7, info), (rsvd, fat), (rsvd + fatsz, fat),
                          (rsvd + 2 * fatsz, b"BRIANSWIN11\x08")):
            f.seek(lba * 512)
            f.write(data)


class Volume:
    def __init__(self, f):
        self.f = f
        b = self.read(0, 1)
        if b[510:512] != b"\x55\xaa" or b[82:87] != b"FAT32":
            raise SystemExit("not a FAT32 image")
        self.spc, rsvd, self.nfat = b[13], struct.unpack_from("<H", b, 14)[0], b[16]
        total, self.fatsz = struct.unpack_from("<II", b, 32)
        self.root = struct.unpack_from("<I", b, 44)[0]
        self.info = struct.unpack_from("<H", b, 48)[0]
        self.fat0 = rsvd
        self.data = rsvd + self.nfat * self.fatsz
        self.count = min((total - self.data) // self.spc, self.fatsz * 128 - 2)
        self.fat = list(struct.unpack("<%dI" % (self.fatsz * 128), self.read(rsvd, self.fatsz)))

    def read(self, lba, n):
        self.f.seek(lba * 512)
        return bytearray(self.f.read(n * 512))

    def write(self, lba, data):
        self.f.seek(lba * 512)
        self.f.write(data)

    def lba(self, c):
        return self.data + (c - 2) * self.spc

    def chain(self, c):
        out = []
        while 2 <= c < self.count + 2 and len(out) < self.count:
            out.append(c)
            c = self.fat[c] & END
        return out

    def alloc(self, n):
        free = [c for c in range(2, self.count + 2) if not self.fat[c] & END][:n]
        if len(free) < n:
            raise SystemExit("the disk image is full")
        for a, b in zip(free, free[1:] + [END]):
            self.fat[a] = b
        return free

    def put(self, name, data):
        m = re.fullmatch(r"([A-Z0-9_\-!#$%&'()@^`{}~]{1,8})(?:\.([A-Z0-9_\-!#$%&'()@^`{}~]{1,3}))?", name.upper())
        if not m:
            raise SystemExit("%s is not an 8.3 name" % name)
        short = m[1].ljust(8).encode() + (m[2] or "").ljust(3).encode()
        slot = old = None
        dirs = self.chain(self.root)
        for c in dirs:
            block = self.read(self.lba(c), self.spc)
            for o in range(0, len(block), 32):
                if block[o:o + 11] == short and block[o + 11] != 0x0F:
                    slot = (c, o)
                    old = struct.unpack_from("<H", block, o + 20)[0] << 16 | struct.unpack_from("<H", block, o + 26)[0]
                    break
                if slot is None and block[o] in (0, 0xE5):
                    slot = (c, o)
            if old is not None:
                break
        for c in self.chain(old or 0):
            self.fat[c] = 0
        if slot is None:
            c = self.alloc(1)[0]
            self.fat[dirs[-1]] = c
            self.write(self.lba(c), bytes(self.spc * 512))
            slot = (c, 0)
        size = self.spc * 512
        clusters = self.alloc((len(data) + size - 1) // size)
        for i, c in enumerate(clusters):
            self.write(self.lba(c), data[i * size:(i + 1) * size].ljust(size, b"\0"))
        t = time.localtime()
        d, h = (t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday, t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2
        first = clusters[0] if clusters else 0
        entry = struct.pack("<11sBBBHHHHHHHI", short, 0x20, 0, 0, h, d, d, first >> 16, h, d, first & 0xFFFF, len(data))
        block = self.read(self.lba(slot[0]), self.spc)
        block[slot[1]:slot[1] + 32] = entry
        self.write(self.lba(slot[0]), block)

    def close(self):
        raw = struct.pack("<%dI" % len(self.fat), *self.fat)
        for i in range(self.nfat):
            self.write(self.fat0 + i * self.fatsz, raw)
        info = self.read(self.info, 1)
        if info[:4] == b"RRaA":
            free = [c for c in range(2, self.count + 2) if not self.fat[c] & END]
            struct.pack_into("<II", info, 488, len(free), free[0] if free else 2)
            self.write(self.info, info)


def main(argv):
    if len(argv) >= 3 and argv[1] == "create":
        create(argv[2], int(argv[3]) if len(argv) > 3 else 64)
    elif len(argv) >= 4 and argv[1] == "put":
        with open(argv[2], "r+b") as f:
            vol = Volume(f)
            for item in argv[3:]:
                src, _, name = item.partition("=")
                with open(src, "rb") as s:
                    vol.put(name or os.path.basename(src), s.read())
            vol.close()
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
