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
// and the log says where it went round. HALBERD_LIST_DUMP=<file>: the game's
// memory is written there, once.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "halberd.hpp"

namespace {
constexpr uint32_t kOpDl = 0xDE, kOpEndDl = 0xDF, kOpMoveWord = 0xDB, kSegments = 0x06;  // F3DEX2, S2DEX2
constexpr uint32_t kMost = 600000;  // commands of a frame (four players each with four: some 40000)
constexpr uint32_t kMemory = 0x01000000;
} // namespace

bool halberd::list_never_ends(const uint8_t* rdram, uint32_t dl) {
    const auto word = [&](uint32_t a) { return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC)); };
    uint32_t segment[16] = {};
    static std::vector<uint32_t> back;  // (one thread sends them all)
    back.clear();
    uint32_t at = dl & 0x00FFFFF8, start = at;
    for (uint32_t n = 0; n < kMost; n++) {
        const uint32_t w0 = word(at), w1 = word(at + 4), op = w0 >> 24;
        at = (at + 8) & (kMemory - 1);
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
        }
    }
    static int told = 0;
    if (told++ < 20) {
        fprintf(stderr, "[halberd] a drawing list does not end: left out (list %06X, in %06X, %zu deep, segment 4 %06X; back to", dl, start, back.size(), segment[4]);
        for (size_t i = back.size() > 6 ? back.size() - 6 : 0; i < back.size(); i++) fprintf(stderr, " %06X", back[i]);
        fprintf(stderr, ")\n");
    }
    if (const char* file = std::getenv("HALBERD_LIST_DUMP"); file != nullptr && told == 1) {
        if (FILE* f = std::fopen(file, "wb"); f != nullptr) {
            std::fwrite(rdram, 1, kMemory, f);
            std::fclose(f);
        }
    }
    return true;
}
