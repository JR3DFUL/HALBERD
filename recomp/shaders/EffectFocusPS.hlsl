// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field and tilt shift: the picture at half its size
// and, in the alpha, how far each point is out of focus (part of the most).

#include "EffectCommon.hlsli"

float outOfFocus(float2 at) {
    float blur = 0.0f;
    const float most = max(gEffect.focus.y, gEffect.focus.z);
    if (gEffect.focus.y > 0.0f) {
        float sharp = gEffect.focus.x;
        if (sharp <= 0.0f) {  // nobody to look at: what is in the middle
            const float2 middle = (gEffect.rect.xy + gEffect.rect.zw) * 0.5f;
            sharp = 1e9f;
            [unroll]
            for (int i = 0; i < 9; i++) {
                const float2 q = middle + float2(i % 3 - 1, i / 3 - 1) * (gEffect.rect.w - gEffect.rect.y) * 0.08f;
                sharp = min(sharp, farOff(q, depthAt(int2(q))));
            }
        }
        const float w = farOff(at, depthAt(int2(at)));
        blur = saturate((abs(w - sharp) / w - 0.12f) / 0.6f) * gEffect.focus.y;
    }
    const float away = abs(at.y - gEffect.focus.w) / (gEffect.rect.w - gEffect.rect.y);
    blur = max(blur, saturate((away - 0.12f) / 0.35f) * gEffect.focus.z);
    return blur / max(most, 1e-3f);
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float3 sum = colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1));
    return float4(sum * 0.25f, outOfFocus(float2(c) + 1.0f));
}
