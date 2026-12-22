// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: reflections on water and ice (EffectMotionVS.hlsl
// draws their triangles over again): the picture itself, where the ray that
// comes off the surface meets it, or the sky; and through ice what is behind
// it, a little out of place. Steeper views see more of what is under it.

#include "EffectCommon.hlsli"

float3 toTarget(float4 clip) {
    const float3 v = clip.xyz / clip.w;
    return float3(gEffect.fromClip[0].x + gEffect.fromClip[0].y * v.x, gEffect.fromClip[0].z + gEffect.fromClip[0].w * v.y,
                  gEffect.fromClip[1].x + gEffect.fromClip[1].y * v.z);
}

float4 toClip(float3 p) {
    return gEffect.clipFromWorld[0] * p.x + gEffect.clipFromWorld[1] * p.y + gEffect.clipFromWorld[2] * p.z + gEffect.clipFromWorld[3];
}

float3 pictureAt(float2 at) {
    const float edge = (gEffect.rect.w - gEffect.rect.y) * 0.05f;  // (the game's black border)
    return gFirst.SampleLevel(gLinear, clamp(at, gEffect.rect.xy + edge, gEffect.rect.zw - edge) / gPass.size.zw, 0.0f).rgb;
}

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1) : SV_TARGET {
    const float shine = gPass.size.x, bends = gPass.size.y;
    const float waves = gPass.more.x;
    if (pos.z > depthAt(int2(pos.xy)) + fwidth(pos.z) * 2.0f + 1e-6f) {
        discard;
    }
    const float4 h = worldH(pos.xy, pos.z);
    const float3 p = h.xyz / h.w;
    const float4 eyeH = worldH(pos.xy, 0.0f);
    const float3 v = normalize(p - eyeH.xyz / eyeH.w);
    float3 n = cross(ddx(p), ddy(p));
    const float turned = dot(n, n);
    if (!((turned > 1e-9f) && (turned < 1e12f))) {  // (a sliver)
        discard;
    }
    n = normalize(n);
    n = (dot(n, v) > 0.0f) ? -n : n;
    const float time = gEffect.screen.z;
    if (waves > 0.0f) {
        const float2 q = p.xz * 0.045f;
        const float2 slope = float2(cos(q.x * 1.3f + q.y * 0.6f + time * 1.7f) + 0.6f * cos(q.x * 2.9f - q.y * 1.7f - time * 2.3f),
                                    cos(q.y * 1.1f - q.x * 0.5f + time * 1.3f) + 0.6f * cos(q.y * 3.1f + q.x * 2.1f + time * 2.9f));
        n = normalize(n + float3(slope.x, 0.0f, slope.y) * (0.028f * waves));
    }
    const float3 r = reflect(v, n);
    // Along the ray, in longer and longer steps, to the first thing it goes behind.
    const float far = 1.0f / max(h.w, 1e-9f);
    float t = far * 0.004f, step = far * 0.012f, last = 0.0f;
    bool hit = false;
    float2 at = 0.0f;
    [loop]
    for (int i = 0; i < 40; i++) {
        const float4 c = toClip(p + r * t);
        if (c.w <= 1.0f) {
            break;
        }
        const float3 s = toTarget(c);
        if ((s.x < gEffect.rect.x) || (s.x >= gEffect.rect.z) || (s.y < gEffect.rect.y) || (s.y >= gEffect.rect.w)) {
            break;
        }
        const float d = depthAt(int2(s.xy));
        if ((d < 1.0f) && (s.z > d)) {
            if (c.w - farOff(s.xy, d) < step * 2.5f) {
                // Closer in on it.
                float low = last, high = t;
                [loop]
                for (int k = 0; k < 5; k++) {
                    const float middle = (low + high) * 0.5f;
                    const float3 m = toTarget(toClip(p + r * middle));
                    if (m.z > depthAt(int2(m.xy))) {
                        high = middle;
                    }
                    else {
                        low = middle;
                    }
                }
                at = toTarget(toClip(p + r * high)).xy;
                hit = true;
                break;
            }
        }
        last = t;
        t += step;
        step *= 1.13f;
    }
    // Else the sky, where the ray goes (or at the top of the picture).
    const float4 away = toClip(p + r * far * 40.0f);
    float2 sky = float2(pos.x, gEffect.rect.y + (gEffect.rect.w - gEffect.rect.y) * 0.08f);
    if (away.w > 1.0f) {
        const float2 s = toTarget(away).xy;
        if ((s.y > gEffect.rect.y) && (s.y < gEffect.rect.w) && (depthAt(int2(s)) >= 1.0f)) {
            sky.y = max(s.y, sky.y);
        }
    }
    float3 mirrored = pictureAt(sky);
    if (hit) {
        // (Less and less toward the picture's sides, past which nothing is known.)
        const float2 side = min(at - gEffect.rect.xy, gEffect.rect.zw - at) / (gEffect.rect.w - gEffect.rect.y);
        mirrored = lerp(mirrored, pictureAt(at), saturate(min(side.x, side.y) * 14.0f));
    }
    const float grazing = 1.0f - saturate(-dot(v, n));
    const float share = shine * lerp((waves > 0.0f) ? 0.3f : 0.16f, 1.0f, grazing * grazing * grazing);
    if (waves < 0.0f) {
        // A crystal: each of its faces shows what is past it, from where the
        // light bent by that face comes, in the crystal's own colour.
        const float4 side = gEffect.clipFromWorld[0] * n.x + gEffect.clipFromWorld[1] * n.y + gEffect.clipFromWorld[2] * n.z;
        const float2 way = float2(side.x, -side.y) / max(length(side.xy), 1e-4f);
        const float tall = gEffect.rect.w - gEffect.rect.y;
        const float own = farOff(pos.xy, pos.z);
        const float3 self = gFirst.Load(int3(int2(pos.xy), 0)).rgb;
        float2 from = pos.xy - way * tall * 0.03f;
        [loop]
        for (int j = 0; j < 14; j++) {
            if (farOff(from, depthAt(int2(from))) > own * 1.02f + 25.0f) {
                break;
            }
            from -= way * tall * 0.02f;
        }
        const float3 through = pictureAt(from - way * tall * 0.02f);
        const float3 tint = self / max(max(self.r, max(self.g, self.b)), 0.05f);
        const float3 inside = lerp(self, through * tint * 0.8f + self * 0.2f, bends);
        return float4(max(lerp(inside, mirrored, share), self * 0.6f), 1.0f);  // (never much darker than it was: slivers at its edges)
    }
    if (bends > 0.0f) {
        // What is behind it: bent toward the way it faces.
        const float4 side = gEffect.clipFromWorld[0] * n.x + gEffect.clipFromWorld[1] * n.y + gEffect.clipFromWorld[2] * n.z;
        const float2 off = float2(side.x, -side.y) / max(length(side.xy), 1e-4f) * (gEffect.rect.w - gEffect.rect.y) * 0.045f;
        const float3 through = pictureAt(pos.xy + off);
        const float all = share + bends * (1.0f - share);
        return float4((mirrored * share + through * (bends * (1.0f - share))) / max(all, 1e-3f), all);
    }
    return float4(mirrored, share);
}
