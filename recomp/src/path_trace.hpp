// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing ([graphics] path_tracing, Graphics >
// Renderer > Path tracing). RT64 (unmodified) has no path tracer of its own
// in its public code, so HALBERD brings one:
//   - path_trace_capture.cpp, on the display-list thread (send_dl): walks the
//     frame's display lists as the RSP would (F3DEX2, S2DEX2) and rebuilds
//     its 3D scene in world space: triangles, materials, textures, camera;
//   - path_trace_render.cpp, on RT64's present thread (the draw hook): traces
//     that scene on the GPU (compute shaders, any GPU) and lights the
//     picture RT64 drew with the result: sun and sky shadows, bounce light.
// This header is what the two share.

#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace RT64 {
struct Application;
}
namespace plume {
struct RenderCommandList;
struct RenderFramebuffer;
}

namespace halberd::pt {

enum class Wrap : uint8_t { Repeat, Mirror, Clamp };

struct Texture {
    uint16_t width = 0, height = 0;
    Wrap wrap_s = Wrap::Repeat, wrap_t = Wrap::Repeat;
    std::vector<uint32_t> rgba;  // width * height texels, 0xAABBGGRR (red in the low byte)
};

enum MaterialFlags : uint32_t {
    kCutout = 1u << 0,    // alpha compare: texels under alpha_ref are holes (rays pass through)
    kTwoSided = 1u << 1,  // drawn without back-face culling
    kLit = 1u << 2,       // the game lights it (normals are real); else vertex colours are baked shading
    kNoShadow = 1u << 3,  // casts no shadow (translucent, decal)
};

struct Material {
    int32_t texture = -1;         // index into Frame::textures, -1: untextured
    uint32_t flags = 0;
    float alpha_ref = 0.5f;       // kCutout threshold, 0..1
    uint32_t color = 0xFFFFFFFF;  // constant colour the combiner multiplies in (prim/env), 0xAABBGGRR
};

struct Vertex {
    float pos[3];     // world space
    float normal[3];  // world space, unit; the face normal where the game gives none
    float uv[2];      // texture coordinates in repeats of the texture (texel / size)
    uint32_t color;   // vertex colour (or the game's shade for lit ones), 0xAABBGGRR
};

struct Triangle {
    uint32_t v[3];
    uint32_t material;
};

struct Frame {
    uint64_t number = 0;               // counts captured frames
    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;   // the main view's z-buffered 3D scene
    std::vector<Material> materials;
    std::vector<Texture> textures;
    float clip_from_world[16] = {};    // column-major: clip = M * (x, y, z, 1), the main view
    float camera_pos[3] = {};          // world space
    float viewport[4] = {};            // N64 viewport: scale x, y and translate x, y, framebuffer pixels
    uint16_t fb_width = 320, fb_height = 240;  // the game's framebuffer as the VI shows it
    std::vector<uint8_t> overlay;      // fb_width * fb_height: 255 where 2D (or another view) is drawn over the scene
    float sun_dir[3] = {0.3f, 0.8f, 0.5f};  // world space, toward the sun, unit
    float sun_color[3] = {1.0f, 0.95f, 0.85f};
    float sky_color[3] = {0.55f, 0.65f, 0.8f};
};

// Display-list thread (send_dl), before RT64 reads the task: capture it.
void capture(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data);
// Present thread (menu_render.cpp's draw hook), after RT64 drew the picture.
void render(RT64::Application* app, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer);

bool enabled();  // [graphics] path_tracing

// The last whole frame captured, handed from the display-list thread to the
// present thread.
inline std::mutex g_frame_mutex;
inline std::shared_ptr<const Frame> g_frame;
inline void publish(std::shared_ptr<const Frame> frame) {
    std::lock_guard lock(g_frame_mutex);
    g_frame = std::move(frame);
}
inline std::shared_ptr<const Frame> latest() {
    std::lock_guard lock(g_frame_mutex);
    return g_frame;
}

}  // namespace halberd::pt
