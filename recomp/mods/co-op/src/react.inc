// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: how a Kirby takes another one's ability (Friendly Fire).

// ---------------------------------------------------------------- reactions
//
// An enemy's hit says of what kind it is (its entry's byte 0xC, which
// func_801105E8 hands to the hurt action, func_80174C10_ovl3): Kirby flashes
// for it for two seconds (func_80120E74, D_801283E8): 2 red, burned; 3 yellow,
// shocked; 4 blue, frozen. A Kirby's hits are given the same kinds here
// (friendly_fire). Besides, for as long as it lasts the hurt Kirby stays in
// the pose the hit put it in (its animation stopped, so the hurt action waits
// for its end):
//   - shocked: it shakes;
//   - frozen: in a block of ice, the game's own for a frozen enemy
//     (func_801AE7E0_ovl7(7), model 0x100A7), for as long. As an enemy's
//     (func_801A4754_ovl7, func_801A4DFC_ovl7) it slides off when another
//     Kirby walks into it, hits the enemies in its way and breaks; and the
//     player in it can break out, a moment after;
//   - flat, under a stone: pressed and springing back as the game's own
//     Kirby under a crusher does (func_8016A308_ovl3);
//   - stuck on needles: it goes where they go, until they are drawn in or it
//     comes to the ground, or is dragged over it (as an enemy on them,
//     func_801A5274_ovl7, func_801A557C_ovl7): where that one pops, it tumbles.

struct React {
    enum Kind : uint8_t { kNone, kBurned, kShocked, kFrozen, kFlat, kStuck } kind = kNone;
    int frames = 0;       // since the hit
    uint32_t by = 0;      // the slot of the Kirby whose attack it was, or far_slot()
    bool held = false;    // its animation is stopped
    float speed = 0.0f;   // what that was
    uint32_t ice = 0;     // the block's slot, 0 none
    uint32_t saved[3] = {};
    bool sized = false;   // `size` was its own
    float size[3] = {};
    float knock[7] = {};  // how it would have been thrown (kThrown), once let go
    float along = 0.0f, above = 0.0f;  // stuck: where the needles' Kirby is from it
    float slides = 0.0f;  // the block, along the path; 0: it stands
    int slid = 0;         // for so many frames
    float was[2] = {};    // where it was a frame ago
    bool flicked = true;  // the stick is to a side
    bool aloft = false;   // stuck: it was off the ground
};
React g_react[kPlayers];  // by place

recomp_func_t* g_anim_speed = nullptr;   // func_800AED80(speed, slot): how fast an object's animation runs
recomp_func_t* g_block_make = nullptr;   // func_801AE7E0_ovl7(kind): an effect object at omCurrentObj
recomp_func_t* g_effect_at = nullptr;    // func_800A7F74(bank, layer, kind, x, y, z)
recomp_func_t* g_path_between = nullptr; // func_800F951C(node, progress, node, progress): how far, with a sign; 9999 unknown
recomp_func_t* g_shot_add = nullptr;     // func_801117BC(template, slot): an entry in kShots
recomp_func_t* g_shot_place = nullptr;   // func_80111C4C(entry)

// A Kirby of another PC, in place of a slot.
constexpr uint32_t kFar = 0x10000;
constexpr uint32_t far_slot(int pc, int pad) { return kFar | static_cast<uint32_t>(pc) << 8 | static_cast<uint32_t>(pad); }
struct Whereabouts {
    uint32_t node = 0, progress = 0;  // on the path
    float y = 0.0f;
    bool needles = false;             // it has them out
    float speed = 0.0f, falls = 0.0f; // along the path, and up
};
bool far_kirby(uint32_t who, Whereabouts& w);           // (others.inc)
bool far_kirby_near(uint8_t* rdram, const recomp_context* ctx, int i, float& away);

constexpr uint32_t kHurtAction = 0x16;        // gKirbyState.action (the action 0x14)
constexpr uint32_t kAnimSpeed = 0x800E09D0;   // D_800E09D0, per slot
constexpr uint32_t kIceKind = 7, kIceJob = 0x1B, kIceBreaks = 0x6F;
constexpr uint32_t kIceSound = 0xC1, kIceKicked = 0xC2;
constexpr uint32_t kIceSlides = 0x801CA884;   // D_801CA884_ovl7: the template of a sliding block's hit
constexpr uint32_t kFollowOf = 0x800DEF90;    // D_800DEF90, per slot: what puts an object in its place (the block's: func_800B8300)
constexpr float kIceUp = 17.0f, kIceSize = 1.35f;  // (a Kirby is larger than what the block is made for)
constexpr uint32_t kIceOver = 0x800E9AA0;     // of the block's slot: 1 ends it
// Of the slot it is on: which block it has, 1 as it breaks, 1 for things that are not enemies (func_801ADE10_ovl7).
constexpr uint32_t kIceOf[3] = {0x800E9C60, 0x800EC2E0, 0x800E8E60};
constexpr uint32_t kFallSpeed = 0x800E3210, kFallGain = 0x800E3750, kFallMost = 0x800E3C90, kOnFloor = 0x800E8920;
constexpr uint32_t kAlongSpeed = 0x800E64D0, kAlongGain = 0x800E6690, kAlongMost = 0x800E6850;
constexpr uint32_t kThrown[7] = {kAlongSpeed, kAlongGain, kAlongMost, kFallSpeed, kFallGain, kFallMost, 0x800E3050};
constexpr uint32_t kAbilityUsed = 0x8012E860;  // gKirbyState.abilityInUse
constexpr int kPoseFrame = 3;                 // into the hurt animation
constexpr int kShockedFor = 24, kFrozenFor = 180, kFrozenAtLeast = 20, kStuckFor = 300, kStuckAtLeast = 12;
constexpr int kSlidesFor = 60;
constexpr float kSlideSpeed = 10.0f, kPushNear = 36.0f, kPushHigh = 32.0f;
constexpr int kFlatDown = 4, kFlatHeld = 30, kFlatUp = 4;
constexpr float kFlatHeight = 0.14f, kFlatWidth = 1.35f, kFlatSpring = 1.2f, kShake = 0.12f;
constexpr uint32_t kScaleOf[3] = {0x800E4550, 0x800E4710, 0x800E48D0};  // gEntitiesScale*Array, per slot

// What an attack does to a Kirby it hits, by its entry in the lists: as to an
// enemy, which goes by the entry's word 0xC (func_80110CCC, func_801A66FC_ovl7:
// 1 it pops, 2 it burns, 3 is shocked, 4 is frozen, 9 hangs on needles, 11 is
// frozen and thrown up, 12 goes into the snowball). Its word 0x14 is the ability
// (halberd::power_names()'s order: seven, then their pairs).
constexpr uint32_t kStone = 2, kNeedle = 4, kTwoStones = 15, kStatues = 20, kTwoNeedles = 26;
bool has_needles(uint32_t power) { return power == kNeedle || power == kTwoNeedles; }
uint32_t reaction_by(uint8_t* rdram, uint32_t entry) {
    const uint32_t kind = word(rdram, entry + 0xC), power = word(rdram, entry + 0x14);
    if (kind == 2) return React::kBurned;
    if (kind == 3) return React::kShocked;
    if (kind == 4 || kind == 11 || kind == 12) return React::kFrozen;
    if (kind == 9) return has_needles(power) ? React::kStuck : React::kNone;
    // (No enemy is pressed flat.)
    return power == kStone || power == kTwoStones || power == kStatues ? React::kFlat : React::kNone;
}

// The kind an enemy's hit would have (a byte, the first of its word).
uint32_t hit_kind(React::Kind r) {
    return (r == React::kBurned ? 2u : r == React::kShocked ? 3u : r == React::kFrozen ? 4u : 0u) << 24;
}

bool reacting(int i) {
    return g_react[i].kind != React::kNone;
}

void anim_speed(uint8_t* rdram, const recomp_context* ctx, uint32_t slot, float speed) {
    if (g_anim_speed == nullptr) return;
    recomp_context c = *ctx;
    c.f12.fl = speed;
    c.r5 = static_cast<gpr>(static_cast<int32_t>(slot));
    g_anim_speed(rdram, &c);
}

bool ice_there(uint8_t* rdram, const React& r) {
    return r.ice != 0 && word(rdram, kJobKind + 4 * r.ice) == kIceJob;
}

// Kirby i was hit just now.
void react_begin(uint8_t* rdram, int i, React::Kind kind, uint32_t by) {
    if (kind == React::kNone || kind == React::kBurned || !(health(rdram, i) > 0.0f)) return;  // (the red flash is the game's)
    g_react[i] = {};
    g_react[i].kind = kind;
    g_react[i].by = by;
    if (g_trace) {
        static const char* const names[] = {"", "burned", "shocked", "frozen", "flat", "stuck"};
        fprintf(stdout, "[halberd] co-op trace: player %d is %s\n", g.k[i].person + 1, names[kind]);
        fflush(stdout);
    }
}

// How large it is, times this (its own size again: 1, 1).
void react_size(uint8_t* rdram, int i, float wide, float tall) {
    React& r = g_react[i];
    for (uint32_t k = 0; k < 3; k++) {
        const uint32_t at = kScaleOf[k] + 4 * kSlotOf[i];
        if (!r.sized) r.size[k] = word_float(rdram, at);
        word(rdram, at) = float_bits(r.size[k] * (k == 1 ? tall : wide));
    }
    r.sized = true;
}

void react_end(uint8_t* rdram, const recomp_context* ctx, int i) {
    React& r = g_react[i];
    const uint32_t slot = kSlotOf[i];
    if (r.sized) react_size(rdram, i, 1.0f, 1.0f);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: player %d's reaction is over after %d frames, slid %d, action %X\n", g.k[i].person + 1, r.frames, r.slid, ks_get(rdram, i, kKirbyAction, 1));
        fflush(stdout);
    }
    if (r.held && word(rdram, kGObjOf + 4 * slot) != 0) anim_speed(rdram, ctx, slot, r.speed > 0.0f ? r.speed : 4.0f);
    // Now it is thrown.
    for (size_t k = 0; r.held && k < std::size(kThrown); k++) word(rdram, kThrown[k] + 4 * slot) = float_bits(r.knock[k]);
    if (r.ice != 0) {
        for (size_t k = 0; k < std::size(kIceOf); k++) word(rdram, kIceOf[k] + 4 * slot) = r.saved[k];
        if (ice_there(rdram, r)) {
            word(rdram, kIceOver + 4 * r.ice) = 1;
            if (g_effect_at != nullptr) {
                recomp_context c = *ctx;
                c.r29 = ADD32(c.r29, -0x20);
                word(rdram, static_cast<uint32_t>(c.r29) + 0x10) = word(rdram, kPosY + 4 * slot);
                word(rdram, static_cast<uint32_t>(c.r29) + 0x14) = word(rdram, kPosZ + 4 * slot);
                call(rdram, &c, g_effect_at, 3, 2, kIceBreaks, word(rdram, kPosX + 4 * slot));
            }
        }
    }
    r = {};
}

// As friendly_fire asks and says it (together.inc).
uint32_t hit_kind_of(uint32_t reaction) {
    return hit_kind(static_cast<React::Kind>(reaction));
}
void react_to(uint8_t* rdram, int i, uint32_t reaction, uint32_t by) {
    if (reaction <= React::kStuck) react_begin(rdram, i, static_cast<React::Kind>(reaction), by);
}

// The lead and partner i have traded places (swap_roles).
void react_traded(uint8_t* rdram, int i) {
    constexpr uint32_t kIceOn = 0x800E98E0;  // of the block's slot: the one it is on
    std::swap(g_react[0], g_react[i]);
    const uint32_t slot = kSlotOf[i];
    for (int k = 0; k < kPlayers; k++) {
        React& r = g_react[k];
        r.by = r.by == 0 ? slot : r.by == slot ? 0 : r.by;
        if (ice_there(rdram, r)) word(rdram, kIceOn + 4 * r.ice) = kSlotOf[k];
    }
}

// The block of ice Kirby i is in, 0 none (told to other PCs, "shows").
uint32_t react_ice(uint8_t* rdram, int i) {
    return ice_there(rdram, g_react[i]) ? g_react[i].ice : 0;
}

// Its room is gone, with the block.
void react_forget(int i) {
    g_react[i] = {};
}

// Whether the Kirby in slot `by` still has its needles out (this frame's lists).
bool still_attacks(uint8_t* rdram, uint32_t by) {
    for (int l = 0; l < 3; l++) {
        const uint32_t count = std::min<uint32_t>(word(rdram, kHitLists[l]->count), kHitLists[l]->capacity);
        for (uint32_t i = 0; i < count; i++) {
            if (ability_attack(rdram, l, i) && kirby_behind(rdram, word(rdram, kHitLists[l]->entries + kHitStride * i), &by, 1) == by) return true;
        }
    }
    return false;
}

bool whereabouts(uint8_t* rdram, uint32_t who, Whereabouts& w) {
    if ((who & kFar) != 0) return far_kirby(who, w);
    if (word(rdram, kJobKind + 4 * who) != kKirbyJob) return false;
    w = {word(rdram, kRailNode + 4 * who), word(rdram, kRailProgress + 4 * who), word_float(rdram, kPosY + 4 * who), still_attacks(rdram, who), word_float(rdram, kAlongSpeed + 4 * who),
         word(rdram, kOnFloor + 4 * who) == 0 ? word_float(rdram, kFallSpeed + 4 * who) + word_float(rdram, kFallGain + 4 * who) : 0.0f};
    return true;
}

// How far along the path it is from Kirby i to there: more than 0 the way its speed is, too. False: another path.
bool path_to(uint8_t* rdram, const recomp_context* ctx, int i, const Whereabouts& w, float& gap) {
    const uint32_t slot = kSlotOf[i], node = word(rdram, kRailNode + 4 * slot);
    if (g_path_between == nullptr || !node_ok(rdram, node) || !node_ok(rdram, w.node)) return false;
    recomp_context c = *ctx;
    c.r4 = static_cast<gpr>(static_cast<int32_t>(node));
    c.r5 = static_cast<gpr>(static_cast<int32_t>(word(rdram, kRailProgress + 4 * slot)));
    c.r6 = static_cast<gpr>(static_cast<int32_t>(w.node));
    c.r7 = static_cast<gpr>(static_cast<int32_t>(w.progress));
    g_path_between(rdram, &c);
    gap = c.f0.fl;
    return std::isfinite(gap) && std::fabs(gap) < 1000.0f;
}

// Another Kirby walks into the block Kirby i is in: which way that is from it.
bool pushed(uint8_t* rdram, const recomp_context* ctx, int i, float& away) {
    for (int j = 0; j < kPlayers; j++) {
        if (j == i || (j != 0 && !playing(rdram, j)) || reacting(j) || held(j) || going_down(j) || g.k[j].ret.active || ks_get(rdram, j, kAbilityUsed, 4) != 0) continue;
        Whereabouts w;
        float gap = 0.0f;
        if (!whereabouts(rdram, kSlotOf[j], w) || std::fabs(w.y - word_float(rdram, kPosY + 4 * kSlotOf[i])) > kPushHigh || !path_to(rdram, ctx, i, w, gap) || std::fabs(gap) > kPushNear) continue;
        if (w.speed * gap >= -0.5f) continue;  // (it stands beside it, or goes away)
        away = gap > 0.0f ? -1.0f : 1.0f;
        return true;
    }
    return far_kirby_near(rdram, ctx, i, away);
}

// The player in it wants out: a button, or the stick to a side.
bool struggles(uint8_t* rdram, int i) {
    constexpr uint32_t kStart = 0x1000;
    const bool flicked = std::abs(static_cast<int8_t>(ks_get(rdram, i, kKirbyController + 8, 1))) > 40;
    const bool now = flicked && !g_react[i].flicked;
    g_react[i].flicked = flicked;
    return now || (ks_get(rdram, i, kKirbyController + 2, 2) & ~kStart) != 0;
}

// func_801ADE10_ovl7: a block of ice's update. One that slides hits what is in its way.
void around_ice(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const recomp_context before = *ctx;
    original(rdram, ctx);
    const uint32_t gobj = word(rdram, kOmCurrentObj), slot = gobj != 0 ? word(rdram, gobj) : kSlots;
    for (const React& r : g_react) {
        constexpr uint32_t kShapes = 0x8012D190;  // D_8012D190: how many of 0x1A are taken
        if (r.ice == 0 || r.ice != slot || r.slides == 0.0f || g_shot_add == nullptr || g_shot_place == nullptr) continue;
        if (word(rdram, kShots.count) >= kShots.capacity || word(rdram, kShapes) + word(rdram, kIceSlides + 4) + 1 >= 0x1A) return;
        const uint32_t entry = static_cast<uint32_t>(call(rdram, &before, g_shot_add, kIceSlides, slot));
        note_hit_template(kShots, entry, kIceSlides);
        call(rdram, &before, g_shot_place, entry);
    }
}

// Once a level frame (`in_level`: with Kirby in it), before the hit lists are made anew.
void react_frame(uint8_t* rdram, recomp_context* ctx, bool in_level) {
    for (int i = 0; i < kPlayers; i++) {
        React& r = g_react[i];
        if (r.kind == React::kNone) continue;
        if (!in_level) {
            react_forget(i);
            continue;
        }
        const uint32_t slot = kSlotOf[i];
        r.frames++;
        const bool hurt = ks_get(rdram, i, kKirbyAction, 1) == kHurtAction || r.frames < kPoseFrame;
        const bool here = i == 0 || playing(rdram, i);
        if (!g_options.on || !here || held(i) || going_down(i) || g.k[i].ret.active || !hurt || word(rdram, kLevelEndKindAt) != 1) {
            if (here) react_end(rdram, ctx, i);
            else react_forget(i);
            continue;
        }
        const int most = r.kind == React::kShocked ? kShockedFor : r.kind == React::kFrozen ? kFrozenFor : r.kind == React::kFlat ? kFlatDown + kFlatHeld + kFlatUp : kStuckFor;
        Whereabouts by;
        bool over = r.frames >= most;
        if (r.kind == React::kStuck && r.frames >= kStuckAtLeast) over = over || !whereabouts(rdram, r.by, by) || !by.needles;
        if (r.kind == React::kFrozen && struggles(rdram, i)) over = over || r.frames >= kFrozenAtLeast;
        const float x = word_float(rdram, kPosX + 4 * slot), z = word_float(rdram, kPosZ + 4 * slot);
        if (r.slides != 0.0f) {  // (as far as a wall)
            r.slid++;
            over = over || r.slid >= kSlidesFor || (r.slid > 3 && std::hypot(x - r.was[0], z - r.was[1]) < 1.0f);
        }
        if (r.kind == React::kStuck && r.held) {
            const bool down = word(rdram, kOnFloor + 4 * slot) != 0;
            over = over || (down && (r.aloft || std::hypot(x - r.was[0], z - r.was[1]) > 0.5f));
            r.aloft = r.aloft || !down;
        }
        r.was[0] = x, r.was[1] = z;
        if (over) {
            react_end(rdram, ctx, i);
            continue;
        }
        if (r.frames < kPoseFrame) continue;
        if (!r.held) {
            r.held = true;
            r.speed = word_float(rdram, kAnimSpeed + 4 * slot);
            anim_speed(rdram, ctx, slot, 0.0f);
            for (size_t k = 0; k < std::size(kThrown); k++) r.knock[k] = word_float(rdram, kThrown[k] + 4 * slot);
            if (r.kind == React::kStuck && whereabouts(rdram, r.by, by) && path_to(rdram, ctx, i, by, r.along)) r.above = by.y - word_float(rdram, kPosY + 4 * slot);
            if (r.kind == React::kFrozen && g_block_make != nullptr) {
                const uint32_t saved = word(rdram, kOmCurrentObj);
                word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * slot);
                const int32_t made = call(rdram, ctx, g_block_make, kIceKind);
                word(rdram, kOmCurrentObj) = saved;
                if (made > 0 && made < static_cast<int32_t>(kSlots)) {
                    r.ice = static_cast<uint32_t>(made);
                    for (size_t k = 0; k < std::size(kIceOf); k++) r.saved[k] = word(rdram, kIceOf[k] + 4 * slot);
                }
                if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kIceSound);
            }
        }
        if (r.ice != 0) {
            word(rdram, kIceOf[0] + 4 * slot) = r.ice, word(rdram, kIceOf[1] + 4 * slot) = 0, word(rdram, kIceOf[2] + 4 * slot) = 0;
            // (It goes where an enemy's middle is; a Kirby is put by its feet.)
            if (ice_there(rdram, r) && word(rdram, kFollowOf + 4 * r.ice) != 0) word(rdram, kFollowOf + 4 * r.ice) = 0;
            for (uint32_t k = 0; k < 3; k++) word(rdram, kPosOf[k] + 4 * r.ice) = float_bits(word_float(rdram, kPosOf[k] + 4 * slot) + (k == 1 ? kIceUp : 0.0f));
            for (uint32_t a : kScaleOf) word(rdram, a + 4 * r.ice) = float_bits(kIceSize);
            float away = 0.0f;
            if (r.slides == 0.0f && r.frames >= kFrozenAtLeast / 2 && pushed(rdram, ctx, i, away)) {
                r.slides = away * kSlideSpeed;
                if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kIceKicked);
                if (g_trace) fprintf(stdout, "[halberd] co-op trace: player %d's ice slides, %.0f\n", g.k[i].person + 1, r.slides), fflush(stdout);
            }
        }
        if (r.kind == React::kShocked) react_size(rdram, i, (r.frames & 1) != 0 ? 1.0f + kShake : 1.0f - kShake, (r.frames & 1) != 0 ? 1.0f - kShake : 1.0f + kShake);
        if (r.kind == React::kFlat) {
            const int up = r.frames - kFlatDown - kFlatHeld;
            const float pressed = up > 0 ? 1.0f - static_cast<float>(up) / kFlatUp : std::min(static_cast<float>(r.frames) / kFlatDown, 1.0f);
            // (A little taller than it was, once up.)
            const float tall = (1.0f + (kFlatHeight - 1.0f) * pressed) * (up > 0 ? 1.0f + (kFlatSpring - 1.0f) * (1.0f - pressed) : 1.0f);
            react_size(rdram, i, 1.0f + (kFlatWidth - 1.0f) * pressed, tall);
        }
        // Not knocked away; pressed and frozen it falls, else it stays up there.
        for (uint32_t a : {0x800E3050u, 0x800E33D0u, kAlongSpeed, kAlongGain}) word(rdram, a + 4 * slot) = 0;
        const auto goes = [&](float along) { word(rdram, kAlongSpeed + 4 * slot) = float_bits(along), word(rdram, kAlongMost + 4 * slot) = float_bits(65535.0f); };
        if (r.slides != 0.0f) goes(r.slides);
        if (r.kind == React::kShocked || r.kind == React::kStuck) {
            word(rdram, kFallSpeed + 4 * slot) = word(rdram, kFallGain + 4 * slot) = 0;
            // On the needles: as far as they have gone, and go in this frame.
            float along = 0.0f;
            if (r.kind == React::kStuck && whereabouts(rdram, r.by, by) && path_to(rdram, ctx, i, by, along)) {
                goes(std::clamp(along - r.along + by.speed, -40.0f, 40.0f));
                const float up = std::clamp(by.y - word_float(rdram, kPosY + 4 * slot) - r.above + by.falls, -40.0f, 40.0f);
                word(rdram, kFallSpeed + 4 * slot) = float_bits(up);
                if (up > 0.5f) word(rdram, kOnFloor + 4 * slot) = 0;  // (off the ground, as a jump)
                word(rdram, kFallMost + 4 * slot) = float_bits(65535.0f);
                if (g_trace && r.frames % 10 == 0) {
                    fprintf(stdout, "[halberd] co-op trace: player %d on the needles: %.1f along (%.1f), %.1f above (%.1f)\n", g.k[i].person + 1, along, r.along, by.y - word_float(rdram, kPosY + 4 * slot), r.above);
                    fflush(stdout);
                }
            }
        } else if (word(rdram, kOnFloor + 4 * slot) == 0) {
            word(rdram, kFallGain + 4 * slot) = float_bits(-0.980665f);
            word(rdram, kFallMost + 4 * slot) = float_bits(16.0f);
        }
    }
}
