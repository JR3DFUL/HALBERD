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
// digits at 3/5 size (in the theme's own colours) on top and the shards
// under them. Being part of the HUD picture, the tracker shows and hides
// with the HUD (cutscenes, the goal room, boss intros), and the co-op split
// HUD, which starts right of the box, leaves it alone.
//
// The shards are drawn as the stage select's sketchbook bookmark marks a
// level's (ovl4 func_801543C8_ovl4, its frame from func_801542B8_ovl4:
// purple diamonds, filled when taken, outlined when not), in the HUD's own
// clean pixel style: a taken one is a purple diamond in four shaded facets
// lit from the top left (as the health pips are), with a dark outline and a
// glint; one not taken is its outline, the inside faintly tinted. In
// widescreen, which stretches the HUD picture, they are drawn narrower.
//
// The data. D_800D6BC8[world * 4 + stage] (u8: bit i, shard i of the
// level; func_80153294_ovl4) is the save's record; func_800B9CB4 sets the
// bit the moment a shard is picked up (ovl7 func_801BE79C_ovl7), so the
// tracker follows within the frame. The level is D_800BE500 (world) and
// D_800BE504 (stage) (game.c, states 11 and 12); a world's last stage is
// its boss (D_800BE560 stages per world, func_801532CC_ovl4) and has none.
//
// The digits' pictures are read from the ROM through the game's bank tables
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
// A shard: a diamond up to 9 x 11, three in a row 12 apart, under the digits.
constexpr uint32_t kShardW = 9, kShardH = 11, kShardStep = 12;
constexpr uint32_t kShardsMid = kDigitsX + kAreaW / 2 - kShardStep;  // the first one's middle column
constexpr uint32_t kShardsY = kDigitsY + kSmallH;
static_assert(kShardsY + kShardH <= kDigitsY + kDigitH);

struct Rgb {
    float r, g, b;
};
constexpr Rgb rgb8(int r, int g, int b) {
    return {r / 255.0f, g / 255.0f, b / 255.0f};
}
// The shards' purples; one not taken: its outline, the inside at kEmptyTint.
constexpr Rgb kOutline = rgb8(72, 24, 128), kLit = rgb8(200, 156, 255), kUpper = rgb8(164, 108, 244),
              kLower = rgb8(140, 84, 220), kShade = rgb8(108, 56, 188), kGlint = rgb8(244, 232, 255),
              kEmpty = rgb8(150, 100, 220);
constexpr float kEmptyTint = 0.18f;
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
    if (end <= start || end - start > 0x4000 || end > rom.size()) return {};
    return {rom.begin() + start, rom.begin() + end};
}

struct Pictures {
    int theme = -1;
    bool ok = false;
    std::array<std::array<uint16_t, kDigitW * kDigitH>, 10> digits{};
    uint16_t bg = 0;
} g_pics;

// The digits of a theme: their pictures and background.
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
    g_pics.bg = g_pics.digits[0][0];  // (a digit's corner: the box behind it)
    g_pics.ok = true;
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

// A shard `w` wide (odd, 3-9) as a pattern, rows of kShardW: '.' outside,
// 'o' the outline, 'a'/'b' the upper facets (the left one lit), 'c'/'d'
// the lower, 'w' the glint (on the first row three wide inside). The
// diamond is the pixels at least half inside it.
std::array<char, kShardW * kShardH> shard_pattern(int w) {
    std::array<char, kShardW * kShardH> p;
    p.fill('.');
    const float cx = (w - 1) * 0.5f, cy = (kShardH - 1) * 0.5f, rx = w * 0.5f, ry = kShardH * 0.5f;
    auto inside = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= static_cast<int>(kShardH)) return false;
        int n = 0;
        for (int sy = 0; sy < 4; sy++) {
            for (int sx = 0; sx < 4; sx++) {
                const float px = x - 0.5f + (sx + 0.5f) / 4.0f, py = y - 0.5f + (sy + 0.5f) / 4.0f;
                if (std::fabs(px - cx) / rx + std::fabs(py - cy) / ry <= 1.0f) n++;
            }
        }
        return n >= 8;
    };
    bool glint = false;
    for (int y = 0; y < static_cast<int>(kShardH); y++) {
        int across = 0;
        for (int x = 0; x < w; x++) {
            if (!inside(x, y)) continue;
            char& c = p[y * kShardW + x];
            if (!inside(x - 1, y) || !inside(x + 1, y) || !inside(x, y - 1) || !inside(x, y + 1)) {
                c = 'o';
                continue;
            }
            c = y <= cy ? (x <= cx ? 'a' : 'b') : (x <= cx ? 'c' : 'd');
            across++;
        }
        for (int x = 0; !glint && across >= 3 && x < w; x++) {
            if (p[y * kShardW + x] == 'a') p[y * kShardW + x] = 'w', glint = true;
        }
    }
    return p;
}

uint16_t& hud_px(uint8_t* rdram, uint32_t x, uint32_t y) {
    return half(rdram, kHudImage + 2 * (y * kHudWidth + x));
}

// The lives digits' place: the digits small on top, the shards under them.
bool compose(uint8_t* rdram, uint32_t bits) {
    const int theme = static_cast<int>(word(rdram, kHudTheme));
    if (theme < 0 || theme > 4 || !read_digits(rdram, theme)) return false;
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
    // The shards. Widescreen stretches the HUD picture by the widening, so
    // they are drawn that much narrower and keep their shape.
    const float widen = std::max(1.0f, halberd::widescreen_factor());
    const int w = std::clamp(2 * static_cast<int>(std::lround((kShardW / widen - 1.0f) / 2.0f)) + 1, 3, static_cast<int>(kShardW));
    const std::array<char, kShardW * kShardH> shard = shard_pattern(w);
    for (uint32_t i = 0; i < 3; i++) {
        const bool taken = ((bits >> i) & 1) != 0;
        const uint32_t x0 = kShardsMid + kShardStep * i - static_cast<uint32_t>(w - 1) / 2;
        for (uint32_t y = 0; y < kShardH; y++) {
            for (uint32_t x = 0; x < static_cast<uint32_t>(w); x++) {
                const char k = shard[y * kShardW + x];
                if (k == '.') continue;
                Rgb c = kEmpty;
                float a = k == 'o' ? 1.0f : kEmptyTint;
                if (taken) {
                    c = k == 'o' ? kOutline : k == 'a' ? kLit : k == 'b' ? kUpper : k == 'c' ? kLower : k == 'd' ? kShade : kGlint;
                    a = 1.0f;
                }
                uint16_t& px = hud_px(rdram, x0 + x, kShardsY + y);
                const Rgb under = rgb_of(px);
                px = px_of({under.r + (c.r - under.r) * a, under.g + (c.g - under.g) * a, under.b + (c.b - under.b) * a}, px);
            }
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
