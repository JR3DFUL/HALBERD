// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things, at half the picture's
// size, side by side: what they changed of the picture before them
// (gFirst), with how far out of focus they are in the alpha
// (EffectBehindPS puts it there); and the picture with them, with how far out
// of focus what is behind them is (gSecond: EffectFocusPS).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int half_width = int(gPass.size.z) / 2;
    const bool whole = int(pos.x) >= half_width;
    const int2 c = int2(int(pos.x) - (whole ? half_width : 0), int(pos.y)) * 2 + int2(gEffect.rect.xy);
    const float3 now = fourAt(c);
    return whole ? float4(now, saturate(gSecond.Load(int3((c - int2(gEffect.rect.xy)) / 2, 0)).a * 2.0f))
                 : float4(now - gFirst.SampleLevel(gLinear, float2(c + 1) / gPass.size.xy, 0.0f).rgb, 0.0f);
}
