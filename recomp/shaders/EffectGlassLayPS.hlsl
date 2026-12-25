// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things: the picture before them
// (gSecond) with their blurred part, as far as they are out of focus.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = (pos.xy - gEffect.rect.xy) * 0.5f / gPass.size.xy;
    const float4 v = gFirst.SampleLevel(gLinear, uv, 0.0f);
    const float shown = saturate(v.a * gEffect.focus.y * 0.6f - 0.3f);  // (sharp until the blur is a pixel wide)
    if (shown <= 0.0f) {
        discard;
    }
    const float4 under = gSecond.Load(int3(int2(pos.xy), 0));
    return float4(under.rgb * (1.0f - under.a) + v.rgb, shown);
}
