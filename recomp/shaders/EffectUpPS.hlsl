// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom, up: the smaller one spread out, onto the larger or
// the picture (more.x: 1).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = (pos.xy - gPass.screen.xy) / gPass.size.zw, t = 1.0f / gPass.size.xy;
    const bool last = gPass.more.x != 0.0f;  // (onto the picture: it is smooth by now)
    const float2 off = t * (last ? 0.7071f : 1.0f);
    float3 sum = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        sum += gFirst.SampleLevel(gLinear, uv + float2((i & 1) ? off.x : -off.x, (i & 2) ? off.y : -off.y), 0.0f).rgb;
    }
    [branch]
    if (last) {
        sum *= 0.25f;
    }
    else {
        sum += gFirst.SampleLevel(gLinear, uv, 0.0f).rgb * 4.0f;
        [unroll]
        for (int j = 0; j < 4; j++) {
            sum += gFirst.SampleLevel(gLinear, uv + float2((j == 0) ? t.x * 2.0f : (j == 1) ? -t.x * 2.0f : 0.0f, (j == 2) ? t.y * 2.0f : (j == 3) ? -t.y * 2.0f : 0.0f), 0.0f).rgb;
        }
        sum /= 12.0f;
    }
    return float4(sum * gPass.screen.z, 1.0f);
}
