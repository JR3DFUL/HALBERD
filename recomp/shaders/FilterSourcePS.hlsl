// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: screen filter (shader_filters.cpp), the picture RT64 drew
// into the swap chain image back at the game's own resolution, the
// filter's source: each source pixel takes the window pixel at its centre
// (RT64 scaled the game's pixels up, so this finds them again).

struct SourceCB {
    float4 rect;  // the picture in the window: x, y, width, height (pixels)
    float4 size;  // source width, height; window width, height
};
[[vk::push_constant]] ConstantBuffer<SourceCB> gSource : register(b0);
Texture2D<float4> gPicture : register(t1);

float4 PSMain(in float4 pos : SV_Position) : SV_Target {
    const float2 p = gSource.rect.xy + pos.xy * gSource.rect.zw / gSource.size.xy;
    const int2 c = clamp(int2(p), int2(0, 0), int2(gSource.size.zw) - 1);
    return float4(gPicture.Load(int3(c, 0)).rgb, 1.0f);
}
