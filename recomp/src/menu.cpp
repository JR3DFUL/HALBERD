// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The in-game settings menu (see menu.hpp): its look, its input, its pages,
// and how each setting takes effect while the game runs.

#include "menu.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <vector>

#include "imgui/imgui.h"

#include "halberd.hpp"
#include "settings.hpp"

namespace {

std::atomic<bool> g_open{false};
std::atomic<uint32_t> g_changes{0};
std::atomic<int> g_fullscreen_request{-1};  // -1 none, 0 windowed, 1 fullscreen
std::atomic<bool> g_raytracing{false};
std::atomic<int> g_window_w{1};
std::atomic<int> g_window_h{1};

std::mutex g_info_mutex;
std::string g_api_name = "?";
std::string g_device_name = "?";
bool g_can_raytrace = false;

// Input for ImGui, queued on the main thread and handed over on the present
// thread at the start of each menu frame (ImGui is not thread safe).
struct InputEvent {
    enum class Kind { Key, AnalogKey, MousePos, MouseButton, Wheel } kind;
    ImGuiKey key = ImGuiKey_None;
    bool down = false;
    float x = 0.0f;
    float y = 0.0f;
    int button = 0;
};
std::mutex g_input_mutex;
std::vector<InputEvent> g_input;

void queue_input(const InputEvent& e) {
    std::lock_guard lock{g_input_mutex};
    if (g_input.size() < 4096) {
        g_input.push_back(e);
    }
}

ImGuiKey key_for(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
        case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
        case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
        case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
        case SDL_SCANCODE_RETURN: return ImGuiKey_Enter;
        case SDL_SCANCODE_KP_ENTER: return ImGuiKey_KeypadEnter;
        case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
        case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
        case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
        case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
        case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
        case SDL_SCANCODE_HOME: return ImGuiKey_Home;
        case SDL_SCANCODE_END: return ImGuiKey_End;
        case SDL_SCANCODE_LCTRL: return ImGuiKey_LeftCtrl;
        case SDL_SCANCODE_RCTRL: return ImGuiKey_RightCtrl;
        case SDL_SCANCODE_LSHIFT: return ImGuiKey_LeftShift;
        case SDL_SCANCODE_RSHIFT: return ImGuiKey_RightShift;
        case SDL_SCANCODE_LALT: return ImGuiKey_LeftAlt;
        case SDL_SCANCODE_RALT: return ImGuiKey_RightAlt;
        // The game's keys mean the same in the menu: X (A) chooses, C (B)
        // goes back, A and S (L and R) switch pages.
        case SDL_SCANCODE_X: return ImGuiKey_Space;
        case SDL_SCANCODE_C: return ImGuiKey_Escape;
        case SDL_SCANCODE_A: return ImGuiKey_A;
        case SDL_SCANCODE_S: return ImGuiKey_S;
        default: return ImGuiKey_None;
    }
}

ImGuiKey pad_key_for(Uint8 button) {
    switch (button) {
        case SDL_CONTROLLER_BUTTON_A: return ImGuiKey_GamepadFaceDown;
        case SDL_CONTROLLER_BUTTON_B: return ImGuiKey_GamepadFaceRight;
        case SDL_CONTROLLER_BUTTON_X: return ImGuiKey_GamepadFaceLeft;
        case SDL_CONTROLLER_BUTTON_Y: return ImGuiKey_GamepadFaceUp;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ImGuiKey_GamepadL1;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ImGuiKey_GamepadR1;
        case SDL_CONTROLLER_BUTTON_START: return ImGuiKey_GamepadStart;
        default: return ImGuiKey_None;
    }
}

bool hotkey_matches(const std::vector<halberd::Hotkey>& list, int scancode, Uint16 sdl_mods) {
    uint8_t mods = 0;
    if (sdl_mods & KMOD_CTRL) mods |= halberd::kModCtrl;
    if (sdl_mods & KMOD_ALT) mods |= halberd::kModAlt;
    if (sdl_mods & KMOD_SHIFT) mods |= halberd::kModShift;
    if (sdl_mods & KMOD_GUI) mods |= halberd::kModGui;
    for (const halberd::Hotkey& hk : list) {
        if (hk.scancode == scancode && hk.mods == mods) {
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------ look

// Kirby's pink, a star's yellow, night-sky plum.
const ImVec4 kPink{0.95f, 0.47f, 0.68f, 1.00f};
const ImVec4 kPinkLight{0.99f, 0.62f, 0.79f, 1.00f};
const ImVec4 kPinkDeep{0.82f, 0.30f, 0.55f, 1.00f};
const ImVec4 kStar{1.00f, 0.84f, 0.30f, 1.00f};
const ImVec4 kStarLight{1.00f, 0.92f, 0.58f, 1.00f};
const ImVec4 kPlum{0.14f, 0.06f, 0.16f, 0.97f};
const ImVec4 kPlumMid{0.27f, 0.12f, 0.28f, 1.00f};
const ImVec4 kPlumHigh{0.40f, 0.18f, 0.39f, 1.00f};
const ImVec4 kCream{1.00f, 0.96f, 0.95f, 1.00f};
const ImVec4 kMuted{0.80f, 0.66f, 0.76f, 1.00f};

ImVec4 alpha(ImVec4 c, float a) {
    c.w = a;
    return c;
}

void apply_theme(float scale) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark(&st);
    st.WindowRounding = 18.0f;
    st.ChildRounding = 12.0f;
    st.FrameRounding = 10.0f;
    st.PopupRounding = 12.0f;
    st.GrabRounding = 10.0f;
    st.TabRounding = 10.0f;
    st.ScrollbarRounding = 10.0f;
    st.WindowBorderSize = 3.0f;
    st.FrameBorderSize = 0.0f;
    st.WindowPadding = ImVec2(24.0f, 18.0f);
    st.FramePadding = ImVec2(12.0f, 6.0f);
    st.ItemSpacing = ImVec2(12.0f, 9.0f);
    st.ItemInnerSpacing = ImVec2(10.0f, 6.0f);
    st.GrabMinSize = 18.0f;
    st.ScrollbarSize = 16.0f;
    st.TabBarBorderSize = 0.0f;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = kCream;
    c[ImGuiCol_TextDisabled] = kMuted;
    c[ImGuiCol_WindowBg] = kPlum;
    c[ImGuiCol_ChildBg] = alpha(kPlumMid, 0.35f);
    c[ImGuiCol_PopupBg] = alpha(kPlum, 0.99f);
    c[ImGuiCol_Border] = alpha(kPink, 0.85f);
    c[ImGuiCol_FrameBg] = kPlumMid;
    c[ImGuiCol_FrameBgHovered] = kPlumHigh;
    c[ImGuiCol_FrameBgActive] = alpha(kPinkDeep, 0.75f);
    c[ImGuiCol_TitleBg] = kPlum;
    c[ImGuiCol_TitleBgActive] = kPlum;
    c[ImGuiCol_Button] = kPink;
    c[ImGuiCol_ButtonHovered] = kPinkLight;
    c[ImGuiCol_ButtonActive] = kPinkDeep;
    c[ImGuiCol_Header] = alpha(kPink, 0.55f);
    c[ImGuiCol_HeaderHovered] = alpha(kPinkLight, 0.75f);
    c[ImGuiCol_HeaderActive] = kPinkDeep;
    c[ImGuiCol_CheckMark] = kStar;
    c[ImGuiCol_SliderGrab] = kStar;
    c[ImGuiCol_SliderGrabActive] = kStarLight;
    c[ImGuiCol_Separator] = alpha(kPink, 0.45f);
    c[ImGuiCol_Tab] = kPlumMid;
    c[ImGuiCol_TabHovered] = kPinkLight;
    c[ImGuiCol_TabSelected] = kPink;
    c[ImGuiCol_TabSelectedOverline] = kStar;
    c[ImGuiCol_TabDimmed] = kPlumMid;
    c[ImGuiCol_TabDimmedSelected] = kPinkDeep;
    c[ImGuiCol_ScrollbarBg] = alpha(kPlum, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = alpha(kPink, 0.55f);
    c[ImGuiCol_ScrollbarGrabHovered] = kPinkLight;
    c[ImGuiCol_ScrollbarGrabActive] = kPinkDeep;
    c[ImGuiCol_NavCursor] = kStar;
    c[ImGuiCol_CheckboxSelectedBg] = kPinkDeep;
    c[ImGuiCol_SeparatorHovered] = kPinkLight;
    c[ImGuiCol_SeparatorActive] = kPinkDeep;
    c[ImGuiCol_ResizeGrip] = alpha(kPink, 0.0f);
    c[ImGuiCol_ResizeGripHovered] = alpha(kPink, 0.0f);
    c[ImGuiCol_ResizeGripActive] = alpha(kPink, 0.0f);
    c[ImGuiCol_TabDimmedSelectedOverline] = kStar;
    c[ImGuiCol_TableRowBg] = alpha(kPlum, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = alpha(kPlumMid, 0.25f);
    c[ImGuiCol_TableBorderLight] = alpha(kPink, 0.15f);
    c[ImGuiCol_TableBorderStrong] = alpha(kPink, 0.30f);
    c[ImGuiCol_TextSelectedBg] = alpha(kPink, 0.45f);
    c[ImGuiCol_TextLink] = kStar;
    c[ImGuiCol_ModalWindowDimBg] = alpha(kPlum, 0.6f);
    st.ScaleAllSizes(scale);
}

// A five-pointed star, the game's warp star.
void draw_star(ImDrawList* dl, ImVec2 center, float radius, ImU32 color) {
    for (int i = 0; i < 10; i++) {
        float r = (i % 2 == 0) ? radius : radius * 0.45f;
        float a = -1.5707963f + static_cast<float>(i) * 0.6283185f;
        dl->PathLineTo(ImVec2(center.x + std::cos(a) * r, center.y + std::sin(a) * r));
    }
    dl->PathFillConcave(color);
}

// ------------------------------------------------------------ widgets

// Each section is a two-column table: what it is on the left, the control
// on the right, rows lightly striped.
class Rows {
public:
    explicit Rows(const char* id) {
        open_ = ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX);
        if (open_) {
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch, 0.52f);
            ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.48f);
        }
    }
    ~Rows() {
        if (open_) {
            ImGui::EndTable();
        }
    }
    explicit operator bool() const { return open_; }

private:
    bool open_ = false;
};

// Set when the menu opens or the page changes: the first control of the
// page takes the keyboard / controller focus.
bool g_focus_first = false;

void row(const char* label) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (g_focus_first) {
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
        g_focus_first = false;
    }
}

bool combo(const char* id, int& index, const char* const* items, int count) {
    bool changed = false;
    if (ImGui::BeginCombo(id, items[std::clamp(index, 0, count - 1)])) {
        for (int i = 0; i < count; i++) {
            bool selected = i == index;
            if (ImGui::Selectable(items[i], selected)) {
                changed = index != i;
                index = i;
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

template <typename E>
bool enum_combo(const char* id, E& value, const char* const* items, int count) {
    int i = static_cast<int>(value);
    if (combo(id, i, items, count)) {
        value = static_cast<E>(i);
        return true;
    }
    return false;
}

void hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void section(const char* title) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, kStar);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
}

void mark(uint32_t change) {
    g_changes.fetch_or(change, std::memory_order_relaxed);
}

// ------------------------------------------------------------ pages

void page_graphics(halberd::Settings& s) {
    section("Display");
    if (Rows rows{"##display"}) {
        SDL_Window* w = halberd::window();
        bool fullscreen = w != nullptr && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
        row("Fullscreen");
        if (ImGui::Checkbox("##fullscreen", &fullscreen)) {
            s.fullscreen = fullscreen;
            g_fullscreen_request.store(fullscreen ? 1 : 0);
        }
        row("Vertical sync");
        if (ImGui::Checkbox("##vsync", &s.vsync)) {
            mark(halberd::kMenuChangeVsync);
        }
        row("Show FPS");
        ImGui::Checkbox("##showfps", &s.show_fps);
    }

    section("Resolution");
    if (Rows rows{"##resolution"}) {
        static const char* const kRes[] = {"Match the window (sharp)", "Original (240p)", "Custom scale"};
        row("Resolution");
        if (enum_combo("##res", s.resolution, kRes, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
        if (s.resolution == halberd::ResolutionMode::Manual) {
            float scale = static_cast<float>(s.resolution_scale);
            row("Scale");
            if (ImGui::SliderFloat("##scale", &scale, 1.0f, 8.0f, "%.1fx")) {
                s.resolution_scale = std::round(scale * 2.0f) / 2.0f;
                mark(halberd::kMenuChangeGraphics);
            }
        }
        if (s.resolution != halberd::ResolutionMode::Window) {
            row("Supersampling");
            if (ImGui::SliderInt("##ssaa", &s.supersampling, 1, 4, "%dx")) {
                mark(halberd::kMenuChangeGraphics);
            }
        }
        static const char* const kMsaa[] = {"Off", "2x", "4x", "8x"};
        row("Anti-aliasing (MSAA)");
        if (enum_combo("##msaa", s.msaa, kMsaa, 4)) {
            mark(halberd::kMenuChangeMsaa | halberd::kMenuChangeGraphics);
        }
    }

    section("Look");
    if (Rows rows{"##look"}) {
        static const char* const kFilter[] = {"Nearest (blocky)", "Linear (smooth)", "Pixel scaling (sharp)"};
        row("Texture filtering");
        if (enum_combo("##filter", s.filtering, kFilter, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
        row("N64 three-point filtering");
        if (ImGui::Checkbox("##3point", &s.three_point_filtering)) {
            mark(halberd::kMenuChangeGraphics);
        }
        static const char* const kUpscale[] = {"Original", "Scaled images only", "All"};
        row("Upscale 2D images");
        if (enum_combo("##up2d", s.upscale_2d, kUpscale, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
        static const char* const kColor[] = {"Automatic", "Standard", "High precision"};
        row("Color precision");
        if (enum_combo("##color", s.color_format, kColor, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
    }

    section("After a restart");
    if (Rows rows{"##restart"}) {
        static const char* const kApi[] = {"Automatic", "Vulkan", "Direct3D 12", "Metal"};
        row("Graphics API");
        enum_combo("##api", s.api, kApi, 4);
        static const char* const kBuf[] = {"Double", "Triple"};
        row("Buffering");
        enum_combo("##buffering", s.display_buffering, kBuf, 2);
    }
    std::lock_guard lock{g_info_mutex};
    hint(("Now using " + g_api_name + " on " + g_device_name + ".").c_str());
}

void page_enhancements(halberd::Settings& s) {
    section("Widescreen");
    if (Rows rows{"##wide"}) {
        static const char* const kAspect[] = {"Original 4:3", "Fill the window", "Fixed ratio"};
        row("Aspect ratio");
        if (enum_combo("##aspect", s.aspect_ratio, kAspect, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
        if (s.aspect_ratio == halberd::AspectMode::Manual) {
            static const char* const kRatios[] = {"16:9", "16:10", "21:9", "32:9"};
            static const double kValues[] = {16.0 / 9.0, 16.0 / 10.0, 21.0 / 9.0, 32.0 / 9.0};
            int i = 0;
            for (int k = 0; k < 4; k++) {
                if (std::fabs(s.aspect_ratio_target - kValues[k]) < 1e-3) {
                    i = k;
                }
            }
            row("Ratio");
            if (combo("##ratio", i, kRatios, 4)) {
                s.aspect_ratio_target = kValues[i];
                mark(halberd::kMenuChangeGraphics);
            }
        }
        row("Enemies wake in the extra width");
        ImGui::BeginDisabled(s.aspect_ratio == halberd::AspectMode::Original);
        ImGui::Checkbox("##wideobjects", &s.widescreen_objects);
        ImGui::EndDisabled();
    }
    hint("The 3D world widens; menus and full-screen pictures keep their shape. Enemies and objects in the "
         "extra width act as on screen, instead of standing still until they reach the 4:3 area.");

    section("Gameplay");
    if (Rows rows{"##gameplay"}) {
        float speed = static_cast<float>(s.kirby_speed);
        row("Kirby's speed");
        if (ImGui::SliderFloat("##kirbyspeed", &speed, 1.0f, 3.0f, "%.2fx")) {
            s.kirby_speed = std::clamp(std::round(speed * 4.0) / 4.0, 1.0, 3.0);
        }
    }
    hint("How fast Kirby moves along the path: walking, running, flying. 1.00x is the original; "
         "2.00x is the classic double-speed code. Only Kirby speeds up.");

    section("Frame rate");
    if (Rows rows{"##fps"}) {
        static const char* const kRefresh[] = {"Original (30 fps)", "Match the display", "Custom"};
        row("Frame rate");
        if (enum_combo("##refresh", s.refresh_rate, kRefresh, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
        if (s.refresh_rate == halberd::RefreshMode::Manual) {
            row("Target");
            if (ImGui::SliderInt("##target", &s.refresh_rate_target, 30, 240, "%d fps")) {
                mark(halberd::kMenuChangeGraphics);
            }
        }
    }
    hint("Above 30 fps, RT64 draws in-between frames; the game itself still runs at its own speed.");

    section("Lighting");
    bool can_rt = false;
    {
        std::lock_guard lock{g_info_mutex};
        can_rt = g_can_raytrace;
    }
    if (Rows rows{"##light"}) {
        bool rt = g_raytracing.load();
        row("Path tracing (experimental)");
        ImGui::BeginDisabled(!can_rt);
        if (ImGui::Checkbox("##rt", &rt)) {
            g_raytracing.store(rt);
            mark(halberd::kMenuChangeRaytracing);
        }
        ImGui::EndDisabled();
    }
    hint(can_rt ? "RT64's path tracer is still in development: expect odd lighting. Not saved."
                : "Needs a graphics card with hardware ray tracing.");
}

void page_audio(halberd::Settings& s) {
    section("Sound");
    if (Rows rows{"##sound"}) {
        float volume = static_cast<float>(s.volume);
        row("Volume");
        if (ImGui::SliderFloat("##volume", &volume, 0.0f, 100.0f, "%.0f%%")) {
            s.volume = std::round(volume);
            halberd::audio_set_volume(static_cast<float>(s.volume / 100.0));
        }
    }
}

void page_controls(halberd::Settings& s) {
    section("Controllers");
    if (Rows rows{"##pads"}) {
        static const char* const kStick[] = {"Left stick", "Right stick", "None"};
        row("Moves the N64 stick");
        enum_combo("##stick", s.stick, kStick, 3);
        float dz = static_cast<float>(s.deadzone);
        row("Stick deadzone");
        if (ImGui::SliderFloat("##deadzone", &dz, 0.0f, 0.5f, "%.2f")) {
            s.deadzone = std::round(dz * 100.0f) / 100.0f;
        }
        float rumble = static_cast<float>(s.rumble);
        row("Rumble");
        if (ImGui::SliderFloat("##rumble", &rumble, 0.0f, 100.0f, "%.0f%%")) {
            s.rumble = std::round(rumble);
        }
    }

    section("Keyboard");
    if (Rows rows{"##keyboard"}) {
        static const char* const kPorts[] = {"Off", "Player 1", "Player 2", "Player 3", "Player 4"};
        row("Keyboard plays as");
        combo("##kbport", s.keyboard_port, kPorts, 5);
        row("Controllers share its player");
        ImGui::Checkbox("##share", &s.controllers_share_keyboard_port);
    }

    section("After a restart");
    if (Rows rows{"##ports"}) {
        static const char* const kConnected[] = {"Automatic", "1", "2", "3", "4"};
        row("Ports the game sees");
        combo("##connected", s.connected_ports, kConnected, 5);
    }
    hint("Keys and buttons are remapped in settings.toml ([keyboard], [controller]); General opens its folder.");
}

void save_if_changed();

void page_general() {
    section("HALBERD");
    const std::string data = halberd::options().data_dir.string();
    if (Rows rows{"##about"}) {
        row("Version");
        ImGui::TextUnformatted(halberd::kVersion);
        row("Data folder");
        ImGui::TextWrapped("%s", data.c_str());
    }
    if (ImGui::Button("Open the data folder")) {
        std::string url = "file://" + data;
        SDL_OpenURL(url.c_str());
    }
    hint("Saves, settings.toml (every option, with comments) and halberd.log live there.");

    section("Leave");
    ImGui::PushStyleColor(ImGuiCol_Button, kPinkDeep);
    if (ImGui::Button("Quit HALBERD")) {
        save_if_changed();  // the menu does not get to close normally
        halberd::request_quit(0, "quit from the menu");
    }
    ImGui::PopStyleColor();
    hint("The game saves at its own save points; quitting elsewhere loses progress since then.");
}

// ------------------------------------------------------------ fps

// Pictures presented per second (this is called once per presented frame)
// and the game's own frames per second (its graphics tasks), each measured
// over half a second.
struct FpsCounter {
    std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
    int presented = 0;
    uint64_t game_since = 0;
    int shown = 0;
    int shown_game = 0;
};
FpsCounter g_fps;

void count_presented_frame(std::chrono::steady_clock::time_point now) {
    g_fps.presented++;
    const float elapsed = std::chrono::duration<float>(now - g_fps.since).count();
    if (elapsed >= 0.5f) {
        const uint64_t game = halberd::stats().gfx_tasks.load(std::memory_order_relaxed);
        g_fps.shown = static_cast<int>(std::lround(g_fps.presented / elapsed));
        g_fps.shown_game = static_cast<int>(std::lround(static_cast<double>(game - g_fps.game_since) / elapsed));
        g_fps.presented = 0;
        g_fps.game_since = game;
        g_fps.since = now;
    }
}

void draw_fps(float font) {
    char main_text[32];
    char game_text[32];
    snprintf(main_text, sizeof(main_text), "%d FPS", g_fps.shown);
    snprintf(game_text, sizeof(game_text), "game %d", g_fps.shown_game);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float big = font * 0.9f;
    const float small = font * 0.65f;
    ImFont* f = ImGui::GetFont();
    const ImVec2 a = f->CalcTextSizeA(big, FLT_MAX, 0.0f, main_text);
    const ImVec2 b = f->CalcTextSizeA(small, FLT_MAX, 0.0f, game_text);
    const float pad = font * 0.3f;
    const ImVec2 p0(font * 0.5f, font * 0.5f);
    const ImVec2 p1(p0.x + pad * 3.0f + a.x + b.x, p0.y + pad * 2.0f + a.y);
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(alpha(kPlum, 0.75f)), font * 0.3f);
    dl->AddText(f, big, ImVec2(p0.x + pad, p0.y + pad), ImGui::GetColorU32(kStarLight), main_text);
    dl->AddText(f, small, ImVec2(p0.x + pad * 2.0f + a.x, p0.y + pad + (a.y - b.y) * 0.8f), ImGui::GetColorU32(kMuted),
                game_text);
}

// ------------------------------------------------------------ frame

struct FrameState {
    bool was_open = false;
    halberd::Settings before;
    int tab = 0;
    int requested_tab = -1;
    float applied_scale = -1.0f;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
FrameState g_frame;

constexpr int kTabCount = 5;

void save_if_changed() {
    std::string why;
    if (!halberd::save_settings_changes(halberd::options().settings_path, g_frame.before, halberd::settings(), why)) {
        fprintf(stderr, "[halberd] menu: could not save settings: %s\n", why.c_str());
    }
}

} // namespace

bool halberd::menu_open() {
    return g_open.load();
}

void halberd::menu_set_open(bool open) {
    if (g_open.exchange(open) != open) {
        fprintf(stdout, "[halberd] menu %s\n", open ? "opened" : "closed");
        fflush(stdout);
    }
}

bool halberd::menu_handle_event(const SDL_Event& event) {
    const bool open = g_open.load();
    switch (event.type) {
        case SDL_KEYDOWN:
            if (!event.key.repeat &&
                hotkey_matches(settings().hotkey_menu, event.key.keysym.scancode, event.key.keysym.mod)) {
                menu_set_open(!open);
                return true;
            }
            break;
        case SDL_CONTROLLERBUTTONDOWN:
            if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) {
                menu_set_open(!open);
                return true;
            }
            break;
        default:
            break;
    }
    if (!open) {
        return false;
    }
    if (SDL_Window* w = window()) {
        int ww = 1;
        int wh = 1;
        SDL_GetWindowSize(w, &ww, &wh);
        g_window_w.store(std::max(ww, 1));
        g_window_h.store(std::max(wh, 1));
    }
    switch (event.type) {
        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            ImGuiKey k = key_for(event.key.keysym.scancode);
            if (k != ImGuiKey_None) {
                queue_input({InputEvent::Kind::Key, k, event.type == SDL_KEYDOWN});
            }
            break;
        }
        case SDL_MOUSEMOTION:
            queue_input({InputEvent::Kind::MousePos, ImGuiKey_None, false, static_cast<float>(event.motion.x),
                         static_cast<float>(event.motion.y)});
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            int b = event.button.button == SDL_BUTTON_LEFT ? 0 : event.button.button == SDL_BUTTON_RIGHT ? 1 : 2;
            InputEvent e{InputEvent::Kind::MouseButton};
            e.button = b;
            e.down = event.type == SDL_MOUSEBUTTONDOWN;
            e.x = static_cast<float>(event.button.x);
            e.y = static_cast<float>(event.button.y);
            queue_input(e);
            break;
        }
        case SDL_MOUSEWHEEL: {
            InputEvent e{InputEvent::Kind::Wheel};
            e.x = static_cast<float>(event.wheel.x);
            e.y = static_cast<float>(event.wheel.y);
            queue_input(e);
            break;
        }
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP: {
            ImGuiKey k = pad_key_for(event.cbutton.button);
            if (k != ImGuiKey_None) {
                queue_input({InputEvent::Kind::Key, k, event.type == SDL_CONTROLLERBUTTONDOWN});
            }
            break;
        }
        case SDL_CONTROLLERAXISMOTION: {
            const float v = static_cast<float>(event.caxis.value) / 32767.0f;
            auto analog = [](ImGuiKey neg, ImGuiKey pos, float value) {
                const float dead = 0.3f;
                InputEvent a{InputEvent::Kind::AnalogKey, neg, value < -dead};
                a.x = value < -dead ? -value : 0.0f;
                queue_input(a);
                InputEvent b{InputEvent::Kind::AnalogKey, pos, value > dead};
                b.x = value > dead ? value : 0.0f;
                queue_input(b);
            };
            if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                analog(ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight, v);
            } else if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                analog(ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown, v);
            }
            break;
        }
        default:
            break;
    }
    return false;
}

bool halberd::menu_take_fullscreen_request(bool& fullscreen) {
    int r = g_fullscreen_request.exchange(-1);
    if (r < 0) {
        return false;
    }
    fullscreen = r == 1;
    return true;
}

uint32_t halberd::menu_take_changes() {
    return g_changes.exchange(0);
}

bool halberd::menu_raytracing_wanted() {
    return g_raytracing.load();
}

void halberd::menu_set_renderer_info(const std::string& api, const std::string& device, bool raytracing) {
    std::lock_guard lock{g_info_mutex};
    g_api_name = api;
    g_device_name = device;
    g_can_raytrace = raytracing;
}

ImDrawData* halberd::menu_build_frame(int width, int height) {
    const bool open = g_open.load();
    auto now = std::chrono::steady_clock::now();
    count_presented_frame(now);
    if (!open && g_frame.was_open) {
        g_frame.was_open = false;
        save_if_changed();
    }
    const bool show_fps = settings().show_fps;
    if (!open && !show_fps) {
        return nullptr;
    }
    ImGuiIO& io = ImGui::GetIO();
    if (open && !g_frame.was_open) {
        g_frame.was_open = true;
        g_frame.before = settings();
        g_frame.last = now;
        g_focus_first = true;
        std::lock_guard lock{g_input_mutex};
        g_input.clear();
        io.ClearInputKeys();
    }
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    float dt = std::chrono::duration<float>(now - g_frame.last).count();
    g_frame.last = now;
    io.DeltaTime = dt > 0.0f ? std::min(dt, 0.25f) : 1.0f / 60.0f;

    if (open) {
        std::lock_guard lock{g_input_mutex};
        const float sx = static_cast<float>(width) / static_cast<float>(g_window_w.load());
        const float sy = static_cast<float>(height) / static_cast<float>(g_window_h.load());
        for (const InputEvent& e : g_input) {
            switch (e.kind) {
                case InputEvent::Kind::Key: io.AddKeyEvent(e.key, e.down); break;
                case InputEvent::Kind::AnalogKey: io.AddKeyAnalogEvent(e.key, e.down, e.x); break;
                case InputEvent::Kind::MousePos: io.AddMousePosEvent(e.x * sx, e.y * sy); break;
                case InputEvent::Kind::MouseButton:
                    io.AddMousePosEvent(e.x * sx, e.y * sy);
                    io.AddMouseButtonEvent(e.button, e.down);
                    break;
                case InputEvent::Kind::Wheel: io.AddMouseWheelEvent(e.x, e.y); break;
            }
        }
        g_input.clear();
    }

    // Everything scales with the window: the font is 1/30 of its height.
    const float font = std::clamp(static_cast<float>(height) / 30.0f, 15.0f, 48.0f);
    const float scale = font / 18.0f;
    if (std::fabs(scale - g_frame.applied_scale) > 0.01f) {
        apply_theme(scale);
        g_frame.applied_scale = scale;
    }
    ImGui::GetStyle().FontSizeBase = font;

    ImGui::NewFrame();
    if (show_fps) {
        draw_fps(font);
    }
    if (!open) {
        ImGui::Render();
        return ImGui::GetDrawData();
    }

    // The game stays visible, dimmed, behind the menu.
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(18, 6, 22, 150));

    const ImVec2 size(std::min(io.DisplaySize.x * 0.92f, font * 40.0f), std::min(io.DisplaySize.y * 0.90f, font * 30.0f));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##halberd_menu", nullptr, flags)) {
        // Header: a warp star and the name.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float title = font * 1.7f;
        draw_star(dl, ImVec2(p.x + title * 0.5f, p.y + title * 0.55f), title * 0.55f, ImGui::GetColorU32(kStar));
        ImGui::SetCursorScreenPos(ImVec2(p.x + title * 1.25f, p.y));
        ImGui::PushFont(nullptr, title);
        ImGui::PushStyleColor(ImGuiCol_Text, kPinkLight);
        ImGui::TextUnformatted("HALBERD");
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + title * 0.45f);
        hint("Kirby 64 settings - changes apply right away");
        ImGui::Spacing();

        // L / R switch pages: the shoulder buttons, or the A / S keys (the
        // game's L / R). Page Up / Down stay ImGui's own scrolling keys.
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1) || ImGui::IsKeyPressed(ImGuiKey_A)) {
            g_frame.requested_tab = (g_frame.tab + kTabCount - 1) % kTabCount;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1) || ImGui::IsKeyPressed(ImGuiKey_S)) {
            g_frame.requested_tab = (g_frame.tab + 1) % kTabCount;
        }
        static const char* const kTabs[kTabCount] = {"Graphics", "Enhancements", "Audio", "Controls", "General"};
        halberd::Settings& s = settings_for_menu();
        const float footer = font * 2.6f;
        if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyShrink)) {
            for (int i = 0; i < kTabCount; i++) {
                ImGuiTabItemFlags tf = g_frame.requested_tab == i ? ImGuiTabItemFlags_SetSelected : 0;
                if (ImGui::BeginTabItem(kTabs[i], nullptr, tf)) {
                    if (g_frame.tab != i) {
                        g_focus_first = true;
                    }
                    g_frame.tab = i;
                    ImGui::BeginChild("##page", ImVec2(0, -footer), ImGuiChildFlags_NavFlattened);
                    switch (i) {
                        case 0: page_graphics(s); break;
                        case 1: page_enhancements(s); break;
                        case 2: page_audio(s); break;
                        case 3: page_controls(s); break;
                        default: page_general(); break;
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        g_frame.requested_tab = -1;

        // Footer.
        ImGui::Separator();
        if (ImGui::Button("  Resume  ")) {
            menu_set_open(false);
        }
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().FramePadding.y);
        ImGui::PushFont(nullptr, font * 0.8f);
        hint("Close: Esc / Back    Page: A S / L R    Choose: Enter / A");
        ImGui::PopFont();

        // B (or the keyboard's B key) closes when nothing is being edited.
        const bool back = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
                          ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (back && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
            menu_set_open(false);
        }
    }
    ImGui::End();
    ImGui::Render();
    return ImGui::GetDrawData();
}
