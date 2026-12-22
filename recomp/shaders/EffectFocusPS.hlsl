// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: the picture at half its size and, in the alpha, how far each point is out of focus (part of the most).
// Without the see-through things in focus (EffectNearerPS, gFirst): they are not to blur.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float3 sum = colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1));
    return float4(max(sum * 0.25f - gFirst.Load(int3(int2(pos.xy), 0)).rgb, 0.0f), outOfFocus(farOff(float2(c) + 1.0f, depthAt(c + 1))));
}
