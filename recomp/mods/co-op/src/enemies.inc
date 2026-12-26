// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: whom enemies go for, catches, bosses, the game's hooks.

// ---------------------------------------------------------------- targets
//
// Each enemy goes for one Kirby, chosen at random among those playing when
// it first runs, and turns to another who is much nearer; a boss (or a
// miniboss) chooses again at random every while. The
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
constexpr int kLookFrames = 15;       // how often another enemy looks who is nearest
constexpr float kMuchNearer = 0.65f;  // of how far off the one it goes for is
constexpr uint32_t kCaught = 0x800E8760; // D_800E8760, per slot: caught by an enemy (until func_8016BD24_ovl3)
constexpr uint32_t kNoSlot = 0xFFFFFFFF, kElsewhere = 0xFFFFFFFE;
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
    int look = 0;              // the frame another enemy looks who is nearest
    uint32_t holds = kNoSlot;  // the Kirby it caught and holds ("caught")
};
std::array<Target, kSlots> g_targets;
int g_target_frames = 0;
uint32_t g_target_rand = 0;  // (0: none yet)
// Test aid: HALBERD_COOP_TEST_TARGET=1: every enemy goes for the lead; 2-4:
// for that player (if playing as a partner; else the first partner).
const int g_target_test = [] {
    const char* t = std::getenv("HALBERD_COOP_TEST_TARGET");
    return t != nullptr ? std::atoi(t) : 0;
}();

// An enemy's call running as a partner's.
struct View {
    bool on = false;
    uint32_t partner = 0;      // kElsewhere: a Kirby of another PC, at `there` ("in step")
    std::array<uint32_t, 11> there{}, saved{};
    uint32_t lead_gobj = 0, partner_gobj = 0;
    std::thread::id thread;  // the game thread that took it (thread_ended)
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
    // (Online the same on every PC. Not before the first use: as the program starts it does not know of the session yet.)
    if (x == 0) x = (halberd::online::in_step() ? halberd::online::session_seed() ^ 0x4B697262u : std::random_device{}()) | 1u;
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

// Not enemies but part of the way: the balls that swallow whoever touches
// them and shoot him on (3-1, 3-2, 5-1: func_8021360C_ovl9) and the drops in 5-1's and
// 5-2's pits that throw him out ("spat out"). They go for the nearest Kirby.
bool takes_anyone(uint8_t* rdram, uint32_t slot) {
    const uint32_t kind = half(rdram, kEntityKind + 2 * slot);
    return word(rdram, kJobKind + 4 * slot) == kEnemyJobFirst && byte_at(rdram, kEntityBank + slot) == 0 && (kind == 0x49 || kind == 0x23);
}

float distance2(uint8_t* rdram, uint32_t a, uint32_t b) {
    float d2 = 0.0f;
    for (const uint32_t axis : {kPosX, kPosY, kPosZ}) {
        const float d = word_float(rdram, axis + 4 * a) - word_float(rdram, axis + 4 * b);
        d2 += d * d;
    }
    return d2;
}

uint32_t nearest_kirby(uint8_t* rdram, uint32_t slot) {
    uint32_t kirbys[kPartnersMost + 1] = {0};
    const int n = 1 + target_partners(rdram, kirbys + 1);
    uint32_t best = 0;
    float least = -1.0f;
    for (int k = 0; k < n; k++) {
        if (word(rdram, kCaught + 4 * kirbys[k]) != 0) continue;  // (in another one)
        const float d2 = distance2(rdram, kirbys[k], slot);
        if (least < 0.0f || d2 < least) least = d2, best = kirbys[k];
    }
    return best;
}

// The Kirby an enemy goes for (slot 0 or a partner's), chosen on its first run.
bool holds_kirby(uint8_t* rdram, uint32_t slot);  // ("caught")
const halberd::visitors::Other* step_aim(uint8_t* rdram, uint32_t slot, int& place);  // ("in step")
bool step_waits(uint8_t* rdram, uint32_t gobj);
extern bool g_step_round, g_step_quiet;
extern recomp_func_t *g_run_update, *g_run_process;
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
    if (takes_anyone(rdram, slot)) {
        t.kirby = nearest_kirby(rdram, slot);
        return t.kirby;
    }
    if (int place = -1; step_aim(rdram, slot, place) == nullptr && place >= 0) {  // (the same on every PC)
        uint32_t partners[kPartnersMost];
        const int n = target_partners(rdram, partners);
        const uint32_t to = kSlotOf[place];
        if (place == 0 || std::find(partners, partners + n, to) != partners + n) {
            t.chosen = true;
            if (std::exchange(t.kirby, to) != to) trace_target(rdram, slot, "goes, as on every PC, for");
            return to;
        }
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
    } else if (!t.boss && g_target_test == 0 && g_target_frames >= t.look) {
        t.look = g_target_frames + kLookFrames;
        const uint32_t nearest = nearest_kirby(rdram, slot);
        if (nearest != t.kirby && distance2(rdram, nearest, slot) < kMuchNearer * kMuchNearer * distance2(rdram, t.kirby, slot)) {
            t.kirby = nearest;
            trace_target(rdram, slot, "turns to the nearer");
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
// (One of another PC: only where he is, on the path as well, is in slot 0 meanwhile.)
constexpr uint32_t kThereAt[] = {kPosX, kPosY, kPosZ, kCurPosX, kCurPosY, kCurPosZ, kRailNode, 0x800E6150, kRailProgress, 0x800E6D90, kFacing};
void view_enter(uint8_t* rdram, uint32_t partner) {
    g_view.partner = partner;
    if (partner == kElsewhere) {
        for (size_t k = 0; k < g_view.saved.size(); k++) g_view.saved[k] = std::exchange(word(rdram, kThereAt[k]), g_view.there[k]);
        g_view.on = true;
        g_view.thread = std::this_thread::get_id();
        return;
    }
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
    if (g_view.partner == kElsewhere) {
        for (size_t k = 0; k < g_view.saved.size(); k++) word(rdram, kThereAt[k]) = g_view.saved[k];
        g_view.on = false;
        return;
    }
    swap_globals(rdram, g.k[partner_of_slot(g_view.partner)]);
    swap_slots(rdram, 0, g_view.partner);
    word(rdram, g_view.partner_gobj + kGObjObjId) = g_view.partner;
    word(rdram, g_view.lead_gobj + kGObjObjId) = 0;
    g_view.on = false;
}

// Whether it goes for a Kirby of another PC (then g_view.there is where).
bool aims_elsewhere(uint8_t* rdram, uint32_t gobj) {
    if (g.swapped || g_view.on || gobj == 0 || !halberd::online::own_games()) return false;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot == 0 || slot >= kSlots || word(rdram, kGObjOf + 4 * slot) != gobj || !enemy_job(word(rdram, kJobKind + 4 * slot))) return false;
    int place = -1;
    const halberd::visitors::Other* o = step_aim(rdram, slot, place);
    if (o == nullptr || kirbys(rdram, slot) || takes_anyone(rdram, slot) || holds_kirby(rdram, slot)) return false;
    if (word(rdram, kJobKind + 4 * slot) != kEnemyJobFirst && boss_room(rdram) && !boss_fight(rdram)) return false;
    for (int k = 0; k < 3; k++) g_view.there[k] = g_view.there[3 + k] = float_bits(o->pos[k]);
    const float along = std::bit_cast<float>(o->info[2]);
    const bool walks = node_ok(rdram, o->info[1]) && along >= 0.0f && along <= 1.0f;
    g_view.there[6] = g_view.there[7] = walks ? o->info[1] : word(rdram, kRailNode);
    g_view.there[8] = g_view.there[9] = walks ? o->info[2] : word(rdram, kRailProgress);
    g_view.there[10] = float_bits((o->info[0] & 16) != 0 ? -1.0f : 1.0f);  // (kInfoLeft)
    return true;
}

// An object's update or process: an enemy going for a partner as above.
void run_enemy(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (aims_elsewhere(rdram, gobj)) {
        view_enter(rdram, kElsewhere);
        original(rdram, ctx);
        if (g_view.on) view_leave(rdram);
        return;
    }
    const uint32_t partner = runs_as(rdram, gobj);
    if (partner == 0 || word(rdram, kGObjOf) == 0 || word(rdram, kGObjOf + 4 * partner) == 0) {
        original(rdram, ctx);
        return;
    }
    view_enter(rdram, partner);
    const bool aimed = takes_anyone(rdram, word(rdram, gobj + kGObjObjId));  // (5-1's ball that turns fires on A or B)
    uint8_t pad0[10];
    for (int b = 0; aimed && b < 10; b++) pad0[b] = byte_at(rdram, kPlayerController0 + b);
    if (aimed) write_pad(rdram, kPlayerController0, g.people[std::max(0, g.k[partner_of_slot(partner)].person)].pad);
    original(rdram, ctx);
    for (int b = 0; aimed && b < 10; b++) byte_at(rdram, kPlayerController0 + b) = pad0[b];
    if (g_view.on) view_leave(rdram);
}

// A game thread ended (ultramodern's thread_terminated in a blocking
// receive, caught by halberd_run_hook / halberd_pause_self, which jump to
// the thread's start without unwinding) inside a window it opened: the
// object manager waits in one while a partner's thread process runs. Slot
// 0 and the partner are traded back first, or the next frame would run
// with them traded.
void thread_ended(uint8_t* rdram) {
    const std::thread::id self = std::this_thread::get_id();
    const bool window = g.swapped && g.window_thread == self, view = g_view.on && g_view.thread == self;
    if (window) leave(rdram);
    if (view) view_leave(rdram);
    if (window || view) {
        fprintf(stdout, "[halberd] co-op: a game thread ended inside a partner's %s; traded back\n", window ? "turn" : "view");
        fflush(stdout);
    }
}

// Once a frame (level_frame).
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
                const float d = halberd::same::atan2(dx, dz) - word_float(rdram, kAngleY + 4 * s);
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

// Once a level frame (level_frame): the safety net above.
void update_caught(uint8_t* rdram, recomp_context* ctx) {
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
// (level_frame, the player hit lists still holding the frame just run).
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

// Out of health, as an enemy's last hit leaves it (func_801105E8).
void knock_out(uint8_t* rdram, int i) {
    if (i != 0) enter(rdram, i);
    word(rdram, kKirbyHp) = word(rdram, kHpOfSlot) = 0;
    word(rdram, kHudHpTarget) = 0;
    byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
    word(rdram, kKsActionChange) = 0x16;
    byte_at(rdram, kKirbyAction) = 0x17;
    word(rdram, kKsHurt) |= 1u;
    word(rdram, kKnockDir) = 1u;
    if (i != 0) leave(rdram);
}

// Players Die Together, in the Boss Battles: with one down, the others.
void die_together(uint8_t* rdram) {
    if (g_options.boss_battles != Options::kTogether || !start_any_lost(rdram)) return;
    for (int i = 0; i < kPlayers; i++) {
        if (in_play(rdram, i) && health(rdram, i) > 0.0f && !g.pose) knock_out(rdram, i);
    }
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
    // in the hurt one's place (around_hurt), the thrown one running.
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

// Once a level frame (level_frame): the held ones' turns.
void update_spat(uint8_t* rdram) {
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
// Boss Health grows a boss's health by the players playing as its bar
// starts (around_boss_health). A player joining during the fight adds
// its share then: the boss's health and the bar's (its start too, so the
// bar stays as full as it was) grow by the factor for the players now over
// the one it had. A player leaving or going down takes nothing away, and
// coming back adds nothing again: the boss keeps the most players it saw.

//
// Whispy Woods (1-4) keeps his health in a word of his own (kWhispyHp). In
// his first half it is that of his three small trees together (2 each): each
// hit that leaves a tree standing takes 1 off his, one that fells it what the tree
// had left. So there the trees grow (scale_whispy), and a hit takes off his what it took
// off the tree (around_small_tree_hit): else he would be left with health and no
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

int others_here();  // ("others")
int boss_players(uint8_t* rdram) { return 1 + playing_count(rdram) + others_here(); }  // (of all PCs in the room)

// Pix (2-5, ovl12): his bar is that of his three crystals together
// (D_800D70D8.unk4), each with its own health (D_800E7B20) as he and all of them
// are one kind of enemy.
constexpr uint32_t kPixHp = 0x800D70DC;
bool pix(uint8_t* rdram, uint32_t slot) { return slot < kSlots && byte_at(rdram, kEntityBank + slot) == 2 && half(rdram, kEntityKind + 2 * slot) == 1; }
float scale_pix(uint8_t* rdram, uint32_t slot, float factor) {
    float sum = 0.0f;
    for (uint32_t i = 1; i < kSlots; i++) {
        const float hp = word_float(rdram, kHpArray + 4 * i);
        if (i == slot || !pix(rdram, i) || word(rdram, kGObjOf + 4 * i) == 0 || !(hp > 0.0f)) continue;
        word(rdram, kHpArray + 4 * i) = float_bits(std::round(hp * factor));
        sum += std::round(hp * factor);
    }
    return sum;
}

struct BossJoin {
    uint32_t gobj = 0, slot = 0;
    int players = 0;  // its health is for this many
    bool elements = false;  // Miracle Matter: its elements' hits are its health (scale_elements)
    bool trees = false;     // Whispy Woods' first half (scale_whispy)
    bool count = false;     // Adeleine (1-2): her bar counts her five paintings first, no health
};
BossJoin g_boss_join;
uint8_t g_boss_bars = 0;  // how many started in this room

void boss_bar_started(uint8_t* rdram, uint32_t gobj, int players) {
    const uint32_t slot = gobj != 0 ? word(rdram, gobj + kGObjObjId) : kSlots;
    constexpr uint32_t kOwnHp = 0x800EA6E0;  // (her slot's; a painting's bar is started by the painting)
    g_boss_join = {};
    g_boss_bars++;
    if (slot < kSlots && !g.swapped) g_boss_join = {gobj, slot, players};
    g_boss_join.count = slot < kSlots && word(rdram, 0x800BE500) == 0 && word(rdram, 0x800BE504) == 1 && word_float(rdram, kOwnHp + 4 * slot) == 5.0f;
    uint32_t trees[3];
    float sum = 0.0f;
    g_boss_join.trees = g_boss_join.gobj != 0 && whispy(rdram) && small_trees(rdram, slot, trees, sum) != 0;
}

void update_boss_join(uint8_t* rdram) {
    BossJoin& b = g_boss_join;
    if (b.gobj == 0 || b.count || !g_options.on || g_options.boss_health <= 0 || !boss_fight(rdram)) return;
    if (word(rdram, kGObjOf + 4 * b.slot) != b.gobj) {  // the boss went
        b = {};
        return;
    }
    const int players = boss_players(rdram);
    if (players <= b.players) return;
    // where the boss keeps the health the bar shows (as around_boss_health finds it)
    constexpr uint32_t kEntityHp = 0x800E7B20, kEntityHp2 = 0x800EA6E0, kEntityLink = 0x800EA520;
    const uint32_t link = word(rdram, kEntityLink + 4 * b.slot);
    const bool his = pix(rdram, b.slot);
    const uint32_t sources[4] = {his ? kPixHp : kEntityHp + 4 * b.slot, kEntityHp2 + 4 * b.slot,
                                 link < kSlots ? kEntityHp2 + 4 * link : kEntityHp + 4 * b.slot, kWhispyHp};
    const float shown = word_float(rdram, kBossHp);
    const float ratio = boss_health_factor(players) / boss_health_factor(b.players);
    for (uint32_t a : sources) {
        const float f = word_float(rdram, a);
        if (!(f > 0.0f) || std::fabs(f - shown) >= 0.5f || (a != kWhispyHp && whispy(rdram))) continue;
        const float now = b.elements ? scale_elements(rdram, ratio) : a == kPixHp ? scale_pix(rdram, b.slot, ratio)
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

// ---- one boss for the PCs in its room (Online: "things"): each says how much
// health its Kirbys took off it, and takes off its own what the others did.
struct BossShared {
    uint32_t gobj = 0;
    float most = 0.0f, last = 0.0f;  // the bar as last seen
    float own = 0.0f;                // taken off here
    float coming = 0.0f;             // on its way through a hit (piece_hit), not this PC's
    int down_for = 0;
    uint8_t bars = 0;                // g_boss_bars then (the same boss may start another)
    float owed = 0.0f;               // to come off yet: nothing there to hit (guarders_lose)
};
BossShared g_boss_shared;
std::array<float, halberd::online::kSeats> g_boss_theirs{}, g_boss_applied{};  // by PC, as it says; as taken off here
std::array<bool, halberd::online::kSeats> g_boss_down{};
std::array<uint8_t, halberd::online::kSeats> g_bars_of{};  // (their g_boss_bars)
// Which fight what a PC says is of: another number each time its count begins
// anew. As long as it is the same, nothing of it is taken off twice, also not
// after it was not heard of for a while, or if an older message comes late.
uint16_t g_fight = 0;
std::array<uint16_t, halberd::online::kSeats> g_fight_of{};
void fight_begins() {
    static std::mt19937 any{std::random_device{}()};
    uint16_t next = g_fight;
    while (next == g_fight || next == 0) next = static_cast<uint16_t>(any());
    g_fight = next;
}
constexpr uint32_t kHudBossPips = 0x800D6E94;  // what the bar shows, of 30
void piece_hit(uint32_t slot, uint8_t result, float damage);  // ("things")

// A boss may ask for hits several times in an update and make nothing of what
// comes at some of them (his body while only his weak spot counts). A hit of
// another PC that took health off him but nothing off his bar goes back, and to
// his next question.
struct BossCheck {
    uint32_t update = 0, asked_at = 0;  // now; when he asked last
    int asked = 0, at = 0;              // his questions this update; the one hits are given to
    int waited = 0;                     // updates without that many
    int judge = 0;                      // updates until the one given is looked at
    float bar = 0.0f, from = 0.0f, to = 0.0f;
    int behind = 0;                     // updates his bar has shown more than he has
    bool his = false;                   // the bar is D_800E7B20 of his slot
};
BossCheck g_boss_check;
bool boss_check_now(uint32_t slot);  // (thing_hit: whether this question gets it)
void boss_check_given(uint8_t* rdram, float from, float to);
size_t pieces_waiting(uint32_t slot);

constexpr uint32_t kRoomJob = 0x21;  // the object of a room with guarders
// The large one, 0: none.
uint32_t large_guarder(uint8_t* rdram) {
    constexpr uint32_t kFirstKind = 0x4E, kLastKind = 0x5E, kKindOf = 0x800E77A0;  // (u16)
    for (uint32_t i = 1; i < kSlots; i++) {
        const uint32_t kind = half(rdram, kKindOf + 2 * i), job = word(rdram, kJobKind + 4 * i);
        if (job >= 0x17 && job <= 0x19 && word(rdram, kGObjOf + 4 * i) != 0 && kind >= kFirstKind && kind <= kLastKind) return i;
    }
    return 0;
}
// Its bar goes with its health, also after a hit it took while it does not
// look for one (Big Galbo, Big Chilly).
void guarder_bar(uint8_t* rdram) {
    if (word(rdram, kJobKind + 4 * g_boss_join.slot) != kRoomJob) return;
    const uint32_t i = large_guarder(rdram);
    const float hp = i != 0 ? word_float(rdram, kHpArray + 4 * i) : 0.0f, most = word_float(rdram, kBossHpMost);
    static int behind = 0;
    behind = i != 0 && most > 0.0f && hp >= 0.0f && hp < word_float(rdram, kBossHp) - 0.5f ? behind + 1 : 0;
    if (behind < 4) return;
    behind = 0;
    word(rdram, kBossHp) = float_bits(hp);
    word(rdram, kHudBossPips) = hp > 0.0f ? static_cast<uint32_t>(std::clamp(hp / most * 30.0f, 1.0f, 30.0f)) : 0;
}

// A room's guarders (ovl18: the bar is their room's own object's): one large
// enemy that has the health, or a number of small ones the bar counts.
bool guarders_lose(uint8_t* rdram, float by) {
    constexpr uint32_t kLanes = 0x8022BC94, kSlotsOf = 0x8022BCD8, kLivesOf = 0x8022BCF8, kCounted = 0x8022BD18, kLifeOf = 0x800E7650;  // u8[8][4], u8 by slot
    BossShared& s = g_boss_shared;
    if (word(rdram, kJobKind + 4 * g_boss_join.slot) != kRoomJob) return false;
    if (const uint32_t i = large_guarder(rdram); i != 0) {
        const float hp = word_float(rdram, kHpArray + 4 * i);
        if (!(hp > 0.0f) || pieces_waiting(i) != 0) return s.owed += hp > 0.0f ? by : 0.0f, true;
        const float off = std::min(hp, by);
        s.coming += off;
        piece_hit(i, hp - off > 0.0f ? 2 : 1, off);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: guarder hit on other PCs: %.1f -> %.1f\n", hp, hp - off);
            fflush(stdout);
        }
        return true;
    }
    static std::array<int, kSlots> told{};  // (updates until one is hit again: it may be asked later)
    for (int& t : told) t = std::max(0, t - 1);
    for (uint32_t k = 0; k < 4 * std::min(word(rdram, kLanes), 8u) && by > 0.0f; k++) {
        const uint32_t i = byte_at(rdram, kSlotsOf + k);
        if (i == 0 || i >= kSlots || (byte_at(rdram, kCounted + k) & 0x80) == 0 || byte_at(rdram, kLifeOf + i) != byte_at(rdram, kLivesOf + k) || told[i] > 0) continue;
        told[i] = 60;
        s.coming += 1.0f;
        piece_hit(i, 1, std::max(1.0f, word_float(rdram, kHpArray + 4 * i)));
        by -= 1.0f;
    }
    s.owed += std::max(0.0f, by);
    return true;
}

void boss_loses(uint8_t* rdram, float by) {
    BossJoin& b = g_boss_join;
    if (guarders_lose(rdram, by)) return;
    constexpr uint32_t kEntityHp = 0x800E7B20, kEntityHp2 = 0x800EA6E0, kEntityLink = 0x800EA520;
    if (b.trees) {  // (his small trees have it: one of them is hit)
        uint32_t trees[3];
        float sum = 0.0f;
        if (const int n = small_trees(rdram, b.slot, trees, sum); n > 0) {
            float left = by;
            for (int k = 0; k < n && left > 0.0f; k++) {
                const float hp = word_float(rdram, kHpArray + 4 * trees[k]), d = std::min(hp, left);
                piece_hit(trees[k], hp - d > 0.0f ? 2 : 1, d);
                left -= d;
            }
            g_boss_shared.coming += by - left;
            return;
        }
    }
    const uint32_t link = word(rdram, kEntityLink + 4 * b.slot);
    const uint32_t sources[4] = {kEntityHp + 4 * b.slot, kEntityHp2 + 4 * b.slot, link < kSlots ? kEntityHp2 + 4 * link : kEntityHp + 4 * b.slot, kWhispyHp};
    const float shown = word_float(rdram, kBossHp);
    for (const uint32_t a : sources) {
        const float f = word_float(rdram, a);
        if (!(f > 0.0f) || std::fabs(f - shown) >= 0.5f || (a != kWhispyHp && whispy(rdram))) continue;
        const float now = std::max(0.0f, f - by);
        // As his own hits do it, so he takes it as one: most bosses are asked
        // by the game's hit check (D_800E83E0: 2 hurt, 1 beaten).
        // (Magman's first half: his arms' go off him through D_800EC660, func_801DB460_ovl14. The second is hit himself.)
        const bool magman = word(rdram, 0x800DF150 + 4 * b.slot) == 0x801DB460 && word(rdram, 0x800BE500) == 3 && word(rdram, 0x800BE504) == 4;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: boss hit on other PCs: %.1f -> %.1f\n", f, now);
            fflush(stdout);
        }
        if (a == kEntityHp + 4 * b.slot) {
            g_boss_shared.coming += f - now;
            if (magman) word(rdram, 0x800EC660 + 4 * b.slot) = float_bits(word_float(rdram, 0x800EC660 + 4 * b.slot) + f - now);
            else piece_hit(b.slot, now > 0.0f ? 2 : 1, f - now);
            return;
        }
        word(rdram, a) = float_bits(now);
        if (a == kWhispyHp) word(rdram, 0x800E98E0 + 4 * b.slot) = 1;  // (func_801DC83C_ovl11: he was hurt)
        word(rdram, kBossHp) = float_bits(now);
        if (word_float(rdram, kBossHpMost) > 0.0f) word(rdram, kHudBossPips) = now > 0.0f ? static_cast<uint32_t>(std::clamp(now / word_float(rdram, kBossHpMost) * 30.0f, 1.0f, 30.0f)) : 0;
        if (g.boss_gobj == b.gobj) g.boss_hp_bits = word(rdram, a);
        g_boss_shared.last = now;
        return;
    }
    g_boss_shared.owed += by;  // (his health and his bar are apart for now: once they are not)
}

// Miracle Matter's seven elements each have hits of their own, his health is
// what is left of them. One of the element he is in, landed on another PC, goes
// through his own hit check, so that he takes it as one of here (around_element_
// hit); of the others their hits only are fewer.
struct ElementsShared {
    uint32_t gobj = 0;
    std::array<int, kElements> last{}, own{}, due{};
    int down_for = 0;
    bool beaten = false;  // on another PC
};
ElementsShared g_elements;
std::array<std::array<int, kElements>, halberd::online::kSeats> g_elements_theirs{}, g_elements_applied{};
constexpr uint32_t kElementNow = 0x800D709C, kElementsLeft = 0x800D70A4, kElementsList = 0x801F0140;  // D_800D7098's, D_801F0140_ovl16

void elements_shared(uint8_t* rdram) {
    ElementsShared& s = g_elements;
    const uint32_t slot = g_boss_join.slot;
    const auto hits = [&](uint32_t e) { return static_cast<int>(word(rdram, kElementHits + 4 * e)); };
    if (s.gobj != g_boss_join.gobj) {
        s = {};
        s.gobj = g_boss_join.gobj;
        g_elements_applied = g_elements_theirs = {};
        fight_begins();
        for (uint32_t e = 0; e < kElements; e++) s.last[e] = hits(e);
    }
    int gone = 0;
    for (uint32_t e = 0; e < kElements; e++) {
        if (hits(e) < s.last[e]) s.own[e] += s.last[e] - hits(e);
        s.last[e] = hits(e);  // (more: another player)
        for (size_t pc = 0; pc < g_elements_theirs.size(); pc++) {
            s.due[e] += std::max(0, g_elements_theirs[pc][e] - g_elements_applied[pc][e]);
            g_elements_applied[pc][e] = std::max(g_elements_applied[pc][e], g_elements_theirs[pc][e]);
        }
        if (hits(e) <= 0) s.due[e] = 0;
        if (s.due[e] <= 0 || e == word(rdram, kElementNow)) continue;
        const int n = std::min(s.due[e], hits(e));
        s.due[e] = 0;
        word(rdram, kElementHits + 4 * e) = static_cast<uint32_t>(s.last[e] -= n);
        gone += n;
        if (s.last[e] == 0 && word(rdram, kElementsLeft) > 1) word(rdram, kElementsLeft)--;
    }
    if (gone > 0) {
        uint32_t j = 0;
        for (uint32_t e = 0; e < kElements; e++) {
            if (hits(e) > 0) word(rdram, kElementsList + 4 * j++) = e;
        }
        const float hp = std::max(1.0f, word_float(rdram, kHpArray + 4 * slot) - static_cast<float>(gone));
        word(rdram, kHpArray + 4 * slot) = word(rdram, kBossHp) = float_bits(hp);
        if (g.boss_gobj == s.gobj) g.boss_hp_bits = float_bits(hp);
        if (word_float(rdram, kBossHpMost) > 0.0f) word(rdram, kHudBossPips) = static_cast<uint32_t>(std::clamp(hp / word_float(rdram, kBossHpMost) * 30.0f, 1.0f, 30.0f));
    }
    const bool down = std::any_of(g_boss_down.begin(), g_boss_down.end(), [](bool d) { return d; });
    s.down_for = down && word_float(rdram, kBossHp) > 0.0f ? s.down_for + 1 : 0;
    if (s.down_for > 30) s.beaten = true;
}
void around_element_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    ElementsShared& s = g_elements;
    const uint32_t gobj = word(rdram, kOmCurrentObj), e = word(rdram, kElementNow);
    if (gobj == 0 || s.gobj != gobj || e >= kElements || !halberd::online::own_games()) return;
    const int32_t result = static_cast<int32_t>(ctx->r2);
    if (result == 1 || result == 2 || (!s.beaten && static_cast<int32_t>(word(rdram, kElementHits + 4 * e)) <= 0)) return;
    // (Test aid, as in update_boss_shared: a hit of here.)
    static const int often = std::getenv("HALBERD_COOP_TEST_BOSS_HIT") != nullptr ? std::atoi(std::getenv("HALBERD_COOP_TEST_BOSS_HIT")) : 0;
    static int n = 0;
    const bool test = often > 0 && ++n % often == 0;
    if (!test && !s.beaten && s.due[e] <= 0) return;
    if (!test && !s.beaten) s.due[e]--, s.last[e]--;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    const float hp = s.beaten ? 0.0f : std::max(0.0f, word_float(rdram, kHpArray + 4 * slot) - 1.0f);
    word(rdram, kHpArray + 4 * slot) = float_bits(hp);
    constexpr uint32_t kResultOf = 0x800E83E0, kBlinkOf = 0x800E7CE0;
    word(rdram, kResultOf + 4 * slot) = hp > 0.0f ? 2 : 1;
    if (hp > 0.0f) word(rdram, kBlinkOf + 4 * slot) = 0x2D;
    ctx->r2 = hp > 0.0f ? 2 : 1;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: element %u hit %s: %.0f left\n", e, test ? "here" : "on other PCs", hp);
        fflush(stdout);
    }
}

float boss_own(uint8_t* rdram, bool& down) {
    down = g_boss_shared.gobj != 0 && word_float(rdram, kBossHpMost) > 0.0f && !(word_float(rdram, kBossHp) > 0.0f);
    return g_boss_shared.own;
}

bool boss_check_now(uint32_t slot) {
    BossCheck& c = g_boss_check;
    if (g_boss_join.gobj == 0 || slot != g_boss_join.slot) return true;
    c.asked = c.asked_at == c.update ? c.asked + 1 : 0;
    c.asked_at = c.update;
    return c.judge == 0 && c.asked == c.at;
}
void boss_check_given(uint8_t* rdram, float from, float to) {
    BossCheck& c = g_boss_check;
    c.bar = word_float(rdram, kBossHp), c.from = from, c.to = to;
    c.judge = 3, c.waited = 0;
}
void update_boss_check(uint8_t* rdram) {
    constexpr uint32_t kBlinkOf = 0x800E7CE0;
    BossCheck& c = g_boss_check;
    c.update++;
    const uint32_t slot = g_boss_join.slot, hp_at = kHpArray + 4 * slot;
    if (g_boss_join.gobj == 0 || slot >= kSlots) return;
    const float shown = word_float(rdram, kBossHp), hp = word_float(rdram, hp_at);
    if (c.judge > 0) {
        if (shown < c.bar - 0.01f) {
            c.judge = 0;
        } else if (--c.judge == 0 && hp == c.to) {
            word(rdram, hp_at) = float_bits(c.from);
            word(rdram, kBlinkOf + 4 * slot) = 0;
            piece_hit(slot, c.to > 0.0f ? 2 : 1, c.from - c.to);
            c.at = (c.at + 1) % 12;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: boss: %.0f that did nothing goes to his question %d\n", c.from - c.to, c.at);
                fflush(stdout);
            }
        }
        return;
    }
    if (pieces_waiting(slot) != 0) {  // (fewer questions than that, for long)
        if (++c.waited > 20 && c.asked_at + 2 >= c.update && c.asked < c.at) c.at = c.waited = 0;
        return;
    }
    c.waited = 0;
    // (His bar did not go along with a hit of here.)
    c.behind = c.his && hp > 0.0f && hp < shown - 0.5f ? c.behind + 1 : 0;
    if (c.behind < 30) return;
    c.behind = 0;
    word(rdram, kBossHp) = float_bits(hp);
    if (word_float(rdram, kBossHpMost) > 0.0f) word(rdram, kHudBossPips) = static_cast<uint32_t>(std::clamp(hp / word_float(rdram, kBossHpMost) * 30.0f, 1.0f, 30.0f));
}

void update_boss_shared(uint8_t* rdram) {
    update_boss_check(rdram);
    if (g_boss_join.gobj != 0 && halberd::online::own_games()) guarder_bar(rdram);
    BossShared& s = g_boss_shared;
    const float most = word_float(rdram, kBossHpMost), hp = word_float(rdram, kBossHp);
    if (!(most > 0.0f) || g_boss_join.gobj == 0 || g_boss_join.count || g_boss_join.elements) {
        s = {};
        g_boss_applied = {};
        if (g_boss_join.elements && g_boss_join.gobj != 0 && most > 0.0f) {
            s.gobj = g_boss_join.gobj;
            elements_shared(rdram);
        }
        return;
    }
    if (s.gobj != g_boss_join.gobj || s.bars != g_boss_bars || s.most != most) {  // (a new one, or it grew)
        const bool grew = s.gobj == g_boss_join.gobj && s.bars == g_boss_bars;
        s.bars = g_boss_bars;
        s.gobj = g_boss_join.gobj, s.most = most, s.last = hp;
        if (!grew) {
            const uint32_t update = g_boss_check.update;
            g_boss_check = {};
            g_boss_check.update = update;
            g_boss_check.his = !whispy(rdram) && std::fabs(word_float(rdram, kHpArray + 4 * g_boss_join.slot) - hp) < 0.5f;
        }
        if (!grew) s.own = s.coming = s.owed = 0.0f, s.down_for = 0, g_boss_applied = g_boss_theirs = {}, g_boss_down = {}, fight_begins();  // (what they did to the one before is not of this one)
    }
    if (hp < s.last) {
        const float lost = s.last - hp, theirs = std::min(lost, s.coming);
        s.coming -= theirs;
        s.own += lost - theirs;
        if (g_trace && lost > theirs) {
            fprintf(stdout, "[halberd] co-op trace: boss hit here: %.1f -> %.1f\n", s.last, hp);
            fflush(stdout);
        }
    }
    s.last = hp;
    if (!(hp > 0.0f)) return;
    // Test aid: HALBERD_COOP_TEST_BOSS_HIT=<updates>: a hit of 3 on the boss that
    // often, as if a Kirby here did it.
    static const int often = std::getenv("HALBERD_COOP_TEST_BOSS_HIT") != nullptr ? std::atoi(std::getenv("HALBERD_COOP_TEST_BOSS_HIT")) : 0;
    if (static int n = 0; often > 0 && ++n % often == 0) {
        const float before = s.coming, owed = s.owed;
        boss_loses(rdram, 3.0f);
        s.coming = before, s.owed = owed;
        if (word_float(rdram, kBossHp) < hp) s.last = hp;
    }
    float by = 0.0f;
    bool down = false;
    for (size_t pc = 0; pc < g_boss_theirs.size(); pc++) {
        if (g_boss_theirs[pc] > g_boss_applied[pc]) by += g_boss_theirs[pc] - g_boss_applied[pc];
        g_boss_applied[pc] = std::max(g_boss_applied[pc], g_boss_theirs[pc]);
        down = down || g_boss_down[pc];
    }
    s.down_for = down ? s.down_for + 1 : 0;
    if (s.down_for > 30) by = std::max(by, hp), s.down_for = 0;  // (theirs is beaten)
    by = std::min(by + std::exchange(s.owed, 0.0f), hp);
    if (by > 0.0f) boss_loses(rdram, by);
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

// Lifts and the like that take hold of the game's Kirby as he steps on one
// (func_8011E4E4), as D_800DEF90 has them while they wait: not for one of another
// PC, whose own takes him along there.
constexpr uint32_t kPieceDoes = 0x800DEF90;  // per slot: GObj.onAnimate
constexpr uint32_t kPieceTakes[] = {0x80116F80, 0x80117178, 0x8011AEF0, 0x8011AF50, 0x8011B7CC};
bool others_stand_on(uint8_t piece);  // ("others")

// func_8011E244(): the moving collision piece Kirby stands on (0x14: none).
void around_stood_on(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (g.swapped || g_view.on || (!any_active() && !halberd::online::own_games())) return;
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
    if (by == 0 && others_stand_on(piece) &&
        std::find(std::begin(kPieceTakes), std::end(kPieceTakes), word(rdram, kPieceDoes + 4 * slot)) == std::end(kPieceTakes)) by = kPlayers;
    if (by != 0) ctx->r2 = static_cast<gpr>(piece);
    static std::array<uint8_t, 256> seen{};  // (trace: who last stood on each piece, +1)
    if (g_trace && seen[piece] != by) {
        fprintf(stdout, "[halberd] co-op trace: stood on: piece %u (slot %02X) %s\n", piece, slot,
                by == kPlayers ? "on another PC" : by != 0 ? kirby_name(kSlotOf[by]) : "by nobody but maybe the lead");
        fflush(stdout);
    }
    seen[piece] = static_cast<uint8_t>(by);
}

// func_80169430_ovl3(slot, kind, ..., action): an enemy (omCurrentObj)
// catches the Kirby in `slot` ("caught").
void around_caught(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
}

// func_800AFBB4(shown, gobj): an object drawn or not. The gulp's stand-in
// star (the dump star, drawn as a star block) stays hidden whatever its own
// processes ask (held up, func_801AA344_ovl7; spat or thrown,
// func_801AA914_ovl7): the caught Kirby shows in its place ("gulp").
void around_show(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on && static_cast<uint32_t>(ctx->r4) != 0) {
        const uint32_t gobj = static_cast<uint32_t>(ctx->r5);
        for_partners([&](int v) {
            const Gulp& u = g.k[v].gulp;
            if (u.phase != Gulp::kNone && u.star_gobj != 0 && u.star_gobj == gobj) ctx->r4 = 0;
        });
    }
    original(rdram, ctx);
}

// draw_hp_segment(i, filled) and func_800BDAA8 (the ability panels): the
// game's own HUD drawing, which the split HUD replaces while it is up.
void around_hud_pip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.hud_split != 0 && !g.swapped) return;
    original(rdram, ctx);
}
// func_800BD6E0: the HUD's health, a pip at a time toward its target (the
// lead's); the partners' pips go along.
void around_hud_tick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (g_options.on && !g.swapped) tick_partner_pips(rdram, ctx);
}

// func_800BDD08: the HUD's tick in a level. The level's thread runs it, now
// and then while a partner's object waits for something in its own window (a
// model being read, in the last boss's fight): the HUD's words are the
// partner's copy then, whose boss bar is empty, and the bar was painted out.
// It waits a frame.
void around_hud(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on && g.swapped) {
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: HUD tick in a partner's window, left out (frame %d)\n", g.frames);
            fflush(stdout);
        }
        return;
    }
    original(rdram, ctx);
}

void around_hud_power(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g.hud_split != 0 && !g.swapped) {
        word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
        return;
    }
    original(rdram, ctx);
}

// Once per level frame, before the objects update (entry of func_800F61A0).
void update_camera_shift(uint8_t* rdram);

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
    if (!g_options.deaths_use_lives) return full_health();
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
    react_forget(i), react_forget(0);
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

void level_frame(uint8_t* rdram, recomp_context* ctx) {
    for_partners([&](int i) {
        if (level_played(rdram) && playing(rdram, i) && health(rdram, i) > full_health()) set_partner_health(i, full_health());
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
    star_test_aids(rdram, in_level);
    const bool p1 = word(rdram, kJobKind) == kKirbyJob;
    react_frame(rdram, ctx, in_level && p1);
    if (g.stutter > 0) g.stutter--;
    if (g.final_down && word(rdram, kLevelEndKindAt) != 1) g.life_lost = true;
    if (!g_options.on || !in_level) {
        g.life_lost = false;
        g.played = 0;
    }
    if (!g_options.on || !in_level || !p1) {
        end_return(rdram, ctx, 0, in_level && p1);  // the lead's flight (a pit): set down (co-op off), or gone with the level
        forget_footing();
        for_partners([&](int i) {
            if (!g.k[i].active) return;
            if (in_level && p1) puff_out(rdram, ctx, i);  // (co-op turned off)
            despawn(rdram, ctx, i, g_options.on ? "not in a level" : "co-op turned off");
        });
        g.cam_shift[0] = g.cam_shift[1] = g.cam_shift[2] = 0.0f;
        g.cam_target[0] = g.cam_target[1] = g.cam_target[2] = 0.0f;
        g.cam_node = -1;
        for (Kirby& p : g.k) p.down = {};
        g.song_pending = false;
        if (!g_options.on || !in_level) music_release();
        g.final_down = false;
        if (lead_person() != 0 && (!g_options.on || !in_level)) {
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
    update_spat(rdram);
    thrown_hits(rdram, ctx);
    update_boss_join(rdram);
    undo_level_end(rdram);
    for (int i = 0; i < kPlayers; i++) {
        if (going_down(i)) update_down(rdram, ctx, i);
    }
    update_song(rdram);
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
        if (start_lost(rdram, person)) {
            if ((who.pad.pressed & 0x1000) != 0) {
                fprintf(stdout, "[halberd] co-op: START: player %d went down in this run of the Boss Battles: out until %s\n", person + 1,
                        g_options.boss_battles == Options::kRevive ? "the next boss" : "it ends");
                fflush(stdout);
            }
            continue;
        }
        if ((who.pad.pressed & 0x1000) != 0 && who.cooldown == 0 && halberd::online::seat_free(person)) {
            join(rdram, ctx, person, true);
            start_out(person, false);
            who.start_held = 0;
        } else if ((who.pad.pressed & 0x1000) != 0) {
            start_refused(person, who.cooldown);
        }
    }
    // The option on or online, a player whose controller is unplugged (and stays so for a second)
    // leaves, as one who holds START; the lead once another player leads.
    for (int n = 0; n < kPlayers; n++) {
        Person& p = g.people[n];
        const bool plugged = halberd::input_player_plugged(n);
        p.plugged = p.plugged || plugged;
        p.unplugged = (g_options.leave_on_unplug || halberd::online::in_step()) && p.plugged && !plugged ? std::min(p.unplugged + 1, kUnpluggedLeaves) : 0;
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
        if (std::exchange(p.squeezed, false)) {  // (around_crush)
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
    if (!any_active()) {
        // (Alone on this PC: still with those of other PCs.)
        const Coop::Share& share = g.share;
        if (others_here() > 0 || share.kiss_frame >= 0 || share.frames > 0 || share.sparkle != 0) {
            update_smooch(rdram, ctx);
            if (!any_gulp()) update_share(rdram, ctx);
        } else {
            g.k[0].hp_seen = -1.0f, g.k[0].meal = 0.0f;
        }
        if (g_options.side_by_side) draw_split_hud(rdram, ctx);  // (the others may be down)
        return;
    }
    die_together(rdram);
    friendly_fire(rdram, ctx);
    update_smooch(rdram, ctx);
    if (!any_gulp()) update_share(rdram, ctx);
    pass_powers(rdram, ctx);
    draw_split_hud(rdram, ctx);
    g.frames++;
    // Test aid: HALBERD_COOP_TEST_KO=<frame>[:<place>][,...]: that Kirby is
    // out of health then.
    for (const char* p = std::getenv("HALBERD_COOP_TEST_KO"); p != nullptr && *p != '\0';) {
        char* end = nullptr;
        const long at = std::strtol(p, &end, 10);
        const int i = *end == ':' ? std::clamp(std::atoi(end + 1), 0, kPlayers - 1) : 0;
        if (at == g.frames && (i == 0 || playing(rdram, i))) {
            knock_out(rdram, i);
        }
        p = std::strchr(end, ',');
        if (p != nullptr) p++;
    }
    if (g_trace && g.frames % 30 == 0) trace_frame(rdram);
}

// omGUpdateObj(GObj*) and omGDispatchProc(GObjProcess*): the object
// manager running an object's update or one of its processes.

// Runs an object's update or process: a partner and what it made in the
// partner's place; anything else as it is, except that an enemy caught
// with a partner's inhale counts on that partner (the catch, in the
// enemy's own run, adds to gKirbyState.numberInhaling and makes the
// partner's slot its parent). `next`: what the object manager's call
// returns (the next object or process in its list), which it walks on
// with; a call left out returns it.
struct Luck {  // the same random numbers for it on every PC ("things")
    struct Numbers {
        uint32_t hard = 0;
        uint16_t soft = 0;
    };
    Luck(uint8_t* mem, uint32_t gobj);
    ~Luck();
    uint8_t* rdram;
    uint32_t slot = kSlots, saved = 0;
    uint16_t saved_soft = 0;
};
void run_object(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t next) {
    const Luck luck(rdram, gobj);
    auto skip = [&] { ctx->r2 = static_cast<gpr>(static_cast<int32_t>(next)); };
    if (g.stutter > 0 || smooch_holds(gobj) || far_holds(gobj) || step_waits(rdram, gobj)) {  // (step_waits: "in step") the moment's freeze when a Kirby goes down; a kiss (smooch)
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
        if (g.k[i].active) colour_slot(rdram, kSlotOf[i], true, g.k[i].person);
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
        if (slot < kSlots && word(rdram, kParentOf + 4 * slot) == own) colour_slot(rdram, slot, false, person);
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
        if (!g_options.on || !recoloured(lead) || !level_played(rdram)) return;
        if (slot == 0) {
            colour_slot(rdram, 0, true, lead);
        } else if (word(rdram, kParentOf + 4 * slot) == 0) {
            colour_slot(rdram, slot, false, lead);
        }
    };
    if (g.swapped || gobj == 0 || (!any_active() && lead == 0 && !halberd::online::own_games())) {
        original(rdram, ctx);
        if (g.swapped || gobj == 0) return;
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

bool moving_piece(uint8_t* rdram, uint32_t gobj, uint32_t& slot);  // ("moving pieces")
void piece_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot, uint32_t proc);

void around_update(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_run_update = original;
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    if (uint32_t slot = 0; moving_piece(rdram, gobj, slot)) return piece_run(rdram, ctx, original, gobj, slot, 0);
    run_object(rdram, ctx, original, gobj, gobj != 0 ? word(rdram, gobj + 4) : 0);  // GObj.next
}

void around_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_run_process = original;
    const uint32_t proc = static_cast<uint32_t>(ctx->r4);
    const uint32_t gobj = proc != 0 ? word(rdram, proc + kProcGObj) : 0;
    if (ride_process(rdram, ctx, proc, gobj)) {  // a rider in the Dedede ride's pose ("ride")
        ctx->r2 = static_cast<gpr>(static_cast<int32_t>(word(rdram, proc + 8)));
        return;
    }
    if (uint32_t slot = 0; moving_piece(rdram, gobj, slot)) return piece_run(rdram, ctx, original, gobj, slot, proc);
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
void around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (halberd::kirby_draw::drawing_visitor()) return original(rdram, ctx);  // (none of these)
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const int i = partner_of_gobj(gobj);
    if (scene_hides(rdram, i)) return;
    const bool partner = i != 0 && !g.k[i].globals.empty();
    if (g_options.on && !g.swapped && gobj != 0) {  // each player's colours, wherever they are
        if (recoloured(lead_person()) && gobj == word(rdram, kGObjOf)) colour_slot(rdram, 0, true, lead_person());
        if (partner) colour_slot(rdram, kSlotOf[i], true, g.k[i].person);
        if (i == 0) helper_colours(rdram, gobj);  // (a helper's Kirby is the lead's, "dedede")
    }
    if (partner) swap_region(rdram, i, kLight, kLightSize), halberd::kirby_draw::note_light(rdram, kSlotOf[i]);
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
    int person = 0;
    const uint32_t coloured = person_slot(rdram, gobj, person);
    ride_draw(rdram, gobj, true);  // a rider on its carrier's head ("ride")
    if (coloured != 0xFFFFFFFF) {
        draw_coloured(rdram, ctx, original, gobj, coloured, person);
    } else {
        original(rdram, ctx);
    }
    ride_draw(rdram, gobj, false);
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
void around_hurt(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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

// A hit list entry when the list or the shapes are full: the game would stop
// (an endless loop), so the entry is left out instead -- the caller gets a
// spare empty one.
void add_hit_entry(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, const HitList& list) {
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
    original(rdram, ctx);
}

// func_80111574 / func_801117BC / func_80111A04 (entry, owner): a body, a
// shot, an effect into the player hit lists.
void around_body(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t from = static_cast<uint32_t>(ctx->r4);
    add_hit_entry(rdram, ctx, original, kBodies);
    note_hit_template(kBodies, static_cast<uint32_t>(ctx->r2), from);
}
void around_shot(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t from = static_cast<uint32_t>(ctx->r4);
    add_hit_entry(rdram, ctx, original, kShots);
    note_hit_template(kShots, static_cast<uint32_t>(ctx->r2), from);
}
void around_effect(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t from = static_cast<uint32_t>(ctx->r4);
    add_hit_entry(rdram, ctx, original, kEffects);
    note_hit_template(kEffects, static_cast<uint32_t>(ctx->r2), from);
}

// func_8011D40C: Kirby is out (a pit, or no health) -- the level ends.
// While another Kirby plays on, a pit costs one health and brings the
// Kirby back by the others; with no health left it goes down (out at once).
void around_crush(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    // A partner that came in with the lead may stand under the door closing
    // behind them (5-4's fourth room; the game keeps its own Kirby clear of it):
    // to the lead instead of crushed.
    constexpr uint32_t kSqueezed[] = {0x8012E8A4, 0x8012E8A8, 0x8012E8AC, 0x8012E8B0};  // gKirbyState: ceiling, floor, right, left
    constexpr int kArriving = 150;
    if (g_options.on && g.swapped && g.frames < kArriving && !going_down(g.in) &&
        ((word(rdram, kSqueezed[0]) != 0 && word(rdram, kSqueezed[1]) != 0) || (word(rdram, kSqueezed[2]) != 0 && word(rdram, kSqueezed[3]) != 0))) {
        word(rdram, kSqueezed[0]) = word(rdram, kSqueezed[2]) = 0;
        g.k[g.in].squeezed = true;
        return;
    }
    original(rdram, ctx);
}

void around_lost(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (dedede_carries(rdram)) {  // everyone aboard King Dedede: the game's own
        original(rdram, ctx);
        return;
    }
    if (g_options.on && any_active() && !g.final_down) {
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
void around_death(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const int i = g.swapped ? g.in : 0;
    if (dedede_carries(rdram)) g.final_down = true;  // everyone aboard a helper: the game's own ("dedede")
    if (g_options.on && any_active() && !g.final_down && !going_down(i) && (i != 0 || first_playing(rdram) != 0)) {
        begin_down(rdram, ctx, i, word(rdram, kOmCurrentObj), true);
    } else if ((any_down() || g.song_pending) && !going_down(i)) {
        g.final_down = true;  // with the others down too: the level ends
    }
    original(rdram, ctx);
}

// func_801E0A74_ovl17: the last boss is made, by Kirby's own start in its
// fight (func_801DB1E0_ovl17). A partner's start would make one more.
void around_last_boss_made(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on) word(rdram, kShadow) = 0;  // (nobody's shadow is made there: the one from the room before)
    if (g_options.on && g.swapped) return;
    original(rdram, ctx);
}

// func_801DBA8C_ovl17: Kirby's frame in that fight. A partner's first one
// (it came in, or came back) puts it behind the lead, and it flies out to
// the side from there.
void around_last_boss_tick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on && g.swapped && g.in > 0) {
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
void around_last_boss_camera(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
    if (!g_options.on || word(rdram, kFight) == 2 || word(rdram, kLevelEnd) == 1) {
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
        const float angle = halberd::same::acos(std::clamp(dot(now, want), -1.0f, 1.0f));
        if (angle <= most) {
            now = want;
            return;
        }
        if (!square(want, now)) return;
        for (int c = 0; c < 3; c++) now[c] = now[c] * halberd::same::cos(most) + want[c] * halberd::same::sin(most);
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
    const float own = halberd::same::tan(picture * 0.5f * kRad);  // half its height, per unit of depth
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
    word(rdram, kPicture) = float_bits(2.0f * halberd::same::atan(own + cam.wider) / kRad);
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

bool path_point(uint8_t* rdram, const recomp_context* ctx, uint32_t node, float progress, float out[3]);  // ("spots")

struct RingCamera {
    bool on = false;      // going around a ring (from the first partner there until the lead leaves it)
    bool now = false;     // the game's camera runs for it (around_camera)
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
        x += w * halberd::same::cos(2.0f * kPi * g_ring.last[p]);
        z += w * halberd::same::sin(2.0f * kPi * g_ring.last[p]);
        along += w * moved[p];
        height += w * g_ring.pos[p][1];
    }
    if (!(sum > 0.0f)) {
        g_ring.on = false;
        return false;
    }
    g_ring.at += along / sum;
    const float clear = std::min(1.0f, std::sqrt(x * x + z * z) / sum / 0.3f);  // how clear their middle is
    const float off = ring_way(g_ring.at, halberd::same::atan2(z, x) / (2.0f * kPi));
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
    const float own = halberd::same::tan(picture * 0.5f * kRad) * kWide;  // half its width, per unit of depth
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
    word(rdram, state + 0x10) = float_bits(2.0f * halberd::same::atan((own + g_ring.wider) / kWide) / kRad);
}

// func_800FA438(slot, state): the camera's settings from the followed slot's
// piece of path, read with no check. On no piece of this room's path (a
// Kirby whose start has not run), the settings stay as they were.
void around_camera_node(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = static_cast<uint32_t>(ctx->r4);
    if (g_options.on && slot < kSlots) {
        const uint32_t node = word(rdram, kRailNode + 4 * slot);
        if (static_cast<int32_t>(node) < 0 || !node_ok(rdram, node)) return;
    }
    original(rdram, ctx);
}

// func_800FBA98: a level's camera, once a tick, for slot 0's place on its
// path: around a ring, the players' middle instead.
void around_camera(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!g_options.on) {
        g_ring.on = false;
        original(rdram, ctx);
        return;
    }
    const bool ring = g.swapped ? g_ring.on : ring_frame(rdram, ctx);  // (in a partner's window: as it was)
    if (!ring) {
        // (Its way along the path is read with no check either: not before
        // the lead stands on it, as a room begins.)
        if (const uint32_t node = word(rdram, kRailNode); static_cast<int32_t>(node) >= 0 && node_ok(rdram, node)) original(rdram, ctx);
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
void around_camera_focus(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
    if (!g_options.on || g.swapped || slot != 0 || out == 0) return;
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
void around_camera_limits(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = static_cast<uint32_t>(ctx->r4), out = static_cast<uint32_t>(ctx->r6);
    original(rdram, ctx);
    if (g_ring.now) {
        g.cam_node = -1;
        return;
    }
    if (!g_options.on || g.swapped || slot != 0 || out == 0) return;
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
void around_small_tree_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t cur = word(rdram, kOmCurrentObj);
    const uint32_t slot = cur != 0 ? word(rdram, cur + kGObjObjId) : kSlots;
    const float tree = slot < kSlots ? word_float(rdram, kHpArray + 4 * slot) : 0.0f, his = word_float(rdram, kWhispyHp);
    original(rdram, ctx);
    if (!g_options.on || slot >= kSlots) return;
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
// parent's). With Boss Health above 0 and partners playing, that
// health and the bar's grow by it for each (boss_health_factor).
void around_boss_health(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
    const int players = boss_players(rdram);
    boss_bar_started(rdram, cur, players);  // ("boss join")
    if (hp == 20 && fresh_elements(rdram)) g_boss_join.elements = true;
    if (g_options.on && g_options.boss_health > 0 && players > 1 && hp > 0 && cur != 0 && !g.swapped && !g_boss_join.count) {
        constexpr uint32_t kEntityHp = 0x800E7B20, kEntityHp2 = 0x800EA6E0, kEntityLink = 0x800EA520;
        const float factor = boss_health_factor(players);
        const uint32_t slot = word(rdram, cur + kGObjObjId);
        if (slot < kSlots) {
            const uint32_t link = word(rdram, kEntityLink + 4 * slot);
            const uint32_t sources[4] = {pix(rdram, slot) ? kPixHp : kEntityHp + 4 * slot, kEntityHp2 + 4 * slot,
                                         link < kSlots ? kEntityHp2 + 4 * link : kEntityHp + 4 * slot, kWhispyHp};
            for (uint32_t a : sources) {
                const float f = word_float(rdram, a);
                if (!(f > 0.0f) || static_cast<int32_t>(f) != hp || (a != kWhispyHp && whispy(rdram))) continue;
                if (!(cur == g.boss_gobj && word(rdram, a) == g.boss_hp_bits)) {  // not this boss's made-more health again
                    if (!g_boss_join.trees || !scale_whispy(rdram, slot, factor)) {
                        word(rdram, a) = float_bits(g_boss_join.elements ? scale_elements(rdram, factor) : a == kPixHp ? scale_pix(rdram, slot, factor) : std::round(f * factor));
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
