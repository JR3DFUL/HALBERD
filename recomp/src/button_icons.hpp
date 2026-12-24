// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: pictures of keys and controller buttons for the menu
// (button_icons.cpp).

#pragma once

#include <string>

#include "imgui/imgui.h"

namespace halberd::icons {

// The picture of a name in button_icons.inc, -1 if there is none.
int find(const std::string& name);
// Square, `size` high, the middle of its left side at `left`.
void draw(ImDrawList* dl, int icon, ImVec2 left, float size);

} // namespace halberd::icons
