// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: flying back to a Kirby, sharing health and food, lives, music.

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
    const float sr = halberd::same::sin(r), cr = halberd::same::cos(r), sp = halberd::same::sin(p), cp = halberd::same::cos(p), sh = halberd::same::sin(h), ch = halberd::same::cos(h);
    return Turn{{{cp * ch, cp * sh, -sp},
                 {sr * sp * ch - cr * sh, sr * sp * sh + cr * ch, sr * cp},
                 {cr * sp * ch + sr * sh, cr * sp * sh - sr * ch, cr * cp}}};
}
Turn fly_turn(uint8_t* rdram, uint32_t slot) {
    return turn_of(word_float(rdram, kFlyAngle[0] + 4 * slot), word_float(rdram, kFlyAngle[1] + 4 * slot),
                   word_float(rdram, kFlyAngle[2] + 4 * slot));
}
void fly_angles(uint8_t* rdram, uint32_t slot, const Turn& m) {
    const float angle[3] = {halberd::same::atan2(m[1][2], m[2][2]), halberd::same::asin(std::clamp(-m[0][2], -1.0f, 1.0f)), halberd::same::atan2(m[0][1], m[0][0])};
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

// The most health a Kirby has.
float full_health() {
    return static_cast<float>(halberd::kirby_full_health());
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

// With the HUD's own health tick (func_800BD6E0, around_hud_tick):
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
        int left = hp[i] >= 0.0f ? candy_left(rdram, i) : 0;
        if (s.candy_far[i] > 0 && (left > 0 || (ks_get(rdram, i, kKsCandyOn, 1) & 1) == 0)) {  // another PC's, just started: as long as that one has it
            if (left > 0) {
                left = std::min(left, s.candy_far[i]);
                ks_set(rdram, i, kKsCandyLeft, 2, static_cast<uint32_t>(left));
                s.candy_seen[i] = left;  // (not as if it ate one)
                for (int o = 0; o < kPlayers; o++) {  // (the level's song again after it, not the candy's)
                    if (o != i && can_share(rdram, o) && candy_left(rdram, o) > 0) ks_set(rdram, i, kKsCandySong, 4, ks_get(rdram, o, kKsCandySong, 4));
                }
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: invincibility from another PC for player %d, %d frames left\n", (i == 0 ? lead_person() : g.k[i].person) + 1, left);
                    fflush(stdout);
                }
            }
            s.candy_far[i] = 0;
        }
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
        if (s.frames > 0 && !wait) far_share(rdram, ctx, hp);
    }
    for (int i = 0; i < kPlayers; i++) g.k[i].hp_seen = can_share(rdram, i) ? health(rdram, i) : -1.0f;
}

// ---------------------------------------------------------------- lives
//
// Joining gives a Kirby full health.
// With Deaths Use Lives a Kirby going down while others play on costs a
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
    halberd::sound_packs::hold(true);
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
        halberd::sound_packs::hold(false);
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
        halberd::sound_packs::hold(false);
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
    if (g_options.deaths_use_lives) {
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
void far_traded(int i);  // ("others")
void swap_roles(uint8_t* rdram, int i) {
    trade_pips(rdram, i);
    if (dedede_swap(rdram, i)) return;  // on King Dedede: who plays which ("dedede")
    const uint32_t slot = kSlotOf[i];
    const uint32_t lead_gobj = word(rdram, kGObjOf), partner_gobj = word(rdram, kGObjOf + 4 * slot);
    for (uint32_t k = 0; k < 3; k++) {  // the camera stays put: from the new lead, it leans the difference
        const float d = word_float(rdram, kPosOf[k]) - word_float(rdram, kPosOf[k] + 4 * slot);
        if (std::isfinite(d)) g.cam_shift[k] += d;
        if (std::isfinite(d)) g.cam_target[k] += d;  // (until level_frame sets it from the new lead)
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
    slots_traded(0, slot);
    far_traded(i);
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
void update_song(uint8_t* rdram) {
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
// Boss Health percent of it more for each after the first.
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
    return 1.0f + static_cast<float>(g_options.boss_health) / 100.0f * static_cast<float>(std::max(0, players - 1));
}
