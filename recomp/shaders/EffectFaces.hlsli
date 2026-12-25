// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the faces of the scene, pixel by pixel, as EffectPartsPS has them
// from the triangles themselves: exact, however steeply they are seen. For
// the edge bevel and the mesh blend.

struct Face {
    float part;   // its material, from 1 on; less than 0: the game shades it as round; 0: none
    float piece;  // which thing it is of (0: the level) and by which matrix it is drawn, a limb's
    float3 n;     // which way it faces
    float z;      // its depth in the middle of the pixel
};

float packNormal(float3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    const float2 o = (n.z >= 0.0f) ? n.xy : (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    const float2 q = round(saturate(o * 0.5f + 0.5f) * 4095.0f);
    return q.x * 4096.0f + q.y;
}

float3 unpackNormal(float v) {
    const float x = floor(v / 4096.0f);
    const float2 o = float2(x, v - x * 4096.0f) / 4095.0f * 2.0f - 1.0f;
    float3 n = float3(o, 1.0f - abs(o.x) - abs(o.y));
    const float t = saturate(-n.z);
    n.x += (n.x >= 0.0f) ? -t : t;
    n.y += (n.y >= 0.0f) ? -t : t;
    return normalize(n);
}

Face faceAt(Texture2D<float4> parts, int2 c) {
    const float4 v = parts.Load(int3(c, 0));
    Face f;
    f.part = v.r;
    f.piece = v.g;
    f.n = unpackNormal(v.b);
    f.z = v.a;
    return f;
}

float3 worldAt(float2 at, float depth) {
    const float4 h = worldH(at, depth);
    return h.xyz / h.w;
}

float2 onScreen(float3 place) {
    const float4 h = gEffect.clipFromWorld[0] * place.x + gEffect.clipFromWorld[1] * place.y + gEffect.clipFromWorld[2] * place.z + gEffect.clipFromWorld[3];
    const float w = max(h.w, 1e-3f);
    return float2(gEffect.fromClip[0].x + gEffect.fromClip[0].y * h.x / w, gEffect.fromClip[0].z + gEffect.fromClip[0].w * h.y / w);
}

// The depth of a face's plane all over the picture: x * at.x + y * at.y + z.
float3 planeOf(Face f, int2 c) {
    const float3 p = worldAt(float2(c) + 0.5f, f.z);
    const float4 w = float4(f.n, -dot(f.n, p));
    const float down = dot(w, gEffect.worldFromTarget[2]);
    const float2 way = -float2(dot(w, gEffect.worldFromTarget[0]), dot(w, gEffect.worldFromTarget[1])) / ((abs(down) > 1e-12f) ? down : 1e-12f);
    return float3(way, f.z - dot(way, float2(c) + 0.5f));
}

float depthOf(float3 plane, int2 c) {
    return dot(plane, float3(float2(c) + 0.5f, 1.0f));
}

// Whether two pixels are of one surface. The bevel goes by face; a limb is
// one surface whatever it is painted with, and a round one all around.
bool sameSurface(Face a, Face b, bool bevel) {
    if (a.part == 0.0f || b.part == 0.0f || a.piece != b.piece) {
        return false;
    }
    if (!bevel && a.part < 0.0f && b.part < 0.0f) {
        return true;
    }
    return (a.piece >= 4096.0f || a.part == b.part) && dot(a.n, b.n) > (bevel ? 0.96f : 0.4f);
}

// What the passes for the edges are told (PassCB).
#define gBevelReach gPass.more.x     // how wide to either side, in the world; 0: off
#define gBlendReach gPass.more.y
#define gStep int(gPass.more.z)      // EffectNearestPS: how many cells off it looks
#define gBevelAmount gPass.more.w
#define gBlendAmount gPass.screen.y
#define gRange gPass.screen.x        // as far as a line is looked for, in pixels
#define gThinnest gPass.screen.z     // the bevel is no less wide than this, in pixels

static const int kCell = 4;          // the lines are looked for in cells of so many pixels
static const int kFarthest = 508;    // pixels

// A line between two faces, as found in a cell (EffectSeamPS): packed, 0 is
// none. Four to a cell (EffectNearestPS).
struct Line {
    int2 way;     // from the first pixel of the cell to the one before it
    int side;     // the one past it is to the right (1) or below (2)
    bool second;  // the face it was kept for is past it, not before it
    bool blend;   // the mesh blend's, not the bevel's
    float much;   // how much of a line it is
};

// (Bits, in a number that is never too small or none at all.)
float packLine(Line l) {
    const uint2 way = uint2(l.way + 512);
    return asfloat(0x40000000u | (l.blend ? 1u << 26 : 0u) | way.x << 16 | way.y << 6 | uint(l.side - 1) << 5 | (l.second ? 16u : 0u) | uint(round(saturate(l.much) * 15.0f)));
}

Line unpackLine(float v) {
    const uint i = asuint(v);
    Line l;
    l.way = int2(i >> 16 & 1023u, i >> 6 & 1023u) - 512;
    l.side = 1 + int(i >> 5 & 1u);
    l.second = (i & 16u) != 0u;
    l.blend = (i & 1u << 26) != 0u;
    l.much = float(i & 15u) / 15.0f;
    return l;
}

int2 past(int side) {
    return (side == 1) ? int2(1, 0) : int2(0, 1);
}

// A line as it is seen from a pixel: where the two planes cross.
struct Crossing {
    Face a, b;      // the faces before and past it, from here
    float much;
    float2 at;      // the nearest pixel of that
    int2 past;      // and the one past it, of the other face
    float3 across;  // x, y, 1 in the picture -> how far from it
    float2 u;       // the way to it
    float far;      // how far it is, in pixels
    float full, mine, its;  // how wide it would be straight on, and is to either side
    float ending;   // less where it is past the line's end
};

Crossing crossingOf(Texture2D<float4> parts, Line l, int2 cell, int2 c, float reach, float least) {
    const int2 one = cell * kCell + l.way, two = one + past(l.side), before = l.second ? one : two;
    Crossing x;
    x.past = l.second ? two : one;
    x.much = l.much;
    const Face b = faceAt(parts, x.past);
    x.b = b;
    x.a = faceAt(parts, before);
    x.at = float2(before) + 0.5f;
    x.across = planeOf(x.a, before) - planeOf(b, x.past);
    x.across /= max(length(x.across.xy), 1e-12f);
    x.u = (dot(x.across.xy, float2(x.past - before)) < 0.0f) ? -x.across.xy : x.across.xy;
    // Straight to it; or to its end, where it has one before that (one pixel of
    // it is known in a cell: the next one may be more than a cell off).
    const float2 to = float2(before - c);
    const float along = max(abs(dot(to, float2(-x.u.y, x.u.x))) - float(kCell) * 1.5f, 0.0f), straight = abs(depthOf(x.across, c));
    x.far = length(float2(straight, along));
    x.ending = lerp(1.0f, smoothstep(0.2f, 0.95f, straight / max(x.far, 1e-3f)), saturate(along / 3.0f));
    // As wide as it is in the world; less on a face seen from the side.
    const float3 p = worldAt(x.at, x.a.z), edge = normalize(cross(x.a.n, b.n) + 1e-6f);
    const float full = x.full = reach / max(distance(worldAt(x.at + float2(1.0f, 0.0f), x.a.z), p), 1e-6f);
    const float2 from = onScreen(p);
    x.mine = full * clamp(abs(dot(onScreen(p + cross(edge, x.a.n) * reach) - from, x.u)) / full, least, 1.0f);
    x.its = full * clamp(abs(dot(onScreen(p + cross(edge, b.n) * reach) - from, x.u)) / full, least, 1.0f);
    if (!l.blend) {
        // (But no thinner than can be seen: the two sides have to meet at the edge.)
        const float thinnest = min(gThinnest * 0.6f, full);
        x.mine = max(x.mine, thinnest);
        x.its = max(x.its, thinnest);
    }
    return x;
}

// (An arm is small: less wide there. The bevel is as wide as it can be seen,
// far off too; `pixel`: how large one is there.)
float reachOf(Face own, bool blend, float pixel) {
    const float reach = (own.piece >= 4096.0f) ? 0.45f : 1.0f;
    return blend ? gBlendReach * reach : max(gBevelReach, (gBevelReach > 0.0f) ? gThinnest * pixel : 0.0f) * reach;
}

float pixelAt(int2 c, Face own) {
    const float2 at = float2(c) + 0.5f;
    return max(distance(worldAt(at + float2(1.0f, 0.0f), own.z), worldAt(at, own.z)), 1e-6f);
}
