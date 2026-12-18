// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Test aids for unattended coverage runs. NOT part of normal play: nothing
// here changes the game unless its environment variable is set.
//
// * Game RAM access for KIRBY_INPUT_SCRIPT's wait steps (`?addr==value`).
//   The generated code calls halberd_test_attach(rdram) once, from a hook at
//   the top of game_tick (kirby64.toml, "coverage test aids"), which is how
//   the host learns where the game's RDRAM lives.
//
// * HALBERD_WARP=<world>-<stage> (1-based; world 1 = Pop Star .. 7 = Dark
//   Star, stage = the dot on the planet map, the boss being the last one:
//   Pop Star 1-4, Rock/Aqua/Neo/Shiver Star 1-5, Ripple Star 1-4, Dark Star
//   1). The FIRST time the game opens the planet select (func_80159A54_ovl4,
//   game state 0xB) it returns at once as if that planet had been picked;
//   the first planet map after that (func_8015531C_ovl4, state 0xC) returns
//   as if that stage had been picked. Everything else, file select before
//   and the stage itself, is the game's own code; after the warp the menus
//   behave normally again. It writes exactly what those two menus write when
//   a player confirms a choice:
//     D_800D6B98  chosen world (0-based)    D_800D6B9C  chosen stage (0-based)
//     D_800D6B78  0 = confirmed, 1 = backed out
//   (src/ovl1/game.c game_tick, cases 11 and 12; src/ovl4/ovl4_2.c). The
//   addresses are fixed by the byte-exact ROM and named after the decomp.
//   HALBERD_WARP=<world>-<stage>@<area> also enters the stage at area
//   <area> (0-based), the way a door to the next area does
//   (src/ovl2/ovl2_2.c func_800F6C40, func_800F7844): when game_tick first
//   dispatches the stage (state 15) after the warp it sets D_800BE4FC = 1
//   ("enter at D_800BE534") and D_800BE534 = <area>. Dark Star area 2 is
//   the final boss (7-1@2, as the game's own boss-battle mode does).
//   HALBERD_WARP=<world>-<stage>@<area>.<entrance> enters at that entrance
//   (a door's way in: D_800BE4FC = 2 with D_800BE52C..D_800BE538, as
//   func_800F9438 sets them), for a room whose entrance 0 is not a way in.
//
// * HALBERD_WARP=state:<n>: the first time game_tick is about to dispatch
//   game state 11 (the planet select, i.e. right after a file was started
//   from the file select), it dispatches state <n> instead -- for parts of
//   the game only reachable by beating a boss: 18 is the ending after
//   Miracle Matter, 19 the ending after the final boss (with the credits).
//   The hook sits just before game_tick's `switch (gGameState)`.

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "halberd.hpp"

namespace {

std::atomic<uint8_t*> g_rdram{nullptr};

constexpr uint32_t kRdramBase = 0x80000000u;
constexpr uint32_t kRdramSize = 0x00800000u;  // 8 MiB (Expansion Pak)

// Decomp symbols (kirby64_decomp, src/ovl1/game.c, src/ovl4/ovl4_2.c).
constexpr uint32_t D_800D6B78 = 0x800D6B78;  // planet/world menu result: 0 confirmed, 1 back
constexpr uint32_t D_800D6B98 = 0x800D6B98;  // chosen world, 0-based
constexpr uint32_t D_800D6B9C = 0x800D6B9C;  // chosen stage, 0-based
constexpr uint32_t gGameState = 0x800BE4F0;  // game_tick's state
constexpr uint32_t D_800BE4FC = 0x800BE4FC;  // stage entry: 1 = enter at area D_800BE534
constexpr uint32_t D_800BE534 = 0x800BE534;  // area to enter
constexpr uint32_t D_800BE52C = 0x800BE52C;  // (D_800BE4FC 2) world, stage, area, entrance
constexpr uint32_t D_800BE530 = 0x800BE530;
constexpr uint32_t D_800BE538 = 0x800BE538;

// Stages per world (D_800BE560 in the ROM: 4,5,5,5,5,4,1).
constexpr int kStagesPerWorld[7] = {4, 5, 5, 5, 5, 4, 1};

struct Warp {
    bool parsed = false;
    bool enabled = false;
    int world = 0;  // 0-based
    int stage = 0;  // 0-based
    int state = -1; // HALBERD_WARP=state:<n>
    int area = -1;  // HALBERD_WARP=<w>-<s>@<area>
    int entrance = -1;  // HALBERD_WARP=<w>-<s>@<area>.<entrance>
    std::atomic<int> phase{0};  // 0 = world pending, 1 = stage pending, 2 = done
};

Warp& warp() {
    static Warp w;
    if (!w.parsed) {
        w.parsed = true;
        const char* e = std::getenv("HALBERD_WARP");
        if (e != nullptr && e[0] != '\0') {
            int world = 0, stage = 0, state = 0;
            char tail = 0;
            if (std::sscanf(e, "state:%d%c", &state, &tail) == 1 && state >= 1 && state <= 34) {
                w.enabled = true;
                w.state = state;
                w.phase.store(2);  // no planet/stage warp
                fprintf(stdout, "[halberd] HALBERD_WARP: test aid on, first planet select becomes game state %d\n",
                        state);
            } else if (int area = -1, entrance = -1, n = std::sscanf(e, "%d-%d@%d.%d%c", &world, &stage, &area, &entrance, &tail);
                       (n == 2 || ((n == 3 || (n == 4 && entrance >= 0 && entrance < 32)) && area >= 0 && area < 16)) &&
                       world >= 1 && world <= 7 && stage >= 1 && stage <= kStagesPerWorld[world - 1]) {
                w.enabled = true;
                w.world = world - 1;
                w.stage = stage - 1;
                w.area = n >= 3 ? area : -1;
                w.entrance = n == 4 ? entrance : -1;
                fprintf(stdout, "[halberd] HALBERD_WARP: test aid on, first planet select goes to %d-%d area %d\n",
                        world, stage, n >= 3 ? area : 0);
            } else {
                fprintf(stderr, "[halberd] HALBERD_WARP=\"%s\" ignored: want state:<1-34> or <world>-<stage>, "
                                "world 1-7, stage 1-%d (Pop Star 1-4, Rock..Shiver Star 1-5, Ripple Star 1-4, "
                                "Dark Star 1)\n",
                        e, world >= 1 && world <= 7 ? kStagesPerWorld[world - 1] : 5);
            }
        }
    }
    return w;
}

void write_w(uint8_t* rdram, uint32_t vaddr, uint32_t value) {
    *reinterpret_cast<uint32_t*>(rdram + (vaddr - kRdramBase)) = value;
}

} // namespace

extern "C" void halberd_test_attach(uint8_t* rdram) {
    uint8_t* expected = nullptr;
    if (g_rdram.compare_exchange_strong(expected, rdram)) {
        warp();  // parse HALBERD_WARP early so a typo is reported at boot
    }
}

// Hook at the top of func_80159A54_ovl4 (planet select). Returns 1 to make
// the hook return from the function at once.
extern "C" int halberd_test_warp_world(uint8_t* rdram) {
    Warp& w = warp();
    int expected = 0;
    if (!w.enabled || !w.phase.compare_exchange_strong(expected, 1)) {
        return 0;
    }
    write_w(rdram, D_800D6B98, static_cast<uint32_t>(w.world));
    write_w(rdram, D_800D6B9C, 0);
    write_w(rdram, D_800D6B78, 0);
    if (w.world == 6) {
        // Dark Star has no planet map: game_tick goes straight to the stage.
        w.phase.store(2);
    }
    fprintf(stdout, "[halberd] HALBERD_WARP: planet select skipped, world %d\n", w.world + 1);
    fflush(stdout);
    return 1;
}

// Hook at the top of func_8015531C_ovl4 (planet map / stage select).
extern "C" int halberd_test_warp_level(uint8_t* rdram) {
    Warp& w = warp();
    int expected = 1;
    if (!w.enabled || !w.phase.compare_exchange_strong(expected, 2)) {
        return 0;
    }
    write_w(rdram, D_800D6B9C, static_cast<uint32_t>(w.stage));
    write_w(rdram, D_800D6B78, 0);
    fprintf(stdout, "[halberd] HALBERD_WARP: planet map skipped, stage %d-%d\n", w.world + 1, w.stage + 1);
    fflush(stdout);
    return 1;
}

// Hook in game_tick just before `switch (gGameState)` (every loop pass).
extern "C" void halberd_test_state_hook(uint8_t* rdram) {
    static std::atomic<bool> done{false};
    Warp& w = warp();
    if (!w.enabled || done.load()) {
        return;
    }
    uint32_t* state = reinterpret_cast<uint32_t*>(rdram + (gGameState - kRdramBase));
    if (w.area >= 0) {
        if (w.phase.load() == 2 && *state == 15 && !done.exchange(true)) {
            write_w(rdram, D_800BE4FC, w.entrance >= 0 ? 2 : 1);
            write_w(rdram, D_800BE534, static_cast<uint32_t>(w.area));
            if (w.entrance >= 0) {
                write_w(rdram, D_800BE52C, static_cast<uint32_t>(w.world));
                write_w(rdram, D_800BE530, static_cast<uint32_t>(w.stage));
                write_w(rdram, D_800BE538, static_cast<uint32_t>(w.entrance));
            }
            fprintf(stdout, "[halberd] HALBERD_WARP: entering area %d\n", w.area);
            fflush(stdout);
        }
        return;
    }
    if (w.state < 0) {
        return;
    }
    if (*state == 11 && !done.exchange(true)) {
        *state = static_cast<uint32_t>(w.state);
        fprintf(stdout, "[halberd] HALBERD_WARP: game state 11 replaced by %d\n", w.state);
        fflush(stdout);
    }
}

bool halberd::test_ram_attached() {
    return g_rdram.load() != nullptr;
}

bool halberd::test_ram_read(uint32_t vaddr, int size, uint32_t& out) {
    uint8_t* rdram = g_rdram.load();
    if (rdram == nullptr || vaddr < kRdramBase || vaddr - kRdramBase + static_cast<uint32_t>(size) > kRdramSize ||
        (vaddr % static_cast<uint32_t>(size)) != 0) {
        return false;
    }
    uint32_t off = vaddr - kRdramBase;
    switch (size) {
        case 1: out = rdram[off ^ 3]; return true;
        case 2: out = *reinterpret_cast<const uint16_t*>(rdram + (off ^ 2)); return true;
        case 4: out = *reinterpret_cast<const uint32_t*>(rdram + off); return true;
        default: return false;
    }
}

bool halberd::test_ram_write(uint32_t vaddr, int size, uint32_t value) {
    uint8_t* rdram = g_rdram.load();
    if (rdram == nullptr || vaddr < kRdramBase || vaddr - kRdramBase + static_cast<uint32_t>(size) > kRdramSize ||
        (vaddr % static_cast<uint32_t>(size)) != 0) {
        return false;
    }
    uint32_t off = vaddr - kRdramBase;
    switch (size) {
        case 1: rdram[off ^ 3] = static_cast<uint8_t>(value); return true;
        case 2: *reinterpret_cast<uint16_t*>(rdram + (off ^ 2)) = static_cast<uint16_t>(value); return true;
        case 4: *reinterpret_cast<uint32_t*>(rdram + off) = value; return true;
        default: return false;
    }
}
