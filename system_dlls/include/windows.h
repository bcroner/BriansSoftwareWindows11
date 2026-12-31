// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once
// Clean-room subset of the Win32 API, written from its public documentation.
// It declares exactly what the system DLLs in this folder implement. The
// programs in user_apps/ also build against Microsoft's or MinGW's windows.h.

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef BRIANS_BUILDING_DLL
#define WINBASEAPI
#else
#define WINBASEAPI __declspec(dllimport)
#endif
#define WINAPI
#define CALLBACK
#define TRUE 1
#define FALSE 0
#ifndef NULL
#define NULL 0
#endif

typedef int BOOL;            typedef unsigned char BYTE;   typedef unsigned short WORD;
typedef unsigned int DWORD;  typedef int LONG;             typedef unsigned int UINT;
typedef unsigned int ULONG;  typedef short SHORT;          typedef unsigned short ATOM;
typedef long long LONGLONG;  typedef unsigned long long ULONGLONG;
typedef unsigned long long DWORD64; typedef unsigned long long ULONG_PTR; typedef ULONG_PTR DWORD_PTR;
typedef unsigned long long UINT_PTR; typedef long long LONG_PTR; typedef size_t SIZE_T;
typedef void* HANDLE; typedef void* LPVOID; typedef const void* LPCVOID; typedef void* PVOID;
typedef char CHAR; typedef char* LPSTR; typedef const char* LPCSTR; typedef uint16_t WCHAR;
typedef DWORD* LPDWORD; typedef BOOL* LPBOOL; typedef LONG* PLONG;
typedef HANDLE HWND, HINSTANCE, HMODULE, HDC, HBRUSH, HPEN, HFONT, HGDIOBJ, HICON, HCURSOR, HMENU, HGLOBAL, HLOCAL;
typedef LONG_PTR LRESULT; typedef UINT_PTR WPARAM; typedef LONG_PTR LPARAM; typedef DWORD COLORREF;
typedef LONG_PTR (*FARPROC)();
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef void (*TIMERPROC)(HWND, UINT, UINT_PTR, DWORD);

typedef union { struct { DWORD LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;
typedef struct { LONG x, y; } POINT;
typedef struct { LONG cx, cy; } SIZE;
typedef struct { LONG left, top, right, bottom; } RECT;

typedef struct { WORD wProcessorArchitecture, wReserved; DWORD dwPageSize; LPVOID lpMinimumApplicationAddress, lpMaximumApplicationAddress;
    DWORD_PTR dwActiveProcessorMask; DWORD dwNumberOfProcessors, dwProcessorType, dwAllocationGranularity; WORD wProcessorLevel, wProcessorRevision; } SYSTEM_INFO;
typedef struct { DWORD dwLength, dwMemoryLoad; ULONGLONG ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile,
    ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual; } MEMORYSTATUSEX;
typedef struct { PVOID BaseAddress, AllocationBase; DWORD AllocationProtect; WORD PartitionId; SIZE_T RegionSize; DWORD State, Protect, Type; } MEMORY_BASIC_INFORMATION;
typedef struct { DWORD cb; LPSTR lpReserved, lpDesktop, lpTitle; DWORD dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
    WORD wShowWindow, cbReserved2; BYTE* lpReserved2; HANDLE hStdInput, hStdOutput, hStdError; } STARTUPINFOA;
typedef struct { HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId; } PROCESS_INFORMATION;
typedef struct { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
    CHAR cFileName[260]; CHAR cAlternateFileName[14]; } WIN32_FIND_DATAA;
typedef struct { void* DebugInfo; LONG LockCount, RecursionCount; HANDLE OwningThread, LockSemaphore; ULONG_PTR SpinCount; } CRITICAL_SECTION;

#define INVALID_HANDLE_VALUE ((HANDLE)(LONG_PTR)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)
#define GENERIC_READ 0x80000000U
#define GENERIC_WRITE 0x40000000U
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_APPEND_DATA 4
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_ARCHIVE 0x20
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define FILE_TYPE_DISK 1
#define FILE_TYPE_CHAR 2
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_DECOMMIT 0x4000
#define MEM_RELEASE 0x8000
#define MEM_FREE 0x10000
#define MEM_PRIVATE 0x20000
#define PAGE_NOACCESS 0x01
#define PAGE_READONLY 0x02
#define PAGE_READWRITE 0x04
#define PAGE_EXECUTE 0x10
#define PAGE_EXECUTE_READ 0x20
#define PAGE_EXECUTE_READWRITE 0x40
#define HEAP_ZERO_MEMORY 8
#define GMEM_ZEROINIT 0x40
#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 258
#define WAIT_FAILED ((DWORD)-1)
#define INFINITE ((DWORD)-1)
#define STILL_ACTIVE 259
#define MAX_PATH 260

#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_INVALID_HANDLE 6
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_NO_MORE_FILES 18
#define ERROR_INVALID_PARAMETER 87
#define ERROR_CALL_NOT_IMPLEMENTED 120
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_MOD_NOT_FOUND 126
#define ERROR_PROC_NOT_FOUND 127
#define ERROR_ALREADY_EXISTS 183
#define ERROR_INVALID_ADDRESS 487

// kernel32
WINBASEAPI DWORD GetLastError(void);
WINBASEAPI void SetLastError(DWORD);
WINBASEAPI __declspec(noreturn) void ExitProcess(UINT);
WINBASEAPI DWORD GetCurrentProcessId(void);
WINBASEAPI DWORD GetTickCount(void);
WINBASEAPI ULONGLONG GetTickCount64(void);
WINBASEAPI void Sleep(DWORD);
WINBASEAPI void GetLocalTime(SYSTEMTIME*);
WINBASEAPI void GetSystemInfo(SYSTEM_INFO*);
WINBASEAPI BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX*);
WINBASEAPI LPVOID VirtualAlloc(LPVOID, SIZE_T, DWORD, DWORD);
WINBASEAPI BOOL VirtualFree(LPVOID, SIZE_T, DWORD);
WINBASEAPI BOOL VirtualProtect(LPVOID, SIZE_T, DWORD, LPDWORD);
WINBASEAPI HANDLE GetProcessHeap(void);
WINBASEAPI LPVOID HeapAlloc(HANDLE, DWORD, SIZE_T);
WINBASEAPI LPVOID HeapReAlloc(HANDLE, DWORD, LPVOID, SIZE_T);
WINBASEAPI BOOL HeapFree(HANDLE, DWORD, LPVOID);
WINBASEAPI SIZE_T HeapSize(HANDLE, DWORD, LPCVOID);
WINBASEAPI HANDLE GetStdHandle(DWORD);
WINBASEAPI HANDLE CreateFileA(LPCSTR, DWORD, DWORD, LPVOID, DWORD, DWORD, HANDLE);
WINBASEAPI BOOL ReadFile(HANDLE, LPVOID, DWORD, LPDWORD, LPVOID);
WINBASEAPI BOOL WriteFile(HANDLE, LPCVOID, DWORD, LPDWORD, LPVOID);
WINBASEAPI DWORD SetFilePointer(HANDLE, LONG, PLONG, DWORD);
WINBASEAPI DWORD GetFileSize(HANDLE, LPDWORD);
WINBASEAPI DWORD GetFileType(HANDLE);
WINBASEAPI BOOL SetEndOfFile(HANDLE);
WINBASEAPI BOOL CloseHandle(HANDLE);
WINBASEAPI BOOL DeleteFileA(LPCSTR);
WINBASEAPI BOOL MoveFileA(LPCSTR, LPCSTR);
WINBASEAPI DWORD GetFileAttributesA(LPCSTR);
WINBASEAPI HMODULE GetModuleHandleA(LPCSTR);
WINBASEAPI HMODULE LoadLibraryA(LPCSTR);
WINBASEAPI FARPROC GetProcAddress(HMODULE, LPCSTR);
WINBASEAPI LPSTR GetCommandLineA(void);
WINBASEAPI void GetStartupInfoA(STARTUPINFOA*);
WINBASEAPI int MultiByteToWideChar(UINT, DWORD, LPCSTR, int, WCHAR*, int);
WINBASEAPI int WideCharToMultiByte(UINT, DWORD, const WCHAR*, int, LPSTR, int, LPCSTR, LPBOOL);
WINBASEAPI int lstrlenA(LPCSTR);
WINBASEAPI LPSTR lstrcpyA(LPSTR, LPCSTR);
WINBASEAPI LPSTR lstrcatA(LPSTR, LPCSTR);

// ---- user32 -------------------------------------------------------------------

typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct { UINT style; WNDPROC lpfnWndProc; int cbClsExtra, cbWndExtra; HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor;
    HBRUSH hbrBackground; LPCSTR lpszMenuName, lpszClassName; } WNDCLASSA;
typedef struct { UINT cbSize, style; WNDPROC lpfnWndProc; int cbClsExtra, cbWndExtra; HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor;
    HBRUSH hbrBackground; LPCSTR lpszMenuName, lpszClassName; HICON hIconSm; } WNDCLASSEXA;
typedef struct { LPVOID lpCreateParams; HINSTANCE hInstance; HMENU hMenu; HWND hwndParent; int cy, cx, y, x; LONG style; LPCSTR lpszName, lpszClass; DWORD dwExStyle; } CREATESTRUCTA;
typedef struct { HDC hdc; BOOL fErase; RECT rcPaint; BOOL fRestore, fIncUpdate; BYTE rgbReserved[32]; } PAINTSTRUCT;

#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETTEXT 0x000C
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_ERASEBKGND 0x0014
#define WM_SHOWWINDOW 0x0018
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_COMMAND 0x0111
#define WM_TIMER 0x0113
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MOUSEWHEEL 0x020A
#define WM_USER 0x0400

#define WS_OVERLAPPED 0x00000000
#define WS_CHILD 0x40000000
#define WS_VISIBLE 0x10000000
#define WS_CAPTION 0x00C00000
#define WS_SYSMENU 0x00080000
#define WS_THICKFRAME 0x00040000
#define WS_MINIMIZEBOX 0x00020000
#define WS_MAXIMIZEBOX 0x00010000
#define WS_OVERLAPPEDWINDOW 0x00CF0000
#define CW_USEDEFAULT ((int)0x80000000)
#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_SHOW 5
#define SW_SHOWDEFAULT 10
#define SWP_NOSIZE 1
#define SWP_NOMOVE 2
#define PM_REMOVE 1
#define GWLP_USERDATA (-21)
#define GWLP_WNDPROC (-4)
#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define SM_CYCAPTION 4
#define MB_OK 0
#define MB_OKCANCEL 1
#define MB_YESNOCANCEL 3
#define MB_YESNO 4
#define MB_ICONERROR 0x10
#define MB_ICONQUESTION 0x20
#define MB_ICONWARNING 0x30
#define MB_ICONINFORMATION 0x40
#define IDOK 1
#define IDCANCEL 2
#define IDYES 6
#define IDNO 7
#define IDC_ARROW ((LPCSTR)32512)
#define IDI_APPLICATION ((LPCSTR)32512)
#define COLOR_WINDOW 5
#define COLOR_WINDOWTEXT 8
#define COLOR_BTNFACE 15
#define DT_CENTER 1
#define DT_RIGHT 2
#define DT_VCENTER 4
#define DT_BOTTOM 8
#define DT_WORDBREAK 16
#define DT_SINGLELINE 32
#define DT_CALCRECT 0x400
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_ESCAPE 0x1B
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_DELETE 0x2E
#define LOWORD(l) ((WORD)((DWORD_PTR)(l) & 0xFFFF))
#define HIWORD(l) ((WORD)(((DWORD_PTR)(l) >> 16) & 0xFFFF))
#define MAKELPARAM(l, h) ((LPARAM)(DWORD)((WORD)(l) | ((DWORD)(WORD)(h) << 16)))

WINBASEAPI ATOM RegisterClassA(const WNDCLASSA*);
WINBASEAPI ATOM RegisterClassExA(const WNDCLASSEXA*);
WINBASEAPI HWND CreateWindowExA(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
#define CreateWindowA(c, t, s, x, y, w, h, p, m, i, l) CreateWindowExA(0, c, t, s, x, y, w, h, p, m, i, l)
WINBASEAPI BOOL DestroyWindow(HWND);
WINBASEAPI BOOL ShowWindow(HWND, int);
WINBASEAPI BOOL UpdateWindow(HWND);
WINBASEAPI BOOL GetMessageA(MSG*, HWND, UINT, UINT);
WINBASEAPI BOOL PeekMessageA(MSG*, HWND, UINT, UINT, UINT);
WINBASEAPI BOOL TranslateMessage(const MSG*);
WINBASEAPI LRESULT DispatchMessageA(const MSG*);
WINBASEAPI BOOL PostMessageA(HWND, UINT, WPARAM, LPARAM);
WINBASEAPI LRESULT SendMessageA(HWND, UINT, WPARAM, LPARAM);
WINBASEAPI void PostQuitMessage(int);
WINBASEAPI LRESULT DefWindowProcA(HWND, UINT, WPARAM, LPARAM);
WINBASEAPI HDC BeginPaint(HWND, PAINTSTRUCT*);
WINBASEAPI BOOL EndPaint(HWND, const PAINTSTRUCT*);
WINBASEAPI HDC GetDC(HWND);
WINBASEAPI int ReleaseDC(HWND, HDC);
WINBASEAPI BOOL InvalidateRect(HWND, const RECT*, BOOL);
WINBASEAPI BOOL GetClientRect(HWND, RECT*);
WINBASEAPI BOOL GetWindowRect(HWND, RECT*);
WINBASEAPI BOOL AdjustWindowRect(RECT*, DWORD, BOOL);
WINBASEAPI BOOL SetWindowTextA(HWND, LPCSTR);
WINBASEAPI int FillRect(HDC, const RECT*, HBRUSH);
WINBASEAPI int FrameRect(HDC, const RECT*, HBRUSH);
WINBASEAPI int DrawTextA(HDC, LPCSTR, int, RECT*, UINT);
WINBASEAPI int MessageBoxA(HWND, LPCSTR, LPCSTR, UINT);
WINBASEAPI UINT_PTR SetTimer(HWND, UINT_PTR, UINT, TIMERPROC);
WINBASEAPI BOOL KillTimer(HWND, UINT_PTR);
WINBASEAPI HCURSOR LoadCursorA(HINSTANCE, LPCSTR);
WINBASEAPI HICON LoadIconA(HINSTANCE, LPCSTR);
WINBASEAPI SHORT GetKeyState(int);
WINBASEAPI int GetSystemMetrics(int);
WINBASEAPI LONG_PTR SetWindowLongPtrA(HWND, int, LONG_PTR);
WINBASEAPI LONG_PTR GetWindowLongPtrA(HWND, int);
WINBASEAPI BOOL PtInRect(const RECT*, POINT);
WINBASEAPI int wsprintfA(LPSTR, LPCSTR, ...);

// ---- gdi32 --------------------------------------------------------------------

typedef struct { LONG tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading, tmAveCharWidth, tmMaxCharWidth, tmWeight, tmOverhang,
    tmDigitizedAspectX, tmDigitizedAspectY; BYTE tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar, tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet; } TEXTMETRICA;
typedef struct { DWORD biSize; LONG biWidth, biHeight; WORD biPlanes, biBitCount; DWORD biCompression, biSizeImage; LONG biXPelsPerMeter, biYPelsPerMeter; DWORD biClrUsed, biClrImportant; } BITMAPINFOHEADER;
typedef struct { BITMAPINFOHEADER bmiHeader; DWORD bmiColors[1]; } BITMAPINFO;

#define RGB(r, g, b) ((COLORREF)((BYTE)(r) | ((WORD)(BYTE)(g) << 8) | ((DWORD)(BYTE)(b) << 16)))
#define TRANSPARENT 1
#define OPAQUE 2
#define PS_SOLID 0
#define PS_NULL 5
#define WHITE_BRUSH 0
#define LTGRAY_BRUSH 1
#define GRAY_BRUSH 2
#define BLACK_BRUSH 4
#define NULL_BRUSH 5
#define WHITE_PEN 6
#define BLACK_PEN 7
#define SYSTEM_FONT 13
#define SYSTEM_FIXED_FONT 16
#define DEFAULT_GUI_FONT 17
#define SRCCOPY 0x00CC0020
#define DIB_RGB_COLORS 0

WINBASEAPI HBRUSH CreateSolidBrush(COLORREF);
WINBASEAPI HPEN CreatePen(int, int, COLORREF);
WINBASEAPI HGDIOBJ GetStockObject(int);
WINBASEAPI HGDIOBJ SelectObject(HDC, HGDIOBJ);
WINBASEAPI BOOL DeleteObject(HGDIOBJ);
WINBASEAPI COLORREF SetTextColor(HDC, COLORREF);
WINBASEAPI COLORREF SetBkColor(HDC, COLORREF);
WINBASEAPI int SetBkMode(HDC, int);
WINBASEAPI BOOL TextOutA(HDC, int, int, LPCSTR, int);
WINBASEAPI BOOL Rectangle(HDC, int, int, int, int);
WINBASEAPI BOOL MoveToEx(HDC, int, int, POINT*);
WINBASEAPI BOOL LineTo(HDC, int, int);
WINBASEAPI COLORREF SetPixel(HDC, int, int, COLORREF);
WINBASEAPI BOOL GetTextMetricsA(HDC, TEXTMETRICA*);

#ifdef __cplusplus
}
#endif
