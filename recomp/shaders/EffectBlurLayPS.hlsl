// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: the blurred picture over the
// sharp one, as far as each pixel is out of focus.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    // (Sharp until the blur is a pixel wide.)
    const float pixels = gFirst.Load(int3(int2((pos.xy - gEffect.rect.xy) * 0.5f), 0)).a * gEffect.focus.y;
    if (pixels <= 0.5f) {
        discard;
    }
    const float2 uv = (pos.xy - gEffect.rect.xy) * 0.5f / gPass.size.xy;
    const float2 t = 0.5f / gPass.size.xy;
    float4 v = gFirst.SampleLevel(gLinear, uv, 0.0f) * 2.0f;
    v += gFirst.SampleLevel(gLinear, uv + float2(t.x, t.y), 0.0f) + gFirst.SampleLevel(gLinear, uv + float2(-t.x, t.y), 0.0f);
    v += gFirst.SampleLevel(gLinear, uv + float2(t.x, -t.y), 0.0f) + gFirst.SampleLevel(gLinear, uv + float2(-t.x, -t.y), 0.0f);
    v /= 6.0f;
    return float4(v.rgb, saturate(pixels * 0.6f - 0.3f));
}
