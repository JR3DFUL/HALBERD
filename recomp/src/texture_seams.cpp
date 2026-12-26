// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: no lines where two pieces of the ground meet.
//
// The levels' ground is made of pieces, each with a texture that repeats on it
// some whole number of times. But a piece ends in the middle of its texture's
// last pixel (at 255 of 256, and its tile stops there), and the next one starts
// in the middle of the first: the blend from the one to the other is missing.
// That is a step of one texture pixel, too small to see on the console and a
// sharp line at higher resolutions.
//
// So as a model is loaded (func_800A9250; its parts: model_files.cpp), the
// texture goes on for that pixel there: the tile is one longer, and the piece's
// corners at its end are at the end of the last pixel's blend, where the next
// piece's are. Only for textures that repeat on the piece itself (others may
// not go on at their other side), and a corner only if all that is drawn with
// it agrees.

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "librecomp/overlays.hpp"
#include "recomp.h"

#include "halberd.hpp"

namespace {

class Model {
public:
    Model(uint8_t* rdram, uint32_t block, uint32_t size) : rdram_(rdram), from_(block), to_(block + size) {}

    void close_seams() {
        lists();
        for (const auto& [at, c] : corners_) {
            uint32_t& st = word(at);  // s, t
            if (c.to[0] > 0) st = (st & 0x0000FFFF) | static_cast<uint32_t>(c.to[0]) << 16;
            if (c.to[1] > 0) st = (st & 0xFFFF0000) | static_cast<uint32_t>(c.to[1]);
        }
        for (const auto& [at, axes] : longer_) {
            uint32_t& end = word(at);
            if ((axes & 1) != 0) end += 4 << 12;
            if ((axes & 2) != 0) end += 4;
        }
    }

private:
    struct Tile {
        uint32_t w1 = 0, end = 0, end_at = 0;
        bool known = false;
    };
    struct Corner {
        int to[2] = {0, 0};  // where it goes (0: not yet known, -1: it stays)
    };

    bool in(uint32_t a, uint32_t size) const { return (a & 3) == 0 && a >= from_ && a < to_ && size <= to_ - a; }
    uint32_t& word(uint32_t a) const { return *reinterpret_cast<uint32_t*>(rdram_ + (a & 0x00FFFFFF)); }
    uint32_t place(uint32_t a) const { return a >> 24 == 4 ? from_ + (a & 0x00FFFFFF) : a; }

    void pairs(uint32_t at) {
        for (int i = 0; i < 16 && in(at, 8) && word(at) < 4; i++, at += 8) list(word(at + 4));
    }

    void lists() {
        if (!in(from_, 0x20)) return;
        const uint32_t layout = place(word(from_)), kind = word(from_ + 8);
        if (kind == 13 || kind == 15) return list(layout);
        if (kind == 14 || kind == 16) return pairs(layout);
        if (kind < 0x17 || kind > 0x1E) return;
        for (uint32_t part = layout; in(part, 0x2C) && word(part) != 0x12; part += 0x2C) {
            const uint32_t what = word(part + 4);
            if (what == 0) continue;
            if (kind == 0x17 || kind == 0x19) {
                list(what);
            } else if (kind == 0x18 || kind == 0x1A) {
                pairs(place(what));
            } else {  // two lists, or a number and two
                const uint32_t at = place(what) + (kind == 0x1C || kind == 0x1E ? 4 : 0);
                for (uint32_t i = 0; i < 2 && in(at + 4 * i, 4); i++) list(word(at + 4 * i));
            }
        }
    }

    void list(uint32_t start) {
        if (start == 0) return;
        tiles_ = {};
        on_ = 0;
        slots_.fill(0);
        run(start, 0);
    }

    // How a tile repeats along an axis (0: s, 1: t): the coordinate it ends at, if
    // it does so more than once on whole pixels, else 0.
    int repeats_to(const Tile& t, int axis) const {
        if (!t.known || t.end_at == 0) return 0;
        const uint32_t how = t.w1 >> (axis == 0 ? 8 : 18) & 3, mask = t.w1 >> (axis == 0 ? 4 : 14) & 15;
        const uint32_t end = t.end >> (axis == 0 ? 12 : 0) & 0xFFF, start = word(t.end_at - 4) >> (axis == 0 ? 12 : 0) & 0xFFF;
        const uint32_t pixels = end / 4 + 1;
        if (how != 2 || mask == 0 || start != 0 || (end & 3) != 0 || end + 4 > 0xFFF) return 0;
        return pixels > (1u << mask) && pixels % (1u << mask) == 0 ? static_cast<int>(end / 4) : 0;
    }

    void triangle(uint32_t corners) {
        const Tile& t = tiles_[on_];
        int ends[2];
        for (int axis = 0; axis < 2; axis++) {
            const uint32_t shift = t.w1 >> (axis == 0 ? 0 : 10) & 15;
            ends[axis] = shift == 0 ? repeats_to(t, axis) : 0;
            if (ends[axis] == 0) continue;
            longer_[t.end_at] |= 1 << axis;
            // (Its smaller copies for the distance, in the tiles after it.)
            for (uint32_t k = on_ + 1; k < std::min(on_ + 1 + smaller_, 8u); k++) {
                if (repeats_to(tiles_[k], axis) != 0) longer_[tiles_[k].end_at] |= 1 << axis;
            }
        }
        for (int i = 0; i < 3; i++) {
            const uint32_t slot = (corners >> (16 - 8 * i) & 0xFF) / 2, at = slot < slots_.size() ? slots_[slot] : 0;
            if (at == 0) continue;
            Corner& c = corners_[at];
            const int st[2] = {static_cast<int16_t>(word(at) >> 16), static_cast<int16_t>(word(at))};
            for (int axis = 0; axis < 2; axis++) {
                const bool goes = ends[axis] != 0 && std::abs(st[axis] - ends[axis] * 32) <= 4 && ends[axis] < 1023;
                const int to = goes ? (ends[axis] + 1) * 32 : -1;
                c.to[axis] = c.to[axis] == 0 || c.to[axis] == to ? to : -1;
            }
        }
    }

    void run(uint32_t start, int depth) {
        uint32_t at = place(start);
        for (int n = 0; n < 8192 && in(at, 8); n++, at += 8) {
            const uint32_t w0 = word(at), w1 = word(at + 4);
            switch (w0 >> 24) {
                case 0x01: {  // corners
                    const uint32_t count = w0 >> 12 & 0xFF, end = (w0 & 0xFF) / 2, from = place(w1);
                    for (uint32_t i = 0; i < count && count <= end; i++) {
                        if (end - count + i < slots_.size()) slots_[end - count + i] = in(from + 16 * i, 16) ? from + 16 * i + 8 : 0;
                    }
                    break;
                }
                case 0x05: triangle(w0); break;
                case 0x06: triangle(w0), triangle(w1); break;
                case 0xD7: on_ = w0 >> 8 & 7, smaller_ = w0 >> 11 & 7; break;
                case 0xDE:
                    if (w1 >> 24 == 0x0E) {
                        for (Tile& t : tiles_) t.known = false;  // (a material: tiles of its own)
                    } else if (depth < 8) {
                        run(w1, depth + 1);
                    }
                    if ((w0 >> 16 & 0xFF) != 0) return;
                    break;
                case 0xDF: return;
                case 0xF2: {
                    Tile& t = tiles_[w1 >> 24 & 7];
                    t.end = w1 & 0xFFFFFF, t.end_at = at + 4;
                    break;
                }
                case 0xF5: {
                    Tile& t = tiles_[w1 >> 24 & 7];
                    t.w1 = w1, t.known = true;
                    break;
                }
                default: break;
            }
        }
    }

    uint8_t* rdram_;
    uint32_t from_, to_;
    std::array<Tile, 8> tiles_{};
    uint32_t on_ = 0, smaller_ = 0;
    std::array<uint32_t, 64> slots_{};
    std::map<uint32_t, Corner> corners_;   // by where their s and t are
    std::map<uint32_t, uint32_t> longer_;  // the tiles' ends, by where they are: the axes
};

} // namespace

// func_800A9250(id, how): a model file is loaded. Its block has 16 bytes before
// it, the third word its size.
void halberd::around_model_load(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const uint32_t block = static_cast<uint32_t>(ctx->r2);
    if (block < 0x80000410 || block >= 0x80800000 || (block & 7) != 0) return;
    const uint32_t size = *reinterpret_cast<uint32_t*>(rdram + (block - 0x80000000 - 8)) & ~3u;
    if (size < 0x20 || size > 0x80800000 - block) return;
    Model(rdram, block, size).close_seams();
}
