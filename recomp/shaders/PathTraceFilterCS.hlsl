// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, one edge-aware a-trous pass (3x3 taps
// `step` pixels apart; weights fall off with depth and normal differences,
// and for sun visibility also with its own difference, which keeps shadow
// edges). The last pass turns sun visibility and sky+bounce into the ratio
// RT64's picture is multiplied by, or into a debug view.

#include "PathTraceCommon.hlsli"

float3 debugView(uint mode, Surface s, float4 v, float3 ratio, uint idx) {
    switch (mode) {
    case 1: return s.albedo.rgb;
    case 2: return s.normal * 0.5f + 0.5f;
    case 3: return ratio * 0.5f;
    case 4: return v.xxx;
    case 5: return v.yzw / max(gParams.skyColor.rgb, 1e-3f) * 0.5f;
    case 6: return frac(log2(max(s.depth, 1e-3f)));
    case 7: {
        const float4 raw = gNoisy[idx];
        const float nl = sunCosine(s, gParams.sunDir.xyz);
        // Characters (the game lights them) keep their shading: only what
        // blocks the light counts. Scenery shaded beforehand (vertex
        // colours) is lit by the sun's angle too: brighter toward it,
        // darker away, against the angle its own shading stands for.
        const bool lit = (gMaterials[s.material].y & PT_MAT_LIT) != 0u;
        const float nlRef = lit ? nl : lerp(nl, gParams.relight.y, gParams.relight.x);
        const float3 den = gParams.sunColor.rgb * nlRef + gParams.skyColor.rgb;
        return (gParams.sunColor.rgb * (nl * raw.x) + raw.yzw) / max(den, 1e-3f) * 0.5f;
    }
    default: return s.albedo.rgb;
    }
}

[numthreads(PT_GROUP, PT_GROUP, 1)]
void CSMain(uint2 id : SV_DispatchThreadID) {
    if (any(id >= gParams.size.xy)) {
        return;
    }
    const uint n = pixelCount();
    const uint idx = pixelIndex(id);
    const uint cur = gParams.counts.w;
    const int step = int(gPass.pass.x);
    const uint src = gPass.pass.y;
    const uint dst = gPass.pass.z;
    const bool last = gPass.pass.w != 0u;
    const Surface s = unpackSurface(gGBuffer[cur * n + idx]);
    const float4 center = gFilter[src * n + idx];
    float4 result = center;
    if (s.hit) {
        const float kernel[3] = { 0.25f, 0.5f, 0.25f };
        const float depthTol = gParams.tuning2.y * s.depth * float(step);
        float sunSum = center.x * 0.25f, sunWeight = 0.25f;
        float3 skySum = center.yzw * 0.25f;
        float skyWeight = 0.25f;
        [unroll]
        for (int dy = -1; dy <= 1; dy++) {
            [unroll]
            for (int dx = -1; dx <= 1; dx++) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                const int2 c = int2(id) + int2(dx, dy) * step;
                if (any(c < 0) || any(c >= int2(gParams.size.xy))) {
                    continue;
                }
                const uint nidx = pixelIndex(uint2(c));
                const Surface ns = unpackSurface(gGBuffer[cur * n + nidx]);
                if (!ns.hit) {
                    continue;
                }
                const float4 v = gFilter[src * n + nidx];
                float w = kernel[dx + 1] * kernel[dy + 1];
                w *= exp(-abs(ns.depth - s.depth) / max(depthTol, 1e-6f));
                w *= pow(saturate(dot(ns.normal, s.normal)), gParams.tuning2.z);
                const float ws = w * exp(-abs(v.x - center.x) * 3.0f);
                sunSum += v.x * ws;
                sunWeight += ws;
                skySum += v.yzw * w;
                skyWeight += w;
            }
        }
        result = float4(sunSum / sunWeight, skySum / skyWeight);
    }
    gFilter[dst * n + idx] = result;
    if (!last) {
        return;
    }

    float3 ratio = float3(1.0f, 1.0f, 1.0f);
    if (s.hit) {
        const float nl = sunCosine(s, gParams.sunDir.xyz);
        const float3 den = gParams.sunColor.rgb * nl + gParams.skyColor.rgb;
        const float3 num = gParams.sunColor.rgb * (nl * result.x) + result.yzw;
        ratio = clamp(num / max(den, 1e-3f), gParams.tuning.x, gParams.compose.w);
    }
    const uint mode = gParams.overlaySize.w;
    if (mode != 0u) {
        gOutput[idx] = float4(debugView(mode, s, result, ratio, idx), s.hit ? 1.0f : 0.0f);
    }
    else {
        gOutput[idx] = float4(ratio, s.hit ? 1.0f : 0.0f);
    }
}
