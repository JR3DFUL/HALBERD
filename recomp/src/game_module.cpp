// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loading the game-code module (module/halberd_module.h): N64Recomp's and
// RSPRecomp's output for the player's ROM, built into halberd-game.dll /
// .so / .dylib by the installer (src/game_builder.cpp) or, in a developer
// build, by CMake next to the program.
//
// The module is looked for next to the program first (developer builds),
// then in <data dir>/gamecode/. It is used only if it was built from the
// same inputs as this program (HALBERD_GAMECODE_ID); anything else is
// reported as stale, and the installer rebuilds it.
//
// Registering the section table with librecomp follows Zelda64Recomp's
// src/main/register_overlays.cpp (GPL-3.0, Copyright (C) Zelda64Recomp
// contributors).

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "halberd_module.h"
#include "librecomp/overlays.hpp"
#include "librecomp/rsp.hpp"
#include "librecomp/sections.h"

#include "halberd.hpp"

// What the game code calls in the program (librecomp, ultramodern, HALBERD).
extern "C" {
#define HALBERD_X(name) void name(uint8_t* rdram, recomp_context* ctx);
HALBERD_LIBULTRA_FUNCS(HALBERD_X)
#undef HALBERD_X
void load_overlays(uint32_t rom, int32_t ram_addr, uint32_t size);
uint32_t halberd_ai_len_read(uint32_t retraces);
void yield_self_1ms(uint8_t* rdram);
void halberd_test_attach(uint8_t* rdram);
int halberd_test_warp_world(uint8_t* rdram);
int halberd_test_warp_level(uint8_t* rdram);
void halberd_test_state_hook(uint8_t* rdram);
}

namespace {

#if defined(_WIN32)
constexpr const char* kModuleFile = "halberd-game.dll";
#elif defined(__APPLE__)
constexpr const char* kModuleFile = "halberd-game.dylib";
#else
constexpr const char* kModuleFile = "halberd-game.so";
#endif

struct Loaded {
    bool ok = false;
    std::filesystem::path path;
    HalberdModuleApi api{};
    std::vector<SectionTableEntry> sections;
    void* handle = nullptr;
};
Loaded g_module;

HalberdHostApi make_host_api() {
    HalberdHostApi h{};
    h.abi = HALBERD_MODULE_ABI;
    h.size = sizeof(HalberdHostApi);
#define HALBERD_X(name) h.name = name;
    HALBERD_LIBULTRA_FUNCS(HALBERD_X)
#undef HALBERD_X
    h.get_function = get_function;
    h.switch_error = switch_error;
    h.do_break = do_break;
    h.pause_self = pause_self;
    h.load_overlays = load_overlays;
    h.halberd_ai_len_read = halberd_ai_len_read;
    h.yield_self_1ms = yield_self_1ms;
    h.halberd_test_attach = halberd_test_attach;
    h.halberd_test_warp_world = halberd_test_warp_world;
    h.halberd_test_warp_level = halberd_test_warp_level;
    h.halberd_test_state_hook = halberd_test_state_hook;
    h.rsp_reciprocals = rspReciprocals;
    h.rsp_inverse_sqrts = rspInverseSquareRoots;
    return h;
}
const HalberdHostApi g_host_api = make_host_api();

void* open_library(const std::filesystem::path& path, std::string& why) {
#if defined(_WIN32)
    HMODULE h = LoadLibraryW(path.wstring().c_str());
    if (h == nullptr) {
        why = "cannot load " + path.string() + " (error " + std::to_string(GetLastError()) + ")";
    }
    return reinterpret_cast<void*>(h);
#else
    void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (h == nullptr) {
        const char* e = dlerror();
        why = "cannot load " + path.string() + ": " + (e != nullptr ? e : "?");
    }
    return h;
#endif
}

void close_library(void* handle) {
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

void* find_symbol(void* handle, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#else
    return dlsym(handle, name);
#endif
}

// Loads one candidate; false with `why` if it is missing, broken or stale.
bool try_load(const std::filesystem::path& path, std::string& why) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        why = "no " + path.string();
        return false;
    }
    void* handle = open_library(path, why);
    if (handle == nullptr) {
        return false;
    }
    auto* init = reinterpret_cast<HalberdModuleInit*>(find_symbol(handle, "halberd_module_init"));
    if (init == nullptr) {
        why = path.string() + " is not a HALBERD game-code module";
        close_library(handle);
        return false;
    }
    HalberdModuleApi api{};
    if (init(&g_host_api, &api) != 0 || api.abi != HALBERD_MODULE_ABI || api.size != sizeof(HalberdModuleApi)) {
        why = path.string() + " was built for another version of HALBERD";
        close_library(handle);
        return false;
    }
    if (api.gamecode_id == nullptr || std::strcmp(api.gamecode_id, HALBERD_GAMECODE_ID) != 0) {
        why = path.string() + " was built from other game-code inputs (" +
              (api.gamecode_id != nullptr ? api.gamecode_id : "?") + ", this program needs " +
              HALBERD_GAMECODE_ID + ")";
        close_library(handle);
        return false;
    }
    g_module.sections.clear();
    for (size_t i = 0; i < api.num_sections; i++) {
        const HalberdSection& s = api.sections[i];
        SectionTableEntry e{};
        e.rom_addr = s.rom_addr;
        e.ram_addr = s.ram_addr;
        e.size = s.size;
        e.funcs = const_cast<FuncEntry*>(reinterpret_cast<const FuncEntry*>(s.funcs));
        e.num_funcs = s.num_funcs;
        e.relocs = nullptr;
        e.num_relocs = 0;
        e.index = s.index;
        g_module.sections.push_back(e);
    }
    g_module.api = api;
    g_module.path = path;
    g_module.handle = handle;
    g_module.ok = true;
    return true;
}

} // namespace

static_assert(sizeof(HalberdFuncEntry) == sizeof(FuncEntry), "HalberdFuncEntry must match FuncEntry");

const char* halberd::game_module_file_name() {
    return kModuleFile;
}

std::filesystem::path halberd::game_module_install_path() {
    return options().data_dir / "gamecode" / kModuleFile;
}

bool halberd::game_module_load(std::string& why) {
    if (g_module.ok) {
        return true;
    }
    std::string why_dev;
    std::string why_installed;
    if (try_load(executable_dir() / kModuleFile, why_dev) || try_load(game_module_install_path(), why_installed)) {
        fprintf(stdout, "[halberd] game code: %s (id %s, %zu sections)\n", g_module.path.string().c_str(),
                g_module.api.gamecode_id, g_module.sections.size());
        fflush(stdout);
        return true;
    }
    // The installed module is the one that matters to a player.
    why = why_installed;
    return false;
}

bool halberd::game_module_loaded() {
    return g_module.ok;
}

std::string halberd::game_module_description() {
    if (!g_module.ok) {
        return "not built yet (the installer builds it from your ROM)";
    }
    return g_module.path.string() + " (id " + g_module.api.gamecode_id + ")";
}

void halberd::register_game_code() {
    recomp::overlays::overlay_section_table_data_t sections{
        .code_sections = g_module.sections.data(),
        .num_code_sections = g_module.sections.size(),
        .total_num_sections = g_module.api.total_num_sections,
    };
    recomp::overlays::overlays_by_index_t overlays{
        .table = const_cast<int*>(g_module.api.overlay_sections_by_index),
        .len = g_module.api.num_overlay_indices,
    };
    recomp::overlays::register_overlays(sections, overlays);
}

recomp_func_t* halberd::game_module_entrypoint() {
    return g_module.api.entrypoint;
}

int32_t halberd::game_module_entrypoint_address() {
    return g_module.api.entrypoint_address;
}

bool halberd::game_module_has_audio() {
    return g_module.ok && g_module.api.asp_main != nullptr;
}

int halberd::game_module_run_audio(uint8_t* rdram, uint32_t ucode_addr) {
    // The microcode has its own DMEM inside the module: hand it the task's
    // (librecomp loaded it into its DMEM) and take back what it left.
    std::memcpy(g_module.api.rsp_dmem, dmem, 0x1000);
    int r = g_module.api.asp_main(rdram, ucode_addr);
    std::memcpy(dmem, g_module.api.rsp_dmem, 0x1000);
    return r;
}
