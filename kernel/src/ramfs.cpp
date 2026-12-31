// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "ramfs.hpp"
#include "kutil.hpp"
#include "pmm.hpp"

using namespace BriansAbi;

namespace {

using namespace BriansKernel;

struct Node {
    char     name[128];
    bool     isDirectory;
    bool     isStatic; // data belongs to the boot image: never freed or changed
    Node*    parent;
    Node*    firstChild;
    Node*    next;
    uint8_t* data;
    size_t   size;
};

Node g_root{};

Node* child_named(Node* dir, const char* name, size_t len) {
    for (Node* c = dir->firstChild; c; c = c->next) {
        if (str_len(c->name) != len) continue;
        size_t i = 0;
        while (i < len && to_lower(c->name[i]) == to_lower(name[i])) ++i;
        if (i == len) return c;
    }
    return nullptr;
}

// Finds a node. When only the last component is missing, returns null with
// `parent` and `leaf` set so the caller can create it.
Node* walk(const char* path, Node*& parent, const char*& leaf) {
    Node* n = &g_root;
    parent = nullptr;
    leaf = nullptr;
    while (*path) {
        size_t len = 0;
        while (path[len] && path[len] != '\\') ++len;
        if (!n->isDirectory) return nullptr;
        Node* c = child_named(n, path, len);
        if (!c) {
            if (!path[len]) { parent = n; leaf = path; }
            return nullptr;
        }
        n = c;
        path += len;
        if (*path) ++path;
    }
    return n;
}

int missing(Node* parent) { return parent ? ST_NOT_FOUND : ST_PATH_NOT_FOUND; }

Node* add(Node* parent, const char* name, bool dir) {
    auto* n = static_cast<Node*>(kmalloc(sizeof(Node)));
    if (!n) return nullptr;
    memset(n, 0, sizeof(*n));
    str_copy(n->name, name, sizeof(n->name));
    n->isDirectory = dir;
    n->parent = parent;
    // Alphabetical, directories first, as `dir` and Explorer show them.
    Node** at = &parent->firstChild;
    while (*at) {
        Node* c = *at;
        if (c->isDirectory != dir) { if (dir) break; at = &c->next; continue; }
        size_t i = 0;
        while (name[i] && to_lower(name[i]) == to_lower(c->name[i])) ++i;
        if (to_lower(name[i]) < to_lower(c->name[i])) break;
        at = &c->next;
    }
    n->next = *at;
    *at = n;
    return n;
}

void fill(const Node* n, DirEntry& e) {
    str_copy(e.name, n->name, sizeof(e.name));
    e.size = n->size;
    e.isDirectory = n->isDirectory;
}

} // namespace

namespace BriansKernel {

int ramfs_stat(const char* path, DirEntry& out) {
    Node* parent; const char* leaf;
    Node* n = walk(path, parent, leaf);
    if (!n) return missing(parent);
    fill(n, out);
    return ST_OK;
}

int ramfs_list(const char* dir, size_t index, DirEntry& out) {
    Node* parent; const char* leaf;
    Node* n = walk(dir, parent, leaf);
    if (!n || !n->isDirectory) return ST_PATH_NOT_FOUND;
    Node* c = n->firstChild;
    while (c && index--) c = c->next;
    if (!c) return ST_NO_MORE_FILES;
    fill(c, out);
    return ST_OK;
}

int ramfs_mkdir(const char* path) {
    Node* parent; const char* leaf;
    if (walk(path, parent, leaf)) return ST_EXISTS;
    if (!parent) return ST_PATH_NOT_FOUND;
    if (str_len(leaf) >= sizeof(Node::name)) return ST_BAD_NAME;
    return add(parent, leaf, true) ? ST_OK : ST_NO_MEMORY;
}

int ramfs_delete(const char* path) {
    Node* parent; const char* leaf;
    Node* n = walk(path, parent, leaf);
    if (!n) return missing(parent);
    if (n->isStatic || !n->parent) return ST_ACCESS_DENIED;
    if (n->firstChild) return ST_DIR_NOT_EMPTY;
    Node** at = &n->parent->firstChild;
    while (*at != n) at = &(*at)->next;
    *at = n->next;
    kfree(n->data);
    kfree(n);
    return ST_OK;
}

int ramfs_read(const char* path, void* buf, size_t len) {
    Node* parent; const char* leaf;
    Node* n = walk(path, parent, leaf);
    if (!n) return missing(parent);
    if (n->isDirectory) return ST_ACCESS_DENIED;
    memcpy(buf, n->data, len < n->size ? len : n->size);
    return ST_OK;
}

int ramfs_write(const char* path, const void* data, size_t len) {
    Node* parent; const char* leaf;
    Node* n = walk(path, parent, leaf);
    if (n && (n->isDirectory || n->isStatic)) return ST_ACCESS_DENIED;
    if (!n && !parent) return ST_PATH_NOT_FOUND;
    if (!n && str_len(leaf) >= sizeof(Node::name)) return ST_BAD_NAME;
    uint8_t* copy = nullptr;
    if (len) {
        copy = static_cast<uint8_t*>(kmalloc(len));
        if (!copy) return ST_NO_MEMORY;
        memcpy(copy, data, len);
    }
    if (!n) n = add(parent, leaf, false);
    if (!n) {
        kfree(copy);
        return ST_NO_MEMORY;
    }
    kfree(n->data);
    n->data = copy;
    n->size = len;
    return ST_OK;
}

int ramfs_add_static(const char* path, const void* data, size_t len) {
    Node* parent; const char* leaf;
    if (walk(path, parent, leaf)) return ST_EXISTS;
    if (!parent) return ST_PATH_NOT_FOUND;
    Node* n = add(parent, leaf, false);
    if (!n) return ST_NO_MEMORY;
    n->isStatic = true;
    n->data = const_cast<uint8_t*>(static_cast<const uint8_t*>(data));
    n->size = len;
    return ST_OK;
}

void ramfs_init() {
    g_root.isDirectory = true;
    static constexpr const char* FOLDERS[] = { "Windows", "Windows\\System32", "Programs", "Users", "Users\\Admin",
                           "Users\\Admin\\Desktop", "Users\\Admin\\Documents" };
    for (const char* d : FOLDERS) {
        ramfs_mkdir(d);
    }
    const char* readme =
        "Welcome to BriansSoftwareWindows11 Pro (x86_64 Bare-Metal Edition)!\n"
        "Licensed under GNU Affero General Public License v3.0 or later.\n"
        "\n"
        "Drive C: is a RAM disk and is empty again after a restart.\n"
        "Drive D: is the FAT32 disk. Save there to keep your files.\n"
        "\n"
        "Try: hello   notepad D:\\NOTES.TXT   calc   dir D:\\   help\n";
    ramfs_write("README.txt", readme, str_len(readme));
}

} // namespace BriansKernel
