// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field for see-through things: the cells of
// EffectGlassNearPS, each with those that reach it.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy), last = int2(gPass.size.xy) - 1;
    const int far = int(ceil((gEffect.focus.y * 0.5f + 1.0f) / float(kGlassCell)));
    float4 found = float4(0.0f, 0.0f, 1.0f, 0.0f);
    [loop]
    for (int y = -far; y <= far; y++) {
        [loop]
        for (int x = -far; x <= far; x++) {
            const float4 v = gFirst.Load(int3(clamp(c + int2(x, y), 0, last), 0));
            found = float4(max(found.rg, v.rg), min(found.b, v.b), 0.0f);
        }
    }
    return found;
}
