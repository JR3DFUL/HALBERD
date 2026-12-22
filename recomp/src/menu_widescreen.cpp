// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the menus in widescreen.
//
// Kirby 64's menus are 3D scenes (planet select, the stage select's book
// and cast; RT64 widens their cameras) over 2D backdrops laid out for the
// 320-wide frame, all drawn with S2DEX2 G_BG_1CYC (ovl1 sprite.c
// func_800AD1A0, sprite kind 1):
//   title (ovl4_1)           one 304x220 CI8 picture over the whole frame,
//                            a checkerboard of 16-pixel squares round the logo
//   file select (ovl4_3)     one 304x220 CI8 cork board over the whole frame
//   stage select (ovl4_2)    a grid of 64x65 CI4 tiles, 63 pixels apart
//   Theater, Settings,       a 160x220 CI4 left half at x 10, and the same
//   Mini-Games... (ovl5)     picture flipped (imageFlip) as the right half
// RT64 stretches a rectangle that spans the scissor's width to the widened
// picture (the title's logo and the cork board came out stretched) and
// keeps every other one at 4:3 in the middle (the ovl5 menus stayed 4:3;
// beside the stage select's tiles its 3D scene showed through).
//
// So while a menu is shown in widescreen, before RT64 reads a task, each
// G_BG_1CYC whose picture reaches the scissor's left or right edge is
// replaced by a G_DL into a list of HALBERD's that draws, with RT64's
// extended GBI:
//   - the backdrop past that edge, out to the widened side: a strip of the
//     picture's own columns at the edge, repeated outward (`kLooks`: the
//     checkerboard and the tiles repeat whole periods, the noisy cork and
//     paper are mirrored at the edge), as texture rectangles that RT64
//     stretches (G_EX_ASPECT_STRETCH) with their texel steps grown by the
//     same factor, so the texels keep their size;
//   - then the game's own command, at 4:3 (G_EX_ASPECT_ADJUST), over them.
// Only the game's own picture is drawn, and it keeps every pixel it had.
// The list goes where the command was (as fix_bg_copy does), and the
// command is put back before the next task; border_zoom.cpp then scales the
// list like the game's own. Cutscenes are done the same way: their border
// is a menu backdrop, and their movie is kept at 4:3.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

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
inline uint8_t rd8(const uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}

// F3DEX2 / S2DEX2 numbering.
constexpr uint8_t kOpBg1Cyc = 0x09, kOpBgCopy = 0x0A;  // S2DEX2
constexpr uint8_t kOpMoveMem = 0xDC, kOpMoveWord = 0xDB, kOpLoadUcode = 0xDD, kOpDl = 0xDE, kOpEndDl = 0xDF;
constexpr uint8_t kOpRdpHalf1 = 0xE1, kOpTexRect = 0xE4, kOpLoadSync = 0xE6;
constexpr uint8_t kOpPipeSync = 0xE7, kOpTileSync = 0xE8, kOpSetScissor = 0xED, kOpRdpHalf2 = 0xF1;
constexpr uint8_t kOpSetTileSize = 0xF2, kOpLoadTile = 0xF4, kOpSetTile = 0xF5, kOpSetTImg = 0xFD;
constexpr uint8_t kOpSetCImg = 0xFF, kOpFillRect = 0xF6;
constexpr uint8_t kFmtCI = 2, kFmtI = 4, kSiz4b = 0, kSiz8b = 1;
constexpr uint8_t kLoadTile = 7, kRenderTile = 0;
constexpr uint32_t kTileMirror = 1, kTileClamp = 2;

// RT64's extended GBI (rt64_extended_gbi.h), on while the list runs.
constexpr uint32_t kExHook = 0xE0525464;     // G_SPNOOP, "RT" 0x64: RT64's hook
constexpr uint32_t kExEnable = 0x10000064;   // RT64_HOOK_OP_ENABLE, extended opcode 0x64
constexpr uint32_t kExDisable = 0x20000000;  // RT64_HOOK_OP_DISABLE
constexpr uint32_t kExSetRectAspect = 0x64000033;  // G_EX_SETRECTASPECT_V1
constexpr uint32_t kExPushOtherMode = 0x64000019, kExPopOtherMode = 0x6400001A;  // G_EX_PUSH/POPOTHERMODE_V1
constexpr uint32_t kSetTexFiltPoint = 0xE3001201;  // G_SETOTHERMODE_H, G_MDSFT_TEXTFILT (12, 2 bits): G_TF_POINT
constexpr uint32_t kAspectAuto = 0, kAspectStretch = 1, kAspectAdjust = 2;
constexpr uint32_t kExSetViewportAlign = 0x64000007, kOriginCenter = 0x200;  // G_EX_SETVIEWPORTALIGN_V1
constexpr uint32_t kExScissorAspect = 0x64000034;                            // G_EX_SETSCISSORASPECT_V1
constexpr uint32_t kExSetRectAlign = 0x64000006, kOriginNone = 0x800;        // G_EX_SETRECTALIGN_V1
constexpr uint32_t kCreditsState = 19;                                       // (and the ending's scenes before them)

// Lists: physical RDRAM above the game's 8 MB, between game_code.cpp's sky
// ring (to 0x00A3E000) and coop.cpp's ROM scratch and model copies (from
// 0x00A40000; a list there wrote over a partner's model in the stage
// select). RT64 reads them while send_dl runs, so one slot is enough.
constexpr uint32_t kListBase = 0x00A3E000;
constexpr uint32_t kSlotBytes = 0x2000;
constexpr uint32_t kSlotCount = 1;
uint32_t g_slot = 0;

// How a menu's backdrop goes on past the edge: `width` columns (a power of
// two) repeated with the picture's period (`wrap`), or mirrored at the
// edge; they are the columns at the edge, or from column `from` on when the
// edge's own are not plain backdrop. `rows` (a power of two, or 0 for the
// picture's own rows) repeats that many rows from `row0` too, for a
// picture whose edge columns are not all backdrop (the title's copyright
// line reaches them). `shuffle`: each mirrored pair of strips takes other
// rows, so a narrow strip of noise does not read as a pattern.
struct Look {
    uint32_t state;
    uint32_t width;
    bool wrap;
    uint32_t rows, row0;
    uint32_t from;
    bool shuffle;
};
constexpr Look kLooks[] = {
    {3, 32, true, 32, 0, 0, false},  // title: checkerboard, 32-pixel period both ways
    {5, 32, true, 32, 0, 0, false},  // (the title again after each demo)
    {7, 32, true, 32, 0, 0, false},
    {9, 32, true, 32, 0, 0, false},
    {10, 8, false, 128, 64, 290, true},  // file select: cork (the board's rim and
                                         // bevel leave plain cork only at 289-299)
    {12, 64, true, 0, 0, 0, false},  // stage select: the tile, repeated
};
// The pause screen's two bars behind "Continue" and "Try Again" (272x27 I4,
// each reaching one side of the frame): plain columns from kPauseBarLeft
// on (the bar at the left side) or kPauseBarRight (at the right).
constexpr uint32_t kPauseBarLeft = 32, kPauseBarRight = 200;
constexpr uint32_t kBgBytes = 40;  // uObjScaleBg_t
constexpr uint32_t kPauseBarW = 272, kPauseBarH = 27;
constexpr uint32_t kPauseObj = 0x800BE544;  // D_800BE544: the pause screen's object while paused
constexpr Look kDefaultLook = {0, 16, false, 0, 0, 0, false};  // ovl5's paper, plain for 24 pixels

// Game states that are a level being played (game.c game_tick): 15, the
// title's demos (4, 6, 8, func_800A3150), a boss battle (33) and the
// mini-games (29-32); 14 passes straight to 15.
bool level_state(uint32_t state) {
    return state == 4 || state == 6 || state == 8 || state == 14 || state == 15 || (state >= 29 && state <= 33);
}

// uObjScaleBg_t (gs2dex.h), byte offsets.
struct Bg {
    double imageX, imageY;           // texels (u10.5)
    uint32_t imageW, imageH;         // texels (u10.2)
    double frameX, frameY;           // pixels (s10.2)
    double frameW, frameH;           // pixels (u10.2)
    uint32_t imagePtr;
    uint8_t fmt, siz;
    uint16_t pal;
    bool flip;
    uint16_t scaleW, scaleH;         // u5.10
};

Bg read_bg(const uint8_t* rdram, uint32_t a) {
    Bg b;
    b.imageX = rd16(rdram, a + 0x00) / 32.0;
    b.imageW = rd16(rdram, a + 0x02) >> 2;
    b.frameX = int16_t(rd16(rdram, a + 0x04)) / 4.0;
    b.frameW = rd16(rdram, a + 0x06) / 4.0;
    b.imageY = rd16(rdram, a + 0x08) / 32.0;
    b.imageH = rd16(rdram, a + 0x0A) >> 2;
    b.frameY = int16_t(rd16(rdram, a + 0x0C)) / 4.0;
    b.frameH = rd16(rdram, a + 0x0E) / 4.0;
    b.imagePtr = rd32(rdram, a + 0x10);
    b.fmt = rd8(rdram, a + 0x16);
    b.siz = rd8(rdram, a + 0x17);
    b.pal = rd16(rdram, a + 0x18);
    b.flip = (rd16(rdram, a + 0x1A) & 1) != 0;
    b.scaleW = rd16(rdram, a + 0x1C);
    b.scaleH = rd16(rdram, a + 0x1E);
    return b;
}

struct Scissor {
    double ulx = 0, uly = 0, lrx = 320, lry = 240;
};

struct Emitter {
    uint8_t* rdram;
    uint32_t start, cur, end;
    bool overflow = false;
    void cmd(uint32_t w0, uint32_t w1) {
        if (cur + 8 > end) {
            overflow = true;
            return;
        }
        wr32(rdram, cur, w0);
        wr32(rdram, cur + 4, w1);
        cur += 8;
    }
    // `bytes` (a multiple of 8) at the slot's end, for what a command reads.
    uint32_t data(uint32_t bytes) {
        if (cur + bytes > end) {
            overflow = true;
            return start;
        }
        return end -= bytes;
    }
    void aspect(uint32_t a) {
        cmd(kExSetRectAspect, a);
    }
    // Rectangles from here on are drawn `x` quarter pixels to the right.
    void move(int x) {
        cmd(kExSetRectAlign, kOriginNone | (kOriginNone << 12));
        const uint32_t by = uint32_t(uint16_t(int16_t(x))) << 16;
        cmd(by, by);
    }
};

uint32_t log2_of(uint32_t v) {
    uint32_t n = 0;
    while ((1u << n) < v) n++;
    return n;
}
uint32_t s16(double v) {
    return uint16_t(int16_t(std::clamp<long>(std::lround(v), -32768L, 32767L)));
}

// A pause bar (its uObjScaleBg_t at `src`) on from `edge` to the side: the
// same command for a plain piece of it, four times as wide, which RT64
// stretches, so its rows are the bar's.
void extend_pause_bar(Emitter& e, uint32_t src, const Scissor& sc, bool left, double edge, double widen, uint32_t w0) {
    const double inner = 160.0 + (edge - 160.0) / widen;
    const uint32_t x0 = uint32_t(left ? sc.ulx : std::floor(inner)), x1 = uint32_t(left ? std::ceil(inner) : sc.lrx);
    if (x1 <= x0) return;
    const uint32_t bg = e.data(kBgBytes);
    if (e.overflow) return;
    for (uint32_t i = 0; i < kBgBytes; i += 4) wr32(e.rdram, bg + i, rd32(e.rdram, src + i));
    const uint32_t from = left ? kPauseBarLeft : kPauseBarRight;
    wr32(e.rdram, bg + 0x00, ((from * 32) << 16) | (kPauseBarW << 2));  // imageX, imageW
    wr32(e.rdram, bg + 0x04, ((x0 * 4) << 16) | ((x1 - x0) * 4));       // frameX, frameW
    wr32(e.rdram, bg + 0x1C, (0x100u << 16) | 0x400u);                  // scaleW, scaleH
    e.cmd(w0, bg);
}

// The backdrop past one edge of the picture `b` shows, at `edge` (a pixel
// of the 4:3 frame), out to the scissor's side, which RT64 stretches to the
// widened side: `widen` is the picture's widening.
void extend(Emitter& e, const Bg& b, const Look& look, const Scissor& sc, bool left, double edge, double widen, bool copy) {
    const uint32_t bits = 4u << b.siz;
    const uint32_t k = look.width;
    if (b.imageW < k || b.imageH == 0 || (b.siz == kSiz4b && (b.imageW & 1))) return;
    // Image column at a point x of the 4:3 frame, continued past the picture.
    const double c0 = b.flip ? b.imageX + b.frameX + b.frameW : b.imageX - b.frameX;
    const double dc = b.flip ? -1.0 : 1.0;
    const double at_edge = c0 + dc * edge;
    // The strip: `k` columns ending at the edge (a mirror turns there), or,
    // repeated with the picture's period, any `k` of them.
    // s_shift: the column strip-local s 0 stands for.
    double s_shift = look.from;
    if (!look.wrap) {
        const bool outward_lower = (left != b.flip);
        s_shift = outward_lower ? at_edge : at_edge - k;
    }
    long cs = look.from != 0 ? long(look.from) : std::lround(std::floor(s_shift));
    cs = std::clamp<long>(cs, 0, long(b.imageW) - long(k));
    if (b.siz == kSiz4b) cs &= ~1L;
    if (look.from == 0) s_shift = double(cs);
    // Rows: the picture's own (in TMEM-sized bands, clamped), or the first
    // `rows`, repeated.
    const uint32_t row_bytes = std::max<uint32_t>(8, (k * bits / 8 + 7) & ~7u);
    const uint32_t line = row_bytes / 8;
    const uint32_t tmem = b.fmt == kFmtCI ? 2048 : 4096;
    const uint32_t band_rows = tmem / row_bytes;
    if (look.rows > band_rows || look.row0 + look.rows > b.imageH) return;
    const double y0 = std::max(b.frameY, sc.uly), y1 = std::min(b.frameY + b.frameH, sc.lry);
    if (!(y1 > y0)) return;
    // The extension's x range in the stretched rectangle's coordinates
    // (x = 160 + (X - 160) / widen for a point X of the widened picture),
    // a quarter pixel under the picture so no seam shows.
    // RT64 covers whole pixels (FixedRect::left/right round up), so the
    // ends are whole pixels too, the inner one under the picture.
    const double inner = 160.0 + (edge - 160.0) / widen;
    const double ulx = left ? sc.ulx : std::floor(inner), lrx = left ? std::ceil(inner) : sc.lrx;
    if (!(lrx > ulx)) return;
    // s at the rectangle's left side, per pixel: the column of the point it
    // stands for in the widened picture.
    const double x_at = 160.0 + (ulx - 160.0) * widen;
    double s0 = c0 + dc * x_at - s_shift;
    const double dsdx = dc * widen;
    const double period = look.wrap ? double(k) : 2.0 * k;
    s0 -= std::floor(s0 / period) * period;

    const uint8_t load_siz = b.siz == kSiz4b ? kSiz8b : b.siz;
    const uint32_t load_w = b.siz == kSiz4b ? b.imageW / 2 : b.imageW;
    const uint32_t load_c0 = b.siz == kSiz4b ? uint32_t(cs) / 2 : uint32_t(cs);
    const uint32_t load_c1 = b.siz == kSiz4b ? (uint32_t(cs) + k) / 2 - 1 : uint32_t(cs) + k - 1;
    const uint32_t cms = (look.wrap ? 0 : kTileMirror), masks = log2_of(k);

    auto rect = [&](double x0, double x1, double top, double bottom, double s, double t) {
        const uint32_t qx0 = uint32_t(std::lround(x0 * 4)), qx1 = uint32_t(std::lround(x1 * 4));
        const uint32_t qy0 = uint32_t(std::lround(top * 4)), qy1 = uint32_t(std::lround(bottom * 4));
        e.cmd((uint32_t(kOpTexRect) << 24) | ((qx1 & 0xFFF) << 12) | (qy1 & 0xFFF),
              (uint32_t(kRenderTile) << 24) | ((qx0 & 0xFFF) << 12) | (qy0 & 0xFFF));
        e.cmd(uint32_t(kOpRdpHalf1) << 24, (s16(s * 32.0) << 16) | s16(t * 32.0));
        e.cmd(uint32_t(kOpRdpHalf2) << 24, (s16(dsdx * (copy ? 4096.0 : 1024.0)) << 16) | s16(1024.0));  // copy mode: 4 a clock
    };
    auto band = [&](uint32_t r0, uint32_t n, double top, double bottom, bool repeat_rows) {
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        e.cmd((uint32_t(kOpSetTImg) << 24) | (uint32_t(b.fmt & 7) << 21) | (uint32_t(load_siz) << 19) | (load_w - 1),
              b.imagePtr);
        e.cmd((uint32_t(kOpSetTile) << 24) | (uint32_t(b.fmt & 7) << 21) | (uint32_t(load_siz) << 19) | (line << 9),
              uint32_t(kLoadTile) << 24);
        e.cmd(uint32_t(kOpLoadSync) << 24, 0);
        e.cmd((uint32_t(kOpLoadTile) << 24) | ((load_c0 << 2) << 12) | (r0 << 2),
              (uint32_t(kLoadTile) << 24) | ((load_c1 << 2) << 12) | ((r0 + n - 1) << 2));
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        const uint32_t cmt = repeat_rows ? 0 : kTileClamp, maskt = repeat_rows ? log2_of(n) : 0;
        e.cmd((uint32_t(kOpSetTile) << 24) | (uint32_t(b.fmt & 7) << 21) | (uint32_t(b.siz) << 19) | (line << 9),
              (uint32_t(kRenderTile) << 24) | (uint32_t(b.pal & 0xF) << 20) | (cmt << 18) | (maskt << 14) |
                  (cms << 8) | (masks << 4));
        e.cmd((uint32_t(kOpSetTileSize) << 24), (uint32_t(kRenderTile) << 24) | (((k - 1) << 2) << 12) | ((n - 1) << 2));
        e.cmd(uint32_t(kOpTileSync) << 24, 0);
        // t at the top: the image row there, from the band's first.
        double t0 = b.imageY + (top - b.frameY) - r0;
        if (repeat_rows) t0 -= std::floor(t0 / n) * n;
        if (!look.shuffle) {
            rect(ulx, lrx, top, bottom, s0, t0);
            return;
        }
        // Pieces a mirrored pair wide, from the picture's edge outward, each
        // but the first rows further on (whole pixels: RT64 rounds up).
        const double piece = 2.0 * k / widen;
        for (int i = 0;; i++) {
            const double a = left ? inner - piece * (i + 1) : inner + piece * i;
            const double z = left ? inner - piece * i : inner + piece * (i + 1);
            // (the first reaches under the picture, like the whole strip)
            const double p0 = (!left && i == 0) ? ulx : std::max(ulx, std::ceil(a));
            const double p1 = (left && i == 0) ? lrx : std::min(lrx, std::ceil(z));
            if (p1 > p0) rect(p0, p1, top, bottom, s0 + (p0 - ulx) * dsdx, t0 + (i * 37) % n);
            if (left ? a <= ulx : z >= lrx) break;
        }
    };

    if (look.rows != 0) {
        band(look.row0, std::min(look.rows, b.imageH - std::min(look.row0, b.imageH)), y0, y1, true);
        return;
    }
    // Bands of whole image rows down the picture's height.
    double y = y0;
    while (y < y1 - 0.001) {
        const double row = b.imageY + (y - b.frameY);
        const uint32_t r0 = uint32_t(std::max(0.0, std::floor(row)));
        if (r0 >= b.imageH) break;
        const uint32_t n = std::min(band_rows, b.imageH - r0);
        const double bottom = std::min(y1, b.frameY + (r0 + n - b.imageY));
        if (!(bottom > y)) break;
        band(r0, n, y, bottom, false);
        y = bottom;
    }
}

const Look& look_for(uint32_t state) {
    for (const Look& l : kLooks) {
        if (l.state == state) return l;
    }
    return kDefaultLook;
}

// A picture's look is the one of the menu it was first drawn in. Menus set
// gGameState before their last frames are drawn (the file select's START
// sets 11, its Options and the rest 22-27, ovl4_3 func_80155C00_ovl4, while
// the board fades out), and a picture keeps its sides to the end. Pictures
// are told apart by place, size and first texels (overlays reuse memory).
struct Seen {
    uint32_t ptr, w, h;
    uint32_t head[4];
    const Look* look;
};
constexpr size_t kSeenMax = 32;
Seen g_seen[kSeenMax];
size_t g_seen_n = 0, g_seen_next = 0;

// nullptr: leave the picture as it is (one first drawn in a level).
const Look* look_of(const uint8_t* rdram, const Bg& b, uint32_t state) {
    Seen key{b.imagePtr, b.imageW, b.imageH, {}, nullptr};
    for (uint32_t i = 0; i < 4; i++) key.head[i] = rd32(rdram, b.imagePtr + 4 * i);
    for (size_t i = 0; i < g_seen_n; i++) {
        const Seen& s = g_seen[i];
        if (s.ptr == key.ptr && s.w == key.w && s.h == key.h && std::memcmp(s.head, key.head, sizeof key.head) == 0) {
            return s.look;
        }
    }
    key.look = level_state(state) ? nullptr : &look_for(state);
    g_seen[g_seen_next] = key;
    g_seen_next = (g_seen_next + 1) % kSeenMax;
    g_seen_n = std::max(g_seen_n, g_seen_next == 0 ? kSeenMax : g_seen_next);
    return key.look;
}

} // namespace


// The game's commands replaced by a G_DL into a list here, put back before
// the next task: some sit in lists the game builds once (a cutscene's
// viewport in a list of ovl1's data), which would keep pointing at this
// task's list. One the game has rewritten since is left alone.
struct Patched {
    uint32_t addr, w0, w1, list;
};
constexpr size_t kPatchedMax = 512;
static Patched g_patched[kPatchedMax];
static size_t g_patched_n = 0;

static void patch(uint8_t* rdram, uint32_t addr, uint32_t list) {
    if (g_patched_n == kPatchedMax) return;
    g_patched[g_patched_n++] = {addr, rd32(rdram, addr), rd32(rdram, addr + 4), list};
    wr32(rdram, addr, uint32_t(kOpDl) << 24);  // G_DL, push
    wr32(rdram, addr + 4, list);
}

static void unpatch(uint8_t* rdram) {
    for (size_t i = g_patched_n; i-- > 0;) {
        const Patched& p = g_patched[i];
        if (rd32(rdram, p.addr) == uint32_t(kOpDl) << 24 && rd32(rdram, p.addr + 4) == p.list) {
            wr32(rdram, p.addr, p.w0);
            wr32(rdram, p.addr + 4, p.w1);
        }
    }
    g_patched_n = 0;
}

void halberd::menu_widescreen(uint8_t* rdram, uint32_t dl, uint32_t ucode_data) {
    // Also in a level's state: a menu's picture fading out keeps its sides
    // (look_of: nothing first drawn in a level is touched).
    // A cutscene's movie stays 4:3 in the middle (its viewports and window
    // fills, below), and its 2D border (ovl6 func_80154938_ovl6, a
    // G_BG_COPY) is drawn like a menu's backdrop: at 4:3, its sides
    // continued.
    unpatch(rdram);
    const bool movie = cutscene_playing();
    if (!widescreen_now()) return;
    const double widen = widescreen_factor();
    if (!(widen > 1.001)) return;
    const uint32_t state = game_state();

    uint32_t seg[16] = {};
    uint32_t stack[32];
    int sp = 0;
    uint32_t pc = dl & 0x00FFFFF8;
    bool s2dex = ucode_is_s2dex(rdram, ucode_data);
    bool screen = true;
    uint32_t half1 = 0;
    Scissor sc;
    uint32_t sc_w0 = (uint32_t(kOpSetScissor) << 24) | (40u << 12) | 40u, sc_w1 = (1240u << 12) | 920u;
    const uint32_t slot = kListBase + (g_slot++ % kSlotCount) * kSlotBytes;
    Emitter e{rdram, slot, slot, slot + kSlotBytes};
    auto resolve = [&](uint32_t a) { return (seg[(a >> 24) & 0xF] + (a & 0x00FFFFFF)) & 0x00FFFFFF; };

    [&] {
        for (int n = 0; n < (1 << 20); n++) {
            const uint32_t here = pc;
            const uint32_t w0 = rd32(rdram, pc), w1 = rd32(rdram, pc + 4);
            const uint8_t op = uint8_t(w0 >> 24);
            pc += 8 + halberd::ex_command_data(w0);
            const bool copy = op == kOpBgCopy && movie;  // uObjBg: no scale (0x1C on is TMEM sizes)
            if (s2dex && (op == kOpBg1Cyc || copy)) {
                if (!screen) continue;
                Bg b = read_bg(rdram, resolve(w1));
                if (copy) b.scaleW = b.scaleH = 0x400;
                if (b.scaleW != 0x400 || b.scaleH != 0x400 || b.siz > 2 || (b.fmt == kFmtCI && b.siz > kSiz8b)) continue;
                const double x0 = std::max(b.frameX, sc.ulx), x1 = std::min(b.frameX + std::min(b.frameW, double(b.imageW)), sc.lrx);
                const bool left = x0 <= sc.ulx + 0.001 && x1 > x0, right = x1 >= sc.lrx - 0.001 && x1 > x0;
                if (!left && !right) continue;
                const bool pause_bar = b.fmt == kFmtI && b.siz == kSiz4b && b.imageW == kPauseBarW && b.imageH == kPauseBarH &&
                                       level_state(state) && int32_t(rd32(rdram, kPauseObj)) > 0;
                const Look* look = movie ? &kDefaultLook : pause_bar ? &kDefaultLook : look_of(rdram, b, state);
                if (look == nullptr) continue;
                const uint32_t list = e.cur;
                if (state == kCreditsState && !copy && !(left && right) && b.frameH < sc.lry - sc.uly) {
                    // A drawing at the side of the credits is no backdrop: it
                    // goes out to the widened side as it is.
                    const double out = left ? (sc.ulx - 160.0) * (widen - 1.0) : (sc.lrx - 160.0) * (widen - 1.0);
                    e.cmd(kExHook, kExEnable);
                    e.aspect(kAspectAdjust);
                    e.cmd(kExScissorAspect, kAspectStretch);  // (what it is cut at is the widened side too)
                    e.move(int(std::lround(out * 4.0)));
                    e.cmd(w0, w1);
                    e.move(0);
                    e.cmd(kExScissorAspect, kAspectAuto);
                    e.aspect(kAspectAuto);
                    e.cmd(kExHook, kExDisable);
                    e.cmd(uint32_t(kOpEndDl) << 24, 0);
                    if (e.overflow) return;
                    patch(rdram, here, list);
                    continue;
                }
                e.cmd(kExHook, kExEnable);
                e.aspect(kAspectStretch);
                // RT64 samples an unscaled rectangle on the game's own pixels
                // unless upscale_2d is "all": point sampling keeps the strips'
                // texels as sharp as the picture's.
                const bool sharp = settings().upscale_2d != Upscale2D::All;
                if (sharp) {
                    e.cmd(kExPushOtherMode, 0);
                    e.cmd(kSetTexFiltPoint, 0);
                }
                if (pause_bar) {
                    extend_pause_bar(e, resolve(w1), sc, left, left ? x0 : x1, widen, w0);
                } else {
                    if (left) extend(e, b, *look, sc, true, x0, widen, copy);
                    if (right) extend(e, b, *look, sc, false, x1, widen, copy);
                }
                if (sharp) e.cmd(kExPopOtherMode, 0);
                e.aspect(kAspectAdjust);
                e.cmd(w0, w1);  // the game's own, at 4:3
                e.aspect(kAspectAuto);
                e.cmd(kExHook, kExDisable);
                e.cmd(uint32_t(kOpEndDl) << 24, 0);
                if (e.overflow) return;
                patch(rdram, here, list);
                continue;
            }
            // A cutscene's 3D stays 4:3 in the middle: RT64 widens only a
            // viewport without an extended origin, and forgets the origin at
            // every full sync, so each viewport gets one.
            if (movie && !s2dex && op == kOpMoveMem && (w0 & 0xFF) == 0x08) {
                const uint32_t list = e.cur;
                e.cmd(kExHook, kExEnable);
                // gEXSetViewportAlign(G_EX_ORIGIN_CENTER, -160 px, 0): RT64
                // moves the viewport by the origin (half the frame), the
                // offset puts it back.
                e.cmd(kExSetViewportAlign, kOriginCenter);
                e.cmd(uint32_t(uint16_t(int16_t(-160 * 4))) << 16, 0);
                e.cmd(kExHook, kExDisable);
                e.cmd(w0, w1);
                e.cmd(uint32_t(kOpEndDl) << 24, 0);
                if (e.overflow) return;
                patch(rdram, here, list);
                continue;
            }
            // A cutscene's fill rectangle that only fills its scissor (the
            // movie window's black and its depth, ovl6) stays 4:3 with the
            // movie. RT64 turns a fill-mode rectangle into a clear and widens
            // one as wide as its framebuffer pair's scissors so far (the window
            // only: its depth image starts a new pair); one pixel of the same
            // fill first, at the same corner and under the whole frame's
            // scissor, widens those. A full-frame one (a fade) still covers
            // the sides.
            if (movie && op == kOpFillRect && screen && (sc.ulx > 10.0 || sc.lrx < 310.0)) {
                const uint32_t list = e.cur;
                e.cmd(uint32_t(kOpSetScissor) << 24 | (40u << 12) | 40u, (1240u << 12) | 920u);  // 10,10 - 310,230
                e.cmd((uint32_t(kOpFillRect) << 24) | (w1 & 0x00FFFFFF), w1);  // its upper-left pixel
                e.cmd(sc_w0, sc_w1);
                e.cmd(w0, w1);
                e.cmd(uint32_t(kOpEndDl) << 24, 0);
                if (e.overflow) return;
                patch(rdram, here, list);
                continue;
            }
            switch (op) {
                case kOpMoveWord:
                    if (((w0 >> 16) & 0xFF) == 0x06) seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1 & 0x00FFFFFF;
                    break;
                case kOpSetCImg:
                    screen = (w0 & 0xFFF) + 1 == 320;
                    break;
                case kOpSetScissor:
                    sc_w0 = w0;
                    sc_w1 = w1;
                    sc.ulx = ((w0 >> 12) & 0xFFF) / 4.0;
                    sc.uly = (w0 & 0xFFF) / 4.0;
                    sc.lrx = ((w1 >> 12) & 0xFFF) / 4.0;
                    sc.lry = (w1 & 0xFFF) / 4.0;
                    break;
                case kOpRdpHalf1:
                    half1 = w1;
                    break;
                case kOpLoadUcode:
                    s2dex = ucode_is_s2dex(rdram, half1);
                    break;
                case kOpTexRect:
                    // F3DEX2's texture rectangle carries two halves (in S2DEX2
                    // 0xE4 is also G_RDPHALF_0 of a G_SELECT_DL).
                    if (uint8_t(rd32(rdram, pc) >> 24) == kOpRdpHalf1 && uint8_t(rd32(rdram, pc + 8) >> 24) == kOpRdpHalf2) {
                        pc += 16;
                    }
                    break;
                case kOpDl: {
                    const uint32_t target = resolve(w1) & 0x00FFFFF8;
                    if (!halberd::game_ram(target)) break;  // HALBERD's own lists: nothing of the game's there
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
    }();
}
