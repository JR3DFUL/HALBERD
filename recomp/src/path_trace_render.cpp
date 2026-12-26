// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, the tracer (path_trace.hpp). Every picture
// RT64 presents is lit with the scene of the frame it shows, at the moment
// it shows (above the game's frame rate RT64 draws several pictures a frame,
// in between the last frame and this one):
//   - a builder thread turns each captured frame into a BVH (binned SAH) and
//     flat arrays for the GPU (triangles, vertices, materials, every texture
//     in one texel buffer);
//   - a tracer thread traces the light for the picture that comes next, with
//     the camera and what moves where that picture has them (trace_loop()),
//     on a compute queue of its own: one path per internal pixel (primary
//     ray, a shadow ray toward the sun's disc, a cosine ray for sky or one
//     bounce, a ray toward something that glows), temporal accumulation
//     (reprojected with each vertex's motion) and edge-aware a-trous passes,
//     into storage buffers. The light is summed as the legacy RT64 (MIT,
//     DarioSamo) lights a level: sun, eye light, ambient, sky and bounce, in
//     the picture's units;
//   - light(), on RT64's workload thread in the middle of a picture
//     (picture_tap.cpp), multiplies what is drawn so far by the light traced
//     for the moment nearest the picture's (times the surface's colour over
//     the game's shading of it), never waiting for it but in a new place.
//     Each pixel finds its place from RT64's own depth and takes the light
//     from the traced pixels on its surface, so light that is a picture old
//     still lies where it belongs.
// The internal resolution is a fraction of the picture's, lowered on its own
// when the GPU takes longer than budget_ms. Shaders: recomp/shaders, compiled
// with RT64's build_shader (CMakeLists.txt).
//
// Environment: HALBERD_PT_STATS=1 logs the time of each stage every two
// seconds (else every 20), HALBERD_PT_LOG=1 the moment of every picture and
// of its light; HALBERD_PT_WAIT=1 waits for each picture's own light (for
// pictures of a slow machine); HALBERD_PT_SCALE=<0.1..1> fixes the internal
// resolution; HALBERD_PT_DEBUG=1..13 shows what debugView()
// (PathTraceFilterCS.hlsl) lists, 9 the picture lit on its left half only.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "hle/rt64_application.h"
#include "hle/rt64_present_queue.h"
#include "hle/rt64_state.h"
#include "render/rt64_render_worker.h"
#include "render/rt64_vi_renderer.h"
#include "plume_render_interface_builders.h"

#include "halberd_shaders/PathTraceFarPS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceFarVS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightMSPS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightPS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightWholePS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceFilterCS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceTemporalCS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceTraceCS.hlsl.spirv.h"
#if defined(_WIN32)
#include "halberd_shaders/PathTraceFarPS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceFarVS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightMSPS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightPS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightWholePS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceFilterCS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceTemporalCS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceTraceCS.hlsl.dxil.h"
#endif
#if defined(__APPLE__)
#include "halberd_shaders/PathTraceFarPS.hlsl.metal.h"
#include "halberd_shaders/PathTraceFarVS.hlsl.metal.h"
#include "halberd_shaders/PathTraceLightMSPS.hlsl.metal.h"
#include "halberd_shaders/PathTraceLightPS.hlsl.metal.h"
#include "halberd_shaders/PathTraceLightWholePS.hlsl.metal.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.metal.h"
#include "halberd_shaders/PathTraceFilterCS.hlsl.metal.h"
#include "halberd_shaders/PathTraceTemporalCS.hlsl.metal.h"
#include "halberd_shaders/PathTraceTraceCS.hlsl.metal.h"
#endif

#include "halberd.hpp"
#include "path_trace.hpp"
#include "picture_tap.hpp"
#include "settings.hpp"

namespace {

namespace pt = halberd::pt;
using pt::Frame;
using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

// The shader blob for the device's shader format (as RT64's
// CREATE_SHADER_INPUTS, rt64_shader_library.cpp).
std::unique_ptr<plume::RenderShader> make_shader(plume::RenderDevice* device, plume::RenderShaderFormat format,
                                                 const void* spirv, uint64_t spirv_size, const void* dxil,
                                                 uint64_t dxil_size, const void* msl, uint64_t msl_size,
                                                 const char* entry) {
    const void* data = nullptr;
    uint64_t size = 0;
    if (format == plume::RenderShaderFormat::SPIRV) {
        data = spirv;
        size = spirv_size;
    } else if (format == plume::RenderShaderFormat::DXIL) {
        data = dxil;
        size = dxil_size;
    } else if (format == plume::RenderShaderFormat::METAL) {
        data = msl;
        size = msl_size;
    }
    if (data == nullptr || size == 0) {
        return nullptr;
    }
    return device->createShader(data, size, entry, format);
}

#if defined(_WIN32)
#define PT_DXIL(name) name##BlobDXIL, sizeof(name##BlobDXIL)
#else
#define PT_DXIL(name) nullptr, 0
#endif
#if defined(__APPLE__)
#define PT_MSL(name) name##BlobMSL, sizeof(name##BlobMSL)
#else
#define PT_MSL(name) nullptr, 0
#endif
#define PT_SHADER(device, format, name, entry) \
    make_shader(device, format, name##BlobSPIRV, sizeof(name##BlobSPIRV), PT_DXIL(name), PT_MSL(name), entry)

// ------------------------------------------------------------------ scene

// Must match PathTraceCommon.hlsli.
constexpr uint32_t kTriCutout = 0x80000000u;
constexpr uint32_t kTriNoShadow = 0x40000000u;
constexpr uint32_t kTriTwoSided = 0x20000000u;
constexpr uint32_t kTriMoving = 0x10000000u;
constexpr uint32_t kTriShadowOnly = 0x04000000u;  // a sprite turned to the sun: what casts its shadow
constexpr uint32_t kTriBehind = 0x08000000u;      // drawn without depth: behind all that has some
constexpr uint32_t kTriFar = 0x02000000u;         // only the picture shows it (Place::Far)
constexpr uint32_t kTriWater = 0x01000000u;       // only light that comes down meets it (Place::Water)
constexpr uint32_t kTriMaterial = 0x00FFFFFFu;

// A captured frame, ready for the GPU (builder thread).
struct Scene {
    std::shared_ptr<const pt::Frame> frame;
    std::vector<float> nodes;          // 16 per node
    std::vector<float> tris;           // 12 per triangle (BVH order)
    std::vector<uint32_t> tri_info;    // 4 per triangle
    std::vector<float> verts;          // 12 per vertex (the last four: how far it went since the frame before)
    std::vector<uint32_t> materials;   // 8 per material
    std::vector<uint32_t> tex_info;    // 4 per texture
    std::vector<uint32_t> texels;
    std::vector<pt::Glow> glows;       // Frame's, followed from frame to frame (follow_glows)
    std::vector<float> glow_ways;      // 3 per glow: how far it went since the frame before
    std::vector<uint32_t> moving;      // the triangles that move (numbers in `tris`)
    float extent = 1.0f;               // the scene's largest side
    // The light, as aim_sun sets it.
    float sun[3] = {0.0f, 1.0f, 0.0f};  // toward the sun
    float sun_reach = 1e30f;            // how far off something still shades (more or less)
    float walled = 0.0f;                // how much of its light is its surroundings' alone
    float fill = 0.0f;                  // light every surface gets, besides the ambient
    float glare[3] = {};                // light from everywhere where much of the place gives it off (lava)
    float snow = 0.0f;                  // how much of the place is white: its light is cold
    float facing = 0.0f;                // how far what the sun shines on faces it (n.l), 0: nothing does
    float sun_color[3] = {}, sky_color[3] = {};  // Frame's, changing slowly
    double build_ms = 0.0;
};

struct Box {
    float lo[3] = {1e30f, 1e30f, 1e30f};
    float hi[3] = {-1e30f, -1e30f, -1e30f};
    void grow(const float* p) {
        for (int i = 0; i < 3; i++) {
            lo[i] = std::min(lo[i], p[i]);
            hi[i] = std::max(hi[i], p[i]);
        }
    }
    void grow(const Box& b) {
        for (int i = 0; i < 3; i++) {
            lo[i] = std::min(lo[i], b.lo[i]);
            hi[i] = std::max(hi[i], b.hi[i]);
        }
    }
    float area() const {
        const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
        return (x < 0.0f) ? 0.0f : 2.0f * (x * y + y * z + z * x);
    }
};

struct BuildNode {
    Box box;
    int left = -1, right = -1;  // children (interior)
    uint32_t first = 0, count = 0;  // triangles (leaf)
};

constexpr int kBins = 16;
constexpr uint32_t kLeafMax = 2;
constexpr int kMaxDepth = 28;  // traversal stack is 32 deep

// Binned SAH over `refs` (triangle numbers); `boxes`/`centres` per triangle.
void build_bvh(std::vector<uint32_t>& refs, const std::vector<Box>& boxes, const std::vector<float>& centres,
               std::vector<BuildNode>& nodes) {
    nodes.clear();
    nodes.reserve(refs.size() * 2 / kLeafMax + 2);
    struct Task {
        int node;
        uint32_t start, end;
        int depth;
    };
    std::vector<Task> stack;
    nodes.push_back({});
    stack.push_back({0, 0, uint32_t(refs.size()), 0});
    while (!stack.empty()) {
        const Task t = stack.back();
        stack.pop_back();
        Box box, cbox;
        for (uint32_t i = t.start; i < t.end; i++) {
            box.grow(boxes[refs[i]]);
            cbox.grow(&centres[refs[i] * 3]);
        }
        nodes[t.node].box = box;
        const uint32_t count = t.end - t.start;
        auto make_leaf = [&]() {
            nodes[t.node].first = t.start;
            nodes[t.node].count = count;
        };
        if (count <= kLeafMax || t.depth >= kMaxDepth) {
            make_leaf();
            continue;
        }
        int best_axis = -1, best_split = 0;
        float best_cost = 1e30f;
        for (int axis = 0; axis < 3; axis++) {
            const float lo = cbox.lo[axis], extent = cbox.hi[axis] - lo;
            if (extent <= 1e-12f) {
                continue;
            }
            Box bin_box[kBins];
            uint32_t bin_count[kBins] = {};
            const float k = kBins * 0.9999f / extent;
            for (uint32_t i = t.start; i < t.end; i++) {
                const int b = std::min(kBins - 1, int((centres[refs[i] * 3 + axis] - lo) * k));
                bin_count[b]++;
                bin_box[b].grow(boxes[refs[i]]);
            }
            float right_area[kBins];
            uint32_t right_count[kBins];
            Box acc;
            uint32_t n = 0;
            for (int b = kBins - 1; b > 0; b--) {
                acc.grow(bin_box[b]);
                n += bin_count[b];
                right_area[b] = acc.area();
                right_count[b] = n;
            }
            acc = Box();
            n = 0;
            for (int b = 0; b < kBins - 1; b++) {
                acc.grow(bin_box[b]);
                n += bin_count[b];
                if (n == 0 || right_count[b + 1] == 0) {
                    continue;
                }
                const float cost = acc.area() * n + right_area[b + 1] * right_count[b + 1];
                if (cost < best_cost) {
                    best_cost = cost;
                    best_axis = axis;
                    best_split = b + 1;
                }
            }
        }
        uint32_t mid;
        if (best_axis < 0) {
            mid = t.start + count / 2;  // all centres in one place
        } else {
            const float leaf_cost = box.area() * count;
            if (best_cost + box.area() >= leaf_cost && count <= 16) {
                make_leaf();
                continue;
            }
            const float lo = cbox.lo[best_axis];
            const float k = kBins * 0.9999f / (cbox.hi[best_axis] - lo);
            auto it = std::partition(refs.begin() + t.start, refs.begin() + t.end, [&](uint32_t r) {
                return std::min(kBins - 1, int((centres[r * 3 + best_axis] - lo) * k)) < best_split;
            });
            mid = uint32_t(it - refs.begin());
            if (mid == t.start || mid == t.end) {
                mid = t.start + count / 2;
            }
        }
        const int left = int(nodes.size());
        nodes.push_back({});
        nodes.push_back({});
        nodes[t.node].left = left;
        nodes[t.node].right = left + 1;
        stack.push_back({left, t.start, mid, t.depth + 1});
        stack.push_back({left + 1, mid, t.end, t.depth + 1});
    }
}

void invert(const float* m, float* out) {
    double a[16], inv[16];
    for (int i = 0; i < 16; i++) {
        a[i] = m[i];
    }
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    det = (det != 0.0) ? 1.0 / det : 0.0;
    for (int i = 0; i < 16; i++) {
        out[i] = float(inv[i] * det);
    }
}

// Which winding a front face has as seen through `clip_from_world` (the
// game culls back faces on screen, counter-clockwise front, y up).
float front_winding(const float* world_from_clip) {
    auto unproject = [&](float x, float y, float z, float* out) {
        float v[4];
        for (int r = 0; r < 4; r++) {
            v[r] = world_from_clip[r] * x + world_from_clip[4 + r] * y + world_from_clip[8 + r] * z + world_from_clip[12 + r];
        }
        for (int r = 0; r < 3; r++) {
            out[r] = v[r] / v[3];
        }
    };
    float o[3], px[3], py[3], far_point[3];
    unproject(0, 0, 0, o);
    unproject(0.1f, 0, 0, px);
    unproject(0, 0.1f, 0, py);
    unproject(0, 0, 1, far_point);
    const float e1[3] = {px[0] - o[0], px[1] - o[1], px[2] - o[2]};
    const float e2[3] = {py[0] - o[0], py[1] - o[1], py[2] - o[2]};
    const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    const float fwd[3] = {far_point[0] - o[0], far_point[1] - o[1], far_point[2] - o[2]};
    // A counter-clockwise screen triangle faces the camera: its normal points back along the view.
    return (n[0] * fwd[0] + n[1] * fwd[1] + n[2] * fwd[2]) < 0.0f ? 1.0f : -1.0f;
}

// The nearest triangle a ray meets, on the scene's GPU arrays. `sun`: toward
// the sun (what casts a shadow); else from the camera, whose one-sided
// triangles facing away (`front`: front_winding) it does not see.
float cast(const Scene& s, const float* o, const float* d, bool sun, float front, uint32_t& hit) {
    float best = 1e30f;
    hit = ~0u;
    if (s.nodes.empty()) return best;
    float inv[3];
    for (int k = 0; k < 3; k++) inv[k] = 1.0f / (std::fabs(d[k]) > 1e-12f ? d[k] : 1e-12f);
    auto bits = [](float f) {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        return u;
    };
    auto hole = [&](uint32_t tri, float u, float v) {
        const uint32_t* info = &s.tri_info[size_t(tri) * 4];
        const uint32_t* m = &s.materials[size_t(info[3] & kTriMaterial) * 8];
        if (m[0] == 0xFFFFFFFFu) return false;
        const float* a = &s.verts[size_t(info[0]) * 12 + 4];
        const float* b = &s.verts[size_t(info[1]) * 12 + 4];
        const float* c = &s.verts[size_t(info[2]) * 12 + 4];
        const uint32_t* tex = &s.tex_info[size_t(m[0]) * 4];
        const int size[2] = {int(tex[1] & 0xFFFFu), int(tex[1] >> 16)};
        int at[2];
        for (int k = 0; k < 2; k++) {
            const float x = (a[k] * (1.0f - u - v) + b[k] * u + c[k] * v) * float(size[k]);
            const int i = std::isfinite(x) && std::fabs(x) < 1e6f ? int(std::floor(x)) : 0;
            const uint32_t wrap = (tex[2] >> (8 * k)) & 0xFFu;
            if (wrap == uint32_t(pt::Wrap::Clamp)) {
                at[k] = std::clamp(i, 0, size[k] - 1);
            } else {
                const int n = wrap == uint32_t(pt::Wrap::Mirror) ? 2 * size[k] : size[k];
                const int r = ((i % n) + n) % n;
                at[k] = r < size[k] ? r : 2 * size[k] - 1 - r;
            }
        }
        const uint32_t texel = s.texels[size_t(tex[0]) + size_t(at[1]) * size_t(size[0]) + size_t(at[0])];
        float ref;
        std::memcpy(&ref, &m[2], 4);
        return float(texel >> 24) / 255.0f * float(m[3] >> 24) / 255.0f < ref;
    };
    uint32_t stack[64];
    int depth = 0;
    stack[depth++] = 0;
    while (depth > 0) {
        const float* n = &s.nodes[size_t(stack[--depth]) * 16];
        for (int side = 0; side < 2; side++, n += 8) {
            float lo = 0.0f, hi = best;
            for (int k = 0; k < 3; k++) {
                const float a = (n[k] - o[k]) * inv[k], b = (n[4 + k] - o[k]) * inv[k];
                lo = std::max(lo, std::min(a, b));
                hi = std::min(hi, std::max(a, b));
            }
            if (!(lo <= hi)) continue;
            const uint32_t first = bits(n[3]), count = bits(n[7]);
            if (count == 0) {
                if (depth < 64) stack[depth++] = first;
                continue;
            }
            for (uint32_t i = first; i < first + count; i++) {
                const float* t = &s.tris[size_t(i) * 12];
                const uint32_t word = bits(t[3]);
                if ((word & (sun ? kTriNoShadow | kTriFar | kTriWater : kTriShadowOnly | kTriWater)) != 0) continue;
                const float* e1 = t + 4;
                const float* e2 = t + 8;
                const float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
                const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
                if (std::fabs(det) < 1e-20f || (!sun && (word & kTriTwoSided) == 0 && det * front < 0.0f)) continue;
                const float r[3] = {o[0] - t[0], o[1] - t[1], o[2] - t[2]};
                const float u = (r[0] * p[0] + r[1] * p[1] + r[2] * p[2]) / det;
                if (u < 0.0f || u > 1.0f) continue;
                const float q[3] = {r[1] * e1[2] - r[2] * e1[1], r[2] * e1[0] - r[0] * e1[2], r[0] * e1[1] - r[1] * e1[0]};
                const float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det;
                const float at = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det;
                if (v < 0.0f || u + v > 1.0f || at <= 0.0f || at >= best) continue;
                if ((word & kTriCutout) != 0 && hole(i, u, v)) continue;
                best = at;
                hit = i;
            }
        }
    }
    return best;
}

// The light of a level is one direction for all of it, the game's own: right
// for most views, but where a level turns the camera into it, all in view is
// its dark side, in a room the ceiling takes it, and in 4-4 it comes from
// below. So the sun is set by what the picture shows, a grid of its points:
//   - it turns about the vertical when they face away from it, and back when
//     they no longer do;
//   - what is too far off stops shading when little of what faces the sun
//     gets it (a ceiling; the things in the room still do);
//   - and what light is missing then comes from all around.
// All of it is settled in a new place's first frames (behind its wipe). On the builder
// thread, frame by frame.
struct SunAim {
    bool set = false;
    float eye[3] = {};
    float dir[3] = {};                    // the game's light, followed slowly
    float turn = 0.0f, turn_goal = 0.0f;  // radians
    int turned_away = 0;                  // frames
    int here = 0;                         // frames in this place
    float reach = 0.0f, reach_goal = 0.0f;  // log2
    float fill = 0.0f, facing = 0.0f, snow = 0.0f, glare[3] = {};
    float sun_color[3] = {}, sky_color[3] = {};
    bool few = false;                     // last lit as a place with next to nothing in view
    float last[5] = {}, from[5] = {};     // the sun, the fill and how it faces: of the last trace, and before that changed
    float change = 0.0f;                  // how much of `from` is left
};

// How much of a place's light is its surroundings' alone: a backdrop that is
// dark and all of one colour (Dark Star's red, Miracle Matter's blue) is no
// sky with a sun in it.
float walled_in(const float* sky) {
    const float luma = 0.299f * sky[0] + 0.587f * sky[1] + 0.114f * sky[2];
    const float most = std::max({sky[0], sky[1], sky[2]}), least = std::min({sky[0], sky[1], sky[2]});
    const float dark = std::clamp((0.16f - luma) / 0.08f, 0.0f, 1.0f);
    const float vivid = most > 0.04f ? std::clamp(((most - least) / most - 0.5f) / 0.3f, 0.0f, 1.0f) : 0.0f;
    return dark * vivid;
}

// The game's light, not too low, turned about the vertical.
void sun_turned(const float* dir, float by, float* out) {
    constexpr float kLeastHeight = 0.55f;  // over the horizon (its sine)
    float base[3] = {dir[0], std::max(std::fabs(dir[1]), kLeastHeight), dir[2]};
    const float length = std::sqrt(base[0] * base[0] + base[1] * base[1] + base[2] * base[2]);
    for (float& c : base) c = std::isfinite(length) && length > 0.0f ? c / length : 0.57735f;
    const float c = std::cos(by), s = std::sin(by);
    out[0] = base[0] * c + base[2] * s, out[1] = base[1], out[2] = base[2] * c - base[0] * s;
}

void aim_sun(Scene& s, SunAim& aim) {
    constexpr int kAcross = 20, kDown = 12;
    constexpr float kPi = 3.14159265f;
    constexpr float kAway = 0.35f, kTurned = 0.45f;  // the points' mean n.l: turn the sun under it, to at least this
    constexpr float kNearest = 7.0f, kFarthest = 14.0f;  // the reach, log2 (128 to 16384; Kirby is about 30 wide)
    constexpr float kSunny = 0.6f;                 // of what faces the sun, how much should get it
    constexpr float kLeastLight = 0.45f, kMostFill = 0.4f;
    const pt::Frame& f = *s.frame;

    float moved = 0.0f;
    for (int k = 0; k < 3; k++) moved += (f.camera_pos[k] - aim.eye[k]) * (f.camera_pos[k] - aim.eye[k]);
    const bool cut = !(moved < 300.0f * 300.0f);
    const bool fresh = !aim.set || cut;
    std::memcpy(aim.eye, f.camera_pos, sizeof(aim.eye));
    aim.here = fresh ? 0 : aim.here + 1;
    // It is set as a place comes into view, and then stays: only where all in
    // view has been its dark side for a while does it move, slowly.
    const bool settled = aim.here > 10;
    const float kTurnStep = settled ? 0.008f : 0.4f, kEase = settled ? 0.02f : 0.4f;
    const int away_most = settled ? 90 : 3;

    // (Each place along a path has its own light: from one to the next it goes slowly.)
    for (int k = 0; k < 3; k++) aim.dir[k] += (f.sun_dir[k] - aim.dir[k]) * (fresh ? 1.0f : settled ? 0.06f : 0.4f);
    auto turned = [&](float by, float* out) { sun_turned(aim.dir, by, out); };

    struct Point {
        float at[3], normal[3], off;
        bool two_sided;
    };
    // Whether a triangle is about white: its texture's mean and its vertices' colour.
    std::vector<int8_t> white_textures(s.tex_info.size() / 4, -1);
    auto white = [&](uint32_t tri) {
        const uint32_t* m = &s.materials[size_t(s.tri_info[size_t(tri) * 4 + 3] & kTriMaterial) * 8];
        float c[3] = {float(m[3] & 0xFF) / 255.0f, float((m[3] >> 8) & 0xFF) / 255.0f, float((m[3] >> 16) & 0xFF) / 255.0f};
        if ((m[1] & pt::kLit) == 0) {
            uint32_t v;
            std::memcpy(&v, &s.verts[size_t(s.tri_info[size_t(tri) * 4]) * 12 + 3], 4);
            for (int k = 0; k < 3; k++) c[k] *= float((v >> (8 * k)) & 0xFF) / 255.0f;
        }
        if (std::min({c[0], c[1], c[2]}) < 0.72f) return false;
        if (m[0] == ~0u) return true;
        int8_t& known = white_textures[m[0]];
        if (known < 0) {
            const uint32_t* t = &s.tex_info[size_t(m[0]) * 4];
            const size_t n = size_t(t[1] & 0xFFFF) * (t[1] >> 16), step = std::max<size_t>(n / 61, 1);
            float sum[3] = {}, count = 0.0f;
            for (size_t i = 0; i < n; i += step, count += 1.0f) {
                for (int k = 0; k < 3; k++) sum[k] += float((s.texels[t[0] + i] >> (8 * k)) & 0xFF) / 255.0f;
            }
            known = std::min({sum[0], sum[1], sum[2]}) > 0.76f * std::max(count, 1.0f) ? 1 : 0;
        }
        return known == 1;
    };
    // What lava and the like has for a colour, on the whole.
    float glare[3] = {};
    std::vector<std::array<float, 3>> emitted(s.tex_info.size() / 4, {-1.0f, 0.0f, 0.0f});
    auto shine = [&](uint32_t tri) {
        const uint32_t* m = &s.materials[size_t(s.tri_info[size_t(tri) * 4 + 3] & kTriMaterial) * 8];
        float emission;
        std::memcpy(&emission, &m[6], 4);
        if (!(emission > 0.0f) || m[0] == ~0u || (m[1] & pt::kGlowColors) != 0) return;
        if (m[7] != 0u) {
            for (int k = 0; k < 3; k++) glare[k] += float((m[7] >> (8 * k)) & 0xFF) / 255.0f * emission;
            return;
        }
        std::array<float, 3>& mean = emitted[m[0]];
        if (mean[0] < 0.0f) {
            const uint32_t* t = &s.tex_info[size_t(m[0]) * 4];
            const size_t n = size_t(t[1] & 0xFFFF) * (t[1] >> 16), step = std::max<size_t>(n / 61, 1);
            float count = 0.0f;
            mean = {0.0f, 0.0f, 0.0f};
            for (size_t i = 0; i < n; i += step, count += 1.0f) {
                for (int k = 0; k < 3; k++) mean[k] += float((s.texels[t[0] + i] >> (8 * k)) & 0xFF) / 255.0f;
            }
            for (float& c : mean) c /= std::max(count, 1.0f);
        }
        for (int k = 0; k < 3; k++) glare[k] += mean[k] * emission;
    };
    int whites = 0;
    std::vector<Point> points;
    float from_clip[16];
    invert(f.clip_from_world, from_clip);
    const float front = front_winding(from_clip);
    for (int i = 0; i < kAcross * kDown && !s.tris.empty(); i++) {
        const float x = (float(i % kAcross) + 0.5f) / kAcross * 2.0f - 1.0f, y = (float(i / kAcross) + 0.5f) / kDown * 2.0f - 1.0f;
        float ends[2][3];
        for (int e = 0; e < 2; e++) {
            const float z = e == 0 ? -1.0f : 1.0f;
            float v[4];
            for (int r = 0; r < 4; r++) v[r] = from_clip[r] * x + from_clip[4 + r] * y + from_clip[8 + r] * z + from_clip[12 + r];
            for (int k = 0; k < 3; k++) ends[e][k] = v[k] / v[3];
        }
        float d[3] = {ends[1][0] - ends[0][0], ends[1][1] - ends[0][1], ends[1][2] - ends[0][2]};
        const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (!(dl > 0.0f) || !std::isfinite(dl)) break;
        for (float& c : d) c /= dl;
        uint32_t tri;
        const float at = cast(s, ends[0], d, false, front, tri);
        if (tri == ~0u) continue;
        const float* e1 = &s.tris[size_t(tri) * 12 + 4];
        const float* e2 = &s.tris[size_t(tri) * 12 + 8];
        const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        const float side = n[0] * d[0] + n[1] * d[1] + n[2] * d[2] > 0.0f ? -1.0f : 1.0f;
        const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) * side;
        Point p;
        for (int k = 0; k < 3; k++) p.at[k] = ends[0][k] + d[k] * at, p.normal[k] = n[k] / nl;
        p.off = std::max(s.extent * 2e-5f, at * 2e-4f);
        p.two_sided = (s.tri_info[size_t(tri) * 4 + 3] & kTriTwoSided) != 0;
        points.push_back(p);
        whites += f.snow && white(tri) ? 1 : 0;  // (elsewhere white is stone)
        shine(tri);
    }
    for (int k = 0; k < 3; k++) {
        aim.sun_color[k] += (f.sun_color[k] - aim.sun_color[k]) * (fresh ? 1.0f : kEase);
        aim.sky_color[k] += (f.sky_color[k] - aim.sky_color[k]) * (fresh ? 1.0f : kEase);
    }
    std::memcpy(s.sun_color, aim.sun_color, sizeof(s.sun_color));
    std::memcpy(s.sky_color, aim.sky_color, sizeof(s.sky_color));
    s.walled = f.one_color >= 0.0f ? f.one_color : walled_in(s.sky_color);
    turned(aim.turn, s.sun);
    s.sun_reach = std::exp2(aim.set ? aim.reach : kFarthest);
    s.fill = aim.fill;
    s.facing = aim.facing;
    s.snow = aim.snow;
    std::memcpy(s.glare, aim.glare, sizeof(s.glare));
    // A place that comes into view is not lit another way at once.
    auto change = [&](bool few) {
        float* const now[5] = {&s.sun[0], &s.sun[1], &s.sun[2], &s.fill, &s.facing};
        if (cut) {
            aim.change = 0.0f;
        } else if (few != aim.few) {
            aim.change = 1.0f;
            std::memcpy(aim.from, aim.last, sizeof(aim.from));
        }
        aim.few = few;
        aim.change = std::max(aim.change - 0.04f, 0.0f);
        for (int k = 0; k < 5; k++) *now[k] += (aim.from[k] - *now[k]) * aim.change;
        const float length = std::sqrt(s.sun[0] * s.sun[0] + s.sun[1] * s.sun[1] + s.sun[2] * s.sun[2]);
        for (int k = 0; k < 3 && length > 1e-3f; k++) s.sun[k] /= length;
        for (int k = 0; k < 5; k++) aim.last[k] = *now[k];
    };
    if (points.empty() && !fresh) return change(false);  // (a wipe, a flash)
    if (points.size() < (fresh ? 20 : 8)) {
        aim.set = false;
        // A black screen, the sky, or a planet in space: lit from over the
        // camera's shoulder, and never dark.
        float ahead[3] = {f.clip_from_world[3], f.clip_from_world[7], f.clip_from_world[11]};  // (w grows ahead)
        const float al = std::sqrt(ahead[0] * ahead[0] + ahead[1] * ahead[1] + ahead[2] * ahead[2]);
        if (!(al > 0.0f)) return;
        for (float& c : ahead) c /= al;
        const float right[3] = {-ahead[2], 0.0f, ahead[0]};
        float sun[3] = {right[0] * -0.5f - ahead[0], 0.7f - ahead[1], right[2] * -0.5f - ahead[2]};
        const float length = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
        for (int k = 0; k < 3 && length > 1e-3f; k++) s.sun[k] = sun[k] / length;
        s.fill = kMostFill, s.facing = 0.75f, s.sun_reach = 1e30f;
        return change(true);
    }

    auto cosine = [](const Point& p, const float* sun) {
        const float c = p.normal[0] * sun[0] + p.normal[1] * sun[1] + p.normal[2] * sun[2];
        return p.two_sided ? std::fabs(c) : std::max(c, 0.0f);
    };
    auto facing = [&](float turn) {
        float sun[3], sum = 0.0f;
        turned(turn, sun);
        for (const Point& p : points) sum += cosine(p, sun);
        return sum / float(points.size());
    };
    aim.turned_away = facing(aim.turn_goal) < (settled ? kAway * 0.5f : kAway) ? aim.turned_away + 1 : 0;
    if ((fresh || aim.turned_away > away_most) && facing(0.0f) >= kAway) {
        aim.turn_goal = 0.0f;
        aim.turned_away = 0;
    } else if (fresh || aim.turned_away > away_most) {
        // The least turn that lights it well enough, or the one that lights it best.
        constexpr float kTurns[] = {0.25f, -0.25f, 0.5f, -0.5f, 0.75f, -0.75f, 1.0f};
        float best = facing(0.0f);
        aim.turn_goal = 0.0f;
        for (const float turn : kTurns) {
            if (best >= kTurned) break;
            if (const float now = facing(turn * kPi); now > best) best = now, aim.turn_goal = turn * kPi;
        }
        aim.turned_away = 0;
    }
    const float left = std::remainder(aim.turn_goal - aim.turn, 2.0f * kPi);
    aim.turn = fresh ? aim.turn_goal : aim.turn + std::clamp(left, -kTurnStep, kTurnStep);
    turned(aim.turn, s.sun);

    // How far off each point's sun is blocked.
    std::vector<std::pair<float, float>> blocked;  // the distance, n.l
    float all = 0.0f;
    for (const Point& p : points) {
        const float c = cosine(p, s.sun);
        if (!(c > 0.0f)) continue;
        const float side = p.normal[0] * s.sun[0] + p.normal[1] * s.sun[1] + p.normal[2] * s.sun[2] < 0.0f ? -p.off : p.off;
        float o[3];
        for (int k = 0; k < 3; k++) o[k] = p.at[k] + p.normal[k] * side;
        uint32_t tri;
        blocked.emplace_back(cast(s, o, s.sun, true, front, tri), c);
        all += c;
    }
    auto sunny = [&](float reach) {
        float sum = 0.0f;
        for (const auto& [at, c] : blocked) sum += at >= reach ? c : 0.0f;  // (1e30: nothing is in the way)
        return sum;
    };
    float goal = kFarthest;
    while (goal > kNearest && sunny(std::exp2(goal)) < kSunny * all) goal -= 0.5f;
    if (!settled || std::fabs(goal - aim.reach_goal) > 1.4f) aim.reach_goal = goal;
    aim.reach = fresh ? goal : aim.reach + (aim.reach_goal - aim.reach) * kEase;
    s.sun_reach = aim.reach > kFarthest - 0.25f ? 1e30f : std::exp2(aim.reach);
    const float fill = std::clamp(kLeastLight - sunny(s.sun_reach) / float(points.size()), kMostFill * s.walled, kMostFill);
    aim.fill = fresh ? fill : aim.fill + (fill - aim.fill) * kEase;
    s.fill = aim.fill;
    float lit = 0.0f, lit_square = 0.0f;
    for (const auto& [at, c] : blocked) {
        if (at >= s.sun_reach) lit += c, lit_square += c * c;
    }
    if (lit > 0.0f) {
        const float faces = lit_square / lit;
        aim.facing = fresh || aim.facing <= 0.0f ? faces : aim.facing + (faces - aim.facing) * kEase;
    }
    s.facing = aim.facing;
    const float snow = std::clamp((float(whites) / float(points.size()) - 0.2f) / 0.25f, 0.0f, 1.0f);
    aim.snow = fresh ? snow : aim.snow + (snow - aim.snow) * kEase;
    s.snow = aim.snow;
    for (int k = 0; k < 3; k++) {
        // (A tenth of what is seen is as good as all of it: the rest lies behind.)
        const float all_around = std::min(glare[k] / float(points.size()) * 1.6f, 0.36f);
        aim.glare[k] = fresh ? all_around : aim.glare[k] + (all_around - aim.glare[k]) * (all_around > aim.glare[k] ? 0.1f : 0.01f);
    }
    std::memcpy(s.glare, aim.glare, sizeof(s.glare));
    aim.set = true;
    change(false);
}

// The surfaces the game does not light have no normals of their own, and come
// with their triangles' (path_trace_capture.cpp): a round one would be lit
// as facets. Theirs are the mean of the triangles that meet at a corner and
// do not turn from one another by more than kRound.
void round_normals(const pt::Frame& f, std::vector<float>& normals) {
    constexpr float kRound = 0.42f;  // cos 65 degrees: a tree's eight sides, not a block's four
    constexpr size_t kMost = 32;     // triangles at a corner
    struct Corner {
        uint64_t key;
        uint32_t vertex;
        float cross[3], length;
    };
    std::vector<Corner> corners;
    corners.reserve(f.triangles.size() * 3);
    for (const pt::Triangle& t : f.triangles) {
        if (t.v[0] >= f.vertices.size() || t.v[1] >= f.vertices.size() || t.v[2] >= f.vertices.size()) continue;
        if (t.material < f.materials.size() && (f.materials[t.material].flags & pt::kLit) != 0) continue;
        const float *a = f.vertices[t.v[0]].pos, *b = f.vertices[t.v[1]].pos, *c = f.vertices[t.v[2]].pos;
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(length > 0.0f) || !std::isfinite(length)) continue;
        for (const uint32_t v : t.v) {
            uint32_t bits[3];
            for (int k = 0; k < 3; k++) {
                const float p = f.vertices[v].pos[k] + 0.0f;  // (-0 is 0)
                std::memcpy(&bits[k], &p, 4);
            }
            uint64_t key = 0xCBF29CE484222325ull;
            for (const uint32_t x : bits) key = (key ^ x) * 0x100000001B3ull, key ^= key >> 29;
            corners.push_back({key, v, {n[0], n[1], n[2]}, length});
        }
    }
    std::sort(corners.begin(), corners.end(), [](const Corner& a, const Corner& b) { return a.key != b.key ? a.key < b.key : a.vertex < b.vertex; });
    for (size_t from = 0, to; from < corners.size(); from = to) {
        to = from + 1;
        while (to < corners.size() && corners[to].key == corners[from].key) to++;
        if (to - from < 2 || to - from > kMost) continue;
        for (size_t i = from; i < to; i++) {
            const Corner& c = corners[i];
            float sum[3] = {};
            for (size_t j = from; j < to; j++) {
                const Corner& o = corners[j];
                const float dot = c.cross[0] * o.cross[0] + c.cross[1] * o.cross[1] + c.cross[2] * o.cross[2];
                if (dot < kRound * c.length * o.length) continue;
                for (int k = 0; k < 3; k++) sum[k] += o.cross[k];
            }
            const float length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
            for (int k = 0; k < 3 && length > 0.0f; k++) normals[size_t(c.vertex) * 3 + k] = sum[k] / length;
        }
    }
}

// The game's sprites (enemies, stars, flowers): cut-out pictures on a flat
// piece it turns to the camera. Seen from the sun one would be a line, so what
// casts its shadow is the same piece turned to the sun; and it is lit as what
// it is a picture of, from the camera's side and the sun's. (Pictures that stay
// as they are, as a tree or a fence may be, have the light of where they stand.)
struct Sprite {
    uint32_t triangle;
    float size;      // of its piece: a ray to the sun starts this far from it (its own shadow is not on it)
    float at[3][3];  // turned to the sun
};
void find_sprites(const pt::Frame& f, const SunAim& aim, std::vector<float>& normals, std::vector<Sprite>& sprites) {
    constexpr float kMostSize = 600.0f;
    constexpr size_t kMostTriangles = 8;
    float ahead[3] = {f.clip_from_world[3], f.clip_from_world[7], f.clip_from_world[11]};  // (w grows ahead)
    const float al = std::sqrt(ahead[0] * ahead[0] + ahead[1] * ahead[1] + ahead[2] * ahead[2]);
    const float ah = std::sqrt(ahead[0] * ahead[0] + ahead[2] * ahead[2]);
    float sun[3];
    sun_turned(aim.dir, aim.turn, sun);
    const float sh = std::sqrt(sun[0] * sun[0] + sun[2] * sun[2]);
    if (!(al > 0.0f) || !(ah > 1e-3f * al) || !(sh > 1e-3f)) return;
    auto turned = [&](const pt::Triangle& t) {
        return t.turned && t.material < f.materials.size() && f.materials[t.material].texture >= 0 && (f.materials[t.material].flags & pt::kCutout) != 0;
    };
    auto same = [&](uint32_t a, uint32_t b) {
        return std::memcmp(f.vertices[a].pos, f.vertices[b].pos, sizeof(f.vertices[a].pos)) == 0;
    };
    // Whether they are one flat piece: a planet is turned to the camera too,
    // all of it, and its sides are no pictures.
    auto flat = [&](uint32_t from, uint32_t to) {
        float first[3] = {};
        for (uint32_t i = from; i < to; i++) {
            const uint32_t* v = f.triangles[i].v;
            const float *a = f.vertices[v[0]].pos, *b = f.vertices[v[1]].pos, *c = f.vertices[v[2]].pos;
            float n[3];
            for (int k = 0; k < 3; k++) {
                const int x = (k + 1) % 3, y = (k + 2) % 3;
                n[k] = (b[x] - a[x]) * (c[y] - a[y]) - (b[y] - a[y]) * (c[x] - a[x]);
            }
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(length > 0.0f)) continue;
            for (float& k : n) k /= length;
            const float along = n[0] * first[0] + n[1] * first[1] + n[2] * first[2];
            if (along == 0.0f) std::memcpy(first, n, sizeof(first));
            else if (std::fabs(along) < 0.98f) return false;
        }
        return true;
    };
    const uint32_t count = uint32_t(f.triangles.size());
    for (uint32_t from = 0, to; from < count; from = to) {
        to = from + 1;
        if (!turned(f.triangles[from])) continue;
        while (to < count && f.triangles[to].material == f.triangles[from].material && turned(f.triangles[to])) {  // one piece
            bool joined = false;
            for (const uint32_t v : f.triangles[to].v) {
                for (uint32_t i = from; i < to && !joined; i++) {
                    for (const uint32_t o : f.triangles[i].v) joined = joined || same(v, o);
                }
            }
            if (!joined) break;
            to++;
        }
        if (to - from > kMostTriangles || !flat(from, to)) continue;
        Box box;
        for (uint32_t i = from; i < to; i++) {
            for (const uint32_t v : f.triangles[i].v) box.grow(f.vertices[v].pos);
        }
        const float x = (box.lo[0] + box.hi[0]) * 0.5f, z = (box.lo[2] + box.hi[2]) * 0.5f;
        const float size = std::max({box.hi[0] - box.lo[0], box.hi[1] - box.lo[1], box.hi[2] - box.lo[2]});
        if (!(size > 0.0f) || size > kMostSize) continue;
        // About the vertical, from the way to the camera to the way to the sun.
        const float c = (-ahead[0] * sun[0] - ahead[2] * sun[2]) / (ah * sh), s = (-ahead[2] * sun[0] + ahead[0] * sun[2]) / (ah * sh);
        float lit[3];
        for (int k = 0; k < 3; k++) lit[k] = sun[k] - ahead[k] / al;
        const float ll = std::max(std::sqrt(lit[0] * lit[0] + lit[1] * lit[1] + lit[2] * lit[2]), 1e-3f);
        for (uint32_t i = from; i < to; i++) {
            Sprite p;
            p.triangle = i;
            p.size = size * 0.6f;
            for (int k = 0; k < 3; k++) {
                const float* at = f.vertices[f.triangles[i].v[k]].pos;
                const float dx = at[0] - x, dz = at[2] - z;
                p.at[k][0] = x + dx * c + dz * s;
                p.at[k][1] = at[1];
                p.at[k][2] = z + dz * c - dx * s;
                float* normal = &normals[size_t(f.triangles[i].v[k]) * 3];
                if ((f.materials[f.triangles[i].material].flags & pt::kRound) != 0) {  // a ball's: toward the camera in its middle
                    const float mid[3] = {x, (box.lo[1] + box.hi[1]) * 0.5f, z};
                    float n[3], nl = 0.0f;
                    for (int j = 0; j < 3; j++) n[j] = at[j] - mid[j] - ahead[j] / al * size * 0.4f, nl += n[j] * n[j];
                    for (int j = 0; j < 3; j++) normal[j] = n[j] / std::max(std::sqrt(nl), 1e-6f);
                    continue;
                }
                for (int j = 0; j < 3; j++) normal[j] = lit[j] / ll;
            }
            sprites.push_back(p);
        }
    }
}

// What glows, from one frame to the next: a light goes where its thing goes,
// comes and goes in a few frames, and changes its colour and strength
// slowly. The capture finds the lights anew in every frame, from what is
// drawn (a flame is many pieces that come and go).
struct GlowTrack {
    pt::Glow glow;
    float way[3] = {};
    float level = 0.0f;
    bool seen = false;
};
void follow_glows(const pt::Frame& f, std::vector<GlowTrack>& tracks, Scene& scene) {
    constexpr float kFar = 220.0f, kJump = 30.0f, kEase = 0.3f;
    for (GlowTrack& t : tracks) t.seen = false;
    for (const pt::Glow& g : f.glows) {
        GlowTrack* found = nullptr;
        float best = kFar * kFar;
        for (GlowTrack& t : tracks) {
            if (t.seen) continue;
            float d2 = 0.0f, dot = 0.0f, a = 0.0f, b = 0.0f;
            for (int k = 0; k < 3; k++) {
                const float d = g.pos[k] - t.glow.pos[k] - t.way[k];
                d2 += d * d;
                dot += g.color[k] * t.glow.color[k], a += g.color[k] * g.color[k], b += t.glow.color[k] * t.glow.color[k];
            }
            if (d2 < best && dot > 0.85f * std::sqrt(a * b)) best = d2, found = &t;
        }
        if (found == nullptr) {
            if (tracks.size() >= pt::kMostGlows) continue;
            tracks.push_back({g, {}, 0.3f, true});
            continue;
        }
        GlowTrack& t = *found;
        const bool jump = best > kJump * kJump;  // (other pieces of it are drawn, not the same moved)
        for (int k = 0; k < 3; k++) {
            const float to = jump ? t.glow.pos[k] + t.way[k] * 0.5f + (g.pos[k] - t.glow.pos[k] - t.way[k] * 0.5f) * kEase : g.pos[k];
            t.way[k] = to - t.glow.pos[k];
            t.glow.pos[k] = to;
            t.glow.color[k] += (g.color[k] - t.glow.color[k]) * kEase;
        }
        t.glow.body += (g.body - t.glow.body) * kEase;
        t.glow.reach += (g.reach - t.glow.reach) * kEase;
        t.level += (1.0f - t.level) * 0.35f;
        t.seen = true;
    }
    for (GlowTrack& t : tracks) {
        if (t.seen) continue;
        t.level *= 0.7f;
        for (float& w : t.way) w = 0.0f;
    }
    std::erase_if(tracks, [](const GlowTrack& t) { return t.level < 0.05f; });
    for (const GlowTrack& t : tracks) {
        scene.glows.push_back(t.glow);
        for (float& c : scene.glows.back().color) c *= t.level;
        scene.glow_ways.insert(scene.glow_ways.end(), t.way, t.way + 3);
    }
}

std::shared_ptr<Scene> prepare(std::shared_ptr<const pt::Frame> frame, SunAim& aim, std::vector<GlowTrack>& tracks) {
    const Clock::time_point start = Clock::now();
    auto scene = std::make_shared<Scene>();
    scene->frame = frame;
    const pt::Frame& f = *frame;
    const uint32_t nv = uint32_t(f.vertices.size());
    const uint32_t nm = uint32_t(f.materials.size());
    const uint32_t nt = uint32_t(f.textures.size());

    // Textures, then materials (a texture index is checked against them).
    std::vector<bool> tex_ok(nt, false);
    for (uint32_t i = 0; i < nt; i++) {
        const pt::Texture& t = f.textures[i];
        const uint32_t offset = uint32_t(scene->texels.size());
        uint32_t w = t.width, h = t.height;
        if (w == 0 || h == 0 || t.rgba.size() < size_t(w) * h) {
            w = h = 1;
            scene->texels.push_back(0xFFFFFFFFu);
        } else {
            tex_ok[i] = true;
            scene->texels.insert(scene->texels.end(), t.rgba.begin(), t.rgba.begin() + size_t(w) * h);
        }
        scene->tex_info.insert(scene->tex_info.end(),
                               {offset, w | (h << 16), uint32_t(t.wrap_s) | (uint32_t(t.wrap_t) << 8), 0u});
    }
    std::vector<uint32_t> mat_word(nm, 0);
    for (uint32_t i = 0; i < nm; i++) {
        const pt::Material& m = f.materials[i];
        const bool textured = m.texture >= 0 && uint32_t(m.texture) < nt && tex_ok[m.texture];
        uint32_t alpha_ref, emission;
        std::memcpy(&alpha_ref, &m.alpha_ref, 4);
        std::memcpy(&emission, &m.emission, 4);
        scene->materials.insert(scene->materials.end(), {textured ? uint32_t(m.texture) : 0xFFFFFFFFu, m.flags, alpha_ref,
                                                         m.color, m.shade, m.fog, emission, m.emission_color});
        mat_word[i] = i | ((m.flags & pt::kCutout) ? kTriCutout : 0u) | ((m.flags & (pt::kNoShadow | pt::kCloud)) ? kTriNoShadow : 0u) |
                      ((m.flags & pt::kTwoSided) ? kTriTwoSided : 0u);
    }
    if (nm == 0) {
        scene->materials.insert(scene->materials.end(), {0xFFFFFFFFu, 0u, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u});
    }

    std::vector<float> normals(size_t(nv) * 3);
    for (uint32_t i = 0; i < nv; i++) std::memcpy(&normals[size_t(i) * 3], f.vertices[i].normal, sizeof(f.vertices[i].normal));
    round_normals(f, normals);
    std::vector<Sprite> sprites;
    find_sprites(f, aim, normals, sprites);

    scene->verts.resize(size_t(nv) * 12);
    std::vector<bool> moved(nv, false);
    for (uint32_t i = 0; i < nv; i++) {
        const pt::Vertex& v = f.vertices[i];
        float* d = &scene->verts[size_t(i) * 12];
        float color;
        std::memcpy(&color, &v.color, 4);
        std::memcpy(d, &normals[size_t(i) * 3], 3 * sizeof(float));
        d[3] = color;
        d[4] = v.uv[0];
        d[5] = v.uv[1];
        d[6] = d[7] = 0.0f;
        bool finite = true;
        for (int k = 0; k < 3; k++) {
            finite = finite && std::isfinite(v.prev[k]);
        }
        for (int k = 0; k < 3; k++) {
            d[8 + k] = 0.0f;
            moved[i] = moved[i] || (finite && std::fabs(v.prev[k] - v.pos[k]) > 1e-3f * (1.0f + std::fabs(v.pos[k])));
        }
        for (int k = 0; k < 3 && moved[i]; k++) d[8 + k] = v.pos[k] - v.prev[k];
        d[11] = 0.0f;
    }
    // A box around where a corner is and where it was: a picture in between
    // shows it on the way.
    auto grow_way = [&](Box& box, const float* at, uint32_t vertex) {
        const float* way = &scene->verts[size_t(vertex) * 12 + 8];
        const float was[3] = {at[0] - way[0], at[1] - way[1], at[2] - way[2]};
        box.grow(at);
        box.grow(was);
    };

    // Triangles worth tracing: valid indices, finite, with an area.
    std::vector<uint32_t> refs;
    Box near_box;  // (the far side aside)
    std::vector<Box> boxes(f.triangles.size() + sprites.size());
    std::vector<float> centres(boxes.size() * 3);
    refs.reserve(boxes.size());
    std::vector<float> sprite_of(f.triangles.size(), 0.0f);  // a sprite's: its size
    for (uint32_t i = 0; i < f.triangles.size(); i++) {
        const pt::Triangle& t = f.triangles[i];
        if (t.v[0] >= nv || t.v[1] >= nv || t.v[2] >= nv || (nm != 0 && t.material >= nm)) {
            continue;
        }
        const float* a = f.vertices[t.v[0]].pos;
        const float* b = f.vertices[t.v[1]].pos;
        const float* c = f.vertices[t.v[2]].pos;
        bool finite = true;
        for (int k = 0; k < 3; k++) {
            finite = finite && std::isfinite(a[k]) && std::isfinite(b[k]) && std::isfinite(c[k]);
        }
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        if (!finite || n[0] * n[0] + n[1] * n[1] + n[2] * n[2] <= 0.0f) {
            continue;
        }
        grow_way(boxes[i], a, t.v[0]);
        grow_way(boxes[i], b, t.v[1]);
        grow_way(boxes[i], c, t.v[2]);
        for (int k = 0; k < 3; k++) {
            centres[i * 3 + k] = (a[k] + b[k] + c[k]) * (1.0f / 3.0f);
        }
        if (t.place != pt::Place::Far && t.place != pt::Place::Water) near_box.grow(boxes[i]);
        refs.push_back(i);
    }
    // The sprites once more, turned to the sun: what casts their shadows.
    for (uint32_t i = 0; i < sprites.size(); i++) {
        const uint32_t id = uint32_t(f.triangles.size()) + i;
        const Sprite& s = sprites[i];
        sprite_of[s.triangle] = s.size;
        for (int c = 0; c < 3; c++) {
            grow_way(boxes[id], s.at[c], f.triangles[s.triangle].v[c]);
            for (int k = 0; k < 3; k++) centres[id * 3 + k] += s.at[c][k] * (1.0f / 3.0f);
        }
        refs.push_back(id);
    }

    std::vector<BuildNode> nodes;
    if (!refs.empty()) {
        build_bvh(refs, boxes, centres, nodes);
    }

    auto as_float = [](uint32_t u) {
        float v;
        std::memcpy(&v, &u, 4);
        return v;
    };
    // Triangles in BVH order.
    scene->tris.resize(refs.size() * 12);
    scene->tri_info.resize(refs.size() * 4);
    for (size_t i = 0; i < refs.size(); i++) {
        const Sprite* sprite = refs[i] >= f.triangles.size() ? &sprites[refs[i] - f.triangles.size()] : nullptr;
        const uint32_t number = sprite != nullptr ? sprite->triangle : refs[i];
        const pt::Triangle& t = f.triangles[number];
        const float* a = sprite != nullptr ? sprite->at[0] : f.vertices[t.v[0]].pos;
        const float* b = sprite != nullptr ? sprite->at[1] : f.vertices[t.v[1]].pos;
        const float* c = sprite != nullptr ? sprite->at[2] : f.vertices[t.v[2]].pos;
        uint32_t word = (nm != 0 ? mat_word[t.material] : 0u) | (t.place != pt::Place::Scene ? kTriBehind : 0u) | (t.place == pt::Place::Far ? kTriFar : t.place == pt::Place::Water ? kTriWater : 0u) |
                        ((moved[t.v[0]] || moved[t.v[1]] || moved[t.v[2]]) ? kTriMoving : 0u);
        if (sprite != nullptr) {
            word |= kTriShadowOnly;
        } else if (sprite_of[number] > 0.0f) {
            word |= kTriNoShadow;
        }
        float wf;
        std::memcpy(&wf, &word, 4);
        float* d = &scene->tris[i * 12];
        d[0] = a[0], d[1] = a[1], d[2] = a[2], d[3] = wf;
        d[4] = b[0] - a[0], d[5] = b[1] - a[1], d[6] = b[2] - a[2], d[7] = as_float(number);  // drawing order
        d[8] = c[0] - a[0], d[9] = c[1] - a[1], d[10] = c[2] - a[2];
        d[11] = sprite == nullptr ? sprite_of[number] : 0.0f;
        uint32_t* info = &scene->tri_info[i * 4];
        info[0] = t.v[0], info[1] = t.v[1], info[2] = t.v[2], info[3] = word;
        if ((word & kTriMoving) != 0) scene->moving.push_back(uint32_t(i));
    }

    // Two-wide GPU nodes: each interior node holds both children's boxes.
    if (!nodes.empty()) {
        std::vector<int> gpu_index(nodes.size(), -1);
        std::vector<int> order;
        for (size_t i = 0; i < nodes.size(); i++) {
            if (nodes[i].left >= 0 || i == 0) {
                gpu_index[i] = int(order.size());
                order.push_back(int(i));
            }
        }
        scene->nodes.resize(order.size() * 16);
        for (size_t g = 0; g < order.size(); g++) {
            const BuildNode& n = nodes[order[g]];
            float* d = &scene->nodes[g * 16];
            auto put = [&](float* out, const BuildNode* child) {
                if (child == nullptr) {  // nothing: a box no ray enters
                    out[0] = out[1] = out[2] = 1e30f;
                    out[4] = out[5] = out[6] = -1e30f;
                    out[3] = as_float(0);
                    out[7] = as_float(0);
                    return;
                }
                for (int k = 0; k < 3; k++) {
                    out[k] = child->box.lo[k];
                    out[4 + k] = child->box.hi[k];
                }
                const bool leaf = child->left < 0;
                out[3] = as_float(leaf ? child->first : uint32_t(gpu_index[child - nodes.data()]));
                out[7] = as_float(leaf ? child->count : 0u);
            };
            if (n.left < 0) {  // the root is a leaf
                put(d, &n);
                put(d + 8, nullptr);
            } else {
                put(d, &nodes[n.left]);
                put(d + 8, &nodes[n.right]);
            }
        }
        const Box& root = near_box.lo[0] <= near_box.hi[0] ? near_box : nodes[0].box;
        scene->extent = std::max({root.hi[0] - root.lo[0], root.hi[1] - root.lo[1], root.hi[2] - root.lo[2], 1e-3f});
    }

    aim_sun(*scene, aim);
    follow_glows(f, tracks, *scene);
    scene->build_ms = ms_since(start);
    return scene;
}

// Builds each frame publish() hands over (about a millisecond each), and says so (`built`).
class Builder {
public:
    void start(std::function<void()> built) {
        if (thread_.joinable()) {
            return;
        }
        built_ = std::move(built);
        stop_ = false;
        thread_ = std::thread([this] { loop(); });
    }

    void stop() {
        {
            std::lock_guard lock(pt::g_frame_mutex);
            stop_ = true;
        }
        pt::g_frame_cv.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
        std::lock_guard lock(mutex_);
        done_.clear();
    }

    // The scene of frame `number`, or null.
    std::shared_ptr<Scene> get(uint64_t number) {
        std::lock_guard lock(mutex_);
        for (const auto& s : done_) {
            if (s->frame->number == number) {
                return s;
            }
        }
        return nullptr;
    }
    uint64_t newest() {
        std::lock_guard lock(mutex_);
        return done_.empty() ? 0 : done_.back()->frame->number;
    }

private:
    void loop() {
        uint64_t built = 0;
        for (;;) {
            std::vector<std::shared_ptr<const pt::Frame>> todo;
            {
                std::unique_lock lock(pt::g_frame_mutex);
                pt::g_frame_cv.wait(lock, [&] {
                    return stop_ || (pt::g_frames[0] != nullptr && pt::g_frames[0]->number > built);
                });
                if (stop_) {
                    return;
                }
                for (int i = pt::kFrameHistory - 1; i >= 0; i--) {  // oldest first: any may be shown
                    if (pt::g_frames[i] != nullptr && pt::g_frames[i]->number > built) {
                        todo.push_back(pt::g_frames[i]);
                    }
                }
            }
            for (const auto& f : todo) {
                if (f->number <= built) {
                    continue;
                }
                if (!pt::enabled()) {  // (captured for the bloom alone)
                    built = f->number;
                    continue;
                }
                std::shared_ptr<Scene> s = prepare(f, aim_, tracks_);
                built = f->number;
                {
                    std::lock_guard lock(mutex_);
                    done_.push_back(std::move(s));
                    while (done_.size() > size_t(pt::kFrameHistory)) {
                        done_.pop_front();
                    }
                }
                built_();
            }
        }
    }

    std::thread thread_;
    bool stop_ = false;  // under pt::g_frame_mutex
    std::mutex mutex_;
    std::deque<std::shared_ptr<Scene>> done_;
    std::function<void()> built_;
    SunAim aim_;  // (the thread's)
    std::vector<GlowTrack> tracks_;
};

// ------------------------------------------------------------------ GPU

// Must match PathTraceCommon.hlsli's Params.
struct Params {
    float world_from_clip[16];
    float clip_from_world[16];
    float prev_clip_from_world[16];
    float sun_dir[4];
    float sun_color[4];
    float sky_color[4];
    float ambient[4];
    float bounce_light[4];
    float picture[4];
    float viewport[4];
    float game_from_pixel[4];
    float tuning[4];
    float tuning2[4];
    uint32_t size[4];
    uint32_t counts[4];
    uint32_t debug[4];
    float compose[4];
    float colour[4];
};

// Must match PathTraceLightPS.hlsl's LightCB.
struct LightParams {
    float world_from_target[16];
    float pixel_from_world[2][3][4];
    float world_from_pixel[2][4][4];
    uint32_t sizes[4];
    float times[4];
    float widths[4];
    float target[4];
    float look[4];
    float room[4];
};

// Must match PathTraceFarVS.hlsl's FarCB.
struct FarParams {
    float screen[4];
    float place[4];
};

struct Buffer {
    std::unique_ptr<plume::RenderBuffer> buffer;
    uint64_t size = 0;
};

// Quality steps, highest first: part of the 3D area's size, bounce shadow rays.
struct Level {
    float scale;
    bool bounce_shadow;
};
constexpr Level kLevels[] = {{0.66f, true}, {0.5f, true}, {0.4f, true}, {0.33f, false}};
constexpr int kLevelCount = int(sizeof(kLevels) / sizeof(kLevels[0]));
constexpr int kStartLevel = 1;
constexpr uint32_t kMaxPixels = 1280 * 720;

enum Query { kQueryStart, kQueryUpload, kQueryTrace, kQueryTemporal, kQueryFilter, kQueryCount };

// The game's 3D area in the picture RT64 draws, in its pixels, and how those
// map back to the game's framebuffer.
struct Mapping {
    float rect[4];     // x, y, width, height
    float to_game[4];  // x = [0] + [2] * px, y = [1] + [3] * py
};

// The picture RT64 draws (picture_tap.hpp).
struct Target {
    float width = 0.0f, height = 0.0f;   // in its pixels
    float scale_x = 1.0f, scale_y = 1.0f;  // its pixels to one of the game's
    float game_width = 320.0f;
    float shown_height = 0.0f;           // the window's
};

// A scene on the GPU: the same for every picture of its frame.
struct SceneGpu {
    std::shared_ptr<Scene> scene;
    Buffer nodes, tri_info, verts, materials, tex_info, texels;
};

// The light traced for one moment. Times count the game's frames: frame 7's
// place is 7.0, a picture halfway from frame 6 to it is 6.5.
struct Result {
    bool ready = false;
    double time = 0.0;
    std::shared_ptr<SceneGpu> gpu;
    Buffer tris, glows, output;  // the triangles and lights where they are then
    std::unique_ptr<plume::RenderDescriptorSet> set;
    Params params = {};
    Mapping map = {};
};
constexpr int kResults = 6;
static_assert(sizeof(pt::Glow) == 32);  // (two of the shader's float4)

struct Gpu {
    RT64::Application* app = nullptr;
    plume::RenderDevice* device = nullptr;
    bool vulkan = false;
    std::unique_ptr<RT64::RenderWorker> worker;
    std::unique_ptr<plume::RenderQueryPool> queries;

    plume::RenderDescriptorSetBuilder set_builder;
    std::unique_ptr<plume::RenderPipelineLayout> layout;
    std::unique_ptr<plume::RenderPipeline> trace, temporal, filter;

    // The last pass, in RT64's own list (its workload thread).
    plume::RenderDescriptorSetBuilder light_builder;
    std::unique_ptr<plume::RenderPipelineLayout> light_layout;
    std::unique_ptr<plume::RenderDescriptorSet> light_sets[2];  // the scene's, and Picture::again's
    std::unique_ptr<plume::RenderPipeline> light, light_whole;  // for the targets RT64 has now
    std::unique_ptr<plume::RenderTexture> picture;  // before it is lit
    std::unique_ptr<plume::RenderTextureView> picture_view;
    uint32_t picture_width = 0, picture_height = 0;
    // The depth of a level's far side, drawn without any (Frame::far_side).
    plume::RenderDescriptorSetBuilder far_builder;
    std::unique_ptr<plume::RenderPipelineLayout> far_layout;
    std::unique_ptr<plume::RenderDescriptorSet> far_set;
    std::unique_ptr<plume::RenderPipeline> far_pipeline;
    std::unique_ptr<plume::RenderTexture> far_depth;
    std::unique_ptr<plume::RenderTextureView> far_view;
    std::unique_ptr<plume::RenderFramebuffer> far_target;
    uint32_t far_width = 0, far_height = 0;
    bool far_readable = false;
    plume::RenderFormat light_format = plume::RenderFormat::UNKNOWN;
    uint32_t light_samples = 0;
    std::unique_ptr<plume::RenderBuffer> light_params[2];  // upload heap
    std::unique_ptr<plume::RenderQueryPool> light_queries;
    bool light_timed = false;

    // The tracer's own (tracer thread).
    Buffer upload;
    std::unique_ptr<plume::RenderBuffer> params;  // upload heap
    Buffer gbuffer, noisy, history, filtered, aux;  // per pixel
    std::vector<std::shared_ptr<SceneGpu>> scenes;
    std::vector<float> tris;
    uint32_t width = 0, height = 0;
    uint64_t frame_index = 0;
    uint32_t parity = 0;
    bool history_valid = false;
    float prev_clip_from_world[16] = {};
    double prev_time = 0.0;

    Builder builder;
    std::thread tracer;

    // What the two threads share.
    std::mutex mutex;
    std::condition_variable wake;   // the tracer: something to do
    std::condition_variable traced;  // the present thread: a result is ready
    bool stop = false;
    Result results[kResults];
    int showing[2] = {-1, -1};  // the results the last picture reads
    double now = -1.0;    // the time of the picture drawn last (-1: none)
    double exact = -1.0;  // a time the drawing thread waits for
    int per_frame = 2;    // how many moments of a game frame are traced
    int pictures = 1;     // how many pictures RT64 draws of one
    double game_ms = 33.3;  // from one game frame to the next
    bool forget = false;  // start the history anew
    Target target;

    // The drawing thread's.
    uint64_t drawn = 0;   // the game frame drawn last
    Clock::time_point drawn_at = Clock::now();  // and when its first picture was begun
    float first_weight = 0.0f;
    float weight_before = 0.0f;           // the last picture's
    Clock::time_point begun_at = Clock::now();  // and when it was
    double picture_ms = 0.0;              // how long RT64 takes for one
    double light_ms = 0.0;                // after a frame's first picture is begun, its first light is there (shared)
    struct Place {
        uint64_t a = 0, b = 0;
        bool same = false;
    } places[8];                          // same_place()'s last answers
    size_t next_place = 0;
    bool wait = false;  // HALBERD_PT_WAIT

    int level = kStartLevel;
    float fixed_scale = 0.0f;  // HALBERD_PT_SCALE
    double budget_ms = 3.0;
    double gpu_window[32] = {};
    int gpu_samples = 0;
    int calm_frames = 0;

    bool stats = false, log = false;  // HALBERD_PT_STATS, _LOG
    uint32_t debug_view = 0;
    // The look, after the legacy RT64's sunny levels (a sun, the sky's light,
    // one bounce, in the picture's own units), with little light that comes
    // from nowhere: a shadow has the light of the sky and of what is around
    // it, in their colours, a little deeper than they are. A curve for
    // contrast, and brightening is eased.
    float sun = 0.86f, sun_radius = 5.0f, ambient = 0.06f, eye = 0.08f, sky = 0.3f, bounce = 0.9f,
          bounce_ambient = 0.35f, tint = 0.8f, sky_tint = 1.15f, exposure = 1.0f, curve = 1.35f, highlights = 0.8f,
          factor_floor = 0.0f,
          max_factor = 2.0f, sky_chroma = 0.45f, sky_length = 0.35f, bounce_hue = 0.9f, sunlit = 0.96f, most_sun = 1.8f, glow = 1.0f, glow_own = 1.2f;
    double stat_ms[kQueryCount] = {};
    double stat_build = 0.0, stat_wall = 0.0, stat_wait = 0.0, stat_off = 0.0, stat_worst = 0.0, stat_longest = 0.0, stat_light = 0.0;
    int stat_traced = 0, stat_shown = 0, stat_missed = 0, stat_waited = 0, stat_between = 0, stat_timed = 0;
};

Gpu* g_gpu = nullptr;
bool g_failed = false;

// HALBERD_PT_STATS: says once why a picture is left unlit.
void skipped(Gpu& g, const char* why) {
    g.stat_missed++;
    if (g.log) fprintf(stdout, "pt: a picture left as it is: %s\n", why);
    static const char* last = nullptr;
    if (g.stats && why != last) {
        last = why;
        fprintf(stdout, "[halberd] path tracing: a picture left as it is: %s\n", why);
        fflush(stdout);
    }
}

double env_number(const char* name, double fallback) {
    const char* v = std::getenv(name);
    return (v != nullptr && *v != '\0') ? std::atof(v) : fallback;
}

bool create_pipelines(Gpu& g) {
    plume::RenderDevice* device = g.device;
    const plume::RenderShaderFormat format = g.app->renderInterface->getCapabilities().shaderFormat;

    plume::RenderDescriptorSetBuilder& b = g.set_builder;
    b.begin();
    b.addConstantBuffer(1);
    for (uint32_t i = 2; i <= 8; i++) {
        b.addStructuredBuffer(i);
    }
    for (uint32_t i = 9; i <= 14; i++) {
        b.addReadWriteStructuredBuffer(i);
    }
    b.addStructuredBuffer(15);
    b.end();

    plume::RenderPipelineLayoutBuilder lb;
    lb.begin();
    lb.addPushConstant(0, 0, sizeof(uint32_t) * 4, plume::RenderShaderStageFlag::COMPUTE);
    lb.addDescriptorSet(b);
    lb.end();
    g.layout = lb.create(device);

    auto compute = [&](std::unique_ptr<plume::RenderShader> shader) -> std::unique_ptr<plume::RenderPipeline> {
        if (shader == nullptr) {
            return nullptr;
        }
        return device->createComputePipeline(plume::RenderComputePipelineDesc(g.layout.get(), shader.get(), 8, 8, 1));
    };
    g.trace = compute(PT_SHADER(device, format, PathTraceTraceCS, "CSMain"));
    g.temporal = compute(PT_SHADER(device, format, PathTraceTemporalCS, "CSMain"));
    g.filter = compute(PT_SHADER(device, format, PathTraceFilterCS, "CSMain"));

    for (Result& r : g.results) {
        r.set = b.create(device);
    }

    plume::RenderDescriptorSetBuilder& lsb = g.light_builder;
    lsb.begin();
    lsb.addConstantBuffer(1);
    lsb.addStructuredBuffer(2);
    lsb.addStructuredBuffer(3);
    lsb.addTexture(4);
    lsb.addTexture(5);
    lsb.addTexture(6);
    lsb.end();
    for (auto& set : g.light_sets) set = lsb.create(device);
    lb.begin();
    lb.addDescriptorSet(lsb);
    lb.end();
    g.light_layout = lb.create(device);

    g.far_builder.begin();
    g.far_builder.addStructuredBuffer(1);
    g.far_builder.end();
    g.far_set = g.far_builder.create(device);
    lb.begin();
    lb.addPushConstant(0, 0, sizeof(FarParams), plume::RenderShaderStageFlag::VERTEX);
    lb.addDescriptorSet(g.far_builder);
    lb.end();
    g.far_layout = lb.create(device);
    const std::unique_ptr<plume::RenderShader> far_vs = PT_SHADER(device, format, PathTraceFarVS, "VSMain");
    const std::unique_ptr<plume::RenderShader> far_ps = PT_SHADER(device, format, PathTraceFarPS, "PSMain");
    if (far_vs == nullptr || far_ps == nullptr) return false;
    plume::RenderGraphicsPipelineDesc far_side;
    far_side.pipelineLayout = g.far_layout.get();
    far_side.vertexShader = far_vs.get();
    far_side.pixelShader = far_ps.get();
    far_side.renderTargetFormat[0] = plume::RenderFormat::R32_FLOAT;
    far_side.renderTargetCount = 1;
    g.far_pipeline = device->createGraphicsPipeline(far_side);
    return g.trace && g.temporal && g.filter && g.light_layout && g.far_pipeline;
}

// The last pass's pipelines, for the kind of target RT64 draws into.
bool light_pipelines(Gpu& g, plume::RenderFormat format, const plume::RenderMultisampling& samples) {
    if (g.light != nullptr && format == g.light_format && samples.sampleCount == g.light_samples) return true;
    plume::RenderDevice* device = g.device;
    const plume::RenderShaderFormat shader_format = g.app->renderInterface->getCapabilities().shaderFormat;
    std::unique_ptr<plume::RenderShader> vs = PT_SHADER(device, shader_format, PathTraceLightVS, "VSMain");
    std::unique_ptr<plume::RenderShader> ps = samples.sampleCount > 1 ? PT_SHADER(device, shader_format, PathTraceLightMSPS, "PSMain")
                                                                      : PT_SHADER(device, shader_format, PathTraceLightPS, "PSMain");
    // (Several samples: only an outline's pixels are lit sample by sample.)
    std::unique_ptr<plume::RenderShader> whole = samples.sampleCount > 1 ? PT_SHADER(device, shader_format, PathTraceLightWholePS, "PSMain") : nullptr;
    if (vs == nullptr || ps == nullptr || (samples.sampleCount > 1 && whole == nullptr)) return false;
    auto graphics = [&](plume::RenderShader* pixel) {
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = g.light_layout.get();
        desc.vertexShader = vs.get();
        desc.pixelShader = pixel;
        desc.renderTargetFormat[0] = format;
        desc.renderTargetCount = 1;
        desc.multisampling = samples;
        // (Everywhere: the far side has the far plane's depth, where the triangle is.)
        desc.depthTargetFormat = RT64::RenderTarget::depthBufferFormat();
        desc.depthEnabled = true;
        desc.depthFunction = plume::RenderComparisonFunction::GREATER_EQUAL;
        plume::RenderBlendDesc& blend = desc.renderTargetBlend[0];
        blend.blendEnabled = true;
        blend.srcBlend = plume::RenderBlend::ONE;
        blend.dstBlend = plume::RenderBlend::ZERO;
        blend.blendOp = plume::RenderBlendOperation::ADD;
        blend.srcBlendAlpha = plume::RenderBlend::ZERO;
        blend.dstBlendAlpha = plume::RenderBlend::ONE;
        blend.blendOpAlpha = plume::RenderBlendOperation::ADD;
        return device->createGraphicsPipeline(desc);
    };
    g.light = graphics(ps.get());
    g.light_whole = whole != nullptr ? graphics(whole.get()) : nullptr;
    g.picture = nullptr;
    g.light_format = format;
    g.light_samples = samples.sampleCount;
    return g.light && (whole == nullptr || g.light_whole);
}

void trace_loop(Gpu& g);

bool init(RT64::Application* app) {
    auto g = std::make_unique<Gpu>();
    g->app = app;
    g->device = app->device.get();
    g->vulkan = app->chosenGraphicsAPI == RT64::UserConfiguration::GraphicsAPI::Vulkan;
    // A compute queue: the GPU traces beside RT64's drawing.
    g->worker = std::make_unique<RT64::RenderWorker>(g->device, "HALBERD path tracing", plume::RenderCommandListType::COMPUTE);
    g->queries = g->device->createQueryPool(kQueryCount);
    g->light_queries = g->device->createQueryPool(2);
    g->params = g->device->createBuffer(plume::RenderBufferDesc::UploadBuffer(sizeof(Params), plume::RenderBufferFlag::CONSTANT));
    for (auto& buffer : g->light_params) buffer = g->device->createBuffer(plume::RenderBufferDesc::UploadBuffer(sizeof(LightParams), plume::RenderBufferFlag::CONSTANT));
    if (!create_pipelines(*g)) {
        fprintf(stderr, "[halberd] path tracing: could not create the shaders' pipelines; off\n");
        return false;
    }
    g->stats = env_number("HALBERD_PT_STATS", 0) != 0;
    g->log = env_number("HALBERD_PT_LOG", 0) != 0;
    g->debug_view = uint32_t(std::clamp(env_number("HALBERD_PT_DEBUG", 0), 0.0, 13.0));
    g->fixed_scale = float(std::clamp(env_number("HALBERD_PT_SCALE", 0), 0.0, 1.0));
    g->wait = env_number("HALBERD_PT_WAIT", 0) != 0;
    g_gpu = g.release();
    g_gpu->builder.start([] { g_gpu->wake.notify_all(); });
    g_gpu->tracer = std::thread([] { trace_loop(*g_gpu); });
    fprintf(stdout, "[halberd] path tracing: on (%s)\n", g_gpu->vulkan ? "Vulkan" : "D3D12/Metal");
    fflush(stdout);
    return true;
}

// (Re)creates `b` with room for `size` bytes; true when it was recreated.
bool ensure(Gpu& g, Buffer& b, uint64_t size, plume::RenderBufferDesc (*make)(uint64_t, plume::RenderBufferFlags),
            plume::RenderBufferFlags flags) {
    size = std::max<uint64_t>(size, 256);
    if (b.buffer != nullptr && b.size >= size) {
        return false;
    }
    b.size = (size * 3 / 2 + 255) & ~uint64_t(255);
    b.buffer = g.device->createBuffer(make(b.size, flags));
    return true;
}

struct Part {
    Buffer* dst;
    const void* data;
    uint64_t size;
};

// Records copies into the worker's list.
void record_upload(Gpu& g, const std::vector<Part>& parts) {
    uint64_t total = 0;
    for (const Part& p : parts) {
        ensure(g, *p.dst, p.size, plume::RenderBufferDesc::DefaultBuffer, plume::RenderBufferFlag::STORAGE);
        total += (p.size + 255) & ~uint64_t(255);
    }
    if (g.upload.buffer == nullptr || g.upload.size < total) {
        g.upload.size = std::max<uint64_t>(total * 3 / 2, 65536);
        g.upload.buffer = g.device->createBuffer(plume::RenderBufferDesc::UploadBuffer(g.upload.size));
    }
    uint8_t* mapped = static_cast<uint8_t*>(g.upload.buffer->map());
    uint64_t offset = 0;
    std::vector<plume::RenderBufferBarrier> before, after;
    for (const Part& p : parts) {
        if (p.size != 0) {
            std::memcpy(mapped + offset, p.data, p.size);
            before.emplace_back(p.dst->buffer.get(), plume::RenderBufferAccess::WRITE);
            after.emplace_back(p.dst->buffer.get(), plume::RenderBufferAccess::READ);
        }
        offset += (p.size + 255) & ~uint64_t(255);
    }
    const plume::RenderRange written(0, offset);
    g.upload.buffer->unmap(0, &written);
    plume::RenderCommandList* list = g.worker->commandList.get();
    list->barriers(plume::RenderBarrierStage::COPY, before);
    offset = 0;
    for (const Part& p : parts) {
        if (p.size != 0) {
            list->copyBufferRegion(plume::RenderBufferReference(p.dst->buffer.get()),
                                   plume::RenderBufferReference(g.upload.buffer.get(), offset), p.size);
        }
        offset += (p.size + 255) & ~uint64_t(255);
    }
    list->barriers(plume::RenderBarrierStage::COMPUTE, after);
}

// The scene's own buffers: made already, or ones no result reads any more.
std::shared_ptr<SceneGpu> scene_on_gpu(Gpu& g, const std::shared_ptr<Scene>& scene, bool& fresh) {
    fresh = false;
    for (const auto& s : g.scenes) {
        if (s->scene == scene) {
            return s;
        }
    }
    fresh = true;
    for (const auto& s : g.scenes) {
        if (s.use_count() == 1) {
            s->scene = scene;
            return s;
        }
    }
    g.scenes.push_back(std::make_shared<SceneGpu>());
    g.scenes.back()->scene = scene;
    return g.scenes.back();
}

void bind(Gpu& g, Result& r) {
    auto structured = [&](plume::RenderDescriptorSet* set, uint32_t index, const Buffer& b, uint32_t stride) {
        const plume::RenderBufferStructuredView view(stride);
        set->setBuffer(index, b.buffer.get(), b.size, &view);
    };
    const SceneGpu& s = *r.gpu;
    plume::RenderDescriptorSet* set = r.set.get();
    set->setBuffer(0, g.params.get(), sizeof(Params));
    structured(set, 1, s.nodes, 16);
    structured(set, 2, r.tris, 16);
    structured(set, 3, s.tri_info, 16);
    structured(set, 4, s.verts, 16);
    structured(set, 5, s.materials, 16);
    structured(set, 6, s.tex_info, 16);
    structured(set, 7, s.texels, 4);
    structured(set, 8, g.gbuffer, 16);
    structured(set, 9, g.noisy, 16);
    structured(set, 10, g.history, 16);
    structured(set, 11, g.filtered, 16);
    structured(set, 12, r.output, 16);
    structured(set, 13, g.aux, 16);
    structured(set, 14, r.glows, 16);
}

bool compute_mapping(const Target& t, const pt::Frame& f, Mapping& m) {
    const float sx = std::fabs(f.viewport[0]), sy = std::fabs(f.viewport[1]);
    const float tx = f.viewport[2], ty = f.viewport[3];
    if (sx <= 0.0f || sy <= 0.0f || t.width <= 0.0f || t.height <= 0.0f || t.scale_x <= 0.0f || t.scale_y <= 0.0f) {
        return false;
    }
    // "expand": a projection whose viewport spans the picture's width is
    // widened (RT64's projection processor); anything else keeps its 4:3 place.
    const float widening = t.scale_x / t.scale_y;
    const bool widened = widening > 1.001f && tx - sx <= 12.0f && tx + sx >= t.game_width - 12.0f && sx > sy;
    const float centre = widened ? tx : t.game_width * 0.5f;
    m.to_game[2] = m.to_game[3] = 1.0f / t.scale_y;
    m.to_game[0] = centre - centre * widening;
    m.to_game[1] = 0.0f;
    // RT64 draws triangles half a pixel of its picture to the right and down
    // (halfPixelOffset, rt64_framebuffer_renderer.cpp).
    m.to_game[0] -= m.to_game[2] * 0.5f;
    m.to_game[1] -= m.to_game[3] * 0.5f;
    // The viewport's area, cut by the picture.
    const float span = widened ? sx * widening : sx;
    const float x0 = std::floor(std::max((tx - span - m.to_game[0]) / m.to_game[2], 0.0f));
    const float x1 = std::ceil(std::min((tx + span - m.to_game[0]) / m.to_game[2], t.width));
    const float y0 = std::floor(std::max((ty - sy - m.to_game[1]) / m.to_game[3], 0.0f));
    const float y1 = std::ceil(std::min((ty + sy - m.to_game[1]) / m.to_game[3], t.height));
    if (x1 - x0 < 8.0f || y1 - y0 < 8.0f) {
        return false;
    }
    m.rect[0] = x0, m.rect[1] = y0, m.rect[2] = x1 - x0, m.rect[3] = y1 - y0;
    return true;
}

// The GPU time of the traces (timestamps of our own passes only), against
// the budget: a step down when the median of 32 is over it by a quarter (a
// median: one that waited on RT64's own work counts once), a step up after
// 480 under 45% of it. Each step is logged.
void step_quality(Gpu& g, double gpu_ms, double budget_ms) {
    if (g.fixed_scale > 0.0f) {
        return;
    }
    g.gpu_window[g.gpu_samples] = gpu_ms;
    if (++g.gpu_samples < int(std::size(g.gpu_window))) {
        return;
    }
    g.gpu_samples = 0;
    std::nth_element(std::begin(g.gpu_window), std::begin(g.gpu_window) + 16, std::end(g.gpu_window));
    const double median = g.gpu_window[16];
    const int before = g.level;
    if (median > budget_ms * 1.25 && g.level + 1 < kLevelCount) {
        g.level++;
        g.calm_frames = 0;
    } else if (median < budget_ms * 0.45 && g.level > 0) {
        if ((g.calm_frames += int(std::size(g.gpu_window))) >= 480) {
            g.level--;
            g.calm_frames = 0;
        }
    } else {
        g.calm_frames = 0;
    }
    if (g.level != before) {
        fprintf(stdout, "[halberd] path tracing: %.2f ms on the GPU (budget %.1f): internal scale %.2f\n", median,
                budget_ms, kLevels[g.level].scale);
        fflush(stdout);
    }
}

void camera_at(const pt::Frame& f, double time, float* out) {
    const float weight = float(std::clamp(time - double(f.number) + 1.0, 0.0, 1.0));
    for (int i = 0; i < 16; i++) {
        out[i] = f.prev_clip_from_world[i] + (f.clip_from_world[i] - f.prev_clip_from_world[i]) * weight;
    }
}

// Traces the light at `time`, in between the scene's frame and the one
// before it, into `r` (tracer thread). Returns the GPU's milliseconds, or -1.
double trace(Gpu& g, Result& r, const std::shared_ptr<Scene>& scene, double time, const Target& target) {
    const Frame& f = *scene->frame;
    Mapping map;
    if (!compute_mapping(target, f, map)) {
        return -1.0;
    }
    const Level& level = kLevels[g.level];
    // (Of what is shown: a supersampled picture needs no more.)
    const float shown = target.shown_height > 0.0f ? std::min(target.shown_height / target.height, 1.0f) : 1.0f;
    const float scale = (g.fixed_scale > 0.0f ? g.fixed_scale : level.scale) * shown;
    uint32_t w = std::max(8u, uint32_t(std::lround(map.rect[2] * scale)));
    uint32_t h = std::max(8u, uint32_t(std::lround(map.rect[3] * scale)));
    if (uint64_t(w) * h > kMaxPixels) {
        const double k = std::sqrt(double(kMaxPixels) / (double(w) * h));
        w = uint32_t(w * k), h = uint32_t(h * k);
    }
    const uint64_t n = uint64_t(w) * h;
    const auto writable = plume::RenderBufferFlag::STORAGE | plume::RenderBufferFlag::UNORDERED_ACCESS;
    if (w != g.width || h != g.height) {
        ensure(g, g.gbuffer, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, writable);
        ensure(g, g.noisy, n * 16, plume::RenderBufferDesc::DefaultBuffer, writable);
        ensure(g, g.history, n * 4 * 16, plume::RenderBufferDesc::DefaultBuffer, writable);
        ensure(g, g.filtered, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, writable);
        ensure(g, g.aux, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, writable);
        g.width = w;
        g.height = h;
        g.history_valid = false;
    }
    ensure(g, r.output, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, writable);

    plume::RenderCommandList* cl = g.worker->commandList.get();
    cl->begin();
    cl->resetQueryPool(g.queries.get(), 0, kQueryCount);
    cl->writeTimestamp(g.queries.get(), kQueryStart);
    bool new_scene;
    r.gpu = nullptr;
    r.gpu = scene_on_gpu(g, scene, new_scene);
    SceneGpu& s = *r.gpu;
    // The triangles that move, where they are then.
    const float back = float(double(f.number) - time);
    const std::vector<float>* tris = &scene->tris;
    if (back > 0.0f && !scene->moving.empty()) {
        g.tris = scene->tris;
        for (const uint32_t i : scene->moving) {
            float* d = &g.tris[size_t(i) * 12];
            const float* way[3];
            for (int c = 0; c < 3; c++) way[c] = &scene->verts[size_t(scene->tri_info[size_t(i) * 4 + c]) * 12 + 8];
            for (int k = 0; k < 3; k++) {
                d[k] -= way[0][k] * back;
                d[4 + k] -= (way[1][k] - way[0][k]) * back;
                d[8 + k] -= (way[2][k] - way[0][k]) * back;
            }
        }
        tris = &g.tris;
    }
    std::vector<pt::Glow> glows = scene->glows;
    for (size_t i = 0; i < glows.size(); i++) {
        for (int k = 0; k < 3; k++) glows[i].pos[k] -= scene->glow_ways[i * 3 + k] * back;
    }
    std::vector<Part> parts = {{&r.tris, tris->data(), tris->size() * 4}, {&r.glows, glows.data(), glows.size() * sizeof(pt::Glow)}};
    if (new_scene) {
        parts.push_back({&s.nodes, scene->nodes.data(), scene->nodes.size() * 4});
        parts.push_back({&s.tri_info, scene->tri_info.data(), scene->tri_info.size() * 4});
        parts.push_back({&s.verts, scene->verts.data(), scene->verts.size() * 4});
        parts.push_back({&s.materials, scene->materials.data(), scene->materials.size() * 4});
        parts.push_back({&s.tex_info, scene->tex_info.data(), scene->tex_info.size() * 4});
        parts.push_back({&s.texels, scene->texels.data(), scene->texels.size() * 4});
    }
    record_upload(g, parts);
    cl->writeTimestamp(g.queries.get(), kQueryUpload);
    bind(g, r);

    // Parameters.
    Params& p = r.params;
    p = {};
    camera_at(f, time, p.clip_from_world);
    invert(p.clip_from_world, p.world_from_clip);
    const double passed = time - g.prev_time;  // since the last trace
    const bool continuous = g.history_valid && std::fabs(passed) < 4.0;
    std::memcpy(p.prev_clip_from_world, continuous ? g.prev_clip_from_world : p.clip_from_world, sizeof(p.prev_clip_from_world));
    const float sun_radius = g.sun_radius * 3.14159265f / 180.0f;
    std::memcpy(p.sun_dir, scene->sun, sizeof(scene->sun));
    p.picture[0] = continuous ? float(passed) : 0.0f;
    p.picture[2] = g.highlights;
    p.picture[3] = scene->sun_reach;
    p.sun_dir[3] = std::tan(sun_radius);
    // The sun has the hue of the game's own light, a little (it is in the
    // picture's colours already); the sky is the backdrop's colour, and
    // the ambient light leans toward its hue.
    auto luma = [](const float* c) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; };
    auto hue = [&](const float* c, float* out) {
        const float l = std::max(luma(c), 1e-3f);
        for (int i = 0; i < 3; i++) out[i] = c[i] / l;
    };
    // (A pale sky's light has more of its colour than the sky itself has: else
    // the shade is grey next to that of a level under an orange one.)
    float sky[3];
    {
        const float* c = scene->sky_color;
        const float l = luma(c), high = std::max({c[0], c[1], c[2]}), chroma = high - std::min({c[0], c[1], c[2]});
        const float more = chroma > 0.02f ? std::clamp(g.sky_chroma * high / chroma, 1.0f, 3.0f) : 1.0f;
        for (int i = 0; i < 3; i++) sky[i] = std::max(l + (c[i] - l) * more, 0.0f);
    }
    float sun_hue[3], sky_hue[3];
    hue(scene->sun_color, sun_hue);
    hue(sky, sky_hue);
    const float warm[3] = {1.0f - 0.1f * scene->snow, 1.0f - 0.03f * scene->snow, 1.0f + 0.1f * scene->snow};
    const float cold[3] = {1.0f - 0.3f * scene->snow, 1.0f - 0.05f * scene->snow, 1.0f + 0.3f * scene->snow};
    const float sky_luma = luma(sky);
    const halberd::lighting::Look& look = scene->frame->look;
    for (int i = 0; i < 3; i++) {
        const float tinted = 1.0f + (std::min(sky_hue[i], 2.0f) - 1.0f) * g.tint;
        p.sun_color[i] = g.sun * (1.0f + (sun_hue[i] - 1.0f) * 0.4f) * warm[i];
        p.sky_color[i] = g.sky * look.sky * std::max(sky_luma + (sky[i] - sky_luma) * g.sky_tint, 0.0f) * cold[i];
        p.ambient[i] = (g.ambient + scene->fill) * look.sky * tinted * cold[i] + scene->glare[i];
        p.bounce_light[i] = g.bounce_ambient * look.bounce * tinted;
    }
    // The sun is as strong as it takes: what it shines on in full is as
    // bright as the game has it, whatever way it faces here.
    if (scene->facing > 0.05f) {
        const float rest = luma(p.ambient) + g.eye * 0.6f + luma(p.sky_color) * 0.7f;
        const float gain = std::clamp((g.sunlit - rest) / (luma(p.sun_color) * scene->facing), 1.0f, g.most_sun);
        for (int i = 0; i < 3; i++) p.sun_color[i] *= gain;
    }
    for (int i = 0; i < 3; i++) p.sun_color[i] *= look.sun;
    p.ambient[3] = g.eye;
    p.bounce_light[3] = g.bounce * look.bounce;
    p.sun_color[3] = scene->extent * g.sky_length;
    p.sky_color[3] = scene->extent * 2e-5f;
    std::memcpy(p.viewport, f.viewport, sizeof(p.viewport));
    p.viewport[0] = f.viewport[0] != 0.0f ? f.viewport[0] : 1.0f;
    p.viewport[1] = f.viewport[1] != 0.0f ? f.viewport[1] : 1.0f;
    // internal pixel -> window -> framebuffer
    const float wpx = map.rect[2] / float(w), wpy = map.rect[3] / float(h);
    p.game_from_pixel[0] = map.to_game[0] + map.to_game[2] * map.rect[0];
    p.game_from_pixel[1] = map.to_game[1] + map.to_game[3] * map.rect[1];
    p.game_from_pixel[2] = map.to_game[2] * wpx;
    p.game_from_pixel[3] = map.to_game[3] * wpy;
    // (How much a new sample counts: what it is for one of the game's frames,
    // less when there are several traces to one.)
    const float share = float(std::clamp(continuous ? std::fabs(passed) : 1.0, 0.1, 1.0));
    auto alpha = [&](float a) { return 1.0f - std::pow(1.0f - a, share); };
    p.tuning[0] = g.factor_floor;
    p.tuning[1] = g.exposure;
    p.tuning[2] = alpha(0.2f);
    p.tuning[3] = alpha(1.0f / 24.0f);
    p.tuning2[0] = front_winding(p.world_from_clip);
    p.tuning2[1] = 0.02f;
    p.tuning2[2] = 16.0f;
    p.tuning2[3] = alpha(1.0f / 6.0f);
    p.size[0] = w, p.size[1] = h, p.size[2] = uint32_t(g.frame_index), p.size[3] = continuous ? 1u : 0u;
    p.counts[0] = uint32_t(scene->nodes.size() / 16);
    p.counts[1] = uint32_t(scene->tris.size() / 12);
    const halberd::Settings& settings = halberd::settings();
    p.counts[2] = ((g.fixed_scale > 0.0f || level.bounce_shadow) ? 1u : 0u) |
                  (halberd::texture_filter_active() ? 0u : settings.texture_filter == halberd::TextureFilter::Nearest ? 2u
                   : settings.texture_filter == halberd::TextureFilter::N64 ? 4u : 0u);
    p.counts[3] = g.parity;
    p.debug[0] = g.debug_view == 9 ? 0u : g.debug_view;
    p.debug[1] = uint32_t(alpha(1.0f / 5.0f) * 65536.0f);
    p.colour[0] = g.bounce_hue * look.bounce_color;
    p.colour[1] = float(glows.size());
    p.colour[2] = g.glow;
    p.colour[3] = g.glow_own;
    p.compose[0] = g.curve;
    p.compose[1] = 0.8f * scene->walled;
    p.compose[2] = scene->walled;
    // (There: less from all around, so that things have a dark side.)
    for (int i = 0; i < 3; i++) p.ambient[i] *= 1.0f - 0.65f * scene->walled;
    p.compose[3] = g.max_factor;
    void* mapped = g.params->map();
    std::memcpy(mapped, &p, sizeof(p));
    const plume::RenderRange written(0, sizeof(p));
    g.params->unmap(0, &written);

    // Trace, accumulate, filter.
    const uint32_t gx = (w + 7) / 8, gy = (h + 7) / 8;
    std::vector<plume::RenderBufferBarrier> rw;
    for (const Buffer* b : {&g.gbuffer, &g.noisy, &g.history, &g.filtered, &r.output, &g.aux}) {
        rw.emplace_back(b->buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE);
    }
    uint32_t pass[4] = {0, 0, 0, 0};
    cl->barriers(plume::RenderBarrierStage::COMPUTE, rw);
    cl->setComputePipelineLayout(g.layout.get());
    cl->setComputeDescriptorSet(r.set.get(), 0);
    cl->setPipeline(g.trace.get());
    cl->setComputePushConstants(0, pass);
    cl->dispatch(gx, gy, 1);
    cl->writeTimestamp(g.queries.get(), kQueryTrace);
    cl->barriers(plume::RenderBarrierStage::COMPUTE, rw);
    cl->setPipeline(g.temporal.get());
    cl->setComputePushConstants(0, pass);
    cl->dispatch(gx, gy, 1);
    cl->writeTimestamp(g.queries.get(), kQueryTemporal);
    cl->setPipeline(g.filter.get());
    constexpr int kFilterPasses = 4;
    for (int i = 0; i < kFilterPasses; i++) {
        cl->barriers(plume::RenderBarrierStage::COMPUTE, rw);
        pass[0] = 1u << i;
        pass[1] = uint32_t(i & 1);
        pass[2] = uint32_t((i & 1) ^ 1);
        pass[3] = (i == kFilterPasses - 1) ? 1u : 0u;
        cl->setComputePushConstants(0, pass);
        cl->dispatch(gx, gy, 1);
    }
    // (RT64's queue reads it once this list is done, which the tracer waits for.)
    cl->barriers(plume::RenderBarrierStage::COMPUTE, plume::RenderBufferBarrier(r.output.buffer.get(), plume::RenderBufferAccess::READ));
    cl->writeTimestamp(g.queries.get(), kQueryFilter);
    cl->end();
    g.worker->execute();
    g.worker->wait();

    g.queries->queryResults();
    const uint64_t* t = g.queries->getResults();
    const double stage[kQueryCount] = {
        0.0, double(t[kQueryUpload] - t[kQueryStart]) / 1e6, double(t[kQueryTrace] - t[kQueryUpload]) / 1e6,
        double(t[kQueryTemporal] - t[kQueryTrace]) / 1e6, double(t[kQueryFilter] - t[kQueryTemporal]) / 1e6,
    };
    const double gpu_ms = double(t[kQueryFilter] - t[kQueryStart]) / 1e6;
    std::memcpy(g.prev_clip_from_world, p.clip_from_world, sizeof(g.prev_clip_from_world));
    g.prev_time = time;
    g.history_valid = true;
    g.parity ^= 1u;
    g.frame_index++;
    r.map = map;
    r.time = time;
    {
        std::lock_guard lock(g.mutex);
        for (int i = 0; i < kQueryCount; i++) g.stat_ms[i] += stage[i];
        g.stat_build += new_scene ? scene->build_ms : 0.0;
        g.stat_traced++;
    }
    step_quality(g, gpu_ms, g.budget_ms);
    return gpu_ms;
}

// The tracer: the light of a few moments of each game frame, evenly spaced,
// one after the other. A frame's first picture is in the making as soon as
// it is captured, so each trace starts as soon as its scene is built.
void trace_loop(Gpu& g) {
    double last = -1.0;       // the time traced last
    double cost_ms = 3.0;     // of the GPU, a trace
    uint64_t first_of = 0;    // the frame whose first light came last
    std::unique_lock lock(g.mutex);
    while (!g.stop) {
        // What to trace.
        double time = -1.0;
        if (g.forget) {
            g.forget = false;
            g.history_valid = false;
            last = -1.0;
        }
        const double newest = double(g.builder.newest());
        const bool asked = g.exact >= 0.0;
        if (asked) {
            time = g.exact;
        } else if (g.now >= 0.0 && newest > 0.0) {
            // At most a good third of the GPU's time, and no more moments than pictures.
            const double fit = std::min(g.game_ms * 0.4 / std::max(cost_ms, 0.1), g.game_ms / 13.0);
            if (fit > g.per_frame + 1.25 || fit < g.per_frame - 0.25) g.per_frame = int(std::clamp(fit, 1.0, 4.0));
            const int m = std::min(g.per_frame, std::max(g.pictures, 1));
            // (Those the pictures are past of no use any more, but for the last of them.)
            const double from = std::max(last, std::max(g.now, newest - 1.0) - 1.0 / m);
            time = (std::floor(from * m + 1e-3) + 1.0) / m;
            if (time > newest + 1e-6) time = -1.0;
        }
        std::shared_ptr<Scene> scene;
        if (time >= 0.0) {
            scene = g.builder.get(uint64_t(std::ceil(time - 1e-4)));
        }
        if (scene != nullptr && scene->nodes.empty()) {
            last = time;
            if (asked) g.exact = -1.0, g.traced.notify_all();
            scene = nullptr;
        }
        // Where to: what is over, the longest ago first.
        int slot = -1;
        double oldest = 0.0;
        for (int i = 0; i < kResults && scene != nullptr; i++) {
            const Result& r = g.results[i];
            if (i == g.showing[0] || i == g.showing[1]) continue;
            const double age = r.ready ? std::fabs(g.now - r.time) + 1.0 : 1e30;
            if (age > oldest) oldest = age, slot = i;
        }
        if (slot < 0) {
            g.wake.wait_for(lock, std::chrono::milliseconds(4));
            continue;
        }
        Result& r = g.results[slot];
        r.ready = false;
        const Target target = g.target;
        lock.unlock();
        const double gpu_ms = trace(g, r, scene, time, target);
        lock.lock();
        if (gpu_ms >= 0.0) cost_ms += (gpu_ms - cost_ms) * 0.1;
        r.ready = gpu_ms >= 0.0;
        last = time;
        if (asked && g.exact == time) g.exact = -1.0;
        // How soon a frame's first light comes: whether to wait for the next one's.
        if (const uint64_t of = uint64_t(std::ceil(time - 1e-4)); of != first_of && of >= g.drawn) {
            first_of = of;
            const double ms = of == g.drawn ? ms_since(g.drawn_at) : 0.0;
            g.light_ms += (std::min(ms, 50.0) - g.light_ms) * 0.2;
        }
        g.traced.notify_all();
    }
}

// Whether frame b's picture shows frame a's place (no cut, no new room): the
// points of a that are in view move little in the picture.
bool same_place(const Frame& a, const Frame& b) {
    if (a.number == b.number) return true;
    if (a.triangles.empty() || a.triangles.size() > b.triangles.size() * 2 || b.triangles.size() > a.triangles.size() * 2) return false;
    auto project = [](const float* m, const float* p, float* out) {
        float v[4];
        for (int r = 0; r < 4; r++) v[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r];
        if (!(v[3] > 1e-3f)) return false;
        out[0] = v[0] / v[3], out[1] = v[1] / v[3];
        return std::fabs(out[0]) < 1e3f && std::fabs(out[1]) < 1e3f;
    };
    double moved = 0.0;
    int count = 0;
    const size_t stride = std::max<size_t>(a.vertices.size() / 512, 1);
    for (size_t i = 0; i < a.vertices.size() && count < 64; i += stride) {
        float from[2], to[2];
        if (!project(a.clip_from_world, a.vertices[i].pos, from) || std::fabs(from[0]) > 1.0f || std::fabs(from[1]) > 1.0f) continue;
        moved += project(b.clip_from_world, a.vertices[i].pos, to) ? std::min(std::hypot(to[0] - from[0], to[1] - from[1]), 2.0f) : 1.5;
        count++;
    }
    return count > 0 && moved / count < 0.6;
}

// The same, once for each two frames (every picture asks).
bool place_kept(Gpu& g, const Frame& a, const Frame& b) {
    for (const Gpu::Place& p : g.places) {
        if (p.a == a.number && p.b == b.number) return p.same;
    }
    const bool same = same_place(a, b);
    g.places[g.next_place++ % std::size(g.places)] = {a.number, b.number, same};
    return same;
}

// The world -> a traced pixel's x * w, y * w and w.
void traced_pixels(const Result& r, float (&rows)[3][4], float& width) {
    const Params& p = r.params;
    const float* m = p.clip_from_world;
    for (int c = 0; c < 4; c++) {
        const float x = m[c * 4], y = m[c * 4 + 1], w = m[c * 4 + 3];
        rows[0][c] = (p.viewport[0] * x + (p.viewport[2] - p.game_from_pixel[0]) * w) / p.game_from_pixel[2];
        rows[1][c] = (-p.viewport[1] * y + (p.viewport[3] - p.game_from_pixel[1]) * w) / p.game_from_pixel[3];
        rows[2][c] = w;
    }
    const float across = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
    width = std::fabs(p.game_from_pixel[2] / p.viewport[0]) / std::max(across, 1e-6f);
}

// And back: x * w, y * w, w -> the world, by columns; the last is where w is 0, the camera.
void back_from_pixels(const float (&rows)[3][4], float (&columns)[4][4]) {
    const auto m = [&](int r, int c) { return double(rows[r % 3][c % 3]); };
    double det = 0.0;
    for (int c = 0; c < 3; c++) det += m(0, c) * (m(1, c + 1) * m(2, c + 2) - m(1, c + 2) * m(2, c + 1));
    if (det == 0.0) det = 1.0;
    double from[3] = {};
    for (int c = 0; c < 3; c++) {
        for (int k = 0; k < 3; k++) {
            const double v = (m(c + 1, k + 1) * m(c + 2, k + 2) - m(c + 1, k + 2) * m(c + 2, k + 1)) / det;
            columns[c][k] = float(v);
            from[k] -= v * rows[c][3];
        }
    }
    for (int k = 0; k < 3; k++) columns[3][k] = float(from[k]);
}

// The depth the level's far side would have, in the order the game draws it
// (Frame::far_side); false where nothing of it is lit.
bool draw_far(Gpu& g, const halberd::tap::Picture& p, const Frame& frame) {
    const uint32_t width = uint32_t(std::ceil(p.width)), height = uint32_t(std::ceil(p.height));
    if (g.far_depth == nullptr || g.far_width != width || g.far_height != height) {
        g.far_target.reset(), g.far_view.reset(), g.far_depth.reset();
        g.far_depth = g.device->createTexture(plume::RenderTextureDesc::ColorTarget(width, height, plume::RenderFormat::R32_FLOAT));
        g.far_view = g.far_depth->createTextureView(plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R32_FLOAT));
        const plume::RenderTexture* attachment = g.far_depth.get();
        g.far_target = g.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
        g.far_width = width, g.far_height = height;
        g.far_readable = false;
    }
    const auto turn_to = [&](plume::RenderTextureLayout layout) {
        p.list->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(g.far_depth.get(), layout));
        g.far_readable = layout == plume::RenderTextureLayout::SHADER_READ;
    };
    const RT64::FramebufferRenderer& r = *p.queue->framebufferRenderer;
    const RT64::WorkloadQueue& queue = *p.queue;
    const RT64::GameFrame& game = queue.gameFrames[queue.curFrameIndex];
    const bool any = std::any_of(frame.far_side.begin(), frame.far_side.end(), [](const pt::Shining& t) { return t.strength > 0.0f; }) && !p.solid->empty() &&
                     !game.workloads.empty() && r.instanceDrawCallVector[p.solid->front()].type == RT64::InstanceDrawCall::Type::IndexedTriangles;
    if (!any) {
        if (!g.far_readable) turn_to(plume::RenderTextureLayout::SHADER_READ);
        return false;
    }
    const RT64::ComputedBuffer& places = queue.workloads[game.workloads[0]].outputBuffers.screenPosBuffer;
    const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p.solid->front()];
    const plume::RenderBufferStructuredView view(16);
    g.far_set->setBuffer(0, places.buffer.get(), places.allocatedSize, &view);
    turn_to(plume::RenderTextureLayout::COLOR_WRITE);
    p.list->setFramebuffer(g.far_target.get());
    p.list->setViewports(plume::RenderViewport(0.0f, 0.0f, p.width, p.height));
    p.list->setScissors(plume::RenderRect(0, 0, int32_t(width), int32_t(height)));
    p.list->clearColor(0, plume::RenderColor(1.0f, 1.0f, 1.0f, 1.0f));
    p.list->setGraphicsPipelineLayout(g.far_layout.get());
    p.list->setGraphicsDescriptorSet(g.far_set.get(), 0);
    p.list->setVertexBuffers(0, nullptr, 0, nullptr);
    p.list->setIndexBuffer(&r.indexBufferView);
    p.list->setPipeline(g.far_pipeline.get());
    for (const pt::Shining& t : frame.far_side) {
        if ((t.first + t.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) break;
        const FarParams c = {{p.screen_w, p.screen_h, t.strength, 0.0f},
                             {call.triangles.screenScale.x, call.triangles.screenScale.y, call.triangles.screenOffset.x, call.triangles.screenOffset.y}};
        p.list->setGraphicsPushConstants(0, &c);
        p.list->drawIndexedInstanced(t.count * 3, 1, t.first * 3, 0, 0);
    }
    turn_to(plume::RenderTextureLayout::SHADER_READ);
    p.list->setFramebuffer(p.framebuffer);
    return true;
}

// Lights the picture with the light of `a` and `b` (the moments around it;
// the same one twice: that one's).
void light_picture(Gpu& g, const halberd::tap::Picture& p, const Frame& frame, const Result& a, const Result& b, double time) {
    LightParams l = {};
    std::memcpy(l.world_from_target, p.world_from_target, sizeof(l.world_from_target));
    traced_pixels(a, l.pixel_from_world[0], l.widths[0]);
    traced_pixels(b, l.pixel_from_world[1], l.widths[1]);
    for (int k = 0; k < 2; k++) back_from_pixels(l.pixel_from_world[k], l.world_from_pixel[k]);
    l.sizes[0] = a.params.size[0], l.sizes[1] = a.params.size[1];
    l.sizes[2] = b.params.size[0], l.sizes[3] = b.params.size[1];
    l.times[0] = float(time - a.time), l.times[1] = float(time - b.time);
    l.times[2] = &a == &b ? 0.0f : float(std::clamp((time - a.time) / std::max(b.time - a.time, 1e-6), 0.0, 1.0));
    l.times[3] = 1.0f;
    l.widths[2] = g.debug_view == 9 ? p.width * 0.5f : 1e9f;
    l.widths[3] = g.debug_view != 0 && g.debug_view != 9 ? 1.0f : 0.0f;
    l.target[0] = p.width, l.target[1] = p.height;
    l.look[0] = frame.look.highlights, l.look[1] = frame.look.shade_color;
    // A dark place all of one colour (walled_in): the light in it is that colour.
    const float most = std::max({frame.sky_color[0], frame.sky_color[1], frame.sky_color[2], 1e-3f});
    for (int k = 0; k < 3; k++) l.room[k] = 0.27f + 0.73f * frame.sky_color[k] / most;
    l.room[3] = a.params.compose[2] + (b.params.compose[2] - a.params.compose[2]) * l.times[2];

    // (The last picture's list is done: RT64 waits for each.)
    plume::RenderBuffer* params = g.light_params[p.again].get();
    plume::RenderDescriptorSet* set = g.light_sets[p.again].get();
    if (g.light_timed && !p.again) {
        g.light_queries->queryResults();
        const uint64_t* t = g.light_queries->getResults();
        g.stat_light += double(t[1] - t[0]) / 1e6;
        g.stat_timed++;
        g.light_timed = false;
    }
    plume::RenderCommandList* list = p.list;
    const bool timed = !p.again && g.stat_shown % 8 == 0;  // (asking takes the driver's time)
    if (timed) {
        list->resetQueryPool(g.light_queries.get(), 0, 2);
        list->writeTimestamp(g.light_queries.get(), 0);
        g.light_timed = true;
    }
    l.target[2] = !p.again && draw_far(g, p, frame) ? 1.0f : 0.0f;
    std::memcpy(params->map(), &l, sizeof(l));
    const plume::RenderRange written(0, sizeof(l));
    params->unmap(0, &written);
    const plume::RenderBufferStructuredView view(16);
    set->setBuffer(0, params, sizeof(LightParams));
    set->setBuffer(1, a.output.buffer.get(), a.output.size, &view);
    set->setBuffer(2, b.output.buffer.get(), b.output.size, &view);
    set->setTexture(3, p.depth->texture.get(), plume::RenderTextureLayout::DEPTH_READ, p.depth->textureView.get());
    set->setTexture(5, g.far_depth.get(), plume::RenderTextureLayout::SHADER_READ, g.far_view.get());

    // The picture as it is, to read from.
    if (g.picture == nullptr || g.picture_width != p.color->width || g.picture_height != p.color->height) {
        g.picture = g.device->createTexture(plume::RenderTextureDesc::ColorTarget(p.color->width, p.color->height, g.light_format, p.color->multisampling));
        g.picture_view = g.picture->createTextureView(plume::RenderTextureViewDesc::Texture2D(g.light_format));
        g.picture_width = p.color->width, g.picture_height = p.color->height;
    }
    set->setTexture(4, g.picture.get(), plume::RenderTextureLayout::SHADER_READ, g.picture_view.get());
    const plume::RenderTextureBarrier before[] = {{p.color->texture.get(), plume::RenderTextureLayout::COPY_SOURCE},
                                                  {g.picture.get(), plume::RenderTextureLayout::COPY_DEST}};
    list->barriers(plume::RenderBarrierStage::COPY, before, 2);
    list->copyTexture(g.picture.get(), p.color->texture.get());
    const plume::RenderTextureBarrier after[] = {{p.color->texture.get(), plume::RenderTextureLayout::COLOR_WRITE},
                                                 {g.picture.get(), plume::RenderTextureLayout::SHADER_READ}};
    list->barriers(plume::RenderBarrierStage::GRAPHICS, after, 2);
    list->setFramebuffer(p.framebuffer);
    list->setViewports(plume::RenderViewport(0.0f, 0.0f, p.width, p.height));
    // The 3D area only: a border or a cutscene's frame is not the scene's.
    list->setScissors(plume::RenderRect(int32_t(p.rect[0]), int32_t(p.rect[1]), int32_t(p.rect[2]), int32_t(p.rect[3])));
    list->setGraphicsPipelineLayout(g.light_layout.get());
    list->setGraphicsDescriptorSet(set, 0);
    list->setVertexBuffers(0, nullptr, 0, nullptr);
    list->setIndexBuffer(nullptr);
    list->setPipeline(g.light.get());
    list->drawInstanced(3, 1, 0, 0);
    if (g.light_whole != nullptr) {
        list->setPipeline(g.light_whole.get());
        list->drawInstanced(3, 1, 0, 0);
    }
    if (timed) list->writeTimestamp(g.light_queries.get(), 1);
}

void log_stats(Gpu& g) {
    static Clock::time_point since = Clock::now();
    if (ms_since(since) < (g.stats ? 2000.0 : 20000.0)) {
        return;
    }
    std::lock_guard lock(g.mutex);
    const double n = std::max(g.stat_traced, 1), m = std::max(g.stat_shown, 1), seconds = ms_since(since) / 1000.0;
    fprintf(stdout,
            "[halberd] path tracing: %ux%u (scale %.2f); %.1f traces/s (%d a frame), GPU ms: upload %.2f, trace %.2f, temporal %.2f, "
            "filter %.2f, scenes built in %.2f ms a trace; %.1f pictures/s lit (%.2f ms each), %d of %d between two traces, light "
            "%.3f frames away (furthest %.2f), %d waited for (%.1f ms, longest %.1f), %d left as they are\n",
            g.width, g.height, g.fixed_scale > 0.0f ? g.fixed_scale : kLevels[g.level].scale, g.stat_traced / seconds,
            std::min(g.per_frame, std::max(g.pictures, 1)), g.stat_ms[kQueryUpload] / n, g.stat_ms[kQueryTrace] / n,
            g.stat_ms[kQueryTemporal] / n, g.stat_ms[kQueryFilter] / n, g.stat_build / n, g.stat_shown / seconds, g.stat_light / std::max(g.stat_timed, 1),
            g.stat_between, g.stat_shown, g.stat_off / m, g.stat_worst, g.stat_waited, g.stat_wait, g.stat_longest, g.stat_missed);
    fflush(stdout);
    std::fill(std::begin(g.stat_ms), std::end(g.stat_ms), 0.0);
    g.stat_build = g.stat_wait = g.stat_off = g.stat_worst = g.stat_longest = g.stat_light = 0.0;
    g.stat_traced = g.stat_shown = g.stat_missed = g.stat_waited = g.stat_between = g.stat_timed = 0;
    since = Clock::now();
}

}  // namespace

void halberd::pt::rest() {
    if (g_gpu != nullptr && g_gpu->now >= 0.0) {
        std::lock_guard lock(g_gpu->mutex);
        g_gpu->now = -1.0;
        g_gpu->forget = true;
        for (Result& r : g_gpu->results) r.ready = false;
    }
}

void halberd::pt::light(const halberd::tap::Picture& p) {
    if (!enabled()) {
        rest();
        return;
    }
    if (g_failed) {
        return;
    }
    if (g_gpu == nullptr && !init(p.app)) {
        g_failed = true;
        return;
    }
    Gpu& g = *g_gpu;
    log_stats(g);
    if (!light_pipelines(g, p.color->format, p.color->multisampling)) {
        fprintf(stderr, "[halberd] path tracing: could not create the last pass's pipelines; off\n");
        g_failed = true;
        return;
    }
    const std::shared_ptr<const Frame> frame = frame_of(p.workload);
    if (frame == nullptr || frame->triangles.empty()) {
        skipped(g, frame == nullptr ? "its frame was not captured" : "no scene was captured");
        return;
    }
    Target target;
    target.width = p.width, target.height = p.height;
    target.scale_x = p.scale_x, target.scale_y = p.scale_y;
    target.game_width = float(p.game_width);
    target.shown_height = float(p.window_height);
    const double time = double(frame->number) - 1.0 + double(p.weight);
    const bool between = p.rate > p.original_rate && p.original_rate > 0;
    const double step_ms = between ? 1000.0 / p.rate : p.original_rate > 0 ? 1000.0 / p.original_rate : 33.3;
    const Clock::time_point start = Clock::now();

    std::unique_lock lock(g.mutex);
    if (g.drawn != frame->number) {
        const double ms = std::chrono::duration<double, std::milli>(start - g.drawn_at).count();
        if (frame->number == g.drawn + 1 && ms < 150.0) g.game_ms += (ms - g.game_ms) * 0.05;
        g.drawn = frame->number;
        g.drawn_at = start;
        g.first_weight = p.weight;
    } else if (p.weight > g.weight_before) {
        // (Two of the same frame, one right after the other.)
        const double ms = std::chrono::duration<double, std::milli>(start - g.begun_at).count();
        g.picture_ms += (std::min(ms, 50.0) - g.picture_ms) * 0.1;
    }
    g.weight_before = p.weight;
    g.now = time;
    g.target = target;
    g.pictures = between ? int(std::ceil(double(p.rate) / p.original_rate - 1e-3)) : 1;
    // The traced moments around the picture's.
    int found[2];
    auto look = [&] {
        found[0] = found[1] = -1;
        for (int i = 0; i < kResults; i++) {
            const Result& r = g.results[i];
            if (!r.ready || std::fabs(r.time - time) > 3.0) continue;
            const int side = r.time <= time + 1e-4 ? 0 : 1;
            int& f = found[side];
            if (f >= 0 && std::fabs(g.results[f].time - time) <= std::fabs(r.time - time)) continue;
            // (Light of another place is none for this one.)
            if (place_kept(g, *r.gpu->scene->frame, *frame)) f = i;
        }
    };
    const auto exact = [&] { return found[0] >= 0 && std::fabs(g.results[found[0]].time - time) < 1e-3; };
    look();
    g.wake.notify_all();
    bool waited = false;
    if (g.wait ? !exact() : found[0] < 0 && found[1] < 0) {
        // A new place (or HALBERD_PT_WAIT): its first picture waits for its light.
        g.exact = time;
        g.wake.notify_all();
        g.traced.wait_for(lock, std::chrono::milliseconds(g.wait ? 3000 : 200), [&] { return g.exact < 0.0; });
        g.exact = -1.0;
        waited = true;
        look();
    } else if (!g.wait && found[1] < 0 && !exact()) {
        // The next moment's light is on its way: as long as RT64 has time
        // for this picture. It leaves out the next one if this one comes late,
        // and has about four fifths of the time for them: the rest it needs
        // before a frame's first. If the light would come later than that, the
        // one before does (it lies where it belongs all the same).
        const double turn = between ? std::round((p.weight - g.first_weight) * p.rate / p.original_rate) : 0.0;
        const double spare = between ? step_ms * 0.8 * (turn + 1.0) - g.picture_ms * 1.15 : (turn + 0.55) * step_ms;
        const double until = g.light_ms < spare ? std::min({spare, (turn + 0.55) * step_ms, turn * step_ms + 8.0}) : 0.0;
        const auto deadline = g.drawn_at + std::chrono::microseconds(int64_t(until * 1000.0));
        while (found[1] < 0 && !exact() && Clock::now() < deadline) {
            waited = true;
            g.traced.wait_until(lock, deadline);
            look();
        }
    }
    if (waited) {
        const double ms = ms_since(start);
        g.stat_waited++;
        g.stat_wait += ms;
        g.stat_longest = std::max(g.stat_longest, ms);
    }
    g.begun_at = Clock::now();
    if (found[0] < 0) found[0] = found[1];
    if (found[1] < 0 || exact()) found[1] = found[0];
    if (found[0] < 0) {
        skipped(g, "its light is not there yet");
        return;
    }
    g.showing[0] = found[0], g.showing[1] = found[1];
    const Result &a = g.results[found[0]], &b = g.results[found[1]];
    const double off = std::min(std::fabs(a.time - time), std::fabs(b.time - time));
    g.stat_off += off;
    g.stat_worst = std::max(g.stat_worst, off);
    g.stat_between += &a != &b ? 1 : 0;
    g.stat_shown++;
    lock.unlock();
    if (g.log) {
        fprintf(stdout, "pt: frame %llu: %.3f lit with %.3f and %.3f, %.1f ms into it\n", (unsigned long long)frame->number, time, a.time, b.time,
                std::chrono::duration<double, std::milli>(Clock::now() - g.drawn_at).count());
    }
    light_picture(g, p, *frame, a, b, time);
}

void halberd::pt::shutdown() {
    if (g_gpu == nullptr) {
        return;
    }
    {
        std::lock_guard lock(g_gpu->mutex);
        g_gpu->stop = true;
    }
    g_gpu->wake.notify_all();
    if (g_gpu->tracer.joinable()) {
        g_gpu->tracer.join();
    }
    g_gpu->builder.stop();
    delete g_gpu;
    g_gpu = nullptr;
}
