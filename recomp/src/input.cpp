// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Input: keyboard + up to four SDL game controllers -> N64 controller ports
// 1-4, the hotkeys, and the KIRBY_INPUT_SCRIPT scripted pad (port 1).
//
// What each player plays with (Settings::players), their bindings, stick and
// rumble, and the number of ports the game sees all come from settings.toml
// (see settings.cpp for the defaults). The menu's Controls page changes them
// while the game runs.
//
// Ports. A player is on the keyboard, a controller, both or neither; more
// than one can be on the keyboard. A controller picked for a player on the
// menu is theirs; each other one takes the lowest free port of a player who
// uses one when it connects, and keeps it until it disconnects; a controller
// with no free port waits for one.
//
// What the game sees. Kirby 64 calls osContInit once at boot and from then
// on maps players to the ports that answered (gValidControllerCount and
// contChannelMap in the decomp's src/main/contpad.c); the mini-game menu
// offers as many players as that count. So the set of connected ports is
// fixed when the game first asks: with connected_ports = "auto" it is the
// keyboard players' ports plus every port holding a controller at that moment (the
// controllers already plugged in are opened before the game starts), with
// 1-4 it is at least that many ports (a port holding a controller counts
// too). A port that was counted stays connected (idle)
// while its controller is unplugged, so the game's player mapping never
// shifts, and a controller plugged back in returns to the lowest free port.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <SDL2/SDL.h>

#include "halberd.hpp"
#include "menu.hpp"
#include "online_sync.hpp"
#include "settings.hpp"

namespace {

constexpr int kPorts = 4;

struct Pad {
    SDL_GameController* gc = nullptr;
    SDL_JoystickID id = -1;
    int port = -1;  // 0-3, or -1 while all ports are taken
    std::string name;
    std::string key;    // PlayerInput::gamepad: "name [guid#n]", the n-th of its kind
    bool used = false;  // something on it was pressed since it connected
    bool rumbling = false;
};

std::mutex g_pads_mutex;
std::vector<Pad> g_pads;
std::array<std::string, kPorts> g_picked;  // PlayerInput::gamepad of each, as last read

struct Snapshot {
    uint16_t buttons = 0;
    float x = 0.0f;
    float y = 0.0f;
};
std::mutex g_snapshot_mutex;
std::array<Snapshot, kPorts> g_snapshot;
std::array<uint16_t, kPorts> g_pressed_since{};  // (input_own)

std::atomic<uint64_t> g_game_frames{0};

// Ports the game was told about at its first query (-1: not asked yet).
std::atomic<int> g_boot_mask{-1};
std::atomic<int> g_last_reported_mask{-1};

// Keys that triggered a hotkey: hidden from the game until released.
std::array<std::atomic<bool>, SDL_NUM_SCANCODES> g_suppressed{};

bool g_log_input = false;
std::array<Snapshot, kPorts> g_logged;

float axis_unit(Sint16 v) {
    return std::clamp(static_cast<float>(v) / 32767.0f, -1.0f, 1.0f);
}

uint8_t mod_bits(Uint16 sdl_mods) {
    uint8_t m = 0;
    if (sdl_mods & KMOD_CTRL) m |= halberd::kModCtrl;
    if (sdl_mods & KMOD_ALT) m |= halberd::kModAlt;
    if (sdl_mods & KMOD_SHIFT) m |= halberd::kModShift;
    if (sdl_mods & KMOD_GUI) m |= halberd::kModGui;
    return m;
}

std::string port_list(int mask) {
    std::string s;
    for (int p = 0; p < kPorts; p++) {
        if (mask & (1 << p)) {
            s += (s.empty() ? "" : " ") + std::to_string(p + 1);
        }
    }
    return s.empty() ? "none" : s;
}

static_assert(kPorts == halberd::kPlayerCount);

bool on_keyboard(int port) {
    return halberd::settings().players[port].keyboard();
}

// "[guid#n]" of a key: what tells controllers apart.
std::string key_id(const std::string& key) {
    const size_t at = key.rfind('[');
    return at == std::string::npos ? key : key.substr(at);
}

int pick_port_locked(const Pad& own) {
    const auto& players = halberd::settings().players;
    for (int p = 0; p < kPorts; p++) {
        if (players[p].controller() && !g_picked[p].empty() && key_id(g_picked[p]) == key_id(own.key)) return p;
    }
    for (int p = 0; p < kPorts; p++) {
        if (!players[p].controller() || !g_picked[p].empty()) continue;
        if (std::none_of(g_pads.begin(), g_pads.end(), [p](const Pad& pad) { return pad.port == p; })) return p;
    }
    return -1;
}

// The keyboard players' ports, the script's port and every port holding a controller.
int in_use_mask_locked() {
    int mask = 0;
    for (int p = 0; p < kPorts; p++) {
        if (on_keyboard(p)) mask |= 1 << p;
    }
    if (halberd::script_enabled()) {
        mask |= 1;
    }
    for (const Pad& pad : g_pads) {
        if (pad.port >= 0) {
            mask |= 1 << pad.port;
        }
    }
    return mask;
}

int connected_mask();

// The game counts its controllers once, at boot (func_80004250:
// gValidControllerCount, and contChannelMap from player to port), and maps
// players to ports from that each frame (func_80003DC0). A controller
// plugged in later is reported connected (connected_mask) but was never
// counted, so before that mapping each frame a port connected since joins
// the count as the next player. Ports are only added: a player's port
// never changes while the game runs.
void sync_game_ports(uint8_t* rdram) {
    constexpr uint32_t kCount = 0x80048E98, kMap = 0x80048E9C;  // gValidControllerCount, contChannelMap
    if (g_boot_mask.load() < 0) return;  // the game has not counted them yet
    auto byte = [&](uint32_t a) -> uint8_t& { return rdram[(a & 0x00FFFFFF) ^ 3]; };
    int32_t& count = *reinterpret_cast<int32_t*>(rdram + (kCount & 0x00FFFFFC));
    if (count < 0 || count > 4) return;
    const int mask = connected_mask();
    int counted = 0;
    for (int i = 0; i < count; i++) {
        const int8_t port = static_cast<int8_t>(byte(kMap + i));
        if (port >= 0 && port < 4) counted |= 1 << port;
    }
    for (int port = 0; port < 4 && count < 4; port++) {
        if ((mask & (1 << port)) != 0 && (counted & (1 << port)) == 0) {
            byte(kMap + count) = static_cast<uint8_t>(port);
            count++;
            counted |= 1 << port;
            fprintf(stdout, "[halberd] controller port %d connected: the game now has %d players\n", port + 1, count);
            fflush(stdout);
        }
    }
}

// A fixed connected_ports is a minimum: ports holding a controller always
// count too (an older menu wrote connected_ports = 2, which shut players
// 3-4 out of co-op).
int connected_mask() {
    if (halberd::online::in_step()) return static_cast<int>(halberd::online::step_players());
    const int fixed = halberd::settings().connected_ports;
    std::lock_guard lock{g_pads_mutex};
    int now = in_use_mask_locked();
    int boot = g_boot_mask.load();
    if (boot < 0) {
        g_boot_mask.store(now);
        boot = now;
    }
    int least = fixed > 0 ? (1 << fixed) - 1 : 0;
    for (int p = 0; p < kPorts; p++) {
        if (halberd::settings().players[p].device == halberd::Device::Off) least &= ~(1 << p);
    }
    return least | boot | now | 1;  // (player 1's port always: the game stops without it)
}

void open_pad(int device_index) {
    if (!SDL_IsGameController(device_index)) {
        const char* n = SDL_JoystickNameForIndex(device_index);
        fprintf(stdout, "[halberd] joystick \"%s\" has no SDL game controller mapping; add one to "
                        "gamecontrollerdb.txt in the data directory to use it\n", n != nullptr ? n : "?");
        return;
    }
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device_index);
    {
        std::lock_guard lock{g_pads_mutex};
        if (std::any_of(g_pads.begin(), g_pads.end(), [id](const Pad& p) { return p.id == id; })) {
            return;
        }
    }
    SDL_GameController* gc = SDL_GameControllerOpen(device_index);
    if (gc == nullptr) {
        fprintf(stderr, "[halberd] cannot open controller %d: %s\n", device_index, SDL_GetError());
        return;
    }
    std::lock_guard lock{g_pads_mutex};
    Pad pad;
    pad.gc = gc;
    pad.id = id;
    pad.name = SDL_GameControllerName(gc) != nullptr ? SDL_GameControllerName(gc) : "controller";
    char guid[33] = "";
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(device_index), guid, sizeof(guid));
    for (int n = 1;; n++) {
        pad.key = pad.name + " [" + guid + "#" + std::to_string(n) + "]";
        if (std::none_of(g_pads.begin(), g_pads.end(), [&](const Pad& p) { return key_id(p.key) == key_id(pad.key); })) break;
    }
    pad.port = pick_port_locked(pad);
    g_pads.push_back(pad);
    if (pad.port >= 0) {
        fprintf(stdout, "[halberd] controller connected: %s -> port %d\n", pad.name.c_str(), pad.port + 1);
    } else {
        fprintf(stdout, "[halberd] controller connected: %s -> no free port (all four in use); it will take "
                        "the next port that frees up\n", pad.name.c_str());
    }
}

void close_pad(SDL_JoystickID id) {
    std::lock_guard lock{g_pads_mutex};
    auto it = std::find_if(g_pads.begin(), g_pads.end(), [id](const Pad& p) { return p.id == id; });
    if (it == g_pads.end()) {
        return;
    }
    int freed = it->port;
    fprintf(stdout, "[halberd] controller disconnected: %s (port %s)\n", it->name.c_str(),
            freed >= 0 ? std::to_string(freed + 1).c_str() : "none");
    SDL_GameControllerClose(it->gc);
    g_pads.erase(it);
    // A controller that was waiting for a port gets this one; so does one
    // that nobody has touched yet on a later port (one that came back
    // before its old self was reported gone).
    for (Pad& p : g_pads) {
        if (p.port >= 0 && (p.used || p.port < freed)) continue;
        const int was = p.port;
        p.port = -1;
        p.port = pick_port_locked(p);
        if (p.port == was) continue;
        fprintf(stdout, "[halberd] controller %s -> port %d\n", p.name.c_str(), p.port + 1);
        break;
    }
}

} // namespace

void halberd::input_sync_game_ports(uint8_t* rdram, recomp_context*) {
    sync_game_ports(rdram);
}

void halberd::input_reassign_ports() {
    std::lock_guard lock{g_pads_mutex};
    for (int p = 0; p < kPorts; p++) g_picked[p] = settings().players[p].gamepad;
    for (Pad& p : g_pads) {
        p.port = -1;
    }
    for (Pad& p : g_pads) {
        p.port = pick_port_locked(p);
        fprintf(stdout, "[halberd] controller %s -> %s\n", p.name.c_str(),
                p.port >= 0 ? ("port " + std::to_string(p.port + 1)).c_str() : "no free port");
    }
    fflush(stdout);
}

namespace {

void apply_control(Snapshot& s, int control) {
    using halberd::Control;
    switch (static_cast<Control>(control)) {
        case Control::StickUp: s.y += 1.0f; break;
        case Control::StickDown: s.y -= 1.0f; break;
        case Control::StickLeft: s.x -= 1.0f; break;
        case Control::StickRight: s.x += 1.0f; break;
        default: s.buttons |= halberd::control_n64_button(static_cast<Control>(control)); break;
    }
}

bool pad_input_active(SDL_GameController* gc, const halberd::PadInput& in, float threshold) {
    using Kind = halberd::PadInput::Kind;
    switch (in.kind) {
        case Kind::Button:
            return SDL_GameControllerGetButton(gc, static_cast<SDL_GameControllerButton>(in.index)) != 0;
        case Kind::AxisPositive:
            return axis_unit(SDL_GameControllerGetAxis(gc, static_cast<SDL_GameControllerAxis>(in.index))) >= threshold;
        case Kind::AxisNegative:
            return axis_unit(SDL_GameControllerGetAxis(gc, static_cast<SDL_GameControllerAxis>(in.index))) <= -threshold;
    }
    return false;
}

// Radial dead zone, rescaled so the stick still reaches full deflection.
void analog_stick(SDL_GameController* gc, halberd::StickSource src, float deadzone, float& x, float& y) {
    if (src == halberd::StickSource::None) {
        x = y = 0.0f;
        return;
    }
    bool left = src == halberd::StickSource::Left;
    x = axis_unit(SDL_GameControllerGetAxis(gc, left ? SDL_CONTROLLER_AXIS_LEFTX : SDL_CONTROLLER_AXIS_RIGHTX));
    y = -axis_unit(SDL_GameControllerGetAxis(gc, left ? SDL_CONTROLLER_AXIS_LEFTY : SDL_CONTROLLER_AXIS_RIGHTY));
    float m = std::sqrt(x * x + y * y);
    if (m <= deadzone || m == 0.0f) {
        x = y = 0.0f;
        return;
    }
    float scale = std::min(1.0f, (m - deadzone) / (1.0f - deadzone)) / m;
    x *= scale;
    y *= scale;
}

// True while a hotkey with modifiers that uses `scancode` is held, so the
// game does not see e.g. Return (START) during Alt+Return even before the
// main thread has handled the key event.
bool held_by_hotkey(int scancode, const Uint8* keys, uint8_t mods) {
    const halberd::Settings& s = halberd::settings();
    for (const auto* list : {&s.hotkey_fullscreen, &s.hotkey_quit, &s.hotkey_menu}) {
        for (const halberd::Hotkey& hk : *list) {
            if (hk.mods != 0 && hk.scancode == scancode && keys[scancode] && (mods & hk.mods) == hk.mods) {
                return true;
            }
        }
    }
    return false;
}

std::string describe_buttons(uint16_t b) {
    static const char* const kNames[16] = {"CRIGHT", "CLEFT", "CDOWN", "CUP", "R", "L", "?", "?",
                                           "DRIGHT", "DLEFT", "DDOWN", "DUP", "START", "Z", "B", "A"};
    std::string s;
    for (int i = 15; i >= 0; i--) {
        if (b & (1u << i)) {
            s += (s.empty() ? "" : "+") + std::string(kNames[i]);
        }
    }
    return s.empty() ? "-" : s;
}

bool hotkey_matches(const std::vector<halberd::Hotkey>& list, int scancode, uint8_t mods) {
    for (const halberd::Hotkey& hk : list) {
        if (hk.scancode == scancode && hk.mods == mods) {
            return true;
        }
    }
    return false;
}

} // namespace

void halberd::input_init() {
    const char* script = std::getenv("KIRBY_INPUT_SCRIPT");
    if (script != nullptr && script[0] != '\0') {
        if (!script_init(script)) {
            request_quit(2, "KIRBY_INPUT_SCRIPT could not be parsed");
        }
    }
    const char* log = std::getenv("HALBERD_LOG_INPUT");
    g_log_input = log != nullptr && log[0] != '\0' && log[0] != '0';
    const char* pads = std::getenv("HALBERD_TEST_PADS");
    if (const char* p = std::getenv("HALBERD_TEST_PADS_ONLINE"); p != nullptr && online::in_session()) pads = p;  // (once the game with the others has begun)
    if (pads != nullptr && pads[0] != '\0') {
        if (!test_pads_init(pads)) {
            request_quit(2, "HALBERD_TEST_PADS could not be parsed");
        }
    }
}

// Main thread, once SDL is up and before the game boots: extra mappings,
// then every controller already plugged in, so the game counts them.
void halberd::input_open_connected_pads() {
    std::filesystem::path db = options().data_dir / "gamecontrollerdb.txt";
    std::error_code ec;
    if (std::filesystem::exists(db, ec)) {
        int n = SDL_GameControllerAddMappingsFromFile(db.string().c_str());
        if (n < 0) {
            fprintf(stderr, "[halberd] %s: %s\n", db.string().c_str(), SDL_GetError());
        } else {
            fprintf(stdout, "[halberd] %d controller mappings from %s\n", n, db.string().c_str());
        }
    }
    input_reassign_ports();
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        open_pad(i);
    }
}

void halberd::input_handle_event(const SDL_Event& event) {
    if (event.type == SDL_KEYUP) g_suppressed[event.key.keysym.scancode].store(false);  // (the menu's too)
    if (event.type == SDL_KEYDOWN && !event.key.repeat) {
        // A key that opens or closes the menu never reaches the game.
        if (menu_handle_event(event)) {
            g_suppressed[event.key.keysym.scancode].store(true);
            return;
        }
    } else if (event.type != SDL_CONTROLLERDEVICEADDED && event.type != SDL_CONTROLLERDEVICEREMOVED &&
               menu_handle_event(event)) {
        return;
    }
    switch (event.type) {
        case SDL_CONTROLLERDEVICEADDED:
            open_pad(event.cdevice.which);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            close_pad(event.cdevice.which);
            break;
        case SDL_KEYDOWN: {
            if (event.key.repeat) {
                break;
            }
            int sc = event.key.keysym.scancode;
            uint8_t mods = mod_bits(event.key.keysym.mod);
            const Settings& s = settings();
            if (hotkey_matches(s.hotkey_fullscreen, sc, mods)) {
                g_suppressed[sc].store(true);
                toggle_fullscreen();
            } else if (hotkey_matches(s.hotkey_quit, sc, mods)) {
                g_suppressed[sc].store(true);
                request_quit(0, "quit hotkey");
            }
            break;
        }
        default:
            break;
    }
}

// Called by the runtime when the game starts a controller read
// (osContStartReadData). Samples every source once; input_get hands it out.
void halberd::input_poll() {
    stats().input_polls.fetch_add(1, std::memory_order_relaxed);
    const Settings& s = settings();
    std::array<Snapshot, kPorts> snap{};

    // While the in-game menu is open, the keyboard and controllers work the
    // menu, and the game sees nothing pressed.
    const bool menu = menu_open();
    std::unique_lock bindings{bindings_mutex()};  // the menu rebinds them
    int numkeys = 0;
    const Uint8* keys = SDL_GetKeyboardState(&numkeys);
    if (keys != nullptr && !menu) {
        uint8_t mods = mod_bits(SDL_GetModState());
        for (int p = 0; p < kPorts; p++) {
            if (!on_keyboard(p)) continue;
            for (int c = 0; c < kControlCount; c++) {
                for (int sc : s.players[p].keys[c]) {
                    if (sc < numkeys && keys[sc] && !g_suppressed[sc].load() && !held_by_hotkey(sc, keys, mods)) {
                        apply_control(snap[p], c);
                        break;
                    }
                }
            }
        }
    }

    {
        std::lock_guard lock{g_pads_mutex};
        const float threshold = static_cast<float>(s.axis_threshold);
        for (Pad& pad : g_pads) {
            if (pad.port < 0 || menu) {
                continue;
            }
            Snapshot& out = snap[pad.port];
            const PlayerInput& player = s.players[pad.port];
            for (int c = 0; c < kControlCount; c++) {
                for (const PadInput& in : player.pad[c]) {
                    if (pad_input_active(pad.gc, in, threshold)) {
                        apply_control(out, c);
                        pad.used = true;
                        break;
                    }
                }
            }
            float x = 0.0f;
            float y = 0.0f;
            analog_stick(pad.gc, player.stick, static_cast<float>(player.deadzone), x, y);
            out.x += x;
            out.y += y;
            pad.used = pad.used || x != 0.0f || y != 0.0f;
        }
    }
    bindings.unlock();

    if (script_enabled()) {
        ScriptOutput so = script_sample(g_game_frames.load());
        if (so.active) {
            snap[0].buttons |= so.buttons;
            snap[0].x += so.x;
            snap[0].y += so.y;
        }
    }

    for (int port = 0; port < kPorts; port++) {
        Snapshot& p = snap[port];
        p.x = std::clamp(p.x, -1.0f, 1.0f);
        p.y = std::clamp(p.y, -1.0f, 1.0f);
        // Kirby 64's player code walks, climbs and crouches on the D-pad
        // bits; it never reads the stick axes in a level. (A stick is bound to
        // those as well; a script's is pressed here.)
        if (port == 0 && script_enabled()) {
            if (p.x >= 0.5f) p.buttons |= 0x0100;   // CONT_RIGHT
            if (p.x <= -0.5f) p.buttons |= 0x0200;  // CONT_LEFT
            if (p.y >= 0.5f) p.buttons |= 0x0800;   // CONT_UP
            if (p.y <= -0.5f) p.buttons |= 0x0400;  // CONT_DOWN
        }
    }

    if (g_log_input) {
        for (int p = 0; p < kPorts; p++) {
            const Snapshot& a = snap[p];
            Snapshot& b = g_logged[p];
            if (a.buttons != b.buttons || std::fabs(a.x - b.x) >= 0.05f || std::fabs(a.y - b.y) >= 0.05f) {
                fprintf(stdout, "[halberd] input frame %llu: port %d buttons %s stick %+.2f %+.2f\n",
                        (unsigned long long)g_game_frames.load(), p + 1, describe_buttons(a.buttons).c_str(),
                        a.x, a.y);
                b = a;
            }
        }
    }

    std::lock_guard lock{g_snapshot_mutex};
    g_snapshot = snap;
    for (int p = 0; p < kPorts; p++) g_pressed_since[p] |= snap[p].buttons;
}

// Online: this PC's players are those of its first ports, whoever they are in
// the game. What was pressed since the last time counts, however short.
halberd::online::StepInput halberd::input_own(int local) {
    std::lock_guard lock{g_snapshot_mutex};
    online::StepInput in;
    in.buttons = g_snapshot[local].buttons | std::exchange(g_pressed_since[local], uint16_t{0});
    in.x = static_cast<int8_t>(std::lround(g_snapshot[local].x * 80.0f));
    in.y = static_cast<int8_t>(std::lround(g_snapshot[local].y * 80.0f));
    return in;
}

namespace {
// Co-op: when player 2-4 carries on as the game's player, its
// controller and player 1's trade places, in a level (the menus are player 1's).
std::atomic<int> g_lead_player{0};
bool in_a_level() {
    const uint32_t state = halberd::game_state();
    return state == 14 || state == 15 || state == 33;
}
// START held by a new lead (the START that brought player 1 back, say) is
// no press for the game until it is let go: it would pause.
std::atomic<bool> g_lead_start_held{false};
int player_port(int controller_num) {
    const int lead = g_lead_player.load(std::memory_order_relaxed);
    if (lead == 0 || controller_num < 0 || !in_a_level()) return controller_num;
    return controller_num == 0 ? lead : controller_num == lead ? 0 : controller_num;
}
} // namespace

void halberd::input_set_lead(int player) {
    const int lead = player >= 0 && player < kPorts ? player : 0;
    if (g_lead_player.exchange(lead) != lead) g_lead_start_held.store(true);
}

bool halberd::input_get_player(int player, uint16_t* buttons, float* x, float* y) {
    if (player < 0 || player >= kPorts || (connected_mask() & (1 << player)) == 0) {
        return false;
    }
    if (online::in_step()) {
        const online::StepInput in = online::step_input(player);
        *buttons = in.buttons;
        *x = in.x / 80.0f;
        *y = in.y / 80.0f;
        return true;
    }
    std::lock_guard lock{g_snapshot_mutex};
    const Snapshot& s = g_snapshot[player];
    *buttons = s.buttons;
    *x = s.x;
    *y = s.y;
    return true;
}

bool halberd::input_player_plugged(int player) {
    if (online::in_step()) return player >= 0 && player < kPorts && online::step_input(player).here;
    return input_own_plugged(player);
}

bool halberd::input_own_plugged(int player) {
    std::lock_guard lock{g_pads_mutex};
    return player >= 0 && player < kPorts && (in_use_mask_locked() & (1 << player)) != 0;
}

std::vector<halberd::GamepadInfo> halberd::input_gamepads() {
    std::lock_guard lock{g_pads_mutex};
    std::vector<GamepadInfo> out;
    for (const Pad& pad : g_pads) out.push_back({pad.key, input_gamepad_name(pad.key), pad.port});
    return out;
}

// "name", or "name (2)" for the second of a kind.
std::string halberd::input_gamepad_name(const std::string& key) {
    const std::string id = key_id(key);
    std::string name = key.substr(0, key.size() - id.size());
    while (!name.empty() && name.back() == ' ') name.pop_back();
    const size_t at = id.find('#');
    const int n = at == std::string::npos ? 1 : std::atoi(id.c_str() + at + 1);
    return n > 1 ? name + " (" + std::to_string(n) + ")" : name;
}

halberd::PadStyle halberd::input_pad_style(int player) {
    std::lock_guard lock{g_pads_mutex};
    for (const Pad& pad : g_pads) {
        if (pad.port != player) continue;
        switch (SDL_GameControllerGetType(pad.gc)) {
            case SDL_CONTROLLER_TYPE_PS3: return PadStyle::PlayStation3;
            case SDL_CONTROLLER_TYPE_PS4: return PadStyle::PlayStation4;
            case SDL_CONTROLLER_TYPE_PS5: return PadStyle::PlayStation5;
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
                return PadStyle::Switch;
            default: return PadStyle::Xbox;
        }
    }
    return PadStyle::Xbox;
}

uint16_t halberd::input_port_buttons(int port) {
    if (port < 0 || port >= kPorts) {
        return 0;
    }
    if (online::in_step()) return online::step_input(port).buttons;
    std::lock_guard lock{g_snapshot_mutex};
    return g_snapshot[port].buttons;
}

// Online: what the game's controller has in this step (as input_get).
halberd::online::StepInput halberd::input_of_step(int controller_num) {
    online::StepInput in = online::step_input(player_port(controller_num));
    if (controller_num == 0 && g_lead_start_held.load()) {
        if (in.buttons & 0x1000) {  // CONT_START
            in.buttons &= ~0x1000;
        } else {
            g_lead_start_held.store(false);
        }
    }
    return in;
}

bool halberd::input_get(int controller_num, uint16_t* buttons, float* x, float* y) {
    if (online::in_step()) {  // (the steps have it: online_sync.cpp)
        *buttons = 0;
        *x = *y = 0.0f;
        return controller_num >= 0 && controller_num < kPorts && (online::step_players() >> controller_num & 1) != 0;
    }
    const bool game_player = controller_num == 0;
    controller_num = player_port(controller_num);
    if (controller_num < 0 || controller_num >= kPorts || (connected_mask() & (1 << controller_num)) == 0) {
        return false;
    }
    std::lock_guard lock{g_snapshot_mutex};
    const Snapshot& s = g_snapshot[controller_num];
    *buttons = s.buttons;
    if (game_player && g_lead_start_held.load()) {
        if (*buttons & 0x1000) {  // CONT_START
            *buttons &= ~0x1000;
        } else {
            g_lead_start_held.store(false);
        }
    }
    *x = s.x;
    *y = s.y;
    return true;
}

void halberd::input_set_rumble(int controller_num, bool on) {
    controller_num = player_port(controller_num);
    if (online::shared_game()) controller_num = online::session_local(controller_num);
    if (controller_num < 0 || controller_num >= kPorts) return;
    const double strength = settings().players[controller_num].rumble / 100.0;
    std::lock_guard lock{g_pads_mutex};
    for (Pad& pad : g_pads) {
        if (pad.port != controller_num || pad.rumbling == on) {
            continue;
        }
        pad.rumbling = on;
        if (strength <= 0.0) {
            continue;
        }
        Uint16 low = on ? static_cast<Uint16>(0x6000 * strength) : 0;
        Uint16 high = on ? static_cast<Uint16>(0xA000 * strength) : 0;
        SDL_GameControllerRumble(pad.gc, low, high, on ? 0xFFFF : 0);
    }
}

ultramodern::input::connected_device_info_t halberd::input_device_info(int controller_num) {
    int mask = connected_mask();
    if (g_last_reported_mask.exchange(mask) != mask) {
        fprintf(stdout, "[halberd] controller ports connected for the game: %s\n", port_list(mask).c_str());
        fflush(stdout);
    }
    if (controller_num >= 0 && controller_num < kPorts && (mask & (1 << controller_num))) {
        // Every port reports a Rumble Pak, as the native port does.
        return {ultramodern::input::Device::Controller, ultramodern::input::Pak::RumblePak};
    }
    return {ultramodern::input::Device::None, ultramodern::input::Pak::None};
}

uint64_t halberd::input_game_frames() {
    return g_game_frames.load();
}

// Called by ultramodern once per VI (from before the game boots).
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
