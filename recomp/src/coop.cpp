// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: co-op (experimental). Up to three more Kirbys for
// controllers 2-4, drawn in the game's own colours for its minigames' four
// Kirbys (player 2 yellow as Keeby, player 3 green, player 4 blue): START in a level drops
// in, holding START for two seconds drops out, and each Kirby has its own
// health ([enhancements] coop). As in Kirby's Return to Dream Land, the
// camera stays with player 1 and a partner off screen for a second is
// brought back to them; a pit costs a partner one health and brings them
// back; a new room brings them along. The game's own HUD is split between
// the players (health pips in each player's colour, the ability box in a
// row for each of two, a quadrant for each of three or four).
//
// How. Kirby 64 has one player. Its player code keeps the player's state
// in globals (gKirbyState and friends) and, in many places, means "the
// player" by object slot 0 rather than by the object running. So each
// partner is the game's own Kirby object (job kind 0x12, made with
// request_track_general as func_8011C838 does) in a slot of its own
// (kSlotOf: 0x6F, 0x6E, 0x6D), and every time the object manager runs it
// (omGUpdateObj, omGDispatchProc: its update and its processes, threads
// included) it impersonates player 1: for that call
//   - slot 0 and the partner's slot trade places in every per-object array
//     (coop_arrays.inc), and the two GObjs trade objIds;
//   - the player globals (kPlayerGlobals) trade places with the partner's
//     copy;
//   - the player's controller reads the partner's controller.
// Afterwards everything is traded back. The rest of the game sees player 1
// in slot 0 as always; the camera follows player 1, and each enemy goes for
// one of the Kirbys (an enemy going for a partner runs the same way, see
// "targets"). What a partner makes in its turn (its inhale, its shots: parent slot 0 then) is
// relabelled as the partner's (parent its slot) and runs in the partner's
// place too, and so do the enemies it catches (the catch makes the partner
// their parent); a catch counted on player 1 is moved to the partner.
//
// Places and people. A Kirby's place is where it is: place 0 is the game's
// player (slot 0, "the lead"), places 1-3 the partners (kSlotOf). A
// person is who plays it: 0-3, players 1-4, with their controller and
// colour. Person p joins in place p; the lead going down hands slot 0 to
// another playing Kirby (swap_roles), so then person 0 is a partner.
//
// Around that:
//   - Hits. A Kirby registers its body, shots and effects in the player hit
//     lists (owner = its slot) during its own turn: a partner's entries come
//     out as slot 0 and are relabelled with its slot afterwards.
//     func_801105E8, which hurts "Kirby" (hard-wired to player 1), is run
//     inside a partner's swap when the body hit is the partner's.
//   - Losing. func_8011D40C (out of health, or a pit) would end the level
//     for everyone; for a partner a pit costs one health and brings them
//     to player 1, and no health left knocks them out (START brings them
//     back).
//   - Off screen (the game's own view x projection, D_800D6ED0) for a
//     second, or very far: a partner is moved to player 1.
//   - The hit lists have room for 5 bodies, 10 shots and 10 effects and 26
//     shapes, and the game stops (an endless loop) when one is full; a
//     partner's entry is left out of a full list instead (a spare empty
//     entry).
//   - Drawing. Kirby's light (with its hurt blink) is a global the draw
//     reads: each partner is drawn with its own. Its model is drawn from a
//     copy in its player's colours.
//   - Cutscenes (always with co-op, see "scenes"): in Kirby's
//     scripted moves and the story cutscenes he is drawn again beside
//     himself for each partner, in its colours.
//
// Known limits: bosses but Whispy Woods are untested with more than one
// player, bosses with more than two. (The helpers carry everyone: see
// "dedede".)

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <utility>
#include <thread>
#include <vector>

#include "halberd.hpp"
#include "kirby_face.h"
#include "kirby_looks.hpp"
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

// Players and places (see the top). The partners' slots are the last
// ones: request_track_general never reaches them in a level (Kirby's
// things take 0xE-0x1E, enemies 0x1E-0x50, effects from 0x4A up, the
// lowest free first), and an effect skips a taken one.
constexpr int kPlayers = 4;
constexpr uint32_t kSlotOf[kPlayers] = {0, 0x6F, 0x6E, 0x6D};
constexpr uint32_t kKirbyJob = 0x12;

constexpr uint32_t kGameState = 0x800BE4F0;
constexpr uint32_t kStateInLevel = 15, kStateBossBattles = 33;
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
constexpr int kGoalWait = 300;                // frames the first to land waits for the others
constexpr uint32_t kGoalPrizeGone = 0x800E9AA0;     // D_800E9AA0, per prize: sent away (its clean-up)
constexpr uint32_t kGoalPrizeSparkle = 0x800EA520;  // D_800EA520, per prize: its sparkle (a particle)
constexpr float kPartnerSide = 6.0f;       // how far to Kirby's left a partner is drawn (times its place)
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
// the room's entry node and progress. A partner's first runs see player 1's.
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
constexpr uint32_t kHpOfSlot = 0x800E7B20;  // D_800E7B20[0]: an object's health, Kirby's in his slot
constexpr uint32_t kHudPowerDrawn = 0x800D6EA8;
constexpr uint32_t kPanelX[2] = {228, 264};
// The ability box in the HUD picture (x, y, w, h), every theme's panels in
// it; its halves meet at line 23, the panels' middle.
constexpr uint32_t kBoxX = 220, kBoxY = 0, kBoxW = 76, kBoxH = 47, kBoxMiddle = 23;
// Each player's colour: player 1 Kirby's pink, player 2 Keeby's yellow,
// player 3 green, player 4 blue; the minigames' own once read (see
// "colours").
struct Rgb {
    float r, g, b;
};
Rgb kPlayerColour[kPlayers] = {
    {1.00f, 0.55f, 0.74f}, {1.00f, 0.86f, 0.20f}, {0.36f, 0.88f, 0.30f}, {0.30f, 0.58f, 1.00f}};
// A partner's model (gSegment4StartArray[slot], which the draw sets as
// segment 4: every list and vertex of the model is reached through it) is
// drawn from a copy in its player's colours, above the game's 8 MB.
constexpr uint32_t kModelOf = 0x800DF4D0;
constexpr uint32_t kKeebyModels = 0x80A40400;    // kKeebyModelCopies copies
constexpr uint32_t kKeebyModelBytes = 0x10000;
constexpr uint32_t kKeebyModelCopies = 11;        // up to 0x80AF0400, below border_zoom's area (0x80B00000)
// Their palettes, 32 bytes each, after them (and the fly-back stars'
// copies). A cutscene's Kirby models hold up to six skin palettes each
// (their faces), for three players.
constexpr uint32_t kKeebyPalettes = 0x80AF8000;
constexpr uint32_t kKeebyPaletteSlots = 128;
static_assert(kKeebyPalettes >= kKeebyModels + kKeebyModelBytes * kKeebyModelCopies);
// Then his faces with whole eyes (kirby_looks.cpp), up to 64 x 64 4-bit pixels.
constexpr uint32_t kFaces = kKeebyPalettes + 32 * kKeebyPaletteSlots, kFaceBytes = 0x800, kFaceSlots = 14;
static_assert(kFaces + kFaceBytes * kFaceSlots <= 0x80B00000);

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

// A Kirby going down while another plays on (see "lives").
// A place a Kirby stood on in this room (see "footing").
struct Footing {
    uint32_t area = ~0u;  // D_800BE508 then (~0: none)
    uint32_t rail[std::size(kRailArrays)] = {};
    std::array<uint8_t, kPositionStateSize> state{};
};

struct Down {
    bool active = false;
    uint32_t gobj = 0;    // the Kirby going down
    bool anim = false;    // through the game's death; else (a pit) out at once
    bool done = false;    // its death process is over; its animation plays on
    int shown = 0;        // frames of it since
};

// A partner too far away flies back to the lead as a star (see "return").
struct Return {
    bool active = false;
    int frame = 0, frames = 0;
    float from[3] = {};
    uint32_t sparkle = 0;  // the star's sparkles (an effect generator)
    uint32_t star = 0;     // the spinning star with them (flyback_star_make), its slot
    int to = 0;            // the place it flies to (set down by it as it is then), or -1: the spot below
    uint32_t rail[std::size(kRailArrays)] = {};  // that spot on the path (kRailArrays)
    std::array<uint8_t, kPositionStateSize> state{};  // and its idea of it (gPositionState)
    bool pose = false;     // it holds up the boss's crystal as it lands
    bool seat = false;     // to its seat on a helper's ride ("dedede"): it rides from when it lands
};

// A partner inhaled by another Kirby (see "gulp"): one per partner place,
// its victim's.
struct Gulp {
    enum Phase { kNone, kPull, kMouth, kFlying } phase = kNone;
    int holder = 0;  // the place of the Kirby holding it
    uint32_t victim_gobj = 0;
    uint32_t star = 0, star_gobj = 0;  // the dump star standing in for it
    int frames = 0;
    float from[3] = {};
    float scale[3] = {1.0f, 1.0f, 1.0f};  // its model's, before
    float hp = 0.0f;           // the health the gulp gives (gulp_begin)
    uint32_t power = 0;        // its power, which the star carries (the gulp gives it)
    bool swallowing = false;   // the holder swallowing it (the gulp, or its star told to go)
    bool hit = false;          // the star hit an enemy
    uint32_t anim = 0;         // what its model plays (see victim_anim); 0 its own
    bool up = false;           // held up over the holder's head (it shows there)
    float yaw = 0.0f;          // its model's turn while it flies
    bool stopped = false;      // the star hit something (an enemy or not)
    uint32_t rail[4] = {};     // where the star was last on the path, and its position
    float at[3] = {};
    float facing = 1.0f;
    // where it was caught: its place on the path, and its idea of it
    uint32_t caught_rail[std::size(kRailArrays)] = {};
    std::array<uint8_t, kPositionStateSize> caught_state{};
};

// A Kirby by its place (0 the lead, 1-3 the partners; see the top).
struct Kirby {
    int person = -1;  // who plays it (0-3), -1 nobody; place 0 always has one
    // partners
    bool active = false;
    uint32_t gobj = 0;
    std::vector<uint8_t> globals;  // its copy of kPlayerGlobals, in order (bytes, N64 order)
    bool fell = false;
    Return ret;
    int offscreen_frames = 0;
    int far_frames = 0;
    int beside = -1;        // in the last boss's fight: frames left of its way out from behind the lead (-1: not there yet)
    int fresh_windows = 0;  // windows left in which it starts at the lead's spot
    bool stacked = false;   // put on the lead's spot (a start, catch_up): steps out of it (step_out)
    int step_frames = 0;
    float step_best = 0.0f;
    bool step_back = false;  // its spot ahead was taken (a wall, a ledge): it steps behind the lead instead
    uint32_t target[5] = {};  // where the door on its piece of path leads (coop_around_door_target)
    bool target_set = false;
    Gulp gulp;  // it is held by another Kirby
    // any place
    Down down;
    float hp_seen = -1.0f;  // its health last frame (-1: not yet)
    float meal = 0.0f;      // what it ate since would heal, its own health full or not (change_kirby_hp)
    bool squeezed = false;   // under a door closing as it came in: to the lead
    Footing footing[2];      // where it last stood: [0] lately, [1] the one before ("footing")
    int footing_frames = 0;
};

// Who plays: each person's controller, read once a frame.
struct Person {
    Pad pad;
    float step = 0.0f;   // step_out: the stick pushed for it while it does not move itself
    bool own = false;    // its controller moves it (this frame)
    int start_held = 0;
    int cooldown = 0;
    bool plugged = false;  // its controller has been there
    int unplugged = 0;     // frames since it went
    float left_with = 0.0f;  // the health it had as it left the game (0: it did not)
    enum class Life { None, Paid, Owed } life = Life::None;  // went down: with a life to spare or not ("lives")
};

struct Coop {
    Kirby k[kPlayers];  // by place
    Person people[kPlayers];
    // inside a partner's window
    bool swapped = false;
    std::thread::id window_thread;  // the game thread that opened it (coop_thread_ended)
    int in = 0;  // the partner whose window it is
    uint32_t p1_gobj = 0;
    uint32_t counts_before[3] = {};
    std::array<bool, 0x70> free_before{};
    std::array<uint8_t, 10> saved_pad0{};
    uint32_t saved_entry_node = 0, saved_entry_progress = 0;
    bool lead_fell = false;
    int hud_split = 0;  // the HUD shows the players (draw_split_hud): 2 in rows, 4 in quadrants; 0 not
    // The ability box as the HUD picture had it (its frame is part of the
    // picture), kept while it is split; empty when not kept.
    std::vector<uint16_t> hud_box;
    uint16_t hud_band[26] = {};  // the health bar's own colour by line, behind the pips (draw_quarter_pip)
    bool final_down = false;  // all down: the game's own death, a life lost
    int door_in = 0;          // a Kirby walks into a door alone (1, 2 once its walk shows), the others stay
    bool life_lost = false;   // that death ended the room: it starts again (life_lost())
    uint32_t played = 0;      // the people who played in this level (by bit), but for those who dropped out
    // While Kirbys go down, the level's song and its end (see "lives").
    bool song_pending = false;  // the level's song comes back after the death music
    uint32_t song = 0;
    int song_wait = 0;
    uint32_t level_end[3] = {};  // D_800D6B54, D_800D6B58, D_800BE4F8 before
    int partner_door = 0;   // a partner went into a door: it leads through it (its place)
    int partner_boards = 0; // a partner walked up to a helper's ride: it leads onto it (its place)
    bool pose = false;      // everyone holding up a boss's crystal (coop_around_crystal_pose)
    int pose_by = 0;        // the place whose pickup byte leads
    bool pose_lead_pending = false;  // the lead's pose still to start (coop_frame)
    float cam_shift[3] = {};  // where the camera leans from the lead now (eased as the camera moves)
    float cam_target[3] = {};  // where it should lean (coop_frame)
    int cam_node = -1;          // the lead's path node at the last camera tick (-1: none yet in this room)
    bool cam_new_lead = false;  // another Kirby leads since that tick (swap_roles): its own place on the path
    float cam_last[2][6] = {};  // the camera's look-at point and eye at the last two ticks
    float cam_carry[6] = {};    // a jump at a node change, eased out (coop_around_camera_limits)
    bool door_through = false;  // a partner went into its door: that target stands
    uint32_t door_target[5] = {};
    int lead_back = 0;  // player 1 came back as a partner (its place): it leads again once it is set up
    uint32_t boss_gobj = 0;  // the boss whose health was made more (coop_around_boss_health)
    // Health sharing (see "share"): a while after one eats, touching
    // another gives them as much.
    struct Share {
        int frames = 0;  // left of the while
        int giver = 0;   // its place
        float amount = 0.0f;
        bool candy = false;  // the giver ate the invincibility candy: those touched are invincible too
        uint32_t sparkle = 0;
        int sparkle_frames = 0;
        bool waited = false;  // (trace)
        int candy_seen[kPlayers] = {-1, -1, -1, -1};  // by place: its invincibility frames left last frame (0 none)
        // a partner's health pips, by person, ticking to its health as the
        // game's own do (tick_partner_pips); -1 shown as it is
        int pips[kPlayers] = {-1, -1, -1, -1};
        int pip_wait[kPlayers] = {};
        // a kiss (see "smooch"): the two kissing (their objects, the giver's
        // first), every Kirby held for it, those that gain at its end
        int kiss_frame = -1;
        uint32_t kiss_gobj[2] = {};
        uint32_t kiss_held[kPlayers] = {};
        uint32_t kiss_gets[kPlayers] = {};
        float kiss_gain = 0.0f;  // (each gets what fits of it)
        uint32_t kiss_candy = 0;  // the object of the one whose invincibility is shared; 0 none
        float kiss_mid[3] = {};
    } share;
    // The goal room's game for everyone (see "goal").
    uint32_t goal_end = 0xFFFFFFFF;  // the level-end object the first to finish made
    uint32_t goal_prizes[7] = {};
    bool goal_prizes_restore = false;
    int goal_taken[7] = {};        // each prize: the place (+1) of the Kirby that landed on it
    uint32_t goal_hidden[7] = {};  // prizes out of a Kirby's clean-up loop, until it sleeps
    bool goal_hiding = false;
    float goal_line = 0.0f;  // the z the lead walked in along
    bool goal_line_set = false;
    float goal_in_x[kPlayers] = {};  // each place: the x where its walk in ended
    bool goal_in_set[kPlayers] = {};
    uint32_t boss_hp_bits = 0;  // and what it was made
    uint32_t boss_slot = 0;     // the last boss whose bar started (for the test aid)
    int boss_bar_frame = -1;
    int stutter = 0;  // frames in which nothing runs
    uint32_t palette_src[kKeebyPaletteSlots] = {};
    int palette_person[kKeebyPaletteSlots] = {};
    uint32_t palette_sum[kKeebyPaletteSlots] = {};  // of the colours it was made from
    // Model copies: source, a checksum of its start (a model cache entry
    // can be reused for another model), whose colours, last use.
    struct ModelCopy {
        uint32_t src = 0, sum = 0, used = 0;
        bool body = false;  // uses one of a Kirby's body palettes
        int person = 0;
    } models[kKeebyModelCopies];
    uint32_t model_tick = 0;
    std::array<uint32_t, 0x70> slot_model{};  // the source behind a slot's copy
    std::array<uint32_t, kKeebyPaletteSlots> body_palettes{};  // in the partners' own models
    int frames = 0;
};
Coop g;
int g_windows = 0;  // partner windows since the last trace
const bool g_trace = [] {
    const char* t = std::getenv("HALBERD_COOP_TRACE");
    return t != nullptr && t[0] == '1';
}();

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

void keeby_slot(uint8_t* rdram, uint32_t slot, bool own, int person);  // colours, below
bool goal_room(uint8_t* rdram);  // goal, below
void scene_frame(uint8_t* rdram);  // scenes, below
bool scene_holds(uint8_t* rdram, int i);
bool scene_hides(uint8_t* rdram, int i);
bool is_scene_action(uint32_t action);  // a move the game makes for Kirby (scenes, below)
void step_out(uint8_t* rdram);
void lead_to_partner(uint8_t* rdram, int i);  // lives, below
uint32_t pickup_word(uint8_t* rdram, int i);  // the crystal pose, below
void follow_pickup(uint8_t* rdram, int i, uint32_t from);
void let_go_climb(uint8_t* rdram, int i);
void scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj);
void scene_partner_left(int person);
void test_p2_input(int person, uint16_t& buttons, float& x);  // power stars, below (a test aid)
void star_test_aids(uint8_t* rdram, const recomp_context* ctx, bool in_level);
uint32_t flyback_star_make(uint8_t* rdram, const recomp_context* ctx, int person);  // (power stars, below)
void flyback_star_place(uint8_t* rdram, uint32_t star, const float pos[3], int frame);
void flyback_star_remove(uint8_t* rdram, const recomp_context* ctx, uint32_t star);
void pass_powers(uint8_t* rdram, const recomp_context* ctx);
bool star_hit_test(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
void other_caught(uint8_t* rdram, int i, int by, uint32_t slot, uint16_t inhaling);
void update_ride(uint8_t* rdram);  // piggyback, below
void ride_pad(uint8_t* rdram, int place);
void ride_draw(uint8_t* rdram, uint32_t gobj, bool before);
int smooch_pair(uint8_t* rdram, int giver, int taker, float d2);  // smooch, below
void smooch_begin(uint8_t* rdram, const recomp_context* ctx, int giver, int taker, float gain, const float mid[3]);
int stack_base(int p);
uint32_t ks_get(uint8_t* rdram, int i, uint32_t address, int n);  // gulp, below
void ks_set(uint8_t* rdram, int i, uint32_t address, int n, uint32_t v);
int ride_under(int place);  // the place a Kirby rides on, -1 none (piggyback, below)
void smooch_cancel(uint8_t* rdram);
bool smooching(uint8_t* rdram, int i);
bool in_ride(int place);  // riding or carrying (piggyback, below)
bool riding(int place);
bool ride_pair(int a, int b);
void update_dedede(uint8_t* rdram, const recomp_context* ctx);  // King Dedede, below
bool dedede_carries(uint8_t* rdram);
bool dedede_aboard(int place);
bool dedede_together(int a, int b);
bool dedede_seat_at(uint8_t* rdram, int i, float out[3]);
void dedede_seated(int i);
bool lead_boards(uint8_t* rdram);
bool lead_watches(uint8_t* rdram);
void dedede_pad(uint8_t* rdram);
bool dedede_swap(uint8_t* rdram, int i);
void dedede_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj);
bool helper_stays(uint8_t* rdram, uint32_t slot);
bool boards_another(uint8_t* rdram, uint32_t node);
void helper_colours(uint8_t* rdram, uint32_t gobj);
void start_frame(uint8_t* rdram, recomp_context* ctx);  // start, below
bool ring_node(uint8_t* rdram, uint32_t node);  // a ring arena's path ("the camera's focus")
uint32_t ports_in_use(uint8_t* rdram);  // a bit a player: those with a controller the game counts, and player 1
bool here(int person);                  // has a controller, or the keyboard
bool scene_shows(uint8_t* rdram, int person);  // stands beside Kirby in the cutscenes and the like
void start_out(int person, bool out);
void start_down(uint8_t* rdram, int person);  // the player went down
bool start_lost(uint8_t* rdram, int person);  // and stays out (the Boss Battles)
bool perfect_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj);  // ("results")
void start_refused(int person, int cooldown);
bool start_shows(uint8_t* rdram, int person);
void select_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot);
bool ride_process(uint8_t* rdram, const recomp_context* ctx, uint32_t proc, uint32_t gobj);
bool ride_seated(uint8_t* rdram, int place);

// ---------------------------------------------------------------- places
// Helpers by place: `for_partners` runs f(i) for places 1-3.

template <typename F>
void for_partners(F&& f) {
    for (int i = 1; i < kPlayers; i++) f(i);
}

int lead_person() {
    return g.k[0].person < 0 ? 0 : g.k[0].person;
}

// Any partner in the game (its object made; it may be going down).
bool any_active() {
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active) return true;
    }
    return false;
}

size_t globals_size() {
    size_t n = 0;
    for (const Region& r : kPlayerGlobals) n += r.size;
    return n;
}

// Where a global's bytes are in a partner's copy (-1: not a player global).
long globals_at(uint32_t address, uint32_t size) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + size <= r.address + r.size) return static_cast<long>(at + address - r.address);
        at += r.size;
    }
    return -1;
}

// The HUD's own words (what it shows, the boss bar) are the screen's, not a
// player's: they stay. The HUD's tick can run, or go on, while a partner's
// object waits in its window, and with the partner's words in place it
// painted the boss bar out.
void swap_globals(uint8_t* rdram, Kirby& p) {
    const auto screen = [](uint32_t a) {
        return a >= kHudScreen.address && a < kHudScreen.address + kHudScreen.size &&
               std::find(std::begin(kHudOwn), std::end(kHudOwn), a & ~3u) == std::end(kHudOwn);
    };
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        for (uint32_t i = 0; i < r.size; i++, at++) {
            if (!screen(r.address + i)) std::swap(byte_at(rdram, r.address + i), p.globals[at]);
        }
    }
}

void copy_globals_out(uint8_t* rdram, Kirby& p) {
    p.globals.resize(globals_size());
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        for (uint32_t i = 0; i < r.size; i++) {
            p.globals[at++] = byte_at(rdram, r.address + i);
        }
    }
}

// A partner's copy of one global word (outside its window).
void set_word(int i, uint32_t address, uint32_t value) {
    const long at = globals_at(address, 4);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (int b = 0; b < 4; b++) g.k[i].globals[at + b] = static_cast<uint8_t>(value >> (24 - 8 * b));
}
uint32_t get_word(int i, uint32_t address) {
    const long at = globals_at(address, 4);
    if (at < 0 || g.k[i].globals.empty()) return 0;
    const std::vector<uint8_t>& v = g.k[i].globals;
    return (uint32_t(v[at]) << 24) | (uint32_t(v[at + 1]) << 16) | (uint32_t(v[at + 2]) << 8) | v[at + 3];
}

// A partner's copy of a run of global bytes, from where they are in RDRAM.
void set_bytes(uint8_t* rdram, int i, uint32_t address, uint32_t size, uint32_t from) {
    const long at = globals_at(address, size);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (uint32_t b = 0; b < size; b++) g.k[i].globals[at + b] = byte_at(rdram, from + b);
}
void get_bytes(uint8_t* rdram, int i, uint32_t address, uint32_t size, uint32_t to) {
    const long at = globals_at(address, size);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (uint32_t b = 0; b < size; b++) byte_at(rdram, to + b) = g.k[i].globals[at + b];
}

// One region of the player globals traded with a partner's copy.
void swap_region(uint8_t* rdram, int i, uint32_t address, uint32_t size) {
    const long at = globals_at(address, size);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (uint32_t b = 0; b < size; b++) std::swap(byte_at(rdram, address + b), g.k[i].globals[at + b]);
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

// Partner i's object is there (outside its window).
bool alive(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    return g.k[i].active && word(rdram, kJobKind + 4 * slot) == kKirbyJob && word(rdram, kGObjOf + 4 * slot) == g.k[i].gobj;
}

bool going_down(int i) {
    return g.k[i].down.active;
}

bool any_down() {
    for (const Kirby& k : g.k) {
        if (k.down.active) return true;
    }
    return false;
}

// Partner i plays: in the game and not going down.
bool playing(uint8_t* rdram, int i) {
    return alive(rdram, i) && !going_down(i);
}

// Partner i is held in another Kirby's mouth (or rides its star): see "gulp".
bool held(int i) {
    return i > 0 && g.k[i].gulp.phase != Gulp::kNone;
}
// Kirby i holds a partner; or takes part in a gulp either way.
bool holding(int i) {
    for (int v = 1; v < kPlayers; v++) {
        if (held(v) && g.k[v].gulp.holder == i) return true;
    }
    return false;
}
bool any_gulp() {
    for (int v = 1; v < kPlayers; v++) {
        if (held(v)) return true;
    }
    return false;
}

// A partner playing, the first; 0 if none. `free`: one not held in a
// mouth (to take the lead's place).
int first_playing(uint8_t* rdram, bool free = false) {
    for (int i = 1; i < kPlayers; i++) {
        if (playing(rdram, i) && !(free && held(i))) return i;
    }
    return 0;
}

int playing_count(uint8_t* rdram) {
    int n = 0;
    for_partners([&](int i) { n += playing(rdram, i) ? 1 : 0; });
    return n;
}

// The partner whose object `gobj` is (outside a window); 0 if none.
int partner_of_gobj(uint32_t gobj) {
    if (g.swapped || gobj == 0) return 0;
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active && g.k[i].gobj == gobj) return i;
    }
    return 0;
}

// The partner whose slot is `slot`; 0 if none.
int partner_of_slot(uint32_t slot) {
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active && kSlotOf[i] == slot) return i;
    }
    return 0;
}

// An object a partner made (its inhale, its shots, enemies it caught):
// parent its slot. Runs as the partner's, in its place; 0 if none.
int owned_by(uint8_t* rdram, uint32_t gobj) {
    if (g.swapped || gobj == 0) return 0;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot == 0 || slot >= kSlots || word(rdram, kGObjOf + 4 * slot) != gobj) return 0;
    const int i = partner_of_slot(word(rdram, kParentOf + 4 * slot));
    return (i != 0 && slot != kSlotOf[i] && alive(rdram, i)) ? i : 0;
}

bool is_partner_slot(uint32_t slot) {
    for (int i = 1; i < kPlayers; i++) {
        if (kSlotOf[i] == slot) return true;
    }
    return false;
}

bool node_ok(uint8_t* rdram, uint32_t node);  // (on a piece of this room's path, below)

// A level, or a boss in Boss Battles (func_800A34C8: one after the other).
bool level_played(uint8_t* rdram) {
    const uint32_t state = word(rdram, kGameState);
    return state == kStateInLevel || state == kStateBossBattles;
}

// Partner i becomes player 1 for one call (see the top of the file).
// `itself`: the partner's own object runs (not one of its belongings).
void enter(uint8_t* rdram, int i, bool itself = true) {
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    g.p1_gobj = word(rdram, kJobKind) == kKirbyJob ? word(rdram, kGObjOf) : 0;
    swap_slots(rdram, 0, slot);
    swap_globals(rdram, p);
    word(rdram, p.gobj + kGObjObjId) = 0;
    if (g.p1_gobj != 0) {
        word(rdram, g.p1_gobj + kGObjObjId) = slot;
    }
    for (int b = 0; b < 10; b++) {
        g.saved_pad0[b] = byte_at(rdram, kPlayerController0 + b);
    }
    const Pad& pad = g.people[p.person < 0 ? 0 : p.person].pad;
    write_pad(rdram, kPlayerController0, pad);
    write_pad(rdram, kKirbyController, pad);
    g.counts_before[0] = word(rdram, kBodies.count);
    g.counts_before[1] = word(rdram, kShots.count);
    g.counts_before[2] = word(rdram, kEffects.count);
    for (uint32_t s = 0; s < kSlots; s++) g.free_before[s] = word(rdram, kJobKind + 4 * s) == 0xFFFFFFFF;
    const bool fresh = itself && p.fresh_windows > 0;
    if (fresh) p.fresh_windows--;
    // (once the lead's start has run, in a new room: until then the room's own entry)
    if (fresh && node_ok(rdram, word(rdram, kRailNode + 4 * slot))) {
        g.saved_entry_node = word(rdram, kEntryNode);
        g.saved_entry_progress = word(rdram, kEntryProgress);
        word(rdram, kEntryNode) = word(rdram, kRailNode + 4 * slot);  // player 1's, in the partner's slot now
        word(rdram, kEntryProgress) = word(rdram, kRailProgress + 4 * slot);
    } else {
        g.saved_entry_node = g.saved_entry_progress = 0xFFFFFFFF;
    }
    g.swapped = true;
    g.in = i;
    g.window_thread = std::this_thread::get_id();
    g_windows++;
}

void leave(uint8_t* rdram) {
    const int i = g.in;
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    // Hit list entries made just now carry slot 0: they are the partner's.
    const HitList* lists[] = {&kBodies, &kShots, &kEffects};
    for (int l = 0; l < 3; l++) {
        const uint32_t count = std::min<uint32_t>(word(rdram, lists[l]->count), lists[l]->capacity);
        for (uint32_t e = g.counts_before[l]; e < count; e++) {
            uint32_t& owner = word(rdram, lists[l]->entries + kHitStride * e);
            if (owner == 0) owner = slot;
        }
    }
    for (int b = 0; b < 10; b++) {
        byte_at(rdram, kPlayerController0 + b) = g.saved_pad0[b];
    }
    if (g.saved_entry_node != 0xFFFFFFFF) {
        word(rdram, kEntryNode) = g.saved_entry_node;
        word(rdram, kEntryProgress) = g.saved_entry_progress;
    }
    swap_globals(rdram, p);
    swap_slots(rdram, 0, slot);
    if (g.p1_gobj != 0) {
        word(rdram, g.p1_gobj + kGObjObjId) = 0;
    }
    // Objects made just now with parent slot 0 were made by the partner.
    for (uint32_t s = 1; s < kSlots; s++) {
        if (!is_partner_slot(s) && g.free_before[s] && word(rdram, kJobKind + 4 * s) != 0xFFFFFFFF &&
            word(rdram, kParentOf + 4 * s) == 0) {
            word(rdram, kParentOf + 4 * s) = slot;
            keeby_slot(rdram, s, false, p.person);
        }
    }
    g.swapped = false;
    g.in = 0;
    if (word(rdram, kJobKind + 4 * slot) == kKirbyJob && word(rdram, kGObjOf + 4 * slot) == p.gobj) {
        word(rdram, p.gobj + kGObjObjId) = slot;
    } else {
        p.active = false;  // its object went away during the call
    }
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

// Every player's controller (their own port, whoever leads).
void update_pads() {
    for (int person = 0; person < kPlayers; person++) {
        uint16_t buttons = 0;
        float x = 0.0f;
        float y = 0.0f;
        if (!halberd::input_get_player(person, &buttons, &x, &y)) {
            buttons = 0;
            x = y = 0.0f;
        }
        test_p2_input(person, buttons, x);
        Person& who = g.people[person];
        who.own = x != 0.0f || y != 0.0f || (buttons & 0x0F00) != 0;
        if (!who.own && who.step != 0.0f) {  // as if its player pushed the stick (step_out)
            x = who.step;
            buttons |= who.step < 0.0f ? 0x0200 : 0x0100;  // L_JPAD / R_JPAD, as the stick gives them
        }
        Pad& p = who.pad;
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
}

void gulp_clear_mouth(uint8_t* rdram, int i);  // ("gulp")
void spot_new(int i);  // ("spots", below)
void spot_fresh(uint8_t* rdram, const recomp_context* ctx, int i);
void spot_scene_over(int i);
void spot_frame(uint8_t* rdram, const recomp_context* ctx);
void spot_glide(int i, uint8_t* rdram, uint32_t dobj);

// Partner place i made for `person`.
void spawn(uint8_t* rdram, recomp_context* ctx, int i, int person, bool new_room = false) {
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    const uint32_t saved_current = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = 0;
    const int32_t made = call(rdram, ctx, g_request_track_general, kKirbyJob, slot, slot + 1);
    word(rdram, kOmCurrentObj) = saved_current;
    if (made != static_cast<int32_t>(slot)) {
        fprintf(stdout, "[halberd] co-op: no room for player %d (slot taken)\n", person + 1);
        fflush(stdout);
        return;
    }
    p.gobj = word(rdram, kGObjOf + 4 * slot);
    p.person = person;
    word(rdram, p.gobj + kGObjOnAnimate) = kKirbyOnAnimate;
    copy_globals_out(rdram, p);           // starts as a copy of player 1's, set up by plyInit on its first run
    gulp_clear_mouth(rdram, i);           // but not what is in player 1's mouth (plyInit would make it again)
    set_word(i, kShadow, 0);              // nor player 1's shadow (its own is made in plyInit; none in the last boss's fight)
    p.active = true;
    set_word(i, kKirbyHp, 0x40C00000);    // 6.0f until coop_frame sets what it gets
    set_word(i, kHudHpTarget, 6);
    set_word(i, kKirbyHp + 4, 0);         // no ability
    set_word(i, kHudPower, 0);            // (its HUD copy too: player 1's was copied)
    p.fell = false;
    p.ret = {};
    p.down = {};
    p.hp_seen = -1.0f;  // (its health is set just after)
    p.target_set = false;
    g.final_down = false;
    g.share.frames = 0;
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);  // model caches may have moved
    for (auto& m : g.models) m = {};
    g.body_palettes.fill(0);
    p.beside = -1;
    p.fresh_windows = 30;  // its first frames: update and processes, plyInit among them
    p.stacked = true;
    spot_new(i);  // (put beside the lead once it is set up)
    p.step_frames = 0;
    p.step_best = 0.0f;
    p.step_back = false;
    bool others = false;
    for_partners([&](int o) { others = others || (o != i && alive(rdram, o)); });
    if (!others) {  // the first (or a new room): the camera starts on the lead
        g.cam_shift[0] = g.cam_shift[1] = g.cam_shift[2] = 0.0f;
        g.cam_target[0] = g.cam_target[1] = g.cam_target[2] = 0.0f;
        g.cam_node = -1;
        g.frames = 0;
    }
    p.far_frames = 0;
    p.offscreen_frames = 0;
    if (new_room) {
        fprintf(stdout, "[halberd] co-op: player %d comes along to the new room\n", person + 1);
    } else {
        fprintf(stdout, "[halberd] co-op: player %d joined\n", person + 1);
    }
    fflush(stdout);
}

void restore_hud(uint8_t* rdram, const recomp_context* ctx);

// The puff enemies go in (their usual death effect, kind 0), where Kirby i is.
void puff_out(uint8_t* rdram, recomp_context* ctx, int i) {
    const uint32_t slot = kSlotOf[i];
    if (g_puff == nullptr || !alive(rdram, i)) return;
    call(rdram, ctx, g_puff, 0, word(rdram, kPosX + 4 * slot), word(rdram, kPosY + 4 * slot), word(rdram, kPosZ + 4 * slot));
}

// Whether a ground shadow is one of this room's in use: its model part
// (func_800FF144) is there, points back at it and hangs on the shadows'
// object. Giving back another room's crashed the game (func_80009DF4(NULL)).
bool shadow_ok(uint8_t* rdram, uint32_t shadow) {
    constexpr uint32_t kShadowPart = 0x24, kPartShadow = 0x84, kPartObject = 0x04, kShadowsObject = 0x8012B998;
    if ((shadow >> 24) != 0x80 || !halberd::game_ram(shadow) || (shadow & 3) != 0) return false;
    const uint32_t part = word(rdram, shadow + kShadowPart);
    if ((part >> 24) != 0x80 || !halberd::game_ram(part) || (part & 3) != 0) return false;
    return word(rdram, part + kPartShadow) == shadow && word(rdram, part + kPartObject) == word(rdram, kShadowsObject);
}

void despawn(uint8_t* rdram, recomp_context* ctx, int i, const char* why) {
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    const bool was_alive = alive(rdram, i);
    if (p.ret.active && was_alive && p.ret.sparkle != 0 && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, p.ret.sparkle);
    if (p.ret.active && was_alive) flyback_star_remove(rdram, ctx, p.ret.star);
    p.ret = {};
    if (g.share.sparkle != 0 && was_alive && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, g.share.sparkle);
    smooch_cancel(rdram);
    g.share = {};
    if (g.lead_back == i) g.lead_back = 0;
    g.pose = g.pose_lead_pending = false;
    g.pose_by = 0;
    p.target_set = false;
    if (g.partner_door == i) g.partner_door = 0;
    if (g.partner_boards == i) g.partner_boards = 0;
    if (was_alive && g_despawn != nullptr) {
        call(rdram, ctx, g_despawn, slot);
    }
    // Its ground shadow (D_8012E944, made by Kirby's init; the game only
    // gives it back when the room goes).
    if (was_alive && g_free_shadow != nullptr && shadow_ok(rdram, get_word(i, kShadow))) {
        call(rdram, ctx, g_free_shadow, get_word(i, kShadow));
    }
    if (was_alive) set_word(i, kShadow, 0);
    // What the partner made goes with them (an enemy they were holding
    // would otherwise be pulled to an empty slot).
    for (uint32_t s = 1; s < kSlots && g_despawn != nullptr && was_alive; s++) {
        if (!is_partner_slot(s) && word(rdram, kJobKind + 4 * s) != 0xFFFFFFFF && word(rdram, kParentOf + 4 * s) == slot) {
            call(rdram, ctx, g_despawn, s);
        }
    }
    p.active = false;
    p.down = {};
    p.hp_seen = -1.0f;
    if (p.person >= 0) g.people[p.person].cooldown = 30;
    fprintf(stdout, "[halberd] co-op: player %d left (%s)\n", p.person + 1, why);
    fflush(stdout);
    p.person = -1;
    if (!any_active()) restore_hud(rdram, ctx);
}

// A Kirby's piece of path (D_800E5F90, per slot) indexes the room's track
// nodes (D_80129114: their count, then 0x10-byte records, the Kirby node
// first): func_800F9438 and the path code read the record's node with no
// check. A partner's from elsewhere (another room's, another Kirby's
// stale copy) would be read past them (a NULL node: a crash).
constexpr uint32_t kTrackTable = 0x80129114;
bool in_kseg0(uint32_t a) {
    return (a >> 24) == 0x80 && halberd::game_ram(a);
}
bool node_ok(uint8_t* rdram, uint32_t node) {
    const uint32_t table = word(rdram, kTrackTable);
    if (!in_kseg0(table)) return true;  // no track to go by
    const uint32_t count = word(rdram, table), nodes = word(rdram, table + 4);
    if (!in_kseg0(nodes) || count == 0 || count > 0x10000) return true;
    return node < count && in_kseg0(word(rdram, nodes + 0x10 * node));
}

// Partner i to where player 1 is on the level's path.
void catch_up(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    if (!node_ok(rdram, word(rdram, kRailNode))) return;  // (the lead's start not run yet: on no piece of this room's path)
    for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, 0, slot);
    for (uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
    // and its own idea of where it is on the path (else it moves back)
    set_bytes(rdram, i, kPositionState, kPositionStateSize, kPositionState);
    g.k[i].offscreen_frames = 0;
    g.k[i].far_frames = 0;
    g.k[i].stacked = true;
    g.k[i].step_frames = 0;
    g.k[i].step_best = 0.0f;
    g.k[i].step_back = false;
    let_go_climb(rdram, i);
}

// Before partner i runs (past its first windows, whose start sets its
// own): on no piece of this room's path, it is put on the lead's. Told once
// for each of its objects.
void rail_check(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i], node = word(rdram, kRailNode + 4 * slot);
    if (g.swapped || g.k[i].fresh_windows > 0 || node_ok(rdram, node) || !node_ok(rdram, word(rdram, kRailNode))) return;
    static uint32_t told[kPlayers] = {};
    if (g_trace || told[i] != g.k[i].gobj) {
        fprintf(stdout, "[halberd] co-op: player %d put back on the path (node %d of %u)\n", g.k[i].person + 1, static_cast<int32_t>(node),
                word(rdram, word(rdram, kTrackTable)));
        fflush(stdout);
        told[i] = g.k[i].gobj;
    }
    catch_up(rdram, i);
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

// A Kirby's health: the lead's own, a partner's copy.
float health(uint8_t* rdram, int i) {
    if (i == 0) return word_float(rdram, kKirbyHp);
    float hp;
    const uint32_t bits = get_word(i, kKirbyHp);
    std::memcpy(&hp, &bits, sizeof(hp));
    return hp;
}

void set_partner_health(int i, float hp) {
    set_word(i, kKirbyHp, float_bits(hp));
    set_word(i, kHudHpTarget, static_cast<uint32_t>(static_cast<int32_t>(hp)));
}

// ---------------------------------------------------------------- colours
//
// The players are drawn in the colours Kirby 64 gives its own four Kirbys in
// the minigames: player 1 Kirby's own, player 2 yellow (as Keeby), player 3
// green, player 4 blue; or in those picked for them (kirby_looks.cpp has
// both). The levels' Kirby models have the same body palette, arm and foot
// colours as the minigames' pink one: one whose colours are others is drawn
// from a copy of its model, with Kirby's own replaced by its player's.

uint16_t rgba(float r, float g, float b, uint16_t alpha);

// Kirby's skin colours (pink: a red hue, green at least 0.45 of red, not
// near black or white); the cheeks (redder), eyes and outlines are not.
bool is_skin(float r, float g, float b) {
    const float hi = std::max({r, g, b}), lo = std::min({r, g, b});
    const float light = (hi + lo) * 0.5f;
    return r >= g && r >= b && r > 0.0f && g >= 0.45f * r && hi - lo > 0.05f && light > 0.1f && light < 0.95f;
}

// A colour of Kirby's own and what it is for each player.
struct Colour {
    uint32_t from;           // 0xRRGGBB00, or a palette's 5551 (alpha bit 0)
    uint32_t rgb[kPlayers];
    bool wide;               // 8 bits a channel (an arm's, a foot's)
    bool eyes;               // the eyes': whites, greys and blues other things have too
};
struct GameColours {
    uint32_t generation = 0;        // of kirby_looks.cpp's
    bool coop = false;              // co-op was on
    bool differs[kPlayers] = {};    // from Kirby's own
    std::vector<Colour> colours;
} g_colours;
static_assert(kPlayers == halberd::kKirbyPlayers);

float channel(uint32_t v, bool wide, int i) {
    return wide ? ((v >> (24 - 8 * i)) & 0xFF) / 255.0f : ((v >> (11 - 5 * i)) & 31) / 31.0f;
}

// Whether a player's Kirby is drawn in colours other than Kirby's own.
// Without co-op there is player 1's.
bool recoloured(int person) {
    return (halberd::settings().coop || person == 0) && person >= 0 && person < kPlayers && g_colours.differs[person];
}

void forget_copies(uint8_t* rdram);  // below

// The players' colours (kirby_looks.cpp), and again as they change (or co-op
// is switched): what was drawn from copies in the old ones goes back to its
// own models. Once a game update.
void game_colours(uint8_t* rdram) {
    const uint32_t generation = halberd::kirby_looks_generation();
    const bool coop = halberd::settings().coop;
    // A new room (or Kirby) with player 1 alone: what the copies are of may
    // be other models now. (With partners, their joining sees to it.)
    static uint32_t room[2] = {};
    const uint32_t now[2] = {word(rdram, 0x800BE508), word(rdram, kGObjOf)};
    if (now[0] != room[0] || now[1] != room[1]) {
        room[0] = now[0], room[1] = now[1];
        if (recoloured(0) && !any_active()) forget_copies(rdram);
    }
    if (g_colours.generation == generation && g_colours.coop == coop) return;
    g_colours.generation = generation;
    g_colours.coop = coop;
    g_colours.colours.clear();
    const halberd::KirbyLook& own = halberd::kirby_own_look();
    auto add = [](uint32_t from, bool wide, bool eyes, auto of) {
        Colour c{from, {}, wide, eyes};
        bool changes = false;
        for (int p = 0; p < kPlayers; p++) {
            c.rgb[p] = of(halberd::kirby_look(p));
            changes = changes || c.rgb[p] != from;
        }
        if (changes) g_colours.colours.push_back(c);
    };
    for (size_t i = 0; i < own.body.size(); i++) {
        const bool eyes = i == 4 || i == 7 || i == 10 || i == 12 || i == 13;  // (kirby_face.h)
        add(own.body[i] & 0xFFFEu, false, eyes, [&](const halberd::KirbyLook& l) { return l.body[i] & 0xFFFEu; });
    }
    add(own.arms, true, false, [](const halberd::KirbyLook& l) { return l.arms; });
    add(own.feet, true, false, [](const halberd::KirbyLook& l) { return l.feet; });
    for (int p = 0; p < kPlayers; p++) {
        const halberd::KirbyLook& l = halberd::kirby_look(p);
        g_colours.differs[p] = !(l == own);
        // The HUD's: the arms' skin, a dark one lighter (it is read by it).
        constexpr float kLeast = 0.6f;
        Rgb c = {channel(l.arms, true, 0), channel(l.arms, true, 1), channel(l.arms, true, 2)};
        const float hi = std::max({c.r, c.g, c.b});
        if (hi < kLeast) {
            const float k = kLeast / std::max(hi, 0.01f);
            c = {c.r * k, c.g * k, c.b * k};
        }
        kPlayerColour[p] = c;
    }
    forget_copies(rdram);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op colours: %zu of Kirby's colours changed\n", g_colours.colours.size());
        fflush(stdout);
    }
}

// Another skin colour of Kirby's: as the nearest of his skin colours
// changes, channel by channel in proportion; reddish colours a model
// shares with him (the stone form's rock: green above blue) only partly.
void recolour(float& r, float& g, float& b, int person) {
    const Colour* nearest = nullptr;
    float best = 1e9f;
    for (const Colour& c : g_colours.colours) {
        const float cr = channel(c.from, c.wide, 0), cg = channel(c.from, c.wide, 1), cb = channel(c.from, c.wide, 2);
        if (!is_skin(cr, cg, cb)) continue;
        const float d = (r - cr) * (r - cr) + (g - cg) * (g - cg) + (b - cb) * (b - cb);
        if (d < best) best = d, nearest = &c;
    }
    if (nearest == nullptr) return;
    const float k = b >= g ? 1.0f : 0.35f;
    float* v[3] = {&r, &g, &b};
    for (int i = 0; i < 3; i++) {
        const float from = channel(nearest->from, nearest->wide, i), to = channel(nearest->rgb[person], nearest->wide, i);
        const float x = from > 0.02f ? *v[i] * to / from : *v[i] + to - from;
        *v[i] += (std::clamp(x, 0.0f, 1.0f) - *v[i]) * k;
    }
}
// A palette's; `face`: one of his faces' (is_face).
uint16_t recolour_5551(uint16_t px, int person, bool face) {
    if (!recoloured(person)) return px;
    for (const Colour& c : g_colours.colours) {
        if (!c.wide && (face || !c.eyes) && c.from == (px & 0xFFFEu)) return static_cast<uint16_t>(c.rgb[person] | (px & 1));
    }
    float r = ((px >> 11) & 31) / 31.0f, g = ((px >> 6) & 31) / 31.0f, b = ((px >> 1) & 31) / 31.0f;
    if (!is_skin(r, g, b)) return px;
    recolour(r, g, b, person);
    return rgba(r, g, b, px);
}
// A G_SETPRIMCOLOR / G_SETENVCOLOR's colour word, recoloured if Kirby's.
uint32_t recolour_rgba8(uint32_t w1, int person) {
    if (!recoloured(person)) return w1;
    for (const Colour& c : g_colours.colours) {
        if (c.wide && c.from == (w1 & 0xFFFFFF00u)) return c.rgb[person] | (w1 & 0xFF);
    }
    float r = (w1 >> 24) / 255.0f, gg = ((w1 >> 16) & 0xFF) / 255.0f, b = ((w1 >> 8) & 0xFF) / 255.0f;
    if (!is_skin(r, gg, b)) return w1;
    recolour(r, gg, b, person);
    auto c = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (c(r) << 24) | (c(gg) << 16) | (c(b) << 8) | (w1 & 0xFF);
}

// A player's copy of a palette of up to 32 colours (a texture's TLUT: the
// body's 16; the needle form's spikes load 32, their first 16 Kirby's
// pink), if it holds skin colours; 0 if it does not. A copy of 32 takes two
// slots (the second marked 1). Copies are kept by source, colours and
// player: one whose source now holds other colours (a cutscene's next
// model loaded where the last was) is made again in its place. Slots are
// never taken from a copy in use: with none free, the palette is left as
// it is (keeby_copy makes room first).
uint32_t palette_sum(uint8_t* rdram, uint32_t src, uint32_t colours) {
    uint32_t sum = colours;
    for (uint32_t i = 0; i < colours; i++) sum = sum * 31 + half(rdram, 0x80000000u | (src + 2 * i));
    return sum;
}

// Whether a palette is one of Kirby's faces': most of his own body's colours.
bool is_face(uint8_t* rdram, uint32_t src, uint32_t colours) {
    int same = 0;
    for (const uint16_t own : halberd::kirby_own_look().body) {
        for (uint32_t i = 0; i < std::min(colours, 16u); i++) {
            if (((half(rdram, 0x80000000u | (src + 2 * i)) ^ own) & 0xFFFE) != 0) continue;
            same++;
            break;
        }
    }
    return same >= 10;
}

uint32_t keeby_palette(uint8_t* rdram, uint32_t src, int person, uint32_t colours) {
    src &= 0x00FFFFFF;
    const uint32_t slots = colours > 16 ? 2 : 1;
    if (colours > 32 || src + 2 * colours > 0x00800000 || (src & 1) != 0) return 0;
    const uint32_t key = slots > 1 ? src | 0x80000000u : src;
    const uint32_t sum = palette_sum(rdram, src, colours);
    uint32_t slot = kKeebyPaletteSlots;
    for (uint32_t i = 0; i < kKeebyPaletteSlots; i++) {
        if (g.palette_src[i] == key && g.palette_person[i] == person) {
            if (g.palette_sum[i] == sum) return kKeebyPalettes + 32 * i;
            slot = i;  // other colours there now
            break;
        }
    }
    const bool face = is_face(rdram, src, colours);
    int skin = 0;
    for (uint32_t i = 0; i < colours; i++) {
        const uint16_t px = half(rdram, 0x80000000u | (src + 2 * i));
        if (recolour_5551(px, person, face) != px) skin++;
    }
    if (skin < 3) return 0;
    if (slot == kKeebyPaletteSlots) {
        slot = 0;
        while (slot + slots <= kKeebyPaletteSlots && (g.palette_src[slot] != 0 || (slots > 1 && g.palette_src[slot + 1] != 0))) slot++;
        if (slot + slots > kKeebyPaletteSlots) return 0;
    }
    g.palette_src[slot] = key;
    g.palette_person[slot] = person;
    g.palette_sum[slot] = sum;
    if (slots > 1) g.palette_src[slot + 1] = 1, g.palette_person[slot + 1] = person;
    const uint32_t dst = kKeebyPalettes + 32 * slot;
    for (uint32_t i = 0; i < colours; i++) half(rdram, dst + 2 * i) = recolour_5551(half(rdram, 0x80000000u | (src + 2 * i)), person, face);
    return dst;
}

// A player's copy of a 4-bit picture, if it is one of Kirby's faces and its
// player's eyes are whole; 0 if not. Kept by source and what it holds.
uint32_t keeby_face(uint8_t* rdram, uint32_t src, int person) {
    struct Face {
        uint32_t src = 0, sum = 0, tick = 0;
    };
    static std::array<Face, kFaceSlots> faces;
    static std::array<Face, 32> others;  // seen, and no such face
    static uint32_t tick = 0;
    if (!recoloured(person) || !halberd::kirby_look(person).whole_eyes) return 0;
    src &= 0x00FFFFFF;
    if (src == 0 || (src & 3) != 0 || src + kFaceBytes > 0x00800000) return 0;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < kFaceBytes; i += 4) sum = sum * 31 + word(rdram, 0x80000000u | (src + i));
    tick++;
    for (Face& f : others) {
        if (f.src == src && f.sum == sum) return f.tick = tick, 0;
    }
    auto oldest = [](auto& list) { return std::min_element(list.begin(), list.end(), [](const Face& a, const Face& b) { return a.tick < b.tick; }); };
    auto at = std::find_if(faces.begin(), faces.end(), [&](const Face& f) { return f.src == src && f.sum == sum; });
    if (at == faces.end()) {
        uint8_t bytes[kFaceBytes];
        for (uint32_t i = 0; i < kFaceBytes; i++) bytes[i] = byte_at(rdram, 0x80000000u | (src + i));
        if (kirby_whole_eyes(bytes, 32) == 0 && kirby_whole_eyes(bytes, 64) == 0) {  // (levels, cutscenes)
            *oldest(others) = {src, sum, tick};
            return 0;
        }
        at = oldest(faces);
        *at = {src, sum, tick};
        const uint32_t dst = kFaces + kFaceBytes * static_cast<uint32_t>(at - faces.begin());
        for (uint32_t i = 0; i < kFaceBytes; i++) byte_at(rdram, dst + i) = bytes[i];
    }
    at->tick = tick;
    return kFaces + kFaceBytes * static_cast<uint32_t>(at - faces.begin());
}

// Palette slots free; with fewer than kPaletteRoom, every palette and model
// copy is forgotten (made again as they are next drawn), as a cutscene's
// start does: before a model is copied, so its palettes never take the
// slots of copies in use.
constexpr uint32_t kPaletteRoom = 16;
void palette_room() {
    uint32_t unused = 0;
    for (uint32_t p : g.palette_src) unused += p == 0 ? 1 : 0;
    if (unused >= kPaletteRoom) return;
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
    for (auto& m : g.models) m = {};
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: palette copies full, all made again\n");
        fflush(stdout);
    }
}

// How many colours the TLUT a G_SETTIMG at `at` sets loads (its
// G_LOADTLUT, a few commands on, counts them; 16 if none): only up to 32
// are copied. The stone form's rock (like the ice form) loads 64, the
// forms' own colours, and keeps its own grey (a 16-colour copy drew it black).
uint32_t tlut_colours(uint8_t* rdram, uint32_t at) {
    for (uint32_t k = 1; k <= 6; k++) {
        const uint32_t w0 = word(rdram, at + 8 * k), w1 = word(rdram, at + 8 * k + 4);
        if ((w0 >> 24) == 0xF0) return ((w1 >> 14) & 0x3FF) + 1;  // G_LOADTLUT: colours - 1
        if ((w0 >> 24) == 0xDF || (w0 >> 24) == 0xFD) break;
    }
    return 16;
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

bool is_copy(uint32_t a) {
    return a >= kKeebyModels && a < kKeebyModels + kKeebyModelBytes * kKeebyModelCopies;
}

bool is_body_palette(uint32_t pal) {
    for (uint32_t b : g.body_palettes) {
        if (b != 0 && b == (pal & 0x00FFFFFF)) return true;
    }
    return false;
}

// Ribbon's reds (her bow and dress) in a copy of the model of her carrying
// Kirby (the last boss's fight), in the colour of the player she carries, a
// little stronger than the Kirby beside it; player 1's stay red. They are
// the colours of vertices drawn without lights (of a lit one those bytes
// are its normal). The model is told by the colour of her hair.
void colour_ribbon(uint8_t* rdram, uint32_t model, int person) {
    constexpr uint32_t kHair = 0xFF847DFF, kLighting = 0x00020000;
    const Rgb& k = kPlayerColour[person];
    const float hi = std::max({k.r, k.g, k.b}), lo = std::min({k.r, k.g, k.b});
    if (hi - lo < 0.01f) return;
    std::vector<uint32_t> reds;
    bool hair = false;
    uint32_t mode = kLighting;
    for (uint32_t o = 0; o + 8 <= kKeebyModelBytes; o += 8) {
        const uint32_t w0 = word(rdram, model + o), w1 = word(rdram, model + o + 4);
        if ((w0 >> 24) == 0xD9) {  // G_GEOMETRYMODE
            mode = (mode & w0) | w1;
        } else if ((w0 >> 24) == 0x01 && (w1 >> 24) == 0x04 && (mode & kLighting) == 0) {  // G_VTX, from the model
            const uint32_t count = (w0 >> 12) & 0xFF, at = w1 & 0x00FFFFFF;
            for (uint32_t v = 0; v < count && at + 16 * v + 16 <= kKeebyModelBytes; v++) {
                const uint32_t a = model + at + 16 * v + 12, c = word(rdram, a);
                hair = hair || c == kHair;
                if ((c >> 24) >= 0xC0 && ((c >> 16) & 0xFF) <= 0x30 && ((c >> 8) & 0xFF) <= 0x30) reds.push_back(a);
            }
        }
    }
    if (!hair) return;
    std::sort(reds.begin(), reds.end());
    reds.erase(std::unique(reds.begin(), reds.end()), reds.end());
    for (uint32_t a : reds) {
        const uint32_t c = word(rdram, a);
        const float bright = (c >> 24) / 255.0f, least = 0.10f + ((c >> 16) & 0xFF) / 255.0f;  // (0xFF2828: a paler red)
        auto part = [&](float v) {
            return static_cast<uint32_t>(std::lround(std::min(1.0f, least + (v - lo) / (hi - lo) * (1.0f - least)) * bright * 255.0f));
        };
        word(rdram, a) = (part(k.r) << 24) | (part(k.g) << 16) | (part(k.b) << 8) | (c & 0xFF);
    }
}

// A player's copy of a model (whatever is drawn through segment 4): body
// palette loads (G_SETTIMG of a 16-colour TLUT holding skin colours)
// pointed at recoloured palettes, skin coloured primitive and environment
// colours (the arms; the goal room's Kirby, greyscale textures tinted by
// them) recoloured. Copies are kept by source and player, and reused.
uint32_t keeby_copy(uint8_t* rdram, uint32_t src, bool own, int person) {
    const uint32_t sum = model_sum(rdram, src);
    for (uint32_t i = 0; i < kKeebyModelCopies; i++) {
        Coop::ModelCopy& m = g.models[i];
        if (m.src == src && m.sum == sum && m.person == person) {
            m.used = ++g.model_tick;
            return kKeebyModels + kKeebyModelBytes * i;
        }
    }
    // Not a Kirby's own model: only if it shares a Kirby's body palette
    // (an attack drawn as Kirby), never an enemy's.
    bool body = own;
    for (uint32_t o = 0; !own && o + 8 <= kKeebyModelBytes; o += 8) {
        if (word(rdram, src + o) == 0xFD100000 && is_body_palette(word(rdram, src + o + 4))) body = true;
    }
    if (!body) return 0;
    palette_room();
    uint32_t slot = 0;
    for (uint32_t i = 1; i < kKeebyModelCopies; i++) {
        if (g.models[i].used < g.models[slot].used) slot = i;
    }
    const uint32_t dst = kKeebyModels + kKeebyModelBytes * slot;
    std::memcpy(rdram + (dst & 0x00FFFFFF), rdram + (src & 0x00FFFFFF), kKeebyModelBytes);
    for (uint32_t o = 0; o + 8 <= kKeebyModelBytes; o += 8) {
        const uint32_t w0 = word(rdram, dst + o), w1 = word(rdram, dst + o + 4);
        if (w0 == 0xFD100000) {  // G_SETTIMG RGBA 16-bit, width 1: a TLUT load
            const uint32_t pal = keeby_palette(rdram, w1, person, tlut_colours(rdram, dst + o));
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
        } else if (w0 == 0xFD500000) {  // G_SETTIMG CI 16-bit: a 4-bit picture's load
            if (const uint32_t face = keeby_face(rdram, w1, person); face != 0) word(rdram, dst + o + 4) = (w1 & 0xFF000000) == 0x80000000 ? face : (face & 0x00FFFFFF);
        } else if ((w0 >> 24) == 0xDE && (w1 >> 24) == 0x80 && in_model(w1, src)) {
            // G_DL to an absolute address in the model (the goal room's
            // model is linked so): into the copy instead.
            word(rdram, dst + o + 4) = dst + ((w1 - src) & 0x00FFFFFF);
        } else if (w0 == 0xFA000000 || w0 == 0xFB000000) {  // G_SETPRIMCOLOR, G_SETENVCOLOR (the goal room's model)
            word(rdram, dst + o + 4) = recolour_rgba8(w1, person);
        }
    }
    if (own && halberd::settings().coop) colour_ribbon(rdram, dst, person);  // (whose she carries)
    g.models[slot] = {src, sum, ++g.model_tick, true, person};
    // Slots drawn from what this copy held go back to their own models.
    for (uint32_t i = 0; i < kSlots; i++) {
        if (word(rdram, kModelOf + 4 * i) == dst && g.slot_model[i] != src) {
            word(rdram, kModelOf + 4 * i) = g.slot_model[i];
            g.slot_model[i] = 0;
        }
    }
    return dst;
}

// The model a slot is drawn with, in a player's colours: a Kirby itself
// (`own`) or something it made. Checked after their runs and before
// drawing, since an ability changes the model.
void keeby_slot(uint8_t* rdram, uint32_t slot, bool own, int person) {
    const uint32_t cur = word(rdram, kModelOf + 4 * slot);
    if (cur == 0) return;
    if (is_copy(cur)) {
        const Coop::ModelCopy& m = g.models[(cur - kKeebyModels) / kKeebyModelBytes];
        if ((m.person == person && recoloured(person)) || g.slot_model[slot] == 0) return;
        word(rdram, kModelOf + 4 * slot) = g.slot_model[slot];  // another player's copy: from its source again
    }
    if (!recoloured(person)) return;
    const uint32_t src = word(rdram, kModelOf + 4 * slot);
    if (!halberd::game_ram(src) || (src & 7) != 0) return;
    const uint32_t copy = keeby_copy(rdram, src, own, person);
    if (copy == 0) return;
    g.slot_model[slot] = src;
    word(rdram, kModelOf + 4 * slot) = copy;
}

// Every palette and model copy forgotten, the slots drawn from them back
// to their own models (recoloured again as they are next drawn).
void forget_copies(uint8_t* rdram) {
    for (uint32_t i = 0; i < kSlots; i++) {
        uint32_t& model = word(rdram, kModelOf + 4 * i);
        if (is_copy(model) && g.slot_model[i] != 0) model = g.slot_model[i];
        g.slot_model[i] = 0;
    }
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
    for (auto& m : g.models) m = {};
}

// What a recoloured draw just put in the display list (and the lists it
// points at with absolute addresses or segment 0xE, a level down): the
// goal room's Kirby has its textures set per frame (its materials) with
// palettes from the original model, so skin palettes and colours there are
// recoloured.
void keeby_emitted(uint8_t* rdram, uint32_t from, uint32_t to, int depth, int person) {
    if (from == 0 || to <= from || to - from > 0x4000 || depth > 1) return;
    for (uint32_t a = from; a + 8 <= to; a += 8) {
        const uint32_t w0 = word(rdram, a), w1 = word(rdram, a + 4);
        const uint32_t op = w0 >> 24;
        if (w0 == 0xFD100000) {
            const uint32_t pal = keeby_palette(rdram, w1, person, tlut_colours(rdram, a));
            if (pal != 0) word(rdram, a + 4) = (w1 & 0xFF000000) == 0x80000000 ? pal : (pal & 0x00FFFFFF);
        } else if (w0 == 0xFA000000 || w0 == 0xFB000000) {
            word(rdram, a + 4) = recolour_rgba8(w1, person);
        } else if (w0 == 0xFD500000) {
            if (const uint32_t face = keeby_face(rdram, w1, person); face != 0) word(rdram, a + 4) = (w1 & 0xFF000000) == 0x80000000 ? face : (face & 0x00FFFFFF);
        } else if ((op == 0xDE || w0 == 0xDB060038) && (w1 >> 24) == 0x80 && !is_copy(w1)) {
            // a list built for this draw (G_DL, or segment 0xE's): up to its end
            uint32_t end = w1;
            while (end - w1 < 0x800 && (word(rdram, end) >> 24) != 0xDF) end += 8;
            keeby_emitted(rdram, w1, end, depth + 1, person);
        }
        if (op == 0xDF && depth > 0) break;
    }
}

// The slot (and player) drawn recoloured when `gobj` is drawn: a Kirby of
// player 2-4, the lead's or a partner's; slot 0xFFFFFFFF for anything else.
uint32_t person_slot(uint8_t* rdram, uint32_t gobj, int& person) {
    person = 0;
    if (gobj == 0 || g.swapped) return 0xFFFFFFFF;
    if (recoloured(lead_person()) && gobj == word(rdram, kGObjOf)) {
        person = lead_person();
        return 0;
    }
    const int i = partner_of_gobj(gobj);
    if (i != 0 && recoloured(g.k[i].person)) {
        person = g.k[i].person;
        return kSlotOf[i];
    }
    return 0xFFFFFFFF;
}

// ---------------------------------------------------------------- HUD
//
// While partners play, the HUD is split. With two players the health row
// holds both players' pips, each half height (every other line of the
// game's own pip pictures), the first player on top in their colour and
// the other under it; the ability box is split the same way, the first
// player's power in its top half and the other's in the bottom half, at
// half size. With three or four the health row and the ability box are
// split in quadrants, player 1 top left, 2 bottom left, 3 top right, 4
// bottom right: six pips at half size each way, and the ability box's
// combiner (the two panels and the links between them) at half size, the
// player's power in it, tinted in their colour. The point-star / boss row
// and the lives stay the game's. Drawn every frame over what the game
// draws, in the HUD theme's own pictures (see HudLook); draw_hp_segment and
// func_800BDAA8 draw nothing of their own then.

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

// What the HUD theme's pictures (saveHUDTheme, chosen per save file in the
// file select) say, measured when the box is kept (keep_hud). The game draws
// its pips, icons and stars at the same places in every theme
// (draw_hp_segment, func_800BD460, draw_star_segments); what lies around
// them is the theme's own HUD picture (D_800D52FC[theme]).
//   - The health bar behind a pip, without the slot (bar): where the empty
//     and filled pip pictures agree in one of the bar's colours; elsewhere
//     the same line's, matched to a line that agrees there too (theme 2's
//     bar is in checks), or the HUD's colour beside the pips (x 89) on a
//     line with none.
//   - A solid slot (theme 0's dark oval: each of its lines crosses the pip's
//     middle) is drawn as the slot shades the bar at the line it lands on, so
//     its bands line up with the bar's; any other (an X, a ring, a frame) is
//     drawn smaller as it is.
//   - The ability panels: the theme's combiner (kCombiner) and the pixels in
//     it that are its panels and links (inside: not reached from its edge
//     through the frame's colour on each line), with blank icons in them.
//     Light panels (white, cream) are tinted as panel_tint does; dark ones
//     (theme 4's LCD frames) have their lines recoloured instead.
// The bar's own colour by HUD line beside the pips (lines 4-29), as the
// picture has it (x 89, between the lives and the pips): the bar on a line
// the pips' pictures cover whole.
constexpr uint32_t kBandX = 89;

struct Rect {
    uint32_t x, y, w, h;
};
// Each theme's combiner as its HUD picture draws it around the icons' places
// (the two 24x32 panels at kPanelX, line 7): the panels with the links
// between them. The game never addresses it (only the icons inside), so it
// is measured from the five pictures, as crystal_tracker's lives boxes are.
constexpr Rect kCombiner[5] = {
    {226, 4, 64, 38}, {225, 5, 68, 36}, {225, 5, 66, 36}, {222, 2, 73, 41}, {224, 4, 68, 38}};
constexpr uint32_t kPanelY = 7, kPanelW = 24, kPanelH = 32;

struct HudLook {
    uint16_t bar[26][20] = {};
    bool solid = false;
    float pip_brightest = 0.0f;  // of the filled pip where it is not the bar (its tint is scaled to it)
    Rect comb = kCombiner[0];
    uint16_t box[kBoxH][kBoxW] = {};  // the kept box with blank panels
    bool inside[kBoxH][kBoxW] = {};
    bool light = true;
    uint16_t inner = 0;  // the blank panel's colour
    float box_brightest = 0.0f;
};
HudLook g_look;

uint32_t hud_theme(uint8_t* rdram) {
    const uint32_t theme = word(rdram, kHudTheme);
    return theme < 5 ? theme : 0;
}

uint16_t& hud_px(uint8_t* rdram, uint32_t x, uint32_t y) {
    return half(rdram, kHudImage + y * kHudRowBytes + x * 2);
}
uint16_t pic_px(uint8_t* rdram, uint32_t pic, uint32_t w, uint32_t r, uint32_t c) {
    return half(rdram, pic + (r * w + c) * 2);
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
// A pixel recoloured in a player's colour by its brightness.
uint16_t lit_tint(uint16_t px, int player, float brightest) {
    const Rgb& t = kPlayerColour[player];
    const float l = std::min(1.0f, luminance(px) / brightest * 1.05f);
    return rgba(t.r * l, t.g * l, t.b * l, px);
}
uint16_t box_tint(uint16_t px, int player) {
    if (g_look.light) return panel_tint(px, player);
    return px == g_look.inner || g_look.box_brightest <= 0.0f ? px : lit_tint(px, player, g_look.box_brightest);
}
bool in_panels(uint32_t x, uint32_t y) {
    return x >= kBoxX && x < kBoxX + kBoxW && y >= kBoxY && y < kBoxY + kBoxH && g_look.inside[y - kBoxY][x - kBoxX];
}

void measure_pips(uint8_t* rdram, const recomp_context* ctx, uint32_t theme) {
    HudLook& k = g_look;
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    auto e = [&](uint32_t r, uint32_t c) { return pic_px(rdram, empty, 20, r, c); };
    // The bar's colours: the HUD picture's beside the pips (a colour of the
    // two pictures alone, where theme 1's X and ring cross, is not the bar).
    std::vector<uint16_t> beside;
    for (uint32_t y = 4; y < 30; y++) {
        for (uint32_t x = 80; x < 220; x = x == 89 ? 210 : x + 1) {
            const uint16_t px = hud_px(rdram, x, y);
            if (std::find(beside.begin(), beside.end(), px) == beside.end()) beside.push_back(px);
        }
    }
    bool bar_known[26][20];
    for (uint32_t r = 0; r < 26; r++) {
        for (uint32_t c = 0; c < 20; c++) {
            bar_known[r][c] = e(r, c) == pic_px(rdram, full, 20, r, c) && std::find(beside.begin(), beside.end(), e(r, c)) != beside.end();
        }
    }
    auto known = [&](int r, int c) { return bar_known[r][c]; };
    for (int r = 0; r < 26; r++) {
        for (int c = 0; c < 20; c++) {
            if (known(r, c)) {
                k.bar[r][c] = e(r, c);
                continue;
            }
            int beside = -1;
            for (int d = 1; d < 20 && beside < 0; d++) {
                if (c - d >= 0 && known(r, c - d)) beside = c - d;
                else if (c + d < 20 && known(r, c + d)) beside = c + d;
            }
            if (beside < 0) {
                k.bar[r][c] = g.hud_band[r];
                continue;
            }
            k.bar[r][c] = e(r, beside);
            for (int d = 1; d < 26; d++) {
                const int rr = r - d >= 0 && known(r - d, c) && known(r - d, beside) && e(r - d, beside) == e(r, beside) ? r - d
                               : r + d < 26 && known(r + d, c) && known(r + d, beside) && e(r + d, beside) == e(r, beside) ? r + d
                                                                                                                         : -1;
                if (rr >= 0) {
                    k.bar[r][c] = e(rr, c);
                    break;
                }
            }
        }
    }
    k.solid = true;
    k.pip_brightest = 0.0f;
    for (uint32_t r = 0; r < 26; r++) {
        bool slot = false;
        for (uint32_t c = 0; c < 20; c++) {
            slot = slot || e(r, c) != k.bar[r][c];
            const uint16_t f = pic_px(rdram, full, 20, r, c);
            if (f != k.bar[r][c]) k.pip_brightest = std::max(k.pip_brightest, luminance(f));
        }
        if (slot && e(r, 10) == k.bar[r][10]) k.solid = false;
    }
}

void measure_box(uint8_t* rdram, const recomp_context* ctx, uint32_t theme) {
    HudLook& k = g_look;
    const uint32_t blank = hud_picture(rdram, ctx, kHudIconIds, theme * 10);
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) {
            const uint32_t hx = kBoxX + x, hy = kBoxY + y;
            uint16_t px = g.hud_box[y * kBoxW + x];
            for (uint32_t panel = 0; panel < 2; panel++) {
                if (hx >= kPanelX[panel] && hx < kPanelX[panel] + kPanelW && hy >= kPanelY && hy < kPanelY + kPanelH) {
                    px = pic_px(rdram, blank, kPanelW, hy - kPanelY, hx - kPanelX[panel]);
                }
            }
            k.box[y][x] = px;
            k.inside[y][x] = false;
        }
    }
    // The combiner's panels: what its frame's colour (the line's, left of it)
    // does not reach from its edge.
    const Rect c = k.comb = kCombiner[theme];
    std::vector<uint8_t> reached(c.w * c.h, 0);
    std::vector<std::pair<uint32_t, uint32_t>> todo;
    for (uint32_t x = 0; x < c.w; x++) todo.insert(todo.end(), {{x, 0}, {x, c.h - 1}});
    for (uint32_t y = 0; y < c.h; y++) todo.insert(todo.end(), {{0, y}, {c.w - 1, y}});
    while (!todo.empty()) {
        const auto [x, y] = todo.back();
        todo.pop_back();
        if (x >= c.w || y >= c.h || reached[y * c.w + x]) continue;
        const uint32_t by = c.y + y - kBoxY;
        if (k.box[by][c.x + x - kBoxX] != k.box[by][c.x - 1 - kBoxX]) continue;
        reached[y * c.w + x] = 1;
        todo.insert(todo.end(), {{x + 1, y}, {x - 1, y}, {x, y + 1}, {x, y - 1}});
    }
    std::vector<std::pair<uint16_t, int>> count;
    for (uint32_t i = 0; i < kPanelW * kPanelH; i++) {
        const uint16_t px = half(rdram, blank + 2 * i);
        auto it = std::find_if(count.begin(), count.end(), [&](const auto& n) { return n.first == px; });
        if (it == count.end()) count.push_back({px, 1});
        else it->second++;
    }
    k.inner = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    k.light = panel_tint(k.inner, 0) != k.inner;
    k.box_brightest = 0.0f;
    for (uint32_t y = 0; y < c.h; y++) {
        for (uint32_t x = 0; x < c.w; x++) {
            if (reached[y * c.w + x]) continue;
            k.inside[c.y + y - kBoxY][c.x + x - kBoxX] = true;
            k.box_brightest = std::max(k.box_brightest, luminance(k.box[c.y + y - kBoxY][c.x + x - kBoxX]));
        }
    }
}

// The ability box as the picture had it (kept while split), the bar's
// colour beside the pips, and what the theme's pictures say.
void keep_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (!g.hud_box.empty()) return;
    g.hud_box.resize(kBoxW * kBoxH);
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) g.hud_box[y * kBoxW + x] = hud_px(rdram, kBoxX + x, kBoxY + y);
    }
    for (uint32_t y = 0; y < 26; y++) g.hud_band[y] = hud_px(rdram, kBandX, 4 + y);
    const uint32_t theme = hud_theme(rdram);
    measure_pips(rdram, ctx, theme);
    measure_box(rdram, ctx, theme);
}

// A pixel of a smaller pip: (sr, sc) of the pip's pictures, landing on line
// `line` of the bar at its column `col`. Behind it the bar's own pattern
// where it is; a filled pip is recoloured where it is not the bar (the
// theme's frame and background stay), by brightness; an empty slot as the
// theme draws it (see HudLook).
uint16_t pip_px(uint8_t* rdram, uint32_t empty, uint32_t full, int player, bool filled, uint32_t line, uint32_t col,
                uint32_t sr, uint32_t sc) {
    const HudLook& k = g_look;
    if (filled) {
        const uint16_t f = pic_px(rdram, full, 20, sr, sc);
        return k.pip_brightest > 0.0f && f != k.bar[sr][sc] ? lit_tint(f, player, k.pip_brightest) : k.bar[line][col];
    }
    const uint16_t e = pic_px(rdram, empty, 20, sr, sc);
    if (e == k.bar[sr][sc]) return k.bar[line][col];
    return k.solid ? pic_px(rdram, empty, 20, line, 10) : e;
}

// Pip i of a player, half height, at HUD line `top`.
void draw_half_pip(uint8_t* rdram, const recomp_context* ctx, int player, int i, bool filled, uint32_t top) {
    keep_hud(rdram, ctx);
    const uint32_t theme = hud_theme(rdram);
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    const uint32_t x0 = 90 + 20 * static_cast<uint32_t>(i);
    for (uint32_t r = 0; r < 13; r++) {
        const uint32_t line = std::min<uint32_t>(25, top - 4 + r);
        for (uint32_t c = 0; c < 20; c++) hud_px(rdram, x0 + c, top + r) = pip_px(rdram, empty, full, player, filled, line, c, 2 * r, c);
    }
}

// A player's quadrant of the health row (three or four players): six pips
// at half size each way, 10 x 13, from `x0`, `top`, on the bar as it is
// there (its pattern repeats with the pips, every 20). `shown`: -1 nobody
// plays it (the bar only).
void draw_quarter_pips(uint8_t* rdram, const recomp_context* ctx, int player, int shown, uint32_t x0, uint32_t top) {
    keep_hud(rdram, ctx);
    const uint32_t theme = hud_theme(rdram);
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    for (uint32_t r = 0; r < 13; r++) {
        const uint32_t line = top + r - 4;
        for (uint32_t c = 0; c < 60; c++) {
            const uint32_t col = (x0 - 90 + c) % 20;
            const int pip = static_cast<int>(c / 10);
            hud_px(rdram, x0 + c, top + r) = shown < 0 ? g_look.bar[line][col]
                                                       : pip_px(rdram, empty, full, player < 0 ? 0 : player, pip < shown, line, col,
                                                                2 * r, 2 * (c % 10));
        }
    }
}

// The ability box (two 24x32 panels at x 228 and 264) split into rows as
// the health is: the first player's power on the top half, the other's on
// the bottom half, each laid out as the game lays one player's out (first
// icon in the left panel, a combo's second in the right), at half size.
// The panels (with their frame and links) are tinted with each half's
// player colour.
void draw_ability_rows(uint8_t* rdram, const recomp_context* ctx, const uint32_t power[2], const int player[2]) {
    const uint32_t theme = hud_theme(rdram);
    keep_hud(rdram, ctx);
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) {
            const uint16_t px = g_look.box[y][x];
            hud_px(rdram, kBoxX + x, kBoxY + y) = g_look.inside[y][x] ? box_tint(px, player[kBoxY + y < kBoxMiddle ? 0 : 1]) : px;
        }
    }
    for (int row = 0; row < 2; row++) {
        uint32_t p = power[row] > 37 ? 0 : power[row];
        const uint32_t icons[2] = {byte_at(rdram, kPowerIcons + p * 2), byte_at(rdram, kPowerIcons + p * 2 + 1)};
        for (uint32_t panel = 0; panel < 2; panel++) {
            if (icons[panel] == 0 || icons[panel] > 9) continue;
            const uint32_t src = hud_picture(rdram, ctx, kHudIconIds, theme * 10 + icons[panel]);
            const uint32_t dst = kHudImage + ((kPanelY + 16 * static_cast<uint32_t>(row)) * 320 + kPanelX[panel] + 6) * 2;
            for (uint32_t r = 0; r < 16; r++) {
                for (uint32_t c = 0; c < 12; c++) {
                    half(rdram, dst + r * kHudRowBytes + c * 2) =
                        panel_tint(half(rdram, src + (2 * r * 24 + 2 * c) * 2), player[row]);
                }
            }
        }
    }
}

// The combiner in the ability box (kCombiner: the two panels with the links
// between them) on the box's frame, whose colour is the same along a line
// (left of the combiner). In quadrants each player's is drawn at half size,
// the four of them around the combiner's middle with two lines between, the
// frame left as it is around them; the panels' pictures (24 x 32 at kPanelX,
// line 7) at 12 x 16.
void draw_ability_quadrants(uint8_t* rdram, const recomp_context* ctx, const bool present[kPlayers],
                            const uint32_t power[kPlayers]) {
    const uint32_t theme = hud_theme(rdram);
    keep_hud(rdram, ctx);
    const Rect c = g_look.comb;
    const uint32_t w = c.w / 2, h = c.h / 2;
    const uint32_t qx[2] = {c.x + c.w / 2 - w - 1, c.x + c.w / 2 + 1}, qy[2] = {c.y + c.h / 2 - h - 1, c.y + c.h / 2 + 1};
    // The box: its frame alone, line by line.
    for (uint32_t y = 0; y < kBoxH; y++) {
        const uint16_t frame = g_look.box[y][c.x - 1 - kBoxX];
        for (uint32_t x = 0; x < kBoxW; x++) {
            const uint32_t hx = kBoxX + x, hy = kBoxY + y;
            const bool in_comb = hx >= c.x && hx < c.x + c.w && hy >= c.y && hy < c.y + c.h;
            hud_px(rdram, hx, hy) = in_comb ? frame : g_look.box[y][x];
        }
    }
    for (int player = 0; player < kPlayers; player++) {
        if (!present[player]) continue;
        const uint32_t ox = qx[player / 2], oy = qy[player % 2];
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t sx = c.x + 2 * x, sy = c.y + 2 * y;
                if (in_panels(sx, sy)) hud_px(rdram, ox + x, oy + y) = box_tint(g_look.box[sy - kBoxY][sx - kBoxX], player);
            }
        }
        const uint32_t p = power[player] > 37 ? 0 : power[player];
        const uint32_t icons[2] = {byte_at(rdram, kPowerIcons + p * 2), byte_at(rdram, kPowerIcons + p * 2 + 1)};
        for (uint32_t panel = 0; panel < 2; panel++) {
            if (icons[panel] == 0 || icons[panel] > 9) continue;
            const uint32_t src = hud_picture(rdram, ctx, kHudIconIds, theme * 10 + icons[panel]);
            const uint32_t px0 = ox + (kPanelX[panel] - c.x) / 2, py0 = oy + (kPanelY - c.y + 1) / 2;
            for (uint32_t r = 0; r < 16; r++) {
                for (uint32_t col = 0; col < 12; col++) {
                    hud_px(rdram, px0 + col, py0 + r) = panel_tint(half(rdram, src + (2 * r * 24 + 2 * col) * 2), player);
                }
            }
        }
    }
}

// Who is in the game, with what health and power, by player.
struct HudPlayers {
    bool present[kPlayers] = {};
    int hp[kPlayers] = {};
    uint32_t power[kPlayers] = {};
    int count = 0;
};

HudPlayers hud_players(uint8_t* rdram) {
    HudPlayers h;
    const int lead = lead_person();
    h.present[lead] = true;
    h.hp[lead] = static_cast<int>(std::clamp<int32_t>(static_cast<int32_t>(word(rdram, kHudHpShown)), 0, 6));
    h.power[lead] = word(rdram, kHudPower);
    for_partners([&](int i) {
        const Kirby& p = g.k[i];
        if (!p.active || p.person < 0) return;
        h.present[p.person] = true;
        h.hp[p.person] = g.share.pips[p.person] >= 0 ? g.share.pips[p.person] : static_cast<int>(std::lround(std::clamp(health(rdram, i), 0.0f, 6.0f)));
        h.power[p.person] = get_word(i, kHudPower);
    });
    for (bool b : h.present) h.count += b ? 1 : 0;
    return h;
}

void draw_split_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (g_hud_picture == nullptr) return;
    const HudPlayers h = hud_players(rdram);
    if (h.count < 2) {
        if (g.hud_split != 0) restore_hud(rdram, ctx);
        return;
    }
    if (h.count == 2) {
        // Rows by player, the first above, wherever they are (the lead's
        // health and power are the game's own).
        g.hud_split = 2;
        int rows[2] = {-1, -1};
        for (int p = 0; p < kPlayers; p++) {
            if (h.present[p]) rows[rows[0] < 0 ? 0 : 1] = p;
        }
        for (int i = 0; i < 6; i++) {
            draw_half_pip(rdram, ctx, rows[0], i, i < h.hp[rows[0]], 4);
            draw_half_pip(rdram, ctx, rows[1], i, i < h.hp[rows[1]], 17);
        }
        const uint32_t power[2] = {h.power[rows[0]], h.power[rows[1]]};
        draw_ability_rows(rdram, ctx, power, rows);
    } else {
        g.hud_split = 4;
        keep_hud(rdram, ctx);
        for (int p = 0; p < kPlayers; p++) {
            draw_quarter_pips(rdram, ctx, p, h.present[p] ? h.hp[p] : -1, p < 2 ? 90 : 150, p % 2 == 0 ? 4 : 17);
        }
        draw_ability_quadrants(rdram, ctx, h.present, h.power);
    }
    word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
}

// The HUD back as the game draws it for one player.
void restore_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (g.hud_box.size() == kBoxW * kBoxH) {
        for (uint32_t y = 0; y < kBoxH; y++) {
            for (uint32_t x = 0; x < kBoxW; x++) hud_px(rdram, kBoxX + x, kBoxY + y) = g.hud_box[y * kBoxW + x];
        }
    }
    g.hud_box.clear();
    if (g.hud_split == 0) return;
    g.hud_split = 0;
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
// The camera (leaning toward the partners) follows the star.

constexpr uint32_t kPosOf[3] = {kPosX, kPosY, kPosZ};
constexpr float kCameraPartnerWeight = 0.3f;
constexpr float kCameraShiftMost = 120.0f;  // the camera never strays further from the lead
constexpr float kCameraEase = 0.08f;        // of the way to its new lean each frame (about half a second)
constexpr uint32_t kBossHp = 0x800D6E58, kBossHpMost = 0x800D6E5C;  // the boss bar's health and its start

// A boss fight: the boss bar is up with the boss still standing. The camera
// is then at the players' middle and nobody flies back (an arena such as
// Whispy Woods' keeps everyone in it).
bool boss_fight(uint8_t* rdram) {
    return word_float(rdram, kBossHpMost) > 0.0f && word_float(rdram, kBossHp) > 0.0f;
}

constexpr float kWinSide = 50.0f;  // a partner beside the lead in the crystal pose (times its side's place)
constexpr int kUnpluggedLeaves = 30;  // frames a player's controller is gone before they leave
constexpr float kFarApart = 450.0f;         // a partner flies back past this, seen or not
constexpr int kBossOffscreen = 60;          // frames out of the picture before it flies back in a boss fight
constexpr float kStarHeight = 20.0f;  // the sparkles at Kirby's middle, as the candy's
constexpr float kStarFarthest = 700.0f;  // a longer way starts this far from the lead
constexpr float kFlyNear = 24.0f;        // nearer than this a Kirby is only set there (no flight)
constexpr uint32_t kHurtSound = 0xD8;     // SOUND_KBYDAMAGE1, the hurt action's (a pit's health is taken without it)
constexpr uint32_t kReturnSound = 0x26C;  // SOUND_MINISTAR1, a star's twinkle (a minigame's)

void place_star(uint8_t* rdram, uint32_t sparkle, const float pos[3]) {
    const uint32_t place = sparkle != 0 ? word(rdram, sparkle + kEffectPlace) : 0;
    if (place == 0) return;
    word(rdram, place + 4) = float_bits(pos[0]);
    word(rdram, place + 8) = float_bits(pos[1] + kStarHeight);
    word(rdram, place + 12) = float_bits(pos[2]);
}

void show_partner(uint8_t* rdram, int i, bool shown) {
    const uint32_t gobj = word(rdram, kGObjOf + 4 * kSlotOf[i]);
    if (gobj != 0) {
        word(rdram, gobj + kGObjFlags) = shown ? word(rdram, gobj + kGObjFlags) & ~1u : word(rdram, gobj + kGObjFlags) | 1u;
    }
    const uint32_t shadow = i == 0 ? word(rdram, kShadow) : get_word(i, kShadow);
    if (shadow != 0) {
        uint8_t& f = byte_at(rdram, shadow + kShadowFlags);
        f = shown ? f & ~1u : f | 1u;
    }
}

// Where Kirby i's flight heads now: its seat on a helper's ride, place
// r.to as it is (or the spot it flies to), or the spot saved in r.
void flight_target(uint8_t* rdram, int i, float out[3]) {
    const Return& r = g.k[i].ret;
    if (r.seat && dedede_seat_at(rdram, i, out)) return;  // (the ride over: to place r.to, the lead)
    if (r.to > 0 && g.k[r.to].ret.active && g.k[r.to].ret.to < 0) {
        flight_target(rdram, r.to, out);
        return;
    }
    for (int k = 0; k < 3; k++) {
        if (r.to >= 0) {
            out[k] = word_float(rdram, kPosOf[k] + 4 * kSlotOf[r.to]);
        } else {
            std::memcpy(&out[k], &r.rail[4 + k], sizeof(float));  // (kRailArrays: the position after the nodes)
        }
    }
}

void end_return(uint8_t* rdram, const recomp_context* ctx, int i, bool arrived);

// ---- the last boss (ovl17)
//
// There Kirby, carried by Ribbon, flies round the boss: no path, but three
// angles of his own (per slot) that his place comes from every frame
// (func_801DBDA8, func_801DC2D0), and the camera's from the lead's.
constexpr uint32_t kObjectTick = 0x800DF150;    // D_800DF150, per slot: what the object runs every frame
constexpr uint32_t kFlyingTick = 0x801DBA8C;    // func_801DBA8C_ovl17: Kirby's there
constexpr uint32_t kFlyAngle[3] = {0x800EA6E0, 0x800EA8A0, 0x800EAA60};
constexpr uint32_t kFlyTurn[3] = {0x800EAC20, 0x800EADE0, 0x800EAFA0};  // its turning, per frame
constexpr float kFlyBeside = 0.09f;             // (radians) how far from the lead a partner comes out: about a Kirby
constexpr int kFlyOut = 40;                     // the frames that takes

bool last_boss(uint8_t* rdram, uint32_t slot) {
    constexpr uint32_t kWorldNow = 0x800BE500;  // D_800BE500: 6 Dark Star
    return word(rdram, kWorldNow) == 6 && word(rdram, kObjectTick + 4 * slot) == kFlyingTick;
}

// The game's rotations there (func_801DBDA8: HS64_MkRotationMtxF; its rows
// are the object's axes, the third toward the boss).
using Turn = std::array<std::array<float, 3>, 3>;
Turn turn_of(float r, float p, float h) {
    const float sr = std::sin(r), cr = std::cos(r), sp = std::sin(p), cp = std::cos(p), sh = std::sin(h), ch = std::cos(h);
    return Turn{{{cp * ch, cp * sh, -sp},
                 {sr * sp * ch - cr * sh, sr * sp * sh + cr * ch, sr * cp},
                 {cr * sp * ch + sr * sh, cr * sp * sh - sr * ch, cr * cp}}};
}
Turn fly_turn(uint8_t* rdram, uint32_t slot) {
    return turn_of(word_float(rdram, kFlyAngle[0] + 4 * slot), word_float(rdram, kFlyAngle[1] + 4 * slot),
                   word_float(rdram, kFlyAngle[2] + 4 * slot));
}
void fly_angles(uint8_t* rdram, uint32_t slot, const Turn& m) {
    const float angle[3] = {std::atan2(m[1][2], m[2][2]), std::asin(std::clamp(-m[0][2], -1.0f, 1.0f)), std::atan2(m[0][1], m[0][0])};
    for (int k = 0; k < 3; k++) {
        if (!std::isfinite(angle[k])) return;
    }
    for (int k = 0; k < 3; k++) word(rdram, kFlyAngle[k] + 4 * slot) = float_bits(angle[k]);
}

// The Kirby in `slot`, place i, behind the one in `lead`; from there
// fly_out takes it out to its side over kFlyOut frames.
void fly_behind(uint8_t* rdram, uint32_t slot, uint32_t lead, int i) {
    for (int k = 0; k < 3; k++) {
        word(rdram, kFlyAngle[k] + 4 * slot) = word(rdram, kFlyAngle[k] + 4 * lead);
        word(rdram, kFlyTurn[k] + 4 * slot) = 0;
    }
    g.k[i].beside = kFlyOut;
}

// A frame of the way: place 1 to the left, 2 to the right, 3 up, on top of
// the player's own flying.
void fly_out(uint8_t* rdram, uint32_t slot, int i) {
    int& left = g.k[i].beside;
    if (left <= 0) return;
    const auto way = [](int frames) {
        const float t = 1.0f - static_cast<float>(frames) / kFlyOut;
        return t * t * (3.0f - 2.0f * t);
    };
    const float step = kFlyBeside * (way(left - 1) - way(left));
    left--;
    const Turn turn = turn_of(i == 3 ? step : 0.0f, i == 1 ? -step : i == 2 ? step : 0.0f, 0.0f), at = fly_turn(rdram, slot);
    Turn m{};
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            for (int k = 0; k < 3; k++) m[r][c] += turn[r][k] * at[k][c];
        }
    }
    fly_angles(rdram, slot, m);
}

// Kirby i (the lead too) is moved as a star, never in a blink: hidden and
// held while the sparkles and its star travel from where it is to place
// `to` (set down by it, as it is when they arrive), or with `to` -1 to the
// spot `spot_rail` / `spot_state` (kRailArrays, gPositionState). Nearer
// than kFlyNear it is only set there. `pose`: it holds up the boss's
// crystal as it lands. `seat`: to its seat on a helper's ride instead
// (dedede_seat_at), where it rides from when it lands (dedede_seated).
void start_flight(uint8_t* rdram, const recomp_context* ctx, int i, int to, bool pose = false,
                  const uint32_t* spot_rail = nullptr, const uint8_t* spot_state = nullptr, bool seat = false) {
    Return& r = g.k[i].ret;
    r = {};
    r.to = to;
    r.pose = pose;
    if (to < 0) {
        for (size_t k = 0; k < std::size(kRailArrays); k++) r.rail[k] = spot_rail[k];
        for (uint32_t b = 0; b < kPositionStateSize; b++) r.state[b] = spot_state[b];
    }
    const uint32_t slot = kSlotOf[i];
    float d2 = 0.0f, target[3];
    r.seat = seat;
    flight_target(rdram, i, target);
    for (int k = 0; k < 3; k++) {
        r.from[k] = word_float(rdram, kPosOf[k] + 4 * slot);
        d2 += (r.from[k] - target[k]) * (r.from[k] - target[k]);
    }
    float d = std::sqrt(d2);
    r.active = true;
    if (!std::isfinite(d) || (d < kFlyNear && !seat)) {  // nowhere to fly from, or there already (onto a ride: always the star)
        end_return(rdram, ctx, i, true);
        return;
    }
    if (d > kStarFarthest) {
        for (int k = 0; k < 3; k++) r.from[k] = target[k] + (r.from[k] - target[k]) * (kStarFarthest / d);
        d = kStarFarthest;
    }
    r.frames = std::clamp(static_cast<int>(d / 15.0f), 12, 40);
    show_partner(rdram, i, false);
    if (g_effect != nullptr) r.sparkle = static_cast<uint32_t>(call(rdram, ctx, g_effect, 1, 1, 7));
    if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kReturnSound);
    place_star(rdram, r.sparkle, r.from);
    r.star = flyback_star_make(rdram, ctx, std::max(0, g.k[i].person));
    flyback_star_place(rdram, r.star, r.from, 0);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: player %d flies %s (%.0f units, %d frames)\n", std::max(0, g.k[i].person) + 1,
                r.seat ? "to its seat" : to == 0 ? "back to the lead" : to > 0 ? "to a partner" : "to its spot", d, r.frames);
        fflush(stdout);
    }
}

// The room is a boss's (its kind, func_800F8560: 1 a character, 2 a world's
// boss, 10 a mini-boss), the fight on or not.
bool boss_room(uint8_t* rdram) {
    const uint32_t area = word(rdram, 0x801290D8);  // D_801290D8, its settings
    const uint32_t kind = in_kseg0(area) ? half(rdram, area + 0x16) : 0;
    return kind == 1 || kind == 2 || kind == 10;
}

bool caught_kirby(uint8_t* rdram, int i);  // ("spat out")
bool lead_in_scene(uint8_t* rdram);  // ("scenes")
bool spat_holds(int i);
void pit_flight(uint8_t* rdram, const recomp_context* ctx, int i, int to);  // ("footing")
bool retarget_flight(uint8_t* rdram, int i);

void start_return(uint8_t* rdram, const recomp_context* ctx, int i) {
    if (caught_kirby(rdram, 0)) {  // inside an enemy (or thrown by it): by where the lead last stood
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: player %d flies back, the lead caught\n", std::max(0, g.k[i].person) + 1);
            fflush(stdout);
        }
        pit_flight(rdram, ctx, i, 0);
        return;
    }
    start_flight(rdram, ctx, i, 0);
}

// `arrived`: set down where it flew; else (the partner gone with the room)
// only forgotten.
void end_return(uint8_t* rdram, const recomp_context* ctx, int i, bool arrived) {
    Return& r = g.k[i].ret;
    if (!r.active) return;
    const Return done = r;
    r = {};
    if (!arrived) return;
    if (done.sparkle != 0 && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, done.sparkle);
    if (done.star != 0) flyback_star_remove(rdram, ctx, done.star);
    const uint32_t slot = kSlotOf[i];
    float seat[3];
    if (done.seat && i != 0 && dedede_seat_at(rdram, i, seat)) {  // seated: drawn on the ride from now on
        dedede_seated(i);
        return;
    }
    if (done.to < 0) {  // its spot: on the path there, with its idea of it
        for (size_t k = 0; k < std::size(kRailArrays); k++) word(rdram, kRailArrays[k] + 4 * slot) = done.rail[k];
        for (uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
        if (i == 0) {
            for (uint32_t b = 0; b < kPositionStateSize; b++) byte_at(rdram, kPositionState + b) = done.state[b];
        } else {
            const long at = globals_at(kPositionState, kPositionStateSize);
            if (at >= 0 && !g.k[i].globals.empty()) {
                for (uint32_t b = 0; b < kPositionStateSize; b++) g.k[i].globals[at + b] = done.state[b];
            }
            g.k[i].stacked = false;
        }
    } else if (i == 0) {
        if (alive(rdram, done.to)) lead_to_partner(rdram, done.to);  // (by the partner, a pit)
    } else {
        catch_up(rdram, i);
        if (last_boss(rdram, 0) && last_boss(rdram, slot)) fly_behind(rdram, slot, 0, i);
        g.k[i].stacked = false;  // it stays with the Kirby it flew to (the ground there may move: 5-3's lift)
    }
    show_partner(rdram, i, true);
    if (done.pose && g.pose && g_crystal_pose != nullptr && i != 0 && playing(rdram, i)) {  // the crystal pose, now it is there
        follow_pickup(rdram, i, pickup_word(rdram, g.pose_by));
        enter(rdram, i, false);
        call(rdram, ctx, g_crystal_pose, 0);
        leave(rdram);
    }
}

void update_return(uint8_t* rdram, const recomp_context* ctx, int i) {
    Return& r = g.k[i].ret;
    if (r.to >= 0 && !r.seat && caught_kirby(rdram, r.to)) retarget_flight(rdram, i);  // (its Kirby caught on the way)
    r.frame++;
    const float t = std::min(1.0f, static_cast<float>(r.frame) / static_cast<float>(r.frames));
    const float e = t * t * (3.0f - 2.0f * t);
    float pos[3], target[3];
    flight_target(rdram, i, target);
    for (int k = 0; k < 3; k++) {
        pos[k] = r.from[k] + (target[k] - r.from[k]) * e;
        word(rdram, kPosOf[k] + 4 * kSlotOf[i]) = float_bits(pos[k]);  // (the camera follows it)
    }
    place_star(rdram, r.sparkle, pos);
    flyback_star_place(rdram, r.star, pos, r.frame);
    if (r.frame >= r.frames && !(r.to > 0 && g.k[r.to].ret.active)) end_return(rdram, ctx, i, true);  // (by a partner still on its way: once it is down)
}

// ---------------------------------------------------------------- share
//
// As in the series' co-op: for a while after a player eats something that
// heals, touching another player (a smooch, see "smooch") gives them as
// much health, once. A sparkle where they meet and the health sound.

constexpr int kShareFrames = 150;        // five seconds
constexpr float kShareReach = 30.0f;     // how near the two must be
constexpr int kShareSparkleFrames = 25;
constexpr uint32_t kHealthSound = 0xD3;  // the HUD's health-up

// A Kirby that can give or take: the lead, a partner playing and here.
bool can_share(uint8_t* rdram, int i) {
    return i == 0 ? !going_down(0) && !g.k[0].ret.active : playing(rdram, i) && !g.k[i].ret.active;
}

// The invincibility candy's state (gKirbyState.unk9 bit 0 on, unk6A
// frames left, unk6C its sparkles, unk54 the song to go back to, unk68 2;
// func_80121F14 takes the candy, func_80121D3C starts and ends it).
constexpr uint32_t kKsCandyOn = 0x8012E7C9, kKsCandyLeft = 0x8012E82A, kKsCandySparkle = 0x8012E82C;
constexpr uint32_t kKsCandySong = 0x8012E814, kKsCandyTouch = 0x8012E828, kKsCandyTaken = 0x8012E84C;
constexpr uint32_t kCandyFrames = 600;  // what the candy gives (func_80121D3C)

int candy_left(uint8_t* rdram, int i) {
    return (ks_get(rdram, i, kKsCandyOn, 1) & 1) != 0 ? static_cast<int>(ks_get(rdram, i, kKsCandyLeft, 2)) : 0;
}

// Kirby Tweaks' Max Health: gKirbyHp (whose turn it is in co-op) no higher,
// in a level the player plays. True if it was.
bool g_health_capped = false;
float full_health() {
    return static_cast<float>(halberd::settings().kirby_max_health);
}
bool cap_health(uint8_t* rdram) {
    if (!g_health_capped || !(word_float(rdram, kKirbyHp) > full_health())) return false;
    word(rdram, kKirbyHp) = word(rdram, kHpOfSlot) = float_bits(full_health());
    word(rdram, kHudHpTarget) = static_cast<uint32_t>(full_health());
    return true;
}

// Kirby t takes `gain` health from the share (each pip ticking up with
// the HUD's sound, tick_partner_pips; the lead's is the game's own), and
// Kirby `candy`'s invincibility for as long as it has left (-1 none);
// the sparkle where they met.
void give_share(uint8_t* rdram, const recomp_context* ctx, int t, float gain, int candy, const float mid[3]) {
    Coop::Share& s = g.share;
    const float hp = health(rdram, t);
    gain = std::min(gain, full_health() - hp);
    if (gain > 0.0f && hp > 0.0f) {
        if (t == 0) {
            if (g_change_hp != nullptr) call_f(rdram, ctx, g_change_hp, gain);  // (the HUD fills, with its sound)
        } else {
            set_partner_health(t, hp + gain);
        }
    } else {
        gain = 0.0f;
    }
    g.k[t].hp_seen = can_share(rdram, t) ? health(rdram, t) : -1.0f;  // (not as if it ate)
    g.k[t].meal = 0.0f;
    // the candy's, as func_80121D3C starts it (the song already playing)
    const int left = candy >= 0 ? candy_left(rdram, candy) : 0;
    const bool invincible = left > 0 && candy_left(rdram, t) < left;
    if (invincible) {
        if ((ks_get(rdram, t, kKsCandyOn, 1) & 1) == 0) {
            ks_set(rdram, t, kKsCandyOn, 1, ks_get(rdram, t, kKsCandyOn, 1) | 1);
            ks_set(rdram, t, kKsCandyTaken, 4, ks_get(rdram, t, kKsCandyTaken, 4) & ~1u);
            ks_set(rdram, t, kKsCandySong, 4, ks_get(rdram, candy, kKsCandySong, 4));
            ks_set(rdram, t, kKsCandyTouch, 2, 2);
            const uint32_t sparkle = g_effect != nullptr ? static_cast<uint32_t>(call(rdram, ctx, g_effect, 1, 1, 7)) : 0;
            const uint32_t at = sparkle != 0 ? word(rdram, sparkle + kEffectPlace) : 0;
            for (int k = 0; k < 3 && at != 0; k++) {
                word(rdram, at + 4 + 4 * k) = float_bits(word_float(rdram, kPosOf[k] + 4 * kSlotOf[t]) + (k == 1 ? kStarHeight : 0.0f));
            }
            ks_set(rdram, t, kKsCandySparkle, 4, sparkle);
        }
        ks_set(rdram, t, kKsCandyLeft, 2, static_cast<uint32_t>(left));
        s.candy_seen[t] = left;  // (not as if it ate one)
    }
    if (s.sparkle == 0 && g_effect != nullptr && (gain > 0.0f || invincible)) {
        s.sparkle = static_cast<uint32_t>(call(rdram, ctx, g_effect, 1, 1, 7));
        const uint32_t place = s.sparkle != 0 ? word(rdram, s.sparkle + kEffectPlace) : 0;
        if (place != 0) {
            word(rdram, place + 4) = float_bits(mid[0]);
            word(rdram, place + 8) = float_bits(mid[1] + kStarHeight);
            word(rdram, place + 12) = float_bits(mid[2]);
        }
        s.sparkle_frames = kShareSparkleFrames;
    }
    if (g_trace && (gain > 0.0f || invincible)) {
        const int who = (t == 0 ? lead_person() : g.k[t].person) + 1;
        if (gain > 0.0f) {
            fprintf(stdout, "[halberd] co-op trace: health shared, %.0f to the %s (player %d), now %.0f\n", gain,
                    t == 0 ? "lead" : "partner", who, health(rdram, t));
        }
        if (invincible) fprintf(stdout, "[halberd] co-op trace: invincibility shared with player %d, %d frames left\n", who, left);
        fflush(stdout);
    }
}

// What Kirby t would take from the share: health, or the invincibility.
bool share_needed(uint8_t* rdram, int t, float hp) {
    const Coop::Share& s = g.share;
    return (s.amount > 0.0f && hp > 0.0f && hp < full_health()) || (s.candy && hp > 0.0f && candy_left(rdram, t) < candy_left(rdram, s.giver));
}

// With the HUD's own health tick (func_800BD6E0, coop_around_hud_tick):
// each partner's health pips one at a time toward its health, every 4th
// call, the HUD's sound (0xD3) for each one filled, as the game does the
// lead's (D_800D6EA4 toward D_800D6E8C).
void tick_partner_pips(uint8_t* rdram, const recomp_context* ctx) {
    Coop::Share& s = g.share;
    bool partner[kPlayers] = {};
    for_partners([&](int i) {
        const int p = g.k[i].person;
        if (!g.k[i].active || p < 0) return;
        partner[p] = true;
        const int hp = static_cast<int>(std::lround(std::clamp(health(rdram, i), 0.0f, 6.0f)));
        if (s.pips[p] < 0) s.pips[p] = hp;
        if (s.pips[p] == hp) {
            s.pip_wait[p] = 0;
            return;
        }
        if (++s.pip_wait[p] >= 5) s.pip_wait[p] = 1;
        if (s.pip_wait[p] != 1) return;
        if (s.pips[p] < hp) {
            s.pips[p]++;
            if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kHealthSound);
        } else {
            s.pips[p]--;
        }
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: player %d's pips %d (health %d), frame %d\n", p + 1, s.pips[p], hp, g.frames);
            fflush(stdout);
        }
    });
    for (int p = 0; p < kPlayers; p++) {
        if (!partner[p]) s.pips[p] = -1;  // (the lead's are the game's; a new partner's shown as they are)
    }
}

void update_share(uint8_t* rdram, const recomp_context* ctx) {
    Coop::Share& s = g.share;
    if (s.sparkle_frames > 0 && --s.sparkle_frames == 0 && s.sparkle != 0) {
        if (g_effect_end != nullptr) call(rdram, ctx, g_effect_end, s.sparkle);
        s.sparkle = 0;
    }
    if (g_trace && g.frames % 30 == 15) {  // invincibility frames left, while anyone has them
        int left[kPlayers] = {};
        bool any = false;
        for (int i = 0; i < kPlayers; i++) any = (left[i] = can_share(rdram, i) ? candy_left(rdram, i) : 0) > 0 || any;
        if (any) {
            fprintf(stdout, "[halberd] co-op trace: invincible frames left: lead %d, places 1-3 %d %d %d\n", left[0], left[1], left[2], left[3]);
            fflush(stdout);
        }
    }
    float hp[kPlayers];  // (all first: a meal reaches places after the eater's too)
    for (int i = 0; i < kPlayers; i++) hp[i] = can_share(rdram, i) ? health(rdram, i) : -1.0f;
    for (int i = 0; i < kPlayers; i++) {
        // (one with full health, or little missing, eats for the others all the same)
        const float meal = std::exchange(g.k[i].meal, 0.0f);
        const bool ate = hp[i] >= 0.0f && g.k[i].hp_seen >= 0.0f && (hp[i] > g.k[i].hp_seen + 0.01f || meal > 0.0f);
        // the candy: its frames start (or start again), func_80121D3C
        const int left = hp[i] >= 0.0f ? candy_left(rdram, i) : 0;
        const bool candy = left > 0 && s.candy_seen[i] >= 0 && left > s.candy_seen[i] + 2;
        s.candy_seen[i] = hp[i] >= 0.0f ? left : -1;
        if (!ate && !candy) continue;
        if (s.frames == 0 || s.giver != i) s.amount = 0.0f, s.candy = false;
        s.frames = kShareFrames;
        s.giver = i;
        if (ate) s.amount = std::max(meal, hp[i] - g.k[i].hp_seen);
        if (candy) s.candy = true;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: player %d ate%s, health %.0f -> %.0f\n", (i == 0 ? lead_person() : g.k[i].person) + 1,
                    candy ? " the invincibility candy" : "", ate ? g.k[i].hp_seen : hp[i], hp[i]);
            fflush(stdout);
        }
        // the whole piggyback stack it is in (under it and on it) touches
        // it: they have it at once
        if (g_trace && in_ride(i)) {
            fprintf(stdout, "[halberd] co-op trace: player %d eats in a stack on player %d\n", (i == 0 ? lead_person() : g.k[i].person) + 1,
                    (stack_base(i) == 0 ? lead_person() : g.k[stack_base(i)].person) + 1);
            fflush(stdout);
        }
        for (int t = 0; t < kPlayers; t++) {
            if (t == i || (stack_base(t) != stack_base(i) && !dedede_together(t, i)) || !(hp[t] > 0.0f)) continue;
            float mid[3];
            for (int k = 0; k < 3; k++) mid[k] = (word_float(rdram, kPosOf[k] + 4 * kSlotOf[i]) + word_float(rdram, kPosOf[k] + 4 * kSlotOf[t])) * 0.5f;
            give_share(rdram, ctx, t, ate ? s.amount : 0.0f, candy ? i : -1, mid);
            hp[t] = health(rdram, t);
        }
    }
    if (s.frames > 0 && s.kiss_frame < 0) {
        s.frames--;
        // The giver's stack (itself if it rides with nobody) touching
        // another: the two at their feet kiss, and that whole stack gains.
        const int from = stack_base(s.giver);
        bool wait = false;
        for (int b = 0; b < kPlayers; b++) {
            if (!(hp[b] >= 0.0f) || stack_base(b) != b || b == from) continue;
            float d2 = 1e30f, needs = 0.0f;
            for (int t = 0; t < kPlayers; t++) {
                if (!(hp[t] >= 0.0f) || stack_base(t) != b) continue;
                if (share_needed(rdram, t, hp[t])) needs = 1.0f;
                for (int i = 0; i < kPlayers; i++) {
                    if (!(hp[i] >= 0.0f) || stack_base(i) != from) continue;
                    float e = 0.0f;
                    for (int k = 0; k < 3; k++) {
                        const float d = word_float(rdram, kPosOf[k] + 4 * kSlotOf[i]) - word_float(rdram, kPosOf[k] + 4 * kSlotOf[t]);
                        e += d * d;
                    }
                    if (std::isfinite(e)) d2 = std::min(d2, e);
                }
            }
            if (!(needs > 0.0f) || !(d2 < kShareReach * kShareReach)) continue;
            float base2 = 0.0f, mid[3];
            for (int k = 0; k < 3; k++) {
                const float x = word_float(rdram, kPosOf[k] + 4 * kSlotOf[from]), y = word_float(rdram, kPosOf[k] + 4 * kSlotOf[b]);
                base2 += (x - y) * (x - y);
                mid[k] = (x + y) * 0.5f;
            }
            const int how = smooch_pair(rdram, from, b, base2);
            if (how == 0) {
                wait = true;
                continue;
            }
            wait = false;
            s.frames = 0;
            if (how > 0) {
                smooch_begin(rdram, ctx, from, b, s.amount, mid);
            } else {
                for (int t = 0; t < kPlayers; t++) {
                    if (stack_base(t) == b && hp[t] > 0.0f) give_share(rdram, ctx, t, s.amount, s.candy ? s.giver : -1, mid);
                }
            }
            break;
        }
        if (wait) {  // one in the air or busy: the while waits for them
            s.frames++;
            if (g_trace && !s.waited) {
                fprintf(stdout, "[halberd] co-op trace: health share waits for both to stand (frame %d)\n", g.frames);
                fflush(stdout);
            }
        }
        s.waited = wait;
    }
    for (int i = 0; i < kPlayers; i++) g.k[i].hp_seen = can_share(rdram, i) ? health(rdram, i) : -1.0f;
}

// ---------------------------------------------------------------- lives
//
// Joining gives a Kirby full health.
// With coop_deaths_use_lives a Kirby going down while others play on costs a
// life; one that went down with none to spare, or joins (START) with none
// left, has half. Everyone in at a level's start is free of that but those
// down at the last one's end, and all start full again after the game took
// a life (all down). A player who left comes back with the health it had.
// A Kirby that goes down while another plays on (Down)
// goes through the game's own death -- its animation and cry, the death
// music a little quieter, interrupting the level's song (see "music") --
// without what would end the level (the world
// held, the screen dark, the level's end), then goes in the puff enemies
// go in. If it was the lead, a Kirby playing on takes its place at once.
// When all are down the game's own death runs whole: that costs a life.

constexpr uint32_t kLives = 0x800D6E4C;         // gKirbyLives, the one being played included
constexpr uint32_t kLivesShown = 0x800D6E88;    // D_800D6E88: what the HUD shows of it
constexpr uint32_t kSongNow = 0x800D6B44;       // D_800D6B44: the song play_music started last
constexpr uint32_t kLevelEnd = 0x800D6B54;      // D_800D6B54: the level is ending
constexpr uint32_t kLevelEndTimer = 0x800D6B58; // D_800D6B58: frames to the fade
constexpr uint32_t kLevelEndKind = 0x800BE4F8;  // D_800BE4F8: 6, Kirby is out
constexpr uint32_t kDeathSong = 5;
constexpr uint32_t kBgmVolume = 0x7800;         // the game's music volume
constexpr uint32_t kDownBgmVolume = 0x5400;     // the death music while the others play on
constexpr int kDownShown = 90;                  // frames of the death animation (the game's wait before its fade)
constexpr int kSongBackAfter = 60;              // and then of the death music

// ---------------------------------------------------------------- music
//
// The death music of a down interrupts the level's song, which then
// carries on from where it was. Kirby 64 has one BGM player
// (auCreatePlayers makes one: auBGMPlayers[0], the synthesizer's n_seqp1);
// the synthesizer has room for a second sequence player (n_seqp2, unused).
// The death music plays on one made there (func_800296C0 with player 0's
// configuration, in RDRAM above the game's 8 MB), while player 0 is held:
//   - its event handler (func_8002901C) is not run: its clock stands and
//     its events wait;
//   - its voices are not mixed (n_alEnvmixerPull): sounding notes stand
//     where they are, sample, envelope and all;
//   - its volume changes (alCSPSetVol) wait.
// When the death music is over all three go on: the song carries on from
// the sample it stopped at. A song change the game asks for meanwhile
// (auBGMPlayerStatus[0] set: a new room's song, the level's end, the
// game's own death when all are down, the pause menu's quit) wins: the death
// music stops, player 0's held notes are silenced and it runs again for the
// change. A second down meanwhile starts the death music again. All of it
// runs on the audio thread, before each audio frame (alAudioFrame); the
// game only asks (music_interrupt).

constexpr uint32_t kNSyn = 0x8003FB14;          // n_syn: +8 n_seqp2, +0x2C curSamples
constexpr uint32_t kBgmPlayer = 0x80096478;     // auBGMPlayers[0]
constexpr uint32_t kBgmStatus = 0x80096488;     // auBGMPlayerStatus: 1, 2 a song change on its way
constexpr uint32_t kBgmVolumeNow = 0x80096494;  // auBGMVolume[0] (f32)
constexpr uint32_t kSeqBank = 0x80096470;       // auSeqBank
constexpr uint32_t kSeqFile = 0x80096474;       // auSeqFile: each sequence's ROM offset and length from +4
constexpr uint32_t kSongPriority = 0x80096480;  // auGlobalSongPriority (byte)
constexpr uint32_t kMaxEvents = 0x800964AD;     // auCurrentSettings: maxEvents, maxVoices[0] (bytes)
constexpr uint32_t kMaxVoices = 0x800964AF;
constexpr uint32_t kSongIds = 0x800BFFC0;       // D_800BFFC0: play_music's song -> sequence (s16)
// A sequence player (func_800296C0's): +0x10 node.samplesLeft, +0x34 state
// (AL_STOPPED 0, AL_PLAYING 1), +0x6C vAllocHead (voice states, the
// N_ALVoice at +4), +0x7C its oscillator callbacks. A voice's N_PVoice is
// at +8; a N_PVoice's N_ALVoice at +8.
constexpr uint32_t kMusicArea = 0x80EF0000;     // 32 KB free between border_zoom's copies and interp_guard's list
constexpr uint32_t kMusicHeap = kMusicArea;              // ALHeap
constexpr uint32_t kMusicConfig = kMusicArea + 0x10;     // ALSeqpConfig
constexpr uint32_t kJingle = kMusicArea + 0x40;          // the second player (0x88 bytes)
constexpr uint32_t kJingleSeq = kMusicArea + 0x100;      // its ALCSeq (0xF8)
constexpr uint32_t kMusicHeapBase = kMusicArea + 0x200;  // its channels, voices and events
constexpr uint32_t kMusicHeapBytes = 0x1E00;
constexpr uint32_t kJingleData = kMusicArea + 0x2000;    // the death music's sequence
constexpr uint32_t kJingleDataBytes = 0x6000;
constexpr int32_t kHeldCall = 16666;   // us to a held player's next call
constexpr int kJingleLongest = 1200;   // audio frames: the death music is over by then whatever it says

struct Music {
    std::atomic<int> asked{0};         // the death music asked for (begin_down)
    std::atomic<bool> release{false};  // let the level's song go on (out of a level)
    int seen = 0;
    bool made = false;    // the second player is in the synthesizer
    bool failed = false;  // it cannot be (said once)
    std::atomic<bool> held{false};  // the level's player is held
    uint32_t held_player = 0;
    int32_t held_next = 0;  // samples to its next event when held
    std::array<uint32_t, 32> held_voices{};
    int held_count = 0;
    std::mutex vol_lock;
    bool vol_waits = false;  // a volume asked for it meanwhile
    int32_t vol = 0;
    bool restart = false;  // the death music to start (again)
    bool stopping = false;
    bool playing = false, started = false;
    int frames = 0;
    int32_t jingle_vol = -1;
};
Music g_music;

recomp_func_t* g_seqp_new = nullptr;       // func_800296C0(player, config): alCSPNew
recomp_func_t* g_seqp_bank = nullptr;      // func_8002CEC0(player, bank): alCSPSetBank
recomp_func_t* g_rom_read = nullptr;       // auRomRead(rom, ram, size)
recomp_func_t* g_cseq_new = nullptr;       // alCSeqNew(seq, data)
recomp_func_t* g_seqp_seq = nullptr;       // alCSPSetSeq(player, seq)
recomp_func_t* g_seqp_play = nullptr;      // alCSPPlay(player)
recomp_func_t* g_seqp_stop = nullptr;      // func_8002D180(player): alCSPStop
recomp_func_t* g_seqp_vol = nullptr;       // alCSPSetVol(player, volume)
recomp_func_t* g_seqp_priority = nullptr;  // n_alCSPSetChlPriority(player, channel, priority)
recomp_func_t* g_voice_vol = nullptr;      // n_alSynSetVol(voice, volume, us)

// The game side: a down's death music.
void music_interrupt() {
    g_music.asked.fetch_add(1);
}
void music_release() {
    if (g_music.held.load(std::memory_order_relaxed)) g_music.release.store(true);
}

void music_trace(uint8_t* rdram, const char* what) {
    if (!g_trace) return;
    const uint32_t syn = word(rdram, kNSyn);
    fprintf(stdout, "[halberd] co-op trace: music: %s (sample %u)\n", what, syn != 0 ? word(rdram, syn + 0x2C) : 0u);
    fflush(stdout);
}

bool music_bound() {
    return g_seqp_new != nullptr && g_seqp_bank != nullptr && g_rom_read != nullptr && g_cseq_new != nullptr &&
           g_seqp_seq != nullptr && g_seqp_play != nullptr && g_seqp_stop != nullptr && g_seqp_vol != nullptr &&
           g_seqp_priority != nullptr && g_voice_vol != nullptr;
}

// The second player, made in the synthesizer as auCreatePlayers makes the first.
bool music_make(uint8_t* rdram, const recomp_context* ctx) {
    Music& m = g_music;
    const uint32_t syn = word(rdram, kNSyn), first = word(rdram, kBgmPlayer);
    const uint32_t voices = byte_at(rdram, kMaxVoices), events = byte_at(rdram, kMaxEvents), channels = 16;
    auto align = [](uint32_t n) { return (n + 15) & ~15u; };
    const uint32_t need = align(channels * 0x18) + align(voices * 0x38) + align(events * 0x1C);
    if (!music_bound() || syn == 0 || first == 0 || word(rdram, syn + 8) != 0 || need > kMusicHeapBytes) {
        if (!m.failed) fprintf(stdout, "[halberd] co-op: no second music player (heap %u bytes); the level's song goes on\n", need);
        m.failed = true;
        return false;
    }
    for (uint32_t a = kMusicArea; a < kJingleData; a += 4) word(rdram, a) = 0;
    word(rdram, kMusicHeap) = kMusicHeapBase;  // base, cur, len, count
    word(rdram, kMusicHeap + 4) = kMusicHeapBase;
    word(rdram, kMusicHeap + 8) = kMusicHeapBytes;
    word(rdram, kMusicConfig) = voices;
    word(rdram, kMusicConfig + 4) = events;
    byte_at(rdram, kMusicConfig + 8) = channels;
    word(rdram, kMusicConfig + 0xC) = kMusicHeap;
    for (uint32_t k = 0; k < 3; k++) word(rdram, kMusicConfig + 0x10 + 4 * k) = word(rdram, first + 0x7C + 4 * k);
    call(rdram, ctx, g_seqp_new, kJingle, kMusicConfig);
    call(rdram, ctx, g_seqp_bank, kJingle, word(rdram, kSeqBank));
    m.made = true;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: music: second player made (%u voices of %u, %u events, heap %u bytes)\n", voices,
                byte_at(rdram, 0x800964AA), events, need);
        fflush(stdout);
    }
    return true;
}

// The death music from its start (the player stopped).
void music_start(uint8_t* rdram, const recomp_context* ctx) {
    Music& m = g_music;
    const int32_t id = static_cast<int16_t>(half(rdram, kSongIds + 2 * kDeathSong));
    const uint32_t file = word(rdram, kSeqFile);
    const uint32_t len = file != 0 && id >= 0 ? word(rdram, file + 8 + 8 * id) : 0;
    if (file == 0 || id < 0 || id >= static_cast<int16_t>(half(rdram, file + 2)) || len == 0 || len > kJingleDataBytes) {
        music_trace(rdram, "no death music");
        m.playing = false;
        return;
    }
    call(rdram, ctx, g_rom_read, word(rdram, file + 4 + 8 * id), kJingleData, len);
    call(rdram, ctx, g_cseq_new, kJingleSeq, kJingleData);
    call(rdram, ctx, g_seqp_seq, kJingle, kJingleSeq);
    call(rdram, ctx, g_seqp_play, kJingle);
    for (uint32_t ch = 0; ch < 16; ch++) call(rdram, ctx, g_seqp_priority, kJingle, ch, byte_at(rdram, kSongPriority));
    m.playing = true;
    m.started = false;
    m.frames = 0;
    m.jingle_vol = -1;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: music: death music (sequence %d, %u bytes)\n", id, len);
        fflush(stdout);
    }
}

void music_stop_jingle(uint8_t* rdram, const recomp_context* ctx) {
    Music& m = g_music;
    if (m.made && word(rdram, kJingle + 0x34) != 0) call(rdram, ctx, g_seqp_stop, kJingle);
    m.playing = m.restart = m.stopping = false;
}

void music_hold(uint8_t* rdram) {
    Music& m = g_music;
    const uint32_t p = word(rdram, kBgmPlayer);
    m.held_player = p;
    m.held_next = std::max<int32_t>(0, static_cast<int32_t>(word(rdram, p + 0x10) - word(rdram, word(rdram, kNSyn) + 0x2C)));
    m.held_count = 0;
    for (uint32_t vs = word(rdram, p + 0x6C); vs != 0 && m.held_count < static_cast<int>(m.held_voices.size()); vs = word(rdram, vs)) {
        m.held_voices[m.held_count++] = vs + 4;
    }
    {
        std::lock_guard<std::mutex> lock(m.vol_lock);
        m.vol_waits = false;
        m.held.store(true);
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: music: level's song held (%d voices, next event in %d samples; sample %u)\n",
                m.held_count, m.held_next, word(rdram, word(rdram, kNSyn) + 0x2C));
        fflush(stdout);
    }
}

// Player 0 goes on; `silence`: its held notes are cut first (a song change).
void music_let_go(uint8_t* rdram, const recomp_context* ctx, bool silence, const char* why) {
    Music& m = g_music;
    const uint32_t p = m.held_player;
    int kept = 0;  // voices still its own (another player may have taken one meanwhile)
    for (int v = 0; v < m.held_count; v++) {
        const uint32_t voice = m.held_voices[v], pvoice = word(rdram, voice + 8);
        if (pvoice == 0 || word(rdram, pvoice + 8) != voice) continue;
        kept++;
        if (silence) call(rdram, ctx, g_voice_vol, voice, 0, 1000);
    }
    word(rdram, p + 0x10) = word(rdram, word(rdram, kNSyn) + 0x2C) + m.held_next;  // its next event as far off as when held
    bool vol_waits = false;
    int32_t vol = 0;
    {
        std::lock_guard<std::mutex> lock(m.vol_lock);
        m.held.store(false);
        vol_waits = m.vol_waits;
        vol = m.vol;
        m.vol_waits = false;
    }
    if (vol_waits) call(rdram, ctx, g_seqp_vol, p, static_cast<uint32_t>(vol));
    if (vol_waits && g_trace) fprintf(stdout, "[halberd] co-op trace: music: the song's volume %d, asked while held\n", vol);
    if (g_trace) fprintf(stdout, "[halberd] co-op trace: music: %d of %d held voices kept\n", kept, m.held_count);
    music_trace(rdram, why);
}

// Before each audio frame (audio thread).
void music_step(uint8_t* rdram, const recomp_context* ctx) {
    Music& m = g_music;
    const int asked = m.asked.load();
    const bool release = m.release.exchange(false);
    if (!m.made && !m.held.load(std::memory_order_relaxed) && asked == m.seen) return;  // nothing of ours (single player)
    const uint32_t syn = word(rdram, kNSyn);
    if (syn == 0) return;
    if (m.made && word(rdram, syn + 8) != kJingle) {  // the synthesizer was made again (an audio restart): ours went with it
        m.made = m.playing = m.restart = m.stopping = false;
        m.held.store(false);
        music_trace(rdram, "audio restarted");
    }
    const uint32_t status_at = word(rdram, kBgmStatus);
    const uint8_t status = status_at != 0 ? byte_at(rdram, status_at) : 0;
    const bool change = status == 1 || status == 2;  // the game's own song change on its way
    if (m.held.load(std::memory_order_relaxed) && (change || release)) {
        music_stop_jingle(rdram, ctx);
        music_let_go(rdram, ctx, change, change ? "the game's song change wins" : "out of the level: the song goes on");
    }
    if (asked != m.seen) {
        m.seen = asked;
        if (!change && (m.made || music_make(rdram, ctx))) {
            if (!m.held.load(std::memory_order_relaxed)) music_hold(rdram);
            m.restart = true;
        }
    }
    if (!m.made) return;
    const uint32_t state = word(rdram, kJingle + 0x34);
    if (m.restart) {
        if (state != 0) {
            if (!m.stopping) call(rdram, ctx, g_seqp_stop, kJingle);
            m.stopping = true;
        } else {
            m.restart = m.stopping = false;
            music_start(rdram, ctx);
        }
    } else if (m.playing) {
        if (state == 1) m.started = true;
        if ((m.started && state == 0) || ++m.frames > kJingleLongest) {
            music_stop_jingle(rdram, ctx);
            if (m.held.load(std::memory_order_relaxed)) music_let_go(rdram, ctx, false, "death music over: the song goes on");
        }
    }
    if (m.playing) {  // as loud as the level's music now (the pause menu's, a fade), a little quieter
        const float now = word_float(rdram, kBgmVolumeNow);
        const int32_t vol = std::clamp(static_cast<int32_t>(now * kDownBgmVolume / kBgmVolume), 0, 0x7FFF);
        if (vol != m.jingle_vol) {
            m.jingle_vol = vol;
            call(rdram, ctx, g_seqp_vol, kJingle, static_cast<uint32_t>(vol));
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: music: death music volume %d (sample %u)\n", vol, word(rdram, syn + 0x2C));
                fflush(stdout);
            }
        }
    }
}

// The place of the Kirby the game is running if it is going down; -1 if not.
int in_down(uint8_t* rdram) {
    const uint32_t cur = word(rdram, kOmCurrentObj);
    for (int i = 0; i < kPlayers; i++) {
        if (g.k[i].down.active && cur != 0 && cur == g.k[i].down.gobj) return i;
    }
    return -1;
}

void begin_down(uint8_t* rdram, const recomp_context* ctx, int i, uint32_t gobj, bool anim) {
    if (i == 0) {
        end_return(rdram, ctx, 0, true);  // (from a pit: set down first)
        // One flying to it goes to where the lead last stood instead, not
        // to where it went down (the bottom of a pit).
        for_partners([&](int o) {
            const Return& r = g.k[o].ret;
            if (!r.active || (!r.seat && (r.to != 0 || retarget_flight(rdram, o)))) return;
            end_return(rdram, ctx, o, true);
        });
    } else {
        end_return(rdram, ctx, i, true);
    }
    // The level's song and end as they were before the first of the downs
    // (a song kept from a down before, whose death music may still play).
    if (!any_down()) {
        if (!g.song_pending) g.song = word(rdram, kSongNow);
        g.level_end[0] = word(rdram, kLevelEnd);
        g.level_end[1] = word(rdram, kLevelEndTimer);
        g.level_end[2] = word(rdram, kLevelEndKind);
    }
    g.song_pending = true;
    g.song_wait = 0;
    Down& d = g.k[i].down;
    d = {};
    d.active = true;
    d.gobj = gobj;
    d.anim = anim;
    d.done = !anim;
    g.stutter = 6;  // a moment's freeze, and a dark flash
    if (g_rect_colour != nullptr && g_spawn_rect != nullptr) {
        call(rdram, ctx, g_rect_colour, 0, 0, 0);
        call(rdram, ctx, g_spawn_rect, 0x80, static_cast<uint32_t>(-6), 0);  // fading out over ~20 frames
    }
    music_interrupt();  // the death music (the death's own play_music is left out)
    const int person = g.k[i].person < 0 ? 0 : g.k[i].person;
    start_down(rdram, person);
    uint32_t& lives = word(rdram, kLives);  // (1: none to spare, the HUD's 00)
    const bool spare = static_cast<int32_t>(lives) > 1;
    if (halberd::settings().coop_deaths_use_lives) {
        if (spare) {
            word(rdram, kLivesShown) = --lives;
        }
        g.people[person].life = spare ? Person::Life::Paid : Person::Life::Owed;
    }
    fprintf(stdout, "[halberd] co-op: player %c is down, lives %d\n", 'A' + person, static_cast<int>(lives));
    if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: place %d anim %d gobj %08X song %u\n", i, anim, gobj, g.song);
    fflush(stdout);
}

// The death left the level ending (as it does when Kirby is out): it goes on.
void undo_level_end(uint8_t* rdram) {
    if (!any_down() || g.final_down || g.level_end[2] == 6) return;
    if (word(rdram, kLevelEndKind) == 6) {
        word(rdram, kLevelEnd) = g.level_end[0];
        word(rdram, kLevelEndTimer) = g.level_end[1];
        word(rdram, kLevelEndKind) = g.level_end[2];
    }
}

// The lead and partner i trade places: so do the pips the HUD shows for
// them (else the new lead's count from the old one's to its own health).
void trade_pips(uint8_t* rdram, int i) {
    const int lead = lead_person(), other = g.k[i].person;
    if (lead < 0 || other < 0) return;
    int& pips = g.share.pips[other];
    const int shown = pips >= 0 ? pips : static_cast<int>(std::lround(std::clamp(health(rdram, i), 0.0f, 6.0f)));
    g.share.pips[lead] = std::clamp<int>(static_cast<int32_t>(word(rdram, kHudHpShown)), 0, 6);
    word(rdram, kHudHpShown) = static_cast<uint32_t>(shown);
    pips = -1;
}

// Slot 0 and partner i trade places for good: the partner carries on as
// the game's player, with its controller.
void swap_roles(uint8_t* rdram, int i) {
    trade_pips(rdram, i);
    if (dedede_swap(rdram, i)) return;  // on King Dedede: who plays which ("dedede")
    const uint32_t slot = kSlotOf[i];
    const uint32_t lead_gobj = word(rdram, kGObjOf), partner_gobj = word(rdram, kGObjOf + 4 * slot);
    for (uint32_t k = 0; k < 3; k++) {  // the camera stays put: from the new lead, it leans the difference
        const float d = word_float(rdram, kPosOf[k]) - word_float(rdram, kPosOf[k] + 4 * slot);
        if (std::isfinite(d)) g.cam_shift[k] += d;
        if (std::isfinite(d)) g.cam_target[k] += d;  // (until coop_frame sets it from the new lead)
    }
    g.cam_new_lead = true;
    // The HUD's state stays with the screen (lives, what it shows); only
    // the players' health and power targets trade places.
    uint32_t screen[kHudScreen.size / 4];
    for (uint32_t s = 0; s < kHudScreen.size / 4; s++) screen[s] = word(rdram, kHudScreen.address + 4 * s);
    // So does which helper's ride the area has (D_800D6FB0: Waddle Dee's
    // vehicles read it as their kind when the lead sits down in one).
    constexpr uint32_t kAreaRide = 0x800D6FB0;
    const uint32_t ride = word(rdram, kAreaRide), own = get_word(i, kAreaRide);
    swap_slots(rdram, 0, slot);
    swap_globals(rdram, g.k[i]);
    word(rdram, kAreaRide) = ride;
    set_word(i, kAreaRide, own);
    for (uint32_t s = 0; s < kHudScreen.size / 4; s++) {
        const uint32_t a = kHudScreen.address + 4 * s;
        if (std::find(std::begin(kHudOwn), std::end(kHudOwn), a) == std::end(kHudOwn)) word(rdram, a) = screen[s];
    }
    word(rdram, partner_gobj + kGObjObjId) = 0;
    word(rdram, lead_gobj + kGObjObjId) = slot;
    g.k[i].gobj = lead_gobj;
    for (uint32_t s = 1; s < kSlots; s++) {
        if (is_partner_slot(s) || helper_stays(rdram, s)) continue;  // (a helper stays the lead's, "dedede")
        uint32_t& parent = word(rdram, kParentOf + 4 * s);
        if (parent == 0) {
            parent = slot;
        } else if (parent == slot) {
            parent = 0;
        }
    }
    for (const HitList* list : {&kBodies, &kShots, &kEffects}) {
        const uint32_t count = std::min<uint32_t>(word(rdram, list->count), list->capacity);
        for (uint32_t e = 0; e < count; e++) {
            uint32_t& owner = word(rdram, list->entries + kHitStride * e);
            if (owner == 0) {
                owner = slot;
            } else if (owner == slot) {
                owner = 0;
            }
        }
    }
    std::swap(g.slot_model[0], g.slot_model[slot]);
    std::swap(g.k[0].person, g.k[i].person);
    std::swap(g.k[0].down, g.k[i].down);
    std::swap(g.k[0].ret, g.k[i].ret);  // (its flight goes on in its new place)
    std::swap(g.k[0].footing, g.k[i].footing);
    std::swap(g.k[0].beside, g.k[i].beside);
    for (Kirby& k : g.k) {
        if (k.ret.active && k.ret.to >= 0) k.ret.to = k.ret.to == 0 ? i : k.ret.to == i ? 0 : k.ret.to;
    }
    std::swap(g.k[0].hp_seen, g.k[i].hp_seen);
    for_partners([&](int v) {  // a holder moves with its Kirby (the one held is never place i)
        Gulp& u = g.k[v].gulp;
        if (u.phase != Gulp::kNone) u.holder = u.holder == 0 ? i : u.holder == i ? 0 : u.holder;
    });
    g.k[i].offscreen_frames = g.k[i].far_frames = 0;
    if (g.share.giver == i) {
        g.share.giver = 0;
    } else if (g.share.giver == 0) {
        g.share.giver = i;
    }
    halberd::input_set_lead(lead_person());
}

// Once a frame while Kirby i is going down.
void update_down(uint8_t* rdram, recomp_context* ctx, int i) {
    Down& d = g.k[i].down;
    if (i == 0) {
        // the lead: a Kirby playing on takes slot 0; the one going down is a partner now
        int on = 0;  // one that is not flying first
        for_partners([&](int o) {
            if (on == 0 && playing(rdram, o) && !held(o) && !g.k[o].ret.active) on = o;
        });
        if (on == 0) on = first_playing(rdram, true);
        if (on != 0 && !g.final_down) {
            swap_roles(rdram, on);
        } else {
            g.final_down = true;  // no one to play on after all: the death runs whole
        }
        return;
    }
    if (!alive(rdram, i) || word(rdram, kGObjOf + 4 * kSlotOf[i]) != d.gobj) {
        d = {};  // the room went, and the Kirby with it
        g.k[i].active = false;
    } else if (d.done && (!d.anim || ++d.shown >= kDownShown)) {
        if (d.anim) puff_out(rdram, ctx, i);
        const int person = g.k[i].person;
        despawn(rdram, ctx, i, "down; START to come back");
        if (person >= 0) g.people[person].cooldown = 60;
    }
}

// Once all downs are over, after a while: the death music's time is over
// (the level's song carries on by itself when it ends, see "music").
void update_song(uint8_t* rdram, recomp_context* ctx) {
    if (!g.song_pending || any_down()) return;
    if (g.final_down) {
        g.song_pending = false;
        return;
    }
    if (++g.song_wait < kSongBackAfter) return;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: downs over (song %u, now %u)\n", g.song, word(rdram, kSongNow));
        fflush(stdout);
    }
    g.song_pending = false;
    g.song_wait = 0;
}

// A pit for the lead while partner i plays on: one health and back to it.
void lead_to_partner(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    if (!node_ok(rdram, word(rdram, kRailNode + 4 * slot))) return;
    for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, slot, 0);
    for (uint32_t a : kVelocities) word(rdram, a) = 0;
    get_bytes(rdram, i, kPositionState, kPositionStateSize, kPositionState);
}

// A boss's health for `players` playing Kirbys: its own, and
// coop_boss_scale percent of it more for each after the first.
// Miracle Matter (ovl16) counts the hits each of its seven elements can
// still take, besides its health: 3, 3, 3, 3, 3, 3 and 2, the 20 of its
// health. An element without any is gone, and with the last one the fight
// ends, whatever the health. fresh_elements() tells it by them;
// scale_elements() returns what is left in all.
constexpr uint32_t kElementHits = 0x801F0120, kElements = 7;
bool fresh_elements(uint8_t* rdram) {
    for (uint32_t i = 0; i < kElements; i++) {
        if (word(rdram, kElementHits + 4 * i) != (i == kElements - 1 ? 2u : 3u)) return false;
    }
    return true;
}
float scale_elements(uint8_t* rdram, float factor) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < kElements; i++) {
        uint32_t& hits = word(rdram, kElementHits + 4 * i);
        hits = static_cast<uint32_t>(std::round(static_cast<float>(hits) * factor));
        sum += hits;
    }
    return static_cast<float>(sum);
}

float boss_health_factor(int players) {
    return 1.0f + static_cast<float>(halberd::settings().coop_boss_scale) / 100.0f * static_cast<float>(std::max(0, players - 1));
}

// ---------------------------------------------------------------- friendly fire
//
// [enhancements] coop_friendly_fire: a Kirby's copy-ability attacks (its
// shots and effects, and the drill's body) hurt the other Kirbys as an
// enemy's touch would. Not the inhale, the air puff, the jump's hit or a
// spat star (an enemy let out of Kirby's mouth: its entry is the enemy's,
// from ovl7), nor Kirby's own body (gKirbyState.unk15C, armoured or not).
// A Kirby spat or thrown by another does ("gulp": flying_kirby_hits).
//
// The game tests hits from the enemy's side only: in its turn an enemy
// puts its shapes in the enemy list (func_80111C88) and tests them against
// the player lists (func_80110B00 shots, func_80110FD4 effects,
// func_80110150 bodies); a player body it touches is hurt by func_801105E8
// (attacker, body, contact). Here, once a frame before the lists are
// cleared (they still hold the frame just run), each attack of one Kirby
// is tested against every other Kirby's body with the game's own test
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

// The place of the Kirby in slot `slot` (0 the lead); 0 for any other slot.
int place_of_slot(uint32_t slot) {
    return slot == 0 ? 0 : partner_of_slot(slot);
}

// Whether the Kirby in slot `d` cannot be hurt now (func_801103C4, as
// coop_around_hurt asks it), in its place.
bool cannot_hurt(uint8_t* rdram, recomp_context* ctx, uint32_t d) {
    const int i = place_of_slot(d);
    if (i != 0) enter(rdram, i, false);
    const bool guarded = !(word_float(rdram, kKirbyHp) > 0.0f) || byte_at(rdram, kKirbyAction) == kBumpedAction ||
                         (g_kirby_guarded != nullptr && call(rdram, ctx, g_kirby_guarded, 0) != 0);
    if (i != 0) leave(rdram);
    return guarded;
}

// Once a frame (coop_frame, before func_801114E0 clears the lists).
void friendly_fire(uint8_t* rdram, recomp_context* ctx) {
    if (!halberd::settings().coop_friendly_fire || g_overlap == nullptr || g_hurt == nullptr) return;
    if (first_playing(rdram) == 0 || any_down() || g.pose || word(rdram, kLevelEndKindAt) != 1) return;
    uint32_t kirbies[kPlayers];  // every playing Kirby's slot (not one flying back)
    size_t n = 0;
    kirbies[n++] = 0;
    for_partners([&](int i) {
        if (playing(rdram, i) && !g.k[i].ret.active) kirbies[n++] = kSlotOf[i];
    });
    if (n < 2) return;
    const uint32_t bodies = std::min<uint32_t>(word(rdram, kBodies.count), kBodies.capacity);
    for (size_t di = 0; di < n; di++) {
        const uint32_t d = kirbies[di];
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
                if (a == kSlots || a == d || !ability_attack(rdram, l, i) || (word(rdram, e + 0x10) & 0x40000000u) != 0 ||
                    ride_pair(place_of_slot(a), place_of_slot(d))) {  // (not a rider and its carrier: "ride")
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
                const float before = health(rdram, place_of_slot(d));
                const uint32_t saved_current = word(rdram, kOmCurrentObj);
                word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * a);
                word(rdram, kHitResult + 4 * d) = 0;
                call(rdram, ctx, g_hurt, kFfAttack, body, kFfContact);
                word(rdram, kOmCurrentObj) = saved_current;
                if (g_trace && word(rdram, kHitResult + 4 * d) != 0) {
                    fprintf(stdout, "[halberd] co-op trace: friendly fire: slot %02X's %s %08X (by %02X) hits %02X: result %X, health %.0f -> %.0f\n",
                            owner, l == 0 ? "body" : l == 1 ? "shot" : "effect", g_hit_from[l][i], a, d,
                            word(rdram, kHitResult + 4 * d), before, health(rdram, place_of_slot(d)));
                    fflush(stdout);
                }
            }
        }
    }
}

// ---------------------------------------------------------------- gulp
//
// A Kirby inhaling with another in front of it catches it as it would an
// enemy: the other is pulled into its mouth and held there (left out of
// the object manager, its controller with it), and the game's own star
// for no power (func_801BBFE4_ovl7, the "dump star", power 0) stands in
// for it in the mouth (process func_801A9618_ovl7, as when Kirby takes its
// ability out, func_80174504_ovl3). The holder's inhale ends on it
// (numberInhaling / numberInhaled, func_80172AE4_ovl3), so from there on it
// is the game's own mouthful:
//   - B spits it (func_80173CB4_ovl3, unkD 6): the star flies as any spit
//     star (func_801AA914_ovl7) and hurts what it hits; the one inside
//     flies in its place (the star not drawn) and comes out where it
//     stops, one health less if it hit an enemy (the star's hit word
//     D_800E83E0, which func_80110E94 sets for a player shot that hit; a
//     wall sets 1).
//   - Down swallows it (func_80170794_ovl3): the gulp adds gKirbyState.unk84
//     to the holder's health (func_801708A0_ovl3), which holds the health
//     the gulp gives, and unkD 7 ends the star. The other loses one health
//     and comes back out hurt; at its last health, or with friendly fire
//     on, the gulp gives all its health and it goes down (START brings it
//     back).
//   - Its power goes with it into a swallow: it is recorded as an inhaled
//     enemy's (firstInhale, func_801A9268_ovl7), so the inhale's end makes
//     it the mouthful's (currentInhale, func_8011E1E8) and the swallow gives
//     it (func_8011E190: the ability, its sound and the HUD's); the one
//     swallowed loses it. The star stays the one for no power, so a spit is
//     as before and the one spat keeps its power (the record is taken back,
//     with the health).
//   - Anything else that ends the star lets the other out by the holder.
// Pulled in and flying it plays the heavy hit's animations (victim_anim);
// out, it falls and lands.
// The one held is a partner: a lead caught is made the partner first
// (swap_roles). A partner holding another holds it in its own place: the
// star is made in its window (so it is the holder's, and runs as its), and
// the holder's state is its copy of the player globals. One Gulp per
// partner held (Kirby::gulp); a Kirby holds one at most.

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
constexpr float kGulpNearest = 6.0f;   // nearer than this (on top of each other) is not in front
constexpr int kGulpWait = 8;           // inhale frames the game's own catch gets first
constexpr float kGulpSide = 40.0f, kGulpBelow = 30.0f, kGulpAbove = 40.0f;
constexpr int kPullFrames = 12;
// What the one held plays: the heavy hit's (func_80174C10_ovl3, damageType
// >= 2), knocked up while it is pulled in, tumbling over while it flies.
constexpr uint32_t kPulledAnim = 0x20067, kTumbleAnim = 0x20069;
constexpr uint32_t kAnimFlags = 0x800DD8D0;   // D_800DD8D0, per slot
constexpr uint32_t kAnimEnded = 0xC0000000u;  // its animation ended (func_800AF27C waits on it)
constexpr float kTumbleDrop = 12.0f;  // its feet below the star's middle
// The star standing in for it is never drawn (the dump star is drawn as a
// star block): held up over the holder's head (func_80174504_ovl3 with
// something in the mouth: the star held, func_801A9930_ovl7) the one held
// shows there, struggling (the heavy hit's knocked-up pose, again and
// again); once out, a star still about goes quietly (func_801AC33C_ovl7, as
// a thrown star combined goes), so none is left lying or flying.
// Held up, its feet this far below the star's middle: on the holder's
// raised arms (the star sits about 58 above the holder's feet, scale 0.85;
// a Kirby is about 28 tall, kRideHeight).
constexpr float kHeldDrop = 28.0f;
constexpr uint32_t kStarUpdate = 0x800DF150;  // D_800DF150, per slot: an object's update ("power stars": kUpdateOf)
constexpr uint32_t kStarHeldUp = 0x801A9930;  // func_801A9930_ovl7: a thing held up
constexpr uint32_t kStarQuiet = 0x801AC33C;   // func_801AC33C_ovl7 (a process): it goes without a burst
constexpr uint32_t kDObjAngleX = 0x30, kDObjAngleY = 0x34;
constexpr uint8_t kFallAction = 6;  // func_8016EF5C_ovl3, Kirby in the air
constexpr uint8_t kLongFallAction = 8;  // in the air a long way (4-2's start)
constexpr int kFlyMost = 150;  // a star that never ends lets its passenger out anyway
enum class Out { kByHolder, kAtStar, kWhereCaught };
constexpr uint32_t kRailNodes[4] = {0x800E5F90, 0x800E6150, 0x800E6BD0, 0x800E6D90};

recomp_func_t* g_dump_star = nullptr;     // func_801BBFE4_ovl7(power)
recomp_func_t* g_assign_process = nullptr;  // assign_new_process_entry(process, function)
recomp_func_t* g_anim_set = nullptr;      // func_800A9F98(anim, time): omCurrentObj's animation
recomp_func_t* g_anim_step = nullptr;     // animUpdateModelTreeAnimation(gobj): a frame of it
constexpr uint32_t kFirstCombined = 8, kLastCombined = 0x23;  // powers from 8 up are two combined

// Bytes of Kirby i's player globals (big-endian): the lead's in place, a
// partner's in its copy.
uint8_t* global_byte(uint8_t* rdram, int i, uint32_t address) {
    if (i == 0) return &byte_at(rdram, address);
    const long at = globals_at(address, 1);
    return at < 0 || g.k[i].globals.empty() ? nullptr : &g.k[i].globals[at];
}
uint32_t ks_get(uint8_t* rdram, int i, uint32_t address, int n) {
    uint32_t v = 0;
    for (int b = 0; b < n; b++) {
        const uint8_t* p = global_byte(rdram, i, address + b);
        v = (v << 8) | (p != nullptr ? *p : 0);
    }
    return v;
}
void ks_set(uint8_t* rdram, int i, uint32_t address, int n, uint32_t v) {
    for (int b = n - 1; b >= 0; b--, v >>= 8) {
        uint8_t* p = global_byte(rdram, i, address + b);
        if (p != nullptr) *p = static_cast<uint8_t>(v);
    }
}
float ks_float(uint8_t* rdram, int i, uint32_t address) {
    const uint32_t b = ks_get(rdram, i, address, 4);
    float f;
    std::memcpy(&f, &b, sizeof(f));
    return f;
}

// ---------------------------------------------------------------- footing
//
// A pit brings a Kirby back by another (lives), as a star. One in the air
// may be over that pit (4-3's gaps, floated across), or on its own way
// back: then it comes back to where that one last stood instead (or to its
// own), so it does not drop straight back in. Each Kirby's footing is kept
// every kFootingFrames standing frames; the older of the last two is used.
constexpr uint32_t kAreaNow = 0x800BE508;  // D_800BE508, the room
constexpr uint8_t kJumpAction = 5, kFloatingAction = 9, kClimbingAction = 10;
constexpr int kFootingFrames = 20;
bool in_air(uint8_t* rdram, int i) {
    const uint8_t a = static_cast<uint8_t>(ks_get(rdram, i, kKirbyAction, 1));
    return a == kJumpAction || a == kFallAction || a == kLongFallAction || a == kFloatingAction;
}
void keep_footing(uint8_t* rdram) {
    for (int i = 0; i < kPlayers; i++) {
        Kirby& k = g.k[i];
        if (i == 0 ? word(rdram, kJobKind) != kKirbyJob : !k.active || k.fresh_windows > 0 || k.globals.empty() || held(i)) continue;
        if (k.ret.active || going_down(i) || in_air(rdram, i) || ks_get(rdram, i, kKirbyAction, 1) == kClimbingAction) continue;
        if (caught_kirby(rdram, i)) continue;  // (held up by an enemy, thrown: not footing)
        if (k.footing[0].area == word(rdram, kAreaNow) && ++k.footing_frames < kFootingFrames) continue;
        k.footing_frames = 0;
        k.footing[1] = k.footing[0];
        Footing& f = k.footing[0];
        f.area = word(rdram, kAreaNow);
        for (size_t r = 0; r < std::size(kRailArrays); r++) f.rail[r] = word(rdram, kRailArrays[r] + 4 * kSlotOf[i]);
        for (uint32_t b = 0; b < kPositionStateSize; b++) f.state[b] = *global_byte(rdram, i, kPositionState + b);
    }
}
void forget_footing() {
    for (Kirby& k : g.k) {
        for (Footing& f : k.footing) f.area = ~0u;
        k.footing_frames = 0;
    }
}
// Kirby i out of a pit: to Kirby `to` (as it is when it lands) if that one
// stands, else to that one's footing or its own.
void pit_flight(uint8_t* rdram, const recomp_context* ctx, int i, int to) {
    if (!in_air(rdram, to) && !g.k[to].ret.active && !going_down(to) && !caught_kirby(rdram, to)) {
        start_flight(rdram, ctx, i, to);
        return;
    }
    for (const int k : {to, i}) {
        for (const int n : {1, 0}) {
            const Footing& f = g.k[k].footing[n];
            if (f.area != word(rdram, kAreaNow)) continue;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d out of a pit: to where player %d stood\n",
                        std::max(0, g.k[i].person) + 1, std::max(0, g.k[k].person) + 1);
                fflush(stdout);
            }
            start_flight(rdram, ctx, i, -1, false, f.rail, f.state.data());
            return;
        }
    }
    start_flight(rdram, ctx, i, to);
}
// The health holder h's gulp would give, less what the one held brought;
// and its power, recorded for a swallow (the one held was all its inhale
// caught, gulp_power): not given.
constexpr uint32_t kKsInhales = 0x8012E854;   // currentInhale, firstInhale, secondInhale
void take_back_gulp_health(uint8_t* rdram, int h, const Gulp& u) {
    ks_set(rdram, h, kKsSwallowHp, 4, float_bits(std::max(0.0f, ks_float(rdram, h, kKsSwallowHp) - u.hp)));
    if (u.power != 0) {
        for (uint32_t k = 0; k < 3; k++) ks_set(rdram, h, kKsInhales + 4 * k, 4, 0);
    }
}

// Kirby i's mouth emptied as func_8011C87C empties it, with the counts and
// the health a gulp would give. What is in the mouth is kept between rooms
// (unk4, inhaledEntityData): a new room's plyInit makes it again
// (func_8011CCB8, plyInitCatchOver; for the dump star, kind 6: a block).
constexpr uint32_t kKsHolding = 0x8012E86C;   // isHoldingEntity
constexpr uint32_t kHeldThings = 0x800D6F18;  // D_800D6F18[2] (0x10 each)
void gulp_clear_mouth(uint8_t* rdram, int i) {
    ks_set(rdram, i, kKsMouth, 1, 0);
    ks_set(rdram, i, kKsInhaledData, 4, 0);
    ks_set(rdram, i, kKsHolding, 4, 0);
    for (uint32_t k = 0; k < 3; k++) ks_set(rdram, i, kKsInhales + 4 * k, 4, 0);
    for (uint32_t k = 0; k < 8; k++) ks_set(rdram, i, kHeldThings + 4 * k, 4, 0);
    ks_set(rdram, i, kNumberInhaling, 4, 0);  // (and numberInhaled)
    ks_set(rdram, i, kKsSwallowHp, 4, 0);
}

// A Kirby holding a partner went into a door (coop_around_door, in its own
// turn, its globals in place): it goes in with its mouth empty, and the one
// it held comes out by it (update_gulp) before the room goes, so neither
// comes into the next room inside a block.
uint32_t g_gulp_door = 0;  // that Kirby's GObj
void gulp_door(uint8_t* rdram) {
    const int i = g.swapped ? g.in : 0;
    for (int v = 1; v < kPlayers; v++) {
        const Gulp& u = g.k[v].gulp;
        if (u.phase == Gulp::kNone || u.holder != i) continue;
        if (u.phase == Gulp::kMouth) gulp_clear_mouth(rdram, 0);
        g_gulp_door = word(rdram, kOmCurrentObj);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: gulp: the holder goes into a door (mouth emptied)\n");
            fflush(stdout);
        }
    }
}

uint32_t victim_dobj(uint8_t* rdram, int v) {
    const uint32_t gobj = g.k[v].gulp.victim_gobj;
    return gobj != 0 ? word(rdram, gobj + kGObjDObj) : 0;
}
void set_victim_scale(uint8_t* rdram, int v, const float s[3]) {
    const uint32_t d = victim_dobj(rdram, v);
    for (int k = 0; d != 0 && k < 3; k++) word(rdram, d + kDObjScale + 4 * k) = float_bits(s[k]);
}

// A Kirby inhaling with nothing in its mouth or on the way to it.
bool gulp_inhaling(uint8_t* rdram, int i) {
    return ks_get(rdram, i, kKirbyAction, 1) == kInhaleAction && ks_get(rdram, i, kKsInhaling, 1) != 0 &&
           ks_get(rdram, i, kKsDone, 4) == 0 && ks_get(rdram, i, kKsMouth, 1) == 0 &&
           ks_get(rdram, i, kNumberInhaling, 4) == 0 && ks_get(rdram, i, kKsScripted, 1) == 0 &&
           ks_get(rdram, i, kKsFood, 1) == 0 && ks_get(rdram, i, kKsAbility, 4) == 0;
}

// Not one inhaling with something on its way to its mouth. (The counts
// are only kept during an inhale: the inhale clears them as it starts, the
// gulp and the spit leave numberInhaling as it was, so a Kirby that has
// inhaled anything kept a count until it inhaled again.)
bool gulp_catchable(uint8_t* rdram, int i) {
    if (riding(i)) return false;  // on another's head ("ride")
    const uint8_t action = static_cast<uint8_t>(ks_get(rdram, i, kKirbyAction, 1));
    const uint32_t counts = ks_get(rdram, i, kNumberInhaling, 4);
    const bool pulling = action == kInhaleAction && (counts >> 16) != (counts & 0xFFFF);
    return health(rdram, i) > 0.0f && std::find(std::begin(kNotCaught), std::end(kNotCaught), action) == std::end(kNotCaught) &&
           word(rdram, kGuarded + 4 * kSlotOf[i]) == 0 && ks_get(rdram, i, kKsScripted, 1) == 0 &&
           ks_get(rdram, i, kKsScene, 4) == 0 && !pulling;
}

// Whether `to` is in the inhale of `from` (slots).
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
    return std::isfinite(along + side + dy) && along > kGulpNearest && along < kGulpReach && side < kGulpSide &&
           dy > -kGulpBelow && dy < kGulpAbove;
}

void gulp_mouth(uint8_t* rdram, int h, float out[3]) {
    const uint32_t slot = kSlotOf[h];
    const float th = word_float(rdram, kHeading + 4 * slot);
    out[0] = word_float(rdram, kPosX + 4 * slot) + 8.0f * std::sin(th);
    out[1] = word_float(rdram, kPosY + 4 * slot) + 10.0f;
    out[2] = word_float(rdram, kPosZ + 4 * slot) + 8.0f * std::cos(th);
}

void gulp_victim_at(uint8_t* rdram, int v, const float p[3], bool model) {
    const uint32_t slot = kSlotOf[v];
    for (int k = 0; k < 3; k++) {
        word(rdram, kPosOf[k] + 4 * slot) = float_bits(p[k]);
        word(rdram, (k == 0 ? kCurPosX : k == 1 ? kCurPosY : kCurPosZ) + 4 * slot) = float_bits(p[k]);
    }
    const uint32_t d = victim_dobj(rdram, v);
    if (model && d != 0) {
        word(rdram, d + kDObjPosX) = float_bits(p[0]);
        word(rdram, d + kDObjPosY) = float_bits(p[1]);
        word(rdram, d + kDObjPosZ) = float_bits(p[2]);
    }
}

void gulp_show_shadow(uint8_t* rdram, int v, bool shown) {
    const uint32_t shadow = get_word(v, kShadow);
    if (shadow != 0) {
        uint8_t& f = byte_at(rdram, shadow + kShadowFlags);
        f = shown ? f & ~1u : f | 1u;
    }
}

// An object drawn or not (GObj flags bit 0, as func_800AFBB4 sets it); for
// the one held, not its shadow, which stays where it was.
void gulp_show_model(uint8_t* rdram, uint32_t gobj, bool shown) {
    if (gobj != 0) word(rdram, gobj + kGObjFlags) = shown ? word(rdram, gobj + kGObjFlags) & ~1u : word(rdram, gobj + kGObjFlags) | 1u;
}

// Kirby has three bodies with their own joints (D_80196D48_ovl3: standing,
// inhaling, its mouth full), and an animation belongs to one of them:
// played on another, it runs past its commands. The current object gets
// body `model`, where it is and as big as it is, if it has another.
constexpr uint32_t kBodyOf = 0x800E02D0;  // D_800E02D0, per slot
constexpr uint32_t kBodies3[3] = {0x20007, 0x20009, 0x20007};  // D_80196D48_ovl3, by gKirbyState.unk4 (the mouth)
extern recomp_func_t* g_model_set;  // ("ride")
bool body_set(uint8_t* rdram, const recomp_context* ctx, uint32_t slot, uint32_t gobj, uint32_t model) {
    if (word(rdram, kBodyOf + 4 * slot) == model) return true;
    if (g_model_set == nullptr) return false;
    constexpr uint32_t kFrom = 0x1C, kTo = 0x4C;  // the root's place, turn and size
    uint32_t kept[(kTo - kFrom) / 4];
    uint32_t d = word(rdram, gobj + kGObjDObj);
    for (uint32_t k = 0; k < std::size(kept); k++) kept[k] = word(rdram, d + kFrom + 4 * k);
    call(rdram, ctx, g_model_set, model);
    d = word(rdram, gobj + kGObjDObj);
    if (d == 0) return false;
    for (const uint32_t at : {kDObjPosX, kDObjPosY, kDObjPosZ, kDObjAngleX, kDObjAngleY, kDObjScale, kDObjScale + 4, kDObjScale + 8}) {
        word(rdram, d + at) = kept[(at - kFrom) / 4];
    }
    return true;
}

// Partner v (in its place) has the body its mouth calls for again, after victim_anim.
void own_body(uint8_t* rdram, const recomp_context* ctx, uint32_t gobj) {
    if (gobj == 0 || word(rdram, gobj + kGObjDObj) == 0) return;
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = gobj;
    body_set(rdram, ctx, 0, gobj, kBodies3[std::min<uint32_t>(byte_at(rdram, kKsMouth), 2)]);
    word(rdram, kOmCurrentObj) = saved;
}

// Partner v's model plays `anim` (and its face's, anim + 1), as Kirby's
// own action would (func_801230E8), again each time it ends; moved on a
// frame (process 2's animUpdateModelTreeAnimation, which does not run while
// it is held). In its place, its object current. Turned `yaw`.
void victim_anim(uint8_t* rdram, const recomp_context* ctx, int v, uint32_t anim, float yaw) {
    Gulp& u = g.k[v].gulp;
    const uint32_t gobj = u.victim_gobj;
    if (g_anim_set == nullptr || g_anim_step == nullptr || gobj == 0 || word(rdram, gobj + kGObjDObj) == 0) return;
    enter(rdram, v, false);
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = gobj;
    uint32_t& done = word(rdram, kAnimFlags);  // (slot 0's: its own in its place)
    if (!body_set(rdram, ctx, 0, gobj, kBodies3[0])) {
        word(rdram, kOmCurrentObj) = saved;
        leave(rdram);
        return;
    }
    if (u.anim != anim || (done & kAnimEnded) != 0) {
        call(rdram, ctx, g_anim_set, anim + 1, 0);
        call(rdram, ctx, g_anim_set, anim, 0);
        u.anim = anim;
    }
    done &= ~kAnimEnded;
    call(rdram, ctx, g_anim_step, gobj);
    word(rdram, kOmCurrentObj) = saved;
    leave(rdram);
    word(rdram, word(rdram, gobj + kGObjDObj) + kDObjAngleY) = float_bits(yaw);
}

// The way back to Kirby h from where it faces (the one held faces it).
float facing_back(uint8_t* rdram, int h) {
    const float th = word_float(rdram, kHeading + 4 * kSlotOf[h]);
    return std::isfinite(th) ? th + 3.1415927f : 0.0f;
}

// Partner v to where Kirby h is on the level's path (and its idea of it).
void follow(uint8_t* rdram, int v, int h) {
    if (h == 0) {
        catch_up(rdram, v);
        return;
    }
    if (!node_ok(rdram, word(rdram, kRailNode + 4 * kSlotOf[h]))) {
        catch_up(rdram, v);
        return;
    }
    for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, kSlotOf[h], kSlotOf[v]);
    for (uint32_t a : kVelocities) word(rdram, a + 4 * kSlotOf[v]) = 0;
    for (uint32_t b = 0; b < kPositionStateSize; b++) {
        uint8_t* to = global_byte(rdram, v, kPositionState + b);
        const uint8_t* from = global_byte(rdram, h, kPositionState + b);
        if (to != nullptr && from != nullptr) *to = *from;
    }
    g.k[v].offscreen_frames = g.k[v].far_frames = 0;
}

char person_letter(int i) {
    return static_cast<char>('A' + (g.k[i].person < 0 ? 0 : g.k[i].person));
}

// Partner v starts on its way into Kirby h's mouth.
void gulp_begin(uint8_t* rdram, int h, int v) {
    Gulp& u = g.k[v].gulp;
    const uint32_t slot = kSlotOf[v];
    u = {};
    u.phase = Gulp::kPull;
    u.holder = h;
    u.victim_gobj = g.k[v].gobj;
    // A swallow takes one health and the Kirby comes back out, hurt; with
    // friendly fire, or at its last health, it takes all and the Kirby goes
    // down (the swallow branch of update_held).
    const float hp = health(rdram, v);
    u.hp = halberd::settings().coop_friendly_fire || !(hp > 1.0f) ? hp : 1.0f;
    for (int k = 0; k < 3; k++) u.from[k] = word_float(rdram, kPosOf[k] + 4 * slot);
    const uint32_t d = victim_dobj(rdram, v);
    for (int k = 0; d != 0 && k < 3; k++) u.scale[k] = word_float(rdram, d + kDObjScale + 4 * k);
    for (size_t i = 0; i < std::size(kRailArrays); i++) u.caught_rail[i] = word(rdram, kRailArrays[i] + 4 * slot);
    for (uint32_t i = 0; i < kPositionStateSize; i++) u.caught_state[i] = *global_byte(rdram, v, kPositionState + i);
    gulp_show_shadow(rdram, v, false);
    ks_set(rdram, h, kNumberInhaling, 2, ks_get(rdram, h, kNumberInhaling, 2) + 1);  // on its way, as an enemy
    fprintf(stdout, "[halberd] co-op: player %c inhales player %c\n", person_letter(h), person_letter(v));
    fflush(stdout);
}

// Partner v out of the mouth: by the holder, where the star ended, or
// where it was caught (the pull stopped; the holder fell, and comes back
// by another); hurt (one health) when the star hit an enemy.
bool gulp_star_alive(uint8_t* rdram, const Gulp& u);
bool flying_kirby_hits(uint8_t* rdram, recomp_context* ctx, uint32_t ts, int d);  // ("caught", below)
void gulp_let_out(uint8_t* rdram, recomp_context* ctx, int v, Out where, bool hurt) {
    Gulp& u = g.k[v].gulp;
    const int h = u.holder;
    if (u.star_gobj != 0 && gulp_star_alive(rdram, u) && word(rdram, kStarUpdate + 4 * u.star) != 0 && g_assign_process != nullptr) {
        // the star standing in for it, still about (stopped, dropped, held
        // up, or in a mouth the gulp no longer fills): gone, unseen
        gulp_show_model(rdram, u.star_gobj, false);
        word(rdram, kStarUpdate + 4 * u.star) = 0;
        call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * u.star), kStarQuiet);
        if (u.phase == Gulp::kMouth && ks_get(rdram, h, kKsMouth, 1) != 0) gulp_clear_mouth(rdram, h);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: gulp: the star standing in goes (slot %u)\n", u.star);
            fflush(stdout);
        }
    }
    const uint32_t vs = kSlotOf[v], hs = kSlotOf[h];
    const bool at_star = where == Out::kAtStar;
    follow(rdram, v, h);  // the holder's place and its idea of it
    // Where it was caught, far from its holder (gone into a pit or down):
    // it flies there from the mouth as a star (start_flight, below).
    float caught_d2 = 0.0f;
    for (int k = 0; k < 3; k++) caught_d2 += (u.from[k] - word_float(rdram, kPosOf[k] + 4 * vs)) * (u.from[k] - word_float(rdram, kPosOf[k] + 4 * vs));
    const bool fly_back = where == Out::kWhereCaught && caught_d2 >= kFlyNear * kFlyNear;
    if (where == Out::kWhereCaught && !fly_back) {
        for (size_t i = 0; i < std::size(kRailArrays); i++) word(rdram, kRailArrays[i] + 4 * vs) = u.caught_rail[i];
        for (uint32_t i = 0; i < kPositionStateSize; i++) *global_byte(rdram, v, kPositionState + i) = u.caught_state[i];
        gulp_victim_at(rdram, v, u.from, true);
    }
    if (at_star) {
        float d[3];
        const float p[3] = {u.at[0], u.at[1] - kStarRise, u.at[2]};
        for (int k = 0; k < 3; k++) d[k] = p[k] - word_float(rdram, kPosOf[k] + 4 * hs);
        for (int i = 0; i < 4; i++) word(rdram, kRailNodes[i] + 4 * vs) = u.rail[i];
        gulp_victim_at(rdram, v, p, true);
        word(rdram, kFacing + 4 * vs) = float_bits(u.facing);
        // its idea of where it is, moved as far (gPositionState: feet and head,
        // their ground x/z, their heights)
        auto shift = [&](uint32_t off, float by) {
            const uint32_t a = kPositionState + off;
            ks_set(rdram, v, a, 4, float_bits(ks_float(rdram, v, a) + by));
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
    set_victim_scale(rdram, v, u.scale);
    show_partner(rdram, v, true);
    if (hurt && g_change_hp != nullptr) {
        // As the game hurts Kirby (func_801105E8): its health, the hurt
        // action (or out of health, the death), knocked back from the enemy.
        enter(rdram, v);
        if (u.anim != 0) own_body(rdram, ctx, u.victim_gobj);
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
    } else if (u.anim != 0 && !g.pose) {
        // Out of the tumble as Kirby comes out of the air: it falls
        // (set_kirby_action_1(6, 6)), and lands as it does from a jump.
        enter(rdram, v);
        own_body(rdram, ctx, u.victim_gobj);
        byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
        word(rdram, kKsActionChange) = kFallAction;
        byte_at(rdram, kKirbyAction) = kFallAction;
        leave(rdram);
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: gulp: partner out %s (x %.1f y %.1f)%s, health %.1f, power %u\n",
                at_star ? "where the star ended" : where == Out::kByHolder ? (h == 0 ? "by the lead" : "by its holder")
                                                                           : "where it was caught",
                word_float(rdram, kPosX + 4 * vs), word_float(rdram, kPosY + 4 * vs), hurt ? ", hurt" : "", health(rdram, v),
                ks_get(rdram, v, kKsAbility, 4));
        fflush(stdout);
    }
    if (fly_back) start_flight(rdram, ctx, v, -1, false, u.caught_rail, u.caught_state.data());
    u = {};
}

// The dump star (power 0) in Kirby h's mouth, as func_80174504_ovl3 makes
// one: the holder current (a partner in its window), the star's catch
// argument 1, its process the mouth's.
int32_t gulp_mouth_star(uint8_t* rdram, recomp_context* ctx, int h) {
    if (g_dump_star == nullptr || g_assign_process == nullptr) return -1;
    if (h != 0) enter(rdram, h, false);
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);
    int32_t star = call(rdram, ctx, g_dump_star, 0);
    if (star > 0 && static_cast<uint32_t>(star) < kSlots && word(rdram, kJobKind + 4 * star) == kStarJob) {
        word(rdram, kCatchArg + 4 * star) = 1;
        call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * star), kInMouth);
        gulp_show_model(rdram, word(rdram, kGObjOf + 4 * star), false);  // (never drawn: coop_around_show)
    } else {
        star = -1;
    }
    word(rdram, kOmCurrentObj) = saved;
    if (h != 0) leave(rdram);
    return star;
}

// The power partner v brings to Kirby h's mouth: its own, when it is the
// only thing this inhale caught (else, as before, none: the inhale's end
// would mix it with the other's into a star of its own).
uint32_t gulp_power(uint8_t* rdram, int h, int v) {
    const uint32_t power = ks_get(rdram, v, kKsAbility, 4);
    const bool alone = ks_get(rdram, h, kNumberInhaling, 2) == 1 && ks_get(rdram, h, kKsNumberInhaled, 2) == 0;
    return alone && power <= kLastCombined ? power : 0;
}

// Kirby h's inhale took `power` in, as func_801A9268_ovl7 records an
// enemy's: the inhale's end makes currentInhale of the two
// (func_8011E1E8(secondInhale, firstInhale)).
void gulp_record_power(uint8_t* rdram, int h, uint32_t power) {
    const uint32_t first = kKsInhales + 4, second = kKsInhales + 8;
    const int32_t was = static_cast<int32_t>(ks_get(rdram, h, first, 4));
    if (was == 0) {
        ks_set(rdram, h, first, 4, power);
    } else if (ks_get(rdram, h, second, 4) == 0) {
        ks_set(rdram, h, second, 4, power);
    } else if (was < static_cast<int32_t>(kFirstCombined) && power >= kFirstCombined) {
        ks_set(rdram, h, first, 4, power);
    }
}

// Partner v's power taken (swallowed with it): its ability, the one it
// would take along (D_800D6E54) and its HUD panel's (D_800D6E90).
void gulp_take_power(uint8_t* rdram, int v) {
    for (uint32_t a : {kKsAbility, kKirbyHp + 4, kHudPower}) ks_set(rdram, v, a, 4, 0);
}

// A pull that stopped: no longer on its way to Kirby h's mouth.
void gulp_pull_undo(uint8_t* rdram, int h) {
    const uint32_t inhaling = ks_get(rdram, h, kNumberInhaling, 2), inhaled = ks_get(rdram, h, kKsNumberInhaled, 2);
    if (static_cast<int16_t>(inhaled) < static_cast<int16_t>(inhaling)) ks_set(rdram, h, kNumberInhaling, 2, inhaling - 1);
}

// The star's hit word says it hit an enemy: func_80110E94 writes (the
// enemy's class << 16) + 2 for a player shot that hit one, 6 for one that
// glanced off. A wall it flies into is 1 (func_80199A38_ovl7, the turn an
// enemy makes at a wall), another star 0x12 (func_801A0244_ovl7).
bool star_hit_enemy(uint32_t hit) {
    return (hit & 0xFFFF) == 2 || hit == 6;
}

bool gulp_star_alive(uint8_t* rdram, const Gulp& u) {
    return u.star < kSlots && word(rdram, kJobKind + 4 * u.star) == kStarJob && word(rdram, kGObjOf + 4 * u.star) == u.star_gobj;
}

// Kirby h's pit this frame (it comes back by another).
bool holder_fell(int h) {
    return h == 0 ? g.lead_fell : g.k[h].fell;
}

// One held partner's frame.
void update_held(uint8_t* rdram, recomp_context* ctx, int v) {
    Gulp& u = g.k[v].gulp;
    const int h = u.holder;
    if (u.phase != Gulp::kFlying && (holder_fell(h) || g.pose)) {
        // The holder fell (it comes back by another) or holds up a crystal.
        if (u.phase == Gulp::kMouth) {
            take_back_gulp_health(rdram, h, u);
        } else {
            gulp_pull_undo(rdram, h);
        }
        gulp_let_out(rdram, ctx, v, holder_fell(h) ? Out::kWhereCaught : Out::kByHolder, false);
        return;
    }
    switch (u.phase) {
        case Gulp::kNone:
            return;
        case Gulp::kPull: {
            // Pulled to the holder's mouth, shrinking, as an enemy is; in once there.
            const bool inhaling = ks_get(rdram, h, kKirbyAction, 1) == kInhaleAction && ks_get(rdram, h, kKsInhaling, 1) != 0 &&
                                  ks_get(rdram, h, kKsMouth, 1) == 0 && !going_down(h);
            int32_t star = -1;
            if (inhaling && ++u.frames >= kPullFrames) {
                u.power = gulp_power(rdram, h, v);
                star = gulp_mouth_star(rdram, ctx, h);
            }
            if (!inhaling || (u.frames >= kPullFrames && star <= 0)) {
                gulp_pull_undo(rdram, h);
                if (g_trace) fprintf(stdout, "[halberd] co-op trace: gulp: the pull stopped (star %d)\n", star);
                gulp_let_out(rdram, ctx, v, Out::kWhereCaught, false);
                return;
            }
            if (u.frames < kPullFrames) {
                const float t = static_cast<float>(u.frames) / kPullFrames, e = t * t * (3.0f - 2.0f * t);
                float to[3], p[3], s[3];
                gulp_mouth(rdram, h, to);
                for (int k = 0; k < 3; k++) {
                    p[k] = u.from[k] + (to[k] - u.from[k]) * e;
                    s[k] = u.scale[k] * (1.0f - 0.8f * e);
                }
                gulp_victim_at(rdram, v, p, true);
                set_victim_scale(rdram, v, s);
                victim_anim(rdram, ctx, v, kPulledAnim, facing_back(rdram, h));
                return;
            }
            // In: the holder's inhale ends on the star (its mouth full), and
            // swallowing gives the partner's health and power.
            u.star = static_cast<uint32_t>(star);
            u.star_gobj = word(rdram, kGObjOf + 4 * u.star);
            ks_set(rdram, h, kKsNumberInhaled, 2, ks_get(rdram, h, kKsNumberInhaled, 2) + 1);
            ks_set(rdram, h, kKsSwallowHp, 4, float_bits(ks_float(rdram, h, kKsSwallowHp) + u.hp));
            ks_set(rdram, h, kKsInhaledData, 4, 0);
            gulp_record_power(rdram, h, u.power);
            show_partner(rdram, v, false);
            set_victim_scale(rdram, v, u.scale);
            follow(rdram, v, h);
            u.phase = Gulp::kMouth;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: gulp: in the mouth (star slot %u, health %.1f, power %u to give)\n", u.star,
                        u.hp, u.power);
                fflush(stdout);
            }
            return;
        }
        case Gulp::kMouth: {
            if (going_down(h)) {  // the holder going down lets it out (where it was caught, from a pit)
                gulp_let_out(rdram, ctx, v, g.k[h].down.anim ? Out::kByHolder : Out::kWhereCaught, false);
                return;
            }
            follow(rdram, v, h);
            const bool alive = gulp_star_alive(rdram, u);
            const int8_t mouthful = static_cast<int8_t>(ks_get(rdram, h, kKsMouthful, 1));
            u.swallowing = ks_get(rdram, h, kKirbyAction, 1) == kSwallowAction || mouthful == 7;
            if (!alive) {
                if (!u.swallowing) {
                    take_back_gulp_health(rdram, h, u);
                    gulp_let_out(rdram, ctx, v, Out::kByHolder, false);
                    return;
                }
                // Swallowed: the holder has its health (all of it, or one)
                // and power (the gulp); the partner loses its power and goes
                // down, or comes back out by the holder hurt (one health, the
                // game's own hurt and knockback, as from a spit into an enemy).
                if (u.power != 0) gulp_take_power(rdram, v);
                const bool down = halberd::settings().coop_friendly_fire || !(health(rdram, v) > 1.0f);
                // The health gained from a swallow isn't shared: without this the
                // share code would hand it back to the swallowed player.
                g.k[h].hp_seen = can_share(rdram, h) ? health(rdram, h) : -1.0f;
                const uint32_t power = ks_get(rdram, h, kKsAbility, 4);
                if (power != 0) {
                    fprintf(stdout, "[halberd] co-op: player %c swallowed player %c (health now %.1f, power %u)\n", person_letter(h),
                            person_letter(v), health(rdram, h), power);
                } else {
                    fprintf(stdout, "[halberd] co-op: player %c swallowed player %c (health now %.1f)\n", person_letter(h),
                            person_letter(v), health(rdram, h));
                }
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: gulp: it brought power %u; the swallower's now %u, its own %u\n", u.power,
                            power, ks_get(rdram, v, kKsAbility, 4));
                }
                fflush(stdout);
                if (!down) {
                    fprintf(stdout, "[halberd] co-op: player %c comes back out, hurt\n", person_letter(v));
                    fflush(stdout);
                    u.facing = word_float(rdram, kFacing + 4 * kSlotOf[h]) < 0.0f ? 1.0f : -1.0f;  // (knocked out ahead of the holder)
                    gulp_let_out(rdram, ctx, v, Out::kByHolder, true);
                    return;
                }
                const uint32_t gobj = u.victim_gobj;
                u = {};
                set_partner_health(v, 0.0f);
                begin_down(rdram, ctx, v, gobj, false);
                return;
            }
            // Held up over the holder's head (C, L or R with a mouthful,
            // func_80174504_ovl3): it shows there, struggling, in the star's
            // place. Back in the mouth (down, func_801747F0_ovl3) it is hidden
            // again, and its power recorded again for a swallow (putting the
            // star back makes currentInhale the star's own, none:
            // func_801A9930_ovl7).
            const uint32_t mouth = ks_get(rdram, h, kKsMouth, 1);
            if (mouth == 2 || word(rdram, kStarUpdate + 4 * u.star) == kStarHeldUp) {
                gulp_show_model(rdram, u.star_gobj, false);
                float p[3];
                for (int k = 0; k < 3; k++) p[k] = word_float(rdram, kPosOf[k] + 4 * u.star);
                p[1] -= kHeldDrop;
                gulp_victim_at(rdram, v, p, true);
                const float th = word_float(rdram, kHeading + 4 * kSlotOf[h]);
                victim_anim(rdram, ctx, v, kPulledAnim, std::isfinite(th) ? th : 0.0f);
                gulp_show_model(rdram, u.victim_gobj, true);
                if (!u.up && g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: gulp: held up (star slot %u)\n", u.star);
                    fflush(stdout);
                }
                u.up = true;
            } else if (u.up && mouth == 1) {
                gulp_show_model(rdram, u.victim_gobj, false);
                u.up = false;
                if (u.power != 0 && ks_get(rdram, h, kKsInhales, 4) == 0) ks_set(rdram, h, kKsInhales, 4, u.power);
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: gulp: back in the mouth\n");
                    fflush(stdout);
                }
            }
            if (mouth == 0 && !u.swallowing) {  // spat (or thrown, or put down): it flies
                take_back_gulp_health(rdram, h, u);
                u.up = false;
                u.phase = Gulp::kFlying;
                u.frames = 0;
                for (int k = 0; k < 4; k++) u.rail[k] = word(rdram, kRailNodes[k] + 4 * kSlotOf[h]);  // (until the star is on the path)
                for (int k = 0; k < 3; k++) u.at[k] = word_float(rdram, kPosOf[k] + 4 * kSlotOf[h]);
                u.hit = false;
                // It flies itself, tumbling, in the star's place (the star
                // is not drawn); shown once it is there (kFlying), not
                // where it was caught.
                u.yaw = facing_back(rdram, h);
                set_victim_scale(rdram, v, u.scale);
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: gulp: spat (mouthful %d, star hit word %08X, its power %u)\n", mouthful,
                            word(rdram, kHitWord + 4 * u.star), u.power);
                    fflush(stdout);
                }
            }
            return;
        }
        case Gulp::kFlying: {
            // It flies where the star does, until the star stops (it hit
            // something, or its time is up: it ends where it stands).
            const bool alive = gulp_star_alive(rdram, u);
            bool stopped = !alive;
            if (alive) {
                float at[3], moved = 0.0f;
                for (int k = 0; k < 3; k++) {
                    at[k] = word_float(rdram, kPosOf[k] + 4 * u.star);
                    moved += (at[k] - u.at[k]) * (at[k] - u.at[k]);
                }
                stopped = u.frames > 1 && !(moved > 0.25f);
                // The star may fly off the end of the path (out of a boss's
                // arena): no place for a Kirby. It ends where it was last on it.
                const float along = word_float(rdram, kRailProgress + 4 * u.star);
                if (node_ok(rdram, word(rdram, kRailNode + 4 * u.star)) && along >= 0.0f && along <= 1.0f && std::isfinite(moved)) {
                    for (int i = 0; i < 4; i++) u.rail[i] = word(rdram, kRailNodes[i] + 4 * u.star);
                    for (int k = 0; k < 3; k++) u.at[k] = at[k];
                } else {
                    stopped = true;
                    if (g_trace) {
                        fprintf(stdout, "[halberd] co-op trace: gulp: the star left the path (node %d, %.3f along) at x %.1f\n",
                                static_cast<int32_t>(word(rdram, kRailNode + 4 * u.star)), along, at[0]);
                        fflush(stdout);
                    }
                }
                u.facing = word_float(rdram, kFacing + 4 * u.star) < 0.0f ? -1.0f : 1.0f;
                const uint32_t hit = word(rdram, kHitWord + 4 * u.star);
                if (u.frames > 0 && hit != 0 && !u.hit && !u.stopped) {
                    u.hit = star_hit_enemy(hit);
                    u.stopped = true;
                    if (g_trace) {
                        fprintf(stdout, "[halberd] co-op trace: gulp: the star hit %s (%08X) at x %.1f\n",
                                u.hit ? "an enemy" : "no enemy", hit, u.at[0]);
                        fflush(stdout);
                    }
                }
                gulp_show_model(rdram, u.star_gobj, false);  // (its flight shows it as it starts)
                if (!stopped) {
                    for (int i = 0; i < 4; i++) word(rdram, kRailNodes[i] + 4 * kSlotOf[v]) = u.rail[i];
                    const float p[3] = {u.at[0], u.at[1] - kTumbleDrop, u.at[2]};
                    gulp_victim_at(rdram, v, p, true);  // (the camera leans its way)
                    victim_anim(rdram, ctx, v, kTumbleAnim, u.yaw);
                    gulp_show_model(rdram, u.victim_gobj, true);
                    // [enhancements] coop_friendly_fire: it hurts the other
                    // Kirbys it flies into (not its holder), as a Kirby an
                    // enemy threw does ("caught"), and flies on.
                    if (halberd::settings().coop_friendly_fire && !any_down() && !g.pose) {
                        for (int d = 0; d < kPlayers; d++) {
                            if (d != v && d != h) flying_kirby_hits(rdram, ctx, kSlotOf[v], d);
                        }
                    }
                }
            }
            // A boss's room ends at the picture's sides: past them there may be
            // no floor (5-5), and nothing there expects a Kirby. Out of the
            // picture it does not come down but flies back.
            const bool out = !stopped && u.frames > 1 && boss_room(rdram) && !on_screen(rdram, kSlotOf[v]);
            if (stopped || out || ++u.frames > kFlyMost || going_down(h) || holder_fell(h)) {
                if (alive && !stopped && !out) gulp_show_model(rdram, u.star_gobj, true);  // (it flies on, empty)
                gulp_let_out(rdram, ctx, v, u.frames > 0 ? Out::kAtStar : Out::kByHolder, u.hit);
                if ((out || (boss_room(rdram) && !on_screen(rdram, kSlotOf[v]))) && playing(rdram, v) && !g.k[v].ret.active) {
                    pit_flight(rdram, ctx, v, 0);
                }
            }
            return;
        }
    }
}

// A Kirby free to catch or be caught: the lead, or a partner playing and
// set up; in no gulp either way.
bool gulp_free(uint8_t* rdram, int i) {
    if (held(i) || holding(i) || smooching(rdram, i) || g.k[i].ret.active) return false;
    return i == 0 ? !going_down(0)
                  : playing(rdram, i) && !g.k[i].ret.active && g.k[i].fresh_windows == 0 && !g.k[i].globals.empty();
}

// Once a frame (coop_frame), before a Kirby going down is seen to.
void update_gulp(uint8_t* rdram, recomp_context* ctx) {
    const bool paused = static_cast<int32_t>(word(rdram, kPauseObj)) > 0;
    for_partners([&](int v) {
        Gulp& u = g.k[v].gulp;
        if (u.phase == Gulp::kNone) return;
        const int h = u.holder;
        if (!alive(rdram, v) || g.k[v].gobj != u.victim_gobj) {
            // The partner went (dropped out, a new room): the health it would
            // have given goes too.
            if (u.phase == Gulp::kMouth && (h == 0 || alive(rdram, h))) take_back_gulp_health(rdram, h, u);
            if (g_trace) fprintf(stdout, "[halberd] co-op trace: gulp: over (the partner went)\n");
            u = {};
            return;
        }
        if (h != 0 && !alive(rdram, h)) {  // the holder went (its star with it): out by the lead
            u.holder = 0;
            gulp_let_out(rdram, ctx, v, Out::kByHolder, false);
            return;
        }
        if (g_gulp_door != 0 && g_gulp_door == (h == 0 ? word(rdram, kGObjOf) : g.k[h].gobj) && u.phase != Gulp::kFlying) {
            // its holder went into a door (gulp_door): out by it
            if (u.phase == Gulp::kPull) gulp_pull_undo(rdram, h);
            gulp_let_out(rdram, ctx, v, Out::kByHolder, false);
            return;
        }
        if (!paused) update_held(rdram, ctx, v);
    });
    g_gulp_door = 0;
    if (paused || !any_active() || any_down() || g.song_pending || g.final_down || g.pose || g.lead_back != 0 ||
        g.partner_door != 0 || g.stutter > 0) {
        return;
    }
    // A Kirby inhales another (the lead first); a lead caught is made the
    // partner first. The game's own inhale goes first: a Kirby that has
    // inhaled for kGulpWait frames without anything on its way to the mouth
    // (a star, an enemy) catches the other.
    static int inhaled_for[kPlayers] = {};
    for (int h = 0; h < kPlayers; h++) {
        inhaled_for[h] = gulp_free(rdram, h) && gulp_inhaling(rdram, h) ? inhaled_for[h] + 1 : 0;
    }
    for (int h = 0; h < kPlayers; h++) {
        for (int v = 0; v < kPlayers; v++) {
            if (v == h || inhaled_for[h] < kGulpWait || !gulp_free(rdram, v)) continue;
            if (!gulp_catchable(rdram, v) || !gulp_in_reach(rdram, kSlotOf[h], kSlotOf[v])) {
                continue;
            }
            std::fill(std::begin(inhaled_for), std::end(inhaled_for), 0);
            int holder = h, victim = v;
            if (victim == 0) {
                swap_roles(rdram, holder);
                victim = holder;
                holder = 0;
            }
            gulp_begin(rdram, holder, victim);
            return;
        }
    }
}


// ---------------------------------------------------------------- smooch
//
// The share (see "share") as Kirby Super Star's kiss: the two stop, turn
// to face each other and lean in, a kiss is heard, and then the health
// moves. Both on the ground and free (standing, walking or running,
// nothing in the mouth, not under water); while one is in the air or busy
// the share waits for them as long as they touch. Held meanwhile (as a
// held partner's: no input, no hits), their models rise onto their toes:
// the rising part of Kirby's own jump (kSmoochAnim, the jump action's
// first, func_8016DDE8_ovl3, before the peak's 0x200A1), its last pose held,
// mouth rounded; on the ground, nothing moved. The kiss is the mouthful's
// pop and Bumper Crop Bump's fruit chirp together. After it both go back
// to their idle action, which eases them back (func_800AA78C). Piggyback:
// the two at the feet of their stacks kiss, those riding on them are held
// as they are, and the whole stack kissed gains.

constexpr uint32_t kSmoochAnim = 0x2009F;     // and its face, 0x200A0
constexpr int kSmoochRise = 4;                // its frames (then it ends, as the jump holds it until its peak)
constexpr int kSmoochFrames = 21;
constexpr int kSmoochKiss = 6;                // up on its toes
constexpr uint32_t kKissSounds[] = {0xE5, 0xF1};  // SOUND_KBYHOOBARI1 (a mouthful), SOUND_KOTE1 (a fruit taken)
constexpr float kSmoochNearest = 12.0f;       // nearer (one in the other): shared at once
constexpr uint32_t kGrounded = 0x800E8920;    // D_800E8920, per slot: on the ground
constexpr uint32_t kWater = 0x800E8AE0;       // D_800E8AE0, per slot: bits 1-2 under water
constexpr uint32_t kFuncOf = 0x800DDC50;      // gEntityFuncListIDArray: Kirby's action (D_80196990_ovl3)
constexpr uint32_t kFreeFuncs[] = {0, 1, 2};  // standing, walking, running
constexpr uint32_t kEntityAngleY = 0x800E41D0;  // gEntitiesAngleYArray
constexpr uint32_t kKsTurnDirection = 0x8012E7E0, kKsTurnTo = 0x8012E83C, kKsTurnAt = 0x8012E840;  // turnDirection, unk7C, unk80
constexpr uint32_t kIdleFunc = 0, kIdleAction = 1;  // set_kirby_action_1(0, 1): func_8016CA8C_ovl3

// The place of Kirby object `gobj`; -1 if it is gone.
int place_of_gobj(uint8_t* rdram, uint32_t gobj) {
    if (gobj != 0 && word(rdram, kJobKind) == kKirbyJob && word(rdram, kGObjOf) == gobj) return 0;
    const int i = partner_of_gobj(gobj);
    return i != 0 && alive(rdram, i) ? i : -1;
}

// The Kirbys held for a kiss (run_object): the two and those riding them.
bool smooch_holds(uint32_t gobj) {
    const Coop::Share& s = g.share;
    return s.kiss_frame >= 0 && !g.swapped && gobj != 0 && std::find(std::begin(s.kiss_held), std::end(s.kiss_held), gobj) != std::end(s.kiss_held);
}

bool smooching(uint8_t* rdram, int i) {
    return smooch_holds(word(rdram, kGObjOf + 4 * kSlotOf[i]));
}

// The Kirby at the feet of the piggyback stack place p is in (p itself
// when it rides on nobody).
int stack_base(int p) {
    for (int n = 0; n < kPlayers; n++) {
        const int under = ride_under(p);
        if (under < 0 || under == p) break;
        p = under;
    }
    return p;
}

// Whether Kirby i can kiss now: 1 yes, 0 not yet (in the air, busy), -1
// not like this (something in its mouth or held up: shared at once).
int smooch_ready(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    if (ks_get(rdram, i, kKsMouth, 1) != 0) return -1;
    if (i != 0 && (g.k[i].fresh_windows > 0 || g.k[i].stacked || g.k[i].ret.active)) return 0;
    if (held(i) || holding(i) || going_down(i) || ride_under(i) >= 0) return 0;
    const uint32_t func = word(rdram, kFuncOf + 4 * slot);
    if (word(rdram, kGrounded + 4 * slot) == 0 || (word(rdram, kWater + 4 * slot) & 6) != 0 ||
        std::find(std::begin(kFreeFuncs), std::end(kFreeFuncs), func) == std::end(kFreeFuncs)) {
        return 0;
    }
    return ks_get(rdram, i, kKsScripted, 1) == 0 && ks_get(rdram, i, kKsScene, 4) == 0 ? 1 : 0;
}

// Whether giver and taker (d2 apart, squared) kiss now: 1 yes, 0 not yet,
// -1 the share is given at once.
int smooch_pair(uint8_t* rdram, int giver, int taker, float d2) {
    const int a = smooch_ready(rdram, giver), b = smooch_ready(rdram, taker);
    if (a < 0 || b < 0 || d2 < kSmoochNearest * kSmoochNearest) return -1;
    return a > 0 && b > 0 ? 1 : 0;
}

// Kirby i's model plays `anim` (and its face's, anim + 1) from its start,
// or a frame on; in its place, its object current (as victim_anim).
void smooch_anim(uint8_t* rdram, const recomp_context* ctx, int i, uint32_t anim, bool start) {
    const uint32_t gobj = word(rdram, kGObjOf + 4 * kSlotOf[i]);
    if (g_anim_set == nullptr || g_anim_step == nullptr || gobj == 0 || word(rdram, gobj + kGObjDObj) == 0) return;
    if (i != 0) enter(rdram, i, false);
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = gobj;
    if (start) {
        call(rdram, ctx, g_anim_set, anim + 1, 0);
        call(rdram, ctx, g_anim_set, anim, 0);
    }
    call(rdram, ctx, g_anim_step, gobj);
    word(rdram, kOmCurrentObj) = saved;
    if (i != 0) leave(rdram);
}

// Kirby i faces Kirby j, turned once as the game turns it (func_8011E548:
// the other way along the path, its heading half a turn on).
void smooch_face(uint8_t* rdram, int i, int j) {
    const uint32_t a = kSlotOf[i], b = kSlotOf[j];
    const float th = word_float(rdram, kHeading + 4 * a);
    const float dx = word_float(rdram, kPosX + 4 * b) - word_float(rdram, kPosX + 4 * a);
    const float dz = word_float(rdram, kPosZ + 4 * b) - word_float(rdram, kPosZ + 4 * a);
    if (!std::isfinite(th) || !(dx * std::sin(th) + dz * std::cos(th) < 0.0f)) return;
    float to = th + 3.1415927f;
    if (to >= 6.2831855f) to -= 6.2831855f;
    word(rdram, kFacing + 4 * a) = float_bits(-word_float(rdram, kFacing + 4 * a));
    word(rdram, kHeading + 4 * a) = float_bits(to);
    word(rdram, kEntityAngleY + 4 * a) = float_bits(to);
    ks_set(rdram, i, kKsTurnDirection, 4, 0);
    ks_set(rdram, i, kKsTurnTo, 4, float_bits(to));
    ks_set(rdram, i, kKsTurnAt, 4, float_bits(to));
    ks_set(rdram, i, kKsTurning, 4, ks_get(rdram, i, kKsTurning, 4) & ~1u);
    const uint32_t gobj = word(rdram, kGObjOf + 4 * a), d = gobj != 0 ? word(rdram, gobj + kGObjDObj) : 0;
    if (d != 0) word(rdram, d + kDObjAngleY) = float_bits(to);
}

// Kirbys giver and taker (each at the feet of its stack) kiss; taker's
// stack gains `gain`, each Kirby what fits.
void smooch_begin(uint8_t* rdram, const recomp_context* ctx, int giver, int taker, float gain, const float mid[3]) {
    Coop::Share& s = g.share;
    s.kiss_frame = 0;
    s.kiss_gobj[0] = word(rdram, kGObjOf + 4 * kSlotOf[giver]);
    s.kiss_gobj[1] = word(rdram, kGObjOf + 4 * kSlotOf[taker]);
    s.kiss_gain = gain;
    s.kiss_candy = s.candy ? word(rdram, kGObjOf + 4 * kSlotOf[s.giver]) : 0;
    std::copy(mid, mid + 3, s.kiss_mid);
    for (int i = 0; i < kPlayers; i++) {
        const int base = stack_base(i);
        const bool here = i == 0 || alive(rdram, i);
        const uint32_t gobj = here ? word(rdram, kGObjOf + 4 * kSlotOf[i]) : 0;
        s.kiss_held[i] = base == giver || base == taker ? gobj : 0;
        s.kiss_gets[i] = base == taker ? gobj : 0;
    }
    smooch_face(rdram, giver, taker);
    smooch_face(rdram, taker, giver);
    for (int i : {giver, taker}) smooch_anim(rdram, ctx, i, kSmoochAnim, true);
    if (g_trace) {
        auto who = [](int i) { return (i == 0 ? lead_person() : g.k[i].person) + 1; };
        fprintf(stdout, "[halberd] co-op trace: smooch: player %d and player %d, frame %d; health", who(giver), who(taker), g.frames);
        for (int i = 0; i < kPlayers; i++) {
            if (i == 0 || alive(rdram, i)) {
                fprintf(stdout, " P%d %.0f%s", who(i), health(rdram, i), s.kiss_held[i] != 0 && i != giver && i != taker ? " (held on a head)" : "");
            }
        }
        fprintf(stdout, "\n");
        fflush(stdout);
    }
}

// Back in the idle action (set_kirby_action_1(0, 1)), which sets its own
// animation, eased from the kiss's.
void smooch_release(uint8_t* rdram, int i) {
    ks_set(rdram, i, kKsPrevAction, 1, ks_get(rdram, i, kKirbyAction, 1));
    ks_set(rdram, i, kKsActionChange, 4, kIdleFunc);
    ks_set(rdram, i, kKirbyAction, 1, kIdleAction);
}

// A kiss stopped short (a Kirby left): whoever is still here goes on.
void smooch_cancel(uint8_t* rdram) {
    Coop::Share& s = g.share;
    if (s.kiss_frame < 0) return;
    s.kiss_frame = -1;
    for (uint32_t& gobj : s.kiss_gobj) {
        const int i = place_of_gobj(rdram, gobj);
        if (i >= 0 && !going_down(i)) smooch_release(rdram, i);
        gobj = 0;
    }
    std::fill(std::begin(s.kiss_held), std::end(s.kiss_held), 0u);
}

// Once a frame (coop_frame).
void update_smooch(uint8_t* rdram, recomp_context* ctx) {
    Coop::Share& s = g.share;
    if (s.kiss_frame < 0 || static_cast<int32_t>(word(rdram, kPauseObj)) > 0) return;
    const int giver = place_of_gobj(rdram, s.kiss_gobj[0]), taker = place_of_gobj(rdram, s.kiss_gobj[1]);
    if (giver < 0 || taker < 0 || going_down(giver) || going_down(taker)) {
        smooch_cancel(rdram);
        return;
    }
    if (++s.kiss_frame < kSmoochFrames) {
        if (s.kiss_frame < kSmoochRise) {  // (then its last pose stays)
            for (int i : {giver, taker}) smooch_anim(rdram, ctx, i, kSmoochAnim, false);
        }
        if (s.kiss_frame == kSmoochKiss && g_play_sound != nullptr) {
            for (uint32_t id : kKissSounds) call(rdram, ctx, g_play_sound, id);
        }
        return;
    }
    s.kiss_frame = -1;
    s.kiss_gobj[0] = s.kiss_gobj[1] = 0;
    std::fill(std::begin(s.kiss_held), std::end(s.kiss_held), 0u);
    smooch_release(rdram, giver);
    smooch_release(rdram, taker);
    const int candy = s.kiss_candy != 0 ? place_of_gobj(rdram, s.kiss_candy) : -1;
    s.kiss_candy = 0;
    for (uint32_t gobj : s.kiss_gets) {
        const int t = place_of_gobj(rdram, gobj);
        if (t >= 0 && can_share(rdram, t) && health(rdram, t) > 0.0f) give_share(rdram, ctx, t, s.kiss_gain, candy, s.kiss_mid);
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
//   - while a partner is not playing (away, down, flying back, just come):
//     its enemies go for the lead meanwhile.

constexpr uint32_t kEnemyJobFirst = 0x17, kEnemyJobLast = 0x1A;  // (D_800D4FD0) enemies, minibosses, bosses, their shots
constexpr uint32_t kMinibossJob = 0x18, kBossJob = 0x19;
constexpr int kRepickFrames = 240, kRepickSpread = 180;  // a boss chooses again after 8 to 14 seconds
constexpr uint32_t kNoSlot = 0xFFFFFFFF;
constexpr int kPartnersMost = kPlayers - 1;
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
    uint32_t holds = kNoSlot;  // the Kirby it caught and holds ("caught")
};
std::array<Target, kSlots> g_targets;
int g_target_frames = 0;
uint32_t g_target_rand = std::random_device{}() | 1u;
// Test aid: HALBERD_COOP_TEST_TARGET=1: every enemy goes for the lead; 2-4:
// for that player (if playing as a partner; else the first partner).
const int g_target_test = [] {
    const char* t = std::getenv("HALBERD_COOP_TEST_TARGET");
    return t != nullptr ? std::atoi(t) : 0;
}();

// An enemy's call running as a partner's.
struct View {
    bool on = false;
    uint32_t partner = 0;
    uint32_t lead_gobj = 0, partner_gobj = 0;
    std::thread::id thread;  // the game thread that took it (coop_thread_ended)
} g_view;

bool enemy_job(uint32_t job) {
    return job >= kEnemyJobFirst && job <= kEnemyJobLast;
}

// The partners' slots an enemy may go for now.
int target_partners(uint8_t* rdram, uint32_t out[]) {
    int n = 0;
    for_partners([&](int i) {
        if (playing(rdram, i) && !g.k[i].ret.active && g.k[i].fresh_windows == 0 && !g.k[i].globals.empty() &&
            !dedede_aboard(i)) {
            out[n++] = kSlotOf[i];
        }
    });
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
    if (g_target_test >= 2) {
        for (int k = 0; k < n; k++) {
            if (g.k[partner_of_slot(partners[k])].person == g_target_test - 1) return partners[k];
        }
        return partners[0];
    }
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

// "the lead" or "the partner (player N)", for the trace.
const char* kirby_name(uint32_t slot) {
    static char name[32];
    if (slot == 0) return "the lead";
    snprintf(name, sizeof(name), "the partner (player %d)", g.k[partner_of_slot(slot)].person + 1);
    return name;
}

void trace_target(uint8_t* rdram, uint32_t slot, const char* what) {
    if (!g_trace) return;
    const Target& t = g_targets[slot];
    fprintf(stdout, "[halberd] co-op trace: enemy %02X (job %X, kind %u/%u, parent %d) %s %s%s\n", slot,
            word(rdram, kJobKind + 4 * slot), byte_at(rdram, kEntityBank + slot), half(rdram, kEntityKind + 2 * slot),
            static_cast<int32_t>(word(rdram, kParentOf + 4 * slot)), what, kirby_name(t.kirby),
            t.maker != kNoSlot ? " (its maker's)" : "");
    fflush(stdout);
}

// The Kirby an enemy goes for (slot 0 or a partner's), chosen on its first run.
bool holds_kirby(uint8_t* rdram, uint32_t slot);  // ("caught")
uint32_t enemy_target(uint8_t* rdram, uint32_t slot, uint32_t gobj, int depth) {
    Target& t = g_targets[slot];
    if (t.gobj == gobj && holds_kirby(rdram, slot)) return t.holds;  // the one it holds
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
    if (kirby == 0 || (g_targets[slot].boss && !boss_fight(rdram) && g_targets[slot].holds != kirby)) return 0;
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
    swap_globals(rdram, g.k[partner_of_slot(partner)]);
    word(rdram, g_view.partner_gobj + kGObjObjId) = 0;
    word(rdram, g_view.lead_gobj + kGObjObjId) = partner;
    g_view.on = true;
    g_view.thread = std::this_thread::get_id();
}

void view_leave(uint8_t* rdram) {
    swap_globals(rdram, g.k[partner_of_slot(g_view.partner)]);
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

} // namespace

// A game thread ended (ultramodern's thread_terminated in a blocking
// receive, caught by halberd_run_hook / halberd_pause_self, which jump to
// the thread's start without unwinding) inside a window it opened: the
// object manager waits in one while a partner's thread process runs. Slot
// 0 and the partner are traded back first, or the next frame would run
// with them traded.
void halberd::coop_thread_ended(uint8_t* rdram) {
    const std::thread::id self = std::this_thread::get_id();
    const bool window = g.swapped && g.window_thread == self, view = g_view.on && g_view.thread == self;
    if (window) leave(rdram);
    if (view) view_leave(rdram);
    if (window || view) {
        fprintf(stdout, "[halberd] co-op: a game thread ended inside a partner's %s; traded back\n", window ? "turn" : "view");
        fflush(stdout);
    }
}

namespace {

// Once a frame (coop_frame).
void update_targets(uint8_t* rdram) {
    g_target_frames++;
    if (!g_trace || g_target_frames % 30 != 0 || !any_active()) return;
    // Where the enemies are and whom they go for (L the lead, P2-P4 a
    // partner by player), which way they face, and how far a boss is turned
    // from each Kirby (degrees).
    std::string line;
    char item[64];
    for (uint32_t s = 1; s < kSlots; s++) {
        const Target& t = g_targets[s];
        if (t.gobj == 0 || t.gobj != word(rdram, kGObjOf + 4 * s) || !enemy_job(word(rdram, kJobKind + 4 * s))) continue;
        if (t.kirby == 0) {
            snprintf(item, sizeof(item), " %02X:L x%.0f %c", s, word_float(rdram, kPosX + 4 * s),
                     word_float(rdram, kFacing + 4 * s) < 0.0f ? '<' : '>');
        } else {
            snprintf(item, sizeof(item), " %02X:P%d x%.0f %c", s, g.k[partner_of_slot(t.kirby)].person + 1,
                     word_float(rdram, kPosX + 4 * s), word_float(rdram, kFacing + 4 * s) < 0.0f ? '<' : '>');
        }
        line += item;
        if (t.boss && t.maker == kNoSlot) {
            for (int i = 0; i < kPlayers; i++) {
                if (i != 0 && !alive(rdram, i)) continue;
                const uint32_t k = kSlotOf[i];
                const float dx = word_float(rdram, kPosX + 4 * k) - word_float(rdram, kPosX + 4 * s);
                const float dz = word_float(rdram, kPosZ + 4 * k) - word_float(rdram, kPosZ + 4 * s);
                const float d = std::atan2(dx, dz) - word_float(rdram, kAngleY + 4 * s);
                snprintf(item, sizeof(item), " %c%d %.0f", i == 0 ? 'L' : 'P', i == 0 ? 1 : g.k[i].person + 1,
                         std::fabs(std::remainder(d, 6.2831853f)) * 57.29578f);
                line += item;
            }
        }
    }
    if (line.empty()) return;
    std::string where;
    for_partners([&](int i) {
        if (!alive(rdram, i)) return;
        snprintf(item, sizeof(item), ", P%d x%.0f", g.k[i].person + 1, word_float(rdram, kPosX + 4 * kSlotOf[i]));
        where += item;
    });
    fprintf(stdout, "[halberd] co-op trace: enemies (lead x%.0f%s):%s\n", word_float(rdram, kPosX), where.c_str(), line.c_str());
    fflush(stdout);
}

// ---------------------------------------------------------------- caught
//
// An enemy catching a Kirby, func_80169430_ovl3(slot, ...) (1-1's Waddle
// Doo sitting on him, lifting and throwing him, swallowing him; the grabs
// of ovl9, ovl14 and ovl15), sets up the caught Kirby by its slot but stops its action and
// ends its ability's effects through gKirbyState: the player globals of
// whichever Kirby the enemy's call runs as. So the call runs with the
// caught Kirby's own globals in place (else a partner caught by an enemy
// going for the lead kept its action, a Fire dash say, and the lead's was
// reset instead). While it holds a Kirby the enemy goes for that one
// ("targets"), as it means it by slot 0 (the Waddle Doo spits out the one
// it swallowed once D_800E98E0[0] says he is inside); and a caught
// partner does not fly back to the lead.
//
// Safety net: a Kirby left hidden (its GObj not drawn) with no co-op reason
// (a gulp, a flight back, a scene) is shown again, and let go as the game
// lets Kirby go (func_8016BD24_ovl3: falling, its own process, hit by
// enemies again) if still caught: a partner after a second; a caught one
// soon after the enemy holding it is gone or has left its hold (hit by
// another Kirby, which a lone Kirby inside it cannot do), else after a few
// seconds.

constexpr uint32_t kCaught = 0x800E8760;     // D_800E8760, per slot: caught by an enemy (until func_8016BD24_ovl3)
constexpr uint32_t kCaughtHow = 0x800EA520;  // D_800EA520, per slot: the catch; high byte 0 for a Kirby
constexpr uint32_t kLetGoFall = 1;           // func_8016BD24_ovl3(1): let go falling
constexpr int kHiddenMost = 30;   // frames a partner stays hidden for no reason
constexpr int kHeldMost = 150;    // inside an enemy still in its hold
constexpr int kLeftHold = 10;     // after the enemy holding it left its hold, or went

recomp_func_t* g_let_go = nullptr;  // func_8016BD24_ovl3(how), for omCurrentObj

struct Caught {
    int hidden = 0;            // frames hidden for no co-op reason
    uint32_t by = kNoSlot;     // the enemy holding it, its object, its action when first seen holding
    uint32_t by_gobj = 0;
    uint32_t by_action = 0;
    int left = 0;              // frames since the enemy left that action, or went
};
Caught g_caught[kPlayers];  // by place

// The enemy in `slot` still holds the Kirby it caught (else it forgets it).
bool holds_kirby(uint8_t* rdram, uint32_t slot) {
    Target& t = g_targets[slot];
    if (t.holds == kNoSlot) return false;
    const int i = partner_of_slot(t.holds);
    const bool there = t.holds == 0 ? word(rdram, kJobKind) == kKirbyJob : i != 0 && alive(rdram, i);
    if (there && word(rdram, kCaught + 4 * t.holds) != 0 && word(rdram, kParentOf + 4 * t.holds) == slot) return true;
    t.holds = kNoSlot;
    return false;
}

// Kirby i let go by the game's own function, as the enemy's hold ends.
void let_go(uint8_t* rdram, recomp_context* ctx, int i) {
    const uint32_t s = kSlotOf[i];
    if (g_let_go == nullptr || word(rdram, kCaught + 4 * s) == 0 || (word(rdram, kCaughtHow + 4 * s) & 0xFF00u) != 0) return;
    const uint32_t current = word(rdram, kOmCurrentObj);
    if (i != 0) enter(rdram, i);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);  // (the partner's, in slot 0 now)
    call(rdram, ctx, g_let_go, kLetGoFall);
    word(rdram, kOmCurrentObj) = current;
    if (i != 0) leave(rdram);
}

// Once a level frame (coop_frame): the safety net above. Test aid:
// HALBERD_COOP_TEST_HIDE=<frame>: the first partner's model hidden then, for no reason.
void update_caught(uint8_t* rdram, recomp_context* ctx) {
    static const int hide_at = [] {
        const char* t = std::getenv("HALBERD_COOP_TEST_HIDE");
        return t != nullptr ? std::atoi(t) : -1;
    }();
    if (g.frames == hide_at && playing(rdram, 1)) word(rdram, g.k[1].gobj + kGObjFlags) |= 1u;
    if (static_cast<int32_t>(word(rdram, kPauseObj)) > 0) return;  // (paused)
    for (int i = 0; i < kPlayers; i++) {
        Caught& c = g_caught[i];
        const uint32_t s = kSlotOf[i];
        const bool in = i == 0 ? word(rdram, kJobKind) == kKirbyJob && !going_down(0) : playing(rdram, i);
        const uint32_t gobj = in ? word(rdram, kGObjOf + 4 * s) : 0;
        const bool caught = in && word(rdram, kCaught + 4 * s) != 0;
        const uint32_t by = caught ? word(rdram, kParentOf + 4 * s) : kNoSlot;
        const uint32_t by_gobj = by < kSlots ? word(rdram, kGObjOf + 4 * by) : 0;
        const bool by_enemy = by_gobj != 0 && enemy_job(word(rdram, kJobKind + 4 * by));
        if (by != c.by || (by_enemy && by_gobj != c.by_gobj)) {  // a new hold (or none)
            c.by = by;
            c.by_gobj = by_gobj;
            c.by_action = by_enemy ? word(rdram, kFuncOf + 4 * by) : 0;
            c.left = 0;
        }
        if (caught && (!by_enemy || word(rdram, kFuncOf + 4 * by) != c.by_action)) c.left++;
        const uint32_t action = in ? word(rdram, kFuncOf + 4 * s) : 0;
        const bool reason = i == 0 ? !caught
                                   : g.k[i].ret.active || held(i) || scene_hides(rdram, i) || smooching(rdram, i) || dedede_aboard(i) ||
                                         g.k[i].fresh_windows > 0 || is_scene_action(action);
        if (gobj == 0 || (word(rdram, gobj + kGObjFlags) & 1u) == 0 || reason || spat_holds(i)) {
            c.hidden = 0;
            continue;
        }
        c.hidden++;
        const bool stuck = caught ? (c.left > kLeftHold || c.hidden > kHeldMost) : c.hidden > kHiddenMost;
        if (!stuck) continue;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: caught: %s hidden %d frames%s, shown again%s\n", kirby_name(s), c.hidden,
                    !caught ? "" : !by_enemy ? " (its holder gone)" : c.left > kLeftHold ? " (its holder left its hold)" : " (held too long)",
                    caught ? " and let go" : "");
            fflush(stdout);
        }
        word(rdram, gobj + kGObjFlags) &= ~1u;
        if (i != 0) show_partner(rdram, i, true);
        if (caught) let_go(rdram, ctx, i);
        c = {};
    }
}

// A Kirby an enemy threw (or spat out), while it flies (D_800E98E0 2 in
// the handler of its catch), hurts the other Kirbys it meets as a thrown
// thing would: one health, the game's own hurt (func_801105E8, as friendly
// fire does it), knocked away from it. It flies on. Once a frame
// (coop_frame, the player hit lists still holding the frame just run).
constexpr uint32_t kCaughtFrame = 0x800DF150;  // D_800DF150, per slot: a caught Kirby's per-frame callback
constexpr uint32_t kCaughtState = 0x800E98E0;  // D_800E98E0, per slot: its handler's step (2: flying)
constexpr uint32_t kThrownFlight = 2;
constexpr uint32_t kThrownFrames[] = {
    0x801D6534,  // func_801D6534_ovl8: lifted and thrown (func_801D5F88_ovl8, the Waddle Doo's)
    0x801D4C1C,  // func_801D4C1C_ovl8: swallowed and spat out (func_801D4778_ovl8)
    0x8016A144,  // func_8016A144_ovl3: swallowed and spat out (func_80169C10_ovl3)
};
constexpr float kThrownReach = 36.0f;  // between the two Kirbys' feet: they meet
constexpr float kThrownDamage = 1.0f;

bool in_play(uint8_t* rdram, int i) {
    return i == 0 ? word(rdram, kJobKind) == kKirbyJob && !going_down(0) && !g.k[0].ret.active : playing(rdram, i) && !g.k[i].ret.active && !held(i);
}

// The Kirby in slot `ts`, flying (thrown, or spat: "gulp"), meets Kirby d
// (a place) and hurts it, if it can be hurt. Whether it did.
bool flying_kirby_hits(uint8_t* rdram, recomp_context* ctx, uint32_t ts, int d) {
    const uint32_t ds = kSlotOf[d];
    if (g_hurt == nullptr || !in_play(rdram, d) || word(rdram, kCaught + 4 * ds) != 0) return false;
    float d2 = 0.0f;
    for (int k = 0; k < 3; k++) {
        const float v = word_float(rdram, kPosOf[k] + 4 * ts) - word_float(rdram, kPosOf[k] + 4 * ds);
        d2 += v * v;
    }
    if (!(d2 < kThrownReach * kThrownReach)) return false;
    uint32_t body = 0;  // its body this frame, not guarded
    const uint32_t bodies = std::min<uint32_t>(word(rdram, kBodies.count), kBodies.capacity);
    for (uint32_t b = 0; b < bodies && body == 0; b++) {
        const uint32_t e = kBodies.entries + kHitStride * b;
        if (word(rdram, e) == ds && !ability_attack(rdram, 0, b)) body = e;
    }
    if (body == 0 || (word(rdram, body + 0x10) & 0x80000000u) != 0 || cannot_hurt(rdram, ctx, ds)) return false;
    // The thrown Kirby as an enemy's entry (id, damage, plain class),
    // in the hurt one's place (coop_around_hurt), the thrown one running.
    const uint32_t at[10] = {d != 0 && ts == 0 ? ds : ts, 0, float_bits(kThrownDamage), 0, 0, 0, 0, 0, 0, 0};
    for (uint32_t k = 0; k < 10; k++) word(rdram, kFfAttack + 4 * k) = at[k];
    for (uint32_t k = 0; k < 9; k++) word(rdram, kFfContact + 4 * k) = 0;
    for (uint32_t k = 0; k < 3; k++) word(rdram, kFfContact + 0x18 + 4 * k) = word(rdram, kPosOf[k] + 4 * ts);
    const float before = health(rdram, d);
    const uint32_t current = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * ts);
    word(rdram, kHitResult + 4 * ds) = 0;
    call(rdram, ctx, g_hurt, kFfAttack, body, kFfContact);
    word(rdram, kOmCurrentObj) = current;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: thrown: %s", kirby_name(ts));
        fprintf(stdout, " hits %s: result %X, health %.0f -> %.0f\n", kirby_name(ds), word(rdram, kHitResult + 4 * ds), before,
                health(rdram, d));
        fflush(stdout);
    }
    return true;
}

void thrown_hits(uint8_t* rdram, recomp_context* ctx) {
    if (g_hurt == nullptr || !any_active() || any_down() || g.pose || word(rdram, kLevelEndKindAt) != 1) return;
    for (int t = 0; t < kPlayers; t++) {
        const uint32_t ts = kSlotOf[t];
        if (!in_play(rdram, t) || word(rdram, kCaught + 4 * ts) == 0 || word(rdram, kCaughtState + 4 * ts) != kThrownFlight) continue;
        const uint32_t frame = word(rdram, kCaughtFrame + 4 * ts);
        if (std::find(std::begin(kThrownFrames), std::end(kThrownFrames), frame) == std::end(kThrownFrames)) continue;
        for (int d = 0; d < kPlayers; d++) {
            if (d != t) flying_kirby_hits(rdram, ctx, ts, d);
        }
    }
}

// ---------------------------------------------------------------- spat out
//
// An enemy that swallows Kirby and spits him out: 5-1's and 5-2's blue
// drops in the pits (bank 0 entity 0x23, func_801EABC0_ovl9) jump at a
// Kirby over them, swallow him (catch 6, func_80169C10_ovl3: hidden) and
// throw him up out of the pit once the drop's D_800E9FE0 is set. Every
// Kirby it holds waits for that, so two inside come out in the same frame,
// from the same spot with the same speed, and fly as one, drawn over each
// other. So a Kirby out of an enemy that let another out less than
// kSpatGap frames before (or in the same frame: the lead first, then by
// place) is held hidden and not run until its turn, kSpatGap after that
// one; it then flies as it would have. Out: shown again while still caught
// by that enemy (each catch hides Kirby until it lets him out: ovl3_4.c,
// ovl8_4.c).
//
// A Kirby caught (inside, or thrown) is no place to fly back to: one flying
// back to it (see "return") goes by where it last stood instead
// ("footing", which skips frames spent caught).

constexpr int kSpatGap = 8;  // frames between two Kirbys out of one enemy

struct Spat {
    bool in = false;        // hidden inside an enemy
    uint32_t by = kNoSlot;  // that enemy
    int out = -1;           // the frame (g.frames) it came out
    int wait = 0;           // the frames it was held for then
    int hold = 0;           // the frames it is still held
};
Spat g_spat[kPlayers];  // by place

bool caught_kirby(uint8_t* rdram, int i) {
    if (i == 0 ? word(rdram, kJobKind) != kKirbyJob : !alive(rdram, i)) return false;
    return word(rdram, kCaught + 4 * kSlotOf[i]) != 0;
}

bool spat_holds(int i) {
    return g_spat[i].hold > 0;
}

// Kirby i came out of enemy `by` this frame: it and the others out of it
// this frame take their turns, after those out before.
void spat_out(uint8_t* rdram, int i, uint32_t by) {
    int first = g.frames;  // the first frame one may come out
    for (int j = 0; j < kPlayers; j++) {
        const Spat& o = g_spat[j];
        if (j != i && o.by == by && o.out >= 0 && o.out < g.frames) first = std::max(first, o.out + o.wait + kSpatGap);
    }
    g_spat[i].out = g.frames;
    int turn = first - g.frames;
    for (int j = 0; j < kPlayers; j++) {  // (the lead first, then by place)
        Spat& o = g_spat[j];
        if (o.by != by || o.out != g.frames) continue;
        const bool was_held = o.hold > 0;
        o.wait = o.hold = turn;
        turn += kSpatGap;
        if (o.hold > 0 || was_held) show_partner(rdram, j, o.hold == 0);
        if (g_trace && o.hold > 0) {
            fprintf(stdout, "[halberd] co-op trace: spat out: %s out of enemy %02X held %d frames\n", kirby_name(kSlotOf[j]), by, o.hold);
            fflush(stdout);
        }
    }
}

// After Kirby i's update or a process of it ran (run_object): whether an
// enemy let it out.
void spat_seen(uint8_t* rdram, int i) {
    Spat& p = g_spat[i];
    if (p.hold > 0 || !any_active()) return;
    const uint32_t s = kSlotOf[i], gobj = word(rdram, kGObjOf + 4 * s);
    const bool caught = gobj != 0 && caught_kirby(rdram, i);
    const uint32_t by = caught ? word(rdram, kParentOf + 4 * s) : kNoSlot;
    if (caught && (word(rdram, gobj + kGObjFlags) & 1u) != 0) {
        p.in = true;
        p.by = by;
        return;
    }
    if (!p.in) return;
    p.in = false;
    if (caught && by == p.by && by < kSlots && enemy_job(word(rdram, kJobKind + 4 * by))) spat_out(rdram, i, by);
}

// Once a level frame (coop_frame): the held ones' turns. Test aid:
// HALBERD_COOP_TEST_RETURN_CAUGHT=1: the partners fly back to the lead as
// it is caught.
void update_spat(uint8_t* rdram, const recomp_context* ctx) {
    static const bool return_caught = std::getenv("HALBERD_COOP_TEST_RETURN_CAUGHT") != nullptr;
    static bool lead_was_caught = false;
    const bool lead_caught = caught_kirby(rdram, 0);
    if (return_caught && lead_caught && !lead_was_caught) {
        for_partners([&](int i) {
            if (playing(rdram, i) && !g.k[i].ret.active && !held(i) && !caught_kirby(rdram, i)) start_return(rdram, ctx, i);
        });
    }
    lead_was_caught = lead_caught;
    for (int i = 0; i < kPlayers; i++) {
        Spat& p = g_spat[i];
        if (p.hold == 0) continue;
        if (!caught_kirby(rdram, i) || word(rdram, kParentOf + 4 * kSlotOf[i]) != p.by) {  // (gone, or let go)
            p = {};
            continue;
        }
        if (static_cast<int32_t>(word(rdram, kPauseObj)) > 0) continue;  // (paused)
        if (--p.hold == 0) show_partner(rdram, i, true);
    }
}

// Kirby i, flying to a Kirby now caught: to where that one (or i) last
// stood instead, on from where it is. Whether there was such a spot.
bool retarget_flight(uint8_t* rdram, int i) {
    Return& r = g.k[i].ret;
    for (const int k : {r.to, i}) {
        for (const int n : {1, 0}) {
            const Footing& f = g.k[k].footing[n];
            if (f.area != word(rdram, kAreaNow)) continue;
            for (size_t a = 0; a < std::size(kRailArrays); a++) r.rail[a] = f.rail[a];
            for (uint32_t b = 0; b < kPositionStateSize; b++) r.state[b] = f.state[b];
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d flies to where player %d stood (player %d caught)\n",
                        std::max(0, g.k[i].person) + 1, std::max(0, g.k[k].person) + 1, std::max(0, g.k[r.to].person) + 1);
                fflush(stdout);
            }
            r.to = -1;
            float target[3], d2 = 0.0f;
            flight_target(rdram, i, target);
            for (int c = 0; c < 3; c++) {
                r.from[c] = word_float(rdram, kPosOf[c] + 4 * kSlotOf[i]);
                d2 += (r.from[c] - target[c]) * (r.from[c] - target[c]);
            }
            r.frame = 0;
            r.frames = std::clamp(static_cast<int>(std::sqrt(d2) / 15.0f), 12, 40);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- boss join
//
// coop_boss_scale grows a boss's health by the players playing as its bar
// starts (coop_around_boss_health). A player joining during the fight adds
// its share then: the boss's health and the bar's (its start too, so the
// bar stays as full as it was) grow by the factor for the players now over
// the one it had. A player leaving or going down takes nothing away, and
// coming back adds nothing again: the boss keeps the most players it saw.

//
// Whispy Woods (1-4) keeps his health in a word of his own (kWhispyHp). In
// his first half it is that of his three small trees together (2 each): each
// hit that leaves a tree standing takes 1 off his, one that fells it what the tree
// had left. So there the trees grow (scale_whispy), and a hit takes off his what it took
// off the tree (coop_around_small_tree_hit): else he would be left with health and no
// tree to hit.
constexpr uint32_t kHpArray = 0x800E7B20;      // D_800E7B20: health by slot
constexpr uint32_t kWhispyHp = 0x800D70D8;     // D_800D70D8
bool whispy(uint8_t* rdram) {
    return word(rdram, 0x800BE500) == 0 && word(rdram, 0x800BE504) == 3;
}
// His small trees standing (`slot` is his), and their health together.
int small_trees(uint8_t* rdram, uint32_t slot, uint32_t trees[3], float& sum) {
    constexpr uint32_t kParentOf = 0x800EA520, kKind = 0x800E7730, kSort = 0x800E7880;  // (bytes; func_801DB34C_ovl11 makes them)
    int n = 0;
    sum = 0.0f;
    for (uint32_t t = 1; t < kSlots && n < 3; t++) {
        const float hp = word_float(rdram, kHpArray + 4 * t);
        if (t == slot || word(rdram, kGObjOf + 4 * t) == 0 || word(rdram, kParentOf + 4 * t) != slot || byte_at(rdram, kKind + t) != 2 ||
            byte_at(rdram, kSort + t) != 2 || !(hp > 0.0f)) {
            continue;
        }
        trees[n++] = t;
        sum += hp;
    }
    return n;
}
// False: none, or one is falling (its last health still to come off his).
bool scale_whispy(uint8_t* rdram, uint32_t slot, float factor) {
    uint32_t trees[3];
    float sum = 0.0f;
    const int n = small_trees(rdram, slot, trees, sum);
    if (n == 0 || std::fabs(sum - word_float(rdram, kWhispyHp)) > 0.01f) return false;
    sum = 0.0f;
    for (int k = 0; k < n; k++) {
        const float hp = std::max(1.0f, std::round(word_float(rdram, kHpArray + 4 * trees[k]) * factor));
        word(rdram, kHpArray + 4 * trees[k]) = float_bits(hp);
        sum += hp;
    }
    word(rdram, kWhispyHp) = float_bits(sum);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: Whispy Woods' %d small trees now have %.0f together\n", n, sum);
        fflush(stdout);
    }
    return true;
}

struct BossJoin {
    uint32_t gobj = 0, slot = 0;
    int players = 0;  // its health is for this many
    bool elements = false;  // Miracle Matter: its elements' hits are its health (scale_elements)
    bool trees = false;     // Whispy Woods' first half (scale_whispy)
    bool count = false;     // Adeleine (1-2): her bar counts her five paintings first, no health
};
BossJoin g_boss_join;

void boss_bar_started(uint8_t* rdram, uint32_t gobj, int players) {
    const uint32_t slot = gobj != 0 ? word(rdram, gobj + kGObjObjId) : kSlots;
    constexpr uint32_t kOwnHp = 0x800EA6E0;  // (her slot's; a painting's bar is started by the painting)
    g_boss_join = {};
    if (slot < kSlots && !g.swapped) g_boss_join = {gobj, slot, players};
    g_boss_join.count = slot < kSlots && word(rdram, 0x800BE500) == 0 && word(rdram, 0x800BE504) == 1 && word_float(rdram, kOwnHp + 4 * slot) == 5.0f;
    uint32_t trees[3];
    float sum = 0.0f;
    g_boss_join.trees = g_boss_join.gobj != 0 && whispy(rdram) && small_trees(rdram, slot, trees, sum) != 0;
}

void update_boss_join(uint8_t* rdram) {
    BossJoin& b = g_boss_join;
    if (b.gobj == 0 || b.count || !halberd::settings().coop || halberd::settings().coop_boss_scale <= 0 || !boss_fight(rdram)) return;
    if (word(rdram, kGObjOf + 4 * b.slot) != b.gobj) {  // the boss went
        b = {};
        return;
    }
    const int players = 1 + playing_count(rdram);
    if (players <= b.players) return;
    // where the boss keeps the health the bar shows (as coop_around_boss_health finds it)
    constexpr uint32_t kEntityHp = 0x800E7B20, kEntityHp2 = 0x800EA6E0, kEntityLink = 0x800EA520;
    const uint32_t link = word(rdram, kEntityLink + 4 * b.slot);
    const uint32_t sources[4] = {kEntityHp + 4 * b.slot, kEntityHp2 + 4 * b.slot,
                                 link < kSlots ? kEntityHp2 + 4 * link : kEntityHp + 4 * b.slot, kWhispyHp};
    const float shown = word_float(rdram, kBossHp);
    const float ratio = boss_health_factor(players) / boss_health_factor(b.players);
    for (uint32_t a : sources) {
        const float f = word_float(rdram, a);
        if (!(f > 0.0f) || std::fabs(f - shown) >= 0.5f || (a != kWhispyHp && whispy(rdram))) continue;
        const float now = b.elements ? scale_elements(rdram, ratio)
                          : b.trees ? (scale_whispy(rdram, b.slot, ratio) ? word_float(rdram, a) : 0.0f) : std::round(f * ratio);
        if (!(now > 0.0f)) return;  // (a tree is falling: once it is down)
        const float grown = f > 0.0f ? now / f : ratio;
        word(rdram, a) = float_bits(now);
        if (g.boss_gobj == b.gobj) g.boss_hp_bits = word(rdram, a);  // (its made-more health)
        word(rdram, kBossHp) = float_bits(word_float(rdram, kBossHp) * grown);
        word(rdram, kBossHpMost) = float_bits(word_float(rdram, kBossHpMost) * grown);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: boss join: health %.0f -> %.0f, bar %.0f of %.0f (%d players, was %d)\n", f,
                    word_float(rdram, a), word_float(rdram, kBossHp), word_float(rdram, kBossHpMost), players, b.players);
            fflush(stdout);
        }
        break;
    }
    b.players = players;
}

// ---------------------------------------------------------------- stood on
//
// The level's moving collision (bank 5 of a room's entities, ovl2_10.c:
// 3-3's logs that sink while stood on and float back up, falling and
// tipping platforms, switches) asks func_8011E244 which piece Kirby stands
// on (D_8012E9B8 in gPositionState while on the ground, D_800E8920[0]):
// player 1's only. Asked by such a piece (job 0x1D, its own number the
// first byte of its record, GObj +0x4C), the answer is that piece while
// any playing Kirby stands on it.

constexpr uint32_t kPieceJob = 0x1D;          // a moving collision piece (func_80114A14)
constexpr uint32_t kPieceRecord = 0x4C;       // GObj +0x4C: its record; its number at +0
constexpr uint32_t kStandsOn = 0x8012E9B8;    // D_8012E9B8 (gPositionState): the piece under Kirby

} // namespace

void halberd::coop_bind_caught(recomp_func_t* let_go) {
    g_let_go = let_go;
}

// func_8011E244(): the moving collision piece Kirby stands on (0x14: none).
void halberd::coop_around_stood_on(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (g.swapped || g_view.on || !any_active()) return;
    const uint32_t current = word(rdram, kOmCurrentObj);
    const uint32_t slot = current != 0 ? word(rdram, current + kGObjObjId) : kSlots;
    if (slot >= kSlots || word(rdram, kGObjOf + 4 * slot) != current || word(rdram, kJobKind + 4 * slot) != kPieceJob) return;
    const uint32_t record = word(rdram, current + kPieceRecord);
    if (record < 0x80000000u || record >= 0x80800000u) return;
    const uint8_t piece = byte_at(rdram, record);
    if ((ctx->r2 & 0xFF) == piece) return;
    int by = 0;
    for_partners([&](int i) {
        if (by != 0 || !playing(rdram, i) || g.k[i].ret.active || held(i)) return;
        const uint8_t* under = global_byte(rdram, i, kStandsOn);
        if (word(rdram, kGrounded + 4 * kSlotOf[i]) == 1 && under != nullptr && *under == piece) by = i;
    });
    if (by != 0) ctx->r2 = static_cast<gpr>(piece);
    static std::array<uint8_t, 256> seen{};  // (trace: who last stood on each piece, +1)
    if (g_trace && seen[piece] != by) {
        fprintf(stdout, "[halberd] co-op trace: stood on: piece %u (slot %02X) %s\n", piece, slot,
                by != 0 ? kirby_name(kSlotOf[by]) : "by nobody but maybe the lead");
        fflush(stdout);
    }
    seen[piece] = static_cast<uint8_t>(by);
}

// func_80169430_ovl3(slot, kind, ..., action): an enemy (omCurrentObj)
// catches the Kirby in `slot` ("caught").
void halberd::coop_around_caught(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = static_cast<uint32_t>(ctx->r4);
    const int32_t how = static_cast<int32_t>(ctx->r7);  // (its action in D_80196910_ovl3)
    // whose player globals are in place: the lead's, or a partner's in its
    // turn or in an enemy's call run as it; and the caught Kirby's place
    const int live = g.swapped ? g.in : g_view.on ? partner_of_slot(g_view.partner) : 0;
    const int caught = slot == 0 ? live : (live != 0 && slot == kSlotOf[live]) ? 0 : partner_of_slot(slot) != 0 ? partner_of_slot(slot) : -1;
    if (!any_active() || caught < 0 || (ctx->r5 & 0xFF) != 0) {  // (not a Kirby: no gKirbyState)
        original(rdram, ctx);
        return;
    }
    if (caught != live) {
        if (live != 0) swap_globals(rdram, g.k[live]);
        if (caught != 0) swap_globals(rdram, g.k[caught]);
    }
    original(rdram, ctx);
    if (caught != live) {
        if (caught != 0) swap_globals(rdram, g.k[caught]);
        if (live != 0) swap_globals(rdram, g.k[live]);
    }
    const uint32_t current = word(rdram, kOmCurrentObj);
    const uint32_t by = current != 0 ? word(rdram, current + kGObjObjId) : kNoSlot;
    if (by < kSlots && word(rdram, kGObjOf + 4 * by) == current && enemy_job(word(rdram, kJobKind + 4 * by))) {
        Target& t = g_targets[by];
        if (t.gobj != current) {
            t = {};
            t.gobj = current;
            t.boss = word(rdram, kJobKind + 4 * by) == kMinibossJob || word(rdram, kJobKind + 4 * by) == kBossJob;
        }
        t.holds = kSlotOf[caught];
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: caught: enemy %02X caught %s (action %d)%s\n", by < kSlots ? by : 0xFFu,
                kirby_name(kSlotOf[caught]), how, caught != live ? ", with its own globals" : "");
        fflush(stdout);
    }
    // Test aid ("spat out"): HALBERD_COOP_TEST_CATCH_ALL=1: an enemy that
    // catches a Kirby catches the others too, as if they all touched it.
    static const bool catch_all = std::getenv("HALBERD_COOP_TEST_CATCH_ALL") != nullptr;
    static bool catching_all = false;
    if (!catch_all || catching_all || by >= kSlots) return;
    catching_all = true;
    const recomp_context after = *ctx;
    for (int k = 0; k < kPlayers; k++) {
        const uint32_t now = k == live ? 0 : k == 0 ? kSlotOf[live] : kSlotOf[k];  // (its slot as things are traded now)
        const bool in = k == 0 ? !going_down(0) && !g.k[0].ret.active : playing(rdram, k) && !g.k[k].ret.active && !held(k);
        if (k == caught || !in || word(rdram, kCaught + 4 * now) != 0) continue;
        *ctx = after;
        ctx->r4 = static_cast<gpr>(now);
        ctx->r5 = static_cast<gpr>(0);
        ctx->r7 = static_cast<gpr>(how);
        halberd::coop_around_caught(rdram, ctx, original);
    }
    *ctx = after;
    catching_all = false;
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

void halberd::coop_gulp_bind(recomp_func_t* dump_star, recomp_func_t* assign_process) {
    g_dump_star = dump_star;
    g_assign_process = assign_process;
}

// func_800AFBB4(shown, gobj): an object drawn or not. The gulp's stand-in
// star (the dump star, drawn as a star block) stays hidden whatever its own
// processes ask (held up, func_801AA344_ovl7; spat or thrown,
// func_801AA914_ovl7): the caught Kirby shows in its place ("gulp").
void halberd::coop_around_show(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && static_cast<uint32_t>(ctx->r4) != 0) {
        const uint32_t gobj = static_cast<uint32_t>(ctx->r5);
        for_partners([&](int v) {
            const Gulp& u = g.k[v].gulp;
            if (u.phase != Gulp::kNone && u.star_gobj != 0 && u.star_gobj == gobj) ctx->r4 = 0;
        });
    }
    original(rdram, ctx);
}

void halberd::coop_gulp_anim_bind(recomp_func_t* anim_set, recomp_func_t* anim_step) {
    g_anim_set = anim_set;
    g_anim_step = anim_step;
}

// draw_hp_segment(i, filled) and func_800BDAA8 (the ability panels): the
// game's own HUD drawing, which the split HUD replaces while it is up.
void halberd::coop_around_hud_pip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.hud_split != 0 && !g.swapped) return;
    original(rdram, ctx);
}
// func_800BD6E0: the HUD's health, a pip at a time toward its target (the
// lead's); the partners' pips go along.
// change_kirby_hp(health): co-op's rides ("dedede"), then Max Health (the
// game stops it at 6 itself).
void halberd::around_change_hp(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    coop_around_change_hp(rdram, ctx, original);
    if (cap_health(rdram)) ctx->r2 = static_cast<int32_t>(word(rdram, kHudHpTarget));
}

void halberd::coop_around_hud_tick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (settings().coop && !g.swapped) tick_partner_pips(rdram, ctx);
}

// func_800BDD08: the HUD's tick in a level. The level's thread runs it, now
// and then while a partner's object waits for something in its own window (a
// model being read, in the last boss's fight): the HUD's words are the
// partner's copy then, whose boss bar is empty, and the bar was painted out.
// It waits a frame.
void halberd::coop_around_hud(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && g.swapped) {
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: HUD tick in a partner's window, left out (frame %d)\n", g.frames);
            fflush(stdout);
        }
        return;
    }
    original(rdram, ctx);
}

void halberd::coop_around_hud_power(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.hud_split != 0 && !g.swapped) {
        word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
        return;
    }
    original(rdram, ctx);
}

// Once per level frame, before the objects update (entry of func_800F61A0).
void update_camera_shift(uint8_t* rdram);

namespace {

// The pickup byte (gKirbyState unk14, which the crystal pose waits on) of
// every Kirby in the pose follows the one that took the crystal.
uint32_t pickup_word(uint8_t* rdram, int i) {
    return i == 0 ? word(rdram, kPickupByte) : get_word(i, kPickupByte);
}
// A partner far from the lead as everyone holds up the crystal flies to it
// and holds it up as it lands (end_return); else it does at once.
bool pose_flies(uint8_t* rdram, const recomp_context* ctx, int i) {
    float d2 = 0.0f;
    for (int k = 0; k < 3; k++) {
        const float d = word_float(rdram, kPosOf[k] + 4 * kSlotOf[i]) - word_float(rdram, kPosOf[k]);
        d2 += d * d;
    }
    if (!(d2 >= kFlyNear * kFlyNear)) return false;
    start_flight(rdram, ctx, i, 0, true);
    return true;
}
void follow_pickup(uint8_t* rdram, int i, uint32_t from) {
    if (i == 0) {
        word(rdram, kPickupByte) = (word(rdram, kPickupByte) & 0x00FFFFFFu) | (from & 0xFF000000u);
    } else {
        set_word(i, kPickupByte, (get_word(i, kPickupByte) & 0x00FFFFFFu) | (from & 0xFF000000u));
    }
}

// The health player `person` joins with ("lives"); `late`: with START, not
// at a level's start.
float join_health(uint8_t* rdram, int person, bool late) {
    const Person::Life life = std::exchange(g.people[person].life, Person::Life::None);
    if (const float left = std::exchange(g.people[person].left_with, 0.0f); left > 0.0f) return std::min(left, full_health());
    if (!halberd::settings().coop_deaths_use_lives) return full_health();
    const bool none_left = late && life == Person::Life::None && static_cast<int32_t>(word(rdram, kLives)) <= 1;
    return life == Person::Life::Owed || none_left ? std::ceil(full_health() / 2.0f) : full_health();
}

// Person `person` (not in the game) joins in a free place, or comes back
// after going down or leaving.
void join(uint8_t* rdram, recomp_context* ctx, int person, bool late) {
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: START (player %d)\n", person + 1);
        fflush(stdout);
    }
    int place = 0;
    if (person > 0 && !g.k[person].active) place = person;  // its own place, else any free one
    for (int i = 1; i < kPlayers && place == 0; i++) {
        if (!g.k[i].active) place = i;
    }
    if (place == 0) {
        fprintf(stdout, "[halberd] co-op: no free place for player %d\n", person + 1);
        fflush(stdout);
        return;
    }
    spawn(rdram, ctx, place, person);
    if (!g.k[place].active) return;
    if (person == 0 && lead_person() != 0) g.lead_back = place;  // player 1 again: the lead, once set up
    set_partner_health(place, join_health(rdram, person, late));
    fprintf(stdout, "[halberd] co-op: player %d has %.0f health, lives %d\n", person + 1, health(rdram, place),
            static_cast<int>(word(rdram, kLives)));
    // Test aids: HALBERD_COOP_P2_HP / HALBERD_COOP_LEAD_HP=<health> after a join.
    if (const char* t = std::getenv("HALBERD_COOP_P2_HP"); t != nullptr) set_partner_health(place, std::strtof(t, nullptr));
    // Test aid: HALBERD_COOP_TEST_P2_ABILITY=<power>: a partner joins with that ability.
    if (const char* t = std::getenv("HALBERD_COOP_TEST_P2_ABILITY"); t != nullptr) {
        set_word(place, kKirbyHp + 4, static_cast<uint32_t>(std::atoi(t)));
        set_word(place, kHudPower, static_cast<uint32_t>(std::atoi(t)));
    }
    if (const char* t = std::getenv("HALBERD_COOP_LEAD_HP"); t != nullptr && g_change_hp != nullptr) {
        call_f(rdram, ctx, g_change_hp, std::strtof(t, nullptr) - health(rdram, 0));
    }
}

// A new room (or the level again): the game made its objects anew, the
// lead included. Partner i comes back at the lead's entry, with the health
// and ability it had.
void respawn(uint8_t* rdram, recomp_context* ctx, int i) {
    const uint32_t hp = get_word(i, kKirbyHp), ability = get_word(i, kKirbyHp + 4);
    const int person = g.k[i].person;
    float hpf;
    std::memcpy(&hpf, &hp, sizeof(hpf));
    g.hud_split = 0;  // the room's HUD picture is new
    g.hud_box.clear();
    end_return(rdram, ctx, i, false);  // (its sparkles went with the room)
    g.share = {};
    g.goal_end = 0xFFFFFFFF;
    g.k[i].active = false;
    if (!(hpf > 0.0f) || person < 0) {
        g.k[i].person = -1;
        return;
    }
    spawn(rdram, ctx, i, person, true);
    if (!g.k[i].active) g.k[i].person = -1;
    if (g.k[i].active) {
        set_partner_health(i, hpf);
        set_word(i, kKirbyHp + 4, ability);
        set_word(i, kHudPower, ability);  // as the game does for the lead (game.c)
    }
}

// A life lost (everyone down: the game's own death): the room starts again
// with player 1's Kirby as the game's player, whoever led before (else
// player 2 stayed the lead, player 1 out), and the others who played in
// the level join it again.
void life_lost(uint8_t* rdram, recomp_context* ctx) {
    g.life_lost = false;
    g.final_down = false;
    for (Person& p : g.people) p.life = Person::Life::None, p.left_with = 0.0f;
    g.share = {};  // (the lead's health back to full is no meal to share)
    for (Kirby& k : g.k) k.hp_seen = -1.0f;
    if (lead_person() != 0) {
        g.k[0].person = 0;
        halberd::input_set_lead(0);
        g.hud_split = 0;
    }
    g.lead_back = 0;
    for (int person = 1; person < kPlayers; person++) {
        bool in = false;
        for_partners([&](int i) { in = in || (g.k[i].active && g.k[i].person == person); });
        if (!in && (g.played & (1u << person)) != 0) join(rdram, ctx, person, false);
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: a life lost: player A leads, the others back (played %X)\n", g.played);
        fflush(stdout);
    }
}

void trace_frame(uint8_t* rdram) {
    for_partners([&](int i) {
        if (!alive(rdram, i)) return;
        const uint32_t slot = kSlotOf[i];
        const Pad& pad = g.people[g.k[i].person < 0 ? 0 : g.k[i].person].pad;
        const uint32_t inhale = get_word(i, kNumberInhaling & ~3u), power = get_word(i, kHudPower);
        fprintf(stdout, "[halberd] co-op trace: frame %d, %d windows, P%d action %u, P%d x %.1f y %.1f, P1 x %.1f, pad %04X %+d %+d, hp %d, inhaling %u inhaled %u power %u\n",
                g.frames, g_windows, g.k[i].person + 1, (get_word(i, kKirbyAction & ~3u) >> 16) & 0xFF, g.k[i].person + 1,
                word_float(rdram, kPosX + 4 * slot), word_float(rdram, kPosY + 4 * slot), word_float(rdram, kPosX), pad.held,
                pad.x, pad.y, static_cast<int>(std::lround(health(rdram, i))), inhale & 0xFFFF,
                get_word(i, kNumberInhaling + 2 & ~3u) >> 16, power);
    });
    fflush(stdout);
    g_windows = 0;
}

}  // namespace

void halberd::coop_colours(uint8_t* rdram) {
    game_colours(rdram);
}

void halberd::coop_frame(uint8_t* rdram, recomp_context* ctx) {
    cap_health(rdram);
    for_partners([&](int i) {
        if (g_health_capped && playing(rdram, i) && health(rdram, i) > full_health()) set_partner_health(i, full_health());
    });
    if (g.k[0].person < 0) g.k[0].person = 0;
    update_pads();
    step_out(rdram);
    update_ride(rdram);
    update_targets(rdram);
    scene_frame(rdram);
    spot_frame(rdram, ctx);
    update_dedede(rdram, ctx);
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
    // The crystal pose: everyone's copy of the pickup byte (gKirbyState
    // unk14, which the pose waits on) follows the one that took it, whose
    // the crystal sets; over when the lead's pose is.
    if (word(rdram, kLevelEndKindAt) != 1) {  // the room changes
        g.door_through = false;
        for (Kirby& p : g.k) p.target_set = false;
    }
    if (g.pose) {
        if (!any_active() || byte_at(rdram, kKirbyAction) != kPoseAction) {
            g.pose = false;
        } else {
            const uint32_t from = pickup_word(rdram, g.pose_by);
            for (int i = 0; i < kPlayers; i++) {
                if (i != g.pose_by && (i == 0 || alive(rdram, i))) follow_pickup(rdram, i, from);
            }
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
    for (Person& p : g.people) {
        if (p.cooldown > 0) p.cooldown--;
    }
    const bool in_level = level_played(rdram);
    star_test_aids(rdram, ctx, in_level);
    const bool p1 = word(rdram, kJobKind) == kKirbyJob;
    if (g.stutter > 0) g.stutter--;
    if (g.final_down && word(rdram, kLevelEndKindAt) != 1) g.life_lost = true;
    if (!settings().coop || !in_level) {
        g.life_lost = false;
        g.played = 0;
    }
    if (!settings().coop || !in_level || !p1) {
        end_return(rdram, ctx, 0, in_level && p1);  // the lead's flight (a pit): set down (co-op off), or gone with the level
        forget_footing();
        for_partners([&](int i) {
            if (!g.k[i].active) return;
            if (in_level && p1) puff_out(rdram, ctx, i);  // (co-op turned off)
            despawn(rdram, ctx, i, settings().coop ? "not in a level" : "co-op turned off");
        });
        g.cam_shift[0] = g.cam_shift[1] = g.cam_shift[2] = 0.0f;
        g.cam_target[0] = g.cam_target[1] = g.cam_target[2] = 0.0f;
        g.cam_node = -1;
        for (Kirby& p : g.k) p.down = {};
        g.song_pending = false;
        if (!settings().coop || !in_level) music_release();
        g.final_down = false;
        if (lead_person() != 0 && (!settings().coop || !in_level)) {
            g.k[0].person = 0;  // the controllers back as they were for the next level
            halberd::input_set_lead(0);
        }
        return;
    }
    update_camera_shift(rdram);
    if (g.life_lost && word(rdram, kLevelEndKindAt) == 1 && health(rdram, 0) > 0.0f) life_lost(rdram, ctx);
    g.played |= 1u << lead_person();
    for_partners([&](int i) {
        if (g.k[i].active && g.k[i].person >= 0) g.played |= 1u << g.k[i].person;
    });
    // A partner took a boss's crystal (it ran as the partner's then): the
    // lead holds it up too, and the others beside it.
    if (g.pose_lead_pending) {
        g.pose_lead_pending = false;
        const int by = g.pose_by;
        if (g_crystal_pose != nullptr && by != 0 && playing(rdram, by) && !g.k[by].ret.active && !going_down(0)) {
            start_flight(rdram, ctx, by, 0);  // (its own pose goes on once it lands by the lead)
            call(rdram, ctx, g_crystal_pose, 0);
            follow_pickup(rdram, 0, pickup_word(rdram, by));
            for_partners([&](int i) {
                if (i == by || !playing(rdram, i) || g.k[i].ret.active) return;
                if (pose_flies(rdram, ctx, i)) return;
                catch_up(rdram, i);
                follow_pickup(rdram, i, pickup_word(rdram, by));
                enter(rdram, i, false);
                call(rdram, ctx, g_crystal_pose, 0);
                leave(rdram);
            });
            g.pose = true;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: crystal pose for everyone (player %d's)\n", g.k[by].person + 1);
                fflush(stdout);
            }
        }
    }
    if (g.goal_prizes_restore) {  // the goal game's prizes, which a partner's start forgot
        g.goal_prizes_restore = false;
        for (uint32_t i = 0; i < 7; i++) {
            if (g.goal_prizes[i] != 0 && word(rdram, kGoalPrizes + 4 * i) == 0) word(rdram, kGoalPrizes + 4 * i) = g.goal_prizes[i];
        }
    }
    if (const int i = g.lead_back; i != 0 && g.k[i].fresh_windows == 0 && playing(rdram, i) && !g.k[i].ret.active && !g.k[0].ret.active) {
        g.lead_back = 0;
        if (lead_person() != 0 && g.k[i].person == 0) swap_roles(rdram, i);  // player 1 leads again (the camera, the enemies, its controller)
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: player A leads again\n");
            fflush(stdout);
        }
    }
    // A partner went into a door (its own turn: the door's state is in its
    // copy of the player globals): it leads through it, as the game's player.
    if (const int i = std::exchange(g.partner_boards, 0); i != 0 && g.partner_door == 0 && !g.k[0].ret.active && !going_down(0)) {
        if (playing(rdram, i) && !g.k[i].ret.active && !held(i)) {
            swap_roles(rdram, i);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d walked up to a ride and leads\n", lead_person() + 1);
                fflush(stdout);
            }
        }
    }
    if (const int i = g.partner_door; i != 0 && !g.k[0].ret.active) {
        g.partner_door = 0;
        if (playing(rdram, i) && !g.k[i].ret.active) {
            swap_roles(rdram, i);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: the partner took a door and leads\n");
                fflush(stdout);
            }
        }
    }
    update_gulp(rdram, ctx);
    update_caught(rdram, ctx);
    update_spat(rdram, ctx);
    thrown_hits(rdram, ctx);
    update_boss_join(rdram);
    undo_level_end(rdram);
    for (int i = 0; i < kPlayers; i++) {
        if (going_down(i)) update_down(rdram, ctx, i);
    }
    update_song(rdram, ctx);
    keep_footing(rdram);
    if (g.lead_fell) {  // a pit for the lead with a partner playing: one health, back to the partner (as a star)
        g.lead_fell = false;
        int i = 0;  // one standing, else one not on its way itself, else any
        for (int pass = 0; pass < 3 && i == 0; pass++) {
            for_partners([&](int p) {
                if (i == 0 && playing(rdram, p) && !held(p) && (pass > 1 || !g.k[p].ret.active) && (pass > 0 || !in_air(rdram, p))) i = p;
            });
        }
        if (i != 0 && !g.k[0].ret.active) {
            if (health(rdram, 0) <= 1.0f) {
                begin_down(rdram, ctx, 0, word(rdram, kGObjOf), false);  // (its last health went meanwhile)
            } else {
                if (g_change_hp != nullptr) call_f(rdram, ctx, g_change_hp, -1.0f);
                if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kHurtSound);
                pit_flight(rdram, ctx, 0, i);
            }
        }
    }
    bool respawned = false;
    for_partners([&](int i) {
        if (g.k[i].active && !going_down(i) && !alive(rdram, i)) {
            respawn(rdram, ctx, i);
            respawned = true;
        }
    });
    if (respawned) g.door_in = 0;  // the new room: everyone comes out of its door with the lead (scene_frame)
    if (respawned) end_return(rdram, ctx, 0, false);  // (the lead made anew too)
    if (respawned) forget_footing();
    if (respawned) return;
    for (int i = 0; i < kPlayers; i++) {
        if (g.k[i].ret.active) update_return(rdram, ctx, i);  // on its way as a star (the lead too, from a pit)
    }
    start_frame(rdram, ctx);  // a level's start: everyone in
    // START joins (or comes back), for a player not in the game.
    for (int person = 0; person < kPlayers; person++) {
        Person& who = g.people[person];
        bool in = lead_person() == person;
        for_partners([&](int i) { in = in || (g.k[i].active && g.k[i].person == person); });
        if (in) continue;
        // Test aid: HALBERD_COOP_TEST_JOIN_Y=<height>: player 2 joins once the lead is that high (once).
        static bool test_joined = false;
        const char* tj = person == 1 && !test_joined ? std::getenv("HALBERD_COOP_TEST_JOIN_Y") : nullptr;
        const bool test_join = tj != nullptr && word_float(rdram, kPosY) >= std::strtof(tj, nullptr) && word_float(rdram, kPosY) < 9999.0f;
        if (start_lost(rdram, person)) {
            if ((who.pad.pressed & 0x1000) != 0) {
                fprintf(stdout, "[halberd] co-op: START: player %d went down in this run of the Boss Battles: out until it ends\n", person + 1);
                fflush(stdout);
            }
            continue;
        }
        if (((who.pad.pressed & 0x1000) != 0 || test_join) && who.cooldown == 0) {
            test_joined = test_joined || test_join;
            join(rdram, ctx, person, true);
            start_out(person, false);
            who.start_held = 0;
        } else if ((who.pad.pressed & 0x1000) != 0) {
            start_refused(person, who.cooldown);
        }
    }
    // The option on, a player whose controller is unplugged (and stays so for a second)
    // leaves, as one who holds START; the lead once another player leads.
    for (int n = 0; n < kPlayers; n++) {
        Person& p = g.people[n];
        const bool plugged = halberd::input_player_plugged(n);
        p.plugged = p.plugged || plugged;
        p.unplugged = halberd::settings().coop_leave_on_unplug && p.plugged && !plugged ? std::min(p.unplugged + 1, kUnpluggedLeaves) : 0;
    }
    if (g.people[lead_person()].unplugged >= kUnpluggedLeaves && !going_down(0) && !g.k[0].ret.active && !held(0) && !holding(0) &&
        !lead_in_scene(rdram) && !g.pose && g.door_in == 0) {
        const int on = first_playing(rdram, true);
        if (on != 0 && !g.k[on].ret.active && !holding(on) && g.k[on].fresh_windows == 0 &&
            g.people[std::max(0, g.k[on].person)].unplugged < kUnpluggedLeaves) {
            swap_roles(rdram, on);
        }
    }
    for_partners([&](int i) {
        Kirby& p = g.k[i];
        if (!playing(rdram, i) || p.ret.active) return;
        if (std::exchange(p.squeezed, false)) {  // (coop_around_crush)
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d out from under a closing door\n", std::max(0, p.person) + 1);
                fflush(stdout);
            }
            catch_up(rdram, i);
            return;
        }
        if (p.fell) {  // a pit: one health, and back to the lead
            p.fell = false;
            const float hp = health(rdram, i) - 1.0f;
            if (hp <= 0.0f) {
                begin_down(rdram, ctx, i, word(rdram, kGObjOf + 4 * kSlotOf[i]), false);
                return;
            }
            set_partner_health(i, hp);
            if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kHurtSound);
            pit_flight(rdram, ctx, i, 0);  // out of the pit to the lead, as a star
            return;
        }
        Person& who = g.people[p.person < 0 ? 0 : p.person];
        who.start_held = (who.pad.held & 0x1000) ? who.start_held + 1 : 0;
        const bool gone = who.unplugged >= kUnpluggedLeaves;
        if (who.start_held >= 60 || gone) {  // two seconds
            scene_partner_left(p.person);
            if (p.person >= 0) g.played &= ~(1u << p.person);
            start_out(p.person, true);
            if (p.person >= 0) g.people[p.person].left_with = std::max(1.0f, health(rdram, i));
            puff_out(rdram, ctx, i);
            despawn(rdram, ctx, i, gone ? "controller unplugged" : "dropped out");
            return;
        }
        const uint32_t slot = kSlotOf[i];
        const float dx = word_float(rdram, kPosX + 4 * slot) - word_float(rdram, kPosX);
        const float dy = word_float(rdram, kPosY + 4 * slot) - word_float(rdram, kPosY);
        const float dz = word_float(rdram, kPosZ + 4 * slot) - word_float(rdram, kPosZ);
        // Far apart, whether or not both are in the picture (a spiral stair
        // shows the partner across it, far along the path).
        const bool too_far = dx * dx + dy * dy + dz * dz > kFarApart * kFarApart || !std::isfinite(dx + dy + dz);
        p.far_frames = too_far ? p.far_frames + 1 : 0;
        p.offscreen_frames = (on_screen(rdram, slot) && on_screen(rdram, 0)) ? 0 : p.offscreen_frames + 1;
        // A boss's arena: never for being far apart, and out of the picture only
        // for longer with the lead in it (Acro's climb scrolls on and can leave
        // a Kirby behind; an arena like Whispy Woods' is all in the picture).
        const bool boss = boss_fight(rdram);
        if (boss) p.far_frames = 0;
        if (boss && !on_screen(rdram, 0)) p.offscreen_frames = 0;
        if (held(i) || holding(i) || word(rdram, kCaught + 4 * slot) != 0 || g.door_in != 0) p.far_frames = p.offscreen_frames = 0;
        if (ring_node(rdram, word(rdram, kRailNode))) p.far_frames = p.offscreen_frames = 0;  // (the arenas of 1-4 and 2-5: across the ring is no reason)
        if (goal_room(rdram)) p.far_frames = p.offscreen_frames = 0;  // (its own camera; each walks in from off screen)
        if (lead_boards(rdram)) p.far_frames = p.offscreen_frames = 0;  // (it flies to its seat once the lead sits, "dedede")
        if ((p.far_frames > 15 || p.offscreen_frames > (boss ? kBossOffscreen : 15)) && !in_air(rdram, 0)) {  // either off screen, or far apart, for half a second (once the lead stands: not over a gap)
            p.far_frames = 0;
            p.offscreen_frames = 0;
            start_return(rdram, ctx, i);
        }
    });
    if (!any_active()) return;
    friendly_fire(rdram, ctx);
    update_smooch(rdram, ctx);
    if (!any_gulp()) update_share(rdram, ctx);
    pass_powers(rdram, ctx);
    draw_split_hud(rdram, ctx);
    g.frames++;
    // Test aids: HALBERD_COOP_TEST_EAT=<frame>[:<place>][,...]: the lead (or
    // that partner) gains 2 health then, as food would;
    // HALBERD_COOP_TEST_CANDY (the same form): takes the invincibility candy
    // then (as func_80121F14 does).
    auto test_places = [&](const char* name, auto&& f) {
        const char* t = std::getenv(name);
        for (const char* p = t; p != nullptr && *p != '\0';) {
            char* end = nullptr;
            const long at = std::strtol(p, &end, 10);
            const int i = *end == ':' ? std::clamp(std::atoi(end + 1), 0, kPlayers - 1) : 0;
            if (at == g.frames && (i == 0 || playing(rdram, i))) f(i);
            p = std::strchr(end, ',');
            if (p != nullptr) p++;
        }
    };
    test_places("HALBERD_COOP_TEST_EAT", [&](int i) {
        if (i == 0) {
            if (g_change_hp != nullptr) call_f(rdram, ctx, g_change_hp, 2.0f);
        } else {
            set_partner_health(i, std::min(full_health(), health(rdram, i) + 2.0f));
        }
    });
    // HALBERD_COOP_TEST_HIT (the same form, the lead only): it loses 1 health.
    test_places("HALBERD_COOP_TEST_HIT", [&](int i) {
        if (i == 0 && g_change_hp != nullptr) call_f(rdram, ctx, g_change_hp, -1.0f);
    });
    // HALBERD_COOP_TEST_KO (the same form), or fly: the lead's death, ten
    // frames into a partner's flight back: out of health as an enemy's last
    // hit leaves Kirby (func_801105E8).
    auto out_of_health = [&](int i) {
        if (i != 0) enter(rdram, i);
        word(rdram, kKirbyHp) = word(rdram, kHpOfSlot) = 0;
        word(rdram, kHudHpTarget) = 0;
        byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
        word(rdram, kKsActionChange) = 0x16;
        byte_at(rdram, kKirbyAction) = 0x17;
        word(rdram, kKsHurt) |= 1u;
        word(rdram, kKnockDir) = 1u;
        if (i != 0) leave(rdram);
    };
    // flypit: the same as a pit takes it, 400 below where it stood.
    const char* ko = std::getenv("HALBERD_COOP_TEST_KO");
    if (const char* t = ko; t != nullptr && std::strncmp(t, "fly", 3) == 0) {
        static bool done = false;
        for_partners([&](int i) {
            if (done || !g.k[i].ret.active || g.k[i].ret.frame != 10) return;
            done = true;
            if (std::strcmp(t, "flypit") != 0) {
                out_of_health(0);
                return;
            }
            word(rdram, kPosY) = float_bits(word_float(rdram, kPosY) - 400.0f);
            byte_at(rdram, kPositionState + 3) = 0;
            begin_down(rdram, ctx, 0, word(rdram, kGObjOf), false);
        });
    } else {
        test_places("HALBERD_COOP_TEST_KO", out_of_health);
    }
    // HALBERD_COOP_TEST_PIT (the same form): that Kirby counts as fallen
    // into a pit then (a partner: one health and the star to the lead; the
    // lead: the star to the first partner).
    test_places("HALBERD_COOP_TEST_PIT", [&](int i) {
        if (i == 0) {
            g.lead_fell = true;
        } else {
            g.k[i].fell = true;
        }
    });
    test_places("HALBERD_COOP_TEST_CANDY", [&](int i) {
        if ((ks_get(rdram, i, kKsCandyOn, 1) & 1) == 0) {
            ks_set(rdram, i, kKsCandyOn, 1, ks_get(rdram, i, kKsCandyOn, 1) | 1);
        } else {
            ks_set(rdram, i, kKsCandyLeft, 2, kCandyFrames);
        }
        ks_set(rdram, i, kKsCandyTaken, 4, ks_get(rdram, i, kKsCandyTaken, 4) & ~1u);
    });
    // Test aid: HALBERD_COOP_TEST_RAIL=<frame>:<place>[,...]: that partner's
    // piece of path one past the room's last then (rail_check puts it back).
    test_places("HALBERD_COOP_TEST_RAIL", [&](int i) {
        const uint32_t table = word(rdram, kTrackTable);
        if (i != 0 && in_kseg0(table)) word(rdram, kRailNode + 4 * kSlotOf[i]) = word(rdram, table);
    });
    // Test aid: HALBERD_COOP_TEST_DOWN=<frame>:<place>[,...]: that partner
    // loses its last health then, as a pit takes it (down at once); place
    // 0, the lead: a pit with its last health.
    if (const char* t = std::getenv("HALBERD_COOP_TEST_DOWN"); t != nullptr) {
        for (const char* p = t; *p != '\0'; p += *p == ',') {
            char* end = nullptr;
            const long at = std::strtol(p, &end, 10);
            const int i = *end == ':' ? std::clamp(static_cast<int>(std::strtol(end + 1, &end, 10)), 0, kPlayers - 1) : 1;
            if (end == p) break;
            p = end;
            if (at == g.frames && (i == 0 ? first_playing(rdram) != 0 : playing(rdram, i)) && !going_down(i)) {
                if (i != 0) set_partner_health(i, 0.0f);
                begin_down(rdram, ctx, i, word(rdram, kGObjOf + 4 * kSlotOf[i]), false);
            }
        }
    }
    if (g_trace && g.frames % 30 == 0) trace_frame(rdram);
}

// omGUpdateObj(GObj*) and omGDispatchProc(GObjProcess*): the object
// manager running an object's update or one of its processes.
namespace {

// Runs an object's update or process: a partner and what it made in the
// partner's place; anything else as it is, except that an enemy caught
// with a partner's inhale counts on that partner (the catch, in the
// enemy's own run, adds to gKirbyState.numberInhaling and makes the
// partner's slot its parent). `next`: what the object manager's call
// returns (the next object or process in its list), which it walks on
// with; a call left out returns it.
void run_object(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t next) {
    auto skip = [&] { ctx->r2 = static_cast<gpr>(static_cast<int32_t>(next)); };
    if (g.stutter > 0 || smooch_holds(gobj)) {  // the moment's freeze when a Kirby goes down; a kiss (smooch)
        skip();
        return;
    }
    if (const int i = partner_of_gobj(gobj); i != 0) {
        if (dedede_aboard(i)) {  // on King Dedede ("dedede")
            skip();
            return;
        }
        if (g.k[i].ret.active || held(i) || scene_holds(rdram, i) || spat_holds(i)) {  // flying back as a star, in another Kirby's mouth (or its star), a scene, its turn out of an enemy ("spat out"): held
            skip();
            return;
        }
        rail_check(rdram, i);  // (on a piece of this room's path)
        const bool fresh = g.k[i].fresh_windows > 0;
        // A new Kirby comes out of a door (func_8016BF60_ovl3: action 0x47)
        // when D_800BE4FC is 2, which the lead's path may have set since the
        // lead's own start (4-2 starts with a fall, on a piece of path that
        // ends in a door): unless the lead came out of one, it starts as the
        // lead did.
        constexpr uint32_t kDoorOutAction = 0x47;
        const uint32_t reached = word(rdram, kDoorTarget[4]);
        const bool no_door = fresh && reached == 2 && word(rdram, 0x800DDC50) != kDoorOutAction;  // (kFuncOf, below)
        if (no_door) word(rdram, kDoorTarget[4]) = 0;
        enter(rdram, i);
        ride_pad(rdram, i);
        original(rdram, ctx);
        leave(rdram);
        if (no_door) word(rdram, kDoorTarget[4]) = reached;
        // Its first windows: on the lead's spot (plyInit puts it at the height
        // of its piece of path's end, func_800F88C8: in a tall room, the top).
        // Not in the goal room's game, which starts each Kirby walking in by
        // itself (catch_up's stop would leave it standing there for good).
        if (fresh && alive(rdram, i) && !goal_room(rdram)) {
            catch_up(rdram, i);
            spot_fresh(rdram, ctx, i);  // (and from there to its spot beside it: "spots")
        }
        if (g.k[i].active) keeby_slot(rdram, kSlotOf[i], true, g.k[i].person);
        spat_seen(rdram, i);
        return;
    }
    if (const int i = owned_by(rdram, gobj); i != 0) {
        const uint32_t slot = word(rdram, gobj + kGObjObjId), own = kSlotOf[i];
        const int person = g.k[i].person;
        enter(rdram, i, false);
        word(rdram, kParentOf + 4 * slot) = 0;  // its parent is "the player" for the call
        const uint16_t inhaling = half(rdram, kNumberInhaling);
        original(rdram, ctx);
        const uint32_t parent = word(rdram, kParentOf + 4 * slot);
        if (parent == 0) {
            word(rdram, kParentOf + 4 * slot) = own;
        } else if (parent == own) {  // (the lead's, for the call)
            other_caught(rdram, i, 0, slot, inhaling);
        } else if (const int j = partner_of_slot(parent); j != 0 && j != i) {
            other_caught(rdram, i, j, slot, inhaling);
        }
        leave(rdram);
        if (slot < kSlots && word(rdram, kParentOf + 4 * slot) == own) keeby_slot(rdram, slot, false, person);
        return;
    }
    if (!g.swapped && gobj != 0 && (g.k[0].ret.active || spat_holds(0)) && gobj == word(rdram, kGObjOf)) {  // the lead flying as a star (a pit), its turn out of an enemy: held
        skip();
        return;
    }
    if (!g.swapped && gobj != 0 && gobj == word(rdram, kGObjOf)) ride_pad(rdram, 0);  // ("ride")
    if (!g.swapped && gobj != 0 && gobj == word(rdram, kGObjOf)) dedede_pad(rdram);   // ("dedede")
    const int lead = lead_person();
    auto lead_colours = [&](uint32_t slot) {  // slot 0's and what it makes
        if (!recoloured(lead) || !level_played(rdram)) return;
        if (slot == 0) {
            keeby_slot(rdram, 0, true, lead);
        } else if (word(rdram, kParentOf + 4 * slot) == 0) {
            keeby_slot(rdram, slot, false, lead);
        }
    };
    if (g.swapped || gobj == 0 || (!any_active() && lead == 0)) {
        original(rdram, ctx);
        if (g.swapped || gobj == 0 || !recoloured(0)) return;
        if (const uint32_t slot = word(rdram, gobj + kGObjObjId); slot < kSlots) lead_colours(slot);
        return;
    }
    const uint16_t inhaling = half(rdram, kNumberInhaling);
    run_enemy(rdram, ctx, original, gobj);  // (an enemy may go for a partner: "targets")
    if (gobj == word(rdram, kGObjOf)) spat_seen(rdram, 0);
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot >= kSlots) return;
    lead_colours(slot);
    const uint16_t now = half(rdram, kNumberInhaling);
    const int by = partner_of_slot(word(rdram, kParentOf + 4 * slot));
    if (now != inhaling && by != 0) {
        half(rdram, kNumberInhaling) = inhaling;
        swap_region(rdram, by, kNumberInhaling & ~3u, 4);
        half(rdram, kNumberInhaling) = static_cast<uint16_t>(half(rdram, kNumberInhaling) + (now - inhaling));
        swap_region(rdram, by, kNumberInhaling & ~3u, 4);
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
    if (ride_process(rdram, ctx, proc, gobj)) {  // a rider in the Dedede ride's pose ("ride")
        ctx->r2 = static_cast<gpr>(static_cast<int32_t>(word(rdram, proc + 8)));
        return;
    }
    run_object(rdram, ctx, original, gobj, proc != 0 ? word(rdram, proc + 8) : 0);  // GObjProcess.nextPriProc
    if (gobj != 0) {
        for (const Kirby& p : g.k) {
            if (p.down.active && gobj == p.down.gobj) undo_level_end(rdram);  // right as its death set it
        }
    }
}

// The crystal pose's side for a partner: place 1 to the lead's left (on
// screen), 2 to its right, 3 further left.
constexpr float kPoseSide[kPlayers] = {0.0f, -1.0f, 1.0f, -2.0f};

// func_80123354(GObj*): Kirby's draw. A partner is drawn in its own light
// (its own hurt blink), which its update wrote into its copy.
void halberd::coop_around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const int i = partner_of_gobj(gobj);
    if (scene_hides(rdram, i)) return;
    const bool partner = i != 0 && !g.k[i].globals.empty();
    if (!g.swapped && gobj != 0) {  // each player's colours, wherever they are
        if (recoloured(lead_person()) && gobj == word(rdram, kGObjOf)) keeby_slot(rdram, 0, true, lead_person());
        if (partner) keeby_slot(rdram, kSlotOf[i], true, g.k[i].person);
        if (i == 0) helper_colours(rdram, gobj);  // (a helper's Kirby is the lead's, "dedede")
    }
    if (partner) swap_region(rdram, i, kLight, kLightSize);
    // A partner is drawn a little to Kirby's left, away from the camera on
    // the ground plane (the view x projection's depth row), each a little
    // further, so where they overlap one clips into the other instead of
    // flickering. Only the model's root position while it is drawn: where
    // it is stays the same.
    const uint32_t dobj = partner ? word(rdram, gobj + kGObjDObj) : 0;
    uint32_t saved_x = 0, saved_z = 0;
    if (dobj != 0) {
        const float wx = word_float(rdram, kViewProjection + 4 * 3), wz = word_float(rdram, kViewProjection + 4 * 11);
        const float len = std::sqrt(wx * wx + wz * wz);
        saved_x = word(rdram, dobj + kDObjPosX);
        saved_z = word(rdram, dobj + kDObjPosZ);
        const float side = kPartnerSide * static_cast<float>(i);
        if (len > 1e-6f && std::isfinite(len)) {
            word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + side * wx / len);
            word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + side * wz / len);
        }
        spot_glide(i, rdram, dobj);  // (after a scene: from its copy's place, "spots")
        // Everyone holding up a boss's crystal: side by side, the lead in
        // the middle (kPoseSide).
        const float rx = word_float(rdram, kViewProjection), rz = word_float(rdram, kViewProjection + 4 * 8);
        const float rlen = std::sqrt(rx * rx + rz * rz);
        if (g.pose && rlen > 1e-6f && std::isfinite(rlen)) {
            word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + kPoseSide[i] * kWinSide * rx / rlen);
            word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + kPoseSide[i] * kWinSide * rz / rlen);
        }
    }
    // A model linked at absolute addresses (the goal room's) is drawn from
    // its parts' display lists, not through segment 4: those that are in the
    // model are pointed at the player's copy while it is drawn.
    uint32_t redirected[64][2];
    int n_redirected = 0;
    int person = 0;
    const uint32_t keeby = person_slot(rdram, gobj, person);
    if (keeby != 0xFFFFFFFF) {
        const uint32_t copy = word(rdram, kModelOf + 4 * keeby), src = g.slot_model[keeby];
        if (src != 0 && is_copy(copy)) {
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
    ride_draw(rdram, gobj, true);  // a rider on its carrier's head ("ride")
    original(rdram, ctx);
    ride_draw(rdram, gobj, false);
    if (keeby != 0xFFFFFFFF) keeby_emitted(rdram, emitted_from, word(rdram, kDisplayListHead), 0, person);
    for (int r = 0; r < n_redirected; r++) word(rdram, redirected[r][0] + kDObjDisplayList) = redirected[r][1];
    if (dobj != 0) {
        word(rdram, dobj + kDObjPosX) = saved_x;
        word(rdram, dobj + kDObjPosZ) = saved_z;
    }
    if (partner) swap_region(rdram, i, kLight, kLightSize);
    scene_draw(rdram, ctx, original, gobj);
    dedede_draw(rdram, ctx, original, gobj);  // the riders on King Dedede
}

// func_801105E8(attacker, body, contact): a hit on a player body. Run in
// the partner's place when the body is a partner's.
void halberd::coop_around_hurt(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t body = static_cast<uint32_t>(ctx->r5);
    const uint32_t owner = body != 0 ? word(rdram, body) : 0xFFFFFFFF;
    for (int i = 0; i < kPlayers; i++) {
        if (going_down(i) && owner == kSlotOf[i]) return;  // going down: nothing more
    }
    const int i = g.swapped || body == 0 ? 0 : partner_of_slot(owner);
    if (i == 0) {
        original(rdram, ctx);
        return;
    }
    enter(rdram, i);
    word(rdram, body) = 0;
    bool guarded = word_float(rdram, kKirbyHp) <= 0.0f || byte_at(rdram, kKirbyAction) == 0x15;
    if (!guarded && g_kirby_guarded != nullptr) {
        guarded = call(rdram, ctx, g_kirby_guarded, 0) != 0;
    }
    if (!guarded) {
        original(rdram, ctx);
    }
    word(rdram, body) = kSlotOf[i];
    leave(rdram);
}

namespace {

// A hit list entry for a partner (or what it made), when the list or the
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
// While another Kirby plays on, a pit costs one health and brings the
// Kirby back by the others; with no health left it goes down (out at once).
void halberd::coop_around_crush(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    // A partner that came in with the lead may stand under the door closing
    // behind them (5-4's fourth room; the game keeps its own Kirby clear of it):
    // to the lead instead of crushed.
    constexpr uint32_t kSqueezed[] = {0x8012E8A4, 0x8012E8A8, 0x8012E8AC, 0x8012E8B0};  // gKirbyState: ceiling, floor, right, left
    constexpr int kArriving = 150;
    if (settings().coop && g.swapped && g.frames < kArriving && !going_down(g.in) &&
        ((word(rdram, kSqueezed[0]) != 0 && word(rdram, kSqueezed[1]) != 0) || (word(rdram, kSqueezed[2]) != 0 && word(rdram, kSqueezed[3]) != 0))) {
        word(rdram, kSqueezed[0]) = word(rdram, kSqueezed[2]) = 0;
        g.k[g.in].squeezed = true;
        return;
    }
    original(rdram, ctx);
}

void halberd::coop_around_lost(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (dedede_carries(rdram)) {  // everyone aboard King Dedede: the game's own
        original(rdram, ctx);
        return;
    }
    if (settings().coop && any_active() && !g.final_down) {
        const uint32_t self = word(rdram, kOmCurrentObj);
        if (g.swapped) {  // a partner (its own health is in place)
            const int i = g.in;
            if (word_float(rdram, kKirbyHp) > 0.0f) {
                g.k[i].fell = true;
                return;
            }
            if (!going_down(i)) {
                begin_down(rdram, ctx, i, self, false);
                return;
            }
            if (in_down(rdram) == i) return;  // its own fall while going down
        } else if (first_playing(rdram) != 0) {
            if (health(rdram, 0) > 1.0f) {
                g.lead_fell = true;
            } else {
                begin_down(rdram, ctx, 0, self, false);
            }
            return;
        } else if (in_down(rdram) >= 0) {
            return;  // its own fall while going down
        }
    }
    if (any_down() || g.song_pending) g.final_down = true;  // with the others down too: the level ends
    original(rdram, ctx);
}

// func_80176490_ovl3: Kirby's death process, for the action out of health
// ends in (func_801DC460_ovl17 in the last boss's fight). While another Kirby plays on it runs as a down (see "lives"):
// the wraps below leave out what would end the level.
void halberd::coop_around_death(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const int i = g.swapped ? g.in : 0;
    if (dedede_carries(rdram)) g.final_down = true;  // everyone aboard a helper: the game's own ("dedede")
    if (settings().coop && any_active() && !g.final_down && !going_down(i) && (i != 0 || first_playing(rdram) != 0)) {
        begin_down(rdram, ctx, i, word(rdram, kOmCurrentObj), true);
    } else if ((any_down() || g.song_pending) && !going_down(i)) {
        g.final_down = true;  // with the others down too: the level ends
    }
    original(rdram, ctx);
}

// func_801E0A74_ovl17: the last boss is made, by Kirby's own start in its
// fight (func_801DB1E0_ovl17). A partner's start would make one more.
void halberd::coop_around_last_boss_made(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop) word(rdram, kShadow) = 0;  // (nobody's shadow is made there: the one from the room before)
    if (settings().coop && g.swapped) return;
    original(rdram, ctx);
}

// func_801DBA8C_ovl17: Kirby's frame in that fight. A partner's first one
// (it came in, or came back) puts it behind the lead, and it flies out to
// the side from there.
void halberd::coop_around_last_boss_tick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && g.swapped && g.in > 0) {
        if (g.k[g.in].beside < 0 && last_boss(rdram, kSlotOf[g.in])) fly_behind(rdram, 0, kSlotOf[g.in], g.in);
        fly_out(rdram, 0, g.in);
        // Nothing there sets a Kirby's light (kLight): the room's, the lead's.
        const long light = globals_at(kLight, kLightSize);
        for (uint32_t b = 0; b < kLightSize && light >= 0; b++) byte_at(rdram, kLight + b) = g.k[g.in].globals[light + b];
    }
    original(rdram, ctx);
}

// func_801DC98C_ovl17: the camera there, behind the lead (slot 0's angles
// and place) and ahead of it where the first controller steers. With
// partners playing it is behind the middle of everyone, looks ahead only
// where they all steer, and backs off, then widens its picture, until all
// are in it: no further than the game's own goes (as the fight is won), or
// the rings around the place would come between. A player coming in or
// going is taken in, or let go, over kCamJoin frames, and it turns no
// faster than kCamTurn. A player's start in the fight sets the camera as at
// the fight's (func_801DB1E0_ovl17): kept as it was.
void halberd::coop_around_last_boss_camera(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    using Way = std::array<float, 3>;
    constexpr uint32_t kFight = 0x800D7098;     // D_800D7098.unk0: 0 the fight, 1 won, 2 its opening
    constexpr uint32_t kDistance = 0x800D7168;  // the camera's from the boss (1200; a Kirby's is 800)
    constexpr uint32_t kPicture = 0x800D7158;   // its height's angle, in degrees (30)
    constexpr uint32_t kLean = 0x801E56D0, kLeanWords = 8;  // D_801E56D0..EC: how it looks ahead now
    constexpr uint32_t kView = 0x800D7B20, kViewWords = 6;  // D_800D7B20: where it was
    constexpr float kRound = 800.0f, kFarthest = 1500.0f, kCamJoin = 45.0f, kCamEase = 0.08f, kCamTurn = 0.035f;
    constexpr float kWide = 4.0f / 3.0f, kRad = 3.14159265f / 180.0f;
    constexpr float kRoomX = 55.0f, kRoomY = 80.0f;  // a Kirby and its Ribbon, and what is kept free around them
    constexpr uint32_t kSteer = 0x0F00;
    static struct {
        bool on = false;
        float weight[kPlayers] = {}, back = 0.0f, wider = 0.0f;
        Turn turn[kPlayers] = {};
        Way ahead{}, up{};
        uint32_t lean[kLeanWords] = {}, view[kViewWords] = {};
    } cam;
    if (!settings().coop || word(rdram, kFight) == 2 || word(rdram, kLevelEnd) == 1) {
        cam.on = false;
        original(rdram, ctx);
        return;
    }
    if (g.swapped) {  // (a partner's object waits in its window: its slot 0 is not the lead)
        if (!cam.on) original(rdram, ctx);
        return;
    }
    bool in[kPlayers] = {};
    uint32_t steer = kSteer;
    int count = 0;
    const auto take = [&](int i) {
        const int person = std::max(0, i == 0 ? lead_person() : g.k[i].person);
        if (!last_boss(rdram, kSlotOf[i]) || going_down(i) || g.k[i].ret.active || (i != 0 && g.k[i].beside < 0)) return;
        in[person] = true;
        cam.turn[person] = fly_turn(rdram, kSlotOf[i]);
        steer &= i == 0 ? half(rdram, kPlayerController0) : g.people[person].pad.held;
        count++;
    };
    take(0);
    for_partners([&](int i) {
        if (playing(rdram, i)) take(i);
    });
    const bool fresh = !cam.on;
    if (count == 0) {
        if (fresh) {
            original(rdram, ctx);
            return;
        }
        steer = 0;  // (everyone going down: it stays)
    }
    float weight[kPlayers] = {};
    Way ahead{}, up{};
    for (int p = 0; p < kPlayers; p++) {
        if (count != 0) {
            cam.weight[p] = fresh ? (in[p] ? 1.0f : 0.0f) : std::clamp(cam.weight[p] + (in[p] ? 1.0f : -1.0f) / kCamJoin, 0.0f, 1.0f);
        }
        weight[p] = cam.weight[p] * cam.weight[p] * (3.0f - 2.0f * cam.weight[p]);
        for (int c = 0; c < 3; c++) {
            ahead[c] += weight[p] * cam.turn[p][2][c];
            up[c] += weight[p] * cam.turn[p][1][c];
        }
    }
    const auto dot = [](const Way& a, const Way& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const auto unit = [&](Way& a) {  // (false: nothing to point along)
        const float n = std::sqrt(dot(a, a));
        if (!(n > 0.02f)) return false;
        for (float& v : a) v /= n;
        return true;
    };
    const auto square = [&](Way& u, const Way& z) {
        const float t = dot(u, z);
        for (int c = 0; c < 3; c++) u[c] -= t * z[c];
        return unit(u);
    };
    // Toward the middle, and as it stands with none (across the boss from each other).
    const auto toward = [&](Way& now, Way want, float most) {
        const float angle = std::acos(std::clamp(dot(now, want), -1.0f, 1.0f));
        if (angle <= most) {
            now = want;
            return;
        }
        if (!square(want, now)) return;
        for (int c = 0; c < 3; c++) now[c] = now[c] * std::cos(most) + want[c] * std::sin(most);
        unit(now);
    };
    const bool middle = unit(ahead) && square(up, ahead);
    if (fresh) {
        if (!middle) {
            original(rdram, ctx);
            return;
        }
        cam.ahead = ahead;
        cam.up = up;
        cam.back = cam.wider = 0.0f;
    } else {
        if (middle) {
            toward(cam.ahead, ahead, kCamTurn);
            toward(cam.up, up, kCamTurn);
        }
        if (!square(cam.up, cam.ahead)) cam.up = {cam.ahead[1], cam.ahead[2], cam.ahead[0]}, square(cam.up, cam.ahead);
        for (uint32_t w = 0; w < kLeanWords; w++) word(rdram, kLean + 4 * w) = cam.lean[w];
        for (uint32_t w = 0; w < kViewWords; w++) word(rdram, kView + 4 * w) = cam.view[w];
    }
    const Way& z = cam.ahead;
    const Way& y = cam.up;
    const Way x = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0]};
    const float distance = word_float(rdram, kDistance), picture = word_float(rdram, kPicture);
    const float own = std::tan(picture * 0.5f * kRad);  // half its height, per unit of depth
    const auto reach = [&](int p) {  // half the height a player needs, in units
        const Way& at = cam.turn[p][2];
        return std::max((kRound * std::fabs(dot(at, x)) + kRoomX) / kWide, kRound * std::fabs(dot(at, y)) + kRoomY);
    };
    float needed = distance, height = own;
    for (int p = 0; p < kPlayers; p++) {
        needed = std::max(needed, distance + weight[p] * (kRound * dot(cam.turn[p][2], z) + reach(p) / own - distance));
    }
    needed = std::min(needed, std::max(distance, kFarthest));
    for (int p = 0; p < kPlayers; p++) {
        const float deep = std::max(300.0f, needed - kRound * dot(cam.turn[p][2], z));
        height = std::max(height, own + weight[p] * (reach(p) / deep - own));
    }
    cam.back += (needed - distance - cam.back) * (fresh ? 1.0f : kCamEase);
    cam.wider += (std::min(height, 0.7f) - own - cam.wider) * (fresh ? 1.0f : kCamEase);
    // the lead's angles, place and controller as the camera is to see them
    uint32_t angle[3], place[3];
    for (int k = 0; k < 3; k++) {
        angle[k] = word(rdram, kFlyAngle[k]);
        place[k] = word(rdram, kPosOf[k]);
        word(rdram, kPosOf[k]) = float_bits(-kRound * z[k]);
    }
    fly_angles(rdram, 0, Turn{x, y, z});
    uint16_t& pad = half(rdram, kPlayerController0);
    const uint16_t held = pad;
    pad = static_cast<uint16_t>((held & ~kSteer) | steer);
    word(rdram, kDistance) = float_bits(distance + cam.back);
    word(rdram, kPicture) = float_bits(2.0f * std::atan(own + cam.wider) / kRad);
    original(rdram, ctx);
    word(rdram, kDistance) = float_bits(word_float(rdram, kDistance) - cam.back);  // (the game moves it when the fight is won)
    word(rdram, kPicture) = float_bits(picture);
    pad = held;
    for (int k = 0; k < 3; k++) {
        word(rdram, kFlyAngle[k]) = angle[k];
        word(rdram, kPosOf[k]) = place[k];
    }
    for (uint32_t w = 0; w < kLeanWords; w++) cam.lean[w] = word(rdram, kLean + 4 * w);
    for (uint32_t w = 0; w < kViewWords; w++) cam.view[w] = word(rdram, kView + 4 * w);
    cam.on = true;
    if (g_trace && std::getenv("HALBERD_COOP_TRACE_CAMERA") != nullptr) {
        const uint32_t v = kViewProjection;
        fprintf(stdout, "[halberd] co-op trace: camera frame %d ahead %.3f %.3f %.3f back %.0f wider %.3f lean %.0f %.0f view %.0f %.0f %.0f (%08X)\n",
                g.frames, z[0], z[1], z[2], cam.back, cam.wider, word_float(rdram, kLean), word_float(rdram, kLean + 4),
                word_float(rdram, kView + 12), word_float(rdram, kView + 16), word_float(rdram, kView + 20), word(rdram, v));
        fflush(stdout);
    }
}

// The arenas of the first two bosses (1-4, 2-5) are rings: one piece of path
// closed on itself, the camera outside it and level with the player, looking
// in. A lean toward the partners goes across the ring there, so it brought the
// camera in as the players went apart. So with partners playing it goes around
// the ring instead, to the middle of the way they stand on, and backs off,
// then widens its picture, until all are in it. Across from each other they
// have no middle: it moves along with them, and glides to the nearer side once
// they have one. A player coming in or going is taken in, or let go, over
// kRingJoin frames.
namespace {

bool path_point(uint8_t* rdram, const recomp_context* ctx, uint32_t node, float progress, float out[3]);  // ("spots")

struct RingCamera {
    bool on = false;      // going around a ring (from the first partner there until the lead leaves it)
    bool now = false;     // the game's camera runs for it (coop_around_camera)
    uint32_t node = 0;
    float at = 0.0f;      // where on the ring (progress, 0-1)
    float point[3] = {};  // that place, at the players' height
    float weight[kPlayers] = {}, last[kPlayers] = {};  // by person: how far it is taken in, and its place on the ring
    float pos[kPlayers][3] = {};
    float back = 0.0f, wider = 0.0f;
} g_ring;

float ring_way(float from, float to) {  // the shorter way round, -0.5 to 0.5
    const float d = to - from;
    return d - std::round(d);
}

bool ring_node(uint8_t* rdram, uint32_t node) {
    const uint32_t table = word(rdram, kTrackTable);
    if (!in_kseg0(table) || node >= word(rdram, table) || !node_ok(rdram, node)) return false;
    const uint32_t entry = word(rdram, table + 4) + 0x10 * node;
    return static_cast<int16_t>(half(rdram, entry + 0xE)) != 0 && byte_at(rdram, word(rdram, entry) + 0x20) == 1;  // closed, the camera's angle the path's
}

bool ring_frame(uint8_t* rdram, const recomp_context* ctx) {
    constexpr float kRingJoin = 45.0f, kRingTurn = 0.005f, kPi = 3.14159265f;
    const uint32_t node = word(rdram, kRailNode);
    if (!ring_node(rdram, node) || (g_ring.on && node != g_ring.node) || (!g_ring.on && playing_count(rdram) == 0)) {
        g_ring.on = false;
        return false;
    }
    const float lead_at = word_float(rdram, kRailProgress);
    if (!std::isfinite(lead_at)) return false;
    bool in[kPlayers] = {};
    float moved[kPlayers] = {};
    int count = 0;
    const auto take = [&](int i) {
        const uint32_t slot = kSlotOf[i];
        const int p = std::max(0, i == 0 ? lead_person() : g.k[i].person);
        const float at = word_float(rdram, kRailProgress + 4 * slot);
        if (word(rdram, kRailNode + 4 * slot) != node || !std::isfinite(at) || going_down(i) || g.k[i].ret.active) return;
        if (i != 0 && (!playing(rdram, i) || g.k[i].fresh_windows > 0)) return;
        in[p] = true;
        count++;
        moved[p] = g_ring.on && g_ring.weight[p] > 0.0f ? ring_way(g_ring.last[p], at) : 0.0f;
        if (std::fabs(moved[p]) > 0.03f) moved[p] = 0.0f;  // (put elsewhere)
        g_ring.last[p] = at;
        for (int k = 0; k < 3; k++) g_ring.pos[p][k] = word_float(rdram, kPosOf[k] + 4 * slot);
    };
    take(0);
    for_partners(take);
    if (!g_ring.on) {
        if (count == 0) return false;
        g_ring = {.on = true, .node = node, .at = lead_at};
        const int lead = std::max(0, lead_person());
        g_ring.last[lead] = lead_at;
        for (int k = 0; k < 3; k++) g_ring.pos[lead][k] = word_float(rdram, kPosOf[k]);
        g_ring.weight[lead] = 1.0f;
    }
    float sum = 0.0f, x = 0.0f, z = 0.0f, along = 0.0f, height = 0.0f;
    for (int p = 0; p < kPlayers; p++) {
        if (count != 0) g_ring.weight[p] = std::clamp(g_ring.weight[p] + (in[p] ? 1.0f : -1.0f) / kRingJoin, 0.0f, 1.0f);
        const float w = g_ring.weight[p];
        sum += w;
        x += w * std::cos(2.0f * kPi * g_ring.last[p]);
        z += w * std::sin(2.0f * kPi * g_ring.last[p]);
        along += w * moved[p];
        height += w * g_ring.pos[p][1];
    }
    if (!(sum > 0.0f)) {
        g_ring.on = false;
        return false;
    }
    g_ring.at += along / sum;
    const float clear = std::min(1.0f, std::sqrt(x * x + z * z) / sum / 0.3f);  // how clear their middle is
    const float off = ring_way(g_ring.at, std::atan2(z, x) / (2.0f * kPi));
    g_ring.at += std::clamp(off * 0.1f, -kRingTurn, kRingTurn) * clear;
    g_ring.at -= std::floor(g_ring.at);
    if (!path_point(rdram, ctx, node, g_ring.at, g_ring.point)) {
        g_ring.on = false;
        return false;
    }
    g_ring.point[1] = height / sum;
    return true;
}

// The camera's distance and height's angle (Ovl2CamState) for all the
// players to be in the picture from where it goes.
void ring_fit(uint8_t* rdram, uint32_t state) {
    constexpr uint32_t kOut = 0x80129270;  // D_80129270 (Ovl2CamOut): the last tick's focus and eye
    constexpr float kRingEase = 0.08f, kBackMost = 0.6f, kWide = 4.0f / 3.0f, kRad = 3.14159265f / 180.0f;
    constexpr float kRoom = 60.0f;  // kept free beside a Kirby
    const float distance = word_float(rdram, state + 0xC), picture = word_float(rdram, state + 0x10);
    float look[2] = {word_float(rdram, kOut) - word_float(rdram, kOut + 0xC), word_float(rdram, kOut + 8) - word_float(rdram, kOut + 0x14)};
    const float n = std::sqrt(look[0] * look[0] + look[1] * look[1]);
    if (!(n > 1.0f) || !(distance > 1.0f) || !(picture > 1.0f)) return;
    look[0] /= n;
    look[1] /= n;
    const float own = std::tan(picture * 0.5f * kRad) * kWide;  // half its width, per unit of depth
    float needed = distance, width = own, deep[kPlayers], side[kPlayers], weight[kPlayers];
    for (int p = 0; p < kPlayers; p++) {
        const float dx = g_ring.pos[p][0] - g_ring.point[0], dz = g_ring.pos[p][2] - g_ring.point[2];
        const float w = g_ring.weight[p];
        weight[p] = w * w * (3.0f - 2.0f * w);
        deep[p] = dx * look[0] + dz * look[1];
        side[p] = std::fabs(dz * look[0] - dx * look[1]) + kRoom;
        needed = std::max(needed, distance + weight[p] * (side[p] / own - deep[p] - distance));
    }
    needed = std::min(needed, distance * (1.0f + kBackMost));
    for (int p = 0; p < kPlayers; p++) {
        width = std::max(width, own + weight[p] * (side[p] / std::max(100.0f, needed + deep[p]) - own));
    }
    g_ring.back += (needed - distance - g_ring.back) * kRingEase;
    g_ring.wider += (std::min(width, 0.9f) - own - g_ring.wider) * kRingEase;
    word(rdram, state + 0xC) = float_bits(distance + g_ring.back);
    word(rdram, state + 0x10) = float_bits(2.0f * std::atan((own + g_ring.wider) / kWide) / kRad);
    if (g_trace && std::getenv("HALBERD_COOP_TRACE_CAMERA") != nullptr) {
        fprintf(stdout, "[halberd] co-op trace: ring camera frame %d at %.4f (%.4f %.4f) point %.0f %.0f %.0f distance %.0f + %.0f picture %.1f -> %.1f\n",
                g.frames, g_ring.at, g_ring.last[0], g_ring.last[1], g_ring.point[0], g_ring.point[1], g_ring.point[2], distance, g_ring.back,
                picture, word_float(rdram, state + 0x10));
        fflush(stdout);
    }
}

} // namespace

// func_800FBA98: a level's camera, once a tick, for slot 0's place on its
// path: around a ring, the players' middle instead.
void halberd::coop_around_camera(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!settings().coop) {
        g_ring.on = false;
        original(rdram, ctx);
        return;
    }
    const bool ring = g.swapped ? g_ring.on : ring_frame(rdram, ctx);  // (in a partner's window: as it was)
    if (!ring) {
        original(rdram, ctx);
        return;
    }
    const uint32_t node = word(rdram, kRailNode), progress = word(rdram, kRailProgress);
    word(rdram, kRailNode) = g_ring.node;
    word(rdram, kRailProgress) = float_bits(g_ring.at);
    g_ring.now = true;
    original(rdram, ctx);
    g_ring.now = false;
    word(rdram, kRailNode) = node;
    word(rdram, kRailProgress) = progress;
}

// func_800FA5C0(slot, state, out): the camera's focus, the player's
// position. With partners playing it is between the lead and them, nearer
// the lead (kCameraPartnerWeight of the way to their middle), so the lead
// stays near the middle and the partners reach the edge first. The lean
// eases toward its target here, once a camera tick: while the game holds
// the camera (paused, the lead's fall at its last health and the like)
// it waits with it, and the camera glides on afterwards instead of
// snapping to where the lean got to meanwhile.
void halberd::coop_around_camera_focus(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = static_cast<uint32_t>(ctx->r4), state = static_cast<uint32_t>(ctx->r5), out = static_cast<uint32_t>(ctx->r6);
    original(rdram, ctx);
    if (g_ring.now && slot == 0 && state != 0 && out != 0) {
        ring_fit(rdram, state);
        for (uint32_t k = 0; k < 3; k++) {
            word(rdram, out + 4 * k) = float_bits(g_ring.point[k] + (k == 1 ? word_float(rdram, state + 0x14) : 0.0f));
            g.cam_shift[k] = 0.0f;
        }
        return;
    }
    if (!settings().coop || g.swapped || slot != 0 || out == 0) return;
    for (uint32_t k = 0; k < 3; k++) {
        g.cam_shift[k] += (g.cam_target[k] - g.cam_shift[k]) * kCameraEase;
        if (!std::isfinite(g.cam_shift[k])) g.cam_shift[k] = 0.0f;
        word(rdram, out + 4 * k) = float_bits(word_float(rdram, out + 4 * k) + g.cam_shift[k]);
    }
}

// func_800FA92C(slot, state, out): the camera's look-at point and eye,
// final but for the height's easing. Each node of the path has a camera of
// its own, and the game goes over to the next one where Kirby crosses into
// its node: in one player the same picture, but a still camera (1-2's start,
// walking back left: it stands at the node's end) leaves the lean toward
// the partners out, so crossing jumped by the lean, there and back. So a
// jump as the lead's node changes, or another Kirby takes the lead (the
// camera's angle is the new lead's place's), as far as the lean explains
// it (not a cut of the game's own), is carried and eased out like the lean.
constexpr uint32_t kOutAt = 0x18;      // Ovl2CamOut: look-at point (x, y, z), then the eye (0x24)
constexpr float kCarrySlack = 12.0f;   // past the lean: about a frame of Kirby's own way
constexpr float kCarryLeast = 8.0f;    // smaller jumps are the game's own turns (Kirby's speed changing)
void halberd::coop_around_camera_limits(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = static_cast<uint32_t>(ctx->r4), out = static_cast<uint32_t>(ctx->r6);
    original(rdram, ctx);
    if (g_ring.now) {
        g.cam_node = -1;
        return;
    }
    if (!settings().coop || g.swapped || slot != 0 || out == 0) return;
    const int node = static_cast<int>(static_cast<int32_t>(word(rdram, kRailNode)));
    float now[6];
    for (uint32_t k = 0; k < 6; k++) now[k] = word_float(rdram, out + kOutAt + 4 * k);
    if (g.cam_node >= 0 && (node != g.cam_node || g.cam_new_lead)) {
        const float lean = std::sqrt(g.cam_shift[0] * g.cam_shift[0] + g.cam_shift[1] * g.cam_shift[1] +
                                     g.cam_shift[2] * g.cam_shift[2]);
        const float reach = lean + kCarrySlack;
        float jump[6];
        bool carry = lean >= 1.0f, big = false;  // (no lean, nothing of ours to carry)
        for (uint32_t k = 0; k < 6; k++) {
            const float expect = 2.0f * g.cam_last[0][k] - g.cam_last[1][k];  // on as it went
            jump[k] = expect - now[k];
            carry = carry && std::isfinite(jump[k]) && std::fabs(jump[k]) <= reach;
            big = big || std::fabs(jump[k]) > kCarryLeast;
        }
        if (carry && big) {
            for (uint32_t k = 0; k < 6; k++) g.cam_carry[k] = jump[k];
        }
    }
    if (g.cam_node < 0) std::fill(std::begin(g.cam_carry), std::end(g.cam_carry), 0.0f);
    for (uint32_t k = 0; k < 6; k++) {
        g.cam_carry[k] *= 1.0f - kCameraEase;
        const float v = now[k] + g.cam_carry[k];
        word(rdram, out + kOutAt + 4 * k) = float_bits(v);
        g.cam_last[1][k] = g.cam_node < 0 ? v : g.cam_last[0][k];
        g.cam_last[0][k] = v;
    }
    g.cam_node = node;
    g.cam_new_lead = false;
}

// Once a frame: where the camera's lean toward the partners should be
// (nothing toward a Kirby going down, nor while the lead is); it eases
// there (above), so it glides over to those left instead of jumping. In a
// boss fight it is everyone's middle.
void update_camera_shift(uint8_t* rdram) {
    float target[3] = {0.0f, 0.0f, 0.0f};
    const int n = playing_count(rdram);
    if (n > 0 && !going_down(0)) {
        const bool boss = boss_fight(rdram);
        const float weight = boss ? static_cast<float>(n) / static_cast<float>(n + 1) : kCameraPartnerWeight;
        float len2 = 0.0f;
        for (uint32_t k = 0; k < 3; k++) {
            float sum = 0.0f;
            for_partners([&](int i) {
                if (playing(rdram, i)) sum += word_float(rdram, kPosOf[k] + 4 * kSlotOf[i]);
            });
            target[k] = (sum / static_cast<float>(n) - word_float(rdram, kPosOf[k])) * weight;
            len2 += target[k] * target[k];
        }
        if (!std::isfinite(len2)) {
            target[0] = target[1] = target[2] = 0.0f;
        } else if (!boss && len2 > kCameraShiftMost * kCameraShiftMost) {
            const float scale = kCameraShiftMost / std::sqrt(len2);
            for (float& t : target) t *= scale;
        }
    }
    for (uint32_t k = 0; k < 3; k++) g.cam_target[k] = target[k];
}

// func_801DDBA4_ovl11: a small tree of Whispy Woods' takes its hits ("boss
// join"): one that leaves it standing takes 1 off his health, whatever it took off the tree's.
void halberd::coop_around_small_tree_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t cur = word(rdram, kOmCurrentObj);
    const uint32_t slot = cur != 0 ? word(rdram, cur + kGObjObjId) : kSlots;
    const float tree = slot < kSlots ? word_float(rdram, kHpArray + 4 * slot) : 0.0f, his = word_float(rdram, kWhispyHp);
    original(rdram, ctx);
    if (!settings().coop || slot >= kSlots) return;
    const float left = word_float(rdram, kHpArray + 4 * slot);
    if (word_float(rdram, kWhispyHp) == his - 1.0f && left > 0.0f && tree > left) {
        word(rdram, kWhispyHp) = float_bits(his - (tree - left));
    }
    if (g_trace && left != tree) {
        fprintf(stdout, "[halberd] co-op trace: small tree %u: %.1f -> %.1f, Whispy Woods %.1f -> %.1f\n", slot, tree, left, his,
                word_float(rdram, kWhispyHp));
        fflush(stdout);
    }
}

// func_800BC1FC(health): a boss's health bar starts (the HUD's boss row),
// with the boss's own health, which the boss read from the entity health
// array (D_800E7B20) or, for some, D_800EA6E0 (its own slot's or its
// parent's). With coop_boss_scale above 0 and partners playing, that
// health and the bar's grow by it for each (boss_health_factor).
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
    const int players = 1 + playing_count(rdram);
    boss_bar_started(rdram, cur, players);  // ("boss join")
    if (hp == 20 && fresh_elements(rdram)) g_boss_join.elements = true;
    if (settings().coop && settings().coop_boss_scale > 0 && players > 1 && hp > 0 && cur != 0 && !g.swapped && !g_boss_join.count) {
        constexpr uint32_t kEntityHp = 0x800E7B20, kEntityHp2 = 0x800EA6E0, kEntityLink = 0x800EA520;
        const float factor = boss_health_factor(players);
        const uint32_t slot = word(rdram, cur + kGObjObjId);
        if (slot < kSlots) {
            const uint32_t link = word(rdram, kEntityLink + 4 * slot);
            const uint32_t sources[4] = {kEntityHp + 4 * slot, kEntityHp2 + 4 * slot,
                                         link < kSlots ? kEntityHp2 + 4 * link : kEntityHp + 4 * slot, kWhispyHp};
            for (uint32_t a : sources) {
                const float f = word_float(rdram, a);
                if (!(f > 0.0f) || static_cast<int32_t>(f) != hp || (a != kWhispyHp && whispy(rdram))) continue;
                if (!(cur == g.boss_gobj && word(rdram, a) == g.boss_hp_bits)) {  // not this boss's made-more health again
                    if (!g_boss_join.trees || !scale_whispy(rdram, slot, factor)) {
                        word(rdram, a) = float_bits(g_boss_join.elements ? scale_elements(rdram, factor) : std::round(f * factor));
                    }
                    g.boss_gobj = cur;
                    g.boss_hp_bits = word(rdram, a);
                    if (g_trace) {
                        fprintf(stdout, "[halberd] co-op trace: boss health %d -> %.0f (%d players)%s\n", hp,
                                word_float(rdram, a), players, g_boss_join.elements ? ", its elements too" : "");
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

// ---- the goal room's game for everyone
//
// Each Kirby runs the game (func_801F0050_ovl10: glide in, aim, charge,
// dive onto a prize, then the prizes go and the level ends). For more
// than one: the first to land waits for the others to land too (up to
// kGoalWait frames) before the prizes are given out and sent away, only
// one level-end object is made, and the prize list a partner's start
// clears is put back.
// A prize a Kirby lands on is its own: the others do not land on it
// (func_801F0EC8_ovl10) and do not send it away with the rest (their
// clean-up loop, right after their prize display's request_track_general
// up to their ohSleep, runs with it out of the list), so each holds its
// own up; a partner's runs as the partner's, held up over it. The game
// gives a prize's sparkle back when it is landed on and again when it is
// sent away (single player never sends away the one landed on): with a
// partner that freed one particle and its DObj twice, the free lists ran
// in a circle, and as the screen went black the room's objects were taken
// down in a loop that never ended (func_80009DF4 giving back AObjs). The
// sparkle is given back at the landing and forgotten (func_800FF1CC(NULL)
// does nothing).

namespace {
// Whether this area is the goal room's game (the area's kind,
// func_800F8560: D_801290D8->unk16, 3 as func_8011C720 reads it).
bool goal_room(uint8_t* rdram) {
    const uint32_t area = word(rdram, 0x801290D8);
    return area != 0 && halberd::game_ram(area) && half(rdram, area + 0x16) == 3;
}

// The place of the goal Kirby running now (in its turn it is slot 0); -1
// if this is not a Kirby's process.
int goal_kirby(uint8_t* rdram) {
    const uint32_t cur = word(rdram, kOmCurrentObj);
    if (cur == 0 || word(rdram, cur + kGObjObjId) != 0 || word(rdram, kJobKind) != kKirbyJob) return -1;
    return g.swapped ? g.in : 0;
}

// Test aid: HALBERD_COOP_TEST_GOAL=<prize>[,<prize>...]: the Kirby in
// place 0, 1, ... lands on that prize (0-6) as it starts to fall, if the
// prize is there for it.
int goal_test_prize(uint8_t* rdram, int me) {
    const char* t = std::getenv("HALBERD_COOP_TEST_GOAL");
    for (int i = 0; i < me && t != nullptr; i++) {
        t = std::strchr(t, ',');
        if (t != nullptr) t++;
    }
    if (t == nullptr || *t < '0' || *t > '6') return 8;
    const uint32_t prize = static_cast<uint32_t>(*t - '0');
    return word(rdram, kGoalPrizes + 4 * prize) != 0 ? static_cast<int>(prize) : 8;
}
}  // namespace

void halberd::coop_around_goal_game(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && g.swapped) {
        for (uint32_t i = 0; i < 7; i++) g.goal_prizes[i] = word(rdram, kGoalPrizes + 4 * i);
        g.goal_prizes_restore = true;
    } else if (!g.swapped) {  // the lead's: a new game
        for (int& t : g.goal_taken) t = 0;
        g.goal_line_set = false;
    }
    g.goal_in_set[g.swapped ? g.in : 0] = false;  // (its own game starts)
    original(rdram, ctx);
}

// func_801F0EC8_ovl10: the prize under a falling Kirby (0-6; 8 none).
void halberd::coop_around_goal_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const int me = goal_kirby(rdram);
    if (!settings().coop || me < 0) {
        original(rdram, ctx);
        return;
    }
    // Another Kirby's, or being sent away: not there for this one.
    uint32_t out[7] = {};
    for (uint32_t i = 0; i < 7; i++) {
        const uint32_t s = word(rdram, kGoalPrizes + 4 * i);
        if (s != 0 && s < kSlots && (g.goal_taken[i] != 0 || word(rdram, kGoalPrizeGone + 4 * s) != 0)) {
            out[i] = s;
            word(rdram, kGoalPrizes + 4 * i) = 0;
        }
    }
    // The game counts prize 0 as the nearest to start with (its distance
    // unset when it is not there): one that is there stands in for it.
    uint32_t alias = 0;
    if (out[0] != 0) {
        for (uint32_t i = 1; i < 7 && alias == 0; i++) {
            if (word(rdram, kGoalPrizes + 4 * i) != 0) alias = i;
        }
        if (alias != 0) word(rdram, kGoalPrizes) = word(rdram, kGoalPrizes + 4 * alias);
    }
    if (out[0] != 0 && alias == 0) {
        ctx->r2 = 8;  // none there
    } else {
        original(rdram, ctx);
        if (alias != 0 && static_cast<int32_t>(ctx->r2) == 0) ctx->r2 = alias;
    }
    if (out[0] != 0) word(rdram, kGoalPrizes) = 0;
    if (static_cast<int32_t>(ctx->r2) == 8) ctx->r2 = goal_test_prize(rdram, me);
    for (uint32_t i = 0; i < 7; i++) {
        if (out[i] != 0) word(rdram, kGoalPrizes + 4 * i) = out[i];
    }
    const int32_t t = static_cast<int32_t>(ctx->r2);
    if (t < 0 || t >= 7) return;
    const uint32_t s = word(rdram, kGoalPrizes + 4 * static_cast<uint32_t>(t));
    g.goal_taken[t] = me + 1;
    if (s != 0 && s < kSlots) {
        const uint32_t sparkle = word(rdram, kGoalPrizeSparkle + 4 * s);
        if (sparkle != 0 && g_free_shadow != nullptr) call(rdram, ctx, g_free_shadow, sparkle);
        word(rdram, kGoalPrizeSparkle + 4 * s) = 0;  // (the game's give-back right after finds none)
        if (me != 0) word(rdram, kParentOf + 4 * s) = kSlotOf[me];  // held up over the partner
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: goal: place %d lands on prize %d (slot %02X)\n", me, t, s);
        fflush(stdout);
    }
}

// func_800AF27C: a process waits for its animation to end; the goal game
// calls it as a Kirby lands (state 5).
void halberd::coop_around_anim_wait(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!settings().coop || !any_active() || g_sleep == nullptr || !goal_room(rdram)) return;
    const uint32_t cur = word(rdram, kOmCurrentObj);
    if (cur == 0 || word(rdram, cur + kGObjObjId) != 0 || word(rdram, kJobKind) != kKirbyJob) return;
    if (word(rdram, kGoalState) != 5) return;  // (in its turn, a Kirby is slot 0; the others in the partners' slots)
    auto waiting = [&] {
        for (int i = 1; i < kPlayers; i++) {
            const uint32_t slot = kSlotOf[i];
            if (word(rdram, kJobKind + 4 * slot) == kKirbyJob && word(rdram, kGoalState + 4 * slot) < 5) return true;
        }
        return false;
    };
    for (int n = 0; n < kGoalWait && waiting(); n++) call(rdram, ctx, g_sleep, 1);
}

// request_track_general(job, from, to): the goal game's level end (job
// 0x28) is made once; the other Kirbys to finish get the same one. A
// Kirby's prize display (job 0x29, state 6) comes right before its
// clean-up loop: the prizes the others landed on leave the list until it
// sleeps (coop_around_sleep).
void halberd::coop_around_request_track(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool level_end = settings().coop && any_active() && ctx->r4 == 0x28 && ctx->r5 == 0x1E && ctx->r6 == 0x4F &&
                           goal_room(rdram);
    if (settings().coop && ctx->r4 == 0x29 && ctx->r5 == 0x1E && ctx->r6 == 0x50 && word(rdram, kGoalState) == 6 &&
        goal_room(rdram)) {
        if (const int me = goal_kirby(rdram); me >= 0) {
            for (uint32_t i = 0; i < 7; i++) {
                const uint32_t s = word(rdram, kGoalPrizes + 4 * i);
                if (s != 0 && g.goal_taken[i] != 0 && g.goal_taken[i] != me + 1) {
                    g.goal_hidden[i] = s;
                    g.goal_hiding = true;
                    word(rdram, kGoalPrizes + 4 * i) = 0;
                }
            }
        }
    }
    if (level_end && g.goal_end < kSlots && word(rdram, kJobKind + 4 * g.goal_end) == 0x28) {
        ctx->r2 = static_cast<gpr>(static_cast<int32_t>(g.goal_end));
        return;
    }
    original(rdram, ctx);
    if (level_end) g.goal_end = static_cast<uint32_t>(ctx->r2);
}

namespace {
// Each Kirby its own spot. Kirby walks in along a line through the
// blanket's near corner (+x, at the z of the room's entry) and aims from
// the corner. With partners, the Kirbys walk in and aim in a row across
// that line, kGoalLane apart and centred on it, the lead nearest the
// middle and the partners by place on alternate sides (with four, the
// outer ones are still clear of Adeleine and Waddle Dee, about 105 to the
// sides). Each is put on its lane as its walk in starts (off screen), so
// it walks straight to its place. All face the blanket as the game has them. One
// that lands where the camera would show it on another (state 5: its
// landing, then the wait for the others) steps aside to kGoalApart across
// the view before its prize is held up over it. Each Kirby moves itself, a little a frame, in its own turn
// (slot 0).
constexpr float kGoalLane = 46.0f;
constexpr float kGoalApart = 54.0f;
constexpr float kGoalStep = 4.0f;
constexpr float kGoalDepth = 140.0f;              // (before or behind, as the camera sees them)
constexpr uint32_t kGoalEye = 0x801F4D88;        // D_801F4D88_ovl10: the camera's eye as the prizes show (x, y, z)

constexpr uint32_t kGoalWheel = 0x801F4D60;      // D_801F4D60_ovl10: the prize wheel's slot (its process moves the camera)

// The prize wheel's process runs now (not in a partner's turn).
bool goal_camera(uint8_t* rdram) {
    if (!halberd::settings().coop || g.swapped || !any_active() || !goal_room(rdram)) return false;
    const uint32_t cur = word(rdram, kOmCurrentObj);
    return cur != 0 && word(rdram, cur + kGObjObjId) == word(rdram, kGoalWheel) && word(rdram, kGoalWheel) < kSlots;
}

void goal_camera_wait(uint8_t* rdram, const recomp_context* ctx) {
    auto waiting = [&] {
        if (word(rdram, kGoalState) != 5) return false;
        for (int i = 1; i < kPlayers; i++) {
            const uint32_t slot = kSlotOf[i];
            if (word(rdram, kJobKind + 4 * slot) == kKirbyJob && word(rdram, kGoalState + 4 * slot) < 5) return true;
        }
        return false;
    };
    static bool held = false;  // (its sleeps come back through coop_around_sleep)
    if (g_sleep == nullptr || held || !waiting()) return;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: goal: the camera waits for every Kirby to land\n");
        fflush(stdout);
    }
    held = true;
    for (int n = 0; n < kGoalWait + 60 && waiting(); n++) call(rdram, ctx, g_sleep, 1);
    held = false;
}

void goal_move(uint8_t* rdram, float dx, float dz) {
    for (uint32_t a : {kPosX, kCurPosX}) word(rdram, a) = float_bits(word_float(rdram, a) + dx);
    for (uint32_t a : {kPosZ, kCurPosZ}) word(rdram, a) = float_bits(word_float(rdram, a) + dz);
}

// Where place `me` stands, with the Kirbys in the game: across the line (z).
float goal_lane(int me) {
    int n = 0, rank = 0;
    for (int i = 0; i < kPlayers; i++) {
        if (i != 0 && !g.k[i].active) continue;
        if (i == me) rank = n;
        n++;
    }
    float lanes[kPlayers];
    for (int k = 0; k < n; k++) lanes[k] = (static_cast<float>(k) - 0.5f * static_cast<float>(n - 1)) * kGoalLane;
    std::sort(lanes, lanes + n, [](float a, float b) {
        return std::fabs(a) != std::fabs(b) ? std::fabs(a) < std::fabs(b) : a < b;
    });
    return lanes[rank];
}

void goal_spot(uint8_t* rdram) {
    const int me = goal_kirby(rdram);
    if (me < 0 || !halberd::settings().coop || !any_active() || !goal_room(rdram)) return;
    const uint32_t state = word(rdram, kGoalState);
    const float x = word_float(rdram, kPosX), z = word_float(rdram, kPosZ);
    if (!std::isfinite(x) || !std::isfinite(z)) return;
    if (state <= 2) {  // walking in, aiming
        if (me == 0 && !g.goal_line_set) {
            g.goal_line = z;
            g.goal_line_set = true;
        }
        if (state >= 1 && !g.goal_in_set[me]) {  // in: where it stopped
            g.goal_in_x[me] = x;
            g.goal_in_set[me] = true;
        }
        const float dx = g.goal_in_set[me] ? g.goal_in_x[me] - x : 0.0f;
        const float dz = g.goal_line_set ? g.goal_line + goal_lane(me) - z : 0.0f;
        const float step = state == 0 ? 1000.0f : kGoalStep;  // (walking in: on its lane at once)
        goal_move(rdram, std::clamp(dx, -kGoalStep, kGoalStep), std::clamp(dz, -step, step));
        return;
    }
    if (state != 5) return;
    // Apart as the camera sees them: across its view (from its eye,
    // D_801F4D88_ovl10, which the Kirbys turn to as they show their prizes),
    // for the others not far before or behind.
    float vx = x - word_float(rdram, kGoalEye), vz = z - word_float(rdram, kGoalEye + 8);
    const float vlen = std::sqrt(vx * vx + vz * vz);
    if (!std::isfinite(vlen) || vlen < 1.0f) return;
    vx /= vlen;
    vz /= vlen;
    float push = 0.0f;  // along (-vz, vx), across the view
    for (int i = 1; i < kPlayers; i++) {  // the others (the lead in this one's slot, in its turn)
        const uint32_t slot = kSlotOf[i];
        const uint32_t other = word(rdram, kGoalState + 4 * slot);
        if (word(rdram, kJobKind + 4 * slot) != kKirbyJob || other == 3 || other == 4) continue;  // (in the air)
        const float dx = x - word_float(rdram, kPosX + 4 * slot), dz = z - word_float(rdram, kPosZ + 4 * slot);
        const float across = -dx * vz + dz * vx, depth = dx * vx + dz * vz;
        if (!std::isfinite(across + depth) || std::fabs(across) >= kGoalApart || std::fabs(depth) >= kGoalDepth) continue;
        if (std::fabs(across) < 0.5f) {
            push += me <= i ? -1.0f : 1.0f;  // in line: apart by place
        } else {
            push += across > 0.0f ? 1.0f : -1.0f;
        }
    }
    if (push != 0.0f) {
        const float side = push > 0.0f ? kGoalStep : -kGoalStep;
        goal_move(rdram, -vz * side, vx * side);
    }
}
}  // namespace

// ohSleep(frames): a goal Kirby's frame is over (goal_spot); after a
// clean-up loop, its prizes are put back. The goal room's camera (the prize
// wheel's process, func_801F11A8_ovl10) pans down once the lead's game is at
// its landing (D_800E9C60[0] 5): it waits, before and after its sleeps, while
// another Kirby has still to land (until the lead's own wait for them is
// over, coop_around_anim_wait).
void halberd::coop_around_sleep(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    goal_spot(rdram);
    const bool wheel = goal_camera(rdram);
    if (wheel) goal_camera_wait(rdram, ctx);
    if (g.goal_hiding) {
        g.goal_hiding = false;
        for (uint32_t i = 0; i < 7; i++) {
            if (g.goal_hidden[i] != 0 && word(rdram, kGoalPrizes + 4 * i) == 0) word(rdram, kGoalPrizes + 4 * i) = g.goal_hidden[i];
            g.goal_hidden[i] = 0;
        }
    }
    original(rdram, ctx);
    if (wheel) goal_camera_wait(rdram, ctx);
}

// ---- the game's object pools, for more Kirbys
//
// Animation tracks (AObjs), model parts (DObjs), their materials (MObjs)
// and matrices (OMMtx), and the objects' processes, threads and stacks come
// from pools the scene sizes for one Kirby (gtl, HS64_omInit). When one is
// empty the game stops for good (HS64_DObjPop: fatal_printf "om : couldn't
// get DObj", waiting on the fault screen): four Kirbys in the goal room's
// game took the last AObj, two in the last boss's fight (each with a Ribbon
// and shots) the last DObj. An empty pool gets a batch more from RAM above
// the game's 8 MB; they go back to the pool as any other, and the pools'
// next init (a new scene) leaves them out.

namespace {
struct SparePool {
    const char* name;
    uint32_t head;         // the pool's free list (its elements' next at 0)
    uint32_t base, end;    // where the spare ones are
    uint32_t batch;
    uint32_t size = 0;     // an element's, read from the list HS64_omInit makes
    uint32_t given = 0;    // since that init
};
SparePool g_pools[] = {
    // nothing else is at 0x80880000..0x80A00000
    {"AObj", 0x8004A79C, 0x80880000, 0x80900000, 128},
    {"DObj", 0x8004A7AC, 0x80900000, 0x80930000, 64},
    {"MObj", 0x8004A7A4, 0x80930000, 0x80960000, 32},
    {"OMMtx", 0x8004A790, 0x80960000, 0x80990000, 64},
    {"GObjProcess", 0x8004A55C, 0x80990000, 0x809A0000, 32},
    {"GObjThread", 0x8004A540, 0x809A0000, 0x809C0000, 16},
    {"GObjThreadStack", 0x8004A554, 0x809C0000, 0x80A00000, 16},
};

void fill_pool(uint8_t* rdram, SparePool& p) {
    if (word(rdram, p.head) != 0 || p.size == 0 || !halberd::settings().coop) return;
    uint32_t n = 0;
    for (; n < p.batch && p.base + (p.given + 1) * p.size <= p.end; n++, p.given++) {
        const uint32_t a = p.base + p.given * p.size;
        for (uint32_t o = 0; o < p.size; o += 4) word(rdram, a + o) = 0;
        word(rdram, a) = word(rdram, p.head);
        word(rdram, p.head) = a;
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: %s pool empty: %u more (%u in all)\n", p.name, n, p.given);
        fflush(stdout);
    }
}
}  // namespace

// HS64_AObjPop and the other pools' own.
void halberd::coop_around_pool_pop(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    for (SparePool& p : g_pools) fill_pool(rdram, p);
    original(rdram, ctx);
}

// gtlResetHeap: a frame's drawing memory (gDynamicBuffer1: matrices and
// material lists) starts empty. The scene sizes it for one Kirby; the last
// boss's fight with four needs more in every frame, and the game stops
// ("gtl : DynamicBuffer over flow"). With partners playing it is this
// larger one, one for each of the game's two frames in turn; and anywhere
// player 1's Kirby is drawn from a copy (the game over screen's four).
void halberd::coop_around_heap_reset(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    constexpr uint32_t kHeap = 0x8004A3F8;     // gDynamicBuffer1: id, poolStart, poolEnd, top
    constexpr uint32_t kContext = 0x8004A450;  // gtlCurrentContextID
    constexpr uint32_t kSpareHeaps = 0x80810000, kSpareHeapBytes = 0x38000;  // (to the pools' at 0x80880000)
    const uint32_t frame = word(rdram, kContext);
    const bool more = recoloured(0) || (settings().coop && level_played(rdram) && playing_count(rdram) != 0);
    if (!more || frame > 1) return;
    if (word(rdram, kHeap + 8) - word(rdram, kHeap + 4) >= kSpareHeapBytes) return;
    word(rdram, kHeap + 4) = word(rdram, kHeap + 12) = kSpareHeaps + frame * kSpareHeapBytes;
    word(rdram, kHeap + 8) = word(rdram, kHeap + 4) + kSpareHeapBytes;
}

// gtlCheckBuffers (trace only): how much of a frame's memory was used.
void halberd::coop_around_heap_check(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_trace) {
        static uint32_t most[5] = {};
        const uint32_t frame = word(rdram, 0x8004A450) & 1;
        for (uint32_t i = 0; i < 5; i++) {
            const uint32_t list = 0x8004A390 + 0x20 * frame + 8 * i;  // gDLBuffers[frame][i]: start, length
            const uint32_t used = i < 4 ? word(rdram, 0x8004A3D0 + 4 * i) - word(rdram, list) : word(rdram, 0x8004A404) - word(rdram, 0x8004A3FC);
            const uint32_t size = i < 4 ? word(rdram, list + 4) : word(rdram, 0x8004A400) - word(rdram, 0x8004A3FC);
            if (used <= most[i] + 0x800 || used > 0x100000) continue;
            most[i] = used;
            fprintf(stdout, "[halberd] co-op trace: frame memory %u: 0x%X of 0x%X\n", i, used, size);
            fflush(stdout);
        }
    }
    original(rdram, ctx);
}

// HS64_omInit: the object manager's pools are made anew, each a list of
// elements one after the other.
void halberd::coop_around_om_init(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    for (SparePool& p : g_pools) {
        const uint32_t first = word(rdram, p.head), second = first != 0 ? word(rdram, first) : 0;
        p.given = 0;
        p.size = second > first ? second - first : 0;
    }
}

// func_80156050_ovl3: Kirby's action 0x46, going into a door. In a
// partner's turn it marks that partner to lead (coop_frame).
// func_8011E438: the lead takes a boss's crystal and holds it up (action
// 0x48, the pose and the little dance that end a boss level). The
// partners do it too, beside the lead: the same call as each of them, at
// the lead's place on the path (drawn to the side, coop_around_draw).
void halberd::coop_around_crystal_pose(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_crystal_pose = original;
    original(rdram, ctx);
    if (settings().coop && g.swapped) {  // a partner's: the lead and the others follow (coop_frame)
        if (!g.pose_lead_pending && !g.pose) {
            g.pose_lead_pending = true;
            g.pose_by = g.in;
        }
        return;
    }
    if (!settings().coop || going_down(0) || first_playing(rdram) == 0) return;
    bool any = false;
    g.pose_by = 0;
    for_partners([&](int i) {
        if (!playing(rdram, i) || g.k[i].ret.active) return;
        any = true;
        if (pose_flies(rdram, ctx, i)) return;  // (it holds it up as it lands)
        catch_up(rdram, i);
        follow_pickup(rdram, i, word(rdram, kPickupByte));
        enter(rdram, i, false);
        original(rdram, ctx);
        leave(rdram);
    });
    if (!any) return;
    g.pose = true;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: crystal pose for everyone\n");
        fflush(stdout);
    }
}

void halberd::coop_around_door(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && any_gulp()) gulp_door(rdram);  // (before its walk in picks the mouthful's)
    if (settings().coop && any_active()) g.door_in = 1;  // it walks in alone: the others come out with it
    if (settings().coop && g.swapped) {
        const int i = g.in;
        g.partner_door = i;
        if (g.k[i].target_set) {  // the room it goes to is its door's
            g.door_through = true;
            for (int t = 0; t < 5; t++) {
                g.door_target[t] = g.k[i].target[t];
                word(rdram, kDoorTarget[t]) = g.k[i].target[t];
            }
        }
    }
    original(rdram, ctx);
}

// func_800F9438(node): every frame a Kirby is on a piece of path that ends
// in a door, that door's room and entrance go to the level's next-room
// globals (whether or not anyone goes in). The partners' turns come after
// the lead's, so a partner's door would win: in 1-3's shafts both doors
// then led back to the castle wall. A partner's is kept aside and put back
// unless that partner goes into a door (coop_around_door).
void halberd::coop_around_door_target(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (settings().coop && !node_ok(rdram, static_cast<uint32_t>(ctx->r4))) {  // on no piece of this room's path: no door
        ctx->r2 = 0;
        return;
    }
    if (!settings().coop || !any_active()) {
        original(rdram, ctx);
        return;
    }
    if (g.swapped) {
        Kirby& p = g.k[g.in];
        uint32_t saved[5];
        for (int t = 0; t < 5; t++) saved[t] = word(rdram, kDoorTarget[t]);
        original(rdram, ctx);
        if (g_trace && ctx->r2 != 0) {
            static uint32_t seen = ~0u;
            const uint32_t t = (word(rdram, kDoorTarget[2]) << 8) | word(rdram, kDoorTarget[3]);
            if (t != seen) {
                seen = t;
                fprintf(stdout, "[halberd] co-op trace: partner's door: area %u entrance %u (%s)\n", t >> 8, t & 0xFF,
                        g.door_through ? "kept" : "undone");
                fflush(stdout);
            }
        }
        if (!g.door_through) {  // (once through, the door it took is the one kept)
            p.target_set = ctx->r2 != 0;
            if (p.target_set) {
                for (int t = 0; t < 5; t++) p.target[t] = word(rdram, kDoorTarget[t]);
            }
        }
        for (int t = 0; t < 5; t++) word(rdram, kDoorTarget[t]) = g.door_through ? g.door_target[t] : saved[t];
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
    if (g.door_through) {  // until the room changes, the partner's door stands
        for (int t = 0; t < 5; t++) word(rdram, kDoorTarget[t]) = g.door_target[t];
    }
}

// During a down: func_8011DA34 (the world held), func_800A7EB4 (effects
// held), auFunc80020C88 (sounds stopped), func_80176398_ovl3 (the screen
// dark), func_800BB498 / func_800BB468 (rumble) are left out.
void halberd::coop_around_down_skip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram) >= 0) return;
    original(rdram, ctx);
}

// auSetBGMVolume(player, volume): a down's death leaves the level's song
// as it is (its death music plays on a player of its own, see "music").
void halberd::coop_around_bgm_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram) >= 0 && ctx->r4 == 0) {
        if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: the level's song's volume left as it is\n");
        return;
    }
    original(rdram, ctx);
}

// play_music(player, song): a down's death plays no song (begin_down has
// the death music interrupt the level's).
void halberd::coop_around_play_music(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (static_cast<uint32_t>(ctx->r5) == kDeathSong && in_down(rdram) >= 0) {
        ctx->r2 = 0;
        return;
    }
    if (g_trace && settings().coop) {
        const uint32_t syn = word(rdram, kNSyn);
        fprintf(stdout, "[halberd] co-op trace: music: play_music(%u, %d) (was %d; sample %u)\n", static_cast<uint32_t>(ctx->r4),
                static_cast<int32_t>(ctx->r5), static_cast<int32_t>(word(rdram, kSongNow)), syn != 0 ? word(rdram, syn + 0x2C) : 0u);
        fflush(stdout);
    }
    original(rdram, ctx);
}

void halberd::coop_bind_music(recomp_func_t* seqp_new, recomp_func_t* seqp_bank, recomp_func_t* rom_read,
                              recomp_func_t* cseq_new, recomp_func_t* seqp_seq, recomp_func_t* seqp_play,
                              recomp_func_t* seqp_stop, recomp_func_t* seqp_vol, recomp_func_t* seqp_priority,
                              recomp_func_t* voice_vol) {
    g_seqp_new = seqp_new;
    g_seqp_bank = seqp_bank;
    g_rom_read = rom_read;
    g_cseq_new = cseq_new;
    g_seqp_seq = seqp_seq;
    g_seqp_play = seqp_play;
    g_seqp_stop = seqp_stop;
    g_seqp_vol = seqp_vol;
    g_seqp_priority = seqp_priority;
    g_voice_vol = voice_vol;
}

// alAudioFrame: the death music and the level's song held or let go, before
// each audio frame (see "music").
void halberd::coop_around_audio_frame(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    music_step(rdram, ctx);
    original(rdram, ctx);
}

// func_8002901C(player): a sequence player's event handler; it returns the
// microseconds to its next call. The level's player held: not run.
void halberd::coop_around_seq_handler(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_music.held.load(std::memory_order_relaxed) && static_cast<uint32_t>(ctx->r4) == g_music.held_player) {
        ctx->r2 = kHeldCall;
        return;
    }
    original(rdram, ctx);
}

// n_alEnvmixerPull(pvoice, offset, cmd): one voice's mix. The level's
// player held: its voices are left out (they stand as they are).
void halberd::coop_around_voice_pull(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_music.held.load(std::memory_order_relaxed)) {
        const uint32_t voice = word(rdram, static_cast<uint32_t>(ctx->r4) + 8);
        for (int v = 0; v < g_music.held_count; v++) {
            if (g_music.held_voices[v] == voice) {
                ctx->r2 = ctx->r6;
                return;
            }
        }
    }
    original(rdram, ctx);
}

// alCSPSetVol(player, volume): one for the level's player while it is held
// waits until it goes on.
void halberd::coop_around_seq_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_music.held.load()) {
        std::lock_guard<std::mutex> lock(g_music.vol_lock);
        if (g_music.held.load() && static_cast<uint32_t>(ctx->r4) == g_music.held_player) {
            g_music.vol = static_cast<int16_t>(ctx->r5);
            g_music.vol_waits = true;
            return;
        }
    }
    original(rdram, ctx);
}

// curObjSleepForever(): where the death ends.
void halberd::coop_around_sleep_forever(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (const int i = in_down(rdram); i >= 0) {
        g.k[i].down.done = true;
        if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: death over\n");
    }
    original(rdram, ctx);
}

// func_800B1E08(bit, process, slot): a slot's process held or let go with
// its hold flags (D_800DD8D0), as when the world is held for Kirby's death
// (func_8011DA34: slots 4-0x49). A slot keeps its process pointers after
// the process ended, and a partner made in the level can get that memory
// for its own processes: the last Kirby's death then held its animation
// (it stood still in the spotlight). Only the slot's own process is held.
// A Kirby's process is only held through its own slot while co-op plays.
void halberd::coop_around_hold_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r5), slot = static_cast<uint32_t>(ctx->r6);
    const uint32_t owner = (proc >> 24) == 0x80 ? word(rdram, proc + kProcGObj) : 0;
    const uint32_t at = (owner >> 24) == 0x80 ? word(rdram, owner + kGObjObjId) : kSlots;
    if (settings().coop && (any_active() || any_down() || g.final_down) && slot < kSlots && at < kSlots &&
        owner != word(rdram, kGObjOf + 4 * slot) && word(rdram, kGObjOf + 4 * at) == owner && word(rdram, kJobKind + 4 * at) == kKirbyJob) {
        static int traced = 0;
        if (g_trace && traced < 8) {
            traced++;
            fprintf(stdout, "[halberd] co-op trace: slot %02X's old process %08X (a Kirby's now) left alone\n", slot, proc);
            fflush(stdout);
        }
        ctx->r5 = 0;
    }
    original(rdram, ctx);
}

// func_80110150 / func_80110B00 / func_80110FD4(out): an object's checks
// against the players' bodies, shots and effects. In an enemy's call run
// as a partner's ("targets") they run with everything traded back; a hit
// leaves it so for the rest of the call. A power star's: see "power stars".
void halberd::coop_around_contact(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!g_view.on) {
        if (!star_hit_test(rdram, ctx, original)) original(rdram, ctx);  // ("power stars")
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
// With co-op on, the partners are in Kirby's cutscenes too (every player in use).
// In a level, Kirby's scripted moves (D_80196990_ovl3 actions 0x46 to 0x55,
// plydemo.c: a door, the warp star at a level's end and the like) hide
// the real partners, each held where it is unless it is in such a move of
// its own (a new room's door, made with the lead), and the lead is drawn
// once more beside itself for each: the same model and pose, in that
// partner's player's colours, at its place (kScenePlaces, by partner
// place). After the move the partners are set down by the lead, and a
// partner on the lead's spot (a room's start) is drawn at its place too.
// The story cutscenes (ovl6, with Kirby models of their own) do the same
// for players 2-4 who have played and not dropped out. Each copy is drawn
// by draw_copy.

namespace {

constexpr uint32_t kClimbAction = 0xD;         // on a vine or a ladder (func_801712F8_ovl3, after set_kirby_action_1(0xA, 0xD))

// A partner put on the lead's spot (catch_up) while it climbs a vine or a
// ladder lets go there and falls, as set_kirby_action_1(6, 6) does; else its
// climb pulls it back onto its vine (4-1) and it keeps climbing beside a lead
// on the ground. Put by a climbing lead, it falls to what is below.
void let_go_climb(uint8_t* rdram, int i) {
    if (g.swapped || !alive(rdram, i) || word(rdram, kFuncOf + 4 * kSlotOf[i]) != kClimbAction) return;
    enter(rdram, i, false);
    byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
    word(rdram, kKsActionChange) = kFallAction;
    byte_at(rdram, kKirbyAction) = kFallAction;
    leave(rdram);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: player %d lets go of its vine by the lead\n", g.k[i].person + 1);
        fflush(stdout);
    }
}
constexpr uint32_t kSceneFirst = 0x46, kSceneLast = 0x55;  // Kirby's scripted moves (plydemo.c)
constexpr uint32_t kPoseScene = 0x48;          // the crystal pose (for everyone: coop_around_crystal_pose)
constexpr uint32_t kSceneCommand = 0x8015A560;  // D_8015A560_ovl6: the cutscene script's step (slot at +3, model at +4)
constexpr uint32_t kSceneCamera = 0x800D799C;   // D_800D799C: the cutscene's camera GObj (Camera at +0x3C)
constexpr uint32_t kCameraEye = 0x3C, kCameraAt = 0x48;
constexpr uint32_t kDObjScaleX = 0x40;
constexpr uint32_t kDObjMatrixCount = 0x56, kDObjMatrices = 0x58;  // u8, OMMtx*[5]
constexpr uint32_t kMtxKeep = 0x05;            // OMMtx.unk05: how its matrix is kept (render.c)
constexpr uint32_t kGObjLastDrawn = 0x0E;      // GObj.lastDrawFrame (u8)
constexpr uint32_t kDrawnFrame = 0x8003DCA8;   // gtlDrawnFrameCounter

// Where partners stand in a scene, in Kirby's widths: to the left in the
// picture (negative: the right) and away from the camera; by partner place
// (in the story cutscenes, in player order). The third is further left,
// not straight behind Kirby, where a close shot would hide it.
struct ScenePlace {
    float side, back;
};
constexpr ScenePlace kScenePlaces[kPlayers - 1] = {{1.0f, 0.9f}, {-1.0f, 0.9f}, {2.0f, 1.7f}};
constexpr float kSceneWidth = 30.0f;     // Kirby's width in a level
constexpr float kCutsceneWidth = 160.0f; // and in the cutscenes (their models are bigger)

struct Scene {
    bool seen[kPlayers] = {};   // players who played and did not drop out: in the story cutscenes too
    bool hidden[kPlayers] = {}; // by partner place: hidden for the lead's scene
    bool held[kPlayers] = {};   // and held where it was (it plays on after)
    bool was_held[kPlayers] = {};
    uint32_t lead_action = ~0u, partner_action[kPlayers] = {~0u, ~0u, ~0u, ~0u};  // (trace)
    std::array<uint32_t, 0x70> model{};  // the model each cutscene actor was given (0: none)
    std::array<uint8_t, 0x70> drawn{};   // (trace)
};
Scene g_scene;
// Test aid: HALBERD_COOP_TEST_SCENE_PARTNER=<n>: players 2 to n+1 count as
// having played (the story cutscenes show them without a level first).
const int g_scene_test_partners = [] {
    const char* t = std::getenv("HALBERD_COOP_TEST_SCENE_PARTNER");
    return t != nullptr ? std::clamp(std::atoi(t), 0, kPlayers - 1) : 0;
}();

bool is_scene_action(uint32_t action) {
    return action >= kSceneFirst && action <= kSceneLast;
}

// The lead in a scripted move, the partners beside it in the game's own
// way (the crystal pose for everyone) aside.
bool lead_in_scene(uint8_t* rdram) {
    const uint32_t action = word(rdram, kFuncOf);
    return is_scene_action(action) && !(action == kPoseScene && g.pose);
}

bool scenes_on() {
    return halberd::settings().coop;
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
                if (m == 0 || (m >> 24) != 0x80) continue;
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
// (segment 4), in player `person`'s colours (0: Kirby's own), the root
// moved by (dx, dz) for the draw. `draw` is the object's draw.
void draw_copy(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot, int person,
               float dx, float dz, float dy = 0.0f) {
    const uint32_t dobj = word(rdram, gobj + kGObjDObj);
    if (dobj == 0 || slot >= kSlots || !std::isfinite(dx + dz)) return;
    const uint32_t current = word(rdram, kModelOf + 4 * slot);
    const uint32_t src = is_copy(current) ? g.slot_model[slot] : current;  // (players 2-4 lead: Kirby's own)
    if (src == 0 || !halberd::game_ram(src)) return;
    uint32_t model = src;
    if (recoloured(person)) {
        const auto body = g.body_palettes;  // (not a partner's own: its palettes stay as they were)
        model = keeby_copy(rdram, src, true, person);
        g.body_palettes = body;
        if (model == 0) return;
    }
    const uint32_t saved_x = word(rdram, dobj + kDObjPosX), saved_z = word(rdram, dobj + kDObjPosZ);
    const uint32_t saved_y = word(rdram, dobj + kDObjPosZ - 4);
    word(rdram, kModelOf + 4 * slot) = model;
    word(rdram, dobj + kDObjPosZ - 4) = float_bits(word_float(rdram, dobj + kDObjPosZ - 4) + dy);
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
    if (model != src) keeby_emitted(rdram, from, word(rdram, kDisplayListHead), 0, person);
    for (int i = 0; i < n_redirected; i++) word(rdram, redirected[i][0] + kDObjDisplayList) = redirected[i][1];
    word(rdram, dobj + kDObjPosX) = saved_x;
    word(rdram, dobj + kDObjPosZ - 4) = saved_y;
    word(rdram, dobj + kDObjPosZ) = saved_z;
    word(rdram, kModelOf + 4 * slot) = current;
}

// The game's own draw of a Kirby that stands for player 1, in player 1's colours.
void draw_lead(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot) {
    if (recoloured(0) && word(rdram, gobj + kGObjDObj) != 0 && halberd::game_ram(word(rdram, kModelOf + 4 * slot))) {
        draw_copy(rdram, ctx, original, gobj, slot, 0, 0.0f, 0.0f);
    } else {
        original(rdram, ctx);
    }
}

// A copy of `gobj` (slot `slot`) at scene place `place` in player
// `person`'s colours: `right` and `away` are the picture's right and depth
// on the ground (unit x, z), `width` Kirby's.
void draw_partner(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot,
                  const float right[2], const float away[2], float width, int place, int person) {
    const ScenePlace& p = kScenePlaces[place];
    const float dx = (-p.side * right[0] + p.back * away[0]) * width;
    const float dz = (-p.side * right[1] + p.back * away[1]) * width;
    draw_copy(rdram, ctx, draw, gobj, slot, person, dx, dz);
}

bool unit(float& x, float& z) {
    const float len = std::sqrt(x * x + z * z);
    if (!(len > 1e-6f) || !std::isfinite(len)) return false;
    x /= len;
    z /= len;
    return true;
}

// A room entered by a ladder (MapIn, action 0x47, with gKirbyState.unkB 5:
// func_8016BF60_ovl3 for entrance kinds 5 and 6, the climb's animations):
// the copies are drawn on the ladder below the lead as it climbs up, above
// it as it climbs down (g_scene_dy, the glide after it starts from there).
constexpr uint32_t kMapIn = 0x47;
constexpr uint32_t kMapInKind = 0x8012E7CB;  // gKirbyState.unkB
constexpr uint8_t kMapInLadder = 5;
constexpr float kLadderGap = 24.0f;
float g_scene_dy[kPlayers] = {};
bool g_ladder_scene = false;  // the scene now is a ladder's
bool g_ladder_up = true;
float g_ladder_y = 0.0f;

// Once a level frame (the top of coop_frame): the partners hidden while
// the lead is in a scene, each held unless it is in one too (or still
// starting: a new room's), and set down by the lead after.
void scene_frame(uint8_t* rdram) {
    const bool in_level = level_played(rdram);
    const float lead_y = word_float(rdram, kPosY);  // (which way a ladder's climb goes)
    if (lead_y > g_ladder_y + 0.5f) g_ladder_up = true;
    if (lead_y < g_ladder_y - 0.5f) g_ladder_up = false;
    g_ladder_y = lead_y;
    for_partners([&](int i) {
        if (in_level && g.k[i].active && g.k[i].person >= 0) g_scene.seen[g.k[i].person] = true;
    });
    if (g_trace) {
        const uint32_t lead = word(rdram, kFuncOf);
        bool changed = lead != g_scene.lead_action;
        uint32_t actions[kPlayers] = {};
        for_partners([&](int i) {
            actions[i] = g.k[i].active ? word(rdram, kFuncOf + 4 * kSlotOf[i]) : ~0u;
            changed = changed || actions[i] != g_scene.partner_action[i];
        });
        if (changed) {
            g_scene.lead_action = lead;
            for_partners([&](int i) { g_scene.partner_action[i] = actions[i]; });
            fprintf(stdout, "[halberd] co-op trace: scene: lead action 0x%X (kind %u), partner 0x%X", lead, byte_at(rdram, kMapInKind), actions[1]);
            for (int i = 2; i < kPlayers; i++) {
                if (g.k[i].active) fprintf(stdout, ", partner %d 0x%X", i, actions[i]);
            }
            fprintf(stdout, ", frame %d\n", g.frames);
            fflush(stdout);
        }
    }
    // A Kirby walking into a door walks in alone (g.door_in): the others
    // stay where they are and come out of the new room's door with it.
    if (g.door_in != 0 && (!in_level || !any_active())) g.door_in = 0;
    if (g.door_in == 1 && lead_in_scene(rdram)) g.door_in = 2;
    if (g.door_in == 2 && !lead_in_scene(rdram) && word(rdram, kLevelEndKindAt) == 1) g.door_in = 0;  // (no room change after all)
    const bool scene = in_level && scenes_on() && word(rdram, kJobKind) == kKirbyJob && !going_down(0) && lead_in_scene(rdram) &&
                       g.door_in == 0 && !lead_boards(rdram) && !lead_watches(rdram);  // (getting on a helper's ride, or watching one: the partners stay out, "dedede")
    for_partners([&](int i) {
        Kirby& p = g.k[i];
        if (scene && alive(rdram, i) && !going_down(i) && !p.ret.active && !held(i) && riding(i)) {  // on a head: drawn there ("ride")
            const bool own = p.fresh_windows > 0 || is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[i]));
            show_partner(rdram, i, !own || ride_seated(rdram, i));  // (a new room's walk out: not until it sits)
            g_scene.held[i] = p.fresh_windows == 0 && !is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[i]));
            p.far_frames = p.offscreen_frames = 0;
            return;
        }
        if (scene && alive(rdram, i) && !going_down(i) && !p.ret.active && !held(i)) {
            show_partner(rdram, i, false);  // (every frame: a new room's partner too)
            g_scene.held[i] = p.fresh_windows == 0 && !is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[i]));
            g_scene.was_held[i] = g_scene.was_held[i] || g_scene.held[i];
            if (g_scene.held[i]) catch_up(rdram, i);  // with the lead: the camera does not lean to it, nor does it fly back
            p.far_frames = p.offscreen_frames = 0;
            if (!g_scene.hidden[i] && g_trace) {
                fprintf(stdout, "[halberd] co-op trace: scene: partner %d hidden (%s)\n", i, g_scene.held[i] ? "held" : "in its own");
                fflush(stdout);
            }
            g_scene.hidden[i] = true;
            return;
        }
        if (g_scene.hidden[i]) {
            if (alive(rdram, i) && !held(i)) {
                if (g_scene.was_held[i]) catch_up(rdram, i);
                if (!p.ret.active) show_partner(rdram, i, true);
                if (!p.ret.active) spot_scene_over(i);  // (to its spot from its copy's: "spots")
            }
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: scene over: partner %d shown%s\n", i, g_scene.was_held[i] ? " by the lead" : "");
                fflush(stdout);
            }
        }
        g_scene.hidden[i] = g_scene.held[i] = g_scene.was_held[i] = false;
    });
    bool any_hidden = false;
    for_partners([&](int i) { any_hidden = any_hidden || g_scene.hidden[i]; });
    if (!any_hidden) g_ladder_scene = false;
}

// Partner i put on the lead's spot (as it joins, a room starts, a boss's
// arena; after a scene, or a flight back: g.k[i].stacked) steps out of it
// by itself, as if its player walked: ahead of the lead along the path, the
// way it faces (behind it is often the door it just came through, which a
// partner walking into takes everyone back), players 3 and 4 further on,
// until it stands clear, its player takes over, it gets no further (a wall)
// or it starts to fall (a ledge: it stops there). Its stick is set for
// those frames (after update_pads), so it moves as the game moves it.
constexpr float kStepOut = 16.0f;  // it walks on about as far again before it stops
constexpr float kStepGap = 50.0f;  // between the partners' spots (clear gaps where the path runs away from the camera)
constexpr float kStepCrowded = 24.0f;  // stopped nearer than this to another Kirby, its spot is taken
constexpr uint32_t kWaterOf = 0x800E8AE0;  // D_800E8AE0, per slot: & 6 in water
constexpr int kStepOutStall = 10, kStepOutStart = 120;  // frames without getting further (before it starts)
constexpr int kStepOutMost = 45;  // frames of walking at most (the lead may walk along with it)
void step_out(uint8_t* rdram) {
    static int walked[kPlayers] = {};  // by place: frames it has walked out
    static float from[kPlayers][2] = {};
    bool stepping[kPlayers] = {};
    for_partners([&](int i) {
        if (g.k[i].stacked && g.k[i].person >= 0) stepping[g.k[i].person] = true;
    });
    for (int person = 0; person < kPlayers; person++) {
        if (!stepping[person]) g.people[person].step = 0.0f;  // (the lead, or one that stopped)
    }
    for_partners([&](int i) {
        Kirby& k = g.k[i];
        if (!k.stacked) {
            walked[i] = 0;
            return;
        }
        if (k.fresh_windows > 0 || !alive(rdram, i)) return;  // still being set up on the lead's spot
        Person& who = g.people[k.person < 0 ? 0 : k.person];
        const uint32_t at = kSlotOf[i];
        if (walked[i] == 0) {
            from[i][0] = word_float(rdram, kPosX + 4 * at);
            from[i][1] = word_float(rdram, kPosZ + 4 * at);
        }
        // Over once it walked its way (from where it started, the lead
        // walking along or not), for long enough, or the lead's player moves.
        const float wx = word_float(rdram, kPosX + 4 * at) - from[i][0], wz = word_float(rdram, kPosZ + 4 * at) - from[i][1];
        const float walk = kStepOut + kStepGap * static_cast<float>(i - 1);
        if (walked[i] > 0 && (++walked[i] > kStepOutMost || wx * wx + wz * wz >= walk * walk || g.people[lead_person()].own)) {
            k.stacked = false;
            who.step = 0.0f;
            walked[i] = 0;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d stops walking out (%s)\n", k.person + 1,
                        g.people[lead_person()].own ? "the lead moves" : "far or long enough");
                fflush(stdout);
            }
            return;
        }
        if (walked[i] == 0) walked[i] = 1;
        if (k.gulp.phase != Gulp::kNone || k.ret.active || going_down(i) ||
            (word(rdram, kWaterOf + 4 * kSlotOf[i]) & 6) != 0) {  // not its own to move; under water it swims on (no step)
            k.stacked = false;
            who.step = 0.0f;
            return;
        }
        // How far along the lead's facing it is (behind: negative), and the
        // spot it heads for: its place's along the path ahead, a gap apart
        // (it coasts on about 38 once its stick lets go), or behind if that
        // one was taken.
        const float th = word_float(rdram, kHeading);  // the lead's facing on the ground
        const float fx = std::sin(th), fz = std::cos(th);
        const uint32_t slot = kSlotOf[i];
        const float px = word_float(rdram, kPosX + 4 * slot), pz = word_float(rdram, kPosZ + 4 * slot);
        const float along = (px - word_float(rdram, kPosX)) * fx + (pz - word_float(rdram, kPosZ)) * fz;
        const float d = k.step_back ? -along : along;
        if (d > k.step_best + 1.0f) {
            k.step_best = d;
            k.step_frames = 0;
        }
        const float want = k.step_back ? kStepOut : kStepOut + kStepGap * static_cast<float>(i - 1);
        const bool own = who.own;  // its player moves it
        const uint8_t action = static_cast<uint8_t>(ks_get(rdram, i, kKirbyAction, 1));
        const bool falling = action == kFallAction || action == kLongFallAction;
        const uint8_t lead_action = byte_at(rdram, kKirbyAction);
        const bool lead_falling = lead_action == kFallAction || lead_action == kLongFallAction;  // (as long as the lead falls too)
        if (falling && !own && k.step_best <= 0.0f && (lead_falling || ++k.step_frames <= kStepOutStart)) {  // put in the air (the lead is): it lands first
            who.step = 0.0f;
            return;
        }
        float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
        if (own || falling || g.pose || !std::isfinite(d) || d >= want || ++k.step_frames > (k.step_best > 0.0f ? kStepOutStall : kStepOutStart) ||
            !std::isfinite(th) || !unit(right[0], right[1])) {
            // Stopped short (a wall, a ledge) where another Kirby already
            // stands: it takes the spot behind the lead instead, once.
            bool crowded = false;
            for (int o = 0; o < kPlayers; o++) {
                if (o == i || (o != 0 && (!playing(rdram, o) || g.k[o].stacked))) continue;
                const float ox = word_float(rdram, kPosX + 4 * kSlotOf[o]) - px, oz = word_float(rdram, kPosZ + 4 * kSlotOf[o]) - pz;
                crowded = crowded || ox * ox + oz * oz < kStepCrowded * kStepCrowded;
            }
            if (!own && !k.step_back && d < want && crowded && std::isfinite(th) && !g.pose) {
                k.step_back = true;
                k.step_best = -along;
                k.step_frames = 0;
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: player %d's spot ahead is taken (%.1f): behind the lead\n", k.person + 1, d);
                    fflush(stdout);
                }
                return;
            }
            k.stacked = false;
            who.step = 0.0f;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d stepped out %.1f%s (%s)\n", k.person + 1, along, k.step_back ? " behind" : "",
                        own ? "its player moved" : falling ? "a ledge" : d >= want ? "clear" : "no further");
                fflush(stdout);
            }
            return;
        }
        const float ahead = std::sin(th) * right[0] + std::cos(th) * right[1];  // the lead's facing, on screen
        who.step = (ahead >= 0.0f ? 1.0f : -1.0f) * (k.step_back ? -0.45f : 0.45f);  // ahead of it (or behind)
    });
}

// Whether the object manager leaves partner i out (held in a scene), and
// whether it is not drawn (hidden: a new room's partner is made after
// scene_frame, visible).
bool scene_holds(uint8_t* rdram, int i) {
    return i > 0 && g_scene.held[i] && !g.swapped && alive(rdram, i);
}
bool scene_hides(uint8_t* rdram, int i) {
    return i > 0 && g_scene.hidden[i] && !g.swapped && alive(rdram, i);
}

// After Kirby's draw (coop_around_draw): in a scene, the partners beside
// the lead.
void scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (g.swapped || gobj == 0 || gobj != word(rdram, kGObjOf) || word(rdram, kJobKind) != kKirbyJob) return;
    float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
    float away[2] = {word_float(rdram, kViewProjection + 4 * 3), word_float(rdram, kViewProjection + 4 * 11)};
    bool any = false;
    for_partners([&](int i) { any = any || g_scene.hidden[i]; });
    if (!any || !unit(right[0], right[1]) || !unit(away[0], away[1])) return;
    // (kept to the scene's end: the lead's last frame of it is drawn after its action changed)
    g_ladder_scene = g_ladder_scene || (word(rdram, kFuncOf) == kMapIn && byte_at(rdram, kMapInKind) == kMapInLadder);
    const bool ladder = g_ladder_scene;
    int rank = 0;
    for_partners([&](int i) {
        if (!g_scene.hidden[i] || dedede_aboard(i)) return;
        g_scene_dy[i] = 0.0f;
        if (ladder) {  // on the ladder, one after another behind the lead's climb
            g_scene_dy[i] = (g_ladder_up ? -kLadderGap : kLadderGap) * static_cast<float>(++rank);
            draw_copy(rdram, ctx, original, gobj, 0, std::max(0, g.k[i].person), 0.0f, 0.0f, g_scene_dy[i]);
            return;
        }
        draw_partner(rdram, ctx, original, gobj, 0, right, away, kSceneWidth, i - 1, std::max(0, g.k[i].person));
    });
}

// A player dropped out (holding START): not in the story cutscenes either.
void scene_partner_left(int person) {
    if (person >= 0 && person < kPlayers) g_scene.seen[person] = false;
}

} // namespace

// func_80152DB8_ovl6 (an actor made with a model) and func_80152EA8_ovl6
// (an actor's model set): which model each cutscene actor has.
void halberd::coop_around_scene_model(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t step = word(rdram, kSceneCommand);
    uint32_t slot = 0, spec = 0;
    if (step != 0 && halberd::game_ram(step)) {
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
// loaded anew: the copies and palettes made before may be stale.
void halberd::coop_around_cutscene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    auto forget = [] {
        std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
        for (auto& m : g.models) m = {};
        g_scene.model.fill(0);
        g_scene.drawn.fill(0);
    };
    forget();
    if (g_trace) {
        int n = 0;
        for (int p = 1; p < kPlayers; p++) n += (scene_shows(rdram, p)) ? 1 : 0;
        fprintf(stdout, "[halberd] co-op trace: cutscene %d (%d partner%s beside Kirby)\n", static_cast<int32_t>(ctx->r4), n,
                n == 1 ? "" : "s");
        fflush(stdout);
    }
    original(rdram, ctx);
    forget();
}

// The cutscene actors' draws (func_8015170C_ovl6 and its kin): Kirby with
// the partners beside him, players 2-4 in order.
void halberd::coop_around_scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const uint32_t slot = gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    if (slot >= kSlots || !is_kirby_model(g_scene.model[slot])) {
        original(rdram, ctx);
        return;
    }
    draw_lead(rdram, ctx, original, gobj, slot);
    if (!scenes_on()) return;
    int people[kPlayers - 1], n = 0;
    for (int p = 1; p < kPlayers; p++) {
        if (scene_shows(rdram, p)) people[n++] = p;
    }
    if (n == 0) return;
    if (g_trace && g_scene.drawn[slot] == 0) {
        g_scene.drawn[slot] = 1;
        fprintf(stdout, "[halberd] co-op trace: cutscene: Kirby (actor %u, model 0x%X), %d partner%s beside him\n", slot,
                g_scene.model[slot], n, n == 1 ? "" : "s");
        fflush(stdout);
    }
    // The picture's depth and right on the ground, from the cutscene's camera.
    const uint32_t camera = word(rdram, kSceneCamera);
    const uint32_t cam = camera != 0 ? word(rdram, camera + kGObjDObj) : 0;
    if (cam == 0 || !halberd::game_ram(cam)) return;
    float away[2] = {word_float(rdram, cam + kCameraAt) - word_float(rdram, cam + kCameraEye),
                     word_float(rdram, cam + kCameraAt + 8) - word_float(rdram, cam + kCameraEye + 8)};
    if (!unit(away[0], away[1])) return;
    const float right[2] = {-away[1], away[0]};
    const uint32_t dobj = word(rdram, gobj + kGObjDObj);
    float scale = dobj != 0 ? word_float(rdram, dobj + kDObjScaleX) : 1.0f;
    if (!(scale > 0.01f && scale < 100.0f)) scale = 1.0f;
    const float width = (g_scene.model[slot] >> 16) == 4 ? kCutsceneWidth : kSceneWidth;
    for (int k = 0; k < n; k++) draw_partner(rdram, ctx, original, gobj, slot, right, away, width * scale, k, people[k]);
}

// ---------------------------------------------------------------- title
//
// The title screen (func_80151CEC_ovl4(1), ovl4_1.c) has Kirby in the
// middle of the game's cast (func_80151338_ovl4, case 4: model 0x20007,
// animations 0x2009B and 0x2009C, drawn by func_800AB2C0). With co-op on, a
// Kirby for each further controller port the game counts
// (gValidControllerCount and contChannelMap; input.cpp adds a port plugged
// in later, so this follows it) stands beside him, drawn as the story
// cutscenes draw the partners (draw_copy): his model, in that port's
// player's colours, at kTitlePlaces, in his own animation a few frames
// behind the one before (his pose from a short history of it).

namespace {

constexpr uint32_t kStateStageSelect = 12;
constexpr uint32_t kSelectKirby = 0x300B8;
constexpr uint32_t kTitleKirby = 0x20007;
constexpr uint32_t kModelIdOf = 0x800E02D0;  // D_800E02D0: per object, the model it was given (func_800A9864)
constexpr uint32_t kControllerCount = 0x80048E98, kControllerPorts = 0x80048E9C;  // gValidControllerCount, contChannelMap
// From Kirby (x to the right, z to the camera): the cast stands 75 apart,
// Waddle Dee, Adeleine, Kirby, Dedede, Ribbon (above the ground), and
// Dedede's cape fills the gap on Kirby's right. So, a step back: in the gap
// on his left, between Waddle Dee and Adeleine, past Ribbon.
struct TitlePlace {
    float dx, dz;
};
constexpr TitlePlace kTitlePlaces[kPlayers - 1] = {{-38.0f, -30.0f}, {-112.0f, -30.0f}, {192.0f, -30.0f}};
constexpr int kTitleLag = 3;  // draws each Kirby is behind the one before (his loop is about 12)
constexpr uint32_t kPoseWords[] = {0x1C, 0x20, 0x24, 0x2C, 0x30, 0x34, 0x38, 0x40, 0x44, 0x48};  // a DObj's pos, angle, scale
constexpr int kPoseWordCount = static_cast<int>(std::size(kPoseWords));
constexpr int kPoseDObjs = 48, kPoseHistory = 32;

struct Title {
    bool on = false;      // the title screen runs
    bool results = false; // the Boss Battles' results are shown ("results")
    int shown = -1;       // Kirbys drawn (trace)
    uint32_t root = 0;    // whose poses these are
    int frames = 0;       // poses recorded
    std::array<std::array<uint32_t, kPoseDObjs * kPoseWordCount>, kPoseHistory> poses{};
    std::array<int, kPoseHistory> parts{};
} g_title;

// The model copies and palettes made before may be stale (a new screen's
// models): as for a cutscene.
void title_forget() {
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
    for (auto& m : g.models) m = {};
    g_title.root = 0;
    g_title.frames = 0;
}

// A model's DObjs, in draw order (as FreshMatrices walks them).
int pose_parts(uint8_t* rdram, uint32_t root, uint32_t out[kPoseDObjs]) {
    int n = 0, depth = 0;
    uint32_t stack[64];
    stack[depth++] = root;
    while (depth > 0 && n < kPoseDObjs) {
        const uint32_t d = stack[--depth];
        if (d == 0 || !halberd::game_ram(d)) continue;
        out[n++] = d;
        const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
        if (next != 0 && depth < 64 && d != root) stack[depth++] = next;
        if (child != 0 && depth < 64) stack[depth++] = child;
    }
    return n;
}

void pose_read(uint8_t* rdram, const uint32_t* parts, int n, uint32_t* to) {
    for (int i = 0; i < n; i++) {
        for (int w = 0; w < kPoseWordCount; w++) to[i * kPoseWordCount + w] = word(rdram, parts[i] + kPoseWords[w]);
    }
}
void pose_write(uint8_t* rdram, const uint32_t* parts, int n, const uint32_t* from) {
    for (int i = 0; i < n; i++) {
        for (int w = 0; w < kPoseWordCount; w++) word(rdram, parts[i] + kPoseWords[w]) = from[i * kPoseWordCount + w];
    }
}

// The players beside Kirby: each counted port's but the first's.
int title_people(uint8_t* rdram, int out[kPlayers - 1]) {
    int n = 0;
    for (int p = 1; p < kPlayers; p++) {
        if ((ports_in_use(rdram) & (1u << p)) != 0) out[n++] = p;
    }
    return n;
}

// ---------------------------------------------------------------- results
//
// After the Boss Battles (func_80182FE8_ovl5, state 26) the cast turns on the
// spot: "It's hopeless..." after a lost run (D_800D6B6C 1), Kirby tossed in the
// air after a won one (2). He is the middle of it (func_80182804_ovl5, the
// title's model), his friends stand around him a third of the way apart. The
// other players' Kirbys go around him, in the gaps between the friends.
constexpr TitlePlace kResultsPlaces[kPlayers - 1] = {{200.0f, -115.0f}, {-200.0f, -115.0f}, {0.0f, 230.0f}};

int results_people(uint8_t* rdram, int out[kPlayers - 1]) {
    int n = 0;
    for (int p = 1; p < kPlayers; p++) {
        if (scene_shows(rdram, p)) out[n++] = p;
    }
    return n;
}

} // namespace

// func_80151CEC_ovl4(mode): the logos (0) or the title screen (1), which
// returns when they are over.
void halberd::coop_around_title(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool title = static_cast<int32_t>(ctx->r4) == 1;
    if (title) title_forget();
    g_title.on = title;
    g_title.shown = -1;
    original(rdram, ctx);
    g_title.on = false;
    if (title) title_forget();
}

// "Perfect!", for a run won with nobody hurt (3): Kirby alone, dressed as
// the bosses, turning (func_80182A1C_ovl5, one model, drawn by func_800AB314).
// With others he makes room: all of them side by side, two in front and the
// others behind. True: drawn.
namespace {
constexpr uint32_t kPerfectKirby = 0x30009;
constexpr TitlePlace kPerfectPlaces[kPlayers - 1][kPlayers] = {
    {{-250.0f, 0.0f}, {250.0f, 0.0f}},
    {{0.0f, 0.0f}, {420.0f, -220.0f}, {-420.0f, -220.0f}},
    {{-230.0f, 0.0f}, {230.0f, 0.0f}, {-720.0f, -380.0f}, {720.0f, -380.0f}},
};
bool perfect_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (!g_title.results || gobj == 0 || !halberd::game_ram(gobj)) return false;
    const uint32_t slot = word(rdram, gobj + kGObjObjId), root = word(rdram, gobj + kGObjDObj);
    if (slot >= kSlots || word(rdram, kModelIdOf + 4 * slot) != kPerfectKirby || root == 0 || !halberd::game_ram(root)) return false;
    int people[kPlayers - 1];
    const int n = scenes_on() ? results_people(rdram, people) : 0;
    if (n == 0 && recoloured(0)) draw_lead(rdram, ctx, original, gobj, slot);
    if (n == 0) return recoloured(0);
    const TitlePlace* places = kPerfectPlaces[n - 1];
    draw_copy(rdram, ctx, original, gobj, slot, 0, places[0].dx, places[0].dz);
    for (int k = 0; k < n; k++) draw_copy(rdram, ctx, original, gobj, slot, people[k], places[k + 1].dx, places[k + 1].dz);
    return true;
}
} // namespace

void halberd::coop_around_battle_results(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    title_forget();
    g_title.results = true;
    g_title.shown = -1;
    original(rdram, ctx);
    g_title.results = false;
    title_forget();
}

// func_8019E128_ovl7(gobj): an enemy's or a boss's draw. The last boss's fight
// opens with one that is Kirby, Ribbon and the shard (ovl17b.c): the leader.
void halberd::coop_around_actor_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kArrival = 0x100F3;
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const uint32_t slot = !g.swapped && gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    const bool kirby = slot < kSlots && word(rdram, kModelIdOf + 4 * slot) == kArrival;
    if (kirby) keeby_slot(rdram, slot, true, lead_person());
    const uint32_t from = word(rdram, kDisplayListHead);
    original(rdram, ctx);
    if (kirby && recoloured(lead_person())) keeby_emitted(rdram, from, word(rdram, kDisplayListHead), 0, lead_person());
}

// func_800AB2C0(gobj): a model's draw; on the title screen, Kirby's with
// the other players' beside him.
void halberd::coop_around_title_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    halberd::skip_between_drawing(word(rdram, kDisplayListHead));
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const uint32_t slot = gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    const uint32_t id = slot < kSlots ? word(rdram, kModelIdOf + 4 * slot) : 0;
    if (id == kSelectKirby && word(rdram, kGameState) == kStateStageSelect) {  // (the stage select's Kirby: "start")
        select_draw(rdram, ctx, original, gobj, slot);
        return;
    }
    if (id != kTitleKirby || !(g_title.on || g_title.results)) {
        original(rdram, ctx);
        return;
    }
    draw_lead(rdram, ctx, original, gobj, slot);
    if (!settings().coop) return;
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (root == 0 || !halberd::game_ram(root)) return;
    uint32_t parts[kPoseDObjs];
    const int n = pose_parts(rdram, root, parts);
    if (root != g_title.root) {
        g_title.root = root;
        g_title.frames = 0;
    }
    const int now = g_title.frames % kPoseHistory;
    pose_read(rdram, parts, n, g_title.poses[now].data());
    g_title.parts[now] = n;
    g_title.frames++;
    int people[kPlayers - 1];
    const int shown = g_title.results ? results_people(rdram, people) : title_people(rdram, people);
    if (shown != g_title.shown) {
        g_title.shown = shown;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: %s: %d Kirby%s beside Kirby\n", g_title.results ? "Boss Battles' results" : "title", shown, shown == 1 ? "" : "s");
            fflush(stdout);
        }
    }
    for (int k = 0; k < shown; k++) {
        // Its pose kTitleLag draws behind the one before (the oldest kept, early on).
        const int back = std::min(kTitleLag * (k + 1), g_title.frames - 1);
        const int then = (g_title.frames - 1 - back) % kPoseHistory;
        const bool lag = back > 0 && g_title.parts[then] == n;
        if (lag) pose_write(rdram, parts, n, g_title.poses[then].data());
        float dx = kTitlePlaces[k].dx, dz = kTitlePlaces[k].dz;
        if (g_title.results) {  // (the cast turns)
            const float yaw = word_float(rdram, root + kDObjAngleY), c = std::cos(yaw), sn = std::sin(yaw);
            dx = kResultsPlaces[k].dx * c + kResultsPlaces[k].dz * sn;
            dz = kResultsPlaces[k].dz * c - kResultsPlaces[k].dx * sn;
        }
        draw_copy(rdram, ctx, original, gobj, slot, people[k], dx, dz);
        if (lag) pose_write(rdram, parts, n, g_title.poses[now].data());
    }
}

// ---------------------------------------------------------------- game over
//
// The game over screen (func_80159EFC_ovl4, ovl4_5.c) has the cast asleep
// in a heap on a turning stand: one model (0x300B7, drawn by
// func_800AB314), Kirby the root's fifth part. With co-op on, the players
// the story cutscenes show sleep there too: his parts alone, drawn again
// (draw_copy) in their colours at kGameOverPlaces on the stand.

namespace {

constexpr uint32_t kGameOverCast = 0x300B7;
constexpr uint32_t kGameOverKirbyPart = 4;  // the root's parts: Adeleine, Dedede, Waddle Dee, the stand, Kirby
constexpr uint32_t kGameOverKirbyPalette = 3;  // his skin's (a 4-bit texture's palette)
struct StandPlace {
    float x, z;
};
// On the stand (Kirby at 150, 70; Waddle Dee -150, 80; Adeleine 0, 170;
// Dedede 0, -120): beside Kirby, beside Waddle Dee, past Kirby.
constexpr StandPlace kGameOverPlaces[kPlayers - 1] = {{190.0f, -80.0f}, {-190.0f, -80.0f}, {250.0f, 160.0f}};

bool game_over_screen(uint8_t* rdram) {
    const uint32_t state = word(rdram, kGameState);
    return state == 16 || state == 17;  // (game_tick: func_80159EFC_ovl4 runs in them)
}

} // namespace

// func_800AB314(gobj): a model's draw; on the game over screen, the cast's
// with the other players' Kirbys among them.
void halberd::coop_around_gameover_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    halberd::skip_between_drawing(word(rdram, kDisplayListHead));
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    if (perfect_draw(rdram, ctx, original, gobj)) return;  // ("results")
    const uint32_t slot = gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    if (slot >= kSlots || word(rdram, kModelIdOf + 4 * slot) != kGameOverCast || !game_over_screen(rdram)) {
        original(rdram, ctx);
        return;
    }
    int people[kPlayers], n = 0;  // drawn again; player 1 in the place it has, if not in Kirby's own colours
    for (int p = recoloured(0) ? 0 : 1; p < kPlayers; p++) {
        if (p == 0 || (scenes_on() && scene_shows(rdram, p))) people[n++] = p;
    }
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    uint32_t kirby = root != 0 && halberd::game_ram(root) ? word(rdram, root + kDObjFirstChild) : 0;
    for (uint32_t k = 0; k < kGameOverKirbyPart && kirby != 0; k++) kirby = word(rdram, kirby + kDObjNext);
    if (n == 0 || kirby == 0 || !halberd::game_ram(kirby)) {
        original(rdram, ctx);
        return;
    }
    // Kirby's parts (or all but his) left out of a draw.
    uint32_t hidden[64][2];
    int n_hidden = 0;
    auto show = [&] {
        for (int i = 0; i < n_hidden; i++) word(rdram, hidden[i][0] + kDObjDisplayList) = hidden[i][1];
        n_hidden = 0;
    };
    auto hide = [&](bool kirbys) {
        std::pair<uint32_t, bool> stack[64];  // a part, and whether its parent is one of Kirby's
        int depth = 0;
        stack[depth++] = {root, false};
        while (depth > 0) {
            const auto [d, parent_kirby] = stack[--depth];
            if (d == 0 || !halberd::game_ram(d)) continue;
            const bool his = parent_kirby || d == kirby;
            const uint32_t dl = word(rdram, d + kDObjDisplayList);
            if (his == kirbys && dl != 0 && n_hidden < 64) {
                hidden[n_hidden][0] = d;
                hidden[n_hidden][1] = dl;
                n_hidden++;
                word(rdram, d + kDObjDisplayList) = 0;
            }
            const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
            if (next != 0 && depth < 64 && d != root) stack[depth++] = {next, parent_kirby};
            if (child != 0 && depth < 64) stack[depth++] = {child, his};
        }
    };
    if (people[0] == 0) hide(true);
    original(rdram, ctx);
    show();
    hide(false);
    // His place on the stand to theirs, turned as the stand is.
    const float yaw = word_float(rdram, root + kDObjAngleY);
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float kx = word_float(rdram, kirby + kDObjPosX), kz = word_float(rdram, kirby + kDObjPosZ);
    // His skin is a texture with palette kGameOverKirbyPalette of the 80
    // colours a part before him (the stand) loads: that palette is loaded
    // again, in the player's colours, before each copy, and as it was after.
    const uint32_t src = word(rdram, kModelOf + 4 * slot);
    uint32_t colours = 0;
    for (uint32_t o = 0; o + 8 <= kKeebyModelBytes && !is_copy(src); o += 8) {
        if (word(rdram, src + o) == 0xFD100000 && (word(rdram, src + o + 4) >> 24) == 0x80) {
            colours = word(rdram, src + o + 4) + 32 * kGameOverKirbyPalette;
            break;
        }
    }
    auto load_palette = [&](uint32_t pal) {
        const uint32_t list[][2] = {
            {0xFD100000, pal},                                                // G_SETTIMG, 16-bit, width 1
            {0xE8000000, 0},                                                  // G_RDPTILESYNC
            {0xF5000000 | (0x100 + 16 * kGameOverKirbyPalette), 0x07000000},  // G_SETTILE: the load tile at the palette
            {0xE6000000, 0},                                                  // G_RDPLOADSYNC
            {0xF0000000, 0x07000000 | (15u << 14)},                           // G_LOADTLUT: 16 colours
            {0xE7000000, 0},                                                  // G_RDPPIPESYNC
        };
        for (const auto& cmd : list) {
            const uint32_t head = word(rdram, kDisplayListHead);
            word(rdram, head) = cmd[0];
            word(rdram, head + 4) = cmd[1];
            word(rdram, kDisplayListHead) = head + 8;
        }
    };
    for (int k = 0; k < n && colours != 0; k++) {
        palette_room();
        const uint32_t pal = keeby_palette(rdram, colours, people[k], 16);
        load_palette(pal != 0 ? pal : colours);
        const int place = people[0] == 0 ? k - 1 : k;
        const float lx = place < 0 ? 0.0f : kGameOverPlaces[place].x - kx, lz = place < 0 ? 0.0f : kGameOverPlaces[place].z - kz;
        draw_copy(rdram, ctx, original, gobj, slot, people[k], lx * c + lz * s, lz * c - lx * s);
    }
    if (colours != 0) load_palette(colours);
    show();
}

// ---------------------------------------------------------------- start
//
// With co-op on, a level starts in co-op: when the game starts playing a
// level (func_800F6AD4(0), game_tick's state 15: a stage picked, the next
// one, the room again after a lost life; not a door to the next area,
// D_800BE4F8 2 after the last), each player on a controller port the game
// counts (as the title does; port 1, the keyboard's, always) who is not in
// joins at once, as START would (join: everyone at full health), in the
// level's first frames, where a new room brings the partners back. A
// player who dropped out (holding START) stays out, level after level,
// until START again. The story cutscenes and the Theater's movies
// (func_80154D60_ovl6, state 21 or 34) show the same players beside Kirby.

namespace {

constexpr uint32_t kLevelEndNextArea = 2;  // D_800BE4F8 after a level's run: a door to the next area

struct Start {
    bool pending = false;         // a level's run started: the players join (start_frame)
    uint32_t last_end = 0;        // D_800BE4F8 after the last run
    bool out[kPlayers] = {};      // by person: dropped out by hand
    bool lost[kPlayers] = {};     // by person: went down in this run of the Boss Battles (one life each: out until it ends)
    bool hurt[kPlayers] = {};     // by person: in it, and without full health when last seen
    uint16_t raw[kPlayers] = {};  // by port: its buttons last frame, counted by the game or not
} g_start;

// What each player takes to the next level: the game takes one power
// (D_800D6E54, which plyInit makes Kirby's ability and func_800A2E98 the
// HUD's) and one health (gKirbyHp), in the lead's globals, and the
// partners' are in their copies. With player 2-4 leading at a level's end
// player 1 leads again (coop_around_level_run), but the globals stayed
// where they were: player 1 took the leader's power and health, and the
// leader came along (or joined) with player 1's, or none (player 1 down).
// So the globals go with their players there: player 1 playing as a
// partner trades them with the leader (as swap_roles does, the HUD's
// state staying put); player 1 down or out starts afresh (as one coming
// back does), and the leader's are kept for its join at the next level's
// start (start_frame), as is any partner's whose object went.
struct Carry {
    bool set = false;
    uint32_t power[kPlayers] = {};
    float hp[kPlayers] = {};  // (0: none kept)
} g_carry;

void carry_end(uint8_t* rdram) {
    g_carry = {};
    g_carry.set = true;
    const int lead = lead_person();
    if (!going_down(0)) {
        g_carry.power[lead] = word(rdram, kKirbyHp + 4);
        g_carry.hp[lead] = health(rdram, 0);
    }
    int back = 0;  // player 1's place, playing as a partner
    for_partners([&](int i) {
        const Kirby& k = g.k[i];
        if (k.person < 0 || going_down(i) || k.globals.empty() || !(health(rdram, i) > 0.0f)) return;
        g_carry.power[k.person] = get_word(i, kKirbyHp + 4);
        g_carry.hp[k.person] = health(rdram, i);
        if (k.person == 0 && back == 0) back = i;
    });
    if (lead != 0 && back != 0) {
        uint32_t screen[kHudScreen.size / 4];
        for (uint32_t s = 0; s < kHudScreen.size / 4; s++) screen[s] = word(rdram, kHudScreen.address + 4 * s);
        swap_globals(rdram, g.k[back]);
        for (uint32_t s = 0; s < kHudScreen.size / 4; s++) {
            const uint32_t a = kHudScreen.address + 4 * s;
            if (std::find(std::begin(kHudOwn), std::end(kHudOwn), a) == std::end(kHudOwn)) word(rdram, a) = screen[s];
        }
    } else if (lead != 0) {
        word(rdram, kKirbyHp + 4) = word(rdram, kHudPower) = 0;
        word(rdram, kKirbyHp) = float_bits(join_health(rdram, 0, false));  // (player 1 was down: it comes back)
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: carry: player %d led%s; powers %u %u %u %u, health %.0f %.0f %.0f %.0f\n", lead + 1,
                lead != 0 && back != 0 ? " (globals traded with player 1's)" : "", g_carry.power[0], g_carry.power[1], g_carry.power[2],
                g_carry.power[3], g_carry.hp[0], g_carry.hp[1], g_carry.hp[2], g_carry.hp[3]);
        fflush(stdout);
    }
}

// Player `person` joined at a level's start (start_frame): its power from
// the last level's end, and its health up to a joiner's (join: the lead's
// is its own, up to that too).
void carry_join(uint8_t* rdram, int person) {
    if (!g_carry.set || person == 0) return;
    for_partners([&](int i) {
        if (!g.k[i].active || g.k[i].person != person) return;
        set_word(i, kKirbyHp + 4, g_carry.power[person]);
        set_word(i, kHudPower, g_carry.power[person]);
        if (g_carry.hp[person] > 0.0f && g_carry.hp[person] < health(rdram, i)) set_partner_health(i, g_carry.hp[person]);
    });
}

// The ports the game counts, as a mask by person.
// The game never takes a port back out of its count (a controller unplugged
// since, `connected_ports` in the settings file), so a player without a controller
// or the keyboard is left out here.
uint32_t ports_in_use(uint8_t* rdram) {
    uint32_t mask = 1;
    const int32_t count = static_cast<int32_t>(word(rdram, kControllerCount));
    for (int32_t i = 0; i < count && i < kPlayers; i++) {
        const int port = static_cast<int8_t>(byte_at(rdram, kControllerPorts + static_cast<uint32_t>(i)));
        if (port >= 0 && port < kPlayers && here(port)) mask |= 1u << port;
    }
    return mask;
}

void start_frame(uint8_t* rdram, recomp_context* ctx) {
    if (word(rdram, kGameState) == kStateBossBattles) {
        for (int i = 0; i < kPlayers; i++) {
            const int p = i == 0 ? lead_person() : g.k[i].person;
            if (p >= 0 && p < kPlayers && (i == 0 || (playing(rdram, i) && g.k[i].fresh_windows == 0))) g_start.hurt[p] = health(rdram, i) < 6.0f;
        }
    }
    const uint32_t ports = ports_in_use(rdram);
    // START on a port the game does not count never reaches co-op (its
    // player's pad reads nothing): say so.
    for (int port = 0; port < kPlayers; port++) {
        const uint16_t raw = halberd::input_port_buttons(port);
        const bool press = (raw & 0x1000) != 0 && (g_start.raw[port] & 0x1000) == 0;
        g_start.raw[port] = raw;
        uint16_t b = 0;
        float x = 0.0f, y = 0.0f;
        if (!press || halberd::input_get_player(port, &b, &x, &y)) continue;
        std::string counted;
        for (int p = 0; p < kPlayers; p++) {
            if ((ports & (1u << p)) != 0) counted += (counted.empty() ? "" : " ") + std::to_string(p + 1);
        }
        fprintf(stdout, "[halberd] co-op: START on port %d: player %d not joined: the port is not connected for the game "
                        "(it has ports %s; [input] connected_ports)\n", port + 1, port + 1, counted.c_str());
        fflush(stdout);
    }
    if (!g_start.pending) return;
    g_start.pending = false;
    int joined = 0;
    for (int person = 0; person < kPlayers; person++) {
        if ((ports & (1u << person)) == 0 || g_start.out[person] || start_lost(rdram, person)) continue;
        bool in = lead_person() == person;
        for_partners([&](int i) { in = in || (g.k[i].active && g.k[i].person == person); });
        if (in) continue;
        join(rdram, ctx, person, false);
        carry_join(rdram, person);
        g.people[person].start_held = 0;
        joined++;
    }
    g_carry.set = false;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: start: ports 0x%X, %d joined, out", ports, joined);
        for (int person = 0; person < kPlayers; person++) {
            if (g_start.out[person]) fprintf(stdout, " %d", person + 1);
        }
        fprintf(stdout, "\n");
        fflush(stdout);
    }
}

void start_down(uint8_t* rdram, int person) {
    if (person >= 0 && person < kPlayers && word(rdram, kGameState) == kStateBossBattles) g_start.lost[person] = true;
}
bool start_lost(uint8_t* rdram, int person) {
    return word(rdram, kGameState) == kStateBossBattles && person >= 0 && person < kPlayers && g_start.lost[person];
}
void start_out(int person, bool out) {
    if (person >= 0 && person < kPlayers) g_start.out[person] = out;
}

// START from a player not in the game that brings no one in (the START
// block, coop_frame); a full house or a taken slot says so in join.
void start_refused(int person, int cooldown) {
    fprintf(stdout, "[halberd] co-op: START on port %d: player %d not joined: it just left or went down (again in %d frames)\n",
            person + 1, person + 1, cooldown);
    fflush(stdout);
}

// Player `person` (2-4) beside Kirby in the story cutscenes and the Theater.
bool here(int person) {
    static const char* const aids[kPlayers] = {nullptr, "HALBERD_COOP_TEST_P2", "HALBERD_COOP_TEST_P3", "HALBERD_COOP_TEST_P4"};
    return person == 0 || halberd::input_player_plugged(person) || std::getenv(aids[person]) != nullptr;
}
// One who played, or will as a level starts, and is still here.
bool scene_shows(uint8_t* rdram, int person) {
    return person <= g_scene_test_partners || (g_scene.seen[person] && here(person)) || start_shows(rdram, person);
}
bool start_shows(uint8_t* rdram, int person) {
    return halberd::settings().coop && person > 0 && person < kPlayers && (ports_in_use(rdram) & (1u << person)) != 0 &&
           !g_start.out[person];
}

// The stage select (state 12, ovl4_2.c): once a stage is picked the camera
// pulls back from Adeleine's sketchbook to the cast around it
// (func_80152E38_ovl4: Kirby is model 0x300B8, the minigames' Kirby, who
// waves, animation 0x30116). The players who will start the stage stand
// beside him, as in a cutscene (draw_partner), each in his pose a few
// draws behind the one before (as on the title).
constexpr uint32_t kCurrentCamera = 0x8004A7C8;  // omCurrentCamera: the camera drawing (its Camera: eye, at)
constexpr float kSelectWidth = 100.0f;           // Kirby's width there
// Kirby is at the picture's right edge, Dedede behind him and the stump
// with the book to his left: one at his left, one behind him, one behind
// the first (as kScenePlaces: to the left in the picture, away).
constexpr ScenePlace kSelectPlaces[kPlayers - 1] = {{0.9f, 0.9f}, {-0.5f, 1.9f}, {1.2f, 2.1f}};

struct Select {
    uint32_t root = 0;  // whose poses these are
    int frames = 0;
    int shown = -1;     // (trace)
    std::array<std::array<uint32_t, kPoseDObjs * kPoseWordCount>, kPoseHistory> poses{};
    std::array<int, kPoseHistory> parts{};
} g_select;

void select_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot) {
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (root == 0 || !halberd::game_ram(root)) {
        original(rdram, ctx);
        return;
    }
    if (root != g_select.root) {  // a new stage select: its models are new memory
        g_select.root = root;
        g_select.frames = 0;
        g_select.shown = -1;
        std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
        for (auto& m : g.models) m = {};
    }
    draw_lead(rdram, ctx, original, gobj, slot);
    uint32_t parts[kPoseDObjs];
    const int n = pose_parts(rdram, root, parts);
    const int now = g_select.frames % kPoseHistory;
    pose_read(rdram, parts, n, g_select.poses[now].data());
    g_select.parts[now] = n;
    g_select.frames++;
    int people[kPlayers - 1], shown = 0;
    for (int p = 1; p < kPlayers; p++) {
        if (start_shows(rdram, p)) people[shown++] = p;
    }
    if (g_trace && shown != g_select.shown) {
        g_select.shown = shown;
        fprintf(stdout, "[halberd] co-op trace: stage select: %d Kirby%s beside Kirby\n", shown, shown == 1 ? "" : "s");
        fflush(stdout);
    }
    const uint32_t camera = word(rdram, kCurrentCamera);
    const uint32_t cam = camera != 0 && halberd::game_ram(camera) ? word(rdram, camera + kGObjDObj) : 0;
    if (shown == 0 || cam == 0 || !halberd::game_ram(cam)) return;
    float away[2] = {word_float(rdram, cam + kCameraAt) - word_float(rdram, cam + kCameraEye),
                     word_float(rdram, cam + kCameraAt + 8) - word_float(rdram, cam + kCameraEye + 8)};
    const float down = word_float(rdram, cam + kCameraEye + 4) - word_float(rdram, cam + kCameraAt + 4);
    // (not while it still looks down at the book: they would show at its edge)
    if (!(std::sqrt(away[0] * away[0] + away[1] * away[1]) > down) || !unit(away[0], away[1])) return;
    const float right[2] = {-away[1], away[0]};
    for (int k = 0; k < shown; k++) {
        const int back = std::min(kTitleLag * (k + 1), g_select.frames - 1);
        const int then = (g_select.frames - 1 - back) % kPoseHistory;
        const bool lag = back > 0 && g_select.parts[then] == n;
        if (lag) pose_write(rdram, parts, n, g_select.poses[then].data());
        const ScenePlace& p = kSelectPlaces[k];
        draw_copy(rdram, ctx, original, gobj, slot, people[k], (-p.side * right[0] + p.back * away[0]) * kSelectWidth,
                  (-p.side * right[1] + p.back * away[1]) * kSelectWidth);
        if (lag) pose_write(rdram, parts, n, g_select.poses[now].data());
    }
}

} // namespace

// The mode calls a won run perfect by gKirbyHp, the lead's: with others, only
// if they all have full health and nobody went down.
bool halberd::coop_battles_perfect() {
    for (int p = 0; p < kPlayers; p++) {
        if (g_start.lost[p] || g_start.hurt[p]) return false;
    }
    return true;
}

// func_800F6AD4(mode): a level's run (a room, until it changes level or
// area or Kirby is out); mode 0 the game's, 1 a demo.
void halberd::coop_around_level_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    // Boss Battles run each boss as a level of its own, and the health is kept
    // from one to the next: the players come along as to a next area.
    constexpr uint32_t kBossList = 0x800BE438;  // D_800BE438: world, stage and a third word each, then -1
    constexpr uint32_t kRunWorld = 0x800D6B98, kRunStage = 0x800D6B9C, kBattles = 0x800D6B6C;  // (1: given up)
    const bool battles = word(rdram, kGameState) == kStateBossBattles;
    const bool play = static_cast<int32_t>(ctx->r4) == 0 || battles;  // (else the title's demo, left as it is)
    bool last_boss_of_all = false;
    if (battles) {
        const auto at = [&](uint32_t n) { return word(rdram, kRunWorld) == word(rdram, kBossList + 12 * n) && word(rdram, kRunStage) == word(rdram, kBossList + 12 * n + 4); };
        uint32_t n = 0;
        while (n < 16 && word(rdram, kBossList + 12 * n) != 0xFFFFFFFF && !at(n)) n++;
        if (n == 0) {
            std::fill(std::begin(g_start.lost), std::end(g_start.lost), false);
            std::fill(std::begin(g_start.hurt), std::end(g_start.hurt), false);
            g_start.last_end = 0;
            g_carry = {};  // (no powers there)
        }
        last_boss_of_all = word(rdram, kBossList + 12 * (n + 1)) == 0xFFFFFFFF;
        forget_footing();
        g.pose = g.pose_lead_pending = false;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: Boss Battles: boss %u (world %u stage %u)%s\n", n + 1, word(rdram, kRunWorld) + 1,
                    word(rdram, kRunStage) + 1, last_boss_of_all ? ", the last" : "");
            fflush(stdout);
        }
    }
    g_health_capped = play;
    cap_health(rdram);
    g_start.pending = play && settings().coop && g_start.last_end != kLevelEndNextArea;
    original(rdram, ctx);
    g_start.pending = false;
    g_health_capped = false;
    if (!play) return;
    g_start.last_end = word(rdram, kLevelEndKindAt);
    if (battles) g_start.last_end = g_start.last_end == 6 || last_boss_of_all || word(rdram, kBattles) == 1 ? 6 : kLevelEndNextArea;
    if (g_start.last_end != kLevelEndNextArea) carry_end(rdram);  // (each player's power to the next level)
    // Out of the level (not to its next area) with player 2-4 leading:
    // player 1 leads again, in the menus (the game's controller) and the
    // next level, the one led as a partner in its place.
    if (g_start.last_end != kLevelEndNextArea && lead_person() != 0) {
        for_partners([&](int i) {
            if (g.k[i].person == 0) g.k[i].person = lead_person();
        });
        g.k[0].person = 0;
        g.lead_back = 0;
        g.hud_split = 0;
        halberd::input_set_lead(0);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: start: player 1 leads again\n");
            fflush(stdout);
        }
    }
}

// ---------------------------------------------------------------- spots
//
// A partner made on the lead's spot (a level's start, a new room, a join)
// is put at once where it stands beside the lead, instead of walking out
// of the lead (step_out): at its scene place's side (kScenePlaces, where a
// scene draws it) along the lead's piece of path (func_800F98EC moves a
// slot along it, func_800F9020 gives a point of it), at the lead's height
// above the path. In its first windows it is put there after each
// catch_up (run_object), so it is there from its first drawn frame. When
// the lead's scene ends (a new room's walk out of its door: the partners
// hidden, drawn beside the lead) it is put there and drawn from where its
// copy was, easing onto its spot (kGlideFrames). Where neither side has
// path, the ground there is not level with the lead's, or it is falling
// soon after (kSpotWatch: a gap the path crosses), it steps out as before.
// In a boss's arena with stepping stones (4-5's lava, kStones) each takes
// a stone of its own, and none steps out there.

namespace {

recomp_func_t* g_path_move = nullptr;   // func_800F98EC(slot, distance): along its path (returns nonzero at its end)
recomp_func_t* g_path_point = nullptr;  // func_800F9020(Vector*, node, progress): the path's point there
constexpr uint32_t kPathPoint = 0x80EFFEC0;  // (the Vector func_800F9020 writes)
constexpr float kSpotRise = 20.0f;      // the path's height there against the lead's, at most
constexpr int kGlideFrames = 10;
constexpr int kSpotWatch = 20;          // frames after it is put there in which a fall (kSpotDrop below) takes it back
constexpr float kSpotDrop = 30.0f;

struct Spot {
    bool pending = false;     // to be put at its spot (made on the lead's spot)
    bool after_scene = false; // the lead's scene just ended: from its copy's place
    float side = 0.0f;        // its side (in Kirby's widths, + the picture's left) while it holds it; 0 none
    float glide[3] = {};      // drawn this far from where it is (x, z, y), easing to nothing
    int glide_frames = 0;
    int watch = 0;            // frames left of kSpotWatch
    float put_y = 0.0f;       // the height it was put at
};
Spot g_spot[kPlayers];

struct PathAt {
    uint32_t node = 0;
    float progress = 0.0f;
    float pos[3] = {};
};

bool path_point(uint8_t* rdram, const recomp_context* ctx, uint32_t node, float progress, float out[3]) {
    if (g_path_point == nullptr || call(rdram, ctx, g_path_point, kPathPoint, node, float_bits(progress)) != 0) return false;
    for (uint32_t k = 0; k < 3; k++) out[k] = word_float(rdram, kPathPoint + 4 * k);
    return std::isfinite(out[0] + out[1] + out[2]);
}

// `distance` along the path from (node, progress), with `slot`'s path
// arrays (put back after); false where the path ends first.
bool path_from(uint8_t* rdram, const recomp_context* ctx, uint32_t slot, uint32_t node, float progress, float distance,
               PathAt& out) {
    if (g_path_move == nullptr || !std::isfinite(distance)) return false;
    const uint32_t saved_node = word(rdram, kRailNode + 4 * slot), saved_progress = word(rdram, kRailProgress + 4 * slot);
    word(rdram, kRailNode + 4 * slot) = node;
    word(rdram, kRailProgress + 4 * slot) = float_bits(progress);
    const int32_t r = call(rdram, ctx, g_path_move, slot, float_bits(distance));
    out.node = word(rdram, kRailNode + 4 * slot);
    out.progress = word_float(rdram, kRailProgress + 4 * slot);
    word(rdram, kRailNode + 4 * slot) = saved_node;
    word(rdram, kRailProgress + 4 * slot) = saved_progress;
    return r == 0 && node_ok(rdram, out.node) && path_point(rdram, ctx, out.node, out.progress, out.pos);
}

// The spot `want` along the picture's left (negative: its right) from the
// lead, on the lead's path, as partner i's slot finds it.
bool spot_at(uint8_t* rdram, const recomp_context* ctx, int i, float want, PathAt& out) {
    const uint32_t slot = kSlotOf[i], node = word(rdram, kRailNode);
    const float progress = word_float(rdram, kRailProgress);
    float base[3], right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
    if (!node_ok(rdram, node) || !path_point(rdram, ctx, node, progress, base) || !unit(right[0], right[1])) return false;
    auto left = [&](const PathAt& s) { return -((s.pos[0] - base[0]) * right[0] + (s.pos[2] - base[2]) * right[1]); };
    // The way along the path that goes to that side, then nearer (it may bend).
    float d = want, got = 0.0f;  // (about as far along the path as across the picture)
    if (!path_from(rdram, ctx, slot, node, progress, d, out) || (got = left(out)) * want <= 0.0f) {
        d = -d;
        if (!path_from(rdram, ctx, slot, node, progress, d, out) || (got = left(out)) * want <= 0.0f) return false;
    }
    for (int n = 0; n < 6 && std::fabs(got - want) > 1.0f; n++) {
        d *= want / got;
        if (std::fabs(d) > 8.0f * std::fabs(want) || !path_from(rdram, ctx, slot, node, progress, d, out)) return false;
        got = left(out);
        if (got * want <= 0.0f) return false;
    }
    return std::fabs(got - want) <= 4.0f && std::fabs(out.pos[1] - base[1]) <= kSpotRise;
}

// Partner i at `at` (its x and z; y the lead's above the path), at rest.
void spot_put(uint8_t* rdram, int i, const PathAt& at, float base_y) {
    const uint32_t slot = kSlotOf[i];
    const float y = word_float(rdram, kPosY) + (at.pos[1] - base_y);
    const float d[3] = {at.pos[0] - word_float(rdram, kPosX + 4 * slot), y - word_float(rdram, kPosY + 4 * slot),
                        at.pos[2] - word_float(rdram, kPosZ + 4 * slot)};
    if (!std::isfinite(d[0] + d[1] + d[2])) return;
    for (uint32_t a : {kRailNode, 0x800E6150u}) word(rdram, a + 4 * slot) = at.node;
    for (uint32_t a : {kRailProgress, 0x800E6D90u}) word(rdram, a + 4 * slot) = float_bits(at.progress);
    for (uint32_t a : {kPosX, kCurPosX}) word(rdram, a + 4 * slot) = float_bits(at.pos[0]);
    for (uint32_t a : {kPosY, kCurPosY}) word(rdram, a + 4 * slot) = float_bits(y);
    for (uint32_t a : {kPosZ, kCurPosZ}) word(rdram, a + 4 * slot) = float_bits(at.pos[2]);
    for (uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
    // its idea of where it is (gPositionState: feet, head, their x/z on
    // the path, their heights), moved with it
    auto shift = [&](uint32_t offset, float by) {
        const uint32_t a = kPositionState + offset;
        uint32_t v = get_word(i, a);
        float f;
        std::memcpy(&f, &v, sizeof(f));
        set_word(i, a, float_bits(f + by));
    };
    for (uint32_t o : {0x04u, 0x28u}) {
        shift(o, d[0]);
        shift(o + 4, d[1]);
        shift(o + 8, d[2]);
    }
    for (uint32_t o : {0x34u, 0x3Cu}) {
        shift(o, d[0]);
        shift(o + 4, d[2]);
    }
    shift(0x44, d[1]);
    shift(0x48, d[1]);
    Kirby& k = g.k[i];
    k.stacked = false;
    k.step_frames = 0;
    k.step_best = 0.0f;
    k.step_back = false;
    k.offscreen_frames = k.far_frames = 0;
    if (k.person >= 0) g.people[k.person].step = 0.0f;
}

// 4-5's arena (world 4 stage 5: D_800BE500 3, D_800BE504 4, area 0): four
// stepping stones float in the lava (job 0x1D, models 0x600BF-0x600C2), the
// lead starting on the second. Each partner takes another (by place, the
// nearest first), on the path's point nearest it, at the lead's height
// above its own stone (they bob); none walks out of the lead there.
constexpr uint32_t kStoneJob = 0x1D, kStoneModels = 0x600BF;
bool stones(uint8_t* rdram) {
    return word(rdram, 0x800BE500) == 3 && word(rdram, 0x800BE504) == 4 && word(rdram, 0x800BE508) == 0;
}

// The point of the room's path nearest (x, z).
bool path_nearest(uint8_t* rdram, const recomp_context* ctx, float x, float z, PathAt& out) {
    const uint32_t table = word(rdram, kTrackTable);
    if (!in_kseg0(table)) return false;
    const uint32_t count = std::min<uint32_t>(word(rdram, table), 64);
    float best = INFINITY;
    for (uint32_t node = 0; node < count; node++) {
        if (!node_ok(rdram, node)) continue;
        float lo = 0.0f, hi = 1.0f, at = 0.0f;
        for (int pass = 0; pass < 3; pass++) {  // (finer around the best each time)
            float pass_best = INFINITY;
            for (int k = 0; k <= 32; k++) {
                const float t = lo + (hi - lo) * static_cast<float>(k) / 32.0f;
                float pt[3];
                if (!path_point(rdram, ctx, node, t, pt)) continue;
                const float d = (pt[0] - x) * (pt[0] - x) + (pt[2] - z) * (pt[2] - z);
                if (d < pass_best) {
                    pass_best = d;
                    at = t;
                }
            }
            const float w = (hi - lo) / 32.0f;
            lo = std::max(0.0f, at - w);
            hi = std::min(1.0f, at + w);
            if (pass == 2 && pass_best < best) {
                best = pass_best;
                out.node = node;
                out.progress = std::clamp(at, 0.001f, 0.999f);
            }
        }
    }
    return std::isfinite(best) && path_point(rdram, ctx, out.node, out.progress, out.pos);
}

// Partner i's stone in 4-5 (its point: the path's, the height the lead's
// above its stone against the lead's above the path at `base_y`).
bool stone_spot(uint8_t* rdram, const recomp_context* ctx, int i, float base_y, PathAt& out) {
    uint32_t list[4];
    int n = 0;
    for (uint32_t s = 0; s < kSlots && n < 4; s++) {
        const uint32_t model = word(rdram, 0x800E02D0 + 4 * s);  // (kModelIdOf, "title")
        if (word(rdram, kJobKind + 4 * s) == kStoneJob && model >= kStoneModels && model < kStoneModels + 4) list[n++] = s;
    }
    if (n < 2) return false;
    const float lx = word_float(rdram, kPosX), lz = word_float(rdram, kPosZ);
    auto dist = [&](uint32_t s) {
        const float dx = word_float(rdram, kPosX + 4 * s) - lx, dz = word_float(rdram, kPosZ + 4 * s) - lz;
        return dx * dx + dz * dz;
    };
    std::sort(list, list + n, [&](uint32_t a, uint32_t b) { return dist(a) < dist(b); });  // the lead's first
    if (i >= n) return false;
    const uint32_t stone = list[i];
    if (!path_nearest(rdram, ctx, word_float(rdram, kPosX + 4 * stone), word_float(rdram, kPosZ + 4 * stone), out)) return false;
    out.pos[1] = base_y + (word_float(rdram, kPosY + 4 * stone) - word_float(rdram, kPosY + 4 * list[0]));
    return std::isfinite(out.pos[1]);
}

// Partner i's spot: its own side, else the next one free on either side.
bool spot_find(uint8_t* rdram, const recomp_context* ctx, int i, PathAt& out, float base_y) {
    if (stones(rdram)) {
        g_spot[i].side = 0.0f;
        return stone_spot(rdram, ctx, i, base_y, out);
    }
    static constexpr float kSides[] = {1.0f, -1.0f, 2.0f, -2.0f, 3.0f, -3.0f};
    float order[1 + std::size(kSides)];
    size_t n = 0;
    order[n++] = kScenePlaces[i - 1].side;
    for (float s : kSides) {
        if (s != order[0]) order[n++] = s;
    }
    for (size_t k = 0; k < n; k++) {
        bool taken = false;
        for_partners([&](int o) { taken = taken || (o != i && alive(rdram, o) && g_spot[o].side == order[k]); });
        if (taken || !spot_at(rdram, ctx, i, order[k] * kSceneWidth, out)) continue;
        g_spot[i].side = order[k];
        return true;
    }
    g_spot[i].side = 0.0f;
    return false;
}

// Partner i put at its spot now; false if it has none (it steps out).
bool spot_place(uint8_t* rdram, const recomp_context* ctx, int i) {
    PathAt at;
    float base[3];
    if (g.swapped || !alive(rdram, i) || !path_point(rdram, ctx, word(rdram, kRailNode), word_float(rdram, kRailProgress), base) ||
        !spot_find(rdram, ctx, i, at, base[1])) {
        return false;
    }
    spot_put(rdram, i, at, base[1]);
    g_spot[i].watch = kSpotWatch;
    g_spot[i].put_y = word_float(rdram, kPosY + 4 * kSlotOf[i]);
    return true;
}

void spot_trace(int i, bool placed, const char* when) {
    if (!g_trace) return;
    if (placed) {
        fprintf(stdout, "[halberd] co-op trace: player %d put at its spot (side %+.0f) %s\n", g.k[i].person + 1, g_spot[i].side, when);
    } else {
        fprintf(stdout, "[halberd] co-op trace: player %d has no spot beside the lead %s: steps out\n", g.k[i].person + 1, when);
    }
    fflush(stdout);
}

void spot_new(int i) {
    g_spot[i] = {};
    g_spot[i].pending = true;
}

// After catch_up in one of partner i's first windows (run_object).
void spot_fresh(uint8_t* rdram, const recomp_context* ctx, int i) {
    Spot& s = g_spot[i];
    if (!s.pending || lead_in_scene(rdram) || goal_room(rdram)) return;
    const bool placed = spot_place(rdram, ctx, i);
    if (g.k[i].fresh_windows == 0) {
        s.pending = false;
        spot_trace(i, placed, "as it starts");
    }
}

// The lead's scene is over (scene_frame): partner i shows again.
void spot_scene_over(int i) {
    g_spot[i].pending = true;
    g_spot[i].after_scene = true;
}

// King Dedede comes for the lead (action 0x4B, "dedede"): the lead's object is
// put where he will stop (another Kirby, a helper, hops about meanwhile), in
// 2-2 where the partners just walked in. Those there make room for him, once
// it stands: along the path to the nearest free place beside his, first the
// way they came from.
void spot_make_room(uint8_t* rdram, const recomp_context* ctx) {
    constexpr uint32_t kDededeComes = 0x4B;
    constexpr float kHisRoom = 66.0f;  // from his middle to a Kirby beside him
    static float last = 0.0f;
    static int still = 0;
    if (word(rdram, kFuncOf) != kDededeComes || !lead_boards(rdram)) {
        still = 0;
        return;
    }
    const float now = word_float(rdram, kPosX) + word_float(rdram, kPosZ);
    still = still == 0 || now != last ? 1 : still + 1;
    last = now;
    float base[3];
    const uint32_t node = word(rdram, kRailNode);
    const float progress = word_float(rdram, kRailProgress);
    if (still != 4 || !path_point(rdram, ctx, node, progress, base)) return;
    const auto from_him = [&](int i) {
        return std::hypot(word_float(rdram, kPosX + 4 * kSlotOf[i]) - base[0], word_float(rdram, kPosZ + 4 * kSlotOf[i]) - base[2]);
    };
    static constexpr float kPlaces[] = {-kHisRoom, kHisRoom, -kHisRoom - kSceneWidth, kHisRoom + kSceneWidth, kHisRoom + 2.0f * kSceneWidth};
    bool taken[std::size(kPlaces)] = {};
    for_partners([&](int i) {
        if (!playing(rdram, i) || held(i) || g.k[i].ret.active || g.k[i].fresh_windows > 0 || !(from_him(i) < kHisRoom - 6.0f)) return;
        for (size_t k = 0; k < std::size(kPlaces); k++) {
            PathAt at;
            if (taken[k] || !path_from(rdram, ctx, 0, node, progress, kPlaces[k], at)) continue;
            taken[k] = true;
            const uint32_t slot = kSlotOf[i];
            const float from[3] = {word_float(rdram, kPosX + 4 * slot), word_float(rdram, kPosZ + 4 * slot), word_float(rdram, kPosY + 4 * slot)};
            spot_put(rdram, i, at, base[1]);
            Spot& s = g_spot[i];
            s.pending = s.after_scene = false;
            s.glide[0] = from[0] - word_float(rdram, kPosX + 4 * slot);
            s.glide[1] = from[1] - word_float(rdram, kPosZ + 4 * slot);
            s.glide[2] = from[2] - word_float(rdram, kPosY + 4 * slot);
            s.glide_frames = std::isfinite(s.glide[0] + s.glide[1] + s.glide[2]) ? kGlideFrames : 0;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d makes room for King Dedede (%+.0f)\n", g.k[i].person + 1, kPlaces[k]);
                fflush(stdout);
            }
            return;
        }
    });
}

// Once a level frame (coop_frame, after scene_frame): those still to be
// put at their spots, the glide, the watch.
void spot_frame(uint8_t* rdram, const recomp_context* ctx) {
    const bool level = halberd::settings().coop && level_played(rdram) && word(rdram, kJobKind) == kKirbyJob;
    spot_make_room(rdram, ctx);
    for_partners([&](int i) {
        Spot& s = g_spot[i];
        Kirby& k = g.k[i];
        if (!level || !alive(rdram, i)) {
            s = {};
            return;
        }
        if (stones(rdram) && k.stacked) {  // (no walking out of the lead into the lava)
            k.stacked = false;
            if (k.person >= 0) g.people[k.person].step = 0.0f;
        }
        if (s.glide_frames > 0) s.glide_frames--;
        if (s.watch > 0 && !s.pending && k.fresh_windows == 0 && --s.watch > 0 && in_air(rdram, i) && !in_air(rdram, 0) &&
            word_float(rdram, kPosY + 4 * kSlotOf[i]) < s.put_y - kSpotDrop && !g.people[std::max(0, k.person)].own && !k.ret.active &&
            !held(i)) {
            // put over a gap the path crosses (6-2's second room, a platform
            // over a drop): back to the lead as a star
            s.watch = 0;
            s.side = 0.0f;
            start_flight(rdram, ctx, i, 0);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d falls from its spot: back to the lead\n", k.person + 1);
                fflush(stdout);
            }
        }
        if (dedede_carries(rdram)) s.pending = s.after_scene = false;  // (to its seat from where it is)
        // While Dedede comes for the lead (its own scene goes on, theirs is over) they take their spots already.
        if (!s.pending || k.fresh_windows > 0 || scene_hides(rdram, i) || (lead_in_scene(rdram) && !lead_boards(rdram)) || k.ret.active ||
            held(i) || goal_room(rdram)) {
            return;
        }
        s.pending = false;
        const float from[2] = {word_float(rdram, kPosX), word_float(rdram, kPosZ)}, from_y = word_float(rdram, kPosY);
        if (s.after_scene && g_scene_dy[i] != 0.0f) {  // a ladder: on it with the lead, climbing as it climbed in, drawn from its copy
            const uint32_t slot = kSlotOf[i];
            s.after_scene = false;
            if (node_ok(rdram, word(rdram, kRailNode))) {  // (catch_up, but not let go of the ladder)
                for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, 0, slot);
                for (uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
                set_bytes(rdram, i, kPositionState, kPositionStateSize, kPositionState);
                // and where its copy was: on the ladder (a climb keeps x and z), below or above
                PathAt at;
                at.node = word(rdram, kRailNode);
                at.progress = word_float(rdram, kRailProgress);
                at.pos[0] = word_float(rdram, kPosX);
                at.pos[1] = g_scene_dy[i];
                at.pos[2] = word_float(rdram, kPosZ);
                spot_put(rdram, i, at, 0.0f);
            }
            k.stacked = false;
            s.glide[0] = from[0] - word_float(rdram, kPosX + 4 * slot);
            s.glide[1] = from[1] - word_float(rdram, kPosZ + 4 * slot);
            s.glide[2] = from_y + g_scene_dy[i] - word_float(rdram, kPosY + 4 * slot);
            g_scene_dy[i] = 0.0f;
            s.glide_frames = std::isfinite(s.glide[0] + s.glide[1] + s.glide[2]) ? kGlideFrames : 0;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d stays on the ladder after the scene\n", k.person + 1);
                fflush(stdout);
            }
            return;
        }
        if (!spot_place(rdram, ctx, i)) {
            spot_trace(i, false, s.after_scene ? "after the scene" : "now");
            s.after_scene = false;
            return;
        }
        spot_trace(i, true, s.after_scene ? "after the scene" : "now");
        if (!s.after_scene) return;
        s.after_scene = false;
        // drawn from where its copy was (draw_partner) to where it is
        float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
        float away[2] = {word_float(rdram, kViewProjection + 4 * 3), word_float(rdram, kViewProjection + 4 * 11)};
        if (!unit(right[0], right[1]) || !unit(away[0], away[1])) return;
        const ScenePlace& p = kScenePlaces[i - 1];
        const uint32_t slot = kSlotOf[i];
        const bool ladder = g_scene_dy[i] != 0.0f;  // (its copy was on the ladder)
        const float side = ladder ? 0.0f : p.side, back = ladder ? 0.0f : p.back;
        s.glide[0] = from[0] + (-side * right[0] + back * away[0]) * kSceneWidth - word_float(rdram, kPosX + 4 * slot);
        s.glide[1] = from[1] + (-side * right[1] + back * away[1]) * kSceneWidth - word_float(rdram, kPosZ + 4 * slot);
        s.glide[2] = from_y + g_scene_dy[i] - word_float(rdram, kPosY + 4 * slot);
        g_scene_dy[i] = 0.0f;
        s.glide_frames = std::isfinite(s.glide[0] + s.glide[1] + s.glide[2]) ? kGlideFrames : 0;
    });
}

// Partner i's draw (coop_around_draw): where its glide has it.
void spot_glide(int i, uint8_t* rdram, uint32_t dobj) {
    const Spot& s = g_spot[i];
    if (dobj == 0 || s.glide_frames <= 0) return;
    float t = static_cast<float>(s.glide_frames) / static_cast<float>(kGlideFrames);
    t = t * t * (3.0f - 2.0f * t);
    word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + s.glide[0] * t);
    word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + s.glide[1] * t);
    word(rdram, dobj + kDObjPosZ - 4) = float_bits(word_float(rdram, dobj + kDObjPosZ - 4) + s.glide[2] * t);  // (y)
}

}  // namespace

void halberd::coop_bind_path(recomp_func_t* move, recomp_func_t* point) {
    g_path_move = move;
    g_path_point = point;
}

// func_800A2CE4: a game from the file select (no one has a power yet).
void halberd::coop_new_game(uint8_t*, recomp_context*) {
    g_carry = {};
}

// ---------------------------------------------------------------- power stars
//
// The power star (job 0x1F, kind 6; yakulib.c's reqDumpStarTrk and
// reqMixStarTrk) a Kirby lets go of: held over its head after C
// (func_80174504_ovl3) and thrown with B, or knocked out of it by a hit
// (func_80121F50), bouncing about until it is inhaled again or bursts.
//   - Held up, it sits on a joint of its holder's model, the one for the
//     model the holder has (func_800AA8E4 against gSegment4StartArray).
//     A partner's model is a copy in its colours: the star sat at its
//     feet, touched the ground and burst at once (its event table). The
//     model checks are asked of the copy's source.
//   - Only a player's newest star lives (D_800D7090, in the player
//     globals): a star that is any Kirby's newest lives.
//   - A star on the loose bursts when anything but "Kirby" (slot 0) hits it,
//     unless that is a thrown star it combines with (func_801C02D0_ovl7,
//     func_801C1BB8_ovl7, func_801A0244_ovl7): a partner touching it burst
//     it, as did a partner's thrown star. Any Kirby's touch counts as
//     Kirby's, and any Kirby's thrown star combines (with an enemy's power
//     too). A partner's star runs in its place (slot 0 is that partner
//     then): its hit tests see the hit lists' owners traded too, and
//     another Kirby inhaling it there takes it.
//   - A thrown star that reaches another Kirby gives it its power, or the
//     combination of the two by the game's own table (func_8011E1E8).
//   - A thrown or spat thing with a power (a star, or an enemy spat out)
//     that meets a star another Kirby holds up (or that Kirby) combines
//     with it: the holder holds the combined star up instead, made as C
//     makes one (coop_around_held). Two such things from two Kirbys that
//     meet in flight make the combined star there, on the loose. Powers
//     combine by the game's own table (func_8011E1E8); a thing with no
//     power combines with nothing (func_801A0244_ovl7). With a combined
//     power on either side the two swap a power (trade): one of the
//     pair, at random, makes way for the other's (or one of the other's
//     pair), and what is left over is a star on the loose. In the game no two
//     such things are about at once, so neither tests the other.

namespace {

// (kStarJob, 0x1F: items, blocks and power stars; the gulp section above)
constexpr uint32_t kItemKind = 0x800E7730;    // D_800E7730 (u8 per slot): 6, a star
constexpr uint32_t kItemId = 0x800E77A0;      // D_800E77A0 (u16 per slot): a star's power; 0x24 on, an enemy spat out
constexpr uint32_t kTheStar = 0x800D7090;     // D_800D7090: the newest star (any older one bursts)
constexpr uint32_t kHitEvent = 0x800E83E0;    // D_800E83E0: what hit an object
constexpr uint32_t kStarBursts = 1;           // (a thrown star bursts on it, func_801AC11C_ovl7)
constexpr uint32_t kUpdateOf = 0x800DF150;    // D_800DF150: an object's update
// A thrown star's update: a power's (func_801C2478_ovl7), a combined power's (func_801C2264_ovl7).
constexpr uint32_t kThrownUpdates[] = {0x801C2478, 0x801C2264};
constexpr uint32_t kAbility = 0x8012E850;     // gKirbyState.ability
constexpr uint32_t kAbilityInUse = 0x8012E860;
constexpr uint32_t kCarriedPower = 0x800D6E54;  // D_800D6E54: the power taken to the next room
constexpr uint32_t kCombineSound = 0xF4, kPowerSound = 0x104;  // (func_801C02D0_ovl7, func_8012310C)
constexpr uint32_t kLastPower = 0x23;
constexpr float kReach = 26.0f;               // a thrown star this near a Kirby (across) reaches it
constexpr uint32_t kHeldUpdate = 0x801A9930;  // func_801A9930_ovl7: a held thing's update
constexpr uint32_t kStarMixed = 0x12;         // (D_800E83E0) combined: a thrown or spat thing goes quietly
constexpr uint32_t kSpatUpdate = 0x801AAAF8;  // func_801AAAF8_ovl7: anything spat from the mouth, flying
constexpr uint32_t kThrownShotUpdate = 0x801C26BC;  // func_801C26BC_ovl7: a thrown star shot (0x24 on)
constexpr uint32_t kGoneQuietly = 0x801AC33C;  // func_801AC33C_ovl7 (a process): goes without a burst
constexpr uint32_t kRecordOf = 0x800E1B50;    // D_800E1B50, per slot: an enemy's or a star's record

recomp_func_t* g_combine = nullptr;  // func_8011E1E8(a, b): the power two powers make
recomp_func_t* g_mix_star = nullptr;  // func_801BC27C_ovl7(power, how): reqMixStarTrk, a combined power's star
uint32_t g_meets[kSlots] = {};        // a held-up star -> 1 + the thrown thing that met it (pass_powers)
struct Meet {
    uint32_t now = 0, left = 0;  // what the two make (trade)
    int by = 0;                  // the place of the thrower
} g_meet[kSlots];
// By the thing in flight a held star took in: the power left over, knocked out of its thrower next
// frame (pass_powers; made by the held star, it burst the new one).
Meet g_leftover[kSlots];

bool power_star(uint8_t* rdram, uint32_t slot) {
    if (slot == 0 || slot >= kSlots || word(rdram, kJobKind + 4 * slot) != kStarJob || byte_at(rdram, kItemKind + slot) != 6) {
        return false;
    }
    const uint32_t power = half(rdram, kItemId + 2 * slot);
    return power > 0 && power < 0x2C;
}

uint32_t running_slot(uint8_t* rdram) {
    const uint32_t cur = word(rdram, kOmCurrentObj);
    return cur != 0 ? word(rdram, cur + kGObjObjId) : kSlots;
}

// A Kirby's slot: the lead's (0) or a partner's in the game.
bool kirby_slot(uint32_t slot) {
    return slot == 0 || partner_of_slot(slot) != 0;
}

// Whether a star is the newest of a Kirby whose globals are not in place
// (the partners' copies; in a partner's window, the lead's among them).
bool others_newest(uint32_t slot) {
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active && !g.k[i].globals.empty() && get_word(i, kTheStar) == slot) return true;
    }
    return false;
}

// The owners of the player hit lists' entries traded between the lead and
// partner i, as their slots are in partner i's place.
void trade_hit_owners(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    for (const HitList* list : {&kBodies, &kShots, &kEffects}) {
        const uint32_t count = std::min<uint32_t>(word(rdram, list->count), list->capacity);
        for (uint32_t e = 0; e < count; e++) {
            uint32_t& owner = word(rdram, list->entries + kHitStride * e);
            if (owner == 0) {
                owner = slot;
            } else if (owner == slot) {
                owner = 0;
            }
        }
    }
}

// The model a slot drawn in a player's colours really has: its copy's source.
uint32_t keeby_source(uint32_t model) {
    if (is_copy(model) && (model - kKeebyModels) % kKeebyModelBytes == 0) {
        const Coop::ModelCopy& m = g.models[(model - kKeebyModels) / kKeebyModelBytes];
        if (m.src != 0) return m.src;
    }
    return model;
}

void model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t slot) {
    const uint32_t copy = slot < kSlots ? word(rdram, kModelOf + 4 * slot) : 0;
    const uint32_t src = keeby_source(copy);
    if (src != copy) word(rdram, kModelOf + 4 * slot) = src;
    original(rdram, ctx);
    if (src != copy) word(rdram, kModelOf + 4 * slot) = copy;
}

// Run in partner i's place (run_object), a star of partner i's was inhaled
// by another Kirby (`by`: the lead, or another partner): it is that Kirby's,
// and so is the catch counted on partner i (gKirbyState.numberInhaling, in
// place). In partner i's window the lead's globals are in i's copy.
void other_caught(uint8_t* rdram, int i, int by, uint32_t slot, uint16_t inhaling) {
    if (!power_star(rdram, slot)) return;
    word(rdram, kParentOf + 4 * slot) = kSlotOf[by];  // (the lead: slot 0, as it is after the window)
    const uint16_t now = half(rdram, kNumberInhaling);
    if (now == inhaling) return;
    half(rdram, kNumberInhaling) = inhaling;
    const int copy = by == 0 ? i : by;
    ks_set(rdram, copy, kNumberInhaling, 2, ks_get(rdram, copy, kNumberInhaling, 2) + static_cast<uint16_t>(now - inhaling));
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: power star %u: %s inhales the partner's\n", slot,
                by == 0 ? "the lead" : "another partner");
        fflush(stdout);
    }
}

// Whether Kirby i can take a power now: playing, not holding anything (an
// enemy or a star of its own) and not using its power.
bool takes_power(uint8_t* rdram, int i) {
    if (i != 0 && (!playing(rdram, i) || g.k[i].ret.active || held(i))) return false;
    if (going_down(i) || g.pose || g.k[i].ret.active) return false;
    return health(rdram, i) > 0.0f && ks_get(rdram, i, kKsMouth, 1) == 0 && ks_get(rdram, i, kAbilityInUse, 4) == 0;
}

// Kirby i gets a power, as swallowing one does (func_8011E190: its ability,
// func_8012310C: the sound, the HUD's power and the one taken along).
void give_power(uint8_t* rdram, const recomp_context* ctx, int i, uint32_t power, bool combined) {
    ks_set(rdram, i, kAbility, 4, power);
    ks_set(rdram, i, kCarriedPower, 4, power);
    ks_set(rdram, i, kHudPower, 4, power);
    if (g_play_sound != nullptr) {
        if (combined) call(rdram, ctx, g_play_sound, kCombineSound);
        call(rdram, ctx, g_play_sound, kPowerSound);
    }
}

// Test aid: HALBERD_COOP_TEST_P2="<frame>:<buttons>[:<frames held>[:<stick x>]],...": controller
// 2 pressed that many level frames after a level starts (buttons A B Z START L R CU CD CL CR DD DU,
// joined with '+'; stick x from -1 to 1). HALBERD_COOP_TEST_P3, _P4: controllers 3 and 4.
int g_test_frame = -1;  // level frames since the level started (-1: not in one)

void test_p2_input(int person, uint16_t& buttons, float& x) {
    static const char* const scripts[kPlayers] = {nullptr, std::getenv("HALBERD_COOP_TEST_P2"), std::getenv("HALBERD_COOP_TEST_P3"),
                                                  std::getenv("HALBERD_COOP_TEST_P4")};
    const char* const script = person > 0 && person < kPlayers ? scripts[person] : nullptr;
    if (script == nullptr || g_test_frame < 0) return;
    static const struct {
        const char* name;
        uint16_t bit;
    } kButtons[] = {{"START", 0x1000}, {"A", 0x8000}, {"B", 0x4000}, {"Z", 0x2000}, {"L", 0x20},    {"R", 0x10},
                    {"CU", 0x08},      {"CD", 0x04},  {"CL", 0x02},  {"CR", 0x01},  {"DD", 0x0400}, {"DU", 0x0800}};
    for (const char* p = script; *p != '\0';) {
        char* end = nullptr;
        const long at = std::strtol(p, &end, 10);
        p = end;
        uint16_t bits = 0;
        long hold = 6;
        float sx = 0.0f;
        if (*p == ':') p++;
        while (*p != '\0' && *p != ':' && *p != ',') {
            bool known = false;
            for (const auto& b : kButtons) {
                const size_t len = std::strlen(b.name);
                if (std::strncmp(p, b.name, len) == 0) {
                    bits |= b.bit;
                    p += len;
                    known = true;
                    break;
                }
            }
            if (!known || *p == '+') p++;
        }
        if (*p == ':') hold = std::strtol(p + 1, &end, 10), p = end;
        if (*p == ':') sx = std::strtof(p + 1, &end), p = end;
        if (g_test_frame >= at && g_test_frame < at + hold) {
            buttons |= bits;
            if (sx != 0.0f) x = sx;
            if (sx >= 0.5f) buttons |= 0x0100;  // (the stick as the d-pad, as input.cpp has it)
            if (sx <= -0.5f) buttons |= 0x0200;
        }
        while (*p != '\0' && *p != ',') p++;
        if (*p == ',') p++;
    }
}

// The spinning star a partner flies back as (see "return"): the game's
// big faceted five-pointed star, the star Kirby spits after inhaling two
// things (reqStarShotTrk, func_801BC580_ovl7: job 0x1F, kind 6, id 0x24 +
// power; bank 2 model 0x20002, drawn as 0x2B, D_801C3068_ovl7), on an
// object of its own: a job 0x1F track made by the lead
// (request_track_general) whose process is at once one that sleeps for
// good (objSleepForever: the job's own would make a star of it), with no
// parent and no update, given the model with func_800A9864(0x20002, 0x2B,
// 0x10) as func_80199084_ovl7 sets it. It is only drawn: neither an
// update nor its move (D_800DEF90) runs (D_800DD8D0 bits 8 and 4), so
// nothing touches or inhales it, and procMainMove puts its model where its
// place, turn and scale say. The model is untextured and lit: its colour
// is the lights' (0x2B's draw, func_8019E9F0_ovl7, sets the newest star's
// from D_801C27E8_ovl7: an ambient in the power's colour and a white light,
// so the facets that face the light go white). It is drawn from a copy of
// the model (segment 4 is gSegment4StartArray[slot]) whose list sets its
// player's lights first and puts the game's own back (D_800BE550 /
// D_800BE548, as func_8019E9F0_ovl7 does) at its end.
constexpr uint32_t kFlybackModel = 0x20002;
constexpr uint32_t kFlybackDraw = 0x2B, kFlybackDrawArg = 0x10;  // (func_800AF9B8's, through func_800A9864)
constexpr float kFlybackScale = 0.8f;        // as spat (held up, 1.0: D_801C7EA4_ovl7)
constexpr float kFlybackSpin = 0.3f;         // radians a frame in the picture (flyback_star_face)
constexpr uint32_t kNoProcess = 0x800B1878;  // objSleepForever: sleeps for good
constexpr uint32_t kModelSpecOf = 0x800E02D0;  // D_800E02D0, per slot: the model func_800A9864 set
constexpr uint32_t kObjFlags = 0x800DD8D0;   // D_800DD8D0, per slot
constexpr uint32_t kNoUpdate = 8, kNoMove = 4;
constexpr uint32_t kTurnY = 0x800E41D0, kTurnX = 0x800E4010, kTurnZ = 0x800E4390;  // gEntitiesAngle*Array
constexpr uint32_t kScaleOf[3] = {0x800E4550, 0x800E4710, 0x800E48D0};  // gEntitiesScale*Array
constexpr uint32_t kSpeeds[] = {0x800E64D0, 0x800E6690, 0x800E3210, 0x800E3750};  // across and up, and their changes
constexpr uint32_t kGameLight = 0x800BE550, kGameAmbient = 0x800BE548;  // the lights every draw goes back to
// The star's lights (the model is lit only): an ambient and a light in its
// player's colour (kStarColour, the HUD colour made solid), which shade
// its facets in that colour, and a white glint from the side, which turns
// the one or two facets facing it white as the star turns. Their ways are
// the camera's (across the picture, up, to the eye; flyback_star_face sets
// them in the world each frame): as 1-1's camera sees them, whichever way
// it looks.
constexpr uint8_t kStarColour[kPlayers][3] = {{0xFF, 0x50, 0xA0}, {0xFF, 0xF0, 0x00}, {0x40, 0xE0, 0x20}, {0x30, 0x70, 0xFF}};
constexpr float kStarAmbientShare = 0.7f, kStarLightShare = 0.5f;
constexpr int8_t kStarLightDir[3] = {-40, 70, 95};
constexpr uint8_t kStarGlint = 0xFF;
constexpr int8_t kStarGlintDir[3] = {115, 35, 20};
// The copies, one a player, after the Keeby models and below 0x80AF8000
// (the Keeby palette copies). The model takes the first kStarModelBytes of
// a copy (it is 0x508); the lists and lights added sit after it.
constexpr uint32_t kStarCopies = 0x80AF0400, kStarCopyBytes = 0x1000, kStarModelBytes = 0xE00;
constexpr uint32_t kStarSetLights = kStarModelBytes, kStarGameLights = kStarModelBytes + 0x30;
constexpr uint32_t kStarLight = kStarModelBytes + 0x60, kStarAmbient = kStarModelBytes + 0x70, kStarGlintLight = kStarModelBytes + 0x80;
static_assert(kStarCopies >= kKeebyModels + kKeebyModelBytes * kKeebyModelCopies);
static_assert(kStarCopies + kStarCopyBytes * kPlayers <= 0x80AF8000);

recomp_func_t* g_set_model = nullptr;  // func_800A9864(model, draw, arg): the current object's model

// Whether the slot still holds the star made.
bool flyback_star(uint8_t* rdram, uint32_t star) {
    return star != 0 && star < kSlots && word(rdram, kJobKind + 4 * star) == kStarJob &&
           word(rdram, kParentOf + 4 * star) == 0xFFFFFFFF && word(rdram, kModelSpecOf + 4 * star) == kFlybackModel;
}

// The star's model copied for player `person`: its lists' absolute
// pointers into the model moved to the copy, and its list (`list`, segment
// 4) made to light it in the player's colour. Its first command (a pipe
// sync) becomes a call to a list that syncs and sets the lights (an
// ambient in the player's colour, the game's star white light), its end a
// branch to one that puts the game's lights back. Returns the copy, or 0
// (the model is not as expected: left as it is).
uint32_t flyback_star_copy(uint8_t* rdram, uint32_t model, uint32_t list, int person) {
    if ((model >> 24) != 0x80 || (model & 0x00FFFFFF) + kStarModelBytes > 0x00800000 || (list >> 24) != 0x04) return 0;
    const uint32_t first = list & 0x00FFFFFF;
    if (first >= kStarModelBytes || word(rdram, model + first) != 0xE7000000) return 0;  // G_RDPPIPESYNC
    const uint32_t copy = kStarCopies + kStarCopyBytes * static_cast<uint32_t>(std::clamp(person, 0, kPlayers - 1));
    uint32_t end = 0;
    for (uint32_t at = model + first; at + 8 <= model + kStarModelBytes; at += 8) {
        const uint32_t op = word(rdram, at) >> 24;
        if (op == 0xDF) {  // G_ENDDL
            end = at - model;
            break;
        }
        if (op == 0xDE) return 0;  // (one list only)
    }
    if (end == 0) return 0;
    for (uint32_t k = 0; k < kStarModelBytes; k += 4) word(rdram, copy + k) = word(rdram, model + k);
    for (uint32_t at = copy + first; at < copy + end; at += 8) {
        uint32_t& w1 = word(rdram, at + 4);
        if (w1 >= model && w1 < model + kStarModelBytes) w1 = copy + (w1 - model);
    }
    auto put = [&](uint32_t at, uint32_t w0, uint32_t w1) {
        word(rdram, copy + at) = w0;
        word(rdram, copy + at + 4) = w1;
    };
    constexpr uint32_t kNumLights = 0xDB020000;  // gSPNumLights (F3DEX2: NUML(n) = n * 24)
    constexpr uint32_t kLight1 = 0xDC08060A, kLight2 = 0xDC08090A, kLight3 = 0xDC080C0A;  // gSPLight(l, 1 / 2 / 3)
    put(kStarSetLights, 0xE7000000, 0);
    put(kStarSetLights + 8, kNumLights, 2 * 24);
    put(kStarSetLights + 16, kLight1, copy + kStarLight);
    put(kStarSetLights + 24, kLight2, copy + kStarGlintLight);
    put(kStarSetLights + 32, kLight3, copy + kStarAmbient);
    put(kStarSetLights + 40, 0xDF000000, 0);
    put(kStarGameLights, kNumLights, 1 * 24);  // (the game's own: one light and the ambient)
    put(kStarGameLights + 8, kLight1, kGameLight);
    put(kStarGameLights + 16, kLight2, kGameAmbient);
    put(kStarGameLights + 24, 0xDF000000, 0);
    put(first, 0xDE000000, copy + kStarSetLights);  // G_DL, called
    put(end, 0xDE010000, copy + kStarGameLights);   // G_DL, branched to
    const uint8_t* c = kStarColour[std::clamp(person, 0, kPlayers - 1)];
    auto colour = [&](float share) {
        uint32_t w = 0;
        for (int k = 0; k < 3; k++) w |= static_cast<uint32_t>(std::clamp(std::lround(c[k] * share), 0L, 255L)) << (24 - 8 * k);
        return w;
    };
    auto dir = [](const int8_t* d) {
        return (static_cast<uint32_t>(static_cast<uint8_t>(d[0])) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(d[1])) << 16) |
               (static_cast<uint32_t>(static_cast<uint8_t>(d[2])) << 8);
    };
    put(kStarAmbient, colour(kStarAmbientShare), colour(kStarAmbientShare));  // colour, copy
    put(kStarAmbient + 8, 0, 0);
    put(kStarLight, colour(kStarLightShare), colour(kStarLightShare));
    put(kStarLight + 8, dir(kStarLightDir), 0);
    const uint32_t glint = kStarGlint * 0x01010100u;
    put(kStarGlintLight, glint, glint);
    put(kStarGlintLight + 8, dir(kStarGlintDir), 0);
    return copy;
}

uint32_t flyback_star_make(uint8_t* rdram, const recomp_context* ctx, int person) {
    if (g_request_track_general == nullptr || g_assign_process == nullptr || g_set_model == nullptr || word(rdram, kGObjOf) == 0) {
        return 0;
    }
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);
    const int32_t star = call(rdram, ctx, g_request_track_general, kStarJob, 0x1E, 0x3C);
    word(rdram, kOmCurrentObj) = saved;
    if (star <= 0 || static_cast<uint32_t>(star) >= kSlots || word(rdram, kJobKind + 4 * star) != kStarJob) return 0;
    call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * star), kNoProcess);
    word(rdram, kParentOf + 4 * star) = 0xFFFFFFFF;
    word(rdram, kUpdateOf + 4 * star) = 0;
    word(rdram, kObjFlags + 4 * star) |= kNoUpdate | kNoMove;
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * star);
    call(rdram, ctx, g_set_model, kFlybackModel, kFlybackDraw, kFlybackDrawArg);
    word(rdram, kOmCurrentObj) = saved;
    for (const uint32_t a : kScaleOf) word(rdram, a + 4 * star) = float_bits(kFlybackScale);
    // Its lists: the root's and its children's (the model's parts).
    const uint32_t gobj = word(rdram, kGObjOf + 4 * star), root = gobj != 0 ? word(rdram, gobj + kGObjDObj) : 0;
    uint32_t list = 0;
    for (uint32_t d = root, k = 0; d != 0 && list == 0 && k < 8; d = word(rdram, d + kDObjFirstChild), k++) {
        list = word(rdram, d + kDObjDisplayList);
    }
    const uint32_t copy = list != 0 ? flyback_star_copy(rdram, word(rdram, kModelOf + 4 * star), list, person) : 0;
    if (copy != 0) word(rdram, kModelOf + 4 * star) = copy;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: fly-back star %d (model %X%s), frame %d\n", star, kFlybackModel,
                copy != 0 ? ", lit in colour" : "", g.frames);
        fflush(stdout);
    }
    return static_cast<uint32_t>(star);
}

// The star faces the camera and spins in the picture, like a thrown
// shuriken. The model lies in its own y-z plane, a point up its y (its
// facets bulge to +-x), and both its parts are turned by kind 28
// (MTX_TYPE_ROTATE_RPY_TRANSLATE_SCALE, render.c): HS64_MtxRotate-
// TransformSRT_RPY puts its x, y and z at rows (cp ch, cp sh, -sp),
// (sr sp ch - cr sh, sr sp sh + cr ch, sr cp) and their cross, r p h being
// the turns x y z (row vectors: world = Rz(h) Ry(p) Rx(r) model). So its x
// is put along the way to the eye (D_800D799C's Camera, the one
// func_800F6830 builds the level's view from), its y along the world's up
// across that way turned by the spin, and the three turns read back off
// those (r from y once p and h are undone: right as the eye looks along
// the world's z too, where h and r are one).
void flyback_star_face(uint8_t* rdram, uint32_t star, const float at[3], float spin) {
    float d[3] = {0.0f, 0.0f, 1.0f};
    const uint32_t camera = word(rdram, kSceneCamera);
    const uint32_t cam = in_kseg0(camera) ? word(rdram, camera + kGObjDObj) : 0;
    if (in_kseg0(cam)) {
        float e[3], n2 = 0.0f;
        for (int k = 0; k < 3; k++) e[k] = word_float(rdram, cam + kCameraEye + 4 * k) - at[k], n2 += e[k] * e[k];
        if (std::isfinite(n2) && n2 > 1.0f) {
            for (int k = 0; k < 3; k++) d[k] = e[k] / std::sqrt(n2);
        }
    }
    float u[3] = {-d[1] * d[0], 1.0f - d[1] * d[1], -d[1] * d[2]};  // the world's up across d
    float u2 = u[0] * u[0] + u[1] * u[1] + u[2] * u[2];
    if (u2 < 1e-4f) {  // (straight down or up: the world's z)
        u[0] = -d[2] * d[0], u[1] = -d[2] * d[1], u[2] = 1.0f - d[2] * d[2];
        u2 = u[0] * u[0] + u[1] * u[1] + u[2] * u[2];
    }
    for (float& c : u) c /= std::sqrt(u2);
    const float w[3] = {d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};  // d x u
    const float cs = std::cos(spin), sn = std::sin(spin);
    const float y[3] = {u[0] * cs + w[0] * sn, u[1] * cs + w[1] * sn, u[2] * cs + w[2] * sn};
    const float p = std::atan2(-d[2], std::sqrt(d[0] * d[0] + d[1] * d[1]));
    const float h = d[0] * d[0] + d[1] * d[1] > 1e-8f ? std::atan2(d[1], d[0]) : 0.0f;
    const float cp = std::cos(p), sp = std::sin(p), ch = std::cos(h), sh = std::sin(h);
    const float q[3] = {ch * y[0] + sh * y[1], -sh * y[0] + ch * y[1], y[2]};  // Rz(h)^T y
    const float r = std::atan2(sp * q[0] + cp * q[2], q[1]);                   // (Ry(p)^T q).z, .y
    word(rdram, kTurnX + 4 * star) = float_bits(r);
    word(rdram, kTurnY + 4 * star) = float_bits(p);
    word(rdram, kTurnZ + 4 * star) = float_bits(h);
    // Its lights, the camera's way (the view is on the projection, so a
    // light's way is the world's).
    const uint32_t copy = word(rdram, kModelOf + 4 * star);
    if (copy < kStarCopies || copy >= kStarCopies + kStarCopyBytes * kPlayers || (copy - kStarCopies) % kStarCopyBytes != 0) return;
    const float across[3] = {u[1] * d[2] - u[2] * d[1], u[2] * d[0] - u[0] * d[2], u[0] * d[1] - u[1] * d[0]};  // u x d
    auto light = [&](uint32_t at_light, const int8_t* v) {
        uint32_t bits = 0;
        for (int k = 0; k < 3; k++) {
            const float c = across[k] * v[0] + u[k] * v[1] + d[k] * v[2];
            bits |= static_cast<uint32_t>(static_cast<uint8_t>(static_cast<int8_t>(std::clamp(std::lround(c), -127L, 127L)))) << (24 - 8 * k);
        }
        word(rdram, copy + at_light + 8) = bits;
    };
    light(kStarLight, kStarLightDir);
    light(kStarGlintLight, kStarGlintDir);
}

// Once a frame of the way back: the star at the sparkles, turned a little
// further.
void flyback_star_place(uint8_t* rdram, uint32_t star, const float pos[3], int frame) {
    if (!flyback_star(rdram, star)) return;
    word(rdram, kObjFlags + 4 * star) |= kNoUpdate | kNoMove;
    const float at[3] = {pos[0], pos[1] + kStarHeight, pos[2]};
    word(rdram, kPosX + 4 * star) = float_bits(at[0]);
    word(rdram, kPosY + 4 * star) = float_bits(at[1]);
    word(rdram, kPosZ + 4 * star) = float_bits(at[2]);
    for (const uint32_t a : kSpeeds) word(rdram, a + 4 * star) = 0;
    flyback_star_face(rdram, star, at, -std::fmod(kFlybackSpin * static_cast<float>(frame), 6.2831855f));  // (clockwise)
}

// The star goes at once when its partner lands (or leaves the game); a new
// room takes it with the rest (forgotten then, not removed).
void flyback_star_remove(uint8_t* rdram, const recomp_context* ctx, uint32_t star) {
    if (g_despawn == nullptr || !flyback_star(rdram, star)) return;
    call(rdram, ctx, g_despawn, star);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: fly-back star %u gone, frame %d\n", star, g.frames);
        fflush(stdout);
    }
}

// Once a level frame (coop_frame): the test aids below, and the stars in the trace.
//   HALBERD_COOP_TEST_POWER=<lead>,<partner>[,<partner 2>,<partner 3>]: the players' powers a
//   few frames after a join (partners by place).
//   HALBERD_COOP_TEST_DROP=<frame>[,<lead's frame>]: the first partner (the lead) loses its power
//   that many frames after a join, as a second hit while its power flashes does (func_80120BCC).
void star_test_aids(uint8_t* rdram, const recomp_context* ctx, bool in_level) {
    g_test_frame = in_level ? g_test_frame + 1 : -1;
    if (!any_active() || !in_level) return;
    if (const char* t = std::getenv("HALBERD_COOP_TEST_POWER"); t != nullptr && g.frames == 5) {
        static bool given = false;
        if (!given) {
            given = true;
            const char* p = t;
            for (int i = 0; i < kPlayers && *p != '\0'; i++) {
                char* end = nullptr;
                const uint32_t power = static_cast<uint32_t>(std::strtoul(p, &end, 0));
                for (uint32_t a : {kAbility, kCarriedPower, kHudPower}) ks_set(rdram, i, a, 4, power);
                p = *end == ',' ? end + 1 : end;
            }
        }
    }
    // Test aid: HALBERD_COOP_TEST_AT=<frame>:<piece>:<along, 0-1>:<height above it>: the lead
    // is put on that piece of the room's path then.
    if (const char* t = std::getenv("HALBERD_COOP_TEST_AT"); t != nullptr && g.frames == std::atoi(t)) {
        int at_frame = 0, piece = 0;
        float along = 0.0f, up = 0.0f, pos[3];
        if (std::sscanf(t, "%d:%d:%f:%f", &at_frame, &piece, &along, &up) == 4 &&
            path_point(rdram, ctx, static_cast<uint32_t>(piece), along, pos)) {
            const float d[3] = {pos[0] - word_float(rdram, kPosX), pos[1] + up - word_float(rdram, kPosY), pos[2] - word_float(rdram, kPosZ)};
            word(rdram, kRailArrays[0]) = word(rdram, kRailArrays[1]) = static_cast<uint32_t>(piece);
            word(rdram, kRailArrays[2]) = word(rdram, kRailArrays[3]) = float_bits(along);
            for (int k = 0; k < 3; k++) {
                word(rdram, kPosOf[k]) = word(rdram, kPosOf[k] + (kCurPosX - kPosX)) = float_bits(word_float(rdram, kPosOf[k]) + d[k]);
            }
            auto shift = [&](uint32_t o, float by) { word(rdram, kPositionState + o) = float_bits(word_float(rdram, kPositionState + o) + by); };
            for (uint32_t o : {0x04u, 0x28u}) shift(o, d[0]), shift(o + 4, d[1]), shift(o + 8, d[2]);
            for (uint32_t o : {0x34u, 0x3Cu}) shift(o, d[0]), shift(o + 4, d[2]);
            shift(0x44, d[1]), shift(0x48, d[1]);
        }
    }
    // Test aid: HALBERD_COOP_TEST_SPOT=<frame>:<units>: player 2 is put that far
    // to the left of the lead in the picture then (negative: to the right).
    if (const char* t = std::getenv("HALBERD_COOP_TEST_SPOT"); t != nullptr && g.frames == std::atoi(t) && std::strchr(t, ':') != nullptr) {
        PathAt at;
        float base[3];
        if (playing(rdram, 1) && spot_at(rdram, ctx, 1, std::strtof(std::strchr(t, ':') + 1, nullptr), at) &&
            path_point(rdram, ctx, word(rdram, kRailNode), word_float(rdram, kRailProgress), base)) {
            spot_put(rdram, 1, at, base[1]);
        }
    }
    // HALBERD_COOP_TEST_LEAD=<frame>[:<health>:<the old lead's>]: the first partner playing leads
    // from then on (swap_roles, as its door does), once, with those healths.
    if (const char* t = std::getenv("HALBERD_COOP_TEST_LEAD"); t != nullptr && g.frames == std::atoi(t)) {
        static bool led = false;
        if (const int i = first_playing(rdram, true); !led && i != 0) {
            led = true;
            swap_roles(rdram, i);
            const char* h = std::strchr(t, ':');  // [:<its health>:<the old lead's>]
            if (h != nullptr && g_change_hp != nullptr) {
                char* end = nullptr;
                call_f(rdram, ctx, g_change_hp, std::strtof(h + 1, &end) - health(rdram, 0));
                if (*end == ':') set_partner_health(i, std::strtof(end + 1, nullptr));
                g.k[0].hp_seen = health(rdram, 0);  // (not as if it ate)
                g.k[i].hp_seen = health(rdram, i);
            }
        }
    }
    if (const char* t = std::getenv("HALBERD_COOP_TEST_DROP"); t != nullptr) {
        char* end = nullptr;
        const long partner_at = std::strtol(t, &end, 10);
        const long lead_at = *end == ',' ? std::strtol(end + 1, nullptr, 10) : -1;
        constexpr uint32_t kDamage = 0x8012E89C;   // isTakingDamage, droppedAbility, abilityDropTimer
        constexpr uint32_t kHpAfter = 0x8012E8A0;  // hpAfterDamage
        for (const int i : {1, 0}) {
            const uint32_t power = ks_get(rdram, i, kAbility, 4);
            if ((i == 0 ? lead_at : partner_at) != g.frames || power == 0 || (i != 0 && !alive(rdram, i))) continue;
            const float hp = health(rdram, i);
            ks_set(rdram, i, kDamage, 4, 0x01000000u | (power & 0xFF) << 16);
            ks_set(rdram, i, kHpAfter, 4, (static_cast<uint32_t>(hp) << 16) | (ks_get(rdram, i, kHpAfter, 4) & 0xFFFF));
            ks_set(rdram, i, kAbility, 4, 0);
        }
    }
    if (g_trace) {  // stars coming and going
        static uint32_t seen[kSlots] = {};
        for (uint32_t s = 1; s < kSlots; s++) {
            const uint32_t now = power_star(rdram, s) ? 0x80000000u | (word(rdram, kParentOf + 4 * s) & 0xFF) << 16 | half(rdram, kItemId + 2 * s) : 0;
            if (now == seen[s]) continue;
            seen[s] = now;
            if (now != 0) {
                fprintf(stdout, "[halberd] co-op trace: power star %u: power %u, parent %d, frame %d\n", s, now & 0xFFFF,
                        static_cast<int32_t>(word(rdram, kParentOf + 4 * s)), g.frames);
            } else {
                fprintf(stdout, "[halberd] co-op trace: power star %u: gone, frame %d\n", s, g.frames);
            }
            fflush(stdout);
        }
    }
}

// The entry of an object's shot in the player hit lists, or 0.
uint32_t shot_of(uint8_t* rdram, uint32_t slot) {
    const uint32_t count = std::min<uint32_t>(word(rdram, kShots.count), kShots.capacity);
    for (uint32_t e = 0; e < count; e++) {
        if (word(rdram, kShots.entries + kHitStride * e) == slot) return kShots.entries + kHitStride * e;
    }
    return 0;
}

// The power a thing carries, as func_801A0244_ovl7 reads it: its record's
// unk88->unkC->unk0->unk1C->unk4 (a star's power, an enemy's copy power;
// a star shot's is the power in it, 0 for none).
uint32_t carried_power(uint8_t* rdram, uint32_t slot) {
    // (a star's own: a combined one's record is shared, func_801BC44C_ovl7, and says the newest's)
    if (power_star(rdram, slot) && half(rdram, kItemId + 2 * slot) <= kLastPower) return half(rdram, kItemId + 2 * slot);
    uint32_t p = slot < kSlots ? word(rdram, kRecordOf + 4 * slot) : 0;
    for (const uint32_t at : {0x88u, 0xCu, 0x0u, 0x1Cu}) {
        if ((p >> 24) != 0x80) return 0;
        p = word(rdram, p + at);
    }
    if ((p >> 24) != 0x80) return 0;
    const uint32_t power = word(rdram, p + 4);
    return power <= kLastPower ? power : 0;
}

// Combined powers by the two they are made of: func_8011E1E8 on each pair,
// asked once.
uint8_t g_parts[kLastPower + 1][2] = {};
bool g_parts_known = false;

// What a thing in flight with power `theirs` and what it meets with
// `mine` (a star held up, a Kirby's power, another thing in flight) make:
// `now` in mine's place and `left` (0: nothing) in theirs'. Two powers
// combine (func_8011E1E8). A combined one gives one of its two, at random,
// for the other's power (or one of the other's two, at random): a combined
// star and a plain one swap a power, the combined one taking the plain one
// in (its other power left over), and two combined ones swap one each.
// False when nothing would change.
bool trade(uint8_t* rdram, const recomp_context* ctx, uint32_t mine, uint32_t theirs, uint32_t& now, uint32_t& left) {
    now = mine;
    left = theirs;
    if (theirs == 0 || mine > kLastPower || theirs > kLastPower || g_combine == nullptr) return false;
    if (mine == 0) {
        now = theirs;
        left = 0;
        return true;
    }
    if (!g_parts_known) {
        g_parts_known = true;
        for (uint32_t a = 1; a < kFirstCombined; a++) {
            for (uint32_t b = a; b < kFirstCombined; b++) {
                const uint32_t c = static_cast<uint32_t>(call(rdram, ctx, g_combine, a, b));
                if (c >= kFirstCombined && c <= kLastPower) g_parts[c][0] = static_cast<uint8_t>(a), g_parts[c][1] = static_cast<uint8_t>(b);
            }
        }
    }
    auto combine = [&](uint32_t a, uint32_t b) {
        return a == 0 ? b : b == 0 ? a : static_cast<uint32_t>(call(rdram, ctx, g_combine, a, b));
    };
    // each side: what it keeps and what it gives; a plain power in place
    // keeps itself, a thing in flight with one gives it
    struct Way {
        uint32_t keep, give;
    };
    auto ways = [&](uint32_t p, bool in_place, Way (&w)[2]) {
        if (p < kFirstCombined) {
            w[0] = in_place ? Way{p, 0} : Way{0, p};
            return 1;
        }
        const uint32_t a = g_parts[p][0], b = g_parts[p][1];
        if (a == 0) return 0;
        w[0] = {a, b};
        w[1] = {b, a};
        return a == b ? 1 : 2;
    };
    Way m[2], t[2];
    const int nm = ways(mine, true, m), nt = ways(theirs, false, t);
    uint32_t options[4][2];
    int n = 0;
    for (int i = 0; i < nm; i++) {
        for (int j = 0; j < nt; j++) {
            const uint32_t a = combine(m[i].keep, t[j].give), b = combine(t[j].keep, m[i].give);
            if (a == 0 || a > kLastPower || b > kLastPower || (a == mine && b == theirs)) continue;
            options[n][0] = a;
            options[n][1] = b;
            n++;
        }
    }
    if (n == 0) return false;
    const int k = static_cast<int>(target_random() % static_cast<uint32_t>(n));
    now = options[k][0];
    left = options[k][1];
    return true;
}

// A star with `power` on the loose where `at` is (a combined one as
// func_801A0244_ovl7 makes one, reqMixStarTrk(power, 1); a power's as a
// hit knocks one out of Kirby, reqDumpStarTrk), the newest of the Kirby in
// place `owner` (only a Kirby's newest star lives). Its slot, or 0.
uint32_t loose_star(uint8_t* rdram, const recomp_context* ctx, uint32_t at, int owner, uint32_t power) {
    if (power == 0 || power > kLastPower || g_dump_star == nullptr || g_mix_star == nullptr || at >= kSlots) return 0;
    const uint32_t saved = word(rdram, kOmCurrentObj), catch_arg = word(rdram, kCatchArg + 4 * at);
    const uint32_t newest = word(rdram, kTheStar);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * at);
    const int32_t made = power < kFirstCombined ? call(rdram, ctx, g_dump_star, power) : call(rdram, ctx, g_mix_star, power, 1);
    word(rdram, kOmCurrentObj) = saved;
    word(rdram, kCatchArg + 4 * at) = catch_arg;
    word(rdram, kTheStar) = newest;
    if (made <= 0 || static_cast<uint32_t>(made) >= kSlots) return 0;
    const int in = g.swapped ? g.in : 0;  // whose globals are in place
    if (owner == in) {
        word(rdram, kTheStar) = static_cast<uint32_t>(made);
    } else {
        set_word(owner == 0 ? in : owner, kTheStar, static_cast<uint32_t>(made));
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: star %d (power %u) left over where %u was, place %d's, frame %d\n", made, power, at, owner,
                g.frames);
        fflush(stdout);
    }
    return static_cast<uint32_t>(made);
}

// A Kirby's thing in flight, which puts out a shot: a star thrown from over
// its head (a power's, a combined one's, a star shot's) or anything spat
// from its mouth (an enemy, a star).
bool in_flight(uint8_t* rdram, uint32_t slot) {
    if (slot == 0 || slot >= kSlots || word(rdram, kJobKind + 4 * slot) == 0xFFFFFFFF || word(rdram, kHitEvent + 4 * slot) != 0) {
        return false;
    }
    const uint32_t u = word(rdram, kUpdateOf + 4 * slot);
    return (u == kThrownUpdates[0] || u == kThrownUpdates[1] || u == kThrownShotUpdate || u == kSpatUpdate) &&
           kirby_slot(word(rdram, kParentOf + 4 * slot));
}

// Whether two shots' shapes touch, by the game's own test (func_8010FC30,
// as friendly_fire does: `b` as an enemy's entry in kFfAttack, done by now).
bool shots_touch(uint8_t* rdram, const recomp_context* ctx, uint32_t a, uint32_t b, uint32_t b_slot) {
    const uint32_t at[10] = {b_slot, 0, 0, 0, 0, 0, 0, word(rdram, b + 0x18), word(rdram, b + 0x1C), word(rdram, b + 0x20)};
    for (uint32_t k = 0; k < 10; k++) word(rdram, kFfAttack + 4 * k) = at[k];
    for (uint32_t k = 0; k < 9; k++) word(rdram, kFfContact + 4 * k) = 0;
    return call(rdram, ctx, g_overlap, a, kFfAttack, kFfContact) != 0;
}

// A thing in flight with a power touching a star another Kirby holds up,
// or that Kirby (a star thrown at it from the ground passes under the one
// it holds up), where the two make a power the held star has not. Held up
// (gKirbyState.unkD 2), a star runs func_801A9930_ovl7 sitting on its
// holder's joint and puts out a shot (func_801117BC) with its shapes
// there; the thing in flight puts out its own. Tested on last frame's
// lists. Returns the held star or 0.
uint32_t held_star_met(uint8_t* rdram, const recomp_context* ctx, uint32_t star, uint32_t thrower, Meet& meet) {
    const uint32_t theirs = carried_power(rdram, star);
    const uint32_t shot = theirs != 0 && g_overlap != nullptr && g_mix_star != nullptr ? shot_of(rdram, star) : 0;
    if (shot == 0) return 0;
    for (uint32_t held = 1; held < kSlots; held++) {
        if (held == star || !power_star(rdram, held) || word(rdram, kUpdateOf + 4 * held) != kHeldUpdate) continue;
        const uint32_t holder = word(rdram, kParentOf + 4 * held);
        if (holder == thrower || !kirby_slot(holder) || word(rdram, kHitEvent + 4 * held) != 0) continue;
        const uint32_t mine = carried_power(rdram, held);
        uint32_t now = 0, left = 0;
        if (mine == 0 || !trade(rdram, ctx, mine, theirs, now, left)) continue;
        const uint32_t up = shot_of(rdram, held);
        if (up == 0) continue;
        uint32_t targets[1 + kBodies.capacity] = {up};  // the held star's shot, the holder's body
        uint32_t n = 1;
        const uint32_t bodies = std::min<uint32_t>(word(rdram, kBodies.count), kBodies.capacity);
        for (uint32_t i = 0; i < bodies; i++) {
            if (word(rdram, kBodies.entries + kHitStride * i) == holder) targets[n++] = kBodies.entries + kHitStride * i;
        }
        for (uint32_t t = 0; t < n; t++) {
            if (!shots_touch(rdram, ctx, targets[t], shot, star)) continue;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: %u in flight (power %u) touches held star %u%s, frame %d\n", star, theirs, held,
                        t == 0 ? "" : " (its holder)", g.frames);
                fflush(stdout);
            }
            meet = {now, left, place_of_slot(thrower)};
            return held;
        }
    }
    return 0;
}

// Two things in flight from two Kirbys, each with a power, that touch: the
// combined star is made where the first was, on the loose, as
// func_801A0244_ovl7 makes one for a thrown star and what it hits
// (reqMixStarTrk(power, 1), there), the newest star of the first's
// Kirby; both go. Returns whether they did.
bool mixed_in_flight(uint8_t* rdram, const recomp_context* ctx, uint32_t a, uint32_t thrower) {
    const uint32_t pa = carried_power(rdram, a);
    const uint32_t shot = pa != 0 && g_overlap != nullptr && g_mix_star != nullptr ? shot_of(rdram, a) : 0;
    if (shot == 0) return false;
    for (uint32_t b = 1; b < kSlots; b++) {
        if (b == a || !in_flight(rdram, b) || word(rdram, kParentOf + 4 * b) == thrower) continue;
        const uint32_t pb = carried_power(rdram, b);
        const uint32_t other = pb != 0 ? shot_of(rdram, b) : 0;
        if (other == 0 || !shots_touch(rdram, ctx, shot, other, b)) continue;
        uint32_t now = 0, left = 0;
        if (!trade(rdram, ctx, pa, pb, now, left)) continue;
        const uint32_t saved = word(rdram, kOmCurrentObj), catch_arg = word(rdram, kCatchArg + 4 * a);
        const uint32_t newest = word(rdram, kTheStar);
        word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * a);
        const int32_t made = call(rdram, ctx, g_mix_star, now, 1);
        word(rdram, kOmCurrentObj) = saved;
        word(rdram, kCatchArg + 4 * a) = catch_arg;
        if (made <= 0 || static_cast<uint32_t>(made) >= kSlots) return false;
        if (const int i = partner_of_slot(thrower); i != 0) {
            set_word(i, kTheStar, static_cast<uint32_t>(made));
            word(rdram, kTheStar) = newest;
        }
        loose_star(rdram, ctx, b, place_of_slot(word(rdram, kParentOf + 4 * b)), left);  // (with a combined one: the power left over)
        word(rdram, kHitEvent + 4 * a) = kStarMixed;
        word(rdram, kHitEvent + 4 * b) = kStarMixed;
        if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kCombineSound);
        if (g_trace) {
            fprintf(stdout,
                    "[halberd] co-op trace: %u (power %u, slot %u's) and %u (power %u, slot %u's) meet in flight at %.1f %.1f %.1f: "
                    "made star %d (power %u), frame %d\n",
                    a, pa, thrower, b, pb, word(rdram, kParentOf + 4 * b), word_float(rdram, kPosX + 4 * a),
                    word_float(rdram, kPosY + 4 * a), word_float(rdram, kPosZ + 4 * a), made, now, g.frames);
            fflush(stdout);
        }
        return true;
    }
    return false;
}

// Once a level frame with a partner in the game: a thrown star near another
// Kirby gives it its power (or the two combined) and bursts there. A power
// that would make no change flies on. A thing in flight that meets a star
// another Kirby holds up combines with it in the held star's update
// (coop_around_held); two that meet in flight combine there.
void pass_powers(uint8_t* rdram, const recomp_context* ctx) {
    if (g_combine == nullptr) return;
    std::fill(std::begin(g_meets), std::end(g_meets), 0u);
    for (uint32_t s = 1; s < kSlots; s++) {
        if (g_leftover[s].left != 0 && (g_leftover[s].by == 0 || alive(rdram, g_leftover[s].by))) {
            loose_star(rdram, ctx, kSlotOf[g_leftover[s].by], g_leftover[s].by, g_leftover[s].left);
        }
        g_leftover[s] = {};
    }
    for (uint32_t star = 1; star < kSlots; star++) {
        if (!in_flight(rdram, star)) continue;
        const uint32_t thrower = word(rdram, kParentOf + 4 * star);
        if (const uint32_t held = held_star_met(rdram, ctx, star, thrower, g_meet[star]); held != 0) {
            g_meet[held] = g_meet[star];
            g_meets[held] = star + 1;
            continue;
        }
        if (mixed_in_flight(rdram, ctx, star, thrower)) continue;
        const uint32_t update = word(rdram, kUpdateOf + 4 * star);
        if (!power_star(rdram, star) || (update != kThrownUpdates[0] && update != kThrownUpdates[1])) continue;
        const uint32_t power = half(rdram, kItemId + 2 * star);
        if (power > kLastPower) continue;
        for (int i = 0; i < kPlayers; i++) {
            const uint32_t kirby = kSlotOf[i];
            if (kirby == thrower || !takes_power(rdram, i)) continue;
            const float dx = word_float(rdram, kPosX + 4 * star) - word_float(rdram, kPosX + 4 * kirby);
            const float dz = word_float(rdram, kPosZ + 4 * star) - word_float(rdram, kPosZ + 4 * kirby);
            const float dy = word_float(rdram, kPosY + 4 * star) - word_float(rdram, kPosY + 4 * kirby);
            if (!(dx * dx + dz * dz <= kReach * kReach && dy > -kReach && dy < 2.0f * kReach)) continue;
            const uint32_t own = ks_get(rdram, i, kAbility, 4);
            uint32_t now = 0, left = 0;
            if (!trade(rdram, ctx, own, power, now, left)) continue;
            word(rdram, kHitEvent + 4 * star) = left != 0 ? kStarMixed : kStarBursts;
            give_power(rdram, ctx, i, now, own != 0);
            loose_star(rdram, ctx, star, place_of_slot(thrower), left);  // (with a combined one: the power left over)
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: power star %u (power %u) reaches slot %u: power %u -> %u, frame %d\n", star,
                        power, kirby, own, now, g.frames);
                fflush(stdout);
            }
            break;
        }
    }
}

// An object's hit tests against the players' lists, for a power star: in
// a partner's place against the lists as that partner sees them; and any
// Kirby's hit but a catch is Kirby's (slot 0), which knocks the star about.
// (coop_around_contact)
bool star_hit_test(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!halberd::settings().coop || !any_active() || !power_star(rdram, running_slot(rdram))) return false;
    const uint32_t info = static_cast<uint32_t>(ctx->r4);
    const int i = g.swapped ? g.in : 0;
    if (i != 0) trade_hit_owners(rdram, i);
    original(rdram, ctx);
    if (i != 0) trade_hit_owners(rdram, i);
    constexpr uint32_t kCaught = 3;  // info->unk2: inhaled
    if (ctx->r2 != 0 && byte_at(rdram, info + 2) != kCaught && kirby_slot(word(rdram, info + 0xC))) word(rdram, info + 0xC) = 0;
    return true;
}

}  // namespace

void halberd::coop_bind_stars(recomp_func_t* combine) {
    g_combine = combine;
}

// func_800AA888(model) / func_800AA8E4(slot, model): whether a slot's model
// (gSegment4StartArray) is that one, asked of a colour copy's source.
void halberd::coop_around_model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    model_is(rdram, ctx, original, running_slot(rdram));
}
void halberd::coop_around_slot_model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    model_is(rdram, ctx, original, static_cast<uint32_t>(ctx->r4));
}

// func_801C0588_ovl7 / func_801C05E0_ovl7: whether a star is no longer the
// newest (the first also bursts it): not while it is another Kirby's newest.
void halberd::coop_around_star_old(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = running_slot(rdram);
    if (settings().coop && slot < kSlots && word(rdram, kTheStar) != slot && others_newest(slot)) {
        ctx->r2 = 0;
        return;
    }
    original(rdram, ctx);
}

// func_801C06C8_ovl7: a star going away is no one's newest.
void halberd::coop_around_star_gone(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const uint32_t slot = running_slot(rdram);
    if (slot >= kSlots) return;
    for_partners([&](int i) {
        if (g.k[i].active && !g.k[i].globals.empty() && get_word(i, kTheStar) == slot) set_word(i, kTheStar, 0xFFFFFFFF);
    });
}

// func_801A0244_ovl7(slot): what a star or an enemy makes with the star
// `slot` that hit it, if that is a star Kirby threw (its parent is slot 0):
// any Kirby's.
void halberd::coop_around_star_combine(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t other = static_cast<uint32_t>(ctx->r4);
    const uint32_t parent = other < kSlots ? word(rdram, kParentOf + 4 * other) : 0;
    const bool partner_threw = settings().coop && other < kSlots && parent != 0 && partner_of_slot(parent) != 0;
    if (partner_threw) word(rdram, kParentOf + 4 * other) = 0;
    original(rdram, ctx);
    if (partner_threw && word(rdram, kParentOf + 4 * other) == 0) word(rdram, kParentOf + 4 * other) = parent;
}

void halberd::coop_bind_flyback_star(recomp_func_t* set_model) {
    g_set_model = set_model;
}

void halberd::coop_bind_star_mix(recomp_func_t* mix) {
    g_mix_star = mix;
}

// func_801A9930_ovl7: a held thing's update, in its holder's place. A star
// held up that a thing in flight met (pass_powers) is swapped for the star
// of the two combined, held up as C makes one (func_80174504_ovl3: the
// power's star, func_801BBFE4_ovl7, or a combined one's, func_801BC27C_ovl7
// how 0, made by Kirby; its catch argument 1; its process the mouth's,
// func_801A9618_ovl7, which holds it up while gKirbyState.unkD is 2). The
// old one goes quietly without its holder letting go (func_801AC33C_ovl7
// as a process; 0x12 in its hit word would make the holder let go), and so
// does the thing that met it (0x12). The combine sound plays
// (func_801C02D0_ovl7's).
void halberd::coop_around_held(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t self = running_slot(rdram);
    if (settings().coop && self < kSlots && g_meets[self] != 0) {
        const uint32_t star = g_meets[self] - 1;
        g_meets[self] = 0;
        const uint32_t mine = power_star(rdram, self) && word(rdram, kHitEvent + 4 * self) == 0 ? carried_power(rdram, self) : 0;
        const uint32_t theirs = in_flight(rdram, star) ? carried_power(rdram, star) : 0;
        const Meet meet = g_meet[self];
        const uint32_t now = mine != 0 && theirs != 0 ? meet.now : 0;
        int32_t made = -1;
        if (now != mine && now != 0 && now <= kLastPower && g_dump_star != nullptr && g_assign_process != nullptr) {
            const uint32_t saved = word(rdram, kOmCurrentObj);
            word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);  // the holder (slot 0 in its place)
            made = now < 8 ? call(rdram, ctx, g_dump_star, now) : call(rdram, ctx, g_mix_star, now, 0);
            word(rdram, kOmCurrentObj) = saved;
            if (made <= 0 || static_cast<uint32_t>(made) >= kSlots || word(rdram, kJobKind + 4 * made) != kStarJob) made = -1;
        }
        if (made != -1) {
            word(rdram, kCatchArg + 4 * made) = 1;
            call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * made), kInMouth);
            g_leftover[star] = meet;  // (with a combined one: the power left over, next frame, out of the thrower)
            word(rdram, kHitEvent + 4 * star) = kStarMixed;
            word(rdram, kUpdateOf + 4 * self) = 0;
            call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * self), kGoneQuietly);
            if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kCombineSound);
        }
        if (g_trace && mine != 0 && theirs != 0) {
            fprintf(stdout, "[halberd] co-op trace: held star %u (power %u, in place %d) and %u in flight (power %u): held star %d (power %u), frame %d\n",
                    self, mine, g.swapped ? g.in : 0, star, theirs, made, now, g.frames);
            fflush(stdout);
        }
        if (made != -1) return;
    }
    original(rdram, ctx);
}

// ---------------------------------------------------------------- ride
//
// Piggyback, as in Kirby's Return to Dream Land: a Kirby coming down onto
// the head of another that stands still lands there and rides it. To the
// game the rider stands on the ground: each frame its collision commit
// (func_801529C0_ovl3, which sets D_800E8920, "on the ground") is followed
// by setting it at the carrier's place on the path, a Kirby's height
// above the carrier's feet, on the ground, facing the carrier's way (but in
// an ability, whose turn is its own: ride_face). So
// the game's own landing, standing and fidgets play, A jumps off (the
// ground's jump, func_80151160_ovl3) and B inhales or uses the ability
// where it stands; its stick and d-pad do nothing meanwhile (down stays
// for a swallow). It is drawn on the carrier's head as the carrier is
// drawn (coop_around_draw), a little behind the Kirby under it, so a
// stack leans back (a Kirby comes down onto a stack's top where it is
// drawn), its seat easing to the top of the Kirby under it as that one is
// posed (a crouch, a landing, a mouthful, the float); from the frame it
// lands it sits as Kirby does on King Dedede's back (that ride's model and
// animation). The carrier does all it
// does with it on top (its inhale, a mouthful, the spit, the swallow, its
// ability; its float tires sooner for each Kirby on it), one with
// something in its mouth (an enemy, a star, another Kirby) carries as any
// does, and nobody inhales a rider (gulp_catchable). It is let go, to fall
// as off a ledge, when it does anything else (a jump, a hurt) or meets a
// ceiling, when the carrier is hurt, caught, goes down or swims, and when
// either leaves or flies back. Through a door or a scene, and into the next
// room, it stays on the carrier's head (held as the scene holds a partner,
// drawn there). Kept by person (swap_roles trades places); a Kirby carries
// one at most, and may itself ride on another (a stack): a Kirby carrying
// others that comes down onto another's head (a stack's top) rides there
// with them, the two stacks one. A Kirby in a stack that is hurt lets go
// of all above it too (each falls: its carrier is hurt).

namespace {

constexpr float kRideHeight = 28.0f;  // the rider's feet above the carrier's (Kirby standing)
// The top of Kirby's body by its model (0x20007: the root, its child, the
// pivot 100 up, under it the legs and the body's own parent, then the
// body, which the float's puffing up scales by 1.35), in the model's units:
// the pivot's height and the parent's, less kBodyDrop, and kBodyGrowth
// times the body's scale (measured: its top rises that much with the
// scale; about 28 standing, 38 puffed up, at the root's 0.2).
constexpr float kBodyDrop = 110.0f, kBodyGrowth = 150.0f;
constexpr float kBodyRadius = 40.0f;  // and squashed (a crouch, a landing: the body lower, scaled under 1) its top that much times the scale above its parent
constexpr float kRideReach = 24.0f;   // along the path: the rider's middle this near the carrier's as drawn (its head and back)
constexpr float kRideWindow = 4.0f;   // its feet come down through the carrier's top, this much either way
constexpr float kRideStill = 0.25f;   // the carrier's speed along the path under this: standing still
constexpr int kRideAgain = 15;        // frames after a ride before the rider lands on a head again
constexpr float kRideSettle = 0.01f;  // the rider's speed down as it lands on a head
constexpr int kRideThrough = 900;     // frames a door, a scene or a new room may take before the ride is over
constexpr int kThroughSettle = 8;     // frames the room may play before a rider still not standing is stood up
constexpr int kThroughPlaying = 60;   // and frames the room may play before the two do (else it is over)
constexpr float kSeatEase = 0.3f;     // of the way to the carrier's top each frame (a crouch, a mouthful, a landing's squash)
constexpr float kRideBack = 8.0f;     // a rider drawn this far behind the Kirby under it (the way it faces)
constexpr uint32_t kFloatTimer = 0x8012E7DC;  // gKirbyState.floatTimer: the float's frames left (func_80170D88_ovl3)
constexpr uint32_t kTiredAt = 0x3C;   // its tired flap starts at exactly this count
constexpr uint8_t kFloatAction = 9;
// The Dedede ride's pose. Riding King Dedede (ovl19_3.c, from
// func_8022E58C_ovl19) the player is one object with one model, 0x20069:
// Dedede with Kirby on his back, Kirby its layout nodes 5-15 (node 5, his
// middle, under node 3 at 123.6 up and 197.3 back). Standing,
// func_80229794_ovl19 plays 0x2037E (face 0x2037F). A rider takes that
// model and that animation as it lands on a head, and again as soon as it
// stands there after anything else, its mouth empty (ride_sit: no landing
// or standing first), and is drawn with Dedede's other parts out of sight
// (far below, so what their lists set up for Kirby's stays), Kirby's
// middle a Kirby's middle above the head it sits on, leaning as he does on
// Dedede; anything else it does gets Kirby's own model back first
// (ride_process).
constexpr uint32_t kRidePoseModel = 0x20069, kRidePoseStand = 0x2037E;
constexpr float kPoseHeight = 24.0f;    // the top of a sitting rider above its feet (another rides there)
constexpr uint32_t kKirbyModels[3] = {0x20007, 0x20009, 0x20007};  // D_80196D48_ovl3, by gKirbyState.unk4
constexpr float kKirbyMiddle = 100.0f;  // Kirby's middle above his feet, in model units (his model's pivot)
constexpr float kPoseAway = 100000.0f;  // how far below Dedede's other parts are drawn (model units)
constexpr uint32_t kGameObjProcess = 0x800DE510;  // gEntityGObjProcessArray: an object's action thread
constexpr uint32_t kHandlerOf = 0x800DDFD0;  // D_800DDFD0, per slot: Kirby's per-frame handler (D_80196AE8_ovl3), set by an action's start
constexpr uint32_t kIdleHandler = 0;         // the idle's (func_8016CA8C_ovl3)
constexpr uint32_t kRidingWhat = 0x800D6FB2;  // D_800D6FB2 (s16): 2 riding Dedede (func_8022E58C_ovl19)
constexpr uint32_t kOnGround = 0x800E8920;   // D_800E8920, per slot
constexpr uint32_t kInWater = 0x800E8AE0;    // D_800E8AE0, per slot: & 6 in water
constexpr uint32_t kPathSpeed = 0x800E64D0;  // D_800E64D0, per slot: speed along the path
constexpr uint32_t kKsCeiling = 0x8012E8A4;  // gKirbyState.ceilingCollisionNext
// gKirbyState.action. Riding: standing (1; 0 before a first move),
// landing (7), crouching (0xE: down as an ability ends), the swallow
// (0x10), a star taken out, held up, thrown (0x11-0x13), the inhale
// (0x18), the spit or the float's last puff (0x19), the ability (0x1A).
// Landing on a head from a jump (5), a fall (6, 8) or the float (9).
// Carrying from standing or landing; not while bumped, hurt, out
// (0x15-0x17), swimming (0x1B), in a crystal's pose, a door (0x1C, 0x1D)
// or a scene (0x1F).
constexpr uint8_t kRideActions[] = {0, 1, 7, 0xE, 0x10, 0x11, 0x12, 0x13, 0x18, 0x19, 0x1A};
constexpr uint8_t kLandActions[] = {5, 6, 8, 9};
constexpr uint8_t kCarryStart[] = {0, 1, 7};
constexpr uint8_t kCarryNot[] = {0x15, 0x16, 0x17, 0x1B, 0x1C, 0x1D, 0x1F};
constexpr uint8_t kRideAbility = 0x1A;  // using its ability (B, func_80151448_ovl3)
constexpr uint8_t kRideWalks[] = {3, 4};  // walking, running: off a head only from an ability's end, the stick held
constexpr uint8_t kRideLanding = 7;
constexpr uint8_t kRideDoor = 0x1D;  // the carrier going into a door (func_80156050_ovl3)
const char* const kRideDoorWhy = "the carrier's door or scene";  // (ride_turn: through it, not off)

struct Ride {
    int carrier = -1;  // the person it rides on; -1 none
    uint32_t gobj = 0, carrier_gobj = 0;  // their objects then
    int again = 0;     // frames before it lands on a head again
    int frames = 0;
    bool through = false;  // through a door, a scene or into a new room: on the head as drawn, held
    int through_frames = 0;
    int through_playing = 0;  // frames the room has played since
    float seat = -1.0f;  // its feet above its carrier's, eased toward the top of the carrier as posed (update_ride); <0 unset
    uint32_t pose = 0;  // the rider's GObj while it has the Dedede ride's model (ride_process)
};
Ride g_ride[kPlayers];               // by the rider's person
bool g_ride_on = false;              // rides this frame (a room playing, no scene)
bool g_ride_free[kPlayers] = {};     // by person: in the game, not in a mouth (coop_frame, before places may trade)
struct RideDrawn {
    uint32_t dobj = 0;
    uint32_t saved[4] = {};  // x, y, z, turn
    uint32_t hidden[40][2] = {};  // Dedede's parts left out of the draw: DObj, display list
    int n_hidden = 0;
    uint32_t moved[40][2] = {};  // Dedede's other parts, drawn far off: DObj, height
    int n_moved = 0;
    bool snap = false;  // this draw is in a no-interpolation matrix group (ride_snap)
    bool snap_rest = false;  // a Kirby's model changed this frame: the Kirbys drawn after it snap too
    bool posed[kPlayers] = {};  // by person: drawn with the Dedede ride's model last time
} g_ride_drawn;
recomp_func_t* g_model_set = nullptr;  // func_800A9760(model): omCurrentObj's model

template <size_t N>
bool listed(const uint8_t (&list)[N], uint8_t v) {
    return std::find(std::begin(list), std::end(list), v) != std::end(list);
}

int place_person(int p) {
    return p == 0 ? lead_person() : g.k[p].person;
}
int ride_place(int person) {
    if (person < 0) return -1;
    if (lead_person() == person) return 0;
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active && g.k[i].person == person) return i;
    }
    return -1;
}
// Where place p's per-object arrays are now (in a partner's window it
// and the lead trade slots), its GObj, and its player globals' bytes.
uint32_t ride_slot(int p) {
    if (g.swapped && p == g.in) return 0;
    if (g.swapped && p == 0) return kSlotOf[g.in];
    return kSlotOf[p];
}
uint32_t ride_gobj(uint8_t* rdram, int p) {
    if (p != 0) return g.k[p].gobj;
    return g.swapped ? g.p1_gobj : word(rdram, kGObjOf);
}
uint8_t ride_byte(uint8_t* rdram, int p, uint32_t address) {
    const uint8_t* b = nullptr;
    if (!g.swapped || p == g.in) {
        b = g.swapped ? &byte_at(rdram, address) : global_byte(rdram, p, address);
    } else {
        const int copy = p == 0 ? g.in : p;
        const long at = globals_at(address, 1);
        if (at >= 0 && !g.k[copy].globals.empty()) b = &g.k[copy].globals[at];
    }
    return b != nullptr ? *b : 0;
}

// Kirby at place p rides on another's head.
bool riding(int p) {
    const int person = place_person(p);
    return person >= 0 && g_ride[person].carrier >= 0;
}

// Person a rides on b, on its head or higher up its stack.
bool rides_on(int a, int b) {
    for (int down = g_ride[a].carrier, k = 0; down >= 0 && k < kPlayers; down = g_ride[down].carrier, k++) {
        if (down == b) return true;
    }
    return false;
}

bool carrying(int person) {
    for (const Ride& r : g_ride) {
        if (r.carrier == person) return true;
    }
    return false;
}

// The person at the bottom of person's stack, and how many carry it.
int ride_bottom(int person, int* depth = nullptr) {
    int n = 0;
    while (n < kPlayers && g_ride[person].carrier >= 0) person = g_ride[person].carrier, n++;
    if (depth != nullptr) *depth = n;
    return person;
}
// How many ride on person, one on another.
int ride_riders(int person) {
    int n = 0;
    for (int q = 0; q < kPlayers; q++) {
        for (int down = g_ride[q].carrier, k = 0; down >= 0 && k < kPlayers; down = g_ride[down].carrier, k++) {
            if (down == person) {
                n++;
                break;
            }
        }
    }
    return n;
}

// Kirbys at places a and b: in one stack.
bool ride_pair(int a, int b) {
    const int pa = a >= 0 && a < kPlayers ? place_person(a) : -1, pb = b >= 0 && b < kPlayers ? place_person(b) : -1;
    return pa >= 0 && pb >= 0 && pa != pb && (g_ride[pa].carrier >= 0 || g_ride[pb].carrier >= 0) && ride_bottom(pa) == ride_bottom(pb);
}

bool in_ride(int place) {
    const int person = place_person(place);
    return person >= 0 && (g_ride[person].carrier >= 0 || carrying(person));
}

void ride_end(int person, const char* why) {
    Ride& r = g_ride[person];
    if (r.carrier < 0) return;
    fprintf(stdout, "[halberd] co-op: player %c gets off player %c (%s, %d frames)\n", 'A' + person, 'A' + r.carrier, why, r.frames);
    fflush(stdout);
    r.carrier = -1;
    r.through = false;
    r.seat = -1.0f;
    r.again = kRideAgain;
}

// Where a rider's feet are above a Kirby's: the top of its body as its
// model is now (its pose, the float), else a Kirby's height.
float ride_height(uint8_t* rdram, uint32_t gobj) {
    for (const Ride& r : g_ride) {
        if (r.pose != 0 && r.pose == gobj) return kPoseHeight;
    }
    auto at = [&](uint32_t d, uint32_t off) {
        const uint32_t v = d != 0 ? word(rdram, d + off) : 0;
        return v != 0 && halberd::game_ram(v) ? v : 0u;
    };
    const uint32_t root = at(gobj, kGObjDObj), pivot = at(at(root, kDObjFirstChild), kDObjFirstChild);
    const uint32_t middle = at(at(pivot, kDObjFirstChild), kDObjNext), body = at(middle, kDObjFirstChild);
    if (body == 0 || word(rdram, body + kDObjDisplayList) == 0) return kRideHeight;
    const float sy = word_float(rdram, body + kDObjScale + 4);
    const float h = word_float(rdram, root + kDObjScale + 4) *
                    (word_float(rdram, pivot + kDObjPosY) + word_float(rdram, middle + kDObjPosY) +
                     std::max(kBodyRadius * sy, kBodyGrowth * sy - kBodyDrop));
    return h > 0.25f * kRideHeight && h < 2.0f * kRideHeight ? h : kRideHeight;
}

// The rider, in its turn (slot 0, its globals in place): on carrier c.
void ride_pin(uint8_t* rdram, int c, bool landing = false) {
    const uint32_t cs = ride_slot(c);
    const int person = place_person(g.swapped ? g.in : 0);
    const float seat = person >= 0 ? g_ride[person].seat : -1.0f;
    const float height = seat >= 0.0f ? seat : ride_height(rdram, ride_gobj(rdram, c));
    float foot[3], d[3];
    for (int k = 0; k < 3; k++) {
        foot[k] = word_float(rdram, kPosOf[k] + 4 * cs) + (k == 1 ? height : 0.0f);
        d[k] = foot[k] - word_float(rdram, kPositionState + 0x04 + 4 * k);
    }
    if (!std::isfinite(foot[0] + foot[1] + foot[2] + d[0] + d[1] + d[2])) return;
    // its idea of where it is (gPositionState: feet and head, their ground
    // x/z, their heights), moved as far
    auto shift = [&](uint32_t off, float by) {
        word(rdram, kPositionState + off) = float_bits(word_float(rdram, kPositionState + off) + by);
    };
    for (int k = 0; k < 3; k++) {
        shift(0x04 + 4 * k, d[k]);
        shift(0x28 + 4 * k, d[k]);
    }
    shift(0x34, d[0]), shift(0x38, d[2]), shift(0x3C, d[0]), shift(0x40, d[2]);
    shift(0x44, d[1]), shift(0x48, d[1]);
    for (int k = 0; k < 3; k++) word(rdram, kPosOf[k]) = float_bits(foot[k]);
    // (the carrier's piece of path once it has one here: one just made for a
    // new room has none, -1, until its start runs; this turn's hit test reads it)
    if (node_ok(rdram, word(rdram, kRailNode + 4 * cs))) {
        for (uint32_t a : kRailNodes) word(rdram, a) = word(rdram, a + 4 * cs);
    }
    // not moved along the path itself (so it walks into no door of its own,
    // func_8012209C: the carrier takes it through)
    word(rdram, kRailNodes[1]) = word(rdram, kRailNodes[0]);
    word(rdram, kRailNodes[3]) = word(rdram, kRailNodes[2]);
    for (uint32_t a : kVelocities) word(rdram, a) = 0;
    // Landing on it: coming down, so the float's handler (func_80170D88_ovl3)
    // lands too. After that no speed: the actions' handlers take ground with
    // speed for a landing (func_80121658: zero it, the thud 0x149).
    if (landing) word(rdram, kVelocities[1]) = float_bits(-kRideSettle);
    word(rdram, kPathSpeed) = 0;
    word(rdram, kOnGround) = 1;
}

// Whose way a rider on place c turns with: the nearest Kirby under it that
// is not using its ability (an ability may turn its Kirby to the side or to
// the screen, and that turn is its own); -1 if all of them are.
int ride_leads_way(uint8_t* rdram, int c) {
    for (int n = 0; n < kPlayers && c >= 0; n++) {
        if (ride_byte(rdram, c, kKirbyAction) != kRideAbility) return c;
        const int person = place_person(c);
        c = person >= 0 && g_ride[person].carrier >= 0 ? ride_place(g_ride[person].carrier) : -1;
    }
    return -1;
}

// The rider in its turn on carrier c: turned with its carrier, but in its
// own ability, which turns and aims it as it likes. While everyone under it
// uses an ability it stays as it was, turned round only if the carrier
// turns round.
void ride_face(uint8_t* rdram, int c) {
    constexpr float kHalfTurn = 3.1415927f, kTurn = 6.2831855f;
    if (byte_at(rdram, kKirbyAction) == kRideAbility) return;
    if (const int way = ride_leads_way(rdram, c); way >= 0) {
        for (uint32_t a : {kFacing, kHeading, kAngleY}) word(rdram, a) = word(rdram, a + 4 * ride_slot(way));
        return;
    }
    const float facing = word_float(rdram, kFacing), carrier = word_float(rdram, kFacing + 4 * ride_slot(c));
    if (facing * carrier < 0.0f) {
        float h = word_float(rdram, kHeading) + kHalfTurn;
        if (h >= kTurn) h -= kTurn;
        word(rdram, kFacing) = float_bits(carrier);
        word(rdram, kHeading) = float_bits(h);
    }
    word(rdram, kAngleY) = word(rdram, kHeading);
}

// Why rider r (in its turn) on carrier c is let go; nullptr: it rides on.
const char* ride_lets_go(uint8_t* rdram, int c) {
    const uint8_t action = byte_at(rdram, kKirbyAction);
    if (!listed(kRideActions, action)) return action == 5 ? "a jump" : action >= 0x15 && action <= 0x17 ? "hurt" : "its own move";
    if ((word(rdram, kInWater) & 6) != 0 || byte_at(rdram, kKsScripted) != 0) return "water or a scene";
    if (word(rdram, kKsCeiling) != 0) return "a ceiling";
    const uint32_t cs = ride_slot(c);
    const uint8_t carrier = ride_byte(rdram, c, kKirbyAction);
    if (carrier == kRideDoor || is_scene_action(word(rdram, kFuncOf + 4 * cs)) || ride_byte(rdram, c, kKsScripted) != 0) {
        return kRideDoorWhy;  // (a door's walk in, func_8012209C, is scripted before its action)
    }
    if (listed(kCarryNot, carrier)) return carrier >= 0x15 && carrier <= 0x17 ? "the carrier was hurt" : "the carrier's move";
    if ((word(rdram, kInWater + 4 * cs) & 6) != 0) return "the carrier swims";
    return nullptr;
}

// Where the Kirby at place p is drawn across (x, z): its place, and for
// a rider that far behind as its stack leans (ride_draw; a partner's
// small shift to the side, mostly away from the camera, left out).
void ride_drawn_at(uint8_t* rdram, int p, float& x, float& z) {
    const uint32_t sl = ride_slot(p);
    x = word_float(rdram, kPosX + 4 * sl);
    z = word_float(rdram, kPosZ + 4 * sl);
    const int person = place_person(p);
    int depth = 0;
    const int bottom = person >= 0 ? ride_place(ride_bottom(person, &depth)) : -1;
    if (depth > 0 && bottom >= 0) {
        const float yaw = word_float(rdram, kHeading + 4 * ride_slot(bottom));  // (the bottom's way along the path, ride_draw_on_head)
        x -= static_cast<float>(depth) * kRideBack * std::sin(yaw);
        z -= static_cast<float>(depth) * kRideBack * std::cos(yaw);
    }
}

// Rider r (in its turn) comes down through carrier c's top as c is drawn
// (the top of a stack: its top rider, behind as the stack leans), near
// enough across as both are drawn, with c standing still on the ground.
bool ride_lands(uint8_t* rdram, int r, int c) {
    const uint32_t cs = ride_slot(c);
    if (word(rdram, kOnGround + 4 * cs) == 0 || !(std::fabs(word_float(rdram, kPathSpeed + 4 * cs)) < kRideStill) ||
        !listed(kCarryStart, ride_byte(rdram, c, kKirbyAction)) || ride_byte(rdram, c, kKsScripted) != 0 ||
        (word(rdram, kInWater + 4 * cs) & 6) != 0 || is_scene_action(word(rdram, kFuncOf + 4 * cs))) {
        return false;
    }
    float rx, rz, cx, cz;
    ride_drawn_at(rdram, r, rx, rz);
    ride_drawn_at(rdram, c, cx, cz);
    const float across = std::sqrt((rx - cx) * (rx - cx) + (rz - cz) * (rz - cz));
    const float top = word_float(rdram, kPosY + 4 * cs) + ride_height(rdram, ride_gobj(rdram, c));
    const float before = word_float(rdram, kCurPosY), now = word_float(rdram, kPosY);
    const bool through = before >= top - kRideWindow && now <= top + kRideWindow;
    if (g_trace && through && across < 3.0f * kRideReach) {
        const float yaw = word_float(rdram, kAngleY + 4 * cs), fx = std::sin(yaw), fz = std::cos(yaw);
        const float ahead = (rx - cx) * fx + (rz - cz) * fz, aside = (rx - cx) * fz - (rz - cz) * fx;
        const float px = word_float(rdram, kPosX) - word_float(rdram, kPosX + 4 * cs), pz = word_float(rdram, kPosZ) - word_float(rdram, kPosZ + 4 * cs);
        fprintf(stdout,
                "[halberd] co-op trace: ride: player %c comes down on player %c's top as drawn: %.1f across (%.1f ahead, %.1f aside; "
                "%.1f catches)%s; from its place on the path %.1f\n",
                'A' + place_person(r), 'A' + place_person(c), across, ahead, aside, kRideReach, across < kRideReach ? "" : ", missed",
                std::sqrt(px * px + pz * pz));
    }
    return through && across < kRideReach;
}

// The rider in its turn, standing on a head or coming down onto it from a
// jump or a fall (the game's landing too; nothing in its mouth), sits as
// on Dedede from this frame: that ride's model and animation. A landing is
// made standing (as set_kirby_action_1(0, 1); its thread is held while it
// sits, ride_process), so the game's landing does not play first.
bool ride_sits(uint8_t action) {
    return action == 0 || action == 1 || action == kRideLanding;
}
void ride_sit(uint8_t* rdram, const recomp_context* ctx, int person) {
    Ride& me = g_ride[person];
    const uint8_t action = byte_at(rdram, kKirbyAction);
    const uint32_t cur = word(rdram, kOmCurrentObj);
    const bool landing = action == kRideLanding || (listed(kLandActions, action) && action != kFloatAction);  // (the float lets its air out first)
    if (g_model_set == nullptr || g_anim_set == nullptr || byte_at(rdram, kKsMouth) != 0 || !(ride_sits(action) || landing)) return;
    if (landing || (me.pose == cur && action == kRideLanding)) {
        word(rdram, kKsActionChange) = 0;
        byte_at(rdram, kKsPrevAction) = action;
        byte_at(rdram, kKirbyAction) = 1;
    }
    if (me.pose == cur) return;
    me.pose = cur;
    call(rdram, ctx, g_model_set, kRidePoseModel);
    call(rdram, ctx, g_anim_set, kRidePoseStand + 1, 0);
    call(rdram, ctx, g_anim_set, kRidePoseStand, 0);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: ride: player %c sits as on Dedede (action %u)\n", 'A' + person, action);
        fflush(stdout);
    }
}

// Kirby r's collision this frame, in its turn: on a head, or landing on one.
void ride_turn(uint8_t* rdram, const recomp_context* ctx) {
    const int r = g.swapped ? g.in : 0;
    const int person = place_person(r);
    if (person < 0) return;
    Ride& me = g_ride[person];
    if (me.carrier >= 0) {
        const int c = ride_place(me.carrier);
        const uint8_t own = byte_at(rdram, kKirbyAction);
        const bool scripted = byte_at(rdram, kKsScripted) != 0 || is_scene_action(word(rdram, kFuncOf));
        if (me.through) {
            // Through a door or a scene: on the head until both play on
            // (its own scene, a new room's, plays out where it is drawn).
            if (own >= 0x15 && own <= 0x17) {
                ride_end(person, "hurt");
                return;
            }
            if (!g_ride_free[person] || c < 0 || !g_ride_free[me.carrier] || scripted || !listed(kRideActions, own) ||
                ride_lets_go(rdram, c) != nullptr) {
                if (c >= 0 && !scripted) ride_pin(rdram, c);
                return;
            }
            me.through = false;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: ride: player %c on player %c, through\n", 'A' + person, 'A' + me.carrier);
                fflush(stdout);
            }
        }
        // Its ability over with the stick still held (the ability has the
        // stick, ride_pad: its aim), the game walks it on, off the head:
        // still aiming, still riding. It stands there (as ride_sit makes a
        // landing standing; its thread is held while it sits, ride_process).
        if (listed(kRideWalks, own) && byte_at(rdram, kKsPrevAction) == kRideAbility) {
            word(rdram, kKsActionChange) = 0;
            byte_at(rdram, kKsPrevAction) = own;
            byte_at(rdram, kKirbyAction) = 1;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: ride: player %c's ability ends walking (%u), stands on\n", 'A' + person, own);
                fflush(stdout);
            }
        }
        const char* why = !g_ride_on || !g_ride_free[person] || c < 0 || !g_ride_free[me.carrier] ? "gone" : ride_lets_go(rdram, c);
        if (why == kRideDoorWhy) {  // (the carrier's walk in: it goes with it)
            me.through = true;
            me.through_frames = kRideThrough;
            me.through_playing = 0;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: ride: player %c goes through with player %c\n", 'A' + person, 'A' + me.carrier);
                fflush(stdout);
            }
            ride_pin(rdram, c);
            return;
        }
        if (why != nullptr) {
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: ride: let go, action %u, carrier's %u\n", own, c < 0 ? 0u : ride_byte(rdram, c, kKirbyAction));
            }
            ride_end(person, why);
            return;
        }
        ride_pin(rdram, c);
        ride_face(rdram, c);
        me.frames++;
        ride_sit(rdram, ctx, person);
        return;
    }
    // Landing: in the air, coming down, from a jump, a fall or the float.
    // (one carrying others too: it lands with them on it, the two stacks one)
    if (!g_ride_on || !g_ride_free[person] || me.again > 0 || word(rdram, kOnGround) != 0 ||
        word_float(rdram, kVelocities[1]) > 0.0f || !listed(kLandActions, byte_at(rdram, kKirbyAction)) ||
        byte_at(rdram, kKsScripted) != 0 || (word(rdram, kInWater) & 6) != 0) {
        return;
    }
    for (int c = 0; c < kPlayers; c++) {
        const int other = c == r ? -1 : place_person(c);
        if (other < 0 || !g_ride_free[other] || carrying(other) || g_ride[other].through || rides_on(other, person) ||
            !ride_lands(rdram, r, c)) {
            continue;
        }
        me.carrier = other;
        me.gobj = ride_gobj(rdram, r);
        me.carrier_gobj = ride_gobj(rdram, c);
        me.frames = 0;
        // no speed along the path (so it lands standing, func_8016F240_ovl3), no turn
        word(rdram, kKsTurning) &= ~1u;
        word(rdram, kKsTurnDirection) = 0;
        ride_pin(rdram, c, true);
        fprintf(stdout, "[halberd] co-op: player %c rides on player %c\n", 'A' + person, 'A' + other);
        fflush(stdout);
        ride_sit(rdram, ctx, person);  // (from this first frame on the head)
        return;
    }
}

// Kirby in its turn floating (before the float's handler counts its
// timer down a frame, func_80170D88_ovl3): [enhancements]
// coop_flight_exhaustion percent of a frame more for each Kirby on it
// (fractions carried to the next frame), so at 100 with 1, 2, 3 on it the
// float lasts 1/2, 1/3, 1/4 as long; its tired flap (at exactly kTiredAt)
// still comes. Infinite flight wins; at 0, no such thing.
float g_float_debt[kPlayers] = {};
void ride_float(uint8_t* rdram) {
    const int percent = halberd::settings().coop_flight_exhaustion;
    if (percent <= 0 || halberd::infinite_flight_now() || byte_at(rdram, kKirbyAction) != kFloatAction) return;
    const int person = place_person(g.swapped ? g.in : 0);
    const int riders = person >= 0 ? ride_riders(person) : 0;
    const uint32_t t = word(rdram, kFloatTimer);
    if (riders <= 0 || t == 0 || t > 0xF0) return;
    float& debt = g_float_debt[person];
    debt += static_cast<float>(riders) * static_cast<float>(percent) / 100.0f;
    const uint32_t n = static_cast<uint32_t>(debt);
    debt -= static_cast<float>(n);
    if (n == 0) return;
    uint32_t to = t > n ? t - n : 0u;
    if (t > kTiredAt && to < kTiredAt) to = kTiredAt;
    word(rdram, kFloatTimer) = to;
}

// Once a frame (coop_frame, outside the windows): who may ride or carry,
// and the rides whose Kirbys went.
void update_ride(uint8_t* rdram) {
    const bool level = halberd::settings().coop && level_played(rdram) && word(rdram, kJobKind) == kKirbyJob;
    const bool in_level = halberd::settings().coop && level_played(rdram);
    const bool rooms = level && any_active() && !g.pose && !goal_room(rdram);  // (a room, or one to the next)
    g_ride_on = rooms && word(rdram, kLevelEndKindAt) == 1 && !lead_in_scene(rdram);
    std::fill(std::begin(g_ride_free), std::end(g_ride_free), false);
    g_ride_drawn.snap_rest = false;  // (a new frame's draws, ride_snap)
    for (int p = 0; p < kPlayers; p++) {
        const int person = place_person(p);
        const bool here = p == 0 ? !going_down(0) && !g.k[0].ret.active
                                 : playing(rdram, p) && !g.k[p].ret.active && g.k[p].fresh_windows == 0 && !g.k[p].globals.empty();
        // (holding another Kirby in its mouth too: it carries one or rides on as with any mouthful)
        if (person >= 0) g_ride_free[person] = g_ride_on && here && !held(p) && health(rdram, p) > 0.0f;
    }
    for (int person = 0; person < kPlayers; person++) {
        Ride& r = g_ride[person];
        if (r.again > 0) r.again--;
        if (r.pose != 0) {  // (its object went with a room)
            const int rp = ride_place(person);
            if (rp < 0 || ride_gobj(rdram, rp) != r.pose) r.pose = 0;
        }
        if (r.carrier < 0) continue;
        const int rp = ride_place(person), cp = ride_place(r.carrier);
        if (cp >= 0) {  // the seat eases to the carrier's top as it is posed now
            const float top = ride_height(rdram, ride_gobj(rdram, cp));
            r.seat = r.seat < 0.0f ? top : r.seat + (top - r.seat) * kSeatEase;
        }
        if (!g_ride_on && rooms && !r.through) {  // the lead's door or scene: the ride goes through it
            r.through = true;
            r.through_frames = kRideThrough;
            r.through_playing = 0;
            if (g_trace) fprintf(stdout, "[halberd] co-op trace: ride: player %c goes through with player %c\n", 'A' + person, 'A' + r.carrier);
        }
        if (r.through) {  // (a new room's objects, the partner on the lead's spot staying for it: step_out)
            r.through_playing = g_ride_on ? r.through_playing + 1 : 0;
            if (--r.through_frames <= 0 || r.through_playing > kThroughPlaying || !in_level || !any_active() || g.pose || goal_room(rdram)) {
                ride_end(person, r.through_frames <= 0 || r.through_playing > kThroughPlaying ? "the door or scene took too long" : "gone");
                continue;
            }
            if (rp >= 0 && cp >= 0) {
                r.gobj = ride_gobj(rdram, rp);
                r.carrier_gobj = ride_gobj(rdram, cp);
            }
            if (rp > 0) {
                g.k[rp].stacked = false;
                g.people[person].step = 0.0f;
                g.k[rp].offscreen_frames = g.k[rp].far_frames = 0;
            }
            // The room plays: a rider sitting since its start, its walk out
            // left undone (or still not standing a few frames on, a new
            // room's fall from its entry), stands (idle, as
            // set_kirby_action_1(0, 1); its thread stays held while it
            // sits, ride_process), so the same ride goes on.
            if (g_ride_on && rp >= 0 && r.pose != 0 && r.pose == ride_gobj(rdram, rp) && (rp == 0 || g.k[rp].fresh_windows == 0) &&
                (is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[rp])) || ks_get(rdram, rp, kKsScripted, 1) != 0 ||
                 (r.through_playing > kThroughSettle && !ride_sits(static_cast<uint8_t>(ks_get(rdram, rp, kKirbyAction, 1)))))) {
                const uint32_t action = ks_get(rdram, rp, kKirbyAction, 1);
                ks_set(rdram, rp, kKsActionChange, 4, 0);
                ks_set(rdram, rp, kKsPrevAction, 1, action);
                ks_set(rdram, rp, kKirbyAction, 1, 1);
                ks_set(rdram, rp, kKsScripted, 1, 0);
                if (g_trace) fprintf(stdout, "[halberd] co-op trace: ride: player %c stands on player %c (its walk out left)\n", 'A' + person, 'A' + r.carrier);
            }
            continue;
        }
        if (rp < 0 || cp < 0 || ride_gobj(rdram, rp) != r.gobj || ride_gobj(rdram, cp) != r.carrier_gobj) {
            ride_end(person, "gone");
            continue;
        }
        if (!g_ride_free[person] || !g_ride_free[r.carrier]) {
            ride_end(person, !g_ride_free[r.carrier] ? "the carrier is not its own" : "not its own");
            continue;
        }
        if (rp != 0) g.k[rp].offscreen_frames = g.k[rp].far_frames = 0;  // on its carrier: it goes where that goes
        if (g_trace && r.frames % 30 == 1) {
            fprintf(stdout, "[halberd] co-op trace: ride: player %c (x %.1f y %.1f) on player %c (x %.1f y %.1f), action %u\n",
                    'A' + person, word_float(rdram, kPosX + 4 * kSlotOf[rp]), word_float(rdram, kPosY + 4 * kSlotOf[rp]),
                    'A' + r.carrier, word_float(rdram, kPosX + 4 * kSlotOf[cp]), word_float(rdram, kPosY + 4 * kSlotOf[cp]),
                    ks_get(rdram, rp, kKirbyAction, 1));
            fflush(stdout);
        }
    }
}

// Before Kirby's update and processes run (run_object): a rider's stick
// and d-pad do nothing (down stays, for a swallow, with something in its
// mouth; up and down stay with B held, an ability's aim as it starts). Its
// ability has all of them. In a partner's window its controller was
// written for it. The laser sword (Spark + Cutter) stays out until it is put
// away: its rider, not steering, is given the carrier's direction to turn
// with it (the game's own turn).
constexpr uint32_t kLaserSword = 34;  // (gKirbyState.ability)
void ride_pad(uint8_t* rdram, int p) {
    const int person = place_person(p);
    if (person < 0 || g_ride[person].carrier < 0) return;
    if (ride_byte(rdram, p, kKirbyAction) == kRideAbility) {
        const int carrier = ride_place(g_ride[person].carrier);
        const int way = carrier >= 0 && word(rdram, kKsAbility) == kLaserSword ? ride_leads_way(rdram, carrier) : -1;
        if (way < 0) return;
        const bool steers = (half(rdram, kKirbyController) & 0x0300) != 0 || std::abs(static_cast<int8_t>(byte_at(rdram, kKirbyController + 8))) > 10;
        const float to = word_float(rdram, kFacing + 4 * ride_slot(way));
        if (steers || word_float(rdram, kFacing) * to >= 0.0f) return;
        const uint16_t button = to > 0.0f ? 0x0100 : 0x0200;  // right, left
        for (const uint32_t pad : {kKirbyController, p != 0 ? kPlayerController0 : kKirbyController}) {
            half(rdram, pad) |= button;
            half(rdram, pad + 2) |= button;
        }
        return;
    }
    const uint16_t keep = ride_byte(rdram, p, kKsMouth) == 1 ? 0xF4FF : 0xF0FF;
    auto mask = [&](uint32_t pad) {
        const bool aim = (half(rdram, pad) & 0x4000) != 0;  // (buttonHeld: B)
        for (uint32_t h = 0; h < 4; h++) half(rdram, pad + 2 * h) &= aim ? keep | 0x0C00 : keep;
        byte_at(rdram, pad + 8) = 0;
        if (!aim) byte_at(rdram, pad + 9) = 0;
    };
    mask(kKirbyController);
    if (p != 0) mask(kPlayerController0);
}

// A rider with the Dedede ride's model (root `dobj`, already where a
// rider's feet go and turned the carrier's way): moved so that Kirby's
// middle in it is a Kirby's middle above `feet`, Dedede's parts (all but
// node 5 and its own) left out of this draw.
void ride_draw_pose(uint8_t* rdram, uint32_t dobj, const float feet[3]) {
    auto at = [&](uint32_t d, uint32_t off) {
        const uint32_t v = d != 0 ? word(rdram, d + off) : 0;
        return v != 0 && halberd::game_ram(v) ? v : 0u;
    };
    const uint32_t n1 = at(dobj, kDObjFirstChild), n2 = at(n1, kDObjFirstChild), n3 = at(n2, kDObjFirstChild);
    const uint32_t kirby = at(at(n3, kDObjFirstChild), kDObjNext);  // node 5
    if (kirby == 0 || at(kirby, kDObjFirstChild) == 0) return;
    RideDrawn& s = g_ride_drawn;
    // node 5's place under node 3, which turns it about x (its lean on
    // Dedede's back, as the animation has it)
    const float lean = word_float(rdram, n3 + kDObjAngleX);
    const float ky = word_float(rdram, kirby + kDObjPosY), kz = word_float(rdram, kirby + kDObjPosZ);
    const float under[3] = {word_float(rdram, kirby + kDObjPosX), ky * std::cos(lean) - kz * std::sin(lean),
                            ky * std::sin(lean) + kz * std::cos(lean)};
    float off[3];
    for (uint32_t k = 0; k < 3; k++) {
        off[k] = word_float(rdram, dobj + kDObjScale + 4 * k) *
                 (word_float(rdram, n1 + kDObjPosX + 4 * k) + word_float(rdram, n2 + kDObjPosX + 4 * k) +
                  word_float(rdram, n3 + kDObjPosX + 4 * k) + under[k]);
    }
    const float yaw = word_float(rdram, dobj + kDObjAngleY), c = std::cos(yaw), sn = std::sin(yaw);
    const float root[3] = {feet[0] - (off[0] * c + off[2] * sn),
                           feet[1] + kKirbyMiddle * word_float(rdram, dobj + kDObjScale + 4) - off[1],
                           feet[2] - (-off[0] * sn + off[2] * c)};
    if (!std::isfinite(root[0] + root[1] + root[2])) return;
    for (uint32_t k = 0; k < 3; k++) word(rdram, dobj + kDObjPosX + 4 * k) = float_bits(root[k]);
    uint32_t stack[64];
    bool in_kirby[64];
    int depth = 0;
    stack[depth] = dobj;
    in_kirby[depth++] = false;
    while (depth > 0) {
        const uint32_t d = stack[--depth];
        const bool parent_kirby = in_kirby[depth], kirby_part = parent_kirby || d == kirby;
        const bool above_kirby = d == dobj || d == n1 || d == n2 || d == n3;
        const uint32_t dl = word(rdram, d + kDObjDisplayList);
        if (!kirby_part && above_kirby && dl != 0 && s.n_hidden < 40) {  // (left out)
            s.hidden[s.n_hidden][0] = d;
            s.hidden[s.n_hidden][1] = dl;
            s.n_hidden++;
            word(rdram, d + kDObjDisplayList) = 0;
        } else if (!kirby_part && !above_kirby && s.n_moved < 40) {  // (drawn far off: what its lists set up stays set)
            s.moved[s.n_moved][0] = d;
            s.moved[s.n_moved][1] = word(rdram, d + kDObjPosY);
            s.n_moved++;
            word(rdram, d + kDObjPosY) = float_bits(word_float(rdram, d + kDObjPosY) - kPoseAway);
        }
        const uint32_t child = at(d, kDObjFirstChild), next = at(d, kDObjNext);
        if (next != 0 && depth < 63 && d != dobj) {  // (a sibling has the same parent)
            stack[depth] = next;
            in_kirby[depth++] = parent_kirby;
        }
        if (child != 0 && depth < 63) {
            stack[depth] = child;
            in_kirby[depth++] = kirby_part;
        }
    }
}

bool ride_draw_on_head(uint8_t* rdram, uint32_t gobj);

// A Kirby whose model changed since its last draw (Kirby's own and the
// Dedede ride's, as it gets on or off a head or starts and ends an
// ability there) is drawn without RT64's in-between frames this once:
// matched to the old model's matrices, the in-between frame drew it
// smeared or not at all (a flash at 60 fps), and so were the Kirbys drawn
// after it in the frame (its carrier). Wrapped in
// gEXMatrixGroupNoInterpolate / gEXPopMatrixGroup.
void ride_list(uint8_t* rdram, std::initializer_list<uint32_t> words) {
    for (auto w = words.begin(); w != words.end(); w += 2) {
        const uint32_t head = word(rdram, kDisplayListHead);
        word(rdram, head) = w[0];
        word(rdram, head + 4) = w[1];
        word(rdram, kDisplayListHead) = head + 8;
    }
}
void ride_snap(uint8_t* rdram, uint32_t gobj, bool before) {
    RideDrawn& s = g_ride_drawn;
    if (!before) {
        if (s.snap) ride_list(rdram, {0x6400000Du, 1u, 0xE0525464u, 0x20000000u});  // gEXPopMatrixGroup, gEXDisable
        s.snap = false;
        return;
    }
    s.snap = false;
    if (g.swapped || gobj == 0 || halberd::cutscene_playing() || halberd::settings().refresh_rate == halberd::RefreshMode::Original) return;
    const int place = gobj == word(rdram, kGObjOf) ? 0 : partner_of_gobj(gobj);
    const int person = place == 0 && gobj != word(rdram, kGObjOf) ? -1 : place_person(place);
    if (person < 0) return;
    const bool posed = g_ride[person].pose != 0 && g_ride[person].pose == gobj;
    if (posed == s.posed[person] && !s.snap_rest) return;
    s.posed[person] = posed;
    s.snap = s.snap_rest = true;
    ride_list(rdram, {0xE0525464u, 0x10000064u, 0x6400000Cu, 0u, 0x00000001u, 0u});  // gEXEnable, gEXMatrixGroupNoInterpolate (push)
}

// Kirby's draw (coop_around_draw), before and after: a rider is drawn on
// its carrier's head, where the carrier is drawn (a partner a little to
// the side), turned its way.
void ride_draw(uint8_t* rdram, uint32_t gobj, bool before) {
    RideDrawn& s = g_ride_drawn;
    if (!before) {
        for (int h = 0; h < s.n_hidden; h++) word(rdram, s.hidden[h][0] + kDObjDisplayList) = s.hidden[h][1];
        s.n_hidden = 0;
        for (int h = 0; h < s.n_moved; h++) word(rdram, s.moved[h][0] + kDObjPosY) = s.moved[h][1];
        s.n_moved = 0;
        if (s.dobj != 0) {
            for (uint32_t k = 0; k < 3; k++) word(rdram, s.dobj + kDObjPosX + 4 * k) = s.saved[k];
            word(rdram, s.dobj + kDObjAngleY) = s.saved[3];
        }
        s.dobj = 0;
        ride_snap(rdram, gobj, false);
        return;
    }
    s.dobj = 0;
    s.n_hidden = s.n_moved = 0;
    ride_snap(rdram, gobj, true);
    if (g.swapped || gobj == 0) return;
    if (!ride_draw_on_head(rdram, gobj)) {  // (still with the Dedede ride's model off a head: Kirby's part alone, where it is)
        const uint32_t dobj = word(rdram, gobj + kGObjDObj);
        bool posed = false;
        for (const Ride& q : g_ride) posed = posed || (q.pose != 0 && q.pose == gobj);
        if (!posed || dobj == 0) return;
        float at[3];
        s.dobj = dobj;
        for (uint32_t k = 0; k < 4; k++) s.saved[k] = word(rdram, dobj + (k < 3 ? kDObjPosX + 4 * k : kDObjAngleY));
        for (uint32_t k = 0; k < 3; k++) at[k] = word_float(rdram, dobj + kDObjPosX + 4 * k);
        ride_draw_pose(rdram, dobj, at);
    }
}

// Rider `gobj` drawn on its carrier's head (ride_draw); false if it is not riding.
bool ride_draw_on_head(uint8_t* rdram, uint32_t gobj) {
    RideDrawn& s = g_ride_drawn;
    const int r = gobj == word(rdram, kGObjOf) ? 0 : partner_of_gobj(gobj);
    if (r == 0 && gobj != word(rdram, kGObjOf)) return false;
    const int person = place_person(r);
    if (person < 0 || g_ride[person].carrier < 0 || (!g_ride_on && !g_ride[person].through)) return false;
    // From the bottom of its stack (drawn where it is, a partner to the
    // side as coop_around_draw puts it) up: each a carrier's height higher
    // and a little further back.
    int chain[kPlayers], n = 0;
    for (int q = person; n < kPlayers && g_ride[q].carrier >= 0; q = g_ride[q].carrier) chain[n++] = g_ride[q].carrier;
    const int bottom = ride_place(chain[n - 1]), c = ride_place(chain[0]);
    if (bottom < 0 || c < 0) return false;
    const uint32_t dobj = word(rdram, gobj + kGObjDObj), carrier = word(rdram, ride_gobj(rdram, c) + kGObjDObj);
    const uint32_t base = word(rdram, ride_gobj(rdram, bottom) + kGObjDObj);
    if (dobj == 0 || carrier == 0 || base == 0) return false;
    float at[3];
    for (uint32_t k = 0; k < 3; k++) at[k] = word_float(rdram, base + kDObjPosX + 4 * k);
    if (bottom != 0) {
        const float wx = word_float(rdram, kViewProjection + 4 * 3), wz = word_float(rdram, kViewProjection + 4 * 11);
        const float len = std::sqrt(wx * wx + wz * wz);
        if (len > 1e-6f && std::isfinite(len)) {
            at[0] += kPartnerSide * static_cast<float>(bottom) * wx / len;
            at[2] += kPartnerSide * static_cast<float>(bottom) * wz / len;
        }
    }
    const float yaw = word_float(rdram, kHeading + 4 * ride_slot(bottom));  // (the stack leans back from its bottom's way along the path, not from an ability's turn)
    for (int k = n - 1; k >= 0; k--) {
        const int below = ride_place(chain[k]);
        const float seat = g_ride[k == 0 ? person : chain[k - 1]].seat;  // (the rider at this level's)
        at[1] += seat >= 0.0f ? seat : ride_height(rdram, below >= 0 ? ride_gobj(rdram, below) : 0);
        at[0] -= kRideBack * std::sin(yaw);
        at[2] -= kRideBack * std::cos(yaw);
    }
    if (!std::isfinite(at[0] + at[1] + at[2])) return false;
    s.dobj = dobj;
    for (uint32_t k = 0; k < 3; k++) {
        s.saved[k] = word(rdram, dobj + kDObjPosX + 4 * k);
        word(rdram, dobj + kDObjPosX + 4 * k) = float_bits(at[k]);
    }
    // Turned with its carrier, as drawn; in its own ability, its own way (ride_face).
    s.saved[3] = word(rdram, dobj + kDObjAngleY);
    if (ride_byte(rdram, r, kKirbyAction) != kRideAbility) {
        const int way = ride_leads_way(rdram, c);
        const uint32_t from = way >= 0 ? word(rdram, ride_gobj(rdram, way) + kGObjDObj) : 0;
        word(rdram, dobj + kDObjAngleY) = from != 0 ? word(rdram, from + kDObjAngleY) : word(rdram, kAngleY + 4 * ride_slot(r));
    }
    if (g_ride[person].pose == gobj) ride_draw_pose(rdram, dobj, at);
    return true;
}

// An object's process about to run (coop_around_process, outside the
// windows): a rider in the Dedede ride's pose has its action thread held
// while it stands on the head; anything else it does (or off the head) it
// does with Kirby's own model again, given back first. True: leave the
// process out this frame.
bool ride_process(uint8_t* rdram, const recomp_context* ctx, uint32_t proc, uint32_t gobj) {
    if (g.swapped || gobj == 0 || proc == 0 || g_model_set == nullptr || g_anim_set == nullptr) return false;
    int person = -1;
    for (int q = 0; q < kPlayers; q++) {
        if (g_ride[q].pose == gobj) person = q;
    }
    // A rider brought through a door, in the new room: it sits from its
    // first turn there (its walk out left undone, ride_through_idle).
    for (int q = 0; q < kPlayers && person < 0; q++) {
        Ride& r = g_ride[q];
        const int rp = ride_place(q);
        if (!r.through || r.carrier < 0 || rp < 0 || ride_gobj(rdram, rp) != gobj) continue;
        if (proc != word(rdram, kGameObjProcess + 4 * kSlotOf[rp]) || ride_byte(rdram, rp, kRidingWhat + 1) != 0) return false;
        if (rp != 0 && (g.k[rp].fresh_windows > 0 || held(rp) || g.k[rp].ret.active || scene_holds(rdram, rp))) return false;
        if (rp != 0) enter(rdram, rp, false);
        const uint32_t saved = word(rdram, kOmCurrentObj);
        word(rdram, kOmCurrentObj) = gobj;
        call(rdram, ctx, g_model_set, kRidePoseModel);
        call(rdram, ctx, g_anim_set, kRidePoseStand + 1, 0);
        call(rdram, ctx, g_anim_set, kRidePoseStand, 0);
        word(rdram, kOmCurrentObj) = saved;
        if (rp != 0) leave(rdram);
        r.pose = gobj;
        if (rp != 0) show_partner(rdram, rp, true);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: ride: player %c sits on player %c from the start of the room\n", 'A' + q, 'A' + r.carrier);
            fflush(stdout);
        }
        return true;
    }
    if (person < 0) return false;
    Ride& me = g_ride[person];
    const int p = ride_place(person);
    if (p < 0 || ride_gobj(rdram, p) != gobj) {
        me.pose = 0;
        return false;
    }
    if (proc != word(rdram, kGameObjProcess + 4 * kSlotOf[p])) return false;
    if (ride_byte(rdram, p, kRidingWhat + 1) != 0) {  // (riding Dedede or a helper: the game's model then)
        me.pose = 0;
        return false;
    }
    if (p != 0 && (held(p) || g.k[p].ret.active || scene_holds(rdram, p))) return false;  // (run_object holds it)
    const uint8_t action = static_cast<uint8_t>(ks_get(rdram, p, kKirbyAction, 1));
    const bool standing = ride_sits(action);
    if (me.carrier >= 0 && (standing || me.through)) {
        // Sitting, its thread held: the idle's per-frame handler, as the
        // idle's start would set it (a new room's rider never ran that start,
        // and the walk out's handler takes no buttons)
        if (standing) word(rdram, kHandlerOf + 4 * kSlotOf[p]) = kIdleHandler;
        return true;
    }
    if (p != 0) enter(rdram, p, false);
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = gobj;
    call(rdram, ctx, g_model_set, kKirbyModels[std::min<uint32_t>(byte_at(rdram, kKsMouth), 2)]);
    if (standing) {  // off the head, standing: standing anew (its thread waited on the pose's animation)
        word(rdram, kKsActionChange) = 0;
        byte_at(rdram, kKsPrevAction) = action;
        byte_at(rdram, kKirbyAction) = 1;
    }
    word(rdram, kOmCurrentObj) = saved;
    if (p != 0) leave(rdram);
    me.pose = 0;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: ride: player %c has its own model again (action %u)\n", 'A' + person, action);
        fflush(stdout);
    }
    return standing;
}

// The Kirby at `place` sits on a head in the Dedede ride's pose (scene_frame).
bool ride_seated(uint8_t* rdram, int place) {
    const int person = place_person(place);
    return person >= 0 && g_ride[person].carrier >= 0 && g_ride[person].pose != 0 && g_ride[person].pose == ride_gobj(rdram, place);
}

// The place the Kirby at `place` rides on; -1 if none (smooch).
int ride_under(int place) {
    const int person = place_person(place);
    return person >= 0 && g_ride[person].carrier >= 0 ? ride_place(g_ride[person].carrier) : -1;
}

}  // namespace

void halberd::coop_around_boarding(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t node) {
    if (!boards_another(rdram, node)) original(rdram, ctx);
}

void halberd::coop_bind_ride(recomp_func_t* model_set) {
    g_model_set = model_set;
}

// func_801529C0_ovl3: Kirby's collision commit, each frame in its turn
// (the actions' handlers, func_80153984_ovl3): a rider is put on its
// carrier's head, on the ground ("ride").
void halberd::coop_around_ground(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!settings().coop || !g_ride_on) return;
    const uint32_t cur = word(rdram, kOmCurrentObj);
    if (cur == 0 || word(rdram, cur + kGObjObjId) != 0 || word(rdram, kJobKind) != kKirbyJob) return;
    ride_turn(rdram, ctx);
    ride_float(rdram);
}

// ---------------------------------------------------------------- dedede
//
// The helpers that carry Kirby: King Dedede through 2-2's sixth area and
// 4-4's and 5-4's third (the area's kind 8, func_800F8560), Waddle Dee's
// minecart (4-2's second, kind 6), sled (5-1's third, kind 5) and log raft
// (3-2's fourth, kind 4). The game carries one Kirby; each partner's start
// made its own and stood invisible (Dedede) or ran beside the track (the
// vehicles, whose helper slots were the lead's). So only the lead is
// carried (a partner starts as plain Kirby, coop_around_area_kind) and
// every partner playing rides along, its object held by the lead (no
// falls, collisions or hits; enemies go for the lead) and hidden. While
// the lead gets on (Kirby's own move, actions 0x4B-0x4E: not a scene for
// the partners, scene_frame) the partners stay where they are, in play;
// once it sits each flies to its seat as a star (start_return, as a
// partner flies back) and sits from when the star lands, a joining one
// too; the stack is in the order they sat, each easing down a place when
// one below gets off:
//   - Dedede: coming in through the door, Kirby's MapIn ends in action
//     0x4B (func_8015882C_ovl3, then func_8022E58C_ovl19): helper 7 is a
//     Kirby hopping on, helper 8 Dedede running in, and Kirby's own object
//     becomes Dedede carrying Kirby (model 0x20069, D_800D6FB2 = 2: the
//     actions of ovl19_3.c, steered by gKirbyController) until the area's
//     end. The partners ride stacked on the carried Kirby (the lead's
//     model drawn again with only DObj 5 and its parts; those above it only place it, and
//     Dedede's others are drawn out of sight below, so what their lists set
//     up for Kirby's feet stays set), each 8 units behind the one below so
//     the stack leans back (as piggyback);
//   - the vehicles: Kirby gets on (0x4C log raft, 0x4D minecart, 0x4E sled:
//     func_80158924 / 80158C40 / 80158DB4_ovl3), then his own object
//     becomes the vehicle (models
//     0x20064-0x20066, D_800D6FB2 = 1: ovl19_2.c) with Waddle Dee in slot 1
//     and the riding Kirby in slot 2 (helpers 1 and 0); the partners ride
//     stacked on that Kirby's head (helper 0 drawn again for each, in its
//     pose), leaning back as on Dedede;
//   - a helper's scripted move in a level (helper.c claims Kirby at a node:
//     Dedede's launch platform in 3-3 and the like, actions 0x4F-0x51): the
//     partners fly onto the lead's head and ride along; a lead that rode on a
//     partner's head is first put at its feet (else it hangs there,
//     scripted, and the move never starts);
// always in the rider's colours and own light: the game's riding poses and
// animations. Everyone aboard steers (buttons ORed, the d-pad and stick of
// whoever pushes furthest, the lead first on a tie, START the lead's own);
// a swap of places trades only who plays which (with health and ability);
// the lead's pit or death is everyone's (the game's own); piggyback and
// health sharing stand down meanwhile. One leaving is just gone. A new
// room (the ride's end) brings everyone along as any does (respawn); a ride
// over without one (the lead down) flies each back to the lead.

namespace {

constexpr uint32_t kHelperMode = 0x800D6FB0;    // D_800D6FB0 (u16): the area's helper; D_800D6FB2 (u16): its actions
constexpr uint16_t kDededeActions = 2, kVehicleActions = 1;
constexpr uint16_t kDededeArea = 0x200;         // D_800D6FB0 in a Dedede area (func_8011C720)
constexpr uint32_t kAreaDedede = 8, kAreaVehicleFirst = 4, kAreaVehicleLast = 6;  // func_800F8560: the area's kind
constexpr uint32_t kDededeModel = 0x20069;      // Dedede carrying Kirby (func_80229100_ovl19)
constexpr uint32_t kKirbyModel = 0x20007;
constexpr uint32_t kHelperJob = 0x13;
constexpr uint32_t kGetOn = 0x4B;               // Kirby's action: Dedede comes for him (func_8015882C_ovl3)
constexpr uint32_t kGetOnLast = 0x4E;           // to 0x4E: onto the log raft, minecart, sled (func_80158924 / 80158C40 / 80158DB4_ovl3)
// Kirby's scripted moves with a helper in a level (helper.c claims him at a
// node: func_8021F0A4 / 80222038 / 80222CE0_ovl19), onto Dedede's launch
// platform (3-3's fourth area) and the like, to the next area.
constexpr uint32_t kHelperSceneFirst = 0x4F, kHelperSceneLast = 0x51;  // func_80159164 / 80159BA0 / 8015A144_ovl3
constexpr uint32_t kHelperWatched = 0x50;  // (of them) the one where Kirby stays in the room: 6-2's rock
constexpr uint32_t kSeatSlot = 2, kSeatHelper = 0;  // the vehicle's Kirby (func_80227690_ovl19)
// The vehicles (minecart, sled, log raft: func_80223200 / 802248C0 / 802260FC_ovl19).
constexpr uint32_t kVehicleModels[] = {0x20064, 0x20065, 0x20066};
constexpr int kCarriedKirby = 5;                // Dedede's Kirby, DObj 5 (the hammer is 23, D_800DFBD0[0][23])
constexpr uint32_t kDObjParent = 0x14, kDObjFlags = 0x54;  // flags: 1 its own list not drawn
constexpr float kStackStep = 25.0f;             // a rider above the Kirby below it
constexpr float kStackBack = 8.0f;              // and behind it, so a stack leans back (as piggyback's, kRideBack)
constexpr float kPartsAway = 100000.0f;         // how far below Dedede's parts are drawn for a rider (model units)
constexpr float kRiderBase = 50.0f;             // the carried Kirby above Dedede's feet, about
constexpr float kLevelEase = 0.25f;             // of the way to its place in the stack each frame
constexpr uint16_t kDirections = 0x0F00, kStartButton = 0x1000;
constexpr uint32_t kKsPending = 0x8012E7CC;     // gKirbyState.abilityState: the scripted move a helper set (byte)

struct Dedede {
    int mode = 0;                    // 2 Dedede carries the lead, 1 a vehicle; 0 none
    bool boarding = false;           // Dedede comes for the lead (action 0x4B), or launches it (0x4F): the partners on its head
    bool scene = false;              // boarding for a helper's scene (kHelperSceneFirst-Last), not Dedede's ride
    int lead_on = -1;                // the place the lead rode on (piggyback) last frame
    bool seats = false;              // the partners fly to their seats (the lead sits, or a helper's scene has it)
    bool aboard[kPlayers] = {};      // by place: a partner riding
    uint32_t gobj[kPlayers] = {};    // its object then
    int person[kPlayers] = {};       // and who plays it (trace)
    int order[kPlayers] = {};        // when it sat (the stack is in that order)
    int sat = 0;                     // (the count)
    float level[kPlayers] = {};      // its place in the stack, 1 on, as drawn (easing)
    Pad pad;                         // everyone aboard's controllers in one
    int steering = -1;               // whose d-pad and stick (trace)
} g_dedede;

bool dedede_aboard(int place) {
    return place > 0 && place < kPlayers && g_dedede.aboard[place] && !g.swapped;
}

// Two Kirbys on one helper's ride (the lead, or riding it): as one stack,
// what one eats (King Dedede takes food as he goes) all have at once
// ("share"; touching is off meanwhile).
bool dedede_together(int a, int b) {
    return g_dedede.mode != 0 && !g.swapped && (a == 0 || dedede_aboard(a)) && (b == 0 || dedede_aboard(b));
}

// The lead is carried by a helper (outside the windows): Dedede or a vehicle.
bool dedede_carries(uint8_t* rdram) {
    const uint16_t actions = half(rdram, kHelperMode + 2);
    return halberd::settings().coop && !g.swapped && level_played(rdram) &&
           word(rdram, kJobKind) == kKirbyJob && (actions == kDededeActions || actions == kVehicleActions);
}

const char* helper_name(int mode) {
    return mode == kDededeActions ? (g_dedede.boarding && g_dedede.scene ? "a helper" : "King Dedede") : "Waddle Dee's ride";
}

// The helper object `slot` is there, with the job, model and kind given.
bool helper_is(uint8_t* rdram, uint32_t slot, uint32_t gobj, uint32_t kind) {
    return word(rdram, kGObjOf + 4 * slot) == gobj && word(rdram, kJobKind + 4 * slot) == kHelperJob &&
           word(rdram, kFuncOf + 4 * slot) == kind && word(rdram, kModelIdOf + 4 * slot) == kKirbyModel;
}

int vehicle_of(uint32_t model) {
    for (int v = 0; v < static_cast<int>(std::size(kVehicleModels)); v++) {
        if (kVehicleModels[v] == model) return v;
    }
    return -1;
}

// A helper's object (job 0x13, ovl19's), made by the lead: it stays the
// lead's when places trade (swap_roles), so the area's ride (Waddle Dee's
// raft or sled, func_80228C44 / 802284EC_ovl19: slot 0's piece of path)
// waits for whoever leads, and nobody gets on alone as a partner.
bool helper_stays(uint8_t* rdram, uint32_t slot) {
    return slot > 0 && slot < kSlots && word(rdram, kJobKind + 4 * slot) == kHelperJob;
}

// A helper's own Kirby (Kirby's model: the one hopping into Waddle Dee's
// ride or onto King Dedede, the vehicle's rider) stands for the game's
// player: drawn in the lead's colours (player 1's own when it leads).
void helper_colours(uint8_t* rdram, uint32_t gobj) {
    if (g.swapped || gobj == 0) return;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (!helper_stays(rdram, slot) || word(rdram, kGObjOf + 4 * slot) != gobj || word(rdram, kModelIdOf + 4 * slot) != kKirbyModel) return;
    keeby_slot(rdram, slot, true, lead_person());
}

// Who gets on a helper's ride: the Kirby that walks up to it, in its own
// colours. The game's helpers wait for slot 0 on a node of the level's path;
// another player there (of a piggyback stack the one on the ground, not a
// lead on its head) leads from the next frame, and is claimed then. True:
// the helper waits this frame.
constexpr float kBoardsAfter = 40.0f;
bool boards_another(uint8_t* rdram, uint32_t node) {
    if (!halberd::settings().coop || g.swapped || !any_active() || g_dedede.mode != 0 || !level_played(rdram) ||
        word(rdram, kJobKind) != kKirbyJob || going_down(0) || g.k[0].ret.active || byte_at(rdram, kKsScripted) != 0) {
        return false;
    }
    auto there = [&](int i) { return word(rdram, kRailNodes[0] + 4 * kSlotOf[i]) == node; };
    auto on_ground = [&](int i) {  // the one a stack stands on
        for (int n = 0; n < kPlayers && i >= 0 && ride_under(i) >= 0; n++) i = ride_under(i);
        return i;
    };
    // Not one that only stands where it was set down (a room can start by
    // the ride, which is not ready then): it has to have come some way.
    static uint32_t helper = 0;
    static int last_frame = 0;
    static bool seen[kPlayers] = {};
    static float from[kPlayers][2] = {};
    if (const uint32_t now = word(rdram, kOmCurrentObj); now != helper || g.frames < last_frame) {
        helper = now;
        for (bool& b : seen) b = false;
    }
    last_frame = g.frames;
    bool came[kPlayers] = {};
    for (int i = 1; i < kPlayers; i++) {
        const int p = g.k[i].person;
        if (p < 0 || !playing(rdram, i) || g.k[i].ret.active || g.k[i].fresh_windows > 0) continue;
        const float x = word_float(rdram, kPosX + 4 * kSlotOf[i]), z = word_float(rdram, kPosZ + 4 * kSlotOf[i]);
        if (!std::exchange(seen[p], true)) from[p][0] = x, from[p][1] = z;
        came[i] = std::hypot(x - from[p][0], z - from[p][1]) > kBoardsAfter;
    }
    int by = there(0) ? on_ground(0) : -1;
    for (int i = 1; i < kPlayers && by < 0; i++) {
        if (playing(rdram, i) && there(i) && came[on_ground(i)]) by = on_ground(i);
    }
    if (by <= 0 || !playing(rdram, by) || held(by) || g.k[by].ret.active || g.k[by].fresh_windows > 0) return false;
    g.partner_boards = by;
    return true;
}

// The lead only stands and watches a helper at work (6-2: King Dedede
// breaks the rock in the way): nobody rides, the others play on.
bool lead_watches(uint8_t* rdram) {
    return halberd::settings().coop && !g.swapped && level_played(rdram) && word(rdram, kJobKind) == kKirbyJob &&
           word(rdram, kFuncOf) == kHelperWatched;
}

// The lead getting on a helper's ride: Kirby's own move ("Kirby gets on";
// Dedede's object is the lead's from when he runs in).
bool lead_boards(uint8_t* rdram) {
    const uint32_t action = word(rdram, kFuncOf), model = word(rdram, kModelIdOf);
    if (!halberd::settings().coop || g.swapped || !level_played(rdram) || word(rdram, kJobKind) != kKirbyJob) return false;
    if (action == kGetOn) return half(rdram, kHelperMode) == kDededeArea;
    return action > kGetOn && action <= kGetOnLast && model >= kKirbyModel && model <= kKirbyModel + 2;
}

// A rider's place in the stack, 1 on: in the order they sat.
int rider_rank(int i) {
    int n = 1;
    for_partners([&](int j) {
        if (j != i && g_dedede.aboard[j] && g_dedede.order[j] < g_dedede.order[i]) n++;
    });
    return n;
}

// The place a partner flying to its seat lands in: above those riding and
// those landing first.
int flight_rank(int i) {
    const Return& r = g.k[i].ret;
    int n = 1;
    for_partners([&](int j) {
        const Return& o = g.k[j].ret;
        const int left = o.frames - o.frame, mine = r.frames - r.frame;
        if (j != i && (g_dedede.aboard[j] || (o.active && o.seat && (left < mine || (left == mine && j < i))))) n++;
    });
    return n;
}

// Everyone aboard's controllers as one (the game's auto-repeat, as update_pads).
void dedede_steer() {
    Dedede& d = g_dedede;
    uint16_t buttons = 0;
    int by = -1;
    float most = 0.0f;
    auto add = [&](int person) {
        if (person < 0 || person >= kPlayers) return;
        const Pad& p = g.people[person].pad;
        buttons |= p.held & ~(kDirections | kStartButton);
        const float push = std::max(std::hypot(static_cast<float>(p.x), static_cast<float>(p.y)), (p.held & kDirections) != 0 ? 80.0f : 0.0f);
        if (push > most) {
            most = push;
            by = person;
        }
    };
    add(lead_person());
    for_partners([&](int i) {
        if (d.aboard[i]) add(g.k[i].person);
    });
    buttons |= g.people[lead_person()].pad.held & kStartButton;
    Pad& c = d.pad;
    c.x = c.y = 0;
    if (by >= 0) {
        buttons |= g.people[by].pad.held & kDirections;
        c.x = g.people[by].pad.x;
        c.y = g.people[by].pad.y;
    }
    c.pressed = buttons & ~c.held;
    c.released = c.held & ~buttons;
    if (buttons != c.held) {
        c.held_long = c.pressed;
        c.repeat = 15;
    } else if (--c.repeat > 0) {
        c.held_long = 0;
    } else {
        c.held_long = buttons;
        c.repeat = 4;
    }
    c.held = buttons;
    if (by != d.steering && by >= 0 && d.mode != 0 && g_trace) {
        fprintf(stdout, "[halberd] co-op trace: dedede: player %d steers\n", by + 1);
        fflush(stdout);
    }
    if (by >= 0) d.steering = by;
}

// Where rider `n` (1 on) is drawn from the Kirby it rides on: a Kirby up
// and a little back (the way the lead's model faces) each.
void rider_offset(uint8_t* rdram, float n, float out[3]) {
    const uint32_t root = word(rdram, word(rdram, kGObjOf) + kGObjDObj);
    const float yaw = root != 0 ? word_float(rdram, root + kDObjAngleY) : 0.0f;
    out[0] = -std::sin(yaw) * kStackBack * n;
    out[1] = kStackStep * n;
    out[2] = -std::cos(yaw) * kStackBack * n;
}

// Where the stack stands: the vehicle's Kirby, the Kirby Dedede carries,
// or (a helper's scene) the lead.
bool stack_foot(uint8_t* rdram, float out[3]) {
    const Dedede& d = g_dedede;
    if (d.mode == 0) return false;
    for (int k = 0; k < 3; k++) out[k] = word_float(rdram, kPosOf[k]);
    const uint32_t seat = word(rdram, kGObjOf + 4 * kSeatSlot);
    const uint32_t root = d.mode == kVehicleActions && helper_is(rdram, kSeatSlot, seat, kSeatHelper) ? word(rdram, seat + kGObjDObj) : 0;
    if (root != 0 && halberd::game_ram(root)) {
        for (uint32_t k = 0; k < 3; k++) out[k] = word_float(rdram, root + kDObjPosX + 4 * k);
    } else if (!d.boarding) {
        out[1] += kRiderBase;
    }
    return std::isfinite(out[0] + out[1] + out[2]);
}

// Where partner i's seat is now (flying there: start_return), if it is to
// have one.
bool dedede_seat_at(uint8_t* rdram, int i, float out[3]) {
    float foot[3], at[3];
    if (!g_dedede.seats || g.swapped || i <= 0 || i >= kPlayers || !playing(rdram, i) || !stack_foot(rdram, foot)) return false;
    rider_offset(rdram, static_cast<float>(flight_rank(i)), at);
    for (int k = 0; k < 3; k++) out[k] = foot[k] + at[k];
    return true;
}

// Its star landed there: it rides.
void dedede_seated(int i) {
    Dedede& d = g_dedede;
    Kirby& k = g.k[i];
    d.aboard[i] = true;
    d.gobj[i] = k.gobj;
    d.person[i] = k.person;
    d.order[i] = ++d.sat;
    d.level[i] = static_cast<float>(rider_rank(i));
    k.fresh_windows = 0;
    fprintf(stdout, "[halberd] co-op: player %d rides %s\n", k.person + 1, helper_name(d.mode));
    fflush(stdout);
}

// Once a frame (coop_frame, after the scenes): who rides, where each is.
void update_dedede(uint8_t* rdram, const recomp_context* ctx) {
    Dedede& d = g_dedede;
    const uint16_t actions = half(rdram, kHelperMode + 2);
    const uint32_t model = word(rdram, kModelIdOf);
    const bool free = !going_down(0) && halberd::settings().coop && !g.swapped && level_played(rdram) &&
                      word(rdram, kJobKind) == kKirbyJob;
    const uint32_t action = word(rdram, kFuncOf);
    const bool boarding = free && ((half(rdram, kHelperMode) == kDededeArea && action == kGetOn) ||
                                   (action >= kHelperSceneFirst && action <= kHelperSceneLast && action != kHelperWatched));
    // A helper claims the lead (helper.c: gKirbyState.unk17 and the move
    // to make) while it rode on a partner's head: it hangs there, scripted,
    // and never starts the move (3-3's launch platform; Waddle Dee's raft and
    // sled, the move started only on the ground, plydemo.c's
    // set_kirby_action_1(abilityState, 0x1C), a softlock). Down to the
    // partner's feet, on the ground, it gets on as it would from there.
    const int under = ride_under(0);
    if (under > 0) d.lead_on = under;
    const uint8_t pending = byte_at(rdram, kKsPending);
    if (free && under < 0 && d.lead_on > 0 && byte_at(rdram, kKsScripted) != 0 &&
        ((pending >= kHelperSceneFirst && pending <= kHelperSceneLast) || (pending > kGetOn && pending <= kGetOnLast)) &&
        alive(rdram, d.lead_on)) {
        const float dy = word_float(rdram, kPosY + 4 * kSlotOf[d.lead_on]) - word_float(rdram, kPosY);
        if (std::isfinite(dy) && dy < -1.0f) {
            for (uint32_t a : {kPosY, kCurPosY}) word(rdram, a) = float_bits(word_float(rdram, a) + dy);
            for (uint32_t off : {0x08u, 0x2Cu, 0x44u, 0x48u}) {
                word(rdram, kPositionState + off) = float_bits(word_float(rdram, kPositionState + off) + dy);
            }
            for (uint32_t a : kVelocities) word(rdram, a) = 0;
            word(rdram, kOnGround) = 1;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: dedede: the lead down off player %d's head (%.1f) for move 0x%X\n",
                        g.k[d.lead_on].person + 1, dy, pending);
                fflush(stdout);
            }
        }
        d.lead_on = -1;
    }
    if (under < 0 && byte_at(rdram, kKsScripted) == 0) d.lead_on = -1;
    int mode = 0;
    if (free && dedede_carries(rdram) && !lead_in_scene(rdram)) {
        if (actions == kDededeActions && model == kDededeModel) mode = kDededeActions;
        if (actions == kVehicleActions && vehicle_of(model) >= 0) mode = kVehicleActions;
    }
    if (boarding) mode = kDededeActions;
    const char* was = helper_name(d.mode);
    const bool changed = mode != d.mode || boarding != d.boarding;
    d.boarding = boarding;
    d.scene = boarding && action >= kHelperSceneFirst && action <= kHelperSceneLast;
    if (changed) {
        fprintf(stdout, "[halberd] co-op: %s %s\n", mode != 0 ? helper_name(mode) : was,
                boarding ? "comes for the lead" : mode != 0 ? "carries the lead" : "carries no one");
        fflush(stdout);
    }
    d.mode = mode;
    // Seats once the lead sits (Dedede coming for it: not yet), or a helper's scene has it.
    d.seats = mode != 0 && !(boarding && !d.scene);
    if (mode != 0) {
        for (int p = 0; p < kPlayers; p++) {
            if (in_ride(p)) ride_end(place_person(p), helper_name(mode));
        }
        g_ride_on = false;  // no piggyback meanwhile ("ride")
        g.share.frames = 0;
    }
    for_partners([&](int i) {
        Kirby& k = g.k[i];
        const uint32_t slot = kSlotOf[i];
        // after its first frame (its start ran: kFreshWindows less some), and out of its own door
        const bool can = d.seats && playing(rdram, i) && !held(i) && !k.globals.empty() && k.fresh_windows < 30 &&
                         !(is_scene_action(word(rdram, kFuncOf + 4 * slot)) && !d.aboard[i]);
        if (d.aboard[i] && (!can || k.gobj != d.gobj[i])) {
            d.aboard[i] = false;
            if (playing(rdram, i) && k.gobj == d.gobj[i] && !k.ret.active) start_return(rdram, ctx, i);  // back to the lead as a star
            fprintf(stdout, "[halberd] co-op: player %d gets off %s\n", d.person[i] + 1, was);
            fflush(stdout);
        }
        if (can && !d.aboard[i]) {
            Return& r = k.ret;
            float to[3];
            if (!r.active) {
                start_flight(rdram, ctx, i, 0, false, nullptr, nullptr, true);  // to its seat as a star
            } else if (!r.seat && r.to == 0) {  // on its way back to the lead: to its seat, from where it is
                r.seat = true;
                if (dedede_seat_at(rdram, i, to)) {
                    float d2 = 0.0f;
                    for (int c = 0; c < 3; c++) {
                        r.from[c] = word_float(rdram, kPosOf[c] + 4 * slot);
                        d2 += (to[c] - r.from[c]) * (to[c] - r.from[c]);
                    }
                    r.frame = 0;
                    r.frames = std::isfinite(d2) ? std::clamp(static_cast<int>(std::sqrt(d2) / 15.0f), 12, 40) : 12;
                }
            }
        }
        if (!d.aboard[i]) return;
        // Held by the lead (its own idea of it too), placed where it is drawn.
        d.level[i] += (static_cast<float>(rider_rank(i)) - d.level[i]) * kLevelEase;
        for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, 0, slot);
        for (uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
        set_bytes(rdram, i, kPositionState, kPositionStateSize, kPositionState);
        float foot[3], at[3];
        if (stack_foot(rdram, foot)) {
            rider_offset(rdram, d.level[i], at);
            for (int c = 0; c < 3; c++) {
                for (uint32_t a : {kPosOf[c], kPosOf[c] + (kCurPosX - kPosX)}) word(rdram, a + 4 * slot) = float_bits(foot[c] + at[c]);
            }
        }
        show_partner(rdram, i, false);
        k.stacked = false;
        if (k.person >= 0) g.people[k.person].step = 0.0f;
        k.offscreen_frames = k.far_frames = 0;
    });
    dedede_steer();
}

// Before the lead's update and processes (run_object): its controller is
// everyone aboard's.
void dedede_pad(uint8_t* rdram) {
    bool any = false;
    for_partners([&](int i) { any = any || g_dedede.aboard[i]; });
    if (g_dedede.mode != 0 && !g_dedede.boarding && any) write_pad(rdram, kKirbyController, g_dedede.pad);
}

// swap_roles while a helper carries the lead: the people trade places, with
// their health and ability; the objects stay.
bool dedede_swap(uint8_t* rdram, int i) {
    if (g_dedede.mode == 0 || !(dedede_carries(rdram) || g_dedede.boarding)) return false;
    std::swap(g.k[0].person, g.k[i].person);
    for (uint32_t a : {kKirbyHp, kKirbyHp + 4, kHudOwn[0], kHudOwn[1]}) {
        const uint32_t lead = word(rdram, a);
        word(rdram, a) = get_word(i, a);
        set_word(i, a, lead);
    }
    std::swap(g.k[0].hp_seen, g.k[i].hp_seen);
    g_dedede.person[i] = g.k[i].person;
    for (const uint32_t slot : {0u, kSlotOf[i]}) {  // player 1's own colours again (keeby_slot recolours the others)
        const int person = slot == 0 ? lead_person() : g.k[i].person;
        uint32_t& model = word(rdram, kModelOf + 4 * slot);
        if (person == 0 && is_copy(model) && g.slot_model[slot] != 0) model = g.slot_model[slot];
    }
    halberd::input_set_lead(lead_person());
    fprintf(stdout, "[halberd] co-op: on %s, player %d leads\n", helper_name(g_dedede.mode), lead_person() + 1);
    fflush(stdout);
    return true;
}

// `gobj` drawn again for each rider (`draw`, its slot's model), moved by
// rider_offset, in the rider's colours and light.
void draw_riders(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot) {
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (root == 0 || !halberd::game_ram(root)) return;
    uint32_t pos[3];
    for (uint32_t k = 0; k < 3; k++) pos[k] = word(rdram, root + kDObjPosX + 4 * k);
    for_partners([&](int i) {
        if (!g_dedede.aboard[i]) return;
        float at[3];
        rider_offset(rdram, g_dedede.level[i], at);
        for (uint32_t k = 0; k < 3; k++) {
            float p;
            std::memcpy(&p, &pos[k], sizeof(p));
            word(rdram, root + kDObjPosX + 4 * k) = float_bits(p + at[k]);
        }
        swap_region(rdram, i, kLight, kLightSize);  // its own light
        draw_copy(rdram, ctx, draw, gobj, slot, std::max(0, g.k[i].person), 0.0f, 0.0f);
        swap_region(rdram, i, kLight, kLightSize);
    });
    for (uint32_t k = 0; k < 3; k++) word(rdram, root + kDObjPosX + 4 * k) = pos[k];
}

// The ride's end (4-4, 5-4): Dedede throws the Kirby he carries into the next
// room, a helper of its own (func_8022E224_ovl19). The riders follow it
// one after another, each where it was kThrowGap frames before the one in front.
constexpr uint32_t kThrownSlot = 1, kThrownHelper = 9;
constexpr int kThrowGap = 2, kThrowMost = kThrowGap * kPlayers;
struct Throw {
    uint32_t gobj = 0;
    int last = -1, count = 0;  // the frame seen last, how many so far
    float at[kThrowMost][3] = {};
} g_throw;

void draw_thrown(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj) {
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (root == 0 || !halberd::game_ram(root)) return;
    Throw& t = g_throw;
    if (t.gobj != gobj || g.frames < t.last || g.frames > t.last + 10) t = {gobj, -1, 0, {}};
    float now[3];
    for (uint32_t k = 0; k < 3; k++) now[k] = word_float(rdram, root + kDObjPosX + 4 * k);
    if (t.last != g.frames) {
        t.last = g.frames;
        std::copy(now, now + 3, t.at[t.count++ % kThrowMost]);
    }
    for_partners([&](int i) {
        const int back = kThrowGap * rider_rank(i);
        if (!g_dedede.aboard[i] || back >= t.count || back >= kThrowMost) return;
        const float* at = t.at[(t.count - 1 - back) % kThrowMost];
        for (uint32_t k = 0; k < 3; k++) word(rdram, root + kDObjPosX + 4 * k) = float_bits(at[k]);
        swap_region(rdram, i, kLight, kLightSize);  // its own light
        draw_copy(rdram, ctx, draw, gobj, kThrownSlot, std::max(0, g.k[i].person), 0.0f, 0.0f);
        swap_region(rdram, i, kLight, kLightSize);
    });
    for (uint32_t k = 0; k < 3; k++) word(rdram, root + kDObjPosX + 4 * k) = float_bits(now[k]);
}

// After a Kirby's draw (coop_around_draw): the riders. The lead's model
// (Dedede's carried Kirby alone; the lead itself in a helper's scene), a
// vehicle's Kirby.
void dedede_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj) {
    const Dedede& d = g_dedede;
    bool any = false;
    for_partners([&](int i) { any = any || d.aboard[i]; });
    if (d.mode == 0 || g.swapped || gobj == 0 || !any) return;
    if (gobj != word(rdram, kGObjOf)) {
        if (d.mode == kVehicleActions && helper_is(rdram, kSeatSlot, gobj, kSeatHelper)) draw_riders(rdram, ctx, draw, gobj, kSeatSlot);
        if (d.mode == kDededeActions && helper_is(rdram, kThrownSlot, gobj, kThrownHelper)) draw_thrown(rdram, ctx, draw, gobj);
        return;
    }
    const uint32_t model = word(rdram, kModelIdOf);
    if (d.mode == kVehicleActions) return;
    if (model >= kKirbyModel && model <= kKirbyModel + 2) {  // a helper's scene: the lead walks, the others on its head
        draw_riders(rdram, ctx, draw, gobj, 0);
        return;
    }
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (model != kDededeModel || root == 0 || !halberd::game_ram(root)) return;
    if (helper_is(rdram, kThrownSlot, word(rdram, kGObjOf + 4 * kThrownSlot), kThrownHelper)) return;  // thrown: no longer on him
    uint32_t parts[kPoseDObjs];
    const int n = pose_parts(rdram, root, parts);
    if (n <= kCarriedKirby) return;
    const uint32_t kirby = parts[kCarriedKirby];
    auto under = [&](uint32_t part, uint32_t top) {  // part is top or hangs from it
        for (int k = 0; k < 64 && (part >> 24) == 0x80; k++) {
            if (part == top) return true;
            part = word(rdram, part + kDObjParent);
        }
        return false;
    };
    // Those above it only place it (their lists left out); Dedede's others
    // are drawn far below, out of sight, so what their lists set up for
    // Kirby's (his feet's colour) stays set.
    uint8_t flags[kPoseDObjs];
    uint32_t ys[kPoseDObjs];
    for (int k = 0; k < n; k++) {
        uint8_t& f = byte_at(rdram, parts[k] + kDObjFlags);
        flags[k] = f;
        ys[k] = word(rdram, parts[k] + kDObjPosY);
        if (under(parts[k], kirby)) continue;
        if (under(kirby, parts[k])) {
            f |= 1;
        } else {
            word(rdram, parts[k] + kDObjPosY) = float_bits(word_float(rdram, parts[k] + kDObjPosY) - kPartsAway);
        }
    }
    draw_riders(rdram, ctx, draw, gobj, 0);
    for (int k = 0; k < n; k++) {
        byte_at(rdram, parts[k] + kDObjFlags) = flags[k];
        word(rdram, parts[k] + kDObjPosY) = ys[k];
    }
}

}  // namespace

// func_800F8560: the area's kind. In a partner's start (func_8011C720) a
// helper's area (Dedede, Waddle Dee's vehicles) is a plain one: only the
// lead is carried ("dedede").
void halberd::coop_around_area_kind(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const uint32_t kind = static_cast<uint32_t>(ctx->r2) & 0xFFFF;
    if (settings().coop && g.swapped && (kind == kAreaDedede || (kind >= kAreaVehicleFirst && kind <= kAreaVehicleLast))) ctx->r2 = 0;
}

// change_kirby_hp(delta): the lead's health. While a helper carries the
// lead (Dedede, Waddle Dee's vehicles), a hit costs every Kirby aboard
// as much, once. One left with none goes down and the ride goes on; if
// that is the lead, a rider with health left takes the lead's place first
// (dedede_swap), so the game's own death comes only when nobody has any.
void halberd::coop_around_change_hp(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const float delta = ctx->f12.fl;
    if (settings().coop && delta > 0.0f && !goal_room(rdram)) g.k[g.swapped ? g.in : 0].meal = delta;  // ("share")
    constexpr uint32_t kKsCandyHit = 0x8012E828;  // gKirbyState.unk68: 3, the hit is given back (gKirbyHp += 1 first)
    bool any = false;
    for_partners([&](int i) { any = any || g_dedede.aboard[i]; });
    if (!settings().coop || g.swapped || !(delta < 0.0f) || !any || g_dedede.boarding || !dedede_carries(rdram) || half(rdram, kKsCandyHit) == 3) {
        original(rdram, ctx);
        return;
    }
    if (health(rdram, 0) + delta <= 0.0f) {  // the lead's last health: the healthiest rider leads on
        int best = 0;
        for_partners([&](int i) {
            if (g_dedede.aboard[i] && health(rdram, i) + delta > 0.0f && (best == 0 || health(rdram, i) > health(rdram, best))) best = i;
        });
        if (best != 0) swap_roles(rdram, best);
    }
    original(rdram, ctx);
    if (!(health(rdram, 0) > 0.0f)) return;  // (nobody had health left: the game's own death, everyone's)
    for_partners([&](int i) {
        if (!g_dedede.aboard[i] || !playing(rdram, i)) return;
        const float hp = std::max(0.0f, health(rdram, i) + delta);
        set_partner_health(i, hp);
        g.k[i].hp_seen = hp;  // (no meal)
        fprintf(stdout, "[halberd] co-op: player %d is hit on %s, health %.0f\n", g.k[i].person + 1, helper_name(g_dedede.mode), hp);
        fflush(stdout);
        if (hp <= 0.0f && !going_down(i)) begin_down(rdram, ctx, i, word(rdram, kGObjOf + 4 * kSlotOf[i]), false);
    });
    g.k[0].hp_seen = health(rdram, 0);
}
