// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: repaint the frame's black margins after RT64 recreates its
// render targets.
//
// Kirby 64 never draws the outer 10 pixels of its 320x240 frame: every frame
// starts with reset_rdp_settings() (src/main/rdp_reset.c), whose scissor is
// 10..310 x 10..230, and every camera clamps its scissor to the
// renderCameraScissor* margins, which are 10 in .data and never changed. The
// margins are made black once, when a scene starts and the CPU fills its
// framebuffers with 0x0001 (ovl6 func_80154C64_ovl6, ovl2, ovl4...), and stay
// black in RDRAM from then on.
//
// RT64 keeps framebuffers as GPU render targets. When the window changes
// size, or a user setting discards framebuffers, it destroys them and makes
// new ones (WorkloadQueue::threadConfigurationUpdate), whose contents are
// undefined, and nothing in the game repaints the margins until its next
// scene start. With aspect_ratio = "expand" the new targets are also wider,
// so the stale or uninitialised texels show as strips beside the picture.
//
// So after such an event the RT64 context asks for a few frames to have
// their margins cleared: fix_frame_margins() replaces the first command of
// the task with a G_DL into a host-built list that sets the frame's colour
// image (the game's own SETCIMG to segment 0x0F, resolved), fills the four
// margin bands with the game's own clear value in fill mode, and then runs
// the replaced command. The game's frame starts by resetting the RDP state
// (segment, depth image, resetRDPDisplayList, scissor) right after, and on
// hardware those pixels are black at that point anyway, so this changes
// nothing the game can observe.

#include <cstdint>

#include "halberd.hpp"

namespace {

inline uint32_t rd32(const uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline void wr32(uint8_t* rdram, uint32_t a, uint32_t v) {
    *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)) = v;
}

constexpr uint8_t kOpMoveWord = 0xDB, kOpDl = 0xDE, kOpEndDl = 0xDF, kOpRdpHalf1 = 0xE1;
constexpr uint8_t kOpSetOtherModeH = 0xE3, kOpPipeSync = 0xE7, kOpSetScissor = 0xED;
constexpr uint8_t kOpFillRect = 0xF6, kOpSetFillColor = 0xF7, kOpSetCImg = 0xFF;

constexpr uint32_t kWidth = 320, kHeight = 240, kMargin = 10;
constexpr uint32_t kBlack16 = 0x00010001;  // RGBA5551 0x0001 twice, the game's own clear value

// Generated lists: physical RDRAM just below the G_BG_COPY ring
// (s2dex_bg_copy.cpp, 0x00F00000), above the 8 MB the game sees.
constexpr uint32_t kListBase = 0x00EFF000;
constexpr uint32_t kListBytes = 0x100;
constexpr uint32_t kListCount = 8;
uint32_t g_list = 0;

uint32_t fill_rect(uint32_t ulx, uint32_t uly, uint32_t lrx, uint32_t lry, uint32_t& w1) {
    w1 = ((ulx << 2) << 12) | (uly << 2);
    return (uint32_t(kOpFillRect) << 24) | ((lrx << 2) << 12) | (lry << 2);
}

} // namespace

bool halberd::fix_frame_margins(uint8_t* rdram, uint32_t dl) {
    dl &= 0x00FFFFF8;
    const uint32_t first_w0 = rd32(rdram, dl), first_w1 = rd32(rdram, dl + 4);
    const uint8_t first_op = first_w0 >> 24;
    // Only a command that can run on its own from another list: not the end
    // of the list, and not the first half of a two-command sequence.
    if (first_op == kOpEndDl || first_op == kOpRdpHalf1) {
        return false;
    }

    // Find the frame's colour image: the first SETCIMG to segment 0x0F.
    uint32_t seg[16] = {};
    uint32_t stack[16];
    int sp = 0;
    uint32_t pc = dl;
    uint32_t cimg_w0 = 0, cimg_addr = 0;
    for (int n = 0; n < 4096 && cimg_addr == 0; n++) {
        const uint32_t w0 = rd32(rdram, pc), w1 = rd32(rdram, pc + 4);
        pc += 8;
        switch (w0 >> 24) {
            case kOpMoveWord:
                if (((w0 >> 16) & 0xFF) == 0x06) seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1 & 0x00FFFFFF;
                break;
            case kOpDl: {
                const uint32_t target = (seg[(w1 >> 24) & 0xF] + (w1 & 0x00FFFFFF)) & 0x00FFFFF8;
                if (!halberd::game_ram(target)) break;
                if (((w0 >> 16) & 0xFF) == 0) {
                    if (sp == 16) return false;
                    stack[sp++] = pc;
                }
                pc = target;
                break;
            }
            case kOpEndDl:
                if (sp == 0) return false;
                pc = stack[--sp];
                break;
            case kOpSetCImg:
                if ((w1 >> 24) == 0x0F) {
                    cimg_w0 = w0;
                    cimg_addr = (seg[0xF] + (w1 & 0x00FFFFFF)) & 0x00FFFFFF;
                }
                break;
            default:
                break;
        }
    }
    // RGBA16, 320 wide: the only frame format Kirby 64 uses.
    const uint32_t fmt = (cimg_w0 >> 21) & 7, siz = (cimg_w0 >> 19) & 3, width = (cimg_w0 & 0xFFF) + 1;
    if (cimg_addr == 0 || cimg_addr >= 0x00800000 || fmt != 0 || siz != 2 || width != kWidth) {
        return false;
    }

    const uint32_t base = kListBase + (g_list++ % kListCount) * kListBytes;
    uint32_t at = base;
    auto cmd = [&](uint32_t w0, uint32_t w1) {
        wr32(rdram, at, w0);
        wr32(rdram, at + 4, w1);
        at += 8;
    };
    uint32_t w1 = 0;
    cmd(uint32_t(kOpPipeSync) << 24, 0);
    cmd(cimg_w0, cimg_addr);
    cmd((uint32_t(kOpSetOtherModeH) << 24) | 0x0A01, 3u << 20);  // cycle type FILL
    cmd(uint32_t(kOpSetScissor) << 24, ((kWidth << 2) << 12) | (kHeight << 2));
    cmd(uint32_t(kOpSetFillColor) << 24, kBlack16);
    // Fill rectangles include their lower-right edge.
    const uint32_t l = kMargin, r = kWidth - kMargin, t = kMargin, b = kHeight - kMargin;
    uint32_t w0 = fill_rect(0, 0, kWidth - 1, t - 1, w1);   cmd(w0, w1);  // top
    w0 = fill_rect(0, b, kWidth - 1, kHeight - 1, w1);      cmd(w0, w1);  // bottom
    w0 = fill_rect(0, t, l - 1, b - 1, w1);                  cmd(w0, w1);  // left
    w0 = fill_rect(r, t, kWidth - 1, b - 1, w1);             cmd(w0, w1);  // right
    cmd(uint32_t(kOpPipeSync) << 24, 0);
    cmd(first_w0, first_w1);  // the command this list replaces
    cmd(uint32_t(kOpEndDl) << 24, 0);

    wr32(rdram, dl, uint32_t(kOpDl) << 24);  // G_DL, push
    wr32(rdram, dl + 4, base);
    return true;
}
