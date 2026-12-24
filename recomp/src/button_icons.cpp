// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: pictures of keys and controller buttons for the menu:
// button_icons.png, one sheet (tools/make_button_icons.py, from Xelu's FREE
// Controller Prompts, CC0). The texture has it at full, half and a quarter of
// the size below each other, so that small ones stay smooth.

#include "button_icons.hpp"

#include <cstdint>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

#include "imgui/imgui_internal.h"  // ImGui::RegisterUserTexture
#include "stb/stb_image.h"

extern "C" const unsigned char halberd_button_icons[];
extern "C" const unsigned long long halberd_button_icons_size;

namespace halberd::icons {
namespace {

constexpr int kCell = 96, kColumns = 16, kSizes = 3;
constexpr const char* kNames[] = {
#include "button_icons.inc"
};

struct Sheet {
    ImTextureData* texture = nullptr;
    int height = 0;  // of the full size
};

using Pixels = std::vector<uint8_t>;

Pixels half_of(const Pixels& from, int width, int height) {
    Pixels to(static_cast<size_t>(width / 2) * (height / 2) * 4);
    for (int y = 0; y < height / 2; y++) {
        for (int x = 0; x < width / 2; x++) {
            int sum[3] = {}, all = 0;
            for (int i = 0; i < 4; i++) {
                const uint8_t* p = &from[(static_cast<size_t>(y * 2 + i / 2) * width + x * 2 + i % 2) * 4];
                for (int c = 0; c < 3; c++) sum[c] += p[c] * p[3];
                all += p[3];
            }
            uint8_t* p = &to[(static_cast<size_t>(y) * (width / 2) + x) * 4];
            for (int c = 0; c < 3; c++) p[c] = static_cast<uint8_t>(all != 0 ? sum[c] / all : 0);
            p[3] = static_cast<uint8_t>((all + 2) / 4);
        }
    }
    return to;
}

// (On the present thread, with the menu's context.)
const Sheet& sheet() {
    static const Sheet s = [] {
        Sheet s;
        int width = 0, height = 0, channels = 0;
        stbi_uc* png = stbi_load_from_memory(halberd_button_icons, static_cast<int>(halberd_button_icons_size), &width, &height, &channels, 4);
        if (png == nullptr) return s;
        Pixels now(png, png + static_cast<size_t>(width) * height * 4);
        stbi_image_free(png);
        s.height = height;
        s.texture = IM_NEW(ImTextureData)();
        s.texture->Create(ImTextureFormat_RGBA32, width, height * 7 / 4);
        s.texture->UseColors = true;
        std::memset(s.texture->GetPixels(), 0, static_cast<size_t>(s.texture->GetSizeInBytes()));
        int top = 0, w = width, h = height;
        for (int size = 0; size < kSizes; size++) {
            for (int y = 0; y < h; y++) std::memcpy(s.texture->GetPixelsAt(0, top + y), &now[static_cast<size_t>(y) * w * 4], static_cast<size_t>(w) * 4);
            top += h;
            now = half_of(now, w, h);
            w /= 2, h /= 2;
        }
        ImGui::RegisterUserTexture(s.texture);
        return s;
    }();
    return s;
}

} // namespace

int find(const std::string& name) {
    static const std::map<std::string, int> all = [] {
        std::map<std::string, int> m;
        for (const char* n : kNames) m.emplace(n, static_cast<int>(m.size()));
        return m;
    }();
    const auto at = all.find(name);
    return at != all.end() ? at->second : -1;
}

void draw(ImDrawList* dl, int icon, ImVec2 left, float size) {
    const Sheet& s = sheet();
    if (s.texture == nullptr || icon < 0) return;
    int cell = kCell, top = 0, h = s.height;
    while (cell > kCell >> (kSizes - 1) && static_cast<float>(cell / 2) >= size) top += h, h /= 2, cell /= 2;
    const float x = static_cast<float>(icon % kColumns * cell), y = static_cast<float>(top + icon / kColumns * cell);
    const float tw = static_cast<float>(s.texture->Width), th = static_cast<float>(s.texture->Height);
    const ImVec2 a(std::round(left.x), std::round(left.y - size * 0.5f));
    dl->AddImage(s.texture->GetTexRef(), a, ImVec2(a.x + size, a.y + size), ImVec2(x / tw, y / th),
                 ImVec2((x + static_cast<float>(cell)) / tw, (y + static_cast<float>(cell)) / th));
}

} // namespace halberd::icons
