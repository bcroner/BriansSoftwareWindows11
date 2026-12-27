// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brians_win32.h"
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

namespace {
thread_local DWORD g_lastError = ERROR_SUCCESS;

struct FileHandleObj {
    FILE* fp;
};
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
    (void)flAllocationType;
    (void)flProtect;
    if (dwSize == 0) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    void* ptr = mmap(lpAddress, dwSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ptr == MAP_FAILED) {
        Brians_SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    Brians_SetLastError(ERROR_SUCCESS);
    return ptr;
}

BOOL Brians_VirtualFree(LPVOID lpAddress, size_t dwSize, DWORD dwFreeType) {
    (void)dwFreeType;
    if (!lpAddress) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    size_t unmapLen = dwSize > 0 ? dwSize : 4096;
    if (munmap(lpAddress, unmapLen) != 0) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    Brians_SetLastError(ERROR_SUCCESS);
    return TRUE;
}

HANDLE Brians_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                          LPVOID lpSecurityAttributes, DWORD dwCreationDisposition,
                          DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    (void)dwShareMode;
    (void)lpSecurityAttributes;
    (void)dwFlagsAndAttributes;
    (void)hTemplateFile;

    if (!lpFileName) {
        Brians_SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    const char* mode = "rb";
    if ((dwDesiredAccess & GENERIC_WRITE) && (dwDesiredAccess & GENERIC_READ)) {
        mode = (dwCreationDisposition == CREATE_ALWAYS) ? "w+b" : "r+b";
    } else if (dwDesiredAccess & GENERIC_WRITE) {
        mode = "wb";
    }

    FILE* f = std::fopen(lpFileName, mode);
    if (!f) {
        Brians_SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }

    auto* obj = new FileHandleObj{f};
    Brians_SetLastError(ERROR_SUCCESS);
    return static_cast<HANDLE>(obj);
}

BOOL Brians_WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                        LPDWORD lpNumberOfBytesWritten, LPVOID lpOverlapped) {
    (void)lpOverlapped;
    if (hFile == INVALID_HANDLE_VALUE || !hFile || !lpBuffer) {
        Brians_SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    auto* obj = static_cast<FileHandleObj*>(hFile);
    size_t written = std::fwrite(lpBuffer, 1, nNumberOfBytesToWrite, obj->fp);
    if (lpNumberOfBytesWritten) {
        *lpNumberOfBytesWritten = static_cast<DWORD>(written);
    }
    Brians_SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL Brians_CloseHandle(HANDLE hObject) {
    if (hObject == INVALID_HANDLE_VALUE || !hObject) {
        Brians_SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    auto* obj = static_cast<FileHandleObj*>(hObject);
    if (obj->fp) {
        std::fclose(obj->fp);
    }
    delete obj;
    Brians_SetLastError(ERROR_SUCCESS);
    return TRUE;
}

void Brians_ExitProcess(UINT uExitCode) {
    std::exit(static_cast<int>(uExitCode));
}

} // extern "C"
