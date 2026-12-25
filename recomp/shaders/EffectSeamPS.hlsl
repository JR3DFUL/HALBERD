// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel or mesh blend (more.x: 1 or 0), first, at half the size:
// the lines where two faces meet at a corner, or a piece goes into another one
// (a block into the ground, an arm into its body). How much of a line it is
// comes and goes little by little as the camera moves.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float line_between(int2 c, float4 one, int2 q, float4 two, bool bevel) {
    if (one.r == 0.0f || two.r == 0.0f || all(one.rgb == two.rgb) || (bevel && min(one.r, two.r) < 0.0f)) {
        return 0.0f;
    }
    const bool same = one.r == two.r && one.g == two.g;
    // Nothing goes over into the ground it stands on, only a limb into its own body.
    if (!bevel && ((max(one.g, two.g) >= 4096.0f) ? (floor(one.g / 4096.0f) != floor(two.g / 4096.0f) || one.g == two.g) : same)) {
        return 0.0f;
    }
    const Face a = faceAt(gFirst, c), b = faceAt(gFirst, q);
    const float3 v = worldAt(float2(q) + 0.5f, b.z) - worldAt(float2(c) + 0.5f, a.z);
    const bool inward = dot(b.n - a.n, v) < 0.0f;
    if (bevel ? (inward && !same) : !inward) {
        return 0.0f;
    }
    // Where the two planes cross, on the way from the one pixel to the other: for
    // faces that touch it is between them, for one before the other not.
    const float3 off = planeOf(a, c) - planeOf(b, q);
    const float here = depthOf(off, c), there = depthOf(off, q);
    const float at = here / ((abs(here - there) > 1e-12f) ? here - there : 1e-12f);
    const float turn = dot(a.n, b.n);
    float much = 1.0f - smoothstep(0.75f, 1.75f, abs(at - 0.5f));
    much *= 1.0f - smoothstep(0.6f, 1.6f, length(v) / max(gPass.more.y, 3.0f));
    return much * (bevel ? smoothstep(0.945f, 0.85f, turn) : smoothstep(0.98f, 0.9f, turn));
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 m = middle(int2(pos.xy));
    float4 v[9];
    [unroll]
    for (int k = 0; k < 9; k++) {
        v[k] = gFirst.Load(int3(m + int2(k % 3, k / 3), 0));
    }
    float4 best = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        const int2 d = int2(i & 1, i >> 1);
        const int at = d.y * 3 + d.x;
        const float right = line_between(m + d, v[at], m + d + int2(1, 0), v[at + 1], gPass.more.x > 0.0f);
        if (right > best.w) {
            best = float4(float2(d), 1.0f, right);
        }
        const float below = line_between(m + d, v[at], m + d + int2(0, 1), v[at + 3], gPass.more.x > 0.0f);
        if (below > best.w) {
            best = float4(float2(d), 2.0f, below);
        }
    }
    return (best.w > 0.02f) ? best : 0.0f;
}
