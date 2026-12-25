// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the picture at the size it is shown at (EffectShrinkPS.hlsl),
// its effects done, back onto the supersampled one: shown, that is the mean of
// its pixels again.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    return gFirst.Load(int3(int2(pos.xy) / int(gPass.more.x), 0));
}
