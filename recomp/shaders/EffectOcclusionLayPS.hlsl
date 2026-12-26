// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: ambient occlusion onto the picture: the sixteen points
// around, those at about this pixel's distance (which takes the grain out).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position
#ifdef PT_SAMPLES
    , in uint s : SV_SampleIndex
#endif
    ) : SV_TARGET {
#ifndef PT_SAMPLES
    const uint s = 0u;
#endif
    const int2 c = int2(pos.xy);
    const float w = farOff(float2(c) + 0.5f, depthAt(c, s));
    const int2 base = (c - int2(gEffect.rect.xy) - 3) / 2;
    float sum = 0.0f, weight = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {  // (four at a time)
        const float2 at = (float2(base + int2(i & 1, i >> 1) * 2) + 1.0f) / gPass.size.xy;
        const float4 k = exp(abs(gFirst.GatherGreen(gLinear, at) - w) * (-60.0f / w)) + 1e-5f;
        sum += dot(gFirst.GatherRed(gLinear, at), k);
        weight += dot(k, 1.0f);
    }
    const float open = lerp(1.0f, sum / weight, gEffect.occlusion.y);
    return float4(open, open, open, 1.0f);
}
