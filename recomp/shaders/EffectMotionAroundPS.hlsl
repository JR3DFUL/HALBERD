// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: motion blur: the cells of EffectMotionNearPS, each with
// those EffectMotionLayPS looks at from it.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy), last = int2(gPass.size.xy) - 1;
    const int far = int(ceil(gEffect.bloom.w * 0.8f / float(kMotionCell)));
    float4 found = gFirst.Load(int3(c, 0));
    [loop]
    for (int y = -far; y <= far; y++) {
        [loop]
        for (int x = -far; x <= far; x++) {
            const float4 v = gFirst.Load(int3(clamp(c + int2(x, y), 0, last), 0));
            found = float4(min(found.xy, v.xy), max(found.zw, v.zw));
        }
    }
    return found;
}
