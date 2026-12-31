// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "vfs.hpp"
#include "fat32.hpp"
#include "kutil.hpp"
#include "pmm.hpp"
#include "ramfs.hpp"

using namespace BriansAbi;

namespace BriansKernel {

namespace {
uint32_t g_generation = 1;
bool on_ram(const char* p)  { return p[0] == 'C'; }
bool on_disk(const char* p) { return p[0] == 'D'; }
const char* tail(const char* p) { return p + 3; } // skips "X:\"
bool is_root(const char* p) { return p[3] == '\0'; }
}

int vfs_normalize(const char* cwd, const char* in, char out[VFS_MAX_PATH]) {
    if (!in || !*in) return ST_BAD_PARAM;
    if (in[0] == '\\' && in[1] == '\\' && in[2] == '?' && in[3] == '\\') in += 4;

    char drive = cwd && cwd[0] ? cwd[0] : 'C';
    bool absolute = false;
    if (in[1] == ':') {
        char d = to_upper(in[0]);
        if (d < 'A' || d > 'Z') return ST_BAD_NAME;
        absolute = d != drive; // "D:x" from another drive means D:\x
        drive = d;
        in += 2;
    }
    if (*in == '\\' || *in == '/') absolute = true;

    size_t n = 0;
    out[n++] = drive; out[n++] = ':'; out[n++] = '\\'; out[n] = '\0';
    if (!absolute && cwd && cwd[0]) {
        str_copy(out, cwd, VFS_MAX_PATH);
        n = str_len(out);
    }
    while (*in) {
        while (*in == '\\' || *in == '/') ++in;
        size_t len = 0;
        while (in[len] && in[len] != '\\' && in[len] != '/') {
            char c = in[len];
            if (c < ' ' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return ST_BAD_NAME;
            ++len;
        }
        if (len == 0) break;
        if (len == 1 && in[0] == '.') {
            // stays here
        } else if (len == 2 && in[0] == '.' && in[1] == '.') {
            while (n > 3 && out[n - 1] != '\\') --n;
            if (n > 3) --n;
        } else {
            if (n + len + 2 > VFS_MAX_PATH) return ST_BAD_NAME;
            if (n > 3) out[n++] = '\\';
            for (size_t i = 0; i < len; ++i) out[n++] = in[i];
        }
        out[n] = '\0';
        in += len;
    }
    return ST_OK;
}

int vfs_stat(const char* p, DirEntry& e) {
    memset(&e, 0, sizeof(e));
    if (is_root(p)) {
        if (!on_ram(p) && !(on_disk(p) && fat32_is_mounted())) return ST_PATH_NOT_FOUND;
        str_copy(e.name, p, sizeof(e.name));
        e.isDirectory = 1;
        return ST_OK;
    }
    if (on_ram(p))  return ramfs_stat(tail(p), e);
    if (on_disk(p)) return fat32_stat(tail(p), e);
    return ST_PATH_NOT_FOUND;
}

int vfs_list(const char* d, size_t index, DirEntry& e) {
    memset(&e, 0, sizeof(e));
    if (on_ram(d))  return ramfs_list(tail(d), index, e);
    if (on_disk(d)) return fat32_list(tail(d), index, e);
    return ST_PATH_NOT_FOUND;
}

int vfs_mkdir(const char* p) {
    ++g_generation;
    if (is_root(p)) return ST_EXISTS;
    if (on_ram(p))  return ramfs_mkdir(tail(p));
    if (on_disk(p)) return fat32_mkdir(tail(p));
    return ST_PATH_NOT_FOUND;
}

int vfs_delete(const char* p) {
    ++g_generation;
    if (is_root(p)) return ST_ACCESS_DENIED;
    if (on_ram(p))  return ramfs_delete(tail(p));
    if (on_disk(p)) return fat32_delete(tail(p));
    return ST_PATH_NOT_FOUND;
}

int vfs_read_file(const char* p, uint8_t*& data, size_t& size) {
    data = nullptr;
    size = 0;
    DirEntry e;
    if (int st = vfs_stat(p, e)) return st;
    if (e.isDirectory) return ST_ACCESS_DENIED;
    if (e.size > VFS_MAX_FILE) return ST_NO_MEMORY;
    auto* buf = static_cast<uint8_t*>(kmalloc(e.size + 1));
    if (!buf) return ST_NO_MEMORY;
    int st = on_ram(p) ? ramfs_read(tail(p), buf, e.size) : fat32_read(tail(p), buf, e.size);
    if (st) {
        kfree(buf);
        return st;
    }
    buf[e.size] = 0; // text callers may treat it as a string
    data = buf;
    size = e.size;
    return ST_OK;
}

int vfs_write_file(const char* p, const void* data, size_t size) {
    ++g_generation;
    if (is_root(p)) return ST_ACCESS_DENIED;
    if (size > VFS_MAX_FILE) return ST_NO_MEMORY;
    if (on_ram(p))  return ramfs_write(tail(p), data, size);
    if (on_disk(p)) return fat32_write(tail(p), data, size);
    return ST_PATH_NOT_FOUND;
}

int vfs_open(const char* path, uint32_t flags, OpenFile*& out) {
    out = nullptr;
    DirEntry e;
    int st = vfs_stat(path, e);
    if (st == ST_OK && e.isDirectory) return ST_ACCESS_DENIED;
    if (st == ST_OK && (flags & OPEN_EXCLUSIVE)) return ST_EXISTS;
    bool exists = st == ST_OK;
    if (!exists && !(st == ST_NOT_FOUND && (flags & OPEN_CREATE))) return st;

    auto* f = static_cast<OpenFile*>(kmalloc(sizeof(OpenFile)));
    if (!f) return ST_NO_MEMORY;
    memset(f, 0, sizeof(*f));
    str_copy(f->path, path, sizeof(f->path));
    f->canRead = flags & OPEN_READ;
    f->canWrite = flags & OPEN_WRITE;
    f->append = flags & OPEN_APPEND;
    if (exists && !(flags & OPEN_TRUNCATE)) {
        st = vfs_read_file(path, f->data, f->size);
        f->capacity = f->size;
    } else {
        st = vfs_write_file(path, "", 0); // create or empty it now, so errors surface here
    }
    if (st) {
        kfree(f->data);
        kfree(f);
        return st;
    }
    out = f;
    return ST_OK;
}

int vfs_close(OpenFile* f) {
    if (!f) return ST_BAD_HANDLE;
    int st = f->dirty ? vfs_write_file(f->path, f->data, f->size) : ST_OK;
    kfree(f->data);
    kfree(f);
    return st;
}

long vfs_read(OpenFile* f, void* buf, size_t len) {
    if (!f->canRead) return -ST_ACCESS_DENIED;
    if (f->pos >= f->size) return 0;
    if (len > f->size - f->pos) len = f->size - f->pos;
    memcpy(buf, f->data + f->pos, len);
    f->pos += len;
    return static_cast<long>(len);
}

long vfs_write(OpenFile* f, const void* buf, size_t len) {
    if (!f->canWrite) return -ST_ACCESS_DENIED;
    if (f->append) f->pos = f->size;
    if (len > VFS_MAX_FILE || f->pos > VFS_MAX_FILE - len) return -ST_DISK_FULL;
    size_t end = f->pos + len;
    if (end > f->capacity) {
        size_t cap = end + end / 2 + 256;
        auto* grown = static_cast<uint8_t*>(kmalloc(cap));
        if (!grown) return -ST_NO_MEMORY;
        memcpy(grown, f->data, f->size);
        kfree(f->data);
        f->data = grown;
        f->capacity = cap;
    }
    if (f->pos > f->size) memset(f->data + f->size, 0, f->pos - f->size);
    memcpy(f->data + f->pos, buf, len);
    f->pos = end;
    if (end > f->size) f->size = end;
    f->dirty = true;
    return static_cast<long>(len);
}

int vfs_truncate(OpenFile* f) {
    if (!f->canWrite) return ST_ACCESS_DENIED;
    if (f->pos < f->size) {
        f->size = f->pos;
        f->dirty = true;
    } else if (f->pos > f->size) {
        long r = vfs_write(f, "", 0);
        if (r < 0) return static_cast<int>(-r);
        f->size = f->pos;
    }
    return ST_OK;
}

uint32_t vfs_generation() { return g_generation; }

const char* vfs_status_text(int st) {
    switch (st) {
        case ST_OK:             return "OK";
        case ST_NOT_FOUND:      return "File not found.";
        case ST_PATH_NOT_FOUND: return "The system cannot find the path or drive.";
        case ST_ACCESS_DENIED:  return "Access is denied.";
        case ST_NO_MEMORY:      return "Not enough memory.";
        case ST_IO_ERROR:       return "Disk read or write error.";
        case ST_EXISTS:         return "It already exists.";
        case ST_DISK_FULL:      return "There is not enough space on the disk.";
        case ST_BAD_NAME:       return "The name is not valid here (drive D: needs 8.3 names).";
        case ST_DIR_NOT_EMPTY:  return "The directory is not empty.";
        default:                return "The operation failed.";
    }
}

} // namespace BriansKernel
