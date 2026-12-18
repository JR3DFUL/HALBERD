// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, one path per internal pixel per frame.
// Primary ray -> surface; a shadow ray toward a point of the sun's disc; a
// cosine-weighted ray that either sees the sky or finds the surface the
// bounce light comes from (lit by the sun, with its own shadow ray, and by
// the sky). Surfaces the game lights itself (characters, whose shading moves
// with them) only get the sun's shadows. Writes the G-buffer and the noisy
// sun visibility and sky+bounce.
// The four rays go through one traversal call in a loop (one copy of the
// traversal code in the shader: fewer registers, more threads in flight).

#include "PathTraceCommon.hlsli"

float3 toLinear(float3 c) {
    return c * c;  // the picture's colours are near gamma 2
}

#define STAGE_PRIMARY 0u
#define STAGE_SUN 1u
#define STAGE_SKY 2u
#define STAGE_BOUNCE_SUN 3u
#define STAGE_DONE 4u

[numthreads(PT_GROUP, PT_GROUP, 1)]
void CSMain(uint2 id : SV_DispatchThreadID) {
    if (any(id >= gParams.size.xy)) {
        return;
    }
    const uint idx = pixelIndex(id);
    const uint cur = gParams.counts.w;
    const float3 sunDir = gParams.sunDir.xyz;
    Rng rng = makeRng(id, gParams.size.z, 0u);

    float3 origin, dir;
    primaryRay(gParams, float2(id) + 0.5f, origin, dir);
    float tmax = PT_INF;
    uint kind = PT_RAY_PRIMARY;

    Surface s;
    s.hit = false;
    s.twoSided = false;
    s.material = 0u;
    s.depth = 0.0f;
    s.normal = -dir;
    s.albedo = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 p = 0.0f;           // the primary hit, off the surface
    float3 ng = 0.0f;
    float sunVis = 0.0f;
    float3 skyBounce = gParams.skyColor.rgb;
    float3 bounceAlbedo = 0.0f;
    float bounceLight = 0.0f;  // n.l at the bounce
    bool litByGame = false;    // the game lights it (characters): only the sun's shadows are traced

    uint stage = STAGE_PRIMARY;
    [loop]
    while (stage != STAGE_DONE) {
        const Hit h = traceRay(origin, dir, tmax, kind);
        const bool hit = h.tri != 0xFFFFFFFFu;
        if (stage == STAGE_PRIMARY) {
            if (!hit) {
                break;
            }
            const float3 pos = origin + dir * h.t;
            const Attributes at = triangleAttributes(h.tri, h.u, h.v);
            ng = geometricNormal(h.tri);
            ng = (dot(ng, dir) > 0.0f) ? -ng : ng;
            float3 ns = normalize(at.normal);
            ns = (dot(ns, ng) < 0.0f) ? -ns : ns;
            s.hit = true;
            s.twoSided = (gTriInfo[h.tri].w & PT_TRI_TWOSIDED) != 0u;
            s.material = at.material;
            s.depth = mulCols(gParams.clipFromWorld, float4(pos, 1.0f)).w;
            s.normal = ns;
            s.albedo = surfaceAlbedo(at);
            litByGame = (gMaterials[at.material].y & PT_MAT_LIT) != 0u;
            const float offset = max(gParams.skyColor.w, h.t * 2e-4f);
            p = pos + ng * offset;
            // Next: a point of the sun's disc, if the sun is in front (of
            // either face, for a two-sided surface).
            float3 t, b;
            basis(sunDir, t, b);
            const float r = sqrt(rng.next()) * gParams.sunDir.w;
            const float phi = 6.28318530718f * rng.next();
            const float3 l = normalize(sunDir + (t * cos(phi) + b * sin(phi)) * r);
            const float3 sunSide = (s.twoSided && (dot(ng, sunDir) < 0.0f)) ? -ng : ng;
            origin = pos + sunSide * offset;
            if ((sunCosine(s, sunDir) > 0.0f) && (dot(sunSide, l) > 0.0f)) {
                dir = l;
                tmax = PT_INF;
                kind = PT_RAY_SHADOW;
                stage = STAGE_SUN;
                continue;
            }
            stage = STAGE_SUN;  // falls through to set up the sky ray
        }
        else if (stage == STAGE_SUN) {
            sunVis = hit ? 0.0f : 1.0f;
        }
        if (litByGame) {
            break;  // the game's own lighting stands for the sky and bounce
        }
        else if (stage == STAGE_SKY) {
            if (!hit) {
                break;
            }
            const Attributes bt = triangleAttributes(h.tri, h.u, h.v);
            float3 bg = geometricNormal(h.tri);
            bg = (dot(bg, dir) > 0.0f) ? -bg : bg;
            float3 bn = normalize(bt.normal);
            bn = (dot(bn, bg) < 0.0f) ? -bn : bn;
            bounceAlbedo = toLinear(surfaceAlbedo(bt).rgb);
            bounceLight = max(dot(bn, sunDir), 0.0f);
            skyBounce = bounceAlbedo * (gParams.sunColor.rgb * bounceLight + gParams.skyColor.rgb * gParams.tuning2.w) * gParams.tuning.y;
            if ((bounceLight > 0.0f) && (gParams.counts.z != 0u)) {
                origin = origin + dir * h.t + bg * max(gParams.skyColor.w, h.t * 2e-4f);
                dir = sunDir;
                tmax = PT_INF;
                kind = PT_RAY_SHADOW;
                stage = STAGE_BOUNCE_SUN;
                continue;
            }
            break;
        }
        else {  // STAGE_BOUNCE_SUN
            if (hit) {
                skyBounce = bounceAlbedo * (gParams.skyColor.rgb * gParams.tuning2.w) * gParams.tuning.y;
            }
            break;
        }

        // After the sun: the sky, or the surface its light bounces off.
        float3 d = cosineSample(s.normal, rng.next(), rng.next());
        const float dg = dot(d, ng);
        d = (dg <= 0.0f) ? normalize(d - ng * (2.0f * dg)) : d;
        origin = p;
        dir = d;
        tmax = gParams.sunColor.w;
        kind = 0u;
        stage = STAGE_SKY;
    }

    gGBuffer[cur * pixelCount() + idx] = packSurface(s);
    gNoisy[idx] = s.hit ? float4(sunVis, skyBounce) : float4(1.0f, gParams.skyColor.rgb);
}
