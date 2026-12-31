// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include "vfs.hpp"

namespace BriansKernel {

// Paths are relative to C:\ ("Users\Admin", "" for the root).
void ramfs_init();
int  ramfs_stat(const char* path, DirEntry& out);
int  ramfs_list(const char* dir, size_t index, DirEntry& out);
int  ramfs_mkdir(const char* path);
int  ramfs_delete(const char* path);
int  ramfs_read(const char* path, void* buf, size_t len);
int  ramfs_write(const char* path, const void* data, size_t len);
// Adds a read-only file whose bytes stay where they are (GRUB modules).
int  ramfs_add_static(const char* path, const void* data, size_t len);

} // namespace BriansKernel
