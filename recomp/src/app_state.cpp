// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Process-wide state shared between the main thread, the gfx thread and the
// game threads.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <system_error>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "halberd.hpp"
#include "settings.hpp"

namespace {
halberd::Options g_options;
std::atomic<bool> g_quit_requested{false};
std::atomic<int> g_exit_code{0};
std::atomic<SDL_Window*> g_window{nullptr};
std::atomic<bool> g_renderer_ready{false};
std::mutex g_log_mutex;
halberd::Stats g_stats;
}

halberd::Stats& halberd::stats() {
    return g_stats;
}

halberd::Options& halberd::options() {
    return g_options;
}

std::filesystem::path halberd::executable_dir() {
#if defined(__linux__)
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) {
        return p.parent_path();
    }
#elif defined(_WIN32)
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n > 0 && n < std::size(buf)) {
        return std::filesystem::path(buf).parent_path();
    }
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0) {
        std::error_code ec;
        auto p = std::filesystem::canonical(buf, ec);
        return ec ? std::filesystem::path(buf).parent_path() : p.parent_path();
    }
#endif
    return std::filesystem::current_path();
}

std::filesystem::path halberd::default_data_dir() {
    if (const char* d = std::getenv("HALBERD_DATA_DIR"); d != nullptr && d[0] != '\0') {
        return d;
    }
    // RecompLauncher's per-game data folder ({install}/recompdata).
    if (const char* d = std::getenv("RECOMPLAUNCHER_DATA"); d != nullptr && d[0] != '\0') {
        return d;
    }
    // Portable mode: a portable.txt next to the program keeps everything in
    // halberd-data/ beside it.
    std::filesystem::path beside = executable_dir();
#if defined(__linux__)
    // (an AppImage runs from a read-only mount; $APPIMAGE is the file itself)
    if (const char* image = std::getenv("APPIMAGE"); image != nullptr && image[0] != '\0') {
        beside = std::filesystem::path(image).parent_path();
    }
#elif defined(__APPLE__)
    // (HALBERD.app/Contents/MacOS: beside the app, not inside it)
    if (beside.filename() == "MacOS" && beside.parent_path().filename() == "Contents") {
        beside = beside.parent_path().parent_path().parent_path();
    }
#endif
    std::error_code ec;
    if (std::filesystem::exists(beside / "portable.txt", ec)) {
        return beside / "halberd-data";
    }
#if defined(_WIN32)
    if (const char* a = std::getenv("APPDATA"); a != nullptr && a[0] != '\0') {
        return std::filesystem::path(a) / "halberd-recomp";
    }
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') {
        return std::filesystem::path(h) / "Library" / "Application Support" / "halberd-recomp";
    }
#endif
    if (const char* x = std::getenv("XDG_DATA_HOME"); x != nullptr && x[0] != '\0') {
        return std::filesystem::path(x) / "halberd-recomp";
    }
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') {
        return std::filesystem::path(h) / ".local" / "share" / "halberd-recomp";
    }
    return executable_dir() / "halberd-data";
}

void halberd::request_quit(int exit_code, const std::string& why) {
    bool expected = false;
    if (g_quit_requested.compare_exchange_strong(expected, true)) {
        g_exit_code.store(exit_code);
        std::lock_guard lock{g_log_mutex};
        fprintf(stdout, "[halberd] quitting (exit code %d): %s\n", exit_code, why.c_str());
        fflush(stdout);
    }
}

bool halberd::quit_requested() {
    return g_quit_requested.load();
}

int halberd::exit_code() {
    return g_exit_code.load();
}

void halberd::set_window(SDL_Window* window) {
    g_window.store(window);
}

SDL_Window* halberd::window() {
    return g_window.load();
}

namespace {
std::atomic<float> g_window_aspect{4.0f / 3.0f};
std::atomic<int> g_window_w{0};
std::atomic<int> g_window_h{0};
}

void halberd::note_window_size(int width, int height) {
    if (width > 0 && height > 0) {
        g_window_w.store(width, std::memory_order_relaxed);
        g_window_h.store(height, std::memory_order_relaxed);
        g_window_aspect.store(static_cast<float>(width) / static_cast<float>(height), std::memory_order_relaxed);
    }
}

void halberd::window_size(int& width, int& height) {
    width = g_window_w.load(std::memory_order_relaxed);
    height = g_window_h.load(std::memory_order_relaxed);
}

namespace {
std::atomic<uint8_t*> g_rdram{nullptr};
constexpr uint32_t kGameStateAddr = 0x800BE4F0;  // gGameState
}

void halberd::note_rdram(uint8_t* rdram) {
    g_rdram.store(rdram);
}

uint8_t* halberd::rdram_now() {
    return g_rdram.load();
}

uint32_t halberd::game_state() {
    const uint8_t* rdram = g_rdram.load();
    if (rdram == nullptr) {
        return 0;
    }
    return *reinterpret_cast<const uint32_t*>(rdram + (kGameStateAddr & 0x00FFFFFF));
}

// [enhancements] cutscenes_4_3, read when a cutscene starts: a change made
// while one plays waits for the next (RT64 widening or narrowing the
// picture mid-movie left the Theater's frame cut and shifted until the end).
namespace {
std::atomic<bool> g_cutscene_4_3{true};
}

void halberd::latch_cutscene_shape() {
    g_cutscene_4_3.store(settings().cutscenes_4_3, std::memory_order_relaxed);
}

bool halberd::widescreen_now() {
    const Settings& s = settings();
    if (s.aspect_ratio == AspectMode::Original) {
        return false;
    }
    return !cutscene_playing() || !g_cutscene_4_3.load(std::memory_order_relaxed);
}

double halberd::widescreen_target() {
    constexpr double kGameAspect = 4.0 / 3.0;
    const Settings& s = settings();
    double target = kGameAspect;
    switch (s.aspect_ratio) {
        case AspectMode::Expand: target = g_window_aspect.load(std::memory_order_relaxed); break;
        case AspectMode::Manual: target = s.aspect_ratio_target; break;
        case AspectMode::Original: break;
    }
    return std::max(target, kGameAspect);
}

float halberd::widescreen_factor() {
    constexpr double kGameAspect = 4.0 / 3.0;  // 320x240, RT64's source ratio
    if (!widescreen_now()) {
        return 1.0f;
    }
    double target = widescreen_target();
    if (settings().remove_black_border) {
        // RT64 widens from the 320 x 228 shown (rt64_context.cpp, border_zoom.cpp).
        target = target * kBorderCropRows / 240.0;
    }
    return target > kGameAspect ? static_cast<float>(target / kGameAspect) : 1.0f;
}

void halberd::note_renderer_ready(const std::string& api, const std::string& device_name) {
    (void)api;
    (void)device_name;
    g_renderer_ready.store(true);
}

bool halberd::renderer_ready() {
    return g_renderer_ready.load();
}
