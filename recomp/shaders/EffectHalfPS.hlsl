// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom: the picture at half its size, before flames,
// sparks and the like are drawn over it.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    return float4((colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1))) * 0.25f, 1.0f);
}
