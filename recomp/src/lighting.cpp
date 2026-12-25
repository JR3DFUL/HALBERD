// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: lighting.toml files (docs/modder/lighting.md): what path tracing
// is told about textures, models and levels. HALBERD's own (recomp/
// lighting.toml, built into the program) comes first. Over it go the mods'
// that are on, a ROM hack's first, then the asset packs', each from the
// bottom of its list to the top. Each value a file gives takes the place of
// what was there; all it does not give stays. A file that is changed is read
// again while the game runs.
//
// HALBERD's own levels are the original game's: with a ROM hack on they are
// left out, all but the title screen's and the like.

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "hle/rt64_application.h"
#include "xxHash/xxh3.h"

#include "common/rt64_tmem_hasher.h"
#include "toml++/toml.hpp"

#include "asset_dump.hpp"
#include "asset_packs.hpp"
#include "halberd.hpp"
#include "lighting.hpp"
#include "lighting_defaults.hpp"
#include "settings.hpp"

namespace {

namespace fs = std::filesystem;
using namespace halberd::lighting;

constexpr const char* kFile = "lighting.toml";
constexpr int kVersion = 1;
constexpr const char* kLookKeys[6] = {"sun", "sky", "bounce", "bounce_color", "highlights", "shade_color"};
constexpr const char* kScreens[] = {"title", "planets", "map"};

std::mutex g_mutex;
std::shared_ptr<const Table> g_table;
std::map<std::string, std::string> g_problems;  // by pack
std::set<std::string> g_have;                   // packs with one

struct Source {
    std::string name;  // for the log
    std::string pack;  // of an asset pack
    fs::path path;     // the folder or archive it is in
};

// One file, laid over what is in `to`.
class Reader {
public:
    Reader(Table& to, bool own, bool hack) : to_(to), own_(own), hack_(hack) {}

    // Returns what is wrong with it, empty if nothing (what is right is used).
    std::string read(std::string_view text) {
        toml::table root;
        try {
            root = toml::parse(text);
        } catch (const toml::parse_error& e) {
            return "line " + std::to_string(e.source().begin.line) + ": " + std::string(e.description());
        }
        if (const auto version = root["version"].value<int64_t>(); version && *version > kVersion) return "It is for a newer HALBERD.";
        for (const auto& [key, node] : root) {
            const std::string name(key.str());
            const toml::table* t = node.as_table();
            if (name == "version") continue;
            if (t == nullptr) {
                wrong(node, "\"" + name + "\" is not known");
            } else if (name == "look") {
                look(*t, to_.look, {});
            } else if (name == "texture") {
                each(*t, [&](const std::string& id, const toml::table& v) { texture(id, v); });
            } else if (name == "model") {
                each(*t, [&](const std::string& id, const toml::table& v) { model(id, v); });
            } else if (name == "level") {
                each(*t, [&](const std::string& id, const toml::table& v) { level(id, v); });
            } else {
                wrong(node, "[" + name + "] is not known");
            }
        }
        return problem_;
    }

private:
    void wrong(const toml::node& at, const std::string& what) {
        if (problem_.empty()) problem_ = "line " + std::to_string(at.source().begin.line) + ": " + what;
    }
    template <typename F>
    void each(const toml::table& t, F&& f) {
        for (const auto& [key, node] : t) {
            if (const toml::table* v = node.as_table()) f(std::string(key.str()), *v);
            else wrong(node, "\"" + std::string(key.str()) + "\" has no [section]");
        }
    }
    static bool hex(const std::string& text, uint64_t& out) {
        const std::string_view digits = std::string_view(text).starts_with("0x") ? std::string_view(text).substr(2) : std::string_view(text);
        if (digits.empty() || digits.size() > 16 || digits.find_first_not_of("0123456789abcdefABCDEF") != digits.npos) return false;
        out = std::strtoull(std::string(digits).c_str(), nullptr, 16);
        return true;
    }

    // One value: true if it is there and right.
    bool number(const toml::node& node, float least, float most, float& out) {
        const auto v = node.value<double>();
        if (!v || node.is_boolean()) return wrong(node, "a number is needed here"), false;
        if (!(*v >= least && *v <= most)) {
            char text[64];
            snprintf(text, sizeof(text), "it has to be from %g to %g", least, most);
            return wrong(node, text), false;
        }
        out = float(*v);
        return true;
    }
    bool yes(const toml::node& node, bool& out) {
        if (!node.is_boolean()) return wrong(node, "true or false is needed here"), false;
        out = *node.value<bool>();
        return true;
    }
    bool color(const toml::node& node, uint32_t& out) {  // "#rrggbb" to 0xFFBBGGRR, "" to 0
        const auto v = node.value<std::string>();
        uint64_t rgb = 0;
        if (v && v->empty()) return out = 0, true;
        if (!v || v->size() != 7 || (*v)[0] != '#' || !hex(v->substr(1), rgb)) return wrong(node, "a colour is needed here, \"#rrggbb\""), false;
        out = 0xFF000000u | uint32_t((rgb & 0xFF) << 16 | (rgb & 0xFF00) | rgb >> 16);
        return true;
    }
    bool color(const toml::node& node, std::optional<std::array<float, 3>>& out) {
        uint32_t c = 0;
        if (!color(node, c)) return false;
        if (c == 0) return out.reset(), true;
        out = std::array<float, 3>{float(c & 0xFF) / 255.0f, float(c >> 8 & 0xFF) / 255.0f, float(c >> 16 & 0xFF) / 255.0f};
        return true;
    }

    // `other`: takes the keys that are not a look's; false for one it does not know either.
    void look(const toml::table& t, std::array<std::optional<float>, 6>& to, const std::function<bool(const std::string&, const toml::node&)>& other) {
        for (const auto& [key, node] : t) {
            const std::string name(key.str());
            const auto at = std::find(std::begin(kLookKeys), std::end(kLookKeys), name);
            float v = 0.0f;
            if (at != std::end(kLookKeys)) {
                if (number(node, 0.0f, 4.0f, v)) to[size_t(at - std::begin(kLookKeys))] = v;
            } else if (name != "name" && (!other || !other(name, node))) {
                wrong(node, "\"" + name + "\" is not known");
            }
        }
    }
    void texture(const std::string& id, const toml::table& t) {
        const bool scrambled = id.starts_with("scrambled-");
        uint64_t hash = 0;
        if (!hex(scrambled ? id.substr(10) : id, hash)) {
            const auto& names = halberd::assets::texture_names();
            if (names.empty()) return;  // (no ROM yet: poll() reads the files again)
            const auto known = names.find(id);
            if (known == names.end()) return wrong(t, "\"" + id + "\" is not a texture's name");
            hash = known->second;
        }
        Texture& to = (scrambled ? to_.scrambled : to_.textures)[hash];
        for (const auto& [key, node] : t) {
            const std::string_view name = key.str();
            if (name == "light") number(node, 0.0f, 20.0f, to.light);
            else if (name == "lamp") number(node, 0.0f, 20.0f, to.lamp);
            else if (name == "shine") number(node, 0.0f, 1.0f, to.shine);
            else if (name == "bend") number(node, 0.0f, 1.0f, to.bend);
            else if (name == "waves") number(node, 0.0f, 4.0f, to.waves);
            else if (name == "crystal") yes(node, to.crystal);
            else if (name == "halo") number(node, 0.0f, 20.0f, to.halo);
            else if (name == "color") color(node, to.color);
            else if (name != "name") wrong(node, "\"" + std::string(name) + "\" is not known");
        }
    }
    void model(const std::string& id, const toml::table& t) {
        uint64_t number_of = 0;
        if (!hex(id, number_of) || number_of > 0xFFFFFFFFu) return wrong(t, "\"" + id + "\" is not a model's id");
        Model& to = to_.models[uint32_t(number_of)];
        for (const auto& [key, node] : t) {
            const std::string_view name = key.str();
            float v = 0.0f;
            if (name == "light") number(node, 0.0f, 20.0f, to.light);
            else if (name == "effect_light") {
                if (number(node, 0.0f, 20.0f, v)) to.effect_light = v;
            } else if (name == "tint") color(node, to.tint);
            else if (name == "halo") number(node, 0.0f, 20.0f, to.halo);
            else if (name == "clear") yes(node, to.clear);
            else if (name == "color") color(node, to.color);
            else if (name != "name") wrong(node, "\"" + std::string(name) + "\" is not known");
        }
    }
    void level(const std::string& id, const toml::table& t) {
        const bool screen = std::find(std::begin(kScreens), std::end(kScreens), id) != std::end(kScreens);
        int world = 0, stage = 0, room = 0, end = 0;
        if (!screen) {
            const bool right = (sscanf(id.c_str(), "%d-%d%n", &world, &stage, &end) == 2 && size_t(end) == id.size()) ||
                               (sscanf(id.c_str(), "%d-%d-%d%n", &world, &stage, &room, &end) == 3 && size_t(end) == id.size());
            if (!right) return wrong(t, "\"" + id + "\" is not a level (\"4-2\", or \"4-2-3\" for its third room)");
            if (own_ && hack_) return;
        }
        Level& to = to_.levels[id];
        look(t, to.look, [&](const std::string& name, const toml::node& node) {
            bool on = false;
            if (name == "clouds") { if (yes(node, on)) to.clouds = on; }
            else if (name == "gems") { if (yes(node, on)) to.gems = on; }
            else if (name == "sea") { if (yes(node, on)) to.sea = on; }
            else if (name == "snow") { if (yes(node, on)) to.snow = on; }
            else if (name == "walls") { if (yes(node, on)) to.walls = on; }
            else if (name == "one_color") { if (float v = 0.0f; number(node, 0.0f, 1.0f, v)) to.one_color = v; }
            else if (name == "color_light") { if (float v = 0.0f; number(node, 0.0f, 20.0f, v)) to.color_light = v; }
            else if (name == "sky_color") color(node, to.sky_color);
            else if (name == "sun_color") color(node, to.sun_color);
            else return false;
            return true;
        });
    }

    Table& to_;
    const bool own_, hack_;
    std::string problem_;
};

fs::path as_path(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

// The files that count now, the first one the lowest.
std::vector<Source> sources() {
    std::vector<Source> list;
    for (const auto& [id, path] : halberd::mods_on()) list.push_back({"mod " + id, "", path});
    const std::vector<std::string>& packs = halberd::settings_for_menu().asset_packs;
    for (auto name = packs.rbegin(); name != packs.rend(); ++name) list.push_back({"pack " + *name, *name, halberd::assets::folder() / as_path(*name)});
    return list;
}

// When what a source is read from was changed (0: not there).
int64_t changed(const Source& s) {
    std::error_code ec;
    const fs::path file = fs::is_directory(s.path, ec) ? s.path / kFile : s.path;
    const auto time = fs::last_write_time(file, ec);
    return ec ? 0 : int64_t(time.time_since_epoch().count());
}

void load(const std::vector<Source>& list) {
    static uint64_t number = 0;
    auto t = std::make_shared<Table>();
    t->number = ++number;
    const bool hack = halberd::mods_rom_patched();
    if (const std::string why = Reader(*t, true, hack).read(kDefaults); !why.empty()) {
        fprintf(stderr, "[halberd] lighting: HALBERD's own: %s\n", why.c_str());
    }
    std::map<std::string, std::string> problems;
    std::set<std::string> have;
    for (const Source& s : list) {
        std::string text;
        if (!halberd::assets::read(s.path, kFile, text)) continue;
        const std::string why = Reader(*t, false, hack).read(text);
        fprintf(stdout, "[halberd] lighting: from %s%s%s\n", s.name.c_str(), why.empty() ? "" : ": ", why.c_str());
        if (s.pack.empty()) continue;
        have.insert(s.pack);
        if (!why.empty()) problems[s.pack] = std::string(kFile) + ", " + why;
    }
    fflush(stdout);
    std::lock_guard lock(g_mutex);
    g_table = std::move(t);
    g_problems = std::move(problems);
    g_have = std::move(have);
}

}  // namespace

std::shared_ptr<const Table> halberd::lighting::table() {
    std::lock_guard lock(g_mutex);
    if (g_table == nullptr) {
        auto t = std::make_shared<Table>();
        Reader(*t, true, false).read(kDefaults);
        g_table = std::move(t);
    }
    return g_table;
}

void halberd::lighting::poll() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point last{};
    static std::vector<std::pair<std::string, int64_t>> before;
    static bool read = false;
    if (Clock::now() - last < std::chrono::milliseconds(700)) return;
    last = Clock::now();
    const std::vector<Source> list = sources();
    std::vector<std::pair<std::string, int64_t>> now{{"ROM", halberd::rom_ready() ? 1 : 0}};
    for (const Source& s : list) now.emplace_back(s.name, changed(s));
    if (read && now == before) return;
    read = true;
    before = std::move(now);
    load(list);
}

std::string halberd::lighting::problem(const std::string& pack) {
    std::lock_guard lock(g_mutex);
    const auto it = g_problems.find(pack);
    return it == g_problems.end() ? "" : it->second;
}

bool halberd::lighting::has(const std::string& pack) {
    std::lock_guard lock(g_mutex);
    return g_have.count(pack) != 0;
}

void halberd::lighting::write_defaults() {
    std::error_code ec;
    fs::create_directories(assets::dump_folder(), ec);
    std::ofstream(assets::dump_folder() / kFile, std::ios::binary) << kDefaults;
}

uint64_t halberd::lighting::texture_id(const uint8_t* tmem, uint8_t fmt, uint8_t siz, uint16_t line, uint16_t at, uint8_t palette, uint16_t width,
                                       uint16_t height, uint32_t tlut) {
    alignas(8) uint8_t bytes[4096];
    for (uint32_t i = 0; i < sizeof(bytes); i++) bytes[i] = tmem[i ^ 3];
    RT64::LoadTile t = {};
    t.fmt = fmt, t.siz = siz, t.line = line, t.tmem = at, t.palette = palette;
    return RT64::TMEMHasher::hash(bytes, t, width, height, tlut, RT64::TMEMHasher::CurrentHashVersion);
}
