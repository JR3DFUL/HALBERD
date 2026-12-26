// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: motion blur: each thing leaves its picture behind it, along
// the way it came. What is in front of it stays as it is: a pixel takes the
// colour of what has passed over it, not of what will. (a: 0 where nothing has.)

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 low = gEffect.rect.xy + 0.5f, high = gEffect.rect.zw - 0.5f;
    uint width, height;
    gColor.GetDimensions(width, height);
    const float2 texel = 1.0f / float2(width, height);
    const float4 there = gSecond.Load(int3(int2(pos.xy) / kMotionCell, 0));  // (what goes how far around here)
    if (length(max(abs(there.xy), abs(there.zw))) < 0.75f) {
        discard;
        return 0.0f;
    }
    const float2 own = gFirst.Load(int3(int2(pos.xy), 0)).xy;
    // The longest way around here.
    float2 way = own;
    [branch]
    if (any(there.zw - there.xy > 0.25f)) {  // (else all goes the same way: the picture as the camera turns)
        const float turn = grain(pos.xy) * 0.7853982f;
        float2 around = float2(cos(turn), sin(turn));
        [unroll]
        for (int k = 0; k < 8; k++, around = float2(around.x - around.y, around.x + around.y) * 0.70710678f) {
            const float2 q = clamp(pos.xy + around * gEffect.bloom.w * ((k & 1) ? 0.35f : 0.8f), low, high);
            const float2 v = gFirst.Load(int3(int2(q), 0)).xy;
            way = (dot(v, v) > dot(way, way)) ? v : way;
        }
    }
    const float reach = length(way);
    if (reach < 0.75f) {
        discard;
    }
    const float2 along = way / reach;
    float3 sum = gColor.Load(int3(int2(pos.xy), 0)).rgb;
    float weight = 1.0f;
    const int count = int(clamp(ceil(reach * 1.5f), 3.0f, 14.0f));  // (a short way needs fewer)
    const float shake = grain(pos.xy + 17.0f);
    [loop]
    for (int i = 0; i < count; i++) {
        // (It went that way, so it is further along it now.)
        const float t = (float(i) + shake) / float(count) * reach;
        const float2 q = clamp(pos.xy + along * t, low, high);
        const float went = dot(gFirst.Load(int3(int2(q), 0)).xy, along);
        const float k = saturate(went - t + 0.5f) * (1.0f - 0.6f * t / reach);
        sum += gColor.SampleLevel(gLinear, q * texel, 0.0f).rgb * k;
        weight += k;
    }
    return float4(sum / weight, 1.0f);
}
