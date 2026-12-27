// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "explorer.hpp"
#include "ramfs.hpp"
#include "pe_exec.hpp"
#include "keyboard.hpp"

namespace {

bool g_explorerOpen = false;
BriansKernel::VfsNode* g_items[12];
int g_itemCount = 0;

constexpr uint32_t WIN_W = 760;
constexpr uint32_t WIN_H = 460;
constexpr uint32_t WIN_X = (1280 - WIN_W) / 2;
constexpr uint32_t WIN_Y = (720 - WIN_H) / 2 - 20;

void explorer_render(const BriansKernel::FramebufferInfo& fb) {
    if (!fb.available) return;

    BriansKernel::fb_fill_rect(fb, WIN_X - 2, WIN_Y - 2, WIN_W + 4, WIN_H + 4, 0xFFFFB703);
    BriansKernel::fb_fill_rect(fb, WIN_X, WIN_Y, WIN_W, 36, 0xFF1E293B);
    BriansKernel::fb_fill_rect(fb, WIN_X, WIN_Y + 36, WIN_W, WIN_H - 36, 0xFF0F172A);
    BriansKernel::fb_fill_rect(fb, WIN_X + WIN_W - 32, WIN_Y + 8, 20, 20, 0xFFE63946);

    char pathBuf[128];
    BriansKernel::ramfs_get_cwd_path(pathBuf, sizeof(pathBuf));
    BriansKernel::fb_draw_string(fb, WIN_X + 14, WIN_Y + 10, "File Explorer - ", 0xFFFFB703, 0xFF1E293B);
    BriansKernel::fb_draw_string(fb, WIN_X + 142, WIN_Y + 10, pathBuf, 0xFFF8FAFC, 0xFF1E293B);
    BriansKernel::fb_draw_char(fb, WIN_X + WIN_W - 26, WIN_Y + 10, 'X', 0xFFFFFFFF, 0xFFE63946);

    // Up/Back button
    BriansKernel::fb_fill_rect(fb, WIN_X + 16, WIN_Y + 46, 110, 28, 0xFF1E293B);
    BriansKernel::fb_draw_string(fb, WIN_X + 26, WIN_Y + 52, "[..] Up Dir", 0xFF38B6FF, 0xFF1E293B);
    BriansKernel::fb_draw_string(fb, WIN_X + 145, WIN_Y + 52, "Click folder to open, or .exe/.txt to launch", 0xFF94A3B8, 0xFF0F172A);

    g_itemCount = 0;
    BriansKernel::VfsNode* cwd = BriansKernel::ramfs_cwd();
    BriansKernel::VfsNode* child = cwd ? cwd->firstChild : nullptr;

    uint32_t rowY = WIN_Y + 86;
    while (child && g_itemCount < 12) {
        g_items[g_itemCount++] = child;

        uint32_t rowBg = (g_itemCount % 2 == 0) ? 0xFF162033 : 0xFF111927;
        BriansKernel::fb_fill_rect(fb, WIN_X + 16, rowY, WIN_W - 32, 26, rowBg);

        if (child->isDirectory) {
            BriansKernel::fb_draw_string(fb, WIN_X + 24, rowY + 5, "[DIR] ", 0xFFFFB703, rowBg);
            BriansKernel::fb_draw_string(fb, WIN_X + 80, rowY + 5, child->name, 0xFFF8FAFC, rowBg);
        } else {
            BriansKernel::fb_draw_string(fb, WIN_X + 24, rowY + 5, "[FILE]", 0xFF2EC4B6, rowBg);
            BriansKernel::fb_draw_string(fb, WIN_X + 80, rowY + 5, child->name, 0xFFE2E8F0, rowBg);
        }

        rowY += 30;
        child = child->nextSibling;
    }
}

} // namespace

namespace BriansKernel {

bool explorer_is_open() {
    return g_explorerOpen;
}

void explorer_open(const FramebufferInfo& fb) {
    g_explorerOpen = true;
    explorer_render(fb);
}

void explorer_close(const FramebufferInfo& fb) {
    g_explorerOpen = false;
    fb_draw_desktop_scene(fb);
    console_clear();
    console_print("Returned to Kernel Terminal.\nC:\\> ");
}

bool explorer_handle_click(const FramebufferInfo& fb, uint32_t x, uint32_t y) {
    if (!g_explorerOpen) return false;

    // Close [X] button
    if (x >= WIN_X + WIN_W - 32 && x <= WIN_X + WIN_W - 12 &&
        y >= WIN_Y + 8 && y <= WIN_Y + 28) {
        explorer_close(fb);
        return true;
    }

    // [..] Up Dir button
    if (x >= WIN_X + 16 && x <= WIN_X + 126 &&
        y >= WIN_Y + 46 && y <= WIN_Y + 74) {
        ramfs_cd("..");
        explorer_render(fb);
        return true;
    }

    // Item rows
    uint32_t rowY = WIN_Y + 86;
    for (int i = 0; i < g_itemCount; ++i) {
        if (x >= WIN_X + 16 && x <= WIN_X + WIN_W - 16 &&
            y >= rowY && y <= rowY + 26) {
            VfsNode* node = g_items[i];
            if (node->isDirectory) {
                ramfs_cd(node->name);
                explorer_render(fb);
            } else {
                // Close explorer and execute/display file in terminal
                g_explorerOpen = false;
                fb_draw_desktop_scene(fb);
                console_clear();
                size_t len = 0;
                while (node->name[len] != '\0') ++len;
                bool isExe = (len > 4 &&
                              node->name[len - 4] == '.' &&
                              node->name[len - 3] == 'e' &&
                              node->name[len - 2] == 'x' &&
                              node->name[len - 1] == 'e');
                if (isExe) {
                    pe_execute_buffer(node->data, node->size);
                } else if (node->data) {
                    console_print(reinterpret_cast<const char*>(node->data));
                }
                console_print("\nC:\\> ");
            }
            return true;
        }
        rowY += 30;
    }

    return true;
}

} // namespace BriansKernel
