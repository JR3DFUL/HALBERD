// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game entry handed to librecomp. The game code itself (section table,
// entrypoint) is recompiled from the ROM at start, see game_code.cpp.

#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "recomp.h"
#include "librecomp/overlays.hpp"
#include "librecomp/game.hpp"

#include "halberd.hpp"
#include "model_packs.hpp"
#include "sound_packs.hpp"

// Low RDRAM as the console's boot leaves it. CIC-6103's IPL3 (cartridge
// 0x040..0xFFF, run from SP DMEM) copies its second stage -- DMEM
// 0x4C0..0x767, i.e. cartridge bytes 0x4C0..0x767 -- to physical RDRAM
// 0x000..0x2A7 and runs it from there: it DMAs the game's first MiB, checks
// it, stores osTvType..osCicId at 0x300 and jumps to the entrypoint. Nothing
// later writes 0x000..0x2A7 except libultra's osInitialize, which puts its
// 16-byte exception preamble at 0x000, 0x080, 0x100 and 0x180 (ultramodern
// replaces osInitialize; nothing reads the vectors).
//
// The game reads one word of this: func_800F88A0 (ovl2), a copier check
// called by func_800BC298 on one in four copy-ability changes, loads physical
// 0x200 through KSEG1 (0xA0000200) and wants 0xAC290000 -- the stage-2
// instruction `sw $t1, 0($at)` from DMEM 0x6C0. N64Recomp's code addresses
// KSEG1 0xA0000000 + x as rdram + 0x20000000 + x, which the runtime reserves
// but leaves inaccessible, so that page gets a copy of physical page 0 taken
// here, made read-only (nothing in the game writes RDRAM through KSEG1; a
// write would fault instead of silently diverging). Called by librecomp after
// its own IPL3 stand-in (osTvType etc.) and before the entrypoint.
extern "C" void halberd_boot_low_rdram(uint8_t* rdram, recomp_context* ctx) {
    (void)ctx;
    constexpr uint32_t kIpl3Stage2Rom = 0x4C0;
    constexpr uint32_t kIpl3Stage2Size = 0x768 - 0x4C0;
    recomp::do_rom_read(rdram, static_cast<gpr>(static_cast<int32_t>(0x80000000)),
                        0x10000000 + kIpl3Stage2Rom, kIpl3Stage2Size);
    const uint32_t room = halberd::japanese_boot(halberd::sound_packs::kRoom + halberd::model_packs::kRoom);
    halberd::sound_packs::boot(room);
    halberd::model_packs::boot(room + halberd::sound_packs::kRoom);

    uint8_t* kseg1_page0 = rdram + 0x20000000;
#ifdef _WIN32
    const size_t page = 4096;
    DWORD old_protect = 0;
    bool ok = VirtualProtect(kseg1_page0, page, PAGE_READWRITE, &old_protect) != 0;
    if (ok) {
        memcpy(kseg1_page0, rdram, page);
        ok = VirtualProtect(kseg1_page0, page, PAGE_READONLY, &old_protect) != 0;
    }
#else
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    bool ok = mprotect(kseg1_page0, page, PROT_READ | PROT_WRITE) == 0;
    if (ok) {
        memcpy(kseg1_page0, rdram, page);
        ok = mprotect(kseg1_page0, page, PROT_READ) == 0;
    }
#endif
    if (!ok) {
        fprintf(stderr, "[halberd] could not map the KSEG1 view of RDRAM page 0\n");
    }
    // Mods load next.
    halberd::mods_patch_loaded_rom();
    if (halberd::mods_with_code()) {
        halberd::game_code_offer_to_mods(true);
    }
}

recomp::GameEntry halberd::make_game_entry(const RomInfo& rom) {
    recomp::GameEntry e{};
    e.rom_hash = rom.xxh3;
    e.internal_name = rom.internal_name;
    e.display_name = kDisplayName;
    e.game_id = kGameId;
    e.mod_game_id = kModGameId;
    // Kirby 64 needs a 16 Kbit EEPROM (256 blocks of 8 bytes). Through the
    // osEeprom* calls in src/main/contpad.c, src/ovl1/save_file.c writes its
    // 0x58-byte save files at the blocks in D_800D5150/D_800D5157: 2, 13, 24
    // and backup copies at 130, 141, 152 -- byte offsets up to ~0x518, past
    // the 64 blocks (512 bytes) of a 4 Kbit part. With Eep4k librecomp's
    // 512-byte save buffer is overrun (its bounds asserts are compiled out in
    // Release), corrupting the heap.
    e.save_type = recomp::SaveType::Eep16k;
    e.is_enabled = true;
    e.has_compressed_code = false;
    e.entrypoint_address = halberd::game_code_entrypoint_address();
    e.entrypoint = halberd::game_code_entrypoint();
    e.on_init_callback = halberd_boot_low_rdram;
    return e;
}

// Thread ids from the decomp's osCreateThread calls (src/main/main.c,
// src/main/fault.c); object-manager threads take ids from a counter.
std::string halberd::game_thread_name(const OSThread* t) {
    switch (t->id) {
        case 1: return "[K64] idle";
        case 3: return "[K64] sched";
        case 4: return "[K64] audio";
        case 5: return "[K64] game";
        case 6: return "[K64] cont";
        case 8: return "[K64] fault";
        default: return "[K64] " + std::to_string(t->id);
    }
}
