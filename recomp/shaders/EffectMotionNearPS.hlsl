// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: motion blur: the least (xy) and the most (zw) that anything
// in a cell of the picture went, across and down (EffectMotionPS).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 texel = 1.0f / gPass.size.xy, from = float2(int2(pos.xy) * kMotionCell);
    float2 least = 1e4f, most = -1e4f;
    [loop]
    for (int i = 0; i < kMotionCell * kMotionCell / 4; i++) {
        const float2 at = min(from + float2(i % (kMotionCell / 2), i / (kMotionCell / 2)) * 2.0f + 1.0f, gPass.size.xy - 1.0f) * texel;
        const float4 x = gFirst.GatherRed(gLinear, at), y = gFirst.GatherGreen(gLinear, at);
        least = min(least, float2(min(min(x.x, x.y), min(x.z, x.w)), min(min(y.x, y.y), min(y.z, y.w))));
        most = max(most, float2(max(max(x.x, x.y), max(x.z, x.w)), max(max(y.x, y.y), max(y.z, y.w))));
    }
    return float4(least, most);
}
