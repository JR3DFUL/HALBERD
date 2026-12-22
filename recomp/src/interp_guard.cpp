// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cutscenes without RT64's in-between frames.
//
// With a refresh rate above the game's, RT64 draws in-between frames into
// render targets of its own, redrawing what the frame's list draws. The
// cutscenes redraw only part of the picture each frame (the theater's
// curtains, the opening's clouds over the castle and the castle behind
// them stay from earlier frames), so in the in-between frames the rest is
// whatever those targets held before: black, or an old menu, flashing.
// While a cutscene plays (func_80154D60_ovl6, the game's cutscene player,
// which returns when the cutscene is over: game_code.cpp), each frame is
// sent through a small list of HALBERD's own that enables RT64's extended
// GBI, gives the frame an original rate no display reaches
// (G_EX_SETREFRESHRATE, so RT64 draws no in-between frames for it) and
// branches to the game's list. Play keeps its in-between frames.
// Meanwhile RT64 is also set to the original refresh rate (rt64_context.cpp,
// send_dl): above it, it rebuilds the frame's matrices from the last frame's
// match even with no in-between frame, which made the glow around Ripple Star
// a flashing white sheet as Ribbon leaves the planet in the opening.
//
// The planet select goes without them for one frame (skip_between_frame) where
// its camera and its model of space jump together (game_code.cpp,
// around_planet_move): the picture stays the same, but halfway between the two
// places was a flash of space torn apart.

#include <atomic>
#include <cstdint>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

inline void wr32(uint8_t* rdram, uint32_t a, uint32_t v) {
    *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)) = v;
}

constexpr uint32_t kOpNoop = 0xE0, kOpDl = 0xDE;  // F3DEX2 G_SPNOOP (RT64's hook), G_DL
constexpr uint32_t kHookMagic = 0x525464;         // RT64_HOOK_MAGIC_NUMBER
constexpr uint32_t kHookEnable = 0x1;             // RT64_HOOK_OP_ENABLE
constexpr uint32_t kExtendedOpcode = 0x64;        // RT64_EXTENDED_OPCODE
constexpr uint32_t kExSetRefreshRate = 0x9;       // G_EX_SETREFRESHRATE_V1
constexpr uint32_t kNoDisplayRate = 1000;         // an original rate above any display's
constexpr uint32_t kSameFrame = 0x5000;
constexpr uint32_t kListAddr = 0x00EF8000;        // physical, free space below frame_margins.cpp's lists

std::atomic<bool> g_cutscene{false};
// The one frame without in-between frames (skip_between_frame): asked for,
// then drawn (where its list was then), then sent.
std::atomic<bool> g_skip_asked{false};
std::atomic<uint32_t> g_skip_list{0};

} // namespace

void halberd::set_cutscene_playing(bool playing) {
    g_cutscene.store(playing, std::memory_order_relaxed);
}

bool halberd::cutscene_playing() {
    return g_cutscene.load(std::memory_order_relaxed);
}

void halberd::skip_between_frame() {
    g_skip_asked.store(true, std::memory_order_relaxed);
}

void halberd::skip_between_drawing(uint32_t list) {
    if (g_skip_asked.load(std::memory_order_relaxed)) {
        g_skip_asked.store(false, std::memory_order_relaxed);
        g_skip_list.store(list & 0x00FFFFFF, std::memory_order_relaxed);
    }
}

uint32_t halberd::interp_guard(uint8_t* rdram, uint32_t dl, uint32_t game_dl) {
    const uint32_t list = g_skip_list.load(std::memory_order_relaxed);
    // The two frames' lists lie 0xA000 apart, each frame's parts close together:
    // the one before may still wait to be sent.
    const uint32_t apart = game_dl > list ? game_dl - list : list - game_dl;
    const bool skip = list != 0 && apart < kSameFrame;
    if (skip) g_skip_list.store(0, std::memory_order_relaxed);
    if (settings().refresh_rate == RefreshMode::Original || !(skip || g_cutscene.load(std::memory_order_relaxed))) {
        return 0;
    }
    const uint32_t words[6] = {
        (kOpNoop << 24) | kHookMagic, (kHookEnable << 28) | kExtendedOpcode,  // gEXEnable
        (kExtendedOpcode << 24) | kExSetRefreshRate, kNoDisplayRate,         // gEXSetRefreshRate
        (kOpDl << 24) | (1u << 16), dl & 0x00FFFFF8,                         // gSPBranchList
    };
    for (uint32_t i = 0; i < 6; i++) wr32(rdram, kListAddr + 4 * i, words[i]);
    return kListAddr;
}
