// ftpd is a server implementation based on the following:
// - RFC  959 (https://tools.ietf.org/html/rfc959)
// - RFC 3659 (https://tools.ietf.org/html/rfc3659)
// - suggested implementation details from https://cr.yp.to/ftp/filesystem.html
//
// The MIT License (MIT)
//
// Copyright (C) 2020 Michael Theall
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.


#include "imgui_nx.h"

#include <imgui.h>

#include "ui_draw.hpp"

#include <chrono>

namespace {

PadState s_pad;
} // namespace

bool imgui::nx::init() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&s_pad);
    hidInitializeTouchScreen();

    return pp::ui::loadFonts("romfs:/ui");
}

u64 imgui::nx::newFrame(unsigned width, unsigned height) {
    auto &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(width), float(height));

    static auto previous = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    io.DeltaTime = std::max(std::chrono::duration<float>(now - previous).count(), 0.0001f);
    previous = now;

    padUpdate(&s_pad);
    return padGetButtonsDown(&s_pad);
}

u64 imgui::nx::heldButtons() { return padGetButtons(&s_pad); }

pp::Touch imgui::nx::touch() {
    static bool down = false;
    static u32 finger = 0;
    HidTouchScreenState state{};
    if (!hidGetTouchScreenStates(&state, 1)) state.count = 0;
    const HidTouchState *found = nullptr;
    for (s32 i = 0; i < state.count && !found; ++i)
        if (!down || state.touches[i].finger_id == finger) found = &state.touches[i];
    // Another finger that stays on the screen counts from the next frame on.
    down = found;
    if (!found) return {};
    finger = found->finger_id;
    return {true, float(found->x), float(found->y)}; // always out of 1280x720
}
