// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A drawing list that never ends.
//
// RT64 follows a list as it stands and keeps all it draws until the end: one
// that leads back into itself (a part of it overwritten, a model let go of
// while something still draws it) takes all memory there is. The console's
// RSP would hang. So each list is gone through first, only for where it leads,
// and one that is longer than any frame is left out: that frame is not drawn,
// and the log says where it went round. The same for a list with something in
// it that is no command (a model's copy written over): RT64 would take it for
// one that points the picture or its depth anywhere, and write over the game's
// memory there. HALBERD_LIST_DUMP=<file>: the game's memory is written there,
// once.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

#include "halberd.hpp"

namespace {
constexpr uint32_t kOpDl = 0xDE, kOpEndDl = 0xDF, kOpMoveWord = 0xDB, kSegments = 0x06;  // F3DEX2, S2DEX2
constexpr uint32_t kOpSetZImg = 0xFE, kOpSetCImg = 0xFF;
constexpr uint32_t kMost = 600000;  // commands of a frame (four players each with four: some 40000)
constexpr uint32_t kMemory = 0x01000000;
const uint8_t* g_rdram = nullptr;
} // namespace

// Test aid: HALBERD_LIST_DUMP=<file>.
void halberd::write_memory(const uint8_t* rdram) {
    static bool written = false;
    if (rdram == nullptr) rdram = g_rdram;  // (a crash)
    if (rdram == nullptr) return;
    const char* file = std::getenv("HALBERD_LIST_DUMP");
    if (file == nullptr || std::exchange(written, true)) return;
    if (FILE* f = std::fopen(file, "wb"); f != nullptr) {
        std::fwrite(rdram, 1, kMemory, f);
        std::fclose(f);
    }
}

bool halberd::list_never_ends(const uint8_t* rdram, uint32_t dl) {
    g_rdram = rdram;
    const auto word = [&](uint32_t a) { return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC)); };
    uint32_t segment[16] = {};
    static std::vector<uint32_t> back;  // (one thread sends them all)
    back.clear();
    uint32_t at = dl & 0x00FFFFF8, start = at;
    bool broken = false;
    for (uint32_t n = 0; n < kMost; n++) {
        const uint32_t w0 = word(at), w1 = word(at + 4), op = w0 >> 24;
        at = (at + 8 + halberd::ex_command_data(w0)) & (kMemory - 1);
        if (op == kOpDl) {
            if ((w0 >> 16 & 0xFF) == 0) back.push_back(at);
            at = start = (segment[w1 >> 24 & 0xF] + (w1 & 0x00FFFFFF)) & 0x00FFFFF8;
            if (back.size() > 4096) break;
        } else if (op == kOpEndDl) {
            if (back.empty()) return false;
            at = back.back();
            back.pop_back();
        } else if (op == kOpMoveWord && (w0 >> 16 & 0xFF) == kSegments) {
            segment[(w0 & 0xFFFF) >> 2 & 0xF] = w1 & 0x00FFFFFF;
        } else if ((op == kOpSetCImg && (w0 & 0x00E7F000) != 0) || (op == kOpSetZImg && ((w0 & 0x00FFFFFF) != 0 || (w1 & 7) != 0))) {
            broken = true;  // (a picture in RGBA; the unused bits are 0)
            start = at - 8;
            break;
        }
    }
    static int told = 0;
    if (told++ < 20) {
        fprintf(stderr, "[halberd] a drawing list %s: left out (list %06X, in %06X, %zu deep, segment 4 %06X; back to", broken ? "holds no commands" : "does not end", dl, start, back.size(), segment[4]);
        for (size_t i = back.size() > 6 ? back.size() - 6 : 0; i < back.size(); i++) fprintf(stderr, " %06X", back[i]);
        fprintf(stderr, ")\n");
    }
    if (told == 1) write_memory(rdram);
    return true;
}
