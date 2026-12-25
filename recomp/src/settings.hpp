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
#include <variant>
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

// An effect: its switch, and how strong it is (kept while off).
struct Effect {
    bool on = false;
    int amount = 50;  // percent
    bool operator==(const Effect&) const = default;
};

inline constexpr int kPlayerCount = 4;

enum class Device { Keyboard, Controller, Both, Off };

// How one player plays: on the keyboard, with a controller of their own, on
// both, or not at all. The buttons of the ones not used are kept.
struct PlayerInput {
    Device device = Device::Controller;
    std::string gamepad;  // the controller picked for them (input.cpp, Pad::key; "" the next free one)
    std::array<std::vector<int>, kControlCount> keys;      // per Control, SDL scancodes
    std::array<std::vector<PadInput>, kControlCount> pad;  // per Control
    StickSource stick = StickSource::Left;
    double deadzone = 0.12;
    double rumble = 100.0;      // percent
    bool stick_as_dpad = false;  // (an older file's: load_settings puts the stick on the D-pad's controls instead)
    bool operator==(const PlayerInput&) const = default;
    bool keyboard() const { return device == Device::Keyboard || device == Device::Both; }
    bool controller() const { return device == Device::Controller || device == Device::Both; }
};

struct Settings {
    // [window]
    bool menu_pauses_game = false;  // the game waits while the menu is open (menu.cpp, menu_hold_game)
    int menu_opacity = 75;          // percent, of its window
    int menu_scale = 90;            // percent: its text and controls
    int menu_window_scale = 125;    // percent: its window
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
    bool effects = false;                // Post-Processing, all of it: off keeps the effects as they are set
    bool experimental = false;           // the same for edge bevel, mesh blend and path tracing
    bool path_tracing = false;           // path_trace_*.cpp
    // Effects (picture_effects.cpp), percent.
    Effect ambient_occlusion{false, 25}, bloom{true, 25}, depth_of_field{true, 50}, motion_blur{true, 10}, edge_bevel{false, 100}, mesh_blend{false, 100};
    int bloom_threshold = 72;
    int edge_bevel_width = 25;
    int mesh_blend_width = 25;

    // [audio]
    double volume = 100.0, music_volume = 100.0, effects_volume = 100.0;  // percent
    std::string audio_device;                                              // its name, "" the system's default

    // [online]
    std::string online_name;  // what others see
    int online_players = 1;   // on this PC
    enum class Hud { Own, Shared } online_hud = Hud::Own;  // a game on each PC, or one for all
    enum class Bounds { Room, Stage, Planet, Anywhere } online_bounds = Bounds::Room;  // (Hud::Own)

    // An older file's [enhancements], before they were mods: a mod's switch
    // ("" for the option) or option (mods.cpp, take_old_settings).
    struct OldModSetting {
        std::string mod, option;
        std::variant<bool, double> value;
        bool operator==(const OldModSetting&) const = default;
    };
    std::vector<OldModSetting> old_mods;

    bool infinite_flight = false;       // a cheat of HALBERD's own (cheats.cpp): puffed up, Kirby never tires (game_code.cpp)

    // [enhancements]
    bool remove_black_border = false;   // zoom the black frame out of view (border_zoom.cpp)

    // [japanese]  pictures of the Japanese game (japanese.cpp)
    bool japanese_hud = false, japanese_items = false, japanese_text = false, japanese_title = false;

    // [assets]  the texture packs that are on, the first wins (asset_packs.cpp)
    std::vector<std::string> asset_packs;

    // [mods]  a mod's id -> on (mods.cpp)
    std::vector<std::pair<std::string, bool>> mods;
    // [cheats]  file name (without .toml) in <data>/cheats -> on; [cheat_values] the value picked (cheats.cpp)
    std::vector<std::pair<std::string, bool>> cheats;
    std::vector<std::pair<std::string, int>> cheat_values;

    // [input]
    int connected_ports = 0;                     // 1-4, 0 = auto
    // [input] player_1..4, [keyboard], [controller], and _2 to _4 of those
    std::array<PlayerInput, kPlayerCount> players;
    double axis_threshold = 0.5;

    // [hotkeys]
    std::vector<Hotkey> hotkey_fullscreen;
    std::vector<Hotkey> hotkey_quit;
    std::vector<Hotkey> hotkey_menu;
    std::vector<PadInput> menu_pad;  // a controller's for the same, any player's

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
bool infinite_flight_now();

// One line describing the settings in effect, for the startup log.
std::string settings_summary();


} // namespace halberd

#endif
