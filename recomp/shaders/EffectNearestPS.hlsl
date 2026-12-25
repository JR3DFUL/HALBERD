// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mesh blend: how far each pixel is from the nearest such line of its
// own piece (EffectSeamPS), by jump flooding: again and again, over half as far.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    const float3 part = gSecond.Load(int3(c, 0)).rgb;
    float4 best = 0.0f;
    float least = 1e9f;
    if (part.r == 0.0f) {
        return best;
    }
    const int step = int(gPass.more.x);
    [unroll]
    for (int y = -1; y <= 1; y++) {
        [unroll]
        for (int x = -1; x <= 1; x++) {
            const int2 d = int2(x, y) * step;
            const float4 v = gFirst.Load(int3(c + d, 0));
            if (all(v.zw == 0.0f)) {
                continue;
            }
            const float2 way = v.xy + float2(d);
            const float far = dot(way, way);
            if (far < least && all(gSecond.Load(int3(c + int2(way), 0)).rgb == part)) {
                least = far;
                best = float4(way, v.zw);
            }
        }
    }
    return best;
}
