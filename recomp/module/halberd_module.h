/* Copyright (C) 2026 HALBERD contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The interface between halberd-recomp and the game-code module.
 *
 * The game code -- N64Recomp's output for the player's ROM plus the
 * recompiled audio microcode -- is not part of halberd-recomp. It is built
 * on the player's machine, from the player's ROM, into a shared library
 * (halberd-game.dll / .so / .dylib) by the installer (src/game_builder.cpp)
 * or, for developers, by CMake. halberd-recomp loads it at start.
 *
 * Plain C on both sides, so the module and the program may come from
 * different compilers and C runtimes: everything the game code calls in the
 * program goes through HalberdHostApi (function pointers), and everything
 * the program needs from the game code comes back in HalberdModuleApi. No
 * C++ types, no allocations and no C runtime objects cross. */

#ifndef HALBERD_MODULE_H
#define HALBERD_MODULE_H

#include <stddef.h>
#include <stdint.h>

#include "recomp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped whenever a struct below changes shape. */
#define HALBERD_MODULE_ABI 1

/* The libultra functions the runtime provides, all recomp_func_t: those the
 * game code calls, and those N64Recomp's function tables list (so that a
 * call through a function pointer reaches the runtime's version). */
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

typedef struct HalberdHostApi {
    uint32_t abi;  /* HALBERD_MODULE_ABI */
    uint32_t size; /* sizeof(HalberdHostApi) */
#define HALBERD_X(name) recomp_func_t* name;
    HALBERD_LIBULTRA_FUNCS(HALBERD_X)
#undef HALBERD_X
    /* N64Recomp's runtime helpers (recomp.h). */
    recomp_func_t* (*get_function)(int32_t vram);
    void (*switch_error)(const char* func, uint32_t vram, uint32_t jtbl);
    void (*do_break)(uint32_t vram);
    void (*pause_self)(uint8_t* rdram);
    /* librecomp, called from the dma_overlay_load hook (kirby64.toml). */
    void (*load_overlays)(uint32_t rom, int32_t ram_addr, uint32_t size);
    /* HALBERD's own hooks (kirby64.toml). */
    uint32_t (*halberd_ai_len_read)(uint32_t retraces);
    void (*yield_self_1ms)(uint8_t* rdram);
    void (*halberd_test_attach)(uint8_t* rdram);
    int (*halberd_test_warp_world)(uint8_t* rdram);
    int (*halberd_test_warp_level)(uint8_t* rdram);
    void (*halberd_test_state_hook)(uint8_t* rdram);
    /* Tables the audio microcode reads (librecomp's rsp.cpp). */
    const uint16_t* rsp_reciprocals;      /* 512 entries */
    const uint16_t* rsp_inverse_sqrts;    /* 512 entries */
} HalberdHostApi;

/* Same layout as librecomp's FuncEntry. */
typedef struct HalberdFuncEntry {
    recomp_func_t* func;
    uint32_t offset;
    uint32_t rom_size;
} HalberdFuncEntry;

typedef struct HalberdSection {
    uint32_t rom_addr;
    uint32_t ram_addr;
    uint32_t size;
    const HalberdFuncEntry* funcs;
    size_t num_funcs;
    size_t index;
} HalberdSection;

/* The audio microcode: returns librecomp's RspExitReason as an int. */
typedef int (HalberdRspUcode)(uint8_t* rdram, uint32_t ucode_addr);

typedef struct HalberdModuleApi {
    uint32_t abi;  /* HALBERD_MODULE_ABI */
    uint32_t size; /* sizeof(HalberdModuleApi) */
    /* What the module was generated from (see HALBERD_GAMECODE_ID): the
     * program loads only a module built from its own inputs. */
    const char* gamecode_id;
    recomp_func_t* entrypoint;
    int32_t entrypoint_address;
    const HalberdSection* sections;
    size_t num_sections;
    size_t total_num_sections;
    const int* overlay_sections_by_index;
    size_t num_overlay_indices;
    HalberdRspUcode* asp_main; /* NULL if the module has no audio microcode */
    uint8_t* rsp_dmem;         /* the microcode's DMEM (0x1000 bytes) */
} HalberdModuleApi;

/* The one exported function. Returns 0 on success. */
typedef int (HalberdModuleInit)(const HalberdHostApi* host, HalberdModuleApi* out);

#if defined(_WIN32)
#define HALBERD_MODULE_EXPORT __declspec(dllexport)
#else
#define HALBERD_MODULE_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
}
#endif

#endif /* HALBERD_MODULE_H */
