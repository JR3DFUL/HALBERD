// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dump Assets (asset_dump.cpp): the game's textures and pictures as files,
// laid out as an asset pack is.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace halberd::assets {

// Starts it, on a thread of its own, into dump_folder().
void dump();
// How far it is, in percent; -1: not running.
int dump_progress();
// What it came to, for the menu ("" before one).
std::string dump_result();

// The names it gives the textures, with the hashes RT64 has for them. Read
// from the ROM the first time (part of a second).
const std::unordered_map<std::string, uint64_t>& texture_names();

}  // namespace halberd::assets
