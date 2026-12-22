// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Texture packs (asset_packs.cpp). All
// on RT64's present thread, where the menu is drawn.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace RT64 {
struct TextureCache;
}

namespace halberd::assets {

struct Pack {
    std::string name;  // of its folder or file
    bool on = false;
    std::string problem;
};

std::filesystem::path folder();
std::filesystem::path dump_folder();

// Those on, the one that wins over the others first; then the rest by name.
std::vector<Pack> list();
void set_on(const std::string& name, bool on);  // (on: to the top)
void swap(const std::string& a, const std::string& b);

// Loads the packs that are on, over the texture filter's folder (`under`,
// empty: none).
void load(RT64::TextureCache& cache, const std::filesystem::path& under);
// A picture the filter made, for wherever no pack has the texture.
bool add_under(RT64::TextureCache& cache, uint64_t hash, const std::string& file);

// A file of a pack or mod, a folder or an archive: the one nearest its top.
bool read(const std::filesystem::path& pack, const char* file, std::string& text);
// The one at `file` in it.
bool read_file(const std::filesystem::path& pack, const std::string& file, std::vector<uint8_t>& bytes);

}  // namespace halberd::assets
