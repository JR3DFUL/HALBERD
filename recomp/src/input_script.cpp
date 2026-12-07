// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// KIRBY_INPUT_SCRIPT: a controller nobody has to hold, for headless runs.
//
//   KIRBY_INPUT_SCRIPT="<frame>:<buttons>[:<hold>],..."
//
//   <frame>    VI count since the game started (60 per second, NTSC). The
//              clock is the runtime's VI, not wall time and not the game's
//              own frame counter, so it is the same however fast the host
//              renders.
//   <buttons>  one or more of
//                A B Z START L R DUP DDOWN DLEFT DRIGHT CUP CDOWN CLEFT CRIGHT
//              joined with '+', or NONE. SR SL SU SD push the analog stick
//              right/left/up/down (full deflection) and combine with buttons.
//              QUIT ends the run with exit code 0 at that frame.
//   <hold>     frames to hold, default 6.
//
//   Entries may come in any order; overlapping entries are ORed together.
//   Scripted input is ORed with real keyboard/pad input.
//
//   KIRBY_INPUT_SCRIPT=autostart
//       From frame 120 on, one press a second (6 frames each), cycling
//       START, D-LEFT, A forever. START and A punch through logos, title
//       and file select without knowing what is on screen; the D-LEFT
//       before each A answers the game's yes/no prompts ("View the
//       instructions again?", the world 1-1 "watch the cutscene?"), whose
//       default is yes, with no -- START and A alone confirm yes and loop
//       those screens forever.
//
//   Example: boot, press START at 5 s, A at 7 s, walk right from 10 s for
//   2 s, stop after 15 s:
//       KIRBY_INPUT_SCRIPT="300:START,420:A,600:DRIGHT:120,900:QUIT"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "halberd.hpp"

namespace {

struct Entry {
    uint64_t frame = 0;
    uint64_t hold = 6;
    uint16_t buttons = 0;
    float x = 0.0f;
    float y = 0.0f;
    bool quit = false;
};

bool g_enabled = false;
bool g_autostart = false;
std::vector<Entry> g_entries;

struct Name {
    const char* name;
    uint16_t bits;
};

constexpr Name kNames[] = {
    {"A", 0x8000},     {"B", 0x4000},     {"Z", 0x2000},      {"START", 0x1000},
    {"DUP", 0x0800},   {"DDOWN", 0x0400}, {"DLEFT", 0x0200},  {"DRIGHT", 0x0100},
    {"L", 0x0020},     {"R", 0x0010},     {"CUP", 0x0008},    {"CDOWN", 0x0004},
    {"CLEFT", 0x0002}, {"CRIGHT", 0x0001}, {"NONE", 0x0000},
};

std::string upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t");
    size_t b = s.find_last_not_of(" \t");
    return (a == std::string::npos) ? std::string() : s.substr(a, b - a + 1);
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(sep, start);
        out.push_back(s.substr(start, pos == std::string::npos ? std::string::npos : pos - start));
        if (pos == std::string::npos) {
            break;
        }
        start = pos + 1;
    }
    return out;
}

bool parse_u64(const std::string& s, uint64_t& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    unsigned long long v = std::strtoull(s.c_str(), &end, 10);
    if (end == nullptr || *end != '\0') {
        return false;
    }
    out = v;
    return true;
}

bool parse_buttons(const std::string& text, Entry& e) {
    for (const std::string& raw : split(text, '+')) {
        std::string tok = upper(trim(raw));
        if (tok == "QUIT") { e.quit = true; continue; }
        if (tok == "SR") { e.x += 1.0f; continue; }
        if (tok == "SL") { e.x -= 1.0f; continue; }
        if (tok == "SU") { e.y += 1.0f; continue; }
        if (tok == "SD") { e.y -= 1.0f; continue; }
        bool found = false;
        for (const auto& n : kNames) {
            if (tok == n.name) {
                e.buttons |= n.bits;
                found = true;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "[halberd] KIRBY_INPUT_SCRIPT: unknown button \"%s\"\n", tok.c_str());
            return false;
        }
    }
    return true;
}

} // namespace

bool halberd::script_init(const char* text) {
    g_entries.clear();
    g_autostart = false;
    std::string all = trim(text);
    if (upper(all) == "AUTOSTART") {
        g_autostart = true;
        g_enabled = true;
        fprintf(stdout, "[halberd] KIRBY_INPUT_SCRIPT: autostart\n");
        return true;
    }
    for (const std::string& raw : split(all, ',')) {
        std::string item = trim(raw);
        if (item.empty()) {
            continue;
        }
        std::vector<std::string> parts = split(item, ':');
        Entry e;
        if (parts.size() < 2 || parts.size() > 3 || !parse_u64(trim(parts[0]), e.frame)) {
            fprintf(stderr, "[halberd] KIRBY_INPUT_SCRIPT: bad entry \"%s\" "
                            "(want <frame>:<buttons>[:<hold>])\n", item.c_str());
            return false;
        }
        if (!parse_buttons(parts[1], e)) {
            return false;
        }
        if (parts.size() == 3 && (!parse_u64(trim(parts[2]), e.hold) || e.hold == 0)) {
            fprintf(stderr, "[halberd] KIRBY_INPUT_SCRIPT: bad hold in \"%s\"\n", item.c_str());
            return false;
        }
        g_entries.push_back(e);
    }
    std::sort(g_entries.begin(), g_entries.end(),
              [](const Entry& a, const Entry& b) { return a.frame < b.frame; });
    g_enabled = !g_entries.empty();
    fprintf(stdout, "[halberd] KIRBY_INPUT_SCRIPT: %zu entries\n", g_entries.size());
    return true;
}

bool halberd::script_enabled() {
    return g_enabled;
}

halberd::ScriptOutput halberd::script_sample(uint64_t frame) {
    ScriptOutput out;
    if (g_autostart) {
        if (frame >= 120) {
            uint64_t t = frame - 120;
            if (t % 60 < 6) {
                static const uint16_t cycle[3] = {0x1000 /* START */, 0x0200 /* DLEFT */, 0x8000 /* A */};
                out.buttons = cycle[(t / 60) % 3];
                out.active = true;
            }
        }
        return out;
    }
    for (const Entry& e : g_entries) {
        if (e.frame > frame) {
            break;
        }
        if (!e.quit && frame < e.frame + e.hold) {
            out.buttons |= e.buttons;
            out.x += e.x;
            out.y += e.y;
            out.active = true;
        }
    }
    return out;
}

bool halberd::script_quit_due(uint64_t frame) {
    for (const Entry& e : g_entries) {
        if (e.quit && frame >= e.frame) {
            return true;
        }
    }
    return false;
}
