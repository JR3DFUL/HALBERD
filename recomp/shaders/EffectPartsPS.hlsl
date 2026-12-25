// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend, first: which face each pixel is of
// (EffectFaces.hlsli). The scene's triangles (EffectMotionVS.hlsl), where they
// left their depth; and those the game paints without any, one over the
// other, where there is none (more.z: 1).

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const float2 way = float2(ddx(pos.z), ddy(pos.z));
    // (Closely: where one thing goes into another, both are near it.)
    const float most = (abs(way.x) + abs(way.y)) * 0.004f + 1e-7f;
    bool there = gPass.more.z > 0.0f && depthAt(int2(pos.xy)) >= 1.0f;
#ifdef PT_SAMPLES
    // (Any of its samples: the middle, where this is, is none of them.)
    static const float2 kTwo[2] = { float2(4, 4), float2(-4, -4) };
    static const float2 kFour[4] = { float2(-2, -6), float2(6, -2), float2(-6, 2), float2(2, 6) };
    static const float2 kEight[8] = { float2(1, -3), float2(-1, 3), float2(5, 1), float2(-3, -5), float2(-5, 5), float2(-7, -1), float2(3, 7), float2(7, -7) };
    uint w, h, n;
    gDepth.GetDimensions(w, h, n);
    for (uint i = 0; i < min(n, 8u) && !there && gPass.more.z <= 0.0f; i++) {
        const float2 off = ((n == 2u) ? kTwo[i & 1u] : (n == 4u) ? kFour[i & 3u] : (n == 8u) ? kEight[i] : 0.0f) / 16.0f;
        there = abs(pos.z + dot(way, off) - depthAt(int2(pos.xy), i)) <= most;
    }
#else
    there = there || (gPass.more.z <= 0.0f && abs(pos.z - depthAt(int2(pos.xy))) <= most);
#endif
    if (!there) {
        discard;
    }
    const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w;
    const float3 p = worldAt(pos.xy, pos.z);
    const float3 n1 = normalize(cross(worldAt(pos.xy + float2(1.0f, 0.0f), pos.z + way.x) - p, worldAt(pos.xy + float2(0.0f, 1.0f), pos.z + way.y) - p));
    return float4(gPass.size.x, gPass.more.x * 4096.0f + gPass.more.y, packNormal((dot(n1, eye - p) < 0.0f) ? -n1 : n1), pos.z);
}
