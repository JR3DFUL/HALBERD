// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, the tracer (path_trace.hpp). Every picture
// RT64 presents is lit with the scene of the frame it shows:
//   - a builder thread turns each captured frame into a BVH (binned SAH) and
//     flat arrays for the GPU (triangles, vertices, materials, every texture
//     in one texel buffer), so the present thread never builds one;
//   - on RT64's present thread (the draw hook), render() picks the captured
//     frame drawn into the framebuffer the VI shows, uploads it when it is
//     new, and runs the compute passes on a queue and command list of its
//     own, which it waits for: one path per internal pixel (primary ray, a
//     shadow ray toward the sun's disc, a cosine ray for sky or one bounce),
//     temporal accumulation (reprojected with each vertex's last position)
//     and edge-aware a-trous passes, into storage buffers. The light is
//     summed as the legacy RT64 (MIT, DarioSamo) lights a level: sun, eye
//     light, ambient, sky and bounce, in the picture's units;
//   - two full-screen draws in RT64's own command list, over the game's 3D
//     area of the swap chain image, multiply the picture by the result (the
//     light times the surface's colour over the game's shading of it),
//     where the game drew no 2D over it. Each picture pixel casts its own
//     ray and takes the factor from the traced pixels on its surface.
//   - above the game's frame rate RT64 shows several pictures a frame, in
//     between the last frame and this one: each is lit with the frame's
//     light through the camera in between (composite()); tracing runs once
//     a frame.
// Rays are cast through the same mapping RT64 uses to put the game's
// framebuffer in the window (VIRenderer::getViewportAndScissor, and the wider
// projection of "expand"), so the light lines up with what RT64 drew. The
// internal resolution is a fraction of that area, lowered on its own when the
// GPU takes longer than the budget. Shaders: recomp/shaders, compiled with
// RT64's build_shader (CMakeLists.txt).
//
// Environment: HALBERD_PT_STATS=1 logs the time of each stage every 60
// frames; HALBERD_PT_DEBUG=1..13 shows albedo, normals, the factor, sun
// visibility, indirect light, depth, the unfiltered factor, albedo over the
// picture, the picture lit on its left half only (before/after), the colour
// factor, moving (red) / lit (blue) / other (green) surfaces, the light, or
// albedo x light; HALBERD_PT_SCALE=<0.1..1> fixes the internal resolution
// (part of the 3D area's size); HALBERD_PT_BUDGET_MS (default 4) is the GPU
// time it is lowered to fit; HALBERD_PT_FRONT=1/-1/0 is which winding
// primary rays see the front of (0: both); HALBERD_PT_UPSAMPLE=0 upsamples
// bilinearly. The look (see Gpu): HALBERD_PT_SUN, _SUN_RADIUS (degrees),
// _AMBIENT, _EYE, _SKY, _SKY_TINT (how much of the backdrop's hue the sky
// keeps), _TINT (how much the ambient leans toward it), _BOUNCE,
// _BOUNCE_AMBIENT, _EXPOSURE, _CURVE (an exponent on the light), _FLOOR and
// _MAX (the darkest and brightest factor), _SKY_LENGTH (sky rays, part of
// the scene's size).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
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

#include "halberd_shaders/PathTraceComposePS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceComposeVS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceFilterCS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceTemporalCS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceTraceCS.hlsl.spirv.h"
#if defined(_WIN32)
#include "halberd_shaders/PathTraceComposePS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceComposeVS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceFilterCS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceTemporalCS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceTraceCS.hlsl.dxil.h"
#endif
#if defined(__APPLE__)
#include "halberd_shaders/PathTraceComposePS.hlsl.metal.h"
#include "halberd_shaders/PathTraceComposeVS.hlsl.metal.h"
#include "halberd_shaders/PathTraceFilterCS.hlsl.metal.h"
#include "halberd_shaders/PathTraceTemporalCS.hlsl.metal.h"
#include "halberd_shaders/PathTraceTraceCS.hlsl.metal.h"
#endif

#include "halberd.hpp"
#include "path_trace.hpp"
#include "settings.hpp"

namespace {

namespace pt = halberd::pt;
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
constexpr uint32_t kTriLayer = 0x08000000u;
constexpr uint32_t kTriShadowOnly = 0x04000000u;  // a sprite turned to the sun: what casts its shadow
constexpr uint32_t kTriMaterial = 0x03FFFFFFu;

// A captured frame, ready for the GPU (builder thread).
struct Scene {
    std::shared_ptr<const pt::Frame> frame;
    std::vector<float> nodes;          // 16 per node
    std::vector<float> tris;           // 12 per triangle (BVH order)
    std::vector<uint32_t> tri_info;    // 4 per triangle
    std::vector<float> verts;          // 12 per vertex
    std::vector<uint32_t> materials;   // 8 per material
    std::vector<uint32_t> tex_info;    // 4 per texture
    std::vector<uint32_t> texels;
    std::vector<uint32_t> overlay;     // Frame::overlay
    float extent = 1.0f;               // the scene's largest side
    // The light, as aim_sun sets it.
    float sun[3] = {0.0f, 1.0f, 0.0f};  // toward the sun
    float sun_reach = 1e30f;            // how far off something still shades (more or less)
    float fill = 0.0f;                  // light every surface gets, besides the ambient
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

constexpr int kBins = 12;
constexpr uint32_t kLeafMax = 4;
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
                if ((word & kTriLayer) != 0 || (word & (sun ? kTriNoShadow : kTriShadowOnly)) != 0) continue;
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
// All of it changes slowly, or fast in a new place (behind its wipe). On the builder
// thread, frame by frame.
struct SunAim {
    bool set = false;
    float eye[3] = {};
    float turn = 0.0f, turn_goal = 0.0f;  // radians
    int turned_away = 0;                  // frames
    int here = 0;                         // frames in this place
    float reach = 0.0f;                   // log2
    float fill = 0.0f;
    float sun_color[3] = {}, sky_color[3] = {};
};

// The game's light, not too low, turned about the vertical.
void sun_turned(const pt::Frame& f, float by, float* out) {
    constexpr float kLeastHeight = 0.55f;  // over the horizon (its sine)
    float base[3] = {f.sun_dir[0], std::max(std::fabs(f.sun_dir[1]), kLeastHeight), f.sun_dir[2]};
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
    const bool fresh = !aim.set || !(moved < 300.0f * 300.0f);
    std::memcpy(aim.eye, f.camera_pos, sizeof(aim.eye));
    aim.here = fresh ? 0 : aim.here + 1;
    const bool settled = aim.here > 60;
    const float kTurnStep = settled ? 0.04f : 0.4f, kEase = settled ? 0.08f : 0.4f;
    const int away_most = settled ? 20 : 3;

    auto turned = [&](float by, float* out) { sun_turned(f, by, out); };

    struct Point {
        float at[3], normal[3], off;
        bool two_sided;
    };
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
    }
    for (int k = 0; k < 3; k++) {
        aim.sun_color[k] += (f.sun_color[k] - aim.sun_color[k]) * (fresh ? 1.0f : kEase);
        aim.sky_color[k] += (f.sky_color[k] - aim.sky_color[k]) * (fresh ? 1.0f : kEase);
    }
    std::memcpy(s.sun_color, aim.sun_color, sizeof(s.sun_color));
    std::memcpy(s.sky_color, aim.sky_color, sizeof(s.sky_color));
    turned(aim.turn, s.sun);
    s.sun_reach = std::exp2(aim.set ? aim.reach : kFarthest);
    s.fill = aim.fill;
    if (points.size() < 20) return;  // (a black screen, the sky)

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
    aim.turned_away = facing(aim.turn_goal) < kAway || (aim.turn_goal != 0.0f && facing(0.0f) > kTurned + 0.05f) ? aim.turned_away + 1 : 0;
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
    aim.reach = fresh ? goal : aim.reach + (goal - aim.reach) * kEase;
    s.sun_reach = aim.reach > kFarthest - 0.25f ? 1e30f : std::exp2(aim.reach);
    const float fill = std::clamp(kLeastLight - sunny(s.sun_reach) / float(points.size()), 0.0f, kMostFill);
    aim.fill = fresh ? fill : aim.fill + (fill - aim.fill) * kEase;
    s.fill = aim.fill;
    aim.set = true;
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
        if (t.material < f.materials.size() && (f.materials[t.material].flags & (pt::kLit | pt::kLayer)) != 0) continue;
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
// piece turned to the camera. Seen from the sun one would be a line, so what
// casts its shadow is the same piece turned to the sun; and it is lit as
// what it is a picture of, from the camera's side and the sun's.
struct Sprite {
    uint32_t triangle;
    float size;      // of its piece: a ray to the sun starts this far from it (its own shadow is not on it)
    float at[3][3];  // turned to the sun
};
void find_sprites(const pt::Frame& f, const SunAim& aim, std::vector<float>& normals, std::vector<Sprite>& sprites) {
    constexpr float kMostSize = 600.0f, kFacing = 0.985f;
    constexpr size_t kMostTriangles = 8;
    float ahead[3] = {f.clip_from_world[3], f.clip_from_world[7], f.clip_from_world[11]};  // (w grows ahead)
    const float al = std::sqrt(ahead[0] * ahead[0] + ahead[1] * ahead[1] + ahead[2] * ahead[2]);
    const float ah = std::sqrt(ahead[0] * ahead[0] + ahead[2] * ahead[2]);
    float sun[3];
    sun_turned(f, aim.turn, sun);
    const float sh = std::sqrt(sun[0] * sun[0] + sun[2] * sun[2]);
    if (!(al > 0.0f) || !(ah > 1e-3f * al) || !(sh > 1e-3f)) return;
    // A cut-out triangle turned to the camera, all of it or about the vertical.
    auto faces = [&](const pt::Triangle& t) {
        if (t.material >= f.materials.size() || f.materials[t.material].texture < 0) return false;
        if ((f.materials[t.material].flags & (pt::kCutout | pt::kLayer)) != pt::kCutout) return false;
        for (const uint32_t v : t.v) {
            if (v >= f.vertices.size()) return false;
        }
        const float *a = f.vertices[t.v[0]].pos, *b = f.vertices[t.v[1]].pos, *c = f.vertices[t.v[2]].pos;
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), nh = std::sqrt(n[0] * n[0] + n[2] * n[2]);
        if (!(nl > 0.0f) || !std::isfinite(nl)) return false;
        const float across = std::fabs(n[0] * ahead[0] + n[2] * ahead[2]);
        return std::fabs(n[0] * ahead[0] + n[1] * ahead[1] + n[2] * ahead[2]) > kFacing * nl * al ||
               (std::fabs(n[1]) < 0.05f * nl && across > kFacing * nh * ah);
    };
    auto same = [&](uint32_t a, uint32_t b) {
        return std::memcmp(f.vertices[a].pos, f.vertices[b].pos, sizeof(f.vertices[a].pos)) == 0;
    };
    const uint32_t count = uint32_t(f.triangles.size());
    for (uint32_t from = 0, to; from < count; from = to) {
        to = from + 1;
        if (!faces(f.triangles[from])) continue;
        while (to < count && f.triangles[to].material == f.triangles[from].material && faces(f.triangles[to])) {  // one piece
            bool joined = false;
            for (const uint32_t v : f.triangles[to].v) {
                for (const uint32_t o : f.triangles[to - 1].v) joined = joined || same(v, o);
            }
            if (!joined) break;
            to++;
        }
        Box box;
        for (uint32_t i = from; i < to; i++) {
            for (const uint32_t v : f.triangles[i].v) box.grow(f.vertices[v].pos);
        }
        const float x = (box.lo[0] + box.hi[0]) * 0.5f, z = (box.lo[2] + box.hi[2]) * 0.5f;
        const float size = std::max({box.hi[0] - box.lo[0], box.hi[1] - box.lo[1], box.hi[2] - box.lo[2]});
        if (to - from > kMostTriangles || !(size > 0.0f) || size > kMostSize) continue;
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
                for (int j = 0; j < 3; j++) normals[size_t(f.triangles[i].v[k]) * 3 + j] = lit[j] / ll;
            }
            sprites.push_back(p);
        }
    }
}

std::shared_ptr<Scene> prepare(std::shared_ptr<const pt::Frame> frame, SunAim& aim) {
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
        uint32_t alpha_ref;
        std::memcpy(&alpha_ref, &m.alpha_ref, 4);
        scene->materials.insert(scene->materials.end(), {textured ? uint32_t(m.texture) : 0xFFFFFFFFu, m.flags, alpha_ref,
                                                         m.color, m.shade, 0u, 0u, 0u});
        mat_word[i] = i | ((m.flags & pt::kCutout) ? kTriCutout : 0u) | ((m.flags & pt::kNoShadow) ? kTriNoShadow : 0u) |
                      ((m.flags & pt::kTwoSided) ? kTriTwoSided : 0u) | ((m.flags & pt::kLayer) ? kTriLayer : 0u);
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
            d[8 + k] = finite ? v.prev[k] : v.pos[k];
            moved[i] = moved[i] || (finite && std::fabs(v.prev[k] - v.pos[k]) > 1e-3f * (1.0f + std::fabs(v.pos[k])));
        }
        d[11] = 0.0f;
    }

    // Triangles worth tracing: valid indices, finite, with an area.
    std::vector<uint32_t> refs;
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
        boxes[i].grow(a);
        boxes[i].grow(b);
        boxes[i].grow(c);
        for (int k = 0; k < 3; k++) {
            centres[i * 3 + k] = (a[k] + b[k] + c[k]) * (1.0f / 3.0f);
        }
        refs.push_back(i);
    }
    // The sprites once more, turned to the sun: what casts their shadows.
    for (uint32_t i = 0; i < sprites.size(); i++) {
        const uint32_t id = uint32_t(f.triangles.size()) + i;
        const Sprite& s = sprites[i];
        sprite_of[s.triangle] = s.size;
        for (int c = 0; c < 3; c++) {
            boxes[id].grow(s.at[c]);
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
        uint32_t word = (nm != 0 ? mat_word[t.material] : 0u) |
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
        const Box& root = nodes[0].box;
        scene->extent = std::max({root.hi[0] - root.lo[0], root.hi[1] - root.lo[1], root.hi[2] - root.lo[2], 1e-3f});
    }

    if (f.fb_width != 0 && f.fb_height != 0 && f.overlay.size() == size_t(f.fb_width) * f.fb_height) {
        scene->overlay = f.overlay;
    }
    aim_sun(*scene, aim);
    scene->build_ms = ms_since(start);
    return scene;
}

// Builds each frame publish() hands over (about a millisecond each).
class Builder {
public:
    void start() {
        if (thread_.joinable()) {
            return;
        }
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

    // The scene of frame `number`, waiting up to `wait` for it; else the
    // newest one before it (or null).
    std::shared_ptr<Scene> get(uint64_t number, std::chrono::milliseconds wait, double& waited_ms) {
        const Clock::time_point t0 = Clock::now();
        std::unique_lock lock(mutex_);
        auto find = [&]() -> std::shared_ptr<Scene> {
            for (const auto& s : done_) {
                if (s->frame->number == number) {
                    return s;
                }
            }
            return nullptr;
        };
        std::shared_ptr<Scene> s = find();
        if (s == nullptr) {
            cv_.wait_for(lock, wait, [&] { return (s = find()) != nullptr || skipped_ >= number; });
        }
        waited_ms = ms_since(t0);
        if (s != nullptr) {
            return s;
        }
        std::shared_ptr<Scene> older;
        for (const auto& d : done_) {
            if (d->frame->number < number && (older == nullptr || d->frame->number > older->frame->number)) {
                older = d;
            }
        }
        return older;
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
                std::shared_ptr<Scene> s = prepare(f, aim_);
                built = f->number;
                {
                    std::lock_guard lock(mutex_);
                    done_.push_back(std::move(s));
                    while (done_.size() > size_t(pt::kFrameHistory)) {
                        done_.pop_front();
                    }
                    skipped_ = built;
                }
                cv_.notify_all();
            }
        }
    }

    std::thread thread_;
    bool stop_ = false;  // under pt::g_frame_mutex
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<Scene>> done_;
    SunAim aim_;            // (the thread's)
    uint64_t skipped_ = 0;  // every frame up to this one is built or passed over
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
    float picture_world_from_clip[16];
    float picture[4];
    float viewport[4];
    float game_from_pixel[4];
    float tuning[4];
    float tuning2[4];
    uint32_t size[4];
    uint32_t counts[4];
    float window_rect[4];
    float overlay_map[4];
    uint32_t overlay_size[4];
    float compose[4];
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

// Where RT64 put the game's 3D area in the swap chain image, and how its
// pixels map back to the game's framebuffer.
struct Mapping {
    float rect[4];       // the 3D area in window pixels: x, y, width, height
    float to_game[4];    // window -> framebuffer for the 3D: x = [0] + [2] * wx, y = [1] + [3] * wy
    float to_overlay[4]; // window -> framebuffer for 2D (not widened)
};

// How RT64 paces the pictures of a frame (pace_frame).
struct Pace {
    uint64_t workload = 0;
    uint32_t target = 0, original = 0, rest = 0, count = 1;
    int counters = 0;  // of RT64's two sets
};

struct Gpu {
    RT64::Application* app = nullptr;
    plume::RenderDevice* device = nullptr;
    bool vulkan = false;
    std::unique_ptr<RT64::RenderWorker> worker;
    std::unique_ptr<plume::RenderQueryPool> queries;

    plume::RenderDescriptorSetBuilder set_builder;
    std::unique_ptr<plume::RenderDescriptorSet> set;
    std::unique_ptr<plume::RenderPipelineLayout> layout;
    std::unique_ptr<plume::RenderPipeline> trace, temporal, filter;
    plume::RenderDescriptorSetBuilder compose_builder;
    std::unique_ptr<plume::RenderDescriptorSet> compose_set;
    std::unique_ptr<plume::RenderPipelineLayout> compose_layout;
    std::unique_ptr<plume::RenderPipeline> darken, brighten, debug;

    // Scene (default heap, copied from `upload`).
    Buffer nodes, tris, tri_info, verts, materials, tex_info, texels, overlay;
    Buffer upload;
    std::unique_ptr<plume::RenderBuffer> params;  // upload heap
    // Per pixel.
    Buffer gbuffer, noisy, history, filtered, output, aux;
    uint32_t width = 0, height = 0;
    bool sets_dirty = true;

    Builder builder;
    std::shared_ptr<Scene> scene;  // uploaded
    uint64_t frame_index = 0;
    uint32_t parity = 0;
    bool history_valid = false;
    float prev_clip_from_world[16] = {};
    uint64_t prev_number = 0;
    // The pictures of one game frame (above the game's frame rate RT64
    // draws several, in between the frame before and this one): the light
    // traced for the frame is carried to each through its camera.
    bool traced = false;
    uint64_t traced_workload = 0;
    int picture_index = 0;
    Pace pace;
    float camera_before[16] = {};  // the frame before the traced one
    float camera_now[16] = {};
    Params last_params = {};
    Mapping last_map = {};

    int level = kStartLevel;
    float fixed_scale = 0.0f;  // HALBERD_PT_SCALE
    double budget_ms = 4.0;
    double gpu_window[32] = {};
    int gpu_samples = 0;
    int calm_frames = 0;

    bool stats = false;
    uint32_t debug_view = 0;
    float front_sign = 1.0f;
    // The look: the light the legacy RT64 puts on a sunny level as sm64rt
    // sets it up (sun 0.8, ambient 0.2, eye light 0.1, sky 0.35 of the
    // backdrop, bounce 0.7 lit by 0.3 of ambient besides the sun), in the
    // picture's own units; here a wider sun and more light in the shade (soft
    // shadows, the game's bright colours), a curve for contrast and eased
    // brightening.
    float sun = 0.8f, sun_radius = 8.0f, ambient = 0.27f, eye = 0.1f, sky = 0.4f, bounce = 0.7f,
          bounce_ambient = 0.3f, tint = 0.25f, sky_tint = 0.5f, exposure = 0.95f, curve = 1.2f, highlights = 0.5f,
          factor_floor = 0.0f,
          max_factor = 2.0f, sky_length = 0.35f;
    double stat_ms[kQueryCount] = {};
    double stat_wall = 0.0, stat_wait = 0.0, stat_build = 0.0;
    int stat_frames = 0, stat_missed = 0, stat_older = 0, stat_ambiguous = 0, stat_between = 0;
    bool upsample = true;  // HALBERD_PT_UPSAMPLE
    Clock::time_point stat_since = Clock::now();
};

Gpu* g_gpu = nullptr;
bool g_failed = false;

// HALBERD_PT_STATS: says once why a picture is left unlit.
void skipped(Gpu& g, const char* why) {
    g.stat_missed++;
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
    b.end();
    g.set = b.create(device);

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

    plume::RenderDescriptorSetBuilder& cb = g.compose_builder;
    cb.begin();
    cb.addConstantBuffer(1);
    for (uint32_t i = 2; i <= 9; i++) {
        cb.addStructuredBuffer(i);
    }
    cb.end();
    g.compose_set = cb.create(device);
    lb.begin();
    lb.addPushConstant(0, 0, sizeof(uint32_t) * 4, plume::RenderShaderStageFlag::PIXEL);
    lb.addDescriptorSet(cb);
    lb.end();
    g.compose_layout = lb.create(device);

    std::unique_ptr<plume::RenderShader> vs = PT_SHADER(device, format, PathTraceComposeVS, "VSMain");
    std::unique_ptr<plume::RenderShader> ps = PT_SHADER(device, format, PathTraceComposePS, "PSMain");
    if (vs == nullptr || ps == nullptr) {
        return false;
    }
    auto graphics = [&](plume::RenderBlend src, plume::RenderBlend dst, plume::RenderBlend src_alpha,
                        plume::RenderBlend dst_alpha) {
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = g.compose_layout.get();
        desc.vertexShader = vs.get();
        desc.pixelShader = ps.get();
        desc.renderTargetFormat[0] = plume::RenderFormat::B8G8R8A8_UNORM;  // RT64's swap chain
        desc.renderTargetCount = 1;
        plume::RenderBlendDesc& blend = desc.renderTargetBlend[0];
        blend.blendEnabled = true;
        blend.srcBlend = src;
        blend.dstBlend = dst;
        blend.blendOp = plume::RenderBlendOperation::ADD;
        blend.srcBlendAlpha = src_alpha;
        blend.dstBlendAlpha = dst_alpha;
        blend.blendOpAlpha = plume::RenderBlendOperation::ADD;
        return device->createGraphicsPipeline(desc);
    };
    using B = plume::RenderBlend;
    g.darken = graphics(B::DEST_COLOR, B::ZERO, B::ZERO, B::ONE);
    g.brighten = graphics(B::DEST_COLOR, B::ONE, B::ZERO, B::ONE);
    g.debug = graphics(B::SRC_ALPHA, B::INV_SRC_ALPHA, B::ZERO, B::ONE);
    return g.trace && g.temporal && g.filter && g.darken && g.brighten && g.debug;
}

bool init(RT64::Application* app) {
    auto g = std::make_unique<Gpu>();
    g->app = app;
    g->device = app->device.get();
    g->vulkan = app->chosenGraphicsAPI == RT64::UserConfiguration::GraphicsAPI::Vulkan;
    // A direct queue: the same family as RT64's present queue, which reads
    // the results (no ownership transfer of the buffers).
    g->worker = std::make_unique<RT64::RenderWorker>(g->device, "HALBERD path tracing", plume::RenderCommandListType::DIRECT);
    g->queries = g->device->createQueryPool(kQueryCount);
    g->params = g->device->createBuffer(plume::RenderBufferDesc::UploadBuffer(sizeof(Params), plume::RenderBufferFlag::CONSTANT));
    if (!create_pipelines(*g)) {
        fprintf(stderr, "[halberd] path tracing: could not create the shaders' pipelines; off\n");
        return false;
    }
    g->stats = env_number("HALBERD_PT_STATS", 0) != 0;
    g->debug_view = uint32_t(std::clamp(env_number("HALBERD_PT_DEBUG", 0), 0.0, 13.0));
    g->fixed_scale = float(std::clamp(env_number("HALBERD_PT_SCALE", 0), 0.0, 1.0));
    g->budget_ms = std::max(env_number("HALBERD_PT_BUDGET_MS", 4.0), 0.5);
    g->front_sign = float(std::clamp(env_number("HALBERD_PT_FRONT", 1), -1.0, 1.0));
    g->upsample = env_number("HALBERD_PT_UPSAMPLE", 1) != 0;
    auto knob = [](const char* name, float& v) { v = float(env_number(name, v)); };
    knob("HALBERD_PT_SUN", g->sun);
    knob("HALBERD_PT_SUN_RADIUS", g->sun_radius);
    knob("HALBERD_PT_AMBIENT", g->ambient);
    knob("HALBERD_PT_EYE", g->eye);
    knob("HALBERD_PT_SKY", g->sky);
    knob("HALBERD_PT_BOUNCE", g->bounce);
    knob("HALBERD_PT_BOUNCE_AMBIENT", g->bounce_ambient);
    knob("HALBERD_PT_TINT", g->tint);
    knob("HALBERD_PT_SKY_TINT", g->sky_tint);
    knob("HALBERD_PT_EXPOSURE", g->exposure);
    knob("HALBERD_PT_CURVE", g->curve);
    knob("HALBERD_PT_HIGHLIGHTS", g->highlights);
    knob("HALBERD_PT_FLOOR", g->factor_floor);
    knob("HALBERD_PT_MAX", g->max_factor);
    knob("HALBERD_PT_SKY_LENGTH", g->sky_length);
    g->builder.start();
    g_gpu = g.release();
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
    g.sets_dirty = true;
    return true;
}

// Records the copies of a new scene into the worker's list.
void record_upload(Gpu& g, const Scene& s) {
    struct Part {
        Buffer* dst;
        const void* data;
        uint64_t size;
    };
    const Part parts[] = {
        {&g.nodes, s.nodes.data(), s.nodes.size() * 4},
        {&g.tris, s.tris.data(), s.tris.size() * 4},
        {&g.tri_info, s.tri_info.data(), s.tri_info.size() * 4},
        {&g.verts, s.verts.data(), s.verts.size() * 4},
        {&g.materials, s.materials.data(), s.materials.size() * 4},
        {&g.tex_info, s.tex_info.data(), s.tex_info.size() * 4},
        {&g.texels, s.texels.data(), s.texels.size() * 4},
        {&g.overlay, s.overlay.data(), s.overlay.size() * 4},
    };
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
    list->barriers(plume::RenderBarrierStage::COMPUTE | plume::RenderBarrierStage::GRAPHICS, after);
}

void update_sets(Gpu& g) {
    if (!g.sets_dirty) {
        return;
    }
    g.sets_dirty = false;
    auto structured = [&](plume::RenderDescriptorSet* set, uint32_t index, const Buffer& b, uint32_t stride) {
        const plume::RenderBufferStructuredView view(stride);
        set->setBuffer(index, b.buffer.get(), b.size, &view);
    };
    plume::RenderDescriptorSet* s = g.set.get();
    s->setBuffer(0, g.params.get(), sizeof(Params));
    structured(s, 1, g.nodes, 16);
    structured(s, 2, g.tris, 16);
    structured(s, 3, g.tri_info, 16);
    structured(s, 4, g.verts, 16);
    structured(s, 5, g.materials, 16);
    structured(s, 6, g.tex_info, 16);
    structured(s, 7, g.texels, 4);
    structured(s, 8, g.gbuffer, 16);
    structured(s, 9, g.noisy, 16);
    structured(s, 10, g.history, 16);
    structured(s, 11, g.filtered, 16);
    structured(s, 12, g.output, 16);
    structured(s, 13, g.aux, 16);
    plume::RenderDescriptorSet* c = g.compose_set.get();
    c->setBuffer(0, g.params.get(), sizeof(Params));
    structured(c, 1, g.output, 16);
    structured(c, 2, g.overlay, 4);
    structured(c, 3, g.tris, 16);
    structured(c, 4, g.tri_info, 16);
    structured(c, 5, g.verts, 16);
    structured(c, 6, g.materials, 16);
    structured(c, 7, g.tex_info, 16);
    structured(c, 8, g.texels, 4);
}



bool compute_mapping(Gpu& g, const RT64::VI& vi, const pt::Frame& f, plume::RenderFramebuffer* framebuffer, Mapping& m) {
    hlslpp::float2 res_scale;
    bool remove_borders;
    {
        RT64::SharedQueueResources& shared = *g.app->sharedQueueResources;
        std::lock_guard lock(shared.configurationMutex);
        res_scale = shared.resolutionScale;
        remove_borders = shared.enhancementConfig.presentation.removeBlackBorders;
    }
    plume::RenderViewport vp;
    plume::RenderRect sc;
    RT64::VIRenderer::getViewportAndScissor(g.app->swapChain.get(), vi, res_scale, 1, remove_borders, vp, sc);
    const hlslpp::uint2 fb_size = vi.fbSize();
    const float sd_w = remove_borders ? float(fb_size.x) : 320.0f;
    const float sd_h = remove_borders ? float(fb_size.y) : 240.0f;
    if (vp.width <= 0.0f || vp.height <= 0.0f || sd_w <= 0.0f || sd_h <= 0.0f) {
        return false;
    }
    const float ar = float(res_scale.y) > 0.0f ? float(res_scale.x) / float(res_scale.y) : 1.0f;
    const float sx = std::fabs(f.viewport[0]), sy = std::fabs(f.viewport[1]);
    const float tx = f.viewport[2], ty = f.viewport[3];
    const float fbw = float(f.fb_width), fbh = float(f.fb_height);
    if (sx <= 0.0f || sy <= 0.0f || fbw <= 0.0f || fbh <= 0.0f) {
        return false;
    }
    // "expand": a projection whose viewport spans the picture's width is
    // widened (RT64's projection processor); anything else keeps its 4:3 place.
    const bool widened = ar > 1.001f && tx - sx <= 12.0f && tx + sx >= fbw - 12.0f && sx > sy;
    const float centre = widened ? tx : fbw * 0.5f;
    // window -> SD: sd = (w - vp.x) * sd_w / vp.width; game = centre + (sd - centre) * ar
    const float kx = sd_w / vp.width, ky = sd_h / vp.height;
    m.to_game[2] = kx * ar;
    m.to_game[0] = centre + (-vp.x * kx - centre) * ar;
    m.to_game[3] = ky;
    m.to_game[1] = -vp.y * ky;
    const float oc = fbw * 0.5f;
    m.to_overlay[2] = kx * ar;
    m.to_overlay[0] = oc + (-vp.x * kx - oc) * ar;
    m.to_overlay[3] = ky;
    m.to_overlay[1] = -vp.y * ky;
    // The viewport's area, in window pixels (a widened one reaches the
    // sides of the wider picture), cut by the VI's scissor and the image.
    const float span = widened ? sx * ar : sx;
    const float gx0 = std::max(tx - span, widened ? -1e9f : 0.0f), gx1 = std::min(tx + span, widened ? 1e9f : fbw);
    const float gy0 = std::max(ty - sy, 0.0f), gy1 = std::min(ty + sy, fbh);
    float x0 = (gx0 - m.to_game[0]) / m.to_game[2], x1 = (gx1 - m.to_game[0]) / m.to_game[2];
    float y0 = (gy0 - m.to_game[1]) / m.to_game[3], y1 = (gy1 - m.to_game[1]) / m.to_game[3];
    x0 = std::max(x0, vp.x), x1 = std::min(x1, vp.x + vp.width);
    x0 = std::max({x0, float(sc.left), 0.0f});
    y0 = std::max({y0, float(sc.top), 0.0f});
    x1 = std::min({x1, float(sc.right), float(framebuffer->getWidth())});
    y1 = std::min({y1, float(sc.bottom), float(framebuffer->getHeight())});
    x0 = std::floor(x0), y0 = std::floor(y0), x1 = std::ceil(x1), y1 = std::ceil(y1);
    if (x1 - x0 < 8.0f || y1 - y0 < 8.0f) {
        return false;
    }
    m.rect[0] = x0, m.rect[1] = y0, m.rect[2] = x1 - x0, m.rect[3] = y1 - y0;
    if (g.stats) {
        static float last[8] = {};
        const float now[8] = {vp.x, vp.y, vp.width, vp.height, sd_w, sd_h, ar, f.viewport[3]};
        if (std::memcmp(now, last, sizeof(now)) != 0) {
            std::memcpy(last, now, sizeof(now));
            fprintf(stdout,
                    "[halberd] path tracing: picture at %.1f,%.1f %.1fx%.1f (VI %gx%g, widening %.3f%s); viewport "
                    "%.2f %.2f %.2f %.2f, framebuffer %ux%u; lit area %.0f,%.0f %.0fx%.0f\n",
                    vp.x, vp.y, vp.width, vp.height, sd_w, sd_h, ar, widened ? ", 3D widened" : "", f.viewport[0],
                    f.viewport[1], f.viewport[2], f.viewport[3], f.fb_width, f.fb_height, m.rect[0], m.rect[1],
                    m.rect[2], m.rect[3]);
            fflush(stdout);
        }
    }
    return true;
}

// The GPU time of the traced frames (timestamps of our own passes only),
// against the budget: a step down when the median of 32 is over it by a
// quarter (a median: a frame that waited on RT64's own work counts once),
// a step up after 480 frames under 45% of it. Each step is logged.
void step_quality(Gpu& g, double gpu_ms) {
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
    if (median > g.budget_ms * 1.25 && g.level + 1 < kLevelCount) {
        g.level++;
        g.calm_frames = 0;
    } else if (median < g.budget_ms * 0.45 && g.level > 0) {
        if ((g.calm_frames += int(std::size(g.gpu_window))) >= 480) {
            g.level--;
            g.calm_frames = 0;
        }
    } else {
        g.calm_frames = 0;
    }
    if (g.level != before) {
        fprintf(stdout, "[halberd] path tracing: %.2f ms on the GPU (budget %.1f): internal scale %.2f\n", median,
                g.budget_ms, kLevels[g.level].scale);
        fflush(stdout);
    }
}

// Where the pictures of a game frame stand between the frame before (0) and
// it (1). Above the game's frame rate RT64 draws a frame as `count` pictures,
// one every `original` of `target` ticks (its workload queue: displayTicks
// runs after logicalTicks), and the last falls `rest` ticks short of the
// frame, less than one step: 144 pictures a second are 5, 5, 5, 5 and 4 for
// the game's 30, none of them quite at a frame. `rest` is in the weight of
// the picture RT64 drew last, which may be the next frame's already; from
// one frame to the next it is the last one's and `target`, less whole steps,
// so the one can be told from the other.
void pace_frame(Gpu& g, Pace& pace, uint64_t workload) {
    RT64::SharedQueueResources& shared = *g.app->sharedQueueResources;
    uint32_t target, original;
    {
        std::lock_guard lock(shared.configurationMutex);
        target = shared.targetRate;
        original = shared.viOriginalRate;
    }
    int counters = int(shared.interpolatedFramesIndex & 1);
    if (original == 0 || target <= original) {
        pace = {workload, target, original, 0, 1, counters};
        return;
    }
    const float drawn = g.app->workloadQueue->rspProcessor->processCB.curFrameWeight;
    const uint32_t seen = uint32_t(std::lround(std::clamp(1.0f - drawn, 0.0f, 1.0f) * float(target))) % original;
    uint32_t rest = seen, count = 0;
    if (workload > pace.workload && target == pace.target && original == pace.original) {
        const uint32_t before = uint32_t((pace.rest + (workload - pace.workload - 1) * target) % original);
        const uint32_t next = (before + target) % original, after = (next + target) % original;
        if (seen == next || seen == after) {
            rest = next;
            count = (before + target - next) / original;
        }
        // The next frame is drawn already: its set of counters is the other one.
        if (seen == after && seen != next) counters ^= 1;
    }
    uint32_t counted;
    {
        std::lock_guard lock(shared.interpolatedMutex);
        counted = shared.interpolatedFrames[counters].count;
    }
    // (One less than there should be: RT64 leaves one out when it is behind.)
    if (count == 0 || counted + 1 == count) count = std::max(counted, 1u);
    pace = {workload, target, original, rest, count, counters};
}

float picture_weight(Gpu& g, const Pace& pace) {
    if (pace.original == 0 || pace.target <= pace.original) return 1.0f;
    const auto weight = [&](uint32_t picture) {
        const float left = float((pace.count - 1 - std::min(picture, pace.count - 1)) * pace.original + pace.rest);
        return std::clamp(1.0f - left / float(pace.target), 0.0f, 1.0f);
    };
    const uint32_t picture = uint32_t(g.picture_index);
    if (picture == 0) return weight(0);
    uint32_t available;
    bool skipped;
    {
        RT64::SharedQueueResources& shared = *g.app->sharedQueueResources;
        std::lock_guard lock(shared.interpolatedMutex);
        available = shared.interpolatedFrames[pace.counters].available;
        skipped = shared.interpolatedFrames[pace.counters].skipped;
    }
    // The GPU was behind and RT64 left some out: which is not told.
    if (skipped && available >= picture && available + 1 < pace.count) {
        return weight(0) + (weight(pace.count - 1) - weight(0)) * float(picture) / float(available);
    }
    return weight(picture);
}

// Lights the picture in RT64's list, over the 3D area: the traced light
// carried to the picture's camera, upsampled along the scene's triangles
// (PathTraceComposePS).
void composite(Gpu& g, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer, const Mapping& map) {
    Params p = g.last_params;
    const float weight = picture_weight(g, g.pace);
    float camera[16];
    for (int i = 0; i < 16; i++) {
        camera[i] = g.camera_before[i] + (g.camera_now[i] - g.camera_before[i]) * weight;
    }
    invert(camera, p.picture_world_from_clip);
    p.picture[0] = weight;
    p.picture[1] = g.upsample ? 1.0f : 0.0f;
    void* mapped = g.params->map();
    std::memcpy(mapped, &p, sizeof(p));
    const plume::RenderRange written(0, sizeof(p));
    g.params->unmap(0, &written);

    if (g.vulkan) {
        // Our queue's writes, made visible to the draws (Vulkan only; on
        // D3D12 the buffer decays to common and is promoted on use).
        list->barriers(plume::RenderBarrierStage::GRAPHICS,
                       plume::RenderBufferBarrier(g.output.buffer.get(), plume::RenderBufferAccess::READ));
    }
    const plume::RenderViewport viewport(0.0f, 0.0f, float(framebuffer->getWidth()), float(framebuffer->getHeight()));
    const plume::RenderRect scissor(int32_t(map.rect[0]), int32_t(map.rect[1]), int32_t(map.rect[0] + map.rect[2]),
                                    int32_t(map.rect[1] + map.rect[3]));
    list->setViewports(viewport);
    list->setScissors(scissor);
    list->setGraphicsPipelineLayout(g.compose_layout.get());
    list->setGraphicsDescriptorSet(g.compose_set.get(), 0);
    list->setVertexBuffers(0, nullptr, 0, nullptr);
    uint32_t mode[4] = {0, 0, 0, 0};
    if (g.debug_view != 0 && g.debug_view != 9) {
        mode[0] = 2;
        list->setPipeline(g.debug.get());
        list->setGraphicsPushConstants(0, mode);
        list->drawInstanced(3, 1, 0, 0);
    } else {
        list->setPipeline(g.darken.get());
        list->setGraphicsPushConstants(0, mode);
        list->drawInstanced(3, 1, 0, 0);
        mode[0] = 1;
        list->setPipeline(g.brighten.get());
        list->setGraphicsPushConstants(0, mode);
        list->drawInstanced(3, 1, 0, 0);
    }
    // Leave the full image as RT64's VI draw had it (the menu sets its own).
    list->setScissors(plume::RenderRect(0, 0, int32_t(framebuffer->getWidth()), int32_t(framebuffer->getHeight())));
}

}  // namespace

void halberd::pt::render(RT64::Application* app, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer) {
    if (!enabled()) {
        if (g_gpu != nullptr) {
            g_gpu->history_valid = false;
        }
        return;
    }
    if (g_failed || app == nullptr || list == nullptr || framebuffer == nullptr) {
        return;
    }
    if (g_gpu == nullptr && !init(app)) {
        g_failed = true;
        return;
    }
    Gpu& g = *g_gpu;
    const Clock::time_point wall = Clock::now();

    // The captured frame of the picture shown: one drawn into the
    // framebuffer the VI points at. The display-list thread runs ahead, so
    // several kept frames may have drawn there (the game cycles through its
    // framebuffers). RT64's workload ids count the frames as the captures
    // do: the newest capture's number less the newest workload id (read
    // first; RT64 makes the workload after the capture) maps the shown
    // workload to its capture, within a frame, which the framebuffer
    // address settles.
    RT64::PresentQueue& queue = *app->presentQueue;
    const size_t presents = queue.presents.size();
    const uint64_t workload = queue.presents[(size_t(queue.threadCursor) + presents - 1) % presents].workloadId;
    if (workload != g.pace.workload) {
        g.picture_index = 0;
        pace_frame(g, g.pace, workload);
    } else {
        g.picture_index++;
    }
    const RT64::VI& vi = queue.viHistory.top().vi;
    if (!vi.visible()) {
        skipped(g, "the VI shows nothing");
        return;
    }
    const uint64_t newest_workload = app->state->workloadId;
    const std::shared_ptr<const Frame> newest = latest();
    const std::vector<std::shared_ptr<const Frame>> drawn = drawn_into(vi.fbAddress());
    std::shared_ptr<const Frame> frame;
    if (drawn.size() == 1) {
        frame = drawn[0];
    } else if (drawn.size() > 1 && newest != nullptr) {
        g.stat_ambiguous++;
        const double want = double(workload) + (double(newest->number) - double(newest_workload)) - 0.5;
        double best = 1e30;
        for (const auto& d : drawn) {
            const double dist = std::fabs(double(d->number) - want);
            if (dist < best) {
                best = dist;
                frame = d;
            }
        }
    } else if (drawn.empty() && newest != nullptr && newest->color_image == 0) {
        frame = newest;  // a capture that does not say where it drew
    }
    if (frame == nullptr) {
        skipped(g, "no captured frame drew the framebuffer shown");
        return;
    }
    double waited = 0.0;
    std::shared_ptr<Scene> scene = g.builder.get(frame->number, std::chrono::milliseconds(40), waited);
    g.stat_wait += waited;
    if (scene == nullptr || scene->nodes.empty()) {
        skipped(g, scene == nullptr ? "the scene is not built yet" : "the scene has no triangles");
        return;
    }
    if (scene->frame->number != frame->number) {
        g.stat_older++;
    }
    const Frame& f = *scene->frame;

    Mapping map;
    if (!compute_mapping(g, vi, f, framebuffer, map)) {
        skipped(g, "no 3D area (viewport) to light");
        return;
    }
    // Another picture of the frame traced last (in between it and the one
    // before, above the game's frame rate): the light is carried to it.
    if (g.traced && workload == g.traced_workload && scene == g.scene &&
        std::memcmp(&map, &g.last_map, sizeof(map)) == 0) {
        g.stat_between++;
        composite(g, list, framebuffer, map);
        return;
    }
    const Level& level = kLevels[g.level];
    float scale = g.fixed_scale > 0.0f ? g.fixed_scale : level.scale;
    uint32_t w = std::max(8u, uint32_t(std::lround(map.rect[2] * scale)));
    uint32_t h = std::max(8u, uint32_t(std::lround(map.rect[3] * scale)));
    if (uint64_t(w) * h > kMaxPixels) {
        const double k = std::sqrt(double(kMaxPixels) / (double(w) * h));
        w = uint32_t(w * k), h = uint32_t(h * k);
    }
    if (w != g.width || h != g.height) {
        const uint64_t n = uint64_t(w) * h;
        const auto rw = plume::RenderBufferFlag::STORAGE | plume::RenderBufferFlag::UNORDERED_ACCESS;
        ensure(g, g.gbuffer, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, rw);
        ensure(g, g.noisy, n * 16, plume::RenderBufferDesc::DefaultBuffer, rw);
        ensure(g, g.history, n * 4 * 16, plume::RenderBufferDesc::DefaultBuffer, rw);
        ensure(g, g.filtered, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, rw);
        ensure(g, g.output, n * 16, plume::RenderBufferDesc::DefaultBuffer, rw);
        ensure(g, g.aux, n * 2 * 16, plume::RenderBufferDesc::DefaultBuffer, rw);
        g.width = w;
        g.height = h;
        g.history_valid = false;
    }

    plume::RenderCommandList* cl = g.worker->commandList.get();
    cl->begin();
    cl->resetQueryPool(g.queries.get(), 0, kQueryCount);
    cl->writeTimestamp(g.queries.get(), kQueryStart);
    const bool new_scene = scene != g.scene;
    if (new_scene) {
        record_upload(g, *scene);
        g.scene = scene;
    }
    cl->writeTimestamp(g.queries.get(), kQueryUpload);
    update_sets(g);

    // Parameters.
    Params p = {};
    std::memcpy(p.clip_from_world, f.clip_from_world, sizeof(p.clip_from_world));
    invert(f.clip_from_world, p.world_from_clip);
    const bool continuous = g.history_valid;
    std::memcpy(p.prev_clip_from_world, continuous ? g.prev_clip_from_world : f.clip_from_world, sizeof(p.prev_clip_from_world));
    const float sun_radius = g.sun_radius * 3.14159265f / 180.0f;
    std::memcpy(p.sun_dir, scene->sun, sizeof(scene->sun));
    p.picture[3] = scene->sun_reach;
    p.sun_dir[3] = std::tan(sun_radius);
    // The sun has the hue of the game's own light, warmed as the legacy
    // RT64's sun (0.8, 0.75, 0.65); the sky is the backdrop's colour, and
    // the ambient light leans toward its hue.
    auto luma = [](const float* c) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; };
    auto hue = [&](const float* c, float* out) {
        const float l = std::max(luma(c), 1e-3f);
        for (int i = 0; i < 3; i++) out[i] = c[i] / l;
    };
    float sun_hue[3], sky_hue[3];
    hue(scene->sun_color, sun_hue);
    hue(scene->sky_color, sky_hue);
    const float warm[3] = {1.062f, 0.995f, 0.862f};
    const float sky_luma = luma(scene->sky_color);
    for (int i = 0; i < 3; i++) {
        const float tinted = 1.0f + (std::min(sky_hue[i], 2.0f) - 1.0f) * g.tint;
        p.sun_color[i] = g.sun * sun_hue[i] * warm[i];
        p.sky_color[i] = g.sky * (sky_luma + (scene->sky_color[i] - sky_luma) * g.sky_tint);
        p.ambient[i] = (g.ambient + scene->fill) * tinted;
        p.bounce_light[i] = g.bounce_ambient * tinted;
    }
    p.ambient[3] = g.eye;
    p.bounce_light[3] = g.bounce;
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
    p.tuning[0] = g.factor_floor;
    p.tuning[1] = g.exposure;
    p.tuning[2] = 0.2f;
    p.tuning[3] = 1.0f / 12.0f;
    p.tuning2[0] = g.front_sign == 0.0f ? 0.0f : g.front_sign * front_winding(p.world_from_clip);
    p.tuning2[1] = 0.02f;
    p.tuning2[2] = 16.0f;
    p.tuning2[3] = 1.0f / 6.0f;
    p.size[0] = w, p.size[1] = h, p.size[2] = uint32_t(g.frame_index), p.size[3] = continuous ? 1u : 0u;
    p.counts[0] = uint32_t(scene->nodes.size() / 16);
    p.counts[1] = uint32_t(scene->tris.size() / 12);
    const halberd::Settings& settings = halberd::settings();
    p.counts[2] = ((g.fixed_scale > 0.0f || level.bounce_shadow) ? 1u : 0u) |
                  (halberd::texture_filter_active() ? 0u : settings.texture_filter == halberd::TextureFilter::Nearest ? 2u
                   : settings.texture_filter == halberd::TextureFilter::N64 ? 4u : 0u);
    p.counts[3] = g.parity;
    std::memcpy(p.window_rect, map.rect, sizeof(p.window_rect));
    std::memcpy(p.overlay_map, map.to_overlay, sizeof(p.overlay_map));
    p.overlay_size[0] = f.fb_width, p.overlay_size[1] = f.fb_height;
    p.overlay_size[2] = scene->overlay.empty() ? 0u : 1u;
    p.overlay_size[3] = g.debug_view;
    p.compose[0] = g.curve;
    p.picture[2] = g.highlights;
    p.compose[1] = g.debug_view == 8 ? 0.5f : 1.0f;
    p.compose[2] = g.debug_view == 9 ? map.rect[0] + map.rect[2] * 0.5f : 1e9f;
    p.compose[3] = g.max_factor;
    p.overlay_size[3] = g.debug_view == 9 ? 0u : g.debug_view;
    void* mapped = g.params->map();
    std::memcpy(mapped, &p, sizeof(p));
    const plume::RenderRange written(0, sizeof(p));
    g.params->unmap(0, &written);

    // Trace, accumulate, filter.
    const uint32_t gx = (w + 7) / 8, gy = (h + 7) / 8;
    const std::vector<plume::RenderBufferBarrier> rw = {
        {g.gbuffer.buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE},
        {g.noisy.buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE},
        {g.history.buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE},
        {g.filtered.buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE},
        {g.output.buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE},
        {g.aux.buffer.get(), plume::RenderBufferAccess::READ | plume::RenderBufferAccess::WRITE},
    };
    uint32_t pass[4] = {0, 0, 0, 0};
    cl->barriers(plume::RenderBarrierStage::COMPUTE, rw);
    cl->setComputePipelineLayout(g.layout.get());
    cl->setComputeDescriptorSet(g.set.get(), 0);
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
    std::memcpy(g.prev_clip_from_world, f.clip_from_world, sizeof(g.prev_clip_from_world));
    g.history_valid = true;
    g.parity ^= 1u;
    g.frame_index++;

    std::memcpy(g.camera_before, f.prev_clip_from_world, sizeof(g.camera_before));
    std::memcpy(g.camera_now, f.clip_from_world, sizeof(g.camera_now));
    g.last_params = p;
    g.last_map = map;
    g.traced = true;
    g.traced_workload = workload;
    composite(g, list, framebuffer, map);

    step_quality(g, gpu_ms);
    if (g.stats) {
        for (int i = 0; i < kQueryCount; i++) {
            g.stat_ms[i] += stage[i];
        }
        g.stat_wall += ms_since(wall);
        g.stat_build += new_scene ? scene->build_ms : 0.0;
        if (++g.stat_frames == 60) {
            const double n = g.stat_frames;
            fprintf(stdout,
                    "[halberd] path tracing: %ux%u (scale %.2f), %zu triangles, %zu nodes, %zu textures; GPU ms: upload "
                    "%.2f, trace %.2f, temporal %.2f, filter %.2f; render() %.2f ms, waited %.2f ms for the scene, "
                    "built in %.2f ms (builder thread); %d presents without a scene, %d with an older one, %d told apart "
                    "by workload, %d in-between pictures; %.1f pictures/s lit; sun %.2f %.2f %.2f, reach %.0f, fill %.2f\n",
                    w, h, g.fixed_scale > 0.0f ? g.fixed_scale : kLevels[g.level].scale, scene->tris.size() / 12,
                    scene->nodes.size() / 16, scene->tex_info.size() / 4, g.stat_ms[kQueryUpload] / n,
                    g.stat_ms[kQueryTrace] / n, g.stat_ms[kQueryTemporal] / n, g.stat_ms[kQueryFilter] / n,
                    g.stat_wall / n, g.stat_wait / n, g.stat_build / n, g.stat_missed, g.stat_older,
                    g.stat_ambiguous, g.stat_between, (n + g.stat_between) / std::max(ms_since(g.stat_since) / 1000.0, 1e-3), scene->sun[0], scene->sun[1], scene->sun[2],
                    std::min(scene->sun_reach, 99999.0f), scene->fill);
            fflush(stdout);
            std::fill(std::begin(g.stat_ms), std::end(g.stat_ms), 0.0);
            g.stat_wall = g.stat_wait = g.stat_build = 0.0;
            g.stat_frames = g.stat_missed = g.stat_older = g.stat_ambiguous = g.stat_between = 0;
            g.stat_since = Clock::now();
        }
    }
}

void halberd::pt::shutdown() {
    if (g_gpu == nullptr) {
        return;
    }
    g_gpu->builder.stop();
    delete g_gpu;
    g_gpu = nullptr;
}
