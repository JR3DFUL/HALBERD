// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: co-op. A second Kirby for controller 2: START in a level
// drops in, holding START for two seconds drops out, and each Kirby has
// its own health ([enhancements] coop). As in Kirby's Return to Dream Land,
// the camera stays with player 1 and a player 2 off screen for a second is
// brought back to them; a pit costs player 2 one health and brings them
// back. Player 2's health is shown in the game's own HUD: the row of point
// star segments under player 1's health becomes player 2's health while
// they play (the game's own pip pictures, in the HUD's theme).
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
// in slot 0 as always; enemies follow player 1, the camera too.
//
// Around that:
//   - Hits. A Kirby registers its body in the player hit list
//     (D_8012D590, owner = its slot) during its own update: player 2's
//     entries come out as slot 0 and are relabelled kP2Slot afterwards.
//     func_801105E8, which hurts "Kirby" (hard-wired to player 1), is run
//     inside player 2's swap when the body hit is player 2's.
//   - Losing. func_8011D40C (out of health, or a pit) would end the level
//     for everyone; for player 2 a pit costs one health and brings them to
//     player 1, and no health left knocks them out (START brings them back).
//   - Off screen (the game's own view x projection, D_800D6ED0) for a
//     second, or very far: player 2 is moved to player 1.
//   - The hit list has room for five bodies and 26 shapes, and the game
//     stops (an endless loop) when it is full; player 2's body is left out
//     of a full list instead (func_80111574 returns a spare empty entry).
//
// Known limits (first version): enemies only chase player 1; an enemy
// player 2 inhales is pulled towards player 1; abilities, helpers and
// bosses are untested with two players.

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
constexpr uint32_t kBodyList = 0x8012D590;  // PlySlot[5], 0x24 bytes each, owner slot at +0
constexpr uint32_t kBodyCount = 0x8012D584;
constexpr uint32_t kBodyStride = 0x24;
constexpr uint32_t kShapeCount = 0x8012D190;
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
// The HUD (ovl1_13.c): a 320-pixel-wide 16-bit picture the game draws into.
// Health pips: 20x26 pictures (draw_hp_segment, D_800D53DC[theme * 2 +
// filled] through func_800A8BAC); the point-star row under them: 30
// segments of 4x11 at x 90, y 31 (draw_kirby_stars), 120 pixels wide.
constexpr uint32_t kHudImage = 0x800ED510;
constexpr uint32_t kHudRowBytes = 640;
constexpr uint32_t kHudStarRow = 0x271A;  // u16 index of the star row's first pixel
constexpr uint32_t kHudTheme = 0x800D6BB0;
constexpr uint32_t kHudPipIds = 0x800D53DC;
constexpr uint32_t kKirbyStars = 0x800D6E60;  // above the game's 8 MB, below fix_bg_copy's scratch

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
    uint32_t body_count_before = 0;
    std::array<uint8_t, 10> saved_pad0{};
    bool knocked_out = false;
    bool fell = false;
    int hud_drawn = -1;  // health last drawn into the HUD (-1: not drawn)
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
recomp_func_t* g_draw_stars = nullptr;    // draw_kirby_stars(count)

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

// Player 2 becomes player 1 for one call (see the top of the file).
void enter(uint8_t* rdram) {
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
    g.body_count_before = word(rdram, kBodyCount);
    if (g.fresh_windows > 0) {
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
    // Bodies player 2 registered just now carry slot 0: they are player 2's.
    const uint32_t count = std::min<uint32_t>(word(rdram, kBodyCount), 5);
    for (uint32_t i = g.body_count_before; i < count; i++) {
        uint32_t& owner = word(rdram, kBodyList + kBodyStride * i);
        if (owner == 0) owner = kP2Slot;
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
    g.active = true;
    g.knocked_out = false;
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
// projection (widened with widescreen_objects; otherwise the picture is
// widescreen_factor() times its width).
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
    const float limit_x = halberd::settings().widescreen_objects ? 1.0f : halberd::widescreen_factor();
    return std::fabs(sx) <= limit_x * 1.05f && std::fabs(sy) <= 1.15f;
}

float p2_health() {
    float hp;
    const uint32_t bits = p2_word(kKirbyHp);
    std::memcpy(&hp, &bits, sizeof(hp));
    return hp;
}

// Player 2's health in the HUD's point-star row: six pips, each the game's
// own 20x26 pip picture squeezed into the row's 11 lines.
void draw_p2_health(uint8_t* rdram, const recomp_context* ctx, int hp) {
    if (g_hud_picture == nullptr) {
        return;
    }
    const uint32_t theme = word(rdram, kHudTheme);
    uint32_t picture[2];
    for (uint32_t filled = 0; filled < 2; filled++) {
        const uint32_t id = word(rdram, kHudPipIds + 4 * (theme * 2 + filled));
        picture[filled] = static_cast<uint32_t>(call(rdram, ctx, g_hud_picture, id)) + 0x10;
    }
    const uint32_t row0 = kHudImage + kHudStarRow * 2;
    for (int i = 0; i < 6; i++) {
        const uint32_t src = picture[i < hp ? 1 : 0];
        const uint32_t dst = row0 + static_cast<uint32_t>(i) * 40;
        for (uint32_t r = 0; r < 11; r++) {
            const uint32_t sr = (r * 25 + 5) / 10;  // 11 of the 26 lines, spread out
            for (uint32_t k = 0; k < 40; k += 4) {
                word(rdram, dst + r * kHudRowBytes + k) = word(rdram, src + sr * 40 + k);
            }
        }
    }
    g.hud_drawn = hp;
}

// The star row back as the game draws it.
void restore_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (g.hud_drawn >= 0 && g_draw_stars != nullptr) {
        call(rdram, ctx, g_draw_stars, word(rdram, kKirbyStars));
    }
    g.hud_drawn = -1;
}

} // namespace

void halberd::coop_bind(recomp_func_t* request_track_general, recomp_func_t* despawn, recomp_func_t* kirby_guarded,
                        recomp_func_t* hud_picture, recomp_func_t* draw_stars) {
    g_request_track_general = request_track_general;
    g_despawn = despawn;
    g_kirby_guarded = kirby_guarded;
    g_hud_picture = hud_picture;
    g_draw_stars = draw_stars;
}

// Once per level frame, before the objects update (entry of func_800F61A0).
void halberd::coop_frame(uint8_t* rdram, recomp_context* ctx) {
    update_pad();
    if (g.cooldown > 0) g.cooldown--;
    const bool in_level = word(rdram, kGameState) == kStateInLevel;
    const bool p1 = word(rdram, kJobKind) == kKirbyJob;
    if (g.active && !p2_alive(rdram)) {
        g.active = false;  // the level went away with it
        g_hud_hp.store(-1);
        g.hud_drawn = -1;
    }
    if (!settings().coop || !in_level || !p1) {
        if (g.active) despawn(rdram, ctx, settings().coop ? "not in a level" : "co-op turned off");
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
    {
        const int hp = static_cast<int>(std::lround(std::clamp(p2_health(), 0.0f, 6.0f)));
        if (hp != g.hud_drawn || g.frames % 15 == 0) {  // also redraws over the game's own star updates
            draw_p2_health(rdram, ctx, hp);
        }
    }
    g.start_held = (g.pad.held & 0x1000) ? g.start_held + 1 : 0;
    if (g.start_held >= 60) {  // two seconds
        despawn(rdram, ctx, "dropped out");
        return;
    }
    g.frames++;
    if (g_trace && g.frames % 30 == 0) {
        fprintf(stdout, "[halberd] co-op trace: frame %d, %d windows, P2 action %u, P2 x %.1f y %.1f, P1 x %.1f, pad %04X %+d %+d, hp %d\n",
                g.frames, g_windows, (p2_word(kKirbyAction & ~3u) >> 16) & 0xFF, word_float(rdram, kPosX + 4 * kP2Slot),
                word_float(rdram, kPosY + 4 * kP2Slot), word_float(rdram, kPosX), g.pad.held, g.pad.x, g.pad.y,
                g_hud_hp.load());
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
void halberd::coop_around_update(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!runs_player2(static_cast<uint32_t>(ctx->r4))) {
        original(rdram, ctx);
        return;
    }
    enter(rdram);
    original(rdram, ctx);
    leave(rdram);
}

void halberd::coop_around_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r4);
    if (!g.active || g.swapped || proc == 0 || !runs_player2(word(rdram, proc + kProcGObj))) {
        original(rdram, ctx);
        return;
    }
    enter(rdram);
    original(rdram, ctx);
    leave(rdram);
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

// func_80111574(entry, owner): a body into the player hit list. A full
// list stops the game; player 2's body is left out of it instead.
void halberd::coop_around_body(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.swapped) {
        const uint32_t entry = static_cast<uint32_t>(ctx->r4);
        const uint32_t n = word(rdram, entry) != 0 ? 1 : 0;
        if (n + word(rdram, kShapeCount) + word(rdram, entry + 4) >= 0x1A || word(rdram, kBodyCount) >= 5) {
            for (uint32_t i = 0; i < 0x40; i += 4) word(rdram, kSpareBodyEntry + i) = 0;
            word(rdram, kSpareBodyEntry + 0x1C) = 0;                     // no shapes
            word(rdram, kSpareBodyEntry + 0x20) = kSpareBodyEntry + 0x24;  // (pointer the caller may read)
            ctx->r2 = static_cast<gpr>(static_cast<int32_t>(kSpareBodyEntry));
            return;
        }
    }
    original(rdram, ctx);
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
