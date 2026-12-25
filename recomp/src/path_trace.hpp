// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing ([graphics] path_tracing, Display >
// Renderer > Path tracing). RT64 (unmodified) has no path tracer of its own
// in its public code, so HALBERD brings one:
//   - path_trace_capture.cpp, on the display-list thread (send_dl): walks the
//     frame's display lists as the RSP would (F3DEX2, S2DEX2) and rebuilds
//     its 3D scene in world space: triangles, materials, textures, camera;
//   - path_trace_render.cpp: traces that scene on the GPU (compute shaders,
//     any GPU) and lights the picture with the result, sun and sky shadows
//     and bounce light, while RT64 draws it (picture_tap.hpp).
// This header is what the two share.

#pragma once

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "lighting.hpp"

namespace halberd::tap {
struct Picture;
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
    kGlow = 1u << 5,      // gives off light: never dark itself
    kGlowColors = 1u << 4,  // what has a strong colour in its texture gives off light: `emission`
    kFog = 1u << 7,       // the game's fog is over it: `fog` by each vertex's alpha
    kCloud = 1u << 8,     // the sun goes through it and lights both its sides
    kRound = 1u << 6,     // a flat picture of a ball turned to the camera, with a ball's normals
};

// Material::emission_color of what glows in a deeper shade of its own colour.
constexpr uint32_t kDeeper = 1;
// Or all of the game's light on it, as it is: what has a halo besides.
constexpr uint32_t kOwnShades = 2;

struct Material {
    int32_t texture = -1;         // index into Frame::textures, -1: untextured
    uint32_t flags = 0;
    float alpha_ref = 0.5f;       // kCutout threshold, 0..1
    uint32_t color = 0xFFFFFFFF;  // constant colour the combiner multiplies in (prim/env), 0xAABBGGRR
    uint32_t shade = 0xFFFFFFFF;  // kLit: the game's lights without their direction (ambient + 0.6 x each
                                  // light), the surface's own colour under them; white when the combiner
                                  // ignores the shade. 0xAABBGGRR
    uint32_t fog = 0;             // kFog: its colour, 0xAABBGGRR
    float emission = 0.0f;        // light it gives off to what is around it, times its colour (lava, a lamp)
    uint32_t emission_color = 0;  // that colour, 0xAABBGGRR, 0: the surface's own; kGlow without `emission`: over the surface's own
};

struct Vertex {
    float pos[3];     // world space
    float normal[3];  // world space, unit; the face normal where the game gives none
    float uv[2];      // texture coordinates in repeats of the texture (texel / size)
    uint32_t color;   // vertex colour (or the game's shade for lit ones), 0xAABBGGRR; how much fog in the alpha, with kFog
    float prev[3];    // world space the frame before (the same vertex of the same draw); pos when new
    uint32_t load = ~0u;  // Frame::loads, ~0: not one of the game's vertices
};

// A level's far side is drawn first and without depth, and what is near goes
// over it: often one piece of ground in two, with a straight line between them
// along the path.
enum class Place : uint8_t {
    Scene,     // drawn with depth
    Backdrop,  // without, but part of the scene all the same: it gives off light (lava)
    Far,       // without: lit as the scene is, but nothing else sees it
    Water,     // see-through: only light that comes down on it bounces off
};

struct Triangle {
    uint32_t v[3];
    uint32_t material;
    Place place = Place::Scene;
};

// A vertex as the game loads it: where it is in its model, and which model
// matrix takes it to the world.
struct Load {
    float local[3];
    uint32_t matrix;  // Frame::matrices
    int32_t before;   // the same vertex of the same draw in the frame before (its loads), -1: new
};

// Triangles that give off light, by RT64's count of the frame's triangles
// (three of its faceIndices each).
constexpr float kNoDepth = 100.0f;
struct Shining {
    uint32_t first, count;
    float strength;  // less than 0: of the halo around it (a model's `halo`), and kNoDepth less where it has left no depth
    uint32_t color = 0;  // of the halo, 0xFFBBGGRR; 0: its own
};

// Water, ice and crystals, counted the same way, see-through or not.
struct Mirror {
    uint32_t first, count;
    float shine;  // how much of a mirror it is
    float bends;  // how much of what is behind it is seen through it, out of place (ice, crystals)
    float waves;  // how much its surface moves; below 0: a crystal
    float sky;    // how much of the sky it mirrors
    float fades;  // its corners' alpha: 1 how much of it there is, -1 how much fog is over it, 0 neither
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
    uint64_t workload = 0;             // RT64's number of it
    uint32_t color_image = 0;          // physical address (& 0x3FFFFFF) of the colour image (G_SETCIMG) the scene is drawn into
    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;   // the main view's z-buffered 3D scene
    std::vector<Load> loads;           // in the order the game loads them
    std::vector<float> matrices;       // 16 each: model to world, as the game's (row vectors)
    std::vector<Material> materials;
    std::vector<Texture> textures;
    std::vector<Shining> shining;
    std::vector<Shining> parts;  // the scene by its materials, a number each; less than 0: what the game shades as round (its characters); `color`: which thing (0: the level) and matrix, and 1 << 31: painted without depth
    std::vector<Mirror> mirrors;
    std::vector<Shining> backdrop;     // drawn without depth, behind the rest
    std::vector<Shining> far_side;     // of these, the ones that hide what is behind them; strength 1: lit
    std::vector<Shining> see_through;  // triangles that leave no depth of their own
    std::vector<Shining> floors;       // of these, the level's own, where most of it is such (Dark Star)
    std::vector<Shining> pools;        // and those that lie flat, in any level: water
    std::vector<Glow> glows;           // the strongest first, kMostGlows at most
    float clip_from_world[16] = {};    // column-major: clip = M * (x, y, z, 1), the main view
    float prev_clip_from_world[16] = {};  // the frame before's (this one's after a frame without a scene)
    float camera_pos[3] = {};          // world space
    float looked_at = 0.0f;            // on the planet and the level select: how far from the camera what is chosen is (0: not known)
    float prev_looked_at = 0.0f;       // in the frame before
    float viewport[4] = {};            // N64 viewport: scale x, y and translate x, y, framebuffer pixels
    uint16_t fb_width = 320, fb_height = 240;  // the game's framebuffer as the VI shows it
    float sun_dir[3] = {0.3f, 0.8f, 0.5f};  // world space, toward the sun, unit
    float sun_color[3] = {1.0f, 0.95f, 0.85f};   // the hue of the game's own light (its directional light)
    float sky_color[3] = {0.5f, 0.5f, 0.5f};   // the hue of the backdrop (2D drawn behind the scene), gamma
    float one_color = -1.0f;                     // how much of the light has the sky's colour alone, under 0: to be found out
    bool snow = false;                           // white ground is snow
    lighting::Look look;
    bool sky_found = false;                      // sky_color is the backdrop's (else the default)
};

// Display-list thread (send_dl), before RT64 reads the task: capture it.
// `workload`: the number RT64 will give it.
void capture(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data, uint64_t workload);
// RT64's workload thread (picture_tap.cpp), in the middle of a picture.
void light(const tap::Picture& picture);
void rest();  // the same, while it is off
// As RT64 ends (the draw hook's deinit), its threads done: frees what light() made.
void shutdown();

bool enabled();  // [graphics] path_tracing

// The last whole frames captured (newest first), handed on by the
// display-list thread, which may be a few frames ahead of the drawing.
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
// The frame RT64 numbers `workload`, or null.
inline std::shared_ptr<const Frame> frame_of(uint64_t workload) {
    std::lock_guard lock(g_frame_mutex);
    for (const auto& f : g_frames) {
        if (f != nullptr && f->workload == workload) return f;
    }
    return nullptr;
}
}  // namespace halberd::pt
