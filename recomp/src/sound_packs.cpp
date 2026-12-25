// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Music and sounds in asset packs, with the names Dump Assets gives them:
//   sounds/Effects/012.wav, sounds/Instruments/045.wav
//              a recording, coded as the console's are and put after the
//              game's ROM; the game's loaded table is pointed at it.
//   music/013 Pop Star.mid
//              a song played with the game's instruments: put there too.
//   music/013 Pop Star.ogg (or .wav)
//              a song played as it is: the game's own goes on without a sound
//              (it is waited for in places), and its volume counts for this.
// Of a song's file only the number counts.

#include "sound_packs.hpp"

#include "game_audio.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include <SDL2/SDL.h>

#define STB_VORBIS_HEADER_ONLY
#include "stb/stb_vorbis.c"

#include "librecomp/game.hpp"

#include "asset_packs.hpp"
#include "halberd.hpp"
#include "rom_files.hpp"
#include "sound_files.hpp"

namespace {

namespace fs = std::filesystem;
namespace snd = halberd::sounds;
using halberd::rom_files::be32;

// ------------------------------------------------------------ the files

enum class Kind { None, Effect, Instrument, Midi, Stream };

// What a pack's file is, and its number.
Kind kind_of(const std::string& file, uint32_t& number) {
    std::string path = file;
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return c == '\\' ? '/' : char(std::tolower(c)); });
    path.insert(0, "/");
    const size_t slash = path.rfind('/');
    const std::string name = path.substr(slash + 1), folder = path.substr(0, slash + 1);
    const std::string end = name.size() > 4 ? name.substr(name.size() - 4) : "";
    size_t digits = 0;
    while (digits < name.size() && std::isdigit(static_cast<unsigned char>(name[digits])) != 0) digits++;
    if (digits == 0 || digits > 4) return Kind::None;
    number = uint32_t(std::atoi(name.substr(0, digits).c_str()));
    if (end == ".wav" && folder.ends_with("/sounds/effects/")) return Kind::Effect;
    if (end == ".wav" && folder.ends_with("/sounds/instruments/")) return Kind::Instrument;
    if (folder.find("/music/") == std::string::npos || number == 0 || number > snd::kSongs) return Kind::None;
    if (end == ".mid") return Kind::Midi;
    return end == ".ogg" || end == ".wav" ? Kind::Stream : Kind::None;
}

struct File {
    fs::path pack;
    std::string file;
    bool operator==(const File&) const = default;
};
// What the packs that are on have, ready to be used.
struct Set {
    struct Sound {
        int bank;
        snd::Wave wave;
        uint32_t at;  // from the start of `data`
        snd::Encoded coded;
    };
    struct Midi {
        uint32_t number, at, size;
    };
    std::vector<uint8_t> data;
    std::vector<Sound> sounds;
    std::vector<Midi> midis;
    std::map<uint32_t, File> streams;
};

std::mutex g_mutex;  // these
std::map<std::string, std::string> g_problems;
std::shared_ptr<const Set> g_ready;  // for the game's thread to take
uint32_t g_asked = 0;                // the last load()

constexpr uint32_t kHalf = halberd::sound_packs::kRoom / 2;  // (what is being played stays as it is)

void read(uint32_t asked, const std::vector<halberd::sound_packs::Source>& packs) {
    const std::span<const uint8_t> rom = recomp::get_rom();
    auto set = std::make_shared<Set>();
    std::map<std::string, std::string> problems;
    // Which pack's file counts for each number of each kind.
    std::map<std::pair<Kind, uint32_t>, std::pair<const halberd::sound_packs::Source*, const std::string*>> use;
    for (const auto& pack : packs) {
        for (const std::string& file : pack.files) {
            uint32_t number = 0;
            const Kind kind = kind_of(file, number);
            if (kind == Kind::None) continue;
            // (A song is one or the other; in one pack, the recording.)
            const auto other = use.find({kind == Kind::Midi ? Kind::Stream : Kind::Midi, number});
            if ((kind == Kind::Midi || kind == Kind::Stream) && other != use.end()) {
                if (kind == Kind::Midi && other->second.first == &pack) continue;
                use.erase(other);
            }
            use[{kind, number}] = {&pack, &file};
        }
    }
    std::vector<snd::Wave> waves[2];
    for (int b = 0; b < 2; b++) waves[b] = snd::waves(rom, snd::kBanks[b]);
    uint32_t longest = 0;  // the game's room for a song
    for (uint32_t n = 1; n <= snd::kSongs; n++) longest = std::max(longest, uint32_t(snd::song(rom, n).size() + 1) & ~1u);
    for (const auto& [what, from] : use) {
        const Kind kind = what.first;
        const uint32_t number = what.second;
        const halberd::sound_packs::Source* const pack = from.first;
        const std::string* const file = from.second;
        const auto wrong = [&](const std::string& why) {
            std::string& to = problems[pack->name];
            if (to.empty()) to = file->substr(file->rfind('/') + 1) + ": " + why + ".";
        };
        if (kind == Kind::Stream) {
            set->streams[number] = {pack->path, *file};
            continue;
        }
        std::vector<uint8_t> bytes;
        if (!halberd::assets::read_file(pack->path, *file, bytes)) {
            wrong("it can't be read");
            continue;
        }
        std::vector<uint8_t> coded;
        if (kind == Kind::Midi) {
            const std::span<const uint8_t> own = snd::song(rom, number);
            if (snd::to_midi(own) == bytes) continue;  // (as it was dumped)
            std::string why;
            coded = snd::from_midi(bytes, why);
            if (coded.empty()) wrong(why);
            else if (coded.size() > longest) wrong("it is too long for the game"), coded.clear();
            if (coded.empty()) continue;
        }
        const int bank = kind == Kind::Effect ? 0 : 1;
        Set::Sound sound{bank, {}, 0, {}};
        if (kind != Kind::Midi) {
            if (number >= waves[bank].size()) {
                wrong("the game has no such sound");
                continue;
            }
            sound.wave = waves[bank][number];
            const std::vector<int16_t> own = snd::decode(rom, snd::kBanks[bank], sound.wave);
            std::vector<int16_t> samples;
            snd::Loop loop = sound.wave.loop;
            if (!snd::read_wav(bytes, samples, loop)) {
                wrong("it is not a .wav that can be read");
                continue;
            }
            if (samples == own) continue;
            if (loop.count != 0 && loop.end > samples.size()) loop = {0, uint32_t(samples.size()), loop.count};
            sound.coded = snd::encode(std::move(samples), loop);
            coded = std::move(sound.coded.data);
        }
        const uint32_t at = uint32_t(set->data.size() + 15) & ~15u;
        if (at + coded.size() + 16 > kHalf) {
            wrong("there is no more room for it");
            continue;
        }
        set->data.resize(at);
        set->data.insert(set->data.end(), coded.begin(), coded.end());
        if (kind == Kind::Midi) {
            set->midis.push_back({number, at, uint32_t(coded.size())});
        } else {
            sound.at = at;
            sound.wave.length = uint32_t(coded.size());
            set->sounds.push_back(std::move(sound));
        }
    }
    std::lock_guard lock(g_mutex);
    if (asked != g_asked) return;
    g_problems = std::move(problems);
    g_ready = std::move(set);
}

// ------------------------------------------------------------ a song's recording

struct Track {
    std::vector<int16_t> samples;  // two channels, at the output's rate; its size from the start
    std::atomic<size_t> ready{0};  // frames of it that are there
    std::atomic<bool> failed{false}, left{false};
    std::atomic<size_t> frames{0};  // in all, once known
    size_t loop_start = 0, loop_end = 0;  // (set before `frames`)
    bool loops = false;
    // The callback's:
    size_t at = 0;
    float gain = 0.0f;
};

std::mutex g_track_mutex;
std::shared_ptr<Track> g_track;
std::atomic<float> g_gain{0.0f};
std::atomic<bool> g_held{false};

// The game's songs are quieter than what is mastered to be played by itself.
constexpr float kLevel = 0.35f;

void decode(const std::shared_ptr<Track>& track, const File& from, int rate) {
    const auto fail = [&] {
        fprintf(stderr, "[halberd] assets: %s could not be played\n", from.file.c_str());
        const std::u8string name = from.pack.filename().u8string();
        std::lock_guard lock(g_mutex);
        std::string& to = g_problems[{name.begin(), name.end()}];
        if (to.empty()) to = from.file.substr(from.file.rfind('/') + 1) + ": it is not an .ogg (Vorbis) or .wav that can be played.";
        track->failed = true;
    };
    std::vector<uint8_t> bytes;
    if (!halberd::assets::read_file(from.pack, from.file, bytes)) return fail();
    SDL_AudioSpec spec{};
    Uint8* wav = nullptr;
    Uint32 wav_bytes = 0;
    int error = 0;
    stb_vorbis* ogg = nullptr;
    size_t total = 0, loop_start = 0, loop_end = 0;
    if (bytes.size() > 4 && std::memcmp(bytes.data(), "OggS", 4) == 0) {
        ogg = stb_vorbis_open_memory(bytes.data(), int(bytes.size()), &error, nullptr);
        if (ogg == nullptr) return fail();
        const stb_vorbis_info info = stb_vorbis_get_info(ogg);
        spec.freq = int(info.sample_rate), spec.channels = 2, spec.format = AUDIO_S16SYS;
        total = stb_vorbis_stream_length_in_samples(ogg);
        // Where it repeats, as games have it in the file's tags.
        const stb_vorbis_comment tags = stb_vorbis_get_comment(ogg);
        size_t length = 0;
        for (int i = 0; i < tags.comment_list_length; i++) {
            std::string tag = tags.comment_list[i];
            std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char c) { return char(std::toupper(c)); });
            const auto value = [&](const char* name, size_t& to) {
                if (tag.starts_with(name)) to = size_t(std::strtoull(tag.c_str() + std::strlen(name), nullptr, 10));
            };
            value("LOOPSTART=", loop_start), value("LOOPLENGTH=", length), value("LOOPEND=", loop_end);
        }
        if (length != 0) loop_end = loop_start + length;
    } else {
        if (SDL_LoadWAV_RW(SDL_RWFromConstMem(bytes.data(), int(bytes.size())), 1, &spec, &wav, &wav_bytes) == nullptr) return fail();
        total = wav_bytes / (size_t(SDL_AUDIO_BITSIZE(spec.format) / 8) * spec.channels);
    }
    SDL_AudioStream* const stream =
        total == 0 ? nullptr : SDL_NewAudioStream(spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2, rate);
    if (stream != nullptr) {
        const double scale = double(rate) / spec.freq;
        track->samples.resize((size_t(std::ceil(double(total) * scale)) + 8) * 2);
        if (loop_end <= loop_start || loop_end > total) loop_end = total;
        if (loop_start >= total) loop_start = 0;
        track->loop_start = size_t(double(loop_start) * scale), track->loop_end = size_t(double(loop_end) * scale);
        size_t filled = 0, wav_at = 0;
        const auto take = [&] {
            const int there = SDL_AudioStreamAvailable(stream);
            const size_t want = std::min(size_t(std::max(0, there)) / 4, track->samples.size() / 2 - filled);
            if (want == 0) return;
            SDL_AudioStreamGet(stream, &track->samples[filled * 2], int(want * 4));
            filled += want;
            track->ready.store(filled, std::memory_order_release);
        };
        std::vector<short> some(8192);
        while (!track->left) {
            if (ogg != nullptr) {
                const int n = stb_vorbis_get_samples_short_interleaved(ogg, 2, some.data(), int(some.size()));
                if (n == 0) break;
                SDL_AudioStreamPut(stream, some.data(), n * 4);
            } else {
                const size_t n = std::min<size_t>(wav_bytes - wav_at, size_t(SDL_AUDIO_BITSIZE(spec.format) / 8) * spec.channels * 8192);
                if (n == 0) break;
                SDL_AudioStreamPut(stream, wav + wav_at, int(n));
                wav_at += n;
            }
            take();
        }
        SDL_AudioStreamFlush(stream);
        take();
        SDL_FreeAudioStream(stream);
        track->loop_end = std::min(track->loop_end, filled);
        track->frames.store(filled, std::memory_order_release);
        if (filled == 0) fail();
    } else {
        fail();
    }
    if (ogg != nullptr) stb_vorbis_close(ogg);
    if (wav != nullptr) SDL_FreeWAV(wav);
}

// ------------------------------------------------------------ the game

constexpr uint32_t kPlayer = 0x80096478, kSongId = 0x8009648C, kSongTable = 0x80096474;  // auBGMPlayers, auBGMSongId, auSeqFile
constexpr uint32_t kState = 0x34, kVolume = 0x3A;                                      // in the player
constexpr float kFull = 0x7800;                                                         // MAX_VOL

uint32_t g_room = 0;        // in the ROM, after the game's
uint32_t g_half = 0;
recomp_func_t* g_set_volume = nullptr;
std::shared_ptr<const Set> g_set;  // the game's thread's: in use
int g_wanted = -1;                 // the song's volume, as the game has set it
uint32_t g_song = 0;               // the one that plays, 0 none
bool g_muted = false;              // the player's volume is 0 for a recording's sake
float g_level = 1.0f;              // the menu's for music, as it is in the player's volume
File g_playing;                    // instead of it, while g_track is there

uint32_t& word(uint8_t* rdram, uint32_t address) { return *reinterpret_cast<uint32_t*>(rdram + (address & 0xFFFFFC)); }
bool in_memory(uint32_t address) { return address >= 0x80000000u && address < 0x80800000u; }

bool streaming() {
    std::lock_guard lock(g_track_mutex);
    return g_track != nullptr;
}
void stop_track() {
    std::lock_guard lock(g_track_mutex);
    if (g_track != nullptr) g_track->left = true;
    g_track.reset();
}

const File* stream_of(uint32_t song) {
    if (g_set == nullptr) return nullptr;
    const auto it = g_set->streams.find(song);
    return it == g_set->streams.end() ? nullptr : &it->second;
}

void start_track(const File& file, uint32_t song) {
    stop_track();
    const int rate = halberd::audio_output_rate();
    if (rate == 0) return;
    auto track = std::make_shared<Track>();
    track->loops = snd::song_loops(snd::song(recomp::get_rom(), song));
    g_playing = file;
    std::thread([track, file, rate] { decode(track, file, rate); }).detach();
    std::lock_guard lock(g_track_mutex);
    g_track = std::move(track);
}

// alCSPSetVol(player, volume), as the game does; around_volume() sees it too.
void set_volume(uint8_t* rdram, const recomp_context* from, uint32_t player) {
    if (g_wanted < 0 || g_set_volume == nullptr) return;
    recomp_context ctx = *from;
    ctx.r4 = gpr(int32_t(player)), ctx.r5 = gpr(g_wanted);
    g_set_volume(rdram, &ctx);
}

bool patched(uint8_t* rdram, const Set::Sound& s, uint32_t room) {
    const uint32_t bank = word(rdram, snd::kBanks[s.bank].pointer);
    const uint32_t table = bank - be32(recomp::get_rom(), snd::kBanks[s.bank].table + 4);
    return !in_memory(bank) || word(rdram, table + s.wave.at) == room + s.at;
}

void put_bytes(uint8_t* rdram, uint32_t address, std::span<const uint8_t> bytes) {
    for (size_t i = 0; i < bytes.size(); i++) rdram[((address + i) & 0xFFFFFF) ^ 3] = bytes[i];
}

// Points the game's tables at the sounds in `set`, or (null) at its own.
void point(uint8_t* rdram, const Set& set, bool own) {
    const std::span<const uint8_t> rom = recomp::get_rom();
    const uint32_t room = g_room + g_half * kHalf;
    for (const Set::Sound& s : set.sounds) {
        const snd::Bank& bank = snd::kBanks[s.bank];
        const uint32_t loaded = word(rdram, bank.pointer);
        if (!in_memory(loaded)) continue;
        const uint32_t table = loaded - be32(rom, bank.table + 4), wave = table + s.wave.at;
        const bool loop = s.wave.loop_at != 0 && (own || !s.coded.loop.empty());
        word(rdram, wave) = own ? bank.data + s.wave.base : room + s.at;
        word(rdram, wave + 4) = own ? be32(rom, bank.table + s.wave.at + 4) : s.wave.length;
        word(rdram, wave + 12) = loop ? table + s.wave.loop_at : 0;
        put_bytes(rdram, table + s.wave.book_at, own ? rom.subspan(bank.table + s.wave.book_at, snd::kBookBytes) : std::span(s.coded.book));
        if (loop) put_bytes(rdram, table + s.wave.loop_at, own ? rom.subspan(bank.table + s.wave.loop_at, snd::kLoopBytes) : std::span(s.coded.loop));
    }
    const uint32_t songs = word(rdram, kSongTable);
    for (const Set::Midi& m : set.midis) {
        if (!in_memory(songs)) break;
        const uint32_t row = 8 * snd::place(rom, m.number), entry = songs + 4 + row;
        word(rdram, entry) = own ? snd::kSongTable + be32(rom, snd::kSongTable + 4 + row) : room + m.at;
        word(rdram, entry + 4) = own ? (be32(rom, snd::kSongTable + 8 + row) + 1) & ~1u : m.size;
    }
}

}  // namespace

size_t halberd::sound_packs::count(const std::vector<std::string>& files) {
    uint32_t number = 0;
    return size_t(std::count_if(files.begin(), files.end(), [&](const std::string& f) { return kind_of(f, number) != Kind::None; }));
}

void halberd::sound_packs::load(std::vector<Source> packs) {
    uint32_t asked = 0;
    {
        std::lock_guard lock(g_mutex);
        asked = ++g_asked;
    }
    std::thread([asked, packs = std::move(packs)] { read(asked, packs); }).detach();
}

std::string halberd::sound_packs::problem(const std::string& pack) {
    std::lock_guard lock(g_mutex);
    const auto it = g_problems.find(pack);
    return it == g_problems.end() ? "" : it->second;
}

void halberd::sound_packs::boot(uint32_t at) { g_room = at; }

void halberd::sound_packs::bind(recomp_func_t* set_volume) { g_set_volume = set_volume; }

void halberd::sound_packs::frame(uint8_t* rdram, recomp_context* ctx) {
    std::shared_ptr<const Set> ready;
    {
        std::lock_guard lock(g_mutex);
        ready = std::move(g_ready);
        g_ready.reset();
    }
    const uint32_t player = word(rdram, kPlayer);
    if (in_memory(player) && g_wanted >= 0 && g_level != game_audio::music_level()) set_volume(rdram, ctx, player);
    if (g_room == 0 || recomp::get_rom().size() < size_t(g_room) + kRoom || !in_memory(player) || !in_memory(word(rdram, kSongTable))) {
        std::lock_guard lock(g_mutex);  // (the game has not loaded its sounds yet)
        if (ready != nullptr && g_ready == nullptr) g_ready = std::move(ready);
        return;
    }
    const bool plays = g_song != 0 && word(rdram, player + kState) == 1;  // AL_PLAYING
    if (ready != nullptr) {
        if (g_set != nullptr) point(rdram, *g_set, true);
        g_half ^= 1;
        // (librecomp has no way to change the ROM but as a whole; this is its room of ours.)
        uint8_t* const rom = const_cast<uint8_t*>(recomp::get_rom().data());
        std::copy(ready->data.begin(), ready->data.end(), rom + g_room + g_half * kHalf);
        g_set = std::move(ready);
        point(rdram, *g_set, false);
        const File* const file = stream_of(g_song);
        if (streaming() ? file == nullptr || !(*file == g_playing) : file != nullptr && plays) {
            stop_track();
            if (file != nullptr && plays) start_track(*file, g_song);
            set_volume(rdram, ctx, player);
        }
        fprintf(stdout, "[halberd] assets: %zu sounds, %zu songs (.mid) and %zu recorded songs in use\n", g_set->sounds.size(), g_set->midis.size(),
                g_set->streams.size());
        fflush(stdout);
    } else if (g_set != nullptr && !g_set->sounds.empty() && !patched(rdram, g_set->sounds[0], g_room + g_half * kHalf)) {
        point(rdram, *g_set, false);  // (the game has loaded its tables again)
    }
    bool failed = false;
    {
        std::lock_guard lock(g_track_mutex);
        failed = g_track != nullptr && g_track->failed;
    }
    if (failed) {  // the game's own, then
        stop_track();
        set_volume(rdram, ctx, player);
    }
}

void halberd::sound_packs::around_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (uint32_t(ctx->r4) == word(rdram, kPlayer)) {
        g_wanted = int16_t(ctx->r5);
        g_level = game_audio::music_level();
        g_gain = float(std::max(0, g_wanted)) / kFull * g_level;
        g_muted = streaming();
        ctx->r5 = g_muted ? 0 : gpr(std::lround(float(g_wanted) * g_level));
    }
    original(rdram, ctx);
}

void halberd::sound_packs::around_stop(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    if (uint32_t(ctx->r4) == word(rdram, kPlayer)) {
        g_song = 0;
        stop_track();
    }
    original(rdram, ctx);
}

void halberd::sound_packs::hold(bool on) { g_held = on; }

void halberd::sound_packs::around_play(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t player = uint32_t(ctx->r4);
    if (player == word(rdram, kPlayer)) {
        if (g_wanted < 0) {
            g_wanted = int16_t(word(rdram, player + kVolume) & 0xFFFF);
            g_gain = float(std::max(0, g_wanted)) / kFull * game_audio::music_level();
        }
        g_song = snd::number_at(recomp::get_rom(), word(rdram, word(rdram, kSongId)));
        const File* const file = stream_of(g_song);
        if (file != nullptr) start_track(*file, g_song);
        else stop_track();
        if (g_muted || file != nullptr || g_level != 1.0f || game_audio::music_level() != 1.0f) set_volume(rdram, ctx, player);
    }
    original(rdram, ctx);
}

void halberd::sound_packs::mix(float* out, int frames) {
    std::lock_guard lock(g_track_mutex);
    if (g_track == nullptr || g_held) return;
    Track& t = *g_track;
    const size_t ready = t.ready.load(std::memory_order_acquire), all = t.frames.load(std::memory_order_acquire);
    const float to = g_gain * kLevel;
    const bool mono = game_audio::mono();
    for (int i = 0; i < frames; i++) {
        const bool last = all != 0 && t.at >= (t.loops ? t.loop_end : all);
        if (last && t.loops) t.at = t.loop_start;
        if (t.at >= ready) break;  // over, or not read yet
        t.gain += (to - t.gain) * 0.005f;  // (no clicks)
        const float left = float(t.samples[t.at * 2]), right = float(t.samples[t.at * 2 + 1]), mean = (left + right) * 0.5f;
        const float scale = (1.0f / 32768.0f) * t.gain;
        out[2 * i] += (mono ? mean : left) * scale;
        out[2 * i + 1] += (mono ? mean : right) * scale;
        t.at++;
    }
}
