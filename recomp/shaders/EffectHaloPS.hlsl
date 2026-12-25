// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom with depth of field: where something with a halo is
// (EffectGlowPS's alpha) and how far out of focus it is there (EffectFocusPS's), for
// EffectBlurPS to blur the one as it does the picture.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int3 c = int3(int2(pos.xy), 0);
    return float4(gFirst.Load(c).aaa, gSecond.Load(c).a);
}
