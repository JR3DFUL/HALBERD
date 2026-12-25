// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: texture filter choices RT64 does not have.
//
// RT64 filters each draw the way the game's othermode asks (G_TF_POINT, or
// G_TF_BILERP as the N64's three-point filter or as bilinear, a global
// choice), so sharp "nearest" textures, or a different filter for 2D images
// than for 3D, cannot be had from its options. Instead, before RT64 reads a
// task (send_dl), this walks the task's display list like the RSP would and
// finds the commands that set the texture filter field (othermode H bits
// 12-13): G_SETOTHERMODE_H covering them, and G_RDPSETOTHERMODE. Each is
// noted as feeding 3D draws (triangles), 2D draws (texture rectangles,
// S2DEX sprites and backgrounds) or both, and set to G_TF_POINT where the
// chosen filter for those draws is "nearest". RT64 interprets the list while
// send_dl runs (processDisplayLists is synchronous), so the original words
// are put back right after: game memory ends up as the game left it.
//
// Path tracing lights what is solid. The body of the cactus enemy is a disc of
// one colour that the game draws last, as if it were see-through: it is drawn
// as the bodies of other enemies are, a cut-out picture (solid_bodies_apply).
//
// The sand of 2-3 is see-through, and besides leaves out pixels at random
// (G_AC_DITHER), the more the clearer it is. At the N64's resolution that is
// falling sand, at a higher one it is noise: there it is only see-through, as
// much as it was on the whole (smooth_sand_apply).

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

inline uint32_t rd32(const uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline void wr32(uint8_t* rdram, uint32_t a, uint32_t v) {
    *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)) = v;
}

// F3DEX2 / S2DEX2 numbering.
constexpr uint8_t kOpTri1 = 0x05, kOpTri2 = 0x06, kOpQuad = 0x07;     // F3DEX2 only
constexpr uint8_t kOpBranchZ = 0x04;                                   // F3DEX2 only (address in RDPHALF_1)
constexpr uint8_t kOpObjRectangle = 0x01, kOpObjSprite = 0x02;         // S2DEX2 only
constexpr uint8_t kOpBg1Cyc = 0x09, kOpObjRectangleR = 0xDA;           // S2DEX2 only
constexpr uint8_t kOpMoveWord = 0xDB, kOpLoadUcode = 0xDD, kOpDl = 0xDE, kOpEndDl = 0xDF;
constexpr uint8_t kOpRdpHalf1 = 0xE1, kOpSetOtherModeH = 0xE3, kOpTexRect = 0xE4, kOpTexRectFlip = 0xE5;
constexpr uint8_t kOpRdpSetOtherMode = 0xEF;
constexpr uint8_t kOpSetOtherModeL = 0xE2;
constexpr uint32_t kTextFiltMask = 3u << 12;  // othermode H: G_MDSFT_TEXTFILT, 2 bits; G_TF_POINT = 0

struct FilterCommand {
    bool feeds_3d = false;
    bool feeds_2d = false;
    bool in_w0 = false;  // G_RDPSETOTHERMODE keeps othermode H in w0; G_SETOTHERMODE_H its data in w1
};

// Walks a task's display list as the RSP would: see(address, op, w0, w1, s2dex)
// for each command, those that lead elsewhere or end a list done here.
template <typename See>
void walk(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, See see) {
    uint32_t seg[16] = {};
    uint32_t stack[32];
    int sp = 0;
    uint32_t pc = dl & 0x00FFFFF8;
    bool s2dex = halberd::ucode_is_s2dex(rdram, ucode_data);
    uint32_t half1 = 0;
    auto resolve = [&](uint32_t a) { return (seg[(a >> 24) & 0xF] + (a & 0x00FFFFFF)) & 0x00FFFFF8; };
    for (int n = 0; n < (1 << 20); n++) {
        const uint32_t w0 = rd32(rdram, pc), w1 = rd32(rdram, pc + 4);
        const uint32_t here = pc;
        const uint8_t op = static_cast<uint8_t>(w0 >> 24);
        pc += 8 + halberd::ex_command_data(w0);
        see(here, op, w0, w1, s2dex);
        switch (op) {
            case kOpMoveWord:
                if (((w0 >> 16) & 0xFF) == 0x06) seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1 & 0x00FFFFFF;
                break;
            case kOpRdpHalf1:
                half1 = w1;
                break;
            case kOpLoadUcode:
                s2dex = halberd::ucode_is_s2dex(rdram, half1);
                break;
            case kOpBranchZ:
                // RT64 is set to always take depth branches (f3dex.forceBranch).
                if (!s2dex) {
                    const uint32_t target = resolve(half1);
                    if (!halberd::game_ram(target)) return;
                    pc = target;
                }
                break;
            case kOpDl: {
                const uint32_t target = resolve(w1);
                if (!halberd::game_ram(target)) break;  // HALBERD's own lists (fix_bg_copy): nothing to set there
                if (((w0 >> 16) & 0xFF) == 0) {
                    if (sp == 32) return;
                    stack[sp++] = pc;
                }
                pc = target;
                break;
            }
            case kOpEndDl:
                if (sp == 0) return;
                pc = stack[--sp];
                break;
            default:
                break;
        }
    }
}

bool draws_triangles(uint8_t op, bool s2dex) {
    return !s2dex && (op == kOpTri1 || op == kOpTri2 || op == kOpQuad);
}

} // namespace

bool halberd::texture_filter_active() {
    const Settings& s = settings();
    return s.texture_filter == TextureFilter::Nearest || s.texture_filter_2d == TextureFilter2D::Nearest;
}

void halberd::texture_filter_apply(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, std::vector<FilterUndo>& undo) {
    undo.clear();
    const Settings& s = settings();
    const bool point_3d = s.texture_filter == TextureFilter::Nearest;
    const bool point_2d = s.texture_filter_2d == TextureFilter2D::Nearest ||
                          (s.texture_filter_2d == TextureFilter2D::Same && point_3d);
    if (!point_3d && !point_2d) {
        return;
    }

    std::unordered_map<uint32_t, FilterCommand> commands;
    uint32_t current = 0;  // the command whose filter is in effect, 0 if none in this task
    auto mark = [&](bool is_3d) {
        if (current != 0) {
            FilterCommand& c = commands[current];
            (is_3d ? c.feeds_3d : c.feeds_2d) = true;
        }
    };
    walk(rdram, dl, ucode_data, [&](uint32_t here, uint8_t op, uint32_t w0, uint32_t, bool s2dex) {
        if (draws_triangles(op, s2dex)) {
            mark(true);
        } else if (op == kOpTexRect || op == kOpTexRectFlip ||
                   (s2dex && (op == kOpObjRectangle || op == kOpObjSprite || op == kOpBg1Cyc || op == kOpObjRectangleR))) {
            mark(false);
        } else if (op == kOpSetOtherModeH) {
            const uint32_t len = (w0 & 0xFF) + 1;
            const uint32_t shift = 32 - ((w0 >> 8) & 0xFF) - len;
            if (shift <= 12 && shift + len >= 14) {
                current = here;
                commands[here].in_w0 = false;
            }
        } else if (op == kOpRdpSetOtherMode) {
            current = here;
            commands[here].in_w0 = true;
        }
    });
    for (const auto& [addr, c] : commands) {
        // A command feeding both kinds follows the 3D choice.
        const bool point = c.feeds_3d ? point_3d : (c.feeds_2d && point_2d);
        if (!point) {
            continue;
        }
        const uint32_t word_addr = c.in_w0 ? addr : addr + 4;
        const uint32_t word = rd32(rdram, word_addr);
        if ((word & kTextFiltMask) == 0) {
            continue;  // already G_TF_POINT
        }
        undo.push_back({word_addr, word, word & ~kTextFiltMask});
        wr32(rdram, word_addr, word & ~kTextFiltMask);
    }
}

void halberd::texture_filter_restore(uint8_t* rdram, const std::vector<FilterUndo>& undo) {
    // (The last first: one word may have been set twice.)
    for (auto u = undo.rbegin(); u != undo.rend(); ++u) {
        // (The game goes on meanwhile: it may have loaded something else there.)
        if (rd32(rdram, u->address) == u->ours) wr32(rdram, u->address, u->word);
    }
}

void halberd::smooth_sand_apply(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, std::vector<FilterUndo>& undo) {
    constexpr uint32_t kCompare = 3, kDither = 3, kForceBlend = 0x4000;  // othermode L
    constexpr uint32_t kSetImage = 0xFD, kLoadBlock = 0xF3, kSetTile = 0xF5, kVertices = 0x01;
    if (settings().resolution == ResolutionMode::Original) return;
    uint32_t mode = 0, compare_at = 0, seg[16] = {}, image = 0, texels = 0, corners[64] = {};
    bool intensity = false;  // the texture's alpha is its brightness (else all there)
    const auto resolve = [&](uint32_t a) { return (seg[(a >> 24) & 0xF] + (a & 0x00FFFFFF)) & 0x00FFFFFF; };
    std::unordered_map<uint32_t, float> clear;  // by texture: how much fainter leaving out its pixels made it
    std::unordered_set<uint32_t> done;          // corners
    const auto put = [&](uint32_t at, uint32_t ours) {
        undo.push_back({at, rd32(rdram, at), ours});
        wr32(rdram, at, ours);
    };
    // Shown by chance of its alpha and blended by it as well, it is seen by its square.
    const auto fainter = [&] {
        if (!intensity || texels == 0) return 1.0f;
        const auto [it, fresh] = clear.try_emplace(image, 1.0f);
        if (fresh) {
            float sum = 0.0f, squares = 0.0f;
            for (uint32_t k = 0; k < texels; k++) {
                const float a = float(rd32(rdram, image + k / 2) >> (28 - 4 * (k & 7)) & 0xF) / 15.0f;
                sum += a, squares += a * a;
            }
            if (sum > 0.0f) it->second = squares / sum;
        }
        return it->second;
    };
    walk(rdram, dl, ucode_data, [&](uint32_t here, uint8_t op, uint32_t w0, uint32_t w1, bool s2dex) {
        if (op == kOpMoveWord) {
            if (((w0 >> 16) & 0xFF) == 0x06) seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1 & 0x00FFFFFF;
        } else if (op == kSetImage) {
            image = resolve(w1);
        } else if (op == kLoadBlock) {
            texels = std::min((((w1 >> 12) & 0xFFF) + 1) * 4, 8192u);  // (16-bit units, of four each)
        } else if (op == kSetTile) {
            if (((w1 >> 24) & 7) == 0) intensity = ((w0 >> 19) & 0x1F) == (4 << 2);  // I4
        } else if (op == kVertices && !s2dex) {
            const uint32_t count = (w0 >> 12) & 0xFF, end = (w0 & 0xFF) >> 1;
            for (uint32_t k = 0; k < count && end <= 64 && count <= end; k++) corners[end - count + k] = resolve(w1) + 16 * k + 12;
        } else if (op == kOpRdpSetOtherMode) {
            mode = w1, compare_at = here + 4;
        } else if (op == kOpSetOtherModeL) {
            const uint32_t len = (w0 & 0xFF) + 1, shift = 32 - ((w0 >> 8) & 0xFF) - len;
            const uint32_t mask = static_cast<uint32_t>(((uint64_t{1} << len) - 1) << shift);
            mode = (mode & ~mask) | (w1 & mask);
            if ((mask & kCompare) == kCompare) compare_at = here + 4;
        } else if (compare_at != 0 && (mode & kCompare) == kDither && (mode & kForceBlend) != 0 && draws_triangles(op, s2dex)) {
            if (const uint32_t word = rd32(rdram, compare_at); (word & kCompare) == kDither) put(compare_at, word & ~kCompare);
            for (int t = op == kOpTri1 ? 0 : 1; t >= 0; t--) {
                const uint32_t w = op == kOpTri1 || t == 1 ? w0 : w1;
                for (int k = 16; k >= 0; k -= 8) {
                    const uint32_t at = corners[((w >> k) & 0xFF) / 2 & 63];
                    if (at == 0 || !done.insert(at).second) continue;
                    const uint32_t word = rd32(rdram, at);
                    const float a = float(word & 0xFF);
                    put(at, (word & ~0xFFu) | uint32_t(a * a / 255.0f * fainter() + 0.5f));
                }
            }
        }
    });
}

void halberd::solid_bodies_apply(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, std::vector<FilterUndo>& undo) {
    undo.clear();
    constexpr uint32_t kSeeThrough = 0x005049D8, kCutout = 0x00553078;  // render modes: (AA_ZB_XLU_SURF, AA_ZB_TEX_EDGE)
    constexpr uint32_t kJob = 0x800DD710, kModelAt = 0x800DF4D0, kSlots = 0x70;  // by slot
    constexpr uint32_t kSetMode = 0xE200001C, kModeBits = ~7u;  // G_SETOTHERMODE_L: the render mode alone
    constexpr uint8_t kSync = 0xE7;                              // G_RDPPIPESYNC: nothing to RT64, a place for a command
    uint32_t mode = 0, prim = 0, combine[2] = {}, model = 0;
    uint32_t sync = 0;    // the last one since something was drawn
    uint32_t before = 0;  // while bodies are drawn: the one their mode goes to
    std::vector<std::pair<uint32_t, uint32_t>> modes;  // where, which
    const auto is_body = [&] {
        if ((mode & kModeBits) != kSeeThrough || (prim & 0xFF) != 0xFF || combine[0] != kBodyCombine[0] || combine[1] != kBodyCombine[1]) return false;
        for (uint32_t s = 0; s < kSlots; s++) {
            const uint32_t job = rd32(rdram, kJob + 4 * s);
            if ((rd32(rdram, kModelAt + 4 * s) & 0x00FFFFFF) == model && job >= 0x17 && job <= 0x19) return true;  // (enemies, bosses)
        }
        return false;
    };
    // A body's mode is set just before it, and what was set just after it: the
    // command that set it may be for others too (2-3's water and a fish).
    walk(rdram, dl, ucode_data, [&](uint32_t here, uint8_t op, uint32_t w0, uint32_t w1, bool s2dex) {
        if (op == kOpMoveWord && (w0 & 0x00FFFFFF) == 0x060010) {
            model = w1 & 0x00FFFFFF;  // (an object's model is its segment 4)
        } else if (op == kSync) {
            sync = here;
        } else if (op == kOpRdpSetOtherMode) {
            mode = w1, before = 0;
        } else if (op == kOpSetOtherModeL) {
            const uint32_t len = (w0 & 0xFF) + 1, shift = 32 - ((w0 >> 8) & 0xFF) - len;
            const uint32_t mask = static_cast<uint32_t>(((uint64_t{1} << len) - 1) << shift);
            mode = (mode & ~mask) | (w1 & mask);
            if ((mask & kModeBits) == kModeBits) before = 0;
        } else if (op == 0xFA) {
            prim = w1;
        } else if (op == 0xFC) {
            combine[0] = w0, combine[1] = w1;
        } else if (draws_triangles(op, s2dex)) {
            const bool body = is_body();
            if (body && before == 0 && sync != 0) modes.emplace_back(before = sync, kCutout);
            if (!body && before != 0) {
                // (Without a place to set it back at, it is left as it is.)
                if (sync != 0) modes.emplace_back(sync, mode & kModeBits);
                else modes.pop_back();
                before = 0;
            }
            sync = 0;
        }
    });
    for (const auto& [at, which] : modes) {
        for (const auto& [address, word] : {std::pair{at, kSetMode}, std::pair{at + 4, which}}) {
            undo.push_back({address, rd32(rdram, address), word});
            wr32(rdram, address, word);
        }
    }
}
