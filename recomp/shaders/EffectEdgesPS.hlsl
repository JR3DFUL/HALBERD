// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: smooth edges: the outlines of cut-out pictures, stepped as
// their texels are (MSAA only helps the edges of triangles), blurred along the
// way they run and hardly across it. Drawn with their own triangles
// (EffectMotionVS.hlsl): nothing else is touched.

#include "EffectCommon.hlsli"

float3 pictureAt(float2 at) {
    return gFirst.SampleLevel(gLinear, at / gPass.size.xy, 0.0f).rgb;
}

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1, in float way_off : TEXCOORD2) : SV_TARGET {
    const float amount = gPass.more.x;
    // (A stair is a texel of a picture up close: several pixels.)
    const float step = max((gEffect.rect.w - gEffect.rect.y) / lerp(720.0f, 260.0f, amount), 1.0f);
    // An outline of its own: here or near here the picture is what is seen, and
    // what is beside it is much closer or farther.
    const float own = farOff(pos.xy, depthAt(int2(pos.xy)));
    float apart = 0.0f;
    float other = abs(own - way_off);
    if (own < way_off * 0.98f) {
        discard;  // (something before it)
    }
    [loop]
    for (int i = 0; i < 8; i++) {
        const float turn = float(i) * 0.7853982f;
        const float2 at = pos.xy + float2(cos(turn), sin(turn)) * step * ((i & 1) != 0 ? 2.8f : 1.5f);
        const float d = farOff(at, depthAt(int2(at)));
        apart = max(apart, abs(d - own) / min(d, own));
        other = min(other, abs(d - way_off));
    }
    if (apart < 0.03f || other > way_off * 0.02f) {
        discard;
    }
    // Which way it runs: across it the picture changes the most.
    float xx = 0.0f, yy = 0.0f, xy = 0.0f;
    [loop]
    for (int y = -1; y <= 1; y++) {
        [loop]
        for (int x = -1; x <= 1; x++) {
            const float2 at = pos.xy + float2(x, y) * step * 1.5f;
            const float3 gx = pictureAt(at + float2(step, 0.0f)) - pictureAt(at - float2(step, 0.0f));
            const float3 gy = pictureAt(at + float2(0.0f, step)) - pictureAt(at - float2(0.0f, step));
            xx += dot(gx, gx);
            yy += dot(gy, gy);
            xy += dot(gx, gy);
        }
    }
    if (xx + yy < 0.02f) {
        discard;
    }
    const float across = 0.5f * atan2(2.0f * xy, xx - yy);
    const float2 along = float2(-sin(across), cos(across));
    // (A corner runs no way: less there.)
    const float clear = sqrt((xx - yy) * (xx - yy) + 4.0f * xy * xy) / (xx + yy);
    const float reach = step * (1.0f + 5.0f * amount) * clear;
    float3 sum = 0.0f;
    float weight = 0.0f;
    [loop]
    for (int k = -4; k <= 4; k++) {
        const float w = exp(-0.14f * float(k * k));
        const float2 at = pos.xy + along * (reach * float(k) * 0.25f);
        const float2 side = float2(along.y, -along.x) * (0.5f * step);
        sum += (pictureAt(at + side) + pictureAt(at - side)) * w;
        weight += 2.0f * w;
    }
    return float4(sum / weight, saturate(amount * 3.0f));
}
