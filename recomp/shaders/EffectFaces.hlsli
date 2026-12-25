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
// one surface whatever it is painted with.
bool sameSurface(Face a, Face b, bool bevel) {
    if (a.part == 0.0f || b.part == 0.0f || a.piece != b.piece) {
        return false;
    }
    return (a.piece >= 4096.0f || a.part == b.part) && dot(a.n, b.n) > (bevel ? 0.96f : 0.4f);
}

// A line between two faces, as found at half the size (EffectSeamPS): xy: how far
// the pixel before it is from the middle of the four; z: the one past it is to
// the right (1) or below (2), 0: no line; w: how much of a line it is.
int2 middle(int2 cell) {
    return cell * 2;
}

int2 past(float side) {
    return (side < 1.5f) ? int2(1, 0) : int2(0, 1);
}
