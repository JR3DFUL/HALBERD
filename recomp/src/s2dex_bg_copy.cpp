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
// copied by the RDP and are left alone.
//
// G_BG_1CYC (the menus' pictures, logos and text) is RT64's own port of the
// microcode's slicing: strips of a few rows, each as wide as the picture.
// Drawn larger than the console's pixels with smoothing (upscale_2d "all",
// remove_black_border's zoom, or a texture filter), each strip is smoothed by itself and a line shows
// between them. So then an unscaled 4- or 8-bit picture that needs several strips
// is drawn here, as blocks whose textures reach kMargin texels under their
// neighbours (build_bg_blocks).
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
#include <vector>

#include "halberd.hpp"
#include "picture_packs.hpp"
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
constexpr uint8_t kOpBg1Cyc = 0x09;      // S2DEX2 G_BG_1CYC
constexpr uint8_t kOpObjLoadTxtr = 0x05; // S2DEX2 G_OBJ_LOADTXTR (the game loads a picture's palette with it)
constexpr uint32_t kSetTextureLut = 0xE3001001, kLutRgba16 = 0x8000;  // G_SETOTHERMODE_H, G_MDSFT_TEXTLUT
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
constexpr uint32_t kSlotCount = 8;
constexpr uint32_t kPictures = kScratchBase + kSlotCount * kSlotBytes, kPicturesEnd = 0x01000000;  // (below)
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

// A picture of an asset pack's is replaced piece by piece, each found by a hash of
// its texels (picture_packs.cpp), and pieces of one colour are all the same. So
// one more row goes under a piece, never shown: `number` and the picture's,
// a bit in each byte (0 and 1: colours every palette has).
void emit_mark(Emitter& e, uint8_t fmt, uint8_t siz, uint32_t line, int rows, uint32_t picture, uint32_t number) {
    const uint32_t bytes = line << 3;
    e.end -= bytes;
    for (uint32_t i = 0; i < bytes; i += 4) wr32(e.rdram, e.end + i, 0);
    for (uint32_t i = 0; i < 40 && i < bytes; i++) e.rdram[(e.end + i) ^ 3] = uint8_t((i < 10 ? number >> i : picture >> (i - 10)) & 1);
    const uint32_t texels = siz == kSiz16b ? bytes / 2 : bytes;  // (4-bit ones are loaded as 8-bit)
    e.cmd(uint32_t(kOpPipeSync) << 24, 0);
    e.cmd(settimg(fmt, std::max(siz, kSiz8b), texels), e.end);
    settile(e, kLoadTile, fmt, std::max(siz, kSiz8b), line, line * uint32_t(rows), 0);
    e.cmd(uint32_t(kOpLoadSync) << 24, 0);
    tilecmd(e, kOpLoadTile, kLoadTile, 0, 0, (texels - 1) << 2, 0);
}

// The image rows in a band, and those of them drawn.
struct Band {
    int from, count, r0, n;
};

// Draws image rows [r0, r0 + n) and image columns [c0, c0 + w) at frame
// pixel (x, y), all in whole pixels, in copy mode.
void emit_band(Emitter& e, const BgCopy& b, uint32_t W, uint32_t line, const Band& band, int c0, int w, int x, int y,
               bool loaded, uint32_t replaced) {
    const auto [from, count, r0, n] = band;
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
        tilecmd(e, kOpLoadTile, kLoadTile, 0, uint32_t(from) << 2, (loadW - 1) << 2, uint32_t(from + count - 1) << 2);
        const bool mark = replaced != halberd::pictures::kNone;
        if (mark) emit_mark(e, b.imageFmt, b.imageSiz, line, count, replaced, uint32_t(from));
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        settile(e, kRenderTile, b.imageFmt, b.imageSiz, line, 0, b.imagePal);
        tilecmd(e, kOpSetTileSize, kRenderTile, 0, uint32_t(from) << 2, (W - 1) << 2, uint32_t(from + count - (mark ? 0 : 1)) << 2);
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
uint32_t build_bg_copy(Emitter& e, const BgCopy& b, const Scissor& sc, uint32_t replaced) {
    const uint32_t W = b.imageW >> 2, H = b.imageH >> 2;
    if (W == 0 || H == 0) return 0;
    if (b.imageSiz == kSiz4b && (W & 1)) return 0;
    // TMEM row in 64-bit words, and how many rows fit: a CI image keeps its
    // TLUT in the upper half of TMEM, so it gets the lower 2 KB only.
    const uint32_t rowBytes = (W << b.imageSiz) >> 1;
    const uint32_t line = (rowBytes + 7) >> 3;
    const uint32_t tmemBytes = (b.imageFmt == kFmtCI) ? 2048 : 4096;
    if (line == 0 || line > 0x1FF || line << 3 > tmemBytes) return 0;
    uint32_t linesPerBand = tmemBytes / (line << 3);
    if (linesPerBand == 1) replaced = halberd::pictures::kNone;
    if (replaced != halberd::pictures::kNone) linesPerBand--;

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
        // (A pack's: always the same bands, however the picture is scrolled.)
        const int from = replaced == halberd::pictures::kNone ? r : r - r % int(linesPerBand);
        const int last = std::min<int>(from + int(linesPerBand), int(H)), n = std::min(last - r, y1 - y);
        const Band band{from, replaced == halberd::pictures::kNone ? n : last - from, r, n};
        bool loaded = false;
        for (int x = x0, c = sx; x < x1;) {
            const int w = std::min<int>(int(W) - c, x1 - x);
            if (!e.room(20 + line)) return 0;
            emit_band(e, b, W, line, band, c, w, x, y, loaded, replaced);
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

// G_BG_1CYC, unscaled, in blocks of up to 64 x 64 texels that overlap in
// TMEM. Each starts a multiple of 4 texels into the picture, so the
// "Pixelated" filters' squares line up across them.
constexpr int kMargin = 4;

struct BgScaled {
    uint16_t scaleW, scaleH;
    bool flip;
};

// (With remove_black_border every picture is one the game scales, to RT64.)
bool smoothed_2d() {
    const halberd::Settings& s = halberd::settings();
    return s.upscale_2d == halberd::Upscale2D::All || (s.upscale_2d == halberd::Upscale2D::ScaledOnly && s.remove_black_border) || halberd::texture_filter_on();
}

// A picture with see-through texels (the credits' drawings), smoothed: the
// texels at its edges take in the colour the see-through ones have, a pure
// red there. So it is drawn from a 16-bit copy whose see-through texels have
// the colour of the picture beside them. The copies are kept while their
// picture is drawn, above the lists; RT64 reads them while send_dl runs.
struct Picture {
    uint64_t key = 0;
    uint32_t at = 0, bytes = 0;
    uint32_t task = 0;      // drawn last
    bool see_through = false;
};
std::vector<Picture> g_pictures;
uint32_t g_picture_end = kPictures, g_task = 0;

inline uint16_t* half_at(uint8_t* rdram, uint32_t a) {
    return reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}

uint64_t hash_words(const uint8_t* rdram, uint32_t at, uint32_t bytes, uint64_t h) {
    for (uint32_t i = 0; i < bytes; i += 4) h = (h ^ rd32(rdram, at + i)) * 0x100000001B3ull;
    return h;
}

// The copy's address, or 0: none is needed, or there is no room.
uint32_t clean_picture(uint8_t* rdram, const BgCopy& b, uint32_t palette) {
    if (b.imageFmt != kFmtCI || b.imageSiz > kSiz8b || palette == 0) return 0;
    const int W = b.imageW >> 2, H = b.imageH >> 2;
    const uint32_t row = static_cast<uint32_t>((W << b.imageSiz) >> 1), bytes = static_cast<uint32_t>(W * H * 2);
    const uint32_t image = b.imagePtr & 0x00FFFFFF;
    const int first = b.imageSiz == kSiz4b ? (b.imagePal & 0xF) * 16 : 0, colours = b.imageSiz == kSiz4b ? 16 : 256;
    if ((row & 7) != 0 || (W & 3) != 0 || image + row * H > 0x00800000 || palette + 512 > 0x00800000) return 0;
    uint64_t key = hash_words(rdram, image, row * H, 0xCBF29CE484222325ull ^ (uint64_t(W) << 32 | uint32_t(H)));
    key = hash_words(rdram, (palette + 2 * first) & ~3u, colours * 2, key ^ b.imageSiz);
    for (Picture& p : g_pictures) {
        if (p.key == key) {
            p.task = g_task;
            return p.see_through ? p.at : 0;
        }
    }
    auto colour = [&](int x, int y) {
        const uint8_t v = rd8(rdram, image + row * y + (b.imageSiz == kSiz4b ? x / 2 : x));
        const int index = b.imageSiz == kSiz4b ? ((x & 1) != 0 ? v & 0xF : v >> 4) : v;
        return *half_at(rdram, palette + 2 * (first + index));
    };
    std::vector<uint16_t> texels(static_cast<size_t>(W) * H);
    bool see_through = false;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) see_through |= ((texels[y * W + x] = colour(x, y)) & 1) == 0;
    }
    Picture made{key, 0, 0, g_task, see_through};
    if (see_through) {
        if (g_picture_end + bytes > kPicturesEnd) {  // full: from the start again, unless this task draws from there
            for (const Picture& p : g_pictures) {
                if (p.see_through && p.task == g_task) return 0;
            }
            g_pictures.clear();
            g_picture_end = kPictures;
            if (g_picture_end + bytes > kPicturesEnd) return 0;
        }
        std::vector<uint8_t> has(texels.size());
        for (size_t i = 0; i < texels.size(); i++) has[i] = texels[i] & 1;
        for (int pass = 0; pass < kMargin; pass++) {  // outward, a texel at a time
            std::vector<uint8_t> next = has;
            for (int y = 0; y < H; y++) {
                for (int x = 0; x < W; x++) {
                    if (has[y * W + x] != 0) continue;
                    int n = 0, c[3] = {};
                    for (int dy = -1; dy <= 1; dy++) {
                        for (int dx = -1; dx <= 1; dx++) {
                            const int u = x + dx, v = y + dy;
                            if (u < 0 || v < 0 || u >= W || v >= H || has[v * W + u] == 0) continue;
                            const uint16_t t = texels[v * W + u];
                            c[0] += t >> 11, c[1] += (t >> 6) & 31, c[2] += (t >> 1) & 31, n++;
                        }
                    }
                    if (n == 0) continue;
                    texels[y * W + x] = static_cast<uint16_t>((c[0] / n) << 11 | (c[1] / n) << 6 | (c[2] / n) << 1);  // (still see-through)
                    next[y * W + x] = 1;
                }
            }
            has.swap(next);
        }
        for (size_t i = 0; i < texels.size(); i++) {
            if (has[i] == 0) texels[i] = 0;
        }
        made.at = g_picture_end;
        made.bytes = bytes;
        g_picture_end += (bytes + 63) & ~63u;
        for (size_t i = 0; i < texels.size(); i++) *half_at(rdram, made.at + 2 * static_cast<uint32_t>(i)) = texels[i];
    }
    if (g_pictures.size() >= 256) {
        std::erase_if(g_pictures, [](const Picture& p) { return !p.see_through; });
    }
    g_pictures.push_back(made);
    return made.at;
}

// Such a picture is drawn solid where any of it is (its alpha against a
// blend colour's of 8): smoothed, each texel at its edge reached as far as
// the next one, in steps. So it is blended by its alpha instead.
constexpr uint32_t kSetOtherModeL = 0xE2, kRenderModeBits = 0xE200001C;  // (all of the low word but its alpha compare and Z source)
constexpr uint32_t kSolid = 0x0F0A4000, kBlended = 0x00504240;           // render modes: the picture as it is, G_RM_XLU_SURF

uint32_t build_bg_blocks(Emitter& e, BgCopy b, const BgScaled& s, const Scissor& sc, uint32_t palette, uint32_t mode, uint32_t replacement) {
    const bool replaced = replacement != halberd::pictures::kNone;
    if (s.scaleW != 0x400 || s.scaleH != 0x400 || (b.imageSiz > kSiz8b && !(replaced && b.imageSiz == kSiz16b)) || (b.imageX & 31) != 0 || (b.imageY & 31) != 0 ||
        ((b.frameX | b.frameY) & 3) != 0) {
        return 0;
    }
    const int W = b.imageW >> 2, H = b.imageH >> 2;
    const int row_bytes = (W << b.imageSiz) >> 1;  // the picture's
    if (W == 0 || H == 0 || (row_bytes & 7) != 0) return 0;
    const uint32_t clean = clean_picture(e.rdram, b, palette);
    if (clean != 0) {
        b.imageFmt = 0;  // RGBA
        b.imageSiz = kSiz16b;
        b.imagePtr = clean;
    }
    const int tmem = b.imageFmt == kFmtCI ? 2048 : 4096;
    if (clean == 0 && row_bytes * H <= tmem && !replaced) return 0;  // one strip
    const int bw = 64, bh = std::min(64, tmem / ((bw << b.imageSiz) >> 1)) - (replaced ? 1 : 0);
    const int ix = b.imageX >> 5, iy = b.imageY >> 5;
    // The microcode draws a whole picture without its last column and row.
    const int fw = std::min<int>(b.frameW, (b.imageW - 1) & ~3) >> 2, fh = std::min<int>(b.frameH, (b.imageH - 1) & ~3) >> 2;
    if (ix + fw > W || iy + fh > H) return 0;  // (it repeats)
    // Nothing past what the frame shows is smoothed into its edge (the
    // title's picture ends in four columns that are not backdrop).
    const int seen_w = ix + fw, seen_h = iy + fh;
    const int fx = b.frameX >> 2, fy = b.frameY >> 2;
    const int x0 = std::max(fx, sc.ulx), y0 = std::max(fy, sc.uly);
    const int x1 = std::min(fx + fw, sc.lrx), y1 = std::min(fy + fh, sc.lry);
    if (x0 >= x1 || y0 >= y1) {
        e.cmd(uint32_t(kOpEndDl) << 24, 0);
        return e.start;
    }
    // The columns and rows shown.
    const int c0 = s.flip ? ix + (fx + fw - x1) : ix + (x0 - fx), c1 = c0 + (x1 - x0);
    const int r0 = iy + (y0 - fy), r1 = r0 + (y1 - y0);
    const uint8_t load_siz = std::max(b.imageSiz, kSiz8b);
    const int half = b.imageSiz == kSiz4b ? 2 : 1;  // texels in a byte
    if (clean != 0) {
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        e.cmd(kSetTextureLut, 0);  // no palette
        if (mode == kSolid) e.cmd(kRenderModeBits, kBlended);
    }
    // Blocks start every (size - 2 margins) texels; one shows what is past its
    // first margin (the picture's first block all) up to the next one's.
    const int step_x = bw - 2 * kMargin, step_y = bh - 2 * kMargin;
    for (int ty = 0; ty == 0 || ty + kMargin < H; ty += step_y) {
        const int top = ty == 0 ? 0 : ty + kMargin, bottom = ty + bh >= H ? H : ty + bh - kMargin;
        const int ra = std::max(top, r0), rb = std::min(bottom, r1);
        if (ra >= rb) {
            if (bottom == H) break;
            continue;
        }
        const int rows = std::min(bh, H - ty);
        for (int tx = 0; tx == 0 || tx + kMargin < W; tx += step_x) {
            const uint32_t number = uint32_t(ty / step_y * 16 + tx / step_x);
            const int left = tx == 0 ? 0 : tx + kMargin, right = tx + bw >= W ? W : tx + bw - kMargin;
            const int ca = std::max(left, c0), cb = std::min(right, c1);
            if (ca < cb) {
                const int cols = std::min(bw, W - tx);
                const uint32_t line = uint32_t(((cols << b.imageSiz) >> 1) + 7) >> 3;
                if (!e.room(20 + line)) return 0;
                e.cmd(uint32_t(kOpPipeSync) << 24, 0);
                e.cmd(settimg(b.imageFmt, load_siz, uint32_t(W / half)), b.imagePtr);
                settile(e, kLoadTile, b.imageFmt, load_siz, line, 0, 0);
                e.cmd(uint32_t(kOpLoadSync) << 24, 0);
                tilecmd(e, kOpLoadTile, kLoadTile, uint32_t(tx / half) << 2, uint32_t(ty) << 2, uint32_t((tx + cols) / half - 1) << 2,
                        uint32_t(ty + rows - 1) << 2);
                if (replaced) emit_mark(e, b.imageFmt, b.imageSiz, line, rows, replacement, number);
                e.cmd(uint32_t(kOpPipeSync) << 24, 0);
                e.cmd((uint32_t(kOpSetTile) << 24) | (uint32_t(b.imageFmt & 7) << 21) | (uint32_t(b.imageSiz & 3) << 19) | (line << 9),
                      (uint32_t(kRenderTile) << 24) | ((b.imagePal & 0xFu) << 20) | (2u << 18) | (2u << 8));  // clamped
                tilecmd(e, kOpSetTileSize, kRenderTile, 0, 0, uint32_t(std::min(cols, seen_w - tx) - 1) << 2,
                        uint32_t(replaced ? rows : std::min(rows, seen_h - ty) - 1) << 2);
                e.cmd(uint32_t(kOpTileSync) << 24, 0);
                const int xa = s.flip ? fx + fw - (cb - ix) : fx + (ca - ix), xb = xa + (cb - ca);
                const int ya = fy + (ra - iy), yb = ya + (rb - ra);
                const int st = (s.flip ? cb : ca) - tx;
                e.cmd((uint32_t(kOpTexRect) << 24) | (uint32_t(xb & 0x3FF) << 14) | (uint32_t(yb & 0x3FF) << 2),
                      (uint32_t(kRenderTile) << 24) | (uint32_t(xa & 0x3FF) << 14) | (uint32_t(ya & 0x3FF) << 2));
                e.cmd(uint32_t(kOpRdpHalf1) << 24, (uint32_t(uint16_t(st << 5)) << 16) | uint16_t((ra - ty) << 5));
                e.cmd(uint32_t(kOpRdpHalf2) << 24, (uint32_t(uint16_t(s.flip ? -1024 : 1024)) << 16) | 1024u);
            }
            if (right == W) break;
        }
        if (bottom == H) break;
    }
    if (clean != 0) {
        e.cmd(uint32_t(kOpPipeSync) << 24, 0);
        e.cmd(kSetTextureLut, kLutRgba16);
        if (mode == kSolid) e.cmd(kRenderModeBits, mode);
    }
    e.cmd(uint32_t(kOpPipeSync) << 24, 0);
    e.cmd(uint32_t(kOpEndDl) << 24, 0);
    return e.overflow ? 0 : e.start;
}

// The G_BG_1CYC commands replaced for the last task, put back before the next
// (menu_widescreen.cpp does its own the same way, after these).
struct Replaced {
    uint32_t addr, w0, w1, list;
};
std::vector<Replaced> g_replaced;

void put_back(uint8_t* rdram) {
    for (const Replaced& p : g_replaced) {
        if (rd32(rdram, p.addr) == uint32_t(kOpDl) << 24 && rd32(rdram, p.addr + 4) == p.list) {
            wr32(rdram, p.addr, p.w0);
            wr32(rdram, p.addr + 4, p.w1);
        }
    }
    g_replaced.clear();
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

void halberd::bg_blocks_restore(uint8_t* rdram) {
    put_back(rdram);
}

void halberd::fix_bg_copy(uint8_t* rdram, uint32_t dl, uint32_t ucode_data) {
    if (disabled()) return;  // HALBERD_RT64_BGCOPY=1: leave every G_BG_COPY to RT64 (for comparisons)

    uint32_t seg[16] = {};
    uint32_t stack[32];
    int sp = 0;
    uint32_t pc = dl & 0x00FFFFF8;
    bool s2dex = is_s2dex(rdram, ucode_data);
    uint32_t half1 = 0;
    uint32_t palette = 0;  // the colours loaded last (physical)
    uint32_t mode = 0;     // the RDP's other modes, the low word
    g_task++;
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
                if (!halberd::game_ram(target) && (target < 0x00A3E000 || target >= 0x00A40000)) break;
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
            case kOpObjLoadTxtr: {
                if (!s2dex) break;  // (F3DEX2: a triangle)
                const uint32_t at = resolve(w1);
                constexpr uint32_t kTlut = 0x30;  // uObjTxtr type G_OBJLT_TLUT: then the colours' address, first << 16 | count - 1
                if (rd32(rdram, at) == kTlut) palette = (rd32(rdram, at + 8) >> 16) == 0x100 ? resolve(rd32(rdram, at + 4)) : 0;
                break;
            }
            case kSetOtherModeL: {
                const uint32_t bits = (w0 & 0xFF) + 1, up = 32 - ((w0 >> 8) & 0xFF) - bits;
                if (bits <= 32 && up < 32) mode = (mode & ~uint32_t(((uint64_t(1) << bits) - 1) << up)) | w1;
                break;
            }
            case 0xEF:  // G_RDPSETOTHERMODE
                mode = w1;
                break;
            case kOpBg1Cyc: {
                const uint32_t at = resolve(w1);
                if (!s2dex) break;
                const uint32_t replaced = halberd::pictures::replaced(resolve(rd32(rdram, at + 0x10)));  // (by an asset pack's)
                const bool ours = replaced != halberd::pictures::kNone;
                if (!smoothed_2d() && !ours) break;
                const BgScaled bs{rd16(rdram, at + 0x1C), rd16(rdram, at + 0x1E), (rd16(rdram, at + 0x1A) & 1) != 0};
                if (!slot_taken) {
                    const uint32_t base = kScratchBase + (g_slot++ % kSlotCount) * kSlotBytes;
                    e = Emitter{rdram, base, base, base + kSlotBytes};
                    slot_taken = true;
                }
                e.start = e.cur;
                const uint32_t list = build_bg_blocks(e, read_bg(rdram, at), bs, sc, ours ? 0 : palette, mode & ~7u, replaced);
                if (list == 0) {
                    e.cur = e.start;
                    e.overflow = false;
                    break;
                }
                g_replaced.push_back({here, w0, w1, list});
                wr32(rdram, here, uint32_t(kOpDl) << 24);  // G_DL, push
                wr32(rdram, here + 4, list);
                break;
            }
            case kOpBgCopy: {
                if (!s2dex) break;
                const BgCopy b = read_bg(rdram, resolve(w1));
                const bool small_texels = (b.imageSiz == kSiz4b || b.imageSiz == kSiz8b);
                const bool scrolled16 = (b.imageSiz == kSiz16b) && ((b.imageX >> 5) != 0 || (b.imageY >> 5) != 0);
                // With remove_black_border every copy is done here, as texture
                // rectangles border_zoom.cpp can scale.
                const bool zoom16 = (b.imageSiz == kSiz16b) && halberd::settings().remove_black_border;
                const uint32_t replaced = halberd::pictures::replaced(resolve(b.imagePtr));  // (by an asset pack's)
                if (!small_texels && !scrolled16 && !zoom16 && replaced == halberd::pictures::kNone) break;
                if (!slot_taken) {
                    const uint32_t base = kScratchBase + (g_slot++ % kSlotCount) * kSlotBytes;
                    e = Emitter{rdram, base, base, base + kSlotBytes};
                    slot_taken = true;
                }
                e.start = e.cur;
                const uint32_t list = build_bg_copy(e, b, sc, replaced);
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
