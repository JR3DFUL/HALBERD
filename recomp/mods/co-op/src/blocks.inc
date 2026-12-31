// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: star blocks, walls and floors that break (Online with a game each).

// ---------------------------------------------------------------- blocks
//
// What breaks in a room is a piece of its collision: a number of triangles
// that go together ("group"), of the room itself or of one of its moving
// pieces, and the part of the room's model they are drawn as. Four functions
// do it, whoever breaks it. One that broke here breaks on the other PCs in the
// room as well; who comes there later hears which are gone by then.

constexpr uint32_t kRoomPiece = 20;  // (the room itself; below: D_8012D948[], its moving pieces)
constexpr uint32_t kRoomCollision = 0x8012940C, kMovingCollision = 0x8012D948, kMovingBytes = 0xB8, kMovingCount = 0x8012D940;
constexpr uint32_t kRoomModelSlot = 0x801290D0, kModelParts = 0x800DFBD0;  // by slot: DObj*[]
constexpr uint32_t kTriBytes = 0x14, kTriSolid = 0x08, kTriGroup = 0x0A, kTriHolds = 0x10;  // u16 each: bits 0, 1 solid; what it takes to break it

struct Block {
    uint32_t which = 0, group = 0;
    bool gone = false;  // else cracked: it takes one more
    int heard = 0;      // told of, but whole here: how often
};
std::vector<Block> g_blocks, g_blocks_told;  // of this room: broken here; on another PC
bool g_block_theirs = false;                 // one another PC broke is broken here now
recomp_func_t* g_block_break = nullptr;      // func_8011BB98(triangle, which)
recomp_func_t* g_block_crack = nullptr;      // func_8011BD30
recomp_func_t* g_part_place = nullptr;       // utilGetTransformSRT(Vector*, DObj*)

std::array<std::vector<bool>, kRoomPiece + 1> g_block_groups;  // which there are (others tell numbers)

void blocks_forget() {
    g_blocks.clear(), g_blocks_told.clear();
    for (auto& of : g_block_groups) of.clear();
}

// A triangle of the group, 0 if the room has none such, and its part of the model.
uint32_t block_triangle(uint8_t* rdram, uint32_t which, uint32_t group, uint32_t& part) {
    if (which != kRoomPiece && which >= std::min(word(rdram, kMovingCount), kRoomPiece)) return 0;
    const uint32_t piece = which == kRoomPiece ? kRoomCollision : kMovingCollision + kMovingBytes * which, col = word(rdram, piece + 4);
    if (!halberd::game_ram(col)) return 0;
    const uint32_t triangles = word(rdram, col + 0x04), groups = word(rdram, col + 0x30), indices = word(rdram, col + 0x34);
    if (!halberd::game_ram(triangles) || !halberd::game_ram(groups) || !halberd::game_ram(indices)) return 0;
    const uint32_t count = std::min(word(rdram, col + 0x08), 1u << 16);
    auto& there = g_block_groups[which];
    if (there.empty()) {
        there.resize(1u << 16);
        for (uint32_t t = 1; t < count && halberd::game_ram(triangles + kTriBytes * (t + 1) - 1); t++) there[half(rdram, triangles + kTriBytes * t + kTriGroup)] = true;
    }
    if (!there[group & 0xFFFF]) return 0;
    const uint32_t g = groups + 6 * group;
    if (!halberd::game_ram(g + 5) || half(rdram, g) == 0) return 0;
    const uint32_t index = indices + 2 * half(rdram, g + 2);
    if (!halberd::game_ram(index + 2 * half(rdram, g) - 1)) return 0;
    for (uint32_t k = 0; k < half(rdram, g); k++) {
        if (half(rdram, index + 2 * k) >= count) return 0;
    }
    const uint32_t triangle = triangles + kTriBytes * half(rdram, index);
    if (!halberd::game_ram(triangle + kTriBytes - 1) || half(rdram, triangle + kTriGroup) != group) return 0;
    const uint32_t slot = which == kRoomPiece ? word(rdram, kRoomModelSlot) : byte_at(rdram, piece + 1);
    const uint32_t parts = slot < kSlots ? word(rdram, kModelParts + 4 * slot) : 0;
    if (!halberd::game_ram(parts) || !halberd::game_ram(parts + 4 * half(rdram, g + 4) + 3)) return 0;
    part = word(rdram, parts + 4 * half(rdram, g + 4));
    return halberd::game_ram(part) ? triangle : 0;
}

void block_trace(const char* what, uint32_t which, uint32_t group) {
    if (!g_trace) return;
    fprintf(stdout, "[halberd] co-op trace: block %u.%u %s\n", which, group, what);
    fflush(stdout);
}
void block_note(uint32_t which, uint32_t group, bool gone) {
    for (Block& b : g_blocks) {
        if (b.which == which && b.group == group) return void(b.gone = b.gone || gone);
    }
    g_blocks.push_back({which, group, gone});
}

void around_block(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, bool gone, bool say) {
    const uint32_t triangle = static_cast<uint32_t>(ctx->r4), which = static_cast<uint32_t>(ctx->r5);
    const bool ok = halberd::online::own_games() && things_on(rdram) && halberd::game_ram(triangle) && which <= kRoomPiece;
    const uint32_t group = ok ? half(rdram, triangle + kTriGroup) : 0;
    const bool new_one = ok && (half(rdram, triangle + kTriSolid) & 3) != 0;  // (one swing can meet several of its triangles)
    original(rdram, ctx);
    if (!new_one || g_block_theirs) return;
    block_note(which, group, gone);
    if (!say) return;
    halberd::visitors::tell(Bytes{}.u8(kSayBreak).u8(which).u16(group).u8(gone).data);
    block_trace(gone ? "breaks" : "cracks", which, group);
}
void around_block_gone(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) { around_block(rdram, ctx, original, true, true); }
void around_block_cracks(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) { around_block(rdram, ctx, original, false, true); }
// (A cracked one, as it has fallen: that comes on the other PCs by itself.)
void around_block_fell(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) { around_block(rdram, ctx, original, true, false); }

void block_as_there(uint8_t* rdram, const recomp_context* ctx, const Block& b) {
    uint32_t part = 0;
    const uint32_t triangle = block_triangle(rdram, b.which, b.group, part);
    if (triangle == 0 || g_block_break == nullptr || g_block_crack == nullptr) return;
    const bool whole = (half(rdram, triangle + kTriSolid) & 3) != 0;
    block_note(b.which, b.group, b.gone);
    if (!whole || (!b.gone && half(rdram, triangle + kTriHolds) == 0)) return;
    g_block_theirs = true;
    call(rdram, ctx, b.gone ? g_block_break : g_block_crack, triangle, b.which);
    g_block_theirs = false;
    block_trace(b.gone ? "breaks as on another PC" : "cracks as on another PC", b.which, b.group);
    if (!b.gone || g_part_place == nullptr || g_play_sound == nullptr) return;
    constexpr uint32_t kBreakSound = 0x0A;
    call(rdram, ctx, g_part_place, kPathPoint, part);
    const float at[3] = {word_float(rdram, kPathPoint), word_float(rdram, kPathPoint + 4), word_float(rdram, kPathPoint + 8)};
    if (thing_in_picture(rdram, at)) call(rdram, ctx, g_play_sound, kBreakSound);
}

void blocks_hear(uint8_t* rdram, const recomp_context* ctx, uint32_t what, Reads& in) {
    if (what == kSayBreak) {
        Block b;
        b.which = in.u8(), b.group = in.u16(), b.gone = in.u8() != 0;
        if (in.ok) block_as_there(rdram, ctx, b);
        return;
    }
    // (Those it has broken. One that broke just now is told of by itself.)
    for (uint32_t n = in.u8(); n > 0 && in.ok; n--) {
        Block b;
        b.which = in.u8(), b.group = in.u16(), b.gone = in.u8() != 0;
        if (!in.ok) return;
        const auto same = [&](const Block& o) { return o.which == b.which && o.group == b.group && (o.gone || !b.gone); };
        if (std::any_of(g_blocks.begin(), g_blocks.end(), same)) continue;
        auto t = std::find_if(g_blocks_told.begin(), g_blocks_told.end(), same);
        if (t == g_blocks_told.end()) {
            if (g_blocks_told.size() < 512) g_blocks_told.push_back(b);
        } else if (++t->heard >= 3) {
            g_blocks_told.erase(t);
            block_as_there(rdram, ctx, b);
        }
    }
}
void blocks_say() {  // now and then
    constexpr size_t kMost = 60;
    static size_t from = 0;
    if (g_blocks.empty()) return;
    if (from >= g_blocks.size()) from = 0;
    const size_t n = std::min(g_blocks.size() - from, kMost);
    Bytes b;
    b.u8(kSayBroken).u8(static_cast<uint32_t>(n));
    for (size_t i = from; i < from + n; i++) b.u8(g_blocks[i].which).u16(g_blocks[i].group).u8(g_blocks[i].gone);
    from += n;
    halberd::visitors::post(b.data);
}

// ---------------------------------------------------------------- moving pieces
//
// A room's platforms, lifts and doors (ovl2_10.c) go by how long the room is
// there, by a Kirby on them ("stood on") or near them. Each PC runs its own:
//   - by time: they are to be as far as on the PC that is in the room longest.
//     One that is behind (came later, was paused) runs them more often until
//     they are. All of them once, updates and processes in the game's order,
//     and then all of them again: a process sleeps for as long as an animation
//     is to run.
//   - near one: a Kirby of another PC counts, as long as they wait for one.

constexpr uint32_t kPieceJobs[] = {0x1D, 0x1E};  // a moving piece; what is drawn with it
struct PieceRan {
    recomp_func_t* original;
    uint32_t gobj, slot, proc;  // (proc 0: its update)
};
std::vector<PieceRan> g_pieces_ran;  // this update, in order
constexpr uint32_t kStepOf[] = {0x800E3050, 0x800E3210, 0x800E33D0};  // per slot: how far it went this update, for who stands on it
constexpr uint32_t kNextOf[] = {0x800E25D0, 0x800E2790, 0x800E2950};
struct PieceMore {
    uint32_t slot;
    float went[3], step[3];  // in the runs more; what its own run left
    bool on;                 // `went` is in there now
};
std::vector<PieceMore> g_pieces_more;
void pieces_forget() { g_pieces_ran.clear(), g_pieces_more.clear(); }

bool moving_piece(uint8_t* rdram, uint32_t gobj, uint32_t& slot) {
    if (!halberd::online::own_games() || g.swapped || gobj == 0 || !halberd::game_ram(gobj)) return false;
    slot = word(rdram, gobj + kGObjObjId);
    if (slot == 0 || slot >= kSlots || word(rdram, kGObjOf + 4 * slot) != gobj) return false;
    const uint32_t job = word(rdram, kJobKind + 4 * slot);
    return job == kPieceJobs[0] || job == kPieceJobs[1];
}

// Those that wait for Kirby (slot 0) to be near ask where he is by themselves:
// the nearest one of another PC is there meanwhile.
struct NearPiece {
    enum How { kAlong, kHeight, kAbove, kAround };
    uint8_t* rdram;
    uint32_t saved[3] = {};
    bool on = false;
    NearPiece(uint8_t* mem, uint32_t slot) : rdram(mem) {
        static constexpr struct { uint32_t does; How how; } kWait[] = {{0x801181AC, kAlong}, {0x8011B464, kAlong}, {0x8011978C, kAlong}, {0x801184B8, kHeight}, {0x8011AA7C, kAbove}, {0x8011B6D8, kAround}};
        const auto* w = std::find_if(std::begin(kWait), std::end(kWait), [&](const auto& k) { return k.does == word(rdram, kPieceDoes + 4 * slot); });
        if (w == std::end(kWait) || g_others.empty()) return;
        const float at[3] = {word_float(rdram, kPosX + 4 * slot), word_float(rdram, kPosY + 4 * slot), word_float(rdram, kPosZ + 4 * slot)};
        const auto off = [&](const float p[3]) {
            const float d[3] = {p[0] - at[0], p[1] - at[1], p[2] - at[2]};
            return w->how == kAlong ? std::fabs(d[0]) : w->how == kHeight ? std::fabs(d[1]) : w->how == kAbove ? -d[1] : std::sqrt(d[0] * d[0] + d[2] * d[2]);
        };
        const float own[3] = {word_float(rdram, kPosX), word_float(rdram, kPosY), word_float(rdram, kPosZ)};
        float least = off(own);
        const Other* nearest = nullptr;
        for (const Other& o : g_others) {
            if (off(o.pos) < least) least = off(o.pos), nearest = &o;
        }
        if (nearest == nullptr) return;
        on = true;
        for (int k = 0; k < 3; k++) saved[k] = std::exchange(word(rdram, kPosOf[k]), float_bits(nearest->pos[k]));
    }
    ~NearPiece() {
        for (int k = 0; k < 3 && on; k++) word(rdram, kPosOf[k]) = saved[k];
    }
};

void piece_run_once(uint8_t* rdram, recomp_context* ctx, const PieceRan& r) {
    // (Its own run says how far that went only: those more go to it, for Kirby, and off again.)
    const auto more = std::find_if(g_pieces_more.begin(), g_pieces_more.end(), [&](const PieceMore& m) { return m.slot == r.slot; });
    const bool any = more != g_pieces_more.end();
    for (int k = 0; k < 3 && any && more->on; k++) word(rdram, kStepOf[k] + 4 * r.slot) = float_bits(more->step[k]);
    {
        const NearPiece near_one(rdram, r.slot);
        run_object(rdram, ctx, r.original, r.gobj, r.proc != 0 ? word(rdram, r.proc + 8) : word(rdram, r.gobj + 4));
    }
    for (int k = 0; k < 3 && any; k++) {
        more->step[k] = word_float(rdram, kStepOf[k] + 4 * r.slot);
        word(rdram, kStepOf[k] + 4 * r.slot) = float_bits(more->step[k] + more->went[k]);
    }
    if (any) more->on = true;
}
// A piece's update, or its process (`proc`), as the game runs it.
void piece_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot, uint32_t proc) {
    const PieceRan r{original, gobj, slot, proc};
    if (g_pieces_ran.size() < 256) g_pieces_ran.push_back(r);
    piece_run_once(rdram, ctx, r);
}
bool piece_lives(uint8_t* rdram, const PieceRan& r) {
    if (word(rdram, kGObjOf + 4 * r.slot) != r.gobj || word(rdram, r.gobj + kGObjObjId) != r.slot) return false;
    if (r.proc == 0) return word(rdram, r.gobj + 0x14) != 0;  // GObj.onUpdate
    int n = 0;
    for (uint32_t p = word(rdram, r.gobj + 0x18); halberd::game_ram(p) && n < 16; p = word(rdram, p), n++) {  // GObj.procListHead, GObjProcess.next
        if (p == r.proc) return byte_at(rdram, p + 0x15) == 0;  // .paused
    }
    return false;
}

// Once an update (things_frame), before the level's. `ran`, `updates`: this
// room's here so far; `most`: the most of the other PCs in it. Who comes later
// first walks in through its door: that one closes behind the comer by time too
// (ahead of its Kirby, it would push that one out of the room).
void pieces_pace(uint8_t* rdram, const recomp_context* ctx, uint32_t& ran, uint32_t updates, uint32_t most) {
    constexpr uint32_t kStands = 12, kComing = 60;  // (Kirby comes to stand; the room is only fading in: at once)
    constexpr uint32_t kCarry = 4, kRide = 900;     // (what one here stands on takes it along; not for long)
    constexpr uint32_t kFar = 120;                  // (longer than that: at once)
    const std::vector<PieceRan> pieces = std::exchange(g_pieces_ran, {});
    static bool walks_in = false;
    walks_in = updates < kStands || (walks_in && lead_in_scene(rdram));
    const bool coming = walks_in || updates < kComing;
    const uint32_t behind = most > ran + 1 && !walks_in ? most - ran : 0;
    bool carries = false;
    for (int p = 0; p < kPlayers && behind != 0; p++) {
        carries = carries || (other_plays(rdram, p) && word(rdram, kGrounded + 4 * kSlotOf[p]) == 1 && ks_get(rdram, p, kStandsOn, 1) < 0x14);
    }
    const uint32_t more = behind == 0 ? 0 : carries ? (behind > kRide ? 0 : std::min({behind, 1 + behind / 10, kCarry}))
                          : coming ? std::min(behind, 300u) : behind > kFar ? std::min(behind, kFar) : std::min({behind, 1 + behind / 10, 8u});
    for (const PieceMore& m : g_pieces_more) {
        for (int k = 0; k < 3 && m.on; k++) word(rdram, kStepOf[k] + 4 * m.slot) = float_bits(m.step[k]);
    }
    g_pieces_more.clear();
    std::vector<PieceMore> moved;
    for (const PieceRan& r : pieces) {
        if (more == 0 || std::any_of(moved.begin(), moved.end(), [&](const PieceMore& m) { return m.slot == r.slot; })) continue;
        moved.push_back({r.slot, {word_float(rdram, kNextOf[0] + 4 * r.slot), word_float(rdram, kNextOf[1] + 4 * r.slot), word_float(rdram, kNextOf[2] + 4 * r.slot)}, {}, false});
    }
    for (uint32_t n = 0; n < more; n++) {
        for (const PieceRan& r : pieces) {
            if (!piece_lives(rdram, r)) continue;
            recomp_context call = *ctx;
            call.r4 = static_cast<gpr>(static_cast<int32_t>(r.proc != 0 ? r.proc : r.gobj));
            piece_run_once(rdram, &call, r);
        }
    }
    for (PieceMore& m : moved) {
        for (int k = 0; k < 3; k++) m.went[k] = word_float(rdram, kNextOf[k] + 4 * m.slot) - m.went[k];
    }
    g_pieces_more = std::move(moved);
    ran += 1 + more;
    g_room_behind = most > ran + 1 && coming;
}
