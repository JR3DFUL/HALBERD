// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Audio: a model of the N64 audio interface (AI) for the game, and an SDL
// output that plays what that AI plays.
//
// The AI, as the game sees it
// ---------------------------
// On the console the AI has a two-entry DMA FIFO: the buffer playing now and
// at most one queued behind it. osAiSetNextBuffer writes AI_DRAM_ADDR and
// AI_LEN (refused while both entries are taken: AI_STATUS.FULL), and reading
// AI_LEN returns the bytes still to fetch from the buffer that is PLAYING --
// never more than that buffer's length, whatever is queued behind it. The
// DAC drains it at the AI rate, clocked from the same crystal as the VI.
//
// auThreadMain (src/main/audio.c, asm only) depends on exactly that. Right
// after each retrace it reads AI_LEN (directly, at 0x80020140; again at
// 0x80020808 after a restart) and sizes the buffer it synthesises next as
//     n = ((3*F - prev1 - prev2 - AI_LEN/4 + 92) / 184) * 184 + 184, n <= 920
// (F = ceil(rate/60) = 534 at 32 kHz; prev1/prev2 = the two previous sizes).
// That loop settles where AI_LEN reads about 184 frames at each retrace, with
// sizes alternating 552/368 (mean 533.3 = one VI). It has no lower bound: an
// AI_LEN reading far above one buffer -- as when it used to report the host's
// whole output queue -- drives n negative.
//
// So the game gets that AI here, not the host's queue:
//   - halberd_ai_len_read() is what kirby64.toml's hooks put in place of the
//     two AI_LEN loads: bytes left in the playing DMA, 8-byte units, 18 bits.
//   - audio_queue_samples() is osAiSetNextBuffer: a buffer joins the FIFO, or
//     is refused when the FIFO is full (libultra returns -1 then; the game
//     ignores the return value, and the runtime returns 0 regardless).
//   - The AI's clock is the retrace. On the console the audio thread is the
//     highest-priority thread; it wakes on every retrace and reads AI_LEN
//     microseconds later, so from one of those reads to the next the DAC
//     plays exactly one VI's worth of frames (rate / 60). The model advances
//     the AI by exactly that at each per-retrace read (the hook at 0x80020140
//     passes retraces = 1). Host threads wake late and unevenly, and reading
//     a wall-clock AI at that moment would feed the delay into the game's
//     sizing; a thread that runs late past the next VI and then takes the
//     pending retrace at once would even find the FIFO full and lose a
//     buffer. Per-retrace stepping keeps the game's buffers exactly the
//     console's under such jitter.
//     The AI is still a clock, though: when retraces are lost outright (the
//     game's tick queue holds one, so a thread more than a VI late drops
//     one), the console's DAC keeps playing, runs dry, and the game makes it
//     up with larger buffers. So the AI never lags ultramodern's VI count by
//     more than kMaxAiLagVis; past that it jumps ahead, as the console's
//     would have.
//
// What the host plays
// -------------------
// Every buffer the AI accepts is appended, in order, to a ring at the AI
// rate. The SDL device (callback mode) resamples it to the device rate with a
// windowed-sinc interpolator, keeping kTargetLatency of audio in the ring:
//   - startup and after any underrun: silence until the ring holds the
//     target again (one clean gap rather than repeated short ones);
//   - device clock vs VI clock: the resampling ratio is trimmed by at most
//     +-0.5% (dynamic rate control) from the ring level averaged over ~1 s;
//     the same trim drains the extra latency left when the audio thread
//     catches up after a host stall;
//   - if the ring still runs far over the target (a long stall, or a device
//     consuming slower than real time) the excess is skipped.
//
// Degraded modes keep the game's audio timing intact:
//   - No recompiled audio microcode (rsp/generated/aspMain.cpp absent): the
//     AI buffers hold no synthesised audio; silence is played instead.
//   - No audio device (headless CI, SDL_AUDIODRIVER unusable): only the AI
//     model runs; nothing is played.
//
// For measuring and checking the audio (tests, bug reports):
//   HALBERD_AUDIO_LOG=<file>      one CSV line per osAiSetNextBuffer (see
//                                 log_line_locked): AI and output ring state;
//   HALBERD_AUDIO_DUMP_AI=<file>  every buffer the AI accepted, as raw s16le
//                                 stereo (L,R) at the AI rate: the stream the
//                                 console's DAC would play;
//   HALBERD_AUDIO_DUMP_OUT=<file> what the SDL callback produced, raw f32le
//                                 stereo at the device rate.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#include "halberd.hpp"
#include "sound_packs.hpp"

namespace {

constexpr int kChannels = 2;
constexpr int kWantedOutputRate = 48000;
// 10 ms at 48 kHz. (A whole number of milliseconds: SDL's disk driver,
// used to record the output in tests, sleeps period-in-ms per buffer, so a
// 512-frame period would have it run 6% fast; with 480 it runs ~2% slow.)
constexpr int kDevicePeriodFrames = 480;
// Audio kept in the ring (AI rate) ahead of the device. It must cover the
// device period (10 ms), half a VI of buffer granularity and
// the audio thread's wake-up delay after a VI.
constexpr double kTargetLatency = 0.040;
// Ring level above the target at which the excess is skipped outright.
constexpr double kMaxExcessLatency = 0.150;
// Dynamic rate control: ratio trim = clamp(kDrcGain * relative level error).
constexpr double kDrcMaxTrim = 0.005;
constexpr double kDrcGain = 0.01;
constexpr double kDrcAverageSeconds = 1.0;
// AI_LEN is an 18-bit register counting bytes in 8-byte units.
constexpr uint32_t kAiLenMask = 0x3FFF8u;

// ---------------------------------------------------------------- AI model

std::mutex g_ai_mutex;
constexpr double kViSeconds = 1.0 / 60.0;  // NTSC retrace
constexpr int kMaxAiLagVis = 2;

uint32_t g_ai_rate = 48000;            // DAC rate, Hz (osAiSetFrequency)
std::array<uint32_t, 2> g_fifo_frames; // [0] is playing, [1] queued behind it
int g_fifo_count = 0;
double g_ai_time = 0.0;                // AI clock (s), in VIs / 60
double g_cur_start = 0.0;              // AI time the playing DMA started
uint32_t g_last_ai_len = 0;            // last AI_LEN value the game read
std::chrono::steady_clock::time_point g_last_read_time;  // host time of that read (log)
double g_last_read_vi = 0.0;           // VIs since the runtime's start at that read (log)
uint64_t g_refused = 0;                // osAiSetNextBuffer while FIFO full
double g_idle_seconds = 0.0;           // AI with nothing to play, since the first buffer
bool g_ai_started = false;

double ai_now() {
    return g_ai_time;
}

// Retire the DMAs that finished playing by `now`; account idle time.
void ai_advance_locked(double now) {
    while (g_fifo_count > 0) {
        double end = g_cur_start + double(g_fifo_frames[0]) / g_ai_rate;
        if (end > now) {
            return;
        }
        g_fifo_frames[0] = g_fifo_frames[1];
        g_fifo_count--;
        g_cur_start = end;  // the next DMA starts where this one ended
    }
    if (g_ai_started && now > g_cur_start) {
        g_idle_seconds += now - g_cur_start;
        g_cur_start = now;
    }
}

uint32_t ai_len_bytes_locked(double now) {
    ai_advance_locked(now);
    if (g_fifo_count == 0) {
        return 0;
    }
    double left = double(g_fifo_frames[0]) - (now - g_cur_start) * g_ai_rate;
    uint32_t bytes = static_cast<uint32_t>(std::ceil(std::max(0.0, left))) * (kChannels * sizeof(int16_t));
    return std::min(bytes, g_fifo_frames[0] * uint32_t(kChannels * sizeof(int16_t))) & kAiLenMask;
}

// ---------------------------------------------------------------- output

std::mutex g_out_mutex;  // ring, resampler and device state
SDL_AudioDeviceID g_device = 0;
int g_out_rate = kWantedOutputRate;
uint32_t g_ring_rate = 48000;  // AI rate the ring holds (copy of g_ai_rate)
bool g_silent_input = true;  // true while there is no audio microcode

// Ring of stereo float frames at the AI rate. Positions are absolute frame
// counts; the ring keeps kHalfTaps frames of history behind the read point.
std::vector<float> g_ring;
size_t g_ring_frames = 0;    // capacity
uint64_t g_ring_write = 0;   // next frame to write
uint64_t g_ring_oldest = 0;  // oldest frame still held
double g_read_pos = 0.0;     // resampler position (absolute, fractional)
bool g_primed = false;
double g_avg_fill = 0.0;     // ring level average (frames), for rate control
double g_trim = 0.0;         // current ratio trim
uint64_t g_underruns = 0, g_skipped_frames = 0, g_overflow_frames = 0;
uint64_t g_gap_frames = 0;   // device frames of silence played after an underrun
bool g_ever_primed = false;
FILE* g_dump_out = nullptr;

// Windowed-sinc interpolator: 2*kHalfTaps taps, kPhases table steps per
// input frame, linear interpolation between steps.
constexpr int kHalfTaps = 16;
constexpr int kPhases = 256;
std::vector<float> g_sinc;  // h(t) at t = i/kPhases - kHalfTaps, i in [0, 2*kHalfTaps*kPhases]

double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 32; k++) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

void build_sinc_locked() {
    // Cutoff relative to the input Nyquist: just below it when upsampling,
    // below the output Nyquist when downsampling.
    const double fc = 0.92 * std::min(1.0, double(g_out_rate) / double(g_ring_rate));
    const double beta = 8.0;
    const int n = 2 * kHalfTaps * kPhases;
    g_sinc.assign(n + 1, 0.0f);
    for (int i = 0; i <= n; i++) {
        double t = double(i) / kPhases - kHalfTaps;
        double x = 3.14159265358979323846 * fc * t;
        double sinc = (t == 0.0) ? 1.0 : std::sin(x) / x;
        double r = t / kHalfTaps;
        double w = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / bessel_i0(beta);
        g_sinc[i] = static_cast<float>(fc * sinc * w);
    }
}

inline float sinc_at(double t) {
    double idx = (t + kHalfTaps) * kPhases;
    int i = static_cast<int>(idx);
    if (i < 0 || i >= 2 * kHalfTaps * kPhases) {
        return 0.0f;
    }
    float f = static_cast<float>(idx - i);
    return g_sinc[i] + (g_sinc[i + 1] - g_sinc[i]) * f;
}

inline const float* ring_frame(uint64_t pos) {
    return &g_ring[(pos % g_ring_frames) * kChannels];
}

void reset_output_locked(uint32_t ai_rate) {
    g_ring_rate = ai_rate;
    g_ring_frames = static_cast<size_t>(ai_rate) * 2;  // 2 s
    g_ring.assign(g_ring_frames * kChannels, 0.0f);
    g_ring_write = g_ring_oldest = 0;
    g_read_pos = 0.0;
    g_primed = false;
    g_avg_fill = 0.0;
    g_trim = 0.0;
    build_sinc_locked();
}

// [audio] volume from settings.toml (app lane): audio_set_volume() below,
// applied to what the SDL callback hands the device.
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

void audio_callback(void*, Uint8* stream, int len) {
    float* out = reinterpret_cast<float*>(stream);
    const int frames = len / int(sizeof(float) * kChannels);
    std::lock_guard lock{g_out_mutex};

    const double target = kTargetLatency * g_ring_rate;
    double fill = double(g_ring_write) - g_read_pos;

    // Rate control on the averaged level.
    double a = std::min(1.0, double(frames) / g_out_rate / kDrcAverageSeconds);
    g_avg_fill += a * (fill - g_avg_fill);
    g_trim = std::clamp(kDrcGain * (g_avg_fill - target) / target, -kDrcMaxTrim, kDrcMaxTrim);

    if (g_primed && fill > target + kMaxExcessLatency * g_ring_rate) {
        double skip = fill - target;
        g_read_pos += skip;
        g_skipped_frames += static_cast<uint64_t>(skip);
        g_avg_fill = target;
        fill = target;
    }
    if (!g_primed && fill >= target) {
        g_primed = true;
        g_ever_primed = true;
    }

    const double step = double(g_ring_rate) / g_out_rate * (1.0 + g_trim);
    int i = 0;
    if (g_primed) {
        for (; i < frames; i++) {
            uint64_t base = static_cast<uint64_t>(g_read_pos);
            if (base + kHalfTaps >= g_ring_write) {
                g_primed = false;  // underrun: refill to the target first
                g_underruns++;
                break;
            }
            double frac = g_read_pos - double(base);
            float l = 0.0f, r = 0.0f;
            for (int k = -kHalfTaps + 1; k <= kHalfTaps; k++) {
                int64_t p = static_cast<int64_t>(base) + k;
                if (p < static_cast<int64_t>(g_ring_oldest)) {
                    continue;  // before the start of the stream
                }
                float h = sinc_at(double(k) - frac);
                const float* f = ring_frame(p);
                l += f[0] * h;
                r += f[1] * h;
            }
            out[2 * i + 0] = l;
            out[2 * i + 1] = r;
            g_read_pos += step;
        }
    }
    halberd::sound_packs::mix(out, i);
    apply_volume(out, static_cast<size_t>(2 * i));
    std::fill(out + 2 * i, out + 2 * frames, 0.0f);
    if (g_ever_primed) {
        g_gap_frames += static_cast<uint64_t>(frames - i);
    }
    if (g_dump_out != nullptr) {
        fwrite(out, sizeof(float) * kChannels, static_cast<size_t>(frames), g_dump_out);
    }

    uint64_t keep = static_cast<uint64_t>(std::max(0.0, g_read_pos));
    keep = keep > uint64_t(kHalfTaps) ? keep - kHalfTaps : 0;
    g_ring_oldest = std::max(g_ring_oldest, std::min(keep, g_ring_write));
}

// Appends `frames` AI frames (RDRAM order; null = silence) to the ring.
void ring_push_locked(const int16_t* data, size_t frames) {
    size_t room = g_ring_frames - static_cast<size_t>(g_ring_write - g_ring_oldest);
    if (frames > room) {
        g_overflow_frames += frames - room;  // device not consuming at all
        frames = room;
    }
    for (size_t i = 0; i < frames; i++) {
        float* f = &g_ring[(g_ring_write % g_ring_frames) * kChannels];
        if (data == nullptr) {
            f[0] = f[1] = 0.0f;
        } else {
            // RDRAM holds the big-endian L,R halfword pair as one native
            // 32-bit word, so the left sample is at index 1, right at 0.
            f[0] = data[2 * i + 1] * (1.0f / 32768.0f);
            f[1] = data[2 * i + 0] * (1.0f / 32768.0f);
        }
        g_ring_write++;
    }
}

// ---------------------------------------------------------------- logging

FILE* g_log = nullptr;
FILE* g_dump_ai = nullptr;
std::chrono::steady_clock::time_point g_log_t0;

FILE* open_from_env(const char* var, const char* mode) {
    const char* path = std::getenv(var);
    if (path == nullptr || *path == '\0') {
        return nullptr;
    }
    FILE* f = fopen(path, mode);
    if (f == nullptr) {
        fprintf(stderr, "[halberd] %s: cannot open %s\n", var, path);
    }
    return f;
}

void dump_ai_locked(const int16_t* data, uint32_t frames) {
    std::vector<int16_t> lr(size_t(frames) * kChannels, 0);
    for (uint32_t i = 0; data != nullptr && i < frames; i++) {
        lr[2 * i + 0] = data[2 * i + 1];
        lr[2 * i + 1] = data[2 * i + 0];
    }
    fwrite(lr.data(), sizeof(int16_t), lr.size(), g_dump_ai);
}

// t (host s), ai_t (AI time s), ai_len (bytes last read), buf_frames,
// accepted, fifo_count (after), ai_idle_s (total), refused (total),
// ring_fill_frames, avg_fill, trim, underruns, skipped_frames, overflow_frames,
// gap_frames (device-rate silence after underruns), read_t (host s of the
// AI_LEN read before this buffer: t - read_t is the wait for the RSP task),
// read_vi (ultramodern VIs elapsed at that read, fractional)
void log_line_locked(double now, uint32_t frames, bool accepted) {
    double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_log_t0).count();
    double fill = 0.0, avg = 0.0, trim = 0.0;
    uint64_t under = 0, skip = 0, over = 0, gap = 0;
    {
        std::lock_guard lock{g_out_mutex};
        fill = double(g_ring_write) - g_read_pos;
        avg = g_avg_fill;
        trim = g_trim;
        under = g_underruns;
        skip = g_skipped_frames;
        over = g_overflow_frames;
        gap = g_gap_frames;
    }
    double read_t = std::chrono::duration<double>(g_last_read_time - g_log_t0).count();
    fprintf(g_log, "%.4f,%.4f,%u,%u,%d,%d,%.4f,%llu,%.1f,%.1f,%.5f,%llu,%llu,%llu,%llu,%.4f,%.3f\n", t, now, g_last_ai_len,
            frames, accepted ? 1 : 0, g_fifo_count, g_idle_seconds, (unsigned long long)g_refused, fill, avg, trim,
            (unsigned long long)under, (unsigned long long)skip, (unsigned long long)over, (unsigned long long)gap, read_t,
            g_last_read_vi);
}


// The device. Only one thread at a time opens or closes one; closing waits
// for the callback, so not with g_out_mutex held.
std::mutex g_device_mutex;
bool g_audio_there = false;       // SDL's audio is up (audio_init)
bool g_opened = false;            // one was open already
std::string g_wanted_device;      // from the settings, "" the default
std::string g_open_device;        // the one that is open, "" the default

SDL_AudioDeviceID open_device(const char* name, bool first, SDL_AudioSpec& have) {
    SDL_AudioSpec want{};
    want.freq = first ? kWantedOutputRate : g_out_rate;  // (a pack's song is read at one rate)
    want.format = AUDIO_F32SYS;
    want.channels = kChannels;
    want.samples = kDevicePeriodFrames;
    want.callback = audio_callback;
    // No SDL_AUDIO_ALLOW_SAMPLES_CHANGE: SDL's dummy driver (headless runs,
    // CI) then picks 512 frames but sizes its mix buffer for the requested
    // 480 and its thread writes past it (seen under valgrind; the renderer
    // test aborted). With a fixed period SDL buffers internally and the
    // callback always gets kDevicePeriodFrames.
    return SDL_OpenAudioDevice(name, 0, &want, &have, first ? SDL_AUDIO_ALLOW_FREQUENCY_CHANGE : 0);
}

// Opens the device that is wanted, or else the default one.
void reopen_locked() {
    if (!g_audio_there) return;
    SDL_AudioDeviceID old = 0;
    {
        std::lock_guard lock{g_out_mutex};
        std::swap(old, g_device);
    }
    if (old != 0) SDL_CloseAudioDevice(old);
    const bool first = !g_opened;
    SDL_AudioSpec have{};
    SDL_AudioDeviceID device = 0;
    g_open_device = g_wanted_device;
    if (!g_wanted_device.empty()) {
        device = open_device(g_wanted_device.c_str(), first, have);
        if (device == 0) {
            fprintf(stdout, "[halberd] audio: \"%s\" is not there (%s); the default device plays\n", g_wanted_device.c_str(), SDL_GetError());
            g_open_device.clear();
        }
    }
    if (device == 0) device = open_device(nullptr, first, have);
    if (device == 0) {
        fprintf(stderr, "[halberd] no audio device (%s); nothing will be played\n", SDL_GetError());
        return;
    }
    {
        std::lock_guard ai_lock{g_ai_mutex};
        std::lock_guard lock{g_out_mutex};
        g_out_rate = have.freq;
        reset_output_locked(g_ai_rate);
        g_opened = true;
        g_device = device;
    }
    SDL_PauseAudioDevice(device, 0);
    fprintf(stdout, "[halberd] audio: SDL driver \"%s\", device \"%s\", %d Hz stereo, %d-frame period\n", SDL_GetCurrentAudioDriver(),
            g_open_device.empty() ? "default" : g_open_device.c_str(), have.freq, have.samples);
    fflush(stdout);
}

} // namespace

// AI_LEN as the game reads it (kirby64.toml hooks auThreadMain's two loads).
// `retraces`: retraces since the previous read -- 1 at the read that follows
// each retrace message (0x80020140), 0 at the one after a restart (0x80020808).
extern "C" uint32_t halberd_ai_len_read(uint32_t retraces) {
    std::lock_guard lock{g_ai_mutex};
    if (retraces > 0) {
        const double vi_rate = 60.0 * ultramodern::get_speed_multiplier();
        const double host_vis =
            std::floor(std::chrono::duration<double>(ultramodern::time_since_start()).count() * vi_rate);
        g_ai_time = std::max(g_ai_time + retraces * kViSeconds, (host_vis - kMaxAiLagVis) * kViSeconds);
    }
    g_last_ai_len = ai_len_bytes_locked(ai_now());
    g_last_read_time = std::chrono::steady_clock::now();
    g_last_read_vi = std::chrono::duration<double>(ultramodern::time_since_start()).count() * 60.0;  // log only
    return g_last_ai_len;
}

void halberd::audio_init(bool have_audio_ucode) {
    {
        std::lock_guard lock{g_ai_mutex};
        g_log = open_from_env("HALBERD_AUDIO_LOG", "w");
        if (g_log != nullptr) {
            g_log_t0 = std::chrono::steady_clock::now();
            fprintf(g_log, "t,ai_t,ai_len,buf_frames,accepted,fifo,ai_idle_s,refused,fill,avg_fill,trim,"
                           "underruns,skipped,overflow,gap,read_t,read_vi\n");
        }
        g_dump_ai = open_from_env("HALBERD_AUDIO_DUMP_AI", "wb");
    }
    std::lock_guard lock{g_out_mutex};
    g_silent_input = !have_audio_ucode;
    g_dump_out = open_from_env("HALBERD_AUDIO_DUMP_OUT", "wb");

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[halberd] SDL audio unavailable (%s); nothing will be played\n", SDL_GetError());
        return;
    }
    g_audio_there = true;
}

const char* halberd::audio_mode_description() {
    if (g_silent_input) {
        return g_device ? "SILENT (no recompiled aspMain; audio tasks complete without output) -> SDL device"
                        : "SILENT (no recompiled aspMain) -> no device";
    }
    return g_device ? "aspMain -> SDL device" : "aspMain -> no device (AI modelled, nothing played)";
}

void halberd::audio_set_frequency(uint32_t freq) {
    std::lock_guard lock{g_ai_mutex};
    if (freq == 0 || freq == g_ai_rate) {
        return;
    }
    // Let what is playing finish at the old rate first.
    double now = ai_now();
    ai_advance_locked(now);
    if (g_fifo_count > 0) {
        double elapsed = (now - g_cur_start) * g_ai_rate;
        g_fifo_frames[0] = static_cast<uint32_t>(std::max(0.0, g_fifo_frames[0] - elapsed));
        g_cur_start = now;
    }
    g_ai_rate = freq;
    std::lock_guard out_lock{g_out_mutex};
    if (g_device != 0) {
        reset_output_locked(freq);
    }
}

// osAiSetNextBuffer.
void halberd::audio_queue_samples(int16_t* data, size_t sample_count) {
    std::lock_guard lock{g_ai_mutex};

    // The AI only ever plays (length & 0x3FFF8) bytes: AI_LEN is 18 bits.
    uint32_t bytes = static_cast<uint32_t>(sample_count * sizeof(int16_t));
    uint32_t ai_bytes = bytes & kAiLenMask;
    if (ai_bytes != bytes) {
        static int warned = 0;
        if (warned < 5) {
            warned++;
            fprintf(stderr, "[halberd] AI buffer length 0x%08X masked to 0x%05X (AI_LEN is 18 bits)\n",
                    bytes, ai_bytes);
        }
    }
    uint32_t frames = ai_bytes / (kChannels * sizeof(int16_t));

    double now = ai_now();
    ai_advance_locked(now);
    bool accepted = frames > 0 && g_fifo_count < 2;
    if (frames > 0 && !accepted) {
        g_refused++;  // AI_STATUS.FULL: libultra's osAiSetNextBuffer returns -1
    }
    if (accepted) {
        if (g_fifo_count == 0) {
            g_cur_start = now;  // an idle AI starts the DMA at once
        }
        g_fifo_frames[g_fifo_count++] = frames;
        g_ai_started = true;
        if (g_dump_ai != nullptr) {
            dump_ai_locked(g_silent_input ? nullptr : data, frames);
        }
        std::lock_guard out_lock{g_out_mutex};
        if (g_device != 0) {
            ring_push_locked(g_silent_input ? nullptr : data, frames);
        }
    }
    if (g_log != nullptr) {
        log_line_locked(now, frames, accepted);
    }
    // Once a second or so: the process may end with _exit (main.cpp).
    static unsigned calls = 0;
    if (++calls % 64 == 0) {
        if (g_log != nullptr) {
            fflush(g_log);
        }
        if (g_dump_ai != nullptr) {
            fflush(g_dump_ai);
        }
    }
}

// Frames left in the playing DMA (ultramodern's osAiGetLength reports this,
// times 4, minus half a VI). Kirby 64 never calls osAiGetLength; it reads
// AI_LEN through halberd_ai_len_read().
size_t halberd::audio_frames_remaining() {
    std::lock_guard lock{g_ai_mutex};
    return ai_len_bytes_locked(ai_now()) / (kChannels * sizeof(int16_t));
}

void halberd::audio_set_device(const std::string& name) {
    std::lock_guard lock{g_device_mutex};
    if (name == g_wanted_device && g_opened) return;
    g_wanted_device = name;
    reopen_locked();
}

std::vector<std::string> halberd::audio_devices() {
    std::lock_guard lock{g_device_mutex};
    std::vector<std::string> names;
    if (!g_audio_there) return names;
    for (int i = 0, n = SDL_GetNumAudioDevices(0); i < n; i++) {
        const char* name = SDL_GetAudioDeviceName(i, 0);
        if (name != nullptr && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    return names;
}

void halberd::audio_handle_event(const SDL_Event& event) {
    if (event.type != SDL_AUDIODEVICEREMOVED && event.type != SDL_AUDIODEVICEADDED) return;
    if (event.adevice.iscapture != 0) return;
    std::lock_guard lock{g_device_mutex};
    if (event.type == SDL_AUDIODEVICEREMOVED && event.adevice.which == g_device) reopen_locked();
    // (SDL forgets a device that is gone when it is asked for the list; until
    // then the same one, back again, has another name.)
    const int count = SDL_GetNumAudioDevices(0);
    if (event.type != SDL_AUDIODEVICEADDED) return;
    // The one that is wanted is back, or there is one at last.
    bool back = g_device == 0;
    for (int i = 0; i < count && !back; i++) {
        const char* name = SDL_GetAudioDeviceName(i, 0);
        back = name != nullptr && g_open_device != g_wanted_device && g_wanted_device == name;
    }
    if (back) reopen_locked();
}

int halberd::audio_output_rate() { return g_device != 0 ? g_out_rate : 0; }

void halberd::audio_set_volume(float volume) {
    g_volume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}
