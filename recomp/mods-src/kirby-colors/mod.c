// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Kirby Colors, a mod HALBERD comes with: game code that runs with the
// game's own, built into recomp/mods/kirby-colors.nrm by build.sh.
//
// Each player's Kirby in one of mod.toml's colors. The minigames' (model
// 0x300B8) is drawn with one of four palettes (images 0x303A3, 0x303A5,
// 0x303A7, 0x303A9) and one of four colors for its arms and its feet (texture
// animation 0x300B0): they are changed as the game loads them.
// There the n-th Kirby picked has color n; with the mod on, player n's has
// color n. In the levels and the story HALBERD draws the players' Kirbys (one,
// or Co-Op's) in the colors given to halberd_set_kirby.

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

#include "../../src/kirby_face.h"

#define IN_SECTION(name) __attribute__((section(name), noinline, used))
#define HOOK(func)        IN_SECTION(".recomp_hook." func)         // runs before a game function
#define HOOK_RETURN(func) IN_SECTION(".recomp_hook_return." func)  // runs after it
#define IMPORT(ret, name, args)                                                                          \
    _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wreturn-type\"")                \
        _Pragma("clang diagnostic ignored \"-Wunused-parameter\"")                                       \
            __attribute__((noinline, weak, used, section(".recomp_import.*"))) ret name args {}          \
    _Pragma("clang diagnostic pop")

typedef struct {
    u16 body[16];     // the body's palette, RGBA5551
    u32 arms, feet;   // 0xRRGGBB00
    u32 whole_eyes;   // its faces are kirby_whole_eyes'
} KirbyLook;

// The runtime's and HALBERD's (recomp/src/kirby_looks.cpp).
IMPORT(u32, recomp_get_config_u32, (const char* option))
IMPORT(void*, recomphook_get_return_ptr, (void))
IMPORT(s32, halberd_mod_on, (void))
IMPORT(s32, halberd_game_kirby, (s32 color, KirbyLook* out))
IMPORT(void, halberd_set_kirby, (s32 player, const KirbyLook* look))

// The game's variables (recomp/symbols/kirby.us.data.syms.toml).
extern u32 gGameState;
extern u32* D_800D0184[];        // the asset banks: +0x10 the offsets of its animations
extern u32 D_800E98E0[];         // per object
extern u32* omCurrentObj;        // its slot first
extern u32 D_8018ED18_ovl5[];    // the character select: each player's character, 0 Kirby
extern u32 D_8018ED28_ovl5[];    // and its color
extern u32 D_8018ED50_ovl5[][4]; // and its four pictures' objects

#define PLAYERS 4
#define KIRBY 0

// ---------------------------------------------------------------- the colors
//
// As mod.toml lists them: after Default (0) and the game's own four (1 to 4).

#define BLUE 0xFF000000u   // the game's own eyes
#define WHOLE 0x01000000u  // the whole eye in the color
#define NONE 0xFF000000u   // no blush
typedef struct {
    u32 skin, blush, eyes, feet;
    u32 light;  // whole eyes: their light, if of another color
} Color;
static const Color kColors[] = {
    {0xF80038, 0xF800A0, BLUE, 0xF800A0},  // Red
    {0xF8F8F8, 0xF84860, BLUE, 0xF84860},  // Snow
    {0x707070, 0xF89808, BLUE, 0xF87800},  // Carbon
    {0x88D8F8, 0x6058F8, BLUE, 0x6058F8},  // Ocean
    {0x7898E8, 0x5000B8, BLUE, 0x5000B8},  // Sapphire
    {0xCA8AFE, 0xA04ED5, 0x9D39AC, 0xB351A7},  // Grape
    {0x70F8B8, 0xF8A048, BLUE, 0xF8A048},  // Emerald
    {0xFEA942, 0xF66235, 0x4A892E, 0xFE674F},  // Orange
    {0xBB7C64, 0x69453A, 0x763E36, 0x6D554F},  // Chocolate
    {0xFE76B0, 0x75766C, 0x3A996E, 0x54C58B},  // Cherry
    {0xD8D8D8, 0x787878, BLUE, 0x787878},  // Chalk
    {0x6C6A68, 0x4D4944, 0x423E39, 0x53514F},  // Shadow
    {0xF8E8B8, 0xC87018, BLUE, 0xC87018},  // Ivory
    {0xCEE443, 0x7DB235, 0x41AB57, 0x96FE50},  // Citrus
    {0xF8F8F8, 0xB8B8B8, BLUE, 0xE8E8E8},  // White
    {0xD8A8F8, 0xA070D8, BLUE, 0xA070D8},  // Lavender
    {0x6DCDFE, 0xEA80AD, BLUE, 0x5368BE},  // Ice Blue
    {0x95E143, 0xF88264, BLUE, 0x539973},  // Tea Green
    {0xFE5553, 0xF96B9B, BLUE, 0xD7524F},  // Fire Red
    {0xF67843, 0xE39735, 0x614132, 0xFECE4F},  // Dee Orange
    {0xFEB498, 0x9C5342, 0x864532, 0xFE514F},  // Burger Brown
    {0x45BCFB, 0xC9855B, WHOLE | 0xD6CEC6, 0x53514F, 0xEEE8E2},  // Driving Sky
    {0xFF4846, 0xFEA696, 0x477C2F, 0x53A74F},  // Strawberry
    {0x607AFE, 0x3F59FD, 0x2D5D80, 0xFEB750},  // Dedede Blue
    {0x4D528A, 0xB55B8B, WHOLE | 0xFFFF1A, 0x955FC4},  // Meta Navy
    {0x7CFEED, 0xD88D82, 0x2F81D2, 0xFE987C},  // Elfilin Peacock
    {0xF7EEE3, 0xD9A65B, 0x32637E, 0xFE7EBA},  // Rick Cream
    {0x60D9FE, 0xF1AE6F, 0x2F717E, 0xFEE450},  // Kine Aqua
    {0xC68FFE, 0xDFD5D8, 0x674471, 0xFEE44F},  // Coo Purple
    {0x64EFBE, 0x7A6A4C, 0x76503B, 0x815F4F},  // Mint Chocolate
    {0xCF4443, NONE, 0x305B88, 0xFE984F},  // Doo Ketchup
    {0xFEA15A, NONE, 0x1E1B1A, 0xF35C88},  // Kawasaki Sunset
    {0xE7C9FE, 0xC771AC, 0x51487E, 0x855B4F},  // Marx Lilac
    {0xFEE8BB, 0xFCA1A7, 0x514972, 0x946D4F},  // Adeleine Peach
    {0x5655FE, 0xA84F88, 0x1B1B1D, 0xFE7C50},  // Gooey Cobalt
    {0xFF78C3, 0xFE4159, 0x3B6E7E, 0x54D0FE},  // Chuchu Rosy
    {0xA1AEB9, 0x747686, 0x8E6C32, 0xFE514F},  // Daroach Gray
    {0x675A4A, 0x755F3F, WHOLE | 0xFFFF1A, 0x539EFE},  // Magolor Umber
    {0x915242, 0x975E35, WHOLE | 0xFFFFFF, 0x537E5A},  // Taranza Chestnut
    {0xF1EAD0, 0xFE8396, WHOLE | 0x22B4FA, 0xFE62D0, 0x80F8FE},  // Susie White
    {0x74B2FE, 0x7BC2FD, 0x685081, 0x9B5BA8},  // Francisca Frost
    {0xE74451, 0x97383C, 0x685181, 0x9B5CA8},  // Flamberge Scarlet
    {0xFED667, 0xFB8C3A, 0x695182, 0x9B5CA8},  // Zan Lightning
    {0x454342, NONE, WHOLE | 0xFFFFFF, 0xFE8D4F},  // Morpho Midnight
    {0x76F256, 0xAFE478, 0xAE7F45, 0xC5915D},  // Kiwi
    {0xFF7643, 0xC75235, WHOLE | 0xFEF51A, 0x619456},  // Pumpkin
    {0xF9D77E, 0xBC6F3E, 0xAB583F, 0xAB5B4F},  // Custard Pudding
    {0xB0C692, 0x757D5D, 0x6E7A5B, 0x757C65},  // Retro Tone
};
#define COLORS (sizeof(kColors) / sizeof(kColors[0]))

static u32 channel(u32 rgb, s32 i) { return (rgb >> (16 - 8 * i)) & 0xFF; }
// `a` to `b`, `percent` of the way; and `a` darker or lighter.
static u32 mix(u32 a, u32 b, s32 percent) {
    u32 out = 0;
    s32 i;
    for (i = 0; i < 3; i++) out = out << 8 | (u32)(((s32)channel(a, i) * (100 - percent) + (s32)channel(b, i) * percent + 50) / 100);
    return out;
}
static u32 lit(u32 a, s32 percent) {
    u32 out = 0;
    s32 i;
    for (i = 0; i < 3; i++) {
        const u32 v = (channel(a, i) * (u32)percent + 50) / 100;
        out = out << 8 | (v > 255 ? 255 : v);
    }
    return out;
}
static u16 c5551(u32 rgb) {
    return (u16)(((channel(rgb, 0) * 31 + 127) / 255) << 11 | ((channel(rgb, 1) * 31 + 127) / 255) << 6 | ((channel(rgb, 2) * 31 + 127) / 255) << 1 | 1);
}

// A color as the game has its own (`l`, Kirby's pink, changed). The body's
// palette: 2, 6 and 8 the cheeks and their edges, 3, 14 and 15 the skin's
// darker shades, 5 the skin, 4, 10 and 12 the eyes' light, 7 and 13 their
// blue, 9 their rim; the rest, the black of the mouth among it, stays.
static void color_look(const Color* c, KirbyLook* l) {
    const u32 blush = c->blush == NONE ? c->skin : c->blush, eyes = c->eyes & 0xFFFFFF;
    l->arms = c->skin << 8;
    l->feet = c->feet << 8;
    l->body[5] = c5551(c->skin);
    l->body[3] = c5551(lit(c->skin, 43));
    l->body[14] = c5551(lit(c->skin, 58));
    l->body[15] = c5551(lit(c->skin, 78));
    l->body[2] = c5551(blush);
    l->body[6] = c5551(mix(blush, c->skin, 20));
    l->body[8] = c5551(mix(blush, c->skin, 50));
    if (c->eyes == BLUE) return;
    if ((c->eyes & WHOLE) != 0) {  // (as kirby_whole_eyes makes the faces)
        l->whole_eyes = 1;
        l->body[10] = l->body[12] = l->body[13] = c5551(eyes);
        l->body[4] = c5551(c->light != 0 ? c->light : eyes);
        l->body[7] = c5551(mix(c->skin, eyes, 50));
    } else {  // (measured in the shade of the lashes)
        l->body[13] = c5551(lit(eyes, 145));
        l->body[7] = c5551(lit(eyes, 60));
        l->body[9] = c5551(mix(lit(eyes, 60), lit(c->skin, 43), 50));
    }
}

// ---------------------------------------------------------------- the options

static u32 chosen[PLAYERS];         // each player's option; 0: Default
static KirbyLook looks[PLAYERS];    // and what it is, unless Default

// Once per game update.
HOOK("func_80000510") void on_update(void) {
    static const char* const options[PLAYERS] = {"p1", "p2", "p3", "p4"};
    const s32 on = halberd_mod_on();
    s32 p;
    for (p = 0; p < PLAYERS; p++) {
        u32 c = on ? recomp_get_config_u32(options[p]) : 0;
        if (c > PLAYERS + COLORS) c = 0;
        if (c == chosen[p]) continue;
        if (c != 0) {
            const s32 game = c <= PLAYERS ? (s32)c - 1 : 0;
            if (!halberd_game_kirby(game, &looks[p])) return;  // (not read yet)
            if (c > PLAYERS) color_look(&kColors[c - 1 - PLAYERS], &looks[p]);
        }
        chosen[p] = c;
        halberd_set_kirby(p, c != 0 ? &looks[p] : 0);
    }
}

// ---------------------------------------------------------------- the minigames

// Their menu, the character select and the three games: elsewhere the model
// is another Kirby's (the goal room's).
static s32 in_minigames(void) { return gGameState >= 27 && gGameState <= 31; }

// All four have one face (the first of the images before the palettes: 0x303A2,
// 0x303A4, 0x303A6, 0x303A8), black in its mouth and its eyes the palette's 1.
// For a player's whole eyes, the black of the eyes becomes 0, which the face
// does not use, and every player's palette says what that is.
static s32 any_whole_eyes(void) {
    s32 p;
    for (p = 0; p < PLAYERS; p++) {
        if (chosen[p] != 0 && looks[p].whole_eyes) return 1;
    }
    return 0;
}
static void eyes_apart(u8* face) {
    static u8 part[32 * 32];
    s32 i;
    if (!kirby_find_eyes(face, 32, part)) return;
    for (i = 0; i < 32 * 32; i++) {
        if (part[i] == kKirbyEye && kirby_face_px(face, i) == 1) face[i >> 1] &= (i & 1) != 0 ? 0xF0 : 0x0F;
    }
}

// func_800A8B0C(id, kind): an image from the ROM.
static u32 image;
HOOK("func_800A8B0C") void on_image(u32 id) { image = id; }
HOOK_RETURN("func_800A8B0C") void on_image_loaded(void) {
    const u32 n = image - 0x303A2, p = n >> 1;
    u8* const at = recomphook_get_return_ptr();
    if (n >= 2 * PLAYERS || !in_minigames()) return;
    if ((n & 1) != 0) {
        u16* const palette = (u16*)at;
        s32 i;
        for (i = 0; i < 16 && chosen[p] != 0; i++) palette[i] = looks[p].body[i];
        palette[0] = palette[1];
        if (chosen[p] != 0 && looks[p].whole_eyes) {
            palette[0] = palette[3] = palette[7] = palette[9] = palette[11] = palette[13];
        }
    } else if (any_whole_eyes()) {
        eyes_apart(at);
    }
}

// func_800A94F4(id): an animation from the ROM. Each player's colors in it
// are the game's own Kirbys'.
static u32 animation;
HOOK("func_800A94F4") void on_animation(u32 id) { animation = id; }
HOOK_RETURN("func_800A94F4") void on_animation_loaded(void) {
    u32* const at = recomphook_get_return_ptr();
    const u32* const offsets = (const u32*)D_800D0184[3][0x10 / 4] + 0xB0;
    u32 i, words;
    s32 p;
    KirbyLook own[PLAYERS];
    if (animation != 0x300B0 || !in_minigames()) return;
    for (p = 0; p < PLAYERS; p++) {
        if (!halberd_game_kirby(p, &own[p])) return;
    }
    words = (offsets[1] - offsets[0]) / 4;
    for (i = 0; i < words; i++) {
        for (p = 0; p < PLAYERS; p++) {
            const u32 color = at[i] & 0xFFFFFF00;
            if (chosen[p] == 0 || (color != own[p].arms && color != own[p].feet)) continue;
            at[i] = (color == own[p].arms ? looks[p].arms : looks[p].feet) | (at[i] & 0xFF);
            break;
        }
    }
}

// The character select: four pictures for each player to pick from, Kirby's
// the first. One shows the color D_800E98E0 has for its object (from 1; once).
static void show_own(u32 object, u32 player) {
    if (object < 0x70) D_800E98E0[object] = player + 1;
}

// func_8017B9F4_ovl5(player, character): a picture's place, asked for as it
// is made: a Kirby is in its player's color from then.
static u32 player_now, character_now;
HOOK("func_8017B9F4_ovl5") void on_picture(u32 player, u32 character) {
    player_now = player;
    character_now = character;
}
HOOK_RETURN("func_8017B9F4_ovl5") void on_picture_placed(void) {
    if (halberd_mod_on() && character_now == KIRBY && player_now < PLAYERS) show_own(omCurrentObj[0], player_now);
}

// func_8017A070_ovl5: the color of what each player picked.
HOOK_RETURN("func_8017A070_ovl5") void on_picked(void) {
    u32 p;
    if (!halberd_mod_on()) return;
    for (p = 0; p < PLAYERS; p++) {
        if (D_8018ED18_ovl5[p] != KIRBY) continue;
        D_8018ED28_ovl5[p] = p;
        show_own(D_8018ED50_ovl5[p][KIRBY], p);
    }
}
