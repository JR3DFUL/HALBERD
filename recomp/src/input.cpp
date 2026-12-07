// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Input: SDL keyboard + game controllers -> N64 controller 1, plus the
// KIRBY_INPUT_SCRIPT scripted pad for unattended runs.
//
// The keyboard layout is the native port's (src/pc/pc_backend_sdl.c), so
// both builds are played the same way:
//
//   Return      START          X / C / Z   A / B / Z
//   arrows      D-pad          W A S D     control stick
//   I J K L     C up/left/down/right
//   A / S       L / R          (A and S double as stick left/down, as natively)
//
// Kirby walks with the D-pad; the stick is mapped for menus and parity with
// a real pad (see the top-level README).

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#include "halberd.hpp"

namespace {

// N64 controller button bits (libultra CONT_*).
constexpr uint16_t N64_A = 0x8000;
constexpr uint16_t N64_B = 0x4000;
constexpr uint16_t N64_Z = 0x2000;
constexpr uint16_t N64_START = 0x1000;
constexpr uint16_t N64_DUP = 0x0800;
constexpr uint16_t N64_DDOWN = 0x0400;
constexpr uint16_t N64_DLEFT = 0x0200;
constexpr uint16_t N64_DRIGHT = 0x0100;
constexpr uint16_t N64_L = 0x0020;
constexpr uint16_t N64_R = 0x0010;
constexpr uint16_t N64_CUP = 0x0008;
constexpr uint16_t N64_CDOWN = 0x0004;
constexpr uint16_t N64_CLEFT = 0x0002;
constexpr uint16_t N64_CRIGHT = 0x0001;

struct KeyBinding {
    SDL_Scancode key;
    uint16_t button;
};

constexpr KeyBinding kKeyboard[] = {
    {SDL_SCANCODE_X, N64_A},
    {SDL_SCANCODE_C, N64_B},
    {SDL_SCANCODE_Z, N64_Z},
    {SDL_SCANCODE_RETURN, N64_START},
    {SDL_SCANCODE_A, N64_L},
    {SDL_SCANCODE_S, N64_R},
    {SDL_SCANCODE_UP, N64_DUP},
    {SDL_SCANCODE_DOWN, N64_DDOWN},
    {SDL_SCANCODE_LEFT, N64_DLEFT},
    {SDL_SCANCODE_RIGHT, N64_DRIGHT},
    {SDL_SCANCODE_I, N64_CUP},
    {SDL_SCANCODE_K, N64_CDOWN},
    {SDL_SCANCODE_J, N64_CLEFT},
    {SDL_SCANCODE_L, N64_CRIGHT},
};

struct PadBinding {
    SDL_GameControllerButton button;
    uint16_t n64;
};

constexpr PadBinding kPad[] = {
    {SDL_CONTROLLER_BUTTON_A, N64_A},
    {SDL_CONTROLLER_BUTTON_X, N64_B},
    {SDL_CONTROLLER_BUTTON_START, N64_START},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, N64_L},
    {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, N64_R},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, N64_DUP},
    {SDL_CONTROLLER_BUTTON_DPAD_DOWN, N64_DDOWN},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, N64_DLEFT},
    {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, N64_DRIGHT},
    // Not in the native port: face buttons as C, so a pad can reach them.
    {SDL_CONTROLLER_BUTTON_Y, N64_CUP},
    {SDL_CONTROLLER_BUTTON_B, N64_CRIGHT},
};

std::mutex g_pads_mutex;
std::vector<SDL_GameController*> g_pads;

// Snapshot taken by poll (game thread) and read by get.
struct Snapshot {
    uint16_t buttons = 0;
    float x = 0.0f;
    float y = 0.0f;
};
std::mutex g_snapshot_mutex;
Snapshot g_snapshot;

std::atomic<uint64_t> g_game_frames{0};
std::atomic<bool> g_rumble{false};

float axis_unit(Sint16 v) {
    float f = static_cast<float>(v) / 32767.0f;
    if (f < -1.0f) f = -1.0f;
    if (f > 1.0f) f = 1.0f;
    return f;
}

void open_pad(int device_index) {
    if (!SDL_IsGameController(device_index)) {
        return;
    }
    SDL_GameController* pad = SDL_GameControllerOpen(device_index);
    if (pad == nullptr) {
        return;
    }
    std::lock_guard lock{g_pads_mutex};
    for (auto* p : g_pads) {
        if (p == pad) {
            return;
        }
    }
    g_pads.push_back(pad);
    fprintf(stdout, "[halberd] controller connected: %s\n", SDL_GameControllerName(pad));
}

void close_pad(SDL_JoystickID instance_id) {
    std::lock_guard lock{g_pads_mutex};
    for (auto it = g_pads.begin(); it != g_pads.end(); ++it) {
        SDL_Joystick* js = SDL_GameControllerGetJoystick(*it);
        if (js != nullptr && SDL_JoystickInstanceID(js) == instance_id) {
            SDL_GameControllerClose(*it);
            g_pads.erase(it);
            fprintf(stdout, "[halberd] controller disconnected\n");
            return;
        }
    }
}

} // namespace

void halberd::input_init() {
    const char* script = std::getenv("KIRBY_INPUT_SCRIPT");
    if (script != nullptr && script[0] != '\0') {
        if (!script_init(script)) {
            request_quit(2, "KIRBY_INPUT_SCRIPT could not be parsed");
        }
    }
}

void halberd::input_handle_event(const SDL_Event& event) {
    switch (event.type) {
        case SDL_CONTROLLERDEVICEADDED:
            open_pad(event.cdevice.which);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            close_pad(event.cdevice.which);
            break;
        default:
            break;
    }
}

// Called by the runtime when the game starts a controller read
// (osContStartReadData). Samples every source once; input_get hands it out.
void halberd::input_poll() {
    stats().input_polls.fetch_add(1, std::memory_order_relaxed);
    Snapshot s;

    int numkeys = 0;
    const Uint8* keys = SDL_GetKeyboardState(&numkeys);
    if (keys != nullptr) {
        for (const auto& b : kKeyboard) {
            if (b.key < numkeys && keys[b.key]) {
                s.buttons |= b.button;
            }
        }
        float kx = (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f);
        float ky = (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f);
        s.x += kx;
        s.y += ky;
    }

    {
        std::lock_guard lock{g_pads_mutex};
        for (SDL_GameController* pad : g_pads) {
            for (const auto& b : kPad) {
                if (SDL_GameControllerGetButton(pad, b.button)) {
                    s.buttons |= b.n64;
                }
            }
            if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 8000 ||
                SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 8000) {
                s.buttons |= N64_Z;
            }
            // Right stick as C buttons.
            Sint16 rx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
            Sint16 ry = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
            if (rx > 16000) s.buttons |= N64_CRIGHT;
            if (rx < -16000) s.buttons |= N64_CLEFT;
            if (ry > 16000) s.buttons |= N64_CDOWN;
            if (ry < -16000) s.buttons |= N64_CUP;

            float px = axis_unit(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX));
            float py = -axis_unit(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY));
            // Small deadzone so a resting stick reads as centred.
            if (std::fabs(px) < 0.12f) px = 0.0f;
            if (std::fabs(py) < 0.12f) py = 0.0f;
            s.x += px;
            s.y += py;
        }
    }

    if (script_enabled()) {
        ScriptOutput so = script_sample(g_game_frames.load());
        if (so.active) {
            s.buttons |= so.buttons;
            s.x += so.x;
            s.y += so.y;
        }
    }

    s.x = std::fmax(-1.0f, std::fmin(1.0f, s.x));
    s.y = std::fmax(-1.0f, std::fmin(1.0f, s.y));

    std::lock_guard lock{g_snapshot_mutex};
    g_snapshot = s;
}

bool halberd::input_get(int controller_num, uint16_t* buttons, float* x, float* y) {
    if (controller_num != 0) {
        return false;
    }
    std::lock_guard lock{g_snapshot_mutex};
    *buttons = g_snapshot.buttons;
    *x = g_snapshot.x;
    *y = g_snapshot.y;
    return true;
}

void halberd::input_set_rumble(int controller_num, bool on) {
    if (controller_num != 0) {
        return;
    }
    if (g_rumble.exchange(on) == on) {
        return;
    }
    std::lock_guard lock{g_pads_mutex};
    for (SDL_GameController* pad : g_pads) {
        SDL_GameControllerRumble(pad, on ? 0x6000 : 0, on ? 0xA000 : 0, on ? 1000 : 0);
    }
}

ultramodern::input::connected_device_info_t halberd::input_device_info(int controller_num) {
    // Port 1 always has a pad (keyboard or script stand in for one) with a
    // Rumble Pak, which is what the native port reports too.
    if (controller_num == 0) {
        return {ultramodern::input::Device::Controller, ultramodern::input::Pak::RumblePak};
    }
    return {ultramodern::input::Device::None, ultramodern::input::Pak::None};
}

// Called by ultramodern once per VI while the game runs.
void halberd::input_on_vi() {
    uint64_t frame = g_game_frames.fetch_add(1) + 1;
    static const uint64_t stats_every = [] {
        const char* e = std::getenv("HALBERD_STATS");
        return e != nullptr ? std::strtoull(e, nullptr, 10) : 0ull;
    }();
    if (stats_every != 0 && frame % stats_every == 0) {
        Stats& st = stats();
        const ultramodern::renderer::ViRegs* vi = ultramodern::renderer::get_vi_regs();
        fprintf(stdout, "[halberd] frame %llu: gfx tasks %llu (ucode 0x%08X), audio tasks %llu, "
                        "pad reads %llu, screen updates %llu, VI origin 0x%08X width %u\n",
                (unsigned long long)frame, (unsigned long long)st.gfx_tasks.load(),
                st.last_ucode.load(), (unsigned long long)st.audio_tasks.load(),
                (unsigned long long)st.input_polls.load(), (unsigned long long)st.screen_updates.load(),
                vi->VI_ORIGIN_REG, vi->VI_WIDTH_REG);
        fflush(stdout);
    }
    uint64_t limit = options().quit_after_frames;
    if (limit != 0 && frame >= limit) {
        request_quit(0, "reached --quit-after-frames " + std::to_string(limit));
    }
    if (script_enabled() && script_quit_due(frame)) {
        request_quit(0, "KIRBY_INPUT_SCRIPT QUIT at frame " + std::to_string(frame));
    }
}
