// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: host application for a statically recompiled Kirby 64.
//
// No launcher, no menus: given a ROM (command line, $KIRBY_ROM, or a known
// file name next to the binary or in the working directory) it registers the
// game with librecomp and boots straight into it. The callback wiring
// (recomp::Configuration and the ultramodern callback tables) follows the
// structure of Zelda64Recomp's src/main/main.cpp (GPL-3.0, Copyright (C)
// Zelda64Recomp contributors), against the newer N64ModernRuntime API.

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <exception>
#include <system_error>
#include <ctime>
#include <unistd.h>

#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"
#include "ultramodern/error_handling.hpp"
#include "ultramodern/events.hpp"
#include "ultramodern/threads.hpp"
#include "librecomp/game.hpp"
#include "librecomp/rsp.hpp"

#include "halberd.hpp"

namespace {

void print_usage(FILE* out) {
    fprintf(out,
"usage: halberd-recomp [options] [ROM]\n"
"\n"
"Statically recompiled Kirby 64 (US). Starts straight into the game.\n"
"\n"
"ROM   the US Kirby 64 dump, sha1 %s\n"
"      (.z64, .v64 or .n64 byte order). Without an argument it is looked for\n"
"      in $KIRBY_ROM, then as baserom.us.z64 / kirby64.z64 / kirby64.us.z64\n"
"      next to the binary and in the working directory, then as the copy\n"
"      stored in the data directory by an earlier run.\n"
"\n"
"options:\n"
"  -h, --help                 this text\n"
"  --version                  print the version and build configuration\n"
"  --renderer-test[=SECONDS]  no ROM: open the window, bring up RT64, present\n"
"                             frames for SECONDS (default 3), exit 0 if the\n"
"                             renderer initialised\n"
"  --quit-after-frames N      exit after N VIs of game time (also\n"
"                             $HALBERD_QUIT_AFTER_FRAMES)\n"
"  --data-dir DIR             saves, stored ROM, config (default\n"
"                             $HALBERD_DATA_DIR or ~/.local/share/halberd-recomp)\n"
"  --fullscreen               start fullscreen\n"
"\n"
"environment:\n"
"  KIRBY_INPUT_SCRIPT   scripted controller for unattended runs, e.g.\n"
"                       \"300:START,420:A,600:DRIGHT:120,900:QUIT\" or \"autostart\"\n"
"                       (frames are VIs since boot; see src/input_script.cpp)\n"
"  HALBERD_STATS=N      print task/pad/screen counters every N VIs\n"
"  KIRBY_ROM            ROM path when none is given on the command line\n"
"\n"
"keys: Return=START  X/C/Z=A/B/Z  arrows=D-pad (moves Kirby)  WASD=stick\n"
"      I/J/K/L=C up/left/down/right  A/S=L/R\n"
"\n"
"exit codes: 0 ok, 1 renderer failed, 2 usage/ROM error, 3 no game code (stub build)\n",
        halberd::kExpectedRomSha1);
}

void print_version() {
    fprintf(stdout, "halberd-recomp %s\n", halberd::kVersion);
    fprintf(stdout, "  game code : %s\n",
            halberd::recompiled_funcs_are_stub()
                ? "STUB (no N64Recomp output linked; host only)"
                : "N64Recomp output from " HALBERD_RECOMPILED_FUNCS_DIR);
    fprintf(stdout, "  audio ucode: %s\n",
            halberd::have_audio_microcode() ? "recompiled n_aspMain" : "none (audio tasks complete silently)");
}

bool parse_args(int argc, char** argv, int& exit_now) {
    halberd::Options& opt = halberd::options();
    exit_now = -1;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto need_value = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                fprintf(stderr, "halberd-recomp: %s needs a value\n", name);
                exit_now = 2;
                return nullptr;
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            print_usage(stdout);
            exit_now = 0;
            return false;
        } else if (a == "--version") {
            print_version();
            exit_now = 0;
            return false;
        } else if (a == "--renderer-test") {
            opt.renderer_test = true;
        } else if (a.rfind("--renderer-test=", 0) == 0) {
            opt.renderer_test = true;
            opt.renderer_test_seconds = std::atof(a.c_str() + strlen("--renderer-test="));
            if (opt.renderer_test_seconds <= 0) {
                opt.renderer_test_seconds = 3.0;
            }
        } else if (a == "--quit-after-frames") {
            const char* v = need_value("--quit-after-frames");
            if (v == nullptr) return false;
            opt.quit_after_frames = std::strtoull(v, nullptr, 10);
        } else if (a == "--data-dir") {
            const char* v = need_value("--data-dir");
            if (v == nullptr) return false;
            opt.data_dir = v;
        } else if (a == "--fullscreen") {
            opt.fullscreen = true;
        } else if (!a.empty() && a[0] == '-') {
            fprintf(stderr, "halberd-recomp: unknown option %s (try --help)\n", a.c_str());
            exit_now = 2;
            return false;
        } else if (!opt.rom_path) {
            opt.rom_path = std::filesystem::path(a);
        } else {
            fprintf(stderr, "halberd-recomp: more than one ROM given\n");
            exit_now = 2;
            return false;
        }
    }
    if (opt.quit_after_frames == 0) {
        if (const char* q = std::getenv("HALBERD_QUIT_AFTER_FRAMES"); q != nullptr) {
            opt.quit_after_frames = std::strtoull(q, nullptr, 10);
        }
    }
    if (opt.data_dir.empty()) {
        opt.data_dir = halberd::default_data_dir();
    }
    return true;
}

// ------------------------------------------------------------ gfx callbacks

ultramodern::gfx_callbacks_t::gfx_data_t create_gfx() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[halberd] SDL_Init failed: %s\n", SDL_GetError());
        std::exit(1);
    }
    fprintf(stdout, "[halberd] SDL video driver: %s\n", SDL_GetCurrentVideoDriver());
    return nullptr;
}

ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    const halberd::Options& opt = halberd::options();
    uint32_t flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN;
    SDL_Window* w = SDL_CreateWindow("Kirby 64 - HALBERD recomp", SDL_WINDOWPOS_CENTERED,
                                     SDL_WINDOWPOS_CENTERED, opt.window_width, opt.window_height, flags);
    if (w == nullptr) {
        fprintf(stderr, "[halberd] SDL_CreateWindow failed: %s\n", SDL_GetError());
        std::exit(1);
    }
    if (opt.fullscreen) {
        SDL_SetWindowFullscreen(w, SDL_WINDOW_FULLSCREEN_DESKTOP);
    }
    halberd::set_window(w);
    fprintf(stdout, "[halberd] window %dx%d created\n", opt.window_width, opt.window_height);
    return w;
}

// Once quit has been requested the runtime tears its threads down; with
// Kirby's hundreds of object threads that teardown can still hit
// std::terminate or a fault in a game thread being unwound. Nothing is lost
// by then except the exit code an unattended run depends on, so turn such a
// failure into a direct exit with the requested code. The short sleep lets
// librecomp's saving thread (10 ms cadence) finish a pending EEPROM write.
// Async-signal-safe only.
[[noreturn]] void exit_after_teardown_failure() {
    static const char msg[] =
        "[halberd] runtime teardown failed after quit was requested; exiting with the requested code\n";
    (void)!write(2, msg, sizeof(msg) - 1);
    struct timespec ts{0, 100 * 1000 * 1000};
    nanosleep(&ts, nullptr);
    _exit(halberd::exit_code());
}

void on_teardown_signal(int) {
    exit_after_teardown_failure();
}

void arm_teardown_guard() {
    std::set_terminate(exit_after_teardown_failure);
    std::signal(SIGSEGV, on_teardown_signal);
    std::signal(SIGABRT, on_teardown_signal);
    std::signal(SIGBUS, on_teardown_signal);
}

bool g_game_pending = false;
bool g_quit_sent = false;
std::chrono::steady_clock::time_point g_started_at;

// Main thread, about once a millisecond, for the life of the process.
void update_gfx(void*) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            halberd::request_quit(0, "window closed");
        }
        halberd::input_handle_event(ev);
    }

    if (g_game_pending) {
        g_game_pending = false;
        fprintf(stdout, "[halberd] starting %s\n", halberd::kDisplayName);
        fflush(stdout);
        recomp::start_game(halberd::kGameId, "");
    }

    const halberd::Options& opt = halberd::options();
    if (opt.renderer_test && !halberd::quit_requested()) {
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_started_at).count();
        if (t >= opt.renderer_test_seconds) {
            if (halberd::renderer_ready()) {
                halberd::request_quit(0, "renderer test passed");
            } else {
                halberd::request_quit(1, "renderer test: RT64 did not come up");
            }
        }
    }

    if (halberd::quit_requested() && !g_quit_sent) {
        g_quit_sent = true;
        arm_teardown_guard();
        ultramodern::quit();
    }
}

// ------------------------------------------------------------ other callbacks

void message_box(const char* msg) {
    fprintf(stderr, "[halberd] %s\n", msg);
    fflush(stderr);
}

void on_vi() {
    halberd::input_on_vi();
}

std::string thread_name(const OSThread* t) {
    return halberd::game_thread_name(t);
}

} // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);

    int exit_now = -1;
    if (!parse_args(argc, argv, exit_now)) {
        return exit_now < 0 ? 2 : exit_now;
    }
    halberd::Options& opt = halberd::options();

    fprintf(stdout, "[halberd] halberd-recomp %s\n", halberd::kVersion);
    if (halberd::recompiled_funcs_are_stub()) {
        fprintf(stdout, "[halberd] game code: STUB function table (host-only build)\n");
    }

    std::error_code ec;
    std::filesystem::create_directories(opt.data_dir, ec);
    if (ec) {
        fprintf(stderr, "halberd-recomp: cannot create data directory %s: %s\n",
                opt.data_dir.string().c_str(), ec.message().c_str());
        return 2;
    }
    fprintf(stdout, "[halberd] data directory: %s\n", opt.data_dir.string().c_str());
    recomp::register_config_path(opt.data_dir);

    if (!opt.renderer_test) {
        std::string why;
        std::optional<halberd::RomInfo> rom = halberd::find_rom(why);
        if (!rom) {
            fprintf(stderr,
                    "halberd-recomp: no usable Kirby 64 ROM.\n%s\n"
                    "Pass the US dump (sha1 %s) as the first argument, set KIRBY_ROM,\n"
                    "or put it next to the binary as baserom.us.z64.\n"
                    "(--renderer-test runs without a ROM; --help for more.)\n",
                    why.c_str(), halberd::kExpectedRomSha1);
            return 2;
        }
        fprintf(stdout, "[halberd] ROM %s (%s, sha1 %s, internal name \"%s\")\n",
                rom->path.string().c_str(), rom->byte_order.c_str(), rom->sha1.c_str(),
                rom->internal_name.c_str());

        halberd::register_game_code();
        recomp::register_game(halberd::make_game_entry(*rom));
        recomp::RomValidationError err = recomp::select_rom(rom->path, halberd::kGameId);
        if (err != recomp::RomValidationError::Good) {
            fprintf(stderr, "halberd-recomp: librecomp rejected the ROM (error %d)\n", static_cast<int>(err));
            return 2;
        }
        g_game_pending = true;
    } else {
        fprintf(stdout, "[halberd] renderer test: no ROM, no game; %.1f s of pre-boot frames\n",
                opt.renderer_test_seconds);
    }

    halberd::input_init();
    halberd::audio_init(halberd::have_audio_microcode());
    fprintf(stdout, "[halberd] audio: %s\n", halberd::audio_mode_description());

    ultramodern::renderer::GraphicsConfig gfx{};
    gfx.developer_mode = std::getenv("HALBERD_RT64_DEVELOPER") != nullptr;
    gfx.res_option = ultramodern::renderer::Resolution::Auto;
    gfx.wm_option = opt.fullscreen ? ultramodern::renderer::WindowMode::Fullscreen
                                   : ultramodern::renderer::WindowMode::Windowed;
    gfx.hr_option = ultramodern::renderer::HUDRatioMode::Original;
    gfx.api_option = ultramodern::renderer::GraphicsApi::Vulkan;
    gfx.ar_option = ultramodern::renderer::AspectRatio::Original;
    gfx.msaa_option = ultramodern::renderer::Antialiasing::None;
    gfx.rr_option = ultramodern::renderer::RefreshRate::Original;
    gfx.hpfb_option = ultramodern::renderer::HighPrecisionFramebuffer::Auto;
    gfx.rr_manual_value = 60;
    gfx.ds_option = 1;
    ultramodern::renderer::set_graphics_config(gfx);

    recomp::Configuration cfg{};
    cfg.argc = 0;  // librecomp's own --game parsing is not used: the game is started directly
    cfg.argv = nullptr;
    cfg.project_version = recomp::Version{0, 1, 0};
    cfg.rsp_callbacks = recomp::rsp::callbacks_t{
        .get_rsp_microcode = halberd::get_rsp_microcode,
    };
    cfg.renderer_callbacks = ultramodern::renderer::callbacks_t{
        .create_render_context = halberd::create_render_context,
    };
    cfg.audio_callbacks = ultramodern::audio_callbacks_t{
        .queue_samples = halberd::audio_queue_samples,
        .get_frames_remaining = halberd::audio_frames_remaining,
        .set_frequency = halberd::audio_set_frequency,
    };
    cfg.input_callbacks = ultramodern::input::callbacks_t{
        .poll_input = halberd::input_poll,
        .get_input = halberd::input_get,
        .set_rumble = halberd::input_set_rumble,
        .get_connected_device_info = halberd::input_device_info,
    };
    cfg.gfx_callbacks = ultramodern::gfx_callbacks_t{
        .create_gfx = create_gfx,
        .create_window = create_window,
        .update_gfx = update_gfx,
    };
    cfg.events_callbacks = ultramodern::events::callbacks_t{
        .vi_callback = on_vi,
        .gfx_init_callback = nullptr,
    };
    cfg.error_handling_callbacks = ultramodern::error_handling::callbacks_t{
        .message_box = message_box,
    };
    cfg.threads_callbacks = ultramodern::threads::callbacks_t{
        .get_game_thread_name = thread_name,
    };

    g_started_at = std::chrono::steady_clock::now();
    recomp::start(cfg);

    SDL_Window* w = halberd::window();
    if (w != nullptr) {
        SDL_DestroyWindow(w);
    }
    SDL_Quit();
    fprintf(stdout, "[halberd] exit %d\n", halberd::exit_code());
    return halberd::exit_code();
}
