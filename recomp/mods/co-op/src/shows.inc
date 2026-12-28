// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: what other PCs' Kirbys make (Online with a game each).

// ---------------------------------------------------------------- shows
//
// Kirby's shots, his powers' flames and blades, the star he spits and the
// forms with a model of their own (the stone, a rider's seat) are objects with
// a model and animations, by numbers that are the same on every PC. Each PC
// says which its Kirbys have and where they are; the others make objects that
// only show them: no code of the game's runs in one, and nothing touches it.
// (What a power does to the others is told by "things" and "others".)

constexpr uint32_t kShotJob = 0x14, kEffectJob = 0x15;
constexpr uint32_t kShowFirst = 0x3C, kShowLast = 0x50;  // the slots of effects
constexpr uint32_t kPlainKirby = 0x20007;                // a level's Kirby (visitors.cpp shows his pose)
constexpr uint32_t kDraws = 48, kLinks = 0x20;           // gDrawFuncList's functions, the object manager's drawing lists
constexpr size_t kShowMost = 12;                         // stand-ins here
constexpr int kShowFree = 6;                             // slots left for the game's own effects
constexpr uint32_t kColorsMost = 6;                      // colors told of one

struct MadeOf {  // how an object got its model, and how it moves
    uint32_t model = 0;
    uint32_t draw = 0, link = 0;  // func_800AF9B8's: how it is drawn, and in which list
    std::array<std::pair<uint32_t, uint32_t>, 2> anims{};  // number, time (a float's bits): the last ones
    uint8_t anim_count = 0;
    uint8_t made = 0, moved = 0;  // counted up with a new model, a new animation
};
std::unordered_map<uint32_t, MadeOf> g_made_of;  // by GObj

struct Shown {  // one told by another PC
    uint8_t from = 0;   // its slot there
    int pad = 0;
    bool itself = false;  // the Kirby himself, in another form
    bool lies = false;    // a power star that can be inhaled, or what a Kirby spat or threw
    MadeOf of;
    float pos[3] = {}, turn[3] = {}, size[3] = {};
    std::vector<uint32_t> colors;  // of its materials (a power star's: its powers')
};
struct Stand {  // and what stands for it here
    int pc = 0;
    Shown is;
    uint32_t slot = 0, gobj = 0;
    int fresh = 0;
    float at[3] = {};
};
std::vector<Stand> g_stands;

void around_model_set(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t model = static_cast<uint32_t>(ctx->r4);
    if (halberd::online::own_games()) {
        MadeOf& m = g_made_of[word(rdram, kOmCurrentObj)];
        m.model = model, m.anim_count = 0, m.made++;
    }
    original(rdram, ctx);
}
void around_model_drawn(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (halberd::online::own_games()) {
        MadeOf& m = g_made_of[word(rdram, kOmCurrentObj)];
        m.draw = static_cast<uint32_t>(ctx->r4) & 0xFFFF, m.link = static_cast<uint32_t>(ctx->r5) & 0xFF;
    }
    original(rdram, ctx);
}
void around_object_gone(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    g_made_of.erase(gobj != 0 ? gobj : word(rdram, kOmCurrentObj));
    for (Seed& s : g_seeds) {
        if (s.gobj != (gobj != 0 ? gobj : word(rdram, kOmCurrentObj))) continue;
        s = {};
        g_piece_hits[&s - g_seeds.data()].clear();  // (not for what comes there next)
    }
    original(rdram, ctx);
}
// Of Kirby's forms (func_80122F08) the game keeps the last three it had loaded,
// and lets go of the one before those, which another Kirby can still be in
// (four players, each with another power; a stand-in): not while one is.
void around_model_let_go(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t model = static_cast<uint32_t>(ctx->r4);
    for (uint32_t slot = 0; slot < kSlots; slot++) {
        if (word(rdram, kJobKind + 4 * slot) != 0xFFFFFFFF && word(rdram, kGObjOf + 4 * slot) != 0 && word(rdram, kModelSpecOf + 4 * slot) == model) return;
    }
    original(rdram, ctx);
}
void around_set_anim(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t anim = static_cast<uint32_t>(ctx->r4), time = static_cast<uint32_t>(ctx->r5);
    if (things_on(rdram)) {
        if (const auto it = g_made_of.find(word(rdram, kOmCurrentObj)); it != g_made_of.end()) {
            MadeOf& m = it->second;
            if (m.anim_count == 2) m.anims[0] = m.anims[1], m.anim_count = 1;
            m.anims[m.anim_count++] = {anim, time};
            m.moved++;
        }
    }
    original(rdram, ctx);
}

// The colors (MObj, at 0x58: RGBA) of an object's materials, its parts in order.
std::vector<uint32_t> color_places(uint8_t* rdram, uint32_t gobj) {
    constexpr uint32_t kMaterials = 0x80, kColor = 0x58;  // (DObj; the next material is a material's first word)
    std::vector<uint32_t> places, parts{word(rdram, gobj + kGObjDObj)};
    for (int n = 0; !parts.empty() && n < 24; n++) {
        const uint32_t d = parts.back();
        parts.pop_back();
        if (d == 0 || !halberd::game_ram(d)) continue;
        uint32_t m = word(rdram, d + kMaterials);
        for (int k = 0; k < 4 && m != 0 && halberd::game_ram(m) && places.size() < kColorsMost; k++, m = word(rdram, m)) places.push_back(m + kColor);
        if (n > 0) parts.push_back(word(rdram, d + kDObjNext));
        parts.push_back(word(rdram, d + kDObjFirstChild));
    }
    return places;
}

// The most a file can have in one of the level's four pools (D_800D7BC0: its
// CacheLines, in a ring). The game looks for room with no end.
uint32_t pool_room(uint8_t* rdram, uint32_t pool) {
    constexpr uint32_t kPools = 0x800D7BC0, kNext = 4, kSize = 8, kUsed = 0xC;
    const uint32_t first = word(rdram, kPools + 4 * pool);
    uint32_t most = 0, at = first;
    for (int k = 0; k < 20000 && halberd::game_ram(at) && halberd::game_ram(at + kUsed); k++) {
        if (word(rdram, at + kUsed) == 0) most = std::max(most, word(rdram, at + kSize));
        at = word(rdram, at + kNext);
        if (at == first) return most;
    }
    return 0;
}
// More room for a level's files (more Kirbys, each in a form of its own, need
// more than the game counted on): one free block for each pool, put into its
// ring once it is full, between two that are never free (free neighbours are
// made one). A new level's pools are made without it. True if it was put in.
bool pool_more(uint8_t* rdram, uint32_t pool) {
    constexpr uint32_t kPools = 0x800D7BC0, kBefore = 0, kNext = 4, kSize = 8, kUsed = 0xC, kHead = 0x10;
    constexpr uint32_t kMore[] = {0x80DE8000, 0x80DEC000, 0x80DF4000, 0x80E10000, 0x80E68000};  // (below the visitors' models, kirby_draw.hpp)
    const uint32_t first = word(rdram, kPools + 4 * pool), from = kMore[pool], block = from + kHead, to = kMore[pool + 1] - kHead;
    uint32_t at = first;
    for (int k = 0; k < 20000; k++) {
        if (!halberd::game_ram(at) || at == 0 || at == from) return false;
        at = word(rdram, at + kNext);
        if (at == first) break;
    }
    if (at != first) return false;
    const uint32_t next = word(rdram, first + kNext);
    word(rdram, from + kBefore) = first, word(rdram, from + kNext) = block, word(rdram, from + kSize) = 0, word(rdram, from + kUsed) = 1;
    word(rdram, block + kBefore) = from, word(rdram, block + kNext) = to, word(rdram, block + kSize) = to - block - kHead, word(rdram, block + kUsed) = 0;
    word(rdram, to + kBefore) = block, word(rdram, to + kNext) = next, word(rdram, to + kSize) = 0, word(rdram, to + kUsed) = 1;
    word(rdram, next + kBefore) = to;
    word(rdram, first + kNext) = from;
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: more room for files, pool %u\n", pool);
        fflush(stdout);
    }
    return true;
}

// (`extra`: what is to be loaded.)
bool pools_have_room(uint8_t* rdram, uint32_t extra) {
    return pool_room(rdram, 0) >= 0x80 && pool_room(rdram, 1) >= 0x300 && pool_room(rdram, 2) >= 0x2000 && pool_room(rdram, 3) >= 0x30000 + extra;
}

// Room for a stand-in's files, if need be out of what is added.
bool room_for_stand(uint8_t* rdram, uint32_t model_size) {
    if (pools_have_room(rdram, model_size)) return true;
    bool more = false;
    for (uint32_t pool = 0; pool < 4; pool++) more = pool_more(rdram, pool) || more;
    return more && pools_have_room(rdram, model_size);
}

// Whose it is, of the players here: -1 nobody's.
int shown_by(uint8_t* rdram, uint32_t slot) {
    for (int k = 0; k < 4; k++) {
        const uint32_t parent = word(rdram, kParentOf + 4 * slot);
        if (parent == 0) return lead_person();
        if (parent >= kSlots) return -1;
        if (const int i = partner_of_slot(parent); i != 0) return g.k[i].person;
        slot = parent;
    }
    return -1;
}

// ---- powers ("power stars")

// A star thrown at a Kirby of another PC gives it its power, as one here would
// (far_powers); and a Kirby here inhales one that lies about on another PC: it
// asks for it (kSayTakeStar), and gets the power if the star is still there. What
// flies by, spat or thrown there, it gets into its mouth (kSayMouthful): a star of
// that power.
// What he can't take (any more), and the power left over of two, goes back
// (kSayBack): a star out of who threw it, as here.
void power_back(int pc, int pad, int to, uint32_t power) {
    if (power != 0 && g_trace) {
        fprintf(stdout, "[halberd] co-op trace: others: power %u goes back to PC %d's player %d\n", power, pc + 1, pad + 1);
        fflush(stdout);
    }
    if (power != 0) halberd::visitors::tell(Bytes{}.u8(kSayBack).u8(pc).u8(pad).u8(std::max(0, to)).u8(power).data);
}
void power_here(uint8_t* rdram, const recomp_context* ctx, int i, int pc, int theirs, Reads& in) {
    const uint32_t power = in.u8();
    if (!in.ok || power == 0 || power > kLastPower) return;
    const int person = g.k[i].person;
    uint32_t now = power, left = 0;
    if (const uint32_t star = held_up(rdram, i); star != 0) {  // (around_held makes the two one)
        FarMeet& m = g_far_meet[star];
        if (m.updates > 0 || !trade(rdram, ctx, carried_power(rdram, star), power, now, left)) return power_back(pc, theirs, person, power);
        m = {{now, left, i}, 3, pc, theirs, power};
        return;
    }
    const uint32_t own = ks_get(rdram, i, kAbility, 4);
    if (!takes_power(rdram, i) || (own != 0 && !trade(rdram, ctx, own, power, now, left))) return power_back(pc, theirs, person, power);
    give_power(rdram, ctx, i, now, own != 0);
    power_back(pc, theirs, person, left);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: others: player %d gets power %u from another PC (%u -> %u)\n", g.k[i].person + 1, power, own, now);
        fflush(stdout);
    }
}
bool spat_by_one(uint8_t* rdram, uint32_t slot) { return in_flight(rdram, slot) && !stands_in(slot); }
bool star_lies(uint8_t* rdram, uint32_t slot) {
    constexpr uint32_t kLying[] = {0x801BF618, 0x801C0958, 0x801C1718};  // func_801BF618_ovl7's kinds (not one on its way into a mouth, held up or thrown)
    return power_star(rdram, slot) && std::find(std::begin(kLying), std::end(kLying), word(rdram, kUpdateOf + 4 * slot)) != std::end(kLying) &&
           half(rdram, kItemId + 2 * slot) <= kLastPower;
}
void star_taken(uint8_t* rdram, const recomp_context* ctx, int pc, int pad, int theirs, Reads& in) {
    const uint32_t slot = in.u8();
    const bool flies = in.ok && spat_by_one(rdram, slot);
    if (!in.ok || (!flies && !star_lies(rdram, slot)) || g_assign_process == nullptr) return;
    const uint32_t power = flies ? carried_power(rdram, slot) : half(rdram, kItemId + 2 * slot);
    word(rdram, kUpdateOf + 4 * slot) = 0;  // (a second one who asks gets nothing)
    call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * slot), kStarQuiet);
    halberd::visitors::tell(Bytes{}.u8(flies ? kSayMouthful : kSayPower).u8(pc).u8(theirs).u8(pad).u8(power).data);
}
// It is in Kirby i's mouth, if he still inhales; else back out of who spat it.
void mouthful_here(uint8_t* rdram, recomp_context* ctx, int i, int pc, int theirs, Reads& in) {
    const uint32_t power = in.u8();
    if (!in.ok || power > kLastPower) return;
    const int32_t star = other_plays(rdram, i) && gulp_free(rdram, i) && inhales(rdram, i) ? gulp_mouth_star(rdram, ctx, i, power) : -1;
    if (star <= 0) return power_back(pc, theirs, g.k[i].person, power);
    ks_set(rdram, i, kNumberInhaling, 2, ks_get(rdram, i, kNumberInhaling, 2) + 1);
    ks_set(rdram, i, kKsNumberInhaled, 2, ks_get(rdram, i, kKsNumberInhaled, 2) + 1);
    if (power != 0) gulp_record_power(rdram, i, power);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: others: player %d inhales what PC %d's player %d spat (power %u)\n", g.k[i].person + 1, pc + 1, theirs + 1, power);
        fflush(stdout);
    }
}

void say_shows(uint8_t* rdram) {
    static int quiet = 0;
    Bytes b;
    b.u8(kSayShow).u8(0);
    uint32_t n = 0;
    const auto add = [&](uint32_t slot, int pad, bool itself) {
        const uint32_t gobj = word(rdram, kGObjOf + 4 * slot);
        if (n >= 8 || pad < 0 || pad >= kPlayers || gobj == 0 || (word(rdram, kObjFlags + 4 * slot) & 0x40) != 0 || (word(rdram, gobj + kGObjFlags) & 1) != 0) return;
        const auto it = g_made_of.find(gobj);
        const uint32_t root = word(rdram, gobj + kGObjDObj);
        if (it == g_made_of.end() || it->second.draw == 0 || it->second.model != word(rdram, kModelSpecOf + 4 * slot) || root == 0 || !halberd::game_ram(root)) return;
        const MadeOf& m = it->second;
        b.u8(slot).u8(static_cast<uint32_t>(pad) | (itself ? 8 : 0) | (star_lies(rdram, slot) || spat_by_one(rdram, slot) ? 16 : 0)).u8(m.made).u8(m.moved);
        b.u8(m.model >> 16).u16(m.model).u16(m.draw).u8(m.link).u8(m.anim_count);
        for (uint32_t k = 0; k < m.anim_count; k++) b.u8(m.anims[k].first >> 16).u16(m.anims[k].first).u32(m.anims[k].second);
        for (const uint32_t a : {kDObjPosX, kDObjPosY, kDObjPosZ}) b.real(word_float(rdram, root + a));
        for (uint32_t k = 0; k < 3; k++) {
            const float t = word_float(rdram, root + kDObjAngleX + 4 * k);
            b.u16(static_cast<uint32_t>(static_cast<int32_t>(std::isfinite(t) ? std::remainder(t, 6.2831853f) * 10000.0f : 0.0f)));
        }
        for (uint32_t k = 0; k < 3; k++) {
            const float v = word_float(rdram, root + kDObjScale + 4 * k);
            b.u16(static_cast<uint32_t>(std::isfinite(v) ? std::clamp(v, 0.0f, 60.0f) * 1000.0f : 0.0f));
        }
        const std::vector<uint32_t> colors = itself ? std::vector<uint32_t>{} : color_places(rdram, gobj);  // (a Kirby's are his player's)
        b.u8(static_cast<uint32_t>(colors.size()));
        for (const uint32_t at : colors) b.u8(word(rdram, at) >> 24).u16(word(rdram, at) >> 8);
        n++;
    };
    for (int i = 0; i < kPlayers; i++) {
        const uint32_t slot = kSlotOf[i];
        if ((i != 0 && !playing(rdram, i)) || word(rdram, kJobKind + 4 * slot) != kKirbyJob || held(i) || held_far(i)) continue;
        // (On a head he has Dedede's ride's model, "ride": he alone of it is drawn.)
        const uint32_t model = word(rdram, kModelSpecOf + 4 * slot);
        if (model != kPlainKirby && !(model == kRidePoseModel && half(rdram, kRidingWhat) != 2)) add(slot, g.k[i].person, true);
    }
    // Waddle Dee's rides ("dedede"): Kirby's object is the vehicle, he and the
    // Kirby in it are two more.
    if (half(rdram, kRidingWhat) == kVehicleActions) {
        for (const uint32_t slot : {1u, 2u}) {
            if (word(rdram, kJobKind + 4 * slot) == kHelperJob) add(slot, lead_person(), word(rdram, kModelSpecOf + 4 * slot) == kPlainKirby);
        }
    }
    for (int i = 0; i < kPlayers; i++) {
        if (const uint32_t ice = react_ice(rdram, i); ice != 0) add(ice, g.k[i].person, false);
    }
    for (uint32_t slot = 1; slot < kSlots; slot++) {
        const uint32_t job = word(rdram, kJobKind + 4 * slot);
        if (job == kShotJob || job == kEffectJob || job == kStarJob || spat_by_one(rdram, slot)) add(slot, shown_by(rdram, slot), false);
    }
    b.data[1] = static_cast<uint8_t>(n);
    if (static const bool all = std::getenv("HALBERD_SHOWS_TRACE") != nullptr; all) {
        fprintf(stdout, "[halberd] shows: pools have %X %X %X %X\n", pool_room(rdram, 0), pool_room(rdram, 1), pool_room(rdram, 2), pool_room(rdram, 3));
        for (uint32_t slot = 0; slot < kSlots; slot++) {
            const uint32_t job = word(rdram, kJobKind + 4 * slot), gobj = word(rdram, kGObjOf + 4 * slot);
            if (job == 0xFFFFFFFF || gobj == 0) continue;
            const auto it = g_made_of.find(gobj);
            fprintf(stdout, "[halberd] shows: slot %u job %X model %X made of %X parent %d flags %X/%X by %d\n", slot, job, word(rdram, kModelSpecOf + 4 * slot), it == g_made_of.end() ? 0 : it->second.model,
                    static_cast<int>(word(rdram, kParentOf + 4 * slot)), word(rdram, kObjFlags + 4 * slot), word(rdram, gobj + kGObjFlags), shown_by(rdram, slot));
        }
    }
    quiet = n == 0 ? quiet + 1 : 0;
    if (quiet <= 3) halberd::visitors::post(b.data);
}

void shows_hear(Reads& in, int pc) {
    std::vector<Shown> all;
    for (uint32_t n = in.u8(); n > 0 && in.ok; n--) {
        Shown s;
        s.from = static_cast<uint8_t>(in.u8());
        const uint32_t how = in.u8();
        s.pad = static_cast<int>(how & 3), s.itself = (how & 8) != 0, s.lies = (how & 16) != 0;
        s.of.made = static_cast<uint8_t>(in.u8()), s.of.moved = static_cast<uint8_t>(in.u8());
        const uint32_t bank = in.u8();
        s.of.model = bank << 16 | in.u16();
        s.of.draw = in.u16(), s.of.link = in.u8();
        s.of.anim_count = static_cast<uint8_t>(in.u8());
        if (s.of.anim_count > 2) return;
        for (uint32_t k = 0; k < s.of.anim_count; k++) {
            const uint32_t b = in.u8(), number = in.u16();
            s.of.anims[k] = {b << 16 | number, in.u32()};
        }
        for (float& v : s.pos) v = in.real();
        for (float& v : s.turn) v = static_cast<float>(static_cast<int16_t>(in.u16())) / 10000.0f;
        for (float& v : s.size) v = static_cast<float>(in.u16()) / 1000.0f;
        for (uint32_t k = std::min(in.u8(), kColorsMost); k > 0; k--) {
            const uint32_t red = in.u8();
            s.colors.push_back(red << 24 | in.u16() << 8);
        }
        if (in.ok) all.push_back(s);
    }
    if (!in.ok) return;
    for (Stand& st : g_stands) {
        if (st.pc == pc) st.fresh = 0;  // (not told any more: gone)
    }
    for (const Shown& s : all) {
        const auto it = std::find_if(g_stands.begin(), g_stands.end(), [&](const Stand& st) { return st.pc == pc && st.is.from == s.from; });
        Stand& st = it != g_stands.end() ? *it : g_stands.emplace_back();
        const MadeOf was = st.is.of;
        st.pc = pc, st.is = s, st.fresh = 20;
        if (st.slot != 0) {  // (what it is made of here: show_stand sees to the difference)
            const MadeOf told = st.is.of;
            st.is.of = was;
            if (told.made != was.made || told.model != was.model) st.is.of = told, st.gobj |= 1;
            else if (told.moved != was.moved) st.is.of = told, st.gobj |= 2;
        }
    }
}

bool stand_there(uint8_t* rdram, const Stand& st) {
    return st.slot != 0 && word(rdram, kGObjOf + 4 * st.slot) == (st.gobj & ~3u) && word(rdram, kJobKind + 4 * st.slot) == kEffectJob &&
           word(rdram, kParentOf + 4 * st.slot) == 0xFFFFFFFF && word(rdram, kUpdateOf + 4 * st.slot) == 0 && (word(rdram, kObjFlags + 4 * st.slot) & (kNoUpdate | kNoMove)) == (kNoUpdate | kNoMove);
}

// func_800F8078: Kirby comes in at one of the room's pieces of path
// (D_800BE50C), which another PC may have said ("online: on to where...").
void around_entrance(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kPaths = 0x80129114, kEntranceNow = 0x800BE50C;  // D_80129114: their count, then they
    const uint32_t paths = word(rdram, kPaths);
    if (halberd::online::own_games() && halberd::game_ram(paths) && word(rdram, kEntranceNow) >= word(rdram, paths)) word(rdram, kEntranceNow) = 0;
    original(rdram, ctx);
}

// How large such a file is (a number from another PC), 0: none. rom_files.hpp's tables.
uint32_t file_size(uint8_t* rdram, uint32_t id, halberd::rom_files::Kind kind) {
    const uint32_t bank = id >> 16, number = id & 0xFFFF, step = kind == halberd::rom_files::kModels ? 8 : 4;
    if (bank >= halberd::rom_files::kBanks) return 0;
    const uint32_t header = word(rdram, halberd::rom_files::kTable + 4 * bank);
    if (!halberd::game_ram(header) || !halberd::game_ram(header + 0x1C)) return 0;
    const uint32_t from = word(rdram, header + 8 * kind), to = word(rdram, header + 8 * (kind + 1)), at = from + step * number;
    if (!halberd::game_ram(at) || !halberd::game_ram(at + 4) || (to > from && at + 4 >= to)) return 0;
    const uint32_t start = word(rdram, at), end = word(rdram, at + 4);
    return end > start && end - start < 0x100000 ? end - start : 0;
}
bool file_there(uint8_t* rdram, uint32_t id, halberd::rom_files::Kind kind) { return file_size(rdram, id, kind) != 0; }

// How to draw a model that another PC says is drawn that way: with one of the
// game's own (D_800D4F10, gDrawFuncList) that is loaded here, which go by the
// model, or else as the model says (its file's third word).
uint32_t draw_for(uint8_t* rdram, uint32_t model, uint32_t draw) {
    constexpr uint32_t kDrawList = 0x800D4F10, kOfTheGame = 0x20;
    if (draw >= kOfTheGame && draw < kDraws && halberd::game_function_here(rdram, word(rdram, kDrawList + 4 * draw))) return draw;
    const uint32_t files = word(rdram, word(rdram, halberd::rom_files::kTable + 4 * (model >> 16)));
    return halberd::rom_files::be32(recomp::get_rom(), size_t(word(rdram, files + 8 * (model & 0xFFFF))) + 8);
}

// Whether an animation (a number from another PC) is one for this model. The
// file: where its list is, 1: of materials, how many words of it are addresses,
// and which. The list has one for each part of the model or 0, of materials that
// of a list with one for each of the part's. The game reads on whatever is there.
bool anim_fits(uint8_t* rdram, uint32_t gobj, uint32_t anim) {
    const std::span<const uint8_t> rom = recomp::get_rom();
    const uint32_t size = file_size(rdram, anim, halberd::rom_files::kAnimations), header = word(rdram, halberd::rom_files::kTable + 4 * (anim >> 16));
    if (size < 12) return false;
    const uint32_t from = word(rdram, word(rdram, header + 8 * halberd::rom_files::kAnimations) + 4 * (anim & 0xFFFF)) + word(rdram, header + 8 * halberd::rom_files::kAnimations + 4);
    if (from >= rom.size() || size > rom.size() - from) return false;
    const auto at = [&](uint32_t o) { return o <= size - 4 ? halberd::rom_files::be32(rom, from + o) : ~0u; };
    const uint32_t list = at(0), addresses = at(8);
    const bool of_materials = at(4) != 0;
    if (addresses > size / 4 || list > size) return false;
    const auto good = [&](uint32_t o) {
        if (o > size - 4) return false;
        if (at(o) == 0) return true;
        for (uint32_t k = 0; k < addresses; k++) {
            if (at(12 + 4 * k) == o) return at(o) < size;
        }
        return false;
    };
    constexpr uint32_t kMaterials = 0x80;
    std::vector<uint32_t> parts{word(rdram, gobj + kGObjDObj)};
    for (uint32_t i = 0; !parts.empty(); ) {
        const uint32_t d = parts.back();
        parts.pop_back();
        if (d == 0 || !halberd::game_ram(d)) continue;
        if (i >= 256 || !good(list + 4 * i)) return false;
        if (const uint32_t inner = at(list + 4 * i); of_materials && inner != 0) {
            uint32_t j = 0;
            for (uint32_t m = word(rdram, d + kMaterials); m != 0 && halberd::game_ram(m); m = word(rdram, m), j++) {
                if (j >= 64 || !good(inner + 4 * j)) return false;
            }
        }
        i++;
        parts.push_back(word(rdram, d + kDObjNext));
        parts.push_back(word(rdram, d + kDObjFirstChild));
    }
    return true;
}
void stand_anims(uint8_t* rdram, const recomp_context* ctx, const Stand& st) {
    constexpr uint32_t kLeft = 0x4000;  // for the game's own
    for (uint32_t k = 0; k < st.is.of.anim_count; k++) {
        const auto [anim, time] = st.is.of.anims[k];
        if (const float from = std::bit_cast<float>(time); !(from >= 0.0f && from < 10000.0f)) continue;  // (the game reads on until it is there)
        const uint32_t size = file_size(rdram, anim, halberd::rom_files::kAnimations);
        if (size == 0 || pool_room(rdram, 2) < size + 0x20 + kLeft) continue;
        if (!anim_fits(rdram, word(rdram, kOmCurrentObj), anim)) {
            if (g_trace) fprintf(stdout, "[halberd] co-op trace: shows: %X is no animation of %X\n", anim, st.is.of.model), fflush(stdout);
            continue;
        }
        call(rdram, ctx, g_anim_set, anim, time);
    }
}

void stand_made(uint8_t* rdram, const recomp_context* ctx, Stand& st) {
    const uint32_t saved = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = word(rdram, kGObjOf + 4 * st.slot);
    const MadeOf& m = st.is.of;
    const uint32_t draw = draw_for(rdram, m.model, m.draw);
    if (g_trace && draw != m.draw) fprintf(stdout, "[halberd] co-op trace: shows: %X is drawn as %X, not %X\n", m.model, draw, m.draw), fflush(stdout);
    call(rdram, ctx, g_set_model, m.model, draw, m.link);
    stand_anims(rdram, ctx, st);
    word(rdram, kOmCurrentObj) = saved;
    if (const uint32_t model = word(rdram, kModelOf + 4 * st.slot); halberd::game_ram(model)) word(rdram, model - 4)++;  // (kept until the room's end)
}

void show_stands(uint8_t* rdram, const recomp_context* ctx) {
    for (size_t i = 0; i < g_stands.size();) {
        Stand& st = g_stands[i];
        const bool there = stand_there(rdram, st);
        if (st.fresh-- <= 0 || (st.slot != 0 && !there) || !halberd::visitors::in_my_room(st.pc)) {
            if (there && g_despawn != nullptr) call(rdram, ctx, g_despawn, st.slot);
            if (st.is.itself) halberd::visitors::in_form(st.pc, st.is.pad, false);
            g_stands.erase(g_stands.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        i++;
        const MadeOf& m = st.is.of;
        if (st.slot != 0 && (st.gobj & 1) != 0) {  // another model: another object
            if (g_despawn != nullptr) call(rdram, ctx, g_despawn, st.slot);
            st.slot = st.gobj = 0;
            if (st.is.itself) halberd::visitors::in_form(st.pc, st.is.pad, false);  // (until there is one)
        }
        if (st.slot == 0) {
            int unused = 0;
            for (uint32_t s = kShowFirst; s < kShowLast; s++) unused += word(rdram, kJobKind + 4 * s) == 0xFFFFFFFF;
            const auto made = std::count_if(g_stands.begin(), g_stands.end(), [](const Stand& o) { return o.slot != 0; });
            if (unused <= kShowFree || made >= static_cast<std::ptrdiff_t>(kShowMost) || word(rdram, kGObjOf) == 0 || g_assign_process == nullptr || g_set_model == nullptr ||
                g_model_set == nullptr || g_anim_set == nullptr || m.draw >= kDraws || m.link >= kLinks || !file_there(rdram, m.model, halberd::rom_files::kModels) || !room_for_stand(rdram, file_size(rdram, m.model, halberd::rom_files::kModels))) continue;
            const uint32_t saved = word(rdram, kOmCurrentObj);
            word(rdram, kOmCurrentObj) = word(rdram, kGObjOf);
            const int32_t slot = call(rdram, ctx, g_request_track_general, kEffectJob, kShowFirst, kShowLast);
            word(rdram, kOmCurrentObj) = saved;
            if (slot <= 0 || static_cast<uint32_t>(slot) >= kSlots || word(rdram, kJobKind + 4 * slot) != kEffectJob) continue;
            st.slot = static_cast<uint32_t>(slot);
            st.gobj = word(rdram, kGObjOf + 4 * st.slot);
            call(rdram, ctx, g_assign_process, word(rdram, kProcessOf + 4 * st.slot), kNoProcess);
            word(rdram, kParentOf + 4 * st.slot) = 0xFFFFFFFF;
            word(rdram, kUpdateOf + 4 * st.slot) = 0;
            word(rdram, kObjFlags + 4 * st.slot) |= kNoUpdate | kNoMove;
            constexpr uint32_t kOwnLight = 0x800E0650;  // D_800E0650: lit by lights of its own
            word(rdram, kOwnLight + 4 * st.slot) = 0;
            stand_made(rdram, ctx, st);
            std::copy(std::begin(st.is.pos), std::end(st.is.pos), st.at);
            if (g_trace) {
                fprintf(stdout, "[halberd] co-op trace: shows: PC %d's player %d has %X%s (slot %u)\n", st.pc + 1, st.is.pad + 1, m.model, st.is.itself ? ", himself" : "", st.slot);
                fflush(stdout);
            }
        } else if ((st.gobj & 2) != 0) {
            st.gobj &= ~3u;
            const uint32_t saved = word(rdram, kOmCurrentObj);
            word(rdram, kOmCurrentObj) = st.gobj;
            stand_anims(rdram, ctx, st);
            word(rdram, kOmCurrentObj) = saved;
        }
        float gap = 0.0f;
        for (int k = 0; k < 3; k++) gap = std::max(gap, std::fabs(st.is.pos[k] - st.at[k]));
        for (int k = 0; k < 3; k++) st.at[k] += (st.is.pos[k] - st.at[k]) * (gap > 250.0f ? 1.0f : 0.5f);
        const uint32_t root = word(rdram, st.gobj + kGObjDObj);
        constexpr uint32_t kDrawn[3] = {kDObjPosX, kDObjPosY, kDObjPosZ}, kTurns[3] = {kTurnX, kTurnY, kTurnZ}, kNow[3] = {kCurPosX, kCurPosY, kCurPosZ};
        for (uint32_t k = 0; k < 3; k++) {
            word(rdram, kPosOf[k] + 4 * st.slot) = word(rdram, kNow[k] + 4 * st.slot) = float_bits(st.at[k]);
            word(rdram, kTurns[k] + 4 * st.slot) = float_bits(st.is.turn[k]);
            word(rdram, kScaleOf[k] + 4 * st.slot) = float_bits(st.is.size[k]);
            if (root == 0 || !halberd::game_ram(root)) continue;
            word(rdram, root + kDrawn[k]) = float_bits(st.at[k]);
            word(rdram, root + kDObjAngleX + 4 * k) = float_bits(st.is.turn[k]);
            word(rdram, root + kDObjScale + 4 * k) = float_bits(st.is.size[k]);
        }
        if (const std::vector<uint32_t> colors = color_places(rdram, st.gobj); colors.size() == st.is.colors.size()) {
            for (size_t k = 0; k < colors.size(); k++) word(rdram, colors[k]) = st.is.colors[k] | (word(rdram, colors[k]) & 0xFF);
        }
        if (st.is.itself) halberd::visitors::in_form(st.pc, st.is.pad, true);
        if (const int player = halberd::visitors::player_of(st.pc, st.is.pad); player >= 0) colour_slot(rdram, st.slot, st.is.itself, player);
    }
}

// Power stars between PCs ("others", powers).
void far_powers(uint8_t* rdram, const recomp_context* ctx) {
    for (FarMeet& m : g_far_meet) {  // (one he threw before the two were made one: back)
        if (m.updates > 0 && --m.updates == 0) power_back(m.pc, m.pad, g.k[m.meet.by].person, m.power);
    }
    static std::array<uint32_t, kSlots> given{};  // by star: its GObj, once somebody got it
    for (uint32_t star = 1; star < kSlots; star++) {
        const uint32_t update = word(rdram, kUpdateOf + 4 * star), gobj = word(rdram, kGObjOf + 4 * star);
        if (!power_star(rdram, star) || (update != kThrownUpdates[0] && update != kThrownUpdates[1])) {
            given[star] = 0;
            continue;
        }
        const uint32_t power = half(rdram, kItemId + 2 * star), thrower = word(rdram, kParentOf + 4 * star);
        if (power > kLastPower || given[star] == gobj || !kirby_slot(thrower)) continue;
        for (const Other& o : g_others) {
            const float dx = word_float(rdram, kPosX + 4 * star) - o.pos[0], dy = word_float(rdram, kPosY + 4 * star) - o.pos[1], dz = word_float(rdram, kPosZ + 4 * star) - o.pos[2];
            if ((o.info[0] & (kInfoTakes | kInfoHolds)) == 0 || !(dx * dx + dz * dz <= kReach * kReach && dy > -kReach && dy < ((o.info[0] & kInfoHolds) != 0 ? 3.0f : 2.0f) * kReach)) continue;
            given[star] = gobj;
            word(rdram, kHitEvent + 4 * star) = kStarBursts;
            halberd::visitors::tell(Bytes{}.u8(kSayPower).u8(o.pc).u8(o.pad).u8(std::max(0, place_person(place_of_slot(thrower)))).u8(power).data);
            break;
        }
    }
    static int asked[kPlayers] = {};
    for (int h = 0; h < kPlayers; h++) {
        if (asked[h] > 0) asked[h]--;
        if (asked[h] > 0 || !other_plays(rdram, h) || holding(h) || !gulp_inhaling(rdram, h) || ks_get(rdram, h, kAbility, 4) != 0) continue;
        const uint32_t from = kSlotOf[h];
        const float th = word_float(rdram, kHeading + 4 * from), fx = halberd::same::sin(th), fz = halberd::same::cos(th);
        for (const Stand& st : g_stands) {
            const float dx = st.at[0] - word_float(rdram, kPosX + 4 * from), dy = st.at[1] - word_float(rdram, kPosY + 4 * from), dz = st.at[2] - word_float(rdram, kPosZ + 4 * from);
            const float along = dx * fx + dz * fz, side = std::fabs(dx * fz - dz * fx);
            if (!st.is.lies || st.slot == 0 || !(along > -kGulpSide && along < kGulpReach && side < kGulpSide && dy > -kGulpBelow && dy < kGulpAbove)) continue;
            asked[h] = 20;
            halberd::visitors::tell(Bytes{}.u8(kSayTakeStar).u8(st.pc).u8(st.is.pad).u8(g.k[h].person).u8(st.is.from).data);
            break;
        }
    }
}

// func_800A8358(size | pool): it would look for room with no end.
void around_pool_take(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t asked = static_cast<uint32_t>(ctx->r4), pool = asked & 3, need = ((asked - pool + 0xC) & ~0xFu) + 0x10;
    if (pool_room(rdram, pool) < need) {
        if (!pool_more(rdram, pool) || pool_room(rdram, pool) < need) {
            fprintf(stderr, "[halberd] co-op: no room for a file of 0x%X (pool %u)\n", need, pool);
        }
    }
    original(rdram, ctx);
}

void puffs_frame(uint8_t* rdram, const recomp_context* ctx, bool on, bool fresh);  // ("puffs")

// Once an update (others_frame). `on`: in a room, playing.
void shows_frame(uint8_t* rdram, const recomp_context* ctx, bool on) {
    static uint32_t room = ~0u, updates = 0;
    puffs_frame(rdram, ctx, on, room != g_things_room);
    if (!on || room != g_things_room) {  // (the room's objects are gone)
        room = on ? g_things_room : ~0u;
        for (const Stand& st : g_stands) {
            if (st.is.itself) halberd::visitors::in_form(st.pc, st.is.pad, false);
            // (At a level's end its room is still in the picture.)
            if (!on && g_despawn != nullptr && word(rdram, kGObjOf) != 0 && stand_there(rdram, st)) call(rdram, ctx, g_despawn, st.slot);
        }
        g_stands.clear();
        std::fill(std::begin(g_far_meet), std::end(g_far_meet), FarMeet{});
        if (!on) return;
    }
    show_stands(rdram, ctx);
    far_powers(rdram, ctx);
    if (++updates % 2 == 0 && !g_others.empty()) say_shows(rdram);
}
