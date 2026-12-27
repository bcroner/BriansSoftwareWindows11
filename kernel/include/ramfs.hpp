// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace BriansKernel {

struct VfsNode {
    char name[64];
    bool isDirectory;
    VfsNode* parent;
    VfsNode* firstChild;
    VfsNode* nextSibling;
    uint8_t* data;
    size_t size;
    size_t capacity;
};

void ramfs_init();
VfsNode* ramfs_cwd();
void ramfs_get_cwd_path(char* outBuf, size_t maxLen);
VfsNode* ramfs_find_child(VfsNode* dir, const char* name);
VfsNode* ramfs_mkdir(VfsNode* parent, const char* name);
VfsNode* ramfs_write_file(VfsNode* parent, const char* name, const void* data, size_t len);
bool ramfs_cd(const char* path);

} // namespace BriansKernel
