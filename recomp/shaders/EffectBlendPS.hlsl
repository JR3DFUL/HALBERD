// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend: near such a line, the picture on its other
// side, as far past it as this is before it; half of each at the line, so
// none is seen. As wide as it is set in the world: less far off, and less
// on a face seen from the side. A bevel catches the light besides, as the
// way it faces turns there. a: how much of it.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    const bool bevel = gPass.more.x > 0.0f;
    // The nearest of its own surface, from the half-sized pixels around.
    static const int2 kAround[5] = { int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
    float4 seam = 0.0f;
    float least_far = gPass.screen.x * gPass.screen.x;
    int2 s = 0, t = 0;
    Face own, a, b;
    bool known = false;
    [loop]
    for (int k = 0; k < 5; k++) {
        const int2 cell = (c >> 1) + kAround[k];
        const float4 v = gFirst.Load(int3(cell, 0));
        if (v.z == 0.0f) {
            continue;
        }
        const int2 one = middle(cell) + int2(v.xy), two = one + past(v.z);
        const float2 d = float2(one - c);
        if (dot(d, d) >= least_far) {
            continue;
        }
        if (!known) {
            own = faceAt(gSecond, c);
            known = true;
        }
        const Face f = faceAt(gSecond, one), g = faceAt(gSecond, two);
        const bool before = sameSurface(own, f, bevel);
        if (before || sameSurface(own, g, bevel)) {
            least_far = dot(d, d);
            s = before ? one : two;
            t = before ? two : one;
            if (before) {
                a = f;
                b = g;
            }
            else {
                a = g;
                b = f;
            }
            seam = float4(float2(s - c), v.zw);
        }
    }
    if (seam.z == 0.0f) {
        return 0.0f;
    }
    // The line itself, where the two planes cross, and how far it is.
    const float3 off = planeOf(a, s) - planeOf(b, t);
    const float slope = max(length(off.xy), 1e-12f);
    float2 u = off.xy / slope;
    u = (dot(u, float2(t - s)) < 0.0f) ? -u : u;
    const float flat_way = length(seam.xy);
    const float far = max(clamp(abs(depthOf(off, c)) / slope, flat_way - 0.5f, flat_way + 1.5f), 0.0f);
    // How wide it is on either face, in pixels.
    const float2 at = float2(s) + 0.5f;
    const float3 p = worldAt(at, a.z);
    const float limb = (a.piece >= 4096.0f) ? 0.45f : 1.0f;  // (small: less wide there)
    const float reach = gPass.more.y * limb;
    const float full = reach / max(distance(worldAt(at + float2(1.0f, 0.0f), a.z), p), 1e-6f);
    const float3 edge = cross(a.n, b.n) / max(length(cross(a.n, b.n)), 1e-6f);
    const float2 from = onScreen(p);
    const float least = bevel ? 0.3f : 0.5f;  // (or there is no room to go over)
    const float mine = full * clamp(abs(dot(onScreen(p + cross(edge, a.n) * reach) - from, u)) / full, least, 1.0f);
    const float its = full * clamp(abs(dot(onScreen(p + cross(edge, b.n) * reach) - from, u)) / full, least, 1.0f);
    const float near = saturate(1.0f - far / mine);
    if (near <= 0.0f) {
        return 0.0f;
    }
    float much = seam.w * smoothstep(0.75f, 2.0f, mine) * min(gPass.more.w, 1.0f);
    // Not around the line's ends.
    much *= lerp(1.0f, smoothstep(0.2f, 0.95f, abs(dot(seam.xy, u)) / max(flat_way, 1e-3f)), saturate((flat_way - 1.5f) / 3.0f));
    float3 found = 0.0f;
    float weight = 0.0f;
    [loop]
    for (int part = 0; part < 4 && weight < 0.35f; part++) {
        // (Nearer where it ends before.)
        const float2 m = pos.xy + u * (far + max(far * its / mine * (1.0f - float(part) * 0.3f), 1.0f)) - 0.5f;
        const int2 low = int2(floor(m));
        const float2 f = m - float2(low);
        found = 0.0f;
        weight = 0.0f;
        [unroll]
        for (int i = 0; i < 4; i++) {
            const int2 q = low + int2(i & 1, i >> 1);
            const float k = ((i & 1) ? f.x : 1.0f - f.x) * ((i >> 1) ? f.y : 1.0f - f.y);
            if (k > 0.0f && sameSurface(b, faceAt(gSecond, q), bevel)) {
                found += colorAt(q) * k;
                weight += k;
            }
        }
    }
    found = (weight > 0.0f) ? found / weight : colorAt(t);
    if (!bevel && a.piece >= 4096.0f) {
        // (An arm goes over into the body it is on, not a red shoe into it.)
        const float3 x = colorAt(s), y = colorAt(t);
        const float3 d = abs(x / max(max(x.r, max(x.g, x.b)), 0.05f) - y / max(max(y.r, max(y.g, y.b)), 0.05f));
        much *= 1.0f - smoothstep(0.15f, 0.35f, max(d.r, max(d.g, d.b)));
    }
    const float share = 0.5f * smoothstep(0.0f, 1.0f, near);
    if (bevel && dot(b.n - a.n, worldAt(float2(t) + 0.5f, b.z) - p) > 0.0f) {
        // The light: from above, from the viewer's side and a little from the left.
        const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w;
        const float3 view = normalize(eye - p);
        const float3 right = normalize(cross(float3(0.0f, 1.0f, 0.0f), view) + float3(1e-4f, 0.0f, 0.0f));
        const float3 half_way = normalize(normalize(float3(0.0f, 0.85f, 0.0f) + view * 0.5f - right * 0.35f) + view);
        const float3 rounded = normalize(a.n * (1.0f - share) + b.n * share);
        const float usual = lerp(pow(saturate(dot(a.n, half_way)), 20.0f), pow(saturate(dot(b.n, half_way)), 20.0f), share);
        const float shine = max(pow(saturate(dot(rounded, half_way)), 20.0f) - usual, 0.0f) * smoothstep(0.75f, 0.5f, dot(a.n, b.n));
        found += (1.0f - saturate(found)) * (found * 0.5f + 0.06f) * shine * 2.0f;
    }
    return float4(found, share * much);
}
