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
// in slot 0 as always; enemies follow player 1, the camera too. What player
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
//
// Known limits: enemies only chase player 1; helpers and bosses are
// untested with two players.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
constexpr uint32_t kKirbyHp = 0x800D6E50;
constexpr uint32_t kKirbyAction = 0x8012E7C5;  // gKirbyState.action (byte)
constexpr uint32_t kKirbyController = 0x800D6FE8;
constexpr uint32_t kPlayerController0 = 0x80048F20;
constexpr uint32_t kPosX = 0x800E25D0, kPosY = 0x800E2790, kPosZ = 0x800E2950;
constexpr uint32_t kRailArrays[] = {0x800E5F90, 0x800E6150, 0x800E6BD0, 0x800E6D90,  // node, previous node, progress, previous
                                    kPosX, kPosY, kPosZ};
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
    bool hud_split = false;  // the HUD shows both players (draw_split_hud)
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
recomp_func_t* g_despawn = nullptr;       // func_800B1900(slot)
recomp_func_t* g_kirby_guarded = nullptr; // func_801103C4(slot): nonzero while Kirby cannot be hurt
recomp_func_t* g_hud_picture = nullptr;   // func_800A8BAC(id): a HUD picture (16-byte header)
recomp_func_t* g_draw_pip = nullptr;      // draw_hp_segment(i, filled)

void keeby_slot(uint8_t* rdram, uint32_t slot, bool own);  // Keeby, below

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
            keeby_slot(rdram, i, false);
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
             uint32_t a2 = 0) {
    recomp_context c = *ctx;
    c.r4 = static_cast<gpr>(static_cast<int32_t>(a0));
    c.r5 = static_cast<gpr>(static_cast<int32_t>(a1));
    c.r6 = static_cast<gpr>(static_cast<int32_t>(a2));
    f(rdram, &c);
    return static_cast<int32_t>(c.r2);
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
    set_p2_word(kKirbyHp, 0x40C00000);  // 6.0f: full health
    set_p2_word(kKirbyHp + 4, 0);         // no ability
    set_p2_word(kHudPower, 0);            // (its HUD copy too: player 1's was copied)
    g.active = true;
    g.knocked_out = false;
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);  // model caches may have moved
    for (auto& m : g.models) m = {};
    g.body_palettes.fill(0);
    g.fresh_windows = 30;  // its first frames: update and processes, plyInit among them
    g.frames = 0;
    g.far_frames = 0;
    g_hud_hp.store(6);
    fprintf(stdout, "[halberd] co-op: player 2 joined\n");
    fflush(stdout);
}

void restore_hud(uint8_t* rdram, const recomp_context* ctx);

void despawn(uint8_t* rdram, recomp_context* ctx, const char* why) {
    if (p2_alive(rdram) && g_despawn != nullptr) {
        call(rdram, ctx, g_despawn, kP2Slot);
    }
    // What player 2 made goes with them (an enemy they were holding would
    // otherwise be pulled to an empty slot).
    for (uint32_t i = 1; i < kSlots && g_despawn != nullptr && p2_alive(rdram); i++) {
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
void keeby(float& r, float& g, float& b) {
    g = (r + g) * 0.5f;
    b = b * 0.5f;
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

bool is_body_palette(uint32_t pal) {
    for (uint32_t b : g.body_palettes) {
        if (b != 0 && b == (pal & 0x00FFFFFF)) return true;
    }
    return false;
}

// A Keeby copy of a model (whatever is drawn through segment 4): body
// palette loads (G_SETTIMG of a 16-colour TLUT holding skin colours)
// pointed at yellow palettes, skin coloured primitive colours (the arms)
// made yellow. Copies are kept by source and reused.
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
        } else if (w0 == 0xFA000000) {  // G_SETPRIMCOLOR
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
        for (uint32_t c = 0; c < 20; c++) {
            uint16_t px = half(rdram, src + (sr * 20 + c) * 2);
            if (filled && brightest > 0.0f && px != half(rdram, empty + (sr * 20 + c) * 2) && px != corner) {
                const float l = std::min(1.0f, luminance(px) / brightest * 1.05f);
                px = rgba(tint.r * l, tint.g * l, tint.b * l, px);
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
// The panels' white is tinted with the row's player colour.
void draw_ability_rows(uint8_t* rdram, const recomp_context* ctx, const uint32_t power[2]) {
    const uint32_t theme = word(rdram, kHudTheme);
    const uint32_t blank = hud_picture(rdram, ctx, kHudIconIds, theme * 10);
    for (uint32_t panel = 0; panel < 2; panel++) {
        const uint32_t dst = kHudImage + (7 * 320 + kPanelX[panel]) * 2;
        for (uint32_t r = 0; r < 32; r++) {
            for (uint32_t c = 0; c < 24; c++) {
                half(rdram, dst + r * kHudRowBytes + c * 2) = panel_tint(half(rdram, blank + (r * 24 + c) * 2), r < 16 ? 0 : 1);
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
    const int p1 = static_cast<int>(std::clamp<int32_t>(static_cast<int32_t>(word(rdram, kHudHpShown)), 0, 6));
    const int p2 = static_cast<int>(std::lround(std::clamp(p2_health(), 0.0f, 6.0f)));
    for (int i = 0; i < 6; i++) {
        draw_half_pip(rdram, ctx, 0, i, i < p1, 4);
        draw_half_pip(rdram, ctx, 1, i, i < p2, 17);
    }
    const uint32_t power[2] = {word(rdram, kHudPower), p2_word(kHudPower)};
    draw_ability_rows(rdram, ctx, power);
    word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
}

// The HUD back as the game draws it for one player.
void restore_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (!g.hud_split) return;
    g.hud_split = false;
    const int shown = static_cast<int>(word(rdram, kHudHpShown));
    for (int i = 0; i < 6 && g_draw_pip != nullptr; i++) {
        call(rdram, ctx, g_draw_pip, static_cast<uint32_t>(i), i < shown ? 1 : 0);
    }
    word(rdram, kHudPowerDrawn) = 0xFFFFFFFF;  // the game redraws the ability panels
}

} // namespace

void halberd::coop_bind(recomp_func_t* request_track_general, recomp_func_t* despawn, recomp_func_t* kirby_guarded,
                        recomp_func_t* hud_picture, recomp_func_t* draw_pip) {
    g_request_track_general = request_track_general;
    g_despawn = despawn;
    g_kirby_guarded = kirby_guarded;
    g_hud_picture = hud_picture;
    g_draw_pip = draw_pip;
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
void halberd::coop_frame(uint8_t* rdram, recomp_context* ctx) {
    update_pad();
    if (g.cooldown > 0) g.cooldown--;
    const bool in_level = word(rdram, kGameState) == kStateInLevel;
    const bool p1 = word(rdram, kJobKind) == kKirbyJob;
    if (!settings().coop || !in_level || !p1) {
        if (g.active) despawn(rdram, ctx, settings().coop ? "not in a level" : "co-op turned off");
        return;
    }
    if (g.active && !p2_alive(rdram)) {
        // A new room (or the level again): the game made its objects anew,
        // player 1 included. Player 2 comes back at player 1's entry, with
        // the health and ability they had.
        const uint32_t hp = p2_word(kKirbyHp), ability = p2_word(kKirbyHp + 4);
        g.hud_split = false;  // the room's HUD picture is new
        spawn(rdram, ctx);
        if (g.active) {
            set_p2_word(kKirbyHp, hp);
            set_p2_word(kKirbyHp + 4, ability);
            set_p2_word(kHudPower, ability);  // as the game does for player 1 (game.c)
        }
        return;
    }
    if (!g.active) {
        if ((g.pad.pressed & 0x1000) != 0 && g.cooldown == 0) {  // START
            spawn(rdram, ctx);
            g.start_held = 0;
        }
        return;
    }
    if (g.fell) {  // a pit: one health, and back to player 1
        g.fell = false;
        const float hp = p2_health() - 1.0f;
        if (hp <= 0.0f) {
            g.knocked_out = true;
        } else {
            float h = hp;
            uint32_t bits;
            std::memcpy(&bits, &h, sizeof(bits));
            set_p2_word(kKirbyHp, bits);
            catch_up(rdram);
        }
    }
    if (g.knocked_out) {
        despawn(rdram, ctx, "knocked out; START to come back");
        g.cooldown = 90;
        return;
    }
    draw_split_hud(rdram, ctx);
    g.start_held = (g.pad.held & 0x1000) ? g.start_held + 1 : 0;
    if (g.start_held >= 60) {  // two seconds
        despawn(rdram, ctx, "dropped out");
        return;
    }
    g.frames++;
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
    const bool too_far = dx * dx + dy * dy + dz * dz > 2500.0f * 2500.0f || !std::isfinite(dx + dy + dz);
    g.far_frames = too_far ? g.far_frames + 1 : 0;
    g.offscreen_frames = on_screen(rdram, kP2Slot) ? 0 : g.offscreen_frames + 1;
    if (g.far_frames > 10 || g.offscreen_frames > 30) {  // off screen for a second, or lost
        catch_up(rdram);
        g.far_frames = 0;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: player 2 brought to player 1\n");
            fflush(stdout);
        }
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
void run_object(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (runs_player2(gobj)) {
        enter(rdram);
        original(rdram, ctx);
        leave(rdram);
        if (g.active) keeby_slot(rdram, kP2Slot, true);
        return;
    }
    if (owned_by_p2(rdram, gobj)) {
        const uint32_t slot = word(rdram, gobj + kGObjObjId);
        enter(rdram, false);
        word(rdram, kParentOf + 4 * slot) = 0;  // its parent is "the player" for the call
        original(rdram, ctx);
        if (word(rdram, kParentOf + 4 * slot) == 0) word(rdram, kParentOf + 4 * slot) = kP2Slot;
        leave(rdram);
        if (slot < kSlots && word(rdram, kParentOf + 4 * slot) == kP2Slot) keeby_slot(rdram, slot, false);
        return;
    }
    if (!g.active || g.swapped || gobj == 0) {
        original(rdram, ctx);
        return;
    }
    const uint16_t inhaling = half(rdram, kNumberInhaling);
    original(rdram, ctx);
    const uint16_t now = half(rdram, kNumberInhaling);
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (now != inhaling && slot < kSlots && word(rdram, kParentOf + 4 * slot) == kP2Slot) {
        half(rdram, kNumberInhaling) = inhaling;
        swap_region(rdram, kNumberInhaling & ~3u, 4);
        half(rdram, kNumberInhaling) = static_cast<uint16_t>(half(rdram, kNumberInhaling) + (now - inhaling));
        swap_region(rdram, kNumberInhaling & ~3u, 4);
    }
}

} // namespace

void halberd::coop_around_update(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    run_object(rdram, ctx, original, static_cast<uint32_t>(ctx->r4));
}

void halberd::coop_around_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r4);
    run_object(rdram, ctx, original, proc != 0 ? word(rdram, proc + kProcGObj) : 0);
}

// func_80123354(GObj*): Kirby's draw. Player 2 is drawn in its own light
// (its own hurt blink), which its update wrote into its copy.
void halberd::coop_around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool p2 = g.active && !g.swapped && static_cast<uint32_t>(ctx->r4) == g.p2_gobj && !g.globals.empty();
    if (p2) keeby_slot(rdram, kP2Slot, true);
    if (p2) swap_region(rdram, kLight, kLightSize);
    original(rdram, ctx);
    if (p2) swap_region(rdram, kLight, kLightSize);
}

// func_801105E8(attacker, body, contact): a hit on a player body. Run in
// player 2's place when the body is player 2's.
void halberd::coop_around_hurt(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t body = static_cast<uint32_t>(ctx->r5);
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
    add_hit_entry(rdram, ctx, original, kBodies);
}
void halberd::coop_around_shot(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    add_hit_entry(rdram, ctx, original, kShots);
}
void halberd::coop_around_effect(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    add_hit_entry(rdram, ctx, original, kEffects);
}

// func_8011D40C: Kirby is out (no health, or a pit) -- the level ends. For
// player 2: knocked out, they leave (coop_frame), the level goes on.
void halberd::coop_around_lost(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.swapped) {
        if (word_float(rdram, kKirbyHp) > 0.0f) {
            g.fell = true;  // a pit, with health left
        } else {
            g.knocked_out = true;
        }
        return;
    }
    original(rdram, ctx);
}
