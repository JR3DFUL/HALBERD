// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend: whether a cell or one next to it
// has any lines (EffectNearestPS), as EffectEdgesPS looks for them.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    float4 any_of = 0.0f;
    [unroll]
    for (int i = 0; i < 9; i++) {
        any_of += float4(gFirst.Load(int3(int2(pos.xy) + int2(i % 3, i / 3) - 1, 0)) != 0.0f);
    }
    return any(any_of > 0.0f) ? 1.0f : 0.0f;
}
