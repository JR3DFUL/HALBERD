// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: [graphics] texture_filter_preset, the 2D texture filter:
// textures enlarged with xBRZ on the CPU ("xbrz-cpu", texture_upscale times
// larger), pixelated on the CPU ("pixel-1", "pixel-2", "pixel-4": 1/N of
// their resolution in sharp blocks) or enlarged with a shader preset on the GPU
// (shader_filters.cpp, at the preset's own scale).
//
// Done with RT64's own texture pack features, RT64 unmodified:
//   - its texture dump: with State::dumpingTexturesDirectory set, each texture
//     RT64 decodes for the first time is saved as <hash>.v5.png, with a
//     <hash>.v5.tile.json written after it, in <data dir>/textures/dump;
//   - a worker thread here enlarges each saved texture with the filter into
//     the filter's own pack, <data dir>/textures/<filter>/<hash>.png
//     (xbrz<N> for xBRZ, pixel-<N>-v2 for Pixelated, <preset>-<hash of
//     the preset> for a preset);
//   - on RT64's present thread (the menu's draw hook, where RT64's own texture
//     inspector replaces textures as well) each one goes to
//     TextureCache::addReplacement, and the pack's rt64.json is saved, so the
//     next session loads the whole pack at the start.
// Hashes with a saved .tile.json go into RT64's set of dumped textures first,
// so it does not save them again every session. The original pictures stay
// in dump/ (another filter is made from them); RT64's other dump files
// (.tmem, .rice.*) are removed. A wrapping texture is enlarged with its
// opposite edge as neighbour (a mirrored one with its mirror image), so its
// seams stay invisible (Pixelated needs no neighbours: its blocks start at
// texel 0 and repeat with the texture). Shader presets mostly ignore alpha:
// one with see-through texels is run twice, on its colours (spread into the
// see-through texels, so no dark fringe is pulled in) and on its alpha as
// grey, which gives the enlarged alpha. Clear Filter Cache (the menu) deletes
// every pack and the dump, and the filter starts again from what is drawn.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "hle/rt64_application.h"
#include "json/json.hpp"
#include "stb/stb_image.h"
#include "stb/stb_image_write.h"

#include "asset_packs.hpp"
#include "halberd.hpp"
#include "lighting.hpp"
#include "settings.hpp"
#include "shader_filters.hpp"

namespace halberd {
void xbrz_scale(int factor, const uint32_t* src, uint32_t* dst, int width, int height);  // xbrz_scale.cpp
}

namespace {

namespace fs = std::filesystem;
namespace hf = halberd::filters;
using Clock = std::chrono::steady_clock;

constexpr int kMaxPixels = 1024 * 1024;        // larger pictures are left as they are
constexpr int kMaxOutPixels = 4096 * 4096;     // nor made larger than this
constexpr int kShaderPad = 6;                  // texels of neighbours a preset sees past each edge
constexpr int kPerPresent = 6;                 // replacements handed to RT64 per presented frame
constexpr auto kSaveEvery = std::chrono::seconds(2);
constexpr const char* kDumpExtras[] = {".tmem", ".rice.rdram", ".rice.json", ".rice.palette.rdram", ".rice.palette.json"};

// What enlarges the textures.
struct Choice {
    enum Kind { Off, Xbrz, Pixel, Preset } kind = Off;
    int factor = 0;     // times larger
    const hf::PixelFilter* pixel = nullptr;  // kind Pixel
    hf::Preset preset;  // kind Preset
    std::string pack;   // its pack's directory, "" off
};

struct Done {
    std::string pack;
    uint64_t hash;
    std::string file;  // relative to the pack's directory
};

std::mutex g_choice_mutex;
Choice g_choice;                   // the one in use
std::atomic<uint32_t> g_choice_gen{0};
std::atomic<bool> g_on{false};
std::string g_seen_preset;         // present thread: the settings it was made from
int g_seen_factor = -1;

std::atomic<RT64::Application*> g_app{nullptr};
// Display-list thread: what RT64 saves textures for, the filter or the
// menu's Dump Textures (which the filter waits for).
enum class Dump { Off, Filter, Assets };
Dump g_dump = Dump::Off;
std::mutex g_done_mutex;
std::deque<Done> g_done;
std::thread g_worker;
std::atomic<bool> g_stop{false};
std::string g_present_pack;        // present thread: the filter's pack RT64 has loaded
std::vector<std::string> g_present_assets;  // and the asset packs over it
// Clear Filter Cache: asked for on the menu, done on the present thread
// (packs, RT64's replacements), finished on the display-list thread (the
// dump, RT64's set of dumped textures); the worker waits meanwhile, and
// starts its pack again after. g_files_mutex: the worker holds it while it
// reads or writes files.
std::mutex g_files_mutex;
std::atomic<bool> g_clear_asked{false};
std::atomic<bool> g_clearing{false};
std::atomic<uint32_t> g_cache_gen{0};
std::atomic<uint64_t> g_cache_bytes{0};
bool g_dirty = false;
Clock::time_point g_saved{};

fs::path root() { return halberd::options().data_dir / "cache" / "textures"; }  // (a cache: never in save backups)
fs::path dump_dir() { return root() / "dump"; }
fs::path pack_dir(const std::string& pack) { return root() / pack; }
fs::path old_root() { return halberd::options().data_dir / "textures"; }  // before 0.2.1

uint64_t bytes_in(const fs::path& dir) {
    uint64_t total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code size_ec;
        if (it->is_regular_file(size_ec)) {
            const uintmax_t n = it->file_size(size_ec);
            if (!size_ec) total += n;
        }
    }
    return total;
}

Choice current_choice(uint32_t* gen = nullptr) {
    std::lock_guard lock(g_choice_mutex);
    if (gen != nullptr) *gen = g_choice_gen.load();
    return g_choice;
}

// The choice the settings make (main thread at the start, then the
// present thread, which the menu changes them on).
void choose() {
    const halberd::Settings& s = halberd::settings();
    if (s.texture_filter_preset == g_seen_preset && s.texture_upscale == g_seen_factor) {
        return;
    }
    g_seen_preset = s.texture_filter_preset;
    g_seen_factor = s.texture_upscale;
    Choice c;
    if (s.texture_filter_preset == hf::kXbrzCpu) {
        c.kind = Choice::Xbrz;
        c.factor = (s.texture_upscale >= 2 && s.texture_upscale <= 6) ? s.texture_upscale : 4;
        c.pack = "xbrz" + std::to_string(c.factor);
    } else if ((c.pixel = hf::pixel_filter(s.texture_filter_preset)) != nullptr) {
        // RT64's bilinear or three-point sampling softens 1/factor of a texel
        // at the blocks' edges.
        c.kind = Choice::Pixel;
        c.factor = c.pixel->block == 1 ? 8 : 4;
        c.pack = std::string(c.pixel->id) + "-v2";  // (-v2: clamped edges; older packs had streaks)
    } else if (!s.texture_filter_preset.empty()) {
        if (hf::find(hf::Kind::Texture, s.texture_filter_preset, c.preset)) {
            c.kind = Choice::Preset;
            c.factor = c.preset.scale;
            std::string stem;
            for (char ch : fs::path(c.preset.id).stem().string()) {
                const bool plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
                stem += plain ? ch : '_';
            }
            char tail[24];
            snprintf(tail, sizeof(tail), "-%016" PRIx64, c.preset.hash);
            c.pack = stem.substr(0, 40) + tail;
        } else {
            fprintf(stdout, "[halberd] texture filter: %s is not in the filters folders; off\n",
                    s.texture_filter_preset.c_str());
        }
    }
    {
        std::lock_guard lock(g_choice_mutex);
        g_on = c.kind != Choice::Off;
        if (c.pack == g_choice.pack) return;
        g_choice = c;
        g_choice_gen.fetch_add(1);
    }
    const std::string scale = " (" + std::to_string(c.factor) + "x)";
    fprintf(stdout, "[halberd] texture filter: %s\n",
            c.kind == Choice::Off     ? "off"
            : c.kind == Choice::Xbrz  ? ("xBRZ (CPU) " + std::to_string(c.factor) + "x").c_str()
            : c.kind == Choice::Pixel ? (c.pixel->name + scale).c_str()
                                      : (c.preset.id + scale).c_str());
    fflush(stdout);
}

// "<16 hex digits>.<anything>" -> hash
bool hash_of(const std::string& name, uint64_t& hash) {
    if (name.size() < 17 || name[16] != '.') return false;
    return sscanf(name.c_str(), "%16" SCNx64, &hash) == 1;
}

bool ends_with(const std::string& s, const char* tail) {
    const size_t n = strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

bool read_file(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return f.good() || f.eof();
}

void write_func(void* context, void* data, int size) {
    static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
}

// One axis of a texture: how a pixel past its edge is found.
enum class Edge { Clamp, Wrap, Mirror };

Edge edge(const nlohmann::json& tile, const char* cm, const char* mask) {
    const int c = tile.value(cm, 0), m = tile.value(mask, 0);
    if (m == 0 || (c & 2) != 0) return Edge::Clamp;  // G_TX_CLAMP, or no mask: no repeat
    return (c & 1) != 0 ? Edge::Mirror : Edge::Wrap;  // G_TX_MIRROR
}

int fold(int i, int n, Edge e) {
    if (i >= 0 && i < n) return i;
    if (e == Edge::Clamp) return i < 0 ? 0 : n - 1;
    if (e == Edge::Wrap) return ((i % n) + n) % n;
    const int p = ((i % (2 * n)) + 2 * n) % (2 * n);  // mirror
    return p < n ? p : 2 * n - 1 - p;
}

// RGBA texels with `px`/`py` of neighbours around (as the edges give them).
std::vector<uint8_t> padded(const uint8_t* rgba, int w, int h, int px, int py, Edge es, Edge et) {
    const int sw = w + 2 * px, sh = h + 2 * py;
    std::vector<uint8_t> out(static_cast<size_t>(sw) * sh * 4);
    for (int y = 0; y < sh; y++) {
        const int fy = fold(y - py, h, et);
        for (int x = 0; x < sw; x++) {
            std::memcpy(&out[(static_cast<size_t>(y) * sw + x) * 4], rgba + (static_cast<size_t>(fy) * w + fold(x - px, w, es)) * 4, 4);
        }
    }
    return out;
}

// Colours of see-through texels from their neighbours (a few rounds), all opaque.
void spread_colours(std::vector<uint8_t>& img, int w, int h) {
    std::vector<uint8_t> known(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < known.size(); i++) known[i] = img[i * 4 + 3] != 0;
    for (int round = 0; round < 8; round++) {
        std::vector<uint8_t> next = known;
        bool any = false;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const size_t i = static_cast<size_t>(y) * w + x;
                if (known[i]) continue;
                int sum[3] = {0, 0, 0}, n = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                        const size_t j = static_cast<size_t>(ny) * w + nx;
                        if (!known[j]) continue;
                        for (int c = 0; c < 3; c++) sum[c] += img[j * 4 + c];
                        n++;
                    }
                }
                if (n > 0) {
                    for (int c = 0; c < 3; c++) img[i * 4 + c] = static_cast<uint8_t>(sum[c] / n);
                    next[i] = 1;
                    any = true;
                }
            }
        }
        known.swap(next);
        if (!any) break;
    }
    for (size_t i = 0; i < known.size(); i++) img[i * 4 + 3] = 255;
}

bool enlarge_xbrz(const uint8_t* rgba, int w, int h, int factor, Edge es, Edge et, std::vector<uint8_t>& out) {
    const int px = es == Edge::Clamp ? 0 : 4, py = et == Edge::Clamp ? 0 : 4;  // xBRZ looks 2 pixels out
    const int sw = w + 2 * px, sh = h + 2 * py;
    const std::vector<uint8_t> pad = padded(rgba, w, h, px, py, es, et);
    std::vector<uint32_t> src(static_cast<size_t>(sw) * sh);
    for (size_t i = 0; i < src.size(); i++) {
        const uint8_t* p = &pad[i * 4];
        src[i] = (uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
    }
    std::vector<uint32_t> big(static_cast<size_t>(sw) * factor * sh * factor);
    halberd::xbrz_scale(factor, src.data(), big.data(), sw, sh);
    const int ow = w * factor, oh = h * factor, bw = sw * factor;
    out.resize(static_cast<size_t>(ow) * oh * 4);
    for (int y = 0; y < oh; y++) {
        const uint32_t* row = big.data() + static_cast<size_t>(y + py * factor) * bw + px * factor;
        uint8_t* o = out.data() + static_cast<size_t>(y) * ow * 4;
        for (int x = 0; x < ow; x++) {
            const uint32_t c = row[x];
            o[x * 4 + 0] = uint8_t(c >> 16);
            o[x * 4 + 1] = uint8_t(c >> 8);
            o[x * 4 + 2] = uint8_t(c);
            o[x * 4 + 3] = uint8_t(c >> 24);
        }
    }
    return true;
}

// Each block x block square (from texel 0; at the right and bottom edges
// what is left, at most the whole texture) as its centre texel, the way
// nearest sampling at 1/block of the resolution picks it (no average: cut-out
// alpha stays sharp), `factor` times larger with nearest neighbour. On a
// clamped axis the first and last blocks take the edge texel instead: the
// RDP repeats it past the edge (Kirby's face is one clamped 32x32 texture
// stretched over the body), so a blush texel there drew a line across him.
void pixelate(const uint8_t* rgba, int w, int h, int block, int factor, Edge es, Edge et, std::vector<uint8_t>& out) {
    const auto pick = [block](int i, int n, Edge e) {
        const int first = i / block * block, end = std::min(first + block, n);
        if (e == Edge::Clamp && first == 0) return 0;
        if (e == Edge::Clamp && end == n) return n - 1;
        return first + (end - first) / 2;
    };
    const int ow = w * factor, oh = h * factor;
    std::vector<int> from(ow);
    for (int x = 0; x < ow; x++) from[x] = pick(x / factor, w, es);
    out.resize(static_cast<size_t>(ow) * oh * 4);
    for (int y = 0; y < oh; y++) {
        const uint8_t* row = rgba + static_cast<size_t>(pick(y / factor, h, et)) * w * 4;
        uint8_t* o = out.data() + static_cast<size_t>(y) * ow * 4;
        for (int x = 0; x < ow; x++) {
            std::memcpy(o + static_cast<size_t>(x) * 4, row + static_cast<size_t>(from[x]) * 4, 4);
        }
    }
}

bool enlarge_preset(hf::ImageFilter& gpu, const uint8_t* rgba, int w, int h, int factor, Edge es, Edge et,
                    std::vector<uint8_t>& out) {
    const int p = kShaderPad, sw = w + 2 * p, sh = h + 2 * p;
    if (static_cast<int64_t>(sw) * factor * sh * factor > kMaxOutPixels) {
        return false;
    }
    std::vector<uint8_t> colour = padded(rgba, w, h, p, p, es, et);
    bool opaque = true;
    for (size_t i = 3; i < colour.size() && opaque; i += 4) opaque = colour[i] == 255;
    std::vector<uint8_t> alpha;
    if (!opaque) {
        alpha.resize(colour.size());
        for (size_t i = 0; i < colour.size(); i += 4) {
            alpha[i] = alpha[i + 1] = alpha[i + 2] = colour[i + 3];
            alpha[i + 3] = 255;
        }
        spread_colours(colour, sw, sh);
    }
    std::vector<uint8_t> big, big_alpha;
    std::string why;
    if (!gpu.run(colour.data(), sw, sh, factor, big, why) ||
        (!opaque && !gpu.run(alpha.data(), sw, sh, factor, big_alpha, why))) {
        static int told = 0;
        if (told++ < 3) {
            fprintf(stderr, "[halberd] texture filter: a %dx%d texture failed: %s\n", w, h, why.c_str());
        }
        return false;
    }
    const int ow = w * factor, oh = h * factor, bw = sw * factor;
    out.resize(static_cast<size_t>(ow) * oh * 4);
    for (int y = 0; y < oh; y++) {
        const size_t row = (static_cast<size_t>(y + p * factor) * bw + p * factor) * 4;
        uint8_t* o = out.data() + static_cast<size_t>(y) * ow * 4;
        std::memcpy(o, big.data() + row, static_cast<size_t>(ow) * 4);
        for (int x = 0; x < ow; x++) {
            o[x * 4 + 3] = opaque ? 255 : big_alpha[row + static_cast<size_t>(x) * 4];
        }
    }
    return true;
}

// Enlarges dump/<base>.png into the pack; false: not a picture to enlarge.
bool enlarge(const fs::path& base, uint64_t hash, const Choice& c, hf::ImageFilter* gpu, const nlohmann::json& info,
             std::string& file) {
    std::vector<uint8_t> png;
    if (!read_file(fs::path(base.string() + ".png"), png)) return false;
    int w = 0, h = 0, n = 0;
    uint8_t* rgba = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &n, 4);
    if (rgba == nullptr) return false;
    if (w <= 0 || h <= 0 || w * h > kMaxPixels) {
        stbi_image_free(rgba);
        return false;
    }
    const nlohmann::json tile = info.value("tile", nlohmann::json::object());
    const Edge es = edge(tile, "cms", "masks"), et = edge(tile, "cmt", "maskt");
    std::vector<uint8_t> out;
    int factor = c.factor;
    bool ok = true;
    if (c.kind == Choice::Pixel) {
        while (factor > 1 && static_cast<int64_t>(w) * factor * h * factor > kMaxOutPixels) factor--;
        pixelate(rgba, w, h, c.pixel->block, factor, es, et, out);
    } else {
        ok = c.kind == Choice::Xbrz ? enlarge_xbrz(rgba, w, h, factor, es, et, out)
                                    : gpu != nullptr && enlarge_preset(*gpu, rgba, w, h, factor, es, et, out);
    }
    stbi_image_free(rgba);
    if (!ok) return false;
    const int ow = w * factor, oh = h * factor;
    char name[32];
    snprintf(name, sizeof(name), "%016" PRIx64 ".png", hash);
    const fs::path target = pack_dir(c.pack) / name, part = pack_dir(c.pack) / (std::string(name) + ".part");
    {
        std::ofstream f(part, std::ios::binary);
        if (!f || stbi_write_png_to_func(&write_func, &f, ow, oh, 4, out.data(), ow * 4) == 0) return false;
    }
    std::error_code ec;
    fs::rename(part, target, ec);
    if (ec) return false;
    file = name;
    return true;
}

void worker() {
    Choice c;
    uint32_t gen = 0;
    uint32_t cache_gen = g_cache_gen.load();
    bool usable = false;           // c can be made (a preset's chain loaded)
    std::set<uint64_t> handled;    // for c
    size_t made = 0;
    hf::ImageFilter gpu;
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (g_clearing.load()) continue;
        uint32_t want_gen = 0;
        if (g_choice_gen.load() != gen || g_cache_gen.load() != cache_gen) {
            const Choice want = current_choice(&want_gen);
            gen = want_gen;
            const bool cleared = g_cache_gen.load() != cache_gen;
            cache_gen = g_cache_gen.load();
            const bool fresh = want.pack != c.pack;
            if (fresh) {
                c = want;
                gpu.close();
                usable = c.kind == Choice::Xbrz || c.kind == Choice::Pixel;
                if (c.kind == Choice::Preset) {
                    std::string why;
                    RT64::Application* app = g_app.load();
                    usable = app != nullptr && gpu.open(app, c.preset, why);
                    if (!usable) {
                        fprintf(stderr, "[halberd] texture filter: %s cannot be used: %s\n", c.preset.id.c_str(), why.c_str());
                    }
                }
            }
            std::lock_guard files(g_files_mutex);
            if ((fresh || cleared) && usable && !g_clearing.load()) {
                handled.clear();
                std::error_code ec;
                fs::create_directories(pack_dir(c.pack), ec);
                // Pictures the pack's rt64.json does not list yet (the program
                // ended before it was saved) are handed to RT64 again.
                std::set<std::string> listed;
                std::vector<uint8_t> text;
                if (read_file(pack_dir(c.pack) / "rt64.json", text)) {
                    try {
                        const nlohmann::json db = nlohmann::json::parse(text.begin(), text.end());
                        for (const auto& t : db.value("textures", nlohmann::json::array())) {
                            listed.insert(t.value("hashes", nlohmann::json::object()).value("rt64", std::string()));
                        }
                    } catch (const std::exception&) {
                    }
                }
                for (const auto& e : fs::directory_iterator(pack_dir(c.pack), ec)) {
                    uint64_t hash = 0;
                    const std::string name = e.path().filename().string();
                    if (!ends_with(name, ".png") || !hash_of(name, hash)) continue;
                    handled.insert(hash);
                    if (listed.count(name.substr(0, 16)) == 0) {
                        std::lock_guard lock(g_done_mutex);
                        g_done.push_back({c.pack, hash, name});
                    }
                }
            }
        }
        if (c.kind == Choice::Off || !usable) continue;
        std::error_code ec;
        std::vector<fs::path> ready;
        for (const auto& e : fs::directory_iterator(dump_dir(), ec)) {
            uint64_t hash = 0;
            const std::string name = e.path().filename().string();
            if (ends_with(name, ".tile.json") && hash_of(name, hash) && handled.count(hash) == 0) {
                ready.push_back(e.path());
            }
        }
        for (const fs::path& path : ready) {
            if (g_stop.load() || g_choice_gen.load() != gen || g_cache_gen.load() != cache_gen) break;
            std::lock_guard files(g_files_mutex);
            if (g_clearing.load()) break;
            const std::string name = path.filename().string();
            uint64_t hash = 0;
            hash_of(name, hash);
            std::vector<uint8_t> text;
            nlohmann::json info;
            if (!read_file(path, text)) continue;
            try {
                info = nlohmann::json::parse(text.begin(), text.end());
            } catch (const std::exception&) {
                continue;  // still being written: next pass
            }
            const fs::path base = path.parent_path() / name.substr(0, name.size() - strlen(".tile.json"));
            for (const char* other : kDumpExtras) {
                fs::remove(fs::path(base.string() + other), ec);
            }
            handled.insert(hash);
            std::string file;
            if (enlarge(base, hash, c, &gpu, info, file)) {
                std::lock_guard lock(g_done_mutex);
                g_done.push_back({c.pack, hash, file});
                if (++made % 200 == 0) {
                    fprintf(stdout, "[halberd] texture filter: %zu textures enlarged this session\n", made);
                    fflush(stdout);
                }
            }
        }
    }
    gpu.close();
}

}  // namespace

// Main thread, after filters::load: the filter the settings choose.
bool halberd::texture_filter_on() {
    return g_on;
}

void halberd::texture_upscale_init() {
    choose();
}

namespace {
// Dump Textures keeps the pictures only: RT64's other files go, every few
// seconds (`now`: at once).
void tidy_assets(bool now) {
    static Clock::time_point last{};
    if (!now && Clock::now() - last < std::chrono::seconds(5)) return;
    last = Clock::now();
    std::error_code ec;
    std::vector<fs::path> extras;
    for (const auto& e : fs::directory_iterator(halberd::assets::dump_folder(), ec)) {
        uint64_t hash = 0;
        const std::string name = e.path().filename().string();
        if (hash_of(name, hash) && !ends_with(name, ".png")) extras.push_back(e.path());
    }
    for (const fs::path& path : extras) fs::remove(path, ec);
}
}  // namespace

// Display-list thread (send_dl), where RT64 decodes and dumps textures.
void halberd::texture_upscale_gfx(RT64::Application* app) {
    g_app.store(app);
    if (g_clearing.load()) {
        // Here no texture is being dumped: the dump goes, and RT64 dumps
        // again whatever it draws next.
        std::lock_guard files(g_files_mutex);
        std::error_code ec;
        fs::remove_all(dump_dir(), ec);
        if (g_dump == Dump::Filter) app->state->textureManager.dumpedSet.clear();
        if (g_dump == Dump::Filter) fs::create_directories(dump_dir(), ec);
        g_cache_gen.fetch_add(1);  // (before g_clearing: the worker starts its pack again)
        g_clearing.store(false);
    }
    const Dump want = halberd::assets::dumping() ? Dump::Assets : g_on.load() ? Dump::Filter : Dump::Off;
    if (g_dump == Dump::Assets) tidy_assets(want != Dump::Assets);
    if (want == g_dump) return;
    g_dump = want;
    if (want == Dump::Off) {
        app->state->dumpingTexturesDirectory.clear();
        return;
    }
    const fs::path dir = want == Dump::Assets ? halberd::assets::dump_folder() : dump_dir();
    std::error_code ec;
    fs::create_directories(dir, ec);
    // Those already saved are not saved again.
    auto& known = app->state->textureManager.dumpedSet;
    known.clear();
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        uint64_t hash = 0;
        const std::string name = e.path().filename().string();
        if (ends_with(name, want == Dump::Assets ? ".png" : ".tile.json") && hash_of(name, hash)) known.insert(hash);
    }
    fprintf(stdout, "[halberd] texture %s: %zu textures already saved\n", want == Dump::Assets ? "dump" : "filter", known.size());
    fflush(stdout);
    app->state->dumpingTexturesDirectory = dir;
    if (want == Dump::Filter && !g_worker.joinable()) g_worker = std::thread(worker);
}

namespace {
// A new pack gets an empty rt64.json first: RT64 matches a texture it decodes
// later against the pack only by the hash version its database names, and a
// folder without one has none (only textures in use when added were replaced).
void seed_database(const fs::path& dir) {
    const fs::path file = dir / RT64::ReplacementDatabaseFilename;
    std::error_code ec;
    if (fs::exists(file, ec)) return;
    std::ofstream f(file, std::ios::binary);
    f << nlohmann::json(RT64::ReplacementDatabase()).dump(1);
}

// Clear Filter Cache, on the present thread: RT64 lets go of the pack, every
// file goes (the dump again on the display-list thread, where it is safe).
void clear_cache(RT64::TextureCache& cache) {
    const uint64_t before = bytes_in(root()) + bytes_in(old_root());
    {
        std::lock_guard files(g_files_mutex);
        if (!g_present_pack.empty()) {
            cache.clearReplacementDirectories();
            g_present_pack.clear();
            g_dirty = false;
        }
        {
            std::lock_guard lock(g_done_mutex);
            g_done.clear();
        }
        std::error_code ec;
        std::vector<fs::path> all;
        for (const auto& e : fs::directory_iterator(root(), ec)) all.push_back(e.path());
        // The pre-0.2.1 cache, only when it looks like one (its dump or an
        // xBRZ pack), never some other "textures" folder.
        bool old_cache = fs::exists(old_root() / "dump", ec);
        for (const auto& e : fs::directory_iterator(old_root(), ec)) {
            if (e.path().filename().string().rfind("xbrz", 0) == 0) old_cache = true;
        }
        if (old_cache) all.push_back(old_root());
        for (const fs::path& path : all) fs::remove_all(path, ec);
        g_clearing.store(true);
    }
    const uint64_t after = bytes_in(root()) + bytes_in(old_root());
    g_cache_bytes.store(after);
    fprintf(stdout, "[halberd] texture filter: cache cleared, %.1f MB freed\n",
            static_cast<double>(before > after ? before - after : 0) / (1024.0 * 1024.0));
    fflush(stdout);
}
}  // namespace

uint64_t halberd::texture_cache_bytes() {
    return g_cache_bytes.load();
}

void halberd::texture_cache_measure() {
    g_cache_bytes.store(bytes_in(root()) + bytes_in(old_root()));
}

void halberd::texture_cache_clear() {
    g_clear_asked.store(true);
}

// RT64's present thread (menu_render.cpp's draw hook).
void halberd::texture_upscale_present(RT64::Application* app) {
    halberd::lighting::poll();
    choose();
    const std::string want = current_choice().pack;
    RT64::TextureCache& cache = *app->textureCache;
    if (g_clear_asked.exchange(false)) clear_cache(cache);
    if (const std::vector<std::string>& packs = halberd::settings().asset_packs; want != g_present_pack || packs != g_present_assets) {
        if (!g_present_pack.empty() && g_dirty) cache.saveReplacementDatabase();
        g_dirty = false;
        g_present_pack = want;
        g_present_assets = packs;
        if (!want.empty()) {
            std::error_code ec;
            fs::create_directories(pack_dir(want), ec);
            seed_database(pack_dir(want));
        }
        halberd::assets::load(cache, want.empty() ? fs::path() : pack_dir(want));
    }
    if (want.empty()) return;
    std::vector<Done> batch;
    {
        std::lock_guard lock(g_done_mutex);
        while (!g_done.empty() && batch.size() < kPerPresent) {
            if (g_done.front().pack == want) batch.push_back(g_done.front());
            g_done.pop_front();
        }
    }
    for (const Done& d : batch) {
        if (halberd::assets::add_under(cache, d.hash, d.file)) g_dirty = true;
    }
    if (g_dirty && batch.empty() && Clock::now() - g_saved > kSaveEvery) {
        cache.saveReplacementDatabase();
        g_dirty = false;
        g_saved = Clock::now();
    }
}

// Before RT64 ends (display-list thread): stop the worker, keep what was made.
void halberd::texture_upscale_stop(RT64::Application* app) {
    g_stop.store(true);
    if (g_worker.joinable()) g_worker.join();
    if (g_dump == Dump::Assets) tidy_assets(true);
    if (!g_present_pack.empty() && app != nullptr) {
        app->textureCache->saveReplacementDatabase();
    }
}
