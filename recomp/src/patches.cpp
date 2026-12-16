// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: user patches, one .toml file each in <data>/patches.
//
//   name = "Infinite health"
//   author = "someone"            # optional
//   codes = """
//   810D6E50 40C0
//   """
//
// `codes` holds GameShark-style codes for the US 1.0 game, one per line
// (anything after the 12 hex digits, or after #, is a comment):
//   80aaaaaa 00vv / A0aaaaaa 00vv / F0aaaaaa 00vv   write the byte vv
//   81aaaaaa vvvv / A1aaaaaa vvvv / F1aaaaaa vvvv   write the halfword vvvv
//   D0aaaaaa 00vv / D1aaaaaa vvvv   only if the byte / halfword is vv
//   D2aaaaaa 00vv / D3aaaaaa vvvv   only if it is not (the next code)
//   5000nnss vvvv                   repeat the next code nn times, the
//                                   address advancing ss, the value vvvv
//
// A write to game data is done every VI while the patch is on, as a
// GameShark does, so it can be turned on and off while playing. A write
// into the game's code changes the instruction the recompiler compiles,
// which happens when HALBERD starts: such patches take effect after a
// restart (the menu says so). Conditions cannot guard a code write.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <toml++/toml.hpp>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

struct Op {
    enum class Kind : uint8_t { Write8, Write16, If8Eq, If16Eq, If8Ne, If16Ne } kind;
    uint32_t address = 0;  // 0x80000000 | the code's 24-bit address
    uint16_t value = 0;
    bool code = false;  // inside a game function: compiled in, not written to RAM
    bool guarded = false;  // follows a condition
};

struct Patch {
    halberd::PatchInfo info;
    std::vector<Op> ops;
    std::atomic<bool> enabled{false};
};

std::vector<std::unique_ptr<Patch>> g_patches;

bool is_write(Op::Kind k) {
    return k == Op::Kind::Write8 || k == Op::Kind::Write16;
}

uint8_t rd8(const uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x007FFFFF) ^ 3];
}
uint16_t rd16(const uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<const uint16_t*>(rdram + ((a & 0x007FFFFE) ^ 2));
}

// Parses `text` into `ops`; false with `why` (naming the line) on a code it
// cannot use.
bool parse_codes(const std::string& text, std::vector<Op>& ops, std::string& why) {
    std::istringstream in(text);
    std::string line;
    int line_no = 0;
    int repeat = 0;
    uint32_t repeat_step = 0;
    uint16_t repeat_add = 0;
    bool guard_next = false;
    while (std::getline(in, line)) {
        line_no++;
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        // "810D6E50 40C0" or "810D6E5040C0"; anything after it is a comment.
        std::istringstream words(line);
        std::string a;
        std::string b;
        words >> a >> b;
        if (a.empty()) {
            continue;
        }
        std::string hex = a.size() == 12 ? a : a + b;
        bool ok = hex.size() == 12 && (a.size() == 12 || a.size() == 8);
        for (char c : hex) {
            ok = ok && std::isxdigit(static_cast<unsigned char>(c));
        }
        if (!ok) {
            why = "line " + std::to_string(line_no) + ": expected a code like 810D6E50 40C0";
            return false;
        }
        const uint32_t w0 = static_cast<uint32_t>(std::stoul(hex.substr(0, 8), nullptr, 16));
        const uint16_t w1 = static_cast<uint16_t>(std::stoul(hex.substr(8, 4), nullptr, 16));
        const uint8_t type = static_cast<uint8_t>(w0 >> 24);
        const uint32_t address = 0x80000000u | (w0 & 0x00FFFFFF);
        if (type == 0x50) {
            repeat = static_cast<int>((w0 >> 8) & 0xFF);
            repeat_step = w0 & 0xFF;
            repeat_add = w1;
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
                char b[96];
                snprintf(b, sizeof(b), "line %d: code type %02X is not supported", line_no, type);
                why = b;
                return false;
            }
        }
        if (address >= 0x80800000u) {
            why = "line " + std::to_string(line_no) + ": the address is past the game's 8 MB";
            return false;
        }
        const bool half = op.kind == Op::Kind::Write16 || op.kind == Op::Kind::If16Eq || op.kind == Op::Kind::If16Ne;
        if (half && (address & 1) != 0) {
            why = "line " + std::to_string(line_no) + ": a halfword code needs an even address";
            return false;
        }
        op.address = address;
        op.value = half ? w1 : static_cast<uint16_t>(w1 & 0xFF);
        op.guarded = guard_next;
        guard_next = !is_write(op.kind);
        const int count = repeat > 0 ? repeat : 1;
        if (repeat > 0 && !is_write(op.kind)) {
            why = "line " + std::to_string(line_no) + ": a repeat (50) must be followed by a write";
            return false;
        }
        for (int i = 0; i < count; i++) {
            ops.push_back(op);
            op.address += repeat_step;
            op.value = static_cast<uint16_t>(op.value + repeat_add);
            if (!half) op.value &= 0xFF;
        }
        repeat = 0;
    }
    if (guard_next) {
        why = "the last code is a condition with nothing after it";
        return false;
    }
    return true;
}

// The patch's entry in [patches], added (off) if the file is new.
bool& settings_entry(const std::string& id) {
    auto& list = halberd::settings_for_menu().patches;
    for (auto& [name, on] : list) {
        if (name == id) return on;
    }
    list.emplace_back(id, false);
    return list.back().second;
}

} // namespace

void halberd::patches_load(const std::filesystem::path& dir) {
    g_patches.clear();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".toml") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const std::filesystem::path& file : files) {
        auto p = std::make_unique<Patch>();
        p->info.id = file.stem().string();
        p->info.name = p->info.id;
        try {
            std::ifstream in(file, std::ios::binary);
            std::stringstream buf;
            buf << in.rdbuf();
            const toml::table t = toml::parse(buf.str(), file.string());
            if (auto name = t["name"].value<std::string>()) p->info.name = *name;
            if (auto author = t["author"].value<std::string>()) p->info.author = *author;
            auto codes = t["codes"].value<std::string>();
            if (!codes) {
                p->info.problem = "no codes = \"\"\"...\"\"\"";
            } else if (!parse_codes(*codes, p->ops, p->info.problem)) {
                p->ops.clear();
            } else if (p->ops.empty()) {
                p->info.problem = "no codes";
            }
        } catch (const toml::parse_error& e) {
            std::ostringstream why;
            why << e.description() << " (line " << e.source().begin.line << ")";
            p->info.problem = why.str();
        }
        const bool on = settings_entry(p->info.id);
        p->enabled.store(on && p->info.problem.empty());
        p->info.enabled_at_start = p->enabled.load();
        if (!p->info.problem.empty()) {
            fprintf(stderr, "[halberd] patch %s: %s\n", file.filename().string().c_str(), p->info.problem.c_str());
        }
        fprintf(stdout, "[halberd] patch %s: \"%s\", %zu code%s, %s\n", file.filename().string().c_str(),
                p->info.name.c_str(), p->ops.size(), p->ops.size() == 1 ? "" : "s", p->enabled ? "on" : "off");
        g_patches.push_back(std::move(p));
    }
}

void halberd::patches_apply_code(const std::function<int(uint32_t)>& functions_at,
                                 const std::function<void(uint32_t, uint32_t, int)>& poke) {
    for (auto& p : g_patches) {
        int compiled = 0;
        for (Op& op : p->ops) {
            if (!is_write(op.kind)) {
                continue;
            }
            const int n = functions_at(op.address);
            if (n == 0) {
                continue;
            }
            op.code = true;
            p->info.changes_code = true;
            if (!p->info.enabled_at_start) {
                continue;
            }
            if (op.guarded) {
                fprintf(stderr, "[halberd] patch %s: a condition cannot guard the code write at %08X; skipped\n",
                        p->info.id.c_str(), op.address);
            } else if (n > 1) {
                fprintf(stderr, "[halberd] patch %s: %08X is code in %d overlays; skipped\n", p->info.id.c_str(),
                        op.address, n);
            } else {
                poke(op.address, op.value, op.kind == Op::Kind::Write8 ? 1 : 2);
                compiled++;
            }
        }
        if (compiled > 0) {
            fprintf(stdout, "[halberd] patch %s: %d code write%s compiled in\n", p->info.id.c_str(), compiled,
                    compiled == 1 ? "" : "s");
        }
    }
}

void halberd::patches_apply_ram(uint8_t* rdram) {
    if (rdram == nullptr) {
        return;
    }
    for (const auto& p : g_patches) {
        if (!p->enabled.load(std::memory_order_relaxed)) {
            continue;
        }
        const std::vector<Op>& ops = p->ops;
        for (size_t i = 0; i < ops.size(); i++) {
            const Op& op = ops[i];
            const uint32_t a = op.address & 0x007FFFFF;
            switch (op.kind) {
                case Op::Kind::Write8:
                    if (!op.code) rdram[a ^ 3] = static_cast<uint8_t>(op.value);
                    break;
                case Op::Kind::Write16:
                    if (!op.code) *reinterpret_cast<uint16_t*>(rdram + (a ^ 2)) = op.value;
                    break;
                case Op::Kind::If8Eq: if (rd8(rdram, a) != op.value) i++; break;
                case Op::Kind::If16Eq: if (rd16(rdram, a) != op.value) i++; break;
                case Op::Kind::If8Ne: if (rd8(rdram, a) == op.value) i++; break;
                case Op::Kind::If16Ne: if (rd16(rdram, a) == op.value) i++; break;
            }
        }
    }
}

size_t halberd::patch_count() {
    return g_patches.size();
}

const halberd::PatchInfo& halberd::patch_info(size_t i) {
    return g_patches[i]->info;
}

bool halberd::patch_enabled(size_t i) {
    return g_patches[i]->enabled.load();
}

void halberd::patch_set_enabled(size_t i, bool on) {
    Patch& p = *g_patches[i];
    if (!p.info.problem.empty()) {
        return;
    }
    p.enabled.store(on);
    settings_entry(p.info.id) = on;
}
