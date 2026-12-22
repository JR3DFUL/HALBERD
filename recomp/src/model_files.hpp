// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's models and the textures they are drawn with, straight from the
// ROM (model_files.cpp), for Dump Assets (asset_dump.cpp).

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

#include "common/rt64_load_types.h"
#include "rom_files.hpp"

namespace halberd::models {

// A texture as RT64 names it: its hash (TMEMHasher), and all its picture is
// made from.
struct Texture {
    uint64_t hash = 0;
    RT64::LoadTile tile{};
    uint16_t width = 0, height = 0;
    uint32_t tlut = 0;
    // Where it, and its palette, were loaded from: a picture file (bank << 16 |
    // number), or kOwn and the place in the file itself; ~0: nowhere.
    uint32_t from = ~0u, palette = ~0u;
    const uint8_t* tmem = nullptr;  // 4096 bytes, while it is given
};

// Texture memory and what is set in the RDP, as RT64 keeps them.
constexpr uint32_t kOwn = 0x80000000;
class Rdp {
public:
    Rdp() { reset(); }
    void reset();
    // One RDP command; true: it was one.
    bool command(uint32_t w0, uint32_t w1);
    // What a triangle drawn now samples.
    void sampled(const std::function<void(const Texture&)>& give) const;
    // Where the eight bytes at `at` (in eights) of texture memory are from.
    uint32_t source(uint32_t at) const { return loaded_[at & 511]; }

    std::function<const uint8_t*(uint32_t address, uint32_t size, uint32_t& from)> memory;  // null: nothing there
    uint32_t texture = 0;  // G_TEXTURE's first word
    uint32_t mode_h = 0, mode_l = 0, combine_h = 0, combine_l = 0;

private:
    void load(uint32_t start, uint32_t stride, uint32_t tmem_start, uint32_t tmem_stride, uint32_t words, uint32_t rows, bool rgba32, bool block,
              bool tlut, uint32_t dxt);
    std::array<uint8_t, 4096> tmem_;
    std::array<uint32_t, 512> loaded_;  // by eight bytes: from where
    RT64::LoadTile tiles_[8]{};
    RT64::LoadTexture image_{};
};

// Every texture model `id` (bank << 16 | number) can be drawn with: those of
// its display lists, with all its materials' pictures and palettes.
void textures(std::span<const uint8_t> rom, const rom_files::Tables& files, uint32_t id, const std::function<void(const Texture&)>& give);

// The same for the particle pictures of file `id` of the others (nothing if
// it holds none).
void particles(std::span<const uint8_t> rom, const rom_files::Tables& files, uint32_t id, const std::function<void(const Texture&)>& give);

// A whole picture (skies, HUD, menus, text), drawn in pieces: a file with
// its size before it (struct BGHeader).
struct Picture {
    uint8_t fmt = 0, siz = 0;
    uint16_t width = 0, height = 0;
    uint32_t texels = 0, palette = 0;  // in its file; no palette: 0
    uint32_t row() const { return ((((uint32_t(width) << siz) + 1) >> 1) + 7) & ~7u; }  // bytes from one to the next
};
bool picture(std::span<const uint8_t> file, Picture& out);
// Its colours, RGBA, `width` x `height`.
std::vector<uint32_t> pixels(std::span<const uint8_t> file, const Picture& p);

}  // namespace halberd::models
