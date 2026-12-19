// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: [enhancements] crystal_tracker. In a level with crystal
// shards, the HUD shows the level's three shards under the lives box: each
// one the game has recorded for this level (from the save, or picked up
// just now) filled, the others empty.
//
// Where. The HUD is one 320 x 48 picture (D_800ED510, ovl1_13.c) drawn at
// line 182; the lives box ends six lines above its bottom, and the frame's
// last ten lines below it belong to the next framebuffer (border_zoom.cpp),
// so the box is made shorter instead: it is rebuilt from the theme's own
// picture (D_800D52FC[theme], as func_800BDE0C loads it) with its bottom
// edge moved up to line kBoxBottom, the HUD band behind it filled in under
// it, and the lives digits (draw_kirby_lives: 18 x 30 pictures
// D_800D5460[theme * 10 + digit]) drawn in it at 4/5 size, area-averaged
// as the HUD's pictures are drawn. The shards go on the band under the
// box. Being part of the HUD picture, the tracker shows and hides with the
// HUD (cutscenes, the goal room, boss intros), and the co-op split HUD,
// which starts right of the box, leaves it alone.
//
// The shards are drawn as the stage select's sketchbook bookmark marks a
// level's (ovl4 func_801543C8_ovl4, its frame from func_801542B8_ovl4:
// purple diamonds, filled when taken, outlined when not): a taken one is a
// purple diamond in four shaded facets lit from the top left (as the health
// pips are), with a dark outline and a glint; one not taken is its outline,
// the inside faintly tinted. They are rendered from their shape at several
// samples a pixel, so their edges are as soft as the game's own pictures',
// and in widescreen, which stretches the HUD picture, narrower.
//
// The data. D_800D6BC8[world * 4 + stage] (u8: bit i, shard i of the
// level; func_80153294_ovl4) is the save's record; func_800B9CB4 sets the
// bit the moment a shard is picked up (ovl7 func_801BE79C_ovl7), so the
// tracker follows within the frame. The level is D_800BE500 (world) and
// D_800BE504 (stage) (game.c, states 11 and 12); a world's last stage is
// its boss (D_800BE560 stages per world, func_801532CC_ovl4) and has none.
//
// The pictures are read from the ROM through the game's bank tables
// (D_800D0184[bank]: image offsets and their ROM base, as func_800A8934
// reads them) the first time they are needed.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

inline uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline uint8_t byte_at(uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}
inline uint16_t& half(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}

constexpr uint32_t kGameState = 0x800BE4F0;  // gGameState
constexpr uint32_t kStateInLevel = 15;
constexpr uint32_t kWorld = 0x800BE500, kStage = 0x800BE504;  // D_800BE500, D_800BE504
constexpr uint32_t kStagesPerWorld = 0x800BE560;  // D_800BE560[7]
constexpr uint32_t kWorldsWithShards = 6;         // D_800D6BC8 is u8[6][4]
constexpr uint32_t kShards = 0x800D6BC8;          // D_800D6BC8
constexpr uint32_t kLives = 0x800D6E88;           // D_800D6E88: the lives the HUD shows (count + 1)
constexpr uint32_t kLivesDrawn = 0x800D6EA0;      // D_800D6EA0: what draw_kirby_lives last drew
constexpr uint32_t kHudTheme = 0x800D6BB0;        // saveHUDTheme
constexpr uint32_t kThemeIds = 0x800D52FC;        // D_800D52FC[theme]: the HUD picture
constexpr uint32_t kDigitIds = 0x800D5460;        // D_800D5460[theme * 10 + digit]
constexpr uint32_t kBanks = 0x800D0184;           // D_800D0184: struct BankHeader* by bank
constexpr uint32_t kBankImages = 0x08;            // imageBlockTable, then imageROMOffset
constexpr uint32_t kHudImage = 0x800ED510;        // D_800ED510, 320 x 48 RGBA5551
constexpr uint32_t kHudWidth = 320, kHudHeight = 48;
constexpr uint32_t kBandEnd = 44;  // the HUD's last line (black under it)
constexpr int kThemes = 5;

// draw_kirby_lives' digits: two 18 x 30 pictures (rows of 20) at x 34, 52;
// their figures are on lines 1-28.
constexpr uint32_t kDigitW = 18, kDigitH = 30, kDigitStride = 20, kFigureTop = 1, kFigureH = 28;
constexpr uint32_t kSmallW = 14, kSmallH = 22;  // a figure at 4/5 size
constexpr float kMiddle = 52.0f;                 // the box's middle (between the digits)

// Each theme's lives box as its picture has it: its columns and lines (edge
// included), how many of its last lines are its bottom edge, the lines
// inside it, and the HUD band behind it: each line's colour at a column
// beside the box, or (theme 2) checks 20 wide, their two colours at
// columns 27 and 77.
struct Box {
    uint32_t x0, x1, y0, y1;
    uint32_t edge;        // bottom edge lines, moved up with it
    uint32_t inside_top;  // the first line inside
    uint32_t inside_end;  // lines of edge under the inside
    int band;             // column, or -1: the checks
};
constexpr Box kBoxes[kThemes] = {
    {30, 73, 4, 41, 4, 5, 1, 29},
    {29, 76, 6, 40, 3, 8, 2, 27},
    {22, 74, 3, 42, 5, 7, 4, -1},
    {26, 75, 3, 42, 5, 7, 4, 24},
    {28, 75, 4, 41, 3, 7, 3, 26},
};
constexpr uint32_t kBoxBottom = 32;  // the shorter box's last line

// The shards: diamonds 7.7 x 9.4 at kMiddle and 12 either side, line 39.3
// their middle, rendered at kSamples x kSamples a pixel.
constexpr float kShardW = 7.7f, kShardH = 9.4f, kShardStep = 12.0f, kShardMiddleY = 39.3f;
constexpr float kOutlineWidth = 0.9f;
constexpr int kSamples = 6;

struct Rgb {
    float r, g, b;
};
constexpr Rgb rgb8(int r, int g, int b) {
    return {r / 255.0f, g / 255.0f, b / 255.0f};
}
// The shards' purples; one not taken: its outline, the inside at kEmptyTint.
constexpr Rgb kOutline = rgb8(72, 24, 128), kLit = rgb8(200, 156, 255), kUpper = rgb8(164, 108, 244),
              kLower = rgb8(140, 84, 220), kShade = rgb8(108, 56, 188), kGlint = rgb8(244, 232, 255),
              kEmpty = rgb8(124, 72, 196);
constexpr float kEmptyTint = 0.22f;
Rgb rgb_of(uint16_t px) {
    return {((px >> 11) & 31) / 31.0f, ((px >> 6) & 31) / 31.0f, ((px >> 1) & 31) / 31.0f};
}
uint16_t px_of(const Rgb& c, uint16_t alpha) {
    auto q = [](float v) { return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 31.0f)); };
    return static_cast<uint16_t>((q(c.r) << 11) | (q(c.g) << 6) | (q(c.b) << 1) | (alpha & 1));
}

// An image of the game's (bank << 16 | index), from the ROM.
std::vector<uint8_t> rom_image(uint8_t* rdram, uint32_t id) {
    const uint32_t bank = word(rdram, kBanks + 4 * (id >> 16));
    if ((bank >> 24) != 0x80) return {};
    const uint32_t table = word(rdram, bank + kBankImages), base = word(rdram, bank + kBankImages + 4);
    if ((table >> 24) != 0x80) return {};
    const uint32_t entry = table + 4 * (id & 0xFFFF);
    const uint32_t start = word(rdram, entry) + base, end = word(rdram, entry + 4) + base;
    const std::span<const uint8_t> rom = recomp::get_rom();
    if (end <= start || end - start > 0x8000 || end > rom.size()) return {};
    return {rom.begin() + start, rom.begin() + end};
}

// A theme's pictures: the HUD's (as loaded, before anything is drawn on
// it) and the ten digits.
struct Pictures {
    bool tried = false, ok = false;
    std::vector<uint16_t> hud;  // kHudWidth x kHudHeight
    std::array<std::array<uint16_t, kDigitW * kDigitH>, 10> digits{};
};
std::array<Pictures, kThemes> g_pics;

const Pictures* pictures(uint8_t* rdram, int theme) {
    Pictures& p = g_pics[theme];
    if (p.tried) return p.ok ? &p : nullptr;
    p.tried = true;
    const std::vector<uint8_t> h = rom_image(rdram, word(rdram, kThemeIds + 4 * theme));
    if (h.size() < 0x10 + 2 * kHudWidth * kHudHeight) return nullptr;
    p.hud.resize(kHudWidth * kHudHeight);
    for (uint32_t i = 0; i < kHudWidth * kHudHeight; i++) p.hud[i] = static_cast<uint16_t>((h[0x10 + 2 * i] << 8) | h[0x11 + 2 * i]);
    for (uint32_t d = 0; d < 10; d++) {
        const std::vector<uint8_t> b = rom_image(rdram, word(rdram, kDigitIds + 4 * (theme * 10 + d)));
        if (b.size() < 0x10 + 2 * kDigitStride * kDigitH) return nullptr;
        for (uint32_t y = 0; y < kDigitH; y++) {
            for (uint32_t x = 0; x < kDigitW; x++) {
                const uint32_t o = 0x10 + 2 * (y * kDigitStride + x);
                p.digits[d][y * kDigitW + x] = static_cast<uint16_t>((b[o] << 8) | b[o + 1]);
            }
        }
    }
    p.ok = true;
    return &p;
}

// The HUD band behind a theme's lives box.
uint16_t band(const Pictures& p, int theme, uint32_t x, uint32_t y) {
    const int column = kBoxes[theme].band;
    if (column >= 0) return p.hud[y * kHudWidth + column];
    return p.hud[y * kHudWidth + (((x + 15) % 20) < 10 ? 27 : 77)];
}

// The box shortened to end at kBoxBottom: its lines as they are down to its
// bottom edge, the edge moved up (the band showing round it is the band of
// its new lines), and the band under it.
uint16_t shorter_box(const Pictures& p, int theme, uint32_t x, uint32_t y) {
    const Box& b = kBoxes[theme];
    if (y <= kBoxBottom - b.edge || y > b.y1) return p.hud[y * kHudWidth + x];
    if (y > kBoxBottom) return band(p, theme, x, y);
    const uint32_t from = b.y1 - (kBoxBottom - y);
    const uint16_t px = p.hud[from * kHudWidth + x];
    return px == band(p, theme, x, from) ? band(p, theme, x, y) : px;
}

// The average of a source rectangle (sx0..sx1, sy0..sy1, fractional) of a
// grid, by area.
template <typename Get>
float area_mean(Get get, float sx0, float sx1, float sy0, float sy1) {
    float sum = 0.0f, area = 0.0f;
    for (int y = static_cast<int>(sy0); static_cast<float>(y) < sy1; y++) {
        const float wy = std::min(sy1, y + 1.0f) - std::max(sy0, static_cast<float>(y));
        for (int x = static_cast<int>(sx0); static_cast<float>(x) < sx1; x++) {
            const float wx = std::min(sx1, x + 1.0f) - std::max(sx0, static_cast<float>(x));
            sum += get(x, y) * wx * wy;
            area += wx * wy;
        }
    }
    return area > 0.0f ? sum / area : 0.0f;
}

uint16_t& hud_px(uint8_t* rdram, uint32_t x, uint32_t y) {
    return half(rdram, kHudImage + 2 * (y * kHudWidth + x));
}

// A shard w x kShardH with its middle at (mx, kShardMiddleY), over what is there.
void draw_shard(uint8_t* rdram, float mx, float w, bool taken) {
    const float rx = w * 0.5f, ry = kShardH * 0.5f, my = kShardMiddleY;
    const float gx = mx - 0.32f * rx, gy = my - 0.42f * ry;  // the glint
    for (int y = static_cast<int>(std::floor(my - ry)); y <= static_cast<int>(my + ry); y++) {
        for (int x = static_cast<int>(std::floor(mx - rx)); x <= static_cast<int>(mx + rx); x++) {
            Rgb sum{0.0f, 0.0f, 0.0f};
            float weight = 0.0f;
            for (int sy = 0; sy < kSamples; sy++) {
                for (int sx = 0; sx < kSamples; sx++) {
                    const float px = x + (sx + 0.5f) / kSamples, py = y + (sy + 0.5f) / kSamples;
                    const float d = std::fabs(px - mx) / rx + std::fabs(py - my) / ry;
                    if (d > 1.0f) continue;
                    const bool edge = (1.0f - d) * std::min(rx, ry) < kOutlineWidth;
                    Rgb c = kEmpty;
                    float a = edge ? 1.0f : kEmptyTint;
                    if (taken) {
                        a = 1.0f;
                        if (edge) {
                            c = kOutline;
                        } else if ((px - gx) * (px - gx) + (py - gy) * (py - gy) < 0.55f) {
                            c = kGlint;
                        } else {
                            c = py < my ? (px < mx ? kLit : kUpper) : (px < mx ? kLower : kShade);
                        }
                    }
                    sum.r += c.r * a, sum.g += c.g * a, sum.b += c.b * a;
                    weight += a;
                }
            }
            if (weight <= 0.0f || y < 0 || y > static_cast<int>(kBandEnd) || x < 0) continue;
            const float a = weight / (kSamples * kSamples);
            uint16_t& px = hud_px(rdram, static_cast<uint32_t>(x), static_cast<uint32_t>(y));
            const Rgb under = rgb_of(px);
            px = px_of({under.r + (sum.r / weight - under.r) * a, under.g + (sum.g / weight - under.g) * a,
                        under.b + (sum.b / weight - under.b) * a},
                       px);
        }
    }
}

// The box shortened, the lives in it, the shards under it.
bool compose(uint8_t* rdram, uint32_t bits) {
    const int theme = static_cast<int>(word(rdram, kHudTheme));
    if (theme < 0 || theme >= kThemes) return false;
    const Pictures* p = pictures(rdram, theme);
    if (p == nullptr) return false;
    const Box& b = kBoxes[theme];
    for (uint32_t y = b.y0; y <= kBandEnd; y++) {
        for (uint32_t x = b.x0; x <= b.x1; x++) hud_px(rdram, x, y) = shorter_box(*p, theme, x, y);
    }
    // The count as draw_kirby_lives has it: D_800D6E88 - 1, 0 to 99; in the
    // middle of the box's inside.
    const int32_t count = std::clamp(static_cast<int32_t>(word(rdram, kLives)) - 1, 0, 99);
    const uint32_t shown[2] = {static_cast<uint32_t>(count / 10), static_cast<uint32_t>(count % 10)};
    const uint32_t x0 = static_cast<uint32_t>(kMiddle) - kSmallW;
    const uint32_t inside = kBoxBottom - b.inside_end + 1 - b.inside_top;
    const uint32_t y0 = b.inside_top + (inside > kSmallH ? (inside - kSmallH) / 2 : 0);
    const float kx = static_cast<float>(kDigitW) / kSmallW, ky = static_cast<float>(kFigureH) / kSmallH;
    for (uint32_t i = 0; i < 2; i++) {
        const auto& pic = p->digits[shown[i]];
        for (uint32_t y = 0; y < kSmallH; y++) {
            for (uint32_t x = 0; x < kSmallW; x++) {
                Rgb c{};
                float* ch[3] = {&c.r, &c.g, &c.b};
                for (int k = 0; k < 3; k++) {
                    *ch[k] = area_mean(
                        [&](int sx, int sy) {
                            const Rgb s = rgb_of(pic[(sy + kFigureTop) * kDigitW + sx]);
                            return k == 0 ? s.r : k == 1 ? s.g : s.b;
                        },
                        x * kx, (x + 1) * kx, y * ky, (y + 1) * ky);
                }
                hud_px(rdram, x0 + kSmallW * i + x, y0 + y) = px_of(c, pic[0]);
            }
        }
    }
    // The shards. Widescreen stretches the HUD picture by the widening, so
    // they are drawn that much narrower and keep their shape.
    const float w = kShardW / std::max(1.0f, halberd::widescreen_factor());
    for (uint32_t i = 0; i < 3; i++) draw_shard(rdram, kMiddle + kShardStep * (static_cast<float>(i) - 1.0f), w, ((bits >> i) & 1) != 0);
    return true;
}

// The box as the theme's picture has it (the game then draws its digits).
void restore_box(uint8_t* rdram) {
    const int theme = static_cast<int>(word(rdram, kHudTheme));
    if (theme < 0 || theme >= kThemes) return;
    const Pictures* p = pictures(rdram, theme);
    if (p == nullptr) return;
    const Box& b = kBoxes[theme];
    for (uint32_t y = b.y0; y <= kBandEnd; y++) {
        for (uint32_t x = b.x0; x <= b.x1; x++) hud_px(rdram, x, y) = p->hud[y * kHudWidth + x];
    }
}

// The level's shard bits, or -1 if it has none (a boss, Dark Star, not in a level).
int level_shards(uint8_t* rdram) {
    if (word(rdram, kGameState) != kStateInLevel) return -1;
    const uint32_t world = word(rdram, kWorld), stage = word(rdram, kStage);
    if (world >= kWorldsWithShards || stage + 1 >= word(rdram, kStagesPerWorld + 4 * world)) return -1;
    return byte_at(rdram, kShards + 4 * world + stage) & 7;
}

bool g_drawn = false;  // the HUD shows the tracker

// Test aid: HALBERD_CRYSTAL_TEST=<bits>[,<frame>:<bits>|off...]: the
// level's record is <bits> from its first HUD frame, then each <bits> from
// that HUD frame on (as a pickup sets it); off turns the tracker off.
void test_aid(uint8_t* rdram) {
    static const char* const t = std::getenv("HALBERD_CRYSTAL_TEST");
    static long frame = 0;
    if (t == nullptr || word(rdram, kGameState) != kStateInLevel) {
        frame = 0;
        return;
    }
    const uint32_t world = word(rdram, kWorld), stage = word(rdram, kStage);
    if (world >= kWorldsWithShards || stage > 3) return;
    uint8_t& rec = rdram[((kShards + 4 * world + stage) & 0x00FFFFFF) ^ 3];
    char* p = nullptr;
    const long first = std::strtol(t, &p, 0);
    if (frame == 0) rec = static_cast<uint8_t>(first & 7);
    while (*p == ',') {
        const long at = std::strtol(p + 1, &p, 10);
        if (*p != ':') break;
        p++;
        if (std::strncmp(p, "off", 3) == 0) {
            p += 3;
            if (frame == at) halberd::settings_for_menu().crystal_tracker = false;
        } else {
            const long v = std::strtol(p, &p, 0);
            if (frame == at) rec = static_cast<uint8_t>(v & 7);
        }
    }
    frame++;
}

} // namespace

// draw_kirby_lives (each HUD frame, func_800BDD08): the game's digits when
// the count changed, then the tracker over them.
void halberd::crystal_tracker_around_lives(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    test_aid(rdram);
    const int bits = settings().crystal_tracker ? level_shards(rdram) : -1;
    if (bits < 0 && g_drawn) {  // the game's own box and digits again
        restore_box(rdram);
        word(rdram, kLivesDrawn) = ~word(rdram, kLives);
        g_drawn = false;
    }
    original(rdram, ctx);
    if (bits >= 0) g_drawn = compose(rdram, static_cast<uint32_t>(bits));
}
