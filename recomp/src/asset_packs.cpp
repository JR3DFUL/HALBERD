// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: [assets] packs, texture packs from <data dir>/asset_packs,
// each a folder or a .zip / .rtz in it, loaded with RT64's own texture
// replacements (RT64 unmodified). A pack is one of RT64's (it has an
// rt64.json), or its textures are named as Dump Assets names them
// (asset_dump.cpp) or as RT64 does (<hash>.v5.png), in any subfolders: those
// are added to what RT64 found here, so nothing is ever written into a pack.
// Its whole pictures are picture_packs.cpp's. The texture filter's own pack
// (texture_upscale.cpp) goes under all of them.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "common/rt64_filesystem_zip.h"
#include "hle/rt64_application.h"
#include "json/json.hpp"

#include "asset_dump.hpp"
#include "asset_packs.hpp"
#include "halberd.hpp"
#include "lighting.hpp"
#include "model_packs.hpp"
#include "picture_packs.hpp"
#include "settings.hpp"
#include "sound_packs.hpp"

namespace {

namespace fs = std::filesystem;

constexpr const char* kNothing = "Nothing for the game found in it.";
std::map<std::string, std::string> g_problems;  // by pack, from the last load

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::vector<std::string>& packs_on() {
    return halberd::settings_for_menu().asset_packs;
}

std::string name_of(const fs::path& path) {
    const std::u8string name = path.filename().u8string();
    return {name.begin(), name.end()};
}

fs::path path_of(const std::string& name) {
    return halberd::assets::folder() / fs::path(std::u8string(name.begin(), name.end()));
}

// A pack's folder inside it ("" the top): where its rt64.json is, for one
// zipped or unpacked with a folder around it.
std::string base_of(const std::vector<std::string>& files) {
    std::string best;
    bool found = false;
    for (const std::string& path : files) {
        const size_t slash = path.rfind('/');
        const std::string dir = slash == std::string::npos ? "" : path.substr(0, slash);
        if (path.substr(slash == std::string::npos ? 0 : slash + 1) != RT64::ReplacementDatabaseFilename) continue;
        if (!found || dir.size() < best.size()) best = dir;
        found = true;
    }
    return best;
}

// Every file of a pack, by its path in it; false: it can't be opened.
bool files_of(const fs::path& path, std::vector<std::string>& files) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code type_ec;
            if (!it->is_regular_file(type_ec)) continue;
            const std::u8string inside = it->path().lexically_relative(path).generic_u8string();
            files.emplace_back(inside.begin(), inside.end());
        }
        return !ec;
    }
    const std::unique_ptr<RT64::FileSystem> zip = RT64::FileSystemZip::create(path, "");
    if (zip == nullptr) return false;
    for (const std::string& file : *zip) files.push_back(file);
    return true;
}

// "<16 hex digits>.<anything>.png" or .dds
bool named_by_hash(const std::string& path, uint64_t& hash) {
    const std::string name = path.substr(path.rfind('/') + 1);  // (none: npos + 1 is 0)
    if (name.size() < 20 || name[16] != '.') return false;
    if (!std::all_of(name.begin(), name.begin() + 16, [](unsigned char c) { return std::isxdigit(c) != 0; })) return false;
    const std::string tail = lower(name.substr(name.size() - 4));
    return (tail == ".png" || tail == ".dds") && sscanf(name.c_str(), "%16" SCNx64, &hash) == 1;
}

// "100DA_100DB_32x32.png": the name Dump Assets gives a texture.
bool named_as_dumped(const std::string& path, std::string& name) {
    name = path.substr(path.rfind('/') + 1);
    if (name.size() < 8) return false;
    const std::string tail = lower(name.substr(name.size() - 4));
    if (tail != ".png" && tail != ".dds") return false;
    name.resize(name.size() - 4);
    const size_t size = name.find('x');
    return size != std::string::npos && size > 0 && std::isdigit(static_cast<unsigned char>(name[size - 1])) != 0 && name.find('_') < size;
}

// The textures of file system `i` that no rt64.json lists: named by their
// hash, or as Dump Assets names them. Returns all its files.
std::vector<std::string> add_named(RT64::ReplacementMap& map, uint32_t i) {
    auto& found = map.fileSystemResolvedPaths[i];
    std::vector<std::string> files;
    for (const std::string& file : *map.fileSystems[i]) files.push_back(file);
    for (const std::string& file : files) {
        const std::string path = RT64::FileSystem::toForwardSlashes(file);
        uint64_t hash = 0;
        std::string name;
        if (!named_by_hash(path, hash)) {
            if (!named_as_dumped(path, name)) continue;
            const auto& names = halberd::assets::texture_names();
            const auto known = names.find(name);
            if (known == names.end()) continue;
            hash = known->second;
        }
        using Operation = RT64::ReplacementOperation;
        using Shift = RT64::ReplacementShift;
        found.try_emplace(hash, RT64::ReplacementResolvedPath{i, hash, path, Operation::Stream, Operation::Stream, Shift::None, Shift::None});
    }
    if (map.fileSystemHashVersions[i] == 0 && !found.empty()) {
        const uint32_t version = RT64::ReplacementConfiguration().hashVersion;
        map.fileSystemHashVersions[i] = version;
        auto& versions = map.resolvedHashVersions;
        if (std::find(versions.begin(), versions.end(), version) == versions.end()) versions.push_back(version);
    }
    return files;
}

// The packs in the folder, by name.
std::vector<std::string> read_folder() {
    std::vector<std::string> there;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(halberd::assets::folder(), ec)) {
        std::error_code type_ec;
        const std::string name = name_of(e.path()), end = lower(name_of(e.path().extension()));
        if (name.empty() || name[0] == '.') continue;
        if (e.is_directory(type_ec) || end == ".zip" || end == RT64::ReplacementPackExtension) there.push_back(name);
    }
    std::sort(there.begin(), there.end(), [](const auto& a, const auto& b) { return lower(a) < lower(b); });
    return there;
}

}  // namespace

namespace halberd::assets {

fs::path folder() { return options().data_dir / "asset_packs"; }
fs::path dump_folder() { return options().data_dir / "asset_dump"; }

std::vector<Pack> list() {
    using Clock = std::chrono::steady_clock;
    static std::vector<std::string> in_folder;
    static Clock::time_point read{};
    if (Clock::now() - read > std::chrono::seconds(1)) {
        in_folder = read_folder();
        read = Clock::now();
    }
    std::vector<std::string> there = in_folder;
    std::vector<Pack> packs;
    for (const std::string& name : packs_on()) {
        const auto at = std::find(there.begin(), there.end(), name);
        if (at == there.end()) continue;  // (gone: its place is kept)
        const auto why = g_problems.find(name);
        std::string problem = why == g_problems.end() ? "" : why->second;
        if (problem.empty()) problem = sound_packs::problem(name);
        if (problem.empty()) problem = model_packs::problem(name);
        if (lighting::has(name) && (problem.empty() || problem == kNothing)) problem = lighting::problem(name);
        packs.push_back({name, true, std::move(problem)});
        there.erase(at);
    }
    for (const std::string& name : there) packs.push_back({name, false, ""});
    return packs;
}

void set_on(const std::string& name, bool on) {
    std::vector<std::string>& packs = packs_on();
    std::erase(packs, name);
    if (on) packs.insert(packs.begin(), name);
}

void swap(const std::string& a, const std::string& b) {
    std::vector<std::string>& packs = packs_on();
    const auto i = std::find(packs.begin(), packs.end(), a), j = std::find(packs.begin(), packs.end(), b);
    if (i != packs.end() && j != packs.end()) std::iter_swap(i, j);
}

void load(RT64::TextureCache& cache, const fs::path& under) {
    g_problems.clear();
    pictures::clear();
    std::vector<RT64::ReplacementDirectory> dirs;
    std::vector<std::string> names;
    std::vector<sound_packs::Source> more;
    std::set<std::string> with_more;
    // RT64 takes the last one that has a texture: from the bottom up.
    if (!under.empty()) {
        dirs.emplace_back(under);
        names.emplace_back();
    }
    const std::vector<std::string>& on = packs_on();
    for (auto name = on.rbegin(); name != on.rend(); ++name) {
        const fs::path path = path_of(*name);
        std::vector<std::string> files;
        std::error_code ec;
        if (!fs::exists(path, ec)) continue;
        if (!files_of(path, files)) {
            g_problems[*name] = "It can't be opened.";
            continue;
        }
        const std::string base = base_of(files);
        if (sound_packs::count(files) + model_packs::count(files) > 0) with_more.insert(*name), more.push_back({*name, path, files});
        if (fs::is_directory(path, ec)) dirs.emplace_back(path / fs::path(std::u8string(base.begin(), base.end())));
        else dirs.emplace_back(path, base);
        names.push_back(*name);
    }
    model_packs::load(more);
    sound_packs::load(std::move(more));
    if (dirs.empty()) {
        cache.clearReplacementDirectories();
        return;
    }
    if (!cache.loadReplacementDirectories(dirs)) {
        fprintf(stderr, "[halberd] assets: the packs could not be loaded\n");
        return;
    }
    {
        std::unique_lock lock(cache.textureMapMutex);
        RT64::ReplacementMap& map = cache.textureMap.replacementMap;
        for (uint32_t i = 0; i < dirs.size(); i++) {
            if (names[i].empty()) continue;
            const std::vector<std::string> files = add_named(map, i);
            const size_t count = map.fileSystemResolvedPaths[i].size(), whole = pictures::add_pack(map, i, files);
            if (count + whole == 0 && with_more.count(names[i]) == 0) g_problems[names[i]] = kNothing;
            fprintf(stdout, "[halberd] assets: %s, %zu textures and %zu pictures\n", names[i].c_str(), count, whole);
        }
        fflush(stdout);
        if (!under.empty()) {
            // RT64 adds replacements only while one folder is loaded; the
            // filter's is the first here, which is the one it adds to.
            std::vector<uint8_t> text;
            if (map.fileSystems[0]->load(RT64::ReplacementDatabaseFilename, text)) {
                try {
                    map.directoryDatabase = nlohmann::json::parse(text.begin(), text.end()).get<RT64::ReplacementDatabase>();
                } catch (const std::exception&) {
                    map.directoryDatabase = {};
                }
            }
            map.fileSystemIsDirectory = true;
        }
    }
    cache.reloadReplacements(true);
}

bool add_under(RT64::TextureCache& cache, uint64_t hash, const std::string& file) {
    {
        std::unique_lock lock(cache.textureMapMutex);
        RT64::ReplacementMap& map = cache.textureMap.replacementMap;
        for (size_t i = 1; i < map.fileSystemResolvedPaths.size(); i++) {
            if (map.fileSystemResolvedPaths[i].count(hash) == 0) continue;
            // A pack has this one: only noted, for when the pack is off.
            RT64::ReplacementTexture texture;
            texture.hashes.rt64 = RT64::ReplacementDatabase::hashToString(hash);
            texture.path = RT64::ReplacementDatabase::removeKnownExtension(file);
            texture.shift = RT64::ReplacementShift::None;
            map.directoryDatabase.addReplacement(texture);
            return true;
        }
    }
    return cache.addReplacement(hash, file, RT64::ReplacementShift::None);
}

bool read_file(const fs::path& pack, const std::string& file, std::vector<uint8_t>& bytes) {
    std::error_code ec;
    if (fs::is_directory(pack, ec)) {
        std::ifstream in(pack / fs::path(std::u8string(file.begin(), file.end())), std::ios::binary);
        if (!in) return false;
        bytes.assign(std::istreambuf_iterator<char>(in), {});
        return true;
    }
    const std::unique_ptr<RT64::FileSystem> zip = RT64::FileSystemZip::create(pack, "");
    return zip != nullptr && zip->load(file, bytes);
}

bool read(const fs::path& pack, const char* file, std::string& text) {
    std::error_code ec;
    if (fs::is_directory(pack, ec)) {
        std::ifstream in(pack / file, std::ios::binary);
        if (!in) return false;
        text.assign(std::istreambuf_iterator<char>(in), {});
        return true;
    }
    if (!fs::is_regular_file(pack, ec)) return false;
    const std::unique_ptr<RT64::FileSystem> zip = RT64::FileSystemZip::create(pack, "");
    if (zip == nullptr) return false;
    std::string best;
    for (const std::string& path : *zip) {
        const std::string in = RT64::FileSystem::toForwardSlashes(path);
        if (in.substr(in.rfind('/') + 1) == file && (best.empty() || path.size() < best.size())) best = path;
    }
    std::vector<uint8_t> bytes;
    if (best.empty() || !zip->load(best, bytes)) return false;
    text.assign(bytes.begin(), bytes.end());
    return true;
}

}  // namespace halberd::assets
