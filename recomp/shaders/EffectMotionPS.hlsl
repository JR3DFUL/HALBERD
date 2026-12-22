// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: motion blur: how far each thing went, drawn over again
// where the picture shows it (its depth), in pixels.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    if (abs(pos.z - depthAt(int2(pos.xy))) > fwidth(pos.z) * 2.0f + 1e-6f) {
        discard;
    }
    const float2 went = (now.xy / now.w - before.xy / max(before.w, 1e-3f)) * float2(0.5f, -0.5f) * gEffect.target.xy * gPass.screen.xy;
    const float2 blur = went * gEffect.target.z * gEffect.bloom.z;
    const float l = length(blur);
    return float4(blur * min(1.0f, gEffect.bloom.w / max(l, 1e-3f)), 0.0f, 1.0f);
}
