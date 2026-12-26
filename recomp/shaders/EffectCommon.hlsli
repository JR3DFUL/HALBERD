// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the picture's effects (src/picture_effects.cpp), what
// their passes share. Each is a triangle over its target.

struct EffectCB {
    float4 worldFromTarget[4];  // columns: (pixel x, pixel y, depth, 1) -> the world, in the picture's pixels
    float4 clipFromWorld[4];    // columns
    float4 prevClipFromWorld[4];
    float4 rect;                // the 3D area: left, top, right, bottom
    float4 target;              // the picture's width, height; how much of the game's frame one picture's motion is made up to; how bright what blooms is
    float4 screen;              // the game's screen: width, height; seconds; -
    float4 fromClip[2];         // clip / w to the picture: x = [0].x + [0].y x, y = [0].z + [0].w y, depth = [1].x + [1].y z
    float4 occlusion;           // reach in the world, strength; -, -
    float4 focus;               // depth of field: how far off is sharp, blur in pixels, how far before and behind it is sharp too (part of the way), as far as here it is sharp
    float4 bloom;               // how much light a flame has to add, strength; motion blur: strength, most pixels
    float4 sky;                 // past the picture, for reflections; how much of a sky there is
};
struct PassCB {
    float4 size;    // of what is read: width, height; of what is drawn: width, height
    float4 screen;  // the scene's triangles: scale x, y, offset x, y
    float4 more;    // water: how much it moves, what its corners' alpha is (Mirror::fades), how much of the sky it mirrors
};
[[vk::push_constant]] ConstantBuffer<PassCB> gPass : register(b0);
ConstantBuffer<EffectCB> gEffect : register(b1);
#ifdef PT_SAMPLES
Texture2DMS<float4> gColor : register(t2);
Texture2DMS<float> gDepth : register(t3);
#else
Texture2D<float4> gColor : register(t2);
Texture2D<float> gDepth : register(t3);
#endif
Texture2D<float4> gFirst : register(t4);
Texture2D<float4> gSecond : register(t5);
Texture2D<float4> gThird : register(t11);
SamplerState gLinear : register(s6);

static const int kGlassCell = 8;    // EffectGlassNearPS: a cell is so many (halved) pixels
static const int kMotionCell = 16;  // EffectMotionNearPS

float depthAt(int2 c, uint s = 0) {
    c = clamp(c, int2(gEffect.rect.xy), int2(gEffect.rect.zw) - 1);
#ifdef PT_SAMPLES
    return gDepth.Load(c, s);
#else
    return gDepth.Load(int3(c, 0));
#endif
}

float3 colorAt(int2 c) {
    c = clamp(c, int2(gEffect.rect.xy), int2(gEffect.rect.zw) - 1);
#ifdef PT_SAMPLES
    uint w, h, n;
    gColor.GetDimensions(w, h, n);
    float3 sum = 0.0f;
    for (uint i = 0; i < n; i++) {
        sum += gColor.Load(c, i).rgb;
    }
    return sum / float(n);
#else
    return gColor.Load(int3(c, 0)).rgb;
#endif
}

// The mean of a pixel and those to its right, below it and both.
float3 fourAt(int2 c) {
#ifdef PT_SAMPLES
    return (colorAt(c) + colorAt(c + int2(1, 0)) + colorAt(c + int2(0, 1)) + colorAt(c + int2(1, 1))) * 0.25f;
#else
    uint w, h;
    gColor.GetDimensions(w, h);
    return gColor.SampleLevel(gLinear, float2(c + 1) / float2(w, h), 0.0f).rgb;  // (where they meet)
#endif
}

float4 worldH(float2 at, float depth) {
    return gEffect.worldFromTarget[0] * at.x + gEffect.worldFromTarget[1] * at.y + gEffect.worldFromTarget[2] * depth + gEffect.worldFromTarget[3];
}

// How far from the camera (clip w).
float farOff(float2 at, float depth) {
    return 1.0f / max(worldH(at, depth).w, 1e-9f);
}

// Depth of field, part of the most blur: none a little before and behind what is looked at.
float outOfFocus(float w) {
    return smoothstep(0.0f, 0.32f, max(max(gEffect.focus.x - w, w - gEffect.focus.w), 0.0f) / w - gEffect.focus.z);
}

float luminance(float3 c) {
    return dot(c, float3(0.299f, 0.587f, 0.114f));
}

// A grain that differs from pixel to pixel, spread evenly over a few.
float grain(float2 p) {
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

// From one place of a spiral to the next: turned by the golden angle.
float2 turned(float2 way) {
    return float2(way.x * -0.73736888f - way.y * 0.67549029f, way.x * 0.67549029f + way.y * -0.73736888f);
}
