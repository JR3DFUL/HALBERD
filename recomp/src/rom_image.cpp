// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading a Kirby 64 ROM the player chose: for the game (rom.cpp, japanese.cpp)
// and for the Windows installer (installer/), so both take the same files.

#include "rom_image.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <utility>

#include "miniz.h"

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

}  // namespace

halberd::RomImage halberd::read_rom_image(const std::filesystem::path& path) {
    RomImage image;
    image.bytes = read_file(path);
    image.read = !image.bytes.empty();
    image.zipped = is_zip(image.bytes);
    if (image.zipped && !unzip_rom(image.bytes, image.entry)) return image;
    image.order = normalise_byte_order(image.bytes);
    return image;
}

bool halberd::is_usa_rom(const std::vector<uint8_t>& rom) { return sha1_hex(rom.data(), rom.size()) == kExpectedRomSha1; }
bool halberd::is_japanese_rom(const std::vector<uint8_t>& rom) { return rom.size() >= 0x1000000 && std::memcmp(rom.data() + 0x3B, "NK4J", 4) == 0; }
