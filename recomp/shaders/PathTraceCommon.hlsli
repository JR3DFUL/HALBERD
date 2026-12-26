// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, what the compute passes share
// (src/path_trace_render.cpp has the matching C++ side). The scene is a
// two-wide BVH in storage buffers, traversed in software (no ray tracing
// hardware needed). Each pixel gets the light the path tracer finds there
// (sun, an eye light, unshadowed ambient, sky and one bounce of sun and
// ambient light, as the path-traced N64 renders of the legacy RT64 light a
// scene) times how much brighter the surface's own colour is than the shade
// the game put on it (the game's lights on lit surfaces; a vertex colour is
// kept as the surface's colour). RT64's picture is multiplied by that factor.

#define PT_GROUP 8

#define PT_TRI_CUTOUT    0x80000000u  // in a triangle's material word
#define PT_TRI_NOSHADOW  0x40000000u
#define PT_TRI_TWOSIDED  0x20000000u
#define PT_TRI_MOVING    0x10000000u  // a vertex moved since the frame before (characters)
#define PT_TRI_SHADOWONLY 0x04000000u // a sprite turned to the sun: only shadow rays meet it
#define PT_TRI_BEHIND    0x08000000u  // drawn without depth: behind all that has some, the last one drawn before the others
#define PT_TRI_FAR       0x02000000u  // only the picture shows it: other rays do not meet it
#define PT_TRI_WATER     0x01000000u  // only light that comes down on it meets it
#define PT_TRI_MATERIAL  0x00FFFFFFu

#define PT_MAT_LIT 4u                 // Material::flags kLit
#define PT_MAT_GLOW_COLORS 16u        // kGlowColors
#define PT_MAT_GLOW 32u               // kGlow
#define PT_MAT_CLOUD 256u             // kCloud
#define PT_MAT_FOG 128u               // kFog

#define PT_INF 1e30f

// Light is in the picture's own (gamma) units, as the legacy RT64 lit its
// picture: a surface's colour times the light it gets.
struct Params {
    float4 worldFromClip[4];      // columns
    float4 clipFromWorld[4];
    float4 prevClipFromWorld[4];
    float4 sunDir;                // toward the sun, unit; w: tan of the sun disc's radius
    float4 sunColor;              // sunlight; w: sky ray length
    float4 skyColor;              // light from the sky (a ray that leaves the scene); w: ray offset (world units)
    float4 ambient;               // light every surface gets, unshadowed; w: eye light (n.v)
    float4 bounceLight;           // what lights a bounce surface besides the sun; w: bounce strength
    float4 picture;               // x: how many of the game's frames after the last trace this one is; z: how much of a factor above 1 is kept; w: how far off something still shades
    float4 viewport;              // N64 viewport: scale x, y, translate x, y (framebuffer pixels)
    float4 gameFromPixel;         // internal pixel centre -> framebuffer: x = .x + .z * px, y = .y + .w * py
    float4 tuning;                // darkest factor, exposure, sun history alpha, sky history alpha
    float4 tuning2;               // front-face sign, depth tolerance, normal power, sky history alpha of moving surfaces
    uint4 size;                   // internal width, height, frame index, history valid
    uint4 counts;                 // nodes, triangles, 1 bounce shadow rays + how the picture's textures are filtered (2 nearest, 4 as the N64), parity (current half of the ping-pong buffers)
    uint4 debug;                  // x: debug view; y: how much a new sample counts among the latest ones (of 65536)
    float4 compose;               // light curve (exponent), how much less light comes from all around where the sun shines, how much of the light is its surroundings' alone, largest factor
    float4 colour;                // how much of its hue bounced light keeps (1: all, more: deeper), how many glows, how strong they are, light a glowing surface has of its own
};

float4 mulCols(float4 m[4], float4 v) {
    return m[0] * v.x + m[1] * v.y + m[2] * v.z + m[3] * v.w;
}

// Where a pixel is along a curve that fills a 64 x 64 tile (Hilbert's): close
// on the curve is close in the picture.
uint alongCurve(uint2 p) {
    uint d = 0u;
    p &= 63u;
    [unroll]
    for (uint s = 32u; s > 0u; s >>= 1u) {
        const uint2 q = uint2((p.x & s) != 0u ? 1u : 0u, (p.y & s) != 0u ? 1u : 0u);
        d += s * s * ((3u * q.x) ^ q.y);
        if (q.y == 0u) {
            p = (q.x == 1u) ? uint2(63u, 63u) - p.yx : p.yx;
        }
    }
    return d;
}

// Numbers for a pixel's nth sample that are spread out evenly, over the pixels
// around it and over its own samples (Roberts' R2 sequence along that curve):
// what they leave to smooth out is fine grain, where chance alone leaves
// patches.
struct Spread {
    uint index;
    float2 pair(uint2 start) {
        return float2((uint2(3242174889u, 2447445414u) * index + start) >> 8u) * (1.0f / 16777216.0f);
    }
    float one(uint start) {
        return float((2654435769u * index + start) >> 8u) * (1.0f / 16777216.0f);
    }
};

Spread makeSpread(uint2 pixel, uint n) {
    Spread s;
    s.index = alongCurve(pixel) + 288u * n;
    return s;
}

float4 unpackColor(uint c) {  // 0xAABBGGRR
    return float4(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, c >> 24) * (1.0f / 255.0f);
}

uint packColor(float4 c) {
    uint4 u = uint4(saturate(c) * 255.0f + 0.5f);
    return u.x | (u.y << 8) | (u.z << 16) | (u.w << 24);
}

float2 octEncode(float3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 p = n.xy;
    if (n.z < 0.0f) {
        p = (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    }
    return p;
}

float3 octDecode(float2 p) {
    float3 n = float3(p, 1.0f - abs(p.x) - abs(p.y));
    if (n.z < 0.0f) {
        n.xy = (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    }
    return normalize(n);
}

uint packNormal(float3 n) {
    float2 p = octEncode(n) * 0.5f + 0.5f;
    uint2 u = uint2(saturate(p) * 65535.0f + 0.5f);
    return u.x | (u.y << 16);
}

float3 unpackNormal(uint v) {
    float2 p = float2(v & 0xFFFF, v >> 16) * (1.0f / 65535.0f);
    return octDecode(p * 2.0f - 1.0f);
}

// Two numbers in one, the first above -1 (one that is never tiny, as a tiny
// float may be taken for zero).
float packTwo(float a, float b) {
    return asfloat((f32tof16(a + 2.0f) << 16) | f32tof16(b));
}

float2 unpackTwo(float v) {
    const uint u = asuint(v);
    return float2(f16tof32(u >> 16) - 2.0f, f16tof32(u & 0xFFFFu));
}

uint packHalves(float a, float b) {
    return f32tof16(a) | f32tof16(b) << 16;
}

// Three that share how large they are: 9 bits each.
uint packShared(float3 c) {
    c = clamp(c, 0.0f, 65408.0f);
    const int e = clamp(int(floor(log2(max(max(c.r, max(c.g, c.b)), 1e-5f)))) + 1, -14, 16);
    const uint3 q = min(uint3(c * exp2(float(9 - e)) + 0.5f), 511u);
    return q.r | q.g << 9 | q.b << 18 | uint(e + 15) << 27;
}

float3 unpackShared(uint v) {
    return float3(v & 511u, v >> 9 & 511u, v >> 18 & 511u) * exp2(float(v >> 27) - 24.0f);
}

// How far off a pixel is (less than 0: nothing is there), which way it faces, its light
// (visibility of the sun and the glows; sky + bounce).
uint4 packFiltered(bool hit, float depth, uint normal, float4 light) {
    return uint4(asuint(hit ? depth : -1.0f), normal, asuint(light.x), packShared(light.yzw));
}

// What the picture is lit with, of one traced pixel (gOutput). First its place
// and which way it faces (its last bit: it is a round thing's), and how far it
// goes in one of the game's frames (0: it stays).
void packPlace(float3 place, float3 n, bool curved, float3 way, out uint4 one, out uint4 two) {
    const uint2 q = uint2(saturate(octEncode(n) * 0.5f + 0.5f) * float2(65535.0f, 32767.0f) + 0.5f);
    one = uint4(asuint(place), q.x | q.y << 16 | (curved ? 1u << 31 : 0u));
    two = uint4(0u, packHalves(0.0f, way.x), packHalves(way.y, way.z), 0u);
}
// Then its light (or the debug view; less than 0: nothing is there), its colour over the
// game's shading of it, the light of what glows (packGlow), and the light that comes off
// what is around it (and the sky) + how much of all its light that is.
void packLight(float3 light, float3 undo, uint glow, float4 around, inout uint4 two, out uint4 three) {
    two = uint4(packHalves(light.r, light.g), (two.y & 0xFFFF0000u) | f32tof16(light.b), two.z, packShared(undo));
    three = uint4(glow, packHalves(around.r, around.g), packHalves(around.b, around.w), 0u);
}

float luminance(float3 c) {
    return dot(c, float3(0.299f, 0.587f, 0.114f));
}

// A pixel's G-buffer entry (gGBuffer, per half of the ping-pong).
struct Surface {
    bool hit;
    bool twoSided;    // lit from either side (leaves, flat props)
    bool moving;      // moved since the frame before (characters)
    uint material;
    float depth;      // clip w of the primary hit (linear depth)
    float3 normal;    // shading normal, toward the camera
    float4 albedo;    // and how much of the game's fog is over it
};

uint4 packSurface(Surface s) {
    const uint flags = (s.hit ? 1u : 0u) | (s.twoSided ? 2u : 0u) | (s.moving ? 4u : 0u) | ((s.material & 0xFFFFFFu) << 8);
    return uint4(asuint(s.hit ? s.depth : 0.0f), packNormal(s.normal), packColor(s.albedo), flags);
}

Surface unpackSurface(uint4 v) {
    Surface s;
    s.hit = (v.w & 1u) != 0;
    s.twoSided = (v.w & 2u) != 0;
    s.moving = (v.w & 4u) != 0;
    s.material = v.w >> 8;
    s.depth = asfloat(v.x);
    s.normal = unpackNormal(v.y);
    s.albedo = unpackColor(v.z);
    return s;
}

// How much the sun lights a surface (both faces of a two-sided one).
float sunCosine(Surface s, float3 sunDir) {
    const float c = dot(s.normal, sunDir);
    return s.twoSided ? abs(c) : max(c, 0.0f);
}

// Internal pixel (centre at +0.5) -> framebuffer coordinates -> a ray
// through the camera worldFromClip (a column array) inverts.
void cameraRay(Params p, float4 worldFromClip[4], float2 pixel, out float3 origin, out float3 dir) {
    const float2 game = p.gameFromPixel.xy + p.gameFromPixel.zw * pixel;
    const float2 ndc = float2((game.x - p.viewport.z) / p.viewport.x, (p.viewport.w - game.y) / p.viewport.y);
    float4 nearPoint = mulCols(worldFromClip, float4(ndc, -1.0f, 1.0f));
    float4 farPoint = mulCols(worldFromClip, float4(ndc, 1.0f, 1.0f));
    nearPoint.xyz /= nearPoint.w;
    farPoint.xyz /= farPoint.w;
    origin = nearPoint.xyz;
    dir = normalize(farPoint.xyz - nearPoint.xyz);
}

// The traced frame's primary ray.
void primaryRay(Params p, float2 pixel, out float3 origin, out float3 dir) {
    cameraRay(p, p.worldFromClip, pixel, origin, dir);
}

// World position -> internal pixel coordinates (centre at +0.5) in the frame
// that clipFromWorld (a column array) projects, and its clip w.
float3 pixelFromWorld(Params p, float4 m[4], float3 world) {
    const float4 clip = mulCols(m, float4(world, 1.0f));
    const float3 ndc = clip.xyz / clip.w;
    const float2 game = float2(p.viewport.z + p.viewport.x * ndc.x, p.viewport.w - p.viewport.y * ndc.y);
    return float3((game - p.gameFromPixel.xy) / p.gameFromPixel.zw, clip.w);
}

// The compute passes' bindings (one descriptor set for all of them).
struct PassCB {
    uint4 pass;  // filter: step, source half, destination half, last pass
};
[[vk::push_constant]] ConstantBuffer<PassCB> gPass : register(b0);
ConstantBuffer<Params> gParams : register(b1);
StructuredBuffer<float4> gNodes : register(t2);     // 4 per node: left min + ref, left max + count, right min + ref, right max + count
StructuredBuffer<float4> gTris : register(t3);      // 3 per triangle: v0 + material word, edge 1 + capture order, edge 2 + a sprite's size
StructuredBuffer<uint4> gTriInfo : register(t4);    // vertex indices, material word
StructuredBuffer<float4> gVerts : register(t5);     // 3 per vertex: normal + colour, uv, how far it goes in one of the game's frames
StructuredBuffer<uint4> gMaterials : register(t6);  // 2 per material: texture, flags, alpha_ref, colour; shade, fog colour, the light it gives off (a float, times its colour)
StructuredBuffer<uint4> gTexInfo : register(t7);    // texel offset, width | height << 16, wrap s | wrap t << 8
StructuredBuffer<uint> gTexels : register(t8);
StructuredBuffer<float4> gGlows : register(t15);     // 2 per glow: place + the size of the thing itself, colour + reach
RWStructuredBuffer<uint4> gGBuffer : register(u9);   // 2 halves x pixels
RWStructuredBuffer<float4> gNoisy : register(u10);   // pixels: visibility of the sun and of the glows (-1: not this time) in one, sky + bounce (-1: not this time)
RWStructuredBuffer<float4> gHistory : register(u11); // 2 halves x pixels x (visibility of the sun and the glows + sky, history lengths + the latest brightness)
RWStructuredBuffer<uint4> gFilter : register(u12);   // 2 halves x pixels: all that the filter needs of one (packFiltered)
RWStructuredBuffer<uint4> gOutput : register(u13);   // 3 x pixels, a pixel's one after the other (packPlace and packLight; PathTraceLightPS.hlsl reads them)
RWStructuredBuffer<float4> gAux : register(u14);     // 2 x pixels: the primary hit's place the frame before, the glows' light's red; its green and blue, colour factor


int wrapCoord(int x, int n, uint mode) {
    if (mode == 2u) {
        return clamp(x, 0, n - 1);
    }
    if (mode == 1u) {
        int m = x % (2 * n);
        m = (m < 0) ? m + 2 * n : m;
        return (m < n) ? m : 2 * n - 1 - m;
    }
    int m = x % n;
    return (m < 0) ? m + n : m;
}

float4 fetchTexel(uint4 info, int2 c) {
    const int w = int(info.y & 0xFFFFu);
    const int h = int(info.y >> 16);
    const int x = wrapCoord(c.x, w, info.z & 0xFFu);
    const int y = wrapCoord(c.y, h, (info.z >> 8) & 0xFFu);
    return unpackColor(gTexels[info.x + uint(y * w + x)]);
}

float4 sampleTexture(uint tex, float2 uv) {
    const uint4 info = gTexInfo[tex];
    const float2 size = float2(info.y & 0xFFFFu, info.y >> 16);
    const float2 pos = uv * size - 0.5f;
    const float2 base = floor(pos);
    const float2 f = pos - base;
    const int2 i = int2(base);
    const float4 a = fetchTexel(info, i);
    const float4 b = fetchTexel(info, i + int2(1, 0));
    const float4 c = fetchTexel(info, i + int2(0, 1));
    const float4 d = fetchTexel(info, i + int2(1, 1));
    if ((gParams.counts.z & 4u) != 0u) {  // the N64's: three of them
        return (f.x + f.y < 1.0f) ? a + (b - a) * f.x + (c - a) * f.y : d + (c - d) * (1.0f - f.x) + (b - d) * (1.0f - f.y);
    }
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Alpha-tested texels below the material's threshold let rays through.
bool isHole(uint tri, float u, float v) {
    const uint4 info = gTriInfo[tri];
    const uint4 mat = gMaterials[(info.w & PT_TRI_MATERIAL) * 2];
    if (mat.x == 0xFFFFFFFFu) {
        return false;
    }
    const float w = 1.0f - u - v;
    const float2 uv = gVerts[info.x * 3 + 1].xy * w + gVerts[info.y * 3 + 1].xy * u + gVerts[info.z * 3 + 1].xy * v;
    const uint4 info2 = gTexInfo[mat.x];
    const float alpha = (((gParams.counts.z & 2u) != 0u) ? fetchTexel(info2, int2(floor(uv * float2(info2.y & 0xFFFFu, info2.y >> 16)))).a
                                                         : sampleTexture(mat.x, uv).a) * unpackColor(mat.w).a;
    return alpha < asfloat(mat.z);
}

struct Attributes {
    float3 normal;
    float2 uv;
    float4 color;
    uint material;
};

Attributes triangleAttributes(uint tri, float u, float v) {
    const uint4 info = gTriInfo[tri];
    const float w = 1.0f - u - v;
    const float4 a0 = gVerts[info.x * 3], a1 = gVerts[info.y * 3], a2 = gVerts[info.z * 3];
    const float2 t0 = gVerts[info.x * 3 + 1].xy, t1 = gVerts[info.y * 3 + 1].xy, t2 = gVerts[info.z * 3 + 1].xy;
    Attributes r;
    r.normal = a0.xyz * w + a1.xyz * u + a2.xyz * v;
    r.uv = t0 * w + t1 * u + t2 * v;
    r.color = unpackColor(asuint(a0.w)) * w + unpackColor(asuint(a1.w)) * u + unpackColor(asuint(a2.w)) * v;
    r.material = info.w & PT_TRI_MATERIAL;
    return r;
}

// How far a hit goes in one of the game's frames (the vertices' own motion).
float3 motion(uint tri, float u, float v) {
    const uint4 info = gTriInfo[tri];
    const float w = 1.0f - u - v;
    return (gVerts[info.x * 3 + 2].xyz * w + gVerts[info.y * 3 + 2].xyz * u + gVerts[info.z * 3 + 2].xyz * v);
}

// The light of the things that glow (0..4), in one number; on what glows
// itself there is only the mark of it.
// `colours`: how much its strong colours give off.
uint packGlow(float3 light, bool itself, float colours) {
    if (itself) {
        return 1u << 30;
    }
    if (colours > 0.0f) {
        return (1u << 30) | uint(saturate(colours / 20.0f) * 1023.0f + 0.5f);
    }
    const uint3 q = uint3(sqrt(saturate(light * 0.25f)) * 1023.0f + 0.5f);
    return q.r | (q.g << 10) | (q.b << 20);
}

// Of a strong colour: 1, grey: 0.
float strongColour(float3 c) {
    const float high = max(c.r, max(c.g, c.b));
    return smoothstep(0.4f, 0.7f, (high - min(c.r, min(c.g, c.b))) / max(high, 1e-3f));
}

// The light that the strong colours of a material's texture give off.
float colourLight(uint material) {
    return ((gMaterials[material * 2].y & PT_MAT_GLOW_COLORS) != 0u) ? asfloat(gMaterials[material * 2 + 1].z) : 0.0f;
}

bool glows(uint material) {
    return (gMaterials[material * 2].y & PT_MAT_GLOW) != 0u;
}

bool isLit(uint material) {
    return (gMaterials[material * 2].y & PT_MAT_LIT) != 0u;
}

// Surface colour: texel x material colour x vertex colour; a lit surface
// has the game's lights without their direction in place of its vertex
// colour (the game's shading).
float4 surfaceAlbedo(Attributes at) {
    const uint4 mat = gMaterials[at.material * 2];
    float4 c = unpackColor(mat.w);
    if ((mat.y & PT_MAT_LIT) == 0u) {
        c *= at.color;
    }
    else {
        c.rgb *= unpackColor(gMaterials[at.material * 2 + 1].x).rgb;
    }
    if (mat.x != 0xFFFFFFFFu) {
        c *= sampleTexture(mat.x, at.uv);
    }
    return c;
}

// How much brighter the surface is than the game drew it: its colour over
// the shade the game lit it with (lit surfaces; 1 for the others).
float3 colourFactor(Attributes at) {
    const uint4 mat = gMaterials[at.material * 2];
    if ((mat.y & PT_MAT_LIT) == 0u) {
        return 1.0f;
    }
    const float3 own = unpackColor(gMaterials[at.material * 2 + 1].x).rgb;
    return min(own / max(at.color.rgb, 1.0f / 64.0f), 4.0f);
}

struct Hit {
    float t;
    uint tri;
    float u;
    float v;
    uint order;  // the triangle's place in the captured frame (drawing order)
};

float2 slab(float3 bmin, float3 bmax, float3 origin, float3 invDir, float tmax) {
    const float3 t0 = (bmin - origin) * invDir;
    const float3 t1 = (bmax - origin) * invDir;
    const float3 tn = min(t0, t1);
    const float3 tf = max(t0, t1);
    return float2(max(max(tn.x, tn.y), max(tn.z, 0.0f)), min(min(tf.x, tf.y), min(tf.z, tmax)));
}

#define PT_RAY_PRIMARY 1u  // closest hit, culls the back of one-sided triangles as the game does
#define PT_RAY_SHADOW 2u   // any hit, skips triangles that cast no shadow
#define PT_RAY_BLOCKER 3u  // the same, but the closest hit (how far off it is)

// Hits this close (relative) are one surface drawn twice (a path over the
// grass): the one drawn later wins, as on the game's screen.
#define PT_TIE 1e-4f

// Software BVH traversal. Returns tri = 0xFFFFFFFF on a miss.
Hit traceRay(float3 origin, float3 dir, float tmax, uint kind) {
    const float3 safeDir = float3(abs(dir.x) > 1e-12f ? dir.x : 1e-12f, abs(dir.y) > 1e-12f ? dir.y : 1e-12f,
                                  abs(dir.z) > 1e-12f ? dir.z : 1e-12f);
    const float3 invDir = 1.0f / safeDir;
    const float frontSign = gParams.tuning2.x;
    Hit best;
    best.t = tmax;
    best.tri = 0xFFFFFFFFu;
    best.u = 0.0f;
    best.v = 0.0f;
    best.order = 0u;
    if (gParams.counts.y == 0u) {
        return best;
    }
    // Boxes a little past the nearest hit are still opened (PT_TIE).
    const float slack = 1.0f + PT_TIE;
    bool behind = false;  // (what is found so far; for the camera's rays)
    uint stack[32];
    uint sp = 0;
    uint node = 0;
    [loop]
    while (true) {
        const float4 lmin = gNodes[node * 4 + 0];
        const float4 lmax = gNodes[node * 4 + 1];
        const float4 rmin = gNodes[node * 4 + 2];
        const float4 rmax = gNodes[node * 4 + 3];
        const float reach = (behind ? tmax : best.t) * slack;
        const float2 tl = slab(lmin.xyz, lmax.xyz, origin, invDir, reach);
        const float2 tr = slab(rmin.xyz, rmax.xyz, origin, invDir, reach);
        bool hitL = tl.x <= tl.y;
        bool hitR = tr.x <= tr.y;
        uint leafFirst[2] = { asuint(lmin.w), asuint(rmin.w) };
        uint leafCount[2] = { hitL ? asuint(lmax.w) : 0u, hitR ? asuint(rmax.w) : 0u };
        [unroll]
        for (uint side = 0; side < 2; side++) {
            for (uint k = 0; k < leafCount[side]; k++) {
                const uint tri = leafFirst[side] + k;
                const float4 v0 = gTris[tri * 3 + 0];
                const uint word = asuint(v0.w);
                if ((kind >= PT_RAY_SHADOW) && ((word & PT_TRI_NOSHADOW) != 0u)) {
                    continue;
                }
                if (((word & PT_TRI_SHADOWONLY) != 0u) && (kind < PT_RAY_SHADOW)) {
                    continue;
                }
                if (((word & PT_TRI_WATER) != 0u) && ((kind != 0u) || (dir.y > 0.0f))) {
                    continue;
                }
                if (((word & PT_TRI_FAR) != 0u) && (kind != PT_RAY_PRIMARY)) {
                    continue;
                }
                const bool back = ((word & PT_TRI_BEHIND) != 0u) && (kind == PT_RAY_PRIMARY);
                if (back && (best.tri != 0xFFFFFFFFu) && !behind) {
                    continue;
                }
                const float4 e1w = gTris[tri * 3 + 1];
                const float3 e1 = e1w.xyz;
                const float3 e2 = gTris[tri * 3 + 2].xyz;
                const float3 pv = cross(dir, e2);
                const float det = dot(e1, pv);
                if (abs(det) < 1e-20f) {
                    continue;
                }
                if ((kind == PT_RAY_PRIMARY) && ((word & PT_TRI_TWOSIDED) == 0u) && (det * frontSign < 0.0f)) {
                    continue;
                }
                const float inv = 1.0f / det;
                const float3 s = origin - v0.xyz;
                const float u = dot(s, pv) * inv;
                if ((u < 0.0f) || (u > 1.0f)) {
                    continue;
                }
                const float3 q = cross(s, e1);
                const float v = dot(dir, q) * inv;
                if ((v < 0.0f) || (u + v > 1.0f)) {
                    continue;
                }
                const float t = dot(e2, q) * inv;
                if ((t <= 0.0f) || (t >= (behind ? tmax : best.t * (1.0f + PT_TIE)))) {
                    continue;
                }
                const uint order = asuint(e1w.w);
                if (behind ? (back && (order < best.order)) : ((best.tri != 0xFFFFFFFFu) && (t > best.t * (1.0f - PT_TIE)) && (order < best.order))) {
                    continue;
                }
                if (((word & PT_TRI_CUTOUT) != 0u) && isHole(tri, u, v)) {
                    continue;
                }
                best.t = t;
                best.tri = tri;
                best.u = u;
                best.v = v;
                best.order = order;
                behind = back;
                if (kind == PT_RAY_SHADOW) {
                    return best;
                }
            }
        }
        hitL = hitL && (asuint(lmax.w) == 0u) && (tl.x <= (behind ? tmax : best.t) * slack);
        hitR = hitR && (asuint(rmax.w) == 0u) && (tr.x <= (behind ? tmax : best.t) * slack);
        if (hitL && hitR) {
            const bool leftFirst = tl.x <= tr.x;
            if (sp < 32u) {
                stack[sp++] = leftFirst ? asuint(rmin.w) : asuint(lmin.w);
            }
            node = leftFirst ? asuint(lmin.w) : asuint(rmin.w);
        }
        else if (hitL) {
            node = asuint(lmin.w);
        }
        else if (hitR) {
            node = asuint(rmin.w);
        }
        else {
            if (sp == 0u) {
                break;
            }
            node = stack[--sp];
        }
    }
    return best;
}

bool occluded(float3 origin, float3 dir, float tmax) {
    return traceRay(origin, dir, tmax, PT_RAY_SHADOW).tri != 0xFFFFFFFFu;
}

float3 geometricNormal(uint tri) {
    return normalize(cross(gTris[tri * 3 + 1].xyz, gTris[tri * 3 + 2].xyz));
}

void basis(float3 n, out float3 t, out float3 b) {
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

float3 cosineSample(float3 n, float r1, float r2) {
    float3 t, b;
    basis(n, t, b);
    const float phi = 6.28318530718f * r1;
    const float rad = sqrt(r2);
    return normalize(t * (cos(phi) * rad) + b * (sin(phi) * rad) + n * sqrt(max(0.0f, 1.0f - r2)));
}

uint pixelIndex(uint2 c) {
    return c.y * gParams.size.x + c.x;
}

uint pixelCount() {
    return gParams.size.x * gParams.size.y;
}
