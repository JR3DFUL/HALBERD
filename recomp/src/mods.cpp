// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mods.
//
// Everything that changes the game is a folder (or an .nrm file) in
// <data dir>/mods with a mod.json, the manifest N64ModernRuntime reads: id,
// name, version, authors, dependencies, options. librecomp opens them, keeps
// their options and order, and loads their code; this file decides which are
// on, tells the menu about them, and keeps one that fails from stopping the
// game.
//
// The mods HALBERD comes with (recomp/mods) are listed like any other. Their
// folders are put in the mods folder at startup; what they do is built into
// the program, so an "on" there and its options are copied into the settings
// the code reads (apply_included). They hold no code of their own.
//
// Which mods are on is settings.toml's [mods]: librecomp cannot switch a mod
// with code while the game runs, so a change to one waits there for the next
// start. A mod that fails to load is switched off, its reason kept for the
// menu, and the game is started again without it.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "librecomp/game.hpp"
#include "librecomp/mods.hpp"

#include "halberd.hpp"
#include "settings.hpp"

namespace {

namespace fs = std::filesystem;
namespace rm = recomp::mods;

const std::string kModGame = halberd::kModGameId;

// The mods HALBERD comes with: id, folder in recomp/mods.
struct Included {
    const char* id;
    const char* folder;
};
constexpr const char* kCoop = "halberd_co_op";
constexpr const char* kTweaks = "halberd_kirby_tweaks";
constexpr const char* kTweaksBefore = "halberd_kirbys_movement";  // its id at first, folder kirbys-movement
constexpr const char* kCrystals = "halberd_crystal_tracker";
constexpr const char* kBosses = "halberd_boss_battles_extended";
constexpr const char* kBack = "halberd_back_to_main_menu";
constexpr Included kIncluded[] = {
    {kCoop, "co-op"},
    {kTweaks, "kirby-tweaks"},
    {kCrystals, "crystal-tracker"},
    {kBosses, "boss-battles-extended"},
    {kBack, "back-to-main-menu"},
};

std::mutex g_mutex;  // the lists below (the menu's thread, the game's)
std::vector<halberd::ModInfo> g_mods;
std::atomic<bool> g_game_started{false};
std::atomic<bool> g_retry{false};
std::chrono::steady_clock::time_point g_retry_at;

bool included(const std::string& id) {
    return std::any_of(std::begin(kIncluded), std::end(kIncluded), [&](const Included& m) { return id == m.id; });
}

fs::path mods_dir() {
    return halberd::options().data_dir / "mods";
}

bool* setting(const std::string& id) {
    for (auto& [name, on] : halberd::settings_for_menu().mods) {
        if (name == id) return &on;
    }
    return nullptr;
}

void set_setting(const std::string& id, bool on) {
    if (bool* s = setting(id); s != nullptr) {
        *s = on;
    } else {
        halberd::settings_for_menu().mods.emplace_back(id, on);
    }
}

std::string manifest(const fs::path& folder) {
    std::ifstream f(folder / "mod.json", std::ios::binary);
    std::stringstream text;
    text << f.rdbuf();
    return text.str();
}

// The included mods' folders in the mods folder: put there when missing or
// not as this program has them.
void place_included() {
    const fs::path exe = halberd::executable_dir();
    fs::path from;
    std::error_code ec;
    for (const fs::path& d : {exe / "mods", exe / ".." / "Resources" / "mods", exe / ".." / "share" / "halberd-recomp" / "mods"}) {
        if (fs::is_directory(d, ec)) {
            from = d;
            break;
        }
    }
    fs::create_directories(mods_dir(), ec);
    if (from.empty()) {
        fprintf(stderr, "[halberd] mods: the program's own mods folder is missing\n");
        return;
    }
    for (const Included& m : kIncluded) {
        const std::string ours = manifest(from / m.folder);
        if (ours.empty() || manifest(mods_dir() / m.folder) == ours) continue;
        fs::copy(from / m.folder, mods_dir() / m.folder,
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) fprintf(stderr, "[halberd] mods: could not write %s: %s\n", m.folder, ec.message().c_str());
    }
    if (manifest(mods_dir() / "kirbys-movement").find(kTweaksBefore) != std::string::npos) {
        fs::remove_all(mods_dir() / "kirbys-movement", ec);  // (kirby-tweaks now)
    }
    // A mod the player put beside the program's own: into the mods folder.
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        const fs::path to = mods_dir() / entry.path().filename();
        std::error_code copy_ec;
        if (entry.path().filename() == "kirbys-movement") continue;  // (left there by an older HALBERD)
        if (!fs::exists(to, copy_ec)) fs::copy(entry.path(), to, fs::copy_options::recursive, copy_ec);
    }
}

double number(const char* mod, const char* option, double otherwise) {
    const auto v = rm::get_mod_config_value(mod, option);
    const double* d = std::get_if<double>(&v);
    return d != nullptr && std::isfinite(*d) ? *d : otherwise;
}

bool flag(const char* mod, const char* option, bool otherwise) {
    const auto v = rm::get_mod_config_value(mod, option);
    const bool* b = std::get_if<bool>(&v);
    return b != nullptr ? *b : otherwise;
}

bool on(const char* mod) {
    const bool* s = setting(mod);
    if (s == nullptr || !*s) return false;
    return std::any_of(g_mods.begin(), g_mods.end(), [&](const halberd::ModInfo& m) { return m.id == mod; });
}

// The included mods' switches and options, into the settings their code reads.
void apply_included() {
    halberd::Settings& s = halberd::settings_for_menu();
    const halberd::Settings& d = halberd::default_settings();
    s.coop = on(kCoop);
    s.coop_deaths_use_lives = flag(kCoop, "deaths_use_lives", d.coop_deaths_use_lives);
    s.coop_leave_on_unplug = flag(kCoop, "leave_on_unplug", d.coop_leave_on_unplug);
    s.coop_boss_scale = static_cast<int>(std::clamp(std::lround(number(kCoop, "boss_health", d.coop_boss_scale)), 0l, 400l));
    s.coop_friendly_fire = flag(kCoop, "friendly_fire", d.coop_friendly_fire);
    s.coop_flight_exhaustion = static_cast<int>(std::clamp(std::lround(number(kCoop, "flight_exhaustion", d.coop_flight_exhaustion)), 0l, 400l));
    s.kirby_speed_enabled = on(kTweaks);
    s.kirby_speed = std::clamp(number(kTweaks, "speed", d.kirby_speed), 1.0, 3.0);
    s.kirby_max_health = on(kTweaks) ? static_cast<int>(std::clamp(std::lround(number(kTweaks, "max_health", d.kirby_max_health)), 1l, 6l))
                                     : d.kirby_max_health;
    s.crystal_tracker = on(kCrystals);
    s.boss_battles_more = !on(kBosses) ? 0
                                       : (flag(kBosses, "waddle_doo", true) ? 1 : 0) + (flag(kBosses, "adeleine", true) ? 2 : 0) +
                                             (flag(kBosses, "dedede", true) ? 4 : 0);
    s.planets_back = on(kBack);
    s.boss_battles_random = on(kBosses) && flag(kBosses, "random_order", false);
}

// Settings written before the included mods were mods ([enhancements]).
void take_old_settings(const std::string& id) {
    const halberd::Settings& s = halberd::settings();
    if (id == kCoop) {
        set_setting(id, s.coop);
        rm::set_mod_config_value(id, "deaths_use_lives", s.coop_deaths_use_lives);
        rm::set_mod_config_value(id, "boss_health", static_cast<double>(s.coop_boss_scale));
        rm::set_mod_config_value(id, "friendly_fire", s.coop_friendly_fire);
        rm::set_mod_config_value(id, "flight_exhaustion", static_cast<double>(s.coop_flight_exhaustion));
    } else if (id == kTweaks) {
        const bool* before = setting(kTweaksBefore);
        set_setting(id, before != nullptr ? *before : s.kirby_speed_enabled);
        rm::set_mod_config_value(id, "speed", s.kirby_speed);
    } else if (id == kCrystals) {
        set_setting(id, s.crystal_tracker);
    } else {
        set_setting(id, false);
    }
}

// Files and folders librecomp could not open are only in its log: ask it
// again, on the side, for the reasons.
void find_unopened(std::vector<halberd::ModInfo>& list) {
    rm::ModContext probe;
    probe.register_game(kModGame);
    for (const rm::ModOpenErrorDetails& e : probe.scan_mod_folder(mods_dir())) {
        halberd::ModInfo m;
        m.name = e.mod_path.stem().string();
        m.usable = false;
        m.problem = rm::error_to_string(e.error) + (e.error_param.empty() ? "" : " (" + e.error_param + ")");
        fprintf(stderr, "[halberd] mods: %s: %s\n", m.name.c_str(), m.problem.c_str());
        list.push_back(std::move(m));
    }
}

// In a folder, or by name in an .nrm's (a zip's) list of files.
bool has_rom_patch(const fs::path& path) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) return fs::exists(path / "patch.bps", ec);
    std::ifstream f(path, std::ios::binary);
    std::stringstream bytes;
    bytes << f.rdbuf();
    return bytes.str().find("patch.bps") != std::string::npos;
}

void list_mods() {
    std::vector<halberd::ModInfo> list;
    for (const rm::ModDetails& d : rm::get_all_mod_details(kModGame)) {
        halberd::ModInfo m;
        m.id = d.mod_id;
        m.name = d.display_name;
        m.version = d.version.to_string();
        for (const std::string& a : d.authors) m.authors += (m.authors.empty() ? "" : ", ") + a;
        m.description = d.short_description.empty() ? d.description : d.short_description;
        m.included = included(d.mod_id);
        m.live = m.included || d.runtime_toggleable;
        // A ROM patch would only reach the data: the code is recompiled from
        // the ROM as it is, before mods load.
        if (has_rom_patch(rm::get_mod_filename(d.mod_id))) {
            m.usable = false;
            m.problem = "ROM patches are not supported yet.";
        }
        list.push_back(std::move(m));
    }
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    find_unopened(list);
    std::lock_guard lock{g_mutex};
    g_mods = std::move(list);
}

} // namespace

// Main thread, before the runtime starts (it opens the mods folder then).
void halberd::mods_prepare() {
    place_included();
}

// Main thread, just before the game starts: librecomp has opened the mods.
void halberd::mods_before_game() {
    list_mods();
    const std::vector<std::pair<std::string, bool>> before = settings().mods;
    for (const ModInfo& m : g_mods) {
        if (m.id.empty()) continue;
        if (setting(m.id) == nullptr) {  // new here
            if (m.included) {
                take_old_settings(m.id);
            } else {
                set_setting(m.id, m.usable && rm::is_mod_enabled(m.id));  // (as its manifest says)
            }
        }
        if (!m.usable) set_setting(m.id, false);
    }
    if (settings().mods != before) {
        Settings was = settings();
        was.mods = before;
        std::string why;
        if (!save_settings_changes(options().settings_path, was, settings(), why)) {
            fprintf(stderr, "[halberd] mods: could not save settings: %s\n", why.c_str());
        }
    }
    int count = 0;
    {
        std::lock_guard lock{g_mutex};
        for (ModInfo& m : g_mods) {
            if (m.id.empty()) continue;
            const bool wanted = *setting(m.id);
            rm::enable_mod(m.id, wanted);
            m.on_at_start = wanted;
            if (wanted) {
                count++;
                fprintf(stdout, "[halberd] mods: %s %s is on\n", m.name.c_str(), m.version.c_str());
            }
        }
    }
    fprintf(stdout, "[halberd] mods: %d of %zu on\n", count, g_mods.size());
    fflush(stdout);
    apply_included();
}

bool halberd::mods_with_code() {
    std::lock_guard lock{g_mutex};
    return std::any_of(g_mods.begin(), g_mods.end(), [](const ModInfo& m) { return m.on_at_start && !m.live; });
}

// librecomp's report of mods that did not load ("Error loading mods:", then
// "<name>: <why>" lines): those are switched off and the game started again.
// True if `message` was one.
bool halberd::mods_load_failed(const std::string& message) {
    if (message.rfind("Error loading mods:", 0) != 0) return false;
    std::lock_guard lock{g_mutex};
    bool found = false;
    std::istringstream lines(message);
    for (std::string line; std::getline(lines, line);) {
        for (ModInfo& m : g_mods) {
            if (m.id.empty() || !m.on_at_start || line.rfind(m.name + ": ", 0) != 0) continue;
            m.problem = "Turned off: " + line.substr(m.name.size() + 2);
            m.on_at_start = false;
            set_setting(m.id, false);
            rm::enable_mod(m.id, false);
            fprintf(stderr, "[halberd] mods: %s is off: %s\n", m.name.c_str(), line.c_str() + m.name.size() + 2);
            found = true;
        }
    }
    if (!found) {
        // librecomp does not say whose hook did not work. Leave out the last
        // mod with code; if it still does not start, that was not it: it is
        // on again from the next start, and the one before it is tried.
        static std::string suspect;
        std::string why;
        std::istringstream again(message);
        for (std::string line; std::getline(again, line);) {
            const size_t at = line.find_first_not_of(": ");
            if (at != std::string::npos && line.rfind("Error loading mods", 0) != 0) why = line.substr(at);
        }
        for (ModInfo& m : g_mods) {
            if (m.id.empty() || m.id != suspect) continue;
            m.problem = "Off until HALBERD is started again: another mod did not load.";
            set_setting(m.id, true);
        }
        suspect.clear();
        for (size_t k = g_mods.size(); k-- > 0;) {
            ModInfo& m = g_mods[k];
            if (m.live || !m.on_at_start) continue;
            m.problem = "Turned off: " + (why.empty() ? "it did not load." : why);
            m.on_at_start = false;
            set_setting(m.id, false);
            rm::enable_mod(m.id, false);
            suspect = m.id;
            fprintf(stderr, "[halberd] mods: %s is off: %s\n", m.name.c_str(), why.c_str());
            break;
        }
    }
    Settings was = settings();
    for (auto& [id, on] : was.mods) on = !on;  // (all written)
    std::string why;
    save_settings_changes(options().settings_path, was, settings(), why);
    g_retry_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    g_retry.store(true);
    return true;
}

// Main thread, every frame: start the game again after a failed mod (once
// librecomp waits for a start again; it does not say when, so until it runs).
bool halberd::mods_retry_start() {
    if (!g_retry.load() || g_game_started.load() || std::chrono::steady_clock::now() < g_retry_at) return false;
    g_retry_at = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    return true;
}

void halberd::mods_game_starts() {
    g_game_started.store(true);
    g_retry.store(false);
}

std::vector<halberd::ModInfo> halberd::mods_list() {
    std::lock_guard lock{g_mutex};
    return g_mods;
}

// The mods with code that are on, in the order they load.
std::vector<std::string> halberd::mods_load_order() {
    std::vector<std::pair<size_t, std::string>> list;
    {
        std::lock_guard lock{g_mutex};
        for (const ModInfo& m : g_mods) {
            if (!m.id.empty() && !m.live && mod_enabled(m.id)) list.emplace_back(rm::get_mod_order_index(m.id), m.id);
        }
    }
    std::sort(list.begin(), list.end());
    std::vector<std::string> ids;
    for (auto& [at, id] : list) ids.push_back(std::move(id));
    return ids;
}

bool halberd::mod_enabled(const std::string& id) {
    const bool* s = setting(id);
    return s != nullptr && *s;
}

void halberd::mod_set_enabled(const std::string& id, bool on) {
    {
        std::lock_guard lock{g_mutex};
        for (ModInfo& m : g_mods) {
            if (m.id != id) continue;
            if (!m.usable) return;
            set_setting(id, on);
            if (m.live) rm::enable_mod(id, on);
        }
    }
    apply_included();
}

void halberd::mod_options_changed() {
    apply_included();
}

// Before or after the next such mod in the load order.
void halberd::mod_move(const std::string& id, int by) {
    const std::vector<std::string> order = mods_load_order();
    const auto at = std::find(order.begin(), order.end(), id) - order.begin();
    if (at + by < 0 || at + by >= static_cast<std::ptrdiff_t>(order.size())) return;
    rm::set_mod_index(kModGame, id, rm::get_mod_order_index(order[static_cast<size_t>(at + by)]));
}
