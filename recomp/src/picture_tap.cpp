// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: picture_tap.hpp. RT64's workload worker has its command
// list and queue behind plume's interfaces. Tap is a command list that hands
// everything to RT64's own and remembers what is set; TapQueue gives the
// real queue the real list. RT64 sets a draw's index (RasterParams) before
// each draw, in the order of the workload's calls, so what is about to be
// drawn is known, with the game's own render mode.
//
// See-through things have no place in the depth: they wait for what goes by it,
// the light and the depth of field (which blurs each by its own distance).
//
// HALBERD_TAP_LOG=1 prints what the frames draw, each new kind of frame once:
// S solid with depth, s solid without writing depth, D decal, X see-through with depth,
// x see-through without, n solid without depth, r rectangle,
// f fill; '|' where the picture is handed over.

#include "picture_tap.hpp"

#include "path_trace.hpp"
#include "picture_effects.hpp"

#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <vector>

#include "hle/rt64_application.h"
#include "render/rt64_render_worker.h"
#include "shared/rt64_raster_params.h"

#include "halberd.hpp"  // (after RT64: on Windows its includes leave out what RT64's need)

namespace {

using halberd::tap::Picture;

enum Kind : char {
    kSolid = 'S', kSolidOver = 's', kDecal = 'D', kGlass = 'X', kGlassFlat = 'x', kFlat = 'n', kRect = 'r', kFill = 'f', kNone = '-'
};

Kind kind_of(const RT64::Projection& proj, const RT64::GameCall& call) {
    const interop::OtherMode& mode = call.callDesc.otherMode;
    if (mode.cycleType() == G_CYC_FILL) return kFill;
    if (call.callDesc.extendedType != RT64::DrawExtendedType::None) return kNone;
    if (proj.type == RT64::Projection::Type::Rectangle) return kRect;
    // (The blender's last cycle puts the colour over what is there by its alpha.)
    const uint32_t shift = mode.cycleType() == G_CYC_2CYCLE ? 16 : 18;
    const uint32_t inputs = (mode.L >> shift) & 0x3333;  // p, a, m, b
    const bool blend = mode.forceBlend() && inputs == 0x0010;
    const bool depth = mode.zCmp();
    if (depth && mode.zMode() == ZMODE_DEC) return kDecal;
    // (Blended, but solid: it has a place in the depth, and fades at its rim.)
    const bool faded = blend && depth && mode.zUpd() && mode.zMode() == ZMODE_OPA;
    if ((blend && !faded) || mode.zMode() == ZMODE_XLU) return depth ? kGlass : kGlassFlat;
    if (!depth && !mode.zUpd()) return kFlat;
    return mode.zUpd() ? kSolid : kSolidOver;
}

// How long a picture takes, for the log: RT64 makes one ready, records it and waits
// until it is drawn, then the next one.
class Times {
public:
    using Clock = std::chrono::steady_clock;
    void begun() { at_[0] = Clock::now(), scene_ = recorded_ = false; }
    void has_scene(uint64_t workload) { scene_ = true, now_ = workload; }  // (else it is not counted)
    void recorded() { at_[1] = Clock::now(), recorded_ = true; }
    // (RT64's idle thread sends the list too, with nothing of ours in it.)
    void sent(const plume::RenderCommandFence* fence) {
        if (scene_ && std::exchange(recorded_, false)) fence_ = fence, at_[2] = Clock::now();
    }
    void drawn(const plume::RenderCommandFence* fence) {
        if (fence != fence_) return;
        fence_ = nullptr;
        // (The least of a game's frame: for some it waits, for the screen or the game.)
        const double gap = ms(done_, at_[0]);
        if (now_ != workload_) {
            if (least_ < 100.0) ready_ += least_, frames_++;
            workload_ = now_, least_ = 1e9;
        } else {
            least_ = std::min(least_, gap);
        }
        done_ = Clock::now();
        recording_ += ms(at_[0], at_[1]), drawing_ += ms(at_[2], done_);
        pictures_++;
        if (ms(told_, done_) < (std::getenv("HALBERD_STATS") != nullptr ? 10000.0 : 60000.0)) return;
        fprintf(stdout, "[halberd] a picture: made ready in %.2f ms, recorded in %.2f ms, drawn in %.2f ms (all of it: RT64, effects, path tracing)\n",
                ready_ / std::max(frames_, 1), recording_ / pictures_, drawing_ / pictures_);
        fflush(stdout);
        ready_ = recording_ = drawing_ = 0.0;
        frames_ = pictures_ = 0;
        told_ = done_;
    }

private:
    static double ms(Clock::time_point from, Clock::time_point to) { return std::chrono::duration<double, std::milli>(to - from).count(); }
    Clock::time_point at_[3], done_ = Clock::now(), told_ = Clock::now();
    const plume::RenderCommandFence* fence_ = nullptr;
    uint64_t workload_ = 0, now_ = 0;
    bool scene_ = false, recorded_ = false;
    double least_ = 1e9, ready_ = 0.0, recording_ = 0.0, drawing_ = 0.0;
    int frames_ = 0, pictures_ = 0;
};

class Tap final : public plume::RenderCommandList {
public:
    Tap(RT64::Application* app, plume::RenderCommandList* own)
        : app_(app), queue_(app->workloadQueue.get()), shared_(app->sharedQueueResources.get()), own_(own) {
        const char* v = std::getenv("HALBERD_TAP_LOG");
        log_ = v != nullptr && std::atoi(v) != 0;
    }
    Times times;
    const plume::RenderCommandList* own() const { return own_; }
    void keep(std::unique_ptr<plume::RenderCommandList> own) { kept_ = std::move(own); }

    void begin() override {
        planned_ = waiting_ = false;
        holding_ = kNo;
        storage_ = nullptr;
        unlit_.clear();
        clear_glass();
        picture_.app = nullptr;
        times.begun();
        own_->begin();
    }
    void end() override {
        own_->end();
        times.recorded();
    }
    using plume::RenderCommandList::barriers;
    void barriers(plume::RenderBarrierStages stages, const plume::RenderBufferBarrier* buffers, uint32_t buffer_count,
                  const plume::RenderTextureBarrier* textures, uint32_t texture_count) override {
        if (waiting_ && textures != nullptr) {
            // Nothing is drawn over the scene in this picture: the target goes
            // to whoever shows it.
            for (uint32_t i = 0; i < texture_count && waiting_; i++) {
                if (textures[i].texture == storage_->colorTarget->texture.get() && textures[i].layout != plume::RenderTextureLayout::COLOR_WRITE) {
                    while (waiting_) hand_over();
                }
            }
        }
        own_->barriers(stages, buffers, buffer_count, textures, texture_count);
        for (uint32_t i = 0; i < texture_count; i++) {
            if (storage_ != nullptr && textures[i].texture == storage_->depthTarget->texture.get()) depth_layout_ = textures[i].layout;
        }
    }
    void dispatch(uint32_t x, uint32_t y, uint32_t z) override { own_->dispatch(x, y, z); }
    void traceRays(uint32_t w, uint32_t h, uint32_t d, plume::RenderBufferReference table,
                   const plume::RenderShaderBindingGroupsInfo& info) override {
        own_->traceRays(w, h, d, table, info);
    }
    void drawInstanced(uint32_t vertices, uint32_t instances, uint32_t first, uint32_t first_instance) override {
        if (holding_ != kNo) hold(false, vertices, first, 0);
        else own_->drawInstanced(vertices, instances, first, first_instance);
    }
    void drawIndexedInstanced(uint32_t indices, uint32_t instances, uint32_t first, int32_t base, uint32_t first_instance) override {
        if (holding_ != kNo) hold(true, indices, first, base);
        else own_->drawIndexedInstanced(indices, instances, first, base, first_instance);
    }
    void setPipeline(const plume::RenderPipeline* pipeline) override {
        pipeline_ = pipeline;
        own_->setPipeline(pipeline);
    }
    void setComputePipelineLayout(const plume::RenderPipelineLayout* layout) override { own_->setComputePipelineLayout(layout); }
    void setComputePushConstants(uint32_t range, const void* data, uint32_t offset, uint32_t size) override {
        own_->setComputePushConstants(range, data, offset, size);
    }
    void setComputeDescriptorSet(plume::RenderDescriptorSet* set, uint32_t index) override { own_->setComputeDescriptorSet(set, index); }
    void setGraphicsPipelineLayout(const plume::RenderPipelineLayout* layout) override {
        layout_ = layout;
        sets_.fill(nullptr);
        own_->setGraphicsPipelineLayout(layout);
    }
    void setGraphicsPushConstants(uint32_t range, const void* data, uint32_t offset, uint32_t size) override {
        if (range == 0 && data != nullptr && layout_ == queue_->framebufferRenderer->rendererPipelineLayout) {
            raster_ = *static_cast<const interop::RasterParams*>(data);
            about_to_draw(raster_.renderIndex);
        }
        own_->setGraphicsPushConstants(range, data, offset, size);
    }
    void setGraphicsDescriptorSet(plume::RenderDescriptorSet* set, uint32_t index) override {
        if (index < sets_.size()) sets_[index] = set;
        own_->setGraphicsDescriptorSet(set, index);
    }
    void setGraphicsRootDescriptor(plume::RenderBufferReference buffer, uint32_t index) override {
        own_->setGraphicsRootDescriptor(buffer, index);
    }
    void setRaytracingPipelineLayout(const plume::RenderPipelineLayout* layout) override { own_->setRaytracingPipelineLayout(layout); }
    void setRaytracingPushConstants(uint32_t range, const void* data, uint32_t offset, uint32_t size) override {
        own_->setRaytracingPushConstants(range, data, offset, size);
    }
    void setRaytracingDescriptorSet(plume::RenderDescriptorSet* set, uint32_t index) override { own_->setRaytracingDescriptorSet(set, index); }
    void setIndexBuffer(const plume::RenderIndexBufferView* view) override {
        indexed_ = view != nullptr;
        if (indexed_) indices_ = *view;
        own_->setIndexBuffer(view);
    }
    void setVertexBuffers(uint32_t slot, const plume::RenderVertexBufferView* views, uint32_t count,
                          const plume::RenderInputSlot* slots) override {
        if (slot == 0) {
            vertices_.assign(views, views + (views != nullptr ? count : 0));
            slots_ = slots;
        }
        own_->setVertexBuffers(slot, views, count, slots);
    }
    void setViewports(const plume::RenderViewport* viewports, uint32_t count) override {
        if (count == 1) viewport_ = *viewports;
        own_->setViewports(viewports, count);
    }
    void setScissors(const plume::RenderRect* rects, uint32_t count) override {
        if (count == 1) scissor_ = *rects;
        own_->setScissors(rects, count);
    }
    void setFramebuffer(const plume::RenderFramebuffer* framebuffer) override {
        framebuffer_ = framebuffer;
        own_->setFramebuffer(framebuffer);
    }
    void setDepthBias(float bias, float clamp, float slope) override { own_->setDepthBias(bias, clamp, slope); }
    void clearColor(uint32_t attachment, plume::RenderColor color, const plume::RenderRect* rects, uint32_t count) override {
        own_->clearColor(attachment, color, rects, count);
    }
    void clearDepthStencil(bool depth, bool stencil, float depth_value, uint32_t stencil_value, const plume::RenderRect* rects,
                           uint32_t count) override {
        own_->clearDepthStencil(depth, stencil, depth_value, stencil_value, rects, count);
    }
    void copyBufferRegion(plume::RenderBufferReference dst, plume::RenderBufferReference src, uint64_t size) override {
        own_->copyBufferRegion(dst, src, size);
    }
    void copyTextureRegion(const plume::RenderTextureCopyLocation& dst, const plume::RenderTextureCopyLocation& src, uint32_t x,
                           uint32_t y, uint32_t z, const plume::RenderBox* box) override {
        own_->copyTextureRegion(dst, src, x, y, z, box);
    }
    void copyBuffer(const plume::RenderBuffer* dst, const plume::RenderBuffer* src) override { own_->copyBuffer(dst, src); }
    void copyTexture(const plume::RenderTexture* dst, const plume::RenderTexture* src) override { own_->copyTexture(dst, src); }
    void resolveTexture(const plume::RenderTexture* dst, const plume::RenderTexture* src) override { own_->resolveTexture(dst, src); }
    void resolveTextureRegion(const plume::RenderTexture* dst, uint32_t x, uint32_t y, const plume::RenderTexture* src,
                              const plume::RenderRect* rect, plume::RenderResolveMode mode) override {
        own_->resolveTextureRegion(dst, x, y, src, rect, mode);
    }
    void buildBottomLevelAS(const plume::RenderAccelerationStructure* dst, plume::RenderBufferReference scratch,
                            const plume::RenderBottomLevelASBuildInfo& info) override {
        own_->buildBottomLevelAS(dst, scratch, info);
    }
    void buildTopLevelAS(const plume::RenderAccelerationStructure* dst, plume::RenderBufferReference scratch,
                         plume::RenderBufferReference instances, const plume::RenderTopLevelASBuildInfo& info) override {
        own_->buildTopLevelAS(dst, scratch, instances, info);
    }
    void discardTexture(const plume::RenderTexture* texture) override { own_->discardTexture(texture); }
    void resetQueryPool(const plume::RenderQueryPool* pool, uint32_t first, uint32_t count) override {
        own_->resetQueryPool(pool, first, count);
    }
    void writeTimestamp(const plume::RenderQueryPool* pool, uint32_t index) override { own_->writeTimestamp(pool, index); }

private:
    struct Draw {
        uint32_t pair, projection;
        Kind kind;
        bool perspective;
        uint32_t triangles;
        uint32_t faces = 0;     // its first in the workload's faceIndices
        bool writes_depth = false, reads_depth = false;
        bool lit = false;       // see-through, but flat on something solid and lit with it
    };

    // A draw that waits, with all that was set for it.
    struct Held {
        interop::RasterParams raster;
        const plume::RenderPipeline* pipeline;
        plume::RenderDescriptorSet* depth_set;
        plume::RenderViewport viewport;
        plume::RenderRect scissor;
        bool indexed;
        plume::RenderIndexBufferView indices;
        std::vector<plume::RenderVertexBufferView> vertices;
        const plume::RenderInputSlot* slots;
        uint32_t count, first;
        int32_t base;
        uint32_t index;  // which draw it is
    };

    // The workload's draws, in the order RT64 numbers them (addFramebuffer()).
    void plan() {
        planned_ = true;
        lighting_ = halberd::pt::enabled() || halberd::effects::wanted();
        draws_.clear();
        const RT64::WorkloadQueue& queue = *queue_;
        const RT64::GameFrame& frame = queue.gameFrames[queue.curFrameIndex];
        if (frame.workloads.empty()) return;
        const RT64::Workload& workload = queue.workloads[frame.workloads[0]];
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const RT64::FramebufferPair& pair = workload.fbPairs[f];
            if (pair.drawColorRect.isEmpty()) continue;
            for (uint32_t p = 0; p < pair.projectionCount; p++) {
                const RT64::Projection& proj = pair.projections[p];
                if (proj.scissorRect.isNull()) continue;
                for (uint32_t c = 0; c < proj.gameCallCount; c++) {
                    const RT64::GameCall& call = proj.gameCalls[c];
                    draws_.push_back({f, p, kind_of(proj, call), proj.type == RT64::Projection::Type::Perspective, call.callDesc.triangleCount});
                    draws_.back().faces = call.meshDesc.faceIndicesStart;
                    draws_.back().writes_depth = call.callDesc.otherMode.zUpd();
                    draws_.back().reads_depth = call.callDesc.otherMode.zCmp();
                }
            }
        }
        trusted_ = draws_.size() == queue_->framebufferRenderer->instanceDrawCallVector.size();
        // The main view: the perspective projection with the most of the
        // solid scene. What is over it starts after the last of its solid
        // things and decals.
        main_ = over_ = hud_ = ~0u;
        solid_.clear();
        again_.clear();
        scene_done_ = false;
        std::unordered_map<uint32_t, uint32_t> solid;
        uint32_t most = 0;
        for (uint32_t i = 0; i < draws_.size(); i++) {
            const Draw& d = draws_[i];
            if (!d.perspective || d.kind != kSolid) continue;
            uint32_t& n = solid[(d.pair << 16) | d.projection];
            n += d.triangles;
            if (n > most) most = n, main_ = i;
        }
        if (main_ != ~0u) {
            for (uint32_t i = 0; i < draws_.size(); i++) {
                const Draw& d = draws_[i];
                if (d.pair == draws_[main_].pair && d.kind == kSolid && same_view(workload, d)) solid_.push_back(i);
                if (d.pair == draws_[main_].pair && (d.kind == kSolid || d.kind == kSolidOver || d.kind == kDecal) && same_view(workload, d)) {
                    over_ = i + 1;
                }
            }
            // (The game's 2D effects, a wind or stars, come between the part of
            // a level behind Kirby's way and the one before it: rectangles that
            // are not the HUD's yet.)
            hud_ = over_;
            for (uint32_t i = over_; i < draws_.size() && draws_[i].pair == draws_[main_].pair; i++) {
                if (same_view(workload, draws_[i])) hud_ = i + 1;
            }
            workload_ = &workload;
            // More of the scene, in a later framebuffer of the picture.
            for (uint32_t i = hud_; i < draws_.size(); i++) {
                const Draw& d = draws_[i];
                if (d.pair == draws_[main_].pair || d.kind != kSolid || !same_view(workload, d)) continue;
                if (again_.empty() || draws_[again_[0]].pair == d.pair) again_.push_back(i);
            }
        }
        // What is see-through in the level select is drawn on the notebook, and
        // lit with it (the crayon's shadow falls on it).
        uint32_t state;
        std::memcpy(&state, app_->core.RDRAM + 0xBE4F0, 4);
        for (uint32_t i = over_; state == 12 && main_ != ~0u && i < hud_; i++) {
            if (draws_[i].kind != kGlass || !same_view(workload, draws_[i])) continue;
            draws_[i].lit = true;
            over_ = i + 1;
        }
        if (log_) describe();
        // (Numbered some other way: nothing is known about these.)
        if (!trusted_) main_ = ~0u;
    }

    // How near and how far a draw's vertices are from the camera, about.
    static void measure(const RT64::Workload& workload, const Draw& d, float& nearest, float& farthest) {
        const RT64::DrawData& data = workload.drawData;
        const uint32_t all = d.triangles * 3, step = std::max(all / 96, 1u);
        for (uint32_t k = 0; k < all; k += step) {
            if (d.faces + k >= data.faceIndices.size() || data.faceIndices[d.faces + k] >= data.posTransformed.size()) return;
            const float w = float(data.posTransformed[data.faceIndices[d.faces + k]].w);
            nearest = std::min(nearest, w), farthest = std::max(farthest, w);
        }
    }

    // Whether a draw is seen with the main view's camera.
    bool same_view(const RT64::Workload& workload, const Draw& d) const {
        const Draw& main = draws_[main_];
        if (!d.perspective) return false;
        if (d.pair == main.pair && d.projection == main.projection) return true;
        const auto& of = workload.drawData.viewProjTransforms;
        return std::memcmp(&of[workload.fbPairs[d.pair].projections[d.projection].transformsIndex],
                           &of[workload.fbPairs[main.pair].projections[main.projection].transformsIndex], sizeof(interop::float4x4)) == 0;
    }

    void describe() {
        std::string line;
        uint32_t pair = ~0u, projection = ~0u;
        char last = 0;
        uint32_t run = 0, triangles = 0;
        auto flush = [&] {
            if (run != 0) line += last + std::to_string(triangles) + " ";
            run = triangles = 0;
        };
        std::string shape;
        for (const Draw& d : draws_) {
            if (size_t(&d - draws_.data()) == over_) {
                flush();
                line += "| ";
                last = 0;
            }
            if (d.pair != pair || d.projection != projection) {
                flush();
                line += d.pair != pair ? "[pair " + std::to_string(d.pair) + "] " : "";
                line += d.perspective ? "P: " : "o: ";
                shape += d.pair != pair ? "/" : ";";
                pair = d.pair, projection = d.projection;
                last = 0;
            }
            const char kind = char(d.kind);
            if (kind != last) {
                flush();
                last = kind;
                shape += last;
            }
            run++;
            triangles += d.triangles;
        }
        flush();
        if (!seen_.insert(shape).second || seen_.size() > 400) return;
        std::fprintf(stdout, "tap: %s\n", line.c_str());
        std::fflush(stdout);
    }

    void about_to_draw(uint32_t index) {
        if (!planned_) plan();
        holding_ = kNo;
        if (!trusted_ || index >= draws_.size()) return;
        if (main_ == ~0u) return;
        if (!again_.empty() && index > again_.back()) hand_again();
        if (!waiting_ && !scene_done_ && index < over_ && draws_[index].pair == draws_[main_].pair) {
            if (storage_ == nullptr) find_storage();
            waiting_ = storage_ != nullptr;
        }
        if (waiting_ && !scene_done_ && index >= over_) hand_over();
        if (waiting_ && scene_done_ && index >= hud_) hand_over();
        Draw& d = draws_[index];
        if (waiting_ && !scene_done_ && lighting_ && !d.lit && (d.kind == kGlass || effect(d)) && d.pair == draws_[main_].pair) holding_ = kForLight;
        else if (waits(d)) holding_ = kForField;
    }

    // One of the game's 2D effects, which have a place in the depth.
    static bool effect(const Draw& d) { return d.kind == kRect && d.reads_depth && !d.writes_depth; }

    // Whether a draw waits for the depth of field.
    bool waits(const Draw& d) const {
        if (!waiting_ || !scene_done_ || picture_.app == nullptr || !halberd::effects::field()) return false;
        return d.kind == kRect ? d.pair == draws_[main_].pair : (d.kind == kGlass || d.kind == kGlassFlat) && !d.writes_depth && same_view(*workload_, d);
    }

    // Puts one with those before it.
    void wait(Held&& h) {
        const Draw& d = draws_[h.index];
        if (d.kind == kRect) return glass_held_[1].push_back(std::move(h));  // (sharp)
        const size_t which = halberd::effects::of_level(picture_.workload, d.faces / 3, d.triangles) ? 0 : 1;
        halberd::tap::Glass& g = glass_[which];
        if (!g.triangles.empty() && g.triangles.back().first + g.triangles.back().count == d.faces / 3) g.triangles.back().count += d.triangles;
        else g.triangles.push_back({d.faces / 3, d.triangles});
        measure(*workload_, d, g.nearest, g.farthest);
        glass_held_[which].push_back(std::move(h));
    }

    // The targets of the framebuffer being drawn.
    void find_storage() {
        storage_ = storage_of(framebuffer_);
        if (storage_ != nullptr) depth_layout_ = layout_of(*storage_);
    }
    const RT64::RenderFramebufferStorage* storage_of(const plume::RenderFramebuffer* framebuffer) const {
        for (const auto& [key, storage] : queue_->renderFramebufferManager->storageMap) {
            if (storage.colorTarget == nullptr || storage.depthTarget == nullptr) continue;
            if (storage.colorDepthWrite.get() == framebuffer || storage.colorWriteDepthRead.get() == framebuffer) return &storage;
        }
        return nullptr;
    }
    plume::RenderTextureLayout layout_of(const RT64::RenderFramebufferStorage& storage) const {
        return storage.colorDepthWrite.get() == framebuffer_ ? plume::RenderTextureLayout::DEPTH_WRITE : plume::RenderTextureLayout::DEPTH_READ;
    }

    void hold(bool indexed, uint32_t count, uint32_t first, int32_t base) {
        Held h = {raster_, pipeline_, sets_[3], viewport_, scissor_, indexed, indices_, vertices_, slots_, count, first, base, raster_.renderIndex};
        if (holding_ == kForLight) unlit_.push_back(std::move(h));
        else wait(std::move(h));
    }

    void play(const Held& h) {
        own_->setFramebuffer(storage_->colorWriteDepthRead.get());
        own_->setGraphicsPipelineLayout(layout_);
        for (uint32_t i = 0; i < sets_.size(); i++) {
            if (sets_[i] != nullptr) own_->setGraphicsDescriptorSet(i == 3 ? h.depth_set : sets_[i], i);
        }
        own_->setViewports(h.viewport);
        own_->setScissors(h.scissor);
        own_->setVertexBuffers(0, h.vertices.data(), uint32_t(h.vertices.size()), h.slots);
        own_->setIndexBuffer(h.indexed ? &h.indices : nullptr);
        own_->setPipeline(h.pipeline);
        own_->setGraphicsPushConstants(0, &h.raster);
        if (h.indexed) own_->drawIndexedInstanced(h.count, 1, h.first, h.base, 0);
        else own_->drawInstanced(h.count, 1, h.first, 0);
    }

    // Those that waited for the depth of field (Picture::draw_glass).
    void draw_glass(size_t which) {
        for (const Held& h : glass_held_[which]) play(h);
        glass_held_[which].clear();
    }
    void draw_all_glass() {
        for (size_t i = 0; i < glass_held_.size(); i++) draw_glass(i);
    }
    void clear_glass() {
        for (halberd::tap::Glass& g : glass_) g = {};
        for (std::vector<Held>& held : glass_held_) held.clear();
    }

    // See-through things that came before the last solid one.
    void draw_unlit() {
        for (Held& h : unlit_) {
            if (waits(draws_[h.index])) wait(std::move(h));
            else play(h);
        }
        unlit_.clear();
    }

    // What RT64 had set.
    void put_back() {
        own_->setFramebuffer(framebuffer_);
        own_->setGraphicsPipelineLayout(layout_);
        for (uint32_t i = 0; i < sets_.size(); i++) {
            if (sets_[i] != nullptr) own_->setGraphicsDescriptorSet(sets_[i], i);
        }
        own_->setViewports(viewport_);
        own_->setScissors(scissor_);
        if (!vertices_.empty()) own_->setVertexBuffers(0, vertices_.data(), uint32_t(vertices_.size()), slots_);
        own_->setIndexBuffer(indexed_ ? &indices_ : nullptr);
        if (pipeline_ != nullptr) own_->setPipeline(pipeline_);
    }

    // Lets the others at the picture, after the solid scene and before the
    // HUD, then puts back what RT64 had set.
    void hand_over() {
        const bool scene = !scene_done_;
        scene_done_ = true;
        waiting_ = scene && halberd::effects::wanted();
        if (scene && !halberd::pt::enabled() && !halberd::effects::wanted()) {
            halberd::pt::rest();
            if (!unlit_.empty()) draw_unlit(), put_back();
            return;
        }
        Picture p = picture(solid_);
        if (!view(p, main_, solid_)) {
            if (!glass_held_[0].empty() || !glass_held_[1].empty() || !unlit_.empty()) draw_unlit(), draw_all_glass(), put_back();
            return;
        }
        const plume::RenderTextureLayout before = read_depth(p);

        if (scene) {
            halberd::pt::light(p);
            halberd::effects::scene_drawn(p);
            picture_ = p;
            draw_unlit();
        } else {
            halberd::effects::all_drawn(p);
            draw_all_glass();  // (whatever is left)
        }
        leave_depth(p, before);
    }

    // Lights what is drawn over the scene with its camera, before what follows.
    void hand_again() {
        std::vector<uint32_t> again;
        again.swap(again_);
        if (!halberd::pt::enabled() || waiting_) return;
        find_storage();
        if (storage_ == nullptr) return;
        Picture p = picture(again);
        p.again = true;
        if (!view(p, again.front(), again)) return;
        const plume::RenderTextureLayout before = read_depth(p);
        halberd::pt::light(p);
        leave_depth(p, before);
    }

    plume::RenderTextureLayout read_depth(const Picture& p) {
        const plume::RenderTextureLayout before = depth_layout_;
        if (before != plume::RenderTextureLayout::DEPTH_READ) {
            own_->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(p.depth->texture.get(), plume::RenderTextureLayout::DEPTH_READ));
        }
        own_->setFramebuffer(p.framebuffer);
        return before;
    }
    void leave_depth(const Picture& p, plume::RenderTextureLayout before) {
        if (before != plume::RenderTextureLayout::DEPTH_READ) {
            own_->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(p.depth->texture.get(), before));
        }
        put_back();
    }

    // The picture with `solid` in it.
    Picture picture(const std::vector<uint32_t>& solid) {
        const RT64::FramebufferPair& pair = workload_->fbPairs[draws_[solid.front()].pair];
        const RT64::WorkloadQueue& queue = *queue_;
        Picture p;
        p.app = app_;
        p.queue = queue_;
        p.window_height = shared_->swapChainHeight;
        p.list = own_;
        p.framebuffer = storage_->colorWriteDepthRead.get();
        p.color = storage_->colorTarget;
        p.depth = storage_->depthTarget;
        p.workload = workload_->workloadId;
        times.has_scene(p.workload);
        p.weight = queue.rspProcessor->processCB.curFrameWeight;
        p.original_rate = workload_->viOriginalRate;
        {
            std::lock_guard lock(shared_->configurationMutex);
            p.rate = shared_->targetRate;
        }
        p.width = viewport_.width, p.height = viewport_.height;
        p.scale_x = float(p.color->resolutionScale.x), p.scale_y = float(p.color->resolutionScale.y);
        p.game_width = pair.colorImage.width;
        p.color_image = pair.colorImage.address;
        p.solid = &solid;
        p.glass = &glass_;
        p.draw_glass = [this](size_t which) { draw_glass(which); };
        return p;
    }

    // The way from the target's pixels back to the world: what RSPProcessCS
    // and RasterVS do to a vertex, undone.
    // `main`: a draw of the view, `solid`: its solid ones.
    bool view(Picture& p, uint32_t main, const std::vector<uint32_t>& solid) {
        const RT64::FramebufferPair& pair = workload_->fbPairs[draws_[main].pair];
        const RT64::Projection& proj = pair.projections[draws_[main].projection];
        const RT64::DrawData& data = workload_->drawData;
        // (RT64 makes these only for a picture in between or a wider one.)
        const bool in_between = data.modViewProjTransforms.size() == data.viewProjTransforms.size() &&
                                (queue_frame().matched || std::fabs(p.scale_x - p.scale_y) > 1e-6f);
        const interop::float4x4& m = (in_between ? data.modViewProjTransforms : data.viewProjTransforms)[proj.transformsIndex];
        const interop::RSPViewport& vp = data.rspViewports[proj.transformsIndex];
        const auto& calls = queue_->framebufferRenderer->instanceDrawCallVector;
        if (main >= calls.size() || calls[main].type != RT64::InstanceDrawCall::Type::IndexedTriangles) return false;
        const auto& call = calls[main].triangles;
        if (p.width <= 0.0f || p.height <= 0.0f) return false;
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) p.clip_from_world[r * 4 + c] = m[r][c];  // (row vectors there)
        }
        double inverse[16];
        if (!invert(p.clip_from_world, inverse)) return false;
        uint32_t target_w, target_h, misalign;
        RT64::RenderTarget::computeScaledSize(pair.colorImage.width, pair.drawColorRect.bottom(true), p.color->resolutionScale, target_w, target_h, misalign);
        const double res_x = target_w / p.scale_x, res_y = target_h / p.scale_y;
        p.screen_w = float(res_x), p.screen_h = float(res_y);
        p.moving = in_between && data.prevViewProjTransforms.size() == data.viewProjTransforms.size() && queue_frame().matched;
        if (p.moving) {
            const interop::float4x4& before = data.prevViewProjTransforms[proj.transformsIndex];
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) p.prev_clip_from_world[r * 4 + c] = before[r][c];
            }
        }
        // Pixel -> the game's screen: s = at + by * pixel.
        const double sx_by = 2.0 / p.width / call.screenScale.x * res_x * 0.5;
        const double sx_at = ((-1.0 - call.screenOffset.x) / call.screenScale.x + 1.0) * res_x * 0.5;
        const double sy_by = 2.0 / p.height / call.screenScale.y * res_y * 0.5;
        const double sy_at = (1.0 - (1.0 - call.screenOffset.y) / call.screenScale.y) * res_y * 0.5;
        if (vp.scale.x == 0.0f || vp.scale.y == 0.0f || vp.scale.z == 0.0f) return false;
        // The screen -> normalized coordinates (y up), each a * v + b.
        const double ax = sx_by / vp.scale.x, bx = (sx_at - vp.translate.x) / vp.scale.x;
        const double ay = -sy_by / vp.scale.y, by = -(sy_at - vp.translate.y) / vp.scale.y;
        // (The viewport is -1 to 1 there.)
        p.rect[0] = float(std::max(std::floor((-1.0 - bx) / ax), 0.0));
        p.rect[1] = float(std::max(std::floor((1.0 - by) / ay), 0.0));
        p.rect[2] = float(std::min(std::ceil((1.0 - bx) / ax), double(p.width)));
        p.rect[3] = float(std::min(std::ceil((-1.0 - by) / ay), double(p.height)));
        // Only where its own draws reach: a cutscene's movie is a window in a
        // picture (and beside it the depth is not this scene's).
        plume::RenderRect window(INT_MAX, INT_MAX, 0, 0);
        for (const uint32_t i : solid) {
            if (i >= calls.size() || calls[i].type != RT64::InstanceDrawCall::Type::IndexedTriangles) continue;
            const plume::RenderRect& s = calls[i].triangles.scissor;
            if (s.isEmpty()) continue;
            window.left = std::min(window.left, s.left), window.top = std::min(window.top, s.top);
            window.right = std::max(window.right, s.right), window.bottom = std::max(window.bottom, s.bottom);
        }
        if (window.right <= window.left || window.bottom <= window.top) return false;
        p.rect[0] = std::max(p.rect[0], float(window.left)), p.rect[1] = std::max(p.rect[1], float(window.top));
        p.rect[2] = std::min(p.rect[2], float(window.right)), p.rect[3] = std::min(p.rect[3], float(window.bottom));
        const double az = 1.0 / vp.scale.z, bz = -double(vp.translate.z) / vp.scale.z;
        p.target_from_clip[0] = float(-bx / ax), p.target_from_clip[1] = float(1.0 / ax);
        p.target_from_clip[2] = float(-by / ay), p.target_from_clip[3] = float(1.0 / ay);
        p.target_from_clip[4] = float(-bz / az), p.target_from_clip[5] = float(1.0 / az);
        for (int r = 0; r < 4; r++) {
            const double x = inverse[r], y = inverse[4 + r], z = inverse[8 + r], w = inverse[12 + r];
            p.world_from_target[r] = float(x * ax);
            p.world_from_target[4 + r] = float(y * ay);
            p.world_from_target[8 + r] = float(z * az);
            p.world_from_target[12 + r] = float(x * bx + y * by + z * bz + w);
        }
        return true;
    }

    const RT64::GameFrame& queue_frame() const {
        const RT64::WorkloadQueue& queue = *queue_;
        return queue.gameFrames[queue.prevFrameIndex];
    }

    static bool invert(const float* m, double* out) {
        double a[4][8];
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 4; j++) a[i][j] = m[i * 4 + j], a[i][j + 4] = i == j ? 1.0 : 0.0;
        }
        for (int c = 0; c < 4; c++) {
            int p = c;
            for (int r = c + 1; r < 4; r++) {
                if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
            }
            if (std::fabs(a[p][c]) < 1e-14) return false;
            if (p != c) std::swap(a[p], a[c]);
            const double d = 1.0 / a[c][c];
            for (double& v : a[c]) v *= d;
            for (int r = 0; r < 4; r++) {
                if (r == c) continue;
                const double f = a[r][c];
                for (int j = 0; j < 8; j++) a[r][j] -= f * a[c][j];
            }
        }
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 4; j++) out[i * 4 + j] = a[i][j + 4];
        }
        return true;
    }

    RT64::Application* app_;
    // (RT64 clears its own pointers as it ends, while its last picture is still being drawn.)
    RT64::WorkloadQueue* queue_;
    RT64::SharedQueueResources* shared_;
    plume::RenderCommandList* own_;                    // RT64's own
    std::unique_ptr<plume::RenderCommandList> kept_;  // the same
    bool planned_ = false, log_ = false;
    std::vector<Draw> draws_;
    const RT64::Workload* workload_ = nullptr;
    uint32_t main_ = ~0u, over_ = ~0u;  // the main view's draws: one of them, and the first over them all
    uint32_t hud_ = ~0u;                // the first of the HUD
    std::vector<uint32_t> solid_;       // the main view's solid draws
    std::vector<uint32_t> again_;       // solid draws with its camera over it all (Picture::again)
    bool waiting_ = false;              // for the first draw over the scene, then for the HUD
    bool scene_done_ = false;
    const RT64::RenderFramebufferStorage* storage_ = nullptr;
    plume::RenderTextureLayout depth_layout_ = plume::RenderTextureLayout::DEPTH_WRITE;

    // What RT64 has set.
    const plume::RenderFramebuffer* framebuffer_ = nullptr;
    const plume::RenderPipelineLayout* layout_ = nullptr;
    const plume::RenderPipeline* pipeline_ = nullptr;
    std::array<plume::RenderDescriptorSet*, 8> sets_ = {};
    plume::RenderViewport viewport_;
    plume::RenderRect scissor_;
    std::vector<plume::RenderVertexBufferView> vertices_;
    const plume::RenderInputSlot* slots_ = nullptr;
    plume::RenderIndexBufferView indices_;
    bool indexed_ = false;
    interop::RasterParams raster_ = {};
    std::unordered_set<std::string> seen_;

    // The see-through things that wait.
    bool lighting_ = false; // something is done between the scene and them (else none waits)
    bool trusted_ = false;  // draws_ is numbered as RT64's are
    enum Holding { kNo, kForLight, kForField } holding_ = kNo;  // the draw to come is one
    std::vector<Held> unlit_;               // see-through things that wait for the light
    std::array<halberd::tap::Glass, 2> glass_;       // and for the depth of field: the level's, others,
    std::array<std::vector<Held>, 2> glass_held_;    // the draws of each
    Picture picture_;                       // as it was with the solid scene (app null: not yet)
};

class TapQueue final : public plume::RenderCommandQueue {
public:
    TapQueue(std::unique_ptr<plume::RenderCommandQueue> own, Tap* tap) : own_(std::move(own)), tap_(tap) {}
    std::unique_ptr<plume::RenderCommandList> createCommandList() override { return own_->createCommandList(); }
    std::unique_ptr<plume::RenderSwapChain> createSwapChain(const plume::RenderSwapChainDesc& desc) override {
        return own_->createSwapChain(desc);
    }
    using plume::RenderCommandQueue::executeCommandLists;
    void executeCommandLists(const plume::RenderCommandList** lists, uint32_t count, plume::RenderCommandSemaphore** wait,
                             uint32_t wait_count, plume::RenderCommandSemaphore** signal, uint32_t signal_count,
                             plume::RenderCommandFence* fence) override {
        std::vector<const plume::RenderCommandList*> real(lists, lists + count);
        const bool picture = count == 1 && lists[0] == tap_;
        for (const plume::RenderCommandList*& l : real) {
            if (l == tap_) l = tap_->own();
        }
        own_->executeCommandLists(real.data(), count, wait, wait_count, signal, signal_count, fence);
        if (picture) tap_->times.sent(fence);
    }
    void waitForCommandFence(plume::RenderCommandFence* fence) override {
        own_->waitForCommandFence(fence);
        tap_->times.drawn(fence);
    }

private:
    std::unique_ptr<plume::RenderCommandQueue> own_;
    Tap* tap_;
};

}  // namespace

void halberd::tap::attach(RT64::Application* app) {
    if (app == nullptr || app->workloadGraphicsWorker == nullptr) return;
    // (RT64's idle thread uses the list too, between pictures, under this lock.)
    const std::lock_guard lock(app->workloadQueue->workerMutex);
    RT64::RenderWorker& worker = *app->workloadGraphicsWorker;
    auto made = std::make_unique<Tap>(app, worker.commandList.get());
    Tap* tap = made.get();
    worker.commandQueue = std::make_unique<TapQueue>(std::move(worker.commandQueue), tap);
    // Swapped, never empty: that thread reads the list once without the lock,
    // as it starts, which may be right now (a crash at the first picture).
    std::unique_ptr<plume::RenderCommandList> list = std::move(made);
    worker.commandList.swap(list);
    tap->keep(std::move(list));
}
