// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, lights the picture RT64 is drawing, once the
// solid scene is in it (src/picture_tap.cpp). RT64's own depth and camera
// say where in the world each pixel is and which way its surface faces;
// the light is that of the traced pixels on the same surface, moved to
// where it is in the picture. So it keeps the picture's edges, whatever the
// tracer's resolution and however long ago the light was traced. The light
// of two moments, one before the picture and one after it, is blended.
//
// More or less light is not only a brighter or darker colour, but as the title
// screen's characters are lit (toned()): a highlight goes pale, and what is in
// the shade gets deeper in its own colour, its strongest part staying strong.

struct LightCB {
    float4 worldFromTarget[4];  // columns: (pixel x, pixel y, depth, 1) -> the world
    float4 pixelFromWorld[2][3];  // rows: the world -> a traced pixel's x * w, y * w, w, for either moment
    float4 worldFromPixel[2][4];  // columns: and back
    uint4 sizes;                // the traced pictures: width, height, of either moment
    float4 times;               // how many of the game's frames the picture is after either moment; how much of the second one's light; how much light there is
    float4 widths;              // how wide a traced pixel is at w = 1, for either moment; x to be lit up to; 1: a debug view, as it is
    float4 target;              // width, height; 1: some of the level's far side is lit too (gFar)
    float4 look;                // how pale highlights go, how much colour the shade has (lighting.toml)
    float4 room;                // the colour of a dark place that is all of one, and how much it is one
};
ConstantBuffer<LightCB> gLight : register(b1);
StructuredBuffer<uint4> gFirst : register(t2);  // of either moment: 2 x pixels (packPlace, packLight in PathTraceCommon.hlsli)
StructuredBuffer<uint4> gSecond : register(t3);
#ifdef PT_SAMPLES
Texture2DMS<float> gDepth : register(t4);
Texture2DMS<float4> gPicture : register(t5);  // the picture before
#else
Texture2D<float> gDepth : register(t4);
Texture2D<float4> gPicture : register(t5);
#endif
Texture2D<float> gFar : register(t6);  // the depth of what the game draws without any

// (w: 1 where it glows itself; `colours`: the light of its strong colours.)
float4 unpackGlow(uint v, out float colours) {
    colours = 0.0f;
    if ((v >> 30) != 0u) {
        colours = float(v & 1023u) / 1023.0f * 20.0f;
        return float4(0.0f, 0.0f, 0.0f, (colours > 0.0f) ? 0.0f : 1.0f);
    }
    const float3 q = float3(v & 1023u, (v >> 10) & 1023u, (v >> 20) & 1023u) / 1023.0f;
    return float4(q * q * 4.0f, 0.0f);
}

float2 unpackHalves(uint v) {
    return float2(f16tof32(v & 0xFFFFu), f16tof32(v >> 16));
}

float3 unpackShared(uint v) {
    return float3(v & 511u, v >> 9 & 511u, v >> 18 & 511u) * exp2(float(v >> 27) - 24.0f);
}

float3 unpackNormal(uint v) {
    const float2 p = float2(v & 0xFFFF, v >> 16 & 0x7FFF) * float2(2.0f / 65535.0f, 2.0f / 32767.0f) - 1.0f;
    float3 n = float3(p, 1.0f - abs(p.x) - abs(p.y));
    if (n.z < 0.0f) {
        n.xy = (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    }
    return normalize(n);
}

float depthAt(int2 c, uint s) {
    c = clamp(c, int2(0, 0), int2(gLight.target.xy) - 1);
#ifdef PT_SAMPLES
    const float d = gDepth.Load(c, s);
#else
    const float d = gDepth.Load(int3(c, 0));
#endif
    return ((d >= 1.0f) && (gLight.target.z > 0.0f)) ? gFar.Load(int3(c, 0)) : d;
}

float3 worldAt(float2 at, float depth) {
    const float4 v = gLight.worldFromTarget[0] * at.x + gLight.worldFromTarget[1] * at.y + gLight.worldFromTarget[2] * depth + gLight.worldFromTarget[3];
    return v.xyz / v.w;
}

// How the depth goes on to one side of the pixel: along its own surface.
// Depth is linear across a flat one, so of the two sides the one that keeps
// to a line is it.
float slope(int2 c, int2 d, float centre, uint s) {
    const float a1 = depthAt(c - d, s), a2 = depthAt(c - d * 2, s);
    const float b1 = depthAt(c + d, s), b2 = depthAt(c + d * 2, s);
    const float a = abs(2.0f * a1 - a2 - centre), b = abs(2.0f * b1 - b2 - centre);
    return (a < b) ? centre - a1 : b1 - centre;
}

#ifdef PT_SAMPLES
// Whether an outline goes through the pixel: its samples lie further apart
// than one surface has them.
bool outline(int2 c) {
    uint w, h, samples;
    gDepth.GetDimensions(w, h, samples);
    const float first = depthAt(c, 0u);
    float low = first, high = first;
    for (uint i = 1u; i < samples; i++) {
        const float d = depthAt(c, i);
        low = min(low, d);
        high = max(high, d);
    }
    const float across = abs(slope(c, int2(1, 0), first, 0u)) + abs(slope(c, int2(0, 1), first, 0u));
    return high - low > across * 1.2f + 1e-7f;
}
#endif

uint4 traced(uint which, uint i) {
    return (which == 0u) ? gFirst[i] : gSecond[i];
}

// The traced pixels around `at` that lie on the surface through p facing n,
// added up. `way`: how the likeliest moving one goes, `near`: how near.
struct Found {
    float3 sum;
    float3 undo;
    float4 glow;
    float colours, fits, shares;
    float weight;
    float4 around;
    float3 way;
    float best;
    bool moving;
};

void look(inout Found r, uint which, int2 c, float share, float3 p, float3 n, float width) {
    const int2 size = int2((which == 0u) ? gLight.sizes.xy : gLight.sizes.zw);
    if (any(c < 0) || any(c >= size)) {
        return;
    }
    const uint i = uint(c.y * size.x + c.x) * 2u;
    const uint4 one = traced(which, i);
    const float far = asfloat(one.x);
    if (far < 0.0f) {
        return;
    }
    const uint4 two = traced(which, i + 1u);
    const float2 last = unpackHalves(two.y);
    const float3 goes = float3(unpackHalves(two.x), last.x), way = goes * gLight.times[which];
    const float4 back[4] = gLight.worldFromPixel[which];
    const float3 at = (back[0].xyz * (float(c.x) + 0.5f) + back[1].xyz * (float(c.y) + 0.5f) + back[2].xyz) * far + back[3].xyz + way;
    const float3 facing = unpackNormal(one.y);
    const float3 off = p - at;
    // Off the surface, in traced pixels, and turned away from it.
    const float out1 = max(abs(dot(off, facing)), abs(dot(off, n))) / width;
    const float same = abs(dot(facing, n));  // (two-sided things face either way)
    // (A round thing's flat pieces go over into each other: its light too.)
    const bool curved = (one.y >> 31) != 0u;
    const float even = same * same * same * same;
    const float fit = curved ? exp(-out1 * out1) * same * same : exp(-out1 * out1 * 4.0f) * (even * even * even);
    const float w = share * fit + share * 1e-7f / (1.0f + out1 * out1);
    r.sum += unpackShared(one.z) * w;
    r.undo += unpackShared(one.w) * w;
    float colours;
    r.glow += unpackGlow(two.z, colours) * w;
    // (What another surface has is no use here, not even for want of its own: at
    // a character's edge, the floor behind it glows, not the character. So it is
    // looked at more closely, too: feet are next to the floor.)
    const float exact = fit * exp(-out1 * out1 * 150.0f);
    r.colours += colours * share * exact;
    r.fits += share * exact;
    r.shares += share;
    r.weight += w;
    r.around += float4(unpackShared(two.w), last.y) * w;
    if (fit * share > r.best) {
        r.best = fit * share;
        r.way = way;
        r.moving = any(goes != 0.0f);
    }
}

// The light, what takes the game's own shading off the surface, and what of
// the light comes off the things around it (`w`: how much).
struct Light {
    float3 all;
    float3 undo;
    float4 glow;  // the light of the things that glow; w: how much it glows itself
    float colours;
    float4 around;
};

Light lightOf(uint which, float3 p, float3 n) {
    const float4 h = float4(p, 1.0f);
    const float w = dot(gLight.pixelFromWorld[which][2], h);
    float2 at = float2(dot(gLight.pixelFromWorld[which][0], h), dot(gLight.pixelFromWorld[which][1], h)) / w - 0.5f;
    const float width = max(w, 1e-3f) * gLight.widths[which];
    Found r;
    [loop]
    for (uint round = 0u; round < 2u; round++) {
        r.sum = 0.0f;
        r.undo = 0.0f;
        r.glow = 0.0f;
        r.colours = r.fits = r.shares = 0.0f;
        r.weight = 0.0f;
        r.around = 0.0f;
        r.way = 0.0f;
        r.best = 0.0f;
        r.moving = false;
        const int2 b = int2(floor(at));
        const float2 f = at - float2(b);
        [unroll]
        for (int k = 0; k < 4; k++) {
            const float share = ((k & 1) ? f.x : 1.0f - f.x) * ((k >> 1) ? f.y : 1.0f - f.y);
            look(r, which, b + int2(k & 1, k >> 1), max(share, 1e-3f), p, n, width);
        }
        if (r.best < 0.02f) {
            // None of them: a little further out.
            [loop]
            for (int j = 0; j < 12; j++) {
                const int2 ring[12] = { int2(-1, 0), int2(-1, 1), int2(2, 0), int2(2, 1), int2(0, -1), int2(1, -1), int2(0, 2), int2(1, 2),
                                        int2(-1, -1), int2(2, -1), int2(-1, 2), int2(2, 2) };
                look(r, which, b + ring[j], 0.05f, p, n, width);
            }
        }
        if (!r.moving || (dot(r.way, r.way) <= width * width * 0.04f)) {
            break;
        }
        // It moved since: again, where it was then.
        const float4 then = float4(p - r.way, 1.0f);
        at = float2(dot(gLight.pixelFromWorld[which][0], then), dot(gLight.pixelFromWorld[which][1], then)) / dot(gLight.pixelFromWorld[which][2], then) - 0.5f;
    }
    Light l;
    l.all = (r.weight > 0.0f) ? r.sum / r.weight : 1.0f;
    l.undo = (r.weight > 0.0f) ? r.undo / r.weight : 1.0f;
    l.glow = (r.weight > 0.0f) ? r.glow / r.weight : 0.0f;
    l.colours = r.colours / max(r.fits, 1e-6f) * smoothstep(0.05f, 0.3f, r.fits / max(r.shares, 1e-6f));
    l.around = (r.weight > 0.0f) ? r.around / r.weight : 0.0f;
    return l;
}

float3 toned(float3 colour, float3 factor, float4 around) {
    const float3 glow = around.rgb / max(max(around.r, max(around.g, around.b)), 1e-3f);
    // Among yellow walls and sand (2-1), pink and white are not lilac, though
    // the game has a bluish light for them there.
    const float warm = saturate((glow.g - glow.b) * 4.0f) * smoothstep(0.95f, 0.8f, glow.g) * smoothstep(0.08f, 0.2f, around.w) *
                       smoothstep(0.75f, 0.95f, colour.r / max(max(colour.r, max(colour.g, colour.b)), 1e-4f));
    colour.b = lerp(colour.b, min(colour.b, colour.g + 0.05f * colour.r), warm);
    float light = max(dot(factor, float3(0.299f, 0.587f, 0.114f)), 1e-3f);
    float3 tint = factor / light;
    light = (light > 1.0f) ? 1.0f + (light - 1.0f) * gLight.look.x : light;
    const float high = max(max(colour.r, max(colour.g, colour.b)), 1e-4f);
    const float over = saturate((light - 1.06f) * 4.0f), under = saturate(1.0f - light);
    // The weaker parts, next to the strongest: nearer to it in a highlight
    // (not a pure red's or green's: it would turn orange or yellow), further from it in the shade.
    float3 hue = pow(max(colour / high, 1e-4f), 1.25f + 1.25f * under * gLight.look.y);
    hue += (1.0f - hue) * hue * hue * over;
    hue.b *= 1.0f - 0.1f * warm;
    // Pink, skin and white have a rosy shade, not a grey one, nor much of the
    // yellow that comes off a path; where the light has a clear colour, that.
    const float3 own = colour / high;
    const float clear_colour = smoothstep(0.1f, 0.6f, max(glow.g, glow.b) - glow.r) * around.w;
    const float rosy = smoothstep(0.8f, 1.0f, own.r) * smoothstep(0.35f, 0.65f, own.b) * (1.0f - clear_colour);
    hue *= lerp(1.0f, float3(1.0f, 0.74f, 0.9f), rosy * saturate((1.15f - light) * 2.2f * gLight.look.y));
    tint.b = lerp(tint.b, max(tint.b, 1.0f), 0.7f * rosy * (1.0f - warm) * smoothstep(0.6f, 0.85f, tint.b));
    // The strongest: brighter up to where it is full, darker less than the light is.
    const float knee = 0.9f, rest = 1.0f - knee;
    // (A full green alone, as the cactus enemies', has no weaker parts to go
    // deeper and would seem to glow: there the strongest does, the more the
    // brighter it is, and it takes the light's whole colour.)
    const float alone = smoothstep(0.6f, 0.9f, colour.g - max(colour.r, colour.b));
    float bright = high * ((light > 1.0f) ? light : pow(light, 0.55f + 0.2f * alone));
    bright = (bright > max(knee, high)) ? max(high, 1.0f - rest * exp((knee - bright) / rest)) : bright;
    bright /= 1.0f + 0.7f * alone * bright;
    // The light's own colour: half of it on the surface's, and what comes off
    // the things around it laid over that, from whatever side it comes and as
    // much as there is of it (multiplied alone, it would only turn a pink thing
    // over water grey).
    const float colourful = 1.0f - min(glow.r, min(glow.g, glow.b));
    // (Not so much of a green on what is pink: they do not go together.)
    const float clash = rosy * saturate((glow.g - max(glow.r, glow.b)) * 3.0f);
    const float laid = (1.0f - 0.7f * clash) * colourful * around.w * around.w * 0.8f * gLight.look.y;
    // (A little brighter half way: pink and green mixed are dull.)
    return saturate(lerp(hue * bright * lerp(1.0f, tint, max(0.5f - 0.4f * clash, alone)), glow * bright, saturate(laid)) * (1.0f + 0.6f * laid * (1.0f - laid)));
}

// toned() lets a light's colour only half through: that is right for the sun,
// the sky and what comes off the ground, not for flames, sparks and lamps.
// What they give has all of its colour, by how much of the light is theirs.
float3 aglow(float3 lit, float3 colour, float3 factor, float3 glow) {
    const float3 grey = float3(0.299f, 0.587f, 0.114f);
    const float share = saturate(dot(glow, grey) / max(dot(factor, grey), 1e-3f));
    const float3 there = colour * glow / max(max(glow.r, max(glow.g, glow.b)), 1e-3f);
    const float3 as_bright = there * min(dot(lit, grey) / max(dot(there, grey), 1e-3f), 1.0f / max(max(there.r, max(there.g, there.b)), 1e-3f));
    return lerp(lit, as_bright, 0.75f * share);
}

// In a dark place all of one colour (Dark Star, Miracle Matter's), things are
// lit by that: what is white there is not, and what is turned away is dark.
// What glows in it lights them in its own colour, over that.
// `wall`: the room itself, drawn in its colour already, as whatever is as dark as it.
float3 roomed(float3 lit, float3 colour, float3 factor, float4 glow, bool wall) {
    const float3 as_wall = 1.0f - (1.0f - colour) * exp(-(colour + 0.13f) * glow.rgb);
    if (wall) {
        return lerp(lit, as_wall, gLight.room.w);
    }
    const float share = 1.0f - saturate(glow.w);
    const float3 grey = float3(0.299f, 0.587f, 0.114f);
    const float light = max(dot(factor, grey) - dot(glow.rgb, grey), 0.0f);
    // (A strong colour of its own does not go under in another.)
    const float high = max(colour.r, max(colour.g, colour.b));
    const float strong = saturate((high - min(colour.r, min(colour.g, colour.b))) / max(high, 1e-3f) * 1.6f - 0.6f);
    const float met = dot(colour, gLight.room.rgb) / max(dot(colour, float3(1.0f, 1.0f, 1.0f)), 1e-3f);
    const float3 tint = lerp(gLight.room.rgb, 0.95f, 0.85f * strong * saturate(1.6f - met * 1.6f));
    const float3 there = colour * tint * lerp(0.5f, 1.15f, smoothstep(0.1f, 1.0f, light));
    // (Its brightest side keeps a little of its own colour.)
    const float3 room = lerp(there, lit, 0.18f + 0.2f * smoothstep(0.95f, 1.5f, light)) * lerp(1.0f, 0.35f, saturate(dot(glow.rgb, grey)));
    const float3 over = colour * glow.rgb * 1.3f;
    const float3 all = lerp(as_wall, 1.0f - (1.0f - saturate(room)) * exp(-over), smoothstep(0.12f, 0.28f, high));
    return lerp(lit, all, gLight.room.w * share);
}

float4 PSMain(in float4 pos : SV_Position
#if defined(PT_SAMPLES) && !defined(PT_WHOLE)
    , in uint s : SV_SampleIndex
#endif
    ) : SV_TARGET {
#if !defined(PT_SAMPLES) || defined(PT_WHOLE)
    const uint s = 0u;
#endif
    if (pos.x >= gLight.widths.z) {
        discard;
    }
    const int2 c = int2(pos.xy);
#ifdef PT_SAMPLES
#ifdef PT_WHOLE
    if (outline(c)) {
        discard;
        return 0.0f;
    }
#else
    if (!outline(c)) {
        discard;
        return 0.0f;
    }
#endif
#endif
    const float depth = depthAt(c, s);
    if (depth >= 1.0f) {  // (the sky)
        discard;
        return 0.0f;
    }
#ifdef PT_SAMPLES
    const bool wall = gDepth.Load(c, s) >= 1.0f;
#else
    const bool wall = gDepth.Load(int3(c, 0)) >= 1.0f;
#endif
    const float2 middle = float2(c) + 0.5f;
    const float3 p = worldAt(middle, depth);
    const float3 across = worldAt(middle + float2(1.0f, 0.0f), depth + slope(c, int2(1, 0), depth, s)) - p;
    const float3 down = worldAt(middle + float2(0.0f, 1.0f), depth + slope(c, int2(0, 1), depth, s)) - p;
    const float3 n = normalize(cross(across, down));
    Light found = lightOf((gLight.times.z < 1.0f) ? 0u : 1u, p, n);
    if ((gLight.times.z > 0.0f) && (gLight.times.z < 1.0f)) {
        const Light other = lightOf(1u, p, n);
        found.all = lerp(found.all, other.all, gLight.times.z);
        found.undo = lerp(found.undo, other.undo, gLight.times.z);
        found.glow = lerp(found.glow, other.glow, gLight.times.z);
        found.colours = lerp(found.colours, other.colours, gLight.times.z);
        found.around = lerp(found.around, other.around, gLight.times.z);
    }
    const float3 factor = found.all;
    if (gLight.widths.w != 0.0f) {
        return float4(factor, 1.0f);
    }
#ifdef PT_SAMPLES
    const float3 colour = gPicture.Load(c, s).rgb;
#else
    const float3 colour = gPicture.Load(int3(c, 0)).rgb;
#endif
    const float3 plain = min(colour * lerp(1.0f, found.undo, gLight.times.w), 1.0f), lit = lerp(1.0f, max(factor, 0.0f), gLight.times.w);
    // What has a strong colour gives off light, where that is in this material (kGlowColors): it is never dark.
    const float high = max(plain.r, max(plain.g, plain.b));
    const float strong = (found.colours > 0.0f) ? smoothstep(0.4f, 0.7f, (high - min(plain.r, min(plain.g, plain.b))) / max(high, 1e-3f)) : 0.0f;
    const float3 by = lerp(lit, 1.0f + found.colours, strong * gLight.times.w);
    found.around.w *= 1.0f - strong;
    return float4(roomed(aglow(toned(plain, by, found.around), plain, by, found.glow.rgb), plain, by, found.glow * float4(gLight.times.www, 1.0f), wall), 1.0f);
}
