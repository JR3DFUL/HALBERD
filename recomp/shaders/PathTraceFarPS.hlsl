// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, the depth of a level's far side
// (PathTraceFarVS.hlsl); 1 where it is not lit.

float4 PSMain(in float4 pos : SV_Position, in float none : TEXCOORD0) : SV_TARGET {
    return float4((none > 0.5f) ? 1.0f : pos.z, 0.0f, 0.0f, 1.0f);
}
