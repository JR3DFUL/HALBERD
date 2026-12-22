// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mods written in C++ (native_mods.hpp).

#include "native_mods.hpp"

#include <utility>

namespace {

std::vector<halberd::NativeMod>& list() {  // (their files' own start-up adds to it)
    static std::vector<halberd::NativeMod> mods;
    return mods;
}

} // namespace

const std::vector<halberd::NativeMod>& halberd::native_mods() {
    return list();
}

halberd::AddNativeMod::AddNativeMod(NativeMod mod) {
    list().push_back(std::move(mod));
}
