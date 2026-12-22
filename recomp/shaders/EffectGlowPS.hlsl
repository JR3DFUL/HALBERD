// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom: the triangles that give off light, in the
// picture's own colour (EffectMotionVS.hlsl draws them).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const float depth = depthAt(int2(pos.xy));
    // (A sea of lava may be drawn as a backdrop, without depth.)
    if ((depth < 1.0f) && (abs(pos.z - depth) > fwidth(pos.z) * 2.0f + 1e-6f)) {
        discard;
    }
    return float4(colorAt(int2(pos.xy)) * gPass.size.x, 1.0f);
}
