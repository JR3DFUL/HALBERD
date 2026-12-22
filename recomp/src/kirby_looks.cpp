// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: each player's Kirby colours, for coop.cpp, which draws them, and mods.
//
// Kirby 64 has four Kirbys, pink, yellow, green and blue, in the minigames
// (100-Yard Hop, Bumper Crop Bump, Checkerboard Chase): model 0x300B8 with
// texture animation 0x300B0 stopped at its colour, whose step n is the
// body's palette n (images 0x303A3, 0x303A5, 0x303A7, 0x303A9) and the arms'
// and feet's primitive colour n. They are read from the ROM once: player n's
// is the n-th, unless a mod gives it another.
//
// For mods (imported from "*"; KirbyLook is u16 body[16]; u32 arms, feet, whole_eyes):
//   s32  halberd_mod_on(void)                        whether the mod is on (the code of the mods
//                                                    HALBERD comes with is loaded either way)
//   s32  halberd_option_line(const char* option, char* out, s32 size)
//                                                    what the picked option's line has after its
//                                                    name in the options_from file; 0: none
//   void halberd_option_unread(const char* option)   that made no sense: the menu says so
//   s32  halberd_game_kirby(s32 color, KirbyLook*)   the game's own, 0 pink to 3 blue; 0: not read yet
//   void halberd_set_kirby(s32 player, KirbyLook*)   player 0-3's (0 without co-op too); NULL: its own again

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "librecomp/game.hpp"
#include "librecomp/helpers.hpp"
#include "librecomp/mods.hpp"
#include "librecomp/overlays.hpp"

#include "halberd.hpp"
#include "kirby_looks.hpp"

namespace {

using halberd::kKirbyPlayers;
using halberd::KirbyLook;

constexpr uint32_t kBanks = 0x800D0184;  // D_800D0184: struct BankHeader* by bank
constexpr uint32_t kBankImages = 0x08, kBankAnims = 0x10;  // its tables: offsets, then their ROM base
constexpr uint32_t kPalettes[kKirbyPlayers] = {0x303A3, 0x303A5, 0x303A7, 0x303A9};
constexpr uint32_t kAnimation = 0x300B0;

// (A mod's memory is past the game's, from 0x81000000 on.)
uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x1FFFFFFC));
}
uint16_t& half(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x1FFFFFFE) ^ 2));
}

struct Part {  // of the ROM
    uint32_t at = 0, size = 0;
};
Part asset(uint8_t* rdram, uint32_t id, uint32_t table) {
    const uint32_t bank = word(rdram, kBanks + 4 * (id >> 16));
    if ((bank >> 24) != 0x80) return {};
    const uint32_t entries = word(rdram, bank + table) + 4 * (id & 0xFFFF), base = word(rdram, bank + table + 4);
    if ((entries >> 24) != 0x80) return {};
    const Part p{word(rdram, entries) + base, word(rdram, entries + 4) - word(rdram, entries)};
    return p.size == 0 || p.size > 0x1000 || (p.at & 1) != 0 || p.at + p.size > recomp::get_rom().size() ? Part{} : p;
}

uint32_t be32(uint32_t a) {
    const std::span<const uint8_t> r = recomp::get_rom();
    return a + 4 <= r.size() ? (uint32_t(r[a]) << 24) | (uint32_t(r[a + 1]) << 16) | (uint32_t(r[a + 2]) << 8) | r[a + 3] : 0;
}

// The primitive colours a texture animation's track sets, in order (its
// commands as animProcessTextureAnimation reads them; colours are the
// "extra" values, primColor the first).
std::vector<uint32_t> track_prims(const Part& a, uint32_t o) {
    std::vector<uint32_t> prims;
    for (int n = 0; n < 64 && o + 4 <= a.size; n++) {
        const uint32_t w = be32(a.at + o), cmd = w >> 25, mask = (w << 7) >> 22;
        const uint32_t args = static_cast<uint32_t>(std::popcount(mask));
        o += 4;
        if (cmd >= 18 && cmd <= 21) {  // ANIM_CMD_SET_EXTRA_VALUE*
            if ((mask & 1) != 0 && o + 4 <= a.size) prims.push_back(be32(a.at + o));
            o += 4 * args;
        } else if (cmd == 5 || cmd == 6) {  // with rates
            o += 8 * args;
        } else if ((cmd >= 3 && cmd <= 4) || (cmd >= 7 && cmd <= 11)) {
            o += 4 * args;
        } else if (cmd != 2 && cmd != 12) {  // the end, a jump, or what this does not read
            break;
        }
    }
    return prims;
}

struct State {
    bool read = false;
    int tries = 0;
    std::array<KirbyLook, kKirbyPlayers> own{};  // the game's four
    std::array<KirbyLook, kKirbyPlayers> now{};  // the players'
    uint32_t generation = 0;
} g;

void read_own(uint8_t* rdram) {
    const Part anim = asset(rdram, kAnimation, kBankAnims);
    if (anim.size == 0) return;
    const std::span<const uint8_t> rom = recomp::get_rom();
    for (int p = 0; p < kKirbyPlayers; p++) {
        const Part pal = asset(rdram, kPalettes[p], kBankImages);
        if (pal.size != 32) return;
        for (uint32_t i = 0; i < 16; i++) g.own[p].body[i] = static_cast<uint16_t>((rom[pal.at + 2 * i] << 8) | rom[pal.at + 2 * i + 1]);
    }
    // The animation's tracks that set a colour a player or more (its
    // relocated words, at block +0xC on, hold the offsets of its tracks and
    // of the lists of them). The arms' are skin: more green than the feet's.
    const uint32_t relocs = std::min(be32(anim.at + 8), 256u);
    for (uint32_t r = 0; r < relocs && 16 + 4 * r <= anim.size; r++) {
        const uint32_t at = be32(anim.at + 12 + 4 * r);
        if (at + 4 > anim.size) continue;
        const uint32_t track = be32(anim.at + at);
        if ((track & 3) != 0 || track + 4 > anim.size || (be32(anim.at + track) >> 25) == 0) continue;  // a list of tracks
        const std::vector<uint32_t> prims = track_prims(anim, track);
        if (prims.size() < static_cast<size_t>(kKirbyPlayers)) continue;
        const bool arms = ((prims[0] >> 16) & 0xFF) >= 0x60;
        for (size_t p = 0; p < kKirbyPlayers; p++) (arms ? g.own[p].arms : g.own[p].feet) = prims[p] & 0xFFFFFF00;
    }
    g.now = g.own;
    g.read = true;
    g.generation = 1;
}

// A mod's KirbyLook: 16 halfwords and three words.
void look_from(uint8_t* rdram, uint32_t at, KirbyLook& l) {
    for (uint32_t i = 0; i < 16; i++) l.body[i] = half(rdram, at + 2 * i);
    l.arms = word(rdram, at + 32) & 0xFFFFFF00;
    l.feet = word(rdram, at + 36) & 0xFFFFFF00;
    l.whole_eyes = word(rdram, at + 40) != 0;
}
void look_to(uint8_t* rdram, uint32_t at, const KirbyLook& l) {
    for (uint32_t i = 0; i < 16; i++) half(rdram, at + 2 * i) = l.body[i];
    word(rdram, at + 32) = l.arms;
    word(rdram, at + 36) = l.feet;
    word(rdram, at + 40) = l.whole_eyes ? 1 : 0;
}

void mod_on(uint8_t*, recomp_context* ctx, size_t mod_index) {
    ctx->r2 = halberd::included_mod_on(recomp::mods::get_mod_id(mod_index)) ? 1 : 0;
}
void option_line(uint8_t* rdram, recomp_context* ctx, size_t mod_index) {
    const std::string line = halberd::mod_option_line(recomp::mods::get_mod_id(mod_index), _arg_string<0>(rdram, ctx));
    const gpr out = ctx->r5;
    const size_t size = static_cast<uint32_t>(ctx->r6);
    const bool ok = !line.empty() && line.size() < size;
    for (size_t i = 0; ok && i <= line.size(); i++) MEM_B(i, out) = i < line.size() ? line[i] : 0;
    ctx->r2 = ok ? 1 : 0;
}
void option_unread(uint8_t* rdram, recomp_context* ctx, size_t mod_index) {
    halberd::mod_option_unread(recomp::mods::get_mod_id(mod_index), _arg_string<0>(rdram, ctx));
}
void game_kirby(uint8_t* rdram, recomp_context* ctx) {
    const int32_t color = static_cast<int32_t>(ctx->r4);
    const bool ok = g.read && color >= 0 && color < kKirbyPlayers;
    if (ok) look_to(rdram, static_cast<uint32_t>(ctx->r5), g.own[color]);
    ctx->r2 = ok ? 1 : 0;
}
void set_kirby(uint8_t* rdram, recomp_context* ctx) {
    const int32_t player = static_cast<int32_t>(ctx->r4);
    const uint32_t from = static_cast<uint32_t>(ctx->r5);
    if (!g.read || player < 0 || player >= kKirbyPlayers) return;
    KirbyLook look = g.own[player];
    if (from != 0) look_from(rdram, from, look);
    if (look == g.now[player]) return;
    g.now[player] = look;
    g.generation++;
}

} // namespace

void halberd::register_mod_exports() {
    recomp::overlays::register_ext_base_export("halberd_mod_on", mod_on);
    recomp::overlays::register_ext_base_export("halberd_option_line", option_line);
    recomp::overlays::register_ext_base_export("halberd_option_unread", option_unread);
    recomp::overlays::register_base_export("halberd_game_kirby", game_kirby);
    recomp::overlays::register_base_export("halberd_set_kirby", set_kirby);
}

// Once per game update, on the game's thread, until the game's own are read
// (the bank tables are there from early on).
void halberd::kirby_looks_frame(uint8_t* rdram) {
    if (!g.read && g.tries++ < 3600) read_own(rdram);
}

uint32_t halberd::kirby_looks_generation() {
    return g.generation;
}
const KirbyLook& halberd::kirby_look(int player) {
    return g.now[player];
}
const KirbyLook& halberd::kirby_own_look() {
    return g.own[0];
}
