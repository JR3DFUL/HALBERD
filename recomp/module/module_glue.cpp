// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Compiled into the game-code module (see halberd_module.h), together with
// N64Recomp's output (funcs_*.c, lookup.cpp, recomp_overlays.inl) and
// RSPRecomp's audio microcode (aspMain.cpp):
//
// * every function the game code calls in halberd-recomp is defined here as
//   a forwarder through the HalberdHostApi table it is given at init;
// * the section tables N64Recomp wrote are handed back in plain C form;
// * the microcode's DMEM and lookup tables live here; halberd-recomp copies
//   DMEM in and out around each audio task (src/rsp_ucode.cpp).
//
// HALBERD_GAMECODE_ID is defined on the compiler's command line by whoever
// builds the module (CMake, or the installer, src/game_builder.cpp).

#include <cstddef>
#include <cstring>

#include "halberd_module.h"
#include "recomp_overlays.inl"

#if !defined(HALBERD_MODULE_NO_ASPMAIN)
#include "librecomp/rsp.hpp"
#endif

#ifndef HALBERD_GAMECODE_ID
#error "HALBERD_GAMECODE_ID must be defined when building the game-code module"
#endif

gpr get_entrypoint_address();  // lookup.cpp

namespace {

const HalberdHostApi* g_host = nullptr;
HalberdSection g_sections[ARRLEN(section_table)];

static_assert(sizeof(HalberdFuncEntry) == sizeof(FuncEntry), "FuncEntry layout");
static_assert(offsetof(HalberdFuncEntry, offset) == offsetof(FuncEntry, offset), "FuncEntry layout");
static_assert(offsetof(HalberdFuncEntry, rom_size) == offsetof(FuncEntry, rom_size), "FuncEntry layout");

} // namespace

#if !defined(HALBERD_MODULE_NO_ASPMAIN)
// What the microcode (aspMain.cpp, through librecomp/rsp.hpp) reads.
uint8_t dmem[0x1000];
uint16_t rspReciprocals[512];
uint16_t rspInverseSquareRoots[512];

RspExitReason aspMain(uint8_t* rdram, uint32_t ucode_addr);

namespace {
int asp_main_c(uint8_t* rdram, uint32_t ucode_addr) {
    return static_cast<int>(aspMain(rdram, ucode_addr));
}
} // namespace
#endif

extern "C" {

#define HALBERD_X(name) \
    void name(uint8_t* rdram, recomp_context* ctx) { g_host->name(rdram, ctx); }
HALBERD_LIBULTRA_FUNCS(HALBERD_X)
#undef HALBERD_X

recomp_func_t* get_function(int32_t vram) {
    return g_host->get_function(vram);
}
void switch_error(const char* func, uint32_t vram, uint32_t jtbl) {
    g_host->switch_error(func, vram, jtbl);
}
void do_break(uint32_t vram) {
    g_host->do_break(vram);
}
void pause_self(uint8_t* rdram) {
    g_host->pause_self(rdram);
}
void load_overlays(uint32_t rom, int32_t ram_addr, uint32_t size) {
    g_host->load_overlays(rom, ram_addr, size);
}
uint32_t halberd_ai_len_read(uint32_t retraces) {
    return g_host->halberd_ai_len_read(retraces);
}
void yield_self_1ms(uint8_t* rdram) {
    g_host->yield_self_1ms(rdram);
}
void halberd_test_attach(uint8_t* rdram) {
    g_host->halberd_test_attach(rdram);
}
int halberd_test_warp_world(uint8_t* rdram) {
    return g_host->halberd_test_warp_world(rdram);
}
int halberd_test_warp_level(uint8_t* rdram) {
    return g_host->halberd_test_warp_level(rdram);
}
void halberd_test_state_hook(uint8_t* rdram) {
    g_host->halberd_test_state_hook(rdram);
}

HALBERD_MODULE_EXPORT int halberd_module_init(const HalberdHostApi* host, HalberdModuleApi* out) {
    if (host == nullptr || out == nullptr || host->abi != HALBERD_MODULE_ABI || host->size != sizeof(HalberdHostApi)) {
        return 1;
    }
    g_host = host;
    for (size_t i = 0; i < ARRLEN(section_table); i++) {
        const SectionTableEntry& s = section_table[i];
        g_sections[i] = HalberdSection{s.rom_addr, s.ram_addr, s.size,
                                       reinterpret_cast<const HalberdFuncEntry*>(s.funcs), s.num_funcs, s.index};
    }
    std::memset(out, 0, sizeof(*out));
    out->abi = HALBERD_MODULE_ABI;
    out->size = sizeof(HalberdModuleApi);
    out->gamecode_id = HALBERD_GAMECODE_ID;
    out->entrypoint = recomp_entrypoint;
    out->entrypoint_address = static_cast<int32_t>(get_entrypoint_address());
    out->sections = g_sections;
    out->num_sections = ARRLEN(section_table);
    out->total_num_sections = num_sections;
    out->overlay_sections_by_index = overlay_sections_by_index;
    out->num_overlay_indices = ARRLEN(overlay_sections_by_index);
#if !defined(HALBERD_MODULE_NO_ASPMAIN)
    std::memcpy(rspReciprocals, host->rsp_reciprocals, sizeof(rspReciprocals));
    std::memcpy(rspInverseSquareRoots, host->rsp_inverse_sqrts, sizeof(rspInverseSquareRoots));
    out->asp_main = asp_main_c;
    out->rsp_dmem = dmem;
#endif
    return 0;
}

} // extern "C"
