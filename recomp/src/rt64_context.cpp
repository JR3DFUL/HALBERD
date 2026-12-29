// halberd-recomp: RT64 as ultramodern's renderer.
//
// Adapted from Zelda64Recomp, src/main/rt64_render_context.cpp
//   Copyright (C) Zelda64Recomp contributors
//   https://github.com/Zelda64Recomp/Zelda64Recomp  (GPL-3.0)
// Changes for HALBERD (Copyright (C) 2026 HALBERD contributors):
//   - no texture packs, mods or UI render hooks;
//   - send_dummy_workload(), which the pinned N64ModernRuntime added after
//     Zelda64Recomp's pin, clears the pre-boot framebuffer with a raw RDP list;
//   - logs the graphics API and device name once the device is up;
//   - the window handle per platform follows Zelda64Recomp's RT64Context
//     constructor (Linux SDL_Window*, Windows HWND, macOS NSWindow + layer).
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#ifndef HLSL_CPU
#define HLSL_CPU
#endif
#include "hle/rt64_application.h"

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"
#include "ultramodern/renderer_context.hpp"

#include "halberd.hpp"
#include "menu.hpp"
#include "path_trace.hpp"
#include "picture_packs.hpp"
#include "picture_tap.hpp"
#include "settings.hpp"
#include "shader_filters.hpp"

namespace {

uint8_t DMEM[0x1000];
uint8_t IMEM[0x1000];

uint32_t MI_INTR_REG = 0;
uint32_t DPC_START_REG = 0;
uint32_t DPC_END_REG = 0;
uint32_t DPC_CURRENT_REG = 0;
uint32_t DPC_STATUS_REG = 0;
uint32_t DPC_CLOCK_REG = 0;
uint32_t DPC_BUFBUSY_REG = 0;
uint32_t DPC_PIPEBUSY_REG = 0;
uint32_t DPC_TMEM_REG = 0;

void dummy_check_interrupts() {}

RT64::UserConfiguration::AspectRatio to_rt64(ultramodern::renderer::AspectRatio option) {
    switch (option) {
        case ultramodern::renderer::AspectRatio::Expand: return RT64::UserConfiguration::AspectRatio::Expand;
        case ultramodern::renderer::AspectRatio::Manual: return RT64::UserConfiguration::AspectRatio::Manual;
        case ultramodern::renderer::AspectRatio::Original:
        default: return RT64::UserConfiguration::AspectRatio::Original;
    }
}

RT64::UserConfiguration::Antialiasing to_rt64(ultramodern::renderer::Antialiasing option) {
    switch (option) {
        case ultramodern::renderer::Antialiasing::MSAA2X: return RT64::UserConfiguration::Antialiasing::MSAA2X;
        case ultramodern::renderer::Antialiasing::MSAA4X: return RT64::UserConfiguration::Antialiasing::MSAA4X;
        case ultramodern::renderer::Antialiasing::MSAA8X: return RT64::UserConfiguration::Antialiasing::MSAA8X;
        case ultramodern::renderer::Antialiasing::None:
        default: return RT64::UserConfiguration::Antialiasing::None;
    }
}

RT64::UserConfiguration::RefreshRate to_rt64(ultramodern::renderer::RefreshRate option) {
    switch (option) {
        case ultramodern::renderer::RefreshRate::Display: return RT64::UserConfiguration::RefreshRate::Display;
        case ultramodern::renderer::RefreshRate::Manual: return RT64::UserConfiguration::RefreshRate::Manual;
        case ultramodern::renderer::RefreshRate::Original:
        default: return RT64::UserConfiguration::RefreshRate::Original;
    }
}

RT64::UserConfiguration::InternalColorFormat to_rt64(ultramodern::renderer::HighPrecisionFramebuffer option) {
    switch (option) {
        case ultramodern::renderer::HighPrecisionFramebuffer::On: return RT64::UserConfiguration::InternalColorFormat::High;
        case ultramodern::renderer::HighPrecisionFramebuffer::Off: return RT64::UserConfiguration::InternalColorFormat::Standard;
        case ultramodern::renderer::HighPrecisionFramebuffer::Auto:
        default: return RT64::UserConfiguration::InternalColorFormat::Automatic;
    }
}

void apply_user_config(RT64::Application* app, const ultramodern::renderer::GraphicsConfig& config) {
    switch (config.res_option) {
        default:
        case ultramodern::renderer::Resolution::Auto:
            app->userConfig.resolution = RT64::UserConfiguration::Resolution::WindowIntegerScale;
            app->userConfig.downsampleMultiplier = 1;
            break;
        case ultramodern::renderer::Resolution::Original:
            app->userConfig.resolution = RT64::UserConfiguration::Resolution::Manual;
            app->userConfig.resolutionMultiplier = std::max(config.ds_option, 1);
            app->userConfig.downsampleMultiplier = std::max(config.ds_option, 1);
            break;
        case ultramodern::renderer::Resolution::Original2x:
            app->userConfig.resolution = RT64::UserConfiguration::Resolution::Manual;
            app->userConfig.resolutionMultiplier = 2.0 * std::max(config.ds_option, 1);
            app->userConfig.downsampleMultiplier = std::max(config.ds_option, 1);
            break;
    }

    switch (config.hr_option) {
        default:
        case ultramodern::renderer::HUDRatioMode::Original:
            app->userConfig.extAspectRatio = RT64::UserConfiguration::AspectRatio::Original;
            break;
        case ultramodern::renderer::HUDRatioMode::Clamp16x9:
            app->userConfig.extAspectRatio = RT64::UserConfiguration::AspectRatio::Manual;
            app->userConfig.extAspectTarget = 16.0 / 9.0;
            break;
        case ultramodern::renderer::HUDRatioMode::Full:
            app->userConfig.extAspectRatio = RT64::UserConfiguration::AspectRatio::Expand;
            break;
    }

    app->userConfig.aspectRatio = to_rt64(config.ar_option);
    app->userConfig.antialiasing = to_rt64(config.msaa_option);
    app->userConfig.refreshRate = to_rt64(config.rr_option);
    app->userConfig.refreshRateTarget = config.rr_manual_value;
    app->userConfig.internalColorFormat = to_rt64(config.hpfb_option);
    app->userConfig.displayBuffering = RT64::UserConfiguration::DisplayBuffering::Triple;
}

ultramodern::renderer::SetupResult map_setup_result(RT64::Application::SetupResult r) {
    switch (r) {
        case RT64::Application::SetupResult::Success: return ultramodern::renderer::SetupResult::Success;
        case RT64::Application::SetupResult::DynamicLibrariesNotFound: return ultramodern::renderer::SetupResult::DynamicLibrariesNotFound;
        case RT64::Application::SetupResult::InvalidGraphicsAPI: return ultramodern::renderer::SetupResult::InvalidGraphicsAPI;
        case RT64::Application::SetupResult::GraphicsAPINotFound: return ultramodern::renderer::SetupResult::GraphicsAPINotFound;
        case RT64::Application::SetupResult::GraphicsDeviceNotFound: return ultramodern::renderer::SetupResult::GraphicsDeviceNotFound;
    }
    return ultramodern::renderer::SetupResult::GraphicsDeviceNotFound;
}

ultramodern::renderer::GraphicsApi map_graphics_api(RT64::UserConfiguration::GraphicsAPI api) {
    switch (api) {
        case RT64::UserConfiguration::GraphicsAPI::D3D12: return ultramodern::renderer::GraphicsApi::D3D12;
        case RT64::UserConfiguration::GraphicsAPI::Vulkan: return ultramodern::renderer::GraphicsApi::Vulkan;
        case RT64::UserConfiguration::GraphicsAPI::Metal: return ultramodern::renderer::GraphicsApi::Metal;
        case RT64::UserConfiguration::GraphicsAPI::Automatic:
        default: return ultramodern::renderer::GraphicsApi::Auto;
    }
}

const char* api_name(RT64::UserConfiguration::GraphicsAPI api) {
    switch (api) {
        case RT64::UserConfiguration::GraphicsAPI::D3D12: return "D3D12";
        case RT64::UserConfiguration::GraphicsAPI::Vulkan: return "Vulkan";
        case RT64::UserConfiguration::GraphicsAPI::Metal: return "Metal";
        default: return "Automatic";
    }
}

// ===========================================================================
// USER SETTINGS (app lane) -- settings.toml [window] / [graphics] -> RT64.
//
// Every RT64 option a player can choose in settings.toml is applied here and
// only here. apply_user_settings() runs after apply_user_config() (the
// mapping of ultramodern's GraphicsConfig, which cannot express all of them)
// both at creation and on every config update, so the settings file wins.
// Renderer-correctness choices (enhancementConfig, forced options) belong to
// the code above/below, not in this block.
// ===========================================================================
namespace user_settings {

enum class Stage {
    BeforeSetup,   // constructor, before RT64::Application::setup()
    AfterSetup,    // constructor, after a successful setup()
    ConfigUpdate,  // update_config(), after apply_user_config()
};

// MSAA level RT64 settled on in setup() (it drops to None if the device
// cannot do the requested one); config updates keep it.
RT64::UserConfiguration::Antialiasing g_effective_msaa = RT64::UserConfiguration::Antialiasing::None;

RT64::UserConfiguration::GraphicsAPI api(halberd::GfxApi v) {
    switch (v) {
        case halberd::GfxApi::Vulkan: return RT64::UserConfiguration::GraphicsAPI::Vulkan;
        case halberd::GfxApi::D3D12: return RT64::UserConfiguration::GraphicsAPI::D3D12;
        case halberd::GfxApi::Metal: return RT64::UserConfiguration::GraphicsAPI::Metal;
        case halberd::GfxApi::Auto: default: return RT64::UserConfiguration::GraphicsAPI::Automatic;
    }
}

RT64::UserConfiguration::Antialiasing msaa(halberd::Msaa v) {
    switch (v) {
        case halberd::Msaa::X2: return RT64::UserConfiguration::Antialiasing::MSAA2X;
        case halberd::Msaa::X4: return RT64::UserConfiguration::Antialiasing::MSAA4X;
        case halberd::Msaa::X8: return RT64::UserConfiguration::Antialiasing::MSAA8X;
        case halberd::Msaa::None: default: return RT64::UserConfiguration::Antialiasing::None;
    }
}

RT64::UserConfiguration::AspectRatio aspect(halberd::AspectMode v) {
    switch (v) {
        case halberd::AspectMode::Expand: return RT64::UserConfiguration::AspectRatio::Expand;
        case halberd::AspectMode::Manual: return RT64::UserConfiguration::AspectRatio::Manual;
        case halberd::AspectMode::Original: default: return RT64::UserConfiguration::AspectRatio::Original;
    }
}

RT64::UserConfiguration::Filtering filtering(halberd::Filtering v) {
    switch (v) {
        case halberd::Filtering::Nearest: return RT64::UserConfiguration::Filtering::Nearest;
        case halberd::Filtering::Linear: return RT64::UserConfiguration::Filtering::Linear;
        case halberd::Filtering::PixelScaling: default: return RT64::UserConfiguration::Filtering::AntiAliasedPixelScaling;
    }
}

RT64::UserConfiguration::Upscale2D upscale_2d(halberd::Upscale2D v) {
    switch (v) {
        case halberd::Upscale2D::Original: return RT64::UserConfiguration::Upscale2D::Original;
        case halberd::Upscale2D::All: return RT64::UserConfiguration::Upscale2D::All;
        case halberd::Upscale2D::ScaledOnly: default: return RT64::UserConfiguration::Upscale2D::ScaledOnly;
    }
}

RT64::UserConfiguration::RefreshRate refresh(halberd::RefreshMode v) {
    switch (v) {
        case halberd::RefreshMode::Display: return RT64::UserConfiguration::RefreshRate::Display;
        case halberd::RefreshMode::Manual: return RT64::UserConfiguration::RefreshRate::Manual;
        case halberd::RefreshMode::Original: default: return RT64::UserConfiguration::RefreshRate::Original;
    }
}

// A cutscene is being drawn (send_dl): RT64 keeps the original refresh rate.
bool g_original_rate = false;

RT64::UserConfiguration::RefreshRate refresh_rate() {
    return g_original_rate ? RT64::UserConfiguration::RefreshRate::Original : refresh(halberd::settings().refresh_rate);
}

RT64::UserConfiguration::InternalColorFormat color_format(halberd::ColorFormat v) {
    switch (v) {
        case halberd::ColorFormat::Standard: return RT64::UserConfiguration::InternalColorFormat::Standard;
        case halberd::ColorFormat::High: return RT64::UserConfiguration::InternalColorFormat::High;
        case halberd::ColorFormat::Auto: default: return RT64::UserConfiguration::InternalColorFormat::Automatic;
    }
}

void apply_user_settings(RT64::Application* app, Stage stage) {
    const halberd::Settings& s = halberd::settings();
    RT64::UserConfiguration& u = app->userConfig;

    if (stage == Stage::AfterSetup) {
        g_effective_msaa = u.antialiasing;
        if (u.antialiasing != msaa(s.msaa)) {
            fprintf(stderr, "[halberd] settings: [graphics] msaa: the device cannot do it; using none\n");
        }
        const char* vsync = "on";
        if (!s.vsync) {
            app->swapChain->setVsyncEnabled(false);
            // The present queue rebuilds the swap chain when the requested
            // present mode differs from the current one, which is only the
            // case when the driver offers an immediate mode.
            vsync = app->swapChain->needsResize() ? "off" : "on (the driver offers no immediate present mode)";
        }
        static const char* const kFiltering[] = {"nearest", "linear", "pixel_scaling"};
        static const char* const kUpscale[] = {"original", "scaled_only", "all"};
        static const char* const kRefresh[] = {"original", "display", "manual"};
        static const char* const kColor[] = {"standard", "high", "auto"};
        auto pick = [](const char* const* names, int count, int v) { return (v >= 0 && v < count) ? names[v] : "?"; };
        fprintf(stdout, "[halberd] RT64 user settings: resolution %s x%g (downsample %d), msaa %ux, aspect %s %.3f, "
                        "filtering %s, upscale_2d %s, three-point %s, refresh %s %d, color %s, buffering %s, vsync %s\n",
                u.resolution == RT64::UserConfiguration::Resolution::WindowIntegerScale ? "window"
                    : u.resolution == RT64::UserConfiguration::Resolution::Original ? "original" : "manual",
                u.resolutionMultiplier, u.downsampleMultiplier, u.msaaSampleCount(),
                u.aspectRatio == RT64::UserConfiguration::AspectRatio::Expand ? "expand"
                    : u.aspectRatio == RT64::UserConfiguration::AspectRatio::Manual ? "manual" : "original",
                u.aspectTarget, pick(kFiltering, 3, static_cast<int>(u.filtering)),
                pick(kUpscale, 3, static_cast<int>(u.upscale2D)), u.threePointFiltering ? "on" : "off",
                pick(kRefresh, 3, static_cast<int>(u.refreshRate)), u.refreshRateTarget,
                pick(kColor, 3, static_cast<int>(u.internalColorFormat)),
                u.displayBuffering == RT64::UserConfiguration::DisplayBuffering::Triple ? "triple" : "double", vsync);
        fflush(stdout);
        return;
    }

    if (stage == Stage::BeforeSetup) {
        u.graphicsAPI = api(s.api);
        if (!RT64::UserConfiguration::isGraphicsAPISupported(u.graphicsAPI)) {
            fprintf(stderr, "[halberd] settings: [graphics] api: not available on this platform; using auto\n");
            u.graphicsAPI = RT64::UserConfiguration::GraphicsAPI::Automatic;
        }
        u.antialiasing = msaa(s.msaa);
        // HALBERD_RT64_PRESENT_WAIT=on/off overrides RT64's choice (on,
        // except NVIDIA on Linux), to tell its frame pacing apart in tests.
        if (const char* w = std::getenv("HALBERD_RT64_PRESENT_WAIT"); w != nullptr) {
            const std::string v = w;
            u.presentWait = v == "on"    ? RT64::UserConfiguration::PresentWait::Enabled
                            : v == "off" ? RT64::UserConfiguration::PresentWait::Disabled
                                         : RT64::UserConfiguration::PresentWait::Automatic;
            fprintf(stdout, "[halberd] RT64 present wait: %s (HALBERD_RT64_PRESENT_WAIT)\n", w);
        }
    } else {
        u.antialiasing = g_effective_msaa;
    }

    const int ss = std::max(s.supersampling, 1);
    switch (s.resolution) {
        case halberd::ResolutionMode::Window:
            u.resolution = RT64::UserConfiguration::Resolution::WindowIntegerScale;
            u.downsampleMultiplier = 1;
            break;
        case halberd::ResolutionMode::Original:
            u.resolution = ss > 1 ? RT64::UserConfiguration::Resolution::Manual
                                  : RT64::UserConfiguration::Resolution::Original;
            u.resolutionMultiplier = ss;
            u.downsampleMultiplier = ss;
            break;
        case halberd::ResolutionMode::Manual:
            u.resolution = RT64::UserConfiguration::Resolution::Manual;
            u.resolutionMultiplier = s.resolution_scale * ss;
            u.downsampleMultiplier = ss;
            break;
    }
    u.aspectRatio = halberd::widescreen_now() ? aspect(s.aspect_ratio) : RT64::UserConfiguration::AspectRatio::Original;
    u.aspectTarget = s.aspect_ratio_target;
    // (With remove_black_border RT64's source shape is the 320 x 228 shown,
    // so "original" is that, and a widened picture still fills its target.)
    u.filtering = filtering(s.filtering);
    u.upscale2D = upscale_2d(s.upscale_2d);
    u.threePointFiltering = s.texture_filter != halberd::TextureFilter::Bilinear;
    app->enhancementConfig.textureLOD.scale = s.sharp_distant_textures;
    // Shows only the rows the VI registers given to RT64 cover (update_screen):
    // with remove_black_border those leave out the bottom of the frame.
    app->enhancementConfig.presentation.removeBlackBorders = s.remove_black_border;
    u.refreshRate = refresh_rate();
    u.refreshRateTarget = s.refresh_rate_target;
    u.internalColorFormat = color_format(s.color_format);
    u.displayBuffering = s.display_buffering == halberd::Buffering::Double
                             ? RT64::UserConfiguration::DisplayBuffering::Double
                             : RT64::UserConfiguration::DisplayBuffering::Triple;
}

} // namespace user_settings
// ======================================================================= end USER SETTINGS

// Raw RDP commands (opcode = top byte & 0x3F). Independent of the game's GBI,
// which is why the pre-boot clear can run before any microcode is known.
constexpr uint32_t kRdpSyncFull = 0x29;
constexpr uint32_t kRdpSetScissor = 0x2D;
constexpr uint32_t kRdpSetOtherModes = 0x2F;
constexpr uint32_t kRdpFillRect = 0x36;
constexpr uint32_t kRdpSetFillColor = 0x37;
constexpr uint32_t kRdpSetColorImage = 0x3F;

// Scratch for the pre-boot command list: the last 256 bytes of the 8 MB
// RDRAM. Only used while the game has not started (ultramodern only sends
// dummy workloads then), when nothing else owns that memory.
constexpr uint32_t kDummyDlAddr = 0x007FFF00;

// The list that gives RT64 the game's frame rate before a task's own
// (send_dl): physical RDRAM between interp_guard.cpp's list and
// frame_margins.cpp's, above the game's 8 MB. RT64's extended GBI, as
// rt64_extended_gbi.h encodes it.
constexpr uint32_t kRateListAddr = 0x00EFE000;
constexpr uint32_t kExHook = 0xE0525464;        // G_SPNOOP, "RT" 0x64: RT64's hook
constexpr uint32_t kExEnable = 0x10000064;      // RT64_HOOK_OP_ENABLE, extended opcode 0x64
constexpr uint32_t kExDisable = 0x20000000;     // RT64_HOOK_OP_DISABLE
constexpr uint32_t kExSetRefreshRate = 0x64000009;  // G_EX_SETREFRESHRATE_V1
constexpr uint32_t kBranchList = 0xDE010000;    // G_DL, no push (F3DEX2 and S2DEX2)

class RT64Context final : public ultramodern::renderer::RendererContext {
public:
    RT64Context(uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode) {
        static unsigned char dummy_rom_header[0x40];
        rdram_ = rdram;
        halberd::note_rdram(rdram);

        RT64::Application::Core core{};
#if defined(_WIN32)
        core.window = window_handle.window;         // HWND
#elif defined(__APPLE__)
        core.window.window = window_handle.window;  // NSWindow*
        core.window.view = window_handle.view;      // CAMetalLayer*
#else
        core.window = window_handle;  // SDL_Window* with RT64_SDL_WINDOW_VULKAN
#endif
        core.checkInterrupts = dummy_check_interrupts;
        core.HEADER = dummy_rom_header;
        core.RDRAM = rdram;
        core.DMEM = DMEM;
        core.IMEM = IMEM;
        core.MI_INTR_REG = &MI_INTR_REG;
        core.DPC_START_REG = &DPC_START_REG;
        core.DPC_END_REG = &DPC_END_REG;
        core.DPC_CURRENT_REG = &DPC_CURRENT_REG;
        core.DPC_STATUS_REG = &DPC_STATUS_REG;
        core.DPC_CLOCK_REG = &DPC_CLOCK_REG;
        core.DPC_BUFBUSY_REG = &DPC_BUFBUSY_REG;
        core.DPC_PIPEBUSY_REG = &DPC_PIPEBUSY_REG;
        core.DPC_TMEM_REG = &DPC_TMEM_REG;

        // RT64 reads the VI registers from HALBERD's copy (update_screen).
        ultramodern::renderer::ViRegs* vi = &vi_shadow_;
        core.VI_STATUS_REG = &vi->VI_STATUS_REG;
        core.VI_ORIGIN_REG = &vi->VI_ORIGIN_REG;
        core.VI_WIDTH_REG = &vi->VI_WIDTH_REG;
        core.VI_INTR_REG = &vi->VI_INTR_REG;
        core.VI_V_CURRENT_LINE_REG = &vi->VI_V_CURRENT_LINE_REG;
        core.VI_TIMING_REG = &vi->VI_TIMING_REG;
        core.VI_V_SYNC_REG = &vi->VI_V_SYNC_REG;
        core.VI_H_SYNC_REG = &vi->VI_H_SYNC_REG;
        core.VI_LEAP_REG = &vi->VI_LEAP_REG;
        core.VI_H_START_REG = &vi->VI_H_START_REG;
        core.VI_V_START_REG = &vi->VI_V_START_REG;
        core.VI_V_BURST_REG = &vi->VI_V_BURST_REG;
        core.VI_X_SCALE_REG = &vi->VI_X_SCALE_REG;
        core.VI_Y_SCALE_REG = &vi->VI_Y_SCALE_REG;

        RT64::ApplicationConfiguration app_config;
        app_config.useConfigurationFile = false;

        app_ = std::make_unique<RT64::Application>(core, app_config);

        const auto& cur_config = ultramodern::renderer::get_graphics_config();
        apply_user_config(app_.get(), cur_config);
        app_->userConfig.developerMode = developer_mode;
        // Force GBI depth branches so LODs never kick in at high resolution.
        app_->enhancementConfig.f3dex.forceBranch = true;

        switch (cur_config.api_option) {
            case ultramodern::renderer::GraphicsApi::D3D12:
                app_->userConfig.graphicsAPI = RT64::UserConfiguration::GraphicsAPI::D3D12; break;
            case ultramodern::renderer::GraphicsApi::Vulkan:
                app_->userConfig.graphicsAPI = RT64::UserConfiguration::GraphicsAPI::Vulkan; break;
            case ultramodern::renderer::GraphicsApi::Metal:
                app_->userConfig.graphicsAPI = RT64::UserConfiguration::GraphicsAPI::Metal; break;
            case ultramodern::renderer::GraphicsApi::Auto:
            default:
                app_->userConfig.graphicsAPI = RT64::UserConfiguration::GraphicsAPI::Automatic; break;
        }
        user_settings::apply_user_settings(app_.get(), user_settings::Stage::BeforeSetup);

#if defined(_WIN32)
        // RT64 hooks the window's messages on the thread that pumps them.
        const uint32_t window_thread_id = window_handle.thread_id;
#else
        const uint32_t window_thread_id = 0;
#endif
        setup_result = map_setup_result(app_->setup(window_thread_id));
        chosen_api = map_graphics_api(app_->chosenGraphicsAPI);
        if (setup_result != ultramodern::renderer::SetupResult::Success) {
            fprintf(stderr, "[halberd] RT64 setup failed (result %d, API %s)\n",
                    static_cast<int>(setup_result), api_name(app_->chosenGraphicsAPI));
            app_ = nullptr;
            return;
        }

        halberd::tap::attach(app_.get());

        // Window mode is SDL's alone (create_window, halberd::toggle_fullscreen):
        // RT64's setFullScreen restyles the window itself on Windows and keeps
        // the size it had then as the one to return to, behind SDL's back,
        // so a later Alt+Enter did not come back to a window.
        user_settings::apply_user_settings(app_.get(), user_settings::Stage::AfterSetup);
        halberd::guard_alt_enter(window_thread_id);  // (main.cpp)

        const auto& desc = app_->device->getDescription();
        fprintf(stdout, "[halberd] RT64 ready: API %s, device \"%s\"\n",
                api_name(app_->chosenGraphicsAPI), desc.name.c_str());
        fflush(stdout);
        halberd::note_renderer_ready(api_name(app_->chosenGraphicsAPI), desc.name);
        halberd::menu_set_renderer_info(api_name(app_->chosenGraphicsAPI), desc.name);
        halberd::menu_render_attach(app_.get());
    }

    ~RT64Context() override = default;

    bool valid() override { return static_cast<bool>(app_); }

    bool update_config(const ultramodern::renderer::GraphicsConfig& old_config,
                       const ultramodern::renderer::GraphicsConfig& new_config) override {
        if (old_config == new_config) {
            return false;
        }
        apply_user_config(app_.get(), new_config);
        user_settings::apply_user_settings(app_.get(), user_settings::Stage::ConfigUpdate);
        app_->updateUserConfig(false);
        discard_pending_ = true;
        if (new_config.msaa_option != old_config.msaa_option) {
            app_->updateMultisampling();
        }
        return true;
    }

    void enable_instant_present() override {
        app_->enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::PresentEarly;
        app_->updateEnhancementConfig();
    }

    // A configuration change that needs RT64 to discard its framebuffers
    // (resolution, aspect, the black border): RT64 rebuilds its render
    // targets on its workload thread while its present thread may still be
    // showing one of them (the race rt64_present_queue.cpp notes in a TODO),
    // which freed a texture under the D3D12 present and crashed. So the
    // discard is held for the next task, and both queues are drained first
    // (as RT64's own destroyShaderCache does); presents queued after the
    // task wait for it, and with it the rebuild, to finish. The framebuffers
    // also change size for a while after such a change (the black border:
    // the picture's rows), and RT64 resizes a target the same way, so the
    // next kSettleTasks tasks are drained before too.
    static constexpr int kSettleTasks = 30;
    void apply_pending_discard() {
        if (!discard_pending_ && settle_tasks_ == 0) {
            return;
        }
        app_->workloadQueue->waitForWorkloadId(app_->state->workloadId);
        app_->presentQueue->waitForPresentId(app_->state->presentId);
        app_->workloadQueue->waitForIdle();
        app_->presentQueue->waitForIdle();
        if (settle_tasks_ > 0) {
            settle_tasks_--;
        }
        if (!discard_pending_) {
            return;
        }
        discard_pending_ = false;
        settle_tasks_ = kSettleTasks;
        app_->updateUserConfig(true);
        margin_frames_ = kMarginFrames;  // the framebuffers are discarded (frame_margins.cpp)
    }

    void send_dl(const OSTask* task) override {
        // RT64 shows each frame as soon as its list is drawn (early present),
        // as ultramodern had it do for every game until the runtime pinned
        // here, which leaves the call to the program. RT64's default presents
        // from the VI updates instead, which come from another thread than
        // the tasks; ultramodern's action queue keeps no order between the
        // two, so whenever this thread runs behind, a task drawing into the
        // framebuffer RT64 shows can be handled before a VI update queued
        // ahead of it. RT64 then sees that picture change under the same VI,
        // presents it again and counts a game frame one VI long: its game
        // rate (from the last three frames' lengths) reads 60 or none, and
        // above the game's rate it generates fewer in-between frames or none.
        if (!early_present_) {
            early_present_ = true;
            enable_instant_present();
            std::fill(frame_lengths_, frame_lengths_ + kFrameLengths, 0);  // the pre-boot pictures' (send_dummy_workload)
        }
        // The border remover's lists change the picture's size from this
        // task on (border_zoom.cpp), whenever the menu's change gets here.
        if (halberd::settings().remove_black_border != border_seen_) {
            border_seen_ = halberd::settings().remove_black_border;
            settle_tasks_ = kSettleTasks;
        }
        sync_widescreen();  // a cutscene's first task is drawn at its own shape
        apply_pending_discard();
        if (halberd::stats().gfx_tasks.fetch_add(1, std::memory_order_relaxed) == 0) {
            fprintf(stdout, "[halberd] boot: first graphics task\n");
            fflush(stdout);
        }
        halberd::stats().last_ucode.store(task->t.ucode, std::memory_order_relaxed);
        if (halberd::list_never_ends(rdram_, task->t.data_ptr & 0x3FFFFFF)) return;
        halberd::menu_widescreen(rdram_, task->t.data_ptr & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF);
        halberd::pictures::find_pictures(rdram_);
        halberd::fix_bg_copy(rdram_, task->t.data_ptr & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF);  // (also in menu_widescreen's lists)
        halberd::pictures::find_pieces(app_.get(), rdram_, task->t.data_ptr & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF);
        filter_undo_.clear();
        if (halberd::texture_filter_active()) {
            halberd::texture_filter_apply(rdram_, task->t.data_ptr & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF,
                                          filter_undo_);
        }
        // RT64 recreates its render targets (contents undefined) when the swap
        // chain changes size; repaint the margins the game never redraws for a
        // few frames afterwards (frame_margins.cpp).
        const uint32_t sw = app_->sharedQueueResources->swapChainWidth;
        const uint32_t sh = app_->sharedQueueResources->swapChainHeight;
        if (sw != margins_swap_w_ || sh != margins_swap_h_) {
            margins_swap_w_ = sw;
            margins_swap_h_ = sh;
            margin_frames_ = kMarginFrames;
        }
        if (margin_frames_ > 0 && halberd::fix_frame_margins(rdram_, task->t.data_ptr & 0x3FFFFFF)) {
            margin_frames_--;
        }
        const uint32_t dl = task->t.data_ptr & 0x3FFFFFF;
        const uint32_t zoomed = halberd::border_zoom(rdram_, dl, task->t.ucode_data & 0x3FFFFFF);
        app_->state->rsp->reset();
        app_->interpreter->loadUCodeGBI(task->t.ucode & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF, true);
        uint32_t start = zoomed != 0 ? zoomed : dl;
        const uint32_t drawn = start;  // (what is added below is of RT64's own)
        bodies_undo_.clear();
        if (halberd::pt::enabled()) halberd::solid_bodies_apply(rdram_, drawn, task->t.ucode_data & 0x3FFFFFF, bodies_undo_);
        const halberd::Settings& set = halberd::settings();
        if (halberd::pt::enabled() || (set.effects && (set.bloom.on || set.depth_of_field.on)) || (set.experimental && (set.edge_bevel.on || set.mesh_blend.on))) {  // (what glows, what is see-through, what is round)
            halberd::pt::capture(rdram_, start, task->t.ucode_data & 0x3FFFFFF, app_->state->workloadId + 1);  // (path_trace_capture.cpp)
        }
        halberd::smooth_sand_apply(rdram_, drawn, task->t.ucode_data & 0x3FFFFFF, bodies_undo_);  // (after it: it tells sand from water)
        const uint32_t guarded = halberd::interp_guard(rdram_, start, dl);  // (interp_guard.cpp)
        halberd::texture_upscale_gfx(app_.get());                        // (texture_upscale.cpp)
        // Above the original refresh rate RT64 also matches each frame's
        // matrices with the last frame's and draws the matched ones rebuilt
        // from their parts, in-between frame or not. In the opening, as Ribbon
        // leaves Ripple Star, the glow around the planet came out of that as a
        // white sheet over half the picture or a thin line, changing from frame
        // to frame. So while a cutscene plays RT64 is set to the original
        // rate, which leaves the matching out. (Path tracing lights the
        // in-between frames too: path_trace_render.cpp carries the last
        // frame's light over to them.)
        if (const bool original = halberd::cutscene_playing();
            original != user_settings::g_original_rate) {
            user_settings::g_original_rate = original;
            app_->userConfig.refreshRate = user_settings::refresh_rate();
            app_->updateUserConfig(false);
        }
        // RT64 generates in-between frames (a refresh rate above the game's)
        // only while it knows the game's frame rate. Left to itself it takes
        // it from the VI updates, and only while the last three frames were
        // shown for the same number of VIs: a frame that missed its VI by
        // one (this thread, which RT64 holds up while its queues are full,
        // finished it late) and the next one short stopped them for several
        // frames. So each task first tells RT64 the rate (its extended GBI),
        // from the usual length of the last frames (frame_rate_hint); a
        // cutscene's list (interp_guard) says no rate instead.
        if (guarded != 0) {
            start = guarded;
        } else if (const uint32_t rate = frame_rate_hint(); rate != 0) {
            const uint32_t words[] = {
                kExHook, kExEnable, kExSetRefreshRate, rate, kExHook, kExDisable, kBranchList, start,
            };
            std::memcpy(rdram_ + kRateListAddr, words, sizeof(words));
            start = kRateListAddr;
        }
        rates_.tasks++;
        // (What was made of it above, too.)
        if (drawn == dl || !halberd::list_never_ends(rdram_, drawn)) app_->processDisplayLists(app_->core.RDRAM, start, 0, true);
        halberd::texture_filter_restore(rdram_, bodies_undo_);
        halberd::bg_blocks_restore(rdram_);
        halberd::texture_filter_restore(rdram_, filter_undo_);  // RT64 has read the list (texture_filter.cpp)
    }

    // The game's frame rate for RT64: 60 over the median length, in VIs, of
    // the last kFrameLengths frames (60, 30, 20 or 15), 0 while unknown.
    uint32_t frame_rate_hint() const {
        uint8_t sorted[kFrameLengths];
        std::copy(frame_lengths_, frame_lengths_ + kFrameLengths, sorted);
        std::sort(sorted, sorted + kFrameLengths);
        const uint32_t median = sorted[kFrameLengths / 2];
        return sorted[0] != 0 && median >= 1 && median <= 4 ? 60 / median : 0;
    }

    // update_screen: how many VIs each picture of the game is shown.
    void note_frame_length() {
        frame_vis_++;
        const uint32_t origin = vi_shadow_.VI_ORIGIN_REG;
        if (origin == frame_origin_) {
            return;
        }
        frame_origin_ = origin;
        const uint32_t usual = frame_rate_hint();
        rates_.game_frames++;
        rates_.usual_frames += (usual != 0 && frame_vis_ == 60 / usual) ? 1 : 0;
        frame_lengths_[frame_length_next_] = static_cast<uint8_t>(std::min<uint32_t>(frame_vis_, 255));
        frame_length_next_ = (frame_length_next_ + 1) % kFrameLengths;
        frame_vis_ = 0;
    }

    // Before the game starts ultramodern points the VI at a dummy 320x240
    // RGBA16 framebuffer and asks for something to be drawn there each VI.
    // Fill it with one colour through a raw RDP list, so the window shows a
    // defined image (and the whole RDRAM -> RT64 -> swapchain path is
    // exercised) instead of whatever the swapchain held.
    void send_dummy_workload(uint32_t fb_address) override {
        if (ultramodern::is_game_started()) {
            return;
        }
        apply_pending_discard();
        const uint32_t fb = fb_address & 0x3FFFFFF;
        const uint32_t w = 320;
        const uint32_t h = 240;
        // RGBA5551 dark blue-grey, packed twice as fill mode expects for 16 bpp.
        const uint16_t px = (3u << 11) | (4u << 6) | (8u << 1) | 1u;
        const uint32_t words[] = {
            (kRdpSetColorImage << 24) | (0u << 21) | (2u << 19) | (w - 1), fb,
            (kRdpSetScissor << 24) | (0u << 12) | 0u, ((w << 2) << 12) | (h << 2),
            (kRdpSetOtherModes << 24) | (3u << 20), 0u,  // cycle type FILL
            (kRdpSetFillColor << 24), (uint32_t(px) << 16) | px,
            (kRdpFillRect << 24) | (((w - 1) << 2) << 12) | ((h - 1) << 2), 0u,
            (kRdpSyncFull << 24), 0u,
        };
        // RDRAM is stored as native-endian 32-bit words, which is also how
        // RT64 reads command words, so they go in as plain uint32_t stores.
        uint32_t* dst = reinterpret_cast<uint32_t*>(rdram_ + kDummyDlAddr);
        std::memcpy(dst, words, sizeof(words));
        app_->processDisplayLists(app_->core.RDRAM, kDummyDlAddr,
                                  kDummyDlAddr + static_cast<uint32_t>(sizeof(words)), false);
    }

    void update_screen() override {
        halberd::stats().screen_updates.fetch_add(1, std::memory_order_relaxed);
        sync_widescreen();
        apply_menu_changes();
        halberd::filters::screen_shape(app_.get());
        update_vi_shadow();
        note_frame_length();
        // RT64 shows a picture when the game sends one. With the game held by
        // the menu none comes, so RT64 draws the last one again, as it does
        // when its debugger pauses.
        bool& paused = app_->state->debuggerInspector.paused;
        paused = halberd::menu_holds_game();
        app_->updateScreen();
        paused = false;
        log_frame_rates();
    }

    // RT64's aspect follows widescreen_now(); RT64 is told when it changes
    // (by the first task drawn at the new shape, or the screen update
    // before it).
    void sync_widescreen() {
        const bool wide = halberd::widescreen_now();
        if (wide != widescreen_applied_) {
            widescreen_applied_ = wide;
            user_settings::apply_user_settings(app_.get(), user_settings::Stage::ConfigUpdate);
            app_->updateUserConfig(false);
            discard_pending_ = true;
        }
    }

    // [graphics] show_fps: a log line every ten seconds with what sets the
    // frame rate: pictures presented, the game's frames (and how many were
    // shown the usual number of VIs), the game rate RT64 is given, its
    // target and the display's refresh rate.
    void log_frame_rates() {
        const auto now = std::chrono::steady_clock::now();
        if (!halberd::settings().show_fps || !early_present_ || rates_.since == std::chrono::steady_clock::time_point{}) {
            rates_ = {};
            rates_.since = now;
            rates_.presented = halberd::stats().presented_frames.load(std::memory_order_relaxed);
            return;
        }
        const double seconds = std::chrono::duration<double>(now - rates_.since).count();
        if (seconds < 10.0) {
            return;
        }
        const uint64_t presented = halberd::stats().presented_frames.load(std::memory_order_relaxed);
        uint32_t target = 0;
        uint32_t display = 0;
        {
            std::scoped_lock lock(app_->sharedQueueResources->configurationMutex);
            target = app_->sharedQueueResources->targetRate;
            display = app_->sharedQueueResources->swapChainRate;
        }
        fprintf(stdout,
                "[halberd] frame rate: %.0f pictures/s, game %.0f frames/s (%.0f tasks/s, %.0f%% of frames the usual "
                "length); RT64: game rate %u, target %u, display %u Hz\n",
                (presented - rates_.presented) / seconds, rates_.game_frames / seconds, rates_.tasks / seconds,
                rates_.game_frames > 0 ? 100.0 * rates_.usual_frames / rates_.game_frames : 0.0, frame_rate_hint(),
                target, display);
        fflush(stdout);
        rates_ = {};
        rates_.since = now;
        rates_.presented = presented;
    }

    // The VI registers RT64 reads: the game's, except that with
    // remove_black_border the vertical range covers only kBorderCropRows of
    // its 320-wide, 240-line picture. RT64 estimates the framebuffer height
    // from it (VI::fbSize: lines / (2 * y scale) + 2, to a multiple of 4)
    // and, with its removeBlackBorders, shows just that many rows.
    void update_vi_shadow() {
        const ultramodern::renderer::ViRegs& game = *ultramodern::renderer::get_vi_regs();
        vi_shadow_ = game;
        if (!halberd::settings().remove_black_border) {
            return;
        }
        const uint32_t v_start = (game.VI_V_START_REG >> 16) & 0x3FF;
        const uint32_t v_end = game.VI_V_START_REG & 0x3FF;
        const uint32_t y_scale = game.VI_Y_SCALE_REG & 0xFFF;
        const uint32_t width = game.VI_WIDTH_REG & 0xFFF;
        // Only the game's own 320 x 240 mode (474 half-lines at y scale 1.0).
        if (width != 320 || y_scale != 0x400 || v_end <= v_start || v_end - v_start < 470 || v_end - v_start > 478) {
            return;
        }
        const uint32_t lines = 2 * (halberd::kBorderCropRows - 2);
        vi_shadow_.VI_V_START_REG = (game.VI_V_START_REG & ~0x3FFu) | ((v_start + lines) & 0x3FF);
    }

    // Settings changed in the in-game menu (menu.cpp), applied here on the
    // graphics thread, where RT64 takes configuration changes.
    void apply_menu_changes() {
        const uint32_t changes = halberd::menu_take_changes();
        if (changes == 0) {
            return;
        }
        if (changes & halberd::kMenuChangeMsaa) {
            user_settings::g_effective_msaa = user_settings::msaa(halberd::settings().msaa);
        }
        if (changes & (halberd::kMenuChangeGraphics | halberd::kMenuChangeMsaa)) {
            user_settings::apply_user_settings(app_.get(), user_settings::Stage::ConfigUpdate);
            app_->updateUserConfig(false);
            app_->updateEnhancementConfig();
            discard_pending_ = true;
        }
        if (changes & halberd::kMenuChangeMsaa) {
            app_->updateMultisampling();
            user_settings::g_effective_msaa = app_->userConfig.antialiasing;  // RT64 may settle lower
        }
        if (changes & halberd::kMenuChangeVsync) {
            app_->swapChain->setVsyncEnabled(halberd::settings().vsync);
        }
        fprintf(stdout, "[halberd] menu: applied changes (0x%x)\n", changes);
        fflush(stdout);
    }

    void shutdown() override {
        if (app_ != nullptr) {
            halberd::texture_upscale_stop(app_.get());
            app_->end();
        }
    }

    uint32_t get_display_framerate() const override {
        return app_->presentQueue->ext.sharedResources->swapChainRate;
    }

    float get_resolution_scale() const override {
        constexpr int kReferenceHeight = 240;
        switch (app_->userConfig.resolution) {
            case RT64::UserConfiguration::Resolution::WindowIntegerScale:
                if (app_->sharedQueueResources->swapChainHeight > 0) {
                    return std::max(float((app_->sharedQueueResources->swapChainHeight + kReferenceHeight - 1) / kReferenceHeight), 1.0f);
                }
                return 1.0f;
            case RT64::UserConfiguration::Resolution::Manual:
                return float(app_->userConfig.resolutionMultiplier);
            case RT64::UserConfiguration::Resolution::Original:
            default:
                return 1.0f;
        }
    }

private:
    std::unique_ptr<RT64::Application> app_;
    uint8_t* rdram_ = nullptr;
    // Frames still to repaint their margins (frame_margins.cpp): eight cover
    // the game's three framebuffers with room for RT64 noticing late.
    static constexpr int kMarginFrames = 8;
    int margin_frames_ = kMarginFrames;
    std::vector<halberd::FilterUndo> filter_undo_, bodies_undo_;
    ultramodern::renderer::ViRegs vi_shadow_{};  // what RT64 reads (update_vi_shadow)
    bool widescreen_applied_ = false;  // texture_filter.cpp, one task at a time
    bool discard_pending_ = false;     // apply_pending_discard
    bool early_present_ = false;       // send_dl
    static constexpr int kFrameLengths = 7;
    uint8_t frame_lengths_[kFrameLengths] = {};  // note_frame_length, a ring
    int frame_length_next_ = 0;
    uint32_t frame_origin_ = 0;
    uint32_t frame_vis_ = 0;
    struct {
        std::chrono::steady_clock::time_point since;
        uint64_t presented = 0;
        uint32_t game_frames = 0;
        uint32_t usual_frames = 0;
        uint32_t tasks = 0;
    } rates_;                          // log_frame_rates
    int settle_tasks_ = 0;             // tasks still to drain before (apply_pending_discard)
    bool border_seen_ = halberd::settings().remove_black_border;
    uint32_t margins_swap_w_ = 0;
    uint32_t margins_swap_h_ = 0;
};

} // namespace

std::unique_ptr<ultramodern::renderer::RendererContext> halberd::create_render_context(
    uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode) {
    return std::make_unique<RT64Context>(rdram, window_handle, developer_mode);
}
