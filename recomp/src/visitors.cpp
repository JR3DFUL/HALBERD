// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online with a game of one's own on each PC. Everyone goes
// where they like (or stays with the others: go_along), with up to four Kirbys
// of their own (Co-Op). Where they meet, in one room of a level, they see each other's.
// Enemies, bosses and what lies about are each game's own, and nobody can
// touch another PC's Kirbys.
//
// Each PC tells the others where it is, five times a second, and while others
// are there too, thirty times a second the pose of each of its Kirbys
// (kirby_draw.cpp: read_pose, draw_visitor). Their colours go along now and then.
// A packet that is lost is only a pose less.
//
// What must arrive (a hit, a thing taken: tell) has a number and is sent again
// until every PC that is there said it has it (`got`, with where it is).

#include "visitors.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <utility>

#include "halberd.hpp"
#include "kirby_draw.hpp"
#include "kirby_looks.hpp"
#include "online.hpp"

extern "C" int halberd_test_warp_world(uint8_t* rdram);  // test_aids.cpp
extern "C" int halberd_test_warp_level(uint8_t* rdram);

namespace halberd::visitors {
namespace {

using kirby_draw::Pose;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kGameState = 0x800BE4F0, kWorld = 0x800BE500, kLevel = 0x800BE504, kRoom = 0x800BE508;
constexpr uint32_t kChosenWorld = 0x800D6B98, kChosenLevel = 0x800D6B9C, kChosenBack = 0x800D6B78;
constexpr uint32_t kLevelResult = 0x800BE4F8;  // 1 while it goes on, 2 through a door, 0 left
constexpr uint32_t kEntrance = 0x800BE50C;
constexpr uint32_t kRoomKind = 0x801290D8;  // -> +0x16: 3, the goal's game (co-op's goal_room)
constexpr uint32_t kFinished = 3, kBossBeaten = 4, kGameBeaten = 7;  // (kLevelResult)
// Where a level goes on: how (2: all of these), world, level, room, entrance.
constexpr uint32_t kNextHow = 0x800BE4FC, kNextWorld = 0x800BE52C, kNextLevel = 0x800BE530, kNextRoom = 0x800BE534, kNextEntrance = 0x800BE538;
constexpr uint32_t kFade = 0x800D6B24;         // there is one
constexpr uint32_t kPlanets = 11, kStages = 12, kInLevel = 15;
constexpr uint32_t kBattles = 33;  // Boss Battles: each PC goes there by itself, and who is at the same boss is seen
constexpr int kPcs = online::kSeats, kPads = online::kPeople;

uint32_t& word(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<uint32_t*>(rdram + (a - 0x80000000u)); }

struct Place {
    uint8_t state = 0, world = 0, level = 0;
    uint16_t room = 0;
    uint8_t entrance = 0;  // the way they came in (the same place all the same)
    bool operator==(const Place& o) const { return state == o.state && world == o.world && level == o.level && room == o.room; }
};
Place place(uint8_t* rdram) {
    Place p;
    p.state = static_cast<uint8_t>(word(rdram, kGameState));
    p.world = static_cast<uint8_t>(word(rdram, p.state == kStages ? kChosenWorld : kWorld));
    p.level = static_cast<uint8_t>(word(rdram, kLevel));
    p.room = static_cast<uint16_t>(word(rdram, kRoom));
    p.entrance = static_cast<uint8_t>(word(rdram, kEntrance));
    return p;
}

struct Kirby {
    Pose before, now;
    Clock::time_point at{};     // `now` came
    float every = 1.0f / 30.0f;  // seconds between two
    uint32_t number = 0;
    KirbyLook look;
    bool looks = false;
    Info info{};
    bool hidden = false, moved = false;  // (hide, place_at)
    bool form = false;                   // shown as an object of its own (in_form)
    float to[3] = {};
};
// A level somebody finished: the how-many-eth of that PC's, and how.
struct Finish {
    uint8_t number = 0, result = 0, world = 0, level = 0;
};
struct Pc {
    Place place;
    bool door = false;  // it came there through a door by itself
    bool goal = false;  // it is the goal's room
    Finish finish;
    Place seen;         // the host: where it was when last looked at (lead_on)
    Clock::time_point heard{};
    std::array<Kirby, kPads> kirbys;
    uint32_t next = 0;  // the number of its next message (0: none came yet)
    uint32_t got = 0;   // it has this PC's up to there
    uint32_t where = 0; // the number of its last kWhere
    uint32_t run = 0, run_before = 0;  // which start of its HALBERD
    uint32_t luck = 0;                 // battle_luck of its run of Boss Battles
    std::vector<uint8_t> progress;  // what its save has (share_progress)
};
std::mutex g_mutex;
std::array<Pc, kPcs> g_pcs;
Place g_own;
uint32_t g_luck = 0;  // of this PC's run of Boss Battles
uint8_t g_runs = 0;   // how many of them there were, of any PC
Clock::time_point g_room_since{};  // when this PC came to g_own
bool g_there = false;  // this PC's Kirbys are in a level
std::atomic<bool> g_here{false};
// The room all have to be in. The host says which: where the first of those in it
// goes next (Share::Room), or the goal's, once somebody is there (Share::Stage).
Place g_target;
bool g_target_on = false;
Finish g_finish;        // this PC's last
bool g_finishing = false;  // another PC finished this level: it ends here too, at g_finish_at
Clock::time_point g_finish_at{};
uint8_t g_finish_as = 0;
bool g_done_on = false;  // g_done: finished here, but the host is still in it
Place g_done;

// What this PC tells (each with its number), and what came.
struct Told {
    uint32_t number;
    std::vector<uint8_t> data;
};
std::deque<Told> g_told;
uint32_t g_told_number = 1;
struct Heard {
    Place at;  // where it was said
    Message message;
    Clock::time_point came = Clock::now();
};
std::deque<Heard> g_heard;
// The host's changes to mods and cheats, by what they change: told again and
// again, the newest counts. A guest's: how new what it has is, and what to do.
struct Change {
    uint32_t number;
    std::string line;
};
std::map<std::string, Change> g_changes;
uint32_t g_change_number = 0;
std::deque<std::string> g_to_apply;
InfoOf* g_info = nullptr;
void (*g_before_draw)(uint8_t*) = nullptr;
// Which visitor (its model and colors) another PC's Kirby is: pc * kPads + pad, -1 free.
std::array<int, kKirbyVisitors> g_visitors = [] {
    std::array<int, kKirbyVisitors> a;
    a.fill(-1);
    return a;
}();

double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// ---------------------------------------------------------------- packets: what it is, where, and more

enum Kind : uint8_t { kWhere, kPose, kLook, kPost, kTell, kChange, kProgress };
constexpr size_t kPlaceBytes = 6;  // with the kind

struct Out {
    std::vector<uint8_t> data;
    Out(Kind kind, const Place& p) {
        u8(kind), u8(p.state), u8(p.world), u8(p.level), u16(p.room);
    }
    void u8(uint32_t v) { data.push_back(static_cast<uint8_t>(v)); }
    void u16(uint32_t v) { u8(v >> 8), u8(v); }
    void u32(uint32_t v) { u16(v >> 16), u16(v); }
    void real(float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        u32(bits);
    }
    void fixed(float v, float by) { u16(static_cast<uint16_t>(static_cast<int16_t>(std::clamp(std::lround(v * by), -32767l, 32767l)))); }
};
struct In {
    const uint8_t* at;
    size_t left;
    bool ok = true;
    uint32_t u8() {
        if (left == 0) return ok = false, 0;
        left--;
        return *at++;
    }
    uint32_t u16() { const uint32_t a = u8(); return a << 8 | u8(); }
    uint32_t u32() { const uint32_t a = u16(); return a << 16 | u16(); }
    float real() {
        const uint32_t bits = u32();
        float v;
        std::memcpy(&v, &bits, 4);
        if (!std::isfinite(v) || std::fabs(v) > 1e6f) return ok = false, 0.0f;
        return v;
    }
    float fixed(float by) { return static_cast<float>(static_cast<int16_t>(u16())) / by; }
};

constexpr float kPi = 3.14159265f, kPosBy = 16.0f, kAngleBy = 10000.0f, kScaleBy = 1024.0f;

void write_pose(Out& o, const Pose& p) {
    o.u32(p.model);
    o.u8(p.shown ? 1 : 0);
    o.u8(static_cast<uint32_t>(p.count));
    o.u16(p.face[0]), o.u16(p.face[1]);
    o.real(p.palette);
    for (const uint8_t v : p.light) o.u8(v);
    for (int i = 0; i < p.count; i++) {
        const Pose::Part& q = p.part[i];
        for (const float v : q.pos) i == 0 ? o.real(v) : o.fixed(v, kPosBy);  // (the first: in the level)
        for (const float v : q.angle) o.fixed(std::remainder(v, 2.0f * kPi), kAngleBy);
        const bool scaled = q.scale[0] != 1.0f || q.scale[1] != 1.0f || q.scale[2] != 1.0f;
        o.u16(q.list == kirby_draw::kSameList ? 1u : q.list);  // (lists are at multiples of 8)
        o.u8((q.flags & 0x7Fu) | (scaled ? 0x80u : 0u));
        for (int k = 0; scaled && k < 3; k++) o.fixed(q.scale[k], kScaleBy);
    }
}
bool read(In& in, Pose& p) {
    p.model = in.u32();
    p.shown = in.u8() != 0;
    p.count = static_cast<int>(in.u8());
    p.face[0] = static_cast<uint16_t>(in.u16()), p.face[1] = static_cast<uint16_t>(in.u16());
    p.palette = in.real();
    for (uint8_t& v : p.light) v = static_cast<uint8_t>(in.u8());
    if (p.count < 1 || p.count > kirby_draw::kPoseParts) return false;
    for (int i = 0; i < p.count; i++) {
        Pose::Part& q = p.part[i];
        for (float& v : q.pos) v = i == 0 ? in.real() : in.fixed(kPosBy);
        for (float& v : q.angle) v = in.fixed(kAngleBy);
        q.list = static_cast<uint16_t>(in.u16());
        if (q.list == 1) q.list = kirby_draw::kSameList;
        const uint32_t flags = in.u8();
        q.flags = static_cast<uint8_t>(flags & 0x7F);
        for (float& v : q.scale) v = (flags & 0x80) != 0 ? in.fixed(kScaleBy) : 1.0f;
        // (Drawn as it is: only what a model of this size can have.)
        if (q.list != kirby_draw::kSameList && (q.list & 7) != 0) return false;
    }
    p.face[0] &= 0xFF, p.face[1] &= 0xFF;
    return in.ok && std::fabs(p.palette) < 256.0f;
}

// Between two poses: the parts' places and sizes on a line, turns the short way.
Pose between(const Pose& a, const Pose& b, float t) {
    Pose p = b;
    if (a.count != b.count || a.model != b.model) return p;
    float apart = 0.0f;
    for (int k = 0; k < 3; k++) apart = std::max(apart, std::fabs(a.part[0].pos[k] - b.part[0].pos[k]));
    if (apart > 400.0f) return p;  // (it went there at once)
    for (int i = 0; i < p.count; i++) {
        for (int k = 0; k < 3; k++) {
            const Pose::Part &x = a.part[i], &y = b.part[i];
            p.part[i].pos[k] = x.pos[k] + (y.pos[k] - x.pos[k]) * t;
            p.part[i].scale[k] = x.scale[k] + (y.scale[k] - x.scale[k]) * t;
            p.part[i].angle[k] = x.angle[k] + std::remainder(y.angle[k] - x.angle[k], 2.0f * kPi) * t;
        }
    }
    return p;
}

bool same_level(const Place& a, const Place& b) { return a.world == b.world && a.level == b.level; }
bool same_room(const Place& a, const Place& b) {
    return (a.state == kInLevel || a.state == kBattles) && a == b;
}

// ---------------------------------------------------------------- to where the others are

recomp_func_t* g_rect_colour = nullptr;  // utilSetRectColorFullScreen(r, g, b)
recomp_func_t* g_save_file = nullptr;  // func_800B9C50(file): the game's variables into the file, as after a level
recomp_func_t* g_spawn_rect = nullptr;   // utilSpawnRect(alpha, rate, end): 2, the scene is over once it is dark

void end_scene(uint8_t* rdram, const recomp_context* ctx) {
    if (g_rect_colour == nullptr || g_spawn_rect == nullptr || word(rdram, kFade) != 0) return;
    recomp_context c = *ctx;
    c.r4 = c.r5 = c.r6 = 0;
    g_rect_colour(rdram, &c);
    c = *ctx;
    c.r4 = 0, c.r5 = 0x20, c.r6 = 2;
    g_spawn_rect(rdram, &c);
}

// The select screen that is open: its scene runs, not only its state is set
// (before the first one the game still plays the intro in that state).
uint32_t g_select = 0;
bool g_pulled = false;  // this PC's way into the next room is go_along's

bool one_stage() {
    const online::Share share = online::session_share();
    return share == online::Share::Room || share == online::Share::Stage;
}

// Whether the game has such a place (D_800D1F98: by world and level the level's
// rooms, 0x24 bytes each, the last one's first word 0). It came from another PC.
bool place_there(uint8_t* rdram, const Place& p) {
    constexpr uint32_t kLevels = 0x800D1F98, kLevelsOfWorld = 12, kRoomBytes = 0x24;
    if (p.world > 6 || p.level >= kLevelsOfWorld) return false;
    const uint32_t rooms = word(rdram, kLevels + 4 * (p.world * kLevelsOfWorld + (p.state == kInLevel ? p.level : 0u)));
    if (!game_ram(rooms)) return false;
    for (uint32_t i = 0; p.state == kInLevel && i <= p.room; i++) {
        if (!game_ram(rooms + kRoomBytes * i) || word(rdram, rooms + kRoomBytes * i) == 0) return false;
    }
    return true;
}

// Where this PC has to be: the room all are in (exact), or the host's place.
bool host_place(uint8_t* rdram, Place& p, bool& exact) {
    exact = false;
    if (!one_stage() && online::session_share() != online::Share::Planet) return false;
    const bool host = online::session_me() == 0;
    std::lock_guard lock(g_mutex);
    if (!host && since(g_pcs[0].heard) > 3.0) return false;
    if (g_done_on && !host) {  // (not back into what is finished)
        if (g_pcs[0].place.state == kInLevel && same_level(g_pcs[0].place, g_done)) return false;
        g_done_on = false;
    }
    if (one_stage() && g_target_on) {
        p = g_target;
        exact = true;
        return place_there(rdram, p);
    }
    if (host) return false;
    p = g_pcs[0].place;
    return (p.state == kStages || p.state == kInLevel) && place_there(rdram, p);
}

// The host: which room it is. True if it is another one now.
bool lead_on(const Place& own, bool own_door, bool own_goal) {
    static Place before;
    const online::Share share = online::session_share();
    const bool rooms = share == online::Share::Room;
    std::lock_guard lock(g_mutex);
    if (static online::Share last = share; std::exchange(last, share) != share) g_target_on = false;  // (the host changed the bounds)
    const Place old = g_target;
    const bool was_on = g_target_on;
    if (own.state != kInLevel || !one_stage()) {
        g_target_on = false;
    } else if (!rooms) {  // the first in the goal's room
        if (g_target_on && !same_level(own, g_target)) g_target_on = false;
        if (!g_target_on && own_goal) g_target = own, g_target_on = true;
        for (int pc = 1; pc < kPcs && !g_target_on; pc++) {
            const Pc& o = g_pcs[pc];
            if (o.goal && since(o.heard) < 3.0 && o.place.state == kInLevel && same_level(o.place, own)) g_target = o.place, g_target_on = true;
        }
    } else if (!g_target_on || !same_level(own, g_target) || (own_door && !(own == before) && same_room(before, g_target))) {
        g_target = own;
        g_target_on = true;
    }
    before = own;
    for (int pc = 1; pc < kPcs; pc++) {
        Pc& o = g_pcs[pc];
        if (o.place == o.seen) continue;
        if (rooms && g_target_on && o.door && same_room(o.seen, g_target) && o.place.state == kInLevel && same_level(o.place, g_target)) g_target = o.place;
        o.seen = o.place;
    }
    return was_on != g_target_on || !(old == g_target);
}

// Another PC finished the level this one is in (Share::Room, Share::Stage): it
// ends here too, as finished. Who is at the goal's game may play it out first.
void finish_along(uint8_t* rdram, const recomp_context* ctx, const Place& own, bool goal) {
    if (!g_finishing) return;
    if (own.state != kInLevel) {
        g_finishing = false;
        return;
    }
    if ((goal && Clock::now() < g_finish_at) || word(rdram, kLevelResult) != 1 || word(rdram, kFade) != 0) return;
    fprintf(stdout, "[halberd] online: finished with the others\n");
    fflush(stdout);
    word(rdram, kLevelResult) = g_finish_as;
    end_scene(rdram, ctx);
}

void go_along(uint8_t* rdram, const recomp_context* ctx, const Place& own, bool own_door) {
    static int wait = 0;
    static int away = 0;
    if (wait > 0) wait--;
    // On the way through a door, but the room does not go dark: it is made to.
    static int stands = 0;
    stands = own.state == kInLevel && word(rdram, kLevelResult) == 2 && word(rdram, kFade) == 0 ? stands + 1 : 0;
    if (stands > 60) stands = 0, end_scene(rdram, ctx);
    if (own.state != g_select) g_select = 0;
    Place host;
    bool exact;
    if (!host_place(rdram, host, exact) || g_finishing) {
        away = 0;
        return;
    }
    const bool stage = one_stage();
    const bool other_world = own.world != host.world;
    const bool other = other_world || (stage && (host.state != kInLevel || own.level != host.level));
    if (own.state == kInLevel) {
        const bool other_room = exact && !other && own.room != host.room;
        away = other || other_room ? away + 1 : 0;
        // (Half a second: the host may only be on the way through. Longer for the
        // one who went ahead: the host has yet to say that all go there.)
        if (away < (other_room && own_door ? 120 : 30) || wait > 0 || word(rdram, kLevelResult) != 1 || word(rdram, kFade) != 0) return;
        fprintf(stdout, "[halberd] online: on to where the others are (%d-%d, room %d)\n", host.world + 1, host.level + 1, host.room);
        fflush(stdout);
        wait = 120;
        if (other_room) {  // (as a door does)
            word(rdram, kNextHow) = 2;
            word(rdram, kNextWorld) = host.world;
            word(rdram, kNextLevel) = host.level;
            word(rdram, kNextRoom) = host.room;
            word(rdram, kNextEntrance) = host.entrance;
            word(rdram, kLevelResult) = 2;
            g_pulled = true;
            end_scene(rdram, ctx);  // (the game's own fade waits while it is paused)
            return;
        }
        word(rdram, kLevelResult) = 0;
        end_scene(rdram, ctx);
        return;
    }
    away = 0;
    if (g_select != own.state) return;
    if (own.state == kStages && other_world) {
        word(rdram, kChosenBack) = 1;
    } else if (own.state == kStages && stage && host.state == kInLevel) {
        word(rdram, kChosenBack) = 0;
        word(rdram, kChosenLevel) = host.level;
    } else if (own.state == kPlanets) {
        word(rdram, kChosenBack) = 0;
        word(rdram, kChosenWorld) = host.world;
        word(rdram, kChosenLevel) = 0;
    } else {
        return;
    }
    if (wait == 0) {
        end_scene(rdram, ctx);
        wait = 120;
    }
}

} // namespace

void bind(recomp_func_t* rect_colour, recomp_func_t* spawn_rect, recomp_func_t* save_file) {
    g_save_file = save_file;
    g_rect_colour = rect_colour;
    g_spawn_rect = spawn_rect;
}

int pick_world(uint8_t* rdram) {
    g_select = 0;
    if (halberd_test_warp_world(rdram) != 0) return 1;
    g_select = kPlanets;
    Place host;
    bool exact;
    if (online::session_me() == 0 || !host_place(rdram, host, exact)) return 0;  // (the host picks)
    word(rdram, kChosenWorld) = host.world;
    word(rdram, kChosenLevel) = 0;
    word(rdram, kChosenBack) = 0;
    return 1;
}
int pick_level(uint8_t* rdram) {
    g_select = 0;
    if (halberd_test_warp_level(rdram) != 0) return 1;
    g_select = kStages;
    Place host;
    bool exact;
    if (online::session_me() == 0 || !host_place(rdram, host, exact)) return 0;  // (the host picks)
    if (word(rdram, kChosenWorld) != host.world) {
        word(rdram, kChosenBack) = 1;
        return 1;
    }
    if (!one_stage() || host.state != kInLevel) return 0;
    word(rdram, kChosenLevel) = host.level;
    word(rdram, kChosenBack) = 0;
    return 1;
}

// The host's changes: those since `newer`, or some of all of them in turn.
void send_changes(uint32_t newer) {
    static std::string last;  // (sent, of those in turn)
    std::unique_lock lock(g_mutex);
    if (g_changes.empty()) return;
    Out o(kChange, g_own);
    const auto add = [&](const Change& c) {
        if (o.data.size() + c.line.size() + 5 > 1150) return false;
        o.u32(c.number), o.u8(static_cast<uint32_t>(c.line.size()));
        o.data.insert(o.data.end(), c.line.begin(), c.line.end());
        return true;
    };
    if (newer != 0) {
        for (const auto& [what, c] : g_changes) {
            if (c.number >= newer && !add(c)) break;
        }
    } else {
        auto it = g_changes.upper_bound(last);
        for (size_t n = 0; n < g_changes.size(); n++, ++it) {
            if (it == g_changes.end()) it = g_changes.begin();
            if (!add(it->second)) break;
            last = it->first;
        }
    }
    lock.unlock();
    online::visit_send(o.data);
}

// The messages not everyone has yet, again until they do: for each PC from the
// first one it lacks (one that is behind does not keep the others waiting).
void send_told(const Place& own, uint32_t updates) {
    static uint32_t sent = 0, at = 0;
    std::vector<Out> all_out;
    {
        std::lock_guard lock(g_mutex);
        std::set<uint32_t> starts;
        uint32_t all = g_told_number;
        for (int pc = 0; pc < kPcs; pc++) {
            if (pc == online::session_me() || since(g_pcs[pc].heard) > 65.0) continue;  // (online.cpp waits as long)
            const uint32_t got = std::max(g_pcs[pc].got, 1u);
            all = std::min(all, got);
            if (got < g_told_number) starts.insert(got);
        }
        while (!g_told.empty() && (g_told.front().number < all || g_told.size() > 400)) g_told.pop_front();
        if (g_told.empty() || (sent == g_told_number && updates - at < 6)) return;
        sent = g_told_number;
        at = updates;
        const uint32_t oldest = g_told.front().number;
        std::set<uint32_t> from;
        for (const uint32_t v : starts) from.insert(std::max(v, oldest));
        for (const uint32_t first : from) {
            Out& o = all_out.emplace_back(kTell, own);
            o.u32(oldest), o.u32(first);
            const size_t count_at = o.data.size();
            uint32_t n = 0;
            o.u8(0);
            for (const Told& t : g_told) {
                if (t.number < first) continue;
                if (o.data.size() + t.data.size() > 1150 || n == 255) break;
                o.u8(static_cast<uint32_t>(t.data.size()));
                o.data.insert(o.data.end(), t.data.begin(), t.data.end());
                n++;
            }
            o.data[count_at] = static_cast<uint8_t>(n);
        }
    }
    for (const Out& o : all_out) online::visit_send(o.data);
}

const uint32_t g_run = std::random_device{}() | 1;  // which start of HALBERD this is

// Where this PC is, and what it has of the others' messages.
bool g_said_door = false, g_said_goal = false;
void say_where(const Place& own) {
    static uint32_t number = 0;
    Out o(kWhere, own);
    std::unique_lock lock(g_mutex);
    const Place t = g_target;
    const bool on = g_target_on && online::session_me() == 0;
    o.u32(g_run), o.u32(g_told_number), o.u32(++number), o.u32(g_luck), o.u8(g_runs);
    o.u8(own.entrance), o.u8((g_said_door ? 1 : 0) | (g_said_goal ? 2 : 0));
    o.u8(g_finish.number), o.u8(g_finish.result), o.u8(g_finish.world), o.u8(g_finish.level);
    o.u8(on ? 1 : 0), o.u8(t.world), o.u8(t.level), o.u16(t.room), o.u8(t.entrance);
    o.u8(static_cast<uint32_t>(std::count_if(g_pcs.begin(), g_pcs.end(), [](const Pc& p) { return p.next != 0; })));
    for (int pc = 0; pc < kPcs; pc++) {
        if (g_pcs[pc].next != 0) o.u8(static_cast<uint32_t>(pc)), o.u32(g_pcs[pc].run), o.u32(g_pcs[pc].next);
    }
    lock.unlock();
    if (online::Rules rules{}; online::session_me() == 0) {  // (the host's word: its bounds and Co-Op's options)
        o.u8(online::host_rules(rules) ? static_cast<uint32_t>(online::session_share()) : 0xFFu);
        for (const uint16_t v : rules) o.u16(v);
    }
    online::visit_send(o.data);
}

void still_here() {
    static Clock::time_point last{};
    if (!online::own_games() || since(last) < 0.5) return;
    last = Clock::now();
    say_where(g_own);
}

// ---------------------------------------------------------------- the save
//
// What one PC's players get, everyone has, wherever they are: crystals, the
// stages that are open, enemy cards. (Only the host's save is kept.) Each PC
// says what its file holds; what lacks here is added. In one room a crystal
// is counted as it is taken (co-op's things.inc), before this.
// The host can erase a file and start it again: from then on that file has
// another age, only what is of the same age is added, and a guest's takes the
// host's place as it is.

constexpr uint32_t kFile = 0x800D6B88, kOpenWorld = 0x800D6B90, kOpenLevel = 0x800D6B94;  // (from 1; the last one open)
constexpr uint32_t kFlags = 0x800D6BC0, kFlagCount = 8, kShards = 0x800D6BC8, kShardCount = 24;  // u8 each (a bit each of a stage's three)
constexpr uint32_t kCards = 0x800D6C10, kCardCount = 88;                                          // u8 each, 2 bits
constexpr size_t kProgressBytes = 3 +  // the file and its age (kAgeAt), the last open stage
                                   kFlagCount + kShardCount + kCardCount / 4;

constexpr uint32_t kAgeAt = 2;
std::array<uint8_t, 3> g_ages{};                       // of the files here
std::array<std::vector<uint8_t>, 3> g_host_progress;  // the host's, by file

uint8_t& byte(uint8_t* rdram, uint32_t a) { return rdram[(a - 0x80000000u) ^ 3]; }

void share_progress(uint8_t* rdram, const recomp_context* ctx, const Place& own, uint32_t updates) {
    static std::vector<uint8_t> said, lacked;
    static Clock::time_point lacked_since{};
    const int32_t file = static_cast<int32_t>(word(rdram, kFile));
    if (file < 0 || file > 2 || (own.state != kPlanets && own.state != kStages && own.state != kInLevel) || updates % 10 != 0) return;
    std::vector<uint8_t> mine = {static_cast<uint8_t>(file | g_ages[file] << kAgeAt), static_cast<uint8_t>(word(rdram, kOpenWorld)), static_cast<uint8_t>(word(rdram, kOpenLevel))};
    for (uint32_t i = 0; i < kFlagCount; i++) mine.push_back((i == 5 || i == 6) && mine[1] >= 6 ? byte(rdram, kFlags + i) & 1 : 0);  // (saveVerify works out the others)
    for (uint32_t i = 0; i < kShardCount; i++) mine.push_back(i == 3 || i == 23 ? 0 : byte(rdram, kShards + i) & 7);  // (no such stages)
    for (uint32_t i = 0; i < kCardCount; i += 4) {
        uint32_t v = 0;
        for (uint32_t k = 0; k < 4; k++) v |= (byte(rdram, kCards + i + k) & 3u) << (2 * k);
        mine.push_back(static_cast<uint8_t>(v));
    }
    if (online::session_me() == 0) {  // less than there was: erased, and begun again
        static std::array<std::vector<uint8_t>, 3> had;
        static std::vector<uint8_t> last;
        static int same = 0;
        same = mine == last ? same + 1 : 0;  // (for a moment another file's are still there)
        last = mine;
        if (same >= 3) {
            std::vector<uint8_t>& was = had[file];
            bool less = false;
            if (!was.empty()) {
                less = mine[1] < was[1] || (mine[1] == was[1] && mine[2] < was[2]);
                for (size_t i = 3 + kFlagCount; i < 3 + kFlagCount + kShardCount; i++) less = less || (was[i] & ~mine[i]) != 0;
            }
            if (less && g_ages[file] < 63) {
                mine[0] = static_cast<uint8_t>(file | ++g_ages[file] << kAgeAt);
                fprintf(stdout, "[halberd] online: file %d was begun again\n", file + 1);
                fflush(stdout);
            }
            was = mine;
        }
    }
    if (mine != said || updates % 120 == 0) {
        said = mine;
        Out o(kProgress, own);
        o.data.insert(o.data.end(), mine.begin(), mine.end());
        online::visit_send(o.data);
    }
    std::vector<uint8_t> all = mine;
    bool anew = false;
    {
        std::lock_guard lock(g_mutex);
        if (const std::vector<uint8_t>& host = g_host_progress[file]; !host.empty() && host[0] >> kAgeAt > g_ages[file]) all = host, anew = true;
        for (const Pc& pc : g_pcs) {
            if (pc.progress.size() != kProgressBytes || pc.progress[0] != all[0]) continue;  // (another file's, or of before it was erased)
            const std::vector<uint8_t>& p = pc.progress;
            if (p[1] > all[1] || (p[1] == all[1] && p[2] > all[2])) all[1] = p[1], all[2] = p[2];
            for (size_t i = 3; i < all.size(); i++) all[i] |= p[i] & (i < 3 + kFlagCount ? 1 : i < 3 + kFlagCount + kShardCount ? 7 : 0xFF);
        }
    }
    // (Who plays the stage that opens the next one opens it at its end, as the game does.)
    if (!anew && own.state == kInLevel && own.world + 1 == mine[1] && own.level + 1 == mine[2]) {
        all[1] = mine[1], all[2] = mine[2];
        all[3 + 5] = mine[3 + 5], all[3 + 6] = mine[3 + 6];
    }
    if (all == mine) return lacked.clear();
    if (all != lacked) {
        lacked = all;
        lacked_since = Clock::now();
        return;
    }
    if (since(lacked_since) < 3.0 || word(rdram, kFade) != 0 || (own.state == kInLevel && word(rdram, kLevelResult) != 1) || g_save_file == nullptr) return;
    lacked.clear();
    if (all[1] < 1 || all[1] > 8 || all[2] < 1 || all[2] > 8) return;
    word(rdram, kOpenWorld) = all[1], word(rdram, kOpenLevel) = all[2];
    for (uint32_t i = 0; i < kFlagCount; i++) byte(rdram, kFlags + i) = (anew ? 0 : byte(rdram, kFlags + i)) | all[3 + i];
    for (uint32_t i = 0; i < kShardCount; i++) byte(rdram, kShards + i) = (anew ? 0 : byte(rdram, kShards + i)) | all[3 + kFlagCount + i];
    for (uint32_t i = 0; i < kCardCount; i++) byte(rdram, kCards + i) = all[3 + kFlagCount + kShardCount + i / 4] >> (2 * (i % 4)) & 3;
    recomp_context c = *ctx;
    c.r4 = static_cast<gpr>(file);
    g_save_file(rdram, &c);
    g_ages[file] = all[0] >> kAgeAt;
    fprintf(stdout, "[halberd] online: what the others got is in the save (open: %d-%d)", all[1], all[2]);
    for (size_t i = 3; i < all.size(); i++) {
        if (all[i] != mine[i]) fprintf(stdout, " %zu:%X>%X", i - 3, mine[i], all[i]);
    }
    fprintf(stdout, "\n");
    fflush(stdout);
}

void frame(uint8_t* rdram, recomp_context* ctx) {
    if (!online::own_games()) return;
    static uint32_t updates = 0, number = 0;
    static Place last;
    static uint32_t looks = 0;
    updates++;
    for (;;) {
        std::unique_lock lock(g_mutex);
        if (g_to_apply.empty()) break;
        const std::string line = std::move(g_to_apply.front());
        g_to_apply.pop_front();
        lock.unlock();
        add_on_apply(line);
    }
    if (online::session_me() == 0 && updates % 60 == 0) send_changes(0);
    Place own = place(rdram);
    // On the way through a door for longer than one takes: the story's scene
    // before a fight plays. The others hear where it goes, and come along now.
    static int in_door = 0;
    static bool early = false;
    in_door = own.state == kInLevel && word(rdram, kLevelResult) == 2 && word(rdram, kNextHow) == 2 ? in_door + 1 : 0;
    if (in_door > 75) {
        Place next = own;
        next.room = static_cast<uint16_t>(word(rdram, kNextRoom)), next.entrance = static_cast<uint8_t>(word(rdram, kNextEntrance));
        if (place_there(rdram, next)) own = next, early = true;
    }
    const bool in_level = (own.state == kInLevel || own.state == kBattles) && word(rdram, kLevelResult) == 1;
    bool others = false;
    {
        std::lock_guard lock(g_mutex);
        g_own = own;
        g_there = in_level;
        for (int pc = 0; pc < kPcs && in_level; pc++) others = others || (pc != online::session_me() && since(g_pcs[pc].heard) < 2.0 && same_room(own, g_pcs[pc].place));
    }
    g_here = others;
    // How this PC came to where it is.
    static uint32_t result = 1;
    static bool door = false;
    const bool moved = own != last;
    if (moved) {
        {
            std::lock_guard lock(g_mutex);
            g_room_since = Clock::now();
        }
        const bool pulled = std::exchange(g_pulled, false);
        door = result == 2 && last.state == kInLevel && !pulled;
        result = 1;
    }
    if (const uint32_t now = word(rdram, kLevelResult); own.state == kInLevel && now != 1) result = now;
    if (early && in_door == 0) result = 1, early = false;  // (there; it had moved already)
    const uint32_t kind = word(rdram, kRoomKind);
    const bool goal = in_level && game_ram(kind) && game_ram(kind + 0x17) && *reinterpret_cast<uint16_t*>(rdram + ((kind + 0x16 - 0x80000000u) ^ 2)) == 3;
    // Finished: told to the others, who are in the same level.
    static bool ended = false;
    const uint32_t end = own.state == kInLevel ? word(rdram, kLevelResult) : 1;
    const bool finished = end == kFinished || end == kBossBeaten || end == kGameBeaten;
    {
        std::lock_guard lock(g_mutex);
        if (finished && !ended) {
            // (Not told on if it ends with the others': they know, and may be in it anew.)
            if (!g_finishing) g_finish = {static_cast<uint8_t>(g_finish.number + 1), static_cast<uint8_t>(end), own.world, own.level};
            g_done = own;
            g_done_on = one_stage();
        }
        ended = finished;
    }
    const bool led = online::session_me() == 0 && lead_on(own, door, goal);
    if (moved || led || updates % 12 == 0) {
        g_said_door = door, g_said_goal = goal;
        say_where(own);
    }
    send_told(own, updates);
    share_progress(rdram, ctx, own, updates);
    last = own;
    {
        std::lock_guard lock(g_mutex);
        finish_along(rdram, ctx, own, goal);
    }
    go_along(rdram, ctx, own, door);
    uint32_t slots[kPads] = {0};
    int players[kPads] = {0};
    if (looks != kirby_looks_generation() || updates % 120 == 0) {
        looks = kirby_looks_generation();
        for (int pad = 0; pad < kPads && looks != 0; pad++) {
            const KirbyLook& l = kirby_look(pad);
            Out o(kLook, own);
            o.u8(static_cast<uint32_t>(pad));
            for (const uint16_t c : l.body) o.u16(c);
            o.u32(l.arms), o.u32(l.feet), o.u8(l.whole_eyes ? 1 : 0);
            online::visit_send(o.data);
        }
    }
    // Who plays here: once in a level those whose Kirbys are there.
    if ((own.state == kInLevel || own.state == kBattles) && updates % 30 == 0) {
        uint32_t pads = 0;
        const int n = kirby_draw::kirbys(rdram, slots, players);
        for (int i = 0; i < n; i++) pads |= players[i] >= 0 && players[i] < kPads ? 1u << players[i] : 0u;
        // (Who is down for now keeps the place.)
        static Clock::time_point seen[kPads]{};
        for (int pad = 0; pad < kPads && in_level && pads != 0; pad++) {
            if ((pads >> pad & 1) != 0) seen[pad] = Clock::now();
            else if (seen[pad] != Clock::time_point{} && since(seen[pad]) < 30.0) pads |= 1u << pad;
        }
        if (in_level && pads != 0) online::local_players(pads);
    }
    // (The more there are, the fewer poses of each a second.)
    int there = 0;
    if (others) {
        std::lock_guard lock(g_mutex);
        for (int pc = 0; pc < kPcs; pc++) there += pc != online::session_me() && same_room(own, g_pcs[pc].place);
    }
    if (!others || updates % (there <= 4 ? 2 : there <= 8 ? 3 : 4) != 0) return;
    number++;
    const int n = kirby_draw::kirbys(rdram, slots, players);
    for (int i = 0; i < n; i++) {
        Pose pose;
        if (players[i] < 0 || players[i] >= kPads || !kirby_draw::read_pose(rdram, slots[i], pose)) continue;
        Out o(kPose, own);
        o.u8(static_cast<uint32_t>(players[i]));
        o.u32(number);
        for (const uint32_t v : g_info != nullptr ? g_info(rdram, slots[i], players[i]) : Info{}) o.u32(v);
        write_pose(o, pose);
        online::visit_send(o.data);
    }
}

// The visitor another PC's Kirby is drawn as: its own as long as it is about. (locked)
int visitor_of(int pc, int pad) {
    const int who = pc * kPads + pad;
    int free = -1;
    for (int i = 0; i < kKirbyVisitors; i++) {
        if (g_visitors[i] == who) return i;
        const bool gone = g_visitors[i] < 0 || since(g_pcs[g_visitors[i] / kPads].kirbys[g_visitors[i] % kPads].at) > 5.0;
        if (gone && free < 0) free = i;
    }
    if (free >= 0) g_visitors[free] = who;
    return free;
}

std::vector<Other> others() {
    std::vector<Other> all;
    std::lock_guard lock(g_mutex);
    const int me = online::session_me();
    for (int pc = 0; pc < kPcs; pc++) {
        if (pc == me || !g_there || !same_room(g_own, g_pcs[pc].place)) continue;
        for (int pad = 0; pad < kPads; pad++) {
            const Kirby& k = g_pcs[pc].kirbys[pad];
            const double age = since(k.at);
            if (k.now.count == 0 || age > 0.7) continue;
            const Pose p = between(k.before, k.now, std::clamp(static_cast<float>(age) / k.every, 0.0f, 1.0f));
            Other o;
            o.pc = pc, o.pad = pad;
            for (int i = 0; i < 3; i++) o.pos[i] = p.part[0].pos[i];
            o.angle = p.part[0].angle[1];
            o.info = k.info;
            all.push_back(o);
        }
    }
    return all;
}
bool in_my_room(int pc) {
    std::lock_guard lock(g_mutex);
    return pc >= 0 && pc < kPcs && g_there && since(g_pcs[pc].heard) < 3.0 && same_room(g_own, g_pcs[pc].place);
}
bool goes_there(int pc) {
    std::lock_guard lock(g_mutex);
    return pc != online::session_me() && pc >= 0 && pc < kPcs && since(g_pcs[pc].heard) < 3.0 && same_room(g_own, g_pcs[pc].place);
}
bool comes_along(int pc) {
    const online::Share share = online::session_share();
    if (share != online::Share::Room && share != online::Share::Stage) return false;
    std::lock_guard lock(g_mutex);
    if (pc == online::session_me() || pc < 0 || pc >= kPcs || since(g_pcs[pc].heard) >= 3.0) return false;
    const Place& there = g_pcs[pc].place;
    if (there.state == kStages || there.state == kPlanets) return share == online::Share::Room || g_own.room == 0;
    if (there.state != kInLevel) return false;
    return share == online::Share::Room ? !same_room(g_own, there) : g_own.room == 0 && !same_level(g_own, there);  // (a stage begins in its first room)
}
int room_owner() {
    std::lock_guard lock(g_mutex);
    const int me = online::session_me();
    for (int pc = 0; pc < me; pc++) {
        if (since(g_pcs[pc].heard) < 3.0 && same_room(g_own, g_pcs[pc].place)) return pc;
    }
    return me;
}
void in_form(int pc, int pad, bool on) {
    std::lock_guard lock(g_mutex);
    if (pc >= 0 && pc < kPcs && pad >= 0 && pad < kPads) g_pcs[pc].kirbys[pad].form = on;
}
int player_of(int pc, int pad) {
    std::lock_guard lock(g_mutex);
    if (pc < 0 || pc >= kPcs || pad < 0 || pad >= kPads) return -1;
    const int visitor = visitor_of(pc, pad);
    if (visitor < 0) return -1;
    if (const Kirby& k = g_pcs[pc].kirbys[pad]; k.looks) kirby_visitor_look(visitor, k.look);
    return kKirbyPlayers + visitor;
}
void hide(int pc, int pad, bool hidden) {
    std::lock_guard lock(g_mutex);
    if (pc >= 0 && pc < kPcs && pad >= 0 && pad < kPads) g_pcs[pc].kirbys[pad].hidden = hidden;
}
void place_at(int pc, int pad, const float* pos) {
    std::lock_guard lock(g_mutex);
    if (pc < 0 || pc >= kPcs || pad < 0 || pad >= kPads) return;
    Kirby& k = g_pcs[pc].kirbys[pad];
    k.moved = pos != nullptr;
    for (int i = 0; i < 3 && pos != nullptr; i++) k.to[i] = pos[i];
}
void set_info(InfoOf* info, void (*before_draw)(uint8_t*)) { g_info = info, g_before_draw = before_draw; }

void post(const std::vector<uint8_t>& data) {
    if (!online::own_games()) return;
    std::unique_lock lock(g_mutex);
    Out o(kPost, g_own);
    lock.unlock();
    o.data.insert(o.data.end(), data.begin(), data.end());
    online::visit_send(o.data);
}
void tell(const std::vector<uint8_t>& data) {
    if (!online::own_games() || data.size() > 250) return;
    std::lock_guard lock(g_mutex);
    Told t{g_told_number++, {}};
    Out o(kTell, g_own);  // (where it was as it was said)
    t.data.assign(o.data.begin() + 1, o.data.end());
    t.data.insert(t.data.end(), data.begin(), data.end());
    if (t.data.size() <= 255) g_told.push_back(std::move(t));
}
void tell_change(const std::string& line) {
    if (!online::own_games() || line.size() > 255) return;
    uint32_t number = 0;
    {
        std::lock_guard lock(g_mutex);
        number = ++g_change_number;
        g_changes[line.substr(0, line.rfind('|'))] = {number, line};
    }
    send_changes(number);
}
bool hear(Message& message) {
    std::lock_guard lock(g_mutex);
    if (g_heard.empty()) return false;
    message = std::move(g_heard.front().message);
    // (Now: it may have come while this room was loaded. What waited longer, on
    // a map or the title, is not for who came into the room only then.)
    message.here = g_there && same_room(g_heard.front().at, g_own) && g_heard.front().came > g_room_since - std::chrono::seconds(3);
    message.world = g_heard.front().at.world, message.level = g_heard.front().at.level;
    g_heard.pop_front();
    return true;
}

bool here() {
    return g_here && online::own_games();
}

void draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* kirby_draw_func) {
    struct One {
        int visitor;
        Pose pose;
    };
    if (g_before_draw != nullptr) g_before_draw(rdram);
    static std::vector<One> all;
    all.clear();
    {
        std::lock_guard lock(g_mutex);
        const int me = online::session_me();
        for (int pc = 0; pc < kPcs; pc++) {
            if (pc == me || !same_room(g_own, g_pcs[pc].place)) continue;
            for (int pad = 0; pad < kPads; pad++) {
                Kirby& k = g_pcs[pc].kirbys[pad];
                const double age = since(k.at);
                if (k.now.count == 0 || age > 0.7 || k.hidden || k.form) continue;
                const int visitor = visitor_of(pc, pad);
                if (visitor < 0) continue;
                if (k.looks) kirby_visitor_look(visitor, k.look);
                all.push_back({visitor, between(k.before, k.now, std::clamp(static_cast<float>(age) / k.every, 0.0f, 1.0f))});
                for (int i = 0; i < 3 && k.moved; i++) all.back().pose.part[0].pos[i] = k.to[i];
            }
        }
    }
    for (const One& o : all) kirby_draw::draw_visitor(rdram, ctx, kirby_draw_func, o.visitor, o.pose);
    static const bool log = std::getenv("HALBERD_VISITORS_LOG") != nullptr;
    if (static size_t told = 0; log && all.size() != told) {
        told = all.size();
        fprintf(stdout, "[halberd] visitors: %zu here\n", told);
        fflush(stdout);
    }
}

void take(int pc, const uint8_t* data, size_t size) {
    if (pc < 0 || pc >= kPcs) return;
    In in{data, size};
    const Kind kind = static_cast<Kind>(in.u8());
    Place p;
    p.state = static_cast<uint8_t>(in.u8()), p.world = static_cast<uint8_t>(in.u8()), p.level = static_cast<uint8_t>(in.u8());
    p.room = static_cast<uint16_t>(in.u16());
    if (!in.ok) return;
    std::lock_guard lock(g_mutex);
    Pc& other = g_pcs[pc];
    if (kind == kWhere) {
        const uint32_t run = in.u32(), told = in.u32(), where = in.u32(), luck = in.u32();
        const uint8_t runs = static_cast<uint8_t>(in.u8());
        if (!in.ok) return;
        if (run != other.run) {  // new here (or its HALBERD was started again): what was told before is not for this one
            if (other.run != 0 && run == other.run_before) return;  // (an old one, late)
            const uint32_t before = other.run;
            other = {};
            other.run = run, other.run_before = before;
            other.next = std::max(told, 1u);
        }
        if (where <= other.where) return;  // (an older one, late)
        p.entrance = static_cast<uint8_t>(in.u8());
        const uint32_t how = in.u8();
        Finish f;
        f.number = static_cast<uint8_t>(in.u8()), f.result = static_cast<uint8_t>(in.u8());
        f.world = static_cast<uint8_t>(in.u8()), f.level = static_cast<uint8_t>(in.u8());
        const bool on = in.u8() != 0;
        Place t;
        t.state = kInLevel;
        t.world = static_cast<uint8_t>(in.u8()), t.level = static_cast<uint8_t>(in.u8());
        t.room = static_cast<uint16_t>(in.u16());
        t.entrance = static_cast<uint8_t>(in.u8());
        uint32_t got = 0;
        for (uint32_t n = in.u8(); n > 0 && in.ok; n--) {
            const uint32_t whose = in.u8(), of_run = in.u32(), next = in.u32();
            if (static_cast<int>(whose) == online::session_me() && of_run == g_run) got = next;  // (not of who had this seat before)
        }
        if (pc == 0 && online::session_me() != 0) {
            const uint32_t share = in.u8();
            online::Rules rules;
            for (uint16_t& v : rules) v = static_cast<uint16_t>(in.u16());
            if (in.ok && share < static_cast<uint32_t>(online::kShares)) online::take_rules(rules, static_cast<online::Share>(share));
        }
        if (!in.ok) return;
        other.where = where;
        other.luck = luck;
        if (static_cast<int8_t>(runs - g_runs) > 0 && other.place.state != kBattles) g_runs = runs;
        other.got = std::max(other.got, got);
        if (pc == 0) g_target = t, g_target_on = on;
        other.door = (how & 1) != 0;
        other.goal = (how & 2) != 0;
        const bool known = other.heard != Clock::time_point{};
        if (known && f.number != other.finish.number && one_stage() && g_own.state == kInLevel && !g_finishing && f.world == g_own.world && f.level == g_own.level &&
            (f.result == kFinished || f.result == kBossBeaten || f.result == kGameBeaten)) {
            g_finishing = true;
            g_finish_at = Clock::now() + std::chrono::seconds(20);
            g_finish_as = f.result;
        }
        other.finish = f;
        if (!(p == other.place)) {
            for (Kirby& k : other.kirbys) k.now = k.before = {}, k.number = 0;
        }
        other.place = p;
        other.heard = Clock::now();
        return;
    }
    if (kind == kProgress) {
        if (in.left != kProgressBytes) return;
        other.progress.assign(in.at, in.at + in.left);
        if (pc == 0 && (in.at[0] & 3) < 3) g_host_progress[in.at[0] & 3] = other.progress;
        return;
    }
    if (kind == kChange) {
        while (pc == 0 && online::session_me() != 0 && in.left > 0) {
            const uint32_t number = in.u32(), n = in.u8();
            if (!in.ok || n > in.left) return;
            std::string line(in.at, in.at + n);
            in.at += n, in.left -= n;
            Change& c = g_changes[line.substr(0, line.rfind('|'))];
            if (number <= c.number) continue;
            c = {number, line};
            g_to_apply.push_back(std::move(line));
        }
        return;
    }
    if (kind == kPost || kind == kTell) {
        if (other.heard == Clock::time_point{}) return;  // (first of all where it is)
        const auto keep = [&](const Place& at, const uint8_t* from, size_t n) {
            Message m;
            m.from = pc;
            m.data.assign(from, from + n);
            while (g_heard.size() > 200 && since(g_heard.front().came) > 30.0) g_heard.pop_front();  // (nobody in a level here)
            g_heard.push_back({at, std::move(m)});
        };
        if (kind == kPost) {
            if (same_room(p, g_own) && g_heard.size() < 500) keep(p, in.at, in.left);
            return;
        }
        if (g_heard.size() >= 2000) return;  // (not heard: it comes again)
        const uint32_t oldest = in.u32();
        uint32_t number = in.u32();
        if (!in.ok) return;
        other.next = std::max(other.next, oldest);  // (the first ones, or some were given up)
        for (uint32_t n = in.u8(); n > 0 && in.ok; n--, number++) {
            const size_t size = in.u8();
            if (!in.ok || size > in.left || size < kPlaceBytes - 1) return;
            In one{in.at, size};
            in.at += size, in.left -= size;
            if (number != other.next) continue;
            other.next++;
            Place at;
            at.state = static_cast<uint8_t>(one.u8()), at.world = static_cast<uint8_t>(one.u8()), at.level = static_cast<uint8_t>(one.u8());
            at.room = static_cast<uint16_t>(one.u16());
            keep(at, one.at, one.left);
        }
        return;
    }
    const uint32_t pad = in.u8();
    if (!in.ok || pad >= kPads) return;
    Kirby& k = other.kirbys[pad];
    if (kind == kPose) {
        const uint32_t number = in.u32();
        Info info;
        for (uint32_t& v : info) v = in.u32();
        Pose pose;
        if (!read(in, pose) || !(p == other.place) || (number <= k.number && k.number - number < 1000)) return;
        const float gap = static_cast<float>(since(k.at));
        if (k.now.count == 0 || gap > 0.3f) k.before = pose, k.every = 1.0f / 30.0f;
        else k.before = k.now, k.every += (std::clamp(gap, 0.01f, 0.15f) - k.every) * 0.2f;
        k.now = pose;
        k.info = info;
        k.number = number;
        k.at = Clock::now();
    } else if (kind == kLook) {
        KirbyLook l;
        for (uint16_t& c : l.body) c = static_cast<uint16_t>(in.u16());
        l.arms = in.u32() & 0xFFFFFF00u, l.feet = in.u32() & 0xFFFFFF00u, l.whole_eyes = in.u8() != 0;
        if (in.ok) k.look = l, k.looks = true;
    }
}

bool wanted(int pc, const uint8_t* data, size_t size) {
    if (pc < 0 || pc >= kPcs || size < kPlaceBytes || (data[0] != kPose && data[0] != kPost)) return true;
    std::lock_guard lock(g_mutex);
    const Place& p = g_pcs[pc].place;
    return p.state == data[1] && p.world == data[2] && p.level == data[3] && p.room == (data[4] << 8 | data[5]);
}

void gone(int pc) {
    if (pc < 0 || pc >= kPcs) return;
    std::lock_guard lock(g_mutex);
    g_pcs[pc] = {};
}

uint32_t battle_luck() {
    std::lock_guard lock(g_mutex);
    g_runs++;
    for (int pc = 0; pc < kPcs; pc++) {
        const Pc& p = g_pcs[pc];
        if (pc != online::session_me() && p.luck != 0 && p.place.state == kBattles && since(p.heard) < 3.0) return g_luck = p.luck;
    }
    uint32_t h = (online::session_seed() ^ g_runs * 0x9E3779B1u) * 0x85EBCA6Bu;
    h ^= h >> 15;
    return g_luck = h | 1u;
}

std::string where(int pc) {
    std::lock_guard lock(g_mutex);
    const Place p = pc == online::session_me() ? g_own : pc >= 0 && pc < kPcs ? g_pcs[pc].place : Place{};
    if (p.state == kBattles) return "Boss Battles";
    if (p.state != kInLevel) return "";
    return p.world == 6 ? "Dark Star" : std::to_string(p.world + 1) + "-" + std::to_string(p.level + 1);
}

} // namespace halberd::visitors
