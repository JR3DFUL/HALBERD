// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: RetroArch slang shader presets (.slangp) as filters
// ([graphics] screen_filter_preset and texture_filter_preset, Graphics >
// Textures), run by librashader (MPL-2.0), which is loaded at run time: a
// build or a system without it plays as before, with the filters off.
//   - presets come from the filters/ folder shipped next to the program and
//     from <data dir>/filters (the player's own, e.g. folders copied from
//     libretro's slang-shaders): texture/ holds the 2D texture filters,
//     screen/ the screen filters, each list in the menu by name;
//   - Screen Filter: on RT64's present thread (the menu's draw hook), the
//     picture RT64 drew into the swap chain image is taken back at the
//     game's resolution and run through the preset into the same image,
//     every presented frame (in-between frames too), before the menu;
//   - 2D Texture Filter: texture_upscale.cpp's worker runs the preset on
//     each texture RT64 dumps, at the preset's own scale, on RT64's device
//     (a queue of its own) and saves the result as a replacement, as the
//     built-in xBRZ (CPU) does.
// Vulkan and Direct3D 12; Metal has neither yet (its drawable cannot be
// read back), and the menu says so.

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace RT64 {
struct Application;
}
namespace plume {
struct RenderCommandList;
struct RenderFramebuffer;
}

namespace halberd::filters {

// The value of texture_filter_preset for the built-in CPU xBRZ.
inline constexpr const char* kXbrzCpu = "xbrz-cpu";

// The built-in CPU pixelation: textures at 1/block of their resolution, in
// sharp blocks of one colour (block 1: every texel sharp).
struct PixelFilter {
    const char* id;    // the value of texture_filter_preset
    const char* name;  // for the menu
    int block;
};
inline constexpr PixelFilter kPixelFilters[] = {
    {"pixel-1", "Pixelated 1:1", 1}, {"pixel-2", "Pixelated 1/2", 2},   {"pixel-4", "Pixelated 1/4", 4},
    {"pixel-8", "Pixelated 1/8", 8}, {"pixel-16", "Pixelated 1/16", 16},
};
// The Pixelated entry of a value, nullptr for any other.
inline const PixelFilter* pixel_filter(const std::string& id) {
    for (const PixelFilter& p : kPixelFilters) {
        if (id == p.id) return &p;
    }
    return nullptr;
}
// True for the 2D texture filters made on the CPU (no shader preset).
inline bool cpu_texture_filter(const std::string& id) {
    return id == kXbrzCpu || pixel_filter(id) != nullptr;
}

// Which list: each has its own subfolder (texture/, screen/) in both folders.
enum class Kind { Texture, Screen };

struct Preset {
    std::string id;              // path in its kind's folder with '/' (the settings value)
    std::string name;            // for the menu
    std::filesystem::path path;
    bool user = false;           // from <data dir>/filters
    int scale = 4;               // as a texture filter: times larger
    uint64_t hash = 0;           // of the id and the file (the texture cache's name)
};

// Main thread, after load_settings: finds the presets, says what is chosen.
void load();
// The presets of a list, by name. rescan() looks again (the menu, on opening).
std::vector<Preset> presets(Kind kind);
void rescan();
// The preset with this id (the settings value): in its own list, else (older
// settings) the other one; a bare file name matches too. False if none.
bool find(Kind kind, const std::string& id, Preset& out);
// <data dir>/filters, with its texture/ and screen/ made.
std::filesystem::path user_folder();

// librashader, loaded the first time a filter needs it: false and why not.
bool library_ready(std::string* why = nullptr);
// --check-filters: librashader loads and reads every shipped preset.
bool check();

// RT64's present thread, each presented frame, before the menu is drawn.
void screen_present(RT64::Application* app, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer);
void screen_shutdown();
// Why the chosen screen filter is not shown (empty when it is, or off).
std::string screen_problem();
// Why presets cannot be texture filters (empty when they can).
std::string texture_problem();
// Set at the start when a filter was turned off because HALBERD closed
// while it was starting (a marker in the data folder).
std::string guard_note(Kind kind);
// The main thread, when HALBERD is about to quit normally: the markers go.
void quitting();

// A preset run on single images, for texture_upscale.cpp's worker thread
// (one thread uses it). open() on RT64's device; run() takes and gives
// RGBA8 pixels, out is (w * scale) x (h * scale).
class ImageFilter {
public:
    ImageFilter();
    ~ImageFilter();
    bool open(RT64::Application* app, const Preset& preset, std::string& why);
    bool run(const uint8_t* rgba, int w, int h, int scale, std::vector<uint8_t>& out, std::string& why);
    void close();
    bool is_open() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace halberd::filters
