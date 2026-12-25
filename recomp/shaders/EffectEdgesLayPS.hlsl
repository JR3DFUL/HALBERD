// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend, onto the picture (EffectEdgesPS).

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float4 v = gFirst.Load(int3(int2(pos.xy), 0));
    if (v.a <= 0.0f) {
        discard;
    }
    return v;
}
