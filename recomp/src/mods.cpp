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
// The mods HALBERD comes with (the folders in recomp/mods, ids "halberd_...")
// are listed like any other, and put in the mods folder at startup. What most of them do is built into the
// program: an "on" there and its options are copied into the settings the code
// reads (apply_included). Those with code of their own are always loaded, and
// ask whether they are on, so their switches work while the game runs too.
//
// Options from a text file: an option of theirs with "options_from" gets the
// names in that file of the mod's folder ("Name = ..." lines, # comments)
// after its own as the folder is put in place; the mod's code reads the rest
// of the picked one's line (halberd_option_line). A player's changes to such
// a file stay when HALBERD is updated.
//
// Which mods are on is settings.toml's [mods]: librecomp cannot switch a mod
// with code while the game runs, so a change to one waits there for the next
// start. A mod that fails to load is switched off, its reason kept for the
// menu, and the game is started again without it.
//
// ROM hacks have a folder of their own (romhacks), a page of their own in the
// menu, and are not librecomp's: a manifest, and patch.bps (the name
// N64ModernRuntime knows). The image the game code is made from is patched
// (mods_patch_rom), and librecomp's copy of the ROM in memory just before mods
// load (mods_patch_loaded_rom): librecomp would patch it as they load, but it
// reads the one it freed then for a mod with code. One at a time,
// with a save of its own (saves/<id>/). A .bps file put in the ROM hacks'
// folder (or in the mods folder, where they were before), or a folder with one
// and no mod.json, gets both. A mod with code may have a patch.bps too.

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <optional>
#include <memory>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "json/json.hpp"
#include "librecomp/game.hpp"
#include "librecomp/mods.hpp"
#include "librecomp/patcher.hpp"
#include "ultramodern/ultramodern.hpp"

#include "halberd.hpp"
#include "native_mods.hpp"
#include "online.hpp"
#include "settings.hpp"

namespace {

namespace fs = std::filesystem;
namespace rm = recomp::mods;

const std::string kModGame = halberd::kModGameId;

// The mods HALBERD comes with, as found in its folder (place_included).
struct Included {
    std::string id;
    fs::path folder;    // its name
    bool code = false;  // of its own, which librecomp loads (else it is in the program: native_mods.hpp)
    std::atomic<bool> on{false};  // for the game's thread
};
std::list<Included> g_included;

constexpr struct {
    const char *before, *now, *folder;  // ids, and its folder before
} kRenamed[] = {{"halberd_kirbys_movement", "halberd_kirby_tweaks", "kirbys-movement"},
                {"halberd_crystal_tracker", "halberd_hud_tweaks", "crystal-tracker"}};
bool renamed_folder(const fs::path& name) {
    return std::any_of(std::begin(kRenamed), std::end(kRenamed), [&](const auto& r) { return name == r.folder; });
}

std::atomic<uint32_t> g_changes{0};  // (mods_changes)

std::mutex g_mutex;  // the lists below (the menu's thread, the game's)
std::vector<halberd::ModInfo> g_mods;
std::atomic<bool> g_game_started{false};
std::atomic<bool> g_retry{false};
std::chrono::steady_clock::time_point g_retry_at;

// The ROM patch in the game code (mods_patch_rom), and why others are not.
constexpr const char* kPatchFile = "patch.bps";
constexpr const char* kPatchSays = "A ROM patch.";  // the description of one adopt_patch makes a mod of
std::string g_patch;  // its mod's id, "" none
std::vector<char> g_patch_bytes;
std::vector<std::pair<std::string, std::string>> g_patch_problems;  // id, why

Included* included(const std::string& id) {
    const auto it = std::find_if(g_included.begin(), g_included.end(), [&](const Included& m) { return id == m.id; });
    return it != g_included.end() ? &*it : nullptr;
}

fs::path mods_dir() {
    return halberd::online::state_dir() / "mods";
}

// The ROM hacks': each in a folder of its own, with a mod's manifest.
fs::path hacks_dir() {
    return halberd::options().data_dir / "romhacks";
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

std::string file_text(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream text;
    text << f.rdbuf();
    return text.str();
}

std::string manifest(const fs::path& folder) {
    return file_text(folder / "mod.json");
}

bool write_if_other(const fs::path& path, const std::string& text) {
    if (file_text(path) == text) return true;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
    return f.good();
}

// An options_from file's entries, for its mod's options.
struct OptionList {
    std::string file;
    size_t own = 0;  // the options before them
    std::vector<std::pair<std::string, std::string>> lines;  // name, the rest
    std::string problem;                                     // the first line left out
};
std::map<std::string, OptionList> g_option_lists;  // by mod (filled before the game starts)

std::string trimmed(const std::string& s) {
    const size_t from = s.find_first_not_of(" \t\r"), to = s.find_last_not_of(" \t\r");
    return from == std::string::npos ? "" : s.substr(from, to - from + 1);
}
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void read_option_list(OptionList& list, const fs::path& path, std::vector<std::string> names) {
    for (std::string& n : names) n = lower(n);
    std::string text = file_text(path);
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);  // (Notepad's mark)
    std::istringstream in(text);
    int number = 0;
    for (std::string line; std::getline(in, line);) {
        number++;
        line = trimmed(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t at = line.find('=');
        const std::string name = trimmed(line.substr(0, at));
        const bool taken = std::find(names.begin(), names.end(), lower(name)) != names.end();
        if (at == std::string::npos || name.empty() || taken) {
            if (list.problem.empty()) {
                list.problem = list.file + ", line " + std::to_string(number) + ": " + (taken ? "\"" + name + "\" is already there." : "it is not \"Name = ...\".");
            }
            continue;
        }
        names.push_back(lower(name));
        list.lines.emplace_back(name, trimmed(line.substr(at + 1)));
    }
    if (!list.problem.empty()) fprintf(stderr, "[halberd] mods: %s\n", list.problem.c_str());
}

// `ours` (a mod.json) with its options_from options filled.
std::string with_option_lists(const std::string& ours, const std::string& id, const fs::path& folder) {
    if (ours.find("\"options_from\"") == std::string::npos) return ours;
    nlohmann::ordered_json j = nlohmann::ordered_json::parse(ours, nullptr, false);
    if (!j.is_object()) return ours;
    OptionList list;
    for (auto& option : j["config_schema"]["options"]) {
        if (!option.contains("options_from")) continue;
        if (list.file.empty()) {  // (one a mod)
            const std::vector<std::string> own = option["options"].get<std::vector<std::string>>();
            list.file = option["options_from"].get<std::string>();
            list.own = own.size();
            read_option_list(list, folder / list.file, own);
        }
        for (const auto& [name, rest] : list.lines) option["options"].push_back(name);
    }
    g_option_lists[id] = std::move(list);
    return j.dump(4) + "\n";
}

bool ends_in_bps(std::string file) {
    std::transform(file.begin(), file.end(), file.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return file.size() > 4 && file.ends_with(".bps");
}

// "whispys_trials.bps" -> "Whispys Trials", as the menu has the others...
std::string patch_name(const std::string& file) {
    std::string name;
    for (char c : file.substr(0, file.size() - (ends_in_bps(file) ? 4 : 0))) {
        const bool first = name.empty() || name.back() == ' ';
        if (c != '_' && c != '-' && c != ' ') {
            name += first ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        } else if (!first) {
            name += ' ';
        }
    }
    while (!name.empty() && name.back() == ' ') name.pop_back();
    return name.empty() ? file : name;
}
// ... -> "whispys-trials", as their folders are.
std::string patch_folder(const std::string& file) {
    std::string folder = patch_name(file);
    for (char& c : folder) c = c == ' ' ? '-' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return folder;
}

// Whether the ROM hack at `from` (a .bps, or a mod's folder with one) is in
// the ROM hacks' folder already, under any name.
bool has_patch(const fs::path& from) {
    std::error_code ec;
    const fs::path file = fs::is_directory(from, ec) ? from / kPatchFile : from;
    if (!ends_in_bps(file.filename().string()) || !fs::exists(file, ec)) return false;
    const auto size = fs::file_size(file, ec);
    for (const auto& entry : fs::directory_iterator(hacks_dir(), ec)) {
        const fs::path other = entry.path() / kPatchFile;
        std::error_code none;
        if (fs::exists(other, none) && fs::file_size(other, none) == size && file_text(other) == file_text(file)) return true;
    }
    return false;
}

bool is_bps(const fs::path& path) {
    std::error_code ec;
    return ends_in_bps(path.filename().string()) && fs::is_regular_file(path, ec);
}

// The .bps files in a folder.
std::vector<fs::path> patches_in(const fs::path& folder) {
    std::error_code ec;
    std::vector<fs::path> patches;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (is_bps(entry.path())) patches.push_back(entry.path());
    }
    return patches;
}

// A ROM hack and nothing else: a .bps, or a folder with one and no mod's code.
bool is_hack(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_directory(path, ec)) return is_bps(path);
    return !fs::exists(path / "mod_binary.bin", ec) && (fs::exists(path / kPatchFile, ec) || patches_in(path).size() == 1);
}

// Those in the mods folder (where they were before they had their own).
void move_hacks() {
    std::error_code ec;
    fs::create_directories(hacks_dir(), ec);
    std::vector<fs::path> hacks;
    for (const auto& entry : fs::directory_iterator(halberd::options().data_dir / "mods", ec)) {
        if (is_hack(entry.path())) hacks.push_back(entry.path());
    }
    for (const fs::path& hack : hacks) {
        const fs::path to = hacks_dir() / hack.filename();
        if (fs::exists(to, ec)) continue;
        std::error_code moved;
        fs::rename(hack, to, moved);
        fprintf(moved ? stderr : stdout, "[halberd] ROM hacks: %s %s\n", moved ? "could not move" : "moved to its folder:", hack.filename().string().c_str());
    }
}

// An included mod's folder: its files as this program has them; a text file
// as the player left it, unless it is still as HALBERD put it there (a copy
// of that is kept in cache/mods).
bool place_folder(const Included& m, const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to, ec);
    bool ok = true;
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        const fs::path name = entry.path().filename();
        if (!entry.is_regular_file(ec)) continue;  // (its source)
        if (name.extension() != ".txt") {
            if (name != "mod.json") ok = write_if_other(to / name, file_text(entry.path())) && ok;
            continue;
        }
        const fs::path last = halberd::options().data_dir / "cache" / "mods" / m.folder / name;
        const std::string ours = file_text(entry.path());
        if (!fs::exists(to / name, ec) || file_text(to / name) == file_text(last)) ok = write_if_other(to / name, ours) && ok;
        fs::create_directories(last.parent_path(), ec);
        write_if_other(last, ours);
    }
    return write_if_other(to / "mod.json", with_option_lists(manifest(from), m.id, to)) && ok;
}

// The included mods' folders in the mods folder.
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
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        const nlohmann::json j = nlohmann::json::parse(manifest(entry.path()), nullptr, false);
        const std::string id = j.is_object() ? j.value("id", "") : "";
        if (!id.starts_with("halberd_") || renamed_folder(entry.path().filename())) continue;
        Included& m = g_included.emplace_back();
        m.id = id;
        m.folder = entry.path().filename();
        m.code = fs::exists(entry.path() / "mod_binary.bin", ec);
        fs::remove((mods_dir() / m.folder).concat(".nrm"), ec);  // (one it was before)
        if (!place_folder(m, entry.path(), mods_dir() / m.folder)) fprintf(stderr, "[halberd] mods: could not write %s\n", m.folder.string().c_str());
    }
    for (const auto& r : kRenamed) {
        if (manifest(mods_dir() / r.folder).find(r.before) != std::string::npos) fs::remove_all(mods_dir() / r.folder, ec);
    }
    // A mod the player put beside the program's own: into the mods folder.
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        const fs::path to = (is_hack(entry.path()) ? hacks_dir() : mods_dir()) / entry.path().filename();
        std::error_code copy_ec;
        if (renamed_folder(entry.path().filename())) continue;  // (left there by an older HALBERD)
        if (has_patch(entry.path())) continue;
        if (!fs::exists(to, copy_ec)) fs::copy(entry.path(), to, fs::copy_options::recursive, copy_ec);
    }
}

std::string patch_id(const std::string& stem) {
    std::string id = "patch_";
    for (unsigned char c : stem) id += std::isalnum(c) ? static_cast<char>(std::tolower(c)) : '_';
    return id;
}

// A manifest for the .bps in `folder` (named as `stem`), and its file name
// as librecomp wants it.
void adopt_patch(const fs::path& bps, const fs::path& folder, const std::string& stem) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path to = folder / kPatchFile;
    if (bps != to) fs::rename(bps, to, ec);
    if (ec) {
        fprintf(stderr, "[halberd] mods: could not move %s: %s\n", bps.string().c_str(), ec.message().c_str());
        return;
    }
    const nlohmann::ordered_json j = {
        {"game_id", kModGame},           {"id", patch_id(stem)},
        {"version", "1.0.0"},            {"display_name", patch_name(stem)},
        {"short_description", kPatchSays},     {"description", kPatchSays},
        {"authors", nlohmann::json::array()},  {"minimum_recomp_version", halberd::kVersion},
        {"enabled_by_default", false},
    };
    std::ofstream(folder / "mod.json", std::ios::binary) << j.dump(4) << "\n";
    fprintf(stdout, "[halberd] mods: %s is in the menu now: %s\n", bps.filename().string().c_str(), folder.string().c_str());
}

// A patch adopt_patch made a mod of: its folder and its name in the menu as
// the other mods have theirs (its id, and so its save, stays).
void tidy_patch(const fs::path& folder) {
    std::error_code ec;
    nlohmann::ordered_json j = nlohmann::ordered_json::parse(manifest(folder), nullptr, false);
    if (!j.is_object() || !fs::exists(folder / kPatchFile, ec) || j.value("description", "") != kPatchSays ||
        !j.value("id", "").starts_with("patch_")) return;
    const std::string name = j.value("display_name", "");
    if (patch_name(name) != name) {
        j["display_name"] = patch_name(name);
        std::ofstream(folder / "mod.json", std::ios::binary) << j.dump(4) << "\n";
    }
    const fs::path to = hacks_dir() / patch_folder(folder.filename().string());
    if (to != folder && (!fs::exists(to, ec) || fs::equivalent(to, folder, ec))) fs::rename(folder, to, ec);
}

// The same hack twice, each a mod adopt_patch made (an older HALBERD copied
// it in again as its folder's name changed): one goes, not one with a save.
void drop_twice() {
    struct Hack {
        fs::path folder;
        std::string id;
        bool save;
    };
    std::vector<Hack> hacks;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(hacks_dir(), ec)) {
        const nlohmann::json j = nlohmann::json::parse(manifest(entry.path()), nullptr, false);
        if (!j.is_object() || j.value("description", "") != kPatchSays || !fs::exists(entry.path() / kPatchFile, ec)) continue;
        const std::string id = j.value("id", "");
        if (id.starts_with("patch_")) hacks.push_back({entry.path(), id, fs::exists(halberd::options().data_dir / "saves" / id, ec)});
    }
    // First the ones to keep: with a save, then with the name tidy_patch gives.
    std::sort(hacks.begin(), hacks.end(), [](const Hack& a, const Hack& b) {
        const bool ta = patch_folder(a.folder.filename().string()) == a.folder.filename().string();
        const bool tb = patch_folder(b.folder.filename().string()) == b.folder.filename().string();
        return a.save != b.save ? a.save : ta != tb ? ta : a.folder < b.folder;
    });
    for (size_t i = 0; i < hacks.size(); i++) {
        for (size_t k = hacks.size() - 1; k > i; k--) {
            if ((hacks[k].save && hacks[k].id != hacks[i].id) || file_text(hacks[k].folder / kPatchFile) != file_text(hacks[i].folder / kPatchFile)) continue;
            fprintf(stdout, "[halberd] mods: %s is %s again: removed\n", hacks[k].folder.filename().string().c_str(), hacks[i].folder.filename().string().c_str());
            fs::remove_all(hacks[k].folder, ec);
            hacks.erase(hacks.begin() + static_cast<std::ptrdiff_t>(k));
        }
    }
}

void adopt_patches() {
    std::error_code ec;
    std::vector<fs::path> found;
    for (const auto& entry : fs::directory_iterator(hacks_dir(), ec)) found.push_back(entry.path());
    for (const fs::path& path : found) {
        if (is_bps(path)) {
            const fs::path folder = hacks_dir() / patch_folder(path.filename().string());
            if (!fs::exists(folder, ec)) adopt_patch(path, folder, path.stem().string());
        } else if (fs::is_directory(path, ec) && fs::exists(path / "mod.json", ec)) {
            tidy_patch(path);
        } else if (fs::is_directory(path, ec)) {
            const std::vector<fs::path> patches = patches_in(path);
            if (patches.size() != 1) continue;
            const std::string name = path.filename().string();
            adopt_patch(patches[0], path, ends_in_bps(name) ? path.stem().string() : name);
            tidy_patch(path);
        }
    }
}

uint32_t crc32(std::span<const uint8_t> data) {
    uint32_t crc = 0xFFFFFFFFu;
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c >> 1) ^ ((c & 1) != 0 ? 0xEDB88320u : 0u);
            t[i] = c;
        }
        return t;
    }();
    for (uint8_t b : data) crc = (crc >> 8) ^ table[(crc ^ b) & 0xFF];
    return crc ^ 0xFFFFFFFFu;
}

// "" if `rom` was patched into `out`.
std::string patch_into(std::span<const uint8_t> rom, const std::vector<char>& patch, std::vector<uint8_t>& out) {
    const std::span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(patch.data()), patch.size()};
    if (bytes.size() < 16 || std::string_view(patch.data(), 4) != "BPS1") return "This is not a BPS patch.";
    auto le32 = [&](size_t at) {
        return bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16 | static_cast<uint32_t>(bytes[at + 3]) << 24;
    };
    if (crc32(bytes.first(bytes.size() - 4)) != le32(bytes.size() - 4)) return "The patch file is damaged.";
    if (crc32(rom) != le32(bytes.size() - 12)) return "This patch is for a different ROM.";
    if (recomp::patcher::patch_rom(rom, bytes, out) != recomp::patcher::PatcherResult::Success ||
        crc32(out) != le32(bytes.size() - 8)) {
        return "The patch could not be applied.";
    }
    return "";
}

bool on(const char* mod) {
    const bool* s = setting(mod);
    if (s == nullptr || !*s) return false;
    return std::any_of(g_mods.begin(), g_mods.end(), [&](const halberd::ModInfo& m) { return m.id == mod; });
}

// A switch or an option changed: the included mods' switches, for the game's thread.
void apply_included() {
    for (Included& m : g_included) m.on.store(on(m.id.c_str()));
    g_changes++;
}

// Settings written before the included mods were mods ([enhancements]).
void take_old_settings(const std::string& id) {
    const halberd::Settings& s = halberd::settings();
    set_setting(id, false);
    for (const auto& old : s.old_mods) {
        if (old.mod != id) continue;
        if (old.option.empty()) {
            set_setting(id, std::get<bool>(old.value));
        } else {
            std::visit([&](auto v) { rm::set_mod_config_value(id, old.option, v); }, old.value);
        }
    }
    for (const auto& r : kRenamed) {
        if (const bool* was = setting(r.before); was != nullptr && id == r.now) set_setting(id, *was);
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
bool has_file(const fs::path& path, const char* name) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) return fs::exists(path / name, ec);
    std::ifstream f(path, std::ios::binary);
    std::stringstream bytes;
    bytes << f.rdbuf();
    return bytes.str().find(name) != std::string::npos;
}

// The ROM hacks' folder.
void list_hacks(std::vector<halberd::ModInfo>& list) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(hacks_dir(), ec)) {
        if (!fs::is_directory(entry.path(), ec)) continue;
        halberd::ModInfo m;
        m.hack_folder = entry.path();
        m.patch = m.only_patch = true;
        const nlohmann::json j = nlohmann::json::parse(manifest(entry.path()), nullptr, false, true);
        if (!j.is_object() || !j.contains("id") || !j["id"].is_string() || !fs::exists(entry.path() / kPatchFile, ec)) {
            m.name = entry.path().filename().string();
            m.usable = false;
            m.problem = "Its folder needs one .bps file.";
            list.push_back(std::move(m));
            continue;
        }
        const auto text = [&](const char* key) { return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string{}; };
        m.id = text("id");
        m.name = text("display_name").empty() ? m.id : text("display_name");
        m.version = text("version");
        if (j.contains("authors") && j["authors"].is_array()) {
            for (const auto& a : j["authors"]) {
                if (a.is_string()) m.authors += (m.authors.empty() ? "" : ", ") + a.get<std::string>();
            }
        }
        for (const auto& [id, why] : g_patch_problems) {
            if (id == m.id) m.problem = why;
        }
        list.push_back(std::move(m));
    }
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
        const Included* ours = included(d.mod_id);
        m.included = ours != nullptr;
        m.live = m.included || d.runtime_toggleable;
        m.loaded = ours != nullptr && ours->code;
        m.patch = has_file(rm::get_mod_filename(d.mod_id), kPatchFile);
        m.only_patch = m.patch && !has_file(rm::get_mod_filename(d.mod_id), "mod_binary.bin");
        for (const auto& [id, why] : g_patch_problems) {
            if (id == m.id) m.problem = why;
        }
        if (auto it = g_option_lists.find(m.id); it != g_option_lists.end()) m.note = it->second.problem;
        list.push_back(std::move(m));
    }
    list_hacks(list);
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    find_unopened(list);
    std::lock_guard lock{g_mutex};
    g_mods = std::move(list);
}

} // namespace

// Main thread, before the runtime starts (it opens the mods folder then).
void halberd::mods_prepare() {
    move_hacks();
    place_included();
    adopt_patches();
    drop_twice();
}

// Main thread, before the game code and the audio microcode are made from
// `image` (big-endian): with a mod that is a ROM patch on, patched.
void halberd::mods_patch_rom(std::vector<uint8_t>& image) {
    std::error_code ec;
    std::vector<fs::path> paths;
    if (online::in_session()) return;  // (only what comes with HALBERD)
    for (const fs::path& folder : {hacks_dir(), mods_dir()}) {
        for (const auto& entry : fs::directory_iterator(folder, ec)) paths.push_back(entry.path());
    }
    std::sort(paths.begin(), paths.end());
    for (const fs::path& path : paths) {
        std::unique_ptr<rm::ModFileHandle> files;
        rm::ModOpenError error{};
        if (fs::is_directory(path, ec)) {
            files = std::make_unique<rm::LooseModFileHandle>(path, error);
        } else if (path.extension() == ".nrm") {
            files = std::make_unique<rm::ZipModFileHandle>(path, error);
        }
        if (files == nullptr || error != rm::ModOpenError::Good || !files->file_exists(kPatchFile)) continue;
        bool exists = false;
        const std::vector<char> manifest = files->read_file("mod.json", exists);
        const nlohmann::json j = nlohmann::json::parse(manifest.begin(), manifest.end(), nullptr, false, true);
        if (!j.is_object() || !j.contains("id") || !j["id"].is_string()) continue;
        const std::string id = j["id"].get<std::string>();
        if (!mod_enabled(id)) continue;
        std::string why = "Only one ROM hack can be on.";
        if (g_patch.empty()) {
            std::vector<uint8_t> patched;
            g_patch_bytes = files->read_file(kPatchFile, exists);
            why = patch_into(image, g_patch_bytes, patched);
            if (why.empty()) {
                image = std::move(patched);
                g_patch = id;
                fprintf(stdout, "[halberd] mods: the ROM is patched in memory with %s (%zu MB)\n", id.c_str(), image.size() >> 20);
                continue;
            }
        }
        g_patch_problems.emplace_back(id, why);
        fprintf(stderr, "[halberd] mods: %s: %s\n", id.c_str(), why.c_str());
    }
}

// The runtime's thread, before mods load (again after one did not: patched already).
void halberd::mods_patch_loaded_rom() {
    if (g_patch.empty()) return;
    std::vector<uint8_t> patched;
    if (patch_into(recomp::get_rom(), g_patch_bytes, patched).empty()) recomp::set_rom_contents(std::move(patched));
}

// Main thread, just before the game starts: librecomp has opened the mods.
void halberd::mods_before_game() {
    list_mods();
    const std::vector<std::pair<std::string, bool>> before = settings().mods;
    for (const ModInfo& m : g_mods) {
        if (m.id.empty()) continue;
        if (online::in_session()) set_setting(m.id, m.usable && online::session_mod_allowed(m.id));  // (as the host has it)
        if (setting(m.id) == nullptr) {  // new here
            if (m.included) {
                take_old_settings(m.id);
            } else {
                set_setting(m.id, m.usable && m.hack_folder.empty() && rm::is_mod_enabled(m.id));  // (as its manifest says)
            }
        }
        if (!m.usable || (m.patch && m.id != g_patch)) set_setting(m.id, false);  // (the game code is without that patch)
    }
    if (settings().mods != before && !online::in_session()) {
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
            if (m.hack_folder.empty()) rm::enable_mod(m.id, (wanted && !m.only_patch) || m.loaded);  // (a patch is not librecomp's: mods_patch_loaded_rom)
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
    return std::any_of(g_mods.begin(), g_mods.end(), [](const ModInfo& m) { return m.loaded || (m.on_at_start && !m.live && !m.patch); });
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
            if (m.id.empty() || !(m.on_at_start || m.loaded) || line.rfind(m.name + ": ", 0) != 0) continue;
            m.problem = "Turned off: " + line.substr(m.name.size() + 2);
            m.loaded = false;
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
    if (!online::in_session()) save_settings_changes(options().settings_path, was, settings(), why);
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
    if (!g_patch.empty()) {  // a patched game's save is its own
        std::error_code ec;
        fs::create_directories(options().data_dir / "saves" / g_patch, ec);
        ultramodern::change_save_file(std::u8string(g_patch.begin(), g_patch.end()), kGameId);
    }
}

fs::path halberd::rom_hacks_folder() { return hacks_dir(); }

std::vector<halberd::ModInfo> halberd::mods_list() {
    std::lock_guard lock{g_mutex};
    return g_mods;
}

bool halberd::mods_rom_patched() {
    return !g_patch.empty();
}

std::vector<std::pair<std::string, fs::path>> halberd::mods_on() {
    std::vector<std::string> ids;
    const std::vector<std::string> ordered = mods_load_order();
    const std::vector<ModInfo> all = mods_list();
    for (const ModInfo& m : all) {
        if (m.id.empty() || !mod_enabled(m.id) || std::find(ordered.begin(), ordered.end(), m.id) != ordered.end()) continue;
        if (m.patch && m.id != g_patch) continue;
        ids.insert(m.id == g_patch ? ids.begin() : ids.end(), m.id);
    }
    ids.insert(ids.end(), ordered.rbegin(), ordered.rend());
    std::vector<std::pair<std::string, fs::path>> on;
    for (std::string& id : ids) {
        const auto hack = std::find_if(all.begin(), all.end(), [&](const ModInfo& m) { return m.id == id && !m.hack_folder.empty(); });
        const fs::path path = hack != all.end() ? hack->hack_folder : rm::get_mod_filename(id);
        on.emplace_back(std::move(id), path);
    }
    return on;
}

// The mods with code that are on, in the order they load.
std::vector<std::string> halberd::mods_load_order() {
    std::vector<std::pair<size_t, std::string>> list;
    {
        std::lock_guard lock{g_mutex};
        for (const ModInfo& m : g_mods) {
            if (!m.id.empty() && !m.live && !m.patch && mod_enabled(m.id)) list.emplace_back(rm::get_mod_order_index(m.id), m.id);
        }
    }
    std::sort(list.begin(), list.end());
    std::vector<std::string> ids;
    for (auto& [at, id] : list) ids.push_back(std::move(id));
    return ids;
}

uint32_t halberd::mods_changes() {
    return g_changes.load();
}

double halberd::mod_number(const std::string& id, const char* option, double otherwise) {
    const auto v = rm::get_mod_config_value(id, option);
    const double* d = std::get_if<double>(&v);
    return d != nullptr && std::isfinite(*d) ? *d : otherwise;
}

uint32_t halberd::mod_choice(const std::string& id, const char* option, uint32_t otherwise) {
    const auto v = rm::get_mod_config_value(id, option);
    const uint32_t* u = std::get_if<uint32_t>(&v);
    return u != nullptr ? *u : otherwise;
}

bool halberd::mod_flag(const std::string& id, const char* option, bool otherwise) {
    const auto v = rm::get_mod_config_value(id, option);
    const bool* b = std::get_if<bool>(&v);
    return b != nullptr ? *b : otherwise;
}

bool halberd::included_mod_on(const std::string& id) {
    if (const Included* m = included(id); m != nullptr) return m->on.load();
    const auto& native = native_mods();
    if (std::any_of(native.begin(), native.end(), [&](const NativeMod& m) { return m.id == id; })) return false;  // (its folder is not here)
    return true;  // (another's code is only loaded while it is on)
}

namespace {
// The line of an option's pick, on the game's thread; null for one of its own.
const std::pair<std::string, std::string>* picked_line(const std::string& id, const std::string& option) {
    const auto it = g_option_lists.find(id);
    const auto v = rm::get_mod_config_value(id, option);
    const uint32_t* n = std::get_if<uint32_t>(&v);
    if (it == g_option_lists.end() || n == nullptr || *n < it->second.own || *n - it->second.own >= it->second.lines.size()) return nullptr;
    return &it->second.lines[*n - it->second.own];
}
} // namespace

// (Online each player's Kirby color is their own PC's.)
static std::optional<halberd::online::Person> session_pick(const std::string& id, const std::string& option) {
    if (!halberd::online::in_session() || id != "halberd_kirby_colors" || option.size() != 2 || option[0] != 'p') return std::nullopt;
    return halberd::online::session_color(option[1] - '1');
}

uint32_t halberd::mod_option_pick(const std::string& id, const std::string& option, std::string* name, bool own) {
    if (const auto p = session_pick(id, option); p && !own) {
        if (name != nullptr) *name = p->color_name;
        return static_cast<uint32_t>(p->color);
    }
    const auto v = rm::get_mod_config_value(id, option);
    const uint32_t* n = std::get_if<uint32_t>(&v);
    if (n == nullptr) return 0;
    if (name == nullptr) return *n;
    for (const auto& o : rm::get_mod_config_schema(id).options) {
        const auto* e = o.id == option ? std::get_if<recomp::config::ConfigOptionEnum>(&o.variant) : nullptr;
        if (e == nullptr) continue;
        if (const auto at = e->find_option_from_value(*n); at != e->options.end()) *name = at->name;
    }
    return *n;
}

std::string halberd::mod_option_line(const std::string& id, const std::string& option, bool own) {
    if (const auto p = session_pick(id, option); p && !own) return p->color_line;
    const auto* line = picked_line(id, option);
    return line != nullptr ? line->second : "";
}

void halberd::mod_option_unread(const std::string& id, const std::string& option) {
    const auto* line = picked_line(id, option);
    if (line == nullptr) return;
    const std::string note = g_option_lists[id].file + ": \"" + line->first + "\" can't be read.";
    fprintf(stderr, "[halberd] mods: %s\n", note.c_str());
    std::lock_guard lock{g_mutex};
    for (ModInfo& m : g_mods) {
        if (m.id == id) m.note = note;
    }
}

bool halberd::mod_enabled(const std::string& id) {
    const bool* s = setting(id);
    return s != nullptr && *s;
}

void halberd::mod_set_enabled(const std::string& id, bool on) {
    {
        std::lock_guard lock{g_mutex};
        const bool patch = std::any_of(g_mods.begin(), g_mods.end(), [&](const ModInfo& m) { return m.id == id && m.patch; });
        for (ModInfo& m : g_mods) {
            if (on && patch && m.patch && m.id != id) set_setting(m.id, false);  // (one ROM patch at a time)
            if (m.id != id) continue;
            if (!m.usable) return;
            set_setting(id, on);
            if (m.live && !m.loaded) rm::enable_mod(id, on);
        }
    }
    apply_included();
}

namespace {
std::atomic<int64_t> g_options_changed{-1000000};
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
} // namespace

void halberd::mod_options_changed() {
    g_options_changed.store(now_ms());
    apply_included();
}

double halberd::mod_options_changed_ago() { return static_cast<double>(now_ms() - g_options_changed.load()) / 1000.0; }

// Before or after the next such mod in the load order.
void halberd::mod_move(const std::string& id, int by) {
    const std::vector<std::string> order = mods_load_order();
    const auto at = std::find(order.begin(), order.end(), id) - order.begin();
    if (at + by < 0 || at + by >= static_cast<std::ptrdiff_t>(order.size())) return;
    rm::set_mod_index(kModGame, id, rm::get_mod_order_index(order[static_cast<size_t>(at + by)]));
}
