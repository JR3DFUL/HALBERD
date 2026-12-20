// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The window icon: the H of the HALBERD logo (app_icon_pixels.hpp, made from
// assets/halberd-icon.png; recomp/dist/halberd-recomp.png is the same icon
// for the desktop entry and the AppImage). Original artwork, no game assets.

#include <cstdint>
#include <vector>

#include <SDL2/SDL.h>

#include "app_icon_pixels.hpp"
#include "halberd.hpp"

void halberd::set_window_icon(SDL_Window* window) {
    // (SDL may keep the pixels until the icon is set: a copy of its own.)
    std::vector<uint32_t> pixels(kAppIconPixels, kAppIconPixels + kAppIconSize * kAppIconSize);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), kAppIconSize, kAppIconSize, 32,
                                                        kAppIconSize * 4, SDL_PIXELFORMAT_ARGB8888);
    if (s == nullptr) {
        return;
    }
    SDL_SetWindowIcon(window, s);
    SDL_FreeSurface(s);
}
