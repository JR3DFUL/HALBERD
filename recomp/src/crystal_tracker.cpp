// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: [enhancements] crystal_tracker. In a level with crystal
// shards, the HUD's lives box shows the level's three shards under the
// lives count: each one the game has recorded for this level (from the
// save, or picked up just now) filled, the others empty.
//
// Where. The HUD is one 320 x 48 picture (D_800ED510, ovl1_13.c) drawn at
// line 182; the lives box ends six lines above its bottom, and the frame's
// last ten lines below it belong to the next framebuffer (border_zoom.cpp),
// so there is no room under the box. The tracker goes in the box instead:
// draw_kirby_lives puts the two lives digits (18 x 30 pictures
// D_800D5460[theme * 10 + digit], at x 34 and 52, line 8) where the box is
// the same in every HUD theme; with the tracker on, that place shows the
// digits at 3/5 size on top and the shards under them, both in the colours
// of the theme's digits. Being part of the HUD picture, the tracker shows
// and hides with the HUD (cutscenes, the goal room, boss intros), and the
// co-op split HUD, which starts right of the box, leaves it alone.
//
// The shards are the game's own pictures of them: the stage select's shard
// panel (ovl4: model 0x3001F, texture animation 0x30029) shows one of eight
// 64 x 32 I4 pictures, bank 3 images 571-578, picked by
// func_801542B8_ovl4 as 4 * shard 1 + 2 * shard 2 + shard 3; image 571 has
// all three empty (outlines), 578 all three taken (filled). Each shard is
// taken from one of those two, by its own state, the empty ones at half
// strength, and the whole made smaller.
//
// The data. D_800D6BC8[world * 4 + stage] (u8: bit i, shard i of the
// level; func_80153294_ovl4) is the save's record; func_800B9CB4 sets the
// bit the moment a shard is picked up (ovl7 func_801BE79C_ovl7), so the
// tracker follows within the frame. The level is D_800BE500 (world) and
// D_800BE504 (stage) (game.c, states 11 and 12); a world's last stage is
// its boss (D_800BE560 stages per world, func_801532CC_ovl4) and has none.
//
// Pictures are read from the ROM through the game's bank tables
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
constexpr uint32_t kDigitIds = 0x800D5460;        // D_800D5460[theme * 10 + digit]
constexpr uint32_t kBanks = 0x800D0184;           // D_800D0184: struct BankHeader* by bank
constexpr uint32_t kBankImages = 0x08;            // imageBlockTable, then imageROMOffset
constexpr uint32_t kHudImage = 0x800ED510;        // D_800ED510, 320 x 48 RGBA5551
constexpr uint32_t kHudWidth = 320;

// draw_kirby_lives' digits: two 18 x 30 pictures (rows of 20) at x 34, 52.
constexpr uint32_t kDigitsX = 34, kDigitsY = 8, kDigitW = 18, kDigitH = 30, kDigitStride = 20;
constexpr uint32_t kAreaW = 2 * kDigitW;
// The tracker's layout in that place.
constexpr uint32_t kSmallW = 11, kSmallH = 18;  // a digit at 3/5 size
constexpr uint32_t kShardsW = 28, kShardsH = 12;
constexpr uint32_t kShardsY = kDigitsY + kSmallH;
static_assert(kShardsY + kShardsH == kDigitsY + kDigitH);

// The stage select's shard pictures: 64 x 32 I4, the shards on lines 3-29,
// shard 1 left of x 24, shard 3 from x 44.
constexpr uint32_t kShardsEmpty = 0x3023B, kShardsTaken = 0x30242;
constexpr uint32_t kPicW = 64, kPicH = 32, kPicTop = 3, kPicRows = 27;
constexpr uint32_t kSlotEdge[2] = {24, 44};
constexpr float kEmptyStrength = 0.5f;

struct Rgb {
    float r, g, b;
};
Rgb rgb_of(uint16_t px) {
    return {((px >> 11) & 31) / 31.0f, ((px >> 6) & 31) / 31.0f, ((px >> 1) & 31) / 31.0f};
}
uint16_t px_of(const Rgb& c, uint16_t alpha) {
    auto q = [](float v) { return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 31.0f)); };
    return static_cast<uint16_t>((q(c.r) << 11) | (q(c.g) << 6) | (q(c.b) << 1) | (alpha & 1));
}
float distance(const Rgb& a, const Rgb& b) {
    return (a.r - b.r) * (a.r - b.r) + (a.g - b.g) * (a.g - b.g) + (a.b - b.b) * (a.b - b.b);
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
    if (end <= start || end - start > 0x4000 || end > rom.size()) return {};
    return {rom.begin() + start, rom.begin() + end};
}

struct Pictures {
    int theme = -1;
    bool ok = false;
    std::array<std::array<uint16_t, kDigitW * kDigitH>, 10> digits{};
    uint16_t bg = 0;
    Rgb ink{};
    bool shards_read = false;
    std::array<float, kPicW * kPicRows> empty{}, taken{};  // I4 as 0-1
} g_pics;

// The digits of a theme: their pictures, background and ink.
bool read_digits(uint8_t* rdram, int theme) {
    if (g_pics.theme == theme) return g_pics.ok;
    g_pics.theme = theme;
    g_pics.ok = false;
    for (uint32_t d = 0; d < 10; d++) {
        const std::vector<uint8_t> b = rom_image(rdram, word(rdram, kDigitIds + 4 * (theme * 10 + d)));
        if (b.size() < 0x10 + 2 * kDigitStride * kDigitH) return false;
        for (uint32_t y = 0; y < kDigitH; y++) {
            for (uint32_t x = 0; x < kDigitW; x++) {
                const uint32_t o = 0x10 + 2 * (y * kDigitStride + x);
                g_pics.digits[d][y * kDigitW + x] = static_cast<uint16_t>((b[o] << 8) | b[o + 1]);
            }
        }
    }
    // The background is a digit's corner; the ink, the colours furthest
    // from it (their average, from all ten).
    g_pics.bg = g_pics.digits[0][0];
    const Rgb bg = rgb_of(g_pics.bg);
    float furthest = 0.0f;
    for (const auto& pic : g_pics.digits) {
        for (uint16_t px : pic) furthest = std::max(furthest, distance(rgb_of(px), bg));
    }
    if (furthest <= 0.0f) return false;
    Rgb sum{0.0f, 0.0f, 0.0f};
    int n = 0;
    for (const auto& pic : g_pics.digits) {
        for (uint16_t px : pic) {
            const Rgb c = rgb_of(px);
            if (distance(c, bg) < 0.7f * furthest) continue;
            sum.r += c.r, sum.g += c.g, sum.b += c.b;
            n++;
        }
    }
    g_pics.ink = {sum.r / n, sum.g / n, sum.b / n};
    g_pics.ok = true;
    return true;
}

bool read_shards(uint8_t* rdram) {
    if (g_pics.shards_read) return true;
    const std::vector<uint8_t> e = rom_image(rdram, kShardsEmpty), t = rom_image(rdram, kShardsTaken);
    if (e.size() < kPicW * kPicH / 2 || t.size() < kPicW * kPicH / 2) return false;
    for (uint32_t y = 0; y < kPicRows; y++) {
        for (uint32_t x = 0; x < kPicW; x++) {
            const uint32_t o = ((y + kPicTop) * kPicW + x) / 2;
            const int shift = (x & 1) ? 0 : 4;
            g_pics.empty[y * kPicW + x] = ((e[o] >> shift) & 15) / 15.0f;
            g_pics.taken[y * kPicW + x] = ((t[o] >> shift) & 15) / 15.0f;
        }
    }
    g_pics.shards_read = true;
    return true;
}

// The average of a source rectangle (sx0..sx1, sy0..sy1, fractional) of a
// w-wide grid, by area.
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

// The lives digits' place: the digits small on top, the shards under them.
bool compose(uint8_t* rdram, uint32_t bits) {
    const int theme = static_cast<int>(word(rdram, kHudTheme));
    if (theme < 0 || theme > 4 || !read_digits(rdram, theme) || !read_shards(rdram)) return false;
    for (uint32_t y = 0; y < kDigitH; y++) {
        for (uint32_t x = 0; x < kAreaW; x++) hud_px(rdram, kDigitsX + x, kDigitsY + y) = g_pics.bg;
    }
    // The count as draw_kirby_lives has it: D_800D6E88 - 1, 0 to 99.
    const int32_t count = std::clamp(static_cast<int32_t>(word(rdram, kLives)) - 1, 0, 99);
    const uint32_t shown[2] = {static_cast<uint32_t>(count / 10), static_cast<uint32_t>(count % 10)};
    const uint32_t x0 = kDigitsX + (kAreaW - 2 * kSmallW) / 2;
    const float kx = static_cast<float>(kDigitW) / kSmallW, ky = static_cast<float>(kDigitH) / kSmallH;
    for (uint32_t i = 0; i < 2; i++) {
        const auto& pic = g_pics.digits[shown[i]];
        for (uint32_t y = 0; y < kSmallH; y++) {
            for (uint32_t x = 0; x < kSmallW; x++) {
                Rgb c{};
                float* ch[3] = {&c.r, &c.g, &c.b};
                for (int k = 0; k < 3; k++) {
                    *ch[k] = area_mean(
                        [&](int sx, int sy) {
                            const Rgb s = rgb_of(pic[sy * kDigitW + sx]);
                            return k == 0 ? s.r : k == 1 ? s.g : s.b;
                        },
                        x * kx, (x + 1) * kx, y * ky, (y + 1) * ky);
                }
                hud_px(rdram, x0 + kSmallW * i + x, kDigitsY + y) = px_of(c, g_pics.bg);
            }
        }
    }
    // The shards: each from the empty or the taken picture.
    const float sx = static_cast<float>(kPicW) / kShardsW, sy = static_cast<float>(kPicRows) / kShardsH;
    const uint32_t s0 = kDigitsX + (kAreaW - kShardsW) / 2;
    auto shard_at = [&](int x, int y) {
        const uint32_t slot = x < static_cast<int>(kSlotEdge[0]) ? 0 : x < static_cast<int>(kSlotEdge[1]) ? 1 : 2;
        const float v = ((bits >> slot) & 1) != 0 ? g_pics.taken[y * kPicW + x] : g_pics.empty[y * kPicW + x] * kEmptyStrength;
        return v;
    };
    for (uint32_t y = 0; y < kShardsH; y++) {
        for (uint32_t x = 0; x < kShardsW; x++) {
            const float a = std::min(1.0f, 1.25f * area_mean(shard_at, x * sx, (x + 1) * sx, y * sy, (y + 1) * sy));
            if (a <= 0.02f) continue;
            uint16_t& px = hud_px(rdram, s0 + x, kShardsY + y);
            const Rgb under = rgb_of(px);
            px = px_of({under.r + (g_pics.ink.r - under.r) * a, under.g + (g_pics.ink.g - under.g) * a,
                        under.b + (g_pics.ink.b - under.b) * a},
                       px);
        }
    }
    return true;
}

// The level's shard bits, or -1 if it has none (a boss, Dark Star, not in a level).
int level_shards(uint8_t* rdram) {
    if (word(rdram, kGameState) != kStateInLevel) return -1;
    const uint32_t world = word(rdram, kWorld), stage = word(rdram, kStage);
    if (world >= kWorldsWithShards || stage + 1 >= word(rdram, kStagesPerWorld + 4 * world)) return -1;
    return byte_at(rdram, kShards + 4 * world + stage) & 7;
}

bool g_drawn = false;  // the lives' place shows the tracker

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
    if (bits < 0 && g_drawn) {  // the game's own digits again
        word(rdram, kLivesDrawn) = ~word(rdram, kLives);
        g_drawn = false;
    }
    original(rdram, ctx);
    if (bits >= 0) g_drawn = compose(rdram, static_cast<uint32_t>(bits));
}
