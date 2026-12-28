// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: one room for the PCs in it (Online with a game each).

// ---------------------------------------------------------------- things
//
// What a room makes (enemies, bosses, items, crystals) comes from its list
// (D_801290E0), by the number of the entry: the same on every PC. Each PC
// runs its own, and they agree on:
//   - who lives: an entry has a life (counted up as it comes back) and is
//     dead or not in it; the later news wins. One that is dead stays so while
//     any PC has the place it comes from in its picture, as in a game alone.
//   - hits: what a Kirby here does to one is told (tell), and there it is hit
//     as much, by the game's own check (around_contact), so it is hurt or
//     goes as it would.
//   - where it is: the first PC of those that have it leads, the others'
//     moves over to there (a Kirby pulling it in leads before all).
//   - items: gone for everyone. Stars and crystals count for everyone, food
//     and lives for who took them.
// What a large guarder's room sends in beside it (helper_of) counts as entries
// after the list's. What else enemies and bosses throw and call is each PC's own,
// and the same because they are in step ("steps").

constexpr uint32_t kListed = 64;                    // entries of a room the game keeps flags for
constexpr uint32_t kThings = kListed + 8;           // and a guarder's helpers, by row
constexpr uint32_t kThingList = 0x801290E0, kThingCount = 0x80129124, kThingBytes = 0x2C;
constexpr uint32_t kThingActive = 0x800D6C90;       // u8 each: bit 0 there, bit 7 its place is in the picture
constexpr uint32_t kThingTaken = 0x800D6CD0;        // u8 each: bit 0 taken for good
constexpr uint32_t kThingOf = 0x800E76C0;           // u8 per slot: its entry
constexpr uint32_t kThingBank = 0x800E7730, kThingKind = 0x800E77A0;  // u8, u16 per slot
constexpr uint32_t kThingHurtFor = 0x800E7CE0;      // per slot: frames it cannot be hurt
constexpr uint32_t kThingAngle = 0x800E17D0;        // per slot: its turn
constexpr uint32_t kJobsFirst = 0x17, kJobsLast = 0x1C, kItemJob = 0x1C, kGimmickJob = 0x21;
constexpr uint32_t kStarItem = 6, kCrystalItem = 7;  // (bank 3; a crystal there is already: ten stars)
constexpr uint32_t kSaveFile = 0x800D6B88;  // saveCurrentFileNum

recomp_func_t* g_spawn_thing = nullptr;  // spawn_entity(number, entry)
recomp_func_t* g_add_stars = nullptr;    // change_kirby_stars(n)
recomp_func_t* g_save_shard = nullptr;   // func_800B9CB4(file, which): a crystal of this level, for good
recomp_func_t* g_has_shard = nullptr;    // func_800B9DF8(which)

struct ThingHit {
    uint8_t result = 0, kind = 0;
    float damage = 0.0f;
};
struct Thing {
    uint8_t life = 0;
    bool dead = false;
    uint32_t slot = 0, gobj = 0;  // where it is here, 0: it is not
    bool off = false;             // it was out of the picture when last asked (then it goes, but is not dead)
    bool pulled = false;          // a Kirby here is taking it in
    int going = 0;                // it has to go: frames until it does (it may yet go by itself)
    bool owed = false;            // gone on another PC, whose word on how (a star taken?) is on its way
    std::deque<ThingHit> hits;
    bool beaten = false;          // the hit that beats it was given to it
    bool old = false;             // the one here is still that of the life before (beaten, but the game is paused): the next came on another PC
    // another PC's, as it said last
    int leader = -1;
    float pos[3] = {}, along = 0.0f, facing = 0.0f, angle = 0.0f;
    int32_t node = -1;
    int fresh = 0;                // updates that holds yet
    int asked = 0;                // how long it was asked to go
    bool leader_pulls = false;
};
struct ThingsOf {  // a PC's
    uint64_t seen = 0, here = 0;
    int fresh = 0;
    uint16_t number = 0;  // its last kSayThings
    uint32_t ran = 0;     // updates its room's moving pieces have run
    bool goes = false;    // it waits for nobody (any more)
};
void blocks_forget();  // ("blocks")
void pieces_forget();  // ("moving pieces")
Thing g_things[kThings];
ThingsOf g_things_of[halberd::online::kSeats];
uint16_t g_says = 0;  // kSayThings sent
uint32_t g_room_ran = 0, g_room_updates = 0;  // of this room's moving pieces; of the room
bool g_room_behind = false;                   // they are still on their way to where they are on another PC (who comes later)
void pieces_pace(uint8_t* rdram, const recomp_context* ctx, uint32_t& ran, uint32_t updates, uint32_t most);  // ("moving pieces")
std::deque<ThingHit> g_piece_hits[kSlots];  // for what is in no list (a boss's pieces), by slot
void piece_hit(uint32_t slot, uint8_t result, float damage) {
    ThingHit h;
    h.result = result, h.damage = damage;
    if (slot >= kSlots) return;
    if (g_piece_hits[slot].empty()) return g_piece_hits[slot].push_back(h);
    g_piece_hits[slot].back().damage += damage;  // (both at once)
    if (result == 1) g_piece_hits[slot].back().result = 1;
}
size_t pieces_waiting(uint32_t slot) { return slot < kSlots ? g_piece_hits[slot].size() : 0; }
uint32_t g_things_room = ~0u;
int g_things_wait = 0;  // a room others are in: nothing comes until they said what is there
bool g_things_come = false;  // the wait is over: next time the game looks (not while it is paused), all of it is new in the picture
bool g_fight_waits = false;  // and nobody to fight until those on their way are here: else he is ahead for as long as he lives

enum ThingsMessage : uint8_t { kSayThings = 1, kSayHit, kSayHurt, kSayCatch, kSayCaught, kSayHold, kSayOut, kSayKiss, kSayBack, kSayPower, kSayMouthful, kSayTakeStar, kSayOpens, kSayShow, kSayPuffs, kSayBreak, kSayBroken, kSaySteps, kSayKept };

struct Bytes {  // a message
    std::vector<uint8_t> data;
    Bytes& u8(uint32_t v) { return data.push_back(static_cast<uint8_t>(v)), *this; }
    Bytes& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    Bytes& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    Bytes& real(float v) { return u32(float_bits(v)); }
};
struct Reads {
    const std::vector<uint8_t>& data;
    size_t at = 0;
    bool ok = true;
    uint32_t u8() { return at < data.size() ? data[at++] : (ok = false, 0u); }
    uint32_t u16() { const uint32_t a = u8(); return a << 8 | u8(); }
    uint32_t u32() { const uint32_t a = u16(); return a << 16 | u16(); }
    float real() {
        const uint32_t b = u32();
        float v;
        std::memcpy(&v, &b, 4);
        if (!std::isfinite(v) || std::fabs(v) > 1e6f) return ok = false, 0.0f;
        return v;
    }
};

bool things_on(uint8_t* rdram) {
    return halberd::online::own_games() && level_played(rdram);
}
uint32_t thing_entry(uint8_t* rdram, uint32_t i) { return word(rdram, kThingList) + kThingBytes * i; }
uint32_t thing_count(uint8_t* rdram) {
    const uint32_t list = word(rdram, kThingList), n = std::min(word(rdram, kThingCount), kListed);
    return halberd::game_ram(list) && halberd::game_ram(list + kThingBytes * n) ? n : 0;
}
// A guarder's room (ovl18) has rows that send in enemies by a script, the next
// when the last one is gone (func_8021E978_ovl18): the row of one of them.
// Not the large one itself (its bar is shared), nor those the bar counts.
uint32_t helper_of(uint8_t* rdram, uint32_t slot) {
    constexpr uint32_t kRowJob = 0x21, kRowSort = 0x800E7880, kRowOf = 0x800E98E0;  // (kRowSort: 1, a row)
    constexpr uint32_t kSentIn = 0x8022BCD8, kSentHow = 0x8022BD18;                 // u8 [8][4]: slots; 0x80: the bar counts it
    const uint32_t area = word(rdram, 0x801290D8), row = word(rdram, kParentOf + 4 * slot);
    if (!in_kseg0(area) || half(rdram, area + 0x16) != 10 || byte_at(rdram, kThingOf + slot) != 0xFF || byte_at(rdram, kThingBank + slot) != 0) return kThings;
    if (row == 0 || row >= kSlots || word(rdram, kGObjOf + 4 * row) == 0 || word(rdram, kJobKind + 4 * row) != kRowJob || byte_at(rdram, kRowSort + row) != 1) return kThings;
    const uint32_t kind = half(rdram, kThingKind + 2 * slot), r = word(rdram, kRowOf + 4 * row);
    if ((kind >= 0x4E && kind <= 0x5E) || r >= 8) return kThings;
    for (uint32_t k = 0; k < 4; k++) {
        if (byte_at(rdram, kSentIn + 4 * r + k) == slot && (byte_at(rdram, kSentHow + 4 * r + k) & 0x80) == 0) return kListed + r;
    }
    return kThings;
}
// The entry of what is in a slot, kThings: none of the list.
uint32_t thing_of(uint8_t* rdram, uint32_t slot) {
    if (slot == 0 || slot >= kSlots) return kThings;
    const uint32_t job = word(rdram, kJobKind + 4 * slot);
    if (!((job >= kJobsFirst && job <= kJobsLast) || job == kGimmickJob) || word(rdram, kGObjOf + 4 * slot) == 0) return kThings;
    const uint32_t i = byte_at(rdram, kThingOf + slot);
    return i < thing_count(rdram) ? i : job == kJobsFirst ? helper_of(rdram, slot) : kThings;
}
// What a thing does by chance (which move a boss makes next, which way an enemy
// goes) is the same on every PC: it has random numbers of its own, that begin
// with what it is, and what it makes goes on from there. (Two are apart once
// they were hit at different moments: no more than that.)
constexpr uint32_t kRandomSeed = 0x8003E324;  // mathRNGSeed
constexpr uint32_t kSoftSeed = 0x8003E320;    // mathDetRNGSeed, u16: where in its list of numbers
struct Seed {
    uint32_t gobj = 0, now = 0, made = 0;
    uint16_t soft = 0;
    operator Luck::Numbers() const { return {now, soft}; }
    void take(const Luck::Numbers& n) {
        if (now != 0 && n.hard != 0) now = n.hard, soft = n.soft & 0x3FF;
    }
};
std::array<Seed, kSlots> g_seeds;
Seed& luck_of(uint32_t slot) { return g_seeds[slot < kSlots ? slot : 0]; }
int step_leader(uint32_t i);  // ("in step")

uint32_t mix(uint32_t a, uint32_t b) {
    uint32_t h = (a ^ b * 0x9E3779B1u) * 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    return (h ^ h >> 16) | 1u;
}
Luck::Luck(uint8_t* mem, uint32_t gobj) : rdram(mem) {
    if (!things_on(rdram) || g_things_room == ~0u || gobj == 0) return;
    const uint32_t at = word(rdram, gobj + kGObjObjId);
    if (at == 0 || at >= kSlots) return;
    Seed& s = g_seeds[at];
    if (s.gobj != gobj) s = {gobj};
    if (s.now == 0) {
        const uint32_t parent = word(rdram, kParentOf + 4 * at);
        if (const uint32_t i = thing_of(rdram, at); i < kThings) s.now = mix(mix(g_things_room, i), g_things[i].life);
        else if (parent < kSlots && parent != 0 && g_seeds[parent].now != 0 && g_seeds[parent].gobj == word(rdram, kGObjOf + 4 * parent)) s.now = mix(g_seeds[parent].now, ++g_seeds[parent].made);
        if (s.now == 0) return;
        s.soft = s.now >> 7 & 0x3FF;
    }
    slot = at;
    saved = std::exchange(word(rdram, kRandomSeed), s.now);
    saved_soft = std::exchange(half(rdram, kSoftSeed), s.soft);
}
Luck::~Luck() {
    if (slot == kSlots) return;
    g_seeds[slot].now = word(rdram, kRandomSeed) == 0 ? 1 : word(rdram, kRandomSeed);
    word(rdram, kRandomSeed) = saved;
    g_seeds[slot].soft = half(rdram, kSoftSeed);
    half(rdram, kSoftSeed) = saved_soft;
}
uint32_t current_slot(uint8_t* rdram) {
    const uint32_t cur = word(rdram, kOmCurrentObj);
    return cur != 0 ? word(rdram, cur + kGObjObjId) : 0;
}
bool later(uint8_t life, bool dead, const Thing& t) {
    const int8_t by = static_cast<int8_t>(life - t.life);
    return by > 0 || (by == 0 && dead && !t.dead);
}
bool shared_item(uint32_t bank, uint32_t kind) {
    return bank == 3 && (kind == kStarItem || kind == kCrystalItem);
}

void things_say(const char* what, uint32_t i, const char* more = "") {
    if (!g_trace) return;
    fprintf(stdout, "[halberd] co-op trace: thing %u %s%s (life %u)\n", i, what, more, g_things[i].life);
    fflush(stdout);
}

// ---- the game asks whether what runs now is out of the picture (func_800B3234)

void around_off_screen(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!things_on(rdram)) return;
    if (g_step_round) return void(ctx->r2 = 0);
    const uint32_t slot = current_slot(rdram), i = thing_of(rdram, slot);
    if (i >= kThings || g_things[i].slot != slot) return;
    Thing& t = g_things[i];
    if (t.going == 1) ctx->r2 = 1;  // (it goes with all that belongs to it)
    else t.off = static_cast<uint32_t>(ctx->r2) != 0;
}

// ---- what comes from the list now (func_800F7578)

void around_things_come(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (things_on(rdram) && g_things_room != ~0u) {
        uint64_t seen = 0;
        for (const ThingsOf& o : g_things_of) seen |= o.fresh > 0 ? o.seen : 0;
        for (uint32_t i = 0, n = thing_count(rdram); i < n; i++) {
            uint8_t& active = byte_at(rdram, kThingActive + i);
            if ((active & 1) == 0 && (g_things_wait > 0 || g_things_come || (g_things[i].dead && (seen >> i & 1) != 0))) active |= 0x80;
        }
    }
    original(rdram, ctx);
    if (things_on(rdram) && g_things_room != ~0u && std::exchange(g_things_come, false)) {  // (from now on: as if just come into the picture)
        for (uint32_t i = 0, n = thing_count(rdram); i < n; i++) {
            uint8_t& active = byte_at(rdram, kThingActive + i);
            if ((active & 1) == 0 && !g_things[i].dead) active &= 0x7F;
        }
    }
}

// ---- hits

// A boss whose bar the PCs share ("one boss for the PCs in its room") may be
// in the room's list as well (Whispy Woods, Magman): his hits go with the bar.
bool bar_has(uint32_t slot) { return g_boss_shared.gobj != 0 && g_boss_join.gobj == g_boss_shared.gobj && slot == g_boss_join.slot; }

// A hit's outcome as the game's checks give it (UnkStruct80110438_C): what came
// of it, its kind, by player 1's slot.
void hit_outcome(uint8_t* rdram, recomp_context* ctx, uint32_t slot, const ThingHit& h) {
    const uint32_t out = static_cast<uint32_t>(ctx->r4);
    for (uint32_t k = 0; k < 0x1C; k += 4) word(rdram, out + k) = 0;
    byte_at(rdram, out + 2) = h.result;
    byte_at(rdram, out + 3) = h.kind;
    for (uint32_t k = 0; k < 3; k++) word(rdram, out + 0x10 + 4 * k) = word(rdram, kPosOf[k] + 4 * slot);
    if (h.result == 2) word(rdram, kThingHurtFor + 4 * slot) = word(rdram, kJobKind + 4 * slot) == 0x17 ? 0xF : 0x2D;
    ctx->r2 = 1;
}

bool g_touching = false;  // a check against Kirbys' bodies (func_80110150)

// Zero-Two. func_801E073C_ovl17, once an update, asks for hits twice: first
// against his body, which means something only once he is beaten, and then,
// while he is open (D_800EA1A0, 5 and more), against where he can be hurt. He
// opens when a piece of him is broken, by shots of this PC's Kirbys only: so
// one that opens says so, and all open (D_800E9FE0, what the piece sets).
bool g_zero_body = false;
int g_zero_asked = 0;  // to open here, updates it still counts
void around_zero_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kOpenFor = 0x800EA1A0, kBroken = 0x800E9FE0, kDoes = 0x800DDC50;  // gEntityFuncListIDArray: 1 and 2 he moves and attacks, 3 open
    static uint32_t gobj = 0;
    static bool was = false, asked = false;
    const uint32_t slot = current_slot(rdram), now = word(rdram, kOmCurrentObj);
    if (slot < kSlots && things_on(rdram)) {
        if (std::exchange(gobj, now) != now) was = asked = false, g_zero_asked = 0;
        const bool open = static_cast<int32_t>(word(rdram, kOpenFor + 4 * slot)) >= 5;
        if (open && !was && !asked) halberd::visitors::tell(Bytes{}.u8(kSayOpens).data);
        if (!open && was) asked = false;
        was = open;
        const uint32_t does = word(rdram, kDoes + 4 * slot);
        if (g_zero_asked > 0 && --g_zero_asked >= 0 && (does == 1 || does == 2) && word_float(rdram, kHpOfSlot + 4 * slot) > 0.0f) {
            word(rdram, kBroken + 4 * slot) = 1;
            asked = true;
            g_zero_asked = 0;
        }
    }
    g_zero_body = true;
    original(rdram, ctx);
    g_zero_body = false;
}

// Before the game's own check: one another PC's Kirby did.
bool thing_hit(uint8_t* rdram, recomp_context* ctx) {
    if (!things_on(rdram)) return false;
    const uint32_t slot = current_slot(rdram);
    if (std::exchange(g_zero_body, false)) return false;
    const bool boss = slot > 0 && slot < kSlots && g_boss_join.gobj != 0 && slot == g_boss_join.slot;
    // (Whom he touches: a boss grabs him then, whoever a hit is said to be of.)
    if (boss && g_touching) return false;
    if (boss && !boss_check_now(slot)) return false;
    if (slot > 0 && slot < kSlots && !g_piece_hits[slot].empty()) {
        ThingHit h = g_piece_hits[slot].front();
        g_piece_hits[slot].pop_front();
        const float before = word_float(rdram, kHpOfSlot + 4 * slot), hp = std::max(0.0f, before - h.damage);
        if (!(hp > 0.0f) || h.result == 1) h.result = 1;
        word(rdram, kHpOfSlot + 4 * slot) = float_bits(h.result == 1 ? 0.0f : hp);
        if (boss) boss_check_given(rdram, before, h.result == 1 ? 0.0f : hp);
        hit_outcome(rdram, ctx, slot, h);
        return true;
    }
    const uint32_t i = thing_of(rdram, slot);
    if (i >= kThings || g_things[i].slot != slot || g_things[i].hits.empty()) return false;
    Thing& t = g_things[i];
    ThingHit h = t.hits.front();
    t.hits.pop_front();
    float hp = word_float(rdram, kHpOfSlot + 4 * slot) - h.damage;
    if (h.result == 1 || !(hp > 0.0f)) h.result = 1, hp = 0.0f;
    const bool item = word(rdram, kJobKind + 4 * slot) == kItemJob;
    if (!item) word(rdram, kHpOfSlot + 4 * slot) = float_bits(hp);
    hit_outcome(rdram, ctx, slot, h);
    if (h.result == 1) t.beaten = true;
    if (h.result == 1 && !t.dead && !t.old) {  // (its last health went here)
        t.dead = true;
        halberd::visitors::tell(Bytes{}.u8(kSayHit).u8(i).u8(t.life).u8(1).u8(h.kind).real(0.0f).data);
    }
    things_say(h.result == 1 ? "goes, hit on another PC" : "hit on another PC", i);
    return true;
}
// After it: one by a Kirby here.
void thing_was_hit(uint8_t* rdram, uint32_t out, float hp_before) {
    const uint32_t slot = current_slot(rdram), i = thing_of(rdram, slot);
    if (i >= kThings || g_things[i].slot != slot || !halberd::game_ram(out)) return;
    Thing& t = g_things[i];
    uint8_t result = byte_at(rdram, out + 2);
    const uint8_t kind = byte_at(rdram, out + 3);
    // (Food, stars and the like are taken by any touch: func_801A0880_ovl7.)
    if (g_touching && result != 3 && result != 4 && byte_at(rdram, kThingBank + slot) == 3 && half(rdram, kThingKind + 2 * slot) < 10) result = 1;
    if (result == 3 || result == 4) {  // taken in, or up
        t.pulled = true;
        things_say("pulled in", i);
        return;
    }
    if (t.dead || t.old || (result != 1 && result != 2)) return;
    const float damage = std::max(0.0f, hp_before - word_float(rdram, kHpOfSlot + 4 * slot));
    if (result == 2 && !(damage > 0.0f)) return;
    if (result == 1) t.dead = true;
    if (bar_has(slot)) return;
    halberd::visitors::tell(Bytes{}.u8(kSayHit).u8(i).u8(t.life).u8(result).u8(kind).real(damage).data);
    things_say(result == 1 ? "goes" : "hit", i);
}

// A star or a crystal taken where this PC's picture is not: it counts here too.
void thing_counts(uint8_t* rdram, const recomp_context* ctx, uint32_t i) {
    if (i >= thing_count(rdram)) return;
    const uint32_t e = thing_entry(rdram, i), bank = byte_at(rdram, e + 1), kind = byte_at(rdram, e + 2);
    if (!shared_item(bank, kind) || g_add_stars == nullptr || g_save_shard == nullptr || g_has_shard == nullptr) return;
    if (kind == kStarItem) {
        call(rdram, ctx, g_add_stars, 1);
    } else {
        const uint32_t which = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(half(rdram, e + 6))));
        byte_at(rdram, kThingTaken + i) |= 1;
        if (call(rdram, ctx, g_has_shard, which) != 0) call(rdram, ctx, g_add_stars, 10);
        else call(rdram, ctx, g_save_shard, word(rdram, kSaveFile), which);
    }
    things_say("taken on another PC, counts here", i);
}

void things_hear(uint8_t* rdram, const recomp_context* ctx, uint8_t what, Reads& in, int pc) {
    if (what == kSayHit) {
        const uint32_t i = in.u8();
        const uint8_t life = static_cast<uint8_t>(in.u8());
        ThingHit h;
        h.result = static_cast<uint8_t>(in.u8()), h.kind = static_cast<uint8_t>(in.u8()), h.damage = in.real();
        if (!in.ok || i >= kThings || (h.result != 1 && h.result != 2) || h.damage < 0.0f) return;
        Thing& t = g_things[i];
        const bool here = t.slot != 0;
        if (here && bar_has(t.slot)) return;
        if (static_cast<int8_t>(life - t.life) < 0 || (life == t.life && t.dead && !((t.going > 0 || t.owed) && h.result == 1))) return;
        if (life != t.life) t.old = here && (t.dead || t.old), t.dead = false;  // (the next one came there)
        t.life = life;
        t.owed = false;
        if (h.result == 1) t.dead = true;
        if (!here) {
            if (h.result == 1) thing_counts(rdram, ctx, i);
            return;
        }
        const uint32_t bank = byte_at(rdram, kThingBank + t.slot), kind = half(rdram, kThingKind + 2 * t.slot);
        const bool item = word(rdram, kJobKind + 4 * t.slot) == kItemJob;
        if (item && !shared_item(bank, kind)) {
            t.going = 1;
            things_say("taken on another PC", i);
            return;
        }
        t.hits.push_back(h);
        things_say("to be hit as on another PC", i);
        if (h.result == 1) t.going = 40;  // (it may be where it asks for no hits)
        return;
    }
    ThingsOf& of = g_things_of[pc];
    if (Reads ahead = in; true) {  // (an older one that comes late says nothing new)
        ahead.real(), ahead.u8(), ahead.u8(), ahead.u16();
        const uint16_t number = static_cast<uint16_t>(ahead.u16());
        if (!ahead.ok || (of.fresh > 0 && static_cast<int16_t>(number - of.number) <= 0)) return;
        of.number = number;
    }
    const float off = std::max(0.0f, in.real());
    const uint8_t bits = static_cast<uint8_t>(in.u8());
    const bool down = (bits & 1) != 0;
    // (A fight may have several bars. One that is further on there is beaten there.)
    const uint8_t bars = static_cast<uint8_t>(in.u8());
    const int8_t ahead = static_cast<int8_t>(bars - g_boss_bars);
    if (in.ok) g_bars_of[pc] = bars;
    if (const uint16_t fight = static_cast<uint16_t>(in.u16()); in.ok && fight != g_fight_of[pc]) {
        g_fight_of[pc] = fight;
        g_boss_applied[pc] = 0.0f, g_elements_applied[pc] = {};
    }
    in.u16();  // (its number)
    g_boss_theirs[pc] = ahead == 0 ? off : 0.0f;
    const bool was = std::exchange(g_boss_down[pc], ahead == 0 ? down : ahead > 0);
    if (g_trace && was != g_boss_down[pc]) fprintf(stdout, "[halberd] co-op trace: boss: PC %d says down %d, bars %d ahead of %u\n", pc + 1, down, ahead, g_boss_bars);
    g_elements_theirs[pc] = {};
    for (uint32_t e = 0, n = in.u8(); e < n; e++) {
        const int hits = static_cast<int>(in.u8());
        if (e < kElements && ahead == 0) g_elements_theirs[pc][e] = hits;
    }
    const uint32_t seen_high = in.u32(), seen_low = in.u32();
    of.seen = uint64_t(seen_high) << 32 | seen_low;
    of.fresh = 40;
    of.goes = (bits & 2) != 0;
    of.here = 0;
    for (uint32_t n = in.u8(); n > 0 && in.ok; n--) {
        const uint32_t i = in.u8();
        const uint8_t life = static_cast<uint8_t>(in.u8()), how = static_cast<uint8_t>(in.u8());
        if (!in.ok || i >= kThings) return;
        Thing& t = g_things[i];
        if ((how & 2) != 0 && i < kListed) byte_at(rdram, kThingTaken + i) |= 1;
        if (!later(life, (how & 1) != 0, t)) continue;
        t.old = t.slot != 0 && (t.dead || t.old) && (how & 1) == 0;
        t.life = life;
        t.dead = (how & 1) != 0;
        t.owed = t.dead;
        if (t.dead) things_say("gone on another PC", i);
        if (t.dead && t.slot != 0 && t.going == 0) t.going = t.leader_pulls ? 1 : 20;  // (the hit that did it may be on its way)
    }
    for (uint32_t n = in.u8(); n > 0 && in.ok; n--) {
        const uint32_t i = in.u8(), how = in.u8();
        float pos[3];
        for (float& v : pos) v = in.real();
        const int32_t node = static_cast<int16_t>(in.u16());
        const float along = in.real(), facing = (how & 2) != 0 ? -1.0f : 1.0f, angle = in.real();
        if (!in.ok || i >= kThings) return;
        if (i < kListed) of.here |= uint64_t(1) << i;
        Thing& t = g_things[i];
        const bool pulls = (how & 1) != 0;
        // (Who pulls it in leads, else the PC that has it longest ("in step"), of what is no enemy the first.)
        const int first = step_leader(i);
        if (t.fresh > 0 && t.leader != pc && t.leader >= 0 && (t.leader_pulls || (!pulls && (first >= 0 ? first != pc : t.leader < pc)))) continue;
        t.leader = pc, t.leader_pulls = pulls, t.fresh = 20;
        for (int k = 0; k < 3; k++) t.pos[k] = pos[k];
        t.node = node, t.along = along, t.facing = facing, t.angle = angle;
    }
    if (const uint32_t ran = in.u32(); in.ok && ran < 1u << 20) of.ran = ran;
}

// Whether a place is in the picture, as the list's are asked (func_800F7578).
bool thing_in_picture(uint8_t* rdram, const float p[3]) {
    auto m = [&](int i, int j) { return word_float(rdram, kViewProjection + 4 * (4 * i + j)); };
    const float w = m(0, 3) * p[0] + m(1, 3) * p[1] + m(2, 3) * p[2] + m(3, 3);
    if (!(w > 0.0f)) return false;
    const float x = (m(0, 0) * p[0] + m(1, 0) * p[1] + m(2, 0) * p[2] + m(3, 0)) / w;
    const float y = (m(0, 1) * p[0] + m(1, 1) * p[1] + m(2, 1) * p[2] + m(3, 1)) / w;
    return std::fabs(x) < 1.4f && std::fabs(y) < 2.0f;
}

void thing_moves_over(uint8_t* rdram, Thing& t) {
    const uint32_t s = t.slot;
    float d2 = 0.0f;
    for (int k = 0; k < 3; k++) {
        const float d = t.pos[k] - word_float(rdram, kPosOf[k] + 4 * s);
        d2 += d * d;
    }
    if (!std::isfinite(d2)) return;
    const float by = d2 > 150.0f * 150.0f ? 1.0f : t.leader_pulls ? 0.6f : 0.25f;
    constexpr uint32_t kNow[3] = {kCurPosX, kCurPosY, kCurPosZ};
    for (int k = 0; k < 3; k++) {
        const float d = (t.pos[k] - word_float(rdram, kPosOf[k] + 4 * s)) * by;
        word(rdram, kPosOf[k] + 4 * s) = float_bits(word_float(rdram, kPosOf[k] + 4 * s) + d);
        word(rdram, kNow[k] + 4 * s) = float_bits(word_float(rdram, kNow[k] + 4 * s) + d);
    }
    if (static_cast<int32_t>(word(rdram, kRailNode + 4 * s)) >= 0 && t.node >= 0 && node_ok(rdram, static_cast<uint32_t>(t.node)) && t.along >= -0.01f && t.along <= 1.01f) {  // (one that walks the path)
        const float along = word_float(rdram, kRailProgress + 4 * s);
        const bool same = static_cast<int32_t>(word(rdram, kRailNode + 4 * s)) == t.node;
        word(rdram, kRailNode + 4 * s) = static_cast<uint32_t>(t.node);
        word(rdram, kRailProgress + 4 * s) = float_bits(same ? along + (t.along - along) * by : t.along);
        word(rdram, kFacing + 4 * s) = float_bits(t.facing);
    }
}

// A boss's room, or one of guarders (its own object is in the list: kind 8).
// Not Pix's (2-5): he goes up with the room's lift, which is on its way at once.
bool fight_room(uint8_t* rdram) {
    if (word(rdram, 0x800BE500) == 1 && word(rdram, 0x800BE504) == 4) return false;
    if (boss_room(rdram)) return true;
    for (uint32_t i = 0, n = thing_count(rdram); i < n; i++) {
        if (byte_at(rdram, thing_entry(rdram, i) + 1) == 8) return true;
    }
    return false;
}
constexpr int kFightWaits = 240;  // updates at most (one may be paused)
bool others_come() {
    for (int pc = 0; pc < halberd::online::kSeats; pc++) {
        if (halberd::visitors::comes_along(pc)) return true;
    }
    return false;
}

// Once an update, before the level's.
void things_frame(uint8_t* rdram, recomp_context* ctx) {
    const bool on = things_on(rdram) && word(rdram, kLevelEndKindAt) == 1 && word(rdram, kJobKind) == kKirbyJob;
    const uint32_t room = on ? word(rdram, 0x800BE500) << 16 | word(rdram, 0x800BE504) << 8 | word(rdram, kAreaNow) : ~0u;
    if (word(rdram, kLevelEndKindAt) != 1) g_boss_bars = 0;
    if (room != g_things_room) {
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: things: room %06X -> %06X (end %u, job %X, bars %u)\n", g_things_room, room, word(rdram, kLevelEndKindAt), word(rdram, kJobKind), g_boss_bars);
            fflush(stdout);
        }
        g_things_room = room;
        for (Thing& t : g_things) t = {};
        for (ThingsOf& o : g_things_of) o = {};
        for (auto& hits : g_piece_hits) hits.clear();
        blocks_forget();
        g_room_ran = g_room_updates = 0;
        pieces_forget();
        g_boss_theirs = {}, g_boss_down = {};
        g_elements = {}, g_elements_theirs = {}, g_elements_applied = {};
        bool others = false;
        for (int pc = 0; pc < halberd::online::kSeats && on; pc++) others = others || halberd::visitors::goes_there(pc);
        g_things_wait = others ? 60 : 0;
        g_things_come = false;
        g_fight_waits = on && fight_room(rdram) && (others || others_come());  // (one there may still watch the scene before it)
        if (g_fight_waits) g_things_wait = kFightWaits;
    }
    if (!on) return;
    const uint32_t n = thing_count(rdram);
    if (static uint32_t listed = ~0u; g_trace && std::exchange(listed, room) != room) {
        fprintf(stdout, "[halberd] co-op trace: the room's list (%06X):", room);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t e = thing_entry(rdram, i);
            fprintf(stdout, " %u=%u:%u.%u(%.0f %.0f)", i, byte_at(rdram, e + 1), byte_at(rdram, e + 2), byte_at(rdram, e + 3), word_float(rdram, e + 8), word_float(rdram, e + 12));
        }
        fprintf(stdout, "\n");
        fflush(stdout);
    }
    bool all = true, any = false;
    for (int pc = 0; pc < halberd::online::kSeats; pc++) {
        ThingsOf& o = g_things_of[pc];
        if (!halberd::visitors::in_my_room(pc)) o = {}, g_boss_down[pc] = false;  // (what it did counts, and is not forgotten: it may only not be heard)
        else any = true, all = all && o.fresh > 0;
        if (o.fresh > 0) o.fresh--;
    }
    if (static_cast<int32_t>(word(rdram, kPauseObj)) <= 0) {
        uint32_t most = 0;
        for (const ThingsOf& o : g_things_of) most = o.fresh > 0 ? std::max(most, o.ran) : most;
        pieces_pace(rdram, ctx, g_room_ran, g_room_updates++, most);
    }
    const bool goes = std::any_of(std::begin(g_things_of), std::end(g_things_of), [](const ThingsOf& o) { return o.fresh > 0 && o.goes; });
    const bool ready = g_fight_waits ? goes || (!others_come() && all) : any && all;
    if (g_things_wait > 0) {
        g_things_wait = ready ? std::min(g_things_wait - 1, 1) : g_things_wait - 1;
        if (g_things_wait <= 1) g_things_come = true;
    }
    if (g_trace && g_fight_waits && g_things_wait <= 1) fprintf(stdout, "[halberd] co-op trace: the fight begins (%s)\n", ready ? "all are here" : "not all came");
    if (g_things_wait <= 1) g_fight_waits = false;
    uint32_t slots[kThings] = {};
    for (uint32_t s = 1; s < kSlots; s++) {
        if (const uint32_t i = thing_of(rdram, s); i < kThings && (slots[i] == 0 || s == g_things[i].slot)) slots[i] = s;
    }
    const int me = halberd::online::session_me();
    for (uint32_t i = 0; i < kThings; i++) {
        if (i >= n && i < kListed) continue;
        Thing& t = g_things[i];
        const uint32_t gobj = slots[i] != 0 ? word(rdram, kGObjOf + 4 * slots[i]) : 0;
        if (t.slot != 0 && (slots[i] != t.slot || gobj != t.gobj)) {  // it is no more
            if (!t.off && t.going == 0 && !t.dead && !t.old) {
                t.dead = true;
                things_say("is no more", i, t.pulled ? ", taken in" : "");
            }
            t.slot = t.gobj = 0;
            t.off = t.pulled = t.beaten = t.old = false;
            t.going = t.asked = 0;
            t.hits.clear();
        }
        if (slots[i] != 0 && t.slot == 0) {
            t.slot = slots[i], t.gobj = gobj;
            if (t.dead) t.life++, t.dead = t.owed = false, things_say("comes back", i);
        }
        if (t.fresh > 0) t.fresh--;
        else t.leader = -1, t.leader_pulls = false;
        if (t.slot != 0 && t.going > 0) {
            if (t.going > 1 && boss_room(rdram) && word(rdram, kJobKind + 4 * t.slot) != kItemJob) {
                // (A boss's helper or part, such as Pix's crystals: the boss may
                // still need it. It is beaten by a hit, and goes as he wants.)
                if (--t.going > 1) continue;
                t.going = 0;
                if (!t.beaten && t.hits.empty() && !bar_has(t.slot)) {
                    ThingHit h;
                    h.result = 1;
                    t.hits.push_back(h);
                }
            } else if (t.going > 1) {
                if (--t.going == 1 && !t.hits.empty()) t.hits.clear(), thing_counts(rdram, ctx, i);  // (it asked for no hits: out of the picture)
            } else if (++t.asked > 60 && g_despawn != nullptr) {  // (it never asked: around_off_screen)
                things_say("put away", i);
                call(rdram, ctx, g_despawn, t.slot);
                if (i < kListed) byte_at(rdram, kThingActive + i) &= 0x80;
            }
            continue;
        }
        const bool enemy = t.slot != 0 && enemy_job(word(rdram, kJobKind + 4 * t.slot));
        const bool led = any && t.leader >= 0 && t.fresh > 0 && !t.dead && (t.leader_pulls || (enemy ? step_leader(i) == t.leader : t.leader < me));
        if (!led || t.pulled || t.old) continue;
        if (t.slot != 0) {
            const uint32_t job = word(rdram, kJobKind + 4 * t.slot);
            // (Not a boss: its moves are this PC's own.)
            if (job == kJobsFirst || t.leader_pulls) thing_moves_over(rdram, t);
        } else if (i < kListed && g_spawn_thing != nullptr && g_things_wait == 0 && (byte_at(rdram, thing_entry(rdram, i) + 5) & 8) == 0 &&
                   (byte_at(rdram, kThingTaken + i) & 1) == 0 && !t.leader_pulls && thing_in_picture(rdram, t.pos)) {
            // It walked into this picture from a place that is not in it.
            const int32_t slot = call(rdram, ctx, g_spawn_thing, i, thing_entry(rdram, i));
            if (slot > 0 && static_cast<uint32_t>(slot) < kSlots) {
                byte_at(rdram, kThingActive + i) = 0x81;
                t.slot = static_cast<uint32_t>(slot), t.gobj = word(rdram, kGObjOf + 4 * t.slot);
                thing_moves_over(rdram, t);
                things_say("came from another PC", i);
            }
        }
    }
    if (static const bool moves = std::getenv("HALBERD_BOSS_TRACE") != nullptr; moves) {
        static uint32_t was[kThings], since_came = 0;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t slot = g_things[i].slot;
            if (slot == 0 || word(rdram, kJobKind + 4 * slot) != kBossJob) continue;
            const uint32_t now = mix(mix(word(rdram, 0x800DDC50 + 4 * slot), word(rdram, kModelSpecOf + 4 * slot)), word(rdram, 0x800DDE10 + 4 * slot));
            if (std::exchange(was[i], now) != now || since_came % 50 == 0) {
                fprintf(stdout, "[halberd] boss: %lld %u: %u %X %X %X at %.0f %.0f\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()), since_came, i, word(rdram, 0x800DDC50 + 4 * slot), word(rdram, 0x800DDE10 + 4 * slot), word(rdram, kModelSpecOf + 4 * slot),
                        word_float(rdram, kPosX + 4 * slot), word_float(rdram, kPosY + 4 * slot));
            }
        }
        since_came += n != 0;
    }
    static uint32_t updates = 0;
    if (g_trace && updates % 60 == 0) {
        fprintf(stdout, "[halberd] co-op trace: things at %.1f:", word_float(rdram, kPosX));
        for (uint32_t i = 0; i < kThings; i++) {
            const Thing& t = g_things[i];
            if (t.slot != 0) fprintf(stdout, " %u(%.0f %.0f %.0f hp %.0f%s)", i, word_float(rdram, kPosX + 4 * t.slot), word_float(rdram, kPosY + 4 * t.slot), word_float(rdram, kPosZ + 4 * t.slot),
                                     word_float(rdram, kHpOfSlot + 4 * t.slot), t.leader >= 0 && t.leader < me ? ", led" : "");
            else if (t.dead) fprintf(stdout, " %u(gone)", i);
        }
        fprintf(stdout, "\n");
        fflush(stdout);
    }
    if (++updates % 4 != 0 || !any) return;
    Bytes b;
    uint64_t seen = 0;
    uint32_t told = 0, there = 0;
    const auto taken = [&](uint32_t i) { return i < n && (byte_at(rdram, kThingTaken + i) & 1) != 0; };
    for (uint32_t i = 0; i < kThings; i++) {
        if (i < n) seen |= uint64_t((byte_at(rdram, kThingActive + i) & 0x80) != 0 && g_things_wait == 0) << i;
        told += g_things[i].life != 0 || g_things[i].dead || taken(i);
        there += g_things[i].slot != 0 && !g_things[i].dead && !g_things[i].old;
    }
    bool down = false;
    const float taken_off = boss_own(rdram, down);
    b.u8(kSayThings).real(taken_off).u8((down ? 1 : 0) | (g_things_wait == 0 ? 2 : 0)).u8(g_boss_bars).u16(g_fight).u16(++g_says);
    b.u8(g_elements.gobj != 0 ? kElements : 0);
    for (uint32_t e = 0; e < kElements && g_elements.gobj != 0; e++) b.u8(std::min(g_elements.own[e], 255));
    b.u32(static_cast<uint32_t>(seen >> 32)).u32(static_cast<uint32_t>(seen)).u8(told);
    for (uint32_t i = 0; i < kThings; i++) {
        if (g_things[i].life != 0 || g_things[i].dead || taken(i)) b.u8(i).u8(g_things[i].life).u8((g_things[i].dead ? 1 : 0) | (taken(i) ? 2 : 0));
    }
    there = std::min(there, 36u);
    if (static_cast<int32_t>(word(rdram, kPauseObj)) > 0) there = 0;  // (paused: they stand still only here)
    b.u8(there);
    for (uint32_t i = 0; i < kThings && there > 0; i++) {
        const Thing& t = g_things[i];
        if (t.slot == 0 || t.dead || t.old) continue;
        there--;
        b.u8(i).u8((t.pulled ? 1 : 0) | (word_float(rdram, kFacing + 4 * t.slot) < 0.0f ? 2 : 0));
        for (const uint32_t p : kPosOf) b.real(word_float(rdram, p + 4 * t.slot));
        b.u16(word(rdram, kRailNode + 4 * t.slot)).real(word_float(rdram, kRailProgress + 4 * t.slot)).real(word_float(rdram, kThingAngle + 4 * t.slot));
    }
    b.u32(g_room_ran);
    halberd::visitors::post(b.data);
}
