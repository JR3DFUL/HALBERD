// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: co-op (experimental). A second Kirby for controller 2,
// drawn as Keeby (yellow): START in a level drops in, holding START for two
// seconds drops out, and each Kirby has its own health ([enhancements]
// coop). As in Kirby's Return to Dream Land, the camera stays with player 1
// and a player 2 off screen for a second is brought back to them; a pit
// costs player 2 one health and brings them back; a new room brings them
// along. The game's own HUD is split between the two players (health pips
// in each player's colour, the ability box in a row for each).
//
// How. Kirby 64 has one player. Its player code keeps the player's state
// in globals (gKirbyState and friends) and, in many places, means "the
// player" by object slot 0 rather than by the object running. So the
// second Kirby is the game's own Kirby object (job kind 0x12, made with
// request_track_general as func_8011C838 does) in slot kP2Slot, and every
// time the object manager runs it (omGUpdateObj, omGDispatchProc: its
// update and its processes, threads included) it impersonates player 1:
// for that call
//   - slot 0 and slot kP2Slot trade places in every per-object array
//     (coop_arrays.inc), and the two GObjs trade objIds;
//   - the player globals (kPlayerGlobals) trade places with player 2's copy;
//   - the player's controller reads controller 2.
// Afterwards everything is traded back. The rest of the game sees player 1
// in slot 0 as always; the camera follows player 1, and each enemy goes for
// one of the two (an enemy going for player 2 runs the same way, see
// "targets"). What player
// 2 makes in its turn (its inhale, its shots: parent slot 0 then) is
// relabelled as player 2's (parent kP2Slot) and runs in player 2's place
// too, and so do the enemies it catches (the catch makes player 2 their
// parent); a catch counted on player 1 is moved to player 2.
//
// Around that:
//   - Hits. A Kirby registers its body, shots and effects in the player hit
//     lists (owner = its slot) during its own turn: player 2's entries come
//     out as slot 0 and are relabelled kP2Slot afterwards. func_801105E8,
//     which hurts "Kirby" (hard-wired to player 1), is run inside player
//     2's swap when the body hit is player 2's.
//   - Losing. func_8011D40C (out of health, or a pit) would end the level
//     for everyone; for player 2 a pit costs one health and brings them to
//     player 1, and no health left knocks them out (START brings them back).
//   - Off screen (the game's own view x projection, D_800D6ED0) for a
//     second, or very far: player 2 is moved to player 1.
//   - The hit lists have room for 5 bodies, 10 shots and 10 effects and 26
//     shapes, and the game stops (an endless loop) when one is full; player
//     2's entry is left out of a full list instead (a spare empty entry).
//   - Drawing. Kirby's light (with its hurt blink) is a global the draw
//     reads: player 2 is drawn with its own. Its model is drawn from a copy
//     with Keeby's colours.
//   - Cutscenes ([enhancements] coop_cutscenes, see "scenes"): in Kirby's
//     scripted moves and the story cutscenes he is drawn again beside
//     himself as player 2.
//
// Known limits: helpers, and bosses but Whispy Woods, are untested with two
// players.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

struct ObjectArray {
    uint32_t address;
    uint32_t element;  // bytes per slot: 1, 2, 4 or 16
};
#include "coop_arrays.inc"

struct Region {
    uint32_t address;
    uint32_t size;
};
// Player state outside the per-object arrays (addresses from the decomp's
// map, Kirby 64 US 1.0).
constexpr Region kPlayerGlobals[] = {
    {0x8012E7C0, 0x330},  // ovl2: gKirbyState, gPositionState, ability scratch, D_8012EADC/EAE0
    {0x80198820, 0x50},   // ovl3: Kirby's scalars
    {0x800D6E50, 0x8},    // gKirbyHp, D_800D6E54 (ability carried between rooms)
    {0x800D6E88, 0x3C},   // HUD targets (change_kirby_hp writes them)
    {0x800D6F10, 0x28},   // D_800D6F10/F18 (held and inhaled things), D_800D6F34
    {0x800D6FB0, 0x4},    // D_800D6FB0, D_800D6FB2
    {0x800D6FE8, 0xA},    // gKirbyController
    {0x8012D930, 0x4},    // platform flags
    {0x800D7010, 0x18},   // Kirby's light: colour and the hurt blink tint (func_80120E74), read when drawn
    {0x800D7090, 0x4},    // the enemy in Kirby's mouth (ovl7)
};

constexpr uint32_t kP2Slot = 0x6F;  // the last object slot: effects take the high ones, and skip a taken one
constexpr uint32_t kKirbyJob = 0x12;

constexpr uint32_t kGameState = 0x800BE4F0;
constexpr uint32_t kStateInLevel = 15;
constexpr uint32_t kOmCurrentObj = 0x8004A7C4;
constexpr uint32_t kJobKind = 0x800DD710;   // per slot, -1 when free
constexpr uint32_t kGObjOf = 0x800DE350;    // per slot, GObj*
constexpr uint32_t kGObjObjId = 0x00;
constexpr uint32_t kGObjOnAnimate = 0x48;
constexpr uint32_t kShadow = 0x8012E944;  // Kirby's ground shadow particle (in the player globals)
constexpr uint32_t kGObjDObj = 0x3C;       // the model's root DObj
constexpr uint32_t kDObjPosX = 0x1C, kDObjPosZ = 0x24;
constexpr uint32_t kDObjNext = 0x08, kDObjFirstChild = 0x10, kDObjDisplayList = 0x50;
constexpr uint32_t kDisplayListHead = 0x8004A3D0;  // gDisplayListHeads[0]
constexpr uint32_t kGoalPrizes = 0x801F4D68;  // D_801F4D68_ovl10[7]: the goal game's prizes (ovl10)
constexpr uint32_t kGoalState = 0x800E9C60;   // D_800E9C60, per object: the goal game's step for a Kirby
constexpr int kGoalWait = 300;                // frames the first to land waits for the other
constexpr float kPartnerSide = 6.0f;       // how far to Kirby's left the partner is drawn
constexpr uint32_t kGObjFlags = 0x44;      // bit 0: not drawn
constexpr uint32_t kShadowFlags = 0x20;    // (byte) bit 0: not drawn
constexpr uint32_t kEffectPlace = 0x4C;    // an effect generator's placement; its position at +4
constexpr uint32_t kKirbyOnAnimate = 0x8011D0FC;
constexpr uint32_t kProcGObj = 0x18;
// The player hit lists (ovl2_9.c): bodies (func_80111574), shots
// (func_801117BC) and effects such as the inhale vortex (func_80111A04).
// PlySlot entries of 0x24 bytes, owner slot at +0; all share 26 shapes.
struct HitList {
    uint32_t entries;
    uint32_t count;
    uint32_t capacity;
};
constexpr HitList kBodies{0x8012D590, 0x8012D584, 5};
constexpr HitList kShots{0x8012D648, 0x8012D588, 10};
constexpr HitList kEffects{0x8012D7B0, 0x8012D58C, 10};
constexpr uint32_t kHitStride = 0x24;
constexpr uint32_t kShapeCount = 0x8012D190;
constexpr uint32_t kShapeCapacity = 0x1A;
constexpr uint32_t kParentOf = 0x800E0D50;  // per slot: the slot of the object that made it
constexpr uint32_t kSlots = 0x70;
constexpr uint32_t kNumberInhaling = 0x8012E872;  // gKirbyState.numberInhaling (s16)
constexpr uint32_t kLight = 0x800D7010, kLightSize = 0x18;
constexpr uint32_t kHudHpTarget = 0x800D6E8C;     // s32 health the HUD heads for; change_kirby_hp does nothing while it is 0
constexpr Region kHudScreen = {0x800D6E88, 0x3C}; // (in kPlayerGlobals) the HUD's own state, but for
constexpr uint32_t kHudOwn[] = {0x800D6E8C, 0x800D6E90};  // each player's health and power targets
constexpr uint32_t kPositionState = 0x8012E968;   // gPositionState (0x5C bytes): where Kirby is on the path
constexpr uint32_t kPositionStateSize = 0x5C;
constexpr uint32_t kKirbyHp = 0x800D6E50;
constexpr uint32_t kKirbyAction = 0x8012E7C5;  // gKirbyState.action (byte)
constexpr uint32_t kPickupByte = 0x8012E7D4;   // gKirbyState.unk14: a crystal taken (1), its jingle over (2)
constexpr uint8_t kPoseAction = 0x1C;          // the action byte of the crystal pose
// The next room's world, level, area, entrance, and how it is reached
// (D_800BE52C..D_800BE538, D_800BE4FC), which func_800F9438 writes.
constexpr uint32_t kDoorTarget[5] = {0x800BE52C, 0x800BE530, 0x800BE534, 0x800BE538, 0x800BE4FC};
constexpr uint32_t kLevelEndKindAt = 0x800BE4F8;  // D_800BE4F8: 1 while the room plays
constexpr uint32_t kKirbyController = 0x800D6FE8;
constexpr uint32_t kPlayerController0 = 0x80048F20;
constexpr uint32_t kPosX = 0x800E25D0, kPosY = 0x800E2790, kPosZ = 0x800E2950;
constexpr uint32_t kCurPosX = 0x800E2B10, kCurPosY = 0x800E2CD0, kCurPosZ = 0x800E2E90;  // kPos* are the next ones
constexpr uint32_t kRailArrays[] = {0x800E5F90, 0x800E6150, 0x800E6BD0, 0x800E6D90,  // node, previous node, progress, previous
                                    kPosX, kPosY, kPosZ, kCurPosX, kCurPosY, kCurPosZ};
constexpr uint32_t kVelocities[] = {0x800E3050, 0x800E3210, 0x800E33D0};
constexpr uint32_t kSpareBodyEntry = 0x80EFFF00;
// Where a new Kirby is put (plyInit: func_800F88C8(gobj, D_800BE50C, D_800BE510)):
// the room's entry node and progress. Player 2's first runs see player 1's.
constexpr uint32_t kEntryNode = 0x800BE50C, kEntryProgress = 0x800BE510;
constexpr uint32_t kRailNode = 0x800E5F90, kRailProgress = 0x800E6BD0;
constexpr uint32_t kViewProjection = 0x800D6ED0;  // f32[4][4], the game's own (see game_code.cpp)
// The HUD (ovl1_13.c): a 320 x 48 16-bit (RGBA5551) picture the game draws
// into. Health: six 20x26 pips at x 90 + 20 i, y 4 (draw_hp_segment,
// pictures D_800D53DC[theme * 2 + filled] through func_800A8BAC); under
// them the point-star row, which is the boss's health in a boss fight; on
// the right two 24x32 ability panels at x 228 and 264, y 7 (func_800BDAA8:
// power D_800D6E90, icons D_800D55F8[power * 2 + 0/1], pictures
// D_800D5310[theme * 10 + icon]).
constexpr uint32_t kHudImage = 0x800ED510;
constexpr uint32_t kHudRowBytes = 640;
constexpr uint32_t kHudTheme = 0x800D6BB0;
constexpr uint32_t kHudPipIds = 0x800D53DC;
constexpr uint32_t kHudIconIds = 0x800D5310;
constexpr uint32_t kPowerIcons = 0x800D55F8;
constexpr uint32_t kHudPower = 0x800D6E90;
constexpr uint32_t kHudHpShown = 0x800D6EA4;
constexpr uint32_t kHudPowerDrawn = 0x800D6EA8;
constexpr uint32_t kPanelX[2] = {228, 264};
// The ability box with its white frame, in the HUD picture (x, y, w, h);
// its halves meet at line 23, the panels' middle.
constexpr uint32_t kBoxX = 220, kBoxY = 0, kBoxW = 76, kBoxH = 47, kBoxMiddle = 23;
// Health colours: player 1 Kirby's pink, player 2 Keeby's yellow.
struct Rgb {
    float r, g, b;
};
constexpr Rgb kPlayerColour[2] = {{1.00f, 0.55f, 0.74f}, {1.00f, 0.86f, 0.20f}};
// Keeby: player 2's model (gSegment4StartArray[slot], which the draw sets
// as segment 4: every list and vertex of the model is reached through it)
// is drawn from a copy whose skin is yellow, above the game's 8 MB.
constexpr uint32_t kModelOf = 0x800DF4D0;
constexpr uint32_t kKeebyPalettes = 0x80A40000;  // 32 bytes each
constexpr uint32_t kKeebyPaletteSlots = 8;
constexpr uint32_t kKeebyModels = 0x80A40400;    // kKeebyModelCopies copies
constexpr uint32_t kKeebyModelBytes = 0x10000;
constexpr uint32_t kKeebyModelCopies = 8;         // up to 0x80AC0400, below border_zoom's area

// ---------------------------------------------------------------- RDRAM
// N64Recomp keeps RDRAM as native-endian 32-bit words (byte address ^ 3).
inline uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline uint8_t& byte_at(uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}
inline uint16_t& half(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}
inline float word_float(uint8_t* rdram, uint32_t a) {
    float f;
    std::memcpy(&f, &word(rdram, a), sizeof(f));
    return f;
}

void swap_slots(uint8_t* rdram, uint32_t a, uint32_t b) {
    for (const ObjectArray& arr : kObjectArrays) {
        switch (arr.element) {
            case 1: std::swap(byte_at(rdram, arr.address + a), byte_at(rdram, arr.address + b)); break;
            case 2: std::swap(half(rdram, arr.address + 2 * a), half(rdram, arr.address + 2 * b)); break;
            default:
                for (uint32_t k = 0; k < arr.element; k += 4) {
                    std::swap(word(rdram, arr.address + arr.element * a + k), word(rdram, arr.address + arr.element * b + k));
                }
                break;
        }
    }
}

void copy_slot_word(uint8_t* rdram, uint32_t array, uint32_t from, uint32_t to) {
    word(rdram, array + 4 * to) = word(rdram, array + 4 * from);
}

// ---------------------------------------------------------------- state

struct Pad {
    uint16_t held = 0, pressed = 0, held_long = 0, released = 0;
    int8_t x = 0, y = 0;
    int repeat = 0;
};

struct Coop {
    bool active = false;
    uint32_t p2_gobj = 0;
    std::vector<uint8_t> globals;  // player 2's copy of kPlayerGlobals, in order (bytes, N64 order)
    // inside player 2's window
    bool swapped = false;
    uint32_t p1_gobj = 0;
    uint32_t counts_before[3] = {};
    std::array<bool, 0x70> free_before{};
    std::array<uint8_t, 10> saved_pad0{};
    bool knocked_out = false;
    bool fell = false;
    bool lead_fell = false;
    bool hud_split = false;  // the HUD shows both players (draw_split_hud)
    // The ability box as the HUD picture had it (its frame is part of the
    // picture), kept while it is split; empty when not kept.
    std::vector<uint16_t> hud_box;
    // Who is who. Player A plays controller 1 (pink), player B controller 2
    // (Keeby). The game's player (slot 0, "the lead") is A until A goes
    // down while B plays on: then B takes slot 0 and A comes back as the
    // partner (slot kP2Slot).
    bool lead_is_b = false;
    // A Kirby going down while the other plays on (see "lives").
    struct Down {
        bool active = false;
        bool lead = false;    // the lead's (until the other takes its place, next frame)
        uint32_t gobj = 0;    // the Kirby going down
        bool anim = false;    // through the game's death; else (a pit) out at once
        bool done = false;    // its death process is over; its animation plays on
        int shown = 0;        // frames of it since
        bool gone = false;    // out; the level's song comes back after a while
        int wait = 0;
        uint32_t song = 0;    // the level's song
        uint32_t level_end[3] = {};  // D_800D6B54, D_800D6B58, D_800BE4F8 before
    } down;
    bool final_down = false;  // both down: the game's own death, a life lost
    bool partner_door = false;  // the partner went into a door: it leads through it
    bool pose = false;          // both holding up a boss's crystal (coop_around_crystal_pose)
    bool pose_by_partner = false;  // the partner took the crystal: its pickup byte leads
    bool pose_lead_pending = false;  // the lead's pose still to start (coop_frame)
    float cam_shift[3] = {};    // where the camera leans from the lead now (eased, coop_frame)
    uint32_t partner_target[5] = {};  // where the door on the partner's piece of path leads (coop_around_door_target)
    bool partner_target_set = false;
    bool partner_through = false;     // the partner went into that door: its target stands
    bool lead_back = false;     // player A came back as the partner: it leads again once it is set up
    uint32_t boss_gobj = 0;      // the boss whose health was made more (coop_around_boss_health)
    // Health sharing (see "share"): a while after one eats, touching the
    // other gives them as much.
    struct Share {
        int frames = 0;      // left of the while
        int giver = 0;       // 0 the lead, 1 the partner
        float amount = 0.0f;
        uint32_t sparkle = 0;
        int sparkle_frames = 0;
    } share;
    float hp_seen[2] = {-1.0f, -1.0f};  // the players' health last frame (-1: not yet)
    // The goal room's game for two (see "goal").
    uint32_t goal_end = 0xFFFFFFFF;      // the level-end object the first to finish made
    uint32_t goal_prizes[7] = {};
    bool goal_prizes_restore = false;
    uint32_t boss_hp_bits = 0;   // and what it was made
    uint32_t boss_slot = 0;      // the last boss whose bar started (for the test aid)
    int boss_bar_frame = -1;
    // The partner too far away flies back to the lead as a star (see "return").
    struct Return {
        bool active = false;
        int frame = 0, frames = 0;
        float from[3] = {};
        uint32_t sparkle = 0;  // the star's sparkles (an effect generator)
    } ret;
    int stutter = 0;          // frames in which nothing runs
    uint32_t palette_src[kKeebyPaletteSlots] = {};
    // Keeby model copies: source, a checksum of its start (a model cache
    // entry can be reused for another model), last use.
    struct ModelCopy {
        uint32_t src = 0, sum = 0, used = 0;
        bool body = false;  // uses one of player 2's body palettes
    } models[kKeebyModelCopies];
    uint32_t model_tick = 0;
    std::array<uint32_t, 0x70> slot_model{};  // the source behind a slot's copy
    std::array<uint32_t, kKeebyPaletteSlots> body_palettes{};  // in player 2's own models
    int offscreen_frames = 0;
    int fresh_windows = 0;  // windows left in which player 2 starts at player 1's spot
    uint32_t saved_entry_node = 0, saved_entry_progress = 0;
    // frame bookkeeping
    Pad pad;
    int start_held = 0;
    int cooldown = 0;
    int frames = 0;
    int far_frames = 0;
};
Coop g;
std::atomic<int> g_hud_hp{-1};
int g_windows = 0;  // player 2 windows since the last trace
const bool g_trace = [] {
    const char* t = std::getenv("HALBERD_COOP_TRACE");
    return t != nullptr && t[0] == '1';
}();  // player 2's health for the HUD, -1 when not playing

recomp_func_t* g_request_track_general = nullptr;
recomp_func_t* g_crystal_pose = nullptr;  // func_8011E438, seen by coop_around_crystal_pose
recomp_func_t* g_despawn = nullptr;       // func_800B1900(slot)
recomp_func_t* g_kirby_guarded = nullptr; // func_801103C4(slot): nonzero while Kirby cannot be hurt
recomp_func_t* g_hud_picture = nullptr;   // func_800A8BAC(id): a HUD picture (16-byte header)
recomp_func_t* g_draw_pip = nullptr;      // draw_hp_segment(i, filled)
recomp_func_t* g_change_hp = nullptr;     // change_kirby_hp(f32)
recomp_func_t* g_rect_colour = nullptr;   // utilSetRectColorFullScreen(r, g, b)
recomp_func_t* g_spawn_rect = nullptr;    // utilSpawnRect(alpha, rate, end)
recomp_func_t* g_free_shadow = nullptr;   // func_800FF1CC(particle): a ground shadow given back
recomp_func_t* g_play_music = nullptr;    // play_music(player, song)
recomp_func_t* g_bgm_volume = nullptr;    // auSetBGMVolume(player, volume)
recomp_func_t* g_puff = nullptr;          // func_800FD754(kind, x, y, z): an enemy's death effect
recomp_func_t* g_effect = nullptr;        // func_800A8234(bank, layer, kind): an effect generator
recomp_func_t* g_effect_end = nullptr;    // func_800A22D4(generator)
recomp_func_t* g_play_sound = nullptr;    // play_sound(id)
recomp_func_t* g_sleep = nullptr;         // ohSleep(frames), in a process

void keeby_slot(uint8_t* rdram, uint32_t slot, bool own);  // Keeby, below
void scene_frame(uint8_t* rdram);  // scenes, below
bool scene_holds(uint8_t* rdram, uint32_t gobj);
bool scene_hides(uint8_t* rdram, uint32_t gobj);
void scene_stack_shift(uint8_t* rdram, uint32_t dobj);
void scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj);
void scene_partner_left();

size_t globals_size() {
    size_t n = 0;
    for (const Region& r : kPlayerGlobals) n += r.size;
    return n;
}

void swap_globals(uint8_t* rdram) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        for (uint32_t i = 0; i < r.size; i++) {
            std::swap(byte_at(rdram, r.address + i), g.globals[at++]);
        }
    }
}

void copy_globals_out(uint8_t* rdram) {
    g.globals.resize(globals_size());
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        for (uint32_t i = 0; i < r.size; i++) {
            g.globals[at++] = byte_at(rdram, r.address + i);
        }
    }
}

// player 2's copy of one global word (outside the window)
void set_p2_word(uint32_t address, uint32_t value) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + 4 <= r.address + r.size) {
            at += address - r.address;
            for (int i = 0; i < 4; i++) {
                g.globals[at + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
            }
            return;
        }
        at += r.size;
    }
}
uint32_t p2_word(uint32_t address) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + 4 <= r.address + r.size) {
            at += address - r.address;
            return (uint32_t(g.globals[at]) << 24) | (uint32_t(g.globals[at + 1]) << 16) |
                   (uint32_t(g.globals[at + 2]) << 8) | g.globals[at + 3];
        }
        at += r.size;
    }
    return 0;
}

// Player 2's copy of a run of global bytes, from where they are in RDRAM.
void set_p2_bytes(uint8_t* rdram, uint32_t address, uint32_t size, uint32_t from) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + size <= r.address + r.size) {
            at += address - r.address;
            for (uint32_t i = 0; i < size; i++) g.globals[at + i] = byte_at(rdram, from + i);
            return;
        }
        at += r.size;
    }
}
void get_p2_bytes(uint8_t* rdram, uint32_t address, uint32_t size, uint32_t to) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + size <= r.address + r.size) {
            at += address - r.address;
            for (uint32_t i = 0; i < size; i++) byte_at(rdram, to + i) = g.globals[at + i];
            return;
        }
        at += r.size;
    }
}

uint32_t float_bits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof(b));
    return b;
}

void write_pad(uint8_t* rdram, uint32_t address, const Pad& p) {
    half(rdram, address + 0) = p.held;
    half(rdram, address + 2) = p.pressed;
    half(rdram, address + 4) = p.held_long;
    half(rdram, address + 6) = p.released;
    byte_at(rdram, address + 8) = static_cast<uint8_t>(p.x);
    byte_at(rdram, address + 9) = static_cast<uint8_t>(p.y);
}

bool p2_alive(uint8_t* rdram) {
    return word(rdram, kJobKind + 4 * kP2Slot) == kKirbyJob && word(rdram, kGObjOf + 4 * kP2Slot) == g.p2_gobj;
}

// One region of the player globals traded with player 2's copy.
void swap_region(uint8_t* rdram, uint32_t address, uint32_t size) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + size <= r.address + r.size) {
            at += address - r.address;
            for (uint32_t i = 0; i < size; i++) std::swap(byte_at(rdram, address + i), g.globals[at + i]);
            return;
        }
        at += r.size;
    }
}

// An object player 2 made (its inhale, its shots, enemies it caught):
// parent kP2Slot. Runs as player 2's, in player 2's place.
bool owned_by_p2(uint8_t* rdram, uint32_t gobj) {
    if (!g.active || g.swapped || gobj == 0 || !p2_alive(rdram)) return false;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    return slot != 0 && slot != kP2Slot && slot < kSlots && word(rdram, kParentOf + 4 * slot) == kP2Slot &&
           word(rdram, kGObjOf + 4 * slot) == gobj;
}

// Player 2 becomes player 1 for one call (see the top of the file).
// `itself`: player 2's own object runs (not one of its belongings).
void enter(uint8_t* rdram, bool itself = true) {
    g.p1_gobj = word(rdram, kJobKind) == kKirbyJob ? word(rdram, kGObjOf) : 0;
    swap_slots(rdram, 0, kP2Slot);
    swap_globals(rdram);
    word(rdram, g.p2_gobj + kGObjObjId) = 0;
    if (g.p1_gobj != 0) {
        word(rdram, g.p1_gobj + kGObjObjId) = kP2Slot;
    }
    for (int i = 0; i < 10; i++) {
        g.saved_pad0[i] = byte_at(rdram, kPlayerController0 + i);
    }
    write_pad(rdram, kPlayerController0, g.pad);
    write_pad(rdram, kKirbyController, g.pad);
    g.counts_before[0] = word(rdram, kBodies.count);
    g.counts_before[1] = word(rdram, kShots.count);
    g.counts_before[2] = word(rdram, kEffects.count);
    for (uint32_t i = 0; i < kSlots; i++) g.free_before[i] = word(rdram, kJobKind + 4 * i) == 0xFFFFFFFF;
    if (itself && g.fresh_windows > 0) {
        g.fresh_windows--;
        g.saved_entry_node = word(rdram, kEntryNode);
        g.saved_entry_progress = word(rdram, kEntryProgress);
        word(rdram, kEntryNode) = word(rdram, kRailNode + 4 * kP2Slot);  // player 1's, in slot kP2Slot now
        word(rdram, kEntryProgress) = word(rdram, kRailProgress + 4 * kP2Slot);
    } else {
        g.saved_entry_node = g.saved_entry_progress = 0xFFFFFFFF;
    }
    g.swapped = true;
    g_windows++;
}

void leave(uint8_t* rdram) {
    // Hit list entries made just now carry slot 0: they are player 2's.
    const HitList* lists[] = {&kBodies, &kShots, &kEffects};
    for (int l = 0; l < 3; l++) {
        const uint32_t count = std::min<uint32_t>(word(rdram, lists[l]->count), lists[l]->capacity);
        for (uint32_t i = g.counts_before[l]; i < count; i++) {
            uint32_t& owner = word(rdram, lists[l]->entries + kHitStride * i);
            if (owner == 0) owner = kP2Slot;
        }
    }
    for (int i = 0; i < 10; i++) {
        byte_at(rdram, kPlayerController0 + i) = g.saved_pad0[i];
    }
    if (g.saved_entry_node != 0xFFFFFFFF) {
        word(rdram, kEntryNode) = g.saved_entry_node;
        word(rdram, kEntryProgress) = g.saved_entry_progress;
    }
    swap_globals(rdram);
    swap_slots(rdram, 0, kP2Slot);
    if (g.p1_gobj != 0) {
        word(rdram, g.p1_gobj + kGObjObjId) = 0;
    }
    // Objects made just now with parent slot 0 were made by player 2.
    for (uint32_t i = 1; i < kSlots; i++) {
        if (i != kP2Slot && g.free_before[i] && word(rdram, kJobKind + 4 * i) != 0xFFFFFFFF &&
            word(rdram, kParentOf + 4 * i) == 0) {
            word(rdram, kParentOf + 4 * i) = kP2Slot;
            if (!g.lead_is_b) keeby_slot(rdram, i, false);
        }
    }
    if (p2_alive(rdram)) {
        word(rdram, g.p2_gobj + kGObjObjId) = kP2Slot;
    } else {
        g.active = false;  // its object went away during the call
    }
    g.swapped = false;
    float hp;
    const uint32_t bits = p2_word(kKirbyHp);
    std::memcpy(&hp, &bits, sizeof(hp));
    g_hud_hp.store(g.active ? static_cast<int>(std::lround(hp)) : -1);
}

// Calls a game function from a hook, on a copy of the registers (same
// stack), so the hooked function's own registers are left as they were.
int32_t call(uint8_t* rdram, const recomp_context* ctx, recomp_func_t* f, uint32_t a0, uint32_t a1 = 0,
             uint32_t a2 = 0, uint32_t a3 = 0) {
    recomp_context c = *ctx;
    c.r4 = static_cast<gpr>(static_cast<int32_t>(a0));
    c.r5 = static_cast<gpr>(static_cast<int32_t>(a1));
    c.r6 = static_cast<gpr>(static_cast<int32_t>(a2));
    c.r7 = static_cast<gpr>(static_cast<int32_t>(a3));
    f(rdram, &c);
    return static_cast<int32_t>(c.r2);
}

void call_f(uint8_t* rdram, const recomp_context* ctx, recomp_func_t* f, float a) {
    recomp_context c = *ctx;
    c.f12.fl = a;
    f(rdram, &c);
}

void update_pad() {
    uint16_t buttons = 0;
    float x = 0.0f;
    float y = 0.0f;
    if (!halberd::input_get(1, &buttons, &x, &y)) {
        buttons = 0;
        x = y = 0.0f;
    }
    Pad& p = g.pad;
    p.pressed = buttons & ~p.held;
    p.released = p.held & ~buttons;
    // the game's auto-repeat (contpad.c): on a change, then every 4 frames after 15
    if (buttons != p.held) {
        p.held_long = p.pressed;
        p.repeat = 15;
    } else if (--p.repeat > 0) {
        p.held_long = 0;
    } else {
        p.held_long = buttons;
        p.repeat = 4;
    }
    p.held = buttons;
    p.x = static_cast<int8_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * 80.0f));
    p.y = static_cast<int8_t>(std::lround(std::clamp(y, -1.0f, 1.0f) * 80.0f));
}

void spawn(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t saved_current = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = 0;
    const int32_t slot = call(rdram, ctx, g_request_track_general, kKirbyJob, kP2Slot, kP2Slot + 1);
    word(rdram, kOmCurrentObj) = saved_current;
    if (slot != static_cast<int32_t>(kP2Slot)) {
        fprintf(stdout, "[halberd] co-op: no room for player 2 (slot taken)\n");
        fflush(stdout);
        return;
    }
    g.p2_gobj = word(rdram, kGObjOf + 4 * kP2Slot);
    word(rdram, g.p2_gobj + kGObjOnAnimate) = kKirbyOnAnimate;
    copy_globals_out(rdram);          // starts as a copy of player 1's, set up by plyInit on its first run
    set_p2_word(kKirbyHp, 0x40C00000);  // 6.0f until coop_frame sets what it gets
    set_p2_word(kHudHpTarget, 6);
    set_p2_word(kKirbyHp + 4, 0);         // no ability
    set_p2_word(kHudPower, 0);            // (its HUD copy too: player 1's was copied)
    g.active = true;
    g.knocked_out = false;
    g.final_down = false;
    g.hp_seen[0] = g.hp_seen[1] = -1.0f;  // (its health is set just after)
    g.share.frames = 0;
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);  // model caches may have moved
    for (auto& m : g.models) m = {};
    g.body_palettes.fill(0);
    g.fresh_windows = 30;  // its first frames: update and processes, plyInit among them
    g.cam_shift[0] = g.cam_shift[1] = g.cam_shift[2] = 0.0f;  // a new room: the camera starts on the lead
    g.frames = 0;
    g.far_frames = 0;
    g_hud_hp.store(6);
    fprintf(stdout, "[halberd] co-op: player 2 joined\n");
    fflush(stdout);
}

void restore_hud(uint8_t* rdram, const recomp_context* ctx);

void despawn(uint8_t* rdram, recomp_context* ctx, const char* why) {
    const bool was_alive = p2_alive(rdram);
    if (g.ret.active && was_alive && g.ret.sparkle != 0 && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, g.ret.sparkle);
    g.ret = {};
    if (g.share.sparkle != 0 && was_alive && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, g.share.sparkle);
    g.share = {};
    g.lead_back = false;
    g.pose = g.pose_by_partner = g.pose_lead_pending = false;
    g.partner_target_set = g.partner_through = false;
    if (was_alive && g_despawn != nullptr) {
        call(rdram, ctx, g_despawn, kP2Slot);
    }
    // Its ground shadow (D_8012E944, made by Kirby's init; the game only
    // gives it back when the room goes).
    if (was_alive && g_free_shadow != nullptr && p2_word(kShadow) != 0) {
        call(rdram, ctx, g_free_shadow, p2_word(kShadow));
        set_p2_word(kShadow, 0);
    }
    // What player 2 made goes with them (an enemy they were holding would
    // otherwise be pulled to an empty slot).
    for (uint32_t i = 1; i < kSlots && g_despawn != nullptr && was_alive; i++) {
        if (i != kP2Slot && word(rdram, kJobKind + 4 * i) != 0xFFFFFFFF && word(rdram, kParentOf + 4 * i) == kP2Slot) {
            call(rdram, ctx, g_despawn, i);
        }
    }
    restore_hud(rdram, ctx);
    g.active = false;
    g_hud_hp.store(-1);
    g.cooldown = 30;
    fprintf(stdout, "[halberd] co-op: player 2 left (%s)\n", why);
    fflush(stdout);
}

// Player 2 to where player 1 is on the level's path.

void catch_up(uint8_t* rdram) {
    for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, 0, kP2Slot);
    for (uint32_t a : kVelocities) word(rdram, a + 4 * kP2Slot) = 0;
    // and its own idea of where it is on the path (else it moves back)
    set_p2_bytes(rdram, kPositionState, kPositionStateSize, kPositionState);
    g.offscreen_frames = 0;
    g.far_frames = 0;
}

// Whether a slot's position is in the picture, by the game's own view x
// projection (widened as the picture is, game_code.cpp).
bool on_screen(uint8_t* rdram, uint32_t slot) {
    auto m = [&](int i, int j) { return word_float(rdram, kViewProjection + 4 * (4 * i + j)); };
    const float x = word_float(rdram, kPosX + 4 * slot);
    const float y = word_float(rdram, kPosY + 4 * slot) + 20.0f;  // Kirby's middle, not his feet
    const float z = word_float(rdram, kPosZ + 4 * slot);
    const float w = m(0, 3) * x + m(1, 3) * y + m(2, 3) * z + m(3, 3);
    if (!(w > 0.0f)) {
        return false;
    }
    const float sx = (m(0, 0) * x + m(1, 0) * y + m(2, 0) * z + m(3, 0)) / w;
    const float sy = (m(0, 1) * x + m(1, 1) * y + m(2, 1) * z + m(3, 1)) / w;
    return std::fabs(sx) <= 1.05f && std::fabs(sy) <= 1.15f;
}

float p2_health() {
    float hp;
    const uint32_t bits = p2_word(kKirbyHp);
    std::memcpy(&hp, &bits, sizeof(hp));
    return hp;
}

// ---------------------------------------------------------------- Keeby

uint16_t rgba(float r, float g, float b, uint16_t alpha);

// Kirby's skin colours (pink: a red hue, green at least 0.45 of red, not
// near black or white) made Keeby's yellow at the same brightness; the
// cheeks (redder), eyes and outlines stay.
bool is_skin(float r, float g, float b) {
    const float hi = std::max({r, g, b}), lo = std::min({r, g, b});
    const float light = (hi + lo) * 0.5f;
    return r >= g && r >= b && r > 0.0f && g >= 0.45f * r && hi - lo > 0.05f && light > 0.1f && light < 0.95f;
}
// Kirby's pink (blue at least green) made Keeby's yellow; other reddish
// colours a model shares with it (the stone form's rock) only tinted.
void keeby(float& r, float& g, float& b) {
    const float k = b >= g ? 1.0f : 0.35f;
    g += ((r + g) * 0.5f - g) * k;
    b -= b * 0.5f * k;
}
uint16_t keeby_5551(uint16_t px) {
    float r = ((px >> 11) & 31) / 31.0f, g = ((px >> 6) & 31) / 31.0f, b = ((px >> 1) & 31) / 31.0f;
    if (!is_skin(r, g, b)) return px;
    keeby(r, g, b);
    return rgba(r, g, b, px);
}

// A Keeby copy of a 16-colour palette (the body texture's TLUT), if it
// holds skin colours; 0 if it does not.
uint32_t keeby_palette(uint8_t* rdram, uint32_t src) {
    src &= 0x00FFFFFF;
    if (src + 32 > 0x00800000 || (src & 1) != 0) return 0;
    for (uint32_t i = 0; i < kKeebyPaletteSlots; i++) {
        if (g.palette_src[i] == src) return kKeebyPalettes + 32 * i;
    }
    int skin = 0;
    for (uint32_t i = 0; i < 16; i++) {
        const uint16_t px = half(rdram, 0x80000000u | (src + 2 * i));
        if (keeby_5551(px) != px) skin++;
    }
    if (skin < 3) return 0;
    uint32_t slot = 0;
    while (slot < kKeebyPaletteSlots && g.palette_src[slot] != 0) slot++;
    if (slot == kKeebyPaletteSlots) slot = 0;
    g.palette_src[slot] = src;
    const uint32_t dst = kKeebyPalettes + 32 * slot;
    for (uint32_t i = 0; i < 16; i++) half(rdram, dst + 2 * i) = keeby_5551(half(rdram, 0x80000000u | (src + 2 * i)));
    return dst;
}

uint32_t model_sum(uint8_t* rdram, uint32_t src) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 64; i += 4) sum = sum * 31 + word(rdram, src + i);
    return sum;
}

// Whether an address is in the kKeebyModelBytes of a model from `src`.
bool in_model(uint32_t a, uint32_t src) {
    const uint32_t off = (a & 0x00FFFFFF) - (src & 0x00FFFFFF);
    return (a & 0x00FFFFFF) >= (src & 0x00FFFFFF) && off < kKeebyModelBytes;
}

bool is_body_palette(uint32_t pal) {
    for (uint32_t b : g.body_palettes) {
        if (b != 0 && b == (pal & 0x00FFFFFF)) return true;
    }
    return false;
}

// A Keeby copy of a model (whatever is drawn through segment 4): body
// palette loads (G_SETTIMG of a 16-colour TLUT holding skin colours)
// pointed at yellow palettes, skin coloured primitive and environment
// colours (the arms; the goal room's Kirby, greyscale textures tinted by
// them) made yellow. Copies are kept by source and reused.
uint32_t keeby_copy(uint8_t* rdram, uint32_t src, bool own) {
    const uint32_t sum = model_sum(rdram, src);
    for (uint32_t i = 0; i < kKeebyModelCopies; i++) {
        Coop::ModelCopy& m = g.models[i];
        if (m.src == src && m.sum == sum) {
            m.used = ++g.model_tick;
            return kKeebyModels + kKeebyModelBytes * i;
        }
    }
    // Not player 2's own model: only if it shares player 2's body palette
    // (an attack drawn as Kirby), never an enemy's.
    bool body = own;
    for (uint32_t o = 0; !own && o + 8 <= kKeebyModelBytes; o += 8) {
        if (word(rdram, src + o) == 0xFD100000 && is_body_palette(word(rdram, src + o + 4))) body = true;
    }
    if (!body) return 0;
    uint32_t slot = 0;
    for (uint32_t i = 1; i < kKeebyModelCopies; i++) {
        if (g.models[i].used < g.models[slot].used) slot = i;
    }
    const uint32_t dst = kKeebyModels + kKeebyModelBytes * slot;
    std::memcpy(rdram + (dst & 0x00FFFFFF), rdram + (src & 0x00FFFFFF), kKeebyModelBytes);
    for (uint32_t o = 0; o + 8 <= kKeebyModelBytes; o += 8) {
        const uint32_t w0 = word(rdram, dst + o), w1 = word(rdram, dst + o + 4);
        if (w0 == 0xFD100000) {  // G_SETTIMG RGBA 16-bit, width 1: a TLUT load
            const uint32_t pal = keeby_palette(rdram, w1);
            if (pal != 0) {
                word(rdram, dst + o + 4) = (w1 & 0xFF000000) == 0x80000000 ? pal : (pal & 0x00FFFFFF);
                if (own && !is_body_palette(w1)) {
                    for (uint32_t& b : g.body_palettes) {
                        if (b == 0) {
                            b = w1 & 0x00FFFFFF;
                            break;
                        }
                    }
                }
            }
        } else if ((w0 >> 24) == 0xDE && (w1 >> 24) == 0x80 && in_model(w1, src)) {
            // G_DL to an absolute address in the model (the goal room's
            // model is linked so): into the copy instead.
            word(rdram, dst + o + 4) = dst + ((w1 - src) & 0x00FFFFFF);
        } else if (w0 == 0xFA000000 || w0 == 0xFB000000) {  // G_SETPRIMCOLOR, G_SETENVCOLOR (the goal room's model)
            float r = (w1 >> 24) / 255.0f, gg = ((w1 >> 16) & 0xFF) / 255.0f, b = ((w1 >> 8) & 0xFF) / 255.0f;
            if (is_skin(r, gg, b)) {
                keeby(r, gg, b);
                auto c = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
                word(rdram, dst + o + 4) = (c(r) << 24) | (c(gg) << 16) | (c(b) << 8) | (w1 & 0xFF);
            }
        }
    }
    g.models[slot] = {src, sum, ++g.model_tick, true};
    // Slots drawn from what this copy held go back to their own models.
    for (uint32_t i = 0; i < kSlots; i++) {
        if (word(rdram, kModelOf + 4 * i) == dst && g.slot_model[i] != src) {
            word(rdram, kModelOf + 4 * i) = g.slot_model[i];
            g.slot_model[i] = 0;
        }
    }
    return dst;
}

// The model a slot is drawn with, as Keeby: player 2 itself (`own`) or
// something player 2 made. Checked after their runs and before drawing,
// since an ability changes the model.
void keeby_slot(uint8_t* rdram, uint32_t slot, bool own) {
    const uint32_t cur = word(rdram, kModelOf + 4 * slot);
    if (cur == 0) return;
    const bool is_copy = cur >= kKeebyModels && cur < kKeebyModels + kKeebyModelBytes * kKeebyModelCopies;
    if (is_copy) return;
    if ((cur & 0x00FFFFFF) >= 0x00800000 || (cur & 7) != 0) return;
    const uint32_t copy = keeby_copy(rdram, cur, own);
    if (copy == 0) return;
    g.slot_model[slot] = cur;
    word(rdram, kModelOf + 4 * slot) = copy;
}

// What a Keeby draw just put in the display list (and the lists it points
// at with absolute addresses or segment 0xE, a level down): the goal room's
// Kirby has its textures set per frame (its materials) with palettes from
// the original model, so skin palettes and colours there are made Keeby's.
void keeby_emitted(uint8_t* rdram, uint32_t from, uint32_t to, int depth) {
    if (from == 0 || to <= from || to - from > 0x4000 || depth > 1) return;
    for (uint32_t a = from; a + 8 <= to; a += 8) {
        const uint32_t w0 = word(rdram, a), w1 = word(rdram, a + 4);
        const uint32_t op = w0 >> 24;
        if (w0 == 0xFD100000) {
            const uint32_t pal = keeby_palette(rdram, w1);
            if (pal != 0) word(rdram, a + 4) = (w1 & 0xFF000000) == 0x80000000 ? pal : (pal & 0x00FFFFFF);
        } else if (w0 == 0xFA000000 || w0 == 0xFB000000) {
            float r = (w1 >> 24) / 255.0f, gg = ((w1 >> 16) & 0xFF) / 255.0f, b = ((w1 >> 8) & 0xFF) / 255.0f;
            if (is_skin(r, gg, b)) {
                keeby(r, gg, b);
                auto c = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
                word(rdram, a + 4) = (c(r) << 24) | (c(gg) << 16) | (c(b) << 8) | (w1 & 0xFF);
            }
        } else if ((op == 0xDE || w0 == 0xDB060038) && (w1 >> 24) == 0x80 &&
                   !(w1 >= kKeebyModels && w1 < kKeebyModels + kKeebyModelBytes * kKeebyModelCopies)) {
            // a list built for this draw (G_DL, or segment 0xE's): up to its end
            uint32_t end = w1;
            while (end - w1 < 0x800 && (word(rdram, end) >> 24) != 0xDF) end += 8;
            keeby_emitted(rdram, w1, end, depth + 1);
        }
        if (op == 0xDF && depth > 0) break;
    }
}

// The slot drawn as Keeby when `gobj` is drawn: player B's Kirby, slot 0
// or the partner's; none (0xFFFFFFFF) for anything else.
uint32_t person_slot(uint8_t* rdram, uint32_t gobj) {
    if (!g.active) return 0xFFFFFFFF;
    if (g.lead_is_b) return gobj == word(rdram, kGObjOf) ? 0u : 0xFFFFFFFF;
    return gobj == g.p2_gobj ? kP2Slot : 0xFFFFFFFF;
}

// ---------------------------------------------------------------- HUD
//
// While player 2 plays, the HUD is split: the health row holds both
// players' pips, each half height (every other line of the game's own pip
// pictures), player 1 on top in pink and player 2 under it in yellow; the
// ability box is split the same way, player 1's power in its top half and
// player 2's in the bottom half, at half size. The point-star / boss row
// and the lives stay the game's. Drawn every frame over what the game
// draws; draw_hp_segment and func_800BDAA8 draw nothing of their own then.

uint32_t hud_picture(uint8_t* rdram, const recomp_context* ctx, uint32_t ids, uint32_t index) {
    return static_cast<uint32_t>(call(rdram, ctx, g_hud_picture, word(rdram, ids + 4 * index))) + 0x10;
}

uint16_t rgba(float r, float g, float b, uint16_t alpha) {
    auto c = [](float v) { return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 31.0f)); };
    return static_cast<uint16_t>((c(r) << 11) | (c(g) << 6) | (c(b) << 1) | (alpha & 1));
}
float luminance(uint16_t px) {
    return (0.30f * ((px >> 11) & 31) + 0.59f * ((px >> 6) & 31) + 0.11f * ((px >> 1) & 31)) / 31.0f;
}

// Pip i of a player, half height, at HUD line `top`. A filled pip is
// recoloured where it differs from the empty one (the theme's frame and
// background stay), by brightness.
void draw_half_pip(uint8_t* rdram, const recomp_context* ctx, int player, int i, bool filled, uint32_t top) {
    const uint32_t theme = word(rdram, kHudTheme);
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t src = filled ? hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1) : empty;
    const uint16_t corner = half(rdram, src);
    float brightest = 0.0f;
    if (filled) {
        for (uint32_t k = 0; k < 20 * 26; k++) {
            const uint16_t px = half(rdram, src + 2 * k);
            if (px != half(rdram, empty + 2 * k) && px != corner) brightest = std::max(brightest, luminance(px));
        }
    }
    const Rgb& tint = kPlayerColour[player];
    const uint32_t dst = kHudImage + (top * 320 + 90 + 20 * static_cast<uint32_t>(i)) * 2;
    for (uint32_t r = 0; r < 13; r++) {
        const uint32_t sr = 2 * r;
        // Behind the pips, the bar exactly as one player's (the full-size
        // empty slot, row for row), so nothing in it is squashed; only the
        // pip itself is half height.
        const uint32_t row = std::min<uint32_t>(25, top - 4 + r);
        for (uint32_t c = 0; c < 20; c++) {
            uint16_t px = half(rdram, empty + (row * 20 + c) * 2);
            const uint16_t pip = half(rdram, src + (sr * 20 + c) * 2);
            if (filled && brightest > 0.0f && pip != half(rdram, empty + (sr * 20 + c) * 2) && pip != corner) {
                const float l = std::min(1.0f, luminance(pip) / brightest * 1.05f);
                px = rgba(tint.r * l, tint.g * l, tint.b * l, pip);
            }
            half(rdram, dst + r * kHudRowBytes + c * 2) = px;
        }
    }
}

// A player's panel: its white made a pale shade of the player's colour, so
// whose ability is whose shows at a glance.
uint16_t panel_tint(uint16_t px, int player) {
    const float r = ((px >> 11) & 31) / 31.0f, g = ((px >> 6) & 31) / 31.0f, b = ((px >> 1) & 31) / 31.0f;
    if (std::min({r, g, b}) < 0.85f) return px;
    const Rgb& t = kPlayerColour[player];
    const float k = 0.35f;
    return rgba(r * (1.0f - k + k * t.r), g * (1.0f - k + k * t.g), b * (1.0f - k + k * t.b), px);
}

// The ability box (two 24x32 panels at x 228 and 264) split into rows as
// the health is: player 1's power on the top half, player 2's on the
// bottom half, each laid out as the game lays one player's out (first
// icon in the left panel, a combo's second in the right), at half size.
// The whole box's white, frame and panels, is tinted with each half's
// player colour.
void draw_ability_rows(uint8_t* rdram, const recomp_context* ctx, const uint32_t power[2]) {
    const uint32_t theme = word(rdram, kHudTheme);
    if (g.hud_box.empty()) {
        g.hud_box.resize(kBoxW * kBoxH);
        for (uint32_t y = 0; y < kBoxH; y++) {
            for (uint32_t x = 0; x < kBoxW; x++) {
                g.hud_box[y * kBoxW + x] = half(rdram, kHudImage + (kBoxY + y) * kHudRowBytes + (kBoxX + x) * 2);
            }
        }
    }
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) {
            half(rdram, kHudImage + (kBoxY + y) * kHudRowBytes + (kBoxX + x) * 2) =
                panel_tint(g.hud_box[y * kBoxW + x], kBoxY + y < kBoxMiddle ? 0 : 1);
        }
    }
    const uint32_t blank = hud_picture(rdram, ctx, kHudIconIds, theme * 10);
    for (uint32_t panel = 0; panel < 2; panel++) {
        const uint32_t dst = kHudImage + (7 * 320 + kPanelX[panel]) * 2;
        for (uint32_t r = 0; r < 32; r++) {
            for (uint32_t c = 0; c < 24; c++) {
                half(rdram, dst + r * kHudRowBytes + c * 2) = panel_tint(half(rdram, blank + (r * 24 + c) * 2), 7 + r < kBoxMiddle ? 0 : 1);
            }
        }
    }
    for (int player = 0; player < 2; player++) {
        uint32_t p = power[player] > 37 ? 0 : power[player];
        const uint32_t icons[2] = {byte_at(rdram, kPowerIcons + p * 2), byte_at(rdram, kPowerIcons + p * 2 + 1)};
        for (uint32_t panel = 0; panel < 2; panel++) {
            if (icons[panel] == 0 || icons[panel] > 9) continue;
            const uint32_t src = hud_picture(rdram, ctx, kHudIconIds, theme * 10 + icons[panel]);
            const uint32_t dst = kHudImage + ((7 + 16 * static_cast<uint32_t>(player)) * 320 + kPanelX[panel] + 6) * 2;
            for (uint32_t r = 0; r < 16; r++) {
                for (uint32_t c = 0; c < 12; c++) {
                    half(rdram, dst + r * kHudRowBytes + c * 2) =
                        panel_tint(half(rdram, src + (2 * r * 24 + 2 * c) * 2), player);
                }
            }
        }
    }
}

void draw_split_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (g_hud_picture == nullptr) return;
    g.hud_split = true;
    // Rows by player: A (pink) on top, B (Keeby yellow) below, wherever
    // they are (the lead's health and power are the game's own).
    const int lead = static_cast<int>(std::clamp<int32_t>(static_cast<int32_t>(word(rdram, kHudHpShown)), 0, 6));
    const int partner = static_cast<int>(std::lround(std::clamp(p2_health(), 0.0f, 6.0f)));
    const int hp[2] = {g.lead_is_b ? partner : lead, g.lead_is_b ? lead : partner};
    for (int i = 0; i < 6; i++) {
        draw_half_pip(rdram, ctx, 0, i, i < hp[0], 4);
        draw_half_pip(rdram, ctx, 1, i, i < hp[1], 17);
    }
    const uint32_t lead_power = word(rdram, kHudPower), partner_power = p2_word(kHudPower);
    const uint32_t power[2] = {g.lead_is_b ? partner_power : lead_power, g.lead_is_b ? lead_power : partner_power};
    draw_ability_rows(rdram, ctx, power);
    word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
}

// The HUD back as the game draws it for one player.
void restore_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (g.hud_box.size() == kBoxW * kBoxH) {
        for (uint32_t y = 0; y < kBoxH; y++) {
            for (uint32_t x = 0; x < kBoxW; x++) {
                half(rdram, kHudImage + (kBoxY + y) * kHudRowBytes + (kBoxX + x) * 2) = g.hud_box[y * kBoxW + x];
            }
        }
    }
    g.hud_box.clear();
    if (!g.hud_split) return;
    g.hud_split = false;
    const int shown = static_cast<int>(word(rdram, kHudHpShown));
    for (int i = 0; i < 6 && g_draw_pip != nullptr; i++) {
        call(rdram, ctx, g_draw_pip, static_cast<uint32_t>(i), i < shown ? 1 : 0);
    }
    word(rdram, kHudPowerDrawn) = 0xFFFFFFFF;  // the game redraws the ability panels
}

// ---------------------------------------------------------------- return
//
// A partner off screen for a second (or lost) flies back to the lead as a
// star, as a helper does in Kirby Super Star Ultra: it is hidden and held
// while the invincibility candy's sparkles (an effect generator, bank 1
// kind 7) travel from where it was to the lead, and it is set down there.
// The camera (at the two players' midpoint) follows the star.

constexpr uint32_t kPosOf[3] = {kPosX, kPosY, kPosZ};
constexpr float kCameraPartnerWeight = 0.3f;
constexpr float kCameraShiftMost = 120.0f;  // the camera never strays further from the lead
constexpr float kCameraEase = 0.08f;        // of the way to its new lean each frame (about half a second)
constexpr uint32_t kBossHp = 0x800D6E58, kBossHpMost = 0x800D6E5C;  // the boss bar's health and its start

// A boss fight: the boss bar is up with the boss still standing. The camera
// is then at the plain midpoint and nobody flies back (an arena such as
// Whispy Woods' keeps both players in it).
bool boss_fight(uint8_t* rdram) {
    return word_float(rdram, kBossHpMost) > 0.0f && word_float(rdram, kBossHp) > 0.0f;
}

constexpr float kWinSide = 50.0f;  // the partner beside the lead in the crystal pose
constexpr float kFarApart = 450.0f;         // the partner flies back past this, seen or not
constexpr float kStarHeight = 20.0f;  // the sparkles at Kirby's middle, as the candy's
constexpr float kStarFarthest = 700.0f;  // a longer way starts this far from the lead

void place_star(uint8_t* rdram, const float pos[3]) {
    const uint32_t place = g.ret.sparkle != 0 ? word(rdram, g.ret.sparkle + kEffectPlace) : 0;
    if (place == 0) return;
    word(rdram, place + 4) = float_bits(pos[0]);
    word(rdram, place + 8) = float_bits(pos[1] + kStarHeight);
    word(rdram, place + 12) = float_bits(pos[2]);
}

void show_partner(uint8_t* rdram, bool shown) {
    const uint32_t gobj = word(rdram, kGObjOf + 4 * kP2Slot);
    if (gobj != 0) {
        word(rdram, gobj + kGObjFlags) = shown ? word(rdram, gobj + kGObjFlags) & ~1u : word(rdram, gobj + kGObjFlags) | 1u;
    }
    const uint32_t shadow = p2_word(kShadow);
    if (shadow != 0) {
        uint8_t& f = byte_at(rdram, shadow + kShadowFlags);
        f = shown ? f & ~1u : f | 1u;
    }
}

void start_return(uint8_t* rdram, const recomp_context* ctx) {
    Coop::Return& r = g.ret;
    r = {};
    float d2 = 0.0f, lead[3];
    for (int k = 0; k < 3; k++) {
        lead[k] = word_float(rdram, kPosOf[k]);
        r.from[k] = word_float(rdram, kPosOf[k] + 4 * kP2Slot);
        d2 += (r.from[k] - lead[k]) * (r.from[k] - lead[k]);
    }
    float d = std::sqrt(d2);
    if (!std::isfinite(d)) {
        catch_up(rdram);  // nowhere to fly from
        return;
    }
    if (d > kStarFarthest) {
        for (int k = 0; k < 3; k++) r.from[k] = lead[k] + (r.from[k] - lead[k]) * (kStarFarthest / d);
        d = kStarFarthest;
    }
    r.active = true;
    r.frames = std::clamp(static_cast<int>(d / 15.0f), 12, 40);
    show_partner(rdram, false);
    if (g_effect != nullptr) r.sparkle = static_cast<uint32_t>(call(rdram, ctx, g_effect, 1, 1, 7));
    place_star(rdram, r.from);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: player 2 flies back to player 1 (%.0f units, %d frames)\n", d, r.frames);
        fflush(stdout);
    }
}

// `arrived`: set down by the lead; else (the partner gone with the room)
// only forgotten.
void end_return(uint8_t* rdram, const recomp_context* ctx, bool arrived) {
    Coop::Return& r = g.ret;
    if (!r.active) return;
    if (arrived) {
        if (r.sparkle != 0 && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, r.sparkle);
        catch_up(rdram);
        show_partner(rdram, true);
    }
    r = {};
}

void update_return(uint8_t* rdram, const recomp_context* ctx) {
    Coop::Return& r = g.ret;
    r.frame++;
    const float t = std::min(1.0f, static_cast<float>(r.frame) / static_cast<float>(r.frames));
    const float e = t * t * (3.0f - 2.0f * t);
    float pos[3];
    for (int k = 0; k < 3; k++) {
        pos[k] = r.from[k] + (word_float(rdram, kPosOf[k]) - r.from[k]) * e;
        word(rdram, kPosOf[k] + 4 * kP2Slot) = float_bits(pos[k]);  // (the camera follows it)
    }
    place_star(rdram, pos);
    if (r.frame >= r.frames) end_return(rdram, ctx, true);
}

// ---------------------------------------------------------------- share
//
// As in the series' co-op: for a while after a player eats something that
// heals, touching the other player (a smooch) gives them as much health,
// once. A sparkle where they meet and the health sound.

constexpr int kShareFrames = 150;        // five seconds
constexpr float kShareReach = 30.0f;     // how near the two must be
constexpr int kShareSparkleFrames = 25;
constexpr uint32_t kHealthSound = 0xD3;  // the HUD's health-up

void update_share(uint8_t* rdram, const recomp_context* ctx, float (*lead_hp)(uint8_t*), void (*set_partner)(float)) {
    Coop::Share& s = g.share;
    if (s.sparkle_frames > 0 && --s.sparkle_frames == 0 && s.sparkle != 0) {
        if (g_effect_end != nullptr) call(rdram, ctx, g_effect_end, s.sparkle);
        s.sparkle = 0;
    }
    const float hp[2] = {lead_hp(rdram), p2_health()};
    if (g.hp_seen[0] >= 0.0f) {
        for (int i = 0; i < 2; i++) {
            if (hp[i] > g.hp_seen[i] + 0.01f) {  // ate something
                s.frames = kShareFrames;
                s.giver = i;
                s.amount = hp[i] - g.hp_seen[i];
            }
        }
    }
    if (s.frames > 0) {
        s.frames--;
        const int taker = 1 - s.giver;
        float d2 = 0.0f, mid[3];
        for (int k = 0; k < 3; k++) {
            const float a = word_float(rdram, kPosOf[k]), b = word_float(rdram, kPosOf[k] + 4 * kP2Slot);
            d2 += (a - b) * (a - b);
            mid[k] = (a + b) * 0.5f;
        }
        if (hp[taker] < 6.0f && hp[taker] > 0.0f && d2 < kShareReach * kShareReach) {
            const float gain = std::min(s.amount, 6.0f - hp[taker]);
            if (taker == 0) {
                if (g_change_hp != nullptr) call_f(rdram, ctx, g_change_hp, gain);  // (the HUD fills, with its sound)
            } else {
                set_partner(hp[1] + gain);
                if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kHealthSound);
            }
            if (s.sparkle == 0 && g_effect != nullptr) {
                s.sparkle = static_cast<uint32_t>(call(rdram, ctx, g_effect, 1, 1, 7));
                const uint32_t place = s.sparkle != 0 ? word(rdram, s.sparkle + kEffectPlace) : 0;
                if (place != 0) {
                    word(rdram, place + 4) = float_bits(mid[0]);
                    word(rdram, place + 8) = float_bits(mid[1] + kStarHeight);
                    word(rdram, place + 12) = float_bits(mid[2]);
                }
                s.sparkle_frames = kShareSparkleFrames;
            }
            s.frames = 0;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: health shared, %.0f to the %s\n", gain, taker == 0 ? "lead" : "partner");
                fflush(stdout);
            }
        }
    }
    g.hp_seen[0] = lead_hp(rdram);
    g.hp_seen[1] = p2_health();
}

// ---------------------------------------------------------------- lives
//
// Joining takes half the lead's health (it is how a player comes back,
// too). A Kirby that goes down while the other plays on (Down) goes
// through the game's own death -- its animation and cry, the death music a
// little quieter -- without what would end the level (the world held, the
// screen dark, the level's end), then goes in the puff enemies go in. If
// it was the lead, the other takes its place at once. When both are down
// the game's own death runs whole: that costs a life.

constexpr uint32_t kSongNow = 0x800D6B44;       // D_800D6B44: the song play_music started last
constexpr uint32_t kLevelEnd = 0x800D6B54;      // D_800D6B54: the level is ending
constexpr uint32_t kLevelEndTimer = 0x800D6B58; // D_800D6B58: frames to the fade
constexpr uint32_t kLevelEndKind = 0x800BE4F8;  // D_800BE4F8: 6, Kirby is out
constexpr uint32_t kDeathSong = 5;
constexpr uint32_t kBgmVolume = 0x7800;         // the game's music volume
constexpr uint32_t kDownBgmVolume = 0x5400;     // the death music while the other plays on
constexpr int kDownShown = 90;                  // frames of the death animation (the game's wait before its fade)
constexpr int kSongBackAfter = 60;              // and then of the death music

float lead_health(uint8_t* rdram) {
    return word_float(rdram, kKirbyHp);
}

void set_partner_health(float hp) {
    set_p2_word(kKirbyHp, float_bits(hp));
    set_p2_word(kHudHpTarget, static_cast<uint32_t>(static_cast<int32_t>(hp)));
}

bool going_down() {
    return g.down.active && !g.down.gone;
}

bool partner_playing(uint8_t* rdram) {
    return g.active && p2_alive(rdram) && !(going_down() && !g.down.lead);
}

// The slot of the Kirby going down.
uint32_t down_slot() {
    return g.down.lead ? 0u : kP2Slot;
}

// Whether the game is running the Kirby going down (its death process).
bool in_down(uint8_t* rdram) {
    return going_down() && word(rdram, kOmCurrentObj) == g.down.gobj;
}

void begin_down(uint8_t* rdram, const recomp_context* ctx, bool lead, uint32_t gobj, bool anim) {
    end_return(rdram, ctx, true);
    // (a song kept from a down before, whose death music may still play)
    const uint32_t song = g.down.active ? g.down.song : word(rdram, kSongNow);
    g.down = {};
    g.down.active = true;
    g.down.lead = lead;
    g.down.gobj = gobj;
    g.down.anim = anim;
    g.down.done = !anim;
    g.down.song = song;
    g.down.level_end[0] = word(rdram, kLevelEnd);
    g.down.level_end[1] = word(rdram, kLevelEndTimer);
    g.down.level_end[2] = word(rdram, kLevelEndKind);
    g.stutter = 6;  // a moment's freeze, and a dark flash
    if (g_rect_colour != nullptr && g_spawn_rect != nullptr) {
        call(rdram, ctx, g_rect_colour, 0, 0, 0);
        call(rdram, ctx, g_spawn_rect, 0x80, static_cast<uint32_t>(-6), 0);  // fading out over ~20 frames
    }
    if (!anim && g_bgm_volume != nullptr && g_play_music != nullptr) {  // (the death plays it itself)
        call(rdram, ctx, g_bgm_volume, 0, kDownBgmVolume);
        call(rdram, ctx, g_play_music, 0, kDeathSong);
    }
    fprintf(stdout, "[halberd] co-op: player %c is down\n", (lead != g.lead_is_b) ? 'A' : 'B');
    if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: lead %d anim %d gobj %08X song %u\n", lead, anim, gobj, song);
    fflush(stdout);
}

// The death left the level ending (as it does when Kirby is out): it goes on.
void undo_level_end(uint8_t* rdram) {
    if (!g.down.active || g.final_down || g.down.level_end[2] == 6) return;
    if (word(rdram, kLevelEndKind) == 6) {
        word(rdram, kLevelEnd) = g.down.level_end[0];
        word(rdram, kLevelEndTimer) = g.down.level_end[1];
        word(rdram, kLevelEndKind) = g.down.level_end[2];
    }
}

// Slot 0 and the partner trade places for good: the partner carries on
// as the game's player, with its controller.
void swap_roles(uint8_t* rdram) {
    const uint32_t lead_gobj = word(rdram, kGObjOf), partner_gobj = word(rdram, kGObjOf + 4 * kP2Slot);
    for (uint32_t k = 0; k < 3; k++) {  // the camera stays put: from the new lead, it leans the difference
        const float d = word_float(rdram, kPosOf[k]) - word_float(rdram, kPosOf[k] + 4 * kP2Slot);
        if (std::isfinite(d)) g.cam_shift[k] += d;
    }
    // The HUD's state stays with the screen (lives, what it shows); only
    // the players' health and power targets trade places.
    uint32_t screen[kHudScreen.size / 4];
    for (uint32_t i = 0; i < kHudScreen.size / 4; i++) screen[i] = word(rdram, kHudScreen.address + 4 * i);
    swap_slots(rdram, 0, kP2Slot);
    swap_globals(rdram);
    for (uint32_t i = 0; i < kHudScreen.size / 4; i++) {
        const uint32_t a = kHudScreen.address + 4 * i;
        if (std::find(std::begin(kHudOwn), std::end(kHudOwn), a) == std::end(kHudOwn)) word(rdram, a) = screen[i];
    }
    word(rdram, partner_gobj + kGObjObjId) = 0;
    word(rdram, lead_gobj + kGObjObjId) = kP2Slot;
    g.p2_gobj = lead_gobj;
    for (uint32_t i = 1; i < kSlots; i++) {
        if (i == kP2Slot) continue;
        uint32_t& parent = word(rdram, kParentOf + 4 * i);
        if (parent == 0) {
            parent = kP2Slot;
        } else if (parent == kP2Slot) {
            parent = 0;
        }
    }
    for (const HitList* list : {&kBodies, &kShots, &kEffects}) {
        const uint32_t count = std::min<uint32_t>(word(rdram, list->count), list->capacity);
        for (uint32_t i = 0; i < count; i++) {
            uint32_t& owner = word(rdram, list->entries + kHitStride * i);
            if (owner == 0) {
                owner = kP2Slot;
            } else if (owner == kP2Slot) {
                owner = 0;
            }
        }
    }
    std::swap(g.slot_model[0], g.slot_model[kP2Slot]);
    g.lead_is_b = !g.lead_is_b;
    halberd::input_swap_players(g.lead_is_b);
    g.hud_split = false;
}

// Once a frame while a Kirby is down (and, gone, until its song is over).
void update_down(uint8_t* rdram, recomp_context* ctx) {
    Coop::Down& d = g.down;
    undo_level_end(rdram);
    if (!d.gone) {
        if (d.lead && p2_alive(rdram) && !g.final_down) {
            swap_roles(rdram);  // the one who plays on takes slot 0; the one going down is the partner now
            d.lead = false;
        }
        if (d.lead) {  // no one to play on after all: the death runs whole
            g.final_down = true;
            return;
        }
        if (!p2_alive(rdram) || word(rdram, kGObjOf + 4 * kP2Slot) != d.gobj) {
            d.gone = true;  // the room went, and the Kirby with it
            g.active = false;
        } else if (d.done && (!d.anim || ++d.shown >= kDownShown)) {
            // Out in the puff enemies go in (their usual death effect, kind 0).
            if (d.anim && g_puff != nullptr) {
                call(rdram, ctx, g_puff, 0, word(rdram, kPosX + 4 * kP2Slot), word(rdram, kPosY + 4 * kP2Slot),
                     word(rdram, kPosZ + 4 * kP2Slot));
            }
            despawn(rdram, ctx, "down; START to come back");
            g.cooldown = 60;
            d.gone = true;
        }
        return;
    }
    if (++d.wait < kSongBackAfter && !g.final_down) return;
    // The level's song again (unless something else plays now).
    if (!g.final_down && g_bgm_volume != nullptr && g_play_music != nullptr) {
        call(rdram, ctx, g_bgm_volume, 0, kBgmVolume);
        if (word(rdram, kSongNow) == kDeathSong && d.song != kDeathSong) call(rdram, ctx, g_play_music, 0, d.song);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: song %u again (was %u)\n", d.song, word(rdram, kSongNow));
            fflush(stdout);
        }
    }
    d = {};
}

// A pit for the lead while the partner plays on: one health and back to
// the partner.
void lead_to_partner(uint8_t* rdram) {
    for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, kP2Slot, 0);
    for (uint32_t a : kVelocities) word(rdram, a) = 0;
    get_p2_bytes(rdram, kPositionState, kPositionStateSize, kPositionState);
}

// ---------------------------------------------------------------- friendly fire
//
// [enhancements] coop_friendly_fire: a Kirby's copy-ability attacks (its
// shots and effects, and the drill's body) hurt the other Kirby as an
// enemy's touch would. Not the inhale, the air puff, the jump's hit or a
// spat star (an enemy let out of Kirby's mouth: its entry is the enemy's,
// from ovl7), nor Kirby's own body (gKirbyState.unk15C, armoured or not).
//
// The game tests hits from the enemy's side only: in its turn an enemy
// puts its shapes in the enemy list (func_80111C88) and tests them against
// the player lists (func_80110B00 shots, func_80110FD4 effects,
// func_80110150 bodies); a player body it touches is hurt by func_801105E8
// (attacker, body, contact). Here, once a frame before the lists are
// cleared (they still hold the frame just run), each attack of one Kirby
// is tested against the other Kirby's body with the game's own test
// (func_8010FC30, the attack laid out as an enemy's entry), and a hit goes
// through func_801105E8 -- health, knockback, the hurt action and its
// invincibility -- in the hurt Kirby's place (coop_around_hurt).
//
// What is an ability's attack is told by the entry's template (the
// PlyEntry the hit list wraps were given): a shot or effect of Kirby's own,
// in ovl3's data, but for these; a body only the drill's.
constexpr uint32_t kKirbyDataStart = 0x80190310, kKirbyDataEnd = 0x80196DD0;  // ovl3_DATA_START/END
constexpr uint32_t kNotAbility[] = {
    0x80190B28,  // the air puff (func_8015B060_ovl3)
    0x80190F2C,  // the jump's hit (func_8016EE5C_ovl3)
    0x80191044,  // the inhale (func_801636A4_ovl3, made by the inhale's effect)
};
constexpr uint32_t kDrillBody = 0x8019071C;  // D_8019071C_ovl3 (func_80183A1C_ovl3)
constexpr uint32_t kInhaleKind = 2;           // an effect's kind byte (+9) for the inhale (func_80111184)
constexpr uint32_t kFfAttack = 0x80EFFE00;    // the attack as an enemy's entry (CollSlot, 0x28 bytes)
constexpr uint32_t kFfContact = 0x80EFFE40;   // where func_8010FC30 writes the contact (0x24 bytes)
constexpr float kFfDamage = 1.0f;             // an enemy's touch
constexpr uint32_t kHitResult = 0x800E83E0;   // D_800E83E0, per object: a hit's outcome
constexpr uint32_t kBumpedAction = 0x15;      // gKirbyState.action while knocked back unhurt

recomp_func_t* g_overlap = nullptr;  // func_8010FC30(player entry, enemy entry, contact)
recomp_func_t* g_hurt = nullptr;     // func_801105E8(attacker, body, contact): coop_around_hurt

// The template each entry of this frame's lists was made from (0: unknown).
uint32_t g_hit_from[3][10] = {};

const HitList* const kHitLists[3] = {&kBodies, &kShots, &kEffects};

void note_hit_template(const HitList& list, uint32_t entry, uint32_t from) {
    const uint32_t i = (entry - list.entries) / kHitStride;
    if (entry < list.entries || i >= list.capacity || (entry - list.entries) % kHitStride != 0) return;
    g_hit_from[&list == &kBodies ? 0 : &list == &kShots ? 1 : 2][i] = from;
}

bool ability_attack(uint8_t* rdram, int l, uint32_t i) {
    const uint32_t from = g_hit_from[l][i];
    if (l == 0) return from == kDrillBody;
    if (from < kKirbyDataStart || from >= kKirbyDataEnd) return false;
    if (std::find(std::begin(kNotAbility), std::end(kNotAbility), from) != std::end(kNotAbility)) return false;
    return !(l == 2 && byte_at(rdram, kHitLists[l]->entries + kHitStride * i + 9) == kInhaleKind);
}

// The Kirby (one of `kirbies`) an entry's owner is, or made it; kSlots if none.
uint32_t kirby_behind(uint8_t* rdram, uint32_t owner, const uint32_t* kirbies, size_t n) {
    if (owner >= kSlots || word(rdram, kJobKind + 4 * owner) == 0xFFFFFFFF) return kSlots;
    for (size_t k = 0; k < n; k++) {
        if (owner == kirbies[k]) return owner;
    }
    const uint32_t parent = word(rdram, kParentOf + 4 * owner);
    for (size_t k = 0; k < n; k++) {
        if (parent == kirbies[k]) return parent;
    }
    return kSlots;
}

// Whether Kirby `d` cannot be hurt now (func_801103C4, as coop_around_hurt
// asks it), in its place.
bool cannot_hurt(uint8_t* rdram, recomp_context* ctx, uint32_t d) {
    if (d != 0) enter(rdram, false);
    const bool guarded = !(word_float(rdram, kKirbyHp) > 0.0f) || byte_at(rdram, kKirbyAction) == kBumpedAction ||
                         (g_kirby_guarded != nullptr && call(rdram, ctx, g_kirby_guarded, 0) != 0);
    if (d != 0) leave(rdram);
    return guarded;
}

// Once a frame (coop_frame, before func_801114E0 clears the lists).
void friendly_fire(uint8_t* rdram, recomp_context* ctx) {
    if (!halberd::settings().coop_friendly_fire || g_overlap == nullptr || g_hurt == nullptr) return;
    if (!partner_playing(rdram) || going_down() || g.ret.active || g.pose || word(rdram, kLevelEndKindAt) != 1) return;
    const uint32_t kirbies[] = {0, kP2Slot};  // every playing Kirby's slot
    constexpr size_t n = sizeof(kirbies) / sizeof(kirbies[0]);
    const uint32_t bodies = std::min<uint32_t>(word(rdram, kBodies.count), kBodies.capacity);
    for (uint32_t d : kirbies) {
        uint32_t body = 0;
        for (uint32_t i = 0; i < bodies && body == 0; i++) {
            const uint32_t e = kBodies.entries + kHitStride * i;
            if (word(rdram, e) == d && !ability_attack(rdram, 0, i)) body = e;
        }
        if (body == 0 || (word(rdram, body + 0x10) & 0x80000000u) != 0) continue;  // none, or guarded (its own attack)
        bool hit = false;
        for (int l = 0; l < 3 && !hit; l++) {
            const uint32_t count = std::min<uint32_t>(word(rdram, kHitLists[l]->count), kHitLists[l]->capacity);
            for (uint32_t i = 0; i < count && !hit; i++) {
                const uint32_t e = kHitLists[l]->entries + kHitStride * i;
                const uint32_t owner = word(rdram, e);
                const uint32_t a = kirby_behind(rdram, owner, kirbies, n);
                if (a == kSlots || a == d || !ability_attack(rdram, l, i) || (word(rdram, e + 0x10) & 0x40000000u) != 0) {
                    continue;
                }
                // The attack as an enemy's entry: id, (grab bits), damage,
                // class, flags, immunities, then its shapes.
                const uint32_t at[10] = {owner, 0, float_bits(kFfDamage), 0, 0, 0, 0,
                                         word(rdram, e + 0x18), word(rdram, e + 0x1C), word(rdram, e + 0x20)};
                for (uint32_t k = 0; k < 10; k++) word(rdram, kFfAttack + 4 * k) = at[k];
                for (uint32_t k = 0; k < 9; k++) word(rdram, kFfContact + 4 * k) = 0;
                for (uint32_t k = 0; k < 3; k++) {  // (the attack's place, should the test not write one)
                    word(rdram, kFfContact + 0x18 + 4 * k) = word(rdram, kPosOf[k] + 4 * owner);
                }
                if (call(rdram, ctx, g_overlap, body, kFfAttack, kFfContact) == 0) continue;
                hit = true;
                if (cannot_hurt(rdram, ctx, d)) break;
                // Hurt in the hurt Kirby's place (where slot 0 and its slot
                // trade places), with the attacker running, as an enemy would.
                word(rdram, kFfAttack) = d != 0 && owner == 0 ? d : owner;
                const float before = d == 0 ? lead_health(rdram) : p2_health();
                const uint32_t saved_current = word(rdram, kOmCurrentObj);
                word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * a);
                word(rdram, kHitResult + 4 * d) = 0;
                call(rdram, ctx, g_hurt, kFfAttack, body, kFfContact);
                word(rdram, kOmCurrentObj) = saved_current;
                if (g_trace && word(rdram, kHitResult + 4 * d) != 0) {
                    fprintf(stdout, "[halberd] co-op trace: friendly fire: slot %02X's %s %08X (by %02X) hits %02X: result %X, health %.0f -> %.0f\n",
                            owner, l == 0 ? "body" : l == 1 ? "shot" : "effect", g_hit_from[l][i], a, d,
                            word(rdram, kHitResult + 4 * d), before, d == 0 ? lead_health(rdram) : p2_health());
                    fflush(stdout);
                }
            }
        }
    }
}

// ---------------------------------------------------------------- gulp
//
// A Kirby inhaling with the other in front of it catches it as it would an
// enemy: the other is pulled into its mouth and held there (left out of
// the object manager, its controller with it), and the game's own star
// for no power (func_801BBFE4_ovl7, the "dump star", power 0) stands in
// for it in the mouth (process func_801A9618_ovl7, as when Kirby takes its
// ability out, func_80174504_ovl3). The holder's inhale ends on it
// (numberInhaling / numberInhaled, func_80172AE4_ovl3), so from there on it
// is the game's own mouthful:
//   - B spits it (func_80173CB4_ovl3, unkD 6): the star flies as any spit
//     star (func_801AA914_ovl7) and hurts what it hits; the one inside
//     comes out where it ends, one health less if it hit an enemy (the
//     star's hit word D_800E83E0, which func_80110E94 sets for a player
//     shot that hit).
//   - Down swallows it (func_80170794_ovl3): the gulp adds gKirbyState.unk84
//     to the holder's health (func_801708A0_ovl3), which holds the other's
//     health, and unkD 7 ends the star; the other goes down (START brings
//     it back).
//   - Anything else that ends the star lets the other out by the holder.
// The one held is a partner: a lead caught is made the partner first
// (swap_roles). One Gulp per partner.

constexpr uint32_t kKsActionChange = 0x8012E7C0;  // gKirbyState.actionChange (word)
constexpr uint32_t kKsMouth = 0x8012E7C4;   // unk4: 1 something in the mouth, 2 held up
constexpr uint32_t kKsPrevAction = 0x8012E7C6;
constexpr uint32_t kKsFood = 0x8012E7C8;    // unk8
constexpr uint32_t kKsMouthful = 0x8012E7CD;  // unkD: what the mouthful does (6 spat, 7 swallowed)
constexpr uint32_t kKsScripted = 0x8012E7D7;  // unk17
constexpr uint32_t kKsHurt = 0x8012E7E4;    // unk24, bit 0: hurt
constexpr uint32_t kKsScene = 0x8012E7E8;   // unk28
constexpr uint32_t kKsDone = 0x8012E7F0;    // unk30: the action's coroutine is through
constexpr uint32_t kKsTurning = 0x8012E7F4;
constexpr uint32_t kKsSwallowHp = 0x8012E844;  // unk84 (f32): health the gulp gives
constexpr uint32_t kKsAbility = 0x8012E850;
constexpr uint32_t kKsInhaledData = 0x8012E868;  // inhaledEntityData: what is in the mouth (kept between rooms)
constexpr uint32_t kKsInhaling = 0x8012E870;     // isInhaling (byte)
constexpr uint32_t kKsNumberInhaled = 0x8012E874;  // s16, after numberInhaling
constexpr uint8_t kInhaleAction = 0x18, kSwallowAction = 0x10;
constexpr uint8_t kNotCaught[] = {0x15, 0x16, 0x17, 0x1C, 0x1D, 0x1F};  // hurt, out, a crystal, a door, a scene
constexpr uint32_t kHeading = 0x800E17D0;   // per slot: the way Kirby faces on the ground, (sin, cos)
constexpr uint32_t kFacing = 0x800E6A10;    // per slot: +1 / -1 along the path
constexpr uint32_t kGuarded = 0x800E7CE0;   // per slot: frames it cannot be hurt
constexpr uint32_t kHitWord = 0x800E83E0;   // per slot: what a shot hit
constexpr uint32_t kKnockDir = 0x800E85A0;  // per slot: which way a hurt Kirby is knocked
constexpr uint32_t kCatchArg = 0x800E8220;  // D_800E8220, per slot
constexpr uint32_t kProcessOf = 0x800DE510; // gEntityGObjProcessArray
constexpr uint32_t kStarJob = 0x1F;
constexpr uint32_t kInMouth = 0x801A9618;   // func_801A9618_ovl7: a star made in the mouth
constexpr uint32_t kDObjPosY = 0x20, kDObjScale = 0x40;
constexpr uint32_t kPauseObj = 0x800BE544;  // D_800BE544: the pause screen's object while paused
constexpr float kStarRise = 20.0f;   // a spit star flies this far above Kirby's feet (func_801ABBA0_ovl7)
constexpr float kGulpReach = 100.0f;  // the inhale's reach in front, to the side, below and above
constexpr float kGulpSide = 40.0f, kGulpBelow = 30.0f, kGulpAbove = 40.0f;
constexpr int kPullFrames = 12;
constexpr int kFlyMost = 150;  // a star that never ends lets its passenger out anyway

struct Gulp {
    enum Phase { kNone, kPull, kMouth, kFlying } phase = kNone;
    uint32_t victim = kP2Slot;  // the partner held
    uint32_t victim_gobj = 0;
    uint32_t star = 0, star_gobj = 0;  // the dump star standing in for it
    int frames = 0;
    float from[3] = {};
    float scale[3] = {1.0f, 1.0f, 1.0f};  // its model's, before
    float hp = 0.0f;           // its health when caught (the gulp gives it)
    bool swallowing = false;   // the lead swallowing it (the gulp, or its star told to go)
    bool hit = false;          // the star hit an enemy
    uint32_t rail[4] = {};     // where the star was last on the path, and its position
    float at[3] = {};
    float facing = 1.0f;
    // where it was caught: its place on the path, and its idea of it
    uint32_t caught_rail[std::size(kRailArrays)] = {};
    std::array<uint8_t, kPositionStateSize> caught_state{};
};
enum class Out { kByLead, kAtStar, kWhereCaught };
Gulp g_gulp;  // (the one partner)
constexpr uint32_t kRailNodes[4] = {0x800E5F90, 0x800E6150, 0x800E6BD0, 0x800E6D90};

recomp_func_t* g_dump_star = nullptr;     // func_801BBFE4_ovl7(power)
recomp_func_t* g_assign_process = nullptr;  // assign_new_process_entry(process, function)

// Bytes of a Kirby's player globals (big-endian): the lead's in place, the
// partner's in its copy.
uint8_t* p2_global(uint32_t address) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address < r.address + r.size) return &g.globals[at + (address - r.address)];
        at += r.size;
    }
    return nullptr;
}
uint32_t ks_get(uint8_t* rdram, bool lead, uint32_t address, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        const uint8_t* p = lead ? &byte_at(rdram, address + i) : p2_global(address + i);
        v = (v << 8) | (p != nullptr ? *p : 0);
    }
    return v;
}
void ks_set(uint8_t* rdram, bool lead, uint32_t address, int n, uint32_t v) {
    for (int i = n - 1; i >= 0; i--, v >>= 8) {
        uint8_t* p = lead ? &byte_at(rdram, address + i) : p2_global(address + i);
        if (p != nullptr) *p = static_cast<uint8_t>(v);
    }
}
float ks_float(uint8_t* rdram, bool lead, uint32_t address) {
    const uint32_t b = ks_get(rdram, lead, address, 4);
    float f;
    std::memcpy(&f, &b, sizeof(f));
    return f;
}

bool gulp_active() {
    return g_gulp.phase != Gulp::kNone;
}
// The partner held (pulled in, in the mouth or flying): its runs are left out.
bool gulp_holds(uint32_t gobj) {
    return gulp_active() && gobj != 0 && gobj == g_gulp.victim_gobj;
}

uint32_t victim_dobj(uint8_t* rdram) {
    return g_gulp.victim_gobj != 0 ? word(rdram, g_gulp.victim_gobj + kGObjDObj) : 0;
}
void set_victim_scale(uint8_t* rdram, const float s[3]) {
    const uint32_t d = victim_dobj(rdram);
    for (int k = 0; d != 0 && k < 3; k++) word(rdram, d + kDObjScale + 4 * k) = float_bits(s[k]);
}

// A Kirby inhaling with nothing in its mouth or on the way to it.
bool gulp_inhaling(uint8_t* rdram, bool lead) {
    return ks_get(rdram, lead, kKirbyAction, 1) == kInhaleAction && ks_get(rdram, lead, kKsInhaling, 1) != 0 &&
           ks_get(rdram, lead, kKsDone, 4) == 0 && ks_get(rdram, lead, kKsMouth, 1) == 0 &&
           ks_get(rdram, lead, kNumberInhaling, 4) == 0 && ks_get(rdram, lead, kKsScripted, 1) == 0 &&
           ks_get(rdram, lead, kKsFood, 1) == 0 && ks_get(rdram, lead, kKsAbility, 4) == 0;
}

bool gulp_catchable(uint8_t* rdram, bool lead, uint32_t slot) {
    const float hp = lead ? lead_health(rdram) : p2_health();
    const uint8_t action = static_cast<uint8_t>(ks_get(rdram, lead, kKirbyAction, 1));
    const uint32_t counts = ks_get(rdram, lead, kNumberInhaling, 4);
    return hp > 0.0f && std::find(std::begin(kNotCaught), std::end(kNotCaught), action) == std::end(kNotCaught) &&
           word(rdram, kGuarded + 4 * slot) == 0 && ks_get(rdram, lead, kKsScripted, 1) == 0 &&
           ks_get(rdram, lead, kKsScene, 4) == 0 && (counts >> 16) == (counts & 0xFFFF);
}

// Whether `to` is in the inhale of `from`.
bool gulp_in_reach(uint8_t* rdram, uint32_t from, uint32_t to) {
    const float th = word_float(rdram, kHeading + 4 * from);
    const float fx = std::sin(th), fz = std::cos(th);
    const float dx = word_float(rdram, kPosX + 4 * to) - word_float(rdram, kPosX + 4 * from);
    const float dy = word_float(rdram, kPosY + 4 * to) - word_float(rdram, kPosY + 4 * from);
    const float dz = word_float(rdram, kPosZ + 4 * to) - word_float(rdram, kPosZ + 4 * from);
    const float along = dx * fx + dz * fz, side = std::fabs(dx * fz - dz * fx);
    if (g_trace && g.frames % 10 == 0) {
        fprintf(stdout, "[halberd] co-op trace: gulp: slot %u inhales, heading %.2f, other %.1f ahead %.1f aside %.1f up\n",
                from, th, along, side, dy);
        fflush(stdout);
    }
    return std::isfinite(along + side + dy) && along > -8.0f && along < kGulpReach && side < kGulpSide &&
           dy > -kGulpBelow && dy < kGulpAbove;
}

void gulp_mouth(uint8_t* rdram, float out[3]) {
    const float th = word_float(rdram, kHeading);
    out[0] = word_float(rdram, kPosX) + 8.0f * std::sin(th);
    out[1] = word_float(rdram, kPosY) + 10.0f;
    out[2] = word_float(rdram, kPosZ) + 8.0f * std::cos(th);
}

void gulp_victim_at(uint8_t* rdram, const float p[3], bool model) {
    const uint32_t v = g_gulp.victim;
    for (int k = 0; k < 3; k++) {
        word(rdram, kPosOf[k] + 4 * v) = float_bits(p[k]);
        word(rdram, (k == 0 ? kCurPosX : k == 1 ? kCurPosY : kCurPosZ) + 4 * v) = float_bits(p[k]);
    }
    const uint32_t d = victim_dobj(rdram);
    if (model && d != 0) {
        word(rdram, d + kDObjPosX) = float_bits(p[0]);
        word(rdram, d + kDObjPosY) = float_bits(p[1]);
        word(rdram, d + kDObjPosZ) = float_bits(p[2]);
    }
}

void gulp_show_shadow(uint8_t* rdram, bool shown) {
    const uint32_t shadow = p2_word(kShadow);
    if (shadow != 0) {
        uint8_t& f = byte_at(rdram, shadow + kShadowFlags);
        f = shown ? f & ~1u : f | 1u;
    }
}

// The partner starts on its way into the lead's mouth.
void gulp_begin(uint8_t* rdram) {
    Gulp& u = g_gulp;
    u = {};
    u.phase = Gulp::kPull;
    u.victim = kP2Slot;
    u.victim_gobj = g.p2_gobj;
    u.hp = p2_health();
    for (int k = 0; k < 3; k++) u.from[k] = word_float(rdram, kPosOf[k] + 4 * kP2Slot);
    const uint32_t d = victim_dobj(rdram);
    for (int k = 0; d != 0 && k < 3; k++) u.scale[k] = word_float(rdram, d + kDObjScale + 4 * k);
    for (size_t i = 0; i < std::size(kRailArrays); i++) u.caught_rail[i] = word(rdram, kRailArrays[i] + 4 * kP2Slot);
    for (uint32_t i = 0; i < kPositionStateSize; i++) u.caught_state[i] = *p2_global(kPositionState + i);
    gulp_show_shadow(rdram, false);
    half(rdram, kNumberInhaling) = static_cast<uint16_t>(half(rdram, kNumberInhaling) + 1);  // on its way, as an enemy
    fprintf(stdout, "[halberd] co-op: player %c inhales player %c\n", g.lead_is_b ? 'B' : 'A', g.lead_is_b ? 'A' : 'B');
    fflush(stdout);
}

// The partner out of the mouth: by the lead, where the star ended, or
// where it was caught (the pull stopped; the lead fell, and comes back by
// it); hurt (one health) when the star hit an enemy.
void gulp_let_out(uint8_t* rdram, recomp_context* ctx, Out where, bool hurt) {
    Gulp& u = g_gulp;
    const uint32_t v = u.victim;
    const bool at_star = where == Out::kAtStar;
    catch_up(rdram);  // the lead's place and its idea of it
    if (where == Out::kWhereCaught) {
        for (size_t i = 0; i < std::size(kRailArrays); i++) word(rdram, kRailArrays[i] + 4 * v) = u.caught_rail[i];
        for (uint32_t i = 0; i < kPositionStateSize; i++) *p2_global(kPositionState + i) = u.caught_state[i];
        gulp_victim_at(rdram, u.from, true);
    }
    if (at_star) {
        float d[3];
        const float p[3] = {u.at[0], u.at[1] - kStarRise, u.at[2]};
        for (int k = 0; k < 3; k++) d[k] = p[k] - word_float(rdram, kPosOf[k]);
        for (int i = 0; i < 4; i++) word(rdram, kRailNodes[i] + 4 * v) = u.rail[i];
        gulp_victim_at(rdram, p, true);
        word(rdram, kFacing + 4 * v) = float_bits(u.facing);
        // its idea of where it is, moved as far (gPositionState: feet and head,
        // their ground x/z, their heights)
        auto shift = [&](uint32_t off, float by) {
            const uint32_t a = kPositionState + off;
            ks_set(rdram, false, a, 4, float_bits(ks_float(rdram, false, a) + by));
        };
        if (std::isfinite(d[0] + d[1] + d[2])) {
            for (int k = 0; k < 3; k++) {
                shift(0x04 + 4 * k, d[k]);
                shift(0x28 + 4 * k, d[k]);
            }
            shift(0x34, d[0]), shift(0x38, d[2]), shift(0x3C, d[0]), shift(0x40, d[2]);
            shift(0x44, d[1]), shift(0x48, d[1]);
        }
    }
    set_victim_scale(rdram, u.scale);
    show_partner(rdram, true);
    if (hurt && g_change_hp != nullptr) {
        // As the game hurts Kirby (func_801105E8): its health, the hurt
        // action (or out of health, the death), knocked back from the enemy.
        enter(rdram);
        recomp_context c = *ctx;
        c.f12.fl = -1.0f;
        g_change_hp(rdram, &c);
        const bool out = static_cast<int32_t>(c.r2) <= 0;
        byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
        word(rdram, kKsActionChange) = out ? 0x16 : 0x14;
        byte_at(rdram, kKirbyAction) = out ? 0x17 : 0x16;
        word(rdram, kKsHurt) |= 1u;
        word(rdram, kKsTurning) &= ~7u;
        word(rdram, kKnockDir) = u.facing < 0.0f ? 1u : 0xFFFFFFFFu;
        leave(rdram);
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: gulp: partner out %s (x %.1f y %.1f)%s, health %.1f\n",
                at_star ? "where the star ended" : where == Out::kByLead ? "by the lead" : "where it was caught",
                word_float(rdram, kPosX + 4 * v), word_float(rdram, kPosY + 4 * v), hurt ? ", hurt" : "", p2_health());
        fflush(stdout);
    }
    u = {};
}

// The dump star (power 0) in the lead's mouth, as func_80174504_ovl3 makes
// one: the lead current, the star's catch argument 1, its process the
// mouth's.
int32_t gulp_mouth_star(uint8_t* rdram, recomp_context* ctx) {
    if (g_dump_star == nullptr || g_assign_process == nullptr) return -1;
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);
    int32_t star = call(rdram, ctx, g_dump_star, 0);
    if (star > 0 && static_cast<uint32_t>(star) < kSlots && word(rdram, kJobKind + 4 * star) == kStarJob) {
        word(rdram, kCatchArg + 4 * star) = 1;
        call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * star), kInMouth);
    } else {
        star = -1;
    }
    word(rdram, kOmCurrentObj) = saved;
    return star;
}

// A pull that stopped: no longer on its way to the lead's mouth.
void gulp_pull_undo(uint8_t* rdram) {
    if (half(rdram, kKsNumberInhaled) < half(rdram, kNumberInhaling)) {
        half(rdram, kNumberInhaling) = static_cast<uint16_t>(half(rdram, kNumberInhaling) - 1);
    }
}

bool gulp_star_alive(uint8_t* rdram) {
    const Gulp& u = g_gulp;
    return u.star < kSlots && word(rdram, kJobKind + 4 * u.star) == kStarJob && word(rdram, kGObjOf + 4 * u.star) == u.star_gobj;
}

// Once a frame (coop_frame), before a Kirby going down is seen to.
void update_gulp(uint8_t* rdram, recomp_context* ctx) {
    Gulp& u = g_gulp;
    if (gulp_active() && (!g.active || !p2_alive(rdram) || g.p2_gobj != u.victim_gobj)) {
        // The partner went (dropped out, a new room): the health it would
        // have given goes too.
        if (u.phase == Gulp::kMouth) {
            word(rdram, kKsSwallowHp) = float_bits(std::max(0.0f, word_float(rdram, kKsSwallowHp) - u.hp));
        }
        if (g_trace) fprintf(stdout, "[halberd] co-op trace: gulp: over (the partner went)\n");
        u = {};
        return;
    }
    if (!g.active || !p2_alive(rdram) || g.globals.empty() || static_cast<int32_t>(word(rdram, kPauseObj)) > 0) return;
    if (gulp_active() && u.phase != Gulp::kFlying && (g.lead_fell || g.pose)) {
        // The lead fell (it comes back by the partner) or holds up a crystal.
        if (u.phase == Gulp::kMouth) {
            word(rdram, kKsSwallowHp) = float_bits(std::max(0.0f, word_float(rdram, kKsSwallowHp) - u.hp));
        } else {
            gulp_pull_undo(rdram);
        }
        gulp_let_out(rdram, ctx, g.lead_fell ? Out::kWhereCaught : Out::kByLead, false);
        return;
    }
    switch (u.phase) {
        case Gulp::kNone: {
            if (g.ret.active || g.down.active || g.final_down || g.pose || g.lead_back || g.partner_door ||
                g.fresh_windows > 0 || g.stutter > 0) {
                return;
            }
            // The lead inhales the partner, or the partner the lead (who is
            // made the partner first).
            for (int who = 0; who < 2; who++) {
                const bool lead = who == 0;
                const uint32_t from = lead ? 0 : kP2Slot, to = lead ? kP2Slot : 0;
                if (!gulp_inhaling(rdram, lead) || !gulp_catchable(rdram, !lead, to) || !gulp_in_reach(rdram, from, to)) {
                    continue;
                }
                if (!lead) swap_roles(rdram);
                gulp_begin(rdram);
                return;
            }
            return;
        }
        case Gulp::kPull: {
            // Pulled to the lead's mouth, shrinking, as an enemy is; in once there.
            const bool inhaling = byte_at(rdram, kKirbyAction) == kInhaleAction && byte_at(rdram, kKsInhaling) != 0 &&
                                  byte_at(rdram, kKsMouth) == 0 && !going_down();
            int32_t star = -1;
            if (inhaling && ++u.frames >= kPullFrames) star = gulp_mouth_star(rdram, ctx);
            if (!inhaling || (u.frames >= kPullFrames && star <= 0)) {
                gulp_pull_undo(rdram);
                if (g_trace) fprintf(stdout, "[halberd] co-op trace: gulp: the pull stopped (star %d)\n", star);
                gulp_let_out(rdram, ctx, Out::kWhereCaught, false);
                return;
            }
            if (u.frames < kPullFrames) {
                const float t = static_cast<float>(u.frames) / kPullFrames, e = t * t * (3.0f - 2.0f * t);
                float to[3], p[3], s[3];
                gulp_mouth(rdram, to);
                for (int k = 0; k < 3; k++) {
                    p[k] = u.from[k] + (to[k] - u.from[k]) * e;
                    s[k] = u.scale[k] * (1.0f - 0.8f * e);
                }
                gulp_victim_at(rdram, p, true);
                set_victim_scale(rdram, s);
                return;
            }
            // In: the lead's inhale ends on the star (its mouth full), and
            // swallowing gives the partner's health.
            u.star = static_cast<uint32_t>(star);
            u.star_gobj = word(rdram, kGObjOf + 4 * u.star);
            half(rdram, kKsNumberInhaled) = static_cast<uint16_t>(half(rdram, kKsNumberInhaled) + 1);
            word(rdram, kKsSwallowHp) = float_bits(word_float(rdram, kKsSwallowHp) + u.hp);
            word(rdram, kKsInhaledData) = 0;
            show_partner(rdram, false);
            set_victim_scale(rdram, u.scale);
            catch_up(rdram);
            u.phase = Gulp::kMouth;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: gulp: in the mouth (star slot %u, health %.1f to give)\n", u.star, u.hp);
                fflush(stdout);
            }
            return;
        }
        case Gulp::kMouth: {
            if (going_down()) {  // the lead going down lets it out (where it was caught, from a pit)
                gulp_let_out(rdram, ctx, g.down.anim ? Out::kByLead : Out::kWhereCaught, false);
                return;
            }
            catch_up(rdram);
            const bool alive = gulp_star_alive(rdram);
            const int8_t mouthful = static_cast<int8_t>(byte_at(rdram, kKsMouthful));
            u.swallowing = byte_at(rdram, kKirbyAction) == kSwallowAction || mouthful == 7;
            if (!alive) {
                if (!u.swallowing) {
                    word(rdram, kKsSwallowHp) = float_bits(std::max(0.0f, word_float(rdram, kKsSwallowHp) - u.hp));
                    gulp_let_out(rdram, ctx, Out::kByLead, false);
                    return;
                }
                // Swallowed: the lead has its health (the gulp), the partner goes down.
                fprintf(stdout, "[halberd] co-op: player %c swallowed player %c (health now %.1f)\n",
                        g.lead_is_b ? 'B' : 'A', g.lead_is_b ? 'A' : 'B', lead_health(rdram));
                fflush(stdout);
                const uint32_t gobj = u.victim_gobj;
                u = {};
                set_partner_health(0.0f);
                begin_down(rdram, ctx, false, gobj, false);
                return;
            }
            if (byte_at(rdram, kKsMouth) == 0 && !u.swallowing) {  // spat (or thrown): it flies
                word(rdram, kKsSwallowHp) = float_bits(std::max(0.0f, word_float(rdram, kKsSwallowHp) - u.hp));
                u.phase = Gulp::kFlying;
                u.frames = 0;
                u.hit = false;
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: gulp: spat (mouthful %d, star hit word %08X)\n", mouthful,
                            word(rdram, kHitWord + 4 * u.star));
                    fflush(stdout);
                }
            }
            return;
        }
        case Gulp::kFlying: {
            const bool alive = gulp_star_alive(rdram);
            if (alive) {
                for (int i = 0; i < 4; i++) u.rail[i] = word(rdram, kRailNodes[i] + 4 * u.star);
                for (int k = 0; k < 3; k++) u.at[k] = word_float(rdram, kPosOf[k] + 4 * u.star);
                u.facing = word_float(rdram, kFacing + 4 * u.star) < 0.0f ? -1.0f : 1.0f;
                if (u.frames > 0 && word(rdram, kHitWord + 4 * u.star) != 0 && !u.hit) {
                    u.hit = true;
                    if (g_trace) {
                        fprintf(stdout, "[halberd] co-op trace: gulp: the star hit (%08X) at x %.1f\n",
                                word(rdram, kHitWord + 4 * u.star), u.at[0]);
                        fflush(stdout);
                    }
                }
                for (int i = 0; i < 4; i++) word(rdram, kRailNodes[i] + 4 * u.victim) = u.rail[i];
                const float p[3] = {u.at[0], u.at[1] - kStarRise, u.at[2]};
                gulp_victim_at(rdram, p, false);  // (the camera leans its way)
            }
            if (!alive || ++u.frames > kFlyMost || going_down() || g.lead_fell) {
                gulp_let_out(rdram, ctx, u.frames > 0 ? Out::kAtStar : Out::kByLead, u.hit);
            }
            return;
        }
    }
}

// ---------------------------------------------------------------- targets
//
// Each enemy goes for one Kirby, chosen at random among those playing when
// it first runs; a boss (or a miniboss) chooses again every while. The
// enemy code means "the player" by slot 0 and the player globals
// (eneGetPlayerHeight, eneCheckNearPlayer, func_8019A7E8_ovl7, the path
// distance func_800F9828(self, 0), Whispy Woods' func_801DB5C8_ovl11,
// gKirbyState), so an enemy going for a partner runs as the partner does:
// for each of its calls slot 0 and the partner's slot trade places in the
// per-object arrays, and the player globals with the partner's copy (a
// grab holds the partner, a hurt hurts it). What an enemy makes (its
// shots, a boss's parts: parent an enemy) goes for whom its maker goes
// for. Not traded:
//   - its checks against the players' hit lists (func_80110150 bodies,
//     func_80110B00 shots, func_80110FD4 effects such as the inhale), which
//     hold the Kirbys' own slots and hurt a body hit there (func_801105E8):
//     they run with everything traded back, and once one finds a hit the
//     rest of the call is the game's own (a catch, a blow, as without
//     co-op);
//   - what a Kirby made or holds (its parent, or its parent's, a Kirby);
//   - a boss outside its fight (bar not up yet, or down): its entrance and
//     its end are the lead's;
//   - while the partner is not playing (away, down, flying back, just
//     come): its enemies go for the lead meanwhile.

constexpr uint32_t kEnemyJobFirst = 0x17, kEnemyJobLast = 0x1A;  // (D_800D4FD0) enemies, minibosses, bosses, their shots
constexpr uint32_t kMinibossJob = 0x18, kBossJob = 0x19;
constexpr int kRepickFrames = 240, kRepickSpread = 180;  // a boss chooses again after 8 to 14 seconds
constexpr uint32_t kNoSlot = 0xFFFFFFFF;
constexpr int kPartnersMost = 3;
// (for the trace) D_800E7730 (u8) and D_800E77A0 (u16): an entity's bank and
// kind; D_800E6A10: which way along its path it faces; gEntitiesAngleYArray.
constexpr uint32_t kEntityBank = 0x800E7730, kEntityKind = 0x800E77A0, kAngleY = 0x800E41D0;

struct Target {
    uint32_t gobj = 0;         // the object it was chosen for (0: none yet)
    uint32_t kirby = 0;        // slot 0 (the lead) or a partner's slot
    uint32_t maker = kNoSlot;  // it follows its maker while that lives
    uint32_t maker_gobj = 0;
    bool boss = false;         // a boss, or made by one
    bool chosen = false;       // among two or more (else the lead alone played: it chooses again)
    int repick = -1;           // the frame a boss chooses again
};
std::array<Target, kSlots> g_targets;
int g_target_frames = 0;
uint32_t g_target_rand = std::random_device{}() | 1u;
// Test aid: HALBERD_COOP_TEST_TARGET=1: every enemy goes for the lead; 2: for player 2.
const int g_target_test = [] {
    const char* t = std::getenv("HALBERD_COOP_TEST_TARGET");
    return t != nullptr ? std::atoi(t) : 0;
}();

// An enemy's call running as a partner's.
struct View {
    bool on = false;
    uint32_t partner = 0;
    uint32_t lead_gobj = 0, partner_gobj = 0;
} g_view;

bool enemy_job(uint32_t job) {
    return job >= kEnemyJobFirst && job <= kEnemyJobLast;
}

// The partners' slots an enemy may go for now (one partner: player 2's).
int target_partners(uint8_t* rdram, uint32_t out[]) {
    int n = 0;
    if (partner_playing(rdram) && !going_down() && !g.ret.active && g.fresh_windows == 0 && !g.globals.empty()) {
        out[n++] = kP2Slot;
    }
    return n;
}

uint32_t target_random() {
    uint32_t& x = g_target_rand;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

// One of the Kirbys playing, at random; `chosen`: there was a choice.
uint32_t pick_kirby(uint8_t* rdram, bool& chosen) {
    uint32_t partners[kPartnersMost];
    const int n = target_partners(rdram, partners);
    chosen = n > 0;
    if (n == 0 || g_target_test == 1) return 0;
    if (g_target_test == 2) return partners[0];
    const uint32_t k = target_random() % static_cast<uint32_t>(n + 1);
    return k == 0 ? 0u : partners[k - 1];
}

// Whether a Kirby made or holds the object (its parent, or its parent's).
bool kirbys(uint8_t* rdram, uint32_t slot) {
    for (int depth = 0; depth < 3; depth++) {
        const uint32_t parent = word(rdram, kParentOf + 4 * slot);
        if (parent >= kSlots || parent == slot) return false;
        if (word(rdram, kJobKind + 4 * parent) == kKirbyJob) return true;
        slot = parent;
    }
    return false;
}

void trace_target(uint8_t* rdram, uint32_t slot, const char* what) {
    if (!g_trace) return;
    const Target& t = g_targets[slot];
    fprintf(stdout, "[halberd] co-op trace: enemy %02X (job %X, kind %u/%u, parent %d) %s %s%s\n", slot,
            word(rdram, kJobKind + 4 * slot), byte_at(rdram, kEntityBank + slot), half(rdram, kEntityKind + 2 * slot),
            static_cast<int32_t>(word(rdram, kParentOf + 4 * slot)), what, t.kirby == 0 ? "the lead" : "the partner",
            t.maker != kNoSlot ? " (its maker's)" : "");
    fflush(stdout);
}

// The Kirby an enemy goes for (slot 0 or a partner's), chosen on its first run.
uint32_t enemy_target(uint8_t* rdram, uint32_t slot, uint32_t gobj, int depth) {
    Target& t = g_targets[slot];
    if (t.gobj != gobj) {
        const uint32_t job = word(rdram, kJobKind + 4 * slot);
        t = {};
        t.gobj = gobj;
        t.boss = job == kMinibossJob || job == kBossJob;
        const uint32_t maker = word(rdram, kParentOf + 4 * slot);
        const uint32_t maker_gobj = maker < kSlots ? word(rdram, kGObjOf + 4 * maker) : 0;
        if (maker < kSlots && maker != slot && maker_gobj != 0 && depth < 4 && enemy_job(word(rdram, kJobKind + 4 * maker))) {
            t.maker = maker;
            t.maker_gobj = maker_gobj;
            t.kirby = enemy_target(rdram, maker, maker_gobj, depth + 1);
            t.boss = t.boss || g_targets[maker].boss;
            t.chosen = true;  // (its maker's)
        } else {
            t.kirby = pick_kirby(rdram, t.chosen);
            if (t.boss) t.repick = g_target_frames + kRepickFrames + static_cast<int>(target_random() % kRepickSpread);
        }
        if (t.chosen) trace_target(rdram, slot, "goes for");
    }
    if (t.maker != kNoSlot) {
        if (depth < 4 && word(rdram, kGObjOf + 4 * t.maker) == t.maker_gobj) {
            t.kirby = enemy_target(rdram, t.maker, t.maker_gobj, depth + 1);
        } else {
            t.maker = kNoSlot;  // its maker is gone: it keeps its last choice
        }
    } else if (!t.chosen || (t.repick >= 0 && g_target_frames >= t.repick)) {
        const uint32_t was = t.kirby;
        const bool first = !t.chosen;
        t.kirby = pick_kirby(rdram, t.chosen);
        if (t.repick >= 0) t.repick = g_target_frames + kRepickFrames + static_cast<int>(target_random() % kRepickSpread);
        if (first && t.chosen) {
            trace_target(rdram, slot, "goes for");
        } else if (t.kirby != was) {
            trace_target(rdram, slot, "turns to");
        }
    }
    return t.kirby;
}

// The partner's slot an object's call runs as (an enemy going for that
// partner), or 0: as it is.
uint32_t runs_as(uint8_t* rdram, uint32_t gobj) {
    if (g.swapped || g_view.on || gobj == 0) return 0;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot == 0 || slot >= kSlots || word(rdram, kGObjOf + 4 * slot) != gobj) return 0;
    if (!enemy_job(word(rdram, kJobKind + 4 * slot)) || kirbys(rdram, slot)) return 0;
    const uint32_t kirby = enemy_target(rdram, slot, gobj, 0);
    if (kirby == 0 || (g_targets[slot].boss && !boss_fight(rdram))) return 0;
    uint32_t partners[kPartnersMost];
    const int n = target_partners(rdram, partners);
    for (int i = 0; i < n; i++) {
        if (partners[i] == kirby) return kirby;
    }
    return 0;
}

// Slot 0 and a partner trade places (the per-object arrays, the player
// globals, the two GObjs' objIds), and back.
void view_enter(uint8_t* rdram, uint32_t partner) {
    g_view.partner = partner;
    g_view.lead_gobj = word(rdram, kGObjOf);
    g_view.partner_gobj = word(rdram, kGObjOf + 4 * partner);
    swap_slots(rdram, 0, partner);
    swap_globals(rdram);  // (player 2's copy: the one partner)
    word(rdram, g_view.partner_gobj + kGObjObjId) = 0;
    word(rdram, g_view.lead_gobj + kGObjObjId) = partner;
    g_view.on = true;
}

void view_leave(uint8_t* rdram) {
    swap_globals(rdram);
    swap_slots(rdram, 0, g_view.partner);
    word(rdram, g_view.partner_gobj + kGObjObjId) = g_view.partner;
    word(rdram, g_view.lead_gobj + kGObjObjId) = 0;
    g_view.on = false;
}

// An object's update or process: an enemy going for a partner as above.
void run_enemy(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    const uint32_t partner = runs_as(rdram, gobj);
    if (partner == 0 || word(rdram, kGObjOf) == 0 || word(rdram, kGObjOf + 4 * partner) == 0) {
        original(rdram, ctx);
        return;
    }
    view_enter(rdram, partner);
    original(rdram, ctx);
    if (g_view.on) view_leave(rdram);
}

// Once a frame (coop_frame).
void update_targets(uint8_t* rdram) {
    g_target_frames++;
    if (!g_trace || g_target_frames % 30 != 0 || !g.active) return;
    // Where the enemies are and whom they go for (L, P), which way they
    // face, and how far a boss is turned from each Kirby (degrees).
    std::string line;
    char item[64];
    for (uint32_t s = 1; s < kSlots; s++) {
        const Target& t = g_targets[s];
        if (t.gobj == 0 || t.gobj != word(rdram, kGObjOf + 4 * s) || !enemy_job(word(rdram, kJobKind + 4 * s))) continue;
        snprintf(item, sizeof(item), " %02X:%c x%.0f %c", s, t.kirby == 0 ? 'L' : 'P', word_float(rdram, kPosX + 4 * s),
                 word_float(rdram, kFacing + 4 * s) < 0.0f ? '<' : '>');
        line += item;
        if (t.boss && t.maker == kNoSlot) {
            for (uint32_t k : {0u, kP2Slot}) {
                const float dx = word_float(rdram, kPosX + 4 * k) - word_float(rdram, kPosX + 4 * s);
                const float dz = word_float(rdram, kPosZ + 4 * k) - word_float(rdram, kPosZ + 4 * s);
                const float d = std::atan2(dx, dz) - word_float(rdram, kAngleY + 4 * s);
                snprintf(item, sizeof(item), " %c%.0f", k == 0 ? 'L' : 'P', std::fabs(std::remainder(d, 6.2831853f)) * 57.29578f);
                line += item;
            }
        }
    }
    if (line.empty()) return;
    fprintf(stdout, "[halberd] co-op trace: enemies (lead x%.0f, partner x%.0f):%s\n", word_float(rdram, kPosX),
            word_float(rdram, kPosX + 4 * kP2Slot), line.c_str());
    fflush(stdout);
}

} // namespace

void halberd::coop_gulp_bind(recomp_func_t* dump_star, recomp_func_t* assign_process) {
    g_dump_star = dump_star;
    g_assign_process = assign_process;
}

void halberd::coop_bind(recomp_func_t* request_track_general, recomp_func_t* despawn, recomp_func_t* kirby_guarded,
                        recomp_func_t* hud_picture, recomp_func_t* draw_pip, recomp_func_t* change_hp,
                        recomp_func_t* rect_colour, recomp_func_t* spawn_rect, recomp_func_t* free_shadow,
                        recomp_func_t* play_music, recomp_func_t* bgm_volume, recomp_func_t* puff,
                        recomp_func_t* effect, recomp_func_t* effect_end, recomp_func_t* sound,
                        recomp_func_t* sleep) {
    g_play_sound = sound;
    g_sleep = sleep;
    g_effect = effect;
    g_effect_end = effect_end;
    g_play_music = play_music;
    g_bgm_volume = bgm_volume;
    g_puff = puff;
    g_free_shadow = free_shadow;
    g_change_hp = change_hp;
    g_rect_colour = rect_colour;
    g_spawn_rect = spawn_rect;
    g_request_track_general = request_track_general;
    g_despawn = despawn;
    g_kirby_guarded = kirby_guarded;
    g_hud_picture = hud_picture;
    g_draw_pip = draw_pip;
}

void halberd::coop_bind_friendly_fire(recomp_func_t* overlap, recomp_func_t* hurt) {
    g_overlap = overlap;
    g_hurt = hurt;
}

// draw_hp_segment(i, filled) and func_800BDAA8 (the ability panels): the
// game's own HUD drawing, which the split HUD replaces while it is up.
void halberd::coop_around_hud_pip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.hud_split && !g.swapped) return;
    original(rdram, ctx);
}
void halberd::coop_around_hud_power(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.hud_split && !g.swapped) {
        word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
        return;
    }
    original(rdram, ctx);
}

// Once per level frame, before the objects update (entry of func_800F61A0).
void update_camera_shift(uint8_t* rdram);

void halberd::coop_frame(uint8_t* rdram, recomp_context* ctx) {
    update_pad();
    update_targets(rdram);
    scene_frame(rdram);
    if (g_trace) {  // the lead's actions and the game state, as they change
        static uint32_t seen = ~0u;
        const uint32_t now = (word(rdram, 0x800BE508) << 24) | (word(rdram, kGameState) << 16) |
                             (byte_at(rdram, kKirbyAction) << 8) | (word(rdram, 0x800D6FB0) & 0xFF);
        if (now != seen) {
            seen = now;
            fprintf(stdout, "[halberd] co-op trace: area %u, state %u, lead action %u, mode %u, frame %d\n", now >> 24,
                    (now >> 16) & 0xFF, (now >> 8) & 0xFF, now & 0xFF, g.frames);
            fflush(stdout);
        }
    }
    // The crystal pose: the partner's copy of the pickup byte (gKirbyState
    // unk14, which the pose waits on) follows the lead's, which the crystal
    // sets; over when the lead's pose is.
    if (word(rdram, kLevelEndKindAt) != 1) g.partner_through = g.partner_target_set = false;  // the room changes
    if (g.pose) {
        if (!g.active || byte_at(rdram, kKirbyAction) != kPoseAction) {
            g.pose = false;
        } else if (g.pose_by_partner) {
            word(rdram, kPickupByte) = (word(rdram, kPickupByte) & 0x00FFFFFFu) | (p2_word(kPickupByte) & 0xFF000000u);
        } else {
            set_p2_word(kPickupByte, (p2_word(kPickupByte) & 0x00FFFFFFu) | (word(rdram, kPickupByte) & 0xFF000000u));
        }
    }
    // Test aid: HALBERD_COOP_TEST_BOSS_KO=<frames>: that long after a boss's
    // bar starts, the boss takes all its health as damage (D_800EC660).
    if (const char* t = std::getenv("HALBERD_COOP_TEST_BOSS_KO"); t != nullptr && g.boss_bar_frame >= 0 &&
                                                                  g.frames >= g.boss_bar_frame + std::atoi(t)) {
        g.boss_bar_frame = -1;
        word(rdram, 0x800EC660 + 4 * g.boss_slot) = float_bits(9999.0f);
        if (word_float(rdram, 0x800D70D8) > 0.0f) {  // Whispy Woods: its health, and a hit for its second half
            word(rdram, 0x800D70D8) = float_bits(0.0f);
            word(rdram, 0x800E98E0 + 4 * g.boss_slot) = 1;
        }
    }
    if (g.cooldown > 0) g.cooldown--;
    const bool in_level = word(rdram, kGameState) == kStateInLevel;
    const bool p1 = word(rdram, kJobKind) == kKirbyJob;
    if (g.stutter > 0) g.stutter--;
    if (!settings().coop || !in_level || !p1) {
        if (g.active) despawn(rdram, ctx, settings().coop ? "not in a level" : "co-op turned off");
        g.cam_shift[0] = g.cam_shift[1] = g.cam_shift[2] = 0.0f;
        g.down = {};
        g.final_down = false;
        if (g.lead_is_b && (!settings().coop || !in_level)) {
            g.lead_is_b = false;  // the controllers back as they were for the next level
            halberd::input_swap_players(false);
        }
        return;
    }
    update_camera_shift(rdram);
    // The partner took a boss's crystal (it ran as the partner's then): the
    // lead holds it up too, with the partner beside it.
    if (g.pose_lead_pending) {
        g.pose_lead_pending = false;
        if (g_crystal_pose != nullptr && partner_playing(rdram) && !g.ret.active && !going_down()) {
            catch_up(rdram);
            call(rdram, ctx, g_crystal_pose, 0);
            word(rdram, kPickupByte) = (word(rdram, kPickupByte) & 0x00FFFFFFu) | (p2_word(kPickupByte) & 0xFF000000u);
            g.pose = g.pose_by_partner = true;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: crystal pose for two (the partner's)\n");
                fflush(stdout);
            }
        }
    }
    // The partner went into a door (its own turn: the door's state is in its
    // copy of the player globals): it leads through it, as the game's player.
    if (g.goal_prizes_restore) {  // the goal game's prizes, which the partner's start forgot
        g.goal_prizes_restore = false;
        for (uint32_t i = 0; i < 7; i++) {
            if (g.goal_prizes[i] != 0 && word(rdram, kGoalPrizes + 4 * i) == 0) word(rdram, kGoalPrizes + 4 * i) = g.goal_prizes[i];
        }
    }
    if (g.lead_back && g.fresh_windows == 0 && g.active && p2_alive(rdram) && !going_down() && !g.ret.active) {
        g.lead_back = false;
        if (g.lead_is_b) swap_roles(rdram);  // player A leads again (the camera, the enemies, its controller)
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: player A leads again\n");
            fflush(stdout);
        }
    }
    if (g.partner_door) {
        g.partner_door = false;
        if (g.active && p2_alive(rdram) && !going_down() && !g.ret.active) {
            swap_roles(rdram);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: the partner took a door and leads\n");
                fflush(stdout);
            }
        }
    }
    update_gulp(rdram, ctx);
    if (g.down.active) {
        update_down(rdram, ctx);
        if (going_down()) {
            if (g.active) draw_split_hud(rdram, ctx);
            return;
        }
    }
    if (g.lead_fell) {  // a pit for the lead with the partner playing: one health, back to the partner
        g.lead_fell = false;
        if (g_change_hp != nullptr) call_f(rdram, ctx, g_change_hp, -1.0f);
        lead_to_partner(rdram);
    }
    if (g.active && !p2_alive(rdram)) {
        // A new room (or the level again): the game made its objects anew,
        // the lead included. The partner comes back at the lead's entry,
        // with the health and ability it had.
        const uint32_t hp = p2_word(kKirbyHp), ability = p2_word(kKirbyHp + 4);
        float hpf;
        std::memcpy(&hpf, &hp, sizeof(hpf));
        g.hud_split = false;  // the room's HUD picture is new
        g.hud_box.clear();
        end_return(rdram, ctx, false);  // (its sparkles went with the room)
        g.share = {};
        g.goal_end = 0xFFFFFFFF;
        if (!(hpf > 0.0f)) {
            g.active = false;
            return;
        }
        spawn(rdram, ctx);
        if (g.active) {
            set_partner_health(hpf);
            set_p2_word(kKirbyHp + 4, ability);
            set_p2_word(kHudPower, ability);  // as the game does for the lead (game.c)
        }
        return;
    }
    if (g.ret.active) {  // on its way back to the lead
        update_return(rdram, ctx);
        draw_split_hud(rdram, ctx);
        return;
    }
    if (!g.active) {
        // START joins (or comes back) with half the lead's health.
        if ((g.pad.pressed & 0x1000) != 0 && g.cooldown == 0) {
            const float share = std::floor(lead_health(rdram) / 2.0f);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: START: lead health %.1f, share %.1f%s\n", lead_health(rdram), share,
                        g_change_hp == nullptr ? ", no change_kirby_hp" : "");
                fflush(stdout);
            }
            if (share >= 1.0f && g_change_hp != nullptr) {
                spawn(rdram, ctx);
                if (g.active && g.lead_is_b) g.lead_back = true;  // player A again: the lead, once set up
                if (g.active) {
                    call_f(rdram, ctx, g_change_hp, -share);
                    set_partner_health(share);
                    // Test aids: HALBERD_COOP_P2_HP / HALBERD_COOP_LEAD_HP=<health> after a join.
                    if (const char* t = std::getenv("HALBERD_COOP_P2_HP"); t != nullptr) set_partner_health(std::strtof(t, nullptr));
                    // Test aid: HALBERD_COOP_TEST_P2_ABILITY=<power>: player 2 joins with that ability.
                    if (const char* t = std::getenv("HALBERD_COOP_TEST_P2_ABILITY"); t != nullptr) {
                        set_p2_word(kKirbyHp + 4, static_cast<uint32_t>(std::atoi(t)));
                        set_p2_word(kHudPower, static_cast<uint32_t>(std::atoi(t)));
                    }
                    if (const char* t = std::getenv("HALBERD_COOP_LEAD_HP"); t != nullptr) {
                        call_f(rdram, ctx, g_change_hp, std::strtof(t, nullptr) - lead_health(rdram));
                    }
                }
            }
            g.start_held = 0;
        }
        return;
    }
    if (g.fell) {  // a pit for the partner: one health, and back to the lead
        g.fell = false;
        const float hp = p2_health() - 1.0f;
        if (hp <= 0.0f) {
            if (!going_down()) {
                begin_down(rdram, ctx, false, word(rdram, kGObjOf + 4 * kP2Slot), false);
            }
            return;
        }
        set_partner_health(hp);
        catch_up(rdram);
    }
    friendly_fire(rdram, ctx);
    if (!gulp_active()) update_share(rdram, ctx, lead_health, set_partner_health);
    draw_split_hud(rdram, ctx);
    g.start_held = (g.pad.held & 0x1000) ? g.start_held + 1 : 0;
    if (g.start_held >= 60) {  // two seconds
        scene_partner_left();
        despawn(rdram, ctx, "dropped out");
        return;
    }
    g.frames++;
    // Test aid: HALBERD_COOP_TEST_EAT=<frame>: the lead gains 2 health then, as food would.
    if (const char* t = std::getenv("HALBERD_COOP_TEST_EAT"); t != nullptr && std::atoi(t) == g.frames && g_change_hp != nullptr) {
        call_f(rdram, ctx, g_change_hp, 2.0f);
    }
    if (g_trace && g.frames % 30 == 0) {
        const uint32_t inhale = p2_word(kNumberInhaling & ~3u), power = p2_word(kHudPower);
        fprintf(stdout, "[halberd] co-op trace: frame %d, %d windows, P2 action %u, P2 x %.1f y %.1f, P1 x %.1f, pad %04X %+d %+d, hp %d, inhaling %u inhaled %u power %u\n",
                g.frames, g_windows, (p2_word(kKirbyAction & ~3u) >> 16) & 0xFF, word_float(rdram, kPosX + 4 * kP2Slot),
                word_float(rdram, kPosY + 4 * kP2Slot), word_float(rdram, kPosX), g.pad.held, g.pad.x, g.pad.y,
                g_hud_hp.load(), inhale & 0xFFFF, p2_word(kNumberInhaling + 2 & ~3u) >> 16, power);
        fflush(stdout);
        g_windows = 0;
    }
    const float dx = word_float(rdram, kPosX + 4 * kP2Slot) - word_float(rdram, kPosX);
    const float dy = word_float(rdram, kPosY + 4 * kP2Slot) - word_float(rdram, kPosY);
    const float dz = word_float(rdram, kPosZ + 4 * kP2Slot) - word_float(rdram, kPosZ);
    // Far apart, whether or not both are in the picture (a spiral stair
    // shows the partner across it, far along the path).
    const bool too_far = dx * dx + dy * dy + dz * dz > kFarApart * kFarApart || !std::isfinite(dx + dy + dz);
    g.far_frames = too_far ? g.far_frames + 1 : 0;
    g.offscreen_frames = (on_screen(rdram, kP2Slot) && on_screen(rdram, 0)) ? 0 : g.offscreen_frames + 1;
    if (boss_fight(rdram) || gulp_active()) g.far_frames = g.offscreen_frames = 0;
    if (g.far_frames > 15 || g.offscreen_frames > 15) {  // either off screen, or far apart, for half a second
        g.far_frames = 0;
        g.offscreen_frames = 0;
        start_return(rdram, ctx);
    }
}

namespace {

bool runs_player2(uint32_t gobj) {
    return g.active && !g.swapped && gobj != 0 && gobj == g.p2_gobj;
}

} // namespace

// omGUpdateObj(GObj*) and omGDispatchProc(GObjProcess*): the object
// manager running an object's update or one of its processes.
namespace {

// Runs an object's update or process: player 2 and what it made in player
// 2's place; anything else as it is, except that an enemy it catches with
// player 2's inhale counts on player 2 (the catch, in the enemy's own run,
// adds to gKirbyState.numberInhaling and makes kP2Slot its parent).
// `next`: what the object manager's call returns (the next object or
// process in its list), which it walks on with; a call left out returns it.
void run_object(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t next) {
    auto skip = [&] { ctx->r2 = static_cast<gpr>(static_cast<int32_t>(next)); };
    if (g.stutter > 0) {  // the moment's freeze when a Kirby goes down
        skip();
        return;
    }
    if ((g.ret.active && gobj != 0 && gobj == g.p2_gobj && !g.swapped) || scene_holds(rdram, gobj)) {  // flying back as a star, or a scene: held
        skip();
        return;
    }
    if (gulp_holds(gobj) && !g.swapped) {  // in another Kirby's mouth (or its star): held
        skip();
        return;
    }
    if (runs_player2(gobj)) {
        enter(rdram);
        original(rdram, ctx);
        leave(rdram);
        if (g.active && !g.lead_is_b) keeby_slot(rdram, kP2Slot, true);
        return;
    }
    if (owned_by_p2(rdram, gobj)) {
        const uint32_t slot = word(rdram, gobj + kGObjObjId);
        enter(rdram, false);
        word(rdram, kParentOf + 4 * slot) = 0;  // its parent is "the player" for the call
        original(rdram, ctx);
        if (word(rdram, kParentOf + 4 * slot) == 0) word(rdram, kParentOf + 4 * slot) = kP2Slot;
        leave(rdram);
        if (!g.lead_is_b && slot < kSlots && word(rdram, kParentOf + 4 * slot) == kP2Slot) keeby_slot(rdram, slot, false);
        return;
    }
    if (g.swapped || gobj == 0 || (!g.active && !g.lead_is_b)) {
        original(rdram, ctx);
        return;
    }
    const uint16_t inhaling = half(rdram, kNumberInhaling);
    run_enemy(rdram, ctx, original, gobj);  // (an enemy may go for a partner: "targets")
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot >= kSlots) return;
    if (g.lead_is_b) {  // player B leads: Keeby is slot 0 and what it makes
        if (slot == 0) {
            keeby_slot(rdram, 0, true);
        } else if (word(rdram, kParentOf + 4 * slot) == 0) {
            keeby_slot(rdram, slot, false);
        }
    }
    if (!g.active) return;
    const uint16_t now = half(rdram, kNumberInhaling);
    if (now != inhaling && word(rdram, kParentOf + 4 * slot) == kP2Slot) {
        half(rdram, kNumberInhaling) = inhaling;
        swap_region(rdram, kNumberInhaling & ~3u, 4);
        half(rdram, kNumberInhaling) = static_cast<uint16_t>(half(rdram, kNumberInhaling) + (now - inhaling));
        swap_region(rdram, kNumberInhaling & ~3u, 4);
    }
}

} // namespace

void halberd::coop_around_update(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    run_object(rdram, ctx, original, gobj, gobj != 0 ? word(rdram, gobj + 4) : 0);  // GObj.next
}

void halberd::coop_around_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r4);
    const uint32_t gobj = proc != 0 ? word(rdram, proc + kProcGObj) : 0;
    run_object(rdram, ctx, original, gobj, proc != 0 ? word(rdram, proc + 8) : 0);  // GObjProcess.nextPriProc
    if (gobj != 0 && g.down.active && gobj == g.down.gobj) undo_level_end(rdram);  // right as its death set it
}

// func_80123354(GObj*): Kirby's draw. Player 2 is drawn in its own light
// (its own hurt blink), which its update wrote into its copy.
void halberd::coop_around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    if (scene_hides(rdram, gobj)) return;
    const bool p2 = g.active && !g.swapped && gobj == g.p2_gobj && !g.globals.empty();
    if (!g.swapped && gobj != 0) {  // Keeby is player B, wherever it is
        if (g.lead_is_b && gobj == word(rdram, kGObjOf)) keeby_slot(rdram, 0, true);
        if (!g.lead_is_b && p2) keeby_slot(rdram, kP2Slot, true);
    }
    if (p2) swap_region(rdram, kLight, kLightSize);
    // The partner is drawn a little to Kirby's left, away from the camera on
    // the ground plane (the view x projection's depth row), so where the two
    // overlap one clips into the other instead of flickering. Only the
    // model's root position while it is drawn: where it is stays the same.
    const uint32_t dobj = p2 ? word(rdram, gobj + kGObjDObj) : 0;
    uint32_t saved_x = 0, saved_z = 0;
    if (dobj != 0) {
        const float wx = word_float(rdram, kViewProjection + 4 * 3), wz = word_float(rdram, kViewProjection + 4 * 11);
        const float len = std::sqrt(wx * wx + wz * wz);
        saved_x = word(rdram, dobj + kDObjPosX);
        saved_z = word(rdram, dobj + kDObjPosZ);
        if (len > 1e-6f && std::isfinite(len)) {
            word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + kPartnerSide * wx / len);
            word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + kPartnerSide * wz / len);
        }
        // The two holding up a boss's crystal: side by side, the partner to
        // the left on screen.
        const float rx = word_float(rdram, kViewProjection), rz = word_float(rdram, kViewProjection + 4 * 8);
        const float rlen = std::sqrt(rx * rx + rz * rz);
        if (g.pose && rlen > 1e-6f && std::isfinite(rlen)) {
            word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) - kWinSide * rx / rlen);
            word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) - kWinSide * rz / rlen);
        }
        scene_stack_shift(rdram, dobj);  // on the lead's spot: where a scene's copy stands
    }
    // A model linked at absolute addresses (the goal room's) is drawn from
    // its parts' display lists, not through segment 4: those that are in the
    // model are pointed at the Keeby copy while it is drawn.
    uint32_t redirected[64][2];
    int n_redirected = 0;
    const uint32_t keeby = (gobj != 0 && !g.swapped) ? person_slot(rdram, gobj) : 0xFFFFFFFF;
    if (keeby != 0xFFFFFFFF) {
        const uint32_t copy = word(rdram, kModelOf + 4 * keeby), src = g.slot_model[keeby];
        if (src != 0 && copy >= kKeebyModels && copy < kKeebyModels + kKeebyModelBytes * kKeebyModelCopies) {
            uint32_t stack[64];
            int depth = 0;
            if (word(rdram, gobj + kGObjDObj) != 0) stack[depth++] = word(rdram, gobj + kGObjDObj);
            while (depth > 0 && n_redirected < 64) {
                const uint32_t d = stack[--depth];
                const uint32_t dl = word(rdram, d + kDObjDisplayList);
                if ((dl >> 24) == 0x80 && in_model(dl, src)) {
                    redirected[n_redirected][0] = d;
                    redirected[n_redirected][1] = dl;
                    n_redirected++;
                    word(rdram, d + kDObjDisplayList) = copy + ((dl - src) & 0x00FFFFFF);
                }
                const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
                if (next != 0 && depth < 64) stack[depth++] = next;
                if (child != 0 && depth < 64) stack[depth++] = child;
            }
        }
    }
    const uint32_t emitted_from = word(rdram, kDisplayListHead);
    original(rdram, ctx);
    if (keeby != 0xFFFFFFFF) keeby_emitted(rdram, emitted_from, word(rdram, kDisplayListHead), 0);
    for (int i = 0; i < n_redirected; i++) word(rdram, redirected[i][0] + kDObjDisplayList) = redirected[i][1];
    if (dobj != 0) {
        word(rdram, dobj + kDObjPosX) = saved_x;
        word(rdram, dobj + kDObjPosZ) = saved_z;
    }
    if (p2) swap_region(rdram, kLight, kLightSize);
    scene_draw(rdram, ctx, original, gobj);
}

// func_801105E8(attacker, body, contact): a hit on a player body. Run in
// player 2's place when the body is player 2's.
void halberd::coop_around_hurt(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t body = static_cast<uint32_t>(ctx->r5);
    if (going_down() && body != 0 && word(rdram, body) == down_slot()) return;  // going down: nothing more
    if (!g.active || g.swapped || body == 0 || word(rdram, body) != kP2Slot) {
        original(rdram, ctx);
        return;
    }
    enter(rdram);
    word(rdram, body) = 0;
    bool guarded = word_float(rdram, kKirbyHp) <= 0.0f || byte_at(rdram, kKirbyAction) == 0x15;
    if (!guarded && g_kirby_guarded != nullptr) {
        guarded = call(rdram, ctx, g_kirby_guarded, 0) != 0;
    }
    if (!guarded) {
        original(rdram, ctx);
    }
    word(rdram, body) = kP2Slot;
    leave(rdram);
}

namespace {

// A hit list entry for player 2 (or what it made), when the list or the
// shapes are full: the game would stop (an endless loop), so the entry is
// left out instead -- the caller gets a spare empty one.
void add_hit_entry(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, const HitList& list) {
    if (g.swapped) {
        const uint32_t entry = static_cast<uint32_t>(ctx->r4);
        const uint32_t n = word(rdram, entry) != 0 ? 1 : 0;
        if (n + word(rdram, kShapeCount) + word(rdram, entry + 4) >= kShapeCapacity ||
            word(rdram, list.count) >= list.capacity) {
            for (uint32_t i = 0; i < 0x40; i += 4) word(rdram, kSpareBodyEntry + i) = 0;
            word(rdram, kSpareBodyEntry + 0x1C) = 0;                     // no shapes
            word(rdram, kSpareBodyEntry + 0x20) = kSpareBodyEntry + 0x24;  // (pointer the caller may read)
            ctx->r2 = static_cast<gpr>(static_cast<int32_t>(kSpareBodyEntry));
            return;
        }
    }
    original(rdram, ctx);
}

} // namespace

// func_80111574 / func_801117BC / func_80111A04 (entry, owner): a body, a
// shot, an effect into the player hit lists.
void halberd::coop_around_body(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t from = static_cast<uint32_t>(ctx->r4);
    add_hit_entry(rdram, ctx, original, kBodies);
    note_hit_template(kBodies, static_cast<uint32_t>(ctx->r2), from);
}
void halberd::coop_around_shot(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t from = static_cast<uint32_t>(ctx->r4);
    add_hit_entry(rdram, ctx, original, kShots);
    note_hit_template(kShots, static_cast<uint32_t>(ctx->r2), from);
}
void halberd::coop_around_effect(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t from = static_cast<uint32_t>(ctx->r4);
    add_hit_entry(rdram, ctx, original, kEffects);
    note_hit_template(kEffects, static_cast<uint32_t>(ctx->r2), from);
}

// func_8011D40C: Kirby is out (a pit, or no health) -- the level ends.
// While the other Kirby plays on, a pit costs one health and brings the
// Kirby back by the other; with no health left it goes down (out at once).
void halberd::coop_around_lost(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && g.active && !g.final_down) {
        const uint32_t self = word(rdram, kOmCurrentObj);
        if (g.swapped) {  // the partner (its own health is in place)
            if (word_float(rdram, kKirbyHp) > 0.0f) {
                g.fell = true;
                return;
            }
            if (!going_down()) {
                begin_down(rdram, ctx, false, self, false);
                return;
            }
        } else if (partner_playing(rdram)) {
            if (lead_health(rdram) > 1.0f) {
                g.lead_fell = true;
            } else {
                begin_down(rdram, ctx, true, self, false);
            }
            return;
        } else if (going_down() && in_down(rdram)) {
            return;  // its own fall while going down
        }
    }
    if (g.down.active) g.final_down = true;  // with the other down too: the level ends
    original(rdram, ctx);
}

// func_80176490_ovl3: Kirby's death process, for the action out of health
// ends in. While the other Kirby plays on it runs as a down (see
// "lives"): the wraps below leave out what would end the level.
void halberd::coop_around_death(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool lead = !g.swapped;
    if (settings().coop && g.active && !g.final_down && !going_down() && (!lead || partner_playing(rdram))) {
        begin_down(rdram, ctx, lead, word(rdram, kOmCurrentObj), true);
    } else if (g.down.active) {
        g.final_down = true;  // with the other down too: the level ends
    }
    original(rdram, ctx);
}

// func_800FA5C0(slot, state, out): the camera's focus, the player's
// position. With a partner playing it is between the two, nearer the lead
// (kCameraPartnerWeight of the way), so the lead stays near the middle and
// the partner reaches the edge first.
void halberd::coop_around_camera_focus(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = static_cast<uint32_t>(ctx->r4), out = static_cast<uint32_t>(ctx->r6);
    original(rdram, ctx);
    if (!settings().coop || g.swapped || slot != 0 || out == 0) return;
    for (uint32_t k = 0; k < 3; k++) word(rdram, out + 4 * k) = float_bits(word_float(rdram, out + 4 * k) + g.cam_shift[k]);
}

// Once a frame: the camera's lean toward the partner eases to where it
// should be (nothing while either Kirby is going down or the partner is
// away), so it glides over to the one left instead of jumping.
void update_camera_shift(uint8_t* rdram) {
    float target[3] = {0.0f, 0.0f, 0.0f};
    if (partner_playing(rdram) && !going_down()) {
        const bool boss = boss_fight(rdram);
        float len2 = 0.0f;
        for (uint32_t k = 0; k < 3; k++) {
            target[k] = (word_float(rdram, kPosOf[k] + 4 * kP2Slot) - word_float(rdram, kPosOf[k])) * (boss ? 0.5f : kCameraPartnerWeight);
            len2 += target[k] * target[k];
        }
        if (!std::isfinite(len2)) {
            target[0] = target[1] = target[2] = 0.0f;
        } else if (!boss && len2 > kCameraShiftMost * kCameraShiftMost) {
            const float scale = kCameraShiftMost / std::sqrt(len2);
            for (float& t : target) t *= scale;
        }
    }
    for (uint32_t k = 0; k < 3; k++) {
        g.cam_shift[k] += (target[k] - g.cam_shift[k]) * kCameraEase;
        if (!std::isfinite(g.cam_shift[k])) g.cam_shift[k] = 0.0f;
    }
}

// A boss's health for `players` playing Kirbys: its own, and
// coop_boss_scale percent of it more for each after the first.
float boss_health_factor(int players) {
    return 1.0f + static_cast<float>(halberd::settings().coop_boss_scale) / 100.0f * static_cast<float>(std::max(0, players - 1));
}

// func_800BC1FC(health): a boss's health bar starts (the HUD's boss row),
// with the boss's own health, which the boss read from the entity health
// array (D_800E7B20) or, for some, D_800EA6E0 (its own slot's or its
// parent's). With coop_boss_scale above 0 and a partner playing, that
// health and the bar's grow by it (boss_health_factor).
void halberd::coop_around_boss_health(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const int32_t hp = static_cast<int32_t>(ctx->r4);
    const uint32_t cur = word(rdram, kOmCurrentObj);
    if (cur != 0 && word(rdram, cur + kGObjObjId) < kSlots) {
        g.boss_slot = word(rdram, cur + kGObjObjId);
        g.boss_bar_frame = g.frames;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: boss bar %d, slot %u, frame %d\n", hp, g.boss_slot, g.frames);
            fflush(stdout);
        }
    }
    if (settings().coop && settings().coop_boss_scale > 0 && partner_playing(rdram) && hp > 0 && cur != 0 && !g.swapped) {
        constexpr uint32_t kEntityHp = 0x800E7B20, kEntityHp2 = 0x800EA6E0, kEntityLink = 0x800EA520;
        constexpr uint32_t kWhispyHp = 0x800D70D8;  // Whispy Woods keeps its own
        constexpr int kPlayers = 2;
        const float factor = boss_health_factor(kPlayers);
        const uint32_t slot = word(rdram, cur + kGObjObjId);
        if (slot < kSlots) {
            const uint32_t link = word(rdram, kEntityLink + 4 * slot);
            const uint32_t sources[4] = {kEntityHp + 4 * slot, kEntityHp2 + 4 * slot,
                                         link < kSlots ? kEntityHp2 + 4 * link : kEntityHp + 4 * slot, kWhispyHp};
            for (uint32_t a : sources) {
                const float f = word_float(rdram, a);
                if (!(f > 0.0f) || static_cast<int32_t>(f) != hp) continue;
                if (!(cur == g.boss_gobj && word(rdram, a) == g.boss_hp_bits)) {  // not this boss's made-more health again
                    word(rdram, a) = float_bits(std::round(f * factor));
                    g.boss_gobj = cur;
                    g.boss_hp_bits = word(rdram, a);
                    if (g_trace) {
                        fprintf(stdout, "[halberd] co-op trace: boss health %d -> %.0f\n", hp, std::round(f * factor));
                        fflush(stdout);
                    }
                }
                ctx->r4 = static_cast<gpr>(static_cast<int32_t>(word_float(rdram, a)));
                break;
            }
        }
    }
    original(rdram, ctx);
}

// ---- the goal room's game for two
//
// Each Kirby runs the game (func_801F0050_ovl10: glide in, aim, charge,
// dive onto a prize, then the prizes go and the level ends). For two: the
// first to land waits for the other to land too (up to kGoalWait frames)
// before the prizes are given out and sent away, only one level-end object
// is made, and the prize list the partner's start clears is put back.

namespace {
// Whether this area is the goal room's game (the area's kind,
// func_800F8560: D_801290D8->unk16, 3 as func_8011C720 reads it).
bool goal_room(uint8_t* rdram) {
    const uint32_t area = word(rdram, 0x801290D8);
    return area != 0 && (area & 0x00FFFFFF) < 0x00800000 && half(rdram, area + 0x16) == 3;
}
}  // namespace

void halberd::coop_around_goal_game(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && g.active && g.swapped) {
        for (uint32_t i = 0; i < 7; i++) g.goal_prizes[i] = word(rdram, kGoalPrizes + 4 * i);
        g.goal_prizes_restore = true;
    }
    original(rdram, ctx);
}

// func_800AF27C: a process waits for its animation to end; the goal game
// calls it as a Kirby lands (state 5).
void halberd::coop_around_anim_wait(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!settings().coop || !g.active || g_sleep == nullptr || !goal_room(rdram)) return;
    const uint32_t cur = word(rdram, kOmCurrentObj);
    if (cur == 0 || word(rdram, cur + kGObjObjId) != 0 || word(rdram, kJobKind) != kKirbyJob) return;
    if (word(rdram, kGoalState) != 5) return;  // (in its turn, a Kirby is slot 0; the other is kP2Slot)
    for (int i = 0; i < kGoalWait; i++) {
        if (word(rdram, kJobKind + 4 * kP2Slot) != kKirbyJob || word(rdram, kGoalState + 4 * kP2Slot) >= 5) break;
        call(rdram, ctx, g_sleep, 1);
    }
}

// request_track_general(job, from, to): the goal game's level end (job
// 0x28) is made once; the second Kirby to finish gets the same one.
void halberd::coop_around_request_track(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool level_end = settings().coop && g.active && ctx->r4 == 0x28 && ctx->r5 == 0x1E && ctx->r6 == 0x4F &&
                           goal_room(rdram);
    if (level_end && g.goal_end < kSlots && word(rdram, kJobKind + 4 * g.goal_end) == 0x28) {
        ctx->r2 = static_cast<gpr>(static_cast<int32_t>(g.goal_end));
        return;
    }
    original(rdram, ctx);
    if (level_end) g.goal_end = static_cast<uint32_t>(ctx->r2);
}

// func_80156050_ovl3: Kirby's action 0x46, going into a door. In the
// partner's turn it marks the partner to lead (coop_frame).
// func_8011E438: the lead takes a boss's crystal and holds it up (action
// 0x48, the pose and the little dance that end a boss level). The partner
// does it too, beside the lead: the same call as player 2, at the lead's
// place on the path (drawn to the side, coop_around_draw).
void halberd::coop_around_crystal_pose(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_crystal_pose = original;
    original(rdram, ctx);
    if (settings().coop && g.active && g.swapped) {  // the partner's: the lead follows (coop_frame)
        g.pose_lead_pending = true;
        return;
    }
    if (!settings().coop || g.swapped || !partner_playing(rdram) || g.ret.active || going_down()) return;
    catch_up(rdram);
    set_p2_word(kPickupByte, (p2_word(kPickupByte) & 0x00FFFFFFu) | (word(rdram, kPickupByte) & 0xFF000000u));
    enter(rdram, false);
    original(rdram, ctx);
    leave(rdram);
    g.pose = true;
    g.pose_by_partner = false;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: crystal pose for two\n");
        fflush(stdout);
    }
}

void halberd::coop_around_door(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && g.active && g.swapped) {
        g.partner_door = true;
        if (g.partner_target_set) {  // the room it goes to is its door's
            g.partner_through = true;
            for (int i = 0; i < 5; i++) word(rdram, kDoorTarget[i]) = g.partner_target[i];
        }
    }
    original(rdram, ctx);
}

// func_800F9438(node): every frame a Kirby is on a piece of path that ends
// in a door, that door's room and entrance go to the level's next-room
// globals (whether or not anyone goes in). Player 2's turn comes after
// player 1's, so its door would win: in 1-3's shafts both doors then led
// back to the castle wall. Player 2's is kept aside and put back unless
// player 2 goes into a door (coop_around_door).
void halberd::coop_around_door_target(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!settings().coop || !g.active) {
        original(rdram, ctx);
        return;
    }
    if (g.swapped) {
        uint32_t saved[5];
        for (int i = 0; i < 5; i++) saved[i] = word(rdram, kDoorTarget[i]);
        original(rdram, ctx);
        if (g_trace && ctx->r2 != 0) {
            static uint32_t seen = ~0u;
            const uint32_t t = (word(rdram, kDoorTarget[2]) << 8) | word(rdram, kDoorTarget[3]);
            if (t != seen) {
                seen = t;
                fprintf(stdout, "[halberd] co-op trace: partner's door: area %u entrance %u (%s)\n", t >> 8, t & 0xFF,
                        g.partner_through ? "kept" : "undone");
                fflush(stdout);
            }
        }
        if (!g.partner_through) {  // (once through, the door it took is the one kept)
            g.partner_target_set = ctx->r2 != 0;
            if (g.partner_target_set) {
                for (int i = 0; i < 5; i++) g.partner_target[i] = word(rdram, kDoorTarget[i]);
            }
        }
        for (int i = 0; i < 5; i++) word(rdram, kDoorTarget[i]) = g.partner_through ? g.partner_target[i] : saved[i];
        return;
    }
    original(rdram, ctx);
    if (g_trace && ctx->r2 != 0) {
        static uint32_t seen = ~0u;
        const uint32_t t = (word(rdram, kDoorTarget[2]) << 8) | word(rdram, kDoorTarget[3]);
        if (t != seen) {
            seen = t;
            fprintf(stdout, "[halberd] co-op trace: lead's door: area %u entrance %u\n", t >> 8, t & 0xFF);
            fflush(stdout);
        }
    }
    if (g.partner_through) {  // until the room changes, the partner's door stands
        for (int i = 0; i < 5; i++) word(rdram, kDoorTarget[i]) = g.partner_target[i];
    }
}

// During a down: func_8011DA34 (the world held), func_800A7EB4 (effects
// held), auFunc80020C88 (sounds stopped), func_80176398_ovl3 (the screen
// dark), func_800BB498 / func_800BB468 (rumble) are left out.
void halberd::coop_around_down_skip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram)) return;
    original(rdram, ctx);
}

// auSetBGMVolume(player, volume): the death music a little quieter.
void halberd::coop_around_bgm_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram) && ctx->r4 == 0) {
        ctx->r5 = kDownBgmVolume;
        if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: death music volume\n");
    }
    original(rdram, ctx);
}

// curObjSleepForever(): where the death ends.
void halberd::coop_around_sleep_forever(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram)) {
        g.down.done = true;
        if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: death over\n");
    }
    original(rdram, ctx);
}

// func_80110150 / func_80110B00 / func_80110FD4(out): an enemy's checks
// against the players' bodies, shots and effects. In an enemy's call run
// as a partner's ("targets") they run with everything traded back; a hit
// leaves it so for the rest of the call.
void halberd::coop_around_contact(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!g_view.on) {
        original(rdram, ctx);
        return;
    }
    const uint32_t partner = g_view.partner, out = static_cast<uint32_t>(ctx->r4);
    view_leave(rdram);
    original(rdram, ctx);
    if (ctx->r2 == 0) {
        view_enter(rdram, partner);
    } else if (g_trace) {
        const uint32_t cur = word(rdram, kOmCurrentObj);
        fprintf(stdout, "[halberd] co-op trace: enemy %02X hit (by %d): the game's own from here\n",
                cur != 0 ? word(rdram, cur + kGObjObjId) : 0xFFu, static_cast<int32_t>(word(rdram, out + 0xC)));
        fflush(stdout);
    }
}

// request_job(job, from, to, ...): a new object; its slot's choice of
// Kirby is made anew on its first run ("targets").
void halberd::coop_around_request_job(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const int32_t slot = static_cast<int32_t>(ctx->r2);
    if (slot > 0 && static_cast<uint32_t>(slot) < kSlots) g_targets[slot] = {};
}

// ---------------------------------------------------------------- scenes
//
// [enhancements] coop_cutscenes: player 2 is in Kirby's cutscenes too. In a
// level, Kirby's scripted moves (D_80196990_ovl3 actions 0x46 to 0x55,
// plydemo.c: a door, the warp star at a level's end and the like) hide
// the real partner, held where it is unless it is in such a move of its
// own (a new room's door, made with the lead), and the lead is drawn once
// more beside itself as the partner: the same model and pose, in the
// partner's colours, behind it and to its left in the picture. After the
// move the partner is set down by the lead, and a partner on the lead's
// spot (a room's start) is drawn at that place too. The story cutscenes
// (ovl6, with Kirby models of their own) do the same for a player 2 who
// has played and not dropped out. The places are per partner
// (kScenePlaces), each drawn by draw_copy.

namespace {

constexpr uint32_t kActionOf = 0x800DDC50;     // gEntityFuncListIDArray: an object's action (Kirby: D_80196990_ovl3)
constexpr uint32_t kSceneFirst = 0x46, kSceneLast = 0x55;  // Kirby's scripted moves (plydemo.c)
constexpr uint32_t kPoseScene = 0x48;          // the crystal pose (for two: coop_around_crystal_pose)
constexpr uint32_t kSceneCommand = 0x8015A560;  // D_8015A560_ovl6: the cutscene script's step (slot at +3, model at +4)
constexpr uint32_t kSceneCamera = 0x800D799C;   // D_800D799C: the cutscene's camera GObj (Camera at +0x3C)
constexpr uint32_t kCameraEye = 0x3C, kCameraAt = 0x48;
constexpr uint32_t kDObjScaleX = 0x40;
constexpr uint32_t kDObjMatrixCount = 0x56, kDObjMatrices = 0x58;  // u8, OMMtx*[5]
constexpr uint32_t kMtxKeep = 0x05;            // OMMtx.unk05: how its matrix is kept (render.c)
constexpr uint32_t kGObjLastDrawn = 0x0E;      // GObj.lastDrawFrame (u8)
constexpr uint32_t kDrawnFrame = 0x8003DCA8;   // gtlDrawnFrameCounter

// Where partners stand in a scene, in Kirby's widths: to the left in the
// picture (negative: the right) and away from the camera.
struct ScenePlace {
    float side, back;
};
constexpr ScenePlace kScenePlaces[3] = {{1.0f, 0.9f}, {-1.0f, 0.9f}, {0.0f, 1.7f}};
constexpr float kSceneWidth = 30.0f;     // Kirby's width in a level
constexpr float kStackNear = 8.0f, kStackFar = 48.0f;  // the partner on the lead's spot: fully, not at all
constexpr float kCutsceneWidth = 160.0f; // and in the cutscenes (their models are bigger)

struct Scene {
    bool partner_seen = false;  // player 2 played and did not drop out: in the story cutscenes too
    bool hidden = false;        // the partner hidden for the lead's scene
    bool held = false;          // and held where it was (it plays on after)
    bool was_held = false;
    uint32_t lead_action = ~0u, partner_action = ~0u;  // (trace)
    std::array<uint32_t, 0x70> model{};  // the model each cutscene actor was given (0: none)
    std::array<uint8_t, 0x70> drawn{};   // (trace)
};
Scene g_scene;
// Test aid: HALBERD_COOP_TEST_SCENE_PARTNER=1: player 2 counts as having
// played (the story cutscenes show it without a level first).
const bool g_scene_test_partner = [] {
    const char* t = std::getenv("HALBERD_COOP_TEST_SCENE_PARTNER");
    return t != nullptr && t[0] == '1';
}();

bool is_scene_action(uint32_t action) {
    return action >= kSceneFirst && action <= kSceneLast;
}

// The lead in a scripted move, the partner beside it in the game's own
// way (the crystal pose for two) aside.
bool lead_in_scene(uint8_t* rdram) {
    const uint32_t action = word(rdram, kActionOf);
    return is_scene_action(action) && !(action == kPoseScene && g.pose);
}

bool scenes_on() {
    return halberd::settings().coop && halberd::settings().coop_cutscenes;
}

// Kirby's models in the cutscenes: bank 4's that are drawn with his
// palette (bank 4 image 4): 2 to 5 and 0x58; and his level ones (bank 2:
// 7 to 9) should a cutscene load them.
bool is_kirby_model(uint32_t spec) {
    return (spec >= 0x40002 && spec <= 0x40005) || spec == 0x40058 || (spec >= 0x20007 && spec <= 0x20009);
}

// A second draw of an object in the same frame would compute its matrices
// into the same place as the first (OMMtx.unk05 0: its own; 4: a new one
// unless already drawn this frame), and the display list only points at
// them: both would show the second. For the copy they are all made anew
// (3, with the object counted as drawn this frame); the root's kept ones
// (1, 2) too, as it is the one moved.
struct FreshMatrices {
    std::vector<std::pair<uint32_t, uint8_t>> saved;
    uint32_t gobj = 0;
    uint8_t last_drawn = 0;
    FreshMatrices(uint8_t* rdram, uint32_t g, uint32_t root) : gobj(g) {
        last_drawn = byte_at(rdram, gobj + kGObjLastDrawn);
        byte_at(rdram, gobj + kGObjLastDrawn) = static_cast<uint8_t>(word(rdram, kDrawnFrame));
        uint32_t stack[64];
        int depth = 0;
        stack[depth++] = root;
        while (depth > 0) {
            const uint32_t d = stack[--depth];
            const uint32_t n = std::min<uint32_t>(byte_at(rdram, d + kDObjMatrixCount), 5);
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t m = word(rdram, d + kDObjMatrices + 4 * i);
                if (m == 0 || (m & 0x00FFFFFF) >= 0x00800000) continue;
                const uint8_t keep = byte_at(rdram, m + kMtxKeep);
                if (keep == 0 || keep == 4 || (d == root && (keep == 1 || keep == 2))) {
                    saved.emplace_back(m, keep);
                    byte_at(rdram, m + kMtxKeep) = 3;
                }
            }
            const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
            if (next != 0 && depth < 64 && d != root) stack[depth++] = next;
            if (child != 0 && depth < 64) stack[depth++] = child;
        }
    }
    void restore(uint8_t* rdram) {
        for (const auto& [m, keep] : saved) byte_at(rdram, m + kMtxKeep) = keep;
        byte_at(rdram, gobj + kGObjLastDrawn) = last_drawn;
    }
};

// Draws `gobj` once more, as a partner: the model `slot` is drawn with
// (segment 4), in Keeby's colours or Kirby's own, the root moved by
// (dx, dz) for the draw. `draw` is the object's draw.
void draw_copy(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot, bool keeby_colours,
               float dx, float dz) {
    const uint32_t dobj = word(rdram, gobj + kGObjDObj);
    if (dobj == 0 || slot >= kSlots || !std::isfinite(dx + dz)) return;
    const uint32_t current = word(rdram, kModelOf + 4 * slot);
    const bool is_copy = current >= kKeebyModels && current < kKeebyModels + kKeebyModelBytes * kKeebyModelCopies;
    const uint32_t src = is_copy ? g.slot_model[slot] : current;  // (player B leads: player A's own colours)
    if (src == 0 || (src & 0x00FFFFFF) >= 0x00800000) return;
    uint32_t model = src;
    if (keeby_colours) {
        const auto body = g.body_palettes;  // (not player 2's own: its palettes stay as they were)
        model = keeby_copy(rdram, src, true);
        g.body_palettes = body;
        if (model == 0) return;
    }
    const uint32_t saved_x = word(rdram, dobj + kDObjPosX), saved_z = word(rdram, dobj + kDObjPosZ);
    word(rdram, kModelOf + 4 * slot) = model;
    word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + dx);
    word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + dz);
    // A model linked at absolute addresses: its parts' lists into the copy.
    uint32_t redirected[64][2];
    int n_redirected = 0;
    if (model != src) {
        uint32_t stack[64];
        int depth = 0;
        stack[depth++] = dobj;
        while (depth > 0 && n_redirected < 64) {
            const uint32_t d = stack[--depth];
            const uint32_t dl = word(rdram, d + kDObjDisplayList);
            if ((dl >> 24) == 0x80 && in_model(dl, src)) {
                redirected[n_redirected][0] = d;
                redirected[n_redirected][1] = dl;
                n_redirected++;
                word(rdram, d + kDObjDisplayList) = model + ((dl - src) & 0x00FFFFFF);
            }
            const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
            if (next != 0 && depth < 64) stack[depth++] = next;
            if (child != 0 && depth < 64) stack[depth++] = child;
        }
    }
    const uint32_t from = word(rdram, kDisplayListHead);
    FreshMatrices fresh(rdram, gobj, dobj);
    call(rdram, ctx, draw, gobj);
    fresh.restore(rdram);
    if (model != src) keeby_emitted(rdram, from, word(rdram, kDisplayListHead), 0);
    for (int i = 0; i < n_redirected; i++) word(rdram, redirected[i][0] + kDObjDisplayList) = redirected[i][1];
    word(rdram, dobj + kDObjPosX) = saved_x;
    word(rdram, dobj + kDObjPosZ) = saved_z;
    word(rdram, kModelOf + 4 * slot) = current;
}

// The partners drawn beside `gobj` (slot `slot`): `right` and `away` are
// the picture's right and depth on the ground (unit x, z), `width` Kirby's.
// `lead_keeby`: the one drawn is Keeby (player B leads).
void draw_partners(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot,
                   const float right[2], const float away[2], float width, bool lead_keeby) {
    // Player 2 is the one partner for now: Keeby, or player A in Kirby's
    // own colours while player B leads.
    constexpr int kPartners = 1;
    for (int i = 0; i < kPartners; i++) {
        const ScenePlace& p = kScenePlaces[i];
        const float dx = (-p.side * right[0] + p.back * away[0]) * width;
        const float dz = (-p.side * right[1] + p.back * away[1]) * width;
        draw_copy(rdram, ctx, draw, gobj, slot, !lead_keeby, dx, dz);
    }
}

bool unit(float& x, float& z) {
    const float len = std::sqrt(x * x + z * z);
    if (!(len > 1e-6f) || !std::isfinite(len)) return false;
    x /= len;
    z /= len;
    return true;
}

// Once a level frame (the top of coop_frame): the partner hidden while the
// lead is in a scene, held unless it is in one too (or still starting:
// a new room's), and set down by the lead after.
void scene_frame(uint8_t* rdram) {
    const bool in_level = word(rdram, kGameState) == kStateInLevel;
    if (in_level && g.active) g_scene.partner_seen = true;
    if (g_trace) {
        const uint32_t lead = word(rdram, kActionOf), partner = g.active ? word(rdram, kActionOf + 4 * kP2Slot) : ~0u;
        if (lead != g_scene.lead_action || partner != g_scene.partner_action) {
            g_scene.lead_action = lead;
            g_scene.partner_action = partner;
            fprintf(stdout, "[halberd] co-op trace: scene: lead action 0x%X, partner 0x%X, frame %d\n", lead, partner, g.frames);
            fflush(stdout);
        }
    }
    const bool scene = in_level && scenes_on() && g.active && p2_alive(rdram) && word(rdram, kJobKind) == kKirbyJob &&
                       !going_down() && !g.ret.active && lead_in_scene(rdram);
    if (scene) {
        show_partner(rdram, false);  // (every frame: a new room's partner too)
        g_scene.held = g.fresh_windows == 0 && !is_scene_action(word(rdram, kActionOf + 4 * kP2Slot));
        g_scene.was_held = g_scene.was_held || g_scene.held;
        if (g_scene.held) catch_up(rdram);  // with the lead: the camera does not lean to it, nor does it fly back
        g.far_frames = g.offscreen_frames = 0;
        if (!g_scene.hidden && g_trace) {
            fprintf(stdout, "[halberd] co-op trace: scene: partner hidden (%s)\n", g_scene.held ? "held" : "in its own");
            fflush(stdout);
        }
        g_scene.hidden = true;
        return;
    }
    if (g_scene.hidden) {
        if (g.active && p2_alive(rdram)) {
            if (g_scene.was_held) catch_up(rdram);
            if (!g.ret.active) show_partner(rdram, true);
        }
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: scene over: partner shown%s\n", g_scene.was_held ? " by the lead" : "");
            fflush(stdout);
        }
    }
    g_scene.hidden = g_scene.held = g_scene.was_held = false;
}

// The partner on the lead's spot (as a room starts, a level or a boss's
// arena; after a scene, or a flight back) is drawn where a scene's copy
// stands, fading to its own place as the two part: never inside the lead.
// Adds to the root of its model while it is drawn (coop_around_draw).
void scene_stack_shift(uint8_t* rdram, uint32_t dobj) {
    if (!scenes_on() || g.pose || dobj == 0) return;
    float d2 = 0.0f;
    for (uint32_t k = 0; k < 3; k++) {
        const float d = word_float(rdram, kPosOf[k] + 4 * kP2Slot) - word_float(rdram, kPosOf[k]);
        d2 += d * d;
    }
    const float d = std::sqrt(d2);
    if (!std::isfinite(d) || d >= kStackFar) return;
    const float w = std::clamp((kStackFar - d) / (kStackFar - kStackNear), 0.0f, 1.0f);
    float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
    float away[2] = {word_float(rdram, kViewProjection + 4 * 3), word_float(rdram, kViewProjection + 4 * 11)};
    if (!unit(right[0], right[1]) || !unit(away[0], away[1])) return;
    const ScenePlace& p = kScenePlaces[0];
    word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + w * (-p.side * right[0] + p.back * away[0]) * kSceneWidth);
    word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + w * (-p.side * right[1] + p.back * away[1]) * kSceneWidth);
}

// Whether the object manager leaves `gobj` out (the partner held in a
// scene), and whether it is not drawn (hidden: a new room's partner is made
// after scene_frame, visible).
bool scene_holds(uint8_t* rdram, uint32_t gobj) {
    return g_scene.held && !g.swapped && gobj != 0 && gobj == g.p2_gobj && p2_alive(rdram);
}
bool scene_hides(uint8_t* rdram, uint32_t gobj) {
    return g_scene.hidden && !g.swapped && gobj != 0 && gobj == g.p2_gobj && p2_alive(rdram);
}

// After Kirby's draw (coop_around_draw): in a scene, the partners beside
// the lead.
void scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (!g_scene.hidden || g.swapped || gobj == 0 || gobj != word(rdram, kGObjOf) || word(rdram, kJobKind) != kKirbyJob) return;
    float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
    float away[2] = {word_float(rdram, kViewProjection + 4 * 3), word_float(rdram, kViewProjection + 4 * 11)};
    if (!unit(right[0], right[1]) || !unit(away[0], away[1])) return;
    draw_partners(rdram, ctx, original, gobj, 0, right, away, kSceneWidth, g.lead_is_b);
}

// Player 2 dropped out (holding START): not in the story cutscenes either.
void scene_partner_left() {
    g_scene.partner_seen = false;
}

} // namespace

// func_80152DB8_ovl6 (an actor made with a model) and func_80152EA8_ovl6
// (an actor's model set): which model each cutscene actor has.
void halberd::coop_around_scene_model(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t step = word(rdram, kSceneCommand);
    uint32_t slot = 0, spec = 0;
    if (step != 0 && (step & 0x00FFFFFF) < 0x00800000) {
        slot = byte_at(rdram, step + 3);
        spec = word(rdram, step + 4);
    }
    original(rdram, ctx);
    if (slot < kSlots && step != 0) {
        g_scene.model[slot] = spec;
        g_scene.drawn[slot] = 0;
    }
}

// func_80154D60_ovl6(cutscene, mode): a story cutscene runs. Its models are
// loaded anew: the Keeby copies and palettes made before may be stale.
void halberd::coop_around_cutscene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    auto forget = [] {
        std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
        for (auto& m : g.models) m = {};
        g_scene.model.fill(0);
        g_scene.drawn.fill(0);
    };
    forget();
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: cutscene %d (player 2 %s)\n", static_cast<int32_t>(ctx->r4),
                g_scene.partner_seen ? "beside Kirby" : "not in it");
        fflush(stdout);
    }
    original(rdram, ctx);
    forget();
}

// The cutscene actors' draws (func_8015170C_ovl6 and its kin): Kirby with
// the partners beside him.
void halberd::coop_around_scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    original(rdram, ctx);
    if (gobj == 0 || (gobj & 0x00FFFFFF) >= 0x00800000) return;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot >= kSlots || !scenes_on() || !(g_scene.partner_seen || g_scene_test_partner) || !is_kirby_model(g_scene.model[slot])) return;
    if (g_trace && g_scene.drawn[slot] == 0) {
        g_scene.drawn[slot] = 1;
        fprintf(stdout, "[halberd] co-op trace: cutscene: Kirby (actor %u, model 0x%X), the partner beside him\n", slot, g_scene.model[slot]);
        fflush(stdout);
    }
    // The picture's depth and right on the ground, from the cutscene's camera.
    const uint32_t camera = word(rdram, kSceneCamera);
    const uint32_t cam = camera != 0 ? word(rdram, camera + kGObjDObj) : 0;
    if (cam == 0 || (cam & 0x00FFFFFF) >= 0x00800000) return;
    float away[2] = {word_float(rdram, cam + kCameraAt) - word_float(rdram, cam + kCameraEye),
                     word_float(rdram, cam + kCameraAt + 8) - word_float(rdram, cam + kCameraEye + 8)};
    if (!unit(away[0], away[1])) return;
    const float right[2] = {-away[1], away[0]};
    const uint32_t dobj = word(rdram, gobj + kGObjDObj);
    float scale = dobj != 0 ? word_float(rdram, dobj + kDObjScaleX) : 1.0f;
    if (!(scale > 0.01f && scale < 100.0f)) scale = 1.0f;
    const float width = (g_scene.model[slot] >> 16) == 4 ? kCutsceneWidth : kSceneWidth;
    draw_partners(rdram, ctx, original, gobj, slot, right, away, width * scale, false);
}
