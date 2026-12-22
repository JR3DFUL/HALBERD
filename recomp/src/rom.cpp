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
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "miniz.h"
#include "xxHash/xxh3.h"

#include "halberd.hpp"

namespace {

std::vector<uint8_t> read_file(const std::filesystem::path& path) {
    std::vector<uint8_t> out;
    std::ifstream f{path, std::ios::binary};
    if (!f.good()) {
        return out;
    }
    f.seekg(0, std::ios::end);
    std::streamoff size = f.tellg();
    if (size <= 0 || size > 128 * 1024 * 1024) {
        return out;
    }
    out.resize(static_cast<size_t>(size));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(out.data()), size);
    if (!f.good()) {
        out.clear();
    }
    return out;
}

// Normalises to big-endian (.z64) order in place. Returns the order found,
// or nullptr if the first word is not an N64 header.
const char* normalise_byte_order(std::vector<uint8_t>& rom) {
    if (rom.size() < 0x1000) {
        return nullptr;
    }
    rom.resize((rom.size() + 3) & ~size_t(3));
    const uint8_t* p = rom.data();
    if (p[0] == 0x80 && p[1] == 0x37 && p[2] == 0x12 && p[3] == 0x40) {
        return "z64";
    }
    if (p[0] == 0x37 && p[1] == 0x80 && p[2] == 0x40 && p[3] == 0x12) {
        for (size_t i = 0; i < rom.size(); i += 2) {
            std::swap(rom[i], rom[i + 1]);
        }
        return "v64";
    }
    if (p[0] == 0x40 && p[1] == 0x12 && p[2] == 0x37 && p[3] == 0x80) {
        for (size_t i = 0; i < rom.size(); i += 4) {
            std::swap(rom[i], rom[i + 3]);
            std::swap(rom[i + 1], rom[i + 2]);
        }
        return "n64";
    }
    return nullptr;
}

bool n64_magic(const uint8_t* p) {
    return (p[0] == 0x80 && p[1] == 0x37 && p[2] == 0x12 && p[3] == 0x40) ||
           (p[0] == 0x37 && p[1] == 0x80 && p[2] == 0x40 && p[3] == 0x12) ||
           (p[0] == 0x40 && p[1] == 0x12 && p[2] == 0x37 && p[3] == 0x80);
}

bool is_zip(const std::vector<uint8_t>& data) {
    return data.size() >= 4 && data[0] == 'P' && data[1] == 'K' && data[2] == 3 && data[3] == 4;
}

// A .zip holding the ROM (how many people keep their dumps): replaces `data`
// with the first entry that is an N64 image, decompressed in memory (miniz,
// which librecomp already links for mods). False if there is none.
bool unzip_rom(std::vector<uint8_t>& data, std::string& entry_name) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, data.data(), data.size(), 0)) {
        return false;
    }
    std::vector<uint8_t> rom;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip) && rom.empty(); i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory || st.m_uncomp_size < 0x1000 ||
            st.m_uncomp_size > 128 * 1024 * 1024) {
            continue;
        }
        std::vector<uint8_t> buf(static_cast<size_t>(st.m_uncomp_size));
        if (mz_zip_reader_extract_to_mem(&zip, i, buf.data(), buf.size(), 0) && n64_magic(buf.data())) {
            rom = std::move(buf);
            entry_name = st.m_filename;
        }
    }
    mz_zip_reader_end(&zip);
    if (rom.empty()) {
        return false;
    }
    data = std::move(rom);
    return true;
}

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

std::vector<uint8_t> halberd::read_rom(const std::filesystem::path& path) {
    std::vector<uint8_t> rom = read_file(path);
    std::string entry;
    if ((is_zip(rom) && !unzip_rom(rom, entry)) || normalise_byte_order(rom) == nullptr) rom.clear();
    return rom;
}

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
    out.push_back(opt.data_dir / (std::string(reinterpret_cast<const char*>(kGameId)) + ".z64"));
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
        std::vector<uint8_t> rom = read_file(path);
        if (rom.empty()) {
            why += "could not read " + path.string() + "\n";
            continue;
        }
        std::string zip_entry;
        const bool zipped = is_zip(rom);
        if (zipped && !unzip_rom(rom, zip_entry)) {
            why += path.string() + " is a .zip with no N64 ROM inside\n";
            continue;
        }
        const char* order = normalise_byte_order(rom);
        if (order == nullptr) {
            why += path.string() + " is not an N64 ROM image\n";
            continue;
        }
        RomInfo info;
        info.path = path;
        info.byte_order = order;
        info.sha1 = sha1_hex(rom.data(), rom.size());
        if (info.sha1 != kExpectedRomSha1) {
            why += path.string() + ": sha1 " + info.sha1 + " (" + order +
                   ") is not the US Kirby 64 dump " + kExpectedRomSha1 + "\n";
            continue;
        }
        info.xxh3 = XXH3_64bits(rom.data(), rom.size());
        if (zipped) {
            // librecomp reads the ROM from a file and keeps its own copy:
            // hand it the unpacked image, removed again once it has.
            info.byte_order = std::string(order) + " in .zip (" + zip_entry + ")";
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
