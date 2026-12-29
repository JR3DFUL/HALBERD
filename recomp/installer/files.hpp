// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What HALBERD's Windows installer does (files.cpp, updates.cpp); how it looks is
// window.cpp.

#pragma once

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace setup {

namespace fs = std::filesystem;

struct Installed {  // what Windows has noted of an installed HALBERD
    bool there = false;
    fs::path folder;
    std::wstring version;
};
Installed installed();

fs::path usual_folder();                  // for this Windows user: no administrator needed
fs::path in_own_folder(const fs::path& chosen);  // a chosen folder, or HALBERD in it
bool has_files();                         // this .exe carries HALBERD (else it is the one that stays in its folder)
bool shortcut_there(bool desktop);

struct Progress {
    std::atomic<float> part{0.0f};
    std::atomic<bool> stop{false};  // (until files are replaced)
};

struct Wish {
    fs::path folder;
    bool start_menu = true;
    bool desktop = false;
};
// Empty when done, else what is wrong, for the player.
std::wstring install(const Wish& wish, Progress& progress);
std::wstring uninstall(const fs::path& folder, bool and_data, Progress& progress);

// A release on GitHub. version is empty when none is newer.
struct Release {
    std::wstring version, url;
    std::string sha256;
};
bool newer(const std::wstring& than, Release& latest);  // false: GitHub did not answer
std::wstring get(const Release& release, fs::path& file, Progress& progress);  // as install
bool start_installer(const fs::path& file);  // it goes ahead by itself
void open_notes(const Release& release);     // in the browser

std::wstring wide(std::string_view s);  // UTF-8
std::string narrow(const std::wstring& w);

// The player's ROMs, which HALBERD keeps copies of in its data folder (roms.cpp).
struct Roms {
    bool usa = false, japanese = false;
};
Roms roms(const fs::path& folder);  // for HALBERD in `folder`
std::wstring add_roms(const fs::path& folder, const std::vector<fs::path>& chosen);  // empty, or what is wrong

fs::path own_exe();
void start_game(const fs::path& folder);

}  // namespace setup

enum class Task {
    kInstall,
    kInstallNow,  // without asking: an update that was asked for
    kManage,      // it is installed: updates, play, remove
    kRemove,
};
int show_window(Task task);  // window.cpp
