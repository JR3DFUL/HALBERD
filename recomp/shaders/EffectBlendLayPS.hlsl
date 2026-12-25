// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend, onto the picture (EffectBlendPS), evened
// out a little along the face: no steps from one part of a line to the next.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    Face own = faceAt(gSecond, c);
    if (own.part != 0.0f && gFirst.Load(int3(c, 0)).a <= 0.0f) {
        const float least = min(min(gFirst.Load(int3(c + int2(1, 0), 0)).a, gFirst.Load(int3(c - int2(1, 0), 0)).a),
                                min(gFirst.Load(int3(c + int2(0, 1), 0)).a, gFirst.Load(int3(c - int2(0, 1), 0)).a));
        if (least <= 0.0f) {
            discard;
        }
        own.part = 0.0f;  // (a single one on the line itself, taken for the other side's)
    }
    float4 sum = 0.0f;
    float all = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; y++) {
        [unroll]
        for (int x = -1; x <= 1; x++) {
            const int2 q = c + int2(x, y);
            const Face f = faceAt(gSecond, q);
            // (A pixel of no known face: as all around it.)
            if (f.part == 0.0f || (own.part != 0.0f && !sameSurface(own, f, true))) {
                continue;
            }
            const float k = (x == 0 ? 2.0f : 1.0f) * (y == 0 ? 2.0f : 1.0f);
            const float4 v = gFirst.Load(int3(q, 0));
            sum += float4(v.rgb * v.a, v.a) * k;
            all += k;
        }
    }
    if (sum.a <= 0.0f || (all < 6.0f && own.part == 0.0f)) {
        discard;
    }
    return float4(sum.rgb / sum.a, sum.a / all);
}
