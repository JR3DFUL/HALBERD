// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: enemies and bosses in step (Online with a game each).

// ---------------------------------------------------------------- in step
//
// Each PC runs the enemies and bosses of its room itself ("things"). What one
// does goes by the move it is in (a number of its own kind), how long it has
// been in it, its luck and the Kirby it goes for. For each, the PC that has it
// longest leads and says those, and the others see to it that theirs is as far:
//   - one that is behind runs more often until it is (step_round: it and what
//     it made, as the game's object manager runs them), one that is ahead waits;
//   - one in another move begins the leader's. A move starts an object's process
//     anew with a function (assign_new_process_entry), or that function goes from
//     one to the next by a table (utilFuncTableJump; it is told to
//     func_801A0D50_ovl7). So with that function, the object's state, its luck
//     and what it keeps by slot as the move began, and as many runs as the
//     leader's is in it, it is where the leader's is. So does one that has only
//     just come here, in the middle of a fight.
// So what they throw is the same too: it comes from the same move with the same
// luck, at the same Kirby. That Kirby may be one of another PC: then it stands
// where the enemy looks for player 1 while the enemy runs (view_enter).
// In the runs more nothing touches a Kirby, and nobody hears them.

constexpr uint32_t kMoveOf[] = {0x800DDC50, 0x800DDE10, 0x800DDFD0};  // gEntityFuncListIDArray, D_800DDE10, D_800DDFD0
constexpr uint32_t kObjectLists = 0x8004A578, kProcessLists = 0x8004A560;  // omGObjListHead[32], omGObjProcList[4]
// A room's large guarder is in no list, nor are a boss's parts that go by
// themselves (Whispy Woods' small trees): those by the order they come in.
constexpr uint32_t kGuarder = kThings, kPartsFrom = kThings + 1, kSteps = kPartsFrom + 8;
constexpr int kMuchLonger = 45;  // updates: less apart and the first PC leads

constexpr uint32_t kProcessesOf[] = {0x800DE510, 0x800DE6D0, 0x800DE890, 0x800DEA50, 0x800DEC10};  // gEntityGObjProcessArray and those after it
constexpr uint32_t kCallsOf[] = {0x800DEF90, 0x800DF150, 0x800DF310};  // functions of an object, by slot
constexpr uint32_t kKeeps = 0x800E93A0, kKept = 32;  // f32/s32 [kKept][kSlots]: what kinds of enemies keep for themselves
using Kept = std::array<uint32_t, kKept>;
struct Began {  // how a move did
    std::array<uint32_t, 3> state{}, calls{};
    uint32_t entry = 0;  // 0: not with a process of its own
    uint32_t process = 0;
    uint8_t number = 0;  // which move of it that is
};
struct Step {
    uint32_t slot = 0, gobj = 0;  // here, 0: not
    int had = 0;                  // updates it is here
    uint32_t move = 0, before = 0;
    int age = 0;                  // updates in the move
    uint32_t entry = 0, process = 0;  // its process began anew with that, since it was looked at
    bool jumped = false;          // it went to a move by the table since; then:
    Luck::Numbers jump_luck;
    Kept kept{}, jump_kept{}, their_kept{};  // as its move began
    int their_kept_of = -1;       // (which move that is)
    Began began, theirs;
    int begun = -1;               // the leader's move it was put into
    Luck::Numbers now, start;     // its luck as of the last update; as it came into the move
    std::array<Luck::Numbers, 64> past{};  // its luck by the updates in the move
    int due = -1;                 // where in the move its luck will be `due_luck`: the leader's there
    Luck::Numbers due_luck;
    int waits = 0, waited = 0;    // updates it waits yet; has waited in this move
    int apart = 0;                // updates in another move than the leader's, or in another place in it
    int all = 0;                  // and since it was in step
    int aim_pc = -1, aim_pad = 0, aim_for = 0;  // the Kirby it goes for, updates until it looks again
    // the leader's
    int leader = -1, fresh = 0, their_had = 0, their_age = 0;
    uint32_t their_move = 0;
    Luck::Numbers their_now, their_start;
    bool news = false, placed = false;
    float pos[3] = {}, angle = 0.0f, along = 0.0f, facing = 1.0f;
    int32_t node = -1;            // its piece of the path, if it walks it
};
std::array<Step, kSteps> g_steps;
std::array<std::pair<uint32_t, uint32_t>, kSlots> g_loop_of{};  // by slot: its object, the function that goes from move to move
bool in_ram(uint32_t a) { return a != 0 && halberd::game_ram(a); }
bool g_step_round = false;  // a run more is on
bool g_step_quiet = false;
recomp_func_t* g_run_update = nullptr;   // omGUpdateObj(GObj*), as the hooks get it
recomp_func_t* g_run_process = nullptr;  // omGDispatchProc(GObjProcess*)

const bool g_steps_off = std::getenv("HALBERD_NO_STEPS") != nullptr;  // (test aid)

bool steps_on(uint8_t* rdram) { return !g_steps_off && things_on(rdram) && g_things_room != ~0u; }
bool boss_like(uint8_t* rdram, uint32_t slot) {
    const uint32_t job = word(rdram, kJobKind + 4 * slot);
    return job == kMinibossJob || job == kBossJob;
}
// Which it is that made what is in a slot (or it itself), kSteps: none.
uint32_t step_of(uint8_t* rdram, uint32_t slot) {
    for (int depth = 0; depth < 5; depth++) {
        if (slot == 0 || slot >= kSlots || word(rdram, kGObjOf + 4 * slot) == 0 || !enemy_job(word(rdram, kJobKind + 4 * slot))) return kSteps;
        for (uint32_t i = 0; i < kSteps; i++) {
            if (g_steps[i].slot == slot && g_steps[i].gobj == word(rdram, kGObjOf + 4 * slot)) return i;
        }
        const uint32_t parent = word(rdram, kParentOf + 4 * slot);
        if (parent == slot) return kSteps;
        slot = parent;
    }
    return kSteps;
}
int step_leader(uint32_t i) { return i < kSteps ? g_steps[i].leader : -1; }

uint32_t step_move(uint8_t* rdram, uint32_t slot) {  // (the third is what goes on beside it; some kinds have only that)
    const uint32_t first = word(rdram, kMoveOf[0] + 4 * slot);
    return mix(mix(first, word(rdram, kMoveOf[1] + 4 * slot)), static_cast<int32_t>(first) < 0 ? word(rdram, kMoveOf[2] + 4 * slot) : 0);
}
// assign_new_process_entry(process, function): what this slot does starts over.
void around_new_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r4), gobj = in_ram(proc) ? word(rdram, proc + kProcGObj) : 0;
    const uint32_t entry = static_cast<uint32_t>(ctx->r5);
    original(rdram, ctx);
    const uint32_t slot = in_ram(gobj) ? word(rdram, gobj + kGObjObjId) : 0;
    if (slot == 0 || slot >= kSlots || !steps_on(rdram)) return;
    for (Step& s : g_steps) {
        if (s.slot != slot || s.gobj != gobj) continue;
        for (uint32_t k = 0; k < std::size(kProcessesOf); k++) {
            if (word(rdram, kProcessesOf[k] + 4 * slot) == proc) s.entry = entry, s.process = k;
        }
    }
}
void around_sound(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (g_step_round && g_step_quiet) return void(ctx->r2 = 0);
    original(rdram, ctx);
}
Kept keeps(uint8_t* rdram, uint32_t slot) {
    Kept k;
    for (uint32_t n = 0; n < kKept; n++) k[n] = word(rdram, kKeeps + 4 * kSlots * n + 4 * slot);
    return k;
}
// utilFuncTableJump(which, count, table): in an object's process, by its state: it goes to that move.
void around_table_jump(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kProcessNow = 0x8004A7D0;  // omCurrentProc
    const uint32_t slot = steps_on(rdram) ? current_slot(rdram) : 0, process = word(rdram, kProcessNow);
    // (Its first process is the one that goes from move to move. What it does each tick has one of its own, and a table too.)
    if (slot != 0 && slot < kSlots && process != 0 && process == word(rdram, kProcessesOf[0] + 4 * slot) && static_cast<uint32_t>(ctx->r4) < static_cast<uint32_t>(ctx->r5)) {
        for (Step& s : g_steps) {
            if (s.slot != slot || word(rdram, kMoveOf[0] + 4 * slot) != static_cast<uint32_t>(ctx->r4)) continue;
            s.jumped = true;
            s.jump_luck = {word(rdram, kRandomSeed), half(rdram, kSoftSeed)};
            s.jump_kept = keeps(rdram, slot);
        }
    }
    original(rdram, ctx);
}
// func_801A0D50_ovl7(function): the one that goes from move to move, for after a hit.
void around_loop_told(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t slot = current_slot(rdram), loop = static_cast<uint32_t>(ctx->r4);
    original(rdram, ctx);
    if (slot < kSlots) g_loop_of[slot] = {word(rdram, kGObjOf + 4 * slot), loop};
}
void step_luck(Step& s, const Luck::Numbers& n) { luck_of(s.slot).take(n), s.now = luck_of(s.slot); }
// The leader's luck as it was `their_age` updates into the move, for here: as
// many numbers further as were taken here since. If it is yet to come here, then.
void step_luck_heard(Step& s) {
    if (s.their_age > s.age) {
        if (s.due < 0) s.due = s.their_age, s.due_luck = s.their_now;
        return;
    }
    if (s.age - s.their_age >= static_cast<int>(s.past.size())) return;
    const Luck::Numbers then = s.past[s.their_age % s.past.size()];
    Luck::Numbers to = s.their_now;
    if (then.hard == to.hard && then.soft == to.soft) return;
    const auto next = [](uint32_t v) { return v * 0x343FD + 0x269EC3; };  // (random_u16)
    int n = 0;
    for (uint32_t v = then.hard; v != s.now.hard && n < 256; v = next(v)) n++;
    if (n == 256) return step_luck(s, to);
    while (n-- > 0) to.hard = next(to.hard);
    to.soft = static_cast<uint16_t>(to.soft + s.now.soft - then.soft) & 0x3FF;  // (random_soft_u16: a place in a list)
    step_luck(s, to);
}
void step_look(uint8_t* rdram, Step& s) {  // after each of its updates
    const uint32_t move = step_move(rdram, s.slot);
    if (move != s.move || s.entry != 0 || s.jumped) {
        const auto& [gobj, loop] = g_loop_of[s.slot];
        s.before = s.move, s.move = move;
        s.age = s.waited = 0, s.due = -1;
        s.start = s.jumped ? s.jump_luck : s.now;
        s.kept = s.jumped ? s.jump_kept : keeps(rdram, s.slot);
        luck_of(s.slot).made = 0;
        s.began.entry = s.entry != 0 ? s.entry : s.jumped && gobj == s.gobj ? loop : 0, s.began.process = s.entry != 0 ? s.process : 0;
        if (++s.began.number == 0) s.began.number = 2;
        for (int k = 0; k < 3; k++) s.began.state[k] = word(rdram, kMoveOf[k] + 4 * s.slot), s.began.calls[k] = word(rdram, kCallsOf[k] + 4 * s.slot);
    } else {
        s.age++;
    }
    s.entry = 0, s.jumped = false;
    s.now = luck_of(s.slot);
    if (s.age == s.due && s.move == s.their_move) step_luck(s, s.due_luck);
    if (s.age >= s.due) s.due = -1;
    s.past[s.age % s.past.size()] = s.now;
}

// It and what it made once more, as omUpdateAll does. (kBosses: every boss and part of one.)
constexpr uint32_t kBosses = ~0u;
bool of_boss_fight(uint8_t* rdram, uint32_t i) {
    return i < kSteps && i != kGuarder && g_steps[i].slot != 0 && (i >= kPartsFrom || boss_like(rdram, g_steps[i].slot));
}
void step_round(uint8_t* rdram, const recomp_context* ctx, uint32_t which, bool particles) {
    if (g_run_update == nullptr || g_run_process == nullptr) return;
    // (Beyond a few in an update, the particles go on too: all they let out would be about at once.)
    constexpr uint32_t kParticlesRun = static_cast<uint32_t>(-6), kGeneratorsRun = static_cast<uint32_t>(-7);
    const auto its = [&](uint32_t gobj) {
        if (!in_ram(gobj)) return false;
        const uint32_t slot = word(rdram, gobj + kGObjObjId);
        if (particles && (slot == kParticlesRun || slot == kGeneratorsRun)) return true;
        return slot < kSlots && word(rdram, kGObjOf + 4 * slot) == gobj && (which == kBosses ? of_boss_fight(rdram, step_of(rdram, slot)) : step_of(rdram, slot) == which);
    };
    const auto run = [&](recomp_func_t* original, uint32_t what, uint32_t gobj, uint32_t next) {
        recomp_context c = *ctx;
        c.r4 = static_cast<gpr>(static_cast<int32_t>(what));
        run_object(rdram, &c, original, gobj, next);
        return static_cast<uint32_t>(c.r2);
    };
    // (Some draw as they run. What the frame draws comes from its own runs.)
    constexpr uint32_t kHeads = 0x8004A3D0;  // gDisplayListHeads[4]
    constexpr uint32_t kHeap = 0x8004A404;   // gGraphicsHeap.ptr
    std::array<uint32_t, 5> heads{};
    for (uint32_t k = 0; k < 4; k++) heads[k] = word(rdram, kHeads + 4 * k);
    heads[4] = word(rdram, kHeap);
    g_step_round = true;
    for (uint32_t list = 0; list < 32; list++) {
        int n = 0;
        for (uint32_t o = word(rdram, kObjectLists + 4 * list); in_ram(o) && n < 256; n++) {
            const uint32_t next = word(rdram, o + 4);
            const bool runs = (word(rdram, o + 0x44) & 0x40) == 0 && word(rdram, o + 0x14) != 0;  // GObj.flags, .onUpdate
            o = runs && its(o) ? run(g_run_update, o, o, next) : next;
        }
    }
    for (int list = 3; list >= 0; list--) {
        int n = 0;
        for (uint32_t p = word(rdram, kProcessLists + 4 * list); in_ram(p) && n < 512; n++) {
            const uint32_t next = word(rdram, p + 8), gobj = word(rdram, p + kProcGObj);
            p = byte_at(rdram, p + 0x15) == 0 && its(gobj) ? run(g_run_process, p, gobj, next) : next;  // GObjProcess.paused
        }
    }
    g_step_round = false;
    for (uint32_t k = 0; k < 4; k++) word(rdram, kHeads + 4 * k) = heads[k];
    word(rdram, kHeap) = heads[4];
}

// Into the leader's move, as it began. False: that was no process of its own.
bool step_begin(uint8_t* rdram, const recomp_context* ctx, Step& s) {
    const Began& b = s.theirs;
    if (b.entry == 0 || b.process >= std::size(kProcessesOf) || g_assign_process == nullptr || s.begun == b.number) return false;
    const uint32_t process = word(rdram, kProcessesOf[b.process] + 4 * s.slot);
    if (!in_ram(process) || word(rdram, process + kProcGObj) != s.gobj) return false;
    const auto known = [&](uint32_t f) { return halberd::game_function_here(rdram, f); };
    if (!known(b.entry) || !std::all_of(b.calls.begin(), b.calls.end(), [&](uint32_t f) { return f == 0 || known(f); })) return false;
    const bool boss = boss_like(rdram, s.slot);
    if (boss && s.their_kept_of != b.number && s.apart < 40) return false;  // (that is on its way)
    s.begun = b.number;
    for (uint32_t n = 0; n < kKept && boss && s.their_kept_of == b.number; n++) {
        // (What is where in memory, and which slot something is in, is each PC's own.)
        uint32_t& own = word(rdram, kKeeps + 4 * kSlots * n + 4 * s.slot);
        const uint32_t v = s.their_kept[n];
        if (v >= 0x80240000 && v < 0x81000000) continue;
        if (own != 0 && own < kSlots && word(rdram, kGObjOf + 4 * own) != 0 && (step_of(rdram, own) < kSteps || own == word(rdram, kParentOf + 4 * s.slot))) continue;
        own = v;
    }
    for (int k = 0; k < 3; k++) word(rdram, kMoveOf[k] + 4 * s.slot) = b.state[k], word(rdram, kCallsOf[k] + 4 * s.slot) = b.calls[k];
    call(rdram, ctx, g_assign_process, process, b.entry);
    step_luck(s, s.their_start);
    luck_of(s.slot).made = 0;
    s.move = step_move(rdram, s.slot), s.before = 0;
    s.age = s.waited = 0, s.due = -1;
    s.past[0] = s.now;
    s.start = s.their_start, s.entry = 0, s.jumped = false;
    s.began = b;
    return true;
}

// Whether what is in there waits now (run_object).
bool step_waits(uint8_t* rdram, uint32_t gobj) {
    if (g_step_round || !steps_on(rdram) || gobj == 0) return false;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot == 0 || slot >= kSlots || !enemy_job(word(rdram, kJobKind + 4 * slot))) return false;
    const uint32_t i = step_of(rdram, slot);
    return i < kSteps && g_steps[i].waits > 0;
}

// Whom one goes for: the leader's choice. A boss takes any and another every
// while, others the nearest.
void step_aims(uint8_t* rdram, uint32_t i) {
    Step& s = g_steps[i];
    if (g_others.empty()) return void(s.aim_pc = -1);
    if (--s.aim_for > 0 && s.aim_pc >= 0) return;
    struct One {
        int pc, pad;
        float d2;
    };
    std::vector<One> all;
    const auto add = [&](int pc, int pad, const float p[3]) {
        float d2 = 0.0f;
        for (int k = 0; k < 3; k++) {
            const float d = p[k] - word_float(rdram, kPosOf[k] + 4 * s.slot);
            d2 += d * d;
        }
        all.push_back({pc, pad, d2});
    };
    for (int p = 0; p < kPlayers; p++) {
        if (!other_plays(rdram, p) || (p != 0 && !g.k[p].active) || held(p)) continue;
        const uint32_t at = 4 * kSlotOf[p];
        const float pos[3] = {word_float(rdram, kPosX + at), word_float(rdram, kPosY + at), word_float(rdram, kPosZ + at)};
        add(halberd::online::session_me(), std::max(0, p == 0 ? lead_person() : g.k[p].person), pos);
    }
    for (const Other& o : g_others) add(o.pc, o.pad, o.pos);
    if (all.empty()) return void(s.aim_pc = -1);
    const One* to = nullptr;
    if (i >= kPartsFrom) {  // (as what it is a part of)
        const uint32_t of = step_of(rdram, word(rdram, kParentOf + 4 * s.slot));
        s.aim_pc = of < kSteps ? g_steps[of].aim_pc : -1, s.aim_pad = of < kSteps ? g_steps[of].aim_pad : 0;
        return;
    }
    if (boss_like(rdram, s.slot) || i == kGuarder) {
        s.aim_for = kRepickFrames + static_cast<int>(target_random() % kRepickSpread);
        to = &all[target_random() % all.size()];
    } else {
        s.aim_for = kLookFrames;
        const One* now = nullptr;
        for (const One& o : all) {
            if (to == nullptr || o.d2 < to->d2) to = &o;
            if (o.pc == s.aim_pc && o.pad == s.aim_pad) now = &o;
        }
        if (now != nullptr && to->d2 > kMuchNearer * kMuchNearer * now->d2) to = now;
    }
    s.aim_pc = to->pc, s.aim_pad = to->pad;
}
// The Kirby of another PC something goes for (nullptr: one of here, or who the
// rest of "targets" says), or the place of one of here in `place` (-1).
const Other* step_aim(uint8_t* rdram, uint32_t slot, int& place) {
    place = -1;
    if (!steps_on(rdram)) return nullptr;
    const uint32_t i = step_of(rdram, slot);
    if (i >= kSteps || g_steps[i].aim_pc < 0) return nullptr;
    if (g_steps[i].aim_pc != halberd::online::session_me()) return other(g_steps[i].aim_pc, g_steps[i].aim_pad);
    place = place_of_person(g_steps[i].aim_pad);
    return nullptr;
}

bool step_senior(int had, int pc, int than, int than_pc) {
    return std::abs(had - than) > kMuchLonger ? had > than : pc < than_pc;
}

void step_place(uint8_t* rdram, Step& s, float by) {  // (where a boss is; an enemy: "things")
    if (!std::exchange(s.placed, false)) return;
    const auto to = [&](uint32_t at, float v) {
        const float now = word_float(rdram, at + 4 * s.slot);
        if (std::isfinite(now)) v = now + (v - now) * by;
        word(rdram, at + 4 * s.slot) = float_bits(v);
    };
    constexpr uint32_t kNow[3] = {kCurPosX, kCurPosY, kCurPosZ};
    for (int k = 0; k < 3; k++) {
        const float d = s.pos[k] - word_float(rdram, kPosOf[k] + 4 * s.slot);
        to(kPosOf[k], s.pos[k]);
        if (std::isfinite(d)) to(kNow[k], word_float(rdram, kNow[k] + 4 * s.slot) + d);
    }
    if (const float turn = std::remainder(s.angle - word_float(rdram, kAngleY + 4 * s.slot), 6.2831853f); std::isfinite(turn)) to(kAngleY, word_float(rdram, kAngleY + 4 * s.slot) + turn);
    uint32_t& node = word(rdram, kRailNode + 4 * s.slot);
    if (static_cast<int32_t>(node) < 0 || s.node < 0 || !node_ok(rdram, static_cast<uint32_t>(s.node)) || !(s.along >= -0.01f && s.along <= 1.01f)) return;
    const bool same = std::exchange(node, static_cast<uint32_t>(s.node)) == static_cast<uint32_t>(s.node);
    if (same) to(kRailProgress, s.along);
    else word(rdram, kRailProgress + 4 * s.slot) = float_bits(s.along);
    word(rdram, kFacing + 4 * s.slot) = float_bits(s.facing);
}

// A boss's entrance makes what it has all the fight (its health, its parts), and
// several come one after another. Who comes in the middle has it all run through first.
bool step_entered(uint32_t i) {
    const Step& s = g_steps[i];
    const bool bar = g_boss_bars != 0 || s.leader < 0 || g_bars_of[s.leader] == 0;
    return s.theirs.number <= 1 || (s.began.number >= 2 && bar) || (i >= kPartsFrom && s.age >= 600);
}
bool step_comes(const Step& s) { return s.had < 90 && s.their_had > s.had + kMuchLonger; }
void steps_enter(uint8_t* rdram, const recomp_context* ctx) {
    constexpr int kAtOnce = 120;
    const auto left = [&] {
        for (uint32_t i = 0; i < kSteps; i++) {
            const Step& s = g_steps[i];
            if (of_boss_fight(rdram, i) && word(rdram, kGObjOf + 4 * s.slot) == s.gobj && s.leader >= 0 && step_comes(s) && !step_entered(i)) return true;
        }
        return false;
    };
    g_step_quiet = true;
    for (int n = 0; n < kAtOnce && left(); n++) {
        step_round(rdram, ctx, kBosses, n >= 4);
        for (uint32_t i = 0; i < kSteps; i++) {
            if (of_boss_fight(rdram, i) && word(rdram, kGObjOf + 4 * g_steps[i].slot) == g_steps[i].gobj) step_look(rdram, g_steps[i]);
        }
    }
    g_step_quiet = false;
}

// What the leader said last, against what is here.
void step_follow(uint8_t* rdram, const recomp_context* ctx, uint32_t i) {
    constexpr int kAtOnce = 120, kMost = 9000;  // runs in one update; in all (five minutes)
    Step& s = g_steps[i];
    const bool boss = i >= kThings || boss_like(rdram, s.slot);
    const bool comes = step_comes(s);  // it is only just here: at once
    const bool news = std::exchange(s.news, false), same = s.move == s.their_move;
    const auto there = [&] { return word(rdram, kGObjOf + 4 * s.slot) == s.gobj; };
    const auto run = [&](int runs, const auto& until) {
        g_step_quiet = true;
        for (int n = 0; n < runs && s.all < kMost && there() && !until(); n++, s.all++) {
            step_round(rdram, ctx, i, n >= 4);
            if (there()) step_look(rdram, s);
        }
        g_step_quiet = false;
    };
    if (boss && i != kGuarder && !step_entered(i)) return void(s.apart = 0);
    const int d = same ? s.their_age + (news ? 0 : 29 - s.fresh) - s.age : 0;
    if (same && std::abs(d) <= 2) {
        s.apart = s.all = 0;
        if (news) step_luck_heard(s);
        return;
    }
    if (!same && s.their_move == s.before && s.age <= 4) return;  // (it has come to its next move, and what was said is from just before)
    s.apart++;
    const auto far_enough = [&] { return s.move != s.their_move || s.age >= s.their_age + (news ? 0 : 29 - s.fresh); };
    if (same && d > 0 && d <= 40) {
        if (news) run(std::max(1, d / 4), far_enough);
        return;
    }
    if ((same && d < 0 && d >= -40) || (!same && s.their_move == s.before && s.age < 40)) {
        if (s.waited++ < 45) {  // (it is ahead: the leader comes to it yet)
            s.waits = 1;
            return;
        }
    }
    // (Some have one move all the fight: that one ran on from its beginning here as there.)
    const bool only = same && s.began.number <= 1 && s.theirs.number <= 1;
    if (!only && news && (comes || s.apart > 12) && step_begin(rdram, ctx, s)) {
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: %u begins the leader's move (%d in it)\n", i, s.their_age);
            fflush(stdout);
        }
        if (s.their_age > 0) run(1, [] { return false; });
        run(kAtOnce, far_enough);
        if (there()) step_place(rdram, s, 1.0f);
    } else if (same && d > 0) {
        // (An enemy may stand in one move for minutes: no more than its first ten seconds matter.)
        if (boss || s.all < 300) run(boss ? kAtOnce : 20, far_enough);
    }
}

void step_kept_hear(Reads& in, int pc) {
    const uint32_t i = in.u8(), number = in.u8();
    Kept kept;
    for (uint32_t& v : kept) v = in.u32();
    if (!in.ok || i >= kSteps || g_steps[i].slot == 0 || g_steps[i].leader != pc) return;
    g_steps[i].their_kept = kept, g_steps[i].their_kept_of = static_cast<int>(number);
}
void steps_hear(Reads& in, int pc) {
    const int me = halberd::online::session_me();
    for (uint32_t n = in.u8(); n > 0 && in.ok; n--) {
        const uint32_t i = in.u8(), life = in.u8();
        const int had = static_cast<int>(in.u16());
        const uint32_t move = in.u32();
        Began began;
        for (uint32_t& v : began.state) v = in.u32();
        for (uint32_t& v : began.calls) v = in.u32();
        began.entry = in.u32(), began.process = in.u8(), began.number = static_cast<uint8_t>(in.u8());
        const int age = static_cast<int>(in.u16());
        Luck::Numbers now, start;
        now.hard = in.u32(), now.soft = static_cast<uint16_t>(in.u16());
        start.hard = in.u32(), start.soft = static_cast<uint16_t>(in.u16());
        const int aim_pc = static_cast<int>(in.u8()) - 1, aim_pad = static_cast<int>(in.u8());
        float pos[3] = {}, angle = 0.0f, along = 0.0f;
        int32_t node = -1;
        const uint32_t placed = in.u8();  // (1, 2: it goes left)
        if (placed != 0) {
            for (float& v : pos) v = in.real();
            angle = in.real(), node = static_cast<int16_t>(in.u16()), along = in.real();
        }
        if (!in.ok || i >= kSteps) return;
        Step& s = g_steps[i];
        if (s.slot == 0 || (i < kThings && g_things[i].life != static_cast<uint8_t>(life))) continue;
        if (!step_senior(had, pc, s.had, me)) {
            if (s.leader == pc) s.leader = -1;
            continue;
        }
        if (s.leader >= 0 && s.leader != pc && s.fresh > 0 && step_senior(s.their_had, s.leader, had, pc)) continue;
        s.leader = pc, s.fresh = 30, s.their_had = had;
        s.their_move = move, s.theirs = began, s.their_age = age, s.their_now = now, s.their_start = start;
        s.aim_pc = aim_pc < halberd::online::kSeats ? aim_pc : -1, s.aim_pad = std::clamp(aim_pad, 0, kPlayers - 1);
        s.news = true, s.placed = placed != 0, s.angle = angle, s.node = node, s.along = along, s.facing = placed == 2 ? -1.0f : 1.0f;
        for (int k = 0; k < 3; k++) s.pos[k] = pos[k];
    }
}

// Test aid: HALBERD_STEP_TRACE=1: where each is, several times a second.
void steps_trace(uint8_t* rdram) {
    static const bool on = std::getenv("HALBERD_STEP_TRACE") != nullptr;
    static uint32_t updates = 0;
    if (!on || ++updates % 3 != 0) return;
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    for (uint32_t i = 0; i < kSteps; i++) {
        const Step& s = g_steps[i];
        if (s.slot == 0) continue;
        std::string line;
        char item[96];
        for (uint32_t c = 1; c < kSlots; c++) {
            if (c == s.slot || word(rdram, kGObjOf + 4 * c) == 0 || step_of(rdram, c) != i) continue;
            snprintf(item, sizeof(item), " %u:%.0f,%.0f,%.0f", half(rdram, kThingKind + 2 * c), word_float(rdram, kPosX + 4 * c), word_float(rdram, kPosY + 4 * c), word_float(rdram, kPosZ + 4 * c));
            line += item;
        }
        fprintf(stdout, "[halberd] step: %lld %06X %u.%u %s move %u/%08X age %d at %.0f,%.0f,%.0f hp %.0f %s aim %d.%d%s |%s # %X %X %X by %X.%u bar %.0f\n", ms, g_things_room, i, i < kThings ? g_things[i].life : 0u, boss_like(rdram, s.slot) || i == kGuarder ? "boss" : "enemy",
                word(rdram, kMoveOf[0] + 4 * s.slot), s.move, s.age, word_float(rdram, kPosX + 4 * s.slot), word_float(rdram, kPosY + 4 * s.slot), word_float(rdram, kPosZ + 4 * s.slot), word_float(rdram, kHpOfSlot + 4 * s.slot),
                s.leader < 0 ? "leads" : "follows", s.aim_pc, s.aim_pad, s.waits > 0 ? " waits" : s.all > 0 ? " runs" : "", line.c_str(), word(rdram, kMoveOf[0] + 4 * s.slot), word(rdram, kMoveOf[1] + 4 * s.slot), word(rdram, kMoveOf[2] + 4 * s.slot), s.began.entry, s.began.number, word_float(rdram, kBossHp));
    }
    fflush(stdout);
}

void step_parts(uint8_t* rdram, std::array<uint32_t, kSteps - kPartsFrom>& parts) {
    for (uint32_t p = 0; p < parts.size(); p++) {
        const Step& s = g_steps[kPartsFrom + p];
        if (s.slot != 0 && word(rdram, kGObjOf + 4 * s.slot) == s.gobj) parts[p] = s.slot;
    }
    // (The game's lists have them in the order they were made. The slots differ from PC to PC.)
    for (uint32_t list = 0; list < 32; list++) {
        int n = 0;
        for (uint32_t o = word(rdram, kObjectLists + 4 * list); in_ram(o) && n < 256; o = word(rdram, o + 4), n++) {
            const uint32_t c = word(rdram, o + kGObjObjId);
            if (c == 0 || c >= kSlots || word(rdram, kGObjOf + 4 * c) != o || !boss_like(rdram, c) || std::find(parts.begin(), parts.end(), c) != parts.end()) continue;
            const uint32_t parent = word(rdram, kParentOf + 4 * c);
            if (parent == 0 || parent >= kSlots || parent == c || thing_of(rdram, c) < kThings || !boss_like(rdram, parent) || step_of(rdram, parent) >= kPartsFrom) continue;
            if (const auto free = std::find(parts.begin(), parts.end(), 0u); free != parts.end()) *free = c;
        }
    }
}

// Once an update (others_frame), before the level's.
void steps_frame(uint8_t* rdram, const recomp_context* ctx) {
    static uint32_t room = ~0u, updates = 0;
    if (std::exchange(room, things_on(rdram) ? g_things_room : ~0u) != room) g_steps = {};
    if (room == ~0u) return;
    static bool paused = false;
    if (static_cast<int32_t>(word(rdram, kPauseObj)) > 0) {
        paused = true;
        return;
    }
    if (std::exchange(paused, false)) {  // (while it stood still here, others went on)
        for (Step& s : g_steps) s.had = 0;
    }
    const uint32_t large = large_guarder(rdram);
    std::array<uint32_t, kSteps - kPartsFrom> parts{};
    step_parts(rdram, parts);
    for (uint32_t i = 0; i < kSteps; i++) {
        Step& s = g_steps[i];
        uint32_t slot = i == kGuarder ? large : i >= kPartsFrom ? parts[i - kPartsFrom] : g_things[i].slot;
        // (Not one a Kirby has, nor one that is going.)
        if (slot != 0 && (!enemy_job(word(rdram, kJobKind + 4 * slot)) || kirbys(rdram, slot) || (i < kThings && (g_things[i].pulled || g_things[i].dead || g_things[i].old || g_things[i].going > 0)))) slot = 0;
        if (slot != 0 && i < kThings && slot == large) slot = 0;
        const uint32_t gobj = slot != 0 ? word(rdram, kGObjOf + 4 * slot) : 0;
        if (slot != s.slot || gobj != s.gobj) {
            s = {};
            s.slot = slot, s.gobj = gobj;
            if (slot != 0) s.move = step_move(rdram, slot), s.now = s.start = luck_of(slot);
        }
        if (slot == 0) continue;
        s.had = std::min(s.had + 1, 0xFFFF);
        if (s.waits > 0) s.waits--;
        else step_look(rdram, s);
        if (s.fresh > 0) s.fresh--;
        else s.leader = -1;
    }
    if (!g_steps_off) {
        steps_enter(rdram, ctx);
        for (uint32_t i = 0; i < kSteps; i++) {
            Step& s = g_steps[i];
            if (s.slot == 0) continue;
            if (s.leader < 0) {
                step_aims(rdram, i);
                continue;
            }
            step_follow(rdram, ctx, i);
            if (word(rdram, kGObjOf + 4 * s.slot) == s.gobj && s.move == s.their_move && std::abs(s.their_age - s.age) <= 4) step_place(rdram, s, 0.2f);
        }
    }
    steps_trace(rdram);
    if (g_steps_off || g_others.empty()) return;
    static uint32_t kept = 0;  // what bosses keep: one an update, in turn
    for (uint32_t k = 1; k <= kSteps; k++) {
        const uint32_t i = (kept + k) % kSteps;
        const Step& s = g_steps[i];
        if (s.slot == 0 || s.leader >= 0 || !boss_like(rdram, s.slot)) continue;
        kept = i;
        Bytes b;
        b.u8(kSayKept).u8(i).u8(s.began.number);
        for (const uint32_t v : s.kept) b.u32(v);
        halberd::visitors::post(b.data);
        break;
    }
    if (++updates % 3 != 0) return;
    std::vector<uint32_t> say;  // the bosses first; of the others some each time
    static uint32_t from = 0;
    from = (from + 16) % kSteps;
    for (const bool bosses : {true, false}) {
        for (uint32_t k = 0; k < kSteps; k++) {
            const uint32_t i = (k + from) % kSteps;
            if (g_steps[i].slot != 0 && g_steps[i].leader < 0 && (i == kGuarder || boss_like(rdram, g_steps[i].slot)) == bosses && say.size() < 16) say.push_back(i);
        }
    }
    if (say.empty()) return;
    Bytes b;
    b.u8(kSaySteps).u8(static_cast<uint32_t>(say.size()));
    for (const uint32_t i : say) {
        const Step& s = g_steps[i];
        const bool placed = i == kGuarder || boss_like(rdram, s.slot);
        b.u8(i).u8(i < kThings ? g_things[i].life : 0).u16(static_cast<uint32_t>(s.had)).u32(s.move);
        for (const uint32_t v : s.began.state) b.u32(v);
        for (const uint32_t v : s.began.calls) b.u32(v);
        b.u32(s.began.entry).u8(s.began.process).u8(s.began.number).u16(static_cast<uint32_t>(std::min(s.age, 0xFFFF)));
        b.u32(s.now.hard).u16(s.now.soft).u32(s.start.hard).u16(s.start.soft);
        b.u8(static_cast<uint32_t>(s.aim_pc + 1)).u8(static_cast<uint32_t>(s.aim_pad)).u8(!placed ? 0 : word_float(rdram, kFacing + 4 * s.slot) < 0.0f ? 2 : 1);
        if (!placed) continue;
        for (const uint32_t p : kPosOf) b.real(word_float(rdram, p + 4 * s.slot));
        b.real(word_float(rdram, kAngleY + 4 * s.slot)).u16(word(rdram, kRailNode + 4 * s.slot)).real(word_float(rdram, kRailProgress + 4 * s.slot));
    }
    halberd::visitors::post(b.data);
}
