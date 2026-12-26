// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, a mod of HALBERD's (experimental), written in C++ and compiled into
// the program (src/native_mods.hpp). Up to three more Kirbys for controllers
// 2-4, drawn in the game's own colours for its minigames' four Kirbys (player
// 2 yellow as Keeby, player 3 green, player 4 blue): START in a level drops
// in, holding START for two seconds drops out, and each Kirby has its own
// health. As in Kirby's Return to Dream Land, the camera stays with player 1
// and a partner off screen for a second is brought back to them; a pit costs
// a partner one health and brings them back; a new room brings them along.
// The game's own HUD is split between the players (health pips in each
// player's colour, the ability box in a row for each of two, a quadrant for
// each of three or four).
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
//     (object_arrays.inc), and the two GObjs trade objIds;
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
#include <deque>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <utility>
#include <thread>
#include <unordered_map>
#include <vector>

#include "halberd.hpp"
#include "kirby_draw.hpp"
#include "native_mods.hpp"
#include "rom_files.hpp"
#include "same_math.hpp"
#include "online_sync.hpp"
#include "settings.hpp"
#include "sound_packs.hpp"
#include "visitors.hpp"

namespace {

using namespace halberd::kirby_draw;

struct ObjectArray {
    uint32_t address;
    uint32_t element;  // bytes per slot: 1, 2, 4 or 16
};
#include "object_arrays.inc"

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
    {0x800D7058, 0x18},   // the light of the place on the path where Kirby is (func_80120E74): the room's is player 1's
    {0x800D7B98, 0x6},    // and its colour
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
constexpr uint32_t kRecordOf = 0x800E1B50;  // D_800E1B50, per slot: an enemy's or a star's record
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
constexpr uint32_t kGoalAimed = 0x800E98E0, kGoalJumped = 0x800E9AA0;  // D_800E98E0, D_800E9AA0: its player stopped it turning (step 1), let it jump (2)
constexpr int kGoalPatience = 180;            // and after these, one that has not jumped does so by itself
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
constexpr uint32_t kModelOf = 0x800DF4D0;  // gSegment4StartArray: per slot, its model
constexpr uint32_t kModelSpecOf = 0x800E02D0;  // D_800E02D0, per slot: the model func_800A9864 set

// The parts, in order (each uses the ones before).
#include "state.inc"
#include "hud.inc"
#include "return.inc"
#include "together.inc"
#include "react.inc"
#include "enemies.inc"
#include "things.inc"
#include "others.inc"
#include "steps.inc"
#include "goal.inc"
#include "scenes.inc"
#include "spots.inc"
#include "rides.inc"
#include "shows.inc"
#include "puffs.inc"
#include "blocks.inc"

// ---------------------------------------------------------------- the mod

constexpr const char* kId = "halberd_co_op";

void read_options(uint8_t*) {
    static uint32_t seen = ~0u;
    static halberd::online::Rules own{}, used{};
    const uint32_t now = halberd::mods_changes();
    const bool changed = now != seen;
    if (changed) {
        seen = now;
        const Options d;
        auto percent = [](const char* option, int otherwise) {
            return static_cast<uint16_t>(std::clamp(std::lround(halberd::mod_number(kId, option, otherwise)), 0l, 400l));
        };
        auto flag = [](const char* option, bool otherwise) { return static_cast<uint16_t>(halberd::mod_flag(kId, option, otherwise) ? 1 : 0); };
        auto choice = [](const char* option, uint32_t otherwise) { return static_cast<uint16_t>(halberd::mod_choice(kId, option, otherwise)); };
        g_options.on = halberd::included_mod_on(kId);
        own = {flag("deaths_use_lives", d.deaths_use_lives), choice("boss_battles", d.boss_battles), flag("leave_on_unplug", d.leave_on_unplug),
               flag("friendly_fire", d.friendly_fire),       choice("swallow_damage", d.swallow_damage), choice("swallow_steals", d.swallow_steals),
               percent("boss_health", d.boss_health),        percent("flight_exhaustion", d.flight_exhaustion), choice("hud_layout", d.side_by_side)};
    }
    // Test aid: HALBERD_COOP_TEST_RULES=<updates>: Friendly Fire turned over that often here.
    static const int often = std::getenv("HALBERD_COOP_TEST_RULES") != nullptr ? std::atoi(std::getenv("HALBERD_COOP_TEST_RULES")) : 0;
    if (static int n = 0; often > 0 && ++n % often == 0) own[3] ^= 1;
    // (Online the host's are everyone's, from the same update on.)
    const halberd::online::Rules rules = halberd::online::session_rules(own);
    static uint32_t updates = 0;
    updates++;
    if (!changed && rules == used) return;
    used = rules;
    g_options.deaths_use_lives = rules[0] != 0;
    g_options.boss_battles = std::min<uint32_t>(rules[1], Options::kRevive);
    g_options.leave_on_unplug = rules[2] != 0;
    g_options.friendly_fire = rules[3] != 0;
    g_options.swallow_damage = std::min<uint32_t>(rules[4], Options::kAllHealth);
    g_options.swallow_steals = rules[5] & (Options::kStealHealth | Options::kStealPower);
    g_options.boss_health = std::min<int>(rules[6], 400);
    g_options.flight_exhaustion = std::min<int>(rules[7], 400);
    g_options.side_by_side = rules[8] != 0;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: options at update %u: friendly fire %d, swallow %u/%u, boss health %d\n", updates, g_options.friendly_fire, g_options.swallow_damage,
                g_options.swallow_steals, g_options.boss_health);
        fflush(stdout);
    }
}

void bind(const std::function<recomp_func_t*(uint32_t vram)>& game_function) {
    const std::pair<recomp_func_t*&, uint32_t> functions[] = {
        {g_request_track_general, 0x800AEC08},
        {g_despawn, 0x800B1900},
        {g_kirby_guarded, 0x801103C4},
        {g_hud_picture, 0x800A8BAC},
        {g_draw_pip, 0x800BD0E8},
        {g_change_hp, 0x800BBFE0},
        {g_rect_colour, 0x800A5744},
        {g_spawn_rect, 0x800A5A14},
        {g_free_shadow, 0x800FF1CC},
        {g_play_music, 0x800A75B0},
        {g_bgm_volume, 0x80020998},
        {g_puff, 0x800FD754},
        {g_effect, 0x800A8234},
        {g_effect_end, 0x800A22D4},
        {g_puff_make, 0x800A19EC},
        {g_puff_placed, 0x800A0558},
        {g_block_break, 0x8011BB98},
        {g_block_crack, 0x8011BD30},
        {g_part_place, 0x800A4794},
        {g_play_sound, 0x800A7678},
        {g_sleep, 0x8000B6BC},
        {g_overlap, 0x8010FC30},
        {g_hurt, 0x801105E8},
        {g_dump_star, 0x801BBFE4},
        {g_assign_process, 0x800B1EC8},
        {g_anim_set, 0x800A9F98},
        {g_anim_step, 0x8000E324},
        {g_combine, 0x8011E1E8},
        {g_set_model, 0x800A9864},
        {g_mix_star, 0x801BC27C},
        {g_let_go, 0x8016BD24},
        {g_path_move, 0x800F98EC},
        {g_path_point, 0x800F9020},
        {g_wall_hit, 0x80103AA0},
        {g_anim_speed, 0x800AED80},
        {g_block_make, 0x801AE7E0},
        {g_effect_at, 0x800A7F74},
        {g_path_between, 0x800F951C},
        {g_shot_add, 0x801117BC},
        {g_shot_place, 0x80111C4C},
        {g_warp_hit, 0x80104AB4},
        {g_model_set, 0x800A9760},
        {g_seqp_new, 0x800296C0},
        {g_seqp_bank, 0x8002CEC0},
        {g_rom_read, 0x8001E724},
        {g_cseq_new, 0x80025B74},
        {g_seqp_seq, 0x8002CD60},
        {g_seqp_play, 0x8002D0A0},
        {g_seqp_stop, 0x8002D180},
        {g_seqp_vol, 0x8002CF00},
        {g_seqp_priority, 0x800232B0},
        {g_voice_vol, 0x8002D250},
        {g_spawn_thing, 0x800FC9C0},
        {g_add_stars, 0x800BC240},
        {g_save_shard, 0x800B9CB4},
        {g_has_shard, 0x800B9DF8},
    };
    for (const auto& [f, vram] : functions) f = game_function(vram);
    halberd::visitors::set_info(other_info, others_stacked);
    set_party({[] { return g_options.on; }, any_active, [](uint8_t* rdram, uint32_t* slots, int* players) {
                   int n = 0;
                   slots[n] = 0, players[n++] = lead_person();
                   for (int i = 1; i < kPlayers; i++) {
                       if (playing(rdram, i)) slots[n] = kSlotOf[i], players[n++] = std::max(0, g.k[i].person);
                   }
                   return n;
               }});
}

const halberd::AddNativeMod g_mod{{
    .id = kId,
    .wraps = {
        {"func_800F61A0", around_level_frame},
        {"func_800A2CE4", around_new_game},
        {"func_800A34C8", around_battles},  // the Boss Battles
        {"omGUpdateObj", around_update},
        {"omGDispatchProc", around_process},
        {"func_801105E8", around_hurt},
        {"func_80111574", around_body},
        {"func_801117BC", around_shot},
        {"func_801ADE10_ovl7", around_ice},  // a frozen enemy's block, and a Kirby's
        {"func_80111A04", around_effect},
        {"func_80123354", around_draw},
        {"func_801F2964_ovl10", around_draw},  // (Kirby in the goal room's game)
        {"func_80228C44_ovl19", around_boarding<10>},  // Waddle Dee's log raft
        {"func_802284EC_ovl19", around_boarding<5>},  // his sled
        {"func_8021F0A4_ovl19", around_boarding<10>},  // a helper's scene: 3-3's launch platform
        {"func_80222038_ovl19", around_boarding<6>},
        {"func_80222CE0_ovl19", around_boarding<5>},
        {"draw_hp_segment", around_hud_pip},
        {"func_800BDAA8", around_hud_power},
        {"func_800BDD08", around_hud},  // the HUD's tick
        {"func_800BD6E0", around_hud_tick},  // the HUD's health tick
        {"func_8011D40C", around_lost},
        {"func_801212A4", around_crush},  // Kirby squeezed between two walls
        {"func_80176490_ovl3", around_death},  // Kirby's death in a level
        {"func_801DC460_ovl17", around_death},  // and in the last boss's fight
        {"func_801E0A74_ovl17", around_last_boss_made},
        {"func_801DC98C_ovl17", around_last_boss_camera},
        {"func_801DBA8C_ovl17", around_last_boss_tick},  // Kirby's frame there
        {"func_800FBA98", around_camera},  // a level's camera
        {"func_800FA438", around_camera_node},  // its settings, from the path
        {"func_800FA5C0", around_camera_focus},
        {"func_800FA92C", around_camera_limits},  // the camera's eye and look-at point
        {"func_80156050_ovl3", around_door},  // Kirby going into a door
        {"func_8011E438", around_crystal_pose},  // a boss's crystal taken: the pose
        {"func_800F9438", around_door_target},  // where the door on Kirby's path leads
        {"func_800BC1FC", around_boss_health},  // a boss's health bar starts
        {"func_801DDBA4_ovl11", around_small_tree_hit},  // hits on Whispy Woods' small trees
        {"func_801F0050_ovl10", around_goal_game},  // the goal room's game
        {"func_800AF27C", around_anim_wait},
        {"func_800A9864", around_model_set},   // an object's model, and its animations (Online: "shows")
        {"func_800A9760", around_model_set},
        {"func_800A8EC0", around_model_set},
        {"func_800A9088", around_model_set},
        {"func_800AF9B8", around_model_drawn},
        {"omGDeleteObj", around_object_gone},
        {"func_800F8078", around_entrance},
        {"func_800A8358", around_pool_take},
        {"func_801DBBCC_ovl16", around_element_hit},
        {"func_801E073C_ovl17", around_zero_hit},
        {"func_800A8D64", around_model_let_go},
        {"func_800AA78C", around_blend},
        {"func_800A19EC", around_puff_made},  // particles (Online: "puffs")
        {"func_800A2080", around_puff_stopped},
        {"func_8009B550", around_places_made},
        {"func_8011BABC", around_block_gone},  // blocks and walls that break (Online: "blocks")
        {"func_8011BB98", around_block_gone},
        {"func_8011BD30", around_block_cracks},
        {"func_8011BA10", around_block_fell},
        {"func_800A9F98", around_set_anim},
        {"func_800AA0C4", around_set_anim},
        {"request_track_general", around_request_track},
        {"func_801F0EC8_ovl10", around_goal_hit},  // the goal game's prize under a Kirby
        {"ohSleep", around_sleep},
        {"HS64_AObjPop", around_pool_pop},  // (larger pools for more Kirbys)
        {"HS64_DObjPop", around_pool_pop},
        {"HS64_MObjPop", around_pool_pop},
        {"HS64_OMMtxPop", around_pool_pop},
        {"HS64_GObjProcessPop", around_pool_pop},
        {"HS64_GObjThreadPop", around_pool_pop},
        {"HS64_GetGObjThreadStack", around_pool_pop},
        {"HS64_omInit", around_om_init},
        {"gtlResetHeap", around_heap_reset},
        {"gtlCheckBuffers", around_heap_check},
        {"func_8011DA34", around_down_skip},
        {"func_800A7EB4", around_down_skip},
        {"auFunc80020C88", around_down_skip},
        {"func_80176398_ovl3", around_down_skip},
        {"func_800BB498", around_down_skip},
        {"func_800BB468", around_down_skip},
        {"auSetBGMVolume", around_bgm_volume},
        {"play_music", around_play_music},  // (a down's death music, "music")
        {"alAudioFrame", around_audio_frame},
        {"func_8002901C", around_seq_handler},  // a sequence player's event handler
        {"n_alEnvmixerPull", around_voice_pull},
        {"alCSPSetVol", around_seq_volume},
        {"curObjSleepForever", around_sleep_forever},
        {"func_800B1E08", around_hold_process},  // an object's process held or let go (by its slot)
        {"assign_new_process_entry", around_new_process},  // what an object does starts over (Online: "in step")
        {"utilFuncTableJump", around_table_jump},
        {"play_sound", around_sound},
        {"func_80110150", around_touch},  // an object's checks against the players' hit lists (enemies, power stars)
        {"func_80110B00", around_contact},
        {"func_80110FD4", around_contact},
        {"func_800AFBB4", around_show},  // an object shown or hidden (never the gulp's stand-in star)
        {"request_job", around_request_job},
        {"func_800B3234", around_off_screen},  // what runs now is out of the picture (Online: "things")
        {"func_800F7578", around_things_come},  // what comes from the room's list
        {"func_8015170C_ovl6", around_scene_draw},  // a cutscene actor's draws
        {"func_8015198C_ovl6", around_scene_draw},
        {"func_801524C8_ovl6", around_scene_draw},
        {"func_80152B28_ovl6", around_scene_draw},
        {"func_80152B9C_ovl6", around_scene_draw},
        {"func_80152C10_ovl6", around_scene_draw},
        {"func_80152C84_ovl6", around_scene_draw},
        {"func_80151CEC_ovl4", around_title},  // the logos or the title screen (the players' Kirbys)
        {"func_80182FE8_ovl5", around_battle_results},  // the Boss Battles' results (the same)
        {"func_8019E128_ovl7", around_actor_draw},  // an enemy's or a boss's draw (Kirby among the last boss's)
        {"func_800AB2C0", around_title_draw},  // a model's draw (the title's Kirby among them)
        {"func_800AB314", around_gameover_draw},  // a model's draw (the game over's cast among them)
        {"func_800F6AD4", around_level_run},  // a level's run (everyone in at its start)
        {"func_801C0588_ovl7", around_star_old},  // a power star no longer the newest bursts
        {"func_801C05E0_ovl7", around_star_old},
        {"func_801C06C8_ovl7", around_star_gone},
        {"func_801A0244_ovl7", around_star_combine},  // what a thrown star makes with what it hits
        {"func_801A9930_ovl7", around_held},  // a held thing's update: a held-up star a thrown thing met
        {"func_801529C0_ovl3", around_ground},  // Kirby's collision commit: a rider on a head (piggyback)
        {"func_80169430_ovl3", around_caught},  // an enemy catches a Kirby
        {"func_8011E244", around_stood_on},  // the moving piece Kirby stands on (3-3's logs)
        {"func_800F8560", around_area_kind},  // the area's kind: a partner's start in a Dedede area is a plain one
        {"change_kirby_hp", around_change_hp},  // a hit on a helper's ride
    },
    .bind = bind,
    .update = read_options,
    .thread_ended = thread_ended,
}};

} // namespace

uint32_t halberd::long_hud_width() { return g_options.on ? g_long_hud : 0; }
uint32_t halberd::long_hud_picture() { return kLongHud; }
void halberd::hud_drawn_anew() { g_hud_new = true; }
