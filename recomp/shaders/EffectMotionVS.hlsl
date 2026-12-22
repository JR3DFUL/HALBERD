// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: motion blur: the scene drawn over again, with where each
// corner was in the last picture (EffectMotionPS.hlsl).

#include "EffectCommon.hlsli"

StructuredBuffer<float4> gPlaces : register(t7);  // RT64's vertices: on the game's screen, in the world,
StructuredBuffer<float4> gWorld : register(t8);
StructuredBuffer<float4> gColors : register(t10);
StructuredBuffer<float4> gWays : register(t9);    // and how far they went since the last picture

void VSMain(in uint id : SV_VertexID, out float4 pos : SV_Position, out float4 now : TEXCOORD0, out float4 before : TEXCOORD1, out float way_off : TEXCOORD2,
            out float there : TEXCOORD3) {
    const float4 place = gPlaces[id], world = gWorld[id], way = gWays[id];
    // As RT64 places it (RasterVS.hlsl).
    float4 p = place;
    p.xy -= gEffect.screen.xy * 0.5f;
    p.xy /= float2(gEffect.screen.x * 0.5f, gEffect.screen.y * -0.5f);
    p.xyz *= p.w;
    p.xy = p.xy * gPass.screen.xy + gPass.screen.zw * p.w;
    pos = p;
    way_off = p.w;
    there = (gPass.more.y > 0.0f) ? gColors[id].a : (gPass.more.y < 0.0f) ? 1.0f - gColors[id].a : 1.0f;  // (water that ends in the distance)
    const float4 w = float4(world.xyz, 1.0f), v = float4(world.xyz - way.xyz, 1.0f);
    now = gEffect.clipFromWorld[0] * w.x + gEffect.clipFromWorld[1] * w.y + gEffect.clipFromWorld[2] * w.z + gEffect.clipFromWorld[3];
    before = gEffect.prevClipFromWorld[0] * v.x + gEffect.prevClipFromWorld[1] * v.y + gEffect.prevClipFromWorld[2] * v.z + gEffect.prevClipFromWorld[3];
}
