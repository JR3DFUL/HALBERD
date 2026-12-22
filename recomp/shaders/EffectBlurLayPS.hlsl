// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: the blurred picture over the
// sharp one, as far as each pixel is out of focus. See-through things in
// focus (EffectNearerPS, gSecond) go over the blur; where they hide it, the
// picture stays as it is.

#include "EffectCommon.hlsli"

float4 at(float2 uv) {
    return gSecond.SampleLevel(gLinear, uv, 0.0f);
}

float4 middleOf(float4 a, float4 b, float4 c, float4 d, float4 e) {
    const float4 low = max(min(a, b), min(c, d)), high = min(max(a, b), max(c, d));
    return max(min(low, high), min(max(low, high), e));
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = (pos.xy - gEffect.rect.xy) * 0.5f / gPass.size.xy;
    const float2 t = 0.5f / gPass.size.xy;
    float4 v = gFirst.SampleLevel(gLinear, uv, 0.0f) * 2.0f;
    v += gFirst.SampleLevel(gLinear, uv + float2(t.x, t.y), 0.0f) + gFirst.SampleLevel(gLinear, uv + float2(-t.x, t.y), 0.0f);
    v += gFirst.SampleLevel(gLinear, uv + float2(t.x, -t.y), 0.0f) + gFirst.SampleLevel(gLinear, uv + float2(-t.x, -t.y), 0.0f);
    v /= 6.0f;
    // (Sharp until the blur is a pixel wide.)
    const float pixels = gFirst.Load(int3(int2((pos.xy - gEffect.rect.xy) * 0.5f), 0)).a * gEffect.focus.y;
    // (The median of a few points: what is behind them, a star, say, is a speck in it.)
    const float2 apart = 3.0f / gPass.size.xy;
    const float4 nearer = middleOf(at(uv), at(uv + float2(apart.x, 0.0f)), at(uv - float2(apart.x, 0.0f)), at(uv + float2(0.0f, apart.y)),
                                   at(uv - float2(0.0f, apart.y)));
    const float most = max(abs(nearer.r), max(abs(nearer.g), abs(nearer.b))) / max(nearer.a, 0.01f);
    return float4(max(v.rgb + nearer.rgb, 0.0f), saturate(pixels * 0.6f - 0.3f) * (1.0f - nearer.a * smoothstep(0.25f, 0.6f, most)));
}
