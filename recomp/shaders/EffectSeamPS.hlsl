// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mesh blend, first: the lines where a piece goes into another one
// (a block into the ground, an arm into its body). There: which way the other
// one is, one pixel on (zw); xy is how far the line is, 0 so far (EffectNearestPS).

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

// Two pieces of the level, or two limbs of one thing (EffectBlendPS: of one
// colour). Nothing goes over into the ground it stands on.
bool pair(float3 a, float3 b) {
    if (a.r == 0.0f || b.r == 0.0f || a.g != b.g) {
        return false;
    }
    return (a.g > 0.0f) ? (a.b != b.b) : any(a != b);
}

// Which way the surface at a pixel faces, seen a few pixels away from the line:
// right at it the depth of either surface goes on in the other. False where the
// piece is too thin to tell, or not flat.
bool away(int2 c, int2 way, float3 part, float3 eye, out float3 n) {
    n = 0.0f;
    [loop]
    for (int far = 5; far > 2; far--) {
        const int2 q = c + way * far;
        const float d = depthAt(q);
        if (d < 1.0f && all(gFirst.Load(int3(q, 0)).rgb == part)) {
            float3 o;
            float size, bent;
            n = facing(q, d, eye, o, size, bent);
            if (bent < 0.3f) {
                return true;
            }
        }
    }
    return false;
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    const float3 part = gFirst.Load(int3(c, 0)).rgb;
    const float depth = depthAt(c);
    if (part.r == 0.0f || depth >= 1.0f) {
        return 0.0f;
    }
    const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w;
    const int2 around[4] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
    const float3 p = worldAt(float2(c) + 0.5f, depth);
    const float size = distance(worldAt(float2(c) + float2(1.5f, 0.5f), depth), p);  // (of a pixel)
    [loop]
    for (int i = 0; i < 4; i++) {
        const int2 q = c + around[i];
        if (any(q < int2(gEffect.rect.xy)) || any(q >= int2(gEffect.rect.zw)) || !pair(part, gFirst.Load(int3(q, 0)).rgb)) {
            continue;
        }
        const float qd = depthAt(q);
        if (qd >= 1.0f) {
            continue;
        }
        const float3 v = worldAt(float2(q) + 0.5f, qd) - p;
        const float close = max(gPass.more.y * 0.2f, size * 4.0f);
        if (length(v) > close * 6.0f) {
            continue;
        }
        float3 n, m;
        if (!away(c, -around[i], part, eye, n) || !away(q, around[i], gFirst.Load(int3(q, 0)).rgb, eye, m)) {
            continue;
        }
        // They touch (each is on the other's surface, however flat that is seen), and
        // face each other: it is no edge of one before the other, and no flat pattern.
        if (max(abs(dot(v, n)), abs(dot(v, m))) < close && dot(n, m) < 0.95f && dot(m - n, v) < 0.0f) {
            return float4(0.0f, 0.0f, float2(around[i]));
        }
    }
    return 0.0f;
}
