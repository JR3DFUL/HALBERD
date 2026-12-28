// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: where partners stand, and power stars.

// ---------------------------------------------------------------- spots
//
// A partner made on the lead's spot (a level's start, a new room, a join)
// is put at once where it stands beside the lead, instead of walking out
// of the lead (step_out): at its scene place's side (kScenePlaces, where a
// scene draws it) along the lead's piece of path (func_800F98EC moves a
// slot along it, func_800F9020 gives a point of it), at the lead's height
// above the path. A wall, a closed door or a door's way out between the two
// (open_between) rules a side out. In its first windows it is put there after each
// catch_up (run_object), so it is there from its first drawn frame. When
// the lead's scene ends (a new room's walk out of its door: the partners
// hidden, drawn beside the lead) it is put there and drawn from where its
// copy was, easing onto its spot (kGlideFrames). Where neither side has
// path, the ground there is not level with the lead's, or it is falling
// soon after (kSpotWatch: a gap the path crosses), it steps out as before.
// In a boss's arena with stepping stones (4-5's lava, kStones) each takes
// a stone of its own, and none steps out there.

recomp_func_t* g_path_move = nullptr;   // func_800F98EC(slot, distance): along its path (returns nonzero at its end)
recomp_func_t* g_path_point = nullptr;  // func_800F9020(Vector*, node, progress): the path's point there
recomp_func_t* g_wall_hit = nullptr;    // func_80103AA0(from, to, normal, 5 results): a wall there, the room's or a moving piece's
recomp_func_t* g_warp_hit = nullptr;    // func_80104AB4(from, to, 1, 8, result): the plane a Kirby leaves the room through
constexpr uint32_t kPathPoint = 0x80EFFEC0;  // (the Vector func_800F9020 writes)
constexpr uint32_t kWayFrom = 0x80EFFEA0, kWayTo = 0x80EFFEB0;  // the two Vectors of open_between
constexpr float kBodyMiddle = 14.0f, kBodyHalf = 14.0f;         // a Kirby's middle above its feet, and half its width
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

// Nothing between a Kirby at `from` and one at `to` (feet): no wall, no
// closed door, not the plane behind a door that takes a Kirby back a room.
bool open_between(uint8_t* rdram, const recomp_context* ctx, const float from[3], const float to[3]) {
    if (g_wall_hit == nullptr || g_warp_hit == nullptr) return true;
    float d[2] = {to[0] - from[0], to[2] - from[2]};
    if (!unit(d[0], d[1])) return true;
    const float a[3] = {from[0], from[1] + kBodyMiddle, from[2]};
    const float b[3] = {to[0] + d[0] * kBodyHalf, to[1] + kBodyMiddle, to[2] + d[1] * kBodyHalf};
    for (uint32_t k = 0; k < 3; k++) {
        word(rdram, kWayFrom + 4 * k) = float_bits(a[k]);
        word(rdram, kWayTo + 4 * k) = float_bits(b[k]);
    }
    recomp_context c = *ctx;  // (their results are left out: no address for each, in the fifth argument on)
    c.r29 = ADD32(c.r29, -0x20);
    for (uint32_t k = 0x10; k < 0x20; k += 4) word(rdram, static_cast<uint32_t>(c.r29) + k) = 0;
    return call(rdram, &c, g_wall_hit, kWayFrom, kWayTo) == 0 && call(rdram, &c, g_warp_hit, kWayFrom, kWayTo, 1, 8) == 0;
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
    if (std::fabs(got - want) > 4.0f || std::fabs(out.pos[1] - base[1]) > kSpotRise) return false;
    const float lead[3] = {word_float(rdram, kPosX), word_float(rdram, kPosY), word_float(rdram, kPosZ)};
    const float there[3] = {out.pos[0], lead[1] + (out.pos[1] - base[1]), out.pos[2]};
    return open_between(rdram, ctx, lead, there);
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
        s.pending = !placed && in_air(rdram, 0);  // (falling in with the lead, down a shaft: once they stand, spot_frame)
        spot_trace(i, placed, "as it starts");
    }
}

// Partner i falls in with the lead: it takes its spot when they land (no
// walking out of the lead yet).
bool spot_waits(int i) {
    return g_spot[i].pending;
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
        return halberd::same::hypot(word_float(rdram, kPosX + 4 * kSlotOf[i]) - base[0], word_float(rdram, kPosZ + 4 * kSlotOf[i]) - base[2]);
    };
    static constexpr float kPlaces[] = {-kHisRoom, kHisRoom, -kHisRoom - kSceneWidth, kHisRoom + kSceneWidth, kHisRoom + 2.0f * kSceneWidth};
    bool taken[std::size(kPlaces)] = {};
    for_partners([&](int i) {
        if (!playing(rdram, i) || held(i) || g.k[i].ret.active || g.k[i].fresh_windows > 0 || !(from_him(i) < kHisRoom - 6.0f)) return;
        for (size_t k = 0; k < std::size(kPlaces); k++) {
            PathAt at;
            if (taken[k] || !path_from(rdram, ctx, 0, node, progress, kPlaces[k], at) || !open_between(rdram, ctx, base, at.pos)) continue;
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

// Once a level frame (level_frame, after scene_frame): those still to be
// put at their spots, the glide, the watch.
void spot_frame(uint8_t* rdram, const recomp_context* ctx) {
    const bool level = g_options.on && level_played(rdram) && word(rdram, kJobKind) == kKirbyJob;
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
        if (!s.after_scene && in_air(rdram, 0) && k.stacked && !g.people[std::max(0, k.person)].own && !g.people[lead_person()].own) return;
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

// Partner i's draw (around_draw): where its glide has it.
void spot_glide(int i, uint8_t* rdram, uint32_t dobj) {
    const Spot& s = g_spot[i];
    if (dobj == 0 || s.glide_frames <= 0) return;
    float t = static_cast<float>(s.glide_frames) / static_cast<float>(kGlideFrames);
    t = t * t * (3.0f - 2.0f * t);
    word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + s.glide[0] * t);
    word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + s.glide[1] * t);
    word(rdram, dobj + kDObjPosZ - 4) = float_bits(word_float(rdram, dobj + kDObjPosZ - 4) + s.glide[2] * t);  // (y)
}

// func_800A2CE4: a game from the file select (no one has a power yet).
void new_game(uint8_t*, recomp_context*) {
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
//     makes one (around_held). Two such things from two Kirbys that
//     meet in flight make the combined star there, on the loose. Powers
//     combine by the game's own table (func_8011E1E8); a thing with no
//     power combines with nothing (func_801A0244_ovl7). With a combined
//     power on either side the two swap a power (trade): one of the
//     pair, at random, makes way for the other's (or one of the other's
//     pair), and what is left over is a star on the loose. In the game no two
//     such things are about at once, so neither tests the other.
//   - Anything spat or thrown is inhaled out of the air by another Kirby, as
//     the game has a Kirby inhale what stands there (func_8019F650_ovl7, the
//     hit test's 3): it is that Kirby's, and on its way to its mouth.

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
struct FarMeet {  // a star held up here that one thrown on another PC met, by its slot
    Meet meet;
    int updates = 0;  // it still counts
    int pc = 0, pad = 0;  // whose star it was
    uint32_t power = 0;
} g_far_meet[kSlots];
void power_back(int pc, int pad, int to, uint32_t power);  // ("shows")

bool stands_in(uint32_t slot);  // ("gulp", "others"): for a Kirby in a mouth, or spat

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

// The star with a power Kirby i holds up, 0: none.
uint32_t carried_power(uint8_t* rdram, uint32_t slot);
uint32_t held_up(uint8_t* rdram, int i) {
    for (uint32_t s = 1; s < kSlots; s++) {
        if (power_star(rdram, s) && word(rdram, kUpdateOf + 4 * s) == kHeldUpdate && word(rdram, kParentOf + 4 * s) == kSlotOf[i] && word(rdram, kHitEvent + 4 * s) == 0 && carried_power(rdram, s) != 0) return s;
    }
    return 0;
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

constexpr uint32_t kObjFlags = 0x800DD8D0;   // D_800DD8D0, per slot
constexpr uint32_t kNoUpdate = 8, kNoMove = 4;
constexpr uint32_t kTurnY = 0x800E41D0, kTurnX = 0x800E4010, kTurnZ = 0x800E4390;  // gEntitiesAngle*Array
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
// The copies, one a player, after the Kirby models and below 0x80AF8000
// (their palettes, kirby_draw.hpp). The model takes the first kStarModelBytes of
// a copy (it is 0x508); the lists and lights added sit after it.
constexpr uint32_t kStarCopies = 0x80AF0400, kStarCopyBytes = 0x1000, kStarModelBytes = 0xE00;
constexpr uint32_t kStarSetLights = kStarModelBytes, kStarGameLights = kStarModelBytes + 0x30;
constexpr uint32_t kStarLight = kStarModelBytes + 0x60, kStarAmbient = kStarModelBytes + 0x70, kStarGlintLight = kStarModelBytes + 0x80;
static_assert(kStarCopies >= halberd::kirby_draw::kModelsEnd);
static_assert(kStarCopies + kStarCopyBytes * kPlayers <= halberd::kirby_draw::kPalettes);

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
    const float cs = halberd::same::cos(spin), sn = halberd::same::sin(spin);
    const float y[3] = {u[0] * cs + w[0] * sn, u[1] * cs + w[1] * sn, u[2] * cs + w[2] * sn};
    const float p = halberd::same::atan2(-d[2], std::sqrt(d[0] * d[0] + d[1] * d[1]));
    const float h = d[0] * d[0] + d[1] * d[1] > 1e-8f ? halberd::same::atan2(d[1], d[0]) : 0.0f;
    const float cp = halberd::same::cos(p), sp = halberd::same::sin(p), ch = halberd::same::cos(h), sh = halberd::same::sin(h);
    const float q[3] = {ch * y[0] + sh * y[1], -sh * y[0] + ch * y[1], y[2]};  // Rz(h)^T y
    const float r = halberd::same::atan2(sp * q[0] + cp * q[2], q[1]);                   // (Ry(p)^T q).z, .y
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

// Once a level frame (level_frame): the test aids below, and the stars in the trace.
//   HALBERD_COOP_TEST_POWER=<lead>,<partner>[,<partner 2>,<partner 3>]: the players' powers a
//   few frames after a join (partners by place).
void star_test_aids(uint8_t* rdram, bool in_level) {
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
    if (!halberd::game_ram(word(rdram, kGObjOf + 4 * at)) || word(rdram, kGObjOf + 4 * at) == 0) return 0;  // (a partner as a room begins)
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

// The Kirby that inhales what flies there (its place), -1: none does.
int catcher_of(uint8_t* rdram, uint32_t slot, uint32_t thrower) {
    if (g_assign_process == nullptr || stands_in(slot)) return -1;
    for (int i = 0; i < kPlayers; i++) {
        if (kSlotOf[i] != thrower && gulp_free(rdram, i) && inhales(rdram, i) && gulp_in_reach(rdram, kSlotOf[i], slot)) return i;
    }
    return -1;
}
bool caught_in_flight(uint8_t* rdram, const recomp_context* ctx, uint32_t slot, uint32_t thrower) {
    constexpr uint32_t kIntoMouth = 0x801A7000;  // func_801A7000_ovl7 (a process): what the inhale caught
    const int i = catcher_of(rdram, slot, thrower);
    if (i < 0) return false;
    word(rdram, kParentOf + 4 * slot) = kSlotOf[i];
    word(rdram, kCatchArg + 4 * slot) = 0;
    ks_set(rdram, i, kNumberInhaling, 2, ks_get(rdram, i, kNumberInhaling, 2) + 1);
    if (power_star(rdram, slot)) ks_set(rdram, i, kTheStar, 4, slot);  // (its newest: any other bursts)
    call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * slot), kIntoMouth);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: %u in flight (power %u, slot %u's): player %d inhales it, frame %d\n", slot, carried_power(rdram, slot), thrower, g.k[i].person + 1, g.frames);
        fflush(stdout);
    }
    return true;
}

// Friendly Fire: whether what flies there hurts the Kirbys it meets. A star
// thrown for its power gives that instead, and one that is about to be inhaled
// or to combine with a star held up does that (pass_powers).
bool spat_hurts(uint8_t* rdram, const recomp_context* ctx, uint32_t slot) {
    if (!in_flight(rdram, slot) || stands_in(slot)) return false;
    const uint32_t update = word(rdram, kUpdateOf + 4 * slot), thrower = word(rdram, kParentOf + 4 * slot);
    Meet meet;
    return (update == kSpatUpdate || update == kThrownShotUpdate) && catcher_of(rdram, slot, thrower) < 0 && held_star_met(rdram, ctx, slot, thrower, meet) == 0;
}
void spat_bursts(uint8_t* rdram, uint32_t slot) { word(rdram, kHitEvent + 4 * slot) = kStarBursts; }

// Once a level frame with a partner in the game: a thrown star near another
// Kirby gives it its power (or the two combined) and bursts there. A power
// that would make no change flies on. A thing in flight that meets a star
// another Kirby holds up combines with it in the held star's update
// (around_held); two that meet in flight combine there.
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
        if (caught_in_flight(rdram, ctx, star, thrower)) continue;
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
// (around_contact)
bool star_hit_test(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (!g_options.on || !any_active() || !power_star(rdram, running_slot(rdram))) return false;
    const uint32_t info = static_cast<uint32_t>(ctx->r4);
    const int i = g.swapped ? g.in : 0;
    if (i != 0) trade_hit_owners(rdram, i);
    original(rdram, ctx);
    if (i != 0) trade_hit_owners(rdram, i);
    constexpr uint32_t kCaught = 3;  // info->unk2: inhaled
    if (ctx->r2 != 0 && byte_at(rdram, info + 2) != kCaught && kirby_slot(word(rdram, info + 0xC))) word(rdram, info + 0xC) = 0;
    return true;
}

// func_801C0588_ovl7 / func_801C05E0_ovl7: whether a star is no longer the
// newest (the first also bursts it): not while it is another Kirby's newest.
void around_star_old(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = running_slot(rdram);
    if (g_options.on && slot < kSlots && word(rdram, kTheStar) != slot && others_newest(slot)) {
        ctx->r2 = 0;
        return;
    }
    original(rdram, ctx);
}

// func_801C06C8_ovl7: a star going away is no one's newest.
void around_star_gone(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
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
void around_star_combine(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t other = static_cast<uint32_t>(ctx->r4);
    const uint32_t parent = other < kSlots ? word(rdram, kParentOf + 4 * other) : 0;
    const bool partner_threw = g_options.on && other < kSlots && parent != 0 && partner_of_slot(parent) != 0;
    if (partner_threw) word(rdram, kParentOf + 4 * other) = 0;
    original(rdram, ctx);
    if (partner_threw && word(rdram, kParentOf + 4 * other) == 0) word(rdram, kParentOf + 4 * other) = parent;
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
void around_held(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t self = running_slot(rdram);
    const bool elsewhere = self < kSlots && std::exchange(g_far_meet[self].updates, 0) > 0;
    if (g_options.on && self < kSlots && (elsewhere || g_meets[self] != 0)) {
        const uint32_t star = elsewhere ? self : g_meets[self] - 1;
        g_meets[self] = 0;
        const uint32_t mine = power_star(rdram, self) && word(rdram, kHitEvent + 4 * self) == 0 ? carried_power(rdram, self) : 0;
        const Meet meet = elsewhere ? g_far_meet[self].meet : g_meet[self];
        const uint32_t theirs = elsewhere ? meet.now : in_flight(rdram, star) ? carried_power(rdram, star) : 0;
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
            if (elsewhere) power_back(g_far_meet[self].pc, g_far_meet[self].pad, g.swapped ? g.k[g.in].person : lead_person(), meet.left);
            else g_leftover[star] = meet;  // (with a combined one: the power left over, next frame, out of the thrower)
            if (!elsewhere) word(rdram, kHitEvent + 4 * star) = kStarMixed;
            word(rdram, kUpdateOf + 4 * self) = 0;
            call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * self), kGoneQuietly);
            if (g_play_sound != nullptr) call(rdram, ctx, g_play_sound, kCombineSound);
        }
        if (made == -1 && elsewhere) power_back(g_far_meet[self].pc, g_far_meet[self].pad, g.swapped ? g.k[g.in].person : lead_person(), g_far_meet[self].power);
        if (g_trace && mine != 0 && theirs != 0) {
            fprintf(stdout, "[halberd] co-op trace: held star %u (power %u, in place %d) and %u in flight (power %u): held star %d (power %u), frame %d\n",
                    self, mine, g.swapped ? g.in : 0, star, theirs, made, now, g.frames);
            fflush(stdout);
        }
        if (made != -1) return;
    }
    original(rdram, ctx);
}
