// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, first, at half the size: what gives off light
// (EffectGlowPS.hlsl), the light flames and sparks have added to the picture
// since it was solid, and what is brighter than the threshold: at 1 nothing.

#include "EffectCommon.hlsli"

float3 bright(float3 c) {
    const float high = max(c.r, max(c.g, c.b));
    const float over = saturate((high - gEffect.target.w) / max(1.0f - gEffect.target.w, 1e-3f));
    return c * over * over;
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    float3 glow = 0.0f, picture = 0.0f, over = 0.0f;
    float weight = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        const int2 q = c + int2(i & 1, i >> 1);
        glow += gFirst.Load(int3(q, 0)).rgb;
        const float3 own = colorAt(q), v = bright(own);
        picture += own;
        // (A single bright pixel counts for less: it would flicker.)
        const float k = 1.0f / (1.0f + luminance(v));
        over += v * k;
        weight += k;
    }
    glow *= 0.25f;
    picture *= 0.25f;
    const float3 added = max(picture - gSecond.Load(int3(int2(pos.xy), 0)).rgb, 0.0f);
    const float most = max(added.r, max(added.g, added.b));
    glow = max(glow, added * smoothstep(gEffect.bloom.x, gEffect.bloom.x + 0.35f, most));
    // (What glows is worth some four times what is only bright.)
    return float4(max(glow, over / weight * 0.275f), 1.0f);
}
