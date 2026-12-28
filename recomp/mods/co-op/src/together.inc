// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: friendly fire, Kirbys in each other's mouths, footing, the kiss.

// ---------------------------------------------------------------- friendly fire
//
// Friendly Fire: a Kirby's copy-ability attacks (its shots and effects, and
// the drill's body) and its air puff (0x80190B28, func_8015B060_ovl3) hurt
// the other Kirbys as an enemy's touch would, and so does what it spits (an
// enemy or a star: its entry is the enemy's, from ovl7), which bursts on them as
// on an enemy (spat_hurts, "power stars"). Not the inhale, the jump's hit, nor
// Kirby's own body (gKirbyState.unk15C, armoured or not).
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
// invincibility -- in the hurt Kirby's place (around_hurt).
//
// What is an ability's attack is told by the entry's template (the
// PlyEntry the hit list wraps were given): a shot or effect of Kirby's own,
// in ovl3's data, but for these; a body only the drill's.
constexpr uint32_t kKirbyDataStart = 0x80190310, kKirbyDataEnd = 0x80196DD0;  // ovl3_DATA_START/END
constexpr uint32_t kNotAbility[] = {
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
recomp_func_t* g_hurt = nullptr;     // func_801105E8(attacker, body, contact): around_hurt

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
// around_hurt asks it), in its place.
bool cannot_hurt(uint8_t* rdram, recomp_context* ctx, uint32_t d) {
    const int i = place_of_slot(d);
    if (i != 0) enter(rdram, i, false);
    const bool guarded = !(word_float(rdram, kKirbyHp) > 0.0f) || byte_at(rdram, kKirbyAction) == kBumpedAction ||
                         (g_kirby_guarded != nullptr && call(rdram, ctx, g_kirby_guarded, 0) != 0);
    if (i != 0) leave(rdram);
    return guarded;
}

// What the attack does to the Kirby it hits ("reactions", react.inc): its
// owner's ability's, but for an air puff.
bool reacting(int i);
uint32_t reaction_by(uint8_t* rdram, uint32_t entry);
uint32_t hit_kind_of(uint32_t reaction);
void react_to(uint8_t* rdram, int i, uint32_t reaction, uint32_t by);
bool spat_hurts(uint8_t* rdram, const recomp_context* ctx, uint32_t slot);  // ("power stars")
void spat_bursts(uint8_t* rdram, uint32_t slot);

// Once a frame (level_frame, before func_801114E0 clears the lists).
void friendly_fire(uint8_t* rdram, recomp_context* ctx) {
    if (!g_options.friendly_fire || g_overlap == nullptr || g_hurt == nullptr) return;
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
        if (body == 0 || (word(rdram, body + 0x10) & 0x80000000u) != 0 || reacting(place_of_slot(d))) continue;  // none, or guarded (its own attack)
        bool hit = false;
        for (int l = 0; l < 3 && !hit; l++) {
            const uint32_t count = std::min<uint32_t>(word(rdram, kHitLists[l]->count), kHitLists[l]->capacity);
            for (uint32_t i = 0; i < count && !hit; i++) {
                const uint32_t e = kHitLists[l]->entries + kHitStride * i;
                const uint32_t owner = word(rdram, e);
                const uint32_t a = kirby_behind(rdram, owner, kirbies, n);
                if (a == kSlots || a == d) continue;
                const bool spat = l == 1 && spat_hurts(rdram, ctx, owner);
                if ((!spat && !ability_attack(rdram, l, i)) || (word(rdram, e + 0x10) & 0x40000000u) != 0 ||
                    ride_pair(place_of_slot(a), place_of_slot(d))) {  // (not a rider and its carrier: "ride")
                    continue;
                }
                // The attack as an enemy's entry: id, (grab bits), damage,
                // kind, flags, immunities, then its shapes.
                const uint32_t reaction = spat ? 0 : reaction_by(rdram, e);  // (0: none)
                const uint32_t at[10] = {owner, 0, float_bits(kFfDamage), hit_kind_of(reaction), 0, 0, 0,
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
                if (word(rdram, kHitResult + 4 * d) != 0) react_to(rdram, place_of_slot(d), reaction, a);
                if (spat && word(rdram, kHitResult + 4 * d) != 0) spat_bursts(rdram, owner);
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
//     the gulp gives, and unkD 7 ends the star. What the other loses
//     (Options::swallow_damage) is what the gulp gives, if health is stolen
//     (swallow_steals). It comes back out, hurt; with none left it goes down
//     (START brings it back).
//   - Its power goes with it into a swallow: it is recorded as an inhaled
//     enemy's (firstInhale, func_801A9268_ovl7), so the inhale's end makes
//     it the mouthful's (currentInhale, func_8011E1E8) and the swallow gives
//     it (func_8011E190: the ability, its sound and the HUD's); the one
//     swallowed loses it (if abilities are stolen). The star stays the one for no power, so a spit is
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
// With something in its own mouth it keeps the round body, and this one's (the
// heavy hit's again). That body has no tumble: its model is turned over.
constexpr uint32_t kFullAnim = 0x2016D;
constexpr float kFullMiddle = 17.0f, kFullSpin = 0.35f;  // its middle above its feet; the turn in a frame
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

// A Kirby holding a partner went into a door (around_door, in its own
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

// A Kirby inhaling with nothing in its mouth yet; and nothing on the way to it.
bool inhales(uint8_t* rdram, int i) {
    return ks_get(rdram, i, kKirbyAction, 1) == kInhaleAction && ks_get(rdram, i, kKsInhaling, 1) != 0 &&
           ks_get(rdram, i, kKsDone, 4) == 0 && ks_get(rdram, i, kKsMouth, 1) == 0 && ks_get(rdram, i, kKsScripted, 1) == 0 &&
           ks_get(rdram, i, kKsFood, 1) == 0 && ks_get(rdram, i, kKsAbility, 4) == 0;
}
bool gulp_inhaling(uint8_t* rdram, int i) { return inhales(rdram, i) && ks_get(rdram, i, kNumberInhaling, 4) == 0; }
// One with something in its own mouth: the round body.
bool mouth_full(uint8_t* rdram, int i) { return ks_get(rdram, i, kKsMouth, 1) == 1; }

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
    const float fx = halberd::same::sin(th), fz = halberd::same::cos(th);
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
    out[0] = word_float(rdram, kPosX + 4 * slot) + 8.0f * halberd::same::sin(th);
    out[1] = word_float(rdram, kPosY + 4 * slot) + 10.0f;
    out[2] = word_float(rdram, kPosZ + 4 * slot) + 8.0f * halberd::same::cos(th);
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

// func_800AA78C(anim, model, time): Kirby goes over into an animation of
// body `model`, which the game takes him to have by now. Not so if his mouth
// was emptied for him (the one in it is gone): the joints of the one body would
// be drawn with the other's lists.
void around_blend(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = word(rdram, kOmCurrentObj), model = static_cast<uint32_t>(ctx->r5);
    const uint32_t slot = halberd::game_ram(gobj) && gobj != 0 ? word(rdram, gobj + kGObjObjId) : kSlots;
    const auto body = [](uint32_t m) { return m == kBodies3[0] || m == kBodies3[1]; };
    if (g_options.on && slot < kSlots && word(rdram, kJobKind + 4 * slot) == kKirbyJob && body(model) && body(word(rdram, kBodyOf + 4 * slot)) && word(rdram, gobj + kGObjDObj) != 0) {
        body_set(rdram, ctx, slot, gobj, model);
    }
    original(rdram, ctx);
}

// Partner v's model plays `anim` (and its face's, anim + 1), as Kirby's
// own action would (func_801230E8), again each time it ends; moved on a
// frame (process 2's animUpdateModelTreeAnimation, which does not run while
// it is held). In its place, its object current. Turned `yaw`.
void victim_anim(uint8_t* rdram, const recomp_context* ctx, int v, uint32_t anim, float yaw) {
    Gulp& u = g.k[v].gulp;
    const uint32_t gobj = u.victim_gobj;
    if (g_anim_set == nullptr || g_anim_step == nullptr || gobj == 0 || word(rdram, gobj + kGObjDObj) == 0) return;
    const bool full = mouth_full(rdram, v);
    if (full) anim = kFullAnim;
    enter(rdram, v, false);
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = gobj;
    uint32_t& done = word(rdram, kAnimFlags);  // (slot 0's: its own in its place)
    if (!body_set(rdram, ctx, 0, gobj, kBodies3[full ? 1 : 0])) {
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

// A round one flying: turned over backwards about its middle, `turn` so far.
void victim_turn(uint8_t* rdram, int v, float turn, float yaw) {
    const uint32_t d = victim_dobj(rdram, v);
    if (d == 0) return;
    const float back = kFullMiddle * halberd::same::sin(turn);
    const float by[3] = {back * halberd::same::sin(yaw), kFullMiddle * (1.0f - halberd::same::cos(turn)), back * halberd::same::cos(yaw)};
    constexpr uint32_t kAt[3] = {kDObjPosX, kDObjPosY, kDObjPosZ};
    for (int k = 0; k < 3; k++) word(rdram, d + kAt[k]) = float_bits(word_float(rdram, d + kAt[k]) + by[k]);
    word(rdram, d + kDObjAngleX) = float_bits(-turn);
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
    // What a swallow costs it (the swallow branch of update_held).
    const float hp = health(rdram, v);
    u.damage = g_options.swallow_damage == Options::kNoDamage ? 0.0f : g_options.swallow_damage == Options::kAllHealth ? hp : std::min(hp, 1.0f);
    u.hp = (g_options.swallow_steals & Options::kStealHealth) != 0 ? u.damage : 0.0f;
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
bool gulp_free(uint8_t* rdram, int i);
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
    if (const uint32_t d = victim_dobj(rdram, v); d != 0) word(rdram, d + kDObjAngleX) = 0;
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

// The dump star (power 0; or a power's star) in Kirby h's mouth, as func_80174504_ovl3 makes
// one: the holder current (a partner in its window), the star's catch
// argument 1, its process the mouth's.
extern recomp_func_t* g_mix_star;  // ("power stars")
int32_t gulp_mouth_star(uint8_t* rdram, recomp_context* ctx, int h, uint32_t power = 0) {
    if (g_dump_star == nullptr || g_mix_star == nullptr || g_assign_process == nullptr) return -1;
    if (h != 0) enter(rdram, h, false);
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);
    int32_t star = power < kFirstCombined ? call(rdram, ctx, g_dump_star, power) : call(rdram, ctx, g_mix_star, power, 0);
    if (star > 0 && static_cast<uint32_t>(star) < kSlots && word(rdram, kJobKind + 4 * star) == kStarJob) {
        word(rdram, kCatchArg + 4 * star) = 1;
        call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * star), kInMouth);
        gulp_show_model(rdram, word(rdram, kGObjOf + 4 * star), false);  // (never drawn: around_show)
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
                u.power = (g_options.swallow_steals & Options::kStealPower) != 0 ? gulp_power(rdram, h, v) : 0;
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
                // Swallowed: the holder has the health and power it steals (the
                // gulp); the partner loses that power and goes down, or comes
                // back out by the holder, hurt if it costs health (one, the
                // game's own hurt and knockback, as from a spit into an enemy).
                if (u.power != 0) gulp_take_power(rdram, v);
                const bool hurt = u.damage > 0.0f, down = hurt && !(health(rdram, v) > u.damage);
                // The health gained from a swallow isn't shared: without this the
                // share code would hand it back to the swallowed player.
                g.k[h].hp_seen = can_share(rdram, h) ? health(rdram, h) : -1.0f;
                g.k[h].meal = 0.0f;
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
                    fprintf(stdout, "[halberd] co-op: player %c comes back out%s\n", person_letter(v), hurt ? ", hurt" : "");
                    fflush(stdout);
                    u.facing = word_float(rdram, kFacing + 4 * kSlotOf[h]) < 0.0f ? 1.0f : -1.0f;  // (knocked out ahead of the holder)
                    gulp_let_out(rdram, ctx, v, Out::kByHolder, hurt);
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
                    if (mouth_full(rdram, v)) victim_turn(rdram, v, kFullSpin * static_cast<float>(u.frames), u.yaw);
                    gulp_show_model(rdram, u.victim_gobj, true);
                    // Another Kirby inhales it out of the air.
                    for (int d = 0; d < kPlayers; d++) {
                        if (d == v || d == h || !gulp_free(rdram, d) || !gulp_inhaling(rdram, d) || !gulp_in_reach(rdram, kSlotOf[d], kSlotOf[v])) continue;
                        gulp_let_out(rdram, ctx, v, Out::kAtStar, false);
                        gulp_begin(rdram, d, v);
                        return;
                    }
                    // Friendly Fire: it hurts the other
                    // Kirbys it flies into (not its holder), as a Kirby an
                    // enemy threw does ("caught"), and flies on.
                    if (g_options.friendly_fire && !any_down() && !g.pose) {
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

// Once a frame (level_frame), before a Kirby going down is seen to.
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
constexpr uint32_t kPlainModel = 0x20007, kLoadedModels = 0x800D00C4;  // D_800D00C4: by group, its models where they are loaded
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
    // (An ability's move can have a model of its own, there until the next action
    // has started: the jump's animation is for the plain one, func_800AA888.)
    if (halberd::kirby_draw::model_of(rdram, slot) != word(rdram, word(rdram, kLoadedModels + 4 * (kPlainModel >> 16)) + 4 * (kPlainModel & 0xFFFF))) return 0;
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

// Kirby i faces what is at x, z, turned once as the game turns it (func_8011E548:
// the other way along the path, its heading half a turn on).
void smooch_face(uint8_t* rdram, int i, float x, float z) {
    const uint32_t a = kSlotOf[i];
    const float th = word_float(rdram, kHeading + 4 * a);
    const float dx = x - word_float(rdram, kPosX + 4 * a), dz = z - word_float(rdram, kPosZ + 4 * a);
    if (!std::isfinite(th) || !(dx * halberd::same::sin(th) + dz * halberd::same::cos(th) < 0.0f)) return;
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
    s.kiss_far = false;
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
    for (const auto [i, j] : {std::pair{giver, taker}, std::pair{taker, giver}}) smooch_face(rdram, i, word_float(rdram, kPosX + 4 * kSlotOf[j]), word_float(rdram, kPosZ + 4 * kSlotOf[j]));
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

// The same with a Kirby of another PC, who is at `from`: only Kirby i's part.
// `gain`: what its stack gets, 0 if it gives.
void smooch_begin_far(uint8_t* rdram, const recomp_context* ctx, int i, float gain, const float from[3]) {
    Coop::Share& s = g.share;
    s.kiss_frame = 0;
    s.kiss_far = true;
    s.kiss_gobj[0] = word(rdram, kGObjOf + 4 * kSlotOf[i]), s.kiss_gobj[1] = 0;
    s.kiss_gain = gain;
    s.kiss_candy = 0;
    for (uint32_t k = 0; k < 3; k++) s.kiss_mid[k] = (word_float(rdram, kPosOf[k] + 4 * kSlotOf[i]) + from[k]) * 0.5f;
    for (int t = 0; t < kPlayers; t++) {
        const uint32_t gobj = (t == 0 || alive(rdram, t)) && stack_base(t) == i ? word(rdram, kGObjOf + 4 * kSlotOf[t]) : 0;
        s.kiss_held[t] = gobj;
        s.kiss_gets[t] = gain > 0.0f ? gobj : 0;
    }
    smooch_face(rdram, i, from[0], from[2]);
    smooch_anim(rdram, ctx, i, kSmoochAnim, true);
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

// Once a frame (level_frame).
void update_smooch(uint8_t* rdram, recomp_context* ctx) {
    Coop::Share& s = g.share;
    if (s.kiss_frame < 0 || static_cast<int32_t>(word(rdram, kPauseObj)) > 0) return;
    const int giver = place_of_gobj(rdram, s.kiss_gobj[0]), taker = s.kiss_far ? giver : place_of_gobj(rdram, s.kiss_gobj[1]);
    if (giver < 0 || taker < 0 || going_down(giver) || going_down(taker)) {
        smooch_cancel(rdram);
        return;
    }
    if (++s.kiss_frame < kSmoochFrames) {
        if (s.kiss_frame < kSmoochRise) {  // (then its last pose stays)
            smooch_anim(rdram, ctx, giver, kSmoochAnim, false);
            if (taker != giver) smooch_anim(rdram, ctx, taker, kSmoochAnim, false);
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
    if (taker != giver) smooch_release(rdram, taker);
    const int candy = s.kiss_candy != 0 ? place_of_gobj(rdram, s.kiss_candy) : -1;
    s.kiss_candy = 0;
    for (uint32_t gobj : s.kiss_gets) {
        const int t = place_of_gobj(rdram, gobj);
        if (t >= 0 && can_share(rdram, t) && health(rdram, t) > 0.0f) give_share(rdram, ctx, t, s.kiss_gain, candy, s.kiss_mid);
    }
}
