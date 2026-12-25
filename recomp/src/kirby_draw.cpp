// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Kirby drawn in other colours.
//
// The players' colours are kirby_looks.cpp's: Kirby 64's own four, or those a
// mod gives them. The levels' Kirby models have the same body palette, arm and
// foot colours as the minigames' pink one: one whose colours are others is
// drawn from a copy of its model, with Kirby's own replaced by its player's.
//
// Player 1's Kirby is drawn so here, wherever the game shows it: in a level,
// the cutscenes, the title, the stage select, the Boss Battles' results and
// the game over screen. With more players (co-op) their code draws them all,
// with the functions of kirby_draw.hpp, and what is here for player 1 stands back.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "halberd.hpp"
#include "kirby_draw.hpp"
#include "kirby_face.h"
#include "visitors.hpp"

namespace {

using namespace halberd::kirby_draw;
using halberd::game_ram;

constexpr int kPlayers = halberd::kKirbyPlayers + halberd::kKirbyVisitors;  // (colours for all of them)
constexpr uint32_t kSlots = 0x70;

constexpr uint32_t kGameState = 0x800BE4F0;
constexpr uint32_t kStateStageSelect = 12, kStateInLevel = 15, kStateBossBattles = 33;
constexpr uint32_t kRoom = 0x800BE508;
constexpr uint32_t kOmCurrentObj = 0x8004A7C4;
constexpr uint32_t kJobKind = 0x800DD710;   // per slot, -1 when free
constexpr uint32_t kGObjOf = 0x800DE350;    // per slot, GObj*
constexpr uint32_t kParentOf = 0x800E0D50;  // per slot: the slot of the object that made it
constexpr uint32_t kModelIdOf = 0x800E02D0;  // D_800E02D0: per slot, the model it was given (func_800A9864)
// gSegment4StartArray: per slot, its model, which the draw sets as segment 4:
// every list and vertex of the model is reached through it.
constexpr uint32_t kModelOf = 0x800DF4D0;
constexpr uint32_t kGObjObjId = 0x00, kProcGObj = 0x18;
constexpr uint32_t kGObjLastDrawn = 0x0E;  // GObj.lastDrawFrame (u8)
constexpr uint32_t kGObjDObj = 0x3C;       // the model's root DObj
constexpr uint32_t kDObjNext = 0x08, kDObjFirstChild = 0x10;
constexpr uint32_t kDObjPosX = 0x1C, kDObjPosY = 0x20, kDObjPosZ = 0x24, kDObjAngleY = 0x34;
constexpr uint32_t kDObjDisplayList = 0x50;
constexpr uint32_t kDObjMatrixCount = 0x56, kDObjMatrices = 0x58;  // u8, OMMtx*[5]
constexpr uint32_t kMtxKeep = 0x05;            // OMMtx.unk05: how its matrix is kept (render.c)
constexpr uint32_t kDrawnFrame = 0x8003DCA8;   // gtlDrawnFrameCounter
constexpr uint32_t kDisplayListHead = 0x8004A3D0;  // gDisplayListHeads[0]

// Kirby's models by where they are drawn (kModelIdOf).
constexpr uint32_t kLevelKirby = 0x20007;     // a level's; the title's and the Boss Battles' results' too
constexpr uint32_t kLevelKirbyToo = 0x20009;  // in some rooms this one (D_80196D48_ovl3)
constexpr uint32_t kSelectKirby = 0x300B8;    // the stage select's
constexpr uint32_t kPerfectKirby = 0x30009;   // a perfect run's result
constexpr uint32_t kGameOverCast = 0x300B7;   // the game over screen's, everyone in one
constexpr uint32_t kArrival = 0x100F3;        // the last boss's fight's opening (ovl17b.c): Kirby, Ribbon and the shard
constexpr uint32_t kHelperJob = 0x13;         // a helper (ovl19)

// The copies, above the game's 8 MB: the models (kModels), their palettes,
// 32 bytes each (a cutscene's Kirby models hold up to six skin palettes each,
// their faces, for three players). His faces (kirby_face.h), up to 64 x 64
// 4-bit pixels, are after border_zoom's area.
constexpr uint32_t kPaletteSlots = 128;
constexpr uint32_t kFaces = 0x80ED0000, kFaceBytes = 0x800, kFaceSlots = 64;
static_assert(kPalettes >= kModelsEnd);
static_assert(kVisitorTrees + kVisitorTreeBytes * uint32_t(halberd::kKirbyVisitors) <= kFaces);
static_assert(kPalettes + 32 * kPaletteSlots <= 0x80B00000 && kFaces + kFaceBytes * kFaceSlots <= 0x80EF0000);

struct State {
    Party party;
    uint32_t palette_src[kPaletteSlots] = {};
    int palette_player[kPaletteSlots] = {};
    uint32_t palette_sum[kPaletteSlots] = {};  // of the colours it was made from
    // Model copies: source, a checksum of its start (a model cache entry
    // can be reused for another model), whose colours, last use.
    struct ModelCopy {
        uint32_t src = 0, sum = 0, used = 0;
        int player = 0;
    } models[kModelCopies];
    uint32_t model_tick = 0;
    // When each copy was last put in a frame's list (frames_drawn), also of
    // those forgotten since: RT64 may still be at that frame.
    uint32_t model_drawn[kModelCopies] = {};
    std::array<uint32_t, kSlots> slot_model{};  // the source behind a slot's copy
    std::array<uint32_t, kPaletteSlots> body_palettes{};  // in the Kirbys' own models
    std::array<uint32_t, kSlots> actor_model{};  // a cutscene's
    bool title = false, results = false;  // the title screen, the Boss Battles' results are shown
    uint32_t select_root = 0;             // the stage select's Kirby's model
    ModelCopy visitor_models[halberd::kKirbyVisitors][kVisitorModelSets];
    uint32_t visitor_drawn[halberd::kKirbyVisitors][kVisitorModelSets] = {};  // (as model_drawn)
    // The Kirby they are drawn as, from the last time slot 0's was one: his
    // model, which room, and how many parts.
    uint32_t visitor_id = kLevelKirby, visitor_src = 0, visitor_room = 0, visitor_gobj = 0;
    int visitor_parts = 0;
} g;

// ---------------------------------------------------------------- RDRAM
// N64Recomp keeps RDRAM as native-endian 32-bit words (byte address ^ 3).
inline uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline uint8_t& byte_at(uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}
inline uint16_t& half(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}
inline float word_float(uint8_t* rdram, uint32_t a) {
    float f;
    std::memcpy(&f, &word(rdram, a), sizeof(f));
    return f;
}

uint32_t float_bits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof(b));
    return b;
}

// One more player's code draws them all (Party).
bool party_on() {
    return g.party.on != nullptr && g.party.on();
}

// Player 1's Kirby is drawn here, in colours other than Kirby's own.
bool first_alone() {
    return recoloured(0) && !party_on();
}

// ---------------------------------------------------------------- colours

uint16_t rgba(float r, float g, float b, uint16_t alpha) {
    auto c = [](float v) { return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 31.0f)); };
    return static_cast<uint16_t>((c(r) << 11) | (c(g) << 6) | (c(b) << 1) | (alpha & 1));
}

// Kirby's skin colours (pink: a red hue, green at least 0.45 of red, not
// near black or white); the cheeks (redder), eyes and outlines are not.
bool is_skin(float r, float g, float b) {
    const float hi = std::max({r, g, b}), lo = std::min({r, g, b});
    const float light = (hi + lo) * 0.5f;
    return r >= g && r >= b && r > 0.0f && g >= 0.45f * r && hi - lo > 0.05f && light > 0.1f && light < 0.95f;
}

// A colour of Kirby's own and what it is for each player.
struct Colour {
    uint32_t from;           // 0xRRGGBB00, or a palette's 5551 (alpha bit 0)
    uint32_t rgb[kPlayers];
    bool wide;               // 8 bits a channel (an arm's, a foot's)
    bool eyes;               // the eyes': whites, greys and blues other things have too
};
struct GameColours {
    uint32_t generation = 0;        // of kirby_looks.cpp's
    bool party = false;             // more players were on
    bool differs[kPlayers] = {};    // from Kirby's own
    Rgb hud[kPlayers] = {{1.00f, 0.55f, 0.74f}, {1.00f, 0.86f, 0.20f}, {0.36f, 0.88f, 0.30f}, {0.30f, 0.58f, 1.00f}};
    std::vector<Colour> colours;
} g_colours;

float channel(uint32_t v, bool wide, int i) {
    return wide ? ((v >> (24 - 8 * i)) & 0xFF) / 255.0f : ((v >> (11 - 5 * i)) & 31) / 31.0f;
}

// Another skin colour of Kirby's: as the nearest of his skin colours
// changes, channel by channel in proportion; reddish colours a model
// shares with him (the stone form's rock: green above blue) only partly.
void recolour(float& r, float& g, float& b, int player) {
    const Colour* nearest = nullptr;
    float best = 1e9f;
    for (const Colour& c : g_colours.colours) {
        const float cr = channel(c.from, c.wide, 0), cg = channel(c.from, c.wide, 1), cb = channel(c.from, c.wide, 2);
        if (!is_skin(cr, cg, cb)) continue;
        const float d = (r - cr) * (r - cr) + (g - cg) * (g - cg) + (b - cb) * (b - cb);
        if (d < best) best = d, nearest = &c;
    }
    if (nearest == nullptr) return;
    const float k = b >= g ? 1.0f : 0.35f;
    float* v[3] = {&r, &g, &b};
    for (int i = 0; i < 3; i++) {
        const float from = channel(nearest->from, nearest->wide, i), to = channel(nearest->rgb[player], nearest->wide, i);
        const float x = from > 0.02f ? *v[i] * to / from : *v[i] + to - from;
        *v[i] += (std::clamp(x, 0.0f, 1.0f) - *v[i]) * k;
    }
}
// A palette's; `face`: one of his faces' (is_face).
uint16_t recolour_5551(uint16_t px, int player, bool face) {
    if (!recoloured(player)) return px;
    for (const Colour& c : g_colours.colours) {
        if (!c.wide && (face || !c.eyes) && c.from == (px & 0xFFFEu)) return static_cast<uint16_t>(c.rgb[player] | (px & 1));
    }
    float r = ((px >> 11) & 31) / 31.0f, g = ((px >> 6) & 31) / 31.0f, b = ((px >> 1) & 31) / 31.0f;
    if (!is_skin(r, g, b)) return px;
    recolour(r, g, b, player);
    return rgba(r, g, b, px);
}
// A G_SETPRIMCOLOR / G_SETENVCOLOR's colour word, recoloured if Kirby's.
uint32_t recolour_rgba8(uint32_t w1, int player) {
    if (!recoloured(player)) return w1;
    for (const Colour& c : g_colours.colours) {
        if (c.wide && c.from == (w1 & 0xFFFFFF00u)) return c.rgb[player] | (w1 & 0xFF);
    }
    float r = (w1 >> 24) / 255.0f, gg = ((w1 >> 16) & 0xFF) / 255.0f, b = ((w1 >> 8) & 0xFF) / 255.0f;
    if (!is_skin(r, gg, b)) return w1;
    recolour(r, gg, b, player);
    auto c = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (c(r) << 24) | (c(gg) << 16) | (c(b) << 8) | (w1 & 0xFF);
}

// A player's copy of a palette of up to 32 colours (a texture's TLUT: the
// body's 16; the needle form's spikes load 32, their first 16 Kirby's
// pink), if it holds skin colours; 0 if it does not. A copy of 32 takes two
// slots (the second marked 1). Copies are kept by source, colours and
// player: one whose source now holds other colours (a cutscene's next
// model loaded where the last was) is made again in its place. Slots are
// never taken from a copy in use: with none free, the palette is left as
// it is (model_copy makes room first).
uint32_t palette_sum(uint8_t* rdram, uint32_t src, uint32_t colours) {
    uint32_t sum = colours;
    for (uint32_t i = 0; i < colours; i++) sum = sum * 31 + half(rdram, 0x80000000u | (src + 2 * i));
    return sum;
}

// Whether a palette is one of Kirby's faces': most of his own body's colours.
bool is_face(uint8_t* rdram, uint32_t src, uint32_t colours) {
    int same = 0;
    for (const uint16_t own : halberd::kirby_own_look().body) {
        for (uint32_t i = 0; i < std::min(colours, 16u); i++) {
            if (((half(rdram, 0x80000000u | (src + 2 * i)) ^ own) & 0xFFFE) != 0) continue;
            same++;
            break;
        }
    }
    return same >= 10;
}

// Where a level's files are: the game's memory, and what co-op adds to their pools (shows.inc).
bool file_ram(uint32_t a, uint32_t size) {
    a &= 0x00FFFFFF;
    return a + size <= 0x00800000 || (a >= 0x00DE8000 && a + size <= 0x00E68000);
}

uint32_t palette_copy(uint8_t* rdram, uint32_t src, int player, uint32_t colours) {
    src &= 0x00FFFFFF;
    const uint32_t slots = colours > 16 ? 2 : 1;
    if (colours > 32 || !file_ram(src, 2 * colours) || (src & 1) != 0) return 0;
    const uint32_t key = slots > 1 ? src | 0x80000000u : src;
    const uint32_t sum = palette_sum(rdram, src, colours);
    uint32_t slot = kPaletteSlots;
    for (uint32_t i = 0; i < kPaletteSlots; i++) {
        if (g.palette_src[i] == key && g.palette_player[i] == player) {
            if (g.palette_sum[i] == sum) return kPalettes + 32 * i;
            slot = i;  // other colours there now
            break;
        }
    }
    const bool face = is_face(rdram, src, colours);
    int skin = 0;
    for (uint32_t i = 0; i < colours; i++) {
        const uint16_t px = half(rdram, 0x80000000u | (src + 2 * i));
        if (recolour_5551(px, player, face) != px) skin++;
    }
    if (skin < 3) return 0;
    if (slot == kPaletteSlots) {
        slot = 0;
        while (slot + slots <= kPaletteSlots && (g.palette_src[slot] != 0 || (slots > 1 && g.palette_src[slot + 1] != 0))) slot++;
        if (slot + slots > kPaletteSlots) return 0;
    }
    g.palette_src[slot] = key;
    g.palette_player[slot] = player;
    g.palette_sum[slot] = sum;
    if (slots > 1) g.palette_src[slot + 1] = 1, g.palette_player[slot + 1] = player;
    const uint32_t dst = kPalettes + 32 * slot;
    for (uint32_t i = 0; i < colours; i++) half(rdram, dst + 2 * i) = recolour_5551(half(rdram, 0x80000000u | (src + 2 * i)), player, face);
    return dst;
}

// The 4-bit picture's side that a G_SETTIMG at `at` sets, by its G_LOADBLOCK
// a few commands on, or by the tile set with it where a frame's list only has
// that; 0 if it is not a face's (32 in levels, 64 in cutscenes), -1 if the list
// ends with it (the stage select's: the load is in another one).
int picture_side(uint8_t* rdram, uint32_t at) {
    int tile = 0;
    for (uint32_t k = 1; k <= 6; k++) {
        const uint32_t w0 = word(rdram, at + 8 * k), w1 = word(rdram, at + 8 * k + 4);
        if ((w0 >> 24) == 0xF3) {
            const uint32_t texels = ((w1 >> 12) & 0xFFF) + 1;  // of 16 bits
            return texels == 256 ? 32 : texels == 1024 ? 64 : 0;
        }
        if ((w0 >> 24) == 0xF2) {  // G_SETTILESIZE: 10.2 corners
            const uint32_t wide = ((w1 >> 12) & 0xFFF) - ((w0 >> 12) & 0xFFF), high = (w1 & 0xFFF) - (w0 & 0xFFF);
            tile = wide != high ? 0 : wide == 31 << 2 ? 32 : wide == 63 << 2 ? 64 : 0;
        }
        if ((w0 >> 24) == 0xDF && k == 1) return -1;
        if ((w0 >> 24) == 0xDF || (w0 >> 24) == 0xFD) break;
    }
    return tile;
}

// A player's copy of a 4-bit picture (a G_SETTIMG at `at`), if it is one of
// Kirby's faces and has to change for the player's colours; 0 if not. Kept by
// what it holds.
uint32_t face_copy(uint8_t* rdram, uint32_t at_command, uint32_t src, int player) {
    struct Face {
        uint32_t sum = 0, tick = 0;
        int side = 0;
        bool whole = false;
    };
    static std::array<Face, kFaceSlots> faces;
    static std::array<Face, 32> others;  // seen, and no such face
    static uint32_t tick = 0;
    if (!recoloured(player)) return 0;
    const int told = picture_side(rdram, at_command), side = told < 0 ? 32 : told;
    const bool whole = halberd::kirby_look(player).whole_eyes;
    const uint32_t size = static_cast<uint32_t>(side * side / 2);
    src &= 0x00FFFFFF;
    if (side == 0 || src == 0 || (src & 3) != 0 || !file_ram(src, size)) return 0;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < size; i += 4) sum = sum * 31 + word(rdram, 0x80000000u | (src + i));
    tick++;
    for (Face& f : others) {
        if (f.sum == sum && f.side == side && f.whole == whole) return f.tick = tick, 0;
    }
    auto oldest = [](auto& list) { return std::min_element(list.begin(), list.end(), [](const Face& a, const Face& b) { return a.tick < b.tick; }); };
    auto at = std::find_if(faces.begin(), faces.end(), [&](const Face& f) { return f.sum == sum && f.side == side && f.whole == whole; });
    if (at == faces.end()) {
        uint8_t bytes[kFaceBytes];
        for (uint32_t i = 0; i < size; i++) bytes[i] = byte_at(rdram, 0x80000000u | (src + i));
        // (Not told, it is one if it has skin all along the top and the bottom.)
        bool face = true;
        for (int x = 0; x < side && told < 0; x++) {
            for (const int px : {kirby_face_px(bytes, x), kirby_face_px(bytes, side * (side - 1) + x)}) face = face && (px == 0 || px == 5);
        }
        const bool eyes = face && whole && kirby_whole_eyes(bytes, side) != 0;
        if (!face || (kirby_face_edges(bytes, side) == 0 && !eyes)) {
            *oldest(others) = {sum, tick, side, whole};
            return 0;
        }
        at = oldest(faces);
        *at = {sum, tick, side, whole};
        const uint32_t dst = kFaces + kFaceBytes * static_cast<uint32_t>(at - faces.begin());
        for (uint32_t i = 0; i < size; i++) byte_at(rdram, dst + i) = bytes[i];
    }
    at->tick = tick;
    return kFaces + kFaceBytes * static_cast<uint32_t>(at - faces.begin());
}

// Palette slots free; with fewer than kPaletteRoom, every palette and model
// copy is forgotten (made again as they are next drawn), as a cutscene's
// start does: before a model is copied, so its palettes never take the
// slots of copies in use.
constexpr uint32_t kPaletteRoom = 16;
void palette_room() {
    uint32_t unused = 0;
    for (uint32_t p : g.palette_src) unused += p == 0 ? 1 : 0;
    if (unused >= kPaletteRoom) return;
    models_gone();
}

// How many colours the TLUT a G_SETTIMG at `at` sets loads (its
// G_LOADTLUT, a few commands on, counts them; 16 if none): only up to 32
// are copied. The stone form's rock (like the ice form) loads 64, the
// forms' own colours, and keeps its own grey (a 16-colour copy drew it black).
uint32_t tlut_colours(uint8_t* rdram, uint32_t at) {
    for (uint32_t k = 1; k <= 6; k++) {
        const uint32_t w0 = word(rdram, at + 8 * k), w1 = word(rdram, at + 8 * k + 4);
        if ((w0 >> 24) == 0xF0) return ((w1 >> 14) & 0x3FF) + 1;  // G_LOADTLUT: colours - 1
        if ((w0 >> 24) == 0xDF || (w0 >> 24) == 0xFD) break;
    }
    return 16;
}

uint32_t model_sum(uint8_t* rdram, uint32_t src) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 64; i += 4) sum = sum * 31 + word(rdram, src + i);
    return sum;
}

// Whether an address is in the kModelBytes of a model from `src`.
bool in_model(uint32_t a, uint32_t src) {
    const uint32_t off = (a & 0x00FFFFFF) - (src & 0x00FFFFFF);
    return (a & 0x00FFFFFF) >= (src & 0x00FFFFFF) && off < kModelBytes;
}

bool is_copy(uint32_t a) {
    return a >= kModels && a < kModels + kModelBytes * kModelCopies;
}

bool is_body_palette(uint32_t pal) {
    for (uint32_t b : g.body_palettes) {
        if (b != 0 && b == (pal & 0x00FFFFFF)) return true;
    }
    return false;
}

// Ribbon's reds (her bow and dress) in a copy of the model of her carrying
// Kirby (the last boss's fight), in the colour of the player she carries, a
// little stronger than the Kirby beside it; player 1's stay red. They are
// the colours of vertices drawn without lights (of a lit one those bytes
// are its normal). The model is told by the colour of her hair.
void colour_ribbon(uint8_t* rdram, uint32_t model, int player) {
    constexpr uint32_t kHair = 0xFF847DFF, kLighting = 0x00020000;
    const Rgb k = hud_colour(player);
    const float hi = std::max({k.r, k.g, k.b}), lo = std::min({k.r, k.g, k.b});
    if (hi - lo < 0.01f) return;
    std::vector<uint32_t> reds;
    bool hair = false;
    uint32_t mode = kLighting;
    for (uint32_t o = 0; o + 8 <= kModelBytes; o += 8) {
        const uint32_t w0 = word(rdram, model + o), w1 = word(rdram, model + o + 4);
        if ((w0 >> 24) == 0xD9) {  // G_GEOMETRYMODE
            mode = (mode & w0) | w1;
        } else if ((w0 >> 24) == 0x01 && (w1 >> 24) == 0x04 && (mode & kLighting) == 0) {  // G_VTX, from the model
            const uint32_t count = (w0 >> 12) & 0xFF, at = w1 & 0x00FFFFFF;
            for (uint32_t v = 0; v < count && at + 16 * v + 16 <= kModelBytes; v++) {
                const uint32_t a = model + at + 16 * v + 12, c = word(rdram, a);
                hair = hair || c == kHair;
                if ((c >> 24) >= 0xC0 && ((c >> 16) & 0xFF) <= 0x30 && ((c >> 8) & 0xFF) <= 0x30) reds.push_back(a);
            }
        }
    }
    if (!hair) return;
    std::sort(reds.begin(), reds.end());
    reds.erase(std::unique(reds.begin(), reds.end()), reds.end());
    for (uint32_t a : reds) {
        const uint32_t c = word(rdram, a);
        const float bright = (c >> 24) / 255.0f, least = 0.10f + ((c >> 16) & 0xFF) / 255.0f;  // (0xFF2828: a paler red)
        auto part = [&](float v) {
            return static_cast<uint32_t>(std::lround(std::min(1.0f, least + (v - lo) / (hi - lo) * (1.0f - least)) * bright * 255.0f));
        };
        word(rdram, a) = (part(k.r) << 24) | (part(k.g) << 16) | (part(k.b) << 8) | (c & 0xFF);
    }
}

// `src`'s model copied to `dst`, in a player's colours.
void recolour_model(uint8_t* rdram, uint32_t src, uint32_t dst, uint32_t bytes, bool own, int player) {
    std::memcpy(rdram + (dst & 0x00FFFFFF), rdram + (src & 0x00FFFFFF), bytes);
    for (uint32_t o = 0; o + 8 <= bytes; o += 8) {
        const uint32_t w0 = word(rdram, dst + o), w1 = word(rdram, dst + o + 4);
        if (w0 == 0xFD100000) {  // G_SETTIMG RGBA 16-bit, width 1: a TLUT load
            const uint32_t pal = palette_copy(rdram, w1, player, tlut_colours(rdram, dst + o));
            if (pal != 0) {
                word(rdram, dst + o + 4) = (w1 & 0xFF000000) == 0x80000000 ? pal : (pal & 0x00FFFFFF);
                if (own && !is_body_palette(w1)) {
                    for (uint32_t& b : g.body_palettes) {
                        if (b == 0) {
                            b = w1 & 0x00FFFFFF;
                            break;
                        }
                    }
                }
            }
        } else if (w0 == 0xFD500000) {  // G_SETTIMG CI 16-bit: a 4-bit picture's load
            if (const uint32_t face = face_copy(rdram, dst + o, w1, player); face != 0) word(rdram, dst + o + 4) = (w1 & 0xFF000000) == 0x80000000 ? face : (face & 0x00FFFFFF);
        } else if ((w0 >> 24) == 0xDE && (w1 >> 24) == 0x80 && in_model(w1, src)) {
            // G_DL to an absolute address in the model (the goal room's
            // model is linked so): into the copy instead.
            word(rdram, dst + o + 4) = dst + ((w1 - src) & 0x00FFFFFF);
        } else if (w0 == 0xFA000000 || w0 == 0xFB000000) {  // G_SETPRIMCOLOR, G_SETENVCOLOR (the goal room's model)
            word(rdram, dst + o + 4) = recolour_rgba8(w1, player);
        }
    }
}

// The frames drawn so far (the game's own count starts again with each scene).
uint32_t frames_drawn(uint8_t* rdram) {
    static uint32_t seen = 0, frames = 1;
    if (const uint32_t now = word(rdram, kDrawnFrame); now != seen) seen = now, frames++;
    return frames;
}

// A place for a copy: the one not drawn for longest, never one that this frame
// or the last two draw from (with another model there, RT64 would read any
// bytes of it as commands). None: kModelCopies, and the one used least gets
// free: what is drawn from it goes back to its own model.
uint32_t model_place(uint8_t* rdram, uint32_t frame) {
    for (uint32_t i = 0; i < kSlots; i++) {
        const uint32_t model = word(rdram, kModelOf + 4 * i);
        if (is_copy(model) && word(rdram, kGObjOf + 4 * i) != 0) g.model_drawn[(model - kModels) / kModelBytes] = frame;
    }
    uint32_t slot = kModelCopies, least = 0;
    for (uint32_t i = 0; i < kModelCopies; i++) {
        if (g.models[i].used < g.models[least].used) least = i;
        if (g.model_drawn[i] != 0 && frame - g.model_drawn[i] < 3) continue;
        if (slot == kModelCopies || g.models[i].used < g.models[slot].used) slot = i;
    }
    const uint32_t gone = kModels + kModelBytes * (slot != kModelCopies ? slot : least);
    for (uint32_t i = 0; i < kSlots; i++) {
        if (word(rdram, kModelOf + 4 * i) != gone || g.slot_model[i] == 0) continue;
        word(rdram, kModelOf + 4 * i) = g.slot_model[i];
        g.slot_model[i] = 0;
    }
    return slot;
}

// A player's copy of a model (whatever is drawn through segment 4): body
// palette loads (G_SETTIMG of a 16-colour TLUT holding skin colours)
// pointed at recoloured palettes, skin coloured primitive and environment
// colours (the arms; the goal room's Kirby, greyscale textures tinted by
// them) recoloured. Copies are kept by source and player, and reused.
uint32_t model_copy(uint8_t* rdram, uint32_t src, bool own, int player) {
    const uint32_t sum = model_sum(rdram, src), frame = frames_drawn(rdram);
    for (uint32_t i = 0; i < kModelCopies; i++) {
        State::ModelCopy& m = g.models[i];
        if (m.src == src && m.sum == sum && m.player == player) {
            m.used = ++g.model_tick;
            g.model_drawn[i] = frame;
            return kModels + kModelBytes * i;
        }
    }
    // Not a Kirby's own model: only if it shares a Kirby's body palette
    // (an attack drawn as Kirby), never an enemy's.
    bool body = own;
    for (uint32_t o = 0; !own && o + 8 <= kModelBytes; o += 8) {
        if (word(rdram, src + o) == 0xFD100000 && is_body_palette(word(rdram, src + o + 4))) body = true;
    }
    if (!body) return 0;
    palette_room();
    const uint32_t slot = model_place(rdram, frame);
    if (slot == kModelCopies) return 0;
    g.model_drawn[slot] = frame;
    const uint32_t dst = kModels + kModelBytes * slot;
    recolour_model(rdram, src, dst, kModelBytes, own, player);
    if (own && party_on()) colour_ribbon(rdram, dst, player);  // (whose she carries)
    g.models[slot] = {src, sum, ++g.model_tick, player};
    return dst;
}

// Every palette and model copy forgotten, the slots drawn from them back
// to their own models (recoloured again as they are next drawn).
void own_models(uint8_t* rdram) {
    for (uint32_t i = 0; i < kSlots; i++) {
        uint32_t& model = word(rdram, kModelOf + 4 * i);
        if (is_copy(model) && g.slot_model[i] != 0) model = g.slot_model[i];
        g.slot_model[i] = 0;
    }
    models_gone();
}

// What a recoloured draw just put in the display list (and the lists it
// points at with absolute addresses or segment 0xE, a level down): the
// goal room's Kirby has its textures set per frame (its materials) with
// palettes from the original model, so skin palettes and colours there are
// recoloured.
void colour_drawn(uint8_t* rdram, uint32_t from, uint32_t to, int depth, int player) {
    if (from == 0 || to <= from || to - from > 0x4000 || depth > 1) return;
    for (uint32_t a = from; a + 8 <= to; a += 8) {
        const uint32_t w0 = word(rdram, a), w1 = word(rdram, a + 4);
        const uint32_t op = w0 >> 24;
        if (w0 == 0xFD100000) {
            const uint32_t pal = palette_copy(rdram, w1, player, tlut_colours(rdram, a));
            if (pal != 0) word(rdram, a + 4) = (w1 & 0xFF000000) == 0x80000000 ? pal : (pal & 0x00FFFFFF);
        } else if (w0 == 0xFA000000 || w0 == 0xFB000000) {
            word(rdram, a + 4) = recolour_rgba8(w1, player);
        } else if (w0 == 0xFD500000) {
            if (const uint32_t face = face_copy(rdram, a, w1, player); face != 0) word(rdram, a + 4) = (w1 & 0xFF000000) == 0x80000000 ? face : (face & 0x00FFFFFF);
        } else if ((op == 0xDE || w0 == 0xDB060038) && (w1 >> 24) == 0x80 && !is_copy(w1)) {
            // a list built for this draw (G_DL, or segment 0xE's): up to its end
            uint32_t end = w1;
            while (end - w1 < 0x800 && (word(rdram, end) >> 24) != 0xDF) end += 8;
            colour_drawn(rdram, w1, end, depth + 1, player);
        }
        if (op == 0xDF && depth > 0) break;
    }
}

// The parts' lists of a model linked at absolute addresses (the goal
// room's), which are not reached through segment 4: those that are in the
// model `src` are pointed at its copy while it is drawn.
struct Redirect {
    std::vector<std::pair<uint32_t, uint32_t>> saved;
    Redirect(uint8_t* rdram, uint32_t root, uint32_t src, uint32_t copy) {
        uint32_t stack[64];
        int depth = 0;
        if (root != 0) stack[depth++] = root;
        while (depth > 0 && saved.size() < 64) {
            const uint32_t d = stack[--depth];
            const uint32_t dl = word(rdram, d + kDObjDisplayList);
            if ((dl >> 24) == 0x80 && in_model(dl, src)) {
                saved.emplace_back(d, dl);
                word(rdram, d + kDObjDisplayList) = copy + ((dl - src) & 0x00FFFFFF);
            }
            const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
            if (next != 0 && depth < 64) stack[depth++] = next;
            if (child != 0 && depth < 64) stack[depth++] = child;
        }
    }
    void restore(uint8_t* rdram) {
        for (const auto& [d, dl] : saved) word(rdram, d + kDObjDisplayList) = dl;
    }
};

// A second draw of an object in the same frame would compute its matrices
// into the same place as the first (OMMtx.unk05 0: its own; 4: a new one
// unless already drawn this frame), and the display list only points at
// them: both would show the second. For the copy they are all made anew
// (3, with the object counted as drawn this frame); those made once and then
// kept (1 not made yet: a cutscene Kirby's feet; 2 made) if they are not made
// yet, and the root's, as it is the one moved.
struct FreshMatrices {
    std::vector<std::pair<uint32_t, uint8_t>> saved;
    uint32_t gobj = 0;
    uint8_t last_drawn = 0;
    FreshMatrices(uint8_t* rdram, uint32_t g, uint32_t root) : gobj(g) {
        last_drawn = byte_at(rdram, gobj + kGObjLastDrawn);
        byte_at(rdram, gobj + kGObjLastDrawn) = static_cast<uint8_t>(word(rdram, kDrawnFrame));
        uint32_t stack[64];
        int depth = 0;
        stack[depth++] = root;
        while (depth > 0) {
            const uint32_t d = stack[--depth];
            const uint32_t n = std::min<uint32_t>(byte_at(rdram, d + kDObjMatrixCount), 5);
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t m = word(rdram, d + kDObjMatrices + 4 * i);
                if (m == 0 || (m >> 24) != 0x80) continue;
                const uint8_t keep = byte_at(rdram, m + kMtxKeep);
                if (keep == 0 || keep == 1 || keep == 4 || (d == root && keep == 2)) {
                    saved.emplace_back(m, keep);
                    byte_at(rdram, m + kMtxKeep) = 3;
                }
            }
            const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
            if (next != 0 && depth < 64 && d != root) stack[depth++] = next;
            if (child != 0 && depth < 64) stack[depth++] = child;
        }
    }
    void restore(uint8_t* rdram) {
        for (const auto& [m, keep] : saved) byte_at(rdram, m + kMtxKeep) = keep;
        byte_at(rdram, gobj + kGObjLastDrawn) = last_drawn;
    }
};

} // namespace

void halberd::kirby_draw::set_party(const Party& party) {
    g.party = party;
}

int halberd::kirby_draw::kirbys(uint8_t* rdram, uint32_t (&slots)[4], int (&players)[4]) {
    if (party_on() && g.party.kirbys != nullptr) return g.party.kirbys(rdram, slots, players);
    slots[0] = 0, players[0] = 0;
    return 1;
}

// Without more players there is player 1's.
bool halberd::kirby_draw::recoloured(int player) {
    return (player == 0 || player >= kKirbyPlayers || party_on()) && player >= 0 && player < kPlayers && g_colours.differs[player];
}

Rgb halberd::kirby_draw::hud_colour(int player) {
    return g_colours.hud[player];
}

// The players' colours (kirby_looks.cpp), and again as they change (or more
// players' code is switched): what was drawn from copies in the old ones goes back to its
// own models. Once a game update.
void halberd::kirby_draw_frame(uint8_t* rdram) {
    const uint32_t generation = kirby_looks_generation();
    const bool party = party_on();
    frames_drawn(rdram);
    // A new room (or Kirby) with player 1 alone: what the copies are of may
    // be other models now. (With partners, their joining sees to it.)
    static uint32_t room[2] = {};
    const uint32_t now[2] = {word(rdram, kRoom), word(rdram, kGObjOf)};
    if (now[0] != room[0] || now[1] != room[1]) {
        room[0] = now[0], room[1] = now[1];
        if (recoloured(0) && !(g.party.others != nullptr && g.party.others())) own_models(rdram);
    }
    if (g_colours.generation == generation && g_colours.party == party) return;
    g_colours.generation = generation;
    g_colours.party = party;
    g_colours.colours.clear();
    const KirbyLook& own = kirby_own_look();
    auto add = [](uint32_t from, bool wide, bool eyes, auto of) {
        Colour c{from, {}, wide, eyes};
        bool changes = false;
        for (int p = 0; p < kPlayers; p++) {
            c.rgb[p] = of(kirby_look(p));
            changes = changes || c.rgb[p] != from;
        }
        if (changes) g_colours.colours.push_back(c);
    };
    for (size_t i = 0; i < own.body.size(); i++) {
        const bool eyes = i == 4 || i == 7 || i == 10 || i == 12 || i == 13;  // (kirby_face.h)
        add(own.body[i] & 0xFFFEu, false, eyes, [&](const KirbyLook& l) { return l.body[i] & 0xFFFEu; });
    }
    add(own.arms, true, false, [](const KirbyLook& l) { return l.arms; });
    add(own.feet, true, false, [](const KirbyLook& l) { return l.feet; });
    for (int p = 0; p < kPlayers; p++) {
        const KirbyLook& l = kirby_look(p);
        g_colours.differs[p] = !(l == own);
        // The HUD's: the arms' skin, a dark one lighter (it is read by it).
        constexpr float kLeast = 0.6f;
        Rgb c = {channel(l.arms, true, 0), channel(l.arms, true, 1), channel(l.arms, true, 2)};
        const float hi = std::max({c.r, c.g, c.b});
        if (hi < kLeast) {
            const float k = kLeast / std::max(hi, 0.01f);
            c = {c.r * k, c.g * k, c.b * k};
        }
        g_colours.hud[p] = c;
    }
    own_models(rdram);
}

// The model a slot is drawn with, in a player's colours: a Kirby itself
// (`own`) or something it made. Checked after their runs and before
// drawing, since an ability changes the model.
void halberd::kirby_draw::colour_slot(uint8_t* rdram, uint32_t slot, bool own, int player) {
    const uint32_t cur = word(rdram, kModelOf + 4 * slot);
    if (cur == 0) return;
    if (is_copy(cur)) {
        State::ModelCopy& m = g.models[(cur - kModels) / kModelBytes];
        if ((m.player == player && recoloured(player)) || g.slot_model[slot] == 0) {
            m.used = ++g.model_tick;
            g.model_drawn[(cur - kModels) / kModelBytes] = frames_drawn(rdram);
            return;
        }
        word(rdram, kModelOf + 4 * slot) = g.slot_model[slot];  // another player's copy: from its source again
    }
    if (!recoloured(player)) return;
    const uint32_t src = word(rdram, kModelOf + 4 * slot);
    if (!game_ram(src) || (src & 7) != 0) return;
    const uint32_t copy = model_copy(rdram, src, own, player);
    if (copy == 0) return;
    g.slot_model[slot] = src;
    word(rdram, kModelOf + 4 * slot) = copy;
}

void halberd::kirby_draw::own_model(uint8_t* rdram, uint32_t slot) {
    word(rdram, kModelOf + 4 * slot) = model_of(rdram, slot);
}

uint32_t halberd::kirby_draw::model_of(uint8_t* rdram, uint32_t slot) {
    const uint32_t model = word(rdram, kModelOf + 4 * slot);
    return is_copy(model) && g.slot_model[slot] != 0 ? g.slot_model[slot] : model;
}

void halberd::kirby_draw::slots_traded(uint32_t a, uint32_t b) {
    std::swap(g.slot_model[a], g.slot_model[b]);
}

void halberd::kirby_draw::models_gone(bool palettes_too) {
    std::fill(std::begin(g.palette_src), std::end(g.palette_src), 0u);
    for (auto& m : g.models) m = {};
    for (auto& sets : g.visitor_models) {
        for (auto& m : sets) m = {};
    }
    if (palettes_too) g.body_palettes.fill(0);
}

// The model is the one the slot is drawn with (segment 4).
void halberd::kirby_draw::draw_copy(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot, int player,
                                    float dx, float dz, float dy) {
    const uint32_t dobj = word(rdram, gobj + kGObjDObj);
    if (dobj == 0 || slot >= kSlots || !std::isfinite(dx + dz)) return;
    const uint32_t current = word(rdram, kModelOf + 4 * slot);
    const uint32_t src = is_copy(current) ? g.slot_model[slot] : current;  // (players 2-4 lead: Kirby's own)
    if (src == 0 || !game_ram(src)) return;
    uint32_t model = src;
    if (recoloured(player)) {
        const auto body = g.body_palettes;  // (not a partner's own: its palettes stay as they were)
        model = model_copy(rdram, src, true, player);
        g.body_palettes = body;
        if (model == 0) return;
    }
    const uint32_t saved_x = word(rdram, dobj + kDObjPosX), saved_z = word(rdram, dobj + kDObjPosZ);
    const uint32_t saved_y = word(rdram, dobj + kDObjPosY);
    word(rdram, kModelOf + 4 * slot) = model;
    word(rdram, dobj + kDObjPosY) = float_bits(word_float(rdram, dobj + kDObjPosY) + dy);
    word(rdram, dobj + kDObjPosX) = float_bits(word_float(rdram, dobj + kDObjPosX) + dx);
    word(rdram, dobj + kDObjPosZ) = float_bits(word_float(rdram, dobj + kDObjPosZ) + dz);
    Redirect redirect(rdram, model != src ? dobj : 0, src, model);
    const uint32_t from = word(rdram, kDisplayListHead);
    FreshMatrices fresh(rdram, gobj, dobj);
    recomp_context c = *ctx;  // (the registers stay as they were for the object's own draw)
    c.r4 = static_cast<gpr>(static_cast<int32_t>(gobj));
    draw(rdram, &c);
    fresh.restore(rdram);
    if (model != src) colour_drawn(rdram, from, word(rdram, kDisplayListHead), 0, player);
    redirect.restore(rdram);
    word(rdram, dobj + kDObjPosX) = saved_x;
    word(rdram, dobj + kDObjPosY) = saved_y;
    word(rdram, dobj + kDObjPosZ) = saved_z;
    word(rdram, kModelOf + 4 * slot) = current;
}
void halberd::kirby_draw::draw_coloured(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot,
                                        int player) {
    const uint32_t copy = word(rdram, kModelOf + 4 * slot), src = g.slot_model[slot];
    Redirect redirect(rdram, src != 0 && is_copy(copy) ? word(rdram, gobj + kGObjDObj) : 0, src, copy);
    const uint32_t from = word(rdram, kDisplayListHead);
    draw(rdram, ctx);
    colour_drawn(rdram, from, word(rdram, kDisplayListHead), 0, player);
    redirect.restore(rdram);
}

void halberd::kirby_draw::draw_first(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot) {
    if (recoloured(0) && word(rdram, gobj + kGObjDObj) != 0 && game_ram(word(rdram, kModelOf + 4 * slot))) {
        draw_copy(rdram, ctx, draw, gobj, slot, 0, 0.0f, 0.0f);
    } else {
        draw(rdram, ctx);
    }
}

// ---------------------------------------------------------------- other PCs' Kirbys
//
// A level's Kirby is sixteen parts (DObj), each with a place, a turn and a
// size, one matrix made of them, and what is drawn there; the face has a
// material (MObj) with its pictures. A visitor has parts, matrices and a model
// of its own, made from those of the Kirby here, and takes the pose it was sent.

namespace {
constexpr uint32_t kDObjBytes = 0x88, kGObjBytes = 0x50, kMtxBytes = 0x48, kMObjBytes = 0xA8;
constexpr uint32_t kDObjPos = 0x1C, kDObjAngle = 0x30, kDObjScale = 0x40, kDObjFlags = 0x54, kDObjMaterial = 0x80;
constexpr uint32_t kMObjPictures = 0x80, kMObjPalette = 0x88;  // u16[2], f32
constexpr uint32_t kHiddenOf = 0x800DD8D0;  // per slot, bit 0x40: not drawn
bool g_visitor_drawn = false;

// A model's parts from its root on, parents first; 0 if there are too many.
int parts_of(uint8_t* rdram, uint32_t root, uint32_t (&parts)[kPoseParts]) {
    uint32_t stack[kPoseParts + 1];
    int depth = 0, n = 0;
    if (root != 0) stack[depth++] = root;
    while (depth > 0) {
        const uint32_t d = stack[--depth];
        if (n == kPoseParts || !game_ram(d)) return 0;
        parts[n++] = d;
        const uint32_t child = word(rdram, d + kDObjFirstChild), next = d == root ? 0 : word(rdram, d + kDObjNext);
        if (next != 0 && depth <= kPoseParts) stack[depth++] = next;
        if (child != 0 && depth <= kPoseParts) stack[depth++] = child;
    }
    return n;
}

void copy_words(uint8_t* rdram, uint32_t from, uint32_t to, uint32_t bytes) {
    std::memcpy(rdram + (to & 0x00FFFFFF), rdram + (from & 0x00FFFFFF), bytes);
}

// Whether a drawing list is at `offset` in the model at `model`. The offsets of
// another PC's Kirby are those of the model there: with an asset pack that has
// another Kirby, one can be in the middle of anything here.
bool list_in(uint8_t* rdram, uint32_t model, uint32_t bytes, uint32_t offset, int depth = 0) {
    for (uint32_t o = offset; o + 8 <= bytes && depth < 4; o += 8) {
        const uint32_t w0 = word(rdram, model + o), w1 = word(rdram, model + o + 4), op = w0 >> 24;
        if (op == 0xDF) return w0 == 0xDF000000 && w1 == 0;  // G_ENDDL
        const bool drawing = op <= 0x07 || (op >= 0xD7 && op <= 0xDE) || (op >= 0xE1 && op <= 0xE3) || (op >= 0xE6 && op <= 0xE8) || op == 0xF0 || (op >= 0xF2 && op <= 0xF5) || (op >= 0xF7 && op <= 0xFD);
        if (!drawing || (op == 0 && w0 != 0)) return false;
        if (op != 0xDE) continue;  // G_DL
        if ((w1 >> 24) == 0x04 && ((w1 & 7) != 0 || !list_in(rdram, model, bytes, w1 & 0x00FFFFFF, depth + 1))) return false;
        if ((w0 >> 16 & 0xFF) != 0) return true;
    }
    return false;
}

// The parts, matrices and material of the Kirby in slot 0, once more at `to`:
// the object, its parts at to + kGObjBytes, the rest after them.
int copy_tree(uint8_t* rdram, uint32_t gobj, uint32_t to) {
    uint32_t parts[kPoseParts];
    const int n = parts_of(rdram, word(rdram, gobj + kGObjDObj), parts);
    if (n == 0) return 0;
    const auto part = [&](uint32_t d) {
        for (int i = 0; i < n; i++) {
            if (parts[i] == d) return to + kGObjBytes + kDObjBytes * static_cast<uint32_t>(i);
        }
        return 0u;
    };
    uint32_t free = to + kGObjBytes + kDObjBytes * static_cast<uint32_t>(n);
    const uint32_t end = to + kVisitorTreeBytes;
    copy_words(rdram, gobj, to, kGObjBytes);
    word(rdram, to + kGObjDObj) = part(parts[0]);
    for (int i = 0; i < n; i++) {
        const uint32_t d = part(parts[i]);
        copy_words(rdram, parts[i], d, kDObjBytes);
        word(rdram, d + 0x04) = to;
        for (const uint32_t link : {0x00u, 0x08u, 0x0Cu, 0x10u, 0x14u}) {
            // (The root's parent is 1, which has its matrix taken off again.)
            if (const uint32_t to_part = word(rdram, d + link); to_part >= 0x80000000u) word(rdram, d + link) = part(to_part);
        }
        for (const uint32_t none : {0x4Cu, 0x6Cu, 0x70u}) word(rdram, d + none) = 0;  // (what animates it)
        // Its matrices, also pointed at from its place, turn and size.
        const uint32_t count = std::min<uint32_t>(byte_at(rdram, d + kDObjMatrixCount), 5);
        for (uint32_t m = 0; m < count; m++) {
            const uint32_t from = word(rdram, d + kDObjMatrices + 4 * m);
            if (from == 0 || !game_ram(from) || free + kMtxBytes > end) return 0;
            copy_words(rdram, from, free, kMtxBytes);
            // (Made anew for each picture, in its own memory, as FreshMatrices
            // has it. In here the next copy of these parts would be over it
            // before RT64 draws it: the visitor would be where the Kirby here is.)
            byte_at(rdram, free + kMtxKeep) = 3;
            word(rdram, d + kDObjMatrices + 4 * m) = free;
            for (const uint32_t at : {0x18u, 0x28u, 0x3Cu}) {
                if (word(rdram, d + at) == from) word(rdram, d + at) = free;
            }
            free += kMtxBytes;
        }
        for (uint32_t at = d + kDObjMaterial, from = word(rdram, at); from != 0; from = word(rdram, at)) {
            if (!game_ram(from) || free + kMObjBytes > end) return 0;
            copy_words(rdram, from, free, kMObjBytes);
            word(rdram, at) = free;
            for (const uint32_t none : {0x90u, 0x94u}) word(rdram, free + none) = 0;
            at = free;
            free += kMObjBytes;
        }
    }
    return n;
}
} // namespace

// The same parts for the model at another place (loaded anew in another room):
// what points into it there.
static void move_tree(uint8_t* rdram, uint32_t tree, uint32_t from, uint32_t to, uint32_t bytes) {
    for (uint32_t a = tree; a < tree + kVisitorTreeBytes; a += 4) {
        if (const uint32_t v = word(rdram, a); v >= from && v < from + bytes) word(rdram, a) = v - from + to;
    }
}

bool halberd::kirby_draw::drawing_visitor() {
    return g_visitor_drawn;
}

constexpr uint32_t kLight = 0x800D7010;  // D_800D7010, Kirby's: a colour, the same again, another, it again, its way
constexpr uint32_t kLightColours[2] = {kLight, kLight + 8};
std::array<std::array<uint8_t, 6>, kSlots> g_lights{};  // note_light
std::array<uint8_t, 6> light_now(uint8_t* rdram) {
    std::array<uint8_t, 6> l;
    for (uint32_t i = 0; i < 6; i++) l[i] = byte_at(rdram, kLightColours[i / 3] + i % 3);
    return l;
}
void light_with(uint8_t* rdram, const std::array<uint8_t, 6>& l) {
    for (uint32_t i = 0; i < 6; i++) byte_at(rdram, kLightColours[i / 3] + i % 3) = byte_at(rdram, kLightColours[i / 3] + 4 + i % 3) = l[i];
}
void halberd::kirby_draw::note_light(uint8_t* rdram, uint32_t slot) {
    if (slot < kSlots) g_lights[slot] = light_now(rdram);
}

bool halberd::kirby_draw::read_pose(uint8_t* rdram, uint32_t slot, Pose& pose) {
    const uint32_t gobj = slot < kSlots ? word(rdram, kGObjOf + 4 * slot) : 0;
    if (gobj == 0 || !game_ram(gobj)) return false;
    uint32_t parts[kPoseParts];
    pose = {};
    const uint32_t root = word(rdram, gobj + kGObjDObj);
    pose.count = parts_of(rdram, root, parts);
    if (pose.count == 0) {  // (another model, with more parts: where it is and how it is turned)
        if (root == 0 || !game_ram(root)) return false;
        parts[0] = root;
        pose.count = 1;
    }
    pose.model = word(rdram, kModelIdOf + 4 * slot);
    pose.shown = (word(rdram, kHiddenOf + 4 * slot) & 0x40) == 0;
    pose.light = slot == 0 ? light_now(rdram) : g_lights[slot];
    for (int i = 0; i < pose.count; i++) {
        Pose::Part& p = pose.part[i];
        for (uint32_t k = 0; k < 3; k++) {
            p.pos[k] = word_float(rdram, parts[i] + kDObjPos + 4 * k);
            p.angle[k] = word_float(rdram, parts[i] + kDObjAngle + 4 * k);
            p.scale[k] = word_float(rdram, parts[i] + kDObjScale + 4 * k);
            if (!std::isfinite(p.pos[k] + p.angle[k] + p.scale[k])) return false;
        }
        const uint32_t list = word(rdram, parts[i] + kDObjDisplayList);
        p.list = list == 0 ? kNoList : (list >> 16) == 0x0400 ? static_cast<uint16_t>(list) : kSameList;
        p.flags = byte_at(rdram, parts[i] + kDObjFlags);
        if (const uint32_t m = word(rdram, parts[i] + kDObjMaterial); m != 0 && game_ram(m)) {
            pose.face[0] = half(rdram, m + kMObjPictures);
            pose.face[1] = half(rdram, m + kMObjPictures + 2);
            pose.palette = word_float(rdram, m + kMObjPalette);
        }
    }
    return true;
}

void halberd::kirby_draw::draw_visitor(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, int visitor, const Pose& pose) {
    if (visitor < 0 || visitor >= halberd::kKirbyVisitors || pose.count == 0 || !pose.shown) return;
    const int player = halberd::kKirbyPlayers + visitor;
    const uint32_t tree = kVisitorTrees + kVisitorTreeBytes * static_cast<uint32_t>(visitor);
    const uint32_t gobj = word(rdram, kGObjOf), room = word(rdram, kRoom), current = word(rdram, kModelOf);
    if (gobj == 0 || !game_ram(gobj)) return;
    const uint32_t src = is_copy(current) ? g.slot_model[0] : current;
    // Where the game has a model, 0: it has not (D_800D00C4, by bank). One of
    // before may be gone, and another at the same place.
    const auto loaded = [&](uint32_t id) {
        constexpr uint32_t kModelsLoaded = 0x800D00C4;
        const uint32_t bank = word(rdram, kModelsLoaded + 4 * (id >> 16));
        return bank != 0 && game_ram(bank) ? word(rdram, bank + 4 * (id & 0xFFFF)) : 0u;
    };
    // The others stand about as Kirby does with nothing in his mouth (their
    // other forms are objects of their own, in_form): with a full one here, or
    // a power's form, their parts stay the ones he had last. Only one never
    // seen so lends them his full body.
    const uint32_t id = word(rdram, kModelIdOf), plain = loaded(kLevelKirby);
    const bool kept = g.visitor_src != 0 && g.visitor_id == kLevelKirby && plain != 0 && game_ram(plain) && word(rdram, tree + kGObjDObj) == tree + kGObjBytes;
    if ((id == kLevelKirby || (id == kLevelKirbyToo && !kept)) && src != 0 && game_ram(src) && loaded(id) == src) {
        // (Everyone's parts are of the model noted here, also those of who is
        // not to be seen now and is again while he has another form.)
        if (g.visitor_id != id || g.visitor_src != src || g.visitor_room != room || g.visitor_gobj != gobj) {
            for (uint32_t v = 0; v < uint32_t(halberd::kKirbyVisitors); v++) copy_tree(rdram, gobj, kVisitorTrees + kVisitorTreeBytes * v);
        }
        g.visitor_id = id;
        g.visitor_src = src;
        g.visitor_room = room;
        g.visitor_gobj = gobj;
        g.visitor_parts = copy_tree(rdram, gobj, tree);
    } else if (kept) {
        if (plain != g.visitor_src) {
            for (uint32_t v = 0; v < uint32_t(halberd::kKirbyVisitors); v++) move_tree(rdram, kVisitorTrees + kVisitorTreeBytes * v, g.visitor_src, plain, word(rdram, plain - 8));
            g.visitor_src = plain;
        }
    } else {
        return;  // (he has another form, and was not seen as himself)
    }
    if (g.visitor_src == 0 || g.visitor_parts == 0) return;
    // His copy of the model, or a new one: never where one is that this frame
    // or the last two draw from (model_place's reason).
    const uint32_t sum = model_sum(rdram, g.visitor_src), frame = frames_drawn(rdram);
    State::ModelCopy* const copies = g.visitor_models[visitor];
    uint32_t* const drawn = g.visitor_drawn[visitor];
    uint32_t set = kVisitorModelSets;
    for (uint32_t i = 0; i < kVisitorModelSets && set == kVisitorModelSets; i++) {
        if (copies[i].src == g.visitor_src && copies[i].sum == sum) set = i;
    }
    const auto place = [&](uint32_t i) {
        return i == 0 ? kVisitorModels + kVisitorModelBytes * static_cast<uint32_t>(visitor)
                      : kVisitorMoreModels + kVisitorModelBytes * (halberd::kKirbyVisitors * (i - 1) + static_cast<uint32_t>(visitor));
    };
    // (An asset pack's Kirby can be larger than there is room for: then as he is.)
    const uint32_t bytes = word(rdram, g.visitor_src - 8);
    const bool fits = bytes <= kVisitorModelBytes;
    if (fits && set == kVisitorModelSets) {
        for (uint32_t i = 0; i < kVisitorModelSets; i++) {
            if (drawn[i] != 0 && frame - drawn[i] < 3) continue;
            if (set == kVisitorModelSets || drawn[i] < drawn[set]) set = i;
        }
        if (set == kVisitorModelSets) return;
        palette_room();
        const auto body = g.body_palettes;  // (they stay the Kirbys' here)
        recolour_model(rdram, g.visitor_src, place(set), kVisitorModelBytes, true, player);
        g.body_palettes = body;
        copies[set] = {g.visitor_src, sum, 0, player};
    }
    if (fits) drawn[set] = frame;
    const uint32_t model = fits ? place(set) : g.visitor_src;
    // The pose; of a form that has another model only where it is.
    const bool same = pose.model == g.visitor_id && pose.count == g.visitor_parts;
    for (int i = 0; i < (same ? pose.count : 1); i++) {
        const Pose::Part& p = pose.part[i];
        const uint32_t d = tree + kGObjBytes + kDObjBytes * static_cast<uint32_t>(i);
        for (uint32_t k = 0; k < 3; k++) {
            word(rdram, d + kDObjPos + 4 * k) = float_bits(p.pos[k]);
            word(rdram, d + kDObjAngle + 4 * k) = float_bits(p.angle[k]);
            word(rdram, d + kDObjScale + 4 * k) = float_bits(p.scale[k]);
        }
        if (!same) break;
        if (p.list == kNoList) {
            word(rdram, d + kDObjDisplayList) = 0;
        } else if (p.list != kSameList) {
            if (list_in(rdram, model, bytes, p.list)) word(rdram, d + kDObjDisplayList) = 0x04000000u | p.list;
            else if (static int told = 0; told++ < 5) fprintf(stderr, "[halberd] visitors: no drawing list at %X of the Kirby here\n", p.list);
        }
        byte_at(rdram, d + kDObjFlags) = p.flags;
        if (const uint32_t m = word(rdram, d + kDObjMaterial); m != 0) {
            half(rdram, m + kMObjPictures) = pose.face[0];
            half(rdram, m + kMObjPictures + 2) = pose.face[1];
            word(rdram, m + kMObjPalette) = float_bits(pose.palette);
        }
    }
    // A little away from the camera, each a little further, as partners are:
    // where Kirbys stand in one place one shows, instead of both by turns.
    constexpr uint32_t kViewProjection = 0x800D6ED0;  // f32[4][4]
    const float wx = word_float(rdram, kViewProjection + 4 * 3), wz = word_float(rdram, kViewProjection + 4 * 11), len = std::sqrt(wx * wx + wz * wz);
    if (len > 1e-6f && std::isfinite(len)) {
        const uint32_t root = tree + kGObjBytes;
        const float away = 3.0f + 2.0f * static_cast<float>(visitor);
        word(rdram, root + kDObjPos) = float_bits(word_float(rdram, root + kDObjPos) + away * wx / len);
        word(rdram, root + kDObjPos + 8) = float_bits(word_float(rdram, root + kDObjPos + 8) + away * wz / len);
    }
    const uint32_t hidden = word(rdram, kHiddenOf);
    word(rdram, kHiddenOf) = hidden & ~0x40u;
    word(rdram, kModelOf) = model;
    const uint32_t from = word(rdram, kDisplayListHead);
    recomp_context c = *ctx;
    c.r4 = static_cast<gpr>(static_cast<int32_t>(tree));
    byte_at(rdram, tree + kGObjLastDrawn) = static_cast<uint8_t>(word(rdram, kDrawnFrame));
    const std::array<uint8_t, 6> light = light_now(rdram);
    if (pose.light != std::array<uint8_t, 6>{}) light_with(rdram, pose.light);  // (none: not known yet)
    g_visitor_drawn = true;
    draw(rdram, &c);
    g_visitor_drawn = false;
    light_with(rdram, light);
    if (recoloured(player)) colour_drawn(rdram, from, word(rdram, kDisplayListHead), 0, player);
    word(rdram, kModelOf) = current;
    word(rdram, kHiddenOf) = hidden;
}

// ---------------------------------------------------------------- the game over screen
//
// The game over screen (func_80159EFC_ovl4, ovl4_5.c) has the cast asleep
// in a heap on a turning stand: one model, drawn by func_800AB314, Kirby the
// root's fifth part. His parts alone are drawn again for each player.

bool halberd::kirby_draw::is_game_over_cast(uint8_t* rdram, uint32_t gobj) {
    const uint32_t state = word(rdram, kGameState);
    if ((state != 16 && state != 17) || gobj == 0 || !game_ram(gobj)) return false;  // (game_tick: func_80159EFC_ovl4 runs in them)
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    return slot < kSlots && word(rdram, kModelIdOf + 4 * slot) == kGameOverCast;
}

void halberd::kirby_draw::draw_game_over(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj,
                                         const StandPlace* places, int count) {
    constexpr uint32_t kKirbyPart = 4;     // the root's parts: Adeleine, Dedede, Waddle Dee, the stand, Kirby
    constexpr uint32_t kKirbyPalette = 3;  // his skin's (a 4-bit texture's palette)
    const uint32_t slot = word(rdram, gobj + kGObjObjId), root = word(rdram, gobj + kGObjDObj);
    uint32_t kirby = root != 0 && game_ram(root) ? word(rdram, root + kDObjFirstChild) : 0;
    for (uint32_t k = 0; k < kKirbyPart && kirby != 0; k++) kirby = word(rdram, kirby + kDObjNext);
    if (count == 0 || kirby == 0 || !game_ram(kirby)) {
        draw(rdram, ctx);
        return;
    }
    // Kirby's parts (or all but his) left out of a draw.
    uint32_t hidden[64][2];
    int n_hidden = 0;
    auto show = [&] {
        for (int i = 0; i < n_hidden; i++) word(rdram, hidden[i][0] + kDObjDisplayList) = hidden[i][1];
        n_hidden = 0;
    };
    auto hide = [&](bool kirbys) {
        std::pair<uint32_t, bool> stack[64];  // a part, and whether its parent is one of Kirby's
        int depth = 0;
        stack[depth++] = {root, false};
        while (depth > 0) {
            const auto [d, parent_kirby] = stack[--depth];
            if (d == 0 || !game_ram(d)) continue;
            const bool his = parent_kirby || d == kirby;
            const uint32_t dl = word(rdram, d + kDObjDisplayList);
            if (his == kirbys && dl != 0 && n_hidden < 64) {
                hidden[n_hidden][0] = d;
                hidden[n_hidden][1] = dl;
                n_hidden++;
                word(rdram, d + kDObjDisplayList) = 0;
            }
            const uint32_t child = word(rdram, d + kDObjFirstChild), next = word(rdram, d + kDObjNext);
            if (next != 0 && depth < 64 && d != root) stack[depth++] = {next, parent_kirby};
            if (child != 0 && depth < 64) stack[depth++] = {child, his};
        }
    };
    const bool first = std::any_of(places, places + count, [](const StandPlace& p) { return p.player == 0; });
    if (first) hide(true);
    draw(rdram, ctx);
    show();
    hide(false);
    // His place on the stand to theirs, turned as the stand is.
    const float yaw = word_float(rdram, root + kDObjAngleY);
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float kx = word_float(rdram, kirby + kDObjPosX), kz = word_float(rdram, kirby + kDObjPosZ);
    // His skin is a texture with palette kKirbyPalette of the 80
    // colours a part before him (the stand) loads: that palette is loaded
    // again, in the player's colours, before each copy, and as it was after.
    const uint32_t src = word(rdram, kModelOf + 4 * slot);
    uint32_t colours = 0;
    for (uint32_t o = 0; o + 8 <= kModelBytes && !is_copy(src); o += 8) {
        if (word(rdram, src + o) == 0xFD100000 && (word(rdram, src + o + 4) >> 24) == 0x80) {
            colours = word(rdram, src + o + 4) + 32 * kKirbyPalette;
            break;
        }
    }
    auto load_palette = [&](uint32_t pal) {
        const uint32_t list[][2] = {
            {0xFD100000, pal},                                                // G_SETTIMG, 16-bit, width 1
            {0xE8000000, 0},                                                  // G_RDPTILESYNC
            {0xF5000000 | (0x100 + 16 * kKirbyPalette), 0x07000000},          // G_SETTILE: the load tile at the palette
            {0xE6000000, 0},                                                  // G_RDPLOADSYNC
            {0xF0000000, 0x07000000 | (15u << 14)},                           // G_LOADTLUT: 16 colours
            {0xE7000000, 0},                                                  // G_RDPPIPESYNC
        };
        for (const auto& cmd : list) {
            const uint32_t head = word(rdram, kDisplayListHead);
            word(rdram, head) = cmd[0];
            word(rdram, head + 4) = cmd[1];
            word(rdram, kDisplayListHead) = head + 8;
        }
    };
    for (int k = 0; k < count && colours != 0; k++) {
        const StandPlace& p = places[k];
        palette_room();
        const uint32_t pal = palette_copy(rdram, colours, p.player, 16);
        load_palette(pal != 0 ? pal : colours);
        const float lx = p.player == 0 ? 0.0f : p.x - kx, lz = p.player == 0 ? 0.0f : p.z - kz;
        draw_copy(rdram, ctx, draw, gobj, slot, p.player, lx * c + lz * s, lz * c - lx * s);
    }
    if (colours != 0) load_palette(colours);
    show();
}

// ---------------------------------------------------------------- cutscenes

uint32_t halberd::kirby_draw::cutscene_model(uint32_t slot) {
    return slot < kSlots ? g.actor_model[slot] : 0;
}

// Bank 4's that are drawn with his palette (bank 4 image 4): 2 to 5 and
// 0x58; and his level ones (bank 2: 7 to 9) should a cutscene load them.
bool halberd::kirby_draw::is_kirby_model(uint32_t model) {
    return (model >= 0x40002 && model <= 0x40005) || model == 0x40058 || (model >= 0x20007 && model <= 0x20009);
}

// ---------------------------------------------------------------- memory

// gtlResetHeap: a frame's drawing memory (gDynamicBuffer1: matrices and
// material lists) starts empty. The scene sizes it for one Kirby, and the
// game stops ("gtl : DynamicBuffer over flow") when it is full: this larger
// one instead, one for each of the game's two frames in turn.
void halberd::kirby_draw::larger_frame_memory(uint8_t* rdram) {
    constexpr uint32_t kHeap = 0x8004A3F8;     // gDynamicBuffer1: id, poolStart, poolEnd, top
    constexpr uint32_t kContext = 0x8004A450;  // gtlCurrentContextID
    constexpr uint32_t kSpareHeaps = 0x80810000, kSpareHeapBytes = 0x38000;  // (to 0x80880000, game_ram)
    const uint32_t frame = word(rdram, kContext);
    if (frame > 1 || word(rdram, kHeap + 8) - word(rdram, kHeap + 4) >= kSpareHeapBytes) return;
    word(rdram, kHeap + 4) = word(rdram, kHeap + 12) = kSpareHeaps + frame * kSpareHeapBytes;
    word(rdram, kHeap + 8) = word(rdram, kHeap + 4) + kSpareHeapBytes;
}

// ---------------------------------------------------------------- player 1's Kirby

namespace {

uint32_t slot_of(uint8_t* rdram, uint32_t gobj) {
    return gobj != 0 && game_ram(gobj) ? word(rdram, gobj + kGObjObjId) : kSlots;
}

// An object ran in a level: Kirby, or something he made.
void colour_after(uint8_t* rdram, uint32_t gobj) {
    const uint32_t state = word(rdram, kGameState);
    if (gobj == 0 || !first_alone() || (state != kStateInLevel && state != kStateBossBattles)) return;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot >= kSlots) return;
    if (slot == 0) {
        colour_slot(rdram, 0, true, 0);
    } else if (word(rdram, kParentOf + 4 * slot) == 0) {
        colour_slot(rdram, slot, false, 0);
    }
}
void around_update(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    original(rdram, ctx);
    colour_after(rdram, gobj);
}
void around_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t proc = static_cast<uint32_t>(ctx->r4);
    const uint32_t gobj = proc != 0 ? word(rdram, proc + kProcGObj) : 0;
    original(rdram, ctx);
    colour_after(rdram, gobj);
}

// Kirby's draw in a level: his own, or that of the one a helper has with it
// (hopping onto Dedede, riding a vehicle).
void draw_kirby(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    if (gobj != 0 && first_alone()) {
        if (gobj == word(rdram, kGObjOf)) {
            colour_slot(rdram, 0, true, 0);
            draw_coloured(rdram, ctx, original, gobj, 0, 0);
            return;
        }
        const uint32_t slot = word(rdram, gobj + kGObjObjId);
        if (slot > 0 && slot < kSlots && word(rdram, kGObjOf + 4 * slot) == gobj && word(rdram, kJobKind + 4 * slot) == kHelperJob &&
            word(rdram, kModelIdOf + 4 * slot) == kLevelKirby) {
            colour_slot(rdram, slot, true, 0);
        }
    }
    original(rdram, ctx);
}

void around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const recomp_context saved = *ctx;
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4);
    draw_kirby(rdram, ctx, original);
    if (gobj != 0 && gobj == word(rdram, kGObjOf) && !g_visitor_drawn && halberd::visitors::here()) {
        recomp_context c = saved;
        halberd::visitors::draw(rdram, &c, original);
    }
}

// An enemy's or a boss's draw.
void around_actor_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4), slot = slot_of(rdram, gobj);
    if (slot < kSlots && word(rdram, kModelIdOf + 4 * slot) == kArrival && first_alone()) {
        colour_slot(rdram, slot, true, 0);
        draw_coloured(rdram, ctx, original, gobj, slot, 0);
        return;
    }
    original(rdram, ctx);
}

// A cutscene (it returns when it is over). Its models are loaded anew.
void around_cutscene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    models_gone();
    g.actor_model.fill(0);
    original(rdram, ctx);
    models_gone();
    g.actor_model.fill(0);
}
// A cutscene's actor made with a model, or its model set.
void around_actor_model(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    constexpr uint32_t kCommand = 0x8015A560;  // D_8015A560_ovl6: the script's step (slot at +3, model at +4)
    const uint32_t step = word(rdram, kCommand);
    if (step != 0 && game_ram(step) && byte_at(rdram, step + 3) < kSlots) {
        g.actor_model[byte_at(rdram, step + 3)] = word(rdram, step + 4);
    }
    original(rdram, ctx);
}
void around_cutscene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4), slot = slot_of(rdram, gobj);
    if (first_alone() && is_kirby_model(cutscene_model(slot))) {
        draw_first(rdram, ctx, original, gobj, slot);
    } else {
        original(rdram, ctx);
    }
}

// The logos (0) or the title screen (1), which returns when they are over.
void around_title(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    g.title = static_cast<int32_t>(ctx->r4) == 1;
    if (g.title) models_gone();
    original(rdram, ctx);
    if (g.title) models_gone();
    g.title = false;
}
// The Boss Battles' results.
void around_results(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    models_gone();
    g.results = true;
    original(rdram, ctx);
    g.results = false;
    models_gone();
}
// The draws of a model alone (func_800AB2C0, func_800AB314).
void around_model_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    halberd::skip_between_drawing(word(rdram, kDisplayListHead));
    const uint32_t gobj = static_cast<uint32_t>(ctx->r4), slot = slot_of(rdram, gobj);
    if (slot < kSlots && first_alone()) {
        const uint32_t id = word(rdram, kModelIdOf + 4 * slot), root = word(rdram, gobj + kGObjDObj);
        const bool select = id == kSelectKirby && word(rdram, kGameState) == kStateStageSelect;
        if (select && root != g.select_root) {  // a new stage select: its models are new memory
            g.select_root = root;
            models_gone();
        }
        if (select || (id == kLevelKirby && (g.title || g.results)) || (id == kPerfectKirby && g.results)) {
            draw_first(rdram, ctx, original, gobj, slot);
            return;
        }
        if (is_game_over_cast(rdram, gobj)) {
            const StandPlace first{0, 0.0f, 0.0f};
            draw_game_over(rdram, ctx, original, gobj, &first, 1);
            return;
        }
    }
    original(rdram, ctx);
}

void around_heap_reset(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    original(rdram, ctx);
    if (recoloured(0) || halberd::visitors::here()) larger_frame_memory(rdram);  // (the game over screen's; more Kirbys than the game has)
}

// Whether a slot's model is one the game asks about: of a copy, the model it is of.
void model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t slot) {
    const uint32_t copy = slot < kSlots ? word(rdram, kModelOf + 4 * slot) : 0;
    uint32_t src = copy;
    if (is_copy(copy) && (copy - kModels) % kModelBytes == 0) {
        const State::ModelCopy& m = g.models[(copy - kModels) / kModelBytes];
        if (m.src != 0) src = m.src;
    }
    if (src != copy) word(rdram, kModelOf + 4 * slot) = src;
    original(rdram, ctx);
    if (src != copy) word(rdram, kModelOf + 4 * slot) = copy;
}
void around_model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t gobj = word(rdram, kOmCurrentObj);
    model_is(rdram, ctx, original, gobj != 0 ? word(rdram, gobj + kGObjObjId) : kSlots);
}
void around_slot_model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    model_is(rdram, ctx, original, static_cast<uint32_t>(ctx->r4));
}

} // namespace

const std::vector<halberd::GameWrap>& halberd::kirby_draw::wraps() {
    static const std::vector<GameWrap> list = {
        {"omGUpdateObj", around_update},
        {"omGDispatchProc", around_process},
        {"func_80123354", around_draw},
        {"func_801F2964_ovl10", draw_kirby},  // (the goal room's game's)
        {"func_8019E128_ovl7", around_actor_draw},
        {"func_80154D60_ovl6", around_cutscene},
        {"func_80152DB8_ovl6", around_actor_model},
        {"func_80152EA8_ovl6", around_actor_model},
        {"func_8015170C_ovl6", around_cutscene_draw},
        {"func_8015198C_ovl6", around_cutscene_draw},
        {"func_801524C8_ovl6", around_cutscene_draw},
        {"func_80152B28_ovl6", around_cutscene_draw},
        {"func_80152B9C_ovl6", around_cutscene_draw},
        {"func_80152C10_ovl6", around_cutscene_draw},
        {"func_80152C84_ovl6", around_cutscene_draw},
        {"func_80151CEC_ovl4", around_title},
        {"func_80182FE8_ovl5", around_results},
        {"func_800AB2C0", around_model_draw},
        {"func_800AB314", around_model_draw},
        {"gtlResetHeap", around_heap_reset},
        {"func_800AA888", around_model_is},       // Kirby's model is that one
        {"func_800AA8E4", around_slot_model_is},  // a slot's model is that one
    };
    return list;
}
