// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things: the picture before them
// and, in the alpha, how far out of focus it is itself (EffectFocusPS's, half
// as large): as far as it is, it is blurred again together with what is over it.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 uv = (pos.xy - gEffect.rect.xy) * 0.5f / gPass.size.xy;
    return float4(colorAt(int2(pos.xy)), saturate(gFirst.SampleLevel(gLinear, uv, 0.0f).a * 2.0f));
}
