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

#include "online_sync.hpp"

#include "halberd.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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
};
Test& test() {
    static Test t = [] {
        Test t;
        char file[512] = "";
        if (const char* e = std::getenv("HALBERD_SYNC_TEST"); e != nullptr && std::sscanf(e, "%d:%u:%511s", &t.players, &t.seed, file) == 3) {
            t.out = std::fopen(file, "wb");
        }
        return t;
    }();
    return t;
}

StepInputs g_now;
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

uint32_t mix(uint32_t v) {
    v = (v ^ (v >> 16)) * 0x45D9F3Bu;
    v = (v ^ (v >> 16)) * 0x45D9F3Bu;
    return v ^ (v >> 16);
}

StepInputs made_up(const Test& t, uint32_t step, uint32_t state) {
    StepInputs in;
    if (state != 14 && state != 15 && state != 33) {
        if (step % 40 < 4) in[0].buttons = state == 10 ? 0x1000 : 0x8000;
        return in;
    }
    for (int p = 0; p < t.players; p++) {
        const uint32_t r = mix(mix(t.seed * 31 + p) + step / 20);
        uint16_t b = 0;
        if (r % 100 < 55) b |= 0x0100;
        else if (r % 100 < 75) b |= 0x0200;
        if ((r >> 8) % 100 < 6) b |= 0x0400;
        if ((r >> 12) % 100 < 35 && step % 20 < 12) b |= 0x8000;
        if ((r >> 18) % 100 < 30 && step % 20 >= 4) b |= 0x4000;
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

bool in_step() { return in_session() || test().out != nullptr; }
StepInput step_input(int player) { return player >= 0 && player < 4 ? g_now[player] : StepInput{}; }
uint32_t step_players() { return in_session() ? session_players() : (1u << test().players) - 1u; }
uint32_t step_chance() {
    static uint32_t n = 0;
    return mix(session_seed() + g_step * 64 + n++);
}

void around_pads(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (!in_step()) return;
    const Test& t = test();
    const uint32_t state = word(rdram, kGameState);
    if (t.out != nullptr) record(rdram, t);
    if (in_session()) {
        if (g_step % 32 == 0) checked(g_step, sum_of(rdram));
        // (HALBERD_SYNC_TEST too: each PC plays its own player's.)
        StepInputs own;
        const StepInputs made = t.out != nullptr ? made_up(t, g_step, state) : StepInputs{};
        for (int p = 0; p < 4; p++) {
            if (const int local = session_local(p); local >= 0) own[local] = t.out != nullptr ? made[p] : input_own(local);
        }
        g_now = take_step(g_step, own, yield_self_1ms, rdram);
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
}

} // namespace halberd::online
