// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things, onto the picture, as
// far as they are out of focus (EffectGlassBlurPS): the picture before them
// (gSecond) with their blurred part; where that is out of focus itself, the
// blurred picture of both.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 size = float2(gPass.size.x * 0.5f, gPass.size.y);
    const float2 at = clamp((pos.xy - gEffect.rect.xy) * 0.5f, 0.5f, size - 0.5f), texel = 1.0f / gPass.size.xy;
    const float4 v = gFirst.SampleLevel(gLinear, at * texel, 0.0f);
    const float shown = saturate(v.a * gEffect.focus.y * 0.6f - 0.3f);  // (sharp until the blur is a pixel wide)
    if (shown <= 0.0f) {
        discard;
    }
    const float3 under = gSecond.Load(int3(int2(pos.xy), 0)).rgb;
    // (How much of it is blurred itself: there it is blurred with what is over it.)
    const float behind = saturate(gThird.SampleLevel(gLinear, at / size, 0.0f).a * 2.0f);
    const float3 both = gFirst.SampleLevel(gLinear, (at + float2(size.x, 0.0f)) * texel, 0.0f).rgb;
    return float4(lerp(under + v.rgb, both, behind), shown);
}
