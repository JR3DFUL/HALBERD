// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: picture_effects.hpp. A few full-screen passes in RT64's
// own command list, each effect only while its setting is above 0:
//   - ambient occlusion: from the picture's depth at half its size, laid
//     over it depth-aware (EffectOcclusion*);
//   - motion blur: the solid scene's triangles once more, from RT64's own
//     vertices, with how far each went since the last picture; each thing
//     then trails behind itself (EffectMotion*). RT64 knows the ways only
//     while it draws pictures in between the game's frames;
//   - smooth edges: the outlines of cut-out pictures blurred along the way they
//     run (EffectEdges), after soft_edges_apply (texture_filter.cpp);
//   - depth of field: a blur by how far a pixel is before or behind what is
//     looked at, the first Kirby (EffectFocus, EffectBlur*), things without
//     depth by where they are themselves (EffectBehind). See-through things
//     in focus are drawn after it (in_focus, picture_tap.cpp);
//   - bloom: what gives off light, halved in size again and again and added
//     back (EffectDown, EffectUp). That is the triangles path tracing knows to
//     glow (Frame::shining; the capture runs for them), and what flames and
//     sparks add to the solid scene's picture, and with a lower threshold
//     whatever is bright (EffectGlow, _Half, _Bright).
// And with path tracing on, reflections on the water and ice the capture
// knows (Frame::mirrors): the picture itself, found along the reflected ray
// by its depth (EffectMirror).
// Shaders: recomp/shaders.

#include "picture_effects.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <map>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "hle/rt64_application.h"
#include "render/rt64_render_worker.h"
#include "plume_render_interface_builders.h"

#include "halberd_shaders/EffectBehindMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBehindPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlurPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBrightPS.hlsl.spirv.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectCopyPS.hlsl.spirv.h"
#include "halberd_shaders/EffectDownPS.hlsl.spirv.h"
#include "halberd_shaders/EffectEdgesMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectEdgesPS.hlsl.spirv.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectFocusPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlowPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHalfPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMirrorMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMirrorPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionVS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionLayMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionPS.hlsl.spirv.h"
#include "halberd_shaders/EffectUpPS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.spirv.h"
#if defined(_WIN32)
#include "halberd_shaders/EffectBehindMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBehindPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlurPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBrightPS.hlsl.dxil.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectCopyPS.hlsl.dxil.h"
#include "halberd_shaders/EffectDownPS.hlsl.dxil.h"
#include "halberd_shaders/EffectEdgesMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectEdgesPS.hlsl.dxil.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectFocusPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlowPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHalfPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMirrorMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMirrorPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionVS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionLayMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionPS.hlsl.dxil.h"
#include "halberd_shaders/EffectUpPS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.dxil.h"
#endif
#if defined(__APPLE__)
#include "halberd_shaders/EffectBehindMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBehindPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlurPS.hlsl.metal.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBrightPS.hlsl.metal.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectCopyPS.hlsl.metal.h"
#include "halberd_shaders/EffectDownPS.hlsl.metal.h"
#include "halberd_shaders/EffectEdgesMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectEdgesPS.hlsl.metal.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectFocusPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlowPS.hlsl.metal.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectHalfPS.hlsl.metal.h"
#include "halberd_shaders/EffectMirrorMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectMirrorPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionVS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionLayMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionPS.hlsl.metal.h"
#include "halberd_shaders/EffectUpPS.hlsl.metal.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.metal.h"
#endif

#include "halberd.hpp"
#include "path_trace.hpp"
#include "picture_tap.hpp"
#include "settings.hpp"

namespace {

using halberd::tap::Picture;
using Layout = plume::RenderTextureLayout;

// Must match EffectCommon.hlsli's EffectCB and PassCB.
struct Constants {
    float world_from_target[16];
    float clip_from_world[16];
    float prev_clip_from_world[16];
    float rect[4];
    float target[4];
    float screen[4];
    float from_clip[2][4];
    float occlusion[4];
    float focus[4];
    float bloom[4];
};
struct PassConstants {
    float size[4] = {};
    float screen[4] = {};
    float more[4] = {};
};

struct Blob {
    const void *spirv, *dxil, *metal;
    uint64_t spirv_size, dxil_size, metal_size;
};
#if defined(_WIN32)
#define FX_DXIL(name) name##BlobDXIL
#define FX_DXIL_SIZE(name) sizeof(name##BlobDXIL)
#else
#define FX_DXIL(name) nullptr
#define FX_DXIL_SIZE(name) 0
#endif
#if defined(__APPLE__)
#define FX_METAL(name) name##BlobMSL
#define FX_METAL_SIZE(name) sizeof(name##BlobMSL)
#else
#define FX_METAL(name) nullptr
#define FX_METAL_SIZE(name) 0
#endif
#define FX_BLOB(name) \
    Blob { name##BlobSPIRV, FX_DXIL(name), FX_METAL(name), sizeof(name##BlobSPIRV), FX_DXIL_SIZE(name), FX_METAL_SIZE(name) }

enum Pass {
    kOcclusion, kOcclusionLay, kMotion, kCopy, kMotionLay, kEdges, kFocus, kBehind, kBlur, kBlurLay, kHalf, kGlow, kMirror, kBright, kDown, kUp, kUpLay, kPassCount
};

struct Image {
    std::unique_ptr<plume::RenderTexture> texture;
    std::unique_ptr<plume::RenderTextureView> view;
    std::unique_ptr<plume::RenderFramebuffer> framebuffer;
    uint32_t width = 0, height = 0;
    Layout layout = Layout::UNKNOWN;
};

constexpr int kMips = 6;

constexpr uint32_t kMarks = 12;
constexpr auto kTell = std::chrono::seconds(60);
struct State {
    RT64::Application* app = nullptr;
    plume::RenderDevice* device = nullptr;
    plume::RenderDescriptorSetBuilder set_builder;
    std::unique_ptr<plume::RenderPipelineLayout> layout;
    std::unique_ptr<plume::RenderSampler> sampler;
    std::unique_ptr<plume::RenderPipeline> passes[kPassCount];
    plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
    uint32_t samples = 0;
    std::unique_ptr<plume::RenderBuffer> constants;  // upload heap
    std::vector<std::unique_ptr<plume::RenderDescriptorSet>> sets;  // one for each pass of a picture
    size_t used = 0;
    Image occlusion, copy, motion, focus, blur, half, glow, bloom[kMips];
    bool half_made = false;  // of this picture

    // How long each effect takes, for the log.
    std::unique_ptr<plume::RenderQueryPool> queries;
    const char* marks[kMarks] = {};  // what ended there, in this picture; "": a start
    uint32_t marked = 0;
    bool timed = false;              // the last picture was, all of it
    std::map<std::string, double> took;
    int pictures = 0;
    std::chrono::steady_clock::time_point told = std::chrono::steady_clock::now();
};

State* g_state = nullptr;
bool g_failed = false;

constexpr plume::RenderFormat kColour = plume::RenderFormat::R16G16B16A16_FLOAT;

bool make_pipelines(State& s, plume::RenderFormat format, const plume::RenderMultisampling& samples) {
    if (s.passes[0] != nullptr && s.format == format && s.samples == samples.sampleCount) return true;
    const plume::RenderShaderFormat shader_format = s.app->renderInterface->getCapabilities().shaderFormat;
    auto shader = [&](const Blob& b, const char* entry) -> std::unique_ptr<plume::RenderShader> {
        const bool spirv = shader_format == plume::RenderShaderFormat::SPIRV, dxil = shader_format == plume::RenderShaderFormat::DXIL;
        const void* data = spirv ? b.spirv : dxil ? b.dxil : b.metal;
        const uint64_t size = spirv ? b.spirv_size : dxil ? b.dxil_size : b.metal_size;
        return data != nullptr && size != 0 ? s.device->createShader(data, size, entry, shader_format) : nullptr;
    };
    const bool many = samples.sampleCount > 1;
    const std::unique_ptr<plume::RenderShader> whole = shader(FX_BLOB(PathTraceLightVS), "VSMain");
    const std::unique_ptr<plume::RenderShader> scene = shader(FX_BLOB(EffectMotionVS), "VSMain");
    using B = plume::RenderBlend;
    struct Kind {
        Pass pass;
        Blob blob;
        bool onto;          // the picture itself (else an image of our own)
        plume::RenderFormat format;
        B src, dst;         // ONE, ZERO: replaced
    };
    const Kind kinds[] = {
        {kOcclusion, many ? FX_BLOB(EffectOcclusionMSPS) : FX_BLOB(EffectOcclusionPS), false, plume::RenderFormat::R8_UNORM, B::ONE, B::ZERO},
        {kOcclusionLay, many ? FX_BLOB(EffectOcclusionLayMSPS) : FX_BLOB(EffectOcclusionLayPS), true, format, B::DEST_COLOR, B::ZERO},
        {kMotion, many ? FX_BLOB(EffectMotionMSPS) : FX_BLOB(EffectMotionPS), false, plume::RenderFormat::R16G16_FLOAT, B::ONE, B::ZERO},
        {kCopy, many ? FX_BLOB(EffectCopyMSPS) : FX_BLOB(EffectCopyPS), false, kColour, B::ONE, B::ZERO},
        {kMotionLay, FX_BLOB(EffectMotionLayPS), true, format, B::ONE, B::ZERO},
        {kEdges, many ? FX_BLOB(EffectEdgesMSPS) : FX_BLOB(EffectEdgesPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kFocus, many ? FX_BLOB(EffectFocusMSPS) : FX_BLOB(EffectFocusPS), false, kColour, B::ONE, B::ZERO},
        {kBehind, many ? FX_BLOB(EffectBehindMSPS) : FX_BLOB(EffectBehindPS), false, kColour, B::ZERO, B::ONE},
        {kBlur, FX_BLOB(EffectBlurPS), false, kColour, B::ONE, B::ZERO},
        {kBlurLay, FX_BLOB(EffectBlurLayPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kHalf, many ? FX_BLOB(EffectHalfMSPS) : FX_BLOB(EffectHalfPS), false, kColour, B::ONE, B::ZERO},
        {kGlow, many ? FX_BLOB(EffectGlowMSPS) : FX_BLOB(EffectGlowPS), false, kColour, B::ONE, B::ZERO},
        {kMirror, many ? FX_BLOB(EffectMirrorMSPS) : FX_BLOB(EffectMirrorPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kBright, many ? FX_BLOB(EffectBrightMSPS) : FX_BLOB(EffectBrightPS), false, kColour, B::ONE, B::ZERO},
        {kDown, FX_BLOB(EffectDownPS), false, kColour, B::ONE, B::ZERO},
        {kUp, FX_BLOB(EffectUpPS), false, kColour, B::ONE, B::ONE},
        {kUpLay, FX_BLOB(EffectUpPS), true, format, B::ONE, B::INV_SRC_COLOR},  // (never past white)
    };
    for (const Kind& k : kinds) {
        const std::unique_ptr<plume::RenderShader> pixel = shader(k.blob, "PSMain");
        plume::RenderShader* vertex = k.pass == kMotion || k.pass == kGlow || k.pass == kMirror || k.pass == kEdges || k.pass == kBehind ? scene.get() : whole.get();
        if (pixel == nullptr || vertex == nullptr) return false;
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = s.layout.get();
        desc.vertexShader = vertex;
        desc.pixelShader = pixel.get();
        desc.renderTargetFormat[0] = k.format;
        desc.renderTargetCount = 1;
        if (k.onto) {
            desc.multisampling = samples;
            desc.depthTargetFormat = RT64::RenderTarget::depthBufferFormat();
            desc.depthEnabled = true;
            desc.depthFunction = k.pass == kOcclusionLay ? plume::RenderComparisonFunction::GREATER : plume::RenderComparisonFunction::ALWAYS;
        }
        plume::RenderBlendDesc& blend = desc.renderTargetBlend[0];
        blend.blendEnabled = k.onto || k.dst != B::ZERO;
        blend.srcBlend = k.src;
        blend.dstBlend = k.dst;
        blend.blendOp = plume::RenderBlendOperation::ADD;
        blend.srcBlendAlpha = k.onto ? B::ZERO : B::ONE;  // (the picture's alpha is the game's coverage)
        blend.dstBlendAlpha = k.onto ? B::ONE : B::ZERO;
        blend.blendOpAlpha = plume::RenderBlendOperation::ADD;
        s.passes[k.pass] = s.device->createGraphicsPipeline(desc);
        if (s.passes[k.pass] == nullptr) return false;
    }
    s.format = format;
    s.samples = samples.sampleCount;
    return true;
}

bool make_state(RT64::Application* app) {
    auto s = std::make_unique<State>();
    s->app = app;
    s->device = app->device.get();
    plume::RenderSamplerDesc sampler;
    sampler.addressU = sampler.addressV = sampler.addressW = plume::RenderTextureAddressMode::CLAMP;
    s->sampler = s->device->createSampler(sampler);
    plume::RenderDescriptorSetBuilder& b = s->set_builder;
    b.begin();
    b.addConstantBuffer(1);
    for (uint32_t i = 2; i <= 5; i++) b.addTexture(i);
    b.addSampler(6);
    for (uint32_t i = 7; i <= 9; i++) b.addStructuredBuffer(i);
    b.end();
    plume::RenderPipelineLayoutBuilder lb;
    lb.begin();
    lb.addPushConstant(0, 0, sizeof(PassConstants), plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
    lb.addDescriptorSet(b);
    lb.end();
    s->layout = lb.create(s->device);
    s->constants = s->device->createBuffer(plume::RenderBufferDesc::UploadBuffer(sizeof(Constants), plume::RenderBufferFlag::CONSTANT));
    s->queries = s->device->createQueryPool(kMarks);
    if (s->queries == nullptr || s->layout == nullptr || s->sampler == nullptr || s->constants == nullptr) return false;
    g_state = s.release();
    return true;
}

void size_image(State& s, Image& i, uint32_t width, uint32_t height, plume::RenderFormat format) {
    width = std::max(width, 1u), height = std::max(height, 1u);
    if (i.texture != nullptr && i.width == width && i.height == height) return;
    i.framebuffer.reset(), i.view.reset(), i.texture.reset();
    i.texture = s.device->createTexture(plume::RenderTextureDesc::ColorTarget(width, height, format));
    i.view = i.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
    const plume::RenderTexture* attachment = i.texture.get();
    i.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
    i.width = width, i.height = height;
    i.layout = Layout::UNKNOWN;
}

void to_layout(const Picture& p, Image& i, Layout layout) {
    if (i.layout == layout) return;
    p.list->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(i.texture.get(), layout));
    i.layout = layout;
}

plume::RenderRect area(const Picture& p) {
    return plume::RenderRect(int32_t(p.rect[0]), int32_t(p.rect[1]), int32_t(p.rect[2]), int32_t(p.rect[3]));
}

// The settings, 0 to 1.
struct Amounts {
    float bloom, field, occlusion, motion, edges;
};
Amounts amounts() {
    const halberd::Settings& s = halberd::settings();
    auto part = [&](const halberd::Effect& e) { return !s.effects || !e.on ? 0.0f : float(std::clamp(e.amount, 0, 100)) / 100.0f; };
    return {part(s.bloom), part(s.depth_of_field), part(s.ambient_occlusion), part(s.motion_blur), part(s.smooth_edges)};
}

// Draws one pass: into `to`, or onto the picture.
class Painter {
public:
    Painter(State& s, const Picture& p) : s_(s), p_(p) {}

    void set_color(bool readable) {
        if (readable == color_readable_) return;
        p_.list->barriers(plume::RenderBarrierStage::GRAPHICS,
                          plume::RenderTextureBarrier(p_.color->texture.get(), readable ? Layout::SHADER_READ : Layout::COLOR_WRITE));
        color_readable_ = readable;
    }

    // `reads`: the picture's own colour is read.
    void begin(Pass pass, Image* to, Image* first, Image* second, PassConstants c, bool reads) {
        if (first != nullptr) to_layout(p_, *first, Layout::SHADER_READ);
        if (second != nullptr) to_layout(p_, *second, Layout::SHADER_READ);
        set_color(reads);
        if (first != nullptr) c.size[0] = float(first->width), c.size[1] = float(first->height);
        if (to != nullptr) {
            to_layout(p_, *to, Layout::COLOR_WRITE);
            c.size[2] = float(to->width), c.size[3] = float(to->height);
            p_.list->setFramebuffer(to->framebuffer.get());
            p_.list->setViewports(plume::RenderViewport(0.0f, 0.0f, float(to->width), float(to->height)));
            p_.list->setScissors(plume::RenderRect(0, 0, int32_t(to->width), int32_t(to->height)));
        } else {
            c.size[2] = p_.rect[2] - p_.rect[0], c.size[3] = p_.rect[3] - p_.rect[1];
            p_.list->setFramebuffer(p_.framebuffer);
            p_.list->setViewports(plume::RenderViewport(0.0f, 0.0f, p_.width, p_.height));
            p_.list->setScissors(area(p_));
        }
        if (s_.used == s_.sets.size()) s_.sets.push_back(s_.set_builder.create(s_.device));
        plume::RenderDescriptorSet* set = s_.sets[s_.used++].get();
        set->setBuffer(0, s_.constants.get(), sizeof(Constants));
        if (reads) set->setTexture(1, p_.color->texture.get(), Layout::SHADER_READ, p_.color->textureView.get());
        set->setTexture(2, p_.depth->texture.get(), Layout::DEPTH_READ, p_.depth->textureView.get());
        if (first != nullptr) set->setTexture(3, first->texture.get(), Layout::SHADER_READ, first->view.get());
        if (second != nullptr) set->setTexture(4, second->texture.get(), Layout::SHADER_READ, second->view.get());
        set->setSampler(5, s_.sampler.get());
        if (pass == kMotion || pass == kGlow || pass == kMirror || pass == kEdges || pass == kBehind) {
            const RT64::WorkloadQueue& queue = *p_.queue;
            const RT64::OutputBuffers& out = queue.workloads[queue.gameFrames[queue.curFrameIndex].workloads[0]].outputBuffers;
            const plume::RenderBufferStructuredView view(16);
            uint32_t at = 6;
            for (const RT64::ComputedBuffer* b : {&out.screenPosBuffer, &out.worldPosBuffer, &out.worldVelBuffer}) {
                // (The last two are not there while RT64 draws only the game's own frames.)
                const RT64::ComputedBuffer& have = b->buffer != nullptr ? *b : out.screenPosBuffer;
                set->setBuffer(at++, have.buffer.get(), have.allocatedSize, &view);
            }
        }
        p_.list->setGraphicsPipelineLayout(s_.layout.get());
        p_.list->setGraphicsDescriptorSet(set, 0);
        p_.list->setVertexBuffers(0, nullptr, 0, nullptr);
        p_.list->setPipeline(s_.passes[pass].get());
        p_.list->setGraphicsPushConstants(0, &c);
    }

    void draw(Pass pass, Image* to, Image* first, Image* second, const PassConstants& c, bool reads = false) {
        begin(pass, to, first, second, c, reads);
        p_.list->setIndexBuffer(nullptr);
        p_.list->drawInstanced(3, 1, 0, 0);
    }

    // The scene's triangles, by RT64's own calls.
    void draw_scene(Image& to) {
        begin_scene(kMotion, to);
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        for (const uint32_t i : *p_.solid) {
            const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[i];
            if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles || call.triangles.vertexTestZ || call.triangles.scissor.isEmpty()) continue;
            triangles(call, {}, call.triangles.indexStart, call.triangles.faceCount * 3);
        }
    }

    // Those that give off light, half as large.
    void draw_shining(Image& to, const halberd::pt::Frame* frame) {
        begin(kGlow, &to, nullptr, nullptr, {}, true);
        p_.list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
        if (frame != nullptr) half_triangles(frame->shining);
    }

    // Those without depth behind the rest, into the half-sized picture of
    // what is out of focus.
    void draw_behind(Image& to, const halberd::pt::Frame* frame) {
        if (frame == nullptr || frame->backdrop.empty()) return;
        begin(kBehind, &to, nullptr, nullptr, {}, false);
        half_triangles(frame->backdrop);
    }

    // The outlines of cut-out pictures; `picture`: as it is.
    void draw_edges(Image& picture, float amount) {
        begin(kEdges, nullptr, &picture, nullptr, {}, false);
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        p_.list->setIndexBuffer(&r.indexBufferView);
        const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p_.solid->front()];
        if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles) return;
        for (const halberd::tap::Triangles& t : *p_.cutouts) {
            if ((t.first + t.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) continue;
            PassConstants c;
            c.size[0] = float(picture.width), c.size[1] = float(picture.height);
            c.more[0] = amount;
            triangles(call, c, t.first * 3, t.count * 3);
        }
    }

    // Water and ice, with `picture` as it is without the reflections: those
    // drawn over the depth of field (Picture::sharp), or the others.
    void draw_mirrors(Image& picture, const halberd::pt::Frame& frame, bool sharp) {
        begin(kMirror, nullptr, &picture, nullptr, {}, false);
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        p_.list->setIndexBuffer(&r.indexBufferView);
        const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p_.solid->front()];
        if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles) return;
        for (const halberd::pt::Mirror& m : frame.mirrors) {
            if ((m.first + m.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) break;
            if (is_sharp(m.first) != sharp) continue;
            PassConstants c;
            c.size[0] = m.shine, c.size[1] = m.bends;
            c.size[2] = float(picture.width), c.size[3] = float(picture.height);
            c.more[0] = m.waves;
            triangles(call, c, m.first * 3, m.count * 3);
        }
    }

private:
    bool is_sharp(uint32_t triangle) const {
        return std::any_of(p_.sharp->begin(), p_.sharp->end(), [&](const auto& t) { return triangle >= t.first && triangle < t.first + t.count; });
    }

    void begin_scene(Pass pass, Image& to) {
        begin(pass, &to, nullptr, nullptr, {}, false);
        p_.list->setViewports(plume::RenderViewport(0.0f, 0.0f, p_.width, p_.height));
        p_.list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
        p_.list->setIndexBuffer(&p_.queue->framebufferRenderer->indexBufferView);
    }

    void half_triangles(const std::vector<halberd::pt::Shining>& list) {
        if (p_.solid->empty()) return;
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p_.solid->front()];
        if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles) return;
        p_.list->setViewports(plume::RenderViewport(-p_.rect[0] * 0.5f, -p_.rect[1] * 0.5f, p_.width * 0.5f, p_.height * 0.5f));
        p_.list->setIndexBuffer(&r.indexBufferView);
        for (const halberd::pt::Shining& t : list) {
            if ((t.first + t.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) break;
            PassConstants c;
            c.size[0] = t.strength;
            c.screen[0] = call.triangles.screenScale.x, c.screen[1] = call.triangles.screenScale.y;
            c.screen[2] = call.triangles.screenOffset.x, c.screen[3] = call.triangles.screenOffset.y;
            p_.list->setGraphicsPushConstants(0, &c);
            p_.list->drawIndexedInstanced(t.count * 3, 1, t.first * 3, 0, 0);
        }
    }

    void triangles(const RT64::InstanceDrawCall& call, PassConstants c, uint32_t first, uint32_t count) {
        c.screen[0] = call.triangles.screenScale.x, c.screen[1] = call.triangles.screenScale.y;
        c.screen[2] = call.triangles.screenOffset.x, c.screen[3] = call.triangles.screenOffset.y;
        p_.list->setGraphicsPushConstants(0, &c);
        p_.list->setScissors(area(p_));
        p_.list->drawIndexedInstanced(count, 1, first, 0, 0);
    }

    State& s_;
    const Picture& p_;
    bool color_readable_ = false;
};

void mark(State& s, const Picture& p, const char* what) {
    if (s.marked >= kMarks) return;
    p.list->writeTimestamp(s.queries.get(), s.marked);
    s.marks[s.marked++] = what;
}

// The last picture's times; every minute the mean goes to the log.
void start_timing(State& s, const Picture& p) {
    if (s.timed) {
        s.queries->queryResults();
        const uint64_t* t = s.queries->getResults();
        for (uint32_t i = 1; i < kMarks; i++) {
            if (s.marks[i] != nullptr && *s.marks[i] != '\0' && t[i] > t[i - 1]) s.took[s.marks[i]] += double(t[i] - t[i - 1]) / 1e6;
        }
        s.pictures++;
    }
    const auto now = std::chrono::steady_clock::now();
    if (s.pictures > 0 && now - s.told > kTell) {
        double all = 0.0;
        std::string each;
        for (const auto& [what, ms] : s.took) {
            char text[64];
            snprintf(text, sizeof(text), "%s%s %.2f", each.empty() ? "" : ", ", what.c_str(), ms / s.pictures);
            each += text;
            all += ms / s.pictures;
        }
        fprintf(stdout, "[halberd] effects: %.2f ms a picture of %.0f x %.0f (%s)\n", all, p.width, p.height, each.c_str());
        fflush(stdout);
        s.took.clear();
        s.pictures = 0;
        s.told = now;
    }
    p.list->resetQueryPool(s.queries.get(), 0, kMarks);
    std::fill(std::begin(s.marks), std::end(s.marks), nullptr);
    s.marked = 0;
    s.timed = false;
}

// What is looked at: how far from the camera it is, 0 where all is sharp (the
// title, cutscenes without Kirby), and how far before and behind it is sharp
// too, part of the way.
struct Focus {
    float distance = 0.0f, sharp = 0.0f;
    bool planet = false;  // a planet, with all that is around it
};

// The planet and the level select have no Kirby: what most of the middle of
// the picture is there (Rock Star's pieces float before one another), moving
// on to the next one.
Focus middle(const Picture& p, float sharp) {
    static uint64_t of = ~0ull;
    static float now = 0.0f;
    if (of == p.workload) return {now, sharp};
    const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::frame_of(p.workload);
    if (frame == nullptr) return {now, sharp};
    constexpr int kAcross = 9;
    std::array<float, kAcross * kAcross> ways;
    ways.fill(1e9f);
    for (const halberd::pt::Triangle& t : frame->triangles) {
        float at[3][2], w[3];
        bool before = true;
        for (int k = 0; k < 3 && before; k++) {
            const float* v = frame->vertices[t.v[k]].pos;
            const auto clip = [&](int r) { return p.clip_from_world[r] * v[0] + p.clip_from_world[4 + r] * v[1] + p.clip_from_world[8 + r] * v[2] + p.clip_from_world[12 + r]; };
            w[k] = clip(3);
            before = w[k] > 1.0f;
            at[k][0] = clip(0) / w[k], at[k][1] = clip(1) / w[k];
        }
        if (!before) continue;
        const float area = (at[1][0] - at[0][0]) * (at[2][1] - at[0][1]) - (at[2][0] - at[0][0]) * (at[1][1] - at[0][1]);
        if (std::fabs(area) < 1e-9f) continue;
        for (size_t i = 0; i < ways.size(); i++) {
            const float x = (float(int(i) % kAcross) / float(kAcross - 1) - 0.5f) * 0.7f - at[0][0], y = (float(int(i) / kAcross) / float(kAcross - 1) - 0.5f) * 0.9f - at[0][1];
            const float b = (x * (at[2][1] - at[0][1]) - y * (at[2][0] - at[0][0])) / area, c = (y * (at[1][0] - at[0][0]) - x * (at[1][1] - at[0][1])) / area;
            if (b < 0.0f || c < 0.0f || b + c > 1.0f) continue;
            ways[i] = std::min(ways[i], 1.0f / ((1.0f - b - c) / w[0] + b / w[1] + c / w[2]));
        }
    }
    std::sort(ways.begin(), ways.end());
    const size_t seen = size_t(std::lower_bound(ways.begin(), ways.end(), 1e9f) - ways.begin());
    const float to = seen > 4 ? ways[seen / 2] : now;
    now = now <= 0.0f || p.workload > of + 30 ? to : now + (to - now) * 0.08f;
    of = p.workload;
    return {now, sharp};
}

Focus looked_at(const Picture& p) {
    constexpr uint32_t kState = 0x800BE4F0, kPlanets = 11, kLevels = 12;
    constexpr uint32_t kJob = 0x800DD710, kPlaces[3] = {0x800E25D0, 0x800E2790, 0x800E2950};
    const uint8_t* rdram = p.app->core.RDRAM;
    uint32_t job, state;
    std::memcpy(&state, rdram + (kState & 0xFFFFFF), 4);
    if (state == kPlanets) {
        Focus planet = middle(p, 0.4f);
        planet.planet = true;
        return planet;
    }
    if (state == kLevels) return middle(p, 0.45f);  // (the notebook and all that lies on it)
    std::memcpy(&job, rdram + (kJob & 0xFFFFFF), 4);
    if (job != 0x12) return {};
    float at[4] = {0.0f, 0.0f, 0.0f, 1.0f}, distance = 0.0f, across = 0.0f, up = 0.0f;
    for (int k = 0; k < 3; k++) std::memcpy(&at[k], rdram + (kPlaces[k] & 0xFFFFFF), 4);
    for (int c = 0; c < 4; c++) {
        across += p.clip_from_world[c * 4] * at[c], up += p.clip_from_world[c * 4 + 1] * at[c];
        distance += p.clip_from_world[c * 4 + 3] * at[c];
    }
    const bool seen = std::isfinite(distance) && distance > 1.0f && std::fabs(across) < distance * 1.2f && std::fabs(up) < distance * 1.3f;
    return {seen ? distance : 0.0f, 0.1f};
}

// Everything up to the first pass; false when there is nothing to do.
bool ready(const Picture& p) {
    if (g_failed || p.rect[2] - p.rect[0] < 16.0f || p.rect[3] - p.rect[1] < 16.0f) return false;
    if ((g_state == nullptr && !make_state(p.app)) || !make_pipelines(*g_state, p.color->format, p.color->multisampling)) {
        g_failed = true;
        fprintf(stderr, "[halberd] effects: could not create their pipelines; off\n");
        return false;
    }
    const Amounts a = amounts();
    const float tall = p.rect[3] - p.rect[1];
    Constants c = {};
    std::memcpy(c.world_from_target, p.world_from_target, sizeof(c.world_from_target));
    std::memcpy(c.clip_from_world, p.clip_from_world, sizeof(c.clip_from_world));
    std::memcpy(c.prev_clip_from_world, p.prev_clip_from_world, sizeof(c.prev_clip_from_world));
    std::memcpy(c.rect, p.rect, sizeof(c.rect));
    c.target[0] = p.width, c.target[1] = p.height;
    c.target[2] = p.original_rate > 0 && p.rate > p.original_rate ? float(p.rate) / float(p.original_rate) : 1.0f;
    c.target[3] = float(std::clamp(halberd::settings().bloom_threshold, 0, 100)) / 100.0f;
    c.screen[0] = p.screen_w, c.screen[1] = p.screen_h;
    c.screen[2] = float(std::fmod(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), 6283.18530718));
    std::memcpy(c.from_clip, p.target_from_clip, 4 * sizeof(float));
    std::memcpy(c.from_clip[1], p.target_from_clip + 4, 2 * sizeof(float));
    c.occlusion[0] = 30.0f;  // (about as wide as Kirby)
    c.occlusion[1] = a.occlusion;
    const Focus focus = looked_at(p);
    c.focus[0] = focus.distance;
    c.focus[1] = a.field * tall * 0.022f;
    c.focus[2] = focus.sharp;
    c.bloom[0] = 0.15f;
    c.bloom[1] = a.bloom;
    c.bloom[2] = a.motion;
    c.bloom[3] = tall * 0.05f;
    std::memcpy(g_state->constants->map(), &c, sizeof(c));
    const plume::RenderRange written(0, sizeof(c));
    g_state->constants->unmap(0, &written);
    return true;
}

}  // namespace

bool halberd::effects::wanted() {
    const Amounts a = amounts();
    return a.bloom + a.field + a.occlusion + a.motion + a.edges > 0.0f || halberd::pt::enabled();  // (path tracing: reflections)
}

void halberd::effects::scene_drawn(const tap::Picture& p) {
    if (g_state != nullptr) {
        g_state->used = 0;
        g_state->half_made = false;
        start_timing(*g_state, p);
    }
    const Amounts a = amounts();
    if (a.occlusion + a.bloom <= 0.0f || !ready(p)) return;
    State& s = *g_state;
    Painter paint(s, p);
    mark(s, p, "");
    const uint32_t width = uint32_t(p.rect[2] - p.rect[0]) / 2, height = uint32_t(p.rect[3] - p.rect[1]) / 2;
    if (a.occlusion > 0.0f) {
        size_image(s, s.occlusion, width, height, plume::RenderFormat::R8_UNORM);
        paint.draw(kOcclusion, &s.occlusion, nullptr, nullptr, {});
        paint.draw(kOcclusionLay, nullptr, &s.occlusion, nullptr, {});
        mark(s, p, "ambient occlusion");
    }
    if (a.bloom > 0.0f) {
        size_image(s, s.half, width, height, kColour);
        paint.draw(kHalf, &s.half, nullptr, nullptr, {}, true);
        paint.set_color(false);
        s.half_made = true;
        mark(s, p, "half size");
    }
}

void halberd::effects::all_drawn(const tap::Picture& p) {
    const Amounts a = amounts();
    const bool motion = a.motion > 0.0f && p.moving && !p.solid->empty();
    const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::enabled() || a.bloom + a.field > 0.0f ? halberd::pt::frame_of(p.workload) : nullptr;
    const bool field = a.field > 0.0f && looked_at(p).distance > 0.0f;
    const bool edges = a.edges > 0.0f && !p.cutouts->empty() && !p.solid->empty();
    const bool mirrors = halberd::pt::enabled() && frame != nullptr && !frame->mirrors.empty() && !p.solid->empty();
    if ((!motion && !mirrors && !field && !edges && a.bloom <= 0.0f) || !ready(p)) return;
    State& s = *g_state;
    const uint32_t width = uint32_t(p.rect[2] - p.rect[0]), height = uint32_t(p.rect[3] - p.rect[1]);
    Painter paint(s, p);
    mark(s, p, "");
    const uint32_t w = uint32_t(std::ceil(p.width)), h = uint32_t(std::ceil(p.height));
    const auto reflect = [&](bool sharp) {
        size_image(s, s.copy, w, h, kColour);
        paint.draw(kCopy, &s.copy, nullptr, nullptr, {}, true);
        paint.draw_mirrors(s.copy, *frame, sharp);
        mark(s, p, "reflections");
    };
    if (mirrors) reflect(false);
    if (edges) {
        size_image(s, s.copy, w, h, kColour);
        paint.draw(kCopy, &s.copy, nullptr, nullptr, {}, true);
        paint.draw_edges(s.copy, a.edges);
        mark(s, p, "smooth edges");
    }
    if (motion) {
        size_image(s, s.motion, w, h, plume::RenderFormat::R16G16_FLOAT);
        size_image(s, s.copy, w, h, kColour);
        paint.draw_scene(s.motion);
        paint.draw(kCopy, &s.copy, nullptr, nullptr, {}, true);
        paint.draw(kMotionLay, nullptr, &s.copy, &s.motion, {});
        mark(s, p, "motion blur");
    }
    if (field) {
        size_image(s, s.focus, width / 2, height / 2, kColour);
        size_image(s, s.blur, width / 2, height / 2, kColour);
        paint.draw(kFocus, &s.focus, nullptr, nullptr, {}, true);
        paint.draw_behind(s.focus, frame.get());
        paint.draw(kBlur, &s.blur, &s.focus, nullptr, {});
        paint.draw(kBlurLay, nullptr, &s.blur, nullptr, {});
        mark(s, p, "depth of field");
    }
    if (!p.sharp->empty()) {
        paint.set_color(false);
        p.draw_sharp();
        if (mirrors) reflect(true);
    }
    if (a.bloom > 0.0f && s.half_made) {
        size_image(s, s.glow, width / 2, height / 2, kColour);
        paint.draw_shining(s.glow, frame.get());
        int mips = 0;
        uint32_t mw = width, mh = height;
        while (mips < kMips && std::min(mw, mh) >= 8) {
            mw /= 2, mh /= 2;
            size_image(s, s.bloom[mips++], mw, mh, kColour);
        }
        paint.draw(kBright, &s.bloom[0], &s.glow, &s.half, {}, true);
        for (int i = 1; i < mips; i++) paint.draw(kDown, &s.bloom[i], &s.bloom[i - 1], nullptr, {});
        PassConstants c;
        c.screen[2] = 0.85f;
        for (int i = mips - 1; i > 0; i--) paint.draw(kUp, &s.bloom[i - 1], &s.bloom[i], nullptr, c);
        c.screen[0] = p.rect[0], c.screen[1] = p.rect[1];
        c.screen[2] = a.bloom * 4.0f / ((1.0f - std::pow(0.85f, float(mips))) / 0.15f);
        paint.draw(kUpLay, nullptr, &s.bloom[0], nullptr, c);
        mark(s, p, "bloom");
    }
    paint.set_color(false);
    for (uint32_t i = s.marked; i < kMarks; i++) p.list->writeTimestamp(s.queries.get(), i);  // (all are read)
    s.timed = true;
}

// Whether a see-through thing this far from the camera (on the whole, and
// its nearest and farthest) is drawn over the blur, as it is.
bool halberd::effects::in_focus(const tap::Picture& p, float distance, float nearest, float farthest) {
    if (amounts().field <= 0.0f || distance <= 0.0f) return false;
    const Focus f = looked_at(p);
    if (f.distance <= 0.0f) return false;
    const auto off = [&](float w) { return std::fabs(w - f.distance) / std::max(w, 1e-3f) - f.sharp; };
    if (f.planet) return off(distance) < 0.0f;
    return off(distance) < 0.14f && off(nearest) < 0.2f && off(farthest) < 0.2f;
}

void halberd::effects::shutdown() {
    delete g_state;
    g_state = nullptr;
}
