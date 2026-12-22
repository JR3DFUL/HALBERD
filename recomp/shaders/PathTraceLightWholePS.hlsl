// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: PathTraceLightPS.hlsl for a picture with several samples a
// pixel: the pixels that are all of one surface, lit once.

#define PT_SAMPLES
#define PT_WHOLE
#include "PathTraceLightPS.hlsl"
