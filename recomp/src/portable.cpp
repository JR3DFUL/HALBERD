// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: portable mode from the menu. A portable.txt next to the
// program keeps everything in halberd-data/ beside it (app_state.cpp),
// which a player can also make by hand. The menu's switch makes or removes
// it as the program ends -- when the save and settings are written -- and
// takes the saves, settings, mods, cheats, filters and the ROM's copy
// along, so nothing seems lost. What is already there and newer stays; the
// folder left behind is not deleted.

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "halberd.hpp"

namespace {

namespace fs = std::filesystem;

std::atomic<int> g_wanted{-1};  // -1: as it is

// The data folder was chosen some other way (a command line, a launcher).
bool chosen_elsewhere() {
    std::error_code ec;
    return !fs::equivalent(halberd::options().data_dir, halberd::default_data_dir(), ec) ||
           std::getenv("HALBERD_DATA_DIR") != nullptr || std::getenv("RECOMPLAUNCHER_DATA") != nullptr;
}

bool can_write(const fs::path& folder) {
    const fs::path test = folder / "halberd-write-test.tmp";
    bool ok = false;
    {
        std::ofstream f(test);
        f << "x";
        ok = static_cast<bool>(f);
    }
    std::error_code ec;
    fs::remove(test, ec);
    return ok;
}

} // namespace

bool halberd::portable_now() {
    std::error_code ec;
    static const bool now = !chosen_elsewhere() && fs::exists(program_folder() / "portable.txt", ec);
    return now;
}

bool halberd::portable_wanted() {
    const int w = g_wanted.load();
    return w < 0 ? portable_now() : w == 1;
}

bool halberd::portable_can_switch(std::string& why) {
    static const bool elsewhere = chosen_elsewhere();
    if (elsewhere) why = "The data folder is set by the launcher or the command line.";
    return !elsewhere;
}

bool halberd::portable_request(bool on, std::string& why) {
    if (on != portable_now() && !can_write(program_folder())) {
        why = "HALBERD can't write to its own folder: " + program_folder().string();
        return false;
    }
    g_wanted.store(on ? 1 : 0);
    return true;
}

// At the end of the process, everything written.
void halberd::portable_finish() {
    static std::atomic<bool> done{false};
    if (portable_wanted() == portable_now() || done.exchange(true)) return;
    const bool on = portable_wanted();
    const fs::path from = options().data_dir;
    const fs::path to = on ? program_folder() / "halberd-data" : standard_data_dir();
    const fs::path marker = program_folder() / "portable.txt";
    std::error_code ec;
    fs::create_directories(to, ec);
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        const std::string name = entry.path().filename().string();
        if (name == "cache" || entry.path().extension() == ".log") continue;  // (made again)
        std::error_code copy_ec;
        fs::copy(entry.path(), to / name, fs::copy_options::recursive | fs::copy_options::update_existing, copy_ec);
        if (copy_ec) {
            fprintf(stderr, "[halberd] portable mode: could not copy %s: %s; left as it was\n", name.c_str(),
                    copy_ec.message().c_str());
            show_error("Portable mode was not changed: could not copy " + name + " (" + copy_ec.message() + ").");
            return;
        }
    }
    if (on) {
        std::ofstream f(marker);
        f << "HALBERD keeps its saves and settings in halberd-data next to this file.\n";
    } else {
        fs::remove(marker, ec);
    }
    fprintf(stdout, "[halberd] portable mode %s: saves and settings are in %s\n", on ? "on" : "off", to.string().c_str());
    fflush(stdout);
}
