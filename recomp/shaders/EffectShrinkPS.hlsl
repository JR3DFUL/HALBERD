// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: a supersampled picture at the size it is shown at, for the
// effects (Shown, picture_effects.cpp): the mean of its pixels, and the depth
// of the one in the middle. more.x: how many times larger it is.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position, out float depth : SV_Depth) : SV_TARGET {
    const int k = int(gPass.more.x);
    const int2 c = int2(pos.xy) * k;
    float3 sum = 0.0f;
#ifdef PT_SAMPLES
    uint w, h, n;
    gColor.GetDimensions(w, h, n);
    [loop]
    for (int i = 0; i < k * k * int(n); i++) {
        sum += gColor.Load(c + int2(i / int(n) % k, i / int(n) / k), uint(i) % n).rgb;
    }
    sum /= float(k * k * int(n));
    depth = gDepth.Load(c + k / 2, 0);
#else
    if ((k & 1) == 0) {
        // (Four at once, in between them.)
        uint w, h;
        gColor.GetDimensions(w, h);
        const int half_k = k / 2;
        [loop]
        for (int i = 0; i < half_k * half_k; i++) {
            sum += gColor.SampleLevel(gLinear, float2(c + int2(i % half_k, i / half_k) * 2 + 1) / float2(w, h), 0.0f).rgb;
        }
        sum /= float(half_k * half_k);
    }
    else {
        [loop]
        for (int i = 0; i < k * k; i++) {
            sum += gColor.Load(int3(c + int2(i % k, i / k), 0)).rgb;
        }
        sum /= float(k * k);
    }
    depth = gDepth.Load(int3(c + k / 2, 0));
#endif
    return float4(sum, 1.0f);
}
