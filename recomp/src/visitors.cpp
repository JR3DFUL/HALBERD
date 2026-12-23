// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online with a game of one's own on each PC. Everyone goes
// where they like (or where the host is), with up to four Kirbys of their own
// (Co-Op). Where they meet, in one room of a level, they see each other's.
// Enemies, bosses and what lies about are each game's own, and nobody can
// touch another PC's Kirbys.
//
// Each PC tells the others where it is, five times a second, and while others
// are there too, thirty times a second the pose of each of its Kirbys
// (kirby_draw.cpp: read_pose, draw_visitor). Their colours go along now and then.
// A packet that is lost is only a pose less.

#include "visitors.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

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
constexpr uint32_t kLevelResult = 0x800BE4F8;  // 1 while it goes on
constexpr uint32_t kFade = 0x800D6B24;         // there is one
constexpr uint32_t kPlanets = 11, kStages = 12, kInLevel = 15;
constexpr int kPcs = online::kPeople, kPads = 4;

uint32_t& word(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<uint32_t*>(rdram + (a - 0x80000000u)); }

struct Place {
    uint8_t state = 0, world = 0, level = 0;
    uint16_t room = 0;
    bool operator==(const Place&) const = default;
};
Place place(uint8_t* rdram) {
    Place p;
    p.state = static_cast<uint8_t>(word(rdram, kGameState));
    p.world = static_cast<uint8_t>(word(rdram, p.state == kStages ? kChosenWorld : kWorld));
    p.level = static_cast<uint8_t>(word(rdram, kLevel));
    p.room = static_cast<uint16_t>(word(rdram, kRoom));
    return p;
}

struct Kirby {
    Pose before, now;
    Clock::time_point at{};     // `now` came
    float every = 1.0f / 30.0f;  // seconds between two
    uint32_t number = 0;
    KirbyLook look;
    bool looks = false;
};
struct Pc {
    Place place;
    Clock::time_point heard{};
    std::array<Kirby, kPads> kirbys;
};
std::mutex g_mutex;
std::array<Pc, kPcs> g_pcs;
Place g_own;
bool g_there = false;  // this PC's Kirbys are in a level
std::atomic<bool> g_here{false};

double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// ---------------------------------------------------------------- packets: what it is, where, and more

enum Kind : uint8_t { kWhere, kPose, kLook };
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
    for (int i = 0; i < p.count; i++) {
        const Pose::Part& q = p.part[i];
        for (const float v : q.pos) i == 0 ? o.real(v) : o.fixed(v, kPosBy);  // (the first: in the level)
        for (const float v : q.angle) o.fixed(std::remainder(v, 2.0f * kPi), kAngleBy);
        for (const float v : q.scale) o.fixed(v, kScaleBy);
        o.u16(q.list);
        o.u8(q.flags);
    }
}
bool read(In& in, Pose& p) {
    p.model = in.u32();
    p.shown = in.u8() != 0;
    p.count = static_cast<int>(in.u8());
    p.face[0] = static_cast<uint16_t>(in.u16()), p.face[1] = static_cast<uint16_t>(in.u16());
    p.palette = in.real();
    if (p.count < 1 || p.count > kirby_draw::kPoseParts) return false;
    for (int i = 0; i < p.count; i++) {
        Pose::Part& q = p.part[i];
        for (float& v : q.pos) v = i == 0 ? in.real() : in.fixed(kPosBy);
        for (float& v : q.angle) v = in.fixed(kAngleBy);
        for (float& v : q.scale) v = in.fixed(kScaleBy);
        q.list = static_cast<uint16_t>(in.u16());
        q.flags = static_cast<uint8_t>(in.u8());
        // (Drawn as it is: only what a model of this size can have.)
        if (q.list != kirby_draw::kSameList && ((q.list & 7) != 0 || q.list >= kirby_draw::kVisitorModelBytes)) return false;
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

bool same_room(const Place& a, const Place& b) {
    return a.state == kInLevel && a == b;
}

// ---------------------------------------------------------------- to where the host is

recomp_func_t* g_rect_colour = nullptr;  // utilSetRectColorFullScreen(r, g, b)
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

// The host's place, if this PC goes along with it.
bool host_place(Place& p) {
    const online::Share share = online::session_share();
    if (online::session_me() == 0 || (share != online::Share::Level && share != online::Share::World)) return false;
    std::lock_guard lock(g_mutex);
    if (since(g_pcs[0].heard) > 3.0) return false;
    p = g_pcs[0].place;
    return p.state == kStages || p.state == kInLevel;
}

void go_along(uint8_t* rdram, const recomp_context* ctx, const Place& own) {
    static int wait = 0;
    static int away = 0;
    if (wait > 0) wait--;
    Place host;
    if (!host_place(host)) {
        away = 0;
        return;
    }
    const bool level = online::session_share() == online::Share::Level;
    const bool other_world = own.world != host.world;
    const bool other = other_world || (level && (host.state != kInLevel || own.level != host.level));
    if (own.state == kInLevel) {
        // (Half a second: the host may only be on the way through.)
        away = other ? away + 1 : 0;
        if (away < 30 || wait > 0 || word(rdram, kLevelResult) != 1 || word(rdram, kFade) != 0) return;
        fprintf(stdout, "[halberd] online: on to where the host is\n");
        fflush(stdout);
        word(rdram, kLevelResult) = 0;
        end_scene(rdram, ctx);
        wait = 120;
        return;
    }
    away = 0;
    if (own.state == kStages && other_world) {
        word(rdram, kChosenBack) = 1;
    } else if (own.state == kStages && level && host.state == kInLevel) {
        word(rdram, kChosenBack) = 0;
        word(rdram, kChosenLevel) = host.level;
    } else if (own.state == kPlanets) {
        word(rdram, kChosenBack) = 0;
        word(rdram, kChosenWorld) = host.world;
    } else {
        return;
    }
    if (wait == 0) {
        end_scene(rdram, ctx);
        wait = 120;
    }
}

} // namespace

void bind(recomp_func_t* rect_colour, recomp_func_t* spawn_rect) {
    g_rect_colour = rect_colour;
    g_spawn_rect = spawn_rect;
}

int pick_world(uint8_t* rdram) {
    if (halberd_test_warp_world(rdram) != 0) return 1;
    Place host;
    if (!host_place(host)) return 0;
    word(rdram, kChosenWorld) = host.world;
    word(rdram, kChosenLevel) = 0;
    word(rdram, kChosenBack) = 0;
    return 1;
}
int pick_level(uint8_t* rdram) {
    if (halberd_test_warp_level(rdram) != 0) return 1;
    Place host;
    if (!host_place(host)) return 0;
    if (word(rdram, kChosenWorld) != host.world) {
        word(rdram, kChosenBack) = 1;
        return 1;
    }
    if (online::session_share() != online::Share::Level || host.state != kInLevel) return 0;
    word(rdram, kChosenLevel) = host.level;
    word(rdram, kChosenBack) = 0;
    return 1;
}

void frame(uint8_t* rdram, recomp_context* ctx) {
    if (!online::own_games()) return;
    static uint32_t updates = 0, number = 0;
    static Place last;
    static uint32_t looks = 0;
    updates++;
    const Place own = place(rdram);
    const bool in_level = own.state == kInLevel && word(rdram, kLevelResult) == 1;
    bool others = false;
    {
        std::lock_guard lock(g_mutex);
        g_own = own;
        g_there = in_level;
        for (int pc = 0; pc < kPcs && in_level; pc++) others = others || (pc != online::session_me() && since(g_pcs[pc].heard) < 2.0 && same_room(own, g_pcs[pc].place));
    }
    g_here = others;
    if (own != last || updates % 12 == 0) online::visit_send(Out(kWhere, own).data);
    last = own;
    go_along(rdram, ctx, own);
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
    if (!others || updates % 2 != 0) return;
    number++;
    const int n = kirby_draw::kirbys(rdram, slots, players);
    for (int i = 0; i < n; i++) {
        Pose pose;
        if (players[i] < 0 || players[i] >= kPads || !kirby_draw::read_pose(rdram, slots[i], pose)) continue;
        Out o(kPose, own);
        o.u8(static_cast<uint32_t>(players[i]));
        o.u32(number);
        write_pose(o, pose);
        online::visit_send(o.data);
    }
}

bool here() {
    return g_here && online::own_games();
}

void draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* kirby_draw_func) {
    struct One {
        int visitor;
        Pose pose;
    };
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
                if (k.now.count == 0 || age > 0.7) continue;
                const int visitor = (pc < me ? pc : pc - 1) * kPads + pad;
                if (k.looks) kirby_visitor_look(visitor, k.look);
                all.push_back({visitor, between(k.before, k.now, std::clamp(static_cast<float>(age) / k.every, 0.0f, 1.0f))});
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
        if (!(p == other.place)) {
            for (Kirby& k : other.kirbys) k.now = k.before = {}, k.number = 0;
        }
        other.place = p;
        other.heard = Clock::now();
        return;
    }
    const uint32_t pad = in.u8();
    if (!in.ok || pad >= kPads) return;
    Kirby& k = other.kirbys[pad];
    if (kind == kPose) {
        const uint32_t number = in.u32();
        Pose pose;
        if (!read(in, pose) || !(p == other.place) || (number <= k.number && k.number - number < 1000)) return;
        const float gap = static_cast<float>(since(k.at));
        if (k.now.count == 0 || gap > 0.3f) k.before = pose, k.every = 1.0f / 30.0f;
        else k.before = k.now, k.every += (std::clamp(gap, 0.01f, 0.15f) - k.every) * 0.2f;
        k.now = pose;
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
    if (pc < 0 || pc >= kPcs || size < kPlaceBytes || data[0] != kPose) return true;
    std::lock_guard lock(g_mutex);
    const Place& p = g_pcs[pc].place;
    return p.state == data[1] && p.world == data[2] && p.level == data[3] && p.room == (data[4] << 8 | data[5]);
}

void gone(int pc) {
    if (pc < 0 || pc >= kPcs) return;
    std::lock_guard lock(g_mutex);
    g_pcs[pc] = {};
}

std::string where(int pc) {
    std::lock_guard lock(g_mutex);
    const Place p = pc == online::session_me() ? g_own : pc >= 0 && pc < kPcs ? g_pcs[pc].place : Place{};
    if (p.state != kInLevel) return "";
    return p.world == 6 ? "Dark Star" : std::to_string(p.world + 1) + "-" + std::to_string(p.level + 1);
}

} // namespace halberd::visitors
