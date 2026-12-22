// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Kirby Colors, a mod HALBERD comes with
// (recomp/mods/kirby-colors).
//
// Kirby 64 has four Kirbys, pink, yellow, green and blue, in the minigames
// (100-Yard Hop, Bumper Crop Bump, Checkerboard Chase): model 0x300B8 with
// texture animation 0x300B0 stopped at its colour, whose step n is the
// body's palette n (images 0x303A3, 0x303A5, 0x303A7, 0x303A9; its face is the
// image before each) and the arms'
// and feet's primitive colour n. They are read from the ROM once.
//
// The mod's options give each player one of kColors. For the minigames their
// colours are written over those four in librecomp's copy of the ROM in
// memory, so a minigame loads them, and put back when they are left (the goal
// room's Kirby is the same model). There the n-th Kirby picked has colour n;
// with the mod on, player n's Kirby has colour n.
//
// Co-op (coop.cpp) draws its players with the same colours, from here.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "librecomp/game.hpp"

#include "halberd.hpp"
#include "kirby_colors.hpp"
#include "settings.hpp"

namespace {

using halberd::kKirbyPlayers;
using halberd::KirbyLook;

// ---------------------------------------------------------------- the list
//
// In the order of mod.json's options: after Default (0) the game's own four,
// then these. Colours 0xRRGGBB; blush 0: none.
constexpr uint32_t kBlue = 0xFF000000;   // the game's own eyes
constexpr uint32_t kWhole = 0x01000000;  // the whole eye in the colour
struct Color {
    const char* name;
    uint32_t skin, blush, eyes, feet;
    uint32_t light = 0;  // whole eyes: their light, if of another colour
};
constexpr Color kColors[] = {
    {"Red", 0xF80038, 0xF800A0, kBlue, 0xF800A0},
    {"Snow", 0xF8F8F8, 0xF84860, kBlue, 0xF84860},
    {"Carbon", 0x707070, 0xF89808, kBlue, 0xF87800},
    {"Ocean", 0x88D8F8, 0x6058F8, kBlue, 0x6058F8},
    {"Sapphire", 0x7898E8, 0x5000B8, kBlue, 0x5000B8},
    {"Grape", 0xCA8AFE, 0xA04ED5, 0x9D39AC, 0xB351A7},
    {"Emerald", 0x70F8B8, 0xF8A048, kBlue, 0xF8A048},
    {"Orange", 0xFEA942, 0xF66235, 0x4A892E, 0xFE674F},
    {"Chocolate", 0xBB7C64, 0x69453A, 0x763E36, 0x6D554F},
    {"Cherry", 0xFE76B0, 0x75766C, 0x3A996E, 0x54C58B},
    {"Chalk", 0xD8D8D8, 0x787878, kBlue, 0x787878},
    {"Shadow", 0x6C6A68, 0x4D4944, 0x423E39, 0x53514F},
    {"Ivory", 0xF8E8B8, 0xC87018, kBlue, 0xC87018},
    {"Citrus", 0xCEE443, 0x7DB235, 0x41AB57, 0x96FE50},
    {"White", 0xF8F8F8, 0xB8B8B8, kBlue, 0xE8E8E8},
    {"Lavender", 0xD8A8F8, 0xA070D8, kBlue, 0xA070D8},
    {"Ice Blue", 0x6DCDFE, 0xEA80AD, kBlue, 0x5368BE},
    {"Tea Green", 0x95E143, 0xF88264, kBlue, 0x539973},
    {"Fire Red", 0xFE5553, 0xF96B9B, kBlue, 0xD7524F},
    {"Dee Orange", 0xF67843, 0xE39735, 0x614132, 0xFECE4F},
    {"Burger Brown", 0xFEB498, 0x9C5342, 0x864532, 0xFE514F},
    {"Driving Sky", 0x45BCFB, 0xC9855B, kWhole | 0xD6CEC6, 0x53514F, 0xEEE8E2},
    {"Strawberry", 0xFF4846, 0xFEA696, 0x477C2F, 0x53A74F},
    {"Dedede Blue", 0x607AFE, 0x3F59FD, 0x2D5D80, 0xFEB750},
    {"Meta Navy", 0x4D528A, 0xB55B8B, kWhole | 0xFFFF1A, 0x955FC4},
    {"Elfilin Peacock", 0x7CFEED, 0xD88D82, 0x2F81D2, 0xFE987C},
    {"Rick Cream", 0xF7EEE3, 0xD9A65B, 0x32637E, 0xFE7EBA},
    {"Kine Aqua", 0x60D9FE, 0xF1AE6F, 0x2F717E, 0xFEE450},
    {"Coo Purple", 0xC68FFE, 0xDFD5D8, 0x674471, 0xFEE44F},
    {"Mint Chocolate", 0x64EFBE, 0x7A6A4C, 0x76503B, 0x815F4F},
    {"Doo Ketchup", 0xCF4443, 0, 0x305B88, 0xFE984F},
    {"Kawasaki Sunset", 0xFEA15A, 0, 0x1E1B1A, 0xF35C88},
    {"Marx Lilac", 0xE7C9FE, 0xC771AC, 0x51487E, 0x855B4F},
    {"Adeleine Peach", 0xFEE8BB, 0xFCA1A7, 0x514972, 0x946D4F},
    {"Gooey Cobalt", 0x5655FE, 0xA84F88, 0x1B1B1D, 0xFE7C50},
    {"Chuchu Rosy", 0xFF78C3, 0xFE4159, 0x3B6E7E, 0x54D0FE},
    {"Daroach Gray", 0xA1AEB9, 0x747686, 0x8E6C32, 0xFE514F},
    {"Magolor Umber", 0x675A4A, 0x755F3F, kWhole | 0xFFFF1A, 0x539EFE},
    {"Taranza Chestnut", 0x915242, 0x975E35, kWhole | 0xFFFFFF, 0x537E5A},
    {"Susie White", 0xF1EAD0, 0xFE8396, kWhole | 0x22B4FA, 0xFE62D0, 0x80F8FE},
    {"Francisca Frost", 0x74B2FE, 0x7BC2FD, 0x685081, 0x9B5BA8},
    {"Flamberge Scarlet", 0xE74451, 0x97383C, 0x685181, 0x9B5CA8},
    {"Zan Lightning", 0xFED667, 0xFB8C3A, 0x695182, 0x9B5CA8},
    {"Morpho Midnight", 0x454342, 0, kWhole | 0xFFFFFF, 0xFE8D4F},
    {"Kiwi", 0x76F256, 0xAFE478, 0xAE7F45, 0xC5915D},
    {"Pumpkin", 0xFF7643, 0xC75235, kWhole | 0xFEF51A, 0x619456},
    {"Custard Pudding", 0xF9D77E, 0xBC6F3E, 0xAB583F, 0xAB5B4F},
    {"Retro Tone", 0xB0C692, 0x757D5D, 0x6E7A5B, 0x757C65},
};
static_assert(1 + kKirbyPlayers + std::size(kColors) == halberd::kKirbyColorCount);

struct Rgb {
    float c[3];
};
Rgb of(uint32_t rgb) {
    return {{((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f}};
}
Rgb mix(const Rgb& a, const Rgb& b, float k) {
    return {{a.c[0] + (b.c[0] - a.c[0]) * k, a.c[1] + (b.c[1] - a.c[1]) * k, a.c[2] + (b.c[2] - a.c[2]) * k}};
}
Rgb lit(const Rgb& a, float k) {
    return {{std::min(a.c[0] * k, 1.0f), std::min(a.c[1] * k, 1.0f), std::min(a.c[2] * k, 1.0f)}};
}
uint16_t c5551(const Rgb& a) {
    auto v = [](float x) { return static_cast<uint32_t>(std::lround(std::clamp(x, 0.0f, 1.0f) * 31.0f)); };
    return static_cast<uint16_t>((v(a.c[0]) << 11) | (v(a.c[1]) << 6) | (v(a.c[2]) << 1) | 1);
}

// A colour as the game has its own (the body's palette: 2, 6 and 8 the
// cheeks and their edges, 3, 14 and 15 the skin's darker shades, 5 the skin,
// 4, 10 and 12 the eyes' white, 7 and 13 their blue, 9 their rim; the rest,
// the black of the mouth and the eyes among it, stays).
KirbyLook look_of(const Color& c, const KirbyLook& own) {
    KirbyLook l = own;
    const Rgb skin = of(c.skin), blush = c.blush != 0 ? of(c.blush) : skin;
    l.arms = c.skin << 8;
    l.feet = c.feet << 8;
    l.body[5] = c5551(skin);
    l.body[3] = c5551(lit(skin, 0.43f));
    l.body[14] = c5551(lit(skin, 0.58f));
    l.body[15] = c5551(lit(skin, 0.78f));
    l.body[2] = c5551(blush);
    l.body[6] = c5551(mix(blush, skin, 0.2f));
    l.body[8] = c5551(mix(blush, skin, 0.5f));
    if (c.eyes == kBlue) return l;
    const Rgb eyes = of(c.eyes);
    if ((c.eyes & kWhole) != 0) {  // (as kirby_whole_eyes makes the faces)
        l.whole_eyes = true;
        for (int i : {10, 12, 13}) l.body[i] = c5551(eyes);
        l.body[4] = c5551(c.light != 0 ? of(c.light) : eyes);
        l.body[7] = c5551(mix(skin, eyes, 0.5f));
    } else {  // (measured in the shade of the lashes)
        l.body[13] = c5551(lit(eyes, 1.45f));
        l.body[7] = c5551(lit(eyes, 0.6f));
        l.body[9] = c5551(mix(lit(eyes, 0.6f), lit(skin, 0.43f), 0.5f));
    }
    return l;
}

// ---------------------------------------------------------------- the ROM's

constexpr uint32_t kBanks = 0x800D0184;  // D_800D0184: struct BankHeader* by bank
constexpr uint32_t kBankImages = 0x08, kBankAnims = 0x10;  // its tables: offsets, then their ROM base
constexpr uint32_t kPalettes[kKirbyPlayers] = {0x303A3, 0x303A5, 0x303A7, 0x303A9};
constexpr uint32_t kAnimation = 0x300B0;
constexpr uint32_t kGameState = 0x800BE4F0;  // gGameState
constexpr uint32_t kMinigamesFirst = 27, kMinigamesLast = 31;  // their menu, the characters', the three games

uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}

// librecomp's copy of the ROM (a vector it owns, handed out read-only).
std::span<uint8_t> rom() {
    const std::span<const uint8_t> r = recomp::get_rom();
    return {const_cast<uint8_t*>(r.data()), r.size()};
}

struct Part {  // of the ROM
    uint32_t at = 0, size = 0;
};
Part asset(uint8_t* rdram, uint32_t id, uint32_t table) {
    const uint32_t bank = word(rdram, kBanks + 4 * (id >> 16));
    if ((bank >> 24) != 0x80) return {};
    const uint32_t entries = word(rdram, bank + table) + 4 * (id & 0xFFFF), base = word(rdram, bank + table + 4);
    if ((entries >> 24) != 0x80) return {};
    const Part p{word(rdram, entries) + base, word(rdram, entries + 4) - word(rdram, entries)};
    return p.size == 0 || p.size > 0x1000 || (p.at & 1) != 0 || p.at + p.size > rom().size() ? Part{} : p;
}

uint32_t be32(uint32_t a) {
    const auto r = rom();
    return a + 4 <= r.size() ? (uint32_t(r[a]) << 24) | (uint32_t(r[a + 1]) << 16) | (uint32_t(r[a + 2]) << 8) | r[a + 3] : 0;
}
void set_be32(uint32_t a, uint32_t v) {
    for (uint32_t i = 0; i < 4; i++) rom()[a + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
}

// Where a texture animation's track sets the primitive colour, in order (its
// commands as animProcessTextureAnimation reads them; colours are the
// "extra" values, primColor the first).
std::vector<uint32_t> track_prims(const Part& a, uint32_t o) {
    std::vector<uint32_t> prims;
    for (int n = 0; n < 64 && o + 4 <= a.size; n++) {
        const uint32_t w = be32(a.at + o), cmd = w >> 25, mask = (w << 7) >> 22;
        const uint32_t args = static_cast<uint32_t>(std::popcount(mask));
        o += 4;
        if (cmd >= 18 && cmd <= 21) {  // ANIM_CMD_SET_EXTRA_VALUE*
            if ((mask & 1) != 0 && o + 4 <= a.size) prims.push_back(a.at + o);
            o += 4 * args;
        } else if (cmd == 5 || cmd == 6) {  // with rates
            o += 8 * args;
        } else if ((cmd >= 3 && cmd <= 4) || (cmd >= 7 && cmd <= 11)) {
            o += 4 * args;
        } else if (cmd != 2 && cmd != 12) {  // the end, a jump, or what this does not read
            break;
        }
    }
    return prims;
}

struct State {
    bool read = false;
    int tries = 0;
    std::array<uint32_t, kKirbyPlayers> palettes{};             // in the ROM
    std::array<std::vector<uint32_t>, kKirbyPlayers> arms, feet;  // the animation's colours there
    std::array<KirbyLook, kKirbyPlayers> own{};                 // the game's four
    std::array<KirbyLook, kKirbyPlayers> now{};                 // the players'
    std::array<int, kKirbyPlayers> chosen{};
    uint32_t generation = 0;
    bool written = false;  // `now` is in the ROM's copy
    std::array<uint32_t, kKirbyPlayers> faces{};                // in the ROM, and as they are there
    std::array<std::vector<uint8_t>, kKirbyPlayers> own_faces;
} g;

void read_own(uint8_t* rdram) {
    const Part anim = asset(rdram, kAnimation, kBankAnims);
    if (anim.size == 0) return;
    for (int p = 0; p < kKirbyPlayers; p++) {
        const Part pal = asset(rdram, kPalettes[p], kBankImages);
        const Part face = asset(rdram, kPalettes[p] - 1, kBankImages);
        if (pal.size != 32 || face.size != 0x200) return;
        g.palettes[p] = pal.at;
        g.faces[p] = face.at;
        g.own_faces[p].assign(rom().begin() + face.at, rom().begin() + face.at + face.size);
        for (uint32_t i = 0; i < 16; i++) {
            g.own[p].body[i] = static_cast<uint16_t>((rom()[pal.at + 2 * i] << 8) | rom()[pal.at + 2 * i + 1]);
        }
    }
    // The animation's tracks that set a colour a player or more (its
    // relocated words, at block +0xC on, hold the offsets of its tracks and
    // of the lists of them). The arms' are skin: more green than the feet's.
    const uint32_t relocs = std::min(be32(anim.at + 8), 256u);
    for (uint32_t r = 0; r < relocs && 16 + 4 * r <= anim.size; r++) {
        const uint32_t at = be32(anim.at + 12 + 4 * r);
        if (at + 4 > anim.size) continue;
        const uint32_t track = be32(anim.at + at);
        if ((track & 3) != 0 || track + 4 > anim.size || (be32(anim.at + track) >> 25) == 0) continue;  // a list of tracks
        const std::vector<uint32_t> prims = track_prims(anim, track);
        if (prims.size() < static_cast<size_t>(kKirbyPlayers)) continue;
        const bool arms = ((be32(prims[0]) >> 16) & 0xFF) >= 0x60;
        for (size_t n = 0; n < prims.size(); n++) {
            const size_t p = std::min<size_t>(n, kKirbyPlayers - 1);  // (the last player's twice)
            (arms ? g.arms : g.feet)[p].push_back(prims[n]);
            (arms ? g.own[p].arms : g.own[p].feet) = be32(prims[n]) & 0xFFFFFF00;
        }
    }
    g.now = g.own;
    g.read = true;
    g.generation = 1;
}

void write(const std::array<KirbyLook, kKirbyPlayers>& looks) {
    for (int p = 0; p < kKirbyPlayers; p++) {
        for (uint32_t i = 0; i < 16; i++) {
            rom()[g.palettes[p] + 2 * i] = static_cast<uint8_t>(looks[p].body[i] >> 8);
            rom()[g.palettes[p] + 2 * i + 1] = static_cast<uint8_t>(looks[p].body[i]);
        }
        std::vector<uint8_t> face = g.own_faces[p];
        if (looks[p].whole_eyes) halberd::kirby_whole_eyes(face.data(), 32);
        std::copy(face.begin(), face.end(), rom().begin() + g.faces[p]);
        for (uint32_t a : g.arms[p]) set_be32(a, looks[p].arms | (be32(a) & 0xFF));
        for (uint32_t a : g.feet[p]) set_be32(a, looks[p].feet | (be32(a) & 0xFF));
    }
}

} // namespace

bool halberd::kirby_whole_eyes(uint8_t* face, int size) {
    const int n = size * size;
    auto get = [&](int i) { return (face[i / 2] >> (i % 2 == 0 ? 4 : 0)) & 15; };
    int count[16] = {};
    for (int i = 0; i < n; i++) count[get(i)]++;
    const int iris = count[7] + count[13];
    if (100 * (count[0] + count[5]) < 45 * n || 100 * iris < n || 100 * count[4] < n || 100 * (iris + count[4]) > 25 * n) return false;
    // Each eye: from its iris on through its black and its light; then its
    // rim, a step around it.
    constexpr uint32_t kEye = 1u << 1 | 1u << 4 | 1u << 7 | 1u << 10 | 1u << 12 | 1u << 13, kRim = 1u << 3 | 1u << 9 | 1u << 11;
    enum : uint8_t { kNone, kIn, kRimmed };
    std::vector<uint8_t> part(static_cast<size_t>(n), kNone);
    auto around = [&](int i, auto f) {
        for (int y = std::max(i / size - 1, 0); y <= std::min(i / size + 1, size - 1); y++) {
            for (int x = std::max(i % size - 1, 0); x <= std::min(i % size + 1, size - 1); x++) f(y * size + x);
        }
    };
    int eyes = 0;
    std::vector<int> open;
    for (int i = 0; i < n; i++) {
        if ((get(i) != 7 && get(i) != 13) || part[i] != kNone) continue;
        eyes++;
        part[i] = kIn;
        open.assign(1, i);
        while (!open.empty()) {
            const int at = open.back();
            open.pop_back();
            around(at, [&](int j) {
                if (part[j] != kNone || (kEye >> get(j) & 1) == 0) return;
                part[j] = kIn;
                open.push_back(j);
            });
        }
    }
    if (eyes != 2) return false;
    std::vector<uint8_t> to(static_cast<size_t>(n));
    for (int i = 0; i < n; i++) {
        to[i] = static_cast<uint8_t>(part[i] == kIn && get(i) != 4 ? 13 : get(i));
        if (part[i] == kIn) around(i, [&](int j) { if (part[j] == kNone && (kRim >> get(j) & 1) != 0) part[j] = kRimmed; });
    }
    for (int i = 0; i < n; i++) {
        if (part[i] == kRimmed) to[i] = 13;
        if (part[i] == kNone) continue;
        around(i, [&](int j) {  // what is left of the lashes' blur
            if (part[j] == kNone && (get(j) == 14 || get(j) == 15)) to[j] = get(j) == 14 ? 7 : 5;
        });
    }
    for (int i = 0; i < n; i += 2) face[i / 2] = static_cast<uint8_t>(to[i] << 4 | to[i + 1]);
    return true;
}

// Once per game update, on the game's thread.
void halberd::kirby_colors_frame(uint8_t* rdram) {
    if (!g.read) {
        if (g.tries++ < 3600) read_own(rdram);  // (the bank tables are there from early on)
        if (!g.read) return;
    }
    const std::array<int, kKirbyPlayers> chosen = settings().kirby_colors_on ? settings().kirby_colors : std::array<int, kKirbyPlayers>{};
    if (chosen != g.chosen) {
        g.chosen = chosen;
        for (int p = 0; p < kKirbyPlayers; p++) {
            const int c = chosen[p];
            g.now[p] = c <= 0 || c >= kKirbyColorCount ? g.own[p]
                       : c <= kKirbyPlayers            ? g.own[c - 1]
                                                       : look_of(kColors[c - 1 - kKirbyPlayers], g.own[0]);
        }
        g.generation++;
        if (g.written) write(g.now);
    }
    const uint32_t state = word(rdram, kGameState);
    const bool minigames = state >= kMinigamesFirst && state <= kMinigamesLast;
    if (minigames != g.written) {
        write(minigames ? g.now : g.own);
        g.written = minigames;
    }
}

uint32_t halberd::kirby_colors_generation() {
    return g.generation;
}
const KirbyLook& halberd::kirby_look(int player) {
    return g.now[player];
}
const KirbyLook& halberd::kirby_own_look() {
    return g.own[0];
}

// The character select (ovl5_7.c): four pictures for each player to pick
// from, Kirby's the first. One shows the colour D_800E98E0 has for its object
// (from 1; once).
namespace {
constexpr uint32_t kKirby = 0;
void show_own(uint8_t* rdram, uint32_t object, uint32_t player) {
    constexpr uint32_t kShown = 0x800E98E0, kObjects = 0x70;
    if (object < kObjects) word(rdram, kShown + 4 * object) = player + 1;
}
} // namespace

// func_8017B9F4_ovl5(player, character): a picture's place, asked for as it
// is made: with the mod on, a Kirby is in its player's colour from then.
void halberd::kirby_colors_around_picture(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kCurrentObject = 0x8004A7C4;  // omCurrentObj; its slot in +0
    const uint32_t player = static_cast<uint32_t>(ctx->r4), character = static_cast<uint32_t>(ctx->r5);
    original(rdram, ctx);
    const uint32_t object = word(rdram, kCurrentObject);
    if (settings().kirby_colors_on && character == kKirby && player < kKirbyPlayers && game_ram(object)) {
        show_own(rdram, word(rdram, object), player);
    }
}

// func_8017A070_ovl5: the colour of what each player picked, by how many
// before it picked the same character. With the mod on, a Kirby's is its
// player's own.
void halberd::kirby_colors_around_pick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kCharacter = 0x8018ED18, kColour = 0x8018ED28;  // D_8018ED18_ovl5, D_8018ED28_ovl5: a word a player
    constexpr uint32_t kPictures = 0x8018ED50;                         // D_8018ED50_ovl5: a player's four pictures' objects
    original(rdram, ctx);
    if (!settings().kirby_colors_on) return;
    for (uint32_t p = 0; p < kKirbyPlayers; p++) {
        if (word(rdram, kCharacter + 4 * p) != kKirby) continue;
        word(rdram, kColour + 4 * p) = p;
        show_own(rdram, word(rdram, kPictures + 16 * p + 4 * kKirby), p);
    }
}
