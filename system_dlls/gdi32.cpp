// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "brsys.hpp"

using namespace br;

namespace {
GdiObject g_stock[] = {
    { GdiObject::Brush, 0xFFFFFF, false, true }, { GdiObject::Brush, 0xC0C0C0, false, true }, { GdiObject::Brush, 0x808080, false, true },
    { GdiObject::Brush, 0x404040, false, true }, { GdiObject::Brush, 0x000000, false, true }, { GdiObject::Brush, 0, true, true },
    { GdiObject::Pen, 0xFFFFFF, false, true },   { GdiObject::Pen, 0x000000, false, true },   { GdiObject::Pen, 0, true, true },
    { GdiObject::Font, 0, false, true },
};
DeviceContext* dc(HDC h) { return (DeviceContext*)h; }
HGDIOBJ make(GdiObject::Type t, COLORREF c, bool null) {
    GdiObject* o = (GdiObject*)halloc(sizeof(GdiObject));
    if (o) *o = { t, c & 0xFFFFFF, null, false };
    return o;
}
}

extern "C" {

HBRUSH CreateSolidBrush(COLORREF c) { return make(GdiObject::Brush, c, false); }
HPEN CreatePen(int style, int, COLORREF c) { return make(GdiObject::Pen, c, style == PS_NULL); }
// There is one font, the 8x16 system font; other requests are mapped to it.
HFONT CreateFontA(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, LPCSTR) { return &g_stock[9]; }
HGDIOBJ GetStockObject(int i) {
    if (i >= 0 && i <= 8) return &g_stock[i];
    return i >= 10 && i <= 17 ? &g_stock[9] : nullptr;
}
BOOL DeleteObject(HGDIOBJ h) {
    GdiObject* o = (GdiObject*)h;
    if (!o) return FALSE;
    if (!o->stock) hfree(o);
    return TRUE;
}
HGDIOBJ SelectObject(HDC h, HGDIOBJ obj) {
    GdiObject* o = (GdiObject*)obj;
    if (!h || !o) return nullptr;
    GdiObject*& slot = o->type == GdiObject::Brush ? dc(h)->brush : o->type == GdiObject::Pen ? dc(h)->pen : dc(h)->font;
    GdiObject* old = slot;
    slot = o;
    return old;
}
COLORREF SetTextColor(HDC h, COLORREF c) { COLORREF o = dc(h)->text; dc(h)->text = c; return o; }
COLORREF SetBkColor(HDC h, COLORREF c) { COLORREF o = dc(h)->back; dc(h)->back = c; return o; }
int SetBkMode(HDC h, int m) { int o = dc(h)->mode; dc(h)->mode = m; return o; }
BOOL TextOutA(HDC h, int x, int y, LPCSTR s, int n) {
    if (n > 0) draw(dc(h)->hwnd, DRAW_TEXT, x, y, 0, 0, argb(dc(h)->text), argb(dc(h)->back), dc(h)->mode == OPAQUE ? (uint32_t)DRAW_OPAQUE : 0, s, (uint64_t)n);
    return TRUE;
}
BOOL PatBlt(HDC h, int x, int y, int w, int hgt, DWORD) {
    if (!dc(h)->brush->null) draw(dc(h)->hwnd, DRAW_RECT, x, y, w, hgt, argb(dc(h)->brush->color));
    return TRUE;
}
BOOL Rectangle(HDC h, int l, int t, int r, int b) {
    DeviceContext* d = dc(h);
    if (!d->brush->null) draw(d->hwnd, DRAW_RECT, l, t, r - l, b - t, argb(d->brush->color));
    if (!d->pen->null) {
        uint32_t c = argb(d->pen->color);
        draw(d->hwnd, DRAW_RECT, l, t, r - l, 1, c);
        draw(d->hwnd, DRAW_RECT, l, b - 1, r - l, 1, c);
        draw(d->hwnd, DRAW_RECT, l, t, 1, b - t, c);
        draw(d->hwnd, DRAW_RECT, r - 1, t, 1, b - t, c);
    }
    return TRUE;
}
BOOL MoveToEx(HDC h, int x, int y, POINT* old) { if (old) *old = dc(h)->at; dc(h)->at = { x, y }; return TRUE; }
BOOL LineTo(HDC h, int x, int y) {
    DeviceContext* d = dc(h);
    if (!d->pen->null) draw(d->hwnd, DRAW_LINE, d->at.x, d->at.y, x, y, argb(d->pen->color));
    d->at = { x, y };
    return TRUE;
}
COLORREF SetPixel(HDC h, int x, int y, COLORREF c) { draw(dc(h)->hwnd, DRAW_RECT, x, y, 1, 1, argb(c)); return c; }
BOOL GetTextExtentPoint32A(HDC, LPCSTR, int n, SIZE* s) { *s = { n * 8, 16 }; return TRUE; }
BOOL GetTextMetricsA(HDC, TEXTMETRICA* m) {
    for (size_t i = 0; i < sizeof(*m); ++i) ((char*)m)[i] = 0;
    m->tmHeight = 16; m->tmAscent = 12; m->tmDescent = 4; m->tmAveCharWidth = m->tmMaxCharWidth = 8; m->tmWeight = 400;
    m->tmFirstChar = 32; m->tmLastChar = 126; m->tmDefaultChar = '?'; m->tmBreakChar = ' ';
    return TRUE;
}
// 32-bit bitmaps at their natural size, either way up.
int StretchDIBits(HDC h, int x, int y, int dw, int dh, int sx, int sy, int sw, int sh, LPCVOID bits, const BITMAPINFO* bi, UINT, DWORD) {
    const BITMAPINFOHEADER& b = bi->bmiHeader;
    if (b.biBitCount != 32 || b.biCompression != 0 || dw != sw || dh != sh || sx || sy || sw != b.biWidth) { SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return 0; }
    int rows = b.biHeight < 0 ? -b.biHeight : b.biHeight;
    if (sh > rows) sh = rows;
    if (b.biHeight < 0) draw(dc(h)->hwnd, DRAW_BLIT, x, y, sw, sh, 0, 0, 0, bits);
    else for (int r = 0; r < sh; ++r) draw(dc(h)->hwnd, DRAW_BLIT, x, y + r, sw, 1, 0, 0, 0, (const uint32_t*)bits + (size_t)(rows - 1 - r) * (size_t)sw);
    return sh;
}

} // extern "C"
