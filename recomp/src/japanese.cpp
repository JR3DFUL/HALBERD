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
// one is), and the game's tables are pointed there. Pictures already loaded are
// changed where they are if the other one fits (change_loaded), the rest once
// the game loads it again. The pause menu's words are drawn where the Japanese
// game has them.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <nfd.h>

#include "librecomp/game.hpp"

#include "halberd.hpp"
#include "online.hpp"
#include "picture_packs.hpp"
#include "rom_files.hpp"
#include "settings.hpp"

namespace {

namespace fs = std::filesystem;

constexpr uint32_t kRoom = 0x500000;  // for one set of files; two, so that what is being loaded stays as it is
constexpr const char* kStored = halberd::kJapaneseRomFile;

using namespace halberd::rom_files;

std::mutex g_mutex;              // the ROM below, while it changes
std::vector<uint8_t> g_rom;      // the Japanese one, z64 order
Tables g_japanese;
std::string g_problem;           // why the file chosen is not used
std::atomic<bool> g_ready{false}, g_asking{false};

// Where the pause menu's words are: x, y and picture of twelve
// (func_800BC328 on, in ovl1), read from both games.
constexpr uint32_t kPauseWords = 0x800D552C, kPauseCount = 12;
struct PauseWord {
    uint32_t x = 0, y = 0, picture = 0;
};
using PauseWords = std::array<PauseWord, kPauseCount>;
PauseWords g_pause{};  // the Japanese game's; picture 0: not found

PauseWords pause_words(std::span<const uint8_t> rom, uint32_t at) {
    PauseWords words;
    for (uint32_t i = 0; i < kPauseCount; i++) words[i] = {be32(rom, at + 12 * i), be32(rom, at + 12 * i + 4), be32(rom, at + 12 * i + 8)};
    return words;
}
PauseWords find_pause_words(std::span<const uint8_t> rom, const PauseWords& usa) {
    for (uint32_t at = 0x60000; at < 0x90000; at += 4) {
        if (be32(rom, at + 8) != usa[0].picture) continue;
        const PauseWords words = pause_words(rom, at);
        bool same = true;
        for (uint32_t i = 0; i < kPauseCount; i++) same = same && words[i].picture == usa[i].picture && words[i].x < 320 && words[i].y < 240;
        if (same) return words;
    }
    return {};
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

bool take(halberd::RomImage image, const std::string& name, std::string& why) {
    std::vector<uint8_t>& rom = image.bytes;
    if (image.order == nullptr || !halberd::is_japanese_rom(rom)) {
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
    g_pause = find_pause_words(g_rom, pause_words(usa, kPauseWords - own.base));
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
    if (halberd::online::shared_game()) return (s.japanese_hud ? kHud : 0) | (s.japanese_title ? kTitle : 0);  // (the others' game has the same models and animations)
    return (s.japanese_hud ? kHud : 0) | (s.japanese_items ? kItems : 0) | (s.japanese_text ? kText : 0) | (s.japanese_title ? kTitle : 0);
}

uint32_t& word(uint8_t* rdram, uint32_t address) {
    return *reinterpret_cast<uint32_t*>(rdram + (address - 0x80000000u));
}

// The USA game's pictures among the files laid out, by where each ends up.
struct Copied {
    uint32_t to, from;  // in our room, in the USA game's ROM
};
std::map<uint32_t, Copied> g_copied[2];
std::mutex g_copied_mutex;

int g_shown = 0;
int g_half = 0;
uint32_t g_rom_size = 0;  // of the USA game's; the files are laid out after it

// The pictures the game has loaded: for each bank a table of where (0: not).
constexpr uint32_t kLoaded = 0x800D0104, kLoadedCount = 0x800D0124;
constexpr uint32_t kHead = 16;  // a picture's: kind, width and height, then where its colors and palette are

uint8_t byte(const uint8_t* rdram, uint32_t address) {
    return rdram[(address - 0x80000000u) ^ 3];
}
bool in_ram(uint32_t address, uint32_t size) {
    return address >= 0x80000400u && (address & 7) == 0 && address + size <= 0x80800000u;
}
uint32_t loaded_at(uint8_t* rdram, uint32_t bank, uint32_t number) {
    const uint32_t table = word(rdram, kLoaded + 4 * bank);
    if (!in_ram(table & ~7u, 4) || number >= word(rdram, kLoadedCount + 4 * bank)) return 0;
    const uint32_t at = word(rdram, table + 4 * number);
    return in_ram(at, kHead) ? at : 0;
}
// Is it this file, as the game loaded it? (Its two addresses may be made to
// fit where it is: func_800A8C40.)
bool holds(uint8_t* rdram, uint32_t at, std::span<const uint8_t> file) {
    if (!in_ram(at, uint32_t(file.size()))) return false;
    for (uint32_t i = 0; i < file.size(); i++) {
        if ((i < 8 || i >= kHead) && byte(rdram, at + i) != file[i]) return false;
    }
    return true;
}
// How much room it has there: its block's (func_800A8358: before it the blocks
// around, its size and who uses it), or what is in it.
uint32_t room_at(uint8_t* rdram, uint32_t at, uint32_t size) {
    const uint32_t block = at - 16, next = word(rdram, block + 4), room = word(rdram, block + 8);
    const bool is_block = in_ram(next, 16) && word(rdram, next) == block && room >= size && room < 0x40000 && block + 16 + room <= 0x80800000u;
    return is_block ? room : size;
}
// Does anything have an address in it? (A sprite, which has its size as well.)
bool in_use(uint8_t* rdram, uint32_t at, uint32_t size, uint32_t entry) {
    for (uint32_t a = 0x80000400u; a < 0x80800000u; a += 4) {
        if (a >= at && a < at + size) continue;
        const uint32_t v = word(rdram, a);
        if (v >= at && v < at + size && a != entry) return true;
    }
    return false;
}

// The loaded pictures of the parts that changed, where the other one fits.
void change_loaded(uint8_t* rdram, std::span<const uint8_t> usa, const Tables& own, int parts) {
    for (uint32_t bank = 0; bank <= 5; bank++) {
        const uint32_t files = own.entries(bank, kPictures) - 1;
        for (uint32_t i = 0; i < files; i++) {
            const int part = part_of(bank, kPictures, i) & (kHud | kText | kTitle);
            const uint32_t at = part != 0 ? loaded_at(rdram, bank, i) : 0;
            if (at == 0) continue;
            const Range a = own.file(usa, bank, kPictures, i), b = g_japanese.file(g_rom, bank, kPictures, i);
            if (!good(a, usa.size()) || !good(b, g_rom.size()) || a.to - a.from <= kHead || b.to - b.from <= kHead) continue;
            const std::span<const uint8_t> ours = usa.subspan(a.from, a.to - a.from), theirs = std::span<const uint8_t>(g_rom).subspan(b.from, b.to - b.from);
            const std::span<const uint8_t> to = (parts & part) != 0 ? theirs : ours, from = (parts & part) != 0 ? ours : theirs;
            if (holds(rdram, at, to) || !holds(rdram, at, from)) continue;
            const bool alike = to.size() == from.size() && std::equal(to.begin(), to.begin() + kHead, from.begin());
            const uint32_t entry = word(rdram, kLoaded + 4 * bank) + 4 * i;
            if (!alike && (to.size() > room_at(rdram, at, uint32_t(from.size())) || in_use(rdram, at, uint32_t(from.size()), entry))) continue;
            const uint32_t moved = word(rdram, at + 8) - be32(from, 8);  // 0 or where it is
            for (uint32_t k = 0; k < to.size(); k++) {
                if (k < 8 || k >= kHead) rdram[(at + k - 0x80000000u) ^ 3] = to[k];
            }
            word(rdram, at + 8) = be32(to, 8) + moved;
            word(rdram, at + 12) = be32(to, 12) + moved;
            // (For the packs' pictures: which one is there.)
            const uint32_t header = own.header[bank], table = own.table(bank, kPictures);
            const uint32_t rom = word(rdram, header + 4 * (kPictures * 2 + 1)) + word(rdram, table + 4 * i);
            halberd::pictures::read_from_rom(halberd::japanese_origin(rom), at, uint32_t(to.size()));
        }
    }
}

// The pause menu's words, each where its picture's own game has it.
void place_pause_words(uint8_t* rdram, std::span<const uint8_t> usa, const Tables& own) {
    if (g_pause[0].picture == 0) return;
    const PauseWords here = pause_words(usa, kPauseWords - own.base);
    for (uint32_t i = 0; i < kPauseCount; i++) {
        const uint32_t bank = here[i].picture >> 16, number = here[i].picture & 0xFFFF;
        bool theirs = (g_shown & kText) != 0;
        if (const uint32_t at = loaded_at(rdram, bank, number); at != 0) {
            const uint32_t size = be32(g_rom, g_japanese.file(g_rom, bank, kPictures, number).from + 4);
            if (size != be32(usa, own.file(usa, bank, kPictures, number).from + 4)) theirs = word(rdram, at + 4) == size;
        }
        const PauseWord& to = theirs ? g_pause[i] : here[i];
        word(rdram, kPauseWords + 12 * i) = to.x;
        word(rdram, kPauseWords + 12 * i + 4) = to.y;
    }
}

std::atomic<bool> g_hud_again{false};  // the HUD is to be drawn anew
recomp_func_t* g_boss_health = nullptr;  // func_800BD208(segment, full)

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
    std::map<uint32_t, Copied> copied;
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
                    if (!theirs) copied[end] = {end + (r.to - r.from), r.from};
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
    {
        std::lock_guard copied_lock(g_copied_mutex);
        g_copied[g_half] = std::move(copied);
    }
    change_loaded(rdram, usa, own, parts);
    if (((parts ^ g_shown) & kHud) != 0) g_hud_again = true;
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
uint32_t halberd::japanese_boot(uint32_t more_room) {
    const std::span<const uint8_t> usa = recomp::get_rom();
    g_rom_size = uint32_t((usa.size() + 15) & ~size_t(15));
    std::vector<uint8_t> more(g_rom_size + 2 * kRoom + more_room);
    std::copy(usa.begin(), usa.end(), more.begin());
    recomp::set_rom_contents(std::move(more));
    std::string why;
    for (const fs::path& path : {options().japanese_rom, options().data_dir / kStored, executable_dir() / kStored, executable_dir() / "baserom.jp.z64"}) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) continue;
        if (take(read_rom_image(path), path.filename().string(), why)) break;
        fprintf(stderr, "[halberd] Japanese version: %s\n", why.c_str());
        if (path == options().japanese_rom) g_problem = why;
    }
    return g_rom_size + 2 * kRoom;
}

// Each game update (hook_update).
void halberd::japanese_frame(uint8_t* rdram) {
    const int parts = wanted();
    static bool placed = false;
    if (parts == 0 && g_shown == 0 && !placed) return;
    // (ovl1's data is there from the start, and as in the ROM again after a reset.)
    const uint32_t header = word(rdram, kTable + 4 * 3);
    if (header < 0x80000000u || header >= 0x80800000u) return;
    if (parts != g_shown || (parts & kText && word(rdram, header + 4 * 3) < g_rom_size)) show(rdram, parts);
    const std::span<const uint8_t> usa = recomp::get_rom().first(g_rom_size);
    if (static Tables own; own.base != 0 || own.read(usa, kUsaTableRom, kTable)) {
        std::lock_guard lock(g_mutex);
        place_pause_words(rdram, usa, own);
        placed = true;
    }
}

// func_800BDE0C draws the HUD's parts that changed. All of it, as at a level's
// start, after another set of pictures: at once, not one by one with the
// sounds of filling up.
void halberd::japanese_around_hud(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kDrawAll = 0x800F4D14, kAtOnce = 0x800BE508, kLives = 0x800D6EA0, kPower = 0x800D6EA8, kBossShown = 0x800D6EAC;
    if (!g_hud_again.exchange(false) || word(rdram, kDrawAll) != 0) return original(rdram, ctx);
    const uint32_t at_once = word(rdram, kAtOnce);
    word(rdram, kDrawAll) = word(rdram, kAtOnce) = 1;
    word(rdram, kLives) = word(rdram, kPower) = ~0u;
    const recomp_context saved = *ctx;
    original(rdram, ctx);
    hud_drawn_anew();
    word(rdram, kAtOnce) = at_once;
    for (uint32_t i = 0; g_boss_health != nullptr && i < std::min(word(rdram, kBossShown), 30u); i++) {
        recomp_context call = saved;
        call.r4 = i;
        call.r5 = 1;
        g_boss_health(rdram, &call);
    }
}

void halberd::japanese_hud_again() { g_hud_again = true; }

void halberd::japanese_bind(recomp_func_t* boss_health) {
    g_boss_health = boss_health;
}

bool halberd::japanese_ready() {
    return g_ready;
}

std::string halberd::japanese_problem() {
    std::lock_guard lock(g_mutex);
    return g_problem;
}

uint32_t halberd::japanese_origin(uint32_t rom) {
    if (rom < g_rom_size) return rom;
    std::lock_guard lock(g_copied_mutex);
    for (const auto& half : g_copied) {
        auto at = half.upper_bound(rom);
        if (at != half.begin() && rom < (--at)->second.to) return rom - at->first + at->second.from;
    }
    return rom;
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
                if (take(read_rom_image(path), path.filename().string(), why)) store(options().data_dir / kStored);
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
