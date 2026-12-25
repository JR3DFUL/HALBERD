// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: mesh blend, onto the picture (EffectBlendPS).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    float4 v = gFirst.Load(int3(c, 0)), sum = 0.0f;
    float count = 0.0f;
    [unroll]
    for (int i = 0; i < 9; i++) {
        const float4 o = gFirst.Load(int3(c + int2(i % 3, i / 3) - 1, 0));
        if (i != 4 && o.a > 0.0f) {
            sum += o;
            count += 1.0f;
        }
    }
    // (On the line itself a pixel may be of neither: as those around it.)
    if (count >= 6.0f && v.a < sum.a / count * 0.5f) {
        v = sum / count;
    }
    if (v.a <= 0.0f) {
        discard;
    }
    return v;
}
