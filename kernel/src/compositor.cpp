// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "compositor.hpp"
#include "ramfs.hpp"
#include "pe_exec.hpp"
#include "keyboard.hpp"

namespace {

struct CompWindow {
    BriansKernel::WindowId id;
    const char* title;
    uint32_t accentColor;
    int32_t  x, y;
    uint32_t w, h;
    bool     open;
    bool     minimized;
};

BriansKernel::FramebufferInfo g_fb{};
CompWindow g_wins[2];
int g_zOrder[2] = { 0, 1 }; // Bottom -> Top
int g_draggingWinIdx = -1;
int32_t g_dragOffsetX = 0;
int32_t g_dragOffsetY = 0;

BriansKernel::VfsNode* g_expItems[10];
int g_expItemCount = 0;

bool g_startMenuOpen = false;

void draw_start_menu_popup() {
    if (!g_startMenuOpen || !g_fb.available) return;
    uint32_t mw = 340, mh = 250;
    uint32_t mx = (g_fb.width - mw) / 2;
    uint32_t my = g_fb.height - 48 - mh - 10;

    BriansKernel::fb_fill_rect(g_fb, mx - 2, my - 2, mw + 4, mh + 4, 0xFF38B6FF);
    BriansKernel::fb_fill_rect(g_fb, mx, my, mw, mh, 0xFF141E30);
    BriansKernel::fb_draw_string(g_fb, mx + 16, my + 14, "BriansSoftwareWindows11 Start", 0xFFF8FAFC, 0xFF141E30);
    BriansKernel::fb_fill_rect(g_fb, mx + 14, my + 36, mw - 28, 2, 0xFF334155);

    BriansKernel::fb_fill_rect(g_fb, mx + 18, my + 50, 144, 44, 0xFF1E293B);
    BriansKernel::fb_draw_string(g_fb, mx + 30, my + 64, "Terminal", 0xFF38B6FF, 0xFF1E293B);

    BriansKernel::fb_fill_rect(g_fb, mx + 178, my + 50, 144, 44, 0xFF1E293B);
    BriansKernel::fb_draw_string(g_fb, mx + 190, my + 64, "File Explorer", 0xFFFFB703, 0xFF1E293B);

    BriansKernel::fb_fill_rect(g_fb, mx + 18, my + 106, 144, 44, 0xFF1E293B);
    BriansKernel::fb_draw_string(g_fb, mx + 30, my + 120, "DHCP + Ping", 0xFF2EC4B6, 0xFF1E293B);

    BriansKernel::fb_fill_rect(g_fb, mx + 178, my + 106, 144, 44, 0xFF3F1D2E);
    BriansKernel::fb_draw_string(g_fb, mx + 190, my + 120, "Reboot", 0xFFFCA5A5, 0xFF3F1D2E);
}


void bring_to_front(int winIdx) {
    if (g_zOrder[1] == winIdx) return;
    g_zOrder[0] = g_zOrder[1];
    g_zOrder[1] = winIdx;
}

void draw_window_frame(const CompWindow& w, bool focused) {
    if (!w.open || w.minimized || !g_fb.available) return;

    uint32_t border = focused ? w.accentColor : 0xFF334155;
    uint32_t titleBg = focused ? 0xFF141E30 : 0xFF0F172A;

    BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x - 2), static_cast<uint32_t>(w.y - 2),
                               w.w + 4, w.h + 4, border);
    BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x), static_cast<uint32_t>(w.y),
                               w.w, 34, titleBg);
    BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x), static_cast<uint32_t>(w.y + 34),
                               w.w, w.h - 34, 0xFF0F172A);

    BriansKernel::fb_draw_string(g_fb, static_cast<uint32_t>(w.x + 12), static_cast<uint32_t>(w.y + 9),
                                 w.title, 0xFFF8FAFC, titleBg);

    // Minimize [_] button
    BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x + w.w - 58), static_cast<uint32_t>(w.y + 7),
                               20, 20, 0xFF334155);
    BriansKernel::fb_draw_char(g_fb, static_cast<uint32_t>(w.x + w.w - 52), static_cast<uint32_t>(w.y + 9),
                               '_', 0xFFFFFFFF, 0xFF334155);

    // Close [X] button
    BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x + w.w - 30), static_cast<uint32_t>(w.y + 7),
                               20, 20, 0xFFE63946);
    BriansKernel::fb_draw_char(g_fb, static_cast<uint32_t>(w.x + w.w - 24), static_cast<uint32_t>(w.y + 9),
                               'X', 0xFFFFFFFF, 0xFFE63946);

    if (w.id == BriansKernel::WindowId::Explorer) {
        char pathBuf[128];
        BriansKernel::ramfs_get_cwd_path(pathBuf, sizeof(pathBuf));
        BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x + 12), static_cast<uint32_t>(w.y + 42),
                                   96, 24, 0xFF1E293B);
        BriansKernel::fb_draw_string(g_fb, static_cast<uint32_t>(w.x + 20), static_cast<uint32_t>(w.y + 46),
                                     "[..] Up", 0xFF38B6FF, 0xFF1E293B);
        BriansKernel::fb_draw_string(g_fb, static_cast<uint32_t>(w.x + 120), static_cast<uint32_t>(w.y + 46),
                                     pathBuf, 0xFFFFB703, 0xFF0F172A);

        g_expItemCount = 0;
        BriansKernel::VfsNode* cwd = BriansKernel::ramfs_cwd();
        BriansKernel::VfsNode* child = cwd ? cwd->firstChild : nullptr;
        uint32_t ry = static_cast<uint32_t>(w.y + 76);
        while (child && g_expItemCount < 9) {
            g_expItems[g_expItemCount++] = child;
            uint32_t rowBg = (g_expItemCount % 2 == 0) ? 0xFF162033 : 0xFF111927;
            BriansKernel::fb_fill_rect(g_fb, static_cast<uint32_t>(w.x + 12), ry, w.w - 24, 24, rowBg);
            BriansKernel::fb_draw_string(g_fb, static_cast<uint32_t>(w.x + 20), ry + 4,
                                         child->isDirectory ? "[DIR] " : "[FILE]",
                                         child->isDirectory ? 0xFFFFB703 : 0xFF2EC4B6, rowBg);
            BriansKernel::fb_draw_string(g_fb, static_cast<uint32_t>(w.x + 76), ry + 4,
                                         child->name, 0xFFE2E8F0, rowBg);
            ry += 28;
            child = child->nextSibling;
        }
    }
}

} // namespace

namespace BriansKernel {

void compositor_init(const FramebufferInfo& fb) {
    g_fb = fb;
    g_wins[0] = { WindowId::Terminal, "BriansOS Terminal (AGPLv3)", 0xFF38B6FF, 70,  60, 660, 420, true, false };
    g_wins[1] = { WindowId::Explorer, "File Explorer (This PC)",    0xFFFFB703, 520, 140, 660, 420, true, false };
    g_zOrder[0] = 1;
    g_zOrder[1] = 0; // Terminal starts focused on top
}

bool compositor_is_terminal_visible() {
    return g_wins[0].open && !g_wins[0].minimized;
}

void compositor_get_terminal_rect(uint32_t& outX, uint32_t& outY, uint32_t& outW, uint32_t& outH) {
    outX = static_cast<uint32_t>(g_wins[0].x + 12);
    outY = static_cast<uint32_t>(g_wins[0].y + 42);
    outW = g_wins[0].w - 24;
    outH = g_wins[0].h - 50;
}

void compositor_render_all() {
    if (!g_fb.available) return;

    // 1. Wallpaper gradient
    for (uint32_t y = 0; y < g_fb.height; ++y) {
        uint8_t r = static_cast<uint8_t>(10 + (y * 18) / g_fb.height);
        uint8_t g = static_cast<uint8_t>(36 + (y * 54) / g_fb.height);
        uint8_t b = static_cast<uint8_t>(84 + (y * 96) / g_fb.height);
        uint32_t color = (0xFFU << 24) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
        for (uint32_t x = 0; x < g_fb.width; ++x) {
            volatile uint32_t* row = reinterpret_cast<volatile uint32_t*>(g_fb.addr + static_cast<uint64_t>(y) * g_fb.pitch);
            row[x] = color;
        }
    }

    // 2. Render windows back-to-front
    draw_window_frame(g_wins[g_zOrder[0]], false);
    draw_window_frame(g_wins[g_zOrder[1]], true);

    // 3. Bottom Centered Taskbar
    uint32_t tbH = 48;
    uint32_t tbY = g_fb.height - tbH;
    fb_fill_rect(g_fb, 0, tbY, g_fb.width, tbH, 0xFF0D1321);

    uint32_t startX = (g_fb.width / 2) - 140;
    uint32_t startY = tbY + 12;
    fb_fill_rect(g_fb, startX,      startY,      10, 10, 0xFF38B6FF);
    fb_fill_rect(g_fb, startX + 12, startY,      10, 10, 0xFF38B6FF);
    fb_fill_rect(g_fb, startX,      startY + 12, 10, 10, 0xFF38B6FF);
    fb_fill_rect(g_fb, startX + 12, startY + 12, 10, 10, 0xFF38B6FF);

    // Taskbar App Pills (Terminal & Explorer)
    fb_fill_rect(g_fb, startX + 38, tbY + 8, 104, 32, g_wins[0].open ? 0xFF1E293B : 0xFF111827);
    fb_draw_string(g_fb, startX + 48, tbY + 16, "Terminal", 0xFF38B6FF, g_wins[0].open ? 0xFF1E293B : 0xFF111827);

    fb_fill_rect(g_fb, startX + 152, tbY + 8, 104, 32, g_wins[1].open ? 0xFF1E293B : 0xFF111827);
    fb_draw_string(g_fb, startX + 162, tbY + 16, "Explorer", 0xFFFFB703, g_wins[1].open ? 0xFF1E293B : 0xFF111827);

    fb_draw_string(g_fb, g_fb.width - 140, tbY + 16, "AGPLv3 | x86_64", 0xFF94A3B8, 0xFF0D1321);

    draw_start_menu_popup();
    if (compositor_is_terminal_visible()) {
        console_redraw_buffer();
    }
}

void compositor_open_window(WindowId id) {
    int idx = static_cast<int>(id);
    g_wins[idx].open = true;
    g_wins[idx].minimized = false;
    bring_to_front(idx);
    compositor_render_all();
}

void compositor_toggle_minimize(WindowId id) {
    int idx = static_cast<int>(id);
    if (!g_wins[idx].open) {
        g_wins[idx].open = true;
        g_wins[idx].minimized = false;
        bring_to_front(idx);
    } else {
        g_wins[idx].minimized = !g_wins[idx].minimized;
        if (!g_wins[idx].minimized) bring_to_front(idx);
    }
    compositor_render_all();
}

void compositor_on_mouse_down(uint32_t x, uint32_t y) {
    g_draggingWinIdx = -1;
    uint32_t tbY = g_fb.height - 48;
    uint32_t startX = (g_fb.width / 2) - 140;

    // Taskbar Start Button & Pills
    if (y >= tbY) {
        if (x >= startX - 6 && x <= startX + 28) {
            g_startMenuOpen = !g_startMenuOpen;
            compositor_render_all();
            return;
        }
        if (x >= startX + 38 && x <= startX + 142) {
            compositor_toggle_minimize(WindowId::Terminal);
            return;
        }
        if (x >= startX + 152 && x <= startX + 256) {
            compositor_toggle_minimize(WindowId::Explorer);
            return;
        }
        return;
    }

    // Check windows top-to-bottom
    for (int z = 1; z >= 0; --z) {
        int idx = g_zOrder[z];
        CompWindow& w = g_wins[idx];
        if (!w.open || w.minimized) continue;

        if (x >= static_cast<uint32_t>(w.x) && x <= static_cast<uint32_t>(w.x + w.w) &&
            y >= static_cast<uint32_t>(w.y) && y <= static_cast<uint32_t>(w.y + w.h)) {

            bring_to_front(idx);

            // Title bar hit?
            if (y <= static_cast<uint32_t>(w.y + 34)) {
                // Close [X]
                if (x >= static_cast<uint32_t>(w.x + w.w - 30) && x <= static_cast<uint32_t>(w.x + w.w - 10)) {
                    w.open = false;
                    compositor_render_all();
                    return;
                }
                // Minimize [_]
                if (x >= static_cast<uint32_t>(w.x + w.w - 58) && x <= static_cast<uint32_t>(w.x + w.w - 38)) {
                    w.minimized = true;
                    compositor_render_all();
                    return;
                }
                g_draggingWinIdx = idx;
                g_dragOffsetX = static_cast<int32_t>(x) - w.x;
                g_dragOffsetY = static_cast<int32_t>(y) - w.y;
                compositor_render_all();
                return;
            }

            // Explorer client clicks
            if (w.id == WindowId::Explorer) {
                if (x >= static_cast<uint32_t>(w.x + 12) && x <= static_cast<uint32_t>(w.x + 108) &&
                    y >= static_cast<uint32_t>(w.y + 42) && y <= static_cast<uint32_t>(w.y + 66)) {
                    ramfs_cd("..");
                    compositor_render_all();
                    return;
                }
                uint32_t ry = static_cast<uint32_t>(w.y + 76);
                for (int i = 0; i < g_expItemCount; ++i) {
                    if (y >= ry && y <= ry + 24) {
                        VfsNode* node = g_expItems[i];
                        if (node->isDirectory) {
                            ramfs_cd(node->name);
                            compositor_render_all();
                        } else {
                            bring_to_front(0);
                            g_wins[0].open = true;
                            g_wins[0].minimized = false;
                            compositor_render_all();
                            size_t len = 0;
                            while (node->name[len] != '\0') ++len;
                            bool isExe = (len > 4 && node->name[len - 4] == '.' && node->name[len - 3] == 'e');
                            if (isExe) {
                                pe_execute_buffer(node->data, node->size);
                            } else if (node->data) {
                                console_print(reinterpret_cast<const char*>(node->data));
                            }
                            console_print("\nC:\\> ");
                        }
                        return;
                    }
                    ry += 28;
                }
            }

            compositor_render_all();
            return;
        }
    }
}

void compositor_on_mouse_move(uint32_t x, uint32_t y, bool leftPressed) {
    if (!leftPressed) {
        g_draggingWinIdx = -1;
        return;
    }
    if (g_draggingWinIdx < 0) return;

    CompWindow& w = g_wins[g_draggingWinIdx];
    int32_t nx = static_cast<int32_t>(x) - g_dragOffsetX;
    int32_t ny = static_cast<int32_t>(y) - g_dragOffsetY;

    if (nx < 4) nx = 4;
    if (ny < 4) ny = 4;
    if (nx + static_cast<int32_t>(w.w) > static_cast<int32_t>(g_fb.width - 4)) {
        nx = static_cast<int32_t>(g_fb.width - w.w - 4);
    }
    if (ny + static_cast<int32_t>(w.h) > static_cast<int32_t>(g_fb.height - 52)) {
        ny = static_cast<int32_t>(g_fb.height - w.h - 52);
    }

    if (nx != w.x || ny != w.y) {
        w.x = nx;
        w.y = ny;
        compositor_render_all();
    }
}

} // namespace BriansKernel

namespace {

constexpr size_t MAX_USER_WINDOWS = 4;

struct UserWindow {
    bool     active;
    uint32_t hwnd;
    uint32_t x, y, w, h;
    char     title[48];
    uint32_t bgColor;
};

UserWindow g_userWindows[MAX_USER_WINDOWS];
int        g_dragUserWinIdx = -1;
int32_t    g_dragUserOffX = 0;
int32_t    g_dragUserOffY = 0;

void render_user_windows() {
    if (!g_fb.available) return;
    for (size_t i = 0; i < MAX_USER_WINDOWS; ++i) {
        const UserWindow& uw = g_userWindows[i];
        if (!uw.active) continue;

        // Window frame, shadow border, title bar & close button [X]
        BriansKernel::fb_fill_rect(g_fb, uw.x - 2, uw.y - 2, uw.w + 4, uw.h + 4, 0xFF38B6FF);
        BriansKernel::fb_fill_rect(g_fb, uw.x, uw.y, uw.w, 30, 0xFF1E293B);
        BriansKernel::fb_draw_string(g_fb, uw.x + 12, uw.y + 8, uw.title, 0xFFF8FAFC, 0xFF1E293B);

        // Close button [X]
        BriansKernel::fb_fill_rect(g_fb, uw.x + uw.w - 28, uw.y + 5, 22, 20, 0xFFDC2626);
        BriansKernel::fb_draw_string(g_fb, uw.x + uw.w - 21, uw.y + 7, "X", 0xFFFFFFFF, 0xFFDC2626);

        // Client area background
        BriansKernel::fb_fill_rect(g_fb, uw.x, uw.y + 30, uw.w, uw.h - 30, uw.bgColor);
    }
}

} // namespace

namespace BriansKernel {

uint32_t compositor_create_user_window(const char* title, uint32_t width, uint32_t height) {
    if (!g_fb.available) return 0;
    if (width < 180) width = 180;
    if (width > 800) width = 800;
    if (height < 100) height = 100;
    if (height > 520) height = 520;

    for (size_t i = 0; i < MAX_USER_WINDOWS; ++i) {
        if (!g_userWindows[i].active) {
            UserWindow& uw = g_userWindows[i];
            uw.active  = true;
            uw.hwnd    = static_cast<uint32_t>(i + 1);
            uw.x       = 260 + static_cast<uint32_t>(i) * 36;
            uw.y       = 110 + static_cast<uint32_t>(i) * 32;
            uw.w       = width;
            uw.h       = height;
            uw.bgColor = 0xFF0F172A;

            size_t t = 0;
            while (title && title[t] != '\0' && t < 47) {
                uw.title[t] = title[t];
                ++t;
            }
            uw.title[t] = '\0';

            render_user_windows();
            return uw.hwnd;
        }
    }
    return 0;
}

void compositor_draw_user_text(uint32_t hwnd, uint32_t x, uint32_t y, const char* text, uint32_t fgColor) {
    if (!g_fb.available || hwnd == 0 || hwnd > MAX_USER_WINDOWS || !text) return;
    const UserWindow& uw = g_userWindows[hwnd - 1];
    if (!uw.active) return;

    uint32_t absX = uw.x + 12 + x;
    uint32_t absY = uw.y + 38 + y;
    if (absX + 8 < uw.x + uw.w && absY + 16 < uw.y + uw.h) {
        fb_draw_string(g_fb, absX, absY, text, fgColor, uw.bgColor);
    }
}

void compositor_fill_user_rect(uint32_t hwnd, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (!g_fb.available || hwnd == 0 || hwnd > MAX_USER_WINDOWS) return;
    const UserWindow& uw = g_userWindows[hwnd - 1];
    if (!uw.active) return;

    uint32_t absX = uw.x + 12 + x;
    uint32_t absY = uw.y + 38 + y;
    if (absX + w <= uw.x + uw.w && absY + h <= uw.y + uw.h) {
        fb_fill_rect(g_fb, absX, absY, w, h, color);
    }
}

} // namespace BriansKernel
