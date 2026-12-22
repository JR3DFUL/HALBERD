// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dump Assets: everything the game draws with and plays, read from the ROM
// (model_files.cpp, sound_files.cpp) and written as an asset pack is laid out:
//   textures/  what models and particles are drawn with, by where it is used;
//   pictures/  whole pictures: skies, HUD, menus, text, cutscene frames;
//   models/    its models, as they are in the ROM (model_packs.cpp);
//   music/     its songs, as .mid;
//   sounds/    its sound effects and the songs' instruments, as .wav;
//   rt64.json  RT64's list of a pack's textures: which file is which. A pack
//              made of these files needs none (texture_names).
// A file is named by the game's own numbers, bank and file in one, as the
// game's code and its modders write them: 100DA_100DB_32x32.png is file 0xDA
// of bank 1 with the colours of file 0xDB; 10067-A10_16x16.png is in the model
// 0x10067 itself, at 0xA10; P10002-D20_32x32.png a particle of file 0x10002.

#include "asset_dump.hpp"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <span>
#include <thread>

#include "json/json.hpp"
#include "stb/stb_image_write.h"

#include "common/rt64_tmem_decoder.h"

#include "librecomp/game.hpp"

#include "asset_packs.hpp"
#include "halberd.hpp"
#include "lighting.hpp"
#include "model_files.hpp"
#include "sound_files.hpp"

namespace {

namespace fs = std::filesystem;
using namespace halberd::rom_files;
using halberd::models::Texture;

std::atomic<int> g_progress{-1};
std::mutex g_mutex;
std::string g_result;

std::string text(const char* format, auto... values) {
    char line[256];
    snprintf(line, sizeof(line), format, values...);
    return line;
}

// The rooms (D_800D1F98: by world and stage, a row of nine words for each):
// which models they are, and what the game calls them.
struct Room {
    uint32_t models[2] = {};
    std::string folder;
};
std::vector<Room> rooms(std::span<const uint8_t> rom, const Tables& files) {
    constexpr uint32_t kStages = 0x800D1F98;
    std::vector<Room> out;
    for (uint32_t world = 0; world < 7; world++) {
        for (uint32_t stage = 0; stage < 12; stage++) {
            uint32_t at = be32(rom, kStages - files.base + 4 * (world * 12 + stage));
            if (at < 0x80000000u || at - files.base >= rom.size()) continue;
            for (at -= files.base; be32(rom, at) != 0 && at + 36 <= rom.size(); at += 36) {
                const uint32_t name = be32(rom, at + 32) - files.base;
                std::string called;
                for (uint32_t c = name; c < rom.size() && std::isalnum(rom[c]) != 0 && called.size() < 32; c++) called += char(rom[c]);
                out.push_back({{be32(rom, at), be32(rom, at + 4)}, text("Levels/%u-%u/%s", world + 1, stage + 1, called.c_str())});
            }
        }
    }
    return out;
}

const char* const kModelFolders[kBanks] = {"Common", "Characters", "Kirby and Friends", "Menus and Minigames", "Cutscenes", "HUD", "Level Objects", "Levels"};
const char* const kPictureFolders[kBanks] = {"Title", "Characters", "Kirby and Friends", "Menus and Minigames", "Cutscenes", "HUD", "Level Objects", "Skies"};

struct Named {
    uint64_t hash = 0;
    std::string name, folder;
};

// Goes through every model and particle. `found`: each texture once, with its
// name and where it is used first.
void walk(std::span<const uint8_t> rom, const Tables& files, const std::function<void(const Named&, const Texture&)>& found,
          const std::function<void(uint32_t, const std::string&)>& each, const std::function<void(float)>& so_far) {
    const std::vector<Room> all = rooms(rom, files);
    std::set<uint64_t> seen;
    std::set<std::string> names;
    std::string folder, of;
    const std::function<void(const Texture&)> give = [&](const Texture& x) {
        if (x.from == ~0u || !seen.insert(x.hash).second) return;
        const auto part = [&](uint32_t from) {
            return (from & halberd::models::kOwn) != 0 ? text("%s-%X", of.c_str(), from & 0xFFFFFF) : text("%X", from);
        };
        std::string name = part(x.from);
        if (x.palette != ~0u) name += "_" + part(x.palette);
        name += text("_%ux%u", x.width, x.height);
        if (!names.insert(name).second) names.insert(name += text("_%08X", uint32_t(x.hash)));
        found({x.hash, name, folder}, x);
    };
    uint32_t total = 0, done = 0;
    for (uint32_t bank = 0; bank < kBanks; bank++) total += files.count(bank, kModels) + files.count(bank, kOthers);
    for (uint32_t bank = 0; bank < kBanks; bank++) {
        for (uint32_t i = 0; i < files.count(bank, kModels); i++) {
            const uint32_t id = bank << 16 | i;
            const auto room = std::find_if(all.begin(), all.end(), [&](const Room& r) { return r.models[0] == id || r.models[1] == id; });
            of = text("%X", id);
            folder = room != all.end() ? room->folder : std::string(kModelFolders[bank]) + "/" + of;
            each(id, folder);
            halberd::models::textures(rom, files, id, give);
            so_far(float(++done) / float(total));
        }
        for (uint32_t i = 0; i < files.count(bank, kOthers); i++) {
            of = text("P%X", bank << 16 | i);
            folder = "Particles";
            halberd::models::particles(rom, files, bank << 16 | i, give);
            so_far(float(++done) / float(total));
        }
    }
}

bool save(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    if (fs::exists(path, ec)) return true;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    return bool(out);
}

bool save(const fs::path& path, uint32_t width, uint32_t height, const std::vector<uint32_t>& pixels) {
    std::error_code ec;
    if (fs::exists(path, ec)) return true;  // (from a dump before, perhaps changed since: left alone)
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const auto put = [](void* to, void* data, int size) { static_cast<std::ofstream*>(to)->write(static_cast<const char*>(data), size); };
    return stbi_write_png_to_func(put, &out, int(width), int(height), 4, pixels.data(), int(width * 4)) != 0 && bool(out);
}

fs::path path_of(const std::string& name) {
    return fs::path(std::u8string(name.begin(), name.end()));
}

void run() {
    const std::span<const uint8_t> rom = recomp::get_rom();
    const fs::path to = halberd::assets::dump_folder();
    Tables files;
    size_t textures = 0, pictures = 0, models = 0, songs = 0, sounds = 0, lost = 0;
    if (files.read(rom, kUsaTableRom, kTable)) {
        nlohmann::json list = nlohmann::json::array();
        std::vector<uint32_t> pixels;
        walk(
            rom, files,
            [&](const Named& n, const Texture& x) {
                RT64::TMEMDecoder::decodeToRGBA32(x.tmem, x.tile, x.width, x.height, x.tlut, pixels);
                const std::string path = "textures/" + n.folder + "/" + n.name;
                if (!save(to / path_of(path + ".png"), x.width, x.height, pixels)) lost++;
                list.push_back({{"path", path}, {"hashes", {{"rt64", text("%016" PRIx64, n.hash)}}}});
                textures++;
            },
            [&](uint32_t id, const std::string& folder) {
                const Range r = files.file(rom, id >> 16, kModels, id & 0xFFFF);
                if (!good(r, rom.size())) return;
                const fs::path model = path_of("models/" + (id >> 16 == 7 ? folder : folder.substr(0, folder.rfind('/'))) + "/" + text("%X.bin", id));
                if (!save(to / model, {rom.begin() + r.from, rom.begin() + r.to})) lost++;
                models++;
            },
            [&](float part) { g_progress = int(part * 75.0f); });
        for (uint32_t bank = 0; bank < kBanks; bank++) {
            g_progress = 75 + int(bank * 20 / kBanks);
            for (uint32_t i = 0; i < files.count(bank, kPictures); i++) {
                const Range r = files.file(rom, bank, kPictures, i);
                halberd::models::Picture p;
                if (!good(r, rom.size()) || !halberd::models::picture(rom.subspan(r.from, r.to - r.from), p)) continue;
                const std::string path = text("pictures/%s/%X.png", kPictureFolders[bank], bank << 16 | i);
                if (!save(to / path_of(path), p.width, p.height, halberd::models::pixels(rom.subspan(r.from, r.to - r.from), p))) lost++;
                pictures++;
            }
        }
        namespace snd = halberd::sounds;
        for (uint32_t n = 1; n <= snd::kSongs; n++) {
            if (!save(to / "music" / text("%03u %s.mid", n, snd::kSongNames[n - 1]), snd::to_midi(snd::song(rom, n)))) lost++;
            songs++;
        }
        for (const snd::Bank& bank : snd::kBanks) {
            const std::vector<snd::Wave> waves = snd::waves(rom, bank);
            for (size_t i = 0; i < waves.size(); i++) {
                if (!save(to / "sounds" / bank.folder / text("%03zu.wav", i), snd::wav(snd::decode(rom, bank, waves[i]), waves[i].loop))) lost++;
                sounds++;
            }
        }
        const nlohmann::json database = {{"configuration",
                                          {{"autoPath", "rt64"}, {"configurationVersion", 3}, {"hashVersion", 5}, {"defaultOperation", "stream"},
                                           {"defaultShift", "none"}}},
                                         {"textures", list}};
        std::ofstream(to / "rt64.json", std::ios::binary | std::ios::trunc) << database.dump(1) << "\n";
        halberd::lighting::write_defaults();
    }
    const std::string result = textures == 0 ? "The ROM's files could not be read."
                               : lost > 0    ? text("%zu files could not be saved.", lost)
                                             : text("Saved %zu textures, %zu pictures, %zu models, %zu songs and %zu sounds.", textures, pictures, models, songs, sounds);
    fprintf(stdout, "[halberd] assets: %s\n", result.c_str());
    fflush(stdout);
    std::lock_guard lock(g_mutex);
    g_result = result;
    g_progress = -1;
}

}  // namespace

void halberd::assets::dump() {
    if (g_progress.load() >= 0 || !rom_ready()) return;
    g_progress = 0;
    std::thread(run).detach();
}

int halberd::assets::dump_progress() { return g_progress.load(); }

std::string halberd::assets::dump_result() {
    std::lock_guard lock(g_mutex);
    return g_result;
}

const std::unordered_map<std::string, uint64_t>& halberd::assets::texture_names() {
    static std::unordered_map<std::string, uint64_t> names;
    const std::span<const uint8_t> rom = recomp::get_rom();
    Tables files;
    if (halberd::rom_ready() && names.empty() && files.read(rom, kUsaTableRom, kTable)) {
        walk(rom, files, [&](const Named& n, const Texture&) { names.emplace(n.name, n.hash); }, [](uint32_t, const std::string&) {}, [](float) {});
    }
    return names;
}
