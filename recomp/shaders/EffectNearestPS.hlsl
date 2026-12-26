// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend: the faces around each pixel, by the
// nearest line of each (EffectSeamPS), by jump flooding: again and again, over
// half as far. Where three, five or more edges meet in a corner, all its faces
// count.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

// Whether `a` is of one surface with each of four faces, kept by what they are made of (sameSurface).
struct Four {
    float4 part, piece, x, y, z;
};
bool4 sameAsAny(Four of, Face a, bool bevel) {
    const bool4 there = and(of.part != 0.0f, of.piece == a.piece);
    const bool4 round_both = and((bool4)(!bevel && a.part < 0.0f), of.part < 0.0f);
    const bool4 alike = and(or((bool4)(a.piece >= 4096.0f), of.part == a.part), (of.x * a.n.x + of.y * a.n.y + of.z * a.n.z) > (bevel ? 0.96f : 0.4f));
    return and((bool4)(a.part != 0.0f), and(there, or(round_both, alike)));
}

// (Its lines are kept as vectors: a GPU is slow at arrays that are looked up by a number.)
float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy), m = c * kCell;
    bool any_line = false;
    [unroll]
    for (int g = 0; g < 9; g++) {
        any_line = any_line || any(gFirst.Load(int3(c + (int2(g % 3, g / 3) - 1) * gStep, 0)) != 0.0f);
    }
    [branch]
    if (!any_line) {  // (most of the picture)
        return 0.0f;
    }
    const Face own = faceAt(gSecond, m);
    const float3 here = worldAt(float2(m) + 0.5f, own.z);
    const float pixel = pixelAt(m, own), widest = reachOf(own, false, pixel);
    // No farther than it can be seen from.
    const float range = min(gRange, float(kFarthest));
    const float seen = (own.part != 0.0f) ? min(max(widest, gBlendReach) * 1.5f / pixel + 2.0f * kCell, range) : range;
    float4 kept = 0.0f, far_off = seen * seen;
    uint4 which = 0u;      // the lines kept: where, to which side, of which effect
    Four faces = (Four)0;  // and the faces they are kept for
    [loop]
    for (int i = 0; i < 9; i++) {
        const int2 away = int2((i + 4) % 9 % 3, (i + 4) % 9 / 3) - 1;  // (the one here first)
        const float4 there = gFirst.Load(int3(c + away * gStep, 0));
        [branch]
        if (!any(there != 0.0f)) {
            continue;
        }
        [unroll]
        for (int k = 0; k < 4; k++) {
            Line l = unpackLine(there[k]);
            l.way += away * gStep * kCell;
            const float far = dot(float2(l.way), float2(l.way));
            const uint name = uint(l.way.x + 2048) << 20 | uint(l.way.y + 2048) << 8 | uint(l.side) << 1 | (l.blend ? 1u : 0u);
            // (What the game shades as round has no edges.)
            [branch]
            if (there[k] != 0.0f && (l.blend || own.part >= 0.0f) && far < max(max(far_off.x, far_off.y), max(far_off.z, far_off.w)) && all(abs(l.way) <= kFarthest) &&
                !any(which == name)) {
                const Face one = faceAt(gSecond, m + l.way), two = faceAt(gSecond, m + l.way + past(l.side));
                const bool2 mine = bool2(sameSurface(own, one, !l.blend), sameSurface(own, two, !l.blend));
                // The blend's are this face's own; the bevel's may be across the corner, of the same thing.
                bool counts = own.part == 0.0f || any(mine);
                [branch]
                if (!counts && !l.blend && own.piece == one.piece && own.piece == two.piece) {
                    counts = distance(worldAt(float2(m + l.way) + 0.5f, one.z), here) <= widest * 1.5f;
                }
                [unroll]
                for (int j = 0; j < 2; j++) {
                    Face f = one;
                    if (j == 1) {
                        f = two;
                    }
                    // Instead of the same face farther off, or of the farthest.
                    const float farthest = max(max(far_off.x, far_off.y), max(far_off.z, far_off.w));
                    const bool4 same = and(and(kept != 0.0f, (which & 1u) == (l.blend ? 1u : 0u)), sameAsAny(faces, f, !l.blend));
                    const bool4 most = far_off == farthest;
                    const bool4 slot = any(same) ? bool4(same.x && !any(same.yzw), same.y && !any(same.zw), same.z && !same.w, same.w)
                                                 : bool4(most.x, most.y && !most.x, most.z && !any(most.xy), most.w && !any(most.xyz));
                    const bool4 taken = and(and(slot, (bool4)(counts && !mine[j])), far < far_off);
                    l.second = j == 1;
                    kept = select(taken, (float4)packLine(l), kept);
                    far_off = select(taken, (float4)far, far_off);
                    which = select(taken, (uint4)name, which);
                    faces.part = select(taken, (float4)f.part, faces.part);
                    faces.piece = select(taken, (float4)f.piece, faces.piece);
                    faces.x = select(taken, (float4)f.n.x, faces.x);
                    faces.y = select(taken, (float4)f.n.y, faces.y);
                    faces.z = select(taken, (float4)f.n.z, faces.z);
                }
            }
        }
    }
    return kept;
}
