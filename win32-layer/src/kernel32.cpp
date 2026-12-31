// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brians_win32.h"
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>

namespace {
thread_local DWORD g_lastError = ERROR_SUCCESS;

// A HANDLE is a file descriptor plus a tag, so 0 and -1 are never valid handles
// and using one after CloseHandle fails cleanly instead of touching freed memory.
constexpr intptr_t HANDLE_TAG = 0x10000;
HANDLE to_handle(int fd) { return reinterpret_cast<HANDLE>(HANDLE_TAG + fd); }
int to_fd(HANDLE h) {
    intptr_t v = reinterpret_cast<intptr_t>(h) - HANDLE_TAG;
    return v >= 0 && v < HANDLE_TAG ? static_cast<int>(v) : -1;
}

BOOL fail(DWORD code) {
    g_lastError = code;
    return FALSE;
}

BOOL fail_errno() {
    switch (errno) {
        case ENOENT: case ENOTDIR: return fail(ERROR_FILE_NOT_FOUND);
        case EACCES: case EPERM: case EISDIR: case EROFS: return fail(ERROR_ACCESS_DENIED);
        case EBADF:  return fail(ERROR_INVALID_HANDLE);
        case ENOMEM: return fail(ERROR_NOT_ENOUGH_MEMORY);
        case EEXIST: return fail(ERROR_FILE_EXISTS);
        default:     return fail(ERROR_INVALID_PARAMETER);
    }
}

// VirtualFree(MEM_RELEASE) is not told the size, so reservations are recorded.
std::mutex g_vmLock;
std::map<void*, size_t> g_reservations;

int to_prot(DWORD protect) {
    switch (protect) {
        case PAGE_NOACCESS:          return PROT_NONE;
        case PAGE_READONLY:          return PROT_READ;
        case PAGE_EXECUTE_READ:      return PROT_READ | PROT_EXEC;
        case PAGE_EXECUTE_READWRITE: return PROT_READ | PROT_WRITE | PROT_EXEC;
        default:                     return PROT_READ | PROT_WRITE;
    }
}

size_t round_to_pages(size_t n) {
    size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    return (n + page - 1) / page * page;
}
} // namespace

extern "C" {

DWORD Brians_GetLastError(void) {
    return g_lastError;
}

void Brians_SetLastError(DWORD dwErrCode) {
    g_lastError = dwErrCode;
}

ULONGLONG Brians_GetTickCount64(void) {
    using namespace std::chrono;
    auto now = steady_clock::now().time_since_epoch();
    return static_cast<ULONGLONG>(duration_cast<milliseconds>(now).count());
}

void Brians_Sleep(DWORD dwMilliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(dwMilliseconds));
}

void Brians_GetSystemInfo(LPSYSTEM_INFO lpSystemInfo) {
    if (!lpSystemInfo) return;
    std::memset(lpSystemInfo, 0, sizeof(SYSTEM_INFO));
    long pageSize = sysconf(_SC_PAGESIZE);
    long cpuCount = sysconf(_SC_NPROCESSORS_ONLN);
    lpSystemInfo->dwPageSize = pageSize > 0 ? static_cast<DWORD>(pageSize) : 4096;
    lpSystemInfo->dwNumberOfProcessors = cpuCount > 0 ? static_cast<DWORD>(cpuCount) : 1;
    lpSystemInfo->dwAllocationGranularity = 65536;
}

LPVOID Brians_VirtualAlloc(LPVOID lpAddress, size_t dwSize, DWORD flAllocationType, DWORD flProtect) {
    if (dwSize == 0 || !(flAllocationType & (MEM_COMMIT | MEM_RESERVE))) {
        fail(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    size_t size = round_to_pages(dwSize);
    std::lock_guard<std::mutex> lock(g_vmLock);
    if (lpAddress && !(flAllocationType & MEM_RESERVE)) { // commit part of an existing reservation
        auto it = g_reservations.upper_bound(lpAddress);
        char* at = static_cast<char*>(lpAddress);
        if (it != g_reservations.begin()) {
            --it;
            char* base = static_cast<char*>(it->first);
            if (at + size <= base + it->second && mprotect(at, size, to_prot(flProtect)) == 0) {
                g_lastError = ERROR_SUCCESS;
                return lpAddress;
            }
        }
        fail(ERROR_INVALID_ADDRESS);
        return nullptr;
    }
    int prot = (flAllocationType & MEM_COMMIT) ? to_prot(flProtect) : PROT_NONE;
    void* ptr = mmap(lpAddress, size, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ptr == MAP_FAILED) {
        fail(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    if (lpAddress && ptr != lpAddress) { // Win32 gives the requested address or nothing
        munmap(ptr, size);
        fail(ERROR_INVALID_ADDRESS);
        return nullptr;
    }
    g_reservations[ptr] = size;
    g_lastError = ERROR_SUCCESS;
    return ptr;
}

BOOL Brians_VirtualFree(LPVOID lpAddress, size_t dwSize, DWORD dwFreeType) {
    std::lock_guard<std::mutex> lock(g_vmLock);
    if (dwFreeType == MEM_RELEASE) {
        if (dwSize != 0) return fail(ERROR_INVALID_PARAMETER);
        auto it = g_reservations.find(lpAddress);
        if (it == g_reservations.end()) return fail(ERROR_INVALID_ADDRESS);
        munmap(it->first, it->second);
        g_reservations.erase(it);
    } else if (dwFreeType == MEM_DECOMMIT && lpAddress && dwSize) {
        // Replacing the mapping discards the contents, as decommitting does.
        void* p = mmap(lpAddress, round_to_pages(dwSize), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (p == MAP_FAILED) return fail(ERROR_INVALID_ADDRESS);
    } else {
        return fail(ERROR_INVALID_PARAMETER);
    }
    g_lastError = ERROR_SUCCESS;
    return TRUE;
}

HANDLE Brians_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                          LPVOID lpSecurityAttributes, DWORD dwCreationDisposition,
                          DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    (void)dwShareMode;
    (void)lpSecurityAttributes;
    (void)dwFlagsAndAttributes;
    (void)hTemplateFile;

    int flags = O_CLOEXEC;
    bool write = dwDesiredAccess & GENERIC_WRITE;
    flags |= write ? ((dwDesiredAccess & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (dwCreationDisposition) {
        case CREATE_NEW:        flags |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS:     flags |= O_CREAT | O_TRUNC; break;
        case OPEN_EXISTING:     break;
        case OPEN_ALWAYS:       flags |= O_CREAT; break;
        case TRUNCATE_EXISTING: flags |= O_TRUNC; break;
        default:                lpFileName = nullptr; break;
    }
    if (!lpFileName || (dwCreationDisposition == TRUNCATE_EXISTING && !write)) {
        fail(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }
    struct stat st;
    bool existed = stat(lpFileName, &st) == 0;
    if (existed && S_ISDIR(st.st_mode)) {
        fail(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    int fd = open(lpFileName, flags, 0644);
    if (fd < 0) {
        fail_errno();
        return INVALID_HANDLE_VALUE;
    }
    bool replaced = existed && (dwCreationDisposition == CREATE_ALWAYS || dwCreationDisposition == OPEN_ALWAYS);
    g_lastError = replaced ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS;
    return to_handle(fd);
}

BOOL Brians_WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                      LPDWORD lpNumberOfBytesWritten, LPVOID lpOverlapped) {
    (void)lpOverlapped;
    if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = 0;
    const char* p = static_cast<const char*>(lpBuffer);
    DWORD done = 0;
    while (done < nNumberOfBytesToWrite) {
        ssize_t n = write(to_fd(hFile), p + done, nNumberOfBytesToWrite - done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return fail_errno();
        done += static_cast<DWORD>(n);
        if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = done;
    }
    g_lastError = ERROR_SUCCESS;
    return TRUE;
}

BOOL Brians_ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                     LPDWORD lpNumberOfBytesRead, LPVOID lpOverlapped) {
    (void)lpOverlapped;
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = 0;
    ssize_t n;
    do n = read(to_fd(hFile), lpBuffer, nNumberOfBytesToRead); while (n < 0 && errno == EINTR);
    if (n < 0) return fail_errno();
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = static_cast<DWORD>(n);
    g_lastError = ERROR_SUCCESS;
    return TRUE;
}

DWORD Brians_SetFilePointer(HANDLE hFile, LONG lDistanceToMove, LONG* lpDistanceToMoveHigh, DWORD dwMoveMethod) {
    int64_t distance = lpDistanceToMoveHigh
        ? static_cast<int64_t>((static_cast<uint64_t>(static_cast<uint32_t>(*lpDistanceToMoveHigh)) << 32) | static_cast<uint32_t>(lDistanceToMove))
        : lDistanceToMove;
    int whence = dwMoveMethod == FILE_BEGIN ? SEEK_SET : dwMoveMethod == FILE_CURRENT ? SEEK_CUR : SEEK_END;
    off_t at = dwMoveMethod > FILE_END ? (errno = EINVAL, -1) : lseek(to_fd(hFile), static_cast<off_t>(distance), whence);
    if (at < 0) {
        fail_errno();
        return INVALID_SET_FILE_POINTER;
    }
    if (lpDistanceToMoveHigh) *lpDistanceToMoveHigh = static_cast<LONG>(at >> 32);
    g_lastError = ERROR_SUCCESS;
    return static_cast<DWORD>(at);
}

DWORD Brians_GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh) {
    struct stat st;
    if (fstat(to_fd(hFile), &st) != 0) {
        fail_errno();
        return INVALID_FILE_SIZE;
    }
    if (lpFileSizeHigh) *lpFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
    g_lastError = ERROR_SUCCESS;
    return static_cast<DWORD>(st.st_size);
}

BOOL Brians_DeleteFileA(LPCSTR lpFileName) {
    if (!lpFileName) return fail(ERROR_INVALID_PARAMETER);
    struct stat st;
    if (stat(lpFileName, &st) == 0 && S_ISDIR(st.st_mode)) return fail(ERROR_ACCESS_DENIED);
    if (unlink(lpFileName) != 0) return fail_errno();
    g_lastError = ERROR_SUCCESS;
    return TRUE;
}

BOOL Brians_CloseHandle(HANDLE hObject) {
    if (close(to_fd(hObject)) != 0) return fail_errno();
    g_lastError = ERROR_SUCCESS;
    return TRUE;
}

void Brians_ExitProcess(UINT uExitCode) {
    std::exit(static_cast<int>(uExitCode));
}

} // extern "C"
