// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: see-through things (ice, glass, glows),
// which the picture's depth does not have, are as sharp as where they are.
// Their triangles (EffectMotionVS.hlsl) into an image of their own: how
// much is in focus (alpha), and as much of what they changed in the picture.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float depth = depthAt(c);
    if ((depth < 1.0f) && (pos.z > depth + fwidth(pos.z) * 2.0f + 1e-6f)) {
        discard;
    }
    const float3 sum = colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1));
    const float sharp = 1.0f - outOfFocus(farOff(float2(c) + 1.0f, pos.z));
    return float4((sum * 0.25f - gFirst.Load(int3(int2(pos.xy), 0)).rgb) * sharp, sharp);
}
