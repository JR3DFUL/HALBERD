// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, first: what is bright, at half the size.

#include "EffectCommon.hlsli"

float3 bright(float3 c) {
    const float high = max(c.r, max(c.g, c.b));
    const float over = saturate((high - gEffect.bloom.x) / max(1.0f - gEffect.bloom.x, 1e-3f));
    return c * over * over;
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    // (A single bright pixel counts for less: it would flicker.)
    float3 sum = 0.0f;
    float weight = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        const float3 v = bright(colorAt(c + int2(i & 1, i >> 1)));
        const float k = 1.0f / (1.0f + luminance(v));
        sum += v * k;
        weight += k;
    }
    return float4(sum / weight, 1.0f);
}
