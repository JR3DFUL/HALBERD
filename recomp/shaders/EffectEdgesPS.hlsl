// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend: near a line, by how near it is, both as
// wide as they are set in the world.
//
// Bevel: the light and colour of the one face turn into those of the other,
// and close to the edge what is drawn on them goes over too: at the edge
// itself both come to the same, so none is seen. In a corner every face that
// meets there has its share, however many they are: the shares are the same
// from whichever of the faces one looks, so the corner is round and not cut
// into wedges. It catches the light besides, as the way it faces turns there.
//
// Blend: where a piece goes into another one, the picture on the other side, as
// far past the line as this is before it; half of each at the line.
//
// Onto the picture, from a copy of it (gColor).

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float spec(float3 n, float3 half_way) {
    return pow(saturate(dot(n, half_way)), 20.0f);
}

// The mean colour of a face around a place. w: how much of the face there is.
float4 meanOf(Face f, float2 at, float wide) {
    static const float2 kPlaces[5] = { float2(0, 0), float2(0.9f, 0.4f), float2(-0.4f, 0.9f), float2(-0.9f, -0.4f), float2(0.4f, -0.9f) };
    float4 sum = 0.0f;
    [unroll]
    for (int i = 0; i < 5; i++) {
        const int2 q = int2(floor(at + kPlaces[i] * wide));
        if (sameSurface(f, faceAt(gSecond, q), true)) {
            sum += float4(colorAt(q), 1.0f);
        }
    }
    return sum;
}

// A face as it is drawn, in between the pixels.
float4 drawnAt(Face f, float2 at, bool bevel) {
    const int2 low = int2(floor(at - 0.5f));
    const float2 part = at - 0.5f - float2(low);
    float4 sum = 0.0f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        const int2 q = low + int2(i & 1, i >> 1);
        const float w = ((i & 1) ? part.x : 1.0f - part.x) * ((i >> 1) ? part.y : 1.0f - part.y);
        if (w > 0.0f && sameSurface(f, faceAt(gSecond, q), bevel)) {
            sum += float4(colorAt(q), 1.0f) * w;
        }
    }
    return sum;
}

float4 bevelled(int2 c, Face own, float4 v, int2 cell) {
    const float3 here = worldAt(float2(c) + 0.5f, own.z);
    const float reach = reachOf(own, false, pixelAt(c, own));
    // Each one's share against this face's own: 1 at the edge itself.
    Crossing lines[4];
    float4 share = 0.0f;
    float4 joined = 0.0f;  // 1: a line of this face; less: of one it bends into
    float wide = 1.0f;
    [loop]
    for (int s = 0; s < 4; s++) {
        lines[s] = (Crossing)0;
        if (v[s] == 0.0f) {
            continue;
        }
        const Crossing x = crossingOf(gSecond, unpackLine(v[s]), cell, c, reach, 0.3f);
        lines[s] = x;
        float near = saturate(1.0f - x.far / x.mine);
        joined[s] = 1.0f;
        if (!sameSurface(own, x.a, true)) {
            // (Across the corner: near in the world too, not only in the picture.)
            // A face it bends into has the end of the line on its own plane too.
            const float3 end = worldAt(x.at, x.a.z);
            const float off = abs(dot(own.n, end - here)), pixel = distance(worldAt(x.at + float2(1.0f, 0.0f), x.a.z), end);
            joined[s] = (own.piece == x.a.piece) ? smoothstep(0.5f, 0.8f, dot(own.n, x.a.n)) * smoothstep(max(1.5f, pixel * 4.0f), max(0.5f, pixel * 2.0f), off) : 0.0f;
            near = min(near, saturate(2.0f - 1.5f * distance(end, here) / reach));
        }
        wide = max(wide, x.mine * 0.4f);
        const float part = 0.5f * smoothstep(0.0f, 1.0f, near) * x.much * smoothstep(0.5f, 1.5f, min(x.mine, x.its)) * min(gBevelAmount * 2.0f, 1.0f);
        share[s] = part / (1.0f - part);
    }
    // Past the end of its line there is none, unless another one meets it there;
    // and across the corner only by way of a face between them.
    const float4 whole_share = share;
    [loop]
    for (int g = 0; g < 4; g++) {
        if (share[g] <= 0.0f) {
            continue;
        }
        float met = 0.0f, over = joined[g];
        [unroll]
        for (int o = 0; o < 4; o++) {
            if (o == g || whole_share[o] <= 0.0f) {
                continue;
            }
            met = max(met, smoothstep(max(lines[g].mine * 0.35f, float(kCell) * 2.5f), float(kCell) * 1.25f, abs(dot(lines[o].across, float3(lines[g].at, 1.0f)))) * joined[o]);
            over = max(over, sameSurface(lines[o].b, lines[g].a, true) ? whole_share[o] * joined[o] : 0.0f);
        }
        share[g] = min(share[g], over) * lerp(lines[g].ending, 1.0f, met);
    }
    const float all_shares = dot(share, 1.0f);
    if (all_shares <= 0.001f) {
        return 0.0f;
    }
    // The light: from above, from the viewer's side and a little from the left.
    const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w, view = normalize(eye - here);
    const float3 right = normalize(cross(float3(0.0f, 1.0f, 0.0f), view) + float3(1e-4f, 0.0f, 0.0f));
    const float3 half_way = normalize(normalize(float3(0.0f, 0.85f, 0.0f) + view * 0.5f - right * 0.35f) + view);
    const float4 around = meanOf(own, (float2(c) + 0.5f), wide);
    float3 mean = around.rgb / max(around.w, 1.0f), turned = own.n;
    float3 drawn = colorAt(c) - mean;  // against the mean
    float usual = spec(own.n, half_way), outward = 1.0f, sharp = 0.0f, crossed = 1.0f;
    [loop]
    for (int w = 0; w < 4; w++) {
        if (share[w] <= 0.0f) {
            continue;
        }
        const Crossing x = lines[w];
        const float2 at = (float2(c) + 0.5f) + x.u * (x.far + x.far * x.its / x.mine);  // as far past it
        const float4 those = meanOf(x.b, at, wide);
        const float3 other = (those.w > 0.0f) ? those.rgb / those.w : colorAt(x.past);
        mean += other * share[w];
        const float over = share[w] * share[w] * share[w];
        const float4 its = drawnAt(x.b, at, true);
        drawn += ((its.w > 0.0f) ? its.rgb / its.w - other : 0.0f) * over;
        crossed += over;
        if (dot(x.b.n - own.n, worldAt(float2(x.past) + 0.5f, x.b.z) - here) > 0.0f) {
            turned += x.b.n * share[w];
            usual += spec(x.b.n, half_way) * share[w];
            outward += share[w];
            sharp += smoothstep(0.75f, 0.5f, dot(own.n, x.b.n)) * share[w];
        }
    }
    float3 found = saturate(drawn / crossed + mean / (1.0f + all_shares));
    const float shine = max(spec(normalize(turned), half_way) - usual / outward, 0.0f) * sharp / (1.0f + all_shares) * smoothstep(1.0f, 4.0f, wide);  // (as thin as a line it would be one)
    found += (1.0f - found) * (found * 0.5f + 0.06f) * shine * 2.0f * gBevelAmount;
    return float4(found, 1.0f);
}

// The way over into the piece on the other side: a: how much of it.
float4 blended(int2 c, Face own, Line l, int2 cell) {
    Crossing x = crossingOf(gSecond, l, cell, c, reachOf(own, true, 0.0f), 0.5f);
    if (own.part < 0.0f && x.b.part < 0.0f) {
        // Between two round things there is no straight line: by its own faces
        // each would go over in its own way. From one place where it was found
        // to the next, then.
        const float2 here = float2(c) + 0.5f;
        float2 one = 1e4f, other = 1e4f;
        [unroll]
        for (int i = 0; i < 9; i++) {
            const int2 near_it = int2(x.at) / kCell + int2(i % 3, i / 3) - 1;
            const float4 v = gFirst.Load(int3(near_it, 0));
            [unroll]
            for (int k = 0; k < 4; k++) {
                const Line o = unpackLine(v[k]);
                const float2 to = float2(near_it * kCell + o.way) + 0.5f + float2(past(o.side)) * 0.5f - here;
                if (v[k] == 0.0f || !o.blend || distance(to, one) < 0.1f || distance(to, other) < 0.1f) {
                    continue;
                }
                if (dot(to, to) < dot(one, one)) {
                    other = one;
                    one = to;
                }
                else if (dot(to, to) < dot(other, other)) {
                    other = to;
                }
            }
        }
        const float2 on = other - one;
        const float2 way = (dot(on, on) < float(kCell * kCell * 6)) ? one + on * saturate(-dot(one, on) / max(dot(on, on), 1e-3f)) : one;
        x.far = length(way);
        x.u = way / max(x.far, 1e-3f);
        x.mine = x.its = max(x.full * 0.75f, 1e-3f);
        x.ending = 1.0f;
    }
    const float near = saturate(1.0f - x.far / x.mine);
    if (near <= 0.0f) {
        return 0.0f;
    }
    float much = x.much * smoothstep(0.75f, 2.0f, x.mine) * gBlendAmount * x.ending;
    if (x.a.piece >= 4096.0f) {
        // (An arm goes over into the body it is on, not a red shoe into it.)
        const float3 one = colorAt(int2(x.at)), two = colorAt(x.past);
        const float3 d = abs(one / max(max(one.r, max(one.g, one.b)), 0.05f) - two / max(max(two.r, max(two.g, two.b)), 0.05f));
        much *= 1.0f - smoothstep(0.15f, 0.35f, max(d.r, max(d.g, d.b)));
    }
    float4 its = 0.0f;
    [loop]
    for (int nearer = 0; nearer < 4 && its.w < 0.35f; nearer++) {
        // (Nearer where it ends before.)
        its = drawnAt(x.b, float2(c) + 0.5f + x.u * (x.far + max(x.far * x.its / x.mine * (1.0f - float(nearer) * 0.3f), 1.0f)), false);
    }
    return float4((its.w > 0.0f) ? its.rgb / its.w : colorAt(x.past), 0.5f * smoothstep(0.0f, 1.0f, near) * much);
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy);
    if (gThird.Load(int3(c / kCell, 0)).r == 0.0f) {  // (most of the picture)
        discard;
        return 0.0f;
    }
    const Face own = faceAt(gSecond, c);
    if (own.part == 0.0f) {
        discard;
        return 0.0f;
    }
    // The lines as its cell has them, or, where that is of another face, one next to it.
    static const int2 kHere[9] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1), int2(-1, 0), int2(0, -1), int2(-1, -1), int2(1, -1), int2(-1, 1) };
    int2 cell = 0;
    float4 v = 0.0f;
    [loop]
    for (int k = 0; k < 9; k++) {
        cell = c / kCell + kHere[k];
        if (sameSurface(own, faceAt(gSecond, cell * kCell), own.part > 0.0f)) {
            v = gFirst.Load(int3(cell, 0));
            break;
        }
    }
    if (all(v == 0.0f)) {
        discard;
        return 0.0f;
    }
    // Only those within reach here; of the blend's the nearest alone.
    const float pixel = pixelAt(c, own);
    Line l = (Line)0;
    float nearest = 1e9f;
    [unroll]
    for (int i = 0; i < 4; i++) {
        const Line at = unpackLine(v[i]);
        const float2 way = float2(cell * kCell + at.way - c);
        if (v[i] == 0.0f) {
            continue;
        }
        if (length(way) > reachOf(own, at.blend, pixel) / pixel + float(kCell) * 1.5f) {
            v[i] = 0.0f;
        }
        else if (at.blend) {
            v[i] = 0.0f;
            if (dot(way, way) < nearest) {
                nearest = dot(way, way);
                l = at;
            }
        }
    }
    const float4 bevel = any(v != 0.0f) ? bevelled(c, own, v, cell) : 0.0f;
    const float4 blend = (nearest < 1e9f) ? blended(c, own, l, cell) : 0.0f;
    if (max(bevel.a, blend.a) <= 0.0f) {
        discard;
        return 0.0f;
    }
    if (blend.a <= 0.0f) {
        return bevel;
    }
    return float4(lerp((bevel.a > 0.0f) ? bevel.rgb : colorAt(c), blend.rgb, blend.a), 1.0f);
}
