// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: host application for a statically recompiled Kirby 64.
//
// No launcher, no menus: given a ROM (command line, $KIRBY_ROM, or a known
// file name next to the binary or in the working directory) it registers the
// game with librecomp and boots straight into it. User settings come from
// settings.toml in the data directory (settings.cpp). The callback wiring
// (recomp::Configuration and the ultramodern callback tables) follows the
// structure of Zelda64Recomp's src/main/main.cpp (GPL-3.0, Copyright (C)
// Zelda64Recomp contributors), against the newer N64ModernRuntime API; so
// does the per-platform window handle in native_window_handle().

#include <atomic>
#include <chrono>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <exception>
#include <system_error>
#include <ctime>
#include <optional>
#include <thread>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <process.h>
#include <psapi.h>
#else
#include <spawn.h>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif
#include <dlfcn.h>
#include <unistd.h>
extern char** environ;
#endif

#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#if defined(_WIN32) || defined(__APPLE__)
#include <SDL2/SDL_syswm.h>
#endif

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"
#include "ultramodern/error_handling.hpp"
#include "ultramodern/events.hpp"
#include "ultramodern/threads.hpp"
#include "librecomp/game.hpp"
#include "librecomp/rsp.hpp"

#include "game_audio.hpp"
#include "halberd.hpp"
#include "menu.hpp"
#include "online.hpp"
#include "settings.hpp"
#include "shader_filters.hpp"

namespace {

constexpr const char* kWindowTitle = "Kirby 64 (HALBERD recomp)";
constexpr const char* kAppId = "halberd-recomp";

void print_usage(FILE* out) {
    fprintf(out,
"usage: halberd-recomp [options] [ROM | --rom ROM]\n"
"\n"
"Statically recompiled Kirby 64 (US). Starts straight into the game.\n"
"\n"
"ROM   the US Kirby 64 dump, sha1 %s\n"
"      (.z64, .v64 or .n64 byte order). Without an argument it is looked for\n"
"      in $KIRBY_ROM, then as baserom.us.z64 / kirby64.z64 / kirby64.us.z64\n"
"      next to the binary and in the working directory, then as the copy\n"
"      stored in the data directory by an earlier run. If none is found, a\n"
"      window asks for it (not in scripted runs).\n"
"\n"
"options:\n"
"  -h, --help                 this text\n"
"  --version                  print the version and build configuration\n"
"  --renderer-test[=SECONDS]  no ROM: open the window, bring up RT64, present\n"
"                             frames for SECONDS (default 3), exit 0 if the\n"
"                             renderer initialised\n"
"  --check-recompiler         no ROM: run the live recompiler on a blank image\n"
"  --check-filters            load librashader and the shipped shader presets, then exit\n"
"                             (checks the built-in configuration and symbol\n"
"                             file and the native code generator), exit 0 if\n"
"                             it works\n"
"  --quit-after-frames N      exit after N VIs of game time (also\n"
"                             $HALBERD_QUIT_AFTER_FRAMES)\n"
"  --rom ROM                  the ROM (same as the positional argument)\n"
"  --japanese-rom ROM         the Japanese game's, for Japanese Version (Add-Ons)\n"
"  --data-dir DIR             saves, stored ROM, settings.toml (default\n"
"                             $HALBERD_DATA_DIR, else $RECOMPLAUNCHER_DATA,\n"
"                             else halberd-data/ next to the program if a\n"
"                             portable.txt is there, else the user data folder,\n"
"                             e.g. ~/.local/share/halberd-recomp)\n"
"  --settings FILE            read settings from FILE instead of\n"
"                             DATA_DIR/settings.toml (written with the\n"
"                             commented defaults if missing)\n"
"  --fullscreen, --windowed   override [window] fullscreen for this run\n"
"\n"
"environment:\n"
"  KIRBY_INPUT_SCRIPT   scripted controller for unattended runs, e.g.\n"
"                       \"300:START,420:A,600:DRIGHT:120,900:QUIT\" or \"autostart\"\n"
"                       (frames are VIs since boot; see src/input_script.cpp)\n"
"  HALBERD_STATS=N      print task/pad/screen counters every N VIs\n"
"  HALBERD_LOG_INPUT=1  print every change of the N64 pad state, per port\n"
"  HALBERD_TEST_PADS    virtual controllers for tests, e.g. \"0:attach,300:1:start\"\n"
"                       (see src/test_pads.cpp)\n"
"  KIRBY_ROM            ROM path when none is given on the command line\n"
"  HALBERD_NO_DIALOGS=1 never open a window to ask for the ROM or show an error\n"
"\n"
"default keys (remap on the menu's Controls page): Return=START  X/C/Z=A/B/Z\n"
"      arrows=D-pad (moves Kirby)  WASD=stick  I/J/K/L=C up/left/down/right\n"
"      A/S=L/R   F11 or Alt+Enter=fullscreen   Ctrl+Q=quit\n"
"\n"
"exit codes: 0 ok, 1 renderer failed, 2 usage/ROM error, 3 the game code could not be recompiled\n",
        halberd::kExpectedRomSha1);
}

void print_version() {
    fprintf(stdout, "halberd-recomp %s\n", halberd::kVersion);
    fprintf(stdout, "  game code : recompiled from your ROM at start (N64Recomp live recompiler)\n");
    fprintf(stdout, "  audio ucode: %s\n", halberd::audio_microcode_description());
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
        } else if (a == "--check-recompiler") {
            opt.check_recompiler = true;
        } else if (a == "--check-filters") {
            opt.check_filters = true;
        } else if (a == "--quit-after-frames") {
            const char* v = need_value("--quit-after-frames");
            if (v == nullptr) return false;
            opt.quit_after_frames = std::strtoull(v, nullptr, 10);
        } else if (a == "--data-dir") {
            const char* v = need_value("--data-dir");
            if (v == nullptr) return false;
            opt.data_dir = v;
        } else if (a == "--settings") {
            const char* v = need_value("--settings");
            if (v == nullptr) return false;
            opt.settings_path = v;
        } else if (a == "--rom" || a.rfind("--rom=", 0) == 0) {
            const char* v = a == "--rom" ? need_value("--rom") : argv[i] + strlen("--rom=");
            if (v == nullptr) return false;
            if (opt.rom_path) {
                fprintf(stderr, "halberd-recomp: more than one ROM given\n");
                exit_now = 2;
                return false;
            }
            opt.rom_path = std::filesystem::u8path(v);
        } else if (a == "--japanese-rom" || a.rfind("--japanese-rom=", 0) == 0) {
            const char* v = a == "--japanese-rom" ? need_value("--japanese-rom") : argv[i] + strlen("--japanese-rom=");
            if (v == nullptr) return false;
            opt.japanese_rom = std::filesystem::u8path(v);
        } else if (a == "--fullscreen") {
            opt.fullscreen = true;
        } else if (a == "--windowed") {
            opt.fullscreen = false;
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
    if (opt.settings_path.empty()) {
        opt.settings_path = opt.data_dir / "settings.toml";
    }
    return true;
}

bool start_fullscreen() {
    if (halberd::options().fullscreen) return *halberd::options().fullscreen;
    // RecompLauncher's Big Picture mode (a controller, the couch): fullscreen.
    if (const char* m = std::getenv("RECOMPLAUNCHER_MODE"); m != nullptr && std::strcmp(m, "bigpicture") == 0) {
        return true;
    }
    return halberd::settings().fullscreen;
}

// ------------------------------------------------------------ gfx callbacks

void set_env_default(const char* name, const char* value) {
    if (std::getenv(name) == nullptr) {
#if defined(_WIN32)
        _putenv_s(name, value);
#else
        setenv(name, value, 0);
#endif
    }
}

ultramodern::gfx_callbacks_t::gfx_data_t create_gfx() {
    // Identity: the X11 WM_CLASS / Wayland app id (matches the installed
    // halberd-recomp.desktop), and the name sound servers show.
    set_env_default("SDL_VIDEO_X11_WMCLASS", kAppId);
    set_env_default("SDL_VIDEO_WAYLAND_WMCLASS", kAppId);
#ifdef SDL_HINT_APP_NAME
    SDL_SetHint(SDL_HINT_APP_NAME, "HALBERD recomp");
#endif
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_APP_NAME, "HALBERD recomp");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    // (Without these a PlayStation controller does not rumble over Bluetooth.)
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[halberd] SDL_Init failed: %s\n", SDL_GetError());
        std::exit(1);
    }
    fprintf(stdout, "[halberd] SDL video driver: %s\n", SDL_GetCurrentVideoDriver());
    return nullptr;
}

// What RT64 draws into differs per platform (ultramodern::renderer::
// WindowHandle, N64ModernRuntime's renderer_context.hpp): on Linux the SDL
// window itself (RT64_SDL_WINDOW_VULKAN: plume makes its Vulkan surface
// through SDL), on Windows the HWND plus the id of the thread that pumps its
// messages (RT64 hooks them; D3D12 or Vulkan surface), on macOS the
// NSWindow plus a CAMetalLayer that SDL attaches to it (Metal).
#if defined(__APPLE__)
constexpr uint32_t kRendererWindowFlags = SDL_WINDOW_METAL;
#elif defined(_WIN32)
constexpr uint32_t kRendererWindowFlags = 0;
#else
constexpr uint32_t kRendererWindowFlags = SDL_WINDOW_VULKAN;
#endif

std::optional<ultramodern::renderer::WindowHandle> native_window_handle(SDL_Window* w) {
#if defined(_WIN32) || defined(__APPLE__)
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(w, &info)) {
        fprintf(stderr, "[halberd] SDL_GetWindowWMInfo failed: %s\n", SDL_GetError());
        return std::nullopt;
    }
#endif
#if defined(_WIN32)
    // create_window runs on the main thread, which also polls SDL's events.
    return ultramodern::renderer::WindowHandle{info.info.win.window, GetCurrentThreadId()};
#elif defined(__APPLE__)
    SDL_MetalView view = SDL_Metal_CreateView(w);
    if (view == nullptr) {
        fprintf(stderr, "[halberd] SDL_Metal_CreateView failed: %s\n", SDL_GetError());
        return std::nullopt;
    }
    return ultramodern::renderer::WindowHandle{info.info.cocoa.window, SDL_Metal_GetLayer(view)};
#else
    return w;
#endif
}

ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    const halberd::Settings& s = halberd::settings();
    const bool fullscreen = start_fullscreen();
    uint32_t flags = SDL_WINDOW_RESIZABLE | kRendererWindowFlags;
    const char* title = halberd::options().renderer_test ? "HALBERD recomp - renderer test" : kWindowTitle;
    SDL_Window* w = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, s.window_width,
                                     s.window_height, flags);
    if (w == nullptr) {
        fprintf(stderr, "[halberd] SDL_CreateWindow failed: %s\n", SDL_GetError());
        halberd::show_error(std::string("Could not open the game window: ") + SDL_GetError() +
                            "\n\nA Vulkan-capable graphics driver is required.");
        std::exit(1);
    }
    halberd::set_window_icon(w);
    if (fullscreen) {
        SDL_SetWindowFullscreen(w, SDL_WINDOW_FULLSCREEN_DESKTOP);
    }
    halberd::set_window(w);
    std::optional<ultramodern::renderer::WindowHandle> handle = native_window_handle(w);
    if (!handle) {
        std::exit(1);
    }
    fprintf(stdout, "[halberd] window %dx%d%s created\n", s.window_width, s.window_height,
            fullscreen ? " (fullscreen)" : "");
    return *handle;
}

} // namespace

#if defined(_WIN32)
// Alt+Enter on Windows. DXGI watches a window it presents to for Alt+Enter
// and switches it to exclusive fullscreen by itself. D3D12 swap chains turn
// that off (plume: MakeWindowAssociation, DXGI_MWA_NO_ALT_ENTER), but a
// Vulkan driver presenting through DXGI (NVIDIA's default) cannot be told,
// and its switch fought ours ("fuller" fullscreen). A message hook on the
// window's thread, installed once RT64 has made its swap chain (so it runs
// before DXGI's), takes Alt+Enter away from everything else and hands it
// to the hotkeys as an ordinary key press (update_gfx).
static std::atomic<bool> g_alt_enter{false};
static HHOOK g_alt_enter_hook = nullptr;
static LRESULT CALLBACK alt_enter_hook(int code, WPARAM remove, LPARAM lparam) {
    if (code == HC_ACTION) {
        MSG* m = reinterpret_cast<MSG*>(lparam);
        const bool key = m->message == WM_SYSKEYDOWN || m->message == WM_SYSKEYUP || m->message == WM_SYSCHAR;
        if (key && m->wParam == VK_RETURN) {
            if (remove == PM_REMOVE && m->message == WM_SYSKEYDOWN && (m->lParam & (1 << 30)) == 0) {
                g_alt_enter.store(true);  // a press, not a repeat
            }
            m->message = WM_NULL;
        }
    }
    return CallNextHookEx(g_alt_enter_hook, code, remove, lparam);
}
#endif

void halberd::guard_alt_enter(uint32_t window_thread_id) {
#if defined(_WIN32)
    if (g_alt_enter_hook == nullptr && window_thread_id != 0) {
        g_alt_enter_hook = SetWindowsHookExW(WH_GETMESSAGE, alt_enter_hook, nullptr, window_thread_id);
    }
#else
    (void)window_thread_id;
#endif
}

// Main thread (hotkeys arrive in update_gfx). Done with SDL directly rather
// than through ultramodern::renderer::set_graphics_config: that request
// waits in the renderer thread's action queue behind every pending screen
// update, which takes seconds whenever the renderer runs behind the VI rate
// (seen on lavapipe). RT64 follows the window size on its next present.
void halberd::toggle_fullscreen() {
    SDL_Window* w = halberd::window();
    if (w == nullptr) {
        return;
    }
    const bool to_fullscreen = (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) == 0;
    if (SDL_SetWindowFullscreen(w, to_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
        fprintf(stderr, "[halberd] fullscreen %s failed: %s\n", to_fullscreen ? "on" : "off", SDL_GetError());
        return;
    }
    fprintf(stdout, "[halberd] fullscreen %s\n", to_fullscreen ? "on" : "off");
    fflush(stdout);
}

namespace {

// Once quit has been requested the runtime tears its threads down; with
// Kirby's hundreds of object threads that teardown can still hit
// std::terminate or a fault in a game thread being unwound. Nothing is lost
// by then except the exit code an unattended run depends on, so turn such a
// failure into a direct exit with the requested code. The short sleep lets
// librecomp's saving thread (10 ms cadence) finish a pending EEPROM write.
// Async-signal-safe only.
// Where crash and teardown messages go, set once the log is in place. Not
// simply 2: a windowed Windows program starts without standard handles, so
// the reopened stderr can be on another descriptor.
int g_log_fd = 2;

[[noreturn]] void exit_after_teardown_failure() {
    static const char msg[] =
        "[halberd] runtime teardown failed after quit was requested; exiting with the requested code\n";
#if defined(_WIN32)
    (void)!_write(g_log_fd, msg, static_cast<unsigned>(sizeof(msg) - 1));
    Sleep(100);
#else
    (void)!write(g_log_fd, msg, sizeof(msg) - 1);
    struct timespec ts{0, 100 * 1000 * 1000};
    nanosleep(&ts, nullptr);
#endif
    halberd::portable_finish();
    halberd::online::shut_down();
    halberd::restart_if_requested();
    _exit(halberd::exit_code());
}

void on_teardown_signal(int) {
    exit_after_teardown_failure();
}

// Teardown can also stall rather than fail: RT64's shader compilation
// threads can miss their stop signal (its CompilationThread clears the
// running flag without holding the queue mutex), and the graphics thread
// then joins one forever while the game has already quit -- seen once in
// about 200 coverage runs. RT64 is used unmodified, so bound the whole
// teardown instead. A normal shutdown takes well under a second.
constexpr auto kTeardownLimit = std::chrono::seconds(10);

void arm_teardown_guard() {
    std::set_terminate(exit_after_teardown_failure);
    std::signal(SIGSEGV, on_teardown_signal);
    std::signal(SIGABRT, on_teardown_signal);
#ifdef SIGBUS
    std::signal(SIGBUS, on_teardown_signal);
#endif
    std::thread([] {
        std::this_thread::sleep_for(kTeardownLimit);
        fprintf(stderr, "[halberd] runtime teardown timed out (%lld s after quit was requested)\n",
                static_cast<long long>(kTeardownLimit.count()));
        fflush(stderr);
        exit_after_teardown_failure();
    }).detach();
}

// Before quit is requested, a crash is reported to the player instead of
// the window just vanishing: a message box saying where the log is (the
// teardown guard above replaces this once quit has been requested).
char g_crash_text[1024] = "HALBERD stopped unexpectedly.";

std::filesystem::path g_crash_data_dir;

// crash-report.txt in the data directory: what happened, then the log so
// far. Opened in a text window (Notepad, TextEdit, the desktop's editor) so
// the player can copy it; false if it could not be written or shown.
#if defined(_WIN32)
// Windows: the crashing process may have a corrupted heap, so nothing here
// allocates or uses the C runtime's files. Everything is prepared when the
// reporter is armed; on a crash the line goes to the log with WriteFile,
// and only when HALBERD was not started by Play HALBERD.bat (which makes
// the report itself, from outside) is the log copied to crash-report.txt
// and opened in Notepad.
HANDLE g_log_handle = INVALID_HANDLE_VALUE;
wchar_t g_log_wpath[1024] = L"";
wchar_t g_report_wpath[1024] = L"";
wchar_t g_notepad_cmd[1100] = L"";
bool g_report_window = false;

void raw_log(const char* text) {
    if (g_log_handle != INVALID_HANDLE_VALUE && g_log_handle != nullptr) {
        DWORD written = 0;
        WriteFile(g_log_handle, text, static_cast<DWORD>(strlen(text)), &written, nullptr);
    }
}

// "thread 1234 "RT64 Shader"": the id and the name the thread gave itself
// (GetThreadDescription, Windows 10 1607 and later).
void thread_label(char* out, size_t size) {
    using GetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    static const auto get_description = reinterpret_cast<GetThreadDescriptionFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));
    const unsigned long id = GetCurrentThreadId();
    PWSTR name = nullptr;
    char narrow[96] = "";
    if (get_description != nullptr && SUCCEEDED(get_description(GetCurrentThread(), &name)) && name != nullptr) {
        WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
        LocalFree(name);
    }
    if (narrow[0] != 0) {
        snprintf(out, size, "thread %lu \"%s\"", id, narrow);
    } else {
        snprintf(out, size, "thread %lu", id);
    }
}

// A C++ exception being thrown (Windows code 0xE06D7363): the thrown type
// and, for a std::exception, what() -- read from the MSVC exception ABI's
// x64 throw information (image-relative offsets). False if it is not one.
struct EhTypeDescriptor {
    const void* vftable;
    void* spare;
    char name[1];
};
struct EhCatchableType {
    unsigned properties;
    int type;
    int mdisp;
    int pdisp;
    int vdisp;
    int size_or_offset;
    int copy_function;
};
struct EhCatchableTypeArray {
    int count;
    int types[1];
};
struct EhThrowInfo {
    unsigned attributes;
    int unwind;
    int forward_compat;
    int catchable_types;
};
constexpr DWORD kCppExceptionCode = 0xE06D7363;

bool describe_cpp_exception(const EXCEPTION_RECORD* record, char* out, size_t size, bool* thread_end) {
    *thread_end = false;
    if (record->ExceptionCode != kCppExceptionCode || record->NumberParameters < 4 ||
        record->ExceptionInformation[0] < 0x19930520 || record->ExceptionInformation[0] > 0x19930522) {
        return false;
    }
    const uintptr_t object = record->ExceptionInformation[1];
    const auto* info = reinterpret_cast<const EhThrowInfo*>(record->ExceptionInformation[2]);
    const uintptr_t base = record->ExceptionInformation[3];
    if (info == nullptr || base == 0 || info->catchable_types == 0) {
        snprintf(out, size, "C++ exception (rethrown or of unknown type)");
        return true;
    }
    const auto* types = reinterpret_cast<const EhCatchableTypeArray*>(base + info->catchable_types);
    const char* type_name = "?";
    const char* what = nullptr;
    for (int i = 0; i < types->count; i++) {
        const auto* type = reinterpret_cast<const EhCatchableType*>(base + types->types[i]);
        if (type->type == 0) {
            continue;
        }
        const auto* descriptor = reinterpret_cast<const EhTypeDescriptor*>(base + type->type);
        if (i == 0) {
            type_name = descriptor->name;
        }
        if (strcmp(descriptor->name, ".?AVexception@std@@") == 0 && type->pdisp < 0 && object != 0) {
            what = reinterpret_cast<const std::exception*>(object + type->mdisp)->what();
        }
    }
    // ultramodern ends game threads by throwing thread_terminated: normal.
    *thread_end = strstr(type_name, "thread_terminated@ultramodern") != nullptr;
    if (what != nullptr) {
        snprintf(out, size, "C++ exception %s: %s", type_name, what);
    } else {
        snprintf(out, size, "C++ exception %s", type_name);
    }
    return true;
}

bool write_and_open_crash_report(const char*) {
    if (!g_report_window || g_log_wpath[0] == 0) {
        return false;
    }
    // Not CopyFileW: it can refuse a file this process still has open for
    // writing. A static buffer keeps this off the heap.
    static char buffer[64 * 1024];
    HANDLE from = CreateFileW(g_log_wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (from == INVALID_HANDLE_VALUE) {
        return false;
    }
    HANDLE to = CreateFileW(g_report_wpath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (to == INVALID_HANDLE_VALUE) {
        CloseHandle(from);
        return false;
    }
    DWORD got = 0;
    while (ReadFile(from, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
        DWORD put = 0;
        if (!WriteFile(to, buffer, got, &put, nullptr) || put != got) {
            break;
        }
    }
    CloseHandle(from);
    CloseHandle(to);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, g_notepad_cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#else
bool write_and_open_crash_report(const char* what) {
    if (g_crash_data_dir.empty()) {
        return false;
    }
    const std::filesystem::path report = g_crash_data_dir / "crash-report.txt";
    const std::filesystem::path log = g_crash_data_dir / "halberd.log";
#if defined(_WIN32)
    FILE* out = _wfopen(report.c_str(), L"wb");
#else
    FILE* out = fopen(report.c_str(), "wb");
#endif
    if (out == nullptr) {
        return false;
    }
    std::time_t now = std::time(nullptr);
    char when[64] = "?";
    std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    fprintf(out, "HALBERD crash report -- copy all of this into a bug report.\r\n\r\n");
    fprintf(out, "halberd-recomp %s, %s\r\n%s\r\n\r\n--- halberd.log ---\r\n", halberd::kVersion, when, what);
#if defined(_WIN32)
    FILE* in = _wfopen(log.c_str(), L"rb");
#else
    FILE* in = fopen(log.c_str(), "rb");
#endif
    if (in != nullptr) {
        // The last 256 KiB is plenty and keeps the window quick to open.
        if (fseek(in, 0, SEEK_END) == 0) {
            const long size = ftell(in);
            fseek(in, size > 262144 ? size - 262144 : 0, SEEK_SET);
        }
        char buf[8192];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
#if defined(_WIN32)
            // Notepad wants CRLF line ends.
            for (size_t i = 0; i < n; i++) {
                if (buf[i] == '\n') fputc('\r', out);
                fputc(buf[i], out);
            }
#else
            fwrite(buf, 1, n, out);
#endif
        }
        fclose(in);
    } else {
        fprintf(out, "(no halberd.log: the log went to the console)\r\n");
    }
    fclose(out);
#if defined(_WIN32)
    std::wstring cmd = L"notepad.exe \"" + report.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
#if defined(__APPLE__)
    const char* argv[] = {"open", "-t", report.c_str(), nullptr};
#else
    const char* argv[] = {"xdg-open", report.c_str(), nullptr};
#endif
    pid_t pid = 0;
    return posix_spawnp(&pid, argv[0], nullptr, nullptr, const_cast<char* const*>(argv), environ) == 0;
#endif
}
#endif

// Ends the program after a crash. On Windows, TerminateProcess: ExitProcess
// (which _exit uses) first runs every DLL's shutdown code, and after a crash
// that can wait forever on a lock the crashed thread held, leaving a hung
// window instead of a report. The exit code is what Play HALBERD.bat shows.
[[noreturn]] void crash_exit(unsigned code) {
#if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), code);
#endif
    _exit(static_cast<int>(code));
}

#if defined(_WIN32)
void log_stack_scan(const CONTEXT* context);
#endif

void report_crash(const char* what, const void* context = nullptr) {
    if (halberd::quit_requested()) {
        exit_after_teardown_failure();  // shutting down: no message, see above
    }
    // One report: a second thread crashing meanwhile waits for the first to
    // finish it and end the program.
    static std::atomic<bool> reporting{false};
    if (reporting.exchange(true)) {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    char line[900];
#if defined(_WIN32)
    char thread[160];
    thread_label(thread, sizeof(thread));
    snprintf(line, sizeof(line), "[halberd] crash: %s (%s)\n", what, thread);
    raw_log(line);
    if (context != nullptr) {
        log_stack_scan(static_cast<const CONTEXT*>(context));
    }
    write_and_open_crash_report(what);  // nothing more: the heap may be broken
#else
    (void)context;
    snprintf(line, sizeof(line), "[halberd] crash: %s\n", what);
    (void)!write(g_log_fd, line, strlen(line));
    halberd::write_memory(nullptr);  // (a test's HALBERD_LIST_DUMP only)
    if (halberd::dialogs_allowed() && !write_and_open_crash_report(what)) {
        char text[1400];
        snprintf(text, sizeof(text), "%s\n\n%s", g_crash_text, what);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Kirby 64 (HALBERD recomp)", text, nullptr);
    }
#endif
}

// The calling thread's own registers, for the stack scan in the report.
#if defined(_WIN32)
#define HALBERD_HERE(context) \
    CONTEXT context##_storage{};  \
    RtlCaptureContext(&context##_storage); \
    const void* context = &context##_storage
#else
#define HALBERD_HERE(context) const void* context = nullptr
#endif

[[noreturn]] void on_unexpected_terminate() {
    char what[600] = "std::terminate was called with no exception in flight.";
    if (std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            snprintf(what, sizeof(what), "An uncaught C++ exception ended a thread: %s", ex.what());
        } catch (...) {
            snprintf(what, sizeof(what), "An uncaught C++ exception (not a std::exception) ended a thread.");
        }
    }
    HALBERD_HERE(context);
    report_crash(what, context);
    crash_exit(70);
}

#if defined(_WIN32)
// Names the code at `ip`: a recompiled game function, or module+offset.
// True if it is HALBERD's own (the program or the recompiled code).
bool describe_windows_address(void* ip, char* where, size_t size) {
    if (halberd::game_code_describe(ip, where, size)) {
        return true;
    }
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(ip), &module) && module != nullptr) {
        GetModuleFileNameA(module, name, sizeof(name));
    }
    const char* base = strrchr(name, '\\');
    snprintf(where, size, "%s+0x%llx", base != nullptr ? base + 1 : name,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ip) - reinterpret_cast<uintptr_t>(module)));
    return module != nullptr && module == GetModuleHandleA(nullptr);
}

LONG WINAPI on_unhandled_exception(EXCEPTION_POINTERS* info) {
    char where[320];
    describe_windows_address(info->ExceptionRecord->ExceptionAddress, where, sizeof(where));
    char what[480];
    snprintf(what, sizeof(what), "Windows exception 0x%08lX in %s, thread %lu (unhandled).",
             static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode), where,
             static_cast<unsigned long>(GetCurrentThreadId()));
    report_crash(what, info->ContextRecord);
    crash_exit(static_cast<unsigned>(info->ExceptionRecord->ExceptionCode));
}
#endif

void on_abort_signal(int) {
    HALBERD_HERE(context);
    report_crash("abort() was called (an uncaught C++ exception on a thread ends this way too; "
                 "see the C++ exception lines above, if any).",
                 context);
    crash_exit(70);
}

#if !defined(_WIN32)
// Where the program was: the instruction's address and, in recompiled game
// code, its function and the recompiled functions whose code addresses are
// on the stack, newest first (stale ones show up too).
void on_fault_signal(int sig, siginfo_t* info, void* context) {
    uintptr_t pc = 0, sp = 0;
#if defined(__linux__) && defined(__x86_64__)
    const auto* uc = static_cast<const ucontext_t*>(context);
    pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
    sp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
#elif defined(__APPLE__) && defined(__aarch64__)
    const auto* uc = static_cast<const ucontext_t*>(context);
    pc = static_cast<uintptr_t>(__darwin_arm_thread_state64_get_pc(uc->uc_mcontext->__ss));
#endif
    (void)context;
    char where[200] = "the program";
    if (pc != 0 && !halberd::game_code_describe(reinterpret_cast<const void*>(pc), where, sizeof(where))) {
        // (The file it is in and how far, which stays the same from run to run.)
        Dl_info in{};
        if (dladdr(reinterpret_cast<const void*>(pc), &in) != 0 && in.dli_fname != nullptr) {
            const char* name = std::strrchr(in.dli_fname, '/');
            snprintf(where, sizeof(where), "%s+0x%zx", name != nullptr ? name + 1 : in.dli_fname,
                     static_cast<size_t>(pc - reinterpret_cast<uintptr_t>(in.dli_fbase)));
        } else {
            snprintf(where, sizeof(where), "code at %p", reinterpret_cast<void*>(pc));
        }
    }
    char what[400];
    snprintf(what, sizeof(what), "Signal %d (%s) at address %p, in %s.", sig,
             sig == SIGSEGV ? "segmentation fault" : sig == SIGBUS ? "bus error" : sig == SIGILL ? "illegal instruction"
                                                                      : "arithmetic error",
             info != nullptr ? info->si_addr : nullptr, where);
    report_crash(what);
    if (sp != 0) {
        char line[300];
        int found = 0;
        for (uintptr_t p = sp & ~uintptr_t{7}; p < sp + 16 * 1024 && found < 16; p += 8) {
            const uintptr_t v = *reinterpret_cast<const uintptr_t*>(p);
            if (!halberd::game_code_describe(reinterpret_cast<const void*>(v), where, sizeof(where))) continue;
            const int n = snprintf(line, sizeof(line), "[halberd]   [sp+0x%zx] %s\n", static_cast<size_t>(p - sp), where);
            (void)!write(g_log_fd, line, static_cast<size_t>(std::min<int>(n, sizeof(line) - 1)));
            found++;
        }
    }
    crash_exit(70);
}
#endif

#if defined(_WIN32)
// Logs the code addresses found on the crashed thread's stack: return
// addresses into recompiled game functions and into the program's code,
// newest first. A heuristic (stale values show up too), but it shows what
// the game was doing. No heap.
void log_stack_scan(const CONTEXT* context) {
    ULONG_PTR low = 0;
    ULONG_PTR high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const uintptr_t sp = static_cast<uintptr_t>(context->Rsp) & ~uintptr_t{7};
    if (sp < low || sp >= high) {
        return;
    }
    const auto* image = reinterpret_cast<const unsigned char*>(GetModuleHandleA(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
        image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
    auto in_program_code = [&](uintptr_t v) {
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
            const uintptr_t begin = reinterpret_cast<uintptr_t>(image) + sections[i].VirtualAddress;
            if ((sections[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 && v >= begin &&
                v < begin + sections[i].Misc.VirtualSize) {
                return true;
            }
        }
        return false;
    };
    char line[2400];
    int len = snprintf(line, sizeof(line), "[halberd] stack (code addresses on it, newest first):\n");
    int found = 0;
    for (uintptr_t p = sp; p + 8 <= high && p < sp + 256 * 1024 && found < 32; p += 8) {
        const uintptr_t v = *reinterpret_cast<const uintptr_t*>(p);
        char where[200];
        if (!halberd::game_code_describe(reinterpret_cast<const void*>(v), where, sizeof(where))) {
            if (!in_program_code(v)) {
                continue;
            }
            snprintf(where, sizeof(where), "halberd-recomp.exe+0x%llx",
                     static_cast<unsigned long long>(v - reinterpret_cast<uintptr_t>(image)));
        }
        const int n = snprintf(line + len, sizeof(line) - len, "  [rsp+0x%llx] %s\n",
                               static_cast<unsigned long long>(p - sp), where);
        if (n < 0 || n >= static_cast<int>(sizeof(line)) - len) {
            break;
        }
        len += n;
        found++;
    }
    raw_log(line);
}

// Whether recompiled game code is on this thread's stack.
bool called_by_game_code(const CONTEXT* context) {
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const uintptr_t sp = static_cast<uintptr_t>(context->Rsp) & ~uintptr_t{7};
    char where[200];
    for (uintptr_t p = sp; sp >= low && p + 8 <= high && p < sp + 16 * 1024; p += 8) {
        if (halberd::game_code_describe(*reinterpret_cast<const void* const*>(p), where, sizeof(where))) return true;
    }
    return false;
}

// A vectored handler sees an exception before Windows walks the stack for a
// handler. That walk cannot get through recompiled code (it has no unwind
// tables), so for a fault on a game thread the unhandled-exception filter
// above is never reached; this reports it instead. Only faults in
// HALBERD's own code (the program, the recompiled code and mods') are reported;
// other modules (drivers) may handle their own.
LONG CALLBACK on_vectored_exception(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code == kCppExceptionCode) {
        // Logged as it is thrown: an uncaught one ends the program through
        // std::terminate and abort(), which can no longer say what it was.
        char what[600];
        bool thread_end = false;
        if (describe_cpp_exception(info->ExceptionRecord, what, sizeof(what), &thread_end) && !thread_end) {
            static LONG logged = 0;
            const LONG n = InterlockedIncrement(&logged);
            if (n <= 100) {
                char thread[160];
                thread_label(thread, sizeof(thread));
                char line[900];
                snprintf(line, sizeof(line), "[halberd] note: %s, thrown on %s\n", what, thread);
                raw_log(line);
                if (n <= 12) {
                    log_stack_scan(info->ContextRecord);
                }
            }
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_STACK_OVERFLOW:
        case EXCEPTION_DATATYPE_MISALIGNMENT:
        case EXCEPTION_IN_PAGE_ERROR:
            break;
        default:
            return EXCEPTION_CONTINUE_SEARCH;
    }
    char where[320];
    bool own = describe_windows_address(info->ExceptionRecord->ExceptionAddress, where, sizeof(where));
    if (!own && where[0] == '?' && called_by_game_code(info->ContextRecord)) {
        own = true;  // (in no module: a mod's code)
        snprintf(where, sizeof(where), "a mod's code (%p)", info->ExceptionRecord->ExceptionAddress);
    }
    if (!own) {
        static LONG logged = 0;
        if (InterlockedIncrement(&logged) <= 20) {
            char line[400];
            snprintf(line, sizeof(line), "[halberd] note: exception 0x%08lX in %s (left to that module)\n",
                     static_cast<unsigned long>(code), where);
            raw_log(line);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    char what[600];
    if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR kind = info->ExceptionRecord->ExceptionInformation[0];
        snprintf(what, sizeof(what), "Windows exception 0x%08lX (%s address 0x%llx) in %s, thread %lu.",
                 static_cast<unsigned long>(code), kind == 0 ? "reading" : kind == 1 ? "writing" : "executing",
                 static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]), where,
                 static_cast<unsigned long>(GetCurrentThreadId()));
    } else {
        snprintf(what, sizeof(what), "Windows exception 0x%08lX in %s, thread %lu.", static_cast<unsigned long>(code),
                 where, static_cast<unsigned long>(GetCurrentThreadId()));
    }
    report_crash(what, info->ContextRecord);
    crash_exit(static_cast<unsigned>(code));
}
#endif

void arm_crash_reporter(const std::filesystem::path& data_dir) {
    g_crash_data_dir = data_dir;
    fflush(stderr);
#if defined(_WIN32)
    g_log_fd = _fileno(stderr) >= 0 ? _fileno(stderr) : 2;
    g_log_handle = reinterpret_cast<HANDLE>(_get_osfhandle(g_log_fd));
    {
        const std::wstring log = (data_dir / "halberd.log").wstring();
        const std::wstring report = (data_dir / "crash-report.txt").wstring();
        const std::wstring cmd = L"notepad.exe \"" + report + L"\"";
        if (log.size() < 1000 && report.size() < 1000 && cmd.size() < 1090) {
            wcscpy_s(g_log_wpath, log.c_str());
            wcscpy_s(g_report_wpath, report.c_str());
            wcscpy_s(g_notepad_cmd, cmd.c_str());
        }
        const char* launcher = std::getenv("HALBERD_LAUNCHER");
        g_report_window = halberd::dialogs_allowed() && !(launcher != nullptr && launcher[0] == '1');
    }
#else
    g_log_fd = fileno(stderr) >= 0 ? fileno(stderr) : 2;
#endif
    snprintf(g_crash_text, sizeof(g_crash_text),
             "HALBERD stopped unexpectedly. The details are in halberd.log in %s -- "
             "please send that file with a bug report.",
             data_dir.string().c_str());
    std::set_terminate(on_unexpected_terminate);
    std::signal(SIGABRT, on_abort_signal);
#if !defined(_WIN32)
    struct sigaction action {};
    action.sa_sigaction = on_fault_signal;
    action.sa_flags = SA_SIGINFO;
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE}) sigaction(sig, &action, nullptr);
#endif
#if defined(_WIN32)
    SetUnhandledExceptionFilter(on_unhandled_exception);
    AddVectoredExceptionHandler(1, on_vectored_exception);
#endif
}

} // namespace

void halberd::fatal_error(const std::string& message) {
    HALBERD_HERE(context);
    report_crash(message.c_str(), context);
    crash_exit(70);
}

void halberd::install_thread_crash_handlers() {
    if (!quit_requested()) {
        std::set_terminate(on_unexpected_terminate);
    }
#if defined(_WIN32)
    // Room for the crash handler if this thread's stack ever runs out.
    ULONG guarantee = 64 * 1024;
    SetThreadStackGuarantee(&guarantee);
#endif
}

namespace {

// With nowhere for output to go -- a windowed Windows build started from
// Explorer or a launcher (no console, no redirection), or a macOS app
// started from Finder (stdout is /dev/null) -- the log goes to halberd.log
// in the data directory (the two runs before keep theirs as halberd.1.log
// and halberd.2.log). Output that is a
// terminal, a pipe or a file is left alone, except under RecompLauncher
// (RECOMPLAUNCHER=1): its crash report sends the newest .log in the data
// folder, so the log always goes there.
void log_to_file_without_output(const std::filesystem::path& data_dir) {
    const char* launcher = std::getenv("RECOMPLAUNCHER");
    const bool under_launcher = launcher != nullptr && std::strcmp(launcher, "1") == 0;
#if defined(_WIN32)
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!under_launcher && h != nullptr && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) {
        return;
    }
#else
    struct stat st{};
    if (!under_launcher &&
        (isatty(STDOUT_FILENO) || fstat(STDOUT_FILENO, &st) != 0 || !S_ISCHR(st.st_mode))) {
        return;  // a terminal, a pipe or a file (or no fd at all: leave it)
    }
#endif
    std::error_code ec;
    std::filesystem::create_directories(data_dir, ec);
    const std::filesystem::path log = data_dir / "halberd.log";
    // The two runs before keep theirs: halberd.1.log, then halberd.2.log.
    std::filesystem::remove(data_dir / "halberd.2.log", ec);
    std::filesystem::rename(data_dir / "halberd.1.log", data_dir / "halberd.2.log", ec);
    std::filesystem::rename(log, data_dir / "halberd.1.log", ec);
    // stderr shares stdout's open file, so both write at one position: two
    // separate opens would each keep their own, and overwrite each other.
#if defined(_WIN32)
    if (_wfreopen(log.c_str(), L"w", stdout) == nullptr) {
        return;
    }
    _wfreopen(log.c_str(), L"a", stderr);  // gives stderr a descriptor
    if (_fileno(stdout) >= 0 && _fileno(stderr) >= 0) {
        _dup2(_fileno(stdout), _fileno(stderr));
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
#else
    if (std::freopen(log.c_str(), "w", stdout) == nullptr) {
        return;
    }
    fflush(stderr);
    dup2(fileno(stdout), STDERR_FILENO);
    setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
    setvbuf(stderr, nullptr, _IONBF, 0);
}

// One log line a minute with the program's memory use, so a crash after a
// while shows whether memory was running away.
void log_memory_now_and_then() {
    using clock = std::chrono::steady_clock;
    static const clock::time_point started = clock::now();
    static clock::time_point next = started + std::chrono::minutes(1);
    const clock::time_point now = clock::now();
    if (now < next) {
        return;
    }
    next = now + std::chrono::minutes(1);
    const long minutes = static_cast<long>(std::chrono::duration_cast<std::chrono::minutes>(now - started).count());
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof(counters))) {
        fprintf(stdout, "[halberd] after %ld min: memory %zu MB private, %zu MB in use, %lu handles\n", minutes,
                static_cast<size_t>(counters.PrivateUsage >> 20), static_cast<size_t>(counters.WorkingSetSize >> 20),
                [] {
                    DWORD handles = 0;
                    GetProcessHandleCount(GetCurrentProcess(), &handles);
                    return static_cast<unsigned long>(handles);
                }());
    }
#elif defined(__linux__)
    if (FILE* statm = std::fopen("/proc/self/statm", "r")) {
        unsigned long total = 0;
        unsigned long resident = 0;
        if (std::fscanf(statm, "%lu %lu", &total, &resident) == 2) {
            const unsigned long page_kb = static_cast<unsigned long>(sysconf(_SC_PAGESIZE)) / 1024;
            fprintf(stdout, "[halberd] after %ld min: memory %lu MB in use\n", minutes, resident * page_kb / 1024);
        }
        std::fclose(statm);
    }
#else
    fprintf(stdout, "[halberd] after %ld min\n", minutes);
#endif
    fflush(stdout);
}

bool g_game_pending = false;
bool g_quit_sent = false;
bool g_pads_opened = false;
std::chrono::steady_clock::time_point g_started_at;

// Main thread, about once a millisecond, for the life of the process.
void update_gfx(void*) {
    halberd::test_pads_update();
    log_memory_now_and_then();
    if (SDL_Window* w = halberd::window()) {
        int ww = 0;
        int wh = 0;
        SDL_GetWindowSize(w, &ww, &wh);
        halberd::note_window_size(ww, wh);
    }

    // The game has no use for the mouse: its pointer is hidden over the
    // window two seconds after it last moved, and shown again on movement.
    static auto last_mouse_motion = std::chrono::steady_clock::now();
    static bool cursor_shown = true;

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            halberd::request_quit(0, "window closed");
        }
        if (ev.type == SDL_MOUSEMOTION) {
            last_mouse_motion = std::chrono::steady_clock::now();
            if (!cursor_shown) {
                SDL_ShowCursor(SDL_ENABLE);
                cursor_shown = true;
            }
        }
        halberd::audio_handle_event(ev);
        halberd::input_handle_event(ev);
    }
#if defined(_WIN32)
    if (g_alt_enter.exchange(false)) {  // (alt_enter_hook) as the key itself would come
        SDL_Event key{};
        key.type = SDL_KEYDOWN;
        key.key.state = SDL_PRESSED;
        key.key.keysym.scancode = SDL_SCANCODE_RETURN;
        key.key.keysym.sym = SDLK_RETURN;
        key.key.keysym.mod = KMOD_LALT;
        halberd::input_handle_event(key);
        key.type = SDL_KEYUP;
        key.key.state = SDL_RELEASED;
        halberd::input_handle_event(key);
    }
#endif
    // The in-game menu takes the mouse: the pointer stays while it is open.
    if (halberd::menu_open()) {
        last_mouse_motion = std::chrono::steady_clock::now();
        if (!cursor_shown) {
            SDL_ShowCursor(SDL_ENABLE);
            cursor_shown = true;
        }
    }
    if (cursor_shown && std::chrono::steady_clock::now() - last_mouse_motion > std::chrono::seconds(2)) {
        SDL_ShowCursor(SDL_DISABLE);
        cursor_shown = false;
    }

    // Fullscreen switched in the menu.
    halberd::menu_main_thread();
    if (bool want_fullscreen = false; halberd::menu_take_fullscreen_request(want_fullscreen)) {
        SDL_Window* w = halberd::window();
        const bool is_fullscreen = w != nullptr && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
        if (w != nullptr && is_fullscreen != want_fullscreen) {
            halberd::toggle_fullscreen();
        }
    }

    // Window size picked in the menu (when fullscreen, SDL keeps it for
    // when the window comes back).
    if (int ww = 0, wh = 0; halberd::menu_take_window_size_request(ww, wh)) {
        if (SDL_Window* w = halberd::window(); w != nullptr) {
            SDL_SetWindowSize(w, ww, wh);
            if ((SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) == 0) {
                SDL_SetWindowPosition(w, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
            }
            fprintf(stdout, "[halberd] window size %dx%d\n", ww, wh);
            fflush(stdout);
        }
    }

    // Report window mode changes (hotkey, --fullscreen, or the window
    // manager) as SDL sees them.
    if (SDL_Window* w = halberd::window(); w != nullptr) {
        static int last_fullscreen = -1;
        int fs = (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
        if (fs != last_fullscreen) {
            if (last_fullscreen != -1) {
                int ww = 0;
                int wh = 0;
                SDL_GetWindowSize(w, &ww, &wh);
                fprintf(stdout, "[halberd] window is %s (%dx%d)\n", fs ? "fullscreen" : "windowed", ww, wh);
            }
            last_fullscreen = fs;
        }
    }

    // Controllers already plugged in are opened before the game boots, so
    // its one-time controller count (osContInit) includes them.
    if (!g_pads_opened) {
        g_pads_opened = true;
        halberd::input_open_connected_pads();
    }

    if (g_game_pending) {
        g_game_pending = false;
        fprintf(stdout, "[halberd] starting %s\n", halberd::kDisplayName);
        fflush(stdout);
        halberd::mods_before_game();
        recomp::start_game(halberd::kGameId, "");
    }
    if (halberd::mods_retry_start()) {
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
        halberd::filters::quitting();  // a clean exit: the filters' crash markers go (shader_filters.cpp)
        arm_teardown_guard();
        ultramodern::quit();
    }
}

// ------------------------------------------------------------ other callbacks

void message_box(const char* msg) {
    fprintf(stderr, "[halberd] %s\n", msg);
    fflush(stderr);
    if (halberd::mods_load_failed(msg)) {
        return;
    }
    halberd::show_error(msg);
}

void on_vi() {
    halberd::input_on_vi();
    if (!halberd::online::shared_game()) halberd::cheats_apply_ram(halberd::rdram_now());  // (that one by its steps: online_sync.cpp)
}

std::string thread_name(const OSThread* t) {
    return halberd::game_thread_name(t);
}

// ultramodern's view of the [window] / [graphics] settings. ultramodern
// itself uses the window mode and refresh rate; the RT64 context maps the
// rest, and then applies the full settings on top (rt64_context.cpp,
// "USER SETTINGS"), since this struct cannot express all of them.
ultramodern::renderer::GraphicsConfig graphics_config_from_settings(const halberd::Settings& s, bool fullscreen) {
    namespace um = ultramodern::renderer;
    um::GraphicsConfig gfx{};
    gfx.developer_mode = std::getenv("HALBERD_RT64_DEVELOPER") != nullptr;
    switch (s.resolution) {
        case halberd::ResolutionMode::Window: gfx.res_option = um::Resolution::Auto; break;
        case halberd::ResolutionMode::Original: gfx.res_option = um::Resolution::Original; break;
        case halberd::ResolutionMode::Manual: gfx.res_option = um::Resolution::Original2x; break;
    }
    gfx.wm_option = fullscreen ? um::WindowMode::Fullscreen : um::WindowMode::Windowed;
    gfx.hr_option = um::HUDRatioMode::Original;
    switch (s.api) {
        case halberd::GfxApi::Auto: gfx.api_option = um::GraphicsApi::Auto; break;
        case halberd::GfxApi::Vulkan: gfx.api_option = um::GraphicsApi::Vulkan; break;
        case halberd::GfxApi::D3D12: gfx.api_option = um::GraphicsApi::D3D12; break;
        case halberd::GfxApi::Metal: gfx.api_option = um::GraphicsApi::Metal; break;
    }
    switch (s.aspect_ratio) {
        case halberd::AspectMode::Original: gfx.ar_option = um::AspectRatio::Original; break;
        case halberd::AspectMode::Expand: gfx.ar_option = um::AspectRatio::Expand; break;
        case halberd::AspectMode::Manual: gfx.ar_option = um::AspectRatio::Manual; break;
    }
    switch (s.msaa) {
        case halberd::Msaa::None: gfx.msaa_option = um::Antialiasing::None; break;
        case halberd::Msaa::X2: gfx.msaa_option = um::Antialiasing::MSAA2X; break;
        case halberd::Msaa::X4: gfx.msaa_option = um::Antialiasing::MSAA4X; break;
        case halberd::Msaa::X8: gfx.msaa_option = um::Antialiasing::MSAA8X; break;
    }
    switch (s.refresh_rate) {
        case halberd::RefreshMode::Original: gfx.rr_option = um::RefreshRate::Original; break;
        case halberd::RefreshMode::Display: gfx.rr_option = um::RefreshRate::Display; break;
        case halberd::RefreshMode::Manual: gfx.rr_option = um::RefreshRate::Manual; break;
    }
    switch (s.color_format) {
        case halberd::ColorFormat::Auto: gfx.hpfb_option = um::HighPrecisionFramebuffer::Auto; break;
        case halberd::ColorFormat::Standard: gfx.hpfb_option = um::HighPrecisionFramebuffer::Off; break;
        case halberd::ColorFormat::High: gfx.hpfb_option = um::HighPrecisionFramebuffer::On; break;
    }
    gfx.rr_manual_value = s.refresh_rate_target;
    gfx.ds_option = s.supersampling;
    return gfx;
}

} // namespace

#if defined(__linux__)
extern "C" void gtk_disable_setlocale(void);  // (GTK is here for the file window, nfd_gtk.cpp)
#endif

int main(int argc, char** argv) {
#if defined(__linux__)
    // The system's language, but numbers with a point: settings.toml, the mods'
    // options, online and the shader presets write and read them as text. GTK
    // would switch those to the language's decimal comma when it starts.
    std::setlocale(LC_ALL, "");
    std::setlocale(LC_NUMERIC, "C");
    gtk_disable_setlocale();
#endif
#if defined(_WIN32)
    // The MSVC runtime has no line buffering (_IOLBF is full buffering and
    // rejects a zero size); unbuffered keeps logs in order under a pipe.
    setvbuf(stdout, nullptr, _IONBF, 0);
#else
    setvbuf(stdout, nullptr, _IOLBF, 0);
#endif

    halberd::restart_prepare(argc, argv);
    int exit_now = -1;
    if (!parse_args(argc, argv, exit_now)) {
        return exit_now < 0 ? 2 : exit_now;
    }
    halberd::Options& opt = halberd::options();
    log_to_file_without_output(opt.data_dir);
    arm_crash_reporter(opt.data_dir);
    // Test aid: crash on purpose, to check the crash report window.
    if (const char* c = std::getenv("HALBERD_TEST_CRASH"); c != nullptr && c[0] == '1') {
        fprintf(stdout, "[halberd] HALBERD_TEST_CRASH: crashing on purpose\n");
        fflush(stdout);
        volatile int* volatile nowhere = nullptr;
        *nowhere = 1;
    }
    // Test aid (CI): open the in-game menu from the start.
    if (const char* m = std::getenv("HALBERD_TEST_MENU"); m != nullptr && m[0] == '1') {
        halberd::menu_set_open(true);
    }

    fprintf(stdout, "[halberd] halberd-recomp %s, build %s\n", halberd::kVersion, halberd::kBuild);

    std::error_code ec;
    std::filesystem::create_directories(opt.data_dir, ec);
    if (ec) {
        fprintf(stderr, "halberd-recomp: cannot create data directory %s: %s\n",
                opt.data_dir.string().c_str(), ec.message().c_str());
        return 2;
    }
    fprintf(stdout, "[halberd] data directory: %s\n", opt.data_dir.string().c_str());

    if (opt.check_recompiler) {
        // Everything the game-code build does except reading real code: a
        // blank image recompiles to functions of nops.
        std::vector<uint8_t> blank(32u << 20, 0);
        if (!halberd::rsp_audio_load(blank)) {
            fprintf(stderr, "halberd-recomp: recompiler check failed: audio microcode\n");
            return 3;
        }
        std::string why;
        if (!halberd::game_code_build(std::move(blank), why)) {
            fprintf(stderr, "halberd-recomp: recompiler check failed: %s\n", why.c_str());
            return 3;
        }
        fprintf(stdout, "[halberd] recompiler check passed\n");
        return 0;
    }
    if (opt.check_filters) {
        return halberd::filters::check() ? 0 : 1;  // (shader_filters.cpp)
    }

    halberd::online::session_begin();
    recomp::register_config_path(halberd::online::state_dir());

    halberd::load_settings(opt.settings_path);
    halberd::online::session_settings();
    halberd::cheats_load();
    halberd::mods_prepare();
    halberd::filters::load();          // (shader_filters.cpp)
    halberd::texture_upscale_init();   // (texture_upscale.cpp)
    const halberd::Settings& settings = halberd::settings();
    fprintf(stdout, "[halberd] settings in effect: %s\n", halberd::settings_summary().c_str());

    if (!opt.renderer_test) {
        std::string why;
        std::optional<halberd::RomInfo> rom = halberd::find_rom(why);
        while (!rom) {
            std::optional<std::filesystem::path> picked = halberd::ask_for_rom(why);
            if (!picked) {
                break;
            }
            opt.rom_path = *picked;
            rom = halberd::find_rom(why);
        }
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

        halberd::mods_patch_rom(rom->image);
        halberd::rsp_audio_load(rom->image);
        std::string code_why;
        if (!halberd::game_code_build(std::move(rom->image), code_why)) {
            fprintf(stderr, "halberd-recomp: could not recompile the game code: %s\n", code_why.c_str());
            halberd::show_error("The game code could not be recompiled from the ROM.\n\n" + code_why);
            return 3;
        }
        halberd::register_game_code();
        halberd::register_mod_exports();
        recomp::register_game(halberd::make_game_entry(*rom));
        recomp::RomValidationError err = recomp::select_rom(rom->path, halberd::kGameId);
        if (rom->unpacked) {
            std::error_code rm_ec;
            std::filesystem::remove(rom->path, rm_ec);
        }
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
    halberd::audio_set_device(settings.audio_device);
    halberd::audio_set_volume(static_cast<float>(settings.volume / 100.0));
    halberd::game_audio::set_levels(static_cast<float>(settings.music_volume / 100.0), static_cast<float>(settings.effects_volume / 100.0));
    fprintf(stdout, "[halberd] audio: %s\n", halberd::audio_mode_description());

    ultramodern::renderer::set_graphics_config(graphics_config_from_settings(settings, start_fullscreen()));

    recomp::Configuration cfg{};
    cfg.argc = 0;  // librecomp's own --game parsing is not used: the game is started directly
    cfg.argv = nullptr;
    recomp::Version::from_string(halberd::kVersion, cfg.project_version);  // (mods ask for a minimum)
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
    halberd::portable_finish();
    halberd::online::shut_down();
    halberd::restart_if_requested();
    return halberd::exit_code();
}
