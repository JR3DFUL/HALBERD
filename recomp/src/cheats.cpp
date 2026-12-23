// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: cheats, one .toml file each in <data>/cheats (the menu's
// "Add a Code" writes one); HALBERD comes with a few (recomp/cheats).
//
//   name = "Infinite health"
//   author = "someone"            # optional
//   codes = """
//   810D6E50 40C0
//   """
//
// `codes` holds GameShark codes for the US 1.0 game, one per line (anything
// after the 12 hex digits, or after #, is a comment):
//   80aaaaaa 00vv / A0aaaaaa 00vv / F0aaaaaa 00vv   write the byte vv
//   81aaaaaa vvvv / A1aaaaaa vvvv / F1aaaaaa vvvv   write the halfword vvvv
//   D0aaaaaa 00vv / D1aaaaaa vvvv   the next write only if the byte /
//                                   halfword is vv (several in a row: all)
//   D2aaaaaa 00vv / D3aaaaaa vvvv   only if it is not
//   5000nnss vvvv                   repeat the next write nn times, the
//                                   address advancing ss, the value vvvv
//   DE, EE, FF, 3C                  the cartridge's own setup: not needed,
//                                   left out
// A value written with ?s (00??) is the player's to pick in the menu.
//
// A file can also hold several cheats, listed together in the menu under
// `group`: a `name` and `codes` for each of its [[cheats]].
//
// A write to game data is done every VI while the cheat is on, as a
// GameShark does. Two things differ from the console's memory:
//   - The game's code runs recompiled, so a write into it changes the
//     instruction the recompiler compiles, at the next start.
//   - The game loads its parts over one another: an address can be code of
//     one part and data of another (the minigames' variables lie where
//     Kirby's code does in a level). Such a write is made to memory: the
//     data takes it, and the code, which is not run from there, is safe.
//     `code = true` in the file means the code instead.
//   - The controllers' buffer (0x80098AB0), which button conditions read,
//     is not filled by the runtime: conditions there read the controllers.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <toml++/toml.hpp>

#include "halberd.hpp"
#include "online.hpp"
#include "settings.hpp"

namespace {

namespace fs = std::filesystem;

struct Op {
    enum class Kind : uint8_t { Write8, Write16, If8Eq, If16Eq, If8Ne, If16Ne } kind;
    uint32_t address = 0;  // 0x80000000 | the code's 24-bit address
    uint16_t value = 0;
    uint16_t pick = 0;     // the value's bits the player picks (its ?s)
    int count = 1;         // writes: a repeat's
    uint32_t step = 0;
    uint16_t add = 0;
    bool guarded = false;  // follows a condition
    bool code = false;     // inside a game function: compiled in, not written to memory
};

struct Cheat {
    halberd::CheatInfo info;
    std::vector<Op> ops;
    bool wants_code = false;  // the file's `code = true`
    std::atomic<bool> enabled{false};
    std::atomic<int> value{0};
};

// The menu's thread adds to the list while the game's VI runs over it.
std::mutex g_mutex;
std::vector<std::shared_ptr<Cheat>> g_cheats;
std::atomic<bool> g_used{false};  // one has been on since the start
std::vector<halberd::CodeRange> g_functions;  // the game's functions, by address and part (cheats_apply_code)

// Memory each of the game's overlays uses after its code and data (their
// .bss; recomp/symbols/kirby.us.data.syms.toml).
constexpr struct {
    uint32_t start, size;
} kOverlayVariables[] = {
    {0x801290D0, 0x5A20}, {0x80197BF0, 0xC80},  {0x8015C680, 0xB0}, {0x8018E020, 0xE40}, {0x8015A560, 0x270},
    {0x801CE6D0, 0x2590}, {0x801DB1D0, 0x10},   {0x8021DF00, 0x10}, {0x801F4D30, 0x80},  {0x801E0C60, 0x30},
    {0x801E2E20, 0x10},   {0x801E5E50, 0x10},   {0x801E3150, 0x10}, {0x801E6930, 0x10},  {0x801F0120, 0x110},
    {0x801E56D0, 0x70},   {0x8022BC90, 0xB0},   {0x8022FAB0, 0xA0}, {0x80300160, 0xC0},
};
std::vector<halberd::CodeRange> g_parts;  // the parts' code and data as loaded

// What the game keeps in the save file, and its copy of the file itself
// (ovl1's save_file.c): a cheat that writes there changes the save.
constexpr uint32_t kSaved[][2] = {{0x800D6B98, 0x800D6C90}, {0x800EC9F8, 0x800ECD68}};

constexpr uint32_t kPifRam = 0x80098AB0;  // __osContPifRam, 0x40 bytes
constexpr uint32_t kPower = 0x8012E853;   // Kirby's copy ability
constexpr uint32_t kPowerShown = 0x800D6E93;  // the HUD's

bool is_write(Op::Kind k) {
    return k == Op::Kind::Write8 || k == Op::Kind::Write16;
}

uint8_t rd8(const uint8_t* rdram, uint32_t a) {
    if (a >= kPifRam && a < kPifRam + 0x40) {  // 8 bytes a port: 4 of the command, buttons, stick x, y
        const uint32_t at = a - kPifRam, port = at / 8;
        uint16_t buttons = 0;
        float x = 0.0f, y = 0.0f;
        if (port >= 4 || !halberd::input_get(static_cast<int>(port), &buttons, &x, &y)) return 0;
        switch (at % 8) {
            case 4: return static_cast<uint8_t>(buttons >> 8);
            case 5: return static_cast<uint8_t>(buttons & 0xFF);
            case 6: return static_cast<uint8_t>(static_cast<int8_t>(std::clamp(x, -1.0f, 1.0f) * 80.0f));
            case 7: return static_cast<uint8_t>(static_cast<int8_t>(std::clamp(y, -1.0f, 1.0f) * 80.0f));
            default: return 0;
        }
    }
    return rdram[(a & 0x007FFFFF) ^ 3];
}
uint16_t rd16(const uint8_t* rdram, uint32_t a) {
    return static_cast<uint16_t>((rd8(rdram, a & ~1u) << 8) | rd8(rdram, a | 1u));
}

// "810D6E50 40C0" or "810D6E5040C0", ?s allowed in the value, as 12
// characters; "" if the line is not a code.
std::string code_of(std::string line) {
    if (const size_t hash = line.find('#'); hash != std::string::npos) line.resize(hash);
    std::istringstream words(line);
    std::string a, b;
    words >> a >> b;
    std::string hex = a.size() == 12 ? a : a.size() == 8 && b.size() == 4 ? a + b : "";
    for (size_t i = 0; i < hex.size(); i++) {
        if (!std::isxdigit(static_cast<unsigned char>(hex[i])) && !(i >= 8 && hex[i] == '?')) return "";
    }
    return hex;
}

// Parses `text` into `ops`; false with `why` (naming the line) on a code it
// cannot use.
bool parse_codes(const std::string& text, std::vector<Op>& ops, std::string& why) {
    std::istringstream in(text);
    std::string line;
    int line_no = 0;
    Op repeat{};
    repeat.count = 0;
    bool guard_next = false;
    auto fail = [&](const std::string& what) {
        why = "Line " + std::to_string(line_no) + ": " + what;
        return false;
    };
    while (std::getline(in, line)) {
        line_no++;
        std::string bare = line.substr(0, line.find('#'));
        if (bare.find_first_not_of(" \t\r") == std::string::npos) continue;
        const std::string hex = code_of(line);
        if (hex.empty()) return fail("not a code like 810D6E50 40C0.");
        const uint32_t w0 = static_cast<uint32_t>(std::stoul(hex.substr(0, 8), nullptr, 16));
        uint16_t w1 = 0, pick = 0;
        for (size_t i = 8; i < 12; i++) {
            w1 = static_cast<uint16_t>(w1 << 4);
            pick = static_cast<uint16_t>(pick << 4);
            if (hex[i] == '?') {
                pick |= 0xF;
            } else {
                w1 |= static_cast<uint16_t>(std::stoi(std::string(1, hex[i]), nullptr, 16));
            }
        }
        const uint8_t type = static_cast<uint8_t>(w0 >> 24);
        const uint32_t address = 0x80000000u | (w0 & 0x00FFFFFF);
        if (type == 0xDE || type == 0xEE || type == 0xFF || type == 0x3C) continue;  // the cartridge's setup
        if (type == 0x50) {
            repeat.count = static_cast<int>((w0 >> 8) & 0xFF);
            repeat.step = w0 & 0xFF;
            repeat.add = w1;
            continue;
        }
        Op op{};
        switch (type) {
            case 0x80: case 0xA0: case 0xF0: op.kind = Op::Kind::Write8; break;
            case 0x81: case 0xA1: case 0xF1: op.kind = Op::Kind::Write16; break;
            case 0xD0: op.kind = Op::Kind::If8Eq; break;
            case 0xD1: op.kind = Op::Kind::If16Eq; break;
            case 0xD2: op.kind = Op::Kind::If8Ne; break;
            case 0xD3: op.kind = Op::Kind::If16Ne; break;
            default: {
                char b[64];
                snprintf(b, sizeof(b), "code type %02X is not supported.", type);
                return fail(b);
            }
        }
        const bool half = op.kind == Op::Kind::Write16 || op.kind == Op::Kind::If16Eq || op.kind == Op::Kind::If16Ne;
        if (half && (address & 1) != 0) return fail("this kind of code needs an even address.");
        if (!is_write(op.kind) && pick != 0) {
            return fail("a button code: replace the ?s with the buttons first.");
        }
        op.address = address;
        op.value = half ? w1 : static_cast<uint16_t>(w1 & 0xFF);
        op.pick = half ? pick : static_cast<uint16_t>(pick & 0xFF);
        op.guarded = guard_next;
        guard_next = !is_write(op.kind);
        if (repeat.count > 0) {
            if (!is_write(op.kind)) return fail("a repeat (50) must be followed by a write.");
            op.count = repeat.count;
            op.step = repeat.step;
            op.add = repeat.add;
            repeat.count = 0;
        }
        if (address + op.step * static_cast<uint32_t>(op.count - 1) >= 0x80800000u) {
            return fail("the address is past the game's memory.");
        }
        ops.push_back(op);
    }
    if (guard_next) return fail("a condition with no code after it.");
    return true;
}

std::vector<std::pair<std::string, bool>>& settings_list() {
    return halberd::settings_for_menu().cheats;
}

// The cheat's entry in [cheats], added (off) if the file is new.
bool& settings_entry(const std::string& id) {
    for (auto& [name, on] : settings_list()) {
        if (name == id) return on;
    }
    settings_list().emplace_back(id, false);
    return settings_list().back().second;
}

int& settings_value(const std::string& id, int otherwise) {
    auto& list = halberd::settings_for_menu().cheat_values;
    for (auto& [name, value] : list) {
        if (name == id) return value;
    }
    list.emplace_back(id, otherwise);
    return list.back().second;
}

// Is `a` in a function of the game (`n` parts), and is it anything else in
// another part?
void look_up(uint32_t a, int& functions, bool& also_data) {
    functions = 0;
    also_data = false;
    for (const halberd::CodeRange& f : g_functions) functions += a >= f.start && a < f.end ? 1 : 0;
    int parts = 0;
    for (const halberd::CodeRange& p : g_parts) parts += a >= p.start && a < p.end ? 1 : 0;
    for (const auto& v : kOverlayVariables) parts += a >= v.start && a < v.start + v.size ? 1 : 0;
    also_data = parts > functions;
}

// Which of its writes go into the game's code.
void find_code_writes(Cheat& c) {
    c.info.changes_code = false;
    for (Op& op : c.ops) {
        op.code = false;
        if (!is_write(op.kind)) continue;
        int functions = 0;
        bool also_data = false;
        look_up(op.address, functions, also_data);
        if (functions == 0 || (also_data && !c.wants_code)) continue;
        op.code = true;
        c.info.changes_code = true;
        if (functions > 1) {
            c.info.problem = "Its address is code in several parts of the game.";
        } else if (op.guarded) {
            c.info.problem = "A condition cannot guard a change to the game's code.";
        } else if (op.pick != 0) {
            c.info.problem = "Pick one first and write it as a code of its own: this changes the game's code.";
        }
    }
}

void describe(Cheat& c) {
    for (const Op& op : c.ops) {
        if (op.pick != 0) {
            c.info.needs_value = true;
            c.info.value_max = std::max<int>(c.info.value_max, op.pick);
            if ((op.address == kPower || op.address == kPowerShown) && op.kind == Op::Kind::Write8) c.info.picks_power = true;
        }
        if (!is_write(op.kind)) {
            if (op.address >= kPifRam && op.address < kPifRam + 0x40) c.info.uses_buttons = true;
            continue;
        }
        for (const auto& s : kSaved) {
            const uint32_t last = op.address + op.step * static_cast<uint32_t>(op.count - 1);
            if (last >= s[0] && op.address < s[1]) c.info.changes_save = true;
        }
    }
    if (c.info.picks_power) c.info.value_max = static_cast<int>(halberd::power_names().size()) - 1;
}

// "Lots of Fruit!" -> "lots-of-fruit"
std::string slug(const std::string& name) {
    std::string id;
    for (char ch : name) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
            id += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        } else if (!id.empty() && id.back() != '-') {
            id += '-';
        }
    }
    while (!id.empty() && id.back() == '-') id.pop_back();
    return id.empty() ? "cheat" : id.substr(0, 60);
}

void read_codes(Cheat& c, const toml::table& t) {
    if (auto name = t["name"].value<std::string>()) c.info.name = *name;
    const auto codes = t["codes"].value<std::string>();
    if (!codes) {
        c.info.problem = "The file has no codes.";
    } else if (!parse_codes(*codes, c.ops, c.info.problem)) {
        c.ops.clear();
    } else if (c.ops.empty()) {
        c.info.problem = "Only sets up the cartridge: not needed here.";
    }
}

std::vector<std::shared_ptr<Cheat>> read_cheats(const fs::path& file) {
    std::vector<std::shared_ptr<Cheat>> found;
    auto add = [&](const std::string& id) -> Cheat& {
        found.push_back(std::make_shared<Cheat>());
        found.back()->info.id = found.back()->info.name = id;
        return *found.back();
    };
    const std::string stem = file.stem().string();
    try {
        std::ifstream in(file, std::ios::binary);
        std::stringstream buf;
        buf << in.rdbuf();
        const toml::table t = toml::parse(buf.str(), file.string());
        const toml::array* list = t["cheats"].as_array();
        if (list == nullptr) {
            read_codes(add(stem), t);
        } else {
            for (const toml::node& n : *list) {
                const toml::table* one = n.as_table();
                if (one == nullptr) continue;
                Cheat& c = add(stem + "-" + slug((*one)["name"].value_or(std::to_string(found.size() + 1))));
                c.info.group = t["group"].value_or(stem);
                read_codes(c, *one);
            }
        }
        for (auto& c : found) {
            c->info.author = t["author"].value_or(std::string());
            c->wants_code = t["code"].value_or(false);
        }
    } catch (const toml::parse_error& e) {
        std::ostringstream why;
        why << "Line " << e.source().begin.line << ": " << e.description();
        found.clear();
        add(stem).info.problem = why.str();
    }
    for (auto& c : found) {
        describe(*c);
        if (c->info.needs_value) {
            const int first = c->info.picks_power ? 1 : 0;
            c->value.store(std::clamp(settings_value(c->info.id, first), 0, c->info.value_max));
        }
        if (!g_functions.empty()) find_code_writes(*c);
    }
    return found;
}

void log_cheat(const Cheat& c) {
    if (!c.info.problem.empty()) {
        fprintf(stderr, "[halberd] cheat %s: %s\n", c.info.id.c_str(), c.info.problem.c_str());
    }
    fprintf(stdout, "[halberd] cheat %s: \"%s\", %s\n", c.info.id.c_str(), c.info.name.c_str(), c.enabled ? "on" : "off");
}

// The save file as it was, before the first cheat that changes it is used:
// saves/<name>.before-cheats, once.
void keep_save() {
    std::error_code ec;
    const fs::path dir = halberd::online::state_dir() / "saves";
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".bin") continue;
        fs::path kept = entry.path();
        kept += ".before-cheats";
        if (fs::exists(kept, ec)) continue;
        if (fs::copy_file(entry.path(), kept, ec)) {
            fprintf(stdout, "[halberd] cheats: the save as it was is kept as %s\n", kept.string().c_str());
        }
    }
}

// HALBERD's own cheat, a hook in the game's code instead of a code: Kirby
// never tires while flying (game_code.cpp, hook_infinite_flight).
constexpr const char* kFlight = "infinite-flight";

std::shared_ptr<Cheat> flight_cheat() {
    auto c = std::make_shared<Cheat>();
    c->info.id = kFlight;
    c->info.name = "Infinite Flight";
    auto& s = halberd::settings_for_menu();
    // Before it was a cheat: [enhancements] infinite_flight, with Kirby's movement on.
    const bool before = s.infinite_flight;
    const bool listed = std::any_of(s.cheats.begin(), s.cheats.end(), [](const auto& e) { return e.first == kFlight; });
    if (!listed) settings_entry(kFlight) = before;
    c->enabled.store(settings_entry(kFlight));
    s.infinite_flight = c->enabled.load();
    return c;
}

fs::path folder() {
    return halberd::online::state_dir() / "cheats";
}

} // namespace

const std::vector<std::string>& halberd::power_names() {
    static const std::vector<std::string> names = [] {
        const char* const one[] = {"Burn", "Stone", "Ice", "Needle", "Bomb", "Spark", "Cutter"};
        std::vector<std::string> n = {"None"};
        for (const char* p : one) n.emplace_back(p);
        for (int i = 0; i < 7; i++) {
            for (int j = i; j < 7; j++) n.push_back(std::string(one[i]) + " + " + one[j]);
        }
        return n;
    }();
    return names;
}

void halberd::cheats_load() {
    std::error_code ec;
    fs::create_directories(folder(), ec);
    std::vector<fs::path> files;
    // The player's, then HALBERD's own (recomp/cheats, next to the program).
    // (<data>/patches: the folder's name before the menu had a Cheats page)
    const fs::path exe = executable_dir();
    for (const fs::path& dir : {folder(), online::state_dir() / "patches", exe / "cheats", exe / ".." / "Resources" / "cheats",
                                exe / ".." / "share" / "halberd-recomp" / "cheats"}) {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".toml") files.push_back(entry.path());
        }
    }
    bool keep = false;
    std::lock_guard lock{g_mutex};
    g_cheats.clear();
    g_cheats.push_back(flight_cheat());
    for (const fs::path& file : files) {
        for (std::shared_ptr<Cheat>& c : read_cheats(file)) {
            if (std::any_of(g_cheats.begin(), g_cheats.end(), [&](const auto& o) { return o->info.id == c->info.id; })) continue;
            const auto& in = settings_list();
            const bool on = std::any_of(in.begin(), in.end(), [&](const auto& e) { return e.first == c->info.id && e.second; });
            c->enabled.store(on && c->info.problem.empty());
            c->info.enabled_at_start = c->enabled.load();
            keep = keep || (c->enabled && c->info.changes_save);
            if (on || !c->info.problem.empty()) log_cheat(*c);
            g_cheats.push_back(std::move(c));
        }
    }
    fprintf(stdout, "[halberd] cheats: %zu\n", g_cheats.size());
    // By name, then the groups, each as its file has it.
    std::stable_sort(g_cheats.begin(), g_cheats.end(), [](const auto& a, const auto& b) {
        if (a->info.group != b->info.group) return a->info.group < b->info.group;
        return a->info.group.empty() && a->info.name < b->info.name;
    });
    if (keep) keep_save();
}

bool halberd::cheats_apply_code(std::vector<CodeRange> functions, std::vector<CodeRange> parts,
                                const std::function<void(uint32_t, uint32_t, int)>& poke) {
    std::lock_guard lock{g_mutex};
    g_functions = std::move(functions);
    g_parts = std::move(parts);
    bool any = false;
    for (auto& c : g_cheats) {
        find_code_writes(*c);
        if (!c->info.problem.empty()) c->enabled.store(false);
        if (!c->enabled || !c->info.changes_code) continue;
        int compiled = 0;
        for (const Op& op : c->ops) {
            for (int k = 0; op.code && k < op.count; k++) {
                poke(op.address + op.step * static_cast<uint32_t>(k), op.value + op.add * static_cast<uint32_t>(k),
                     op.kind == Op::Kind::Write8 ? 1 : 2);
                compiled++;
            }
        }
        any = any || compiled > 0;
        fprintf(stdout, "[halberd] cheat %s: %d code write%s compiled in\n", c->info.id.c_str(), compiled, compiled == 1 ? "" : "s");
    }
    return any;
}

void halberd::cheats_code_failed() {
    std::lock_guard lock{g_mutex};
    for (auto& c : g_cheats) {
        if (!c->enabled || !c->info.changes_code) continue;
        c->enabled.store(false);
        c->info.enabled_at_start = false;
        c->info.problem = "Turned off: the game's code does not work with it.";
        fprintf(stderr, "[halberd] cheat %s: %s\n", c->info.id.c_str(), c->info.problem.c_str());
    }
}

namespace {
void run_ops(uint8_t* rdram, const std::vector<Op>& ops, uint16_t pick) {
    bool holds = true;  // the conditions since the last write
    for (const Op& op : ops) {
        switch (op.kind) {
            case Op::Kind::If8Eq: holds = holds && rd8(rdram, op.address) == op.value; continue;
            case Op::Kind::If16Eq: holds = holds && rd16(rdram, op.address) == op.value; continue;
            case Op::Kind::If8Ne: holds = holds && rd8(rdram, op.address) != op.value; continue;
            case Op::Kind::If16Ne: holds = holds && rd16(rdram, op.address) != op.value; continue;
            default: break;
        }
        const bool write = holds && !op.code;
        holds = true;
        if (!write) continue;
        uint32_t a = op.address & 0x007FFFFF;
        auto v = static_cast<uint16_t>(op.value | (pick & op.pick));
        for (int k = 0; k < op.count; k++) {
            if (op.kind == Op::Kind::Write8) {
                rdram[a ^ 3] = static_cast<uint8_t>(v);
            } else {
                std::memcpy(rdram + (a ^ 2), &v, sizeof(v));
            }
            a += op.step;
            v = static_cast<uint16_t>(v + op.add);
        }
    }
}
} // namespace

bool halberd::cheats_used() {
    return g_used;
}

void halberd::cheats_apply_ram(uint8_t* rdram) {
    if (rdram == nullptr) return;
    std::lock_guard lock{g_mutex};
    for (const auto& c : g_cheats) {
        if (!c->enabled.load(std::memory_order_relaxed)) continue;
        g_used = true;
        run_ops(rdram, c->ops, static_cast<uint16_t>(c->value.load(std::memory_order_relaxed)));
    }
}

std::vector<halberd::CheatInfo> halberd::cheats_list() {
    std::lock_guard lock{g_mutex};
    std::vector<CheatInfo> list;
    for (const auto& c : g_cheats) {
        list.push_back(c->info);
        list.back().enabled = c->enabled.load();
        list.back().value = c->value.load();
    }
    return list;
}

void halberd::cheat_set_enabled(const std::string& id, bool on) {
    std::lock_guard lock{g_mutex};
    for (auto& c : g_cheats) {
        if (c->info.id != id || (on && !c->info.problem.empty())) continue;
        if (on && c->info.changes_save) keep_save();
        c->enabled.store(on);
        settings_entry(id) = on;
        if (id == kFlight) settings_for_menu().infinite_flight = on;
    }
}

void halberd::cheat_set_value(const std::string& id, int value) {
    std::lock_guard lock{g_mutex};
    for (auto& c : g_cheats) {
        if (c->info.id != id) continue;
        c->value.store(std::clamp(value, 0, c->info.value_max));
        settings_value(id, 0) = c->value.load();
    }
}

// Lines that are not codes name the codes after them, so a list copied from
// a page becomes one cheat each; `name` is the first's if it has none.
bool halberd::cheats_add(const std::string& name, const std::string& text, std::string& why) {
    struct New {
        std::string name, codes;
    };
    std::vector<New> found;
    std::istringstream in(text);
    std::string line, title = name;
    for (bool open = false; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == ':')) line.pop_back();
        const size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos) continue;
        line.erase(0, at);
        if (code_of(line).empty()) {
            title = line;
            open = false;
            continue;
        }
        if (!open) found.push_back({title, ""});
        open = true;
        found.back().codes += line + "\n";
    }
    if (found.empty()) {
        why = "No codes in it. A code looks like 810D6E50 40C0.";
        return false;
    }
    if (found.front().name.empty()) {
        why = "Give it a name.";
        return false;
    }
    std::error_code ec;
    fs::create_directories(folder(), ec);
    for (New& n : found) {
        if (n.name.empty()) n.name = name;
        const std::string id = slug(n.name);
        std::string free = id;
        for (int k = 2; fs::exists(folder() / (free + ".toml"), ec); k++) free = id + "-" + std::to_string(k);
        const fs::path file = folder() / (free + ".toml");
        {
            std::ofstream out(file, std::ios::binary);
            toml::table t;
            t.insert("name", n.name);
            out << t << "\ncodes = \"\"\"\n" << n.codes << "\"\"\"\n";
            if (!out) {
                why = "Could not write " + file.string();
                return false;
            }
        }
        std::shared_ptr<Cheat> c = read_cheats(file).front();
        std::lock_guard lock{g_mutex};
        settings_entry(c->info.id) = false;
        log_cheat(*c);
        g_cheats.push_back(std::move(c));
    }
    fflush(stdout);
    return true;
}
