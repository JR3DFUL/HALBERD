// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: [enhancements] remove_black_border.
//
// Kirby 64 never draws the outer 10 pixels of its 320x240 frame (its
// scissor is 10..310 x 10..230, frame_margins.cpp), so the picture has a
// black frame inside the framebuffer itself. RT64's own removeBlackBorders
// only drops borders the VI makes, and RT64 has no crop for the presented
// picture, so the frame is taken out in two steps. Here, every draw of a
// task aimed at the 320-wide screen is scaled by 16/15, which puts the old
// 10..310 columns on the whole width and fills the rows above; and the
// picture RT64 shows is cut to the top 228 rows (rt64_context.cpp, through
// the VI registers it is given), since the game's framebuffers are only
// 230 rows tall, one straight after the other: nothing may be drawn below
// row 230, which is the next framebuffer, or game data after the last one.
//
// What is scaled: viewports (F3DEX2 G_MOVEMEM G_MV_VIEWPORT), scissors,
// fill rectangles, texture rectangles (E4/E5 with their E1/F1 halves:
// position and size scaled, texel steps divided, cut at the frame's
// left/top edge with the texture coordinates moved on), and S2DEX2 objects:
// rectangles (uObjSprite), the 2D matrix that places sprites (uObjMtx /
// uObjSubMtx) and scaled backgrounds (uObjScaleBg). G_BG_COPY is a 1:1
// copy that cannot scale: with this on, fix_bg_copy first turns every one
// into copy-mode texture rectangles, which are then scaled here.
//
// The depth buffer is moved. Kirby places its depth buffer 10 rows before
// D_8012EB00 (ovl2 func_800F6AD4 and others: `zBuffer = D_8012EB00 - 0x1900`), so the
// rows it never draws hold live variables (gKirbyState, the collision
// lists); RT64 writes depth back to RDRAM, so depth drawn in those rows
// would overwrite them. The copies point the depth image (and the colour
// image the game clears it through) at a buffer of HALBERD's own instead.
//
// Game memory is never written. ultramodern tells the game its RSP task is
// done before RT64 reads it (events.cpp, sp_complete before send_dl), so
// the game may already be reusing that memory: a change made in place,
// even one put back afterwards, can land in its new data. Instead the
// display list is walked like the RSP would, and each list that needs a
// change is copied, with every list on the way to it (their calls pointed
// at the copies), into HALBERD's scratch area above the game's 8 MB; the
// structures a changed command points to are copied too. RT64 is then
// given the copy of the task's list. Lists that need nothing (3D models,
// most of a frame) are used where they are.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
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
inline uint16_t rd16(const uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<const uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}
inline void wr16(uint8_t* rdram, uint32_t a, uint16_t v) {
    *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2)) = v;
}

// Physical. Below frame_margins.cpp's list (0x00EFF000) and fix_bg_copy's
// ring (0x00F00000); RT64 has read everything by the time send_dl returns,
// so each task starts the area over.
constexpr uint32_t kCopyBase = 0x00B00000;
constexpr uint32_t kCopyEnd = 0x00D48000;  // (then the visitors' models, kirby_draw.hpp; from 0x00DE8000 more room for a level's files, co-op's shows.inc)
constexpr uint32_t kLimit = 0x01000000;  // lists and structures past this are not followed
constexpr uint32_t kDepth = 0x00A00000;   // 320 x 240 x 16-bit depth buffer, physical

constexpr double kScale = 16.0 / 15.0;
constexpr double kCenterX = 160.0 * 4.0;      // 10.2 fixed point; stays put
constexpr double kCenterY = 120.0 * 4.0;      // the old picture's centre row...
constexpr double kCenterYTo = 0.5 * halberd::kBorderCropRows * 4.0;  // ...lands mid-way down what is shown
constexpr int kMaxX = 320 * 4;
constexpr int kMaxY = 230 * 4;  // the game's framebuffers end there

// F3DEX2 / S2DEX2 numbering.
constexpr uint8_t kOpNoop = 0x00;
constexpr uint8_t kOpObjRectangle = 0x01;                                    // S2DEX2
constexpr uint8_t kOpBranchZ = 0x04;                                         // F3DEX2
constexpr uint8_t kOpLdtxRect = 0x07;                                        // S2DEX2
constexpr uint8_t kOpBg1Cyc = 0x09;                                          // S2DEX2
constexpr uint8_t kOpMoveWord = 0xDB, kOpMoveMem = 0xDC, kOpLoadUcode = 0xDD, kOpDl = 0xDE, kOpEndDl = 0xDF;
constexpr uint8_t kOpRdpHalf1 = 0xE1, kOpSetOtherModeH = 0xE3, kOpTexRect = 0xE4, kOpTexRectFlip = 0xE5;
constexpr uint8_t kOpSetScissor = 0xED, kOpRdpSetOtherMode = 0xEF, kOpRdpHalf2 = 0xF1, kOpFillRect = 0xF6;
constexpr uint8_t kOpSetZImg = 0xFE, kOpSetCImg = 0xFF;
constexpr uint32_t kMvViewport = 8;

double tx(double v) { return kCenterX + (v - kCenterX) * kScale; }
double ty(double v) { return kCenterYTo + (v - kCenterY) * kScale; }
int rx(double v) { return static_cast<int>(std::lround(tx(v))); }
int ry(double v) { return static_cast<int>(std::lround(ty(v))); }
uint16_t s16_bits(double v) {
    return uint16_t(int16_t(std::clamp<long>(std::lround(v), -32768L, 32767L)));
}
uint16_t u16_scaled(uint16_t v, double by) {
    return uint16_t(std::clamp<long>(std::lround(v * by), 1L, 65535L));
}

// One visit of a display list: by the task, a G_DL call or branch, or a
// taken G_BRANCH_Z.
struct Frame {
    uint32_t start;   // the list in game memory (physical)
    uint32_t copy;    // its copy, 0 while it has none
    uint32_t bytes;   // how long it is, once copied
    int parent;       // the frame holding the command that led here, -1 for the task's list
    uint32_t link;    // that command's word holding this list's address (in the parent's list)
};

class Rewriter {
public:
    explicit Rewriter(uint8_t* rdram) : rdram_(rdram) {}

    bool failed() const { return failed_; }
    uint32_t root_copy() const { return frames_.empty() ? 0 : frames_[0].copy; }

    int add_frame(uint32_t start, int parent, uint32_t link) {
        frames_.push_back({start, 0, 0, parent, link});
        return static_cast<int>(frames_.size()) - 1;
    }

    // The address in frame f's copy of the command at `src` (copying the
    // frame first).
    uint32_t at(int f, uint32_t src) {
        if (!ensure(f)) return 0;
        if (src < frames_[f].start || src - frames_[f].start >= frames_[f].bytes) {  // not in that list: nothing is written there
            failed_ = true;
            return 0;
        }
        return frames_[f].copy + (src - frames_[f].start);
    }

    // A copy of the `bytes`-long structure at `src`: true in `fresh` the
    // first time, so it is changed once.
    uint32_t structure(uint32_t src, uint32_t bytes, bool& fresh) {
        fresh = false;
        if ((src & 3) != 0 || src + bytes > kLimit) {
            failed_ = true;
            return 0;
        }
        auto it = structs_.find(src);
        if (it != structs_.end()) return it->second;
        const uint32_t dst = alloc(bytes);
        if (dst == 0) return 0;
        std::memcpy(rdram_ + dst, rdram_ + src, bytes);  // whole words: the layout is kept
        structs_.emplace(src, dst);
        fresh = true;
        return dst;
    }

private:
    uint32_t alloc(uint32_t bytes) {
        cur_ = (cur_ + 7) & ~7u;
        if (cur_ + bytes > kCopyEnd) {
            failed_ = true;
            return 0;
        }
        const uint32_t a = cur_;
        cur_ += bytes;
        return a;
    }

    // A list ends after its G_ENDDL or a G_DL that does not return.
    uint32_t list_end(uint32_t start) const {
        for (uint32_t a = start, n = 0; a < kLimit && n < (1u << 16); a += 8, n++) {
            const uint32_t w0 = rd32(rdram_, a);
            const uint8_t op = uint8_t(w0 >> 24);
            a += halberd::ex_command_data(w0);
            if (op == kOpEndDl || (op == kOpDl && ((w0 >> 16) & 0xFF) != 0)) return a + 8;
        }
        return 0;
    }

    bool ensure(int f) {
        if (failed_) return false;
        if (frames_[f].copy != 0) return true;
        const uint32_t start = frames_[f].start;
        const uint32_t end = list_end(start);
        if (end == 0) {
            failed_ = true;
            return false;
        }
        const uint32_t copy = alloc(end - start);
        if (copy == 0) return false;
        std::memcpy(rdram_ + copy, rdram_ + start, end - start);
        frames_[f].copy = copy;
        frames_[f].bytes = end - start;
        const int parent = frames_[f].parent;
        if (parent >= 0) {
            const uint32_t link = at(parent, frames_[f].link);
            if (link == 0) return false;
            wr32(rdram_, link, copy);  // a physical address: segment 0
        }
        return true;
    }

    uint8_t* rdram_;
    uint32_t cur_ = kCopyBase;
    bool failed_ = false;
    std::vector<Frame> frames_;
    std::unordered_map<uint32_t, uint32_t> structs_;
};

class Zoom {
public:
    Zoom(uint8_t* rdram, Rewriter& rw) : rdram_(rdram), rw_(rw) {}

    void scissor(int f, uint32_t a, uint32_t w0, uint32_t w1) {
        const int ulx = std::clamp(rx((w0 >> 12) & 0xFFF), 0, kMaxX);
        const int uly = std::clamp(ry(w0 & 0xFFF), 0, kMaxY);
        const int lrx = std::clamp(rx((w1 >> 12) & 0xFFF), 0, kMaxX);
        const int lry = std::clamp(ry(w1 & 0xFFF), 0, kMaxY);
        put(f, a, (w0 & 0xFF000000) | (uint32_t(ulx) << 12) | uint32_t(uly),
            (w1 & 0xFF000000) | (uint32_t(lrx) << 12) | uint32_t(lry));
    }

    // In fill and copy modes the lower-right pixel is drawn (inclusive):
    // scale the edge after it.
    void fill_rect(int f, uint32_t a, uint32_t w0, uint32_t w1, bool inclusive) {
        const int in = inclusive ? 4 : 0;
        const int ulx = std::max(rx((w1 >> 12) & 0xFFF), 0);
        const int uly = std::max(ry(w1 & 0xFFF), 0);
        // Nothing past the frame: RT64 sizes framebuffers by what is drawn
        // and writes them back to RDRAM that big.
        const int lrx = std::min(rx(((w0 >> 12) & 0xFFF) + in) - in, kMaxX - in);
        const int lry = std::min(ry((w0 & 0xFFF) + in) - in, kMaxY - in);
        if (lrx < ulx || lry < uly) {
            put(f, a, uint32_t(kOpNoop) << 24, 0);  // all of it is outside the frame now
            return;
        }
        put(f, a, (w0 & 0xFF000000) | (uint32_t(lrx) << 12) | uint32_t(lry),
            (w1 & 0xFF000000) | (uint32_t(ulx) << 12) | uint32_t(uly));
    }

    // E4/E5 at `a`, with RDPHALF_1 (s, t) and RDPHALF_2 (dsdx, dtdy) after it.
    void tex_rect(int f, uint32_t a, uint32_t w0, uint32_t w1, bool flip, bool copy) {
        const uint32_t h1 = rd32(rdram_, a + 12);
        const uint32_t h2 = rd32(rdram_, a + 20);
        const int in = copy ? 4 : 0;
        int ulx = rx((w1 >> 12) & 0xFFF);
        int uly = ry(w1 & 0xFFF);
        const int lrx = std::min(rx(((w0 >> 12) & 0xFFF) + in) - in, kMaxX - in);
        const int lry = std::min(ry((w0 & 0xFFF) + in) - in, kMaxY - in);
        if (lrx < std::max(ulx, 0) || lry < std::max(uly, 0)) {
            put(f, a, uint32_t(kOpNoop) << 24, 0);
            return;
        }
        const double dsdx = int16_t(h2 >> 16) / kScale;
        const double dtdy = int16_t(h2 & 0xFFFF) / kScale;
        double s = int16_t(h1 >> 16);
        double t = int16_t(h1 & 0xFFFF);
        // Cut at the frame's left / top edge: the first texel moves on by the
        // pixels cut (s10.5 texels; s5.10 steps per pixel, four texels per
        // clock in copy mode).
        const double step_s = copy ? dsdx / 4.0 : dsdx;
        if (ulx < 0) {
            (flip ? t : s) += (-ulx / 4.0) * (flip ? dtdy : step_s) / 32.0;
            ulx = 0;
        }
        if (uly < 0) {
            (flip ? s : t) += (-uly / 4.0) * (flip ? step_s : dtdy) / 32.0;
            uly = 0;
        }
        put(f, a, (w0 & 0xFF000000) | (uint32_t(lrx) << 12) | uint32_t(lry),
            (w1 & 0xFF000000) | (uint32_t(ulx) << 12) | uint32_t(uly));
        put(f, a + 8, rd32(rdram_, a + 8), (uint32_t(s16_bits(s)) << 16) | s16_bits(t));
        put(f, a + 16, rd32(rdram_, a + 16), (uint32_t(s16_bits(dsdx)) << 16) | s16_bits(dtdy));
    }

    // Vp: s16 vscale[4], vtrans[4], in quarter pixels.
    void viewport(int f, uint32_t a, uint32_t w0, uint32_t vp) {
        bool fresh = false;
        const uint32_t c = rw_.structure(vp, 16, fresh);
        if (c == 0) return;
        if (fresh) {
            wr16(rdram_, c + 0, s16_bits(int16_t(rd16(rdram_, c + 0)) * kScale));
            wr16(rdram_, c + 2, s16_bits(int16_t(rd16(rdram_, c + 2)) * kScale));
            wr16(rdram_, c + 8, s16_bits(rx(int16_t(rd16(rdram_, c + 8)))));
            wr16(rdram_, c + 10, s16_bits(ry(int16_t(rd16(rdram_, c + 10)))));
        }
        put(f, a, w0, c);
    }

    // uObjSprite at `offset` in the `bytes`-long structure the command
    // points to: objX s10.2 @0, scaleW u5.10 @2, objY @8, scaleH @10.
    void rectangle(int f, uint32_t a, uint32_t w0, uint32_t src, uint32_t bytes, uint32_t offset) {
        bool fresh = false;
        const uint32_t c = rw_.structure(src, bytes, fresh);
        if (c == 0) return;
        if (fresh) {
            const uint32_t sp = c + offset;
            const int x = rx(int16_t(rd16(rdram_, sp + 0)));
            const int y = ry(int16_t(rd16(rdram_, sp + 8)));
            const uint16_t scale_w = u16_scaled(rd16(rdram_, sp + 2), 1.0 / kScale);
            const uint16_t scale_h = u16_scaled(rd16(rdram_, sp + 10), 1.0 / kScale);
            wr16(rdram_, sp + 0, s16_bits(x));
            wr16(rdram_, sp + 8, s16_bits(y));
            wr16(rdram_, sp + 2, scale_w);
            wr16(rdram_, sp + 10, scale_h);
            // On screen the rectangle is imageW (u10.5) * 1024 / scaleW pixels
            // wide: cut the image where it would leave the framebuffer.
            const double room_w = (kMaxX - x) / 4.0, room_h = (kMaxY - y) / 4.0;
            const double max_w = room_w * scale_w / 1024.0 * 32.0, max_h = room_h * scale_h / 1024.0 * 32.0;
            if (rd16(rdram_, sp + 4) > max_w) wr16(rdram_, sp + 4, uint16_t(std::max(0.0, std::floor(max_w))));
            if (rd16(rdram_, sp + 12) > max_h) wr16(rdram_, sp + 12, uint16_t(std::max(0.0, std::floor(max_h))));
        }
        put(f, a, w0, c);
    }

    // uObjMtx: s32 A, B, C, D (s15.16), then the uObjSubMtx part: X, Y
    // (s10.2), BaseScaleX/Y (u5.10). Sprites are placed by A-D and X/Y;
    // rotated rectangles at X + objX / BaseScale.
    void matrix(int f, uint32_t a, uint32_t w0, uint32_t src, bool full) {
        bool fresh = false;
        const uint32_t c = rw_.structure(src, full ? 24 : 8, fresh);
        if (c == 0) return;
        if (fresh) {
            uint32_t m = c;
            if (full) {
                for (uint32_t i = 0; i < 4; i++) {
                    const double v = int32_t(rd32(rdram_, m + 4 * i)) * kScale;
                    wr32(rdram_, m + 4 * i,
                         uint32_t(int32_t(std::clamp<long long>(std::llround(v), -2147483647LL, 2147483647LL))));
                }
                m += 16;
            }
            wr16(rdram_, m + 0, s16_bits(rx(int16_t(rd16(rdram_, m + 0)))));
            wr16(rdram_, m + 2, s16_bits(ry(int16_t(rd16(rdram_, m + 2)))));
            wr16(rdram_, m + 4, u16_scaled(rd16(rdram_, m + 4), 1.0 / kScale));
            wr16(rdram_, m + 6, u16_scaled(rd16(rdram_, m + 6), 1.0 / kScale));
        }
        put(f, a, w0, c);
    }

    // uObjScaleBg: frameX s10.2 @4, frameW u10.2 @6, frameY @12, frameH @14,
    // scaleW / scaleH u5.10 @0x1C / 0x1E.
    void scaled_bg(int f, uint32_t a, uint32_t w0, uint32_t src) {
        bool fresh = false;
        const uint32_t c = rw_.structure(src, 40, fresh);
        if (c == 0) return;
        if (fresh) {
            const int fx = rx(int16_t(rd16(rdram_, c + 4)));
            const int fy = ry(int16_t(rd16(rdram_, c + 12)));
            // The frame ends inside the framebuffer (the image is cut there).
            const long fw = std::min<long>(std::lround(rd16(rdram_, c + 6) * kScale), kMaxX - fx);
            const long fh = std::min<long>(std::lround(rd16(rdram_, c + 14) * kScale), kMaxY - fy);
            wr16(rdram_, c + 4, s16_bits(fx));
            wr16(rdram_, c + 12, s16_bits(fy));
            wr16(rdram_, c + 6, uint16_t(std::max(fw, 0L)));
            wr16(rdram_, c + 14, uint16_t(std::max(fh, 0L)));
            wr16(rdram_, c + 0x1C, u16_scaled(rd16(rdram_, c + 0x1C), 1.0 / kScale));
            wr16(rdram_, c + 0x1E, u16_scaled(rd16(rdram_, c + 0x1E), 1.0 / kScale));
        }
        put(f, a, w0, c);
    }

    // The same command with another address.
    void retarget(int f, uint32_t a, uint32_t w0, uint32_t address) { put(f, a, w0, address); }

private:
    // Writes a command into frame f's copy.
    void put(int f, uint32_t src, uint32_t w0, uint32_t w1) {
        const uint32_t dst = rw_.at(f, src);
        if (dst == 0) return;
        wr32(rdram_, dst, w0);
        wr32(rdram_, dst + 4, w1);
    }

    uint8_t* rdram_;
    Rewriter& rw_;
};

// The game's depth buffer, as last set (a task clears it before setting it).
uint32_t g_game_depth = 0;

} // namespace

uint32_t halberd::border_zoom(uint8_t* rdram, uint32_t dl, uint32_t ucode_data) {
    if (!settings().remove_black_border) {
        return 0;
    }
    Rewriter rw{rdram};
    Zoom z{rdram, rw};
    uint32_t seg[16] = {};
    struct Return {
        int frame;
        uint32_t pc;
    };
    Return stack[32];
    int sp = 0;
    uint32_t pc = dl & 0x00FFFFF8;
    int f = rw.add_frame(pc, -1, 0);
    bool s2dex = ucode_is_s2dex(rdram, ucode_data);
    uint32_t half1 = 0;
    uint32_t half1_at = 0;
    bool screen = true;   // the colour image is the 320-wide frame
    uint32_t cycle = 0;   // othermode H cycle type: 0 1CYC, 1 2CYC, 2 COPY, 3 FILL
    auto resolve = [&](uint32_t a) { return (seg[(a >> 24) & 0xF] + (a & 0x00FFFFFF)) & 0x00FFFFFF; };
    auto next_op = [&](uint32_t a) { return uint8_t(rd32(rdram, a) >> 24); };

    for (int n = 0; n < (1 << 20) && !rw.failed(); n++) {
        const uint32_t here = pc;
        const uint32_t w0 = rd32(rdram, pc), w1 = rd32(rdram, pc + 4);
        const uint8_t op = static_cast<uint8_t>(w0 >> 24);
        pc += 8 + halberd::ex_command_data(w0);
        if (s2dex) {
            bool handled = true;
            switch (op) {
                case kOpObjRectangle: if (screen) z.rectangle(f, here, w0, resolve(w1), 24, 0); break;
                case kOpLdtxRect: if (screen) z.rectangle(f, here, w0, resolve(w1), 48, 0x18); break;
                case kOpBg1Cyc: if (screen) z.scaled_bg(f, here, w0, resolve(w1)); break;
                case kOpMoveMem: {
                    const uint32_t idx = (w0 >> 16) & 0xFF;
                    if (screen && (idx == 0 || idx == 2)) z.matrix(f, here, w0, resolve(w1), idx == 0);
                    break;
                }
                default: handled = false; break;
            }
            if (handled) continue;
        }
        switch (op) {
            case kOpMoveMem:
                if (!s2dex && (w0 & 0xFF) == kMvViewport && screen) z.viewport(f, here, w0, resolve(w1));
                break;
            case kOpSetZImg:
                g_game_depth = resolve(w1);
                z.retarget(f, here, w0, kDepth);
                break;
            case kOpSetCImg:
                screen = (w0 & 0xFFF) + 1 == 320;
                if (screen && g_game_depth != 0 && resolve(w1) == g_game_depth) {
                    z.retarget(f, here, w0, kDepth);  // clearing the depth buffer
                }
                break;
            case kOpSetScissor:
                if (screen) z.scissor(f, here, w0, w1);
                break;
            case kOpFillRect:
                if (screen) z.fill_rect(f, here, w0, w1, cycle >= 2);
                break;
            case kOpTexRect:
            case kOpTexRectFlip:
                // A texture rectangle is followed by its two halves; in S2DEX2
                // 0xE4 is also G_RDPHALF_0 of a G_SELECT_DL.
                if (next_op(pc) == kOpRdpHalf1 && next_op(pc + 8) == kOpRdpHalf2) {
                    if (screen) z.tex_rect(f, here, w0, w1, op == kOpTexRectFlip, cycle == 2);
                    pc += 16;
                }
                break;
            case kOpSetOtherModeH: {
                const uint32_t len = (w0 & 0xFF) + 1;
                const uint32_t shift = 32 - ((w0 >> 8) & 0xFF) - len;
                if (shift <= 20 && shift + len >= 22) cycle = (w1 >> 20) & 3;
                break;
            }
            case kOpRdpSetOtherMode:
                cycle = (w0 >> 20) & 3;
                break;
            case kOpMoveWord:
                if (((w0 >> 16) & 0xFF) == 0x06) seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1 & 0x00FFFFFF;
                break;
            case kOpRdpHalf1:
                half1 = w1;
                half1_at = here;
                break;
            case kOpLoadUcode:
                s2dex = ucode_is_s2dex(rdram, half1);
                break;
            case kOpBranchZ:
                // RT64 is set to always take depth branches (f3dex.forceBranch).
                if (!s2dex) {
                    const uint32_t target = resolve(half1) & 0x00FFFFF8;
                    if (target >= kLimit) goto done;
                    f = rw.add_frame(target, f, half1_at + 4);
                    pc = target;
                }
                break;
            case kOpDl: {
                // Also HALBERD's own lists (fix_bg_copy's copies are scaled here).
                const uint32_t target = resolve(w1) & 0x00FFFFF8;
                if (target >= kLimit) break;
                if (((w0 >> 16) & 0xFF) == 0) {
                    if (sp == 32) goto done;
                    stack[sp++] = {f, pc};
                }
                f = rw.add_frame(target, f, here + 4);
                pc = target;
                break;
            }
            case kOpEndDl:
                if (sp == 0) goto done;
                sp--;
                f = stack[sp].frame;
                pc = stack[sp].pc;
                break;
            default:
                break;
        }
    }
done:
    if (rw.failed()) {
        static bool told = false;
        if (!told) {
            told = true;
            fprintf(stderr, "[halberd] remove_black_border: a frame's lists did not fit; drawn as they are\n");
        }
        return 0;
    }
    return rw.root_copy();
}
