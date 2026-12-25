// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: picture_effects.hpp. A few full-screen passes in RT64's
// own command list, each effect only while its setting is above 0:
//   - ambient occlusion: from the picture's depth at half its size, laid
//     over it depth-aware (EffectOcclusion*);
//   - mesh blend: where a piece goes into another one (a block into the ground,
//     an arm into its body), the two go over into each other;
//   - edge bevel: corners rounded off, from the
//     depth too (EffectBevel);
//   - motion blur: the solid scene's triangles once more, from RT64's own
//     vertices, with how far each went since the last picture; each thing
//     then trails behind itself (EffectMotion*). RT64 knows the ways only
//     while it draws pictures in between the game's frames;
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
#include "halberd_shaders/EffectBevelLayMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBevelLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBevelMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBevelPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlendLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlendMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlendPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlurPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBrightPS.hlsl.spirv.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectCopyPS.hlsl.spirv.h"
#include "halberd_shaders/EffectDownPS.hlsl.spirv.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectFocusPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlowPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHalfPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHaloPS.hlsl.spirv.h"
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
#include "halberd_shaders/EffectNearestPS.hlsl.spirv.h"
#include "halberd_shaders/EffectPartsMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectPartsPS.hlsl.spirv.h"
#include "halberd_shaders/EffectSeamMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectSeamPS.hlsl.spirv.h"
#include "halberd_shaders/EffectUpPS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.spirv.h"
#if defined(_WIN32)
#include "halberd_shaders/EffectBehindMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBehindPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBevelLayMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBevelLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBevelMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBevelPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlendLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlendMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlendPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlurPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBrightPS.hlsl.dxil.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectCopyPS.hlsl.dxil.h"
#include "halberd_shaders/EffectDownPS.hlsl.dxil.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectFocusPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlowPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHalfPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHaloPS.hlsl.dxil.h"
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
#include "halberd_shaders/EffectNearestPS.hlsl.dxil.h"
#include "halberd_shaders/EffectPartsMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectPartsPS.hlsl.dxil.h"
#include "halberd_shaders/EffectSeamMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectSeamPS.hlsl.dxil.h"
#include "halberd_shaders/EffectUpPS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.dxil.h"
#endif
#if defined(__APPLE__)
#include "halberd_shaders/EffectBehindMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBehindPS.hlsl.metal.h"
#include "halberd_shaders/EffectBevelLayMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBevelLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectBevelMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBevelPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlendLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlendMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlendPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlurPS.hlsl.metal.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBrightPS.hlsl.metal.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectCopyPS.hlsl.metal.h"
#include "halberd_shaders/EffectDownPS.hlsl.metal.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectFocusPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlowPS.hlsl.metal.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectHalfPS.hlsl.metal.h"
#include "halberd_shaders/EffectHaloPS.hlsl.metal.h"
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
#include "halberd_shaders/EffectNearestPS.hlsl.metal.h"
#include "halberd_shaders/EffectPartsMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectPartsPS.hlsl.metal.h"
#include "halberd_shaders/EffectSeamMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectSeamPS.hlsl.metal.h"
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
    float sky[4];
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
    kOcclusion, kOcclusionLay, kParts, kSeam, kNearest, kBlend, kBlendLay, kBevel, kBevelLay, kMotion, kCopy, kMotionLay, kFocus, kBehind, kBlur, kBlurLay, kHalf, kGlow, kHalo, kMirror, kBright, kDown, kUp, kUpLay, kPassCount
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
    float sky[4] = {};           // what water reflects past the picture
    uint64_t sky_frame = 0;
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
    Image occlusion, parts, seam[2], blend, bevel, copy, motion, focus, blur, half, glow, halo, halo_blur, bloom[kMips];
    bool half_made = false;  // of this picture

    // How long each effect takes, for the log.
    std::unique_ptr<plume::RenderQueryPool> queries;
    const char* marks[kMarks] = {};  // what ended there, in this picture; "": a start
    uint32_t marked = 0;
    bool timed = false;              // the last picture was, all of it
    bool timing = false;             // this one is: one in eight (asking takes the driver's time)
    uint32_t drawn = 0;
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
        {kBevel, many ? FX_BLOB(EffectBevelMSPS) : FX_BLOB(EffectBevelPS), false, kColour, B::ONE, B::ZERO},
        {kParts, many ? FX_BLOB(EffectPartsMSPS) : FX_BLOB(EffectPartsPS), false, kColour, B::ONE, B::ZERO},
        {kSeam, many ? FX_BLOB(EffectSeamMSPS) : FX_BLOB(EffectSeamPS), false, kColour, B::ONE, B::ZERO},
        {kNearest, FX_BLOB(EffectNearestPS), false, kColour, B::ONE, B::ZERO},
        {kBlend, many ? FX_BLOB(EffectBlendMSPS) : FX_BLOB(EffectBlendPS), false, kColour, B::ONE, B::ZERO},
        {kBlendLay, FX_BLOB(EffectBlendLayPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kBevelLay, many ? FX_BLOB(EffectBevelLayMSPS) : FX_BLOB(EffectBevelLayPS), true, format, B::ONE, B::SRC_ALPHA},
        {kMotion, many ? FX_BLOB(EffectMotionMSPS) : FX_BLOB(EffectMotionPS), false, plume::RenderFormat::R16G16_FLOAT, B::ONE, B::ZERO},
        {kCopy, many ? FX_BLOB(EffectCopyMSPS) : FX_BLOB(EffectCopyPS), false, kColour, B::ONE, B::ZERO},
        {kMotionLay, FX_BLOB(EffectMotionLayPS), true, format, B::ONE, B::ZERO},
        {kFocus, many ? FX_BLOB(EffectFocusMSPS) : FX_BLOB(EffectFocusPS), false, kColour, B::ONE, B::ZERO},
        {kBehind, many ? FX_BLOB(EffectBehindMSPS) : FX_BLOB(EffectBehindPS), false, kColour, B::ZERO, B::ONE},
        {kBlur, FX_BLOB(EffectBlurPS), false, kColour, B::ONE, B::ZERO},
        {kBlurLay, FX_BLOB(EffectBlurLayPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kHalf, many ? FX_BLOB(EffectHalfMSPS) : FX_BLOB(EffectHalfPS), false, kColour, B::ONE, B::ZERO},
        {kGlow, many ? FX_BLOB(EffectGlowMSPS) : FX_BLOB(EffectGlowPS), false, kColour, B::ONE, B::ZERO},
        {kHalo, FX_BLOB(EffectHaloPS), false, kColour, B::ONE, B::ZERO},
        {kMirror, many ? FX_BLOB(EffectMirrorMSPS) : FX_BLOB(EffectMirrorPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kBright, many ? FX_BLOB(EffectBrightMSPS) : FX_BLOB(EffectBrightPS), false, kColour, B::ONE, B::ZERO},
        {kDown, FX_BLOB(EffectDownPS), false, kColour, B::ONE, B::ZERO},
        {kUp, FX_BLOB(EffectUpPS), false, kColour, B::ONE, B::ONE},
        {kUpLay, FX_BLOB(EffectUpPS), true, format, B::ONE, B::INV_SRC_COLOR},  // (never past white)
    };
    for (const Kind& k : kinds) {
        const std::unique_ptr<plume::RenderShader> pixel = shader(k.blob, "PSMain");
        plume::RenderShader* vertex = k.pass == kMotion || k.pass == kGlow || k.pass == kParts || k.pass == kMirror || k.pass == kBehind ? scene.get() : whole.get();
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
            desc.depthFunction = k.pass == kOcclusionLay || k.pass == kBevelLay || k.pass == kBlendLay ? plume::RenderComparisonFunction::GREATER : plume::RenderComparisonFunction::ALWAYS;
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
    for (uint32_t i = 7; i <= 10; i++) b.addStructuredBuffer(i);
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
    float bloom, field, occlusion, motion, bevel, blend;
};
Amounts amounts() {
    const halberd::Settings& s = halberd::settings();
    auto part = [&](const halberd::Effect& e) { return !s.effects || !e.on ? 0.0f : float(std::clamp(e.amount, 0, 100)) / 100.0f; };
    return {part(s.bloom), part(s.depth_of_field), part(s.ambient_occlusion), part(s.motion_blur), part(s.edge_bevel), part(s.mesh_blend)};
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
        if (pass == kMotion || pass == kGlow || pass == kParts || pass == kMirror || pass == kBehind) {
            const RT64::WorkloadQueue& queue = *p_.queue;
            const RT64::OutputBuffers& out = queue.workloads[queue.gameFrames[queue.curFrameIndex].workloads[0]].outputBuffers;
            const plume::RenderBufferStructuredView view(16);
            uint32_t at = 6;
            for (const RT64::ComputedBuffer* b : {&out.screenPosBuffer, &out.worldPosBuffer, &out.worldVelBuffer, &out.shadedColBuffer}) {
                // (World places and ways are not there while RT64 draws only the game's own frames.)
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
    void draw_shining(Image& to, const std::vector<halberd::pt::Shining>* list) {
        begin(kGlow, &to, nullptr, nullptr, {}, true);
        p_.list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
        if (list != nullptr) half_triangles(*list);
    }

    // Which piece each pixel is of, for the bevel and the mesh blend.
    void draw_parts(Image& to, const halberd::pt::Frame* frame) {
        begin(kParts, &to, nullptr, nullptr, {}, false);
        p_.list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
        if (frame != nullptr) half_triangles(frame->parts, 1.0f);
    }

    // Those without depth behind the rest, into the half-sized picture of
    // what is out of focus.
    void draw_behind(Image& to, const halberd::pt::Frame* frame) {
        if (frame == nullptr || (frame->backdrop.empty() && frame->floors.empty())) return;
        begin(kBehind, &to, nullptr, nullptr, {}, false);
        half_triangles(frame->backdrop);
        half_triangles(frame->floors);
    }

    // The outlines of cut-out pictures; `picture`: as it is.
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
            c.more[0] = m.waves, c.more[1] = m.fades, c.more[2] = m.sky;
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

    void half_triangles(const std::vector<halberd::pt::Shining>& list, float size = 0.5f) {
        if (p_.solid->empty()) return;
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p_.solid->front()];
        if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles) return;
        p_.list->setViewports(size == 1.0f ? plume::RenderViewport(0.0f, 0.0f, p_.width, p_.height) : plume::RenderViewport(-p_.rect[0] * size, -p_.rect[1] * size, p_.width * size, p_.height * size));
        p_.list->setIndexBuffer(&r.indexBufferView);
        for (const halberd::pt::Shining& t : list) {
            if ((t.first + t.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) break;
            PassConstants c;
            c.size[0] = t.strength;
            for (int k = 0; k < 3; k++) c.more[k] = float(t.color >> (8 * k) & 0xFF) / 255.0f;
            c.more[3] = t.color != 0 ? 1.0f : 0.0f;
            if (size == 1.0f) c.more[0] = float(t.color >> 16), c.more[1] = float(t.color & 0xFFFF);  // (Frame::parts)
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
    if (!s.timing || s.marked >= kMarks) return;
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
    s.timing = s.drawn++ % 8 == 0;
    if (s.timing) p.list->resetQueryPool(s.queries.get(), 0, kMarks);
    std::fill(std::begin(s.marks), std::end(s.marks), nullptr);
    s.marked = 0;
    s.timed = false;
}

// What is looked at: how far from the camera it is, 0 where all is sharp (the
// title, cutscenes without Kirby), and how far before and behind it is sharp
// too, part of the way. In some boss fights it is all from `distance` to
// `farthest` (fight).
struct Focus {
    float distance = 0.0f, sharp = 0.0f, farthest = 0.0f;
    bool planet = false;  // a planet, with all that is around it
    // How far out of it something is, part of the way (outOfFocus, EffectCommon.hlsli).
    float off(float w) const { return std::max({distance - w, w - farthest, 0.0f}) / std::max(w, 1e-3f) - sharp; }
};

// The planet and the level select have no Kirby: what is chosen there.
Focus chosen(const Picture& p, float sharp) {
    static float last = 0.0f;
    if (const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::frame_of(p.workload)) {
        last = frame->prev_looked_at + (frame->looked_at - frame->prev_looked_at) * p.weight;
    }
    return {last, sharp, last};
}

// The bosses that stand far behind Kirby: Whispy Woods, Pix, Magman, HR-H and
// Zero-Two. All from the nearest to the farthest of the Kirbys and the boss's
// parts in the picture is sharp there, eased as they move, come and go. Kirby
// is `kirby` far from the camera.
void fight(const Picture& p, const uint8_t* rdram, float kirby, Focus& focus) {
    constexpr uint32_t kJob = 0x800DD710, kGObj = 0x800DE350, kModel = 0x800E02D0, kPlaces[3] = {0x800E25D0, 0x800E2790, 0x800E2950};
    constexpr uint32_t kWorld = 0x800BE500, kStage = 0x800BE504, kRoom = 0x800BE508;
    constexpr uint32_t kSlots = 0x70, kKirbyJob = 0x12, kBossJob = 0x19;
    struct Room {
        uint32_t world, stage, room;
    };
    constexpr Room kRooms[] = {{0, 3, 0}, {1, 4, 0}, {3, 4, 0}, {4, 4, 0}, {6, 0, 2}};
    static float nearest = 1.0f, farthest = 1.0f;  // of `kirby`
    static std::chrono::steady_clock::time_point then;
    const auto word = [&](uint32_t a) {
        uint32_t v;
        std::memcpy(&v, rdram + (a & 0xFFFFFF), 4);
        return v;
    };
    const uint32_t world = word(kWorld), stage = word(kStage), room = word(kRoom);
    if (std::none_of(std::begin(kRooms), std::end(kRooms), [&](const Room& r) { return r.world == world && r.stage == stage && r.room == room; })) {
        nearest = farthest = 1.0f;
        return;
    }
    float to_nearest = 1.0f, to_farthest = 1.0f;
    for (uint32_t s = 0; s < kSlots; s++) {
        const uint32_t job = word(kJob + 4 * s);
        if ((job != kKirbyJob && job != kBossJob) || word(kGObj + 4 * s) == 0 || word(kModel + 4 * s) == 0xFFFFFFFF) continue;
        float at[4] = {0.0f, 0.0f, 0.0f, 1.0f}, distance = 0.0f, across = 0.0f;
        for (int k = 0; k < 3; k++) std::memcpy(&at[k], rdram + ((kPlaces[k] + 4 * s) & 0xFFFFFF), 4);
        for (int c = 0; c < 4; c++) across += p.clip_from_world[c * 4] * at[c], distance += p.clip_from_world[c * 4 + 3] * at[c];
        if (!std::isfinite(distance) || distance <= 1.0f || !(std::fabs(across) < distance * 1.3f)) continue;
        to_nearest = std::min(to_nearest, distance / kirby);
        to_farthest = std::max(to_farthest, distance / kirby);
    }
    const auto now = std::chrono::steady_clock::now();
    const float passed = std::clamp(std::chrono::duration<float>(now - then).count(), 0.0f, 0.1f);
    then = now;
    const float part = 1.0f - std::exp(-passed / 0.25f);
    nearest += (to_nearest - nearest) * part;
    farthest += (to_farthest - farthest) * part;
    focus.distance = kirby * nearest;
    focus.farthest = kirby * farthest;
}

Focus looked_at(const Picture& p) {
    constexpr uint32_t kState = 0x800BE4F0, kPlanets = 11, kLevels = 12;
    constexpr uint32_t kJob = 0x800DD710, kPlaces[3] = {0x800E25D0, 0x800E2790, 0x800E2950};
    const uint8_t* rdram = p.app->core.RDRAM;
    uint32_t job, state;
    std::memcpy(&state, rdram + (kState & 0xFFFFFF), 4);
    if (state == kPlanets) {
        // (Its near side, not its middle.)
        Focus planet = chosen(p, 0.4f);
        planet.distance *= 0.75f;
        planet.planet = true;
        return planet;
    }
    if (state == kLevels) return chosen(p, 0.45f);  // (the notebook and all that lies on it)
    std::memcpy(&job, rdram + (kJob & 0xFFFFFF), 4);
    if (job != 0x12) return {};
    float at[4] = {0.0f, 0.0f, 0.0f, 1.0f}, distance = 0.0f, across = 0.0f, up = 0.0f;
    for (int k = 0; k < 3; k++) std::memcpy(&at[k], rdram + (kPlaces[k] & 0xFFFFFF), 4);
    for (int c = 0; c < 4; c++) {
        across += p.clip_from_world[c * 4] * at[c], up += p.clip_from_world[c * 4 + 1] * at[c];
        distance += p.clip_from_world[c * 4 + 3] * at[c];
    }
    const bool seen = std::isfinite(distance) && distance > 1.0f && std::fabs(across) < distance * 1.2f && std::fabs(up) < distance * 1.3f;
    Focus kirby = {seen ? distance : 0.0f, 0.1f, distance};
    if (seen) fight(p, rdram, distance, kirby);
    return kirby;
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
    c.focus[3] = focus.farthest;
    c.bloom[0] = focus.planet ? 10.0f : 0.15f;  // (the planet select's sky is all see-through: it is no light)
    c.bloom[1] = a.bloom;
    c.bloom[2] = a.motion;
    c.bloom[3] = tall * 0.05f;
    // The sky past the picture: the frame's, changing slowly.
    if (halberd::pt::enabled()) {
        State& s = *g_state;
        if (const auto frame = p.workload != s.sky_frame ? halberd::pt::frame_of(p.workload) : nullptr; frame != nullptr) {
            const bool fresh = s.sky[3] == 0.0f || p.workload - s.sky_frame > 30;
            for (int k = 0; k < 3; k++) s.sky[k] += (frame->sky_color[k] - s.sky[k]) * (fresh ? 1.0f : 0.05f);
            s.sky[3] = 1.0f;
            s.sky_frame = p.workload;
        }
        std::memcpy(c.sky, s.sky, sizeof(c.sky));
    }
    std::memcpy(g_state->constants->map(), &c, sizeof(c));
    const plume::RenderRange written(0, sizeof(c));
    g_state->constants->unmap(0, &written);
    return true;
}

}  // namespace

bool halberd::effects::wanted() {
    const Amounts a = amounts();
    return a.bloom + a.field + a.occlusion + a.motion + a.bevel + a.blend > 0.0f || halberd::pt::enabled();  // (path tracing: reflections)
}

void halberd::effects::scene_drawn(const tap::Picture& p) {
    if (g_state != nullptr) {
        g_state->used = 0;
        g_state->half_made = false;
        start_timing(*g_state, p);
    }
    const Amounts a = amounts();
    if (a.occlusion + a.bloom + a.bevel + a.blend <= 0.0f || !ready(p)) return;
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
    if (a.bevel + a.blend > 0.0f) {
        size_image(s, s.parts, uint32_t(std::ceil(p.width)), uint32_t(std::ceil(p.height)), kColour);
        paint.draw_parts(s.parts, halberd::pt::frame_of(p.workload).get());
    }
    if (a.blend > 0.0f) {
        PassConstants c;
        c.more[1] = float(std::clamp(halberd::settings().mesh_blend_width, 1, 100)) * 0.15f;  // in the world (Kirby is about 30 wide)
        for (Image& i : s.seam) size_image(s, i, s.parts.width, s.parts.height, kColour);
        size_image(s, s.blend, s.parts.width, s.parts.height, kColour);
        paint.draw(kSeam, &s.seam[0], &s.parts, nullptr, c);
        int now = 0;
        // (As far as a tenth of the picture's height.)
        for (int step = 1 << int(std::log2(std::max(p.rect[3] - p.rect[1], 20.0f) * 0.05f)); step > 0; step /= 2, now ^= 1) {
            c.more[0] = float(step);
            paint.draw(kNearest, &s.seam[now ^ 1], &s.seam[now], &s.parts, c);
        }
        c.more[0] = a.blend;
        paint.draw(kBlend, &s.blend, &s.seam[now], &s.parts, c, true);
        paint.draw(kBlendLay, nullptr, &s.blend, nullptr, c);
        mark(s, p, "mesh blend");
    }
    if (a.bevel > 0.0f) {
        size_image(s, s.copy, uint32_t(std::ceil(p.width)), uint32_t(std::ceil(p.height)), kColour);
        paint.draw(kCopy, &s.copy, nullptr, nullptr, {}, true);
        PassConstants c;
        c.more[0] = a.bevel * 1.5f;
        c.more[1] = float(std::clamp(halberd::settings().edge_bevel_width, 1, 100)) * 0.16f;  // in the world (Kirby is about 30 wide)
        size_image(s, s.bevel, s.copy.width, s.copy.height, kColour);
        paint.draw(kBevel, &s.bevel, &s.copy, &s.parts, c);
        paint.draw(kBevelLay, nullptr, &s.bevel, &s.copy, c);
        mark(s, p, "edge bevel");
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
    const bool field = a.field > 0.0f && frame != nullptr && looked_at(p).distance > 0.0f;
    const bool mirrors = halberd::pt::enabled() && frame != nullptr && !frame->mirrors.empty() && !p.solid->empty();
    if ((!motion && !mirrors && !field && a.bloom <= 0.0f) || !ready(p)) return;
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
        paint.draw_shining(s.glow, frame != nullptr ? &frame->shining : nullptr);
        // What has a halo is left out of it as blurred as the picture has it there.
        const bool blurred = field && std::any_of(frame->shining.begin(), frame->shining.end(), [](const halberd::pt::Shining& t) { return t.strength < 0.0f; });
        if (blurred) {
            size_image(s, s.halo, width / 2, height / 2, kColour);
            size_image(s, s.halo_blur, width / 2, height / 2, kColour);
            paint.draw(kHalo, &s.halo, &s.glow, &s.focus, {});
            paint.draw(kBlur, &s.halo_blur, &s.halo, nullptr, {});
        }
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
        c.screen[3] = blurred ? -0.9f : 0.9f;
        paint.draw(kUpLay, nullptr, &s.bloom[0], blurred ? &s.halo_blur : &s.glow, c);
        mark(s, p, "bloom");
    }
    paint.set_color(false);
    if (!s.timing) return;
    for (uint32_t i = s.marked; i < kMarks; i++) p.list->writeTimestamp(s.queries.get(), i);  // (all are read)
    s.timed = true;
}

// Whether a see-through thing this far from the camera (on the whole, and
// its nearest and farthest) is drawn over the blur, as it is.
bool halberd::effects::in_focus(const tap::Picture& p, float distance, float nearest, float farthest) {
    if (amounts().field <= 0.0f || distance <= 0.0f) return false;
    const Focus f = looked_at(p);
    if (f.distance <= 0.0f) return false;
    if (f.planet) return f.off(distance) < 0.0f;
    return f.off(distance) < 0.14f && f.off(nearest) < 0.2f && f.off(farthest) < 0.2f;
}

// Whether a see-through draw is what a level is made of (Frame::floors): it is
// blurred by how far off each part of it is.
bool halberd::effects::is_floor(const tap::Picture& p, uint32_t first, uint32_t count) {
    const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::frame_of(p.workload);
    if (frame == nullptr) return false;
    return std::any_of(frame->floors.begin(), frame->floors.end(), [&](const auto& t) { return first < t.first + t.count && t.first < first + count; });
}

void halberd::effects::shutdown() {
    delete g_state;
    g_state = nullptr;
}
