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

void blocks_forget() { g_blocks.clear(), g_blocks_told.clear(); }

// A triangle of the group, 0 if the room has none such, and its part of the model.
uint32_t block_triangle(uint8_t* rdram, uint32_t which, uint32_t group, uint32_t& part) {
    if (which != kRoomPiece && which >= std::min(word(rdram, kMovingCount), kRoomPiece)) return 0;
    const uint32_t piece = which == kRoomPiece ? kRoomCollision : kMovingCollision + kMovingBytes * which, col = word(rdram, piece + 4);
    if (!halberd::game_ram(col)) return 0;
    const uint32_t triangles = word(rdram, col + 0x04), groups = word(rdram, col + 0x30), indices = word(rdram, col + 0x34);
    if (!halberd::game_ram(triangles) || !halberd::game_ram(groups) || !halberd::game_ram(indices)) return 0;
    const uint32_t g = groups + 6 * group;
    if (!halberd::game_ram(g + 5) || half(rdram, g) == 0) return 0;
    const uint32_t index = indices + 2 * half(rdram, g + 2);
    if (!halberd::game_ram(index + 1)) return 0;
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
