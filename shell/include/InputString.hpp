// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#pragma once

#include "imgui.h"
#include <string>

namespace BriansOS {

// ImGui text boxes that edit a std::string of any length.
struct InputStringState {
    std::string* text;
    ImGuiInputTextCallback next;
    void* nextData;
};

inline int inputStringCallback(ImGuiInputTextCallbackData* data) {
    auto* state = static_cast<InputStringState*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        state->text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = state->text->data();
        return 0;
    }
    if (!state->next) return 0;
    data->UserData = state->nextData;
    return state->next(data);
}

inline bool InputString(const char* label, std::string& text, ImGuiInputTextFlags flags = 0,
                        ImGuiInputTextCallback callback = nullptr, void* userData = nullptr) {
    InputStringState state{ &text, callback, userData };
    return ImGui::InputText(label, text.data(), text.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, inputStringCallback, &state);
}

inline bool InputStringMultiline(const char* label, std::string& text, const ImVec2& size) {
    InputStringState state{ &text, nullptr, nullptr };
    return ImGui::InputTextMultiline(label, text.data(), text.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize, inputStringCallback, &state);
}

} // namespace BriansOS
