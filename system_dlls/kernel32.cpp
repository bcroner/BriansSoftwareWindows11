// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brsys.hpp"

using namespace br;

extern "C" void* memset(void*, int, size_t);
extern "C" void* memcpy(void*, const void*, size_t);

namespace {

// Handle values: std streams, processes and files are told apart by range.
constexpr uintptr_t H_STD = 0x10000, H_PROC = 0x20000, H_FILE = 0x100;
constexpr uintptr_t H_FILE_END = H_FILE + 4 * 64;

DWORD& last_error() { return *(DWORD*)(TEB_VA + 0x68); }
bool ok(int64_t r) { if (r < 0) { last_error() = (DWORD)-r; return false; } return true; }
BOOL fail(DWORD e) { last_error() = e; return FALSE; }

bool is_std(HANDLE h) { return (uintptr_t)h >= H_STD && (uintptr_t)h <= H_STD + 2; }
bool is_proc(HANDLE h) { return (uintptr_t)h > H_PROC && (uintptr_t)h < H_PROC + 0x10000000; }
bool is_file(HANDLE h) { return (uintptr_t)h > H_FILE && (uintptr_t)h < H_FILE_END && ((uintptr_t)h & 3) == 0; }
int64_t file_no(HANDLE h) { return is_file(h) ? (int64_t)(((uintptr_t)h - H_FILE) / 4) : 0; }

// ---- Heap: address-ordered first fit with merging of free neighbours ----

struct Block { size_t size; Block* next; size_t used; size_t requested; };
Block* g_heap = nullptr;
constexpr size_t CHUNK = 1 << 20, USED = 0x5553, FREE = 0x4652;

void merge(Block* b) {
    while (b->next && b->next->used == FREE && (char*)(b + 1) + b->size == (char*)b->next) {
        b->size += sizeof(Block) + b->next->size;
        b->next = b->next->next;
    }
}

bool grow(size_t need) {
    size_t n = need + sizeof(Block) > CHUNK ? (need + sizeof(Block) + 0xFFFF) & ~(size_t)0xFFFF : CHUNK;
    Block* b = (Block*)sys(SYS_VM_ALLOC, 0, n, VM_WRITE);
    if (!b) return false;
    *b = { n - sizeof(Block), nullptr, FREE, 0 };
    Block** at = &g_heap;
    Block* prev = nullptr;
    while (*at && *at < b) { prev = *at; at = &(*at)->next; }
    b->next = *at;
    *at = b;
    merge(b);
    if (prev && prev->used == FREE) merge(prev);
    return true;
}

void* heap_alloc(size_t want) {
    if (want > (size_t)1 << 40) return nullptr;
    size_t n = (want + 15 + (want == 0)) & ~(size_t)15;
    for (int pass = 0; pass < 2; ++pass) {
        for (Block* b = g_heap; b; b = b->next) {
            if (b->used != FREE || b->size < n) continue;
            if (b->size >= n + sizeof(Block) + 32) {
                Block* rest = (Block*)((char*)(b + 1) + n);
                *rest = { b->size - n - sizeof(Block), b->next, FREE, 0 };
                b->next = rest;
                b->size = n;
            }
            b->used = USED;
            b->requested = want;
            return b + 1;
        }
        if (!grow(n)) break;
    }
    last_error() = ERROR_NOT_ENOUGH_MEMORY;
    return nullptr;
}

DWORD vm_flags(DWORD protect) {
    DWORD f = 0;
    if (protect & (0x04 | 0x08 | 0x40 | 0x80)) f |= VM_WRITE;
    if (protect & 0xF0) f |= VM_EXEC;
    return f;
}
DWORD g_protect = PAGE_READWRITE;

struct FindState { char dir[260]; char pattern[260]; size_t index; };

bool wild(const char* p, const char* s) {
    if (!*p) return !*s;
    if (*p == '*') return wild(p + 1, s) || (*s && wild(p, s + 1));
    return *s && (*p == '?' || lower(*p) == lower(*s)) && wild(p + 1, s + 1);
}

bool find_step(FindState* st, WIN32_FIND_DATAA* out) {
    static DirEntry e;
    for (;;) {
        int64_t r = sys(SYS_LIST, st->dir, st->index++, &e);
        if (r < 0) { last_error() = (DWORD)-r; return false; }
        if (!wild(st->pattern, e.name)) continue;
        memset(out, 0, sizeof(*out));
        out->dwFileAttributes = e.isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
        out->nFileSizeLow = (DWORD)e.size;
        out->nFileSizeHigh = (DWORD)(e.size >> 32);
        copy(out->cFileName, e.name, sizeof(out->cFileName));
        return true;
    }
}

// Days since 1601-01-01, the FILETIME epoch.
uint64_t days_since_1601(int y, int m, int d) {
    if (m < 3) { --y; m += 12; }
    int64_t n = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 1;
    return (uint64_t)(n - 584694);
}

char  g_cmdLine[1024];
char* g_tlsBlock = nullptr;
void* g_tlsArray[64];
void* g_tlsSlots[64];
uint64_t g_tlsUsed = 0;

struct TlsDir { uint64_t start, end, indexVa, callbacks; DWORD zeroFill, flags; };
typedef void (*TlsCallback)(void*, DWORD, void*);

const DWORD* pe_dir(uint64_t base, int i) { // {rva, size} or null
    const char* pe = (const char*)base + *(const DWORD*)(base + 0x3C);
    const DWORD* d = (const DWORD*)(pe + 24 + 112) + i * 2;
    return *(const DWORD*)(pe + 24 + 108) > (DWORD)i && d[0] ? d : nullptr;
}

// Sets up thread-local storage for one module and runs its TLS callbacks.
void init_tls(uint64_t base, DWORD index) {
    const DWORD* d = pe_dir(base, 9);
    if (!d) return;
    const TlsDir* t = (const TlsDir*)(base + d[0]);
    size_t init = t->end - t->start, total = init + t->zeroFill;
    if (total) {
        g_tlsBlock = (char*)heap_alloc(total);
        if (!g_tlsBlock) ExitProcess(ERROR_NOT_ENOUGH_MEMORY);
        memset(g_tlsBlock, 0, total);
        memcpy(g_tlsBlock, (const void*)t->start, init);
        g_tlsArray[index] = g_tlsBlock;
    }
    if (t->indexVa) *(DWORD*)t->indexVa = index;
    if (t->callbacks) for (const TlsCallback* c = (const TlsCallback*)t->callbacks; *c; ++c) (*c)((void*)base, 1, nullptr);
}

} // namespace

extern "C" {

// The first Ring-3 code in every process.
[[noreturn]] void BriansProcessStart() {
    const ProcInfo& p = proc();
    copy(g_cmdLine, p.cmdLine, sizeof(g_cmdLine));
    *(void***)(TEB_VA + 0x58) = g_tlsArray;
    *(uint64_t*)(PEB_VA + 0x10) = p.exeBase;
    typedef BOOL (*DllMain)(HMODULE, DWORD, LPVOID);
    for (uint32_t i = 1; i < p.moduleCount; ++i) {
        init_tls(p.modules[i].base, i);
        if (p.modules[i].entry && !((DllMain)p.modules[i].entry)((HMODULE)p.modules[i].base, 1, (LPVOID)1)) ExitProcess(0xC0000142);
    }
    init_tls(p.exeBase, 0);
    ExitProcess((UINT)((int (*)())p.exeEntry)());
}

DWORD GetLastError() { return last_error(); }
void SetLastError(DWORD e) { last_error() = e; }
__declspec(noreturn) void ExitProcess(UINT code) { for (;;) sys(SYS_EXIT, code); }
HANDLE GetCurrentProcess() { return (HANDLE)-1; }
HANDLE GetCurrentThread() { return (HANDLE)-2; }
DWORD GetCurrentProcessId() { return proc().pid; }
DWORD GetCurrentThreadId() { return proc().pid; }

// ---- Time ----
ULONGLONG GetTickCount64() { return (ULONGLONG)sys(SYS_TICKS) * 10; }
DWORD GetTickCount() { return (DWORD)GetTickCount64(); }
void Sleep(DWORD ms) { sys(SYS_SLEEP, ms); }
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) { f->QuadPart = 100; return TRUE; }
BOOL QueryPerformanceCounter(LARGE_INTEGER* c) { c->QuadPart = sys(SYS_TICKS); return TRUE; }
void GetLocalTime(SYSTEMTIME* t) {
    WallClock c;
    sys(SYS_TIME, &c);
    *t = { c.year, c.month, c.weekday, c.day, c.hour, c.minute, c.second, 0 };
}
void GetSystemTime(SYSTEMTIME* t) { GetLocalTime(t); } // no time zone data: the hardware clock is used as is
void GetSystemTimeAsFileTime(FILETIME* f) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    uint64_t s = days_since_1601(t.wYear, t.wMonth, t.wDay) * 86400 + t.wHour * 3600U + t.wMinute * 60U + t.wSecond;
    s *= 10000000;
    f->dwLowDateTime = (DWORD)s;
    f->dwHighDateTime = (DWORD)(s >> 32);
}
void GetSystemInfo(SYSTEM_INFO* s) {
    memset(s, 0, sizeof(*s));
    s->wProcessorArchitecture = 9; // AMD64
    s->dwPageSize = 4096;
    s->lpMinimumApplicationAddress = (LPVOID)0x100000000ULL;
    s->lpMaximumApplicationAddress = (LPVOID)0x7FFFFFFFFFULL;
    s->dwActiveProcessorMask = 1;
    s->dwNumberOfProcessors = 1;
    s->dwProcessorType = 8664;
    s->dwAllocationGranularity = 65536;
}
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* m) {
    if (m->dwLength != sizeof(*m)) return fail(ERROR_INVALID_PARAMETER);
    MemInfo i;
    sys(SYS_MEMINFO, &i);
    memset(m, 0, sizeof(*m));
    m->dwLength = sizeof(*m);
    m->ullTotalPhys = m->ullTotalPageFile = i.totalBytes;
    m->ullAvailPhys = m->ullAvailPageFile = i.freeBytes;
    m->dwMemoryLoad = i.totalBytes ? (DWORD)((i.totalBytes - i.freeBytes) * 100 / i.totalBytes) : 0;
    return TRUE;
}

// ---- Memory ----
LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect) {
    if (!size || !(type & (MEM_COMMIT | MEM_RESERVE))) { fail(ERROR_INVALID_PARAMETER); return nullptr; }
    // Reserving also commits here, so committing inside a reservation only sets access.
    if (addr && (type & MEM_COMMIT) && !(type & MEM_RESERVE)) {
        if (sys(SYS_VM_PROTECT, addr, size, vm_flags(protect))) return (LPVOID)((uintptr_t)addr & ~(uintptr_t)4095);
        fail(ERROR_INVALID_ADDRESS);
        return nullptr;
    }
    DWORD flags = type & MEM_COMMIT ? vm_flags(protect) : (DWORD)VM_WRITE;
    // The size is kept in a page in front of the block, because MEM_RELEASE does not pass it.
    int64_t base = addr ? sys(SYS_VM_ALLOC, addr, size, flags) : 0;
    if (!addr) {
        base = sys(SYS_VM_ALLOC, 0, size + 0x10000, VM_WRITE);
        if (base) {
            *(uint64_t*)(base + 0xF000) = 0x4252564D;
            *(uint64_t*)(base + 0xF008) = size;
            sys(SYS_VM_FREE, base, 0xF000);
            base += 0x10000;
            if (flags != VM_WRITE) sys(SYS_VM_PROTECT, base, size, flags);
        }
    }
    if (!base) fail(ERROR_NOT_ENOUGH_MEMORY);
    return (LPVOID)base;
}
BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD type) {
    uint64_t a = (uint64_t)addr;
    if (type == MEM_RELEASE) {
        if (size || (a & 0xFFFF) || !sys(SYS_VM_PROTECT, a - 0x1000, 0x1000, VM_WRITE)) return fail(ERROR_INVALID_ADDRESS);
        uint64_t* h = (uint64_t*)(a - 0x1000);
        if (h[0] != 0x4252564D) return fail(ERROR_INVALID_ADDRESS);
        return sys(SYS_VM_FREE, a - 0x1000, h[1] + 0x1000) ? TRUE : fail(ERROR_INVALID_ADDRESS);
    }
    if (type == MEM_DECOMMIT && size) { // contents are lost, the range stays usable
        if (!sys(SYS_VM_PROTECT, a, size, VM_WRITE)) return fail(ERROR_INVALID_ADDRESS);
        memset(addr, 0, size);
        return TRUE;
    }
    return fail(ERROR_INVALID_PARAMETER);
}
BOOL VirtualProtect(LPVOID a, SIZE_T n, DWORD protect, LPDWORD old) {
    if (!old) return fail(ERROR_INVALID_ADDRESS);
    if (!sys(SYS_VM_PROTECT, a, n, vm_flags(protect))) return fail(ERROR_INVALID_ADDRESS);
    *old = g_protect;
    g_protect = protect;
    return TRUE;
}
SIZE_T VirtualQuery(LPCVOID a, MEMORY_BASIC_INFORMATION* m, SIZE_T n) {
    if (n < sizeof(*m)) { fail(ERROR_INVALID_PARAMETER); return 0; }
    memset(m, 0, sizeof(*m));
    m->BaseAddress = m->AllocationBase = (PVOID)((uintptr_t)a & ~(uintptr_t)4095);
    m->RegionSize = 4096;
    m->State = MEM_COMMIT;
    m->Protect = m->AllocationProtect = PAGE_READWRITE;
    m->Type = MEM_PRIVATE;
    const ProcInfo& p = proc();
    for (uint32_t i = 0; i < p.moduleCount; ++i) {
        const char* b = (const char*)p.modules[i].base;
        DWORD size = *(const DWORD*)(b + *(const DWORD*)(b + 0x3C) + 24 + 56);
        if ((const char*)a >= b && (const char*)a < b + size) m->AllocationBase = (PVOID)b;
    }
    return sizeof(*m);
}
HANDLE GetProcessHeap() { return (HANDLE)0x4850; }
HANDLE HeapCreate(DWORD, SIZE_T, SIZE_T) { return GetProcessHeap(); }
BOOL HeapDestroy(HANDLE) { return TRUE; }
LPVOID HeapAlloc(HANDLE, DWORD flags, SIZE_T n) {
    void* p = heap_alloc(n);
    if (p && (flags & HEAP_ZERO_MEMORY)) memset(p, 0, n);
    return p;
}
BOOL HeapFree(HANDLE, DWORD, LPVOID p) {
    if (!p) return TRUE;
    Block* b = (Block*)p - 1;
    if (b->used != USED) return fail(ERROR_INVALID_PARAMETER);
    b->used = FREE;
    merge(b);
    for (Block* q = g_heap; q && q < b; q = q->next) if (q->next == b) { if (q->used == FREE) merge(q); break; }
    return TRUE;
}
SIZE_T HeapSize(HANDLE, DWORD, LPCVOID p) { return p ? ((const Block*)p - 1)->requested : (SIZE_T)-1; }
LPVOID HeapReAlloc(HANDLE h, DWORD flags, LPVOID p, SIZE_T n) {
    if (!p) return HeapAlloc(h, flags, n);
    Block* b = (Block*)p - 1;
    size_t old = b->requested;
    if (n <= b->size) {
        if (n > old && (flags & HEAP_ZERO_MEMORY)) memset((char*)p + old, 0, n - old);
        b->requested = n;
        return p;
    }
    void* q = HeapAlloc(h, flags, n);
    if (!q) return nullptr;
    memcpy(q, p, old);
    HeapFree(h, 0, p);
    return q;
}
HGLOBAL GlobalAlloc(UINT f, SIZE_T n) { return HeapAlloc(nullptr, f & GMEM_ZEROINIT ? HEAP_ZERO_MEMORY : 0, n); }
HGLOBAL GlobalFree(HGLOBAL p) { return HeapFree(nullptr, 0, p) ? nullptr : p; }
LPVOID GlobalLock(HGLOBAL p) { return p; }
BOOL GlobalUnlock(HGLOBAL) { return TRUE; }
HLOCAL LocalAlloc(UINT f, SIZE_T n) { return GlobalAlloc(f, n); }
HLOCAL LocalFree(HLOCAL p) { return GlobalFree(p); }

// ---- Files and console ----
HANDLE GetStdHandle(DWORD n) {
    DWORD i = STD_INPUT_HANDLE - n;
    if (i > 2) { fail(ERROR_INVALID_HANDLE); return INVALID_HANDLE_VALUE; }
    return (HANDLE)(H_STD + i);
}
HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD, LPVOID, DWORD how, DWORD, HANDLE) {
    if (!name) { fail(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }
    if (ieq(name, "CONOUT$")) return (HANDLE)(H_STD + 1);
    if (ieq(name, "CONIN$")) return (HANDLE)H_STD;
    uint32_t f = 0;
    if (access & (GENERIC_READ | 0x10000000 | 1)) f |= OPEN_READ;
    if (access & (GENERIC_WRITE | 0x10000000 | 2)) f |= OPEN_WRITE;
    if ((access & FILE_APPEND_DATA) && !(f & OPEN_WRITE)) f |= OPEN_WRITE | OPEN_APPEND;
    static DirEntry e;
    bool existed = sys(SYS_STAT, name, &e) == 0;
    switch (how) {
        case CREATE_NEW: f |= OPEN_CREATE | OPEN_EXCLUSIVE; break;
        case CREATE_ALWAYS: f |= OPEN_CREATE | OPEN_TRUNCATE; break;
        case OPEN_EXISTING: break;
        case OPEN_ALWAYS: f |= OPEN_CREATE; break;
        case TRUNCATE_EXISTING: f |= OPEN_TRUNCATE; break;
        default: fail(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE;
    }
    int64_t h = sys(SYS_OPEN, name, f);
    if (!ok(h)) return INVALID_HANDLE_VALUE;
    last_error() = existed && (how == CREATE_ALWAYS || how == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : 0;
    return (HANDLE)(H_FILE + (uintptr_t)h * 4);
}
BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD done, LPVOID) {
    if (done) *done = 0;
    int64_t r = is_std(h) ? sys(SYS_CONSOLE_WRITE, buf, n) : is_file(h) ? sys(SYS_WRITE, file_no(h), buf, n) : -(int64_t)ST_BAD_HANDLE;
    if (!ok(r)) return FALSE;
    if (done) *done = (DWORD)r;
    return TRUE;
}
BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD done, LPVOID) {
    if (done) *done = 0;
    if (!n) return TRUE;
    int64_t r;
    if (is_std(h)) {
        // The console hands over whole lines; keep what the caller has no room for.
        static char line[520];
        static size_t have = 0, at = 0;
        if (at == have) { at = 0; int64_t got = sys(SYS_CONSOLE_READ, line, sizeof(line)); have = got > 0 ? (size_t)got : 0; }
        r = (int64_t)(have - at < n ? have - at : n);
        memcpy(buf, line + at, (size_t)r);
        at += (size_t)r;
    } else r = is_file(h) ? sys(SYS_READ, file_no(h), buf, n) : -(int64_t)ST_BAD_HANDLE;
    if (!ok(r)) return FALSE;
    if (done) *done = (DWORD)r;
    return TRUE;
}
BOOL WriteConsoleA(HANDLE h, LPCVOID b, DWORD n, LPDWORD d, LPVOID) { return is_std(h) ? WriteFile(h, b, n, d, nullptr) : fail(ERROR_INVALID_HANDLE); }
BOOL ReadConsoleA(HANDLE h, LPVOID b, DWORD n, LPDWORD d, LPVOID) { return is_std(h) ? ReadFile(h, b, n, d, nullptr) : fail(ERROR_INVALID_HANDLE); }
BOOL GetConsoleMode(HANDLE h, LPDWORD m) { if (!is_std(h)) return fail(ERROR_INVALID_HANDLE); *m = (uintptr_t)h == H_STD ? 7 : 3; return TRUE; }
BOOL SetConsoleMode(HANDLE h, DWORD) { return is_std(h) ? TRUE : fail(ERROR_INVALID_HANDLE); }
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER d, LARGE_INTEGER* out, DWORD how) {
    int64_t r = is_file(h) ? sys(SYS_SEEK, file_no(h), d.QuadPart, how) : -(int64_t)ST_BAD_HANDLE;
    if (!ok(r)) return FALSE;
    if (out) out->QuadPart = r;
    return TRUE;
}
DWORD SetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD how) {
    LARGE_INTEGER d, r;
    d.QuadPart = hi ? (LONGLONG)(((ULONGLONG)(DWORD)*hi << 32) | (DWORD)lo) : lo;
    if (!SetFilePointerEx(h, d, &r, how)) return (DWORD)-1;
    if (hi) *hi = r.HighPart;
    last_error() = 0;
    return r.LowPart;
}
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* out) {
    int64_t r = is_file(h) ? sys(SYS_SIZE, file_no(h)) : -(int64_t)ST_BAD_HANDLE;
    if (!ok(r)) return FALSE;
    out->QuadPart = r;
    return TRUE;
}
DWORD GetFileSize(HANDLE h, LPDWORD hi) {
    LARGE_INTEGER s;
    if (!GetFileSizeEx(h, &s)) return (DWORD)-1;
    if (hi) *hi = (DWORD)s.HighPart;
    return s.LowPart;
}
BOOL SetEndOfFile(HANDLE h) { return is_file(h) ? ok(sys(SYS_TRUNCATE, file_no(h))) : fail(ERROR_INVALID_HANDLE); }
BOOL FlushFileBuffers(HANDLE h) { return is_file(h) || is_std(h) ? TRUE : fail(ERROR_INVALID_HANDLE); }
DWORD GetFileType(HANDLE h) { if (is_std(h)) return FILE_TYPE_CHAR; if (is_file(h)) return FILE_TYPE_DISK; fail(ERROR_INVALID_HANDLE); return 0; }
BOOL CloseHandle(HANDLE h) {
    if (is_std(h) || is_proc(h)) return TRUE;
    return is_file(h) ? ok(sys(SYS_CLOSE, file_no(h))) : fail(ERROR_INVALID_HANDLE);
}
BOOL DeleteFileA(LPCSTR n) { return ok(sys(SYS_DELETE, n)); }
BOOL RemoveDirectoryA(LPCSTR n) { return ok(sys(SYS_DELETE, n)); }
BOOL CreateDirectoryA(LPCSTR n, LPVOID) {
    if (ok(sys(SYS_MKDIR, n))) return TRUE;
    if (last_error() == ST_EXISTS) last_error() = ERROR_ALREADY_EXISTS;
    return FALSE;
}
DWORD GetFileAttributesA(LPCSTR n) {
    static DirEntry e;
    if (!ok(sys(SYS_STAT, n, &e))) return INVALID_FILE_ATTRIBUTES;
    return e.isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
}
BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL failIfExists) {
    int64_t in = sys(SYS_OPEN, from, OPEN_READ);
    if (!ok(in)) return FALSE;
    int64_t out = sys(SYS_OPEN, to, OPEN_WRITE | OPEN_CREATE | (failIfExists ? OPEN_EXCLUSIVE : OPEN_TRUNCATE));
    bool good = ok(out);
    static char buf[16384];
    while (good) {
        int64_t n = sys(SYS_READ, in, buf, sizeof(buf));
        if (n <= 0) { good = ok(n); break; }
        good = ok(sys(SYS_WRITE, out, buf, n));
    }
    sys(SYS_CLOSE, in);
    if (out > 0 && !ok(sys(SYS_CLOSE, out))) good = false;
    return good;
}
BOOL MoveFileA(LPCSTR from, LPCSTR to) { return CopyFileA(from, to, TRUE) && DeleteFileA(from); }
DWORD GetCurrentDirectoryA(DWORD cap, LPSTR out) { return (DWORD)sys(SYS_GETCWD, out, cap); }
BOOL SetCurrentDirectoryA(LPCSTR d) { return ok(sys(SYS_CHDIR, d)); }
HANDLE FindFirstFileA(LPCSTR path, WIN32_FIND_DATAA* out) {
    FindState* st = (FindState*)halloc(sizeof(FindState));
    if (!st) return INVALID_HANDLE_VALUE;
    const char* name = path;
    for (const char* s = path; *s; ++s) if (*s == '\\' || *s == '/' || *s == ':') name = s + 1;
    size_t n = (size_t)(name - path);
    copy(st->dir, n ? path : ".", n ? (n + 1 < 260 ? n + 1 : 260) : 260);
    copy(st->pattern, ieq(name, "*.*") ? "*" : name, 260);
    if (find_step(st, out)) return st;
    if (last_error() == ERROR_NO_MORE_FILES) last_error() = ERROR_FILE_NOT_FOUND;
    hfree(st);
    return INVALID_HANDLE_VALUE;
}
BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA* out) { return find_step((FindState*)h, out); }
BOOL FindClose(HANDLE h) { hfree(h); return TRUE; }

// ---- Modules ----
HMODULE GetModuleHandleA(LPCSTR name) {
    const ProcInfo& p = proc();
    if (!name) return (HMODULE)p.exeBase;
    char full[64];
    copy(full, name, 32);
    bool dot = false;
    for (const char* s = full; *s; ++s) dot = dot || *s == '.';
    if (!dot) copy(full + len(full), ".dll", 8);
    for (uint32_t i = 0; i < p.moduleCount; ++i) if (ieq(p.modules[i].name, full)) return (HMODULE)p.modules[i].base;
    fail(ERROR_MOD_NOT_FOUND);
    return nullptr;
}
HMODULE LoadLibraryA(LPCSTR name) {
    if (HMODULE m = GetModuleHandleA(name)) return m;
    uint32_t before = proc().moduleCount;
    uint64_t base = (uint64_t)sys(SYS_LOAD_MODULE, name);
    if (!base) { fail(ERROR_MOD_NOT_FOUND); return nullptr; }
    typedef BOOL (*DllMain)(HMODULE, DWORD, LPVOID);
    for (uint32_t i = before; i < proc().moduleCount; ++i) {
        const ModuleInfo& m = proc().modules[i];
        init_tls(m.base, i);
        if (m.entry) ((DllMain)m.entry)((HMODULE)m.base, 1, nullptr);
    }
    return (HMODULE)base;
}
HMODULE LoadLibraryExA(LPCSTR name, HANDLE, DWORD) { return LoadLibraryA(name); }
BOOL FreeLibrary(HMODULE) { return TRUE; } // modules stay loaded until the process ends
FARPROC GetProcAddress(HMODULE mod, LPCSTR name) {
    uint64_t base = mod ? (uint64_t)mod : proc().exeBase;
    const DWORD* d = pe_dir(base, 0);
    if (d) {
        const DWORD* e = (const DWORD*)(base + d[0]);
        const DWORD* funcs = (const DWORD*)(base + e[7]);
        const DWORD* names = (const DWORD*)(base + e[8]);
        const WORD* ords = (const WORD*)(base + e[9]);
        DWORD index = (DWORD)-1;
        if ((uintptr_t)name < 0x10000) index = (DWORD)(uintptr_t)name - e[4];
        else for (DWORD i = 0; i < e[6]; ++i) {
            const char* a = (const char*)(base + names[i]);
            const char* b = name;
            while (*a && *a == *b) { ++a; ++b; }
            if (*a == *b) { index = ords[i]; break; }
        }
        if (index < e[5] && funcs[index]) return (FARPROC)(base + funcs[index]);
    }
    fail(ERROR_PROC_NOT_FOUND);
    return nullptr;
}
DWORD GetModuleFileNameA(HMODULE m, LPSTR out, DWORD cap) {
    const ProcInfo& p = proc();
    char path[300];
    copy(path, p.exePath, sizeof(path));
    if (m && (uint64_t)m != p.exeBase) {
        for (uint32_t i = 1; i < p.moduleCount; ++i) if (p.modules[i].base == (uint64_t)m) {
            copy(path, "C:\\Windows\\System32\\", sizeof(path));
            copy(path + len(path), p.modules[i].name, 32);
        }
    }
    copy(out, path, cap);
    return (DWORD)len(out);
}
LPSTR GetCommandLineA() { return g_cmdLine; }
void GetStartupInfoA(STARTUPINFOA* s) {
    memset(s, 0, sizeof(*s));
    s->cb = sizeof(*s);
    s->wShowWindow = SW_SHOWNORMAL;
    s->hStdInput = (HANDLE)H_STD;
    s->hStdOutput = (HANDLE)(H_STD + 1);
    s->hStdError = (HANDLE)(H_STD + 2);
}
DWORD GetEnvironmentVariableA(LPCSTR, LPSTR, DWORD) { fail(203); return 0; } // ERROR_ENVVAR_NOT_FOUND

// ---- Processes ----
BOOL CreateProcessA(LPCSTR app, LPSTR cmd, LPVOID, LPVOID, BOOL, DWORD, LPVOID, LPCSTR, STARTUPINFOA*, PROCESS_INFORMATION* out) {
    int64_t pid = sys(SYS_SPAWN, cmd ? cmd : app);
    if (!pid) return fail(ERROR_FILE_NOT_FOUND);
    *out = { (HANDLE)(H_PROC + (uintptr_t)pid), (HANDLE)(H_PROC + (uintptr_t)pid), (DWORD)pid, (DWORD)pid };
    return TRUE;
}
namespace { struct Exited { uint64_t pid; DWORD code; } g_exited[16]; int g_exitedNext = 0; }
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    if (!is_proc(h)) { fail(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
    uint64_t pid = (uintptr_t)h - H_PROC;
    for (const Exited& e : g_exited) if (e.pid == pid) return WAIT_OBJECT_0;
    DWORD code = 0;
    int64_t r = sys(SYS_WAIT, pid, ms, &code);
    if (r == 0) return WAIT_TIMEOUT;
    if (!ok(r)) return WAIT_FAILED;
    g_exited[g_exitedNext++ % 16] = { pid, code };
    return WAIT_OBJECT_0;
}
BOOL GetExitCodeProcess(HANDLE h, LPDWORD code) {
    if (WaitForSingleObject(h, 0) == WAIT_TIMEOUT) { *code = STILL_ACTIVE; return TRUE; }
    for (const Exited& e : g_exited) if (is_proc(h) && e.pid == (uintptr_t)h - H_PROC) { *code = e.code; return TRUE; }
    return fail(ERROR_INVALID_HANDLE);
}
BOOL TerminateProcess(HANDLE h, UINT code) {
    if (h == GetCurrentProcess()) ExitProcess(code);
    return is_proc(h) && sys(SYS_KILL, (uintptr_t)h - H_PROC) ? TRUE : fail(ERROR_INVALID_HANDLE);
}
HANDLE CreateThread(LPVOID, SIZE_T, LPVOID, LPVOID, DWORD, LPDWORD) { fail(ERROR_CALL_NOT_IMPLEMENTED); return nullptr; }

// ---- Synchronisation: a process has one thread, so nothing can contend ----
void InitializeCriticalSection(CRITICAL_SECTION* c) { memset(c, 0, sizeof(*c)); c->LockCount = -1; }
BOOL InitializeCriticalSectionAndSpinCount(CRITICAL_SECTION* c, DWORD) { InitializeCriticalSection(c); return TRUE; }
void EnterCriticalSection(CRITICAL_SECTION* c) { ++c->RecursionCount; }
BOOL TryEnterCriticalSection(CRITICAL_SECTION* c) { ++c->RecursionCount; return TRUE; }
void LeaveCriticalSection(CRITICAL_SECTION* c) { --c->RecursionCount; }
void DeleteCriticalSection(CRITICAL_SECTION*) {}
void InitializeConditionVariable(void** v) { *v = nullptr; }
void WakeConditionVariable(void**) {}
void WakeAllConditionVariable(void**) {}
BOOL SleepConditionVariableCS(void**, CRITICAL_SECTION*, DWORD ms) { // no other thread exists to wake us
    Sleep(ms);
    return fail(1460); // ERROR_TIMEOUT
}
DWORD GetThreadId(HANDLE) { return proc().pid; }
DWORD TlsAlloc() {
    for (DWORD i = 0; i < 64; ++i) if (!(g_tlsUsed >> i & 1)) { g_tlsUsed |= 1ULL << i; g_tlsSlots[i] = nullptr; return i; }
    return (DWORD)-1;
}
BOOL TlsFree(DWORD i) { if (i >= 64) return fail(ERROR_INVALID_PARAMETER); g_tlsUsed &= ~(1ULL << i); return TRUE; }
LPVOID TlsGetValue(DWORD i) { if (i >= 64) { fail(ERROR_INVALID_PARAMETER); return nullptr; } last_error() = 0; return g_tlsSlots[i]; }
BOOL TlsSetValue(DWORD i, LPVOID v) { if (i >= 64) return fail(ERROR_INVALID_PARAMETER); g_tlsSlots[i] = v; return TRUE; }

// ---- Exceptions and debugging ----
// Hardware faults end the process in the kernel; filters are accepted but not run.
LPVOID SetUnhandledExceptionFilter(LPVOID f) { static LPVOID cur; LPVOID old = cur; cur = f; return old; }
LONG UnhandledExceptionFilter(LPVOID) { return 1; }
[[noreturn]] void RaiseException(DWORD code, DWORD, DWORD, const ULONG_PTR*) {
    static const char text[] = "This program raised an exception. Exception handling is not available here yet.\n";
    sys(SYS_CONSOLE_WRITE, text, sizeof(text) - 1);
    ExitProcess(code);
}
// Unwind queries report "no function data"; an actual unwind ends the program.
void RtlCaptureContext(void* c) { memset(c, 0, 1232); }
void* RtlLookupFunctionEntry(DWORD64, DWORD64* base, void*) { if (base) *base = 0; return nullptr; }
void* RtlVirtualUnwind(DWORD, DWORD64, DWORD64, void*, void*, void**, DWORD64*, void*) { return nullptr; }
[[noreturn]] void RtlUnwindEx(void*, void*, void*, void*, void*, void*) { RaiseException(0xC0000025, 0, 0, nullptr); }
DWORD FormatMessageA(DWORD flags, LPCVOID, DWORD id, DWORD, LPSTR out, DWORD cap, __builtin_va_list*) {
    const char* t = "The operation failed.";
    switch (id) {
        case 0: t = "The operation completed successfully."; break;
        case 2: t = "The system cannot find the file specified."; break;
        case 3: t = "The system cannot find the path specified."; break;
        case 5: t = "Access is denied."; break;
        case 6: t = "The handle is invalid."; break;
        case 8: t = "Not enough memory is available."; break;
        case 87: t = "The parameter is incorrect."; break;
        case 112: t = "There is not enough space on the disk."; break;
        case 126: t = "The specified module could not be found."; break;
        case 127: t = "The specified procedure could not be found."; break;
        default: break;
    }
    if (flags & 0x100) { // FORMAT_MESSAGE_ALLOCATE_BUFFER: `out` points at the pointer to fill
        char* p = (char*)heap_alloc(len(t) + 1);
        if (!p) return 0;
        copy(p, t, len(t) + 1);
        *(char**)out = p;
        return (DWORD)len(p);
    }
    copy(out, t, cap);
    return (DWORD)len(out);
}
BOOL IsDebuggerPresent() { return FALSE; }
void OutputDebugStringA(LPCSTR s) { sys(SYS_CONSOLE_WRITE, s, len(s)); }

// ---- Strings ----
int lstrlenA(LPCSTR s) { return s ? (int)len(s) : 0; }
LPSTR lstrcpyA(LPSTR d, LPCSTR s) { memcpy(d, s, len(s) + 1); return d; }
LPSTR lstrcatA(LPSTR d, LPCSTR s) { lstrcpyA(d + len(d), s); return d; }
int lstrcmpA(LPCSTR a, LPCSTR b) { while (*a && *a == *b) { ++a; ++b; } return (BYTE)*a - (BYTE)*b; }
int lstrcmpiA(LPCSTR a, LPCSTR b) { while (*a && lower(*a) == lower(*b)) { ++a; ++b; } return (BYTE)lower(*a) - (BYTE)lower(*b); }
BOOL IsDBCSLeadByteEx(UINT, BYTE) { return FALSE; }
int MultiByteToWideChar(UINT, DWORD, LPCSTR s, int n, WCHAR* d, int cap) { // UTF-8
    if (n < 0) n = (int)len(s) + 1;
    int out = 0;
    for (int i = 0; i < n;) {
        BYTE c = (BYTE)s[i++];
        uint32_t u = c;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) u = c & (0x3F >> more);
        while (more-- && i < n) u = (u << 6) | ((BYTE)s[i++] & 0x3F);
        int need = u > 0xFFFF ? 2 : 1;
        if (cap) {
            if (out + need > cap) { fail(ERROR_INSUFFICIENT_BUFFER); return 0; }
            if (need == 2) { u -= 0x10000; d[out] = (WCHAR)(0xD800 | (u >> 10)); d[out + 1] = (WCHAR)(0xDC00 | (u & 0x3FF)); }
            else d[out] = (WCHAR)u;
        }
        out += need;
    }
    return out;
}
int WideCharToMultiByte(UINT, DWORD, const WCHAR* s, int n, LPSTR d, int cap, LPCSTR, LPBOOL) {
    if (n < 0) { n = 0; while (s[n]) ++n; ++n; }
    int out = 0;
    for (int i = 0; i < n; ++i) {
        uint32_t u = s[i];
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < n) u = 0x10000 + ((u & 0x3FF) << 10) + (s[++i] & 0x3FF);
        int need = u < 0x80 ? 1 : u < 0x800 ? 2 : u < 0x10000 ? 3 : 4;
        if (cap) {
            if (out + need > cap) { fail(ERROR_INSUFFICIENT_BUFFER); return 0; }
            for (int k = need - 1; k > 0; --k, u >>= 6) d[out + k] = (char)(0x80 | (u & 0x3F));
            d[out] = (char)(need == 1 ? u : (0xF00 >> need & 0xFF) | u);
        }
        out += need;
    }
    return out;
}

HMODULE GetModuleHandleW(const WCHAR* n) { char a[64]; if (!n) return GetModuleHandleA(nullptr); WideCharToMultiByte(0, 0, n, -1, a, 64, nullptr, nullptr); return GetModuleHandleA(a); }
HMODULE LoadLibraryW(const WCHAR* n) { char a[64]; WideCharToMultiByte(0, 0, n, -1, a, 64, nullptr, nullptr); return LoadLibraryA(a); }

// ---- Version 0.1 programs: the original BriansOS calls ----
void WriteConsoleText(const char* s) { sys(SYS_CONSOLE_WRITE, s, len(s)); }
uint64_t GetSystemTicks() { return (uint64_t)sys(SYS_TICKS); }
void SleepTicks(uint32_t t) { sys(SYS_SLEEP, (uint64_t)t * 10); }
namespace {
void disk_path(char out[80], const char* name) { copy(out, "D:\\", 80); copy(out + 3, name, 70); }
}
uint32_t ReadFat32File(const char* name, void* buf, uint32_t cap) {
    char p[80];
    disk_path(p, name);
    int64_t h = sys(SYS_OPEN, p, OPEN_READ);
    if (h < 0) return 0;
    int64_t n = sys(SYS_SIZE, h) <= cap ? sys(SYS_READ, h, buf, cap) : 0;
    sys(SYS_CLOSE, h);
    return n > 0 ? (uint32_t)n : 0;
}
uint32_t WriteFat32File(const char* name, const void* buf, uint32_t n) {
    char p[80];
    disk_path(p, name);
    int64_t h = sys(SYS_OPEN, p, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    if (h < 0) return 0;
    bool good = sys(SYS_WRITE, h, buf, n) == (int64_t)n;
    return sys(SYS_CLOSE, h) == 0 && good;
}
uint32_t DnsLookupHost(const char* host, uint8_t ip[4]) { return (uint32_t)sys(SYS_DNS, host, ip); }
int64_t HttpGet(const char* url, void* buf, uint64_t cap) { return sys(SYS_HTTP_GET, url, buf, cap); }
uint32_t HttpGetHost(const char* host) {
    static char body[4001];
    int64_t n = HttpGet(host, body, 4000);
    if (n < 0) return 0;
    sys(SYS_CONSOLE_WRITE, body, n < 4000 ? n : 4000);
    return 1;
}
uint32_t CreateUserWindow(const char* title, uint32_t w, uint32_t h) {
    uint32_t id = (uint32_t)sys(SYS_WIN_CREATE, title, -1, -1, w, h);
    if (id) {
        draw((HWND)(uintptr_t)id, DRAW_RECT, 0, 0, (int)w, (int)h, 0xFF0F172A);
        sys(SYS_WIN_SET, id, WINSET_SHOW, 1);
    }
    return id;
}
void DrawWindowText(uint32_t id, uint32_t x, uint32_t y, const char* s, uint32_t color) {
    draw((HWND)(uintptr_t)id, DRAW_TEXT, (int)x + 12, (int)y + 8, 0, 0, color, 0xFF0F172A, DRAW_OPAQUE, s, len(s));
}
void FillWindowRect(uint32_t id, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    draw((HWND)(uintptr_t)id, DRAW_RECT, (int)x + 12, (int)y + 8, (int)w, (int)h, color);
}

} // extern "C"
