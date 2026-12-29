// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The in-game settings menu (see menu.hpp): its look, its input, its pages,
// and how each setting takes effect while the game runs.

#include "menu.hpp"

#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"  // ImGui::FocusItem

#include "librecomp/mods.hpp"

#include "asset_dump.hpp"
#include "game_audio.hpp"
#include "asset_packs.hpp"
#include "model_packs.hpp"
#include "visitors.hpp"
#include "button_icons.hpp"
#include "halberd.hpp"
#include "native_mods.hpp"
#include "online.hpp"
#include "settings.hpp"
#include "shader_filters.hpp"

namespace {

std::atomic<bool> g_open{false};
std::atomic<bool> g_holding{false};  // menu_hold_game has the game waiting
std::atomic<uint32_t> g_settings_changes{0};  // settings changed while it was open (menu_hold_game)
std::atomic<bool> g_popup_open{false};  // a drop-down list is open (present thread -> main thread)
std::atomic<bool> g_typing{false};      // a text box has the keyboard (present thread -> main thread)
std::atomic<bool> g_clipboard_wanted{false};  // "Paste": the main thread reads it (menu_main_thread)
std::mutex g_clipboard_mutex;
std::optional<std::string> g_clipboard;
std::optional<std::string> g_to_clipboard;  // "Copy": likewise
std::string g_portable_problem;
std::atomic<uint32_t> g_changes{0};
std::atomic<int> g_fullscreen_request{-1};  // -1 none, 0 windowed, 1 fullscreen
std::atomic<int> g_window_w{1};
std::atomic<int> g_window_h{1};

std::mutex g_info_mutex;
std::string g_api_name = "?";
std::string g_device_name = "?";

// Input for ImGui, queued on the main thread and handed over on the present
// thread at the start of each menu frame (ImGui is not thread safe).
struct InputEvent {
    enum class Kind { Key, AnalogKey, MousePos, MouseButton, Wheel, Text } kind;
    ImGuiKey key = ImGuiKey_None;
    bool down = false;
    float x = 0.0f;
    float y = 0.0f;
    int button = 0;
    char text[SDL_TEXTINPUTEVENT_TEXT_SIZE] = "";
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
        default: break;
    }
    if (g_typing.load()) {  // the letters are text's
        return sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z ? static_cast<ImGuiKey>(ImGuiKey_A + (sc - SDL_SCANCODE_A)) : ImGuiKey_None;
    }
    // The game's keys mean the same in the menu: A's chooses, B's goes back,
    // L's and R's switch pages (X, C, A and S unless rebound).
    using halberd::Control;
    static const std::pair<Control, ImGuiKey> kGameKeys[] = {
        {Control::A, ImGuiKey_Space}, {Control::B, ImGuiKey_Escape},
        {Control::L, ImGuiKey_A}, {Control::R, ImGuiKey_S},
    };
    std::lock_guard lock{halberd::bindings_mutex()};
    const auto& players = halberd::settings().players;
    const bool any = std::any_of(players.begin(), players.end(), [](const auto& p) { return p.keyboard(); });
    for (size_t p = 0; p < players.size(); p++) {
        if (any ? !players[p].keyboard() : p != 0) continue;  // (nobody on it: player 1's keys)
        for (const auto& [control, key] : kGameKeys) {
            const std::vector<int>& keys = players[p].keys[static_cast<int>(control)];
            if (std::find(keys.begin(), keys.end(), static_cast<int>(sc)) != keys.end()) {
                return key;
            }
        }
    }
    return ImGuiKey_None;
}

// What each key went down as, so it goes up as the same key after a rebind
// (main thread).
ImGuiKey g_key_down_as[SDL_NUM_SCANCODES] = {};

ImGuiKey pad_key_for(Uint8 button) {
    switch (button) {
        case SDL_CONTROLLER_BUTTON_A: return ImGuiKey_GamepadFaceDown;
        case SDL_CONTROLLER_BUTTON_B: return ImGuiKey_GamepadFaceRight;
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

// The menu's own key and controller button (Settings::hotkey_menu, menu_pad).
bool is_menu_key(int scancode, Uint16 sdl_mods) {
    std::lock_guard lock{halberd::bindings_mutex()};
    return hotkey_matches(halberd::settings().hotkey_menu, scancode, sdl_mods);
}
bool is_menu_pad(const halberd::PadInput& in) {
    std::lock_guard lock{halberd::bindings_mutex()};
    const auto& list = halberd::settings().menu_pad;
    return std::find(list.begin(), list.end(), in) != list.end();
}
halberd::PadInput pad_button(Uint8 button) {
    halberd::PadInput in;
    in.kind = halberd::PadInput::Kind::Button;
    in.index = button;
    return in;
}
// A trigger or stick pushed past where it counts, just now.
bool pushed(const SDL_Event& event, float before, float now, halberd::PadInput& in) {
    const float t = std::max(0.5f, static_cast<float>(halberd::settings().axis_threshold));
    if (event.type != SDL_CONTROLLERAXISMOTION || std::fabs(now) < t || std::fabs(before) >= t) return false;
    in.kind = now > 0.0f ? halberd::PadInput::Kind::AxisPositive : halberd::PadInput::Kind::AxisNegative;
    in.index = event.caxis.axis;
    return true;
}

// ------------------------------------------------------------ rebinding
//
// Choosing a cell of the Controls page's Buttons table waits for the next
// key (a keyboard player's) or controller button, trigger or stick push. The main thread takes that press in
// menu_handle_event, before the menu, the hotkeys or the game see it; the
// menu binds it on its next frame. The menu's own key or button (or B,
// waiting for a key) cancels; Backspace clears. For the menu's own row any
// key or button counts.

constexpr int kWaitKey = 1;
constexpr int kWaitPad = 2;
std::atomic<bool> g_wait_menu{false};  // it is the menu's own row
// 0, or a wait's serial * 4 + kWaitKey / kWaitPad: set by the menu, ended
// by the main thread once it has an answer.
std::atomic<int> g_wait{0};

struct Caught {
    enum class What { Nothing, Key, Pad, Clear, Cancel, Refused } what = What::Nothing;
    int wait = 0;  // the g_wait it answers
    int scancode = 0;
    halberd::PadInput pad;
};
std::mutex g_caught_mutex;
Caught g_caught;

// Main thread: each controller axis's last position, so a stick already
// pushed when the wait starts must come back before it counts.
std::map<std::pair<SDL_JoystickID, int>, float> g_axis_last;

// A key can be bound if the file can name it and it is no hotkey of its
// own (the menu's Escape among them).
bool key_bindable(SDL_Scancode sc, bool for_menu) {
    const char* name = SDL_GetScancodeName(sc);
    if (name == nullptr || name[0] == '\0' || SDL_GetScancodeFromName(name) != sc) {
        return false;
    }
    const halberd::Settings& s = halberd::settings();
    std::lock_guard lock{halberd::bindings_mutex()};
    for (const auto* list : {&s.hotkey_menu, &s.hotkey_fullscreen, &s.hotkey_quit}) {
        if (for_menu && list == &s.hotkey_menu) continue;
        for (const halberd::Hotkey& hk : *list) {
            if (hk.mods == 0 && hk.scancode == sc) {
                return false;
            }
        }
    }
    return true;
}

// The stick moves the menu's cursor: it is let go there while a cell waits.
void queue_stick_rest() {
    for (ImGuiKey k : {ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight, ImGuiKey_GamepadLStickUp,
                       ImGuiKey_GamepadLStickDown}) {
        queue_input({InputEvent::Kind::AnalogKey, k, false});
    }
}

// Main thread, while a cell waits: true if the event was taken (nothing
// else acts on it). Releases still reach the menu, so nothing stays held.
bool catch_for_binding(const SDL_Event& event, float axis_before, float axis_now) {
    int wait = g_wait.load();
    if (wait == 0) {
        return false;
    }
    const bool want_pad = (wait & 3) == kWaitPad, for_menu = g_wait_menu.load();
    Caught c;
    c.wait = wait;
    switch (event.type) {
        case SDL_KEYDOWN: {
            const SDL_Scancode sc = event.key.keysym.scancode;
            if (event.key.repeat) {
                return true;
            }
            if ((sc == SDL_SCANCODE_ESCAPE || is_menu_key(sc, event.key.keysym.mod)) && (want_pad || !for_menu)) {
                c.what = Caught::What::Cancel;
            } else if (sc == SDL_SCANCODE_BACKSPACE) {
                c.what = Caught::What::Clear;
            } else if (!want_pad) {
                c.what = key_bindable(sc, for_menu) ? Caught::What::Key : Caught::What::Refused;
                c.scancode = sc;
            }
            break;
        }
        case SDL_CONTROLLERBUTTONDOWN:
            c.pad = pad_button(event.cbutton.button);
            if (want_pad ? !for_menu && is_menu_pad(c.pad) : event.cbutton.button == SDL_CONTROLLER_BUTTON_B || is_menu_pad(c.pad)) {
                c.what = Caught::What::Cancel;
            } else if (want_pad) {
                c.what = Caught::What::Pad;
            }
            break;
        case SDL_CONTROLLERAXISMOTION: {
            queue_stick_rest();
            if (want_pad && pushed(event, axis_before, axis_now, c.pad)) {
                c.what = !for_menu && is_menu_pad(c.pad) ? Caught::What::Cancel : Caught::What::Pad;
            }
            break;
        }
        default:
            return false;
    }
    if (c.what != Caught::What::Nothing) {
        std::lock_guard lock{g_caught_mutex};
        g_caught = c;
        if (c.what != Caught::What::Refused) {
            g_wait.compare_exchange_strong(wait, 0);
        }
    }
    return true;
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
const ImVec4 kOff{0.60f, 0.58f, 0.60f, 1.00f};  // what is not ticked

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

// A five-pointed star with round corners, the game's warp star.
void draw_star(ImDrawList* dl, ImVec2 center, float radius, ImU32 color) {
    ImVec2 at[10];
    for (int i = 0; i < 10; i++) {
        const float r = (i % 2 == 0) ? radius * 1.12f : radius * 0.62f;  // (the round tips end short of these)
        const float a = -1.5707963f + static_cast<float>(i) * 0.6283185f;
        at[i] = ImVec2(center.x + std::cos(a) * r, center.y + std::sin(a) * r);
    }
    for (int i = 0; i < 10; i++) {
        const ImVec2 &before = at[(i + 9) % 10], &corner = at[i], &after = at[(i + 1) % 10];
        const float t = (i % 2 == 0) ? 0.48f : 0.30f;  // how much of each side the corner's curve takes
        dl->PathLineTo(ImVec2(corner.x + (before.x - corner.x) * t, corner.y + (before.y - corner.y) * t));
        dl->PathBezierQuadraticCurveTo(corner, ImVec2(corner.x + (after.x - corner.x) * t, corner.y + (after.y - corner.y) * t), 10);
    }
    dl->PathFillConcave(color);
}

// The X in the window's top right corner: closes the menu. For the mouse;
// the keyboard's and controller's focus skips it (Escape and B close).
bool close_button(ImDrawList* dl, float size) {
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const ImVec2 at(cursor.x + ImGui::GetContentRegionAvail().x - size, cursor.y);
    ImGui::SetCursorScreenPos(at);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    const bool pressed = ImGui::InvisibleButton("##close", ImVec2(size, size));
    ImGui::PopItemFlag();
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 mid(at.x + size * 0.5f, at.y + size * 0.5f);
    dl->AddCircleFilled(mid, size * 0.5f, ImGui::GetColorU32(held ? kPinkDeep : hovered ? kPinkLight : kPink));
    const float arm = size * 0.19f, thick = size * 0.15f;
    const ImU32 white = ImGui::GetColorU32(hovered && !held ? kPlum : ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    for (const float side : {-1.0f, 1.0f}) {
        const ImVec2 from(mid.x - arm, mid.y - arm * side), to(mid.x + arm, mid.y + arm * side);
        dl->AddLine(from, to, white, thick);
        dl->AddCircleFilled(from, thick * 0.5f, white);
        dl->AddCircleFilled(to, thick * 0.5f, white);
    }
    ImGui::SetCursorScreenPos(cursor);
    return pressed;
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
    explicit Rows(const char* id, float label = 16.0f) {
        open_ = ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX);
        if (open_) {
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * label);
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
// Small, after what it is about: a change is for the next start.
bool hosting() { return halberd::online::in_session() && halberd::online::session_me() == 0; }
void save_if_changed();
bool restart_needed(const halberd::Settings& s);

void restart_tag(const char* when = nullptr) {
    if (when == nullptr) when = hosting() ? "Start Again" : "Restart";  // (Restart leaves the online game)
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::PushFont(nullptr, ImGui::GetFontSize() * 0.75f);
    ImGui::TextUnformatted(when);
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

void row(const char* label, bool restart = false) {
    focus_if_first();  // the previous row's control
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (restart) restart_tag();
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

// Text with arrows: the font has none, so \x01-\x04 (up, down, left,
// right) are drawn as small triangles.
bool is_arrow(char c) {
    return c >= 1 && c <= 4;
}

float rich_width(std::string_view t) {
    float w = 0.0f;
    size_t run = 0;
    for (size_t i = 0; i <= t.size(); i++) {
        if (i == t.size() || is_arrow(t[i])) {
            w += ImGui::CalcTextSize(t.data() + run, t.data() + i).x;
            w += i < t.size() ? ImGui::GetFontSize() * 0.8f : 0.0f;
            run = i + 1;
        }
    }
    return w;
}

void rich_text(ImDrawList* dl, ImVec2 pos, std::string_view t, ImU32 color) {
    const float font = ImGui::GetFontSize();
    size_t run = 0;
    for (size_t i = 0; i <= t.size(); i++) {
        if (i < t.size() && !is_arrow(t[i])) {
            continue;
        }
        dl->AddText(ImGui::GetFont(), font, pos, color, t.data() + run, t.data() + i);
        pos.x += ImGui::CalcTextSize(t.data() + run, t.data() + i).x;
        run = i + 1;
        if (i == t.size()) {
            break;
        }
        // Pointing up, then turned a quarter at a time (clockwise points).
        const float x = pos.x + font * 0.4f;
        const float y = pos.y + font * 0.5f;
        const float r = font * 0.27f;
        const float b = r * 0.75f;
        switch (t[i]) {
            case 1: dl->AddTriangleFilled({x, y - r}, {x + r, y + b}, {x - r, y + b}, color); break;
            case 2: dl->AddTriangleFilled({x - r, y - b}, {x + r, y - b}, {x, y + r}, color); break;
            case 3: dl->AddTriangleFilled({x - r, y}, {x + b, y - r}, {x + b, y + r}, color); break;
            default: dl->AddTriangleFilled({x + r, y}, {x - b, y + r}, {x - b, y - r}, color); break;
        }
        pos.x += font * 0.8f;
    }
}

// A line of text with arrows, at the height of a framed control's text.
void rich_label(std::string_view t, const ImVec4& color) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(rich_width(t), ImGui::GetFrameHeight()));
    rich_text(ImGui::GetWindowDrawList(), ImVec2(p.x, p.y + ImGui::GetStyle().FramePadding.y), t,
              ImGui::GetColorU32(color));
}

// Where a slider's knob is under its value, the value is dark, not light. (Its
// knob is placed as ImGui::SliderBehavior does.)
void value_over_knob(const char* value, float at, int steps) {
    if (ImGui::TempInputIsActive(ImGui::GetItemID())) return;  // (typed)
    const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    const float room = to.x - from.x - 4.0f;
    const float knob = std::min(room, std::max(ImGui::GetStyle().GrabMinSize, steps > 0 ? room / static_cast<float>(steps + 1) : 0.0f));
    const float left = from.x + 2.0f + (room - knob) * std::clamp(at, 0.0f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, kPlum);
    const ImRect clip(ImVec2(left, from.y), ImVec2(left + knob, to.y));
    ImGui::RenderTextClipped(from, to, value, nullptr, nullptr, ImVec2(0.5f, 0.5f), &clip);
    ImGui::PopStyleColor();
}
bool slider(const char* label, int* v, int min, int max, const char* format = "%d", ImGuiSliderFlags flags = 0) {
    const bool changed = ImGui::SliderInt(label, v, min, max, format, flags);
    char value[64];
    snprintf(value, sizeof(value), format, *v);
    value_over_knob(value, max > min ? static_cast<float>(*v - min) / static_cast<float>(max - min) : 0.0f, max - min);
    return changed;
}
bool slider(const char* label, float* v, float min, float max, const char* format, ImGuiSliderFlags flags = 0) {
    const bool changed = ImGui::SliderFloat(label, v, min, max, format, flags);
    char value[64];
    snprintf(value, sizeof(value), format, *v);
    value_over_knob(value, max > min ? (*v - min) / (max - min) : 0.0f, 0);
    return changed;
}

// (With an edge: one that is not ticked has the page's color.)
bool tick_box(const char* label, bool* on) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.0f, std::round(ImGui::GetFontSize() / 12.0f)));
    const bool changed = ImGui::Checkbox(label, on);
    ImGui::PopStyleVar();
    return changed;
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

// One list: 4:3 is the game's own shape, the rest are widescreen.
void aspect_row(halberd::Settings& s) {
    static const char* const kShapes[] = {"4:3 (Original)", "Match the Window", "16:9", "16:10", "21:9", "32:9"};
    static const double kRatios[] = {0, 0, 16.0 / 9.0, 16.0 / 10.0, 21.0 / 9.0, 32.0 / 9.0};
    int current = s.aspect_ratio == halberd::AspectMode::Original ? 0 : s.aspect_ratio == halberd::AspectMode::Expand ? 1 : -1;
    for (int i = 2; i < 6 && current < 0; i++) {
        if (same_value(s.aspect_ratio_target, kRatios[i])) current = i;
    }
    char other[32];
    snprintf(other, sizeof(other), "%.2f:1", s.aspect_ratio_target);
    row("Aspect Ratio");
    if (int chosen = 0; pick("##aspect", chosen, kShapes, 6, current, other)) {
        s.aspect_ratio = chosen == 0   ? halberd::AspectMode::Original
                         : chosen == 1 ? halberd::AspectMode::Expand
                                       : halberd::AspectMode::Manual;
        if (chosen >= 2) s.aspect_ratio_target = kRatios[chosen];
        mark(halberd::kMenuChangeGraphics);
    }
}

void screen_rows(halberd::Settings& s) {
    SDL_Window* w = halberd::window();
    const bool fullscreen = w != nullptr && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    bool fs = fullscreen;
    row("Fullscreen");
    if (tick_box("##fullscreen", &fs)) {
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
    row("Window Size");
    if (int chosen = 0; pick("##winsize", chosen, kSizeNames, 6, current, other)) {
        s.window_width = kSizes[chosen][0];
        s.window_height = kSizes[chosen][1];
        g_window_size_request.store((s.window_width << 16) | s.window_height);
    }

    aspect_row(s);
    row("Remove Black Border");
    if (tick_box("##border", &s.remove_black_border)) {
        mark(halberd::kMenuChangeGraphics);  // RT64's border option and the margins' repaint
    }
    row("Show FPS");
    tick_box("##showfps", &s.show_fps);
}

void quality_rows(halberd::Settings& s) {
    int current = -1;
    char other[32];
    static const char* const kRes[] = {"Match the Window", "240p (Original)", "480p", "720p", "960p",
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
    row("Anti-Aliasing (MSAA)");
    if (enum_combo("##msaa", s.msaa, kMsaa, 4)) {
        mark(halberd::kMenuChangeMsaa | halberd::kMenuChangeGraphics);
    }

    static const char* const kRates[] = {"Original", "Match the Display", "60 FPS", "90 FPS", "120 FPS",
                                         "144 FPS", "165 FPS", "240 FPS"};
    static const int kRateValues[] = {0, 0, 60, 90, 120, 144, 165, 240};
    current = s.refresh_rate == halberd::RefreshMode::Original  ? 0
              : s.refresh_rate == halberd::RefreshMode::Display ? 1
                                                                : -1;
    for (int i = 2; i < 8 && current < 0; i++) {
        if (s.refresh_rate_target == kRateValues[i]) current = i;
    }
    snprintf(other, sizeof(other), "%d fps", s.refresh_rate_target);
    row("Frame Rate");
    if (int chosen = 0; pick("##rate", chosen, kRates, 8, current, other)) {
        s.refresh_rate = chosen == 0   ? halberd::RefreshMode::Original
                         : chosen == 1 ? halberd::RefreshMode::Display
                                       : halberd::RefreshMode::Manual;
        if (chosen >= 2) s.refresh_rate_target = kRateValues[chosen];
        mark(halberd::kMenuChangeGraphics);
    }
    row("Vertical Sync");
    if (tick_box("##vsync", &s.vsync)) {
        mark(halberd::kMenuChangeVsync);
    }
}

// ------------------------------------------------------------ filters
//
// Shader presets (shader_filters.cpp) from the shipped filters folder and
// <data dir>/filters, looked for again each time a list opens.

std::vector<halberd::filters::Preset> g_presets[2];  // texture, screen
bool g_presets_read = false;

void read_presets(bool again) {
    using halberd::filters::Kind;
    if (again) halberd::filters::rescan();
    if (again || !g_presets_read) {
        g_presets[0] = halberd::filters::presets(Kind::Texture);
        g_presets[1] = halberd::filters::presets(Kind::Screen);
        g_presets_read = true;
    }
}

// A muted line under the row above, in its value column.
void note_row(const std::string& text) {
    focus_if_first();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// A list of Off, `fixed` entries ("" ids: none), then the presets; true
// when `id` changed.
bool preset_combo(const char* widget, halberd::filters::Kind kind, std::string& id,
                  const std::vector<std::pair<std::string, std::string>>& fixed) {
    const bool with_scale = kind == halberd::filters::Kind::Texture;
    const std::vector<halberd::filters::Preset>& list = g_presets[with_scale ? 0 : 1];
    read_presets(false);
    std::string current = id.empty() ? "Off" : "";
    for (const auto& [fid, label] : fixed) {
        if (fid == id) current = label;
    }
    for (const halberd::filters::Preset& p : list) {
        if (current.empty() && p.id == id) current = p.name;
    }
    if (halberd::filters::Preset p; current.empty() && halberd::filters::find(kind, id, p)) {
        current = p.name;  // an older setting's id
    }
    if (current.empty()) current = id + " (Not Found)";
    bool changed = false;
    if (ImGui::BeginCombo(widget, current.c_str())) {
        if (ImGui::IsWindowAppearing()) read_presets(true);
        auto item = [&](const std::string& value, const std::string& label) {
            const bool selected = value == id;
            if (ImGui::Selectable(label.c_str(), selected) && !selected) {
                id = value;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        };
        item("", "Off");
        for (const auto& [fid, label] : fixed) item(fid, label);
        for (size_t i = 0; i < list.size(); i++) {
            const halberd::filters::Preset& p = list[i];
            ImGui::PushID(static_cast<int>(i));
            item(p.id, with_scale ? p.name + " (" + std::to_string(p.scale) + "x)" : p.name);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void texture_filter_rows(halberd::Settings& s) {
    row("Texture Filter");
    static const std::vector<std::pair<std::string, std::string>> kBuiltin = [] {
        std::vector<std::pair<std::string, std::string>> list = {{halberd::filters::kXbrzCpu, "xBRZ (CPU)"}};
        for (const halberd::filters::PixelFilter& p : halberd::filters::kPixelFilters) list.emplace_back(p.id, p.name);
        return list;
    }();
    preset_combo("##texpreset", halberd::filters::Kind::Texture, s.texture_filter_preset, kBuiltin);
    if (s.texture_filter_preset == halberd::filters::kXbrzCpu) {
        static const char* const kXbrz[] = {"2x", "3x", "4x", "5x", "6x"};
        row("xBRZ Scale");
        if (int chosen = 0; pick("##xbrz", chosen, kXbrz, 5, std::clamp(s.texture_upscale, 2, 6) - 2)) {
            s.texture_upscale = chosen + 2;
        }
    } else if (!s.texture_filter_preset.empty()) {
        const bool shader = !halberd::filters::cpu_texture_filter(s.texture_filter_preset);  // (Pixelated: no options)
        if (const std::string why = halberd::filters::texture_problem(); shader && !why.empty()) note_row(why);
    } else if (const std::string why = halberd::filters::guard_note(halberd::filters::Kind::Texture); !why.empty()) {
        note_row(why);
    }
}

void screen_filter_rows(halberd::Settings& s) {
    row("Screen Filter");
    preset_combo("##screenpreset", halberd::filters::Kind::Screen, s.screen_filter_preset, {});
    if (!s.screen_filter_preset.empty()) {
        if (const std::string why = halberd::filters::screen_problem(); !why.empty()) note_row(why);
    } else if (const std::string why = halberd::filters::guard_note(halberd::filters::Kind::Screen); !why.empty()) {
        note_row(why);
    }
}

void texture_rows(halberd::Settings& s) {
    static const char* const kFilter3d[] = {"N64 Three-Point", "Bilinear", "Nearest (Sharp)"};
    row("3D Texture Smoothing");
    if (enum_combo("##tex3d", s.texture_filter, kFilter3d, 3)) {
        mark(halberd::kMenuChangeGraphics);
    }
    static const char* const kFilter2d[] = {"Same as 3D", "Nearest (Sharp)", "As the Game Sets"};
    row("2D Image Smoothing");
    enum_combo("##tex2d", s.texture_filter_2d, kFilter2d, 3);
    row("Sharp Distant Textures");
    if (tick_box("##lod", &s.sharp_distant_textures)) {
        mark(halberd::kMenuChangeGraphics);
    }
    texture_filter_rows(s);
    static const char* const kUpscale[] = {"Original", "Scaled Images", "All"};
    row("High-Resolution 2D Images");
    if (enum_combo("##up2d", s.upscale_2d, kUpscale, 3)) {
        mark(halberd::kMenuChangeGraphics);
    }
}

void sub_row(const char* label, bool on = true, int depth = 1);

// An effect: its switch, then how strong it is.
void effect_row(const char* name, halberd::Effect& e, bool all) {
    sub_row(name, all && e.on);
    ImGui::PushID(name);
    tick_box("##on", &e.on);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::BeginDisabled(!e.on);
    slider("##amount", &e.amount, 1, 100, "%d%%");
    ImGui::EndDisabled();
    ImGui::PopID();
}

void effect_rows(halberd::Settings& s) {
    row("Post-Processing");
    tick_box("##effects", &s.effects);
    ImGui::BeginDisabled(!s.effects);
    effect_row("Ambient Occlusion", s.ambient_occlusion, s.effects);
    effect_row("Bloom", s.bloom, s.effects);
    sub_row("Bloom Threshold", s.effects && s.bloom.on, 2);
    ImGui::BeginDisabled(!s.bloom.on);
    slider("##threshold", &s.bloom_threshold, 0, 100, "%d%%");
    ImGui::EndDisabled();
    effect_row("Depth of Field", s.depth_of_field, s.effects);
    effect_row("Motion Blur", s.motion_blur, s.effects);
    ImGui::EndDisabled();
}

void experimental_rows(halberd::Settings& s) {
    row("Experimental");
    tick_box("##experimental", &s.experimental);
    ImGui::BeginDisabled(!s.experimental);
    effect_row("Edge Bevel", s.edge_bevel, s.experimental);
    sub_row("Bevel Width", s.experimental && s.edge_bevel.on, 2);
    ImGui::BeginDisabled(!s.edge_bevel.on);
    slider("##bevelwidth", &s.edge_bevel_width, 1, 100, "%d%%");
    ImGui::EndDisabled();
    effect_row("Mesh Blend", s.mesh_blend, s.experimental);
    sub_row("Blend Width", s.experimental && s.mesh_blend.on, 2);
    ImGui::BeginDisabled(!s.mesh_blend.on);
    slider("##blendwidth", &s.mesh_blend_width, 1, 100, "%d%%");
    ImGui::EndDisabled();
    sub_row("Path Tracing", s.experimental && s.path_tracing);
    tick_box("##rt", &s.path_tracing);
    ImGui::EndDisabled();
}

void page_display(halberd::Settings& s) {
    section("Screen");
    if (Rows rows{"##screen"}) {
        screen_rows(s);
    }
    section("Quality");
    if (Rows rows{"##quality"}) {
        quality_rows(s);
    }
    section("Textures");
    if (Rows rows{"##textures"}) {
        texture_rows(s);
    }
    section("Picture");
    if (Rows rows{"##picture"}) {
        screen_filter_rows(s);
        static const char* const kScreen[] = {"Nearest", "Linear", "Pixel Scaling"};
        row("Screen Scaling");
        if (enum_combo("##filter", s.filtering, kScreen, 3)) {
            mark(halberd::kMenuChangeGraphics);
        }
    }
    if (ImGui::Button("Filters Folder")) {
        const std::string url = "file://" + halberd::filters::user_folder().string();
        SDL_OpenURL(url.c_str());
    }
    // The saved filtered textures (measured when the menu opens and after
    // clearing); they are made again as they are drawn.
    ImGui::SameLine();
    const uint64_t bytes = halberd::texture_cache_bytes();
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char clear_label[64] = "Clear Filter Cache (empty)";
    if (bytes != 0) snprintf(clear_label, sizeof(clear_label), "Clear Filter Cache (%.*f MB)", mb < 10.0 ? 1 : 0, mb);
    ImGui::BeginDisabled(bytes == 0);
    if (ImGui::Button(clear_label)) halberd::texture_cache_clear();
    ImGui::EndDisabled();
    section("Effects");
    if (Rows rows{"##effects"}) {
        effect_rows(s);
        experimental_rows(s);
    }
    section("Advanced");
    std::string info;
    {
        std::lock_guard lock{g_info_mutex};
        info = g_api_name + ", " + g_device_name;
    }
    if (Rows rows{"##renderer"}) {
#if defined(_WIN32)  // (the other systems have one)
        static const char* const kApi[] = {"Automatic", "Vulkan", "Direct3D 12"};
        row("Graphics API", true);
        enum_combo("##api", s.api, kApi, 3);
#endif
        static const char* const kBuf[] = {"Double", "Triple"};
        row("Buffering", true);
        enum_combo("##buffering", s.display_buffering, kBuf, 2);
        static const char* const kColor[] = {"Automatic", "Standard", "High Precision"};
        row("Color Precision", true);
        enum_combo("##color", s.color_format, kColor, 3);
    }
    hint(info.c_str());
}

// ------------------------------------------------------------ mods and cheats
//
// A list each (mods.cpp, cheats.cpp), an entry switched on or off by itself;
// the row opens its options.

// A list entry: its switch and a tag. The name switches it too, unless
// something is under the entry (`folds`): then the row opens that, fold().
bool entry(const char* name, bool& on, const char* tag = nullptr, bool usable = true, bool restart = false, bool folds = false) {
    focus_if_first();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    if (g_focus_first) {
        g_focus_first = false;
        g_focus_now = true;
    }
    // With no tag beside it, a long name runs on into that column.
    const bool wide = tag == nullptr || *tag == '\0';
    if (wide) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImGuiTable* table = ImGui::GetCurrentTable();
        ImGui::PushClipRect(ImVec2(at.x, table->InnerClipRect.Min.y), table->InnerClipRect.Max, false);
    }
    ImGui::BeginDisabled(!usable);
    ImGui::PushStyleColor(ImGuiCol_Text, on ? kCream : kOff);
    const bool changed = tick_box(folds ? "##on" : name, &on);
    if (folds) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted(name);
    }
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    if (wide) {
        ImGui::PopClipRect();
    } else {
        ImGui::TableSetColumnIndex(1);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, on ? kMuted : kOff);
        ImGui::TextUnformatted(tag);
        ImGui::PopStyleColor();
        if (restart) restart_tag();
    }
    return changed;
}

// At the end of an entry's row, the arrow that shows and hides what is under
// it, as a click anywhere else on the row does; true while shown (until
// HALBERD ends).
bool fold(const std::string& id) {
    static std::set<std::string> open;
    const float size = ImGui::GetFrameHeight();
    ImGui::TableSetColumnIndex(1);
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - size));
    bool turn = ImGui::ArrowButton("##fold", open.count(id) != 0 ? ImGuiDir_Up : ImGuiDir_Down);
    const ImGuiTable* table = ImGui::GetCurrentTable();
    const ImRect row(table->InnerClipRect.Min.x, table->RowPosY1, table->InnerClipRect.Max.x, ImGui::GetItemRectMax().y + ImGui::GetStyle().CellPadding.y);
    if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && row.Contains(ImGui::GetIO().MousePos)) {
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.35f));
        turn |= ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    }
    if (turn && open.erase(id) == 0) open.insert(id);
    return open.count(id) != 0;
}

// An entry without a switch of its own, only others under it.
void group_entry(const char* name, const char* tag) {
    focus_if_first();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const float in = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;  // (where the other names are)
    ImGui::Indent(in);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, kCream);
    ImGui::TextUnformatted(name);
    ImGui::PopStyleColor();
    ImGui::Unindent(in);
    ImGui::TableSetColumnIndex(1);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextUnformatted(tag);
    ImGui::PopStyleColor();
}

// A setting of the entry above, indented under its name; muted while off.
void sub_row(const char* label, bool on, int depth) {
    focus_if_first();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const float in = float(depth - 1) * ImGui::GetFontSize() + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetFontSize();
    ImGui::Indent(in);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, on ? kCream : kOff);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::Unindent(in);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// Why the entry above cannot be used, or is off.
void problem_line(const std::string& problem) {
    if (problem.empty()) return;
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::PushStyleColor(ImGuiCol_Text, kStar);
    ImGui::TextWrapped("%s", problem.c_str());
    ImGui::PopStyleColor();
}

void open_path(const std::filesystem::path& path) {
    const std::u8string text = u8"file://" + path.u8string();
    SDL_OpenURL(reinterpret_cast<const char*>(text.c_str()));
}

void open_folder(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    open_path(folder);
}

// Muted while there is no such file.
void open_file_button(const char* label, const std::filesystem::path& file) {
    std::error_code ec;
    ImGui::BeginDisabled(!std::filesystem::is_regular_file(file, ec));
    if (ImGui::Button(label)) {
        fflush(stdout);  // (the log's last lines)
        open_path(file);
    }
    ImGui::EndDisabled();
}

// Alphabetical, capitals or not.
bool name_before(const std::string& a, const std::string& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) < std::tolower(y);
    });
}

// How a number option reads; the mods HALBERD comes with say more.
std::string number_format(const std::string& mod, const std::string& option, const recomp::config::ConfigOptionNumber& n) {
    static const std::map<std::pair<std::string, std::string>, const char*> kFormats = {
        {{"halberd_co_op", "boss_health"}, "+%.0f%% per player"},
        {{"halberd_co_op", "flight_exhaustion"}, "+%.0f%% per rider"},
        {{"halberd_kirby_tweaks", "speed"}, "%.2fx"},
    };
    if (auto it = kFormats.find({mod, option}); it != kFormats.end()) return it->second;
    return "%." + std::to_string(std::clamp(n.precision, 0, 6)) + "f" + (n.percent ? "%%" : "");
}

bool has_options(const std::string& id) {
    const auto options = recomp::mods::get_mod_config_schema(id).options;
    return std::any_of(options.begin(), options.end(), [](const auto& o) { return !o.hidden; });
}

// A mod's options from its mod.json's config_schema, by name; muted while the
// mod is off.
void mod_option_rows(const std::string& id, bool on) {
    namespace rc = recomp::config;
    namespace rm = recomp::mods;
    std::vector<rc::ConfigOption> options = rm::get_mod_config_schema(id).options;
    std::stable_sort(options.begin(), options.end(), [](const auto& a, const auto& b) { return name_before(a.name, b.name); });
    for (const rc::ConfigOption& o : options) {
        if (o.hidden) continue;
        const rc::ConfigValueVariant value = rm::get_mod_config_value(id, o.id);
        std::optional<rc::ConfigValueVariant> changed;
        ImGui::PushID(o.id.c_str());
        const bool* ticked = std::get_if<bool>(&value);
        sub_row(o.name.c_str(), on && (ticked == nullptr || *ticked));
        // (infinite flight: no exhaustion at all)
        // (the HUD's style: the game's own setting, in the save file)
        const bool in_file = id == "halberd_hud_tweaks" && o.id == "style";
        const int style = in_file ? halberd::game_audio::hud_style() : 0;
        ImGui::BeginDisabled(!on || (id == "halberd_co_op" && o.id == "flight_exhaustion" && halberd::infinite_flight_now()) ||
                             (in_file && (style < 0 || halberd::online::shared_game())));
        if (const auto* n = std::get_if<rc::ConfigOptionNumber>(&o.variant)) {
            const double* stored = std::get_if<double>(&value);
            const double now = in_file ? std::max(style, 0) + 1 : stored != nullptr ? *stored : n->default_value;
            float v = static_cast<float>(now);
            if (slider("##number", &v, static_cast<float>(n->min), static_cast<float>(n->max),
                                   number_format(id, o.id, *n).c_str())) {
                double d = v;
                if (n->step > 0.0) {
                    d = n->min + std::round((d - n->min) / n->step) * n->step;
                    // A press of a key or button moves it less than a step: a whole one.
                    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && std::abs(d - now) < n->step * 0.5) {
                        d = now + (v > static_cast<float>(now) ? n->step : -n->step);
                    }
                }
                d = std::clamp(d, n->min, n->max);
                if (d != now) changed = d;
            }
        } else if (const auto* b = std::get_if<rc::ConfigOptionBool>(&o.variant)) {
            const bool* now = std::get_if<bool>(&value);
            bool v = now != nullptr ? *now : b->default_value;
            if (tick_box("##bool", &v)) changed = v;
        } else if (const auto* e = std::get_if<rc::ConfigOptionEnum>(&o.variant)) {
            const uint32_t* now = std::get_if<uint32_t>(&value);
            const uint32_t v = now != nullptr ? *now : e->default_value;
            const auto at = e->find_option_from_value(v);
            if (ImGui::BeginCombo("##enum", at != e->options.end() ? at->name.c_str() : "")) {
                for (const rc::ConfigOptionEnumOption& c : e->options) {
                    if (ImGui::Selectable(c.name.c_str(), c.value == v) && c.value != v) changed = c.value;
                    if (c.value == v) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        } else if (const auto* t = std::get_if<rc::ConfigOptionString>(&o.variant)) {
            const std::string* now = std::get_if<std::string>(&value);
            char text[256];
            snprintf(text, sizeof(text), "%s", (now != nullptr ? *now : t->default_value).c_str());
            if (ImGui::InputText("##string", text, sizeof(text))) changed = std::string(text);
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        if (changed && in_file) {
            halberd::game_audio::set_hud_style(static_cast<int>(std::get<double>(*changed)) - 1);
        } else if (changed) {
            halberd::change_option(id, o.id, *changed);
        }
    }
}

// Mods, or the ROM hacks (`hacks`).
void page_mods(bool hacks) {
    std::vector<halberd::ModInfo> mods = halberd::mods_list();
    std::erase_if(mods, [&](const auto& m) { return m.patch != hacks; });
    const bool online = halberd::online::in_session();  // (the host's)
    if (hacks && mods.empty() && !online) hint("No ROM hacks yet: put a .bps file in the folder and restart.");
    std::stable_sort(mods.begin(), mods.end(), [](const auto& a, const auto& b) { return name_before(a.name, b.name); });
    const std::vector<std::string> order = halberd::mods_load_order();
    if (Rows rows{"##mods", 18.5f}) {  // (the longest name of an option, indented)
        for (size_t i = 0; i < mods.size(); i++) {
            const halberd::ModInfo& m = mods[i];
            ImGui::PushID(static_cast<int>(i));
            bool on = halberd::mod_enabled(m.id);
            std::string tag = hacks ? "" : m.version.empty() ? "" : "Version " + m.version;
            if (!m.authors.empty()) tag += (tag.empty() ? "By " : ", by ") + m.authors;
            const bool ordered = on && !m.live && !m.patch && order.size() > 1 && !online;
            const bool folds = m.usable && (ordered || (m.hack_folder.empty() && has_options(m.id)));
            const bool switches = m.usable && (!online || halberd::mod_switches_online(m.id));
            if (entry(m.name.c_str(), on, tag.empty() ? " " : tag.c_str(), switches, !m.live && !m.id.empty(), folds)) {
                halberd::change_mod(m.id, on);
            }
            const bool shown = folds && fold(m.id);
            problem_line(on && m.on_at_start ? "" : m.problem);
            if (on) problem_line(m.note);
            if (shown) {
                mod_option_rows(m.id, on);
                if (ordered) {  // (whose changes to the game come first)
                    const size_t at = static_cast<size_t>(std::find(order.begin(), order.end(), m.id) - order.begin());
                    sub_row("Load Order");
                    ImGui::BeginDisabled(at == 0);
                    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) halberd::mod_move(m.id, -1);
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(at + 1 >= order.size());
                    if (ImGui::ArrowButton("##down", ImGuiDir_Down)) halberd::mod_move(m.id, 1);
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%zu of %zu", at + 1, order.size());
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::Spacing();
    if (hacks) {
        if (mods.size() > 1) hint("One at a time.");
        if (ImGui::Button("ROM Hacks Folder")) open_folder(halberd::rom_hacks_folder());
    } else if (ImGui::Button("Mods Folder")) {
        open_folder(halberd::options().data_dir / "mods");
    }
}

// "Add a Code": a name and the codes, typed or pasted.
struct AddCode {
    char name[96] = "";
    char codes[8192] = "";
    std::string why;
};
AddCode g_add;

void add_code_popup() {
    const float f = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##addcode", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (std::string pasted; halberd::menu_take_clipboard(pasted)) {
        snprintf(g_add.codes, sizeof(g_add.codes), "%s", pasted.c_str());
    }
    ImGui::TextUnformatted("Name");
    ImGui::SetNextItemWidth(f * 22.0f);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();  // ready to type
    ImGui::InputText("##name", g_add.name, sizeof(g_add.name));
    ImGui::TextUnformatted("Code");
    ImGui::InputTextMultiline("##codes", g_add.codes, sizeof(g_add.codes), ImVec2(f * 22.0f, f * 6.5f));
    if (!g_add.why.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kStar);
        ImGui::PushTextWrapPos(f * 23.0f);
        ImGui::TextUnformatted(g_add.why.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    if (ImGui::Button("Paste")) g_clipboard_wanted.store(true);
    ImGui::SameLine();
    if (ImGui::Button("Add") && halberd::cheats_add(g_add.name, g_add.codes, g_add.why)) {
        g_add = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        g_add = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// What a cheat's ?s are: a power or a number.
void cheat_value_row(const halberd::CheatInfo& c, bool on, int depth) {
    sub_row(c.picks_power ? "Power" : "Value", on, depth);
    ImGui::BeginDisabled(!on);
    if (c.picks_power) {
        const std::vector<std::string>& names = halberd::power_names();
        if (ImGui::BeginCombo("##value", names[static_cast<size_t>(c.value)].c_str())) {
            for (int v = 0; v <= c.value_max; v++) {
                if (ImGui::Selectable(names[static_cast<size_t>(v)].c_str(), v == c.value)) halberd::change_cheat_value(c.id, v);
                if (v == c.value) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    } else if (int v = c.value; slider("##value", &v, 0, c.value_max)) {
        halberd::change_cheat_value(c.id, v);
    }
    ImGui::EndDisabled();
}

void page_cheats() {
    if (static const bool launcher = std::getenv("RL_SESSION") != nullptr; launcher) hint("No achievements while cheats are on.");
    std::vector<halberd::CheatInfo> cheats = halberd::cheats_list();
    // (Online: one added since the game started is not on the others' PCs yet.)
    for (halberd::CheatInfo& c : cheats) {
        if (c.problem.empty() && !halberd::online::session_cheat(c.id)) c.problem = "The others have it from Start Again on.";
    }
    const auto listed = [](const halberd::CheatInfo& c) { return c.group.empty() ? c.name : c.group; };
    std::stable_sort(cheats.begin(), cheats.end(), [&](const auto& a, const auto& b) { return name_before(listed(a), listed(b)); });
    if (Rows rows{"##cheats", 18.5f}) {
        std::string group;
        bool open = true;
        for (const halberd::CheatInfo& c : cheats) {
            if (c.group.empty()) {
                group.clear();
                open = true;
            } else if (c.group != group) {
                group = c.group;
                int all = 0, on = 0;
                for (const halberd::CheatInfo& o : cheats) all += o.group == group, on += o.group == group && o.enabled;
                ImGui::PushID(group.c_str());
                group_entry(group.c_str(), (std::to_string(on) + " of " + std::to_string(all) + " On").c_str());
                open = fold("cheats/" + group);
                ImGui::PopID();
            }
            if (!open) continue;
            ImGui::PushID(c.id.c_str());
            bool on = c.enabled;
            const char* const tag = c.changes_save ? "Changes Your Save" : c.uses_buttons ? "Uses Buttons" : " ";
            bool changed = false;
            const bool folds = c.group.empty() && c.needs_value && c.problem.empty();
            if (c.group.empty()) {
                changed = entry(c.name.c_str(), on, tag, c.problem.empty(), c.changes_code, folds);
            } else {
                sub_row(c.name.c_str(), on);
                ImGui::BeginDisabled(!c.problem.empty());
                changed = tick_box("##on", &on);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, on ? kMuted : kOff);
                ImGui::TextUnformatted(tag);
                ImGui::PopStyleColor();
                if (c.changes_code) restart_tag();
            }
            if (changed) halberd::change_cheat(c.id, on);
            const bool shown = folds ? fold("cheat/" + c.id) : on && c.needs_value;
            problem_line(c.problem);
            if (shown) cheat_value_row(c, on, c.group.empty() ? 1 : 2);
            ImGui::PopID();
        }
    }
    ImGui::Spacing();
    if (ImGui::Button("Add a Code")) ImGui::OpenPopup("##addcode");
    ImGui::SameLine();
    if (ImGui::Button("Cheats Folder")) open_folder(halberd::options().data_dir / "cheats");
    add_code_popup();
}

// Texture packs (asset_packs.cpp), the one that wins over the others first.
// The Japanese game's pictures, from the player's own ROM of it: a pack that
// comes with HALBERD.
void japanese_entry() {
    halberd::Settings& s = halberd::settings_for_menu();
    const std::pair<const char*, bool*> parts[] = {
        {"HUD Style 4", &s.japanese_hud}, {"Rice Ball Replaces Sandwich", &s.japanese_items}, {"Text", &s.japanese_text}, {"Title", &s.japanese_title}};
    const bool ready = halberd::japanese_ready();
    bool on = ready && std::any_of(std::begin(parts), std::end(parts), [](const auto& p) { return *p.second; });
    if (entry("Japanese Version", on, ready ? " " : "ROM Missing", ready, false, true)) {
        for (const auto& [name, part] : parts) *part = on;
    }
    const bool shown = fold("japanese");
    problem_line(halberd::japanese_problem());
    if (!shown) return;
    for (const auto& [name, part] : parts) {
        sub_row(name, on);
        ImGui::PushID(name);
        ImGui::BeginDisabled(!ready);
        tick_box("##on", part);
        ImGui::EndDisabled();
        if (part == &s.japanese_items && ready) restart_tag("Next Level");
        ImGui::PopID();
    }
    sub_row("Japanese ROM", true);
    if (ready) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Found");
    } else {
        ImGui::BeginDisabled(!halberd::japanese_can_choose());
        if (ImGui::Button("Choose...")) halberd::japanese_choose();
        ImGui::EndDisabled();
    }
}

void page_assets() {
    namespace ha = halberd::assets;
    const std::vector<ha::Pack> packs = ha::list();
    const auto on_count = static_cast<size_t>(std::count_if(packs.begin(), packs.end(), [](const auto& p) { return p.on; }));
    if (Rows rows{"##assets", 18.5f}) {
        ImGui::PushID("##japanese");
        japanese_entry();
        ImGui::PopID();
        for (size_t i = 0; i < packs.size(); i++) {
            const ha::Pack& p = packs[i];
            ImGui::PushID(p.name.c_str());
            bool on = p.on;
            if (entry(p.name.c_str(), on, " ")) ha::set_on(p.name, on);
            if (p.on && halberd::model_packs::any(p.name)) restart_tag("Models: Next Level");
            if (p.on) {
                problem_line(p.problem);
                if (on_count > 1) {
                    sub_row("Order");
                    ImGui::BeginDisabled(i == 0);
                    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) ha::swap(p.name, packs[i - 1].name);
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(i + 1 >= on_count);
                    if (ImGui::ArrowButton("##down", ImGuiDir_Down)) ha::swap(p.name, packs[i + 1].name);
                    ImGui::EndDisabled();
                }
            }
            ImGui::PopID();
        }
    }
    if (on_count > 1) hint("Where two packs change the same thing, the upper one is used.");
    ImGui::Spacing();
    if (ImGui::Button("Packs Folder")) open_folder(ha::folder());
    ImGui::SameLine();
    const int progress = ha::dump_progress();
    char label[48] = "Dump Assets###dump";
    if (progress >= 0) snprintf(label, sizeof(label), "Dumping: %d%%###dump", progress);
    ImGui::BeginDisabled(progress >= 0);
    if (ImGui::Button(label)) ha::dump();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Dump Folder")) open_folder(ha::dump_folder());
    if (const std::string result = ha::dump_result(); progress < 0 && !result.empty()) hint(result.c_str());
}

void apply_audio(const halberd::Settings& s) {
    halberd::audio_set_volume(static_cast<float>(s.volume / 100.0));
    halberd::game_audio::set_levels(static_cast<float>(s.music_volume / 100.0), static_cast<float>(s.effects_volume / 100.0));
}

void page_audio(halberd::Settings& s) {
    using halberd::game_audio::Sound;
    section("Volume");
    if (Rows rows{"##volume"}) {
        const auto level = [&](const char* label, const char* id, double& value) {
            float percent = static_cast<float>(value);
            row(label);
            if (slider(id, &percent, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
                value = std::round(percent);
                apply_audio(s);
            }
        };
        level("Master Volume", "##master", s.volume);
        level("Music", "##music", s.music_volume);
        level("Sound Effects", "##effects", s.effects_volume);
    }
    section("Output");
    if (Rows rows{"##output"}) {
        row("Output Device");
        static std::vector<std::string> devices;
        const char* const now = s.audio_device.empty() ? "System Default" : s.audio_device.c_str();
        if (ImGui::BeginCombo("##device", now)) {
            if (ImGui::IsWindowAppearing()) devices = halberd::audio_devices();
            const auto choice = [&](const char* label, const std::string& name) {
                const bool selected = s.audio_device == name;
                if (ImGui::Selectable(label, selected) && !selected) {
                    s.audio_device = name;
                    halberd::audio_set_device(name);
                }
                if (selected) ImGui::SetItemDefaultFocus();
            };
            choice("System Default", "");
            for (size_t i = 0; i < devices.size(); i++) {
                ImGui::PushID(int(i));
                choice(devices[i].c_str(), devices[i]);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        row("Sound Mode");
        const Sound sound = halberd::game_audio::sound();
        const bool shared = halberd::online::shared_game();
        ImGui::BeginDisabled(sound == Sound::Unknown || shared);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.0f, std::round(ImGui::GetFontSize() / 12.0f)));
        if (ImGui::RadioButton("Stereo", sound == Sound::Stereo)) halberd::game_audio::set_sound(Sound::Stereo), g_settings_changes.fetch_add(1);
        ImGui::SameLine();
        if (ImGui::RadioButton("Mono", sound == Sound::Mono)) halberd::game_audio::set_sound(Sound::Mono), g_settings_changes.fetch_add(1);
        ImGui::PopStyleVar();
        ImGui::EndDisabled();
        if (shared) note_row("Not while the game is shared online.");
    }
}

// ------------------------------------------------------------ buttons
//
// The Buttons table: a row per N64 control, its keys and its controller
// inputs. Choosing a cell waits for the input to bind (see "rebinding"
// above); right-click, Backspace or a controller's Y clears a cell.

const char* const kControlLabels[halberd::kControlCount] = {
    "A (Jump)", "B (Inhale)", "Z", "Start", "L", "R",
    "D-Pad \x01", "D-Pad \x02", "D-Pad \x03", "D-Pad \x04",
    "C \x01", "C \x02", "C \x03", "C \x04",
    "Stick \x01", "Stick \x02", "Stick \x03", "Stick \x04",
};

// Controller inputs by the names on the pad (SDL's are positions on an Xbox
// one).
std::string pad_label(const halberd::PadInput& in, halberd::PadStyle style) {
    using Kind = halberd::PadInput::Kind;
    using Style = halberd::PadStyle;
    const bool nintendo = style == Style::Switch;
    if (nintendo || style != Style::Xbox) {
        const char* name = nullptr;
        const bool ps3 = style == Style::PlayStation3, ps5 = style == Style::PlayStation5;
        if (in.kind == Kind::Button) {
            switch (in.index) {
                case SDL_CONTROLLER_BUTTON_A: name = nintendo ? "B" : "Cross"; break;
                case SDL_CONTROLLER_BUTTON_B: name = nintendo ? "A" : "Circle"; break;
                case SDL_CONTROLLER_BUTTON_X: name = nintendo ? "Y" : "Square"; break;
                case SDL_CONTROLLER_BUTTON_Y: name = nintendo ? "X" : "Triangle"; break;
                case SDL_CONTROLLER_BUTTON_BACK: name = nintendo ? "Minus" : ps3 ? "Select" : ps5 ? "Create" : "Share"; break;
                case SDL_CONTROLLER_BUTTON_GUIDE: name = nintendo ? "Home" : "PS"; break;
                case SDL_CONTROLLER_BUTTON_START: name = nintendo ? "Plus" : ps3 ? "Start" : "Options"; break;
                case SDL_CONTROLLER_BUTTON_LEFTSTICK: name = nintendo ? nullptr : "L3"; break;
                case SDL_CONTROLLER_BUTTON_RIGHTSTICK: name = nintendo ? nullptr : "R3"; break;
                case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: name = nintendo ? "L" : "L1"; break;
                case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: name = nintendo ? "R" : "R1"; break;
                case SDL_CONTROLLER_BUTTON_MISC1: name = nintendo ? "Capture" : "Mute"; break;
                default: break;
            }
        } else if (in.index == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
            name = nintendo ? "ZL" : "L2";
        } else if (in.index == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
            name = nintendo ? "ZR" : "R2";
        }
        if (name != nullptr) return name;
    }
    if (in.kind == Kind::Button) {
        switch (in.index) {
            case SDL_CONTROLLER_BUTTON_A: return "A";
            case SDL_CONTROLLER_BUTTON_B: return "B";
            case SDL_CONTROLLER_BUTTON_X: return "X";
            case SDL_CONTROLLER_BUTTON_Y: return "Y";
            case SDL_CONTROLLER_BUTTON_BACK: return "Back";
            case SDL_CONTROLLER_BUTTON_GUIDE: return "Guide";
            case SDL_CONTROLLER_BUTTON_START: return "Start";
            case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "Left Stick Click";
            case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "Right Stick Click";
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "LB";
            case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB";
            case SDL_CONTROLLER_BUTTON_DPAD_UP: return "D-Pad \x01";
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "D-Pad \x02";
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "D-Pad \x03";
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "D-Pad \x04";
            case SDL_CONTROLLER_BUTTON_MISC1: return "Share";
            case SDL_CONTROLLER_BUTTON_PADDLE1: return "Paddle 1";
            case SDL_CONTROLLER_BUTTON_PADDLE2: return "Paddle 2";
            case SDL_CONTROLLER_BUTTON_PADDLE3: return "Paddle 3";
            case SDL_CONTROLLER_BUTTON_PADDLE4: return "Paddle 4";
            case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "Touchpad";
            default: return "?";
        }
    }
    const bool plus = in.kind == Kind::AxisPositive;
    switch (in.index) {
        case SDL_CONTROLLER_AXIS_LEFTX: return plus ? "Left Stick \x04" : "Left Stick \x03";
        case SDL_CONTROLLER_AXIS_LEFTY: return plus ? "Left Stick \x02" : "Left Stick \x01";
        case SDL_CONTROLLER_AXIS_RIGHTX: return plus ? "Right Stick \x04" : "Right Stick \x03";
        case SDL_CONTROLLER_AXIS_RIGHTY: return plus ? "Right Stick \x02" : "Right Stick \x01";
        case SDL_CONTROLLER_AXIS_TRIGGERLEFT: return "LT";
        case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: return "RT";
        default: return "?";
    }
}

std::string key_label(int sc) {
    return SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
}

// A key or button as the Controls page shows it: its picture, or its name.
struct Shown {
    int icon = -1;
    std::string text;  // after the picture: what that leaves open
};

Shown shown_key(int sc) {
    // Two of a kind, and keys the pack has under their other sign.
    int as = sc;
    std::string text;
    if (sc >= SDL_SCANCODE_LCTRL && sc <= SDL_SCANCODE_RGUI) {
        const bool right = sc >= SDL_SCANCODE_RCTRL;
        as = right ? sc - (SDL_SCANCODE_RCTRL - SDL_SCANCODE_LCTRL) : sc;
        text = right ? "Right" : "Left";
    } else if (sc >= SDL_SCANCODE_KP_MULTIPLY && sc <= SDL_SCANCODE_KP_0) {
        if (sc >= SDL_SCANCODE_KP_1) as = sc - SDL_SCANCODE_KP_1 + SDL_SCANCODE_1;
        if (sc == SDL_SCANCODE_KP_MINUS) as = SDL_SCANCODE_MINUS;
        text = "Keypad";
    } else if (sc == SDL_SCANCODE_EQUALS) {
        text = "=";
    } else if (sc == SDL_SCANCODE_COMMA) {
        text = ",";
    } else if (sc == SDL_SCANCODE_PERIOD) {
        text = ".";
    } else if (sc == SDL_SCANCODE_SLASH) {
        text = "/";
    }
    const int icon = halberd::icons::find("k" + std::to_string(as));
    return {icon, icon < 0 ? key_label(sc) : text};
}

Shown shown_pad(const halberd::PadInput& in, halberd::PadStyle style) {
    using Kind = halberd::PadInput::Kind;
    using Style = halberd::PadStyle;
    const char* const letter = style == Style::Switch         ? "n"
                               : style == Style::PlayStation3 ? "3"
                               : style == Style::PlayStation4 ? "4"
                               : style == Style::PlayStation5 ? "5"
                                                              : "x";
    const std::string name = pad_label(in, style);
    std::string id = letter, text;
    if (in.kind == Kind::Button) {
        id += "b" + std::to_string(in.index);
        const bool small = in.index == SDL_CONTROLLER_BUTTON_BACK || in.index == SDL_CONTROLLER_BUTTON_START;
        if (small && style != Style::Switch && style != Style::Xbox) text = name;
    } else if (in.index == SDL_CONTROLLER_AXIS_TRIGGERLEFT || in.index == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
        id += in.index == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? "t0" : "t1";
    } else {
        id += in.index == SDL_CONTROLLER_AXIS_LEFTX || in.index == SDL_CONTROLLER_AXIS_LEFTY ? "s0" : "s1";
        text = name.substr(name.size() - 1);  // the arrow
    }
    const int icon = halberd::icons::find(id);
    return {icon, icon < 0 ? name : text};
}

template <typename T, typename Label>
std::string binding_text(const std::vector<T>& list, Label label) {
    std::string t;
    for (const T& v : list) {
        t += (t.empty() ? "" : ", ") + label(v);
    }
    return t;
}

struct Rebind {
    int player = 0;     // the tab shown
    int control = -1;   // the cell waiting: its control
    bool pad = false;   // and whether it is a controller's
    bool more = false;  // one more, beside what is there
    int wait = 0;       // its g_wait
    int serial = 0;
    std::string note;   // the footer's line after a binding moved or a key was refused
};
Rebind g_rebind;
constexpr int kMenuControl = halberd::kControlCount;  // the menu's own row, after the game's
constexpr size_t kMostBound = 4;                      // to one button

void stop_waiting() {
    g_rebind.control = -1;
    g_wait.store(0);
}

// Leaving the page or the menu.
void stop_rebinding() {
    stop_waiting();
    g_rebind.note.clear();
}

void start_waiting(int control, bool pad, bool more) {
    {
        std::lock_guard lock{g_caught_mutex};
        g_caught = Caught{};
    }
    g_rebind.control = control;
    g_rebind.pad = pad;
    g_rebind.more = more;
    g_wait_menu.store(control == kMenuControl);
    g_rebind.serial = (g_rebind.serial + 1) & 0xFFFFF;
    g_rebind.wait = g_rebind.serial * 4 + (pad ? kWaitPad : kWaitKey);
    g_rebind.note.clear();
    g_wait.store(g_rebind.wait);
}

std::string pad_text(const halberd::PlayerInput& player, int control) {
    const halberd::PadStyle style = halberd::input_pad_style(g_rebind.player);
    return binding_text(player.pad[control], [&](const halberd::PadInput& in) { return pad_label(in, style); });
}

void log_binding(const halberd::PlayerInput& player, int control, bool pad) {
    std::string t = pad ? pad_text(player, control) : binding_text(player.keys[control], key_label);
    for (char& ch : t) {
        if (is_arrow(ch)) ch = "^v<>"[ch - 1];
    }
    fprintf(stdout, "[halberd] menu: player %d's %s: %s = %s\n", g_rebind.player + 1, pad ? "controller" : "keyboard",
            halberd::control_name(static_cast<halberd::Control>(control)), t.empty() ? "(none)" : t.c_str());
    fflush(stdout);
}

// Binds `input` alone to `control`, taking it off the player's other
// controls; returns their names. `more`: beside what is there, and it stays
// where else it is (one key can press several buttons).
template <typename T>
std::string bind_input(std::array<std::vector<T>, halberd::kControlCount>& column, int control, const T& input, bool more) {
    std::string moved;
    std::lock_guard lock{halberd::bindings_mutex()};
    if (more) {
        std::vector<T>& list = column[control];
        if (std::find(list.begin(), list.end(), input) == list.end() && list.size() < kMostBound) list.push_back(input);
        return moved;
    }
    for (int c = 0; c < halberd::kControlCount; c++) {
        std::vector<T>& list = column[c];
        if (c != control && std::find(list.begin(), list.end(), input) != list.end()) {
            list.erase(std::remove(list.begin(), list.end(), input), list.end());
            moved += (moved.empty() ? "" : ", ") + std::string(kControlLabels[c]);
        }
    }
    column[control] = {input};
    return moved;
}

void clear_binding(halberd::PlayerInput& player, int control, bool pad) {
    {
        std::lock_guard lock{halberd::bindings_mutex()};
        if (pad) {
            player.pad[control].clear();
        } else {
            player.keys[control].clear();
        }
    }
    log_binding(player, control, pad);
}

// The menu's own key or controller button: taken from every player's
// controls, as the game never sees it. Never none: cleared, it is the default.
template <typename T>
std::string free_for_menu(halberd::Settings& s, std::array<std::vector<T>, halberd::kControlCount> halberd::PlayerInput::*column, const T& input) {
    std::string from;
    for (int p = 0; p < halberd::kPlayerCount; p++) {
        for (int c = 0; c < halberd::kControlCount; c++) {
            std::vector<T>& list = (s.players[p].*column)[c];
            if (std::erase(list, input) != 0) from += (from.empty() ? "" : ", ") + std::string(kControlLabels[c]) + " (Player " + std::to_string(p + 1) + ")";
        }
    }
    return from;
}
template <typename T>
void put_for_menu(std::vector<T>& list, const T& input, bool more) {
    if (!more) list.clear();
    if (std::find(list.begin(), list.end(), input) == list.end() && list.size() < kMostBound) list.push_back(input);
}
void menu_binding(halberd::Settings& s, const Caught& c) {
    std::string from;
    {
        std::lock_guard lock{halberd::bindings_mutex()};
        if (c.what == Caught::What::Clear) {
            if (g_rebind.pad) s.menu_pad = halberd::default_settings().menu_pad;
            else s.hotkey_menu = halberd::default_settings().hotkey_menu;
        } else if (c.what == Caught::What::Key) {
            from = free_for_menu(s, &halberd::PlayerInput::keys, c.scancode);
            put_for_menu(s.hotkey_menu, halberd::Hotkey{0, c.scancode, SDL_GetScancodeName(static_cast<SDL_Scancode>(c.scancode))}, g_rebind.more);
        } else if (c.what == Caught::What::Pad) {
            from = free_for_menu(s, &halberd::PlayerInput::pad, c.pad);
            put_for_menu(s.menu_pad, c.pad, g_rebind.more);
        }
    }
    g_rebind.note = from.empty() ? "" : "Moved from " + from;
}

// Each frame: the main thread's answer to the waiting cell.
void take_caught(halberd::Settings& s) {
    Caught c;
    {
        std::lock_guard lock{g_caught_mutex};
        c = g_caught;
        g_caught = Caught{};
    }
    const int control = g_rebind.control;
    if (c.what == Caught::What::Nothing || control < 0 || c.wait != g_rebind.wait) {
        return;
    }
    if (control == kMenuControl && c.what != Caught::What::Refused) {
        menu_binding(s, c);
        stop_waiting();
        return;
    }
    halberd::PlayerInput& player = s.players[g_rebind.player];
    std::string moved;
    switch (c.what) {
        case Caught::What::Refused: {
            const std::string name = key_label(c.scancode);
            g_rebind.note = name.empty() ? "That key can't be bound" : name + " is a hotkey";
            return;  // still waiting
        }
        case Caught::What::Clear: clear_binding(player, control, g_rebind.pad); break;
        case Caught::What::Key:
            moved = bind_input(player.keys, control, c.scancode, g_rebind.more);
            log_binding(player, control, false);
            break;
        case Caught::What::Pad:
            moved = bind_input(player.pad, control, c.pad, g_rebind.more);
            log_binding(player, control, true);
            break;
        default: break;
    }
    g_rebind.note = moved.empty() ? "" : "Moved from " + moved;
    stop_waiting();
}

// A cell: framed like the drop-down lists, with what is bound.
bool binding_cell(const char* id, const std::vector<Shown>& what, float width, float height, bool waiting) {
    ImGui::PushStyleColor(ImGuiCol_Button, waiting ? alpha(kPinkDeep, 0.75f) : kPlumMid);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, waiting ? alpha(kPinkDeep, 0.9f) : kPlumHigh);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, alpha(kPinkDeep, 0.75f));
    const bool pressed = ImGui::Button(id, ImVec2(width, height));
    ImGui::PopStyleColor(3);
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(a, ImVec2(b.x - pad.x * 0.5f, b.y), true);
    const float middle = (a.y + b.y) * 0.5f, top = middle - ImGui::GetFontSize() * 0.5f, size = (b.y - a.y) * 1.08f;
    float x = a.x + pad.x;
    if (what.empty()) rich_text(dl, ImVec2(x, top), "-", ImGui::GetColorU32(kMuted));
    for (size_t i = 0; i < what.size(); i++) {
        const Shown& s = what[i];
        if (i != 0) x += pad.x;
        if (s.icon >= 0) {
            halberd::icons::draw(dl, s.icon, ImVec2(x, middle), size);
            x += size + pad.x * 0.5f;
        }
        if (s.text.empty()) continue;
        rich_text(dl, ImVec2(x, top), s.text, ImGui::GetColorU32(waiting ? kStarLight : s.icon >= 0 ? kMuted : kCream));
        x += rich_width(s.text) + pad.x * 0.5f;
    }
    dl->PopClipRect();
    return pressed;
}

// The N64 controller's button, and what the picture leaves open.
void control_label(int control, float height) {
    struct Label {
        const char* icon;
        const char* text;
    };
    static constexpr const char* kTakeOut = "Take Out Ability";  // (to throw it, or a mouthful)
    static constexpr Label kLabels[halberd::kControlCount] = {
        {"n64_a", "Jump, Fly"}, {"n64_b", "Inhale, Attack"}, {"n64_z", "Run"}, {"n64_start", "Start, Pause"},
        {"n64_l", kTakeOut}, {"n64_r", kTakeOut},
        {"n64_dup", "Door, Climb"}, {"n64_ddown", "Duck, Swallow"}, {"n64_dleft", "Walk Left"}, {"n64_dright", "Walk Right"},
        {"n64_cup", kTakeOut}, {"n64_cdown", kTakeOut}, {"n64_cleft", kTakeOut}, {"n64_cright", kTakeOut},
        {"n64_stick", "Stick \x01"}, {"n64_stick", "Stick \x02"}, {"n64_stick", "Stick \x03"}, {"n64_stick", "Stick \x04"},
    };
    if (control == kMenuControl) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float size = height * 1.08f, half = height * 0.5f;
        ImGui::Dummy(ImVec2(size, height));
        draw_star(ImGui::GetWindowDrawList(), ImVec2(at.x + size * 0.5f, at.y + half), height * 0.3f, ImGui::GetColorU32(kStar));
        rich_text(ImGui::GetWindowDrawList(), ImVec2(at.x + size + ImGui::GetStyle().FramePadding.x * 0.7f, at.y + half - ImGui::GetFontSize() * 0.5f), "HALBERD Menu",
                  ImGui::GetColorU32(kCream));
        return;
    }
    Label l = kLabels[control];
    constexpr const char* kTweaks = "halberd_kirby_tweaks";  // (Z: mods/kirby-tweaks)
    if (control == 2 && halberd::included_mod_on(kTweaks) && halberd::mod_flag(kTweaks, "always_run", false)) l.text = "Walk";
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float middle = p.y + height * 0.5f, size = height * 1.08f;
    ImGui::Dummy(ImVec2(size, height));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    halberd::icons::draw(dl, halberd::icons::find(l.icon), ImVec2(p.x, middle), size);
    rich_text(dl, ImVec2(p.x + size + ImGui::GetStyle().FramePadding.x * 0.7f, middle - ImGui::GetFontSize() * 0.5f), l.text, ImGui::GetColorU32(kCream));
}

// The player's keys or controller buttons, in two columns.
void buttons_table(halberd::Settings& s, halberd::PlayerInput& player, bool pad) {
    bool cell_hovered = false;
    const float height = std::round(ImGui::GetFontSize() * 2.0f);
    const halberd::PadStyle style = halberd::input_pad_style(g_rebind.player);
    if (ImGui::BeginTable("##buttons", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX)) {
        for (const char* side : {"left", "right"}) {
            ImGui::PushID(side);
            ImGui::TableSetupColumn("n64", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 12.4f);
            ImGui::TableSetupColumn("bound", ImGuiTableColumnFlags_WidthStretch);
            ImGui::PopID();
        }
        constexpr int kHalf = (halberd::kControlCount + 1) / 2;
        for (int i = 0; i <= 2 * kHalf; i++) {
            const int c = i == 2 * kHalf ? kMenuControl : i / 2 + (i & 1) * kHalf;
            if (c > kMenuControl) break;
            if ((i & 1) == 0) ImGui::TableNextRow();
            ImGui::PushID(c);
            ImGui::TableSetColumnIndex((i & 1) * 2);
            control_label(c, height);
            ImGui::TableSetColumnIndex((i & 1) * 2 + 1);
            const bool waiting = g_rebind.control == c && g_rebind.pad == pad;
            std::vector<Shown> what;
            if (waiting) what.push_back({-1, pad ? "Press a button..." : "Press a key..."});
            else if (c == kMenuControl && pad) for (const halberd::PadInput& in : s.menu_pad) what.push_back(shown_pad(in, style));
            else if (c == kMenuControl) for (const halberd::Hotkey& hk : s.hotkey_menu) what.push_back(hk.mods == 0 ? shown_key(hk.scancode) : Shown{-1, hk.text});
            else if (pad) for (const halberd::PadInput& in : player.pad[c]) what.push_back(shown_pad(in, style));
            else for (const int key : player.keys[c]) what.push_back(shown_key(key));
            const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
            const bool more = !waiting && !what.empty() && what.size() < kMostBound;
            if (binding_cell("##bound", what, ImGui::GetContentRegionAvail().x - (more ? height + gap : 0.0f), height, waiting)) {
                start_waiting(c, pad, false);
            }
            cell_hovered |= ImGui::IsItemHovered();
            const bool clear = ImGui::IsItemClicked(ImGuiMouseButton_Right) ||
                               (ImGui::IsItemFocused() && !waiting &&
                                (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) ||
                                 ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)));
            if (clear) {
                stop_waiting();
                g_rebind.note.clear();
                if (c == kMenuControl) {
                    g_rebind.pad = pad;
                    Caught none;
                    none.what = Caught::What::Clear;
                    menu_binding(s, none);
                } else {
                    clear_binding(player, c, pad);
                }
            }
            if (more) {
                ImGui::SameLine(0.0f, gap);
                ImGui::PushStyleColor(ImGuiCol_Button, kPlumMid);
                if (ImGui::Button("+", ImVec2(height, height))) start_waiting(c, pad, true);
                ImGui::PopStyleColor();
                cell_hovered |= ImGui::IsItemHovered();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    // A click anywhere else ends the wait.
    if (g_rebind.control >= 0 && g_rebind.pad == pad && !cell_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        stop_waiting();
    }

    if (ImGui::Button("Reset to Defaults")) {
        stop_waiting();
        const halberd::PlayerInput& d = halberd::default_settings().players[g_rebind.player];
        {
            std::lock_guard lock{halberd::bindings_mutex()};
            if (pad) player.pad = d.pad, s.menu_pad = halberd::default_settings().menu_pad;
            else player.keys = d.keys, s.hotkey_menu = halberd::default_settings().hotkey_menu;
        }
        g_rebind.note.clear();
        fprintf(stdout, "[halberd] menu: player %d's %s bindings reset to the defaults\n", g_rebind.player + 1, pad ? "controller" : "keyboard");
        fflush(stdout);
    }
}

// The footer's line while a cell waits, or after a binding moved.
std::string rebind_hint() {
    if (!g_rebind.note.empty()) {
        return g_rebind.note;
    }
    if (g_rebind.control < 0) {
        return "";
    }
    if (g_rebind.control == kMenuControl) return "Click anywhere else to cancel";
    const auto& list = halberd::settings().menu_pad;
    const std::string back = list.empty() ? "Esc" : pad_label(list[0], halberd::input_pad_style(g_rebind.player));
    return g_rebind.pad ? back + " cancels \xc2\xb7 Backspace clears" : "Esc cancels \xc2\xb7 Backspace clears";
}

// Keyboard and Controller, a switch each: one, both or neither.
void device_switches(halberd::PlayerInput& player) {
    using halberd::Device;
    bool keyboard = player.keyboard(), controller = player.controller();
    if (g_focus_first) {
        g_focus_first = false;
        g_focus_now = true;
    }
    const float half = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x * 0.5f;
    bool changed = tick_box("Keyboard", &keyboard);
    focus_if_first();
    ImGui::SameLine();
    ImGui::SetCursorPosX(half);
    changed = tick_box("Controller", &controller) || changed;
    if (!changed) return;
    stop_rebinding();
    player.device = keyboard && controller ? Device::Both : keyboard ? Device::Keyboard : controller ? Device::Controller : Device::Off;
    halberd::input_reassign_ports();
}

// Other keyboard players with a key of this one's: both would move.
std::string same_keys(const halberd::Settings& s, int player) {
    std::string who;
    for (int p = 0; p < halberd::kPlayerCount; p++) {
        if (p == player || !s.players[p].keyboard()) continue;
        bool same = false;
        for (const std::vector<int>& mine : s.players[player].keys) {
            for (const int key : mine) {
                for (const std::vector<int>& theirs : s.players[p].keys) {
                    same = same || std::find(theirs.begin(), theirs.end(), key) != theirs.end();
                }
            }
        }
        if (same) who += (who.empty() ? "Player " : ", Player ") + std::to_string(p + 1);
    }
    return who;
}

// Which controller is the player's: the next free one, or a certain one
// (which another player who had picked it lets go).
void gamepad_combo(halberd::Settings& s, halberd::PlayerInput& player) {
    const std::vector<halberd::GamepadInfo> pads = halberd::input_gamepads();
    const auto mine = std::find_if(pads.begin(), pads.end(), [](const auto& p) { return p.port == g_rebind.player; });
    const bool picked = !player.gamepad.empty();
    std::string now = picked ? halberd::input_gamepad_name(player.gamepad) : "Auto";
    if (mine == pads.end()) {
        now += " (Not Connected)";
    } else if (!picked) {
        now += " (" + mine->name + ")";
    }
    if (!ImGui::BeginCombo("##gamepad", now.c_str())) return;
    auto item = [&](const std::string& key, const std::string& name, bool selected) {
        ImGui::PushID(key.c_str());
        if (ImGui::Selectable(name.c_str(), selected) && !selected) {
            for (halberd::PlayerInput& other : s.players) {
                if (!key.empty() && other.gamepad == key) other.gamepad.clear();
            }
            player.gamepad = key;
            halberd::input_reassign_ports();
        }
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    };
    item("", "Auto", !picked);
    for (const halberd::GamepadInfo& p : pads) {
        std::string name = p.name;
        if (p.port >= 0 && p.port != g_rebind.player) name += " (Player " + std::to_string(p.port + 1) + ")";
        item(p.key, name, picked && p.port == g_rebind.player);
    }
    if (picked && mine == pads.end()) item(player.gamepad, now, true);
    ImGui::EndCombo();
}

// Tabs within a page, of one width: which is open (-1: none in this frame).
int sub_tabs(const char* id, const char* const* names, int count) {
    int open = -1;
    if (!ImGui::BeginTabBar(id, ImGuiTabBarFlags_FittingPolicyShrink)) return open;
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float width = std::floor((ImGui::GetContentRegionAvail().x - gap * static_cast<float>(count - 1)) / static_cast<float>(count));
    for (int i = 0; i < count; i++) {
        ImGui::SetNextItemWidth(width);
        // (The text of a tab starts at its left: spaces bring it to the middle.)
        std::string name = names[i];
        const float over = (width - ImGui::CalcTextSize(name.c_str()).x) * 0.5f - ImGui::GetStyle().FramePadding.x;
        name.insert(0, static_cast<size_t>(std::max(0.0f, over / ImGui::CalcTextSize(" ").x)), ' ');
        name += "###" + std::to_string(i);
        if (!ImGui::BeginTabItem(name.c_str())) continue;
        open = i;
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    return open;
}

void page_add_ons() {
    static const char* const kNames[] = {"Asset Packs", "Cheats", "Mods", "ROM Hacks"};
    static int shown = 0;
    if (const int open = sub_tabs("##addons", kNames, 4); open >= 0) shown = open;
    ImGui::PushID(shown);
    // (Cheats and mods the host changes for everyone: change_mod.)
    const bool online = shown == 3 && halberd::online::in_session();
    if (online) hint("ROM hacks are off while you play online.");
    ImGui::BeginDisabled(online);
    switch (shown) {
        case 0: page_assets(); break;
        case 1: page_cheats(); break;
        default: page_mods(shown == 3); break;
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}

void page_controls(halberd::Settings& s) {
    static const char* const kPlayers[halberd::kPlayerCount] = {"Player 1", "Player 2", "Player 3", "Player 4"};
    if (const int p = sub_tabs("##players", kPlayers, halberd::kPlayerCount); p >= 0 && g_rebind.player != p) {
        stop_rebinding();
        g_rebind.player = p;
    }
    halberd::PlayerInput& player = s.players[g_rebind.player];
    ImGui::PushID(g_rebind.player);
    device_switches(player);
    const bool both = player.device == halberd::Device::Both;
    if (player.keyboard()) {
        ImGui::PushID("keyboard");
        section(both ? "Keyboard" : "Buttons");
        if (const std::string who = same_keys(s, g_rebind.player); !who.empty()) hint(("Shares keys with " + who + ".").c_str());
        buttons_table(s, player, false);
        ImGui::PopID();
    }
    if (both) section("Controller");
    if (!player.controller()) {
    } else if (Rows rows{"##input"}) {
        row("Gamepad");
        gamepad_combo(s, player);
        static const char* const kStick[] = {"Left Stick", "Right Stick", "None"};
        row("N64 Stick");
        enum_combo("##stick", player.stick, kStick, 3);
        float rumble = static_cast<float>(player.rumble);
        row("Rumble");
        if (slider("##rumble", &rumble, 0.0f, 100.0f, "%.0f%%")) {
            player.rumble = std::round(rumble);
        }
        float dz = static_cast<float>(player.deadzone);
        row("Stick Deadzone");
        if (slider("##deadzone", &dz, 0.0f, 0.5f, "%.2f")) {
            player.deadzone = std::round(dz * 100.0f) / 100.0f;
        }
    }
    if (player.controller()) {
        ImGui::PushID("controller");
        if (!both) section("Buttons");
        buttons_table(s, player, true);
        ImGui::PopID();
    }
    ImGui::PopID();
}

// The licences of what HALBERD is made of, next to the program.
std::filesystem::path licences_folder() {
    const std::filesystem::path exe = halberd::executable_dir();
    std::error_code ec;
    for (const std::filesystem::path& d : {exe / "licenses", exe / ".." / ".." / ".." / "licenses",
                                           exe / ".." / "share" / "doc" / "halberd-recomp" / "licenses"}) {
        if (std::filesystem::is_directory(d, ec)) return d;
    }
    return {};
}

void reset_settings(halberd::Settings& s) {
    std::lock_guard lock{halberd::bindings_mutex()};
    const halberd::Settings now = s;
    s = halberd::default_settings();
    // Mods and cheats keep their switches, and what mods.cpp copies from them.
    s.mods = now.mods;
    s.cheats = now.cheats;
    s.cheat_values = now.cheat_values;
    s.hotkey_fullscreen = now.hotkey_fullscreen;
    s.hotkey_quit = now.hotkey_quit;
    s.hotkey_menu = now.hotkey_menu;
    if (s.fullscreen != now.fullscreen) g_fullscreen_request.store(s.fullscreen ? 1 : 0);
}

// Who is in the room, each PC's players together.
void people_rows(const halberd::online::View& v) {
    using halberd::online::Person;
    const bool own = v.share != halberd::online::Share::Screen;
    const int most = own ? halberd::online::kSeats : halberd::online::kPeople;
    std::vector<int> seats;
    for (int pc = 0; pc < static_cast<int>(v.people.size()); pc++) {
        for (int pad = 0; pad < halberd::online::kPeople; pad++) {
            for (int p = 0; p < static_cast<int>(v.people.size()); p++) {
                if (v.people[p].here && v.people[p].pc == pc && v.people[p].pad == pad) seats.push_back(p);
            }
        }
    }
    section(("Players (" + std::to_string(seats.size()) + " / " + std::to_string(most) + ")").c_str());
    if (Rows rows{"##people"}) {
        for (size_t i = 0; i < seats.size(); i++) {
            const Person& who = v.people[seats[i]];
            row(("Player " + std::to_string(i + 1)).c_str());
            ImGui::AlignTextToFramePadding();
            std::string text = who.name;
            if (who.pad == 0) {
                if (who.pc == 0) text += " (Host)";
                else if (who.pc == v.me) text += " (You)";
                if (v.place == halberd::online::Place::Playing && own) {
                    if (const std::string where = halberd::visitors::where(who.pc); !where.empty()) text += "   " + where;
                }
                if (who.pc != 0) text += "   " + std::to_string(who.ping) + " ms";
            }
            ImGui::TextUnformatted(text.c_str());
            if (!who.color_name.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("  %s", who.color_name.c_str());
            }
        }
        for (const std::string& name : v.want_in) {
            row("Joining");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(name.c_str());
            restart_tag("Start Again");
        }
    }
}

constexpr const char* kHud[] = {"Own (Up to 16 Players)", "Shared (Up to 4 Players)"};
constexpr const char* kBounds[] = {"Room", "Stage", "Planet", "Free Roam"};
constexpr const char* kBoundsMeans[] = {
    "Everyone can roam the room. Entering the next one brings everyone.",
    "Everyone can roam the stage. Finishing it brings everyone.",
    "Everyone can roam to any stage on the planet the host is on.",
    "Everyone can go anywhere.",
};
static_assert(std::size(kBounds) + 1 == halberd::online::kShares && std::size(kBounds) == std::size(kBoundsMeans));

constexpr const char* kCamera = "Camera";  // (a shared HUD's)
constexpr const char* kCameraMeans = "Everyone stays in the host's camera bounds, as in local co-op.";

void bounds_line(int bounds, bool on) {  // under Player Bounds: what the pick does
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::PushStyleColor(ImGuiCol_Text, on ? kMuted : kOff);
    ImGui::TextWrapped("%s", bounds < 0 ? kCameraMeans : kBoundsMeans[bounds]);
    ImGui::PopStyleColor();
}

halberd::online::Share share_of(const halberd::Settings& s) {
    if (s.online_hud == halberd::Settings::Hud::Shared) return halberd::online::Share::Screen;
    return static_cast<halberd::online::Share>(static_cast<int>(s.online_bounds) + 1);
}

// The room code is hidden (it holds the host's address) until the eye is pressed.
bool g_code_shown = false;
bool eye_button(const char* id) {
    const float size = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size), ImGuiButtonFlags_EnableNav);
    if (pressed) g_code_shown = !g_code_shown;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 mid(p.x + size * 0.5f, p.y + size * 0.5f);
    const ImU32 color = ImGui::GetColorU32(ImGui::IsItemHovered() || ImGui::IsItemFocused() ? kPinkLight : kPink);
    const float w = size * 0.42f, h = size * 0.30f, thick = std::max(1.5f, size * 0.075f);
    dl->PathLineTo({mid.x - w, mid.y});
    dl->PathBezierQuadraticCurveTo({mid.x, mid.y - h * 2.0f}, {mid.x + w, mid.y});
    dl->PathBezierQuadraticCurveTo({mid.x, mid.y + h * 2.0f}, {mid.x - w, mid.y});
    dl->PathStroke(color, ImDrawFlags_Closed, thick);
    dl->AddCircleFilled(mid, size * 0.13f, color);
    if (!g_code_shown) {  // (crossed out: hidden)
        const ImVec2 a(mid.x - w * 0.8f, mid.y + w * 0.8f), b(mid.x + w * 0.8f, mid.y - w * 0.8f);
        dl->AddLine(a, b, ImGui::GetColorU32(kPlum), thick * 3.0f);
        dl->AddLine(a, b, color, thick);
    }
    ImGui::SetItemTooltip("%s", g_code_shown ? "Hide" : "Show");
    return pressed;
}

// A code to give to others: hidden, until the eye is picked.
void code_line(const std::string& code, const char* eye) {
    ImGui::AlignTextToFramePadding();
    std::string shown = code;
    if (!g_code_shown) std::replace_if(shown.begin(), shown.end(), [](char c) { return c != '-'; }, '*');
    ImGui::TextUnformatted(shown.c_str());
    ImGui::SameLine();
    eye_button(eye);
    ImGui::SameLine();
    if (ImGui::Button("Copy")) {
        std::lock_guard lock{g_clipboard_mutex};
        g_to_clipboard = code;
    }
}

void page_online(halberd::Settings& s) {
    namespace online = halberd::online;
    using online::Place;
    const online::View v = online::view();
    if (static uint32_t seen = 0; v.place == Place::Room && std::exchange(seen, halberd::mods_changes()) != halberd::mods_changes()) online::set_colors();
    static char code[24] = "";
    if (v.place == Place::None || v.place == Place::Joining || v.place == Place::Opening) {
        const bool busy = v.place != Place::None;
        hint("(Experimental) Local + Online Co-Op Supported. Everyone needs the same version of HALBERD.");
        if (std::string pasted; halberd::menu_take_clipboard(pasted)) {
            pasted.erase(std::remove_if(pasted.begin(), pasted.end(), [](unsigned char c) { return std::isspace(c) != 0; }), pasted.end());
            snprintf(code, sizeof(code), "%s", pasted.c_str());
        }
        ImGui::BeginDisabled(busy);
        if (Rows rows{"##online"}) {
            row("Name");
            char name[17];
            snprintf(name, sizeof(name), "%s", s.online_name.c_str());
            if (ImGui::InputTextWithHint("##name", "Kirby", name, sizeof(name))) s.online_name = name;
            row("Players on This PC");
            slider("##players", &s.online_players, 1, 4, "%d", ImGuiSliderFlags_AlwaysClamp);
            row("Room Code");
            const float paste = ImGui::CalcTextSize("Paste").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f + ImGui::GetFrameHeight();
            ImGui::SetNextItemWidth(-paste);
            ImGui::InputTextWithHint("##code", "XXXX-XXXX-XXXX", code, sizeof(code), ImGuiInputTextFlags_CharsUppercase | (g_code_shown ? 0 : ImGuiInputTextFlags_Password));
            ImGui::SameLine();
            eye_button("##showcode");
            ImGui::SameLine();
            if (ImGui::Button("Paste")) g_clipboard_wanted.store(true);
            problem_line(v.problem);
        }
        ImGui::Spacing();
        if (ImGui::Button("Host a Room")) online::host_room(s.online_name, s.online_players, share_of(s));
        ImGui::SameLine();
        ImGui::BeginDisabled(code[0] == '\0');
        if (ImGui::Button("Join")) online::join_room(code, s.online_name, s.online_players);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (busy) {
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) online::leave();
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", v.place == Place::Opening ? "Opening the room..." : v.waits ? "They are playing. Waiting for the host's Start Again..." : "Joining...");
        }
        if (!v.own_code.empty()) {
            hint("No answer yet. Check the room code, or send the host your guest code to be let in.");
            if (Rows rows{"##guest"}) {
                row("Guest Code");
                code_line(v.own_code, "##showown");
            }
        }
        return;
    }
    if (v.host && (v.place == Place::Room || v.place == Place::Playing)) {
        if (Rows rows{"##room"}) {
            row("Room Code");
            code_line(v.code, "##showcode");
            row("Guest Code");
            static char guest[24] = "";
            static std::string wrong;
            if (std::string pasted; halberd::menu_take_clipboard(pasted)) {
                pasted.erase(std::remove_if(pasted.begin(), pasted.end(), [](unsigned char c) { return std::isspace(c) != 0; }), pasted.end());
                snprintf(guest, sizeof(guest), "%s", pasted.c_str());
                wrong.clear();
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            ImGui::SetNextItemWidth(-(ImGui::CalcTextSize("Paste").x + ImGui::CalcTextSize("Let In").x + style.FramePadding.x * 4.0f + style.ItemSpacing.x * 2.0f));
            if (ImGui::InputTextWithHint("##guest", "XXXX-XXXX-XXXX", guest, sizeof(guest), ImGuiInputTextFlags_CharsUppercase | (g_code_shown ? 0 : ImGuiInputTextFlags_Password))) wrong.clear();
            ImGui::SetItemTooltip("%s", "For a player who gets no answer: the code on their screen.");
            ImGui::SameLine();
            if (ImGui::Button("Paste")) g_clipboard_wanted.store(true);
            ImGui::SameLine();
            ImGui::BeginDisabled(guest[0] == '\0');
            if (ImGui::Button("Let In")) {
                if (online::let_in(guest)) guest[0] = '\0', wrong.clear();
                else wrong = "That is not a guest code for this room.";
            }
            ImGui::EndDisabled();
            problem_line(wrong);
        }
    }
    people_rows(v);
    const bool playing = v.place == Place::Playing;
    if (v.host && (v.place == Place::Room || playing)) {  // (while playing they change for everyone at once)
        section("Settings");
        if (Rows rows{"##onlinesettings"}) {
            row("HUD");
            ImGui::BeginDisabled(playing || !online::may_share(online::Share::Screen));  // (more are in than it has places)
            if (enum_combo("##hud", s.online_hud, kHud, 2)) online::set_share(share_of(s));
            ImGui::EndDisabled();
            const bool own = playing ? v.share != online::Share::Screen : s.online_hud == halberd::Settings::Hud::Own;
            sub_row("Player Bounds", own);
            ImGui::BeginDisabled(!own);
            if (int camera = 0; !own) enum_combo("##camera", camera, &kCamera, 1);
            else if (enum_combo("##bounds", s.online_bounds, kBounds, 4)) online::set_share(share_of(s));
            ImGui::EndDisabled();
            bounds_line(own ? static_cast<int>(s.online_bounds) : -1, own);
            row("Friendly Fire");  // (Co-Op's own option)
            bool fire = halberd::mod_flag("halberd_co_op", "friendly_fire", false);
            if (tick_box("##friendlyfire", &fire)) {
                halberd::change_option("halberd_co_op", "friendly_fire", fire);
            }
            const auto choice = [](const char* name, const char* id, uint32_t otherwise, const char* const* items, int count) {
                row(name);
                int pick = static_cast<int>(halberd::mod_choice("halberd_co_op", id, otherwise));
                if (enum_combo((std::string("##") + id).c_str(), pick, items, count)) {
                    halberd::change_option("halberd_co_op", id, static_cast<uint32_t>(pick));
                }
            };
            static const char* const kDamage[] = {"Nothing", "1 Health", "Instakill"};
            static const char* const kSteals[] = {"Nothing", "Health", "Ability", "Health + Ability"};
            choice("Swallowing Kirby Damage", "swallow_damage", 1, kDamage, 3);
            choice("Swallowing Kirby Steals", "swallow_steals", 3, kSteals, 4);
        }
    }
    const bool one_game = v.share == online::Share::Screen;
    if ((v.place == Place::Room || playing) && !v.host) {
        section("Settings");  // (the host's)
        if (Rows rows{"##hostsettings"}) {
            row("HUD");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(one_game ? "Shared" : "Own");
            const int bounds = static_cast<int>(v.share) - 1;  // (-1: the camera)
            sub_row("Player Bounds");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(bounds < 0 ? kCamera : kBounds[bounds]);
            bounds_line(bounds, true);
        }
    }
    if (!v.note.empty()) hint(v.note.c_str());
    ImGui::Spacing();
    ImGui::BeginDisabled(v.place == Place::Starting && v.host);  // (a guest can give up)
    if (v.host) {
        ImGui::BeginDisabled(v.pcs < 2 && v.want_in.empty());
        const bool due = playing && restart_needed(s);
        if (due) {
            ImGui::PushStyleColor(ImGuiCol_Button, kStar);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kStarLight);
            ImGui::PushStyleColor(ImGuiCol_Text, kPlum);
        }
        if (ImGui::Button(playing ? "Start Again" : "Start")) {
            save_if_changed();
            online::start();
        }
        if (due) ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    if (ImGui::Button(v.host ? "Close Room" : "Leave")) {
        save_if_changed();  // (HALBERD may start again)
        online::leave();
    }
    ImGui::EndDisabled();
    if (v.place == Place::Starting) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Starting...");
    }
}

void page_general(halberd::Settings& s) {
    section("Menu");
    if (Rows rows{"##menu"}) {
        row("Menu Opacity");
        slider("##menuopacity", &s.menu_opacity, 25, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        row("Menu Pauses Game");
        tick_box("##menupauses", &s.menu_pauses_game);
        // (Once it is let go: the slider would move under the mouse.)
        const auto size = [](const char* id, int& value, int& held) {
            if (held == 0) held = value;
            slider(id, &held, 50, 150, "%d%%", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemActive()) return;
            if (ImGui::IsItemDeactivatedAfterEdit()) value = held;
            held = 0;
        };
        static int scale = 0, window = 0;
        row("Menu Scale");
        size("##menuscale", s.menu_scale, scale);
        row("Menu Window Size");
        size("##menuwindow", s.menu_window_scale, window);
    }
    section("HALBERD");
    const std::filesystem::path data = halberd::options().data_dir;
    if (Rows rows{"##about"}) {
        row("Version");
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(halberd::kVersion);
        std::string why;
        const bool can = halberd::portable_can_switch(why);
        bool portable = halberd::portable_wanted();
        row("Portable Mode", true);
        ImGui::BeginDisabled(!can);
        if (tick_box("##portable", &portable)) {
            g_portable_problem.clear();
            halberd::portable_request(portable, g_portable_problem);
        }
        ImGui::EndDisabled();
        if (!can) note_row(why);
        problem_line(g_portable_problem);
        row("Data Folder");
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", data.string().c_str());
    }
    ImGui::Spacing();
    open_file_button("Open Crash Report", data / "crash-report.txt");
    ImGui::SameLine();
    open_file_button("Open Log", data / "halberd.log");
    ImGui::SameLine();
    if (ImGui::Button("Open the Data Folder")) open_folder(data);
    if (static const std::filesystem::path licences = licences_folder(); !licences.empty()) {
        if (ImGui::Button("Licenses")) open_folder(licences);
        ImGui::SameLine();
    }
    if (ImGui::Button("Reset All Settings")) ImGui::OpenPopup("##reset");
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##reset", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Reset every setting? Mods, cheats and saves stay.");
        ImGui::Spacing();
        if (ImGui::Button("Reset")) {
            reset_settings(s);
            halberd::mod_options_changed();
            apply_audio(s);
            halberd::audio_set_device(s.audio_device);
            halberd::input_reassign_ports();
            mark(halberd::kMenuChangeGraphics | halberd::kMenuChangeMsaa | halberd::kMenuChangeVsync);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ------------------------------------------------------------ fps

// Pictures presented per second (this is called once per presented frame),
// measured over half a second.
struct FpsCounter {
    std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
    int presented = 0;
    int shown = 0;
};
FpsCounter g_fps;

void count_presented_frame(std::chrono::steady_clock::time_point now) {
    g_fps.presented++;
    const float elapsed = std::chrono::duration<float>(now - g_fps.since).count();
    if (elapsed >= 0.5f) {
        g_fps.shown = static_cast<int>(std::lround(g_fps.presented / elapsed));
        g_fps.presented = 0;
        g_fps.since = now;
    }
}

void draw_fps(float font) {
    char main_text[32];
    snprintf(main_text, sizeof(main_text), "%d FPS", g_fps.shown);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float big = font * 0.9f;
    ImFont* f = ImGui::GetFont();
    const ImVec2 a = f->CalcTextSizeA(big, FLT_MAX, 0.0f, main_text);
    const float pad = font * 0.3f;
    const ImVec2 p0(font * 0.5f, font * 0.5f);
    const ImVec2 p1(p0.x + pad * 2.0f + a.x, p0.y + pad * 2.0f + a.y);
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(alpha(kPlum, 0.75f)), font * 0.3f);
    dl->AddText(f, big, ImVec2(p0.x + pad, p0.y + pad), ImGui::GetColorU32(kStarLight), main_text);
}

// Online: who the game waits for.
void draw_waiting(float font, const std::string& name) {
    const std::string text = "Waiting for " + name + "...";
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0.0f, text.c_str());
    const float pad = font * 0.4f;
    const ImVec2 at((ImGui::GetIO().DisplaySize.x - size.x) * 0.5f, font * 1.2f);
    dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + size.x + pad, at.y + size.y + pad),
                      ImGui::GetColorU32(alpha(kPlum, 0.85f)), font * 0.3f);
    dl->AddText(ImGui::GetFont(), font, at, ImGui::GetColorU32(kStarLight), text.c_str());
}

// ------------------------------------------------------------ frame

struct FrameState {
    bool was_open = false;
    halberd::Settings before;  // as saved last
    halberd::Settings seen;    // the last frame's, and since when they are so
    std::chrono::steady_clock::time_point seen_since;
    int tab = 0;
    int requested_tab = -1;
    float applied_scale = -1.0f;
    // Where the page was left: put back in the first frames it is open again.
    bool opened = false;
    int restore = 0;
    float scroll = 0.0f;
    ImGuiID selected = 0;
    ImRect selected_rect;
    bool cursor = false;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
FrameState g_frame;

constexpr int kTabCount = 6;

std::atomic<bool> g_save_soon{false};

void save_if_changed() {
    std::string why;
    if (halberd::online::in_session() && !hosting()) {  // (these are the host's here)
        const halberd::Settings& now = halberd::settings();
        g_frame.before.mods = now.mods;
        g_frame.before.cheats = now.cheats;
        g_frame.before.cheat_values = now.cheat_values;
        g_frame.before.infinite_flight = now.infinite_flight;
    }
    if (!halberd::save_settings_changes(halberd::options().settings_path, g_frame.before, halberd::settings(), why)) {
        fprintf(stderr, "[halberd] menu: could not save settings: %s\n", why.c_str());
        return;  // (tried again with the next change)
    }
    g_frame.before = halberd::settings();
}

// Each frame of the open menu: a change is saved once it is made, however
// HALBERD is closed after it. A slider still held waits until it rests.
void save_changes(std::chrono::steady_clock::time_point now) {
    static bool unsaved = false;
    if (g_frame.seen != halberd::settings()) {
        g_frame.seen = halberd::settings();
        g_frame.seen_since = now;
        unsaved = true;
    }
    if (unsaved && (!ImGui::IsAnyItemActive() || now - g_frame.seen_since > std::chrono::milliseconds(500))) {
        unsaved = false;
        save_if_changed();
    }
}

// Settings that take effect at the next start differ from those it started with.
bool restart_needed(const halberd::Settings& s) {
    static const halberd::Settings started = halberd::settings();  // first asked before any change
    if (s.api != started.api || s.display_buffering != started.display_buffering ||
        s.color_format != started.color_format || s.connected_ports != started.connected_ports) {
        return true;
    }
    if (halberd::portable_wanted() != halberd::portable_now()) return true;
    for (const halberd::CheatInfo& c : halberd::cheats_list()) {
        if (c.changes_code && c.enabled != c.enabled_at_start) return true;
    }
    for (const halberd::ModInfo& m : halberd::mods_list()) {
        if (!m.live && !m.id.empty() && halberd::mod_enabled(m.id) != m.on_at_start) return true;
    }
    return false;
}

} // namespace

void halberd::menu_save_soon() {
    g_save_soon.store(true);
}

bool halberd::menu_open() {
    return g_open.load();
}

// Held here nothing of the game runs, its sound included (its threads take
// turns), while the last picture is shown again and again with the menu over
// it (update_screen in rt64_context.cpp).
// A changed setting is only seen in a new picture, so the game goes on for
// kChangeUpdates after each change.
void halberd::menu_hold_game() {
    if (online::shared_game()) return;  // (the others would wait too)
    constexpr int kChangeUpdates = 4;
    static int go_on = 0;
    static uint32_t seen = 0;
    auto changed = [] {
        const uint32_t now = g_settings_changes.load();
        if (now == seen) return false;
        seen = now;
        go_on = kChangeUpdates;
        return true;
    };
    changed();
    if (go_on > 0) {
        go_on--;
        return;
    }
    while (g_open.load() && settings().menu_pauses_game && !quit_requested() && !changed()) {
        g_holding.store(true);
        visitors::still_here();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    g_holding.store(false);
}

bool halberd::menu_holds_game() {
    return g_holding.load();
}

void halberd::menu_set_open(bool open) {
    if (g_open.exchange(open) != open) {
        fprintf(stdout, "[halberd] menu %s\n", open ? "opened" : "closed");
        fflush(stdout);
    }
}

bool halberd::menu_handle_event(const SDL_Event& event) {
    const bool open = g_open.load();
    float axis_before = 0.0f;
    float axis_now = 0.0f;
    if (event.type == SDL_CONTROLLERAXISMOTION) {
        float& last = g_axis_last[{event.caxis.which, event.caxis.axis}];
        axis_before = last;
        axis_now = static_cast<float>(event.caxis.value) / 32767.0f;
        last = axis_now;
    }
    // A press a binding waits for is the binding's alone (Escape and Back
    // cancel the wait instead of closing the menu).
    if (open && catch_for_binding(event, axis_before, axis_now)) {
        return true;
    }
    switch (event.type) {
        // With a drop-down list open, the toggle closes only the list
        // (ImGui gets the key below).
        case SDL_KEYDOWN:
            if (!event.key.repeat && !(open && g_popup_open.load()) &&
                is_menu_key(event.key.keysym.scancode, event.key.keysym.mod)) {
                menu_set_open(!open);
                return true;
            }
            break;
        case SDL_CONTROLLERBUTTONDOWN:
            if (is_menu_pad(pad_button(event.cbutton.button)) && !(open && g_popup_open.load())) {
                menu_set_open(!open);
                return true;
            }
            break;
        case SDL_CONTROLLERAXISMOTION:
            if (PadInput in; pushed(event, axis_before, axis_now, in) && is_menu_pad(in) && !(open && g_popup_open.load())) {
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
            const SDL_Scancode sc = event.key.keysym.scancode;
            if (g_typing.load() && event.type == SDL_KEYDOWN && sc == SDL_SCANCODE_V &&
                (event.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)) != 0) {
                g_clipboard_wanted.store(true);
                break;
            }
            const bool up_as_down = event.type == SDL_KEYUP && g_key_down_as[sc] != ImGuiKey_None;
            const ImGuiKey k = up_as_down ? g_key_down_as[sc] : key_for(sc);
            g_key_down_as[sc] = event.type == SDL_KEYDOWN ? k : ImGuiKey_None;
            if (k != ImGuiKey_None) {
                queue_input({InputEvent::Kind::Key, k, event.type == SDL_KEYDOWN});
            }
            break;
        }
        case SDL_TEXTINPUT:
            if (g_typing.load()) {
                InputEvent e{InputEvent::Kind::Text};
                snprintf(e.text, sizeof(e.text), "%s", event.text.text);
                queue_input(e);
            }
            break;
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
            // (The menu's own gets here with a list open: closes that.)
            const ImGuiKey k = is_menu_pad(pad_button(event.cbutton.button)) ? ImGuiKey_GamepadFaceRight : pad_key_for(event.cbutton.button);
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

void halberd::menu_main_thread() {
    std::optional<std::string> copy;
    {
        std::lock_guard lock{g_clipboard_mutex};
        copy.swap(g_to_clipboard);
    }
    if (copy) SDL_SetClipboardText(copy->c_str());
    if (!g_clipboard_wanted.exchange(false)) return;
    char* text = SDL_GetClipboardText();
    std::lock_guard lock{g_clipboard_mutex};
    g_clipboard = text != nullptr ? text : "";
    SDL_free(text);
}

bool halberd::menu_take_clipboard(std::string& text) {
    std::lock_guard lock{g_clipboard_mutex};
    if (!g_clipboard) return false;
    text = std::move(*g_clipboard);
    g_clipboard.reset();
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

void halberd::menu_set_renderer_info(const std::string& api, const std::string& device) {
    std::lock_guard lock{g_info_mutex};
    g_api_name = api;
    g_device_name = device;
}

namespace {
// In the page's window: puts back where it was left, or notes where it is.
void keep_place() {
    ImGuiContext& g = *GImGui;
    ImGuiWindow* page = ImGui::GetCurrentWindow();
    if (g_frame.restore > 0) {
        g_frame.restore--;
        ImGui::SetScrollY(g_frame.scroll);
        if (g_frame.selected != 0) {
            g.NavInitRequest = false;
            ImGui::FocusWindow(page);
            ImGui::SetNavID(g_frame.selected, ImGuiNavLayer_Main, page->NavRootFocusScopeId, g_frame.selected_rect);
            ImGui::SetNavCursorVisible(g_frame.cursor);
        }
        return;
    }
    g_frame.scroll = ImGui::GetScrollY();
    if (g.NavWindow == page && page->NavLastIds[0] != 0) {
        g_frame.selected = page->NavLastIds[0];
        g_frame.selected_rect = page->NavRectRel[0];
        g_frame.cursor = g.NavCursorVisible;
    }
}
}  // namespace

ImDrawData* halberd::menu_build_frame(int width, int height) {
    (void)restart_needed(settings());  // keeps the settings HALBERD started with
    const bool open = g_open.load();
    auto now = std::chrono::steady_clock::now();
    count_presented_frame(now);
    if (!open && g_frame.was_open) {
        g_frame.was_open = false;
        g_typing.store(false);
        stop_rebinding();
        save_if_changed();
    }
    if (!open && g_save_soon.exchange(false) && g_frame.opened) save_if_changed();
    const bool show_fps = settings().show_fps;
    const std::string waiting_for = online::in_session() ? online::view().waiting_for : "";
    if (!open && !show_fps && waiting_for.empty()) {
        return nullptr;
    }
    ImGuiIO& io = ImGui::GetIO();
    if (open && !g_frame.was_open) {
        g_frame.was_open = true;
        halberd::texture_cache_measure();  // (Clear Filter Cache's size)
        g_frame.before = g_frame.seen = settings();
        g_frame.last = now;
        // Where it was left: the page and how far down it was, with what was
        // selected.
        g_frame.restore = g_frame.opened ? 3 : 0;
        g_focus_first = !g_frame.opened;
        g_frame.opened = true;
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
                case InputEvent::Kind::Text: io.AddInputCharactersUTF8(e.text); break;
            }
        }
        g_input.clear();
    }

    // Everything scales with the window: the font is 1/46 of its height, times
    // Menu Scale, and the menu's window 40 x 30 of them at 100%.
    const float unit = std::clamp(static_cast<float>(height) / 46.0f, 13.0f, 64.0f);
    const float font = std::clamp(unit * static_cast<float>(settings().menu_scale) / 100.0f, 11.0f, 64.0f);
    const float window = std::max(unit * static_cast<float>(settings().menu_window_scale) / 100.0f, font * 0.6f);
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
    if (!waiting_for.empty()) draw_waiting(font, waiting_for);
    if (!open) {
        ImGui::Render();
        return ImGui::GetDrawData();
    }

    // The game stays visible, dimmed, behind the menu.
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(18, 6, 22, 150));

    const ImVec2 size(std::min(io.DisplaySize.x * 0.96f, window * 40.0f), std::min(io.DisplaySize.y * 0.94f, window * 30.0f));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(static_cast<float>(settings().menu_opacity) / 100.0f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##halberd_menu", nullptr, flags)) {
        // Header: a warp star and the name.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float title = font * 1.9f;
        if (close_button(dl, font * 1.6f)) menu_set_open(false);
        draw_star(dl, ImVec2(p.x + title * 0.5f, p.y + title * 0.55f), title * 0.55f, ImGui::GetColorU32(kStar));
        ImGui::SetCursorScreenPos(ImVec2(p.x + title * 1.25f, p.y));
        ImGui::PushFont(menu_title_font(), title);
        ImGui::PushStyleColor(ImGuiCol_Text, kPinkLight);
        ImGui::TextUnformatted("HALBERD");
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::Spacing();

        // L / R switch pages: the shoulder buttons, or the A / S keys (the
        // game's L / R). Page Up / Down stay ImGui's own scrolling keys.
        const bool typing = io.WantTextInput;
        // (In another's online game the Add-Ons are the host's.)
        const auto tab_off = [](int tab) { return tab == 2 && halberd::online::in_session() && halberd::online::session_me() != 0; };
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1) || (!typing && ImGui::IsKeyPressed(ImGuiKey_A))) {
            g_frame.requested_tab = (g_frame.tab + kTabCount - 1) % kTabCount;
            if (tab_off(g_frame.requested_tab)) g_frame.requested_tab--;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1) || (!typing && ImGui::IsKeyPressed(ImGuiKey_S))) {
            g_frame.requested_tab = (g_frame.tab + 1) % kTabCount;
            if (tab_off(g_frame.requested_tab)) g_frame.requested_tab++;
        }
        static const char* const kTabs[kTabCount] = {"Display", "Audio", "Add-Ons", "Controls", "Online", "General"};
        halberd::Settings& s = settings_for_menu();
        take_caught(s);
        if (static halberd::Settings shown = s; !(shown == s)) {
            shown = s;
            g_settings_changes.fetch_add(1);
        }
        const float footer = font * 2.6f;
        if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyShrink)) {
            for (int i = 0; i < kTabCount; i++) {
                ImGuiTabItemFlags tf = g_frame.requested_tab == i ? ImGuiTabItemFlags_SetSelected : 0;
                const bool off = tab_off(i);
                ImGui::BeginDisabled(off);
                const bool open = ImGui::BeginTabItem(kTabs[i], nullptr, tf);
                ImGui::EndDisabled();
                if (open) {
                    ImGui::BeginDisabled(off);
                    if (g_frame.tab != i) {
                        g_focus_first = true;
                        stop_rebinding();
                    }
                    g_frame.tab = i;
                    // Always room for the scroll bar, so that nothing moves when
                    // it comes; not seen while there is nothing to scroll.
                    static bool scrolls = false;
                    const int unseen = scrolls ? 0 : 3;
                    for (int c = 0; c < unseen; c++) ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab + c, IM_COL32_BLACK_TRANS);
                    ImGui::BeginChild("##page", ImVec2(0, -footer), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_AlwaysVerticalScrollbar);
                    ImGui::PopStyleColor(unseen);
                    scrolls = ImGui::GetScrollMaxY() > 0.0f;
                    keep_place();
                    switch (i) {
                        case 0: page_display(s); break;
                        case 1: page_audio(s); break;
                        case 2: page_add_ons(); break;
                        case 3: page_controls(s); break;
                        case 4: page_online(s); break;
                        default: page_general(s); break;
                    }
                    ImGui::EndChild();
                    ImGui::EndDisabled();
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        g_frame.requested_tab = -1;

        // Footer: Resume on the left; Restart (lit when a change waits for
        // it) and Quit together on the right; the Buttons table's hint
        // between them.
        ImGui::Separator();
        if (ImGui::Button("Resume")) {
            menu_set_open(false);
        }
        const ImVec2 resume_min = ImGui::GetItemRectMin();
        const ImVec2 resume_max = ImGui::GetItemRectMax();
        const ImGuiStyle& st = ImGui::GetStyle();
        const float restart_w = ImGui::CalcTextSize("Restart").x + st.FramePadding.x * 2.0f;
        const float quit_w = ImGui::CalcTextSize("Quit").x + st.FramePadding.x * 2.0f;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                             std::max(0.0f, ImGui::GetContentRegionAvail().x - restart_w - st.ItemSpacing.x - quit_w));
        if (const std::string hint_line = rebind_hint(); !hint_line.empty()) {
            const float x0 = resume_max.x + st.ItemSpacing.x * 1.5f;
            const float x1 = ImGui::GetCursorScreenPos().x - st.ItemSpacing.x;
            dl->PushClipRect(ImVec2(x0, resume_min.y), ImVec2(std::max(x0, x1), resume_max.y), true);
            rich_text(dl, ImVec2(x0, resume_min.y + st.FramePadding.y), hint_line, ImGui::GetColorU32(kMuted));
            dl->PopClipRect();
        }
        const bool restart_due = !hosting() && restart_needed(s);  // (else Start Again does)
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
        g_popup_open.store(popup_open || io.WantTextInput);
        g_typing.store(io.WantTextInput);
    }
    ImGui::End();
    save_changes(now);
    ImGui::Render();
    return ImGui::GetDrawData();
}
