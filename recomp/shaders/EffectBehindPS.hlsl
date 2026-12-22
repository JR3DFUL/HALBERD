// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field: a level's farther parts, which the game may
// draw without depth, before the rest. Their triangles (EffectMotionVS.hlsl)
// over EffectFocusPS's alpha, where the picture has no depth: as far out of
// focus as they are away, not as the sky.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1, in float way_off : TEXCOORD2) : SV_TARGET {
    if (depthAt(int2(pos.xy) * 2 + int2(gEffect.rect.xy)) < 1.0f) {
        discard;
    }
    return float4(0.0f, 0.0f, 0.0f, outOfFocus(way_off));
}
