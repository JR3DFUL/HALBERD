// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: scenes, the title, results, game over, starting a level.

// ---------------------------------------------------------------- scenes
//
// With co-op on, the partners are in Kirby's cutscenes too (every player in use).
// In a level, Kirby's scripted moves (D_80196990_ovl3 actions 0x46 to 0x55,
// plydemo.c: a door, the warp star at a level's end and the like) hide
// the real partners, each held where it is unless it is in such a move of
// its own (a new room's door, made with the lead), and the lead is drawn
// once more beside itself for each: the same model and pose, in that
// partner's player's colours, at its place (kScenePlaces, by partner
// place). After the move the partners are set down by the lead, and a
// partner on the lead's spot (a room's start) is drawn at its place too.
// The story cutscenes (ovl6, with Kirby models of their own) do the same
// for players 2-4 who have played and not dropped out. Each copy is drawn
// by draw_copy.

constexpr uint32_t kClimbAction = 0xD;         // on a vine or a ladder (func_801712F8_ovl3, after set_kirby_action_1(0xA, 0xD))

// A partner put on the lead's spot (catch_up) while it climbs a vine or a
// ladder lets go there and falls, as set_kirby_action_1(6, 6) does; else its
// climb pulls it back onto its vine (4-1) and it keeps climbing beside a lead
// on the ground. Put by a climbing lead, it falls to what is below.
void let_go_climb(uint8_t* rdram, int i) {
    if (g.swapped || !alive(rdram, i) || word(rdram, kFuncOf + 4 * kSlotOf[i]) != kClimbAction) return;
    enter(rdram, i, false);
    byte_at(rdram, kKsPrevAction) = byte_at(rdram, kKirbyAction);
    word(rdram, kKsActionChange) = kFallAction;
    byte_at(rdram, kKirbyAction) = kFallAction;
    leave(rdram);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: player %d lets go of its vine by the lead\n", g.k[i].person + 1);
        fflush(stdout);
    }
}
constexpr uint32_t kSceneFirst = 0x46, kSceneLast = 0x55;  // Kirby's scripted moves (plydemo.c)
constexpr uint32_t kPoseScene = 0x48;          // the crystal pose (for everyone: around_crystal_pose)
constexpr uint32_t kSceneCommand = 0x8015A560;  // D_8015A560_ovl6: the cutscene script's step (slot at +3, model at +4)
constexpr uint32_t kSceneCamera = 0x800D799C;   // D_800D799C: the cutscene's camera GObj (Camera at +0x3C)
constexpr uint32_t kCameraEye = 0x3C, kCameraAt = 0x48;
constexpr uint32_t kDObjScaleX = 0x40;
constexpr uint32_t kDObjMatrixCount = 0x56, kDObjMatrices = 0x58;  // u8, OMMtx*[5]
constexpr uint32_t kMtxKeep = 0x05;            // OMMtx.unk05: how its matrix is kept (render.c)
constexpr uint32_t kGObjLastDrawn = 0x0E;      // GObj.lastDrawFrame (u8)
constexpr uint32_t kDrawnFrame = 0x8003DCA8;   // gtlDrawnFrameCounter

// Where partners stand in a scene, in Kirby's widths: to the left in the
// picture (negative: the right) and away from the camera; by partner place
// (in the story cutscenes, in player order). The third is further left,
// not straight behind Kirby, where a close shot would hide it.
struct ScenePlace {
    float side, back;
};
constexpr ScenePlace kScenePlaces[kPlayers - 1] = {{1.0f, 0.9f}, {-1.0f, 0.9f}, {2.0f, 1.7f}};
constexpr float kSceneWidth = 30.0f;     // Kirby's width in a level
constexpr float kCutsceneWidth = 160.0f; // and in the cutscenes (their models are bigger)

struct Scene {
    bool seen[kPlayers] = {};   // players who played and did not drop out: in the story cutscenes too
    bool hidden[kPlayers] = {}; // by partner place: hidden for the lead's scene
    bool held[kPlayers] = {};   // and held where it was (it plays on after)
    bool was_held[kPlayers] = {};
    uint32_t lead_action = ~0u, partner_action[kPlayers] = {~0u, ~0u, ~0u, ~0u};  // (trace)
    std::array<uint32_t, 0x70> drawn{};  // (trace: the models drawn)
};
Scene g_scene;
// Test aid: HALBERD_COOP_TEST_SCENE_PARTNER=<n>: players 2 to n+1 count as
// having played (the story cutscenes show them without a level first).
const int g_scene_test_partners = [] {
    const char* t = std::getenv("HALBERD_COOP_TEST_SCENE_PARTNER");
    return t != nullptr ? std::clamp(std::atoi(t), 0, kPlayers - 1) : 0;
}();

bool is_scene_action(uint32_t action) {
    return action >= kSceneFirst && action <= kSceneLast;
}

// The lead in a scripted move, the partners beside it in the game's own
// way (the crystal pose for everyone) aside.
bool lead_in_scene(uint8_t* rdram) {
    const uint32_t action = word(rdram, kFuncOf);
    return is_scene_action(action) && !(action == kPoseScene && g.pose);
}

bool scenes_on() {
    return g_options.on;
}

// A copy of `gobj` (slot `slot`) at scene place `place` in player
// `person`'s colours: `right` and `away` are the picture's right and depth
// on the ground (unit x, z), `width` Kirby's.
void draw_partner(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot,
                  const float right[2], const float away[2], float width, int place, int person) {
    const ScenePlace& p = kScenePlaces[place];
    const float dx = (-p.side * right[0] + p.back * away[0]) * width;
    const float dz = (-p.side * right[1] + p.back * away[1]) * width;
    draw_copy(rdram, ctx, draw, gobj, slot, person, dx, dz);
}

bool unit(float& x, float& z) {
    const float len = std::sqrt(x * x + z * z);
    if (!(len > 1e-6f) || !std::isfinite(len)) return false;
    x /= len;
    z /= len;
    return true;
}

// A room entered by a ladder (MapIn, action 0x47, with gKirbyState.unkB 5:
// func_8016BF60_ovl3 for entrance kinds 5 and 6, the climb's animations):
// the copies are drawn on the ladder below the lead as it climbs up, above
// it as it climbs down (g_scene_dy, the glide after it starts from there).
constexpr uint32_t kMapIn = 0x47;
constexpr uint32_t kMapInKind = 0x8012E7CB;  // gKirbyState.unkB
constexpr uint8_t kMapInLadder = 5;
constexpr float kLadderGap = 24.0f;
float g_scene_dy[kPlayers] = {};
bool g_ladder_scene = false;  // the scene now is a ladder's
bool g_ladder_up = true;
float g_ladder_y = 0.0f;

// Once a level frame (the top of level_frame): the partners hidden while
// the lead is in a scene, each held unless it is in one too (or still
// starting: a new room's), and set down by the lead after.
void scene_frame(uint8_t* rdram) {
    const bool in_level = level_played(rdram);
    const float lead_y = word_float(rdram, kPosY);  // (which way a ladder's climb goes)
    if (lead_y > g_ladder_y + 0.5f) g_ladder_up = true;
    if (lead_y < g_ladder_y - 0.5f) g_ladder_up = false;
    g_ladder_y = lead_y;
    for_partners([&](int i) {
        if (in_level && g.k[i].active && g.k[i].person >= 0) g_scene.seen[g.k[i].person] = true;
    });
    if (g_trace) {
        const uint32_t lead = word(rdram, kFuncOf);
        bool changed = lead != g_scene.lead_action;
        uint32_t actions[kPlayers] = {};
        for_partners([&](int i) {
            actions[i] = g.k[i].active ? word(rdram, kFuncOf + 4 * kSlotOf[i]) : ~0u;
            changed = changed || actions[i] != g_scene.partner_action[i];
        });
        if (changed) {
            g_scene.lead_action = lead;
            for_partners([&](int i) { g_scene.partner_action[i] = actions[i]; });
            fprintf(stdout, "[halberd] co-op trace: scene: lead action 0x%X (kind %u), partner 0x%X", lead, byte_at(rdram, kMapInKind), actions[1]);
            for (int i = 2; i < kPlayers; i++) {
                if (g.k[i].active) fprintf(stdout, ", partner %d 0x%X", i, actions[i]);
            }
            fprintf(stdout, ", frame %d\n", g.frames);
            fflush(stdout);
        }
    }
    // A Kirby walking into a door walks in alone (g.door_in): the others
    // stay where they are and come out of the new room's door with it.
    if (g.door_in != 0 && (!in_level || !any_active())) g.door_in = 0;
    if (g.door_in == 1 && lead_in_scene(rdram)) g.door_in = 2;
    if (g.door_in == 2 && !lead_in_scene(rdram) && word(rdram, kLevelEndKindAt) == 1) g.door_in = 0;  // (no room change after all)
    const bool scene = in_level && scenes_on() && word(rdram, kJobKind) == kKirbyJob && !going_down(0) && lead_in_scene(rdram) &&
                       g.door_in == 0 && !lead_boards(rdram) && !lead_watches(rdram);  // (getting on a helper's ride, or watching one: the partners stay out, "dedede")
    for_partners([&](int i) {
        Kirby& p = g.k[i];
        if (scene && alive(rdram, i) && !going_down(i) && !p.ret.active && !held(i) && riding(i)) {  // on a head: drawn there ("ride")
            const bool own = p.fresh_windows > 0 || is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[i]));
            show_partner(rdram, i, !own || ride_seated(rdram, i));  // (a new room's walk out: not until it sits)
            g_scene.held[i] = p.fresh_windows == 0 && !is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[i]));
            p.far_frames = p.offscreen_frames = 0;
            return;
        }
        if (scene && alive(rdram, i) && !going_down(i) && !p.ret.active && !held(i)) {
            show_partner(rdram, i, false);  // (every frame: a new room's partner too)
            g_scene.held[i] = p.fresh_windows == 0 && !is_scene_action(word(rdram, kFuncOf + 4 * kSlotOf[i]));
            g_scene.was_held[i] = g_scene.was_held[i] || g_scene.held[i];
            if (g_scene.held[i]) catch_up(rdram, i);  // with the lead: the camera does not lean to it, nor does it fly back
            p.far_frames = p.offscreen_frames = 0;
            if (!g_scene.hidden[i] && g_trace) {
                fprintf(stdout, "[halberd] co-op trace: scene: partner %d hidden (%s)\n", i, g_scene.held[i] ? "held" : "in its own");
                fflush(stdout);
            }
            g_scene.hidden[i] = true;
            return;
        }
        if (g_scene.hidden[i]) {
            if (alive(rdram, i) && !held(i)) {
                if (g_scene.was_held[i]) catch_up(rdram, i);
                if (!p.ret.active) show_partner(rdram, i, true);
                if (!p.ret.active) spot_scene_over(i);  // (to its spot from its copy's: "spots")
            }
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: scene over: partner %d shown%s\n", i, g_scene.was_held[i] ? " by the lead" : "");
                fflush(stdout);
            }
        }
        g_scene.hidden[i] = g_scene.held[i] = g_scene.was_held[i] = false;
    });
    bool any_hidden = false;
    for_partners([&](int i) { any_hidden = any_hidden || g_scene.hidden[i]; });
    if (!any_hidden) {
        g_ladder_scene = false;
        return;
    }
    // On a ladder one after another behind the lead's climb. (Worked out here, not as they are
    // drawn: a slow PC leaves draws out, and where they come off it goes by this.)
    g_ladder_scene = g_ladder_scene || (word(rdram, kFuncOf) == kMapIn && byte_at(rdram, kMapInKind) == kMapInLadder);
    int rank = 0;
    for_partners([&](int i) {
        if (!g_scene.hidden[i] || dedede_aboard(i)) return;
        g_scene_dy[i] = g_ladder_scene ? (g_ladder_up ? -kLadderGap : kLadderGap) * static_cast<float>(++rank) : 0.0f;
    });
}

// Partner i put on the lead's spot (as it joins, a room starts, a boss's
// arena; after a scene, or a flight back: g.k[i].stacked) steps out of it
// by itself, as if its player walked: ahead of the lead along the path, the
// way it faces (behind it is often the door it just came through, which a
// partner walking into takes everyone back), players 3 and 4 further on,
// until it stands clear, its player takes over, it gets no further (a wall)
// or it starts to fall (a ledge: it stops there). Its stick is set for
// those frames (after update_pads), so it moves as the game moves it.
constexpr float kStepOut = 16.0f;  // it walks on about as far again before it stops
constexpr float kStepGap = 50.0f;  // between the partners' spots (clear gaps where the path runs away from the camera)
constexpr float kStepCrowded = 24.0f;  // stopped nearer than this to another Kirby, its spot is taken
constexpr uint32_t kWaterOf = 0x800E8AE0;  // D_800E8AE0, per slot: & 6 in water
constexpr int kStepOutStall = 10, kStepOutStart = 120;  // frames without getting further (before it starts)
constexpr int kStepOutMost = 45;  // frames of walking at most (the lead may walk along with it)
void step_out(uint8_t* rdram) {
    static int walked[kPlayers] = {};  // by place: frames it has walked out
    static float from[kPlayers][2] = {};
    bool stepping[kPlayers] = {};
    for_partners([&](int i) {
        if (g.k[i].stacked && g.k[i].person >= 0) stepping[g.k[i].person] = true;
    });
    for (int person = 0; person < kPlayers; person++) {
        if (!stepping[person]) g.people[person].step = 0.0f;  // (the lead, or one that stopped)
    }
    for_partners([&](int i) {
        Kirby& k = g.k[i];
        if (!k.stacked) {
            walked[i] = 0;
            return;
        }
        if (k.fresh_windows > 0 || !alive(rdram, i) || spot_waits(i)) return;  // still being set up on the lead's spot, or falling in with it
        Person& who = g.people[k.person < 0 ? 0 : k.person];
        const uint32_t at = kSlotOf[i];
        if (walked[i] == 0) {
            from[i][0] = word_float(rdram, kPosX + 4 * at);
            from[i][1] = word_float(rdram, kPosZ + 4 * at);
        }
        // Over once it walked its way (from where it started, the lead
        // walking along or not), for long enough, or the lead's player moves.
        const float wx = word_float(rdram, kPosX + 4 * at) - from[i][0], wz = word_float(rdram, kPosZ + 4 * at) - from[i][1];
        const float walk = kStepOut + kStepGap * static_cast<float>(i - 1);
        if (walked[i] > 0 && (++walked[i] > kStepOutMost || wx * wx + wz * wz >= walk * walk || g.people[lead_person()].own)) {
            k.stacked = false;
            who.step = 0.0f;
            walked[i] = 0;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d stops walking out (%s)\n", k.person + 1,
                        g.people[lead_person()].own ? "the lead moves" : "far or long enough");
                fflush(stdout);
            }
            return;
        }
        if (walked[i] == 0) walked[i] = 1;
        if (k.gulp.phase != Gulp::kNone || k.ret.active || going_down(i) ||
            (word(rdram, kWaterOf + 4 * kSlotOf[i]) & 6) != 0) {  // not its own to move; under water it swims on (no step)
            k.stacked = false;
            who.step = 0.0f;
            return;
        }
        // How far along the lead's facing it is (behind: negative), and the
        // spot it heads for: its place's along the path ahead, a gap apart
        // (it coasts on about 38 once its stick lets go), or behind if that
        // one was taken.
        const float th = word_float(rdram, kHeading);  // the lead's facing on the ground
        const float fx = halberd::same::sin(th), fz = halberd::same::cos(th);
        const uint32_t slot = kSlotOf[i];
        const float px = word_float(rdram, kPosX + 4 * slot), pz = word_float(rdram, kPosZ + 4 * slot);
        const float along = (px - word_float(rdram, kPosX)) * fx + (pz - word_float(rdram, kPosZ)) * fz;
        const float d = k.step_back ? -along : along;
        if (d > k.step_best + 1.0f) {
            k.step_best = d;
            k.step_frames = 0;
        }
        const float want = k.step_back ? kStepOut : kStepOut + kStepGap * static_cast<float>(i - 1);
        const bool own = who.own;  // its player moves it
        const uint8_t action = static_cast<uint8_t>(ks_get(rdram, i, kKirbyAction, 1));
        const bool falling = action == kFallAction || action == kLongFallAction;
        const uint8_t lead_action = byte_at(rdram, kKirbyAction);
        const bool lead_falling = lead_action == kFallAction || lead_action == kLongFallAction;  // (as long as the lead falls too)
        if (falling && !own && k.step_best <= 0.0f && (lead_falling || ++k.step_frames <= kStepOutStart)) {  // put in the air (the lead is): it lands first
            who.step = 0.0f;
            return;
        }
        float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
        if (own || falling || g.pose || !std::isfinite(d) || d >= want || ++k.step_frames > (k.step_best > 0.0f ? kStepOutStall : kStepOutStart) ||
            !std::isfinite(th) || !unit(right[0], right[1])) {
            // Stopped short (a wall, a ledge) where another Kirby already
            // stands: it takes the spot behind the lead instead, once.
            bool crowded = false;
            for (int o = 0; o < kPlayers; o++) {
                if (o == i || (o != 0 && (!playing(rdram, o) || g.k[o].stacked))) continue;
                const float ox = word_float(rdram, kPosX + 4 * kSlotOf[o]) - px, oz = word_float(rdram, kPosZ + 4 * kSlotOf[o]) - pz;
                crowded = crowded || ox * ox + oz * oz < kStepCrowded * kStepCrowded;
            }
            if (!own && !k.step_back && d < want && crowded && std::isfinite(th) && !g.pose) {
                k.step_back = true;
                k.step_best = -along;
                k.step_frames = 0;
                if (g_trace) {
                    fprintf(stdout, "[halberd] co-op trace: player %d's spot ahead is taken (%.1f): behind the lead\n", k.person + 1, d);
                    fflush(stdout);
                }
                return;
            }
            k.stacked = false;
            who.step = 0.0f;
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: player %d stepped out %.1f%s (%s)\n", k.person + 1, along, k.step_back ? " behind" : "",
                        own ? "its player moved" : falling ? "a ledge" : d >= want ? "clear" : "no further");
                fflush(stdout);
            }
            return;
        }
        const float ahead = halberd::same::sin(th) * right[0] + halberd::same::cos(th) * right[1];  // the lead's facing, on screen
        who.step = (ahead >= 0.0f ? 1.0f : -1.0f) * (k.step_back ? -0.45f : 0.45f);  // ahead of it (or behind)
    });
}

// Whether the object manager leaves partner i out (held in a scene), and
// whether it is not drawn (hidden: a new room's partner is made after
// scene_frame, visible).
bool scene_holds(uint8_t* rdram, int i) {
    return i > 0 && g_scene.held[i] && !g.swapped && alive(rdram, i);
}
bool scene_hides(uint8_t* rdram, int i) {
    return i > 0 && g_scene.hidden[i] && !g.swapped && alive(rdram, i);
}

// After Kirby's draw (around_draw): in a scene, the partners beside
// the lead.
void scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (g.swapped || gobj == 0 || gobj != word(rdram, kGObjOf) || word(rdram, kJobKind) != kKirbyJob) return;
    float right[2] = {word_float(rdram, kViewProjection), word_float(rdram, kViewProjection + 4 * 8)};
    float away[2] = {word_float(rdram, kViewProjection + 4 * 3), word_float(rdram, kViewProjection + 4 * 11)};
    bool any = false;
    for_partners([&](int i) { any = any || g_scene.hidden[i]; });
    if (!any || !unit(right[0], right[1]) || !unit(away[0], away[1])) return;
    for_partners([&](int i) {
        if (!g_scene.hidden[i] || dedede_aboard(i)) return;
        if (g_ladder_scene) {  // (kept to the scene's end: the lead's last frame of it is drawn after its action changed)
            draw_copy(rdram, ctx, original, gobj, 0, std::max(0, g.k[i].person), 0.0f, 0.0f, g_scene_dy[i]);
            return;
        }
        draw_partner(rdram, ctx, original, gobj, 0, right, away, kSceneWidth, i - 1, std::max(0, g.k[i].person));
    });
}

// A player dropped out (holding START): not in the story cutscenes either.
void scene_partner_left(int person) {
    if (person >= 0 && person < kPlayers) g_scene.seen[person] = false;
}

// The cutscene actors' draws (func_8015170C_ovl6 and its kin): Kirby with
// the partners beside him, players 2-4 in order.
void around_scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const uint32_t slot = gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    const uint32_t model = cutscene_model(slot);
    if (!g_options.on || !is_kirby_model(model)) {
        original(rdram, ctx);
        return;
    }
    draw_first(rdram, ctx, original, gobj, slot);
    int people[kPlayers - 1], n = 0;
    for (int p = 1; p < kPlayers; p++) {
        if (scene_shows(rdram, p)) people[n++] = p;
    }
    if (n == 0) return;
    if (g_trace && g_scene.drawn[slot] != model) {
        g_scene.drawn[slot] = model;
        fprintf(stdout, "[halberd] co-op trace: cutscene: Kirby (actor %u, model 0x%X), %d partner%s beside him\n", slot,
                model, n, n == 1 ? "" : "s");
        fflush(stdout);
    }
    // The picture's depth and right on the ground, from the cutscene's camera.
    const uint32_t camera = word(rdram, kSceneCamera);
    const uint32_t cam = camera != 0 ? word(rdram, camera + kGObjDObj) : 0;
    if (cam == 0 || !halberd::game_ram(cam)) return;
    float away[2] = {word_float(rdram, cam + kCameraAt) - word_float(rdram, cam + kCameraEye),
                     word_float(rdram, cam + kCameraAt + 8) - word_float(rdram, cam + kCameraEye + 8)};
    if (!unit(away[0], away[1])) return;
    const float right[2] = {-away[1], away[0]};
    const uint32_t dobj = word(rdram, gobj + kGObjDObj);
    float scale = dobj != 0 ? word_float(rdram, dobj + kDObjScaleX) : 1.0f;
    if (!(scale > 0.01f && scale < 100.0f)) scale = 1.0f;
    const float width = (model >> 16) == 4 ? kCutsceneWidth : kSceneWidth;
    for (int k = 0; k < n; k++) draw_partner(rdram, ctx, original, gobj, slot, right, away, width * scale, k, people[k]);
}

// ---------------------------------------------------------------- title
//
// The title screen (func_80151CEC_ovl4(1), ovl4_1.c) has Kirby in the
// middle of the game's cast (func_80151338_ovl4, case 4: model 0x20007,
// animations 0x2009B and 0x2009C, drawn by func_800AB2C0). With co-op on, a
// Kirby for each further controller port the game counts
// (gValidControllerCount and contChannelMap; input.cpp adds a port plugged
// in later, so this follows it) stands beside him, drawn as the story
// cutscenes draw the partners (draw_copy): his model, in that port's
// player's colours, at kTitlePlaces, in his own animation a few frames
// behind the one before (his pose from a short history of it).

constexpr uint32_t kStateStageSelect = 12;
constexpr uint32_t kSelectKirby = 0x300B8;
constexpr uint32_t kTitleKirby = 0x20007;
constexpr uint32_t kModelIdOf = 0x800E02D0;  // D_800E02D0: per object, the model it was given (func_800A9864)
constexpr uint32_t kControllerCount = 0x80048E98, kControllerPorts = 0x80048E9C;  // gValidControllerCount, contChannelMap
// From Kirby (x to the right, z to the camera): the cast stands 75 apart,
// Waddle Dee, Adeleine, Kirby, Dedede, Ribbon (above the ground), and
// Dedede's cape fills the gap on Kirby's right. So, a step back: in the gap
// on his left, between Waddle Dee and Adeleine, past Ribbon.
struct TitlePlace {
    float dx, dz;
};
constexpr TitlePlace kTitlePlaces[kPlayers - 1] = {{-38.0f, -30.0f}, {-112.0f, -30.0f}, {192.0f, -30.0f}};
constexpr int kTitleLag = 3;  // draws each Kirby is behind the one before (his loop is about 12)
constexpr uint32_t kPoseWords[] = {0x1C, 0x20, 0x24, 0x2C, 0x30, 0x34, 0x38, 0x40, 0x44, 0x48};  // a DObj's pos, angle, scale
constexpr int kPoseWordCount = static_cast<int>(std::size(kPoseWords));
constexpr int kPoseDObjs = 48, kPoseHistory = 32;

struct Title {
    bool on = false;      // the title screen runs
    bool results = false; // the Boss Battles' results are shown ("results")
    int shown = -1;       // Kirbys drawn (trace)
    uint32_t root = 0;    // whose poses these are
    int frames = 0;       // poses recorded
    std::array<std::array<uint32_t, kPoseDObjs * kPoseWordCount>, kPoseHistory> poses{};
    std::array<int, kPoseHistory> parts{};
} g_title;

// The model copies and palettes made before may be stale (a new screen's
// models): as for a cutscene.
void title_forget() {
    models_gone();
    g_title.root = 0;
    g_title.frames = 0;
}

// A model's DObjs, in draw order.
int pose_parts(uint8_t* rdram, uint32_t root, uint32_t out[kPoseDObjs]) {
    int n = 0, depth = 0;
    uint32_t stack[64];
    stack[depth++] = root;
    while (depth > 0 && n < kPoseDObjs) {
        const uint32_t d = stack[--depth];
        if (d == 0 || !halberd::game_ram(d)) continue;
        out[n++] = d;
        const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
        if (next != 0 && depth < 64 && d != root) stack[depth++] = next;
        if (child != 0 && depth < 64) stack[depth++] = child;
    }
    return n;
}

void pose_read(uint8_t* rdram, const uint32_t* parts, int n, uint32_t* to) {
    for (int i = 0; i < n; i++) {
        for (int w = 0; w < kPoseWordCount; w++) to[i * kPoseWordCount + w] = word(rdram, parts[i] + kPoseWords[w]);
    }
}
void pose_write(uint8_t* rdram, const uint32_t* parts, int n, const uint32_t* from) {
    for (int i = 0; i < n; i++) {
        for (int w = 0; w < kPoseWordCount; w++) word(rdram, parts[i] + kPoseWords[w]) = from[i * kPoseWordCount + w];
    }
}

// The players beside Kirby: each counted port's but the first's.
int title_people(uint8_t* rdram, int out[kPlayers - 1]) {
    int n = 0;
    for (int p = 1; p < kPlayers; p++) {
        if ((ports_in_use(rdram) & (1u << p)) != 0) out[n++] = p;
    }
    return n;
}

// ---------------------------------------------------------------- results
//
// After the Boss Battles (func_80182FE8_ovl5, state 26) the cast turns on the
// spot: "It's hopeless..." after a lost run (D_800D6B6C 1), Kirby tossed in the
// air after a won one (2). He is the middle of it (func_80182804_ovl5, the
// title's model), his friends stand around him a third of the way apart. The
// other players' Kirbys go around him, in the gaps between the friends.
constexpr TitlePlace kResultsPlaces[kPlayers - 1] = {{200.0f, -115.0f}, {-200.0f, -115.0f}, {0.0f, 230.0f}};

int results_people(uint8_t* rdram, int out[kPlayers - 1]) {
    int n = 0;
    for (int p = 1; p < kPlayers; p++) {
        if (scene_shows(rdram, p)) out[n++] = p;
    }
    return n;
}

// func_80151CEC_ovl4(mode): the logos (0) or the title screen (1), which
// returns when they are over.
void around_title(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const bool title = static_cast<int32_t>(ctx->r4) == 1;
    if (title) title_forget();
    g_title.on = title;
    g_title.shown = -1;
    original(rdram, ctx);
    g_title.on = false;
    if (title) title_forget();
}

// "Perfect!", for a run won with nobody hurt (3): Kirby alone, dressed as
// the bosses, turning (func_80182A1C_ovl5, one model, drawn by func_800AB314).
// With others he makes room: all of them side by side, two in front and the
// others behind. True: drawn.
constexpr uint32_t kPerfectKirby = 0x30009;
constexpr TitlePlace kPerfectPlaces[kPlayers - 1][kPlayers] = {
    {{-250.0f, 0.0f}, {250.0f, 0.0f}},
    {{0.0f, 0.0f}, {420.0f, -220.0f}, {-420.0f, -220.0f}},
    {{-230.0f, 0.0f}, {230.0f, 0.0f}, {-720.0f, -380.0f}, {720.0f, -380.0f}},
};
bool perfect_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj) {
    if (!g_options.on || !g_title.results || gobj == 0 || !halberd::game_ram(gobj)) return false;
    const uint32_t slot = word(rdram, gobj + kGObjObjId), root = word(rdram, gobj + kGObjDObj);
    if (slot >= kSlots || word(rdram, kModelIdOf + 4 * slot) != kPerfectKirby || root == 0 || !halberd::game_ram(root)) return false;
    int people[kPlayers - 1];
    const int n = results_people(rdram, people);
    if (n == 0 && recoloured(0)) draw_first(rdram, ctx, original, gobj, slot);
    if (n == 0) return recoloured(0);
    const TitlePlace* places = kPerfectPlaces[n - 1];
    draw_copy(rdram, ctx, original, gobj, slot, 0, places[0].dx, places[0].dz);
    for (int k = 0; k < n; k++) draw_copy(rdram, ctx, original, gobj, slot, people[k], places[k + 1].dx, places[k + 1].dz);
    return true;
}

void around_battle_results(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    title_forget();
    g_title.results = true;
    g_title.shown = -1;
    original(rdram, ctx);
    g_title.results = false;
    title_forget();
}

// func_8019E128_ovl7(gobj): an enemy's or a boss's draw. The last boss's fight
// opens with one that is Kirby, Ribbon and the shard (ovl17b.c): the leader.
void around_actor_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kArrival = 0x100F3;
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const uint32_t slot = !g.swapped && gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    const bool kirby = g_options.on && slot < kSlots && word(rdram, kModelIdOf + 4 * slot) == kArrival;
    if (kirby) colour_slot(rdram, slot, true, lead_person());
    if (kirby && recoloured(lead_person())) {
        draw_coloured(rdram, ctx, original, gobj, slot, lead_person());
    } else {
        original(rdram, ctx);
    }
}

// func_800AB2C0(gobj): a model's draw; on the title screen, Kirby's with
// the other players' beside him.
void around_title_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    const uint32_t slot = g_options.on && gobj != 0 && halberd::game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
    const uint32_t id = slot < kSlots ? word(rdram, kModelIdOf + 4 * slot) : 0;
    if (id == kSelectKirby && word(rdram, kGameState) == kStateStageSelect) {  // (the stage select's Kirby: "start")
        select_draw(rdram, ctx, original, gobj, slot);
        return;
    }
    if (id != kTitleKirby || !(g_title.on || g_title.results)) {
        original(rdram, ctx);
        return;
    }
    draw_first(rdram, ctx, original, gobj, slot);
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (root == 0 || !halberd::game_ram(root)) return;
    uint32_t parts[kPoseDObjs];
    const int n = pose_parts(rdram, root, parts);
    if (root != g_title.root) {
        g_title.root = root;
        g_title.frames = 0;
    }
    const int now = g_title.frames % kPoseHistory;
    pose_read(rdram, parts, n, g_title.poses[now].data());
    g_title.parts[now] = n;
    g_title.frames++;
    int people[kPlayers - 1];
    const int shown = g_title.results ? results_people(rdram, people) : title_people(rdram, people);
    if (shown != g_title.shown) {
        g_title.shown = shown;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: %s: %d Kirby%s beside Kirby\n", g_title.results ? "Boss Battles' results" : "title", shown, shown == 1 ? "" : "s");
            fflush(stdout);
        }
    }
    for (int k = 0; k < shown; k++) {
        // Its pose kTitleLag draws behind the one before (the oldest kept, early on).
        const int back = std::min(kTitleLag * (k + 1), g_title.frames - 1);
        const int then = (g_title.frames - 1 - back) % kPoseHistory;
        const bool lag = back > 0 && g_title.parts[then] == n;
        if (lag) pose_write(rdram, parts, n, g_title.poses[then].data());
        float dx = kTitlePlaces[k].dx, dz = kTitlePlaces[k].dz;
        if (g_title.results) {  // (the cast turns)
            const float yaw = word_float(rdram, root + kDObjAngleY), c = halberd::same::cos(yaw), sn = halberd::same::sin(yaw);
            dx = kResultsPlaces[k].dx * c + kResultsPlaces[k].dz * sn;
            dz = kResultsPlaces[k].dz * c - kResultsPlaces[k].dx * sn;
        }
        draw_copy(rdram, ctx, original, gobj, slot, people[k], dx, dz);
        if (lag) pose_write(rdram, parts, n, g_title.poses[now].data());
    }
}

// ---------------------------------------------------------------- game over
//
// The game over screen has the cast asleep in a heap on a turning stand: the
// players the story cutscenes show sleep there too, in their colours.

constexpr struct {
    float x, z;
} kGameOverPlaces[kPlayers - 1] = {{190.0f, -80.0f}, {-190.0f, -80.0f}, {250.0f, 160.0f}};
// (On the stand, Kirby at 150, 70; Waddle Dee -150, 80; Adeleine 0, 170;
// Dedede 0, -120: beside Kirby, beside Waddle Dee, past Kirby.)

// func_800AB314(gobj): a model's draw; on the game over screen, the cast's
// with the other players' Kirbys among them.
void around_gameover_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    if (perfect_draw(rdram, ctx, original, gobj)) return;  // ("results")
    if (!g_options.on || !is_game_over_cast(rdram, gobj)) {
        original(rdram, ctx);
        return;
    }
    StandPlace places[kPlayers];
    int n = 0, others = 0;
    if (recoloured(0)) places[n++] = {0, 0.0f, 0.0f};
    for (int p = 1; p < kPlayers; p++) {
        if (!scene_shows(rdram, p)) continue;
        places[n++] = {p, kGameOverPlaces[others].x, kGameOverPlaces[others].z};
        others++;
    }
    draw_game_over(rdram, ctx, original, gobj, places, n);
}

// ---------------------------------------------------------------- start
//
// With co-op on, a level starts in co-op: when the game starts playing a
// level (func_800F6AD4(0), game_tick's state 15: a stage picked, the next
// one, the room again after a lost life; not a door to the next area,
// D_800BE4F8 2 after the last), each player on a controller port the game
// counts (as the title does; port 1, the keyboard's, always) who is not in
// joins at once, as START would (join: everyone at full health), in the
// level's first frames, where a new room brings the partners back. A
// player who dropped out (holding START) stays out, level after level,
// until START again. The story cutscenes and the Theater's movies
// (func_80154D60_ovl6, state 21 or 34) show the same players beside Kirby.

constexpr uint32_t kLevelEndNextArea = 2;  // D_800BE4F8 after a level's run: a door to the next area

struct Start {
    bool pending = false;         // a level's run started: the players join (start_frame)
    uint32_t last_end = 0;        // D_800BE4F8 after the last run
    bool out[kPlayers] = {};      // by person: dropped out by hand
    bool lost[kPlayers] = {};     // by person: went down in this run of the Boss Battles (out until it ends, or the next boss)
    bool any_lost = false;        // in all of the run
    bool hurt[kPlayers] = {};     // by person: in it, and without full health when last seen
    uint16_t raw[kPlayers] = {};  // by port: its buttons last frame, counted by the game or not
} g_start;

// What each player takes to the next level: the game takes one power
// (D_800D6E54, which plyInit makes Kirby's ability and func_800A2E98 the
// HUD's) and one health (gKirbyHp), in the lead's globals, and the
// partners' are in their copies. With player 2-4 leading at a level's end
// player 1 leads again (around_level_run), but the globals stayed
// where they were: player 1 took the leader's power and health, and the
// leader came along (or joined) with player 1's, or none (player 1 down).
// So the globals go with their players there: player 1 playing as a
// partner trades them with the leader (as swap_roles does, the HUD's
// state staying put); player 1 down or out starts afresh (as one coming
// back does), and the leader's are kept for its join at the next level's
// start (start_frame), as is any partner's whose object went.
struct Carry {
    bool set = false;
    uint32_t power[kPlayers] = {};
    float hp[kPlayers] = {};  // (0: none kept)
} g_carry;

void carry_end(uint8_t* rdram) {
    g_carry = {};
    g_carry.set = true;
    const int lead = lead_person();
    if (!going_down(0)) {
        g_carry.power[lead] = word(rdram, kKirbyHp + 4);
        g_carry.hp[lead] = health(rdram, 0);
    }
    int back = 0;  // player 1's place, playing as a partner
    for_partners([&](int i) {
        const Kirby& k = g.k[i];
        if (k.person < 0 || going_down(i) || k.globals.empty() || !(health(rdram, i) > 0.0f)) return;
        g_carry.power[k.person] = get_word(i, kKirbyHp + 4);
        g_carry.hp[k.person] = health(rdram, i);
        if (k.person == 0 && back == 0) back = i;
    });
    if (lead != 0 && back != 0) {
        uint32_t screen[kHudScreen.size / 4];
        for (uint32_t s = 0; s < kHudScreen.size / 4; s++) screen[s] = word(rdram, kHudScreen.address + 4 * s);
        swap_globals(rdram, g.k[back]);
        for (uint32_t s = 0; s < kHudScreen.size / 4; s++) {
            const uint32_t a = kHudScreen.address + 4 * s;
            if (std::find(std::begin(kHudOwn), std::end(kHudOwn), a) == std::end(kHudOwn)) word(rdram, a) = screen[s];
        }
    } else if (lead != 0) {
        word(rdram, kKirbyHp + 4) = word(rdram, kHudPower) = 0;
        word(rdram, kKirbyHp) = float_bits(join_health(rdram, 0, false));  // (player 1 was down: it comes back)
    }
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: carry: player %d led%s; powers %u %u %u %u, health %.0f %.0f %.0f %.0f\n", lead + 1,
                lead != 0 && back != 0 ? " (globals traded with player 1's)" : "", g_carry.power[0], g_carry.power[1], g_carry.power[2],
                g_carry.power[3], g_carry.hp[0], g_carry.hp[1], g_carry.hp[2], g_carry.hp[3]);
        fflush(stdout);
    }
}

// Player `person` joined at a level's start (start_frame): its power from
// the last level's end, and its health up to a joiner's (join: the lead's
// is its own, up to that too).
void carry_join(uint8_t* rdram, int person) {
    if (!g_carry.set || person == 0) return;
    for_partners([&](int i) {
        if (!g.k[i].active || g.k[i].person != person) return;
        set_word(i, kKirbyHp + 4, g_carry.power[person]);
        set_word(i, kHudPower, g_carry.power[person]);
        if (g_carry.hp[person] > 0.0f && g_carry.hp[person] < health(rdram, i)) set_partner_health(i, g_carry.hp[person]);
    });
}

// The ports the game counts, as a mask by person.
// The game never takes a port back out of its count (a controller unplugged
// since, `connected_ports` in the settings file), so a player without a controller
// or the keyboard is left out here.
uint32_t ports_in_use(uint8_t* rdram) {
    uint32_t mask = 1;
    const int32_t count = static_cast<int32_t>(word(rdram, kControllerCount));
    for (int32_t i = 0; i < count && i < kPlayers; i++) {
        const int port = static_cast<int8_t>(byte_at(rdram, kControllerPorts + static_cast<uint32_t>(i)));
        if (port >= 0 && port < kPlayers && here(port)) mask |= 1u << port;
    }
    return mask;
}

void start_frame(uint8_t* rdram, recomp_context* ctx) {
    if (word(rdram, kGameState) == kStateBossBattles) {
        for (int i = 0; i < kPlayers; i++) {
            const int p = i == 0 ? lead_person() : g.k[i].person;
            if (p >= 0 && p < kPlayers && (i == 0 || (playing(rdram, i) && g.k[i].fresh_windows == 0))) g_start.hurt[p] = health(rdram, i) < 6.0f;
        }
    }
    const uint32_t ports = ports_in_use(rdram);
    // START on a port the game does not count never reaches co-op (its
    // player's pad reads nothing): say so.
    for (int port = 0; port < kPlayers; port++) {
        const uint16_t raw = halberd::input_port_buttons(port);
        const bool press = (raw & 0x1000) != 0 && (g_start.raw[port] & 0x1000) == 0;
        g_start.raw[port] = raw;
        uint16_t b = 0;
        float x = 0.0f, y = 0.0f;
        if (!press || halberd::input_get_player(port, &b, &x, &y)) continue;
        std::string counted;
        for (int p = 0; p < kPlayers; p++) {
            if ((ports & (1u << p)) != 0) counted += (counted.empty() ? "" : " ") + std::to_string(p + 1);
        }
        fprintf(stdout, "[halberd] co-op: START on port %d: player %d not joined: the port is not connected for the game "
                        "(it has ports %s; [input] connected_ports)\n", port + 1, port + 1, counted.c_str());
        fflush(stdout);
    }
    if (!g_start.pending) return;
    g_start.pending = false;
    int joined = 0;
    for (int person = 0; person < kPlayers; person++) {
        if ((ports & (1u << person)) == 0 || g_start.out[person] || start_lost(rdram, person)) continue;
        bool in = lead_person() == person;
        for_partners([&](int i) { in = in || (g.k[i].active && g.k[i].person == person); });
        if (in) continue;
        join(rdram, ctx, person, false);
        carry_join(rdram, person);
        g.people[person].start_held = 0;
        joined++;
    }
    g_carry.set = false;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: start: ports 0x%X, %d joined, out", ports, joined);
        for (int person = 0; person < kPlayers; person++) {
            if (g_start.out[person]) fprintf(stdout, " %d", person + 1);
        }
        fprintf(stdout, "\n");
        fflush(stdout);
    }
}

void start_down(uint8_t* rdram, int person) {
    if (person >= 0 && person < kPlayers && word(rdram, kGameState) == kStateBossBattles) g_start.lost[person] = g_start.any_lost = true;
}
bool start_lost(uint8_t* rdram, int person) {
    return word(rdram, kGameState) == kStateBossBattles && person >= 0 && person < kPlayers && g_start.lost[person];
}
bool start_any_lost(uint8_t* rdram) {
    return word(rdram, kGameState) == kStateBossBattles && std::any_of(std::begin(g_start.lost), std::end(g_start.lost), [](bool l) { return l; });
}
void start_out(int person, bool out) {
    if (person >= 0 && person < kPlayers) g_start.out[person] = out;
}

// START from a player not in the game that brings no one in (the START
// block, level_frame); a full house or a taken slot says so in join.
void start_refused(int person, int cooldown) {
    fprintf(stdout, "[halberd] co-op: START on port %d: player %d not joined: it just left or went down (again in %d frames)\n",
            person + 1, person + 1, cooldown);
    fflush(stdout);
}

// Player `person` (2-4) beside Kirby in the story cutscenes and the Theater.
bool here(int person) {
    static const char* const aids[kPlayers] = {nullptr, "HALBERD_COOP_TEST_P2", "HALBERD_COOP_TEST_P3", "HALBERD_COOP_TEST_P4"};
    return person == 0 || halberd::input_player_plugged(person) || std::getenv(aids[person]) != nullptr;
}
// One who played, or will as a level starts, and is still here.
bool scene_shows(uint8_t* rdram, int person) {
    return person <= g_scene_test_partners || (g_scene.seen[person] && here(person)) || start_shows(rdram, person);
}
bool start_shows(uint8_t* rdram, int person) {
    return g_options.on && person > 0 && person < kPlayers && (ports_in_use(rdram) & (1u << person)) != 0 &&
           !g_start.out[person];
}

// The stage select (state 12, ovl4_2.c): once a stage is picked the camera
// pulls back from Adeleine's sketchbook to the cast around it
// (func_80152E38_ovl4: Kirby is model 0x300B8, the minigames' Kirby, who
// waves, animation 0x30116). The players who will start the stage stand
// beside him, as in a cutscene (draw_partner), each in his pose a few
// draws behind the one before (as on the title).
constexpr uint32_t kCurrentCamera = 0x8004A7C8;  // omCurrentCamera: the camera drawing (its Camera: eye, at)
constexpr float kSelectWidth = 100.0f;           // Kirby's width there
// Kirby is at the picture's right edge, Dedede behind him and the stump
// with the book to his left: one at his left, one behind him, one behind
// the first (as kScenePlaces: to the left in the picture, away).
constexpr ScenePlace kSelectPlaces[kPlayers - 1] = {{0.9f, 0.9f}, {-0.5f, 1.9f}, {1.2f, 2.1f}};

struct Select {
    uint32_t root = 0;  // whose poses these are
    int frames = 0;
    int shown = -1;     // (trace)
    std::array<std::array<uint32_t, kPoseDObjs * kPoseWordCount>, kPoseHistory> poses{};
    std::array<int, kPoseHistory> parts{};
} g_select;

void select_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot) {
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    if (root == 0 || !halberd::game_ram(root)) {
        original(rdram, ctx);
        return;
    }
    if (root != g_select.root) {  // a new stage select: its models are new memory
        g_select.root = root;
        g_select.frames = 0;
        g_select.shown = -1;
        models_gone();
    }
    draw_first(rdram, ctx, original, gobj, slot);
    uint32_t parts[kPoseDObjs];
    const int n = pose_parts(rdram, root, parts);
    const int now = g_select.frames % kPoseHistory;
    pose_read(rdram, parts, n, g_select.poses[now].data());
    g_select.parts[now] = n;
    g_select.frames++;
    int people[kPlayers - 1], shown = 0;
    for (int p = 1; p < kPlayers; p++) {
        if (start_shows(rdram, p)) people[shown++] = p;
    }
    if (g_trace && shown != g_select.shown) {
        g_select.shown = shown;
        fprintf(stdout, "[halberd] co-op trace: stage select: %d Kirby%s beside Kirby\n", shown, shown == 1 ? "" : "s");
        fflush(stdout);
    }
    const uint32_t camera = word(rdram, kCurrentCamera);
    const uint32_t cam = camera != 0 && halberd::game_ram(camera) ? word(rdram, camera + kGObjDObj) : 0;
    if (shown == 0 || cam == 0 || !halberd::game_ram(cam)) return;
    float away[2] = {word_float(rdram, cam + kCameraAt) - word_float(rdram, cam + kCameraEye),
                     word_float(rdram, cam + kCameraAt + 8) - word_float(rdram, cam + kCameraEye + 8)};
    const float down = word_float(rdram, cam + kCameraEye + 4) - word_float(rdram, cam + kCameraAt + 4);
    // (not while it still looks down at the book: they would show at its edge)
    if (!(std::sqrt(away[0] * away[0] + away[1] * away[1]) > down) || !unit(away[0], away[1])) return;
    const float right[2] = {-away[1], away[0]};
    for (int k = 0; k < shown; k++) {
        const int back = std::min(kTitleLag * (k + 1), g_select.frames - 1);
        const int then = (g_select.frames - 1 - back) % kPoseHistory;
        const bool lag = back > 0 && g_select.parts[then] == n;
        if (lag) pose_write(rdram, parts, n, g_select.poses[then].data());
        const ScenePlace& p = kSelectPlaces[k];
        draw_copy(rdram, ctx, original, gobj, slot, people[k], (-p.side * right[0] + p.back * away[0]) * kSelectWidth,
                  (-p.side * right[1] + p.back * away[1]) * kSelectWidth);
        if (lag) pose_write(rdram, parts, n, g_select.poses[now].data());
    }
}

// func_800A34C8: the Boss Battles, from the first boss to the last. They call
// a won run perfect by gKirbyHp, the lead's: with others, only if they all have
// full health and nobody went down.
void around_battles(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kResult = 0x800D6B6C, kWon = 2, kPerfect = 3;  // D_800D6B6C
    original(rdram, ctx);
    if (!g_options.on || word(rdram, kResult) != kPerfect) return;
    for (int p = 0; p < kPlayers; p++) {
        if (g_start.any_lost || g_start.hurt[p]) word(rdram, kResult) = kWon;
    }
}

// func_800F6AD4(mode): a level's run (a room, until it changes level or
// area or Kirby is out); mode 0 the game's, 1 a demo.
void around_level_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    // Boss Battles run each boss as a level of its own, and the health is kept
    // from one to the next: the players come along as to a next area.
    constexpr uint32_t kBossList = 0x800BE438;  // D_800BE438: world, stage and a third word each, then -1
    constexpr uint32_t kRunWorld = 0x800D6B98, kRunStage = 0x800D6B9C, kBattles = 0x800D6B6C;  // (1: given up)
    const bool battles = word(rdram, kGameState) == kStateBossBattles;
    const bool play = static_cast<int32_t>(ctx->r4) == 0 || battles;  // (else the title's demo, left as it is)
    bool last_boss_of_all = false, revived = false;
    if (battles) {
        const auto at = [&](uint32_t n) { return word(rdram, kRunWorld) == word(rdram, kBossList + 12 * n) && word(rdram, kRunStage) == word(rdram, kBossList + 12 * n + 4); };
        uint32_t n = 0;
        while (n < 16 && word(rdram, kBossList + 12 * n) != 0xFFFFFFFF && !at(n)) n++;
        if (n == 0) {
            std::fill(std::begin(g_start.lost), std::end(g_start.lost), false);
            std::fill(std::begin(g_start.hurt), std::end(g_start.hurt), false);
            g_start.any_lost = false;
            g_start.last_end = 0;
            g_carry = {};  // (no powers there)
        }
        if (n != 0 && g_options.boss_battles == Options::kRevive && start_any_lost(rdram)) {
            std::fill(std::begin(g_start.lost), std::end(g_start.lost), false);
            revived = true;  // (start_frame has them join)
        }
        last_boss_of_all = word(rdram, kBossList + 12 * (n + 1)) == 0xFFFFFFFF;
        forget_footing();
        g.pose = g.pose_lead_pending = false;
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: Boss Battles: boss %u (world %u stage %u)%s\n", n + 1, word(rdram, kRunWorld) + 1,
                    word(rdram, kRunStage) + 1, last_boss_of_all ? ", the last" : "");
            fflush(stdout);
        }
    }
    g_start.pending = play && g_options.on && (g_start.last_end != kLevelEndNextArea || revived);
    original(rdram, ctx);
    g_start.pending = false;
    if (!play) return;
    g_start.last_end = word(rdram, kLevelEndKindAt);
    if (battles) g_start.last_end = g_start.last_end == 6 || last_boss_of_all || word(rdram, kBattles) == 1 ? 6 : kLevelEndNextArea;
    if (g_start.last_end != kLevelEndNextArea) carry_end(rdram);  // (each player's power to the next level)
    // Out of the level (not to its next area) with player 2-4 leading:
    // player 1 leads again, in the menus (the game's controller) and the
    // next level, the one led as a partner in its place.
    if (g_start.last_end != kLevelEndNextArea && lead_person() != 0) {
        for_partners([&](int i) {
            if (g.k[i].person == 0) g.k[i].person = lead_person();
        });
        g.k[0].person = 0;
        g.lead_back = 0;
        g.hud_split = 0;
        halberd::input_set_lead(0);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: start: player 1 leads again\n");
            fflush(stdout);
        }
    }
}
