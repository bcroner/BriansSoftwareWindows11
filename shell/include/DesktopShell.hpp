// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

#include <string>
#include <vector>
#include <functional>

namespace BriansOS {

enum class SnapState {
    None,
    LeftHalf,
    RightHalf,
    Maximized
};

struct ShellWindow {
    int id;
    std::string title;
    std::string appType; // "explorer", "terminal", "notepad", "settings"
    float x, y;
    float width, height;
    float restoreX, restoreY, restoreW, restoreH;
    bool open = true;
    bool minimized = false;
    SnapState snap = SnapState::None;
    std::string buffer;
};

class DesktopShell {
public:
    DesktopShell();
    void render(float screenWidth, float screenHeight, bool& running);
    void launchApp(const std::string& title, const std::string& appType);

private:
    void renderWallpaper(float screenWidth, float screenHeight);
    void renderDesktopIcons();
    void renderWindows(float screenWidth, float workAreaHeight);
    void renderSnapPreview(float screenWidth, float workAreaHeight);
    void renderTaskbar(float screenWidth, float screenHeight, bool& running);
    void renderStartMenu(float screenWidth, float screenHeight, bool& running);

    void applySnap(ShellWindow& win, SnapState state, float screenWidth, float workAreaHeight);

    std::vector<ShellWindow> m_windows;
    int m_nextWindowId = 1;
    int m_focusedWindowId = -1;
    bool m_startMenuOpen = false;
    SnapState m_pendingSnap = SnapState::None;

    static constexpr float TASKBAR_HEIGHT = 48.0f;
};

} // namespace BriansOS
