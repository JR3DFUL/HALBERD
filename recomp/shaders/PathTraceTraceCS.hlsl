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
// What the things that glow (stars, flames) give a surface is worked out, all
// of them; a ray toward one, picked by how much it lights the surface, tells
// how much of that something is in the way of.
// The rays go through one traversal call in a loop (one copy of the
// traversal code in the shader: fewer registers, more threads in flight).

#include "PathTraceCommon.hlsli"

#define STAGE_PRIMARY 0u
#define STAGE_SUN 1u
#define STAGE_SKY 2u
#define STAGE_BOUNCE_SUN 3u
#define STAGE_GLOW 4u
#define STAGE_DONE 5u

// Light that comes off a surface, with so much of the surface's hue: a little
// for sunlight (all of it would turn what stands on grass green), more than
// it has for what gives off light itself.
float3 bounced(float3 c, float hue) {
    const float l = luminance(c);
    return max(l + (c - l) * hue, 0.0f) * gParams.bounceLight.w;
}

// The light of glow i at a surface, and the way there.
float3 glowAt(uint i, float3 p, float3 n, bool twoSided, out float3 l, out float away) {
    const float4 g = gGlows[i * 2];
    const float4 c = gGlows[i * 2 + 1];
    const float3 to = g.xyz - p;
    const float d = max(length(to), 1e-3f);
    l = to / d;
    away = max(d - g.w, 0.0f);
    if (away >= c.w) {
        return 0.0f;
    }
    const float nl = dot(n, l);
    const float x = away / c.w, y = x / 0.35f;
    const float fade = 1.0f - x * x;
    return c.rgb * (gParams.colour.z * (twoSided ? abs(nl) : max(nl, 0.0f)) * fade * fade / (1.0f + y * y));
}

[numthreads(PT_GROUP, PT_GROUP, 1)]
void CSMain(uint2 id : SV_DispatchThreadID) {
    if (any(id >= gParams.size.xy)) {
        return;
    }
    const uint idx = pixelIndex(id);
    const uint cur = gParams.counts.w;
    const float3 sunDir = gParams.sunDir.xyz;
    const Spread each = makeSpread(id, gParams.size.z);          // (the sun, what glows: every time)
    const Spread other = makeSpread(id, gParams.size.z >> 1u);   // (the sky: every other time)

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
    float3 origin0 = 0.0f;     // on it
    float3 round_pos = 0.0f;   // on the round surface it stands for
    float past = 0.0f;
    float3 prevPos = 0.0f;
    float3 factor = 1.0f;
    float3 way = 0.0f;
    float sunVis = 0.0f;
    float through = 1.0f;      // how much of the sun it takes
    bool curved = false;       // its corners' normals are not its own: part of a round thing
    float3 indirect = gParams.skyColor.rgb;
    float3 bounceAlbedo = 0.0f;
    float bounceLight = 0.0f;  // n.l at the bounce
    bool halved = false;       // not this time
    float3 glow = 0.0f;        // what the glows give, with nothing in the way
    float glowVis = 1.0f;      // whether the one picked is seen
    float3 glowWay = 0.0f;
    float glowAway = 0.0f;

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
            s.twoSided = ((word & PT_TRI_TWOSIDED) != 0u) || ((gMaterials[at.material * 2].y & PT_MAT_CLOUD) != 0u);
            through = ((gMaterials[at.material * 2].y & PT_MAT_CLOUD) != 0u) ? 0.6f : 1.0f;
            s.moving = (word & PT_TRI_MOVING) != 0u;
            s.material = at.material;
            s.depth = mulCols(gParams.clipFromWorld, float4(pos, 1.0f)).w;
            s.normal = ns;
            s.albedo = float4(surfaceAlbedo(at).rgb, ((gMaterials[at.material * 2].y & PT_MAT_FOG) != 0u) ? at.color.a : 0.0f);
            factor = colourFactor(at);
            way = motion(h.tri, h.u, h.v);
            const uint4 corners = gTriInfo[h.tri];
            curved = min(abs(dot(ng, normalize(gVerts[corners.x * 3].xyz))),
                         min(abs(dot(ng, normalize(gVerts[corners.y * 3].xyz))), abs(dot(ng, normalize(gVerts[corners.z * 3].xyz))))) < 0.995f;
            prevPos = pos - way * gParams.picture.x;
            const float offset = max(gParams.skyColor.w, h.t * 2e-4f);
            p = pos + ng * offset;
            origin0 = pos;
            // Where the round surface is that its flat triangles stand for: from
            // there a triangle at the edge of the shade is not in that of the
            // next one (Hanika, "Hacking the Shadow Terminator"). `past`: a ray
            // to a light that this triangle faces away from, but the round
            // surface does not, starts behind the triangle.
            round_pos = pos;
            if (curved) {
                const float3 v0 = gTris[h.tri * 3].xyz, e1 = gTris[h.tri * 3 + 1].xyz, e2 = gTris[h.tri * 3 + 2].xyz;
                const float3 at_corner[3] = { v0, v0 + e1, v0 + e2 };
                const float share[3] = { 1.0f - h.u - h.v, h.u, h.v };
                const uint which[3] = { corners.x, corners.y, corners.z };
                [unroll]
                for (uint k = 0u; k < 3u; k++) {
                    float3 cn = normalize(gVerts[which[k] * 3].xyz);
                    cn = (dot(cn, ng) < 0.0f) ? -cn : cn;
                    round_pos -= cn * (min(dot(pos - at_corner[k], cn), 0.0f) * share[k]);
                }
                past = max(length(e1), length(e2));
            }
            {
                const uint count = uint(gParams.colour.y);
                float pick = each.one(0x5BD1E995u);
                float sum = 0.0f;
                [loop]
                for (uint i = 0u; i < count; i++) {
                    float3 l;
                    float d;
                    const float3 c = glowAt(i, p, s.normal, s.twoSided, l, d);
                    const float w = c.r + c.g + c.b;
                    if (w <= 1e-3f) {
                        continue;
                    }
                    sum += w;
                    glow += c;
                    // (One number for them all: what is left of it after each is as even.)
                    const float at = pick * sum;
                    pick = saturate((at < w) ? at / w : (at - w) / max(sum - w, 1e-6f));
                    if (at < w) {
                        glowWay = l;
                        glowAway = d;
                    }
                }
            }
            // Next: a point of the sun's disc, if the sun is in front (of
            // either face, for a two-sided surface).
            float3 t, b;
            basis(sunDir, t, b);
            const float2 disc = each.pair(uint2(0u, 0u));
            const float r = sqrt(disc.x) * gParams.sunDir.w;
            const float phi = 6.28318530718f * disc.y;
            const float3 l = normalize(sunDir + (t * cos(phi) + b * sin(phi)) * r);
            const float3 sunSide = (s.twoSided && (dot(ng, sunDir) < 0.0f)) ? -ng : ng;
            const bool behind = curved && (dot(sunSide, l) <= 0.02f) && (dot(sunSide, l) > -0.3f);
            origin = (curved ? round_pos : pos) + sunSide * offset + l * (gTris[h.tri * 3 + 2].w + (behind ? past : 0.0f));  // (a sprite's shadow is not on itself)
            if ((sunCosine(s, sunDir) > 0.0f) && (behind || (dot(sunSide, l) > 0.0f))) {
                dir = l;
                tmax = sunFar;
                kind = sunLimited ? PT_RAY_BLOCKER : PT_RAY_SHADOW;
                stage = STAGE_SUN;
                continue;
            }
            stage = STAGE_SUN;  // falls through to set up the sky ray
        }
        else if (stage == STAGE_SUN) {
            sunVis = through * (!hit ? 1.0f : (sunLimited ? saturate((h.t / sunReach - 0.6f) / 0.8f) : 0.0f));
        }
        else if (stage == STAGE_SKY) {
          if (hit) {  // (else the sky's light)
            const Attributes bt = triangleAttributes(h.tri, h.u, h.v);
            float3 bg = geometricNormal(h.tri);
            bg = (dot(bg, dir) > 0.0f) ? -bg : bg;
            float3 bn = normalize(bt.normal);
            bn = (dot(bn, bg) < 0.0f) ? -bn : bn;
            const float gives = asfloat(gMaterials[bt.material * 2 + 1].z);
            if ((gives > 0.0f) && ((colourLight(bt.material) <= 0.0f) || (strongColour(surfaceAlbedo(bt).rgb) > 0.5f))) {  // lava, a lamp
                const uint own = gMaterials[bt.material * 2 + 1].w;
                indirect = bounced((own != 0u) ? unpackColor(own).rgb : surfaceAlbedo(bt).rgb, 1.15f) * gives;
                bounceLight = 0.0f;
            }
            else {
            bounceAlbedo = bounced(surfaceAlbedo(bt).rgb, gParams.colour.x);
            bounceLight = dot(bn, sunDir);
            bounceLight = ((gMaterials[bt.material * 2].y & PT_MAT_CLOUD) != 0u) ? abs(bounceLight) * 0.4f : max(bounceLight, 0.0f);
            indirect = bounceAlbedo * (gParams.sunColor.rgb * bounceLight + gParams.bounceLight.rgb);
            if ((bounceLight > 0.0f) && ((gParams.counts.z & 1u) != 0u)) {
                origin = origin + dir * h.t + bg * max(gParams.skyColor.w, h.t * 2e-4f) + sunDir * gTris[h.tri * 3 + 2].w;
                dir = sunDir;
                tmax = sunFar;
                kind = PT_RAY_SHADOW;
                stage = STAGE_BOUNCE_SUN;
                continue;
            }
            }
          }
        }
        else if (stage == STAGE_BOUNCE_SUN) {
            if (hit) {
                indirect = bounceAlbedo * gParams.bounceLight.rgb;
            }
        }
        else {  // STAGE_GLOW
            glowVis = hit ? 0.0f : 1.0f;
            break;
        }

        if (stage >= STAGE_SKY) {
            // Last: one of the glows.
            if (glowAway <= 0.0f) {
                break;
            }
            origin = (dot(ng, glowWay) < 0.0f) ? p - ng * (2.0f * dot(p - origin0, ng)) : p;
            if (curved && (dot(s.normal, glowWay) > 0.0f)) {
                origin = round_pos + (p - origin0) + glowWay * ((dot(ng, glowWay) <= 0.02f && dot(ng, glowWay) > -0.3f) ? min(past, glowAway * 0.5f) : 0.0f);
            }
            dir = glowWay;
            tmax = glowAway;
            kind = PT_RAY_SHADOW;
            stage = STAGE_GLOW;
            continue;
        }

        // After the sun: the sky, or the surface its light bounces off. Every
        // other pixel has it, and the others the next time.
        if (((id.x + id.y + gParams.size.z) & 1u) != 0u) {
            halved = true;
            break;
        }
        const float2 side = other.pair(uint2(0x9E3779B9u, 0x3C6EF372u));
        float3 d = cosineSample(s.normal, side.x, side.y);
        const float dg = dot(d, ng);
        d = (dg <= 0.0f) ? normalize(d - ng * (2.0f * dg)) : d;
        origin = p;
        dir = d;
        tmax = gParams.sunColor.w;
        kind = 0u;
        stage = STAGE_SKY;
    }

    gGBuffer[cur * pixelCount() + idx] = packSurface(s);
    gNoisy[idx] = s.hit ? float4(packTwo(sunVis, halved ? 0.0f : glowVis), halved ? -1.0f : indirect) : float4(packTwo(1.0f, 1.0f), gParams.skyColor.rgb);
    gAux[idx] = float4(prevPos, glow.r);
    gAux[pixelCount() + idx] = float4(packTwo(glow.g, glow.b), factor);
    uint4 one, two;
    packPlace(s.hit ? s.depth : -1.0f, ng, curved, s.moving ? way : 0.0f, one, two);
    gOutput[idx * 2u] = one;
    gOutput[idx * 2u + 1u] = two;
}
