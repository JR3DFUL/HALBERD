// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: ambient occlusion, half the picture's size: how much of
// what is around a point, within reach of it, stands over its surface.

#include "EffectCommon.hlsli"

float slope(int2 c, int2 d, float centre) {
    const float a = centre - depthAt(c - d), b = depthAt(c + d) - centre;
    return (abs(a) < abs(b)) ? a : b;
}

// r: how open it is there; g: how far off that is.
float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float depth = depthAt(c);
    if (depth >= 1.0f) {
        return float4(1.0f, min(farOff(float2(c) + 0.5f, depth), 60000.0f), 0.0f, 0.0f);
    }
    const float2 at = float2(c) + 0.5f;
    const float4 h = worldH(at, depth);
    const float3 p = h.xyz / h.w;
    const float4 x1 = worldH(at + float2(1.0f, 0.0f), depth + slope(c, int2(1, 0), depth));
    const float4 y1 = worldH(at + float2(0.0f, 1.0f), depth + slope(c, int2(0, 1), depth));
    const float3 across = x1.xyz / x1.w - p, down = y1.xyz / y1.w - p;
    float3 n = normalize(cross(across, down));
    const float4 eye = worldH(at, 0.0f);
    n = (dot(n, eye.xyz / eye.w - p) < 0.0f) ? -n : n;
    // The reach in pixels here.
    const float reach = gEffect.occlusion.x;
    const float pixels = clamp(reach / max(min(length(across), length(down)), 1e-4f), 3.0f, gEffect.target.y * 0.12f);
    const float turn = grain(pos.xy) * 6.2831853f;
    float sum = 0.0f;
    const int count = 12;
    [unroll]
    for (int i = 0; i < count; i++) {
        const float r = (float(i) + 0.5f) / float(count);
        const float a = turn + float(i) * 2.3999632f;
        const int2 s = c + int2(round(float2(cos(a), sin(a)) * (r * pixels)));
        const float sd = depthAt(s);
        if (sd >= 1.0f) {
            continue;
        }
        const float4 q = worldH(float2(s) + 0.5f, sd);
        const float3 v = q.xyz / q.w - p;
        const float d2 = dot(v, v);
        const float over = dot(v, n) - reach * 0.03f;
        const float fall = max(1.0f - d2 / (reach * reach), 0.0f);
        sum += max(over, 0.0f) / sqrt(d2 + 1e-3f) * fall;
    }
    return float4(saturate(1.0f - sum * 4.5f / float(count)), min(1.0f / max(h.w, 1e-9f), 60000.0f), 0.0f, 0.0f);
}
