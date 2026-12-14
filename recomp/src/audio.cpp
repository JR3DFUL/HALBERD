// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Audio: the AI buffers the game hands to osAiSetNextBuffer go to an SDL
// queue-mode device through an SDL_AudioStream (resampling from the game's
// AI rate to the device rate).
//
// Two degraded modes keep the game's audio timing intact:
//   - No recompiled audio microcode (rsp/generated/aspMain.cpp absent): the
//     RSP audio task is completed without running (src/rsp_ucode.cpp), so the
//     AI buffers hold no synthesised audio. Silence of the same length is
//     queued instead, so osAiGetLength drains at the real rate and the
//     audio thread paces exactly as it would with sound.
//   - No audio device (headless CI, SDL_AUDIODRIVER unusable): a virtual
//     sink drains queued frames by wall clock.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <vector>

#include <SDL2/SDL.h>

#include "halberd.hpp"

namespace {

constexpr int kOutputRate = 48000;
constexpr int kChannels = 2;
// Drop incoming audio rather than let latency grow past this.
constexpr double kMaxQueuedSeconds = 0.25;

std::mutex g_mutex;
SDL_AudioDeviceID g_device = 0;
SDL_AudioStream* g_stream = nullptr;
uint32_t g_input_rate = 48000;
bool g_silent_input = true;  // true while there is no audio microcode

// Virtual sink state (no device).
double g_virtual_frames = 0.0;  // at input rate
std::chrono::steady_clock::time_point g_virtual_last;

std::vector<float> g_convert;
std::vector<float> g_pull;

void rebuild_stream_locked() {
    if (g_stream != nullptr) {
        SDL_FreeAudioStream(g_stream);
        g_stream = nullptr;
    }
    if (g_device == 0) {
        return;
    }
    g_stream = SDL_NewAudioStream(AUDIO_F32SYS, kChannels, static_cast<int>(g_input_rate),
                                  AUDIO_F32SYS, kChannels, kOutputRate);
    if (g_stream == nullptr) {
        fprintf(stderr, "[halberd] SDL_NewAudioStream(%u Hz): %s\n", g_input_rate, SDL_GetError());
    }
}

void drain_virtual_locked() {
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - g_virtual_last).count();
    g_virtual_last = now;
    g_virtual_frames = std::max(0.0, g_virtual_frames - dt * g_input_rate);
}

// [audio] volume from settings.toml (app lane): audio_set_volume() below,
// applied to the converted samples right before they are queued.
std::atomic<float> g_volume{1.0f};

void apply_volume(float* samples, size_t count) {
    const float v = g_volume.load(std::memory_order_relaxed);
    if (v == 1.0f) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        samples[i] *= v;
    }
}

} // namespace

void halberd::audio_init(bool have_audio_ucode) {
    std::lock_guard lock{g_mutex};
    g_silent_input = !have_audio_ucode;
    g_virtual_last = std::chrono::steady_clock::now();

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[halberd] SDL audio unavailable (%s); using a virtual sink\n", SDL_GetError());
        return;
    }
    SDL_AudioSpec want{};
    want.freq = kOutputRate;
    want.format = AUDIO_F32SYS;
    want.channels = kChannels;
    want.samples = 512;
    want.callback = nullptr;  // queue mode
    g_device = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (g_device == 0) {
        fprintf(stderr, "[halberd] no audio device (%s); using a virtual sink\n", SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(g_device, 0);
    rebuild_stream_locked();
    fprintf(stdout, "[halberd] audio: SDL driver \"%s\", %d Hz stereo\n",
            SDL_GetCurrentAudioDriver(), kOutputRate);
}

const char* halberd::audio_mode_description() {
    if (g_silent_input) {
        return g_device ? "SILENT (no recompiled aspMain; audio tasks complete without output) -> SDL device"
                        : "SILENT (no recompiled aspMain) -> virtual sink";
    }
    return g_device ? "aspMain -> SDL device" : "aspMain -> virtual sink (no device)";
}

void halberd::audio_set_frequency(uint32_t freq) {
    std::lock_guard lock{g_mutex};
    if (freq == 0 || freq == g_input_rate) {
        return;
    }
    g_input_rate = freq;
    rebuild_stream_locked();
}

void halberd::audio_queue_samples(int16_t* data, size_t sample_count) {
    std::lock_guard lock{g_mutex};

    // AI_LEN is an 18-bit register counting 8-byte units, so the hardware
    // only ever plays (length & 0x3FFF8) bytes. auThreadMain passes the
    // length as a signed halfword << 2; when its frame arithmetic goes
    // negative (seen around scene changes) the runtime hands over a length
    // near 4 GiB, and reading that many samples runs off RDRAM. Apply the
    // register's mask, as the console does.
    uint32_t bytes = static_cast<uint32_t>(sample_count * sizeof(int16_t));
    uint32_t ai_bytes = bytes & 0x3FFF8u;
    if (ai_bytes != bytes) {
        static int warned = 0;
        if (warned < 5) {
            warned++;
            fprintf(stderr, "[halberd] AI buffer length 0x%08X masked to 0x%05X (AI_LEN is 18 bits)\n",
                    bytes, ai_bytes);
        }
        sample_count = ai_bytes / sizeof(int16_t);
    }
    size_t frames = sample_count / kChannels;

    if (g_device == 0 || g_stream == nullptr) {
        drain_virtual_locked();
        g_virtual_frames += static_cast<double>(frames);
        return;
    }

    double queued_s = double(SDL_GetQueuedAudioSize(g_device)) / (sizeof(float) * kChannels * kOutputRate);
    if (queued_s > kMaxQueuedSeconds) {
        return;  // latency control: skip this chunk
    }

    g_convert.resize(frames * kChannels);
    if (g_silent_input) {
        std::fill(g_convert.begin(), g_convert.end(), 0.0f);
    } else {
        // RDRAM holds 16-bit samples halfword-swapped inside each 32-bit
        // word, so the left sample of a frame is at index 1, right at 0.
        for (size_t i = 0; i < frames; i++) {
            g_convert[2 * i + 0] = data[2 * i + 1] * (1.0f / 32768.0f);
            g_convert[2 * i + 1] = data[2 * i + 0] * (1.0f / 32768.0f);
        }
    }
    if (SDL_AudioStreamPut(g_stream, g_convert.data(), static_cast<int>(g_convert.size() * sizeof(float))) != 0) {
        return;
    }
    int avail = SDL_AudioStreamAvailable(g_stream);
    if (avail <= 0) {
        return;
    }
    g_pull.resize((static_cast<size_t>(avail) + sizeof(float) - 1) / sizeof(float));
    int got = SDL_AudioStreamGet(g_stream, g_pull.data(), static_cast<int>(g_pull.size() * sizeof(float)));
    if (got > 0) {
        apply_volume(g_pull.data(), static_cast<size_t>(got) / sizeof(float));
        SDL_QueueAudio(g_device, g_pull.data(), static_cast<Uint32>(got));
    }
}

// Frames (stereo sample pairs) still waiting to play, in the game's AI rate.
size_t halberd::audio_frames_remaining() {
    std::lock_guard lock{g_mutex};
    if (g_device == 0 || g_stream == nullptr) {
        drain_virtual_locked();
        return static_cast<size_t>(g_virtual_frames);
    }
    double out_frames = double(SDL_GetQueuedAudioSize(g_device)) / (sizeof(float) * kChannels);
    double pending_in = double(SDL_AudioStreamAvailable(g_stream)) / (sizeof(float) * kChannels);
    double in_frames = (out_frames + pending_in) * double(g_input_rate) / double(kOutputRate);
    return static_cast<size_t>(in_frames);
}

void halberd::audio_set_volume(float volume) {
    g_volume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}
