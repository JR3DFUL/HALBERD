// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: the picture at half its size and, in the alpha, how far each point is out of focus (part of the most).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    return float4(fourAt(c), outOfFocus(farOff(float2(c) + 1.0f, depthAt(c + 1))));
}
