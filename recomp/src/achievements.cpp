// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Recomp Achievements, RecompLauncher's achievements, through
// its rl_achievements library (third_party/RecompAchievements, unmodified;
// see recomp/README.md, "Dependencies"). The list for the game, rules on the
// console's memory, is written on RecompLauncher's site and sent by the
// launcher when the game starts; the library checks the rules once a frame
// and reports what unlocks to the launcher. Nothing else is needed here.
//
// Started without RecompLauncher (no RL_SESSION in the environment), the
// library does nothing: no connection, no files, nothing on screen.
// RL_ACH_TEST=<list.json> (or 1) is the library's Test Mode for list
// makers: unlocks go to the log and to rl_achievements_test.log.
// Its RetroAchievements part is not built.
//
// When. Once per game update, at the entry of func_80000510 (gtlMain's stack
// check, called each pass of its loop before it waits for the next tick, in
// every scene: menus, levels, cutscenes), on the game thread while no other
// game thread runs, so the rules see a whole frame's memory.
//
// Not once a cheat has been on, until the next start.
//
// Memory. Rules use N64 addresses (RDRAM offsets 0x000000-0x7FFFFF, as
// emulators and the decomp's symbol map give them; KSEG0/KSEG1 addresses
// work too) and console byte order. RDRAM here is native-endian 32-bit
// words, so the byte at A is rdram[A ^ 3].

#include "halberd.hpp"

#include <cstdio>
#include <cstdlib>

#include <rl_achievements.h>

namespace {

constexpr uint32_t kRdramSize = 8 * 1024 * 1024;
uint8_t* g_rdram = nullptr;
bool g_started = false;

uint32_t read_ram(uint32_t address, uint8_t* buffer, uint32_t num_bytes, void*) {
    address &= 0x1FFFFFFF;
    if (g_rdram == nullptr || address >= kRdramSize) {
        return 0;
    }
    if (num_bytes > kRdramSize - address) {
        num_bytes = kRdramSize - address;
    }
    for (uint32_t i = 0; i < num_bytes; i++) {
        buffer[i] = g_rdram[(address + i) ^ 3];
    }
    return num_bytes;
}

} // namespace

void halberd::achievements_frame(uint8_t* rdram, recomp_context*) {
    if (!g_started) {
        g_started = true;
        g_rdram = rdram;
        rl_ach_set_info("halberd", kVersion);
        const bool connected = rl_ach_init("n64", read_ram, nullptr) != 0;
        const char* session = std::getenv("RL_SESSION");
        if (session != nullptr && session[0] != '\0') {
            fprintf(stdout, "[halberd] achievements: %s\n",
                    connected ? "connected to RecompLauncher"
                              : "RecompLauncher not reachable yet (the library keeps looking)");
            fflush(stdout);
        }
    }
    if (cheats_used()) return;  // (none are earned with a cheat on, until the next start)
    rl_ach_frame();
}
