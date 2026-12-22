// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the Japanese game (Hoshi no Kirby 64) has other pictures for, shown in
// the USA game: its HUD of written characters, a rice ball in place of the
// sandwich, its text and its title. All of it is read from the player's own
// Japanese ROM; HALBERD has none of it.
//
// Both games keep their files in eight banks, each with four kinds (models,
// pictures, animations, the rest) and a table of where each file is
// (struct BankHeader, D_800D0184 in ovl1). Levels and sounds are the same to
// the byte, and in banks 3 and 5 every file has the same number in both. So
// the chosen files are laid out after the end of the ROM in memory, together
// with the USA game's files around them (a file's size is how far off the next
// one is), and the game's tables are pointed there. A picture already loaded
// stays until its screen is left.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <nfd.h>

#include "librecomp/game.hpp"

#include "halberd.hpp"
#include "settings.hpp"

namespace {

namespace fs = std::filesystem;

constexpr uint32_t kBanks = 8;
constexpr uint32_t kUsaTableRom = 0x783D4;                             // D_800D0184 in the ROM
constexpr uint32_t kTable = 0x800D0184;
constexpr uint32_t kRoom = 0x500000;  // for one set of files; two, so that what is being loaded stays as it is
constexpr const char* kStored = "kirby64.jp.z64";

enum Kind { kModels, kPictures, kAnimations, kKinds };
struct Range {
    uint32_t from = 0, to = 0;  // in its ROM
};

uint32_t be32(std::span<const uint8_t> d, size_t at) {
    return at + 4 <= d.size() ? uint32_t(d[at]) << 24 | uint32_t(d[at + 1]) << 16 | uint32_t(d[at + 2]) << 8 | d[at + 3] : 0;
}

// A ROM's file tables.
struct Tables {
    uint32_t base = 0;                 // an address less its place in the ROM
    uint32_t header[kBanks] = {};      // the banks' headers
    uint32_t words[kBanks][8] = {};

    bool read(std::span<const uint8_t> rom, uint32_t at, uint32_t address) {
        base = address - at;
        for (uint32_t b = 0; b < kBanks; b++) {
            header[b] = be32(rom, at + 4 * b);
            if (header[b] - base >= rom.size()) return false;
            for (uint32_t k = 0; k < 8; k++) words[b][k] = be32(rom, header[b] - base + 4 * k);
        }
        return true;
    }
    uint32_t table(uint32_t bank, Kind kind) const { return words[bank][kind * 2]; }
    uint32_t data(uint32_t bank, Kind kind) const { return words[bank][kind * 2 + 1]; }
    // How many entries its table has (pictures and animations: one more than files).
    uint32_t entries(uint32_t bank, Kind kind) const { return (table(bank, Kind(kind + 1)) - table(bank, kind)) / 4; }
    Range file(std::span<const uint8_t> rom, uint32_t bank, Kind kind, uint32_t number) const {
        const uint32_t at = table(bank, kind) - base;
        if (kind == kModels) return {be32(rom, at + 8 * number), be32(rom, at + 8 * number + 4)};
        return {be32(rom, at + 4 * number) + data(bank, kind), be32(rom, at + 4 * number + 4) + data(bank, kind)};
    }
};

std::mutex g_mutex;              // the ROM below, while it changes
std::vector<uint8_t> g_rom;      // the Japanese one, z64 order
Tables g_japanese;
std::string g_problem;           // why the file chosen is not used
std::atomic<bool> g_ready{false}, g_asking{false};

bool good(Range r, size_t size) {
    return r.from < r.to && r.to <= size && r.to - r.from < 0x100000;
}

// The table of banks: eight addresses as far apart as the USA game's, a few
// words more or less.
bool find_tables(std::span<const uint8_t> rom, std::span<const uint8_t> usa, Tables& out) {
    uint32_t apart[kBanks - 1];
    for (uint32_t b = 0; b + 1 < kBanks; b++) apart[b] = be32(usa, kUsaTableRom + 4 * b + 4) - be32(usa, kUsaTableRom + 4 * b);
    const uint32_t behind = kTable - be32(usa, kUsaTableRom + 4 * (kBanks - 1));  // the table, after the last header
    for (uint32_t at = 0x60000; at < 0x90000; at += 4) {
        bool same = true;
        for (uint32_t b = 0; b + 1 < kBanks && same; b++) {
            const uint32_t off = be32(rom, at + 4 * b + 4) - be32(rom, at + 4 * b) - apart[b] + 0x40;
            same = off <= 0x80;
        }
        if (same && out.read(rom, at, be32(rom, at + 4 * (kBanks - 1)) + behind)) return true;
    }
    return false;
}

bool take(std::vector<uint8_t> rom, const std::string& name, std::string& why) {
    if (rom.size() < 0x1000000 || std::memcmp(rom.data() + 0x3B, "NK4J", 4) != 0) {
        why = name + " is not the Japanese game.";
        return false;
    }
    const std::span<const uint8_t> usa = recomp::get_rom();
    Tables japanese, own;
    bool same = find_tables(rom, usa, japanese) && own.read(usa, kUsaTableRom, kTable);
    for (const uint32_t bank : {3u, 5u}) same = same && japanese.entries(bank, kPictures) == own.entries(bank, kPictures);
    if (!same) {
        why = name + ": this version of it is not known.";
        return false;
    }
    std::lock_guard lock(g_mutex);
    g_rom = std::move(rom);
    g_japanese = japanese;
    g_ready = true;
    return true;
}

enum Part { kHud = 1, kItems = 2, kText = 4, kTitle = 8 };

// Which part of it a file of the USA game belongs to (0: it stays).
int part_of(uint32_t bank, Kind kind, uint32_t number) {
    if (kind == kPictures && bank == 5) return number < 271 ? kHud : kText;
    if (kind == kPictures && bank == 3) return number == 229 ? kHud : kText;  // (the HUD, among the settings)
    if (kind == kPictures && bank == 0) return number == 25 ? kTitle : number == 26 ? kText : 0;
    if (kind == kPictures && bank == 1) return number == 809 || number == 810 ? kItems : 0;
    if (kind == kPictures && bank == 2) return number == 98 ? kItems : 0;
    if (kind == kAnimations && bank == 3) return number >= 9 && number <= 14 ? kText : 0;  // (words that move, in the minigames)
    if (kind == kAnimations && bank == 2) return number == 641 ? kItems : 0;
    if (kind == kModels && bank == 1) return number == 199 ? kItems : 0;              // the sandwich to pick up
    if (kind == kModels && bank == 2) return number == 53 || number == 58 ? kItems : 0;  // and the ones in scenes
    if (kind == kModels && bank == 3) return number == 5 || number == 6 ? kText : 0;
    return 0;
}

int wanted() {
    const halberd::Settings& s = halberd::settings();
    if (!g_ready) return 0;
    return (s.japanese_hud ? kHud : 0) | (s.japanese_items ? kItems : 0) | (s.japanese_text ? kText : 0) | (s.japanese_title ? kTitle : 0);
}

uint32_t& word(uint8_t* rdram, uint32_t address) {
    return *reinterpret_cast<uint32_t*>(rdram + (address - 0x80000000u));
}

int g_shown = 0;
int g_half = 0;
uint32_t g_rom_size = 0;  // of the USA game's; the files are laid out after it

// Lays the files of `parts` out and points the game's tables at them.
void show(uint8_t* rdram, int parts) {
    const std::span<const uint8_t> usa = recomp::get_rom().first(g_rom_size);
    Tables own;
    if (!own.read(usa, kUsaTableRom, kTable)) return;
    std::lock_guard lock(g_mutex);
    // (librecomp has no way to change the ROM but as a whole; this is its room of ours.)
    uint8_t* const rom = const_cast<uint8_t*>(recomp::get_rom().data());
    uint32_t end = g_rom_size + uint32_t(g_half ^= 1) * kRoom;
    const uint32_t most = end + kRoom;
    for (uint32_t bank = 0; bank <= 5; bank++) {
        for (const Kind kind : {kModels, kPictures, kAnimations}) {
            const uint32_t table = own.table(bank, kind), entries = own.entries(bank, kind);
            const uint32_t files = kind == kModels ? entries / 2 : entries - 1;
            bool any = false;
            for (uint32_t i = 0; i < files && !any; i++) any = (part_of(bank, kind, i) & parts) != 0;
            auto file = [&](uint32_t i, bool& theirs) {
                const Range r = own.file(usa, bank, kind, i);
                theirs = (part_of(bank, kind, i) & parts) != 0 && good(r, usa.size()) && good(g_japanese.file(g_rom, bank, kind, i), g_rom.size());
                return theirs ? g_japanese.file(g_rom, bank, kind, i) : r;
            };
            if (kind == kModels) {
                for (uint32_t i = 0; i < files; i++) {
                    if (part_of(bank, kind, i) == 0) continue;
                    bool theirs = false;
                    Range r = file(i, theirs);
                    if (theirs && end + (r.to - r.from) + 16 <= most) {
                        std::memcpy(rom + end, g_rom.data() + r.from, r.to - r.from);
                        r = {end, end + (r.to - r.from)};
                        end = (r.to + 15) & ~15u;
                    }
                    word(rdram, table + 8 * i) = r.from, word(rdram, table + 8 * i + 4) = r.to;
                }
                continue;
            }
            uint32_t start = own.data(bank, kind), total = 0;
            for (uint32_t i = 0; i < files && any; i++) {
                bool theirs = false;
                const Range r = file(i, theirs);
                total += r.to > r.from ? (r.to - r.from + 7) & ~7u : 0;
            }
            if (any && end + total <= most) {
                start = end;
                for (uint32_t i = 0; i < files; i++) {
                    bool theirs = false;
                    const Range r = file(i, theirs);
                    word(rdram, table + 4 * i) = end - start;
                    if (r.to <= r.from) continue;
                    std::memcpy(rom + end, (theirs ? g_rom.data() : usa.data()) + r.from, r.to - r.from);
                    end += r.to - r.from;
                }
                word(rdram, table + 4 * files) = end - start;
                end = (end + 15) & ~15u;
            } else {
                for (uint32_t i = 0; i < entries; i++) word(rdram, table + 4 * i) = be32(usa, table - own.base + 4 * i);
            }
            word(rdram, own.header[bank] + 4 * (kind * 2 + 1)) = start;
        }
    }
    g_shown = parts;
    fprintf(stdout, "[halberd] Japanese version: showing%s%s%s%s%s\n", parts & kHud ? " its HUD" : "", parts & kItems ? " its items" : "",
            parts & kText ? " its text" : "", parts & kTitle ? " its title" : "", parts == 0 ? " nothing of it" : "");
    fflush(stdout);
}

void store(const fs::path& to) {
    std::lock_guard lock(g_mutex);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(g_rom.data()), std::streamsize(g_rom.size()));
}

}  // namespace

// Once the ROM is loaded, before the game starts: room after it, and the
// Japanese ROM of --japanese-rom, an earlier run or beside the program.
void halberd::japanese_boot() {
    const std::span<const uint8_t> usa = recomp::get_rom();
    g_rom_size = uint32_t((usa.size() + 15) & ~size_t(15));
    std::vector<uint8_t> more(g_rom_size + 2 * kRoom);
    std::copy(usa.begin(), usa.end(), more.begin());
    recomp::set_rom_contents(std::move(more));
    std::string why;
    for (const fs::path& path : {options().japanese_rom, options().data_dir / kStored, executable_dir() / kStored, executable_dir() / "baserom.jp.z64"}) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) continue;
        if (take(read_rom(path), path.filename().string(), why)) break;
        fprintf(stderr, "[halberd] Japanese version: %s\n", why.c_str());
        if (path == options().japanese_rom) g_problem = why;
    }
}

// Each game update (hook_update).
void halberd::japanese_frame(uint8_t* rdram) {
    const int parts = wanted();
    if (parts == 0 && g_shown == 0) return;
    // (ovl1's data is there from the start, and as in the ROM again after a reset.)
    const uint32_t header = word(rdram, kTable + 4 * 3);
    if (header < 0x80000000u || header >= 0x80800000u) return;
    if (parts != g_shown || (parts & kText && word(rdram, header + 4 * 3) < g_rom_size)) show(rdram, parts);
}

bool halberd::japanese_ready() {
    return g_ready;
}

std::string halberd::japanese_problem() {
    std::lock_guard lock(g_mutex);
    return g_problem;
}

// The menu's Choose: a file dialog of its own thread (macOS allows them on
// its main thread alone; there the file goes into the data folder).
bool halberd::japanese_can_choose() {
#if defined(__APPLE__)
    return false;
#else
    return !g_asking;
#endif
}

void halberd::japanese_choose() {
    if (g_asking.exchange(true)) return;
    std::thread([] {
        std::string why;
        if (NFD_Init() == NFD_OKAY) {
            const nfdu8filteritem_t filters[] = {{"N64 ROM", "z64,v64,n64,zip"}};
            nfdu8char_t* out = nullptr;
            if (NFD_OpenDialogU8(&out, filters, 1, nullptr) == NFD_OKAY && out != nullptr) {
                const fs::path path = fs::u8path(out);
                NFD_FreePathU8(out);
                if (take(read_rom(path), path.filename().string(), why)) store(options().data_dir / kStored);
            }
            NFD_Quit();
        } else {
            why = "No file dialog here: put the ROM into the data folder as " + std::string(kStored) + ".";
        }
        {
            std::lock_guard lock(g_mutex);
            g_problem = why;
        }
        g_asking = false;
    }).detach();
}
