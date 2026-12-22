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
// Smooth Edges needs the same for cut-out pictures (soft_edges_apply). The
// N64 mixes such a picture's rim into what is behind it, by the texture's
// alpha, which goes from 0 to 1 over a texel; RT64 draws every pixel of that
// rim in full, so its outline is the texels' own stairs. The render modes
// that draw them (coverage times alpha) are set to blend by that alpha.
//
// Path tracing lights what is solid. The body of the cactus enemy is a disc of
// one colour that the game draws last, as if it were see-through: it is drawn
// as the bodies of other enemies are, a cut-out picture (solid_bodies_apply).

#include <cstdint>
#include <unordered_map>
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

// A render mode (othermode L) as drawn by triangles: solid, with depth, and
// its coverage times its alpha. The same blended by that alpha, or 0.
uint32_t softened(uint32_t mode, bool two_cycles) {
    constexpr uint32_t kZCmp = 0x10, kZUpd = 0x20, kZMode = 0xC00, kCvgXAlpha = 0x1000, kForceBl = 0x4000;
    if ((mode & (kZCmp | kZUpd | kCvgXAlpha)) != (kZCmp | kZUpd | kCvgXAlpha) || (mode & (kZMode | kForceBl)) != 0) return 0;
    // The last cycle's p, a, m, b: its colour by its alpha over what is there.
    const uint32_t shift = two_cycles ? 16 : 18;
    if ((mode >> shift & 0x3330) != 0x0010) return 0;
    return (mode & ~(3u << shift)) | kForceBl;
}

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
        undo.push_back({word_addr, word});
        wr32(rdram, word_addr, word & ~kTextFiltMask);
    }
}

void halberd::texture_filter_restore(uint8_t* rdram, const std::vector<FilterUndo>& undo) {
    for (const FilterUndo& u : undo) {
        wr32(rdram, u.address, u.word);
    }
}

void halberd::solid_bodies_apply(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, std::vector<FilterUndo>& undo) {
    undo.clear();
    constexpr uint32_t kSeeThrough = 0x005049D8, kCutout = 0x00553078;  // render modes: (AA_ZB_XLU_SURF, AA_ZB_TEX_EDGE)
    constexpr uint32_t kJob = 0x800DD710, kModelAt = 0x800DF4D0, kSlots = 0x70;  // by slot
    uint32_t mode_at = 0, prim = 0, combine[2] = {}, model = 0;
    walk(rdram, dl, ucode_data, [&](uint32_t here, uint8_t op, uint32_t w0, uint32_t w1, bool s2dex) {
        if (op == kOpMoveWord && (w0 & 0x00FFFFFF) == 0x060010) {
            model = w1 & 0x00FFFFFF;  // (an object's model is its segment 4)
        } else if (op == kOpSetOtherModeL || op == kOpRdpSetOtherMode) {
            const uint32_t len = (w0 & 0xFF) + 1, shift = 32 - ((w0 >> 8) & 0xFF) - len;
            if (op == kOpRdpSetOtherMode || shift + len == 32) mode_at = op == kOpRdpSetOtherMode || shift <= 3 ? here + 4 : 0;
        } else if (op == 0xFA) {
            prim = w1;
        } else if (op == 0xFC) {
            combine[0] = w0, combine[1] = w1;
        } else if (draws_triangles(op, s2dex) && mode_at != 0) {
            const uint32_t word = rd32(rdram, mode_at);
            if ((word & ~7u) != kSeeThrough || (prim & 0xFF) != 0xFF || combine[0] != kBodyCombine[0] || combine[1] != kBodyCombine[1]) return;
            for (uint32_t s = 0; s < kSlots; s++) {
                const uint32_t job = rd32(rdram, kJob + 4 * s);
                if ((rd32(rdram, kModelAt + 4 * s) & 0x00FFFFFF) != model || job < 0x17 || job > 0x19) continue;  // (enemies, bosses)
                undo.push_back({mode_at, word});
                wr32(rdram, mode_at, kCutout | (word & 7));
                break;
            }
        }
    });
}

void halberd::soft_edges_apply(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, std::vector<FilterUndo>& undo) {
    undo.clear();
    const Settings& s = settings();
    if (!s.effects || !s.smooth_edges.on) return;
    uint32_t current = 0;  // the address of the render mode in effect, 0 if none in this task
    bool two_cycles = false;
    walk(rdram, dl, ucode_data, [&](uint32_t here, uint8_t op, uint32_t w0, uint32_t w1, bool s2dex) {
        if (op == kOpSetOtherModeL || op == kOpSetOtherModeH) {
            const uint32_t len = (w0 & 0xFF) + 1;
            const uint32_t shift = 32 - ((w0 >> 8) & 0xFF) - len;
            if (op == kOpSetOtherModeL && shift + len == 32) current = shift <= 3 ? here + 4 : 0;
            if (op == kOpSetOtherModeH && shift <= 20 && shift + len >= 22) two_cycles = (w1 >> 20 & 3) == 1;
        } else if (op == kOpRdpSetOtherMode) {
            current = here + 4;
            two_cycles = (w0 >> 20 & 3) == 1;
        } else if (draws_triangles(op, s2dex) && current != 0) {
            const uint32_t word = rd32(rdram, current);
            if (const uint32_t soft = softened(word, two_cycles); soft != 0) {
                undo.push_back({current, word});
                wr32(rdram, current, soft);
            }
            current = 0;  // (looked at)
        }
    });
}
