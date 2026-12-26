// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the picture's effects: the pixels one has made anew (the
// bevel, the motion blur), over the picture's.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float4 v = gFirst.Load(int3(int2(pos.xy), 0));
    if (v.a <= 0.0f) {
        discard;
    }
    return v;
}
