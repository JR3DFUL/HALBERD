// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game code, recompiled from the player's ROM when the program starts.
//
// N64Recomp's library and its live recompiler (LiveRecomp, sljit), both of
// which librecomp already links, turn the ROM's MIPS code into native code
// in memory: the same recompiler and the same symbol file as N64Recomp's
// C output, without a C compiler. The whole game takes well under a second,
// so it is simply done at every start; nothing generated from the ROM is
// ever written to disk or shipped.
//
// Inputs, both compiled into the program (cmake/embed.cmake):
//   kirby64.toml                 N64Recomp's configuration for the game
//   symbols/kirby.us.syms.toml   sections and functions (names, addresses)
// N64Recomp reads both from files, so they are written to
// <data dir>/cache/gamecode/ first.
//
// Where the generated code calls back into the program:
//   - libultra functions the runtime implements (osContInit, ...) are
//     compiled as stubs with an entry hook that calls the runtime's
//     <name>_recomp;
//   - entry hooks (kEntryHooks) run a host function when a game function
//     starts; wraps (kWraps) can also skip the game function;
//   - in the middle of a function, an instruction patch in kirby64.toml
//     makes the game `jal` into one of HALBERD's hook functions
//     (kHookFuncs, at 0x80F00000 + 8 * n): small functions added to the
//     recompiled code whose entry hook does the host's work.
//
// Threads. ultramodern ends a game thread by throwing a C++ exception from
// inside a libultra call (osDestroyThread, or a wait the thread is destroyed
// in), caught where the thread started. Recompiled code has no unwind
// tables, so the exception must not travel through it: every libultra call
// from the game goes through halberd_run_hook(), and the idle loops' calls
// to pause_self through halberd_pause_self(), which catch it, and every
// game thread starts in halberd_thread_entry() (osCreateThread is handed that
// instead of the game's entry function), which marks a jump point; the hook
// jumps back there over the recompiled frames and the exception is thrown
// again from the host frame, where ultramodern catches it as usual.
//
// Registering the section table with librecomp follows Zelda64Recomp's
// src/main/register_overlays.cpp (GPL-3.0, Copyright (C) Zelda64Recomp
// contributors).

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "rabbitizer.hpp"
#include "config.h"                     // N64Recomp/src (compiled into the program)
#include "recompiler/context.h"
#include "recompiler/live_recompiler.h"
// rabbitizer's common/Utils.h defines CONST and UNUSED, which Windows.h
// (pulled in by the runtime's headers below) defines differently.
#undef CONST
#undef UNUSED

#include "recomp.h"
#include "librecomp/game.hpp"
#include "librecomp/overlays.hpp"
#include "librecomp/mods.hpp"
#include "librecomp/sections.h"
#include "ultramodern/ultramodern.hpp"

#include <setjmp.h>

#include "halberd.hpp"
#include "kirby_draw.hpp"
#include "visitors.hpp"
#include "menu.hpp"
#include "model_packs.hpp"
#include "native_mods.hpp"
#include "online_sync.hpp"
#include "path_trace.hpp"
#include "picture_packs.hpp"
#include "settings.hpp"
#include "sound_packs.hpp"
#include "game_audio.hpp"

#if defined(__linux__)
#include <unistd.h>
#endif

extern "C" {
// cmake/embed.cmake
extern const unsigned char halberd_embedded_config[];
extern const unsigned long long halberd_embedded_config_size;
extern const unsigned char halberd_embedded_symbols[];
extern const unsigned long long halberd_embedded_symbols_size;

// librecomp / ultramodern
void load_overlays(uint32_t rom, int32_t ram_addr, uint32_t size);
void yield_self_1ms(uint8_t* rdram);
void cop0_status_write(recomp_context* ctx, gpr value);
gpr cop0_status_read(recomp_context* ctx);
void switch_error(const char* func, uint32_t vram, uint32_t jtbl);
void do_break(uint32_t vram);

// HALBERD
uint32_t halberd_ai_len_read(uint32_t retraces);
void halberd_test_attach(uint8_t* rdram);
int halberd_test_warp_world(uint8_t* rdram);
int halberd_test_warp_level(uint8_t* rdram);
void halberd_test_state_hook(uint8_t* rdram);

// The libultra functions the runtime implements (N64ModernRuntime): those
// the game calls, and those in its function tables (so that a call through a
// function pointer reaches the runtime's version too).
#define HALBERD_LIBULTRA_FUNCS(X) \
    X(__osSetFpcCsr_recomp) X(osEPiRawStartDma_recomp) X(osJamMesg_recomp) X(osPfsFreeBlocks_recomp) \
    X(osSetTimer_recomp) \
    X(__ll_div_recomp) X(__ll_mul_recomp) X(__osDisableInt_recomp) X(__osMotorAccess_recomp) \
    X(__osRestoreInt_recomp) X(__osSpSetPc_recomp) X(__ull_div_recomp) X(__ull_rem_recomp) \
    X(osAiSetFrequency_recomp) X(osAiSetNextBuffer_recomp) X(osCartRomInit_recomp) \
    X(osContGetQuery_recomp) X(osContGetReadData_recomp) X(osContInit_recomp) \
    X(osContStartQuery_recomp) X(osContStartReadData_recomp) X(osCreateMesgQueue_recomp) \
    X(osCreatePiManager_recomp) X(osCreateThread_recomp) X(osCreateViManager_recomp) \
    X(osDestroyThread_recomp) X(osDpSetNextBuffer_recomp) X(osEPiStartDma_recomp) \
    X(osEepromLongRead_recomp) X(osEepromLongWrite_recomp) X(osEepromProbe_recomp) \
    X(osEepromRead_recomp) X(osEepromWrite_recomp) X(osGetCount_recomp) X(osGetThreadPri_recomp) \
    X(osGetTime_recomp) X(osInitialize_recomp) X(osInvalDCache_recomp) X(osInvalICache_recomp) \
    X(osMotorInit_recomp) X(osPfsAllocateFile_recomp) X(osPfsDeleteFile_recomp) \
    X(osPfsFindFile_recomp) X(osPfsInitPak_recomp) X(osPfsReadWriteFile_recomp) \
    X(osRecvMesg_recomp) X(osSendMesg_recomp) X(osSetEventMesg_recomp) X(osSetIntMask_recomp) \
    X(osSetThreadPri_recomp) X(osSetTime_recomp) X(osSpTaskLoad_recomp) X(osSpTaskStartGo_recomp) \
    X(osSpTaskYield_recomp) X(osSpTaskYielded_recomp) X(osStartThread_recomp) \
    X(osStopThread_recomp) X(osViBlack_recomp) X(osViGetCurrentFramebuffer_recomp) \
    X(osViGetNextFramebuffer_recomp) X(osViSetEvent_recomp) X(osViSetMode_recomp) \
    X(osViSetYScale_recomp) X(osViSwapBuffer_recomp) X(osVirtualToPhysical_recomp) \
    X(osWritebackDCacheAll_recomp) X(osWritebackDCache_recomp)

#define HALBERD_X(name) void name(uint8_t* rdram, recomp_context* ctx);
HALBERD_LIBULTRA_FUNCS(HALBERD_X)
#undef HALBERD_X
}

namespace {

using HookFunc = void(uint8_t* rdram, recomp_context* ctx);

// A fatal problem in the game code: log it, tell the player, stop.
[[noreturn]] void fatal(const std::string& message) {
    fprintf(stderr, "halberd-recomp: %s\n", message.c_str());
    fflush(stderr);
    fflush(stdout);
    halberd::fatal_error(message);
}

// ------------------------------------------------------------ host hooks

// dma_overlay_load(): register every overlay with librecomp the first time,
// then the one being loaded (its ROM start, ROM end and RAM address are the
// first three words of the struct in a0). Overlays share RAM addresses, so
// librecomp must know which one is in RAM for function lookups.
void hook_dma_overlay_load(uint8_t* rdram, recomp_context* ctx) {
    static bool all_registered = false;
    static const uint32_t kOverlays[][3] = {
        {0x043790, 0x07EC10, 0x8009B540}, {0x07EC10, 0x0B1B40, 0x800F61A0}, {0x0B1B40, 0x0F8630, 0x80151100},
        {0x0F8630, 0x103BB0, 0x80151100}, {0x103BB0, 0x135490, 0x8015C740}, {0x135490, 0x13E8F0, 0x80151100},
        {0x13E8F0, 0x174740, 0x80198880}, {0x174740, 0x17ECB0, 0x801D0C60}, {0x17ECB0, 0x1CBF50, 0x801D0C60},
        {0x1CBF50, 0x1E5AA0, 0x801DB1E0}, {0x1E5AA0, 0x1EB520, 0x801DB1E0}, {0x1EB520, 0x1F3160, 0x801DB1E0},
        {0x1F3160, 0x1FDDD0, 0x801DB1E0}, {0x1FDDD0, 0x205D40, 0x801DB1E0}, {0x205D40, 0x211490, 0x801DB1E0},
        {0x211490, 0x2263D0, 0x801DB1E0}, {0x2263D0, 0x2308C0, 0x801DB1E0}, {0x2308C0, 0x23E630, 0x8021DF20},
        {0x23E630, 0x2501C0, 0x8021DF20}, {0x2501C0, 0x250320, 0x80300000},
    };
    const uint32_t rom = static_cast<uint32_t>(MEM_W(0x0, ctx->r4));
    const uint32_t rom_end = static_cast<uint32_t>(MEM_W(0x4, ctx->r4));
    const int32_t ram = MEM_W(0x8, ctx->r4);
    if (!all_registered) {
        all_registered = true;
        for (const auto& o : kOverlays) {
            load_overlays(o[0], static_cast<int32_t>(o[2]), o[1] - o[0]);
        }
    }
    if (rom_end > rom) {
        load_overlays(rom, ram, rom_end - rom);
    }
    static int logged = 0;
    if (logged < 6) {
        logged++;
        fprintf(stdout, "[halberd] boot: overlay ROM 0x%06X-0x%06X loaded at 0x%08X\n", rom, rom_end,
                static_cast<uint32_t>(ram));
        fflush(stdout);
    }
}

void hook_test_attach(uint8_t* rdram, recomp_context*) {
    halberd_test_attach(rdram);
}

void hook_infinite_flight(uint8_t* rdram, recomp_context* ctx);

// fatal_printf(fmt, ...): the game stops for good (it waits for a button
// sequence on the fault screen); its message goes to the log.
void hook_fatal_printf(uint8_t* rdram, recomp_context* ctx) {
    std::string msg;
    for (uint32_t a = static_cast<uint32_t>(ctx->r4); msg.size() < 200; a++) {
        const char c = static_cast<char>(MEM_B(0, static_cast<int32_t>(a)));
        if (c == '\0') break;
        msg += c == '\n' ? ' ' : c;
    }
    fprintf(stdout, "[halberd] game: fatal_printf \"%s\"\n", msg.c_str());
    fflush(stdout);
}

// pop_spobj: a sprite from the free ones. Those done with wait for two pictures
// before they are free again (func_800AC610). With a picture that takes long the
// game goes on without drawing, and a minigame that makes its health bars and
// clock anew runs out: "Can't get spobj in mglib", for good. Then the waiting
// ones are free at once, the older ones first.
void hook_pop_sprite(uint8_t* rdram, recomp_context*) {
    constexpr int32_t kFree = static_cast<int32_t>(0x800DD6E0), kNew = kFree + 4, kOld = kFree + 12;  // (each: first, last)
    for (const int32_t waiting : {kOld, kNew}) {
        if (MEM_W(0, kFree) != 0) return;
        MEM_W(0, kFree) = MEM_W(0, waiting);
        MEM_W(0, waiting) = MEM_W(4, waiting) = 0;
    }
}

// Run a host function when a game function starts.
struct EntryHook {
    const char* func;
    HookFunc* hook;
};
std::atomic<bool> g_game_runs{false};
void hook_update(uint8_t* rdram, recomp_context* ctx) {
    g_game_runs = true;
    halberd::achievements_frame(rdram, ctx);
    halberd::japanese_frame(rdram);
    halberd::model_packs::frame(rdram);
    halberd::sound_packs::frame(rdram, ctx);
    halberd::game_audio::frame(rdram, ctx);
    halberd::kirby_looks_frame(rdram);
    for (const halberd::NativeMod& m : halberd::native_mods()) {
        if (m.update != nullptr) m.update(rdram);
    }
    halberd::visitors::frame(rdram, ctx);
    halberd::kirby_draw_frame(rdram);
    halberd::menu_hold_game();
}
// dma_read(ROM address, address, size)
void hook_dma_read(uint8_t*, recomp_context* ctx) {
    halberd::pictures::read_from_rom(halberd::japanese_origin(uint32_t(ctx->r4)), uint32_t(ctx->r5), uint32_t(ctx->r6));
}
constexpr EntryHook kEntryHooks[] = {
    {"dma_read", hook_dma_read},  // which pictures are in memory (picture_packs.cpp)
    {"dma_overlay_load", hook_dma_overlay_load},
    {"game_tick", hook_test_attach},  // HALBERD_TEST_* aids (test_aids.cpp)
    {"func_80003DC0", halberd::input_sync_game_ports},  // the game's players from its ports, each frame (input.cpp)
    {"func_80170D88_ovl3", hook_infinite_flight},       // puffed-up Kirby, each frame (above)
    {"fatal_printf", hook_fatal_printf},  // (above)
    {"pop_spobj", hook_pop_sprite},       // (above)
    {"func_80000510", hook_update},  // gtlMain's stack check: once per game update (achievements.cpp)
};

// Run a host function instead of a game function: `hook` (when it returns
// false the game function runs as usual), or `around`, which gets the
// registers and the game function's body to run when it wants.
using halberd::AroundFunc;
struct Wrap {
    const char* func;
    int (*hook)(uint8_t* rdram);
    AroundFunc* around;
};
void around_sky_layers(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // below
void around_particles(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // below
void around_wipe(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);        // below
// The game's cutscene player, which returns when the cutscene is over: no
// in-between frames meanwhile (interp_guard.cpp).
void around_cutscene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    halberd::set_cutscene_playing(true);
    original(rdram, ctx);
    halberd::set_cutscene_playing(false);
}
// The planet select's camera and space play one long animation: one planet
// after another, on past the last to the first, then the same way back
// (func_80158E98_ovl4(from, to, 2 on or 1 back), D_8015C368..D_8015C3BC). It passes
// the first planet at its ends and in its middle, which look the same but lie
// apart: a move that starts at the one it is not at jumps there, and in-between
// frames would show it on the way (interp_guard.cpp). Only that frame goes without.
bool g_planet_middle = false;  // at the first planet: at the middle, not an end
void around_planets(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_planet_middle = false;  // (it starts at an end)
    original(rdram, ctx);
}
void around_planet_move(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool first = ctx->r4 == 0, on = ctx->r6 == 2;
    if (first && on == g_planet_middle) halberd::skip_between_frame();
    g_planet_middle = ctx->r5 == 0 && on;
    original(rdram, ctx);
}
// Rumble for a player's controller, by port: -1 for one that is not there (the
// minigames ask for all four players), and the game then writes before its
// lists of the four ports. The next request for the last port ran for ever.
void around_rumble(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (static_cast<uint32_t>(ctx->r4) < 4) original(rdram, ctx);
}
void around_matrix(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // below
// (Kirby's colours are kirby_draw.cpp's; mods in C++ bring their own.)
constexpr Wrap kWraps[] = {
    {"renderPrepareModelMatrix", nullptr, around_matrix},  // an object's matrix goes into the list
    {"func_800A9250", nullptr, halberd::around_model_load},  // a model file is loaded (texture_seams.cpp)
    {"func_800BDE0C", nullptr, halberd::japanese_around_hud},  // the HUD (japanese.cpp)
    {"func_80154D60_ovl6", nullptr, around_cutscene},  // a cutscene plays
    {"alCSPPlay", nullptr, halberd::sound_packs::around_play},  // a song starts, its volume, and its end (sound_packs.cpp)
    {"alCSPSetVol", nullptr, halberd::sound_packs::around_volume},
    {"func_8002D180", nullptr, halberd::sound_packs::around_stop},
    {"func_80023360", nullptr, halberd::game_audio::around_effects_volume},  // the volume of all sound effects (game_audio.cpp)
    {"func_80159A54_ovl4", halberd::visitors::pick_world, nullptr},  // HALBERD_WARP
    {"func_8015531C_ovl4", halberd::visitors::pick_level, nullptr},
    {"func_80100790", nullptr, around_sky_layers},  // the level's sky (widescreen)
    {"func_8009E8F4", nullptr, around_particles},   // the 2D effects (widescreen)
    {"func_800BB98C", nullptr, around_wipe},        // the star wipe (widescreen)
    {"func_800BB364", nullptr, around_rumble},      // rumble starts
    {"func_800BB394", nullptr, around_rumble},      // and ends: all of it,
    {"func_800BB3C0", nullptr, around_rumble},      // or one kind
    {"gtlMain", nullptr, halberd::online::around_scene},  // a scene runs (online_sync.cpp)
    {"contSetPlayerPads", nullptr, halberd::online::around_pads},  // the game takes the controllers (online_sync.cpp)
    {"func_80159828_ovl4", nullptr, around_planets},  // the planet select starts
    {"func_80158E98_ovl4", nullptr, around_planet_move},  // the planet select: on to another planet
};

// Where the game's functions are, by address: in the ROM, how many words (several
// overlays may be loaded at one address).
std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> g_function_starts;

// Game functions the hook functions call, resolved when the code is built.
recomp_func_t* g_func_80020EB4 = nullptr;  // audio busy query
recomp_func_t* g_func_80020BB8 = nullptr;  // BGM playing query
recomp_func_t* g_func_800A2C80 = nullptr;  // game_tick's per-iteration call
recomp_func_t* g_func_HS64_PerspectiveF = nullptr;

// auThreadMain, 0x8002013C/0x80020140: `lui $t8, 0xA450; lw $t9, 0x4($t8)`
// reads AI_LEN after a retrace; 0x80020804/0x80020808 (`lui $t9, 0xA450;
// lw $t6, 0x4($t9)`) after an audio restart. Both pairs become `jal <hook>;
// nop`: the hook does the lui and the read (src/audio.cpp's AI model).
void hook_ai_len_retrace(uint8_t*, recomp_context* ctx) {
    ctx->r24 = static_cast<gpr>(static_cast<int32_t>(0xA4500000u));
    ctx->r25 = static_cast<gpr>(static_cast<int32_t>(halberd_ai_len_read(1)));
}
void hook_ai_len_restart(uint8_t*, recomp_context* ctx) {
    ctx->r25 = static_cast<gpr>(static_cast<int32_t>(0xA4500000u));
    ctx->r14 = static_cast<gpr>(static_cast<int32_t>(halberd_ai_len_read(0)));
}

// Busy-wait loops: the call each loop makes is redirected here, which yields
// to the scheduler and then makes the call.
void hook_yield_80020EB4(uint8_t* rdram, recomp_context* ctx) {
    yield_self_1ms(rdram);
    g_func_80020EB4(rdram, ctx);
}
void hook_yield_80020BB8(uint8_t* rdram, recomp_context* ctx) {
    yield_self_1ms(rdram);
    g_func_80020BB8(rdram, ctx);
}
void hook_yield_osGetTime(uint8_t* rdram, recomp_context* ctx) {
    yield_self_1ms(rdram);
    osGetTime_recomp(rdram, ctx);
}

// game_tick's loop head calls func_800A2C80 and then reads gGameState; the
// HALBERD_WARP=state:<n> test aid runs in between.
void hook_state_800A2C80(uint8_t* rdram, recomp_context* ctx) {
    g_func_800A2C80(rdram, ctx);
    halberd_test_state_hook(rdram);
}

// ---- Enhancements ([enhancements] in settings.toml, the menu's Enhancements
// page). Read every time the game gets here, so a change applies at once.

inline float float_of(gpr bits) {
    const uint32_t u = static_cast<uint32_t>(bits);
    float f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}
inline gpr bits_of(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return static_cast<gpr>(static_cast<int32_t>(u));
}

// [enhancements] infinite_flight. func_80170D88_ovl3, puffed-up Kirby's
// per-frame action, counts gKirbyState.floatTimer down from 0xF0: under
// 0x5B he strains, at 0x3C he flaps tiredly, at 0 he lets the air out. Set
// back to 0xF0 as it starts, it never runs out. Partners' states are swapped
// in while theirs runs, so every Kirby flies on.
void hook_infinite_flight(uint8_t* rdram, recomp_context*) {
    if (halberd::infinite_flight_now()) {
        *reinterpret_cast<uint32_t*>(rdram + (0x8012E7DCu & 0x3FFFFFF)) = 0xF0;  // gKirbyState.floatTimer (+0x1C)
    }
}

// Widescreen objects. func_800F6830 (ovl2, the level's per-frame update)
// builds D_800D6ED0, the view x projection matrix the game tests positions
// against -- which entities spawn (func_800F7578) and whether one is on
// screen (func_800A4F48, func_800A509C) -- with `jal HS64_PerspectiveF` at
// 0x800F68F0, aspect ratio in $a3. That is the camera's 4:3; RT64 widens
// only the picture. Widened by the same factor here, the game's own idea of
// the screen covers everything shown. Only that matrix: what is drawn comes
// from the camera's own, untouched.
void hook_logic_perspective(uint8_t* rdram, recomp_context* ctx) {
    const float widen = halberd::online::session_wide(halberd::widescreen_factor());
    const float aspect = float_of(ctx->r7);
    if (widen > 1.0f && aspect > 0.0f) {
        ctx->r7 = bits_of(aspect * widen);
    }
    g_func_HS64_PerspectiveF(rdram, ctx);
}

// A level may be two objects: what is behind Kirby's way (kind 0x24) and what
// is before it (0x25, func_800F81A4), which meet there. In Dark Star's second
// room the floor behind goes up and down a little and the one before does not:
// at more than the N64's resolution there is a crack between them. This finds,
// for a part before that does not move, the one behind at the same place that does.
uint32_t moving_twin(uint8_t* rdram, uint32_t part) {
    constexpr uint32_t kKind = 0x800DD710, kGObjOf = 0x800DE350, kSlots = 0x70, kBehind = 0x24, kBefore = 0x25;
    constexpr uint32_t kGObj = 0x04, kNext = 0x08, kChild = 0x10, kPlace = 0x1C, kAnimation = 0x6C, kRoot = 0x3C;
    const auto word = [&](uint32_t a) { return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC)); };
    const uint32_t slot = word(word(part + kGObj));
    if (slot >= kSlots || word(kKind + 4 * slot) != kBefore || word(part + kAnimation) != 0) return 0;
    for (uint32_t s = 0; s < kSlots; s++) {
        if (word(kKind + 4 * s) != kBehind) continue;
        uint32_t todo[32] = {word(word(kGObjOf + 4 * s) + kRoot)}, count = 1;
        for (uint32_t seen = 0; count > 0 && seen < 256; seen++) {
            const uint32_t at = todo[--count];
            if (at < 0x80000400 || at >= 0x80800000) continue;
            if (word(at + kAnimation) != 0 && word(at + kPlace) == word(part + kPlace) && word(at + kPlace + 4) == word(part + kPlace + 4) &&
                word(at + kPlace + 8) == word(part + kPlace + 8)) {
                return at;
            }
            for (const uint32_t next : {word(at + kNext), word(at + kChild)}) {
                if (next != 0 && count < 32) todo[count++] = next;
            }
        }
    }
    return 0;
}

// HALBERD's own pieces of a frame's lists, one after another and round again
// (physical, after co-op's spare pools): several frames' worth.
namespace ring {

constexpr uint32_t kBase = 0x00A30000, kEnd = 0x00A3E000;
constexpr uint32_t kLists = kBase + 0x80;  // (before that, what never changes)
uint32_t g_cursor = kLists;

uint32_t take(uint32_t bytes) {
    if (g_cursor + bytes > kEnd) g_cursor = kLists;
    return std::exchange(g_cursor, g_cursor + bytes);
}

}  // namespace ring

// What always faces the camera (trees, flowers, stars): the game works out
// where it is on the screen by itself and puts that into the RSP (G_MW_MATRIX,
// renderPrepareModelMatrix), instead of a matrix the RSP multiplies by the
// camera's. RT64 divides the camera out of it again, which leaves the column
// for perspective at 0 or, by rounding, next to it. RT64 takes matrices apart
// for its in-between frames, and with anything in that column it works out a
// perspective that throws the object off the screen: 1-3's trees by the
// drawbridge went and came as the camera moved.
// So those are mixed as they are (gEXMatrixGroup without decomposing).
//
// And RT64 has to be told what is what. By itself it takes, for each thing
// drawn, the nearest one of last frame's that looked the same, however far
// away: as one Kirby's spikes went in and another's came out, the one flew
// across the room to become the other, for as long as the pictures between two
// frames last. So each part has a number (the group's id): it is only mixed
// with itself. An object gets others as it comes, is another one than before,
// or has jumped.
namespace parts {

constexpr uint32_t kAutoId = 0xFFFFFFFF;
constexpr uint32_t kPlain = ring::kBase + 0x50;  // the list for what has no number

uint32_t& word(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)); }

// `at`: 40 bytes for a list that says how what follows is mixed.
void put_group(uint8_t* rdram, uint32_t at, uint32_t id, bool as_it_is) {
    // (All "auto", but no mixing of vertices and texture coordinates.)
    constexpr uint32_t kDecompose = 1u << 2, kAny = 1u << 17, kAuto = 2u << 3 | 2u << 5 | 2u << 7 | 2u << 9 | 2u << 11 | 2u << 15 | 2u << 24;
    for (const uint32_t w : {0xE0525464u, 0x10000064u,  // gEXEnable
                             0x6400000Cu, id, kAuto | (as_it_is ? 0u : kDecompose) | (id == kAutoId ? kAny : 0u), 0u,  // gEXMatrixGroup
                             0xE0525464u, 0x20000000u,  // gEXDisable
                             0xDF000000u, 0u}) {
        word(rdram, at) = w;
        at += 4;
    }
}

void call(uint8_t* rdram, uint32_t list, uint32_t group) {
    uint32_t& to = word(rdram, list);
    word(rdram, to) = 0xDE000000, word(rdram, to + 4) = 0x80000000 | group;
    to += 8;
}

// Something that is drawn, and where: another one when it was not there in the
// last picture, or far from here.
struct Seen {
    uint32_t what = 0, frame = 0, number = 0;
    float at[3] = {};
    uint32_t now(uint32_t is, uint32_t of, const float (&here)[3]) {
        constexpr float kJump = 80.0f;  // in a frame (Kirby is about 30 wide)
        static uint32_t last = 0;
        if (number != 0 && frame == of && what == is) return number;
        float away = 0.0f;
        for (int k = 0; k < 3; k++) away = std::max(away, std::fabs(here[k] - at[k]));
        if (number == 0 || what != is || of - frame > 1 || !(away <= kJump)) number = ++last;
        what = is, frame = of;
        std::copy_n(here, 3, at);
        return number;
    }
};

// A part's number, by what it draws, whose it is, and where both are.
// `matrix`: its own, in the memory.
uint32_t number_of(uint8_t* rdram, uint32_t part, uint32_t matrix) {
    constexpr uint32_t kSlots = 0x70, kKind = 0x800DD710, kModel = 0x800E02D0, kPlaces[3] = {0x800E25D0, 0x800E2790, 0x800E2950}, kDrawnFrame = 0x8003DCA8;
    constexpr uint32_t kGObj = 0x04, kDraws = 0x50;  // DObj.gobj, .data
    static Seen objects[kSlots];
    static std::unordered_map<uint32_t, Seen> seen;
    const uint32_t gobj = word(rdram, part + kGObj), slot = word(rdram, gobj), frame = word(rdram, kDrawnFrame);
    float at[3] = {};
    uint32_t object = 0;
    if (slot < kSlots) {
        for (int k = 0; k < 3; k++) std::memcpy(&at[k], &word(rdram, kPlaces[k] + 4 * slot), 4);
        object = objects[slot].now(gobj ^ word(rdram, kModel + 4 * slot) * 31 ^ word(rdram, kKind + 4 * slot) << 24, frame, at);
    }
    for (int k = 0; k < 3; k++) at[k] = matrix != 0 ? float(*reinterpret_cast<const int16_t*>(rdram + (((matrix & 0x00FFFFFF) + 0x18 + 2 * k) ^ 2))) : 0.0f;
    if (seen.size() > 4096) seen.clear();
    const uint32_t own = seen[part].now(gobj ^ word(rdram, part + kDraws) * 31, frame, at);
    const uint32_t id = object * 0x9E3779B1u ^ own * 0x85EBCA77u;
    return std::clamp(id ^ id >> 15, 1u, kAutoId - 1);
}

}  // namespace parts

void around_matrix(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const auto word = [&](uint32_t a) -> uint32_t& { return parts::word(rdram, a); };
    const uint32_t list = static_cast<uint32_t>(ctx->r4);  // Gfx**
    const uint32_t from = word(list);
    constexpr uint32_t kScale = 0x40;  // DObj.scale.v
    const uint32_t part = static_cast<uint32_t>(ctx->r5), twin = moving_twin(rdram, part);
    uint32_t own_scale[3];
    for (uint32_t k = 0; k < 3 && twin != 0; k++) own_scale[k] = std::exchange(word(part + kScale + 4 * k), word(twin + kScale + 4 * k));
    original(rdram, ctx);
    for (uint32_t k = 0; k < 3 && twin != 0; k++) word(part + kScale + 4 * k) = own_scale[k];
    if (halberd::settings().refresh_rate == halberd::RefreshMode::Original) return;
    const uint32_t to = word(list);
    if (to == from) return;
    bool as_it_is = false;
    uint32_t matrix = 0;
    for (uint32_t a = from; a < to && to - from < 0x1000 && !as_it_is; a += 8) {
        as_it_is = (word(a) & 0xFFFF0000) == 0xDB000000;
        if (matrix == 0 && word(a) >> 24 == 0xDA && halberd::game_ram(word(a + 4))) matrix = word(a + 4);
    }
    const uint32_t group = ring::take(40);
    parts::put_group(rdram, group, parts::number_of(rdram, part, matrix), as_it_is);
    parts::call(rdram, list, group);
}

// The star a stage opens and closes with, and the bosses' (func_800BB98C):
// a black model with a hole that grows until it is clear of the picture,
// 300 wide. Scaled up by as much as the picture is wider, it covers all of
// it, and is clear of its sides when it is over. Returns &dobj->scale.
void around_wipe(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const float widen = halberd::online::session_wide(halberd::widescreen_factor());
    const uint32_t scale = static_cast<uint32_t>(ctx->r2);
    if (widen <= 1.001f || (scale & 0xFF800003) != 0x80000000) return;
    for (uint32_t a : {scale, scale + 4}) {
        uint32_t& w = *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
        w = static_cast<uint32_t>(bits_of(float_of(static_cast<int32_t>(w)) * widen));
    }
    // Its camera shows 300 pixels; widened, the HUD's edge can stick out by
    // a pixel past that. Two more on each side cover it (black border, else).
    auto word = [&](uint32_t a) -> uint32_t& { return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)); };
    const uint32_t gobj = word(0x800D6B24);  // D_800D6B24: the wipe's camera object
    const uint32_t cam = gobj != 0 ? word(gobj + 0x3C) : 0;
    int16_t* const vscale = reinterpret_cast<int16_t*>(rdram + (((cam + 8) & 0x00FFFFFE) ^ 2));
    if (cam == 0 || *vscale != 600) return;
    *vscale = 608;
    word(cam + 0x1C) = static_cast<uint32_t>(bits_of(-152.0f));  // ortho.left, right
    word(cam + 0x20) = static_cast<uint32_t>(bits_of(152.0f));
}

// Widescreen sky. A level's sky (func_80100790, ovl2: its layers, SPObjs
// from GObj+0x4C) is drawn as rows of texture rectangles across the 4:3
// screen, and RT64 stretches a rectangle that spans the whole scissor
// width to the widened picture: the sky came out wider than the world and,
// as the camera turns, slid faster than it. So while it is drawn, each
// layer that spans the screen is squeezed by the widening around the
// screen's middle (its x scale and position; one that repeats to the right
// edge is moved back by whole periods to start off screen again), and
// RT64's stretch brings it back to its own size, now reaching the sides.
// The layers are put back afterwards; the game's own sky logic never sees
// the change.
//
// The sky between frames. Above the game's frame rate RT64 draws in-between
// frames by matching each frame's triangles with the last frame's; texture
// rectangles are never matched (GameFrame::set leaves rectangle projections
// out), so the sky stood still through each game frame while the world
// moved on, and jumped at 30 Hz against it, most of all as the camera tilts
// and turns with Kirby (the layers follow the camera, func_80100EE4). So
// while RT64 draws in-between frames, each layer's run of rectangles is
// drawn as two triangles per rectangle instead, from a list of HALBERD's:
// F3DEX2 is loaded for it (the sky is drawn under S2DEX2), an orthographic
// projection maps the screen, and the layer's quads sit under one matrix,
// its offset kept continuous across the game's wraps (a repeating layer is
// moved back by whole periods), in an RT64 matrix group per layer: RT64
// interpolates that translation, so an in-between frame shows this frame's
// sky moved with the layer. The game draws the layers into its rect grown
// by a margin (in widescreen, to the widened sides too), shifted, since
// rectangle coordinates cannot be negative, and the RDP scissor keeps the
// sky's own rect: the margin is what moves into view between frames. The
// game's G_TP_NONE would halve the triangles' texture coordinates, so
// G_TP_PERSP is set for them (w is 1). RT64's state is pushed and popped
// around the list, and S2DEX2 and its object render mode are loaded back.
// A vertex's texture coordinate holds +-1024 texels: at 21:9 and wider a
// half-scale layer's row (1-1's clouds) ran past that and was left as the
// game drew it, moved by the margin, so the top of the sky broke up; such a
// row is now drawn as several quads, each moved back by whole periods of
// its tile's wrap (pieces_of, recentre).
namespace sky {

constexpr uint32_t kVp = ring::kBase, kProj = ring::kBase + 0x10;
constexpr uint32_t kF3dex2Text = 0x00039E90, kF3dex2Data = 0x00041FF0;  // gspF3DEX2_fifo
constexpr uint32_t kS2dex2Text = 0x0003C3B0, kS2dex2Data = 0x00042800;  // gspS2DEX2_fifo
constexpr float kMargin = 32.0f;     // pixels drawn past the sky's rect on each side
constexpr float kMaxReach = 356.0f;  // rectangle x stays below 1024
constexpr double kUnitX = 2048.0 / 160.0, kUnitY = 2048.0 / 120.0;  // vertex units per pixel
constexpr uint32_t kGroupId = 0x53480000;

struct Layer {
    float x = 0.0f, y = 0.0f;  // the game's offsets last frame
    double u = 0.0, v = 0.0;   // the same, continuous
    uint32_t epoch = 0;
    uint32_t seen = 0;
};
std::unordered_map<uint32_t, Layer> g_layers;  // by SPObj
uint32_t g_draws = 0;

// RT64 draws in-between frames (rt64_context.cpp keeps the original rate in
// cutscenes).
bool between_frames() {
    return halberd::settings().refresh_rate != halberd::RefreshMode::Original && !halberd::cutscene_playing();
}

inline uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}

// A fixed-point Mtx (s15.16, integer halves first) from a row-major matrix.
void put_mtx(uint8_t* rdram, uint32_t at, const double (&m)[4][4]) {
    for (int e = 0; e < 16; e += 2) {
        const int32_t a = static_cast<int32_t>(std::llround(m[e / 4][e % 4] * 65536.0));
        const int32_t b = static_cast<int32_t>(std::llround(m[e / 4][e % 4 + 1] * 65536.0));
        word(rdram, at + e * 2) = (static_cast<uint32_t>(a) & 0xFFFF0000u) | (static_cast<uint32_t>(b) >> 16);
        word(rdram, at + 32 + e * 2) = (static_cast<uint32_t>(a) << 16) | (static_cast<uint32_t>(b) & 0xFFFFu);
    }
}

// The 320x240 viewport, and a projection exact in s15.16: 2048 vertex units
// from the middle to each edge.
void put_constants(uint8_t* rdram) {
    word(rdram, kVp + 0) = (640u << 16) | 480u;  // vscale 160, 120 (quarter pixels)
    word(rdram, kVp + 4) = (511u << 16) | 0u;
    word(rdram, kVp + 8) = (640u << 16) | 480u;  // vtrans
    word(rdram, kVp + 12) = (511u << 16) | 0u;
    const double p[4][4] = {{1.0 / 2048.0, 0, 0, 0}, {0, -1.0 / 2048.0, 0, 0}, {0, 0, 1.0, 0}, {-1.0, 1.0, 0, 1.0}};
    put_mtx(rdram, kProj, p);
}

struct Info {
    uint32_t image = 0, image_end = 0;  // the layer's texture (physical)
    int16_t tx = 0, ty = 0;             // its continuous offset, in vertex units
    long ox = 0, oy = 0;                // the same as the game has it drawn, at a whole pixel
    uint32_t id = 0;
};

bool neutral(uint32_t op) {  // a command both microcodes read alike
    return op == 0x00 || (op >= 0xE0 && op != 0xE5);
}

// Vertex texture coordinates are s10.5: a rectangle whose s runs past
// +-1024 texels (a half-scale layer across a 21:9 or wider rect) is drawn as
// quads of at most kPieceS each, every one moved back by whole periods of
// its tile's wrap.
constexpr double kPieceS = 16384.0;
int pieces_of(uint32_t w0, uint32_t w1, uint32_t h1, uint32_t h2) {
    const double width = (((w0 >> 12) & 0xFFF) - ((w1 >> 12) & 0xFFF)) / 4.0;
    const double s0 = int16_t(h1 >> 16), span = width * int16_t(h2 >> 16) / 1024.0 * 32.0;
    if (std::max(std::fabs(s0), std::fabs(s0 + span)) < 32767.0) return 1;
    return std::clamp(static_cast<int>(std::ceil(std::fabs(span) / kPieceS)), 1, 8);
}

// A tile's wrap along s (shift 0) or t (shift 10) in s10.5 units, 0 when it
// clamps or has no mask: moving a coordinate by it samples the same texel.
double wrap_period(uint32_t tile, int at) {
    const uint32_t cm = (tile >> (8 + at)) & 3, mask = (tile >> (4 + at)) & 0xF, shift = (tile >> at) & 0xF;
    if (mask == 0 || (cm & 2) != 0) return 0.0;
    double p = double(1u << std::min(mask, 10u)) * ((cm & 1) ? 2.0 : 1.0) * 32.0;
    if (shift >= 1 && shift <= 10) p *= double(1u << shift);
    if (shift >= 11) p /= double(1u << (16 - shift));
    return p;
}

// [a, b] moved by whole periods to lie around 0.
void recentre(double& a, double& b, double period) {
    if (period > 0.0 && std::max(std::fabs(a), std::fabs(b)) >= 32767.0) {
        const double k = std::round((a + b) * 0.5 / period) * period;
        a -= k;
        b -= k;
    }
}

// The emitted [from, to): each run of texture rectangles between the
// S2DEX2-only commands becomes a call of a list drawing it as triangles.
void convert(uint8_t* rdram, uint32_t from, uint32_t to, const Info* info, int layers, float shift_x, float shift_y,
             const float (&clip)[4]) {
    auto rd = [&](uint32_t a) { return word(rdram, a); };
    struct Run {
        uint32_t start, end;
        int rects;
        uint32_t rendermode;
        int quads;
    };
    Run runs[16];
    int nruns = 0;
    uint32_t rendermode = 0xFFFFFFFF;  // the last G_OBJ_RENDERMODE (S2DEX2), none yet
    Run cur{0, 0, 0, 0, 0};
    auto close = [&]() {
        if (cur.start != 0 && cur.rects > 0 && nruns < 16) runs[nruns++] = cur;
        cur = {0, 0, 0, 0, 0};
    };
    for (uint32_t a = from; a < to; a += 8) {
        const uint32_t op = rd(a) >> 24;
        const bool rect = op == 0xE4 && a + 24 <= to && (rd(a + 8) >> 24) == 0xE1 && (rd(a + 16) >> 24) == 0xF1;
        if (op == 0x0B) rendermode = rd(a + 4);
        if (!neutral(op) || (op == 0xE4 && !rect)) {
            close();
            continue;
        }
        if (cur.start == 0) cur = {a, a, 0, rendermode, 0};
        if (rect) {
            cur.rects++;
            cur.quads += pieces_of(rd(a), rd(a + 4), rd(a + 12), rd(a + 20));
            cur.end = a + 24;
            a += 16;
        }
    }
    close();
    if (nruns == 0) return;

    // Room: each run's commands, its quads, the list's own commands and a
    // matrix.
    uint32_t need = 0;
    for (int r = 0; r < nruns; r++) need += (runs[r].end - runs[r].start) + runs[r].quads * 80 + 512;
    if (need > (ring::kEnd - ring::kLists) / 4) return;
    ring::g_cursor = ring::take(need);  // (as much of it as there is room for, used up below)
    put_constants(rdram);

    int next_layer = 0;
    for (int r = 0; r < nruns; r++) {
        const Run& run = runs[r];
        uint32_t image = 0;
        for (uint32_t a = run.start; a < run.end && image == 0; a += 8) {
            if ((rd(a) >> 24) == 0xFD) image = rd(a + 4) & 0x00FFFFFF;
        }
        int li = -1;
        for (int i = next_layer; i < layers; i++) {
            if (image >= info[i].image && image < info[i].image_end) {
                li = i;
                break;
            }
        }
        if (li < 0) continue;  // drawn as the game made it
        next_layer = li + 1;
        const Info& lay = info[li];

        uint32_t at = ring::g_cursor;
        auto put = [&](uint32_t w0, uint32_t w1) {
            word(rdram, at) = w0;
            word(rdram, at + 4) = w1;
            at += 8;
        };
        const uint32_t mtx = at;
        const double m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {double(lay.tx), double(lay.ty), 0, 1}};
        put_mtx(rdram, mtx, m);
        at += 64;
        const uint32_t list = at;
        const uint32_t verts = list + (run.end - run.start) + run.quads * 16 + 8 * 40;  // after the list
        uint32_t vtx = verts;
        auto q = [](float v) { return static_cast<uint32_t>(std::lround(v * 4.0f)) & 0xFFF; };
        put(0xE1000000, kF3dex2Data);
        put(0xDD0007FF, kF3dex2Text);
        put(0xE0525464, 0x10000064);  // gEXEnable
        put(0x64000017, 0);           // gEXPushScissor
        put(0x64000015, 0);           // gEXPushViewport
        put(0x6400001D, 0);           // gEXPushProjectionMatrix
        put(0x64000029, 0);           // gEXPushGeometryMode
        put(0x64000019, 0);           // gEXPushOtherMode
        put(0xED000000 | (q(clip[0]) << 12) | q(clip[1]), (q(clip[2]) << 12) | q(clip[3]));
        put(0xDC080008, kVp);         // gSPViewport
        put(0xDA380007, kProj);       // gSPMatrix projection, load
        put(0xD9000000, 0);           // no geometry mode
        put(0xE3000C00, 0x00080000);  // G_TP_PERSP
        put(0x6400000C, lay.id);      // gEXMatrixGroup: the translation interpolated, the rest as drawn
        put(0x00000009, 0);
        put(0xDA380002, mtx);         // gSPMatrix modelview, load, push
        bool fits = true;
        uint32_t tiles[8] = {};  // the run's G_SETTILEs so far
        for (uint32_t a = run.start; a < run.end; a += 8) {
            const uint32_t w0 = rd(a), w1 = rd(a + 4);
            if ((w0 >> 24) != 0xE4) {
                if ((w0 >> 24) == 0xF5) tiles[(w1 >> 24) & 7] = w1;
                put(w0, w1);
                continue;
            }
            const uint32_t h1 = rd(a + 12), h2 = rd(a + 20);
            a += 16;
            const uint32_t tile = tiles[(w1 >> 24) & 7];
            const double x0 = ((w1 >> 12) & 0xFFF) / 4.0 - shift_x, y0 = (w1 & 0xFFF) / 4.0 - shift_y;
            const double x1 = ((w0 >> 12) & 0xFFF) / 4.0 - shift_x, y1 = (w0 & 0xFFF) / 4.0 - shift_y;
            const double s0 = int16_t(h1 >> 16) / 32.0, t0 = int16_t(h1 & 0xFFFF) / 32.0;
            const double dsdx = int16_t(h2 >> 16) / 1024.0;
            const double t1 = t0 + (y1 - y0) * int16_t(h2 & 0xFFFF) / 1024.0;
            const double ys[2] = {std::round(y0 * kUnitY) - lay.oy, std::round(y1 * kUnitY) - lay.oy};
            double ts[2] = {t0 * 32.0, t1 * 32.0};
            recentre(ts[0], ts[1], wrap_period(tile, 10));
            const int n = pieces_of(w0, w1, h1, h2);
            put(0xD7000002 | (((w1 >> 24) & 7) << 8), 0xFFFFFFFF);  // gSPTexture on, the rectangle's tile
            for (int p = 0; p < n; p++) {
                const double xa = x0 + (x1 - x0) * p / n, xb = p + 1 == n ? x1 : x0 + (x1 - x0) * (p + 1) / n;
                const double xs[2] = {std::round(xa * kUnitX) - lay.ox, std::round(xb * kUnitX) - lay.ox};
                double ss[2] = {(s0 + (xa - x0) * dsdx) * 32.0, (s0 + (xb - x0) * dsdx) * 32.0};
                recentre(ss[0], ss[1], wrap_period(tile, 0));
                for (double v : {xs[0], xs[1], ys[0], ys[1], ss[0], ss[1], ts[0], ts[1]}) {
                    if (!(std::fabs(v) < 32767.0)) fits = false;
                }
                static const int kCorner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                const auto i16 = [](double v) { return static_cast<uint32_t>(static_cast<int32_t>(std::lround(v))) & 0xFFFFu; };
                for (const auto& c : kCorner) {
                    word(rdram, vtx + 0) = (i16(xs[c[0]]) << 16) | i16(ys[c[1]]);
                    word(rdram, vtx + 4) = 0;
                    word(rdram, vtx + 8) = (i16(ss[c[0]]) << 16) | i16(ts[c[1]]);
                    word(rdram, vtx + 12) = 0xFFFFFFFF;
                    vtx += 16;
                }
                put(0x01004008, vtx - 64);    // four vertices
                put(0x06000204, 0x00000406);  // two triangles
            }
        }
        put(0xD8380002, 64);          // gSPPopMatrix modelview
        put(0x6400000D, 1);           // gEXPopMatrixGroup
        put(0x6400001A, 0);           // gEXPopOtherMode
        put(0x6400002A, 0);           // gEXPopGeometryMode
        put(0x6400001E, 0);           // gEXPopProjectionMatrix
        put(0x64000016, 0);           // gEXPopViewport
        put(0x64000018, 0);           // gEXPopScissor
        put(0xE0525464, 0x20000000);  // gEXDisable
        put(0xE1000000, kS2dex2Data);
        put(0xDD0007FF, kS2dex2Text);
        if (run.rendermode != 0xFFFFFFFF) put(0x0B000000, run.rendermode);
        put(0xDF000000, 0);
        if (!fits || at > verts) continue;  // drawn as the game made it
        ring::g_cursor = (vtx + 7) & ~7u;
        // The game's run calls the list instead.
        word(rdram, run.start) = 0xDE000000;
        word(rdram, run.start + 4) = list;
        for (uint32_t a = run.start + 8; a < run.end; a += 8) {
            word(rdram, a) = 0;
            word(rdram, a + 4) = 0;
        }
    }
}

void draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    auto f32 = [&](uint32_t a) { return float_of(static_cast<int32_t>(word(rdram, a))); };
    auto set_f32 = [&](uint32_t a, float v) { word(rdram, a) = static_cast<uint32_t>(bits_of(v)); };
    auto u16 = [&](uint32_t a) { return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2)); };
    auto u8 = [&](uint32_t a) { return rdram[(a & 0x00FFFFFF) ^ 3]; };
    const uint32_t obj = word(rdram, gobj);
    const uint32_t rect = 0x8012BB98 + 0x18 * obj;  // D_8012BB98[objId]: x0 y0 x1 y1 at +8
    const float clip[4] = {f32(rect + 8), f32(rect + 0xC), f32(rect + 0x10), f32(rect + 0x14)};
    const float widen = halberd::widescreen_factor();
    const float reach_x = std::min(kMaxReach, std::ceil((clip[2] - clip[0]) * 0.5f * (widen - 1.0f) + kMargin));
    const float reach_y = kMargin;
    // Drawn into the rect grown by the reach on every side, moved right and
    // down by it: whole pixels, so the game rounds every edge as before.
    uint32_t saved_rect[4];
    for (int i = 0; i < 4; i++) saved_rect[i] = word(rdram, rect + 8 + 4 * i);
    set_f32(rect + 0x10, clip[2] + 2.0f * reach_x);
    set_f32(rect + 0x14, clip[3] + 2.0f * reach_y);
    struct Saved {
        uint32_t layer, x, y;
    };
    Saved saved[16];
    Info info[16];
    int n = 0;
    const uint32_t draw_no = ++g_draws;
    for (uint32_t layer = word(rdram, gobj + 0x4C); layer != 0 && n < 16; layer = word(rdram, layer + 8)) {
        const uint32_t slot = word(rdram, layer + 0x3C);
        const uint16_t out = slot != 0 ? u16(slot + 0xE) : 0;
        const float x = f32(layer + 0x20), y = f32(layer + 0x24), scale_x = f32(layer + 0x28), scale_y = f32(layer + 0x2C);
        const float width = u16(layer + 0x1C), height = u16(layer + 0x1E);
        // The offset, continuous: the game moves a repeating layer back by
        // two widths (func_80100EE4: an even count, the image may be
        // mirrored) or one height less a row.
        const double wrap_x = (out & 4) ? 2.0 * width * scale_x : 0.0, wrap_y = (out & 8) ? (height - 1.0) * scale_y : 0.0;
        Layer& st = g_layers[layer];
        bool fresh = st.seen == 0 || draw_no - st.seen > 16;
        if (!fresh) {
            double dx = x - st.x, dy = y - st.y;
            if (wrap_x > 1.0) dx -= std::round(dx / wrap_x) * wrap_x;
            if (wrap_y > 1.0) dy -= std::round(dy / wrap_y) * wrap_y;
            fresh = std::fabs(dx) > 64.0 || std::fabs(dy) > 64.0;  // a cut
            st.u += dx;
            st.v += dy;
        }
        if (fresh || std::fabs(st.u) > 1024.0 || std::fabs(st.v) > 1024.0) {
            st.u = x;  // a new group: RT64 does not interpolate this frame
            st.v = y;
            st.epoch++;
        }
        st.x = x;
        st.y = y;
        st.seen = draw_no;
        Info& in = info[n];
        const uint32_t block = layer + 0x40;  // uObjBg: imageW, imageH (10.2), imagePtr, imageSiz
        const uint32_t bits = 4u << (u8(block + 0x17) & 3);
        in.image = word(rdram, block + 0x10) & 0x00FFFFFF;
        in.image_end = in.image + (u16(block + 2) >> 2) * (u16(block + 0xA) >> 2) * bits / 8;
        in.tx = static_cast<int16_t>(std::lround(st.u * kUnitX));
        in.ty = static_cast<int16_t>(std::lround(st.v * kUnitY));
        in.id = kGroupId | ((obj & 0xF) << 12) | (static_cast<uint32_t>(n & 0x3F) << 6) | (st.epoch & 0x3F);
        // Moved with the rect; a repeating layer starts left of / above it.
        // At a whole pixel, so the game rounds its rectangles alike in every
        // frame; the fraction goes into the matrix (convert). Drawn where it
        // is, the sky shook by up to a pixel as the camera moved slowly.
        const float whole_x = std::round(x), whole_y = std::round(y);
        in.ox = std::lround((st.u - x + whole_x) * kUnitX);
        in.oy = std::lround((st.v - y + whole_y) * kUnitY);
        float nx = whole_x + reach_x, ny = whole_y + reach_y;
        if (wrap_x > 1.0) {
            while (nx > clip[0]) nx -= static_cast<float>(wrap_x);
        }
        const float step_y = height * scale_y - 1.0f;  // func_80100790's step between repeats
        if ((out & 8) && step_y > 1.0f) {
            while (ny > clip[1]) ny -= step_y;
        }
        saved[n++] = {layer, word(rdram, layer + 0x20), word(rdram, layer + 0x24)};
        set_f32(layer + 0x20, nx);
        set_f32(layer + 0x24, ny);
    }
    const uint32_t from = word(rdram, 0x8004A3D0) & 0x00FFFFFF;  // gDisplayListHeads[0]
    original(rdram, ctx);
    const uint32_t to = word(rdram, 0x8004A3D0) & 0x00FFFFFF;
    for (int i = 0; i < n; i++) {
        word(rdram, saved[i].layer + 0x20) = saved[i].x;
        word(rdram, saved[i].layer + 0x24) = saved[i].y;
    }
    for (int i = 0; i < 4; i++) word(rdram, rect + 8 + 4 * i) = saved_rect[i];
    if (to > from && to - from < 0x8000) convert(rdram, from, to, info, n, reach_x, reach_y, clip);
}

} // namespace sky

void around_sky_layers(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const float widen = halberd::widescreen_factor();
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    if (gobj != 0 && sky::between_frames()) {
        sky::draw(rdram, ctx, original, gobj);  // (above)
        return;
    }
    if (!(widen > 1.001f) || gobj == 0) {
        original(rdram, ctx);
        return;
    }
    auto w32 = [&](uint32_t a) -> uint32_t& { return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)); };
    auto f32 = [&](uint32_t a) { return float_of(static_cast<int32_t>(w32(a))); };
    auto u16 = [&](uint32_t a) { return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2)); };
    const uint32_t rect = 0x8012BB98 + 0x18 * w32(gobj);  // D_8012BB98[objId]: x0 y0 x1 y1 at +8
    const float left = f32(rect + 8), right = f32(rect + 0x10), middle = (left + right) * 0.5f;
    struct Saved {
        uint32_t layer, x, scale;
    };
    Saved saved[16];
    int n = 0;
    for (uint32_t layer = w32(gobj + 0x4C); layer != 0 && n < 16; layer = w32(layer + 8)) {
        const uint32_t slot = w32(layer + 0x3C);
        const bool to_edge = slot != 0 && (u16(slot + 0xE) & 4) != 0;
        const float x = f32(layer + 0x20), scale = f32(layer + 0x28), width = static_cast<float>(u16(layer + 0x1C));
        float nx = middle + (x - middle) / widen;
        const float nscale = scale / widen;
        if (to_edge) {
            const float period = width * nscale;
            if (!(period > 1.0f)) continue;
            while (nx > left) nx -= period;
        } else if (!(nx <= left && nx + width * nscale >= right)) {
            continue;  // not across the screen: RT64 does not stretch it
        }
        saved[n++] = {layer, w32(layer + 0x20), w32(layer + 0x28)};
        w32(layer + 0x20) = static_cast<uint32_t>(bits_of(nx));
        w32(layer + 0x28) = static_cast<uint32_t>(bits_of(nscale));
    }
    original(rdram, ctx);
    for (int i = 0; i < n; i++) {
        w32(saved[i].layer + 0x20) = saved[i].x;
        w32(saved[i].layer + 0x28) = saved[i].scale;
    }
}

// Widescreen 2D effects. func_8009E8F4 (ovl1) draws the particles (stars,
// sparkles, dust, the inhale's gusts) as raw RDP texture rectangles: each
// one's position goes through the current camera's projection (its 4:3
// aspect) and is dropped when it falls outside -1..1, then placed with the
// camera's viewport, and rectangle coordinates below 0 are cut off. RT64
// keeps such a rectangle where it belongs beside the widened 3D, but its
// scissor at the 4:3 bounds, so effects vanished at the old edge. While it
// runs, a camera drawing the whole 320 width has its projection widened by
// the widescreen factor (aspect, or an orthographic camera's left/right)
// and its viewport's x scale by the same, so -1..1 covers the picture
// shown and every position comes out as before, and its viewport moved
// right by `shift` pixels so nothing on screen is below 0. Afterwards each
// rectangle becomes RT64's extended one (signed coordinates), moved back,
// and the effects' scissor is stretched to the picture (gEXSetScissorAspect)
// for their draws. The camera is put back; nothing the game keeps changes.
// (With remove_black_border the rectangles get border_zoom.cpp's zoom here,
// which does not read extended ones.)
namespace particles {

constexpr uint32_t kCamera = 0x8004A7C8;  // omCurrentCamera: its GObj, the Camera at +0x3C
constexpr uint32_t kExHook = 0xE0525464, kExEnable = 0x10000064, kExDisable = 0x20000000;
constexpr uint32_t kExTexRect = 0x64000002;         // G_EX_TEXRECT_V1
constexpr uint32_t kExScissorAspect = 0x64000034;   // G_EX_SETSCISSORASPECT_V1
constexpr uint32_t kOriginNone = 0x800;

uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}
int16_t& half(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<int16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}

// A list of ours: `first` (a command of the game's, replaced by the call),
// then two more; from the sky's ring.
uint32_t list3(uint8_t* rdram, const uint32_t (&cmds)[6]) {
    const uint32_t at = ring::take(32);
    for (int i = 0; i < 6; i++) word(rdram, at + 4 * i) = cmds[i];
    word(rdram, at + 24) = 0xDF000000;
    word(rdram, at + 28) = 0;
    return at;
}

void around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const float widen = halberd::widescreen_factor();
    const uint32_t head = static_cast<uint32_t>(ctx->r6);  // Gfx**
    const uint32_t cam_obj = word(rdram, kCamera);
    const uint32_t cam = cam_obj != 0 ? word(rdram, cam_obj + 0x3C) : 0;
    if (!(widen > 1.001f) || head == 0 || cam == 0) {
        original(rdram, ctx);
        return;
    }
    // A camera across the screen (its viewport x centred, 150 or 160 pixels
    // each way), with a projection: one of the kinds func_8009E8F4's switch reads as
    // the projection (3/4/other: perspective, 5: orthographic).
    const uint32_t count = word(rdram, cam + 0x60);
    int proj = 0;  // 1 perspective, 2 orthographic
    for (uint32_t i = 0; i < count && i < 2; i++) {
        const uint32_t m = word(rdram, cam + 0x64 + 4 * i);
        const uint8_t kind = m != 0 ? rdram[((m + 4) & 0x00FFFFFF) ^ 3] : 0;
        if (kind == 5) proj = 2;
        else if (kind < 6 || kind > 17) proj = 1;
    }
    const int shift = static_cast<int>(std::ceil(160.0f * (widen - 1.0f))) + 16;  // pixels
    const int16_t vscale = half(rdram, cam + 8);
    if (proj == 0 || vscale < 600 || vscale > 640 || half(rdram, cam + 0x10) != 640 ||
        160 + 160 * widen + shift > 1000.0f) {
        original(rdram, ctx);
        return;
    }
    const uint32_t saved[3] = {word(rdram, cam + 0x1C), word(rdram, cam + 0x20), word(rdram, cam + 0x24)};
    auto f32 = [&](uint32_t a) { return float_of(static_cast<int32_t>(word(rdram, a))); };
    auto set_f32 = [&](uint32_t a, float v) { word(rdram, a) = static_cast<uint32_t>(bits_of(v)); };
    if (proj == 1) {
        set_f32(cam + 0x24, f32(cam + 0x24) * widen);  // persp.aspect
    } else {
        const float l = f32(cam + 0x1C), r = f32(cam + 0x20), mid = (l + r) * 0.5f;  // ortho.left, right
        set_f32(cam + 0x1C, mid + (l - mid) * widen);
        set_f32(cam + 0x20, mid + (r - mid) * widen);
    }
    half(rdram, cam + 8) = static_cast<int16_t>(std::lround(vscale * widen));
    half(rdram, cam + 0x10) = static_cast<int16_t>(640 + 4 * shift);
    const uint32_t from = word(rdram, head) & 0x00FFFFFF;
    original(rdram, ctx);
    const uint32_t to = word(rdram, head) & 0x00FFFFFF;
    word(rdram, cam + 0x1C) = saved[0];
    word(rdram, cam + 0x20) = saved[1];
    word(rdram, cam + 0x24) = saved[2];
    half(rdram, cam + 8) = vscale;
    half(rdram, cam + 0x10) = 640;
    if (!(to > from + 16 && to - from < 0x40000)) return;

    // border_zoom.cpp's zoom, for remove_black_border.
    const bool zoom = halberd::settings().remove_black_border;
    constexpr double kZoom = 16.0 / 15.0, kToY = 0.5 * halberd::kBorderCropRows * 4.0;
    auto i16 = [](double v) { return static_cast<uint32_t>(static_cast<uint16_t>(std::clamp<long>(std::lround(v), -32768L, 32767L))); };
    for (uint32_t a = from; a + 24 <= to; a += 8) {
        const uint32_t w0 = word(rdram, a), w1 = word(rdram, a + 4);
        if ((w0 >> 24) != 0xE4 || (word(rdram, a + 8) >> 24) != 0xE1 || (word(rdram, a + 16) >> 24) != 0xF1) continue;
        const uint32_t h1 = word(rdram, a + 12), h2 = word(rdram, a + 20);
        int ulx = (w1 >> 12) & 0xFFF, lrx = (w0 >> 12) & 0xFFF;
        if (lrx < ulx) lrx += 0x1000;  // past 1024 pixels: the game's 12 bits wrapped
        double x0 = ulx - 4.0 * shift, x1 = lrx - 4.0 * shift, y0 = w1 & 0xFFF, y1 = w0 & 0xFFF;
        double s = int16_t(h1 >> 16), t = int16_t(h1 & 0xFFFF), dsdx = int16_t(h2 >> 16), dtdy = int16_t(h2 & 0xFFFF);
        if (zoom) {
            x0 = 640.0 + (x0 - 640.0) * kZoom;
            x1 = 640.0 + (x1 - 640.0) * kZoom;
            y0 = kToY + (y0 - 480.0) * kZoom;
            y1 = std::min(kToY + (y1 - 480.0) * kZoom, 230.0 * 4.0);  // the framebuffer's last row
            dsdx /= kZoom;
            dtdy /= kZoom;
            if (y0 < 0.0) {
                t += (-y0 / 4.0) * dtdy / 32.0;
                y0 = 0.0;
            }
            if (y1 <= y0) {
                for (int i = 0; i < 6; i++) word(rdram, a + 4 * i) = 0;  // nothing left on screen
                a += 16;
                continue;
            }
        }
        word(rdram, a + 0) = kExTexRect;
        word(rdram, a + 4) = ((w1 >> 24) & 7) | (kOriginNone << 3) | (kOriginNone << 15);
        word(rdram, a + 8) = (i16(x0) << 16) | i16(y0);
        word(rdram, a + 12) = (i16(x1) << 16) | i16(y1);
        word(rdram, a + 16) = (i16(s) << 16) | i16(t);
        word(rdram, a + 20) = (i16(dsdx) << 16) | i16(dtdy);
        a += 16;
    }
    // The first and last commands (a pipe sync, a render mode) become calls
    // that also turn the extended commands and the stretched scissor on/off.
    const uint32_t first[6] = {word(rdram, from), word(rdram, from + 4), kExHook, kExEnable, kExScissorAspect, 1};
    const uint32_t last[6] = {word(rdram, to - 8), word(rdram, to - 4), kExScissorAspect, 0, kExHook, kExDisable};
    const uint32_t on = list3(rdram, first), off = list3(rdram, last);
    word(rdram, from) = 0xDE000000;
    word(rdram, from + 4) = on;
    word(rdram, to - 8) = 0xDE000000;
    word(rdram, to - 4) = off;
}

} // namespace particles

void around_particles(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    // (They are no part of the object before them.)
    if (halberd::settings().refresh_rate != halberd::RefreshMode::Original && ctx->r6 != 0) {
        parts::put_group(rdram, parts::kPlain, parts::kAutoId, false);
        parts::call(rdram, static_cast<uint32_t>(ctx->r6), parts::kPlain);
    }
    particles::around_draw(rdram, ctx, original);
}

constexpr uint32_t kHookBase = 0x80F00000;  // nothing of the game is there
struct HookFuncDef {
    const char* name;
    HookFunc* hook;
};
// Index n is at kHookBase + 8 * n: kirby64.toml's `jal`s depend on the order.
constexpr HookFuncDef kHookFuncs[] = {
    {"halberd_hook_ai_len_retrace", hook_ai_len_retrace},    // 0x80F00000, jal = 0x0C3C0000
    {"halberd_hook_ai_len_restart", hook_ai_len_restart},    // 0x80F00008, jal = 0x0C3C0002
    {"halberd_hook_yield_80020EB4", hook_yield_80020EB4},    // 0x80F00010, jal = 0x0C3C0004
    {"halberd_hook_yield_80020BB8", hook_yield_80020BB8},    // 0x80F00018, jal = 0x0C3C0006
    {"halberd_hook_yield_osGetTime", hook_yield_osGetTime},  // 0x80F00020, jal = 0x0C3C0008
    {"halberd_hook_state_800A2C80", hook_state_800A2C80},    // 0x80F00028, jal = 0x0C3C000A
    {"halberd_hook_logic_perspective", hook_logic_perspective},  // 0x80F00030, jal = 0x0C3C000C
};

// ------------------------------------------------------------ threads

// The C library's setjmp/longjmp: they save and restore every register the
// platform's calling convention preserves (on Windows that includes rsi,
// rdi and xmm6-xmm15; clang's __builtin_setjmp restores only the frame,
// stack and instruction pointers, which broke Windows). Windows' longjmp
// also unwinds the stack when the buffer names a frame, which cannot get
// through recompiled code; with that field cleared (jump_point_ready) it
// only restores the registers.
struct JumpPoint {
    jmp_buf buf;
};
#define HALBERD_LONGJMP(jp) longjmp((jp).buf, 1)
inline void jump_point_ready(JumpPoint& jp) {
#if defined(_WIN32) && defined(_M_X64)
    reinterpret_cast<_JUMP_BUFFER*>(jp.buf)->Frame = 0;
#else
    (void)jp;
#endif
}

thread_local JumpPoint* t_thread_base = nullptr;

// How deep each game thread's host stack gets (from its start in
// halberd_thread_entry), logged when it passes each 128 KiB: recompiled code
// that keeps calling deeper (a loop built from tail calls) shows up here
// long before it overflows (Windows gives threads 1 MiB, macOS 512 KiB).
thread_local uintptr_t t_stack_top = 0;
thread_local uintptr_t t_stack_logged = 0;
thread_local uint32_t t_thread_entry = 0;

void check_stack_depth() {
    if (t_stack_top == 0) {
        return;
    }
    char here;
    const uintptr_t sp = reinterpret_cast<uintptr_t>(&here);
    const uintptr_t depth = t_stack_top > sp ? t_stack_top - sp : 0;
    if (depth >= t_stack_logged + 128 * 1024) {
        t_stack_logged = depth & ~static_cast<uintptr_t>(128 * 1024 - 1);
        fprintf(stdout, "[halberd] warning: game thread 0x%08X uses %zu KiB of stack\n", t_thread_entry,
                static_cast<size_t>(depth / 1024));
        fflush(stdout);
    }
}

constexpr uint32_t kThreadEntryVram = 0x80F00800;  // halberd_thread_entry in librecomp's function map
std::mutex g_thread_entries_mutex;
std::unordered_map<uint32_t, uint32_t> g_thread_entries;  // OSThread address -> the game's entry function

[[noreturn]] void throw_terminated() {
    throw ultramodern::thread_terminated{};
}

// C++ linkage on purpose, as halberd_run_hook: clang-cl's /EHsc assumes
// extern "C" functions never throw, and thread_terminated passes through.
void halberd_thread_entry(uint8_t* rdram, recomp_context* ctx) {
    uint32_t entry = 0;
    {
        std::lock_guard lock{g_thread_entries_mutex};
        auto it = g_thread_entries.find(static_cast<uint32_t>(ultramodern::this_thread()));
        if (it != g_thread_entries.end()) {
            entry = it->second;
        }
    }
    if (entry == 0) {
        fatal("a game thread started with no entry function");
    }
    halberd::install_thread_crash_handlers();
    {
        char here;
        t_stack_top = reinterpret_cast<uintptr_t>(&here);
        t_stack_logged = 0;
        t_thread_entry = entry;
    }
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 12) {
        fprintf(stdout, "[halberd] boot: game thread starts at 0x%08X\n", entry);
        fflush(stdout);
    }
    recomp_func_t* func = get_function(static_cast<int32_t>(entry));
    JumpPoint base;
    JumpPoint* const outer = t_thread_base;
    t_thread_base = &base;
    if (setjmp(base.buf) == 0) {
        jump_point_ready(base);
        func(rdram, ctx);
        t_thread_base = outer;
        return;
    }
    // Back here from halberd_run_hook(): the thread was terminated.
    t_thread_base = outer;
    throw_terminated();
}

void hook_osCreateThread(uint8_t* rdram, recomp_context* ctx) {
    // librecomp builds its function map when the game starts; the first
    // thread is created at boot, before any other game thread runs.
    static std::once_flag registered;
    std::call_once(registered, [] {
        recomp::overlays::add_loaded_function(static_cast<int32_t>(kThreadEntryVram), halberd_thread_entry);
    });
    // osCreateThread(OSThread* t, OSId id, void (*entry)(void*), void* arg, void* sp, OSPri pri)
    {
        std::lock_guard lock{g_thread_entries_mutex};
        g_thread_entries[static_cast<uint32_t>(ctx->r4)] = static_cast<uint32_t>(ctx->r6);
    }
    ctx->r6 = static_cast<gpr>(static_cast<int32_t>(kThreadEntryVram));
    osCreateThread_recomp(rdram, ctx);
}

// ------------------------------------------------------------ hook table

std::vector<HookFunc*> g_hooks;               // slot -> what the slot runs
std::vector<recomp_func_t*> g_wrap_original;  // slot -> the wrapped function's body (filled after the build)
std::vector<int (*)(uint8_t*)> g_wrap_hook;   // slot -> the wrap's host function
std::vector<AroundFunc*> g_wrap_around;       // slot -> the wrap's "around" host function
std::vector<std::string> g_hook_func;         // slot -> the game function it hooks
// slot -> a libultra function the runtime does not have. A flag, not a
// comparison with a marker function: Windows' linker folds identical
// functions (an empty marker and an empty runtime function become one).
std::vector<bool> g_hook_missing;

void run_hook(uint8_t* rdram, recomp_context* ctx, size_t slot);

// Several wraps of one function: each is given the next as the function to
// run, the last the game's own.
struct Link {
    AroundFunc* around;
    size_t slot;            // of the function
    recomp_func_t* next;    // nullptr: its own body
};
std::vector<Link> g_links;
std::vector<recomp_func_t*> g_wrap_next;  // slot -> what its wrap runs, nullptr the function's body
constexpr size_t kMostLinks = 64;
template <size_t N>
void run_link(uint8_t* rdram, recomp_context* ctx) {
    const Link& l = g_links[N];
    l.around(rdram, ctx, l.next != nullptr ? l.next : g_wrap_original[l.slot]);
}
constexpr auto kLinkFuncs = []<size_t... N>(std::index_sequence<N...>) {
    return std::array<recomp_func_t*, sizeof...(N)>{run_link<N>...};
}(std::make_index_sequence<kMostLinks>{});

void mods_thread_ended(uint8_t* rdram) {
    for (const halberd::NativeMod& m : halberd::native_mods()) {
        if (m.thread_ended != nullptr) m.thread_ended(rdram);
    }
}

void halberd_run_hook(uint8_t* rdram, recomp_context* ctx, size_t slot) {
    bool terminated = false;
    try {
        run_hook(rdram, ctx, slot);
    } catch (const ultramodern::thread_terminated&) {
        terminated = true;
    }
    if (terminated) {
        mods_thread_ended(rdram);
        if (t_thread_base != nullptr) {
            HALBERD_LONGJMP(*t_thread_base);
        }
        throw_terminated();
    }
}

// pause_self (the game's `j .` idle loops) is called by recompiled code
// directly, and a thread waiting in it can be ended too: catch that here as
// well. Called through a pointer: clang-cl's /EHsc assumes a direct call to
// an extern "C" function cannot throw.
void (*volatile g_runtime_pause_self)(uint8_t*) = pause_self;

void halberd_pause_self(uint8_t* rdram) {
    bool terminated = false;
    try {
        g_runtime_pause_self(rdram);
    } catch (const ultramodern::thread_terminated&) {
        terminated = true;
    }
    if (terminated) {
        mods_thread_ended(rdram);
        if (t_thread_base != nullptr) {
            HALBERD_LONGJMP(*t_thread_base);
        }
        throw_terminated();
    }
}

// Test aid, HALBERD_CHECK_LISTS=1: before and after each hook that runs in
// a scene's update (omGUpdateObj, omGDispatchProc and what they call), the
// game's lists of particles and their generators are walked; the first bad
// pointer is printed with the hook it appeared in.
bool lists_ok(const uint8_t* rdram, std::string& why) {
    struct List {
        const char* name;
        uint32_t head;
    };
    static constexpr List kLists[] = {{"generators", 0x800D6A0C}, {"free generators", 0x800D6A08},
                                      {"free particles", 0x800D69C0}, {"free places", 0x800D6AEC}};
    auto word = [&](uint32_t a) { return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC)); };
    for (const List& l : kLists) {
        uint32_t from = l.head;
        for (int n = 0; n < 2000; n++) {
            const uint32_t p = word(from);
            if (p == 0) break;
            if ((p & 3) != 0 || p < 0x80000000 || p >= 0x80400000 || n == 1999) {
                char text[160];
                snprintf(text, sizeof(text), "%s: 0x%08X at 0x%08X (entry %d)", l.name, p, from, n);
                why = text;
                return false;
            }
            from = p;
        }
    }
    return true;
}
struct ListCheck {
    ListCheck(uint8_t* rdram, size_t slot) : rdram_(rdram), slot_(slot) {
        static const bool on = std::getenv("HALBERD_CHECK_LISTS") != nullptr;
        if (!on) return;
        const std::string& f = g_hook_func[slot];
        top_ = depth == 0 && (f == "omGUpdateObj" || f == "omGDispatchProc");
        if (depth == 0 && !top_) return;
        in_ = true;
        depth++;
        check("before");
    }
    ~ListCheck() {
        if (!in_) return;
        check("after");
        depth--;
    }
    void check(const char* when) {
        static bool told = false;
        std::string why;
        if (told || lists_ok(rdram_, why)) return;
        told = true;
        fprintf(stdout, "[halberd] lists: bad %s %s (depth %d): %s\n", when, g_hook_func[slot_].c_str(), depth, why.c_str());
        fflush(stdout);
    }
    static thread_local int depth;
    uint8_t* rdram_;
    size_t slot_;
    bool in_ = false, top_ = false;
};
thread_local int ListCheck::depth = 0;

void run_hook(uint8_t* rdram, recomp_context* ctx, size_t slot) {
    check_stack_depth();
    const ListCheck lists{rdram, slot};
    if (g_hook_missing[slot]) {
        fatal("the game called " + g_hook_func[slot] + ", a libultra function the runtime does not provide");
    }
    if (g_wrap_around[slot] != nullptr) {
        g_wrap_around[slot](rdram, ctx, g_wrap_next[slot] != nullptr ? g_wrap_next[slot] : g_wrap_original[slot]);
        return;
    }
    if (g_wrap_hook[slot] != nullptr) {
        if (!g_wrap_hook[slot](rdram)) {
            g_wrap_original[slot](rdram, ctx);
        }
        return;
    }
    g_hooks[slot](rdram, ctx);
    if (g_wrap_original[slot] != nullptr) {  // (an entry hook's function)
        g_wrap_original[slot](rdram, ctx);
    }
}

void missing_libultra(uint8_t*, recomp_context*) {}  // never runs: g_hook_missing

// ------------------------------------------------------------ state

struct Built {
    bool ok = false;
    std::string why;
    std::unique_ptr<N64Recomp::LiveGeneratorOutput> code;
    std::vector<std::vector<FuncEntry>> funcs;  // per section in `sections`
    std::vector<SectionTableEntry> sections;
    size_t total_sections = 0;
    int overlays_by_index[1] = {-1};
    recomp_func_t* entrypoint = nullptr;
    int32_t entrypoint_address = 0;
    size_t num_functions = 0;
    size_t code_size = 0;
    double ms = 0;
    // For mods (game_code_offer_to_mods): the hooked functions' entries in
    // `funcs` (the stub the game calls) with the slot that has the body, and
    // the instruction words HALBERD compiled in (ROM offset, word as stored).
    struct Hooked {
        FuncEntry* entry;
        size_t slot;
        uint32_t body_size;
        recomp::mods::PatchData stub_start{};  // before mods load
    };
    std::vector<Hooked> hooked;
    std::vector<std::pair<uint32_t, uint32_t>> changed_words;
    bool cheats_compiled = false;  // a cheat's writes are in the code
};
Built g_built;
recomp_func_t* g_hook_code[16] = {};  // kHookFuncs, compiled

// For crash reports: function start addresses (sorted) and their names.
std::vector<std::pair<uintptr_t, std::string>> g_func_names;
uintptr_t g_code_begin = 0;
uintptr_t g_code_end = 0;

bool write_if_different(const std::filesystem::path& path, const unsigned char* data, size_t size, std::string& why) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    {
        std::ifstream in{path, std::ios::binary};
        if (in) {
            std::string old((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (old.size() == size && std::memcmp(old.data(), data, size) == 0) {
                return true;
            }
        }
    }
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!out.good()) {
        why = "cannot write " + path.string();
        return false;
    }
    return true;
}

void write_perf_map(const N64Recomp::Context& context, const N64Recomp::LiveGeneratorOutput& code) {
#if defined(__linux__)
    std::vector<std::pair<uintptr_t, size_t>> order;
    for (size_t i = 0; i < code.functions.size(); i++) {
        if (code.functions[i] != nullptr) order.emplace_back(reinterpret_cast<uintptr_t>(code.functions[i]), i);
    }
    std::sort(order.begin(), order.end());
    const uintptr_t code_end = reinterpret_cast<uintptr_t>(code.code) + code.code_size;
    char path[64];
    snprintf(path, sizeof(path), "/tmp/perf-%d.map", static_cast<int>(getpid()));
    FILE* f = fopen(path, "w");
    if (f == nullptr) return;
    for (size_t k = 0; k < order.size(); k++) {
        const uintptr_t start = order[k].first;
        const uintptr_t end = k + 1 < order.size() ? order[k + 1].first : code_end;
        fprintf(f, "%zx %zx %s\n", static_cast<size_t>(start), static_cast<size_t>(end - start),
                context.functions[order[k].second].name.c_str());
    }
    fclose(f);
    fprintf(stdout, "[halberd] wrote %s\n", path);
#else
    (void)context;
    (void)code;
#endif
}

// N64Recomp's `stubbed` makes the live recompiler emit a function with no
// return (its C output simply ends the C function), so stubs here are
// functions whose whole body is `jr $ra; nop` instead.
void make_stub(N64Recomp::Function& f) {
    f.words = {byteswap(0x03E00008u), 0u};
    f.stubbed = false;
}

// ------------------------------------------------------------ unwind tables (Windows)
//
// Windows walks the stack to find exception handlers, and needs unwind data
// for every function on it; without any for the recompiled code, a fault
// on a game thread could never reach a handler and the program died
// silently. sljit gives every recompiled function the same prologue (the
// live recompiler always enters with the same registers and no locals), so
// one UNWIND_INFO, built by reading that prologue's instructions, describes
// all of them. It is registered only if every function starts with exactly
// those bytes and the decoder understood each instruction.

struct Prologue {
    size_t size = 0;                 // bytes up to and including the stack allocation
    std::vector<uint8_t> push_regs;  // in order
    std::vector<uint8_t> push_ends;  // offset after each push
    uint32_t alloc = 0;              // sub rsp, alloc
    uint8_t alloc_end = 0;
};

// x86-64: endbr64, push r64, mov r64, r64, then (Windows: shadow space)
// sub rsp, imm. The prologue ends at the first other instruction (the live
// recompiler's own code); something unexpected before any push is refused.
bool decode_prologue(const uint8_t* p, size_t limit, Prologue& out, std::string& why) {
    size_t off = 0;
    while (off + 4 <= limit) {
        if (p[off] == 0xF3 && p[off + 1] == 0x0F && p[off + 2] == 0x1E && p[off + 3] == 0xFA) {
            off += 4;  // endbr64
            continue;
        }
        uint8_t rex = 0;
        size_t at = off;
        if ((p[at] & 0xF0) == 0x40) {
            rex = p[at++];
        }
        const uint8_t op = p[at];
        if (op >= 0x50 && op <= 0x57 && (rex == 0 || rex == 0x41)) {
            out.push_regs.push_back(static_cast<uint8_t>((op - 0x50) + (rex == 0x41 ? 8 : 0)));
            off = at + 1;
            out.push_ends.push_back(static_cast<uint8_t>(off));
            continue;
        }
        if ((rex & 0xF8) == 0x48 && (op == 0x89 || op == 0x8B) && (p[at + 1] & 0xC0) == 0xC0) {
            // mov r64, r64; its destination must not be rsp.
            const uint8_t modrm = p[at + 1];
            const uint8_t dest = op == 0x89 ? ((modrm & 7) | ((rex & 1) << 3)) : (((modrm >> 3) & 7) | ((rex & 4) << 1));
            if (dest == 4) {
                why = "a mov to rsp in the prologue";
                return false;
            }
            off = at + 2;
            continue;
        }
        if (rex == 0x48 && op == 0x83 && p[at + 1] == 0xEC) {
            out.alloc = p[at + 2];
            off = at + 3;
            out.alloc_end = static_cast<uint8_t>(off);
            out.size = off;
            return true;
        }
        if (rex == 0x48 && op == 0x81 && p[at + 1] == 0xEC) {
            out.alloc = static_cast<uint32_t>(p[at + 2]) | (static_cast<uint32_t>(p[at + 3]) << 8) |
                        (static_cast<uint32_t>(p[at + 4]) << 16) | (static_cast<uint32_t>(p[at + 5]) << 24);
            off = at + 6;
            out.alloc_end = static_cast<uint8_t>(off);
            out.size = off;
            return true;
        }
        break;  // the function's own code
    }
    if (out.push_regs.empty()) {
        char text[96];
        snprintf(text, sizeof(text), "an unexpected instruction at prologue offset %zu", off);
        why = text;
        return false;
    }
    out.size = out.push_ends.back();  // no stack allocation: ends with the last push
    return true;
}

// Decodes the shared prologue and checks every function has it.
bool shared_prologue(const N64Recomp::LiveGeneratorOutput& code, Prologue& prologue, std::vector<uintptr_t>& starts,
                     std::string& why) {
    starts.clear();
    for (recomp_func_t* f : code.functions) {
        if (f != nullptr) starts.push_back(reinterpret_cast<uintptr_t>(f));
    }
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    if (starts.empty()) {
        why = "no functions";
        return false;
    }
    const uintptr_t code_end = reinterpret_cast<uintptr_t>(code.code) + code.code_size;
    const auto* first = reinterpret_cast<const uint8_t*>(starts[0]);
    if (!decode_prologue(first, std::min<size_t>(64, code_end - starts[0]), prologue, why)) {
        return false;
    }
    for (uintptr_t s : starts) {
        if (code_end - s < prologue.size || std::memcmp(reinterpret_cast<const void*>(s), first, prologue.size) != 0) {
            why = "the functions do not all start with the same prologue";
            return false;
        }
    }
    return true;
}

#if defined(_WIN32) && defined(_M_X64)
bool register_unwind_tables(const N64Recomp::LiveGeneratorOutput& code, std::string& why) {
    Prologue pro;
    std::vector<uintptr_t> starts;
    if (!shared_prologue(code, pro, starts, why)) {
        return false;
    }
    // UNWIND_INFO: version 1, no handler; codes for the last operation first.
    std::vector<uint16_t> codes;
    if (pro.alloc != 0) {
        if (pro.alloc <= 128 && pro.alloc % 8 == 0) {
            codes.push_back(static_cast<uint16_t>(pro.alloc_end | ((2 | (((pro.alloc - 8) / 8) << 4)) << 8)));
        } else if (pro.alloc % 8 == 0 && pro.alloc / 8 <= 0xFFFF) {
            codes.push_back(static_cast<uint16_t>(pro.alloc_end | (1 << 8)));  // UWOP_ALLOC_LARGE, size/8 follows
            codes.push_back(static_cast<uint16_t>(pro.alloc / 8));
        } else {
            why = "an unusual stack allocation";
            return false;
        }
    }
    for (size_t i = pro.push_regs.size(); i-- > 0;) {
        codes.push_back(static_cast<uint16_t>(pro.push_ends[i] | ((0 | (pro.push_regs[i] << 4)) << 8)));  // UWOP_PUSH_NONVOL
    }
    std::vector<uint8_t> info;
    info.push_back(1);  // version 1, flags 0
    info.push_back(static_cast<uint8_t>(pro.size));
    info.push_back(static_cast<uint8_t>(codes.size()));
    info.push_back(0);  // no frame register
    for (uint16_t c : codes) {
        info.push_back(static_cast<uint8_t>(c & 0xFF));
        info.push_back(static_cast<uint8_t>(c >> 8));
    }
    if (codes.size() % 2 != 0) {
        info.push_back(0);
        info.push_back(0);
    }

    // RUNTIME_FUNCTION fields are offsets (32-bit) from one base address, so
    // the UNWIND_INFO has to sit within 4 GiB above it: put it in a page
    // just past the code.
    const uintptr_t begin = reinterpret_cast<uintptr_t>(code.code);
    const uintptr_t end = begin + code.code_size;
    void* page = nullptr;
    for (int i = 1; i <= 512 && page == nullptr; i++) {
        const uintptr_t hint = ((end + 0xFFFF) & ~static_cast<uintptr_t>(0xFFFF)) + static_cast<uintptr_t>(i) * 0x10000;
        page = VirtualAlloc(reinterpret_cast<void*>(hint), 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    if (page == nullptr || reinterpret_cast<uintptr_t>(page) - begin + info.size() > 0xFFFFFFFFull) {
        why = "no memory for the unwind data near the code";
        return false;
    }
    std::memcpy(page, info.data(), info.size());
    const DWORD info_rva = static_cast<DWORD>(reinterpret_cast<uintptr_t>(page) - begin);

    static std::vector<RUNTIME_FUNCTION> table;
    table.clear();
    for (size_t i = 0; i < starts.size(); i++) {
        RUNTIME_FUNCTION rf{};
        rf.BeginAddress = static_cast<DWORD>(starts[i] - begin);
        rf.EndAddress = static_cast<DWORD>((i + 1 < starts.size() ? starts[i + 1] : end) - begin);
        rf.UnwindData = info_rva;
        table.push_back(rf);
    }
    if (!RtlAddFunctionTable(table.data(), static_cast<DWORD>(table.size()), static_cast<DWORD64>(begin))) {
        why = "RtlAddFunctionTable failed";
        return false;
    }
    return true;
}
#endif

N64Recomp::Function* find_func(N64Recomp::Context& context, const std::string& name, std::string& why) {
    auto it = context.functions_by_name.find(name);
    if (it == context.functions_by_name.end()) {
        why = "the symbol file has no function " + name;
        return nullptr;
    }
    return &context.functions[it->second];
}

bool build(std::vector<uint8_t>&& rom, Built& out) {
    std::string& why = out.why;
    const auto t0 = std::chrono::steady_clock::now();

    // How N64Recomp's command-line tool sets up the disassembler.
    RabbitizerConfig_Cfg.pseudos.pseudoMove = false;
    RabbitizerConfig_Cfg.pseudos.pseudoBeqz = false;
    RabbitizerConfig_Cfg.pseudos.pseudoBnez = false;
    RabbitizerConfig_Cfg.pseudos.pseudoNot = false;
    RabbitizerConfig_Cfg.pseudos.pseudoBal = false;

    const std::filesystem::path dir = halberd::options().data_dir / "cache" / "gamecode";
    const std::filesystem::path config_path = dir / "kirby64.toml";
    if (!write_if_different(config_path, halberd_embedded_config, halberd_embedded_config_size, why) ||
        !write_if_different(dir / "symbols" / "kirby.us.syms.toml", halberd_embedded_symbols,
                            halberd_embedded_symbols_size, why)) {
        return false;
    }
    N64Recomp::Config config{config_path.string().c_str()};
    if (!config.good()) {
        why = "cannot read " + config_path.string();
        return false;
    }

    N64Recomp::Context context;
    if (!N64Recomp::Context::from_symbol_file(config.symbols_file_path, std::move(rom), context, true)) {
        why = "cannot read the symbol file " + config.symbols_file_path.string();
        return false;
    }

    // What N64Recomp's tool does with a symbol file, then the configuration.
    std::unordered_map<std::string, HookFunc*> libultra;
#define HALBERD_X(name) libultra.emplace(std::string(#name).substr(0, sizeof(#name) - 1 - 7), name);
    HALBERD_LIBULTRA_FUNCS(HALBERD_X)
#undef HALBERD_X
    N64Recomp::LiveGeneratorInputs inputs{};
    g_hooks.clear();
    g_wrap_hook.clear();
    g_wrap_around.clear();
    g_wrap_original.clear();
    g_wrap_next.clear();
    g_links.clear();
    g_hook_func.clear();
    g_hook_missing.clear();
    auto add_slot = [&](size_t func_index, HookFunc* hook, int (*wrap)(uint8_t*), bool missing = false,
                        AroundFunc* around = nullptr) {
        inputs.entry_func_hooks[func_index] = g_hooks.size();
        g_hook_func.push_back(context.functions[func_index].name);
        g_hook_missing.push_back(missing);
        g_hooks.push_back(hook);
        g_wrap_hook.push_back(wrap);
        g_wrap_around.push_back(around);
        g_wrap_original.push_back(nullptr);
        g_wrap_next.push_back(nullptr);
    };
    size_t entry_index = SIZE_MAX;
    for (size_t i = 0; i < context.functions.size(); i++) {
        N64Recomp::Function& f = context.functions[i];
        // The runtime's libultra (N64Recomp's tool turns calls to these into
        // calls to <name>_recomp): a stub whose entry hook is the runtime's
        // implementation.
        auto it = libultra.find(f.name);
        if (it != libultra.end() || N64Recomp::reimplemented_funcs.contains(f.name) ||
            N64Recomp::ignored_funcs.contains(f.name)) {
            f.reimplemented = true;
            f.ignored = false;
            make_stub(f);
            const bool missing = it == libultra.end();
            HookFunc* impl = missing ? missing_libultra : it->second;
            if (f.name == "osCreateThread") {
                impl = hook_osCreateThread;  // see "Threads" above
            }
            add_slot(i, impl, nullptr, missing);
        }
        if (static_cast<int32_t>(f.vram) == config.entrypoint && f.rom == 0x1000) {
            entry_index = i;
        }
    }
    if (entry_index == SIZE_MAX) {
        why = "the symbol file has no entrypoint";
        return false;
    }
    for (const std::string& name : config.stubbed_funcs) {
        N64Recomp::Function* f = find_func(context, name, why);
        if (f == nullptr) return false;
        make_stub(*f);
    }
    for (const std::string& name : config.ignored_funcs) {
        N64Recomp::Function* f = find_func(context, name, why);
        if (f == nullptr) return false;
        f->ignored = true;
    }
    for (const N64Recomp::InstructionPatch& patch : config.instruction_patches) {
        N64Recomp::Function* f = find_func(context, patch.func_name, why);
        if (f == nullptr) return false;
        const size_t index = static_cast<size_t>(patch.vram - static_cast<int32_t>(f->vram)) / 4;
        if (patch.vram < static_cast<int32_t>(f->vram) || index >= f->words.size()) {
            why = "an instruction patch is outside " + patch.func_name;
            return false;
        }
        f->words[index] = byteswap(patch.value);
    }
    // Cheats that write game code (cheats.cpp): the instruction words
    // themselves, so they are compiled in.
    std::vector<halberd::CodeRange> functions, parts;
    for (const N64Recomp::Function& f : context.functions) {
        if (f.ignored || f.reimplemented || f.words.empty()) continue;
        functions.push_back({f.vram, f.vram + 4 * static_cast<uint32_t>(f.words.size())});
    }
    for (const N64Recomp::Section& section : context.sections) {
        if (section.ram_addr >= 0x80000000u && section.size != 0) parts.push_back({section.ram_addr, section.ram_addr + section.size});
    }
    out.cheats_compiled = halberd::cheats_apply_code(
        std::move(functions), std::move(parts),
        [&](uint32_t vram, uint32_t value, int bytes) {
            for (N64Recomp::Function& f : context.functions) {
                if (f.ignored || f.reimplemented || f.words.empty()) continue;
                if (vram < f.vram || vram >= f.vram + 4 * f.words.size()) continue;
                uint32_t& w = f.words[(vram - f.vram) / 4];
                uint32_t be = byteswap(w);  // as in the ROM
                const uint32_t shift = bytes == 1 ? (3 - (vram & 3)) * 8 : (2 - (vram & 2)) * 8;
                const uint32_t mask = (bytes == 1 ? 0xFFu : 0xFFFFu) << shift;
                be = (be & ~mask) | ((value << shift) & mask);
                w = byteswap(be);
            }
        });
    if (!config.function_hooks.empty()) {
        why = "kirby64.toml has C text hooks, which the live recompiler cannot run";
        return false;
    }
    // HALBERD's hook functions, in a section of their own at kHookBase. They
    // are not registered with librecomp: only the patched jals reach them.
    {
        N64Recomp::Section hooks{};
        hooks.ram_addr = kHookBase;
        hooks.size = sizeof(kHookFuncs) / sizeof(kHookFuncs[0]) * 8;
        hooks.name = ".halberd_hooks";
        hooks.executable = true;
        const uint16_t section_index = static_cast<uint16_t>(context.sections.size());
        context.sections.push_back(std::move(hooks));
        context.section_functions.emplace_back();
        for (size_t n = 0; n < sizeof(kHookFuncs) / sizeof(kHookFuncs[0]); n++) {
            const uint32_t vram = kHookBase + 8 * static_cast<uint32_t>(n);
            const size_t index = context.functions.size();
            context.functions.emplace_back(vram, 0, std::vector<uint32_t>{byteswap(0x03E00008u), 0u},
                                           kHookFuncs[n].name, section_index, false);
            context.functions_by_vram[vram].push_back(index);
            context.functions_by_name[kHookFuncs[n].name] = index;
            add_slot(index, kHookFuncs[n].hook, nullptr);
        }
    }

    // Game code HALBERD changed (kirby64.toml's instruction patches, code
    // writes of cheats), for functions rebuilt from the ROM for a mod.
    out.changed_words.clear();
    for (const N64Recomp::Function& f : context.functions) {
        if (f.ignored || f.reimplemented || f.stubbed || f.rom == 0 || f.words.size() <= 2) continue;
        if (f.rom + 4 * f.words.size() > context.rom.size()) continue;
        const auto* original = reinterpret_cast<const uint32_t*>(context.rom.data() + f.rom);
        for (size_t w = 0; w < f.words.size(); w++) {
            if (f.words[w] != original[w]) out.changed_words.emplace_back(f.rom + 4 * static_cast<uint32_t>(w), f.words[w]);
        }
    }

    // A hooked function becomes a stub that runs the hook; its body is
    // compiled again as a copy only the hook calls. (Entry hooks too: a mod
    // may rebuild the body, which would drop a hook compiled into it.)
    std::vector<std::pair<size_t, size_t>> bodies;  // the function, its body's copy
    auto split_body = [&](const char* name) -> bool {
        N64Recomp::Function* f = find_func(context, name, why);
        if (f == nullptr) return false;
        N64Recomp::Function copy = *f;
        copy.name = std::string(name) + "_halberd_body";
        make_stub(*f);
        bodies.emplace_back(context.functions_by_name.at(name), context.functions.size());
        context.functions.push_back(std::move(copy));
        return true;
    };
    for (const EntryHook& h : kEntryHooks) {
        if (!split_body(h.func)) return false;
        add_slot(context.functions_by_name.at(h.func), h.hook, nullptr);
    }
    for (const Wrap& w : kWraps) {
        if (!split_body(w.func)) return false;
        add_slot(context.functions_by_name.at(w.func), nullptr, w.hook, false, w.around);
    }
    // Kirby's colours, then the mods in C++, each outside what is there.
    auto add_wrap = [&](const halberd::GameWrap& w) -> bool {
        const auto at = std::find(g_hook_func.begin(), g_hook_func.end(), w.func);
        if (at == g_hook_func.end()) {
            if (!split_body(w.func)) return false;
            add_slot(context.functions_by_name.at(w.func), nullptr, nullptr, false, w.around);
            return true;
        }
        const size_t slot = static_cast<size_t>(at - g_hook_func.begin());
        if (g_wrap_around[slot] == nullptr || g_links.size() >= kMostLinks) {
            why = std::string(w.func) + " cannot be hooked again";
            return false;
        }
        g_links.push_back({g_wrap_around[slot], slot, g_wrap_next[slot]});
        g_wrap_next[slot] = kLinkFuncs[g_links.size() - 1];
        g_wrap_around[slot] = w.around;
        return true;
    };
    for (const halberd::GameWrap& w : halberd::kirby_draw::wraps()) {
        if (!add_wrap(w)) return false;
    }
    for (const halberd::NativeMod& m : halberd::native_mods()) {
        for (const halberd::GameWrap& w : m.wraps) {
            if (!add_wrap(w)) return false;
        }
    }

    // Functions only reached by a jal into a section's unnamed code (N64Recomp
    // calls them statics): find them with the C generator, as the tool does,
    // and add them as functions so the live pass can call them.
    std::vector<std::vector<uint32_t>> statics(context.sections.size());
    {
        std::ostringstream discard;
        for (size_t i = 0; i < context.functions.size(); i++) {
            const N64Recomp::Function& f = context.functions[i];
            if (f.ignored || f.reimplemented || f.words.empty()) continue;
            discard.str("");
            if (!N64Recomp::recompile_function(context, i, discard, statics, false)) {
                why = "N64Recomp could not recompile " + f.name;
                return false;
            }
        }
    }
    for (size_t s = 0; s < statics.size(); s++) {
        std::unordered_set<uint32_t> seen;
        const N64Recomp::Section& section = context.sections[s];
        for (uint32_t addr : statics[s]) {
            if (!seen.insert(addr).second) continue;
            uint32_t end = section.ram_addr + section.size;
            for (uint32_t a : section.function_addrs) {
                if (a > addr && a < end) end = a;
            }
            for (uint32_t a : statics[s]) {
                if (a > addr && a < end) end = a;
            }
            const uint32_t rom_addr = addr - section.ram_addr + section.rom_addr;
            const auto* words = reinterpret_cast<const uint32_t*>(context.rom.data() + rom_addr);
            const size_t index = context.functions.size();
            char name[48];
            snprintf(name, sizeof(name), "static_%zu_%08X", s, addr);
            context.functions.emplace_back(addr, rom_addr, std::vector<uint32_t>(words, words + (end - addr) / 4),
                                           name, static_cast<uint16_t>(s), false);
            context.functions_by_vram[addr].push_back(index);
        }
    }

    inputs.base_event_index = 0;
    inputs.cop0_status_write = cop0_status_write;
    inputs.cop0_status_read = cop0_status_read;
    inputs.switch_error = switch_error;
    inputs.do_break = do_break;
    inputs.get_function = get_function;
    inputs.syscall_handler = nullptr;  // the game has no syscall
    inputs.pause_self = halberd_pause_self;
    inputs.trigger_event = nullptr;
    inputs.reference_section_addresses = nullptr;
    inputs.local_section_addresses = nullptr;
    inputs.run_hook = halberd_run_hook;

    N64Recomp::LiveGenerator generator{context.functions.size(), inputs};
    std::ostringstream discard;
    std::vector<std::vector<uint32_t>> more_statics(context.sections.size());
    size_t compiled = 0;
    for (size_t i = 0; i < context.functions.size(); i++) {
        const N64Recomp::Function& f = context.functions[i];
        if (f.ignored || f.words.empty()) continue;
        if (!N64Recomp::recompile_function_live(generator, context, i, discard, more_statics, false)) {
            why = "the live recompiler failed on " + f.name;
            return false;
        }
        compiled++;
    }
    for (const auto& v : more_statics) {
        if (!v.empty()) {
            why = "the live pass found calls the first pass did not";
            return false;
        }
    }
    auto code = std::make_unique<N64Recomp::LiveGeneratorOutput>(generator.finish());
    if (!code->good) {
        why = "the live recompiler could not finish (a call to a function that was not compiled)";
        return false;
    }

    // What the hook functions call.
    auto only_func_at = [&](uint32_t vram) -> recomp_func_t* {
        auto it = context.functions_by_vram.find(vram);
        return it != context.functions_by_vram.end() && it->second.size() == 1 ? code->functions[it->second[0]]
                                                                                : nullptr;
    };
    g_function_starts.clear();
    for (const N64Recomp::Function& f : context.functions) {
        if (f.rom != 0 && !f.words.empty()) g_function_starts[f.vram].emplace_back(f.rom, static_cast<uint32_t>(f.words.size()));
    }
    g_func_80020EB4 = only_func_at(0x80020EB4);
    g_func_80020BB8 = only_func_at(0x80020BB8);
    g_func_800A2C80 = only_func_at(0x800A2C80);
    g_func_HS64_PerspectiveF = only_func_at(0x8001B008);
    halberd::sound_packs::bind(only_func_at(0x8002CF00));  // alCSPSetVol
    halberd::game_audio::bind(only_func_at(0x80023360), only_func_at(0x800B8FC8), only_func_at(0x800B891C));  // saveSetFileChecksum
    halberd::japanese_bind(only_func_at(0x800BD208));
    halberd::visitors::bind(only_func_at(0x800A5744), only_func_at(0x800A5A14), only_func_at(0x800B9C50));
    for (const halberd::NativeMod& m : halberd::native_mods()) {
        if (m.bind != nullptr) m.bind(only_func_at);
    }
    if (g_func_80020EB4 == nullptr || g_func_80020BB8 == nullptr || g_func_800A2C80 == nullptr ||
        g_func_HS64_PerspectiveF == nullptr) {
        why = "a function the hooks call is missing from the symbol file";
        return false;
    }

    static_assert(sizeof(kHookFuncs) / sizeof(kHookFuncs[0]) <= sizeof(g_hook_code) / sizeof(g_hook_code[0]));
    for (size_t n = 0; n < sizeof(kHookFuncs) / sizeof(kHookFuncs[0]); n++) {
        g_hook_code[n] = code->functions[context.functions_by_name.at(kHookFuncs[n].name)];
    }

    // Hooked functions' bodies, entrypoint, and librecomp's section table.
    std::unordered_map<size_t, size_t> body_of;
    for (const auto& [index, body] : bodies) {
        g_wrap_original[inputs.entry_func_hooks.at(index)] = code->functions[body];
        body_of.emplace(index, body);
    }
    out.entrypoint = code->functions[entry_index];
    out.entrypoint_address = config.entrypoint;
    out.funcs.clear();
    out.sections.clear();
    out.hooked.clear();
    out.funcs.reserve(context.sections.size());
    for (size_t s = 0; s < context.sections.size(); s++) {
        const N64Recomp::Section& section = context.sections[s];
        std::vector<FuncEntry> entries;
        std::vector<std::array<size_t, 3>> hooked_here;  // entry, body, slot
        for (size_t fi : context.section_functions[s]) {
            const N64Recomp::Function& f = context.functions[fi];
            if (f.reimplemented || (!f.name.empty() && !f.ignored && !f.words.empty())) {
                FuncEntry e{};
                e.func = code->functions[fi];
                e.offset = f.rom - section.rom_addr;
                // 0: mods cannot hook it (the runtime's, or stubbed out).
                e.rom_size = f.reimplemented || f.words.size() <= 2 ? 0 : static_cast<uint32_t>(f.words.size() * 4);
                if (auto body = body_of.find(fi); body != body_of.end()) hooked_here.push_back({entries.size(), body->second, inputs.entry_func_hooks.at(fi)});
                entries.push_back(e);
            }
        }
        if (entries.empty()) continue;
        out.funcs.push_back(std::move(entries));
        for (const auto& [at, body, slot] : hooked_here) {
            out.hooked.push_back({&out.funcs.back()[at], slot, static_cast<uint32_t>(context.functions[body].words.size() * 4)});
        }
        SectionTableEntry t{};
        t.rom_addr = section.rom_addr;
        t.ram_addr = section.ram_addr;
        t.size = section.size;
        t.funcs = out.funcs.back().data();
        t.num_funcs = out.funcs.back().size();
        t.relocs = nullptr;
        t.num_relocs = 0;
        t.index = s;
        out.sections.push_back(t);
    }
    // HALBERD_PERF_MAP=1: /tmp/perf-<pid>.map, so `perf` (and a debugger
    // user) can name the recompiled functions.
    if (const char* pm = std::getenv("HALBERD_PERF_MAP"); pm != nullptr && pm[0] == '1') {
        write_perf_map(context, *code);
    }
    // Names for crash reports.
    g_func_names.clear();
    for (size_t i = 0; i < code->functions.size(); i++) {
        if (code->functions[i] != nullptr) {
            g_func_names.emplace_back(reinterpret_cast<uintptr_t>(code->functions[i]), context.functions[i].name);
        }
    }
    std::sort(g_func_names.begin(), g_func_names.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    g_code_begin = reinterpret_cast<uintptr_t>(code->code);
    g_code_end = g_code_begin + code->code_size;
#if defined(_WIN32) && defined(_M_X64)
    {
        std::string unwind_why;
        if (register_unwind_tables(*code, unwind_why)) {
            fprintf(stdout, "[halberd] game code: unwind tables registered\n");
        } else {
            fprintf(stdout, "[halberd] warning: no unwind tables for the game code: %s\n", unwind_why.c_str());
        }
    }
#endif
    // HALBERD_UNWIND_SELFTEST=1: decode this platform's prologue the same way.
    if (const char* t = std::getenv("HALBERD_UNWIND_SELFTEST"); t != nullptr && t[0] == '1') {
        Prologue pro;
        std::vector<uintptr_t> starts;
        std::string unwind_why;
        if (shared_prologue(*code, pro, starts, unwind_why)) {
            fprintf(stdout, "[halberd] unwind selftest: %zu functions share a %zu-byte prologue: %zu pushes (", starts.size(),
                    pro.size, pro.push_regs.size());
            for (size_t i = 0; i < pro.push_regs.size(); i++) {
                fprintf(stdout, "%sr%u@%u", i ? " " : "", pro.push_regs[i], pro.push_ends[i]);
            }
            fprintf(stdout, "), sub rsp %u ending at %u\n", pro.alloc, pro.alloc_end);
        } else {
            fprintf(stdout, "[halberd] unwind selftest failed: %s; first bytes:", unwind_why.c_str());
            const auto* b = reinterpret_cast<const uint8_t*>(code->functions[entry_index]);
            for (int i = 0; i < 32; i++) fprintf(stdout, " %02X", b[i]);
            fprintf(stdout, "\n");
        }
    }
    out.total_sections = context.sections.size();
    out.num_functions = compiled;
    out.code_size = code->code_size;
    out.code = std::move(code);
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    out.ok = true;
    return true;
}

} // namespace

bool halberd::game_code_build(std::vector<uint8_t>&& rom, std::string& why) {
    if (g_built.ok) {
        return true;
    }
    const std::vector<uint8_t> kept = rom;
    if (!build(std::move(rom), g_built)) {
        // A cheat can make an instruction the recompiler cannot use: again
        // without the ones that change the code.
        if (!g_built.cheats_compiled) {
            why = g_built.why;
            return false;
        }
        halberd::cheats_code_failed();
        g_built = Built{};
        if (!build(std::vector<uint8_t>(kept), g_built)) {
            why = g_built.why;
            return false;
        }
    }
    fprintf(stdout, "[halberd] game code: %zu functions recompiled from the ROM in %.0f ms (%.1f MB native code)\n",
            g_built.num_functions, g_built.ms, g_built.code_size / (1024.0 * 1024.0));
    fflush(stdout);
    return true;
}

// The game functions mods have hooks in are made anew, elsewhere, and their old
// code is a jump to the new one (librecomp, patch_func). Where those are, found
// when a crash report first asks (no allocation).
struct MadeAnew {
    uintptr_t at;
    const char* name;
};
static std::pair<const MadeAnew*, size_t> made_anew() {
    static MadeAnew list[512];
    static size_t count = 0;
    static bool looked = false;
    if (looked) return {list, count};
    looked = true;
#if defined(__x86_64__) || defined(_M_X64)
    constexpr uint8_t kJump[] = {0x48, 0xB8};  // movabs rax, to; jmp rax
#else
    constexpr uint8_t kJump[] = {0x42, 0x00, 0x00, 0x58, 0x40, 0x00, 0x1F, 0xD6};  // ldr x2, to; br x2
#endif
    for (const auto& [function, name] : g_func_names) {
        const auto* code = reinterpret_cast<const uint8_t*>(function);
        if (count == std::size(list) || function + sizeof(kJump) + sizeof(uintptr_t) > g_code_end) break;
        if (std::memcmp(code, kJump, sizeof(kJump)) != 0) continue;
        std::memcpy(&list[count].at, code + sizeof(kJump), sizeof(uintptr_t));
        list[count++].name = name.c_str();
    }
    return {list, count};
}

bool halberd::game_code_describe(const void* address, char* out, size_t out_size) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(address);
    if (g_func_names.empty()) return false;
    if (a < g_code_begin || a >= g_code_end) {
        constexpr uintptr_t kLongest = 64 * 1024;
        const MadeAnew* nearest = nullptr;
        const auto [list, count] = made_anew();
        for (const MadeAnew* f = list; f != list + count; f++) {
            if (f->at <= a && a - f->at < kLongest && (nearest == nullptr || f->at > nearest->at)) nearest = f;
        }
        if (nearest == nullptr) return false;
        snprintf(out, out_size, "code made for mods, from %s on +0x%zx", nearest->name, static_cast<size_t>(a - nearest->at));
        return true;
    }
    auto it = std::upper_bound(g_func_names.begin(), g_func_names.end(), a,
                               [](uintptr_t v, const auto& e) { return v < e.first; });
    if (it == g_func_names.begin()) {
        snprintf(out, out_size, "recompiled code +0x%zx", static_cast<size_t>(a - g_code_begin));
        return true;
    }
    --it;
    snprintf(out, out_size, "recompiled %s+0x%zx", it->second.c_str(), static_cast<size_t>(a - it->first));
    return true;
}

void halberd::register_game_code() {
    recomp::overlays::overlay_section_table_data_t sections{
        .code_sections = g_built.sections.data(),
        .num_code_sections = g_built.sections.size(),
        .total_num_sections = g_built.total_sections,
    };
    recomp::overlays::overlays_by_index_t overlays{
        .table = g_built.overlays_by_index,
        .len = 1,
    };
    recomp::overlays::register_overlays(sections, overlays);
}

void unpatch_func(void* target_func, const recomp::mods::PatchData& data);  // librecomp's (mods.cpp)

// Where the jump leads that librecomp's patch_func wrote at a function's start.
static recomp_func_t* jump_of_mod(const uint8_t* at) {
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr size_t kTarget = 8;  // ldr x2, #8; br x2; the address
#else
    constexpr size_t kTarget = 2;  // movabs rax, the address; jmp rax
#endif
    recomp_func_t* to = nullptr;
    std::memcpy(&to, at + kTarget, sizeof(to));
    return to;
}

// Mods change functions through librecomp's section table: a replacement
// writes a jump at the function's start, a hook rebuilds it from the ROM and
// does the same. A function HALBERD hooks stands there as its stub, which is
// what a mod's code calls too; once mods are loaded, the jump a mod wrote into
// a stub becomes the body the stub runs, so HALBERD's hook is around whatever
// a mod made of it. While mods load, the ROM in memory has HALBERD's
// instruction words, so a rebuilt function keeps them.
void halberd::game_code_offer_to_mods(bool loading) {
    static bool offered = false;
    if (!loading && !offered) return;  // (no mods were loaded)
    offered = true;
    for (Built::Hooked& h : g_built.hooked) {
        h.entry->rom_size = loading ? h.body_size : 0;
        void* const stub = reinterpret_cast<void*>(h.entry->func);
        auto& start = h.stub_start.replaced_bytes;
        if (loading) {
            std::memcpy(start.data(), stub, start.size());
        } else if (std::memcmp(start.data(), stub, start.size()) != 0) {
            g_wrap_original[h.slot] = jump_of_mod(static_cast<const uint8_t*>(stub));
            unpatch_func(stub, h.stub_start);
        }
    }
    if (!loading) return;
    const std::span<const uint8_t> rom = recomp::get_rom();
    std::vector<uint8_t> changed(rom.begin(), rom.end());
    for (const auto& [at, word] : g_built.changed_words) {
        if (at + 4 <= changed.size()) std::memcpy(changed.data() + at, &word, 4);
    }
    recomp::set_rom_contents(std::move(changed));
    for (size_t n = 0; n < sizeof(kHookFuncs) / sizeof(kHookFuncs[0]); n++) {  // (what those words call)
        recomp::overlays::add_loaded_function(static_cast<int32_t>(kHookBase + 8 * static_cast<uint32_t>(n)), g_hook_code[n]);
    }
}

namespace {
void start_game_code(uint8_t* rdram, recomp_context* ctx) {
    halberd::mods_game_starts();
    halberd::game_code_offer_to_mods(false);
    g_built.entrypoint(rdram, ctx);
}
} // namespace

bool halberd::rom_ready() { return g_game_runs; }

recomp_func_t* halberd::game_code_entrypoint() {
    return g_built.entrypoint != nullptr ? start_game_code : nullptr;
}

int32_t halberd::game_code_entrypoint_address() {
    return g_built.entrypoint_address;
}

// Whether a function of the game begins at `vram` in what is loaded now (an
// address from another PC, before the game calls it).
bool halberd::game_function_here(const uint8_t* rdram, uint32_t vram) {
    const auto it = g_function_starts.find(vram);
    if (it == g_function_starts.end()) return false;
    const std::span<const uint8_t> rom = recomp::get_rom();
    return std::any_of(it->second.begin(), it->second.end(), [&](const auto& at) {
        const auto [from, words] = at;
        const uint32_t bytes = 4 * std::min(words, 8u);
        if (from + bytes > rom.size() || (vram & 0x00FFFFFF) + bytes > 0x00800000) return false;
        for (uint32_t k = 0; k < bytes; k++) {
            if (rdram[((vram & 0x00FFFFFF) + k) ^ 3] != rom[from + k]) return false;
        }
        return true;
    });
}
