// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: the blur, a disc of points
// around, each as far as it is out of focus itself (what is sharp does not
// spread).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 texel = 1.0f / gPass.size.xy;
    const float4 centre = gFirst.Load(int3(int2(pos.xy), 0));
    const float most = gEffect.focus.y * 0.5f;  // (of these, half as large, pixels)
    const float own = centre.a * most;
    if (own < 0.25f) {  // (EffectBlurLayPS leaves these as they are)
        return centre;
    }
    float3 sum = centre.rgb;
    float weight = 1.0f;
    const int count = int(clamp(own * own * 1.5f, 8.0f, 40.0f));  // (each is of some two pixels: as many as the disc has)
    const float turn = grain(pos.xy) * 6.2831853f;
    float2 way = float2(cos(turn), sin(turn));
    [loop]
    for (int i = 0; i < count; i++, way = turned(way)) {
        const float r = sqrt((float(i) + 0.5f) / float(count)) * own;
        const float4 v = gFirst.SampleLevel(gLinear, (pos.xy + way * r) * texel, 0.0f);
        const float k = saturate(v.a * most - r * 0.5f + 0.5f) + 1e-4f;
        sum += v.rgb * k;
        weight += k;
    }
    return float4(sum / weight, centre.a);
}
