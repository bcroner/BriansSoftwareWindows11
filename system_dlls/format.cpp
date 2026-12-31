// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "format.hpp"

namespace br {
namespace {

struct Spec { bool left, plus, space, alt, zero, upper; int width, prec; char conv; };

size_t slen(const char* s, int cap) { size_t n = 0; while ((cap < 0 || n < (size_t)cap) && s[n]) ++n; return n; }

struct Writer {
    Sink& out;
    int total = 0;
    void put(const char* s, size_t n) { out.put(&out, s, n); total += (int)n; }
    void pad(char c, int n) { while (n-- > 0) put(&c, 1); }
    // prefix is a sign or 0x; zeros go between it and the body
    void field(const Spec& f, const char* prefix, size_t plen, const char* body, size_t blen, int zeros, int tail = 0, const char* suffix = "", size_t xlen = 0) {
        int len = (int)(plen + blen + xlen) + zeros + tail;
        if (f.zero && !f.left && len < f.width) { zeros += f.width - len; len = f.width; }
        if (!f.left) pad(' ', f.width - len);
        put(prefix, plen);
        pad('0', zeros);
        put(body, blen);
        pad('0', tail);
        put(suffix, xlen);
        if (f.left) pad(' ', f.width - len);
    }
};

// Exact decimal expansion of a finite double: value = d[0].d[1]d[2]... * 10^exp10.
// The double is an integer times a power of two, so big integers represent it exactly.
struct Decimal {
    static constexpr int CAP = 1100;
    char digit[CAP];
    int  count, exp10;

    explicit Decimal(double v) {
        uint64_t bits;
        __builtin_memcpy(&bits, &v, 8);
        uint64_t m = bits & 0xFFFFFFFFFFFFFULL;
        int e = (int)((bits >> 52) & 0x7FF);
        if (e) m |= 1ULL << 52; else e = 1;
        e -= 1075; // v = m * 2^e
        count = 1;
        exp10 = 0;
        digit[0] = 0;
        if (!m) return;
        // Multipliers stay below 1e9 so each carry fits one limb. For e < 0 use m * 5^-e / 10^-e.
        static uint32_t big[130];
        int n = 0;
        for (uint64_t t = m; t; t /= 1000000000) big[n++] = (uint32_t)(t % 1000000000);
        auto mul = [&](uint32_t k) {
            uint64_t c = 0;
            for (int i = 0; i < n; ++i) { c += (uint64_t)big[i] * k; big[i] = (uint32_t)(c % 1000000000); c /= 1000000000; }
            if (c) big[n++] = (uint32_t)c;
        };
        for (int k = e; k > 0;) { int s = k > 29 ? 29 : k; mul(1U << s); k -= s; }
        for (int k = -e; k > 0;) { int s = k > 12 ? 12 : k; uint32_t p = 1; for (int i = 0; i < s; ++i) p *= 5; mul(p); k -= s; }
        count = 0;
        for (int i = n - 1; i >= 0; --i) {
            char t[9];
            uint32_t x = big[i];
            for (int j = 8; j >= 0; --j) { t[j] = (char)(x % 10); x /= 10; }
            for (int j = 0; j < 9; ++j) if (count || t[j]) digit[count++] = t[j];
        }
        exp10 = count - 1 + (e < 0 ? e : 0);
    }
    // Keeps `n` significant digits (n may be 0 or negative), rounding half to even.
    void round(int n) {
        if (n >= count) return;
        bool up = false;
        if (n >= 0) {
            bool rest = false;
            for (int i = n + 1; i < count; ++i) rest = rest || digit[i];
            up = digit[n] > 5 || (digit[n] == 5 && (rest || (n > 0 && (digit[n - 1] & 1))));
        }
        count = n > 0 ? n : 0;
        if (up) {
            int i = count - 1;
            while (i >= 0 && digit[i] == 9) digit[i--] = 0;
            if (i >= 0) ++digit[i];
            else { for (int k = count; k > 0; --k) digit[k] = digit[k - 1]; digit[0] = 1; ++count; ++exp10; if (count > 1) --count; }
        }
        if (count == 0) { digit[0] = 0; count = 1; if (n < 0 || !up) exp10 = 0; }
    }
    char at(int i) const { return i >= 0 && i < count ? (char)('0' + digit[i]) : '0'; }
};

void put_double(Writer& w, Spec f, double v) {
    uint64_t bits;
    __builtin_memcpy(&bits, &v, 8);
    char sign[2] = { bits >> 63 ? '-' : f.plus ? '+' : ' ', 0 };
    size_t slenv = (bits >> 63) || f.plus || f.space ? 1 : 0;
    if (((bits >> 52) & 0x7FF) == 0x7FF) {
        const char* s = bits & 0xFFFFFFFFFFFFFULL ? (f.upper ? "NAN" : "nan") : (f.upper ? "INF" : "inf");
        f.zero = false;
        w.field(f, sign, slenv, s, 3, 0);
        return;
    }
    static Decimal d(0.0); // about a kilobyte: kept off the stack
    d = Decimal(v);
    int prec = f.prec < 0 ? 6 : f.prec;
    char conv = f.conv;
    bool strip = false;
    if (conv == 'g') {
        if (prec == 0) prec = 1;
        d.round(prec);
        strip = !f.alt;
        if (d.exp10 < -4 || d.exp10 >= prec) { conv = 'e'; prec -= 1; }
        else { conv = 'f'; prec -= 1 + d.exp10; }
    } else {
        d.round(conv == 'e' ? prec + 1 : d.exp10 + 1 + prec);
    }
    // Digits after the point come from index `first`.
    int intDigits = conv == 'e' ? 1 : (d.exp10 >= 0 ? d.exp10 + 1 : 1);
    int base = conv == 'e' ? 0 : (d.exp10 >= 0 ? 0 : d.exp10);
    if (strip) while (prec > 0 && d.at(base + intDigits + prec - 1) == '0') --prec;

    static char body[700];
    int n = 0;
    for (int i = 0; i < intDigits; ++i) body[n++] = d.at(base + i);
    if (prec > 0 || f.alt) body[n++] = '.';
    int real = prec < 360 ? prec : 360;
    for (int i = 0; i < real; ++i) body[n++] = d.at(base + intDigits + i);
    char exp[8];
    int x = 0;
    if (conv == 'e') {
        int e = d.exp10;
        exp[x++] = f.upper ? 'E' : 'e';
        exp[x++] = e < 0 ? '-' : '+';
        if (e < 0) e = -e;
        if (e >= 100) exp[x++] = (char)('0' + e / 100);
        exp[x++] = (char)('0' + e / 10 % 10);
        exp[x++] = (char)('0' + e % 10);
    }
    w.field(f, sign, slenv, body, (size_t)n, 0, prec - real, exp, (size_t)x);
}

} // namespace

int format(Sink& out, const char* p, __builtin_va_list ap) {
    Writer w{ out };
    while (*p) {
        const char* run = p;
        while (*p && *p != '%') ++p;
        if (p != run) w.put(run, (size_t)(p - run));
        if (!*p) break;
        ++p;
        Spec f{};
        f.prec = -1;
        for (;; ++p) {
            if (*p == '-') f.left = true;
            else if (*p == '+') f.plus = true;
            else if (*p == ' ') f.space = true;
            else if (*p == '#') f.alt = true;
            else if (*p == '0') f.zero = true;
            else break;
        }
        if (*p == '*') { f.width = __builtin_va_arg(ap, int); ++p; if (f.width < 0) { f.left = true; f.width = -f.width; } }
        else while (*p >= '0' && *p <= '9') f.width = f.width * 10 + (*p++ - '0');
        if (*p == '.') {
            ++p;
            f.prec = 0;
            if (*p == '*') { f.prec = __builtin_va_arg(ap, int); ++p; }
            else while (*p >= '0' && *p <= '9') f.prec = f.prec * 10 + (*p++ - '0');
        }
        int size = 4; // bytes of the integer argument; Win64 `long` is 4
        if (p[0] == 'I' && p[1] == '6' && p[2] == '4') { size = 8; p += 3; }
        else if (p[0] == 'I' && p[1] == '3' && p[2] == '2') p += 3;
        else if (*p == 'I' || *p == 'z' || *p == 't' || *p == 'j') { size = 8; ++p; }
        else if (p[0] == 'l' && p[1] == 'l') { size = 8; p += 2; }
        else if (p[0] == 'h' && p[1] == 'h') { size = 1; p += 2; }
        else if (*p == 'h') { size = 2; ++p; }
        else if (*p == 'l' || *p == 'L' || *p == 'w') { if (*p != 'L') size = p[1] == 's' || p[1] == 'c' ? 16 : 4; ++p; }

        char c = *p;
        if (!c) break;
        ++p;
        f.upper = c >= 'A' && c <= 'Z';
        switch (c) {
            case '%': w.put("%", 1); break;
            case 'c': { char ch = (char)__builtin_va_arg(ap, int); f.zero = false; w.field(f, "", 0, &ch, 1, 0); break; }
            case 's': {
                f.zero = false;
                if (size == 16) { // wide string: printed as ASCII
                    const uint16_t* ws = __builtin_va_arg(ap, const uint16_t*);
                    static char narrow[512];
                    size_t n = 0;
                    for (; ws && ws[n] && n < sizeof(narrow) && (f.prec < 0 || n < (size_t)f.prec); ++n) narrow[n] = ws[n] < 128 ? (char)ws[n] : '?';
                    w.field(f, "", 0, narrow, n, 0);
                    break;
                }
                const char* s = __builtin_va_arg(ap, const char*);
                if (!s) s = "(null)";
                w.field(f, "", 0, s, slen(s, f.prec), 0);
                break;
            }
            case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p': {
                bool isSigned = c == 'd' || c == 'i';
                if (c == 'p') { size = 8; f.prec = 16; f.upper = true; }
                uint64_t v = size == 8 ? __builtin_va_arg(ap, uint64_t) : (uint64_t)__builtin_va_arg(ap, uint32_t);
                const char* prefix = "";
                size_t plen = 0;
                if (isSigned) {
                    int64_t s = size == 8 ? (int64_t)v : size == 2 ? (int16_t)v : size == 1 ? (int8_t)v : (int32_t)v;
                    v = s < 0 ? 0 - (uint64_t)s : (uint64_t)s;
                    prefix = s < 0 ? "-" : f.plus ? "+" : " ";
                    plen = s < 0 || f.plus || f.space;
                } else {
                    if (size == 1) v = (uint8_t)v;
                    if (size == 2) v = (uint16_t)v;
                    if (f.alt && v && (c == 'x' || c == 'X')) { prefix = c == 'x' ? "0x" : "0X"; plen = 2; }
                }
                unsigned radix = c == 'o' ? 8 : (c == 'x' || c == 'X' || c == 'p') ? 16 : 10;
                const char* set = f.upper ? "0123456789ABCDEF" : "0123456789abcdef";
                char buf[24];
                int n = 24;
                for (uint64_t t = v; t; t /= radix) buf[--n] = set[t % radix];
                int len = 24 - n;
                int zeros = f.prec >= 0 ? (f.prec > len ? f.prec - len : 0) : (len == 0 ? 1 : 0);
                if (c == 'o' && f.alt && zeros == 0) zeros = 1;
                if (f.prec >= 0) f.zero = false;
                w.field(f, prefix, plen, buf + n, (size_t)len, zeros);
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
                f.conv = (char)(c | 32);
                put_double(w, f, __builtin_va_arg(ap, double));
                break;
            case 'n': (void)__builtin_va_arg(ap, void*); break; // disabled, as in current Microsoft runtimes
            default: w.put("%", 1); w.put(&c, 1); break;
        }
    }
    return w.total;
}

int format_to(char* buf, size_t cap, const char* fmt, __builtin_va_list ap) {
    Sink s{ [](Sink* k, const char* p, size_t n) { while (n-- && k->at < k->end) *k->at++ = *p++; }, buf, cap ? buf + cap - 1 : buf, nullptr };
    int n = format(s, fmt, ap);
    if (cap) *s.at = 0;
    return n;
}

} // namespace br
