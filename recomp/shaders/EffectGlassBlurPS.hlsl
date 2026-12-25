// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: depth of field of see-through things: the blur of what they
// changed (EffectGlassPS), over their outline too.

#include "EffectCommon.hlsli"

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 texel = 1.0f / gPass.size.xy;
    const float4 centre = gFirst.Load(int3(int2(pos.xy), 0));
    const float most = gEffect.focus.y * 0.5f;  // (of these, half as large, pixels)
    const float turn = grain(pos.xy) * 6.2831853f;
    // How far what reaches here is out of focus.
    float own = centre.a * most;
    [loop]
    for (int k = 0; k < 12; k++) {
        const float r = sqrt((float(k) + 0.5f) / 12.0f) * most, a = turn + float(k) * 2.3999632f;
        const float reach = gFirst.SampleLevel(gLinear, (pos.xy + float2(cos(a), sin(a)) * r) * texel, 0.0f).a * most;
        own = (reach >= r) ? max(own, reach) : own;
    }
    if (own < 0.25f) {
        return centre;
    }
    float3 sum = centre.rgb;
    const int count = int(clamp(own * own * 3.0f, 12.0f, 40.0f));
    [loop]
    for (int i = 0; i < count; i++) {
        const float r = sqrt((float(i) + 0.5f) / float(count)) * own, a = turn + float(i) * 2.3999632f;
        sum += gFirst.SampleLevel(gLinear, (pos.xy + float2(cos(a), sin(a)) * r) * texel, 0.0f).rgb;
    }
    return float4(sum / float(count + 1), own / most);
}
