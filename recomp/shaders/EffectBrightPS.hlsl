// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, first, at half the size: what gives off light
// (EffectGlowPS.hlsl), the light flames and sparks have added to the picture
// since it was solid, and what is brighter than the threshold.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    float3 glow = 0.0f, picture = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        const int2 q = c + int2(i & 1, i >> 1);
        glow += gFirst.Load(int3(q, 0)).rgb;
        picture += colorAt(q);
    }
    glow *= 0.25f;
    picture *= 0.25f;
    const float3 added = max(picture - gSecond.Load(int3(int2(pos.xy), 0)).rgb, 0.0f);
    const float most = max(added.r, max(added.g, added.b));
    glow = max(glow, added * smoothstep(gEffect.bloom.x, gEffect.bloom.x + 0.35f, most));
    // What of the picture is over the threshold, softly (at 1: nothing).
    const float from = gEffect.target.w, knee = 0.12f;
    const float bright = max(luminance(picture), max(picture.r, max(picture.g, picture.b)) * 0.8f);
    const float over = max(bright - from, 0.0f), soft = clamp(bright - from + knee, 0.0f, 2.0f * knee);
    const float share = max(over, soft * soft / (4.0f * knee)) / max(bright, 1e-3f) * saturate((1.0f - from) * 20.0f);
    glow = max(glow, picture * share * 2.0f);
    return float4(glow, 1.0f);
}
