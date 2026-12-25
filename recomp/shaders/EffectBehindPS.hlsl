// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: what has no depth of its own is as far out
// of focus as it is away. Its triangles (EffectMotionVS.hlsl) over the alpha of
// EffectFocusPS or EffectGlassPS: a level's farther parts, drawn before the
// rest, where there is nothing else (gPass.size.x 0); see-through things,
// where nothing solid hides them (below 0).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1, in float way_off : TEXCOORD2) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float depth = depthAt(c);
    if ((depth < 1.0f) && ((gPass.size.x >= 0.0f) || (farOff(float2(c) + 0.5f, depth) < way_off * 0.99f))) {
        discard;
    }
    return float4(0.0f, 0.0f, 0.0f, outOfFocus(way_off));
}
