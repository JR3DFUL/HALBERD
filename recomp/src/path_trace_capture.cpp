// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, the capture (path_trace.hpp).
//
// Before RT64 reads a task (send_dl), its display list is walked as the RSP
// would walk it, F3DEX2 and S2DEX2 (the game switches with gSPLoadUcodeL),
// and the frame's 3D scene is rebuilt from it:
//   - matrices: Kirby's cameras multiply the look-at into the projection
//     (MTX_TYPE_LOOKAT, src/main/render.c func_800171E0), so the modelview
//     takes a model to the world: positions and normals come out in world
//     space, and the projection is the view's clip_from_world. Directional
//     lights are in that space too (F3DEX2 brings them to the model).
//   - vertices are lit as the RSP lights them (G_LIGHTING: the colour bytes
//     are the normal); the others keep their colour, with the face normal;
//   - textures: TMEM is emulated (LOADBLOCK with its odd-line swap,
//     LOADTILE, LOADTLUT) and the tile a triangle samples is decoded from
//     it, cached by a hash of what it reads, across frames;
//   - the combiner gives the constant the texel is multiplied by, whether the
//     texel and the shade are used at all (evaluated with them at 0 and 1);
//   - the scene: z-buffered, opaque or alpha-tested triangles drawn into the
//     320-wide frame by the perspective view (projection x, y, w rows and
//     viewport) that draws the most of them. What another view, a texture or fill
//     rectangle or an S2DEX object draws after the scene started goes into
//     the overlay mask (texture rectangles by their texels' alpha);
//   - each vertex's world position the frame before: a G_VTX load is matched
//     with the same load (address, and how many loads of it came before) of
//     the last frame;
//   - lit materials carry the game's lights without their direction (the
//     tracer's stand-in for the shading it divides out); the light's colour
//     and the backdrop's (what is drawn behind the scene before it starts,
//     rectangles or another view's triangles) go with the frame.
// HALBERD_PT_STATS=1 logs counts and time every 60 frames;
// HALBERD_PT_DUMP=<n>[,<n>...] ray-casts captured frame n on the CPU, mapped
// to the window as RT64 maps the 4:3 picture, into HALBERD_PT_DUMP_DIR
// (pt_<n>.ppm, its overlay pt_<n>_overlay.pgm): the alignment check.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "halberd.hpp"
#include "path_trace.hpp"
#include "settings.hpp"

bool halberd::pt::enabled() {
    return settings().path_tracing;
}

namespace {

using namespace halberd::pt;
using Clock = std::chrono::steady_clock;

inline uint32_t rd32(const uint8_t* r, uint32_t a) {
    return *reinterpret_cast<const uint32_t*>(r + (a & 0x00FFFFFC));
}
inline uint16_t rd16(const uint8_t* r, uint32_t a) {
    return *reinterpret_cast<const uint16_t*>(r + ((a & 0x00FFFFFE) ^ 2));
}
inline uint8_t rd8(const uint8_t* r, uint32_t a) {
    return r[(a & 0x00FFFFFF) ^ 3];
}

constexpr uint32_t kLimit = 0x01000000;  // lists and data past this are not followed (border_zoom.cpp)

// F3DEX2 numbering.
constexpr uint8_t kOpVtx = 0x01, kOpModifyVtx = 0x02, kOpBranchZ = 0x04;
constexpr uint8_t kOpTri1 = 0x05, kOpTri2 = 0x06, kOpQuad = 0x07;
constexpr uint8_t kOpTexture = 0xD7, kOpPopMtx = 0xD8, kOpGeometryMode = 0xD9, kOpMtx = 0xDA;
constexpr uint8_t kOpMoveWord = 0xDB, kOpMoveMem = 0xDC, kOpLoadUcode = 0xDD, kOpDl = 0xDE, kOpEndDl = 0xDF;
constexpr uint8_t kOpRdpHalf1 = 0xE1, kOpSetOtherModeL = 0xE2, kOpSetOtherModeH = 0xE3;
constexpr uint8_t kOpSpecial1 = 0xD5;
constexpr uint8_t kOpTexRect = 0xE4, kOpTexRectFlip = 0xE5, kOpSetScissor = 0xED, kOpRdpSetOtherMode = 0xEF;
constexpr uint8_t kOpLoadTlut = 0xF0, kOpRdpHalf2 = 0xF1, kOpSetTileSize = 0xF2, kOpLoadBlock = 0xF3;
constexpr uint8_t kOpLoadTile = 0xF4, kOpSetTile = 0xF5, kOpFillRect = 0xF6, kOpSetFogColor = 0xF8;
constexpr uint8_t kOpSetBlendColor = 0xF9, kOpSetPrimColor = 0xFA, kOpSetEnvColor = 0xFB, kOpSetCombine = 0xFC;
constexpr uint8_t kOpSetTImg = 0xFD, kOpSetZImg = 0xFE, kOpSetCImg = 0xFF;
// S2DEX2 numbering (where it differs).
constexpr uint8_t kObjRectangle = 0x01, kObjSprite = 0x02, kObjLdtxSprite = 0x06, kObjLdtxRect = 0x07;
constexpr uint8_t kObjLdtxRectR = 0x08, kBg1Cyc = 0x09, kBgCopy = 0x0A, kObjRectangleR = 0xDA, kObjMoveMem = 0xDC;

constexpr uint32_t kMvViewport = 8, kMvLight = 10, kMvMatrix = 14;          // G_MOVEMEM
constexpr uint32_t kMwFog = 0x08;  // G_MOVEWORD
constexpr uint32_t kMwMatrix = 0, kMwForceMtx = 0x0C, kMwNumLight = 2, kMwSegment = 6, kMwLightCol = 0x0A;  // G_MOVEWORD

// Geometry mode (F3DEX2).
constexpr uint32_t kGFog = 0x10000, kGCullBoth = 0x600;
constexpr uint32_t kGZBuffer = 0x1, kGCullBack = 0x400, kGLighting = 0x20000, kGTexGen = 0x40000;
// Othermode L.
constexpr uint32_t kAcMask = 3, kAcThreshold = 1, kZCmp = 0x10, kZUpd = 0x20, kCvgXAlpha = 0x1000;
constexpr uint32_t kForceBl = 0x4000, kZModeMask = 0xC00, kZModeXlu = 0x800, kZModeDec = 0xC00;

// -------------------------------------------------------------------- matrices
struct M4 {
    float m[4][4];  // row vectors, v' = v * M, as the N64 keeps them
};

M4 identity() {
    M4 r{};
    for (int i = 0; i < 4; i++) r.m[i][i] = 1.0f;
    return r;
}

M4 mul(const M4& a, const M4& b) {  // a, then b
    M4 r;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
        }
    }
    return r;
}

bool invert(const M4& in, M4& out) {
    double a[4][8];
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            a[i][j] = in.m[i][j];
            a[i][j + 4] = i == j ? 1.0 : 0.0;
        }
    }
    for (int c = 0; c < 4; c++) {
        int p = c;
        for (int r = c + 1; r < 4; r++) {
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        }
        if (std::fabs(a[p][c]) < 1e-12) return false;
        if (p != c) {
            for (int j = 0; j < 8; j++) std::swap(a[p][j], a[c][j]);
        }
        const double d = 1.0 / a[c][c];
        for (int j = 0; j < 8; j++) a[c][j] *= d;
        for (int r = 0; r < 4; r++) {
            if (r == c || a[r][c] == 0.0) continue;
            const double f = a[r][c];
            for (int j = 0; j < 8; j++) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) out.m[i][j] = float(a[i][j + 4]);
    }
    return true;
}

// The fixed-point Mtx: 16 integer halves, then 16 fraction halves.
M4 read_mtx(const uint8_t* rdram, uint32_t a) {
    M4 r;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            const uint32_t hi = rd16(rdram, a + (i * 4 + j) * 2);
            const uint32_t lo = rd16(rdram, a + 32 + (i * 4 + j) * 2);
            r.m[i][j] = float(int32_t((hi << 16) | lo)) * (1.0f / 65536.0f);
        }
    }
    return r;
}

inline void xform_point(const M4& m, float x, float y, float z, float out[3]) {
    for (int j = 0; j < 3; j++) out[j] = x * m.m[0][j] + y * m.m[1][j] + z * m.m[2][j] + m.m[3][j];
}
inline void xform4(const M4& m, float x, float y, float z, float out[4]) {
    for (int j = 0; j < 4; j++) out[j] = x * m.m[0][j] + y * m.m[1][j] + z * m.m[2][j] + m.m[3][j];
}
inline void normalize3(float v[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-20f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

// 0xAABBGGRR from the RDP's 0xRRGGBBAA.
inline uint32_t abgr(uint32_t rgba) {
    return ((rgba >> 24) & 0xFF) | (((rgba >> 16) & 0xFF) << 8) | (((rgba >> 8) & 0xFF) << 16) | ((rgba & 0xFF) << 24);
}

// -------------------------------------------------------------------- textures
struct Tile {
    uint8_t fmt = 0, siz = 0, pal = 0, cms = 0, cmt = 0, masks = 0, maskt = 0, shifts = 0, shiftt = 0;
    uint16_t line = 0, tmem = 0;
    uint16_t uls = 0, ult = 0, lrs = 0, lrt = 0;  // 10.2
};

// The texture a tile shows, as decoded: size and wrap from the tile.
struct TileShape {
    int w = 1, h = 1;
    Wrap ws = Wrap::Clamp, wt = Wrap::Clamp;
};

void tile_axis(int lo, int hi, int mask, int cm, int& size, Wrap& wrap) {
    const int tile = std::max(1, ((hi - lo) >> 2) + 1);
    const int m = mask != 0 ? 1 << std::min(mask, 10) : 0;
    if (m == 0) {
        size = std::min(tile, 1024);
        wrap = Wrap::Clamp;
    } else if ((cm & 2) != 0 && tile <= m) {
        size = tile;
        wrap = Wrap::Clamp;
    } else {
        size = m;
        wrap = (cm & 1) != 0 ? Wrap::Mirror : Wrap::Repeat;
    }
}

TileShape shape_of(const Tile& t) {
    TileShape s;
    tile_axis(t.uls, t.lrs, t.masks, t.cms, s.w, s.ws);
    tile_axis(t.ult, t.lrt, t.maskt, t.cmt, s.h, s.wt);
    return s;
}

// TMEM, 4 KB, kept like RDRAM: native 32-bit words (byte address ^ 3).
struct Tmem {
    alignas(8) uint8_t b[4096] = {};
    uint8_t get8(uint32_t a) const { return b[(a & 0xFFF) ^ 3]; }
    void set8(uint32_t a, uint8_t v) { b[(a & 0xFFF) ^ 3] = v; }
    uint16_t get16(uint32_t a) const { return *reinterpret_cast<const uint16_t*>(b + ((a & 0xFFE) ^ 2)); }
    void set16(uint32_t a, uint16_t v) { *reinterpret_cast<uint16_t*>(b + ((a & 0xFFE) ^ 2)) = v; }
    uint32_t& word(uint32_t a) { return *reinterpret_cast<uint32_t*>(b + (a & 0xFFC)); }
};

inline uint32_t expand5(uint32_t v) {
    return (v << 3) | (v >> 2);
}
inline uint32_t rgba16_abgr(uint16_t c) {
    const uint32_t r = expand5(c >> 11), g = expand5((c >> 6) & 31), b = expand5((c >> 1) & 31);
    return r | (g << 8) | (b << 16) | ((c & 1) ? 0xFF000000u : 0u);
}
inline uint32_t ia16_abgr(uint16_t c) {
    const uint32_t i = c >> 8;
    return i | (i << 8) | (i << 16) | (uint32_t(c & 0xFF) << 24);
}
inline uint32_t ia_abgr(uint32_t i, uint32_t a) {
    return i | (i << 8) | (i << 16) | (a << 24);
}

// tlut: othermode H TLUT type, 0 none, 2 RGBA16, 3 IA16.
void decode_tile(const Tmem& tm, const Tile& t, const TileShape& s, int tlut, std::vector<uint32_t>& out) {
    out.resize(size_t(s.w) * size_t(s.h));
    auto palette = [&](uint32_t p) {
        const uint16_t c = tm.get16(0x800 + p * 8);
        return tlut == 3 ? ia16_abgr(c) : rgba16_abgr(c);
    };
    for (int y = 0; y < s.h; y++) {
        const uint32_t base = (uint32_t(t.tmem) + uint32_t(y) * t.line) & 0x1FF;  // 64-bit words
        const uint32_t odd = (y & 1) ? 4 : 0;
        uint32_t* row = out.data() + size_t(y) * size_t(s.w);
        for (int x = 0; x < s.w; x++) {
            uint32_t c = 0;
            switch (t.siz) {
                case 0: {  // 4-bit
                    const uint8_t byte = tm.get8(((base * 8) + (x >> 1)) ^ odd);
                    const uint32_t n = (x & 1) ? (byte & 0xF) : (byte >> 4);
                    if (tlut != 0 || t.fmt == 2) {
                        c = tlut != 0 ? palette((uint32_t(t.pal) << 4) | n) : ia_abgr(n * 17, n * 17);
                    } else if (t.fmt == 3) {  // IA4
                        const uint32_t i = n >> 1;
                        c = ia_abgr((i << 5) | (i << 2) | (i >> 1), (n & 1) ? 255 : 0);
                    } else {  // I4
                        c = ia_abgr(n * 17, n * 17);
                    }
                    break;
                }
                case 1: {  // 8-bit
                    const uint8_t v = tm.get8((base * 8 + x) ^ odd);
                    if (tlut != 0) {
                        c = palette(v);
                    } else if (t.fmt == 3) {  // IA8
                        c = ia_abgr((v >> 4) * 17, (v & 0xF) * 17);
                    } else {  // I8 (CI8 without a TLUT)
                        c = ia_abgr(v, v);
                    }
                    break;
                }
                case 2: {  // 16-bit
                    const uint16_t v = tm.get16((base * 8 + x * 2) ^ odd);
                    c = t.fmt == 3 ? ia16_abgr(v) : rgba16_abgr(v);
                    break;
                }
                default: {  // RGBA32: red and green in the low half, blue and alpha in the high half
                    const uint32_t i = ((base * 4 + x) ^ (odd >> 1)) & 0x3FF;
                    const uint16_t rg = tm.get16(i * 2), ba = tm.get16(0x800 + i * 2);
                    c = (rg >> 8) | (uint32_t(rg & 0xFF) << 8) | (uint32_t(ba >> 8) << 16) | (uint32_t(ba & 0xFF) << 24);
                    break;
                }
            }
            row[x] = c;
        }
    }
}

inline uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDull;
}

// -------------------------------------------------------------------- combiner
struct C4 {
    float r = 0, g = 0, b = 0, a = 0;
};

struct Combiner {
    uint8_t a[2], b[2], c[2], d[2], aa[2], ab[2], ac[2], ad[2];
    void set(uint32_t w0, uint32_t w1) {
        a[0] = (w0 >> 20) & 0xF;
        c[0] = (w0 >> 15) & 0x1F;
        aa[0] = (w0 >> 12) & 7;
        ac[0] = (w0 >> 9) & 7;
        a[1] = (w0 >> 5) & 0xF;
        c[1] = w0 & 0x1F;
        b[0] = (w1 >> 28) & 0xF;
        b[1] = (w1 >> 24) & 0xF;
        aa[1] = (w1 >> 21) & 7;
        ac[1] = (w1 >> 18) & 7;
        d[0] = (w1 >> 15) & 7;
        ab[0] = (w1 >> 12) & 7;
        ad[0] = (w1 >> 9) & 7;
        d[1] = (w1 >> 6) & 7;
        ab[1] = (w1 >> 3) & 7;
        ad[1] = w1 & 7;
    }
};

struct CombIn {
    C4 tex0, tex1, shade, prim, env;
    float prim_lod = 0;
};

C4 eval_cycle(const Combiner& cc, int k, const C4& comb, const CombIn& in) {
    auto rgb = [&](int sel, int which) -> C4 {
        // which: 0 A, 1 B, 2 C, 3 D
        switch (sel) {
            case 0: return comb;
            case 1: return in.tex0;
            case 2: return in.tex1;
            case 3: return in.prim;
            case 4: return in.shade;
            case 5: return in.env;
            default: break;
        }
        if (which == 0) {
            if (sel == 6) return {1, 1, 1, 1};
            if (sel == 7) return {0.5f, 0.5f, 0.5f, 0.5f};
            return {};
        }
        if (which == 1) return {};
        if (which == 3) return sel == 6 ? C4{1, 1, 1, 1} : C4{};
        auto splat = [](float v) { return C4{v, v, v, v}; };
        switch (sel) {
            case 7: return splat(comb.a);
            case 8: return splat(in.tex0.a);
            case 9: return splat(in.tex1.a);
            case 10: return splat(in.prim.a);
            case 11: return splat(in.shade.a);
            case 12: return splat(in.env.a);
            case 14: return splat(in.prim_lod);
            default: return {};
        }
    };
    auto alpha = [&](int sel, bool is_c) -> float {
        switch (sel) {
            case 0: return is_c ? 0.0f : comb.a;
            case 1: return in.tex0.a;
            case 2: return in.tex1.a;
            case 3: return in.prim.a;
            case 4: return in.shade.a;
            case 5: return in.env.a;
            case 6: return is_c ? in.prim_lod : 1.0f;
            default: return 0.0f;
        }
    };
    const C4 A = rgb(cc.a[k], 0), B = rgb(cc.b[k], 1), C = rgb(cc.c[k], 2), D = rgb(cc.d[k], 3);
    C4 r;
    r.r = (A.r - B.r) * C.r + D.r;
    r.g = (A.g - B.g) * C.g + D.g;
    r.b = (A.b - B.b) * C.b + D.b;
    r.a = (alpha(cc.aa[k], false) - alpha(cc.ab[k], false)) * alpha(cc.ac[k], true) + alpha(cc.ad[k], false);
    return r;
}

C4 eval_combiner(const Combiner& cc, bool two_cycle, const CombIn& in) {
    if (!two_cycle) return eval_cycle(cc, 1, C4{}, in);
    const C4 first = eval_cycle(cc, 0, C4{}, in);
    return eval_cycle(cc, 1, first, in);
}

inline C4 unpack(uint32_t rgba) {
    return {float(rgba >> 24) / 255.0f, float((rgba >> 16) & 0xFF) / 255.0f, float((rgba >> 8) & 0xFF) / 255.0f,
            float(rgba & 0xFF) / 255.0f};
}
inline uint32_t pack_abgr(const C4& c) {
    auto q = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return q(c.r) | (q(c.g) << 8) | (q(c.b) << 16) | (q(c.a) << 24);
}

// -------------------------------------------------------------------- capture
struct VtxSlot {
    float world[3];
    float prev[3];    // world, the frame before (the same load of the same draw)
    float clip[4];
    float normal[3];  // world, unit (lit vertices)
    float st[2];      // S, T after G_TEXTURE's scale, s10.5 as floats
    uint32_t color;   // 0xAABBGGRR
    bool lit;
    bool texgen;
    bool object;      // of an object's own model (segment 4), not the level's
    uint32_t load;     // Frame::loads
    uint32_t out;      // emitted vertex (lit ones are shared), valid for out_key
    uint32_t out_key;
};

struct View {
    M4 clip_from_world;
    float vp[4];        // scale x, y, translate x, y (framebuffer pixels)
    bool perspective;
    uint32_t scene_tris = 0;
    uint32_t first_seq = 0;
    uint32_t color_image = 0;
    uint32_t scissor[4] = {};
    float sun[3] = {};
    float sun_col[3] = {};
    uint32_t sun_count = 0;
};

struct TriRecord {  // every frame triangle that may end up in the overlay
    uint32_t seq;
    uint16_t view;
    uint8_t kind;   // 0 scene candidate, 1 opaque non-scene, 2 translucent / decal
    float xy[6];
    bool valid;
    uint16_t sc[4];  // the scissor, framebuffer pixels
    uint32_t before;        // scene triangles drawn before it
    int32_t slot;           // as RectRecord's
    float ak, ac;
    float st[6], iw[3];     // texels, 1 / w
};

struct RectRecord {
    uint32_t seq;
    float x0, y0, x1, y1;   // framebuffer pixels, exclusive lower right
    float cx0, cy0, cx1, cy1;  // cut by the scissor
    int32_t slot;           // decoded texture (cache slot) for alpha, -1: covers the rectangle
    float s0, t0, dsdx, dtdy;  // texels
    bool flip;
    float ak, ac;           // coverage alpha = ak * texel alpha + ac
    uint32_t before;        // scene triangles drawn before it
};

struct Backdrop {  // what is drawn behind the scene before it starts (a level's sky)
    float sum[3] = {};
    float area = 0;
};

// What of a level gives off light, by its texture (a hash of what is in
// TMEM, before the game colours it: lava's changes as it flows).
struct Emitter {
    uint64_t texture;
    float emission;  // to what is around it (Material::emission)
    float glow;      // 0, or as a thing of its own (Frame::glows): small ones, that few rays would find
};
constexpr Emitter kEmitters[] = {
    {0x01b30629b734a6aeull, 3.0f, 0.0f},  // lava (4-4, its boss)
    {0x3fc00f17c15ull, 3.0f, 0.0f},  // lava boiling in the boss's room (by the sum of its texels: its frames are the same ones in another order)
    {0x3fc01503bdeull, 3.0f, 0.0f},  // ... with a hole in it
    {0xc10d9826d6ff613aull, 3.5f, 0.0f},  // stained glass (1-3)
    {0x51cc1100f4b3f957ull, 0.0f, 0.9f},  // star lamps (1-3)
    {0x718f16ed86a9e90full, 1.6f, 0.0f},  // hot ground (5-4)
    {0x1c486b229e3b92a9ull, 2.5f, 0.0f},  // lit tiles (5-4)
    {0xbce8570bbc30c752ull, 2.5f, 0.0f},
    {0xe3cce7a341fa095bull, 2.5f, 0.0f},
};

// Water, ice and crystals, the same way.
struct Glassy {
    uint64_t texture;
    float shine, bends, waves;  // (see Mirror)
};
constexpr Glassy kGlassy[] = {
    {0xae4155471c4849f2ull, 0.9f, 0.0f, 1.0f},  // water (3-3)
    {0xcbb0b690bd183085ull, 0.9f, 0.0f, 1.0f},
    {0xb46a50f388ef523bull, 0.8f, 0.0f, 1.0f},  // water (3-2)
    {0x17c513d996ec25abull, 0.7f, 0.0f, 0.6f},  // water over stones (3-1, 2-5)
    {0x171fc298ec9eeffcull, 0.7f, 0.0f, 0.6f},
    {0x7b4ccbdffe6e8ff3ull, 0.8f, 0.0f, 1.0f},  // water (2-3)
    {0x4dade86604a01ff1ull, 0.8f, 0.3f, 0.0f},  // ice (5-1)
    {0x071b502138700dd6ull, 0.55f, 0.6f, -1.0f},  // crystals (5-2), the glitter of their faces: blue ones
    {0xaf249082b8dbfee4ull, 0.55f, 0.6f, -1.0f},
    {0xf9791a1d4e1de5f7ull, 0.55f, 0.6f, -1.0f},
    {0xffa6a47dfcbbeacdull, 0.55f, 0.6f, -1.0f},
    {0x465d7e1eb83541b6ull, 0.55f, 0.6f, -1.0f},  // pink ones
    {0x62d4a5aca92ba92eull, 0.55f, 0.6f, -1.0f},
    {0x6da81ed106f7b774ull, 0.55f, 0.6f, -1.0f},
    {0xeb868ad130133befull, 0.55f, 0.6f, -1.0f},
    {0x4580f664f7ee74ecull, 0.55f, 0.6f, -1.0f},  // yellow ones
    {0x5a13a522c7708835ull, 0.55f, 0.6f, -1.0f},
    {0x850495dbab67ea4full, 0.55f, 0.6f, -1.0f},
    {0xe97e45be02620752ull, 0.55f, 0.6f, -1.0f},
};

struct CachedTexture {
    Texture tex;
    float mean[4] = {};  // average texel (colour weighted by alpha), once asked for
    bool mean_valid = false;
    int8_t solid = -1;  // mostly_solid(), -1: not known
    const Emitter* emitter = nullptr;  // emitter_of(), once asked for
    bool emitter_known = false;
    const Glassy* glassy = nullptr;  // glassy_of()
    bool glassy_known = false;
    uint64_t key = 0;
    uint64_t used = 0;
    uint32_t frame_stamp = 0;
    uint32_t frame_index = 0;
};

struct Stats {
    double ms_sum = 0, ms_max = 0;
    uint32_t frames = 0;
    uint64_t decoded = 0;
};

class Capturer {
public:
    void run(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, uint64_t workload);
private:
    void reset_frame();
    void walk(uint32_t dl, uint32_t ucode_data);
    void finish();

    void merge_scissor() {
        frame_sc_[0] = std::min(frame_sc_[0], scissor_[0]);
        frame_sc_[1] = std::min(frame_sc_[1], scissor_[1]);
        frame_sc_[2] = std::max(frame_sc_[2], scissor_[2]);
        frame_sc_[3] = std::max(frame_sc_[3], scissor_[3]);
    }
    uint32_t resolve(uint32_t a) const { return (seg_[(a >> 24) & 0xF] + (a & 0x00FFFFFF)) & 0x00FFFFFF; }
    void load_vertices(uint32_t addr, int n, int v0);
    void update_matrices();
    void update_lights();
    void triangle(int a, int b, int c);
    bool vivid(VtxSlot* const v[3]);
    void update_material();
    int current_view();
    int texture_slot(int tile_index, bool bake);
    int frame_texture(int slot);
    void load_block(uint32_t w0, uint32_t w1);
    void load_tile(uint32_t w0, uint32_t w1);
    void load_tlut(uint32_t w0, uint32_t w1);
    void rect(float x0, float y0, float x1, float y1, int tile, float s0, float t0, float dsdx, float dtdy, bool flip,
              bool textured);
    void s2dex_object(uint8_t op, uint32_t addr);
    const float* texture_mean(int slot);

    C4 triangle_color(VtxSlot* const v[3]);
    void object_drawn(uint32_t model);
    void add_glow(int view, const float pos[3], const C4& color, float area, float strength);
    void triangle_glow(int view, VtxSlot* const v[3], float strength);
    void particle_glows(int main_view);
    void finish_glows(int main_view);
    // What of the object being drawn gives off light, and how strongly.
    struct {
        float solid = 0.0f;    // all of it
        float shapes = 0.0f;   // its see-through parts (flames, sparks, a poof)
        bool level = false;    // the level itself
        bool sprites = false;  // its sprites, themselves only (the stars in space)
        bool body = false;     // it may have a picture of a ball for a body
    } object_;
    bool from_object_ = false;  // the vertices loaded are its model's
    struct GlowPart {  // parts of one thing: near each other, of one hue
        int view;
        float pos[3], color[3], weight, area;
    };
    std::vector<GlowPart> glow_parts_;
    std::unordered_map<uint32_t, uint32_t> glow_materials_;

    struct Coverage {  // as RectRecord's
        int32_t slot = -1;
        float ak = 0.0f, ac = 1.0f;
    };
    Coverage coverage(int tile, bool textured);
    Coverage cover_;               // of the triangles drawn, for cover_key_
    uint32_t cover_key_ = 0;
    void backdrop_rect(float area, int tile, bool textured);
    void backdrop_triangle(const float xy[6], VtxSlot* const v[3]);
    uint32_t lit_material();
    void raster_overlay(int main_view, const std::vector<uint32_t>& kept_before);
    std::shared_ptr<Frame> take_frame();

    uint8_t* rdram_ = nullptr;
    std::shared_ptr<Frame> frame_;
    std::vector<std::shared_ptr<Frame>> pool_;
    uint64_t number_ = 0;

    // RSP state
    uint32_t seg_[16] = {};
    M4 mv_ = identity(), proj_ = identity(), mvp_ = identity(), normal_m_ = identity();
    M4 world_ = identity();  // models to the world: the modelview, or what the game put in its place
    bool inserted_ = false;  // it wrote the combined matrix itself (pictures it turns to the camera)
    M4 mv_stack_[32];
    int mv_sp_ = 0;
    bool mtx_dirty_ = true;
    VtxSlot vtx_[64] = {};
    uint32_t vtx_gen_ = 1;
    uint32_t geom_ = 0;
    uint8_t lightmem_[24 * 12] = {};
    int num_lights_ = 1;
    float fog_mul_ = 0.0f, fog_offset_ = 0.0f;
    bool lights_dirty_ = true;
    float light_dir_[8][3] = {};
    float light_col_[8][3] = {};
    float ambient_[3] = {};
    float lookat_[2][3] = {};
    uint16_t tex_scale_s_ = 0xFFFF, tex_scale_t_ = 0xFFFF;
    uint8_t tex_tile_ = 0;
    bool tex_on_ = false;
    int16_t vp_raw_[8] = {};

    // RDP state
    uint32_t om_h_ = 0, om_l_ = 0;
    Combiner comb_{};
    uint32_t comb_w_[2] = {};
    bool log_ = false;  // HALBERD_PT_LOG with HALBERD_PT_DUMP: the dumped frame's materials
    uint32_t prim_ = 0xFFFFFFFF, env_ = 0xFFFFFFFF, blend_ = 0, fog_ = 0;
    float prim_lod_ = 0;
    Tile tiles_[8];
    Tmem tmem_;
    uint32_t timg_addr_ = 0, timg_w_ = 0;
    uint8_t timg_siz_ = 0;
    uint32_t cimg_addr_ = 0, cimg_w_ = 0, zimg_addr_ = 0;
    uint32_t scissor_[4] = {};
    float obj_mtx_[8] = {1, 0, 0, 1, 0, 0, 1024, 1024};  // S2DEX2: A B C D, X Y (s10.2), base scale x y (u5.10)

    // per frame
    bool material_valid_ = false;
    uint32_t material_ = 0;
    uint32_t material_key_ = 0;  // changes whenever the material does (shared lit vertices)
    bool scene_ok_ = false;      // the draw state makes scene triangles
    bool backdrop_light_ = false;
    uint32_t triangles_ = 0;  // of the frame so far, as RT64 counts them
    bool mostly_solid(int slot);
    const Emitter* emitter_of(int slot);
    const Glassy* glassy_of(int slot);
    const Glassy* glassy_ = nullptr;
    bool see_through_ = false;
    bool faded_ = false;       // solid but for its rim
    bool water_ = false;       // drawn as the game draws its pools: where it lies flat it is water
    bool tex_used_ = false;    // a texture is part of the colour
    bool gems_ = false;        // this level's bright untextured rocks are gems (4-2)
    bool clouds_ = false;      // this level is made of clouds (5-2)
    const Emitter* emitter_ = nullptr;  // the drawn texture is this one
    uint8_t tri_kind_ = 0;
    bool uses_shade_ = true;
    int mat_tile_ = 0;
    TileShape mat_shape_;
    bool view_valid_ = false;
    int view_ = -1;
    uint32_t seq_ = 0;
    std::vector<View> views_;
    std::vector<uint16_t> tri_view_;
    std::vector<TriRecord> tris_;
    std::vector<RectRecord> rects_;
    Backdrop backdrop_;
    uint32_t backdrop_key_ = 0;   // material_key_ of backdrop_texel_
    C4 backdrop_texel_{1, 1, 1, 1};
    bool scene_started_ = false;  // a scene triangle was drawn (later 2D is not backdrop)
    // Vertex motion: each G_VTX load is known by its address and how many
    // loads of that address came before it in the frame (one mesh drawn in
    // several places); its vertices' world positions are kept for the next frame.
    std::unordered_map<uint32_t, uint32_t> load_count_;
    std::unordered_map<uint64_t, std::pair<uint32_t, uint32_t>> loads_, prev_loads_;  // key -> offset, count
    std::vector<float> load_pos_, prev_load_pos_;
    float prev_clip_[16] = {};  // the last frame's clip_from_world
    bool prev_clip_set_ = false;
    uint64_t material_hash_ = 0;  // the drawn material's key in materials_
    uint32_t lit_from_ = UINT32_MAX, lit_shade_ = 0, lit_result_ = 0;  // lit_material()'s last answer
    std::unordered_map<uint64_t, uint32_t> materials_;
    bool frame_target_ = false;  // the colour image is a 320-wide frame
    std::vector<uint32_t> remap_;
    std::vector<Vertex> kept_;
    size_t tex_count_ = 0;
    uint32_t task_cimg_ = 0;
    uint32_t main_scissor_[4] = {};
    uint32_t frame_sc_[4] = {};  // all the scissors drawn into the frame, merged

    // texture cache, across frames
    std::unordered_map<uint64_t, uint32_t> cache_index_;
    std::vector<CachedTexture> cache_;
    uint32_t frame_stamp_ = 0;
    std::vector<uint32_t> scratch_;

    Stats stats_;
    Clock::time_point t0_;
};

std::shared_ptr<Frame> Capturer::take_frame() {
    for (auto& f : pool_) {
        if (f.use_count() == 1) return f;
    }
    pool_.push_back(std::make_shared<Frame>());
    return pool_.back();
}

void Capturer::reset_frame() {
    frame_ = take_frame();
    Frame& f = *frame_;
    f.vertices.clear();
    f.triangles.clear();
    f.loads.clear();
    f.shining.clear();
    f.mirrors.clear();
    f.see_through.clear();
    triangles_ = 0;
    f.matrices.clear();
    f.materials.clear();
    f.overlay.clear();
    f.color_image = 0;
    f.sun_dir[0] = 0.3f;
    f.sun_dir[1] = 0.8f;
    f.sun_dir[2] = 0.5f;
    normalize3(f.sun_dir);
    const Frame defaults;
    std::memcpy(f.sun_color, defaults.sun_color, sizeof(f.sun_color));
    std::memcpy(f.sky_color, defaults.sky_color, sizeof(f.sky_color));
    f.sky_found = false;
    std::fill(seg_, seg_ + 16, 0);
    mv_ = identity();
    proj_ = identity();
    mv_sp_ = 0;
    mtx_dirty_ = true;
    inserted_ = false;
    lights_dirty_ = true;
    material_valid_ = false;
    view_valid_ = false;
    view_ = -1;
    seq_ = 0;
    views_.clear();
    tri_view_.clear();
    tris_.clear();
    rects_.clear();
    backdrop_ = {};
    object_ = {};
    from_object_ = false;
    glow_parts_.clear();
    glow_materials_.clear();
    f.glows.clear();
    scene_started_ = false;
    lit_from_ = UINT32_MAX;
    materials_.clear();
    loads_.swap(prev_loads_);
    load_pos_.swap(prev_load_pos_);
    loads_.clear();
    load_pos_.clear();
    load_count_.clear();
    frame_target_ = false;
    task_cimg_ = 0;
    frame_sc_[0] = frame_sc_[1] = UINT32_MAX;
    frame_sc_[2] = frame_sc_[3] = 0;
    frame_stamp_++;
    tex_count_ = 0;
    if (cache_.size() >= 4096) {
        // Drop what the last frames did not use.
        std::vector<CachedTexture> keep;
        keep.reserve(cache_.size());
        for (auto& c : cache_) {
            if (c.used + 120 >= number_) keep.push_back(std::move(c));
        }
        cache_.swap(keep);
        cache_index_.clear();
        for (size_t i = 0; i < cache_.size(); i++) cache_index_[cache_[i].key] = uint32_t(i);
    }
    for (auto& v : vtx_) v.out_key = 0;
}

void Capturer::update_matrices() {
    // As RT64 has it (RSP::setVertexCommon): a combined matrix of the game's
    // own stands in for a modelview, the one that gives it.
    M4 back;
    if (mtx_dirty_) {
        mvp_ = mul(mv_, proj_);
        world_ = mv_;
    } else if (invert(proj_, back)) {
        world_ = mul(mvp_, back);
        inserted_ = false;
    }
    // Normals: the inverse transpose of the modelview's 3x3 (row vectors).
    const float(*m)[4] = world_.m;
    const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
    const float c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
    const float c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const float c10 = m[0][2] * m[2][1] - m[0][1] * m[2][2];
    const float c11 = m[0][0] * m[2][2] - m[0][2] * m[2][0];
    const float c12 = m[0][1] * m[2][0] - m[0][0] * m[2][1];
    const float c20 = m[0][1] * m[1][2] - m[0][2] * m[1][1];
    const float c21 = m[0][2] * m[1][0] - m[0][0] * m[1][2];
    const float c22 = m[0][0] * m[1][1] - m[0][1] * m[1][0];
    // n' = n * (M^-1)^T: row i of (M^-1)^T is the cofactor row i over the determinant (sign kept).
    float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (std::fabs(det) < 1e-20f) det = 1.0f;
    const float s = det < 0 ? -1.0f : 1.0f;
    normal_m_ = identity();
    normal_m_.m[0][0] = c00 * s; normal_m_.m[0][1] = c01 * s; normal_m_.m[0][2] = c02 * s;
    normal_m_.m[1][0] = c10 * s; normal_m_.m[1][1] = c11 * s; normal_m_.m[1][2] = c12 * s;
    normal_m_.m[2][0] = c20 * s; normal_m_.m[2][1] = c21 * s; normal_m_.m[2][2] = c22 * s;
    normal_m_.m[3][0] = normal_m_.m[3][1] = normal_m_.m[3][2] = 0.0f;
    mtx_dirty_ = false;
    frame_->matrices.insert(frame_->matrices.end(), &world_.m[0][0], &world_.m[0][0] + 16);
}

void Capturer::update_lights() {
    auto s8 = [&](int off) { return float(int8_t(lightmem_[off])); };
    const int n = std::clamp(num_lights_, 0, 7);
    for (int i = 0; i < n; i++) {
        const int base = 48 + i * 24;
        for (int k = 0; k < 3; k++) {
            light_col_[i][k] = float(lightmem_[base + k]) / 255.0f;
            light_dir_[i][k] = s8(base + 8 + k);
        }
        normalize3(light_dir_[i]);
    }
    const int amb = 48 + n * 24;
    for (int k = 0; k < 3; k++) ambient_[k] = float(lightmem_[amb + k]) / 255.0f;
    for (int l = 0; l < 2; l++) {
        for (int k = 0; k < 3; k++) lookat_[l][k] = s8(l * 24 + 8 + k);
        normalize3(lookat_[l]);
    }
    lights_dirty_ = false;
}

void Capturer::load_vertices(uint32_t addr, int n, int v0) {
    if (mtx_dirty_ || inserted_) update_matrices();
    const bool lighting = (geom_ & kGLighting) != 0;
    const bool texgen = (geom_ & kGTexGen) != 0;
    if (lighting && lights_dirty_) update_lights();
    const float ss = float(tex_scale_s_) / 65536.0f, ts = float(tex_scale_t_) / 65536.0f;
    vtx_gen_++;
    // This load in the frame before, if there was one.
    const uint64_t key = (uint64_t(addr) << 20) ^ uint64_t(load_count_[addr]++);
    const float* prev = nullptr;
    uint32_t prev_n = 0, prev_at = 0;
    if (auto it = prev_loads_.find(key); it != prev_loads_.end()) {
        prev = &prev_load_pos_[it->second.first];
        prev_n = it->second.second;
        prev_at = it->second.first / 3;
    }
    const uint32_t pos_at = uint32_t(load_pos_.size());
    loads_[key] = {pos_at, uint32_t(std::max(n, 0))};
    load_pos_.resize(load_pos_.size() + size_t(std::max(n, 0)) * 3, 0.0f);
    const uint32_t matrix = uint32_t(frame_->matrices.size() / 16) - 1;
    frame_->loads.resize(load_pos_.size() / 3, Load{{0.0f, 0.0f, 0.0f}, matrix, -1});
    for (int i = 0; i < n; i++) {
        const int slot = v0 + i;
        if (slot < 0 || slot >= 64) continue;
        const uint32_t a = addr + uint32_t(i) * 16;
        if (a + 16 > kLimit) break;
        VtxSlot& v = vtx_[slot];
        const float x = float(int16_t(rd16(rdram_, a))), y = float(int16_t(rd16(rdram_, a + 2))),
                    z = float(int16_t(rd16(rdram_, a + 4)));
        xform_point(world_, x, y, z, v.world);
        xform4(mvp_, x, y, z, v.clip);
        std::memcpy(&load_pos_[pos_at + uint32_t(i) * 3], v.world, sizeof(v.world));
        v.load = pos_at / 3 + uint32_t(i);
        frame_->loads[v.load] = {{x, y, z}, matrix, prev != nullptr && uint32_t(i) < prev_n ? int32_t(prev_at + uint32_t(i)) : -1};
        v.object = from_object_;
        std::memcpy(v.prev, (prev != nullptr && uint32_t(i) < prev_n) ? prev + i * 3 : v.world, sizeof(v.prev));
        v.st[0] = float(int16_t(rd16(rdram_, a + 8))) * ss;
        v.st[1] = float(int16_t(rd16(rdram_, a + 10))) * ts;
        const uint8_t c0 = rd8(rdram_, a + 12), c1 = rd8(rdram_, a + 13), c2 = rd8(rdram_, a + 14),
                      c3 = rd8(rdram_, a + 15);
        v.lit = lighting;
        v.texgen = texgen && lighting;
        if (lighting) {
            const float nx = float(int8_t(c0)), ny = float(int8_t(c1)), nz = float(int8_t(c2));
            for (int k = 0; k < 3; k++) {
                v.normal[k] = nx * normal_m_.m[0][k] + ny * normal_m_.m[1][k] + nz * normal_m_.m[2][k];
            }
            normalize3(v.normal);
            float col[3] = {ambient_[0], ambient_[1], ambient_[2]};
            const int nl = std::clamp(num_lights_, 0, 7);
            for (int l = 0; l < nl; l++) {
                const float d = v.normal[0] * light_dir_[l][0] + v.normal[1] * light_dir_[l][1] +
                                v.normal[2] * light_dir_[l][2];
                if (d > 0) {
                    for (int k = 0; k < 3; k++) col[k] += light_col_[l][k] * d;
                }
            }
            auto q = [](float f) { return uint32_t(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); };
            v.color = q(col[0]) | (q(col[1]) << 8) | (q(col[2]) << 16) | (uint32_t(c3) << 24);
            if (v.texgen) {
                // Sphere-mapped: the normal against the look-at axes.
                const float u = v.normal[0] * lookat_[0][0] + v.normal[1] * lookat_[0][1] + v.normal[2] * lookat_[0][2];
                const float w = v.normal[0] * lookat_[1][0] + v.normal[1] * lookat_[1][1] + v.normal[2] * lookat_[1][2];
                v.st[0] = 0.5f + 0.5f * u;
                v.st[1] = 0.5f + 0.5f * w;
            }
        } else {
            v.normal[0] = v.normal[1] = v.normal[2] = 0.0f;
            v.color = uint32_t(c0) | (uint32_t(c1) << 8) | (uint32_t(c2) << 16) | (uint32_t(c3) << 24);
        }
        if ((geom_ & kGFog) != 0) {  // (in the alpha's place)
            const float w = std::fabs(v.clip[3]) > 1e-6f ? v.clip[3] : 1e-6f;
            const float fog = std::max(v.clip[2], 0.0f) / w * fog_mul_ + fog_offset_;
            v.color = (v.color & 0x00FFFFFFu) | (uint32_t(std::lround(std::clamp(fog, 0.0f, 255.0f))) << 24);
        }
        v.out_key = 0;
    }
}

int Capturer::current_view() {
    if (view_valid_) return view_;
    view_valid_ = true;
    View v;
    v.clip_from_world = proj_;  // the modelview takes models to the world
    v.vp[0] = float(vp_raw_[0]) / 4.0f;
    v.vp[1] = float(vp_raw_[1]) / 4.0f;
    v.vp[2] = float(vp_raw_[4]) / 4.0f;
    v.vp[3] = float(vp_raw_[5]) / 4.0f;
    const float(*c)[4] = v.clip_from_world.m;
    v.perspective = std::fabs(c[0][3]) + std::fabs(c[1][3]) + std::fabs(c[2][3]) > 1e-6f;
    // One camera: same x, y and w columns (the z column holds near and far) and viewport.
    for (size_t i = 0; i < views_.size(); i++) {
        const View& o = views_[i];
        if (std::memcmp(o.vp, v.vp, sizeof(v.vp)) != 0) continue;
        float diff = 0, scale = 1e-6f;
        for (int r = 0; r < 4; r++) {
            for (int col : {0, 1, 3}) {
                diff = std::max(diff, std::fabs(o.clip_from_world.m[r][col] - c[r][col]));
                scale = std::max(scale, std::fabs(c[r][col]));
            }
        }
        if (diff <= scale * 1e-4f) {
            view_ = int(i);
            return view_;
        }
    }
    views_.push_back(v);
    view_ = int(views_.size()) - 1;
    return view_;
}

int Capturer::texture_slot(int tile_index, bool bake) {
    const Tile& t = tiles_[tile_index & 7];
    const TileShape s = shape_of(t);
    const int tlut = int((om_h_ >> 14) & 3);
    // The TMEM the tile reads.
    uint64_t h = mix(0, (uint64_t(t.fmt) << 56) | (uint64_t(t.siz) << 48) | (uint64_t(t.line) << 32) |
                            (uint64_t(s.w) << 16) | uint64_t(s.h));
    h = mix(h, (uint64_t(uint8_t(s.ws)) << 40) | (uint64_t(uint8_t(s.wt)) << 32) | (uint64_t(t.pal) << 8) |
                   uint64_t(t.siz <= 1 ? tlut : 0));
    uint32_t bytes = uint32_t(t.line) * 8u * uint32_t(s.h);
    if (bytes == 0) bytes = 8;
    bytes = std::min<uint32_t>(bytes, t.siz == 3 ? 2048u : 4096u);
    auto hash_range = [&](uint32_t start, uint32_t len) {
        for (uint32_t o = 0; o < len; o += 4) {
            h = mix(h, tmem_.word((start + o) & 0xFFF));
        }
    };
    const uint32_t start = uint32_t(t.tmem) * 8;
    hash_range(start, bytes);
    if (t.siz == 3) hash_range(start + 0x800, bytes);
    if (t.siz <= 1 && tlut != 0) {
        if (t.siz == 0) {
            hash_range(0x800 + uint32_t(t.pal) * 16 * 8, 16 * 8);
        } else {
            hash_range(0x800, 256 * 8);
        }
    }
    const bool two = ((om_h_ >> 20) & 3) == 1;
    if (bake) {
        uint32_t lod;
        std::memcpy(&lod, &prim_lod_, 4);
        h = mix(mix(mix(h, (uint64_t(comb_w_[0]) << 32) | comb_w_[1]), (uint64_t(prim_) << 32) | env_),
                (uint64_t(lod) << 1) | (two ? 1 : 0));
    }
    auto it = cache_index_.find(h);
    if (it != cache_index_.end()) {
        cache_[it->second].used = number_;
        return int(it->second);
    }
    CachedTexture c;
    c.key = h;
    c.used = number_;
    c.tex.width = uint16_t(s.w);
    c.tex.height = uint16_t(s.h);
    c.tex.wrap_s = s.ws;
    c.tex.wrap_t = s.wt;
    decode_tile(tmem_, t, s, t.siz <= 1 ? tlut : 0, c.tex.rgba);
    if (bake) {
        // The texel through the combiner, with the shade white: the albedo
        // the vertex colour then multiplies.
        CombIn in;
        in.prim = unpack(prim_);
        in.env = unpack(env_);
        in.prim_lod = prim_lod_;
        in.shade = {1, 1, 1, 1};
        for (uint32_t& texel : c.tex.rgba) {
            in.tex0.r = float(texel & 0xFF) / 255.0f;
            in.tex0.g = float((texel >> 8) & 0xFF) / 255.0f;
            in.tex0.b = float((texel >> 16) & 0xFF) / 255.0f;
            in.tex0.a = float(texel >> 24) / 255.0f;
            in.tex1 = in.tex0;
            texel = pack_abgr(eval_combiner(comb_, two, in));
        }
    }
    stats_.decoded++;
    cache_.push_back(std::move(c));
    cache_index_[h] = uint32_t(cache_.size() - 1);
    return int(cache_.size() - 1);
}

int Capturer::frame_texture(int slot) {
    CachedTexture& c = cache_[slot];
    if (c.frame_stamp == frame_stamp_) return int(c.frame_index);
    Frame& f = *frame_;
    const size_t n = tex_count_;
    if (f.textures.size() <= n) f.textures.resize(n + 1);
    Texture& t = f.textures[n];
    t.width = c.tex.width;
    t.height = c.tex.height;
    t.wrap_s = c.tex.wrap_s;
    t.wrap_t = c.tex.wrap_t;
    t.rgba.assign(c.tex.rgba.begin(), c.tex.rgba.end());
    c.frame_stamp = frame_stamp_;
    c.frame_index = uint32_t(n);
    tex_count_++;
    return int(n);
}


void Capturer::update_material() {
    material_valid_ = true;
    material_key_++;
    const uint32_t cycle = (om_h_ >> 20) & 3;
    const bool two = cycle == 1;
    // The blender's last cycle: 1-cycle mode blends with the first.
    const uint32_t sh = two ? 0 : 2;
    const uint32_t p = (om_l_ >> (28 + sh)) & 3, a = (om_l_ >> (24 + sh)) & 3, m = (om_l_ >> (20 + sh)) & 3,
                   b = (om_l_ >> (16 + sh)) & 3;
    const bool blend_alpha = (om_l_ & kForceBl) != 0 && p == 0 && a == 0 && m == 1 && b == 0;
    const uint32_t zmode = om_l_ & kZModeMask;
    // A solid piece of a level that only fades into the next one at its rim
    // (4-2's floors) is blended too, but has its place in the depth.
    faded_ = blend_alpha && zmode == 0 && (om_l_ & kZUpd) != 0;
    const bool translucent = zmode == kZModeXlu || (blend_alpha && !faded_);
    const bool decal = zmode == kZModeDec;
    const bool zbuf = (geom_ & kGZBuffer) != 0 && (om_l_ & kZCmp) != 0;
    scene_ok_ = frame_target_ && zbuf && !translucent && !decal && cycle < 2;
    tri_kind_ = scene_ok_ ? 0 : (translucent || decal) ? 2 : 1;
    glassy_ = tex_on_ && frame_target_ && cycle < 2 ? glassy_of(texture_slot(tex_tile_, false)) : nullptr;
    water_ = translucent && !decal && tex_on_ && frame_target_ && cycle < 2 && comb_w_[0] == 0xFC121824 && comb_w_[1] == 0xFF33FFFF &&
             ((om_l_ & 0xFFEFFFFF) == 0x004049D8);
    see_through_ = translucent && !decal && zbuf && frame_target_ && cycle < 2 && (om_l_ & kZUpd) == 0;
    // Lava drawn first and without depth, as a backdrop, lights the scene all the same.
    backdrop_light_ = !scene_ok_ && frame_target_ && !zbuf && !translucent && !decal && cycle < 2 && tex_on_ &&
                      emitter_of(texture_slot(tex_tile_, false)) != nullptr;
    if (!scene_ok_ && !backdrop_light_) {
        if (log_) {
            std::fprintf(stdout, "[halberd] pt: state kind %u: combine %08X %08X othermode %06X %08X geom %06X cimg %06X\n",
                         tri_kind_, comb_w_[0], comb_w_[1], om_h_, om_l_, geom_, cimg_addr_);
        }
        return;
    }

    CombIn in;
    in.prim = unpack(prim_);
    in.env = unpack(env_);
    in.prim_lod = prim_lod_;
    auto ev = [&](float t0, float t1, float shade) {
        in.tex0 = {t0, t0, t0, t0};
        in.tex1 = {t1, t1, t1, t1};
        in.shade = {shade, shade, shade, shade};
        return eval_combiner(comb_, two, in);
    };
    auto differs = [](const C4& x, const C4& y) {
        return std::fabs(x.r - y.r) + std::fabs(x.g - y.g) + std::fabs(x.b - y.b) + std::fabs(x.a - y.a) > 1e-3f;
    };
    const C4 base = ev(1, 1, 1);
    const bool t0 = differs(base, ev(0, 1, 1)), t1 = differs(base, ev(1, 0, 1));
    uses_shade_ = differs(base, ev(1, 1, 0));

    tex_used_ = (t0 || t1) && tex_on_;
    Material mat;
    mat.color = pack_abgr(base) | 0xFF000000u;
    if ((t0 || t1) && tex_on_) {
        mat_tile_ = (tex_tile_ + (t0 ? 0 : 1)) & 7;
        mat_shape_ = shape_of(tiles_[mat_tile_]);
        mat.texture = frame_texture(texture_slot(mat_tile_, true));  // the combiner is in the texture
        mat.color = 0xFFFFFFFFu;
        if ((om_l_ & kAcMask) == kAcThreshold) {
            mat.flags |= kCutout;
            const uint32_t ref = blend_ & 0xFF;
            mat.alpha_ref = ref != 0 ? float(ref) / 255.0f : 0.5f;
        } else if ((om_l_ & kCvgXAlpha) != 0) {
            mat.flags |= kCutout;
            mat.alpha_ref = 0.5f;
        }
    }
    emitter_ = mat.texture >= 0 ? emitter_of(texture_slot(mat_tile_, false)) : nullptr;
    if (emitter_ != nullptr) {
        mat.flags |= kGlow;
        mat.emission = emitter_->emission;
    }
    // The round body of most enemies is a picture of a ball.
    if (object_.body && (mat.flags & (kCutout | kLit)) == kCutout && (geom_ & kGLighting) == 0 && mat.texture >= 0 &&
        mostly_solid(texture_slot(mat_tile_, true))) {
        mat.flags |= kRound;
    }
    if ((geom_ & kGCullBack) == 0) mat.flags |= kTwoSided;
    if ((geom_ & kGLighting) != 0) mat.flags |= kLit;
    else if (clouds_ && emitter_ == nullptr) mat.flags |= kCloud;
    // Fog: the first of the blender's two cycles puts its colour over the
    // surface, by the shade's alpha.
    if (two && ((om_l_ >> 30) & 3) == 3 && ((om_l_ >> 26) & 3) == 2 && ((om_l_ >> 22) & 3) == 0 && ((om_l_ >> 18) & 3) == 0) {
        mat.flags |= kFog;
        mat.fog = abgr(fog_);
    }

    uint32_t ref_bits;
    std::memcpy(&ref_bits, &mat.alpha_ref, 4);
    const uint64_t key = mix(mix(mix(uint64_t(uint32_t(mat.texture)) << 32 | mat.flags, ref_bits), mat.color), mat.fog + uint64_t(mat.emission * 1000.0f));
    material_hash_ = key;
    auto it = materials_.find(key);
    if (it != materials_.end()) {
        material_ = it->second;
        return;
    }
    material_ = uint32_t(frame_->materials.size());
    frame_->materials.push_back(mat);
    if (log_) {
        const Tile& tl = tiles_[mat_tile_];
        std::fprintf(stdout,
                     "[halberd] pt: material %u: combine %08X %08X cycle %u om_l %08X geom %06X tex %d tile %d fmt %u "
                     "siz %u %dx%d line %u tmem %u pal %u cms %u cmt %u mask %u %u shift %u %u tlut %u prim %08X env "
                     "%08X uses t0 %d t1 %d shade %d colour %08X flags %X\n",
                     material_, comb_w_[0], comb_w_[1], cycle, om_l_, geom_, mat.texture, mat_tile_, tl.fmt, tl.siz,
                     mat_shape_.w, mat_shape_.h, tl.line, tl.tmem, tl.pal, tl.cms, tl.cmt, tl.masks, tl.maskt,
                     tl.shifts, tl.shiftt, (om_h_ >> 14) & 3, prim_, env_, t0, t1, uses_shade_, mat.color, mat.flags);
    }
    materials_.emplace(key, material_);
}

// The frame material of a lit triangle: the one drawn, with the game's
// lights as they stand without their direction for its shade (what the
// surface looks like before the tracer's light is put on it).
uint32_t Capturer::lit_material() {
    if (lights_dirty_) update_lights();
    uint32_t shade = 0xFFFFFFFFu;
    if (uses_shade_) {
        float c[3] = {ambient_[0], ambient_[1], ambient_[2]};
        const int nl = std::clamp(num_lights_, 0, 7);
        for (int l = 0; l < nl; l++) {
            for (int k = 0; k < 3; k++) c[k] += 0.6f * light_col_[l][k];
        }
        auto q = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
        shade = q(c[0]) | (q(c[1]) << 8) | (q(c[2]) << 16) | 0xFF000000u;
    }
    if (lit_from_ == material_ && lit_shade_ == shade) return lit_result_;
    lit_from_ = material_;
    lit_shade_ = shade;
    const uint64_t key = mix(material_hash_, 0x5000000000ull | shade);
    if (auto it = materials_.find(key); it != materials_.end()) {
        lit_result_ = it->second;
        return lit_result_;
    }
    Material m = frame_->materials[material_];
    m.shade = shade;
    lit_result_ = uint32_t(frame_->materials.size());
    frame_->materials.push_back(m);
    materials_.emplace(key, lit_result_);
    return lit_result_;
}

inline float tex_shift(float c, int sh) {
    if (sh == 0) return c;
    if (sh <= 10) return c / float(1 << sh);
    return c * float(1 << (16 - sh));
}

// Bright and of one clear colour.
bool Capturer::vivid(VtxSlot* const v[3]) {
    const C4 c = triangle_color(v);
    const float high = std::max({c.r, c.g, c.b}), low = std::min({c.r, c.g, c.b});
    return high > 0.3f && low < high * 0.45f;
}

bool flat(VtxSlot* const v[3]) {
    const float a = v[0]->world[1], b = v[1]->world[1], c = v[2]->world[1];
    return std::fabs(a - b) < 1.0f && std::fabs(a - c) < 1.0f;
}

void Capturer::triangle(int ia, int ib, int ic) {
    if ((geom_ & kGCullBoth) == kGCullBoth) return;  // (RT64 does not count these either)
    const uint32_t number = triangles_++;
    if (!frame_target_ || ia >= 64 || ib >= 64 || ic >= 64) return;
    if (!material_valid_) update_material();
    const int view = current_view();
    seq_++;
    merge_scissor();
    VtxSlot* v[3] = {&vtx_[ia], &vtx_[ib], &vtx_[ic]};

    TriRecord r;
    r.seq = seq_;
    r.view = uint16_t(view);
    r.kind = tri_kind_;
    r.valid = true;
    for (int k = 0; k < 4; k++) r.sc[k] = uint16_t(scissor_[k] >> 2);
    const View& cv = views_[view];
    for (int k = 0; k < 3; k++) {
        const float w = v[k]->clip[3];
        if (w <= 1e-6f) {
            r.valid = false;
            break;
        }
        r.xy[k * 2] = cv.vp[2] + cv.vp[0] * v[k]->clip[0] / w;
        r.xy[k * 2 + 1] = cv.vp[3] - cv.vp[1] * v[k]->clip[1] / w;
    }
    r.before = uint32_t(frame_->triangles.size());
    r.slot = -1, r.ak = 0.0f, r.ac = 1.0f;
    if (r.valid && r.kind != 2) {
        if (cover_key_ != material_key_) {
            cover_key_ = material_key_;
            cover_ = coverage(tex_tile_, tex_on_);
        }
        r.slot = cover_.slot, r.ak = cover_.ak, r.ac = cover_.ac;
        const Tile& t = tiles_[tex_tile_];
        for (int k = 0; k < 3 && r.ak != 0.0f; k++) {
            r.st[k * 2] = tex_shift(v[k]->st[0], t.shifts) / 32.0f - float(t.uls) / 4.0f;
            r.st[k * 2 + 1] = tex_shift(v[k]->st[1], t.shiftt) / 32.0f - float(t.ult) / 4.0f;
            r.iw[k] = 1.0f / v[k]->clip[3];
        }
    }
    tris_.push_back(r);
    const Glassy* glassy = glassy_;
    const bool gem = gems_ && tri_kind_ == 0 && object_.level && !tex_used_ && (geom_ & kGLighting) == 0 && vivid(v);
    if (gem) {
        static constexpr Glassy kGem = {0, 0.45f, 0.45f, -1.0f};
        glassy = &kGem;
    } else if (glassy == nullptr && water_ && object_.level && flat(v)) {
        static constexpr Glassy kPool = {0, 0.8f, 0.0f, 1.0f};
        glassy = &kPool;
    }
    // (Faces turned away are not drawn; their edges would show.)
    const bool away = r.valid && (geom_ & kGCullBack) != 0 &&
                      (r.xy[2] - r.xy[0]) * (r.xy[5] - r.xy[1]) - (r.xy[4] - r.xy[0]) * (r.xy[3] - r.xy[1]) >= 0.0f;
    if (glassy != nullptr && cv.perspective && !away) {
        std::vector<Mirror>& m = frame_->mirrors;
        if (!m.empty() && m.back().first + m.back().count == number && m.back().shine == glassy->shine && m.back().waves == glassy->waves) {
            m.back().count++;
        } else {
            m.push_back({number, 1, glassy->shine, glassy->bends, glassy->waves});
        }
    }
    if (see_through_ && cv.perspective) {
        std::vector<Shining>& m = frame_->see_through;
        if (!m.empty() && m.back().first + m.back().count == number) {
            m.back().count++;
        } else {
            m.push_back({number, 1, 1.0f});
        }
    }
    if (!scene_started_ && tri_kind_ == 1 && r.valid) backdrop_triangle(r.xy, v);

    if (cv.perspective && v[0]->object && ((om_h_ >> 20) & 3) < 2) {
        if (r.kind == 2 && object_.shapes > 0.0f && (om_l_ & kZModeMask) != kZModeDec) {
            const float alpha = triangle_color(v).a;
            if (alpha > 0.05f) triangle_glow(view, v, object_.shapes * std::min(alpha * 1.5f, 1.0f));
        } else if (r.kind == 0 && object_.solid > 0.0f) {
            triangle_glow(view, v, object_.solid);
        }
    }
    if (scene_ok_ && emitter_ != nullptr && emitter_->glow > 0.0f && cv.perspective && object_.solid <= 0.0f) triangle_glow(view, v, emitter_->glow);
    if (gem && cv.perspective) triangle_glow(view, v, 1.5f);
    if ((!scene_ok_ && !backdrop_light_) || !cv.perspective) return;
    if (faded_ && triangle_color(v).a < 0.5f) return;
    View& vw = views_[view];
    if (!backdrop_light_) {
        if (vw.scene_tris == 0) {
            vw.first_seq = seq_;
            vw.color_image = cimg_addr_;
            std::memcpy(vw.scissor, scissor_, sizeof(scissor_));
        }
        vw.scene_tris++;
        scene_started_ = true;
    }
    if ((geom_ & kGLighting) != 0 && num_lights_ > 0) {
        for (int k = 0; k < 3; k++) {
            vw.sun[k] += light_dir_[0][k];
            vw.sun_col[k] += light_col_[0][k];
        }
        vw.sun_count++;
    }

    Frame& f = *frame_;
    float e1[3], e2[3], fn[3];
    for (int k = 0; k < 3; k++) {
        e1[k] = v[1]->world[k] - v[0]->world[k];
        e2[k] = v[2]->world[k] - v[0]->world[k];
    }
    fn[0] = e1[1] * e2[2] - e1[2] * e2[1];
    fn[1] = e1[2] * e2[0] - e1[0] * e2[2];
    fn[2] = e1[0] * e2[1] - e1[1] * e2[0];
    normalize3(fn);
    uint32_t mat_index = (geom_ & kGLighting) != 0 ? lit_material() : material_;
    if (gem || (v[0]->object && (object_.solid > 0.0f || (object_.sprites && (f.materials[mat_index].flags & kCutout) != 0)))) {
        const auto [it, fresh] = glow_materials_.try_emplace(mat_index, uint32_t(f.materials.size()));
        if (fresh) {
            Material m = f.materials[mat_index];
            m.flags |= kGlow;
            f.materials.push_back(m);
        }
        mat_index = it->second;
    }
    if ((f.materials[mat_index].flags & kGlow) != 0) {
        // (A sea of lava is not as bright as a lamp.)
        const float strength = emitter_ != nullptr && emitter_->emission > 0.0f ? 0.28f : 1.0f;
        if (!f.shining.empty() && f.shining.back().first + f.shining.back().count == number && f.shining.back().strength == strength) {
            f.shining.back().count++;
        } else {
            f.shining.push_back({number, 1, strength});
        }
    }
    const Material& mat = f.materials[mat_index];
    const bool textured = mat.texture >= 0;
    const Tile& t = tiles_[mat_tile_];
    const float inv_w = 1.0f / float(mat_shape_.w), inv_h = 1.0f / float(mat_shape_.h);
    Triangle tri;
    tri.material = mat_index;
    for (int k = 0; k < 3; k++) {
        VtxSlot& s = *v[k];
        if (s.lit && s.out_key == material_key_) {
            tri.v[k] = s.out;
            continue;
        }
        Vertex o;
        std::memcpy(o.pos, s.world, sizeof(o.pos));
        std::memcpy(o.prev, s.prev, sizeof(o.prev));
        o.load = s.load;
        std::memcpy(o.normal, s.lit ? s.normal : fn, sizeof(o.normal));
        if (!textured) {
            o.uv[0] = o.uv[1] = 0.0f;
        } else if (s.texgen) {
            o.uv[0] = s.st[0];
            o.uv[1] = s.st[1];
        } else {
            o.uv[0] = (tex_shift(s.st[0], t.shifts) / 32.0f - float(t.uls) / 4.0f) * inv_w;
            o.uv[1] = (tex_shift(s.st[1], t.shiftt) / 32.0f - float(t.ult) / 4.0f) * inv_h;
        }
        o.color = uses_shade_ ? s.color : (mat.flags & kFog) != 0 ? s.color | 0x00FFFFFFu : 0xFFFFFFFFu;
        tri.v[k] = uint32_t(f.vertices.size());
        f.vertices.push_back(o);
        if (s.lit) {
            s.out = tri.v[k];
            s.out_key = material_key_;
        }
    }
    f.triangles.push_back(tri);
    tri_view_.push_back(uint16_t(view));
}

void Capturer::load_block(uint32_t w0, uint32_t w1) {
    const Tile& t = tiles_[(w1 >> 24) & 7];
    const uint32_t uls = (w0 >> 12) & 0xFFF, ult = w0 & 0xFFF, lrs = (w1 >> 12) & 0xFFF, dxt = w1 & 0xFFF;
    if (lrs < uls) return;
    const uint32_t texels = lrs - uls + 1, siz = timg_siz_;
    const uint32_t bytes = siz == 0 ? (texels + 1) / 2 : texels << (siz - 1);
    const uint32_t src = timg_addr_ + (((ult * timg_w_ + uls) << siz) >> 1);
    const uint32_t words = std::min<uint32_t>((bytes + 7) / 8, 512);
    if (src + words * 8 > kLimit) return;
    for (uint32_t w = 0; w < words; w++) {
        const bool odd = (((w * dxt) >> 11) & 1) != 0;
        const uint32_t s = src + w * 8;
        if (siz == 3) {
            for (uint32_t j = 0; j < 2; j++) {
                const uint32_t c = rd32(rdram_, s + j * 4);
                const uint32_t i = ((uint32_t(t.tmem) * 4 + w * 2 + j) ^ (odd ? 2 : 0)) & 0x3FF;
                tmem_.set16(i * 2, uint16_t(c >> 16));
                tmem_.set16(0x800 + i * 2, uint16_t(c));
            }
            continue;
        }
        const uint32_t dst = (uint32_t(t.tmem) + w) * 8;
        uint32_t a, b;
        if ((s & 3) == 0) {
            a = rd32(rdram_, s);
            b = rd32(rdram_, s + 4);
        } else {
            a = (uint32_t(rd8(rdram_, s)) << 24) | (uint32_t(rd8(rdram_, s + 1)) << 16) |
                (uint32_t(rd8(rdram_, s + 2)) << 8) | rd8(rdram_, s + 3);
            b = (uint32_t(rd8(rdram_, s + 4)) << 24) | (uint32_t(rd8(rdram_, s + 5)) << 16) |
                (uint32_t(rd8(rdram_, s + 6)) << 8) | rd8(rdram_, s + 7);
        }
        tmem_.word(dst) = odd ? b : a;
        tmem_.word(dst + 4) = odd ? a : b;
    }
}

void Capturer::load_tile(uint32_t w0, uint32_t w1) {
    Tile& t = tiles_[(w1 >> 24) & 7];
    const uint32_t uls = (w0 >> 12) & 0xFFF, ult = w0 & 0xFFF, lrs = (w1 >> 12) & 0xFFF, lrt = w1 & 0xFFF;
    t.uls = uint16_t(uls);
    t.ult = uint16_t(ult);
    t.lrs = uint16_t(lrs);
    t.lrt = uint16_t(lrt);
    const uint32_t sl = uls >> 2, tl = ult >> 2, shi = lrs >> 2, th = lrt >> 2;
    if (shi < sl || th < tl) return;
    const uint32_t siz = timg_siz_;
    const uint32_t rows = std::min<uint32_t>(th - tl + 1, 1024), cols = shi - sl + 1;
    for (uint32_t j = 0; j < rows; j++) {
        const uint32_t row = timg_addr_ + ((((tl + j) * timg_w_ + sl) << siz) >> 1);
        const uint32_t base = uint32_t(t.tmem) + j * t.line;
        if (siz == 3) {
            for (uint32_t i = 0; i < cols && i < 1024; i++) {
                const uint32_t c = rd32(rdram_, row + i * 4);
                const uint32_t x = ((base * 4 + i) ^ ((j & 1) ? 2 : 0)) & 0x3FF;
                tmem_.set16(x * 2, uint16_t(c >> 16));
                tmem_.set16(0x800 + x * 2, uint16_t(c));
            }
            continue;
        }
        const uint32_t row_bytes = std::min<uint32_t>(siz == 0 ? (cols + 1) / 2 : cols << (siz - 1), 4096);
        const uint32_t odd = (j & 1) ? 4 : 0;
        const uint32_t dst = base * 8;
        if ((row & 3) == 0 && (row_bytes & 3) == 0) {
            for (uint32_t k = 0; k < row_bytes; k += 4) tmem_.word((dst + k) ^ odd) = rd32(rdram_, row + k);
        } else {
            for (uint32_t k = 0; k < row_bytes; k++) tmem_.set8((dst + k) ^ odd, rd8(rdram_, row + k));
        }
    }
}

void Capturer::load_tlut(uint32_t w0, uint32_t w1) {
    const Tile& t = tiles_[(w1 >> 24) & 7];
    const uint32_t uls = (w0 >> 12) & 0xFFF, lrs = (w1 >> 12) & 0xFFF;
    if (lrs < uls) return;
    const uint32_t count = std::min<uint32_t>((lrs >> 2) - (uls >> 2) + 1, 256);
    const uint32_t src = timg_addr_ + (uls >> 2) * 2;
    for (uint32_t i = 0; i < count; i++) {
        const uint16_t c = rd16(rdram_, src + i * 2);
        const uint32_t dst = (uint32_t(t.tmem) + i) * 8;
        for (uint32_t k = 0; k < 8; k += 2) tmem_.set16(dst + k, c);
    }
}

void Capturer::rect(float x0, float y0, float x1, float y1, int tile, float s0, float t0, float dsdx, float dtdy,
                    bool flip, bool textured) {
    if (!frame_target_) return;
    seq_++;
    merge_scissor();
    RectRecord r{};
    r.seq = seq_;
    r.x0 = x0;
    r.y0 = y0;
    r.x1 = x1;
    r.y1 = y1;
    r.cx0 = std::max(x0, float(scissor_[0]) / 4.0f);
    r.cy0 = std::max(y0, float(scissor_[1]) / 4.0f);
    r.cx1 = std::min(x1, float(scissor_[2]) / 4.0f);
    r.cy1 = std::min(y1, float(scissor_[3]) / 4.0f);
    if (r.cx0 >= r.cx1 || r.cy0 >= r.cy1) return;
    if (log_) {
        std::fprintf(stdout, "[halberd] pt: rect %.1f %.1f %.1f %.1f seq %u started %d textured %d cycle %u om_l %08X cimg %06X\n",
                     r.cx0, r.cy0, r.cx1, r.cy1, seq_, scene_started_, textured, (om_h_ >> 20) & 3, om_l_, cimg_addr_);
        std::fflush(stdout);
    }
    if (!scene_started_ && textured) backdrop_rect((r.cx1 - r.cx0) * (r.cy1 - r.cy0), tile, true);
    r.slot = -1;
    r.ak = 0.0f;
    r.ac = 1.0f;
    r.before = uint32_t(frame_->triangles.size());
    const uint32_t cycle = (om_h_ >> 20) & 3;
    if (cycle == 3) {  // fill
        rects_.push_back(r);
        return;
    }
    const Coverage cover = coverage(tile, textured);
    r.ak = cover.ak, r.ac = cover.ac, r.slot = cover.slot;
    if (r.ak != 0.0f) {
        const Tile& t = tiles_[tile & 7];
        r.s0 = tex_shift(s0, t.shifts) / 32.0f - float(t.uls) / 4.0f;
        r.t0 = tex_shift(t0, t.shiftt) / 32.0f - float(t.ult) / 4.0f;
        r.dsdx = tex_shift(dsdx, t.shifts);
        r.dtdy = tex_shift(dtdy, t.shiftt);
        r.flip = flip;
    } else if (r.ac < 0.5f) {
        return;  // see-through: a translucent effect
    }
    rects_.push_back(r);
}

// Where what is drawn covers what is under it: by alpha, where the blender or
// the alpha compare uses it.
Capturer::Coverage Capturer::coverage(int tile, bool textured) {
    Coverage r;
    const uint32_t cycle = (om_h_ >> 20) & 3;
    const uint32_t sh = cycle == 1 ? 0 : 2;
    const uint32_t p = (om_l_ >> (28 + sh)) & 3, a = (om_l_ >> (24 + sh)) & 3, m = (om_l_ >> (20 + sh)) & 3,
                   b = (om_l_ >> (16 + sh)) & 3;
    const bool blend_alpha = (om_l_ & kForceBl) != 0 && p == 0 && a == 0 && m == 1 && b == 0;
    const bool compare = (om_l_ & kAcMask) == kAcThreshold;
    if (cycle == 2) {  // copy: texels as they are
        if (compare && textured) r.ak = 1.0f, r.ac = 0.0f;
    } else if (blend_alpha || compare || (om_l_ & kCvgXAlpha) != 0) {
        CombIn in;
        in.prim = unpack(prim_);
        in.env = unpack(env_);
        in.prim_lod = prim_lod_;
        in.shade = {1, 1, 1, 1};
        in.tex0 = in.tex1 = {1, 1, 1, 0};
        const float a0 = eval_combiner(comb_, cycle == 1, in).a;
        in.tex0 = in.tex1 = {1, 1, 1, 1};
        const float a1 = eval_combiner(comb_, cycle == 1, in).a;
        r.ac = a0;
        r.ak = textured ? a1 - a0 : 0.0f;
        if (!textured) r.ac = a1;
    }
    if (r.ak != 0.0f) r.slot = texture_slot(tile, false);
    return r;
}

// A texture's average texel (colour weighted by alpha, and alpha).
const float* Capturer::texture_mean(int slot) {
    CachedTexture& c = cache_[slot];
    if (!c.mean_valid) {
        double sum[4] = {};
        for (uint32_t t : c.tex.rgba) {
            const double a = double(t >> 24) / 255.0;
            for (int k = 0; k < 3; k++) sum[k] += double((t >> (8 * k)) & 0xFF) / 255.0 * a;
            sum[3] += a;
        }
        const double n = std::max<double>(double(c.tex.rgba.size()), 1.0);
        for (int k = 0; k < 3; k++) c.mean[k] = sum[3] > 0.0 ? float(sum[k] / sum[3]) : 0.0f;
        c.mean[3] = float(sum[3] / n);
        c.mean_valid = true;
    }
    return c.mean;
}

// Whether a cut-out texture is mostly the thing itself (a ball fills three quarters of its picture).
bool Capturer::mostly_solid(int slot) {
    CachedTexture& c = cache_[slot];
    if (c.solid < 0) {
        size_t n = 0;
        for (uint32_t t : c.tex.rgba) n += (t >> 24) >= 0xE0 ? 1 : 0;
        c.solid = n * 100 >= c.tex.rgba.size() * 55 ? 1 : 0;
    }
    return c.solid == 1;
}

const Glassy* Capturer::glassy_of(int slot) {
    CachedTexture& c = cache_[slot];
    if (!c.glassy_known) {
        c.glassy_known = true;
        uint64_t h = 0;
        for (uint32_t t : c.tex.rgba) h = mix(h, t);
        h = mix(h, c.tex.width);
        for (const Glassy& g : kGlassy) {
            if (g.texture == h) c.glassy = &g;
        }
    }
    return c.glassy;
}

const Emitter* Capturer::emitter_of(int slot) {
    CachedTexture& c = cache_[slot];
    if (!c.emitter_known) {
        c.emitter_known = true;
        uint64_t h = 0;
        for (uint32_t t : c.tex.rgba) h = mix(h, t);
        h = mix(h, c.tex.width);
        uint64_t sum = 0;
        for (uint32_t t : c.tex.rgba) sum += t;
        for (const Emitter& e : kEmitters) {
            if (e.texture == h || e.texture == sum) c.emitter = &e;
        }
    }
    return c.emitter;
}

// A texture rectangle drawn before the scene: part of the backdrop, whose
// colour stands for the sky's light.
void Capturer::backdrop_rect(float area, int tile, bool textured) {
    const uint32_t cycle = (om_h_ >> 20) & 3;
    if (!textured || cycle == 3) return;
    const float* m = texture_mean(texture_slot(tile, cycle != 2));
    const float w = area * m[3];
    for (int k = 0; k < 3; k++) backdrop_.sum[k] += m[k] * w;
    backdrop_.area += w;
}

// A triangle's colour, its texture's mean in it.
C4 Capturer::triangle_color(VtxSlot* const v[3]) {
    const uint32_t cycle = (om_h_ >> 20) & 3;
    if (backdrop_key_ != material_key_) {
        backdrop_key_ = material_key_;
        backdrop_texel_ = {1, 1, 1, 1};
        if (tex_on_) {
            const float* m = texture_mean(texture_slot(tex_tile_, false));
            backdrop_texel_ = {m[0], m[1], m[2], m[3]};
        }
    }
    CombIn in;
    in.prim = unpack(prim_);
    in.env = unpack(env_);
    in.prim_lod = prim_lod_;
    in.tex0 = in.tex1 = backdrop_texel_;
    in.shade = {0, 0, 0, 0};
    for (int k = 0; k < 3; k++) {
        const uint32_t c = v[k]->color;  // 0xAABBGGRR
        in.shade.r += float(c & 0xFF) / 765.0f;
        in.shade.g += float((c >> 8) & 0xFF) / 765.0f;
        in.shade.b += float((c >> 16) & 0xFF) / 765.0f;
        in.shade.a += float(c >> 24) / 765.0f;
    }
    return eval_combiner(comb_, cycle == 1, in);
}

// ---------------------------------------------------------------- glow
//
// What gives off light, by what the game says it is drawing: an object sets
// its model as segment 4, and the object lists have its kind.
//   - stars to pick up, power stars, crystals, the enemy that is a flame,
//     Pix's three (each in its colour), and on the planet select Pop Star;
//   - what is see-through of Kirby's and his helpers' models and of what they
//     throw: the flames, ice and sparks of the powers, bombs;
//   - the game's particles (func_8009E8F4), but a level's own (its petals and
//     snow, banks 6 and 7).
// Each lights in its own colour, a grey one (dust, smoke) hardly. Parts near
// each other and of one colour are one light.

void Capturer::object_drawn(uint32_t model) {
    constexpr uint32_t kJob = 0x800DD710, kModelAt = 0x800DF4D0, kModelId = 0x800E02D0;  // by slot
    constexpr uint32_t kSlots = 0x70;
    constexpr uint32_t kStar = 0x100CB, kBlueStar = 0x100D2, kCrystal = 0x100CC, kPix = 0x10071, kSpace = 0x3000A, kPopStar = 0x3000B;
    constexpr uint32_t kFlame = 0x10032;  // the enemy that is a flame (kind 28)
    constexpr uint32_t kSpark = 0x10007;  // the one that is a spark, on chains and rails (kind 6)
    constexpr uint32_t kSparky = 0x1004E;  // its sparks alone (kind 65)
    if (object_.body) material_valid_ = false;
    object_ = {};
    if (model == 0) return;
    for (uint32_t s = 0; s < kSlots; s++) {
        if ((rd32(rdram_, kModelAt + 4 * s) & 0x00FFFFFF) != model) continue;
        const uint32_t job = rd32(rdram_, kJob + 4 * s), id = rd32(rdram_, kModelId + 4 * s);
        if (job == 0xFFFFFFFF) continue;
        object_.level = job == 0x24;
        if (job >= 0x12 && job <= 0x1F && job != 0x17 && job != 0x19 && job != 0x1C) object_.shapes = 1.0f;  // (Kirby, helpers, what they throw, effects; not enemies, bosses, items)
        object_.body = job == 0x17 || job == 0x18 || job == 0x19 || job == 0x1C;  // (enemies, bosses, items)
        if (object_.body) material_valid_ = false;
        object_.sprites = id == kSpace;
        if (id == kStar || id == kBlueStar || job == 0x1F) {
            object_.solid = 0.35f;
        } else if (id == kCrystal || id == kPopStar) {
            object_.solid = 1.0f;
        } else if (id == kPix) {
            object_.solid = 2.6f;
        } else if (id == kFlame) {
            object_.solid = 4.5f;
        } else if (id == kSpark) {
            object_.solid = 3.0f;
        } else if (id == kSparky) {
            object_.shapes = 1.5f;
        }
        return;
    }
}

void Capturer::add_glow(int view, const float pos[3], const C4& color, float area, float strength) {
    constexpr float kNear = 90.0f, kSameHue = 0.93f;
    const float high = std::max({color.r, color.g, color.b}), low = std::min({color.r, color.g, color.b});
    if (!(high > 0.05f) || !(area > 0.0f) || !std::isfinite(area + pos[0] + pos[1] + pos[2])) return;
    const float vivid = (high - low) / high;
    const float weight = area * strength * std::min(high, 1.0f) * (0.2f + 0.8f * vivid);
    // Its hue, a little stronger than it looks (its bright middle is near white).
    float hue[3] = {color.r / high, color.g / high, color.b / high};
    for (float& h : hue) h = std::pow(h, 1.5f);
    const float hl = std::sqrt(hue[0] * hue[0] + hue[1] * hue[1] + hue[2] * hue[2]);
    for (GlowPart& g : glow_parts_) {
        if (g.view != view) continue;
        float d2 = 0.0f, dot = 0.0f, gl = 0.0f;
        for (int k = 0; k < 3; k++) {
            const float d = g.pos[k] / g.weight - pos[k];
            d2 += d * d;
            dot += g.color[k] * hue[k];
            gl += g.color[k] * g.color[k];
        }
        if (d2 > kNear * kNear || dot < kSameHue * hl * std::sqrt(gl)) continue;
        for (int k = 0; k < 3; k++) g.pos[k] += pos[k] * weight, g.color[k] += hue[k] * weight;
        g.weight += weight;
        g.area += area;
        return;
    }
    if (glow_parts_.size() >= 256) return;
    glow_parts_.push_back({view, {pos[0] * weight, pos[1] * weight, pos[2] * weight}, {hue[0] * weight, hue[1] * weight, hue[2] * weight}, weight, area});
}

void Capturer::triangle_glow(int view, VtxSlot* const v[3], float strength) {
    float pos[3], e1[3], e2[3];
    for (int k = 0; k < 3; k++) {
        pos[k] = (v[0]->world[k] + v[1]->world[k] + v[2]->world[k]) / 3.0f;
        e1[k] = v[1]->world[k] - v[0]->world[k];
        e2[k] = v[2]->world[k] - v[0]->world[k];
    }
    const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    add_glow(view, pos, triangle_color(v), 0.5f * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), strength);
}

// The live particles (D_800D69C8, 16 lists: a colour, a size and a place each,
// in its emitter's space if it has one).
void Capturer::particle_glows(int main_view) {
    constexpr uint32_t kLists = 0x800D69C8;
    const auto real = [&](uint32_t a) {
        float x;
        const uint32_t w = rd32(rdram_, a);
        std::memcpy(&x, &w, 4);
        return x;
    };
    const auto ram = [](uint32_t a) { return (a >> 24) == 0x80 && (a & 0x00FFFFFF) < 0x00800000 && (a & 3) == 0; };
    int seen = 0;
    for (uint32_t list = 0; list < 16; list++) {
        for (uint32_t p = rd32(rdram_, kLists + 4 * list); ram(p) && seen < 400; p = rd32(rdram_, p), seen++) {
            const uint32_t flags = rd16(rdram_, p + 0x06), bank = rd8(rdram_, p + 0x08) & 7;
            if (bank >= 6 || (flags & 0x0800) != 0) continue;  // (a level's own; paused)
            const float size = real(p + 0x44);
            const C4 prim = unpack(rd32(rdram_, p + 0x4C)), env = unpack(rd32(rdram_, p + 0x54));
            if (!(size > 0.5f) || !(size < 400.0f) || prim.a < 0.1f) continue;
            const bool both = (flags & 0x0080) != 0;  // (its texture goes from one to the other)
            const C4 color = both ? C4{(prim.r + env.r) * 0.5f, (prim.g + env.g) * 0.5f, (prim.b + env.b) * 0.5f, prim.a} : prim;
            if (std::max({color.r, color.g, color.b}) < 0.6f) continue;  // (smoke)
            float pos[3] = {real(p + 0x24), real(p + 0x28), real(p + 0x2C)};
            if (const uint32_t emitter = rd32(rdram_, p + 0x60); ram(emitter)) {
                float at[3];
                for (int k = 0; k < 3; k++) {
                    at[k] = real(emitter + 0x2C + 48 + 4 * k);
                    for (int r = 0; r < 3; r++) at[k] += pos[r] * real(emitter + 0x2C + 16 * r + 4 * k);
                }
                std::memcpy(pos, at, sizeof(pos));
            }
            add_glow(main_view, pos, color, size * size * prim.a, 1.2f);
        }
    }
}

void Capturer::finish_glows(int main_view) {
    Frame& f = *frame_;
    std::sort(glow_parts_.begin(), glow_parts_.end(), [](const GlowPart& a, const GlowPart& b) { return a.weight > b.weight; });
    for (const GlowPart& g : glow_parts_) {
        if (g.view != main_view) continue;
        if (f.glows.size() >= kMostGlows || g.weight < 25.0f) break;
        const float size = std::sqrt(g.area), strength = g.weight / g.area;
        Glow out;
        for (int k = 0; k < 3; k++) out.pos[k] = g.pos[k] / g.weight, out.color[k] = g.color[k] / g.weight * std::min(strength, 3.6f);
        out.body = size * 0.45f;
        out.reach = std::clamp(size * 10.0f * std::max(std::sqrt(strength), 1.0f), 160.0f, 2000.0f);
        f.glows.push_back(out);
    }
}

// A triangle drawn before the scene, not into it (a level's backdrop drawn
// in 3D): its colour, by its area on screen.
void Capturer::backdrop_triangle(const float xy[6], VtxSlot* const v[3]) {
    // The triangle cut to the frame.
    float poly[2][16];
    int n = 3;
    for (int k = 0; k < 6; k++) poly[0][k] = xy[k];
    const float lim[4] = {0.0f, 0.0f, 320.0f, 240.0f};
    for (int e = 0; e < 4 && n > 0; e++) {
        const int axis = e & 1;
        const bool low = e < 2;
        const float* in = poly[e & 1];
        float* out = poly[(e + 1) & 1];
        int m = 0;
        for (int i = 0; i < n && m < 7; i++) {
            const float* a = &in[i * 2];
            const float* b = &in[((i + 1) % n) * 2];
            const bool ain = low ? a[axis] >= lim[e] : a[axis] <= lim[e];
            const bool bin = low ? b[axis] >= lim[e] : b[axis] <= lim[e];
            if (ain) {
                out[m * 2] = a[0], out[m * 2 + 1] = a[1], m++;
            }
            if (ain != bin && m < 8) {
                const float t = (lim[e] - a[axis]) / (b[axis] - a[axis]);
                out[m * 2] = a[0] + (b[0] - a[0]) * t, out[m * 2 + 1] = a[1] + (b[1] - a[1]) * t, m++;
            }
        }
        n = m;
    }
    float area = 0.0f;
    for (int i = 0; i < n; i++) {
        const float* a = &poly[0][i * 2];
        const float* b = &poly[0][((i + 1) % n) * 2];
        area += a[0] * b[1] - b[0] * a[1];
    }
    area = std::fabs(area) * 0.5f;
    if (!(area > 0.0f)) return;
    if (((om_h_ >> 20) & 3) >= 2) return;
    const C4 c = triangle_color(v);
    backdrop_.sum[0] += c.r * area;
    backdrop_.sum[1] += c.g * area;
    backdrop_.sum[2] += c.b * area;
    backdrop_.area += area;
}

void Capturer::s2dex_object(uint8_t op, uint32_t addr) {
    if (addr + 48 > kLimit) return;
    auto s16 = [&](uint32_t o) { return float(int16_t(rd16(rdram_, addr + o))); };
    auto u16 = [&](uint32_t o) { return float(rd16(rdram_, addr + o)); };
    if (op == kBg1Cyc || op == kBgCopy) {
        const float x = s16(4) / 4.0f, w = u16(6) / 4.0f, y = s16(12) / 4.0f, h = u16(14) / 4.0f;
        rect(x, y, x + w, y + h, 0, 0, 0, 0, 0, false, false);
        return;
    }
    if (op == kObjLdtxSprite || op == kObjLdtxRect || op == kObjLdtxRectR) addr += 24;  // after the uObjTxtr
    const float ox = s16(0) / 4.0f, oy = s16(8) / 4.0f;
    const float sw = std::max(u16(2), 1.0f) / 1024.0f, sh = std::max(u16(10), 1.0f) / 1024.0f;
    const float w = u16(4) / 32.0f / sw, h = u16(12) / 32.0f / sh;
    if (op == kObjRectangle || op == kObjLdtxRect) {
        rect(ox, oy, ox + w, oy + h, 0, 0, 0, 0, 0, false, false);
        return;
    }
    // Through the 2D matrix (uObjMtx / uObjSubMtx).
    const float bx = std::max(obj_mtx_[6], 1.0f) / 1024.0f, by = std::max(obj_mtx_[7], 1.0f) / 1024.0f;
    if (op == kObjRectangleR || op == kObjLdtxRectR) {
        const float x = obj_mtx_[4] / 4.0f + ox / bx, y = obj_mtx_[5] / 4.0f + oy / by;
        rect(x, y, x + w / bx, y + h / by, 0, 0, 0, 0, 0, false, false);
        return;
    }
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (int c = 0; c < 4; c++) {
        const float x = ox + ((c & 1) ? w : 0.0f), y = oy + ((c & 2) ? h : 0.0f);
        const float sx = obj_mtx_[0] * x + obj_mtx_[1] * y + obj_mtx_[4] / 4.0f;
        const float sy = obj_mtx_[2] * x + obj_mtx_[3] * y + obj_mtx_[5] / 4.0f;
        lo[0] = std::min(lo[0], sx);
        lo[1] = std::min(lo[1], sy);
        hi[0] = std::max(hi[0], sx);
        hi[1] = std::max(hi[1], sy);
    }
    rect(lo[0], lo[1], hi[0], hi[1], 0, 0, 0, 0, 0, false, false);
}

void Capturer::walk(uint32_t dl, uint32_t ucode_data) {
    uint32_t stack[32];
    int sp = 0;
    uint32_t pc = dl & 0x00FFFFF8;
    bool s2dex = halberd::ucode_is_s2dex(rdram_, ucode_data);
    uint32_t half1 = 0;
    auto next_op = [&](uint32_t a) { return uint8_t(rd32(rdram_, a) >> 24); };

    for (int n = 0; n < (1 << 20); n++) {
        if (pc + 8 > kLimit) return;
        const uint32_t w0 = rd32(rdram_, pc), w1 = rd32(rdram_, pc + 4);
        const uint8_t op = uint8_t(w0 >> 24);
        pc += 8 + halberd::ex_command_data(w0);
        if (s2dex) {
            switch (op) {
                case kObjRectangle:
                case kObjSprite:
                case kObjLdtxSprite:
                case kObjLdtxRect:
                case kObjLdtxRectR:
                case kBg1Cyc:
                case kBgCopy:
                case kObjRectangleR:
                    s2dex_object(op, resolve(w1));
                    continue;
                case kObjMoveMem: {
                    const uint32_t idx = (w0 >> 16) & 0xFF, a = resolve(w1);
                    if (idx == 0) {
                        for (int k = 0; k < 4; k++) {
                            obj_mtx_[k] = float(int32_t(rd32(rdram_, a + k * 4))) / 65536.0f;
                        }
                        for (int k = 0; k < 4; k++) obj_mtx_[4 + k] = float(int16_t(rd16(rdram_, a + 16 + k * 2)));
                    } else if (idx == 2) {
                        for (int k = 0; k < 4; k++) obj_mtx_[4 + k] = float(int16_t(rd16(rdram_, a + k * 2)));
                    }
                    obj_mtx_[6] = float(uint16_t(int16_t(obj_mtx_[6])));
                    obj_mtx_[7] = float(uint16_t(int16_t(obj_mtx_[7])));
                    continue;
                }
                case 0x05:  // G_OBJ_LOADTXTR: TMEM no longer known here
                    material_valid_ = false;
                    continue;
                default:
                    break;
            }
        } else {
            switch (op) {
                case kOpVtx: {
                    const int count = int((w0 >> 12) & 0xFF);
                    from_object_ = (w1 >> 24) == 4;
                    load_vertices(resolve(w1), count, int((w0 >> 1) & 0x7F) - count);
                    continue;
                }
                case kOpModifyVtx: {
                    const uint32_t where = (w0 >> 16) & 0xFF, slot = (w0 & 0xFFFF) / 2;
                    if (slot >= 64) continue;
                    VtxSlot& v = vtx_[slot];
                    if (where == 0x10) {
                        v.color = abgr(w1);
                    } else if (where == 0x14) {
                        v.st[0] = float(int16_t(w1 >> 16));
                        v.st[1] = float(int16_t(w1 & 0xFFFF));
                        v.texgen = false;
                    }
                    v.out_key = 0;
                    continue;
                }
                case kOpTri1:
                    triangle(int((w0 >> 16) & 0xFF) / 2, int((w0 >> 8) & 0xFF) / 2, int(w0 & 0xFF) / 2);
                    continue;
                case kOpTri2:
                case kOpQuad:
                    triangle(int((w0 >> 16) & 0xFF) / 2, int((w0 >> 8) & 0xFF) / 2, int(w0 & 0xFF) / 2);
                    triangle(int((w1 >> 16) & 0xFF) / 2, int((w1 >> 8) & 0xFF) / 2, int(w1 & 0xFF) / 2);
                    continue;
                case kOpBranchZ: {
                    // RT64 is set to always take depth branches (f3dex.forceBranch).
                    const uint32_t target = resolve(half1) & 0x00FFFFF8;
                    if (target >= kLimit) return;
                    pc = target;
                    continue;
                }
                case kOpTexture:
                    tex_scale_s_ = uint16_t(w1 >> 16);
                    tex_scale_t_ = uint16_t(w1 & 0xFFFF);
                    tex_tile_ = uint8_t((w0 >> 8) & 7);
                    tex_on_ = ((w0 >> 1) & 0x7F) != 0;
                    material_valid_ = false;
                    continue;
                case kOpSpecial1:  // the combined matrix, now (its numbers are written over next)
                    if ((w0 & 1) != 0) {
                        mvp_ = mul(mv_, proj_);
                        mtx_dirty_ = false;
                        inserted_ = true;
                    }
                    continue;
                case kOpPopMtx:
                    for (uint32_t k = w1 / 64; k > 0 && mv_sp_ > 0; k--) mv_ = mv_stack_[--mv_sp_];
                    mtx_dirty_ = true;
                    continue;
                case kOpGeometryMode:
                    geom_ = (geom_ & (w0 & 0x00FFFFFF)) | w1;
                    material_valid_ = false;
                    continue;
                case kOpMtx: {
                    const uint32_t params = w0 & 0xFF, a = resolve(w1);
                    if (a + 64 > kLimit) continue;
                    const M4 m = read_mtx(rdram_, a);
                    const bool load = (params & 2) != 0;
                    if ((params & 4) != 0) {
                        proj_ = load ? m : mul(m, proj_);
                        view_valid_ = false;
                    } else {
                        if ((params & 1) == 0 && mv_sp_ < 32) mv_stack_[mv_sp_++] = mv_;  // G_MTX_PUSH, inverted
                        mv_ = load ? m : mul(m, mv_);
                    }
                    mtx_dirty_ = true;
                    continue;
                }
                case kOpMoveMem: {
                    const uint32_t idx = w0 & 0xFF, a = resolve(w1);
                    if (idx == kMvViewport) {
                        for (int k = 0; k < 8; k++) vp_raw_[k] = int16_t(rd16(rdram_, a + k * 2));
                        view_valid_ = false;
                    } else if (idx == kMvMatrix) {
                        if (a + 64 > kLimit) continue;
                        mvp_ = read_mtx(rdram_, a);
                        inserted_ = true;
                        mtx_dirty_ = false;
                    } else if (idx == kMvLight) {
                        const uint32_t ofs = ((w0 >> 8) & 0xFF) * 8, len = ((w0 >> 19) & 0x1F) * 8 + 8;
                        for (uint32_t k = 0; k < len && ofs + k < sizeof(lightmem_); k++) {
                            lightmem_[ofs + k] = rd8(rdram_, a + k);
                        }
                        lights_dirty_ = true;
                    }
                    continue;
                }
                default:
                    break;
            }
        }
        switch (op) {
            case kOpMoveWord: {
                const uint32_t index = (w0 >> 16) & 0xFF, offset = w0 & 0xFFFF;
                if (index == kMwForceMtx) {
                    mtx_dirty_ = w1 == 0;
                } else if (index == kMwMatrix) {
                    // Two of the combined matrix's numbers, their whole or fractional halves.
                    const uint32_t at = offset & 0x3F, first = (at & 0x1F) / 2;
                    for (uint32_t k = 0; k < 2 && offset < 0x40; k++) {
                        float& x = mvp_.m[(first + k) / 4][(first + k) % 4];
                        const uint32_t half = k == 0 ? w1 >> 16 : w1 & 0xFFFF, was = uint32_t(int32_t(x * 65536.0f));
                        x = float(int32_t(at >= 0x20 ? (was & 0xFFFF0000u) | half : (half << 16) | (was & 0xFFFFu))) / 65536.0f;
                    }
                    if (offset < 0x40) inserted_ = true;
                } else if (index == kMwSegment) {
                    seg_[(offset >> 2) & 0xF] = w1 & 0x00FFFFFF;
                    if (((offset >> 2) & 0xF) == 4) object_drawn(w1 & 0x00FFFFFF);
                } else if (index == kMwFog) {
                    fog_mul_ = float(int16_t(w1 >> 16));
                    fog_offset_ = float(int16_t(w1 & 0xFFFF));
                } else if (index == kMwNumLight) {
                    num_lights_ = int(w1 / 24);
                    lights_dirty_ = true;
                } else if (index == kMwLightCol) {
                    for (uint32_t k = 0; k < 4; k++) {
                        if (48 + offset + k < sizeof(lightmem_)) lightmem_[48 + offset + k] = uint8_t(w1 >> (24 - 8 * k));
                    }
                    lights_dirty_ = true;
                }
                break;
            }
            case kOpLoadUcode:
                s2dex = halberd::ucode_is_s2dex(rdram_, half1);
                break;
            case kOpDl: {
                const uint32_t target = resolve(w1) & 0x00FFFFF8;
                if (target >= kLimit) break;
                if (((w0 >> 16) & 0xFF) == 0) {
                    if (sp == 32) return;
                    stack[sp++] = pc;
                }
                pc = target;
                break;
            }
            case kOpEndDl:
                if (sp == 0) return;
                pc = stack[--sp];
                break;
            case kOpRdpHalf1:
                half1 = w1;
                break;
            case kOpSetOtherModeL:
            case kOpSetOtherModeH: {
                const uint32_t len = (w0 & 0xFF) + 1, shift = 32 - ((w0 >> 8) & 0xFF) - len;
                const uint32_t mask = uint32_t(((uint64_t(1) << len) - 1) << shift);
                uint32_t& mode = op == kOpSetOtherModeL ? om_l_ : om_h_;
                mode = (mode & ~mask) | (w1 & mask);
                material_valid_ = false;
                break;
            }
            case kOpRdpSetOtherMode:
                om_h_ = w0 & 0x00FFFFFF;
                om_l_ = w1;
                material_valid_ = false;
                break;
            case kOpTexRect:
            case kOpTexRectFlip:
                // Followed by its two halves; in S2DEX2 0xE4 is also G_RDPHALF_0.
                if (next_op(pc) == kOpRdpHalf1 && next_op(pc + 8) == kOpRdpHalf2) {
                    const uint32_t h1 = rd32(rdram_, pc + 4), h2 = rd32(rdram_, pc + 12);
                    pc += 16;
                    const uint32_t cycle = (om_h_ >> 20) & 3;
                    float x1 = float((w0 >> 12) & 0xFFF) / 4.0f, y1 = float(w0 & 0xFFF) / 4.0f;
                    const float x0 = float((w1 >> 12) & 0xFFF) / 4.0f, y0 = float(w1 & 0xFFF) / 4.0f;
                    float dsdx = float(int16_t(h2 >> 16)) / 1024.0f;
                    const float dtdy = float(int16_t(h2 & 0xFFFF)) / 1024.0f;
                    if (cycle >= 2) {
                        x1 += 1.0f;
                        y1 += 1.0f;
                        if (cycle == 2) dsdx /= 4.0f;
                    }
                    rect(x0, y0, x1, y1, int((w1 >> 24) & 7), float(int16_t(h1 >> 16)), float(int16_t(h1 & 0xFFFF)),
                         dsdx, dtdy, op == kOpTexRectFlip, true);
                }
                break;
            case kOpSetScissor:
                scissor_[0] = (w0 >> 12) & 0xFFF;
                scissor_[1] = w0 & 0xFFF;
                scissor_[2] = (w1 >> 12) & 0xFFF;
                scissor_[3] = w1 & 0xFFF;
                break;
            case kOpLoadTlut:
                load_tlut(w0, w1);
                material_valid_ = false;
                break;
            case kOpSetTileSize: {
                Tile& t = tiles_[(w1 >> 24) & 7];
                t.uls = uint16_t((w0 >> 12) & 0xFFF);
                t.ult = uint16_t(w0 & 0xFFF);
                t.lrs = uint16_t((w1 >> 12) & 0xFFF);
                t.lrt = uint16_t(w1 & 0xFFF);
                material_valid_ = false;
                break;
            }
            case kOpLoadBlock:
                load_block(w0, w1);
                material_valid_ = false;
                break;
            case kOpLoadTile:
                load_tile(w0, w1);
                material_valid_ = false;
                break;
            case kOpSetTile: {
                Tile& t = tiles_[(w1 >> 24) & 7];
                t.fmt = uint8_t((w0 >> 21) & 7);
                t.siz = uint8_t((w0 >> 19) & 3);
                t.line = uint16_t((w0 >> 9) & 0x1FF);
                t.tmem = uint16_t(w0 & 0x1FF);
                t.pal = uint8_t((w1 >> 20) & 0xF);
                t.cmt = uint8_t((w1 >> 18) & 3);
                t.maskt = uint8_t((w1 >> 14) & 0xF);
                t.shiftt = uint8_t((w1 >> 10) & 0xF);
                t.cms = uint8_t((w1 >> 8) & 3);
                t.masks = uint8_t((w1 >> 4) & 0xF);
                t.shifts = uint8_t(w1 & 0xF);
                material_valid_ = false;
                break;
            }
            case kOpFillRect: {
                const uint32_t cycle = (om_h_ >> 20) & 3;
                const float add = cycle >= 2 ? 1.0f : 0.0f;
                rect(float((w1 >> 12) & 0xFFF) / 4.0f, float(w1 & 0xFFF) / 4.0f,
                     float((w0 >> 12) & 0xFFF) / 4.0f + add, float(w0 & 0xFFF) / 4.0f + add, 0, 0, 0, 0, 0, false, false);
                break;
            }
            case kOpSetFogColor:
                fog_ = w1;
                break;
            case kOpSetBlendColor:
                blend_ = w1;
                material_valid_ = false;
                break;
            case kOpSetPrimColor:
                prim_ = w1;
                prim_lod_ = float(w0 & 0xFF) / 255.0f;
                material_valid_ = false;
                break;
            case kOpSetEnvColor:
                env_ = w1;
                material_valid_ = false;
                break;
            case kOpSetCombine:
                comb_.set(w0, w1);
                comb_w_[0] = w0;
                comb_w_[1] = w1;
                material_valid_ = false;
                break;
            case kOpSetTImg:
                timg_addr_ = resolve(w1);
                timg_siz_ = uint8_t((w0 >> 19) & 3);
                timg_w_ = (w0 & 0xFFF) + 1;
                break;
            case kOpSetZImg:
                zimg_addr_ = resolve(w1);
                break;
            case kOpSetCImg: {
                cimg_addr_ = resolve(w1);
                cimg_w_ = (w0 & 0xFFF) + 1;
                const uint32_t siz = (w0 >> 19) & 3;
                frame_target_ = cimg_w_ == 320 && siz == 2 && cimg_addr_ != zimg_addr_;
                if (frame_target_ && task_cimg_ == 0) task_cimg_ = cimg_addr_;
                material_valid_ = false;
                break;
            }
            default:
                break;
        }
    }
}

inline uint32_t sample(const Texture& t, float u, float v) {
    auto wrap = [](int i, int n, Wrap w) {
        switch (w) {
            case Wrap::Clamp: return std::clamp(i, 0, n - 1);
            case Wrap::Mirror: {
                const int p = ((i % (2 * n)) + 2 * n) % (2 * n);
                return p < n ? p : 2 * n - 1 - p;
            }
            default: return ((i % n) + n) % n;
        }
    };
    const int x = wrap(int(std::floor(u)), t.width, t.wrap_s), y = wrap(int(std::floor(v)), t.height, t.wrap_t);
    return t.rgba[size_t(y) * t.width + size_t(x)];
}

// `kept_before`: of the first n triangles captured, how many are in the frame.
void Capturer::raster_overlay(int main_view, const std::vector<uint32_t>& kept_before) {
    Frame& f = *frame_;
    const int w = f.fb_width, h = f.fb_height;
    uint32_t* mask = f.overlay.data();
    const auto before = [&](uint32_t n) { return kept_before.empty() ? n : kept_before[std::min<size_t>(n, kept_before.size() - 1)]; };
    for (const TriRecord& r : tris_) {
        if (!r.valid || (r.ak == 0.0f && r.ac < 0.5f)) continue;
        const uint32_t n = before(r.before);
        if (n == 0) continue;
        if (!(r.kind == 1 || (r.kind == 0 && r.view != main_view))) continue;
        const float* p = r.xy;
        const float area = (p[2] - p[0]) * (p[5] - p[1]) - (p[3] - p[1]) * (p[4] - p[0]);
        if (std::fabs(area) < 1e-6f) continue;
        const int x0 = std::max<int>(r.sc[0], int(std::floor(std::min({p[0], p[2], p[4]}))));
        const int x1 = std::min<int>(std::min<int>(w, r.sc[2]) - 1, int(std::ceil(std::max({p[0], p[2], p[4]}))));
        const int y0 = std::max<int>(r.sc[1], int(std::floor(std::min({p[1], p[3], p[5]}))));
        const int y1 = std::min<int>(std::min<int>(h, r.sc[3]) - 1, int(std::ceil(std::max({p[1], p[3], p[5]}))));
        const float sgn = area > 0 ? 1.0f : -1.0f;
        for (int y = y0; y <= y1; y++) {
            const float py = float(y) + 0.5f;
            for (int x = x0; x <= x1; x++) {
                const float px = float(x) + 0.5f;
                const float e0 = ((p[2] - p[0]) * (py - p[1]) - (p[3] - p[1]) * (px - p[0])) * sgn;
                const float e1 = ((p[4] - p[2]) * (py - p[3]) - (p[5] - p[3]) * (px - p[2])) * sgn;
                const float e2 = ((p[0] - p[4]) * (py - p[5]) - (p[1] - p[5]) * (px - p[4])) * sgn;
                if (e0 < 0 || e1 < 0 || e2 < 0) continue;
                if (r.slot >= 0) {
                    // (e1, e2, e0 are the first, second and third corner's shares)
                    const float a = e1 * r.iw[0], b = e2 * r.iw[1], c = e0 * r.iw[2], sum = a + b + c;
                    const float s = (a * r.st[0] + b * r.st[2] + c * r.st[4]) / sum, v = (a * r.st[1] + b * r.st[3] + c * r.st[5]) / sum;
                    if (!std::isfinite(s + v) || std::fabs(s) > 1e6f || std::fabs(v) > 1e6f) continue;
                    if (r.ak * (float(sample(cache_[r.slot].tex, s, v) >> 24) / 255.0f) + r.ac < 0.5f) continue;
                }
                mask[y * w + x] = std::max(mask[y * w + x], n);
            }
        }
    }
    // Widened ("expand"), RT64 stretches a rectangle that spans the whole
    // width of the frame's scissor over the wider picture and keeps the
    // others at their 4:3 place, as it does other views' triangles. The mask
    // is in 4:3 framebuffer columns: a stretched one is drawn as it lands
    // there, and its rows run out to the mask's edges (the renderer clamps).
    const float widen = halberd::widescreen_factor();
    const float shift = 0.5f * float(w) * (widen - 1.0f);
    for (const RectRecord& r : rects_) {
        const uint32_t n = before(r.before);
        if (n == 0) continue;
        const bool stretched = widen > 1.001f && r.x0 <= float(frame_sc_[0]) / 4.0f && r.x1 >= float(frame_sc_[2]) / 4.0f;
        int x0 = std::max(0, int(std::floor(r.cx0))), x1 = std::min(w, int(std::ceil(r.cx1)));
        if (stretched) {
            x0 = std::max(0, int(std::floor(r.cx0 * widen - shift)));
            x1 = std::min(w, int(std::ceil(r.cx1 * widen - shift)));
        }
        const int y0 = std::max(0, int(std::floor(r.cy0))), y1 = std::min(h, int(std::ceil(r.cy1)));
        const Texture* t = r.slot >= 0 ? &cache_[r.slot].tex : nullptr;
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                const float fx = stretched ? (float(x) + 0.5f + shift) / widen : float(x) + 0.5f;  // in the rectangle's columns
                if (fx < r.cx0 || fx >= r.cx1) continue;
                if (t != nullptr) {
                    const float dx = std::floor(fx) - std::floor(r.x0), dy = float(y) - std::floor(r.y0);
                    const float s = r.s0 + (r.flip ? dy : dx) * r.dsdx, tt = r.t0 + (r.flip ? dx : dy) * r.dtdy;
                    const float a = float(sample(*t, s, tt) >> 24) / 255.0f;
                    if (r.ak * a + r.ac < 0.5f) continue;
                }
                mask[y * w + x] = std::max(mask[y * w + x], n);
            }
        }
    }
}

// A cutscene's sky may be a dome of the scene itself: one plain material
// reaching around and over all the rest. It gives off its colour, and the
// sun goes through it.
void find_dome(Frame& f) {
    struct Box {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    };
    std::vector<Box> boxes(f.materials.size());
    Box all;
    for (const Triangle& t : f.triangles) {
        for (const uint32_t v : t.v) {
            for (int k = 0; k < 3; k++) {
                const float p = f.vertices[v].pos[k];
                for (Box* b : {&boxes[t.material], &all}) b->lo[k] = std::min(b->lo[k], p), b->hi[k] = std::max(b->hi[k], p);
            }
        }
    }
    for (size_t m = 0; m < boxes.size(); m++) {
        Material& mat = f.materials[m];
        if (mat.texture >= 0 || (mat.flags & (kLit | kCutout | kGlow)) != 0) continue;
        bool around = all.hi[0] - all.lo[0] > 4000.0f;  // (Kirby is about 30 wide)
        for (int k = 0; k < 3; k++) around = around && boxes[m].hi[k] - boxes[m].lo[k] > 0.8f * (all.hi[k] - all.lo[k]);
        if (around) mat.flags |= kGlow | kNoShadow, mat.emission = 1.0f;
    }
}

void Capturer::finish() {
    Frame& f = *frame_;
    f.number = ++number_;
    const uint32_t world = rd32(rdram_, 0x800BE500), level = rd32(rdram_, 0x800BE504);  // (from 0)
    f.shiver_star = world == 4;
    gems_ = world == 3 && level == 1;
    clouds_ = world == 4 && level == 1;
    if (rd32(rdram_, 0x800BE4F0) != 15) find_dome(f);  // (not in a level: a cutscene)
    f.textures.resize(tex_count_);
    f.fb_width = 320;
    f.fb_height = uint16_t(halberd::settings().remove_black_border ? halberd::kBorderCropRows : 240);
    f.overlay.assign(size_t(f.fb_width) * f.fb_height, 0);
    int main_view = -1;
    for (size_t i = 0; i < views_.size(); i++) {
        if (views_[i].perspective && views_[i].scene_tris > 0 &&
            (main_view < 0 || views_[i].scene_tris > views_[main_view].scene_tris)) {
            main_view = int(i);
        }
    }
    f.color_image = task_cimg_ & 0x3FFFFFF;
    if (main_view < 0) {
        prev_clip_set_ = false;
        f.vertices.clear();
        f.triangles.clear();
        return;
    }
    const View& vw = views_[main_view];
    f.color_image = vw.color_image & 0x3FFFFFF;
    // Column-major M with clip = M * v is the row-vector matrix laid out by rows.
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) f.clip_from_world[r * 4 + c] = vw.clip_from_world.m[r][c];
    }
    std::memcpy(f.prev_clip_from_world, prev_clip_set_ ? prev_clip_ : f.clip_from_world, sizeof(f.prev_clip_from_world));
    std::memcpy(prev_clip_, f.clip_from_world, sizeof(prev_clip_));
    prev_clip_set_ = true;
    std::memcpy(f.viewport, vw.vp, sizeof(f.viewport));
    M4 inv;
    if (invert(vw.clip_from_world, inv)) {
        // The eye: clip x = y = w = 0.
        const float hx = inv.m[2][0], hy = inv.m[2][1], hz = inv.m[2][2], hw = inv.m[2][3];
        if (std::fabs(hw) > 1e-12f) {
            f.camera_pos[0] = hx / hw;
            f.camera_pos[1] = hy / hw;
            f.camera_pos[2] = hz / hw;
        }
    }
    if (vw.sun_count > 0) {
        float s[3] = {vw.sun[0], vw.sun[1], vw.sun[2]};
        normalize3(s);
        if (s[0] != 0 || s[1] != 0 || s[2] != 0) std::memcpy(f.sun_dir, s, sizeof(s));
        const float c[3] = {vw.sun_col[0] / float(vw.sun_count), vw.sun_col[1] / float(vw.sun_count),
                            vw.sun_col[2] / float(vw.sun_count)};
        if (c[0] + c[1] + c[2] > 0.05f) std::memcpy(f.sun_color, c, sizeof(c));
    }
    if (backdrop_.area >= 0.1f * float(f.fb_width) * float(f.fb_height)) {
        for (int k = 0; k < 3; k++) f.sky_color[k] = backdrop_.sum[k] / backdrop_.area;
        // (Hills drawn as a backdrop are no sky: it is not green.)
        f.sky_color[1] = std::min(f.sky_color[1], std::max(f.sky_color[0], f.sky_color[2]) * 1.1f);
        f.sky_found = true;
    }
    std::memcpy(main_scissor_, vw.scissor, sizeof(main_scissor_));

    // Only the main view's triangles stay.
    std::vector<uint32_t> kept_before;
    if (vw.scene_tris != f.triangles.size()) {
        size_t out = 0;
        for (size_t i = 0; i < f.triangles.size(); i++) {
            kept_before.push_back(uint32_t(out));
            if (tri_view_[i] == main_view) f.triangles[out++] = f.triangles[i];
        }
        kept_before.push_back(uint32_t(out));
        f.triangles.resize(out);
        remap_.assign(f.vertices.size(), UINT32_MAX);
        kept_.clear();
        for (Triangle& t : f.triangles) {
            for (uint32_t& v : t.v) {
                if (remap_[v] == UINT32_MAX) {
                    remap_[v] = uint32_t(kept_.size());
                    kept_.push_back(f.vertices[v]);
                }
                v = remap_[v];
            }
        }
        f.vertices.swap(kept_);
    }
    raster_overlay(main_view, kept_before);
    particle_glows(main_view);
    finish_glows(main_view);
}

// -------------------------------------------------------------------- self-check
// A CPU ray-cast of a captured frame (HALBERD_PT_DUMP), on its own thread.
struct Bvh {
    struct Node {
        float lo[3], hi[3];
        uint32_t first, count;  // leaf: triangles [first, first + count); else children first, first + 1
    };
    std::vector<Node> nodes;
    std::vector<uint32_t> order;

    void build(const Frame& f) {
        const size_t n = f.triangles.size();
        order.resize(n);
        std::vector<std::array<float, 3>> centre(n);
        for (size_t i = 0; i < n; i++) {
            order[i] = uint32_t(i);
            for (int k = 0; k < 3; k++) {
                centre[i][k] = (f.vertices[f.triangles[i].v[0]].pos[k] + f.vertices[f.triangles[i].v[1]].pos[k] +
                                f.vertices[f.triangles[i].v[2]].pos[k]) / 3.0f;
            }
        }
        nodes.clear();
        nodes.push_back({});
        split(f, centre, 0, 0, uint32_t(n));
    }

    void split(const Frame& f, const std::vector<std::array<float, 3>>& centre, size_t node, uint32_t first,
               uint32_t count) {
        Node nd;
        for (int k = 0; k < 3; k++) {
            nd.lo[k] = 1e30f;
            nd.hi[k] = -1e30f;
        }
        for (uint32_t i = first; i < first + count; i++) {
            for (uint32_t v : f.triangles[order[i]].v) {
                for (int k = 0; k < 3; k++) {
                    nd.lo[k] = std::min(nd.lo[k], f.vertices[v].pos[k]);
                    nd.hi[k] = std::max(nd.hi[k], f.vertices[v].pos[k]);
                }
            }
        }
        if (count <= 4) {
            nd.first = first;
            nd.count = count;
            nodes[node] = nd;
            return;
        }
        int axis = 0;
        for (int k = 1; k < 3; k++) {
            if (nd.hi[k] - nd.lo[k] > nd.hi[axis] - nd.lo[axis]) axis = k;
        }
        const uint32_t mid = first + count / 2;
        std::nth_element(order.begin() + first, order.begin() + mid, order.begin() + first + count,
                         [&](uint32_t a, uint32_t b) { return centre[a][axis] < centre[b][axis]; });
        nd.first = uint32_t(nodes.size());
        nd.count = 0;
        nodes[node] = nd;
        nodes.push_back({});
        nodes.push_back({});
        split(f, centre, nd.first, first, mid - first);
        split(f, centre, nd.first + 1, mid, first + count - mid);
    }
};

struct Hit {
    float t = 1e30f, u = 0, v = 0;
    uint32_t tri = UINT32_MAX;
};

bool slab(const Bvh::Node& n, const float o[3], const float inv[3], float tmax) {
    float t0 = 0, t1 = tmax;
    for (int k = 0; k < 3; k++) {
        float a = (n.lo[k] - o[k]) * inv[k], b = (n.hi[k] - o[k]) * inv[k];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
    }
    return t0 <= t1;
}

void interp_uv(const Frame& f, const Triangle& t, float u, float v, float uv[2]) {
    const Vertex &a = f.vertices[t.v[0]], &b = f.vertices[t.v[1]], &c = f.vertices[t.v[2]];
    for (int k = 0; k < 2; k++) uv[k] = a.uv[k] * (1 - u - v) + b.uv[k] * u + c.uv[k] * v;
}

Hit trace(const Frame& f, const Bvh& bvh, const float o[3], const float d[3]) {
    Hit h;
    if (bvh.nodes.empty() || f.triangles.empty()) return h;
    float inv[3];
    for (int k = 0; k < 3; k++) inv[k] = 1.0f / (std::fabs(d[k]) > 1e-12f ? d[k] : 1e-12f);
    uint32_t stack[64];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const Bvh::Node& n = bvh.nodes[stack[--sp]];
        if (!slab(n, o, inv, h.t)) continue;
        if (n.count == 0) {
            if (sp < 62) {
                stack[sp++] = n.first;
                stack[sp++] = n.first + 1;
            }
            continue;
        }
        for (uint32_t i = n.first; i < n.first + n.count; i++) {
            const uint32_t ti = bvh.order[i];
            const Triangle& t = f.triangles[ti];
            const float* p0 = f.vertices[t.v[0]].pos;
            const float* p1 = f.vertices[t.v[1]].pos;
            const float* p2 = f.vertices[t.v[2]].pos;
            const float e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
            const float e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
            const float pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
            const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
            if (std::fabs(det) < 1e-12f) continue;
            const float id = 1.0f / det;
            const float tv[3] = {o[0] - p0[0], o[1] - p0[1], o[2] - p0[2]};
            const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * id;
            if (u < 0 || u > 1) continue;
            const float qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
            const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * id;
            if (v < 0 || u + v > 1) continue;
            const float tt = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * id;
            // Coplanar layers (a path over the grass): the one drawn later wins.
            const float eps = 1e-4f * std::max(tt, 1.0f);
            if (tt <= 1e-3f || tt > h.t + eps || (tt > h.t - eps && ti < h.tri && h.tri != UINT32_MAX)) continue;
            const Material& m = f.materials[t.material];
            if ((m.flags & kCutout) != 0 && m.texture >= 0) {
                const Texture& tex = f.textures[m.texture];
                float uv[2];
                interp_uv(f, t, u, v, uv);
                const float a = float(sample(tex, uv[0] * tex.width, uv[1] * tex.height) >> 24) / 255.0f;
                if (a < m.alpha_ref) continue;
            }
            h.t = tt;
            h.u = u;
            h.v = v;
            h.tri = ti;
        }
    }
    return h;
}

struct DumpJob {
    std::shared_ptr<const Frame> frame;
    uint32_t scissor[4];
    bool wide;
    float widen;
    std::string dir;
};

void write_dump(DumpJob job) {
    const Frame& f = *job.frame;
    constexpr int W = 1280, H = 720;
    const auto t0 = Clock::now();
    Bvh bvh;
    bvh.build(f);
    M4 c, inv;
    for (int r = 0; r < 4; r++) {
        for (int k = 0; k < 4; k++) c.m[r][k] = f.clip_from_world[r * 4 + k];
    }
    invert(c, inv);
    // RT64 shows the frame's rows (240, or 228 with the border removed) at
    // their 320-wide shape, pillarboxed; widened, the 3D view keeps that
    // scale and fills the window.
    const float pic_w = H * 320.0f / float(f.fb_height), left = (W - pic_w) / 2.0f;
    std::vector<uint8_t> rgb(size_t(W) * H * 3, 0), ov(size_t(W) * H, 0);
    uint64_t facing = 0, away = 0;
    const float sc[4] = {job.scissor[0] / 4.0f, job.scissor[1] / 4.0f, job.scissor[2] / 4.0f, job.scissor[3] / 4.0f};
    for (int py = 0; py < H; py++) {
        for (int px = 0; px < W; px++) {
            const float fx = (float(px) + 0.5f - left) * 320.0f / pic_w;
            const float fy = (float(py) + 0.5f) * float(f.fb_height) / float(H);
            uint8_t* out = &rgb[(size_t(py) * W + px) * 3];
            // The overlay's columns are clamped to its edges when widened (raster_overlay).
            const bool in_fb = (job.wide || (fx >= 0 && fx < f.fb_width)) && fy >= 0 && fy < f.fb_height;
            const int ox = std::clamp(int(std::floor(fx)), 0, f.fb_width - 1);
            if (in_fb && f.overlay[size_t(int(fy)) * f.fb_width + size_t(ox)] != 0) ov[size_t(py) * W + px] = 255;
            if (fy < sc[1] || fy >= sc[3]) continue;
            // Widened, the scissor is too, about the middle.
            const float mid = 0.5f * f.fb_width, wk = job.wide ? job.widen : 1.0f;
            if (fx < mid + (sc[0] - mid) * wk || fx >= mid + (sc[2] - mid) * wk) continue;
            const float nx = (fx - f.viewport[2]) / f.viewport[0], ny = (f.viewport[3] - fy) / f.viewport[1];
            float p[4];
            xform4(inv, nx, ny, 0.0f, p);
            if (std::fabs(p[3]) < 1e-12f) continue;
            float d[3] = {p[0] / p[3] - f.camera_pos[0], p[1] / p[3] - f.camera_pos[1], p[2] / p[3] - f.camera_pos[2]};
            normalize3(d);
            const Hit h = trace(f, bvh, f.camera_pos, d);
            if (h.tri == UINT32_MAX) {
                out[0] = 40, out[1] = 40, out[2] = 90;  // missed: sky / background
                continue;
            }
            const Triangle& t = f.triangles[h.tri];
            const Material& m = f.materials[t.material];
            const Vertex &a = f.vertices[t.v[0]], &b = f.vertices[t.v[1]], &cc = f.vertices[t.v[2]];
            const float w0 = 1 - h.u - h.v;
            float n[3], col[3];
            for (int k = 0; k < 3; k++) {
                n[k] = a.normal[k] * w0 + b.normal[k] * h.u + cc.normal[k] * h.v;
                const int sh = 8 * k;
                col[k] = (float((a.color >> sh) & 0xFF) * w0 + float((b.color >> sh) & 0xFF) * h.u +
                          float((cc.color >> sh) & 0xFF) * h.v) / 255.0f;
                col[k] *= float((m.color >> sh) & 0xFF) / 255.0f;
            }
            normalize3(n);
            if ((m.flags & kTwoSided) == 0) {
                // A culled face is seen from the front: its normal should face the eye.
                (n[0] * d[0] + n[1] * d[1] + n[2] * d[2] < 0 ? facing : away)++;
            }
            if (n[0] * d[0] + n[1] * d[1] + n[2] * d[2] > 0) {
                for (float& x : n) x = -x;
            }
            if (m.texture >= 0) {
                const Texture& tex = f.textures[m.texture];
                float uv[2];
                interp_uv(f, t, h.u, h.v, uv);
                const uint32_t texel = sample(tex, uv[0] * tex.width, uv[1] * tex.height);
                for (int k = 0; k < 3; k++) col[k] *= float((texel >> (8 * k)) & 0xFF) / 255.0f;
            }
            const float ndl = std::max(0.0f, n[0] * f.sun_dir[0] + n[1] * f.sun_dir[1] + n[2] * f.sun_dir[2]);
            const float light = 0.35f + 0.65f * ndl;
            for (int k = 0; k < 3; k++) out[k] = uint8_t(std::clamp(col[k] * light * 255.0f, 0.0f, 255.0f));
        }
    }
    const std::string base = job.dir + "/pt_" + std::to_string(f.number);
    if (FILE* fp = std::fopen((base + ".ppm").c_str(), "wb")) {
        std::fprintf(fp, "P6\n%d %d\n255\n", W, H);
        std::fwrite(rgb.data(), 1, rgb.size(), fp);
        std::fclose(fp);
    }
    if (FILE* fp = std::fopen((base + "_overlay.pgm").c_str(), "wb")) {
        std::fprintf(fp, "P5\n%d %d\n255\n", W, H);
        std::fwrite(ov.data(), 1, ov.size(), fp);
        std::fclose(fp);
    }
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    std::fprintf(stdout,
                 "[halberd] pt: dump of frame %llu written to %s.ppm (%.0f ms): %zu triangles, camera %.1f %.1f %.1f, "
                 "sun %.2f %.2f %.2f, viewport %.1f %.1f %.1f %.1f, colour image 0x%06X; single-sided hits "
                 "with the normal toward the eye %llu, away %llu\n",
                 static_cast<unsigned long long>(f.number), base.c_str(), ms, f.triangles.size(), f.camera_pos[0],
                 f.camera_pos[1], f.camera_pos[2], f.sun_dir[0], f.sun_dir[1], f.sun_dir[2], f.viewport[0],
                 f.viewport[1], f.viewport[2], f.viewport[3], f.color_image, static_cast<unsigned long long>(facing),
                 static_cast<unsigned long long>(away));
    std::fflush(stdout);
}

std::vector<uint64_t> dump_frames() {
    std::vector<uint64_t> out;
    if (const char* v = std::getenv("HALBERD_PT_DUMP")) {
        for (const char* p = v; *p != '\0';) {
            char* end = nullptr;
            const unsigned long long n = std::strtoull(p, &end, 10);
            if (end == p) break;
            out.push_back(n);
            p = *end == ',' ? end + 1 : end;
        }
    }
    return out;
}

void Capturer::run(uint8_t* rdram, uint32_t dl, uint32_t ucode_data, uint64_t workload) {
    static const bool stats_on = [] {
        const char* v = std::getenv("HALBERD_PT_STATS");
        return v != nullptr && std::strcmp(v, "0") != 0;
    }();
    static const std::vector<uint64_t> dumps = dump_frames();
    const auto t0 = Clock::now();
    rdram_ = rdram;
    static const bool log_on = std::getenv("HALBERD_PT_LOG") != nullptr;
    log_ = log_on && std::find(dumps.begin(), dumps.end(), number_ + 1) != dumps.end();
    reset_frame();
    walk(dl, ucode_data);
    finish();
    frame_->workload = workload;
    std::shared_ptr<const Frame> done = frame_;
    publish(done);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

    if (std::find(dumps.begin(), dumps.end(), done->number) != dumps.end()) {
        std::fprintf(stdout, "[halberd] pt: dump of frame %llu captured\n", static_cast<unsigned long long>(done->number));
        std::fflush(stdout);
        DumpJob job{done, {}, halberd::widescreen_now(), halberd::widescreen_factor(), "."};
        std::memcpy(job.scissor, main_scissor_, sizeof(job.scissor));
        if (const char* d = std::getenv("HALBERD_PT_DUMP_DIR")) job.dir = d;
        std::thread(write_dump, std::move(job)).detach();
    }
    if (!stats_on) return;
    stats_.ms_sum += ms;
    stats_.ms_max = std::max(stats_.ms_max, ms);
    if (++stats_.frames == 60) {
        size_t moved = 0;
        for (const Vertex& v : done->vertices) {
            moved += (v.prev[0] != v.pos[0] || v.prev[1] != v.pos[1] || v.prev[2] != v.pos[2]) ? 1 : 0;
        }
        for (const Glow& g : done->glows) {
            std::fprintf(stdout, "[halberd] pt: glow at %.0f %.0f %.0f: %.2f %.2f %.2f, reach %.0f, body %.0f\n", g.pos[0], g.pos[1], g.pos[2], g.color[0], g.color[1],
                         g.color[2], g.reach, g.body);
        }
        std::fprintf(stdout,
                     "[halberd] pt: frame %llu: %zu triangles, %zu vertices (%zu moved), %zu materials, %zu textures "
                     "(%llu decoded, %zu cached), %zu views, %zu frames pooled; light %.2f %.2f %.2f, sky %.2f %.2f "
                     "%.2f (%s); capture %.2f ms avg, %.2f ms max\n",
                     static_cast<unsigned long long>(done->number), done->triangles.size(), done->vertices.size(), moved,
                     done->materials.size(), done->textures.size(), static_cast<unsigned long long>(stats_.decoded),
                     cache_.size(), views_.size(), pool_.size(), done->sun_color[0], done->sun_color[1],
                     done->sun_color[2], done->sky_color[0], done->sky_color[1], done->sky_color[2],
                     done->sky_found ? "backdrop" : "default", stats_.ms_sum / 60.0, stats_.ms_max);
        std::fflush(stdout);
        stats_ = {};
    }
}

Capturer g_capturer;  // the display-list thread's

} // namespace

void halberd::pt::capture(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data, uint64_t workload) {
    g_capturer.run(rdram, dl_address, ucode_data, workload);
}
