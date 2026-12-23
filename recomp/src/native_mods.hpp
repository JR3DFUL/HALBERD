// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mods written in C++ (native_mods.cpp).
//
// The .cpp files in recomp/mods/<folder>/src are compiled into the program
// (CMakeLists.txt); each such mod hands over what it runs with a NativeMod.
// Nothing else in the program knows it: without its folder it is not there.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "recomp.h"

namespace halberd {

// Runs instead of a game function, with its registers and the function to
// run when it wants. Of several for one function, a mod's is outside
// HALBERD's: what it runs is HALBERD's, which runs the game's.
using AroundFunc = void(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
struct GameWrap {
    const char* func;
    AroundFunc* around;
};

struct NativeMod {
    std::string id;  // its mod.json's
    std::vector<GameWrap> wraps;
    // The game functions it calls, by address, once the game code is made.
    void (*bind)(const std::function<recomp_func_t*(uint32_t vram)>& game_function) = nullptr;
    void (*update)(uint8_t* rdram) = nullptr;        // once per game update
    void (*thread_ended)(uint8_t* rdram) = nullptr;  // a game thread ended inside a function it runs
};

const std::vector<NativeMod>& native_mods();
struct AddNativeMod {  // at namespace scope, in one of its files
    explicit AddNativeMod(NativeMod mod);
};

// A mod's switch and options (mods.cpp), for the game's thread. The count
// goes up as any of them change.
uint32_t mods_changes();
bool mod_flag(const std::string& id, const char* option, bool otherwise);
double mod_number(const std::string& id, const char* option, double otherwise);
uint32_t mod_choice(const std::string& id, const char* option, uint32_t otherwise);  // by its place in the list

} // namespace halberd
