// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, down: half the size again.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = pos.xy / gPass.size.zw, t = 1.0f / gPass.size.xy;
    float3 sum = gFirst.SampleLevel(gLinear, uv, 0.0f).rgb * 4.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        sum += gFirst.SampleLevel(gLinear, uv + float2((i & 1) ? t.x : -t.x, (i & 2) ? t.y : -t.y), 0.0f).rgb;
    }
    return float4(sum / 8.0f, 1.0f);
}
