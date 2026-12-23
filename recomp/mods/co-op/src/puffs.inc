// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: the particles other PCs' Kirbys make (Online with a game each).

// ---------------------------------------------------------------- puffs
//
// Fire, ice breath, sparks and the puffs of a hit are particles. A generator
// (func_800A19EC: which bank and layer, which kind) lets them out where it is
// put; Kirby or his shot moves it along each frame. Each PC says which its
// Kirbys have and where those are, and the others make the same ones and move
// them along. They only show: what a power does is told by "things" and "others".

constexpr uint32_t kPuffsLive = 0x800D6A0C, kPuffsFree = 0x800D6A08;  // generators, each pointing at the next (64 in all)
constexpr uint32_t kPlacesFree = 0x800D6AEC;                         // placements, too (16)
constexpr uint32_t kParticles = 0x800D6AE0;                          // u16: particles about, of 256
constexpr uint32_t kMorePlaces = 0x80DDE000, kPlaceBytes = 0xBC, kMorePlacesCount = 32;  // ours, after the visitors' models (kirby_draw.hpp)
constexpr uint32_t kPuffNumber = 0x04, kPuffPos = 0x14, kPuffWay = 0x20, kPuffPart = 0x48;  // u16; f32[3] each; the part of a model it sits on
constexpr uint32_t kPuffLeft = 0x0E;  // u16: updates it has left
constexpr uint32_t kPlacePos = 0x04, kPlaceTurn = 0x10, kPlaceSize = 0x1C;
constexpr uint32_t kPuffScratch = 0x80EFFEE0;  // two Vectors func_800A0558 works in
constexpr int kPuffsKept = 16;                 // generators, placements left for this game's own
constexpr uint32_t kParticlesMost = 192;       // with more about, no more of others'
constexpr size_t kPuffsTold = 14, kPuffsShown = 32;
constexpr int kPuffRepeats = 4, kPuffForgotten = 40;  // times an ended one is told; updates without a word

recomp_func_t* g_puff_make = nullptr;    // func_800A19EC(layer * 8 | bank, kind)
recomp_func_t* g_puff_placed = nullptr;  // func_800A0558(at, way, part): where a part is, a way turned as it is

struct Puff {
    uint8_t serial = 0, track = 0, kind = 0;
    int pad = 0;
    bool placed = false;             // it has a placement: `way` is its turn, and it has a size
    float at[3] = {}, way[3] = {}, size[3] = {1.0f, 1.0f, 1.0f};
};
struct OwnPuff {
    Puff is;
    uint32_t gen = 0, number = 0;
    bool gone = false, stopped = false;  // over by itself, or ended by the game (its particles too)
    bool read = false;                   // where it is, once at least
    int told = 0;
};
struct FarPuff {
    Puff is;
    int pc = 0;
    uint32_t gen = 0, number = 0;
    bool over = false;
    int quiet = 0;
};
std::vector<OwnPuff> g_own_puffs;
std::vector<FarPuff> g_far_puffs;
bool g_puff_ours = false;  // one is being made for another PC's

bool puff_ram(uint32_t a) { return halberd::game_ram(a) || (a >= kMorePlaces && a < kMorePlaces + kPlaceBytes * kMorePlacesCount); }
bool puff_lives(uint8_t* rdram, uint32_t gen, uint32_t number) {
    uint32_t at = word(rdram, kPuffsLive);
    for (int k = 0; k < 200 && at != 0 && halberd::game_ram(at); k++, at = word(rdram, at)) {
        if (at == gen) return half(rdram, at + kPuffNumber) == number;
    }
    return false;
}
int free_nodes(uint8_t* rdram, uint32_t list) {
    int n = 0;
    for (uint32_t at = word(rdram, list); at != 0 && puff_ram(at) && n < kPuffsKept + 1; at = word(rdram, at)) n++;
    return n;
}

// Whose the object is that runs: a player here (Kirby, his shots and theirs), -1 nobody's.
int puff_owner(uint8_t* rdram) {
    uint32_t slot = running_slot(rdram);
    for (int k = 0; k < 4 && slot < kSlots; k++) {
        if (slot == 0) return g.swapped ? g.k[g.in].person : word(rdram, kJobKind) == kKirbyJob ? lead_person() : -1;
        if (const int i = partner_of_slot(slot); i != 0) return g.k[i].person;
        const uint32_t job = word(rdram, kJobKind + 4 * slot);
        if (job != kShotJob && job != kEffectJob && job != kStarJob) return -1;
        slot = word(rdram, kParentOf + 4 * slot);
    }
    return -1;
}

// Where it is now.
void puff_read(uint8_t* rdram, const recomp_context* ctx, OwnPuff& p) {
    const uint32_t place = word(rdram, p.gen + kEffectPlace), part = word(rdram, p.gen + kPuffPart);
    p.is.placed = place != 0 && puff_ram(place);
    uint32_t at = p.gen + kPuffPos, way = p.gen + kPuffWay;
    if (p.is.placed) {
        at = place + kPlacePos, way = place + kPlaceTurn;
    } else if (part != 0 && halberd::game_ram(part) && g_puff_placed != nullptr) {
        for (uint32_t k = 0; k < 3; k++) word(rdram, kPuffScratch + 0x10 + 4 * k) = word(rdram, way + 4 * k);
        call(rdram, ctx, g_puff_placed, kPuffScratch, kPuffScratch + 0x10, part);
        // (Where the game last let some out is kept in it; before the first, as near as the part says now.)
        if (word_float(rdram, at) == 0.0f && word_float(rdram, at + 4) == 0.0f && word_float(rdram, at + 8) == 0.0f) at = kPuffScratch;
        way = kPuffScratch + 0x10;
    }
    for (uint32_t k = 0; k < 3; k++) {
        // (Of one that stands still the way comes out as no number at all.)
        const float a = word_float(rdram, at + 4 * k), w = word_float(rdram, way + 4 * k), own = word_float(rdram, p.gen + kPuffWay + 4 * k);
        p.is.at[k] = std::isfinite(a) ? a : 0.0f;
        p.is.way[k] = std::isfinite(w) ? w : !p.is.placed && std::isfinite(own) ? own : 0.0f;
        if (p.is.placed) p.is.size[k] = word_float(rdram, place + kPlaceSize + 4 * k);
    }
}

// func_8009B550(count, bytes): a scene's placements made; more of them.
void around_places_made(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!halberd::online::own_games()) return;
    for (uint32_t k = 0; k < kMorePlacesCount; k++) {
        const uint32_t at = kMorePlaces + kPlaceBytes * k;
        std::memset(rdram + (at & 0x00FFFFFF), 0, kPlaceBytes);
        word(rdram, at) = word(rdram, kPlacesFree);
        word(rdram, kPlacesFree) = at;
    }
}
// func_800A19EC: a generator made.
void around_puff_made(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t track = static_cast<uint32_t>(ctx->r4), kind = static_cast<uint32_t>(ctx->r5);
    for (OwnPuff& p : g_own_puffs) {  // (one that is over already, its memory used again now)
        if (!p.read && p.gen == word(rdram, kPuffsFree) && half(rdram, p.gen + kPuffNumber) == p.number) puff_read(rdram, ctx, p), p.read = p.gone = true;
    }
    original(rdram, ctx);
    const uint32_t gen = static_cast<uint32_t>(ctx->r2);
    if (g_puff_ours || gen == 0 || track > 0xFF || kind > 0xFF || g_own_puffs.size() >= 48 || !halberd::online::own_games() || !things_on(rdram)) return;
    const int pad = puff_owner(rdram);
    if (pad < 0 || pad >= kPlayers) return;
    static uint8_t serial = 0;
    OwnPuff p;
    p.is.serial = serial++, p.is.track = static_cast<uint8_t>(track), p.is.kind = static_cast<uint8_t>(kind), p.is.pad = pad;
    p.gen = gen, p.number = half(rdram, gen + kPuffNumber);
    g_own_puffs.push_back(p);
    if (g_trace) {
        fprintf(stdout, "[halberd] co-op trace: puffs: player %d here has %X/%X (power %u)\n", pad + 1, track, kind, word(rdram, kAbility));
        fflush(stdout);
    }
}
// func_800A2080(number, layer): one ended, with its particles.
void around_puff_stopped(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t number = static_cast<uint32_t>(ctx->r4) & 0xFFFF;
    for (OwnPuff& p : g_own_puffs) {
        if (p.number == number && !p.gone) p.gone = p.stopped = true;
    }
    original(rdram, ctx);
}

// Each update: some are over after one (what they were stays there until
// another one takes the memory).
void puffs_read(uint8_t* rdram, const recomp_context* ctx) {
    for (OwnPuff& p : g_own_puffs) {
        if (!p.gone && !puff_lives(rdram, p.gen, p.number)) p.gone = true;
        if ((!p.gone || !p.read) && half(rdram, p.gen + kPuffNumber) == p.number) puff_read(rdram, ctx, p), p.read = true;
    }
    std::erase_if(g_own_puffs, [](const OwnPuff& p) { return p.gone && !p.read; });
}

void say_puffs() {
    Bytes b;
    b.u8(kSayPuffs).u8(0);
    uint32_t n = 0;
    for (OwnPuff& p : g_own_puffs) {
        if (n >= kPuffsTold) break;
        p.told = p.gone ? std::max(p.told, 0) + 1 : 0;
        b.u8(p.is.serial).u8(static_cast<uint32_t>(p.is.pad) | (p.is.placed ? 8 : 0) | (p.stopped ? 16 : 0) | (p.gone ? 32 : 0)).u8(p.is.track).u8(p.is.kind);
        for (const float v : p.is.at) b.real(v);
        for (const float v : p.is.way) b.real(v);
        if (p.is.placed) {
            for (const float v : p.is.size) b.u16(static_cast<uint32_t>(std::isfinite(v) ? std::clamp(v, 0.0f, 60.0f) * 1000.0f : 0.0f));
        }
        n++;
    }
    std::erase_if(g_own_puffs, [](const OwnPuff& p) { return p.told >= kPuffRepeats; });
    b.data[1] = static_cast<uint8_t>(n);
    if (n != 0) halberd::visitors::post(b.data);
}

void puff_put(uint8_t* rdram, const FarPuff& f) {
    const uint32_t place = f.is.placed ? word(rdram, f.gen + kEffectPlace) : 0;
    if (f.is.placed && (place == 0 || !puff_ram(place))) return;
    const uint32_t at = f.is.placed ? place + kPlacePos : f.gen + kPuffPos, way = f.is.placed ? place + kPlaceTurn : f.gen + kPuffWay;
    for (uint32_t k = 0; k < 3; k++) {
        word(rdram, at + 4 * k) = float_bits(f.is.at[k]), word(rdram, way + 4 * k) = float_bits(f.is.way[k]);
        if (f.is.placed) word(rdram, place + kPlaceSize + 4 * k) = float_bits(f.is.size[k]);
    }
}
void puff_stop(uint8_t* rdram, const recomp_context* ctx, const FarPuff& f) {
    if (g_effect_end != nullptr && f.gen != 0 && puff_lives(rdram, f.gen, f.number)) call(rdram, ctx, g_effect_end, f.gen);
}

void puffs_hear(uint8_t* rdram, const recomp_context* ctx, Reads& in, int pc) {
    for (uint32_t n = std::min<uint32_t>(in.u8(), kPuffsTold); n > 0 && in.ok; n--) {
        Puff p;
        p.serial = static_cast<uint8_t>(in.u8());
        const uint32_t how = in.u8();
        p.pad = static_cast<int>(how & 3), p.placed = (how & 8) != 0;
        p.track = static_cast<uint8_t>(in.u8()), p.kind = static_cast<uint8_t>(in.u8());
        bool good = true;
        for (float& v : p.at) v = in.real(), good = good && std::isfinite(v) && std::fabs(v) < 1e6f;
        for (float& v : p.way) v = in.real(), good = good && std::isfinite(v) && std::fabs(v) < 1e4f;
        if (p.placed) {
            for (float& v : p.size) v = static_cast<float>(in.u16()) / 1000.0f;
        }
        if (!in.ok) return;
        if (!good || p.track >= 0x40) continue;
        const auto it = std::find_if(g_far_puffs.begin(), g_far_puffs.end(), [&](const FarPuff& f) { return f.pc == pc && f.is.serial == p.serial; });
        if (it != g_far_puffs.end()) {
            it->quiet = 0;
            if ((how & 16) != 0) {
                puff_stop(rdram, ctx, *it);
                it->gen = 0;  // (still told a few times: not made again)
            } else if (it->gen != 0 && it->is.placed == p.placed && puff_lives(rdram, it->gen, it->number)) {
                it->is = p;
                puff_put(rdram, *it);
                if ((how & 32) != 0 && std::exchange(it->over, true) == false && half(rdram, it->gen + kPuffLeft) != 1) half(rdram, it->gen + kPuffLeft) = 1;  // (no more of them; those about go as they do)
            }
            continue;
        }
        if ((how & 16) != 0 || g_far_puffs.size() >= kPuffsShown || g_effect == nullptr || g_puff_make == nullptr) continue;
        FarPuff f;
        f.is = p, f.pc = pc;
        if (half(rdram, kParticles) <= kParticlesMost && free_nodes(rdram, kPuffsFree) > kPuffsKept && free_nodes(rdram, kPlacesFree) > kPuffsKept) {
            g_puff_ours = true;
            f.gen = static_cast<uint32_t>(p.placed ? call(rdram, ctx, g_effect, p.track & 7, p.track >> 3, p.kind) : call(rdram, ctx, g_puff_make, p.track, p.kind));
            g_puff_ours = false;
            if (!halberd::game_ram(f.gen)) f.gen = 0;
        }
        if (f.gen != 0) {
            f.number = half(rdram, f.gen + kPuffNumber);
            puff_put(rdram, f);
        }
        g_far_puffs.push_back(f);
        if (g_trace) {
            fprintf(stdout, "[halberd] co-op trace: puffs: PC %d's player %d has %X/%X%s\n", pc + 1, p.pad + 1, p.track, p.kind, f.gen != 0 ? "" : ", no room");
            fflush(stdout);
        }
    }
}

// Once an update (shows_frame). `on`: in a room, playing; `fresh`: another room (the game let go of all of the one before).
void puffs_frame(uint8_t* rdram, const recomp_context* ctx, bool on, bool fresh) {
    static uint32_t updates = 0;
    if (!on || fresh) {
        if (!on && word(rdram, kGObjOf) != 0) {
            for (const FarPuff& f : g_far_puffs) puff_stop(rdram, ctx, f);
        }
        g_far_puffs.clear();
        g_own_puffs.clear();
        if (!on) return;
    }
    std::erase_if(g_far_puffs, [&](FarPuff& f) {
        if (++f.quiet < kPuffForgotten && halberd::visitors::in_my_room(f.pc)) return false;
        puff_stop(rdram, ctx, f);
        return true;
    });
    puffs_read(rdram, ctx);
    if (g_others.empty()) g_own_puffs.clear();
    else if (++updates % 2 == 0) say_puffs();
}
