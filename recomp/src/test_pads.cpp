// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HALBERD_TEST_PADS: virtual game controllers (SDL virtual joysticks) for
// unattended tests of controller hotplug, port assignment and the
// [controller] bindings, on machines without a controller.
//
//   HALBERD_TEST_PADS="<frame>:<action>,..."
//
//   <frame>:attach[:<kind>]        plug in a virtual controller (as a
//                                  "ps4", "ps5" or "switch" one); they are
//                                  numbered 1, 2, ... in attach order
//   <frame>:detach:<n>             unplug virtual controller n
//   <frame>:<n>:<inputs>[:<hold>]  hold inputs on controller n for <hold>
//                                  VIs (default 6). <inputs> are SDL
//                                  controller names joined with '+':
//                                  buttons ("a", "start", "dpup"), triggers
//                                  ("lefttrigger") and stick positions from
//                                  -1 to 1 ("leftx=0.3", "righty=-1"; y is
//                                  down-positive, as in SDL).
//
//   <frame> counts VIs (60 a second) as KIRBY_INPUT_SCRIPT does. Entries at
//   frame 0 run before the game boots, so those controllers count as
//   plugged in at power-on.
//
//   Example: two controllers at boot, the second presses START at 5 s and is
//   unplugged at 10 s:
//       HALBERD_TEST_PADS="0:attach,0:attach,300:2:start,600:detach:2"
//
// The virtual devices go through the same SDL events and game controller
// mapping layer as real ones; only the hardware is missing.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#include "halberd.hpp"

namespace {

struct Press {
    bool is_axis = false;
    int index = 0;
    Sint16 value = 0;
};

struct Entry {
    uint64_t frame = 0;
    enum class Kind { Attach, Detach, Press } kind = Kind::Press;
    int pad = 0;  // 1-based
    uint64_t hold = 6;
    std::vector<Press> presses;
    std::string style;  // Attach: which kind
    bool done = false;
};

struct VirtualPad {
    SDL_Joystick* js = nullptr;
    SDL_JoystickID id = -1;
};

std::vector<Entry> g_entries;
std::vector<VirtualPad> g_vpads;  // index = number - 1; js == nullptr once detached
bool g_enabled = false;

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        size_t p = s.find(sep, start);
        out.push_back(s.substr(start, p == std::string::npos ? std::string::npos : p - start));
        if (p == std::string::npos) {
            return out;
        }
        start = p + 1;
    }
}

bool parse_u64(const std::string& s, uint64_t& out) {
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        return false;
    }
    out = std::strtoull(s.c_str(), nullptr, 10);
    return true;
}

bool parse_press(const std::string& name, Press& out) {
    size_t eq = name.find('=');
    if (eq != std::string::npos) {
        SDL_GameControllerAxis axis = SDL_GameControllerGetAxisFromString(name.substr(0, eq).c_str());
        if (axis == SDL_CONTROLLER_AXIS_INVALID) {
            return false;
        }
        double v = std::atof(name.c_str() + eq + 1);
        v = std::clamp(v, -1.0, 1.0);
        out = {true, axis, static_cast<Sint16>(v * 32767.0)};
        return true;
    }
    SDL_GameControllerButton b = SDL_GameControllerGetButtonFromString(name.c_str());
    if (b != SDL_CONTROLLER_BUTTON_INVALID) {
        out = {false, b, 1};
        return true;
    }
    SDL_GameControllerAxis axis = SDL_GameControllerGetAxisFromString(name.c_str());
    if (axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
        out = {true, axis, 32767};
        return true;
    }
    return false;
}

// `kind`: "ps4", "ps5" or "switch", as one of those; else a pad of ours.
void attach(const std::string& kind) {
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
    std::string name = "HALBERD test pad " + std::to_string(g_vpads.size() + 1);
    desc.name = name.c_str();
    // A distinct product id per pad gives each its own GUID, and so its own
    // mapping and name, as different physical controllers would have.
    desc.vendor_id = 0x4842;  // "HB"
    desc.product_id = static_cast<Uint16>(g_vpads.size() + 1);
    if (kind == "ps4") desc.vendor_id = 0x054C, desc.product_id = 0x09CC;
    if (kind == "ps5") desc.vendor_id = 0x054C, desc.product_id = 0x0CE6;
    if (kind == "switch") desc.vendor_id = 0x057E, desc.product_id = 0x2009;
    int index = SDL_JoystickAttachVirtualEx(&desc);
    if (index < 0) {
        fprintf(stderr, "[halberd] test pads: attach failed: %s\n", SDL_GetError());
        g_vpads.push_back({});
        return;
    }
    VirtualPad vp;
    vp.js = SDL_JoystickOpen(index);
    vp.id = vp.js != nullptr ? SDL_JoystickInstanceID(vp.js) : -1;
    // Triggers rest at their minimum, not at the centre.
    if (vp.js != nullptr) {
        SDL_JoystickSetVirtualAxis(vp.js, SDL_CONTROLLER_AXIS_TRIGGERLEFT, -32768);
        SDL_JoystickSetVirtualAxis(vp.js, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, -32768);
    }
    g_vpads.push_back(vp);
    fprintf(stdout, "[halberd] test pads: attached %s\n", name.c_str());
}

void detach(int n) {
    if (n < 1 || n > static_cast<int>(g_vpads.size()) || g_vpads[n - 1].js == nullptr) {
        fprintf(stderr, "[halberd] test pads: no attached test pad %d to detach\n", n);
        return;
    }
    VirtualPad& vp = g_vpads[n - 1];
    SDL_JoystickClose(vp.js);
    vp.js = nullptr;
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_JoystickGetDeviceInstanceID(i) == vp.id) {
            SDL_JoystickDetachVirtual(i);
            fprintf(stdout, "[halberd] test pads: detached HALBERD test pad %d\n", n);
            return;
        }
    }
}

} // namespace

bool halberd::test_pads_init(const char* text) {
    g_entries.clear();
    for (const std::string& raw : split(text, ',')) {
        if (raw.empty()) {
            continue;
        }
        std::vector<std::string> f = split(raw, ':');
        Entry e;
        if (f.size() < 2 || !parse_u64(f[0], e.frame)) {
            fprintf(stderr, "[halberd] HALBERD_TEST_PADS: bad entry \"%s\"\n", raw.c_str());
            return false;
        }
        if (f[1] == "attach" && f.size() <= 3) {
            if (f.size() == 3) e.style = f[2];
            e.kind = Entry::Kind::Attach;
        } else if (f[1] == "detach" && f.size() == 3) {
            uint64_t n = 0;
            if (!parse_u64(f[2], n)) {
                fprintf(stderr, "[halberd] HALBERD_TEST_PADS: bad entry \"%s\"\n", raw.c_str());
                return false;
            }
            e.kind = Entry::Kind::Detach;
            e.pad = static_cast<int>(n);
        } else {
            uint64_t n = 0;
            if ((f.size() != 3 && f.size() != 4) || !parse_u64(f[1], n) ||
                (f.size() == 4 && !parse_u64(f[3], e.hold))) {
                fprintf(stderr, "[halberd] HALBERD_TEST_PADS: bad entry \"%s\"\n", raw.c_str());
                return false;
            }
            e.kind = Entry::Kind::Press;
            e.pad = static_cast<int>(n);
            for (const std::string& name : split(f[2], '+')) {
                Press p;
                if (!parse_press(name, p)) {
                    fprintf(stderr, "[halberd] HALBERD_TEST_PADS: unknown input \"%s\" in \"%s\"\n",
                            name.c_str(), raw.c_str());
                    return false;
                }
                e.presses.push_back(p);
            }
        }
        g_entries.push_back(e);
    }
    g_enabled = !g_entries.empty();
    return true;
}

// Main thread, from update_gfx.
void halberd::test_pads_update() {
    if (!g_enabled) {
        return;
    }
    const uint64_t now = input_game_frames();
    for (Entry& e : g_entries) {
        if (e.done || e.frame > now) {
            continue;
        }
        if (e.kind == Entry::Kind::Attach) {
            attach(e.style);
            e.done = true;
        } else if (e.kind == Entry::Kind::Detach) {
            detach(e.pad);
            e.done = true;
        }
    }
    // Rebuild every attached pad's inputs from the presses in effect.
    for (size_t i = 0; i < g_vpads.size(); i++) {
        SDL_Joystick* js = g_vpads[i].js;
        if (js == nullptr) {
            continue;
        }
        Sint16 axes[SDL_CONTROLLER_AXIS_MAX] = {0, 0, 0, 0, -32768, -32768};
        Uint8 buttons[SDL_CONTROLLER_BUTTON_MAX] = {};
        for (const Entry& e : g_entries) {
            if (e.kind != Entry::Kind::Press || e.pad != static_cast<int>(i + 1) || now < e.frame ||
                now >= e.frame + e.hold) {
                continue;
            }
            for (const Press& p : e.presses) {
                if (p.is_axis) {
                    axes[p.index] = p.value;
                } else {
                    buttons[p.index] = 1;
                }
            }
        }
        for (int a = 0; a < SDL_CONTROLLER_AXIS_MAX; a++) {
            SDL_JoystickSetVirtualAxis(js, a, axes[a]);
        }
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
            SDL_JoystickSetVirtualButton(js, b, buttons[b]);
        }
    }
}
