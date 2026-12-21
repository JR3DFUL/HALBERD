// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: S2DEX2 G_BG_COPY for 4- and 8-bit images, done on the host.
//
// Why this exists. Kirby 64 draws the storybook border of its cutscenes
// (ovl6 func_80154938_ovl6: sprite kind 0, image bank 4 #1/#2, a 304x220
// CI8 picture with a 33-colour TLUT) with the S2DEX2 command G_BG_COPY.
// RT64's bgCopy (pinned rt64, src/gbi/rt64_gbi_s2dex.cpp) sets the tile line
// to imageW >> (2 + siz), which is only the TMEM row size for 16-bit
// images: for 8-bit ones it is four times too long (152 words instead of 38
// for this border), so every third row of each 3-row slice lands outside the
// texel half of TMEM and the border comes out as coloured vertical streaks.
// Its slice loop also drops the rows left over when imageH is not a multiple
// of the slice height, and it ignores imageX/imageY. RT64 must not be
// modified, so before RT64 interprets a task, send_dl() calls
// fix_bg_copy(): it walks the task's display list in RDRAM and replaces each
// S2DEX2 G_BG_COPY that RT64 would get wrong with a G_DL into a host-built
// list of plain RDP commands (SETTIMG / SETTILE / LOADTILE / SETTILESIZE /
// copy-mode TEXRECT) that draw the same picture the way the microcode does:
// TMEM-sized bands of whole image rows, loaded with LoadTile and copied 1:1.
//
// Scope: only G_BG_COPY with a 4- or 8-bit image, or a 16-bit one that
// scrolls (imageX/imageY != 0). Plain 16-bit copies (the in-level lives
// counter, ovl1_13 func_800BCEEC) stay with RT64, which draws them right
// and keeps its framebuffer fast path for them. 32-bit images cannot be
// copied by the RDP and are left alone. G_BG_1CYC is RT64's own port of the
// microcode's slicing and is not touched.
//
// Mechanics. The generated lists live in RDRAM above the 8 MB the game sees
// (osMemSize is 8 MB; librecomp keeps 0x80800000..0x80801000 for PI handles,
// patch data from 0x80801000, its heap from 0x81000000), in a ring of
// per-task slots at kScratchBase. RT64 reads display lists while send_dl()
// runs (processDisplayLists is synchronous), so a slot is free again once
// that call returns; the ring only adds slack. The patched command lives in
// the game's per-frame display-list buffer, which the game rewrites before
// it is submitted again; the RSP never writes display lists back, and
// neither does the game, so the 8-byte rewrite is invisible to it.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <unordered_map>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

// ---------------------------------------------------------------- RDRAM access
// N64Recomp keeps RDRAM as native-endian 32-bit words (byte address ^ 3).
inline uint32_t rd32(const uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<const uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline uint16_t rd16(const uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<const uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}
inline uint8_t rd8(const uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}
inline void wr32(uint8_t* rdram, uint32_t a, uint32_t v) {
    *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC)) = v;
}

// ---------------------------------------------------------------- GBI (F3DEX2 / S2DEX2 numbering)
constexpr uint8_t kOpBgCopy = 0x0A;      // S2DEX2 G_BG_COPY
constexpr uint8_t kOpMoveWord = 0xDB;    // G_MOVEWORD (index G_MW_SEGMENT = 6)
constexpr uint8_t kOpLoadUcode = 0xDD;   // G_LOAD_UCODE (data address in the preceding RDPHALF_1)
constexpr uint8_t kOpDl = 0xDE;          // G_DL
constexpr uint8_t kOpEndDl = 0xDF;       // G_ENDDL
constexpr uint8_t kOpRdpHalf1 = 0xE1;    // G_RDPHALF_1
constexpr uint8_t kOpRdpHalf2 = 0xF1;    // G_RDPHALF_2
constexpr uint8_t kOpTexRect = 0xE4;     // G_TEXRECT (S2DEX2: G_RDPHALF_0 followed by RDPHALF_1)
constexpr uint8_t kOpLoadSync = 0xE6;
constexpr uint8_t kOpPipeSync = 0xE7;
constexpr uint8_t kOpTileSync = 0xE8;
constexpr uint8_t kOpSetScissor = 0xED;
constexpr uint8_t kOpSetTileSize = 0xF2;
constexpr uint8_t kOpLoadTile = 0xF4;
constexpr uint8_t kOpSetTile = 0xF5;
constexpr uint8_t kOpSetTImg = 0xFD;

constexpr uint8_t kFmtCI = 2;
constexpr uint8_t kSiz4b = 0, kSiz8b = 1, kSiz16b = 2;
constexpr uint8_t kLoadTile = 7, kRenderTile = 0;

// uObjBg_t (gs2dex.h), byte offsets.
struct BgCopy {
    uint16_t imageX;   // 0x00 u10.5
    uint16_t imageW;   // 0x02 u10.2
    int16_t frameX;    // 0x04 s10.2
    uint16_t frameW;   // 0x06 u10.2
    uint16_t imageY;   // 0x08 u10.5
    uint16_t imageH;   // 0x0A u10.2
    int16_t frameY;    // 0x0C s10.2
    uint16_t frameH;   // 0x0E u10.2
    uint32_t imagePtr; // 0x10
    uint8_t imageFmt;  // 0x16
    uint8_t imageSiz;  // 0x17
    uint16_t imagePal; // 0x18
};

BgCopy read_bg(const uint8_t* rdram, uint32_t a) {
    BgCopy b;
    b.imageX = rd16(rdram, a + 0x00);
    b.imageW = rd16(rdram, a + 0x02);
    b.frameX = int16_t(rd16(rdram, a + 0x04));
    b.frameW = rd16(rdram, a + 0x06);
    b.imageY = rd16(rdram, a + 0x08);
    b.imageH = rd16(rdram, a + 0x0A);
    b.frameY = int16_t(rd16(rdram, a + 0x0C));
    b.frameH = rd16(rdram, a + 0x0E);
    b.imagePtr = rd32(rdram, a + 0x10);
    b.imageFmt = rd8(rdram, a + 0x16);
    b.imageSiz = rd8(rdram, a + 0x17);
    b.imagePal = rd16(rdram, a + 0x18);
    return b;
}

// ---------------------------------------------------------------- scratch ring
constexpr uint32_t kScratchBase = 0x00F00000;  // physical; 1 MB below librecomp's heap
constexpr uint32_t kSlotBytes = 0x10000;
constexpr uint32_t kSlotCount = 16;
uint32_t g_slot = 0;

struct Emitter {
    uint8_t* rdram;
    uint32_t start, cur, end;
    bool overflow = false;
    void cmd(uint32_t w0, uint32_t w1) {
        if (cur + 8 > end) { overflow = true; return; }
        wr32(rdram, cur, w0);
        wr32(rdram, cur + 4, w1);
        cur += 8;
    }
    bool room(uint32_t cmds) const { return cur + cmds * 8 + 8 <= end; }
};

uint32_t settimg(uint8_t fmt, uint8_t siz, uint32_t width) {
    return (uint32_t(kOpSetTImg) << 24) | (uint32_t(fmt & 7) << 21) | (uint32_t(siz & 3) << 19) | ((width - 1) & 0xFFF);
}
void settile(Emitter& e, uint8_t tile, uint8_t fmt, uint8_t siz, uint32_t line, uint32_t tmem, uint32_t pal) {
    e.cmd((uint32_t(kOpSetTile) << 24) | (uint32_t(fmt & 7) << 21) | (uint32_t(siz & 3) << 19) |
              ((line & 0x1FF) << 9) | (tmem & 0x1FF),
          (uint32_t(tile & 7) << 24) | ((pal & 0xF) << 20));  // clamp/mirror/mask/shift all 0
}
void tilecmd(Emitter& e, uint8_t op, uint8_t tile, uint32_t uls, uint32_t ult, uint32_t lrs, uint32_t lrt) {
    e.cmd((uint32_t(op) << 24) | ((uls & 0xFFF) << 12) | (ult & 0xFFF),
          (uint32_t(tile & 7) << 24) | ((lrs & 0xFFF) << 12) | (lrt & 0xFFF));
}

// Draws image rows [r0, r0 + n) and image columns [c0, c0 + w) at frame
// pixel (x, y), all in whole pixels, in copy mode.
void emit_band(Emitter& e, const BgCopy& b, uint32_t W, uint32_t line, int r0, int n, int c0, int w, int x, int y,
               bool loaded) {
    if (!loaded) {
        // 4-bit images are moved as 8-bit (LoadTile cannot move 4-bit texels);
        // the texels land in TMEM the same way.
        const bool is4 = (b.imageSiz == kSiz4b);
        const uint8_t loadSiz = is4 ? kSiz8b : b.imageSiz;
        const uint32_t loadW = is4 ? (W >> 1) : W;
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        e.cmd(settimg(b.imageFmt, loadSiz, loadW), b.imagePtr);
        settile(e, kLoadTile, b.imageFmt, loadSiz, line, 0, 0);
        e.cmd(uint32_t(kOpLoadSync) << 24, 0);
        tilecmd(e, kOpLoadTile, kLoadTile, 0, uint32_t(r0) << 2, (loadW - 1) << 2, uint32_t(r0 + n - 1) << 2);
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        settile(e, kRenderTile, b.imageFmt, b.imageSiz, line, 0, b.imagePal);
        tilecmd(e, kOpSetTileSize, kRenderTile, 0, uint32_t(r0) << 2, (W - 1) << 2, uint32_t(r0 + n - 1) << 2);
        e.cmd(uint32_t(kOpTileSync) << 24, 0);
    }
    // Copy-mode texture rectangle: lower-right inclusive, dsdx 4.0 (four texels per clock), dtdy 1.0.
    const uint32_t ulx = uint32_t(x) << 2, uly = uint32_t(y) << 2;
    const uint32_t lrx = uint32_t(x + w - 1) << 2, lry = uint32_t(y + n - 1) << 2;
    e.cmd((uint32_t(kOpTexRect) << 24) | ((lrx & 0xFFF) << 12) | (lry & 0xFFF),
          (uint32_t(kRenderTile) << 24) | ((ulx & 0xFFF) << 12) | (uly & 0xFFF));
    e.cmd(uint32_t(kOpRdpHalf1) << 24, (uint32_t(uint16_t(c0 << 5)) << 16) | uint16_t(r0 << 5));
    e.cmd(uint32_t(kOpRdpHalf2) << 24, (uint32_t(4u << 10) << 16) | (1u << 10));
}

struct Scissor {
    int ulx = 0, uly = 0, lrx = 1024, lry = 1024;  // whole pixels, lr exclusive
};

// Returns the address of the generated list, or 0 when nothing was written
// (the command is then left to RT64).
uint32_t build_bg_copy(Emitter& e, const BgCopy& b, const Scissor& sc) {
    const uint32_t W = b.imageW >> 2, H = b.imageH >> 2;
    if (W == 0 || H == 0) return 0;
    if (b.imageSiz == kSiz4b && (W & 1)) return 0;
    // TMEM row in 64-bit words, and how many rows fit: a CI image keeps its
    // TLUT in the upper half of TMEM, so it gets the lower 2 KB only.
    const uint32_t rowBytes = (W << b.imageSiz) >> 1;
    const uint32_t line = (rowBytes + 7) >> 3;
    const uint32_t tmemBytes = (b.imageFmt == kFmtCI) ? 2048 : 4096;
    const uint32_t linesPerBand = tmemBytes / (line << 3);
    if (line == 0 || line > 0x1FF || linesPerBand == 0) return 0;

    // Frame rectangle in pixels, clipped to the scissor.
    const int fx = b.frameX >> 2, fy = b.frameY >> 2;
    const int fw = b.frameW >> 2, fh = b.frameH >> 2;
    const int x0 = std::max(fx, sc.ulx), y0 = std::max(fy, sc.uly);
    const int x1 = std::min(fx + fw, sc.lrx), y1 = std::min(fy + fh, sc.lry);
    if (x0 >= x1 || y0 >= y1) {
        e.cmd(uint32_t(kOpEndDl) << 24, 0);  // nothing visible: an empty list
        return e.start;
    }
    // Image texel shown at frame pixel (x0, y0); the image repeats in both directions.
    const int sx = int(((b.imageX >> 5) + uint32_t(x0 - fx)) % W);
    const int sy = int(((b.imageY >> 5) + uint32_t(y0 - fy)) % H);

    for (int y = y0, r = sy; y < y1;) {
        const int n = std::min<int>({int(linesPerBand), int(H) - r, y1 - y});
        bool loaded = false;
        for (int x = x0, c = sx; x < x1;) {
            const int w = std::min<int>(int(W) - c, x1 - x);
            if (!e.room(14)) return 0;
            emit_band(e, b, W, line, r, n, c, w, x, y, loaded);
            loaded = true;
            x += w;
            c = 0;
        }
        y += n;
        r += n;
        if (r >= int(H)) r = 0;
    }
    e.cmd(uint32_t(kOpPipeSync) << 24, 0);
    e.cmd(uint32_t(kOpEndDl) << 24, 0);
    return e.overflow ? 0 : e.start;
}

// Is the microcode whose data segment starts at `data` S2DEX? Its data
// segment carries "RSP Gfx ucode S2DEX  fifo 2.04 ...".
bool is_s2dex(const uint8_t* rdram, uint32_t data) {
    static std::unordered_map<uint32_t, bool> cache;
    data &= 0x00FFFFFF;
    auto it = cache.find(data);
    if (it != cache.end()) return it->second;
    static const char kTag[] = "S2DEX";
    bool found = false;
    for (uint32_t i = 0; i + 5 <= 0x800 && !found; i++) {
        found = true;
        for (uint32_t k = 0; k < 5; k++) {
            if (rd8(rdram, data + i + k) != uint8_t(kTag[k])) { found = false; break; }
        }
    }
    cache.emplace(data, found);
    return found;
}

bool disabled() {
    static const bool off = [] {
        const char* v = std::getenv("HALBERD_RT64_BGCOPY");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    return off;
}

} // namespace

bool halberd::ucode_is_s2dex(const uint8_t* rdram, uint32_t ucode_data) {
    return is_s2dex(rdram, ucode_data);
}

void halberd::fix_bg_copy(uint8_t* rdram, uint32_t dl, uint32_t ucode_data) {
    if (disabled()) return;  // HALBERD_RT64_BGCOPY=1: leave every G_BG_COPY to RT64 (for comparisons)

    uint32_t seg[16] = {};
    uint32_t stack[32];
    int sp = 0;
    uint32_t pc = dl & 0x00FFFFF8;
    bool s2dex = is_s2dex(rdram, ucode_data);
    uint32_t half1 = 0;
    Scissor sc;
    Emitter e{rdram, 0, 0, 0};
    bool slot_taken = false;
    auto resolve = [&](uint32_t a) { return (seg[(a >> 24) & 0xF] + (a & 0x00FFFFFF)) & 0x00FFFFF8; };

    for (int n = 0; n < (1 << 20); n++) {
        const uint32_t w0 = rd32(rdram, pc), w1 = rd32(rdram, pc + 4);
        const uint32_t here = pc;
        pc += 8 + ex_command_data(w0);
        switch (w0 >> 24) {
            case kOpMoveWord:
                if (((w0 >> 16) & 0xFF) == 0x06) seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1 & 0x00FFFFFF;
                break;
            case kOpDl: {
                const uint32_t target = resolve(w1);
                // Not game memory: nothing of the game's to fix there, but for
                // menu_widescreen.cpp's lists (a cutscene's border goes there).
                if (target >= 0x00800000 && (target < 0x00A3E000 || target >= 0x00A40000)) break;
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
            case kOpRdpHalf1:
                half1 = w1;
                break;
            case kOpLoadUcode:
                s2dex = is_s2dex(rdram, half1);
                break;
            case kOpSetScissor:
                sc.ulx = int((w0 >> 12) & 0xFFF) >> 2;
                sc.uly = int(w0 & 0xFFF) >> 2;
                sc.lrx = int((w1 >> 12) & 0xFFF) >> 2;
                sc.lry = int(w1 & 0xFFF) >> 2;
                break;
            case kOpBgCopy: {
                if (!s2dex) break;
                const BgCopy b = read_bg(rdram, resolve(w1));
                const bool small_texels = (b.imageSiz == kSiz4b || b.imageSiz == kSiz8b);
                const bool scrolled16 = (b.imageSiz == kSiz16b) && ((b.imageX >> 5) != 0 || (b.imageY >> 5) != 0);
                // With remove_black_border every copy is done here, as texture
                // rectangles border_zoom.cpp can scale.
                const bool zoom16 = (b.imageSiz == kSiz16b) && halberd::settings().remove_black_border;
                if (!small_texels && !scrolled16 && !zoom16) break;
                if (!slot_taken) {
                    const uint32_t base = kScratchBase + (g_slot++ % kSlotCount) * kSlotBytes;
                    e = Emitter{rdram, base, base, base + kSlotBytes};
                    slot_taken = true;
                }
                e.start = e.cur;
                const uint32_t list = build_bg_copy(e, b, sc);
                if (list == 0) {
                    e.cur = e.start;
                    e.overflow = false;
                    break;
                }
                wr32(rdram, here, uint32_t(kOpDl) << 24);  // G_DL, push
                wr32(rdram, here + 4, list);
                break;
            }
            default:
                break;
        }
    }
}
