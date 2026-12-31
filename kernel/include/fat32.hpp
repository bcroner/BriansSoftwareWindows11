// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "vfs.hpp"

namespace BriansKernel {

enum class Fat32State { NoDisk, Mounted, Blank, Foreign };

// Mounts the FAT32 volume on the primary ATA disk (whole disk or an MBR
// partition). Nothing is ever formatted automatically: only `format D: /yes`
// writes a new file system.
Fat32State fat32_mount();
Fat32State fat32_state();
bool       fat32_format();
bool       fat32_is_mounted();
void       fat32_usage(uint64_t& totalBytes, uint64_t& freeBytes);

// Paths are relative to D:\. Long names are read; new names must fit 8.3.
int fat32_stat(const char* path, DirEntry& out);
int fat32_list(const char* dir, size_t index, DirEntry& out);
int fat32_mkdir(const char* path);
int fat32_delete(const char* path);
int fat32_read(const char* path, void* buf, size_t len);
int fat32_write(const char* path, const void* data, size_t len);

} // namespace BriansKernel
