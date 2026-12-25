// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the levels of the game's music and sound effects, and its
// Stereo / Mono setting.
//
// The game's synthesizer has two players. The one for songs has a volume the
// game sets and fades (alCSPSetVol; sound_packs.cpp is around it and puts the
// music's level in). The one for sound effects (D_800978E0) has one volume for
// all of them, a byte at +0x5A that the game sets when a scene starts
// (func_80023360); a sound's own volume is multiplied by it when it starts and
// whenever it changes.
//
// The setting is saveSoundMode, 1 stereo. The game's Options screen
// (func_8017E21C_ovl5) puts it into the save file too and tells the audio
// thread, which for mono gives both sides their mean. The same is done here,
// but only that byte of the file is written: the rest of the game's variables
// may be in the middle of a level. The same for its other setting, the HUD's
// style (saveHUDTheme).

#include "game_audio.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "halberd.hpp"
#include "online.hpp"

namespace {

using halberd::game_audio::Sound;

constexpr uint32_t kEffects = 0x800978E0;  // the player: +0x40 its sounds, +0x5A their volume
constexpr uint32_t kSounds = kEffects + 0x40, kEffectsVolume = kEffects + 0x5A;
constexpr uint32_t kFull = 0x7F;
constexpr uint32_t kSoundMode = 0x800D6BAC, kThreadMode = 0x8003F338;  // saveSoundMode, auSoundQuality
constexpr uint32_t kHudStyle = 0x800D6BB0, kHudStyles = 5;                // saveHUDTheme
constexpr uint32_t kFile = 0x800D6B88;                                  // saveCurrentFileNum
constexpr uint32_t kFiles = 0x800ECA08, kFileSize = 0x58, kFileSound = 0x11, kFileHud = 0x12, kFileWorld = 0;  // gSaveBuffer1.files
constexpr uint32_t kOptions = 0x8017E21C, kShown = 0x8018EDB9;  // the Options screen's code and what it shows

std::atomic<float> g_music{1.0f}, g_effects{1.0f};
std::atomic<Sound> g_sound{Sound::Unknown}, g_asked{Sound::Unknown};
std::atomic<int> g_hud{-1}, g_hud_asked{-1};

// The game's thread's.
int g_wanted = -1;  // the effects' volume, as the game has set it
float g_put = 1.0f;
recomp_func_t* g_effects_volume = nullptr;
recomp_func_t* g_file_checksum = nullptr;
recomp_func_t* g_write_file = nullptr;

uint32_t& word(uint8_t* rdram, uint32_t address) { return *reinterpret_cast<uint32_t*>(rdram + (address & 0xFFFFFC)); }
uint8_t& byte(uint8_t* rdram, uint32_t address) { return rdram[(address & 0xFFFFFF) ^ 3]; }
bool in_memory(uint32_t address) { return address >= 0x80000000u && address < 0x80800000u && (address & 3) == 0; }

void call(uint8_t* rdram, const recomp_context* from, recomp_func_t* func, uint32_t arg) {
    recomp_context ctx = *from;
    ctx.r4 = gpr(int32_t(arg));
    func(rdram, &ctx);
}

// What plays takes the new volume, too: its last one counts as another.
void again(uint8_t* rdram) {
    uint32_t sound = word(rdram, kSounds);
    for (int n = 0; n < 64 && in_memory(sound); n++, sound = word(rdram, sound)) {
        const uint32_t voice = word(rdram, sound + 0x28);
        if (in_memory(voice)) byte(rdram, voice + 0x33) = byte(rdram, voice + 0x32) ^ 1;
    }
}

bool options_open(uint8_t* rdram) {
    return word(rdram, kOptions + 4) == 0x3C01800D && word(rdram, kOptions + 8) == 0xAFA40018 && word(rdram, kOptions + 12) == 0xAC246BAC;
}

// The save file in use, 0 if there is none (yet).
uint32_t file_in_use(uint8_t* rdram) {
    const uint32_t file = word(rdram, kFile), at = kFiles + file * kFileSize;
    return file < 3 && word(rdram, at + kFileWorld) - 1 < 8 ? at : 0;
}

// A setting of the save file in use.
void put_in_file(uint8_t* rdram, recomp_context* ctx, uint32_t setting, uint32_t value) {
    const uint32_t file = word(rdram, kFile), at = file_in_use(rdram);
    if (at == 0 || g_file_checksum == nullptr || g_write_file == nullptr) return;
    byte(rdram, at + setting) = uint8_t(value);
    call(rdram, ctx, g_file_checksum, file);
    call(rdram, ctx, g_write_file, file);
}

void put_sound(uint8_t* rdram, recomp_context* ctx, Sound to) {
    const uint32_t mode = to == Sound::Stereo ? 1 : 0;
    word(rdram, kSoundMode) = mode;
    word(rdram, kThreadMode) = mode;
    if (options_open(rdram)) byte(rdram, kShown) = uint8_t(mode);
    put_in_file(rdram, ctx, kFileSound, mode);
}

}  // namespace

void halberd::game_audio::set_levels(float music, float effects) {
    g_music = std::clamp(music, 0.0f, 1.0f);
    g_effects = std::clamp(effects, 0.0f, 1.0f);
}
float halberd::game_audio::music_level() { return g_music; }

halberd::game_audio::Sound halberd::game_audio::sound() {
    const Sound asked = g_asked;
    return asked != Sound::Unknown ? asked : g_sound.load();
}
void halberd::game_audio::set_sound(Sound to) { g_asked = to; }
bool halberd::game_audio::mono() { return g_sound == Sound::Mono; }

int halberd::game_audio::hud_style() {
    const int asked = g_hud_asked;
    return asked >= 0 ? asked : g_hud.load();
}
void halberd::game_audio::set_hud_style(int to) { g_hud_asked = std::clamp(to, 0, int(kHudStyles) - 1); }

void halberd::game_audio::bind(recomp_func_t* effects_volume, recomp_func_t* file_checksum, recomp_func_t* write_file) {
    g_effects_volume = effects_volume, g_file_checksum = file_checksum, g_write_file = write_file;
}

void halberd::game_audio::frame(uint8_t* rdram, recomp_context* ctx) {
    if (const float level = g_effects; level != g_put && g_wanted >= 0 && g_effects_volume != nullptr) {
        call(rdram, ctx, g_effects_volume, uint32_t(g_wanted));  // (around_effects_volume() sees it too)
        again(rdram);
    }
    if (const Sound asked = g_asked.exchange(Sound::Unknown); asked != Sound::Unknown && !online::shared_game()) {
        put_sound(rdram, ctx, asked);
    }
    if (const int asked = g_hud_asked.exchange(-1); asked >= 0 && file_in_use(rdram) != 0 && !online::shared_game()) {
        word(rdram, kHudStyle) = uint32_t(asked);
        put_in_file(rdram, ctx, kFileHud, uint32_t(asked));
        japanese_hud_again();
    }
    g_hud = file_in_use(rdram) != 0 && word(rdram, kHudStyle) < kHudStyles ? int(word(rdram, kHudStyle)) : -1;
    // The game tells its audio thread only once the file select is left: until
    // then all is stereo, whatever the file says. Without a file, the thread knows.
    const uint32_t mode = word(rdram, kSoundMode), at = file_in_use(rdram);
    if (at != 0 && mode <= 1 && byte(rdram, at + kFileSound) == mode) word(rdram, kThreadMode) = mode;
    g_sound = (at != 0 ? mode : word(rdram, kThreadMode)) == 1 ? Sound::Stereo : Sound::Mono;
}

void halberd::game_audio::around_effects_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g_wanted = int(std::min(uint32_t(ctx->r4) & 0xFF, kFull));
    g_put = g_effects;
    ctx->r4 = gpr(std::lround(float(g_wanted) * g_put));
    original(rdram, ctx);
}
