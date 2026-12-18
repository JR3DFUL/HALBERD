// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, lights RT64's picture in the swap chain
// image. The ratio (PathTraceFilterCS) is upsampled bilinearly; the blend
// state does the multiply: pass 0 (destination x source) darkens with
// min(r, 1), pass 1 (destination x source + destination) brightens with
// max(r - 1, 0). The picture is near gamma 2.2, the ratio is linear. Pixels
// the game drew 2D over (the overlay mask) are left alone; a debug view is
// blended over the picture instead.

#define PT_COMPOSE
#include "PathTraceCommon.hlsli"

struct ComposeCB {
    uint4 mode;  // pass (0 darken, 1 brighten, 2 debug)
};
[[vk::push_constant]] ConstantBuffer<ComposeCB> gCompose : register(b0);
ConstantBuffer<Params> gParams : register(b1);
StructuredBuffer<float4> gOutput : register(t2);
StructuredBuffer<uint> gOverlay : register(t3);

float4 fetchOutput(int2 c) {
    c = clamp(c, int2(0, 0), int2(gParams.size.xy) - 1);
    return gOutput[uint(c.y) * gParams.size.x + uint(c.x)];
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 w = pos.xy;
    if (w.x >= gParams.compose.z) {
        discard;  // the split debug view's unlit half
    }
    if (gParams.overlaySize.z != 0u) {
        // Left and right of the 4:3 columns ("expand") the edge columns hold:
        // a 2D rectangle across the whole frame is stretched to the sides.
        int2 fb = int2(floor(gParams.overlayMap.xy + gParams.overlayMap.zw * w));
        fb.x = clamp(fb.x, 0, int(gParams.overlaySize.x) - 1);
        if ((fb.y >= 0) && (fb.y < int(gParams.overlaySize.y))) {
            const uint i = uint(fb.y) * gParams.overlaySize.x + uint(fb.x);
            if (((gOverlay[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu) >= 128u) {
                discard;
            }
        }
    }
    const float2 ip = (w - gParams.windowRect.xy) / gParams.windowRect.zw * float2(gParams.size.xy) - 0.5f;
    const float2 base = floor(ip);
    const float2 f = ip - base;
    const int2 b = int2(base);
    const float4 v = lerp(lerp(fetchOutput(b), fetchOutput(b + int2(1, 0)), f.x),
                          lerp(fetchOutput(b + int2(0, 1)), fetchOutput(b + int2(1, 1)), f.x), f.y);
    const uint mode = gCompose.mode.x;
    if (mode == 2u) {
        return float4(v.rgb, v.a * gParams.compose.y);
    }
    if (v.a <= 1e-3f) {
        discard;
    }
    const float3 r = pow(max(v.rgb, 0.0f), gParams.compose.x);
    return (mode == 0u) ? float4(min(r, 1.0f), 1.0f) : float4(max(r - 1.0f, 0.0f), 0.0f);
}
