// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel. Where two faces meet in an outward corner, the
// way they face goes from one to the other over a little distance, as if the
// corner was rounded off, and the picture there is lit by that: what the
// rounded corner gets more or less of a light from above, and its shine.
// From the depth alone: the faces around a pixel are planes in it. Corners
// that are nearly flat stay (round things are made of them), and so do
// outlines, where what is behind is no neighbour.

#include "EffectCommon.hlsli"

float slope(int2 c, int2 d, float centre) {
    const float a = centre - depthAt(c - d), b = depthAt(c + d) - centre;
    return (abs(a) < abs(b)) ? a : b;
}

float3 worldAt(float2 at, float depth) {
    const float4 h = worldH(at, depth);
    return h.xyz / h.w;
}

// Where the surface at a pixel is, and which way it faces.
float3 facing(int2 c, float depth, float3 eye, out float3 p, out float size) {
    const float2 at = float2(c) + 0.5f;
    p = worldAt(at, depth);
    const float3 across = worldAt(at + float2(1.0f, 0.0f), depth + slope(c, int2(1, 0), depth)) - p;
    const float3 down = worldAt(at + float2(0.0f, 1.0f), depth + slope(c, int2(0, 1), depth)) - p;
    size = min(length(across), length(down));
    const float3 n = normalize(cross(across, down));
    return (dot(n, eye - p) < 0.0f) ? -n : n;
}

float4 PSMain(in float4 pos : SV_Position
#ifdef PT_SAMPLES
    , in uint s : SV_SampleIndex
#endif
    ) : SV_TARGET {
#ifndef PT_SAMPLES
    const uint s = 0u;
#endif
    const float4 as_it_is = float4(0.0f, 0.0f, 0.0f, 1.0f);
    const int2 c = int2(pos.xy);
    const float depth = depthAt(c, s);
    if (depth >= 1.0f) {
        return as_it_is;
    }
    const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w;
    float3 p;
    float size;
    const float3 n = facing(c, depth, eye, p, size);
    const float reach = gPass.more.y;
    const float pixels = min(reach / max(size, 1e-4f), (gEffect.rect.w - gEffect.rect.y) * 0.03f);
    if (pixels < 1.0f) {
        return as_it_is;  // (too far off to see)
    }
    // The faces around, each as much as it is near.
    float3 around = n * 4.0f;
    float corner = 0.0f;
    [loop]
    for (int i = 0; i < 16; i++) {
        const float r = (float(i) + 0.5f) / 16.0f;
        const float a = float(i) * 2.3999632f + 0.4f;
        const int2 d = int2(round(float2(cos(a), sin(a)) * max(r * pixels, 1.0f)));
        const float qd = depthAt(c + d);
        if (qd >= 1.0f) {
            continue;
        }
        float3 q;
        float unused;
        const float3 m = facing(c + d, qd, eye, q, unused);
        const float turn = dot(n, m);
        const float3 v = q - p;
        // An outward corner: each lies behind the other's plane; and near.
        const float slack = reach * 0.02f;
        if (turn > 0.8f || dot(v, n) > slack || dot(v, m) < -slack || dot(v, v) > reach * reach * 6.0f) {
            continue;
        }
        const float k = smoothstep(0.8f, 0.55f, turn) * (1.0f - r * 0.6f);
        around += m * k;
        corner += k;
    }
    if (corner <= 0.0f) {
        return as_it_is;
    }
    const float3 rounded = normalize(around);
    // The light: from above, from the viewer's side and a little from the left.
    const float3 view = normalize(eye - p);
    const float3 right = normalize(cross(float3(0.0f, 1.0f, 0.0f), view) + float3(1e-4f, 0.0f, 0.0f));
    const float3 light = normalize(float3(0.0f, 0.85f, 0.0f) + view * 0.5f - right * 0.35f);
    const float3 half_way = normalize(light + view);
    const float strength = gPass.more.x * smoothstep(1.0f, 3.5f, pixels);
    const float more = (saturate(dot(rounded, light)) - saturate(dot(n, light))) * 1.1f;
    const float shine = max(pow(saturate(dot(rounded, half_way)), 40.0f) - pow(saturate(dot(n, half_way)), 40.0f), 0.0f);
    const float3 color = gFirst.Load(int3(c, 0)).rgb;
    const float3 add = color * max(more, 0.0f) + (color * 0.7f + 0.2f) * shine * 0.8f;
    return float4(add * strength, 1.0f - saturate(max(-more, 0.0f) * strength));
}
