// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the game in step with others' (online.cpp). The game takes the
// controllers exactly once per update (contSetPlayerPads, asked for by its
// main loop, which waits for it), a slow PC runs fewer updates a second but
// skips none, and nothing in a level goes by a clock. So two PCs that run the
// same game from the start and get the same input for the same update stay the
// same.
//
// HALBERD_SYNC_TEST=<players>:<seed>:<file> plays made-up input, a function of
// the update alone, and writes what the game's variables hold at each update
// (hashes of kParts): two runs' files are the same as far as the game is.
// HALBERD_SYNC_JOIN (Test::joins): one more player on this PC for a while.

#include "online_sync.hpp"

#include "halberd.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

extern "C" void yield_self_1ms(uint8_t* rdram);  // ultramodern: lets the game's other threads go on

namespace halberd::online {
namespace {

constexpr uint32_t kBase = 0x80000000;
constexpr uint32_t kPads = 0x80048F20;      // gPlayerControllers: held, pressed, held long, released, stick x, y
constexpr uint32_t kPadSize = 10;
constexpr uint32_t kGameState = 0x800BE4F0;

uint16_t& half(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<uint16_t*>(rdram + ((a - kBase) ^ 2)); }
uint8_t& byte(uint8_t* rdram, uint32_t a) { return rdram[(a - kBase) ^ 3]; }
uint32_t word(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<uint32_t*>(rdram + (a - kBase)); }

struct Test {
    int players = 0;
    uint32_t seed = 0;
    FILE* out = nullptr;
    bool plays = false;  // (HALBERD_SYNC_REAL=1: only recorded, the players play)
    bool pauses = false;  // HALBERD_SYNC_PAUSES: START too
    int joins = 0;  // HALBERD_SYNC_JOIN=<which of this PC's players>:<step>:<step they leave at>
    uint32_t from = 0, to = 0;
    bool there(int local, uint32_t step) const { return joins != local || (step >= from && step < to); }
};
Test& test() {
    static Test t = [] {
        Test t;
        char file[512] = "";
        if (const char* e = std::getenv("HALBERD_SYNC_TEST"); e != nullptr && std::sscanf(e, "%d:%u:%511s", &t.players, &t.seed, file) == 3) {
            t.out = std::fopen(file, "wb");
            t.plays = std::getenv("HALBERD_SYNC_REAL") == nullptr;
            t.pauses = std::getenv("HALBERD_SYNC_PAUSES") != nullptr;
            if (const char* j = std::getenv("HALBERD_SYNC_JOIN"); j != nullptr) std::sscanf(j, "%d:%u:%u", &t.joins, &t.from, &t.to);
        }
        return t;
    }();
    return t;
}

StepInputs g_now;
uint32_t g_seen = 0;  // who was there at some step, a bit each
std::array<uint16_t, 4> g_held{};
std::array<int, 4> g_long{};
uint32_t g_step = 0;

// Where everything in the level is, the chance numbers' seeds and Kirby's
// health: what two PCs' games are compared by.
uint32_t sum_of(uint8_t* rdram) {
    uint32_t h = 2166136261u;
    auto add = [&](uint32_t from, uint32_t size) {
        for (uint32_t a = from; a < from + size; a += 4) h = (h ^ word(rdram, a)) * 16777619u;
    };
    add(0x8003E320, 8);      // mathDetRNGSeed, mathRNGSeed
    add(kGameState, 4);
    add(0x800D6E50, 4);      // gKirbyHp
    add(0x800E25D0, 0x540);  // gEntitiesNextPosX, Y and ZArray
    return h;
}

// This PC's other players: START on a controller with no place asks for one, and
// the place goes back a while after its controller did.
void others_here(const Test& t, const StepInputs& own, const bool (&has)[4]) {
    constexpr int kGivenBack = 30 * 60;  // steps
    static std::array<int, 4> away{};
    static std::array<bool, 4> held{};
    for (int i = 1; i < 4; i++) {
        if (has[i]) {
            away[i] = own[i].here ? 0 : away[i] + 1;
            if (away[i] >= (t.plays ? 60 : kGivenBack)) player_gone(i);
            held[i] = true;
            continue;
        }
        const bool start = t.plays ? t.joins == i && t.there(i, g_step) : (input_own(i).buttons & 0x1000) != 0;
        if (start && !std::exchange(held[i], start)) want_player(i);
        held[i] = start;
    }
}

uint32_t mix(uint32_t v) {
    v = (v ^ (v >> 16)) * 0x45D9F3Bu;
    v = (v ^ (v >> 16)) * 0x45D9F3Bu;
    return v ^ (v >> 16);
}

StepInputs made_up(const Test& t, uint32_t step, uint32_t state) {
    StepInputs in;
    if (state != 14 && state != 15 && state != 33 && !(state >= 27 && state <= 32)) {  // (levels, Boss Battles, the games for four)
        if (step % 40 < 4) in[0].buttons = state == 10 ? 0x1000 : 0x8000;
        return in;
    }
    for (int p = 0; p < (in_session() ? 4 : t.players); p++) {
        const uint32_t r = mix(mix(t.seed * 31 + p) + step / 20);
        uint16_t b = 0;
        if (r % 100 < 55) b |= 0x0100;
        else if (r % 100 < 75) b |= 0x0200;
        if ((r >> 8) % 100 < 6) b |= 0x0400;
        if ((r >> 12) % 100 < 35 && step % 20 < 12) b |= 0x8000;
        if ((r >> 18) % 100 < 30 && step % 20 >= 4) b |= 0x4000;
        // Pauses the game now and then, and goes on (or takes what its menu has).
        const auto pauses = [&](uint32_t block) { return mix(mix(t.seed * 57 + p) + block) % 100 < 2; };
        if (t.pauses && step % 20 < 3 && (pauses(step / 20) || pauses(step / 20 - 2))) b |= 0x1000;
        in[p].buttons = b;
        in[p].x = (b & 0x0100) != 0 ? 80 : (b & 0x0200) != 0 ? -80 : 0;
        in[p].here = true;
    }
    return in;
}

struct Part {
    uint32_t from, size;
};
std::vector<Part> parts() {
    std::vector<Part> all = {{0x8003E320, 8}, {0x800BE4F0, 0x60}, {0x8012E7C0, 0x180}};
    for (uint32_t a = 0x800D6B00; a < 0x800D7200; a += 0x100) all.push_back({a, 0x100});
    for (uint32_t a = 0x800DD710; a < 0x800EC9E0; a += 0x1C0) all.push_back({a, 0x1C0});
    return all;
}

void record(uint8_t* rdram, const Test& t) {
    static const std::vector<Part> all = parts();
    std::vector<uint32_t> line = {g_step, word(rdram, kGameState)};
    for (const Part& p : all) {
        uint32_t h = 2166136261u;
        for (uint32_t a = p.from; a < p.from + p.size; a += 4) h = (h ^ word(rdram, a)) * 16777619u;
        line.push_back(h);
    }
    std::fwrite(line.data(), 4, line.size(), t.out);
    if (g_step % 30 == 0) std::fflush(t.out);
}

} // namespace

// (The test only from session_begin on, as with a real session: what asks too early shows.)
bool in_step() { return shared_game() || (session_known() && !in_session() && test().out != nullptr); }
StepInput step_input(int player) { return player >= 0 && player < 4 ? g_now[player] : StepInput{}; }
uint32_t step_players() { return shared_game() ? session_players() | g_seen : (1u << test().players) - 1u; }
uint32_t step_chance() {
    static uint32_t n = 0;
    return mix(session_seed() + g_step * 64 + n++);
}

// The game leaves a picture out when the last ones are not done yet. Outside its
// levels some things go by the pictures, as the fade that ends a cutscene (its
// GObj.onDraw, func_80153CBC_ovl6): it was over at another update on each PC.
// FuncTable.flags, bit 0: every picture is made, and waited for.
void around_scene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t state = word(rdram, kGameState);
    const bool level = (state == 14 || state == 15 || (state >= 27 && state <= 33)) && !cutscene_playing();
    if (in_step() && !level) half(rdram, static_cast<uint32_t>(ctx->r4)) |= 1;
    original(rdram, ctx);
}

void around_pads(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    add_ons_test();
    if (!in_step()) return;
    const Test& t = test();
    const uint32_t state = word(rdram, kGameState);
    if (t.out != nullptr) record(rdram, t);
    if (shared_game()) {
        if (g_step % 32 == 0) checked(g_step, sum_of(rdram));
        // (HALBERD_SYNC_TEST too: each PC plays its own player's.)
        StepInputs own;
        const StepInputs made = t.plays ? made_up(t, g_step, state) : StepInputs{};
        bool has[4] = {};
        for (int p = 0; p < 4; p++) {
            const int local = session_local(p);
            if (local < 0) continue;
            has[local] = true;
            own[local] = t.plays ? made[p] : input_own(local);
            own[local].here = local == 0 || (t.plays ? t.there(local, g_step) : input_own_plugged(local));
        }
        others_here(t, own, has);
        g_now = take_step(g_step, own, yield_self_1ms, rdram);
        for (int p = 0; p < 4; p++) g_seen |= g_now[p].here ? 1u << p : 0;
        for (const std::string& line : step_changes(g_step)) add_on_apply(line);
    } else {
        g_now = made_up(t, g_step, state);
    }
    g_step++;
    for (int p = 0; p < 4; p++) {
        const uint32_t pad = kPads + kPadSize * uint32_t(p);
        const StepInput in = input_of_step(p);
        const uint16_t now = in.buttons, was = g_held[p];
        g_long[p] = now != was ? 16 : g_long[p] - 1;
        half(rdram, pad) = now;
        half(rdram, pad + 2) = now & ~was;
        half(rdram, pad + 4) = now != was ? now & ~was : g_long[p] <= 0 ? now : 0;
        half(rdram, pad + 6) = was & ~now;
        byte(rdram, pad + 8) = uint8_t(in.x);
        byte(rdram, pad + 9) = uint8_t(in.y);
        if (g_long[p] <= 0) g_long[p] = 2;
        g_held[p] = now;
    }
    if (shared_game()) cheats_apply_ram(rdram);  // (not each VI: the same for everyone)
}

} // namespace halberd::online
