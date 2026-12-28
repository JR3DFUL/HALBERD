// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HALBERD's Windows installer: the player's ROMs. A chosen file is checked as
// HALBERD itself checks it (src/rom_image.cpp) and copied into the data folder,
// where HALBERD looks for it when it starts.

#include <windows.h>
#include <shlobj.h>

#include <fstream>

#include "files.hpp"
#include "rom_image.hpp"

namespace setup {
namespace {

// (src/app_state.cpp: Portable Mode's is beside the program)
fs::path data_folder(const fs::path& folder) {
    std::error_code ec;
    if (fs::exists(folder / L"portable.txt", ec)) return folder / L"halberd-data";
    PWSTR path = nullptr;
    fs::path data;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path))) data = fs::path(path) / L"halberd-recomp";
    CoTaskMemFree(path);
    return data;
}

bool keep(const fs::path& to, const std::vector<uint8_t>& rom) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    fs::path part = to;
    part += L".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(rom.data()), static_cast<std::streamsize>(rom.size()));
        out.close();
        if (!out.good()) return fs::remove(part, ec), false;
    }
    if (MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    fs::remove(part, ec);
    return false;
}

}  // namespace

Roms roms(const fs::path& folder) {
    const fs::path data = data_folder(folder);
    std::error_code a, b;
    const auto usa = fs::file_size(data / halberd::kUsaRomFile, a), japanese = fs::file_size(data / halberd::kJapaneseRomFile, b);
    return {!a && usa == 0x2000000, !b && japanese >= 0x1000000};
}

std::wstring add_roms(const fs::path& folder, const std::vector<fs::path>& chosen) {
    for (const fs::path& path : chosen) {
        const halberd::RomImage image = halberd::read_rom_image(path);
               if (!image.read) return L"That file could not be read.";
        if (image.order == nullptr) return image.zipped ? L"There is no N64 ROM in that .zip." : L"That is not an N64 ROM.";
        const bool usa = halberd::is_usa_rom(image.bytes);
        if (!usa && !halberd::is_japanese_rom(image.bytes)) return L"That is not the USA or Japanese game, or the file was changed.";
        if (!keep(data_folder(folder) / (usa ? halberd::kUsaRomFile : halberd::kJapaneseRomFile), image.bytes)) return L"The ROM could not be copied. Is the drive full, or HALBERD open?";
    }
    return L"";
}

}  // namespace setup
