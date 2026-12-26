// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things: the blur of both parts
// of EffectGlassPS, as far as they are out of focus, over their outline too.
// The picture with them only of what is out of focus behind them as well:
// what is sharp there does not spread.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 size = float2(gPass.size.x * 0.5f, gPass.size.y);  // of either part
    const bool whole = pos.x >= size.x;
    const float2 here = float2(pos.x - (whole ? size.x : 0.0f), pos.y), texel = 1.0f / gPass.size.xy;
    const float shift = whole ? size.x : 0.0f;
    const float2 last = size - 0.5f;
    const float4 centre = gFirst.Load(int3(int2(pos.xy), 0));
    const float most = gEffect.focus.y * 0.5f;  // (of these, half as large, pixels)
    const float turn = grain(here) * 6.2831853f;
    const float2 first = float2(cos(turn), sin(turn));
    // Whether anything see-through is near enough, and which part is of use (EffectGlassLayPS).
    const float4 near_it = gSecond.Load(int3(int2(here) / kGlassCell, 0));
    if ((near_it.r * most < 0.25f) || (whole && (near_it.g <= 0.0f))) {
        return 0.0f;
    }
    // How far what reaches here is out of focus.
    float own = gFirst.Load(int3(int2(here), 0)).a * most;
    float2 way = first;
    [loop]
    for (int k = 0; k < 12; k++, way = turned(way)) {
        const float r = sqrt((float(k) + 0.5f) / 12.0f) * most;
        const float reach = gFirst.SampleLevel(gLinear, clamp(here + way * r, 0.5f, last) * texel, 0.0f).a * most;
        own = (reach >= r) ? max(own, reach) : own;
    }
    const float out_of_focus = own / max(most, 1e-3f);
    if ((own < 0.25f) || (!whole && (near_it.b >= 1.0f))) {
        return float4(centre.rgb, whole ? centre.a : out_of_focus);
    }
    const float mine = whole ? centre.a + 1e-3f : 1.0f;
    float3 sum = centre.rgb * mine;
    float weight = mine;
    const int count = int(clamp(own * own * 1.5f, 8.0f, 40.0f));
    way = first;
    [loop]
    for (int i = 0; i < count; i++, way = turned(way)) {
        const float r = sqrt((float(i) + 0.5f) / float(count)) * own;
        const float2 at = clamp(here + way * r, 0.5f, last) + float2(shift, 0.0f);
        const float4 v = gFirst.SampleLevel(gLinear, at * texel, 0.0f);
        const float w = whole ? v.a + 1e-3f : 1.0f;
        sum += v.rgb * w;
        weight += w;
    }
    return float4(sum / weight, whole ? centre.a : out_of_focus);
}
