// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, one path per internal pixel per frame.
// Primary ray -> surface; a shadow ray toward a point of the sun's disc; a
// cosine-weighted ray that either leaves the scene (sky light) or finds the
// surface the bounce light comes from, lit by the sun (with its own shadow
// ray) and by ambient light, as the legacy RT64 (MIT, DarioSamo) gathers its
// indirect light. Every surface gets all of it, characters too (their
// history follows them: the capture gives each vertex's last position).
// Writes the G-buffer, the noisy sun visibility and indirect light, and the
// hit's last position and colour factor.
// The four rays go through one traversal call in a loop (one copy of the
// traversal code in the shader: fewer registers, more threads in flight).

#include "PathTraceCommon.hlsli"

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
    s.moving = false;
    s.material = 0u;
    s.depth = 0.0f;
    s.normal = -dir;
    s.albedo = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 p = 0.0f;           // the primary hit, off the surface
    float3 ng = 0.0f;
    float3 prevPos = 0.0f;
    float3 factor = 1.0f;
    uint primaryTri = 0xFFFFFFFFu;
    float sunVis = 0.0f;
    float3 indirect = gParams.skyColor.rgb;
    float3 bounceAlbedo = 0.0f;
    float bounceLight = 0.0f;  // n.l at the bounce

    // What is further off than this shades less and less, and then not at all.
    const float sunReach = gParams.picture.w;
    const bool sunLimited = sunReach < 1e20f;
    const float sunFar = sunLimited ? sunReach * 1.4f : PT_INF;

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
            const uint word = gTriInfo[h.tri].w;
            s.hit = true;
            s.twoSided = (word & PT_TRI_TWOSIDED) != 0u;
            s.moving = (word & PT_TRI_MOVING) != 0u;
            s.material = at.material;
            s.depth = mulCols(gParams.clipFromWorld, float4(pos, 1.0f)).w;
            s.normal = ns;
            s.albedo = surfaceAlbedo(at);
            factor = colourFactor(at);
            // A dark see-through layer on it (the game's round shadow of a
            // character, whose traced shadow stands in): lightened back.
            // Only what it lies on: not the feet just in front of it.
            if ((h.layerTri != 0xFFFFFFFFu) && (h.layerT <= h.t * (1.0f + PT_LAYER_DEPTH)) &&
                (abs(dot(geometricNormal(h.layerTri), ng)) > 0.8f)) {
                const float4 layer = surfaceAlbedo(triangleAttributes(h.layerTri, h.layerU, h.layerV));
                factor /= max(1.0f - saturate(layer.a) * (1.0f - luminance(layer.rgb)), 0.25f);
            }
            prevPos = previousPosition(h.tri, h.u, h.v);
            primaryTri = h.tri;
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
            origin = pos + sunSide * offset + l * gTris[h.tri * 3 + 2].w;  // (a sprite's shadow is not on itself)
            if ((sunCosine(s, sunDir) > 0.0f) && (dot(sunSide, l) > 0.0f)) {
                dir = l;
                tmax = sunFar;
                kind = sunLimited ? PT_RAY_BLOCKER : PT_RAY_SHADOW;
                stage = STAGE_SUN;
                continue;
            }
            stage = STAGE_SUN;  // falls through to set up the sky ray
        }
        else if (stage == STAGE_SUN) {
            sunVis = !hit ? 1.0f : (sunLimited ? saturate((h.t / sunReach - 0.6f) / 0.8f) : 0.0f);
        }
        else if (stage == STAGE_SKY) {
            if (!hit) {
                break;  // the sky's light
            }
            const Attributes bt = triangleAttributes(h.tri, h.u, h.v);
            float3 bg = geometricNormal(h.tri);
            bg = (dot(bg, dir) > 0.0f) ? -bg : bg;
            float3 bn = normalize(bt.normal);
            bn = (dot(bn, bg) < 0.0f) ? -bn : bn;
            bounceAlbedo = surfaceAlbedo(bt).rgb * gParams.bounceLight.w;
            bounceLight = max(dot(bn, sunDir), 0.0f);
            indirect = bounceAlbedo * (gParams.sunColor.rgb * bounceLight + gParams.bounceLight.rgb);
            if ((bounceLight > 0.0f) && ((gParams.counts.z & 1u) != 0u)) {
                origin = origin + dir * h.t + bg * max(gParams.skyColor.w, h.t * 2e-4f) + sunDir * gTris[h.tri * 3 + 2].w;
                dir = sunDir;
                tmax = sunFar;
                kind = PT_RAY_SHADOW;
                stage = STAGE_BOUNCE_SUN;
                continue;
            }
            break;
        }
        else {  // STAGE_BOUNCE_SUN
            if (hit) {
                indirect = bounceAlbedo * gParams.bounceLight.rgb;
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
    gNoisy[idx] = s.hit ? float4(sunVis, indirect) : float4(1.0f, gParams.skyColor.rgb);
    gAux[idx] = float4(prevPos, 0.0f);
    gAux[pixelCount() + idx] = float4(s.hit ? float(primaryTri) : -1.0f, factor);
}
