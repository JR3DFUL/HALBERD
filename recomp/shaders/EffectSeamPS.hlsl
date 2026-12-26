// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend, first, a cell at a time: the lines where two
// faces meet at a corner (the bevel's), or a piece goes into another one, a
// block into the ground, an arm into its body (the blend's). How much of a
// line it is comes and goes little by little as the camera moves.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float line_between(int2 c, float4 one, int2 q, float4 two, out bool blend) {
    blend = false;
    if (one.r == 0.0f || two.r == 0.0f || all(one.rgb == two.rgb)) {
        return 0.0f;
    }
    const Face a = faceAt(gFirst, c), b = faceAt(gFirst, q);
    const float3 v = worldAt(float2(q) + 0.5f, b.z) - worldAt(float2(c) + 0.5f, a.z);
    if (max(one.r, two.r) < 0.0f && one.g != two.g && floor(one.g / 4096.0f) == floor(two.g / 4096.0f)) {
        // Two limbs of something round: where they are near each other, whatever their faces.
        blend = true;
        const float pixel = distance(worldAt(float2(c) + float2(1.5f, 0.5f), a.z), worldAt(float2(c) + 0.5f, a.z));
        return (gBlendReach > 0.0f) ? 1.0f - smoothstep(0.5f, 1.5f, length(v) / max(gBlendReach, pixel * 3.0f)) : 0.0f;
    }
    // Inward between two pieces it is one that goes into the other.
    blend = dot(b.n - a.n, v) < 0.0f && !(one.r == two.r && one.g == two.g);
    const float reach = blend ? gBlendReach : gBevelReach;
    if (reach <= 0.0f || (!blend && min(one.r, two.r) < 0.0f)) {
        return 0.0f;
    }
    // Nothing goes over into the ground it stands on, only a limb into its own body.
    if (blend && max(one.g, two.g) >= 4096.0f && (floor(one.g / 4096.0f) != floor(two.g / 4096.0f) || one.g == two.g)) {
        return 0.0f;
    }
    // Where the two planes cross, on the way from the one pixel to the other: for
    // faces that touch it is between them, for one before the other not.
    const float3 off = planeOf(a, c) - planeOf(b, q);
    const float here = depthOf(off, c), there = depthOf(off, q);
    const float at = here / ((abs(here - there) > 1e-12f) ? here - there : 1e-12f);
    const float turn = dot(a.n, b.n);
    float much = 1.0f - smoothstep(0.75f, 1.75f, abs(at - 0.5f));
    // (One before the other is far from it; of one thing, on a face seen from the side, the next pixel is too.)
    const float steep = distance(worldAt(float2(q) + 0.5f, depthOf(planeOf(a, c), q)), worldAt(float2(c) + 0.5f, a.z)) +
                        distance(worldAt(float2(c) + 0.5f, depthOf(planeOf(b, q), c)), worldAt(float2(q) + 0.5f, b.z));
    much *= 1.0f - smoothstep(0.6f, 1.6f, length(v) / max(max(reach, 3.0f), blend ? 0.0f : min(steep, 60.0f)));
    return much * (blend ? smoothstep(0.98f, 0.9f, turn) : smoothstep(0.945f, 0.85f, turn));
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 m = int2(pos.xy) * kCell;
    const float3 first = gFirst.Load(int3(m, 0)).rgb;
    bool one_face = true;
    [unroll]
    for (int k = 1; k < (kCell + 1) * (kCell + 1); k++) {
        one_face = one_face && all(gFirst.Load(int3(m + int2(k % (kCell + 1), k / (kCell + 1)), 0)).rgb == first);
    }
    [branch]
    if (one_face) {  // (most of the picture)
        return 0.0f;
    }
    // The best to the right and the best below, for each effect.
    float4 best = 0.02f, found = 0.0f;
    [loop]
    for (int i = 0; i < kCell * kCell; i++) {
        const int2 d = int2(i % kCell, i / kCell);
        const float4 here = gFirst.Load(int3(m + d, 0));
        [unroll]
        for (int side = 1; side <= 2; side++) {
            const float4 next = gFirst.Load(int3(m + d + past(side), 0));
            [branch]
            if (any(here.rgb != next.rgb)) {
                Line l = { d, side, false, false, 0.0f };
                l.much = line_between(m + d, here, m + d + past(side), next, l.blend);
                const bool4 slot = and(bool4(!l.blend && side == 1, !l.blend && side == 2, l.blend && side == 1, l.blend && side == 2), l.much > best);
                best = select(slot, (float4)l.much, best);
                l.much = max(l.much, 0.07f);
                found = select(slot, (float4)packLine(l), found);
            }
        }
    }
    return found;
}
