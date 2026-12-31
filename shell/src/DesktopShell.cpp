// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "DesktopShell.hpp"
#include "imgui.h"
#include "InputString.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace BriansOS {

namespace {

constexpr uintmax_t MAX_DOCUMENT = 4 * 1024 * 1024;

fs::path homeFolder() {
    const char* home = std::getenv("HOME");
#ifdef _WIN32
    if (!home) home = std::getenv("USERPROFILE");
#endif
    std::error_code ec;
    if (home && fs::is_directory(home, ec)) return home;
    return fs::current_path(ec);
}

std::string sizeText(uintmax_t n) {
    char b[32];
    if (n < 1024) std::snprintf(b, sizeof(b), "%ju B", n);
    else if (n < 1024 * 1024) std::snprintf(b, sizeof(b), "%.1f KB", static_cast<double>(n) / 1024);
    else std::snprintf(b, sizeof(b), "%.1f MB", static_cast<double>(n) / (1024 * 1024));
    return b;
}

bool readFolder(const fs::path& path, std::vector<FolderItem>& out, std::string& error) {
    std::error_code ec;
    fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) {
        error = ec.message();
        return false;
    }
    out.clear();
    for (; it != end; it.increment(ec)) {
        if (ec) break;
        std::error_code e2;
        bool dir = it->is_directory(e2);
        uintmax_t size = !dir && it->is_regular_file(e2) ? it->file_size(e2) : 0;
        out.push_back({ it->path().filename().string(), dir, e2 ? 0 : size });
    }
    std::sort(out.begin(), out.end(), [](const FolderItem& a, const FolderItem& b) {
        return a.isDirectory != b.isDirectory ? a.isDirectory : a.name < b.name;
    });
    return true;
}

bool readText(const fs::path& path, std::string& out, std::string& error) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) { error = "That is not a readable file."; return false; }
    if (fs::file_size(path, ec) > MAX_DOCUMENT) { error = "The file is larger than 4 MB."; return false; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { error = "The file could not be opened."; return false; }
    out.assign(std::istreambuf_iterator<char>(f), {});
    if (out.find('\0') != std::string::npos) { error = "This is not a text file."; return false; }
    return true;
}

std::vector<std::string> splitArguments(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false, any = false;
    for (char c : line) {
        if (c == '"') { quoted = !quoted; any = true; }
        else if (c == ' ' && !quoted) { if (any) out.push_back(cur); cur.clear(); any = false; }
        else { cur += c; any = true; }
    }
    if (any) out.push_back(cur);
    return out;
}

} // namespace

DesktopShell::DesktopShell() {
    launchApp("explorer");
    launchApp("terminal");
}

ShellWindow& DesktopShell::launchApp(const std::string& appType, const fs::path& path) {
    ShellWindow win;
    win.id = m_nextWindowId++;
    win.appType = appType;
    float step = static_cast<float>((win.id - 1) % 8) * 30.0f;
    win.x = 150.0f + step;
    win.y = 60.0f + step;
    win.width = 640.0f;
    win.height = 420.0f;
    win.grabFocus = true;

    if (appType == "explorer") {
        win.title = "File Explorer";
        openFolder(win, path.empty() ? homeFolder() : path);
    } else if (appType == "terminal") {
        win.title = "BriansOS Terminal";
        win.path = path.empty() ? homeFolder() : path;
        win.text = "BriansSoftwareWindows11 [Version 0.2.0-AGPLv3]\n(c) 2026 Brian Croner / Brians Software\nType 'help' for commands.\n";
    } else if (appType == "notepad") {
        win.title = "Untitled - Notepad";
        if (!path.empty() && !loadDocument(win, path)) {
            std::error_code ec;
            if (!fs::exists(path, ec)) { // saving will create it
                win.input = path.string();
                win.title = path.filename().string() + " - Notepad";
                win.status = "New file.";
            }
        }
    } else {
        win.title = "Settings";
    }

    m_windows.push_back(std::move(win));
    m_focusedWindowId = m_focusRequest = m_windows.back().id;
    m_startMenuOpen = false;
    return m_windows.back();
}

bool DesktopShell::requestQuit() {
    for (ShellWindow& win : m_windows) {
        if (!win.dirty) continue;
        win.minimized = false;
        win.confirmClose = true;
        m_focusRequest = win.id;
        m_startMenuOpen = false;
        return false;
    }
    return true;
}

void DesktopShell::openFolder(ShellWindow& win, const fs::path& path) {
    std::vector<FolderItem> items;
    std::error_code ec;
    fs::path target = fs::weakly_canonical(path, ec);
    if (ec) target = path;
    if (!readFolder(target, items, win.status)) return; // stay where we were and show why
    win.path = target;
    win.items = std::move(items);
    win.selected.clear();
    win.status = std::to_string(win.items.size()) + (win.items.size() == 1 ? " item" : " items");
}

bool DesktopShell::loadDocument(ShellWindow& win, const fs::path& path) {
    std::string text;
    if (!readText(path, text, win.status)) return false;
    win.text = std::move(text);
    win.path = path;
    win.input = path.string();
    win.title = path.filename().string() + " - Notepad";
    win.dirty = false;
    win.status = "Opened.";
    return true;
}

bool DesktopShell::saveDocument(ShellWindow& win) {
    if (win.input.empty()) {
        win.status = "Type a file name first.";
        return false;
    }
    fs::path target = win.input;
    if (target.is_relative()) target = homeFolder() / target;
    // Write next to the target and swap it in, so a failed save keeps the old file.
    fs::path temp = target;
    temp += ".saving";
    std::error_code ec;
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        f << win.text;
        f.close();
        if (!f) {
            fs::remove(temp, ec);
            win.status = "The file could not be saved there.";
            return false;
        }
    }
    fs::rename(temp, target, ec);
    if (ec) {
        win.status = ec.message();
        fs::remove(temp, ec);
        return false;
    }
    win.path = target;
    win.input = target.string();
    win.title = target.filename().string() + " - Notepad";
    win.dirty = false;
    win.status = "Saved.";
    return true;
}

void DesktopShell::runCommand(ShellWindow& win, const std::string& line) {
    win.text += win.path.string() + "> " + line + "\n";
    win.scrollToEnd = true;
    std::vector<std::string> args = splitArguments(line);
    if (args.empty()) return;
    std::string cmd = args[0];
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto argument = [&](size_t i) { return win.path / fs::path(args[i]); }; // absolute paths replace the folder
    auto say = [&](const std::string& s) { win.text += s + "\n"; };
    std::string error;
    std::error_code ec;

    if (cmd == "help") {
        say("dir [FOLDER]  cd FOLDER  type FILE  mkdir FOLDER  copy FROM TO  del FILE\n"
            "echo TEXT  notepad [FILE]  explorer [FOLDER]  settings  ver  date  cls  exit");
    } else if (cmd == "ver") {
        say("BriansSoftwareWindows11 [Version 0.2.0-AGPLv3] hosted shell");
    } else if (cmd == "cls") {
        win.text.clear();
    } else if (cmd == "exit") {
        win.open = false;
    } else if (cmd == "date") {
        std::time_t now = std::time(nullptr);
        char b[64];
        std::strftime(b, sizeof(b), "%a %Y-%m-%d %H:%M:%S", std::localtime(&now));
        say(b);
    } else if (cmd == "echo") {
        say(line.size() > 5 ? line.substr(line.find_first_not_of(' ') + 5) : "");
    } else if (cmd == "dir" || cmd == "ls") {
        std::vector<FolderItem> items;
        if (!readFolder(args.size() > 1 ? argument(1) : win.path, items, error)) { say(error); return; }
        for (const FolderItem& i : items) {
            char b[32];
            std::snprintf(b, sizeof(b), "%12s  ", i.isDirectory ? "<DIR>" : sizeText(i.size).c_str());
            say(b + i.name);
        }
        say("       " + std::to_string(items.size()) + " items");
    } else if (cmd == "cd") {
        if (args.size() < 2) { say(win.path.string()); return; }
        fs::path target = fs::canonical(argument(1), ec);
        if (ec || !fs::is_directory(target, ec)) say("The system cannot find the path specified.");
        else win.path = target;
    } else if (cmd == "type" || cmd == "cat") {
        std::string text;
        if (args.size() < 2) say("Usage: type FILE");
        else if (readText(argument(1), text, error)) say(text);
        else say(error);
    } else if (cmd == "mkdir") {
        if (args.size() < 2) say("Usage: mkdir FOLDER");
        else if (!fs::create_directory(argument(1), ec)) say(ec ? ec.message() : "It already exists.");
    } else if (cmd == "copy") {
        if (args.size() < 3) { say("Usage: copy FROM TO"); return; }
        fs::path to = argument(2);
        if (fs::is_directory(to, ec)) to /= argument(1).filename();
        if (fs::exists(to, ec)) say("That file already exists; it was not replaced.");
        else say(fs::copy_file(argument(1), to, ec) ? "        1 file copied." : ec.message());
    } else if (cmd == "del") {
        if (args.size() < 2) say("Usage: del FILE");
        else if (fs::is_directory(argument(1), ec)) say("That is a folder. This command only deletes files.");
        else if (!fs::remove(argument(1), ec)) say(ec ? ec.message() : "File not found.");
    } else if (cmd == "notepad" || cmd == "explorer" || cmd == "settings") {
        m_pending.emplace_back(cmd, args.size() > 1 ? argument(1) : fs::path());
    } else {
        say("'" + args[0] + "' is not a command here. Type 'help'.");
    }
}

void DesktopShell::applySnap(ShellWindow& win, SnapState state, float screenWidth, float workAreaHeight) {
    if (win.snap == SnapState::None && state != SnapState::None) {
        win.restoreX = win.x;
        win.restoreY = win.y;
        win.restoreW = win.width;
        win.restoreH = win.height;
    }
    win.snap = state;
    win.place = true;
    win.y = 0.0f;
    win.height = workAreaHeight;
    switch (state) {
        case SnapState::LeftHalf:
            win.x = 0.0f;
            win.width = screenWidth * 0.5f;
            break;
        case SnapState::RightHalf:
            win.x = screenWidth * 0.5f;
            win.width = screenWidth * 0.5f;
            break;
        case SnapState::Maximized:
            win.x = 0.0f;
            win.width = screenWidth;
            break;
        case SnapState::None:
            win.x = std::clamp(win.restoreX, 0.0f, std::max(0.0f, screenWidth - 120.0f));
            win.y = std::clamp(win.restoreY, 0.0f, std::max(0.0f, workAreaHeight - 60.0f));
            win.width = win.restoreW;
            win.height = win.restoreH;
            break;
    }
}

void DesktopShell::render(float screenWidth, float screenHeight, bool& running) {
    float workAreaHeight = screenHeight - TASKBAR_HEIGHT;

    std::vector<std::pair<std::string, fs::path>> pending;
    pending.swap(m_pending);
    for (const auto& [app, path] : pending) launchApp(app, path);

    renderWallpaper(screenWidth, screenHeight);
    renderDesktopIcons();
    renderWindows(screenWidth, workAreaHeight);
    renderSnapPreview(screenWidth, workAreaHeight);
    renderTaskbar(screenWidth, screenHeight);
    if (m_startMenuOpen) renderStartMenu(screenWidth, screenHeight, running);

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
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

    const std::pair<const char*, const char*> icons[] = {
        { "This PC\n(Explorer)", "explorer" }, { "Terminal\n(CMD)", "terminal" },
        { "Notepad\n(Editor)", "notepad" }, { "System\nSettings", "settings" } };
    for (const auto& [label, app] : icons) {
        if (ImGui::Button(label, ImVec2(90, 56))) m_pending.emplace_back(app, fs::path());
        ImGui::Spacing();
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

void DesktopShell::renderExplorer(ShellWindow& win) {
    if (ImGui::Button("Up")) openFolder(win, win.path.parent_path());
    ImGui::SameLine();
    if (ImGui::Button("Home")) openFolder(win, homeFolder());
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) openFolder(win, win.path);
    ImGui::SameLine();
    ImGui::TextUnformatted(win.path.string().c_str());

    std::string open;
    bool openDirectory = false;
    float footer = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginTable("Files", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV, ImVec2(0, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableHeadersRow();
        for (const FolderItem& item : win.items) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            std::string label = (item.isDirectory ? "[DIR]  " : "[FILE] ") + item.name + "##" + item.name;
            if (ImGui::Selectable(label.c_str(), win.selected == item.name, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                win.selected = item.name;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    open = item.name;
                    openDirectory = item.isDirectory;
                }
            }
            ImGui::TableNextColumn();
            if (!item.isDirectory) ImGui::TextUnformatted(sizeText(item.size).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::TextUnformatted(win.status.c_str());
    if (open.empty()) return;
    fs::path target = win.path / open;
    std::string text;
    if (openDirectory) openFolder(win, target);
    else if (readText(target, text, win.status)) m_pending.emplace_back("notepad", target);
}

void DesktopShell::renderTerminal(ShellWindow& win) {
    float footer = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("Output", ImVec2(0, -footer), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted(win.text.c_str(), win.text.c_str() + win.text.size());
    if (win.scrollToEnd) {
        ImGui::SetScrollHereY(1.0f);
        win.scrollToEnd = false;
    }
    ImGui::EndChild();

    std::string prompt = win.path.filename().string() + ">";
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(prompt.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (win.grabFocus) {
        ImGui::SetKeyboardFocusHere();
        win.grabFocus = false;
    }
    auto recall = [](ImGuiInputTextCallbackData* data) {
        auto& w = *static_cast<ShellWindow*>(data->UserData);
        int next = w.historyAt + (data->EventKey == ImGuiKey_UpArrow ? -1 : 1);
        int count = static_cast<int>(w.history.size());
        w.historyAt = std::clamp(next, 0, count);
        data->DeleteChars(0, data->BufTextLen);
        if (w.historyAt < count) data->InsertChars(0, w.history[static_cast<size_t>(w.historyAt)].c_str());
        return 0;
    };
    if (InputString("##Command", win.input, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory, recall, &win)) {
        std::string line = win.input;
        win.input.clear();
        if (!line.empty()) win.history.push_back(line);
        win.historyAt = static_cast<int>(win.history.size());
        runCommand(win, line);
        win.grabFocus = true;
    }
}

void DesktopShell::renderNotepad(ShellWindow& win) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("File:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-130);
    InputString("##Name", win.input);
    ImGui::SameLine();
    if (ImGui::Button("Open")) {
        fs::path p = win.input;
        if (win.dirty) win.status = "Save your changes first.";
        else loadDocument(win, p.is_relative() ? homeFolder() / p : p);
    }
    ImGui::SameLine();
    bool shortcut = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S);
    if (ImGui::Button("Save") || shortcut) saveDocument(win);

    if (win.grabFocus) {
        ImGui::SetKeyboardFocusHere();
        win.grabFocus = false;
    }
    if (InputStringMultiline("##Editor", win.text, ImVec2(-1, -ImGui::GetFrameHeightWithSpacing()))) {
        win.dirty = true;
        win.status.clear();
    }
    ImGui::Text("%s%s", win.dirty ? "Unsaved changes. " : "", win.status.c_str());
}

void DesktopShell::renderSettings() {
    ImGui::TextUnformatted("BriansSoftwareWindows11 - hosted desktop shell");
    ImGui::Separator();
    ImGui::BulletText("Version: 0.2.0");
    ImGui::BulletText("License: GNU Affero General Public License v3.0 or later");
    ImGui::BulletText("Interface: Dear ImGui %s", ImGui::GetVersion());
    ImGui::BulletText("Frame rate: %.0f per second", static_cast<double>(ImGui::GetIO().Framerate));
    ImGui::Spacing();
    static float scale = 1.0f;
    if (ImGui::SliderFloat("Text size", &scale, 0.8f, 2.0f, "%.1fx")) ImGui::GetIO().FontGlobalScale = std::clamp(scale, 0.8f, 2.0f);
}

void DesktopShell::renderWindows(float screenWidth, float workAreaHeight) {
    m_pendingSnap = SnapState::None;
    ImVec2 mouse = ImGui::GetMousePos();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) m_snapWindowId = -1;

    for (auto& win : m_windows) {
        if (!win.open || win.minimized) continue;

        ImGuiCond cond = win.place || win.snap != SnapState::None ? ImGuiCond_Always : ImGuiCond_Once;
        bool dragging = m_snapWindowId == win.id;
        if (!dragging) { // while a window is being dragged, its position is the mouse's
            ImGui::SetNextWindowPos(ImVec2(win.x, win.y), cond);
            ImGui::SetNextWindowSize(ImVec2(win.width, win.height), cond);
        }
        if (m_focusRequest == win.id) {
            ImGui::SetNextWindowFocus();
            m_focusRequest = -1;
        }
        win.place = false;

        std::string label = (win.dirty ? "*" : "") + win.title + "###Win" + std::to_string(win.id);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
        if (win.snap != SnapState::None) flags |= ImGuiWindowFlags_NoResize;

        bool keepOpen = true;
        if (ImGui::Begin(label.c_str(), &keepOpen, flags)) {
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) m_focusedWindowId = win.id;
            ImVec2 pos = ImGui::GetWindowPos();
            ImVec2 size = ImGui::GetWindowSize();
            bool onTitle = mouse.y < pos.y + ImGui::GetFrameHeight() && ImGui::IsWindowHovered(ImGuiHoveredFlags_RootWindow) && !ImGui::IsAnyItemHovered();

            // Dragging the title bar moves the window; the screen edges snap it.
            if (onTitle && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                applySnap(win, win.snap == SnapState::Maximized ? SnapState::None : SnapState::Maximized, screenWidth, workAreaHeight);
            } else if (m_snapWindowId < 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f) && m_focusedWindowId == win.id) {
                ImVec2 from = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
                bool grabbed = from.x >= pos.x && from.x < pos.x + size.x && from.y >= win.y && from.y < win.y + ImGui::GetFrameHeight();
                if (grabbed) {
                    m_snapWindowId = win.id;
                    if (win.snap != SnapState::None) { // pull it off the edge at its old size, under the mouse
                        win.snap = SnapState::None;
                        win.width = win.restoreW;
                        win.height = win.restoreH;
                        ImGui::SetWindowSize(ImVec2(win.width, win.height));
                        ImGui::SetWindowPos(ImVec2(mouse.x - win.width * 0.5f, mouse.y - 10.0f));
                    }
                }
            }
            if (m_snapWindowId == win.id) {
                if (mouse.x <= 8.0f) m_pendingSnap = SnapState::LeftHalf;
                else if (mouse.x >= screenWidth - 8.0f) m_pendingSnap = SnapState::RightHalf;
                else if (mouse.y <= 4.0f) m_pendingSnap = SnapState::Maximized;
            }
            if (win.snap == SnapState::None && !win.place) {
                pos = ImGui::GetWindowPos();
                size = ImGui::GetWindowSize();
                win.x = pos.x;
                win.y = std::clamp(pos.y, 0.0f, std::max(0.0f, workAreaHeight - 32.0f));
                if (win.y != pos.y) win.place = true;
                win.width = size.x;
                win.height = size.y;
            }
            if (m_snapWindowId == win.id && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                if (m_pendingSnap != SnapState::None) applySnap(win, m_pendingSnap, screenWidth, workAreaHeight);
                m_pendingSnap = SnapState::None;
                m_snapWindowId = -1;
            }

            if (ImGui::SmallButton("Minimize")) win.minimized = true;
            ImGui::SameLine();
            if (ImGui::SmallButton(win.snap == SnapState::Maximized ? "Restore" : "Maximize")) {
                applySnap(win, win.snap == SnapState::Maximized ? SnapState::None : SnapState::Maximized, screenWidth, workAreaHeight);
            }
            ImGui::Separator();

            if (win.appType == "explorer") renderExplorer(win);
            else if (win.appType == "terminal") renderTerminal(win);
            else if (win.appType == "notepad") renderNotepad(win);
            else renderSettings();

            if (win.dirty && (!keepOpen || win.confirmClose)) ImGui::OpenPopup("Unsaved changes");
            else if (!keepOpen) win.open = false;
            win.confirmClose = false;
            if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted("Do you want to save your changes?");
                if (ImGui::Button("Save", ImVec2(90, 0))) {
                    if (saveDocument(win)) win.open = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Don't save", ImVec2(90, 0))) {
                    win.open = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel", ImVec2(90, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
        ImGui::End();
    }
}

void DesktopShell::renderTaskbar(float screenWidth, float screenHeight) {
    ImGui::SetNextWindowPos(ImVec2(0, screenHeight - TASKBAR_HEIGHT), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(screenWidth, TASKBAR_HEIGHT), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.11f, 0.18f, 0.94f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##Taskbar", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    float count = static_cast<float>(m_windows.size());
    float buttonWidth = std::clamp((screenWidth - 300.0f) / std::max(count, 1.0f) - 8.0f, 30.0f, 130.0f);
    float total = 88.0f + count * (buttonWidth + 8.0f);
    ImGui::SetCursorPosX(std::max(12.0f, (screenWidth - total) * 0.5f));

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.45f, 0.85f, 1.0f));
    if (ImGui::Button("Start", ImVec2(80, 32))) m_startMenuOpen = !m_startMenuOpen;
    ImGui::PopStyleColor();

    for (auto& win : m_windows) {
        ImGui::SameLine();
        bool active = !win.minimized && win.id == m_focusedWindowId;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.34f, 0.50f, 1.0f));
        std::string label = win.title + "##Task" + std::to_string(win.id);
        if (ImGui::Button(label.c_str(), ImVec2(buttonWidth, 32))) {
            win.minimized = active; // the window in front minimizes; any other comes forward
            if (!win.minimized) m_focusRequest = m_focusedWindowId = win.id;
            else m_focusedWindowId = -1;
        }
        if (active) ImGui::PopStyleColor();
    }

    std::time_t now = std::time(nullptr);
    char timeBuf[32];
    std::strftime(timeBuf, sizeof(timeBuf), "%I:%M %p\n%m/%d/%Y", std::localtime(&now));
    ImGui::SetCursorPos(ImVec2(screenWidth - 95.0f, 8.0f));
    ImGui::TextUnformatted(timeBuf);

    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DesktopShell::renderStartMenu(float screenWidth, float screenHeight, bool& running) {
    float menuW = 460.0f;
    float menuH = 300.0f;
    ImGui::SetNextWindowPos(ImVec2((screenWidth - menuW) * 0.5f, screenHeight - TASKBAR_HEIGHT - menuH - 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(menuW, menuH), ImGuiCond_Always);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow) && ImGui::IsKeyPressed(ImGuiKey_Escape)) m_startMenuOpen = false;

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.10f, 0.14f, 0.22f, 0.97f));
    ImGui::Begin("##StartMenu", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::IsWindowAppearing()) ImGui::SetWindowFocus();
    else if (!ImGui::IsWindowFocused() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::GetMousePos().y < screenHeight - TASKBAR_HEIGHT) m_startMenuOpen = false;

    ImGui::TextUnformatted("Pinned Applications");
    ImGui::Separator();
    ImGui::Spacing();
    const std::pair<const char*, const char*> apps[] = {
        { "File Explorer", "explorer" }, { "Terminal", "terminal" }, { "Notepad", "notepad" }, { "Settings", "settings" } };
    int i = 0;
    for (const auto& [label, app] : apps) {
        if (i++ % 3) ImGui::SameLine();
        if (ImGui::Button(label, ImVec2(135, 64))) {
            m_pending.emplace_back(app, fs::path());
            m_startMenuOpen = false;
        }
    }

    ImGui::SetCursorPosY(menuH - 48.0f);
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("AGPL-3.0-or-later");
    ImGui::SameLine(menuW - 110.0f);
    if (ImGui::Button("Shut Down", ImVec2(95, 28)) && requestQuit()) running = false;

    ImGui::End();
    ImGui::PopStyleColor();
}

} // namespace BriansOS
