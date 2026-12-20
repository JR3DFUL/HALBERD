// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: [graphics] texture_upscale, textures enlarged with xBRZ.
//
// Done with RT64's own texture pack features, RT64 unmodified:
//   - its texture dump: with State::dumpingTexturesDirectory set, each texture
//     RT64 decodes for the first time is saved as <hash>.v5.png, with a
//     <hash>.v5.tile.json written after it, in <data dir>/textures/dump;
//   - a worker thread here enlarges each saved texture with xBRZ into
//     <data dir>/textures/xbrz<N>/<hash>.png;
//   - on RT64's present thread (the menu's draw hook, where RT64's own texture
//     inspector replaces textures as well) each one goes to
//     TextureCache::addReplacement, and the pack's rt64.json is saved, so the
//     next session loads the whole pack at the start.
// Hashes with a saved .tile.json go into RT64's set of dumped textures first,
// so it does not save them again every session. The original pictures stay
// in dump/ (another factor is made from them); RT64's other dump files
// (.tmem, .rice.*) are removed. A wrapping texture is enlarged with its
// opposite edge as neighbour (a mirrored one with its mirror image), so its
// seams stay invisible.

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

#include "halberd.hpp"
#include "settings.hpp"

namespace halberd {
void xbrz_scale(int factor, const uint32_t* src, uint32_t* dst, int width, int height);  // xbrz_scale.cpp
}

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr int kMaxPixels = 1024 * 1024;   // larger pictures are left as they are
constexpr int kPerPresent = 6;            // replacements handed to RT64 per presented frame
constexpr auto kSaveEvery = std::chrono::seconds(2);

struct Done {
    int factor;
    uint64_t hash;
    std::string file;  // relative to the pack's directory
};

std::atomic<int> g_factor{0};  // in use (display-list thread sets it), 0: off
int g_gfx_factor = 0;          // display-list thread: what the dump directory is set for
bool g_seeded = false;
std::mutex g_done_mutex;
std::deque<Done> g_done;
std::thread g_worker;
std::atomic<bool> g_stop{false};
int g_present_factor = 0;      // present thread: the pack RT64 has loaded
bool g_dirty = false;
Clock::time_point g_saved{};

fs::path root() { return halberd::options().data_dir / "cache" / "textures"; }  // (a cache: never in save backups)
fs::path dump_dir() { return root() / "dump"; }
fs::path pack_dir(int factor) { return root() / ("xbrz" + std::to_string(factor)); }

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

// Enlarges dump/<base>.png into the pack; false: not a picture to enlarge.
bool enlarge(const fs::path& base, uint64_t hash, int factor, const nlohmann::json& info, std::string& file) {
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
    const int px = es == Edge::Clamp ? 0 : 4, py = et == Edge::Clamp ? 0 : 4;  // xBRZ looks 2 pixels out
    const int sw = w + 2 * px, sh = h + 2 * py;
    std::vector<uint32_t> src(static_cast<size_t>(sw) * sh);
    for (int y = 0; y < sh; y++) {
        const int fy = fold(y - py, h, et);
        for (int x = 0; x < sw; x++) {
            const uint8_t* p = rgba + (static_cast<size_t>(fy) * w + fold(x - px, w, es)) * 4;
            src[static_cast<size_t>(y) * sw + x] = (uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) |
                                                   (uint32_t(p[1]) << 8) | uint32_t(p[2]);
        }
    }
    stbi_image_free(rgba);
    std::vector<uint32_t> big(static_cast<size_t>(sw) * factor * sh * factor);
    halberd::xbrz_scale(factor, src.data(), big.data(), sw, sh);
    const int ow = w * factor, oh = h * factor, bw = sw * factor;
    std::vector<uint8_t> out(static_cast<size_t>(ow) * oh * 4);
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
    char name[32];
    snprintf(name, sizeof(name), "%016" PRIx64 ".png", hash);
    const fs::path target = pack_dir(factor) / name, part = pack_dir(factor) / (std::string(name) + ".part");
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
    int factor = 0;
    std::set<uint64_t> handled;  // for `factor`
    size_t made = 0;
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const int want = g_factor.load();
        if (want == 0) continue;
        std::error_code ec;
        if (want != factor) {
            factor = want;
            handled.clear();
            fs::create_directories(pack_dir(factor), ec);
            // Pictures the pack's rt64.json does not list yet (the program
            // ended before it was saved) are handed to RT64 again.
            std::set<std::string> listed;
            std::vector<uint8_t> text;
            if (read_file(pack_dir(factor) / "rt64.json", text)) {
                try {
                    const nlohmann::json db = nlohmann::json::parse(text.begin(), text.end());
                    for (const auto& t : db.value("textures", nlohmann::json::array())) {
                        listed.insert(t.value("hashes", nlohmann::json::object()).value("rt64", std::string()));
                    }
                } catch (const std::exception&) {
                }
            }
            for (const auto& e : fs::directory_iterator(pack_dir(factor), ec)) {
                uint64_t hash = 0;
                const std::string name = e.path().filename().string();
                if (!ends_with(name, ".png") || !hash_of(name, hash)) continue;
                handled.insert(hash);
                if (listed.count(name.substr(0, 16)) == 0) {
                    std::lock_guard lock(g_done_mutex);
                    g_done.push_back({factor, hash, name});
                }
            }
        }
        std::vector<fs::path> ready;
        for (const auto& e : fs::directory_iterator(dump_dir(), ec)) {
            uint64_t hash = 0;
            const std::string name = e.path().filename().string();
            if (ends_with(name, ".tile.json") && hash_of(name, hash) && handled.count(hash) == 0) {
                ready.push_back(e.path());
            }
        }
        for (const fs::path& path : ready) {
            if (g_stop.load() || g_factor.load() != factor) break;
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
            for (const char* other : {".tmem", ".rice.rdram", ".rice.json", ".rice.palette.rdram", ".rice.palette.json"}) {
                fs::remove(fs::path(base.string() + other), ec);
            }
            handled.insert(hash);
            std::string file;
            if (enlarge(base, hash, factor, info, file)) {
                std::lock_guard lock(g_done_mutex);
                g_done.push_back({factor, hash, file});
                if (++made % 200 == 0) {
                    fprintf(stdout, "[halberd] texture upscale: %zu textures enlarged this session\n", made);
                    fflush(stdout);
                }
            }
        }
    }
}

}  // namespace

// Display-list thread (send_dl), where RT64 decodes and dumps textures.
void halberd::texture_upscale_gfx(RT64::Application* app) {
    int want = settings().texture_upscale;
    if (want < 2 || want > 6) want = 0;
    if (want == g_gfx_factor) return;
    g_gfx_factor = want;
    if (want == 0) {
        app->state->dumpingTexturesDirectory.clear();
    } else {
        std::error_code ec;
        fs::create_directories(dump_dir(), ec);
        if (!g_seeded) {
            g_seeded = true;
            size_t known = 0;
            for (const auto& e : fs::directory_iterator(dump_dir(), ec)) {
                uint64_t hash = 0;
                const std::string name = e.path().filename().string();
                if (ends_with(name, ".tile.json") && hash_of(name, hash)) {
                    app->state->textureManager.dumpedSet.insert(hash);
                    known++;
                }
            }
            fprintf(stdout, "[halberd] texture upscale: %zu textures already saved\n", known);
        }
        app->state->dumpingTexturesDirectory = dump_dir();
        if (!g_worker.joinable()) g_worker = std::thread(worker);
    }
    g_factor.store(want);
    fprintf(stdout, "[halberd] texture upscale: %s\n", want ? ("xBRZ " + std::to_string(want) + "x").c_str() : "off");
    fflush(stdout);
}

// RT64's present thread (menu_render.cpp's draw hook).
void halberd::texture_upscale_present(RT64::Application* app) {
    const int want = g_factor.load();
    RT64::TextureCache& cache = *app->textureCache;
    if (want != g_present_factor) {
        if (g_present_factor != 0) {
            if (g_dirty) cache.saveReplacementDatabase();
            cache.clearReplacementDirectories();
        }
        g_dirty = false;
        g_present_factor = want;
        if (want != 0) {
            std::error_code ec;
            fs::create_directories(pack_dir(want), ec);
            if (!cache.loadReplacementDirectory(RT64::ReplacementDirectory(pack_dir(want)))) {
                fprintf(stderr, "[halberd] texture upscale: could not load %s\n", pack_dir(want).string().c_str());
            }
        }
    }
    if (want == 0) return;
    std::vector<Done> batch;
    {
        std::lock_guard lock(g_done_mutex);
        while (!g_done.empty() && batch.size() < kPerPresent) {
            if (g_done.front().factor == want) batch.push_back(g_done.front());
            g_done.pop_front();
        }
    }
    for (const Done& d : batch) {
        if (cache.addReplacement(d.hash, d.file, RT64::ReplacementShift::None)) g_dirty = true;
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
    if (g_present_factor != 0 && app != nullptr) {
        app->textureCache->saveReplacementDatabase();
    }
}
