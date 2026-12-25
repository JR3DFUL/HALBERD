// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the edge bevel onto the picture: what EffectBevelPS found at
// the pixels around on the same thing, smoothed.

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
    float2 sum = 0.0f;
    float weight = 0.0f;
    [unroll]
    for (int y = -2; y <= 2; y++) {
        [unroll]
        for (int x = -2; x <= 2; x++) {
            const int2 q = clamp(c + int2(x, y), int2(gEffect.rect.xy), int2(gEffect.rect.zw) - 1);
            const float off = abs(farOff(float2(q) + 0.5f, depthAt(q)) - w) / w;
            const float k = exp(-off * 60.0f - float(x * x + y * y) * 0.22f) + 1e-6f;
            sum += gFirst.Load(int3(q, 0)).rg * k;
            weight += k;
        }
    }
    sum /= weight;
    const float3 color = gSecond.Load(int3(c, 0)).rgb;
    // (Never past white: a pale face stays a face.)
    return float4((1.0f - color) * saturate(color * sum.x * 1.6f + (color * 0.6f + 0.15f) * sum.y * 0.5f), 1.0f);
}
