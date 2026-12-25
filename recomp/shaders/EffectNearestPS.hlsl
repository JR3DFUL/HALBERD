// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend: how far each pixel is from the nearest
// line of its own surface (EffectSeamPS), by jump flooding: again and again,
// over half as far. At half the size.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy), m = middle(c);
    const int step = int(gPass.more.z);
    float4 best = 0.0f;
    float least = 1e9f;
    Face own;
    bool known = false;
    [loop]
    for (int i = 0; i < 9; i++) {
        const int2 d = int2(i % 3, i / 3) - 1;
        const float4 v = gFirst.Load(int3(c + d * step, 0));
        if (v.z == 0.0f) {
            continue;
        }
        const float2 way = v.xy + float2(d * step * 2);
        const float far = dot(way, way);
        if (far >= least) {
            continue;
        }
        if (!known) {
            own = faceAt(gSecond, m);
            known = true;
        }
        // (Either side of it.)
        const int2 s = m + int2(way);
        const bool bevel = gPass.more.x > 0.0f;
        if (own.part == 0.0f || sameSurface(own, faceAt(gSecond, s), bevel) || sameSurface(own, faceAt(gSecond, s + past(v.z)), bevel)) {
            least = far;
            best = float4(way, v.zw);
        }
    }
    return best;
}
