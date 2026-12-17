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
#include "imgui/imgui_internal.h"  // ImGui::FocusItem

#include "halberd.hpp"
#include "settings.hpp"

namespace {

std::atomic<bool> g_open{false};
std::atomic<bool> g_popup_open{false};  // a drop-down list is open (present thread -> main thread)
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
        case SDL_SCANCODE_ESCAPE: return ImGuiKey_Escape;  // reaches ImGui only to close a drop-down list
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
        case SDL_CONTROLLER_BUTTON_BACK: return ImGuiKey_GamepadFaceRight;  // as above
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

// Set when the menu opens or the page changes: the first control of the
// page takes the keyboard / controller focus (FocusItem: without starting
// to edit it, which SetKeyboardFocusHere does to a slider).
bool g_focus_first = false;
bool g_focus_now = false;  // the item just drawn is that control

void focus_if_first() {
    if (g_focus_now) {
        ImGui::FocusItem();
        ImGui::SetNavCursorVisible(true);
        g_focus_now = false;
    }
}

// Each section is a two-column table: the label (fixed width) and its
// control, rows lightly striped.
class Rows {
public:
    explicit Rows(const char* id) {
        open_ = ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX);
        if (open_) {
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16.0f);
            ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        }
    }
    ~Rows() {
        if (open_) {
            focus_if_first();
            ImGui::EndTable();
        }
    }
    explicit operator bool() const { return open_; }

private:
    bool open_ = false;
};

// `restart`: the setting takes effect the next time HALBERD starts.
void row(const char* label, bool restart = false) {
    focus_if_first();  // the previous row's control
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (restart) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::PushFont(nullptr, ImGui::GetFontSize() * 0.75f);
        ImGui::TextUnformatted("restart");
        ImGui::PopFont();
        ImGui::PopStyleColor();
    }
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (g_focus_first) {
        g_focus_first = false;
        g_focus_now = true;
    }
}

// A drop-down list. `current` is the item matching the setting, or -1 to
// show `other` (the setting's own value, not one of the items).
bool pick(const char* id, int& chosen, const char* const* items, int count, int current, const char* other = "Custom") {
    bool changed = false;
    if (ImGui::BeginCombo(id, current >= 0 && current < count ? items[current] : other)) {
        for (int i = 0; i < count; i++) {
            const bool selected = i == current;
            if (ImGui::Selectable(items[i], selected)) {
                changed = i != current;
                chosen = i;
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
    int chosen = static_cast<int>(value);
    if (pick(id, chosen, items, count, static_cast<int>(value))) {
        value = static_cast<E>(chosen);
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

std::atomic<int> g_window_size_request{0};  // (width << 16) | height, 0 for none

bool same_value(double a, double b) {
    return std::fabs(a - b) < 1e-3;
}

// ------------------------------------------------------------ pages

void display_rows(halberd::Settings& s) {
    SDL_Window* w = halberd::window();
    const bool fullscreen = w != nullptr && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    bool fs = fullscreen;
    row("Fullscreen");
    if (ImGui::Checkbox("##fullscreen", &fs)) {
        s.fullscreen = fs;
        g_fullscreen_request.store(fs ? 1 : 0);
    }

    static const int kSizes[][2] = {{960, 720}, {1280, 720}, {1280, 960}, {1600, 900}, {1920, 1080}, {2560, 1440}};
    static const char* const kSizeNames[] = {"960 x 720", "1280 x 720", "1280 x 960", "1600 x 900", "1920 x 1080",
                                             "2560 x 1440"};
    int ww = 0;
    int wh = 0;
    halberd::window_size(ww, wh);
    if (fullscreen || ww <= 0) {
        ww = s.window_width;
        wh = s.window_height;
    }
    int current = -1;
    for (int i = 0; i < 6; i++) {
        if (kSizes[i][0] == ww && kSizes[i][1] == wh) current = i;
    }
    char other[32];
    snprintf(other, sizeof(other), "%d x %d", ww, wh);
    row("Window size");
    if (int chosen = 0; pick("##winsize", chosen, kSizeNames, 6, current, other)) {
        s.window_width = kSizes[chosen][0];
        s.window_height = kSizes[chosen][1];
        g_window_size_request.store((s.window_width << 16) | s.window_height);
    }

    static const char* const kRes[] = {"Match the window", "240p (original)", "480p", "720p", "960p",
                                       "1080p", "1440p", "4K (2160p)"};
    static const double kScales[] = {0, 1, 2, 3, 4, 4.5, 6, 9};
    current = s.resolution == halberd::ResolutionMode::Window     ? 0
              : s.resolution == halberd::ResolutionMode::Original ? 1
                                                                  : -1;
    for (int i = 2; i < 8 && current < 0; i++) {
        if (same_value(s.resolution_scale, kScales[i])) current = i;
    }
    snprintf(other, sizeof(other), "%.0fp", 240.0 * s.resolution_scale);
    row("Resolution");
    if (int chosen = 0; pick("##res", chosen, kRes, 8, current, other)) {
        s.resolution = chosen == 0   ? halberd::ResolutionMode::Window
                       : chosen == 1 ? halberd::ResolutionMode::Original
                                     : halberd::ResolutionMode::Manual;
        if (chosen >= 2) s.resolution_scale = kScales[chosen];
        mark(halberd::kMenuChangeGraphics);
    }
    if (s.resolution != halberd::ResolutionMode::Window) {
        static const char* const kSs[] = {"Off", "2x", "3x", "4x"};
        row("Supersampling");
        if (int chosen = 0; pick("##ssaa", chosen, kSs, 4, std::clamp(s.supersampling, 1, 4) - 1)) {
            s.supersampling = chosen + 1;
            mark(halberd::kMenuChangeGraphics);
        }
    }
    static const char* const kMsaa[] = {"Off", "2x", "4x", "8x"};
    row("Anti-aliasing (MSAA)");
    if (enum_combo("##msaa", s.msaa, kMsaa, 4)) {
        mark(halberd::kMenuChangeMsaa | halberd::kMenuChangeGraphics);
    }

    static const char* const kRates[] = {"Original", "Match the display", "60 fps", "90 fps", "120 fps",
                                         "144 fps", "165 fps", "240 fps"};
    static const int kRateValues[] = {0, 0, 60, 90, 120, 144, 165, 240};
    current = s.refresh_rate == halberd::RefreshMode::Original  ? 0
              : s.refresh_rate == halberd::RefreshMode::Display ? 1
                                                                : -1;
    for (int i = 2; i < 8 && current < 0; i++) {
        if (s.refresh_rate_target == kRateValues[i]) current = i;
    }
    snprintf(other, sizeof(other), "%d fps", s.refresh_rate_target);
    row("Frame rate");
    if (int chosen = 0; pick("##rate", chosen, kRates, 8, current, other)) {
        s.refresh_rate = chosen == 0   ? halberd::RefreshMode::Original
                         : chosen == 1 ? halberd::RefreshMode::Display
                                       : halberd::RefreshMode::Manual;
        if (chosen >= 2) s.refresh_rate_target = kRateValues[chosen];
        mark(halberd::kMenuChangeGraphics);
    }
    row("Vertical sync");
    if (ImGui::Checkbox("##vsync", &s.vsync)) {
        mark(halberd::kMenuChangeVsync);
    }
    row("Show FPS");
    ImGui::Checkbox("##showfps", &s.show_fps);
}

void texture_rows(halberd::Settings& s) {
    static const char* const kFilter3d[] = {"N64 three-point", "Bilinear", "Nearest (sharp)"};
    row("3D textures");
    if (enum_combo("##tex3d", s.texture_filter, kFilter3d, 3)) {
        mark(halberd::kMenuChangeGraphics);
    }
    static const char* const kFilter2d[] = {"Same as 3D", "Nearest (sharp)", "As the game sets"};
    row("2D images");
    enum_combo("##tex2d", s.texture_filter_2d, kFilter2d, 3);
    row("Sharp distant textures");
    if (ImGui::Checkbox("##lod", &s.sharp_distant_textures)) {
        mark(halberd::kMenuChangeGraphics);
    }
    static const char* const kXbrz[] = {"Off", "xBRZ 2x", "xBRZ 3x", "xBRZ 4x", "xBRZ 5x", "xBRZ 6x"};
    row("Upscale textures");
    if (int chosen = 0; pick("##xbrz", chosen, kXbrz, 6, s.texture_upscale >= 2 ? s.texture_upscale - 1 : 0)) {
        s.texture_upscale = chosen == 0 ? 0 : chosen + 1;
    }
    static const char* const kUpscale[] = {"Original", "Scaled images", "All"};
    row("Upscale 2D images");
    if (enum_combo("##up2d", s.upscale_2d, kUpscale, 3)) {
        mark(halberd::kMenuChangeGraphics);
    }
    static const char* const kScreen[] = {"Nearest", "Linear", "Pixel scaling"};
    row("Screen scaling");
    if (enum_combo("##filter", s.filtering, kScreen, 3)) {
        mark(halberd::kMenuChangeGraphics);
    }
}

void page_graphics(halberd::Settings& s) {
    section("Display");
    if (Rows rows{"##display"}) {
        display_rows(s);
    }
    section("Textures");
    if (Rows rows{"##textures"}) {
        texture_rows(s);
    }
    section("Renderer");
    bool can_rt = false;
    std::string info;
    {
        std::lock_guard lock{g_info_mutex};
        can_rt = g_can_raytrace;
        info = g_api_name + ", " + g_device_name;
    }
    if (Rows rows{"##renderer"}) {
        static const char* const kApi[] = {"Automatic", "Vulkan", "Direct3D 12", "Metal"};
        row("Graphics API", true);
        enum_combo("##api", s.api, kApi, 4);
        static const char* const kBuf[] = {"Double", "Triple"};
        row("Buffering", true);
        enum_combo("##buffering", s.display_buffering, kBuf, 2);
        static const char* const kColor[] = {"Automatic", "Standard", "High precision"};
        row("Color precision", true);
        enum_combo("##color", s.color_format, kColor, 3);
        bool rt = g_raytracing.load();
        row("Path tracing (beta)");
        ImGui::BeginDisabled(!can_rt);
        if (ImGui::Checkbox("##rt", &rt)) {
            g_raytracing.store(rt);
            mark(halberd::kMenuChangeRaytracing);
        }
        ImGui::EndDisabled();
    }
    hint(info.c_str());
}

// ------------------------------------------------------------ enhancements
//
// One list: the built-in enhancements, then the patches in the patches
// folder (patches.cpp). Each is switched on or off by itself; an
// enhancement's own settings show under it while it is on.

// A list entry: its switch (the name is the checkbox's label) and a tag.
bool entry(const char* name, bool& on, const char* tag = nullptr, bool usable = true) {
    focus_if_first();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    if (g_focus_first) {
        g_focus_first = false;
        g_focus_now = true;
    }
    ImGui::BeginDisabled(!usable);
    const bool changed = ImGui::Checkbox(name, &on);
    ImGui::EndDisabled();
    if (tag != nullptr) {
        ImGui::TableSetColumnIndex(1);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::TextUnformatted(tag);
        ImGui::PopStyleColor();
    }
    return changed;
}

// A setting of the entry above, indented under it.
void sub_row(const char* label) {
    focus_if_first();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::Indent(ImGui::GetFontSize() * 1.6f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::Unindent(ImGui::GetFontSize() * 1.6f);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// The widescreen shape last chosen, for switching widescreen back on.
halberd::AspectMode g_wide_mode = halberd::AspectMode::Expand;
double g_wide_target = 16.0 / 9.0;

void page_enhancements(halberd::Settings& s) {
    if (Rows rows{"##enhancements"}) {
        entry("Kirby's speed", s.kirby_speed_enabled);
        if (s.kirby_speed_enabled) {
            float speed = static_cast<float>(s.kirby_speed);
            sub_row("Speed");
            if (ImGui::SliderFloat("##kirbyspeed", &speed, 1.0f, 3.0f, "%.2fx")) {
                s.kirby_speed = std::clamp(std::round(speed * 4.0) / 4.0, 1.0, 3.0);
            }
        }

        bool wide = s.aspect_ratio != halberd::AspectMode::Original;
        if (entry("Widescreen", wide)) {
            if (wide) {
                s.aspect_ratio = g_wide_mode;
                s.aspect_ratio_target = g_wide_target;
            } else {
                g_wide_mode = s.aspect_ratio;
                g_wide_target = s.aspect_ratio_target;
                s.aspect_ratio = halberd::AspectMode::Original;
            }
            mark(halberd::kMenuChangeGraphics);
        }
        if (wide) {
            static const char* const kShapes[] = {"Match the window", "16:9", "16:10", "21:9", "32:9"};
            static const double kRatios[] = {0, 16.0 / 9.0, 16.0 / 10.0, 21.0 / 9.0, 32.0 / 9.0};
            int current = s.aspect_ratio == halberd::AspectMode::Expand ? 0 : -1;
            for (int i = 1; i < 5 && current < 0; i++) {
                if (same_value(s.aspect_ratio_target, kRatios[i])) current = i;
            }
            char other[32];
            snprintf(other, sizeof(other), "%.2f:1", s.aspect_ratio_target);
            sub_row("Shape");
            if (int chosen = 0; pick("##aspect", chosen, kShapes, 5, current, other)) {
                s.aspect_ratio = chosen == 0 ? halberd::AspectMode::Expand : halberd::AspectMode::Manual;
                if (chosen >= 1) s.aspect_ratio_target = kRatios[chosen];
                mark(halberd::kMenuChangeGraphics);
            }
            sub_row("4:3 menus & cutscenes");
            ImGui::Checkbox("##menus43", &s.menus_4_3);
        }

        if (entry("Remove black border", s.remove_black_border)) {
            mark(halberd::kMenuChangeGraphics);  // RT64's border option and the margins' repaint
        }
        entry("Co-op (experimental)", s.coop);
        if (s.coop) {
            sub_row("Boss health");
            float scale = static_cast<float>(s.coop_boss_scale);
            if (ImGui::SliderFloat("##coopboss", &scale, 0.0f, 200.0f, "+%.0f%% per extra player")) {
                s.coop_boss_scale = static_cast<int>(std::clamp(std::round(scale / 25.0f) * 25.0f, 0.0f, 200.0f));
            }
            sub_row("Friendly fire");
            ImGui::Checkbox("##coopff", &s.coop_friendly_fire);
            sub_row("P2 in cutscenes");
            ImGui::Checkbox("##coopscenes", &s.coop_cutscenes);
        }

        for (size_t i = 0; i < halberd::patch_count(); i++) {
            const halberd::PatchInfo& p = halberd::patch_info(i);
            bool on = halberd::patch_enabled(i);
            ImGui::PushID(static_cast<int>(i));
            const char* tag = !p.problem.empty() ? "can't load" : p.changes_code ? "restart" : nullptr;
            if (entry(p.name.c_str(), on, tag, p.problem.empty())) {
                halberd::patch_set_enabled(i, on);
            }
            if (!p.problem.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", p.problem.c_str());
            }
            ImGui::PopID();
        }
    }
    ImGui::Spacing();
    if (ImGui::Button("Patches folder")) {
        const std::string url = "file://" + (halberd::options().data_dir / "patches").string();
        SDL_OpenURL(url.c_str());
    }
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
        row("N64 stick");
        enum_combo("##stick", s.stick, kStick, 3);
        row("Stick works the D-pad");
        ImGui::Checkbox("##stickdpad", &s.stick_as_dpad);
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
        if (pick("##kbport", s.keyboard_port, kPorts, 5, s.keyboard_port)) {
            halberd::input_reassign_ports();
        }
    }
}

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
    const float small_size = font * 0.65f;
    ImFont* f = ImGui::GetFont();
    const ImVec2 a = f->CalcTextSizeA(big, FLT_MAX, 0.0f, main_text);
    const ImVec2 b = f->CalcTextSizeA(small_size, FLT_MAX, 0.0f, game_text);
    const float pad = font * 0.3f;
    const ImVec2 p0(font * 0.5f, font * 0.5f);
    const ImVec2 p1(p0.x + pad * 3.0f + a.x + b.x, p0.y + pad * 2.0f + a.y);
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(alpha(kPlum, 0.75f)), font * 0.3f);
    dl->AddText(f, big, ImVec2(p0.x + pad, p0.y + pad), ImGui::GetColorU32(kStarLight), main_text);
    dl->AddText(f, small_size, ImVec2(p0.x + pad * 2.0f + a.x, p0.y + pad + (a.y - b.y) * 0.8f), ImGui::GetColorU32(kMuted),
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

// Settings that take effect at the next start differ from those it started with.
bool restart_needed(const halberd::Settings& s) {
    static const halberd::Settings started = halberd::settings();  // first asked before any change
    if (s.api != started.api || s.display_buffering != started.display_buffering ||
        s.color_format != started.color_format || s.connected_ports != started.connected_ports) {
        return true;
    }
    for (size_t i = 0; i < halberd::patch_count(); i++) {
        const halberd::PatchInfo& p = halberd::patch_info(i);
        if (p.changes_code && halberd::patch_enabled(i) != p.enabled_at_start) {
            return true;
        }
    }
    return false;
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
        // With a drop-down list open, the toggle closes only the list
        // (ImGui gets the key below).
        case SDL_KEYDOWN:
            if (!event.key.repeat && !(open && g_popup_open.load()) &&
                hotkey_matches(settings().hotkey_menu, event.key.keysym.scancode, event.key.keysym.mod)) {
                menu_set_open(!open);
                return true;
            }
            break;
        case SDL_CONTROLLERBUTTONDOWN:
            if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK && !(open && g_popup_open.load())) {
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

bool halberd::menu_take_window_size_request(int& width, int& height) {
    const int r = g_window_size_request.exchange(0);
    if (r == 0) {
        return false;
    }
    width = r >> 16;
    height = r & 0xFFFF;
    return true;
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
    (void)restart_needed(settings());  // keeps the settings HALBERD started with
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

        // Footer: Resume on the left; Restart (lit when a change waits for
        // it) and Quit together on the right.
        ImGui::Separator();
        if (ImGui::Button("Resume")) {
            menu_set_open(false);
        }
        const ImGuiStyle& st = ImGui::GetStyle();
        const float restart_w = ImGui::CalcTextSize("Restart").x + st.FramePadding.x * 2.0f;
        const float quit_w = ImGui::CalcTextSize("Quit").x + st.FramePadding.x * 2.0f;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                             std::max(0.0f, ImGui::GetContentRegionAvail().x - restart_w - st.ItemSpacing.x - quit_w));
        const bool restart_due = restart_needed(s);
        if (restart_due) {
            ImGui::PushStyleColor(ImGuiCol_Button, kStar);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kStarLight);
            ImGui::PushStyleColor(ImGuiCol_Text, kPlum);
        }
        if (ImGui::Button("Restart")) {
            save_if_changed();  // the menu does not get to close normally
            halberd::request_restart();
        }
        if (restart_due) {
            ImGui::PopStyleColor(3);
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, kPinkDeep);
        if (ImGui::Button("Quit")) {
            save_if_changed();
            halberd::request_quit(0, "quit from the menu");
        }
        ImGui::PopStyleColor();

        // B (or the keyboard's B key) closes when nothing is being edited.
        // (A popup open last frame was just closed by that same key.)
        static bool popup_was_open = false;
        const bool popup_open = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        const bool back = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
                          ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (back && !ImGui::IsAnyItemActive() && !popup_open && !popup_was_open) {
            menu_set_open(false);
        }
        popup_was_open = popup_open;
        g_popup_open.store(popup_open);
    }
    ImGui::End();
    ImGui::Render();
    return ImGui::GetDrawData();
}
