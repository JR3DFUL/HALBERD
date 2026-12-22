// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Kirby Colors, a mod HALBERD comes with: game code that runs with the
// game's own, built by build.sh.
//
// Each player's Kirby in one of the colors in colors.txt. The minigames' (model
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
    u32 whole_eyes;   // HALBERD: the whole eyes of its faces in one color
} KirbyLook;

// The runtime's and HALBERD's (recomp/src/kirby_looks.cpp).
IMPORT(u32, recomp_get_config_u32, (const char* option))
IMPORT(void*, recomphook_get_return_ptr, (void))
IMPORT(s32, halberd_mod_on, (void))
IMPORT(s32, halberd_option_line, (const char* option, char* out, s32 size))
IMPORT(void, halberd_option_unread, (const char* option))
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
// The options are Default (0), the game's own four (1 to 4) and then
// colors.txt's (which says how a line reads).

#define BLUE 0xFF000000u  // the game's own eyes
#define NONE 0xFF000000u  // no blush
typedef struct {
    u32 skin, blush, eyes, feet;
    s32 whole;  // the whole eye in the color
    u32 light;  // and its light's
} Color;

static s32 is_space(char c) { return c == ' ' || c == '\t'; }
// `word`, then the end of a word; past it if so.
static s32 take_word(const char** at, const char* word) {
    const char* c = *at;
    while (is_space(*c)) c++;
    for (; *word != 0; word++, c++) {
        if ((*c | 0x20) != *word) return 0;
    }
    if (*c != 0 && *c != ',' && !is_space(*c)) return 0;
    *at = c;
    return 1;
}
static s32 take_color(const char** at, u32* out) {
    const char* c = *at;
    u32 rgb = 0;
    s32 i;
    while (is_space(*c)) c++;
    if (*c == '#') c++;
    for (i = 0; i < 6; i++, c++) {
        const char low = *c | 0x20;
        if (*c >= '0' && *c <= '9') {
            rgb = rgb << 4 | (u32)(*c - '0');
        } else if (low >= 'a' && low <= 'f') {
            rgb = rgb << 4 | (u32)(low - 'a' + 10);
        } else {
            return 0;
        }
    }
    if (*c != 0 && *c != ',' && !is_space(*c)) return 0;
    *out = rgb;
    *at = c;
    return 1;
}
static s32 take_mark(const char** at, char mark) {
    while (is_space(**at)) (*at)++;
    if (**at != mark) return 0;
    if (mark != 0) (*at)++;
    return 1;
}
static s32 read_color(const char* at, Color* c) {
    if (!take_color(&at, &c->skin) || !take_mark(&at, ',')) return 0;
    if (take_word(&at, "none")) {
        c->blush = NONE;
    } else if (!take_color(&at, &c->blush)) {
        return 0;
    }
    if (!take_mark(&at, ',')) return 0;
    c->whole = 0;
    if (take_word(&at, "game")) {
        c->eyes = BLUE;
    } else {
        c->whole = take_word(&at, "whole");
        if (!take_color(&at, &c->eyes)) return 0;
        c->light = c->eyes;
        if (c->whole) take_color(&at, &c->light);
    }
    return take_mark(&at, ',') && take_color(&at, &c->feet) && take_mark(&at, 0);
}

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
    const u32 blush = c->blush == NONE ? c->skin : c->blush, eyes = c->eyes;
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
    if (c->whole) {  // (as HALBERD makes the faces: 13 inside, 4 the light, 7 the edge)
        l->whole_eyes = 1;
        l->body[10] = l->body[12] = l->body[13] = c5551(eyes);
        l->body[4] = c5551(c->light);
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
        const u32 c = on ? recomp_get_config_u32(options[p]) : 0;
        if (c == chosen[p]) continue;
        if (c != 0) {
            const s32 game = c <= PLAYERS ? (s32)c - 1 : 0;
            if (!halberd_game_kirby(game, &looks[p])) return;  // (not read yet)
            if (c > PLAYERS) {
                static char line[128];
                Color color;
                if (halberd_option_line(options[p], line, sizeof(line)) && read_color(line, &color)) {
                    color_look(&color, &looks[p]);
                } else {
                    halberd_option_unread(options[p]);  // (its own color then)
                    halberd_game_kirby(p, &looks[p]);
                }
            }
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
static inline s32 pixel(const u8* face, s32 i) { return (face[i >> 1] >> ((i & 1) != 0 ? 0 : 4)) & 15; }
static s32 any_whole_eyes(void) {
    s32 p;
    for (p = 0; p < PLAYERS; p++) {
        if (chosen[p] != 0 && looks[p].whole_eyes) return 1;
    }
    return 0;
}
#define SIDE 32
static void eyes_apart(u8* face) {
    // From the eyes' blue (7, 13) on through what is black, blue or light.
    const u32 eye = 1u << 1 | 1u << 4 | 1u << 7 | 1u << 10 | 1u << 12 | 1u << 13;
    static u8 seen[SIDE * SIDE];
    static u16 open[SIDE * SIDE];
    s32 i, left = 0;
    for (i = 0; i < SIDE * SIDE; i++) {
        const s32 px = pixel(face, i);
        seen[i] = px == 7 || px == 13;
        if (seen[i]) open[left++] = (u16)i;
    }
    while (left > 0) {
        const s32 at = open[--left];
        s32 x, y;
        for (y = at / SIDE - 1; y <= at / SIDE + 1; y++) {
            for (x = at % SIDE - 1; x <= at % SIDE + 1; x++) {
                const s32 j = y * SIDE + x;
                if (x < 0 || y < 0 || x >= SIDE || y >= SIDE || seen[j] || (eye >> pixel(face, j) & 1) == 0) continue;
                seen[j] = 1;
                open[left++] = (u16)j;
            }
        }
    }
    for (i = 0; i < SIDE * SIDE; i++) {
        if (seen[i] && pixel(face, i) == 1) face[i >> 1] &= (i & 1) != 0 ? 0xF0 : 0x0F;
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
