// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the user settings file (settings.toml in the data
// directory). See settings.cpp for the file format; the file
// itself explains each setting.

#ifndef HALBERD_SETTINGS_HPP
#define HALBERD_SETTINGS_HPP

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace halberd {

// N64 controls a key or a controller input can be bound to, in the order
// the settings file lists them.
enum class Control : int {
    A, B, Z, Start, L, R,
    DUp, DDown, DLeft, DRight,
    CUp, CDown, CLeft, CRight,
    StickUp, StickDown, StickLeft, StickRight,
    Count
};
inline constexpr int kControlCount = static_cast<int>(Control::Count);
const char* control_name(Control c);   // "a", "dpad_up", "stick_left", ...
uint16_t control_n64_button(Control c);  // libultra CONT_* bit, 0 for stick directions

enum class GfxApi { Auto, Vulkan, D3D12, Metal };
enum class ResolutionMode { Window, Original, Manual };
enum class Msaa { None, X2, X4, X8 };
enum class AspectMode { Original, Expand, Manual };
enum class Filtering { Nearest, Linear, PixelScaling };
enum class TextureFilter { N64, Bilinear, Nearest };   // 3D textures
enum class TextureFilter2D { Same, Nearest, Game };    // 2D images: as 3D, sharp, or as the game sets them
enum class Upscale2D { Original, ScaledOnly, All };
enum class RefreshMode { Original, Display, Manual };
enum class ColorFormat { Auto, Standard, High };
enum class Buffering { Double, Triple };
enum class StickSource { Left, Right, None };

// One game controller input: a button, or an axis pushed one way.
struct PadInput {
    enum class Kind : uint8_t { Button, AxisPositive, AxisNegative };
    Kind kind = Kind::Button;
    int index = 0;  // SDL_GameControllerButton or SDL_GameControllerAxis
    bool operator==(const PadInput&) const = default;
};

// A key combination: modifier mask (kMod*) plus an SDL scancode.
inline constexpr uint8_t kModCtrl = 1;
inline constexpr uint8_t kModAlt = 2;
inline constexpr uint8_t kModShift = 4;
inline constexpr uint8_t kModGui = 8;
struct Hotkey {
    uint8_t mods = 0;
    int scancode = 0;
    std::string text;  // as written in the file, for messages
    bool operator==(const Hotkey&) const = default;
};

struct Settings {
    // [window]
    bool menu_pauses_game = false;  // the game waits while the menu is open (menu.cpp, menu_hold_game)
    int window_width = 960;
    int window_height = 720;
    bool fullscreen = false;
    bool vsync = true;

    // [graphics]
    GfxApi api = GfxApi::Auto;
    ResolutionMode resolution = ResolutionMode::Original;
    double resolution_scale = 2.0;
    int supersampling = 1;
    Msaa msaa = Msaa::None;
    AspectMode aspect_ratio = AspectMode::Original;
    double aspect_ratio_target = 16.0 / 9.0;
    Filtering filtering = Filtering::PixelScaling;
    Upscale2D upscale_2d = Upscale2D::ScaledOnly;
    TextureFilter texture_filter = TextureFilter::N64;
    TextureFilter2D texture_filter_2d = TextureFilter2D::Same;
    bool sharp_distant_textures = true;  // RT64's texture LOD scaling
    int texture_upscale = 4;             // xBRZ (CPU): textures this many times larger (2-6)
    // Shader presets (shader_filters.cpp): ids, paths in a filters folder
    // ("" off; texture_filter_preset also "xbrz-cpu", "pixel-<N>"). Strings: the menu
    // changes them on the present thread, where they are read.
    std::string texture_filter_preset;
    std::string screen_filter_preset;
    RefreshMode refresh_rate = RefreshMode::Original;
    int refresh_rate_target = 60;
    ColorFormat color_format = ColorFormat::Auto;
    Buffering display_buffering = Buffering::Triple;
    bool show_fps = false;
    bool path_tracing = false;           // path_trace_*.cpp

    // [audio]
    double volume = 100.0;  // percent

    // The mods HALBERD comes with: their switches and options, which are
    // [mods] and librecomp's (mods.cpp copies them here). Older files have
    // them in [enhancements].
    bool kirby_speed_enabled = false;
    double kirby_speed = 1.5;           // multiple of Kirby's own speed, 1 to 3 (game_code.cpp)
    int kirby_max_health = 6;           // 1 to 6 (coop.cpp, "health")
    bool infinite_flight = false;       // a cheat of HALBERD's own (cheats.cpp): puffed up, Kirby never tires (game_code.cpp)
    bool crystal_tracker = false;       // the level's crystal shards under the HUD's lives box (crystal_tracker.cpp)
    int boss_battles_more = 0;          // Boss Battles too: 1 Waddle Doo, 2 Adeleine, 4 King Dedede (boss_battles.cpp)
    bool boss_battles_random = false;   // Boss Battles in a new order every run
    bool kirby_colors_on = false;       // the players' Kirby colours (kirby_colors.cpp): each a number in its list
    std::array<int, 4> kirby_colors{};
    bool planets_back = false;          // B on the planet select goes back to the file select (game_code.cpp)
    bool coop = false;                  // a second Kirby on controller 2 (coop.cpp)
    int coop_boss_scale = 100;          // co-op: % of a boss's own health added per extra player
    bool coop_deaths_use_lives = true;  // co-op: a Kirby going down costs a life (none left: back with half the health)
    bool coop_leave_on_unplug = false;  // co-op: a player whose controller is unplugged leaves
    bool coop_friendly_fire = false;    // co-op: a Kirby's ability attacks hurt the other Kirby
    int coop_flight_exhaustion = 100;   // co-op: % of a floating Kirby's tiring added per Kirby on its head (coop.cpp, "ride")

    // [enhancements]
    bool remove_black_border = false;   // zoom the black frame out of view (border_zoom.cpp)

    // [mods]  a mod's id -> on (mods.cpp)
    std::vector<std::pair<std::string, bool>> mods;
    // [cheats]  file name (without .toml) in <data>/cheats -> on; [cheat_values] the value picked (cheats.cpp)
    std::vector<std::pair<std::string, bool>> cheats;
    std::vector<std::pair<std::string, int>> cheat_values;

    // [input]
    int keyboard_port = 1;                       // 1-4, 0 = keyboard off
    int connected_ports = 0;                     // 1-4, 0 = auto

    // [keyboard]  per Control, SDL scancodes
    std::array<std::vector<int>, kControlCount> keys;

    // [controller]
    std::array<std::vector<PadInput>, kControlCount> pad;
    StickSource stick = StickSource::Left;
    double deadzone = 0.12;
    double axis_threshold = 0.5;
    double rumble = 100.0;  // percent
    bool stick_as_dpad = true;  // the stick also presses the D-pad (Kirby walks on the D-pad bits)

    // [hotkeys]
    std::vector<Hotkey> hotkey_fullscreen;
    std::vector<Hotkey> hotkey_quit;
    std::vector<Hotkey> hotkey_menu;

    bool operator==(const Settings&) const = default;
};

// The settings in effect. Filled once by load_settings() on the main thread
// before the runtime starts; read-only afterwards, from any thread.
const Settings& settings();

// The in-game menu (menu.cpp) changes the scalar settings in place, one
// field at a time, on RT64's present thread; other threads read them as
// before. Of the lists, only the bindings ([keyboard] keys, [controller]
// pad) change at run time: the menu changes them holding bindings_mutex(),
// which other threads hold while they read them. Hotkeys never change.
Settings& settings_for_menu();
std::mutex& bindings_mutex();

// The built-in defaults.
const Settings& default_settings();

// Writes the settings that differ between `before` and `after` into `file`,
// replacing only those `key = value` lines (a list over several lines too;
// comments and everything else stay), adding a key under its section if
// the file lacks it. Writes the
// defaults first if the file does not exist. False with `why` on failure.
bool save_settings_changes(const std::filesystem::path& file, const Settings& before, const Settings& after,
                           std::string& why);

// Loads `file`, writing the commented defaults there first if it does not
// exist. Anything unusable (TOML syntax error, unknown key, wrong type, out
// of range, unknown key or button name) is reported on stderr and that
// setting keeps its default. Returns the number of problems reported.
int load_settings(const std::filesystem::path& file);

// Kirby's speed multiple in effect: 1 unless the enhancement is on.
double kirby_speed_now();
bool infinite_flight_now();

// One line describing the settings in effect, for the startup log.
std::string settings_summary();


} // namespace halberd

#endif
