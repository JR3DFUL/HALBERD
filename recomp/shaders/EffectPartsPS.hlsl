// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel, first: which material each pixel is of (a number
// from 1 on; less than 0: something the game shades as round), which thing it
// is of (0: the level) and by which matrix it is drawn, a limb's. The scene's
// triangles (EffectMotionVS.hlsl), where they left their depth.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const float depth = depthAt(int2(pos.xy));
    float z = pos.z;
#ifdef PT_SAMPLES
    // (The depth is the first sample's: where that is, by how many there are.)
    uint w, h, n;
    gDepth.GetDimensions(w, h, n);
    const float2 off = (n == 2) ? float2(0.25f, 0.25f) : (n == 4) ? float2(-0.125f, -0.375f) : (n == 8) ? float2(0.0625f, -0.1875f) : 0.0f;
    z += ddx(pos.z) * off.x + ddy(pos.z) * off.y;
#endif
    // (Closely: where one thing goes into another, both are near it.)
    if (abs(z - depth) > fwidth(pos.z) * 0.004f + 1e-7f) {
        discard;
    }
    return float4(gPass.size.x, gPass.more.x, gPass.more.y, 1.0f);
}
