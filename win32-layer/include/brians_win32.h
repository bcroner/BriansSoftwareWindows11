// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Basic Win32 Types
typedef int32_t  BOOL;
typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef uint64_t ULONGLONG;
typedef int32_t  LONG;
typedef intptr_t LONG_PTR;
typedef uintptr_t UINT_PTR;
typedef LONG_PTR LRESULT;
typedef UINT_PTR WPARAM;
typedef LONG_PTR LPARAM;
typedef unsigned int UINT;
typedef void*    LPVOID;
typedef const void* LPCVOID;
typedef char*    LPSTR;
typedef const char* LPCSTR;
typedef void*    HANDLE;
typedef HANDLE   HWND;
typedef HANDLE   HINSTANCE;
typedef HANDLE   HICON;
typedef HANDLE   HCURSOR;
typedef HANDLE   HBRUSH;
typedef HANDLE   HMENU;
typedef DWORD*   LPDWORD;

#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

// Error Codes
#define ERROR_SUCCESS           0L
#define ERROR_FILE_NOT_FOUND    2L
#define ERROR_ACCESS_DENIED     5L
#define ERROR_INVALID_HANDLE    6L
#define ERROR_NOT_ENOUGH_MEMORY 8L
#define ERROR_INVALID_PARAMETER 87L
#define ERROR_FILE_EXISTS       80L
#define ERROR_ALREADY_EXISTS    183L
#define ERROR_INVALID_ADDRESS   487L
#define ERROR_CANNOT_FIND_WND_CLASS 1407L
#define ERROR_INVALID_WINDOW_HANDLE 1400L

// File Access & Creation Flags
#define GENERIC_READ    0x80000000L
#define GENERIC_WRITE   0x40000000L
#define CREATE_NEW      1
#define CREATE_ALWAYS   2
#define OPEN_EXISTING   3
#define OPEN_ALWAYS     4
#define TRUNCATE_EXISTING 5
#define FILE_BEGIN      0
#define FILE_CURRENT    1
#define FILE_END        2
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define INVALID_FILE_SIZE        ((DWORD)-1)
#define FILE_ATTRIBUTE_NORMAL 0x00000080

// VirtualAlloc Flags
#define MEM_COMMIT      0x00001000
#define MEM_RESERVE     0x00002000
#define MEM_DECOMMIT    0x00004000
#define MEM_RELEASE     0x00008000
#define PAGE_NOACCESS   0x01
#define PAGE_READONLY   0x02
#define PAGE_READWRITE  0x04
#define PAGE_EXECUTE_READ 0x20
#define PAGE_EXECUTE_READWRITE 0x40

// MessageBox Flags
#define MB_OK               0x00000000L
#define MB_OKCANCEL         0x00000001L
#define MB_ICONINFORMATION  0x00000040L
#define IDOK                1
#define IDCANCEL            2

// Window Messages & Styles
#define WM_CREATE       0x0001
#define WM_DESTROY      0x0002
#define WM_SHOWWINDOW   0x0018
#define WM_USER         0x0400
#define WM_PAINT        0x000F
#define WM_CLOSE        0x0010
#define WM_QUIT         0x0012

#define WS_OVERLAPPEDWINDOW 0x00CF0000L
#define CW_USEDEFAULT       ((int)0x80000000)
#define SW_HIDE             0
#define SW_SHOW             5

typedef struct _SYSTEM_INFO {
    WORD      wProcessorArchitecture;
    WORD      wReserved;
    DWORD     dwPageSize;
    LPVOID    lpMinimumApplicationAddress;
    LPVOID    lpMaximumApplicationAddress;
    UINT_PTR  dwActiveProcessorMask;
    DWORD     dwNumberOfProcessors;
    DWORD     dwProcessorType;
    DWORD     dwAllocationGranularity;
    WORD      wProcessorLevel;
    WORD      wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;

typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct _WNDCLASSEXA {
    UINT      cbSize;
    UINT      style;
    WNDPROC   lpfnWndProc;
    int       cbClsExtra;
    int       cbWndExtra;
    HINSTANCE hInstance;
    HICON     hIcon;
    HCURSOR   hCursor;
    HBRUSH    hbrBackground;
    LPCSTR    lpszMenuName;
    LPCSTR    lpszClassName;
    HICON     hIconSm;
} WNDCLASSEXA, *PWNDCLASSEXA;

typedef struct _POINT {
    LONG x;
    LONG y;
} POINT, *PPOINT;

typedef struct _MSG {
    HWND   hwnd;
    UINT   message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD  time;
    POINT  pt;
} MSG, *PMSG, *LPMSG;

// Kernel32 Clean-Room API
DWORD     Brians_GetLastError(void);
void      Brians_SetLastError(DWORD dwErrCode);
ULONGLONG Brians_GetTickCount64(void);
void      Brians_Sleep(DWORD dwMilliseconds);
void      Brians_GetSystemInfo(LPSYSTEM_INFO lpSystemInfo);
LPVOID    Brians_VirtualAlloc(LPVOID lpAddress, size_t dwSize, DWORD flAllocationType, DWORD flProtect);
BOOL      Brians_VirtualFree(LPVOID lpAddress, size_t dwSize, DWORD dwFreeType);
HANDLE    Brians_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                             LPVOID lpSecurityAttributes, DWORD dwCreationDisposition,
                             DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
BOOL      Brians_WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                           LPDWORD lpNumberOfBytesWritten, LPVOID lpOverlapped);
BOOL      Brians_ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                          LPDWORD lpNumberOfBytesRead, LPVOID lpOverlapped);
DWORD     Brians_SetFilePointer(HANDLE hFile, LONG lDistanceToMove, LONG* lpDistanceToMoveHigh, DWORD dwMoveMethod);
DWORD     Brians_GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh);
BOOL      Brians_DeleteFileA(LPCSTR lpFileName);
BOOL      Brians_CloseHandle(HANDLE hObject);
void      Brians_ExitProcess(UINT uExitCode);

// User32 Clean-Room API
int       Brians_MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType);
WORD      Brians_RegisterClassExA(const WNDCLASSEXA* lpwcx);
HWND      Brians_CreateWindowExA(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName,
                                 DWORD dwStyle, int X, int Y, int nWidth, int nHeight,
                                 HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam);
BOOL      Brians_ShowWindow(HWND hWnd, int nCmdShow);
BOOL      Brians_DestroyWindow(HWND hWnd);
BOOL      Brians_UpdateWindow(HWND hWnd);
BOOL      Brians_PostMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
LRESULT   Brians_SendMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
BOOL      Brians_GetMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax);
LRESULT   Brians_DispatchMessageA(const MSG* lpMsg);
void      Brians_PostQuitMessage(int nExitCode);
LRESULT   Brians_DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);

// Map standard Win32 names when not compiling against Microsoft SDK headers
#ifndef _WIN32
#define GetLastError      Brians_GetLastError
#define SetLastError      Brians_SetLastError
#define GetTickCount64    Brians_GetTickCount64
#define Sleep             Brians_Sleep
#define GetSystemInfo     Brians_GetSystemInfo
#define VirtualAlloc      Brians_VirtualAlloc
#define VirtualFree       Brians_VirtualFree
#define CreateFileA       Brians_CreateFileA
#define WriteFile         Brians_WriteFile
#define ReadFile          Brians_ReadFile
#define SetFilePointer    Brians_SetFilePointer
#define GetFileSize       Brians_GetFileSize
#define DeleteFileA       Brians_DeleteFileA
#define CloseHandle       Brians_CloseHandle
#define ExitProcess       Brians_ExitProcess
#define MessageBoxA       Brians_MessageBoxA
#define RegisterClassExA  Brians_RegisterClassExA
#define CreateWindowExA   Brians_CreateWindowExA
#define ShowWindow        Brians_ShowWindow
#define DestroyWindow     Brians_DestroyWindow
#define UpdateWindow      Brians_UpdateWindow
#define PostMessageA      Brians_PostMessageA
#define SendMessageA      Brians_SendMessageA
#define GetMessageA       Brians_GetMessageA
#define DispatchMessageA  Brians_DispatchMessageA
#define PostQuitMessage   Brians_PostQuitMessage
#define DefWindowProcA    Brians_DefWindowProcA
#endif

#ifdef __cplusplus
}
#endif
