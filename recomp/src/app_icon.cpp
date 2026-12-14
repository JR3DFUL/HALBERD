// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The window icon: a halberd (the polearm) on a blue rounded square, drawn
// here from a few shapes so no image file is needed. The same shapes are in
// recomp/dist/halberd-recomp.svg (the installed desktop icon); keep the two
// in step. Original artwork, no game assets.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <SDL2/SDL.h>

#include "halberd.hpp"

namespace {

struct Pt {
    float x;
    float y;
};

// Shapes on a 64x64 grid (the SVG's viewBox).
constexpr Pt kSpear[] = {{32, 3}, {36.5f, 14}, {27.5f, 14}};
constexpr Pt kBlade[] = {{31, 15}, {17, 10}, {12, 18}, {12, 30}, {17, 38}, {31, 33}};
constexpr Pt kSpike[] = {{33, 20}, {47, 24}, {33, 28}};
constexpr float kShaftX0 = 30, kShaftX1 = 34, kShaftY0 = 12, kShaftY1 = 60;

template <size_t N>
bool inside(const Pt (&poly)[N], float x, float y) {
    bool in = false;
    for (size_t i = 0, j = N - 1; i < N; j = i++) {
        if (((poly[i].y > y) != (poly[j].y > y)) &&
            (x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)) {
            in = !in;
        }
    }
    return in;
}

bool in_rounded_square(float x, float y) {
    constexpr float r = 12;
    float cx = std::clamp(x, r, 64 - r);
    float cy = std::clamp(y, r, 64 - r);
    return x >= 0 && x <= 64 && y >= 0 && y <= 64 && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

// RGBA of the icon at a point of the 64x64 grid.
void sample(float x, float y, float rgba[4]) {
    auto set = [&](float r, float g, float b) {
        rgba[0] = r;
        rgba[1] = g;
        rgba[2] = b;
        rgba[3] = 1;
    };
    rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
    if (!in_rounded_square(x, y)) {
        return;
    }
    float t = y / 64.0f;  // #2B3A8C at the top to #141D4F at the bottom
    set((0x2B + (0x14 - 0x2B) * t) / 255.0f, (0x3A + (0x1D - 0x3A) * t) / 255.0f, (0x8C + (0x4F - 0x8C) * t) / 255.0f);
    if (x >= kShaftX0 && x <= kShaftX1 && y >= kShaftY0 && y <= kShaftY1) {
        set(0xE8 / 255.0f, 0xC0 / 255.0f, 0x60 / 255.0f);  // shaft #E8C060
    }
    if (inside(kSpear, x, y) || inside(kBlade, x, y) || inside(kSpike, x, y)) {
        set(0xE6 / 255.0f, 0xEC / 255.0f, 0xF5 / 255.0f);  // steel #E6ECF5
    }
}

} // namespace

void halberd::set_window_icon(SDL_Window* window) {
    constexpr int kSize = 64;
    constexpr int kSub = 4;  // 4x4 supersampling for smooth edges
    std::vector<uint32_t> pixels(kSize * kSize);
    for (int py = 0; py < kSize; py++) {
        for (int px = 0; px < kSize; px++) {
            float acc[4] = {0, 0, 0, 0};
            for (int sy = 0; sy < kSub; sy++) {
                for (int sx = 0; sx < kSub; sx++) {
                    float c[4];
                    sample(px + (sx + 0.5f) / kSub, py + (sy + 0.5f) / kSub, c);
                    for (int k = 0; k < 3; k++) acc[k] += c[k] * c[3];
                    acc[3] += c[3];
                }
            }
            float a = acc[3] / (kSub * kSub);
            uint32_t r = 0, g = 0, b = 0;
            if (acc[3] > 0) {
                r = static_cast<uint32_t>(std::lround(255 * acc[0] / acc[3]));
                g = static_cast<uint32_t>(std::lround(255 * acc[1] / acc[3]));
                b = static_cast<uint32_t>(std::lround(255 * acc[2] / acc[3]));
            }
            uint32_t alpha = static_cast<uint32_t>(std::lround(255 * a));
            pixels[py * kSize + px] = (alpha << 24) | (r << 16) | (g << 8) | b;
        }
    }
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), kSize, kSize, 32, kSize * 4,
                                                        SDL_PIXELFORMAT_ARGB8888);
    if (s == nullptr) {
        return;
    }
    SDL_SetWindowIcon(window, s);
    SDL_FreeSurface(s);
}
