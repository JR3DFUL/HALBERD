// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boss Battles Extended, a mod HALBERD comes with.
//
// Boss Battles (func_800A34C8, game state 33) runs the rooms in a list, one
// after another: world, stage and area each, then -1 (D_800BE438). The options
// add more of the story's fights, where they come in the story, and shuffle
// the whole list for every run:
//   - the bosses of the first three stages, in rooms of their own between two
//     of the story's cutscenes (which the story's own loop plays, not the
//     mode): Waddle Doo in 1-1, Adeleine in 1-2 and King Dedede in 1-3;
//   - the room guarders (areas of kind 10), the fifteen that are one big
//     enemy. (4-2's and the five of 6-3 are many small ones.)
// The list is longer than the game has room for, so the mode's loop is here,
// the same but for where it reads the list.
//
// A boss leaves a crystal, and in the mode it ends the fight by itself after
// a moment (func_801D447C_ovl8), but only for the six worlds' bosses (kinds
// 0-5). Those three leave the stage's crystal shard (6-8), and the room would
// never end: theirs is taken for one of the others'.
//
// A guarder's room goes on through the door it opens (func_8021ED3C_ovl18:
// once each row of its enemies is through, D_800D6E18 as its table has it, and
// a crystal in some). In the mode the doors stay closed and no crystal comes;
// the room ends as a boss's does. The room's paths have no way out either: some
// end in one with no door before it, and 2-1's starts in one.

#include "halberd_mod.h"

typedef struct {
    s32 world, stage, area;
} Fight;

typedef struct {
    u8 rows, unk1, left_door, right_door, unk4, pad5[3];
    void* enemies;
    u8 crystal, padD[3];
    f32 crystal_at[2];
    u32 unk18;
} GuarderRoom;

typedef struct {
    u8 pad0[14];
    u16 flags;  // 1: its ends lead to another room
} PathNode;

typedef struct {
    PathNode* node;
    u32 pad4[3];
} Path;

extern s32 D_800BE438[];
extern struct {
    u32 count;
    Path* paths;
}* D_80129114;  // the room's paths
extern struct {
    u8 pad0[0x16];
    u16 kind;
}* D_801290D8;  // the room
extern s32 D_800BE4F8, D_800BE4FC, D_800BE508, D_800BE518, D_800BE534, D_800BE538;
extern s32 D_800D6B44, D_800D6B6C, D_800D6B7C, D_800D6B80, D_800D6B98, D_800D6B9C, D_800D6E54, D_800D6F3C;
extern f32 D_800D6E58, D_800D6E5C, gKirbyHp;
extern s32 gKirbyLives, gKirbyStars;
extern u32 gGameState;
extern u32* omCurrentObj;  // its slot first
extern u16 D_800E77A0[];   // by slot: which of its bank it is
extern u8 D_800E7880[];    // by slot: what kind it is
extern GuarderRoom D_80229594_ovl18[];
extern s32 D_8022BC94_ovl18;   // the room's rows of enemies
extern u8 D_8022BCD0_ovl18[];  // by row: through
u32 osGetCount(void);
void func_800A2C80(void);
void func_800A2D5C(void);
void func_800A2D68(void);
void func_800A2E98(void);
void func_800A30E8(void);
void func_800A74D8(void);
void func_800BBBA0(void);
void func_800F6AD4(s32 demo);
void func_800F6C40(s32 area, s32 unused);

#define BOSS_BATTLES 33
#define RESULTS 26
#define GUARDER_ROOMS 21
#define GUARDED 10  // a room's kind
#define MOST 32
#define OWN_ROWS 3  // of the game's list that others see (co-op: the first fight, the last one)

static const Fight kBosses[] = {{0, 0, 3}, {0, 1, 5}, {0, 2, 8}};
static const char* const kBossOptions[] = {"waddle_doo", "adeleine", "dedede"};
#define KACTI 2
static const Fight kGuarders[] = {
    {0, 0, 1},  // Big N-Z
    {0, 1, 4},  // Big Bouncy
    {1, 0, 2},  // Big Kacti
    {1, 2, 2},  // Big Fishbone
    {1, 3, 6},  // Big Spark-i
    {2, 0, 4},  // Big Tick
    {2, 1, 2},  // Big Kany
    {2, 2, 5},  // Big Kapar
    {2, 3, 4},  // Big Blowfish
    {3, 0, 3},  // Big Galbo
    {4, 0, 3},  // Big Chilly
    {4, 1, 5},  // Big Mopoo
    {4, 2, 3},  // Big Pupa
    {4, 3, 4},  // Big Burnis
    {5, 0, 1},  // Big Sawyer
};

static Fight fights[MOST];

static s32 place(const Fight* f) { return (f->world * 16 + f->stage) * 32 + f->area; }

static s32 add(s32 n, const Fight* f) {  // where it comes in the story
    s32 i = n;
    for (; i > 0 && place(&fights[i - 1]) > place(f); i--) fights[i] = fights[i - 1];
    fights[i] = *f;
    return n + 1;
}

// The fights of a run; 0: only the game's own, as they are.
static s32 make_list(void) {
    s32 i, n = 0;
    if (!halberd_mod_on()) return 0;
    for (; n < MOST - 18 && D_800BE438[3 * n] != -1; n++) fights[n] = *(const Fight*)&D_800BE438[3 * n];
    for (i = 0; i < 3; i++) {
        if (recomp_get_config_u32(kBossOptions[i])) n = add(n, &kBosses[i]);
    }
    if (recomp_get_config_u32("room_guarders")) {
        for (i = 0; i < 15; i++) n = add(n, &kGuarders[i]);
    }
    if (recomp_get_config_u32("random_order")) {
        u32 seed = osGetCount();
        for (i = n - 1; i > 0; i--) {
            s32 with;
            Fight swap;
            seed = seed * 1664525 + 1013904223;
            with = (s32)((seed >> 16) % (u32)(i + 1));
            swap = fights[i];
            fights[i] = fights[with];
            fights[with] = swap;
        }
    }
    return n;
}

REPLACE void func_800A34C8(void) {
    s32 before[3 * OWN_ROWS];
    s32 i, k, own;
    const s32 n = make_list();
    for (i = 0; i < 3 * OWN_ROWS; i++) before[i] = D_800BE438[i];
    D_800D6B6C = 2;
    gKirbyLives = 1;
    gKirbyHp = 6.0f;
    D_800D6E54 = 0;
    D_800D6E58 = 0.0f;
    D_800D6E5C = 0.0f;
    gKirbyStars = 0;
    D_800D6B7C = 0;
    D_800D6B80 = 0;
    D_800D6B44 = -1;
    for (i = 0; n != 0 ? i < n : D_800BE438[3 * i] != -1; i++) {
        const Fight f = n != 0 ? fights[i] : *(const Fight*)&D_800BE438[3 * i];
        if (n != 0) {  // for others: this one, first if it is, and whether one more comes
            own = i == 0 ? 0 : 1;
            for (k = 0; k < 3; k++) D_800BE438[k] = 127;
            *(Fight*)&D_800BE438[3 * own] = f;
            D_800BE438[3 * own + 3] = i + 1 < n ? 127 : -1;
        }
        func_800A30E8();
        func_800A2D5C();
        D_800D6B98 = f.world;
        D_800D6B9C = f.stage;
        func_800A2D68();
        // (1: in at the start of the room's first path; 2: as through a door from
        // another room, here to entrance 0: 2-1's guarder is dropped in on.)
        D_800BE518 = D_800BE4FC = place(&f) == place(&kGuarders[KACTI]) ? 2 : 1;
        D_800BE538 = 0;
        D_800D6F3C = 0;
        D_800BE534 = f.area;
        func_800BBBA0();
        func_800A2C80();
        func_800A2E98();
        func_800F6AD4(1);
        func_800A74D8();
        if (D_800BE4F8 == 6 || D_800D6B6C == 1) {  // Kirby is out, or gave up
            D_800D6B6C = 1;
            break;
        }
    }
    if (D_800D6B6C == 2 && gKirbyHp == 6.0f) D_800D6B6C = 3;
    if (n != 0) {
        for (i = 0; i < 3 * OWN_ROWS; i++) D_800BE438[i] = before[i];
    }
    gGameState = RESULTS;
}

static s32 guarders;       // a room of theirs is on, in the mode
static s32 frames_beaten;  // since they all are

// func_800F78E4: a room is loaded.
HOOK_RETURN("func_800F78E4") void on_room(void) {
    u32 i;
    if (gGameState != BOSS_BATTLES || D_801290D8->kind != GUARDED) return;
    for (i = 0; i < D_80129114->count; i++) D_80129114->paths[i].node->flags &= ~1;
}

// A guarder's room starts: its table's doors and crystal, as the game has them
// unless it is the mode's.
HOOK("func_8021ED3C_ovl18") void on_guarder_room(void) {
    static u8 doors[GUARDER_ROOMS], crystals[GUARDER_ROOMS];
    static s32 kept;
    s32 i;
    const s32 room = D_800E77A0[omCurrentObj[0]];
    if (!kept) {
        for (i = 0; i < GUARDER_ROOMS; i++) {
            doors[i] = D_80229594_ovl18[i].right_door;
            crystals[i] = D_80229594_ovl18[i].crystal;
        }
        kept = 1;
    }
    if (room >= GUARDER_ROOMS) return;
    guarders = gGameState == BOSS_BATTLES;
    frames_beaten = 0;
    D_80229594_ovl18[room].right_door = guarders ? 0 : doors[room];
    D_80229594_ovl18[room].crystal = guarders ? 0 : crystals[room];
}

// func_800F7578: every frame of a level, what comes into view.
HOOK("func_800F7578") void on_frame(void) {
    s32 i;
    if (!guarders) return;
    if (gGameState != BOSS_BATTLES || D_800BE4F8 != 1) {  // over
        guarders = 0;
        return;
    }
    for (i = 0; i < D_8022BC94_ovl18; i++) {
        if (D_8022BCD0_ovl18[i] == 0) return;
    }
    if (++frames_beaten < 90) return;  // (as long as after a boss)
    guarders = 0;
    func_800F6C40(D_800BE508 + 1, 0);
}

// func_801D447C_ovl8: the crystal a boss leaves.
HOOK("func_801D447C_ovl8") void on_crystal(void) {
    u8* kind;
    if (omCurrentObj == 0 || gGameState != BOSS_BATTLES) return;
    kind = &D_800E7880[omCurrentObj[0]];
    if (*kind >= 6 && *kind <= 8) *kind = 0;
}
