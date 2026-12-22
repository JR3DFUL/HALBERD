// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom: the triangles that give off light, in the
// picture's own colour (EffectMotionVS.hlsl draws them), at half the size.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float depth = depthAt(c);
    // (A sea of lava may be drawn as a backdrop, without depth.)
    if ((depth < 1.0f) && (abs(pos.z - depth) > fwidth(pos.z) * 2.0f + 1e-6f)) {
        discard;
    }
    const float3 sum = colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1));
    return float4(sum * 0.25f * gPass.size.x, 1.0f);
}
