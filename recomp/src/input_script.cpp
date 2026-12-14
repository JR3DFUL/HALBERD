// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// KIRBY_INPUT_SCRIPT: a controller nobody has to hold, for headless runs.
//
//   KIRBY_INPUT_SCRIPT="<step>,<step>,..."
//
// Steps run in order. Each press is non-blocking: it starts when its step is
// reached and the script moves straight on, so presses can overlap (they are
// ORed together, and with real keyboard/pad input).
//
//   <frame>:<buttons>[:<hold>]   press at VI <frame> (counted from game start,
//                                60 per second; the runtime's VI clock, not
//                                wall time and not the game's own frame count)
//   +<n>:<buttons>[:<hold>]      press <n> VIs after the previous step
//   ?<cond>[~<buttons>[/<period>]][@<timeout>]
//                                wait until <cond> holds in game RAM. With
//                                ~<buttons>, tap them every <period> VIs
//                                (default 30) while waiting. With @<timeout>,
//                                give up after <timeout> VIs: the run ends
//                                with exit code 4 (navigation failed).
//   =<addr>[.b|.h|.w]=<value>    write game RAM (a test aid, e.g. lives)
//   !<label>                     print "[halberd] script: mark <label> at frame N"
//   %<addr>[.b|.h|.w]            print "[halberd] script: peek <addr> = <value> at frame N"
//
//   <buttons>  one or more of
//                A B Z START L R DUP DDOWN DLEFT DRIGHT CUP CDOWN CLEFT CRIGHT
//              joined with '+', or NONE. SR SL SU SD push the analog stick
//              right/left/up/down (full deflection) and combine with buttons.
//              QUIT ends the run with exit code 0 when its step is reached.
//   <hold>     frames to hold, default 6.
//   <cond>     <addr>[.b|.h|.w]<op><value>: the byte, halfword or word
//              (default) at N64 address <addr> (hex, 0x80000000..) compared
//              unsigned with <value> (decimal, 0x hex, or negative); <op> is
//              == != < <= > >= or & (any of the bits set) or !& (none set).
//              Addresses come from the decomp's symbols: the coverage harness
//              (recomp/tools/coverage) lets scripts name them and substitutes
//              the addresses. Game RAM is readable from the first game frame.
//
// A script made only of <frame>:<buttons> steps may list them in any order
// (they are sorted), which is the original timeline format.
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
//   Examples. Boot, press START at 5 s, A at 7 s, walk right from 10 s for
//   2 s, stop after 15 s:
//       KIRBY_INPUT_SCRIPT="300:START,420:A,600:DRIGHT:120,900:QUIT"
//   Tap START until the game state (gGameState, 0x800BE4F0) is the file
//   select (10), giving up after a minute, then press A half a second later:
//       KIRBY_INPUT_SCRIPT="?0x800BE4F0==10~START/40@3600,+30:A"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "halberd.hpp"

namespace {

enum class Kind { PressAt, PressAfter, Wait, Poke, Mark, Peek };
enum class Op { Eq, Ne, Lt, Le, Gt, Ge, AnySet, NoneSet };

struct Pad {
    uint16_t buttons = 0;
    float x = 0.0f;
    float y = 0.0f;
    bool quit = false;
};

struct Step {
    Kind kind = Kind::PressAt;
    std::string text;      // as written, for messages
    uint64_t frame = 0;    // PressAt: absolute VI; PressAfter: delay
    uint64_t hold = 6;
    Pad pad;
    // Wait / Poke
    uint32_t addr = 0;
    int size = 4;
    Op op = Op::Eq;
    uint32_t value = 0;
    Pad tap;               // Wait: tapped while waiting
    bool has_tap = false;
    uint64_t period = 30;
    uint64_t timeout = 0;  // 0 = forever
};

struct Active {
    uint64_t start;
    uint64_t end;
    Pad pad;
};

std::mutex g_mutex;
bool g_enabled = false;
bool g_autostart = false;
std::vector<Step> g_steps;

// Runner state (guarded by g_mutex).
size_t g_next = 0;
uint64_t g_cursor = 0;        // VI at which the previous step happened
bool g_wait_started = false;
uint64_t g_wait_since = 0;
bool g_quit_due = false;
std::vector<Active> g_active;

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
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t b = s.find_last_not_of(" \t\r\n");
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

// Decimal, 0x hex, or negative (two's complement, truncated to 32 bits).
bool parse_value(const std::string& s, uint32_t& out) {
    std::string t = trim(s);
    if (t.empty()) {
        return false;
    }
    char* end = nullptr;
    if (t[0] == '-') {
        long long v = std::strtoll(t.c_str(), &end, 0);
        if (end == nullptr || *end != '\0') return false;
        out = static_cast<uint32_t>(v);
        return true;
    }
    unsigned long long v = std::strtoull(t.c_str(), &end, 0);
    if (end == nullptr || *end != '\0' || v > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool parse_buttons(const std::string& text, Pad& p) {
    for (const std::string& raw : split(text, '+')) {
        std::string tok = upper(trim(raw));
        if (tok == "QUIT") { p.quit = true; continue; }
        if (tok == "SR") { p.x += 1.0f; continue; }
        if (tok == "SL") { p.x -= 1.0f; continue; }
        if (tok == "SU") { p.y += 1.0f; continue; }
        if (tok == "SD") { p.y -= 1.0f; continue; }
        bool found = false;
        for (const auto& n : kNames) {
            if (tok == n.name) {
                p.buttons |= n.bits;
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

// "<addr>[.b|.h|.w]" -> addr, size
bool parse_address(const std::string& s, uint32_t& addr, int& size) {
    std::string a = trim(s);
    size = 4;
    size_t dot = a.find('.');
    if (dot != std::string::npos) {
        std::string suffix = upper(a.substr(dot + 1));
        a = a.substr(0, dot);
        if (suffix == "B") size = 1;
        else if (suffix == "H") size = 2;
        else if (suffix == "W") size = 4;
        else return false;
    }
    char* end = nullptr;
    unsigned long long v = std::strtoull(a.c_str(), &end, 16);
    if (a.empty() || end == nullptr || *end != '\0' || v < 0x80000000ull || v > 0xFFFFFFFFull ||
        (v % static_cast<unsigned>(size)) != 0) {
        return false;
    }
    addr = static_cast<uint32_t>(v);
    return true;
}

// "<addr>[.size]<op><value>"
bool parse_cond(const std::string& s, Step& st) {
    static const struct { const char* text; Op op; } kOps[] = {
        {"==", Op::Eq}, {"!=", Op::Ne}, {"<=", Op::Le}, {">=", Op::Ge},
        {"!&", Op::NoneSet}, {"<", Op::Lt}, {">", Op::Gt}, {"&", Op::AnySet},
    };
    size_t pos = s.find_first_of("=!<>&");
    if (pos == std::string::npos) {
        return false;
    }
    if (!parse_address(s.substr(0, pos), st.addr, st.size)) {
        return false;
    }
    for (const auto& o : kOps) {
        size_t n = strlen(o.text);
        if (s.compare(pos, n, o.text) == 0) {
            st.op = o.op;
            uint32_t v = 0;
            if (!parse_value(s.substr(pos + n), v)) {
                return false;
            }
            st.value = (st.size == 4) ? v : (v & ((1u << (8 * st.size)) - 1u));
            return true;
        }
    }
    return false;
}

bool cond_holds(const Step& st, bool& readable) {
    uint32_t v = 0;
    readable = halberd::test_ram_read(st.addr, st.size, v);
    if (!readable) {
        return false;
    }
    switch (st.op) {
        case Op::Eq: return v == st.value;
        case Op::Ne: return v != st.value;
        case Op::Lt: return v < st.value;
        case Op::Le: return v <= st.value;
        case Op::Gt: return v > st.value;
        case Op::Ge: return v >= st.value;
        case Op::AnySet: return (v & st.value) != 0;
        case Op::NoneSet: return (v & st.value) == 0;
    }
    return false;
}

bool parse_step(const std::string& item, Step& st) {
    st.text = item;
    char c = item[0];
    if (c == '!') {
        st.kind = Kind::Mark;
        return item.size() > 1;
    }
    if (c == '%') {
        st.kind = Kind::Peek;
        return parse_address(item.substr(1), st.addr, st.size);
    }
    if (c == '=') {
        st.kind = Kind::Poke;
        std::string body = item.substr(1);
        size_t eq = body.find('=');
        return eq != std::string::npos && parse_address(body.substr(0, eq), st.addr, st.size) &&
               parse_value(body.substr(eq + 1), st.value);
    }
    if (c == '?') {
        st.kind = Kind::Wait;
        std::string body = item.substr(1);
        size_t at = body.find('@');
        if (at != std::string::npos) {
            if (!parse_u64(trim(body.substr(at + 1)), st.timeout)) return false;
            body = body.substr(0, at);
        }
        size_t tilde = body.find('~');
        if (tilde != std::string::npos) {
            std::string tap = body.substr(tilde + 1);
            body = body.substr(0, tilde);
            size_t slash = tap.find('/');
            if (slash != std::string::npos) {
                if (!parse_u64(trim(tap.substr(slash + 1)), st.period) || st.period < 2) return false;
                tap = tap.substr(0, slash);
            }
            if (!parse_buttons(tap, st.tap) || st.tap.quit) return false;
            st.has_tap = true;
        }
        return parse_cond(trim(body), st);
    }
    std::vector<std::string> parts = split(item, ':');
    if (parts.size() < 2 || parts.size() > 3) {
        return false;
    }
    std::string when = trim(parts[0]);
    if (!when.empty() && when[0] == '+') {
        st.kind = Kind::PressAfter;
        when = when.substr(1);
    } else {
        st.kind = Kind::PressAt;
    }
    if (!parse_u64(when, st.frame) || !parse_buttons(parts[1], st.pad)) {
        return false;
    }
    if (parts.size() == 3 && (!parse_u64(trim(parts[2]), st.hold) || st.hold == 0)) {
        return false;
    }
    return true;
}

void start_press(uint64_t frame, uint64_t hold, const Pad& pad) {
    if (pad.quit) {
        g_quit_due = true;
        return;
    }
    g_active.push_back(Active{frame, frame + hold, pad});
}

// Runs every step that is due at `frame`. Caller holds g_mutex.
void advance(uint64_t frame) {
    while (g_next < g_steps.size()) {
        const Step& st = g_steps[g_next];
        switch (st.kind) {
            case Kind::PressAt:
            case Kind::PressAfter: {
                uint64_t due = st.kind == Kind::PressAt ? st.frame : g_cursor + st.frame;
                if (frame < due) {
                    return;
                }
                start_press(frame, st.hold, st.pad);
                g_cursor = frame;
                g_next++;
                break;
            }
            case Kind::Mark:
                fprintf(stdout, "[halberd] script: mark %s at frame %llu\n", st.text.c_str() + 1,
                        (unsigned long long)frame);
                fflush(stdout);
                g_cursor = frame;
                g_next++;
                break;
            case Kind::Peek: {
                uint32_t v = 0;
                if (!halberd::test_ram_read(st.addr, st.size, v)) {
                    return;  // game RAM not there yet: retry next VI
                }
                fprintf(stdout, "[halberd] script: peek 0x%08X = 0x%X at frame %llu\n", st.addr, v,
                        (unsigned long long)frame);
                fflush(stdout);
                g_cursor = frame;
                g_next++;
                break;
            }
            case Kind::Poke:
                if (!halberd::test_ram_write(st.addr, st.size, st.value)) {
                    return;  // game RAM not there yet: retry next VI
                }
                g_cursor = frame;
                g_next++;
                break;
            case Kind::Wait: {
                if (!g_wait_started) {
                    g_wait_started = true;
                    g_wait_since = frame;
                }
                bool readable = false;
                if (cond_holds(st, readable)) {
                    fprintf(stdout, "[halberd] script: %s met at frame %llu (waited %llu)\n", st.text.c_str(),
                            (unsigned long long)frame, (unsigned long long)(frame - g_wait_since));
                    fflush(stdout);
                    g_wait_started = false;
                    g_cursor = frame;
                    g_next++;
                    break;
                }
                uint64_t waited = frame - g_wait_since;
                if (st.timeout != 0 && waited >= st.timeout) {
                    uint32_t v = 0;
                    bool ok = halberd::test_ram_read(st.addr, st.size, v);
                    char why[256];
                    snprintf(why, sizeof(why), "KIRBY_INPUT_SCRIPT %s timed out after %llu VIs (value %s0x%X)",
                             st.text.c_str(), (unsigned long long)waited, ok ? "" : "unreadable, ", v);
                    halberd::request_quit(4, why);
                    g_next = g_steps.size();
                    return;
                }
                if (st.has_tap && waited % st.period == 0) {
                    start_press(frame, std::min<uint64_t>(6, st.period / 2), st.tap);
                }
                return;
            }
        }
    }
}

} // namespace

bool halberd::script_init(const char* text) {
    std::lock_guard lock{g_mutex};
    g_steps.clear();
    g_active.clear();
    g_next = 0;
    g_cursor = 0;
    g_wait_started = false;
    g_quit_due = false;
    g_autostart = false;
    std::string all = trim(text);
    if (upper(all) == "AUTOSTART") {
        g_autostart = true;
        g_enabled = true;
        fprintf(stdout, "[halberd] KIRBY_INPUT_SCRIPT: autostart\n");
        return true;
    }
    bool only_absolute = true;
    for (const std::string& raw : split(all, ',')) {
        std::string item = trim(raw);
        if (item.empty()) {
            continue;
        }
        Step st;
        if (!parse_step(item, st)) {
            fprintf(stderr, "[halberd] KIRBY_INPUT_SCRIPT: bad step \"%s\" (want <frame>:<buttons>[:<hold>], "
                            "+<n>:<buttons>[:<hold>], ?<addr>[.b|.h]<op><value>[~<buttons>[/<period>]][@<timeout>], "
                            "=<addr>[.b|.h]=<value>, %<addr>[.b|.h] or !<label>)\n", item.c_str());
            return false;
        }
        only_absolute = only_absolute && st.kind == Kind::PressAt;
        g_steps.push_back(st);
    }
    if (only_absolute) {
        std::stable_sort(g_steps.begin(), g_steps.end(),
                         [](const Step& a, const Step& b) { return a.frame < b.frame; });
    }
    g_enabled = !g_steps.empty();
    fprintf(stdout, "[halberd] KIRBY_INPUT_SCRIPT: %zu steps\n", g_steps.size());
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
    std::lock_guard lock{g_mutex};
    for (const Active& a : g_active) {
        if (a.start <= frame && frame < a.end) {
            out.buttons |= a.pad.buttons;
            out.x += a.pad.x;
            out.y += a.pad.y;
            out.active = true;
        }
    }
    return out;
}

bool halberd::script_quit_due(uint64_t frame) {
    if (g_autostart) {
        return false;
    }
    std::lock_guard lock{g_mutex};
    advance(frame);
    g_active.erase(std::remove_if(g_active.begin(), g_active.end(),
                                  [frame](const Active& a) { return a.end <= frame; }),
                   g_active.end());
    return g_quit_due;
}
