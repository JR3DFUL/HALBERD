// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Models in asset packs: models/<anything>/<file number>.bin, as Dump Assets
// names them. It is the game's own file for a model (its vertices, display
// lists, parts and moving textures; what Kirby 64's modding tools call a
// geometry block), which those tools read and write. Put after the game's ROM,
// and the game's table of files pointed at it: it is used from the next time
// the game loads the model.

#include "model_packs.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <mutex>

#include "librecomp/game.hpp"

#include "asset_packs.hpp"
#include "halberd.hpp"
#include "online.hpp"
#include "rom_files.hpp"

namespace {

using namespace halberd::rom_files;

constexpr uint32_t kHalf = halberd::model_packs::kRoom / 2;  // (what is being loaded stays as it is)

struct Set {
    struct Model {
        uint32_t id, at, size;
    };
    std::vector<uint8_t> data;
    std::vector<Model> models;
};

std::mutex g_mutex;  // these
std::map<std::string, std::string> g_problems;
std::set<std::string> g_with;  // the packs whose models are used
Set g_ready;
bool g_new = false;

// The game's thread's:
Set g_set;
uint32_t g_room = 0, g_half = 0;

// "models/Characters/100CB.bin": 0x100CB.
bool numbered(const std::string& file, uint32_t& id) {
    std::string path = "/" + file;
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return c == '\\' ? '/' : char(std::tolower(c)); });
    const std::string name = path.substr(path.rfind('/') + 1);
    if (path.find("/models/") == std::string::npos || !name.ends_with(".bin")) return false;
    const size_t digits = name.size() - 4;
    if (digits == 0 || digits > 5 || !std::all_of(name.begin(), name.begin() + long(digits), [](unsigned char c) { return std::isxdigit(c) != 0; })) return false;
    id = uint32_t(std::strtoul(name.substr(0, digits).c_str(), nullptr, 16));
    return true;
}

// What would stop the game as it loads this, or "".
std::string wrong_with(std::span<const uint8_t> file, const Tables& tables) {
    if (file.size() < 0x20 || file.size() >= 0x100000) return "it is not a model of the game";
    const auto inside = [&](uint32_t pointer) { return (pointer & 0xFFFFFF) < file.size() && (pointer & 3) == 0; };
    for (const uint32_t at : {0x00u, 0x04u, 0x0Cu, 0x10u, 0x18u}) {
        if (!inside(be32(file, at))) return "it is not a model of the game";
    }
    const uint32_t pictures = be32(file, 0x0C) & 0xFFFFFF;
    for (uint32_t at = pictures; pictures != 0; at += 4) {
        const uint32_t command = be32(file, at) & 0xFFFFFF;
        if (command == 0) break;
        if (at >= file.size() || command + 8 > file.size() || file[command] != 0xFD) return "its list of textures is damaged";
        const uint32_t id = be32(file, command + 4);
        if (id >> 16 >= kBanks || (id & 0xFFFF) >= tables.count(id >> 16, kPictures)) return "it uses a texture the game does not have";
    }
    return "";
}

uint32_t& word(uint8_t* rdram, uint32_t address) { return *reinterpret_cast<uint32_t*>(rdram + (address & 0xFFFFFC)); }

// The game's table of files, pointed at `set`'s, or at its own.
void point(uint8_t* rdram, const Set& set, bool own) {
    const std::span<const uint8_t> rom = recomp::get_rom();
    Tables tables;
    if (!tables.read(rom, kUsaTableRom, kTable)) return;
    for (const Set::Model& m : set.models) {
        const uint32_t entry = tables.table(m.id >> 16, kModels) + 8 * (m.id & 0xFFFF), from = g_room + g_half * kHalf + m.at;
        const Range r = own ? tables.file(rom, m.id >> 16, kModels, m.id & 0xFFFF) : Range{from, from + m.size};
        word(rdram, entry) = r.from, word(rdram, entry + 4) = r.to;
    }
}

}  // namespace

size_t halberd::model_packs::count(const std::vector<std::string>& files) {
    uint32_t id = 0;
    return size_t(std::count_if(files.begin(), files.end(), [&](const std::string& f) { return numbered(f, id); }));
}

void halberd::model_packs::load(const std::vector<sound_packs::Source>& packs) {
    std::map<uint32_t, std::pair<const sound_packs::Source*, const std::string*>> use;
    for (const auto& pack : packs) {
        for (const std::string& file : pack.files) {
            uint32_t id = 0;
            if (numbered(file, id)) use[id] = {&pack, &file};
        }
    }
    const std::span<const uint8_t> rom = recomp::get_rom();
    Tables tables;
    Set set;
    std::map<std::string, std::string> problems;
    std::set<std::string> with;
    const bool known = tables.read(rom, kUsaTableRom, kTable);
    for (const auto& [id, from] : use) {
        const auto& [pack, file] = from;
        std::vector<uint8_t> bytes;
        std::string why;
        if (!known || id >> 16 >= kBanks || (id & 0xFFFF) >= tables.count(id >> 16, kModels)) why = "the game has no such model";
        else if (!assets::read_file(pack->path, *file, bytes)) why = "it can't be read";
        else why = wrong_with(bytes, tables);
        const uint32_t at = uint32_t(set.data.size() + 15) & ~15u;
        bytes.resize((bytes.size() + 7) & ~size_t(7));
        if (why.empty() && at + bytes.size() > kHalf) why = "there is no more room for it";
        if (!why.empty()) {
            std::string& to = problems[pack->name];
            if (to.empty()) to = file->substr(file->rfind('/') + 1) + ": " + why + ".";
            continue;
        }
        const Range own = tables.file(rom, id >> 16, kModels, id & 0xFFFF);
        if (good(own, rom.size()) && std::ranges::equal(bytes, rom.subspan(own.from, own.to - own.from))) continue;  // (as it was dumped)
        set.data.resize(at);
        set.data.insert(set.data.end(), bytes.begin(), bytes.end());
        set.models.push_back({id, at, uint32_t(bytes.size())});
        with.insert(pack->name);
    }
    std::lock_guard lock(g_mutex);
    g_problems = std::move(problems);
    g_with = std::move(with);
    g_ready = std::move(set);
    g_new = true;
}

std::string halberd::model_packs::problem(const std::string& pack) {
    std::lock_guard lock(g_mutex);
    const auto it = g_problems.find(pack);
    return it == g_problems.end() ? "" : it->second;
}

bool halberd::model_packs::any(const std::string& pack) {
    std::lock_guard lock(g_mutex);
    return g_with.count(pack) != 0;
}

void halberd::model_packs::boot(uint32_t at) { g_room = at; }

void halberd::model_packs::frame(uint8_t* rdram) {
    if (halberd::online::shared_game()) return;  // (everyone's game has to be the same, and the others may not have them)
    const uint32_t header = word(rdram, kTable);
    if (header < 0x80000000u || header >= 0x80800000u || g_room == 0 || recomp::get_rom().size() < size_t(g_room) + kRoom) return;
    {
        std::lock_guard lock(g_mutex);
        if (g_new) {
            g_new = false;
            point(rdram, g_set, true);
            g_set = std::move(g_ready);
            g_ready = {};
            g_half ^= 1;
            // (librecomp has no way to change the ROM but as a whole; this is its room of ours.)
            std::copy(g_set.data.begin(), g_set.data.end(), const_cast<uint8_t*>(recomp::get_rom().data()) + g_room + g_half * kHalf);
            if (!g_set.models.empty()) fprintf(stdout, "[halberd] assets: %zu models in use\n", g_set.models.size()), fflush(stdout);
        }
    }
    // (Each time: the table is as in the ROM again after a reset, and japanese.cpp has it too.)
    if (!g_set.models.empty()) point(rdram, g_set, false);
}
