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
//     (func_801AE7E0_ovl7(7), model 0x100A7), which falls, and breaks;
//   - flat, under a stone: pressed and springing back as the game's own
//     Kirby under a crusher does (func_8016A308_ovl3);
//   - stuck on a needle: where it was, until the needles are drawn in.

struct React {
    enum Kind : uint8_t { kNone, kBurned, kShocked, kFrozen, kFlat, kStuck } kind = kNone;
    int frames = 0;       // since the hit
    uint32_t by = 0;      // the slot of the Kirby whose attack it was (kSlots: on another PC)
    bool held = false;    // its animation is stopped
    float speed = 0.0f;   // what that was
    uint32_t ice = 0;     // the block's slot, 0 none
    uint32_t saved[3] = {};
    bool sized = false;   // `size` was its own
    float size[3] = {};
};
React g_react[kPlayers];  // by place

recomp_func_t* g_anim_speed = nullptr;   // func_800AED80(speed, slot): how fast an object's animation runs
recomp_func_t* g_block_make = nullptr;   // func_801AE7E0_ovl7(kind): an effect object at omCurrentObj
recomp_func_t* g_effect_at = nullptr;    // func_800A7F74(bank, layer, kind, x, y, z)

constexpr uint32_t kLastAbility = 0x23;       // (the last pair)
constexpr uint32_t kHurtAction = 0x16;        // gKirbyState.action (the action 0x14)
constexpr uint32_t kAnimSpeed = 0x800E09D0;   // D_800E09D0, per slot
constexpr uint32_t kIceKind = 7, kIceJob = 0x1B, kIceBreaks = 0x6F;
constexpr uint32_t kIceSound = 0xC1;
constexpr uint32_t kFollowOf = 0x800DEF90;    // D_800DEF90, per slot: what puts an object in its place (the block's: func_800B8300)
constexpr float kIceUp = 14.0f;
constexpr uint32_t kIceOver = 0x800E9AA0;     // of the block's slot: 1 ends it
// Of the slot it is on: which block it has, 1 as it breaks, 1 for things that are not enemies (func_801ADE10_ovl7).
constexpr uint32_t kIceOf[3] = {0x800E9C60, 0x800EC2E0, 0x800E8E60};
constexpr uint32_t kFallSpeed = 0x800E3210, kFallGain = 0x800E3750, kFallMost = 0x800E3C90, kOnFloor = 0x800E8920;
constexpr int kPoseFrame = 3;                 // into the hurt animation
constexpr int kShockedFor = 24, kFrozenFor = 75, kStuckFor = 90, kStuckAtLeast = 12;
constexpr int kFlatDown = 4, kFlatHeld = 30, kFlatUp = 4;
constexpr float kFlatHeight = 0.14f, kFlatWidth = 1.35f, kFlatSpring = 1.2f, kShake = 0.12f;
constexpr uint32_t kScaleOf[3] = {0x800E4550, 0x800E4710, 0x800E48D0};  // gEntitiesScale*Array, per slot

// What an ability does to a Kirby it hits: the ones it is made of, by how it
// looks (halberd::power_names()'s order: seven, then their pairs).
React::Kind reaction_to(uint32_t power) {
    using R = React;
    static constexpr R::Kind kOf[kLastAbility + 1] = {
        R::kNone,
        R::kBurned, R::kFlat, R::kFrozen, R::kStuck, R::kNone, R::kShocked, R::kNone,           // burn, stone, ice, needle, bomb, spark, cutter
        R::kBurned, R::kBurned, R::kBurned, R::kBurned, R::kBurned, R::kBurned, R::kBurned,     // burn + each
        R::kFlat, R::kFlat, R::kStuck, R::kFlat, R::kShocked, R::kFlat,                         // stone + stone, ice, needle (a drill), bomb, spark, cutter
        R::kFrozen, R::kFrozen, R::kFrozen, R::kFrozen, R::kFrozen,                             // ice + ice, needle, bomb, spark, cutter
        R::kStuck, R::kNone, R::kShocked, R::kStuck,                                            // needle + needle, bomb (rockets), spark, cutter
        R::kNone, R::kShocked, R::kNone,                                                        // bomb + bomb, spark, cutter
        R::kShocked, R::kShocked,                                                               // spark + spark, cutter
        R::kNone,                                                                               // cutter + cutter
    };
    return power <= kLastAbility ? kOf[power] : R::kNone;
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
    if (r.held && word(rdram, kGObjOf + 4 * slot) != 0) anim_speed(rdram, ctx, slot, r.speed > 0.0f ? r.speed : 4.0f);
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
constexpr uint32_t kAirPuff = 0x80190B28;  // (its attack's template)
uint32_t reaction_by(uint8_t* rdram, uint32_t a, uint32_t template_of) {
    return template_of == kAirPuff ? React::kNone : reaction_to(ks_get(rdram, place_of_slot(a), kKsAbility, 4));
}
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
        const bool let_go = r.kind == React::kStuck && r.frames >= kStuckAtLeast && r.by != kSlots && !still_attacks(rdram, r.by);
        if (r.frames >= most || let_go) {
            react_end(rdram, ctx, i);
            continue;
        }
        if (r.frames < kPoseFrame) continue;
        if (!r.held) {
            r.held = true;
            r.speed = word_float(rdram, kAnimSpeed + 4 * slot);
            anim_speed(rdram, ctx, slot, 0.0f);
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
        for (uint32_t a : {0x800E3050u, 0x800E33D0u, 0x800E64D0u, 0x800E6690u}) word(rdram, a + 4 * slot) = 0;
        if (r.kind == React::kShocked || r.kind == React::kStuck) {
            word(rdram, kFallSpeed + 4 * slot) = word(rdram, kFallGain + 4 * slot) = 0;
        } else if (word(rdram, kOnFloor + 4 * slot) == 0) {
            word(rdram, kFallGain + 4 * slot) = float_bits(-0.980665f);
            word(rdram, kFallMost + 4 * slot) = float_bits(16.0f);
        }
    }
}
