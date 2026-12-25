// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the edge bevel onto the picture: what EffectBevelPS made, and
// where it could not tell (a pixel on the corner itself), what it made of the
// pixels around on the same thing.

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
    const float4 made = gFirst.Load(int3(c, 0));
    float3 sum = 0.0f;
    float weight = 0.0f, all = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; y++) {
        [unroll]
        for (int x = -1; x <= 1; x++) {
            const int2 q = clamp(c + int2(x, y), int2(gEffect.rect.xy), int2(gEffect.rect.zw) - 1);
            const float off = abs(farOff(float2(q) + 0.5f, depthAt(q)) - w) / w;
            const float k = exp(-off * 60.0f - float(x * x + y * y) * 0.5f);
            const float4 there = gFirst.Load(int3(q, 0));
            const float is = (there.a > 0.0f) ? 1.0f : 0.0f;
            sum += there.rgb * k * is;
            weight += k * is;
            all += k;
        }
    }
    if (made.a > 0.0f) {
        return float4(lerp(made.rgb, sum / max(weight, 1e-4f), 0.7f * made.a * made.a), 0.0f);  // (no steps along the corner)
    }
    if (weight < all * 0.45f) {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }
    return float4(sum / weight, 0.0f);
}
