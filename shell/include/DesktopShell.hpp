// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace BriansOS {

enum class SnapState {
    None,
    LeftHalf,
    RightHalf,
    Maximized
};

struct FolderItem {
    std::string name;
    bool isDirectory;
    uintmax_t size;
};

struct ShellWindow {
    int id = 0;
    std::string title;
    std::string appType; // "explorer", "terminal", "notepad", "settings"
    float x = 0, y = 0;
    float width = 0, height = 0;
    float restoreX = 0, restoreY = 0, restoreW = 0, restoreH = 0;
    bool open = true;
    bool minimized = false;
    bool place = true; // apply x, y, width and height on the next frame
    SnapState snap = SnapState::None;

    std::string text;      // terminal output or document
    std::string input;     // terminal command line or notepad file name
    std::string status;
    std::filesystem::path path; // folder shown, working folder or document
    std::vector<FolderItem> items;
    std::string selected;
    std::vector<std::string> history;
    int  historyAt = 0;
    bool dirty = false;
    bool scrollToEnd = false;
    bool grabFocus = false;
    bool confirmClose = false;
};

class DesktopShell {
public:
    DesktopShell();
    void render(float screenWidth, float screenHeight, bool& running);
    ShellWindow& launchApp(const std::string& appType, const std::filesystem::path& path = {});

    // True when nothing would be lost; otherwise asks about the unsaved document.
    bool requestQuit();

    // One terminal command, independent of drawing.
    void runCommand(ShellWindow& win, const std::string& line);

private:
    void renderWallpaper(float screenWidth, float screenHeight);
    void renderDesktopIcons();
    void renderWindows(float screenWidth, float workAreaHeight);
    void renderSnapPreview(float screenWidth, float workAreaHeight);
    void renderTaskbar(float screenWidth, float screenHeight);
    void renderStartMenu(float screenWidth, float screenHeight, bool& running);

    void renderExplorer(ShellWindow& win);
    void renderTerminal(ShellWindow& win);
    void renderNotepad(ShellWindow& win);
    void renderSettings();

    void applySnap(ShellWindow& win, SnapState state, float screenWidth, float workAreaHeight);
    void openFolder(ShellWindow& win, const std::filesystem::path& path);
    bool loadDocument(ShellWindow& win, const std::filesystem::path& path);
    bool saveDocument(ShellWindow& win);

    std::vector<ShellWindow> m_windows;
    // Windows asked for while m_windows is being drawn open on the next frame.
    std::vector<std::pair<std::string, std::filesystem::path>> m_pending;
    int m_nextWindowId = 1;
    int m_focusedWindowId = -1;
    int m_focusRequest = -1;
    bool m_startMenuOpen = false;
    SnapState m_pendingSnap = SnapState::None;
    int m_snapWindowId = -1;

    static constexpr float TASKBAR_HEIGHT = 48.0f;
};

} // namespace BriansOS
