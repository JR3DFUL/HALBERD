// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things, at half the picture's
// size, side by side: what they changed of the picture before them
// (EffectUnderPS), with how far out of focus they are in the alpha
// (EffectBehindPS puts it there); and the picture with them, with how far out
// of focus what is behind them is.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int half_width = int(gPass.size.z) / 2;
    const bool whole = int(pos.x) >= half_width;
    const int2 c = int2(int(pos.x) - (whole ? half_width : 0), int(pos.y)) * 2 + int2(gEffect.rect.xy);
    float3 now = 0.0f;
    float4 under = 0.0f;
    [unroll]
    for (int k = 0; k < 4; k++) {
        const int2 at = c + int2(k & 1, k >> 1);
        now += colorAt(at) * 0.25f;
        under += gFirst.Load(int3(at, 0)) * 0.25f;
    }
    return whole ? float4(now, under.a) : float4(now - under.rgb, 0.0f);
}
