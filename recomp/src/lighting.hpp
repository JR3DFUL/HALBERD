// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: what path tracing cannot tell from what the game draws
// (which textures give off light, which are water, how a level looks), from
// lighting.toml files (lighting.cpp, docs/modder/lighting.md).

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace halberd::lighting {

// A texture, by its id (texture_id()).
struct Texture {
    float light = 0.0f;    // that it gives off to what is around it
    float lamp = 0.0f;     // as one small light of its own
    float shine = 0.0f;    // how much of a mirror it is
    float bend = 0.0f;     // how much is seen through it, out of place
    float waves = 0.0f;
    bool crystal = false;  // bends as a crystal does, face by face
    uint32_t color = 0;    // of its light, 0xFFBBGGRR; 0: its own
    float halo = 0.0f;     // bloom around it where it is on a thing, in that colour
};

struct Model {
    float light = 0.0f;                  // of its solid parts
    std::optional<float> effect_light;   // of its see-through ones; unset: as for others of its kind
    uint32_t color = 0;
    uint32_t tint = 0;                   // its own colour is multiplied by, where it gives off light
    float halo = 0.0f;                   // bloom around it, which keeps its shades as they are
    bool clear = false;                  // around its see-through ones too: a crystal
};

// How it looks on the whole; 1: as HALBERD has it.
struct Look {
    float sun = 1.0f, sky = 1.0f, bounce = 1.0f, bounce_color = 1.0f, highlights = 1.0f, shade_color = 1.0f;
    bool operator==(const Look&) const = default;
};

struct Level {
    std::array<std::optional<float>, 6> look;  // over the general one, in Look's order
    std::optional<bool> clouds, gems, sea, snow, walls;
    std::optional<float> one_color;            // how much of the light has the sky's colour alone; unset: as dark places are found to
    std::optional<float> color_light;          // that what has a strong colour in its textures gives off
    std::optional<std::array<float, 3>> sky_color, sun_color;
};

struct Table {
    uint64_t number = 0;  // another one: read anew
    std::unordered_map<uint64_t, Texture> textures;
    std::unordered_map<uint64_t, Texture> scrambled;  // by the sum of their texels: the game puts these in another order as they move
    std::unordered_map<uint32_t, Model> models;
    std::unordered_map<std::string, Level> levels;    // "4-2", "4-2-3" (its third room), "title", "planets", "map"
    std::array<std::optional<float>, 6> look;
};

// The one in use (any thread).
std::shared_ptr<const Table> table();
// Reads the files again if one changed, or the packs or mods that are on
// (RT64's present thread, often).
void poll();
// Of a pack ("" none).
std::string problem(const std::string& pack);
bool has(const std::string& pack);
// The dump: HALBERD's own file, to start one's own from.
void write_defaults();

// A texture's id is RT64's hash of it; a file can also have the name Dump Assets gives it.
// `tmem`: TMEM's 4 KB in native words.
uint64_t texture_id(const uint8_t* tmem, uint8_t fmt, uint8_t siz, uint16_t line, uint16_t at, uint8_t palette, uint16_t width, uint16_t height, uint32_t tlut);

}  // namespace halberd::lighting
