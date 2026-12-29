// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Finding and checking the Kirby 64 ROM.
//
// The ROM is checked against the SHA-1 the decomp matches
// (kirby64.yaml: 6cea2d46b929a3bb347b060a77fccc83526fb855). librecomp keys
// its stored copy on an XXH3-64 hash instead; that hash is computed here from
// the same verified bytes, so HALBERD never has to carry a second constant.

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "xxHash/xxh3.h"

#include "halberd.hpp"

namespace {

const char* const kCandidateNames[] = {
    "baserom.us.z64",
    "kirby64.us.z64",
    "kirby64.z64",
    "Kirby64.z64",
    "kirby.us.z64",
    "baserom.us.v64",
    "baserom.us.n64",
};

} // namespace

std::vector<std::filesystem::path> halberd::rom_search_paths() {
    std::vector<std::filesystem::path> out;
    const Options& opt = options();
    if (opt.rom_path) {
        out.push_back(*opt.rom_path);
        return out;  // an explicit path is the only candidate
    }
    if (const char* env = std::getenv("KIRBY_ROM"); env != nullptr && env[0] != '\0') {
        out.emplace_back(env);
    }
    std::vector<std::filesystem::path> dirs = {executable_dir()};
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    if (!ec && cwd != executable_dir()) {
        dirs.push_back(cwd);
    }
    for (const auto& dir : dirs) {
        for (const char* name : kCandidateNames) {
            out.push_back(dir / name);
        }
    }
    // The copy librecomp stored on an earlier run.
    out.push_back(opt.data_dir / kUsaRomFile);
    return out;
}

std::optional<halberd::RomInfo> halberd::find_rom(std::string& why) {
    why.clear();
    for (const auto& path : rom_search_paths()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            if (options().rom_path) {
                why = "ROM not found: " + path.string();
            }
            continue;
        }
        RomImage image = read_rom_image(path);
        std::vector<uint8_t>& rom = image.bytes;
        if (image.order == nullptr) {
            why += !image.read ? "could not read " + path.string() + "\n" : path.string() + (image.zipped ? " is a .zip with no N64 ROM inside\n" : " is not an N64 ROM image\n");
            continue;
        }
        RomInfo info;
        info.path = path;
        info.byte_order = image.order;
        info.sha1 = sha1_hex(rom.data(), rom.size());
        if (info.sha1 != kExpectedRomSha1) {
            why += path.string() + ": sha1 " + info.sha1 + " (" + image.order +
                   ") is not the US Kirby 64 dump " + kExpectedRomSha1 + "\n";
            continue;
        }
        info.xxh3 = XXH3_64bits(rom.data(), rom.size());
        if (image.zipped) {
            // librecomp reads the ROM from a file and keeps its own copy:
            // hand it the unpacked image, removed again once it has.
            info.byte_order = std::string(image.order) + " in .zip (" + image.entry + ")";
            std::error_code ec;
            std::filesystem::create_directories(options().data_dir, ec);
            info.path = options().data_dir / "rom-from-zip.z64";
            std::ofstream out{info.path, std::ios::binary | std::ios::trunc};
            out.write(reinterpret_cast<const char*>(rom.data()), static_cast<std::streamsize>(rom.size()));
            if (!out.good()) {
                why += "could not unpack " + path.string() + " into " + info.path.string() + "\n";
                continue;
            }
            info.unpacked = true;
        }
        std::string name(reinterpret_cast<const char*>(rom.data()) + 0x20, 20);
        while (!name.empty() && (name.back() == ' ' || name.back() == '\0')) {
            name.pop_back();
        }
        info.internal_name = name;
        info.image = std::move(rom);
        return info;
    }
    if (why.empty()) {
        why = "no ROM found";
    }
    return std::nullopt;
}
