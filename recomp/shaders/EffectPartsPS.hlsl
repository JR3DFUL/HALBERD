// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel, first: which material each pixel is of (a number
// from 1 on; less than 0: something the game shades as round). The scene's
// triangles (EffectMotionVS.hlsl), where they left their depth.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const float depth = depthAt(int2(pos.xy));
    if (abs(pos.z - depth) > fwidth(pos.z) * 2.0f + 1e-6f) {
        discard;
    }
    return float4(gPass.size.x, 0.0f, 0.0f, 1.0f);
}
