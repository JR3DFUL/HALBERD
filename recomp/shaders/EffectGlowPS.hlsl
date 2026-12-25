// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: bloom: the triangles that give off light, in the
// picture's own colour (EffectMotionVS.hlsl draws them), at half the size.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const int2 c = int2(pos.xy) * 2 + int2(gEffect.rect.xy);
    const float depth = depthAt(c);
    // (A sea of lava may be drawn as a backdrop, without depth.)
    // (What has a halo is there only where it left its depth: not in the clear corners of a cut-out picture.)
    const bool halo = gPass.size.x < 0.0f, clear = gPass.size.x < -50.0f;  // (kNoDepth: one sees through it)
    float off = clear ? pos.z - depth : abs(pos.z - depth);
    if (halo) {
        // (Any of the pixel's four: where two things meet it would be of neither.)
        for (int i = 1; i < 4; i++) {
            const float d = pos.z - depthAt(c + int2(i & 1, i >> 1));
            off = min(off, clear ? d : abs(d));
        }
    }
    if (((depth < 1.0f) || halo) && (off > fwidth(pos.z) * 2.0f + 1e-6f)) {
        discard;
    }
    float3 sum = colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1));
    if (gPass.more.w > 0.0f) {
        sum = gPass.more.rgb * max(sum.r, max(sum.g, sum.b));
    }
    // (Less than 0: a halo. It keeps its own shades, for bloom is only laid around it: EffectUpPS.hlsl.)
    return float4(sum * 0.25f * (abs(gPass.size.x) - (clear ? 100.0f : 0.0f)), halo ? 1.0f : 0.0f);
}
