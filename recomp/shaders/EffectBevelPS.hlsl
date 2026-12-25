// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel. Where two flat faces meet in a corner,
// the corner is rounded off: in a band to either side of it the picture of one
// face goes over into what is as far around the corner on the other. At the
// corner itself it is half of each, seen from either face, so no edge is left;
// and as the way it faces turns there, it catches the light. From the depth
// alone: the faces around a pixel are planes in it, and where two of them cross
// is known exactly. Corners that are nearly flat stay, and so do outlines, where what is behind is no neighbour.
// What the game shades as round, its characters, is left out, and an inward
// corner counts only within one material: a block does not go over into the grass
// it stands on (gSecond: EffectPartsPS).
// The picture there, and how near the corner it is (EffectBevelLayPS puts it on).

#include "EffectCommon.hlsli"

// The cosine of the turn from which on a corner counts, and is one in full (19, 32 degrees).
static const float kBlunt = 0.945f, kSharp = 0.85f;
static const float kWidest = 4.0f;  // how much wider a band can be than set

// How the depth goes on to one side of the pixel, along its own surface:
// depth is linear across a flat one. `bent`: how far from a line that is.
float slope(int2 c, int2 d, float centre, inout float bent) {
    const float a1 = depthAt(c - d), a2 = depthAt(c - d * 2), b1 = depthAt(c + d), b2 = depthAt(c + d * 2);
    const float a = abs(2.0f * a1 - a2 - centre), b = abs(2.0f * b1 - b2 - centre);
    const float by = (a < b) ? centre - a1 : b1 - centre;
    bent = max(bent, min(a, b) / (abs(by) + 2e-7f));
    return by;
}

float4 mul4(float4 m[4], float4 v) {
    return m[0] * v.x + m[1] * v.y + m[2] * v.z + m[3] * v.w;
}

float3 worldAt(float2 at, float depth) {
    const float4 h = worldH(at, depth);
    return h.xyz / h.w;
}

// Where the surface at a pixel is, and which way it faces; `bent`: that it is not flat there.
float3 facing(int2 c, float depth, float3 eye, out float3 p, out float size, out float bent) {
    bent = 0.0f;
    const float2 at = float2(c) + 0.5f;
    p = worldAt(at, depth);
    const float3 across = worldAt(at + float2(1.0f, 0.0f), depth + slope(c, int2(1, 0), depth, bent)) - p;
    const float3 down = worldAt(at + float2(0.0f, 1.0f), depth + slope(c, int2(0, 1), depth, bent)) - p;
    size = min(length(across), length(down));
    const float3 n = normalize(cross(across, down));
    return (dot(n, eye - p) < 0.0f) ? -n : n;
}

// The picture (gFirst) between its pixels.
float3 pictureAt(float2 at) {
    const float2 b = at - 0.5f;
    const int2 c = int2(floor(b));
    const float2 f = b - float2(c);
    const int2 low = int2(gEffect.rect.xy), high = int2(gEffect.rect.zw) - 1;
    const float3 v00 = gFirst.Load(int3(clamp(c, low, high), 0)).rgb, v10 = gFirst.Load(int3(clamp(c + int2(1, 0), low, high), 0)).rgb;
    const float3 v01 = gFirst.Load(int3(clamp(c + int2(0, 1), low, high), 0)).rgb, v11 = gFirst.Load(int3(clamp(c + int2(1, 1), low, high), 0)).rgb;
    return lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y);
}

float2 onScreen(float3 place, out bool before) {
    const float4 h = mul4(gEffect.clipFromWorld, float4(place, 1.0f));
    before = h.w > 1e-3f;
    return float2(gEffect.fromClip[0].x + gEffect.fromClip[0].y * h.x / max(h.w, 1e-3f), gEffect.fromClip[0].z + gEffect.fromClip[0].w * h.y / max(h.w, 1e-3f));
}

// The band along a face, `way` from the corner: at least this many pixels wide
// however flat the face is seen, or there is no room for one picture to go
// over into the other. `pixel`: how far one is along it.
float band(float3 corner, float3 way, float reach, out float pixel) {
    bool a, b;
    const float across = distance(onScreen(corner, a), onScreen(corner + way * reach, b));
    pixel = reach / max(across, 0.1f);
    return (a && b) ? reach * clamp(5.0f / max(across, 0.1f), 1.0f, kWidest) : reach;
}

// What is seen at a place in the world, if that is what is seen there.
bool seenAt(float3 place, float slack, out float3 color) {
    bool before;
    const float2 at = onScreen(place, before);
    color = 0.0f;
    if (!before || any(at < gEffect.rect.xy + 0.5f) || any(at > gEffect.rect.zw - 0.5f)) {
        return false;
    }
    const float d = depthAt(int2(at));
    if (d >= 1.0f || distance(worldAt(float2(int2(at)) + 0.5f, d), place) > slack) {
        return false;
    }
    color = pictureAt(at);
    return true;
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float4 as_it_is = 0.0f;
    const int2 c = int2(pos.xy);
    const float depth = depthAt(c);
    if (depth >= 1.0f || gSecond.Load(int3(c, 0)).r < 0.0f) {
        return as_it_is;  // (what is round has no edges, only faces)
    }
    const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w;
    float3 p;
    float size, bent;
    const float3 n = facing(c, depth, eye, p, size, bent);
    const float reach = gPass.more.y;
    const float pixels = min(reach / max(size, 1e-4f), (gEffect.rect.w - gEffect.rect.y) * 0.05f);
    if (pixels < 1.0f || bent > 0.4f) {
        return as_it_is;  // (too far off to see)
    }
    // The faces it meets, two at most (the corner of a box has three), and how
    // far it is along this one to where they cross.
    float3 facing_of[2] = {n, n};
    float far_from[2] = {1e9f, 1e9f}, seen[2] = {0.0f, 0.0f};
    float inward[2] = {1.0f, 1.0f};  // -1: it is
    float own_seen = 0.0f;
    const float part_of = gSecond.Load(int3(c, 0)).r;
    [loop]
    for (int i = 0; i < 28; i++) {
        const float r = sqrt((float(i) + 0.5f) / 28.0f);
        const float a = float(i) * 2.3999632f + 0.4f;
        const int2 d = int2(round(float2(cos(a), sin(a)) * max(r * pixels * 1.25f, 1.0f)));
        const float qd = depthAt(c + d);
        if (qd >= 1.0f) {
            continue;
        }
        float3 q;
        float unused, uneven;
        const float3 m = facing(c + d, qd, eye, q, unused, uneven);
        if (uneven > 0.2f) {
            continue;
        }
        const float turn = dot(n, m);
        const float3 v = q - p;
        const float slack = reach * 0.03f;
        if (turn > 0.98f) {
            own_seen += (abs(dot(v, n)) < slack) ? 1.0f : 0.0f;
            continue;
        }
        if (turn > kBlunt || dot(v, v) > reach * reach * 36.0f) {
            continue;
        }
        // An outward corner: each lies behind the other's plane. An inward one: before it.
        const bool outer = dot(v, n) <= slack && dot(v, m) >= -slack, inner = dot(v, n) >= -slack && dot(v, m) <= slack;
        if (!outer && !(inner && part_of > 0.0f && gSecond.Load(int3(c + d, 0)).r == part_of)) {
            continue;
        }
        const float side = outer ? 1.0f : -1.0f;
        const float off = max(dot(v, m) * side, 0.0f) / sqrt(max(1.0f - turn * turn, 1e-3f));
        if (off > reach * kWidest) {
            continue;
        }
        const int k = (seen[0] == 0.0f || dot(facing_of[0], m) > 0.95f) ? 0 : (seen[1] == 0.0f || dot(facing_of[1], m) > 0.95f) ? 1 : 2;
        if (k == 2) {
            continue;
        }
        if (off < far_from[k]) {
            far_from[k] = off;
            facing_of[k] = m;
            inward[k] = side;
        }
        seen[k] += 1.0f;
    }
    if (seen[0] + seen[1] <= 0.0f || own_seen < 2.0f) {
        return as_it_is;
    }
    // The light: from above, from the viewer's side and a little from the left.
    const float3 view = normalize(eye - p);
    const float3 right = normalize(cross(float3(0.0f, 1.0f, 0.0f), view) + float3(1e-4f, 0.0f, 0.0f));
    const float3 half_way = normalize(normalize(float3(0.0f, 0.85f, 0.0f) + view * 0.5f - right * 0.35f) + view);
    const float3 own = gFirst.Load(int3(c, 0)).rgb;
    const float strength = min(gPass.more.x, 1.0f) * smoothstep(1.0f, 3.0f, pixels);
    float3 picture = own;
    float shine = 0.0f, most = 0.0f, lost = 0.0f;
    [unroll]
    for (int k = 0; k < 2; k++) {
        if (seen[k] <= 0.0f) {
            continue;
        }
        const float3 m = facing_of[k];
        // Along this face to the corner, and as far again along the other.
        const float3 edge = normalize(cross(n, m));
        float3 to = cross(edge, n), on = cross(edge, m);
        to = (dot(to, m) * inward[k] < 0.0f) ? -to : to;
        on = (dot(on, n) * inward[k] > 0.0f) ? -on : on;
        const float3 corner = p + to * far_from[k];
        float own_pixel, pixel;
        const float mine = band(corner, -to, reach, own_pixel), others = band(corner, on, reach, pixel);
        const float near = saturate(1.0f - far_from[k] / mine);
        if (near <= 0.0f) {
            continue;
        }
        float3 its = own;
        bool there = false;
        [unroll]
        for (int part = 0; part < 4 && !there; part++) {
            // (Less far where that is not seen: a thin face, the other end of it.)
            // (And past the corner's own pixels, which may still have this face's picture.)
            const float far = max((1.0f - near) * others * (1.0f - 0.3f * float(part)), pixel * 1.6f);
            float3 found;
            if (seenAt(corner + on * far, max(max(size, pixel) * 3.0f, others * 0.06f), found)) {
                its = found;
                there = true;
            }
        }
        if (!there) {
            lost = max(lost, near);
            continue;
        }
        most = max(most, near);
        const float sharp = smoothstep(kBlunt, kSharp, dot(n, m)) * strength;
        const float share = 0.5f * near * near * sharp;
        picture = lerp(picture, its, share);
        // It faces halfway between the two at the corner.
        const float3 rounded = normalize(n * (1.0f - share) + m * share);
        const float usual = lerp(pow(saturate(dot(n, half_way)), 20.0f), pow(saturate(dot(m, half_way)), 20.0f), share);
        shine = max(shine, (pow(saturate(dot(rounded, half_way)), 20.0f) - usual) * smoothstep(0.75f, 0.5f, dot(n, m)) * max(inward[k], 0.0f));
    }
    if (lost > most) {
        return as_it_is;  // (what the pixels around it have, then)
    }
    picture += (1.0f - saturate(picture)) * (picture * 0.5f + 0.06f) * max(shine, 0.0f) * min(gPass.more.x, 1.5f);
    return float4(picture, most);
}
