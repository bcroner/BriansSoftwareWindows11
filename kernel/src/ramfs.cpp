// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "ramfs.hpp"
#include "pmm.hpp"

namespace {

BriansKernel::VfsNode* g_root = nullptr;
BriansKernel::VfsNode* g_cwd = nullptr;

void str_copy(char* dst, const char* src, size_t maxLen) {
    size_t i = 0;
    while (i + 1 < maxLen && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

size_t str_len(const char* s) {
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

bool str_eq_nocase(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + 32) : a[i];
        char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] + 32) : b[i];
        if (ca != cb) return false;
        ++i;
    }
    return a[i] == b[i];
}

void mem_copy(void* dst, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < len; ++i) d[i] = s[i];
}

} // namespace

namespace BriansKernel {

VfsNode* ramfs_cwd() {
    return g_cwd;
}

VfsNode* ramfs_find_child(VfsNode* dir, const char* name) {
    if (!dir || !dir->isDirectory || !name) return nullptr;
    VfsNode* curr = dir->firstChild;
    while (curr) {
        if (str_eq_nocase(curr->name, name)) return curr;
        curr = curr->nextSibling;
    }
    return nullptr;
}

VfsNode* ramfs_mkdir(VfsNode* parent, const char* name) {
    if (!parent || !parent->isDirectory || !name || name[0] == '\0') return nullptr;
    if (VfsNode* existing = ramfs_find_child(parent, name)) {
        return existing->isDirectory ? existing : nullptr;
    }

    auto* node = static_cast<VfsNode*>(kmalloc(sizeof(VfsNode)));
    if (!node) return nullptr;

    str_copy(node->name, name, sizeof(node->name));
    node->isDirectory = true;
    node->parent = parent;
    node->firstChild = nullptr;
    node->nextSibling = parent->firstChild;
    node->data = nullptr;
    node->size = 0;
    node->capacity = 0;
    parent->firstChild = node;
    return node;
}

VfsNode* ramfs_write_file(VfsNode* parent, const char* name, const void* data, size_t len) {
    if (!parent || !parent->isDirectory || !name || name[0] == '\0') return nullptr;

    VfsNode* node = ramfs_find_child(parent, name);
    if (node && node->isDirectory) return nullptr;

    if (!node) {
        node = static_cast<VfsNode*>(kmalloc(sizeof(VfsNode)));
        if (!node) return nullptr;
        str_copy(node->name, name, sizeof(node->name));
        node->isDirectory = false;
        node->parent = parent;
        node->firstChild = nullptr;
        node->nextSibling = parent->firstChild;
        node->data = nullptr;
        node->size = 0;
        node->capacity = 0;
        parent->firstChild = node;
    }

    if (len > 0) {
        if (node->data && node->capacity < len + 1) {
            kfree(node->data);
            node->data = nullptr;
        }
        if (!node->data) {
            size_t allocCap = len + 64;
            node->data = static_cast<uint8_t*>(kmalloc(allocCap));
            if (!node->data) return nullptr;
            node->capacity = allocCap;
        }
        mem_copy(node->data, data, len);
        node->data[len] = '\0';
    }
    node->size = len;
    return node;
}

bool ramfs_cd(const char* path) {
    if (!path || path[0] == '\0') return false;
    if (str_eq_nocase(path, "\\") || str_eq_nocase(path, "/") || str_eq_nocase(path, "C:\\")) {
        g_cwd = g_root;
        return true;
    }
    if (str_eq_nocase(path, "..")) {
        if (g_cwd && g_cwd->parent) g_cwd = g_cwd->parent;
        return true;
    }
    VfsNode* target = ramfs_find_child(g_cwd, path);
    if (target && target->isDirectory) {
        g_cwd = target;
        return true;
    }
    return false;
}

void ramfs_get_cwd_path(char* outBuf, size_t maxLen) {
    if (!outBuf || maxLen < 4) return;
    if (!g_cwd || g_cwd == g_root) {
        str_copy(outBuf, "C:\\", maxLen);
        return;
    }

    VfsNode* chain[16];
    int depth = 0;
    VfsNode* curr = g_cwd;
    while (curr && curr != g_root && depth < 16) {
        chain[depth++] = curr;
        curr = curr->parent;
    }

    size_t pos = 0;
    outBuf[pos++] = 'C';
    outBuf[pos++] = ':';
    outBuf[pos++] = '\\';

    for (int i = depth - 1; i >= 0; --i) {
        size_t segLen = str_len(chain[i]->name);
        if (pos + segLen + 2 >= maxLen) break;
        mem_copy(outBuf + pos, chain[i]->name, segLen);
        pos += segLen;
        if (i > 0) outBuf[pos++] = '\\';
    }
    outBuf[pos] = '\0';
}

void ramfs_init() {
    g_root = static_cast<VfsNode*>(kmalloc(sizeof(VfsNode)));
    if (!g_root) return;

    str_copy(g_root->name, "C:", sizeof(g_root->name));
    g_root->isDirectory = true;
    g_root->parent = nullptr;
    g_root->firstChild = nullptr;
    g_root->nextSibling = nullptr;
    g_root->data = nullptr;
    g_root->size = 0;
    g_root->capacity = 0;
    g_cwd = g_root;

    VfsNode* winDir = ramfs_mkdir(g_root, "Windows");
    ramfs_mkdir(winDir, "System32");
    VfsNode* usersDir = ramfs_mkdir(g_root, "Users");
    VfsNode* adminDir = ramfs_mkdir(usersDir, "Admin");
    ramfs_mkdir(adminDir, "Desktop");

    const char* readme =
        "Welcome to BriansSoftwareWindows11 Pro (x86_64 Bare-Metal Edition)!\n"
        "Licensed under GNU Affero General Public License v3.0 or later.\n"
        "Try running: 'dir', 'type README.txt', or 'run hello.exe'.\n";
    ramfs_write_file(g_root, "README.txt", readme, str_len(readme));
}

} // namespace BriansKernel
