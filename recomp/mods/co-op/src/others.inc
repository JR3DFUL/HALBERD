// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: the Kirbys of other PCs (Online with a game each).

// ---------------------------------------------------------------- others
//
// Another PC's Kirby in this room is a picture here (visitors.cpp), but it can
// be touched as one of this PC's can ("friendly fire", "gulp"):
//   - Friendly Fire: an attack of a Kirby here is tested against it, a ball
//     where it stands, and its PC told; there it is hurt as by another Kirby.
//   - The inhale: a Kirby here asks its PC for it (kSayCatch), which answers
//     what it brings (kSayCaught) and lets go of it: it goes where this one
//     says (kSayHold) until it is let out (kSayOut), spat, swallowed or
//     dropped. In the mouth here is the same stand-in star.

constexpr uint32_t kFarBody = 0x80EFFD00;   // a player's entry (kHitStride) for one of another PC
constexpr uint32_t kFarShape = 0x80EFFD40;  // and its shape, 0x28 bytes: a ball
constexpr float kFarMiddle = 14.0f, kFarReach = 16.0f;
// What a Kirby's PC says of it (Info): these, and in the first word whom it
// rides on (its PC, 0xFF nobody, and player there); its piece of the path, how
// far along, the top of its head above its feet, the way it goes.
enum InfoBits : uint32_t { kInfoCatch = 1, kInfoHurt = 2, kInfoStill = 4, kInfoCarries = 8, kInfoLeft = 16, kInfoHungry = 32, kInfoKisses = 64, kInfoBusy = 128, kInfoInhales = 1u << 23, kInfoTakes = 1u << 24, kInfoCandy = 1u << 25, kInfoHolds = 1u << 26 };

using halberd::visitors::Info;
using halberd::visitors::Other;
std::vector<Other> g_others;  // this update's
int others_here() { return static_cast<int>(g_others.size()); }

int other_carrier_pc(const Other& o) { return static_cast<int>(o.info[0] >> 8 & 0xFF); }
int other_carrier_pad(const Other& o) { return static_cast<int>(o.info[0] >> 16 & 0x7F); }
// The room's moving piece it stands on ("stood on"), in the first word's last five bits, from 1.
constexpr uint32_t kInfoPieceAt = 27;
bool others_stand_on(uint8_t piece) {
    if (!halberd::online::own_games() || piece >= 0x14) return false;
    return std::any_of(g_others.begin(), g_others.end(), [&](const Other& o) { return o.info[0] >> kInfoPieceAt == piece + 1u; });
}
const Other* other(int pc, int pad) {
    for (const Other& o : g_others) {
        if (o.pc == pc && o.pad == pad) return &o;
    }
    return nullptr;
}
float info_float(uint32_t v, float otherwise) {
    float f;
    std::memcpy(&f, &v, 4);
    return std::isfinite(f) && std::fabs(f) < 1e6f ? f : otherwise;
}
bool same_stack(int pc, int pad, int person);  // ("ride")

int place_person(int p);  // ("ride")
int place_of_person(int person) {
    for (int i = 0; i < kPlayers; i++) {
        if (g.k[i].person == person && (i == 0 || g.k[i].active)) return i;
    }
    return -1;
}
bool gulp_free(uint8_t* rdram, int i);
bool other_plays(uint8_t* rdram, int i) {
    return i == 0 ? word(rdram, kJobKind) == kKirbyJob && !going_down(0) && !g.k[0].ret.active : playing(rdram, i) && !g.k[i].ret.active;
}
bool takes_power(uint8_t* rdram, int i);  // ("power stars")
uint32_t held_up(uint8_t* rdram, int i);
uint32_t touch_info(uint8_t* rdram, uint32_t slot) {
    const int i = place_of_slot(slot);
    if (!other_plays(rdram, i) || held(i) || g.pose) return 0;
    const bool guarded = word(rdram, kGuarded + 4 * slot) != 0 || !(health(rdram, i) > 0.0f) || (has_needles(ks_get(rdram, i, kKsAbility, 4)) && still_attacks(rdram, slot));  // (its needles)
    const float hp = health(rdram, i);
    const int kisses = smooch_ready(rdram, i);
    return (gulp_free(rdram, i) && !holding(i) && gulp_catchable(rdram, i) ? kInfoCatch : 0u) | (guarded ? 0u : kInfoHurt) | (hp > 0.0f && hp < full_health() && can_share(rdram, i) ? kInfoHungry : 0u) |
           (takes_power(rdram, i) ? kInfoTakes : 0u) | (hp > 0.0f && can_share(rdram, i) && candy_left(rdram, i) == 0 ? kInfoCandy : 0u) | (held_up(rdram, i) != 0 ? kInfoHolds : 0u) | (kisses > 0 ? kInfoKisses : 0u) | (kisses < 0 || ride_under(i) >= 0 ? kInfoBusy : 0u);
}

// ---- hurt

int g_far_hurt[halberd::online::kSeats][kPlayers] = {};  // updates until that one is told of the next

Info other_info(uint8_t* rdram, uint32_t slot, int player);  // ("ride")
void others_stacked(uint8_t* rdram);

void hurt_other(const Other& o, float damage, const float from[3], uint32_t reaction = React::kNone) {
    g_far_hurt[o.pc][o.pad] = 30;
    halberd::visitors::tell(Bytes{}.u8(kSayHurt).u8(o.pc).u8(o.pad).real(damage).real(from[0]).real(from[1]).real(from[2]).u8(static_cast<uint8_t>(reaction)).data);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: others: PC %d's player %d is hit\n", o.pc + 1, o.pad + 1);
        fflush(stdout);
    }
}

// One of another PC's that inhales, with that in front of it: it asks for it (far_powers).
bool far_inhales(uint8_t* rdram, const Other& o, uint32_t slot) {
    const float dx = word_float(rdram, kPosX + 4 * slot) - o.pos[0], dz = word_float(rdram, kPosZ + 4 * slot) - o.pos[2], th = std::bit_cast<float>(o.info[4]);
    return (o.info[0] & kInfoInhales) != 0 && dx * halberd::same::sin(th) + dz * halberd::same::cos(th) > -kGulpSide;
}
// Friendly Fire: this frame's attacks of the Kirbys here (as friendly_fire has them).
void hurt_others(uint8_t* rdram, recomp_context* ctx, const std::vector<Other>& all) {
    for (auto& pc : g_far_hurt) {
        for (int& n : pc) n = std::max(0, n - 1);
    }
    if (!g_options.friendly_fire || g_overlap == nullptr || all.empty() || g.pose || word(rdram, kLevelEndKindAt) != 1) return;
    uint32_t kirbies[kPlayers];
    size_t n = 0;
    for (int i = 0; i < kPlayers; i++) {
        if (other_plays(rdram, i) && !held(i)) kirbies[n++] = kSlotOf[i];
    }
    for (const Other& o : all) {
        if ((o.info[0] & kInfoHurt) == 0 || g_far_hurt[o.pc][o.pad] > 0) continue;
        for (uint32_t k = 0; k < kHitStride; k += 4) word(rdram, kFarBody + k) = 0;
        for (uint32_t k = 0; k < 0x28; k += 4) word(rdram, kFarShape + k) = 0;
        word(rdram, kFarBody + 0x1C) = 1;
        word(rdram, kFarBody + 0x20) = kFarShape;
        byte_at(rdram, kFarShape) = 1;      // (its place is worked out)
        byte_at(rdram, kFarShape + 4) = 1;  // a ball
        const float mid[3] = {o.pos[0], o.pos[1] + kFarMiddle, o.pos[2]};
        for (uint32_t k = 0; k < 3; k++) word(rdram, kFarShape + 0xC + 4 * k) = float_bits(mid[k]);
        word(rdram, kFarShape + 0x18) = float_bits(kFarReach);
        bool hit = false;
        for (int l = 0; l < 3 && !hit; l++) {
            const uint32_t count = std::min<uint32_t>(word(rdram, kHitLists[l]->count), kHitLists[l]->capacity);
            for (uint32_t i = 0; i < count && !hit; i++) {
                const uint32_t e = kHitLists[l]->entries + kHitStride * i, owner = word(rdram, e);
                const uint32_t by = kirby_behind(rdram, owner, kirbies, n);
                if (by == kSlots || same_stack(o.pc, o.pad, place_person(place_of_slot(by)))) continue;
                const bool spat = l == 1 && spat_hurts(rdram, ctx, owner) && !far_inhales(rdram, o, owner);
                if ((!spat && !ability_attack(rdram, l, i)) || (word(rdram, e + 0x10) & 0x40000000u) != 0) continue;
                const uint32_t at[10] = {owner, 0, float_bits(kFfDamage), 0, 0, 0, 0, word(rdram, e + 0x18), word(rdram, e + 0x1C), word(rdram, e + 0x20)};
                for (uint32_t k = 0; k < 10; k++) word(rdram, kFfAttack + 4 * k) = at[k];
                for (uint32_t k = 0; k < 9; k++) word(rdram, kFfContact + 4 * k) = 0;
                if (call(rdram, ctx, g_overlap, kFarBody, kFfAttack, kFfContact) == 0) continue;
                hit = true;
                const float from[3] = {word_float(rdram, kPosX + 4 * owner), word_float(rdram, kPosY + 4 * owner), word_float(rdram, kPosZ + 4 * owner)};
                hurt_other(o, kFfDamage, from, spat ? static_cast<uint32_t>(React::kNone) : reaction_by(rdram, e));
                if (spat) spat_bursts(rdram, owner);
            }
        }
    }
}

// For the reactions (react.inc): another PC's Kirby, and one that has come to the ice Kirby i is in.
bool far_kirby(uint32_t who, Whereabouts& w) {
    const Other* o = other(static_cast<int>(who >> 8 & 0xFF), static_cast<int>(who & 0xFF));
    if (o == nullptr) return false;
    w = {o->info[1], o->info[2], o->pos[1], (o->info[0] & kInfoHurt) == 0};
    return true;
}
bool far_kirby_near(uint8_t* rdram, const recomp_context* ctx, int i, float& away) {
    static uint32_t beside[kPlayers] = {};  // those that are already (they stand there)
    uint32_t now = 0;
    bool comes = false;
    for (const Other& o : g_others) {
        Whereabouts w;
        float gap = 0.0f;
        if (!far_kirby(far_slot(o.pc, o.pad), w) || std::fabs(w.y - word_float(rdram, kPosY + 4 * kSlotOf[i])) > kPushHigh || !path_to(rdram, ctx, i, w, gap) || std::fabs(gap) > kPushNear) continue;
        const uint32_t bit = 1u << ((o.pc * kPlayers + o.pad) & 31);
        now |= bit;
        if ((beside[i] & bit) == 0 && g_react[i].frames > kFrozenAtLeast / 2) comes = true, away = gap > 0.0f ? -1.0f : 1.0f;
    }
    beside[i] = now;
    return comes;
}
int nearest_of(int pc, const float from[3]) {
    int pad = 0;
    float least = 1e18f;
    for (const Other& o : g_others) {
        const float d = std::hypot(o.pos[0] - from[0], o.pos[1] - from[1], o.pos[2] - from[2]);
        if (o.pc == pc && d < least) least = d, pad = o.pad;
    }
    return pad;
}

// The game's own hurt for Kirby i, by what comes from `from`.
bool hurt_here(uint8_t* rdram, recomp_context* ctx, int i, float damage, const float from[3], uint32_t reaction, uint32_t by) {
    const uint32_t slot = kSlotOf[i];
    if (g_hurt == nullptr || reacting(i) || cannot_hurt(rdram, ctx, slot)) return false;
    uint32_t body = 0;
    const uint32_t bodies = std::min<uint32_t>(word(rdram, kBodies.count), kBodies.capacity);
    for (uint32_t b = 0; b < bodies && body == 0; b++) {
        const uint32_t e = kBodies.entries + kHitStride * b;
        if (word(rdram, e) == slot && !ability_attack(rdram, 0, b)) body = e;
    }
    if (body == 0 || (word(rdram, body + 0x10) & 0x80000000u) != 0) return false;
    for (uint32_t k = 0; k < 10; k++) word(rdram, kFfAttack + 4 * k) = 0;
    word(rdram, kFfAttack) = 0xFFFFFFFF;  // (no object: knocked away from the contact's place)
    word(rdram, kFfAttack + 8) = float_bits(damage);
    word(rdram, kFfAttack + 0xC) = hit_kind_of(reaction);
    for (uint32_t k = 0; k < 9; k++) word(rdram, kFfContact + 4 * k) = 0;
    for (uint32_t k = 0; k < 3; k++) word(rdram, kFfContact + 0x18 + 4 * k) = float_bits(from[k]);
    const uint32_t current = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * slot);
    word(rdram, kHitResult + 4 * slot) = 0;
    const float before = health(rdram, i);
    call(rdram, ctx, g_hurt, kFfAttack, body, kFfContact);
    word(rdram, kOmCurrentObj) = current;
    if (word(rdram, kHitResult + 4 * slot) != 0) react_to(rdram, i, reaction, by);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: others: player %d hit from another PC, health %.0f -> %.0f\n", g.k[i].person + 1, before, health(rdram, i));
        fflush(stdout);
    }
    return true;
}

// ---- in the mouth of one on another PC (this PC's Kirby is the one held)

struct FarHeld {
    bool on = false;
    int pc = 0, pad = 0;       // whose
    uint32_t gobj = 0;
    int phase = Gulp::kPull;
    int quiet = 0;             // updates since its holder last said where it is
    float at[3] = {}, facing = 1.0f, damage = 0.0f, spin = 0.0f;
    float from[3] = {}, scale[3] = {1.0f, 1.0f, 1.0f};
    uint32_t rail[4] = {}, caught_rail[std::size(kRailArrays)] = {};
    std::array<uint8_t, kPositionStateSize> caught_state{};
    uint32_t power = 0;
};
FarHeld g_far_held[kPlayers];
bool held_far(int i) { return i >= 0 && i < kPlayers && g_far_held[i].on; }
// The object manager leaves the one held out (as a kiss does the two).
bool far_holds(uint32_t gobj) {
    for (const FarHeld& f : g_far_held) {
        if (f.on && f.gobj == gobj && gobj != 0 && !g.swapped) return true;
    }
    return false;
}

void far_shadow(uint8_t* rdram, int i, bool shown) {
    const uint32_t shadow = i == 0 ? word(rdram, kShadow) : get_word(i, kShadow);
    if (shadow == 0 || !shadow_ok(rdram, shadow)) return;
    uint8_t& f = byte_at(rdram, shadow + kShadowFlags);
    f = shown ? f & ~1u : f | 1u;
}
void far_put(uint8_t* rdram, int i, const float p[3]) {
    const uint32_t slot = kSlotOf[i], d = word(rdram, g_far_held[i].gobj + kGObjDObj);
    constexpr uint32_t kNow[3] = {kCurPosX, kCurPosY, kCurPosZ}, kDrawn[3] = {kDObjPosX, kDObjPosY, kDObjPosZ};
    for (int k = 0; k < 3; k++) {
        word(rdram, kPosOf[k] + 4 * slot) = word(rdram, kNow[k] + 4 * slot) = float_bits(p[k]);
        if (d != 0) word(rdram, d + kDrawn[k]) = float_bits(p[k]);
    }
}
void far_size(uint8_t* rdram, int i, float by) {
    const uint32_t d = word(rdram, g_far_held[i].gobj + kGObjDObj);
    for (int k = 0; d != 0 && k < 3; k++) word(rdram, d + kDObjScale + 4 * k) = float_bits(g_far_held[i].scale[k] * by);
}

void far_catch(uint8_t* rdram, int i, int pc, int pad) {
    FarHeld& f = g_far_held[i];
    const uint32_t slot = kSlotOf[i];
    f = {};
    f.on = true;
    f.pc = pc, f.pad = pad;
    f.gobj = word(rdram, kGObjOf + 4 * slot);
    const float hp = health(rdram, i);
    f.damage = g_options.swallow_damage == Options::kNoDamage ? 0.0f : g_options.swallow_damage == Options::kAllHealth ? hp : std::min(hp, 1.0f);
    const uint32_t power = ks_get(rdram, i, kKsAbility, 4);
    f.power = (g_options.swallow_steals & Options::kStealPower) != 0 && power <= kLastCombined ? power : 0;
    const uint32_t d = word(rdram, f.gobj + kGObjDObj);
    for (int k = 0; k < 3; k++) {
        f.from[k] = f.at[k] = word_float(rdram, kPosOf[k] + 4 * slot);
        if (d != 0) f.scale[k] = word_float(rdram, d + kDObjScale + 4 * k);
    }
    for (size_t k = 0; k < std::size(kRailArrays); k++) f.caught_rail[k] = word(rdram, kRailArrays[k] + 4 * slot);
    for (uint32_t k = 0; k < kPositionStateSize; k++) f.caught_state[k] = *global_byte(rdram, i, kPositionState + k);
    far_shadow(rdram, i, false);
}

// It is itself again: where its holder last had it, or where it was caught.
void far_out(uint8_t* rdram, recomp_context* ctx, int i, bool there, bool hurt, bool swallowed) {
    FarHeld f = g_far_held[i];
    const uint32_t slot = kSlotOf[i];
    far_size(rdram, i, 1.0f);
    for (size_t k = 0; k < std::size(kRailArrays); k++) word(rdram, kRailArrays[k] + 4 * slot) = f.caught_rail[k];
    for (uint32_t k = 0; k < kPositionStateSize; k++) *global_byte(rdram, i, kPositionState + k) = f.caught_state[k];
    for (const uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
    if (!there || !node_ok(rdram, f.rail[0])) for (int k = 0; k < 3; k++) f.at[k] = f.from[k];
    else for (int k = 0; k < 4; k++) word(rdram, kRailNodes[k] + 4 * slot) = f.rail[k];
    far_put(rdram, i, f.at);
    const auto shift = [&](uint32_t off, float by) {  // (its idea of where it is, as far: gulp_let_out)
        ks_set(rdram, i, kPositionState + off, 4, float_bits(ks_float(rdram, i, kPositionState + off) + by));
    };
    const float d[3] = {f.at[0] - f.from[0], f.at[1] - f.from[1], f.at[2] - f.from[2]};
    for (int k = 0; k < 3; k++) shift(0x04 + 4 * k, d[k]), shift(0x28 + 4 * k, d[k]);
    shift(0x34, d[0]), shift(0x38, d[2]), shift(0x3C, d[0]), shift(0x40, d[2]), shift(0x44, d[1]), shift(0x48, d[1]);
    const uint32_t dobj = word(rdram, f.gobj + kGObjDObj);
    if (dobj != 0) word(rdram, dobj + kDObjAngleX) = 0;
    word(rdram, f.gobj + kGObjFlags) &= ~1u;
    far_shadow(rdram, i, true);
    g_far_held[i] = {};
    if (swallowed && f.power != 0) gulp_take_power(rdram, i);
    const float damage = swallowed ? f.damage : hurt ? 1.0f : 0.0f;
    if (damage > 0.0f && !(health(rdram, i) > damage)) {
        knock_out(rdram, i);
    } else {
        if (i != 0) enter(rdram, i);
        if (damage > 0.0f && g_change_hp != nullptr) {
            recomp_context c = *ctx;
            c.f12.fl = -damage;
            g_change_hp(rdram, &c);
        }
        byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
        word(rdram, kKsActionChange) = damage > 0.0f ? 0x14 : kFallAction;
        byte_at(rdram, kKirbyAction) = damage > 0.0f ? 0x16 : kFallAction;
        if (damage > 0.0f) {
            word(rdram, kKsHurt) |= 1u;
            word(rdram, kKsTurning) &= ~7u;
            word(rdram, kKnockDir) = f.facing < 0.0f ? 1u : 0xFFFFFFFFu;
        }
        if (i != 0) leave(rdram);
    }
    g.k[i].hp_seen = -1.0f;
    fprintf(stdout, "[halberd] co-op: player %d is out again%s\n", g.k[i].person + 1, swallowed ? ", swallowed" : hurt ? ", hurt" : "");
    fflush(stdout);
}

void update_far_held(uint8_t* rdram, recomp_context* ctx) {
    for (int i = 0; i < kPlayers; i++) {
        FarHeld& f = g_far_held[i];
        if (!f.on) continue;
        if (word(rdram, kGObjOf + 4 * kSlotOf[i]) != f.gobj || (i != 0 && !g.k[i].active)) {  // (a new room, or it left)
            f = {};
            continue;
        }
        if (++f.quiet > 90 || !halberd::visitors::in_my_room(f.pc)) {
            far_out(rdram, ctx, i, f.phase != Gulp::kPull, false, false);
            continue;
        }
        far_put(rdram, i, f.at);
        const bool shown = f.phase != Gulp::kMouth;
        word(rdram, f.gobj + kGObjFlags) = shown ? word(rdram, f.gobj + kGObjFlags) & ~1u : word(rdram, f.gobj + kGObjFlags) | 1u;
        far_size(rdram, i, f.phase == Gulp::kPull ? std::max(0.2f, 1.0f - 0.07f * static_cast<float>(f.quiet + 6)) : 1.0f);
        const uint32_t d = word(rdram, f.gobj + kGObjDObj);
        if (d != 0 && f.phase == Gulp::kFlying) word(rdram, d + kDObjAngleX) = float_bits(f.spin += 0.35f);
    }
}

// ---- the holder here, of one of another PC

struct FarGulp {
    bool on = false;
    int pc = 0, pad = 0;
    uint8_t number = 0;  // which catch
    bool answered = false;
    bool up = false;
    float hp = 0.0f;  // the health it would give
    Gulp u;           // (as of a partner held)
};
FarGulp g_far_gulps[kPlayers];  // by the holder's place
// Whether the star in a slot stands in for a Kirby.
bool stands_in(uint32_t slot) {
    return std::any_of(std::begin(g.k), std::end(g.k), [&](const Kirby& k) { return k.gulp.phase != Gulp::kNone && k.gulp.star == slot; }) ||
           std::any_of(std::begin(g_far_gulps), std::end(g_far_gulps), [&](const FarGulp& f) { return f.on && f.u.star == slot; });
}
bool holding_far(int i) { return i >= 0 && i < kPlayers && g_far_gulps[i].on; }

// The lead and partner i changed places (swap_roles): so do whom another PC's holds, and whom they hold.
void far_traded(int i) {
    std::swap(g_far_held[0], g_far_held[i]);
    std::swap(g_far_gulps[0], g_far_gulps[i]);
    g_far_gulps[0].u.holder = 0, g_far_gulps[i].u.holder = i;
}

void far_say_out(uint8_t* rdram, int h, bool there, bool hurt, bool swallowed) {
    FarGulp& f = g_far_gulps[h];
    Bytes b;
    b.u8(kSayOut).u8(f.pc).u8(f.pad).u8(h < 0 ? 0 : g.k[h].person).u8((there ? 1 : 0) | (hurt ? 2 : 0) | (swallowed ? 4 : 0));
    for (const float v : f.u.at) b.real(v);
    for (const uint32_t v : f.u.rail) b.u32(v);
    b.real(f.u.facing);
    halberd::visitors::tell(b.data);
    halberd::visitors::hide(f.pc, f.pad, false);
    halberd::visitors::place_at(f.pc, f.pad, nullptr);
    f = {};
}
// Where the holder has it now, in its hands or flying from them.
void far_at_holder(uint8_t* rdram, int h) {
    Gulp& u = g_far_gulps[h].u;
    for (int k = 0; k < 4; k++) u.rail[k] = word(rdram, kRailNodes[k] + 4 * kSlotOf[h]);
    for (int k = 0; k < 3; k++) u.at[k] = word_float(rdram, kPosOf[k] + 4 * kSlotOf[h]);
    u.facing = word_float(rdram, kFacing + 4 * kSlotOf[h]) < 0.0f ? -1.0f : 1.0f;
}
// The stand-in star, still about, goes unseen (gulp_let_out).
void far_star_goes(uint8_t* rdram, recomp_context* ctx, int h) {
    Gulp& u = g_far_gulps[h].u;
    if (u.star_gobj == 0 || !gulp_star_alive(rdram, u) || word(rdram, kStarUpdate + 4 * u.star) == 0 || g_assign_process == nullptr) return;
    gulp_show_model(rdram, u.star_gobj, false);
    word(rdram, kStarUpdate + 4 * u.star) = 0;
    call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * u.star), kStarQuiet);
    if (u.phase == Gulp::kMouth && ks_get(rdram, h, kKsMouth, 1) != 0) gulp_clear_mouth(rdram, h);
}

void update_far_gulp(uint8_t* rdram, recomp_context* ctx, int h, const std::vector<Other>& all) {
    FarGulp& f = g_far_gulps[h];
    Gulp& u = f.u;
    if (!f.on) return;
    if (!other_plays(rdram, h) || !halberd::visitors::in_my_room(f.pc) || holder_fell(h) || g.pose) {
        if (word(rdram, kJobKind + 4 * kSlotOf[h]) == kKirbyJob) {
            if (u.phase == Gulp::kPull) gulp_pull_undo(rdram, h);
            else take_back_gulp_health(rdram, h, u);
            far_star_goes(rdram, ctx, h);
        }
        far_say_out(rdram, h, false, false, false);
        return;
    }
    float shown[3] = {};
    bool hidden = false;
    switch (u.phase) {
        case Gulp::kPull: {
            const bool inhaling = ks_get(rdram, h, kKirbyAction, 1) == kInhaleAction && ks_get(rdram, h, kKsInhaling, 1) != 0 && ks_get(rdram, h, kKsMouth, 1) == 0;
            int32_t star = -1;
            const bool in = inhaling && ++u.frames >= kPullFrames && f.answered;
            if (in) star = gulp_mouth_star(rdram, ctx, h);
            if (!inhaling || (in && star <= 0) || u.frames > 60) {
                gulp_pull_undo(rdram, h);
                far_say_out(rdram, h, false, false, false);
                return;
            }
            if (!in) {
                const float t = std::min(1.0f, static_cast<float>(u.frames) / kPullFrames), e = t * t * (3.0f - 2.0f * t);
                float to[3];
                gulp_mouth(rdram, h, to);
                for (int k = 0; k < 3; k++) shown[k] = u.at[k] = u.from[k] + (to[k] - u.from[k]) * e;
                hidden = t >= 1.0f;
                break;
            }
            u.star = static_cast<uint32_t>(star);
            u.star_gobj = word(rdram, kGObjOf + 4 * u.star);
            ks_set(rdram, h, kKsNumberInhaled, 2, ks_get(rdram, h, kKsNumberInhaled, 2) + 1);
            ks_set(rdram, h, kKsSwallowHp, 4, float_bits(ks_float(rdram, h, kKsSwallowHp) + u.hp));
            ks_set(rdram, h, kKsInhaledData, 4, 0);
            if (!(ks_get(rdram, h, kNumberInhaling, 2) == 1 && ks_get(rdram, h, kKsNumberInhaled, 2) == 1)) u.power = 0;  // (gulp_power: alone only)
            gulp_record_power(rdram, h, u.power);
            u.phase = Gulp::kMouth;
            far_at_holder(rdram, h);
            hidden = true;
            break;
        }
        case Gulp::kMouth: {
            far_at_holder(rdram, h);
            const bool there = gulp_star_alive(rdram, u);
            u.swallowing = ks_get(rdram, h, kKirbyAction, 1) == kSwallowAction || static_cast<int8_t>(ks_get(rdram, h, kKsMouthful, 1)) == 7;
            if (!there) {
                if (!u.swallowing) take_back_gulp_health(rdram, h, u);
                else g.k[h].hp_seen = health(rdram, h), g.k[h].meal = 0.0f;
                if (u.swallowing) {
                    fprintf(stdout, "[halberd] co-op: player %d swallowed PC %d's player %d (health now %.1f, power %u)\n", g.k[h].person + 1, f.pc + 1, f.pad + 1,
                            health(rdram, h), ks_get(rdram, h, kKsAbility, 4));
                    fflush(stdout);
                }
                far_say_out(rdram, h, true, false, u.swallowing);
                return;
            }
            const uint32_t mouth = ks_get(rdram, h, kKsMouth, 1);
            hidden = true;
            if (mouth == 2 || word(rdram, kStarUpdate + 4 * u.star) == kStarHeldUp) {  // held up over its head
                gulp_show_model(rdram, u.star_gobj, false);
                for (int k = 0; k < 3; k++) shown[k] = word_float(rdram, kPosOf[k] + 4 * u.star);
                shown[1] -= kHeldDrop;
                hidden = false;
                u.up = true;
            } else if (u.up && mouth == 1) {
                u.up = false;
                if (u.power != 0 && ks_get(rdram, h, kKsInhales, 4) == 0) ks_set(rdram, h, kKsInhales, 4, u.power);
            }
            if (mouth == 0 && !u.swallowing) {
                take_back_gulp_health(rdram, h, u);
                u.phase = Gulp::kFlying;
                u.frames = 0;
            }
            break;
        }
        case Gulp::kFlying: {
            const bool there = gulp_star_alive(rdram, u);
            bool stopped = !there;
            if (there) {
                float at[3], moved = 0.0f;
                for (int k = 0; k < 3; k++) {
                    at[k] = word_float(rdram, kPosOf[k] + 4 * u.star);
                    moved += (at[k] - u.at[k]) * (at[k] - u.at[k]);
                }
                stopped = u.frames > 1 && !(moved > 0.25f);
                const float along = word_float(rdram, kRailProgress + 4 * u.star);
                if (node_ok(rdram, word(rdram, kRailNode + 4 * u.star)) && along >= 0.0f && along <= 1.0f && std::isfinite(moved)) {
                    for (int k = 0; k < 4; k++) u.rail[k] = word(rdram, kRailNodes[k] + 4 * u.star);
                    for (int k = 0; k < 3; k++) u.at[k] = at[k];
                } else {
                    stopped = true;
                }
                u.facing = word_float(rdram, kFacing + 4 * u.star) < 0.0f ? -1.0f : 1.0f;
                const uint32_t hit = word(rdram, kHitWord + 4 * u.star);
                if (u.frames > 0 && hit != 0 && !u.stopped) u.hit = star_hit_enemy(hit), u.stopped = true;
                gulp_show_model(rdram, u.star_gobj, false);
                if (g_options.friendly_fire && !stopped) {  // it flies into the others
                    for (int d = 0; d < kPlayers; d++) {
                        if (d != h && !held(d)) flying_kirby_hits(rdram, ctx, u.star, d);
                    }
                    for (const Other& o : all) {
                        float d2 = 0.0f;
                        for (int k = 0; k < 3; k++) d2 += (o.pos[k] - u.at[k]) * (o.pos[k] - u.at[k]);
                        if ((o.pc != f.pc || o.pad != f.pad) && (o.info[0] & kInfoHurt) != 0 && g_far_hurt[o.pc][o.pad] == 0 && d2 < kThrownReach * kThrownReach) hurt_other(o, kThrownDamage, u.at);
                    }
                }
            }
            if (stopped || ++u.frames > kFlyMost) {
                far_star_goes(rdram, ctx, h);
                u.at[1] -= kStarRise;
                far_say_out(rdram, h, true, u.hit, false);
                return;
            }
            for (int k = 0; k < 3; k++) shown[k] = u.at[k];
            shown[1] -= kTumbleDrop;
            break;
        }
        default: break;
    }
    halberd::visitors::hide(f.pc, f.pad, hidden);
    halberd::visitors::place_at(f.pc, f.pad, hidden ? nullptr : shown);
    Bytes b;
    b.u8(kSayHold).u8(f.pc).u8(f.pad).u8(g.k[h].person).u8(u.phase == Gulp::kMouth && !hidden ? Gulp::kFlying + 1 : u.phase);
    for (int k = 0; k < 3; k++) b.real(hidden ? u.at[k] : shown[k]);
    for (const uint32_t v : u.rail) b.u32(v);
    b.real(u.facing);
    halberd::visitors::post(b.data);
}

// A Kirby here inhales with another PC's in front of it.
void far_catches(uint8_t* rdram, const std::vector<Other>& all) {
    static int inhaled_for[kPlayers] = {};
    for (int h = 0; h < kPlayers; h++) {
        const bool can = other_plays(rdram, h) && gulp_free(rdram, h) && !holding(h) && gulp_inhaling(rdram, h) && !g.pose;
        inhaled_for[h] = can ? inhaled_for[h] + 1 : 0;
        if (inhaled_for[h] < kGulpWait) continue;
        const uint32_t from = kSlotOf[h];
        const float th = word_float(rdram, kHeading + 4 * from), fx = halberd::same::sin(th), fz = halberd::same::cos(th);
        for (const Other& o : all) {
            if ((o.info[0] & kInfoCatch) == 0) {
                if (g_trace) fprintf(stdout, "[halberd] co-op trace: others: PC %d's player %d cannot be caught (%X)\n", o.pc + 1, o.pad + 1, o.info[0]);
                continue;
            }
            const float dx = o.pos[0] - word_float(rdram, kPosX + 4 * from), dy = o.pos[1] - word_float(rdram, kPosY + 4 * from), dz = o.pos[2] - word_float(rdram, kPosZ + 4 * from);
            const float along = dx * fx + dz * fz, side = std::fabs(dx * fz - dz * fx);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: others: player %d inhales, PC %d's player %d %.1f ahead %.1f aside %.1f up\n", g.k[h].person + 1, o.pc + 1, o.pad + 1, along, side, dy);
                fflush(stdout);
            }
            if (!(std::isfinite(along + side + dy) && along > kGulpNearest && along < kGulpReach && side < kGulpSide && dy > -kGulpBelow && dy < kGulpAbove)) continue;
            FarGulp& f = g_far_gulps[h];
            f = {};
            f.on = true;
            f.pc = o.pc, f.pad = o.pad;
            static uint8_t catches = 0;
            f.number = ++catches;
            f.u.phase = Gulp::kPull;
            f.u.holder = h;
            for (int k = 0; k < 3; k++) f.u.from[k] = f.u.at[k] = o.pos[k];
            ks_set(rdram, h, kNumberInhaling, 2, ks_get(rdram, h, kNumberInhaling, 2) + 1);
            halberd::visitors::tell(Bytes{}.u8(kSayCatch).u8(o.pc).u8(o.pad).u8(g.k[h].person).u8(f.number).data);
            inhaled_for[h] = 0;
            fprintf(stdout, "[halberd] co-op: player %d inhales PC %d's player %d\n", g.k[h].person + 1, o.pc + 1, o.pad + 1);
            fflush(stdout);
            break;
        }
    }
}

// ---- what came

// ---- powers ("shows")
void power_here(uint8_t* rdram, const recomp_context* ctx, int i, int pc, int theirs, Reads& in);
void power_back(int pc, int pad, int to, uint32_t power);
uint32_t loose_star(uint8_t* rdram, const recomp_context* ctx, uint32_t at, int owner, uint32_t power);
void star_taken(uint8_t* rdram, const recomp_context* ctx, int pc, int pad, int theirs, Reads& in);
void mouthful_here(uint8_t* rdram, recomp_context* ctx, int i, int pc, int theirs, Reads& in);

// ---- the health share ("share", "smooch")

// Who ate here touches a Kirby of another PC who lacks health: each PC has its
// own one kiss, and the other one's gives the health; the candy's
// invincibility goes over at once.
void far_share(uint8_t* rdram, const recomp_context* ctx, const float hp[]) {
    Coop::Share& s = g.share;
    const int candy = s.candy && s.giver >= 0 ? candy_left(rdram, s.giver) : 0;
    if ((!(s.amount > 0.0f) && candy == 0) || g_others.empty() || s.giver < 0 || !(hp[s.giver] >= 0.0f)) return;
    const int from = stack_base(s.giver);
    for (const Other& o : g_others) {
        const bool hungry = s.amount > 0.0f && (o.info[0] & kInfoHungry) != 0, takes_candy = candy > 0 && (o.info[0] & kInfoCandy) != 0;
        if (!hungry && !takes_candy) continue;
        float at[3], d2 = 0.0f;
        for (uint32_t k = 0; k < 3; k++) at[k] = word_float(rdram, kPosOf[k] + 4 * kSlotOf[from]), d2 += (o.pos[k] - at[k]) * (o.pos[k] - at[k]);
        if (!(d2 < kShareReach * kShareReach)) continue;
        const int ready = smooch_ready(rdram, from);
        const bool at_once = !hungry || ready < 0 || (o.info[0] & kInfoBusy) != 0 || d2 < kSmoochNearest * kSmoochNearest;
        if (!at_once && (ready == 0 || (o.info[0] & kInfoKisses) == 0)) {
            s.frames++;  // (one in the air or busy: the while waits for them)
            return;
        }
        halberd::visitors::tell(Bytes{}.u8(kSayKiss).u8(o.pc).u8(o.pad).u8(std::max(0, place_person(from))).u8(at_once ? 0 : 1).real(hungry ? s.amount : 0.0f).real(at[0]).real(at[1]).real(at[2]).u16(takes_candy ? static_cast<uint32_t>(candy) : 0).data);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: health share of %.0f, invincibility of %d with PC %d's player %d%s\n", hungry ? s.amount : 0.0f, takes_candy ? candy : 0, o.pc + 1, o.pad + 1, at_once ? ", at once" : "");
            fflush(stdout);
        }
        s.frames = 0;
        if (!at_once) smooch_begin_far(rdram, ctx, from, 0.0f, o.pos);
        return;
    }
}
void kissed_here(uint8_t* rdram, const recomp_context* ctx, int i, Reads& in) {
    const bool kiss = in.u8() != 0;
    const float gain = std::clamp(in.real(), 0.0f, 6.0f);
    float from[3], mid[3];
    for (float& v : from) v = in.real();
    const int candy = static_cast<int>(std::min(in.u16(), kCandyFrames));
    if (!in.ok || !can_share(rdram, i) || !(health(rdram, i) > 0.0f)) return;
    const int base = stack_base(i);
    if (candy > 0) {
        uint32_t& song = g.share.level_song;
        song = word(rdram, kSongNow);
        for (int t = 0; t < kPlayers && song == kCandySong; t++) {  // (one here has it already)
            if (can_share(rdram, t) && candy_left(rdram, t) > 0) song = ks_get(rdram, t, kKsCandySong, 4);
        }
    }
    for (int t = 0; t < kPlayers && candy > 0; t++) {  // (as if it ate one, func_80121F14; update_share sees to how long)
        if (stack_base(t) != base || !can_share(rdram, t) || !(health(rdram, t) > 0.0f) || (ks_get(rdram, t, kKsCandyOn, 1) & 1) != 0) continue;
        ks_set(rdram, t, kKsCandyLeft, 2, 0);
        ks_set(rdram, t, kKsCandyOn, 1, ks_get(rdram, t, kKsCandyOn, 1) | 1);
        ks_set(rdram, t, kKsCandyTaken, 4, ks_get(rdram, t, kKsCandyTaken, 4) & ~1u);
        g.share.candy_far[t] = candy;
    }
    if (!(gain > 0.0f)) return;
    if (kiss && g.share.kiss_frame < 0 && smooch_ready(rdram, base) == 1) return smooch_begin_far(rdram, ctx, base, gain, from);
    for (uint32_t k = 0; k < 3; k++) mid[k] = (word_float(rdram, kPosOf[k] + 4 * kSlotOf[i]) + from[k]) * 0.5f;
    for (int t = 0; t < kPlayers; t++) {
        if (stack_base(t) == base && can_share(rdram, t) && health(rdram, t) > 0.0f) give_share(rdram, ctx, t, gain, -1, mid);
    }
}

void others_hear(uint8_t* rdram, recomp_context* ctx, uint8_t what, Reads& in, int pc) {
    const int to = in.u8(), pad = in.u8();
    if (!in.ok || to != halberd::online::session_me() || pad >= kPlayers) return;
    const int i = place_of_person(pad);
    if (i < 0) return;
    if (what == kSayHurt) {
        const float damage = std::clamp(in.real(), 0.0f, 6.0f);
        float from[3];
        for (float& v : from) v = in.real();
        const uint32_t reaction = in.u8();
        if (in.ok && g_options.friendly_fire && other_plays(rdram, i) && !held(i)) hurt_here(rdram, ctx, i, damage, from, reaction, far_slot(pc, nearest_of(pc, from)));
        return;
    }
    const int theirs = in.u8();
    if (!in.ok || theirs >= kPlayers) return;
    if (what == kSayKiss) return kissed_here(rdram, ctx, i, in);
    if (what == kSayPower) return power_here(rdram, ctx, i, pc, theirs, in);
    if (what == kSayMouthful) return mouthful_here(rdram, ctx, i, pc, theirs, in);
    if (what == kSayBack) {
        const uint32_t power = in.u8();
        if (in.ok) loose_star(rdram, ctx, kSlotOf[i], i, power);
        return;
    }
    if (what == kSayTakeStar) return star_taken(rdram, ctx, pc, pad, theirs, in);
    if (what == kSayCatch) {  // answered either way
        const bool can = (touch_info(rdram, kSlotOf[i]) & kInfoCatch) != 0 && word(rdram, kLevelEndKindAt) == 1;
        if (can) far_catch(rdram, i, pc, theirs);
        const FarHeld& f = g_far_held[i];
        halberd::visitors::tell(Bytes{}.u8(kSayCaught).u8(pc).u8(theirs).u8(pad).u8(in.u8()).u8(can ? 1 : 0).u8(can ? f.power : 0).real(can ? f.damage : 0.0f).data);
        return;
    }
    if (what == kSayCaught) {
        FarGulp& f = g_far_gulps[i];
        const uint8_t number = static_cast<uint8_t>(in.u8());
        const bool can = in.u8() != 0;
        const uint32_t power = in.u8();
        const float damage = std::clamp(in.real(), 0.0f, 6.0f);
        if (!in.ok || !f.on || f.pc != pc || f.pad != theirs || f.number != number || f.u.phase != Gulp::kPull) return;
        if (!can) {
            gulp_pull_undo(rdram, i);
            halberd::visitors::hide(f.pc, f.pad, false);
            halberd::visitors::place_at(f.pc, f.pad, nullptr);
            f = {};
            return;
        }
        f.answered = true;
        f.u.power = power <= kLastCombined ? power : 0;
        f.u.damage = damage;
        f.u.hp = (g_options.swallow_steals & Options::kStealHealth) != 0 ? damage : 0.0f;
        return;
    }
    FarHeld& f = g_far_held[i];
    if (!f.on || f.pc != pc || f.pad != theirs) return;
    const uint32_t how = in.u8();
    float at[3];
    for (float& v : at) v = in.real();
    uint32_t rail[4];
    for (uint32_t& v : rail) v = in.u32();
    const float facing = in.real();
    if (!in.ok) return;
    for (const uint32_t v : {rail[2], rail[3]}) {
        float along;
        std::memcpy(&along, &v, 4);
        if (!(along >= -0.01f && along <= 1.01f)) rail[0] = ~0u;  // (not on the path: far_out)
    }
    if (!node_ok(rdram, rail[1])) rail[1] = rail[0];
    for (int k = 0; k < 3; k++) f.at[k] = at[k];
    std::copy(std::begin(rail), std::end(rail), f.rail);
    f.facing = facing;
    f.quiet = 0;
    if (what == kSayHold) f.phase = static_cast<int>(std::min(how, static_cast<uint32_t>(Gulp::kFlying) + 1));
    else far_out(rdram, ctx, i, (how & 1) != 0, (how & 2) != 0, (how & 4) != 0);
}

void shows_hear(Reads& in, int pc);  // ("shows")
void puffs_hear(uint8_t* rdram, const recomp_context* ctx, Reads& in, int pc);  // ("puffs")
void blocks_hear(uint8_t* rdram, const recomp_context* ctx, uint32_t what, Reads& in);  // ("blocks")
void blocks_say();
void steps_hear(uint8_t* rdram, Reads& in, int pc);  // ("in step")
void step_kept_hear(Reads& in, int pc);
void steps_frame(uint8_t* rdram, const recomp_context* ctx);
void shows_frame(uint8_t* rdram, const recomp_context* ctx, bool on);

// What was said to a Kirby that is not here any more: a star thrown at it goes
// back; and one that comes back finds it where it is by now.
void hear_away(uint8_t* rdram, const recomp_context* ctx, const halberd::visitors::Message& m, bool in_room) {
    Reads away{m.data};
    const uint32_t what = away.u8(), to = away.u8(), pad = away.u8(), theirs = away.u8(), power = away.u8();
    if (!away.ok || to != static_cast<uint32_t>(halberd::online::session_me()) || theirs >= kPlayers || pad >= kPlayers) return;
    if (what == kSayPower || what == kSayMouthful) power_back(m.from, static_cast<int>(theirs), static_cast<int>(pad), power);
    else if (const int i = place_of_person(static_cast<int>(pad)); what == kSayBack && i >= 0 && in_room) loose_star(rdram, ctx, kSlotOf[i], i, power);
}

// Once an update (around_level_frame), before the level's.
void others_frame(uint8_t* rdram, recomp_context* ctx) {
    if (!halberd::online::own_games()) return;
    static bool was = false;
    const bool on = things_on(rdram) && g_options.on;
    if (!on) {
        if (std::exchange(was, false)) std::fill(std::begin(g_far_held), std::end(g_far_held), FarHeld{}), std::fill(std::begin(g_far_gulps), std::end(g_far_gulps), FarGulp{});
        g_others.clear();
        shows_frame(rdram, ctx, false);
        for (halberd::visitors::Message m; halberd::visitors::hear(m);) hear_away(rdram, ctx, m, false);
        return;
    }
    was = true;
    things_frame(rdram, ctx);
    for (halberd::visitors::Message m; halberd::visitors::hear(m);) {
        if (m.data.empty()) continue;
        if (!m.here || g_things_room == ~0u) {
            hear_away(rdram, ctx, m, g_things_room != ~0u);
            continue;
        }
        Reads in{m.data};
        const uint8_t what = static_cast<uint8_t>(in.u8());
        if (what == kSayThings || what == kSayHit) things_hear(rdram, ctx, what, in, m.from);
        else if (what <= kSayTakeStar) others_hear(rdram, ctx, what, in, m.from);
        else if (what == kSayOpens) g_zero_asked = 150;
        else if (what == kSayShow) shows_hear(in, m.from);
        else if (what == kSayPuffs) puffs_hear(rdram, ctx, in, m.from);
        else if (what == kSayBreak || what == kSayBroken) blocks_hear(rdram, ctx, what, in);
        else if (what == kSaySteps) steps_hear(rdram, in, m.from);
        else if (what == kSayKept) step_kept_hear(in, m.from);
    }
    g_others = halberd::visitors::others();
    const std::vector<Other>& all = g_others;
    hurt_others(rdram, ctx, all);
    update_far_held(rdram, ctx);
    update_boss_join(rdram);
    update_boss_shared(rdram);
    steps_frame(rdram, ctx);
    for (int h = 0; h < kPlayers; h++) update_far_gulp(rdram, ctx, h, all);
    if (word(rdram, kLevelEndKindAt) == 1 && !all.empty()) far_catches(rdram, all);
    shows_frame(rdram, ctx, g_things_room != ~0u);
    if (static uint32_t updates = 0; ++updates % 45 == 0 && !all.empty() && g_things_room != ~0u) blocks_say();
}
