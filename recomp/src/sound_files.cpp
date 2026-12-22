// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's sounds as .wav and its songs as .mid, there and back.
//
// A song is a compressed MIDI file: a track for each of the 16 channels, notes
// with their length instead of an end, and what was there before referred to
// instead of written again. It repeats a part of each track; in the .mid that is
// controller 102 where the part starts and 103 where it ends, as the N64's own
// tools have it (104 and 105, before the end: how many times; without, for ever).

#include "sound_files.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>

#include <SDL2/SDL.h>

#include "rom_files.hpp"

namespace halberd::sounds {
namespace {

using rom_files::be32;
using Bytes = std::vector<uint8_t>;

int16_t be16(std::span<const uint8_t> d, size_t at) { return at + 2 <= d.size() ? int16_t(d[at] << 8 | d[at + 1]) : 0; }
void put(Bytes& to, uint32_t v, int bytes) {  // high byte first
    while (bytes-- > 0) to.push_back(uint8_t(v >> (8 * bytes)));
}
void put_low(Bytes& to, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) to.push_back(uint8_t(v >> (8 * i)));
}
uint32_t low32(std::span<const uint8_t> d, size_t at) {
    return at + 4 <= d.size() ? d[at] | uint32_t(d[at + 1]) << 8 | uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24 : 0;
}

// ------------------------------------------------------------ recordings

constexpr int kSets = 4, kFrame = 16, kFrameBytes = 9;
// For each set, what each of the two samples before adds to the next eight.
using Book = std::array<std::array<std::array<int, 8>, 2>, kSets>;

int narrow(int v) { return std::clamp(v, -32768, 32767); }

// Eight samples from what is left over of each, `before`: the last two.
void eight(const std::array<std::array<int, 8>, 2>& set, const int* rest, const int* before, int* out) {
    for (int i = 0; i < 8; i++) {
        int64_t v = int64_t(rest[i]) * 2048 + int64_t(set[0][i]) * before[0] + int64_t(set[1][i]) * before[1];
        for (int j = 0; j < i; j++) v += int64_t(set[1][i - 1 - j]) * rest[j];
        out[i] = narrow(int(v >> 11));
    }
}

// ------------------------------------------------------------ songs

struct Event {
    uint32_t tick = 0;
    enum Kind { kMidi, kNote, kTempo, kLoopStart, kLoopEnd, kEnd } kind = kMidi;
    uint8_t status = 0, a = 0, b = 0;
    uint32_t value = 0;  // a note's length, the tempo, or how often to repeat (0 for ever)
};
struct Song {
    uint32_t division = 384;
    std::array<std::vector<Event>, 16> tracks;
};

class TrackReader {
public:
    TrackReader(std::span<const uint8_t> song, size_t at) : song_(song), at_(at) {}
    std::vector<Event> read() {
        std::vector<Event> out;
        uint32_t tick = length();
        uint8_t last = 0;
        while (out.size() < 200000 && at_ < song_.size()) {
            Event e;
            e.tick = tick;
            const uint8_t first = byte();
            if (first == 0xFF) {
                const uint8_t what = byte();
                last = 0;
                if (what == 0x51) {
                    e.kind = Event::kTempo;
                    for (int i = 0; i < 3; i++) e.value = e.value << 8 | byte();
                } else if (what == 0x2E) {
                    e.kind = Event::kLoopStart;
                    byte(), byte();
                } else if (what == 0x2D && at_ + 6 <= song_.size()) {
                    e.kind = Event::kLoopEnd;
                    e.value = song_[at_] == 0xFF ? 0 : song_[at_];
                    at_ += 6;
                } else {
                    e.kind = Event::kEnd;
                    out.push_back(e);
                    break;
                }
            } else {
                if ((first & 0x80) != 0) last = first, e.a = byte();
                else e.a = first;
                e.status = last;
                const int kind = last & 0xF0;
                if (kind != 0xC0 && kind != 0xD0) e.b = byte();
                if (kind == 0x90) e.kind = Event::kNote, e.value = length();
            }
            out.push_back(e);
            tick += length();
        }
        return out;
    }

private:
    uint8_t byte() {
        if (left_ > 0) {
            left_--;
            return from_ < song_.size() ? song_[from_++] : 0;
        }
        if (at_ >= song_.size()) return 0;
        const uint8_t b = song_[at_++];
        if (b != 0xFE || at_ >= song_.size()) return b;
        if (song_[at_] == 0xFE) return song_[at_++];
        if (at_ + 3 > song_.size()) return 0;
        const size_t back = size_t(song_[at_]) << 8 | song_[at_ + 1];  // from the 0xFE
        left_ = song_[at_ + 2];
        from_ = at_ - 1 - std::min(back, at_ - 1);
        at_ += 3;
        return left_ > 0 ? byte() : 0;
    }
    uint32_t length() {
        uint32_t v = 0;
        for (int i = 0; i < 5; i++) {
            const uint8_t b = byte();
            v = v << 7 | (b & 0x7F);
            if ((b & 0x80) == 0) break;
        }
        return v;
    }
    std::span<const uint8_t> song_;
    size_t at_, from_ = 0;
    uint32_t left_ = 0;
};

void put_length(Bytes& to, uint32_t v) {
    for (int shift = 28; shift > 0; shift -= 7) {
        if (v >> shift != 0) to.push_back(uint8_t(0x80 | (v >> shift & 0x7F)));
    }
    to.push_back(uint8_t(v & 0x7F));
}

Song read_song(std::span<const uint8_t> song) {
    Song out;
    out.division = std::max(1u, be32(song, 64));
    for (uint32_t t = 0; t < 16; t++) {
        const uint32_t at = be32(song, 4 * t);
        if (at != 0 && at < song.size()) out.tracks[t] = TrackReader(song, at).read();
    }
    return out;
}

// What was written before is referred to where that is shorter. Never what a
// repeat's end or start is in the way of, as the game jumps there.
class Packer {
public:
    Packer(Bytes& to, size_t least) : to_(to), least_(least) {}
    void add(const Bytes& plain) {
        size_t i = 0;
        while (i < plain.size()) {
            size_t best = 0, from = 0;
            if (i + 5 <= plain.size()) {
                const auto range = seen_.equal_range(key(&plain[i]));
                int tries = 0;
                for (auto it = range.second; it != range.first && tries < 2000; tries++) {
                    const size_t at = (--it)->second;
                    if (to_.size() - at >= 0xFD00) break;
                    size_t n = 0;
                    while (n < 255 && i + n < plain.size() && at + n < to_.size() && plain_[at + n] && to_[at + n] == plain[i + n]) n++;
                    if (n > best) best = n, from = at;
                }
            }
            if (best >= least_) {
                const size_t back = to_.size() - from;
                for (const size_t b : {size_t(0xFE), back >> 8, back & 0xFF, best}) push(uint8_t(b), false);
                i += best;
            } else {
                push(plain[i], plain[i] != 0xFE);
                if (plain[i] == 0xFE) push(0xFE, false);
                i++;
            }
        }
    }
    void raw(uint8_t b) { push(b, false); }

private:
    static uint32_t key(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
    void push(uint8_t b, bool plain) {
        plain_.resize(to_.size());
        to_.push_back(b), plain_.push_back(plain);
        const size_t n = to_.size();
        if (n >= 4 && plain_[n - 1] && plain_[n - 2] && plain_[n - 3] && plain_[n - 4]) seen_.emplace(key(&to_[n - 4]), n - 4);
    }
    Bytes& to_;
    size_t least_;             // short references cost more than they save: what they are in can't be referred to
    std::vector<bool> plain_;  // read as they are, not a reference
    std::multimap<uint32_t, size_t> seen_;
};

Bytes write_song(const Song& song, size_t least) {
    Bytes out(68);
    const auto set = [&](size_t at, uint32_t v) {
        for (int i = 0; i < 4; i++) out[at + size_t(i)] = uint8_t(v >> (24 - 8 * i));
    };
    set(64, song.division);
    Packer packer(out, least);
    for (uint32_t t = 0; t < 16; t++) {
        const std::vector<Event>& events = song.tracks[t];
        if (events.empty()) continue;
        set(4 * t, uint32_t(out.size()));
        Bytes plain;
        const auto flush = [&] { packer.add(plain), plain.clear(); };
        uint32_t tick = 0;
        uint8_t last = 0;
        std::vector<size_t> starts{out.size()};  // (a repeat without a start: from the beginning)
        for (const Event& e : events) {
            put_length(plain, e.tick - tick);
            tick = e.tick;
            switch (e.kind) {
                case Event::kTempo:
                    put(plain, 0xFF51, 2), put(plain, e.value, 3);
                    last = 0;
                    break;
                case Event::kLoopStart:
                    put(plain, 0xFF2E00FF, 4);
                    flush();
                    starts.push_back(out.size());
                    last = 0;
                    break;
                case Event::kLoopEnd: {
                    flush();
                    const uint8_t times = e.value == 0 ? 0xFF : uint8_t(std::min(e.value, 254u));
                    for (const uint8_t b : {uint8_t(0xFF), uint8_t(0x2D), times, times}) packer.raw(b);
                    const uint32_t back = uint32_t(out.size() + 4 - starts.back());
                    for (int i = 0; i < 4; i++) packer.raw(uint8_t(back >> (24 - 8 * i)));
                    if (starts.size() > 1) starts.pop_back();
                    last = 0;
                    break;
                }
                case Event::kEnd:
                    put(plain, 0xFF2F, 2);
                    break;
                default:
                    if (e.status != last) plain.push_back(e.status);
                    last = e.status;
                    plain.push_back(e.a);
                    if ((e.status & 0xF0) != 0xC0 && (e.status & 0xF0) != 0xD0) plain.push_back(e.b);
                    if (e.kind == Event::kNote) put_length(plain, e.value);
            }
        }
        flush();
    }
    if (out.size() % 2 != 0) out.push_back(0);
    return out;
}

}  // namespace

std::vector<Wave> waves(std::span<const uint8_t> rom, const Bank& bank) {
    std::map<uint32_t, Wave> found;  // (some are more than one instrument's)
    const auto at = [&](uint32_t offset) { return be32(rom, bank.table + offset); };
    const uint32_t b = at(4), size = bank.table_end - bank.table;
    const uint32_t instruments = uint32_t(uint16_t(be16(rom, bank.table + b)));
    for (uint32_t i = 0; i <= instruments; i++) {
        const uint32_t instrument = i == instruments ? at(b + 8) : at(b + 12 + 4 * i);  // (the drums' is by itself)
        if (instrument == 0 || instrument >= size) continue;
        const uint32_t sounds = uint32_t(uint16_t(be16(rom, bank.table + instrument + 14)));
        for (uint32_t s = 0; s < sounds; s++) {
            Wave w;
            w.at = at(at(instrument + 16 + 4 * s) + 8);
            w.base = at(w.at), w.length = at(w.at + 4), w.loop_at = at(w.at + 12), w.book_at = at(w.at + 16);
            if (w.at >= size || w.book_at >= size || bank.data + size_t(w.base) + w.length > rom.size() || rom[bank.table + w.at + 8] != 0 ||
                at(w.book_at) != 2 || at(w.book_at + 4) != kSets) {
                continue;
            }
            if (w.loop_at != 0) w.loop = {at(w.loop_at), at(w.loop_at + 4), at(w.loop_at + 8)};
            found.emplace(w.at, w);
        }
    }
    std::vector<Wave> out;
    for (const auto& [place, w] : found) out.push_back(w);
    return out;
}

std::vector<int16_t> decode(std::span<const uint8_t> rom, const Bank& bank, const Wave& wave) {
    Book book{};
    for (int p = 0, at = int(bank.table + wave.book_at + 8); p < kSets; p++) {
        for (auto& row : book[size_t(p)]) {
            for (int& c : row) c = be16(rom, size_t(at)), at += 2;
        }
    }
    std::vector<int16_t> out;
    int before[2] = {};
    for (uint32_t f = 0; f + kFrameBytes <= wave.length; f += kFrameBytes) {
        const uint8_t* d = &rom[bank.data + wave.base + f];
        for (int half = 0; half < 2; half++) {
            int rest[8], samples[8];
            for (int i = 0; i < 8; i++) {
                const int v = d[1 + half * 4 + i / 2] >> (i % 2 == 0 ? 4 : 0) & 0xF;
                rest[i] = (v > 7 ? v - 16 : v) * (1 << (d[0] >> 4));
            }
            eight(book[d[0] & 3], rest, before, samples);
            for (const int s : samples) out.push_back(int16_t(s));
            before[0] = samples[6], before[1] = samples[7];
        }
    }
    return out;
}

Encoded encode(std::vector<int16_t> samples, const Loop& loop) {
    samples.resize((std::max<size_t>(samples.size(), 1) + kFrame - 1) / kFrame * kFrame);
    const size_t frames = samples.size() / kFrame;
    // For each frame, how its samples go with the two before each: the best
    // factors for any group of frames follow from the sums of these.
    struct Sums {
        double aa = 0, ab = 0, bb = 0, xa = 0, xb = 0, xx = 0;
        void operator+=(const Sums& s) { aa += s.aa, ab += s.ab, bb += s.bb, xa += s.xa, xb += s.xb, xx += s.xx; }
        double error(double a, double b) const { return xx - 2 * (a * xa + b * xb) + a * a * aa + 2 * a * b * ab + b * b * bb; }
    };
    std::vector<Sums> of(frames);
    for (size_t f = 0; f < frames; f++) {
        for (size_t i = f * kFrame; i < (f + 1) * kFrame; i++) {
            const double x = samples[i], a = i > 0 ? samples[i - 1] : 0, b = i > 1 ? samples[i - 2] : 0;
            of[f] += Sums{a * a, a * b, b * b, x * a, x * b, x * x};
        }
    }
    std::array<std::array<double, 2>, kSets> factors = {{{0.0, 0.0}, {0.9, 0.0}, {1.6, -0.7}, {1.9, -0.93}}};
    for (int round = 0; round < 12; round++) {
        std::array<Sums, kSets> group{};
        for (const Sums& s : of) {
            size_t best = 0;
            for (size_t p = 1; p < kSets; p++) {
                if (s.error(factors[p][0], factors[p][1]) < s.error(factors[best][0], factors[best][1])) best = p;
            }
            // (Each frame counts alike, however loud.)
            const double w = 1.0 / (s.xx + 1000.0);
            group[best] += Sums{s.aa * w, s.ab * w, s.bb * w, s.xa * w, s.xb * w, s.xx * w};
        }
        for (size_t p = 0; p < kSets; p++) {
            const Sums& s = group[p];
            const double d = s.aa * s.bb - s.ab * s.ab;
            if (d <= 1e-9) continue;
            double a = (s.xa * s.bb - s.xb * s.ab) / d, b = (s.xb * s.aa - s.xa * s.ab) / d;
            // Kept from ringing on: inside where such a filter dies away.
            b = std::clamp(b, -0.98, 0.98);
            a = std::clamp(a, -(0.98 - b), 0.98 - b);
            factors[p] = {a, b};
        }
    }
    Book book{};
    Encoded out;
    put(out.book, 2, 4), put(out.book, kSets, 4);
    for (size_t p = 0; p < kSets; p++) {
        const auto [a, b] = factors[p];
        for (int row = 0; row < 2; row++) {
            double before[2] = {row == 0 ? 1.0 : 0.0, row == 1 ? 1.0 : 0.0};
            for (int i = 0; i < 8; i++) {
                const double v = a * before[1] + b * before[0];
                book[p][size_t(row)][size_t(i)] = narrow(int(std::lround(v * 2048.0)));
                put(out.book, uint32_t(book[p][size_t(row)][size_t(i)]), 2);
                before[0] = before[1], before[1] = v;
            }
        }
    }

    std::vector<int16_t> played(samples.size());
    int before[2] = {};
    for (size_t f = 0; f < frames; f++) {
        const int16_t* want = &samples[f * kFrame];
        double least = std::numeric_limits<double>::max();
        uint8_t bytes[kFrameBytes] = {};
        int kept[kFrame] = {};
        for (int p = 0; p < kSets; p++) {
            const auto& set = book[size_t(p)];
            // How large what is left over gets, for the first shift to try.
            int most = 0;
            for (int i = 0; i < kFrame; i++) {
                const int a = i > 0 ? want[i - 1] : before[1], b = i > 1 ? want[i - 2] : i == 1 ? before[1] : before[0];
                most = std::max(most, std::abs(want[i] - ((set[1][0] * a + set[0][0] * b) >> 11)));
            }
            int first = 0;
            while (first < 12 && (7 << first) < most) first++;
            for (int shift = std::max(0, first - 2); shift <= std::min(12, first + 1); shift++) {
                int state[2] = {before[0], before[1]}, got[kFrame];
                uint8_t coded[kFrame];
                double error = 0;
                for (int half = 0; half < 2; half++) {
                    int rest[8] = {};
                    for (int i = 0; i < 8; i++) {
                        int64_t v = int64_t(set[0][size_t(i)]) * state[0] + int64_t(set[1][size_t(i)]) * state[1];
                        for (int j = 0; j < i; j++) v += int64_t(set[1][size_t(i - 1 - j)]) * rest[j];
                        const int left = want[half * 8 + i] - int(v >> 11);
                        const int q = std::clamp((left + (shift > 0 ? 1 << (shift - 1) : 0)) >> shift, -8, 7);
                        coded[half * 8 + i] = uint8_t(q & 0xF);
                        rest[i] = q * (1 << shift);
                    }
                    eight(set, rest, state, got + half * 8);
                    state[0] = got[half * 8 + 6], state[1] = got[half * 8 + 7];
                }
                for (int i = 0; i < kFrame; i++) error += double(got[i] - want[i]) * (got[i] - want[i]);
                if (error >= least) continue;
                least = error;
                bytes[0] = uint8_t(shift << 4 | p);
                for (int i = 0; i < 8; i++) bytes[1 + i] = uint8_t(coded[2 * i] << 4 | coded[2 * i + 1]);
                std::copy(got, got + kFrame, kept);
            }
        }
        out.data.insert(out.data.end(), bytes, bytes + kFrameBytes);
        for (int i = 0; i < kFrame; i++) played[f * kFrame + size_t(i)] = int16_t(kept[i]);
        before[0] = kept[14], before[1] = kept[15];
    }
    if (loop.count != 0 && loop.end > loop.start && loop.start + 1 < samples.size()) {
        put(out.loop, loop.start, 4), put(out.loop, std::min(loop.end, uint32_t(samples.size())), 4), put(out.loop, loop.count, 4);
        const size_t from = loop.start / kFrame * kFrame;  // it goes on after these
        for (size_t i = 0; i < kFrame; i++) put(out.loop, uint16_t(played[from + i]), 2);
    }
    return out;
}

std::vector<uint8_t> wav(const std::vector<int16_t>& samples, const Loop& loop) {
    const uint32_t bytes = uint32_t(samples.size() * 2), smpl = loop.count != 0 ? 8 + 60 : 0;
    Bytes out;
    const auto name = [&](const char* id) { out.insert(out.end(), id, id + 4); };
    name("RIFF"), put_low(out, 36 + bytes + smpl, 4), name("WAVE");
    name("fmt "), put_low(out, 16, 4), put_low(out, 1, 2), put_low(out, 1, 2), put_low(out, kRate, 4), put_low(out, kRate * 2, 4), put_low(out, 2, 2),
        put_low(out, 16, 2);
    name("data"), put_low(out, bytes, 4);
    for (const int16_t s : samples) put_low(out, uint16_t(s), 2);
    if (smpl != 0) {
        name("smpl"), put_low(out, 60, 4);
        for (const uint32_t v : {0u, 0u, 1000000000u / kRate, 60u, 0u, 0u, 0u, 1u, 0u}) put_low(out, v, 4);
        for (const uint32_t v : {0u, 0u, loop.start, loop.end - 1, 0u, loop.count == ~0u ? 0u : loop.count}) put_low(out, v, 4);
    }
    return out;
}

bool read_wav(std::span<const uint8_t> file, std::vector<int16_t>& samples, Loop& loop) {
    SDL_AudioSpec spec{};
    Uint8* data = nullptr;
    Uint32 bytes = 0;
    if (SDL_LoadWAV_RW(SDL_RWFromConstMem(file.data(), int(file.size())), 1, &spec, &data, &bytes) == nullptr) return false;
    SDL_AudioStream* const stream = SDL_NewAudioStream(spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 1, kRate);
    if (stream != nullptr && SDL_AudioStreamPut(stream, data, int(bytes)) == 0) {
        SDL_AudioStreamFlush(stream);
        samples.resize(size_t(std::max(0, SDL_AudioStreamAvailable(stream))) / 2);
        SDL_AudioStreamGet(stream, samples.data(), int(samples.size() * 2));
    }
    if (stream != nullptr) SDL_FreeAudioStream(stream);
    SDL_FreeWAV(data);
    for (size_t at = 12; at + 8 <= file.size(); at += 8 + size_t(low32(file, at + 4)) + (low32(file, at + 4) & 1)) {
        if (std::memcmp(&file[at], "smpl", 4) != 0 || low32(file, at + 8 + 28) == 0) continue;
        const double scale = double(kRate) / std::max(1, spec.freq);
        const uint32_t times = low32(file, at + 8 + 56);
        loop = {uint32_t(low32(file, at + 8 + 44) * scale), uint32_t((low32(file, at + 8 + 48) + 1.0) * scale), times == 0 ? ~0u : times};
        break;
    }
    return !samples.empty();
}

const char* const kSongNames[kSongs] = {
    "Boss", "Zero-Two Battle", "Victory Dance", "Victory Dance (Short)", "Life Lost", "Friends (Unused)", "Theater", "King Dedede's Castle",
    "Minigame Victory", "Aqua Star", "Neo Star", "Rock Star", "Pop Star", "Above the Clouds", "Mountain Stream", "Shiver Star",
    "Inside the Ruins", "Quiet Forest", "Ruins", "Ripple Star Catacombs", "Factory Inspection", "Ripple Star", "Game Over", "Bonus Game",
    "Checkerboard Chase", "Rock Star Select", "Pop Star Select", "Aqua Star Select", "Neo Star Select", "Shiver Star Select", "Invincible",
    "Training", "Bumper Crop Bump", "Miniboss", "Minigame Select", "Ripple Star Select", "Planet Select", "File Select",
    "Battle - Waddle Dee", "Battle - Adeleine", "Battle - King Dedede", "Opening", "Kirby's Quest", "What!", "I'll Go Too", "Eek!",
    "Mix Me In Too", "Whoa!!", "I'll Come Along with You", "On to Rock Star", "I'm Hungry", "Beach's Backyard", "Major Specialization",
    "Overnight Detective", "Final Battle", "Bye-Bye", "The End", "Silence", "Enemy Info", "Dark Star", "Miracle Matter", "100-Yard Hop",
    "Staff Credits",
};

uint32_t place(std::span<const uint8_t> rom, uint32_t number) {
    constexpr uint32_t kPlaces = 0x68210;  // D_800BFFC0
    const int at = number == 0 || number > kSongs ? -1 : be16(rom, kPlaces + 2 * number);
    return at < 0 || at >= int(kSongs) ? ~0u : uint32_t(at);
}

uint32_t number_at(std::span<const uint8_t> rom, uint32_t at) {
    for (uint32_t n = 1; n <= kSongs; n++) {
        if (place(rom, n) == at) return n;
    }
    return 0;
}

std::span<const uint8_t> song(std::span<const uint8_t> rom, uint32_t number) {
    const uint32_t n = place(rom, number);
    if (n == ~0u) return {};
    const uint32_t at = be32(rom, kSongTable + 4 + 8 * n), length = be32(rom, kSongTable + 8 + 8 * n);
    if (kSongTable + size_t(at) + length > rom.size()) return {};
    return rom.subspan(kSongTable + at, length);
}

bool song_loops(std::span<const uint8_t> song) {
    for (const auto& track : read_song(song).tracks) {
        if (std::any_of(track.begin(), track.end(), [](const Event& e) { return e.kind == Event::kLoopEnd && e.value == 0; })) return true;
    }
    return false;
}

std::vector<uint8_t> to_midi(std::span<const uint8_t> song) {
    const Song in = read_song(song);
    struct Out {
        uint32_t tick;
        int order;  // of those at one time: notes that end first
        Bytes bytes;
    };
    std::vector<std::vector<Out>> tracks(1);  // the tempo's
    for (uint8_t t = 0; t < 16; t++) {
        if (in.tracks[t].empty()) continue;
        std::vector<Out>& to = tracks.emplace_back();
        const auto control = [&](uint32_t tick, int order, uint8_t which, uint32_t value) {
            to.push_back({tick, order, {uint8_t(0xB0 | t), which, uint8_t(value)}});
        };
        for (const Event& e : in.tracks[t]) {
            switch (e.kind) {
                case Event::kTempo:
                    tracks[0].push_back({e.tick, 1, {0xFF, 0x51, 3, uint8_t(e.value >> 16), uint8_t(e.value >> 8), uint8_t(e.value)}});
                    break;
                case Event::kLoopStart:
                    control(e.tick, 1, 102, 0);
                    break;
                case Event::kLoopEnd:
                    if (e.value != 0) control(e.tick, 1, e.value > 127 ? 105 : 104, e.value & 127);
                    control(e.tick, 1, 103, 0);
                    break;
                case Event::kNote:
                    to.push_back({e.tick, 1, {e.status, e.a, e.b}});
                    to.push_back({e.tick + std::max(1u, e.value), 0, {uint8_t(0x80 | (e.status & 0xF)), e.a, 64}});
                    break;
                case Event::kEnd:
                    to.push_back({e.tick, 2, {}});
                    break;
                default:
                    to.push_back({e.tick, 1, {e.status, e.a}});
                    if ((e.status & 0xF0) != 0xC0 && (e.status & 0xF0) != 0xD0) to.back().bytes.push_back(e.b);
            }
        }
    }
    Bytes out;
    const auto name = [](Bytes& to, const char* id) { to.insert(to.end(), id, id + 4); };
    name(out, "MThd"), put(out, 6, 4), put(out, 1, 2), put(out, uint32_t(tracks.size()), 2), put(out, in.division, 2);
    for (std::vector<Out>& track : tracks) {
        std::stable_sort(track.begin(), track.end(), [](const Out& a, const Out& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });
        Bytes body;
        uint32_t tick = 0;
        for (const Out& e : track) {
            if (e.bytes.empty()) continue;
            put_length(body, e.tick - tick);
            tick = e.tick;
            body.insert(body.end(), e.bytes.begin(), e.bytes.end());
        }
        put_length(body, track.empty() ? 0 : track.back().tick - tick);
        put(body, 0xFF2F00, 3);
        name(out, "MTrk"), put(out, uint32_t(body.size()), 4);
        out.insert(out.end(), body.begin(), body.end());
    }
    return out;
}

std::vector<uint8_t> from_midi(std::span<const uint8_t> midi, std::string& why) {
    if (midi.size() < 14 || std::memcmp(midi.data(), "MThd", 4) != 0) return why = "it is not a MIDI file", Bytes{};
    if ((midi[12] & 0x80) != 0) return why = "its time is in frames, not in beats", Bytes{};
    Song song;
    song.division = std::max(1u, uint32_t(uint16_t(be16(midi, 12))));
    std::vector<Event> tempo;
    std::array<uint32_t, 16> end{};
    size_t at = 8 + be32(midi, 4);
    while (at + 8 <= midi.size()) {
        const size_t size = be32(midi, at + 4), stop = std::min(midi.size(), at + 8 + size);
        const bool track = std::memcmp(&midi[at], "MTrk", 4) == 0;
        size_t p = at + 8;
        at = stop;
        if (!track) continue;
        const auto byte = [&] { return p < stop ? midi[p++] : uint8_t(0); };
        const auto length = [&] {
            uint32_t v = 0;
            for (int i = 0; i < 4; i++) {
                const uint8_t b = byte();
                v = v << 7 | (b & 0x7F);
                if ((b & 0x80) == 0) break;
            }
            return v;
        };
        uint32_t tick = 0;
        uint8_t last = 0;
        std::array<uint32_t, 16> times{};
        std::array<bool, 16> used{};
        std::map<std::pair<int, int>, std::vector<size_t>> held;  // by channel and key, in the channel's events
        while (p < stop) {
            tick += length();
            uint8_t first = byte();
            if (first == 0xFF) {
                const uint8_t what = byte();
                const uint32_t n = length();
                if (what == 0x51 && n == 3 && p + 3 <= stop) {
                    Event e{tick, Event::kTempo, 0, 0, 0, uint32_t(midi[p]) << 16 | uint32_t(midi[p + 1]) << 8 | midi[p + 2]};
                    tempo.push_back(e);
                }
                p = std::min(stop, p + n);
                if (what == 0x2F) break;
                continue;
            }
            if (first == 0xF0 || first == 0xF7) {
                p = std::min(stop, p + length());
                continue;
            }
            uint8_t a = first;
            if ((first & 0x80) != 0) last = first, a = byte();
            if ((last & 0x80) == 0) return why = "it is damaged", Bytes{};
            const uint8_t kind = last & 0xF0, channel = last & 0xF;
            const uint8_t b = kind == 0xC0 || kind == 0xD0 ? uint8_t(0) : byte();
            std::vector<Event>& to = song.tracks[channel];
            used[channel] = true;
            if (kind == 0x80 || (kind == 0x90 && b == 0)) {
                auto& notes = held[{channel, a}];
                if (!notes.empty()) {
                    to[notes.front()].value = tick - to[notes.front()].tick;
                    notes.erase(notes.begin());
                }
            } else if (kind == 0x90) {
                held[{channel, a}].push_back(to.size());
                to.push_back({tick, Event::kNote, last, a, b, 0});
            } else if (kind == 0xB0 && a >= 102 && a <= 105) {
                if (a == 102) to.push_back({tick, Event::kLoopStart});
                else if (a == 103) to.push_back({tick, Event::kLoopEnd, 0, 0, 0, times[channel]}), times[channel] = 0;
                else times[channel] = a == 104 ? b : b + 128u;
            } else {
                to.push_back({tick, Event::kMidi, last, a, b, 0});
            }
        }
        for (size_t c = 0; c < 16; c++) {
            if (used[c]) end[c] = std::max(end[c], tick);
        }
        for (const auto& [key, notes] : held) {
            for (const size_t i : notes) song.tracks[size_t(key.first)][i].value = tick - song.tracks[size_t(key.first)][i].tick;
        }
    }
    if (std::all_of(song.tracks.begin(), song.tracks.end(), [](const auto& t) { return t.empty(); })) return why = "it has no notes", Bytes{};
    for (auto& track : song.tracks) {
        std::stable_sort(track.begin(), track.end(), [](const Event& a, const Event& b) { return a.tick < b.tick; });
    }
    // The tempo is in the first track, as in the game's: before the notes of
    // its time, and in what is repeated from there.
    std::stable_sort(tempo.begin(), tempo.end(), [](const Event& a, const Event& b) { return a.tick < b.tick; });
    std::vector<Event>& first = song.tracks[0];
    for (const Event& e : tempo) {
        auto to = std::find_if(first.begin(), first.end(), [&](const Event& x) { return x.tick >= e.tick; });
        for (auto it = to; it != first.end() && it->tick == e.tick; ++it) {
            if (it->kind == Event::kLoopStart) to = it + 1;
        }
        first.insert(to, e);
    }
    for (size_t c = 0; c < 16; c++) {
        std::vector<Event>& track = song.tracks[c];
        if (track.empty()) continue;
        track.push_back({std::max(end[c], track.back().tick), Event::kEnd});
    }
    Bytes best;
    for (const size_t least : {8, 10, 12, 16, 20, 28}) {
        Bytes one = write_song(song, least);
        if (best.empty() || one.size() < best.size()) best = std::move(one);
    }
    return best;
}

}  // namespace halberd::sounds
