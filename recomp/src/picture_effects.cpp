// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: picture_effects.hpp. A few full-screen passes in RT64's
// own command list, each effect only while its setting is above 0:
//   - ambient occlusion: from the picture's depth at half its size, laid
//     over it depth-aware (EffectOcclusion*);
//   - mesh blend: where a piece goes into another one (a block into the ground,
//     an arm into its body), the two go over into each other;
//   - edge bevel: corners rounded off the same way, face into face, with some
//     light on them (EffectParts, EffectSeam, EffectNearest, EffectEdges*);
//   - motion blur: the solid scene's triangles once more, from RT64's own
//     vertices, with how far each went since the last picture; each thing
//     then trails behind itself (EffectMotion*). RT64 knows the ways only
//     while it draws pictures in between the game's frames;
//   - depth of field: a blur by how far a pixel is before or behind what is
//     looked at, the Kirbys and bosses (EffectFocus, EffectBlur*). See-through
//     things have no depth: they are drawn after it (picture_tap.cpp), and what
//     they change of the picture is blurred by where they are themselves
//     (EffectGlass*, EffectBehind);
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
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "hle/rt64_application.h"
#include "render/rt64_render_worker.h"
#include "plume_render_interface_builders.h"

#include "halberd_shaders/EffectBehindMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBehindPS.hlsl.spirv.h"
#include "halberd_shaders/EffectEdgesNearPS.hlsl.spirv.h"
#include "halberd_shaders/EffectEdgesPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBlurPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectBrightPS.hlsl.spirv.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectCopyPS.hlsl.spirv.h"
#include "halberd_shaders/EffectDownPS.hlsl.spirv.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectFocusPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlassAroundPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlassBlurPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlassLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlassMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlassNearPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlassPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGlowPS.hlsl.spirv.h"
#include "halberd_shaders/EffectGrowPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHalfPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHaloCutPS.hlsl.spirv.h"
#include "halberd_shaders/EffectHaloPS.hlsl.spirv.h"
#include "halberd_shaders/EffectLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMirrorMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMirrorPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionAroundPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionNearPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionPS.hlsl.spirv.h"
#include "halberd_shaders/EffectMotionVS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionLayMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionLayPS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectOcclusionPS.hlsl.spirv.h"
#include "halberd_shaders/EffectNearestPS.hlsl.spirv.h"
#include "halberd_shaders/EffectPartsMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectPartsPS.hlsl.spirv.h"
#include "halberd_shaders/EffectSeamPS.hlsl.spirv.h"
#include "halberd_shaders/EffectShrinkMSPS.hlsl.spirv.h"
#include "halberd_shaders/EffectShrinkPS.hlsl.spirv.h"
#include "halberd_shaders/EffectUpPS.hlsl.spirv.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.spirv.h"
#if defined(_WIN32)
#include "halberd_shaders/EffectBehindMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBehindPS.hlsl.dxil.h"
#include "halberd_shaders/EffectEdgesNearPS.hlsl.dxil.h"
#include "halberd_shaders/EffectEdgesPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBlurPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectBrightPS.hlsl.dxil.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectCopyPS.hlsl.dxil.h"
#include "halberd_shaders/EffectDownPS.hlsl.dxil.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectFocusPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlassAroundPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlassBlurPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlassLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlassMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlassNearPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlassPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGlowPS.hlsl.dxil.h"
#include "halberd_shaders/EffectGrowPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHalfPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHaloCutPS.hlsl.dxil.h"
#include "halberd_shaders/EffectHaloPS.hlsl.dxil.h"
#include "halberd_shaders/EffectLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMirrorMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMirrorPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionAroundPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionNearPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionPS.hlsl.dxil.h"
#include "halberd_shaders/EffectMotionVS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionLayMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionLayPS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectOcclusionPS.hlsl.dxil.h"
#include "halberd_shaders/EffectNearestPS.hlsl.dxil.h"
#include "halberd_shaders/EffectPartsMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectPartsPS.hlsl.dxil.h"
#include "halberd_shaders/EffectSeamPS.hlsl.dxil.h"
#include "halberd_shaders/EffectShrinkMSPS.hlsl.dxil.h"
#include "halberd_shaders/EffectShrinkPS.hlsl.dxil.h"
#include "halberd_shaders/EffectUpPS.hlsl.dxil.h"
#include "halberd_shaders/PathTraceLightVS.hlsl.dxil.h"
#endif
#if defined(__APPLE__)
#include "halberd_shaders/EffectBehindMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBehindPS.hlsl.metal.h"
#include "halberd_shaders/EffectEdgesNearPS.hlsl.metal.h"
#include "halberd_shaders/EffectEdgesPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlurLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectBlurPS.hlsl.metal.h"
#include "halberd_shaders/EffectBrightMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectBrightPS.hlsl.metal.h"
#include "halberd_shaders/EffectCopyMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectCopyPS.hlsl.metal.h"
#include "halberd_shaders/EffectDownPS.hlsl.metal.h"
#include "halberd_shaders/EffectFocusMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectFocusPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlassAroundPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlassBlurPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlassLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlassMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlassNearPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlassPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlowMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectGlowPS.hlsl.metal.h"
#include "halberd_shaders/EffectGrowPS.hlsl.metal.h"
#include "halberd_shaders/EffectHalfMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectHalfPS.hlsl.metal.h"
#include "halberd_shaders/EffectHaloCutPS.hlsl.metal.h"
#include "halberd_shaders/EffectHaloPS.hlsl.metal.h"
#include "halberd_shaders/EffectLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectMirrorMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectMirrorPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionAroundPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionNearPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionPS.hlsl.metal.h"
#include "halberd_shaders/EffectMotionVS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionLayMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionLayPS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectOcclusionPS.hlsl.metal.h"
#include "halberd_shaders/EffectNearestPS.hlsl.metal.h"
#include "halberd_shaders/EffectPartsMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectPartsPS.hlsl.metal.h"
#include "halberd_shaders/EffectSeamPS.hlsl.metal.h"
#include "halberd_shaders/EffectShrinkMSPS.hlsl.metal.h"
#include "halberd_shaders/EffectShrinkPS.hlsl.metal.h"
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
    kOcclusion, kOcclusionLay, kParts, kSeam, kNearest, kEdgesNear, kEdges, kLay, kMotion, kMotionNear, kMotionAround, kCopy, kMotionLay, kFocus, kBehind, kBlur, kBlurLay, kGlass, kGlassNear, kGlassAround, kGlassBlur, kGlassLay, kHalf, kGlow, kHalo, kHaloCut, kMirror, kBright, kDown, kUp, kUpLay, kShrink, kGrow, kPassCount
};

struct Image {
    std::unique_ptr<plume::RenderTexture> texture;
    std::unique_ptr<plume::RenderTextureView> view;
    std::unique_ptr<plume::RenderFramebuffer> framebuffer;
    uint32_t width = 0, height = 0;
    plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
    Layout layout = Layout::UNKNOWN;
};

constexpr int kMips = 6;
constexpr uint32_t kBindings = 11;  // (make_state)

constexpr uint32_t kMarks = 24;
const auto kTell = std::chrono::seconds(std::getenv("HALBERD_STATS") != nullptr ? 10 : 60);  // (how often the times go to the log)
struct State {
    float sky[4] = {};           // what water reflects past the picture
    float sky_seen = 0.0f;           // how much of a sky there is at all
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
    // One for each pass of a picture, and which of our own images is where in it: they
    // stay, picture after picture (writing one takes the driver's time).
    struct Set {
        std::unique_ptr<plume::RenderDescriptorSet> set;
        const plume::RenderTexture* has[kBindings] = {};
    };
    std::vector<Set> sets;
    size_t used = 0;
    Image occlusion, parts, seam[2], edges_near, copy, made, motion, motion_near[2], focus, blur, under, glass[2], glass_near[2], half, glow, halo, halo_blur, bloom[kMips];
    bool half_made = false;  // of this picture
    // A supersampled picture at the size it is shown at (Shown).
    std::unique_ptr<RT64::RenderTarget> shown_color, shown_depth;
    std::unique_ptr<plume::RenderFramebuffer> shown_write, shown_read;  // the depth written, read
    plume::RenderFormat large_format = plume::RenderFormat::UNKNOWN;
    uint32_t large_samples = 0;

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
constexpr plume::RenderFormat kFaces = plume::RenderFormat::R32G32B32A32_FLOAT;  // (a depth, whole numbers)

std::unique_ptr<plume::RenderShader> make_shader(const State& s, const Blob& b, const char* entry) {
    const plume::RenderShaderFormat format = s.app->renderInterface->getCapabilities().shaderFormat;
    const bool spirv = format == plume::RenderShaderFormat::SPIRV, dxil = format == plume::RenderShaderFormat::DXIL;
    const void* data = spirv ? b.spirv : dxil ? b.dxil : b.metal;
    const uint64_t size = spirv ? b.spirv_size : dxil ? b.dxil_size : b.metal_size;
    return data != nullptr && size != 0 ? s.device->createShader(data, size, entry, format) : nullptr;
}

// From the supersampled picture (its `format`, its `samples`) to the shown one and back.
bool make_shown_pipelines(State& s, plume::RenderFormat format, const plume::RenderMultisampling& samples) {
    if (s.passes[kShrink] != nullptr && s.large_format == format && s.large_samples == samples.sampleCount) return true;
    const std::unique_ptr<plume::RenderShader> whole = make_shader(s, FX_BLOB(PathTraceLightVS), "VSMain");
    const std::unique_ptr<plume::RenderShader> shrink = make_shader(s, samples.sampleCount > 1 ? FX_BLOB(EffectShrinkMSPS) : FX_BLOB(EffectShrinkPS), "PSMain");
    const std::unique_ptr<plume::RenderShader> grow = make_shader(s, FX_BLOB(EffectGrowPS), "PSMain");
    if (whole == nullptr || shrink == nullptr || grow == nullptr) return false;
    plume::RenderGraphicsPipelineDesc desc;
    desc.pipelineLayout = s.layout.get();
    desc.vertexShader = whole.get();
    desc.renderTargetFormat[0] = format;
    desc.renderTargetCount = 1;
    desc.depthTargetFormat = RT64::RenderTarget::depthBufferFormat();
    desc.depthEnabled = true;
    desc.depthFunction = plume::RenderComparisonFunction::ALWAYS;
    plume::RenderGraphicsPipelineDesc shrinks = desc;
    shrinks.pixelShader = shrink.get();
    shrinks.depthWriteEnabled = true;
    s.passes[kShrink] = s.device->createGraphicsPipeline(shrinks);
    desc.pixelShader = grow.get();
    desc.multisampling = samples;
    plume::RenderBlendDesc& blend = desc.renderTargetBlend[0];
    blend.blendEnabled = true;
    blend.srcBlend = plume::RenderBlend::ONE, blend.dstBlend = plume::RenderBlend::ZERO;
    blend.blendOp = blend.blendOpAlpha = plume::RenderBlendOperation::ADD;
    blend.srcBlendAlpha = plume::RenderBlend::ZERO, blend.dstBlendAlpha = plume::RenderBlend::ONE;  // (the game's coverage)
    s.passes[kGrow] = s.device->createGraphicsPipeline(desc);
    s.large_format = format;
    s.large_samples = samples.sampleCount;
    return s.passes[kShrink] != nullptr && s.passes[kGrow] != nullptr;
}

bool make_pipelines(State& s, plume::RenderFormat format, const plume::RenderMultisampling& samples) {
    if (s.passes[0] != nullptr && s.format == format && s.samples == samples.sampleCount) return true;
    const auto shader = [&](const Blob& b, const char* entry) { return make_shader(s, b, entry); };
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
        {kOcclusion, many ? FX_BLOB(EffectOcclusionMSPS) : FX_BLOB(EffectOcclusionPS), false, plume::RenderFormat::R16G16_FLOAT, B::ONE, B::ZERO},
        {kOcclusionLay, many ? FX_BLOB(EffectOcclusionLayMSPS) : FX_BLOB(EffectOcclusionLayPS), true, format, B::DEST_COLOR, B::ZERO},
        {kParts, many ? FX_BLOB(EffectPartsMSPS) : FX_BLOB(EffectPartsPS), false, kFaces, B::ONE, B::ZERO},
        {kSeam, FX_BLOB(EffectSeamPS), false, kFaces, B::ONE, B::ZERO},
        {kNearest, FX_BLOB(EffectNearestPS), false, kFaces, B::ONE, B::ZERO},
        {kEdgesNear, FX_BLOB(EffectEdgesNearPS), false, plume::RenderFormat::R8_UNORM, B::ONE, B::ZERO},
        {kEdges, FX_BLOB(EffectEdgesPS), false, kColour, B::ONE, B::ZERO},
        {kLay, FX_BLOB(EffectLayPS), true, format, B::ONE, B::ZERO},
        {kMotion, many ? FX_BLOB(EffectMotionMSPS) : FX_BLOB(EffectMotionPS), false, plume::RenderFormat::R16G16_FLOAT, B::ONE, B::ZERO},
        {kMotionNear, FX_BLOB(EffectMotionNearPS), false, kColour, B::ONE, B::ZERO},
        {kMotionAround, FX_BLOB(EffectMotionAroundPS), false, kColour, B::ONE, B::ZERO},
        {kCopy, many ? FX_BLOB(EffectCopyMSPS) : FX_BLOB(EffectCopyPS), false, kColour, B::ONE, B::ZERO},
        {kMotionLay, FX_BLOB(EffectMotionLayPS), false, kColour, B::ONE, B::ZERO},
        {kFocus, many ? FX_BLOB(EffectFocusMSPS) : FX_BLOB(EffectFocusPS), false, kColour, B::ONE, B::ZERO},
        {kBehind, many ? FX_BLOB(EffectBehindMSPS) : FX_BLOB(EffectBehindPS), false, kColour, B::ZERO, B::ONE},
        {kBlur, FX_BLOB(EffectBlurPS), false, kColour, B::ONE, B::ZERO},
        {kBlurLay, FX_BLOB(EffectBlurLayPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kGlass, many ? FX_BLOB(EffectGlassMSPS) : FX_BLOB(EffectGlassPS), false, kColour, B::ONE, B::ZERO},
        {kGlassNear, FX_BLOB(EffectGlassNearPS), false, kColour, B::ONE, B::ZERO},
        {kGlassAround, FX_BLOB(EffectGlassAroundPS), false, kColour, B::ONE, B::ZERO},
        {kGlassBlur, FX_BLOB(EffectGlassBlurPS), false, kColour, B::ONE, B::ZERO},
        {kGlassLay, FX_BLOB(EffectGlassLayPS), true, format, B::SRC_ALPHA, B::INV_SRC_ALPHA},
        {kHalf, many ? FX_BLOB(EffectHalfMSPS) : FX_BLOB(EffectHalfPS), false, kColour, B::ONE, B::ZERO},
        {kGlow, many ? FX_BLOB(EffectGlowMSPS) : FX_BLOB(EffectGlowPS), false, kColour, B::ONE, B::ZERO},
        {kHalo, FX_BLOB(EffectHaloPS), false, kColour, B::ONE, B::ZERO},
        {kHaloCut, FX_BLOB(EffectHaloCutPS), false, kColour, B::DEST_COLOR, B::ZERO},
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
            desc.depthFunction = k.pass == kOcclusionLay ? plume::RenderComparisonFunction::GREATER : plume::RenderComparisonFunction::ALWAYS;
        }
        plume::RenderBlendDesc& blend = desc.renderTargetBlend[0];
        blend.blendEnabled = k.onto || k.src != B::ONE || k.dst != B::ZERO;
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
    b.addTexture(11);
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
    if (i.texture != nullptr && i.width == width && i.height == height && i.format == format) return;
    for (State::Set& set : s.sets) std::replace(std::begin(set.has), std::end(set.has), static_cast<const plume::RenderTexture*>(i.texture.get()), static_cast<const plume::RenderTexture*>(nullptr));
    i.framebuffer.reset(), i.view.reset(), i.texture.reset();
    i.texture = s.device->createTexture(plume::RenderTextureDesc::ColorTarget(width, height, format));
    i.view = i.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
    const plume::RenderTexture* attachment = i.texture.get();
    i.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
    i.width = width, i.height = height, i.format = format;
    i.layout = Layout::UNKNOWN;
}

void to_layout(const Picture& p, Image& i, Layout layout) {
    if (i.layout == layout) return;
    p.list->barriers(layout == Layout::COPY_DEST ? plume::RenderBarrierStage::COPY : plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(i.texture.get(), layout));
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
    auto part = [](bool all, const halberd::Effect& e) { return !all || !e.on ? 0.0f : float(std::clamp(e.amount, 0, 100)) / 100.0f; };
    return {part(s.effects, s.bloom), part(s.effects, s.depth_of_field), part(s.effects, s.ambient_occlusion), part(s.effects, s.motion_blur),
            part(s.experimental, s.edge_bevel), part(s.experimental, s.mesh_blend)};
}

// (Those of shaders/ with depthAt.)
constexpr bool reads_depth(Pass pass) {
    return pass == kOcclusion || pass == kOcclusionLay || pass == kParts || pass == kMotion || pass == kFocus || pass == kBehind || pass == kGlow || pass == kMirror || pass == kShrink;
}

// Draws one pass: into `to`, or onto the picture.
class Painter {
public:
    Painter(State& s, const Picture& p) : s_(s), p_(p) {}

    void set_color(bool readable) {
        turn_color(readable ? Layout::SHADER_READ : Layout::COLOR_WRITE);
    }

    // The picture as it is.
    void copy(Image& to) {
        const RT64::RenderTarget& from = *p_.color;
        if (from.multisampling.sampleCount > 1) {
            size_image(s_, to, from.width, from.height, kColour);
            draw(kCopy, &to, nullptr, nullptr, {}, true);
            return;
        }
        size_image(s_, to, from.width, from.height, from.format);
        turn_color(Layout::COPY_SOURCE);
        to_layout(p_, to, Layout::COPY_DEST);
        p_.list->copyTexture(to.texture.get(), from.texture.get());
    }

    // `reads`: the picture's own colour is read; `copy`: a copy of it is. `shown`: read in place of `first`.
    void begin(Pass pass, Image* to, Image* first, Image* second, PassConstants c, bool reads, const RT64::RenderTarget* shown = nullptr, Image* third = nullptr,
               Image* copy = nullptr) {
        if (first != nullptr) to_layout(p_, *first, Layout::SHADER_READ);
        if (second != nullptr) to_layout(p_, *second, Layout::SHADER_READ);
        if (third != nullptr) to_layout(p_, *third, Layout::SHADER_READ);
        if (copy != nullptr) to_layout(p_, *copy, Layout::SHADER_READ);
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
            p_.list->setViewports(plume::RenderViewport(p_.off, p_.off, p_.width, p_.height));
            p_.list->setScissors(area(p_));
        }
        if (s_.used == s_.sets.size()) {
            s_.sets.emplace_back().set = s_.set_builder.create(s_.device);
            s_.sets.back().set->setBuffer(0, s_.constants.get(), sizeof(Constants));
            s_.sets.back().set->setSampler(5, s_.sampler.get());
        }
        State::Set& kept = s_.sets[s_.used++];
        plume::RenderDescriptorSet* set = kept.set.get();
        const auto put = [&](uint32_t at, const Image* image) {
            if (image == nullptr || kept.has[at] == image->texture.get()) return;
            set->setTexture(at, image->texture.get(), Layout::SHADER_READ, image->view.get());
            kept.has[at] = image->texture.get();
        };
        // (RT64's own are written each time: it may have made them anew.)
        const auto put_target = [&](uint32_t at, const RT64::RenderTarget& target, Layout layout) {
            set->setTexture(at, target.texture.get(), layout, target.textureView.get());
            kept.has[at] = nullptr;
        };
        put(1, copy), put(3, first), put(4, second), put(10, third);
        if (reads) put_target(1, *p_.color, Layout::SHADER_READ);
        if (shown != nullptr) put_target(3, *shown, Layout::SHADER_READ);
        if (reads_depth(pass)) put_target(2, *p_.depth, Layout::DEPTH_READ);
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

    void draw(Pass pass, Image* to, Image* first, Image* second, const PassConstants& c, bool reads = false, Image* third = nullptr, Image* copy = nullptr) {
        begin(pass, to, first, second, c, reads, nullptr, third, copy);
        p_.list->setIndexBuffer(nullptr);
        p_.list->drawInstanced(3, 1, 0, 0);
    }

    // Changes the picture by what is around each pixel. Only the pixels it is
    // changed at are made, beside it, and then laid over it: a copy of all of
    // it to read from takes longer.
    void change(Pass pass, Image* first, Image* second, const PassConstants& c, Image* third = nullptr) {
        const RT64::RenderTarget& from = *p_.color;
        const bool many = from.multisampling.sampleCount > 1;
        if (many) copy(s_.copy);
        size_image(s_, s_.made, from.width, from.height, kColour);
        begin(pass, &s_.made, first, second, c, !many, nullptr, third, many ? &s_.copy : nullptr);
        p_.list->setScissors(area(p_));
        p_.list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
        p_.list->setIndexBuffer(nullptr);
        p_.list->drawInstanced(3, 1, 0, 0);
        draw(kLay, nullptr, &s_.made, nullptr, {});
    }

    // The scene's triangles, by RT64's own calls.
    void draw_scene(Image& to) {
        begin_scene(kMotion, to);
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        // (Those that lie one after the other, at once.)
        const RT64::InstanceDrawCall* last = nullptr;
        uint32_t first = 0, count = 0;
        const auto same = [](const auto& a, const auto& b) { return a.x == b.x && a.y == b.y; };
        for (const uint32_t i : *p_.solid) {
            const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[i];
            if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles || call.triangles.vertexTestZ || call.triangles.scissor.isEmpty()) continue;
            if (last == nullptr || call.triangles.indexStart != first + count || !same(call.triangles.screenScale, last->triangles.screenScale) ||
                !same(call.triangles.screenOffset, last->triangles.screenOffset)) {
                if (last != nullptr) triangles(*last, {}, first, count);
                first = call.triangles.indexStart, count = 0;
                last = &call;
            }
            count += call.triangles.faceCount * 3;
        }
        if (last != nullptr) triangles(*last, {}, first, count);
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

    // Those without a depth of their own, into the half-sized picture of what
    // is out of focus.
    void draw_behind(Image& to, const std::vector<halberd::pt::Shining>& list) {
        if (list.empty()) return;
        begin(kBehind, &to, nullptr, nullptr, {}, false);
        p_.list->setScissors(plume::RenderRect(0, 0, int32_t(p_.rect[2] - p_.rect[0]) / 2, int32_t(to.height)));  // (EffectGlassPS's left part)
        half_triangles(list);
    }

    // Water and ice, with `picture` as it is without the reflections: what is
    // of `glass`, or of none (null).
    bool has_mirrors(const halberd::pt::Frame& frame, const halberd::tap::Glass* glass) const {
        return std::any_of(frame.mirrors.begin(), frame.mirrors.end(), [&](const halberd::pt::Mirror& m) { return is_of(m.first, glass); });
    }
    void draw_mirrors(Image& picture, const halberd::pt::Frame& frame, const halberd::tap::Glass* glass) {
        begin(kMirror, nullptr, &picture, nullptr, {}, false);
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        p_.list->setIndexBuffer(&r.indexBufferView);
        const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p_.solid->front()];
        if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles) return;
        for (const halberd::pt::Mirror& m : frame.mirrors) {
            if ((m.first + m.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) break;
            if (!is_of(m.first, glass)) continue;
            PassConstants c;
            c.size[0] = m.shine, c.size[1] = m.bends;
            c.size[2] = float(picture.width), c.size[3] = float(picture.height);
            c.more[0] = m.waves, c.more[1] = m.fades, c.more[2] = m.sky;
            triangles(call, c, m.first * 3, m.count * 3);
        }
    }

private:
    bool is_of(uint32_t triangle, const halberd::tap::Glass* glass) const {
        const auto in = [&](const halberd::tap::Glass& g) {
            return std::any_of(g.triangles.begin(), g.triangles.end(), [&](const auto& t) { return triangle >= t.first && triangle < t.first + t.count; });
        };
        return glass != nullptr ? in(*glass) : std::none_of(p_.glass->begin(), p_.glass->end(), in);
    }

    void begin_scene(Pass pass, Image& to) {
        begin(pass, &to, nullptr, nullptr, {}, false);
        p_.list->setViewports(plume::RenderViewport(p_.off, p_.off, p_.width, p_.height));
        p_.list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
        p_.list->setIndexBuffer(&p_.queue->framebufferRenderer->indexBufferView);
    }

    void half_triangles(const std::vector<halberd::pt::Shining>& list, float size = 0.5f) {
        if (p_.solid->empty()) return;
        const RT64::FramebufferRenderer& r = *p_.queue->framebufferRenderer;
        const RT64::InstanceDrawCall& call = r.instanceDrawCallVector[p_.solid->front()];
        if (call.type != RT64::InstanceDrawCall::Type::IndexedTriangles) return;
        const float left = size == 1.0f ? 0.0f : p_.rect[0], top = size == 1.0f ? 0.0f : p_.rect[1];
        p_.list->setViewports(plume::RenderViewport((p_.off - left) * size, (p_.off - top) * size, p_.width * size, p_.height * size));
        p_.list->setIndexBuffer(&r.indexBufferView);
        for (const halberd::pt::Shining& t : list) {
            if ((t.first + t.count) * 3 * sizeof(uint32_t) > r.indexBufferView.size) break;
            PassConstants c;
            c.size[0] = t.strength;
            for (int k = 0; k < 3; k++) c.more[k] = float(t.color >> (8 * k) & 0xFF) / 255.0f;
            c.more[3] = t.color != 0 ? 1.0f : 0.0f;
            if (size == 1.0f) c.more[0] = float(t.color >> 16 & 0x7FFF), c.more[1] = float(t.color & 0xFFFF), c.more[2] = float(t.color >> 31);  // (Frame::parts)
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

    void turn_color(Layout layout) {
        if (layout == color_layout_) return;
        p_.list->barriers(layout == Layout::COPY_SOURCE ? plume::RenderBarrierStage::COPY : plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(p_.color->texture.get(), layout));
        color_layout_ = layout;
    }

    State& s_;
    const Picture& p_;
    Layout color_layout_ = Layout::COLOR_WRITE;
};

// A supersampled picture's effects are done at the size it is shown at: on a
// smaller picture, which then goes back onto it. More pixels would show
// nothing more of them, and cost as many times more.
class Shown {
public:
    explicit Shown(const Picture& large) : large_(large), small_(large) {
        times_ = int(std::max(large.color->downsampleMultiplier, 1u));
        if (times_ == 1 || g_failed || (g_state == nullptr && !make_state(large.app))) return;
        State& s = *g_state;
        if (!make_shown_pipelines(s, large.color->format, large.color->multisampling)) return;
        const float k = float(times_);
        const uint32_t w = uint32_t(std::ceil(large.width / k)), h = uint32_t(std::ceil(large.height / k));
        if (s.shown_color == nullptr || s.shown_color->width != w || s.shown_color->height != h || s.shown_color->format != large.color->format) {
            s.shown_write.reset(), s.shown_read.reset();
            const plume::RenderMultisampling one;
            RT64::RenderWorker* worker = large.app->workloadGraphicsWorker.get();
            s.shown_color = std::make_unique<RT64::RenderTarget>(0, RT64::Framebuffer::Type::Color, one, large.color->usesHDR);
            s.shown_depth = std::make_unique<RT64::RenderTarget>(0, RT64::Framebuffer::Type::Depth, one, false);
            s.shown_color->setupColor(worker, w, h);
            s.shown_depth->setupDepth(worker, w, h);
            const plume::RenderTexture* color = s.shown_color->texture.get();
            s.shown_write = s.device->createFramebuffer(plume::RenderFramebufferDesc(&color, 1, s.shown_depth->texture.get()));
            s.shown_read = s.device->createFramebuffer(plume::RenderFramebufferDesc(&color, 1, s.shown_depth->texture.get(), true));
        }
        small_.color = s.shown_color.get(), small_.depth = s.shown_depth.get();
        small_.framebuffer = s.shown_read.get();
        small_.width /= k, small_.height /= k;
        small_.scale_x /= k, small_.scale_y /= k;
        small_.rect[0] = std::ceil(large.rect[0] / k), small_.rect[1] = std::ceil(large.rect[1] / k);
        small_.rect[2] = std::floor(large.rect[2] / k), small_.rect[3] = std::floor(large.rect[3] / k);
        // (EffectShrinkPS: the depth of the pixel right and down of the middle.)
        const float off = (float(times_ / 2) + 0.5f - k * 0.5f);
        small_.off = -off / k;
        for (int r = 0; r < 4; r++) {
            small_.world_from_target[12 + r] += off * (large.world_from_target[r] + large.world_from_target[4 + r]);
            small_.world_from_target[r] *= k, small_.world_from_target[4 + r] *= k;
        }
        for (int i : {0, 2}) small_.target_from_clip[i] = (large.target_from_clip[i] - off) / k, small_.target_from_clip[i + 1] /= k;
        small_.draw_glass = [this](size_t which) {
            back();
            large_.list->setFramebuffer(large_.framebuffer);
            large_.draw_glass(which);
            take();
        };
        ready_ = true;
        take();
    }
    Shown(const Shown&) = delete;
    Shown& operator=(const Shown&) = delete;

    const Picture& picture() const { return ready_ ? small_ : large_; }

    // The effects onto the large one.
    void back() {
        if (!ready_) return;
        PassConstants c;
        c.more[0] = float(times_);
        Painter paint(*g_state, large_);
        large_.list->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(small_.color->texture.get(), Layout::SHADER_READ));
        paint.begin(kGrow, nullptr, nullptr, nullptr, c, false, small_.color);
        large_.list->setScissors(plume::RenderRect(int32_t(small_.rect[0]) * times_, int32_t(small_.rect[1]) * times_, int32_t(small_.rect[2]) * times_, int32_t(small_.rect[3]) * times_));
        large_.list->setIndexBuffer(nullptr);
        large_.list->drawInstanced(3, 1, 0, 0);
        large_.list->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(small_.color->texture.get(), Layout::COLOR_WRITE));
    }

private:
    void take() {
        PassConstants c;
        c.more[0] = float(times_);
        const plume::RenderTextureBarrier before[] = {{small_.color->texture.get(), Layout::COLOR_WRITE}, {small_.depth->texture.get(), Layout::DEPTH_WRITE}};
        large_.list->barriers(plume::RenderBarrierStage::GRAPHICS, before, 2);
        Painter paint(*g_state, large_);
        paint.begin(kShrink, nullptr, nullptr, nullptr, c, true);
        large_.list->setFramebuffer(g_state->shown_write.get());
        large_.list->setViewports(plume::RenderViewport(0.0f, 0.0f, small_.width, small_.height));
        large_.list->setScissors(plume::RenderRect(0, 0, int32_t(small_.color->width), int32_t(small_.color->height)));
        large_.list->setIndexBuffer(nullptr);
        large_.list->drawInstanced(3, 1, 0, 0);
        paint.set_color(false);
        large_.list->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(small_.depth->texture.get(), Layout::DEPTH_READ));
    }

    const Picture& large_;
    Picture small_;
    int times_ = 1;
    bool ready_ = false;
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

// What is looked at: how far from the camera, nearest and farthest (pt::Frame),
// and how far before and behind it is sharp too, part of the way. Without it
// (the title, a cutscene without Kirby) all gets sharp.
struct Focus {
    float distance = 0.0f, nearest = 0.0f, farthest = 0.0f, sharp = 0.0f;
    float strength = 0.0f;
    bool planet = false;  // a planet, with all that is around it
    // Whether something from `from` to `to` is sharp, all of it (outOfFocus, EffectCommon.hlsli).
    bool all_sharp(float from, float to) const { return nearest - from < from * sharp && to - farthest < to * sharp; }
};
Focus g_focus;  // of the picture being drawn

// Eased, as what is looked at comes and goes.
void look(const Picture& p) {
    static std::chrono::steady_clock::time_point then;
    static uint32_t was = 0;
    static float ahead = 1.0f, behind = 1.0f;  // the nearest and the farthest, next to the first
    uint32_t state;
    std::memcpy(&state, p.app->core.RDRAM + 0xBE4F0, 4);
    const auto now = std::chrono::steady_clock::now();
    const float passed = std::chrono::duration<float>(now - then).count();
    const bool fresh = state != was || passed > 0.3f;
    const float part = fresh ? 1.0f : 1.0f - std::exp(-passed / 0.25f);
    then = now, was = state;
    float at[3] = {};
    if (const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::frame_of(p.workload)) {
        for (int k = 0; k < 3; k++) at[k] = frame->prev_looked_at[k] + (frame->looked_at[k] - frame->prev_looked_at[k]) * p.weight;
    }
    Focus& f = g_focus;
    const bool seen = at[0] > 0.0f;
    f.strength += ((seen ? 1.0f : 0.0f) - f.strength) * part;
    f.planet = state == 11;
    // (A planet: its near side, not its middle. The level select: the notebook and all that lies on it.)
    f.sharp = f.planet ? 0.4f : state == 12 ? 0.45f : 0.1f;
    if (!seen) return;
    ahead += (at[1] / at[0] - ahead) * part, behind += (at[2] / at[0] - behind) * part;
    f.distance = at[0], f.nearest = at[0] * ahead * (f.planet ? 0.75f : 1.0f), f.farthest = at[0] * behind;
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
    c.focus[0] = g_focus.nearest;
    c.focus[1] = a.field * g_focus.strength * tall * 0.022f;
    c.focus[2] = g_focus.sharp;
    c.focus[3] = g_focus.farthest;
    c.bloom[0] = g_focus.planet ? 10.0f : 0.15f;  // (the planet select's sky is all see-through: it is no light)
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
            s.sky_seen += ((frame->sky_found ? 1.0f : 0.0f) - s.sky_seen) * (fresh ? 1.0f : 0.05f);
            s.sky_frame = p.workload;
        }
        std::memcpy(c.sky, s.sky, sizeof(c.sky));
        c.sky[3] = s.sky_seen;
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

bool halberd::effects::field() {
    return amounts().field * g_focus.strength > 0.01f;
}

void halberd::effects::scene_drawn(const tap::Picture& large) {
    look(large);
    if (g_state != nullptr) {
        g_state->used = 0;
        g_state->half_made = false;
        start_timing(*g_state, large);
    }
    const Amounts a = amounts();
    if (a.occlusion + a.bloom + a.bevel + a.blend <= 0.0f) return;
    Shown shown(large);
    const Picture& p = shown.picture();
    if (!ready(p)) return;
    State& s = *g_state;
    Painter paint(s, p);
    mark(s, p, "");
    const uint32_t width = uint32_t(p.rect[2] - p.rect[0]) / 2, height = uint32_t(p.rect[3] - p.rect[1]) / 2;
    if (a.occlusion > 0.0f) {
        size_image(s, s.occlusion, width, height, plume::RenderFormat::R16G16_FLOAT);
        paint.draw(kOcclusion, &s.occlusion, nullptr, nullptr, {});
        paint.draw(kOcclusionLay, nullptr, &s.occlusion, nullptr, {});
        mark(s, p, "ambient occlusion");
    }
    if (a.bevel + a.blend > 0.0f) {
        const uint32_t w = uint32_t(std::ceil(p.width)), h = uint32_t(std::ceil(p.height));
        size_image(s, s.parts, w, h, kFaces);
        for (Image& i : s.seam) size_image(s, i, (w + 3) / 4, (h + 3) / 4, kFaces);  // (kCell, EffectFaces.hlsli)
        size_image(s, s.edges_near, (w + 3) / 4, (h + 3) / 4, plume::RenderFormat::R8_UNORM);
        paint.draw_parts(s.parts, halberd::pt::frame_of(p.workload).get());
        mark(s, p, "faces");
        // How many pixels wide something of the world is as far off as what is looked at.
        const float* m = p.clip_from_world;
        const float up = std::sqrt(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]), tall = p.rect[3] - p.rect[1], at = g_focus.distance;
        const float pixels = at > 0.0f ? up * tall * 0.5f / at : tall / 200.0f;
        // How wide to either side, in the world (Kirby is about 30 wide).
        const auto reach = [](float amount, int width, float widest) { return amount > 0.0f ? float(std::clamp(width, 1, 100)) * 0.01f * widest : 0.0f; };
        PassConstants c;
        c.more[0] = reach(a.bevel, halberd::settings().edge_bevel_width, 12.0f), c.more[1] = reach(a.blend, halberd::settings().mesh_blend_width, 15.0f);
        c.more[3] = a.bevel, c.screen[1] = a.blend;
        c.screen[2] = tall * 0.005f * std::min(float(halberd::settings().edge_bevel_width) / 25.0f, 1.0f);  // (far off, too)
        // As wide as it is twice nearer than that, but no more than a sixth of the picture.
        c.screen[0] = std::clamp(std::max(std::max(c.more[0], c.more[1]) * pixels * 2.0f, c.screen[2] * 2.0f), 8.0f, std::max(tall / 6.0f, 8.0f));
        paint.draw(kSeam, &s.seam[0], &s.parts, nullptr, c);
        mark(s, p, "lines");
        int now = 0;
        for (int step = 1 << int(std::log2(c.screen[0] * 0.25f)); step > 0; step /= 2, now ^= 1) {
            c.more[2] = float(step);
            paint.draw(kNearest, &s.seam[now ^ 1], &s.seam[now], &s.parts, c);
        }
        mark(s, p, "lines spread");
        paint.draw(kEdgesNear, &s.edges_near, &s.seam[now], nullptr, c);
        paint.change(kEdges, &s.seam[now], &s.parts, c, &s.edges_near);
        mark(s, p, "edges");
    }
    if (a.bloom > 0.0f) {
        size_image(s, s.half, width, height, kColour);
        paint.draw(kHalf, &s.half, nullptr, nullptr, {}, true);
        paint.set_color(false);
        s.half_made = true;
        mark(s, p, "half size");
    }
    if (a.occlusion + a.bevel + a.blend > 0.0f) shown.back();
}

void halberd::effects::all_drawn(const tap::Picture& large) {
    const Amounts a = amounts();
    const bool motion = a.motion > 0.0f && large.moving && !large.solid->empty();
    const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::enabled() || a.bloom + a.field > 0.0f ? halberd::pt::frame_of(large.workload) : nullptr;
    const bool field = halberd::effects::field();
    const bool mirrors = halberd::pt::enabled() && frame != nullptr && !frame->mirrors.empty() && !large.solid->empty();
    if (!motion && !mirrors && !field && a.bloom <= 0.0f) return;
    Shown shown(large);
    const Picture& p = shown.picture();
    if (!ready(p)) return;
    State& s = *g_state;
    const uint32_t width = uint32_t(p.rect[2] - p.rect[0]), height = uint32_t(p.rect[3] - p.rect[1]);
    Painter paint(s, p);
    mark(s, p, "");
    const uint32_t w = uint32_t(std::ceil(p.width)), h = uint32_t(std::ceil(p.height));
    const auto reflect = [&](const halberd::tap::Glass* of) {
        if (!mirrors || !paint.has_mirrors(*frame, of)) return;
        paint.copy(s.copy);
        paint.draw_mirrors(s.copy, *frame, of);
        mark(s, p, "reflections");
    };
    reflect(nullptr);
    const auto move = [&] {
        if (!motion) return;
        size_image(s, s.motion, w, h, plume::RenderFormat::R16G16_FLOAT);
        paint.draw_scene(s.motion);
        for (Image& cells : s.motion_near) size_image(s, cells, (w + 15) / 16, (h + 15) / 16, kColour);  // (kMotionCell, EffectCommon.hlsli)
        paint.draw(kMotionNear, &s.motion_near[0], &s.motion, nullptr, {});
        paint.draw(kMotionAround, &s.motion_near[1], &s.motion_near[0], nullptr, {});
        paint.change(kMotionLay, &s.motion, &s.motion_near[1], {});
        mark(s, p, "motion blur");
    };
    if (field) {
        size_image(s, s.focus, width / 2, height / 2, kColour);
        size_image(s, s.blur, width / 2, height / 2, kColour);
        paint.draw(kFocus, &s.focus, nullptr, nullptr, {}, true);
        if (frame != nullptr) paint.draw_behind(s.focus, frame->backdrop);
        paint.draw(kBlur, &s.blur, &s.focus, nullptr, {});
        paint.draw(kBlurLay, nullptr, &s.blur, nullptr, {});
        mark(s, p, "depth of field");
    }
    // See-through things over that, blurred by their own distance: what they
    // change of the picture is. The level's own move with it (motion blur).
    for (size_t i = 0; i < p.glass->size(); i++) {
        const halberd::tap::Glass& g = (*p.glass)[i];
        if (i == 1) move();
        const bool blurred = field && !g_focus.all_sharp(g.nearest, g.farthest);
        if (blurred) paint.copy(s.under);
        paint.set_color(false);
        p.list->setFramebuffer(p.framebuffer);
        p.draw_glass(i);
        mark(s, p, "see-through things");
        reflect(&g);
        if (!blurred) continue;
        std::vector<halberd::pt::Shining> shapes;
        for (const halberd::tap::Triangles& t : g.triangles) shapes.push_back({t.first, t.count, -1.0f});
        for (Image& both : s.glass) size_image(s, both, std::max(width / 2, 1u) * 2, height / 2, kColour);  // (side by side)
        paint.draw(kGlass, &s.glass[0], &s.under, &s.focus, {}, true);
        paint.draw_behind(s.glass[0], shapes);
        for (Image& cells : s.glass_near) size_image(s, cells, (width / 2 + 7) / 8, (height / 2 + 7) / 8, kColour);  // (kGlassCell)
        paint.draw(kGlassNear, &s.glass_near[0], &s.glass[0], nullptr, {});
        paint.draw(kGlassAround, &s.glass_near[1], &s.glass_near[0], nullptr, {});
        paint.draw(kGlassBlur, &s.glass[1], &s.glass[0], &s.glass_near[1], {});
        paint.draw(kGlassLay, nullptr, &s.glass[1], &s.under, {}, false, &s.focus);
        paint.draw_behind(s.focus, shapes);  // (for what comes over it, and the halos)
        mark(s, p, "their depth of field");
    }
    if (a.bloom > 0.0f && s.half_made) {
        size_image(s, s.glow, width / 2, height / 2, kColour);
        paint.draw_shining(s.glow, frame != nullptr ? &frame->shining : nullptr);
        // What has a halo is left out of it as blurred as the picture has it there.
        const bool halos = frame != nullptr && std::any_of(frame->shining.begin(), frame->shining.end(), [](const halberd::pt::Shining& t) { return t.strength < 0.0f; });
        const bool blurred = field && halos;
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
        if (halos) {
            PassConstants cut;
            cut.screen[3] = blurred ? -0.9f : 0.9f;
            cut.more[0] = 0.012f * float(height) / float(width), cut.more[1] = 0.012f;  // (how far the halo fades in)
            paint.draw(kHaloCut, &s.bloom[0], blurred ? &s.halo_blur : &s.glow, nullptr, cut);
        }
        c.screen[0] = p.rect[0], c.screen[1] = p.rect[1];
        c.screen[2] = a.bloom * 4.0f / ((1.0f - std::pow(0.85f, float(mips))) / 0.15f);
        c.more[0] = 1.0f;  // (onto the picture)
        paint.draw(kUpLay, nullptr, &s.bloom[0], nullptr, c);
        mark(s, p, "bloom");
    }
    paint.set_color(false);
    shown.back();
    if (!s.timing) return;
    for (uint32_t i = s.marked; i < kMarks; i++) p.list->writeTimestamp(s.queries.get(), i);  // (all are read)
    s.timed = true;
}

bool halberd::effects::of_level(uint64_t workload, uint32_t first, uint32_t count) {
    const std::shared_ptr<const halberd::pt::Frame> frame = halberd::pt::frame_of(workload);
    return frame != nullptr && std::any_of(frame->level_glass.begin(), frame->level_glass.end(), [&](const auto& t) { return first < t.first + t.count && t.first < first + count; });
}

void halberd::effects::shutdown() {
    delete g_state;
    g_state = nullptr;
}
