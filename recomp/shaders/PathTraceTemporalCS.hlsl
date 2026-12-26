// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, temporal accumulation. Each pixel's surface
// is found in the last frame where it was then (its vertices' last positions
// through last frame's clip_from_world: a walking character keeps its
// history); history whose depth or normal does not match is dropped. Sun
// visibility keeps a short history clamped to the pixel's neighbours (a
// moving shadow follows at once), sky and bounce a longer one (shorter on
// moving surfaces). That one is not clamped to the few samples around it, as
// they are too noisy to say what the light is: a second average of only the
// latest samples, and how far they lie apart, tell when the light really
// changed, and only then is the older light let go. History of another
// colour of surface is dropped too: nothing trails a moving object.

#include "PathTraceCommon.hlsli"

[numthreads(PT_GROUP, PT_GROUP, 1)]
void CSMain(uint2 id : SV_DispatchThreadID) {
    if (any(id >= gParams.size.xy)) {
        return;
    }
    const uint n = pixelCount();
    const uint idx = pixelIndex(id);
    const uint cur = gParams.counts.w;
    const uint prev = cur ^ 1u;
    const uint4 surface = gGBuffer[cur * n + idx];
    const Surface s = unpackSurface(surface);
    float4 noisy = gNoisy[idx];
    if (!s.hit) {
        gHistory[(cur * n + idx) * 2 + 0] = noisy;
        gHistory[(cur * n + idx) * 2 + 1] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gFilter[idx] = packFiltered(false, 0.0f, 0u, noisy);
        return;
    }

    const float2 visible = unpackTwo(noisy.x);  // (of the sun, of the glows)
    noisy.x = visible.x;

    // Neighbourhood of this frame's samples.
    float sunMin = noisy.x, sunMax = noisy.x;
    float glowMin = 1.0f, glowMax = 0.0f, glowSum = 0.0f;
    float3 skySum = 0.0f;
    float count = 0.0f;
    [unroll]
    for (int dy = -1; dy <= 1; dy++) {
        [unroll]
        for (int dx = -1; dx <= 1; dx++) {
            const int2 c = int2(id) + int2(dx, dy);
            if (any(c < 0) || any(c >= int2(gParams.size.xy))) {
                continue;
            }
            const float4 v = gNoisy[pixelIndex(uint2(c))];
            const float2 both = unpackTwo(v.x);
            const float seen = both.y;
            sunMin = min(sunMin, both.x);
            sunMax = max(sunMax, both.x);
            if (v.y >= 0.0f) {  // (every other pixel has light from the sky and bounces)
                skySum += v.yzw;
                glowSum += seen;
                glowMin = min(glowMin, seen);
                glowMax = max(glowMax, seen);
                count += 1.0f;
            }
        }
    }
    const float3 skyMean = skySum / max(count, 1.0f);
    const bool given = noisy.y >= 0.0f;
    noisy.yzw = given ? noisy.yzw : skyMean;

    const float glowMean = glowSum / max(count, 1.0f);

    // No history (just uncovered, or a moving object): start from the
    // neighbours' mean, not the single noisy sample.
    float4 history = float4(noisy.x, skyMean);
    float glowHistory = glowMean;
    float2 lengths = float2(0.0f, 0.0f);
    const float meanLuma = luminance(skyMean);
    float2 latest = float2(meanLuma, meanLuma * meanLuma);  // of the sky and bounce's brightness: its average, that of its square
    if (gParams.size.w != 0u) {
        const float3 q = pixelFromWorld(gParams, gParams.prevClipFromWorld, gAux[idx].xyz);
        const float2 pp = q.xy - 0.5f;
        const float2 base = floor(pp);
        const float2 f = pp - base;
        float4 sum = 0.0f;
        float glowOld = 0.0f;
        float4 lenSum = 0.0f;
        float weight = 0.0f;
        [unroll]
        for (int k = 0; k < 4; k++) {
            const int2 c = int2(base) + int2(k & 1, k >> 1);
            if (any(c < 0) || any(c >= int2(gParams.size.xy))) {
                continue;
            }
            const uint pidx = pixelIndex(uint2(c));
            const Surface ps = unpackSurface(gGBuffer[prev * n + pidx]);
            const float3 colourStep = ps.albedo.rgb - s.albedo.rgb;
            if (!ps.hit || (dot(colourStep, colourStep) > 0.25f) || (abs(ps.depth - q.z) > gParams.tuning2.y * q.z) ||
                (dot(ps.normal, s.normal) < 0.85f)) {
                continue;
            }
            const float w = ((k & 1) ? f.x : 1.0f - f.x) * ((k >> 1) ? f.y : 1.0f - f.y);
            const float4 old = gHistory[(prev * n + pidx) * 2 + 0];
            const float2 seen = unpackTwo(old.x);
            sum += float4(seen.x, old.yzw) * w;
            glowOld += seen.y * w;
            lenSum += gHistory[(prev * n + pidx) * 2 + 1] * w;
            weight += w;
        }
        if (weight > 1e-3f) {
            history = sum / weight;
            glowHistory = glowOld / weight;
            lengths = lenSum.xy / weight;
            latest = lenSum.zw / weight;
        }
    }

    history.x = clamp(history.x, sunMin, sunMax);
    if (given && (lengths.y >= 0.5f)) {
        const float own = luminance(noisy.yzw);
        const float a = max(1.0f / (lengths.y + 1.0f), gParams.debug.y * (1.0f / 65536.0f));
        latest = lerp(latest, float2(own, own * own), a);
        // How far chance alone takes the latest samples' average.
        const float chance = sqrt(max(latest.y - latest.x * latest.x, 0.0f) * a / (2.0f - a));
        const float old = luminance(history.yzw);
        const float apart = abs(old - latest.x), most = chance * 2.5f + 0.01f;
        if (apart > most) {
            const float go = 1.0f - most / apart;
            history.yzw *= lerp(1.0f, latest.x / max(old, 1e-3f), go);
            lengths.y *= 1.0f - go;
        }
    }
    const float aSun = max(1.0f / (lengths.x + 1.0f), gParams.tuning.z);
    const float aSky = (!given || (lengths.y < 0.5f)) ? 0.0f : max(1.0f / (lengths.y + 1.0f), s.moving ? gParams.tuning2.w : gParams.tuning.w);
    float4 acc;
    const float glowNew = given ? visible.y : 0.0f;
    const float glow = given ? lerp(clamp(glowHistory, glowMin, glowMax), (lengths.y < 0.5f) ? glowMean : glowNew, max(1.0f / (lengths.y + 1.0f), gParams.tuning.z)) : glowHistory;
    acc.x = packTwo(lerp(history.x, noisy.x, aSun), glow);
    acc.yzw = lerp(history.yzw, noisy.yzw, aSky);
    gHistory[(cur * n + idx) * 2 + 0] = acc;
    gHistory[(cur * n + idx) * 2 + 1] = float4(min(lengths + float2(1.0f, given ? 1.0f : 0.0f), 255.0f), latest);
    gFilter[idx] = packFiltered(true, s.depth, surface.y, acc);
}
