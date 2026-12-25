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

float4 PSMain(in float4 pos : SV_Position, in float4 now : TEXCOORD0, in float4 before : TEXCOORD1, in float far : TEXCOORD2, in float there : TEXCOORD3) : SV_TARGET {
    const float shine = gPass.size.x, bends = gPass.size.y;
    const float waves = gPass.more.x;
    if (pos.z > depthAt(int2(pos.xy)) + fwidth(pos.z) * 2.0f + 1e-6f) {
        discard;
    }
    // Where it is and which way it faces, by how far off it is (its depth is
    // too coarse for the way): the eye, and what one unit further is.
    const float3 eye = gEffect.worldFromTarget[2].xyz / gEffect.worldFromTarget[2].w;
    const float4 near = worldH(pos.xy, 0.0f);
    const float3 further = near.xyz - eye * near.w;
    const float3 p = eye + further * far;
    const float3 v = normalize(further);
    float3 n = cross((gEffect.worldFromTarget[0].xyz - eye * gEffect.worldFromTarget[0].w) * far + further * ddx(far),
                     (gEffect.worldFromTarget[1].xyz - eye * gEffect.worldFromTarget[1].w) * far + further * ddy(far));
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
    // Along the ray, a line in the picture too (and its depth with it), to where
    // it goes behind something: in steps of the same places for all the rays
    // that go one way, then closer in on it. What it only passes behind is none.
    const float tall = gEffect.rect.w - gEffect.rect.y;
    const float4 from = toClip(p + r * far * 0.002f), along = toClip(p + r * far) - toClip(p);
    float reach = 40.0f;
    if (along.w < 0.0f) {  // (toward the camera, and not past it)
        reach = min(reach, from.w * 0.95f / -along.w);
    }
    const float3 start = toTarget(from);
    const float3 all = toTarget(from + along * reach) - start;
    const float2 most = abs(all.xy) / tall;
    const float longest = max(max(most.x, most.y), 1e-6f);
    const float2 room = max(lerp(start.xy - gEffect.rect.xy, gEffect.rect.zw - 1.0f - start.xy, step(0.0f, all.xy)), 0.0f) / max(abs(all.xy), 1e-3f);
    const float end = saturate(min(room.x, room.y));
    const float part = 0.025f / longest;
    const float place = ((most.x > most.y) ? start.x * sign(all.x) : start.y * sign(all.y)) / tall / 0.025f;
    float last = 0.0f, t = min((1.0f - frac(place)) * part, end);
    bool behind = false;
    float hit = 0.0f;
    float2 at = 0.0f;
    [loop]
    for (int i = 0; i < 40; i++) {
        const float3 s = start + all * t;
        const float d = depthAt(int2(s.xy));
        const bool now_behind = (d < 1.0f) && (s.z > d);
        if (now_behind && !behind) {
            float low = last, high = t;
            [loop]
            for (int k = 0; k < 6; k++) {
                const float middle = (low + high) * 0.5f;
                const float3 m = start + all * middle;
                if (m.z > depthAt(int2(m.xy))) {
                    high = middle;
                }
                else {
                    low = middle;
                }
            }
            const float3 m = start + all * high, before_it = start + all * low;
            const float w = farOff(m.xy, m.z);
            const float gap = w - farOff(m.xy, depthAt(int2(m.xy))) - abs(w - farOff(before_it.xy, before_it.z)) * 2.0f;
            hit = 1.0f - smoothstep(0.02f, 0.04f, gap / w);
            if (hit > 0.0f) {
                at = m.xy;
                break;
            }
        }
        if (t >= end) {
            break;
        }
        behind = now_behind;
        last = t;
        t = min(t + part, end);
    }
    // Else the sky, where the ray goes, or what it is like on the whole.
    // (Without one, in a cave, what is where the ray leaves the picture.)
    float3 mirrored = lerp(pictureAt((start + all * end).xy), gEffect.sky.rgb, gEffect.sky.w);
    const float4 away = toClip(p + r * far * 40.0f);
    if (away.w > 1.0f) {
        const float2 s = toTarget(away).xy;
        const float2 side = min(s - gEffect.rect.xy, gEffect.rect.zw - s) / tall;
        const float in_it = saturate(min(side.x, side.y - 0.05f) * 5.0f);
        if ((in_it > 0.0f) && (depthAt(int2(s)) >= 1.0f)) {
            mirrored = lerp(mirrored, pictureAt(s), in_it);
        }
    }
    mirrored = lerp(gFirst.Load(int3(int2(pos.xy), 0)).rgb, mirrored, gPass.more.z);
    if (hit > 0.0f) {
        // (Less and less toward the picture's sides, past which nothing is known.)
        const float2 side = min(at - gEffect.rect.xy, gEffect.rect.zw - at) / tall;
        mirrored = lerp(mirrored, pictureAt(at), saturate(min(side.x, side.y) * 14.0f) * hit);
    }
    const float grazing = 1.0f - saturate(-dot(v, n));
    const float share = shine * saturate(there) * lerp((waves > 0.0f) ? 0.38f : 0.16f, 1.0f, grazing * grazing * grazing);
    if (waves < 0.0f) {
        // A crystal: each of its faces shows what is past it, from where the
        // light bent by that face comes, in the crystal's own colour.
        const float4 side = gEffect.clipFromWorld[0] * n.x + gEffect.clipFromWorld[1] * n.y + gEffect.clipFromWorld[2] * n.z;
        const float2 way = float2(side.x, -side.y) / max(length(side.xy), 1e-4f);
        const float3 self = gFirst.Load(int3(int2(pos.xy), 0)).rgb;
        // The crystal's edge on that side: in steps of the same places for the
        // whole face, then closer in on it.
        const float stride = 0.025f;
        const float2 out_way = -way * tall;
        const float beyond = far * 1.02f + 25.0f;
        float low = 0.0f, high = (1.0f - frac(dot(pos.xy, -way) / (tall * stride))) * stride;
        [loop]
        for (int j = 0; j < 12; j++) {
            const float2 q = pos.xy + out_way * high;
            if (farOff(q, depthAt(int2(q))) > beyond) {
                break;
            }
            low = high;
            high += stride;
        }
        [loop]
        for (int k = 0; k < 5; k++) {
            const float middle = (low + high) * 0.5f;
            const float2 q = pos.xy + out_way * middle;
            if (farOff(q, depthAt(int2(q))) > beyond) {
                high = middle;
            }
            else {
                low = middle;
            }
        }
        // From past it, the less far the deeper inside this is: the picture
        // goes on without a jump. (An edge too far off shows less and less.)
        const float3 past = pictureAt(pos.xy + out_way * (high + 0.01f + 0.12f * exp(-high / 0.12f)));
        const float3 through = lerp(past, self, smoothstep(0.2f, 0.3f, high));
        const float3 tint = self / max(max(self.r, max(self.g, self.b)), 0.05f);
        const float3 inside = lerp(self, through * tint * 0.8f + self * 0.2f, bends);
        return float4(max(lerp(inside, mirrored, share), self * 0.6f), 1.0f);  // (never much darker than it was: slivers at its edges)
    }
    if (bends > 0.0f) {
        // What is behind it: bent toward the way it faces.
        const float4 side = gEffect.clipFromWorld[0] * n.x + gEffect.clipFromWorld[1] * n.y + gEffect.clipFromWorld[2] * n.z;
        const float2 off = float2(side.x, -side.y) / max(length(side.xy), 1e-4f) * tall * 0.045f;
        const float3 through = pictureAt(pos.xy + off);
        const float all = share + bends * (1.0f - share);
        return float4((mirrored * share + through * (bends * (1.0f - share))) / max(all, 1e-3f), all);
    }
    return float4(mirrored, share);
}
