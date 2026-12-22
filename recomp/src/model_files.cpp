// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's model files, read as the game loads them (func_800A9250) and
// draws them (renderLoadTextures, src/main/render.c). A model is one block:
//   +0x00  its layout: a display list (kinds 13, 15), pairs of a list number
//          and a display list (14, 16), or its parts, 0x2C bytes each up to
//          one of type 0x12 (17 to 1E), whose second word is a display list
//          (17, 19), such pairs (18, 1A), two lists (1B, 1D) or a number
//          with two lists (1C, 1E);
//   +0x04  its materials: for each part, a list of them (0x78 bytes each),
//          with the pictures and palettes an animation picks from. A display
//          list calls them at 0E000000, eight bytes a material;
//   +0x08  its kind;
//   +0x0C  the picture files its display lists load, chained through the
//          words that take their address.
// Addresses in it are in segment 4, the block itself.

#include "model_files.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "xxHash/xxh3.h"

#include "shared/rt64_f3d_defines.h"

#include "common/rt64_tmem_hasher.h"
#include "shared/rt64_color_combiner.h"
#include "shared/rt64_other_mode.h"

namespace halberd::models {

namespace {

using namespace halberd::rom_files;

constexpr uint32_t kEnd = 0x99999999;
constexpr uint32_t kPicture = 0x40000000;  // where the walk keeps the picture files: this, and their place in `pictures`

struct Material {
    uint8_t fmt = 0, siz = 0, fmt2 = 0, siz2 = 0;
    uint16_t stretch = 0, offset = 0, w0 = 0, h0 = 0, w1 = 0, h1 = 0, w2 = 0, h2 = 0, flags = 0;
    int32_t halve = 0;
    float at0[2] = {}, scale[2] = {}, more[2] = {}, at1[2] = {}, more1 = 0;
    std::vector<uint32_t> pictures, palettes;
};

float as_float(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

class Walk {
public:
    Walk(std::span<const uint8_t> rom, const Tables& files, const std::function<void(const Texture&)>& give) : rom_(rom), files_(files), give_(give) {
        rdp_.memory = [this](uint32_t a, uint32_t size, uint32_t& picture) { return memory(a, size, picture); };
    }

    bool open(uint32_t id) {
        const Range r = files_.file(rom_, id >> 16, kModels, id & 0xFFFF);
        if ((id >> 16) >= kBanks || !good(r, rom_.size()) || r.to - r.from < 0x20) return false;
        blob_.assign(rom_.begin() + r.from, rom_.begin() + r.to);
        // the pictures its display lists load
        if (const uint32_t refs = word(0xC) & 0xFFFFFF; refs != 0) {
            for (uint32_t at = refs; at + 4 <= blob_.size(); at += 4) {
                const uint32_t v = word(at);
                if (v == 0) break;
                const uint32_t command = v & 0xFFFFFF;
                put(command + 4, picture(word(command + 4)));
            }
        }
        materials_.clear();
        if (const uint32_t scroll = word(4) & 0xFFFFFF; scroll != 0) {
            for (uint32_t at = scroll; at + 4 <= blob_.size(); at += 4) {
                const uint32_t part = word(at);
                if (part == kEnd) break;
                materials_.emplace_back();
                if (part == 0) continue;
                for (uint32_t m = part & 0xFFFFFF; m + 4 <= blob_.size(); m += 4) {
                    const uint32_t v = word(m);
                    if (v == 0 || v == kEnd) break;
                    materials_.back().push_back(material(v & 0xFFFFFF));
                }
            }
        }
        return true;
    }

    void run(uint32_t cycles) {
        rdp_.reset();
        rdp_.mode_h = cycles;
        const uint32_t kind = word(8), layout = word(0) & 0xFFFFFF;
        const auto pairs = [&](uint32_t at, uint32_t lists, std::vector<uint32_t>& out) {
            for (; at + 4 <= blob_.size() && word(at) != 4; at += 4 + 4 * lists) {
                for (uint32_t k = 0; k < lists; k++) out.push_back(word(at + 4 + 4 * k));
            }
        };
        std::vector<uint32_t> lists;
        if (kind == 0x13 || kind == 0x15) lists.push_back(0x04000000 | layout);
        if (kind == 0x14 || kind == 0x16) pairs(layout, 1, lists);
        if (kind < 0x17) {
            part(0, lists);
            return;
        }
        uint32_t number = 0;
        for (uint32_t at = layout; at + 0x2C <= blob_.size() && word(at) != 0x12; at += 0x2C, number++) {
            const uint32_t v = word(at + 4);
            lists.clear();
            if (v != 0) {
                const uint32_t to = v & 0xFFFFFF;
                if (kind == 0x17 || kind == 0x19) lists.push_back(v);
                if (kind == 0x18 || kind == 0x1A) pairs(to, 1, lists);
                if (kind == 0x1B || kind == 0x1D) lists.push_back(word(to)), lists.push_back(word(to + 4));
                if (kind == 0x1C || kind == 0x1E) pairs(to, 2, lists);
            }
            part(number, lists);
        }
    }

private:
    uint32_t word(uint32_t at) const { return be32(blob_, at); }
    void put(uint32_t at, uint32_t v) {
        if (at + 4 > blob_.size()) return;
        for (int k = 0; k < 4; k++) blob_[at + k] = uint8_t(v >> (24 - 8 * k));
    }

    // Where the walk has picture file `id`.
    uint32_t picture(uint32_t id) {
        const auto [it, fresh] = places_.try_emplace(id, uint32_t(pictures_.size()));
        if (fresh) {
            const Range r = (id >> 16) < kBanks ? files_.file(rom_, id >> 16, kPictures, id & 0xFFFF) : Range{};
            const size_t at = pictures_.size();
            if (good(r, rom_.size())) pictures_.insert(pictures_.end(), rom_.begin() + r.from, rom_.begin() + r.to);
            pictures_.resize((pictures_.size() + 15) & ~size_t(15));
            owners_.push_back({uint32_t(at), id});
        }
        return kPicture + it->second;
    }

    const uint8_t* memory(uint32_t address, uint32_t size, uint32_t& picture) const {
        picture = ~0u;
        if (address >= kPicture && address < 0x80000000u) {
            const uint32_t at = address - kPicture;
            if (size_t(at) + size > pictures_.size()) return nullptr;
            for (const auto& [start, id] : owners_) {
                if (start <= at) picture = id;
            }
            return pictures_.data() + at;
        }
        const uint32_t at = address & 0xFFFFFF;
        if ((address >> 24) != 4 || size_t(at) + size > blob_.size()) return nullptr;
        picture = kOwn | at;
        return blob_.data() + at;
    }

    std::vector<uint32_t> picked(uint32_t list) {
        std::vector<uint32_t> out;
        if ((list & 0xFFFFFF) == 0) return out;
        for (uint32_t at = list & 0xFFFFFF; at + 4 <= blob_.size() && word(at) != kEnd; at += 4) out.push_back(word(at) == 0 ? 0 : picture(word(at)));
        return out;
    }

    Material material(uint32_t at) {
        Material m;
        if (at + 0x78 > blob_.size()) return m;
        const auto half = [&](uint32_t o) { return uint16_t(blob_[at + o] << 8 | blob_[at + o + 1]); };
        const auto real = [&](uint32_t o) { return as_float(word(at + o)); };
        m.fmt = blob_[at + 2], m.siz = blob_[at + 3];
        m.pictures = picked(word(at + 4));
        m.stretch = half(8), m.offset = half(0xA), m.w0 = half(0xC), m.h0 = half(0xE);
        m.halve = int32_t(word(at + 0x10));
        m.at0[0] = real(0x14), m.at0[1] = real(0x18), m.scale[0] = real(0x1C), m.scale[1] = real(0x20);
        m.more[0] = real(0x24), m.more[1] = real(0x28);
        m.palettes = picked(word(at + 0x2C));
        m.flags = half(0x30), m.fmt2 = blob_[at + 0x32], m.siz2 = blob_[at + 0x33];
        m.w2 = half(0x34), m.h2 = half(0x36), m.w1 = half(0x38), m.h1 = half(0x3A);
        m.at1[0] = real(0x3C), m.at1[1] = real(0x40), m.more1 = real(0x44);
        return m;
    }

    // A part of the model, once with each of its materials' pictures and
    // palettes (an animation picks them; those of its materials together).
    void part(uint32_t number, const std::vector<uint32_t>& lists) {
        if (lists.empty()) return;
        now_ = number < materials_.size() ? &materials_[number] : nullptr;
        size_t pictures = 1, palettes = 1;
        if (now_ != nullptr) {
            for (const Material& m : *now_) pictures = std::max(pictures, m.pictures.size()), palettes = std::max(palettes, m.palettes.size());
        }
        const Rdp before = rdp_;
        for (size_t palette = 0; palette < palettes; palette++) {
            for (size_t picture = 0; picture < pictures; picture++) {
                if (palette + picture > 0) rdp_ = before;
                picture_ = picture, palette_ = palette;
                for (const uint32_t list : lists) walk(list, 0);
            }
        }
    }

    // What the game's renderLoadTextures makes for material `m`.
    void load_material(const Material& m) {
        const auto one = [](const std::vector<uint32_t>& v, size_t i) { return v.empty() ? 0u : v[std::min(i, v.size() - 1)]; };
        const auto image = [&](uint32_t fmt, uint32_t siz, uint32_t address) { rdp_.command(0xFD000000 | fmt << 21 | siz << 19, address); };
        uint32_t flags = m.flags == 0 ? 0x80 | 0x20 | 0x1 : m.flags;
        float sx = m.scale[0], sy = m.scale[1], x0 = m.at0[0], y0 = m.at0[1], x1 = m.at1[0], y1 = m.at1[1];
        if (m.halve != 0) {
            sx *= 0.5f;
            x0 = ((x0 - m.more[0]) + 1.0f - m.more[1] * 0.5f) * 0.5f;
            x1 = ((x1 - m.more1) + 1.0f - m.more[1] * 0.5f) * 0.5f;
        }
        if (flags & 0x4) {
            image(0, 2, one(m.palettes, palette_));
            if (flags & 0x3) {
                rdp_.command(0xF5000000 | 0x100, 5 << 24);
                rdp_.command(0xF0000000, 5 << 24 | (m.siz == 1 ? 0xFF : 0xF) << 14);
            }
        }
        const uint32_t second = (flags & 0x10) ? one(m.pictures, picture_ + 1) : one(m.pictures, picture_);
        if (flags & 0x12) {
            image(m.fmt2, m.siz2 == 3 ? 3 : 2, second);
            if (flags & 0x11) {
                const uint32_t w = m.w2, h = m.h2;
                const uint32_t line = std::max(1u, m.siz2 == 0 ? w / 16 : m.siz2 == 1 ? w / 8 : m.siz2 == 2 ? w * 2 / 8 : w * 4 / 8);
                const uint32_t texels = m.siz2 == 0 ? ((w * h + 3) >> 2) - 1 : m.siz2 == 1 ? ((w * h + 1) >> 1) - 1 : w * h - 1;
                rdp_.command(0xF3000000, 6 << 24 | std::min(texels, 0x7FFu) << 12 | (line + 0x7FF) / line);
            }
        }
        if (flags & 0x11) image(m.fmt, m.siz, one(m.pictures, picture_));
        const auto size = [&](uint32_t tile, uint32_t w, uint32_t h, float x, float y) {
            const auto cut = [](float v) { return uint32_t(int32_t(std::clamp(v, -1e9f, 1e9f))); };
            const uint32_t left = std::fabs(sx) > 1.0f / 65535.0f ? cut((w * x + m.offset) / sx * 4.0f) : 0;
            const uint32_t top = std::fabs(sy) > 1.0f / 65535.0f ? cut((((1.0f - sy) - y) * h + m.offset) / sy * 4.0f) : 0;
            rdp_.command(0xF2000000 | (left & 0xFFF) << 12 | (top & 0xFFF),
                         tile << 24 | ((((w - 1) << 2) + left) & 0xFFF) << 12 | ((((h - 1) << 2) + top) & 0xFFF));
        };
        if (flags & 0x20) size(0, m.w0, m.h0, x0, y0);
        if (flags & 0x40) size(1, m.w1, m.h1, x1, y1);
        if (flags & 0x80) rdp_.texture = 0xD7000002;
    }

    void walk(uint32_t list, int depth) {
        if (depth > 16) return;
        if ((list >> 24) == 0xE) {
            const uint32_t which = (list & 0xFFFFFF) / 8;
            if (now_ != nullptr && which < now_->size()) load_material((*now_)[which]);
            return;
        }
        if ((list >> 24) != 4) return;
        for (uint32_t at = list & 0xFFFFFF; at + 8 <= blob_.size(); at += 8) {
            const uint32_t w0 = word(at), w1 = word(at + 4), op = w0 >> 24;
            if (rdp_.command(w0, w1)) continue;
            if (op == 0x05 || op == 0x06 || op == 0x07 || op == 0xE4 || op == 0xE5) rdp_.sampled(give_);
            else if (op == 0xDE) {
                walk(w1, depth + 1);
                if ((w0 >> 16) & 0xFF) return;
            } else if (op == 0xDF) {
                return;
            }
        }
    }

    std::span<const uint8_t> rom_;
    const Tables& files_;
    const std::function<void(const Texture&)>& give_;
    std::vector<uint8_t> blob_, pictures_;
    std::unordered_map<uint32_t, uint32_t> places_;
    std::vector<std::pair<uint32_t, uint32_t>> owners_;
    std::vector<std::vector<Material>> materials_;
    const std::vector<Material>* now_ = nullptr;
    size_t picture_ = 0, palette_ = 0;
    Rdp rdp_;
};

}  // namespace

void Rdp::reset() {
    tmem_.fill(0);
    loaded_.fill(~0u);
    std::fill(std::begin(tiles_), std::end(tiles_), RT64::LoadTile{});
    image_ = {};
    texture = 0;
    mode_h = mode_l = combine_h = combine_l = 0;
}

// (loadToTMEMCommon, rt64_rdp.cpp)
void Rdp::load(uint32_t start, uint32_t stride, uint32_t tmem_start, uint32_t tmem_stride, uint32_t words, uint32_t rows, bool rgba32, bool block,
               bool tlut, uint32_t dxt) {
    const uint32_t mask = rgba32 ? 2047 : 4095, step = rgba32 ? 4 : 8, from_step = tlut ? 2 : 8;
    uint32_t swap = 0, counter = 0;
    for (uint32_t row = 0; row < rows; row++) {
        uint32_t from = start + row * stride, to = (tmem_start + row * tmem_stride) & mask;
        for (uint32_t n = 0; n < words; n++) {
            uint32_t picture = ~0u;
            const uint8_t* const p = memory ? memory(from, tlut ? 2 : 8, picture) : nullptr;
            for (uint32_t i = 0; i < 8; i++) {
                const uint8_t v = p == nullptr ? 0 : p[tlut ? i & 1 : i];
                if (rgba32) tmem_[(((to + (i & 1) + (i >> 2) * 2) ^ swap) | ((i & 2) ? 2048 : 0)) & 4095] = v;
                else tmem_[((to + i) ^ swap) & 4095] = v;
            }
            loaded_[to >> 3] = picture;
            if (block) {
                counter += dxt;
                while (dxt != 0 && counter >= 0x800) {
                    to = (to + tmem_stride) & mask;
                    counter -= 0x800;
                    swap ^= 4;
                }
            }
            from += from_step;
            to = (to + step) & mask;
        }
        swap ^= 4;
    }
}

bool Rdp::command(uint32_t w0, uint32_t w1) {
    const uint32_t op = w0 >> 24, number = (w1 >> 24) & 7;
    RT64::LoadTile& t = tiles_[number];
    const auto area = [&] {
        t.uls = (w0 >> 12) & 0xFFF, t.ult = w0 & 0xFFF, t.lrs = (w1 >> 12) & 0xFFF, t.lrt = w1 & 0xFFF;
    };
    const uint32_t row = uint32_t(image_.width) << image_.siz >> 1;
    const bool rgba32 = t.siz == 3 && t.fmt == 0;
    switch (op) {
    case 0xD7:
        texture = w0;
        return true;
    case 0xE2:
    case 0xE3: {
        const uint32_t length = (w0 & 0xFF) + 1, shift = 32 - ((w0 >> 8) & 0xFF) - length;
        const uint32_t mask = uint32_t(((uint64_t(1) << length) - 1) << (shift & 31));
        uint32_t& mode = op == 0xE3 ? mode_h : mode_l;
        mode = (mode & ~mask) | (w1 & mask);
        return true;
    }
    case 0xEF:
        mode_h = w0 & 0xFFFFFF, mode_l = w1;
        return true;
    case 0xFC:
        combine_h = w0, combine_l = w1;
        return true;
    case 0xFD:
        image_.address = w1, image_.fmt = (w0 >> 21) & 7, image_.siz = (w0 >> 19) & 3, image_.width = uint16_t((w0 & 0xFFF) + 1);
        return true;
    case 0xF5:
        t.fmt = (w0 >> 21) & 7, t.siz = (w0 >> 19) & 3, t.line = (w0 >> 9) & 0x1FF, t.tmem = w0 & 0x1FF;
        t.palette = (w1 >> 20) & 15, t.cmt = (w1 >> 18) & 3, t.cms = (w1 >> 8) & 3;
        t.maskt = (w1 >> 14) & 15, t.masks = (w1 >> 4) & 15, t.shiftt = (w1 >> 10) & 15, t.shifts = w1 & 15;
        return true;
    case 0xF2:
        area();
        return true;
    case 0xF3: {
        area();
        if (t.uls > t.lrs || t.lrs >= 0x800) return true;
        load(image_.address + (uint32_t(t.uls) << image_.siz >> 1) + row * t.ult, row, t.tmem << 3, t.line << 3, (uint32_t(t.lrs - t.uls) >> (4 - t.siz)) + 1, 1,
             rgba32, true, false, t.lrt);
        return true;
    }
    case 0xF4: {
        area();
        if (t.uls > t.lrs) return true;
        const uint32_t wide = (t.lrs >> 2) - (t.uls >> 2);
        load(image_.address + (uint32_t(t.uls >> 2) << image_.siz >> 1) + row * (t.ult >> 2), row, t.tmem << 3, t.line << 3, (wide >> (4 - t.siz)) + 1,
             1 + (t.lrt >> 2) - (t.ult >> 2), rgba32, false, false, 0);
        return true;
    }
    case 0xF0: {
        area();
        load(image_.address + (uint32_t(t.uls >> 2) << image_.siz >> 1) + row * (t.ult >> 2), row, t.tmem << 3, t.line << 5,
             (t.lrs >> 2) - (t.uls >> 2) + 1, 1 + (t.lrt >> 2) - (t.ult >> 2), rgba32, false, true, 0);
        return true;
    }
    default:
        return op >= 0xE6 && op <= 0xFF;
    }
}

// (State::flush, rt64_state.cpp)
void Rdp::sampled(const std::function<void(const Texture&)>& give) const {
    interop::OtherMode mode{};
    mode.H = mode_h, mode.L = mode_l;
    interop::ColorCombiner combine{};
    combine.L = combine_h, combine.H = combine_l;  // (RT64 has the first word as its lower)
    uint32_t count = combine.usesTexture(mode, 1, false) ? 2 : combine.usesTexture(mode, 0, false) ? 1 : 0;
    if (mode.textLOD() == G_TL_LOD) count = ((texture >> 11) & 7) + 1;
    for (uint32_t k = 0; k < count; k++) {
        const RT64::LoadTile& t = tiles_[(((texture >> 8) & 7) + k) & 7];
        if (t.line == 0) continue;
        const auto along = [](uint32_t mask, uint32_t clamp, uint16_t from, uint16_t to) {
            const int32_t tile = mask == 0 || (clamp & 2) ? std::max((to - from + 4) / 4, 1) : 0xFFFF;
            return uint16_t(std::min(tile, mask > 0 ? 1 << mask : 0xFFFF));
        };
        Texture x;
        x.tile = t;
        x.width = along(t.masks, t.cms, t.uls, t.lrs), x.height = along(t.maskt, t.cmt, t.ult, t.lrt);
        x.tlut = mode.textLUT();
        if (RT64::TMEMHasher::requiresRawTMEM(t, x.width, x.height, x.tlut)) continue;  // (sampled from texture memory itself: no name)
        x.hash = RT64::TMEMHasher::hash(tmem_.data(), t, x.width, x.height, x.tlut, RT64::TMEMHasher::CurrentHashVersion);
        x.from = loaded_[t.tmem & 511];
        if (x.tlut != 0 && t.fmt == 2) x.palette = loaded_[256 + (t.siz == 0 ? t.palette * 16 : 0)];
        x.tmem = tmem_.data();
        give(x);
    }
}

void textures(std::span<const uint8_t> rom, const Tables& files, uint32_t id, const std::function<void(const Texture&)>& give) {
    Walk walk(rom, files, give);
    if (!walk.open(id)) return;
    // (what draws it sets one cycle or two: some do either)
    for (const uint32_t cycles : {G_CYC_2CYCLE, G_CYC_1CYCLE}) walk.run(cycles);
}

// A bank of particle pictures: how many, where each is; each: how many frames,
// format, size, width, height, (halves) palettes and flags, where the frames
// are and, in palette formats, the palettes after them.
void particles(std::span<const uint8_t> rom, const Tables& files, uint32_t id, const std::function<void(const Texture&)>& give) {
    const Range r = files.file(rom, id >> 16, kOthers, id & 0xFFFF);
    if (!good(r, rom.size())) return;
    const std::span<const uint8_t> file = rom.subspan(r.from, r.to - r.from);
    struct One {
        uint32_t frames, fmt, siz, width, height, palettes, at;
    };
    std::vector<One> all;
    const uint32_t count = be32(file, 0);
    if (count == 0 || count > 400 || 4 + 4 * size_t(count) > file.size()) return;
    for (uint32_t k = 0; k < count; k++) {
        const uint32_t at = be32(file, 4 + 4 * k);
        const One o = {be32(file, at), be32(file, at + 4), be32(file, at + 8), be32(file, at + 12), be32(file, at + 16), be32(file, at + 20) >> 16, at + 24};
        if ((at & 3) != 0 || size_t(at) + 24 > file.size() || o.frames == 0 || o.frames > 200 || o.fmt > 4 || o.siz > 3 || o.width == 0 || o.width > 256 ||
            o.height == 0 || o.height > 256 || size_t(o.at) + 4 * o.frames > file.size()) {
            return;  // (not such a bank)
        }
        for (uint32_t f = 0; f < o.frames; f++) {
            if (be32(file, o.at + 4 * f) >= file.size()) return;
        }
        all.push_back(o);
    }
    Rdp rdp;
    rdp.memory = [&](uint32_t a, uint32_t size, uint32_t& picture) {
        picture = kOwn | a;
        return size_t(a) + size <= file.size() ? file.data() + a : nullptr;
    };
    for (const One& o : all) {
        const bool colors = o.fmt == 2;
        const uint32_t line = std::max(1u, (o.width << o.siz >> 1) / 8), words = (o.width * o.height << o.siz >> 1) / 8;
        const uint32_t load = o.siz == 0 ? 2 : std::max(o.siz, 2u), texels = o.siz == 3 ? o.width * o.height : words * 4;
        if (texels == 0 || texels > 2048) continue;
        for (uint32_t f = 0; f < o.frames; f++) {
            rdp.reset();
            rdp.combine_h = 0x127E24, rdp.combine_l = 0xFFFFF9FC;  // (the texture)
            rdp.mode_h = G_CYC_2CYCLE | (colors ? G_TT_RGBA16 : 0);
            if (colors) {
                const uint32_t shared = o.at + 4 * o.frames;
                const uint32_t palette = o.palettes != 0 ? shared : shared + 4 * f;
                if (size_t(palette) + 4 > file.size()) continue;
                rdp.command(0xFD100000, be32(file, palette));
                rdp.command(0xF5000100, 5 << 24);
                rdp.command(0xF0000000, 5 << 24 | (o.siz == 1 ? 0xFF : 0xF) << 14);
            }
            const uint32_t step = o.siz == 3 ? line * 2 : line;
            rdp.command(0xFD000000 | o.fmt << 21 | load << 19, be32(file, o.at + 4 * f));
            rdp.command(0xF5000000 | o.fmt << 21 | load << 19, 7 << 24);
            rdp.command(0xF3000000, 7 << 24 | (texels - 1) << 12 | (step + 0x7FF) / step);
            rdp.command(0xF5000000 | o.fmt << 21 | o.siz << 19 | line << 9, 2 << 18 | 2 << 8);
            rdp.command(0xF2000000, ((o.width - 1) << 2) << 12 | (o.height - 1) << 2);
            rdp.sampled(give);
        }
    }
}

bool picture(std::span<const uint8_t> file, Picture& out) {
    if (file.size() < 0x18) return false;
    Picture p;
    p.fmt = file[0], p.siz = file[1];
    p.width = uint16_t(file[4] << 8 | file[5]), p.height = uint16_t(file[6] << 8 | file[7]);
    p.texels = be32(file, 8), p.palette = be32(file, 12);
    const size_t bytes = size_t(p.row()) * p.height;
    if (p.fmt > 4 || p.siz > 3 || p.width == 0 || p.width > 1024 || p.height == 0 || p.height > 2048 || p.texels < 0x10 || p.texels >= file.size() ||
        p.texels + bytes > file.size() + 64) {
        return false;
    }
    if (p.fmt != 2 || p.palette >= file.size()) p.palette = 0;
    out = p;
    return true;
}

std::vector<uint32_t> pixels(std::span<const uint8_t> file, const Picture& p) {
    std::vector<uint32_t> out(size_t(p.width) * p.height);
    const auto byte = [&](size_t at) { return at < file.size() ? uint32_t(file[at]) : 0u; };
    const auto rgba = [](uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; };
    const auto rgba16 = [&](uint32_t c) {
        const auto five = [](uint32_t v) { return v << 3 | v >> 2; };
        return rgba(five(c >> 11 & 31), five(c >> 6 & 31), five(c >> 1 & 31), c & 1 ? 255 : 0);
    };
    const size_t row = p.row();
    for (uint32_t y = 0; y < p.height; y++) {
        for (uint32_t x = 0; x < p.width; x++) {
            const size_t at = p.texels + y * row + ((size_t(x) << p.siz) >> 1);
            uint32_t v = byte(at);
            if (p.siz == 0) v = x & 1 ? v & 15 : v >> 4;
            if (p.siz == 2) v = v << 8 | byte(at + 1);
            uint32_t& c = out[size_t(y) * p.width + x];
            if (p.siz == 3) c = rgba(v, byte(at + 1), byte(at + 2), byte(at + 3));
            else if (p.fmt == 2) c = rgba16(byte(p.palette + 2 * v) << 8 | byte(p.palette + 2 * v + 1));
            else if (p.fmt == 0) c = rgba16(v);
            else if (p.fmt == 3) {
                const uint32_t i = p.siz == 0 ? (v >> 1) * 255 / 7 : p.siz == 1 ? (v >> 4) * 17 : v >> 8;
                c = rgba(i, i, i, p.siz == 0 ? (v & 1) * 255 : p.siz == 1 ? (v & 15) * 17 : v & 255);
            } else {
                const uint32_t i = p.siz == 0 ? v * 17 : v;
                c = rgba(i, i, i, i);
            }
        }
    }
    return out;
}

}  // namespace halberd::models
