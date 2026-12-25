// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things: what they changed of
// the picture before them (EffectUnderPS), at half its size, with as much of
// that as is out of focus too. EffectBehindPS puts how far out of focus they
// are in the alpha.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    float3 sum = 0.0f;
    [unroll]
    for (int k = 0; k < 4; k++) {
        const int2 at = c + int2(k & 1, k >> 1);
        const float4 under = gFirst.Load(int3(at, 0));
        sum += colorAt(at) - under.rgb * (1.0f - under.a);
    }
    return float4(sum * 0.25f, 0.0f);
}
