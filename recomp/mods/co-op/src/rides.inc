// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: riding on each other and with King Dedede.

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
// drawn (around_draw), a little behind the Kirby under it, so a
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
    int far_pc = -1, far_pad = 0;  // or whom on another PC; -1 none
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
bool g_ride_free[kPlayers] = {};     // by person: in the game, not in a mouth (level_frame, before places may trade)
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
bool on_head(const Ride& r) { return r.carrier >= 0 || r.far_pc >= 0; }
bool riding(int p) {
    const int person = place_person(p);
    return person >= 0 && on_head(g_ride[person]);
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
    for (const Other& o : g_others) {
        if (other_carrier_pc(o) == halberd::online::session_me() && other_carrier_pad(o) == person) return true;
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
bool stack_has(int pc, int pad, int below_pc, int below_pad);
int ride_riders(int person) {
    int n = 0;
    for (const Other& o : g_others) n += stack_has(o.pc, o.pad, halberd::online::session_me(), person);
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
    if (!on_head(r)) return;
    if (r.far_pc >= 0) fprintf(stdout, "[halberd] co-op: player %c gets off PC %d's player %d (%s, %d frames)\n", 'A' + person, r.far_pc + 1, r.far_pad + 1, why, r.frames);
    else fprintf(stdout, "[halberd] co-op: player %c gets off player %c (%s, %d frames)\n", 'A' + person, 'A' + r.carrier, why, r.frames);
    fflush(stdout);
    r.far_pc = -1;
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

// ---- stacks over several PCs: who sits on whom, by PC and player

// The one (pc, pad) rides on; false if on nobody.
bool stack_below(int pc, int pad, int& to_pc, int& to_pad) {
    if (pc == halberd::online::session_me() || !halberd::online::own_games()) {
        if (pad < 0 || pad >= kPlayers) return false;
        const Ride& r = g_ride[pad];
        if (r.far_pc >= 0) return to_pc = r.far_pc, to_pad = r.far_pad, true;
        return r.carrier >= 0 ? (to_pc = pc, to_pad = r.carrier, true) : false;
    }
    const Other* o = other(pc, pad);
    if (o == nullptr || other_carrier_pc(*o) == 0xFF) return false;
    return to_pc = other_carrier_pc(*o), to_pad = other_carrier_pad(*o), true;
}
constexpr int kTallest = halberd::online::kSeats;
bool stack_has(int pc, int pad, int below_pc, int below_pad) {
    for (int n = 0; n < kTallest && stack_below(pc, pad, pc, pad); n++) {
        if (pc == below_pc && pad == below_pad) return true;
    }
    return false;
}
void stack_bottom(int& pc, int& pad) {
    for (int n = 0; n < kTallest && stack_below(pc, pad, pc, pad); n++) {}
}
bool same_stack(int pc, int pad, int person) {
    int here = halberd::online::session_me();
    if (person < 0) return false;
    stack_bottom(pc, pad);
    stack_bottom(here, person);
    return pc == here && pad == person;
}
float stack_top(uint8_t* rdram, int pc, int pad) {
    if (pc != halberd::online::session_me()) {
        const Other* o = other(pc, pad);
        const float top = o != nullptr ? info_float(o->info[3], kRideHeight) : kRideHeight;
        return top > 0.25f * kRideHeight && top < 2.0f * kRideHeight ? top : kRideHeight;
    }
    const int p = ride_place(pad);
    return p >= 0 ? ride_height(rdram, ride_gobj(rdram, p)) : kRideHeight;
}
// Where the feet of one in a stack are, from its bottom up: each on the head
// of the one below, a little behind it as drawn (`leans`). And the stack's way.
bool stack_feet(uint8_t* rdram, int pc, int pad, bool leans, float out[3], float& yaw, int depth = 0) {
    int below_pc = 0, below_pad = 0;
    if (depth < kTallest && stack_below(pc, pad, below_pc, below_pad) && stack_feet(rdram, below_pc, below_pad, leans, out, yaw, depth + 1)) {
        out[1] += stack_top(rdram, below_pc, below_pad);
        if (leans) out[0] -= kRideBack * halberd::same::sin(yaw), out[2] -= kRideBack * halberd::same::cos(yaw);
        return std::isfinite(out[0] + out[1] + out[2]);
    }
    if (pc != halberd::online::session_me()) {
        const Other* o = other(pc, pad);
        if (o == nullptr) return false;
        for (int k = 0; k < 3; k++) out[k] = o->pos[k];
        yaw = info_float(o->info[4], o->angle);
        return true;
    }
    const int p = ride_place(pad);
    if (p < 0) return false;
    for (int k = 0; k < 3; k++) out[k] = word_float(rdram, kPosOf[k] + 4 * ride_slot(p));
    yaw = word_float(rdram, kHeading + 4 * ride_slot(p));
    return std::isfinite(out[0] + out[1] + out[2] + yaw);
}

void ride_pin_at(uint8_t* rdram, const float foot[3], bool landing) {
    float d[3];
    for (int k = 0; k < 3; k++) d[k] = foot[k] - word_float(rdram, kPositionState + 0x04 + 4 * k);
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

// The rider, in its turn (slot 0, its globals in place): on carrier c.
void ride_pin(uint8_t* rdram, int c, bool landing = false) {
    const uint32_t cs = ride_slot(c);
    const int person = place_person(g.swapped ? g.in : 0);
    const float seat = person >= 0 ? g_ride[person].seat : -1.0f;
    const float height = seat >= 0.0f ? seat : ride_height(rdram, ride_gobj(rdram, c));
    float foot[3];
    for (int k = 0; k < 3; k++) foot[k] = word_float(rdram, kPosOf[k] + 4 * cs) + (k == 1 ? height : 0.0f);
    if (!std::isfinite(foot[0] + foot[1] + foot[2])) return;
    // (the carrier's piece of path once it has one here: one just made for a
    // new room has none, -1, until its start runs; this turn's hit test reads it)
    if (node_ok(rdram, word(rdram, kRailNode + 4 * cs))) {
        for (uint32_t a : kRailNodes) word(rdram, a) = word(rdram, a + 4 * cs);
    }
    ride_pin_at(rdram, foot, landing);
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
    float at[3], yaw;
    const int person = place_person(p);
    if (person < 0 || !stack_feet(rdram, halberd::online::session_me(), person, true, at, yaw)) {
        for (int k = 0; k < 3; k++) at[k] = word_float(rdram, kPosOf[k] + 4 * ride_slot(p));
    }
    x = at[0], z = at[2];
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
        const float yaw = word_float(rdram, kAngleY + 4 * cs), fx = halberd::same::sin(yaw), fz = halberd::same::cos(yaw);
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

// Rider `person` in its turn on the head of one of another PC.
void ride_far_turn(uint8_t* rdram, const recomp_context* ctx, int person) {
    Ride& me = g_ride[person];
    const uint8_t own = byte_at(rdram, kKirbyAction);
    if (listed(kRideWalks, own) && byte_at(rdram, kKsPrevAction) == kRideAbility) {  // (as in ride_turn)
        word(rdram, kKsActionChange) = 0;
        byte_at(rdram, kKsPrevAction) = own;
        byte_at(rdram, kKirbyAction) = 1;
    }
    const uint8_t action = byte_at(rdram, kKirbyAction);
    const Other* o = other(me.far_pc, me.far_pad);
    const char* why = nullptr;
    if (!g_ride_on || !g_ride_free[person] || o == nullptr) why = "gone";
    else if (me.frames > 0 && !listed(kRideActions, action)) why = action == 5 ? "a jump" : action >= 0x15 && action <= 0x17 ? "hurt" : "its own move";
    else if ((word(rdram, kInWater) & 6) != 0 || byte_at(rdram, kKsScripted) != 0) why = "water or a scene";
    else if (word(rdram, kKsCeiling) != 0) why = "a ceiling";
    else if ((o->info[0] & kInfoCarries) == 0) why = "the carrier's move";
    for (const Other& q : g_others) {  // (two came down on one head: the first PC's stays)
        if (me.frames > 10 && other_carrier_pc(q) == me.far_pc && other_carrier_pad(q) == me.far_pad && q.pc < halberd::online::session_me()) why = "another sits there";
    }
    float foot[3], yaw;
    if (why == nullptr && !stack_feet(rdram, halberd::online::session_me(), person, false, foot, yaw)) why = "gone";
    if (why != nullptr) {
        ride_end(person, why);
        return;
    }
    if (const uint32_t node = o->info[1]; node_ok(rdram, node)) {
        word(rdram, kRailNodes[0]) = node;
        word(rdram, kRailNodes[2]) = float_bits(info_float(o->info[2], 0.0f));
    }
    ride_pin_at(rdram, foot, me.frames == 0);
    if (action != kRideAbility) {
        word(rdram, kFacing) = float_bits((o->info[0] & kInfoLeft) != 0 ? -1.0f : 1.0f);
        word(rdram, kHeading) = word(rdram, kAngleY) = float_bits(yaw);
    }
    me.frames++;
    ride_sit(rdram, ctx, person);
}
// It comes down onto the head of one of another PC (as ride_lands).
bool ride_far_lands(uint8_t* rdram, int person, const Other& o) {
    const int here = halberd::online::session_me();
    if ((o.info[0] & kInfoStill) == 0 || stack_has(o.pc, o.pad, here, person)) return false;
    for (const Ride& r : g_ride) {
        if (r.far_pc == o.pc && r.far_pad == o.pad) return false;
    }
    for (const Other& q : g_others) {
        if (other_carrier_pc(q) == o.pc && other_carrier_pad(q) == o.pad) return false;
    }
    float me[3], at[3], yaw;
    if (!stack_feet(rdram, here, person, true, me, yaw) || !stack_feet(rdram, o.pc, o.pad, true, at, yaw)) return false;
    const float across = std::sqrt((me[0] - at[0]) * (me[0] - at[0]) + (me[2] - at[2]) * (me[2] - at[2]));
    const float top = at[1] + stack_top(rdram, o.pc, o.pad), before = word_float(rdram, kCurPosY), now = word_float(rdram, kPosY);
    return before >= top - kRideWindow && now <= top + kRideWindow && across < kRideReach;
}

// Kirby r's collision this frame, in its turn: on a head, or landing on one.
void ride_turn(uint8_t* rdram, const recomp_context* ctx) {
    const int r = g.swapped ? g.in : 0;
    const int person = place_person(r);
    if (person < 0) return;
    Ride& me = g_ride[person];
    if (me.far_pc >= 0) {
        ride_far_turn(rdram, ctx, person);
        return;
    }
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
    // Test aid: HALBERD_COOP_TEST_TOWER=<update>: from then on everyone lands on
    // the next head without a jump, up to one tower of all PCs' Kirbys.
    static const int tower = std::getenv("HALBERD_COOP_TEST_TOWER") != nullptr ? std::atoi(std::getenv("HALBERD_COOP_TEST_TOWER")) : 0;
    static int turns = 0;
    if (tower > 0 && g_ride_on && g_ride_free[person] && ++turns > tower && word(rdram, kOnGround) != 0) {
        if (person > 0 && ride_place(person - 1) >= 0 && g_ride_free[person - 1]) {
            me.carrier = person - 1;
            me.gobj = ride_gobj(rdram, r), me.carrier_gobj = ride_gobj(rdram, ride_place(person - 1));
        } else if (const int pc = halberd::online::session_me(); person == 0 && pc > 0) {
            for (const Other& o : g_others) {
                if (o.pc >= pc || stack_has(o.pc, o.pad, pc, person)) continue;
                bool top = true;
                for (const Other& q : g_others) top = top && !(other_carrier_pc(q) == o.pc && other_carrier_pad(q) == o.pad) && !(q.pc == o.pc && q.pad > o.pad);
                if (top && (me.far_pc < 0 || o.pc > me.far_pc)) me.far_pc = o.pc, me.far_pad = o.pad, me.gobj = ride_gobj(rdram, r);
            }
        }
        if (on_head(me)) {
            me.frames = 0;
            return;
        }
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
    for (const Other& o : g_others) {
        if (!ride_far_lands(rdram, person, o)) continue;
        me.far_pc = o.pc, me.far_pad = o.pad;
        me.gobj = ride_gobj(rdram, r);
        me.frames = 0;
        word(rdram, kKsTurning) &= ~1u;
        word(rdram, kKsTurnDirection) = 0;
        fprintf(stdout, "[halberd] co-op: player %c rides on PC %d's player %d\n", 'A' + person, o.pc + 1, o.pad + 1);
        fflush(stdout);
        ride_far_turn(rdram, ctx, person);
        return;
    }
}

// Kirby in its turn floating (before the float's handler counts its
// timer down a frame, func_80170D88_ovl3): [enhancements]
// Piggyback Flight Exhaustion percent of a frame more for each Kirby on it
// (fractions carried to the next frame), so at 100 with 1, 2, 3 on it the
// float lasts 1/2, 1/3, 1/4 as long; its tired flap (at exactly kTiredAt)
// still comes. Infinite flight wins; at 0, no such thing.
float g_float_debt[kPlayers] = {};
void ride_float(uint8_t* rdram) {
    const int percent = g_options.flight_exhaustion;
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

// Once a frame (level_frame, outside the windows): who may ride or carry,
// and the rides whose Kirbys went.
void update_ride(uint8_t* rdram) {
    const bool level = g_options.on && level_played(rdram) && word(rdram, kJobKind) == kKirbyJob;
    const bool in_level = g_options.on && level_played(rdram);
    const bool rooms = level && (any_active() || !g_others.empty()) && !g.pose && !goal_room(rdram);  // (a room, or one to the next)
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
        if (r.far_pc >= 0) {
            const int p = ride_place(person);
            if (p < 0 || ride_gobj(rdram, p) != r.gobj || !g_ride_free[person] || other(r.far_pc, r.far_pad) == nullptr) ride_end(person, "gone");
            else if (p != 0) g.k[p].offscreen_frames = g.k[p].far_frames = 0;
            continue;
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
    if (person < 0 || !on_head(g_ride[person])) return;
    if (ride_byte(rdram, p, kKirbyAction) == kRideAbility) {
        const int carrier = g_ride[person].carrier < 0 ? -1 : ride_place(g_ride[person].carrier);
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
    const float under[3] = {word_float(rdram, kirby + kDObjPosX), ky * halberd::same::cos(lean) - kz * halberd::same::sin(lean),
                            ky * halberd::same::sin(lean) + kz * halberd::same::cos(lean)};
    float off[3];
    for (uint32_t k = 0; k < 3; k++) {
        off[k] = word_float(rdram, dobj + kDObjScale + 4 * k) *
                 (word_float(rdram, n1 + kDObjPosX + 4 * k) + word_float(rdram, n2 + kDObjPosX + 4 * k) +
                  word_float(rdram, n3 + kDObjPosX + 4 * k) + under[k]);
    }
    const float yaw = word_float(rdram, dobj + kDObjAngleY), c = halberd::same::cos(yaw), sn = halberd::same::sin(yaw);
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

// Kirby's draw (around_draw), before and after: a rider is drawn on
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
    if (person < 0) return false;
    if (int base = ride_bottom(person); g_ride[base].far_pc >= 0) {  // its stack stands on another PC's Kirby
        const uint32_t d = word(rdram, gobj + kGObjDObj);
        float feet[3], yaw;
        if (d == 0 || !stack_feet(rdram, halberd::online::session_me(), person, true, feet, yaw)) return false;
        s.dobj = d;
        for (uint32_t k = 0; k < 3; k++) {
            s.saved[k] = word(rdram, d + kDObjPosX + 4 * k);
            word(rdram, d + kDObjPosX + 4 * k) = float_bits(feet[k]);
        }
        s.saved[3] = word(rdram, d + kDObjAngleY);
        if (ride_byte(rdram, r, kKirbyAction) != kRideAbility) word(rdram, d + kDObjAngleY) = float_bits(yaw);
        if (g_ride[person].pose == gobj) ride_draw_pose(rdram, d, feet);
        return true;
    }
    if (g_ride[person].carrier < 0 || (!g_ride_on && !g_ride[person].through)) return false;
    // From the bottom of its stack (drawn where it is, a partner to the
    // side as around_draw puts it) up: each a carrier's height higher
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
        at[0] -= kRideBack * halberd::same::sin(yaw);
        at[2] -= kRideBack * halberd::same::cos(yaw);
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

// An object's process about to run (around_process, outside the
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
        // (the lead once its own start has put it on the room's path: the game's
        // camera reads its piece of path, func_800FA438, and crashed on none, -1)
        if (rp == 0 && (static_cast<int32_t>(word(rdram, kRailNode)) < 0 || !node_ok(rdram, word(rdram, kRailNode)))) return false;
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
    if (on_head(me) && (standing || me.through)) {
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

// What this PC says of a Kirby of its own, with its pose (others: Info).
Info other_info(uint8_t* rdram, uint32_t slot, int) {
    Info info{};
    const int p = place_of_slot(slot), person = place_person(p);
    int pc = 0xFF, pad = 0xFF;
    if (person < 0 || !stack_below(halberd::online::session_me(), person, pc, pad)) pc = pad = 0xFF;
    uint32_t bits = touch_info(rdram, slot) | static_cast<uint32_t>(pc) << 8 | static_cast<uint32_t>(pad & 0x7F) << 16;
    const uint8_t action = static_cast<uint8_t>(ks_get(rdram, p, kKirbyAction, 1));
    const bool itself = person >= 0 && other_plays(rdram, p) && !held(p) && g_ride_on && health(rdram, p) > 0.0f && ks_get(rdram, p, kKsScripted, 1) == 0 &&
                        (word(rdram, kInWater + 4 * slot) & 6) == 0 && !is_scene_action(word(rdram, kFuncOf + 4 * slot));
    if (itself && !listed(kCarryNot, action)) bits |= kInfoCarries;
    if (itself && word(rdram, kOnGround + 4 * slot) != 0 && std::fabs(word_float(rdram, kPathSpeed + 4 * slot)) < kRideStill && listed(kCarryStart, action) && !carrying(person)) bits |= kInfoStill;
    if (word_float(rdram, kFacing + 4 * slot) < 0.0f) bits |= kInfoLeft;
    if (person >= 0 && other_plays(rdram, p) && gulp_free(rdram, p) && inhales(rdram, p)) bits |= kInfoInhales;
    const uint32_t under = ks_get(rdram, p, kStandsOn, 1);
    if (under < 0x14 && word(rdram, kGrounded + 4 * slot) == 1 && person >= 0 && !on_head(g_ride[person]) && other_plays(rdram, p) && !held(p)) bits |= under + 1 << kInfoPieceAt;
    info[0] = bits;
    static uint32_t seen[kPlayers] = {};
    if (g_trace && person >= 0 && (seen[person] ^ bits) != 0) {
        seen[person] = bits;
        fprintf(stdout, "[halberd] co-op trace: others: player %d says %X (action %u, rides %d, func %08X, scripted %u, frame %d)\n", person + 1, bits, action, g_ride_on, word(rdram, kFuncOf + 4 * slot),
                ks_get(rdram, p, kKsScripted, 1), g.frames);
        fflush(stdout);
    }
    info[1] = word(rdram, kRailNode + 4 * slot);
    info[2] = word(rdram, kRailProgress + 4 * slot);
    info[3] = float_bits(ride_height(rdram, word(rdram, kGObjOf + 4 * slot)));
    info[4] = word(rdram, kHeading + 4 * slot);
    return info;
}
// Before the others are drawn: those in a stack stand where it has them.
void others_stacked(uint8_t* rdram) {
    if (g_others.empty()) return;
    g_others = halberd::visitors::others();
    const int me = halberd::online::session_me();
    for (const Other& o : g_others) {
        bool taken = false;  // (in a mouth here: update_far_gulp has it)
        for (const FarGulp& f : g_far_gulps) taken = taken || (f.on && f.pc == o.pc && f.pad == o.pad);
        if (taken) continue;
        int pc = 0, pad = 0;
        bool stacked = stack_below(o.pc, o.pad, pc, pad);
        for (const Ride& r : g_ride) stacked = stacked || (r.far_pc == o.pc && r.far_pad == o.pad);
        for (const Other& q : g_others) stacked = stacked || (other_carrier_pc(q) == o.pc && other_carrier_pad(q) == o.pad);
        float at[3], yaw;
        const bool ok = stacked && o.pc != me && stack_feet(rdram, o.pc, o.pad, true, at, yaw);
        halberd::visitors::place_at(o.pc, o.pad, ok ? at : nullptr);
    }
}

// The place the Kirby at `place` rides on; -1 if none (smooch).
int ride_under(int place) {
    const int person = place_person(place);
    return person >= 0 && g_ride[person].carrier >= 0 ? ride_place(g_ride[person].carrier) : -1;
}

// func_801529C0_ovl3: Kirby's collision commit, each frame in its turn
// (the actions' handlers, func_80153984_ovl3): a rider is put on its
// carrier's head, on the ground ("ride").
void around_ground(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!g_options.on || !g_ride_on) return;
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
// carried (a partner starts as plain Kirby, around_area_kind) and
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
    return g_options.on && !g.swapped && level_played(rdram) &&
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
    colour_slot(rdram, slot, true, lead_person());
}

// Who gets on a helper's ride: the Kirby that walks up to it, in its own
// colours. The game's helpers wait for slot 0 on a node of the level's path;
// another player there (of a piggyback stack the one on the ground, not a
// lead on its head) leads from the next frame, and is claimed then. True:
// the helper waits this frame.
constexpr float kBoardsAfter = 40.0f;
bool boards_another(uint8_t* rdram, uint32_t node) {
    if (!g_options.on || g.swapped || !any_active() || g_dedede.mode != 0 || !level_played(rdram) ||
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
        came[i] = halberd::same::hypot(x - from[p][0], z - from[p][1]) > kBoardsAfter;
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
    return g_options.on && !g.swapped && level_played(rdram) && word(rdram, kJobKind) == kKirbyJob &&
           word(rdram, kFuncOf) == kHelperWatched;
}

// The lead getting on a helper's ride: Kirby's own move ("Kirby gets on";
// Dedede's object is the lead's from when he runs in).
bool lead_boards(uint8_t* rdram) {
    const uint32_t action = word(rdram, kFuncOf), model = word(rdram, kModelIdOf);
    if (!g_options.on || g.swapped || !level_played(rdram) || word(rdram, kJobKind) != kKirbyJob) return false;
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
        const float push = std::max(halberd::same::hypot(static_cast<float>(p.x), static_cast<float>(p.y)), (p.held & kDirections) != 0 ? 80.0f : 0.0f);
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
    out[0] = -halberd::same::sin(yaw) * kStackBack * n;
    out[1] = kStackStep * n;
    out[2] = -halberd::same::cos(yaw) * kStackBack * n;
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

// Once a frame (level_frame, after the scenes): who rides, where each is.
void update_dedede(uint8_t* rdram, const recomp_context* ctx) {
    Dedede& d = g_dedede;
    const uint16_t actions = half(rdram, kHelperMode + 2);
    const uint32_t model = word(rdram, kModelIdOf);
    const bool free = !going_down(0) && g_options.on && !g.swapped && level_played(rdram) &&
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
    for (const uint32_t slot : {0u, kSlotOf[i]}) {  // player 1's own colours again (colour_slot recolours the others)
        const int person = slot == 0 ? lead_person() : g.k[i].person;
        if (person == 0) own_model(rdram, slot);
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

// After a Kirby's draw (around_draw): the riders. The lead's model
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

// func_800F8560: the area's kind. In a partner's start (func_8011C720) a
// helper's area (Dedede, Waddle Dee's vehicles) is a plain one: only the
// lead is carried ("dedede").
void around_area_kind(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const uint32_t kind = static_cast<uint32_t>(ctx->r2) & 0xFFFF;
    if (g_options.on && g.swapped && (kind == kAreaDedede || (kind >= kAreaVehicleFirst && kind <= kAreaVehicleLast))) ctx->r2 = 0;
}

// change_kirby_hp(delta): the lead's health. While a helper carries the
// lead (Dedede, Waddle Dee's vehicles), a hit costs every Kirby aboard
// as much, once. One left with none goes down and the ride goes on; if
// that is the lead, a rider with health left takes the lead's place first
// (dedede_swap), so the game's own death comes only when nobody has any.
void around_change_hp(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const float delta = ctx->f12.fl;
    if (g_options.on && delta > 0.0f && !goal_room(rdram)) g.k[g.swapped ? g.in : 0].meal = delta;  // ("share")
    constexpr uint32_t kKsCandyHit = 0x8012E828;  // gKirbyState.unk68: 3, the hit is given back (gKirbyHp += 1 first)
    bool any = false;
    for_partners([&](int i) { any = any || g_dedede.aboard[i]; });
    if (!g_options.on || g.swapped || !(delta < 0.0f) || !any || g_dedede.boarding || !dedede_carries(rdram) || half(rdram, kKsCandyHit) == 3) {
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

// The helpers that wait for Kirby on a node of the path: for any player.
template <uint32_t kNode>
void around_boarding(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!boards_another(rdram, kNode)) original(rdram, ctx);
}

// A level frame, before its objects update.
void around_level_frame(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    others_frame(rdram, ctx);
    level_frame(rdram, ctx);
    // The shapes of the hit lists, which are made anew now. The game leaves that
    // to Kirby's own update (func_80111534): with him held (in a mouth, a kiss)
    // what he had made went on adding to them until they were full.
    word(rdram, kShapeCount) = 0;
    original(rdram, ctx);
}
// A game from the file select: no one carries a power.
void around_new_game(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    new_game(rdram, ctx);
    original(rdram, ctx);
}
