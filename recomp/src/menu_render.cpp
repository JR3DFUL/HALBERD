// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Draws the in-game menu (menu.cpp) on top of the game. RT64 calls a host
// draw hook (RT64::SetRenderHooks) on its present thread after it has drawn
// the game's frame into the swap chain image; the menu's Dear ImGui output
// goes into the same command list. Dear ImGui and its Vulkan, Direct3D 12
// and Metal renderer backends are the ones RT64 already builds for its
// developer inspector -- nothing new is linked, and RT64 is not changed. The
// backend setup below follows that inspector's (src/gui/rt64_inspector.cpp).
//
// The menu has its own ImGui context; around its work the context that was
// current (RT64's inspector, in developer mode) is restored.

// Volk (inside plume_vulkan.h) must come before ImGui's Vulkan backend.
#include "plume_vulkan.h"

#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"  // ConfigNavWindowing*
#include "imgui/backends/imgui_impl_vulkan.h"

#if defined(_WIN32)
#include "imgui/backends/imgui_impl_dx12.h"
#include "plume_d3d12.h"
#endif
#if defined(__APPLE__)
#include "imgui/backends/imgui_impl_metal.h"
#include "plume_metal.h"
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <tuple>
#include <utility>

#include "hle/rt64_application.h"
#include "rt64_render_hooks.h"

#include "halberd.hpp"
#include "menu.hpp"
#include "menu_title_font.h"
#include "path_trace.hpp"
#include "picture_effects.hpp"
#include "settings.hpp"
#include "shader_filters.hpp"

namespace {

using GraphicsAPI = RT64::UserConfiguration::GraphicsAPI;

struct Renderer {
    RT64::Application* app = nullptr;
    plume::RenderDevice* device = nullptr;
    const plume::RenderSwapChain* swap_chain = nullptr;
    GraphicsAPI api = GraphicsAPI::Automatic;
    ImGuiContext* context = nullptr;
    bool ready = false;
    bool failed = false;
    VkRenderPass vk_render_pass = VK_NULL_HANDLE;
    // Direct3D 12: a place in the heap for each of ImGui's pictures (the font,
    // which grows into a new one, and the buttons').
    std::unique_ptr<plume::RenderDescriptorSet> d3d_descriptor_set;
    std::array<bool, 16> d3d_used{};
};
Renderer g_r;

void check_vulkan_result(VkResult res) {
    if (res != VK_SUCCESS) {
        fprintf(stderr, "[halberd] menu: ImGui Vulkan backend error 0x%X\n", static_cast<unsigned>(res));
    }
}

#if defined(_WIN32)
std::pair<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> d3d_place(size_t i) {
    auto* heap = static_cast<plume::D3D12Device*>(g_r.device)->viewHeapAllocator.get();
    const uint32_t at = static_cast<plume::D3D12DescriptorSet*>(g_r.d3d_descriptor_set.get())->viewAllocation.offset + static_cast<uint32_t>(i);
    return {heap->getCPUHandleAt(at), heap->getGPUHandleAt(at)};
}
#endif

ImFont* g_title_font = nullptr;

// On the present thread, the first time the menu is drawn.
bool init_backend() {
    IMGUI_CHECKVERSION();
    g_r.context = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_r.context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    // (No switching of ImGui's windows, Ctrl+Tab or a held X: the menu is one.)
    g_r.context->ConfigNavWindowingWithGamepad = false;
    g_r.context->ConfigNavWindowingKeyNext = g_r.context->ConfigNavWindowingKeyPrev = 0;
    // Mostly driven by keyboard or controller: always show where the focus is.
    io.ConfigNavCursorVisibleAlways = true;
    io.Fonts->AddFontDefaultVector();
    ImFontConfig title;
    title.FontDataOwnedByAtlas = false;
    g_title_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kMenuTitleFont), sizeof(kMenuTitleFont), 0.0f, &title);

    switch (g_r.api) {
        case GraphicsAPI::Vulkan: {
            auto* device = static_cast<plume::VulkanDevice*>(g_r.device);
            auto* swap_chain = static_cast<const plume::VulkanSwapChain*>(g_r.swap_chain);
            ImGui_ImplVulkan_LoadFunctions(
                VK_API_VERSION_1_2,
                [](const char* name, void* instance) {
                    return vkGetInstanceProcAddr(*reinterpret_cast<VkInstance*>(instance), name);
                },
                &device->renderInterface->instance);
            g_r.vk_render_pass = plume::VulkanGraphicsPipeline::createRenderPass(
                device, &swap_chain->pickedSurfaceFormat.format, 1, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT);
            ImGui_ImplVulkan_InitInfo info = {};
            info.Instance = device->renderInterface->instance;
            info.PhysicalDevice = device->physicalDevice;
            info.Device = device->vk;
            info.QueueFamily = swap_chain->commandQueue->familyIndex;
            info.Queue = swap_chain->commandQueue->queue->vk;
            info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
            info.MinImageCount = 2;
            info.ImageCount = 2;
            info.CheckVkResultFn = &check_vulkan_result;
            info.PipelineInfoMain.RenderPass = g_r.vk_render_pass;
            return ImGui_ImplVulkan_Init(&info);
        }
#if defined(_WIN32)
        case GraphicsAPI::D3D12: {
            auto* device = static_cast<plume::D3D12Device*>(g_r.device);
            auto* swap_chain = static_cast<const plume::D3D12SwapChain*>(g_r.swap_chain);
            plume::RenderDescriptorRange range(plume::RenderDescriptorRangeType::TEXTURE, 0, static_cast<uint32_t>(g_r.d3d_used.size()));
            g_r.d3d_descriptor_set = device->createDescriptorSet(plume::RenderDescriptorSetDesc(&range, 1));
            g_r.d3d_used.fill(false);
            ImGui_ImplDX12_InitInfo info;
            info.Device = device->d3d;
            info.CommandQueue = swap_chain->commandQueue->d3d;
            info.NumFramesInFlight = 2;
            info.RTVFormat = swap_chain->nativeFormat;
            info.SrvDescriptorHeap = device->viewHeapAllocator->heap;
            info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
                const auto place = std::find(g_r.d3d_used.begin(), g_r.d3d_used.end(), false);
                if (place == g_r.d3d_used.end()) {
                    fprintf(stderr, "[halberd] menu: no room for another picture\n");
                    *cpu = {}, *gpu = {};
                    return;
                }
                *place = true;
                std::tie(*cpu, *gpu) = d3d_place(static_cast<size_t>(place - g_r.d3d_used.begin()));
            };
            info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
                for (size_t i = 0; i < g_r.d3d_used.size(); i++) {
                    if (d3d_place(i).first.ptr == cpu.ptr) g_r.d3d_used[i] = false;
                }
            };
            return ImGui_ImplDX12_Init(&info);
        }
#endif
#if defined(__APPLE__)
        case GraphicsAPI::Metal: {
            auto* device = static_cast<plume::MetalDevice*>(g_r.device);
            if (!ImGui_ImplMetal_Init(device->mtl)) {
                return false;
            }
            return ImGui_ImplMetal_CreateDeviceObjects(device->mtl);
        }
#endif
        default:
            fprintf(stderr, "[halberd] menu: no ImGui backend for this graphics API\n");
            return false;
    }
}

void shutdown_backend() {
    if (g_r.context == nullptr) {
        return;
    }
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(g_r.context);
    if (g_r.ready) {
        switch (g_r.api) {
            case GraphicsAPI::Vulkan:
                ImGui_ImplVulkan_Shutdown();
                if (g_r.vk_render_pass != VK_NULL_HANDLE) {
                    vkDestroyRenderPass(static_cast<plume::VulkanDevice*>(g_r.device)->vk, g_r.vk_render_pass, nullptr);
                    g_r.vk_render_pass = VK_NULL_HANDLE;
                }
                break;
#if defined(_WIN32)
            case GraphicsAPI::D3D12:
                ImGui_ImplDX12_Shutdown();
                g_r.d3d_descriptor_set.reset();
                break;
#endif
#if defined(__APPLE__)
            case GraphicsAPI::Metal:
                ImGui_ImplMetal_Shutdown();
                break;
#endif
            default:
                break;
        }
    }
    ImGuiContext* ours = g_r.context;
    ImGui::DestroyContext(ours);
    g_r.context = nullptr;
    g_r.ready = false;
    ImGui::SetCurrentContext(previous == ours ? nullptr : previous);
}

void render_draw_data(ImDrawData* draw_data, plume::RenderCommandList* list) {
    switch (g_r.api) {
        case GraphicsAPI::Vulkan: {
            auto* vk_list = static_cast<plume::VulkanCommandList*>(list);
            vk_list->checkActiveRenderPass();
            ImGui_ImplVulkan_RenderDrawData(draw_data, vk_list->vk);
            break;
        }
#if defined(_WIN32)
        case GraphicsAPI::D3D12: {
            auto* d3d_list = static_cast<plume::D3D12CommandList*>(list);
            d3d_list->checkDescriptorHeaps();
            ImGui_ImplDX12_RenderDrawData(draw_data, d3d_list->d3d);
            break;
        }
#endif
#if defined(__APPLE__)
        case GraphicsAPI::Metal: {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            auto* mtl_list = static_cast<plume::MetalCommandList*>(list);
            mtl_list->checkActiveRenderEncoder();
            MTL::RenderPassDescriptor* rp = MTL::RenderPassDescriptor::renderPassDescriptor();
            MTL::RenderPassColorAttachmentDescriptor* color = rp->colorAttachments()->object(0);
            color->setTexture(mtl_list->targetFramebuffer->colorAttachments[0].getTexture());
            color->setLoadAction(MTL::LoadActionLoad);
            color->setStoreAction(MTL::StoreActionStore);
            ImGui_ImplMetal_NewFrame(rp);
            ImGui_ImplMetal_RenderDrawData(draw_data, mtl_list->mtl, mtl_list->activeRenderEncoder);
            pool->release();
            break;
        }
#endif
        default:
            break;
    }
}

void backend_new_frame() {
    switch (g_r.api) {
        case GraphicsAPI::Vulkan: ImGui_ImplVulkan_NewFrame(); break;
#if defined(_WIN32)
        case GraphicsAPI::D3D12: ImGui_ImplDX12_NewFrame(); break;
#endif
        default: break;  // Metal: at draw time, it needs the render pass descriptor
    }
}

// RT64's present thread, every presented frame, after the game's image.
void draw_hook(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer) {
    halberd::stats().presented_frames.fetch_add(1, std::memory_order_relaxed);
    if (g_r.app != nullptr) {
        halberd::texture_upscale_present(g_r.app);                   // (texture_upscale.cpp)
        halberd::filters::screen_present(g_r.app, list, framebuffer);  // before the menu (shader_filters.cpp)
    }
    if (g_r.failed || list == nullptr || framebuffer == nullptr) {
        return;
    }
    if (!halberd::menu_open() && !g_r.ready && !halberd::settings().show_fps) {
        return;  // never needed yet: nothing to set up or save
    }
    ImGuiContext* previous = ImGui::GetCurrentContext();
    if (!g_r.ready) {
        g_r.ready = init_backend();
        if (!g_r.ready) {
            fprintf(stderr, "[halberd] menu: could not set up drawing; the menu is unavailable\n");
            g_r.failed = true;
            ImGui::SetCurrentContext(previous);
            return;
        }
        static const char* const kApi[] = {"D3D12", "Vulkan", "Metal", "Automatic"};  // RT64 order
        const int a = static_cast<int>(g_r.api);
        fprintf(stdout, "[halberd] menu: drawing with %s\n", (a >= 0 && a < 4) ? kApi[a] : "?");
        fflush(stdout);
    }
    ImGui::SetCurrentContext(g_r.context);
    backend_new_frame();
    ImDrawData* draw_data = halberd::menu_build_frame(static_cast<int>(framebuffer->getWidth()),
                                                      static_cast<int>(framebuffer->getHeight()));
    if (draw_data != nullptr) {
        render_draw_data(draw_data, list);
        static bool first = true;
        if (first) {
            first = false;
            fprintf(stdout, "[halberd] menu: first frame drawn (%dx%d)\n", static_cast<int>(framebuffer->getWidth()),
                    static_cast<int>(framebuffer->getHeight()));
            fflush(stdout);
        }
    }
    ImGui::SetCurrentContext(previous);
}

void deinit_hook() {
    halberd::pt::shutdown();
    halberd::effects::shutdown();
    halberd::filters::screen_shutdown();
    shutdown_backend();
}

} // namespace

ImFont* halberd::menu_title_font() { return g_title_font; }

void halberd::menu_render_attach(RT64::Application* app) {
    g_r.app = app;
    g_r.device = app->device.get();
    g_r.swap_chain = app->swapChain.get();
    g_r.api = app->chosenGraphicsAPI;
    RT64::SetRenderHooks(nullptr, &draw_hook, &deinit_hook);
}
