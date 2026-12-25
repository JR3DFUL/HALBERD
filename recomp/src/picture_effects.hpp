// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: effects on the game's 3D picture (Display > Effects):
// ambient occlusion and edge bevel on the solid scene; motion blur, depth of field and
// bloom on all of it, under the HUD (picture_tap.hpp).

#pragma once

#include <cstdint>

namespace halberd::tap {
struct Picture;
}

namespace halberd::effects {

bool wanted();  // any is on
// RT64's workload thread (picture_tap.cpp).
void scene_drawn(const tap::Picture& picture);
void all_drawn(const tap::Picture& picture);
bool field();  // the picture being drawn has depth of field
// Whether some of a frame's triangles (RT64's number of it) are see-through parts of the level itself.
bool of_level(uint64_t workload, uint32_t first, uint32_t count);
// As RT64 ends, its threads done.
void shutdown();

}  // namespace halberd::effects
