// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom: less of it within what has a halo itself, before it
// is laid over the picture: half at its outline, so the halo goes on over that
// and fades further in. (screen.w less than 0: what has one is as blurred as
// the depth of field has it, EffectHaloPS.)

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    static const float2 kRing[8] = { float2(1, 0), float2(0.7071f, 0.7071f), float2(0, 1), float2(-0.7071f, 0.7071f), float2(-1, 0), float2(-0.7071f, -0.7071f), float2(0, -1), float2(0.7071f, -0.7071f) };
    const float2 uv = pos.xy / gPass.size.zw;
    float around = 0.0f;
    [unroll]
    for (int k = 0; k < 8; k++) {
        const float4 v = gFirst.SampleLevel(gLinear, uv + kRing[k] * gPass.more.xy * ((k & 1) ? 0.55f : 1.0f), 0.0f);
        around += (gPass.screen.w < 0.0f) ? v.r : v.a;
    }
    const float left = 1.0f - abs(gPass.screen.w) * smoothstep(0.2f, 0.75f, around * 0.125f);
    return float4(left, left, left, 1.0f);
}
