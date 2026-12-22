// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, lights RT64's picture in the swap chain
// image. Each pixel of the picture casts its own ray (through the picture's
// camera: an in-between picture's lies between the traced frame's and the
// one before) and finds which of the nearest traced pixels saw the same
// surface: their triangles are tested against the ray, the nearest one hit
// is the pixel's surface, its point is found in the traced frame and the
// factor is interpolated there from the traced pixels on that surface only.
// So the light keeps the picture's edges (no halo from a lower internal
// resolution) and follows the camera from the moment it was traced for. At an
// edge, where the picture blends two surfaces, it is the blend's (blended()). The blend state
// does the multiply: twice the picture times half the factor (up to 2).
// Pixels the game drew 2D over (the overlay mask) are left alone; a debug
// view is blended over the picture instead.

#define PT_COMPOSE
#include "PathTraceCommon.hlsli"

struct ComposeCB {
    uint4 mode;  // 0 light, 2 debug
};
[[vk::push_constant]] ConstantBuffer<ComposeCB> gCompose : register(b0);
StructuredBuffer<float4> gOutput : register(t2);    // internal pixels: factor, the primary hit's triangle (-1: none); then: the picture's colour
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

// The picture's colour at a traced pixel.
float3 fetchColour(int2 c) {
    c = clampPixel(c);
    return gOutput[gParams.size.x * gParams.size.y + uint(c.y) * gParams.size.x + uint(c.x)].rgb;
}

uint triangleAt(int2 c) {
    if (any(c < 0) || any(c >= int2(gParams.size.xy))) {
        return PT_NO_TRI;
    }
    const float t = gOutput[uint(c.y) * gParams.size.x + uint(c.x)].w;
    return (t < 0.0f) ? PT_NO_TRI : uint(t + 0.5f);
}

// A ray against a triangle where the picture shows it (a moving one goes on
// from where it was traced), with some room around it: returns t (PT_INF
// when it misses the plane or the room) and the barycentrics.
struct Test {
    float t;
    float outside;  // how far out of the triangle the plane is hit (world units), 0 inside
    float u, v;
};

Test testTriangle(uint tri, float3 origin, float3 dir, float later) {
    const float4 a = gTris[tri * 3 + 0];
    float3 v0 = a.xyz;
    float3 e1 = gTris[tri * 3 + 1].xyz;
    float3 e2 = gTris[tri * 3 + 2].xyz;
    if (((asuint(a.w) & PT_TRI_MOVING) != 0u) && (later != 0.0f)) {
        const uint4 info = gTriInfo[tri];
        const float3 m0 = gVerts[info.x * 3 + 2].xyz * later;
        v0 += m0;
        e1 += gVerts[info.y * 3 + 2].xyz * later - m0;
        e2 += gVerts[info.z * 3 + 2].xyz * later - m0;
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
// triangle there; `colour`: the picture's there.
float4 upsampled(float2 w, out uint seen, out float3 colour) {
    seen = PT_NO_TRI;
    colour = 0.6f;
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
    const float later = gParams.picture.x;

    // Its surface: the nearest of the triangles the four traced pixels around
    // it saw that it hits inside, else (a thin one, or one the camera has
    // moved to) of those further out, else the nearest within the room of a
    // traced pixel.
    uint tris[4];
    float ts[4];
    uint bestTri = PT_NO_TRI;
    int2 bestPixel = b0;
    float bestT = PT_INF;
    float bestU = 0.0f, bestV = 0.0f;
    bool bestInside = false;
    uint misses = 0u;
    [loop]
    for (int k = 0; (k < 8) && ((k < 4) || !bestInside); k++) {
        const int2 side = int2(k & 1, (k >> 1) & 1);
        const int2 c = b0 + side + ((k >= 4) ? (side * 2 - 1) * 2 : 0);
        const uint tri = triangleAt(c);
        if (k < 4) {
            tris[k] = tri;
            ts[k] = -1.0f;
        }
        if (tri == PT_NO_TRI) {
            misses++;
            continue;
        }
        if ((k > 0) && (tri == tris[0])) {
            if (k < 4) ts[k] = ts[0];
            continue;
        }
        if ((k > 1) && (tri == tris[1])) {
            if (k < 4) ts[k] = ts[1];
            continue;
        }
        if ((k > 2) && (tri == tris[2])) {
            if (k < 4) ts[k] = ts[2];
            continue;
        }
        const Test r = testTriangle(tri, origin, dir, later);
        const bool inside = r.outside <= 0.0f;
        if (r.outside > spread * r.t) {
            continue;
        }
        if (k < 4) ts[k] = r.t;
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
    const float room = max(bestT * 0.01f, spread * bestT);
    float3 sum = 0.0f, tint = 0.0f;
    float total = 0.0f;
    [unroll]
    for (int n = 0; n < 4; n++) {
        const int2 c = b1 + int2(n & 1, n >> 1);
        const uint tri = triangleAt(c);
        bool match = tri == bestTri;
        [unroll]
        for (int m = 0; m < 4; m++) {
            match = match || ((tri == tris[m]) && (ts[m] >= 0.0f) && (abs(ts[m] - bestT) <= room));
        }
        if (match) {
            const float wk = max(bilinearWeight(f1, n), 1e-3f);
            sum += fetchOutput(c).rgb * wk;
            tint += fetchColour(c) * wk;
            total += wk;
        }
    }
    if (total <= 0.0f) {
        colour = fetchColour(bestPixel);
        return float4(fetchOutput(bestPixel).rgb, 1.0f);
    }
    colour = tint / total;
    return float4(sum / total, 1.0f);
}

// The window pixel in RT64's picture, in texels, as the VI samples it
// (VideoInterfacePS.hlsl): the texel to its upper left and how much of the
// others there is.
float2 textureTaps(float2 w, out int2 base) {
    float2 at = (w - gParams.grid.xy) * gParams.grid.zw;
    if (gParams.taps.x == 0u) {
        base = int2(floor(at));
        return 0.0f;
    }
    if (gParams.taps.x == 2u) {
        const float2 seam = floor(at + 0.5f);
        at = clamp((at - seam) / gParams.grid.zw + seam, seam - 0.5f, seam + 0.5f);
    }
    base = int2(floor(at - 0.5f));
    return at - 0.5f - float2(base);
}

float2 texelToWindow(float2 texel) {
    return texel / gParams.grid.zw + gParams.grid.xy;
}

int2 tracedPixel(float2 w) {
    return int2(floor((w - gParams.windowRect.xy) / gParams.windowRect.zw * float2(gParams.size.xy)));
}

// The factor at window pixel w of a picture whose pixel there is a blend: at
// an edge RT64's texels on either side (and the samples in one) show
// different surfaces, each with its own light. What the blend becomes is
// each one's colour times its light, so the factor is theirs, by how much of
// the blend's colour they are. A little more than the texel is looked at:
// where the edge is a hair off, the brighter surface keeps its light and the
// error is on the darker one, where it does not show.
float4 blended(float2 w, out uint seen) {
    // Where the light is the same all around (most of a picture), there is
    // nothing to find out.
    const float2 g0 = (w - gParams.windowRect.xy) / gParams.windowRect.zw * float2(gParams.size.xy) - 0.5f;
    const int2 b0 = int2(floor(g0));
    const float2 f0 = g0 - float2(b0);
    const int stride = (gParams.picture.x != 0.0f) ? 2 : 1;
    float3 low = 1e9f, high = -1e9f, sum = 0.0f;
    uint hits = 0u;
    [unroll]
    for (int k = 0; k < 4; k++) {
        const int2 side = int2(k & 1, k >> 1);
        const float4 near = fetchOutput(b0 + side);
        const float4 wide = fetchOutput(b0 + side + (side * 2 - 1) * stride);
        low = min(low, min(near.rgb, wide.rgb));
        high = max(high, max(near.rgb, wide.rgb));
        sum += near.rgb * bilinearWeight(f0, k);
        hits += ((near.w >= 0.0f) ? 1u : 0u) + ((wide.w >= 0.0f) ? 1u : 0u);
    }
    seen = triangleAt(int2(floor(g0 + 0.5f)));
    if (hits == 0u) {
        return float4(1.0f, 1.0f, 1.0f, 0.0f);
    }
    const float3 spread = high - low;
    if ((hits == 8u) && (max(spread.r, max(spread.g, spread.b)) < 0.06f)) {
        return float4(sum, 1.0f);
    }

    float3 colour;
    if (gParams.picture.y == 0.0f) {
        return upsampled(w, seen, colour);
    }
    int2 base;
    const float2 f = textureTaps(w, base);
    // All of it the same surface?
    const uint first = triangleAt(b0);
    bool edge = false;
    [unroll]
    for (int n = 1; n < 4; n++) {
        edge = edge || (triangleAt(b0 + int2(n & 1, n >> 1)) != first);
    }
    [unroll]
    for (int j = 0; j < 4; j++) {
        edge = edge || (triangleAt(tracedPixel(texelToWindow(float2(base + int2(j & 1, j >> 1)) + 0.5f))) != first);
    }
    if (!edge) {
        return upsampled(w, seen, colour);
    }
    // Four looks: one in each of the texels that are blended, or all in the
    // one that is shown.
    const float2 offsets[4] = { float2(-0.2f, -0.55f), float2(0.55f, -0.2f), float2(-0.55f, 0.2f), float2(0.2f, 0.55f) };
    const int2 most = int2((f.x > 0.5f) ? 1 : 0, (f.y > 0.5f) ? 1 : 0);
    const bool one = max(bilinearWeight(f, 0), max(bilinearWeight(f, 1), max(bilinearWeight(f, 2), bilinearWeight(f, 3)))) > 0.85f;
    float3 lit = 0.0f, shown = 0.0f;
    float cover = 0.0f;
    [loop]
    for (int i = 0; i < 4; i++) {
        const float share = one ? 0.25f : bilinearWeight(f, i);
        if (share < 0.02f) {
            continue;
        }
        const float2 texel = float2(base + (one ? most : int2(i & 1, i >> 1))) + 0.5f + offsets[i];
        uint tri;
        float3 c;
        const float4 v = upsampled(texelToWindow(texel), tri, c);
        seen = (tri == PT_NO_TRI) ? seen : tri;
        c = max(c, 0.02f) * share;
        lit += c * lerp(1.0f, v.rgb, v.a);
        shown += c;
        cover += v.a * share;
    }
    return float4(lit / max(shown, 1e-4f), (cover > 0.0f) ? 1.0f : 0.0f);
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    float2 w = pos.xy;
    const uint view = gParams.overlaySize.w;
    if (view == 14u) {  // the right half: what the tracer has for the left one
        const float middle = gParams.windowRect.x + floor(gParams.windowRect.z * 0.5f);
        if (w.x < middle) {
            discard;
        }
        w.x -= floor(gParams.windowRect.z * 0.5f);
        uint tri;
        float3 colour;
        return float4(upsampled(w, tri, colour).rgb, 1.0f);
    }
    if (w.x >= gParams.compose.z) {
        discard;  // the split debug view's unlit half
    }
    uint seen;
    const float4 v = blended(w, seen);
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
    return float4(lerp(1.0f, max(v.rgb, 0.0f), saturate(v.a) * asfloat(gParams.taps.y)) * 0.5f, 1.0f);
}
