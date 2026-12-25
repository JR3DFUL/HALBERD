// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the surfaces in the depth: where each pixel is and which way it faces.

// How the depth goes on to one side of the pixel, along its own surface:
// depth is linear across a flat one. `bent`: how far from a line that is.
float slope(int2 c, int2 d, float centre, inout float bent) {
    const float a1 = depthAt(c - d), a2 = depthAt(c - d * 2), b1 = depthAt(c + d), b2 = depthAt(c + d * 2);
    const float a = abs(2.0f * a1 - a2 - centre), b = abs(2.0f * b1 - b2 - centre);
    const float by = (a < b) ? centre - a1 : b1 - centre;
    bent = max(bent, min(a, b) / (abs(by) + 2e-7f));
    return by;
}

float4 mul4(float4 m[4], float4 v) {
    return m[0] * v.x + m[1] * v.y + m[2] * v.z + m[3] * v.w;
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
