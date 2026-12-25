// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: a way into RT64's drawing of a picture, between the solid
// 3D scene and what the game draws over it (flames, smoke, the HUD). RT64
// (unmodified) records each picture into the command list of its workload
// worker through plume's interface; attach() puts one of our own in its
// place that passes everything on and, at that point, hands the picture to
// path tracing (and what else works on the solid scene alone), and once
// more just before the HUD to the effects (picture_effects.hpp). Its depth
// and its camera are the very ones RT64 drew it with.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace RT64 {
struct Application;
struct RenderTarget;
struct WorkloadQueue;
}
namespace plume {
struct RenderCommandList;
struct RenderFramebuffer;
}

namespace halberd::tap {

// Some of the scene's triangles, as RT64 counts them.
struct Triangles {
    uint32_t first, count;
};
// See-through things: the level's own, or all others. The level's are one though
// the game draws the part of it behind Kirby's way before what is on it and the
// part before it after: each blurred by itself, the line where they meet showed.
struct Glass {
    std::vector<Triangles> triangles;
    float nearest = 1e9f, farthest = 0.0f;  // of them from the camera, about
};

// The picture as it stands. On RT64's workload
// thread, while it records. Matrices are column-major (M * (x, y, z, 1)).
struct Picture {
    RT64::Application* app = nullptr;
    RT64::WorkloadQueue* queue = nullptr;      // (the application's, which forgets it before this ends)
    uint32_t window_height = 0;
    plume::RenderCommandList* list = nullptr;  // RT64's own; what is set in it is put back afterwards
    const plume::RenderFramebuffer* framebuffer = nullptr;  // set, with the depth to read (not to write)
    RT64::RenderTarget* color = nullptr;
    RT64::RenderTarget* depth = nullptr;       // 1 where no scene is; DEPTH_READ
    uint64_t workload = 0;                     // RT64's number of the game's frame
    float weight = 1.0f;                       // where between the last game frame (0) and this one (1) it is
    uint32_t rate = 0, original_rate = 0;      // pictures and game frames a second (equal: no pictures in between)
    float width = 0, height = 0;               // of what is drawn into, in its pixels (the texture may be larger)
    float scale_x = 1, scale_y = 1;            // its pixels to one of the game's
    uint32_t game_width = 320;                 // of the game's framebuffer
    uint32_t color_image = 0;                  // its address
    float rect[4] = {};                        // the 3D area in it: left, top, right, bottom
    float off = 0;                             // so far to the right and down the scene's triangles are drawn in it, in
                                               // its pixels (picture_effects.cpp's smaller one: its depths are of one
                                               // pixel of the larger one each, not of the middle of all)
    const std::array<Glass, 2>* glass = nullptr;   // see-through things that are not drawn yet, with depth of field
    std::function<void(size_t)> draw_glass;        // (draws the ones or the others)
    const std::vector<uint32_t>* solid = nullptr;  // the scene's draws (RT64's instanceDrawCallVector)
    bool again = false;                        // more of the scene, drawn over it with the depth cleared: only that
                                               // is in the depth (Kirby, going down over the fade to black)
    bool moving = false;                       // RT64 matched it with the last frame: prev_clip_from_world and its
                                               // vertices' ways (worldVelBuffer) are those since the last picture
    float screen_w = 0, screen_h = 0;          // the game's screen, where RT64's vertices are
    float world_from_target[16] = {};          // (pixel x, pixel y, depth) to the world
    float target_from_clip[6] = {};            // of clip / w: x = [0] + [1] x, y = [2] + [3] y, depth = [4] + [5] z
    float clip_from_world[16] = {};            // the main camera, in between the frames, widened as RT64 does
    float prev_clip_from_world[16] = {};
};

// Right after RT64's setup, before the game draws anything.
void attach(RT64::Application* app);

}  // namespace halberd::tap
