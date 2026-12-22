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

#include <condition_variable>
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
    kLayer = 1u << 4,     // a dark see-through layer over the scene (a round shadow): rays see through it,
                          // the picture is lightened back where it lies (texel alpha x vertex alpha)
    kGlow = 1u << 5,      // gives off light: never dark itself
    kRound = 1u << 6,     // a flat picture of a ball turned to the camera, with a ball's normals
};

struct Material {
    int32_t texture = -1;         // index into Frame::textures, -1: untextured
    uint32_t flags = 0;
    float alpha_ref = 0.5f;       // kCutout threshold, 0..1
    uint32_t color = 0xFFFFFFFF;  // constant colour the combiner multiplies in (prim/env), 0xAABBGGRR
    uint32_t shade = 0xFFFFFFFF;  // kLit: the game's lights without their direction (ambient + 0.6 x each
                                  // light), the surface's own colour under them; white when the combiner
                                  // ignores the shade. 0xAABBGGRR
};

struct Vertex {
    float pos[3];     // world space
    float normal[3];  // world space, unit; the face normal where the game gives none
    float uv[2];      // texture coordinates in repeats of the texture (texel / size)
    uint32_t color;   // vertex colour (or the game's shade for lit ones), 0xAABBGGRR
    float prev[3];    // world space the frame before (the same vertex of the same draw); pos when new
    uint32_t load = ~0u;  // Frame::loads, ~0: not one of the game's vertices
};

struct Triangle {
    uint32_t v[3];
    uint32_t material;
};

// A vertex as the game loads it: where it is in its model, and which model
// matrix takes it to the world.
struct Load {
    float local[3];
    uint32_t matrix;  // Frame::matrices
    int32_t before;   // the same vertex of the same draw in the frame before (its loads), -1: new
};

// Light given off by something in the scene (a star, a flame, an attack).
constexpr size_t kMostGlows = 32;
struct Glow {
    float pos[3];
    float body;      // what is nearer than this is the thing itself
    float color[3];  // times how strong it is
    float reach;     // how far it lights
};

struct Frame {
    uint64_t number = 0;               // counts captured frames
    uint32_t color_image = 0;          // physical address (& 0x3FFFFFF) of the colour image (G_SETCIMG) the scene is drawn into
    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;   // the main view's z-buffered 3D scene
    std::vector<Load> loads;           // in the order the game loads them
    std::vector<float> matrices;       // 16 each: model to world, as the game's (row vectors)
    std::vector<Material> materials;
    std::vector<Texture> textures;
    std::vector<Glow> glows;           // the strongest first, kMostGlows at most
    float clip_from_world[16] = {};    // column-major: clip = M * (x, y, z, 1), the main view
    float prev_clip_from_world[16] = {};  // the frame before's (this one's after a frame without a scene)
    float camera_pos[3] = {};          // world space
    float viewport[4] = {};            // N64 viewport: scale x, y and translate x, y, framebuffer pixels
    uint16_t fb_width = 320, fb_height = 240;  // the game's framebuffer as the VI shows it
    std::vector<uint32_t> overlay;     // fb_width * fb_height: where 2D (or another view) is drawn, how many of
                                       // `triangles` were drawn before it: it covers those, not the later ones
    float sun_dir[3] = {0.3f, 0.8f, 0.5f};  // world space, toward the sun, unit
    float sun_color[3] = {1.0f, 0.95f, 0.85f};   // the hue of the game's own light (its directional light)
    float sky_color[3] = {0.55f, 0.65f, 0.8f};   // the hue of the backdrop (2D drawn behind the scene), gamma
    bool sky_found = false;                      // sky_color is the backdrop's (else the default)
};

// Display-list thread (send_dl), before RT64 reads the task: capture it.
void capture(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data);
// Present thread (menu_render.cpp's draw hook), after RT64 drew the picture.
void render(RT64::Application* app, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer);
// Present thread, as RT64 ends (the draw hook's deinit): frees what render() made.
void shutdown();

bool enabled();  // [graphics] path_tracing

// The last whole frames captured (newest first), handed from the display-list
// thread to the present thread. The display-list thread may be several
// frames ahead of the picture RT64 presents: render() picks the one drawn
// into the colour image shown (drawn_into()).
inline constexpr int kFrameHistory = 8;
inline std::mutex g_frame_mutex;
inline std::condition_variable g_frame_cv;  // notified by publish()
inline std::shared_ptr<const Frame> g_frames[kFrameHistory];
inline void publish(std::shared_ptr<const Frame> frame) {
    {
        std::lock_guard lock(g_frame_mutex);
        for (int i = kFrameHistory - 1; i > 0; i--) {
            g_frames[i] = std::move(g_frames[i - 1]);
        }
        g_frames[0] = std::move(frame);
    }
    g_frame_cv.notify_all();
}
inline std::shared_ptr<const Frame> latest() {
    std::lock_guard lock(g_frame_mutex);
    return g_frames[0];
}
// Kept frame `number`, or null.
inline std::shared_ptr<const Frame> kept_frame(uint64_t number) {
    std::lock_guard lock(g_frame_mutex);
    for (const auto& f : g_frames) {
        if (f != nullptr && f->number == number) return f;
    }
    return nullptr;
}
// The kept frames drawn into colour image `address` (& 0x3FFFFFF), newest first.
inline std::vector<std::shared_ptr<const Frame>> drawn_into(uint32_t address) {
    std::lock_guard lock(g_frame_mutex);
    std::vector<std::shared_ptr<const Frame>> found;
    for (const auto& f : g_frames) {
        if (f != nullptr && f->color_image == (address & 0x3FFFFFF)) {
            found.push_back(f);
        }
    }
    return found;
}

}  // namespace halberd::pt
