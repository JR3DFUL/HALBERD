// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, one edge-aware a-trous pass (3x3 taps
// `step` pixels apart; weights fall off with depth and normal differences,
// and for sun visibility also with its own difference, which keeps shadow
// edges). The last pass turns sun visibility and indirect light into the
// factor RT64's picture is multiplied by, or into a debug view.

#include "PathTraceCommon.hlsli"

// All the light at a surface: the sun as far as it is seen, the eye light,
// the unshadowed ambient and the indirect light (sky and bounce), as the
// legacy RT64 (MIT, DarioSamo) adds its direct and indirect light up.
float3 totalLight(Surface s, float4 v, uint2 id) {
    float3 origin, dir;
    primaryRay(gParams, float2(id) + 0.5f, origin, dir);
    const float nl = sunCosine(s, gParams.sunDir.xyz);
    const float nv = s.twoSided ? abs(dot(s.normal, dir)) : max(-dot(s.normal, dir), 0.0f);
    const float around = 1.0f - gParams.compose.y * nl * v.x;
    const float3 light = gParams.sunColor.rgb * (nl * v.x) + v.yzw + gParams.ambient.rgb * around + gParams.ambient.w * nv;
    if (glows(s.material) && (asfloat(gMaterials[s.material * 2 + 1].z) > 0.0f)) {
        return gParams.colour.w;  // (lava, a sky that is part of the scene: the same all over)
    }
    return glows(s.material) ? max(light, gParams.colour.w) : light;
}

// The light as the picture shows it (exposure, curve). Above 1 it is eased
// (the picture's colours are lit already: brightening them further bleaches
// them).
float3 shownLight(float3 light) {
    const float3 l = pow(max(light * gParams.tuning.y, 0.0f), gParams.compose.x);
    return clamp(min(l, 1.0f) + max(l - 1.0f, 0.0f) * gParams.picture.z, gParams.tuning.x, gParams.compose.w);
}
// All that RT64's picture is multiplied by: that times the surface's colour
// over the game's shading of it.
float3 pictureFactor(float3 light, float3 colour) {
    return shownLight(light) * colour;
}

float3 debugView(uint mode, Surface s, float4 v, float3 factor, uint idx, uint2 id) {
    const float3 colour = gAux[pixelCount() + idx].yzw;
    switch (mode) {
    case 1: return s.albedo.rgb;
    case 2: return s.normal * 0.5f + 0.5f;
    case 3: return factor * 0.5f;
    case 4: return v.xxx;
    case 5: return v.yzw;
    case 6: return frac(log2(max(s.depth, 1e-3f)));
    case 7: return pictureFactor(totalLight(s, float4(unpackTwo(gNoisy[idx].x).x, gNoisy[idx].yzw), id), colour) * 0.5f;
    case 10: return colour * 0.5f;
    case 11: return s.moving ? float3(1.0f, 0.2f, 0.2f) : (isLit(s.material) ? float3(0.2f, 0.4f, 1.0f) : float3(0.3f, 0.8f, 0.3f));
    case 12: return totalLight(s, v, id) * 0.5f;
    case 13: return s.albedo.rgb * totalLight(s, v, id) * gParams.tuning.y;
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
    const uint4 own = gFilter[src * n + idx];
    const float depth = asfloat(own.x);
    const bool hit = depth >= 0.0f;
    const float3 normal = unpackNormal(own.y);
    const float2 seen = unpackTwo(asfloat(own.z));  // (of the sun, of the glows)
    const float4 center = float4(seen.x, unpackShared(own.w));
    float4 result = center;
    float glow = seen.y;
    if (hit) {
        const float kernel[3] = { 0.25f, 0.5f, 0.25f };
        const float depthTol = gParams.tuning2.y * depth * float(step);
        float sunSum = center.x * 0.25f, sunWeight = 0.25f;
        float3 skySum = center.yzw * 0.25f;
        float glowSum = glow * 0.25f;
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
                const uint4 one = gFilter[src * n + nidx];
                const float away = asfloat(one.x);
                if (away < 0.0f) {
                    continue;
                }
                const float2 other = unpackTwo(asfloat(one.z));
                const float4 v = float4(other.x, unpackShared(one.w));
                float w = kernel[dx + 1] * kernel[dy + 1];
                w *= exp(-abs(away - depth) / max(depthTol, 1e-6f));
                w *= pow(saturate(dot(unpackNormal(one.y), normal)), gParams.tuning2.z);
                // (The first pass smooths the sun's grain whatever it is; the others keep its edges.)
                const float ws = w * ((step == 1) ? 1.0f : exp(-abs(v.x - center.x) * 3.0f));
                sunSum += v.x * ws;
                sunWeight += ws;
                skySum += v.yzw * w;
                glowSum += other.y * w;
                skyWeight += w;
            }
        }
        result = float4(sunSum / sunWeight, skySum / skyWeight);
        glow = glowSum / skyWeight;
    }
    if (!last) {
        gFilter[dst * n + idx] = uint4(own.xy, asuint(packTwo(result.x, glow)), packShared(result.yzw));
        return;
    }
    const Surface s = unpackSurface(gGBuffer[cur * n + idx]);

    float3 glowing = 0.0f;
    if (s.hit) {
        glowing = float3(gAux[idx].w, unpackTwo(gAux[n + idx].x)) * glow;
        // Lamps light the shade: where it is as bright as day they are hardly
        // seen, and many of them are not many times as bright as one.
        const float day = luminance(totalLight(s, result, id));
        glowing *= lerp(1.0f, 0.2f, smoothstep(0.45f, 0.95f, day)) / (1.0f + 0.5f * max(glowing.r, max(glowing.g, glowing.b)));
        result.yzw += glowing;
    }

    // Apart from each other: a thing the game lights from below (over lava) is
    // not bright on top because its shading there is undone.
    float3 factor = float3(1.0f, 1.0f, 1.0f), undo = float3(1.0f, 1.0f, 1.0f);
    float4 around = 0.0f;
    if (s.hit) {
        const float3 colour = gAux[pixelCount() + idx].yzw;
        // (What glows keeps the colour of the game's light on it, not how dark that is.)
        undo = glows(s.material) ? min(colour.r, min(colour.g, colour.b)) : colour;
        const uint4 more = gMaterials[s.material * 2 + 1];
        if (glows(s.material) && (asfloat(more.z) <= 0.0f) && (more.w != 0u)) {
            // (kDeeper; else a model's tint)
            undo *= (more.w == 2u) ? 1.0f : (more.w == 1u) ? s.albedo.rgb / max(max(s.albedo.r, max(s.albedo.g, s.albedo.b)), 1e-3f) : unpackColor(more.w).rgb;
        }
        const float3 light = totalLight(s, result, id);
        factor = shownLight(light);
        const bool own_shades = glows(s.material) && (asfloat(more.z) <= 0.0f) && (more.w == 2u);  // (kOwnShades: as the game has it)
        if (own_shades) {
            factor = 1.0f;
            undo = 1.0f;
        }
        around = glows(s.material) ? 0.0f : float4(result.yzw, saturate(luminance(result.yzw) / max(luminance(light), 1e-3f)));
        if ((s.albedo.a > 0.0f) && !own_shades) {
            // The game's fog over the surface stays as it is.
            const float3 fog = unpackColor(gMaterials[s.material * 2 + 1].y).rgb * s.albedo.a;
            const float3 own = s.albedo.rgb / max(undo, 0.05f) * (1.0f - s.albedo.a);
            factor = (own * factor * undo + fog) / max(own + fog, 1.0f / 255.0f);
            undo = 1.0f;
        }
    }
    const uint mode = gParams.debug.x;
    const float3 light = !s.hit ? -1.0f : (mode != 0u) ? debugView(mode, s, result, factor * undo, idx, id) : factor;
    uint4 two = gOutput[idx * 3u + 1u], three;
    packLight(light, undo, packGlow(glowing, s.hit && glows(s.material), s.hit ? colourLight(s.material) : 0.0f), around, two, three);
    gOutput[idx * 3u + 1u] = two;
    gOutput[idx * 3u + 2u] = three;
}
