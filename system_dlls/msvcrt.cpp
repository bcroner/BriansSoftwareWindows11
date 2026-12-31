// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brsys.hpp"
#include "format.hpp"

using namespace br;
typedef __builtin_va_list va_list;

extern "C" {
void* memset(void*, int, size_t);
void* memcpy(void*, const void*, size_t);
void* memmove(void*, const void*, size_t);
[[noreturn]] void exit(int);
int fflush(struct File*);
}

// The layout MinGW's headers expect: programs index an array of these.
struct File { char* ptr; int cnt; char* base; int flag, fd, charbuf, bufsiz; char* tmpname; };

namespace {

enum : int { F_READ = 1, F_WRITE = 2, F_EOF = 16, F_ERR = 32, F_USED = 128, F_TEXT = 256 };
constexpr int MAX_FILES = 24;
constexpr size_t BUF = 4096;

struct Stream { HANDLE h; char* buf; size_t len, at; int unget; bool writing; };
File   g_files[MAX_FILES];
Stream g_streams[MAX_FILES];
int    g_errno = 0;

void init_std() {
    static bool done = false;
    if (done) return;
    done = true;
    for (int i = 0; i < 3; ++i) {
        g_files[i].flag = (i ? F_WRITE : F_READ) | F_USED | F_TEXT;
        g_files[i].fd = i;
        g_streams[i].h = GetStdHandle(STD_INPUT_HANDLE - (DWORD)i);
        g_streams[i].unget = -1;
    }
}
Stream& st(File* f) { return g_streams[f - g_files]; }
int set_errno(DWORD e) {
    g_errno = e == 2 || e == 3 ? 2 : e == 5 ? 13 : e == 80 || e == 183 ? 17 : e == 8 ? 12 : e == 4 ? 24 : e == 112 ? 28 : e == 6 ? 9 : 22;
    return -1;
}

bool raw_write(File* f, const char* p, size_t n) {
    DWORD done;
    if (WriteFile(st(f).h, p, (DWORD)n, &done, nullptr) && done == n) return true;
    set_errno(GetLastError());
    f->flag |= F_ERR;
    return false;
}
bool flush_out(File* f) {
    Stream& s = st(f);
    if (!s.writing || !s.len) { s.writing = false; return true; }
    size_t n = s.len;
    s.len = 0;
    s.writing = false;
    return raw_write(f, s.buf, n);
}
// Drops read-ahead so the file position matches what the program has consumed.
void drop_input(File* f) {
    Stream& s = st(f);
    if (!s.writing && s.at < s.len) SetFilePointer(s.h, (LONG)s.at - (LONG)s.len, nullptr, FILE_CURRENT);
    if (!s.writing) s.at = s.len = 0;
    s.unget = -1;
}

size_t put_bytes(File* f, const char* p, size_t n) {
    init_std();
    if (!(f->flag & F_WRITE)) { f->flag |= F_ERR; return 0; }
    Stream& s = st(f);
    if (f->fd == 2) return raw_write(f, p, n) ? n : 0; // stderr is never buffered
    if (!s.writing) { drop_input(f); s.writing = true; }
    if (!s.buf && !(s.buf = (char*)halloc(BUF))) return 0;
    for (size_t i = 0; i < n; ++i) {
        // Text files store line ends as CR LF. The console needs no translation.
        if (p[i] == '\n' && (f->flag & F_TEXT) && f->fd > 2) {
            if (s.len == BUF && !flush_out(f)) return i;
            s.writing = true;
            s.buf[s.len++] = '\r';
        }
        if (s.len == BUF && !flush_out(f)) return i;
        s.writing = true;
        s.buf[s.len++] = p[i];
        if (p[i] == '\n' && f->fd == 1 && !flush_out(f)) return i;
        s.writing = true;
    }
    return n;
}

int get_byte(File* f) {
    init_std();
    Stream& s = st(f);
    if (s.unget >= 0) { int c = s.unget; s.unget = -1; return c; }
    if (!(f->flag & F_READ)) { f->flag |= F_ERR; return -1; }
    if (s.writing) flush_out(f);
    for (;;) {
        if (s.at == s.len) {
            if (f->fd == 0) fflush(&g_files[1]); // show the prompt first
            if (!s.buf && !(s.buf = (char*)halloc(BUF))) return -1;
            DWORD n = 0;
            s.at = s.len = 0;
            if (!ReadFile(s.h, s.buf, BUF, &n, nullptr)) { set_errno(GetLastError()); f->flag |= F_ERR; return -1; }
            if (!n) { f->flag |= F_EOF; return -1; }
            s.len = n;
        }
        unsigned char c = (unsigned char)s.buf[s.at++];
        if (f->fd == 0 && c == 26) { f->flag |= F_EOF; return -1; } // Ctrl+Z ends console input
        if (c == '\r' && (f->flag & F_TEXT)) {
            if (s.at < s.len ? s.buf[s.at] == '\n' : f->fd > 2) continue;
        }
        return c;
    }
}

int emit(File* f, const char* fmt, va_list ap) {
    Sink s{ [](Sink* k, const char* p, size_t n) { put_bytes((File*)k->file, p, n); }, nullptr, nullptr, f };
    return format(s, fmt, ap);
}

// ---- Number parsing ----
bool space(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int digit(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'z' ? (c | 32) - 'a' + 10 : 99; }

uint64_t parse_int(const char* s, char** end, int base, bool isSigned, uint64_t max) {
    const char* p = s;
    while (space(*p)) ++p;
    bool neg = *p == '-';
    if (*p == '-' || *p == '+') ++p;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] | 32) == 'x' && digit(p[2]) < 16) { p += 2; base = 16; }
    if (base == 0) base = *p == '0' ? 8 : 10;
    uint64_t v = 0, limit = isSigned ? (neg ? max / 2 + 1 : max / 2) : max;
    bool any = false, over = false;
    for (; digit(*p) < base; ++p, any = true) {
        unsigned __int128 t = (unsigned __int128)v * (unsigned)base + (unsigned)digit(*p);
        if (t > limit) over = true; else v = (uint64_t)t;
    }
    if (end) *end = (char*)(any ? p : s);
    if (over) { g_errno = 34; return isSigned && neg ? 0 - limit : limit; } // ERANGE
    return neg ? 0 - v : v;
}

double parse_double(const char* s, char** end) {
    const char* p = s;
    while (space(*p)) ++p;
    bool neg = *p == '-';
    if (*p == '-' || *p == '+') ++p;
    auto word = [&](const char* w) { size_t i = 0; while (w[i] && lower(p[i]) == w[i]) ++i; return !w[i] ? i : 0; };
    double v = 0;
    bool any = false;
    if (size_t n = word("infinity") ? 8 : word("inf")) { v = __builtin_inf(); p += n; any = true; }
    else if (word("nan")) { v = __builtin_nan(""); p += 3; any = true; }
    else {
        uint64_t m = 0;
        int e = 0;
        bool dot = false;
        for (;; ++p) {
            if (*p == '.' && !dot) { dot = true; continue; }
            if (*p < '0' || *p > '9') break;
            any = true;
            if (m < 100000000000000000ULL) { m = m * 10 + (uint64_t)(*p - '0'); if (dot) --e; }
            else if (!dot) ++e;
        }
        if (any && (*p | 32) == 'e') {
            const char* q = p + 1;
            bool en = *q == '-';
            if (*q == '-' || *q == '+') ++q;
            if (*q >= '0' && *q <= '9') {
                int x = 0;
                for (; *q >= '0' && *q <= '9'; ++q) if (x < 10000) x = x * 10 + (*q - '0');
                e += en ? -x : x;
                p = q;
            }
        }
        // x87 extended precision keeps the scaling error below a double's last bit
        // in all but pathological cases.
        if (m && e > 400) v = __builtin_inf();
        else if (m && e > -400) {
            unsigned n = (unsigned)(e < 0 ? -e : e);
            static const int ten = 10;
            asm volatile("fildll %2\n fld1\n fildl %3\n" // value, power, 10^(2^k)
                         "1: testl $1, %1\n jz 2f\n fmul %%st(0), %%st(1)\n"
                         "2: fmul %%st(0), %%st(0)\n shrl $1, %1\n jnz 1b\n fstp %%st(0)\n"
                         "testl %4, %4\n js 3f\n fmulp\n jmp 4f\n"
                         "3: fdivrp %%st(0), %%st(1)\n 4: fstpl %0"
                         : "=m"(v), "+r"(n) : "m"(m), "m"(ten), "r"(e) : "st", "st(1)", "st(2)", "cc");
        }
    }
    if (end) *end = (char*)(any ? p : s);
    return neg ? -v : v;
}

// ---- scanf ----
struct Reader { File* f; const char* s; int count; int get() { ++count; if (f) return get_byte(f); return *s ? (unsigned char)*s++ : -1; }
    void back(int c) { --count; if (c < 0) return; if (f) st(f).unget = c; else --s; } };

int scan(Reader r, const char* p, va_list ap) {
    int done = 0;
    for (; *p; ++p) {
        if (space(*p)) { int c; do c = r.get(); while (space(c)); r.back(c); continue; }
        if (*p != '%' || *++p == '%') { int c = r.get(); if (*p == '%') while (space(c)) c = r.get(); if (c != (unsigned char)*p) { r.back(c); return done || c >= 0 ? done : -1; } continue; }
        bool skip = *p == '*';
        if (skip) ++p;
        int width = 0;
        while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        int size = 4;
        if (p[0] == 'I' && p[1] == '6' && p[2] == '4') { size = 8; p += 3; }
        else if (p[0] == 'l' && p[1] == 'l') { size = 8; p += 2; }
        else if (p[0] == 'h' && p[1] == 'h') { size = 1; p += 2; }
        else if (*p == 'h') { size = 2; ++p; }
        else if (*p == 'z' || *p == 'j' || *p == 't') { size = 8; ++p; }
        else if (*p == 'l') { size = (p[1] | 32) == 'f' || (p[1] | 32) == 'g' || (p[1] | 32) == 'e' ? 8 : 4; ++p; }
        char c = *p;
        if (c == 'n') { if (!skip) *__builtin_va_arg(ap, int*) = r.count; continue; }
        int ch = r.get();
        if (c != 'c' && c != '[') while (space(ch)) ch = r.get();
        if (ch < 0) return done ? done : -1;
        if (c == 'c' || c == 's' || c == '[') {
            bool set[256] = {}, invert = false;
            if (c == '[') {
                ++p;
                if (*p == '^') { invert = true; ++p; }
                const char* first = p;
                for (; *p && (*p != ']' || p == first); ++p) {
                    if (p[1] == '-' && p[2] && p[2] != ']') { for (int k = (unsigned char)*p; k <= (unsigned char)p[2]; ++k) set[k] = true; p += 2; }
                    else set[(unsigned char)*p] = true;
                }
                if (!*p) return done;
            }
            if (!width) width = c == 'c' ? 1 : 0x7FFFFFFF;
            char* out = skip ? nullptr : __builtin_va_arg(ap, char*);
            int n = 0;
            while (ch >= 0 && n < width && (c == 'c' || (c == 's' ? !space(ch) : set[ch] != invert))) { if (out) out[n] = (char)ch; ++n; if (n < width) ch = r.get(); else ch = -2; }
            if (ch >= 0) r.back(ch); else if (ch == -1) --r.count;
            if (!n || (c == 'c' && n < width)) return done;
            if (out && c != 'c') out[n] = 0;
            if (!skip) ++done;
            continue;
        }
        // Numbers: collect the longest plausible text, then convert it.
        char t[128];
        int n = 0;
        bool real = c == 'f' || c == 'g' || c == 'e' || c == 'F' || c == 'G' || c == 'E';
        int base = c == 'd' || c == 'u' ? 10 : c == 'x' || c == 'X' || c == 'p' ? 16 : c == 'o' ? 8 : 0;
        if (!width || width > 127) width = 127;
        auto fits = [&](int k) {
            if (k == '-' || k == '+') return n == 0 || (real && (t[n - 1] | 32) == 'e');
            if (real) return (k >= '0' && k <= '9') || k == '.' || (k | 32) == 'e' || (k | 32) == 'n' || (k | 32) == 'i' || (k | 32) == 'f' || (k | 32) == 'a';
            if ((k | 32) == 'x') return (base == 16 || base == 0) && n > 0 && t[n - 1] == '0' && n <= 2;
            return digit(k) < (base ? base : 16);
        };
        while (ch >= 0 && n < width && fits(ch)) { t[n++] = (char)ch; ch = n < width ? r.get() : -2; }
        if (ch >= 0) r.back(ch); else if (ch == -1) --r.count;
        t[n] = 0;
        char* stop;
        if (real) {
            double v = parse_double(t, &stop);
            if (stop == t) return done;
            if (!skip) { if (size == 8) *__builtin_va_arg(ap, double*) = v; else *__builtin_va_arg(ap, float*) = (float)v; ++done; }
        } else {
            uint64_t v = parse_int(t, &stop, base, false, ~0ULL);
            if (stop == t) return done;
            if (!skip) {
                void* o = __builtin_va_arg(ap, void*);
                if (c == 'p') size = 8;
                if (size == 8) *(uint64_t*)o = v; else if (size == 2) *(uint16_t*)o = (uint16_t)v; else if (size == 1) *(uint8_t*)o = (uint8_t)v; else *(uint32_t*)o = (uint32_t)v;
                ++done;
            }
        }
    }
    return done;
}

typedef void (*Fn)();
Fn     g_atexit[64];
int    g_atexitCount = 0;
char*  g_argv[65];
int    g_argc = -1;
char*  g_env[1] = { nullptr };
char** g_envp = g_env;
unsigned g_seed = 1;

// The Microsoft rules: backslashes are literal unless they precede a quote.
void build_args() {
    if (g_argc >= 0) return;
    const char* s = GetCommandLineA();
    char* out = (char*)halloc(len(s) * 2 + 2);
    g_argc = 0;
    while (out && *s && g_argc < 64) {
        while (*s == ' ' || *s == '\t') ++s;
        if (!*s) break;
        g_argv[g_argc++] = out;
        bool quoted = false;
        while (*s && (quoted || (*s != ' ' && *s != '\t'))) {
            size_t slashes = 0;
            while (*s == '\\') { ++slashes; ++s; }
            if (*s == '"') {
                for (size_t i = 0; i < slashes / 2; ++i) *out++ = '\\';
                if (slashes & 1) *out++ = '"'; else quoted = !quoted;
                ++s;
            } else {
                while (slashes--) *out++ = '\\';
                if (*s && (quoted || (*s != ' ' && *s != '\t'))) *out++ = *s++;
            }
        }
        *out++ = 0;
    }
    g_argv[g_argc] = nullptr;
}

struct Tm { int sec, min, hour, mday, mon, year, wday, yday, isdst; };
Tm g_tm;
int64_t days_from_civil(int64_t y, int m, int d) { if (m <= 2) { --y; m += 12; } return 365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 1 - 719468; }

double x87_pow(double x, double y) {
    double r;
    asm volatile("fldl %2\n fldl %1\n fyl2x\n fld %%st(0)\n frndint\n fsubr %%st(0), %%st(1)\n fxch\n f2xm1\n fld1\n faddp\n fscale\n fstp %%st(1)\n fstpl %0"
                 : "=m"(r) : "m"(x), "m"(y) : "st", "st(1)", "st(2)");
    return r;
}

} // namespace

extern "C" {

// ---- Start-up ----
void __set_app_type(int) {}
int _commode = 0, _fmode = 0;
int* __p__commode() { return &_commode; }
int* __p__fmode() { return &_fmode; }
char** __initenv = g_env;
char* _acmdln = nullptr;
char** _acmdln_ptr() { _acmdln = GetCommandLineA(); return &_acmdln; }
char*** __p___initenv() { return &g_envp; }
char** __p__acmdln() { return _acmdln_ptr(); }
int __getmainargs(int* argc, char*** argv, char*** env, int, void*) {
    build_args();
    init_std();
    _acmdln = GetCommandLineA();
    *argc = g_argc;
    *argv = g_argv;
    *env = g_env;
    return 0;
}
int* __p___argc() { build_args(); return &g_argc; }
char*** __p___argv() { static char** v = g_argv; build_args(); return &v; }
void _initterm(Fn* a, Fn* b) { for (; a < b; ++a) if (*a) (*a)(); }
int _initterm_e(int (**a)(), int (**b)()) { for (; a < b; ++a) if (*a) if (int r = (*a)()) return r; return 0; }
void __setusermatherr(void*) {}
int atexit(Fn f) { if (g_atexitCount == 64) return -1; g_atexit[g_atexitCount++] = f; return 0; }
Fn _onexit(Fn f) { return atexit(f) == 0 ? f : nullptr; }
void _cexit() {
    while (g_atexitCount) g_atexit[--g_atexitCount]();
    for (int i = 0; i < MAX_FILES; ++i) if (g_files[i].flag & F_USED) flush_out(&g_files[i]);
}
[[noreturn]] void _exit(int code) { ExitProcess((UINT)code); }
[[noreturn]] void exit(int code) { _cexit(); _exit(code); }
[[noreturn]] void abort() { put_bytes(&g_files[2], "Program aborted.\n", 17); _exit(3); }
[[noreturn]] void _amsg_exit(int n) { char b[] = "Runtime error 00\n"; b[14] = (char)('0' + n / 10 % 10); b[15] = (char)('0' + n % 10); put_bytes(&g_files[2], b, 17); _exit(255); }
[[noreturn]] void _assert(const char* e, const char* f, unsigned line);
int __C_specific_handler(void*, void*, void*, void*) { return 1; } // structured exceptions are not dispatched to programs
Fn signal(int, Fn) { return nullptr; }
int raise(int) { abort(); }
int _XcptFilter(unsigned, void*) { return 1; }
void _lock(int) {}
void _unlock(int) {}
int* _errno() { return &g_errno; }
char* getenv(const char*) { return nullptr; }
int system(const char* cmd) { return cmd ? -1 : 0; }

// ---- Heap ----
void* malloc(size_t n) { void* p = HeapAlloc(GetProcessHeap(), 0, n); if (!p) g_errno = 12; return p; }
void free(void* p) { HeapFree(GetProcessHeap(), 0, p); }
void* calloc(size_t a, size_t b) {
    if (b && a > ~(size_t)0 / b) { g_errno = 12; return nullptr; }
    void* p = malloc(a * b);
    return p ? memset(p, 0, a * b) : nullptr;
}
void* realloc(void* p, size_t n) { if (p && !n) { free(p); return nullptr; } void* q = HeapReAlloc(GetProcessHeap(), 0, p, n); if (!q) g_errno = 12; return q; }
size_t _msize(void* p) { return HeapSize(GetProcessHeap(), 0, p); }

// ---- Strings ----
size_t strlen(const char* s) { return len(s); }
size_t strnlen(const char* s, size_t n) { size_t i = 0; while (i < n && s[i]) ++i; return i; }
char* strcpy(char* d, const char* s) { memcpy(d, s, len(s) + 1); return d; }
char* strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; ++i) d[i] = s[i]; for (; i < n; ++i) d[i] = 0; return d; }
char* strcat(char* d, const char* s) { strcpy(d + len(d), s); return d; }
char* strncat(char* d, const char* s, size_t n) { char* e = d + len(d); while (n-- && *s) *e++ = *s++; *e = 0; return d; }
int strcmp(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return (BYTE)*a - (BYTE)*b; }
int strncmp(const char* a, const char* b, size_t n) { for (; n; --n, ++a, ++b) if (*a != *b || !*a) return (BYTE)*a - (BYTE)*b; return 0; }
int _stricmp(const char* a, const char* b) { while (*a && lower(*a) == lower(*b)) { ++a; ++b; } return (BYTE)lower(*a) - (BYTE)lower(*b); }
int _strnicmp(const char* a, const char* b, size_t n) { for (; n; --n, ++a, ++b) if (lower(*a) != lower(*b) || !*a) return (BYTE)lower(*a) - (BYTE)lower(*b); return 0; }
int strcoll(const char* a, const char* b) { return strcmp(a, b); }
char* strchr(const char* s, int c) { for (;; ++s) { if (*s == (char)c) return (char*)s; if (!*s) return nullptr; } }
char* strrchr(const char* s, int c) { const char* r = nullptr; for (;; ++s) { if (*s == (char)c) r = s; if (!*s) return (char*)r; } }
char* strstr(const char* h, const char* n) { size_t k = len(n); for (;; ++h) { if (strncmp(h, n, k) == 0) return (char*)h; if (!*h) return nullptr; } }
size_t strspn(const char* s, const char* set) { size_t n = 0; while (s[n] && strchr(set, s[n])) ++n; return n; }
size_t strcspn(const char* s, const char* set) { size_t n = 0; while (s[n] && !strchr(set, s[n])) ++n; return n; }
char* strpbrk(const char* s, const char* set) { s += strcspn(s, set); return *s ? (char*)s : nullptr; }
char* strtok(char* s, const char* sep) {
    static char* next;
    if (!s) s = next;
    if (!s) return nullptr;
    s += strspn(s, sep);
    if (!*s) { next = nullptr; return nullptr; }
    char* e = s + strcspn(s, sep);
    next = *e ? e + 1 : nullptr;
    *e = 0;
    return s;
}
char* _strdup(const char* s) { char* d = (char*)malloc(len(s) + 1); return d ? strcpy(d, s) : nullptr; }
void* memchr(const void* p, int c, size_t n) { for (const BYTE* b = (const BYTE*)p; n; --n, ++b) if (*b == (BYTE)c) return (void*)b; return nullptr; }
char* strerror(int e) {
    switch (e) {
        case 0: return (char*)"No error"; case 2: return (char*)"No such file or directory"; case 9: return (char*)"Bad file descriptor";
        case 12: return (char*)"Not enough space"; case 13: return (char*)"Permission denied"; case 17: return (char*)"File exists";
        case 22: return (char*)"Invalid argument"; case 24: return (char*)"Too many open files"; case 28: return (char*)"No space left on device";
        case 33: return (char*)"Domain error"; case 34: return (char*)"Result too large"; default: return (char*)"Unknown error";
    }
}
// Only the "C" locale exists.
struct Lconv { const char* s[10]; char c[8]; };
Lconv* localeconv() { static Lconv l = { { ".", "", "", "", "", "", "", "", "", "" }, { 127, 127, 127, 127, 127, 127, 127, 127 } }; return &l; }
char* setlocale(int, const char* n) { return !n || !*n || strcmp(n, "C") == 0 ? (char*)"C" : nullptr; }
unsigned ___lc_codepage_func() { return 0; }
int ___mb_cur_max_func() { return 1; }
size_t strxfrm(char* d, const char* s, size_t n) { size_t k = len(s); if (n) copy(d, s, n); return k; }
int _ismbblead(unsigned) { return 0; }
int wcscoll(const WCHAR* a, const WCHAR* b) { while (*a && *a == *b) { ++a; ++b; } return *a - *b; }
int wcscmp(const WCHAR* a, const WCHAR* b) { return wcscoll(a, b); }
size_t wcsxfrm(WCHAR* d, const WCHAR* s, size_t n) { size_t k = 0; for (; s[k]; ++k) if (k + 1 < n) d[k] = s[k]; if (n) d[k < n ? k : n - 1] = 0; return k; }
WORD towlower(WORD c) { return c >= 'A' && c <= 'Z' ? (WORD)(c + 32) : c; }
WORD towupper(WORD c) { return c >= 'a' && c <= 'z' ? (WORD)(c - 32) : c; }
int iswctype(WORD c, WORD type) { // ASCII; the mask bits are the documented _UPPER, _LOWER, ... values
    if (c > 126) return 0;
    WORD m = 0;
    if (c >= 'A' && c <= 'Z') m |= 0x101;
    if (c >= 'a' && c <= 'z') m |= 0x102;
    if (c >= '0' && c <= '9') m |= 0x84;
    if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) m |= 0x80;
    if (space(c)) m |= 0x08;
    if (c == ' ') m |= 0x40;
    if (c < 32) m |= 0x20;
    if (c > 32 && !(m & 0x107)) m |= 0x10;
    return m & type;
}
size_t wcslen(const WCHAR* s) { size_t n = 0; while (s[n]) ++n; return n; }

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return space(c); }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int isxdigit(int c) { return isdigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

// ---- Conversion ----
long strtol(const char* s, char** e, int b) { return (long)(int32_t)parse_int(s, e, b, true, 0xFFFFFFFFULL); }
unsigned long strtoul(const char* s, char** e, int b) { return (unsigned long)parse_int(s, e, b, false, 0xFFFFFFFFULL); }
long long _strtoi64(const char* s, char** e, int b) { return (long long)parse_int(s, e, b, true, ~0ULL); }
unsigned long long _strtoui64(const char* s, char** e, int b) { return parse_int(s, e, b, false, ~0ULL); }
int atoi(const char* s) { return (int)strtol(s, nullptr, 10); }
long atol(const char* s) { return strtol(s, nullptr, 10); }
long long _atoi64(const char* s) { return _strtoi64(s, nullptr, 10); }
double strtod(const char* s, char** e) { return parse_double(s, e); }
double atof(const char* s) { return parse_double(s, nullptr); }
char* _itoa(int v, char* out, int base) {
    char t[34];
    int n = 0, k = 0;
    unsigned u = base == 10 && v < 0 ? 0U - (unsigned)v : (unsigned)v;
    do { t[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[u % (unsigned)base]; u /= (unsigned)base; } while (u);
    if (base == 10 && v < 0) out[k++] = '-';
    while (n) out[k++] = t[--n];
    out[k] = 0;
    return out;
}
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
void srand(unsigned s) { g_seed = s; }
int rand() { g_seed = g_seed * 214013U + 2531011U; return (int)(g_seed >> 16) & 0x7FFF; }
void qsort(void* base, size_t n, size_t w, int (*cmp)(const void*, const void*)) { // heap sort: no recursion, no worst case
    char* a = (char*)base;
    auto swap = [&](size_t i, size_t j) { for (size_t k = 0; k < w; ++k) { char t = a[i * w + k]; a[i * w + k] = a[j * w + k]; a[j * w + k] = t; } };
    auto sift = [&](size_t i, size_t end) {
        for (size_t c; (c = 2 * i + 1) < end; i = c) {
            if (c + 1 < end && cmp(a + c * w, a + (c + 1) * w) < 0) ++c;
            if (cmp(a + i * w, a + c * w) >= 0) return;
            swap(i, c);
        }
    };
    for (size_t i = n / 2; i-- > 0;) sift(i, n);
    for (size_t e = n; e > 1;) { swap(0, --e); sift(0, e); }
}
void* bsearch(const void* key, const void* base, size_t n, size_t w, int (*cmp)(const void*, const void*)) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const char* p = (const char*)base + mid * w;
        int c = cmp(key, p);
        if (!c) return (void*)p;
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return nullptr;
}

// ---- stdio ----
File* __iob_func() { init_std(); return g_files; }
File* __acrt_iob_func(unsigned i) { init_std(); return &g_files[i]; }
File* fopen(const char* name, const char* mode) {
    init_std();
    int i = 3;
    while (i < MAX_FILES && (g_files[i].flag & F_USED)) ++i;
    if (i == MAX_FILES) { g_errno = 24; return nullptr; }
    bool plus = strchr(mode, '+'), binary = strchr(mode, 'b');
    DWORD access = mode[0] == 'r' ? GENERIC_READ : GENERIC_WRITE;
    if (plus) access = GENERIC_READ | GENERIC_WRITE;
    DWORD how = mode[0] == 'r' ? OPEN_EXISTING : mode[0] == 'w' ? CREATE_ALWAYS : OPEN_ALWAYS;
    if (mode[0] != 'r' && mode[0] != 'w' && mode[0] != 'a') { g_errno = 22; return nullptr; }
    HANDLE h = CreateFileA(name, access, FILE_SHARE_READ, nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { set_errno(GetLastError()); return nullptr; }
    if (mode[0] == 'a') SetFilePointer(h, 0, nullptr, FILE_END);
    g_files[i] = {};
    g_files[i].flag = F_USED | (access & GENERIC_READ ? F_READ : 0) | (access & GENERIC_WRITE ? F_WRITE : 0) | (binary ? 0 : F_TEXT);
    g_files[i].fd = i;
    g_streams[i] = { h, nullptr, 0, 0, -1, false };
    return &g_files[i];
}
int fflush(File* f) {
    init_std();
    if (f) return flush_out(f) ? 0 : -1;
    int r = 0;
    for (File& g : g_files) if ((g.flag & F_USED) && !flush_out(&g)) r = -1;
    return r;
}
int fclose(File* f) {
    if (!f || !(f->flag & F_USED)) return -1;
    int r = fflush(f);
    Stream& s = st(f);
    if (f->fd > 2 && !CloseHandle(s.h)) r = set_errno(GetLastError());
    hfree(s.buf);
    s.buf = nullptr;
    f->flag = 0;
    return r;
}
size_t fwrite(const void* p, size_t size, size_t n, File* f) { return size && n ? put_bytes(f, (const char*)p, size * n) / size : 0; }
size_t fread(void* p, size_t size, size_t n, File* f) {
    if (!size || !n) return 0;
    size_t i = 0;
    for (int c; i < size * n && (c = get_byte(f)) >= 0; ++i) ((char*)p)[i] = (char)c;
    return i / size;
}
int fgetc(File* f) { return get_byte(f); }
int getc(File* f) { return get_byte(f); }
int getchar() { init_std(); return get_byte(&g_files[0]); }
int ungetc(int c, File* f) { if (c < 0) return -1; st(f).unget = (unsigned char)c; f->flag &= ~F_EOF; return c; }
int fputc(int c, File* f) { char b = (char)c; return put_bytes(f, &b, 1) ? (unsigned char)b : -1; }
int putc(int c, File* f) { return fputc(c, f); }
int putchar(int c) { init_std(); return fputc(c, &g_files[1]); }
int fputs(const char* s, File* f) { size_t n = len(s); return put_bytes(f, s, n) == n ? 0 : -1; }
int puts(const char* s) { init_std(); return fputs(s, &g_files[1]) < 0 || putchar('\n') < 0 ? -1 : 0; }
// Wide streams carry ASCII, one byte per character.
WORD getwc(File* f) { int c = get_byte(f); return c < 0 ? (WORD)0xFFFF : (WORD)c; }
WORD ungetwc(WORD c, File* f) { return ungetc(c == 0xFFFF ? -1 : c, f) < 0 ? (WORD)0xFFFF : c; }
WORD putwc(WORD c, File* f) { return fputc(c < 128 ? c : '?', f) < 0 ? (WORD)0xFFFF : c; }
char* fgets(char* s, int n, File* f) {
    int i = 0;
    while (i + 1 < n) { int c = get_byte(f); if (c < 0) break; s[i++] = (char)c; if (c == '\n') break; }
    if (!i) return nullptr; // at end of file the buffer is left as it was
    s[i] = 0;
    return s;
}
int fseek(File* f, long off, int how) {
    flush_out(f);
    drop_input(f);
    f->flag &= ~F_EOF;
    if (SetFilePointer(st(f).h, (LONG)off, nullptr, (DWORD)how) == (DWORD)-1) return set_errno(GetLastError());
    return 0;
}
long ftell(File* f) {
    Stream& s = st(f);
    DWORD p = SetFilePointer(s.h, 0, nullptr, FILE_CURRENT);
    if (p == (DWORD)-1) return set_errno(GetLastError());
    return (long)p + (s.writing ? (long)s.len : (long)s.at - (long)s.len) - (s.unget >= 0 ? 1 : 0);
}
void rewind(File* f) { fseek(f, 0, 0); f->flag &= ~F_ERR; }
int feof(File* f) { return f->flag & F_EOF; }
int ferror(File* f) { return f->flag & F_ERR; }
void clearerr(File* f) { f->flag &= ~(F_EOF | F_ERR); }
int setvbuf(File*, char*, int, size_t) { return 0; }
void setbuf(File*, char*) {}
int _fileno(File* f) { return f->fd; }
int _isatty(int fd) { return fd >= 0 && fd <= 2; }
int _setmode(int, int) { return 0x4000; }
int remove(const char* n) { return DeleteFileA(n) ? 0 : set_errno(GetLastError()); }
int rename(const char* a, const char* b) { return MoveFileA(a, b) ? 0 : set_errno(GetLastError()); }
void perror(const char* s) { init_std(); if (s && *s) { fputs(s, &g_files[2]); fputs(": ", &g_files[2]); } fputs(strerror(g_errno), &g_files[2]); fputs("\n", &g_files[2]); }

int fgetpos(File* f, long long* p) { *p = ftell(f); return *p < 0 ? -1 : 0; }
int fsetpos(File* f, const long long* p) { return fseek(f, (long)*p, 0); }
File* _wfopen(const WCHAR* n, const WCHAR* m) {
    char a[260], b[8];
    WideCharToMultiByte(65001, 0, n, -1, a, sizeof(a), nullptr, nullptr);
    WideCharToMultiByte(65001, 0, m, -1, b, sizeof(b), nullptr, nullptr);
    return fopen(a, b);
}
// Descriptors are indexes into the FILE table.
namespace { File* by_fd(int fd) { init_std(); if (fd >= 0 && fd < MAX_FILES && (g_files[fd].flag & F_USED)) return &g_files[fd]; g_errno = 9; return nullptr; } }
File* _fdopen(int fd, const char*) { return by_fd(fd); }
int _write(int fd, const void* p, unsigned n) { File* f = by_fd(fd); if (!f) return -1; flush_out(f); drop_input(f); return raw_write(f, (const char*)p, n) ? (int)n : -1; }
int _read(int fd, void* p, unsigned n) {
    File* f = by_fd(fd);
    DWORD got = 0;
    if (!f) return -1;
    if (fd == 0) fflush(&g_files[1]);
    return ReadFile(st(f).h, p, n, &got, nullptr) ? (int)got : set_errno(GetLastError());
}
long long _lseeki64(int fd, long long off, int how) { File* f = by_fd(fd); if (!f || fseek(f, (long)off, how)) return -1; return ftell(f); }
long long _filelengthi64(int fd) { File* f = by_fd(fd); if (!f) return -1; fflush(f); DWORD n = GetFileSize(st(f).h, nullptr); return n == (DWORD)-1 ? set_errno(GetLastError()) : (long long)n; }
struct Stat64 { unsigned dev; WORD ino, mode; SHORT nlink, uid, gid; unsigned rdev; long long size, atime, mtime, ctime; };
int _fstat64(int fd, Stat64* o) {
    File* f = by_fd(fd);
    if (!f) return -1;
    *o = {};
    o->nlink = 1;
    o->mode = fd < 3 ? 0x2000 | 0600 : 0x8000 | 0600; // character device or regular file
    if (fd > 2) o->size = _filelengthi64(fd);
    return 0;
}

int vfprintf(File* f, const char* fmt, va_list ap) { return emit(f, fmt, ap); }
int vprintf(const char* fmt, va_list ap) { init_std(); return emit(&g_files[1], fmt, ap); }
int fprintf(File* f, const char* fmt, ...) { va_list ap; __builtin_va_start(ap, fmt); int n = emit(f, fmt, ap); __builtin_va_end(ap); return n; }
int printf(const char* fmt, ...) { init_std(); va_list ap; __builtin_va_start(ap, fmt); int n = emit(&g_files[1], fmt, ap); __builtin_va_end(ap); return n; }
int vsnprintf(char* b, size_t cap, const char* fmt, va_list ap) { return format_to(b, cap, fmt, ap); }
int _vsnprintf(char* b, size_t cap, const char* fmt, va_list ap) { // the old rule: -1 when it does not fit
    int n = format_to(b, cap, fmt, ap);
    return (size_t)n >= cap ? -1 : n;
}
int snprintf(char* b, size_t cap, const char* fmt, ...) { va_list ap; __builtin_va_start(ap, fmt); int n = format_to(b, cap, fmt, ap); __builtin_va_end(ap); return n; }
int _snprintf(char* b, size_t cap, const char* fmt, ...) { va_list ap; __builtin_va_start(ap, fmt); int n = _vsnprintf(b, cap, fmt, ap); __builtin_va_end(ap); return n; }
int vsprintf(char* b, const char* fmt, va_list ap) { return format_to(b, (size_t)1 << 30, fmt, ap); }
int sprintf(char* b, const char* fmt, ...) { va_list ap; __builtin_va_start(ap, fmt); int n = vsprintf(b, fmt, ap); __builtin_va_end(ap); return n; }
int sscanf(const char* s, const char* fmt, ...) { va_list ap; __builtin_va_start(ap, fmt); int n = scan({ nullptr, s, 0 }, fmt, ap); __builtin_va_end(ap); return n; }
int fscanf(File* f, const char* fmt, ...) { va_list ap; __builtin_va_start(ap, fmt); int n = scan({ f, nullptr, 0 }, fmt, ap); __builtin_va_end(ap); return n; }
int scanf(const char* fmt, ...) { init_std(); va_list ap; __builtin_va_start(ap, fmt); int n = scan({ &g_files[0], nullptr, 0 }, fmt, ap); __builtin_va_end(ap); return n; }
[[noreturn]] void _assert(const char* e, const char* f, unsigned line) { fprintf(__iob_func() + 2, "Assertion failed: %s, file %s, line %u\n", e, f, line); abort(); }

// ---- Time ----
long long _time64(long long* out) {
    SYSTEMTIME s;
    GetLocalTime(&s);
    long long t = days_from_civil(s.wYear, s.wMonth, s.wDay) * 86400 + s.wHour * 3600 + s.wMinute * 60 + s.wSecond;
    if (out) *out = t;
    return t;
}
long _time32(long* out) { long t = (long)_time64(nullptr); if (out) *out = t; return t; }
long clock() { static ULONGLONG start = GetTickCount64(); return (long)(GetTickCount64() - start); }
Tm* _gmtime64(const long long* t) {
    int64_t days = *t / 86400, rem = *t % 86400;
    if (rem < 0) { rem += 86400; --days; }
    g_tm = {};
    g_tm.hour = (int)(rem / 3600);
    g_tm.min = (int)(rem / 60 % 60);
    g_tm.sec = (int)(rem % 60);
    g_tm.wday = (int)(((days % 7) + 11) % 7);
    int64_t y = 1970 + days / 366;
    while (days_from_civil(y + 1, 1, 1) <= days) ++y;
    while (days_from_civil(y, 1, 1) > days) --y;
    int m = 1;
    while (m < 12 && days_from_civil(y, m + 1, 1) <= days) ++m;
    g_tm.year = (int)(y - 1900);
    g_tm.mon = m - 1;
    g_tm.mday = (int)(days - days_from_civil(y, m, 1)) + 1;
    g_tm.yday = (int)(days - days_from_civil(y, 1, 1));
    return &g_tm;
}
Tm* _localtime64(const long long* t) { return _gmtime64(t); }
Tm* _gmtime32(const long* t) { long long v = *t; return _gmtime64(&v); }
Tm* _localtime32(const long* t) { return _gmtime32(t); }
long long _mktime64(Tm* t) {
    int64_t months = t->year * 12LL + t->mon;
    int64_t y = 1900 + (months >= 0 ? months / 12 : -((11 - months) / 12));
    int m = (int)(months - (y - 1900) * 12);
    long long v = (days_from_civil(y, m + 1, 1) + t->mday - 1) * 86400 + t->hour * 3600LL + t->min * 60LL + t->sec;
    *t = *_gmtime64(&v);
    return v;
}
size_t strftime(char* out, size_t cap, const char* fmt, const Tm* t) {
    static const char DAYS[7][10] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char MONTHS[12][10] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    char piece[40];
    size_t n = 0;
    for (; *fmt; ++fmt) {
        piece[0] = *fmt;
        piece[1] = 0;
        if (*fmt == '%') {
            int h12 = t->hour % 12 ? t->hour % 12 : 12;
            switch (*++fmt) {
                case 'Y': sprintf(piece, "%d", t->year + 1900); break;
                case 'y': sprintf(piece, "%02d", t->year % 100); break;
                case 'm': sprintf(piece, "%02d", t->mon + 1); break;
                case 'd': sprintf(piece, "%02d", t->mday); break;
                case 'H': sprintf(piece, "%02d", t->hour); break;
                case 'I': sprintf(piece, "%02d", h12); break;
                case 'M': sprintf(piece, "%02d", t->min); break;
                case 'S': sprintf(piece, "%02d", t->sec); break;
                case 'p': strcpy(piece, t->hour < 12 ? "AM" : "PM"); break;
                case 'A': strcpy(piece, DAYS[t->wday]); break;
                case 'a': sprintf(piece, "%.3s", DAYS[t->wday]); break;
                case 'B': strcpy(piece, MONTHS[t->mon]); break;
                case 'b': sprintf(piece, "%.3s", MONTHS[t->mon]); break;
                case 'j': sprintf(piece, "%03d", t->yday + 1); break;
                case 'F': sprintf(piece, "%d-%02d-%02d", t->year + 1900, t->mon + 1, t->mday); break;
                case 'T': case 'X': sprintf(piece, "%02d:%02d:%02d", t->hour, t->min, t->sec); break;
                case 'x': sprintf(piece, "%02d/%02d/%02d", t->mon + 1, t->mday, t->year % 100); break;
                case 'c': sprintf(piece, "%.3s %.3s %2d %02d:%02d:%02d %d", DAYS[t->wday], MONTHS[t->mon], t->mday, t->hour, t->min, t->sec, t->year + 1900); break;
                case 0: --fmt; piece[0] = 0; break;
                default: piece[0] = *fmt; break;
            }
        }
        size_t k = len(piece);
        if (n + k >= cap) return 0;
        memcpy(out + n, piece, k);
        n += k;
    }
    if (cap) out[n] = 0;
    return n;
}
size_t wcsftime(WCHAR* out, size_t cap, const WCHAR* fmt, const Tm* t) {
    char f[128], b[256];
    WideCharToMultiByte(0, 0, fmt, -1, f, sizeof(f), nullptr, nullptr);
    size_t n = strftime(b, sizeof(b), f, t);
    if (n + 1 > cap) return 0;
    for (size_t i = 0; i <= n; ++i) out[i] = (WCHAR)b[i];
    return n;
}
char* asctime(const Tm* t) { static char b[32]; strftime(b, sizeof(b), "%c\n", t); return b; }
char* _ctime64(const long long* t) { return asctime(_gmtime64(t)); }

// ---- Maths: the x87 unit does the work ----
double sqrt(double x) { return __builtin_sqrt(x); }
double fabs(double x) { return __builtin_fabs(x); }
double floor(double x) { if (!(fabs(x) < 4503599627370496.0)) return x; double r = (double)(long long)x; return r > x ? r - 1 : r; }
double ceil(double x) { return -floor(-x); }
double sin(double x) { double r; asm("fsin" : "=t"(r) : "0"(x)); return r; }
double cos(double x) { double r; asm("fcos" : "=t"(r) : "0"(x)); return r; }
double tan(double x) { return sin(x) / cos(x); }
double atan2(double y, double x) { double r; asm("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
double atan(double x) { return atan2(x, 1); }
double asin(double x) { return atan2(x, sqrt((1 - x) * (1 + x))); }
double acos(double x) { return atan2(sqrt((1 - x) * (1 + x)), x); }
double log(double x) { double r; asm volatile("fldln2\n fldl %1\n fyl2x\n fstpl %0" : "=m"(r) : "m"(x) : "st", "st(1)"); return r; }
double log10(double x) { double r; asm volatile("fldlg2\n fldl %1\n fyl2x\n fstpl %0" : "=m"(r) : "m"(x) : "st", "st(1)"); return r; }
double exp(double x) { return x > 710 ? __builtin_inf() : x < -746 ? 0 : x87_pow(2.718281828459045235360, x); }
double pow(double x, double y) {
    if (y == 0 || x == 1) return 1;
    if (x != x || y != y) return x + y;
    bool whole = floor(y) == y, odd = whole && fabs(y) < 9007199254740992.0 && ((long long)y & 1);
    if (x == 0) return y > 0 ? (odd ? x : 0) : __builtin_inf();
    double a = fabs(x);
    if (fabs(y) == __builtin_inf()) return a == 1 ? 1 : (a > 1) == (y > 0) ? __builtin_inf() : 0;
    if (a == __builtin_inf()) { double r = y > 0 ? a : 0; return x < 0 && odd ? -r : r; }
    if (x < 0 && !whole) { g_errno = 33; return __builtin_nan(""); }
    double r;
    if (whole && fabs(y) <= 64) { // exact products where possible
        r = 1;
        double b = a;
        for (int n = (int)fabs(y); n; n >>= 1, b *= b) if (n & 1) r *= b;
        if (y < 0) r = 1 / r;
    } else r = x87_pow(a, y);
    return x < 0 && odd ? -r : r;
}
double fmod(double x, double y) {
    double r;
    asm volatile("fldl %2\n fldl %1\n 1: fprem\n fnstsw %%ax\n testw $0x400, %%ax\n jnz 1b\n fstp %%st(1)\n fstpl %0" : "=m"(r) : "m"(x), "m"(y) : "ax", "cc", "st", "st(1)");
    return r;
}
double sinh(double x) { return (exp(x) - exp(-x)) / 2; }
double cosh(double x) { return (exp(x) + exp(-x)) / 2; }
double tanh(double x) { return x > 20 ? 1 : x < -20 ? -1 : sinh(x) / cosh(x); }
double ldexp(double x, int n) { double r; asm volatile("fildl %2\n fldl %1\n fscale\n fstp %%st(1)\n fstpl %0" : "=m"(r) : "m"(x), "m"(n) : "st", "st(1)"); return r; }
double modf(double x, double* i) { *i = x < 0 ? ceil(x) : floor(x); return x - *i; }
double frexp(double x, int* e) {
    *e = 0;
    if (x == 0 || x != x || fabs(x) == __builtin_inf()) return x;
    while (fabs(x) >= 1) { x /= 2; ++*e; }
    while (fabs(x) < 0.5) { x *= 2; --*e; }
    return x;
}
float sqrtf(float x) { return __builtin_sqrtf(x); }
float floorf(float x) { return (float)floor(x); }
float ceilf(float x) { return (float)ceil(x); }
float sinf(float x) { return (float)sin(x); }
float cosf(float x) { return (float)cos(x); }
float powf(float x, float y) { return (float)pow(x, y); }

} // extern "C"
