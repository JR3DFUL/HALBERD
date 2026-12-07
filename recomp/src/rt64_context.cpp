// halberd-recomp: RT64 as ultramodern's renderer.
//
// Adapted from Zelda64Recomp, src/main/rt64_render_context.cpp
//   Copyright (C) Zelda64Recomp contributors
//   https://github.com/Zelda64Recomp/Zelda64Recomp  (GPL-3.0)
// Changes for HALBERD (Copyright (C) 2026 HALBERD contributors):
//   - no texture packs, mods or UI render hooks;
//   - send_dummy_workload(), which the pinned N64ModernRuntime added after
//     Zelda64Recomp's pin, clears the pre-boot framebuffer with a raw RDP list;
//   - logs the graphics API and device name once the device is up.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#ifndef HLSL_CPU
#define HLSL_CPU
#endif
#include "hle/rt64_application.h"

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"
#include "ultramodern/renderer_context.hpp"

#include "halberd.hpp"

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

class RT64Context final : public ultramodern::renderer::RendererContext {
public:
    RT64Context(uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode) {
        static unsigned char dummy_rom_header[0x40];
        rdram_ = rdram;

        RT64::Application::Core core{};
        core.window = window_handle;  // SDL_Window* with RT64_SDL_WINDOW_VULKAN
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

        ultramodern::renderer::ViRegs* vi = ultramodern::renderer::get_vi_regs();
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
        app_->enhancementConfig.textureLOD.scale = true;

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

        setup_result = map_setup_result(app_->setup(0));
        chosen_api = map_graphics_api(app_->chosenGraphicsAPI);
        if (setup_result != ultramodern::renderer::SetupResult::Success) {
            fprintf(stderr, "[halberd] RT64 setup failed (result %d, API %s)\n",
                    static_cast<int>(setup_result), api_name(app_->chosenGraphicsAPI));
            app_ = nullptr;
            return;
        }

        app_->setFullScreen(cur_config.wm_option == ultramodern::renderer::WindowMode::Fullscreen);

        const auto& desc = app_->device->getDescription();
        fprintf(stdout, "[halberd] RT64 ready: API %s, device \"%s\"\n",
                api_name(app_->chosenGraphicsAPI), desc.name.c_str());
        fflush(stdout);
        halberd::note_renderer_ready(api_name(app_->chosenGraphicsAPI), desc.name);
    }

    ~RT64Context() override = default;

    bool valid() override { return static_cast<bool>(app_); }

    bool update_config(const ultramodern::renderer::GraphicsConfig& old_config,
                       const ultramodern::renderer::GraphicsConfig& new_config) override {
        if (old_config == new_config) {
            return false;
        }
        if (new_config.wm_option != old_config.wm_option) {
            app_->setFullScreen(new_config.wm_option == ultramodern::renderer::WindowMode::Fullscreen);
        }
        apply_user_config(app_.get(), new_config);
        app_->updateUserConfig(true);
        if (new_config.msaa_option != old_config.msaa_option) {
            app_->updateMultisampling();
        }
        return true;
    }

    void enable_instant_present() override {
        app_->enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::PresentEarly;
        app_->updateEnhancementConfig();
    }

    void send_dl(const OSTask* task) override {
        halberd::stats().gfx_tasks.fetch_add(1, std::memory_order_relaxed);
        halberd::stats().last_ucode.store(task->t.ucode, std::memory_order_relaxed);
        app_->state->rsp->reset();
        app_->interpreter->loadUCodeGBI(task->t.ucode & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF, true);
        app_->processDisplayLists(app_->core.RDRAM, task->t.data_ptr & 0x3FFFFFF, 0, true);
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
        app_->updateScreen();
    }

    void shutdown() override {
        if (app_ != nullptr) {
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
};

} // namespace

std::unique_ptr<ultramodern::renderer::RendererContext> halberd::create_render_context(
    uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode) {
    return std::make_unique<RT64Context>(rdram, window_handle, developer_mode);
}
