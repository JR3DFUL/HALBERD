// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: edge bevel and mesh blend: the faces around each pixel, by the
// nearest line of each (EffectSeamPS), by jump flooding: again and again, over
// half as far. Where three, five or more edges meet in a corner, all its faces
// count.

#include "EffectCommon.hlsli"
#include "EffectFaces.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const int2 c = int2(pos.xy), m = c * kCell;
    const float range = min(gRange, float(kFarthest));
    float widest = 0.0f;
    float4 kept = 0.0f, far_off = range * range;
    Line lines[4];
    Face faces[4];
    [unroll]
    for (int n = 0; n < 4; n++) {
        lines[n] = (Line)0;
        faces[n] = (Face)0;
    }
    Face own = (Face)0;
    float3 here = 0.0f;
    bool known = false;
    [loop]
    for (int i = 0; i < 9; i++) {
        const int2 d = (int2((i + 4) % 9 % 3, (i + 4) % 9 / 3) - 1) * gStep;  // (the one here first)
        const float4 v = gFirst.Load(int3(c + d, 0));
        [loop]
        for (int k = 0; k < 4; k++) {
            if (v[k] == 0.0f) {
                continue;
            }
            Line l = unpackLine(v[k]);
            l.way += d * kCell;
            const float far = dot(float2(l.way), float2(l.way));
            if (!known) {
                own = faceAt(gSecond, m);
                known = true;
                const float2 at = float2(m) + 0.5f;
                here = worldAt(at, own.z);
                if (own.part != 0.0f) {
                    // No farther than it can be seen from.
                    const float pixel = pixelAt(m, own);
                    widest = reachOf(own, false, pixel);
                    const float seen = min(max(widest, gBlendReach) * 1.5f / pixel + 2.0f * kCell, range);
                    far_off = seen * seen;
                }
            }
            // (What the game shades as round has no edges.)
            if ((!l.blend && own.part < 0.0f) || far >= max(max(far_off.x, far_off.y), max(far_off.z, far_off.w)) || any(abs(l.way) > kFarthest)) {
                continue;
            }
            bool again = false;
            [unroll]
            for (int a = 0; a < 4; a++) {
                again = again || (kept[a] != 0.0f && all(l.way == lines[a].way) && l.side == lines[a].side && l.blend == lines[a].blend);
            }
            if (again) {
                continue;
            }
            Face f[2];
            f[0] = faceAt(gSecond, m + l.way);
            f[1] = faceAt(gSecond, m + l.way + past(l.side));
            const bool2 mine = bool2(sameSurface(own, f[0], !l.blend), sameSurface(own, f[1], !l.blend));
            // The blend's are this face's own; the bevel's may be across the corner, of the same thing.
            if (own.part != 0.0f && !any(mine) &&
                (l.blend || own.piece != f[0].piece || own.piece != f[1].piece || distance(worldAt(float2(m + l.way) + 0.5f, f[0].z), here) > widest * 1.5f)) {
                continue;
            }
            [unroll]
            for (int j = 0; j < 2; j++) {
                if (mine[j]) {
                    continue;
                }
                // Instead of the same face farther off, or of the farthest.
                int slot = 0;
                [unroll]
                for (int o = 1; o < 4; o++) {
                    slot = (far_off[o] > far_off[slot]) ? o : slot;
                }
                [unroll]
                for (int q = 0; q < 4; q++) {
                    slot = (kept[q] != 0.0f && lines[q].blend == l.blend && sameSurface(faces[q], f[j], !l.blend)) ? q : slot;
                }
                if (far < far_off[slot]) {
                    l.second = j == 1;
                    far_off[slot] = far;
                    kept[slot] = packLine(l);
                    lines[slot] = l;
                    faces[slot] = f[j];
                }
            }
        }
    }
    return kept;
}
