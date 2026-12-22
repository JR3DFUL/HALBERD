// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, lights RT64's picture in the swap chain
// image. Each pixel of the picture casts its own ray (through the picture's
// camera: an in-between picture's lies between the traced frame's and the
// one before) and finds which of the nearest traced pixels saw the same
// surface: their triangles (3x3) are tested against the ray, the nearest one hit
// is the pixel's surface, its point is found in the traced frame and the
// factor is interpolated there from the traced pixels on that surface only.
// So the light keeps the picture's edges (no halo from a lower internal
// resolution) and follows the camera between traced frames. The blend state
// does the multiply: pass 0 (destination x source) darkens with min(f, 1),
// pass 1 (destination x source + destination) brightens with max(f - 1, 0).
// Pixels the game drew 2D over (the overlay mask) are left alone; a debug
// view is blended over the picture instead.

#define PT_COMPOSE
#include "PathTraceCommon.hlsli"

struct ComposeCB {
    uint4 mode;  // pass (0 darken, 1 brighten, 2 debug)
};
[[vk::push_constant]] ConstantBuffer<ComposeCB> gCompose : register(b0);
StructuredBuffer<float4> gOutput : register(t2);    // internal pixels: factor, the primary hit's triangle (-1: none)
StructuredBuffer<uint> gOverlay : register(t3);
StructuredBuffer<float4> gTris : register(t4);      // as in PathTraceCommon.hlsli

#define PT_NO_TRI 0xFFFFFFFFu

int2 clampPixel(int2 c) {
    return clamp(c, int2(0, 0), int2(gParams.size.xy) - 1);
}

float4 fetchOutput(int2 c) {
    c = clampPixel(c);
    return gOutput[uint(c.y) * gParams.size.x + uint(c.x)];
}

uint triangleAt(int2 c) {
    if (any(c < 0) || any(c >= int2(gParams.size.xy))) {
        return PT_NO_TRI;
    }
    const float t = gOutput[uint(c.y) * gParams.size.x + uint(c.x)].w;
    return (t < 0.0f) ? PT_NO_TRI : uint(t + 0.5f);
}

// A ray against a triangle where the picture shows it (a moving one between
// its last place and this one), with some room around it: returns t (PT_INF
// when it misses the plane or the room) and the barycentrics.
struct Test {
    float t;
    float outside;  // how far out of the triangle the plane is hit (world units), 0 inside
    float u, v;
};

Test testTriangle(uint tri, float3 origin, float3 dir, float weight) {
    const float4 a = gTris[tri * 3 + 0];
    float3 v0 = a.xyz;
    float3 e1 = gTris[tri * 3 + 1].xyz;
    float3 e2 = gTris[tri * 3 + 2].xyz;
    if (((asuint(a.w) & PT_TRI_MOVING) != 0u) && (weight < 1.0f)) {
        const uint4 info = gTriInfo[tri];
        const float3 p0 = gVerts[info.x * 3 + 2].xyz;
        const float3 p1 = gVerts[info.y * 3 + 2].xyz;
        const float3 p2 = gVerts[info.z * 3 + 2].xyz;
        const float3 v1 = v0 + e1, v2 = v0 + e2;
        v0 = lerp(p0, v0, weight);
        e1 = lerp(p1, v1, weight) - v0;
        e2 = lerp(p2, v2, weight) - v0;
    }
    Test r;
    r.t = PT_INF;
    r.outside = PT_INF;
    r.u = 0.0f;
    r.v = 0.0f;
    const float3 pv = cross(dir, e2);
    const float det = dot(e1, pv);
    if (abs(det) < 1e-20f) {
        return r;
    }
    const float inv = 1.0f / det;
    const float3 s = origin - v0;
    const float u = dot(s, pv) * inv;
    const float3 q = cross(s, e1);
    const float v = dot(dir, q) * inv;
    const float t = dot(e2, q) * inv;
    if (t <= 0.0f) {
        return r;
    }
    // Out of the triangle: past each edge by its barycentric times the
    // triangle's height over that edge.
    const float area2 = length(cross(e1, e2));
    const float b0 = 1.0f - u - v;
    float out0 = max(-b0, 0.0f) * area2 / max(length(e2 - e1), 1e-12f);
    float out1 = max(-u, 0.0f) * area2 / max(length(e2), 1e-12f);
    float out2 = max(-v, 0.0f) * area2 / max(length(e1), 1e-12f);
    r.t = t;
    r.outside = max(out0, max(out1, out2));
    r.u = u;
    r.v = v;
    return r;
}

float bilinearWeight(float2 f, int k) {
    return ((k & 1) ? f.x : 1.0f - f.x) * ((k >> 1) ? f.y : 1.0f - f.y);
}

// The factor at window pixel w: see the top of the file. Alpha: 1 where the
// scene is, 0 where the picture shows what is behind it. `seen`: the
// triangle there.
float4 upsampled(float2 w, out uint seen) {
    seen = PT_NO_TRI;
    const float2 ip = (w - gParams.windowRect.xy) / gParams.windowRect.zw * float2(gParams.size.xy);
    const float2 g0 = ip - 0.5f;
    const int2 b0 = int2(floor(g0));
    const float2 f0 = g0 - float2(b0);
    if (gParams.picture.y == 0.0f) {
        const float4 a = fetchOutput(b0), b = fetchOutput(b0 + int2(1, 0));
        const float4 c = fetchOutput(b0 + int2(0, 1)), d = fetchOutput(b0 + int2(1, 1));
        float3 sum = 0.0f;
        float cover = 0.0f;
        const float4 taps[4] = { a, b, c, d };
        [unroll]
        for (int k = 0; k < 4; k++) {
            const float wk = bilinearWeight(f0, k) * ((taps[k].w >= 0.0f) ? 1.0f : 0.0f);
            sum += taps[k].rgb * wk;
            cover += wk;
        }
        return float4(sum / max(cover, 1e-6f), cover);
    }

    // The picture's ray, and how wide one traced pixel is along it.
    float3 origin, dir, origin2, dir2;
    cameraRay(gParams, gParams.pictureWorldFromClip, ip, origin, dir);
    cameraRay(gParams, gParams.pictureWorldFromClip, ip + float2(1.0f, 0.0f), origin2, dir2);
    const float spread = length(dir2 - dir) * 1.5f;
    const float weight = gParams.picture.x;

    // Its surface: the nearest of the 3x3 traced pixels' triangles it hits
    // inside, else the nearest within the room of a traced pixel.
    const int2 c0 = int2(floor(ip));
    uint bestTri = PT_NO_TRI;
    int2 bestPixel = c0;
    float bestT = PT_INF;
    float bestU = 0.0f, bestV = 0.0f;
    bool bestInside = false;
    uint misses = 0u;
    [unroll]
    for (int k = 0; k < 9; k++) {
        const int2 c = c0 + int2(k % 3 - 1, k / 3 - 1);
        const uint tri = triangleAt(c);
        if (tri == PT_NO_TRI) {
            misses++;
            continue;
        }
        const Test r = testTriangle(tri, origin, dir, weight);
        const bool inside = r.outside <= 0.0f;
        if (r.outside > spread * r.t) {
            continue;
        }
        if (((gTriInfo[tri].w & PT_TRI_CUTOUT) != 0u) && (!inside || isHole(tri, r.u, r.v))) {
            continue;  // the picture shows what is behind it here
        }
        if ((inside && !bestInside) || ((inside == bestInside) && (r.t < bestT))) {
            bestTri = tri;
            bestPixel = c;
            bestT = r.t;
            bestU = r.u;
            bestV = r.v;
            bestInside = inside;
        }
    }
    if (bestTri == PT_NO_TRI) {
        if (misses > 0u) {
            return float4(1.0f, 1.0f, 1.0f, 0.0f);  // the backdrop
        }
        float3 sum = 0.0f;
        [unroll]
        for (int k = 0; k < 4; k++) {
            sum += fetchOutput(b0 + int2(k & 1, k >> 1)).rgb * bilinearWeight(f0, k);
        }
        return float4(sum, 1.0f);
    }

    seen = bestTri;

    // That point in the traced frame, and the traced pixels around it that
    // saw the same surface (the same triangle, or one the ray meets at the
    // same depth).
    const float3 traced = gTris[bestTri * 3].xyz + gTris[bestTri * 3 + 1].xyz * bestU + gTris[bestTri * 3 + 2].xyz * bestV;
    const float2 g1 = pixelFromWorld(gParams, gParams.clipFromWorld, traced).xy - 0.5f;
    const int2 b1 = int2(floor(g1));
    const float2 f1 = clamp(g1 - float2(b1), 0.0f, 1.0f);
    float3 sum = 0.0f;
    float total = 0.0f;
    [unroll]
    for (int k = 0; k < 4; k++) {
        const int2 c = b1 + int2(k & 1, k >> 1);
        const uint tri = triangleAt(c);
        if (tri == PT_NO_TRI) {
            continue;
        }
        bool match = tri == bestTri;
        if (!match) {
            const Test r = testTriangle(tri, origin, dir, weight);
            match = (r.outside <= spread * r.t) && (abs(r.t - bestT) <= max(bestT * 0.01f, spread * bestT));
        }
        if (match) {
            const float wk = max(bilinearWeight(f1, k), 1e-3f);
            sum += fetchOutput(c).rgb * wk;
            total += wk;
        }
    }
    if (total <= 0.0f) {
        return float4(fetchOutput(bestPixel).rgb, 1.0f);
    }
    return float4(sum / total, 1.0f);
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 w = pos.xy;
    if (w.x >= gParams.compose.z) {
        discard;  // the split debug view's unlit half
    }
    uint seen;
    const float4 v = upsampled(w, seen);
    if (gParams.overlaySize.z != 0u) {
        // Left and right of the 4:3 columns ("expand") the edge columns hold:
        // a 2D rectangle across the whole frame is stretched to the sides.
        int2 fb = int2(floor(gParams.overlayMap.xy + gParams.overlayMap.zw * w));
        fb.x = clamp(fb.x, 0, int(gParams.overlaySize.x) - 1);
        if ((fb.y >= 0) && (fb.y < int(gParams.overlaySize.y))) {
            // Drawn over the scene here: over what was drawn before it.
            const uint before = gOverlay[uint(fb.y) * gParams.overlaySize.x + uint(fb.x)];
            if ((before != 0u) && ((seen == PT_NO_TRI) || (asuint(gTris[seen * 3 + 1].w) < before))) {
                discard;
            }
        }
    }
    const uint mode = gCompose.mode.x;
    if (mode == 2u) {
        return float4(v.rgb, v.a * gParams.compose.y);
    }
    if (v.a <= 1e-3f) {
        discard;
    }
    const float3 r = lerp(1.0f, max(v.rgb, 0.0f), saturate(v.a));
    return (mode == 0u) ? float4(min(r, 1.0f), 1.0f) : float4(max(r - 1.0f, 0.0f), 0.0f);
}
