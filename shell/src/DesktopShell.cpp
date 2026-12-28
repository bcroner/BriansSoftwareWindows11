// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "DesktopShell.hpp"
#include "imgui.h"
#include <ctime>
#include <cstdio>
#include <algorithm>

namespace BriansOS {

DesktopShell::DesktopShell() {
    launchApp("File Explorer", "explorer");
    launchApp("BriansOS Terminal", "terminal");
}

void DesktopShell::launchApp(const std::string& title, const std::string& appType) {
    ShellWindow win;
    win.id = m_nextWindowId++;
    win.title = title;
    win.appType = appType;
    win.x = 120.0f + (win.id * 30.0f);
    win.y = 80.0f + (win.id * 30.0f);
    win.width = 640.0f;
    win.height = 420.0f;
    win.restoreX = win.x;
    win.restoreY = win.y;
    win.restoreW = win.width;
    win.restoreH = win.height;

    if (appType == "terminal") {
        win.buffer = "BriansSoftwareWindows11 [Version 0.1.0-AGPLv3]\n(c) 2026 Brian Croner / Brians Software. All rights reserved.\n\nC:\\Users\\Admin> _";
    } else if (appType == "notepad") {
        win.buffer = "Welcome to BriansSoftwareWindows11!\nLicensed under GNU AGPL-3.0-or-later.";
    }

    m_windows.push_back(win);
    m_focusedWindowId = win.id;
    m_startMenuOpen = false;
}

void DesktopShell::applySnap(ShellWindow& win, SnapState state, float screenWidth, float workAreaHeight) {
    if (win.snap == SnapState::None && state != SnapState::None) {
        win.restoreX = win.x;
        win.restoreY = win.y;
        win.restoreW = win.width;
        win.restoreH = win.height;
    }

    win.snap = state;
    switch (state) {
        case SnapState::LeftHalf:
            win.x = 0.0f;
            win.y = 0.0f;
            win.width = screenWidth * 0.5f;
            win.height = workAreaHeight;
            break;
        case SnapState::RightHalf:
            win.x = screenWidth * 0.5f;
            win.y = 0.0f;
            win.width = screenWidth * 0.5f;
            win.height = workAreaHeight;
            break;
        case SnapState::Maximized:
            win.x = 0.0f;
            win.y = 0.0f;
            win.width = screenWidth;
            win.height = workAreaHeight;
            break;
        case SnapState::None:
            win.x = win.restoreX;
            win.y = win.restoreY;
            win.width = win.restoreW;
            win.height = win.restoreH;
            break;
    }
}

void DesktopShell::render(float screenWidth, float screenHeight, bool& running) {
    float workAreaHeight = screenHeight - TASKBAR_HEIGHT;

    renderWallpaper(screenWidth, screenHeight);
    renderDesktopIcons();
    renderSnapPreview(screenWidth, workAreaHeight);
    renderWindows(screenWidth, workAreaHeight);
    renderTaskbar(screenWidth, screenHeight, running);

    if (m_startMenuOpen) {
        renderStartMenu(screenWidth, screenHeight, running);
    }

    m_windows.erase(
        std::remove_if(m_windows.begin(), m_windows.end(), [](const ShellWindow& w) { return !w.open; }),
        m_windows.end()
    );
}

void DesktopShell::renderWallpaper(float screenWidth, float screenHeight) {
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    ImU32 topLeft = IM_COL32(14, 42, 88, 255);
    ImU32 topRight = IM_COL32(28, 92, 168, 255);
    ImU32 bottomRight = IM_COL32(10, 25, 56, 255);
    ImU32 bottomLeft = IM_COL32(18, 64, 130, 255);

    bg->AddRectFilledMultiColor(
        ImVec2(0, 0),
        ImVec2(screenWidth, screenHeight),
        topLeft, topRight, bottomRight, bottomLeft
    );
}

void DesktopShell::renderDesktopIcons() {
    ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(110, 320), ImGuiCond_Always);
    ImGui::Begin("##DesktopIcons", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);

    if (ImGui::Button("This PC\n(Explorer)", ImVec2(90, 56))) {
        launchApp("File Explorer", "explorer");
    }
    ImGui::Spacing();
    if (ImGui::Button("Terminal\n(CMD)", ImVec2(90, 56))) {
        launchApp("BriansOS Terminal", "terminal");
    }
    ImGui::Spacing();
    if (ImGui::Button("Notepad\n(Editor)", ImVec2(90, 56))) {
        launchApp("Notepad", "notepad");
    }
    ImGui::Spacing();
    if (ImGui::Button("System\nSettings", ImVec2(90, 56))) {
        launchApp("Settings", "settings");
    }

    ImGui::End();
}

void DesktopShell::renderSnapPreview(float screenWidth, float workAreaHeight) {
    if (m_pendingSnap == SnapState::None) return;

    ImDrawList* fg = ImGui::GetForegroundDrawList();
    ImVec2 pMin(0, 0), pMax(0, 0);

    if (m_pendingSnap == SnapState::LeftHalf) {
        pMin = ImVec2(8, 8);
        pMax = ImVec2(screenWidth * 0.5f - 4, workAreaHeight - 8);
    } else if (m_pendingSnap == SnapState::RightHalf) {
        pMin = ImVec2(screenWidth * 0.5f + 4, 8);
        pMax = ImVec2(screenWidth - 8, workAreaHeight - 8);
    } else if (m_pendingSnap == SnapState::Maximized) {
        pMin = ImVec2(8, 8);
        pMax = ImVec2(screenWidth - 8, workAreaHeight - 8);
    }

    fg->AddRectFilled(pMin, pMax, IM_COL32(255, 255, 255, 35), 8.0f);
    fg->AddRect(pMin, pMax, IM_COL32(120, 190, 255, 180), 8.0f, 0, 2.0f);
}

void DesktopShell::renderWindows(float screenWidth, float workAreaHeight) {
    m_pendingSnap = SnapState::None;

    for (auto& win : m_windows) {
        if (!win.open || win.minimized) continue;

        ImGui::SetNextWindowPos(ImVec2(win.x, win.y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(win.width, win.height), ImGuiCond_Always);

        std::string winLabel = win.title + "###Win" + std::to_string(win.id);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
        if (win.snap != SnapState::None) {
            flags |= ImGuiWindowFlags_NoResize;
        }

        if (ImGui::Begin(winLabel.c_str(), &win.open, flags)) {
            if (ImGui::IsWindowFocused()) {
                m_focusedWindowId = win.id;
            }

            ImGui::SameLine(ImGui::GetWindowWidth() - 135.0f);
            if (ImGui::SmallButton("_")) {
                win.minimized = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(win.snap == SnapState::Maximized ? "Restore" : "Max")) {
                applySnap(win, win.snap == SnapState::Maximized ? SnapState::None : SnapState::Maximized, screenWidth, workAreaHeight);
            }
            ImGui::Separator();

            ImVec2 pos = ImGui::GetWindowPos();
            ImVec2 size = ImGui::GetWindowSize();
            win.x = pos.x;
            win.y = std::min(pos.y, workAreaHeight - 32.0f);
            win.width = size.x;
            win.height = size.y;

            if (ImGui::IsWindowFocused() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                ImVec2 mouse = ImGui::GetMousePos();
                if (mouse.x <= 8.0f) {
                    m_pendingSnap = SnapState::LeftHalf;
                } else if (mouse.x >= screenWidth - 8.0f) {
                    m_pendingSnap = SnapState::RightHalf;
                } else if (mouse.y <= 4.0f) {
                    m_pendingSnap = SnapState::Maximized;
                }
            }

            if (m_pendingSnap != SnapState::None && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && m_focusedWindowId == win.id) {
                applySnap(win, m_pendingSnap, screenWidth, workAreaHeight);
                m_pendingSnap = SnapState::None;
            }

            if (win.appType == "explorer") {
                ImGui::Text("Address: C:\\Users\\Admin\\Desktop");
                ImGui::Separator();
                ImGui::Columns(2, "ExplorerCols", true);
                ImGui::SetColumnWidth(0, 150.0f);
                ImGui::Selectable("Quick Access", true);
                ImGui::Selectable("Desktop");
                ImGui::Selectable("Documents");
                ImGui::Selectable("Local Disk (C:)");
                ImGui::NextColumn();
                ImGui::Text("[DIR]  kernel");
                ImGui::Text("[DIR]  win32-layer");
                ImGui::Text("[DIR]  shell");
                ImGui::Text("[FILE] LICENSE (GNU AGPL-3.0-or-later)");
                ImGui::Text("[FILE] CMakeLists.txt");
                ImGui::Columns(1);
            } else if (win.appType == "terminal" || win.appType == "notepad") {
                char buf[4096];
                std::snprintf(buf, sizeof(buf), "%s", win.buffer.c_str());
                if (ImGui::InputTextMultiline("##Editor", buf, sizeof(buf), ImVec2(-1, -1))) {
                    win.buffer = buf;
                }
            } else if (win.appType == "settings") {
                ImGui::Text("BriansSoftwareWindows11 Pro - System Specifications");
                ImGui::Separator();
                ImGui::BulletText("Edition: BriansSoftwareWindows11 Pro (Clean-Room Build)");
                ImGui::BulletText("License: GNU Affero General Public License v3.0 or later");
                ImGui::BulletText("Architecture: Hybrid NT-Compatible / POSIX Subsystem");
                ImGui::BulletText("Compositor: OpenGL 3.3 Hardware Accelerated Shell");
            }
        }
        ImGui::End();
    }
}

void DesktopShell::renderTaskbar(float screenWidth, float screenHeight, bool& running) {
    (void)running;
    ImGui::SetNextWindowPos(ImVec2(0, screenHeight - TASKBAR_HEIGHT), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(screenWidth, TASKBAR_HEIGHT), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.11f, 0.18f, 0.94f));
    ImGui::Begin("##Taskbar", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    float totalButtonsWidth = 100.0f + (m_windows.size() * 115.0f);
    float startX = std::max(12.0f, (screenWidth - totalButtonsWidth) * 0.5f);
    ImGui::SetCursorPosX(startX);

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.45f, 0.85f, 1.0f));
    if (ImGui::Button("Start", ImVec2(80, 32))) {
        m_startMenuOpen = !m_startMenuOpen;
    }
    ImGui::PopStyleColor();

    for (auto& win : m_windows) {
        ImGui::SameLine();
        if (ImGui::Button(win.title.c_str(), ImVec2(110, 32))) {
            win.minimized = !win.minimized;
            m_focusedWindowId = win.id;
        }
    }

    std::time_t now = std::time(nullptr);
    std::tm* local = std::localtime(&now);
    char timeBuf[32];
    std::strftime(timeBuf, sizeof(timeBuf), "%I:%M %p\n%m/%d/%Y", local);

    ImGui::SameLine(screenWidth - 95.0f);
    ImGui::Text("%s", timeBuf);

    ImGui::End();
    ImGui::PopStyleColor();
}

void DesktopShell::renderStartMenu(float screenWidth, float screenHeight, bool& running) {
    float menuW = 460.0f;
    float menuH = 420.0f;
    float menuX = (screenWidth - menuW) * 0.5f;
    float menuY = screenHeight - TASKBAR_HEIGHT - menuH - 12.0f;

    ImGui::SetNextWindowPos(ImVec2(menuX, menuY), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(menuW, menuH), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.10f, 0.14f, 0.22f, 0.97f));
    ImGui::Begin("##StartMenu", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    ImGui::Text("Pinned Applications");
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::Button("File Explorer", ImVec2(135, 64))) launchApp("File Explorer", "explorer");
    ImGui::SameLine();
    if (ImGui::Button("Terminal", ImVec2(135, 64))) launchApp("BriansOS Terminal", "terminal");
    ImGui::SameLine();
    if (ImGui::Button("Notepad", ImVec2(135, 64))) launchApp("Notepad", "notepad");

    ImGui::Spacing();
    if (ImGui::Button("Settings", ImVec2(135, 64))) launchApp("Settings", "settings");

    ImGui::SetCursorPosY(menuH - 48.0f);
    ImGui::Separator();
    ImGui::Text("User: Admin (AGPL-3.0-or-later)");
    ImGui::SameLine(menuW - 110.0f);
    if (ImGui::Button("Shut Down", ImVec2(95, 28))) {
        running = false;
    }

    ImGui::End();
    ImGui::PopStyleColor();
}

} // namespace BriansOS
