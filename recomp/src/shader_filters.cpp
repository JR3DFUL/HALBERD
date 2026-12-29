// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: slang shader presets as screen and texture filters
// (shader_filters.hpp), run by librashader.
//
// librashader (github.com/SnowflakePowered/librashader, MPL-2.0) is used
// through its C API, loaded at run time from next to the program (lib/ on
// Linux, Frameworks/ in the macOS app) or the system: HALBERD needs only its
// MIT-licensed header (recomp/deps.sh) to build. Its Vulkan and Direct3D 12
// runtimes take RT64's own device and command lists (plume's native
// handles), so a filter is recorded into the frame RT64 presents:
//   - the swap chain image holds the picture RT64 drew, scaled to the
//     window (with bars at 4:3). A draw (shaders/FilterSource*.hlsl) takes
//     back the game's pixels into a source image at the game's resolution
//     (RT64's internal one), the way RetroArch hands a core's frame to a
//     preset; on Direct3D 12 the swap chain image is copied first (it can
//     only be a copy source there, on Vulkan only sampled);
//   - librashader runs the preset from that image into the swap chain
//     image, over the picture's place in the window (it clears the rest to
//     black), and leaves it a render target for the menu.
// Filter chains (shader compiles) are made on a thread of their own with
// librashader's deferred creation, whose GPU work runs on a queue of ours,
// so choosing a preset never stalls the picture; until it is ready the
// picture is shown as it is. A preset that does not load, or a frame that
// fails, turns the filter off with a log line and a note in the menu.
//
// Every plume command queue of ours is made and destroyed on the present
// thread (plume's queue families are not guarded against two threads
// adding queues at once, and RT64 makes its own there too).

// Volk (inside plume_vulkan.h) must come before librashader's <vulkan/vulkan.h>.
#include "plume_vulkan.h"
#if defined(_WIN32)
#include "plume_d3d12.h"
#endif

#define LIBRA_RUNTIME_VULKAN
#if defined(_WIN32)
#define LIBRA_RUNTIME_D3D12
#endif
#include "librashader.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>

#include "hle/rt64_application.h"
#include "hle/rt64_present_queue.h"
#include "render/rt64_render_worker.h"
#include "render/rt64_vi_renderer.h"
#include "plume_render_interface_builders.h"

#include "halberd_shaders/FilterSourcePS.hlsl.spirv.h"
#include "halberd_shaders/FilterSourceVS.hlsl.spirv.h"
#if defined(_WIN32)
#include "halberd_shaders/FilterSourcePS.hlsl.dxil.h"
#include "halberd_shaders/FilterSourceVS.hlsl.dxil.h"
#endif

#include "halberd.hpp"
#include "settings.hpp"
#include "shader_filters.hpp"

namespace {

namespace fs = std::filesystem;
namespace hf = halberd::filters;
using GraphicsAPI = RT64::UserConfiguration::GraphicsAPI;

void log_line(const std::string& text) {
    fprintf(stdout, "[halberd] filters: %s\n", text.c_str());
    fflush(stdout);
}

// ------------------------------------------------------------------ librashader

struct Librashader {
    std::once_flag once;
    bool ready = false;
    std::string problem;
#if defined(_WIN32)
    HMODULE handle = nullptr;
#else
    void* handle = nullptr;
#endif
    PFN_libra_instance_abi_version abi_version = nullptr;
    PFN_libra_instance_api_version api_version = nullptr;
    PFN_libra_preset_create preset_create = nullptr;
    PFN_libra_preset_free preset_free = nullptr;
    PFN_libra_error_write error_write = nullptr;
    PFN_libra_error_free_string error_free_string = nullptr;
    PFN_libra_error_free error_free = nullptr;
    PFN_libra_vk_filter_chain_create_deferred vk_create = nullptr;
    PFN_libra_vk_filter_chain_frame vk_frame = nullptr;
    PFN_libra_vk_filter_chain_free vk_free = nullptr;
#if defined(_WIN32)
    PFN_libra_d3d12_filter_chain_create_deferred d3d12_create = nullptr;
    PFN_libra_d3d12_filter_chain_frame d3d12_frame = nullptr;
    PFN_libra_d3d12_filter_chain_free d3d12_free = nullptr;
#endif
};
Librashader g_lib;

std::vector<fs::path> library_candidates() {
    std::vector<fs::path> out;
    if (const char* env = std::getenv("HALBERD_LIBRASHADER"); env != nullptr && *env != '\0') {
        out.emplace_back(env);
    }
    const fs::path exe = halberd::executable_dir();
#if defined(_WIN32)
    out.push_back(exe / "librashader.dll");
#elif defined(__APPLE__)
    out.push_back(exe / ".." / "Frameworks" / "librashader.dylib");
    out.push_back(exe / "librashader.dylib");
    out.emplace_back("librashader.dylib");
#else
    out.push_back(exe / "lib" / "librashader.so");
    out.push_back(exe / "librashader.so");
    out.push_back(exe / ".." / "lib" / "halberd-recomp" / "librashader.so");
    out.emplace_back("librashader.so.2");  // the distributions' packages (ABI 2)
    out.emplace_back("librashader.so");
#endif
    return out;
}

template <typename F>
bool symbol(Librashader& l, const char* name, F& out) {
#if defined(_WIN32)
    out = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(l.handle, name)));
#else
    out = reinterpret_cast<F>(dlsym(l.handle, name));
#endif
    if (out == nullptr) {
        l.problem = std::string("librashader has no ") + name;
    }
    return out != nullptr;
}

void load_library() {
    Librashader& l = g_lib;
    std::string tried;
    for (const fs::path& p : library_candidates()) {
        const bool bare = !p.has_parent_path();
        std::error_code ec;
        if (!bare && !fs::exists(p, ec)) {
            continue;
        }
#if defined(_WIN32)
        l.handle = LoadLibraryW(p.wstring().c_str());
        const std::string err = l.handle == nullptr ? "error " + std::to_string(GetLastError()) : "";
#else
        l.handle = dlopen(p.string().c_str(), RTLD_NOW | RTLD_LOCAL);
        const char* e = l.handle == nullptr ? dlerror() : nullptr;
        const std::string err = e != nullptr ? e : "";
#endif
        if (l.handle != nullptr) {
            log_line("librashader from " + p.string());
            break;
        }
        if (!bare) {
            tried += (tried.empty() ? "" : "; ") + p.string() + ": " + err;
        }
    }
    if (l.handle == nullptr) {
        if (tried.empty()) {
            l.problem = "Shader filters need librashader, which this build does not have. Run Play HALBERD again "
                        "(it now builds it), or use a release download, which comes with it.";
            log_line("librashader is not installed");
            return;
        }
        log_line("librashader did not load (" + tried + ")");
        l.problem = "librashader did not load (" + tried + ").";
#if defined(_WIN32)
        // What it needs that this PC lacks: the release's DLL (tools/
        // librashader.sh's fallback) needs D3DX9; any build the VC++ runtime.
        std::string lacking;
        bool vc = false, dx = false;
        for (const wchar_t* dll : {L"D3DX9_43.dll", L"MSVCP140.dll", L"VCRUNTIME140.dll", L"VCRUNTIME140_1.dll"}) {
            HMODULE h = LoadLibraryW(dll);
            if (h != nullptr) {
                FreeLibrary(h);
                continue;
            }
            const std::wstring w(dll);
            lacking += (lacking.empty() ? "" : ", ") + std::string(w.begin(), w.end());
            (w == L"D3DX9_43.dll" ? dx : vc) = true;
        }
        if (!lacking.empty()) {
            l.problem = "librashader.dll needs " + lacking + ", which this PC does not have.";
            if (dx) {
                l.problem += " Run Play HALBERD again to build a librashader without it, or install Microsoft's "
                             "DirectX End-User Runtime (June 2010).";
            }
            if (vc) {
                l.problem += " Install the Microsoft Visual C++ Redistributable (x64).";
            }
            log_line(l.problem);
        }
#endif
        return;
    }
    if (!symbol(l, "libra_instance_abi_version", l.abi_version) || !symbol(l, "libra_instance_api_version", l.api_version)) {
        return;
    }
    if (l.abi_version() != LIBRASHADER_CURRENT_ABI) {
        l.problem = "librashader's ABI is " + std::to_string(l.abi_version()) + ", HALBERD needs " +
                    std::to_string(LIBRASHADER_CURRENT_ABI);
        return;
    }
    const bool ok = symbol(l, "libra_preset_create", l.preset_create) && symbol(l, "libra_preset_free", l.preset_free) &&
                    symbol(l, "libra_error_write", l.error_write) &&
                    symbol(l, "libra_error_free_string", l.error_free_string) &&
                    symbol(l, "libra_error_free", l.error_free);
    if (!ok) {
        return;
    }
    // Each runtime is optional: a build without one leaves it null.
#if defined(_WIN32)
    l.vk_create = reinterpret_cast<PFN_libra_vk_filter_chain_create_deferred>(
        reinterpret_cast<void*>(GetProcAddress(l.handle, "libra_vk_filter_chain_create_deferred")));
    l.vk_frame = reinterpret_cast<PFN_libra_vk_filter_chain_frame>(
        reinterpret_cast<void*>(GetProcAddress(l.handle, "libra_vk_filter_chain_frame")));
    l.vk_free = reinterpret_cast<PFN_libra_vk_filter_chain_free>(
        reinterpret_cast<void*>(GetProcAddress(l.handle, "libra_vk_filter_chain_free")));
    l.d3d12_create = reinterpret_cast<PFN_libra_d3d12_filter_chain_create_deferred>(
        reinterpret_cast<void*>(GetProcAddress(l.handle, "libra_d3d12_filter_chain_create_deferred")));
    l.d3d12_frame = reinterpret_cast<PFN_libra_d3d12_filter_chain_frame>(
        reinterpret_cast<void*>(GetProcAddress(l.handle, "libra_d3d12_filter_chain_frame")));
    l.d3d12_free = reinterpret_cast<PFN_libra_d3d12_filter_chain_free>(
        reinterpret_cast<void*>(GetProcAddress(l.handle, "libra_d3d12_filter_chain_free")));
#else
    l.vk_create = reinterpret_cast<PFN_libra_vk_filter_chain_create_deferred>(
        dlsym(l.handle, "libra_vk_filter_chain_create_deferred"));
    l.vk_frame = reinterpret_cast<PFN_libra_vk_filter_chain_frame>(dlsym(l.handle, "libra_vk_filter_chain_frame"));
    l.vk_free = reinterpret_cast<PFN_libra_vk_filter_chain_free>(dlsym(l.handle, "libra_vk_filter_chain_free"));
#endif
    l.problem.clear();
    l.ready = true;
    log_line("librashader API " + std::to_string(l.api_version()) + ", ABI " + std::to_string(l.abi_version()));
}

Librashader* library(std::string* why = nullptr) {
    std::call_once(g_lib.once, load_library);
    if (!g_lib.ready) {
        if (why != nullptr) *why = g_lib.problem;
        return nullptr;
    }
    return &g_lib;
}

// librashader's message for `e`, which is freed.
std::string error_text(Librashader& l, libra_error_t e) {
    if (e == nullptr) {
        return {};
    }
    std::string text = "librashader error";
    char* msg = nullptr;
    if (l.error_write(e, &msg) == 0 && msg != nullptr) {
        text = msg;
        l.error_free_string(&msg);
    }
    l.error_free(&e);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}

// A line for the menu out of librashader's message: the compiler's first
// error if there is one, else the message's last part.
std::string short_error(const std::string& text) {
    std::string out = text;
    if (const size_t e = text.find("ERROR: "); e != std::string::npos) {
        out = text.substr(e + 7);
        const size_t end = out.find("\\n");
        if (end != std::string::npos) out = out.substr(0, end);
    } else if (const size_t p = text.rfind("): "); p != std::string::npos) {
        out = text.substr(p + 3);
    }
    if (out.size() > 160) out = out.substr(0, 157) + "...";
    return out;
}

// ------------------------------------------------------------------ presets

struct Catalogue {
    std::mutex mutex;
    std::vector<hf::Preset> lists[2];  // by Kind
    bool scanned = false;
};
Catalogue g_catalogue;

std::vector<fs::path> shipped_dirs() {
    const fs::path exe = halberd::executable_dir();
    return {exe / "filters", exe / ".." / "Resources" / "filters", exe / ".." / "share" / "halberd-recomp" / "filters"};
}

fs::path user_dir() {
    return halberd::options().data_dir / "filters";
}

const char* kind_folder(hf::Kind kind) {
    return kind == hf::Kind::Texture ? "texture" : "screen";
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

uint64_t fnv1a(const void* data, size_t size, uint64_t h = 1469598103934665603ull) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; i++) {
        h = (h ^ p[i]) * 1099511628211ull;
    }
    return h;
}

bool read_text(const fs::path& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// key = value lines of a preset, #reference'd presets first (theirs are
// overridden by the file's own).
void preset_keys(const fs::path& path, std::map<std::string, std::string>& keys, int depth = 0) {
    std::string text;
    if (depth > 8 || !read_text(path, text)) {
        return;
    }
    size_t pos = 0;
    std::vector<std::pair<std::string, std::string>> own;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        auto trim = [](std::string& s) {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
            size_t i = 0;
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++;
            s.erase(0, i);
        };
        trim(line);
        if (line.rfind("#reference", 0) == 0) {
            std::string ref = line.substr(10);
            trim(ref);
            if (ref.size() >= 2 && ref.front() == '"' && ref.back() == '"') ref = ref.substr(1, ref.size() - 2);
            if (!ref.empty()) preset_keys(path.parent_path() / ref, keys, depth + 1);
            continue;
        }
        if (line.empty() || line[0] == '#' || line.rfind("//", 0) == 0) {
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        trim(key);
        trim(value);
        if (!value.empty() && value[0] == '"') {
            const size_t close = value.find('"', 1);
            value = value.substr(1, close == std::string::npos ? std::string::npos : close - 1);
        } else if (const size_t hash = value.find('#'); hash != std::string::npos) {
            value = value.substr(0, hash);
            trim(value);
        }
        own.emplace_back(lower(key), value);
    }
    for (auto& [k, v] : own) keys[k] = v;
}

// How much larger the preset makes an image: its passes' source scales
// multiplied; one that ends at the output's size (viewport) is run at 4x.
int preset_scale(const fs::path& path) {
    std::map<std::string, std::string> keys;
    preset_keys(path, keys);
    auto get = [&](const std::string& k) -> const std::string* {
        auto it = keys.find(k);
        return it == keys.end() ? nullptr : &it->second;
    };
    const std::string* count = get("shaders");
    const int passes = count != nullptr ? std::atoi(count->c_str()) : 0;
    if (passes <= 0 || passes > 64) {
        return 4;
    }
    double scale = 1.0;
    bool fixed = true;
    for (int i = 0; i < passes; i++) {
        const std::string n = std::to_string(i);
        const std::string* type = get("scale_type" + n);
        if (type == nullptr) type = get("scale_type_x" + n);
        if (type == nullptr) {
            if (i == passes - 1) fixed = false;  // the last pass: the output's size
            continue;                            // others: as their source
        }
        const std::string t = lower(*type);
        if (t == "source") {
            const std::string* s = get("scale" + n);
            if (s == nullptr) s = get("scale_x" + n);
            const double v = s != nullptr ? std::atof(s->c_str()) : 1.0;
            if (v > 0.0) scale *= v;
        } else {
            fixed = false;  // viewport or absolute
            break;
        }
    }
    int s = static_cast<int>(std::lround(scale));
    if (!fixed && s < 2) s = 4;
    return std::clamp(s, 1, 8);
}

// "crt-geom-deluxe" -> "CRT Geom Deluxe", "scalefx-9x" -> "ScaleFX 9x".
std::string display_name(const std::string& stem) {
    static const std::pair<const char*, const char*> kWords[] = {
        {"xbrz", "xBRZ"}, {"xbr", "xBR"}, {"scalefx", "ScaleFX"}, {"crt", "CRT"}, {"lcd", "LCD"}, {"ntsc", "NTSC"},
        {"pal", "PAL"}, {"gba", "GBA"}, {"gbc", "GBC"}, {"nds", "NDS"}, {"psp", "PSP"}, {"vhs", "VHS"},
        {"fsr", "FSR"}, {"sabr", "SABR"}, {"hq2x", "HQ2x"}, {"hq3x", "HQ3x"}, {"hq4x", "HQ4x"}, {"aa", "AA"},
        {"fx", "FX"}, {"rgb", "RGB"}, {"bvm", "BVM"}, {"pvm", "PVM"}, {"zfast", "zfast"}, {"2xsai", "2xSaI"},
    };
    std::string out, word;
    auto flush = [&]() {
        if (word.empty()) return;
        std::string w = word;
        const std::string lw = lower(w);
        bool known = false;
        for (const auto& [from, to] : kWords) {
            if (lw == from) {
                w = to;
                known = true;
                break;
            }
        }
        if (!known && std::islower(static_cast<unsigned char>(w[0]))) {
            w[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
        }
        out += (out.empty() ? "" : " ") + w;
        word.clear();
    };
    for (char c : stem) {
        if (c == '-' || c == '_' || c == ' ' || c == '+') {
            flush();
            if (c == '+') out += " +";
        } else {
            word += c;
        }
    }
    flush();
    return out.empty() ? stem : out;
}

void scan_dir(const fs::path& root, bool user, std::map<std::string, hf::Preset>& found) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        return;
    }
    size_t seen = 0;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (++seen > 20000 || it.depth() > 8) {
            if (it.depth() > 8) it.disable_recursion_pending();
            if (seen > 20000) break;
            continue;
        }
        const fs::path& p = it->path();
        if (lower(p.extension().string()) != ".slangp" || !it->is_regular_file(ec)) {
            continue;
        }
        hf::Preset preset;
        preset.id = fs::relative(p, root, ec).generic_string();
        if (ec || preset.id.empty()) {
            ec.clear();
            continue;
        }
        preset.path = p;
        preset.user = user;
        preset.name = display_name(p.stem().string());
        preset.scale = preset_scale(p);
        std::string text;
        read_text(p, text);
        preset.hash = fnv1a(text.data(), text.size(), fnv1a(preset.id.data(), preset.id.size()));
        if (const auto same = found.find(preset.id); same != found.end() && same->second.hash == preset.hash) {
            same->second.path = p;  // (HALBERD's, as put_shipped put it there; its shaders may be the player's by now)
            continue;
        }
        found[preset.id] = std::move(preset);  // the player's own replaces a shipped one
    }
}

// The shipped filters go into the data folder too, so that "Filters Folder"
// shows what the lists do. What the player changed there stays as it is
// (shipped.txt has what was put there); a file that is missing comes back, and
// an update replaces those nobody changed.
void put_shipped() {
    std::error_code ec;
    const fs::path to = user_dir(), list = to / "shipped.txt";
    fs::path from;
    for (const fs::path& d : shipped_dirs()) {
        if (from.empty() && fs::is_directory(d / kind_folder(hf::Kind::Screen), ec)) from = d;
    }
    if (from.empty() || fs::equivalent(from, to, ec)) return;
    std::map<std::string, std::string> put;  // path: hash
    if (std::ifstream f(list, std::ios::binary); f) {
        for (std::string line; std::getline(f, line);) {
            if (const size_t gap = line.find(' '); gap != std::string::npos) put[line.substr(gap + 1)] = line.substr(0, gap);
        }
    }
    const auto hash = [](const std::string& text) { return std::to_string(fnv1a(text.data(), text.size())); };
    std::string now;
    int files = 0;
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code no;
        std::string text, there;
        const std::string name = it->path().lexically_relative(from).generic_string();
        if (!it->is_regular_file(no) || !read_text(it->path(), text)) continue;
        const fs::path at = to / it->path().lexically_relative(from);
        const bool has = read_text(at, there);
        if (has && there != text) {
            const auto was = put.find(name);
            if (was == put.end() || was->second != hash(there)) continue;  // the player's
        }
        if (!has || there != text) {
            fs::create_directories(at.parent_path(), no);
            std::ofstream f(at, std::ios::binary | std::ios::trunc);
            if (!f.write(text.data(), static_cast<std::streamsize>(text.size())).flush()) continue;
            files++;
        }
        now += hash(text) + " " + name + "\n";
    }
    if (files == 0 && !put.empty()) return;
    std::ofstream(list, std::ios::binary | std::ios::trunc) << now;
    log_line(std::to_string(files) + " files put into " + to.string());
}

std::vector<hf::Preset> scan_kind(hf::Kind kind) {
    std::map<std::string, hf::Preset> found;
    for (const fs::path& d : shipped_dirs()) {
        scan_dir(d / kind_folder(kind), false, found);
    }
    scan_dir(user_dir() / kind_folder(kind), true, found);
    std::vector<hf::Preset> list;
    for (auto& [id, p] : found) list.push_back(std::move(p));
    // Same names: told apart by their folder.
    std::map<std::string, int> names;
    for (const hf::Preset& p : list) names[p.name]++;
    for (hf::Preset& p : list) {
        if (names[p.name] > 1) {
            const fs::path parent = fs::path(p.id).parent_path();
            if (!parent.empty()) p.name += " (" + parent.filename().string() + ")";
        }
        if (p.user) p.name += " *";
    }
    std::sort(list.begin(), list.end(), [](const hf::Preset& a, const hf::Preset& b) {
        const std::string la = lower(a.name), lb = lower(b.name);
        return la != lb ? la < lb : a.id < b.id;
    });
    return list;
}

void scan_locked() {
    g_catalogue.lists[0] = scan_kind(hf::Kind::Texture);
    g_catalogue.lists[1] = scan_kind(hf::Kind::Screen);
    g_catalogue.scanned = true;
}

bool find_in(const std::vector<hf::Preset>& list, const std::string& id, hf::Preset& out) {
    for (const hf::Preset& p : list) {
        if (p.id == id) {
            out = p;
            return true;
        }
    }
    // A bare file name: the first preset of that name.
    const std::string name = fs::path(id).filename().string();
    for (const hf::Preset& p : list) {
        if (fs::path(p.id).filename().string() == name) {
            out = p;
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------------ crash guard
//
// A driver can crash on a preset (NVIDIA's did, on a bad image format). While
// a filter's chain is made and its first frames (screen) or textures
// (texture) run, a marker file in the data folder names it; it is removed
// after those, on a failure that was caught, and on a clean exit. A start
// that finds one turns that filter off (and saves that) with a menu note.

constexpr uint64_t kGuardFrames = 120;   // screen: presented frames
constexpr int kGuardTextures = 16;       // texture: textures filtered

std::mutex g_guard_mutex;
std::string g_guard_note[2];  // by Kind, set at the start
std::atomic<bool> g_quitting{false};

fs::path guard_file(hf::Kind kind) {
    return halberd::options().data_dir / (kind == hf::Kind::Texture ? "texture-filter.running" : "screen-filter.running");
}

void guard_arm(hf::Kind kind, const std::string& id) {
    if (g_quitting.load()) return;
    std::ofstream f(guard_file(kind), std::ios::binary | std::ios::trunc);
    f << id << "\n";
}

void guard_clear(hf::Kind kind) {
    std::error_code ec;
    fs::remove(guard_file(kind), ec);
}

// Main thread, at the start: a marker left behind turns its filter off.
void guard_check() {
    halberd::Settings& set = halberd::settings_for_menu();
    const halberd::Settings before = set;
    for (hf::Kind kind : {hf::Kind::Screen, hf::Kind::Texture}) {
        std::string id;
        if (!read_text(guard_file(kind), id)) {
            continue;
        }
        while (!id.empty() && (id.back() == '\n' || id.back() == '\r')) id.pop_back();
        guard_clear(kind);
        std::string& preset = kind == hf::Kind::Screen ? set.screen_filter_preset : set.texture_filter_preset;
        if (preset.empty() || hf::cpu_texture_filter(preset)) {
            continue;
        }
        const char* what = kind == hf::Kind::Screen ? "screen filter" : "2D texture filter";
        log_line(std::string("HALBERD closed while the ") + what + " " + id + " was starting; " + what + " " + preset +
                 " turned off");
        preset.clear();
        std::lock_guard lock(g_guard_mutex);
        g_guard_note[kind == hf::Kind::Texture ? 0 : 1] =
            std::string("The ") + what + " was turned off because HALBERD closed while it was on (" + id +
            "). Choose it again to retry.";
    }
    std::string why;
    if ((set.screen_filter_preset != before.screen_filter_preset ||
         set.texture_filter_preset != before.texture_filter_preset) &&
        !halberd::save_settings_changes(halberd::options().settings_path, before, set, why)) {
        log_line("could not save settings.toml: " + why);
    }
}

// ------------------------------------------------------------------ filter chains

// A librashader filter chain for RT64's graphics API.
struct Chain {
    GraphicsAPI api = GraphicsAPI::Automatic;
    libra_vk_filter_chain_t vk = nullptr;
    VkFormat swap_format = VK_FORMAT_UNDEFINED;  // Vulkan: the swap chain's (see vk_format)
#if defined(_WIN32)
    libra_d3d12_filter_chain_t d3d12 = nullptr;
#endif
    ~Chain() { release(); }
    void release() {
        Librashader* l = library();
        if (l == nullptr) return;
        if (vk != nullptr && l->vk_free != nullptr) l->vk_free(&vk);
        vk = nullptr;
#if defined(_WIN32)
        if (d3d12 != nullptr && l->d3d12_free != nullptr) l->d3d12_free(&d3d12);
        d3d12 = nullptr;
#endif
    }
};

// A texture's VkFormat for librashader. plume fills VulkanTexture::imageFormat
// only for the textures it makes: a swap chain image's stays
// VK_FORMAT_UNDEFINED, and a render pass or view made with that crashed
// NVIDIA's driver (an integer division by zero), so the swap chain's own
// format is taken. VK_FORMAT_UNDEFINED: unknown (the caller skips).
VkFormat vk_format(const Chain& chain, const plume::VulkanTexture* t) {
    return t->imageFormat != VK_FORMAT_UNDEFINED ? t->imageFormat : chain.swap_format;
}

// Why presets cannot run on this API (empty: they can).
std::string api_problem(Librashader& l, GraphicsAPI api) {
    switch (api) {
        case GraphicsAPI::Vulkan:
            return l.vk_create != nullptr ? "" : "this librashader has no Vulkan runtime";
#if defined(_WIN32)
        case GraphicsAPI::D3D12:
            return l.d3d12_create != nullptr ? "" : "this librashader has no Direct3D 12 runtime";
#endif
        case GraphicsAPI::Metal:
            return "not available with Metal yet";
        default:
            return "not available with this graphics API";
    }
}

// Makes `chain` from the preset at `path` on `worker`'s queue: the
// deferred creation records its uploads, which run before it returns.
bool create_chain(Librashader& l, RT64::Application* app, RT64::RenderWorker* worker, const fs::path& path, int frames_in_flight,
                  Chain& chain, std::string& why) {
    why = api_problem(l, app->chosenGraphicsAPI);
    if (!why.empty()) {
        return false;
    }
    libra_shader_preset_t preset = nullptr;
    if (libra_error_t e = l.preset_create(path.string().c_str(), &preset); e != nullptr) {
        why = error_text(l, e);
        return false;
    }
    chain.api = app->chosenGraphicsAPI;
    if (chain.api == GraphicsAPI::Vulkan && app->swapChain != nullptr) {
        chain.swap_format = static_cast<plume::VulkanSwapChain*>(app->swapChain.get())->pickedSurfaceFormat.format;
    }
    plume::RenderCommandList* list = worker->commandList.get();
    list->begin();
    libra_error_t e = nullptr;
    if (chain.api == GraphicsAPI::Vulkan) {
        auto* device = static_cast<plume::VulkanDevice*>(app->device.get());
        auto* queue = static_cast<plume::VulkanCommandQueue*>(worker->commandQueue.get());
        libra_device_vk_t vk = {};
        vk.physical_device = device->physicalDevice;
        vk.instance = device->renderInterface->instance;
        vk.device = device->vk;
        vk.queue = queue->queue->vk;
        vk.entry = vkGetInstanceProcAddr;
        filter_chain_vk_opt_t opt = {};
        opt.version = LIBRASHADER_CURRENT_VERSION;
        opt.frames_in_flight = static_cast<uint32_t>(frames_in_flight);
        e = l.vk_create(&preset, vk, static_cast<plume::VulkanCommandList*>(list)->vk, &opt, &chain.vk);
    }
#if defined(_WIN32)
    else if (chain.api == GraphicsAPI::D3D12) {
        auto* device = static_cast<plume::D3D12Device*>(app->device.get());
        filter_chain_d3d12_opt_t opt = {};
        opt.version = LIBRASHADER_CURRENT_VERSION;
        opt.frames_in_flight = static_cast<uint32_t>(frames_in_flight);
        e = l.d3d12_create(&preset, device->d3d, static_cast<plume::D3D12CommandList*>(list)->d3d, &opt, &chain.d3d12);
        static_cast<plume::D3D12CommandList*>(list)->notifyDescriptorHeapWasChangedExternally();
    }
#endif
    list->end();  // (the creation took the preset, failed or not)
    if (e != nullptr) {
        why = error_text(l, e);
        chain.release();
        return false;
    }
    worker->execute();
    worker->wait();
    return true;
}

// plume's idea of the list's state after librashader recorded into it.
void forget_list_state(GraphicsAPI api, plume::RenderCommandList* list) {
    if (api == GraphicsAPI::Vulkan) {
        auto* vk = static_cast<plume::VulkanCommandList*>(list);
        vk->activeGraphicsPipelineLayout = nullptr;
        vk->activeComputePipelineLayout = nullptr;
    }
#if defined(_WIN32)
    else if (api == GraphicsAPI::D3D12) {
        auto* d3d = static_cast<plume::D3D12CommandList*>(list);
        d3d->notifyDescriptorHeapWasChangedExternally();
        d3d->activeGraphicsPipelineLayout = nullptr;
        d3d->activeGraphicsPipeline = nullptr;
        d3d->activeComputePipelineLayout = nullptr;
        d3d->activeTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    }
#endif
}

// Runs `chain` from `input` (SHADER_READ) into `output` (COLOR_WRITE, left so).
bool run_chain(Librashader& l, Chain& chain, plume::RenderCommandList* list, uint64_t frame, bool clear_history,
               plume::RenderTexture* input, uint32_t in_w, uint32_t in_h, plume::RenderTexture* output, uint32_t out_w,
               uint32_t out_h, const libra_viewport_t& viewport, std::string& why) {
    libra_error_t e = nullptr;
    if (chain.api == GraphicsAPI::Vulkan && chain.vk != nullptr) {
        auto* in = static_cast<plume::VulkanTexture*>(input);
        auto* out = static_cast<plume::VulkanTexture*>(output);
        const VkFormat in_format = vk_format(chain, in), out_format = vk_format(chain, out);
        if (in_format == VK_FORMAT_UNDEFINED || out_format == VK_FORMAT_UNDEFINED || in_w == 0 || in_h == 0 ||
            out_w == 0 || out_h == 0 || viewport.width == 0 || viewport.height == 0) {
            why = "an image of unknown format or no size";
            return false;
        }
        const libra_image_vk_t src = {in->vk, in_format, in_w, in_h};
        const libra_image_vk_t dst = {out->vk, out_format, out_w, out_h};
        frame_vk_opt_t opt = {};
        opt.version = LIBRASHADER_CURRENT_VERSION;
        opt.clear_history = clear_history;
        opt.frame_direction = 1;
        opt.total_subframes = 1;
        opt.current_subframe = 1;
        opt.frames_per_second = 60.0f;
        opt.brightness_nits = 200.0f;
        e = l.vk_frame(&chain.vk, static_cast<plume::VulkanCommandList*>(list)->vk, static_cast<size_t>(frame), src, dst,
                       &viewport, nullptr, &opt);
    }
#if defined(_WIN32)
    else if (chain.api == GraphicsAPI::D3D12 && chain.d3d12 != nullptr) {
        libra_image_d3d12_t src = {};
        src.image_type = LIBRA_D3D12_IMAGE_TYPE_RESOURCE;
        src.handle.resource = static_cast<plume::D3D12Texture*>(input)->d3d;
        libra_image_d3d12_t dst = {};
        dst.image_type = LIBRA_D3D12_IMAGE_TYPE_RESOURCE;
        dst.handle.resource = static_cast<plume::D3D12Texture*>(output)->d3d;
        frame_d3d12_opt_t opt = {};
        opt.version = LIBRASHADER_CURRENT_VERSION;
        opt.clear_history = clear_history;
        opt.frame_direction = 1;
        opt.total_subframes = 1;
        opt.current_subframe = 1;
        opt.frames_per_second = 60.0f;
        opt.brightness_nits = 200.0f;
        e = l.d3d12_frame(&chain.d3d12, static_cast<plume::D3D12CommandList*>(list)->d3d, static_cast<size_t>(frame), src,
                          dst, &viewport, nullptr, &opt);
    }
#endif
    else {
        why = "no filter chain";
        return false;
    }
    forget_list_state(chain.api, list);
    if (e != nullptr) {
        why = error_text(l, e);
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ screen filter

std::unique_ptr<plume::RenderShader> make_shader(plume::RenderDevice* device, plume::RenderShaderFormat format,
                                                 const void* spirv, uint64_t spirv_size, const void* dxil,
                                                 uint64_t dxil_size, const char* entry) {
    if (format == plume::RenderShaderFormat::SPIRV) {
        return device->createShader(spirv, spirv_size, entry, format);
    }
    if (format == plume::RenderShaderFormat::DXIL && dxil != nullptr) {
        return device->createShader(dxil, dxil_size, entry, format);
    }
    return nullptr;
}
#if defined(_WIN32)
#define HF_DXIL(name) name##BlobDXIL, sizeof(name##BlobDXIL)
#else
#define HF_DXIL(name) nullptr, 0
#endif
#define HF_SHADER(device, format, name, entry) \
    make_shader(device, format, name##BlobSPIRV, sizeof(name##BlobSPIRV), HF_DXIL(name), entry)

// A chain being made on its own thread.
struct Loading {
    std::string id;
    std::thread thread;
    std::atomic<bool> done{false};
    std::unique_ptr<RT64::RenderWorker> worker;  // made and destroyed on the present thread
    std::unique_ptr<Chain> chain;                // null when it failed
    std::string why;
};

struct ScreenFilter {
    RT64::Application* app = nullptr;
    bool setup_failed = false;
    std::string id;                // what `chain` was made from
    std::unique_ptr<Chain> chain;
    std::unique_ptr<Loading> loading;
    std::string failed_id;         // a preset that did not work (not retried until chosen again)
    uint64_t frame = 0;
    uint64_t good_frames = 0;      // since `chain` came on (crash guard)
    bool clear_history = true;
    // The source image and its draw.
    plume::RenderDescriptorSetBuilder set_builder;
    std::unique_ptr<plume::RenderDescriptorSet> set;
    std::unique_ptr<plume::RenderPipelineLayout> layout;
    std::unique_ptr<plume::RenderPipeline> pipeline;
    std::unique_ptr<plume::RenderTexture> source;
    std::unique_ptr<plume::RenderFramebuffer> source_fb;
    uint32_t source_w = 0, source_h = 0;
    std::unique_ptr<plume::RenderTexture> copy;  // Direct3D 12: the swap chain image
    uint32_t copy_w = 0, copy_h = 0;
};
ScreenFilter* g_screen = nullptr;
std::mutex g_problem_mutex;
std::string g_screen_problem;
std::string g_texture_problem;

void set_screen_problem(const std::string& why) {
    std::lock_guard lock(g_problem_mutex);
    g_screen_problem = why;
}

bool setup_screen(ScreenFilter& s) {
    plume::RenderDevice* device = s.app->device.get();
    const plume::RenderShaderFormat format = s.app->renderInterface->getCapabilities().shaderFormat;
    plume::RenderDescriptorSetBuilder& b = s.set_builder;
    b.begin();
    b.addTexture(1);
    b.end();
    s.set = b.create(device);
    plume::RenderPipelineLayoutBuilder lb;
    lb.begin();
    lb.addPushConstant(0, 0, sizeof(float) * 8, plume::RenderShaderStageFlag::PIXEL);
    lb.addDescriptorSet(b);
    lb.end();
    s.layout = lb.create(device);
    std::unique_ptr<plume::RenderShader> vs = HF_SHADER(device, format, FilterSourceVS, "VSMain");
    std::unique_ptr<plume::RenderShader> ps = HF_SHADER(device, format, FilterSourcePS, "PSMain");
    if (s.set == nullptr || s.layout == nullptr || vs == nullptr || ps == nullptr) {
        return false;
    }
    plume::RenderGraphicsPipelineDesc desc;
    desc.pipelineLayout = s.layout.get();
    desc.vertexShader = vs.get();
    desc.pixelShader = ps.get();
    desc.renderTargetFormat[0] = plume::RenderFormat::R8G8B8A8_UNORM;
    desc.renderTargetCount = 1;
    desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();  // (the default's factors are not valid Vulkan values)
    s.pipeline = device->createGraphicsPipeline(desc);
    return s.pipeline != nullptr;
}

void finish_loading(ScreenFilter& s) {
    if (s.loading == nullptr || !s.loading->done.load()) {
        return;
    }
    s.loading->thread.join();
    std::unique_ptr<Loading> done = std::move(s.loading);
    const std::string want = halberd::settings().screen_filter_preset;
    if (done->chain == nullptr) {
        log_line("screen filter " + done->id + " could not be loaded: " + done->why);
        s.failed_id = done->id;
        set_screen_problem("Could not load it: " + short_error(done->why));
        guard_clear(hf::Kind::Screen);
    } else if (done->id == want) {
        s.chain = std::move(done->chain);
        s.id = done->id;
        s.frame = 0;
        s.good_frames = 0;
        s.clear_history = true;
        log_line("screen filter on: " + s.id);
        set_screen_problem("");
    }
    done->chain.reset();
    done->worker.reset();
}

void start_loading(ScreenFilter& s, Librashader& l, const hf::Preset& preset) {
    auto job = std::make_unique<Loading>();
    job->id = preset.id;
    job->worker = std::make_unique<RT64::RenderWorker>(s.app->device.get(), "HALBERD filter chain",
                                                        plume::RenderCommandListType::DIRECT);
    Loading* raw = job.get();
    RT64::Application* app = s.app;
    const fs::path path = preset.path;
    guard_arm(hf::Kind::Screen, preset.id);
    raw->thread = std::thread([raw, app, path, &l]() {
        auto chain = std::make_unique<Chain>();
        if (create_chain(l, app, raw->worker.get(), path, 0, *chain, raw->why)) {
            raw->chain = std::move(chain);
        }
        raw->done.store(true);
    });
    s.loading = std::move(job);
    log_line("loading screen filter " + preset.id);
}

// RT64's resolution scale and border setting (screen_shape, once a game frame).
// They are not read from RT64 here: its configuration lock must not be taken
// inside the present loop. After a change of the window's size the thread that
// draws the game holds that lock until every in-between picture is shown.
struct Shape {
    float scale_x, scale_y;
};
std::atomic<Shape> g_shape{Shape{1.0f, 1.0f}};
std::atomic<bool> g_remove_borders{false};

// The picture's place in the window and the source size for it: the game's
// pixels at RT64's internal resolution.
bool picture_rect(ScreenFilter& s, plume::RenderFramebuffer* framebuffer, float rect[4], uint32_t& sw, uint32_t& sh) {
    const RT64::VI& vi = s.app->presentQueue->viHistory.top().vi;
    if (!vi.visible()) {
        return false;
    }
    const Shape shape = g_shape.load(std::memory_order_relaxed);
    hlslpp::float2 res_scale(shape.scale_x, shape.scale_y);
    const bool remove_borders = g_remove_borders.load(std::memory_order_relaxed);
    const halberd::Settings& set = halberd::settings();
    if (set.resolution != halberd::ResolutionMode::Window && set.supersampling > 1) {
        const float k = float(set.supersampling);  // (shown downsampled)
        res_scale = hlslpp::float2(float(res_scale.x) / k, float(res_scale.y) / k);
    }
    plume::RenderViewport vp;
    plume::RenderRect sc;
    RT64::VIRenderer::getViewportAndScissor(s.app->swapChain.get(), vi, res_scale, 1, remove_borders, vp, sc);
    const float W = float(framebuffer->getWidth()), H = float(framebuffer->getHeight());
    const float x0 = std::clamp(float(sc.left), 0.0f, W), x1 = std::clamp(float(sc.right), 0.0f, W);
    const float y0 = std::clamp(float(sc.top), 0.0f, H), y1 = std::clamp(float(sc.bottom), 0.0f, H);
    if (x1 - x0 < 1.0f || y1 - y0 < 1.0f || vp.width <= 0.0f || vp.height <= 0.0f) {
        return false;
    }
    const hlslpp::float2 sd = remove_borders ? hlslpp::float2(vi.fbSize()) : hlslpp::float2(320.0f, 240.0f);
    const hlslpp::float4 view = vi.viewRectangle() * sd.xyxy;
    const double px_w = double(vp.width) / (double(float(view.z)) * double(float(res_scale.x)));  // window pixels per game pixel
    const double px_h = double(vp.height) / (double(float(view.w)) * double(float(res_scale.y)));
    if (!(px_w > 0.0) || !(px_h > 0.0)) {
        return false;
    }
    rect[0] = x0;
    rect[1] = y0;
    rect[2] = x1 - x0;
    rect[3] = y1 - y0;
    sw = uint32_t(std::clamp(std::lround(rect[2] / px_w), 1L, long(rect[2])));
    sh = uint32_t(std::clamp(std::lround(rect[3] / px_h), 1L, long(rect[3])));
    return true;
}

void draw_screen(ScreenFilter& s, Librashader& l, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer) {
    float rect[4];
    uint32_t sw = 0, sh = 0;
    if (!picture_rect(s, framebuffer, rect, sw, sh)) {
        return;
    }
    plume::RenderDevice* device = s.app->device.get();
    const GraphicsAPI api = s.chain->api;
    const uint32_t W = framebuffer->getWidth(), H = framebuffer->getHeight();
    plume::RenderTexture* swap = nullptr;
    if (api == GraphicsAPI::Vulkan) {
        auto* fb = static_cast<plume::VulkanFramebuffer*>(framebuffer);
        if (!fb->colorAttachments.empty()) swap = const_cast<plume::VulkanTexture*>(fb->colorAttachments[0]);
    }
#if defined(_WIN32)
    else if (api == GraphicsAPI::D3D12) {
        auto* fb = static_cast<plume::D3D12Framebuffer*>(framebuffer);
        if (!fb->colorTargets.empty()) swap = const_cast<plume::D3D12Texture*>(fb->colorTargets[0]);
    }
#endif
    if (swap == nullptr || W == 0 || H == 0 || sw == 0 || sh == 0) {
        return;
    }
    if (api == GraphicsAPI::Vulkan &&
        vk_format(*s.chain, static_cast<plume::VulkanTexture*>(swap)) == VK_FORMAT_UNDEFINED) {
        set_screen_problem("Not shown: the window's image format is unknown.");
        return;
    }
    if (s.source == nullptr || s.source_w != sw || s.source_h != sh) {
        s.source_fb.reset();
        s.source = device->createTexture(plume::RenderTextureDesc::ColorTarget(sw, sh, plume::RenderFormat::R8G8B8A8_UNORM));
        if (s.source == nullptr) return;
        const plume::RenderTexture* target = s.source.get();
        s.source_fb = device->createFramebuffer(plume::RenderFramebufferDesc(&target, 1));
        s.source_w = sw;
        s.source_h = sh;
        s.clear_history = true;
    }
    // What the source draw reads: the swap chain image, or on D3D12 a copy.
    plume::RenderTexture* picture = swap;
    if (api != GraphicsAPI::Vulkan) {
        if (s.copy == nullptr || s.copy_w != W || s.copy_h != H) {
            plume::RenderFormat format = plume::RenderFormat::B8G8R8A8_UNORM;
#if defined(_WIN32)
            format = static_cast<plume::D3D12Texture*>(swap)->desc.format;
#endif
            s.copy = device->createTexture(plume::RenderTextureDesc::Texture2D(W, H, 1, format));
            s.copy_w = W;
            s.copy_h = H;
        }
        if (s.copy == nullptr) return;
        list->barriers(plume::RenderBarrierStage::COPY,
                       {plume::RenderTextureBarrier(swap, plume::RenderTextureLayout::COPY_SOURCE),
                        plume::RenderTextureBarrier(s.copy.get(), plume::RenderTextureLayout::COPY_DEST)});
        list->copyTexture(s.copy.get(), swap);
        picture = s.copy.get();
    }
    list->barriers(plume::RenderBarrierStage::GRAPHICS,
                   {plume::RenderTextureBarrier(picture, plume::RenderTextureLayout::SHADER_READ),
                    plume::RenderTextureBarrier(s.source.get(), plume::RenderTextureLayout::COLOR_WRITE)});
    s.set->setTexture(0, picture, plume::RenderTextureLayout::SHADER_READ);
    list->setFramebuffer(s.source_fb.get());
    list->setViewports(plume::RenderViewport(0.0f, 0.0f, float(sw), float(sh)));
    list->setScissors(plume::RenderRect(0, 0, int32_t(sw), int32_t(sh)));
    list->setPipeline(s.pipeline.get());
    list->setGraphicsPipelineLayout(s.layout.get());
    list->setGraphicsDescriptorSet(s.set.get(), 0);
    list->setVertexBuffers(0, nullptr, 0, nullptr);
    const float push[8] = {rect[0], rect[1], rect[2], rect[3], float(sw), float(sh), float(W), float(H)};
    list->setGraphicsPushConstants(0, push);
    list->drawInstanced(3, 1, 0, 0);
    list->barriers(plume::RenderBarrierStage::GRAPHICS,
                   {plume::RenderTextureBarrier(s.source.get(), plume::RenderTextureLayout::SHADER_READ),
                    plume::RenderTextureBarrier(swap, plume::RenderTextureLayout::COLOR_WRITE)});
    const libra_viewport_t viewport = {rect[0], rect[1], uint32_t(std::lround(rect[2])), uint32_t(std::lround(rect[3]))};
    std::string why;
    const bool ok = run_chain(l, *s.chain, list, s.frame++, s.clear_history, s.source.get(), sw, sh, swap, W, H,
                              viewport, why);
    s.clear_history = false;
    // Back to the swap chain image for the menu, the whole of it.
    list->setFramebuffer(framebuffer);
    list->setViewports(plume::RenderViewport(0.0f, 0.0f, float(W), float(H)));
    list->setScissors(plume::RenderRect(0, 0, int32_t(W), int32_t(H)));
    if (!ok) {
        log_line("screen filter " + s.id + " failed: " + why + "; off");
        s.failed_id = s.id;
        set_screen_problem("It failed: " + short_error(why));
        s.chain.reset();
        s.id.clear();
        guard_clear(hf::Kind::Screen);
    } else if (++s.good_frames == kGuardFrames) {
        guard_clear(hf::Kind::Screen);
    }
}

// ------------------------------------------------------------------ texture filter queue

// The texture worker's queue, made on the present thread when it asks.
std::mutex g_tex_worker_mutex;
std::condition_variable g_tex_worker_cv;
bool g_tex_worker_wanted = false;
std::unique_ptr<RT64::RenderWorker> g_tex_worker;
RT64::Application* g_tex_worker_app = nullptr;

void serve_texture_worker(RT64::Application* app) {
    std::lock_guard lock(g_tex_worker_mutex);
    if (g_tex_worker_wanted && g_tex_worker == nullptr) {
        g_tex_worker = std::make_unique<RT64::RenderWorker>(app->device.get(), "HALBERD texture filter",
                                                            plume::RenderCommandListType::DIRECT);
        g_tex_worker_app = app;
        g_tex_worker_cv.notify_all();
    }
}

}  // namespace

// ------------------------------------------------------------------ public

fs::path hf::user_folder() {
    std::error_code ec;
    fs::create_directories(user_dir() / kind_folder(Kind::Texture), ec);
    fs::create_directories(user_dir() / kind_folder(Kind::Screen), ec);
    return user_dir();
}

void hf::quitting() {
    g_quitting.store(true);
    guard_clear(Kind::Screen);
    guard_clear(Kind::Texture);
}

std::string hf::guard_note(Kind kind) {
    std::lock_guard lock(g_guard_mutex);
    return g_guard_note[kind == Kind::Texture ? 0 : 1];
}

void hf::load() {
    guard_check();
    user_folder();
    put_shipped();
    {
        std::lock_guard lock(g_catalogue.mutex);
        scan_locked();
        log_line(std::to_string(g_catalogue.lists[0].size()) + " texture and " + std::to_string(g_catalogue.lists[1].size()) +
                 " screen presets (" + user_dir().string() + " and the shipped folder)");
    }
    const halberd::Settings& s = halberd::settings();
    Preset p;
    if (!s.screen_filter_preset.empty()) {
        log_line("screen filter: " + s.screen_filter_preset +
                 (find(Kind::Screen, s.screen_filter_preset, p) ? "" : " (not found)"));
    }
    if (!s.texture_filter_preset.empty() && !cpu_texture_filter(s.texture_filter_preset)) {
        log_line("2D texture filter: " + s.texture_filter_preset +
                 (find(Kind::Texture, s.texture_filter_preset, p) ? "" : " (not found)"));
    }
}

std::vector<hf::Preset> hf::presets(Kind kind) {
    std::lock_guard lock(g_catalogue.mutex);
    if (!g_catalogue.scanned) scan_locked();
    return g_catalogue.lists[kind == Kind::Texture ? 0 : 1];
}

void hf::rescan() {
    std::lock_guard lock(g_catalogue.mutex);
    scan_locked();
}

bool hf::find(Kind kind, const std::string& id, Preset& out) {
    if (id.empty()) return false;
    std::lock_guard lock(g_catalogue.mutex);
    if (!g_catalogue.scanned) scan_locked();
    const int own = kind == Kind::Texture ? 0 : 1;
    return find_in(g_catalogue.lists[own], id, out) || find_in(g_catalogue.lists[1 - own], id, out);
}

bool hf::check() {
    std::string why;
    Librashader* l = library(&why);
    if (l == nullptr) {
        fprintf(stderr, "[halberd] filters check failed: %s\n", why.c_str());
        return false;
    }
    int shipped = 0, bad = 0;
    std::vector<Preset> all = presets(Kind::Texture);
    for (const Preset& p : presets(Kind::Screen)) all.push_back(p);
    for (const Preset& p : all) {
        if (p.user) continue;
        shipped++;
        libra_shader_preset_t preset = nullptr;
        if (libra_error_t e = l->preset_create(p.path.string().c_str(), &preset); e != nullptr) {
            fprintf(stderr, "[halberd] filters check: %s: %s\n", p.id.c_str(), error_text(*l, e).c_str());
            bad++;
        } else {
            l->preset_free(&preset);
        }
    }
    fprintf(stdout, "[halberd] filters check: %d of %d shipped presets read; runtimes:%s%s\n", shipped - bad, shipped,
            l->vk_create != nullptr ? " Vulkan" : "",
#if defined(_WIN32)
            l->d3d12_create != nullptr ? " Direct3D 12" : ""
#else
            ""
#endif
    );
    if (shipped == 0 || bad != 0) {
        fprintf(stderr, "[halberd] filters check failed\n");
        return false;
    }
    fprintf(stdout, "[halberd] filters check passed\n");
    return true;
}

void hf::screen_shape(RT64::Application* app) {
    if (halberd::settings().screen_filter_preset.empty()) return;
    RT64::SharedQueueResources& shared = *app->sharedQueueResources;
    std::lock_guard lock(shared.configurationMutex);
    g_shape.store({float(shared.resolutionScale.x), float(shared.resolutionScale.y)}, std::memory_order_relaxed);
    g_remove_borders.store(shared.enhancementConfig.presentation.removeBlackBorders, std::memory_order_relaxed);
}

void hf::screen_present(RT64::Application* app, plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer) {
    serve_texture_worker(app);
    const std::string want = halberd::settings().screen_filter_preset;
    ScreenFilter* s = g_screen;
    if (want.empty() && s == nullptr) {
        set_screen_problem("");
        return;
    }
    if (s == nullptr) {
        s = g_screen = new ScreenFilter();
        s->app = app;
    }
    finish_loading(*s);
    if (want != s->id && s->chain != nullptr) {
        s->chain.reset();  // (the frames that used it have finished: RT64 waits for each)
        s->id.clear();
        if (want.empty()) log_line("screen filter off");
    }
    if (want.empty()) {
        s->failed_id.clear();
        set_screen_problem("");
        return;
    }
    if (want != s->failed_id && s->failed_id.size() != 0) {
        s->failed_id.clear();
    }
    if (want == s->failed_id) {
        return;
    }
    std::string why;
    Librashader* l = library(&why);
    if (l == nullptr) {
        set_screen_problem(why);
        return;
    }
    if (const std::string p = api_problem(*l, app->chosenGraphicsAPI); !p.empty()) {
        set_screen_problem("ScreenFilter filters are " + p + ".");
        return;
    }
    if (s->setup_failed) {
        return;
    }
    if (s->pipeline == nullptr && !setup_screen(*s)) {
        s->setup_failed = true;
        log_line("the screen filter's source draw could not be set up; screen filters off");
        set_screen_problem("Could not set up the screen filter on this GPU.");
        return;
    }
    if (s->chain == nullptr) {
        if (s->loading == nullptr) {
            Preset preset;
            if (!find(Kind::Screen, want, preset)) {
                set_screen_problem("Not found in the filters folders.");
                return;
            }
            start_loading(*s, *l, preset);
            set_screen_problem("Loading...");
        }
        return;  // shown as it is until the chain is ready
    }
    if (list == nullptr || framebuffer == nullptr) {
        return;
    }
    draw_screen(*s, *l, list, framebuffer);
}

void hf::screen_shutdown() {
    ScreenFilter* s = g_screen;
    if (s != nullptr) {
        if (s->loading != nullptr && s->loading->thread.joinable()) {
            s->loading->thread.join();
        }
        delete s;
        g_screen = nullptr;
    }
    guard_clear(Kind::Screen);  // a clean exit
    std::lock_guard lock(g_tex_worker_mutex);
    g_tex_worker.reset();
    g_tex_worker_wanted = false;
}

std::string hf::screen_problem() {
    std::lock_guard lock(g_problem_mutex);
    return g_screen_problem;
}

std::string hf::texture_problem() {
    std::lock_guard lock(g_problem_mutex);
    return g_texture_problem;
}

// ------------------------------------------------------------------ ImageFilter

namespace {

// `texture` (COPY_SOURCE, RGBA8) into `buffer`, rows `pitch` bytes apart:
// plume copies buffers into textures only, so this is each API's own.
void copy_to_buffer(GraphicsAPI api, plume::RenderCommandList* list, plume::RenderTexture* texture,
                    plume::RenderBuffer* buffer, uint32_t w, uint32_t h, uint32_t pitch) {
    if (api == GraphicsAPI::Vulkan) {
        VkCommandBuffer cmd = static_cast<plume::VulkanCommandList*>(list)->vk;
        VkBufferImageCopy region = {};
        region.bufferRowLength = pitch / 4;
        region.bufferImageHeight = h;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {w, h, 1};
        vkCmdCopyImageToBuffer(cmd, static_cast<plume::VulkanTexture*>(texture)->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               static_cast<plume::VulkanBuffer*>(buffer)->vk, 1, &region);
        VkMemoryBarrier host = {};
        host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0,
                             nullptr);
    }
#if defined(_WIN32)
    else if (api == GraphicsAPI::D3D12) {
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = static_cast<plume::D3D12Buffer*>(buffer)->d3d;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = w;
        dst.PlacedFootprint.Footprint.Height = h;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = pitch;
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = static_cast<plume::D3D12Texture*>(texture)->d3d;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        static_cast<plume::D3D12CommandList*>(list)->d3d->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }
#endif
}

}  // namespace

struct hf::ImageFilter::Impl {
    Librashader* lib = nullptr;
    RT64::Application* app = nullptr;
    RT64::RenderWorker* worker = nullptr;
    Chain chain;
    bool open = false;
    std::unique_ptr<plume::RenderTexture> input, output;
    uint32_t in_w = 0, in_h = 0, out_w = 0, out_h = 0;
    std::unique_ptr<plume::RenderBuffer> upload, readback;
    uint64_t upload_size = 0, readback_size = 0;
    int good = 0;          // textures filtered since open (crash guard)
    bool guarded = false;  // the marker is down
};

hf::ImageFilter::ImageFilter() : impl_(std::make_unique<Impl>()) {}
hf::ImageFilter::~ImageFilter() {
    close();
}

namespace {
void set_texture_problem(const std::string& why) {
    std::lock_guard lock(g_problem_mutex);
    g_texture_problem = why;
}
}  // namespace

bool hf::ImageFilter::open(RT64::Application* app, const Preset& preset, std::string& why) {
    close();
    Impl& m = *impl_;
    m.lib = library(&why);
    if (m.lib == nullptr) {
        set_texture_problem(why);
        return false;
    }
    if (why = api_problem(*m.lib, app->chosenGraphicsAPI); !why.empty()) {
        set_texture_problem("Shader presets are " + why + "; xBRZ (CPU) works everywhere.");
        return false;
    }
    {
        std::unique_lock lock(g_tex_worker_mutex);
        g_tex_worker_wanted = true;
        if (!g_tex_worker_cv.wait_for(lock, std::chrono::seconds(5), [] { return g_tex_worker != nullptr; })) {
            why = "no GPU queue yet";
            return false;
        }
        m.worker = g_tex_worker.get();
    }
    m.app = app;
    guard_arm(Kind::Texture, preset.id);
    m.guarded = true;
    m.good = 0;
    if (!create_chain(*m.lib, app, m.worker, preset.path, 1, m.chain, why)) {
        set_texture_problem("Could not load it: " + short_error(why));
        guard_clear(Kind::Texture);
        m.guarded = false;
        return false;
    }
    set_texture_problem("");
    m.open = true;
    return true;
}

void hf::ImageFilter::close() {
    Impl& m = *impl_;
    if (m.guarded) {
        guard_clear(Kind::Texture);
        m.guarded = false;
    }
    m.chain.release();
    m.input.reset();
    m.output.reset();
    m.upload.reset();
    m.readback.reset();
    m.in_w = m.in_h = m.out_w = m.out_h = 0;
    m.upload_size = m.readback_size = 0;
    m.open = false;
}

bool hf::ImageFilter::run(const uint8_t* rgba, int w, int h, int scale, std::vector<uint8_t>& out, std::string& why) {
    Impl& m = *impl_;
    if (!m.open || w <= 0 || h <= 0 || scale <= 0) {
        why = "not open";
        return false;
    }
    plume::RenderDevice* device = m.app->device.get();
    const uint32_t iw = uint32_t(w), ih = uint32_t(h), ow = iw * uint32_t(scale), oh = ih * uint32_t(scale);
    const plume::RenderFormat format = plume::RenderFormat::R8G8B8A8_UNORM;
    if (m.input == nullptr || m.in_w != iw || m.in_h != ih) {
        m.input = device->createTexture(plume::RenderTextureDesc::Texture2D(iw, ih, 1, format));
        m.in_w = iw;
        m.in_h = ih;
    }
    if (m.output == nullptr || m.out_w != ow || m.out_h != oh) {
        m.output = device->createTexture(plume::RenderTextureDesc::ColorTarget(ow, oh, format));
        m.out_w = ow;
        m.out_h = oh;
    }
    const uint32_t in_pitch = (iw * 4 + 255) & ~255u, out_pitch = (ow * 4 + 255) & ~255u;
    if (m.upload == nullptr || m.upload_size < uint64_t(in_pitch) * ih) {
        m.upload_size = uint64_t(in_pitch) * ih;
        m.upload = device->createBuffer(plume::RenderBufferDesc::UploadBuffer(m.upload_size));
    }
    if (m.readback == nullptr || m.readback_size < uint64_t(out_pitch) * oh) {
        m.readback_size = uint64_t(out_pitch) * oh;
        m.readback = device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(m.readback_size));
    }
    if (m.input == nullptr || m.output == nullptr || m.upload == nullptr || m.readback == nullptr) {
        why = "out of GPU memory";
        return false;
    }
    uint8_t* up = static_cast<uint8_t*>(m.upload->map());
    for (uint32_t y = 0; y < ih; y++) {
        std::memcpy(up + size_t(y) * in_pitch, rgba + size_t(y) * iw * 4, size_t(iw) * 4);
    }
    m.upload->unmap();
    plume::RenderCommandList* list = m.worker->commandList.get();
    list->begin();
    list->barriers(plume::RenderBarrierStage::COPY, plume::RenderTextureBarrier(m.input.get(), plume::RenderTextureLayout::COPY_DEST));
    list->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(m.input.get()),
                            plume::RenderTextureCopyLocation::PlacedFootprint(m.upload.get(), format, iw, ih, 1, in_pitch / 4));
    list->barriers(plume::RenderBarrierStage::GRAPHICS,
                   {plume::RenderTextureBarrier(m.input.get(), plume::RenderTextureLayout::SHADER_READ),
                    plume::RenderTextureBarrier(m.output.get(), plume::RenderTextureLayout::COLOR_WRITE)});
    const libra_viewport_t viewport = {0.0f, 0.0f, ow, oh};
    const bool ok = run_chain(*m.lib, m.chain, list, 0, true, m.input.get(), iw, ih, m.output.get(), ow, oh, viewport, why);
    list->barriers(plume::RenderBarrierStage::COPY, plume::RenderTextureBarrier(m.output.get(), plume::RenderTextureLayout::COPY_SOURCE));
    copy_to_buffer(m.chain.api, list, m.output.get(), m.readback.get(), ow, oh, out_pitch);
    list->end();
    m.worker->execute();
    m.worker->wait();
    if (!ok) {
        return false;
    }
    out.resize(size_t(ow) * oh * 4);
    const uint8_t* rb = static_cast<const uint8_t*>(m.readback->map());
    for (uint32_t y = 0; y < oh; y++) {
        std::memcpy(out.data() + size_t(y) * ow * 4, rb + size_t(y) * out_pitch, size_t(ow) * 4);
    }
    m.readback->unmap();
    if (m.guarded && ++m.good == kGuardTextures) {
        guard_clear(Kind::Texture);
        m.guarded = false;
    }
    return true;
}
