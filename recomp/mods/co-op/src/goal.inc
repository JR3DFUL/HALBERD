// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: the goal room's game, and room for more Kirbys among the game's objects.

// ---- the goal room's game for everyone
//
// Each Kirby runs the game (func_801F0050_ovl10: glide in, aim, charge,
// dive onto a prize, then the prizes go and the level ends). For more
// than one: the first to land waits for the others to land too (up to
// kGoalWait frames; one still aiming after kGoalPatience jumps then) before the prizes are given out and sent away, only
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

void around_goal_game(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on && g.swapped) {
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
void around_goal_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const int me = goal_kirby(rdram);
    if (!g_options.on || me < 0) {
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
void around_anim_wait(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!g_options.on || !any_active() || g_sleep == nullptr || !goal_room(rdram)) return;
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
    for (int n = 0; n < kGoalWait && waiting(); n++) {
        // One whose player has not jumped by kGoalPatience jumps by itself.
        for (int i = 1; i < kPlayers && n >= kGoalPatience; i++) {
            const uint32_t slot = kSlotOf[i];
            if (word(rdram, kJobKind + 4 * slot) != kKirbyJob) continue;
            if (word(rdram, kGoalState + 4 * slot) == 1) word(rdram, kGoalAimed + 4 * slot) = 1;
            if (word(rdram, kGoalState + 4 * slot) == 2 && n >= kGoalPatience + 25) word(rdram, kGoalJumped + 4 * slot) = 1;
        }
        call(rdram, ctx, g_sleep, 1);
    }
}

// request_track_general(job, from, to): the goal game's level end (job
// 0x28) is made once; the other Kirbys to finish get the same one. A
// Kirby's prize display (job 0x29, state 6) comes right before its
// clean-up loop: the prizes the others landed on leave the list until it
// sleeps (around_sleep).
void around_request_track(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool level_end = g_options.on && any_active() && ctx->r4 == 0x28 && ctx->r5 == 0x1E && ctx->r6 == 0x4F &&
                           goal_room(rdram);
    if (g_options.on && ctx->r4 == 0x29 && ctx->r5 == 0x1E && ctx->r6 == 0x50 && word(rdram, kGoalState) == 6 &&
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
    if (!g_options.on || g.swapped || !any_active() || !goal_room(rdram)) return false;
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
    static bool held = false;  // (its sleeps come back through around_sleep)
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
    if (me < 0 || !g_options.on || !any_active() || !goal_room(rdram)) return;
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

// ohSleep(frames): a goal Kirby's frame is over (goal_spot); after a
// clean-up loop, its prizes are put back. The goal room's camera (the prize
// wheel's process, func_801F11A8_ovl10) pans down once the lead's game is at
// its landing (D_800E9C60[0] 5): it waits, before and after its sleeps, while
// another Kirby has still to land (until the lead's own wait for them is
// over, around_anim_wait).
void around_sleep(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
    if (word(rdram, p.head) != 0 || p.size == 0 || !g_options.on) return;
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

// HS64_AObjPop and the other pools' own.
void around_pool_pop(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    for (SparePool& p : g_pools) fill_pool(rdram, p);
    original(rdram, ctx);
}

// gtlResetHeap: a frame's drawing memory. The scene sizes it for one Kirby;
// the last boss's fight with four needs more in every frame.
void around_heap_reset(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (g_options.on && level_played(rdram) && playing_count(rdram) != 0) larger_frame_memory(rdram);
}

// gtlCheckBuffers (trace only): how much of a frame's memory was used.
void around_heap_check(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
void around_om_init(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    for (SparePool& p : g_pools) {
        const uint32_t first = word(rdram, p.head), second = first != 0 ? word(rdram, first) : 0;
        p.given = 0;
        p.size = second > first ? second - first : 0;
    }
}

// func_80156050_ovl3: Kirby's action 0x46, going into a door. In a
// partner's turn it marks that partner to lead (level_frame).
// func_8011E438: the lead takes a boss's crystal and holds it up (action
// 0x48, the pose and the little dance that end a boss level). The
// partners do it too, beside the lead: the same call as each of them, at
// the lead's place on the path (drawn to the side, around_draw).
void around_crystal_pose(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_crystal_pose = original;
    original(rdram, ctx);
    if (g_options.on && g.swapped) {  // a partner's: the lead and the others follow (level_frame)
        if (!g.pose_lead_pending && !g.pose) {
            g.pose_lead_pending = true;
            g.pose_by = g.in;
        }
        return;
    }
    if (!g_options.on || going_down(0) || first_playing(rdram) == 0) return;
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

void around_door(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on && any_gulp()) gulp_door(rdram);  // (before its walk in picks the mouthful's)
    if (g_options.on && any_active()) g.door_in = 1;  // it walks in alone: the others come out with it
    if (g_options.on && g.swapped) {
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
// unless that partner goes into a door (around_door).
void around_door_target(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_options.on && !node_ok(rdram, static_cast<uint32_t>(ctx->r4))) {  // on no piece of this room's path: no door
        ctx->r2 = 0;
        return;
    }
    if (!g_options.on || !any_active()) {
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
void around_down_skip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram) >= 0) return;
    original(rdram, ctx);
}

// auSetBGMVolume(player, volume): a down's death leaves the level's song
// as it is (its death music plays on a player of its own, see "music").
void around_bgm_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (in_down(rdram) >= 0 && ctx->r4 == 0) {
        if (g_trace) fprintf(stdout, "[halberd] co-op trace: down: the level's song's volume left as it is\n");
        return;
    }
    original(rdram, ctx);
}

// play_music(player, song): a down's death plays no song (begin_down has
// the death music interrupt the level's).
void around_play_music(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (static_cast<uint32_t>(ctx->r5) == kDeathSong && in_down(rdram) >= 0) {
        ctx->r2 = 0;
        return;
    }
    if (g_trace && g_options.on) {
        const uint32_t syn = word(rdram, kNSyn);
        fprintf(stdout, "[halberd] co-op trace: music: play_music(%u, %d) (was %d; sample %u)\n", static_cast<uint32_t>(ctx->r4),
                static_cast<int32_t>(ctx->r5), static_cast<int32_t>(word(rdram, kSongNow)), syn != 0 ? word(rdram, syn + 0x2C) : 0u);
        fflush(stdout);
    }
    original(rdram, ctx);
}

// alAudioFrame: the death music and the level's song held or let go, before
// each audio frame (see "music").
void around_audio_frame(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    music_step(rdram, ctx);
    original(rdram, ctx);
}

// func_8002901C(player): a sequence player's event handler; it returns the
// microseconds to its next call. The level's player held: not run.
void around_seq_handler(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_music.held.load(std::memory_order_relaxed) && static_cast<uint32_t>(ctx->r4) == g_music.held_player) {
        ctx->r2 = kHeldCall;
        return;
    }
    original(rdram, ctx);
}

// n_alEnvmixerPull(pvoice, offset, cmd): one voice's mix. The level's
// player held: its voices are left out (they stand as they are).
void around_voice_pull(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
void around_seq_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
void around_sleep_forever(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
void around_hold_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r5), slot = static_cast<uint32_t>(ctx->r6);
    const uint32_t owner = (proc >> 24) == 0x80 ? word(rdram, proc + kProcGObj) : 0;
    const uint32_t at = (owner >> 24) == 0x80 ? word(rdram, owner + kGObjObjId) : kSlots;
    if (g_options.on && (any_active() || any_down() || g.final_down) && slot < kSlots && at < kSlots &&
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
void contact(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
void around_contact(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!things_on(rdram)) return contact(rdram, ctx, original);
    if (g_step_round) {  // (a run more: nothing touches anybody)
        for (uint32_t k = 0, o = static_cast<uint32_t>(ctx->r4); k < 0x1C && halberd::game_ram(o); k += 4) word(rdram, o + k) = 0;
        return void(ctx->r2 = 0);
    }
    if (thing_hit(rdram, ctx)) {  // ("things")
        if (g_view.on) view_leave(rdram);
        return;
    }
    const uint32_t slot = current_slot(rdram), out = static_cast<uint32_t>(ctx->r4);
    const float hp = slot < kSlots ? word_float(rdram, kHpOfSlot + 4 * slot) : 0.0f;
    contact(rdram, ctx, original);
    if (static_cast<uint32_t>(ctx->r2) != 0) thing_was_hit(rdram, out, hp);
}
void around_touch(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_touching = true;
    around_contact(rdram, ctx, original);
    g_touching = false;
}
void contact(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
void around_request_job(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    const int32_t slot = static_cast<int32_t>(ctx->r2);
    if (slot > 0 && static_cast<uint32_t>(slot) < kSlots) g_targets[slot] = {};
}
