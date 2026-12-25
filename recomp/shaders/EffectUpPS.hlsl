// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, up: the smaller one spread out, onto the larger (or
// the picture, and there less on what has a halo itself).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = (pos.xy - gPass.screen.xy) / gPass.size.zw, t = 1.0f / gPass.size.xy;
    float3 sum = gFirst.SampleLevel(gLinear, uv, 0.0f).rgb * 4.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        sum += gFirst.SampleLevel(gLinear, uv + float2((i & 1) ? t.x : -t.x, (i & 2) ? t.y : -t.y), 0.0f).rgb;
        sum += gFirst.SampleLevel(gLinear, uv + float2((i == 0) ? t.x * 2.0f : (i == 1) ? -t.x * 2.0f : 0.0f, (i == 2) ? t.y * 2.0f : (i == 3) ? -t.y * 2.0f : 0.0f), 0.0f).rgb;
    }
    if (gPass.screen.w < 0.0f) {
        // (Blurred by the depth of field: how much of it is in the pixel. Where it is sharp, as below.)
        const float4 part = gSecond.SampleLevel(gLinear, uv, 0.0f);
        sum *= 1.0f + gPass.screen.w * lerp(smoothstep(0.4f, 0.9f, part.r), part.r, saturate(part.a * gEffect.focus.y - 0.5f));
    }
    else if (gPass.screen.w > 0.0f) {
        // (What has a halo. From a half-sized picture: spread a little, or its edge would be dotted.)
        float there = 0.0f;
        [unroll]
        for (int k = 0; k < 4; k++) {
            there += gSecond.SampleLevel(gLinear, uv + float2((k & 1) ? t.x : -t.x, (k & 2) ? t.y : -t.y) * 0.75f, 0.0f).a;
        }
        sum *= 1.0f - gPass.screen.w * smoothstep(0.4f, 0.9f, there * 0.25f);
    }
    return float4(sum / 12.0f * gPass.screen.z, 1.0f);
}
