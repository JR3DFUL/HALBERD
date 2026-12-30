// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// settings.toml: the user settings file.
//
// The commented default file below (kDefaultSettings) is the single source
// of the defaults: it is parsed first, then the user's file is applied on
// top, one setting at a time. A setting that cannot be used (wrong type, out
// of range, unknown name) is reported with its line number and keeps its
// default; a file that is not valid TOML is reported and ignored as a
// whole (and left untouched on disk). Unknown sections and keys are
// reported too, so typos do not go unnoticed.
//
// Parsed with toml++ (MIT), which N64ModernRuntime already carries as a
// submodule of its N64Recomp checkout; no new dependency.

#include "settings.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <string_view>
#include <system_error>

#include <SDL2/SDL.h>

#include <toml++/toml.hpp>

namespace halberd {

namespace {

const char kDefaultSettings[] = R"TOML(# halberd-recomp settings
#
# Written with the default values the first time halberd-recomp ran. Edit it
# while the game is closed: it is read once, at startup. Delete it (or any
# line) to get the defaults back. A value that cannot be used is reported on
# the terminal at startup and its default is used instead.

[window]
# Window size in pixels when not fullscreen.
width = 960
height = 720
# Start fullscreen (borderless, desktop resolution). F11 or Alt+Enter
# toggles it while playing (see [hotkeys]). --fullscreen / --windowed on the
# command line override this.
fullscreen = false
# Wait for the display's vertical blank when presenting, so the picture
# never tears. false only takes effect where the driver offers an immediate
# (unsynchronised) present mode.
vsync = true
# The game waits while HALBERD's menu (Esc) is open.
menu_pauses_game = false
# How solid the menu's window is, in percent, 25 to 100.
menu_opacity = 75
# Size of the menu's text and buttons in percent, 50 to 150.
menu_scale = 90
# Size of the menu's window in percent, 50 to 150. Both grow with the game's
# window.
menu_window_scale = 125

[graphics]
# Rendering API: "auto", "vulkan", "d3d12" (Windows only), "metal" (macOS
# only). "auto" picks the platform's preferred one.
api = "auto"
# Internal rendering resolution:
#   "original" - the console's 240 lines, scaled up to the window
#   "window"   - the smallest whole multiple of the game's 240 lines that
#                covers the window height (sharp at any window size)
#   "manual"   - 240 lines times resolution_scale
resolution = "original"
# Used with resolution = "manual": 1.0 to 32.0 (2.0 = 480 lines).
resolution_scale = 2.0
# Supersampling with resolution = "original" or "manual": render this many
# times larger and scale down (1 = off, up to 8).
supersampling = 1
# Multisample anti-aliasing: "none", "2x", "4x", "8x". Falls back to "none"
# if the GPU cannot do the chosen level.
msaa = "none"
# Shape of the picture:
#   "original" - the game's 4:3, with bars on wider windows
#   "expand"   - widescreen: widen the 3D view to fill the window
#   "manual"   - widen to aspect_ratio_target
aspect_ratio = "original"
# Used with aspect_ratio = "manual": a number (1.7778) or "W:H" ("16:9").
aspect_ratio_target = "16:9"
# How the finished picture is scaled to the window: "pixel_scaling"
# (sharp, anti-aliased edges), "linear" (smooth), "nearest" (blocky).
filtering = "pixel_scaling"
# Which 2D images are drawn at the internal resolution instead of the
# console's: "scaled_only" (images the game scales), "all", "original"
# (none; closest to the console).
upscale_2d = "scaled_only"
# Texture filtering for 3D: "n64" (the console's three-point filter),
# "bilinear" (smooth), "nearest" (sharp, blocky texels).
texture_filter = "n64"
# 2D images (HUD, text, menus): "same" (as texture_filter), "nearest"
# (sharp), "game" (as the game sets them).
texture_filter_2d = "same"
# Keep distant textures detailed at high resolutions (false: they blur as
# on the console).
sharp_distant_textures = true
# 2D texture filter: each texture is enlarged with it the first time it is
# drawn and kept in cache/textures in the data directory. "" (off),
# "xbrz-cpu" (xBRZ on the CPU, texture_upscale times larger), "pixel-1",
# "pixel-2", "pixel-4" (Pixelated: sharp blocks at 1/1, 1/2 or 1/4 of the
# texture's resolution), or a shader preset: its path in
# filters/texture (next to the program, or in the data directory), e.g.
# "scalefx.slangp", run at the preset's own scale.
texture_filter_preset = ""
# Used with texture_filter_preset = "xbrz-cpu": 2-6 (times larger).
texture_upscale = 4
# Screen filter, run on the finished picture every frame: "" (off) or a
# preset's path in filters/screen, e.g. "crt-geom.slangp".
screen_filter_preset = ""
# Frame rate: "original" (the game's own, 30 or 60), "display" (the
# monitor's refresh rate, with generated in-between frames), "manual"
# (refresh_rate_target, capped at the monitor's rate).
refresh_rate = "original"
refresh_rate_target = 60
# Precision of the internal colour buffers: "auto", "standard", "high".
color_format = "auto"
# Swap chain buffers: "triple" (smoother) or "double" (less latency).
display_buffering = "triple"
# Show the frame rate in the top left corner: pictures shown per second,
# and the game's own frames per second.
show_fps = false
# Post-Processing: ambient occlusion, bloom, depth of field and motion blur.
# false turns them all off and keeps how each is set.
effects = false
# The same for the experimental ones: edge bevel, mesh blend, path tracing.
experimental = false
# Path tracing: ray traced sun and sky shadows and bounce light on top of
# the game's picture (any GPU; HALBERD's own, RT64 has none yet).
path_tracing = false
# Effects on the 3D picture: on or off, and how much, in percent. Motion blur
# needs a refresh rate above the game's own.
ambient_occlusion_on = false
ambient_occlusion = 25
bloom_on = true
bloom = 25
# How bright something is that blooms: 100 is only what gives off light, less
# takes in more of the picture.
bloom_threshold = 72
depth_of_field_on = true
depth_of_field = 25
edge_bevel_on = false
edge_bevel = 100
# How wide the bevel is.
edge_bevel_width = 25
# Where a piece goes into another one (a block into the ground), the two
# blend into each other, and how wide that is.
mesh_blend_on = false
mesh_blend = 100
mesh_blend_width = 25
motion_blur_on = true
motion_blur = 10

[audio]
# Volume in percent: 0 (mute) to 100 (full), of everything, of the music and
# of the sound effects.
volume = 100
music_volume = 100
effects_volume = 100
# The name of the output device; "" is the system's default.
device = ""

[online]
# Your name, as others in a room see it, and how many players join on this PC
# (1 to 4).
name = ""
players = 1

[enhancements]
# Zoom the picture slightly so the game's black frame is out of view.
remove_black_border = false

[japanese]
# Pictures of the Japanese game in place of the USA game's, from your own ROM
# of it (chosen in the menu, Add-Ons, Asset Packs): its HUD (Display 4), the
# rice ball, its text, its title.
hud = false
items = false
text = false
title = false

[assets]
# Texture packs that are on, by the name of their folder or file in
# "asset_packs" next to this file: the first wins over the others. The
# menu's Add-Ons page (Esc) lists them.
packs = []

[mods]
# Mods from the "mods" folder next to this file, by id: on (true) or off
# (false). The menu's Add-Ons page (Esc) lists them; their options are in
# mod_config. HALBERD's own (co-op, Kirby Tweaks, HUD Tweaks) are
# mods too.

[cheats]
# Cheats from the "cheats" folder next to this file: one .toml file per
# cheat, listed here by file name: on (true) or off (false). The format is
# in docs/modder/codes.md; the menu's Add-Ons page adds them.

[cheat_values]
# The value picked for a cheat that has one to pick.

[input]
# What each player plays with: "keyboard", "controller", "both" or "off".
player_1 = "keyboard"
player_2 = "controller"
player_3 = "controller"
player_4 = "controller"
# Each player's controller: "auto" (the controllers go to the players that
# use one, in the order they are connected), or the one picked on the menu.
gamepad_1 = "auto"
gamepad_2 = "auto"
gamepad_3 = "auto"
gamepad_4 = "auto"
# How many controller ports the game sees as connected: "auto" (each
# keyboard player's port plus every controller connected, also one plugged in
# while the game runs: it joins the game's count as the next player) or
# 1 to 4 (at least that many from the start; a port holding a controller
# always counts too).
connected_ports = "auto"

[keyboard]
# Keys for each N64 control, as lists of SDL key names: "X", "Return",
# "Space", "Left Shift", "Up", "Keypad 8", "F5", ... (the names of
# https://wiki.libsdl.org/SDL2/SDL_Scancode; letters and symbols name the
# key in that position on a US keyboard). [] leaves a control unbound; a key
# may drive several controls. The menu's Controls page (Esc) sets them too,
# as it does [controller]'s. These are player 1's; the others' are in
# [keyboard_2] to [keyboard_4], and what is not there is as player 1's.
a = ["X"]
b = ["C"]
z = ["Z"]
start = ["Return"]
l = ["A"]
r = ["S"]
dpad_up = ["Up", "W"]
dpad_down = ["Down", "S"]
dpad_left = ["Left", "A"]
dpad_right = ["Right", "D"]
c_up = ["I"]
c_down = ["K"]
c_left = ["J"]
c_right = ["L"]
# The control stick, at full deflection. (A and S double as L and R, as in
# HALBERD's native port; Kirby walks with the D-pad.)
stick_up = ["W"]
stick_down = ["S"]
stick_left = ["A"]
stick_right = ["D"]

[controller]
# Player 1's; the others' are in [controller_2] to [controller_4], and what
# is not there is as player 1's (axis_threshold is everyone's).
# Inputs of a game controller for each N64 control, as SDL names, which
# name positions on an Xbox-style pad: buttons "a" (bottom face button),
# "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick",
# "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright",
# "misc1", "paddle1".."paddle4", "touchpad"; triggers "lefttrigger",
# "righttrigger"; stick directions "leftx-", "leftx+", "lefty-" (up),
# "lefty+" (down), and the same for "rightx" / "righty".
a = ["a"]
b = ["x"]
z = ["lefttrigger", "righttrigger"]
start = ["start"]
l = ["leftshoulder"]
r = ["rightshoulder"]
# (Kirby walks with the D-pad, never with the stick: here either does.)
dpad_up = ["dpup", "lefty-"]
dpad_down = ["dpdown", "lefty+"]
dpad_left = ["dpleft", "leftx-"]
dpad_right = ["dpright", "leftx+"]
c_up = ["y", "righty-"]
c_down = ["righty+"]
c_left = ["rightx-"]
c_right = ["b", "rightx+"]
# Digital inputs that push the control stick fully (the analog stick below
# is separate and always active).
stick_up = []
stick_down = []
stick_left = []
stick_right = []
# Analog stick that drives the N64 control stick: "left", "right", "none".
stick = "left"
# Stick dead zone, as a fraction of full travel (0.0 to 0.9).
deadzone = 0.12
# How far a trigger or stick direction bound to a button must be pushed to
# press it (0.1 to 1.0).
axis_threshold = 0.5
# Rumble strength in percent (0 turns rumble off).
rumble = 100

[hotkeys]
# Key combinations: an SDL key name, optionally prefixed with "Ctrl+",
# "Alt+", "Shift+" or "Gui+" (Cmd / Windows key). A hotkey without a
# modifier whose key is also bound in [keyboard] is disabled (the game keeps
# the key); with a modifier, the game does not see the key while the
# combination is held.
fullscreen = ["F11", "Alt+Return"]
quit = ["Ctrl+Q"]
# Opens and closes the in-game settings menu, on the keyboard and on any
# controller. Changes made there are saved to this file.
menu = ["Escape"]
menu_pad = ["back"]
)TOML";

const char* const kControlNames[kControlCount] = {
    "a", "b", "z", "start", "l", "r",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
    "c_up", "c_down", "c_left", "c_right",
    "stick_up", "stick_down", "stick_left", "stick_right",
};

// libultra CONT_* bits.
const uint16_t kControlBits[kControlCount] = {
    0x8000, 0x4000, 0x2000, 0x1000, 0x0020, 0x0010,
    0x0800, 0x0400, 0x0200, 0x0100,
    0x0008, 0x0004, 0x0002, 0x0001,
    0, 0, 0, 0,
};

template <typename T>
struct EnumName {
    const char* name;
    T value;
};

const EnumName<GfxApi> kApiNames[] = {
    {"auto", GfxApi::Auto}, {"vulkan", GfxApi::Vulkan}, {"d3d12", GfxApi::D3D12}, {"metal", GfxApi::Metal}};
const EnumName<ResolutionMode> kResolutionNames[] = {
    {"window", ResolutionMode::Window}, {"original", ResolutionMode::Original}, {"manual", ResolutionMode::Manual}};
const EnumName<Msaa> kMsaaNames[] = {
    {"none", Msaa::None}, {"2x", Msaa::X2}, {"4x", Msaa::X4}, {"8x", Msaa::X8}};
const EnumName<halberd::Settings::Hud> kHudNames[] = {{"own", halberd::Settings::Hud::Own}, {"shared", halberd::Settings::Hud::Shared}};
const EnumName<halberd::Settings::Bounds> kBoundsNames[] = {
    {"room", halberd::Settings::Bounds::Room},
    {"stage", halberd::Settings::Bounds::Stage},
    {"planet", halberd::Settings::Bounds::Planet},
    {"anywhere", halberd::Settings::Bounds::Anywhere},
};
const EnumName<AspectMode> kAspectNames[] = {
    {"original", AspectMode::Original}, {"expand", AspectMode::Expand}, {"manual", AspectMode::Manual}};
const EnumName<TextureFilter> kTextureFilterNames[] = {
    {"n64", TextureFilter::N64}, {"bilinear", TextureFilter::Bilinear}, {"nearest", TextureFilter::Nearest}};
const EnumName<TextureFilter2D> kTextureFilter2DNames[] = {
    {"same", TextureFilter2D::Same}, {"nearest", TextureFilter2D::Nearest}, {"game", TextureFilter2D::Game}};
const EnumName<Filtering> kFilteringNames[] = {
    {"pixel_scaling", Filtering::PixelScaling}, {"linear", Filtering::Linear}, {"nearest", Filtering::Nearest}};
const EnumName<Upscale2D> kUpscaleNames[] = {
    {"scaled_only", Upscale2D::ScaledOnly}, {"all", Upscale2D::All}, {"original", Upscale2D::Original}};
const EnumName<RefreshMode> kRefreshNames[] = {
    {"original", RefreshMode::Original}, {"display", RefreshMode::Display}, {"manual", RefreshMode::Manual}};
const EnumName<ColorFormat> kColorNames[] = {
    {"auto", ColorFormat::Auto}, {"standard", ColorFormat::Standard}, {"high", ColorFormat::High}};
const EnumName<Buffering> kBufferingNames[] = {
    {"triple", Buffering::Triple}, {"double", Buffering::Double}};
const EnumName<StickSource> kStickNames[] = {
    {"left", StickSource::Left}, {"right", StickSource::Right}, {"none", StickSource::None}};
const EnumName<Device> kDeviceNames[] = {
    {"keyboard", Device::Keyboard}, {"controller", Device::Controller}, {"both", Device::Both}, {"off", Device::Off}};

// Where each player's settings are.
constexpr const char* kPlayerNames[kPlayerCount] = {"player_1", "player_2", "player_3", "player_4"};
constexpr const char* kGamepadNames[kPlayerCount] = {"gamepad_1", "gamepad_2", "gamepad_3", "gamepad_4"};
constexpr const char* kKeyboardSections[kPlayerCount] = {"keyboard", "keyboard_2", "keyboard_3", "keyboard_4"};
constexpr const char* kControllerSections[kPlayerCount] = {"controller", "controller_2", "controller_3", "controller_4"};

template <typename T, size_t N>
const char* enum_name(const EnumName<T> (&names)[N], T v) {
    for (const auto& n : names) {
        if (n.value == v) {
            return n.name;
        }
    }
    return "?";
}

template <typename T, size_t N>
std::string enum_choices(const EnumName<T> (&names)[N]) {
    std::string s;
    for (size_t i = 0; i < N; i++) {
        s += (i == 0 ? "" : i + 1 == N ? " or " : ", ");
        s += '"';
        s += names[i].name;
        s += '"';
    }
    return s;
}

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return r;
}

std::string trim(std::string_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) b++;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) e--;
    return std::string(s.substr(b, e - b));
}

std::string fmt_double(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%g", v);
    return buf;
}

// SDL key name -> scancode, with a few common spellings SDL does not know.
int parse_key_name(const std::string& name) {
    static const std::pair<const char*, const char*> kAliases[] = {
        {"enter", "Return"}, {"esc", "Escape"}, {"spacebar", "Space"},
        {"lshift", "Left Shift"}, {"rshift", "Right Shift"},
        {"lctrl", "Left Ctrl"}, {"rctrl", "Right Ctrl"},
        {"lalt", "Left Alt"}, {"ralt", "Right Alt"},
    };
    std::string n = trim(name);
    if (n.empty()) {
        return SDL_SCANCODE_UNKNOWN;
    }
    std::string ln = lower(n);
    for (const auto& [alias, real] : kAliases) {
        if (ln == alias) {
            n = real;
            break;
        }
    }
    return static_cast<int>(SDL_GetScancodeFromName(n.c_str()));
}

bool parse_pad_input(const std::string& raw, PadInput& out) {
    std::string n = lower(trim(raw));
    if (n.empty()) {
        return false;
    }
    char sign = n.back();
    if (sign == '+' || sign == '-') {
        std::string axis_name = n.substr(0, n.size() - 1);
        SDL_GameControllerAxis axis = SDL_GameControllerGetAxisFromString(axis_name.c_str());
        if (axis == SDL_CONTROLLER_AXIS_INVALID) {
            return false;
        }
        out.kind = sign == '+' ? PadInput::Kind::AxisPositive : PadInput::Kind::AxisNegative;
        out.index = axis;
        return true;
    }
    SDL_GameControllerButton button = SDL_GameControllerGetButtonFromString(n.c_str());
    if (button != SDL_CONTROLLER_BUTTON_INVALID) {
        out.kind = PadInput::Kind::Button;
        out.index = button;
        return true;
    }
    // Triggers only go one way, so they need no sign.
    SDL_GameControllerAxis axis = SDL_GameControllerGetAxisFromString(n.c_str());
    if (axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
        out.kind = PadInput::Kind::AxisPositive;
        out.index = axis;
        return true;
    }
    return false;
}

std::string pad_input_name(const PadInput& in) {
    if (in.kind == PadInput::Kind::Button) {
        const char* n = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(in.index));
        return n != nullptr ? n : "?";
    }
    const char* n = SDL_GameControllerGetStringForAxis(static_cast<SDL_GameControllerAxis>(in.index));
    std::string s = n != nullptr ? n : "?";
    if (in.index != SDL_CONTROLLER_AXIS_TRIGGERLEFT && in.index != SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
        s += in.kind == PadInput::Kind::AxisPositive ? "+" : "-";
    }
    return s;
}

bool parse_hotkey(const std::string& raw, Hotkey& out) {
    static const std::pair<const char*, uint8_t> kMods[] = {
        {"ctrl", kModCtrl}, {"control", kModCtrl},
        {"alt", kModAlt}, {"option", kModAlt},
        {"shift", kModShift},
        {"gui", kModGui}, {"cmd", kModGui}, {"command", kModGui}, {"super", kModGui},
        {"win", kModGui}, {"meta", kModGui},
    };
    out = Hotkey{};
    out.text = trim(raw);
    std::string rest = out.text;
    for (;;) {
        size_t plus = rest.find('+');
        if (plus == std::string::npos || plus == 0) {
            break;
        }
        std::string head = lower(trim(rest.substr(0, plus)));
        bool is_mod = false;
        for (const auto& [name, bit] : kMods) {
            if (head == name) {
                out.mods |= bit;
                is_mod = true;
                break;
            }
        }
        if (!is_mod) {
            break;
        }
        rest = rest.substr(plus + 1);
    }
    out.scancode = parse_key_name(rest);
    return out.scancode != SDL_SCANCODE_UNKNOWN;
}

// Applies one parsed TOML document to a Settings, reporting what it cannot use.
class Loader {
public:
    Loader(const toml::table& root, std::string label, Settings& s, bool quiet)
        : root_(root), label_(std::move(label)), s_(s), quiet_(quiet) {}

    int run() {
        window();
        graphics();
        audio();
        enhancements();
        japanese();
        assets();
        mods();
        cheats();
        input();
        keyboard();
        controller();
        hotkeys();
        report_unknown();
        return problems_;
    }

private:
    const toml::table& root_;
    std::string label_;
    Settings& s_;
    bool quiet_;
    int problems_ = 0;
    std::set<std::string> known_;

    void problem(const toml::node* n, const std::string& msg) {
        problems_++;
        if (quiet_) {
            return;
        }
        if (n != nullptr && n->source().begin.line != 0) {
            fprintf(stderr, "[halberd] %s:%u: %s\n", label_.c_str(), n->source().begin.line, msg.c_str());
        } else {
            fprintf(stderr, "[halberd] %s: %s\n", label_.c_str(), msg.c_str());
        }
    }

    const toml::node* find(const char* section, const char* key) {
        known_.insert(std::string(section) + "." + key);
        const toml::node* sec = root_.get(section);
        if (sec == nullptr || !sec->is_table()) {
            return nullptr;
        }
        return sec->as_table()->get(key);
    }

    static std::string where(const char* section, const char* key) {
        return std::string("[") + section + "] " + key;
    }

    void bad(const toml::node* n, const char* section, const char* key, const std::string& why,
             const std::string& dflt) {
        problem(n, where(section, key) + ": " + why + "; using the default (" + dflt + ")");
    }

    void get_bool(const char* section, const char* key, bool& out) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        if (!n->is_boolean()) {
            bad(n, section, key, "expected true or false", out ? "true" : "false");
            return;
        }
        out = n->as_boolean()->get();
    }

    void get_int(const char* section, const char* key, int& out, int lo, int hi) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        int64_t v = 0;
        if (n->is_integer()) {
            v = n->as_integer()->get();
        } else if (n->is_floating_point() && std::floor(n->as_floating_point()->get()) == n->as_floating_point()->get()) {
            v = static_cast<int64_t>(n->as_floating_point()->get());
        } else {
            bad(n, section, key, "expected a whole number", std::to_string(out));
            return;
        }
        if (v < lo || v > hi) {
            bad(n, section, key, std::to_string(v) + " is outside " + std::to_string(lo) + " to " + std::to_string(hi),
                std::to_string(out));
            return;
        }
        out = static_cast<int>(v);
    }

    bool number(const toml::node* n, double& v) {
        if (n->is_integer()) {
            v = static_cast<double>(n->as_integer()->get());
            return true;
        }
        if (n->is_floating_point()) {
            v = n->as_floating_point()->get();
            return std::isfinite(v);
        }
        return false;
    }

    void get_double(const char* section, const char* key, double& out, double lo, double hi) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        double v = 0;
        if (!number(n, v)) {
            bad(n, section, key, "expected a number", fmt_double(out));
            return;
        }
        if (v < lo || v > hi) {
            bad(n, section, key, fmt_double(v) + " is outside " + fmt_double(lo) + " to " + fmt_double(hi),
                fmt_double(out));
            return;
        }
        out = v;
    }

    void get_string(const char* section, const char* key, std::string& out) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        if (!n->is_string()) {
            bad(n, section, key, "expected a name in quotes", "\"" + out + "\"");
            return;
        }
        out = trim(n->as_string()->get());
    }

    template <typename T, size_t N>
    void get_enum(const char* section, const char* key, T& out, const EnumName<T> (&names)[N]) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        std::string dflt = std::string("\"") + enum_name(names, out) + "\"";
        if (!n->is_string()) {
            bad(n, section, key, "expected one of " + enum_choices(names), dflt);
            return;
        }
        std::string v = lower(trim(n->as_string()->get()));
        for (const auto& e : names) {
            if (v == e.name) {
                out = e.value;
                return;
            }
        }
        bad(n, section, key, "\"" + n->as_string()->get() + "\" is not one of " + enum_choices(names), dflt);
    }

    // A list of strings, each converted by `conv`; any bad element rejects
    // the whole list, which then keeps its default (`desc` renders one).
    template <typename T, typename Conv, typename Desc>
    void get_list(const char* section, const char* key, std::vector<T>& out, const char* what, Conv conv,
                  Desc desc) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        std::string dflt = "[";
        for (const T& v : out) {
            dflt += (dflt.size() > 1 ? ", \"" : "\"") + desc(v) + "\"";
        }
        dflt += "]";
        std::vector<T> parsed;
        auto convert_one = [&](const toml::node& e) -> bool {
            if (!e.is_string()) {
                bad(&e, section, key, std::string("expected ") + what + " names in quotes", dflt);
                return false;
            }
            T v{};
            if (!conv(e.as_string()->get(), v)) {
                bad(&e, section, key, "unknown " + std::string(what) + " \"" + e.as_string()->get() + "\"", dflt);
                return false;
            }
            parsed.push_back(v);
            return true;
        };
        if (n->is_string()) {  // a single name without brackets is accepted too
            if (!convert_one(*n)) return;
        } else if (n->is_array()) {
            for (const toml::node& e : *n->as_array()) {
                if (!convert_one(e)) return;
            }
        } else {
            bad(n, section, key, std::string("expected a list of ") + what + " names, e.g. [\"...\"]", dflt);
            return;
        }
        out = std::move(parsed);
    }

    void window() {
        get_int("window", "width", s_.window_width, 160, 16384);
        get_int("window", "height", s_.window_height, 120, 16384);
        get_bool("window", "fullscreen", s_.fullscreen);
        get_bool("window", "vsync", s_.vsync);
        get_bool("window", "menu_pauses_game", s_.menu_pauses_game);
        get_int("window", "menu_opacity", s_.menu_opacity, 25, 100);
        get_int("window", "menu_scale", s_.menu_scale, 50, 150);
        get_int("window", "menu_window_scale", s_.menu_window_scale, 50, 150);
    }

    // An effect's switch and strength; an older file has the strength alone, 0 for off.
    void get_effect(const std::string& key, Effect& out) {
        const std::string on = key + "_on";
        if (find("graphics", key.c_str()) == nullptr) return get_bool("graphics", on.c_str(), out.on);
        int amount = out.amount;
        get_int("graphics", key.c_str(), amount, 0, 100);
        out.on = amount > 0;
        if (amount > 0) out.amount = amount;
        get_bool("graphics", on.c_str(), out.on);
    }

    void graphics() {
        const char* g = "graphics";
        get_enum(g, "api", s_.api, kApiNames);
        get_enum(g, "resolution", s_.resolution, kResolutionNames);
        get_double(g, "resolution_scale", s_.resolution_scale, 1.0, 32.0);
        get_int(g, "supersampling", s_.supersampling, 1, 8);
        get_enum(g, "msaa", s_.msaa, kMsaaNames);
        get_enum(g, "aspect_ratio", s_.aspect_ratio, kAspectNames);
        aspect_target(g, "aspect_ratio_target", s_.aspect_ratio_target);
        get_enum(g, "filtering", s_.filtering, kFilteringNames);
        get_enum(g, "upscale_2d", s_.upscale_2d, kUpscaleNames);
        get_enum(g, "texture_filter", s_.texture_filter, kTextureFilterNames);
        get_enum(g, "texture_filter_2d", s_.texture_filter_2d, kTextureFilter2DNames);
        get_bool(g, "sharp_distant_textures", s_.sharp_distant_textures);
        get_int(g, "texture_upscale", s_.texture_upscale, 0, 6);
        get_string(g, "texture_filter_preset", s_.texture_filter_preset);
        // Pixelated 1/8 and 1/16 were removed: the nearest left.
        if (s_.texture_filter_preset == "pixel-8" || s_.texture_filter_preset == "pixel-16") {
            s_.texture_filter_preset = "pixel-4";
        }
        get_string(g, "screen_filter_preset", s_.screen_filter_preset);
        // Older files: texture_upscale = 2-6 was xBRZ on, 0 off.
        if (find(g, "texture_filter_preset") == nullptr && find(g, "texture_upscale") != nullptr) {
            s_.texture_filter_preset = s_.texture_upscale >= 2 ? "xbrz-cpu" : "";
        }
        if (s_.texture_upscale < 2) s_.texture_upscale = 4;
        get_bool(g, "remove_black_border", s_.remove_black_border);  // older files; now [enhancements]
        // Older files: three_point_filtering = true/false, when texture_filter is not there.
        if (find(g, "three_point_filtering") != nullptr && find(g, "texture_filter") == nullptr) {
            bool three_point = s_.texture_filter != TextureFilter::Bilinear;
            get_bool(g, "three_point_filtering", three_point);
            s_.texture_filter = three_point ? TextureFilter::N64 : TextureFilter::Bilinear;
        }
        get_enum(g, "refresh_rate", s_.refresh_rate, kRefreshNames);
        get_int(g, "refresh_rate_target", s_.refresh_rate_target, 10, 1000);
        get_enum(g, "color_format", s_.color_format, kColorNames);
        get_enum(g, "display_buffering", s_.display_buffering, kBufferingNames);
        get_bool(g, "show_fps", s_.show_fps);
        get_bool(g, "effects", s_.effects);
        s_.experimental = s_.effects;  // (older files: one switch for both)
        get_bool(g, "experimental", s_.experimental);
        get_bool(g, "path_tracing", s_.path_tracing);
        known_.insert("graphics.tilt_shift");  // (older files)
        get_effect("ambient_occlusion", s_.ambient_occlusion);
        get_effect("bloom", s_.bloom);
        get_int(g, "bloom_threshold", s_.bloom_threshold, 0, 100);
        get_effect("edge_bevel", s_.edge_bevel);
        get_int(g, "edge_bevel_width", s_.edge_bevel_width, 1, 100);
        get_effect("mesh_blend", s_.mesh_blend);
        get_int(g, "mesh_blend_width", s_.mesh_blend_width, 1, 100);
        get_effect("depth_of_field", s_.depth_of_field);
        get_effect("motion_blur", s_.motion_blur);

        if (s_.supersampling > 1 && s_.resolution == ResolutionMode::Window) {
            problem(find(g, "supersampling"),
                    "[graphics] supersampling only works with resolution = \"original\" or \"manual\"; ignored");
        }
        double base = s_.resolution == ResolutionMode::Manual ? s_.resolution_scale : 1.0;
        if (s_.resolution != ResolutionMode::Window && base * s_.supersampling > 32.0) {
            problem(find(g, "supersampling"),
                    "[graphics] resolution_scale x supersampling exceeds 32; using supersampling = 1");
            s_.supersampling = 1;
        }
    }

    void aspect_target(const char* section, const char* key, double& out) {
        const toml::node* n = find(section, key);
        if (n == nullptr) return;
        double v = 0;
        if (n->is_string()) {
            std::string t = trim(n->as_string()->get());
            size_t colon = t.find(':');
            double w = 0;
            double h = 0;
            if (colon != std::string::npos) {
                try {
                    w = std::stod(t.substr(0, colon));
                    h = std::stod(t.substr(colon + 1));
                } catch (...) {
                    w = h = 0;
                }
            }
            if (w <= 0 || h <= 0) {
                bad(n, section, key, "expected a number or \"W:H\"", fmt_double(out));
                return;
            }
            v = w / h;
        } else if (!number(n, v)) {
            bad(n, section, key, "expected a number or \"W:H\"", fmt_double(out));
            return;
        }
        if (v < 0.5 || v > 5.0) {
            bad(n, section, key, fmt_double(v) + " is outside 0.5 to 5", fmt_double(out));
            return;
        }
        out = v;
    }

    void audio() {
        get_double("audio", "volume", s_.volume, 0.0, 100.0);
        get_double("audio", "music_volume", s_.music_volume, 0.0, 100.0);
        get_double("audio", "effects_volume", s_.effects_volume, 0.0, 100.0);
        get_string("audio", "device", s_.audio_device);
        get_string("online", "name", s_.online_name);
        get_int("online", "players", s_.online_players, 1, 4);
        get_enum("online", "hud", s_.online_hud, kHudNames);
        get_enum("online", "bounds", s_.online_bounds, kBoundsNames);
    }

    void enhancements() {
        const char* e = "enhancements";
        {  // older files: what became Kirby Tweaks and HUD Tweaks
            double speed = 1.5;
            get_double(e, "kirby_speed", speed, 1.0, 3.0);
            bool on = find(e, "kirby_speed") != nullptr && speed != 1.0;  // (at first there was only the speed)
            get_bool(e, "kirby_speed_enabled", on);
            get_bool(e, "infinite_flight", s_.infinite_flight);
            s_.infinite_flight = s_.infinite_flight && on;  // (it was part of it)
            bool crystals = false;
            get_bool(e, "crystal_tracker", crystals);
            s_.old_mods = {{"halberd_kirby_tweaks", "", on}, {"halberd_kirby_tweaks", "speed", speed},
                           {"halberd_hud_tweaks", "", crystals}};
        }
        known_.insert("enhancements.widescreen_objects");  // older files: now always on
        known_.insert("enhancements.menus_4_3");  // older files: menus are always widescreen now
        known_.insert("enhancements.cutscenes_4_3");  // older files: cutscenes always keep their 4:3 picture now
        {  // and Co-Op
            bool coop = false, friendly_fire = false;
            bool scaled = true, tire = true;  // (at first there were no numbers for these two)
            get_bool(e, "coop", coop);
            get_bool(e, "coop_friendly_fire", friendly_fire);
            get_bool(e, "coop_boss_health", scaled);
            get_bool(e, "coop_riders_tire", tire);
            int boss_health = scaled ? 100 : 0, exhaustion = tire ? 100 : 0;
            get_int(e, "coop_boss_scale", boss_health, 0, 400);
            get_int(e, "coop_flight_exhaustion", exhaustion, 0, 400);
            const std::string id = "halberd_co_op";
            s_.old_mods.push_back({id, "", coop});
            s_.old_mods.push_back({id, "friendly_fire", friendly_fire});
            s_.old_mods.push_back({id, "boss_health", static_cast<double>(boss_health)});
            s_.old_mods.push_back({id, "flight_exhaustion", static_cast<double>(exhaustion)});
        }
        bool cutscenes = true;  // older files' coop_cutscenes: partners are always in cutscenes now
        get_bool(e, "coop_cutscenes", cutscenes);
        get_bool(e, "remove_black_border", s_.remove_black_border);
    }

    void japanese() {
        const char* j = "japanese";
        get_bool(j, "hud", s_.japanese_hud);
        get_bool(j, "items", s_.japanese_items);
        get_bool(j, "text", s_.japanese_text);
        get_bool(j, "title", s_.japanese_title);
    }

    void assets() {
        const toml::node* n = find("assets", "packs");
        if (n == nullptr) return;
        if (!n->is_array()) {
            bad(n, "assets", "packs", "expected a list of names in quotes", "[]");
            return;
        }
        for (const toml::node& pack : *n->as_array()) {
            if (const auto name = pack.value<std::string>(); name && std::find(s_.asset_packs.begin(), s_.asset_packs.end(), *name) == s_.asset_packs.end()) {
                s_.asset_packs.push_back(*name);
            }
        }
    }

    // Any key: a mod's id, a cheat's file name. Ones that are not there are
    // kept (and saved back) as they are.
    void named_switches(const char* section, std::vector<std::pair<std::string, bool>>& out) {
        known_.insert(std::string(section) + ".*");  // the section is known even when empty
        const toml::node* sec = root_.get(section);
        if (sec == nullptr || !sec->is_table()) return;
        for (const auto& [key, node] : *sec->as_table()) {
            const std::string name(key.str());
            known_.insert(std::string(section) + "." + name);
            if (!node.is_boolean()) {
                problem(&node, std::string("[") + section + "] " + name + ": expected true or false; ignored");
                continue;
            }
            if (std::none_of(out.begin(), out.end(), [&](const auto& e) { return e.first == name; })) {
                out.emplace_back(name, node.as_boolean()->get());
            }
        }
    }

    void mods() {
        named_switches("mods", s_.mods);
    }

    void cheats() {
        named_switches("cheats", s_.cheats);
        named_switches("patches", s_.cheats);  // older files' name for them
        known_.insert("cheat_values.*");
        const toml::node* sec = root_.get("cheat_values");
        if (sec == nullptr || !sec->is_table()) return;
        for (const auto& [key, node] : *sec->as_table()) {
            const std::string name(key.str());
            known_.insert("cheat_values." + name);
            if (const auto v = node.value<int64_t>(); node.is_integer() && v && *v >= 0 && *v <= 0xFFFF) {
                s_.cheat_values.emplace_back(name, static_cast<int>(*v));
            } else {
                problem(&node, "[cheat_values] " + name + ": expected a whole number from 0 to 65535; ignored");
            }
        }
    }

    void input() {
        // Older files: the one port the keyboard plays on (0: none).
        if (find("input", "keyboard_port") != nullptr) {
            int port = 1;
            get_int("input", "keyboard_port", port, 0, 4);
            for (int p = 0; p < kPlayerCount; p++) s_.players[p].device = p == port - 1 ? Device::Keyboard : Device::Controller;
        }
        for (int p = 0; p < kPlayerCount; p++) {
            get_enum("input", kPlayerNames[p], s_.players[p].device, kDeviceNames);
            get_string("input", kGamepadNames[p], s_.players[p].gamepad);
            if (lower(trim(s_.players[p].gamepad)) == "auto") s_.players[p].gamepad.clear();
        }
        known_.insert("input.controllers_share_keyboard_port");  // older files; controllers never share now
        const toml::node* n = find("input", "connected_ports");
        if (n != nullptr) {
            std::string dflt = s_.connected_ports == 0 ? "\"auto\"" : std::to_string(s_.connected_ports);
            if (n->is_string() && lower(trim(n->as_string()->get())) == "auto") {
                s_.connected_ports = 0;
            } else if (n->is_integer() && n->as_integer()->get() >= 1 && n->as_integer()->get() <= 4) {
                s_.connected_ports = static_cast<int>(n->as_integer()->get());
            } else {
                bad(n, "input", "connected_ports", "expected \"auto\" or 1 to 4", dflt);
            }
        }
    }

    // Player 1's first: what the others' sections leave out is as theirs.
    void keyboard() {
        for (int p = 0; p < kPlayerCount; p++) {
            PlayerInput& player = s_.players[p];
            if (p > 0) player.keys = s_.players[0].keys;
            for (int c = 0; c < kControlCount; c++) {
                get_list(kKeyboardSections[p], kControlNames[c], player.keys[c], "key",
                         [](const std::string& name, int& sc) {
                             sc = parse_key_name(name);
                             return sc != SDL_SCANCODE_UNKNOWN;
                         },
                         [](int sc) { return std::string(SDL_GetScancodeName(static_cast<SDL_Scancode>(sc))); });
            }
        }
    }

    void controller() {
        for (int p = 0; p < kPlayerCount; p++) {
            PlayerInput& player = s_.players[p];
            const char* section = kControllerSections[p];
            if (p > 0) {
                const PlayerInput own = player;
                player = s_.players[0];
                player.device = own.device;
                player.gamepad = own.gamepad;
                player.keys = own.keys;
            }
            for (int c = 0; c < kControlCount; c++) {
                get_list(section, kControlNames[c], player.pad[c], "controller input",
                         [](const std::string& name, PadInput& in) { return parse_pad_input(name, in); },
                         pad_input_name);
            }
            get_enum(section, "stick", player.stick, kStickNames);
            get_double(section, "deadzone", player.deadzone, 0.0, 0.9);
            get_double(section, "rumble", player.rumble, 0.0, 100.0);
            get_bool(section, "stick_as_dpad", player.stick_as_dpad);
        }
        get_double("controller", "axis_threshold", s_.axis_threshold, 0.1, 1.0);
    }

    void hotkeys() {
        auto conv = [](const std::string& name, Hotkey& hk) { return parse_hotkey(name, hk); };
        auto desc = [](const Hotkey& hk) { return hk.text; };
        get_list("hotkeys", "fullscreen", s_.hotkey_fullscreen, "key", conv, desc);
        get_list("hotkeys", "quit", s_.hotkey_quit, "key", conv, desc);
        get_list("hotkeys", "menu", s_.hotkey_menu, "key", conv, desc);
        get_list("hotkeys", "menu_pad", s_.menu_pad, "controller input",
                 [](const std::string& name, PadInput& in) { return parse_pad_input(name, in); }, pad_input_name);
    }

    void report_unknown() {
        for (const auto& [sec_key, sec_node] : root_) {
            std::string sec(sec_key.str());
            if (!sec_node.is_table()) {
                problem(&sec_node, "\"" + sec + "\" is not a [section]; ignored");
                continue;
            }
            bool section_known = false;
            for (const auto& k : known_) {
                if (k.compare(0, sec.size() + 1, sec + ".") == 0) {
                    section_known = true;
                    break;
                }
            }
            if (!section_known) {
                problem(&sec_node, "unknown section [" + sec + "]; ignored");
                continue;
            }
            for (const auto& [key, node] : *sec_node.as_table()) {
                if (known_.count(sec + "." + std::string(key.str())) == 0) {
                    problem(&node, "unknown setting " + where(sec.c_str(), std::string(key.str()).c_str()) +
                                       "; ignored");
                }
            }
        }
    }
};

Settings g_settings;

// Parses `text`; on a syntax error prints it and returns false.
bool parse_toml(const std::string& text, const std::string& label, toml::table& out) {
    try {
        out = toml::parse(text, label);
        return true;
    } catch (const toml::parse_error& e) {
        fprintf(stderr, "[halberd] %s:%u:%u: %s\n", label.c_str(), e.source().begin.line,
                e.source().begin.column, std::string(e.description()).c_str());
        return false;
    }
}

Settings make_defaults() {
    Settings s;
    toml::table t;
    if (!parse_toml(kDefaultSettings, "built-in default settings", t)) {
        return s;
    }
    if (Loader(t, "built-in default settings", s, false).run() != 0) {
        fprintf(stderr, "[halberd] internal error: the built-in default settings have problems (above)\n");
    }
    return s;
}

// A hotkey without modifiers on a key the game uses would steal that key
// from the game: drop it.
int drop_conflicting_hotkeys(Settings& s, const char* what, std::vector<Hotkey>& list) {
    int problems = 0;
    for (auto it = list.begin(); it != list.end();) {
        int conflict = -1;
        if (it->mods == 0) {
            for (const PlayerInput& player : s.players) {
                for (int c = 0; c < kControlCount && conflict < 0; c++) {
                    if (std::find(player.keys[c].begin(), player.keys[c].end(), it->scancode) != player.keys[c].end()) {
                        conflict = c;
                    }
                }
            }
        }
        if (conflict >= 0) {
            fprintf(stderr,
                    "[halberd] settings: [hotkeys] %s \"%s\" is also the [keyboard] %s key; the game keeps it "
                    "and the hotkey is disabled (add a modifier, e.g. \"Alt+%s\")\n",
                    what, it->text.c_str(), kControlNames[conflict], it->text.c_str());
            problems++;
            it = list.erase(it);
        } else {
            ++it;
        }
    }
    return problems;
}

} // namespace

const char* control_name(Control c) {
    int i = static_cast<int>(c);
    return (i >= 0 && i < kControlCount) ? kControlNames[i] : "?";
}

uint16_t control_n64_button(Control c) {
    int i = static_cast<int>(c);
    return (i >= 0 && i < kControlCount) ? kControlBits[i] : 0;
}

const Settings& settings() {
    return g_settings;
}

Settings& settings_for_menu() {
    return g_settings;
}

std::mutex& bindings_mutex() {
    static std::mutex m;
    return m;
}

const Settings& default_settings() {
    static const Settings d = make_defaults();
    return d;
}

namespace {
// Up to 0.3.9, Linux in a language with a decimal comma wrote 4.5 as 4,5.0 or
// 4,5, and such a file could not be read again. True if there were any.
bool mend_commas(std::string& text) {
    static const std::regex number(R"(^([ \t]*[A-Za-z0-9_-]+[ \t]*=[ \t]*-?[0-9]+),([0-9]+)(\.0)?([ \t]*(#.*)?\r?)$)");
    std::stringstream in(text);
    std::string out;
    bool any = false;
    for (std::string line; std::getline(in, line);) {
        std::smatch m;
        if (std::regex_match(line, m, number)) {
            line = m[1].str() + "." + m[2].str() + m[4].str();
            any = true;
        }
        out += line + "\n";
    }
    if (any) text = out;
    return any;
}
} // namespace

int load_settings(const std::filesystem::path& file) {
    g_settings = make_defaults();
    const std::string label = file.string();

    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        if (file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path(), ec);
        }
        std::ofstream out(file, std::ios::binary);
        out << kDefaultSettings;
        out.close();
        if (out) {
            fprintf(stdout, "[halberd] settings: wrote the defaults to %s\n", label.c_str());
        } else {
            fprintf(stderr, "[halberd] settings: could not write %s; using the defaults\n", label.c_str());
        }
        return 0;
    }

    std::ifstream in(file, std::ios::binary);
    if (!in) {
        fprintf(stderr, "[halberd] settings: cannot read %s; using the defaults\n", label.c_str());
        return 1;
    }
    std::stringstream buf;
    buf << in.rdbuf();
    std::string text = buf.str();
    in.close();
    if (mend_commas(text)) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        fprintf(stdout, "[halberd] settings: decimal commas in %s are points again\n", label.c_str());
    }

    toml::table t;
    if (!parse_toml(text, label, t)) {
        fprintf(stderr, "[halberd] settings: %s is not valid TOML (above); using the defaults for everything "
                        "(the file is left as it is)\n", label.c_str());
        return 1;
    }
    int problems = Loader(t, label, g_settings, false).run();
    problems += drop_conflicting_hotkeys(g_settings, "fullscreen", g_settings.hotkey_fullscreen);
    problems += drop_conflicting_hotkeys(g_settings, "quit", g_settings.hotkey_quit);
    problems += drop_conflicting_hotkeys(g_settings, "menu", g_settings.hotkey_menu);
    // Older files have the stick press the D-pad by a switch of its own
    // (stick_as_dpad): now it is bound to it, once and for all.
    if (const Settings before = g_settings; std::any_of(before.players.begin(), before.players.end(), [](const PlayerInput& p) { return p.stick_as_dpad; })) {
        constexpr int kDpad = 6, kStickKeys = 14;  // the first of each four controls: up, down, left, right
        using Kind = PadInput::Kind;
        for (PlayerInput& p : g_settings.players) {
            if (!std::exchange(p.stick_as_dpad, false)) continue;
            for (int i = 0; i < 4; i++) {
                for (const int key : p.keys[kStickKeys + i]) {
                    if (std::find(p.keys[kDpad + i].begin(), p.keys[kDpad + i].end(), key) == p.keys[kDpad + i].end()) p.keys[kDpad + i].push_back(key);
                }
                if (p.stick == StickSource::None) continue;
                PadInput in;
                in.kind = i == 0 || i == 2 ? Kind::AxisNegative : Kind::AxisPositive;
                const bool right = p.stick == StickSource::Right;
                in.index = i < 2 ? (right ? SDL_CONTROLLER_AXIS_RIGHTY : SDL_CONTROLLER_AXIS_LEFTY) : (right ? SDL_CONTROLLER_AXIS_RIGHTX : SDL_CONTROLLER_AXIS_LEFTX);
                if (std::find(p.pad[kDpad + i].begin(), p.pad[kDpad + i].end(), in) == p.pad[kDpad + i].end()) p.pad[kDpad + i].push_back(in);
            }
        }
        if (std::string why; !save_settings_changes(file, before, g_settings, why)) fprintf(stderr, "[halberd] settings: %s\n", why.c_str());
    }
    fprintf(stdout, "[halberd] settings: %s (%d problem%s)\n", label.c_str(), problems, problems == 1 ? "" : "s");
    return problems;
}

namespace {

struct Change {
    const char* section;
    std::string key;  // as written in the file (quoted if it is not a bare TOML key)
    std::string value;
};

// A patch name as a TOML key: bare if it can be, else quoted.
std::string key_text(const std::string& name) {
    bool bare = !name.empty();
    for (char c : name) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) bare = false;
    }
    if (bare) {
        return name;
    }
    std::string q = "\"";
    for (char c : name) {
        if (c == '"' || c == '\\') q += '\\';
        q += c;
    }
    return q + "\"";
}

std::string quoted(const char* s) {
    return std::string("\"") + s + "\"";
}

// Any text as a TOML basic string.
std::string toml_string(const std::string& s) {
    std::string t = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') t += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) t += c;
    }
    return t + "\"";
}

// A list of names as a TOML array of strings: ["X", "Left Shift"].
std::string name_list(const std::vector<std::string>& names) {
    std::string t = "[";
    for (const std::string& n : names) {
        t += t.size() > 1 ? ", \"" : "\"";
        for (char c : n) {
            if (c == '"' || c == '\\') t += '\\';
            t += c;
        }
        t += '"';
    }
    return t + "]";
}

std::string key_list(const std::vector<int>& keys) {
    std::vector<std::string> names;
    for (int sc : keys) names.emplace_back(SDL_GetScancodeName(static_cast<SDL_Scancode>(sc)));
    return name_list(names);
}

std::string pad_list(const std::vector<PadInput>& inputs) {
    std::vector<std::string> names;
    for (const PadInput& in : inputs) names.push_back(pad_input_name(in));
    return name_list(names);
}

// A float that stays a float in TOML ("2.0", not "2").
std::string float_text(double v) {
    std::string t = fmt_double(v);
    return t.find_first_of(".e") == std::string::npos ? t + ".0" : t;
}

std::string ratio_text(double r) {
    static const std::pair<const char*, double> kRatios[] = {
        {"4:3", 4.0 / 3.0}, {"16:10", 16.0 / 10.0}, {"16:9", 16.0 / 9.0}, {"21:9", 21.0 / 9.0}, {"32:9", 32.0 / 9.0},
    };
    for (const auto& [text, value] : kRatios) {
        if (std::fabs(r - value) < 1e-6) {
            return quoted(text);
        }
    }
    return float_text(r);
}

std::vector<Change> setting_changes(const Settings& a, const Settings& b) {
    std::vector<Change> out;
    auto add = [&](bool differs, const char* section, const char* key, std::string value) {
        if (differs) {
            out.push_back({section, key, std::move(value)});
        }
    };
    auto boolean = [](bool v) { return std::string(v ? "true" : "false"); };
    add(a.fullscreen != b.fullscreen, "window", "fullscreen", boolean(b.fullscreen));
    add(a.vsync != b.vsync, "window", "vsync", boolean(b.vsync));
    add(a.menu_pauses_game != b.menu_pauses_game, "window", "menu_pauses_game", boolean(b.menu_pauses_game));
    add(a.menu_opacity != b.menu_opacity, "window", "menu_opacity", std::to_string(b.menu_opacity));
    add(a.menu_scale != b.menu_scale, "window", "menu_scale", std::to_string(b.menu_scale));
    add(a.menu_window_scale != b.menu_window_scale, "window", "menu_window_scale", std::to_string(b.menu_window_scale));
    add(a.api != b.api, "graphics", "api", quoted(enum_name(kApiNames, b.api)));
    add(a.resolution != b.resolution, "graphics", "resolution", quoted(enum_name(kResolutionNames, b.resolution)));
    add(a.resolution_scale != b.resolution_scale, "graphics", "resolution_scale", float_text(b.resolution_scale));
    add(a.supersampling != b.supersampling, "graphics", "supersampling", std::to_string(b.supersampling));
    add(a.msaa != b.msaa, "graphics", "msaa", quoted(enum_name(kMsaaNames, b.msaa)));
    add(a.aspect_ratio != b.aspect_ratio, "graphics", "aspect_ratio", quoted(enum_name(kAspectNames, b.aspect_ratio)));
    add(a.aspect_ratio_target != b.aspect_ratio_target, "graphics", "aspect_ratio_target",
        ratio_text(b.aspect_ratio_target));
    add(a.filtering != b.filtering, "graphics", "filtering", quoted(enum_name(kFilteringNames, b.filtering)));
    add(a.upscale_2d != b.upscale_2d, "graphics", "upscale_2d", quoted(enum_name(kUpscaleNames, b.upscale_2d)));
    add(a.texture_filter != b.texture_filter, "graphics", "texture_filter",
        quoted(enum_name(kTextureFilterNames, b.texture_filter)));
    add(a.texture_filter_2d != b.texture_filter_2d, "graphics", "texture_filter_2d",
        quoted(enum_name(kTextureFilter2DNames, b.texture_filter_2d)));
    add(a.sharp_distant_textures != b.sharp_distant_textures, "graphics", "sharp_distant_textures",
        boolean(b.sharp_distant_textures));
    add(a.texture_upscale != b.texture_upscale, "graphics", "texture_upscale", std::to_string(b.texture_upscale));
    add(a.texture_filter_preset != b.texture_filter_preset, "graphics", "texture_filter_preset",
        toml_string(b.texture_filter_preset));
    add(a.screen_filter_preset != b.screen_filter_preset, "graphics", "screen_filter_preset",
        toml_string(b.screen_filter_preset));
    add(a.window_width != b.window_width, "window", "width", std::to_string(b.window_width));
    add(a.window_height != b.window_height, "window", "height", std::to_string(b.window_height));
    add(a.refresh_rate != b.refresh_rate, "graphics", "refresh_rate", quoted(enum_name(kRefreshNames, b.refresh_rate)));
    add(a.refresh_rate_target != b.refresh_rate_target, "graphics", "refresh_rate_target",
        std::to_string(b.refresh_rate_target));
    add(a.color_format != b.color_format, "graphics", "color_format", quoted(enum_name(kColorNames, b.color_format)));
    add(a.display_buffering != b.display_buffering, "graphics", "display_buffering",
        quoted(enum_name(kBufferingNames, b.display_buffering)));
    add(a.show_fps != b.show_fps, "graphics", "show_fps", boolean(b.show_fps));
    add(a.effects != b.effects, "graphics", "effects", boolean(b.effects));
    add(a.experimental != b.experimental || a.effects != b.effects, "graphics", "experimental", boolean(b.experimental));  // (an older file has none)
    add(a.path_tracing != b.path_tracing, "graphics", "path_tracing", boolean(b.path_tracing));
    add(a.ambient_occlusion.on != b.ambient_occlusion.on, "graphics", "ambient_occlusion_on", boolean(b.ambient_occlusion.on));
    add(a.ambient_occlusion.amount != b.ambient_occlusion.amount, "graphics", "ambient_occlusion", std::to_string(b.ambient_occlusion.amount));
    add(a.bloom.on != b.bloom.on, "graphics", "bloom_on", boolean(b.bloom.on));
    add(a.bloom.amount != b.bloom.amount, "graphics", "bloom", std::to_string(b.bloom.amount));
    add(a.edge_bevel.on != b.edge_bevel.on, "graphics", "edge_bevel_on", boolean(b.edge_bevel.on));
    add(a.edge_bevel.amount != b.edge_bevel.amount, "graphics", "edge_bevel", std::to_string(b.edge_bevel.amount));
    add(a.edge_bevel_width != b.edge_bevel_width, "graphics", "edge_bevel_width", std::to_string(b.edge_bevel_width));
    add(a.mesh_blend.on != b.mesh_blend.on, "graphics", "mesh_blend_on", boolean(b.mesh_blend.on));
    add(a.mesh_blend.amount != b.mesh_blend.amount, "graphics", "mesh_blend", std::to_string(b.mesh_blend.amount));
    add(a.mesh_blend_width != b.mesh_blend_width, "graphics", "mesh_blend_width", std::to_string(b.mesh_blend_width));
    add(a.bloom_threshold != b.bloom_threshold, "graphics", "bloom_threshold", std::to_string(b.bloom_threshold));
    add(a.depth_of_field.on != b.depth_of_field.on, "graphics", "depth_of_field_on", boolean(b.depth_of_field.on));
    add(a.depth_of_field.amount != b.depth_of_field.amount, "graphics", "depth_of_field", std::to_string(b.depth_of_field.amount));
    add(a.motion_blur.on != b.motion_blur.on, "graphics", "motion_blur_on", boolean(b.motion_blur.on));
    add(a.motion_blur.amount != b.motion_blur.amount, "graphics", "motion_blur", std::to_string(b.motion_blur.amount));
    const auto keys_text = [](const std::vector<Hotkey>& list) {
        std::vector<std::string> names;
        for (const Hotkey& hk : list) names.push_back(hk.text);
        return name_list(names);
    };
    add(keys_text(a.hotkey_menu) != keys_text(b.hotkey_menu), "hotkeys", "menu", keys_text(b.hotkey_menu));
    add(a.menu_pad != b.menu_pad, "hotkeys", "menu_pad", pad_list(b.menu_pad));
    add(a.volume != b.volume, "audio", "volume", fmt_double(b.volume));
    add(a.music_volume != b.music_volume, "audio", "music_volume", fmt_double(b.music_volume));
    add(a.effects_volume != b.effects_volume, "audio", "effects_volume", fmt_double(b.effects_volume));
    add(a.audio_device != b.audio_device, "audio", "device", toml_string(b.audio_device));
    add(a.online_name != b.online_name, "online", "name", toml_string(b.online_name));
    add(a.online_players != b.online_players, "online", "players", std::to_string(b.online_players));
    add(a.online_hud != b.online_hud, "online", "hud", quoted(enum_name(kHudNames, b.online_hud)));
    add(a.online_bounds != b.online_bounds, "online", "bounds", quoted(enum_name(kBoundsNames, b.online_bounds)));
    add(a.remove_black_border != b.remove_black_border, "enhancements", "remove_black_border",
        boolean(b.remove_black_border));
    add(a.japanese_hud != b.japanese_hud, "japanese", "hud", boolean(b.japanese_hud));
    add(a.japanese_items != b.japanese_items, "japanese", "items", boolean(b.japanese_items));
    add(a.japanese_text != b.japanese_text, "japanese", "text", boolean(b.japanese_text));
    add(a.japanese_title != b.japanese_title, "japanese", "title", boolean(b.japanese_title));
    add(a.asset_packs != b.asset_packs, "assets", "packs", name_list(b.asset_packs));
    add(a.connected_ports != b.connected_ports, "input", "connected_ports",
        b.connected_ports == 0 ? quoted("auto") : std::to_string(b.connected_ports));
    add(a.axis_threshold != b.axis_threshold, "controller", "axis_threshold", fmt_double(b.axis_threshold));
    // All the players' devices together (an older file has one keyboard_port).
    const bool devices = !std::equal(a.players.begin(), a.players.end(), b.players.begin(),
                                     [](const PlayerInput& x, const PlayerInput& y) { return x.device == y.device; });
    // What the file leaves out is as player 1's: where theirs changes, the
    // others' are written too, so they stay.
    const PlayerInput &a1 = a.players[0], &b1 = b.players[0];
    for (int p = 0; p < kPlayerCount; p++) {
        const PlayerInput &x = a.players[p], &y = b.players[p];
        add(devices, "input", kPlayerNames[p], quoted(enum_name(kDeviceNames, y.device)));
        add(x.gamepad != y.gamepad, "input", kGamepadNames[p], toml_string(y.gamepad.empty() ? "auto" : y.gamepad));
        const char* pad = kControllerSections[p];
        add(x.stick != y.stick || a1.stick != b1.stick, pad, "stick", quoted(enum_name(kStickNames, y.stick)));
        add(x.deadzone != y.deadzone || a1.deadzone != b1.deadzone, pad, "deadzone", fmt_double(y.deadzone));
        add(x.rumble != y.rumble || a1.rumble != b1.rumble, pad, "rumble", fmt_double(y.rumble));
        add(x.stick_as_dpad != y.stick_as_dpad || a1.stick_as_dpad != b1.stick_as_dpad, pad, "stick_as_dpad", boolean(y.stick_as_dpad));
        for (int c = 0; c < kControlCount; c++) {
            add(x.keys[c] != y.keys[c] || a1.keys[c] != b1.keys[c], kKeyboardSections[p], kControlNames[c], key_list(y.keys[c]));
            add(x.pad[c] != y.pad[c] || a1.pad[c] != b1.pad[c], pad, kControlNames[c], pad_list(y.pad[c]));
        }
    }
    // Named entries: the new and the changed ones.
    auto named = [&](const char* section, const auto& before, const auto& after, auto text) {
        for (const auto& [name, value] : after) {
            const auto was = std::find_if(before.begin(), before.end(), [&n = name](const auto& e) { return e.first == n; });
            if (was == before.end() || was->second != value) out.push_back({section, key_text(name), text(value)});
        }
    };
    named("mods", a.mods, b.mods, [&](bool on) { return boolean(on); });
    named("cheats", a.cheats, b.cheats, [&](bool on) { return boolean(on); });
    named("cheat_values", a.cheat_values, b.cheat_values, [](int v) { return std::to_string(v); });
    return out;
}

// The value that starts on line `first` after column `from` can go on over
// more lines (a list written one name per line): the line it ends on, and
// that line's comment ("# ...", or empty).
struct ValueEnd {
    size_t line;
    std::string comment;
};
ValueEnd value_end(const std::vector<std::string>& lines, size_t first, size_t from, size_t limit) {
    int depth = 0;
    for (size_t l = first; l < limit; l++, from = 0) {
        const std::string& t = lines[l];
        std::string comment;
        for (size_t k = from; k < t.size(); k++) {
            const char ch = t[k];
            if (ch == '"' || ch == '\'') {
                for (k++; k < t.size() && t[k] != ch; k++) {
                    if (ch == '"' && t[k] == '\\') k++;
                }
            } else if (ch == '#') {
                comment = t.substr(k);
                break;
            } else if (ch == '[' || ch == '{') {
                depth++;
            } else if (ch == ']' || ch == '}') {
                depth--;
            }
        }
        if (depth <= 0) {
            return {l, comment};
        }
    }
    return {first, ""};  // never closed: leave the rest alone
}

// "key = value" lines are matched by key within their [section] and
// replaced, keeping a comment at the end of the line; anything else in the
// file is kept as it is.
void apply_change(std::vector<std::string>& lines, const Change& c) {
    const std::string header = std::string("[") + c.section + "]";
    const std::string line = c.key + " = " + c.value;
    size_t start = lines.size();
    for (size_t i = 0; i < lines.size(); i++) {
        if (trim(lines[i]) == header) {
            start = i;
            break;
        }
    }
    if (start == lines.size()) {
        lines.push_back("");
        lines.push_back(header);
        lines.push_back(line);
        return;
    }
    size_t end = start + 1;
    while (end < lines.size() && trim(lines[end]).rfind('[', 0) != 0) {
        end++;
    }
    size_t last = start;
    for (size_t i = start + 1; i < end; i++) {
        const std::string t = trim(lines[i]);
        if (t.empty() || t[0] == '#') {
            continue;
        }
        const size_t eq = lines[i].find('=');
        const ValueEnd ve = eq == std::string::npos ? ValueEnd{i, ""} : value_end(lines, i, eq + 1, end);
        if (eq != std::string::npos && trim(lines[i].substr(0, eq)) == c.key) {
            lines[i] = ve.comment.empty() ? line : line + "  " + ve.comment;
            lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i + 1),
                        lines.begin() + static_cast<std::ptrdiff_t>(ve.line + 1));
            return;
        }
        last = ve.line;
        i = ve.line;
    }
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(last + 1), line);
}

} // namespace

bool save_settings_changes(const std::filesystem::path& file, const Settings& before, const Settings& after,
                           std::string& why) {
    const std::vector<Change> changes = setting_changes(before, after);
    if (changes.empty()) {
        return true;
    }
    std::string text = kDefaultSettings;
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            why = "cannot read " + file.string();
            return false;
        }
        std::stringstream buf;
        buf << in.rdbuf();
        text = buf.str();
    }
    std::vector<std::string> lines;
    {
        std::string cur;
        for (char ch : text) {
            if (ch == '\n') {
                lines.push_back(cur);
                cur.clear();
            } else {
                cur += ch;
            }
        }
        if (!cur.empty()) {
            lines.push_back(cur);
        }
    }
    for (const Change& c : changes) {
        apply_change(lines, c);
    }
    std::string out_text;
    for (const std::string& l : lines) {
        out_text += l;
        out_text += '\n';
    }
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::filesystem::path tmp = file;
    tmp += ".new";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << out_text;
        if (!out) {
            why = "cannot write " + tmp.string();
            return false;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        why = "cannot replace " + file.string() + ": " + ec.message();
        return false;
    }
    fprintf(stdout, "[halberd] settings: saved %zu change%s to %s\n", changes.size(),
            changes.size() == 1 ? "" : "s", file.string().c_str());
    return true;
}

bool infinite_flight_now() {
    return g_settings.infinite_flight;
}

std::string settings_summary() {
    const Settings& s = g_settings;
    char buf[1024];
    std::string res = enum_name(kResolutionNames, s.resolution);
    if (s.resolution == ResolutionMode::Manual) {
        res += " x" + fmt_double(s.resolution_scale);
    }
    if (s.supersampling > 1 && s.resolution != ResolutionMode::Window) {
        res += " ssaa x" + std::to_string(s.supersampling);
    }
    std::string aspect = enum_name(kAspectNames, s.aspect_ratio);
    if (s.aspect_ratio == AspectMode::Manual) {
        aspect += " " + fmt_double(s.aspect_ratio_target);
    }
    std::string players;
    for (const PlayerInput& p : s.players) players += (players.empty() ? "" : " ") + std::string(enum_name(kDeviceNames, p.device));
    std::string ports = s.connected_ports == 0 ? "auto" : std::to_string(s.connected_ports);
    snprintf(buf, sizeof(buf),
             "window %dx%d %s, vsync %s | api %s, resolution %s, msaa %s, aspect %s, filtering %s, "
             "refresh %s | volume %s%% | players %s, connected ports %s",
             s.window_width, s.window_height, s.fullscreen ? "fullscreen" : "windowed", s.vsync ? "on" : "off",
             enum_name(kApiNames, s.api), res.c_str(), enum_name(kMsaaNames, s.msaa), aspect.c_str(),
             enum_name(kFilteringNames, s.filtering), enum_name(kRefreshNames, s.refresh_rate),
             fmt_double(s.volume).c_str(),
             players.c_str(), ports.c_str());
    return buf;
}

} // namespace halberd
