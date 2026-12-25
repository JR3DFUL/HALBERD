// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, up: the smaller one spread out, onto the larger (or
// the picture, and there less within what has a halo itself).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = (pos.xy - gPass.screen.xy) / gPass.size.zw, t = 1.0f / gPass.size.xy;
    float3 sum = gFirst.SampleLevel(gLinear, uv, 0.0f).rgb * 4.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        sum += gFirst.SampleLevel(gLinear, uv + float2((i & 1) ? t.x : -t.x, (i & 2) ? t.y : -t.y), 0.0f).rgb;
        sum += gFirst.SampleLevel(gLinear, uv + float2((i == 0) ? t.x * 2.0f : (i == 1) ? -t.x * 2.0f : 0.0f, (i == 2) ? t.y * 2.0f : (i == 3) ? -t.y * 2.0f : 0.0f), 0.0f).rgb;
    }
    if (gPass.screen.w != 0.0f) {
        // (How much of what has a halo is around here: half of it at its
        // outline, so the halo goes on over that and fades further in. Less
        // than 0: it is blurred by the depth of field.)
        static const float2 kRing[8] = { float2(1, 0), float2(0.7071f, 0.7071f), float2(0, 1), float2(-0.7071f, 0.7071f), float2(-1, 0), float2(-0.7071f, -0.7071f), float2(0, -1), float2(0.7071f, -0.7071f) };
        const bool blurred = gPass.screen.w < 0.0f;
        float around = 0.0f;
        [unroll]
        for (int k = 0; k < 16; k++) {
            const float4 v = gSecond.SampleLevel(gLinear, uv + kRing[k & 7] * gPass.more.xy * ((k < 8) ? 1.0f : 0.5f), 0.0f);
            around += blurred ? v.r : v.a;
        }
        sum *= 1.0f - abs(gPass.screen.w) * smoothstep(0.2f, 0.75f, around / 16.0f);
    }
    return float4(sum / 12.0f * gPass.screen.z, 1.0f);
}
