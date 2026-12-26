// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field for see-through things: where any are
// (EffectGlassPS), by cells. r: how far out of focus the farthest out is;
// g, b: how much of what is behind them is blurred, the most and the least.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 texel = 1.0f / gPass.size.xy, from = float2(int2(pos.xy) * kGlassCell);
    const float2 last = float2(gPass.size.x * 0.5f, gPass.size.y) - 1.0f;
    float4 found = float4(0.0f, 0.0f, 1.0f, 0.0f);
    [unroll]
    for (int i = 0; i < kGlassCell * kGlassCell / 4; i++) {
        const float2 at = min(from + float2(i % (kGlassCell / 2), i / (kGlassCell / 2)) * 2.0f + 1.0f, last);
        const float4 out_of_focus = gFirst.GatherAlpha(gLinear, at * texel), blurred = gFirst.GatherAlpha(gLinear, (at + float2(gPass.size.x * 0.5f, 0.0f)) * texel);
        found.r = max(found.r, max(max(out_of_focus.x, out_of_focus.y), max(out_of_focus.z, out_of_focus.w)));
        found.g = max(found.g, max(max(blurred.x, blurred.y), max(blurred.z, blurred.w)));
        found.b = min(found.b, min(min(blurred.x, blurred.y), min(blurred.z, blurred.w)));
    }
    return found;
}
