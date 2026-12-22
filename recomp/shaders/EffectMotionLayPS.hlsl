// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: motion blur: the picture along the way each pixel went, or
// that of what passed over it.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 low = gEffect.rect.xy + 0.5f, high = gEffect.rect.zw - 0.5f;
    const float2 texel = 1.0f / gPass.size.xy;
    const float2 own = gSecond.Load(int3(int2(pos.xy), 0)).xy;
    // The longest way around here.
    float2 way = own;
    [unroll]
    for (int k = 0; k < 8; k++) {
        const float a = (float(k) + grain(pos.xy)) * 0.7853982f;
        const float2 q = clamp(pos.xy + float2(cos(a), sin(a)) * gEffect.bloom.w * ((k & 1) ? 0.35f : 0.8f), low, high);
        const float2 v = gSecond.Load(int3(int2(q), 0)).xy;
        way = (dot(v, v) > dot(way, way)) ? v : way;
    }
    const float reach = length(way);
    if (reach < 0.75f) {
        discard;
    }
    const float2 along = way / reach;
    const float mine = abs(dot(own, along));
    float3 sum = gFirst.Load(int3(int2(pos.xy), 0)).rgb;
    float weight = 1.0f;
    const int count = 12;
    const float shake = grain(pos.xy + 17.0f) - 0.5f;
    [loop]
    for (int i = 0; i < count; i++) {
        const float t = ((float(i) + 0.5f + shake) / float(count) - 0.5f) * reach;
        const float2 q = clamp(pos.xy + along * t, low, high);
        const float theirs = abs(dot(gSecond.Load(int3(int2(q), 0)).xy, along));
        // It is seen here if it went this far, or if this did.
        const float k = saturate(max(theirs, mine) * 0.5f - abs(t) + 1.0f);
        sum += gFirst.SampleLevel(gLinear, q * texel, 0.0f).rgb * k;
        weight += k;
    }
    return float4(sum / weight, 1.0f);
}
