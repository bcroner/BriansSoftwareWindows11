// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "brians_abi.hpp"
#include <stddef.h>
#include <stdint.h>

namespace BriansKernel {

// Drive C: is the RAM disk, drive D: is the FAT32 volume on the ATA disk.
// Every function takes a normalized absolute path ("C:\Users\Admin") and
// returns a BriansAbi::Status.
constexpr size_t VFS_MAX_PATH = 260;
constexpr size_t VFS_MAX_FILE = 64 * 1024 * 1024;

using BriansAbi::DirEntry;

struct OpenFile {
    char     path[VFS_MAX_PATH];
    uint8_t* data;
    size_t   size, capacity, pos;
    bool     canRead, canWrite, append, dirty;
};

int vfs_normalize(const char* cwd, const char* input, char out[VFS_MAX_PATH]);

int vfs_stat(const char* path, DirEntry& out);
int vfs_list(const char* dir, size_t index, DirEntry& out); // ST_NO_MORE_FILES at the end
int vfs_mkdir(const char* path);
int vfs_delete(const char* path); // files and empty directories
int vfs_read_file(const char* path, uint8_t*& data, size_t& size); // caller kfree()s data
int vfs_write_file(const char* path, const void* data, size_t size);

// Open files are buffered in memory and written back on close.
int  vfs_open(const char* path, uint32_t openFlags, OpenFile*& out);
int  vfs_close(OpenFile* f);
long vfs_read(OpenFile* f, void* buf, size_t len);
long vfs_write(OpenFile* f, const void* buf, size_t len);
int  vfs_truncate(OpenFile* f);

// Changes whenever any file or folder does, so views know when to refresh.
uint32_t vfs_generation();

const char* vfs_status_text(int status);

} // namespace BriansKernel
