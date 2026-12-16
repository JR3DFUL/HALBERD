// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// RSP tasks that are not graphics. Graphics tasks never come here: ultramodern
// hands M_GFXTASK display lists to RT64 directly.
//
// Kirby 64 sends exactly one other kind: M_AUDTASK, running n_aspMain (the
// n_audio microcode, ROM 0x39E30), which rsp_interp.cpp runs from the ROM.
// Without it (no ROM loaded, e.g. --renderer-test) the task is reported
// complete without running, which is enough for the game: it only waits for
// the SP-done message, and src/audio.cpp queues silence for the AI buffers.

#include <cinttypes>
#include <cstdio>

#include "halberd.hpp"

namespace {

RspExitReason audio_ucode(uint8_t* rdram, uint32_t ucode_addr) {
    const bool first = halberd::stats().audio_tasks.fetch_add(1, std::memory_order_relaxed) == 0;
    const RspExitReason r = halberd::rsp_audio_run(rdram, ucode_addr);
    if (first) {
        fprintf(stdout, "[halberd] boot: first audio task (exit %d)\n", static_cast<int>(r));
        fflush(stdout);
    }
    return r;
}

RspExitReason silent_audio_ucode(uint8_t* rdram, uint32_t ucode_addr) {
    (void)rdram;
    (void)ucode_addr;
    halberd::stats().audio_tasks.fetch_add(1, std::memory_order_relaxed);
    static bool warned = false;
    if (!warned) {
        warned = true;
        fprintf(stdout, "[halberd] audio task completed without running (audio is silent)\n");
    }
    return RspExitReason::Broke;
}

} // namespace

bool halberd::have_audio_microcode() {
    return rsp_audio_loaded();
}

const char* halberd::audio_microcode_description() {
    return "n_aspMain from your ROM, interpreted";
}

RspUcodeFunc* halberd::get_rsp_microcode(const OSTask* task) {
    switch (task->t.type) {
        case M_AUDTASK:
            return rsp_audio_loaded() ? audio_ucode : silent_audio_ucode;
        default:
            fprintf(stderr, "[halberd] unhandled RSP task type %" PRIu32 "\n", task->t.type);
            return nullptr;
    }
}
