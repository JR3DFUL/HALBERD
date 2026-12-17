// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the one call into xBRZ (texture_upscale.cpp). Built with
// xBRZ as a library of its own (CMakeLists.txt), so xBRZ's "config.h" and
// N64Recomp's never share an include path.

#include <cstddef>
#include <cstdint>

#include "xbrz.h"

namespace halberd {

// src: width x height pixels 0xAARRGGBB; dst: (width * factor) x (height * factor).
void xbrz_scale(int factor, const uint32_t* src, uint32_t* dst, int width, int height) {
    xbrz::scale(static_cast<size_t>(factor), src, dst, width, height, xbrz::ColorFormat::ARGB);
}

}  // namespace halberd
