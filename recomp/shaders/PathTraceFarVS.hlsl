// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, the far side of a level, which the game draws
// without depth: its triangles over again (src/path_trace_render.cpp), as
// RT64 places them (RasterVS.hlsl), for the depth they would have.

struct FarCB {
    float4 screen;  // the game's screen: width, height; 1: lit as the scene is, 0: left as it is; -
    float4 place;   // on the target: scale x, y, offset x, y
};
[[vk::push_constant]] ConstantBuffer<FarCB> gFar : register(b0);
StructuredBuffer<float4> gPlaces : register(t1);  // RT64's vertices, on the game's screen

void VSMain(in uint id : SV_VertexID, out float4 pos : SV_Position, out float none : TEXCOORD0) {
    float4 p = gPlaces[id];
    p.xy -= gFar.screen.xy * 0.5f;
    p.xy /= float2(gFar.screen.x * 0.5f, gFar.screen.y * -0.5f);
    p.xyz *= p.w;
    p.xy = p.xy * gFar.place.xy + gFar.place.zw * p.w;
    none = (gFar.screen.z > 0.0f) ? 0.0f : 1.0f;
    pos = p;
}
