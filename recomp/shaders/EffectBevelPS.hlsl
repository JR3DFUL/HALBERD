// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel. Where two faces meet in an outward corner, the
// way they face goes from one to the other over a little distance, as if the
// corner was rounded off, and the picture there is lit by that: what the
// rounded corner gets more or less of a light from above, and its shine.
// From the depth alone: the faces around a pixel are planes in it, and where
// two of them cross is known exactly. Corners
// that are nearly flat stay (round things are made of them), and so do
// outlines, where what is behind is no neighbour.

#include "EffectCommon.hlsli"

// How the depth goes on to one side of the pixel, along its own surface:
// depth is linear across a flat one. `bent`: how far from a line that is.
float slope(int2 c, int2 d, float centre, inout float bent) {
    const float a1 = depthAt(c - d), a2 = depthAt(c - d * 2), b1 = depthAt(c + d), b2 = depthAt(c + d * 2);
    const float a = abs(2.0f * a1 - a2 - centre), b = abs(2.0f * b1 - b2 - centre);
    const float by = (a < b) ? centre - a1 : b1 - centre;
    bent = max(bent, min(a, b) / (abs(by) + 2e-7f));
    return by;
}

float3 worldAt(float2 at, float depth) {
    const float4 h = worldH(at, depth);
    return h.xyz / h.w;
}

// Where the surface at a pixel is, and which way it faces; `bent`: that it is not flat there.
float3 facing(int2 c, float depth, float3 eye, out float3 p, out float size, out float bent) {
    bent = 0.0f;
    const float2 at = float2(c) + 0.5f;
    p = worldAt(at, depth);
    const float3 across = worldAt(at + float2(1.0f, 0.0f), depth + slope(c, int2(1, 0), depth, bent)) - p;
    const float3 down = worldAt(at + float2(0.0f, 1.0f), depth + slope(c, int2(0, 1), depth, bent)) - p;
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
    float size, bent;
    const float3 n = facing(c, depth, eye, p, size, bent);
    const float reach = gPass.more.y;
    const float pixels = min(reach / max(size, 1e-4f), (gEffect.rect.w - gEffect.rect.y) * 0.05f);
    if (pixels < 1.0f || bent > 0.4f) {
        return as_it_is;  // (too far off to see)
    }
    // The faces it meets, two at most (the corner of a box has three): how far
    // it is along this one to where they cross, and what they look like.
    float3 facing_of[2] = {n, n}, colour_of[2] = {(float3)0.0f, (float3)0.0f};
    float far_from[2] = {1e9f, 1e9f}, seen[2] = {0.0f, 0.0f};
    float3 own_colour = 0.0f;
    float own_seen = 0.0f;
    [loop]
    for (int i = 0; i < 28; i++) {
        const float r = sqrt((float(i) + 0.5f) / 28.0f);
        const float a = float(i) * 2.3999632f + 0.4f;
        const int2 d = int2(round(float2(cos(a), sin(a)) * max(r * pixels * 1.25f, 1.0f)));
        const float qd = depthAt(c + d);
        if (qd >= 1.0f) {
            continue;
        }
        float3 q;
        float unused, uneven;
        const float3 m = facing(c + d, qd, eye, q, unused, uneven);
        if (uneven > 0.2f) {
            continue;
        }
        const float turn = dot(n, m);
        const float3 v = q - p;
        const float slack = reach * 0.03f;
        const float3 there = gFirst.Load(int3(clamp(c + d, int2(gEffect.rect.xy), int2(gEffect.rect.zw) - 1), 0)).rgb;
        if (turn > 0.95f) {
            if (abs(dot(v, n)) < slack) {
                own_colour += there;
                own_seen += 1.0f;
            }
            continue;
        }
        // An outward corner: each lies behind the other's plane; and near.
        if (turn > 0.8f || dot(v, n) > slack || dot(v, m) < -slack || dot(v, v) > reach * reach * 9.0f) {
            continue;
        }
        const float off = max(dot(v, m), 0.0f) / sqrt(max(1.0f - turn * turn, 1e-3f));
        if (off > reach) {
            continue;
        }
        const int k = (seen[0] == 0.0f || dot(facing_of[0], m) > 0.95f) ? 0 : (seen[1] == 0.0f || dot(facing_of[1], m) > 0.95f) ? 1 : 2;
        if (k == 2) {
            continue;
        }
        if (off < far_from[k]) {
            far_from[k] = off;
            facing_of[k] = m;
        }
        colour_of[k] += there;
        seen[k] += 1.0f;
    }
    if (seen[0] + seen[1] <= 0.0f || own_seen < 2.0f) {
        return as_it_is;
    }
    // The light: from above, from the viewer's side and a little from the left.
    const float3 view = normalize(eye - p);
    const float3 right = normalize(cross(float3(0.0f, 1.0f, 0.0f), view) + float3(1e-4f, 0.0f, 0.0f));
    const float3 light = normalize(float3(0.0f, 0.85f, 0.0f) + view * 0.5f - right * 0.35f);
    const float3 half_way = normalize(light + view);
    // Around the corner the surface turns evenly, half way at the corner
    // itself, where the other face's half takes over: there both are the
    // same, so no crease is left.
    float share[2];
    float3 rounded = n;
    const float3 color = gFirst.Load(int3(c, 0)).rgb;
    const float3 own = (own_colour + color) / (own_seen + 1.0f);
    float3 shade = own;
    float lit = saturate(dot(n, light)), shone = pow(saturate(dot(n, half_way)), 24.0f);
    [unroll]
    for (int k = 0; k < 2; k++) {
        const float near = saturate(1.0f - far_from[k] / reach);
        const float3 its = colour_of[k] / max(seen[k], 1.0f);
        // (A face of some size; and where the game shades both alike, the thing is meant to be round.)
        const float told = abs(luminance(its) - luminance(own)) / max(max(luminance(its), luminance(own)), 0.02f);
        const float sure = smoothstep(1.0f, 5.0f, seen[k]) * smoothstep(1.0f, 5.0f, own_seen) * smoothstep(0.02f, 0.1f, told);
        share[k] = (seen[k] > 0.0f) ? 0.5f * near * sure * smoothstep(0.8f, 0.6f, dot(n, facing_of[k])) : 0.0f;
        const float part = share[k] / (1.0f - share[k] + 1e-4f);
        rounded += facing_of[k] * part;
        shade = lerp(shade, its, share[k]);
        lit = lerp(lit, saturate(dot(facing_of[k], light)), share[k]);
        shone = lerp(shone, pow(saturate(dot(facing_of[k], half_way)), 24.0f), share[k]);
    }
    rounded = normalize(rounded);
    const float strength = gPass.more.x * smoothstep(1.0f, 3.0f, pixels);
    const float more = (saturate(dot(rounded, light)) - lit) * 1.1f;
    const float shine = max(pow(saturate(dot(rounded, half_way)), 24.0f) - shone, 0.0f);
    // From one face's shading to the other's, with the surface's own pattern on it.
    const float even = clamp(luminance(shade) / max(luminance(own), 0.02f), 0.3f, 3.0f);
    const float3 result = color * even * (1.0f + more) + (color * even * 0.45f + 0.1f) * shine * 0.6f;
    const float3 change = (result - color) * min(strength, 1.0f) + color * more * max(strength - 1.0f, 0.0f);
    const float keep = saturate(1.0f + min(min(change.r / max(color.r, 1e-3f), change.g / max(color.g, 1e-3f)), min(change.b / max(color.b, 1e-3f), 0.0f)));
    return float4(max(change + color * (1.0f - keep), 0.0f), keep);
}
