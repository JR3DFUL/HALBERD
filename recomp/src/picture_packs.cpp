// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Whole pictures in asset packs: pictures/<anything>/<file number>.png, as
// Dump Assets names them. The game draws such a picture in pieces
// that fit the console's 4 KB of texture memory, cut where the screen and
// its scrolling have them, and RT64 replaces textures one by one, by a hash of
// the piece. So the display lists are followed first (find_pieces): for every
// piece of a picture that a pack has, RT64 is told of a replacement by that
// hash, in the pack's own file system (Pieces, laid over RT64's), which cuts
// it out of the pack's picture when RT64 asks for it. RT64 is unmodified.

#include "picture_packs.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "common/rt64_tmem_decoder.h"
#include "hle/rt64_application.h"
#include "stb/stb_image.h"

#include "librecomp/game.hpp"

#include "halberd.hpp"
#include "model_files.hpp"
#include "rom_files.hpp"

namespace {

using namespace halberd::rom_files;

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;  // RGBA
};

// A picture the game copied into another one.
struct Copy {
    uint32_t picture = 0;
    uint16_t x = 0, y = 0, columns = 0, rows = 0;
};

// A piece of a picture: `columns` from `left`, and which row of the picture
// each of its rows is.
struct Piece {
    uint32_t picture = 0;
    uint16_t width = 0, height = 0;    // the whole picture's, in the game
    uint16_t left = 0, columns = 0;
    std::vector<uint16_t> rows;
    std::vector<Copy> copies;          // in it (the HUD's)
    std::vector<uint32_t> pixels;      // the game's own
    std::vector<bool> changed;         // which of those are not the picture's
};

struct Pack {
    uint32_t index = 0;                             // of its file system in RT64
    std::unordered_map<uint32_t, std::string> has;  // file number: its file in the pack
    bool hud = false;                               // some are the HUD's
};

std::mutex g_mutex;                // all below, but g_now
std::vector<Pack> g_packs;         // the last one wins, as in RT64
std::vector<Piece> g_pieces;       // by the number in their name
std::unordered_set<uint64_t> g_known;
bool g_any = false;

// The picture files, and where the game has read them to.
struct File {
    uint32_t id = 0;
    Range at;
    halberd::models::Picture picture;
};
struct Read {
    const File* file;
    uint32_t at, end;  // its texels, in the console's memory
};
std::mutex g_read_mutex;
std::vector<Read> g_read;

// The pictures now in memory that a pack has (the display-list thread's).
struct Loaded {
    uint32_t id, at, end;
    uint32_t rom;  // its texels, there
    halberd::models::Picture picture;
};
std::vector<Loaded> g_now;

constexpr const char* kPiece = "piece/";

// A pack's files and, by kPiece's names, the pieces.
class Pieces final : public RT64::FileSystem {
public:
    Pieces(std::unique_ptr<RT64::FileSystem> pack, uint32_t index) : pack_(std::move(pack)), index_(index) {}

    Iterator begin() const override { return pack_->begin(); }
    Iterator end() const override { return pack_->end(); }
    bool exists(const std::string& path) const override { return path.starts_with(kPiece) || pack_->exists(path); }
    std::string makeCanonical(const std::string& path) const override { return path.starts_with(kPiece) ? path : pack_->makeCanonical(path); }
    size_t getSize(const std::string& path) const override {
        if (!path.starts_with(kPiece)) return pack_->getSize(path);
        const View view = find(path);
        return view.width == 0 ? 0 : kHeader + size_t(view.width) * view.height * 4;
    }
    bool load(const std::string& path, uint8_t* data, size_t most) const override {
        if (!path.starts_with(kPiece)) return pack_->load(path, data, most);
        const View view = find(path);
        if (view.width == 0 || most < kHeader + size_t(view.width) * view.height * 4) return false;
        header(data, uint32_t(view.width), uint32_t(view.height));
        // Of the picture's pixels, the nearest to each of the piece's own.
        const Piece& piece = view.piece;
        uint8_t* to = data + kHeader;
        for (int y = 0; y < view.height; y++) {
            const float at = (float(y) + 0.5f) * float(piece.rows.size()) / float(view.height);
            const size_t row = std::min(size_t(at), piece.rows.size() - 1);
            const float down = float(piece.rows[row]) + at - float(row);
            for (int x = 0; x < view.width; x++, to += 4) {
                const float in = (float(x) + 0.5f) * float(piece.columns) / float(view.width);
                const float over = std::fmod(float(piece.left) + in, float(piece.width));
                const Image* from = view.whole.get();
                float u = over / float(piece.width), v = down / float(piece.height);
                const size_t texel = row * piece.columns + std::min(size_t(in), size_t(piece.columns) - 1);
                if (!piece.changed.empty() && piece.changed[texel]) from = nullptr;
                for (size_t c = 0; c < piece.copies.size(); c++) {
                    const Copy& copy = piece.copies[c];
                    const float cx = over - float(copy.x), cy = down - float(copy.y);
                    if (view.copies[c] == nullptr || cx < 0.0f || cy < 0.0f || cx >= float(copy.columns) || cy >= float(copy.rows)) continue;
                    from = view.copies[c].get(), u = cx / float(copy.columns), v = cy / float(copy.rows);
                }
                if (from == nullptr) {
                    std::memcpy(to, &piece.pixels[texel], 4);
                    continue;
                }
                const int from_x = std::clamp(int(u * float(from->width)), 0, from->width - 1);
                const int from_y = std::clamp(int(v * float(from->height)), 0, from->height - 1);
                std::memcpy(to, &from->pixels[(size_t(from_y) * from->width + from_x) * 4], 4);
            }
        }
        return true;
    }
    using FileSystem::load;

private:
    static constexpr size_t kHeader = 4 + 124;

    static void header(uint8_t* data, uint32_t width, uint32_t height) {  // of a plain RGBA .dds
        uint32_t words[32] = {};
        words[0] = 0x20534444, words[1] = 124, words[2] = 0x100F, words[3] = height, words[4] = width, words[5] = width * 4, words[7] = 1;
        words[19] = 32, words[20] = 0x41, words[22] = 32;
        words[23] = 0x000000FF, words[24] = 0x0000FF00, words[25] = 0x00FF0000, words[26] = 0xFF000000;
        words[27] = 0x1000;
        std::memcpy(data, words, kHeader);
    }

    // A piece, the pack's pictures for it, and its size with them.
    struct View {
        Piece piece;
        std::shared_ptr<const Image> whole;
        std::vector<std::shared_ptr<const Image>> copies;
        int width = 0, height = 0;
    };
    View find(const std::string& path) const {
        View view;
        std::string whole;
        std::vector<std::string> copies;
        {
            std::lock_guard lock(g_mutex);
            const size_t number = std::strtoul(path.c_str() + std::strlen(kPiece), nullptr, 10);
            if (number >= g_pieces.size()) return view;
            view.piece = g_pieces[number];
            copies.resize(view.piece.copies.size());
            for (const Pack& p : g_packs) {
                if (p.index != index_) continue;
                if (const auto it = p.has.find(view.piece.picture); it != p.has.end()) whole = it->second;
                for (size_t c = 0; c < copies.size(); c++) {
                    if (const auto it = p.has.find(view.piece.copies[c].picture); it != p.has.end()) copies[c] = it->second;
                }
            }
        }
        const Piece& piece = view.piece;
        if (piece.rows.empty() || piece.columns == 0) return view;
        float over = 0.0f, down = 0.0f;  // how much larger than the game's
        if (!whole.empty()) view.whole = open(whole);
        if (view.whole != nullptr) over = float(view.whole->width) / float(piece.width), down = float(view.whole->height) / float(piece.height);
        for (size_t c = 0; c < copies.size(); c++) {
            view.copies.push_back(copies[c].empty() ? nullptr : open(copies[c]));
            if (const Image* i = view.copies.back().get(); i != nullptr) {
                over = std::max(over, float(i->width) / float(piece.copies[c].columns));
                down = std::max(down, float(i->height) / float(piece.copies[c].rows));
            }
        }
        if (over == 0.0f || (view.whole == nullptr && piece.pixels.empty())) return view;
        view.width = std::max(1, int(std::lround(float(piece.columns) * over)));
        view.height = std::max(1, int(std::lround(float(piece.rows.size()) * down)));
        return view;
    }

    // The pack's picture; the last few are kept.
    std::shared_ptr<const Image> open(const std::string& file) const {
        std::lock_guard lock(images_mutex_);
        for (auto it = images_.begin(); it != images_.end(); ++it) {
            if (it->first != file) continue;
            std::rotate(images_.begin(), it, it + 1);
            return images_.front().second;
        }
        std::vector<uint8_t> bytes;
        std::shared_ptr<Image> image;
        if (pack_->load(file, bytes)) {
            int width = 0, height = 0, channels = 0;
            if (stbi_uc* pixels = stbi_load_from_memory(bytes.data(), int(bytes.size()), &width, &height, &channels, 4); pixels != nullptr) {
                image = std::make_shared<Image>(Image{width, height, std::vector<uint8_t>(pixels, pixels + size_t(width) * height * 4)});
                stbi_image_free(pixels);
            }
        }
        if (image == nullptr) fprintf(stderr, "[halberd] assets: %s could not be read\n", file.c_str());
        images_.insert(images_.begin(), {file, image});
        if (images_.size() > 24) images_.pop_back();
        return image;
    }

    std::unique_ptr<RT64::FileSystem> pack_;
    uint32_t index_;
    mutable std::mutex images_mutex_;
    mutable std::vector<std::pair<std::string, std::shared_ptr<const Image>>> images_;
};

uint32_t word(const uint8_t* rdram, uint32_t address) {
    uint32_t v;
    std::memcpy(&v, rdram + (address & 0xFFFFFC), 4);
    return v;
}

// "pictures/HUD/50001.png": 0x50001.
bool numbered(const std::string& path, uint32_t& id) {
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos || path.find("pictures/") == std::string::npos) return false;
    const std::string name = path.substr(slash + 1);
    const size_t dot = name.find('.');
    if (dot == 0 || dot == std::string::npos || dot > 5 || name.size() != dot + 4) return false;
    std::string end = name.substr(dot + 1);
    std::transform(end.begin(), end.end(), end.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (end != "png" || !std::all_of(name.begin(), name.begin() + long(dot), [](unsigned char c) { return std::isxdigit(c) != 0; })) return false;
    id = uint32_t(std::strtoul(name.c_str(), nullptr, 16));
    return (id >> 16) < kBanks;
}

// The game's pictures, as they are in the ROM.
const std::vector<File>& picture_files() {
    static const std::vector<File> files = [] {
        std::vector<File> out;
        const std::span<const uint8_t> data = recomp::get_rom();
        Tables tables;
        if (!tables.read(data, kUsaTableRom, kTable)) return out;
        for (uint32_t bank = 0; bank < kBanks; bank++) {
            for (uint32_t i = 0; i < tables.count(bank, kPictures); i++) {
                const Range r = tables.file(data, bank, kPictures, i);
                File f{bank << 16 | i, r, {}};
                if (good(r, data.size()) && halberd::models::picture(data.subspan(r.from, r.to - r.from), f.picture)) out.push_back(f);
            }
        }
        std::sort(out.begin(), out.end(), [](const File& x, const File& y) { return x.at.from < y.at.from; });
        return out;
    }();
    return files;
}

// The HUD is one picture that the game copies others into: the lives' digits,
// the health, the stars or a boss's health, and the ability's name in two
// halves (draw_lives_digit, draw_hp_segment, func_800BD208, draw_star_segments, func_800BD460).
struct Slots {
    uint16_t x, y, columns, rows, count, step;
};
constexpr uint32_t kHud = 5;
constexpr Slots kSlots[] = {
    {34, 8, 18, 30, 2, 18}, {90, 4, 20, 26, 6, 20}, {90, 31, 4, 11, 30, 4}, {228, 7, 24, 32, 2, 36},
};

// Which of the HUD's pictures are in `at`'s slots that these rows touch.
void find_copies(const uint8_t* rdram, uint32_t at, uint32_t row, const std::vector<uint16_t>& rows, std::vector<Copy>& out) {
    const std::span<const uint8_t> rom = recomp::get_rom();
    const auto [first, last] = std::minmax_element(rows.begin(), rows.end());
    for (const Slots& s : kSlots) {
        if (*last < s.y || *first >= s.y + s.rows) continue;
        for (uint16_t i = 0; i < s.count; i++) {
            const uint32_t x = s.x + i * s.step;
            for (const File& f : picture_files()) {
                const halberd::models::Picture& p = f.picture;
                if (f.id >> 16 != kHud || p.siz != 2 || p.width != s.columns || p.height != s.rows) continue;
                const auto same = [&] {
                    for (uint32_t y = 0; y < s.rows; y++) {
                        const uint32_t there = at + (s.y + y) * row + x * 2, here = f.at.from + p.texels + y * p.row();
                        for (uint32_t b = 0; b < s.columns * 2u; b++) {
                            if (rdram[((there + b) & 0xFFFFFF) ^ 3] != rom[here + b]) return false;
                        }
                    }
                    return true;
                };
                if (!same()) continue;
                out.push_back({f.id, uint16_t(x), s.y, s.columns, s.rows});
                break;
            }
        }
    }
}

}  // namespace

void halberd::pictures::clear() {
    std::lock_guard lock(g_mutex);
    g_packs.clear();
    g_pieces.clear();
    g_known.clear();
    g_any = false;
}

uint32_t halberd::pictures::add_pack(RT64::ReplacementMap& map, uint32_t index, const std::vector<std::string>& files) {
    Pack pack;
    pack.index = index;
    for (const std::string& file : files) {
        uint32_t id = 0;
        if (numbered(RT64::FileSystem::toForwardSlashes(file), id)) pack.has.emplace(id, file), pack.hud = pack.hud || id >> 16 == kHud;
    }
    const uint32_t count = uint32_t(pack.has.size());
    if (count == 0) return 0;
    map.fileSystems[index] = std::make_unique<Pieces>(std::move(map.fileSystems[index]), index);
    const uint32_t version = RT64::ReplacementConfiguration().hashVersion;
    map.fileSystemHashVersions[index] = version;
    auto& versions = map.resolvedHashVersions;
    if (std::find(versions.begin(), versions.end(), version) == versions.end()) versions.push_back(version);
    std::lock_guard lock(g_mutex);
    g_packs.push_back(std::move(pack));
    g_any = true;
    return count;
}

// The game reads `size` bytes at `rom` into `address` (dma_read): of a
// picture, noted. Where something else is read to, no picture is any more.
void halberd::pictures::read_from_rom(uint32_t rom, uint32_t address, uint32_t size) {
    const std::vector<File>& files = picture_files();
    address &= 0xFFFFFF;
    std::lock_guard lock(g_read_mutex);
    std::erase_if(g_read, [&](const Read& r) { return address < r.end && address + size > r.at; });
    auto f = std::upper_bound(files.begin(), files.end(), rom, [](uint32_t at, const File& x) { return at < x.at.from; });
    if (f == files.begin()) return;
    --f;
    if (rom >= f->at.to || size < f->picture.row()) return;
    const uint32_t start = address - (rom - f->at.from) + f->picture.texels;  // of the texels
    g_read.push_back({&*f, start, start + f->picture.row() * f->picture.height});
}

void halberd::pictures::find_pictures(const uint8_t* rdram) {
    g_now.clear();
    std::lock_guard lock(g_mutex);
    if (!g_any) return;
    const std::span<const uint8_t> rom = recomp::get_rom();
    std::lock_guard read_lock(g_read_mutex);
    for (const Read& r : g_read) {
        const uint32_t id = r.file->id;
        const bool hud = id >> 16 == kHud && r.file->picture.siz == 2 && r.file->picture.width == 320;
        if (std::none_of(g_packs.begin(), g_packs.end(), [&](const Pack& p) { return p.has.count(id) != 0 || (hud && p.hud); })) continue;
        // Still there: most of a few of its words are the ROM's.
        const uint32_t words = (r.end - r.at) / 4;
        int same = 0;
        for (uint32_t k = 0; k < 8; k++) {
            const uint32_t at = words * k / 8 * 4;
            same += word(rdram, r.at + at) == be32(rom, r.file->at.from + r.file->picture.texels + at);
        }
        if (same >= 5) g_now.push_back({id, r.at, r.end, r.file->at.from + r.file->picture.texels, r.file->picture});
    }
}

uint32_t halberd::pictures::replaced(uint32_t address) {
    address &= 0xFFFFFF;
    const auto l = std::find_if(g_now.begin(), g_now.end(), [&](const Loaded& p) { return address >= p.at && address < p.end; });
    return l == g_now.end() ? kNone : l->id;
}

void halberd::pictures::find_pieces(RT64::Application* app, uint8_t* rdram, uint32_t list, uint32_t ucode_data) {
    if (g_now.empty()) return;
    struct New {
        uint64_t hash;
        Piece piece;
    };
    std::vector<New> found;
    const std::span<const uint8_t> rom = recomp::get_rom();
    halberd::models::Rdp rdp;
    std::array<uint8_t, 8> eight;
    rdp.memory = [&](uint32_t a, uint32_t size, uint32_t& from) -> const uint8_t* {
        from = a;
        for (uint32_t k = 0; k < size; k++) eight[k] = rdram[((a + k) & 0xFFFFFF) ^ 3];
        return eight.data();
    };
    const auto sampled = [&](const halberd::models::Texture& x) {
        const auto l = std::find_if(g_now.begin(), g_now.end(), [&](const Loaded& p) { return x.from >= p.at && x.from < p.end; });
        if (l == g_now.end() || x.tile.siz != l->picture.siz) return;
        {
            std::lock_guard lock(g_mutex);
            if (!g_known.insert(x.hash).second) return;
        }
        const uint32_t row = l->picture.row();
        New n;
        n.hash = x.hash;
        n.piece = {l->id, l->picture.width, l->picture.height, uint16_t((((x.from - l->at) % row) << 1) >> l->picture.siz), x.width, {}};
        for (uint32_t y = 0; y < x.height; y++) {
            const uint32_t from = rdp.source(x.tile.tmem + y * x.tile.line);
            const uint32_t before = n.piece.rows.empty() ? 0u : n.piece.rows.back() + 1u;
            n.piece.rows.push_back(uint16_t(std::min<uint32_t>(from >= l->at && from < l->end ? (from - l->at) / row : before, l->picture.height - 1u)));
        }
        // What the game has changed in it since it was read.
        const uint32_t bytes = std::max(1u, (1u << x.tile.siz) >> 1);
        const bool hud = l->id >> 16 == kHud && l->picture.siz == 2 && l->picture.width == 320;
        for (uint32_t y = 0, i = 0; y < x.height; y++) {
            for (uint32_t c = 0; c < x.width; c++, i++) {
                const uint32_t in = n.piece.rows[y] * row + (((n.piece.left + c) % l->picture.width) << x.tile.siz >> 1);
                bool same = true;
                for (uint32_t b = 0; b < bytes; b++) same = same && rdram[((l->at + in + b) & 0xFFFFFF) ^ 3] == rom[l->rom + in + b];
                if (same && n.piece.changed.empty() && !hud) continue;
                if (n.piece.changed.empty()) n.piece.changed.resize(size_t(x.width) * x.height);
                n.piece.changed[i] = !same;
            }
        }
        if (!n.piece.changed.empty()) RT64::TMEMDecoder::decodeToRGBA32(x.tmem, x.tile, x.width, x.height, x.tlut, n.piece.pixels);
        if (hud) find_copies(rdram, l->at, row, n.piece.rows, n.piece.copies);
        found.push_back(std::move(n));
    };

    uint32_t seg[16] = {}, stack[32], half1 = 0;
    int depth = 0;
    uint32_t pc = list & 0xFFFFF8;
    bool s2dex = halberd::ucode_is_s2dex(rdram, ucode_data);
    const auto resolve = [&](uint32_t a) { return (seg[(a >> 24) & 0xF] + (a & 0xFFFFFF)) & 0xFFFFFF; };
    for (int n = 0; n < (1 << 20) && pc < 0x1000000; n++) {
        const uint32_t w0 = word(rdram, pc), w1 = word(rdram, pc + 4), op = w0 >> 24;
        pc += 8 + ex_command_data(w0);
        if (op == 0xDB && ((w0 >> 16) & 0xFF) == 6) seg[((w0 & 0xFFFF) >> 2) & 15] = w1 & 0xFFFFFF;
        else if (op == 0xDE) {
            const uint32_t to = resolve(w1) & 0xFFFFF8;
            if (((w0 >> 16) & 0xFF) == 0) {
                if (depth == 32) break;
                stack[depth++] = pc;
            }
            pc = to;
        } else if (op == 0xDF) {
            if (depth == 0) break;
            pc = stack[--depth];
        } else if (op == 0xE1) half1 = w1;
        else if (op == 0xDD) s2dex = halberd::ucode_is_s2dex(rdram, half1);
        else if (op == 0xFD) rdp.command(w0, resolve(w1));
        else if (op == 0xE4 || op == 0xE5 || (!s2dex && op >= 0x05 && op <= 0x07)) rdp.sampled(sampled);
        else if (op == 0x05 && s2dex) {
            // G_OBJ_LOADTXTR, of a palette: what it loads as RDP commands
            const uint32_t at = resolve(w1);
            if (word(rdram, at) == 0x30) {
                const uint32_t first = word(rdram, at + 8) >> 16, count = word(rdram, at + 8) & 0xFFFF;
                rdp.command(0xFD100000, resolve(word(rdram, at + 4)));
                rdp.command(0xF5000000 | (first & 0x1FF), 7 << 24);
                rdp.command(0xF0000000, 7 << 24 | (count & 0x3FF) << 14);
            }
        } else if (op != 0xD7 || !s2dex) {
            rdp.command(w0, w1);
        }
    }
    if (found.empty()) return;
    RT64::TextureCache& cache = *app->textureCache;
    cache.waitForGPUUploads();  // (its thread looks replacements up without a lock; what it uploads next comes from this one)
    std::unique_lock map_lock(cache.textureMapMutex);
    std::lock_guard lock(g_mutex);
    RT64::ReplacementMap& map = cache.textureMap.replacementMap;
    for (New& n : found) {
        const std::string name = kPiece + std::to_string(g_pieces.size());
        g_pieces.push_back(std::move(n.piece));
        for (const Pack& p : g_packs) {
            const Piece& piece = g_pieces.back();
            const bool any = p.has.count(piece.picture) != 0 ||
                             std::any_of(piece.copies.begin(), piece.copies.end(), [&](const Copy& c) { return p.has.count(c.picture) != 0; });
            if (!any || p.index >= map.fileSystemResolvedPaths.size()) continue;
            using Operation = RT64::ReplacementOperation;
            using Shift = RT64::ReplacementShift;
            map.fileSystemResolvedPaths[p.index].insert_or_assign(
                n.hash, RT64::ReplacementResolvedPath{p.index, n.hash, name, Operation::Stream, Operation::Stream, Shift::None, Shift::None});
        }
    }
}
