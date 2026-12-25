// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mesh blend: near the line where a piece goes into another one, the
// picture of the other one, as far past the line as this is before it; half
// of each at the line, so none is seen. a: how much of it.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    const float4 seam = gFirst.Load(int3(c, 0));
    if (all(seam.zw == 0.0f)) {
        return 0.0f;
    }
    const int2 s = c + int2(seam.xy), t = s + int2(seam.zw);
    const float3 other = gSecond.Load(int3(t, 0)).rgb;
    // (A limb is small: less wide there.)
    const float reach = gPass.more.y * ((other.g > 0.0f) ? 0.45f : 1.0f);
    // As far as it looks, not along the ground: or that side has next to no room.
    const float depth = depthAt(s);
    const float far = length(seam.xy) * distance(worldAt(float2(s) + 0.5f, depth), worldAt(float2(s) + float2(1.5f, 0.5f), depth));
    const float near = saturate(1.0f - far / reach);
    if (near <= 0.0f) {
        return 0.0f;
    }
    float like = 1.0f;
    if (other.g > 0.0f) {
        // (An arm goes over into the body it is on, not a red shoe into it.)
        const float3 a = colorAt(s), b = colorAt(t);
        const float3 off = abs(a / max(max(a.r, max(a.g, a.b)), 0.05f) - b / max(max(b.r, max(b.g, b.b)), 0.05f));
        like = 1.0f - smoothstep(0.15f, 0.35f, max(off.r, max(off.g, off.b)));
    }
    float3 sum = 0.0f;
    float weight = 0.0f;
    [unroll]
    for (int part = 0; part < 4 && weight == 0.0f; part++) {
        const int2 m = t + int2(round(seam.xy * (1.0f - float(part) / 3.0f)));  // (nearer where it ends before)
        [unroll]
        for (int i = 0; i < 5; i++) {
            const int2 q = m + int2((i == 1) - (i == 2), (i == 3) - (i == 4));
            const float k = all(gSecond.Load(int3(q, 0)).rgb == other) ? 1.0f : 0.0f;
            sum += colorAt(q) * k;
            weight += k;
        }
    }
    if (weight == 0.0f) {
        return 0.0f;
    }
    return float4(sum / weight, 0.5f * smoothstep(0.0f, 1.0f, near) * min(gPass.more.x, 1.0f) * like);
}
