// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// RSP tasks that are not graphics. Graphics tasks never come here: ultramodern
// hands M_GFXTASK display lists to RT64 directly.
//
// Kirby 64 sends exactly one other kind: M_AUDTASK, running n_aspMain (the
// n_audio microcode; ROM 0x39E30, see rsp/aspMain.toml). When RSPRecomp's
// output is present (rsp/generated/aspMain.cpp, HALBERD_HAVE_ASPMAIN) it
// runs; otherwise the task is reported complete without running, which is
// enough for the game: it only waits for the SP-done message, and
// src/audio.cpp queues silence for the AI buffers it then plays.

#include <cinttypes>
#include <cstdio>

#include "halberd.hpp"

#ifdef HALBERD_HAVE_ASPMAIN
extern RspUcodeFunc aspMain;
#endif

namespace {

RspExitReason silent_audio_ucode(uint8_t* rdram, uint32_t ucode_addr) {
    (void)rdram;
    (void)ucode_addr;
    static bool warned = false;
    if (!warned) {
        warned = true;
        fprintf(stdout, "[halberd] audio task completed without running: no recompiled n_aspMain "
                        "(audio is silent; see recomp/README.md, \"RSP\")\n");
    }
    return RspExitReason::Broke;
}

} // namespace

bool halberd::have_audio_microcode() {
#ifdef HALBERD_HAVE_ASPMAIN
    return true;
#else
    return false;
#endif
}

RspUcodeFunc* halberd::get_rsp_microcode(const OSTask* task) {
    switch (task->t.type) {
        case M_AUDTASK:
#ifdef HALBERD_HAVE_ASPMAIN
            return aspMain;
#else
            return silent_audio_ucode;
#endif
        default:
            fprintf(stderr, "[halberd] unhandled RSP task type %" PRIu32 "\n", task->t.type);
            return nullptr;
    }
}
